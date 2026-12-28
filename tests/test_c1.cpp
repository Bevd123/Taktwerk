// Worker C1: convolver, FX LFO, reverb, conv, delay, chorus, flanger, phaser.
#include "doctest.h"
#include "tk/api.h"
#include "tk/convolver.h"
#include <chrono>
#include <cstdlib>
#include <initializer_list>
#include <thread>
using namespace tk;

// Counts heap calls of the calling thread while armed. At malloc level, because the test binary replaces operator new elsewhere.
#if defined(__GLIBC__) && !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
// The counter itself lives in test_ctrl_c.cpp (one malloc replacement per binary).
namespace tk_test { extern thread_local bool counting; extern thread_local int mallocs; }
using tk_test::counting; using tk_test::mallocs;
#define TK_COUNTS_MALLOC 1
#endif

namespace {
const char* const kIds[] = { "reverb", "conv", "delay", "chorus", "flanger", "phaser" };
using Set = std::initializer_list<std::pair<const char*, float>>;
struct Stereo { std::vector<float> l, r; };

std::unique_ptr<Effect> make(const char* id, double sr, Set set = {}) {
    auto fx = makeEffect(id); REQUIRE(fx); fx->prepare(sr); fx->setData(fx->def.data, builtinSamples());
    for (auto& [name, x] : set) { const int i = fx->def.index(name); REQUIRE(i >= 0); fx->setParam(i, x, true); }
    fx->setTempo(120); fx->transport(true, 0); return fx;
}
void change(Effect& fx, const char* name, float x) { fx.setParam(fx.def.index(name), x, false); }
/** process in place from frame `from` to `to`; split != 0 uses random block sizes */
void run(Effect& fx, Stereo& s, size_t from, size_t to, uint32_t split = 0) {
    Rng rng(split);
    for (size_t k = from; k < to;) {
        const size_t n = std::min<size_t>(to - k, split ? 1 + (size_t)(rng.next() * kMaxBlock) : kMaxBlock);
        fx.process(&s.l[k], &s.r[k], (int)n, nullptr, nullptr); k += n;
    }
}
Stereo noise(size_t n, float g = .3f) { Stereo s { std::vector<float>(n), std::vector<float>(n) }; Rng a(5), b(9); for (size_t i = 0; i < n; i++) { s.l[i] = g * a.bi(); s.r[i] = g * b.bi(); } return s; }
Stereo sine(size_t n, double sr) { Stereo s { std::vector<float>(n), {} }; for (size_t i = 0; i < n; i++) s.l[i] = .3f * (float)std::sin(6.283185307 * 220 * (double)i / sr); s.r = s.l; return s; }
float peak(const Stereo& s, size_t a, size_t b) { float p = 0; for (size_t i = a; i < b; i++) p = std::max({ p, std::abs(s.l[i]), std::abs(s.r[i]) }); return p; }
/** largest second difference: a step in the signal shows up here, a 220 Hz sine hardly does */
float roughness(const Stereo& s, size_t a, size_t b) { float m = 0; for (size_t i = std::max<size_t>(a, 2); i < b; i++) for (auto* c : { &s.l, &s.r }) m = std::max(m, std::abs((*c)[i] - 2 * (*c)[i - 1] + (*c)[i - 2])); return m; }
bool finite(const Stereo& s) { for (auto* c : { &s.l, &s.r }) for (float x : *c) if (!std::isfinite(x)) return false; return true; }
}

TEST_CASE("convolver equals direct convolution at every partition boundary and any block split") {
    for (int len : { 1, 63, 64, 65, 500, 2048, 2049, 16384, 16385, 40000 }) {
        Rng a(1), b(2); std::vector<float> hl((size_t)len), hr((size_t)len);
        for (int i = 0; i < len; i++) { const float g = std::exp(-3.f * (float)i / (float)len); hl[(size_t)i] = g * a.bi(); hr[(size_t)i] = g * b.bi(); }
        const size_t n = (size_t)len + 20000; const Stereo in = noise(n); Stereo out = in; Convolver c(hl.data(), hr.data(), len); Rng split(7);
        for (size_t k = 0; k < n;) { const int m = (int)std::min<size_t>(n - k, 1 + (size_t)(split.next() * 128)); c.process(&out.l[k], &out.r[k], &out.l[k], &out.r[k], m); k += (size_t)m; }
        double err = 0, ref = 1e-12;
        for (size_t i = 0; i < n; i += 61) for (int ch = 0; ch < 2; ch++) {
            const auto& x = ch ? in.r : in.l; const auto& h = ch ? hr : hl; double y = 0;
            for (size_t t = 0; t < h.size() && t <= i; t++) y += (double)h[t] * x[i - t];
            err += std::pow(y - (ch ? out.r : out.l)[i], 2); ref += y * y;
        }
        CHECK_MESSAGE(10 * std::log10(err / ref + 1e-30) < -100, "length " << len);
    }
}

TEST_CASE("effects give the same result for any block split") {
    for (const char* id : kIds) {
        auto a = make(id, 48000), b = make(id, 48000); Stereo x = noise(40000), y = x;
        run(*a, x, 0, x.l.size()); run(*b, y, 0, y.l.size(), 11);
        float diff = 0; for (size_t i = 0; i < x.l.size(); i++) diff = std::max({ diff, std::abs(x.l[i] - y.l[i]), std::abs(x.r[i] - y.r[i]) });
        CHECK_MESSAGE(diff < 2e-5f, id << " differs by " << diff);
    }
}

TEST_CASE("FX LFO: note values, transport lock, shapes") {
    CHECK(syncHz(120, 7) == doctest::Approx(2)); CHECK(syncHz(90, 2) == doctest::Approx(.375));
    FxLfo l; l.prepare(48000); l.lock(96 * 4, 2); CHECK(l.phase() == doctest::Approx(1)); l.lock(96 * 70, 7); CHECK(l.phase() == doctest::Approx(6));
    CHECK(lfoValue(0, .25) == doctest::Approx(1)); CHECK(lfoValue(1, .75) == doctest::Approx(-1)); CHECK(lfoValue(2, .75) == doctest::Approx(.5)); CHECK(lfoValue(3, .75) == doctest::Approx(-.5));
    CHECK(lfoValue(5, 3.2) == lfoValue(5, 19.9)); CHECK(lfoValue(5, 3.2) != lfoValue(5, 4.2));
}

TEST_CASE("delay follows the tempo at 44.1, 48 and 96 kHz") {
    for (double sr : { 44100., 48000., 96000. }) for (double bpm : { 120., 90. }) {
        auto fx = make("delay", sr, { { "div", 7 }, { "mode", 0 }, { "mod", 0 }, { "dry", 0 }, { "wet", 1 }, { "lc", 20 }, { "hc", 20000 } }); fx->setTempo(bpm);
        Stereo s { std::vector<float>((size_t)sr), std::vector<float>((size_t)sr) }; s.l[0] = s.r[0] = .5f; run(*fx, s, 0, s.l.size());
        size_t first = 0; while (first < s.l.size() && std::abs(s.l[first]) < .02f) first++;
        CHECK(std::abs((double)first - sr * 60 / bpm) <= 3);
    }
}

TEST_CASE("synced flanger and phaser restart in phase with the transport") {
    for (const char* id : { "flanger", "phaser" }) {
        const Stereo in = noise(24000);
        auto render = [&](double firstTick) { auto fx = make(id, 48000, { { "sync", 1 }, { "div", 7 } }); fx->transport(true, firstTick); Stereo s = in; run(*fx, s, 0, s.l.size()); return s; };
        const Stereo a = render(0), b = render(96 * 8), c = render(48);
        float same = 0, other = 0; for (size_t i = 0; i < a.l.size(); i++) { same = std::max(same, std::abs(a.l[i] - b.l[i])); other = std::max(other, std::abs(a.l[i] - c.l[i])); }
        CHECK(same < 1e-4f); CHECK(other > .01f);
    }
}

TEST_CASE("parameter changes do not click") {
    struct Case { const char* id; Set set; };
    const Case cases[] = {
        { "reverb", { { "pre", .06f }, { "lc", 600 }, { "hc", 3000 }, { "width", 0 }, { "dry", .3f }, { "wet", .7f }, { "mode", 3 }, { "decay", 5 } } },
        { "conv", { { "pre", .03f }, { "lc", 500 }, { "out", -9 }, { "mix", .4f }, { "ir", 3 } } },
        { "delay", { { "div", 12 }, { "mode", 2 }, { "fb", .8f }, { "off", .3f }, { "lc", 900 }, { "hc", 1500 }, { "drive", 12 }, { "wet", .8f } } },
        { "chorus", { { "dly", .03f }, { "depth", 1 }, { "rate", 3 }, { "voices", 1 }, { "width", 0 }, { "fb", .5f }, { "mix", 1 } } },
        { "flanger", { { "dly", .006f }, { "depth", .2f }, { "fb", -.8f }, { "spread", 1 }, { "shape", 4 }, { "mix", .9f }, { "out", -8 } } },
        { "phaser", { { "freq", 2500 }, { "depth", 1 }, { "fb", -.6f }, { "stages", 12 }, { "spread", 1 }, { "shape", 3 }, { "stages", 2 }, { "out", -6 } } } };
    for (const Case& c : cases) {
        const double sr = 48000; auto fx = make(c.id, sr); Stereo s = sine((size_t)(sr * 6), sr); size_t k = (size_t)sr; run(*fx, s, 0, k);
        const float steady = roughness(s, k / 2, k);
        for (auto& [name, x] : c.set) {
            change(*fx, name, x);
            // real time pacing lets the background thread deliver a new impulse response
            for (int i = 0; i < 100; i++) { run(*fx, s, k, k + 128); k += 128; if (i % 10 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(4)); }
        }
        run(*fx, s, k, s.l.size());
        CHECK(finite(s)); CHECK_MESSAGE(roughness(s, (size_t)sr, s.l.size()) < std::max(.01f, 4 * std::max(steady, roughness(s, s.l.size() - 24000, s.l.size()))), std::string(c.id));
    }
}

TEST_CASE("a new impulse response arrives from the background thread") {
    auto fx = make("reverb", 48000, { { "dry", 0 }, { "wet", 1 }, { "decay", .2f } }); Stereo warm = noise(128); run(*fx, warm, 0, 128);
    CHECK(fx->tail() < 1); change(*fx, "decay", 6);
    for (int i = 0; i < 2000 && fx->tail() < 5; i++) { Stereo b = noise(128); run(*fx, b, 0, 128); std::this_thread::sleep_for(std::chrono::milliseconds(2)); }
    CHECK(fx->tail() > 5);
}

TEST_CASE("long tails decay to silence, extreme settings stay finite, 48 and 96 kHz") {
    for (double sr : { 48000., 96000. }) for (const char* id : kIds) {
        const bool rev = std::string(id) == "reverb";
        auto fx = rev ? make(id, sr, { { "decay", 12 }, { "mode", 3 }, { "size", 1 }, { "wet", 1 }, { "width", 1.6f } }) : make(id, sr);
        if (std::string(id) == "delay" || std::string(id) == "flanger" || std::string(id) == "phaser") change(*fx, "fb", .95f);
        if (std::string(id) == "chorus") change(*fx, "fb", .8f);
        Stereo s = noise((size_t)(sr * .2), 1.f); run(*fx, s, 0, s.l.size());
        const size_t n = (size_t)(sr * (fx->tail() + 1)); Stereo q { std::vector<float>(n), std::vector<float>(n) }; run(*fx, q, 0, n);
        CHECK(finite(s)); CHECK(finite(q)); CHECK_MESSAGE(peak(q, n - 4800, n) < 2e-3f, id << " at " << sr);
    }
}

#ifdef TK_COUNTS_MALLOC
TEST_CASE("after settle() reverb and conv do not allocate in process()") {
    for (const char* id : { "reverb", "conv" }) {
        auto fx = makeEffect(id); fx->prepare(48000); fx->setData(fx->def.data, builtinSamples());
        const bool rev = std::string(id) == "reverb"; fx->setParam(fx->def.index(rev ? "decay" : "ir"), rev ? 7.f : 5.f, true);
        const double before = fx->tail(); fx->settle(); CHECK(fx->tail() != before);
        Stereo s = noise(48000); mallocs = 0; counting = true; run(*fx, s, 0, s.l.size()); counting = false;
        CHECK_MESSAGE(mallocs == 0, id); CHECK(peak(s, 24000, 48000) > 0);
    }
}
#endif

TEST_CASE("offline renders with automated impulse responses are bit identical for any block split") {
    for (const char* id : { "reverb", "conv" }) {
        const bool rev = std::string(id) == "reverb";
        auto render = [&](uint32_t split, bool settle) {
            auto fx = makeEffect(id); fx->setOffline(true); fx->prepare(44100); fx->setData(fx->def.data, builtinSamples()); if (settle) fx->settle();
            Stereo s = noise(88200);
            // automation every 3000 frames: much faster than the 0.25 s rebuild limit
            for (size_t k = 0; k < s.l.size(); k += 3000) {
                const float x = (float)(k / 3000); change(*fx, rev ? "decay" : "len", rev ? .5f + .1f * x : 1 - .02f * x);
                run(*fx, s, k, std::min(s.l.size(), k + 3000), split);
            }
            return s;
        };
        const Stereo a = render(0, true), b = render(0, true), c = render(3, true), d = render(0, false), e = render(17, false);
        CHECK_MESSAGE((a.l == b.l && a.r == b.r), id); CHECK_MESSAGE((a.l == c.l && a.r == c.r), id); CHECK_MESSAGE((d.l == e.l && d.r == e.r), id);     // without settle() the first change is applied without fade
        CHECK(finite(a)); CHECK(peak(a, 44100, 88200) > 0);
    }
}

TEST_CASE("NaN and Inf at the input do not stick") {
    for (const char* id : kIds) {
        auto fx = make(id, 44100); Stereo s = noise(4096);
        s.l[100] = std::nanf(""); s.r[200] = INFINITY; s.l[300] = -INFINITY; s.r[400] = 1e30f; run(*fx, s, 0, s.l.size());
        CHECK_MESSAGE(finite(s), id);
    }
}

TEST_CASE("a self oscillating delay declares an endless tail") {
    auto fx = make("delay", 44100, { { "fb", .8f }, { "drive", 18 }, { "sync", 0 }, { "time", .05f } });
    CHECK(fx->tail() > 1e6);
    Stereo s = noise(22050); run(*fx, s, 0, s.l.size()); Stereo q { std::vector<float>(441000), std::vector<float>(441000) }; run(*fx, q, 0, q.l.size());
    CHECK(peak(q, 396900, 441000) > .01f);                              // still ringing after 10 s of silence
    change(*fx, "drive", 0); CHECK(fx->tail() < 5);
}

TEST_CASE("the reverb tail holds its level while the decay is automated") {
    auto fx = makeEffect("reverb"); fx->setOffline(true); fx->prepare(44100);
    for (auto [name, x] : Set { { "dry", 0 }, { "wet", 1 }, { "decay", 1 } }) fx->setParam(fx->def.index(name), x, true);
    fx->settle();
    Stereo s = noise(44100 * 8); run(*fx, s, 0, 44100 * 2);
    for (size_t k = 44100 * 2; k < s.l.size(); k += 4410) { change(*fx, "decay", std::min(4.f, 1 + 3 * (float)(k - 88200) / 176400)); run(*fx, s, k, std::min(s.l.size(), k + 4410)); }
    auto db = [&](size_t a) { double e = 0; for (size_t i = a; i < a + 4410; i++) e += (double)s.l[i] * s.l[i] + (double)s.r[i] * s.r[i]; return 10 * std::log10(e / 8820); };
    double before = 0, low = 1e9; for (size_t k = 44100; k < 88200; k += 4410) before += db(k) / 10;
    for (size_t k = 88200; k + 4410 <= s.l.size(); k += 4410) low = std::min(low, db(k));
    MESSAGE("lowest 100 ms window during the sweep: " << low - before << " dB");
    CHECK(low - before > -3);
}
