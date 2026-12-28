// Exciter: new overtones above a corner frequency, saturated bass below. Port of 'exciter' in effects/drive.js.
#include "tk/crossfade.h"
#include "tk/fxlfo.h"
#include "tk/api.h"
#include <array>
namespace tk {
namespace {
constexpr int kCtl = 16, kCurve = 4096;
constexpr int kLat = 23;                    // 4x oversampling: 15 + 7.5, rounded up by one sample at 2x

/** WaveShaper curves over -1..1: warm, clear, airy, bass */
struct Tables {
    std::array<float, kCurve + 2> c[4];
    Tables() {
        for (int i = 0; i <= kCurve; i++) {
            const double x = i * 2.0 / kCurve - 1;
            c[0][(size_t)i] = (float)(std::tanh(x * 2 + .5) - std::tanh(.5)); c[1][(size_t)i] = (float)std::tanh(x * 3);
            c[2][(size_t)i] = (float)(clampv(x * 4, -1.0, 1.0) * .8 + x * .2); c[3][(size_t)i] = (float)(std::tanh(x * 3 + .35) - std::tanh(.35));
        }
        for (auto& t : c) t[kCurve + 1] = t[kCurve];
    }
};
const Tables& tables() { static const Tables t; return t; }
inline float shaped(const float* c, float x) { const float y = ((x > -1 ? std::min(x, 1.f) : -1.f) + 1) * (kCurve / 2); const int i = (int)y; return c[i] + (y - (float)i) * (c[i + 1] - c[i]); }
void flush(Svf& f) { for (int c = 0; c < 2; c++) { if (std::abs(f.c1[c]) < 1e-18f) f.c1[c] = 0; if (std::abs(f.c2[c]) < 1e-18f) f.c2[c] = 0; } }
bool glide(Smooth& s) { if (s.y == s.t) return false; s.next(); if (std::abs(s.t - s.y) <= 1e-4f * (std::abs(s.t) + .1f)) s.y = s.t; return true; }

/** NaN, infinity and runaway samples become silence, so that they cannot poison the filter states */
void sanitise(float* x, int n) { for (int i = 0; i < n; i++) x[i] = std::abs(x[i]) < 1e6f ? x[i] : 0.f; }

class Exciter final : public Effect {
public:
    explicit Exciter(const ModuleDef& d) : Effect(d), iFreq(p("freq")), iAmt(p("amt")), iDrive(p("drive")), iChar(p("char")), iBass(p("bass")), iBf(p("bf")), iOut(p("out")) { tables(); }
    void prepare(double s) override {
        sr = s; phase = 0; fade.prepare(4 * s); dirty = true;
        for (auto* q : { &freq, &bf }) q->time(.012, s / kCtl);
        for (auto* q : { &gain, &wet, &bass, &out }) q->time(.012, s);
        for (auto* f : { &hp, &hp2, &lp, &bhp, &blp }) f->reset();
        for (int c = 0; c < 2; c++) { for (int k = 0; k < 2; k++) { up[c][k].reset(); down[c][k].reset(); } delay[c].prepare(64); pad[c] = 0; }
        mode = was = (int)v[(size_t)iChar];
        for (size_t i = 0; i < v.size(); i++) setParam((int)i, v[i], true);
    }
    void setParam(int i, float x, bool now) override {
        v[(size_t)i] = x;
        if (i == iFreq) { DryWet::put(freq, x, now); dirty = true; }
        else if (i == iBf) { DryWet::put(bf, x, now); dirty = true; }
        else if (i == iAmt || i == iDrive) { const float dr = v[(size_t)iDrive]; DryWet::put(gain, dbGain(dr), now); DryWet::put(wet, v[(size_t)iAmt] * 1.1f * dbGain(-dr * .55f), now); }
        else if (i == iBass) DryWet::put(bass, x * .45f, now);
        else if (i == iOut) DryWet::put(out, dbGain(x), now);
        else if (i == iChar && now) { mode = was = clampv((int)std::lround(x), 0, 2); fade.stop(); }
    }
    void process(float* l, float* r, int n, const float*, const float*) override {
        sanitise(l, n); sanitise(r, n);
        for (int at = 0; at < n;) {
            if (!phase) control();
            const int m = std::min(n - at, kCtl - phase);
            chunk(l + at, r + at, m); at += m; phase = (phase + m) % kCtl;
        }
    }
    int latency() const override { return kLat; }
private:
    void control() {
        const int c = clampv((int)std::lround(v[(size_t)iChar]), 0, 2);
        if (c != mode && !fade.running()) { was = mode; mode = c; fade.start(); }
        bool moved = dirty; moved |= glide(freq); moved |= glide(bf);
        if (moved) {
            hp.set(Svf::HP, freq.y, 0, 0, sr); hp2.set(Svf::HP, freq.y * 1.1f, 0, 0, sr);
            lp.set(Svf::LP, bf.y, -3, 0, sr); bhp.set(Svf::HP, bf.y * .7f, -3, 0, sr); blp.set(Svf::LP, bf.y * 4, -3, 0, sr); dirty = false;
        }
        for (auto* f : { &hp, &hp2, &lp, &bhp, &blp }) flush(*f);
    }
    void chunk(float* l, float* r, int n) {
        float hl[kCtl], hr[kCtl], g[kCtl]; for (int k = 0; k < n; k++) g[k] = ramp(gain);
        float* hi[2] = { hl, hr }; float* io[2] = { l, r };
        std::copy(l, l + n, hl); std::copy(r, r + n, hr); hp.process(hl, hr, n);
        float w[2][4 * kCtl];
        for (int c = 0; c < 2; c++) { float u[2 * kCtl]; for (int k = 0; k < n; k++) hi[c][k] *= g[k]; up[c][0].up(hi[c], u, n); up[c][1].up(u, w[c], 2 * n); }
        const float* cv = tables().c[mode].data();
        if (fade.running()) {                                          // old and new curve run side by side at the high rate
            const float* ov = tables().c[was].data(); float o[2][4 * kCtl];
            for (int c = 0; c < 2; c++) for (int k = 0; k < 4 * n; k++) { o[c][k] = shaped(ov, w[c][k]); w[c][k] = shaped(cv, w[c][k]); }
            fade.mix(o[0], o[1], w[0], w[1], w[0], w[1], 4 * n);
        } else for (int c = 0; c < 2; c++) for (int k = 0; k < 4 * n; k++) w[c][k] = shaped(cv, w[c][k]);
        for (int c = 0; c < 2; c++) {
            float u[2 * kCtl]; down[c][1].down(w[c], u, 2 * n); for (int k = 0; k < 2 * n; k++) { const float y = u[k]; u[k] = pad[c]; pad[c] = y; } down[c][0].down(u, hi[c], n);
        }
        hp2.process(hl, hr, n);
        float bl[kCtl], br[kCtl]; std::copy(l, l + n, bl); std::copy(r, r + n, br);
        const bool low = bass.y != 0 || bass.t != 0;
        if (low) {
            const float* bs = tables().c[3].data(); lp.process(bl, br, n);
            for (int k = 0; k < n; k++) { bl[k] = shaped(bs, bl[k] * 4); br[k] = shaped(bs, br[k] * 4); }
            bhp.process(bl, br, n); blp.process(bl, br, n);
        } else { lp.reset(); bhp.reset(); blp.reset(); std::fill(bl, bl + n, 0.f); std::fill(br, br + n, 0.f); }
        float* lo[2] = { bl, br };
        for (int k = 0; k < n; k++) {
            const float w = ramp(wet), b = ramp(bass), o = ramp(out);
            // dry signal and bass wait for the oversampled path
            for (int c = 0; c < 2; c++) { delay[c].push(io[c][k] + lo[c][k] * b); io[c][k] = (delay[c].at(kLat) + hi[c][k] * w) * o; }
        }
    }
    const int iFreq, iAmt, iDrive, iChar, iBass, iBf, iOut;
    Smooth freq, bf, gain, wet, bass, out; CrossFade fade; Svf hp, hp2, lp, bhp, blp; Oversampler up[2][2], down[2][2]; Delay delay[2]; float pad[2] = {};
    double sr = 44100; int mode = 1, was = 1, phase = 0; bool dirty = true;
};
} // namespace
std::unique_ptr<Effect> make_fx_exciter(const ModuleDef& d) { return std::make_unique<Exciter>(d); }
} // namespace tk
