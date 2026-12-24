#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"
#include "tk/dsp.h"
using namespace tk;
TEST_CASE("svf matches the RBJ/WebAudio low-pass") {
    // WebAudio lowpass 1 kHz, Q = 6 dB at 44.1 kHz: +6 dB at the corner
    Svf f; f.set(Svf::LP, 1000, 6, 0, 44100); CHECK(20 * std::log10(f.magnitude(1000, 44100)) == doctest::Approx(6).epsilon(.02)); CHECK(f.magnitude(20, 44100) == doctest::Approx(1).epsilon(.01));
    f.set(Svf::Peak, 1000, 1, 9, 44100); CHECK(20 * std::log10(f.magnitude(1000, 44100)) == doctest::Approx(9).epsilon(.02));
    f.set(Svf::LowShelf, 200, 0, -12, 44100); CHECK(20 * std::log10(f.magnitude(10, 44100)) == doctest::Approx(-12).epsilon(.03)); CHECK(f.magnitude(15000, 44100) == doctest::Approx(1).epsilon(.02));
    f.set(Svf::HighShelf, 5000, 0, 8, 44100); CHECK(20 * std::log10(f.magnitude(20000, 44100)) == doctest::Approx(8).epsilon(.03));
}
TEST_CASE("oversampler is transparent") { Oversampler a, b; float x[64], u[128], y[64]; double e = 0; for (int k = 0; k < 40; k++) { for (int i = 0; i < 64; i++) x[i] = std::sin(k2Pi * 1000 * (k * 64 + i) / 44100); a.up(x, u, 64); b.down(u, y, 64); if (k > 5) for (int i = 0; i < 64; i++) { const float want = std::sin(k2Pi * 1000 * (k * 64 + i - Oversampler::kLatency) / 44100); e = std::max(e, (double)std::abs(y[i] - want)); } } CHECK(e < .01); }
