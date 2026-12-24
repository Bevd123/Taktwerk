// Controller C: generic checks over all 26 effects (realtime rules, stability, tails, block splits, sample rates, parameter sweeps).
#include "doctest.h"
#include "tk/api.h"
#include "tk/dsp.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
using namespace tk;

// One malloc counter for the whole test binary (test_c1 uses it too). operator new ends up here as well.
#if defined(__GLIBC__) && !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
namespace tk_test { thread_local bool counting = false; thread_local int mallocs = 0; }
using tk_test::counting; using tk_test::mallocs;
extern "C" {
void* __libc_malloc(size_t); void* __libc_calloc(size_t, size_t); void* __libc_realloc(void*, size_t); void* __libc_memalign(size_t, size_t); void __libc_free(void*);
void* malloc(size_t n) { if (counting) mallocs++; return __libc_malloc(n); }
void* calloc(size_t n, size_t s) { if (counting) mallocs++; return __libc_calloc(n, s); }
void* realloc(void* p, size_t n) { if (counting) mallocs++; return __libc_realloc(p, n); }
void* aligned_alloc(size_t a, size_t n) { if (counting) mallocs++; return __libc_memalign(a, n); }
void free(void* p) { if (counting && p) mallocs++; __libc_free(p); }
}
#define TK_CTRL_COUNTS 1
#endif

namespace {
using Buf = std::vector<float>;
struct St { Buf l, r; size_t size() const { return l.size(); } };
using Params = std::vector<float>;

std::vector<std::string> allIds() { std::vector<std::string> v; for (auto& [k, d] : Defs::get().effects) v.push_back(k); std::sort(v.begin(), v.end()); return v; }
const ModuleDef& defOf(const std::string& id) { return Defs::get().effects.at(id); }
bool continuous(const ParamDef& p) { return p.options.empty() && p.step == 0; }
void set(const ModuleDef& d, Params& x, const char* name, float v) { const int i = d.index(name); REQUIRE(i >= 0); x[(size_t)i] = v; }

/** load like the mixer does: prepare, data, parameters (immediate), tempo, settle */
void load(Effect& e, double sr, const Params& x, bool offline = true, const std::string& data = "") {
    e.setOffline(offline); e.prepare(sr); e.setData(data.empty() ? e.def.data : data, builtinSamples());
    for (size_t i = 0; i < x.size(); i++) e.setParam((int)i, x[i], true);
    e.setTempo(120); e.settle(); e.transport(true, 0);
}
std::unique_ptr<Effect> make(const std::string& id, double sr, const Params& x, bool offline = true) { auto e = makeEffect(id); REQUIRE(e); load(*e, sr, x, offline); return e; }
St noise(size_t n, float a = .3f) { St s { Buf(n), Buf(n) }; Rng g(5), h(9); for (size_t i = 0; i < n; i++) { s.l[i] = a * g.bi(); s.r[i] = a * h.bi(); } return s; }
St sine(size_t n, double sr, double f = 220, float a = .3f) { St s { Buf(n), {} }; for (size_t i = 0; i < n; i++) s.l[i] = a * (float)std::sin(6.283185307179586 * f * (double)i / sr); s.r = s.l; return s; }
void run(Effect& e, St& s, size_t from, size_t to, int block = 128, const St* sc = nullptr) {
    for (size_t k = from; k < to;) { const int n = (int)std::min<size_t>((size_t)block, to - k); e.process(&s.l[k], &s.r[k], n, sc ? &sc->l[k] : nullptr, sc ? &sc->r[k] : nullptr); k += (size_t)n; }
}
double peak(const St& s, size_t a, size_t b) { double p = 0; for (size_t i = a; i < b; i++) p = std::max({ p, (double)std::abs(s.l[i]), (double)std::abs(s.r[i]) }); return p; }
double rmsDb(const St& s, size_t a, size_t b) { double e = 1e-20; for (size_t i = a; i < b; i++) e += (double)s.l[i] * s.l[i] + (double)s.r[i] * s.r[i]; return 10 * std::log10(e / (2.0 * (double)(b - a))); }
bool finite(const St& s) { for (auto* c : { &s.l, &s.r }) for (float x : *c) if (!std::isfinite(x)) return false; return true; }
float randomValue(const ParamDef& p, Rng& g) {
    const float n = (float)g.next(); const double pick = g.next();
    float v = pick < .15 ? p.min : pick < .3 ? p.max : p.denorm(n);
    if (!p.options.empty()) v = std::floor((float)g.next() * (float)p.options.size()); else if (p.step > 0) v = std::round(v / p.step) * p.step;
    return clampv(v, p.min, p.max);
}
Params randomParams(const ModuleDef& d, Rng& g) { Params x = d.defaults(); for (size_t i = 0; i < x.size(); i++) if (d.params[i].id != "sc") x[i] = randomValue(d.params[i], g); return x; }
std::string describe(const ModuleDef& d, const Params& x) { std::string s; char b[64]; for (size_t i = 0; i < x.size(); i++) if (x[i] != d.params[i].def) { std::snprintf(b, sizeof b, " %s=%g", d.params[i].id.c_str(), x[i]); s += b; } return s; }
}

TEST_CASE("ctrl-c: no heap use in process, setParam, setTempo, transport") {
#ifdef TK_CTRL_COUNTS
    for (auto& id : allIds()) {
        const ModuleDef& d = defOf(id);
        // offline = false is the live path; offline rendering may allocate by contract
        auto e = make(id, 48000, d.defaults(), false);
        St s = noise(128 * 600), sc = noise(128 * 600, .5f); Rng g(11); float scope[64];
        run(*e, s, 0, 128, 128, &sc);
        std::map<std::string, int> bad;
        for (size_t k = 1; k < 599; k++) {
            const size_t i = k % d.params.size(); const float v = randomValue(d.params[i], g);
            mallocs = 0; counting = true; e->setParam((int)i, v, false); counting = false; if (mallocs) bad["setParam " + d.params[i].id] += mallocs;
            if (k % 7 == 0) { mallocs = 0; counting = true; e->setTempo(60 + (double)(k % 100)); e->transport(k % 14 == 0, (double)k * 13); counting = false; if (mallocs) bad["tempo/transport"] += mallocs; }
            mallocs = 0; counting = true; run(*e, s, k * 128, k * 128 + 128, 128, &sc); (void)e->readScope(scope, scope, 0); (void)e->latency(); (void)e->tail(); counting = false;
            if (mallocs) bad["process"] += mallocs;
        }
        for (auto& [what, n] : bad) { INFO(id << ": " << what << " -> " << n << " heap calls"); CHECK(n == 0); }
    }
#endif
}

TEST_CASE("ctrl-c: random parameter jumps under noise stay finite and below +24 dBFS") {
    for (auto& id : allIds()) {
        const ModuleDef& d = defOf(id); double worst = 0; std::string where;
        for (uint32_t seed = 1; seed <= 4; seed++) {
            auto e = make(id, 44100, d.defaults(), false); St s = noise(128 * 1500), sc = noise(128 * 1500, .5f); Rng g(seed * 101);
            Params x = d.defaults(); bool ok = true;
            for (size_t k = 0; k < 1500; k++) {
                for (int j = 0; j < (seed & 1 ? 1 : 4); j++) if (k % (seed > 2 ? 40 : 3) == 0) { const size_t i = (size_t)(g.next() * (double)x.size()) % x.size(); if (d.params[i].id != "sc") { x[i] = randomValue(d.params[i], g); e->setParam((int)i, x[i], false); } }
                run(*e, s, k * 128, k * 128 + 128, 128, &sc);
                const double p = peak(s, k * 128, k * 128 + 128);
                if (p > worst) { worst = p; where = describe(d, x); }
                if (ok && !(std::isfinite(p))) { ok = false; where = describe(d, x); }
            }
            INFO(id << " seed " << seed << where); CHECK(finite(s));
        }
        std::printf("[jumps] %-11s worst peak %+6.1f dBFS\n", id.c_str(), 20 * std::log10(worst + 1e-12));
        // eq, multiband (+60 dB of static gain stages) and filter (+18 dB out on a +24 dB resonance) may exceed it legitimately
        if (id != "eq" && id != "multiband" && id != "filter") { INFO(id << where); CHECK(worst < 15.85); }
    }
}

TEST_CASE("ctrl-c: silence in, silence out after tail()") {
    const double sr = 44100;
    for (auto& id : allIds()) {
        const ModuleDef& d = defOf(id); Rng g(77); double worstDb = -200; std::string where; int tried = 0;
        std::vector<std::pair<Params, std::string>> sets { { d.defaults(), "" } };
        for (auto& pr : d.presets) { Params x = d.defaults(); for (auto& [i, v] : pr.params) x[(size_t)i] = v; sets.push_back({ x, pr.data }); }
        for (int k = 0; k < 12; k++) sets.push_back({ randomParams(d, g), "" });
        { Params x = d.defaults(); for (auto n : { "fb", "drive" }) if (const int i = d.index(n); i >= 0) x[(size_t)i] = d.params[(size_t)i].max; sets.push_back({ x, "" }); }
        for (auto& [x, data] : sets) {
            auto e = makeEffect(id); load(*e, sr, x, true, data);
            const double tail = e->tail(); if (tail > 20) continue;       // declared as (practically) endless
            const size_t in = (size_t)(1.0 * sr), from = in + (size_t)(tail * sr) + (size_t)e->latency(), end = from + (size_t)(2 * sr);
            St s { Buf(end), Buf(end) }; const St src = noise(in); std::copy(src.l.begin(), src.l.end(), s.l.begin()); std::copy(src.r.begin(), src.r.end(), s.r.begin());
            run(*e, s, 0, end); tried++;
            const double db = 20 * std::log10(peak(s, from, end) + 1e-12);
            if (db > worstDb) { worstDb = db; char b[64]; std::snprintf(b, sizeof b, " tail=%.2f", tail); where = b + describe(d, x); }
        }
        std::printf("[tail]  %-11s after tail() %+7.1f dBFS (%d sets)%s\n", id.c_str(), worstDb, tried, worstDb > -60 ? where.c_str() : "");
        INFO(id << where); CHECK(worstDb < -60);
    }
    // hiss and crackle run without input: the effect must never be skipped
    CHECK(make("vinyl", 44100, defOf("vinyl").defaults())->tail() > 1000);
}

TEST_CASE("ctrl-c: bit identical for block splits 1, 17, 64, 128") {
    for (auto& id : allIds()) {
        const ModuleDef& d = defOf(id); const size_t seg = 17 * 128, n = seg * 12;
        St ref; const St sc = noise(n, .5f);
        for (int block : { 128, 1, 17, 64 }) {
            auto e = make(id, 44100, d.defaults()); St s = noise(n); Rng g(31);
            for (size_t k = 0; k < 12; k++) {
                if (k) for (int j = 0; j < 3; j++) { const size_t i = (size_t)(g.next() * (double)d.params.size()) % d.params.size(); const float v = randomValue(d.params[i], g); e->setParam((int)i, v, false); }
                if (k == 6) { e->setTempo(93); e->transport(true, 480); }
                // process() takes at most 128 frames; changes happen on multiples of seg for every split
                run(*e, s, k * seg, (k + 1) * seg, block, &sc);
            }
            if (block == 128) { ref = s; continue; }
            size_t first = n; double diff = 0; for (size_t i = 0; i < n; i++) if (s.l[i] != ref.l[i] || s.r[i] != ref.r[i]) { first = std::min(first, i); diff = std::max(diff, (double)std::max(std::abs(s.l[i] - ref.l[i]), std::abs(s.r[i] - ref.r[i]))); }
            INFO(id << " block " << block << " first difference at " << first << " max " << diff); CHECK(first == n);
        }
    }
}

TEST_CASE("ctrl-c: 44.1, 48, 96 and 192 kHz are finite and similarly loud") {
    for (auto& id : allIds()) {
        const ModuleDef& d = defOf(id); double worst = 0; std::string where;
        std::vector<Params> sets { d.defaults() }; std::vector<std::string> names { "Default" };
        for (auto& pr : d.presets) { Params x = d.defaults(); for (auto& [i, v] : pr.params) x[(size_t)i] = v; sets.push_back(x); names.push_back(pr.name); }
        for (size_t k = 0; k < sets.size(); k++) {
            Params x = sets[k]; if (id == "vinyl") { set(d, x, "noise", 0); set(d, x, "crack", 0); }
            double first = 0;
            for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 }) {
                auto e = make(id, sr, x); const size_t n = (size_t)(3 * sr);
                St s = sine(n, sr, 110, .15f); for (double f : { 440.0, 1500.0, 5000.0 }) { const St t = sine(n, sr, f, .08f); for (size_t i = 0; i < n; i++) { s.l[i] += t.l[i]; s.r[i] += t.r[i]; } }
                const St sc = sine(n, sr, 90, .5f); run(*e, s, 0, n, 128, &sc);
                INFO(id << " " << names[k] << " at " << sr); CHECK(finite(s));
                const double db = rmsDb(s, n / 3, n);
                if (sr == 44100) first = db; else if (std::abs(db - first) > worst && first > -60) { worst = std::abs(db - first); where = names[k] + " @" + std::to_string((int)sr); }
            }
        }
        std::printf("[rates] %-11s max level difference %4.1f dB %s\n", id.c_str(), worst, worst > 1 ? where.c_str() : "");
        if (id != "reverb" && id != "conv") { INFO(id << " " << where); CHECK(worst < 3); }    // synthesised responses differ per rate
    }
}

TEST_CASE("ctrl-c: a declared latency is the delay of the main path") {
    for (auto& id : allIds()) {
        const ModuleDef& d = defOf(id);
        for (double sr : { 44100.0, 96000.0 }) {
            Params x = d.defaults();      // neutral, so that filter group delay is not counted as latency
            if (id == "filter") { set(d, x, "cut", 20000); set(d, x, "res", 0); }
            if (id == "distortion") { set(d, x, "tone", 20000); set(d, x, "drive", 0); }
            auto e = make(id, sr, x); const int lat = e->latency(); if (lat == 0) continue;
            const size_t n = 1 << 15; St in = noise(n, .05f); float a = 0, b = 0; for (size_t i = 0; i < n; i++) { a += .3f * (in.l[i] - a); b += .3f * (in.r[i] - b); in.l[i] = a; in.r[i] = b; }
            St s = in; run(*e, s, 0, n);
            int best = 0; double top = 0; for (int lag = 0; lag < 6000; lag++) { double c = 0; for (size_t i = 8000; i < 24000; i++) c += (double)in.l[i] * s.l[i + (size_t)lag]; if (std::abs(c) > top) { top = std::abs(c); best = lag; } }
            std::printf("[latency] %-11s @%d declared %d measured %d\n", id.c_str(), (int)sr, lat, best);
            // pitch declares its 20 ms grain delay like the web version; its mix knob has an undelayed dry path
            if (id != "pitch") { INFO(id << " " << sr); CHECK(std::abs(best - lat) <= 2); }
        }
    }
}

TEST_CASE("ctrl-c: prepare() leaves no residue") {
    for (auto& id : allIds()) {
        const ModuleDef& d = defOf(id); const size_t n = 44100;
        auto fresh = make(id, 44100, d.defaults()); St a = noise(n); const St sc = noise(n, .5f); run(*fresh, a, 0, n, 128, &sc);
        auto used = make(id, 44100, d.defaults()); Rng g(3); St junk = noise(n, .9f);
        for (size_t k = 0; k + 1280 <= n; k += 1280) { const size_t i = (size_t)(g.next() * (double)d.params.size()) % d.params.size(); used->setParam((int)i, randomValue(d.params[i], g), false); run(*used, junk, k, k + 1280, 128, &sc); }
        used->setTempo(77); used->transport(true, 999);
        load(*used, 44100, d.defaults()); St b = noise(n); run(*used, b, 0, n, 128, &sc);
        double diff = 0; for (size_t i = 0; i < n; i++) diff = std::max({ diff, (double)std::abs(a.l[i] - b.l[i]), (double)std::abs(a.r[i] - b.r[i]) });
        INFO(id << " differs by " << diff); CHECK(diff < 1e-6);
    }
}

TEST_CASE("ctrl-c: decaying tails do not slow down (denormals)") {
    for (auto& id : allIds()) {
        const ModuleDef& d = defOf(id); Params x = d.defaults();
        for (auto n : { "fb", "res", "decay" }) if (const int i = d.index(n); i >= 0) x[(size_t)i] = d.params[(size_t)i].max * .9f;
        if (id == "vinyl") { set(d, x, "noise", 0); set(d, x, "crack", 0); }
        auto e = make(id, 44100, x); St s = noise(22050); run(*e, s, 0, s.size());
        // one second blocks of silence for 90 s: the slowest one must cost about as much as noise
        auto second = [&](bool loud) { St q = loud ? noise(44100) : St { Buf(44100), Buf(44100) }; double best = 1e9; const auto t = std::chrono::steady_clock::now(); run(*e, q, 0, q.size()); best = std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count(); return best; };
        const double loud = std::min(second(true), second(true)); double worst = 0; int at = 0;
        for (int k = 0; k < 90; k++) { const double t = second(false); if (t > worst) { worst = t; at = k; } }
        if (worst > 2.5 * loud + .002) { const double again = second(false); worst = std::min(worst, std::max(again, loud)); }
        std::printf("[denormal] %-11s noise %.2f ms/s, slowest silent second %.2f ms/s (at %d s)\n", id.c_str(), loud * 1000, worst * 1000, at);
        INFO(id); CHECK(worst < 4 * loud + .004);
    }
}

namespace {
/** settings in which every parameter of the effect is audible */
Params audible(const std::string& id, const std::string& par) {
    const ModuleDef& d = defOf(id); Params x = d.defaults();
    auto s = [&](const char* n, float v) { if (par != n) set(d, x, n, v); };
    if (id == "vinyl") { s("noise", 0); s("crack", 0); }
    if (id == "delay") { s("sync", 0); s("time", .05f); s("wet", .7f); s("fb", .4f); }
    if (id == "flanger" || id == "phaser") s("rate", 1);
    if (id == "eq") { for (int b = 1; b <= 7; b++) set(d, x, ("b" + std::to_string(b) + "t").c_str(), 0); const int b = par.size() == 3 && par[0] == 'b' ? par[1] - '0' : 3; set(d, x, ("b" + std::to_string(b) + "t").c_str(), 1); if (par != "b" + std::to_string(b) + "g") set(d, x, ("b" + std::to_string(b) + "g").c_str(), 9); if (par != "b" + std::to_string(b) + "f") set(d, x, ("b" + std::to_string(b) + "f").c_str(), 300); }
    if (id == "filter") { s("sync", 0); s("amt", 1); s("env", 1); }
    if (id == "formant") { s("sync", 0); s("depth", .5f); }
    if (id == "tremolo") s("sync", 0);
    if (id == "ring") s("amt", 4);
    if (id == "pitch") { s("semi", 7); s("mix", .7f); s("fb", .3f); s("dly", .05f); }
    if (id == "exciter") s("bass", .5f);
    if (id == "pump") { s("filt", .3f); s("div", 7); }
    if (id == "comp") s("thr", -30);
    if (id == "gate") s("thr", -40);
    if (id == "limiter") s("gain", 9);
    if (id == "stereo") { s("haas", 5); s("bass", 200); }
    if (id == "gain") s("mode", 0);
    return x;
}
/** largest second difference: a step or a kink in the signal shows up, a slow level or filter change hardly does */
double rough(const St& s, size_t a, size_t b) { double m = 0; for (size_t i = std::max<size_t>(a, 2); i < b; i++) for (auto* c : { &s.l, &s.r }) m = std::max(m, (double)std::abs((*c)[i] - 2 * (*c)[i - 1] + (*c)[i - 2])); return m; }
/** roughness of a transition from value a to b relative to the settled sound at values in between */
double sweepRatio(const std::string& id, size_t par, float from, float to, double seconds) {
    const ModuleDef& d = defOf(id); const ParamDef& p = d.params[par]; const double sr = 44100;
    const size_t lead = (size_t)(.7 * sr), len = (size_t)(std::max(seconds, .001) * sr), n = lead + len + (size_t)(.3 * sr);
    // the sidechain effects get a steady key, otherwise their detectors have nothing to do
    const St sc = sine(n, sr, 90, .25f);
    double settled = 0;
    const bool enumerated = !p.options.empty() || p.step >= 1;
    for (int k = 0; k <= 8; k++) {
        const float u = (float)k / 8; float v = enumerated ? (k <= 4 ? from : to) : p.denorm(p.norm(from) + u * (p.norm(to) - p.norm(from)));
        Params x = audible(id, p.id); x[par] = v; auto e = make(id, sr, x); St s = sine(n, sr); run(*e, s, 0, n, 128, &sc);
        settled = std::max(settled, rough(s, lead, n));
    }
    double moved = 0;
    Params x = audible(id, p.id); x[par] = from; auto e = make(id, sr, x); St s = sine(n, sr);
    run(*e, s, 0, lead / 128 * 128, 128, &sc); size_t k = lead / 128 * 128;
    for (; k < n; k += 128) {
        const double u = seconds > 0 ? std::min(1.0, (double)(k - lead / 128 * 128) / (seconds * sr)) : 1.0;
        const float v = enumerated ? to : p.denorm((float)(p.norm(from) + u * (p.norm(to) - p.norm(from))));
        e->setParam((int)par, v, false); run(*e, s, k, std::min(n, k + 128), 128, &sc);
    }
    moved = rough(s, lead / 128 * 128, n);
    return moved / std::max(settled, 6e-4);          // 6e-4: twice the curvature of the test sine
}
}

TEST_CASE("ctrl-c: every parameter can be faded without clicks or zipper noise") {
    // exceptions, each with its reason (see the controller report)
    const std::set<std::string> stepped { "delay time", "pitch dly" };      // gliding read position = tape-style pitch bend
    for (auto& id : allIds()) {
        const ModuleDef& d = defOf(id);
        for (size_t i = 0; i < d.params.size(); i++) {
            const ParamDef& p = d.params[i]; if (p.id == "sc" || id == "scope") continue;
            double r;
            if (!p.options.empty() || p.step >= 1) {
                if (p.id == "semi" || p.id == "fine" || p.id == "det" || p.id == "rot" || p.id == "phase") r = std::max(sweepRatio(id, i, p.min, p.max, .5), sweepRatio(id, i, p.max, p.min, .5));
                else { const float hi = p.options.empty() ? p.max : (float)p.options.size() - 1; r = 0; for (float v = p.min + 1; v <= hi; v++) r = std::max(r, sweepRatio(id, i, v - 1, v, 0)); }
            } else r = std::max(sweepRatio(id, i, p.min, p.max, .5), sweepRatio(id, i, p.max, p.min, .5));
            if (r > 2) std::printf("[fade]  %-11s %-8s %s ratio %.1f\n", id.c_str(), p.id.c_str(), continuous(p) ? "continuous" : "stepped   ", r);
            if (!stepped.count(id + " " + p.id) && continuous(p)) { INFO(id << " " << p.id << " ratio " << r); CHECK(r < 4); }
        }
    }
}
