// Controller K: clip engine and realtime stretcher, judged with own measures. Prints findings; opt-in (TKK=<part>), minutes long.
#include "doctest.h"
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "tk/dsp.h"
#include "tk/cliptime.h"
#include "tk/engine.h"
#include "tk/rtstretch.h"
#include "tk/stretch.h"
using namespace tk;

namespace {
constexpr double kP = 6.283185307179586;
bool part(const char* p) { const char* e = std::getenv("TKK"); return e && std::string(e) == p; }
struct St { std::vector<float> l, r; };
SamplePtr sampleOf(const St& s, double sr = 44100) { auto m = std::make_shared<Sample>(); m->sampleRate = sr; m->ch[0] = s.l; m->ch[1] = s.r; return m; }

/** drums with known hit times (every half second at 120 BPM): kick on beats, snare on 2 and 4, hats on eighths */
St drums(double sec) {
    const int n = (int)(sec * 44100); St s { std::vector<float>((size_t)n), std::vector<float>((size_t)n) }; Rng g(4);
    for (int k = 0; k * .25 < sec; k++) {
        const int at = (int)(k * .25 * 44100); float hp = 0, last = 0;
        for (int i = 0; i < 11000 && at + i < n; i++) {
            const double t = i / 44100.0; const float w = g.bi(); hp = .7f * (hp + w - last); last = w;
            float c = 0, side = (float)(.12 * hp * std::exp(-t / .02));
            if (k % 2 == 0) c += (float)(.6 * std::sin(kP * (50 * t + 4 * (1 - std::exp(-t / .03)))) * std::exp(-t / .09) * std::min(1.0, t / .001));
            if (k % 4 == 2) c += (float)((.3 * w * .6 + .2 * std::sin(kP * 190 * t)) * std::exp(-t / .05));
            s.l[(size_t)(at + i)] += c + side; s.r[(size_t)(at + i)] += c + side * (k % 2 ? -.3f : .5f);
        }
    }
    return s;
}
St bass(double sec) { St s { std::vector<float>((size_t)(sec * 44100)), {} }; const double f[4] = { 55, 55, 41.2, 49 }; double ph = 0; for (size_t i = 0; i < s.l.size(); i++) { const double t = i / 44100.0; ph += f[(int)(t / 2) % 4] / 44100; s.l[i] = (float)(.35 * std::sin(kP * ph) + .1 * std::sin(2 * kP * ph)); } s.r = s.l; return s; }
St pad(double sec) { const size_t n = (size_t)(sec * 44100); St s { std::vector<float>(n), std::vector<float>(n) }; const double f[6] = { 220, 261.63, 329.63, 440, 523.25, 1318.5 }; for (size_t i = 0; i < n; i++) { const double t = i / 44100.0; double a = 0, b = 0; for (int k = 0; k < 6; k++) { a += std::sin(kP * f[k] * 1.001 * t + k); b += std::sin(kP * f[k] * .999 * t + 2 * k); } s.l[i] = (float)(.05 * a); s.r[i] = (float)(.05 * b); } return s; }
St add(St a, const St& b) { for (size_t i = 0; i < a.l.size() && i < b.l.size(); i++) { a.l[i] += b.l[i]; a.r[i] += b.r[i]; } return a; }
St demo(const char* name, double from, double sec) { const Audio w = readWav(assetsDir() + "/../reference/demos/" + name + ".wav"); const size_t a = (size_t)(from * 44100), b = std::min(w.l.size(), a + (size_t)(sec * 44100)); return { { w.l.begin() + (long)a, w.l.begin() + (long)b }, { w.r.begin() + (long)a, w.r.begin() + (long)b } }; }

St live(const SamplePtr& s, double speed, double pitch = 1, size_t len = 0) {
    RtStretch st; st.prepare(44100); st.reset(s.get(), 0); const size_t n = len ? len : (size_t)(s->frames() / speed); St o { std::vector<float>(n), std::vector<float>(n) };
    for (size_t k = 0; k < n; k += 128) st.process(&o.l[k], &o.r[k], (int)std::min<size_t>(128, n - k), speed, pitch); return o;
}
St offline(const SamplePtr& s, double speed) { const SamplePtr o = stretched(*s, 1 / speed, 0); return { o->ch[0], o->ch[1].empty() ? o->ch[0] : o->ch[1] }; }
St ff(const St& s, const std::string& filter) {
    const char* dir = std::getenv("TKK_DIR"); if (!dir) return {}; const std::string in = std::string(dir) + "/ff_in.wav", out = std::string(dir) + "/ff_out.wav";
    Audio a; a.sampleRate = 44100; a.l = s.l; a.r = s.r; writeWav(in, a, 32);
    if (std::system(("ffmpeg -y -loglevel error -i " + in + " -af " + filter + " -c:a pcm_f32le -ar 44100 " + out).c_str())) return {};
    const Audio b = readWav(out); return { b.l, b.r };
}

double db(double e) { return 10 * std::log10(e + 1e-12); }
/** mean |dB| between the spectrum at output time t and at source time t * speed (2048 point frames, bins within 45 dB of the loudest) */
double specDist(const St& src, const St& out, double speed) {
    const int N = 2048; static const Fft fft(N); double sum = 0; long cnt = 0;
    for (size_t t = 8192; t + N < out.l.size(); t += 1024) {
        const long u = std::lround((t + N / 2) * speed) - N / 2; if (u < 0 || u + N >= (long)src.l.size()) break;
        std::vector<std::complex<float>> a(N), b(N); for (int i = 0; i < N; i++) { const float w = .5f - .5f * std::cos((float)kP * i / N); a[(size_t)i] = w * (src.l[(size_t)(u + i)] + src.r[(size_t)(u + i)]); b[(size_t)i] = w * (out.l[t + (size_t)i] + out.r[t + (size_t)i]); }
        fft.forward(a.data()); fft.forward(b.data()); double top = 1e-12; for (int k = 1; k < N / 2; k++) top = std::max(top, (double)std::norm(a[(size_t)k]));
        for (int k = 1; k < N / 2; k++) { const double x = std::norm(a[(size_t)k]), y = std::norm(b[(size_t)k]); if (x < top * 3e-5 && y < top * 3e-5) continue; sum += std::abs(10 * std::log10((y + top * 3e-5) / (x + top * 3e-5))); cnt++; }
    }
    return cnt ? sum / (double)cnt : 0;
}
struct Hit { double err = 0, peak = 0, pre = -99, dbl = 0; int n = 0; };
/** high band envelope around every expected hit (hits every .25 source seconds) */
Hit hits(const St& src, const St& out, double speed) {
    auto env = [](const St& s) { std::vector<float> e(s.l.size()); Svf f; f.set(Svf::HP, 1500, -3, 0, 44100); float y = 0; for (size_t i = 0; i < e.size(); i++) { const float v = f.tick(.5f * (s.l[i] + s.r[i]), 0); y += (std::abs(v) > y ? .2f : .004f) * (std::abs(v) - y); e[i] = y; } return e; };
    const auto a = env(src), b = env(out); Hit h; double pre = 0, preSrc = 0;
    for (int k = 2; (k + 2) * .25 * 44100 < src.l.size(); k++) {
        const long s = std::lround(k * .25 * 44100), t = std::lround(s / speed); if (t + 8000 >= (long)b.size()) break;
        auto top = [](const std::vector<float>& e, long from, long to, long* where) { float m = 0; for (long i = std::max(0L, from); i < to && i < (long)e.size(); i++) if (e[(size_t)i] > m) { m = e[(size_t)i]; if (where) *where = i; } return m; };
        auto first = [&](const std::vector<float>& e, long from, long to) { const float m = top(e, from, to, nullptr); for (long i = from; i < to; i++) if (e[(size_t)i] > .5f * m) return i; return to; };
        const long sa = first(a, s - 400, s + 1300), ta = first(b, t - 900, t + 1300);
        h.err += std::abs((double)(ta - t) - (double)(sa - s)) / 44.1; h.peak += 20 * std::log10((top(b, t - 900, t + 1300, nullptr) + 1e-9) / (top(a, s - 400, s + 1300, nullptr) + 1e-9));
        auto energy = [](const St& x, long from, long to) { double e = 0; for (long i = from; i < to; i++) e += (double)x.l[(size_t)i] * x.l[(size_t)i]; return e / (double)(to - from); };
        pre += energy(out, t - 1300, t - 130); preSrc += energy(src, s - 1300, s - 130);
        // a second transient after the hit that the source does not have (60 .. 150 ms)
        const long span = (long)(.2 * 44100 / speed);
        auto rise = [&](const std::vector<float>& e, long from, long to) { float m = 0; for (long i = from + 220; i < to && i < (long)e.size(); i++) m = std::max(m, e[(size_t)i] - e[(size_t)(i - 220)]); return m; };
        h.dbl += rise(b, t + 1500, t + std::min(span, 8000L)) > std::max(.35f * top(b, t - 900, t + 1300, nullptr), 2.f * rise(a, s + 1500, s + 8000)) ? 1 : 0; h.n++;
    }
    if (h.n) { h.err /= h.n; h.peak /= h.n; h.dbl = 100 * h.dbl / h.n; h.pre = db(pre / h.n) - db(preSrc / h.n); }
    return h;
}
/** spread of 50 ms RMS values in dB */
double wobble(const St& s) { double m = 0, q = 0; int n = 0; for (size_t k = 8820; k + 2205 < s.l.size(); k += 2205) { double e = 0; for (size_t i = k; i < k + 2205; i++) e += (double)s.l[i] * s.l[i] + (double)s.r[i] * s.r[i]; const double v = db(e); m += v; q += v * v; n++; } return n ? std::sqrt(std::max(0.0, q / n - (m / n) * (m / n))) : 0; }
void image(const St& s, double& corr, double& side) { double ll = 0, rr = 0, lr = 0, m = 0, d = 0; for (size_t i = 8820; i < s.l.size(); i++) { ll += (double)s.l[i] * s.l[i]; rr += (double)s.r[i] * s.r[i]; lr += (double)s.l[i] * s.r[i]; m += std::pow(s.l[i] + s.r[i], 2); d += std::pow(s.l[i] - s.r[i], 2); } corr = lr / std::sqrt(ll * rr + 1e-20); side = db(d) - db(m); }
double level(const St& s) { double e = 0; for (size_t i = 8820; i < s.l.size(); i++) e += (double)s.l[i] * s.l[i] + (double)s.r[i] * s.r[i]; return db(e / (double)(2 * (s.l.size() - 8820))); }
double lowLevel(St s) { Svf f, g; f.set(Svf::LP, 120, -3, 0, 44100); g = f; for (auto& x : s.l) x = f.tick(x, 0); for (auto& x : s.r) x = g.tick(x, 0); return level(s); }
double lowWobble(St s) { Svf f, g; f.set(Svf::LP, 150, -3, 0, 44100); g = f; for (auto& x : s.l) x = f.tick(x, 0); for (auto& x : s.r) x = g.tick(x, 0); return wobble(s); }
}

TEST_CASE("ctrl-k: stretcher quality against the source, the offline method and ffmpeg") {
    if (!part("quality")) return;
    const std::vector<std::pair<std::string, St>> mats { { "drums", drums(12) }, { "bass", bass(12) }, { "pad", pad(12) }, { "mix", add(add(drums(12), bass(12)), pad(12)) }, { "nachtfahrt", demo("nachtfahrt", 20, 12) }, { "hinterhof", demo("hinterhof", 20, 12) }, { "walzwerk", demo("walzwerk", 20, 12) }, { "betonhimmel", demo("betonhimmel", 30, 12) } };
    for (auto& [name, src] : mats) {
        const SamplePtr s = sampleOf(src); double c0, s0; image(src, c0, s0);
        std::printf("== %s: src wobble %.2f low %.2f corr %.2f side %.1f\n", name.c_str(), wobble(src), lowWobble(src), c0, s0);
        for (const double sp : { .5, .8, .92, .98, 1.02, 1.08, 1.25, 2.0 }) {
            char f[64]; std::snprintf(f, sizeof f, "rubberband=tempo=%.4f", sp); const St rb = ff(src, f); std::snprintf(f, sizeof f, "atempo=%.4f", sp); const St at = ff(src, f);
            const std::pair<const char*, St> m[4] = { { "rt", live(s, sp) }, { "off", offline(s, sp) }, { "rubb", rb }, { "atem", at } };
            for (auto& [n, o] : m) {
                if (o.l.size() < 44100) continue; double c, sd; image(o, c, sd);
                std::printf("%-5.2f %-4s spec %5.2f level %+5.1f low %+5.1f wob %5.2f lowwob %5.2f corr %.2f side %+5.1f", sp, n, specDist(src, o, sp), level(o) - level(src), lowLevel(o) - lowLevel(src), wobble(o), lowWobble(o), c, sd - s0);
                if (name == "drums" || name == "mix") { const Hit h = hits(src, o, sp); std::printf(" | hit err %4.1f ms peak %+5.1f dB pre %+5.1f dB double %3.0f%%", h.err, h.peak, h.pre, h.dbl); }
                std::printf("\n");
            }
        }
        std::fflush(stdout);
    }
}

TEST_CASE("ctrl-k: glides through 1.0") {
    if (!part("glide")) return;
    for (auto& [name, src] : std::vector<std::pair<std::string, St>> { { "drums", drums(30) }, { "pad", pad(30) }, { "bass", bass(30) }, { "mix", add(add(drums(30), bass(30)), pad(30)) }, { "nachtfahrt", demo("nachtfahrt", 20, 30) } }) {
        const SamplePtr s = sampleOf(src);
        for (auto [a, b, secs] : { std::array<double, 3>{ .97, 1.03, 10 }, { 1.03, .97, 3 }, { .995, 1.005, 12 }, { .9, 1.1, 1 }, { .8, 1.25, 8 } }) {
            RtStretch st; st.prepare(44100); st.reset(s.get(), 0); const size_t n = (size_t)(secs * 44100); St o { std::vector<float>(n), std::vector<float>(n) }; std::vector<double> at(n / 64 + 2);
            for (size_t k = 0; k < n; k += 64) { const double sp = a + (b - a) * (double)k / (double)n; at[k / 64] = st.position() * 44100; st.process(&o.l[k], &o.r[k], (int)std::min<size_t>(64, n - k), sp, 1); }
            // 50 ms level against the source at the played position
            double worst = 0, lo = 0, mean = 0; int cnt = 0; std::vector<double> diff;
            for (size_t k = 8832; k + 2240 < n; k += 2240) { const size_t u = (size_t)at[k / 64], v = (size_t)at[(k + 2240) / 64]; if (v >= src.l.size() || v <= u) break; double x = 0, y = 0; for (size_t i = u; i < v; i++) x += (double)src.l[i] * src.l[i]; for (size_t i = k; i < k + 2240; i++) y += (double)o.l[i] * o.l[i]; x /= (double)(v - u); y /= 2240; if (x < 1e-5) continue; const double d = db(y) - db(x); diff.push_back(d); mean += d; cnt++; worst = std::max(worst, std::abs(d)); lo = std::min(lo, d); }
            double corner = 0, corner0 = 0; for (size_t i = 8832; i < n; i++) corner = std::max(corner, (double)std::abs(o.l[i] - 2 * o.l[i - 1] + o.l[i - 2])); for (size_t i = 2; i < src.l.size(); i++) corner0 = std::max(corner0, (double)std::abs(src.l[i] - 2 * src.l[i - 1] + src.l[i - 2]));
            std::printf("glide %-10s %.3f->%.3f in %2.0f s: level mean %+5.2f worst %5.2f dB (min %5.2f), corner %.2f x source\n", name.c_str(), a, b, secs, mean / std::max(1, cnt), worst, lo, corner / corner0);
        }
    }
}

// ---------------------------------------------------------------- clip voice
namespace {
struct Rnd { Rng g; explicit Rnd(uint32_t s) : g(s) {} double u() { return g.next(); } double in(double a, double b) { return a + (b - a) * u(); } int n(int k) { return (int)(u() * k) % k; } bool p(double x) { return u() < x; } };
SamplePtr tone(const std::string& id, double sr, double sec, double hz) {
    auto s = std::make_shared<Sample>(); s->id = id; s->sampleRate = sr; const size_t n = (size_t)std::max(2.0, sec * sr); s->ch[0].resize(n); s->ch[1].resize(n);
    for (size_t i = 0; i < n; i++) { const double t = i / sr, b = std::fmod(t, .5); s->ch[0][i] = (float)(.2 * std::sin(kP * hz * t) + (b < .02 ? .2 * std::sin(kP * 1500 * t) * std::sin(kP / 2 * b / .02) : 0)); s->ch[1][i] = (float)(.2 * std::sin(kP * hz * 1.5 * t)); }
    return s;
}
Project blank(double tempo) {
    Project p; p.tempo = tempo; p.tracks.resize(16);
    for (int i = 0; i < 9; i++) { PInsert m {}; m.name = "i"; m.vol = .8f; m.width = 1; m.fx.resize(8); if (i) m.sends[0] = .8f; p.inserts.push_back(m); }
    return p;
}
PEnv env(const char* id, std::vector<std::pair<double, float>> pts) { PEnv e; e.param = id; const ParamDef& d = *clipParam(id); for (auto& [t, v] : pts) e.pts.push_back({ t, d.norm(v), 0, false, false }); return e; }
void tempoAuto(Project& p, std::vector<std::pair<double, double>> pts) {
    PAuto a {}; a.id = "t"; a.target = "tempo"; a.addr = p.resolve("tempo"); double end = 0; for (auto& [t, bpm] : pts) { a.pts.push_back({ t, (float)((bpm - 20) / 280), 0, false, false }); end = t; }
    a.len = end; p.autos.push_back(a); PClip c {}; c.type = PClip::Auto; c.ref = (int)p.autos.size() - 1; c.t = 0; c.d = end; c.track = 15; p.clips.push_back(c);
}
struct Kinds { bool warp = false, keep = false, curves = false, speed = false, pitchEnv = false, stretch = false, rev = false; };
Project randomProject(uint32_t seed, Kinds& k) {
    Rnd r(seed); Project p = blank(r.in(90, 160));
    const int n = 1 + r.n(4);
    for (int i = 0; i < n; i++) {
        const std::string id = "s" + std::to_string(i); const double sr = r.p(.3) ? 48000 : 44100, sec = r.p(.1) ? r.in(.001, .05) : r.in(3, 20);
        const SamplePtr s = tone(id, sr, sec, 110 * (i + 1) * r.in(1, 1.3)); p.samples[id] = s;
        PClip c {}; c.type = PClip::Audio; c.ref = -1; c.sample = id; c.gain = (float)r.in(.3, 1); c.rate = 1; c.track = i; c.insert = 1 + i; c.uid = newUid();
        c.t = r.p(.5) ? 0 : std::floor(r.in(0, 384)); c.d = r.p(.05) ? 1 : std::floor(r.in(48, 1200)); if (r.p(.2)) c.off = r.in(-96, 200);
        if (r.p(.3)) c.fadeIn = r.in(0, c.d / 2); if (r.p(.3)) c.fadeOut = r.in(0, c.d / 2); c.fadeShape = r.n(2);
        const int mode = r.n(4);
        if (mode == 1) { PSong g; g.bpm = r.in(90, 160); g.first = r.in(0, .3); if (r.p(.4)) for (int b = 0; b < 64; b += 8) g.marks.push_back({ g.first + b * 60 / g.bpm + (b ? r.in(-.03, .03) : 0), (double)b }); p.songs[id] = g; c.warp = true; k.warp = true; c.keepPitch = r.p(.7); k.keep |= c.keepPitch; if (r.p(.2)) c.rate = r.p(.5) ? .5f : 2.f; if (r.p(.2)) c.pitch = (float)(r.n(9) - 4); }
        if (mode == 2) { c.stretch = true; c.rate = (float)r.in(.7, 1.4); c.pitch = (float)(r.n(9) - 4); k.stretch = true; }
        if (mode == 3) { c.pitch = (float)(r.n(9) - 4); c.rate = (float)r.in(.7, 1.4); }
        if (r.p(.2)) { c.reverse = true; k.rev = true; }
        auto curve = [&](const char* nm, double lo, double hi) { c.env.push_back(env(nm, { { 0, (float)r.in(lo, hi) }, { c.d * r.in(.2, .8), (float)r.in(lo, hi) }, { c.d, (float)r.in(lo, hi) } })); k.curves = true; };
        if (r.p(.25)) curve("gain", -20, 0); if (r.p(.2)) curve("pan", -1, 1); if (r.p(.15)) curve("eqL", -30, 6); if (r.p(.1)) curve("eqH", -30, 6); if (r.p(.2)) curve("filter", -.8, .8);
        if (r.p(.15)) { curve("speed", .5, 1.6); k.speed = true; c.keepPitch = r.p(.6); k.keep |= c.keepPitch; }
        if (r.p(.1)) { curve("pitch", -5, 5); k.pitchEnv = true; }
        if (r.p(.2) && c.d > 100) { // cut in two: a joint
            PClip b = c; const double at = std::floor(c.d * r.in(.3, .7)); b.uid = newUid(); b.t = c.t + at; b.d = c.d - at; const TempoMap m(p); b.off = c.warp ? c.off + at * c.rate : c.off + at; c.d = at; c.fadeOut = 0; b.fadeIn = 0; for (auto& e : b.env) for (auto& q : e.pts) q.t -= at; p.clips.push_back(c); p.clips.push_back(b); continue; }
        p.clips.push_back(c);
    }
    if (r.p(.35)) tempoAuto(p, { { 0, p.tempo }, { r.in(96, 600), r.in(90, 160) }, { 1400, r.in(90, 160) } });
    return p;
}
std::string what(const Kinds& k) { return std::string(k.warp ? " warp" : "") + (k.keep ? " keep" : "") + (k.curves ? " curves" : "") + (k.speed ? " speed" : "") + (k.pitchEnv ? " pitch" : "") + (k.stretch ? " stretch" : "") + (k.rev ? " rev" : ""); }
ProjectPtr share(const Project& p) { return std::make_shared<const Project>(p); }
St render(const Project& p, double from = 0, double to = 0, int workers = 0) { RenderOptions o; o.workers = workers; o.tail = .2; o.from = from; o.to = to; Audio a = renderOffline(share(p), o); return { a.l, a.r }; }
struct Live {
    Engine e; St o;
    Live(const Project& p, int workers = 0, double sr = 44100, double at = 0) : e(sr, workers) { e.setMode(Sequencer::Song); e.setProject(share(p)); if (at > 0) e.seek(at); e.play(); }
    void run(size_t frames, int block = 128, uint32_t jitter = 0) { Rng g(jitter); const size_t a = o.l.size(); o.l.resize(a + frames); o.r.resize(a + frames); for (size_t k = 0; k < frames;) { size_t m = jitter ? 1 + (size_t)(g.next() * 500) : (size_t)block; m = std::min(m, frames - k); e.process(&o.l[a + k], &o.r[a + k], (int)m); k += m; } }
};
double diffDb(const St& a, const St& b, size_t from, size_t to, size_t* first = nullptr) {
    to = std::min({ to, a.l.size(), b.l.size() }); double m = 0; if (first) *first = 0;
    for (size_t i = from; i < to; i++) { const double d = std::max(std::abs(a.l[i] - b.l[i]), std::abs(a.r[i] - b.r[i])); if (d > 1e-4 && first && !*first) *first = i; m = std::max(m, d); }
    return 20 * std::log10(m + 1e-12);
}
double rmsDiff(const St& a, const St& b, size_t from, size_t to) { to = std::min({ to, a.l.size(), b.l.size() }); double d = 0, s = 1e-9; for (size_t i = from; i < to; i++) { d += std::pow(a.l[i] - b.l[i], 2); s += (double)a.l[i] * a.l[i]; } return 10 * std::log10(d / s + 1e-12); }
double corner(const St& s, size_t a, size_t b) { double m = 0; for (size_t i = std::max<size_t>(2, a); i < std::min(b, s.l.size()); i++) { m = std::max(m, (double)std::abs(s.l[i] - 2 * s.l[i - 1] + s.l[i - 2])); m = std::max(m, (double)std::abs(s.r[i] - 2 * s.r[i - 1] + s.r[i - 2])); } return m; }
int count() { const char* e = std::getenv("TKK_N"); return e ? std::atoi(e) : 60; }
}

TEST_CASE("ctrl-k: live against offline, block sizes, start in the middle, seek") {
    if (!part("voice")) return;
    int bad = 0; double worstMid[3] = { -999, -999, -999 }, worstSeek = -999; std::string midWhat[3];
    for (int i = 0; i < count(); i++) {
        Kinds k; const Project p = randomProject(100 + i, k);
        const St off = render(p); bool finite = true; for (float v : off.l) finite &= std::isfinite(v);
        const size_t len = std::min<size_t>(off.l.size() > 8900 ? off.l.size() - 8900 : off.l.size(), 6 * 44100);
        Live a(p); a.run(len); Live b(p, 2); b.run(len, 0, 7 + i);
        size_t f1, f2; const double d1 = diffDb(off, a.o, 0, len, &f1), d2 = diffDb(a.o, b.o, 0, len, &f2);
        if (!finite || d1 > -70 || d2 > -70) { bad++; std::printf("[voice] seed %d%s finite %d: live-offline %.1f dB (first %.3f s), jittered blocks+2 workers %.1f dB (first %.3f s)\n", 100 + i, what(k).c_str(), finite, d1, f1 / 44100.0, d2, f2 / 44100.0); }
        // start at tick `at` against the same place of the full rendering
        const double at = 96.0 * (2 + i % 5); const TempoMap m(p); const size_t s = (size_t)std::llround(m.seconds(at) * 44100);
        if (s + 44100 < off.l.size()) {
            const St mid = render(p, at, 0); St cutOff; cutOff.l.assign(off.l.begin() + (long)s, off.l.end()); cutOff.r.assign(off.r.begin() + (long)s, off.r.end());
            const bool stretching = (k.keep && (k.warp || k.speed)) || k.pitchEnv; const int cls = stretching ? 2 : k.warp || k.curves ? 1 : 0;
            const double v = rmsDiff(cutOff, mid, 8820, 44100 * 3); if (v > worstMid[cls]) { worstMid[cls] = v; midWhat[cls] = "seed " + std::to_string(100 + i) + what(k); }
            if (!stretching && v > -40) std::printf("[voice] seed %d%s start at tick %.0f differs %.1f dB rms (max %.1f dB)\n", 100 + i, what(k).c_str(), at, v, diffDb(cutOff, mid, 8820, 44100 * 3));
            if (stretching) { auto e = [&](const St& x) { double q = 1e-12; for (size_t j = 8820; j < std::min<size_t>(x.l.size(), 88200); j++) q += (double)x.l[j] * x.l[j]; return db(q); }; if (std::abs(e(cutOff) - e(mid)) > 1.5) std::printf("[voice] seed %d%s start at %.0f: level differs %.1f dB\n", 100 + i, what(k).c_str(), at, e(mid) - e(cutOff)); }
        }
        // seeks while playing: no corner larger than in the straight rendering
        Live c(p); c.run(22050); c.e.seek(96.0 * (i % 7)); c.run(22050); c.e.seek(10); c.run(22050); const double base = std::max({ corner(off, 0, off.l.size()), .02 }); const double r = corner(c.o, 100, c.o.l.size()) / base; if (r > worstSeek) worstSeek = r;
        if (r > 2.5) std::printf("[voice] seed %d%s: seek corner %.1f x\n", 100 + i, what(k).c_str(), r);
    }
    std::printf("[voice] %d projects, %d mismatches; start-in-middle rms diff worst: plain %.1f dB (%s), shaped %.1f dB (%s), stretched %.1f dB (%s); seek corner max %.1f x\n", count(), bad, worstMid[0], midWhat[0].c_str(), worstMid[1], midWhat[1].c_str(), worstMid[2], midWhat[2].c_str(), worstSeek);
}

TEST_CASE("ctrl-k: edits while playing that change nothing audible yet, and edits that do") {
    if (!part("edits")) return;
    struct Ed { const char* name; bool silentNow; std::function<void(Project&, PClip&)> f; };
    const std::vector<Ed> eds {
        { "nothing", true, [](Project&, PClip&) {} }, { "color", true, [](Project&, PClip& c) { c.color = "#123456"; } }, { "group", true, [](Project&, PClip& c) { c.group = "zz"; } }, { "uid", true, [](Project&, PClip& c) { c.uid = newUid(); } },
        { "longer (end far off)", true, [](Project&, PClip& c) { c.d += 96; } }, { "shorter (end far off)", true, [](Project&, PClip& c) { c.d -= 96; } },
        { "fadeOut added far off", true, [](Project&, PClip& c) { c.fadeOut = 48; } }, { "fadeIn changed (past)", true, [](Project&, PClip& c) { c.fadeIn = 12; } }, { "fadeShape, no fades", true, [](Project&, PClip& c) { c.fadeShape = 1; } },
        { "keepPitch without warp/speed", true, [](Project& p, PClip& c) { if (!c.warp && !clipEnv(c, "speed")) c.keepPitch = !c.keepPitch; } },
        { "curve point far in the future", true, [](Project&, PClip& c) { for (auto& e : c.env) if (e.param == "gain") e.pts.back().v *= .5f; } },
        { "other clip added later", true, [](Project& p, PClip& c) { PClip x = c; x.uid = newUid(); x.t = 3000; x.track = 9; p.clips.push_back(x); } },
        { "tempo automation far ahead", true, [](Project& p, PClip&) { tempoAuto(p, { { 0, p.tempo }, { 2000, p.tempo }, { 2200, p.tempo * 1.1 } }); } },
        { "insert moved", false, [](Project&, PClip& c) { c.insert = 3; } }, { "track", true, [](Project&, PClip& c) { c.track = 7; } },
        { "gain", false, [](Project&, PClip& c) { c.gain = .4f; } }, { "mute", false, [](Project&, PClip& c) { c.mute = true; } }, { "moved later", false, [](Project&, PClip& c) { c.t += 24; } }, { "offset", false, [](Project&, PClip& c) { c.off += 48; } },
        { "pitch", false, [](Project&, PClip& c) { c.pitch += 2; } }, { "rate", false, [](Project&, PClip& c) { c.rate *= 1.2f; } }, { "stretch toggle", false, [](Project&, PClip& c) { c.stretch = !c.stretch; } }, { "reverse toggle", false, [](Project&, PClip& c) { c.reverse = !c.reverse; } },
        { "warp toggle", false, [](Project&, PClip& c) { c.warp = !c.warp; } }, { "keepPitch toggle", false, [](Project&, PClip& c) { c.keepPitch = !c.keepPitch; } },
        { "first speed curve", false, [](Project&, PClip& c) { c.env.push_back(env("speed", { { 0, 1.2f }, { 900, 1.2f } })); } }, { "first pitch curve", false, [](Project&, PClip& c) { c.env.push_back(env("pitch", { { 0, 3 }, { 900, 3 } })); } },
        { "filter curve", false, [](Project&, PClip& c) { c.env.push_back(env("filter", { { 0, -.5f }, { 900, -.5f } })); } }, { "eq curve", false, [](Project&, PClip& c) { c.env.push_back(env("eqL", { { 0, -30 }, { 900, -30 } })); } }, { "curves removed", false, [](Project&, PClip& c) { c.env.clear(); } },
        { "project tempo", false, [](Project& p, PClip&) { p.tempo *= 1.07; } }, { "song grid", false, [](Project& p, PClip& c) { if (p.songs.count(c.sample)) p.songs[c.sample].first += .05; } } };
    const char* modes[] = { "plain", "plain+pitch", "curve", "warp keep", "warp record", "stretch", "reverse" };
    for (int mode = 0; mode < 7; mode++) {
        Project p = blank(120); auto s = tone("x", 44100, 40, 220); auto sm = std::make_shared<Sample>(*s); for (size_t i = 0; i < sm->ch[0].size(); i++) sm->ch[0][i] = sm->ch[1][i] = (float)(.25 * std::sin(kP * 220 * i / 44100.0)); p.samples["x"] = sm;
        PClip c {}; c.type = PClip::Audio; c.ref = -1; c.sample = "x"; c.gain = 1; c.rate = 1; c.t = 0; c.d = 1500; c.insert = 1; c.uid = newUid();
        if (mode == 1) c.pitch = 3; if (mode == 2) c.env = { env("gain", { { 0, -3 }, { 700, -3 }, { 1400, -6 } }) };
        if (mode == 3 || mode == 4) { PSong g; g.bpm = 110; p.songs["x"] = g; c.warp = true; c.keepPitch = mode == 3; } if (mode == 5) { c.stretch = true; c.rate = 1.2f; } if (mode == 6) c.reverse = true;
        p.clips.push_back(c);
        const size_t pre = 2 * 44100, post = 2 * 44100; Live ref(p); ref.run(pre + post);
        const double base = std::max(corner(ref.o, 8820, pre + post), 2e-3);
        for (auto& ed : eds) {
            Project q = p; ed.f(q, q.clips[0]); Live a(p); a.run(pre); a.e.setProject(share(q)); a.run(post);
            const double r = corner(a.o, pre - 100, pre + post) / std::max(base, corner(render(q), 8820, pre + post));
            const double d = diffDb(ref.o, a.o, pre, pre + post);
            if ((ed.silentNow && d > -80) || r > 2.0) std::printf("[edit] %-12s %-30s %s corner %.1f x, differs from unedited %.1f dB\n", modes[mode], ed.name, ed.silentNow ? "SHOULD BE INAUDIBLE" : "", r, d);
        }
    }
}

TEST_CASE("ctrl-k: borders of the source, rates, loop, preview, engine swap, many clips") {
    if (!part("limits")) return;
    // 48 k song on 44.1 device and reverse: pitch and length
    for (auto [file, dev] : { std::pair{ 48000.0, 44100.0 }, { 44100.0, 48000.0 }, { 96000.0, 44100.0 }, { 22050.0, 96000.0 } }) for (int mode = 0; mode < 4; mode++) {
        Project p = blank(120); auto s = std::make_shared<Sample>(); s->sampleRate = file; s->ch[0].resize((size_t)(10 * file)); for (size_t i = 0; i < s->ch[0].size(); i++) s->ch[0][i] = (float)(.4 * std::sin(kP * 1000 * i / file)); p.samples["x"] = s;
        PClip c {}; c.type = PClip::Audio; c.ref = -1; c.sample = "x"; c.gain = 1; c.rate = 1; c.d = 1920; c.insert = 0; if (mode == 1) c.env = { env("gain", { { 0, 0 }, { 960, 0 } }) }; if (mode >= 2) { PSong g; g.bpm = 100; p.songs["x"] = g; c.warp = true; c.keepPitch = mode == 2; } p.clips.push_back(c);
        Live a(p, 0, dev); a.run((size_t)(3 * dev)); int z = 0; size_t first = 0, last = 0; for (size_t i = (size_t)dev; i < a.o.l.size(); i++) if (a.o.l[i - 1] < 0 && a.o.l[i] >= 0) { if (!z) first = i; last = i; z++; }
        const double hz = (z - 1) * dev / (double)(last - first), want = mode == 3 ? 1200 : 1000; if (std::abs(hz / want - 1) > .003) std::printf("[limit] file %.0f device %.0f mode %d: %.1f Hz want %.0f\n", file, dev, mode, hz, want);
    }
    std::printf("[limit] rates checked\n");
    for (int frames : { 1, 2, 20, 127 }) for (int mode = 0; mode < 5; mode++) {
        Project p = blank(120); auto s = std::make_shared<Sample>(); s->sampleRate = 44100; s->ch[0].assign((size_t)frames, .5f); p.samples["x"] = s; PSong g; g.bpm = 120; p.songs["x"] = g;
        PClip c {}; c.type = PClip::Audio; c.ref = -1; c.sample = "x"; c.gain = 1; c.rate = 1; c.d = 400; c.t = 1; if (mode == 1) c.warp = true; if (mode == 2) { c.warp = true; c.keepPitch = false; c.off = -50; } if (mode == 3) { c.off = 5000; } if (mode == 4) { c.stretch = true; c.rate = 1.3f; c.reverse = true; } p.clips.push_back(c);
        const St o = render(p); double pk = 0; bool fin = true; for (float v : o.l) { fin &= std::isfinite(v); pk = std::max(pk, (double)std::abs(v)); } if (!fin || pk > .8) std::printf("[limit] %d frame sample mode %d: finite %d peak %.2f\n", frames, mode, fin, pk);
    }
    std::printf("[limit] tiny samples checked\n");
    // loop and preview range: corners at the wrap
    for (int mode = 0; mode < 3; mode++) {
        Project p = blank(120); auto s = std::make_shared<Sample>(); s->sampleRate = 44100; s->ch[0].resize(30 * 44100); for (size_t i = 0; i < s->ch[0].size(); i++) s->ch[0][i] = (float)(.4 * std::sin(kP * 220 * i / 44100.0)); p.samples["x"] = s; PSong g; g.bpm = 117; p.songs["x"] = g;
        PClip c {}; c.type = PClip::Audio; c.ref = -1; c.sample = "x"; c.gain = 1; c.rate = 1; c.d = 1500; if (mode) { c.warp = true; c.keepPitch = mode == 2; } p.clips.push_back(c);
        const St o = render(p); const double base = corner(o, 8820, 88200);
        Project l = p; l.loopOn = true; l.loopA = 96; l.loopB = 192; Live a(l); a.e.setLoop(true); a.run(4 * 44100);
        Live v(p); v.e.setPreviewRange(96, 192); v.run(4 * 44100);
        double e = 0; for (size_t i = 100000; i < a.o.l.size(); i++) e += (double)a.o.l[i] * a.o.l[i];
        std::printf("[limit] mode %d loop corner %.1f x, preview %.1f x, loop level %.1f dB\n", mode, corner(a.o, 22050, a.o.l.size()) / base, corner(v.o, 22050, v.o.l.size()) / base, db(e / (double)(a.o.l.size() - 100000)));
    }
    // engine swap: a structural change (new insert effect) while clips play
    {
        Kinds k; Project p = randomProject(105, k); Live a(p); a.run(44100); Project q = p; q.inserts[1].fx[0] = { "f", "gain", "{}", true, 1, Defs::get().effects.at("gain").defaults() }; a.e.setProject(share(q)); a.run(44100);
        std::printf("[limit] swap with new effect: corner %.1f x of the straight rendering\n", corner(a.o, 100, a.o.l.size()) / std::max(.01, corner(render(q), 0, 88200)));
    }
}

TEST_CASE("ctrl-k: what the stretcher leaves between drum hits") {
    if (!part("smear")) return;
    const St src = drums(12); const SamplePtr s = sampleOf(src);
    auto gap = [](const St& x, double speed) { double e = 0; int n = 0; for (int k = 4; k < 40; k++) { const size_t a = (size_t)((k * .25 + .17) * 44100 / speed), b = a + (size_t)(.06 * 44100 / speed); if (b >= x.l.size()) break; double q = 0; for (size_t i = a; i < b; i++) q += (double)x.l[i] * x.l[i]; e += db(q / (double)(b - a)); n++; } return e / n; };
    for (const double sp : { .8, .92, 1.08, 1.25 }) std::printf("[smear] %.2f: level 170..230 ms after each hit: source %.1f dB, realtime %.1f, offline %.1f\n", sp, gap(src, 1), gap(live(s, sp), sp), gap(offline(s, sp), sp));
}
