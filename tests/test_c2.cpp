// Tests of the dynamics and utility effects (comp sidechain gate pump limiter transient multiband stereo gain).
#include <cmath>
#include <functional>
#include <string>
#include <vector>
#include "doctest.h"
#include "tk/api.h"
#include "tk/dsp.h"

namespace {
using namespace tk;
using Vec = std::vector<float>;
using Signal = std::function<float(int)>;
const char* const kIds[] = { "comp", "sidechain", "gate", "pump", "limiter", "transient", "multiband", "stereo", "gain" };

std::unique_ptr<Effect> fx(const char* id, double sr, std::initializer_list<std::pair<const char*, float>> params = {}) {
    auto e = makeEffect(id); REQUIRE(e);
    e->prepare(sr);
    for (auto& [name, value] : params) { const int i = e->def.index(name); REQUIRE(i >= 0); e->setParam(i, value, true); }
    return e;
}
void set(Effect& e, const char* name, float value) { e.setParam(e.def.index(name), value, false); }
Vec make(int n, const Signal& f) { Vec x((size_t)n); for (int i = 0; i < n; i++) x[(size_t)i] = f(i); return x; }
struct Buf { Vec l, r, sl, sr; };
/** block = 0: irregular sizes 1..128 */
void run(Effect& e, Buf& b, int block = 128, int from = 0, int to = -1) {
    if (to < 0) to = (int)b.l.size();
    Rng rng(7);
    for (int i = from; i < to;) {
        const int n = std::min(to - i, block ? block : 1 + (int)(rng.next() * 128));
        e.process(&b.l[(size_t)i], &b.r[(size_t)i], n, b.sl.empty() ? nullptr : &b.sl[(size_t)i], b.sr.empty() ? nullptr : &b.sr[(size_t)i]);
        i += n;
    }
}
Buf stereoBuf(int n, const Signal& f) { Buf b; b.l = make(n, f); b.r = b.l; return b; }
float peakOf(const Vec& x, int a, int b) { float p = 0; for (int i = a; i < b; i++) p = std::max(p, std::abs(x[(size_t)i])); return p; }
Signal sine(double f, double sr, float amp) { return [=](int i) { return amp * (float)std::sin(2 * 3.141592653589793 * f * i / sr); }; }
/** square wave with a period of 10 frames: the 4-frame detector always sees its peak */
Signal square(float amp) { return [=](int i) { return i % 10 < 5 ? amp : -amp; }; }
}

TEST_CASE("limiter holds the ceiling exactly and reports its lookahead") {
    for (double rate : { 44100.0, 48000.0, 96000.0 }) for (float ceil : { 0.f, -0.3f, -6.f, -18.f }) {
        auto e = fx("limiter", rate, { { "gain", 24 }, { "ceil", ceil }, { "rel", .005f } });
        CHECK(e->latency() == (int)std::lround(.005 * rate));
        Rng rng(3);
        Buf b; b.l = make((int)rate, [&](int i) { return rng.bi() * ((i / 1000) % 3 == 0 ? 4.f : .02f); }); b.r = make((int)rate, [&](int) { return rng.bi(); });
        run(*e, b, 0);
        const float c = dbGain(ceil);
        CHECK(peakOf(b.l, 0, (int)rate) <= c); CHECK(peakOf(b.r, 0, (int)rate) <= c); CHECK(peakOf(b.r, (int)rate / 2, (int)rate) > c * .9f);
    }
    for (double rate : { 48000.0, 96000.0 }) {
        auto e = fx("limiter", rate, { { "ceil", 0 } });
        Buf b = stereoBuf(2000, [](int i) { return i == 100 ? .5f : 0.f; });
        run(*e, b);
        CHECK(b.l[(size_t)(100 + e->latency())] == .5f); CHECK(peakOf(b.l, 0, 100 + e->latency()) == 0);
    }
}

TEST_CASE("compressor follows the static curve of the web version") {
    for (double rate : { 48000.0, 96000.0 }) for (float db : { -40.f, -23.f, -18.f, -14.f, -6.f, 0.f }) {
        auto e = fx("comp", rate, { { "thr", -20 }, { "ratio", 4 }, { "knee", 6 }, { "atk", .001f }, { "rel", .3f }, { "makeup", 0 }, { "hp", 10 } });
        const int n = (int)rate;
        Buf b = stereoBuf(n, square(dbGain(db)));
        run(*e, b);
        const float o = db + 20, s = .75f, want = o <= -3 ? 0 : o >= 3 ? s * o : s * (o + 3) * (o + 3) / 12;
        CHECK(toDb(peakOf(b.l, n / 2, n)) - db == doctest::Approx(-want).epsilon(.01).scale(10));
    }
}

TEST_CASE("sidechain ducks by the set depth and recovers") {
    for (double rate : { 48000.0, 96000.0 }) {
        auto e = fx("sidechain", rate, { { "amt", 18 }, { "thr", -30 }, { "rel", .1f } });
        const int n = (int)(2 * rate), a = n / 4, z = n / 2;
        Buf b = stereoBuf(n, sine(440, rate, .25f));
        b.sl = make(n, [&](int i) { return i >= a && i < z ? square(.8f)(i) : 0.f; }); b.sr = b.sl;
        run(*e, b, 0);
        CHECK(peakOf(b.l, a / 2, a) == doctest::Approx(.25f).epsilon(.001));
        CHECK(toDb(peakOf(b.l, z - a / 2, z) / .25f) == doctest::Approx(-18).epsilon(.01));
        CHECK(peakOf(b.l, n - a / 2, n) == doctest::Approx(.25f).epsilon(.001));
        auto alone = fx("sidechain", rate);                        // no source routed: unchanged
        Buf c = stereoBuf(4000, sine(440, rate, .25f));
        run(*alone, c);
        CHECK(peakOf(c.l, 0, 4000) == doctest::Approx(.25f).epsilon(.001));
    }
}

TEST_CASE("gate closes by the set depth, stays open above the threshold") {
    for (double rate : { 48000.0, 96000.0 }) {
        auto e = fx("gate", rate, { { "thr", -30 }, { "amt", 40 }, { "hold", .01f }, { "rel", .02f } });
        const int n = (int)rate;
        Buf b = stereoBuf(n, [&](int i) { return square(i < n / 2 ? .5f : .005f)(i); });
        run(*e, b);
        CHECK(peakOf(b.l, n / 4, n / 2) == doctest::Approx(.5f).epsilon(.02));
        CHECK(toDb(peakOf(b.l, 3 * n / 4, n) / .005f) == doctest::Approx(-40).epsilon(.02));
    }
}

TEST_CASE("pump follows tempo and transport position") {
    const double rate = 48000;                                       // default curve: silent up to 6 %, full from 62 % of a quarter
    auto e = fx("pump", rate, { { "smooth", .001f } });
    e->setTempo(120); e->transport(true, 0);
    Buf b = stereoBuf(96000, [](int) { return .5f; });
    run(*e, b, 0);
    for (int beat = 1; beat < 4; beat++) { CHECK(std::abs(b.l[(size_t)(beat * 24000 + 1200)]) < .005f); CHECK(b.l[(size_t)(beat * 24000 + 20000)] == doctest::Approx(.5f).epsilon(.01)); }
    e->setTempo(60); e->transport(true, 0);                          // a quarter now lasts 48000 frames
    b = stereoBuf(48000, [](int) { return .5f; });
    run(*e, b);
    CHECK(b.l[20000] < .45f); CHECK(b.l[40000] == doctest::Approx(.5f).epsilon(.01));
    e->transport(true, 96 * 7 + 72);                                 // seek to 75 % of a beat: open
    b = stereoBuf(1000, [](int) { return .5f; });
    run(*e, b);
    CHECK(b.l[999] == doctest::Approx(.5f).epsilon(.01));
    e->transport(true, 96);                                          // seek to a beat start: closed
    b = stereoBuf(1000, [](int) { return .5f; });
    run(*e, b);
    CHECK(std::abs(b.l[999]) < .005f);
}

TEST_CASE("stereo and gain conversions") {
    const double rate = 48000;
    const auto make2 = [&] { Buf b; b.l = make(24000, sine(300, rate, .5f)); b.r = make(24000, sine(1100, rate, .3f)); return b; };
    const Buf in = make2();
    Buf b = make2(); auto mono = fx("gain", rate, { { "mode", 1 } }); run(*mono, b);
    for (int i = 0; i < 24000; i += 97) { CHECK(b.l[(size_t)i] == b.r[(size_t)i]); CHECK(b.l[(size_t)i] == doctest::Approx(.5f * (in.l[(size_t)i] + in.r[(size_t)i]))); }
    b = make2(); auto swapped = fx("gain", rate, { { "mode", 4 } }); run(*swapped, b);
    CHECK(b.l == in.r); CHECK(b.r == in.l);
    b = make2(); auto plain = fx("gain", rate); run(*plain, b);
    CHECK(b.l == in.l); CHECK(b.r == in.r);
    b = make2(); auto narrow = fx("stereo", rate, { { "width", 0 } }); run(*narrow, b);
    for (int i = 0; i < 24000; i += 97) CHECK(b.l[(size_t)i] == doctest::Approx(b.r[(size_t)i]));
    b = stereoBuf(24000, sine(700, rate, .5f)); auto wide = fx("stereo", rate, { { "width", 2 } }); run(*wide, b);
    for (int i = 0; i < 24000; i += 97) CHECK(b.l[(size_t)i] == doctest::Approx(b.r[(size_t)i]));
    CHECK(peakOf(b.l, 12000, 24000) == doctest::Approx(.5f).epsilon(.01));
}

TEST_CASE("results do not depend on the block split, with parameter changes, at 48 and 96 kHz") {
    for (double rate : { 48000.0, 96000.0 }) for (const char* id : kIds) {
        CAPTURE(id); CAPTURE(rate);
        const auto render = [&](int block) {
            auto e = fx(id, rate);
            e->setTempo(133); e->transport(true, 30);
            Rng rng(5);
            Buf b; b.l = make(20000, [&](int i) { return rng.bi() * (i % 4000 < 1000 ? .8f : .05f); }); b.r = make(20000, [&](int) { return rng.bi() * .2f; });
            b.sl = make(20000, [](int i) { return i % 3000 < 700 ? square(.7f)(i) : 0.f; }); b.sr = b.sl;
            run(*e, b, block, 0, 7001);
            for (size_t k = 0; k < e->def.params.size(); k++) e->setParam((int)k, e->def.params[k].denorm(.7f), false);
            run(*e, b, block, 7001);
            return b;
        };
        const Buf a = render(128);
        for (int block : { 0, 1, 37 }) { const Buf b = render(block); CHECK(a.l == b.l); CHECK(a.r == b.r); }
    }
}

TEST_CASE("parameter changes do not click") {
    const double rate = 48000;
    for (const char* id : kIds) {
        auto probe = fx(id, rate);
        for (const auto& q : probe->def.params) {
            CAPTURE(id); CAPTURE(q.id);
            auto e = fx(id, rate);
            Buf b = stereoBuf(48000, sine(100, rate, .2f));
            b.sl = make(48000, sine(70, rate, .5f)); b.sr = b.sl;
            run(*e, b, 128, 0, 24000);
            set(*e, q.id.c_str(), q.denorm(q.norm(q.def) < .5f ? .75f : .25f));
            run(*e, b, 128, 24000);
            float step = 0;
            for (int i = 20000; i < 30000; i++) step = std::max(step, std::abs(b.l[(size_t)i] - b.l[(size_t)i - 1]));
            CHECK(step < .03f);                                      // the sine itself moves .003 per frame
        }
    }
}

TEST_CASE("extreme and non-finite input stays finite") {
    for (double rate : { 44100.0, 96000.0 }) for (const char* id : kIds) for (float n : { 0.f, 1.f }) {
        CAPTURE(id);
        auto e = fx(id, rate);
        for (size_t k = 0; k < e->def.params.size(); k++) e->setParam((int)k, e->def.params[k].denorm(n), true);
        Rng rng(9);
        Buf b = stereoBuf(8000, [&](int) { return rng.bi() * 100; });
        run(*e, b, 0);
        for (float x : b.l) REQUIRE(std::isfinite(x));
        b = stereoBuf(96000, [](int) { return 0.f; });
        run(*e, b);
        CHECK(peakOf(b.l, 90000, 96000) < 1e-3f);
    }
    for (const char* id : { "comp", "gate", "transient", "limiter" }) {
        CAPTURE(id);
        auto e = fx(id, 48000);
        Buf b = stereoBuf(48000, [](int i) { return i == 10 ? NAN : sine(100, 48000, .2f)(i); });
        run(*e, b);
        CHECK(std::isfinite(b.l[40000]));
    }
}

TEST_CASE("one NaN or Inf frame does not stick in any effect") {
    for (const char* id : kIds) for (float bad : { NAN, INFINITY }) {
        CAPTURE(id);
        auto e = fx(id, 48000);
        Buf b = stereoBuf(48000, [bad](int i) { return i == 10 ? bad : sine(100, 48000, .2f)(i); });
        run(*e, b, 0);
        for (float x : b.l) REQUIRE(std::isfinite(x));
        for (float x : b.r) REQUIRE(std::isfinite(x));
    }
}
