// Distortion with eight transfer curves. Port of 'distortion' in effects/drive.js.
#include "tk/crossfade.h"
#include "tk/fxlfo.h"
#include "tk/api.h"
#include <array>
namespace tk {
namespace {
constexpr int kCtl = 16, kShapes = 8, kRange = 32, kCurve = 32768;
constexpr int kDryLatency[3] = { 0, Oversampler::kLatency, 23 };       // 4x: 15 + 7.5, rounded up by one sample at 2x

double curveAt(int shape, double x) {
    switch (shape) {
        case 0: return x >= 0 ? 1 - std::exp(-x * 1.1) : -(1 - std::exp(x * .8)) * .92;
        case 1: return std::tanh(x);
        case 2: return clampv(x, -1.0, 1.0);
        case 3: return x > 0 ? std::tanh(x * 1.6) * .75 : std::tanh(x * .55);
        case 4: return (x > 0 ? 1 : x < 0 ? -1 : 0) * std::pow(1 - std::exp(-std::abs(x) * 4), .6);
        case 5: { const double t = std::fmod(std::fmod(x + 1, 4) + 4, 4); return t < 2 ? t - 1 : 3 - t; }
        case 6: return std::sin(x * 3.141592653589793 / 2);
        default: return std::tanh(std::abs(x) * 1.3) * 1.5 - .5;
    }
}
/** WaveShaper curves over -kRange..kRange and the reference signal of the loudness compensation */
struct Tables {
    std::array<std::vector<float>, kShapes> curve; float ref[512]; double refRms = 0;
    Tables() {
        for (int s = 0; s < kShapes; s++) { curve[(size_t)s].resize(kCurve + 2); for (int i = 0; i <= kCurve; i++) curve[(size_t)s][(size_t)i] = (float)curveAt(s, (i * 2.0 / kCurve - 1) * kRange); curve[(size_t)s][kCurve + 1] = curve[(size_t)s][kCurve]; }
        for (int i = 0; i < 512; i++) { ref[i] = (float)(.16 * (std::sin(i * .131) + .75 * std::sin(i * .377 + 1) + .55 * std::sin(i * .93 + 2)) * (1.25 - i / 512.0)); refRms += (double)ref[i] * ref[i]; }
        refRms = std::sqrt(refRms / 512);
    }
};
const Tables& tables() { static const Tables t; return t; }
inline float shaped(const float* c, float x) { const float y = ((x > -1 ? std::min(x, 1.f) : -1.f) + 1) * (kCurve / 2); const int i = (int)y; return c[i] + (y - (float)i) * (c[i + 1] - c[i]); }
void flush(Svf& f) { for (int c = 0; c < 2; c++) { if (std::abs(f.c1[c]) < 1e-18f) f.c1[c] = 0; if (std::abs(f.c2[c]) < 1e-18f) f.c2[c] = 0; } }
bool glide(Smooth& s) { if (s.y == s.t) return false; s.next(); if (std::abs(s.t - s.y) <= 1e-4f * (std::abs(s.t) + .1f)) s.y = s.t; return true; }

/** NaN, infinity and runaway samples become silence, so that they cannot poison the filter states */
void sanitise(float* x, int n) { for (int i = 0; i < n; i++) x[i] = std::abs(x[i]) < 1e6f ? x[i] : 0.f; }

/** everything that depends on shape and oversampling; a switch keeps the old one running beside the new one */
struct Path {
    int shape = 0, os = 2; Smooth post; Svf blk, lp; Oversampler up[2], up4[2], down[2], down4[2]; Delay dry[2], late[2]; float pad[2] = {};
};

class Distortion final : public Effect {
public:
    explicit Distortion(const ModuleDef& d) : Effect(d), iShape(p("shape")), iDrive(p("drive")), iBias(p("bias")), iLow(p("low")), iTone(p("tone")), iOs(p("os")), iMix(p("mix")), iOut(p("out")) { tables(); }
    void prepare(double s) override {
        sr = s; phase = 0; cur = 0; fade.prepare(s); dirty = true; lvlDirty = true;
        for (auto* q : { &low, &tone }) q->time(.012, s / kCtl);
        for (auto* q : { &gain, &dc, &wet, &dry }) q->time(.012, s);
        hp.reset();
        for (Path& x : path) {
            x = {}; x.post.time(.012, s); x.blk.set(Svf::HP, 9, -3, 0, s); for (auto& d : x.dry) d.prepare(64); for (auto& d : x.late) d.prepare(64);
            x.shape = (int)v[(size_t)iShape]; x.os = (int)v[(size_t)iOs];
        }
        for (size_t i = 0; i < v.size(); i++) setParam((int)i, v[i], true);
        base = 0;
        level();
    }
    void setParam(int i, float x, bool now) override {
        v[(size_t)i] = x; Path& a = path[cur];
        if (i == iShape || i == iOs) {
            if (now) { a.shape = shapeWanted(); a.os = osWanted(); fade.stop(); if (i == iOs) base = std::max(base, kDryLatency[a.os]); lvlDirty = true; }
        } else if (i == iDrive || i == iBias) { DryWet::put(gain, dbGain(v[(size_t)iDrive]) / kRange, now); DryWet::put(dc, v[(size_t)iBias] * .8f / kRange, now); lvlDirty = true; }
        else if (i == iLow) { DryWet::put(low, x, now); dirty = true; }
        else if (i == iTone) { DryWet::put(tone, x, now); dirty = true; }
        else if (i == iMix || i == iOut) { const float o = dbGain(v[(size_t)iOut]), m = v[(size_t)iMix]; DryWet::put(wet, m * o, now); DryWet::put(dry, (1 - m) * o, now); }
        if (now) { snapPost = true; lvlDirty = true; }
    }
    void process(float* l, float* r, int n, const float*, const float*) override {
        sanitise(l, n); sanitise(r, n);
        for (int at = 0; at < n;) {
            if (!phase) control();
            const int m = std::min(n - at, kCtl - phase);
            chunk(l + at, r + at, m); at += m; phase = (phase + m) % kCtl;
        }
    }
    /** The highest latency loaded into this instance (immediate) is kept, cheaper settings are delayed to it: switching up to it
     *  then does not move the signal. A host that automates "os" loads its highest value first, then the stored one. */
    int latency() const override { return std::max(base, kDryLatency[osWanted()]); }
private:
    int shapeWanted() const { return clampv((int)std::lround(v[(size_t)iShape]), 0, kShapes - 1); }
    int osWanted() const { return clampv((int)std::lround(v[(size_t)iOs]), 0, 2); }
    /** output gain that keeps a typical signal at equal loudness */
    void level() {
        Path& p = path[cur]; const Tables& t = tables(); const double d = dbGain(v[(size_t)iDrive]), b = v[(size_t)iBias] * .8; double sum = 0, sq = 0;
        for (float x : t.ref) { const double y = curveAt(p.shape, x * d + b); sum += y; sq += y * y; }
        const double mean = sum / 512, var = std::max(0.0, sq / 512 - mean * mean);
        DryWet::put(p.post, clampv((float)(t.refRms / std::sqrt(var + 1e-9)), .02f, 4.f), snapPost); lvlDirty = snapPost = false;
    }
    void control() {
        const int s = shapeWanted(), o = osWanted();
        if (!fade.running() && (s != path[cur].shape || o != path[cur].os)) {
            // the new path starts as a copy, so its filters are settled; a changed oversampler starts empty and fills during the warm-up
            const Path& was = path[cur]; Path& p = path[cur ^ 1]; p = was; p.shape = s; p.os = o;
            if (o != was.os) { for (int c = 0; c < 2; c++) { p.up[c].reset(); p.up4[c].reset(); p.down[c].reset(); p.down4[c].reset(); p.pad[c] = 0; } }
            cur ^= 1; fade.start(); lvlDirty = snapPost = true;
        }
        if (lvlDirty) level();
        bool moved = dirty; moved |= glide(low); moved |= glide(tone);
        if (moved || fade.running()) { hp.set(Svf::HP, low.y, -3, 0, sr); for (Path& p : path) p.lp.set(Svf::LP, tone.y, -3, 0, sr); dirty = false; }
        flush(hp); for (Path& p : path) { flush(p.blk); flush(p.lp); }
    }
    void chunk(float* l, float* r, int n) {
        float g[kCtl], off[kCtl], w[kCtl], d[kCtl]; for (int k = 0; k < n; k++) { g[k] = ramp(gain); off[k] = ramp(dc); }
        float hl[kCtl], hr[kCtl]; std::copy(l, l + n, hl); std::copy(r, r + n, hr); hp.process(hl, hr, n);
        for (int k = 0; k < n; k++) { hl[k] *= g[k]; hr[k] *= g[k]; w[k] = ramp(wet); d[k] = ramp(dry); }
        if (!fade.running()) { render(path[cur], hl, hr, off, w, d, l, r, l, r, n); return; }
        float ol[kCtl], orr[kCtl], nl[kCtl], nr[kCtl];
        render(path[cur ^ 1], hl, hr, off, w, d, l, r, ol, orr, n); render(path[cur], hl, hr, off, w, d, l, r, nl, nr, n);
        fade.mix(ol, orr, nl, nr, l, r, n);
    }
    /** shaper, filters, level and the dry signal of one path; outL/outR may alias inL/inR */
    void render(Path& p, const float* hl, const float* hr, const float* off, const float* w, const float* d, const float* inL, const float* inR, float* outL, float* outR, int n) {
        const float* cv = tables().curve[(size_t)p.shape].data();
        float wl[kCtl], wr[kCtl]; std::copy(hl, hl + n, wl); std::copy(hr, hr + n, wr); float* out[2] = { wl, wr };
        for (int c = 0; c < 2; c++) {
            float* x = out[c]; float zero[kCtl]; for (int k = 0; k < n; k++) zero[k] = shaped(cv, off[k]);
            // the bias is added at the high rate and its static output removed there, so silence stays silent
            if (p.os == 0) for (int k = 0; k < n; k++) x[k] = shaped(cv, x[k] + off[k]) - zero[k];
            else if (p.os == 1) {
                float u[2 * kCtl]; p.up[c].up(x, u, n); for (int k = 0; k < 2 * n; k++) u[k] = shaped(cv, u[k] + off[k >> 1]) - zero[k >> 1]; p.down[c].down(u, x, n);
            } else {
                float u[2 * kCtl], h[4 * kCtl]; p.up[c].up(x, u, n); p.up4[c].up(u, h, 2 * n);
                for (int k = 0; k < 4 * n; k++) h[k] = shaped(cv, h[k] + off[k >> 2]) - zero[k >> 2];
                p.down4[c].down(h, u, 2 * n); for (int k = 0; k < 2 * n; k++) { const float y = u[k]; u[k] = p.pad[c]; p.pad[c] = y; } p.down[c].down(u, x, n);
            }
        }
        p.blk.process(wl, wr, n); p.lp.process(wl, wr, n);
        const int lat = std::max(base, kDryLatency[p.os]), extra = lat - kDryLatency[p.os];
        const float* in[2] = { inL, inR }; float* to[2] = { outL, outR };
        for (int k = 0; k < n; k++) {
            const float pg = ramp(p.post);
            for (int c = 0; c < 2; c++) { p.dry[c].push(in[c][k]); p.late[c].push(out[c][k]); to[c][k] = p.late[c].at(extra) * pg * w[k] + p.dry[c].at(lat) * d[k]; }
        }
    }
    const int iShape, iDrive, iBias, iLow, iTone, iOs, iMix, iOut;
    Smooth low, tone, gain, dc, wet, dry; CrossFade fade; Svf hp; Path path[2];
    double sr = 44100; int cur = 0, base = 23, phase = 0; bool dirty = true, lvlDirty = true, snapPost = true;
};
} // namespace
std::unique_ptr<Effect> make_fx_distortion(const ModuleDef& d) { return std::make_unique<Distortion>(d); }
} // namespace tk
