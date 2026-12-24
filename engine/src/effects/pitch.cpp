// Granular delay-line pitch shifter with a feedback cascade. Port of 'pitch' in effects/mod.js.
#include "tk/fxlfo.h"
#include "tk/api.h"
#include <array>
namespace tk {
namespace {
constexpr int kCtl = 16, kCurve = 1024;

/** soft limiter in the feedback path: tanh(2x)/2 over -1..1 */
struct Curve { std::array<float, kCurve + 2> t; Curve() { for (int i = 0; i <= kCurve; i++) t[(size_t)i] = (float)(std::tanh((i * 2.0 / kCurve - 1) * 2) / 2); t[kCurve + 1] = t[kCurve]; } };
const Curve& curve() { static const Curve c; return c; }
inline float shaped(const float* c, float x) { const float y = ((x > -1 ? std::min(x, 1.f) : -1.f) + 1) * (kCurve / 2); const int i = (int)y; return c[i] + (y - (float)i) * (c[i + 1] - c[i]); }

/** one channel: grain rate, delay sweep depth (seconds, signed) and the two grain phases */
struct Side { Smooth rate, sweep; double ph = 0; Delay grain, echo; };

/** NaN, infinity and runaway samples become silence, so that they cannot poison the filter states */
void sanitise(float* x, int n) { for (int i = 0; i < n; i++) x[i] = std::abs(x[i]) < 1e6f ? x[i] : 0.f; }

class Pitch final : public Effect {
public:
    explicit Pitch(const ModuleDef& d) : Effect(d), iSemi(p("semi")), iFine(p("fine")), iDet(p("det")), iWin(p("win")), iFb(p("fb")), iDly(p("dly")), iHc(p("hc")), iMix(p("mix")) { curve(); }
    void prepare(double s) override {
        sr = s; phase = 0; lfoValue(0, 0); dirty = true; mid.time(.012, s); fb.time(.012, s); dly.time(.05, s); hc.time(.012, s / kCtl); mix.prepare(s);
        lp.reset();
        for (auto& c : ch) { c.rate.time(.012, s); c.sweep.time(.012, s); c.ph = 0; c.grain.prepare((int)(.4 * s)); c.echo.prepare((int)(.6 * s)); }
        for (size_t i = 0; i < v.size(); i++) setParam((int)i, v[i], true);
    }
    void setParam(int i, float x, bool now) override {
        v[(size_t)i] = x;
        if (i == iSemi || i == iFine || i == iDet || i == iWin) {
            const float win = v[(size_t)iWin]; DryWet::put(mid, win / 2 + .003f, now);
            for (int c = 0; c < 2; c++) {
                const float ct = v[(size_t)iSemi] * 100 + v[(size_t)iFine] + (c ? 1.f : -1.f) * v[(size_t)iDet], ratio = tk::cents(ct);
                DryWet::put(ch[c].sweep, std::abs(ct) < .5f ? 0.f : ratio > 1 ? -win : win, now);
                DryWet::put(ch[c].rate, std::max(std::abs(ratio - 1) / win, .0001f), now);
            }
        } else if (i == iFb) DryWet::put(fb, x, now); else if (i == iDly) DryWet::put(dly, x + .003f, now); else if (i == iHc) { DryWet::put(hc, x, now); dirty = true; } else if (i == iMix) mix.mix(x, now);
    }
    void process(float* l, float* r, int n, const float*, const float*) override {
        sanitise(l, n); sanitise(r, n);
        const float* cv = curve().t.data(); const float fs = (float)sr;
        for (int at = 0; at < n;) {
            if (!phase) control();
            const int m = std::min(n - at, kCtl - phase);
            float wl[kCtl], wr[kCtl]; float* w[2] = { wl, wr }; float* io[2] = { l + at, r + at };
            for (int k = 0; k < m; k++) {
                const float base = ramp(mid), g = ramp(fb), echo = ramp(dly) * fs - 1;
                for (int c = 0; c < 2; c++) {
                    Side& s = ch[c];
                    s.grain.push(io[c][k] + shaped(cv, s.echo.lin(echo) * g));
                    const float rate = ramp(s.rate), sweep = ramp(s.sweep); float y = 0;
                    for (int t = 0; t < 2; t++) {
                        float q = (float)s.ph + .5f * (float)t; if (q >= 1) q -= 1;
                        const float win = lfoValue(0, q * .5);                        // sin(pi q), squared below
                        y += s.grain.lin((base + sweep * (q - .5f)) * fs) * win * win;
                    }
                    s.ph += rate / sr; if (s.ph >= 1) s.ph -= 1;
                    y = lp.tick(y, c); if (std::abs(y) < 1e-15f) y = 0;
                    s.echo.push(y); w[c][k] = y;
                }
            }
            mix.process(io[0], io[1], wl, wr, m);
            at += m; phase = (phase + m) % kCtl;
        }
    }
    int latency() const override { return (int)std::lround(.02 * sr); }       // as declared by the web version
    double tail() const override {
        const double g = std::min((double)v[(size_t)iFb], .9), loop = (double)v[(size_t)iDly] + v[(size_t)iWin];
        return .5 + (g > .001 ? loop * std::log(.001) / std::log(g) : loop);
    }
private:
    void control() {
        for (int c = 0; c < 2; c++) { if (std::abs(lp.c1[c]) < 1e-18f) lp.c1[c] = 0; if (std::abs(lp.c2[c]) < 1e-18f) lp.c2[c] = 0; }
        if (hc.y != hc.t) { hc.next(); if (std::abs(hc.t - hc.y) <= 1e-4f * hc.t) hc.y = hc.t; dirty = true; }
        if (dirty) { lp.set(Svf::LP, hc.y, -3, 0, sr); dirty = false; }
    }
    const int iSemi, iFine, iDet, iWin, iFb, iDly, iHc, iMix;
    Smooth mid, fb, dly, hc; DryWet mix; Svf lp; Side ch[2]; double sr = 44100; int phase = 0; bool dirty = true;
};
} // namespace
std::unique_ptr<Effect> make_fx_pitch(const ModuleDef& d) { return std::make_unique<Pitch>(d); }
} // namespace tk
