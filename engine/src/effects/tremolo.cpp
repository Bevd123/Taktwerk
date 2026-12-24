// Tremolo / auto-pan. Port of 'tremolo' in effects/mod.js.
#include "tk/fxlfo.h"
#include "tk/api.h"
namespace tk {
namespace {
constexpr int kCtl = 16;

/** NaN, infinity and runaway samples become silence, so that they cannot poison the filter states */
void sanitise(float* x, int n) { for (int i = 0; i < n; i++) x[i] = std::abs(x[i]) < 1e6f ? x[i] : 0.f; }

class Tremolo final : public Effect {
public:
    explicit Tremolo(const ModuleDef& d) : Effect(d), iDepth(p("depth")), iPhase(p("phase")), iShape(p("shape")), iSync(p("sync")), iRate(p("rate")), iDiv(p("div")), iSm(p("sm")) {}
    void prepare(double s) override {
        sr = s; phase = 0; fresh = true; depth.time(.012, s); offset.time(.012, s / kCtl);
        for (size_t i = 0; i < v.size(); i++) setParam((int)i, v[i], true);
        lfo.prepare(s, 300 * std::pow(.02, v[(size_t)iSm]));
    }
    void setTempo(double b) override { bpm = b; if (v[(size_t)iSync] > .5f) lfo.setFreq(syncHz(bpm, v[(size_t)iDiv]), fresh); }
    void transport(bool playing, double tick) override { if (playing && v[(size_t)iSync] > .5f) lfo.lock(tick, v[(size_t)iDiv]); }
    void setParam(int i, float x, bool now) override {
        v[(size_t)i] = x;
        if (i == iDepth) DryWet::put(depth, x, now);
        else if (i == iPhase) { DryWet::put(offset, x / 360, now); if (now) lfo.setOffset(1, offset.y); }
        else if (i == iShape) lfo.setShape((int)std::lround(x));
        else if (i == iSm) lfo.setSmoothing(300 * std::pow(.02f, x));
        else if (i == iSync || i == iRate || i == iDiv) lfo.setFreq(v[(size_t)iSync] > .5f ? syncHz(bpm, v[(size_t)iDiv]) : v[(size_t)iRate], now);
    }
    void process(float* l, float* r, int n, const float*, const float*) override {
        sanitise(l, n); sanitise(r, n); fresh = false;
        for (int at = 0; at < n;) {
            if (!phase && offset.y != offset.t) { offset.next(); if (std::abs(offset.t - offset.y) < 1e-4f) offset.y = offset.t; lfo.setOffset(1, offset.y); }
            const int m = std::min(n - at, kCtl - phase);
            float a[kCtl], b[kCtl]; float* o[2] = { a, b }; lfo.process(o, 2, m);
            for (int k = 0; k < m; k++) { const float h = ramp(depth) * .5f; l[at + k] *= 1 - h + h * a[k]; r[at + k] *= 1 - h + h * b[k]; }
            at += m; phase = (phase + m) % kCtl;
        }
    }
private:
    const int iDepth, iPhase, iShape, iSync, iRate, iDiv, iSm;
    Smooth depth, offset; FxLfo lfo; double sr = 44100, bpm = 120; int phase = 0; bool fresh = true;
};
} // namespace
std::unique_ptr<Effect> make_fx_tremolo(const ModuleDef& d) { return std::make_unique<Tremolo>(d); }
} // namespace tk
