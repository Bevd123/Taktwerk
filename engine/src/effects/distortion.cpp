// Distortion with eight transfer curves. Port of 'distortion' in effects/drive.js.
#include "tk/fxlfo.h"
#include "tk/api.h"
#include <array>
namespace tk {
namespace {
constexpr int kCtl = 16, kShapes = 8, kRange = 32, kCurve = 32768;
constexpr int kDryLatency[3] = { 0, Oversampler::kLatency, 23 };       // 4x: 15 + 7.5, rounded up by one sample at 2x

double curveAt(int shape, double x) {
    switch (shape) {
        case 0: return x >= 0 ? 1 - std::exp(-x * 1.1) : -(1 - std::exp(x * .8)) * .92;
        case 1: return std::tanh(x);
        case 2: return clampv(x, -1.0, 1.0);
        case 3: return x > 0 ? std::tanh(x * 1.6) * .75 : std::tanh(x * .55);
        case 4: return (x > 0 ? 1 : x < 0 ? -1 : 0) * std::pow(1 - std::exp(-std::abs(x) * 4), .6);
        case 5: { const double t = std::fmod(std::fmod(x + 1, 4) + 4, 4); return t < 2 ? t - 1 : 3 - t; }
        case 6: return std::sin(x * 3.141592653589793 / 2);
        default: return std::tanh(std::abs(x) * 1.3) * 1.5 - .5;
    }
}
/** WaveShaper curves over -kRange..kRange and the reference signal of the loudness compensation */
struct Tables {
    std::array<std::vector<float>, kShapes> curve; float ref[512]; double refRms = 0;
    Tables() {
        for (int s = 0; s < kShapes; s++) { curve[(size_t)s].resize(kCurve + 2); for (int i = 0; i <= kCurve; i++) curve[(size_t)s][(size_t)i] = (float)curveAt(s, (i * 2.0 / kCurve - 1) * kRange); curve[(size_t)s][kCurve + 1] = curve[(size_t)s][kCurve]; }
        for (int i = 0; i < 512; i++) { ref[i] = (float)(.16 * (std::sin(i * .131) + .75 * std::sin(i * .377 + 1) + .55 * std::sin(i * .93 + 2)) * (1.25 - i / 512.0)); refRms += (double)ref[i] * ref[i]; }
        refRms = std::sqrt(refRms / 512);
    }
};
const Tables& tables() { static const Tables t; return t; }
inline float shaped(const float* c, float x) { const float y = ((x > -1 ? std::min(x, 1.f) : -1.f) + 1) * (kCurve / 2); const int i = (int)y; return c[i] + (y - (float)i) * (c[i + 1] - c[i]); }
void flush(Svf& f) { for (int c = 0; c < 2; c++) { if (std::abs(f.c1[c]) < 1e-18f) f.c1[c] = 0; if (std::abs(f.c2[c]) < 1e-18f) f.c2[c] = 0; } }
bool glide(Smooth& s) { if (s.y == s.t) return false; s.next(); if (std::abs(s.t - s.y) <= 1e-4f * (std::abs(s.t) + .1f)) s.y = s.t; return true; }

/** NaN, infinity and runaway samples become silence, so that they cannot poison the filter states */
void sanitise(float* x, int n) { for (int i = 0; i < n; i++) x[i] = std::abs(x[i]) < 1e6f ? x[i] : 0.f; }

class Distortion final : public Effect {
public:
    explicit Distortion(const ModuleDef& d) : Effect(d), iShape(p("shape")), iDrive(p("drive")), iBias(p("bias")), iLow(p("low")), iTone(p("tone")), iOs(p("os")), iMix(p("mix")), iOut(p("out")) { tables(); }
    void prepare(double s) override {
        sr = s; phase = 0; swapT = -1; hold = (int)(.014 * s); back = (int)(.024 * s); dirty = true; lvlDirty = true;
        for (auto* q : { &low, &tone }) q->time(.012, s / kCtl);
        for (auto* q : { &gain, &dc, &post, &wet, &dry }) q->time(.012, s);
        fade.time(.0025, s); fade.snap(1); hp.reset(); blk.reset(); lp.reset(); blk.set(Svf::HP, 9, -3, 0, s);
        for (int c = 0; c < 2; c++) { for (int k = 0; k < 2; k++) { up[c][k].reset(); down[c][k].reset(); } delay[c].prepare(64); pad[c] = 0; }
        shape = (int)v[(size_t)iShape]; os = (int)v[(size_t)iOs];
        for (size_t i = 0; i < v.size(); i++) setParam((int)i, v[i], true);
        level();
    }
    void setParam(int i, float x, bool now) override {
        v[(size_t)i] = x;
        if (i == iShape || i == iOs) {
            if (now) { shape = clampv((int)std::lround(v[(size_t)iShape]), 0, kShapes - 1); os = clampv((int)std::lround(v[(size_t)iOs]), 0, 2); }
            else if (swapT < 0 || swapT >= hold) { swapT = 0; fade.time(.0025, sr); fade.set(0); }
            lvlDirty = true;
        } else if (i == iDrive || i == iBias) { DryWet::put(gain, dbGain(v[(size_t)iDrive]) / kRange, now); DryWet::put(dc, v[(size_t)iBias] * .8f / kRange, now); lvlDirty = true; }
        else if (i == iLow) { DryWet::put(low, x, now); dirty = true; }
        else if (i == iTone) { DryWet::put(tone, x, now); dirty = true; }
        else if (i == iMix || i == iOut) { const float o = dbGain(v[(size_t)iOut]), m = v[(size_t)iMix]; DryWet::put(wet, m * o, now); DryWet::put(dry, (1 - m) * o, now); }
        if (now) { snapPost = true; lvlDirty = true; }
    }
    void process(float* l, float* r, int n, const float*, const float*) override {
        sanitise(l, n); sanitise(r, n);
        for (int at = 0; at < n;) {
            if (!phase) control();
            const int m = std::min(n - at, kCtl - phase);
            chunk(l + at, r + at, m); at += m; phase = (phase + m) % kCtl;
        }
    }
    int latency() const override { return kDryLatency[os]; }
private:
    /** output gain that keeps a typical signal at equal loudness */
    void level() {
        const Tables& t = tables(); const double d = dbGain(v[(size_t)iDrive]), b = v[(size_t)iBias] * .8; double sum = 0, sq = 0;
        for (float x : t.ref) { const double y = curveAt(shape, x * d + b); sum += y; sq += y * y; }
        const double mean = sum / 512, var = std::max(0.0, sq / 512 - mean * mean);
        DryWet::put(post, clampv((float)(t.refRms / std::sqrt(var + 1e-9)), .02f, 4.f), snapPost); lvlDirty = snapPost = false;
    }
    void control() {
        if (swapT >= 0) {
            if (swapT >= hold) {
                const int s = clampv((int)std::lround(v[(size_t)iShape]), 0, kShapes - 1), o = clampv((int)std::lround(v[(size_t)iOs]), 0, 2);
                if (s != shape || o != os) { shape = s; os = o; lvlDirty = snapPost = true; for (int c = 0; c < 2; c++) for (int k = 0; k < 2; k++) { up[c][k].reset(); down[c][k].reset(); } }
            }
            if (swapT >= back) { fade.time(.004, sr); fade.set(1); swapT = -1; } else swapT += kCtl;
        }
        if (lvlDirty) level();
        bool moved = dirty; moved |= glide(low); moved |= glide(tone);
        if (moved) { hp.set(Svf::HP, low.y, -3, 0, sr); lp.set(Svf::LP, tone.y, -3, 0, sr); dirty = false; }
        flush(hp); flush(blk); flush(lp);
    }
    void chunk(float* l, float* r, int n) {
        float g[kCtl], off[kCtl], sw[kCtl]; for (int k = 0; k < n; k++) { g[k] = ramp(gain); off[k] = ramp(dc); sw[k] = ramp(fade); }
        const float* cv = tables().curve[(size_t)shape].data();
        float wl[kCtl], wr[kCtl]; float* out[2] = { wl, wr }; float* in[2] = { l, r };
        std::copy(l, l + n, wl); std::copy(r, r + n, wr); hp.process(wl, wr, n);
        for (int c = 0; c < 2; c++) {
            float* x = out[c]; float zero[kCtl]; for (int k = 0; k < n; k++) { x[k] *= g[k]; zero[k] = shaped(cv, off[k]); }
            // the bias is added at the high rate and its static output removed there, so silence stays silent
            if (os == 0) for (int k = 0; k < n; k++) x[k] = shaped(cv, x[k] + off[k]) - zero[k];
            else if (os == 1) {
                float u[2 * kCtl]; up[c][0].up(x, u, n); for (int k = 0; k < 2 * n; k++) u[k] = shaped(cv, u[k] + off[k >> 1]) - zero[k >> 1]; down[c][0].down(u, x, n);
            } else {
                float u[2 * kCtl], w[4 * kCtl]; up[c][0].up(x, u, n); up[c][1].up(u, w, 2 * n);
                for (int k = 0; k < 4 * n; k++) w[k] = shaped(cv, w[k] + off[k >> 2]) - zero[k >> 2];
                down[c][1].down(w, u, 2 * n); for (int k = 0; k < 2 * n; k++) { const float y = u[k]; u[k] = pad[c]; pad[c] = y; } down[c][0].down(u, x, n);
            }
            for (int k = 0; k < n; k++) x[k] *= sw[k];
        }
        blk.process(wl, wr, n); lp.process(wl, wr, n);
        const int lat = kDryLatency[os];
        for (int k = 0; k < n; k++) {
            const float pg = ramp(post), w = ramp(wet), d = ramp(dry);
            for (int c = 0; c < 2; c++) { delay[c].push(in[c][k]); in[c][k] = out[c][k] * pg * w + delay[c].at(lat) * d; }
        }
    }
    const int iShape, iDrive, iBias, iLow, iTone, iOs, iMix, iOut;
    Smooth low, tone, gain, dc, post, wet, dry, fade; Svf hp, blk, lp; Oversampler up[2][2], down[2][2]; Delay delay[2]; float pad[2] = {};
    double sr = 44100; int shape = 0, os = 2, phase = 0, swapT = -1, hold = 0, back = 0; bool dirty = true, lvlDirty = true, snapPost = true;
};
} // namespace
std::unique_ptr<Effect> make_fx_distortion(const ModuleDef& d) { return std::make_unique<Distortion>(d); }
} // namespace tk
