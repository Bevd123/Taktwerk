// Shared DSP building blocks. Header-only, allocation only in prepare()/constructors.
#pragma once
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstring>
#include <functional>
#include <memory>
#include <vector>

namespace tk {
constexpr float kPi = 3.14159265358979f, k2Pi = 6.28318530717959f;
template <class T> inline T clampv(T v, T a, T b) { return v < a ? a : v > b ? b : v; }
inline float dbGain(float d) { return std::exp(d * .115129254649702f); }
inline float toDb(float g) { return g > 1e-6f ? 8.685889638065037f * std::log(g) : -120.f; }
inline float volToGain(float v) { return v <= 0 ? 0.f : std::pow(v / .8f, 2.5f); }
inline float keyFreq(float k) { return 440.f * std::exp2((k - 69.f) / 12.f); }
inline float cents(float c) { return std::exp2(c / 1200.f); }

struct Rng { uint32_t a; explicit Rng(uint32_t s = 1) : a(s) {}     // same generator as seeded() in voice.js
    double next() { a += 0x6D2B79F5u; uint32_t t = (a ^ a >> 15) * (1u | a); t = (t + (t ^ t >> 7) * (61u | t)) ^ t; return (t ^ t >> 14) / 4294967296.0; }
    float bi() { return (float)(next() * 2 - 1); } };

/** exponential approach like AudioParam.setTargetAtTime(tau) */
struct Smooth {
    float y = 0, t = 0, k = 1;
    void time(double tau, double sr) { k = tau <= 0 ? 1.f : (float)(1 - std::exp(-1 / (tau * sr))); }
    void set(float v) { t = v; } void snap(float v) { t = y = v; }
    float next() { return y += k * (t - y); }
    float skip(int n) { y = t + (y - t) * std::pow(1 - k, (float)n); return y; }
    bool still() const { return std::abs(t - y) < 1e-6f; }
};

/** envelope with the exact curve of Env in voice.js: linear attack, exponential decay (tau d/4) and release (tau r/5) */
struct Env {
    enum Stage { Off, Attack, Hold, Release, Kill } st = Off;
    double y = 0, inc = 0, kd = 0, kr = 0, drift = 0; float base = 0, pk = 1, s = 1; int left = 0;   // double: long decays add up rounding errors otherwise
    void start(double a, double d, float sus, double r, double sr, float peak = 1, float from = 0) {
        base = from; y = from; pk = peak; s = sus; drift = 0; left = std::max(1, (int)(std::max(a, .0008) * sr)); inc = (pk - y) / left;
        kd = std::exp(-1 / (std::max(d, .002) / 4 * sr)); kr = std::exp(-1 / (std::max(r, .004) / 5 * sr)); st = Attack;
    }
    /** new decay and release times for a running envelope */
    void rates(double d, double r, double sr) { kd = std::exp(-1 / (std::max(d, .002) / 4 * sr)); kr = std::exp(-1 / (std::max(r, .004) / 5 * sr)); }
    /** new sustain level for a running envelope, reached over n frames whatever the decay time is: the part of the decay already done moves along */
    void sustain(float to, int n) { drift = 0; if (to == s) return; if (st == Hold) { // land exactly where an envelope with the new level would be after n frames
            const double span = (double)pk - s, f = std::abs(span) > 1e-6 ? clampv((y - s) / span, 0.0, 1.0) : 0.0, K = std::pow(kd, (double)n), goal = to + f * K * (pk - to); drift = (goal - to - (y - to) * K) * (1 - kd) / std::max(1 - K, 1e-12); } s = to; }
    void release() { if (st == Attack || st == Hold) st = Release; }
    void resume(float peak) { if (st == Release) { pk = peak; st = Hold; } }
    void kill(double sr) { if (st != Off) { left = std::max(1, (int)(.005 * sr)); inc = (base - y) / left; st = Kill; } }
    inline float next() {
        switch (st) {
            case Attack: y += inc; if (--left <= 0) { y = pk; st = Hold; } break;
            case Hold: y = s + (y - s) * kd + drift; break;
            case Release: y = base + (y - base) * kr; break;
            case Kill: y += inc; if (--left <= 0) { y = base; st = Off; } break;
            default: break;
        }
        return (float)y;
    }
    void fill(float* o, int n) { for (int i = 0; i < n; i++) o[i] = next(); }
    bool on() const { return st != Off; }
    /** inaudible: released or fully decayed */
    bool finished(float eps = 1e-4f) const { return st == Off || ((st == Release || (st == Hold && s < eps)) && std::abs(y - base) < eps); }
};

/** State variable filter (trapezoidal). Identical magnitude to the WebAudio BiquadFilterNode of the same type, but stable under fast modulation.
 *  q: LP/HP = resonance in dB (WebAudio convention), BP/Notch/Peak = Q. gain in dB for Peak and shelves. */
struct Svf {
    enum Type { LP, HP, BP, Notch, Peak, LowShelf, HighShelf };
    float a1 = 1, a2 = 0, a3 = 0, m0 = 0, m1 = 0, m2 = 1, c1[2] = {}, c2[2] = {};
    void reset() { c1[0] = c1[1] = c2[0] = c2[1] = 0; }
    void set(Type t, float f, float q, float gainDb, double sr) {
        f = clampv(f, 8.f, (float)sr * .49f); float g = std::tan(kPi * f / (float)sr), k; const float A = std::pow(10.f, gainDb / 40.f);
        switch (t) {
            case LP: k = std::pow(10.f, -q / 20.f); m0 = 0; m1 = 0; m2 = 1; break;
            case HP: k = std::pow(10.f, -q / 20.f); m0 = 1; m1 = -k; m2 = -1; break;
            case BP: k = 1 / std::max(q, 1e-4f); m0 = 0; m1 = k; m2 = 0; break;
            case Notch: k = 1 / std::max(q, 1e-4f); m0 = 1; m1 = -k; m2 = 0; break;
            case Peak: k = 1 / (std::max(q, 1e-4f) * A); m0 = 1; m1 = k * (A * A - 1); m2 = 0; break;
            case LowShelf: k = 1.41421356f; g /= std::sqrt(A); m0 = 1; m1 = k * (A - 1); m2 = A * A - 1; break;   // slope S = 1 as in WebAudio
            default: k = 1.41421356f; g *= std::sqrt(A); m0 = A * A; m1 = k * (1 - A) * A; m2 = 1 - A * A; break;
        }
        a1 = 1 / (1 + g * (g + k)); a2 = g * a1; a3 = g * a2;
    }
    inline float tick(float x, int c = 0) {
        const float v3 = x - c2[c], v1 = a1 * c1[c] + a2 * v3, v2 = c2[c] + a2 * c1[c] + a3 * v3;
        c1[c] = 2 * v1 - c1[c]; c2[c] = 2 * v2 - c2[c]; return m0 * x + m1 * v1 + m2 * v2;
    }
    void process(float* l, float* r, int n) { for (int i = 0; i < n; i++) { l[i] = tick(l[i], 0); r[i] = tick(r[i], 1); } }
    void process(float* x, int n) { for (int i = 0; i < n; i++) x[i] = tick(x[i], 0); }
    double magnitude(double f, double sr) const;   // for displays and tests (dsp.cpp)
};

/** fractional delay line, power-of-two ring */
struct Delay {
    std::vector<float> b; uint32_t m = 0, w = 0;
    void prepare(int maxFrames) { uint32_t s = 4; while (s < (uint32_t)maxFrames + 8) s <<= 1; b.assign(s, 0.f); m = s - 1; w = 0; }
    void clear() { std::fill(b.begin(), b.end(), 0.f); }
    void push(float x) { b[w++ & m] = x; }
    float at(int d) const { return b[(w - 1 - (uint32_t)d) & m]; }          // d = 0 is the newest
    float lin(float d) const { const int i = (int)d; const float f = d - i; return at(i) * (1 - f) + at(i + 1) * f; }
    float cubic(float d) const { const int i = (int)d; const float f = d - i, a = at(std::max(0, i - 1)), b0 = at(i), c = at(i + 1), e = at(i + 2);
        return b0 + .5f * f * (c - a + f * (2 * a - 5 * b0 + 4 * c - e + f * (3 * (b0 - c) + e - a))); }
};

/** in-place radix-2 FFT, size power of two */
class Fft {
public:
    explicit Fft(int n); int size() const { return n; }
    void forward(std::complex<float>* x) const; void inverse(std::complex<float>* x) const;  // inverse is scaled by 1/n
private:
    void run(std::complex<float>*, bool) const; int n; std::vector<std::complex<float>> tw; std::vector<int> rev;
};

/** 2x polyphase half-band up/down sampler for waveshapers; chain two for 4x */
class Oversampler {
public:
    Oversampler(); void reset(); static constexpr int kLatency = 15;        // frames at the base rate, up + down together
    void up(const float* in, float* out2n, int n); void down(const float* in2n, float* out, int n);
private:
    // every second tap of a half-band filter is zero except the centre: 16 taps plus one delay. Histories are written twice, so a window is always contiguous
    static constexpr int H = 16; float u[2 * H] = {}, e[2 * H] = {}, o[2 * H] = {}; int iu = 0, id = 0;
};

/** One band-limited single-cycle wave with mip levels (three per octave, crossfaded). */
class Wave {
public:
    static constexpr int N = 2048;
    /** harmonic(n) -> {cos, sin} amplitude, n = 1..1024. normalize: peak 1 like createPeriodicWave without disableNormalization */
    static std::shared_ptr<const Wave> make(const std::function<std::pair<float, float>(int)>& harmonic, bool normalize = true);
    struct Tab { const float *a, *b; float mix; };
    Tab tab(float freq, double sr) const;                                   // choose per block
    static inline float read(const float* t, float ph) { /* ph may round up to 1 */ const float x = ph * N; const int i = std::min((int)x, N - 1); const float f = x - i; return t[i] + f * (t[i + 1] - t[i]); }  // ph 0..1
    static inline float read(const Tab& t, float ph) { const float a = read(t.a, ph); return t.mix > 0 ? a + t.mix * (read(t.b, ph) - a) : a; }
private:
    std::vector<std::vector<float>> lv; std::vector<int> partials;
};
/** WAVES of voice.js: 0 sine 1 triangle 2 saw 3 square 4 pulse25 5 pulse10 6 half-sine 7 organ */
const Wave& stdWave(int w);

/** xorshift noise, -1..1 */
struct Noise { uint32_t s = 0x9E3779B9u; float next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (float)(int32_t)s * 4.656612873e-10f; } };

/** tempo-independent LFO matching OscillatorNode shapes: 0 sine 1 triangle 2 square 3 saw */
struct Lfo { double ph = 0; float value(int shape) const { const float x = (float)ph; switch (shape) { case 0: return std::sin(k2Pi * x); case 1: return x < .25f ? 4 * x : x < .75f ? 2 - 4 * x : 4 * x - 4; case 2: return x < .5f ? 1.f : -1.f; default: return x < .5f ? 2 * x : 2 * x - 2; } }
    void advance(double hz, int n, double sr) { ph += hz * n / sr; ph -= std::floor(ph); } };

/** StereoPannerNode for a stereo signal / for a mono source */
inline void panStereo(float* l, float* r, int n, float p) { if (p == 0) return; const float x = (p <= 0 ? p + 1 : p) * kPi / 2, gl = std::cos(x), gr = std::sin(x); if (p <= 0) for (int i = 0; i < n; i++) { l[i] += r[i] * gl; r[i] *= gr; } else for (int i = 0; i < n; i++) { r[i] += l[i] * gr; l[i] *= gl; } }
inline void panGains(float p, float& gl, float& gr) { const float x = (p + 1) * .25f * kPi; gl = std::cos(x); gr = std::sin(x); }
} // namespace tk
