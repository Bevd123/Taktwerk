// Slicer: plays the slices of a loop from key 60 upwards. Port of js/audio/instruments/slicer.js.
#include "sample_voice.h"
#include "tk/stretch.h"
#include "json.hpp"

namespace tk {
namespace {
/** loop length in quarter notes: known for built-ins, else the power of two that lands nearest to 80..170 BPM */
double beatsOf(const Sample& s) {
    if (s.bars > 0) return s.bars * 4;
    double best = 4, bd = 9;
    for (double q : { 1, 2, 4, 8, 16, 32, 64 }) { const double d = std::abs(std::log2(q * 60 / s.seconds() / 118)); if (d < bd) { bd = d; best = q; } }
    return best;
}

class Slicer final : public SynthBase {
    struct Play {                                      // nom/end/fade: source frames at the unbent pitch, so tune fades move the slice end along
        SampleCursor c; double ratio = 0, f0 = 1, loopBpm = 0 /* 0 = no tempo fit */, bpm = 0, fine = 0, t = 0, nom = 0, end = 0, fade = 1, decayAt = 0, decayEnd = 0;
        float tune = 0, decay = 0; Env env; bool one = false, released = false;
    };
    std::vector<Play> play; std::vector<double> slices; SamplePtr fwd, bwd; double bpm = 130; Smooth sTune, sDecay;
    const int iFit = p("fit"), iTune = p("tune"), iOne = p("one"), iRev = p("rev"), iA = p("a"), iD = p("d");
public:
    explicit Slicer(const ModuleDef& d) : SynthBase(d, .3f, 24), play(voices.size()) { endsAtStart = true; }
    void setTempo(double t) override { bpm = t; }
    void setData(std::string_view json, const SampleBank& bank) override {
        const auto j = nlohmann::json::parse(json, nullptr, false);
        fwd = j.is_object() && j.contains("sample") && j["sample"].is_string() ? bank.get(j["sample"].get<std::string>()) : nullptr;
        bwd = clipSample(fwd, true, false, 1, 0);
        slices.clear();
        if (j.is_object() && j.contains("slices") && j["slices"].is_array()) for (const auto& q : j["slices"]) if (q.is_number()) slices.push_back(q.get<double>());
        if (slices.empty()) slices.push_back(0);
        for (auto& x : voices) x.used = false;
    }
    void noteOff(int64_t id) override { whileReleased(voices, [&](size_t i) { return play[i].one; }, [&] { SynthBase::noteOff(id); }); }
    void setParam(int i, float x, bool now) override {
        SynthBase::setParam(i, x, now);
        if (i == iTune) now ? sTune.snap(x) : sTune.set(x);
        if (i == iD) now ? sDecay.snap(x) : sDecay.set(x);
    }
protected:
    void prepared() override { sTune.time(.012, sr / kChunk); sDecay.time(.012, sr / kChunk); snapVoiceParams(); }
    void startVoice(int i, bool) override {
        auto& q = play[(size_t)i]; q = {}; const auto& x = voices[(size_t)i];
        const float pos = x.key - 60; const int n = (int)pos;
        if (!fwd || fwd->frames() < 2 || pos < 0 || (float)n != pos || n >= (int)slices.size()) return;
        const double dur = fwd->seconds();
        double a = slices[(size_t)n] * dur, e = (n + 1 < (int)slices.size() ? slices[(size_t)n + 1] : 1.0) * dur;
        bool alone = true; for (size_t j = 0; j < voices.size(); j++) alone &= (int)j == i || !voices[j].used;
        if (alone) snapVoiceParams();                  // nothing sounds, so a pending fade has nothing to smooth
        q.loopBpm = par(iFit) > .5f ? beatsOf(*fwd) * 60 / dur : 0;
        const float fine = std::exp2(x.lfTo) / keyFreq(x.key);
        q.f0 = std::exp2(std::log2(keyFreq(x.key) * fine)); q.fine = std::log2(fine);
        const Sample* s = fwd.get();
        if (par(iRev) > .5f) { const double b = dur - e; e = dur - a; a = b; s = bwd.get(); }
        q.c.s = s; q.c.pos = std::max(0.0, a) * s->sampleRate; q.one = par(iOne) > .5f;
        q.end = (e - a) * s->sampleRate; setRate(q, sTune.y); q.fade = .004 * sr * q.ratio;
        q.env.st = Env::Hold; q.env.y = 1; q.env.s = 0; q.decayAt = std::max(par(iA), .0015f) * sr;
        q.decay = sDecay.y; q.decayEnd = kNever;
        if (q.decay <= kFull) { q.env.rates(q.decay, .03, sr); q.decayEnd = std::max(par(iA) + q.decay * 2.2, .01) * sr; }
        else q.env.kd = 1;
    }
    void releaseVoice(int i) override { auto& q = play[(size_t)i]; q.released = true; q.env.kd = 1; }      // the release takes over from the decay
    void control() override {
        const float tune = sTune.skip(1), decay = sDecay.skip(1);
        for (size_t i = 0; i < voices.size(); i++) {
            auto& q = play[i]; if (!voices[i].used || !q.c.s) continue;
            if (tune != q.tune || (q.loopBpm > 0 && bpm != q.bpm)) {   // tempo is not smoothed: a lag would drift off the grid
                setRate(q, tune);
                const double left = q.end - q.nom; if (left > q.fade) q.fade = std::min(.004 * sr * q.ratio, left);   // a running end fade is left alone
            }
            if (decay != q.decay && !q.released) setDecay(q, decay);
        }
    }
    bool renderVoice(int i, const VoiceBlock& b, float* l, float* r) override {
        auto& q = play[(size_t)i];
        if (!q.c.s || q.nom >= q.end || q.t >= q.decayEnd) { std::fill(l, l + b.n, 0.f); std::fill(r, r + b.n, 0.f); return false; }
        q.c.render(l, r, b.n, q.ratio * (b.freq / q.f0));
        for (int k = 0; k < b.n; k++) {
            const double t = q.t + k;
            if (t > q.decayAt) q.env.next();
            const float g = t >= q.decayEnd ? 0.f : q.env.y * (float)clampv((q.end - q.nom) / q.fade, 0.0, 1.0);
            l[k] *= g; r[k] *= g; q.nom += q.ratio;
        }
        q.t += b.n;
        return true;
    }
private:
    static constexpr float kFull = 5.9f;               // above this the slice plays without decay
    static constexpr double kNever = 1e300;
    void snapVoiceParams() { sTune.snap(v[(size_t)iTune]); sDecay.snap(v[(size_t)iD]); }
    void setRate(Play& q, float tune) const {
        q.tune = tune; q.bpm = bpm; const double fit = q.loopBpm > 0 ? bpm / q.loopBpm : 1;
        q.ratio = std::max(.05, fit * std::exp2(tune / 12.0 + q.fine)) * q.c.s->sampleRate / sr;
    }
    /** the time left scales with the decay time, so the level at which the voice is cut stays the same */
    void setDecay(Play& q, float decay) const {
        if (decay > kFull) { q.env.kd = 1; q.decayEnd = kNever; }
        else {
            q.env.rates(decay, .03, sr);
            q.decayEnd = q.t + (q.decayEnd == kNever ? 2.2 * decay * sr : (q.decayEnd - q.t) * decay / q.decay);
        }
        q.decay = decay;
    }
};
}
std::unique_ptr<Instrument> make_slicer(const ModuleDef& d) { return std::make_unique<Slicer>(d); }
}
