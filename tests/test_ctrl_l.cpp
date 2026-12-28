// Independent check of the live instrument parameters: clicks, NaN, denormals, end state, stealing, block splits, CPU.
#include "doctest.h"
#include "tk/api.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <functional>
#include <map>
#include <string>
#include <vector>
using namespace tk;
namespace {
struct St { std::vector<float> l, r; };
using Set = std::vector<std::pair<std::string, float>>;
constexpr double kSr = 44100;
double cpuMs() {
#ifdef _WIN32
    return 1e3 * (double)std::clock() / CLOCKS_PER_SEC;
#else
    timespec t; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return (double)t.tv_sec * 1e3 + (double)t.tv_nsec * 1e-6;
#endif
}
/** settings under which a parameter can be heard */
Set base(const std::string& id, const std::string& n) {
    Set x = { { "s", 1.f }, { "a", .002f }, { "chorus", 0 }, { "drive", 0 }, { "fType", 0 }, { "fCut", 2500 }, { "fRes", .1f } };
    auto add = [&](const char* k, float v) { x.push_back({ k, v }); };
    if (n == "d") add("s", .2f);
    if (n == "lfoRate") add("lfoPitch", 40), add("lfoCut", 1200), add("lfoAmp", .5f);
    if (n == "pA" || n == "pD" || n == "pS") add("pEnv", .5f);
    if (n == "lRate") add("lPos", .5f);
    if (n == "uniDet" || n == "uniSpr") add("uni", 3), add("voices", 2);
    if (n == "subW") add("sub", .6f);
    if (n == "modAmt" || n == "fi3" || n == "pan3" || n == "ph3" || n == "co3") add("vol3", .4f);
    if (n == "modAmt") add("mod", 1);
    if (n == "percV" || n == "percD") add("perc", 1), add("percV", 1);
    if (n == "lesA") add("les", 2);
    if (n == "dblI" || n == "dbl") add("dbl", .7f);
    if (id == "acid") add("d", 6), add("fD", 4);
    if (id == "sampler") add("loop", 1), add("end", .8f), add("lStart", .3f);
    if (id == "drumsynth") { add("body", .8f), add("dec", 3), add("nDec", 3); if (n == "nFreq" || n == "nRes" || n == "noise" || n == "nDec") add("noise", .5f), add("body", .05f); if (n == "mFreq" || n == "metal") add("metal", .5f); if (n == "pEnv" || n == "pDec") add("pDec", 1), add("pEnv", 24); }
    if (id == "fm") { for (int k = 1; k <= 6; k++) x.push_back({ "s" + std::to_string(k), .8f }); if (n.size() >= 2 && n.back() >= '2' && n.back() <= '6') x.push_back({ std::string("l") + n.back(), .5f }); if (n == "fb" || n.back() == '6') add("alg", 0), add("l5", .6f), add("l6", .5f); }
    return x;
}
std::unique_ptr<Instrument> make(const std::string& id, const Set& set, double sr = kSr) {
    auto m = makeInstrument(id); REQUIRE(m); m->prepare(sr); m->setData(m->def.data, builtinSamples());
    auto x = m->def.defaults(); for (auto& [n, v] : set) { const int i = m->def.index(n); if (i >= 0) x[(size_t)i] = v; }
    for (size_t k = 0; k < x.size(); k++) m->setParam((int)k, x[k], true);
    m->setTempo(120); m->settle(); return m;
}
float key0(const std::string& id) { return id == "drumpad" || id == "slicer" || id == "drumsynth" ? 60.f : 57.f; }
struct Ev { int at; std::function<void(Instrument&)> f; };
/** score: 0 held chord, 1 overlapping line (slides and legato), 2 fast arpeggio, 3 forty-eight held notes (stealing) */
std::vector<Ev> score(int kind, const std::string& id, int frames) {
    std::vector<Ev> e; const float k = key0(id); int64_t nid = 1;
    auto on = [&](int at, float key, int len) { const int64_t n = nid++; e.push_back({ at, [=](Instrument& m) { m.noteOn({ n, key, .8f }); } }); if (len > 0) e.push_back({ at + len, [=](Instrument& m) { m.noteOff(n); } }); };
    if (kind == 0) { on(0, k, 0); on(0, k + 4, 0); on(0, k + 7, 0); }
    if (kind == 1) for (int i = 0; i * 4410 < frames; i++) on(i * 4410, k + (float)((i * 5) % 8), 5500);
    if (kind == 2) for (int i = 0; i * 1900 < frames; i++) on(i * 1900, k + (float)((i * 5) % 12), 1500);
    if (kind == 3) for (int i = 0; i * 700 < frames; i++) on(i * 700, k + (float)((i * 7) % 16), 0);
    std::stable_sort(e.begin(), e.end(), [](const Ev& a, const Ev& b) { return a.at < b.at; }); return e;
}
/** renders with events; par(frame) is called on a grid of `step` frames */
St play(Instrument& m, const std::vector<Ev>& ev, int frames, const std::function<void(int)>& par = {}, int block = 128, int step = 64) {
    St s; s.l.assign((size_t)frames, 0.f); s.r.assign((size_t)frames, 0.f); size_t e = 0;
    for (int at = 0; at < frames;) {
        while (e < ev.size() && ev[e].at <= at) ev[e++].f(m);
        if (par && at % step == 0) par(at);
        int n = std::min({ block, frames - at, step - at % step }); if (e < ev.size()) n = std::min(n, std::max(1, ev[e].at - at));
        m.render(&s.l[(size_t)at], &s.r[(size_t)at], n); at += n;
    }
    return s;
}
double rough(const St& s, int a, int b, int* where = nullptr) { double m = 0; for (int i = std::max(a, 2); i < b; i++) for (auto* c : { &s.l, &s.r }) { const double d = std::abs((*c)[(size_t)i] - 2 * (*c)[(size_t)i - 1] + (*c)[(size_t)i - 2]); if (d > m) { m = d; if (where) *where = i; } } return m; }
double peak(const St& s, int a, int b) { double m = 0; for (int i = a; i < b; i++) m = std::max({ m, (double)std::abs(s.l[(size_t)i]), (double)std::abs(s.r[(size_t)i]) }); return m; }
double energy(const St& s, int a, int b) { double e = 0; for (int i = a; i < b; i++) e += (double)s.l[(size_t)i] * s.l[(size_t)i] + (double)s.r[(size_t)i] * s.r[(size_t)i]; return e / (b - a); }
int bad(const St& s) { int n = 0; for (auto* c : { &s.l, &s.r }) for (float v : *c) { const int k = std::fpclassify(v); if (k == FP_NAN || k == FP_INFINITE) return -1; if (k == FP_SUBNORMAL) n++; } return n; }
bool continuous(const ParamDef& p) { return p.options.empty() && p.id != "mono"; }
float lerp(const ParamDef& p, float a, float b, float t) { return p.denorm(p.norm(a) + t * (p.norm(b) - p.norm(a))); }
}

TEST_CASE("ctrl-l: full-range ramps and jumps on chords, lines, arpeggios and stealing" * doctest::skip()) {
    const int lead = 8192, sweep = 16384, n = 40960;
    for (auto& [id, d] : Defs::get().instruments) for (const ParamDef& p : d.params) {
        if (!continuous(p)) continue; const int ix = d.index(p.id); Set x = base(id, p.id);
        for (int kind = 0; kind < 4; kind++) {
            Set y = x; if (kind == 1) y.push_back({ "mono", 2 }), y.push_back({ "glide", .08f });
            const auto ev = score(kind, id, n);
            // how rough the instrument is by itself at settings along the way
            double ref = 2e-3, top = 1e-3; for (float t : { 0.f, .25f, .5f, .75f, 1.f }) { auto m = make(id, y); m->setParam(ix, lerp(p, p.min, p.max, t), true); const St s = play(*m, ev, n); ref = std::max(ref, rough(s, 64, n)); top = std::max(top, peak(s, 0, n)); }
            for (int mode = 0; mode < 3; mode++) {   // up, down, hard jumps every 3000 frames
                const float a = mode == 1 ? p.max : p.min, b = mode == 1 ? p.min : p.max;
                auto m = make(id, y); m->setParam(ix, a, true);
                const St s = play(*m, ev, n, [&](int at) { if (mode < 2) { if (at >= lead && at <= lead + sweep) m->setParam(ix, lerp(p, a, b, (float)(at - lead) / sweep), false); } else if (at >= lead && at % 3008 < 64) m->setParam(ix, (at / 3008) & 1 ? b : a, false); });
                const int q = bad(s); int where = 0; const double r = rough(s, 64, n, &where), pk = peak(s, 0, n);
                if (q < 0) std::printf("[l] NAN %s.%s score %d mode %d\n", id.c_str(), p.id.c_str(), kind, mode);
                if (q > 0) std::printf("[l] denormal %s.%s score %d mode %d: %d\n", id.c_str(), p.id.c_str(), kind, mode, q);
                if (r > 2.5 * ref) std::printf("[l] rough %s.%s score %d mode %d ratio %.1f at %d step %.3f\n", id.c_str(), p.id.c_str(), kind, mode, r / ref, where, r);
                if (pk > 2 * top) std::printf("[l] level %s.%s score %d mode %d peak %.2f vs %.2f\n", id.c_str(), p.id.c_str(), kind, mode, pk, top);
                CHECK(q >= 0);
            }
        }
    }
}

TEST_CASE("ctrl-l: end state against a fresh note, downwards and full range" * doctest::skip()) {
    const int n = 66150;
    for (auto& [id, d] : Defs::get().instruments) for (const ParamDef& p : d.params) {
        if (!continuous(p) || p.id == "d" || p.id == "level") continue; const int ix = d.index(p.id); const Set x = base(id, p.id); const auto ev = score(0, id, n);
        const float pairs[][2] = { { .75f, .25f }, { 0, .8f }, { 1, .2f } };
        for (auto& pr : pairs) {
            const float a = p.denorm(pr[0]), b = p.denorm(pr[1]);
            auto m = make(id, x), e = make(id, x); m->setParam(ix, a, true); e->setParam(ix, b, true);
            const St want = play(*e, ev, n), got = play(*m, ev, n, [&](int at) { if (at >= 4096 && at <= 12288) m->setParam(ix, lerp(p, a, b, (float)(at - 4096) / 8192), false); });
            const double w = energy(want, n - 11025, n), g = energy(got, n - 11025, n); if (w < 1e-7 && g < 1e-7) continue;
            const double db = 10 * std::log10((g + 1e-10) / (w + 1e-10));
            if (std::abs(db) > 3) std::printf("[l] end %s.%s %.2f>%.2f %+.1f dB\n", id.c_str(), p.id.c_str(), pr[0], pr[1], db);
        }
    }
}

TEST_CASE("ctrl-l: everything at once, block splits, note off and new notes during crossfades, CPU" * doctest::skip()) {
    for (auto& [id, d] : Defs::get().instruments) {
        const int n = 88200;
        auto run = [&, id = id](int block, bool automate, int kind, double* ms, bool switches) {
            auto m = make(id, base(id, "")); const auto ev = score(kind, id, n); uint32_t seed = 1;
            auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return (float)(seed >> 8) / 16777216.f; };
            const double t0 = cpuMs();
            const St s = play(*m, ev, n, [&](int at) {
                if (!automate) return;
                for (size_t i = 0; i < d.params.size(); i++) { const ParamDef& p = d.params[i]; if (p.id == "level" || p.id == "mono") continue;
                    if (continuous(p)) m->setParam((int)i, p.denorm(.5f + .4f * std::sin((float)at * 1e-4f * (1 + (float)(i % 7)))), false);
                    else if (switches && at % 640 == 0) m->setParam((int)i, std::floor(p.min + rnd() * (p.max - p.min + .999f)), false); }
                if (switches && at % 5120 == 2560) m->kill(-1);
            }, block, 64);
            if (ms) *ms = cpuMs() - t0; return s;
        };
        for (int kind : { 0, 3 }) {
            double still = 0, all = 0; run(128, false, kind, &still, false); const St a = run(128, true, kind, &all, false);
            std::printf("[cpu] %s score %d: static %.1f ms, all automated %.1f ms per 2 s\n", id.c_str(), kind, still, all);
            CHECK(bad(a) >= 0);
        }
        for (bool sw : { false, true }) {
            const St a = run(128, true, 2, nullptr, sw), line = run(128, true, 1, nullptr, sw); CHECK(bad(a) >= 0); CHECK(bad(line) >= 0);
            if (bad(a) > 0 || bad(line) > 0) std::printf("[l] denormal all-at-once %s: %d %d\n", id.c_str(), bad(a), bad(line));
            if (peak(a, 0, n) > 4 || peak(line, 0, n) > 4) std::printf("[l] level all-at-once %s switches %d peak %.1f %.1f\n", id.c_str(), sw, peak(a, 0, n), peak(line, 0, n));
            for (int block : { 1, 37 }) { const St b = run(block, true, 2, nullptr, sw); double diff = 0; for (int i = 0; i < n; i++) diff = std::max(diff, (double)std::abs(a.l[(size_t)i] - b.l[(size_t)i])); if (diff > 1e-3 * std::max(.01, peak(a, 0, n))) std::printf("[l] block %d %s switches %d: diff %.3g of peak %.3g\n", block, id.c_str(), sw, diff, peak(a, 0, n)); }
        }
    }
}

TEST_CASE("ctrl-l: sampler start moved while a one-shot sounds") {
    // the start marker is documented as "where playback began": it must not change where the running note ends
    const Set x = { { "loop", 0 }, { "one", 1 }, { "start", 0 }, { "end", 1 }, { "a", .002f }, { "s", 1 }, { "chorus", 0 }, { "drive", 0 }, { "fType", 5 } };
    for (const char* sample : { "", "x" }) {
        (void)sample; auto length = [&](float to) { auto m = make("sampler", x); const int i = m->def.index("start"); std::vector<Ev> ev { { 0, [](Instrument& q) { q.noteOn({ 1, 60, .8f }); } } }; const St s = play(*m, ev, 441000, [&](int at) { if (at == 64) m->setParam(i, to, false); }); int last = 0; for (int k = 0; k < 441000; k++) if (std::abs(s.l[(size_t)k]) > 1e-6f) last = k; return last; };
        std::printf("[l] sampler one-shot length: start unmoved %d frames, start moved to .5 after 64 frames %d, to .9 %d\n", length(0), length(.5f), length(.9f)); break;
    }
}

#include "tk/engine.h"
#include "tk/ops.h"
#include <thread>
TEST_CASE("ctrl-l: setProject while an instrument parameter is automated") {
    for (auto& [id, d] : Defs::get().instruments) {
        const char* par = d.index("fCut") >= 0 ? "fCut" : d.index("tone") >= 0 ? "tone" : d.index("tune") >= 0 ? "tune" : nullptr; if (!par) continue;
        auto p = std::make_shared<Project>(*Project::empty()); const int c = ops::addChannel(*p, id);
        for (int i = 0; i < 3; i++) { PNote q {}; q.t = 0; q.d = 1500; q.key = key0(id) + (float)(i * 4); q.vel = .8f; q.uid = newUid(); p->patterns[0].notes[(size_t)c].push_back(q); }
        PClip k {}; k.type = PClip::Pattern; k.ref = 0; k.t = 0; k.d = 1536; k.gain = k.rate = 1; k.uid = newUid(); p->clips.push_back(k);
        const int a = ops::addAuto(*p, "ch/" + p->channels[(size_t)c].id + "/p/" + par, 1536); REQUIRE(a >= 0);
        p->autos[(size_t)a].pts = { { 0, .1f, 0, false, false }, { 768, .9f, 0, false, false }, { 1536, .2f, 0, false, false } };
        PClip m = k; m.type = PClip::Auto; m.ref = a; m.track = 1; m.uid = newUid(); p->clips.push_back(m);
        auto run = [&](bool edit) {
            Engine e(kSr, 0); e.setProject(p); e.setMode(Sequencer::Song, 0); e.play();
            St s; const int n = 4 * 44100; s.l.assign((size_t)n, 0.f); s.r.assign((size_t)n, 0.f); int count = 0;
            for (int at = 0; at < n; at += 512) { if (edit && (at / 512) % 16 == 15) { auto q = std::make_shared<Project>(*p); q->title = std::to_string(count++); e.setProject(q); } e.process(&s.l[(size_t)at], &s.r[(size_t)at], std::min(512, n - at)); }
            return s;
        };
        const St x = run(false), y = run(true); double diff = 0; for (size_t i = 0; i < x.l.size(); i++) diff = std::max(diff, (double)std::abs(x.l[i] - y.l[i]));
        CHECK(bad(y) >= 0); std::printf("[l] setProject %s %s: max diff to undisturbed %.2g (peak %.2g)\n", id.c_str(), par, diff, peak(x, 0, (int)x.l.size()));
    }
}

TEST_CASE("ctrl-l: probe block split and subnormals per parameter" * doctest::skip()) {
    for (auto& [id, d] : Defs::get().instruments) {
        const int n = 88200;
        auto run = [&, id = id](int only, int block, bool sw, bool automate) {
            auto m = make(id, base(id, "")); uint32_t seed = 1; auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return (float)(seed >> 8) / 16777216.f; };
            return play(*m, score(2, id, n), n, [&](int at) {
                if (!automate) return;
                for (size_t i = 0; i < d.params.size(); i++) { const ParamDef& p = d.params[i]; if (p.id == "level" || p.id == "mono") continue;
                    const float v = continuous(p) ? p.denorm(.5f + .4f * std::sin((float)at * 1e-4f * (1 + (float)(i % 7)))) : sw && at % 640 == 0 ? std::floor(p.min + rnd() * (p.max - p.min + .999f)) : -1e30f;
                    if (v > -1e29f && (only < 0 || only == (int)i)) m->setParam((int)i, v, false); }
                if (sw && at % 5120 == 2560) m->kill(-1);
            }, block, 64);
        };
        auto diff = [&](int only, bool sw) { const St a = run(only, 128, sw, true); double m = 0; for (int block : { 1, 37 }) { const St b = run(only, block, sw, true); for (int i = 0; i < n; i++) m = std::max(m, (double)std::abs(a.l[(size_t)i] - b.l[(size_t)i])); } return m / std::max(.01, peak(a, 0, n)); };
        for (bool sw : { false, true }) {
            const double all = diff(-1, sw); if (all <= 1e-3) continue;
            std::printf("[p] block %s switches %d all %.2g; alone:", id.c_str(), sw, all);
            for (size_t i = 0; i < d.params.size(); i++) { if (!continuous(d.params[i]) && !sw) continue; const double x = diff((int)i, sw); if (x > 1e-3) std::printf(" %s=%.2g", d.params[i].id.c_str(), x); }
            std::printf("\n");
        }
        const St still = run(-1, 128, false, false), live = run(-1, 128, false, true);
        for (int kind : { 0, 3 }) { auto m = make(id, base(id, "")); const St s = play(*m, score(kind, id, n), n); if (bad(s) > 0) std::printf("[p] subnormal static %s score %d: %d\n", id.c_str(), kind, bad(s)); }
        if (bad(still) > 0 || bad(live) > 0) std::printf("[p] subnormal arpeggio %s: static %d automated %d\n", id.c_str(), bad(still), bad(live));
    }
}

TEST_CASE("ctrl-l: worst case CPU, everything automated, 5 runs best" * doctest::skip()) {
    for (auto& [id, d] : Defs::get().instruments) for (int kind : { 0, 3 }) {
        double best[2] = { 1e30, 1e30 };
        for (int automate = 0; automate < 2; automate++) for (int rep = 0; rep < 5; rep++) {
            auto m = make(id, base(id, "")); const auto ev = score(kind, id, 88200); const double t0 = cpuMs();
            play(*m, ev, 88200, [&](int at) { if (automate) for (size_t i = 0; i < d.params.size(); i++) { const ParamDef& p = d.params[i]; if (continuous(p) && p.id != "level") m->setParam((int)i, p.denorm(.5f + .4f * std::sin((float)at * 1e-4f * (1 + (float)(i % 7)))), false); } });
            best[automate] = std::min(best[automate], cpuMs() - t0);
        }
        std::printf("[c] %s score %d: %.1f -> %.1f ms per 2 s\n", id.c_str(), kind, best[0], best[1]);
    }
}

TEST_CASE("ctrl-l: probe release raised after note off, note off and stealing inside a switch crossfade, subnormals when all is automated" * doctest::skip()) {
    for (const char* id : { "keys", "fm", "drumsynth", "supersaw", "triosc" }) {
        const char* rn = std::string(id) == "fm" ? "rl1" : "r";
        auto len = [&](float before, float after) { auto m = make(id, { { rn, before }, { "a", .002f }, { "s", 1 }, { "chorus", 0 } }); const int ri = m->def.index(rn); if (ri < 0) return std::pair<int, double>{ -1, 0 };
            std::vector<Ev> ev { { 0, [&](Instrument& q) { q.noteOn({ 1, 57, .8f }); } }, { 4416, [](Instrument& q) { q.noteOff(1); } } }; const St s = play(*m, ev, 441000, [&](int at) { if (at == 4480 && after >= 0) m->setParam(ri, after, false); });
            int last = 0; for (int k = 0; k < 441000; k++) if (std::abs(s.l[(size_t)k]) > 1e-4f) last = k; return std::pair<int, double>{ last, 0 }; };
        std::printf("[p] %s release %s: fresh .05 ends %d, fresh 3 s ends %d, .05 raised to 3 s after note off ends %d\n", id, rn, len(.05f, -1).first, len(3, -1).first, len(.05f, 3).first);
    }
    for (auto& [id, d] : Defs::get().instruments) {
        for (size_t i = 0; i < d.params.size(); i++) { const ParamDef& p = d.params[i]; if (p.options.empty() && p.id != "mono") continue; if (p.id == "mono") continue;
            for (int off : { 100, 500 }) {
                auto run = [&, id = id](int what) { auto m = make(id, base(id, p.id)); std::vector<Ev> ev { { 0, [&, id = id](Instrument& q) { q.noteOn({ 1, key0(id), .8f }); } } };
                    if (what > 0) ev.push_back({ 8192 + off, [&, id = id](Instrument& q) { if (what == 1) q.noteOff(1); else for (int k = 0; k < 48; k++) q.noteOn({ 2 + k, key0(id) + (float)(k % 5), .8f }); } });
                    return play(*m, ev, 16384, [&](int at) { if (at == 8192) m->setParam((int)i, p.max, false); if (at == 8192 + 640) m->setParam((int)i, p.min, false); }); };
                for (int what : { 1, 2 }) { const St s = run(what); auto ref = make(id, base(id, p.id)); const St plain = play(*ref, { { 0, [&, id = id](Instrument& q) { q.noteOn({ 1, key0(id), .8f }); } } }, 16384);
                    const double r = rough(s, 8100, 9600), r0 = std::max(2e-3, rough(plain, 4096, 16384));
                    if (bad(s) < 0) std::printf("[p] NAN switch %s.%s\n", id.c_str(), p.id.c_str()); else if (r > 4 * r0 && what == 1) std::printf("[p] switch %s.%s note off %d in: rough %.1f\n", id.c_str(), p.id.c_str(), off, r / r0); }
            }
        }
        for (int kind : { 0, 3 }) { auto m = make(id, base(id, "")); const St s = play(*m, score(kind, id, 88200), 88200, [&](int at) { for (size_t i = 0; i < d.params.size(); i++) { const ParamDef& p = d.params[i]; if (continuous(p) && p.id != "level") m->setParam((int)i, p.denorm(.5f + .4f * std::sin((float)at * 1e-4f * (1 + (float)(i % 7)))), false); } });
            if (bad(s) != 0) std::printf("[p] subnormal all automated %s score %d: %d\n", id.c_str(), kind, bad(s)); }
    }
}
