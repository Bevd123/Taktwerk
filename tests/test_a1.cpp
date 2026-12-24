// triosc, wavetable, granular: properties that the reference comparison does not cover.
#include "doctest.h"
#include "tk/api.h"
#include "tk/dsp.h"
using namespace tk;
namespace {
const char* const kIds[3] = { "triosc", "wavetable", "granular" };
struct Buf { std::vector<float> l, r; };
std::unique_ptr<Instrument> open(const char* id, double sr, const std::vector<std::pair<std::string, float>>& set = {}, int preset = -1) {
    auto m = makeInstrument(id); REQUIRE(m); m->prepare(sr); const auto& d = m->def;
    m->setData(preset >= 0 && !d.presets[(size_t)preset].data.empty() ? d.presets[(size_t)preset].data : d.data, builtinSamples());
    auto x = d.defaults(); if (preset >= 0) for (const auto& [i, v] : d.presets[(size_t)preset].params) x[(size_t)i] = v;
    for (const auto& [name, v] : set) { REQUIRE(d.index(name) >= 0); x[(size_t)d.index(name)] = v; }
    for (size_t i = 0; i < x.size(); i++) m->setParam((int)i, x[i], true);
    return m;
}
/** appends `frames` in blocks of the given size, or of pseudo-random sizes 1..128 */
void run(Instrument& m, Buf& o, int frames, int block = 128, Rng* rnd = nullptr) {
    const size_t at = o.l.size(); o.l.resize(at + (size_t)frames, 0.f); o.r.resize(o.l.size(), 0.f);
    for (int k = 0; k < frames;) { const int n = std::min(frames - k, rnd ? 1 + (int)(rnd->next() * 128) : block); m.render(&o.l[at + (size_t)k], &o.r[at + (size_t)k], n); k += n; }
}
double rms(const Buf& b, size_t from = 0) { double s = 0; for (size_t i = from; i < b.l.size(); i++) s += (double)b.l[i] * b.l[i] + (double)b.r[i] * b.r[i]; return std::sqrt(s / (2.0 * (double)std::max<size_t>(1, b.l.size() - from))); }
float peak(const Buf& b) { float p = 0; for (size_t i = 0; i < b.l.size(); i++) { if (!std::isfinite(b.l[i]) || !std::isfinite(b.r[i])) return INFINITY; p = std::max({ p, std::abs(b.l[i]), std::abs(b.r[i]) }); } return p; }
}

TEST_CASE("a1: rendering does not depend on the block split") {
    // without filter envelope, glide and chorus: the common synth base still advances those by the partial chunks of the host
    for (const char* id : kIds) {
        std::vector<std::pair<std::string, float>> set { { "fEnv", 0.f }, { "chorus", 0.f }, { "drive", .3f }, { "lfoPitch", 30.f }, { "lfoCut", 900.f }, { "lfoAmp", .3f } };
        if (std::string(id) == "triosc") set.insert(set.end(), { { "mod", 1.f }, { "w1", 0.f }, { "uni", 3.f }, { "vol3", .3f } });
        if (std::string(id) == "wavetable") set.insert(set.end(), { { "lPos", .5f }, { "lRate", 3.f }, { "uni", 3.f } });
        auto play = [&](int block, Rng* rnd) { auto m = open(id, 44100, set); Buf o; m->noteOn({ 1, 52 }); m->noteOn({ 2, 71 }); run(*m, o, 9001, block, rnd); m->noteOff(1); run(*m, o, 4000, block, rnd); return o; };
        const Buf a = play(128, nullptr); CHECK(rms(a) > 1e-3);
        Rng rnd(3);
        for (const int block : { 1, 7, 31, 33, 0 }) {
            const Buf b = play(block, block ? nullptr : &rnd); float worst = 0;
            for (size_t i = 0; i < a.l.size(); i++) worst = std::max({ worst, std::abs(a.l[i] - b.l[i]), std::abs(a.r[i] - b.r[i]) });
            INFO(std::string(id) << " block " << block); CHECK(worst < 1e-4f);
        }
    }
}

TEST_CASE("a1: 48 and 96 kHz stay finite and keep the level") {
    for (const char* id : kIds) {
        const int presets = (int)makeInstrument(id)->def.presets.size();
        for (int q = 0; q < presets; q++) {
            // "Wind" is pure white noise: as in the web version its power per band falls with the sample rate
            if (makeInstrument(id)->def.presets[(size_t)q].name == "Wind") continue;
            double level[3]; const double rates[3] = { 44100, 48000, 96000 };
            for (int s = 0; s < 3; s++) { auto m = open(id, rates[s], {}, q); Buf o; m->noteOn({ 1, 57 }); run(*m, o, (int)(1.5 * rates[s])); CHECK(peak(o) < 8); level[s] = rms(o); }
            INFO(std::string(id) << " preset " << q << " levels " << level[0] << " " << level[1] << " " << level[2]);
            for (int s = 1; s < 3; s++) if (level[0] > 1e-4) CHECK(std::abs(20 * std::log10(level[s] / level[0])) < 1.5);
        }
    }
}

TEST_CASE("a1: legato, slide and kill") {
    for (const char* id : kIds) {
        INFO(std::string(id));
        auto m = open(id, 44100, { { "mono", 2.f }, { "glide", .05f }, { "a", .002f } }); Buf o;
        m->noteOn({ 1, 48 }); run(*m, o, 4410); m->noteOn({ 2, 60 }); run(*m, o, 4410);
        m->noteOff(1); run(*m, o, 22050); CHECK(rms(o, o.l.size() - 2000) > 1e-4);   // the old id no longer holds the voice
        m->slide(67, .1); m->setPitch(200); run(*m, o, 8820); CHECK(peak(o) < 4); CHECK(m->active());
        m->kill(-1); run(*m, o, 882);
        Buf after; run(*m, after, 44100); CHECK(rms(after, 4410) < 1e-4); CHECK_FALSE(m->active());
        m->noteOff(99); m->kill(99); m->noteOn({ 3, 60 }); Buf again; run(*m, again, 8820); CHECK(rms(again) > 1e-4);
    }
}

TEST_CASE("a1: parameter sweeps stay finite") {
    for (const char* id : kIds) {
        auto m = open(id, 44100); Buf o; int64_t note = 1;
        for (size_t i = 0; i < m->def.params.size(); i++) {
            const auto& q = m->def.params[i];
            for (const float x : { q.min, q.max, q.def }) {
                m->setParam((int)i, x, false);
                if (i % 3 == 0) m->noteOn({ note++, (float)(24 + (note * 17) % 84) });   // new notes pick up the per-note settings
                run(*m, o, 700);
                if (note > 4) m->noteOff(note - 4);
            }
            const float p = peak(o); INFO(std::string(id) << " " << q.id); REQUIRE(p < 100); o = {};
        }
        // everything at its maximum at once, extreme keys
        for (size_t i = 0; i < m->def.params.size(); i++) m->setParam((int)i, m->def.params[i].max, false);
        for (const float key : { 0.f, 64.f, 127.f }) m->noteOn({ note++, key, 1.f });
        run(*m, o, 44100); INFO(std::string(id)); CHECK(peak(o) < 100);
    }
}

namespace {
/** renders `frames` on a held note; `name` ramps from a to b over the first `ramp` frames (equal values: unchanged) */
Buf ramped(const char* id, const std::vector<std::pair<std::string, float>>& set, const char* name, float a, float b, int ramp, int frames, int block) {
    auto m = open(id, 44100, set); const int i = m->def.index(name); REQUIRE(i >= 0); m->setParam(i, a, true); m->settle(); Buf o; m->noteOn({ 1, 57 });
    for (int at = 0; at < frames; at += 441) { if (a != b) m->setParam(i, a + (b - a) * std::min(1.f, (float)at / (float)ramp), false); run(*m, o, std::min(441, frames - at), block); }
    return o;
}
float difference(const Buf& a, const Buf& b, size_t from, size_t to) { float d = 0; for (size_t i = from; i < to; i++) d = std::max({ d, std::abs(a.l[i] - b.l[i]), std::abs(a.r[i] - b.r[i]) }); return d; }
float largestStep(const Buf& b) { float d = 0; for (size_t i = 1; i < b.l.size(); i++) d = std::max({ d, std::abs(b.l[i] - b.l[i - 1]), std::abs(b.r[i] - b.r[i - 1]) }); return d; }
}

TEST_CASE("a1: parameters fade on a sounding note") {
    struct Fade { const char* id; const char* param; float a, b; std::vector<std::pair<std::string, float>> set; };
    const std::vector<Fade> fades {
        { "granular", "pos", 0, 1, { { "a", .002f } } },
        { "triosc", "fi1", -50, 50, { { "uni", 3.f }, { "w1", 0.f }, { "fEnv", 0.f } } },
        { "triosc", "modAmt", 0, .5f, { { "mod", 1.f }, { "w1", 0.f }, { "fEnv", 0.f } } },
        { "triosc", "modAmt", 0, 1, { { "mod", 4.f }, { "w1", 0.f }, { "vol3", 0.f }, { "fEnv", 0.f } } },
        { "wavetable", "pEnv", 0, .8f, { { "fEnv", 0.f }, { "pS", .8f } } } };
    for (const auto& f : fades) {
        INFO(std::string(f.id) << " " << f.param);
        const int ramp = 3 * 44100, frames = ramp + 4410;
        const Buf still = ramped(f.id, f.set, f.param, f.a, f.a, ramp, frames, 128), moving = ramped(f.id, f.set, f.param, f.a, f.b, ramp, frames, 128);
        CHECK(difference(still, moving, 0, 22050) > 1e-3f);
        const Buf target = ramped(f.id, f.set, f.param, f.b, f.b, ramp, frames, 128);
        CHECK(largestStep(moving) < 1.5f * std::max(largestStep(still), largestStep(target)));
        CHECK(difference(moving, ramped(f.id, f.set, f.param, f.a, f.b, ramp, frames, 37), 0, (size_t)frames) < 1e-4f);
    }
}

TEST_CASE("a1: a settled granular starts at its final level") {
    // reference: render() ran long enough before the note for the loudness measurement to finish
    auto first = open("granular", 44100, { { "a", .002f } }); first->settle(); Buf a; first->noteOn({ 1, 57 }); run(*first, a, 8820);
    auto later = open("granular", 44100, { { "a", .002f } }); Buf idle, b; run(*later, idle, 44100); later->noteOn({ 1, 57 }); run(*later, b, 8820);
    CHECK(rms(a) > 1e-3); CHECK(difference(a, b, 0, a.l.size()) < 1e-6f);
}
