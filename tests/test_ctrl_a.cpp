// Controller A: generic checks over all instruments (realtime rules, stability, voice life cycle, block splits, sample rates, parameter fades).
#include "doctest.h"
#include "tk/api.h"
#include "tk/dsp.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <set>
#include <string>
using namespace tk;

// the binary-wide malloc counter lives in test_ctrl_c.cpp
#if defined(__GLIBC__) && !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
namespace tk_test { extern thread_local bool counting; extern thread_local int mallocs; }
#define TK_A_COUNTS 1
#endif

namespace tk::detail { uint64_t enableFtz(); void restoreFp(uint64_t); }   // the engine renders with flush-to-zero

namespace {
struct St { std::vector<float> l, r; };
using Params = std::vector<float>;
std::vector<std::string> ids() { std::vector<std::string> v; for (auto& [k, d] : Defs::get().instruments) v.push_back(k); std::sort(v.begin(), v.end()); return v; }
const ModuleDef& defOf(const std::string& id) { return Defs::get().instruments.at(id); }
bool isPads(const std::string& id) { return id == "drumpad" || id == "slicer"; }
void set(const ModuleDef& d, Params& x, const char* name, float v) { const int i = d.index(name); if (i >= 0) x[(size_t)i] = v; }
Params presetParams(const ModuleDef& d, int q) { auto x = d.defaults(); if (q >= 0) for (auto& [i, v] : d.presets[(size_t)q].params) x[(size_t)i] = v; return x; }
const std::string& dataOf(const ModuleDef& d, int q) { return q >= 0 && !d.presets[(size_t)q].data.empty() ? d.presets[(size_t)q].data : d.data; }
std::string nameOf(const ModuleDef& d, int q) { return d.id + " " + std::to_string(q + 1) + " " + (q < 0 ? std::string("Default") : d.presets[(size_t)q].name); }
void load(Instrument& m, double sr, const Params& x, const std::string& data) {
    m.prepare(sr); m.setData(data, builtinSamples()); for (size_t i = 0; i < x.size(); i++) m.setParam((int)i, x[i], true); m.setTempo(120); m.settle();
}
std::unique_ptr<Instrument> make(const std::string& id, double sr, const Params& x, int preset = -1) { auto m = makeInstrument(id); REQUIRE(m); load(*m, sr, x, dataOf(m->def, preset)); return m; }
void run(Instrument& m, St& o, int frames, int block = 128) {
    const size_t at = o.l.size(); o.l.resize(at + (size_t)frames, 0.f); o.r.resize(at + (size_t)frames, 0.f);
    for (int k = 0; k < frames;) { const int n = std::min(frames - k, block); m.render(&o.l[at + (size_t)k], &o.r[at + (size_t)k], n); k += n; }
}
float peak(const St& s, size_t a = 0, size_t b = (size_t)-1) { float p = 0; for (size_t i = a; i < std::min(b, s.l.size()); i++) { if (!std::isfinite(s.l[i]) || !std::isfinite(s.r[i])) return INFINITY; p = std::max({ p, std::abs(s.l[i]), std::abs(s.r[i]) }); } return p; }
double rms(const St& s, size_t a = 0, size_t b = (size_t)-1) { b = std::min(b, s.l.size()); double e = 0; for (size_t i = a; i < b; i++) e += (double)s.l[i] * s.l[i] + (double)s.r[i] * s.r[i]; return std::sqrt(e / (2.0 * (double)std::max<size_t>(1, b - a))); }
double rough(const St& s, size_t a, size_t b) { double m = 0; for (size_t i = std::max<size_t>(a, 2); i < std::min(b, s.l.size()); i++) for (auto* c : { &s.l, &s.r }) m = std::max(m, (double)std::abs((*c)[i] - 2 * (*c)[i - 1] + (*c)[i - 2])); return m; }
float key0(const std::string& id) { return isPads(id) ? 60.f : 57.f; }
}

TEST_CASE("ctrl-a: no allocation on the audio thread") {
#ifdef TK_A_COUNTS
    for (auto& id : ids()) {
        const ModuleDef& d = defOf(id);
        for (int q = -1; q < (int)d.presets.size(); q++) {
            auto m = make(id, 44100, presetParams(d, q), q); float l[128] = {}, r[128] = {}; Rng rnd(7);
            tk_test::mallocs = 0; tk_test::counting = true;
            for (int k = 0; k < 40; k++) { m->noteOn({ k + 1, (float)(36 + k % 40), .9f }); m->render(l, r, 1 + k * 3 % 128); }
            m->slide(64, .05); m->setPitch(120); m->setTempo(97);
            for (int k = 0; k < 200; k++) {
                const int i = (int)(rnd.next() * (double)d.params.size()); m->setParam(i, d.params[(size_t)i].denorm((float)rnd.next()), false);
                if (k % 17 == 0) m->noteOn({ 100 + k, 60, .8f });
                m->render(l, r, 128);
            }
            for (int k = 0; k < 20; k++) m->noteOff(k + 1);
            m->kill(30); m->render(l, r, 128); m->kill(-1); m->render(l, r, 128);
            tk_test::counting = false;
            INFO(nameOf(d, q)); CHECK(tk_test::mallocs == 0);
        }
    }
#endif
}

TEST_CASE("ctrl-a: random parameter jumps stay finite and below +24 dBFS") {
    for (auto& id : ids()) {
        const ModuleDef& d = defOf(id); Rng rnd(11); float worst = 0; bool finite = true;
        for (int round = 0; round < 6; round++) {
            auto m = make(id, 44100, d.defaults()); St s; int64_t n = 1;
            for (int k = 0; k < 250; k++) {
                if (k % 12 == 0) m->noteOn({ n++, isPads(id) ? (float)(60 + n % 12) : (float)(30 + rnd.next() * 60), .9f });
                if (k % 12 == 9 && n > 3) m->noteOff(n - 3);
                for (size_t i = 0; i < d.params.size(); i++) if (d.params[i].id != "level" && rnd.next() < .08) {
                    const double u = rnd.next(); m->setParam((int)i, d.params[i].denorm(u < .2 ? 0.f : u > .8 ? 1.f : (float)rnd.next()), false);
                }
                run(*m, s, 128);
            }
            const float p = peak(s); finite &= std::isfinite(p); worst = std::max(worst, p);
        }
        INFO(id << " peak " << worst); CHECK(finite); CHECK(worst < 15.85f);
    }
}

TEST_CASE("ctrl-a: voice stealing and no hanging voices") {
    for (auto& id : ids()) {
        const ModuleDef& d = defOf(id);
        auto m = make(id, 44100, d.defaults()); St s;
        for (int k = 0; k < 200; k++) { m->noteOn({ k + 1, isPads(id) ? (float)(60 + k % 12) : (float)(36 + k % 48), .9f }); run(*m, s, 37); }
        { INFO(id << " steal peak " << peak(s)); CHECK(peak(s) < 15.85f); }
        for (int k = 0; k < 200; k++) m->noteOff(k + 1);
        int blocks = 0; St t; while (m->active() && blocks < 40 * 345) { run(*m, t, 128); blocks++; }
        { INFO(id << " still active after stealing"); CHECK(!m->active()); }
    }
    double longest = 0; std::string who;
    for (auto& id : ids()) {
        const ModuleDef& d = defOf(id);
        for (int q = -1; q < (int)d.presets.size(); q++) {
            auto m = make(id, 44100, presetParams(d, q), q); St s; m->noteOn({ 1, key0(id), .9f }); run(*m, s, 22050); m->noteOff(1);
            float last = 0; int blocks = 0; St t; while (m->active() && blocks < 60 * 345) { t.l.clear(); t.r.clear(); run(*m, t, 128); last = peak(t); blocks++; }
            INFO(nameOf(d, q) << " last block " << last); CHECK(!m->active()); CHECK(last < 2e-3f);
            St u; run(*m, u, 4410); CHECK(peak(u) < 2e-3f);
            if (blocks * 128 / 44100.0 > longest) { longest = blocks * 128 / 44100.0; who = nameOf(d, q); }
        }
    }
    std::printf("[a] longest tail %.1f s (%s)\n", longest, who.c_str());
}

TEST_CASE("ctrl-a: kill fades without a click") {
    for (auto& id : ids()) {
        const ModuleDef& d = defOf(id);
        for (int q = -1; q < (int)d.presets.size(); q++) {
            double worst = 0;
            for (int off = 0; off < 6; off++) {
                auto m = make(id, 44100, presetParams(d, q), q); St s; m->noteOn({ 1, key0(id), .9f });
                run(*m, s, 4000 + off * 37); const size_t at = s.l.size(); m->kill(1); run(*m, s, 4096);
                const double ref = std::max(rough(s, at - 2000, at), 2e-3); worst = std::max(worst, rough(s, at, at + 400) / ref);
                if (off == 0 && peak(s, at + 1500) >= .05f) std::printf("[a] kill %-32s leaves %.2f after 34 ms\n", nameOf(d, q).c_str(), peak(s, at + 1500));
                CHECK(peak(s, at + 4096 - 1000) < .05f);
            }
            if (worst > 1.6) std::printf("[a] kill %-32s roughness ratio %.1f\n", nameOf(d, q).c_str(), worst);
            INFO(nameOf(d, q) << " ratio " << worst);
            // Techno-Brett: the drive stage amplifies the 20 Hz high-pass tail after the voice has ended, as in the web version; no step in the signal
            CHECK(worst < (id == "drumsynth" && q == 3 ? 5 : 3));
        }
    }
}

TEST_CASE("ctrl-a: every key 0..127 is finite") {
    for (auto& id : ids()) {
        const ModuleDef& d = defOf(id);
        for (int q = -1; q < (int)d.presets.size(); q++) {
            auto m = make(id, 44100, presetParams(d, q), q); float worst = 0;
            for (int key = 0; key < 128; key++) { St s; m->noteOn({ key + 1, (float)key, 1.f }); run(*m, s, 512); m->noteOff(key + 1); m->kill(-1); run(*m, s, 384); worst = std::max(worst, peak(s)); }
            INFO(nameOf(d, q) << " peak " << worst); CHECK(worst < 15.85f);
        }
    }
}

TEST_CASE("ctrl-a: block splits do not change the result") {
    for (auto& id : ids()) {
        const ModuleDef& d = defOf(id);
        for (int q = -1; q < (int)d.presets.size(); q++) {
            auto play = [&](int block) {
                auto m = make(id, 44100, presetParams(d, q), q); St s;
                m->noteOn({ 1, key0(id) }); run(*m, s, 1001, block); m->noteOn({ 2, key0(id) + 4 }); run(*m, s, 3000, block);
                m->setParam(d.index("level"), -6, false); m->setPitch(50); run(*m, s, 2000, block); m->slide(key0(id) + 7, .05); run(*m, s, 1999, block);
                m->noteOff(1); run(*m, s, 1500, block); m->noteOn({ 3, key0(id) - 5 }); run(*m, s, 3000, block); m->kill(-1); run(*m, s, 600, block); return s;
            };
            const St a = play(128); const float p = std::max(peak(a), 1e-3f);
            for (int block : { 1, 17, 64 }) {
                const St b = play(block); float worst = 0; size_t first = 0;
                for (size_t i = 0; i < a.l.size(); i++) { const float e = std::max(std::abs(a.l[i] - b.l[i]), std::abs(a.r[i] - b.r[i])); if (e > 1e-4f * p && !first) first = i; worst = std::max(worst, e); }
                if (worst > 1e-4f * p) std::printf("[a] split %-32s block %3d error %.2g of peak, first at %zu\n", nameOf(d, q).c_str(), block, worst / p, first);
                INFO(nameOf(d, q) << " block " << block); CHECK(worst <= 1e-4f * p);
            }
        }
    }
}

TEST_CASE("ctrl-a: prepare() leaves no residue") {
    for (auto& id : ids()) {
        const ModuleDef& d = defOf(id);
        for (int q = -1; q < (int)d.presets.size(); q++) {
            const Params x = presetParams(d, q);
            auto play = [&](Instrument& m) { St s; m.noteOn({ 1, key0(id) }); run(m, s, 6000); m.noteOff(1); run(m, s, 3000); return s; };
            auto a = make(id, 44100, x, q); const St fresh = play(*a);
            auto b = make(id, 44100, x, q); St junk; b->setPitch(700); for (int k = 0; k < 30; k++) { b->noteOn({ 50 + k, (float)(40 + k) }); run(*b, junk, 300); }
            b->setPitch(0); b->prepare(44100);
            St z; { INFO(nameOf(d, q) << " sounds after prepare"); run(*b, z, 2000); CHECK(peak(z) < 1e-6f); }
            load(*b, 44100, x, dataOf(d, q)); const St again = play(*b); float worst = 0;
            for (size_t i = 0; i < fresh.l.size(); i++) worst = std::max({ worst, std::abs(fresh.l[i] - again.l[i]), std::abs(fresh.r[i] - again.r[i]) });
            if (worst > 1e-4f) std::printf("[a] residue %-32s %.2g\n", nameOf(d, q).c_str(), worst);
            INFO(nameOf(d, q)); CHECK(worst <= 1e-4f);
        }
    }
}

namespace {
/** period in seconds by normalised autocorrelation of the mid signal, 0 if not clearly periodic */
double period(const St& s, double sr) {
    const size_t a = (size_t)(.15 * sr), w = (size_t)(.1 * sr); std::vector<float> m(w * 2); for (size_t i = 0; i < m.size(); i++) m[i] = s.l[a + i] + s.r[a + i];
    const int lo = (int)(sr / 1000), hi = (int)(sr / 80); std::vector<double> c((size_t)hi + 1, 0); double best = 0;
    for (int lag = lo; lag <= hi; lag++) { double xy = 0, xx = 1e-20, yy = 1e-20; for (size_t i = 0; i < w; i++) { xy += (double)m[i] * m[i + (size_t)lag]; xx += (double)m[i] * m[i]; yy += (double)m[i + (size_t)lag] * m[i + (size_t)lag]; } c[(size_t)lag] = xy / std::sqrt(xx * yy); best = std::max(best, c[(size_t)lag]); }
    if (best < .85) return 0;
    for (int lag = lo + 1; lag < hi; lag++) if (c[(size_t)lag] > .95 * best && c[(size_t)lag] >= c[(size_t)lag - 1] && c[(size_t)lag] >= c[(size_t)lag + 1]) return lag / sr;
    return 0;
}
}

TEST_CASE("ctrl-a: 44.1 to 192 kHz are finite with similar level and pitch") {
    for (auto& id : ids()) {
        const ModuleDef& d = defOf(id);
        for (int q = -1; q < (int)d.presets.size(); q++) {
            double level[4], per[4]; const double rates[4] = { 44100, 48000, 96000, 192000 };
            for (int k = 0; k < 4; k++) { auto m = make(id, rates[k], presetParams(d, q), q); St s; m->noteOn({ 1, key0(id) }); run(*m, s, (int)(.5 * rates[k])); { INFO(nameOf(d, q) << " " << rates[k]); CHECK(peak(s) < 15.85f); } level[k] = rms(s); per[k] = period(s, rates[k]); }
            for (int k = 1; k < 4; k++) {
                const double db = 20 * std::log10((level[k] + 1e-9) / (level[0] + 1e-9)), dp = per[0] > 0 && per[k] > 0 ? per[k] / per[0] - 1 : 0;
                if (std::abs(db) > 1.5 || std::abs(dp) > .02) std::printf("[a] rate %-32s %6.0f level %+.1f dB period %+.1f %%\n", nameOf(d, q).c_str(), rates[k], db, dp * 100);
                // white noise buffers at the context rate lose power per band at high rates, as in the web version
                INFO(nameOf(d, q) << " " << rates[k]); CHECK(std::abs(db) < (rates[k] > 100000 ? 8 : 6));
            }
        }
    }
}

TEST_CASE("ctrl-a: long decays do not slow down through denormals") {
    const uint64_t fp = tk::detail::enableFtz();
    for (auto& id : ids()) {
        const ModuleDef& d = defOf(id); Params x = d.defaults();
        for (const char* n : { "d", "r", "fD", "fR", "dec", "nDec", "decay" }) { const int i = d.index(n); if (i >= 0) x[(size_t)i] = d.params[(size_t)i].max; }
        for (int k = 1; k <= 6; k++) { set(d, x, ("d" + std::to_string(k)).c_str(), 10); set(d, x, ("rl" + std::to_string(k)).c_str(), 10); set(d, x, ("s" + std::to_string(k)).c_str(), 0); }
        set(d, x, "s", 0); set(d, x, "fS", 0);
        auto m = make(id, 44100, x); St s; m->noteOn({ 1, key0(id) }); run(*m, s, 4410); m->noteOff(1);
        float l[128] = {}, r[128] = {}; std::vector<double> ms;
        for (int sec = 0; sec < 40; sec++) { double best = 1e9; for (int rep = 0; rep < 3; rep++) { const auto t = std::chrono::steady_clock::now(); for (int b = 0; b < 115; b++) { std::fill(l, l + 128, 0.f); std::fill(r, r + 128, 0.f); m->render(l, r, 128); } best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count()); } ms.push_back(best); }
        const double early = *std::max_element(ms.begin(), ms.begin() + 3), late = *std::max_element(ms.begin() + 3, ms.end());
        if (late > 2 * early + .5) std::printf("[a] denormal %-10s early %.2f ms late %.2f ms\n", id.c_str(), early, late);
        INFO(id << " early " << early << " late " << late); CHECK(late < 4 * early + 1);
    }
    tk::detail::restoreFp(fp);
}

namespace {
/** base setting under which parameter `name` is audible and clicks are not hidden by bright waveforms */
Params audible(const ModuleDef& d, const std::string& name) {
    Params x = d.defaults();
    set(d, x, "s", 1); set(d, x, "a", .002f); set(d, x, "chorus", 0); set(d, x, "drive", 0); set(d, x, "fEnv", 0); set(d, x, "lfoPitch", 0); set(d, x, "lfoCut", 0); set(d, x, "lfoAmp", 0);
    if (name != "fCut" && name != "tone") { set(d, x, "fType", 0); set(d, x, "fCut", 900); set(d, x, "fRes", .1f); }
    if (d.id == "acid") { set(d, x, "d", 6); set(d, x, "fEnv", 0); }
    if (name == "lfoRate" || name == "lfoShape") { set(d, x, d.index("lfoAmp") >= 0 ? "lfoAmp" : "lfoCut", d.index("lfoAmp") >= 0 ? .6f : 1200); }
    if (name == "fA" || name == "fD" || name == "fS" || name == "fR") set(d, x, "fEnv", .5f);
    if (name == "pA" || name == "pD" || name == "pS") set(d, x, "pEnv", .5f);
    if (name == "lRate") set(d, x, "lPos", .5f);
    if (name == "uniDet" || name == "uniSpr") { set(d, x, "uni", 3); set(d, x, "voices", 2); }
    if (name == "subW") set(d, x, "sub", .6f);
    if (name == "modAmt" || name == "mod") { set(d, x, "vol3", .3f); if (name == "modAmt") set(d, x, "mod", 1); }
    if (name == "percV" || name == "percD") set(d, x, "perc", 1);
    if (name == "lesA") set(d, x, "les", 2);
    if (name == "dblI") set(d, x, "dbl", .7f);
    if (d.id == "drumsynth") { set(d, x, "body", .8f); set(d, x, "dec", 3); set(d, x, "nDec", 3);
        if (name == "nFreq" || name == "nRes" || name == "noise") { set(d, x, "noise", .5f); set(d, x, "body", 0); }
        if (name == "mFreq" || name == "metal") { set(d, x, "metal", .5f); } if (name == "burst") { set(d, x, "model", 2); set(d, x, "noise", .5f); } }
    if (d.id == "fm") { if (name.size() == 2 && name.back() >= '2') { const std::string n(1, name.back()); set(d, x, ("l" + n).c_str(), .5f); } for (int k = 1; k <= 6; k++) set(d, x, ("s" + std::to_string(k)).c_str(), .8f); if (name == "fb") set(d, x, "l6", .5f); }
    return x;
}
}

TEST_CASE("ctrl-a: parameters can be faded on a sounding note without clicks") {
    const double sr = 44100;
    for (auto& id : ids()) {
        const ModuleDef& d = defOf(id); std::string dead, stepped;
        for (size_t i = 0; i < d.params.size(); i++) {
            const ParamDef& p = d.params[i]; const bool enumerated = !p.options.empty() || p.step >= 1;
            const Params base = audible(d, p.id);
            auto sweep = [&](float from, float to, double& changed, size_t len = 128 * 172) {
                const size_t lead = 128 * 100, n = lead + 128 * 272;
                double settled = 0;
                for (int k = 0; k <= 8; k++) { Params x = base; x[i] = enumerated ? (k <= 4 ? from : to) : p.denorm(p.norm(from) + (float)k / 8 * (p.norm(to) - p.norm(from)));
                    auto m = make(id, sr, x); St s; m->noteOn({ 1, key0(id) }); run(*m, s, (int)n); settled = std::max(settled, rough(s, lead, n)); }
                Params x = base; x[i] = from;
                auto m = make(id, sr, x), same = make(id, sr, x); St s, u; m->noteOn({ 1, key0(id) }); same->noteOn({ 1, key0(id) }); run(*m, s, (int)lead); run(*same, u, (int)n);
                for (size_t k = lead; k < n; k += 128) { const double t = std::min(1.0, (double)(k - lead) / len); m->setParam((int)i, enumerated ? to : p.denorm(p.norm(from) + (float)t * (p.norm(to) - p.norm(from))), false); run(*m, s, 128); }
                double diff = 0, ref = 1e-12; for (size_t k = lead; k < n; k++) { diff += std::pow((double)s.l[k] - u.l[k], 2) + std::pow((double)s.r[k] - u.r[k], 2); ref += (double)u.l[k] * u.l[k] + (double)u.r[k] * u.r[k]; }
                changed = std::max(changed, diff / ref);
                return rough(s, lead, n) / std::max(settled, 5e-4);
            };
            const float hi = p.options.empty() ? p.max : (float)p.options.size() - 1; double changed = 0;
            const double ratio = std::max(sweep(p.min, hi, changed), sweep(hi, p.min, changed));
            if (!enumerated) { double c = 0; const double j = std::max(sweep(p.min, hi, c, 128), sweep(hi, p.min, c, 128)); if (j > 3) std::printf("[fade] %-10s %s single jump ratio %.1f\n", id.c_str(), p.id.c_str(), j); }
            if (changed < 1e-6) dead += " " + p.id;
            if (ratio > 2) { char b[64]; std::snprintf(b, sizeof b, " %s%s=%.1f", p.id.c_str(), enumerated ? "(step)" : "", ratio); stepped += b; }
            if (!enumerated && changed >= 1e-6) { INFO(id << " " << p.id << " ratio " << ratio); CHECK(ratio < 4); }
        }
        std::printf("[fade] %-10s rough:%s\n[fade] %-10s no effect on a sounding note:%s\n", id.c_str(), stepped.c_str(), id.c_str(), dead.c_str());
    }
}

TEST_CASE("ctrl-a: block splits during parameter glides") {
    for (auto& id : ids()) {
        const ModuleDef& d = defOf(id);
        auto play = [&](int block) {
            Params x = audible(d, ""); auto m = make(id, 44100, x); St s; m->noteOn({ 1, key0(id) }); run(*m, s, 1280, block);
            for (size_t i = 0; i < d.params.size(); i++) if (d.params[i].options.empty() && d.params[i].step < 1) m->setParam((int)i, d.params[i].denorm(.6f), false);
            run(*m, s, 6000, block); return s;
        };
        const St a = play(128); const float p = std::max(peak(a), 1e-3f); float worst = 0;
        for (int block : { 1, 17, 64 }) { const St b = play(block); for (size_t i = 0; i < a.l.size(); i++) worst = std::max({ worst, std::abs(a.l[i] - b.l[i]), std::abs(a.r[i] - b.r[i]) }); }
        if (worst > 1e-3f * p) std::printf("[a] glide split %-10s error %.2g of peak\n", id.c_str(), worst / p);
        INFO(id << " " << worst / p); CHECK(worst <= 1e-3f * p);
    }
}
