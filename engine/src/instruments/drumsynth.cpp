// Drum Synth: body, FM, noise, metal and click layers with eight models. Port of js/audio/instruments/drumsynth.js.
#include "ramp.h"
namespace tk {
namespace {
constexpr float kBody[8][2][2] = { { { 1, 1 } }, { { 1, 1 }, { 1.72f, .6f } }, { { 1, .5f } }, { { 1, .3f } }, { { 1, .3f } }, { { 1, 1 }, { 1.59f, .3f } }, { { 1, .7f }, { 1.482f, .7f } }, { { 1, 1 }, { 2.76f, .4f } } };
constexpr Svf::Type kNoiseType[8] = { Svf::LP, Svf::HP, Svf::BP, Svf::HP, Svf::HP, Svf::BP, Svf::BP, Svf::BP };
constexpr float kMetal[6] = { 1, 1.483f, 1.8f, 2.546f, 2.63f, 3.897f };
class DrumSynth final : public SynthBase {
    struct V {
        int model, seg; float k, f0, fk, ph[2], modPh, mph[6], fm, click, clickK, burst, clapE, clapDec, clapK, clapY; uint32_t age, noise, life, t; float freq, pEnv, pDec, dec, nDec, fmAmt, total, burstMs; Punch punch;
        bool body, noisy, metal; Env bodyEnv, modEnv, noiseEnv, metalEnv; Svf nf, hp1, hp2, bp;
    };
    std::vector<V> o; std::vector<float> noiseBuf;
    const int iModel = p("model"), iFreq = p("freq"), iPEnv = p("pEnv"), iPDec = p("pDec"), iBody = p("body"), iDec = p("dec"), iFm = p("fm"), iNoise = p("noise"), iNDec = p("nDec"), iNFreq = p("nFreq"),
              iNRes = p("nRes"), iMetal = p("metal"), iMFreq = p("mFreq"), iBurst = p("burst"), iClick = p("click"), iHp = p("hp");
    Glide body, noise, metal, nFreq, nRes, hp; Svf out; float setHp = -1, fk = 1; int pos = 0;    // pos: frames since the last control()
    Glide* glideFor(int i) { return i == iBody ? &body : i == iNoise ? &noise : i == iMetal ? &metal : i == iNFreq ? &nFreq : i == iNRes ? &nRes : i == iHp ? &hp : nullptr; }
    void setFilters(V& q) const {
        const auto type = kNoiseType[q.model];
        if (q.noisy) q.nf.set(type, std::min(20000.f, nFreq.to * std::sqrt(q.k)), type == Svf::BP ? .5f + nRes.to * 6 : nRes.to * 18, 0, sr);
        if (q.metal) { const float f = std::min(18000.f, nFreq.to * .95f); q.hp1.set(Svf::HP, f, 1, 0, sr); q.hp2.set(Svf::HP, f, 1, 0, sr); }
    }
    /** the four bursts of the clap, then its tail */
    float clap(V& q) const {
        const float t = (float)q.age, a = .0012f * (float)sr, b = q.burst, tail = 3 * b + .003f * (float)sr;
        const int i = std::min(3, (int)(t / b)); const float x = t - (float)i * b;
        if (x < a) { const float from = i ? .05f : 0.f; return q.clapY = from + (1 - from) * x / a; }
        if (i != q.seg) { q.seg = i; const float at = (float)i * b + a; q.clapE = std::exp(-(std::ceil(at) - at) / (b / 4)); }   // decay at the first sample past the ramp
        if (i < 3) { const float y = .05f + .95f * q.clapE; q.clapE *= q.clapDec; return q.clapY = y; }
        if (t < tail) return q.clapY = 1;
        const float y = q.clapY; q.clapY *= q.clapK; return y;
    }
public:
    explicit DrumSynth(const ModuleDef& d) : SynthBase(d, .28f, 16), o(voices.size()) { stdWave(0); }
    void prepared() override {
        for (auto* s : { &body, &noise, &metal, &nFreq, &nRes, &hp }) s->time(.012, sr); fk = followCoef(sr);
        out.reset(); setHp = -1; pos = 0; noiseBuf.resize((size_t)(2 * sr)); Rng g(77); for (auto& x : noiseBuf) x = g.bi();
    }
    void setParam(int i, float x, bool now) override { SynthBase::setParam(i, x, now); if (auto* s = glideFor(i)) s->set(x, now); }
    void control() override {
        pos = 0; for (auto* s : { &body, &noise, &metal, &nFreq, &nRes, &hp }) s->step();
        for (size_t i = 0; i < o.size(); i++) if (voices[i].used) follows(o[i]);
        if (nFreq.moving() || nRes.moving()) for (size_t i = 0; i < o.size(); i++) if (voices[i].used) setFilters(o[i]);
        if (hp.to != setHp) { setHp = hp.to; out.set(Svf::HP, setHp, 0, 0, sr); }
    }
    /** seconds until the last layer has died away */
    float lifeOf(const V& q) const {
        float life = .03f;
        if (q.body || q.metal) life = std::max(life, q.dec * 2.1f);
        if (q.noisy) life = std::max(life, q.model == 2 ? 3 * q.burstMs / 1000 + q.nDec * 2.1f : q.nDec * 2.1f);
        return life;
    }
    /** an envelope as a note would have it t frames after its start, for a layer that is switched on while the hit rings */
    void startAged(Env& e, float a, float d, uint32_t t) const {
        e.start(a, d, 0, .005, sr); const int attack = e.left;
        if (t >= (uint32_t)attack) { e.y = std::pow(e.kd, (float)(t - (uint32_t)attack)); e.st = Env::Hold; } else for (uint32_t k = 0; k < t; k++) e.next();
    }
    void startBody(V& q, uint32_t t) {
        q.body = true; startAged(q.bodyEnv, .0012f, q.dec, t);
        q.punch.start(q.pEnv * 100, q.pDec / 3, sr); if (t) q.punch.scale(std::exp(-(float)t / (std::max(1e-3f, q.pDec) / 3 * (float)sr)));
    }
    void startNoise(V& q, uint32_t t) {
        q.noisy = true;
        if (q.model == 2) {
            q.burstMs = par(iBurst); q.burst = q.burstMs / 1000 * (float)sr; q.clapK = (float)std::exp(-1 / (q.nDec / 4 * sr)); q.seg = -1; q.clapDec = std::exp(-4 / q.burst); q.age = t;
            const float tail = 3 * q.burst + .003f * (float)sr; q.clapY = (float)t > tail ? std::pow(q.clapK, (float)t - tail) : 0;
        } else startAged(q.noiseEnv, .0012f, q.nDec, t);
    }
    /** settings of a ringing hit follow their knobs; the level knobs glide separately */
    void follows(V& q) {
        const float total = q.total;
        if (follow(q.freq, par(iFreq), fk)) q.fk = q.freq * q.k;
        const float pe = q.pEnv;
        if (follow(q.pEnv, par(iPEnv), fk) && pe > 0) q.punch.scale(q.pEnv / pe);
        if (follow(q.pDec, par(iPDec), fk)) q.punch.retime(q.pDec / 3, sr);
        if (follow(q.dec, par(iDec), fk)) { q.bodyEnv.rates(q.dec, .005, sr); q.metalEnv.rates(q.dec, .005, sr); q.modEnv.rates(q.dec * .6f, .005, sr); }
        if (follow(q.nDec, par(iNDec), fk)) { q.noiseEnv.rates(q.nDec, .005, sr); if (q.noisy) q.clapK = (float)std::exp(-1 / (q.nDec / 4 * sr)); }
        // layers that were off when the hit started join with the envelope they would have by now
        if (!q.body && par(iBody) > 0) startBody(q, q.t);
        if (!q.noisy && par(iNoise) > 0) { startNoise(q, q.t); setFilters(q); }
        if (!q.metal && par(iMetal) > 0) { q.metal = true; startAged(q.metalEnv, .0012f, q.dec, q.t); setFilters(q); }
        const float fm = par(iFm);
        if (q.body && fm > 0 && q.fm == 0 && q.fmAmt == 0) startAged(q.modEnv, .001f, q.dec * .6f, q.t);
        follow(q.fm, fm, fk); q.fmAmt = std::max(q.fmAmt, q.fm);
        q.total = lifeOf(q); if (q.total != total) q.life = (uint32_t)((float)q.life * q.total / total);   // time left scales with the length
    }
    bool ownEnvelope(float& longest) override { longest = 0; return true; }
    void noteOff(int64_t) override {}                                   // one shot: the note length is ignored, as in the web version
    void startVoice(int i, bool) override {
        auto& q = o[(size_t)i]; const auto& x = voices[(size_t)i]; q = {};
        q.model = clampv((int)par(iModel), 0, 7); q.k = std::exp2((x.key - 60) / 12); q.f0 = std::exp2(x.lfTo); q.fk = par(iFreq) * q.k;
        q.freq = par(iFreq); q.pEnv = par(iPEnv); q.pDec = par(iPDec); q.dec = par(iDec); q.nDec = par(iNDec);
        if (par(iBody) > 0) {
            startBody(q, 0); q.fm = q.fmAmt = par(iFm); if (q.fm > 0) q.modEnv.start(.001f, q.dec * .6f, 0, .005, sr);
        }
        if (par(iNoise) > 0) startNoise(q, 0);
        if (par(iMetal) > 0) { q.metal = true; q.metalEnv.start(.0012f, q.dec, 0, .005, sr); }
        q.click = par(iClick) * 1.6f; q.clickK = (float)std::exp(-1 / (.0022 * sr)); q.bp.set(Svf::BP, 3200, .6f, 0, sr);
        q.noise = (uint32_t)std::llround(std::fmod((double)counter * .37, 1.7) * sr);
        q.total = lifeOf(q); q.life = (uint32_t)(q.total * sr); setFilters(q);
    }
    bool renderVoice(int i, const VoiceBlock& b, float* l, float* r) override {
        auto& q = o[(size_t)i]; std::fill(l, l + b.n, 0.f);
        const float dt = 1 / (float)sr, bend = b.freq / q.f0, nyq = (float)sr * .5f;
        float src[kChunk]; for (int k = 0; k < b.n; k++) src[k] = noiseBuf[(q.noise + (uint32_t)k) % noiseBuf.size()];
        q.noise += (uint32_t)b.n;
        if (q.body) {
            const float f = q.fk * bend, fMod = f * 1.41f, depth = fMod * q.fm * 6; const Wave& w = stdWave(q.model == 6 ? 3 : 0);
            const int parts = kBody[q.model][1][1] > 0 ? 2 : 1; Wave::Tab t[2] = { w.tab(f, sr), w.tab(f * kBody[q.model][1][0], sr) }; const auto tm = stdWave(0).tab(fMod, sr);
            for (int k = 0; k < b.n; k++) {
                const float ratio = q.punch.next();
                float fm = 0; if (q.fm > 0) { fm = Wave::read(tm, q.modPh) * q.modEnv.next() * depth; q.modPh += fMod * dt; q.modPh -= (float)(int)q.modPh; }
                float s = 0;
                for (int j = 0; j < parts; j++) {
                    s += kBody[q.model][j][1] * Wave::read(t[j], q.ph[j]);
                    const float hz = clampv((f * kBody[q.model][j][0] + (j ? 0 : fm)) * ratio, -nyq, nyq);   // FM drives the first partial only
                    q.ph[j] += hz * dt; q.ph[j] -= std::floor(q.ph[j]); if (q.ph[j] >= 1) q.ph[j] = 0;
                }
                l[k] += s * body.at(pos + k) * q.bodyEnv.next();
            }
        }
        if (q.noisy) {
            if (q.model == 2) for (int k = 0; k < b.n; k++, q.age++) l[k] += q.nf.tick(src[k]) * noise.at(pos + k) * clap(q);
            else for (int k = 0; k < b.n; k++) l[k] += q.nf.tick(src[k]) * noise.at(pos + k) * q.noiseEnv.next();
        }
        if (q.metal) {
            float sum[kChunk] = {};
            for (int j = 0; j < 6; j++) { const float f = par(iMFreq) * q.k * kMetal[j] * bend, inc = f * dt; const auto t = stdWave(3).tab(f, sr); float ph = q.mph[j]; for (int k = 0; k < b.n; k++) { sum[k] += Wave::read(t, ph); ph += inc; ph -= (float)(int)ph; } q.mph[j] = ph; }
            for (int k = 0; k < b.n; k++) l[k] += q.hp2.tick(q.hp1.tick(sum[k] * .45f)) * metal.at(pos + k) * .9f * q.metalEnv.next();
        }
        if (q.click > 1e-5f) for (int k = 0; k < b.n; k++) { l[k] += q.click * q.bp.tick(src[k]); q.click *= q.clickK; }
        std::copy(l, l + b.n, r);
        q.life -= std::min(q.life, (uint32_t)b.n); q.t += (uint32_t)b.n;
        return q.life > 0;
    }
    void post(float* l, float* r, int n) override {
        out.process(l, r, n);
        for (auto* c : { out.c1, out.c2 }) for (int k = 0; k < 2; k++) if (std::abs(c[k]) < 1e-20f) c[k] = 0;
        pos += n;
    }
};
}
std::unique_ptr<Instrument> make_drumsynth(const ModuleDef& d) { return std::make_unique<DrumSynth>(d); }
}
