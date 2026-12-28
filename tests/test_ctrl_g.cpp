// Controller G: transitions on random pairs of songs. Own measurements, no helpers of the workers. Prints findings; opt-in (TKG=1, TKG_N = number of cases).
#include "doctest.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include "tk/engine.h"
#include "tk/ops.h"
#include "tk/remix.h"
#include "tk/transitions.h"
using namespace tk;

namespace {
constexpr double kPi2 = 6.283185307179586;
constexpr int kBar = 4 * kPPQ;
struct Rnd { Rng g; explicit Rnd(uint32_t s) : g(s) {} double u() { return g.next(); } double in(double a, double b) { return a + (b - a) * u(); } int n(int k) { return (int)(u() * k) % k; } bool p(double x) { return u() < x; } };

struct SongG { double bpm = 128, sr = 44100, first = 0; int beats = 128; bool grid = true, drift = false, click = true; int root = 9; bool minor = true; PSong song; std::vector<double> at; /* seconds of beat k */ };
/** beats at known times: a short 3 kHz burst (easy to find after stretching), a low tone on the off-beat, quiet chord */
SamplePtr build(SongG& g) {
    PSong s; s.bpm = g.bpm; s.first = g.first; s.root = g.root; s.minor = g.minor;
    g.at.clear(); double t = g.first;
    if (g.drift) s.marks.push_back({ t, 0 });
    for (int k = 0; k <= g.beats; k++) {
        g.at.push_back(t);
        const double local = g.drift ? g.bpm * (1 + .03 * std::sin(k / 23.0)) : g.bpm;
        t += 60 / local;
        if (g.drift) s.marks.push_back({ t, (double)k + 1 });
    }
    if (g.beats >= 64) s.sections = { { 0, "Intro" }, { 32, "Drop" }, { (double)(g.beats - 32), "Outro" } };
    g.song = s;
    auto m = std::make_shared<Sample>(); m->sampleRate = g.sr; const int n = (int)std::ceil(g.at.back() * g.sr); m->ch[0].assign((size_t)n, 0.f);
    for (int i = 0; i < n; i++) { const double x = i / g.sr; m->ch[0][(size_t)i] = (float)(.04 * std::sin(kPi2 * 440 * x) + .03 * std::sin(kPi2 * 660 * x)); }
    for (int k = 0; k < g.beats; k++) {
        const double b0 = g.at[(size_t)k], len = g.at[(size_t)k + 1] - b0;
        if (g.click) for (int i = 0; i < (int)(.008 * g.sr); i++) { const size_t j = (size_t)std::llround(b0 * g.sr) + (size_t)i; const double x = i / g.sr; if (j < (size_t)n) m->ch[0][j] += (float)(.6 * std::sin(kPi2 * 3000 * x) * std::sin(kPi2 / 2 * x / .008)); }
        for (int i = (int)((b0 + .45 * len) * g.sr); i < (int)((b0 + .95 * len) * g.sr) && i < n; i++) { const double x = i / g.sr - b0 - .45 * len; m->ch[0][(size_t)i] += (float)(.25 * std::sin(kPi2 * 70 * x) * (std::min)({ 1.0, x * 50, (.5 * len - x) * 50 })); }
    }
    return m;
}
int64_t put(Project& p, const std::string& id, const SamplePtr& smp, const SongG& g, int track, double t) {
    p.samples[id] = smp; if (g.grid) p.songs[id] = g.song;
    PClip c {}; c.type = PClip::Audio; c.track = track; c.ref = -1; c.sample = id; c.t = t; c.gain = 1; c.rate = 1; c.insert = 1; c.uid = newUid();
    c.d = smp->seconds() * p.tempo * kPPQ / 60;
    ops::growTracks(p, track + 1); p.clips.push_back(c); return c.uid;
}
const PClip* find(const Project& p, int64_t id) { for (auto& c : p.clips) if (c.uid == id) return &c; return nullptr; }
PClip* find(Project& p, int64_t id) { for (auto& c : p.clips) if (c.uid == id) return &c; return nullptr; }

std::string dump(const Project& p) {
    std::string s; char b[400];
    std::snprintf(b, sizeof b, "tempo %.6f\n", p.tempo); s += b;
    std::vector<std::string> lines;
    for (auto& c : p.clips) {
        std::snprintf(b, sizeof b, "%s ty%d tr%d t%.4f d%.4f off%.4f g%.5f pi%.3f r%.5f fi%.4f fo%.4f fs%d w%d st%d rev%d kp%d", c.sample.c_str(), (int)c.type, c.track, c.t, c.d, c.off, c.gain, c.pitch, c.rate, c.fadeIn, c.fadeOut, c.fadeShape, c.warp, c.stretch, c.reverse, c.keepPitch);
        std::string l = b;
        std::vector<std::string> es;
        for (auto& e : c.env) { if (isRecord(e)) continue; std::string x = " " + e.param + "["; for (auto& q : e.pts) { std::snprintf(b, sizeof b, "%.3f:%.4f%s%s,", q.t, q.v, q.smooth ? "s" : "", q.hold ? "h" : ""); x += b; } es.push_back(x + "]"); }
        std::sort(es.begin(), es.end()); for (auto& e : es) l += e;
        if (c.type == PClip::Auto && c.ref >= 0 && c.ref < (int)p.autos.size()) { l += " auto " + p.autos[(size_t)c.ref].name; for (auto& q : p.autos[(size_t)c.ref].pts) { std::snprintf(b, sizeof b, " %.3f:%.5f", q.t, q.v); l += b; } }
        lines.push_back(l);
    }
    std::sort(lines.begin(), lines.end()); for (auto& l : lines) s += l + "\n"; return s;
}
std::string firstDiff(const std::string& a, const std::string& b) {
    size_t i = 0; while (i < a.size() && i < b.size() && a[i] == b[i]) i++;
    if (i == a.size() && i == b.size()) return "";
    const size_t from = i > 60 ? i - 60 : 0; return "got ..." + a.substr(from, 150) + " | want ..." + b.substr(from, 150);
}
std::vector<std::string> broken(const Project& p) {
    std::vector<std::string> o; auto bad = [&](const std::string& s) { o.push_back(s); };
    for (size_t i = 0; i < p.clips.size(); i++) {
        const auto& c = p.clips[i];
        if (!std::isfinite(c.t + c.d + c.off + c.fadeIn + c.fadeOut + c.rate + c.gain)) bad("non-finite clip");
        if (c.d < 1 - 1e-9) bad("d<1"); if (c.t < -1e-9) bad("t<0"); if (c.track < 0 || c.track >= (int)p.tracks.size()) bad("track");
        if (c.fadeIn < 0 || c.fadeOut < 0) bad("fade<0"); if (c.fadeIn > c.d + 1) bad("fadeIn>d"); if (c.fadeOut > c.d + 1) bad("fadeOut>d");
        if (c.type == PClip::Auto && (c.ref < 0 || c.ref >= (int)p.autos.size())) bad("auto ref");
        std::map<std::string, int> names;
        for (auto& e : c.env) { if (isRecord(e)) continue; if (++names[e.param] > 1) bad("two curves " + e.param); double last = -1e300; for (auto& q : e.pts) { if (!(q.v >= 0 && q.v <= 1) || !std::isfinite(q.t)) bad("point " + e.param); if (q.t < last) bad("unsorted " + e.param); last = q.t; } }
        for (size_t k = i + 1; k < p.clips.size(); k++) { const auto& x = p.clips[k]; if (x.track == c.track && x.t < c.t + c.d - .01 && x.t + x.d > c.t + .01) bad("overlap on a track"); }
    }
    for (auto& a : p.autos) if (a.id.rfind("tx-", 0) == 0) { bool used = false; for (auto& c : p.clips) if (c.type == PClip::Auto && c.ref >= 0 && c.ref < (int)p.autos.size() && p.autos[(size_t)c.ref].id == a.id) used = true; if (!used) bad("orphan tempo automation"); }
    return o;
}
/** which beat of the file is heard at project tick t; false: clip silent or not mappable */
bool beatAtTick(const Project& p, const TempoMap& m, const PClip& c, const SongG& g, double t, double& beat) {
    if (t < c.t - 1e-6 || t > c.t + c.d + 1e-6) return false;
    beat = beatAt(g.song, ClipTime(p, c, m).source(t - c.t)); return true;
}
double frac(double x) { return x - std::floor(x + .5); }

struct Case { Project p; int64_t a, b; SongG sa, sb; std::string what; };
Case random(uint32_t seed, bool allowNoGrid = true) {
    Rnd r(seed); Case x { *Project::empty(), 0, 0, {}, {}, {} };
    for (SongG* g : { &x.sa, &x.sb }) {
        g->bpm = r.in(70, 175); g->beats = r.p(.12) ? 4 + 4 * r.n(5) : 64 + 16 * r.n(7);
        g->sr = r.p(.25) ? (r.p(.5) ? 48000 : r.p(.5) ? 96000 : 22050) : 44100;
        g->first = r.p(.25) ? r.in(.05, 1.5) : 0; g->drift = r.p(.2); g->root = r.n(12); g->minor = r.p(.6); g->grid = !(allowNoGrid && r.p(.07));
    }
    if (r.p(.15)) x.sb.bpm = x.sa.bpm * (r.p(.5) ? 2 : .5); x.sb.bpm = std::clamp(x.sb.bpm, 70.0, 175.0);
    const bool same = r.p(.07); if (same) x.sb = x.sa;
    const auto ma = build(x.sa); if (same) x.sb = x.sa; const auto mb = same ? ma : build(x.sb);
    x.p.tempo = r.p(.6) ? x.sa.bpm : r.in(80, 160);
    const bool warpedA = r.p(.3);
    x.a = put(x.p, "a", ma, x.sa, 0, r.p(.3) ? r.in(0, 8 * kBar) : 0);
    const double aEnd = find(x.p, x.a)->t + find(x.p, x.a)->d;
    const bool reversedOrder = r.p(.1), sameTrack = r.p(.2);
    const double bt = reversedOrder ? 0 : sameTrack ? aEnd + r.in(0, 4 * kBar) : r.p(.3) ? (std::max)(0.0, aEnd - r.in(0, 16 * kBar)) : aEnd + r.in(0, 40 * kBar);
    x.b = put(x.p, same ? "a" : "b", mb, x.sb, sameTrack && !reversedOrder ? 0 : 1 + r.n(2), bt);
    if (warpedA && x.sa.grid) mix::beatSync(x.p, x.a);
    if (r.p(.15)) { auto* c = find(x.p, x.a); if (c->d > 8 * kBar) { const double at = c->t + std::floor(c->d / kBar / 3) * kBar; auto rest = remix::cut(x.p, x.a, { at }); if (!rest.empty()) x.a = rest[0]; x.what += " a-precut"; } }
    char t[160]; std::snprintf(t, sizeof t, "seed %u bpm %.1f->%.1f beats %d/%d sr %.0f/%.0f first %.2f/%.2f drift %d%d grid %d%d proj %.1f%s%s%s", seed, x.sa.bpm, x.sb.bpm, x.sa.beats, x.sb.beats, x.sa.sr, x.sb.sr, x.sa.first, x.sb.first, x.sa.drift, x.sb.drift, x.sa.grid, x.sb.grid, x.p.tempo, same ? " SAME" : "", sameTrack ? " sametrack" : "", reversedOrder ? " reversed-order" : "");
    x.what = t + x.what; return x;
}
mix::Spec randomSpec(Rnd& r) {
    mix::Spec s; s.kind = (mix::Spec::Kind)r.n(mix::Spec::count); if (r.p(.3)) s.length = (1 + r.n(32)) * (r.p(.1) ? kPPQ : kBar);
    s.sync = !r.p(.1); s.ramp = !r.p(.15); s.matchKey = r.p(.3); s.amount = (float)r.u();
    if (r.p(.2)) s.exit = r.in(-10, 260); if (r.p(.2)) s.entry = r.in(-10, 200); return s;
}
std::string specText(const mix::Spec& s) { char t[160]; std::snprintf(t, sizeof t, "kind %d len %.0f sync %d ramp %d key %d amt %.2f exit %.1f entry %.1f", (int)s.kind, s.length, s.sync, s.ramp, s.matchKey, s.amount, s.exit, s.entry); return t; }
struct Tally { std::map<std::string, std::pair<int, std::string>> m; void add(const std::string& k, const std::string& ex) { auto& e = m[k]; if (!e.first) e.second = ex; e.first++; }
    void print(const char* head) { std::printf("== %s: %zu kinds of problem\n", head, m.size()); for (auto& [k, v] : m) std::printf("  %4dx %s\n        e.g. %s\n", v.first, k.c_str(), v.second.c_str()); } };
}

TEST_CASE("ctrl-g: random pairs, invariants, rerun, user curves, save") {
    if (!std::getenv("TKG")) return;      // diagnosis, minutes long: run with TKG=1
    Tally t; int n = std::getenv("TKG_N") ? std::atoi(std::getenv("TKG_N")) : 300, empty = 0;
    for (int i = 0; i < n; i++) {
        Case c = random(1000 + i); Rnd r(9000 + i);
        const bool user = r.p(.3);
        if (user) { auto* a = find(c.p, c.a); ops::setEnv(*a, "gain", { { 0, .6f, 0, false, false }, { a->d * .1, .7f, 0, false, false } }); }
        const Project base = c.p;
        const auto s1 = randomSpec(r), s2 = randomSpec(r);
        const std::string ctx = c.what + " | " + specText(s1) + " then " + specText(s2);
        Project x = base; const auto made = mix::transition(x, c.a, c.b, s1);
        if (made.empty()) { empty++; if (dump(x) != dump(base)) t.add("empty result but project changed", ctx); continue; }
        for (auto& e : broken(x)) t.add("invariant after one run: " + e, c.what + " | " + specText(s1));
        Project again = x; mix::transition(again, c.a, c.b, s1); if (!firstDiff(dump(again), dump(x)).empty()) t.add("same spec twice differs", c.what + " | " + specText(s1) + " :: " + firstDiff(dump(again), dump(x)));
        Project two = x; mix::transition(two, c.a, c.b, s2); Project fresh = base; mix::transition(fresh, c.a, c.b, s2);
        // a kept length is part of the pair's history by design: compare with it given
        if (s2.length > 0 && !firstDiff(dump(two), dump(fresh)).empty()) t.add("rerun differs from fresh (length given)", ctx + " :: " + firstDiff(dump(two), dump(fresh)));
        if (s2.length == 0) { mix::Spec e = s2; e.length = s1.length; Project f2 = base; mix::transition(f2, c.a, c.b, e); if (!firstDiff(dump(two), dump(fresh)).empty() && !firstDiff(dump(two), dump(f2)).empty()) t.add("rerun differs from fresh", ctx + " :: " + firstDiff(dump(two), dump(fresh))); }
        for (auto& e : broken(two)) t.add("invariant after rerun: " + e, ctx);
        // through the file
        try { const auto loaded = Project::load(x.save()); Project q = *loaded; int64_t a = 0, b = 0;
            for (size_t k = 0; k < x.clips.size() && k < q.clips.size(); k++) { if (x.clips[k].uid == c.a) a = q.clips[k].uid; if (x.clips[k].uid == c.b) b = q.clips[k].uid; }
            mix::Spec s3 = s2; if (s3.length == 0) s3.length = 4 * kBar;
            Project m = x; mix::transition(m, c.a, c.b, s3); mix::transition(q, a, b, s3);
            if (q.clips.size() != m.clips.size()) t.add("rerun after save/load: clip count differs", ctx);
        } catch (std::exception& e) { t.add(std::string("save/load throws ") + e.what(), ctx); }
    }
    std::printf("cases %d, no transition %d\n", n, empty); t.print("structure");
}

TEST_CASE("ctrl-g: alignment of beats, bars and phrases, tempo ramp") {
    if (!std::getenv("TKG")) return;      // diagnosis, minutes long: run with TKG=1
    Tally t; int n = std::getenv("TKG_N") ? std::atoi(std::getenv("TKG_N")) : 300;
    const char* kn[] = { "blend", "bass", "filter", "echo", "brake", "spin", "roll", "cut" };
    std::map<int, std::vector<double>> lens; int ramps = 0; double worstPerBeat = 0, worstStretch = 1; std::string wr, ws; int overlapN = 0, phraseB = 0, phraseA = 0, barOk = 0, startN = 0;
    for (int i = 0; i < n; i++) {
        Case c = random(5000 + i, false); Rnd r(100 + i);
        mix::Spec s; s.kind = (mix::Spec::Kind)r.n(mix::Spec::count); if (r.p(.3)) s.length = (1 << r.n(5)) * kBar;
        Project x = c.p; if (mix::transition(x, c.a, c.b, s).empty()) continue;
        const PClip* a = find(x, c.a); const PClip* b = find(x, c.b); if (!a || !b) { t.add("clip gone", c.what); continue; }
        const TempoMap m(x); const bool over = s.kind <= mix::Spec::Filter; const std::string ctx = c.what + " | " + specText(s);
        const double S = b->t, E = a->t + a->d;
        if (over) {
            const double L = E - S;
            if (L <= 0) t.add(std::string("overlap kind without overlap: ") + kn[s.kind], ctx);
            else {
                overlapN++; lens[(int)s.kind].push_back(L / kBar);
                if (L < kBar * 4 - 1) t.add("overlap shorter than 4 bars", ctx + " L bars " + std::to_string(L / kBar));
                double worst = 0; for (double q = S + 1; q < E; q += kPPQ) { double ba, bb; if (beatAtTick(x, m, *a, c.sa, q, ba) && beatAtTick(x, m, *b, c.sb, q, bb)) { const double ms = std::abs(frac(ba - bb)) * 60000 / m.bpm(q) / (b->rate > 1.5 || a->rate > 1.5 ? 1 : 1); if (a->rate == b->rate) worst = (std::max)(worst, ms); else worst = (std::max)(worst, std::abs(frac(ba * (b->rate / a->rate) - bb)) < std::abs(frac(ba - bb)) ? 0.0 : (std::min)(ms, std::abs(frac((ba - bb) / (std::max)(1.0, (double)(std::max)(a->rate, b->rate))) ) * 60000 / m.bpm(q))); } }
                if (worst > 3 && a->rate == b->rate) t.add("beats apart > 3 ms in overlap", ctx + " ms " + std::to_string(worst));
            }
        } else if (std::abs(S - E) > 1 && std::abs(frac((S - E) / kPPQ)) > 1e-3) t.add(std::string("b does not start where a ends: ") + kn[s.kind], ctx + " gap ticks " + std::to_string(S - E));
        // bar lines: beat 0 mod 4 of each song on a project bar line while heard
        double ba, bb; startN++;
        if (beatAtTick(x, m, *b, c.sb, b->t + 1, bb)) { bb -= 1.0 / kPPQ * b->rate; const double tickOfBar = b->t + (std::ceil(bb / 4 - 1e-4) * 4 - bb) * kPPQ / b->rate; if (std::abs(std::remainder(tickOfBar, (double)kBar)) > 3) t.add("song b bar line off project bar", ctx + " ticks " + std::to_string(std::remainder(tickOfBar, (double)kBar))); else barOk++;
            const double mod = std::fmod(bb + 800, 32.0 * (std::max)(1.f, 1.f)); if (mod < .1 || 32 - mod < .1) phraseB++; }
        if (beatAtTick(x, m, *a, c.sa, a->t + a->d * .5, ba)) { const double tb = a->t + a->d * .5 + (std::ceil(ba / 4) * 4 - ba) * kPPQ / a->rate; if (std::abs(std::remainder(tb, (double)kBar)) > 3) t.add("song a bar line off project bar", ctx + " ticks " + std::to_string(std::remainder(tb, (double)kBar))); }
        if (over && beatAtTick(x, m, *a, c.sa, S, ba)) { const double mod = std::fmod(ba + 800, 8.0); if (mod < .1 || 8 - mod < .1) phraseA++; }
        // tempo
        double last = m.bpm(S - kPPQ < 0 ? 0 : S - kPPQ), maxStep = 0; const double from = (std::max)(0.0, (std::min)(S, E) - kBar);
        last = m.bpm(from); for (double q = from + kPPQ; q < E + kBar; q += kPPQ) { const double v = m.bpm(q); maxStep = (std::max)(maxStep, std::abs(v - last) / last); last = v; }
        if (maxStep > 1e-4) { ramps++; if (maxStep > worstPerBeat) { worstPerBeat = maxStep; wr = ctx + " overlap bars " + std::to_string((E - S) / kBar); } }
        for (const PClip* q : { a, b }) { const SongG& g = q == a ? c.sa : c.sb; if (!q->warp) continue; const double k = m.bpm(q == a ? E - 1 : S + 1) * q->rate / g.bpm; const double f = k > 1 ? k : 1 / k; if (f > worstStretch) { worstStretch = f; ws = ctx; } }
    }
    std::printf("overlaps %d: a at 8-beat boundary at start %d, b at 32-beat phrase at start %d of %d, b bar ok %d\n", overlapN, phraseA, phraseB, startN, barOk);
    std::printf("tempo ramps %d, worst change per beat %.2f %% (%s)\n", ramps, worstPerBeat * 100, wr.c_str());
    std::printf("worst stretch factor during mix %.3f (%s)\n", worstStretch, ws.c_str());
    for (auto& [k, v] : lens) { std::sort(v.begin(), v.end()); std::printf("kind %d overlap bars min %.2f median %.2f max %.2f\n", k, v.front(), v[v.size() / 2], v.back()); }
    t.print("alignment");
}


// ---------------------------------------------------------------- rendered audio
namespace {
Audio render(const Project& p, double from, double to, const std::string& only = "") {
    Project q = p; if (!only.empty()) for (auto& c : q.clips) if (c.type == PClip::Audio && c.sample != only) c.mute = true;
    RenderOptions o; o.from = from; o.to = to; o.tail = 0; o.workers = 0; return renderOffline(std::make_shared<Project>(q), o);
}
double rmsDb(const std::vector<float>& v, size_t a, size_t b) { b = (std::min)(b, v.size()); double s = 1e-12; for (size_t i = a; i < b; i++) s += (double)v[i] * v[i]; return 10 * std::log10(s / (double)(b > a ? b - a : 1)); }
std::vector<float> band(const std::vector<float>& v, Svf::Type type, float hz, int passes) { std::vector<float> o = v; for (int k = 0; k < passes; k++) { Svf f; f.set(type, hz, type == Svf::BP ? 2.f : -3.f, 0, 44100); for (auto& x : o) x = f.tick(x, 0); } return o; }
/** times (seconds) of the 3 kHz bursts: centre of gravity of the energy around each envelope peak */
std::vector<double> bursts(const std::vector<float>& v) {
    std::vector<float> h = band(v, Svf::BP, 3000, 2); std::vector<double> env(h.size()); double e = 0; for (size_t i = 0; i < h.size(); i++) { e += .02 * ((double)h[i] * h[i] - e); env[i] = e; }
    double top = 0; for (double x : env) top = (std::max)(top, x); std::vector<double> o;
    for (size_t i = 1; i < env.size();) { if (env[i] > top * .03) { double s = 0, w = 0; const size_t a = i, b = (std::min)(env.size(), i + 900); for (size_t k = a; k < b; k++) { s += env[k] * (double)k; w += env[k]; } o.push_back(s / w / 44100); i = a + 6000; } else i++; }
    return o;
}
double nearest(const std::vector<double>& v, double t) { double best = 1e9; for (double o : v) if (std::abs(o - t) < std::abs(best)) best = o - t; return best; }
}

TEST_CASE("ctrl-g: rendered beats, loudness, bass") {
    if (!std::getenv("TKG")) return;      // diagnosis, minutes long: run with TKG=1
    const char* kn[] = { "blend", "bass", "filter", "echo", "brake", "spin", "roll", "cut" };
    int n = std::getenv("TKG_N") ? std::atoi(std::getenv("TKG_N")) : 40, first = std::getenv("TKG_FROM") ? std::atoi(std::getenv("TKG_FROM")) : 0;
    for (int i = first; i < first + n; i++) {
        Case c = random(20000 + i, false); Rnd r(i);
        c.sa.drift = c.sa.drift; if (c.sa.beats < 64 || c.sb.beats < 64) continue; if (std::string(c.what).find("SAME") != std::string::npos) continue;
        mix::Spec s; s.kind = (mix::Spec::Kind)(i % mix::Spec::count);
        Project x = c.p; if (mix::transition(x, c.a, c.b, s).empty()) continue;
        const PClip a = *find(x, c.a), b = *find(x, c.b); const TempoMap m(x); const bool over = s.kind <= mix::Spec::Filter;
        const double S = b.t, E = a.t + a.d, from = (std::max)(0.0, (std::min)(S, E) - 4 * kBar), to = (std::max)(S, E) + 4 * kBar;
        const auto all = render(x, from, to), ra = render(x, from, to, "a"), rb = render(x, from, to, "b");
        auto sec = [&](double t) { return m.seconds(t) - m.seconds(from); }; auto at = [&](double t) { return (size_t)std::llround((std::max)(0.0, sec(t)) * 44100); };
        // beats of each song against the project grid (burst centre in the source is about 4.5 ms after the beat)
        std::vector<double> ea, eb; const auto oa = bursts(ra.l), ob = bursts(rb.l);
        auto errors = [&](const std::vector<double>& o, double lo, double hi, std::vector<double>& out) { for (double sc : o) { const double t = m.tick(m.seconds(from) + sc - .0045); if (t > lo && t < hi) out.push_back(std::remainder(t, (double)kPPQ) * 60000 / (m.bpm(t) * kPPQ)); } };
        errors(oa, over ? S : E - 4 * kBar, over ? E : a.t + a.d - (s.kind == mix::Spec::Brake ? kBar : 0), ea); errors(ob, S, S + 8 * kBar, eb);
        auto worst = [](std::vector<double> v) { double w = 0; for (double q : v) w = (std::max)(w, std::abs(q)); return w; };
        auto mean = [](const std::vector<double>& v) { double s = 0; for (double q : v) s += q; return v.empty() ? 0 : s / (double)v.size(); };
        double apart = 0; int both = 0; if (over) for (double q = std::ceil((S + 1) / kPPQ) * kPPQ; q < E; q += kPPQ) { const double da = nearest(oa, sec(q) + .0045), db = nearest(ob, sec(q) + .0045); if (std::abs(da) < .06 && std::abs(db) < .06) { apart = (std::max)(apart, std::abs(da - db) * 1000); both++; } }
        // loudness per bar against the solo songs before and after; bass against one full bass
        const double la = rmsDb(ra.l, at(from), at((std::min)(S, E - kBar))), lb = rmsDb(rb.l, at((std::max)(E, S + kBar)), at(to));
        double lo = 99, hi = -99; const double z0 = (std::min)(S, E), z1 = (std::max)(S, E) + kBar;
        for (double q = z0 - kBar; q < z1; q += kBar) { const double v = rmsDb(all.l, at(q), at(q + kBar)) - (std::max)(la, lb); const double w = rmsDb(all.l, at(q), at(q + kBar)) - (std::min)(la, lb); lo = (std::min)(lo, w); hi = (std::max)(hi, v); }
        const auto low = band(all.l, Svf::LP, 130, 2), lowA = band(ra.l, Svf::LP, 130, 2), lowB = band(rb.l, Svf::LP, 130, 2);
        const double bref = (std::max)(rmsDb(lowA, at(from), at((std::min)(S, E - kBar))), rmsDb(lowB, at((std::max)(E, S + kBar)), at(to)));
        double bhi = -99, blo = 99, dbl = -99; for (double q = z0 - kBar; q < z1; q += kBar) { const double v = rmsDb(low, at(q), at(q + kBar)) - bref; bhi = (std::max)(bhi, v); blo = (std::min)(blo, v); if (over) dbl = (std::max)(dbl, (std::min)(rmsDb(lowA, at(q), at(q + kBar)), rmsDb(lowB, at(q), at(q + kBar))) - bref); }
        double pk = 0; for (float v : all.l) pk = (std::max)(pk, (double)std::abs(v));
        std::printf("[au] %-6s seed %d %.0f->%.0f ovl %.1f bars | a %d beats mean %+.1f worst %.1f ms, b %d mean %+.1f worst %.1f, apart %.1f (%d) | loud %+.1f..%+.1f | bass %+.1f..%+.1f weaker %.1f | peak %.2f%s%s\n", kn[s.kind], 20000 + i, c.sa.bpm, c.sb.bpm, over ? (E - S) / kBar : 0.0,
            (int)ea.size(), mean(ea), worst(ea), (int)eb.size(), mean(eb), worst(eb), apart, both, lo, hi, blo, bhi, dbl, pk, c.sa.drift || c.sb.drift ? " drift" : "", c.sa.sr != 44100 || c.sb.sr != 44100 ? " sr" : "");
    }
}

TEST_CASE("ctrl-g: clicks in rendered transitions with smooth material") {
    if (!std::getenv("TKG")) return;      // diagnosis, minutes long: run with TKG=1
    const char* kn[] = { "blend", "bass", "filter", "echo", "brake", "spin", "roll", "cut" };
    std::map<int, std::pair<double, int>> worst;
    int n = std::getenv("TKG_N") ? std::atoi(std::getenv("TKG_N")) : 40;
    for (int i = 0; i < n; i++) {
        Case c = random(30000 + i, false); if (c.sa.beats < 64 || c.sb.beats < 64) continue;
        c.sa.click = c.sb.click = false; const auto ma = build(c.sa); const auto mb = build(c.sb); c.p.samples["a"] = ma; if (c.p.samples.count("b")) c.p.samples["b"] = mb;
        auto jump = [](const std::vector<float>& v) { double m = 0; size_t at = 0; for (size_t i = 2; i < v.size(); i++) { const double d = std::abs(v[i] - 2 * v[i - 1] + v[i - 2]); if (d > m) { m = d; at = i; } } return std::make_pair(m, at); };
        mix::Spec s; s.kind = (mix::Spec::Kind)(i % mix::Spec::count);
        Project x = c.p; if (mix::transition(x, c.a, c.b, s).empty()) continue;
        const PClip a = *find(x, c.a), b = *find(x, c.b); const double S = b.t, E = a.t + a.d, from = (std::max)(0.0, (std::min)(S, E) - 3 * kBar), to = (std::max)(S, E) + 3 * kBar;
        const auto all = render(x, from, to); const auto [j, at] = jump(all.l);
        const double own = .004;          // the loudest corner of the material itself stays below this (70 Hz .25, 440/660 Hz)
        auto& w = worst[(int)s.kind]; if (j / own > w.first) w = { j / own, 30000 + i };
        if (j / own > 3) { const TempoMap m(x); std::printf("[click] %s seed %d corner %.4f at %.3f bars after S, E at %.3f\n", kn[s.kind], 30000 + i, j, (m.tick(m.seconds(from) + (double)at / 44100) - S) / kBar, (E - S) / kBar); }
    }
    for (auto& [k, v] : worst) std::printf("[clickmax] %-6s %.1f x (seed %d)\n", kn[k], v.first, v.second);
}

TEST_CASE("ctrl-g: chain, reversed order chain, edits after a transition") {
    if (!std::getenv("TKG")) return;      // diagnosis, minutes long: run with TKG=1
    for (uint32_t seed : { 1u, 2u, 3u, 4u, 5u, 6u }) {
        Rnd r(seed); Project p = *Project::empty(); SongG g[3];
        for (int i = 0; i < 3; i++) { g[i].bpm = i == 0 ? 120 + seed * 4 : i == 1 ? 128 + seed : 100 + seed * 9; g[i].beats = 192; }
        const char* ids[] = { "a", "b", "c" }; int64_t u[3]; p.tempo = g[0].bpm;
        for (int i = 0; i < 3; i++) u[i] = put(p, ids[i], build(g[i]), g[i], i, i * 60.0 * kBar);
        auto report = [&](const Project& x, const char* what) {
            const TempoMap m(x); std::string line;
            for (int k = 0; k < 2; k++) { const PClip* a = find(x, u[k]); const PClip* b = find(x, u[k + 1]); const double S = b->t, E = a->t + a->d; double worst = 0;
                for (double q = S + 1; q < E; q += kPPQ) { double x1, x2; if (beatAtTick(x, m, *a, g[k], q, x1) && beatAtTick(x, m, *b, g[k + 1], q, x2)) worst = (std::max)(worst, std::abs(frac(x1 - x2)) * 60000 / m.bpm(q)); }
                char t[160]; std::snprintf(t, sizeof t, " | %s>%s overlap %.2f bars, beats apart %.1f ms, rate %.1f/%.1f, stretch %.3f/%.3f", ids[k], ids[k + 1], (E - S) / kBar, worst, a->rate, b->rate, m.bpm((S + E) / 2) * a->rate / g[k].bpm, m.bpm((S + E) / 2) * b->rate / g[k + 1].bpm); line += t; }
            std::printf("[chain %u] %s%s broken %zu\n", seed, what, line.c_str(), broken(x).size());
        };
        mix::Spec s1; s1.kind = (mix::Spec::Kind)r.n(3); mix::Spec s2; s2.kind = (mix::Spec::Kind)r.n(3);
        Project f = p; mix::transition(f, u[0], u[1], s1); mix::transition(f, u[1], u[2], s2); report(f, "ab,bc");
        Project rv = p; mix::transition(rv, u[1], u[2], s2); mix::transition(rv, u[0], u[1], s1); report(rv, "bc,ab");
        Project redo = f; mix::Spec s3 = s1; s3.length = 16 * kBar; mix::transition(redo, u[0], u[1], s3); report(redo, "ab,bc,ab(16 bars)");
        Project again = f; mix::Spec s4 = s2; s4.kind = mix::Spec::Cut; mix::transition(again, u[1], u[2], s4); Project fresh = p; mix::transition(fresh, u[0], u[1], s1); mix::transition(fresh, u[1], u[2], s4);
        fresh.tracks.resize((std::max)(fresh.tracks.size(), again.tracks.size()), { false, false }); again.tracks.resize(fresh.tracks.size(), { false, false });
        if (!firstDiff(dump(again), dump(fresh)).empty()) std::printf("[chain %u] redo of bc differs from fresh: %s\n", seed, firstDiff(dump(again), dump(fresh)).c_str());
        // the user moves b two bars later, then asks for another kind
        Project mv = p; mix::transition(mv, u[0], u[1], s1); find(mv, u[1])->t += 2 * kBar; mix::Spec s5; s5.kind = mix::Spec::Blend; mix::transition(mv, u[0], u[1], s5);
        { const PClip* a = find(mv, u[0]); const PClip* b = find(mv, u[1]); std::printf("[chain %u] b moved by hand, redo: overlap %.2f bars, b d %.2f bars, broken %zu\n", seed, (a->t + a->d - b->t) / kBar, b->d / kBar, broken(mv).size()); }
        // the user cuts a in the middle, then redoes with the piece that carries the fade
        Project ct = p; mix::transition(ct, u[0], u[1], s1); auto rest = remix::cut(ct, u[0], { 8.0 * kBar }); if (!rest.empty()) { mix::Spec s6; s6.kind = mix::Spec::Cut; mix::transition(ct, rest[0], u[1], s6);
            int records = 0; for (auto& q : ct.clips) for (auto& e : q.env) if (isRecord(e)) records++; const PClip* t2 = find(ct, rest[0]); const PClip* h = find(ct, u[0]);
            std::printf("[chain %u] cut a then redo as Cut: head [0, %.2f] piece [%.2f, %.2f] fadeOut %.1f ticks, b at %.2f, records %d, tempo clips %zu, broken %zu\n", seed, h->d / kBar, t2->t / kBar, (t2->t + t2->d) / kBar, t2->fadeOut, find(ct, u[1])->t / kBar, records, ct.autos.size(), broken(ct).size()); }
        // delete b after the transition: what is left of a
        Project del = p; mix::transition(del, u[0], u[1], s1); std::vector<int64_t> gone { u[1] }; ops::removeClips(del, gone);
        std::printf("[chain %u] b deleted: a fadeOut %.1f bars, tempo automations %zu, a warp %d\n", seed, find(del, u[0])->fadeOut / kBar, del.autos.size(), find(del, u[0])->warp);
    }
}


TEST_CASE("ctrl-g: an unrelated clip keeps its sound when a transition changes the project tempo") {
    if (!std::getenv("TKG")) return;      // diagnosis, minutes long: run with TKG=1
    SongG ga, gb, gv; ga.bpm = 160; gb.bpm = 164; gv.bpm = 130; gv.grid = false; ga.beats = gb.beats = 128; gv.beats = 64;
    Project p = *Project::empty(); p.tempo = 130;
    const auto v = put(p, "voice", build(gv), gv, 3, 0); const auto a = put(p, "a", build(ga), ga, 0, 40 * kBar); const auto b = put(p, "b", build(gb), gb, 1, 80 * kBar);
    auto heard = [&](const Project& x) { const TempoMap m(x); const PClip* c = find(x, v); return std::make_pair(m.seconds(c->t + c->d) - m.seconds(c->t), ClipTime(x, *c, m).source(c->d)); };
    const auto before = heard(p); mix::Spec s; CHECK(!mix::transition(p, a, b, s).empty()); const auto after = heard(p);
    std::printf("[other] unrelated 130 BPM clip: heard %.2f s (source up to %.2f) before, %.2f s (%.2f) after; project tempo now %.1f\n", before.first, before.second, after.first, after.second, p.tempo);
}
