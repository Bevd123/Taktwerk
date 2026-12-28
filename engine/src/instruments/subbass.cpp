// Sub Bass: 808-style bass with pitch punch, noise click, tone filter and tremolo. Port of js/audio/instruments/subbass.js.
#include "ramp.h"
namespace tk {
namespace {
std::shared_ptr<const Wave> shapeWave(int i) {
    return Wave::make([i](int n) {
        float a = 0;
        if (n <= 32) switch (i) {
            case 0: a = n == 1 ? 1.f : 0.f; break;
            case 1: a = n & 1 ? (n % 4 == 1 ? 1.f : -1.f) / (float)(n * n) : 0.f; break;
            case 2: a = (n & 1) && n < 14 ? std::pow((float)n, -1.35f) : 0.f; break;
            default: a = n < 9 ? 1.f / (float)(n * n) : 0.f;
        }
        return std::pair<float, float>{ 0.f, a };
    });
}
class SubBass final : public SynthBase {
    struct V { int shape, oldShape; float ph, octPh, mult, click, clickK, tune, punchAmt, punchDec; uint32_t noise; Punch punch; Svf bp; XFade xf; };
    std::vector<V> o; std::shared_ptr<const Wave> waves[4]; std::vector<float> noiseBuf;
    const int iShape = p("shape"), iTune = p("tune"), iOct = p("oct"), iPunch = p("punch"), iPDec = p("pDec"), iClick = p("click"), iTone = p("tone"), iRumble = p("rumble");
    Glide oct, tone, rumble; Svf lp; float lpFreq = 0, lfoFrom = 0, lfoTo = 0; float fk = 1; int pos = 0;    // pos: frames since the last control()
    Glide* glideFor(int i) { return i == iOct ? &oct : i == iTone ? &tone : i == iRumble ? &rumble : nullptr; }
public:
    explicit SubBass(const ModuleDef& d) : SynthBase(d, .28f, 8), o(voices.size()) { stdWave(0); for (int i = 0; i < 4; i++) waves[i] = shapeWave(i); }
    void prepared() override {
        oct.time(.012, sr); tone.time(.015, sr); rumble.time(.015, sr); lp.reset(); lpFreq = 0; lfoFrom = lfoTo = 0; pos = 0; fk = followCoef(sr);
        noiseBuf.resize((size_t)(2 * sr)); Rng g(77); for (auto& x : noiseBuf) x = g.bi();
    }
    void setParam(int i, float x, bool now) override { SynthBase::setParam(i, x, now); if (auto* s = glideFor(i)) s->set(x, now); }
    void control() override {
        pos = 0; oct.step(); tone.step(); rumble.step(); lfoFrom = lfoTo; lfoTo = lfoVal;
        if (tone.to != lpFreq) { lpFreq = tone.to; lp.set(Svf::LP, lpFreq, -3, 0, sr); }
        for (size_t i = 0; i < voices.size(); i++) {
            if (!voices[i].used) continue; auto& q = o[i];
            if (follow(q.tune, par(iTune), fk)) q.mult = std::exp2(q.tune / 12) * .5f;
            const float before = q.punchAmt; if (follow(q.punchAmt, par(iPunch), fk) && before > 0) q.punch.scale(q.punchAmt / before);
            if (follow(q.punchDec, par(iPDec), fk)) q.punch.retime(q.punchDec / 3, sr);
            const int shape = clampv((int)par(iShape), 0, 3); if (q.xf.left == 0 && shape != q.shape) { q.oldShape = q.shape; q.shape = shape; q.xf.start(sr); }
        }
    }
    void startVoice(int i, bool legato) override {
        if (legato) return; auto& q = o[(size_t)i]; q = {};
        q.shape = clampv((int)par(iShape), 0, 3); q.tune = par(iTune); q.mult = std::exp2(q.tune / 12) * .5f;
        q.punchAmt = par(iPunch); q.punchDec = par(iPDec);
        q.punch.start(par(iPunch) * 100, par(iPDec) / 3, sr);
        q.click = par(iClick) * 1.3f; q.clickK = (float)std::exp(-1 / (.003 * sr)); q.bp.set(Svf::BP, 2400, .6f, 0, sr);
        q.noise = (uint32_t)std::llround(std::fmod((double)counter * .37, 1.7) * sr);
    }
    bool renderVoice(int i, const VoiceBlock& b, float* l, float* r) override {
        auto& q = o[(size_t)i]; const float f = b.freq * q.mult, dt = 1 / (float)sr; const auto t = waves[q.shape]->tab(f, sr), ts = stdWave(0).tab(f * 2, sr);
        const bool fading = q.xf.left > 0; const auto told = waves[fading ? q.oldShape : q.shape]->tab(f, sr);
        float old[kChunk];   // previous waveform while it fades out
        for (int k = 0; k < b.n; k++) {
            const float ratio = q.punch.next();
            float x = Wave::read(t, q.ph); if (fading) old[k] = (Wave::read(told, q.ph) - x) * q.xf.old(k); q.ph += f * ratio * dt; q.ph -= (float)(int)q.ph;
            x += oct.at(pos + k) * .5f * Wave::read(ts, q.octPh); q.octPh += 2 * f * ratio * dt; q.octPh -= (float)(int)q.octPh;
            if (q.click > 1e-5f) { x += q.click * q.bp.tick(noiseBuf[q.noise++ % noiseBuf.size()]); q.click *= q.clickK; }
            l[k] = x;
        }
        if (fading) for (int k = 0; k < b.n; k++) l[k] += old[k];
        q.xf.advance(b.n);
        std::copy(l, l + b.n, r); return true;
    }
    void post(float* l, float* r, int n) override {
        lp.process(l, r, n);
        for (auto* c : { lp.c1, lp.c2 }) for (int k = 0; k < 2; k++) if (std::abs(c[k]) < 1e-20f) c[k] = 0;
        if (rumble.from > 1e-5f || rumble.to > 1e-5f) for (int k = 0; k < n; k++) {   // tremolo, ramped between the chunk values of the LFO
            const float ru = rumble.at(pos + k), lfo = lfoFrom + (lfoTo - lfoFrom) * (float)(pos + k + 1) / (float)kChunk, g = 1 - ru * .5f + ru * .5f * lfo; l[k] *= g; r[k] *= g;
        }
        pos += n;
    }
};
}
std::unique_ptr<Instrument> make_subbass(const ModuleDef& d) { return std::make_unique<SubBass>(d); }
}
