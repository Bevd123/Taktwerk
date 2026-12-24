// Tempo delay with stereo / ping-pong / mono routing, saturation and filters in the loop. Port of 'delay' in js/audio/effects/space.js.
#include "tk/api.h"
#include "tk/fxlfo.h"

namespace tk {
namespace {
/** WaveShaper curve tanh(3x), 2049 points, input clamped to -1..1, linear interpolation */
struct Saturator {
    float t[2050];
    Saturator() { for (int i = 0; i < 2049; i++) t[i] = (float)std::tanh((i / 1024.0 - 1) * 3); t[2049] = t[2048]; }
    float operator()(float x) const { const float y = ((x > -1 ? std::min(x, 1.f) : -1) + 1) * 1024; const int i = (int)y; return t[i] + (y - (float)i) * (t[i + 1] - t[i]); }
};
const Saturator& saturator() { static const Saturator s; return s; }

class TempoDelay final : public Effect {
    const int iMode = p("mode"), iSync = p("sync"), iDiv = p("div"), iTime = p("time"), iFb = p("fb"), iOff = p("off"), iLc = p("lc"), iHc = p("hc"), iMod = p("mod"), iRate = p("mrate"), iDrive = p("drive"), iDry = p("dry"), iWet = p("wet");
    static constexpr int kGrid = 32;
    Delay line[2]; Svf hp, lp; DryWet mix;
    Glide time[2], in[4], back[4], pre, post, amp, rate, lc, hc;          // in/back: ll, rl, rr, lr
    double sr = 44100, bpm = 120, phase = 0; int count = 0; bool started = false;

    double echo() const { return clampv(v[(size_t)iSync] > .5f ? rateBeats(v[(size_t)iDiv]) * 60 / bpm : (double)v[(size_t)iTime], .001, 8.0); }
    void update(bool now) {
        const double x = echo(), off = v[(size_t)iOff], b = v[(size_t)iFb] * .98, drive = v[(size_t)iDrive], mod = v[(size_t)iMod], mr = v[(size_t)iRate];
        const int q = (int)std::lround(v[(size_t)iMode]);
        time[0].set(clampv(x * (1 + std::max(0.0, -off)), .001, 8.9), now); time[1].set(clampv(x * (1 + std::max(0.0, off)), .001, 8.9), now);
        const double gi[4] = { q == 0 ? 1 : q == 1 ? .7 : .5, q == 0 ? 0 : q == 1 ? .7 : .5, q == 0 ? 1 : q == 1 ? 0 : .5, q == 2 ? .5 : 0 };
        const double gf[4] = { q == 1 ? 0 : b, q == 1 ? b : 0, q == 1 ? 0 : b, q == 1 ? b : 0 };
        for (int i = 0; i < 4; i++) { in[i].set(gi[i], now); back[i].set(gf[i], now); }
        pre.set(std::pow(10, drive / 20) / 3, now); post.set(std::pow(10, -drive * .8 / 20), now);
        amp.set(mod * mod * .004 / std::max(.3, mr), now); rate.set(mr, now);
        lc.set(v[(size_t)iLc], now); hc.set(v[(size_t)iHc], now); mix.setDry(v[(size_t)iDry], now); mix.setWet(v[(size_t)iWet], now);
        if (now) count = 0;
    }
public:
    using Effect::Effect;
    void prepare(double rate_) override {
        sr = rate_; saturator(); lfoValue(0, 0); for (auto& d : line) d.prepare((int)(9 * sr) + 4); hp.reset(); lp.reset(); mix.prepare(sr); phase = 0; count = 0; started = false;
        for (auto& g : time) g.time(.05, sr); for (auto& g : in) g.time(.012, sr); for (auto& g : back) g.time(.012, sr);
        for (auto* g : { &pre, &post, &amp, &rate }) g->time(.012, sr); lc.time(.012, sr / kGrid); hc.time(.012, sr / kGrid); update(true);
    }
    void setParam(int i, float x, bool now) override { v[(size_t)i] = x; update(now || !started); }
    void setTempo(double b) override { if (b == bpm) return; bpm = b; if (v[(size_t)iSync] > .5f) update(!started); }
    void process(float* l, float* r, int n, const float*, const float*) override {
        const NoDenormals nd; scrub(l, r, n); started = true; const Saturator& sat = saturator(); const double least = kMaxBlock;   // a feedback cycle in WebAudio delays at least one render quantum
        float wl[kMaxBlock], wr[kMaxBlock];
        for (int i = 0; i < n; i++) {
            if (count == 0) { hp.set(Svf::HP, (float)lc.next(), -3, 0, sr); lp.set(Svf::LP, (float)hc.next(), -3, 0, sr); count = kGrid; }
            count--;
            const double m = amp.next() * lfoValue(0, phase); phase += rate.next() / sr; if (phase >= 1) phase -= 1;
            const float a = (float)pre.next(), b = (float)post.next(); float o[2];
            for (int c = 0; c < 2; c++) {
                const double d = clampv((time[c].next() + (c ? -m : m)) * sr, least, 9 * sr) - 1; const int k = (int)d; const float f = (float)(d - k);
                const float y = line[c].at(k) * (1 - f) + line[c].at(k + 1) * f;
                o[c] = lp.tick(hp.tick(sat(y * a) * b, c), c);
            }
            const float x = l[i], y = r[i], gll = (float)in[0].next(), grl = (float)in[1].next(), grr = (float)in[2].next(), glr = (float)in[3].next();
            const float fll = (float)back[0].next(), frl = (float)back[1].next(), frr = (float)back[2].next(), flr = (float)back[3].next();
            line[0].push(gll * x + grl * y + fll * o[0] + frl * o[1]); line[1].push(grr * y + glr * x + frr * o[1] + flr * o[0]);
            wl[i] = o[0]; wr[i] = o[1];
        }
        mix.process(l, r, wl, wr, n);
    }
    double tail() const override {
        // small signal gain per echo: feedback times what the saturator adds (10^(drive/20) in, 10^(-.8 drive/20) out)
        const double g = v[(size_t)iFb] * .98 * std::pow(10, .2 * v[(size_t)iDrive] / 20), t = echo() * (1 + std::abs(v[(size_t)iOff]));
        if (g >= .999) return 1e9;                                      // oscillates by itself
        return g < .001 ? t + .5 : t * (1 + std::log(.001) / std::log(g)) + .5;
    }
};
}
std::unique_ptr<Effect> make_fx_delay(const ModuleDef& d) { return std::make_unique<TempoDelay>(d); }
}
