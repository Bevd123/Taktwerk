// Drum pads: 16 sample pads with choke groups and per-pad settings. Port of js/audio/instruments/drumpad.js.
#include "sample_voice.h"
#include "json.hpp"

namespace tk {
namespace {
class DrumPad final : public SynthBase {
    struct Pad { SamplePtr s; int key = -1, cut = 0; float vol = .8f, pan = 0, tune = 0; };
    struct Play {                                      // g/to = pan matrix ll, rl, lr, rr: current and target
        SampleCursor c; double ratio = 0, f0 = 1, fine = 0, decayEnd = 0; float padTune = 0, padPan = 0, vol = 0, tune = 0, decay = 0, width = 0;
        float g[4] = {}, to[4] = {}; Env env; int cut = 0; int64_t t = 0, decayAt = 0;
    };
    std::vector<Pad> pads; std::vector<Play> play;
    const int iTune = p("tune"), iDecay = p("decay"), iTone = p("tone"), iPunch = p("punch"), iWidth = p("width");
    Smooth tone, punch, sTune, sDecay, sWidth; Svf peak, low; float setTone = -1, setPunch = -1, panK = 1;
public:
    explicit DrumPad(const ModuleDef& d) : SynthBase(d, .3f, 32), play(voices.size()) { endsAtStart = true; }
    void setData(std::string_view json, const SampleBank& bank) override {
        pads.clear(); for (auto& x : voices) x.used = false;
        const auto j = nlohmann::json::parse(json, nullptr, false);
        if (!j.is_object() || !j.contains("pads") || !j["pads"].is_array()) return;
        for (const auto& q : j["pads"]) {
            if (!q.is_object()) continue;
            auto num = [&](const char* k, float def) { return q.contains(k) && q[k].is_number() ? q[k].get<float>() : def; };
            Pad d; d.key = (int)num("key", -1); d.cut = (int)num("cut", 0); d.vol = num("vol", .8f); d.pan = num("pan", 0); d.tune = num("tune", 0);
            if (q.contains("sample") && q["sample"].is_string()) d.s = bank.get(q["sample"].get<std::string>());
            pads.push_back(std::move(d));
        }
    }
    void noteOff(int64_t) override {}                  // pads are one-shots
protected:
    void prepared() override {
        tone.time(.015, sr / kChunk); punch.time(.015, sr / kChunk); tone.snap(v[(size_t)iTone]); punch.snap(v[(size_t)iPunch]);
        for (auto* s : { &sTune, &sDecay, &sWidth }) s->time(.012, sr / kChunk);
        snapVoiceParams(); panK = (float)(1 - std::exp(-1 / (.003 * sr)));
        peak.reset(); low.reset(); setTone = setPunch = -1;
    }
    void setParam(int i, float x, bool now) override {
        SynthBase::setParam(i, x, now);
        for (auto [index, s] : { std::pair { iTone, &tone }, { iPunch, &punch }, { iTune, &sTune }, { iDecay, &sDecay }, { iWidth, &sWidth } })
            if (i == index) now ? s->snap(x) : s->set(x);
    }
    bool ownEnvelope(float& longest) override { longest = .03f; return true; }
    void startVoice(int i, bool) override {
        auto& q = play[(size_t)i]; q = {}; const auto& x = voices[(size_t)i];
        const Pad* d = nullptr; for (const auto& c : pads) if ((float)c.key == x.key) { d = &c; break; }
        if (!d || !d->s || d->s->frames() < 2) return;
        q.cut = d->cut;
        if (q.cut) for (size_t j = 0; j < voices.size(); j++) { auto& o = voices[j]; if ((int)j != i && o.used && !o.dying && play[j].cut == q.cut) { o.dying = true; o.held = false; o.amp.kill(sr); } }
        bool alone = true; for (size_t j = 0; j < voices.size(); j++) alone &= (int)j == i || !voices[j].used;
        if (alone) snapVoiceParams();                  // nothing sounds, so a pending fade has nothing to smooth
        const float fine = std::exp2(x.lfTo) / keyFreq(x.key);
        q.f0 = std::exp2(std::log2(keyFreq(x.key) * fine)); q.fine = std::log2(fine);
        q.c.s = d->s.get(); q.padTune = d->tune; q.padPan = d->pan; q.vol = volToGain(d->vol);
        setRate(q, sTune.y); setPan(q, sWidth.y); std::copy(q.to, q.to + 4, q.g);
        q.env.st = Env::Hold; q.env.y = 1; q.env.s = 0; q.decayAt = (int64_t)(.0015 * sr);
        q.decay = sDecay.y; q.decayEnd = kNever;
        if (q.decay <= kFull) { q.env.rates(q.decay, .03, sr); q.decayEnd = (double)(int64_t)(std::max(.0009 + q.decay * 2.2, .01) * sr) + 1; }
        else q.env.kd = 1;
    }
    bool renderVoice(int i, const VoiceBlock& b, float* l, float* r) override {
        auto& q = play[(size_t)i];
        if (!q.c.s || q.t >= q.decayEnd || q.c.pos >= q.c.s->frames()) { std::fill(l, l + b.n, 0.f); std::fill(r, r + b.n, 0.f); return false; }
        q.c.render(l, r, b.n, q.ratio * (b.freq / q.f0));
        for (int k = 0; k < b.n; k++, q.t++) {
            for (int c = 0; c < 4; c++) q.g[c] += panK * (q.to[c] - q.g[c]);
            if (q.t > q.decayAt) q.env.next();
            const float g = q.t < q.decayEnd ? q.vol * q.env.y : 0.f, x = l[k], y = r[k];
            l[k] = (x * q.g[0] + y * q.g[1]) * g; r[k] = (x * q.g[2] + y * q.g[3]) * g;
        }
        return true;
    }
    void control() override {                          // fixed grid, so block splits cannot change the glide
        const float f = tone.skip(1), g = punch.skip(1);
        if (f != setTone) { low.set(Svf::LP, f, -3, 0, sr); setTone = f; }
        if (g != setPunch) { peak.set(Svf::Peak, 95, .8f, g, sr); setPunch = g; }
        const float tune = sTune.skip(1), decay = sDecay.skip(1), width = sWidth.skip(1);
        for (size_t i = 0; i < voices.size(); i++) {
            auto& q = play[i]; if (!voices[i].used || !q.c.s) continue;
            if (tune != q.tune) setRate(q, tune);
            if (width != q.width) setPan(q, width);
            if (decay != q.decay) setDecay(q, decay);
        }
        for (auto* q : { &peak, &low }) for (float* z : { &q->c1[0], &q->c1[1], &q->c2[0], &q->c2[1] }) if (std::abs(*z) < 1e-18f) *z = 0;   // no denormals in the tails
    }
    void post(float* l, float* r, int n) override { peak.process(l, r, n); low.process(l, r, n); }
private:
    static constexpr float kFull = 7.9f;               // above this the sample plays without decay
    static constexpr double kNever = 1e300;
    void snapVoiceParams() { sTune.snap(v[(size_t)iTune]); sDecay.snap(v[(size_t)iDecay]); sWidth.snap(v[(size_t)iWidth]); }
    void setRate(Play& q, float tune) const { q.tune = tune; q.ratio = std::exp2((q.padTune + tune) / 12.0 + q.fine) * q.c.s->sampleRate / sr; }
    /** mono samples are panned like a mono source, stereo samples like StereoPannerNode */
    static void setPan(Play& q, float width) {
        q.width = width; const float p = clampv(q.padPan * width, -1.f, 1.f); float a, b;
        auto set = [&](float ll, float rl, float lr, float rr) { q.to[0] = ll; q.to[1] = rl; q.to[2] = lr; q.to[3] = rr; };
        if (q.c.s->ch[1].empty()) { panGains(p, a, b); set(a, 0, 0, b); }
        else if (p == 0) set(1, 0, 0, 1);
        else { const float x = (p < 0 ? p + 1 : p) * kPi / 2; a = std::cos(x); b = std::sin(x); if (p < 0) set(1, a, 0, b); else set(a, 0, b, 1); }
    }
    /** the time left scales with the decay time, so the level at which the voice is cut stays the same */
    void setDecay(Play& q, float decay) const {
        if (decay > kFull) { q.env.kd = 1; q.decayEnd = kNever; }
        else {
            q.env.rates(decay, .03, sr);
            q.decayEnd = (double)q.t + (q.decayEnd == kNever ? 2.2 * decay * sr : (q.decayEnd - (double)q.t) * decay / q.decay);
        }
        q.decay = decay;
    }
};
}
std::unique_ptr<Instrument> make_drumpad(const ModuleDef& d) { return std::make_unique<DrumPad>(d); }
}
