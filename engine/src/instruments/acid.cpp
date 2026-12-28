// Acid: TB-303 style mono bass with two swept low-passes, accent and slide. Port of js/audio/instruments/acid.js.
#include "ramp.h"
namespace tk {
namespace {
class Acid final : public SynthBase {
    static constexpr int kCoef = 8;   // filter coefficients per voice every 8 samples of the note, so block splits do not move them
    struct V { float ph, subPh, mult, tune; bool accent; int wave, oldWave; uint32_t age; Env env; Svf f[2]; XFade xf; };   // env: filter envelope 0..1
    std::vector<V> o;
    const int iWave = p("wave"), iTune = p("tune"), iSub = p("sub"), iCut = p("fCut"), iRes = p("fRes"), iEnv = p("fEnv"), iDec = p("fD"), iAcc = p("acc"), iD = p("d"), iR = p("r"), iLfoCut = p("lfoCut");
    Glide cut, res, sub, fEnv, acc, lfoCut; float fk = 1; int pos = 0;                 // pos: frames since the last control()
    Glide* glideFor(int i) { return i == iCut ? &cut : i == iRes ? &res : i == iSub ? &sub : i == iEnv ? &fEnv : i == iAcc ? &acc : i == iLfoCut ? &lfoCut : nullptr; }
    float decay(double seconds) const { return (float)std::exp(-1 / (seconds * sr)); }
    float fDecay(const V& q) const { return par(iDec) * (1 - (q.accent ? par(iAcc) : 0) * .45f); }
public:
    explicit Acid(const ModuleDef& d) : SynthBase(d, .3f, 8), o(voices.size()) { stdWave(0); }
    void prepared() override { for (auto* s : { &cut, &res, &sub, &fEnv, &acc, &lfoCut }) s->time(.012, sr); pos = 0; fk = followCoef(sr); }
    int wantedWave() const { return par(iWave) > .5f ? 3 : 2; }
    void setParam(int i, float x, bool now) override { SynthBase::setParam(i, x, now); if (auto* s = glideFor(i)) s->set(x, now); }
    void control() override {
        pos = 0; for (auto* s : { &cut, &res, &sub, &fEnv, &acc, &lfoCut }) s->step();
        // decay times act on sounding notes too: only the slopes of the envelopes change
        const float amp = decay(std::max(par(iD), .002f) / 4);
        for (size_t i = 0; i < o.size(); i++) if (voices[i].used) { auto& q = o[i]; if (follow(q.tune, par(iTune), fk)) q.mult = std::exp2(q.tune / 12); if (q.xf.left == 0 && q.wave != wantedWave()) { q.oldWave = q.wave; q.wave = wantedWave(); q.xf.start(sr); } const float fd = fDecay(o[i]); voices[i].amp.kd = amp; o[i].env.kd = decay(std::max(fd * 1.6f, .002f) / 4); o[i].env.kr = decay(std::max(.05f, fd) / 5); }
    }
    void startVoice(int i, bool legato) override {
        auto& q = o[(size_t)i]; if (legato) { q.env.resume(q.env.pk); return; }
        auto& x = voices[(size_t)i]; q = {}; q.accent = x.vel > .85f; q.wave = wantedWave(); q.tune = par(iTune); q.mult = std::exp2(q.tune / 12);
        const float fd = fDecay(q);
        x.fType = 5;                                                    // the base filter is replaced by the two stages here
        x.amp.start(.0025, par(iD), 0, par(iR), sr);
        q.env.start(.003, fd * 1.6f, 0, std::max(.05f, fd), sr);
    }
    void releaseVoice(int i) override { o[(size_t)i].env.release(); }
    bool renderVoice(int i, const VoiceBlock& b, float* l, float* r) override {
        auto& q = o[(size_t)i]; const float f = b.freq * q.mult, inc = f / (float)sr, subInc = inc * .5f;
        const Wave& w = stdWave(q.wave); const auto t = w.tab(f, sr), ts = stdWave(3).tab(f * .5f, sr);
        const float nyq = (float)sr * .5f;
        const bool fading = q.xf.left > 0; const auto told = stdWave(fading ? q.oldWave : q.wave).tab(f, sr);
        for (int k = 0; k < b.n; k++) {
            const float ac = q.accent ? acc.at(pos + k) : 0, rs = res.at(pos + k), e = q.env.next();
            if (q.age++ % kCoef == 0) {
                const float fc = cut.at(pos + k) * cents(e * fEnv.at(pos + k) * (1 + ac * .55f) * 5200 + lfoVal * lfoCut.at(pos + k));
                for (int s = 0; s < 2; s++) { auto& flt = q.f[s]; flt.set(Svf::LP, fc, s ? rs * 23 * (1 + ac * .12f) : -2 + rs * 4, 0, sr); if (fc >= nyq * .98f) { flt.m0 = 1; flt.m1 = flt.m2 = 0; } }   // the biquad opens completely at Nyquist
            }
            float x = Wave::read(t, q.ph); if (fading) x += (Wave::read(told, q.ph) - x) * q.xf.old(k); q.ph += inc; q.ph -= (float)(int)q.ph;
            x += sub.at(pos + k) * .8f * Wave::read(ts, q.subPh); q.subPh += subInc; q.subPh -= (float)(int)q.subPh;
            l[k] = q.f[1].tick(q.f[0].tick(x * (.9f - rs * .25f))) * (1 + ac * .35f);
        }
        q.xf.advance(b.n);
        std::copy(l, l + b.n, r); return true;
    }
    void post(float*, float*, int n) override { pos += n; }
};
}
std::unique_ptr<Instrument> make_acid(const ModuleDef& d) { return std::make_unique<Acid>(d); }
}
