// Bit depth and sample rate reduction. Port of 'crusher' in effects/drive.js and the 'tk-crush' worklet.
#include "tk/fxlfo.h"
#include "tk/api.h"
namespace tk {
namespace {
constexpr int kCtl = 16;

/** NaN, infinity and runaway samples become silence, so that they cannot poison the filter states */
void sanitise(float* x, int n) { for (int i = 0; i < n; i++) x[i] = std::abs(x[i]) < 1e6f ? x[i] : 0.f; }

class Crusher final : public Effect {
public:
    explicit Crusher(const ModuleDef& d) : Effect(d), iBits(p("bits")), iRate(p("rate")), iJit(p("jit")), iDrive(p("drive")), iTone(p("tone")), iMix(p("mix")), iOut(p("out")) {}
    void prepare(double s) override {
        sr = s; phase = 0; dirty = true; acc = next = 1; held[0] = held[1] = 0; rng = Rng(7); lp.reset();
        for (auto* q : { &bits, &rate, &jit, &tone }) q->time(.012, s / kCtl);
        for (auto* q : { &drive, &wet, &dry }) q->time(.012, s);
        for (size_t i = 0; i < v.size(); i++) setParam((int)i, v[i], true);
    }
    void setParam(int i, float x, bool now) override {
        v[(size_t)i] = x;
        if (i == iBits) DryWet::put(bits, x, now); else if (i == iRate) DryWet::put(rate, x, now); else if (i == iJit) DryWet::put(jit, x, now); else if (i == iTone) DryWet::put(tone, x, now);
        else if (i == iDrive || i == iMix || i == iOut) {
            const float dr = v[(size_t)iDrive], o = dbGain(v[(size_t)iOut]), m = v[(size_t)iMix];
            DryWet::put(drive, dbGain(dr), now); DryWet::put(wet, m * o * dbGain(-dr * .7f), now); DryWet::put(dry, (1 - m) * o, now);
        }
        dirty = true;
    }
    void process(float* l, float* r, int n, const float*, const float*) override {
        sanitise(l, n); sanitise(r, n);
        for (int at = 0; at < n;) {
            if (!phase) control();
            const int m = std::min(n - at, kCtl - phase);
            float wl[kCtl], wr[kCtl];
            for (int k = 0; k < m; k++) {
                const float g = ramp(drive);
                acc += step; if (acc >= next) {
                    acc -= next; if (acc > 1) acc = 0;
                    next = jitter > 0 ? 1 + jitter * ((float)rng.next() - .5f) * 1.6f : 1.f;
                    held[0] = std::floor(l[at + k] * g * q + .5f) / q; held[1] = std::floor(r[at + k] * g * q + .5f) / q;
                }
                wl[k] = held[0]; wr[k] = held[1];
            }
            lp.process(wl, wr, m);
            for (int k = 0; k < m; k++) { const float w = ramp(wet), d = ramp(dry); l[at + k] = l[at + k] * d + wl[k] * w; r[at + k] = r[at + k] * d + wr[k] * w; }
            at += m; phase = (phase + m) % kCtl;
        }
    }
private:
    void control() {
        for (int c = 0; c < 2; c++) { if (std::abs(lp.c1[c]) < 1e-18f) lp.c1[c] = 0; if (std::abs(lp.c2[c]) < 1e-18f) lp.c2[c] = 0; }
        bool moved = dirty;
        for (auto* s : { &bits, &rate, &jit, &tone }) if (s->y != s->t) { s->next(); if (std::abs(s->t - s->y) <= 1e-4f * (std::abs(s->t) + .1f)) s->y = s->t; moved = true; }
        if (!moved) return;
        q = std::exp2(bits.y - 1); step = std::min(1.f, rate.y / (float)sr); jitter = jit.y; lp.set(Svf::LP, tone.y, -3, 0, sr); dirty = false;
    }
    const int iBits, iRate, iJit, iDrive, iTone, iMix, iOut;
    Smooth bits, rate, jit, tone, drive, wet, dry; Svf lp; Rng rng { 7 };
    double sr = 44100; float acc = 1, next = 1, held[2] = {}, q = 128, step = .25f, jitter = 0; int phase = 0; bool dirty = true;
};
} // namespace
std::unique_ptr<Effect> make_fx_crusher(const ModuleDef& d) { return std::make_unique<Crusher>(d); }
} // namespace tk
