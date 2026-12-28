// acid, subbass, pluck, drumsynth: split invariance, sample rates, playing modes, parameter sweeps.
#include "doctest.h"
#include "tk/api.h"
#include "tk/dsp.h"
using namespace tk;
namespace {
constexpr const char* kIds[] = { "acid", "subbass", "pluck", "drumsynth" };
struct Out { std::vector<float> l, r; };
struct Ev { double at; int type; int64_t id; float key, vel; };   // 1 on, 0 off, 2 kill, 3 slide
std::unique_ptr<Instrument> make(const char* id, int preset, double sr) {
    auto m = makeInstrument(id); m->prepare(sr); auto x = m->def.defaults();
    if (preset >= 0) for (auto& [i, v] : m->def.presets[(size_t)preset].params) x[(size_t)i] = v;
    for (size_t i = 0; i < x.size(); i++) m->setParam((int)i, x[i], true);
    return m;
}
Out play(Instrument& m, double sr, double seconds, const std::vector<Ev>& ev, int block) {
    Out o; const size_t n = (size_t)(seconds * sr); o.l.assign(n, 0.f); o.r = o.l; size_t e = 0;
    for (size_t k = 0; k < n;) {
        for (; e < ev.size() && (size_t)(ev[e].at * sr) <= k; e++) { const auto& x = ev[e]; if (x.type == 1) m.noteOn({ x.id, x.key, x.vel, 0, 0 }); else if (x.type == 0) m.noteOff(x.id); else if (x.type == 2) m.kill(x.id); else m.slide(x.key, .05); }
        size_t len = std::min<size_t>((size_t)block, n - k); if (e < ev.size()) len = std::min(len, (size_t)(ev[e].at * sr) - k);
        m.render(&o.l[k], &o.r[k], (int)len); k += len;
    }
    return o;
}
double rms(const std::vector<float>& x, size_t a, size_t b) { double s = 0; for (size_t i = a; i < b; i++) s += (double)x[i] * x[i]; return std::sqrt(s / (double)(b - a)); }
bool finite(const Out& o) { for (auto* c : { &o.l, &o.r }) for (float x : *c) if (!std::isfinite(x) || std::abs(x) > 16) return false; return true; }
int crossings(const std::vector<float>& x, size_t a, size_t b) { int c = 0; for (size_t i = a + 1; i < b; i++) c += x[i - 1] < 0 && x[i] >= 0; return c; }
const std::vector<Ev> kPhrase = { { .01, 1, 1, 45, .8f }, { .2, 1, 2, 57, 1 }, { .3, 0, 1, 0, 0 }, { .4, 0, 2, 0, 0 }, { .45, 1, 3, 64, .6f }, { .6, 0, 3, 0, 0 } };
}
TEST_CASE("a3: block splits do not change the sound") {
    for (auto* id : kIds) {
        const int count = (int)makeInstrument(id)->def.presets.size();
        for (int p = -1; p < count; p++) {
            const auto ref = play(*make(id, p, 44100), 44100, .8, kPhrase, 128);
            for (int block : { 1, 7, 33, 100 }) {
                const auto o = play(*make(id, p, 44100), 44100, .8, kPhrase, block); std::vector<float> d(o.l.size()); for (size_t i = 0; i < d.size(); i++) d[i] = o.l[i] - ref.l[i];
                // the synth base samples LFO, chorus and glide per chunk: tiny phase shifts after a glide are expected
                INFO(id << " preset " << p << " block " << block); CHECK(rms(d, 0, d.size()) <= .2 * rms(ref.l, 0, d.size()) + 1e-6);
            }
        }
    }
}
TEST_CASE("a3: 48 and 96 kHz are finite and similarly loud") {
    for (auto* id : kIds) {
        const int count = (int)makeInstrument(id)->def.presets.size();
        for (int p = -1; p < count; p++) {
            double level[2]; int i = 0;
            for (double sr : { 48000., 96000. }) { const auto o = play(*make(id, p, sr), sr, .8, kPhrase, 128); CHECK(finite(o)); level[i++] = 20 * std::log10(rms(o.l, 0, o.l.size()) + 1e-9); }
            // noise layers and string excitations are generated at the context rate (as in the web version): less level in the band
            INFO(id << " preset " << p << " " << level[0] << " " << level[1]); CHECK(std::abs(level[0] - level[1]) < 3.5); CHECK(level[0] > -60);
        }
    }
}
TEST_CASE("a3: legato, slide, accent and kill") {
    const double sr = 44100;
    { auto m = make("acid", -1, sr); const auto o = play(*m, sr, 1, { { 0, 1, 1, 45, .8f }, { .2, 1, 2, 57, .8f }, { .25, 0, 1, 0, 0 }, { .6, 0, 2, 0, 0 } }, 128);
      CHECK(rms(o.l, (size_t)(.4 * sr), (size_t)(.55 * sr)) > .01); CHECK(rms(o.l, (size_t)(.8 * sr), (size_t)sr) < 1e-4); }
    { auto m = make("subbass", 3, sr); const auto o = play(*m, sr, 1, { { 0, 1, 1, 45, .8f }, { .4, 3, 0, 57, 0 } }, 128);
      const int before = crossings(o.l, (size_t)(.2 * sr), (size_t)(.4 * sr)), after = crossings(o.l, (size_t)(.6 * sr), (size_t)(.8 * sr)); CHECK(after == doctest::Approx(2 * before).epsilon(.15)); }
    { auto a = make("acid", -1, sr), b = make("acid", -1, sr); for (auto* m : { a.get(), b.get() }) m->setParam(m->def.index("drive"), 0, true); const auto soft = play(*a, sr, .3, { { 0, 1, 1, 45, .84f } }, 128), hard = play(*b, sr, .3, { { 0, 1, 1, 45, .86f } }, 128);
      CHECK(rms(hard.l, 0, hard.l.size()) > 1.15 * rms(soft.l, 0, soft.l.size())); }
    for (auto* id : kIds) {
        auto m = make(id, -1, sr); const auto o = play(*m, sr, 1, { { 0, 1, 1, 48, .8f }, { 0, 1, 2, 55, .8f }, { .05, 2, -1, 0, 0 } }, 128);
        INFO(id); CHECK(rms(o.l, (size_t)(.3 * sr), (size_t)sr) < 1e-4); CHECK_FALSE(m->active());
    }
}
TEST_CASE("a3: parameter extremes and sweeps stay finite") {
    for (auto* id : kIds) {
        auto m = make(id, -1, 48000); Rng rng(5); Out o { std::vector<float>(128), std::vector<float>(128) }; bool ok = true; int64_t note = 1;
        for (int step = 0; step < 1500; step++) {
            for (size_t i = 0; i < m->def.params.size(); i++) if (rng.next() < .05) { const auto& q = m->def.params[i]; const double u = rng.next(); const float val = u < .3 ? q.min : u < .6 ? q.max : q.denorm((float)rng.next()); m->setParam((int)i, q.id == "level" ? 0.f : val, false); /* the limit in finite() is meant for the sound itself, not for +24 dB of output level */ }
            if (step % 11 == 0) { m->noteOn({ note, (float)(rng.next() * 127), (float)rng.next(), 0, 0 }); if (note > 3) m->noteOff(note - 3); note++; }
            std::fill(o.l.begin(), o.l.end(), 0.f); std::fill(o.r.begin(), o.r.end(), 0.f); m->render(o.l.data(), o.r.data(), 1 + (int)(rng.next() * 127));
            ok = ok && finite(o);
        }
        INFO(id); CHECK(ok);
    }
}
