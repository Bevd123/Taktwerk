// Granular delay-line pitch shifter with a feedback cascade. Port of 'pitch' in effects/mod.js.
#include "tk/crossfade.h"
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
struct Reader { Smooth rate, sweep; double ph = 0; };
struct Side { Reader now, old; int dir = 0; Delay grain, echo; };
inline int sign(float x) { return x > 0 ? 1 : x < 0 ? -1 : 0; }

/** NaN, infinity and runaway samples become silence, so that they cannot poison the filter states */
void sanitise(float* x, int n) { for (int i = 0; i < n; i++) x[i] = std::abs(x[i]) < 1e6f ? x[i] : 0.f; }

class Pitch final : public Effect {
public:
    explicit Pitch(const ModuleDef& d) : Effect(d), iSemi(p("semi")), iFine(p("fine")), iDet(p("det")), iWin(p("win")), iFb(p("fb")), iDly(p("dly")), iHc(p("hc")), iMix(p("mix")), iGlide(p("glide")) { curve(); }
    void prepare(double s) override {
        sr = s; phase = 0; lfoValue(0, 0); dirty = true; mid.time(.012, s); fb.time(.012, s); dly.time(.05, s); hc.time(.012, s / kCtl); mix.prepare(s);
        lp.reset();
        turn.prepare(s, kSwitchFade, kSwitchWarm, 0); for (auto& c : ch) { c.now.rate.time(.012, s); c.now.sweep.time(.012, s); c.now.ph = 0; c.grain.prepare((int)(.4 * s)); c.echo.prepare((int)(.6 * s)); }
        for (size_t i = 0; i < v.size(); i++) setParam((int)i, v[i], true);
        jump.prepare(s); jump.snap(dly.t, dly.t); for (auto& c : ch) c.dir = sign(c.now.sweep.t); turn.stop(); jumping = v[(size_t)iGlide] > .5f;
    }
    void setParam(int i, float x, bool now) override {
        v[(size_t)i] = x;
        if (i == iSemi || i == iFine || i == iDet || i == iWin) {
            const float win = v[(size_t)iWin]; DryWet::put(mid, win / 2 + .003f, now);
            for (int c = 0; c < 2; c++) {
                const float ct = v[(size_t)iSemi] * 100 + v[(size_t)iFine] + (c ? 1.f : -1.f) * v[(size_t)iDet], ratio = tk::cents(ct);
                DryWet::put(ch[c].now.sweep, std::abs(ct) < .5f ? 0.f : ratio > 1 ? -win : win, now);
                DryWet::put(ch[c].now.rate, std::max(std::abs(ratio - 1) / win, .0001f), now);
            }
        } else if (i == iFb) DryWet::put(fb, x, now); else if (i == iDly) DryWet::put(dly, x + .003f, now); else if (i == iHc) { DryWet::put(hc, x, now); dirty = true; } else if (i == iMix) mix.mix(x, now);
        if (now) { jumping = v[(size_t)iGlide] > .5f; jump.snap(dly.t, dly.t); for (auto& c : ch) c.dir = sign(c.now.sweep.t); turn.stop(); }
    }
    void process(float* l, float* r, int n, const float*, const float*) override {
        sanitise(l, n); sanitise(r, n);
        const float* cv = curve().t.data(); const float fs = (float)sr;
        for (int at = 0; at < n;) {
            if (!phase) control();
            const int m = std::min(n - at, kCtl - phase);
            float wl[kCtl], wr[kCtl]; float* w[2] = { wl, wr }; float* io[2] = { l + at, r + at };
            for (int k = 0; k < m; k++) {
                const float base = ramp(mid), g = ramp(fb); float e[2];
                // echo time: glides like a tape, or both channels jump to the new position through a crossfade
                const bool want = v[(size_t)iGlide] > .5f;
                if (want != jumping && !jump.fade.running()) { if (want) jump.snap(dly.y, dly.y); else dly.y = (float)jump.at[0]; jumping = want; }
                if (jumping) { jump.aim(dly.t, dly.t); jump.read([&](int c, double seconds) { return ch[c].echo.lin((float)seconds * fs - 1); }, e[0], e[1]); }
                else { const float d = ramp(dly) * fs - 1; for (int c = 0; c < 2; c++) e[c] = ch[c].echo.lin(d); }
                if (!turn.running() && (sign(ch[0].now.sweep.t) != ch[0].dir || sign(ch[1].now.sweep.t) != ch[1].dir)) {
                    for (auto& s : ch) { s.old = s.now; s.old.sweep.t = s.old.sweep.y; s.old.rate.t = s.old.rate.y; s.now.sweep.y = s.now.sweep.t; s.now.rate.y = s.now.rate.t; s.dir = sign(s.now.sweep.t); }
                    turn.start();
                }
                float y[2], o[2] = {};
                for (int c = 0; c < 2; c++) {
                    Side& s = ch[c];
                    s.grain.push(io[c][k] + shaped(cv, e[c] * g));
                    const auto grains = [&](Reader& r, bool glide) {
                        const float rate = glide ? ramp(r.rate) : r.rate.y, sweep = glide ? ramp(r.sweep) : r.sweep.y; float out = 0;
                        for (int t = 0; t < 2; t++) {
                            float q = (float)r.ph + .5f * (float)t; if (q >= 1) q -= 1;
                            const float win = lfoValue(0, q * .5);                        // sin(pi q), squared below
                            out += s.grain.lin((base + sweep * (q - .5f)) * fs) * win * win;
                        }
                        r.ph += rate / sr; if (r.ph >= 1) r.ph -= 1;
                        return out;
                    };
                    // a further change of direction waits for the running blend
                    y[c] = grains(s.now, sign(s.now.sweep.t) == s.dir);
                    if (turn.running()) o[c] = grains(s.old, false);
                }
                if (turn.running()) { float a, b; turn.step(o[0], o[1], y[0], y[1], a, b); for (int c = 0; c < 2; c++) y[c] = a * o[c] + b * y[c]; }
                for (int c = 0; c < 2; c++) {
                    float x = lp.tick(y[c], c); if (std::abs(x) < 1e-15f) x = 0;
                    ch[c].echo.push(x); w[c][k] = x;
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
    const int iSemi, iFine, iDet, iWin, iFb, iDly, iHc, iMix, iGlide;
    Smooth mid, fb, dly, hc; DryWet mix; Svf lp; Side ch[2]; CrossFade turn; TapJump jump; bool jumping = false; double sr = 44100; int phase = 0; bool dirty = true;
};
} // namespace
std::unique_ptr<Effect> make_fx_pitch(const ModuleDef& d) { return std::make_unique<Pitch>(d); }
} // namespace tk
