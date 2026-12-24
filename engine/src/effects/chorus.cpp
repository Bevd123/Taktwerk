// Chorus: up to four modulated voices per channel. Port of 'chorus' in js/audio/effects/mod.js.
#include "tk/api.h"
#include "tk/fxlfo.h"

namespace tk {
namespace {
class Chorus final : public Effect {
    const int iRate = p("rate"), iDepth = p("depth"), iDly = p("dly"), iVoices = p("voices"), iWidth = p("width"), iFb = p("fb"), iLc = p("lc"), iMix = p("mix");
    static constexpr int kGrid = 32;
    Delay line[4][2]; Svf hp; FxLfo lfo; DryWet mix; Glide base[4], level[4], mod, fb, side, lc;
    double sr = 44100; int count = 0; bool started = false;

    void update(bool now) {
        const double depth = v[(size_t)iDepth], rate = v[(size_t)iRate], dly = v[(size_t)iDly]; const int voices = (int)std::lround(v[(size_t)iVoices]);
        mod.set(std::min(depth * depth * .012 / std::max(.35, std::sqrt(rate * 1.6)), dly * .85), now);
        for (int i = 0; i < 4; i++) { base[i].set(dly * (1 + i * .23), now); level[i].set(i < voices ? 1 / std::sqrt((double)voices) : 0, now); }
        lfo.setFreq(rate, now); fb.set(v[(size_t)iFb] * .8, now); side.set((1 + v[(size_t)iWidth] * 1.2) / 2, now); lc.set(v[(size_t)iLc], now); mix.mix(v[(size_t)iMix], now);
        if (now) count = 0;
    }
public:
    using Effect::Effect;
    void prepare(double rate) override {
        sr = rate; for (auto& voice : line) for (auto& d : voice) d.prepare((int)(.1 * sr) + 4); hp.reset(); mix.prepare(sr); count = 0; started = false;
        for (int i = 0; i < 4; i++) { base[i].time(.05, sr); level[i].time(.012, sr); lfo.setOffset(i, .25f * (float)i); }
        mod.time(.012, sr); fb.time(.012, sr); side.time(.012, sr); lc.time(.012, sr / kGrid); update(true); lfo.prepare(sr, 40);
    }
    void setParam(int i, float x, bool now) override { v[(size_t)i] = x; update(now || !started); }
    void process(float* l, float* r, int n, const float*, const float*) override {
        const NoDenormals nd; scrub(l, r, n); started = true; const double least = kMaxBlock, most = .1 * sr;   // the voices sit in a feedback cycle: WebAudio delays at least 128 frames
        float m[4][kMaxBlock], wl[kMaxBlock], wr[kMaxBlock]; float* mp[4] = { m[0], m[1], m[2], m[3] }; lfo.process(mp, 4, n);
        for (int i = 0; i < n; i++) {
            if (count == 0) { hp.set(Svf::HP, (float)lc.next(), -3, 0, sr); count = kGrid; }
            count--;
            const float in[2] = { hp.tick(l[i], 0), hp.tick(r[i], 1) }; const double a = mod.next(); const float f = (float)fb.next(); float o[2] = {};
            for (int voice = 0; voice < 4; voice++) {
                const double t = base[voice].next(); const float g = (float)level[voice].next();
                for (int c = 0; c < 2; c++) {
                    Delay& d = line[voice][c]; const double x = clampv((t + a * m[((voice * 5 >> 1) + c) % 4][i]) * sr, least, most) - 1;
                    const float y = d.lin((float)x); d.push(in[c] + f * y); o[c] += g * y;
                }
            }
            const float s = (float)side.next(), q = 1 - s; wl[i] = s * o[0] + q * o[1]; wr[i] = q * o[0] + s * o[1];
        }
        mix.process(l, r, wl, wr, n);
    }
    double tail() const override {
        const double fb = v[(size_t)iFb] * .8, dly = v[(size_t)iDly], d = clampv(dly * (1 + 3 * .23) + std::min(.012 / .35, dly * .85), kMaxBlock / sr, .1);
        return std::min(60.0, d * (1 + (fb > .001 ? std::log(1e-4) / std::log(fb) : 0)) + .1);
    }
};
}
std::unique_ptr<Effect> make_fx_chorus(const ModuleDef& d) { return std::make_unique<Chorus>(d); }
}
