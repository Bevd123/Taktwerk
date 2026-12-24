// Flanger: short modulated delay with feedback. Port of 'flanger' (mod.js) and the worklet 'tk-flange'.
#include "tk/api.h"
#include "tk/fxlfo.h"

namespace tk {
namespace {
class Flanger final : public Effect {
    const int iDly = p("dly"), iDepth = p("depth"), iFb = p("fb"), iSpread = p("spread"), iShape = p("shape"), iSync = p("sync"), iRate = p("rate"), iDiv = p("div"), iMix = p("mix"), iOut = p("out");
    Delay line[2]; FxLfo lfo; DryWet mix; Glide base, mod, fb, comp, gain; double sr = 44100, bpm = 120; bool started = false;

    void update(bool now) {
        const double dly = v[(size_t)iDly], depth = v[(size_t)iDepth], f = v[(size_t)iFb], hi = dly * (1 + 5 * depth);
        base.set((dly * .5 + hi) / 2 + .0001, now); mod.set((hi - dly * .5) / 2 * depth, now);
        fb.set(f, now); comp.set(std::sqrt(1 - f * f * .85), now); gain.set(dbGain(v[(size_t)iOut]), now); mix.mix(v[(size_t)iMix], now);
        lfo.setOffset(1, v[(size_t)iSpread] / 2); lfo.setShape((int)std::lround(v[(size_t)iShape]));
        lfo.setFreq(v[(size_t)iSync] > .5f ? syncHz(bpm, v[(size_t)iDiv]) : (double)v[(size_t)iRate], now);
    }
public:
    using Effect::Effect;
    void prepare(double rate) override {
        sr = rate; for (auto& d : line) d.prepare(8192); mix.prepare(sr); for (auto* g : { &base, &mod, &fb, &comp, &gain }) g->time(.012, sr); started = false; update(true); lfo.prepare(sr, 90);
    }
    void setParam(int i, float x, bool now) override { v[(size_t)i] = x; update(now || !started); }
    void setTempo(double b) override { if (b == bpm) return; bpm = b; if (v[(size_t)iSync] > .5f) update(!started); }
    void transport(bool playing, double tick) override { if (playing && v[(size_t)iSync] > .5f) lfo.lock(tick, v[(size_t)iDiv]); }
    void process(float* l, float* r, int n, const float*, const float*) override {
        const NoDenormals nd; scrub(l, r, n); started = true;
        float ml[kMaxBlock], mr[kMaxBlock], wl[kMaxBlock], wr[kMaxBlock]; float* mp[2] = { ml, mr }; lfo.process(mp, 2, n);
        float* io[2] = { l, r }; float* wet[2] = { wl, wr };
        for (int i = 0; i < n; i++) {
            const double b = base.next(), a = mod.next(); const float f = (float)fb.next(), g = (float)comp.next();
            for (int c = 0; c < 2; c++) {
                const double d = clampv((b + a * mp[c][i]) * sr, 1.0, 8000.0);
                const float y = line[c].lin((float)(d - 1)); float x = io[c][i] + y * f;
                if (x > 1.5f || x < -1.5f) x = std::tanh(x / 1.5f) * 1.5f;
                line[c].push(x); wet[c][i] = y * g;
            }
        }
        mix.process(l, r, wl, wr, n);
        for (int i = 0; i < n; i++) { const float g = (float)gain.next(); l[i] *= g; r[i] *= g; }
    }
    double tail() const override {
        // passes through the loop until it is 80 dB down, at the longest delay the sweep reaches
        const double fb = std::abs(v[(size_t)iFb]), d = std::min(v[(size_t)iDly] * (1 + 5.0 * v[(size_t)iDepth]) + .0001, 8000 / sr);
        return std::min(60.0, d * (1 + (fb > .001 ? std::log(1e-4) / std::log(fb) : 0)) + .1);
    }
};
}
std::unique_ptr<Effect> make_fx_flanger(const ModuleDef& d) { return std::make_unique<Flanger>(d); }
}
