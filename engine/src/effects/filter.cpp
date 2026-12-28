// Resonant filter with drive, tempo-synced LFO and envelope follower. Port of 'filter' in effects/eq.js.
#include "tk/crossfade.h"
#include "tk/fxlfo.h"
#include "tk/api.h"
#include <array>
namespace tk {
namespace {
constexpr int kCtl = 16, kCurve = 2048, kHist = 128;
constexpr Svf::Type kType[4] = { Svf::LP, Svf::HP, Svf::BP, Svf::Notch };

/** drive curve tanh(.8x)/.8 over -8..8, as a WaveShaper input of -1..1 */
struct Curve { std::array<float, kCurve + 2> t; Curve() { for (int i = 0; i <= kCurve; i++) t[(size_t)i] = (float)(std::tanh((i * 2.0 / kCurve - 1) * 8 * .8) / .8); t[kCurve + 1] = t[kCurve]; } };
const Curve& curve() { static const Curve c; return c; }
inline float shaped(const float* c, float x) { const float y = ((x > -1 ? std::min(x, 1.f) : -1.f) + 1) * (kCurve / 2); const int i = (int)y; return c[i] + (y - (float)i) * (c[i + 1] - c[i]); }
void flush(Svf& f) { for (int c = 0; c < 2; c++) { if (std::abs(f.c1[c]) < 1e-18f) f.c1[c] = 0; if (std::abs(f.c2[c]) < 1e-18f) f.c2[c] = 0; } }
bool glide(Smooth& s) { if (s.y == s.t) return false; s.next(); if (std::abs(s.t - s.y) <= 1e-4f * (std::abs(s.t) + .1f)) s.y = s.t; return true; }

/** NaN, infinity and runaway samples become silence, so that they cannot poison the filter states */
void sanitise(float* x, int n) { for (int i = 0; i < n; i++) x[i] = std::abs(x[i]) < 1e6f ? x[i] : 0.f; }

class Filter final : public Effect {
public:
    explicit Filter(const ModuleDef& d) : Effect(d), iType(p("type")), iSlope(p("slope")), iCut(p("cut")), iRes(p("res")), iDrive(p("drive")), iAmt(p("amt")), iShape(p("shape")), iSync(p("sync")), iRate(p("rate")), iDiv(p("div")), iEnv(p("env")), iAtk(p("atk")), iRel(p("rel")), iOut(p("out")) { curve(); }
    void prepare(double s) override {
        sr = s; phase = 0; fresh = true; fade.prepare(s); dirty = true; modCents = 0;
        for (auto* q : { &cut, &res, &amt, &env }) q->time(.012, s / kCtl);
        for (auto* q : { &gin, &out, &two }) q->time(.012, s);
        f1.reset(); f2.reset(); es.reset(); es.set(Svf::LP, 60, -6, 0, s);
        for (int c = 0; c < 2; c++) { up[c].reset(); down[c].reset(); }
        std::fill(hist, hist + kHist, 0.f); pos = 0; type = was = (int)v[(size_t)iType];
        for (size_t i = 0; i < v.size(); i++) setParam((int)i, v[i], true);
        lfo.prepare(s, 90);
    }
    void setTempo(double b) override { bpm = b; if (v[(size_t)iSync] > .5f) lfo.setFreq(syncHz(bpm, v[(size_t)iDiv]), fresh); }
    void transport(bool playing, double tick) override { if (playing && v[(size_t)iSync] > .5f) lfo.lock(tick, v[(size_t)iDiv]); }
    void setParam(int i, float x, bool now) override {
        v[(size_t)i] = x; dirty = true;
        if (i == iCut) DryWet::put(cut, x, now); else if (i == iRes) DryWet::put(res, x, now); else if (i == iAmt) DryWet::put(amt, x * 1200, now); else if (i == iEnv) DryWet::put(env, x * 1200 * 8, now);
        else if (i == iSlope) DryWet::put(two, x > .5f ? 1.f : 0.f, now);
        else if (i == iDrive || i == iOut) { DryWet::put(gin, dbGain(v[(size_t)iDrive]) / 8, now); DryWet::put(out, dbGain(v[(size_t)iOut] - v[(size_t)iDrive] * .45f), now); }
        else if (i == iShape) lfo.setShape((int)std::lround(x));
        else if (i == iSync || i == iRate || i == iDiv) lfo.setFreq(v[(size_t)iSync] > .5f ? syncHz(bpm, v[(size_t)iDiv]) : v[(size_t)iRate], now);
        else if (i == iAtk || i == iRel) { const double q = kHist / sr; up_ = (float)(1 - std::exp(-q / std::max(1e-4, (double)v[(size_t)iAtk]))); down_ = (float)(1 - std::exp(-q / std::max(1e-4, (double)v[(size_t)iRel]))); }
        else if (i == iType && now) { type = was = clampv((int)std::lround(x), 0, 3); fade.stop(); }
    }
    void process(float* l, float* r, int n, const float*, const float*) override {
        sanitise(l, n); sanitise(r, n); fresh = false;
        for (int at = 0; at < n;) {
            if (!phase) control();
            const int m = std::min(n - at, kCtl - phase);
            chunk(l + at, r + at, m); at += m; phase = (phase + m) % kCtl;
        }
    }
    /** ring time at the lowest cutoff the modulation can reach */
    double tail() const override {
        const int t = clampv((int)std::lround(v[(size_t)iType]), 0, 3); const double q = v[(size_t)iRes];
        const double low = std::max(8.0, v[(size_t)iCut] * std::exp2(-std::abs((double)v[(size_t)iAmt]) - 2 * std::max(0.0, -(double)v[(size_t)iEnv])));
        double q1, q2;
        if (t < 2) { q1 = std::pow(10, (-3 + q * q * 27) / 20); q2 = std::pow(10, (-3 + q * 8) / 20); }
        else if (t == 2) { q1 = .5 + q * q * 16; q2 = q1 * .6; }
        else q1 = q2 = .4 + q * 6;
        if (v[(size_t)iSlope] <= .5f) q2 = 0;
        return std::max(.5, .1 + 1.6 * 2.2 * (std::max(q1, .5 / q1) + q2) / low);    // 1.6: resonance and output gain
    }
    int latency() const override { return Oversampler::kLatency; }
private:
    void control() {
        const int t = clampv((int)std::lround(v[(size_t)iType]), 0, 3);
        if (t != type && !fade.running()) { was = type; o1 = f1; o2 = f2; type = t; dirty = true; fade.start(); }
        bool moved = dirty; for (auto* s : { &cut, &res, &amt, &env }) moved |= glide(*s);
        flush(f1); flush(f2); flush(o1); flush(o2); flush(es);
        if (!moved && modCents == lastMod) return;
        dirty = false; lastMod = modCents;
        const float f = cut.y * std::exp2(modCents / 1200.f), q = res.y;
        tune(type, f1, f2, f, q); if (fade.running()) tune(was, o1, o2, f, q);
    }
    void tune(int t, Svf& a, Svf& b, float f, float q) const {
        float q1, q2;
        if (t < 2) { q1 = -3 + q * q * 27; q2 = -3 + q * 8; }
        else if (t == 2) { q1 = .5f + q * q * 16; q2 = q1 * .6f; }
        else q1 = q2 = .4f + q * 6;
        a.set(kType[t], f, q1, 0, sr); b.set(kType[t], f, q2, 0, sr);
    }
    void chunk(float* l, float* r, int n) {
        float wave[kCtl]; float* o[1] = { wave }; lfo.process(o, 1, n);
        // follower of the web version: the feedback runs through a 128 frame delay
        for (int k = 0; k < n; k++) {
            const float in = (std::min(std::abs(l[k] * .25f), 1.f) + std::min(std::abs(r[k] * .25f), 1.f)) * .5f, prev = hist[pos], d = in - prev;
            float e = prev + (d > 0 ? up_ : down_) * d; if (e < 1e-15f) e = 0;
            hist[pos] = e; pos = (pos + 1) & (kHist - 1);
            const float se = es.tick(e); modCents = wave[k] * amt.y + se * env.y;
        }
        float wl[kCtl], wr[kCtl], g[kCtl]; float* w[2] = { wl, wr }; float* in[2] = { l, r };
        for (int k = 0; k < n; k++) g[k] = ramp(gin);
        const float* cv = curve().t.data();
        for (int c = 0; c < 2; c++) {
            float x[kCtl], u[2 * kCtl]; for (int k = 0; k < n; k++) x[k] = in[c][k] * g[k];
            up[c].up(x, u, n); for (int k = 0; k < 2 * n; k++) u[k] = shaped(cv, u[k]); down[c].down(u, w[c], n);
        }
        float ol[kCtl], orr[kCtl]; const bool blend = fade.running(); if (blend) { std::copy(wl, wl + n, ol); std::copy(wr, wr + n, orr); }
        f1.process(wl, wr, n);
        float sl[kCtl], sr2[kCtl]; std::copy(wl, wl + n, sl); std::copy(wr, wr + n, sr2); f2.process(sl, sr2, n);
        float t[kCtl]; for (int k = 0; k < n; k++) { t[k] = ramp(two); wl[k] += t[k] * (sl[k] - wl[k]); wr[k] += t[k] * (sr2[k] - wr[k]); }
        if (blend) {
            o1.process(ol, orr, n); std::copy(ol, ol + n, sl); std::copy(orr, orr + n, sr2); o2.process(sl, sr2, n);
            for (int k = 0; k < n; k++) { ol[k] += t[k] * (sl[k] - ol[k]); orr[k] += t[k] * (sr2[k] - orr[k]); }
            fade.mix(ol, orr, wl, wr, wl, wr, n);
        }
        for (int k = 0; k < n; k++) { const float a = ramp(out); l[k] = wl[k] * a; r[k] = wr[k] * a; }
    }
    const int iType, iSlope, iCut, iRes, iDrive, iAmt, iShape, iSync, iRate, iDiv, iEnv, iAtk, iRel, iOut;
    Smooth cut, res, amt, env, gin, out, two; CrossFade fade; Svf f1, f2, o1, o2, es; FxLfo lfo; Oversampler up[2], down[2];
    float hist[kHist] = {}, up_ = 0, down_ = 0, modCents = 0, lastMod = 0; double sr = 44100, bpm = 120;
    int type = 0, was = 0, phase = 0, pos = 0; bool dirty = true, fresh = true;
};
} // namespace
std::unique_ptr<Effect> make_fx_filter(const ModuleDef& d) { return std::make_unique<Filter>(d); }
} // namespace tk
