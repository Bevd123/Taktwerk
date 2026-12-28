// Supersaw: up to nine detuned saws, octave layer, sub, noise. Port of js/audio/instruments/supersaw.js. Reference example for all synths.
#include "ramp.h"
namespace tk {
namespace {
// detune positions measured on the JP-8000 (outer to inner, centre = 0)
constexpr float kPos[4][9] = { { -1, 0, 1 }, { -1, -.56f, 0, .57f, .98f }, { -1, -.572f, -.178f, 0, .181f, .565f, .977f }, { -1, -.74f, -.46f, -.178f, 0, .181f, .48f, .72f, .977f } };
class Supersaw final : public SynthBase {
    struct Osc { float ph[9], oct[3], sub; Noise rnd; int set, shape, subW; float mul, co; };   // one noise source per voice: a shared one would depend on block splits
    std::vector<Osc> o; const int iVoices = p("voices"), iDet = p("uniDet"), iSpr = p("uniSpr"), iSide = p("side"), iShape = p("shape"), iCo = p("co"), iOct = p("oct"), iSub = p("sub"), iSubW = p("subW"), iNoise = p("noise");
    struct Old { Osc osc; XFade xf; };   // the old settings keep running on their own phases while they fade out
    std::vector<Old> old;
    Smooth det, spr, side, oct, sub, noi; float fk = 1;
    int wantedSet() const { return clampv((int)par(iVoices), 0, 3); }
    int wantedShape() const { return 2 + clampv((int)par(iShape), 0, 2); }
    int wantedSubW() const { return clampv((int)par(iSubW), 0, 2); }
public:
    explicit Supersaw(const ModuleDef& d) : SynthBase(d, .2f, 18), o(voices.size()), old(voices.size()) {}
    void prepared() override { fk = followCoef(sr); for (auto& x : old) x = {}; for (auto* s : { &det, &spr, &side, &oct, &sub, &noi }) s->time(.012, sr / kChunk); for (int i : { iDet, iSpr, iSide, iOct, iSub, iNoise }) smoothFor(i)->snap(v[(size_t)i]); }
    Smooth* smoothFor(int i) { return i == iDet ? &det : i == iSpr ? &spr : i == iSide ? &side : i == iOct ? &oct : i == iSub ? &sub : i == iNoise ? &noi : nullptr; }
    void paramChanged(int i) override { if (auto* s = smoothFor(i)) s->set(v[(size_t)i]); }
    void setParam(int i, float x, bool now) override { SynthBase::setParam(i, x, now); if (now) if (auto* s = smoothFor(i)) s->snap(x); }
    void control() override {
        for (auto* s : { &det, &spr, &side, &oct, &sub, &noi }) s->skip(1);
        for (size_t i = 0; i < voices.size(); i++) {
            if (!voices[i].used) continue; auto& q = o[i]; auto& p_ = old[i];
            if (follow(q.co, par(iCo), fk)) q.mul = std::exp2(q.co / 12);
            if (p_.xf.left == 0 && (q.set != wantedSet() || q.shape != wantedShape() || q.subW != wantedSubW())) { p_.osc = q; q.set = wantedSet(); q.shape = wantedShape(); q.subW = wantedSubW(); p_.xf.start(sr); }
        }
    }
    void startVoice(int i, bool legato) override {
        if (legato) return; auto& q = o[(size_t)i]; auto ph = [&](int k) { return (float)((k * 7 + counter * 5) % 24) / 24; };   // free-running phases, repeatable
        for (int k = 0; k < 9; k++) q.ph[k] = ph(k); for (int k = 0; k < 3; k++) q.oct[k] = ph(k + 9); q.sub = 0; q.set = wantedSet(); q.shape = wantedShape(); q.subW = wantedSubW(); q.co = par(iCo); q.mul = std::exp2(q.co / 12); old[(size_t)i] = {};
        q.rnd.s = 0x9E3779B9u ^ ((uint32_t)counter * 2654435761u); if (!q.rnd.s) q.rnd.s = 1;
    }
    bool renderVoice(int i, const VoiceBlock& b, float* l, float* r) override {
        auto& q = o[(size_t)i]; auto& p_ = old[(size_t)i];
        if (p_.xf.left > 0) {
            p_.osc.mul = q.mul; float ol[kChunk], orr[kChunk];
            raw(p_.osc, b, ol, orr); raw(q, b, l, r);
            for (int k = 0; k < b.n; k++) { const float w = p_.xf.old(k); l[k] += (ol[k] - l[k]) * w; r[k] += (orr[k] - r[k]) * w; }
            p_.xf.advance(b.n);
        } else raw(q, b, l, r);
        return true;
    }
    void raw(Osc& q, const VoiceBlock& b, float* l, float* r) {
        const int m = q.set, n = 3 + 2 * m; const float f = b.freq * q.mul, dt = 1 / (float)sr; const Wave& w = stdWave(q.shape); const float g = 1 / std::sqrt((float)n);
        std::fill(l, l + b.n, 0.f); std::fill(r, r + b.n, 0.f); float pl, pr; panGains(-spr.y, pl, pr);
        auto add = [&](float& ph, float freq, const Wave& wave, float gl, float gr) { const auto t = wave.tab(freq, sr); const float inc = freq * dt; float x = ph; for (int k = 0; k < b.n; k++) { const float s = Wave::read(t, x); l[k] += s * gl; r[k] += s * gr; x += inc; x -= (float)(int)x; } ph = x; };
        int alt = 0; for (int k = 0; k < n; k++) { const float x = kPos[m][k], fr = f * cents(x * det.y); if (x == 0) add(q.ph[k], fr, w, g, g); else { const bool right = alt++ & 1; const float s = g * side.y; add(q.ph[k], fr, w, s * (right ? pr : pl), s * (right ? pl : pr)); } }
        if (oct.y > 1e-4f) { const float s = oct.y * .7f / std::sqrt(3.f); alt = 0; for (int k = 0; k < 3; k++) { const float x = (float)k - 1, fr = 2 * f * cents(x * det.y); if (k == 1) add(q.oct[k], fr, w, s, s); else { const bool right = alt++ & 1; add(q.oct[k], fr, w, s * (right ? pr : pl), s * (right ? pl : pr)); } } }
        if (sub.y > 1e-4f) { static constexpr int S[3] = { 0, 1, 3 }; add(q.sub, f / 2, stdWave(S[q.subW]), sub.y * .9f, sub.y * .9f); }
        if (noi.y > 1e-4f) for (int k = 0; k < b.n; k++) { const float s = q.rnd.next() * noi.y * .8f; l[k] += s; r[k] += s; }
    }
};
}
std::unique_ptr<Instrument> make_supersaw(const ModuleDef& d) { return std::make_unique<Supersaw>(d); }
}
