// Gain utility: level, balance, polarity, channel routing and DC filter. All of it is one gliding 2x2 matrix.
#include "tk/dynamics.h"

namespace tk {
namespace {
class Gain : public Effect {
public:
    explicit Gain(const ModuleDef& d) : Effect(d), iGain(p("gain")), iPan(p("pan")), iMode(p("mode")), iInv(p("inv")), iDc(p("dc")) { prepare(44100); }
    void prepare(double sampleRate) override {
        for (auto& g : m) g.time(sampleRate);
        dc.time(sampleRate); hp.reset(); hp.set(Svf::HP, 5, -3, 0, sampleRate); apply(true);
    }
    void setParam(int i, float x, bool immediate) override { v[(size_t)i] = x; apply(immediate); }
    double tail() const override { return .2; }

    void process(float* l, float* r, int n, const float*, const float*) override {
        sanitise(l, n); sanitise(r, n);
        for (int i = 0; i < n; i++) {
            const float w = dc.next(), fl = hp.tick(l[i], 0), fr = hp.tick(r[i], 1);      // filter stays warm while off
            const float a = l[i] + w * (fl - l[i]), b = r[i] + w * (fr - r[i]);
            const float ll = m[0].next(), lr = m[1].next(), rl = m[2].next(), rr = m[3].next();
            l[i] = ll * a + lr * b; r[i] = rl * a + rr * b;
        }
        flushTiny(hp);
    }
private:
    void apply(bool immediate) {
        static constexpr float MM[6][4] = { { 1, 0, 0, 1 }, { .5f, .5f, .5f, .5f }, { 1, 0, 1, 0 }, { 0, 1, 0, 1 }, { 0, 1, 1, 0 }, { .5f, -.5f, -.5f, .5f } };
        const float g = dbGain(v[(size_t)iGain]), pan = v[(size_t)iPan];
        const int mode = clampv((int)std::lround(v[(size_t)iMode]), 0, 5), inv = (int)std::lround(v[(size_t)iInv]);
        const float l = g * std::min(1.f, 1 - pan) * (inv & 1 ? -1.f : 1.f), r = g * std::min(1.f, 1 + pan) * (inv & 2 ? -1.f : 1.f);
        for (int i = 0; i < 4; i++) m[i].set(MM[mode][i] * (i < 2 ? l : r), immediate);
        dc.set(v[(size_t)iDc] > .5f ? 1.f : 0.f, immediate);
    }
    const int iGain, iPan, iMode, iInv, iDc;
    Glide m[4], dc; Svf hp;
};
}
std::unique_ptr<Effect> make_fx_gain(const ModuleDef& d) { return std::make_unique<Gain>(d); }
} // namespace tk
