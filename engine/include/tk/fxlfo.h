// Effect LFO (port of class Lfo / syncLfo in js/audio/effects/common.js) and a dry/wet pair. Block based, realtime safe.
//
// Usage in an effect:
//   FxLfo lfo;  lfo.prepare(sr, 90);                       // 90 Hz smoothing as in the web version (chorus 40, tremolo 120)
//   lfo.setShape(shape);  lfo.setOffset(1, spread / 2);    // per output phase offset in cycles
//   lfo.setFreq(sync ? syncHz(bpm, div) : rate, immediate);   // on setParam(sync/rate/div) and setTempo
//   transport(): if (sync && playing) lfo.lock(tick, div);
//   process():   float* out[2] = { a, b };  lfo.process(out, 2, n);   // values -1..1
#pragma once
#include "tk/dsp.h"
#include <cstdint>
#if defined(__SSE__) || defined(_M_X64)
#include <xmmintrin.h>
#endif

namespace tk {
/** flush-to-zero for the scope of a process() call: feedback tails must not run into denormals */
struct NoDenormals {
#if defined(__SSE__) || defined(_M_X64)
    const unsigned old = _mm_getcsr(); NoDenormals() { _mm_setcsr(old | 0x8040); } ~NoDenormals() { _mm_setcsr(old); }
#else
    NoDenormals() {}
#endif
};

/** zeroes NaN, infinity and absurd samples at an effect's input, so that they cannot stick in filters and feedback loops */
inline void scrub(float* l, float* r, int n) {
    for (int i = 0; i < n; i++) { if (!(std::abs(l[i]) < 1e6f)) l[i] = 0; if (!(std::abs(r[i]) < 1e6f)) r[i] = 0; }
}

/** note values of the parameter "div": '4 Takte' .. '1/32', length in quarter notes */
inline constexpr double kRateBeats[16] = { 16, 8, 4, 3, 2, 1.5, 4.0 / 3, 1, .75, 2.0 / 3, .5, .375, 1.0 / 3, .25, 1.0 / 6, .125 };
inline double rateBeats(float div) { return kRateBeats[clampv((int)std::lround(div), 0, 15)]; }
inline double syncHz(double bpm, float div) { return bpm / 60 / rateBeats(div); }

/** shapes: 0 sine 1 triangle 2 saw up 3 saw down 4 square 5 random (one value per cycle, repeats after 16). phase in cycles */
inline float lfoValue(int shape, double phase) {
    struct Tables { float sine[2049], rnd[16]; Tables() {
        for (int i = 0; i <= 2048; i++) sine[i] = (float)std::sin(i * 6.283185307179586 / 2048);
        for (int i = 0; i < 16; i++) { const double x = std::sin(i * 127.1 + 11.7) * 43758.5453; rnd[i] = (float)((x - std::floor(x)) * 2 - 1); } } };
    static const Tables t;
    const double fl = std::floor(phase); const float x = (float)(phase - fl);
    switch (shape) {
        case 0: { const float y = x * 2048; const int i = std::min((int)y, 2047); return t.sine[i] + (y - (float)i) * (t.sine[i + 1] - t.sine[i]); }
        case 1: return x < .25f ? 4 * x : x < .75f ? 2 - 4 * x : 4 * x - 4;
        case 2: return 2 * x - 1;
        case 3: return 1 - 2 * x;
        case 4: return x < .5f ? 1.f : -1.f;
        default: return t.rnd[(int64_t)fl & 15];
    }
}

/** Up to four phase-shifted outputs of one LFO, each smoothed by the web version's critically damped low-pass. */
class FxLfo {
public:
    static constexpr int kOuts = 4;
    /** resets phase and filters; frequency, shape and offsets stay */
    void prepare(double sampleRate, double smoothHz = 90) { sr = sampleRate; setSmoothing((float)smoothHz); k = 1 - std::exp(-1 / (.005 * sr)); lfoValue(0, 0); reset(); }
    void reset() { ph = 0; f = target; fadeAt = 1; was = shape; fresh = true; for (auto& q : lp) q.reset(); }
    void setSmoothing(float hz) { if (hz == smooth && sr == coefSr) return; smooth = hz; coefSr = sr; for (auto& q : lp) q.set(Svf::LP, hz, -6, 0, sr); }
    /** while running, a change is blended over 30 ms (a further change waits for that) */
    void setShape(int s) { wanted = clampv(s, 0, 5); if (fresh) shape = was = wanted; }
    void setOffset(int out, float cycles) { off[out] = cycles; }
    void setFreq(double hz, bool immediate = false) { target = hz; if (immediate) f = hz; }
    /** lock to the transport: phase of the note value at this song position */
    void lock(double tick, float div) { setPhase(tick / 96 / rateBeats(div)); }
    void setPhase(double cycles) { ph = cycles - 16 * std::floor(cycles / 16); }
    double phase() const { return ph; }
    double freq() const { return f; }
    /** writes n values into out[0..nOuts-1] */
    void process(float* const* out, int nOuts, int n) {
        const double dt = 1 / sr; fresh = false;
        for (int i = 0; i < n; i++) {
            if (wanted != shape && fadeAt >= 1) { was = shape; shape = wanted; fadeAt = 0; }
            for (int c = 0; c < nOuts; c++) {
                float x = lfoValue(shape, ph + off[c]);
                if (fadeAt < 1) { const float o = lfoValue(was, ph + off[c]); x = o + (float)fadeAt * (x - o); }
                out[c][i] = lp[c >> 1].tick(x, c & 1);
            }
            if (fadeAt < 1) fadeAt = std::min(1.0, fadeAt + dt / .03);
            if (f != target) { f += k * (target - f); if (std::abs(target - f) < 1e-6) f = target; }
            ph += f * dt; if (ph >= 16) ph -= 16;
        }
    }
private:
    Svf lp[2]; double sr = 44100, coefSr = 0, ph = 0, f = 1, target = 1, k = 1; float off[kOuts] = {}, smooth = 0; int shape = 0, was = 0, wanted = 0; double fadeAt = 1; bool fresh = true;
};

/** next value of a Smooth; lands exactly on the target so that fades to zero never produce denormals */
inline float ramp(Smooth& s) { s.y += s.k * (s.t - s.y); if (std::abs(s.t - s.y) < 1e-5f) s.y = s.t; return s.y; }

/** Smooth in double precision: for delay times and other large values where a float one-pole stalls short of its target */
struct Glide {
    double y = 0, t = 0, k = 1;
    void time(double tau, double sr) { k = 1 - std::exp(-1 / (tau * sr)); }
    void set(double v, bool immediate) { t = v; if (immediate) y = v; }
    double next() { y += k * (t - y); if (std::abs(t - y) < 1e-9 * (1 + std::abs(t))) y = t; return y; }
};

/** dry/wet pair with 12 ms glide: process() leaves dry * in + wet * fx in l/r */
struct DryWet {
    Smooth dry, wet;
    void prepare(double sr) { dry.time(.012, sr); wet.time(.012, sr); dry.snap(dry.t); wet.snap(wet.t); }
    static void put(Smooth& s, float v, bool immediate) { if (immediate) s.snap(v); else s.set(v); }
    void setDry(float v, bool immediate) { put(dry, v, immediate); }
    void setWet(float v, bool immediate) { put(wet, v, immediate); }
    void mix(float v, bool immediate) { setDry(std::cos(v * kPi / 2), immediate); setWet(std::sin(v * kPi / 2), immediate); }   // equal power
    void lin(float v, bool immediate) { setDry(1 - v, immediate); setWet(v, immediate); }
    void process(float* l, float* r, const float* fl, const float* fr, int n) {
        for (int i = 0; i < n; i++) { const float d = ramp(dry), w = ramp(wet); l[i] = l[i] * d + fl[i] * w; r[i] = r[i] * d + fr[i] * w; }
    }
};
} // namespace tk
