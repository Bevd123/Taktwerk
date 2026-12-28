// Sampler: one sample across the keyboard with region, loop, envelopes, filter and LFO. Port of js/audio/instruments/sampler.js.
#include "sample_voice.h"
#include "ramp.h"
#include "tk/stretch.h"
#include "json.hpp"

namespace tk {
namespace {
class Sampler final : public SynthBase {
    struct Play {                                      // nom/end/fade: source frames at the unbent pitch, so pitch fades move the end along
        SampleCursor c; double ratio = 0, f0 = 1, t = 0, nom = 0, end = 0, fade = 1, quietAt = 1e30; float key = 60, noteCents = 0, root = 0, tune = 0, fine = 0; bool one = false; float start = 0, stop = 1, lStart = 0, lXf = 0; SampleCursor was; XFade xf;
    };
    std::vector<Play> play; SamplePtr fwd, bwd; Smooth sRoot, sTune, sFine;
    const int iStart = p("start"), iEnd = p("end"), iOne = p("one"), iRev = p("rev"), iLoop = p("loop"), iLStart = p("lStart"), iLXf = p("lXf"), iRoot = p("root"), iTune = p("tune"), iFine = p("fine"), iA = p("a"), iD = p("d"), iS = p("s"), iMono = p("mono");
public:
    explicit Sampler(const ModuleDef& d) : SynthBase(d, .3f, 24), play(voices.size()) { endsAtStart = true; }
    void setData(std::string_view json, const SampleBank& bank) override {
        const auto j = nlohmann::json::parse(json, nullptr, false);
        fwd = j.is_object() && j.contains("sample") && j["sample"].is_string() ? bank.get(j["sample"].get<std::string>()) : nullptr;
        bwd = clipSample(fwd, true, false, 1, 0);
        for (auto& x : voices) x.used = false;          // no voice may keep pointing into the old sample
    }
    void noteOn(const Note& n) override {
        if ((int)par(iMono) == 2) whileReleased(voices, [&](size_t i) { return play[i].one; }, [&] { SynthBase::noteOn(n); });
        else SynthBase::noteOn(n);
    }
    void noteOff(int64_t id) override { whileReleased(voices, [&](size_t i) { return play[i].one; }, [&] { SynthBase::noteOff(id); }); }
    void setParam(int i, float x, bool now) override {
        SynthBase::setParam(i, x, now);
        for (auto [index, s] : { std::pair { iRoot, &sRoot }, { iTune, &sTune }, { iFine, &sFine } }) if (i == index) now ? s->snap(x) : s->set(x);
    }
protected:
    void prepared() override { for (auto* s : { &sRoot, &sTune, &sFine }) s->time(.012, sr / kChunk); snapPitch(); }
    void control() override {
        const float root = sRoot.skip(1), tune = sTune.skip(1), fine = sFine.skip(1);
        for (size_t i = 0; i < voices.size(); i++) {
            if (voices[i].used && play[i].c.s) followRegion(play[i]);
            auto& q = play[i]; if (!voices[i].used || !q.c.s || (root == q.root && tune == q.tune && fine == q.fine)) continue;
            setRate(q);
            const double left = q.end - q.nom; if (left > q.fade + 1e-6) q.fade = std::min(.005 * sr * q.ratio, left);   // a running end fade is left alone
        }
    }
    void startVoice(int i, bool legato) override {
        if (legato) return;                            // the sample keeps running and only changes pitch
        auto& q = play[(size_t)i]; q = {}; const auto& x = voices[(size_t)i];
        const Sample* s = (par(iRev) > .5f ? bwd : fwd).get(); if (!s || s->frames() < 2) return;
        const double dur = s->seconds(), rate = s->sampleRate;
        q.start = par(iStart); q.stop = par(iEnd); q.lStart = par(iLStart); q.lXf = par(iLXf);
        const double st0 = std::max(0.0, std::min((double)q.start, q.stop - .002) * dur), s1 = std::max((double)q.stop, .002) * dur;
        const float fine = (x.lf == x.lfTo ? std::exp2(x.lf) : std::exp2(x.lfTo)) / keyFreq(x.key);   // includes the note's fine tune
        q.f0 = std::exp2(std::log2(keyFreq(x.key) * fine));
        bool alone = true; for (size_t j = 0; j < voices.size(); j++) alone &= (int)j == i || !voices[j].used;
        if (alone) snapPitch();                        // nothing sounds, so a pending fade has nothing to smooth
        q.key = x.key; q.noteCents = std::log2(fine) * 1200; q.c.s = s; q.c.pos = st0 * rate; setRate(q);
        const bool loop = par(iLoop) > .5f; q.one = !loop && par(iOne) > .5f;
        q.end = 1e300;
        if (loop) setLoop(q.c, q);
        else { q.end = (s1 - st0) * rate; q.fade = .005 * sr * q.ratio; }
        if (par(iS) < .0004f) q.quietAt = std::max((std::max(.0009, (double)par(iA)) + par(iD) * 2.2) * sr, .01 * sr);
    }
    bool renderVoice(int i, const VoiceBlock& b, float* l, float* r) override {
        auto& q = play[(size_t)i];
        if (par(iS) >= .0004f) q.quietAt = 1e30;      // sustain was faded up on a sounding note: it must not be cut off
        if (!q.c.s || q.nom >= q.end || q.t >= q.quietAt) { std::fill(l, l + b.n, 0.f); std::fill(r, r + b.n, 0.f); return false; }
        q.c.render(l, r, b.n, q.ratio * (b.freq / q.f0));
        if (q.xf.left > 0) fadeOld(q, l, r, b.n, q.ratio * (b.freq / q.f0));
        if (q.nom + b.n * q.ratio > q.end - q.fade || q.t + b.n > q.quietAt)
            for (int k = 0; k < b.n; k++) { const float g = q.t + k >= q.quietAt ? 0.f : (float)clampv((q.end - (q.nom + k * q.ratio)) / q.fade, 0.0, 1.0); l[k] *= g; r[k] *= g; }
        q.t += b.n; q.nom += b.n * q.ratio;
        return true;
    }
private:
    void fadeOld(Play& q, float* l, float* r, int n, double step) const {
        float ol[kChunk], orr[kChunk]; q.was.render<1>(ol, orr, n, step);
        for (int k = 0; k < n; k++) { const float w = q.xf.old(k); l[k] += (ol[k] - l[k]) * w; r[k] += (orr[k] - r[k]) * w; }
        q.xf.advance(n);
    }
    static void setLoop(SampleCursor& c, const Play& q) {
        const double dur = c.s->seconds(), rate = c.s->sampleRate, st0 = std::max(0.0, std::min((double)q.start, q.stop - .002) * dur), s1 = std::max((double)q.stop, .002) * dur;
        const int a = (int)std::lround(std::max(st0, std::min(q.lStart * dur, s1 - .003)) * rate), e = std::min(c.s->frames(), (int)std::lround(s1 * rate));
        const int xf = std::max(0, std::min((int)std::lround((e - a) * q.lXf), a));
        c.loop = e - a > 1; if (c.loop) { c.a = a; c.e = e; c.x = xf > 8 ? xf : 0; }
    }
    /** loop points crossfade to the new region; a one-shot only moves its end */
    void followRegion(Play& q) {
        const float stop = par(iEnd), lStart = par(iLStart), lXf = par(iLXf);   // q.start stays: it is where this note began
        if (q.xf.left > 0 || (stop == q.stop && lStart == q.lStart && lXf == q.lXf)) return;
        const bool ends = stop != q.stop;
        q.stop = stop; q.lStart = lStart; q.lXf = lXf;
        if (q.c.loop) {
            SampleCursor next = q.c; setLoop(next, q);
            if (next.a == q.c.a && next.e == q.c.e && next.x == q.c.x) return;
            q.was = q.c; q.c = next; if (next.loop && q.c.pos >= q.c.e) q.c.pos = q.c.a + std::fmod(q.c.pos - q.c.a, (double)(q.c.e - q.c.a));
            q.xf.start(sr);
        } else if (ends && q.end < 1e299 && q.nom < q.end) {   // a note that has reached its end stays ended
            const double dur = q.c.s->seconds(), st0 = std::max(0.0, std::min((double)q.start, stop - .002) * dur), s1 = std::max((double)stop, .002) * dur;
            q.fade = .005 * sr * q.ratio; q.end = std::max((s1 - st0) * q.c.s->sampleRate, q.nom + q.fade);   // never cut without a fade
        }
    }
    void snapPitch() { sRoot.snap(v[(size_t)iRoot]); sTune.snap(v[(size_t)iTune]); sFine.snap(v[(size_t)iFine]); }
    void setRate(Play& q) const {
        q.root = sRoot.y; q.tune = sTune.y; q.fine = sFine.y;
        q.ratio = std::exp2((q.key - q.root + q.tune) / 12.0 + (q.noteCents + q.fine) / 1200.0) * q.c.s->sampleRate / sr;
    }
};
}
std::unique_ptr<Instrument> make_sampler(const ModuleDef& d) { return std::make_unique<Sampler>(d); }
}
