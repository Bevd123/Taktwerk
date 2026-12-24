// Effects eq, filter, formant, distortion, crusher, exciter, vinyl, tremolo, ring, pitch, scope.
#include "doctest.h"
#include "tk/api.h"
#include "tk/dsp.h"
#include <complex>
using namespace tk;
namespace {
using Buf = std::vector<float>;
struct Fx {
    std::unique_ptr<Effect> e; double sr;
    Fx(const char* id, double rate = 44100) : e(makeEffect(id)), sr(rate) { REQUIRE(e); e->prepare(rate); e->setTempo(120); }
    Fx& set(const std::string& id, float v, bool now = true) { const int i = e->def.index(id); REQUIRE(i >= 0); e->setParam(i, v, now); return *this; }
    void run(Buf& l, Buf& r, size_t from, size_t to, int block = 128) { for (size_t k = from; k < to;) { const int n = (int)std::min<size_t>((size_t)block, to - k); e->process(&l[k], &r[k], n, nullptr, nullptr); k += (size_t)n; } }
    Buf mono(Buf x) { Buf r = x; run(x, r, 0, x.size()); return x; }
};
Buf sine(double f, double sr, size_t n, float a = .5f) { Buf x(n); for (size_t i = 0; i < n; i++) x[i] = a * (float)std::sin(6.283185307179586 * f * (double)i / sr); return x; }
Buf noise(size_t n, float a, uint32_t seed) { Buf x(n); Rng g(seed); for (auto& v : x) v = a * g.bi(); return x; }
/** frequency from the rising zero crossings */
double pitchOf(const Buf& x, size_t from, size_t to, double sr) {
    double first = -1, last = 0; int n = 0;
    for (size_t i = from + 1; i < to; i++) if (x[i - 1] <= 0 && x[i] > 0) { const double t = (double)(i - 1) + x[i - 1] / (double)(x[i - 1] - x[i]); if (first < 0) first = t; else n++; last = t; }
    return n ? n * sr / (last - first) : 0;
}
/** RBJ cookbook as in the Web Audio specification; q of LP/HP is in dB */
double rbj(Svf::Type type, double f0, double q, double g, double f, double sr) {
    const double w = 6.283185307179586 * f0 / sr, c = std::cos(w), s = std::sin(w), A = std::pow(10, g / 40);
    const double al = s / (2 * (type == Svf::LP || type == Svf::HP ? std::pow(10, q / 20) : q));
    double b0, b1, b2, a0 = 1 + al, a1 = -2 * c, a2 = 1 - al;
    if (type == Svf::LP) { b1 = 1 - c; b0 = b2 = b1 / 2; }
    else if (type == Svf::HP) { b1 = -(1 + c); b0 = b2 = -b1 / 2; }
    else if (type == Svf::Peak) { b0 = 1 + al * A; b1 = -2 * c; b2 = 1 - al * A; a0 = 1 + al / A; a2 = 1 - al / A; }
    else { const double k = std::sqrt(A) * s * std::sqrt(2.0), e = type == Svf::LowShelf ? 1 : -1; b0 = A * (A + 1 - e * (A - 1) * c + k); b1 = e * 2 * A * (A - 1 - e * (A + 1) * c); b2 = A * (A + 1 - e * (A - 1) * c - k); a0 = A + 1 + e * (A - 1) * c + k; a1 = -e * 2 * (A - 1 + e * (A + 1) * c); a2 = A + 1 + e * (A - 1) * c - k; }
    const std::complex<double> z = std::polar(1.0, -6.283185307179586 * f / sr);
    return std::abs((b0 + b1 * z + b2 * z * z) / (a0 + a1 * z + a2 * z * z));
}
const char* kAll[] = { "eq", "filter", "formant", "distortion", "crusher", "exciter", "vinyl", "tremolo", "ring", "pitch", "scope" };
} // namespace

TEST_CASE("c3 eq response follows the analytic curve at 44.1, 48 and 96 kHz") {
    for (double sr : { 44100.0, 48000.0, 96000.0 }) {
        Fx fx("eq", sr);
        fx.set("b1t", 2).set("b1f", 120).set("b1g", -6).set("b3t", 1).set("b3f", 1000).set("b3g", 9).set("b3q", 2).set("b7t", 7).set("b7f", 7000).set("b7q", .71f).set("out", -3);
        const int N = 1 << 16; Buf x((size_t)N); x[0] = 1; const Buf y = fx.mono(x);
        std::vector<std::complex<float>> z((size_t)N); for (int i = 0; i < N; i++) z[(size_t)i] = y[(size_t)i];
        Fft(N).forward(z.data());
        for (double f : { 30.0, 120.0, 400.0, 1000.0, 2000.0, 7000.0, 12000.0 }) {
            const int k = (int)std::lround(f * N / sr); const double fk = k * sr / N;
            const double want = rbj(Svf::LowShelf, 120, 1, -6, fk, sr) * rbj(Svf::Peak, 1000, 2, 9, fk, sr) * rbj(Svf::LP, 7000, 20 * std::log10(.541), 0, fk, sr) * rbj(Svf::LP, 7000, 20 * std::log10(.71 * 1.848), 0, fk, sr) * std::pow(10, -3.0 / 20);
            CAPTURE(sr); CAPTURE(f); CHECK(std::abs(20 * std::log10(std::abs(z[(size_t)k]) / want)) < .1);
        }
    }
}

TEST_CASE("c3 pitch shifter hits the octaves") {
    for (double sr : { 44100.0, 48000.0, 96000.0 }) for (float semi : { 12.f, -12.f }) {
        Fx fx("pitch", sr); fx.set("semi", semi).set("win", .1f).set("mix", 1);       // both grains stay in phase at 440 Hz
        const size_t n = (size_t)(3 * sr); const Buf y = fx.mono(sine(440, sr, n));
        CAPTURE(sr); CAPTURE(semi); CHECK(pitchOf(y, (size_t)sr, n, sr) == doctest::Approx(440 * std::exp2(semi / 12)).epsilon(.002));
        CHECK(fx.e->latency() == (int)std::lround(.02 * sr));
    }
}

TEST_CASE("c3 crusher has 2^bits steps and holds samples") {
    for (int bits : { 3, 4, 6 }) {
        Fx fx("crusher", 96000); fx.set("bits", (float)bits).set("rate", 48000).set("tone", 20000);
        const int steps = 1 << bits, probes = 8 * steps + 1, len = 256; Buf x((size_t)(probes * len));
        for (int i = 0; i < probes * len; i++) x[(size_t)i] = -1 + 2.f * (float)(i / len) / (float)(probes - 1);
        const Buf y = fx.mono(x); std::vector<int> seen;
        for (int k = 1; k <= probes; k++) seen.push_back((int)std::lround(y[(size_t)(k * len - 1)] * 1000));
        seen.erase(std::unique(seen.begin(), seen.end()), seen.end());
        CHECK((int)seen.size() == steps + 1);
    }
    Fx fx("crusher", 96000); fx.set("bits", 16).set("rate", 960).set("tone", 20000);      // one new value every 100 frames
    const Buf y = fx.mono(noise(96000, .5f, 8)); int changes = 0, quiet = 0;
    for (size_t i = 1; i < y.size(); i++) { if (std::abs(y[i] - y[i - 1]) < .002f) quiet++; else { changes += quiet > 20; quiet = 0; } }
    CHECK(changes == doctest::Approx(960).epsilon(.05));
}

TEST_CASE("c3 tremolo LFO follows tempo and transport") {
    for (double sr : { 44100.0, 96000.0 }) for (double bpm : { 120.0, 150.0 }) {
        Fx fx("tremolo", sr); fx.set("depth", 1).set("sm", 0).set("div", 7).set("sync", 1); fx.e->setTempo(bpm); fx.e->transport(true, 0);
        const size_t n = (size_t)(5 * sr); Buf y = fx.mono(Buf(n, 1.f)); for (auto& v : y) v -= .5f;
        CAPTURE(sr); CAPTURE(bpm); CHECK(pitchOf(y, (size_t)sr, n, sr) == doctest::Approx(bpm / 60).epsilon(.001));
    }
    Fx fx("tremolo"); fx.set("depth", 1).set("sm", 0).set("div", 7); fx.e->transport(true, 24);   // a quarter cycle: LFO at its maximum
    CHECK(fx.mono(Buf(512, 1.f))[400] > .98f);
}

TEST_CASE("c3 effects do not depend on the block split") {
    struct Change { const char* fx; const char* id; float v; };
    const Change changes[] = { { "eq", "b3t", 7 }, { "eq", "b4g", 12 }, { "filter", "type", 2 }, { "filter", "env", 3 }, { "formant", "vowel", 3 }, { "formant", "depth", 2 }, { "distortion", "shape", 5 }, { "distortion", "os", 1 }, { "distortion", "drive", 30 },
        { "crusher", "jit", 1 }, { "exciter", "bass", .8f }, { "exciter", "char", 2 }, { "vinyl", "wow", 1 }, { "tremolo", "phase", 180 }, { "ring", "wave", 2 }, { "ring", "amt", 12 }, { "pitch", "semi", 7 }, { "pitch", "fb", .6f }, { "scope", "boost", 6 } };
    for (const char* id : kAll) {
        const size_t n = 12000; const Buf il = noise(n, .4f, 3), ir = noise(n, .4f, 4);
        auto render = [&](bool odd) {
            Fx fx(id); fx.e->transport(true, 0); Buf l = il, r = ir; Rng g(9); size_t k = 0;
            for (size_t stop : { (size_t)3001, (size_t)7013, n }) {
                while (k < stop) { const int m = (int)std::min<size_t>(odd ? (size_t)(1 + g.next() * 128) : 128, stop - k); fx.e->process(&l[k], &r[k], m, nullptr, nullptr); k += (size_t)m; }
                if (stop == 3001) for (const auto& c : changes) if (std::string(c.fx) == id) fx.set(c.id, c.v, false);
            }
            l.insert(l.end(), r.begin(), r.end()); return l;
        };
        const Buf a = render(false), b = render(true); float d = 0; for (size_t i = 0; i < a.size(); i++) d = std::max(d, std::abs(a[i] - b[i]));
        CAPTURE(id); CHECK(d < 1e-5f);
    }
}

TEST_CASE("c3 parameter changes do not click") {
    struct Change { const char* fx; const char* id; float v; };
    const Change changes[] = { { "eq", "b3t", 1 }, { "eq", "b3g", 12 }, { "eq", "b3t", 0 }, { "eq", "b3t", 7 }, { "eq", "out", -12 }, { "filter", "cut", 200 }, { "filter", "type", 1 }, { "filter", "slope", 0 }, { "filter", "drive", 12 },
        { "formant", "vowel", 4 }, { "formant", "mix", 0 }, { "distortion", "drive", 30 }, { "distortion", "shape", 2 }, { "distortion", "os", 0 }, { "distortion", "mix", .3f }, { "exciter", "char", 0 }, { "exciter", "amt", 1 }, { "exciter", "bass", 1 },
        { "vinyl", "width", 0 }, { "vinyl", "sat", 18 }, { "vinyl", "hi", 2000 }, { "tremolo", "depth", 0 }, { "tremolo", "phase", 180 }, { "tremolo", "shape", 1 }, { "ring", "wave", 1 }, { "ring", "freq", 900 }, { "ring", "mix", 1 }, { "pitch", "mix", .3f }, { "crusher", "out", -12 }, { "crusher", "mix", 0 } };
    for (const auto& c : changes) {
        Fx fx(c.fx); if (std::string(c.fx) == "vinyl") fx.set("crack", 0).set("noise", 0);
        if (std::string(c.fx) == "crusher") fx.set("bits", 16).set("rate", 48000);
        if (std::string(c.id) == "b3g") fx.set("b3f", 200);
        const size_t n = 44100; Buf l = sine(200, 44100, n, .3f), r = l; const size_t at = 22050 + 37;
        fx.run(l, r, 0, at); fx.set(c.id, c.v, false); fx.run(l, r, at, n);
        auto slope = [&](size_t a, size_t b) { float m = 0; for (size_t i = a; i < b; i++) m = std::max(m, std::abs(l[i] - l[i - 1])); return m; };
        const float steady = std::max(slope(at - 8000, at), slope(n - 8000, n));
        CAPTURE(c.fx); CAPTURE(c.id); CAPTURE(c.v); CHECK(slope(at, at + 4000) < steady * 1.6f + .01f);
    }
}

TEST_CASE("c3 extreme settings stay finite") {
    for (const char* id : kAll) for (double sr : { 44100.0, 48000.0, 96000.0 }) {
        Fx fx(id, sr); fx.e->transport(true, 0); Rng g(11); const auto& ps = fx.e->def.params;
        const size_t n = 4096; bool finite = true; float peak = 0;
        for (int round = 0; round < 8; round++) {
            for (size_t i = 0; i < ps.size(); i++) fx.e->setParam((int)i, round == 0 ? ps[i].min : round == 1 ? ps[i].max : g.next() < .5 ? ps[i].min : ps[i].max, round < 4);
            Buf l = noise(n, 4, (uint32_t)round + 1), r = l; fx.run(l, r, 0, n, 97);
            for (float v : l) { finite &= std::isfinite(v); peak = std::max(peak, std::abs(v)); }
        }
        CAPTURE(id); CAPTURE(sr); CHECK(finite); CHECK(peak < 2000);
    }
}

TEST_CASE("c3 scope passes the signal through") {
    Fx fx("scope"); const Buf x = noise(10000, 1, 5); CHECK(fx.mono(x) == x);
}

TEST_CASE("c3 NaN and Inf input does not crash or stick") {
    for (const char* id : kAll) {
        if (std::string(id) == "scope") continue;                                     // passes its input through
        Fx fx(id); Buf x = noise(44100, .3f, 6); x[100] = std::nanf(""); x[200] = INFINITY; x[300] = -INFINITY; x[400] = 1e30f;
        const Buf y = fx.mono(x); CAPTURE(id); CHECK(std::all_of(y.begin(), y.end(), [](float v) { return std::isfinite(v); }));
    }
}
