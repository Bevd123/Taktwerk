// Phaser: 2..12 first order all-passes with feedback. Port of 'phaser' (mod.js) and the worklet 'tk-phase'.
#include "tk/api.h"
#include "tk/crossfade.h"
#include "tk/fxlfo.h"

namespace tk {
namespace {
class Phaser final : public Effect {
    static constexpr int kStages = 12;
    const int iFreq = p("freq"), iDepth = p("depth"), iFb = p("fb"), iStages = p("stages"), iSpread = p("spread"), iShape = p("shape"), iSync = p("sync"), iRate = p("rate"), iDiv = p("div"), iMix = p("mix"), iOut = p("out");
    FxLfo lfo; DryWet mix; Glide base, mod, fb, comp, gain; double sr = 44100, bpm = 120; bool started = false;
    float z[2][kStages] = {}, last[2] = {}, a[2] = {}; CrossFade blend; int count = 0, stages = 6, from = 6, want = 6;

    void update(bool now) {
        const double f = v[(size_t)iFb];
        base.set(std::log2(v[(size_t)iFreq] / 1000.0), now); mod.set(v[(size_t)iDepth] * 2.4, now);
        fb.set(f * .92, now); comp.set(std::sqrt(1 - f * f * .8), now); gain.set(dbGain(v[(size_t)iOut]), now); mix.mix(v[(size_t)iMix], now);
        want = clampv((int)std::lround(v[(size_t)iStages] / 2) * 2, 2, kStages); if (now) { stages = from = want; blend.stop(); }
        lfo.setOffset(1, v[(size_t)iSpread] / 2); lfo.setShape((int)std::lround(v[(size_t)iShape]));
        lfo.setFreq(v[(size_t)iSync] > .5f ? syncHz(bpm, v[(size_t)iDiv]) : (double)v[(size_t)iRate], now);
    }
public:
    using Effect::Effect;
    void prepare(double rate) override {
        sr = rate; mix.prepare(sr); for (auto* g : { &base, &mod, &fb, &comp, &gain }) g->time(.012, sr); blend.prepare(sr);
        for (auto& q : z) std::fill(q, q + kStages, 0.f); last[0] = last[1] = 0; count = 0; started = false; update(true); lfo.prepare(sr, 90);
    }
    void setParam(int i, float x, bool now) override { v[(size_t)i] = x; update(now || !started); }
    void setTempo(double b) override { if (b == bpm) return; bpm = b; if (v[(size_t)iSync] > .5f) update(!started); }
    void transport(bool playing, double tick) override { if (playing && v[(size_t)iSync] > .5f) lfo.lock(tick, v[(size_t)iDiv]); }
    void process(float* l, float* r, int n, const float*, const float*) override {
        const NoDenormals nd; scrub(l, r, n); started = true;
        float ml[kMaxBlock], mr[kMaxBlock], wl[kMaxBlock], wr[kMaxBlock]; float* mp[2] = { ml, mr }; lfo.process(mp, 2, n);
        float* io[2] = { l, r }; float* wet[2] = { wl, wr };
        for (int i = 0; i < n; i++) {
            const double b = base.next(), m = mod.next(); const float f = (float)fb.next(), g = (float)comp.next();
            // a new stage count is crossfaded between the two taps of the chain; new stages fill during the warm-up
            if (!blend.running() && want != stages) { from = stages; stages = want; blend.start(); for (auto& q : z) for (int s = from; s < stages; s++) q[s] = 0; }
            const bool fade = blend.running(); const int top = fade ? std::max(from, stages) : stages;
            if (count == 0) for (int c = 0; c < 2; c++) { const float hz = std::min((float)sr * .45f, 1000 * std::exp2((float)(b + m * mp[c][i]))), t = std::tan(kPi * hz / (float)sr); a[c] = (t - 1) / (t + 1); }
            count = (count + 1) & 7;
            float out[2], old[2] = {};
            for (int c = 0; c < 2; c++) {
                float x = io[c][i] + last[c] * f; if (x > 2 || x < -2) x = std::tanh(x / 2) * 2;
                out[c] = x;
                for (int s = 0; s < top; s++) { const float y = a[c] * x + z[c][s]; z[c][s] = x - a[c] * y; x = y; if (s == stages - 1) out[c] = x; if (fade && s == from - 1) old[c] = x; }
            }
            float loop[2] = { out[0], out[1] };
            // the output keeps its power; the feedback gets weights that add up to one, or the loop could grow during the fade
            if (fade) { float wa, wb; blend.step(old[0], old[1], out[0], out[1], wa, wb); for (int c = 0; c < 2; c++) { loop[c] = (wa * old[c] + wb * out[c]) / (wa + wb); out[c] = wa * old[c] + wb * out[c]; } }
            for (int c = 0; c < 2; c++) {
                float x = out[c]; if (!std::isfinite(x)) { x = loop[c] = 0; std::fill(z[c], z[c] + kStages, 0.f); }
                last[c] = loop[c]; wet[c][i] = x * g;
            }
        }
        mix.process(l, r, wl, wr, n);
        for (int i = 0; i < n; i++) { const float g = (float)gain.next(); l[i] *= g; r[i] *= g; }
    }
    double tail() const override {
        // one pass is delayed by the group delay of the all-pass chain at the lowest frequency of the sweep
        const double fb = std::abs(v[(size_t)iFb]) * .92, lowest = v[(size_t)iFreq] * std::exp2(-2.4 * v[(size_t)iDepth]), d = want / (3.141592653589793 * lowest);
        return std::min(60.0, d * (1 + (fb > .001 ? std::log(1e-4) / std::log(fb) : 0)) + .2);
    }
};
}
std::unique_ptr<Effect> make_fx_phaser(const ModuleDef& d) { return std::make_unique<Phaser>(d); }
}
