// Ring modulator / AM with a swept carrier. Port of 'ring' in effects/mod.js.
#include "tk/crossfade.h"
#include "tk/fxlfo.h"
#include "tk/api.h"
namespace tk {
namespace {
constexpr int kCtl = 16;
constexpr int kWave[4] = { 0, 1, 3, 2 };            // sine, triangle, square, saw in stdWave() numbering

/** NaN, infinity and runaway samples become silence, so that they cannot poison the filter states */
void sanitise(float* x, int n) { for (int i = 0; i < n; i++) x[i] = std::abs(x[i]) < 1e6f ? x[i] : 0.f; }

class Ring final : public Effect {
public:
    explicit Ring(const ModuleDef& d) : Effect(d), iFreq(p("freq")), iWave(p("wave")), iAm(p("am")), iAmt(p("amt")), iRate(p("lrate")), iMix(p("mix")), iOut(p("out")) { stdWave(0); }
    void prepare(double s) override {
        sr = s; phase = 0; ph = lfoPh = 0; fade.prepare(s);
        for (auto* q : { &freq, &amt, &rate }) q->time(.012, s / kCtl);
        for (auto* q : { &depth, &base, &out }) q->time(.012, s);
        mix.prepare(s); wave = was = (int)v[(size_t)iWave];
        for (size_t i = 0; i < v.size(); i++) setParam((int)i, v[i], true);
        fresh = true;
    }
    void setParam(int i, float x, bool now) override {
        v[(size_t)i] = x;
        if (i == iFreq) DryWet::put(freq, x, now); else if (i == iAmt) DryWet::put(amt, x * 100, now); else if (i == iRate) DryWet::put(rate, x, now);
        else if (i == iAm) { DryWet::put(depth, 1.35f - x * .85f, now); DryWet::put(base, x * .5f, now); }
        else if (i == iMix) mix.mix(x, now);
        else if (i == iOut) DryWet::put(out, dbGain(x), now);
        else if (i == iWave && now) { wave = was = clampv((int)std::lround(x), 0, 3); fade.stop(); }
    }
    void process(float* l, float* r, int n, const float*, const float*) override {
        sanitise(l, n); sanitise(r, n);
        for (int at = 0; at < n;) {
            if (!phase) control();
            const int m = std::min(n - at, kCtl - phase);
            float wl[kCtl], wr[kCtl];
            for (int k = 0; k < m; k++) {
                float at1 = (float)ph; if (at1 >= 1) at1 = 0;            // the conversion can round up to 1
                float car = Wave::read(tab, at1);
                if (fade.running()) { const float old = Wave::read(oldTab, at1); float a, b; fade.step(old, old, car, car, a, b); car = a * old + b * car; }
                const float g = ramp(base) + car * ramp(depth);
                wl[k] = l[at + k] * g; wr[k] = r[at + k] * g;
                ph += inc; inc += dInc; ph -= std::floor(ph);
            }
            mix.process(l + at, r + at, wl, wr, m);
            for (int k = at; k < at + m; k++) { const float g = ramp(out); l[k] *= g; r[k] *= g; }
            at += m; phase = (phase + m) % kCtl;
        }
    }
private:
    double freqNow() const { return freq.y * std::exp2(amt.y * std::sin(k2Pi * (float)lfoPh) / 1200.f); }
    void control() {
        const int w = clampv((int)std::lround(v[(size_t)iWave]), 0, 3);
        if (w != wave && !fade.running()) { was = wave; wave = w; fade.start(); }
        for (auto* s : { &freq, &amt, &rate }) if (s->y != s->t) { s->next(); if (std::abs(s->t - s->y) <= 1e-4f * (std::abs(s->t) + .1f)) s->y = s->t; }
        if (fresh) { inc = freqNow() / sr; fresh = false; }          // parameters loaded after prepare() apply at once
        // the increment glides linearly to the value at the end of this control period
        lfoPh += rate.y * kCtl / sr; lfoPh -= std::floor(lfoPh);
        const double target = freqNow() / sr; dInc = (target - inc) / kCtl;
        tab = stdWave(kWave[wave]).tab((float)(target * sr), sr); oldTab = stdWave(kWave[was]).tab((float)(target * sr), sr);
    }
    const int iFreq, iWave, iAm, iAmt, iRate, iMix, iOut;
    Smooth freq, amt, rate, depth, base, out; CrossFade fade; DryWet mix; Wave::Tab tab {}, oldTab {};
    double sr = 44100, ph = 0, lfoPh = 0, inc = 0, dInc = 0; int wave = 0, was = 0, phase = 0; bool fresh = true;
};
} // namespace
std::unique_ptr<Effect> make_fx_ring(const ModuleDef& d) { return std::make_unique<Ring>(d); }
} // namespace tk
