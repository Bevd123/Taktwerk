// Switching inside effects (every enum, toggle and stepped parameter), jump mode of the echo times, freeze, smooth reverb sweeps.
#include "doctest.h"
#include "tk/api.h"
#include "tk/dsp.h"
#include <algorithm>
#include <cstdio>
#include <functional>
#include <set>
#include <string>
using namespace tk;

namespace {
using Buf = std::vector<float>;
struct St { Buf l, r; };
using Set = std::vector<std::pair<std::string, float>>;
constexpr double kSr = 44100;

St signal(bool noise, size_t n, double f = 220) {
    St s { Buf(n), Buf(n) }; Rng a(5), b(9);
    for (size_t i = 0; i < n; i++) {
        if (noise) { s.l[i] = .2f * a.bi(); s.r[i] = .2f * b.bi(); }
        else s.l[i] = s.r[i] = .3f * (float)(std::sin(6.283185307179586 * f * (double)i / kSr) * std::min(1.0, (double)i / 4000));
    }
    return s;
}
std::unique_ptr<Effect> make(const std::string& id, const Set& set, bool offline = true) {
    auto e = makeEffect(id); REQUIRE(e); e->setOffline(offline); e->prepare(kSr); e->setData(e->def.data, builtinSamples());
    for (auto& [n, v] : set) if (const int i = e->def.index(n); i >= 0) e->setParam(i, v, true);
    e->setTempo(120); e->settle(); e->transport(true, 0); return e;
}
/** process [from, to) in 128 frame blocks; the sidechain is a steady low tone */
void run(Effect& e, St& s, size_t from, size_t to) {
    static const St sc = signal(false, 44100 * 8, 90);
    for (size_t k = from; k < to;) { const size_t n = std::min<size_t>(128 - k % 128, to - k), q = k % (sc.l.size() - 128); e.process(&s.l[k], &s.r[k], (int)n, &sc.l[q], &sc.r[q]); k += n; }
}
void change(Effect& e, const std::string& par, float v) { e.setParam(e.def.index(par), v, false); }
double energy(const St& s, size_t a, size_t n) { double e = 1e-20; for (size_t i = a; i < a + n; i++) e += (double)s.l[i] * s.l[i] + (double)s.r[i] * s.r[i]; return e / (2.0 * (double)n); }
double db(const St& s, size_t a, size_t n) { return 10 * std::log10(energy(s, a, n)); }
/** largest second difference: a step or kink shows up */
double rough(const St& s, size_t a, size_t b) { double m = 0; for (size_t i = a; i < b; i++) for (auto* c : { &s.l, &s.r }) m = std::max(m, (double)std::abs((*c)[i] - 2 * (*c)[i - 1] + (*c)[i - 2])); return m; }

/** settings in which the parameter is clearly audible */
Set audible(const std::string& id, const std::string& par) {
    if (id == "eq") { Set s; for (int b = 1; b <= 7; b++) if (par != "b" + std::to_string(b) + "t") s.push_back({ "b" + std::to_string(b) + "t", 0 });
        const std::string b = par.substr(0, 2); s.push_back({ b + "f", 600 }); s.push_back({ b + "g", 9 }); s.push_back({ b + "q", 1 }); return s; }
    if (id == "filter") return { { "cut", 800 }, { "amt", par == "shape" || par == "sync" || par == "div" ? 2.f : 0.f }, { "env", 0 }, { "res", .3f }, { "sync", par == "div" ? 1.f : 0.f }, { "rate", 2 } };
    if (id == "distortion") return { { "drive", 18 }, { "mix", 1 } };
    if (id == "exciter") return { { "amt", .8f }, { "freq", 1500 }, { "drive", 12 } };
    if (id == "ring") return { { "mix", .7f }, { "amt", 0 }, { "freq", 320 } };
    if (id == "reverb") return { { "decay", 1.2f }, { "wet", .7f }, { "dry", .5f } };
    if (id == "conv") return { { "mix", .8f }, { "ir", 2 }, { "out", 0 } };
    if (id == "delay") return { { "glide", par == "sync" || par == "div" ? 1.f : 0.f },   // tape mode bends the pitch on purpose
        { "sync", par == "sync" || par == "div" ? 1.f : 0.f }, { "time", .12f }, { "wet", .7f }, { "fb", .4f }, { "mod", 0 } };
    if (id == "flanger" || id == "phaser") return { { "sync", par == "div" ? 1.f : 0.f }, { "rate", 1 } };
    if (id == "tremolo") return { { "sync", par == "rate" || par == "shape" || par == "phase" ? 0.f : 1.f }, { "depth", .7f }, { "rate", 3 } };
    if (id == "formant") return { { "sync", par == "div" ? 1.f : 0.f }, { "depth", .5f }, { "rate", 2 } };
    if (id == "pump") return { { "amt", .6f } };
    if (id == "comp") return { { "thr", -30 } };
    if (id == "gate") return { { "thr", -50 } };
    if (id == "pitch") return { { "semi", 7 }, { "mix", .7f }, { "fb", .3f }, { "dly", .08f } };
    return {};
}
struct Result { double dip = 0, click = 0; };
/** the states of these parameters move in time (LFO, grains), and a switch leaves them at another phase than a settled run */
bool moving(const std::string& id, const std::string& par) { return par == "shape" || par == "sync" || par == "div" || (id == "pitch" && par == "semi"); }
/** switch par from a to b after 1 s and compare with the same windows of the two settled renderings */
Result switching(const std::string& id, const std::string& par, float a, float b, bool noise, double seconds) {
    Set sa = audible(id, par), sb = sa; sa.push_back({ par, a }); sb.push_back({ par, b });
    const size_t at = (size_t)kSr / 128 * 128, span = (size_t)(seconds * kSr), n = at + span + (moving(id, par) ? 88200 : 4410), win = 441;
    St A = signal(noise, n), B = A, T = A;
    run(*make(id, sa), A, 0, n); run(*make(id, sb), B, 0, n);
    auto e = make(id, sa); run(*e, T, 0, at); change(*e, par, b); run(*e, T, at, n);
    Result r;
    // moving states: the quietest window either state reaches at all
    double floor = 1e9; if (moving(id, par)) for (size_t k = at; k + win <= n; k += win / 2) floor = std::min({ floor, db(A, k, win), db(B, k, win) });
    for (size_t k = at; k + win <= at + span; k += win / 2) {
        const double quiet = std::min({ db(A, k, win), db(B, k, win), floor }); if (quiet < -55) continue;
        r.dip = std::max(r.dip, quiet - db(T, k, win));
    }
    r.click = rough(T, at, at + span) / std::max({ rough(A, at - 8820, n), rough(B, at - 8820, n), 6e-4 });
    return r;
}
}

TEST_CASE("fxswitch: every enum, toggle and stepped parameter switches without click or dip") {
    // what cannot be blended without a dip; each entry is explained in the report
    const std::set<std::string> anyDip { "gain inv" },           // polarity: any way from x to -x passes through zero
        toneDip { "conv ir", "reverb mode" };                    // two responses in opposite phase at one frequency; noise is fine
    std::vector<std::string> ids; for (auto& [k, d] : Defs::get().effects) ids.push_back(k); std::sort(ids.begin(), ids.end());
    for (auto& id : ids) {
        const ModuleDef& d = Defs::get().effects.at(id);
        if (id == "scope") continue;                                   // passes the audio through
        for (const ParamDef& p : d.params) {
            const bool sc = p.id == "sc";
            if (p.options.empty() && p.step < 1 && !sc) continue;
            if (id == "eq" && p.id != "b3t") continue;                 // the seven bands share the code
            std::vector<std::pair<float, float>> pairs;
            const int count = (int)p.options.size();
            if (sc) pairs = { { 0, 1 }, { 1, 0 } };
            else if (count > 1 && count <= 10) { for (int a = 0; a < count; a++) for (int b = 0; b < count; b++) if (a != b) pairs.push_back({ (float)a, (float)b }); }
            else if (count > 10) for (int a = 0; a + 1 < count; a += 3) { pairs.push_back({ (float)a, (float)a + 1 }); pairs.push_back({ (float)a + 1, (float)a }); }
            else { const float mid = std::round((p.min + p.max) / 2 / p.step) * p.step; pairs = { { p.min, p.max }, { p.max, p.min }, { mid, mid + p.step }, { mid + p.step, mid } }; }
            const double seconds = id == "reverb" || id == "conv" ? 1.0 : .15;
            double dip[2] = {}, click = 0; std::string where[3];
            for (auto [a, b] : pairs) for (int noise = 0; noise < 2; noise++) {
                const Result r = switching(id, p.id, a, b, noise != 0, seconds);
                char t[64]; std::snprintf(t, sizeof t, "%g>%g", a, b);
                if (r.dip > dip[noise]) { dip[noise] = r.dip; where[noise] = t; }
                if (r.click > click) { click = r.click; where[2] = t + std::string(noise ? " noise" : " tone"); }
            }
            std::printf("[switch] %-11s %-6s dip tone %5.1f (%s) noise %5.1f (%s) dB  click %4.1f (%s)\n", id.c_str(), p.id.c_str(), dip[0], where[0].c_str(), dip[1], where[1].c_str(), click, where[2].c_str());
            const std::string key = id + " " + p.id;
            INFO(key << " tone " << where[0] << " noise " << where[1] << " click " << where[2]);
            CHECK(click < 3.0);
            if (!anyDip.count(key)) { CHECK(dip[1] < 3.0); if (!toneDip.count(key)) CHECK(dip[0] < 3.0); }
        }
    }
}

TEST_CASE("fxswitch: switching again during a fade stays click free") {
    const std::vector<std::pair<std::string, std::string>> cases { { "eq", "b3t" }, { "filter", "type" }, { "distortion", "shape" }, { "distortion", "os" }, { "exciter", "char" }, { "ring", "wave" },
        { "phaser", "stages" }, { "phaser", "shape" }, { "reverb", "mode" }, { "conv", "ir" }, { "conv", "rev" }, { "delay", "mode" }, { "delay", "glide" }, { "pitch", "glide" } };
    for (auto& [id, par] : cases) {
        const ParamDef& p = Defs::get().effects.at(id).params[(size_t)Defs::get().effects.at(id).index(par)];
        const float lo = p.min, hi = p.options.empty() ? p.max : (float)p.options.size() - 1, step = p.options.empty() ? p.step : 1;
        const size_t n = 3 * 44100; const St in = signal(false, n); double settled = 6e-4;
        for (float v = lo; v <= hi; v += step) { Set s = audible(id, par); s.push_back({ par, v }); St a = in; run(*make(id, s), a, 0, n); settled = std::max(settled, rough(a, 44100, n)); }
        auto e = make(id, audible(id, par)); St t = in; run(*e, t, 0, 44100); Rng g(3);
        for (size_t k = 44100; k < n; k += 300) { if (k < 2 * 44100) change(*e, par, lo + step * std::floor((float)g.next() * ((hi - lo) / step + 1))); run(*e, t, k, std::min(n, k + 300)); }
        const double ratio = rough(t, 44100, n) / settled;
        std::printf("[storm]  %-11s %-6s click %4.1f\n", id.c_str(), par.c_str(), ratio);
        INFO(id << " " << par); CHECK(ratio < 3.0);
    }
}

TEST_CASE("fxswitch: jump mode changes echo times without bending the pitch") {
    // a tone through the wet signal only: in tape mode a time change detunes it, in jump mode it stays on 441 Hz
    for (const std::string id : { "delay", "pitch" }) for (int jump = 0; jump < 2; jump++) {
        const std::string par = id == "delay" ? "time" : "dly";
        Set s = id == "delay" ? Set { { "sync", 0 }, { "time", .2f }, { "dry", 0 }, { "wet", 1 }, { "fb", 0 }, { "mod", 0 }, { "lc", 20 }, { "hc", 20000 } } : Set { { "semi", 0 }, { "det", 0 }, { "fb", .9f }, { "dly", .1f }, { "mix", 1 } };
        s.push_back({ "glide", (float)jump });
        const size_t n = 3 * 44100; St t = signal(false, n, 441); auto e = make(id, s); run(*e, t, 0, 44100); change(*e, par, id == "delay" ? .35f : .22f); run(*e, t, 44100, n);
        // what a pure 441 Hz sinusoid of any phase and level does not explain, in 20 ms windows
        double worst = -200; const double w = 6.283185307179586 * 441 / kSr;
        for (size_t k = 44100; k + 882 < n; k += 441) {
            double c = 0, q = 0, total = 1e-20; for (size_t i = 0; i < 882; i++) { const double x = t.l[k + i]; c += x * std::cos(w * (double)i); q += x * std::sin(w * (double)i); total += x * x; }
            if (total / 882 > 1e-4) worst = std::max(worst, 10 * std::log10(std::max(1e-12, 1 - 2 * (c * c + q * q) / 882 / total)));
        }
        std::printf("[glide]  %-6s %s: off-pitch part %6.1f dB\n", id.c_str(), jump ? "jump" : "tape", worst);
        if (jump && id == "delay") CHECK(worst < -12);                 // what is left is the level change of the 30 ms blend
        if (!jump && id == "delay") CHECK(worst > -10);
    }
}

TEST_CASE("fxswitch: a frozen delay repeats the same samples for minutes") {
    for (float mode : { 0.f, 1.f, 2.f }) {
        auto e = make("delay", { { "mode", mode }, { "sync", 0 }, { "time", .25f }, { "off", mode == 1 ? .2f : 0.f }, { "dry", 0 }, { "wet", 1 }, { "drive", 6 } });
        St s = signal(true, 44100); run(*e, s, 0, 44100); change(*e, "freeze", 1); CHECK(e->tail() > 1e6);
        St warm = signal(true, 88200); run(*e, warm, 0, 88200);                        // input is shut out
        const size_t loop = mode == 1 ? 11025 + 13230 : 11025;
        St first { Buf(loop * 3), Buf(loop * 3) }, later = first; run(*e, first, 0, loop * 3);
        for (int i = 0; i < 180 * 44100 / (int)(loop * 3); i++) { St q { Buf(loop * 3), Buf(loop * 3) }; run(*e, q, 0, loop * 3); later = q; }
        CHECK(db(first, 0, loop) > -35);
        // the filters on the output settle on the repeating signal: after that every pass is the same
        CHECK(std::abs(db(later, 0, loop) - db(first, 0, loop)) < .1);
    }
}

TEST_CASE("fxswitch: frozen reverb and convolver hold their level and let go again") {
    for (const std::string id : { "reverb", "conv" }) {
        auto e = make(id, { { "dry", 0 }, { "wet", 1 }, { "mix", 1 }, { "decay", 2 } });
        St s = signal(true, 3 * 44100); run(*e, s, 0, s.l.size()); const double before = db(s, 2 * 44100, 44100);
        change(*e, "freeze", 1); CHECK(e->tail() > 1e6);
        double lo = 1e9, hi = -1e9;
        for (int sec = 0; sec < 120; sec++) { St q { Buf(44100), Buf(44100) }; run(*e, q, 0, 44100); if (sec > 3) { const double x = db(q, 0, 44100); lo = std::min(lo, x); hi = std::max(hi, x); } }
        std::printf("[freeze] %-6s before %.1f dB, held %.1f..%.1f dB over 2 min\n", id.c_str(), before, lo, hi);
        CHECK(std::abs(lo - before) < 2); CHECK(hi - lo < .5);
        change(*e, "freeze", 0); St q { Buf(5 * 44100), Buf(5 * 44100) }; run(*e, q, 0, q.l.size()); CHECK(db(q, 4 * 44100, 44100) < -60);
    }
}

TEST_CASE("fxswitch: a decay or size sweep has a continuous level, and the tail survives it") {
    struct C { const char* par; float a, b; };
    for (const C c : { C { "decay", 1, 4 }, C { "decay", 6, 12 }, C { "size", 0, 1 } }) {
        auto e = make("reverb", { { "dry", 0 }, { "wet", 1 }, { "decay", 2 }, { c.par, c.a } });
        const size_t lead = 3 * 44100, len = 8 * 44100; St s = signal(true, lead + len);
        run(*e, s, 0, lead);
        for (size_t k = lead; k < s.l.size(); k += 441) { change(*e, c.par, c.a + (c.b - c.a) * (float)(k - lead) / (float)len); run(*e, s, k, std::min(s.l.size(), k + 441)); }
        const double before = db(s, lead - 88200, 88200); double step = 0, low = 0, last = 0;
        for (size_t k = lead; k + 8820 <= s.l.size(); k += 2205) { const double x = db(s, k, 8820) - before; if (k > lead) step = std::max(step, std::abs(x - last)); last = x; low = std::min(low, x); }
        std::printf("[sweep]  reverb %-5s %g->%g: lowest %.2f dB, largest change per 50 ms %.2f dB\n", c.par, c.a, c.b, low, step);
        CHECK(low > -2); CHECK(step < .8);
    }
    // the input stops, then the decay grows: what was already in the room is still there
    auto e = make("reverb", { { "dry", 0 }, { "wet", 1 }, { "decay", 1.5f } });
    St s = signal(true, 44100); run(*e, s, 0, 44100); St q { Buf(88200), Buf(88200) }; run(*e, q, 0, 4410); change(*e, "decay", 8); run(*e, q, 4410, 88200);
    CHECK(db(q, 60000, 8820) > -50);
}

TEST_CASE("fxswitch: a switch inside a feedback loop does not raise the loop gain above one") {
    for (float fb : { -.95f, .95f }) {
        auto e = make("phaser", { { "fb", fb }, { "stages", 6 }, { "mix", 1 } });
        St s = signal(false, 3 * 44100); run(*e, s, 0, 44100); double top = 0;
        for (size_t k = 44100; k + 4410 <= s.l.size(); k += 4410) { change(*e, "stages", k / 4410 % 2 ? 12.f : 2.f); run(*e, s, k, k + 4410); }
        for (size_t i = 44100; i < s.l.size(); i++) top = std::max(top, (double)std::abs(s.l[i]));
        CHECK(top < 1.2);
    }
}

TEST_CASE("fxswitch: a live change of the pump division lands on the song's beat") {
    const St in = signal(true, 4 * 44100); St a = in, b = in;
    auto ref = make("pump", { { "amt", 1 }, { "div", 10 } }); run(*ref, a, 0, a.l.size());
    auto e = make("pump", { { "amt", 1 }, { "div", 7 } }); run(*e, b, 0, 57000); change(*e, "div", 10); run(*e, b, 57000, b.l.size());
    double diff = 0; for (size_t i = 70000; i < b.l.size(); i++) diff = std::max(diff, (double)std::abs(a.l[i] - b.l[i]));
    CHECK(diff < 1e-3);
}

TEST_CASE("fxswitch: distortion keeps the highest loaded latency") {
    auto ref = make("distortion", { { "os", 0 }, { "drive", 18 } }); auto e = make("distortion", { { "os", 2 }, { "drive", 18 } });
    CHECK(ref->latency() == 0); CHECK(e->latency() == 23);
    auto kept = makeEffect("distortion"); kept->prepare(kSr); kept->setParam(kept->def.index("os"), 2, true);
    for (auto& [n, x] : Set { { "os", 0 }, { "drive", 18 } }) kept->setParam(kept->def.index(n), x, true);
    CHECK(kept->latency() == 23); change(*kept, "os", 2); CHECK(kept->latency() == 23); change(*kept, "os", 0);
    const St in = signal(true, 22050); St a = in, b = in; run(*ref, a, 0, a.l.size()); run(*kept, b, 0, b.l.size());
    double diff = 0; for (size_t i = 100; i + 23 < a.l.size(); i++) diff = std::max(diff, (double)std::abs(a.l[i] - b.l[i + 23]));
    CHECK(diff < 1e-6);
}
