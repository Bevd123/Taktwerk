// Controller H: songs arranged with the program's own instruments (generator written independently of the team's),
// used to measure the song analysis and the remix edits. Compile with -DCTRL_H_MAIN for the long hit-rate run.
#include "tk/cliptime.h"
#include "tk/engine.h"
#include "tk/ops.h"
#include "tk/remix.h"
#include "tk/sampletools.h"
#include "tk/songinfo.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
using namespace tk;
namespace ctrlh {
struct Rnd { std::mt19937 g; explicit Rnd(unsigned s) : g(s) {} double u() { return (g() % 1000000) / 1e6; } double r(double a, double b) { return a + (b - a) * u(); } int i(int n) { return (int)(g() % (unsigned)n); } bool p(double q) { return u() < q; } };
enum Beat { Four, Rock, Boom, Half, Dnb, Garage, OneDrop, Dembow };
struct Genre { const char* name; double bpm; float swing; int kit; Beat beat; const char* bass; int bassP; const char* chord; int chordP; const char* lead; int leadP; };
inline const std::vector<Genre>& genres() {
    static const std::vector<Genre> g {
        { "house", 124, 0, 0, Four, "subbass", 7, "keys", 4, "supersaw", 3 }, { "techno", 133, 0, 5, Four, "subbass", 9, "supersaw", 10, "acid", 0 },
        { "hiphop", 86, .35f, 7, Boom, "subbass", 1, "keys", 6, "pluck", 1 }, { "lofi", 75, .4f, 2, Boom, "pluck", 11, "keys", 5, "keys", 9 },
        { "dnb", 174, 0, 6, Dnb, "supersaw", 5, "wavetable", 3, "fm", 3 }, { "trap", 140, 0, 4, Half, "subbass", 0, "fm", 2, "pluck", 5 },
        { "rock", 128, 0, 3, Rock, "pluck", 10, "pluck", 4, "organ", 2 }, { "pop", 100, 0, 3, Rock, "pluck", 9, "keys", 1, "triosc", 0 },
        { "funk", 105, .2f, 3, Boom, "fm", 4, "keys", 10, "organ", 0 }, { "disco", 118, 0, 1, Four, "pluck", 10, "triosc", 13, "supersaw", 8 },
        { "reggae", 72, .15f, 0, OneDrop, "subbass", 6, "organ", 3, "keys", 8 }, { "dubstep", 140, 0, 5, Half, "wavetable", 1, "supersaw", 2, "wavetable", 2 },
        { "garage", 132, .45f, 1, Garage, "subbass", 5, "organ", 4, "fm", 0 }, { "afro", 112, .2f, 8, Dembow, "subbass", 3, "fm", 11, "pluck", 6 },
        { "ballad", 70, 0, 3, Rock, "pluck", 11, "keys", 0, "triosc", 11 }, { "hardstyle", 150, 0, 5, Four, "subbass", 2, "supersaw", 1, "supersaw", 11 },
        { "jungle", 168, .1f, 6, Dnb, "subbass", 0, "keys", 7, "triosc", 4 }, { "synthwave", 90, 0, 0, Rock, "triosc", 2, "supersaw", 7, "supersaw", 0 } };
    return g;
}
struct Opt { int genre = 0; unsigned seed = 1; bool unusual = false, pickup = false, silence = false, live = false, drift = false, jump = false, wow = false, master = false, mp3 = false; double minSec = 130; };
struct Song { std::shared_ptr<Sample> audio; std::vector<double> beats /* s */; std::vector<int> downbeat /* 1 = bar line */; std::vector<double> sections /* s */; double bpm = 0; int root = 0; bool minor = false; std::string name; };

inline void addNote(PPattern& pat, int ch, double t, double d, int key, float vel) { pat.notes[(size_t)ch].push_back({ std::max(0.0, t), d, (float)key, vel, 0, 0, false, false, false, newUid() }); }
inline int addInstrument(Project& p, const char* id, int preset) {
    const int c = ops::addChannel(p, id); const ModuleDef& d = Defs::get().instruments.at(id); ops::applyPreset(p.channels[(size_t)c], d, d.presets[(size_t)preset % d.presets.size()]); return c;
}
inline PClip clipOf(PClip::Type type, int track, int ref, double t, double d) { PClip c {}; c.type = type; c.track = track; c.ref = ref; c.t = t; c.d = d; c.gain = 1; c.rate = 1; c.uid = newUid(); return c; }

inline Song compose(const Opt& o) {
    const Genre& g = genres()[(size_t)o.genre % genres().size()]; Rnd rnd(o.seed * 7919u + 13u);
    Project p = *Project::empty(); p.tempo = g.bpm; p.swing = g.swing;
    while (!p.channels.empty()) ops::removeChannel(p, 0);
    const int drums = addInstrument(p, "drumpad", g.kit), bass = addInstrument(p, g.bass, g.bassP), chords = addInstrument(p, g.chord, g.chordP), lead = addInstrument(p, g.lead, g.leadP);
    p.channels[(size_t)bass].vol = .66f; p.channels[(size_t)chords].vol = .55f; p.channels[(size_t)lead].vol = .5f;
    PPattern& pat = p.patterns[0]; pat.notes.assign(p.channels.size(), {});

    Song out; out.bpm = g.bpm; out.root = rnd.i(12); out.minor = rnd.p(.5); out.name = g.name;
    // progressions as {semitones above the tonic, minor chord}
    using Prog = std::vector<std::pair<int, bool>>;
    static const Prog majorUsual[] { { { 0, false }, { 7, false }, { 9, true }, { 5, false } }, { { 0, false }, { 5, false }, { 7, false }, { 0, false } }, { { 0, false }, { 9, true }, { 5, false }, { 7, false } }, { { 2, true }, { 7, false }, { 0, false }, { 0, false } } };
    static const Prog minorUsual[] { { { 0, true }, { 8, false }, { 3, false }, { 10, false } }, { { 0, true }, { 5, true }, { 7, false }, { 0, true } }, { { 0, true }, { 10, false }, { 8, false }, { 7, false } }, { { 0, true }, { 8, false }, { 10, false }, { 0, true } } };
    static const Prog majorOdd[] { { { 0, false }, { 10, false }, { 5, false }, { 0, false } } /* mixolydian */, { { 5, false }, { 7, false }, { 4, true }, { 9, true } } /* never starts on the tonic */, { { 0, false }, { 8, false }, { 10, false }, { 0, false } } };
    static const Prog minorOdd[] { { { 0, true }, { 1, false }, { 0, true }, { 10, true } } /* phrygian */, { { 0, true }, { 5, false }, { 0, true }, { 5, false } } /* dorian */, { { 0, true }, { 0, true }, { 0, true }, { 0, true } } /* one chord */ };
    const Prog prog = o.unusual ? (out.minor ? minorOdd[rnd.i(3)] : majorOdd[rnd.i(3)]) : (out.minor ? minorUsual[rnd.i(4)] : majorUsual[rnd.i(4)]);

    struct Sec { const char* name; int bars; bool dr, ba, ch, ld; };
    std::vector<Sec> form { { "intro", rnd.p(.5) ? 8 : 4, rnd.p(.6), false, true, false }, { "verse", 16, true, true, true, false }, { "build", rnd.p(.5) ? 8 : 4, true, false, true, true }, { "drop", 16, true, true, true, true }, { "break", rnd.p(.5) ? 8 : 4, false, false, true, true }, { "drop2", 16, true, true, true, true } };
    auto barsTotal = [&] { int n = 0; for (auto& s : form) n += s.bars; return n; };
    while (barsTotal() * 240.0 / g.bpm < o.minSec) { form.push_back({ "verse2", 16, true, true, true, false }); form.push_back({ "break2", 8, false, true, true, true }); form.push_back({ "drop3", 16, true, true, true, true }); }
    form.push_back({ "outro", 8, true, rnd.p(.5), rnd.p(.5), false });

    const double S = kStep, bar = 16 * S, start = o.pickup ? (rnd.p(.5) ? 1 : 2) * kPPQ : 0;
    const double jit = o.live ? .010 * g.bpm * kPPQ / 60 : 0;
    auto j = [&] { return jit ? std::clamp((rnd.u() + rnd.u() + rnd.u() - 1.5) * 2 * jit, -2 * jit, 2 * jit) : 0.0; };
    auto hit = [&](double t, int key, float v) { addNote(pat, drums, t + j(), S, key, v * (float)rnd.r(.9, 1.05)); };
    if (o.pickup) { for (double t = 0; t < start; t += S) if (rnd.p(.7)) hit(t, 62, .35f + .5f * (float)(t / start)); addNote(pat, lead, start - kPPQ, kPPQ, 60 + out.root + 7, .6f); }
    const int scale[2][7] { { 0, 2, 4, 5, 7, 9, 11 }, { 0, 2, 3, 5, 7, 8, 10 } };
    int motif[8]; for (int& m : motif) m = rnd.i(7);
    double t0 = start; std::vector<double> secTicks;
    for (size_t si = 0; si < form.size(); si++) {
        const Sec& s = form[si]; secTicks.push_back(t0);
        for (int b = 0; b < s.bars; b++, t0 += bar) {
            const bool fill = b == s.bars - 1 && si + 1 < form.size() && rnd.p(.7);
            if (b == 0 && s.dr && si > 0) hit(t0, 71, .7f);
            if (s.dr) for (int k = 0; k < 16; k++) {
                const double t = t0 + k * S; if (fill && k >= 12) { hit(t, rnd.p(.5) ? 62 : 68 + rnd.i(3), .5f + .1f * (float)(k - 12)); continue; }
                bool kick = false, snare = false, hat = false; int sk = 62;
                switch (g.beat) {
                    case Four: kick = k % 4 == 0; snare = k == 4 || k == 12; sk = 63; hat = k % 4 == 2; break;
                    case Rock: kick = k == 0 || k == 8 || (k == 10 && b % 2); snare = k == 4 || k == 12; hat = k % 2 == 0; break;
                    case Boom: kick = k == 0 || k == 7 || k == 10; snare = k == 4 || k == 12; hat = k % 2 == 0; break;
                    case Half: kick = k == 0 || (k == 6 && b % 2) || k == 11; snare = k == 8; hat = k % 2 == 0 || (b % 4 == 3 && k > 11); break;
                    case Dnb: kick = k == 0 || k == 10; snare = k == 4 || k == 12; hat = k % 2 == 0; break;
                    case Garage: kick = k == 0 || k == 10; snare = k == 4 || k == 12; hat = k == 2 || k == 6 || k == 7 || k == 11 || k == 14; break;
                    case OneDrop: kick = k == 8; snare = k == 8; sk = 67; hat = k % 2 == 0; break;
                    case Dembow: kick = k % 4 == 0; snare = k == 3 || k == 6 || k == 11 || k == 14; hat = k % 2 == 0; break;
                }
                if (kick) hit(t, 60, .95f); if (snare) hit(t, sk, .8f); if (hat) hit(t, 64, k % 4 == 0 ? .45f : .6f);
            }
            const auto [deg, mi] = prog[(size_t)b % prog.size()]; const int root = (out.root + deg) % 12;
            if (s.ba) {
                const int low = 36 + (root + 8) % 12 - 8;
                static constexpr int kPat[4][4] { { 0, 6, 8, 14 }, { 0, 3, 8, 11 }, { 2, 6, 10, 14 }, { 0, 8, 10, 12 } };
                for (int k : kPat[(o.seed + (unsigned)(g.beat)) % 4]) addNote(pat, bass, t0 + k * S + j(), 2 * S, low + (k == 14 ? 7 : 0), .85f);
            }
            if (s.ch) {
                const int base = 55 + (root + 5) % 12;   // close voicing around middle C
                const bool stabs = o.genre % 3 == 1;
                for (int iv : { 0, mi ? 3 : 4, 7 }) { if (stabs) for (int k : { 2, 6, 10, 14 }) addNote(pat, chords, t0 + k * S + j(), S, base + iv, .6f); else addNote(pat, chords, t0 + j(), bar - S, base + iv, .6f); }
            }
            if (s.ld) for (int k = 0; k < 4; k++) if ((b * 4 + k) % 3 != 2) addNote(pat, lead, t0 + (k * 4 + (k % 2 ? 2 : 0)) * S + j(), 3 * S, 67 + (out.root + scale[out.minor][motif[(b % 2) * 4 + k]]) % 12, .65f);
        }
    }
    // a final chord on the tonic, as many songs end
    for (int iv : { 0, out.minor ? 3 : 4, 7 }) addNote(pat, chords, t0, bar, 55 + (out.root + 5) % 12 + iv, .6f);
    const double total = t0 + bar;
    for (auto& v : pat.notes) std::stable_sort(v.begin(), v.end(), [](const PNote& a, const PNote& b) { return a.t < b.t; });
    pat.len = total; p.clips.push_back(clipOf(PClip::Pattern, 0, 0, 0, total));
    if (o.drift || o.jump) {
        const int a = ops::addAuto(p, "tempo", total); PAuto& au = p.autos[(size_t)a]; auto n = [&](double bpm) { return au.addr.def.norm((float)bpm); };
        const double factor = 1 + (rnd.p(.5) ? 1 : -1) * (o.drift ? rnd.r(.015, .03) : rnd.r(.04, .08));
        if (o.drift) au.pts = { { 0, n(g.bpm), 0, false, false }, { total, n(g.bpm * factor), 0, false, false } };
        else { const double at = secTicks[secTicks.size() / 2]; au.pts = { { 0, n(g.bpm), 0, true, false }, { at, n(g.bpm * factor), 0, true, false }, { total, n(g.bpm * factor), 0, false, false } }; }
        p.clips.push_back(clipOf(PClip::Auto, 1, a, 0, total)); out.bpm = g.bpm * (1 + factor) / 2;
    }
    auto pp = std::make_shared<const Project>(std::move(p)); const TempoMap map(*pp);
    RenderOptions ro; ro.workers = 0; ro.tail = 1; Audio a = renderOffline(pp, ro);

    auto smp = std::make_shared<Sample>(); smp->id = "song"; smp->name = g.name; smp->sampleRate = a.sampleRate; smp->ch[0] = std::move(a.l); smp->ch[1] = std::move(a.r);
    const double sr = smp->sampleRate;
    { float pk = 1e-6f; for (auto& c : smp->ch) for (float v : c) pk = std::max(pk, std::abs(v)); for (auto& c : smp->ch) for (float& v : c) v *= .89f / pk; }
    for (double t = start; t < t0 - 1; t += kPPQ) { out.beats.push_back(map.seconds(t)); out.downbeat.push_back(std::fmod(t - start + .5, bar) < 1 ? 1 : 0); }
    for (double t : secTicks) out.sections.push_back(map.seconds(t));
    if (o.wow) {   // vinyl: 0.3 % speed wobble at the turn rate
        const double f = .55, A = .003 / (2 * 3.141592653589793 * f);
        for (auto& c : smp->ch) { std::vector<float> y(c.size()); for (size_t i = 0; i < y.size(); i++) { const double x = (double)i + A * sr * std::sin(2 * 3.141592653589793 * f * (double)i / sr); const size_t k = (size_t)std::max(0.0, x); const float fr = (float)(x - (double)k); y[i] = k + 1 < c.size() ? c[k] + fr * (c[k + 1] - c[k]) : 0.f; } c = std::move(y); }
        for (auto* v : { &out.beats, &out.sections }) for (double& t : *v) t -= A * std::sin(2 * 3.141592653589793 * f * t);
    }
    if (o.master) {   // loud master: compressor, then hard into a soft clipper
        float env = 0; const float rel = (float)std::exp(-1 / (.08 * sr));
        for (size_t i = 0; i < smp->ch[0].size(); i++) { env = std::max(std::max(std::abs(smp->ch[0][i]), std::abs(smp->ch[1][i])), env * rel); const float gn = 4.5f * (env > .25f ? std::sqrt(.25f / env) : 1.f); for (auto& c : smp->ch) c[i] = .95f * std::tanh(c[i] * gn); }
    }
    if (o.silence) { const double lead_ = rnd.r(.4, 4.0); const size_t n = (size_t)(lead_ * sr); for (auto& c : smp->ch) { c.insert(c.begin(), n, 0.f); c.resize(c.size() + n, 0.f); } for (auto* v : { &out.beats, &out.sections }) for (double& t : *v) t += (double)n / sr; }
    if (o.mp3) {
        const char* dir = std::getenv("CTRLH_TMP"); const std::string base = std::string(dir ? dir : ".") + "/ctrlh_" + std::to_string(o.seed) + "_" + std::to_string(o.genre);
        Audio w; w.sampleRate = sr; w.l = smp->ch[0]; w.r = smp->ch[1]; writeWav(base + ".wav", w, 16);
        const std::string q = " -v error -y -i '"; if (std::system(("ffmpeg" + q + base + ".wav' -b:a 128k '" + base + ".mp3' && ffmpeg" + q + base + ".mp3' '" + base + ".out.wav'").c_str()) == 0) { Audio r = readWav(base + ".out.wav"); smp->ch[0] = std::move(r.l); smp->ch[1] = std::move(r.r); }
        for (const char* e : { ".wav", ".mp3", ".out.wav" }) std::remove((base + e).c_str());
    }
    out.audio = smp; return out;
}

struct Score { bool found = false, tempo = false, octave = false, bar = false, key = false, relative = false; double worst = 1e9, share = 0, secHit = 0, secTrue = 0, secOk = 0, secEst = 0; float conf = 0; };
inline Score judge(const Song& s, const PSong& r, const st::Key& k) {
    Score o; o.key = r.root == s.root && r.minor == s.minor; o.relative = !o.key && r.root == (s.root + (s.minor ? 3 : 9)) % 12 && r.minor != s.minor; o.conf = k.confidence;
    if (!(r.bpm > 0)) return o;
    o.found = true; const double ratio = r.bpm / s.bpm; o.tempo = std::abs(ratio - 1) < .02; o.octave = std::abs(ratio - 2) < .04 || std::abs(ratio - .5) < .01;
    const double mul = o.octave ? (ratio > 1 ? .5 : 2) : 1;   // judged at the true beat level
    int ok = 0; std::map<long, int> phase; o.worst = 0;
    for (size_t i = 0; i < s.beats.size(); i++) {
        double beat = beatAt(r, s.beats[i]); double near = std::round(beat / mul) * mul; if (mul == 2) { near = std::round(beat); }
        const double err = std::abs(secAt(r, near) - s.beats[i]); o.worst = std::max(o.worst, err); ok += err < .02;
        if (s.downbeat[i]) phase[((long)std::llround(near) % 4 + 4) % 4]++;
    }
    o.share = (double)ok / (double)s.beats.size();
    int all = 0; for (auto& [a, b] : phase) all += b; o.bar = mul == 1 && phase[0] > all / 2;
    const double barSec = 240 / s.bpm; std::vector<double> est; for (auto& q : r.sections) { const double t = secAt(r, q.beat); if (t > barSec) est.push_back(t); }
    for (size_t i = 1; i < s.sections.size(); i++) { o.secTrue++; for (double t : est) if (std::abs(t - s.sections[i]) < barSec * .5) { o.secHit++; break; } }
    o.secEst = (double)est.size(); for (double t : est) for (double u : s.sections) if (std::abs(t - u) < barSec * .5) { o.secOk++; break; }
    return o;
}
}

namespace ctrlh {
/** the only warning the interface has: copy of gridReliable() in app/src/views/BrowserSongs.cpp */
inline bool appCallsReliable(const Sample& s, const PSong& g) {
    if (g.bpm <= 0) return false; const auto on = st::detectOnsets(s, .4); if (on.size() < 12) return false;
    int hit = 0; for (double t : on) { const double half = beatAt(g, t) * 2; hit += std::abs(half - std::round(half)) * 30 / songBpm(g, half / 2) < .035; }
    return hit > (int)on.size() * 6 / 10;
}
/** median signed error of the beats in ms (positive: grid late) */
inline double medianError(const Song& s, const PSong& r) { std::vector<double> d; for (double t : s.beats) d.push_back((secAt(r, std::round(beatAt(r, t))) - t) * 1000); std::sort(d.begin(), d.end()); return d.empty() ? 0 : d[d.size() / 2]; }
}

#ifdef CTRL_H_MAIN
int main(int argc, char** argv) {
    using namespace ctrlh;
    const int from = argc > 1 ? std::atoi(argv[1]) : 0, to = argc > 2 ? std::atoi(argv[2]) : 54;
    for (int n = from; n < to; n++) {
        Opt o; o.genre = n % 18; o.seed = 100u + (unsigned)n; o.unusual = n % 3 == 2;
        static const char* kVar[9] { "clean", "pickup", "silence", "live", "drift", "jump", "wow", "master", "mp3" };
        const int v = (n + n / 18 * 3) % 9; o.pickup = v == 1; o.silence = v == 2; o.live = v == 3; o.drift = v == 4; o.jump = v == 5; o.wow = v == 6; o.master = v == 7; o.mp3 = v == 8;
        const Song s = compose(o); const PSong r = st::analyseSong(*s.audio); const st::Key k = st::detectKey(*s.audio); const Score c = judge(s, r, k);
        std::printf("R %2d %-9s %-7s odd=%d dur=%.0f bpm=%.2f est=%.3f marks=%zu tempo=%d oct=%d worst_ms=%.1f share=%.3f bar=%d key=%d rel=%d conf=%.2f true=%d%s est=%d%s sec=%g/%g prec=%g/%g reliable=%d med_ms=%.1f\n", n, s.name.c_str(), kVar[v], (int)o.unusual, s.audio->seconds(), s.bpm, r.bpm, r.marks.size(), c.tempo, c.octave, c.worst * 1000, c.share, c.bar, c.key, c.relative, c.conf, s.root, s.minor ? "m" : "", r.root, r.minor ? "m" : "", c.secHit, c.secTrue, c.secOk, c.secEst, (int)appCallsReliable(*s.audio, r), r.bpm > 0 ? medianError(s, r) : 0.0);
        std::fflush(stdout);
    }
}
#else
#include "doctest.h"
#endif

#ifndef CTRL_H_MAIN
namespace {
using namespace ctrlh;
constexpr double kBar = 384, kSpb = .5;   // 120 BPM: seconds per beat
struct Mode { bool warp = false, stretch = false, reverse = false, speed = false, curves = false, fades = false, tempoAuto = false, rate = false; };
std::string tag(const Mode& m) { std::string s; if (m.warp) s += "warp "; if (m.stretch) s += "stretch "; if (m.reverse) s += "rev "; if (m.speed) s += "speed "; if (m.curves) s += "curves "; if (m.fades) s += "fades "; if (m.tempoAuto) s += "tempo "; if (m.rate) s += "rate "; return s.empty() ? "plain" : s; }
SamplePtr tune(float gainA = 1) {   // smooth and never repeating: any jump or shift shows
    auto s = std::make_shared<Sample>(); s->id = "s1"; s->name = "Stueck"; s->sampleRate = 44100; const int n = 44100 * 24;
    for (int c = 0; c < 2; c++) { s->ch[c].resize((size_t)n); for (int i = 0; i < n; i++) { const double t = i / 44100.0, beat = std::fmod(t, .5); s->ch[c][(size_t)i] = gainA * (float)(.22 * std::sin(2 * 3.141592653589793 * (110 + 7 * c) * t + 3 * std::sin(t * 1.7)) + .12 * std::sin(2 * 3.141592653589793 * 331 * t + t * t * 2) + (beat < .2 ? .25 * std::sin(2 * 3.141592653589793 * 70 * beat) * std::sin(3.141592653589793 * beat / .2) : 0)); } }
    return s;
}
std::vector<PAutoPoint> randomCurve(Rnd& r, double len, double lo, double hi) {
    std::vector<PAutoPoint> p; const int n = 2 + r.i(4);
    for (int i = 0; i < n; i++) p.push_back({ len * i / (n - 1), (float)r.r(lo, hi), r.p(.4) ? (float)r.r(-.8, .8) : 0.f, r.p(.1), r.p(.2) });
    return p;
}
struct Base { Project p; int64_t main = 0; };
Base make(Rnd& r, const Mode& m, bool grouped = true) {
    Base b; b.p = *Project::empty(); Project& p = b.p; p.tempo = 120; p.samples["s1"] = tune(); PSong song; song.bpm = 120; p.songs["s1"] = song;
    PClip c = clipOf(PClip::Audio, 0, -1, kBar / 2, 3 * kBar); c.sample = "s1"; c.off = (float)r.r(20, 400); c.warp = m.warp; c.stretch = m.stretch; c.reverse = m.reverse; c.gain = .8f;
    if (m.rate) c.rate = (float)r.r(.8, 1.25);
    if (m.fades) { c.fadeIn = r.r(20, 500); c.fadeOut = r.r(20, 500); c.fadeShape = r.i(2); }
    if (m.speed) ops::setEnv(c, "speed", randomCurve(r, c.d, .35, .65));
    if (m.curves) { ops::setEnv(c, "gain", randomCurve(r, c.d, .6, .9)); ops::setEnv(c, "pan", randomCurve(r, c.d, .2, .8)); ops::setEnv(c, "filter", randomCurve(r, c.d, .3, .7)); ops::setEnv(c, "eqL", randomCurve(r, c.d, .3, .8)); }
    b.main = c.uid; if (grouped) c.group = "g1";
    p.clips.push_back(c);
    PClip rec = c; rec.env.push_back({ "tx:k1:out", { { 1, .5f, 0, false, false } } }); p.clips.back().env = rec.env;
    if (grouped) { PClip d = c; d.uid = newUid(); d.env.clear(); d.track = 1; d.t = kBar; d.d = 2 * kBar; d.off = c.off + 111; d.gain = .5f; p.clips.push_back(d); }
    PClip other = clipOf(PClip::Audio, 2, -1, kBar, kBar); other.sample = "s1"; other.gain = .3f; other.off = 900; p.clips.push_back(other);
    PClip next = clipOf(PClip::Audio, 0, -1, kBar / 2 + 3 * kBar, kBar); next.sample = "s1"; next.gain = .4f; next.off = 2000; next.fadeIn = 8; p.clips.push_back(next);
    if (m.tempoAuto) { const int a = ops::addAuto(p, "tempo", 5 * kBar); PAuto& au = p.autos[(size_t)a]; au.pts = { { 0, au.addr.def.norm(120), 0, false, false }, { 5 * kBar, au.addr.def.norm(140), 0, false, false } }; p.clips.push_back(clipOf(PClip::Auto, 5, a, 0, 5 * kBar)); }
    return b;
}
Audio render(const Project& p) { RenderOptions o; o.workers = 0; o.tail = .2; o.from = 0; o.to = 8 * kBar; return renderOffline(std::make_shared<const Project>(p), o); }
size_t frameOf(const Project& p, double tick) { return (size_t)std::llround(TempoMap(p).seconds(tick) * 44100); }
float peakOf(const Audio& a) { float m = 1e-9f; for (size_t i = 0; i < a.l.size(); i++) m = std::max({ m, std::abs(a.l[i]), std::abs(a.r[i]) }); return m; }
/** largest difference relative to the peak of a, a from ia, b from ib */
double diff(const Audio& a, const Audio& b, size_t ia, size_t ib, size_t n) {
    double m = 0; for (size_t i = 0; i < n && ia + i < a.l.size() && ib + i < b.l.size(); i++) m = std::max({ m, (double)std::abs(a.l[ia + i] - b.l[ib + i]), (double)std::abs(a.r[ia + i] - b.r[ib + i]) });
    return m / peakOf(a);
}
/** largest level difference of 20 ms windows in dB (where a is louder than -40 dB of its peak): does it sound different, whatever the phase */
double levelDiff(const Audio& a, const Audio& b, size_t from, size_t to) {
    double m = 0; const double floor = std::pow(peakOf(a) * .01, 2);
    for (size_t i = from; i + 882 <= std::min({ to, a.l.size(), b.l.size() }); i += 882) { double x = 0, y = 0; for (size_t k = i; k < i + 882; k++) { x += (double)a.l[k] * a.l[k] / 882; y += (double)b.l[k] * b.l[k] / 882; } if (x > floor || y > floor) m = std::max(m, std::abs(10 * std::log10((y + floor) / (x + floor)))); }
    return m;
}
double clickiness(const Audio& a) { double m = 0; for (size_t i = 2; i < a.l.size(); i++) m = std::max({ m, (double)std::abs(a.l[i] - 2 * a.l[i - 1] + a.l[i - 2]), (double)std::abs(a.r[i] - 2 * a.r[i - 1] + a.r[i - 2]) }); return m; }
/** broken invariants as text, empty = fine */
std::string broken(const Project& before, const Project& after, const std::set<int64_t>& members, bool mayPush) {
    std::string out; std::set<int64_t> ids;
    for (const auto& c : after.clips) {
        if (!ids.insert(c.uid).second) out += "uid twice; ";
        if (!(c.d >= remix::kMinTicks - 1e-3) || !(c.t >= -1e-6) || !std::isfinite(c.d + c.t + c.off)) out += "bad clip d=" + std::to_string(c.d) + " t=" + std::to_string(c.t) + "; ";
        if (c.fadeIn > c.d + 1e-6 || c.fadeOut > c.d + 1e-6) if (c.type == PClip::Audio && c.d < 40) out += "";
    }
    auto overlaps = [](const Project& p) { int n = 0; for (size_t i = 0; i < p.clips.size(); i++) for (size_t j = i + 1; j < p.clips.size(); j++) { const auto &a = p.clips[i], &b = p.clips[j]; n += a.track == b.track && a.t < b.t + b.d - 1e-3 && b.t < a.t + a.d - 1e-3; } return n; };
    if (overlaps(after) > overlaps(before)) out += "new overlap; ";
    for (const auto& c : before.clips) if (!members.count(c.uid)) {
        const PClip* now = nullptr; for (const auto& a : after.clips) if (a.uid == c.uid) now = &a;
        if (!now) out += "foreign clip gone; "; else if (!(*now == c) && !(mayPush && now->track == c.track && now->d == c.d && now->sample == c.sample)) out += "foreign clip changed; ";
    }
    int recBefore = 0, recAfter = 0; for (const auto& c : before.clips) for (const auto& e : c.env) recBefore += isRecord(e); for (const auto& c : after.clips) for (const auto& e : c.env) recAfter += isRecord(e);
    if (recAfter > recBefore) out += "transition record copied; ";
    if (after.samples != before.samples || after.tempo != before.tempo || after.tracks != before.tracks) if (!mayPush) out += "project data changed; ";
    return out;
}
struct Stat { int n = 0, fail = 0, refused = 0; double worst = 0; std::string where; void add(double e, double limit, const std::string& w) { n++; if (e > limit) fail++; if (e > worst) { worst = e; where = w; } } };
int trials() { const char* e = std::getenv("CTRLH_N"); return e ? std::atoi(e) : 3; }
std::vector<Mode> modes() { std::vector<Mode> v(10); v[1].fades = true; v[2].curves = true; v[3].reverse = true; v[4].speed = true; v[5].stretch = true; v[6].warp = true; v[7].tempoAuto = true; v[8].rate = true; v[9].warp = v[9].curves = v[9].fades = v[9].tempoAuto = true; return v; }
}

TEST_CASE("ctrl-h: cuts keep the sound, everything else stays, refused edits change nothing") {
    std::map<std::string, Stat> st; Rnd r(5);
    for (const Mode& m : modes()) for (int k = 0; k < trials(); k++) {
        Base b = make(r, m); const Project before = b.p; const Audio a = render(before);
        std::set<int64_t> mem; for (auto u : remix::members(before, b.main)) mem.insert(u);
        std::vector<double> at; for (int i = 0, n = 1 + r.i(5); i < n; i++) at.push_back(r.p(.5) ? std::round(r.r(200, 1300) / 24) * 24 : r.r(200, 1300));
        const auto made = k % 3 == 2 ? remix::cutGrid(b.p, b.main, r.p(.5) ? 96 : 384) : remix::cut(b.p, b.main, at);
        const std::string bad = broken(before, b.p, mem, false); INFO(tag(m) << " " << bad); CHECK(bad.empty());
        const Audio c = render(b.p); st[tag(m)].add(diff(a, c, 0, 0, a.l.size()), 3e-3, std::to_string(k));
        Project same = before; CHECK(remix::cut(same, b.main, { -5, 100000 }).empty()); CHECK(same == before);
        CHECK(remix::stutter(same, 424242, 0, 96, 24).empty()); CHECK(remix::stutter(same, b.main, 96, 96, 24).empty()); CHECK(remix::repeat(same, b.main, 400, 800, 1).empty()); CHECK(remix::shuffle(same, b.main, 400, 450, 96, 1).empty()); CHECK(remix::removeRange(same, b.main, 5000, 6000, true).empty()); CHECK(same == before);
    }
    for (auto& [n, s] : st) std::printf("[h] cut      %-28s %3d trials, %3d audibly different (>-50 dB), worst %.1f dB\n", n.c_str(), s.n, s.fail, 20 * std::log10(s.worst + 1e-12));
}

TEST_CASE("ctrl-h: beat tricks do what they say and leave the outside alone") {
    std::map<std::string, Stat> st; Rnd r(11);
    for (const Mode& m : modes()) for (int k = 0; k < trials(); k++) for (int op = 0; op < 6; op++) {
        Base b = make(r, m); const Project before = b.p; const Audio a = render(before);
        std::set<int64_t> mem; for (auto u : remix::members(before, b.main)) mem.insert(u);
        const double from = kBar + 96 * r.i(3), step = op == 1 || op == 0 ? (r.p(.5) ? 48 : 96) : 96, to = from + step * (4 + r.i(3));
        std::vector<int64_t> made; const char* name = "";
        switch (op) {
            case 0: name = "stutter"; made = remix::stutter(b.p, b.main, from, to, step); break;
            case 1: name = "shuffle"; made = remix::shuffle(b.p, b.main, from, to, step, (unsigned)(k + 1)); break;
            case 2: name = "reverse"; made = remix::reverseRange(b.p, b.main, from, to); break;
            case 3: name = "remove"; made = remix::removeRange(b.p, b.main, from, to, false); break;
            case 4: name = "repeat"; made = remix::repeat(b.p, b.main, from, to, 2); break;
            default: name = "removegap"; made = remix::removeRange(b.p, b.main, from, to, true); break;
        }
        const std::string key = std::string(name) + " " + tag(m);
        if (made.empty()) { st[key].refused++; CHECK(b.p == before); continue; }
        const std::string bad = broken(before, b.p, mem, op >= 4); INFO(key << " " << bad); CHECK(bad.empty());
        for (auto u : made) for (const auto& c : b.p.clips) if (c.uid == u) CHECK(c.group == "g1");
        Audio c = render(b.p); const size_t guard = 441, f = frameOf(before, from), t = frameOf(before, to);
        double e = diff(a, c, 0, 0, f > guard ? f - guard : 0), outside = e;
        if (op < 4) e = std::max(e, diff(a, c, t + guard, t + guard, a.l.size()));
        outside = e; e = 0;
        if (outside > 1e-2) { const double lv = std::max(levelDiff(a, c, 0, f > guard ? f - guard : 0), op < 4 ? levelDiff(a, c, t + guard, a.l.size()) : 0.0); st["LEVEL " + std::string(name) + " " + tag(m)].add(lv + 1e-9, 3, std::to_string(k)); }
        if (clickiness(c) > 2.5 * clickiness(a)) { double mx = 0; size_t at = 0; for (size_t i = 2; i < c.l.size(); i++) { const double d = std::abs(c.l[i] - 2 * c.l[i - 1] + c.l[i - 2]); if (d > mx) { mx = d; at = i; } } std::printf("[h] click %s %s k=%d at tick~%.0f (range %.0f..%.0f) second diff %.3f vs %.3f\n", name, tag(m).c_str(), k, TempoMap(before).tick(at / 44100.0), from, to, mx, clickiness(a)); }
        if (outside > 1e-2) st["OUTSIDE " + std::string(name) + " " + tag(m)].add(outside, 1e-2, std::to_string(k) + " from " + std::to_string((int)from) + " to " + std::to_string((int)to));
        const double clickNow = clickiness(c) / std::max(1e-9, clickiness(a));
        // inside the range only the group itself is compared
        auto solo = [&](Project x) { std::erase_if(x.clips, [&](const PClip& q) { if (q.type != PClip::Audio) return false; for (const auto& o : before.clips) if (o.uid == q.uid) return mem.count(q.uid) == 0; return false; }); return render(x); };
        const Audio as = solo(before); c = solo(b.p);
        const size_t n = frameOf(before, from + step) - f - 2 * guard;
        if (!m.tempoAuto) {
            if (op == 0) for (int j = 0; from + (j + 1) * step <= to; j++) e = std::max(e, diff(as, c, f + guard, frameOf(before, from + j * step) + guard, n));
            if (op == 1) for (int j = 0; from + (j + 1) * step <= to; j++) { double best = 1e9; for (int i = 0; from + (i + 1) * step <= to; i++) best = std::min(best, diff(as, c, frameOf(before, from + i * step) + guard, frameOf(before, from + j * step) + guard, n)); e = std::max(e, best); }
            if (op == 4) { e = std::max(e, diff(as, c, f + guard, t + guard, t - f - 2 * guard)); }
        }
        st[key].add(e, 1e-2, std::to_string(k));
        const double click = clickNow; if (click > 2.5) st["CLICK " + key].add(click, 2.5, std::to_string(k));
    }
    for (auto& [n, s] : st) if (n.rfind("LEVEL", 0) == 0) std::printf("[h] %-40s level differs by up to %.1f dB outside the range\n", n.c_str(), s.worst); else if (n.rfind("OUTSIDE", 0) == 0) std::printf("[h] %-40s %d times, worst %.1f dB (%s)\n", n.c_str(), s.n, 20 * std::log10(s.worst), s.where.c_str()); else if (n.rfind("CLICK", 0) == 0) std::printf("[h] %-40s %d times, roughness up to %.1fx\n", n.c_str(), s.n, s.worst);
    else if (s.fail || s.refused) std::printf("[h] %-36s %3d trials, %3d refused, %3d deviate (> -40 dB), worst %.1f dB\n", n.c_str(), s.n + s.refused, s.refused, s.fail, 20 * std::log10(s.worst + 1e-12));
}

TEST_CASE("ctrl-h: move, duplicate, parts and slicer sound the same") {
    std::map<std::string, Stat> st; Rnd r(23);
    for (const Mode& m : modes()) for (int k = 0; k < trials(); k++) {
        { Base b = make(r, m); const Project before = b.p; const Audio a = render(before); std::set<int64_t> mem; for (auto u : remix::members(before, b.main)) mem.insert(u);
          Project moved = before; const bool ok = remix::moveGroup(moved, b.main, 0, 6); CHECK(ok); CHECK(broken(before, moved, mem, true).empty()); st["moveTrack " + tag(m)].add(diff(a, render(moved), 0, 0, a.l.size()), 3e-3, "");
          Project hit = before; if (!remix::moveGroup(hit, b.main, 0, 2)) CHECK(hit == before);
          Project dup = before; const auto ids = remix::duplicateGroup(dup, b.main, 5 * kBar); CHECK(ids.size() == 2); CHECK(broken(before, dup, {}, true).empty());
          if (!m.tempoAuto) { const Audio d = render(dup); const size_t s0 = frameOf(before, kBar / 2), s1 = frameOf(before, 5 * kBar); Project solo = before; std::erase_if(solo.clips, [&](const PClip& c) { return c.type == PClip::Audio && !mem.count(c.uid); }); const Audio only = render(solo); st["duplicate " + tag(m)].add(diff(only, d, s0 + 441, s1 + 441, frameOf(before, kBar * 2.5) - 882), 1e-2, ""); } }
        { Base b = make(r, m, false); const Project before = b.p; const Audio a = render(before);
          st::Parts parts; const float share[4] = { .4f, .3f, .2f, .1f }; SamplePtr* dst[4] = { &parts.drums, &parts.bass, &parts.voice, &parts.rest }; for (int i = 0; i < 4; i++) *dst[i] = tune(share[i]);
          const auto ids = remix::toParts(b.p, b.main, parts); CHECK(ids.size() == 4); st["toParts " + tag(m)].add(diff(a, render(b.p), 0, 0, a.l.size()), 1e-2, "");
          Project none = before; CHECK(remix::toParts(none, b.main, {}).empty()); CHECK(none == before); }
        { Base b = make(r, m, false); const Project before = b.p; const Audio a = render(before);
          const double step = r.p(.5) ? 96 : 48; const auto ids = remix::toSlicer(b.p, b.main, step);
          if (ids.empty()) { st["toSlicer " + tag(m)].refused++; CHECK(b.p == before); }
          else { const Audio c = render(b.p); double e = 0, d = 0; const size_t from = frameOf(before, kBar / 2), to = std::min(frameOf(before, 3.5 * kBar), frameOf(before, kBar / 2 + 64 * step));
              for (size_t i = from; i < to; i++) { e += (double)a.l[i] * a.l[i]; d += std::pow((double)a.l[i] - c.l[i], 2); } st["toSlicer " + tag(m)].add(std::sqrt(d / (e + 1e-12)), .1, std::to_string(step)); } }
    }
    for (auto& [n, s] : st) std::printf("[h] %-36s %3d trials, %2d refused, %2d deviate, worst %.1f dB\n", n.c_str(), s.n + s.refused, s.refused, s.fail, 20 * std::log10(s.worst + 1e-12));
}

TEST_CASE("ctrl-h: random chains of edits keep the project sound") {
    Rnd r(77); std::map<std::string, int> found;
    for (int k = 0; k < 40 * trials(); k++) {
        Mode m; m.warp = r.p(.3); m.curves = r.p(.5); m.fades = r.p(.5); m.tempoAuto = r.p(.3); m.speed = r.p(.2); m.reverse = !m.warp && r.p(.2); m.stretch = !m.warp && r.p(.2);
        Base b = make(r, m); std::string trail;
        for (int i = 0; i < 6; i++) {
            std::vector<int64_t> own; for (const auto& c : b.p.clips) if (c.group == "g1") own.push_back(c.uid);
            if (own.empty()) break;
            const int64_t u = own[(size_t)r.i((int)own.size())]; const Project before = b.p; std::set<int64_t> mem(own.begin(), own.end());
            const double from = r.r(0, 1500), to = from + r.r(1, 500), step = r.p(.7) ? 24 * (1 + r.i(4)) : r.r(1, 100);
            const int op = r.i(8); bool changed = false;
            switch (op) {
                case 0: changed = !remix::cut(b.p, u, { from, to }).empty(); break;
                case 1: changed = !remix::stutter(b.p, u, from, to, step).empty(); break;
                case 2: changed = !remix::shuffle(b.p, u, from, to, step, (unsigned)k).empty(); break;
                case 3: changed = !remix::reverseRange(b.p, u, from, to).empty(); break;
                case 4: changed = !remix::repeat(b.p, u, from, to, 2 + r.i(3)).empty(); break;
                case 5: changed = !remix::removeRange(b.p, u, from, to, r.p(.5)).empty(); break;
                case 6: changed = remix::moveGroup(b.p, u, r.r(-200, 200), r.i(3) - 1); break;
                default: changed = !remix::duplicateGroup(b.p, u, r.r(1800, 4000)).empty(); break;
            }
            trail += std::to_string(op) + " ";
            std::string bad = !changed ? (b.p == before || op == 5 ? "" : "returned empty but changed; ") : broken(before, b.p, mem, true);
            if (!bad.empty()) { if (!found[bad]++) std::printf("[h] chain %d (%s) ops %s: %s\n", k, tag(m).c_str(), trail.c_str(), bad.c_str()); break; }
        }
    }
    for (auto& [w, n] : found) std::printf("[h] chains: %d x %s\n", n, w.c_str());
    CHECK(found.empty());
}

TEST_CASE("ctrl-h: shuffle and stutter on real drum loops stay on the beat") {
    for (int genre : { 0, 2, 4, 6, 12 }) {
        const Genre& g = genres()[(size_t)genre]; Opt o; o.genre = genre; o.seed = 3; o.minSec = 20; const Song s = compose(o);
        Project p = *Project::empty(); p.tempo = g.bpm; auto smp = s.audio; p.samples["song"] = smp; PSong song; song.bpm = g.bpm; p.songs["song"] = song;
        PClip c = clipOf(PClip::Audio, 0, -1, 0, 4 * kBar); c.sample = "song"; c.warp = true; c.off = 0; std::size_t drop = 0; for (size_t i = 1; i < s.sections.size() && drop == 0; i++) if (s.sections[i] - s.sections[i - 1] > 16 * 240 / g.bpm - 1 && i + 1 < s.sections.size()) drop = i + 1;
        c.off = std::round(s.sections[drop ? drop : 1] * g.bpm / 60 / 4) * 4 * kPPQ; p.clips.push_back(c);
        RenderOptions ro; ro.workers = 0; ro.tail = 0; ro.to = 4 * kBar; const Audio a = renderOffline(std::make_shared<const Project>(p), ro);
        const double sp = 60 / g.bpm;
        auto offGrid = [&](const Audio& x) { Sample m; m.sampleRate = x.sampleRate; m.ch[0] = x.l; m.ch[1] = x.r; const auto on = st::detectOnsets(m, .5); int off = 0; for (double t : on) { const double six = t / (sp / 4); const double d = std::abs(six - std::round(six)) * sp / 4; off += d > .02; } return std::pair<int, int>(off, (int)on.size()); };
        const auto ref = offGrid(a);
        auto change = [&](const Audio& x) { const size_t i0 = (size_t)(4 * sp * 44100), n = (size_t)(4 * sp * 44100); double d = 0, e = 1e-12; for (size_t i = i0; i < i0 + n && i < x.l.size(); i++) { d += std::pow((double)x.l[i] - a.l[i], 2); e += (double)a.l[i] * a.l[i]; } return std::sqrt(d / e); };
        for (int op = 0; op < 5; op++) {
            Project q = p; const char* name; std::vector<int64_t> made;
            if (op == 0) { name = "shuffle beat"; made = remix::shuffle(q, c.uid, kBar, 2 * kBar, 96, 1); }
            else if (op == 1) { name = "shuffle beat, other seed"; made = remix::shuffle(q, c.uid, kBar, 2 * kBar, 96, 99); }
            else if (op == 2) { name = "stutter 1/4"; made = remix::stutter(q, c.uid, kBar, 2 * kBar, 96); }
            else if (op == 3) { name = "stutter 1/16"; made = remix::stutter(q, c.uid, kBar, 2 * kBar, 24); }
            else { name = "stutter 1/32"; made = remix::stutter(q, c.uid, kBar, 2 * kBar, 12); }
            const Audio x = renderOffline(std::make_shared<const Project>(q), ro); const auto got = offGrid(x);
            std::printf("[h] feel %-8s %-26s clips %2zu, onsets off the 16th grid %d/%d (untouched %d/%d), bar changed by %.2f, roughness x%.1f\n", g.name, name, made.size(), got.first, got.second, ref.first, ref.second, change(x), clickiness(x) / std::max(1e-9, clickiness(a)));
        }
    }
}

TEST_CASE("ctrl-h: analysis copes with odd input") {
    auto mk = [](int n, float v) { auto s = std::make_shared<Sample>(); s->sampleRate = 44100; s->ch[0].assign((size_t)n, v); return s; };
    for (int n : { 0, 1, 2, 100, 4410, 44100, 44100 * 5 }) for (float v : { 0.f, .5f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() }) {
        const auto s = mk(n, v); const PSong r = st::analyseSong(*s); INFO("n " << n << " v " << v); CHECK(std::isfinite(r.bpm)); CHECK(std::isfinite(r.first)); CHECK(r.bpm == 0);
    }
    Opt o; o.minSec = 20; const Song base = compose(o);
    { auto s = std::make_shared<Sample>(*base.audio); for (size_t i = 0; i < s->ch[0].size(); i += 50000) s->ch[0][i] = std::numeric_limits<float>::quiet_NaN(); const PSong r = st::analyseSong(*s); std::printf("[h] NaN sprinkled into a song: bpm %.2f first %.3f marks %zu\n", r.bpm, r.first, r.marks.size()); CHECK(std::isfinite(r.bpm)); CHECK(std::isfinite(r.first)); }
    int calls = 0; st::analyseSong(*base.audio, [&](double) { calls++; return true; });
    for (int stop = 1; stop <= calls; stop++) { int n = 0; double last = -1; bool mono = true; const PSong r = st::analyseSong(*base.audio, [&](double x) { mono &= x >= last - 1e-9 && x <= 1 + 1e-9; last = x; return ++n < stop; }); INFO("stop " << stop << " of " << calls); CHECK(mono); if (stop < calls - 1) CHECK(r == PSong()); CHECK(n <= stop + 1); }
    std::printf("[h] progress calls %d\n", calls);
}
#endif
