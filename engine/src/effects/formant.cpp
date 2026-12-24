// Vowel filter: four moving band-passes. Port of 'formant' in effects/eq.js.
#include "tk/fxlfo.h"
#include "tk/api.h"
namespace tk {
namespace {
constexpr int kCtl = 16;
constexpr float kFreq[5][4] = { { 730, 1090, 2440, 3400 }, { 530, 1840, 2480, 3500 }, { 270, 2290, 3010, 3700 }, { 570, 840, 2410, 3300 }, { 300, 870, 2240, 3200 } };
constexpr float kGain[5][4] = { { 1, .5f, .25f, .12f }, { 1, .35f, .3f, .15f }, { 1, .25f, .22f, .15f }, { 1, .5f, .12f, .08f }, { 1, .35f, .08f, .06f } };
void flush(Svf& f) { for (int c = 0; c < 2; c++) { if (std::abs(f.c1[c]) < 1e-18f) f.c1[c] = 0; if (std::abs(f.c2[c]) < 1e-18f) f.c2[c] = 0; } }
bool glide(Smooth& s) { if (s.y == s.t) return false; s.next(); if (std::abs(s.t - s.y) <= 1e-4f * (std::abs(s.t) + .1f)) s.y = s.t; return true; }

/** NaN, infinity and runaway samples become silence, so that they cannot poison the filter states */
void sanitise(float* x, int n) { for (int i = 0; i < n; i++) x[i] = std::abs(x[i]) < 1e6f ? x[i] : 0.f; }

class Formant final : public Effect {
public:
    explicit Formant(const ModuleDef& d) : Effect(d), iVowel(p("vowel")), iShift(p("shift")), iQ(p("q")), iDepth(p("depth")), iShape(p("shape")), iSync(p("sync")), iRate(p("rate")), iDiv(p("div")), iMix(p("mix")), iOut(p("out")) {
        for (int a = 0; a < 5; a++) for (int i = 0; i < 4; i++) logF[a][i] = std::log2(kFreq[a][i]);
    }
    void prepare(double s) override {
        sr = s; phase = 0; fresh = true; dirty = true; wave = 0; lastPos = -1;
        for (auto* q : { &vowel, &shift, &q_, &depth }) q->time(.012, s / kCtl);
        for (auto* q : { &makeup, &out }) q->time(.012, s);
        mix.prepare(s); for (auto& f : bp) f.reset();
        for (size_t i = 0; i < v.size(); i++) setParam((int)i, v[i], true);
        for (int i = 0; i < 4; i++) g[i] = dg[i] = 0;
        lfo.prepare(s, 30);
    }
    void setTempo(double b) override { bpm = b; if (v[(size_t)iSync] > .5f) lfo.setFreq(syncHz(bpm, v[(size_t)iDiv]), fresh); }
    void transport(bool playing, double tick) override { if (playing && v[(size_t)iSync] > .5f) lfo.lock(tick, v[(size_t)iDiv]); }
    void setParam(int i, float x, bool now) override {
        v[(size_t)i] = x; dirty = true;
        if (i == iVowel) DryWet::put(vowel, x, now); else if (i == iShift) DryWet::put(shift, x, now); else if (i == iDepth) DryWet::put(depth, x, now);
        else if (i == iQ) { DryWet::put(q_, x, now); DryWet::put(makeup, 1.75f * std::pow(x, .42f), now); }
        else if (i == iShape) lfo.setShape((int)std::lround(x));
        else if (i == iSync || i == iRate || i == iDiv) lfo.setFreq(v[(size_t)iSync] > .5f ? syncHz(bpm, v[(size_t)iDiv]) : v[(size_t)iRate], now);
        else if (i == iMix) mix.mix(x, now);
        else if (i == iOut) DryWet::put(out, dbGain(x), now);
    }
    void process(float* l, float* r, int n, const float*, const float*) override {
        sanitise(l, n); sanitise(r, n); fresh = false;
        for (int at = 0; at < n;) {
            if (!phase) control();
            const int m = std::min(n - at, kCtl - phase);
            float lw[kCtl] = {}; float* o[1] = { lw }; lfo.process(o, 1, m); wave = lw[m - 1];
            float wl[kCtl] = {}, wr[kCtl] = {};
            for (int i = 0; i < 4; i++) for (int k = 0; k < m; k++) { g[i] += dg[i]; wl[k] += bp[i].tick(l[at + k], 0) * g[i]; wr[k] += bp[i].tick(r[at + k], 1) * g[i]; }
            for (int k = 0; k < m; k++) { const float a = ramp(makeup); wl[k] *= a; wr[k] *= a; }
            mix.process(l + at, r + at, wl, wr, m);
            for (int k = at; k < at + m; k++) { const float a = ramp(out); l[k] *= a; r[k] *= a; }
            at += m; phase = (phase + m) % kCtl;
        }
    }
private:
    void control() {
        bool moved = dirty; for (auto* s : { &vowel, &shift, &q_, &depth }) moved |= glide(*s);
        for (auto& f : bp) flush(f);
        const float pos = clampv(vowel.y + wave * depth.y, 0.f, 4.f);
        if (!moved && pos == lastPos) { for (float& d : dg) d = 0; return; }
        dirty = false; lastPos = pos;
        // frequencies glide between the vowels on a log scale, levels linearly
        const int a = std::min(3, (int)pos); const float t = pos - (float)a;
        for (int i = 0; i < 4; i++) {
            const float f = std::exp2(logF[a][i] + (logF[a + 1][i] - logF[a][i]) * t + shift.y / 12);
            bp[i].set(Svf::BP, f, q_.y * (1 + (float)i * .35f), 0, sr);
            dg[i] = (kGain[a][i] + (kGain[a + 1][i] - kGain[a][i]) * t - g[i]) / kCtl;
        }
    }
    const int iVowel, iShift, iQ, iDepth, iShape, iSync, iRate, iDiv, iMix, iOut;
    Smooth vowel, shift, q_, depth, makeup, out; DryWet mix; Svf bp[4]; FxLfo lfo;
    float logF[5][4], g[4] = {}, dg[4] = {}, wave = 0, lastPos = -1; double sr = 44100, bpm = 120; int phase = 0; bool dirty = true, fresh = true;
};
} // namespace
std::unique_ptr<Effect> make_fx_formant(const ModuleDef& d) { return std::make_unique<Formant>(d); }
} // namespace tk
