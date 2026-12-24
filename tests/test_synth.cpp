#include "doctest.h"
#include "tk/api.h"
#include <cmath>
using namespace tk;
TEST_CASE("synth base: glide, filter envelope, LFO and chorus do not depend on block splits") {
    auto run = [](int split) { auto m = makeInstrument("supersaw"); m->prepare(44100); auto set = [&](const char* id, float v) { m->setParam(m->def.index(id), v, true); }; set("glide", .2f); set("mono", 2); set("fEnv", .5f); set("fA", .05f); set("fCut", 700); set("lfoPitch", 30); set("lfoCut", 500); set("lfoAmp", .5f); set("chorus", .8f); set("drive", .4f);
        std::vector<float> l(44100), r(44100); auto go = [&](int a, int b) { for (int i = a; i < b;) { const int n = std::min(split, b - i); m->render(&l[(size_t)i], &r[(size_t)i], n); i += n; } }; m->noteOn({ 1, 48, .8f, 0, 0 }); go(0, 10007); m->noteOn({ 2, 60, .8f, 0, 0 }); go(10007, 20001); m->noteOff(2); m->slide(55, .1); go(20001, 44100); return l; };
    const auto a = run(128); float mx = 0; for (float x : a) mx = std::max(mx, std::abs(x)); CHECK(mx > .05f); for (int s : { 1, 7, 32, 100 }) { const auto b = run(s); float d = 0; for (size_t i = 0; i < a.size(); i++) d = std::max(d, std::abs(a[i] - b[i])); CAPTURE(s); CAPTURE(d); CHECK(d < 1e-4f); }
}

TEST_CASE("synth base: envelope and filter settings follow a fade on a sounding note") {
    for (const char* id : { "s", "fEnv", "fS", "fKey", "chorus", "fCut", "level" }) {
        auto run = [&](bool move) { auto m = makeInstrument("supersaw"); m->prepare(44100); auto set = [&](const char* q, float v, bool now) { m->setParam(m->def.index(q), v, now); }; set("s", .8f, true); set("fType", 1, true); set("fCut", 900, true); set("fEnv", .4f, true); set("fS", .7f, true); set("fD", .05f, true); set("chorus", 0, true); m->noteOn({ 1, 72, .8f, 0, 0 }); std::vector<float> l(44100), r(44100);
            for (int k = 0; k + 128 <= 44100; k += 128) { if (move && k > 11000 && k < 33000) { const float x = (float)(k - 11000) / 22000; const auto& d = m->def.params[(size_t)m->def.index(id)]; const float a = std::string(id) == "s" ? .8f : std::string(id) == "fEnv" ? .4f : std::string(id) == "fS" ? .7f : std::string(id) == "fCut" ? 900.f : d.def, b = std::string(id) == "chorus" ? 1.f : std::string(id) == "fKey" ? 0.f : std::string(id) == "level" ? -30.f : d.min; set(id, (std::string(id) == "chorus" ? 0.f : a) * (1 - x) + b * x, false); } m->render(&l[(size_t)k], &r[(size_t)k], 128); } return l; };
        const auto a = run(false), b = run(true); double d = 0, e = 0, sa = 0, sb = 0; for (size_t i = 33000; i < 44000; i++) { d += std::abs(a[i] - b[i]); e += std::abs(a[i]); } for (size_t i = 11000; i < 44000; i++) { sa = std::max(sa, (double)std::abs(a[i] - 2 * a[i - 1] + a[i - 2])); sb = std::max(sb, (double)std::abs(b[i] - 2 * b[i - 1] + b[i - 2])); }
        INFO(id); CHECK(d > .02 * e); CHECK(sb < 1.6 * sa + .002);
    }
}

TEST_CASE("synth base: sustain fades follow at once, even with a long decay, and come back from silence") {
    auto m = makeInstrument("supersaw"); m->prepare(44100); auto set = [&](const char* q, float v, bool now) { m->setParam(m->def.index(q), v, now); }; set("d", 10, true); set("s", 1, true); set("a", .005f, true); set("chorus", 0, true); set("fType", 5, true); m->noteOn({ 1, 60, .8f, 0, 0 });
    auto run = [&](double sec, float to, float from) { double e = 0; int c = 0; const int n = (int)(sec * 44100); for (int k = 0; k < n; k += 64) { float l[64] = {}, r[64] = {}; if (to >= 0) set("s", from + (to - from) * std::min(1.f, 2.f * (float)k / (float)n), false); m->render(l, r, 64); if (k > n * 3 / 4) for (float x : l) { e += x * x; c++; } } return std::sqrt(e / c); };
    const double full = run(.6, -1, 0), low = run(.8, .1f, 1), off = run(.8, 0, .1f), back = run(.8, 1, 0); CHECK(low == doctest::Approx(full * .1).epsilon(.35)); CHECK(off < full * .002); CHECK(back > full * .6); m->noteOff(1); run(3, -1, 0); CHECK_FALSE(m->active());
}
