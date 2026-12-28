// Separation without a model, judged on synthetic mixes whose parts are known.
// Measured by H1 on mixes of the demo songs plus synthesised singing: see the report; the thresholds here are far below those values.
#include "doctest.h"
#include "tk/separate.h"
#include "tk/dsp.h"
#include <chrono>
using namespace tk;
namespace {
using V = std::vector<float>;
struct Song { V drums, bass, voice, chord, mix[2]; };
/** kick on every beat, hats between, a bass note per bar, a singing-like tone in the middle, wide chords */
Song song(double sec, double sr = 44100) {
    const int n = (int)(sec * sr); Song s; for (V* v : { &s.drums, &s.bass, &s.voice, &s.chord }) v->assign((size_t)n, 0.f); Noise noise; Rng r(5);
    V wide((size_t)n, 0.f); const double beat = .5; double ph = 0, note = 330;
    for (int i = 0; i < n; i++) {
        const double t = i / sr, b = std::fmod(t, beat), h = std::fmod(t + beat / 2, beat), bar = std::floor(t / 2);
        s.drums[(size_t)i] = (float)(.6 * std::sin(k2Pi * (45 * b + 3 * (1 - std::exp(-b * 30)))) * std::exp(-b * 18) + .2 * noise.next() * std::exp(-h * 90));
        const double f = 55 * std::exp2((int)std::fmod(bar * 5, 12) / 12.0); s.bass[(size_t)i] = (float)(.25 * std::sin(k2Pi * f * t));
        if (std::fmod(t, .75) < 1 / sr) note = 262 * std::exp2((int)(r.next() * 12) / 12.0);
        ph += note * (1 + .02 * std::sin(k2Pi * 5.5 * t)) / sr; float v = 0; for (int k = 1; k <= 6; k++) v += (float)std::sin(k2Pi * k * ph) / (float)k; s.voice[(size_t)i] = .12f * v;
        for (double c : { 392.0, 494.0, 587.0 }) { s.chord[(size_t)i] += (float)(.04 * std::sin(k2Pi * c * t)); wide[(size_t)i] += (float)(.04 * std::cos(k2Pi * c * t)); }
    }
    for (int c = 0; c < 2; c++) { s.mix[c].resize((size_t)n); for (int i = 0; i < n; i++) s.mix[c][(size_t)i] = s.drums[(size_t)i] + s.bass[(size_t)i] + s.voice[(size_t)i] + (c ? wide : s.chord)[(size_t)i]; }
    return s;
}
Sample sample(const Song& s, bool stereo, double sr = 44100) { Sample x; x.id = "x"; x.name = "Lied"; x.sampleRate = sr; x.ch[0] = s.mix[0]; if (stereo) x.ch[1] = s.mix[1]; return x; }
double siSdr(const V& e, const V& t) { double et = 0, tt = 0, ee = 0; for (size_t i = 0; i < t.size(); i++) { et += (double)e[i] * t[i]; tt += (double)t[i] * t[i]; ee += (double)e[i] * e[i]; }
    const double a = et / tt, sig = a * a * tt; return 10 * std::log10(sig / (ee - 2 * a * et + sig + 1e-20)); }
double sumError(const Sample& x, const st::Parts& p) { double m = 0; for (int c = 0; c < 2; c++) for (size_t i = 0; i < x.ch[c].size(); i++)
    m = std::max(m, std::abs((double)p.drums->ch[c][i] + p.bass->ch[c][i] + p.voice->ch[c][i] + p.rest->ch[c][i] - x.ch[c][i])); return 20 * std::log10(m + 1e-30); }
}
TEST_CASE("separate: parts add up to the original, keep its shape and are closer to the truth than the mix") {
    const Song s = song(12); const Sample x = sample(s, true); const auto p = st::separate(x); REQUIRE(p.rest);
    for (const auto& q : { p.drums, p.bass, p.voice, p.rest }) { CHECK(q->frames() == x.frames()); CHECK(q->sampleRate == x.sampleRate); CHECK(q->ch[1].size() == x.ch[1].size()); }
    CHECK(sumError(x, p) < -90);
    const double d = siSdr(p.drums->ch[0], s.drums) - siSdr(x.ch[0], s.drums), b = siSdr(p.bass->ch[0], s.bass) - siSdr(x.ch[0], s.bass), v = siSdr(p.voice->ch[0], s.voice) - siSdr(x.ch[0], s.voice);
    MESSAGE("SI-SDR gain dB: drums " << d << " bass " << b << " voice " << v);
    CHECK(d > 3); CHECK(b > 3); CHECK(v > 1);
    const auto again = st::separate(x); CHECK(again.drums->ch[0] == p.drums->ch[0]); CHECK(again.voice->ch[1] == p.voice->ch[1]);
}
TEST_CASE("separate: mono, other rates, chunk borders, very short and broken input") {
    for (double sr : { 48000.0, 96000.0 }) { const Sample x = sample(song(3, sr), false, sr); const auto p = st::separate(x); REQUIRE(p.rest); CHECK(p.rest->ch[1].empty()); double m = 0;
        for (size_t i = 0; i < x.ch[0].size(); i++) m = std::max(m, std::abs((double)p.drums->ch[0][i] + p.bass->ch[0][i] + p.voice->ch[0][i] + p.rest->ch[0][i] - x.ch[0][i])); CHECK(m < 3e-5); }
    {   // 45 s are two chunks: no step where they meet
        const Sample x = sample(song(45), false); const auto p = st::separate(x); REQUIRE(p.rest);
        for (const auto& q : { p.drums, p.bass, p.voice }) { auto rms = [&](double at) { double e = 0; for (int i = (int)(at * 44100); i < (int)((at + 4) * 44100); i++) e += (double)q->ch[0][(size_t)i] * q->ch[0][(size_t)i]; return std::sqrt(e / (4 * 44100)); };
            CHECK(rms(20) == doctest::Approx(rms(12)).epsilon(.35)); } }
    for (int n : { 0, 1, 100, 5000 }) { Sample x; x.ch[0].assign((size_t)n, .25f); const auto p = st::separate(x); REQUIRE(p.rest); CHECK(p.rest->frames() == n); }
    Sample bad; bad.ch[0].assign(20000, .1f); bad.ch[0][500] = NAN; bad.ch[0][900] = INFINITY; const auto p = st::separate(bad); for (float v : p.rest->ch[0]) REQUIRE(std::isfinite(v));
}
TEST_CASE("separate: progress rises to 1 and cancel stops") {
    const Sample x = sample(song(50), true); double last = -1; bool ordered = true; auto p = st::separate(x, [&](double v) { ordered &= v >= last; last = v; return true; }); CHECK(ordered); CHECK(last == 1); CHECK(p.drums);
    const auto t0 = std::chrono::steady_clock::now(); p = st::separate(x, [](double) { return false; }); CHECK_FALSE(p.drums); CHECK_FALSE(p.rest); CHECK(std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < 3);
}
