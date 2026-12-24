// Vinyl / lo-fi: wow and flutter, saturation, band limit, hiss and crackle. Port of 'vinyl' in effects/drive.js.
#include "tk/fxlfo.h"
#include "tk/api.h"
#include <array>
namespace tk {
namespace {
constexpr int kCtl = 16, kCurve = 2048;
constexpr double kModHz[4] = { .55, .83, 6.3, 9.7 };     // two wow and two flutter oscillators

struct Curve { std::array<float, kCurve + 2> t; Curve() { for (int i = 0; i <= kCurve; i++) t[(size_t)i] = (float)(std::tanh((i * 2.0 / kCurve - 1) * 4 + .15) - std::tanh(.15)); t[kCurve + 1] = t[kCurve]; } };
const Curve& curve() { static const Curve c; return c; }
inline float shaped(const float* c, float x) { const float y = ((x > -1 ? std::min(x, 1.f) : -1.f) + 1) * (kCurve / 2); const int i = (int)y; return c[i] + (y - (float)i) * (c[i + 1] - c[i]); }
void flush(Svf& f) { for (int c = 0; c < 2; c++) { if (std::abs(f.c1[c]) < 1e-18f) f.c1[c] = 0; if (std::abs(f.c2[c]) < 1e-18f) f.c2[c] = 0; } }
bool glide(Smooth& s) { if (s.y == s.t) return false; s.next(); if (std::abs(s.t - s.y) <= 1e-4f * (std::abs(s.t) + .1f)) s.y = s.t; return true; }

/** NaN, infinity and runaway samples become silence, so that they cannot poison the filter states */
void sanitise(float* x, int n) { for (int i = 0; i < n; i++) x[i] = std::abs(x[i]) < 1e6f ? x[i] : 0.f; }

class Vinyl final : public Effect {
public:
    explicit Vinyl(const ModuleDef& d) : Effect(d), iWow(p("wow")), iFlut(p("flut")), iCrack(p("crack")), iNoise(p("noise")), iSat(p("sat")), iLo(p("lo")), iHi(p("hi")), iWidth(p("width")), iOut(p("out")) { curve(); }
    void prepare(double s) override {
        sr = s; phase = 0; lfoValue(0, 0); dirty = true; frame = 0;
        for (auto* q : { &lo, &hi }) q->time(.012, s / kCtl);
        wow.time(.1, s); flut.time(.05, s);
        for (auto* q : { &crack, &noise, &gin, &gout, &width, &out }) q->time(.012, s);
        hp.reset(); lp1.reset(); lp2.reset(); for (double& x : ph) x = 0;
        for (int c = 0; c < 2; c++) { up[c].reset(); down[c].reset(); line[c].prepare((int)(.1 * s)); }
        makeNoise();
        for (size_t i = 0; i < v.size(); i++) setParam((int)i, v[i], true);
    }
    /** hiss and crackle run without input */
    double tail() const override { return v[(size_t)iNoise] > 0 || v[(size_t)iCrack] > 0 ? 1e9 : .5; }
    void setParam(int i, float x, bool now) override {
        v[(size_t)i] = x;
        if (i == iWow) DryWet::put(wow, x * x * .0042f, now); else if (i == iFlut) DryWet::put(flut, x * x * .00022f, now);
        else if (i == iCrack) DryWet::put(crack, x * x * .35f, now); else if (i == iNoise) DryWet::put(noise, x * x * .09f, now);
        else if (i == iSat) { DryWet::put(gin, dbGain(x) / 4, now); DryWet::put(gout, dbGain(-x * .55f) * 1.04f, now); }
        else if (i == iLo) { DryWet::put(lo, x, now); dirty = true; } else if (i == iHi) { DryWet::put(hi, x, now); dirty = true; }
        else if (i == iWidth) DryWet::put(width, x, now); else if (i == iOut) DryWet::put(out, dbGain(x), now);
    }
    void process(float* l, float* r, int n, const float*, const float*) override {
        sanitise(l, n); sanitise(r, n);
        for (int at = 0; at < n;) {
            if (!phase) control();
            const int m = std::min(n - at, kCtl - phase);
            chunk(l + at, r + at, m); at += m; phase = (phase + m) % kCtl;
        }
    }
private:
    /** six seconds of hiss and crackle from the same generator as the web version */
    void makeNoise() {
        const int len = (int)std::lround(sr * 6);
        uint32_t s = 99; auto rnd = [&] { const double t = (double)s * 1103515245.0 + 12345.0; s = (uint32_t)((uint64_t)t & 0x7fffffffu); return s / 2147483647.0 * 2 - 1; };
        for (auto& b : hiss) {
            b.assign((size_t)len, 0.f); double y = 0; for (int i = 0; i < len; i++) { y += .3 * (rnd() - y); b[(size_t)i] = (float)(y * .5); }
            for (int i = 0; i < 2000; i++) { const double t = i / 2000.0; b[(size_t)i] = (float)(b[(size_t)i] * t + b[(size_t)(len - 2000 + i)] * (1 - t)); }
        }
        for (auto& b : dust) {
            b.assign((size_t)len, 0.f);
            for (int q = 0; q < 150; q++) {
                const int at = (int)std::floor((rnd() + 1) / 2 * (len - 400)); const double a = std::pow(std::abs(rnd()), 5) * .9 + .05, w = 2 + std::abs(rnd()) * 10;
                for (int i = 0; i < 300; i++) { const double click = rnd() * a * std::exp(-i / w); b[(size_t)(at + i)] = (float)(b[(size_t)(at + i)] + click + (i < 60 ? a * .4 * std::sin(i * .35) * std::exp(-i / 14.0) : 0)); }
            }
        }
    }
    void control() {
        bool moved = dirty; moved |= glide(lo); moved |= glide(hi);
        if (moved) { hp.set(Svf::HP, lo.y, -3, 0, sr); lp1.set(Svf::LP, hi.y, -3, 0, sr); lp2.set(Svf::LP, std::min(20000.f, hi.y * 1.3f), -3, 0, sr); dirty = false; }
        flush(hp); flush(lp1); flush(lp2);
    }
    void chunk(float* l, float* r, int n) {
        float wl[kCtl], wr[kCtl], g[kCtl]; float* w[2] = { wl, wr };
        const float base = (float)(.02 * sr) - Oversampler::kLatency;    // the saturation's latency is part of the 20 ms
        for (int k = 0; k < n; k++) {
            const float a = ramp(wow), b = ramp(flut); float m[4];
            for (int j = 0; j < 4; j++) { m[j] = lfoValue(0, ph[j]); ph[j] += kModHz[j] / sr; if (ph[j] >= 1) ph[j] -= 1; }
            const float d = base + (a * (m[0] + .55f * m[1]) + b * (m[2] + .5f * m[3])) * (float)sr;
            line[0].push(l[k]); line[1].push(r[k]); wl[k] = line[0].lin(d); wr[k] = line[1].lin(d);
            g[k] = ramp(gin);
        }
        const float* cv = curve().t.data();
        for (int c = 0; c < 2; c++) {
            float u[2 * kCtl]; for (int k = 0; k < n; k++) w[c][k] *= g[k];
            up[c].up(w[c], u, n); for (int k = 0; k < 2 * n; k++) u[k] = shaped(cv, u[k]); down[c].down(u, w[c], n);
        }
        for (int k = 0; k < n; k++) { const float a = ramp(gout); wl[k] *= a; wr[k] *= a; }
        hp.process(wl, wr, n); lp1.process(wl, wr, n); lp2.process(wl, wr, n);
        const int64_t len = (int64_t)hiss[0].size();
        for (int k = 0; k < n; k++, frame++) {
            const float wd = ramp(width), a = (1 + wd) / 2, b = (1 - wd) / 2, hs = ramp(noise), cr = ramp(crack), o = ramp(out);
            const size_t i = (size_t)(frame % len);
            // the crackle loop runs at .97 of the speed, interpolated
            const double pos = std::fmod((double)frame * .97, (double)len); const size_t j = (size_t)pos, j1 = j + 1 == (size_t)len ? 0 : j + 1; const float f = (float)(pos - (double)j);
            l[k] = (wl[k] * a + wr[k] * b + hiss[0][i] * hs + (dust[0][j] + (dust[0][j1] - dust[0][j]) * f) * cr) * o;
            r[k] = (wl[k] * b + wr[k] * a + hiss[1][i] * hs + (dust[1][j] + (dust[1][j1] - dust[1][j]) * f) * cr) * o;
        }
    }
    const int iWow, iFlut, iCrack, iNoise, iSat, iLo, iHi, iWidth, iOut;
    Smooth lo, hi, wow, flut, crack, noise, gin, gout, width, out; Svf hp, lp1, lp2; Oversampler up[2], down[2]; Delay line[2];
    std::vector<float> hiss[2], dust[2]; double ph[4] = {}, sr = 44100; int64_t frame = 0; int phase = 0; bool dirty = true;
};
} // namespace
std::unique_ptr<Effect> make_fx_vinyl(const ModuleDef& d) { return std::make_unique<Vinyl>(d); }
} // namespace tk
