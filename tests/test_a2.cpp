// fm, keys, organ: block splits, sample rates, legato/slide/kill, parameter sweeps.
#include "doctest.h"
#include "tk/api.h"
#include "tk/dsp.h"
#include <functional>
using namespace tk;
namespace {
const char* kIds[] = { "fm", "keys", "organ" };
struct Out { std::vector<float> l, r; };
std::unique_ptr<Instrument> make(const char* id, double sr, int preset = 0) {
    auto m = makeInstrument(id); REQUIRE(m); m->prepare(sr); m->setTempo(120);
    auto x = m->def.defaults(); if (preset) for (auto& [i, v] : m->def.presets[(size_t)preset - 1].params) x[(size_t)i] = v;
    for (size_t i = 0; i < x.size(); i++) m->setParam((int)i, x[i], true);
    return m;
}
/** renders `frames`, block sizes from size(); at(position, instrument) may send events at multiples of 256 */
Out run(Instrument& m, int frames, const std::function<int()>& size, const std::function<void(int, Instrument&)>& at) {
    Out o; o.l.assign((size_t)frames, 0); o.r = o.l;
    for (int k = 0; k < frames;) { if (k % 256 == 0) at(k, m); const int n = std::min({ size(), 256 - k % 256, frames - k }); m.render(&o.l[(size_t)k], &o.r[(size_t)k], n); k += n; }
    return o;
}
double rms(const Out& o) { double s = 0; for (size_t i = 0; i < o.l.size(); i++) s += (double)o.l[i] * o.l[i] + (double)o.r[i] * o.r[i]; return std::sqrt(s / (2 * (double)o.l.size())); }
float peak(const Out& o, size_t from = 0) { float p = 0; for (size_t i = from; i < o.l.size(); i++) p = std::max({ p, std::abs(o.l[i]), std::abs(o.r[i]) }); return p; }
bool finite(const Out& o) { for (size_t i = 0; i < o.l.size(); i++) if (!std::isfinite(o.l[i]) || !std::isfinite(o.r[i])) return false; return true; }
void chord(int k, Instrument& m) { if (k == 0) { m.noteOn({ 1, 48, .8f, 0, 0 }); m.noteOn({ 2, 64, .6f, 0, 0 }); } if (k == 8192) m.noteOff(1); if (k == 12288) m.noteOff(2); }
}

TEST_CASE("a2: block split invariance") {
    for (const char* id : kIds) for (int preset = 0; preset <= (int)Defs::get().instruments.at(id).presets.size(); preset++) {
        CAPTURE(std::string(id)); CAPTURE(preset);
        auto a = make(id, 44100, preset), b = make(id, 44100, preset);
        const Out x = run(*a, 20480, [] { return 128; }, chord);
        Rng rnd(5); const Out y = run(*b, 20480, [&] { return 1 + (int)(rnd.next() * 128); }, chord);
        float d = 0; for (size_t i = 0; i < x.l.size(); i++) d = std::max({ d, std::abs(x.l[i] - y.l[i]), std::abs(x.r[i] - y.r[i]) });
        CHECK(peak(x) > .005f); CHECK(d <= peak(x) * 1e-3f);
    }
}
TEST_CASE("a2: 48 and 96 kHz are finite and about as loud") {
    for (const char* id : kIds) for (int preset = 0; preset <= (int)Defs::get().instruments.at(id).presets.size(); preset++) {
        CAPTURE(std::string(id)); CAPTURE(preset);
        double level[2];
        for (int k = 0; k < 2; k++) {
            const int sr = k ? 96000 : 48000; auto m = make(id, sr, preset); m->noteOn({ 1, 57, .8f, 0, 0 });
            const Out o = run(*m, sr / 2, [] { return 128; }, [](int, Instrument&) {}); REQUIRE(finite(o)); level[k] = rms(o);
        }
        CHECK(level[0] > 1e-4); CHECK(std::abs(20 * std::log10(level[1] / level[0])) < 2);
    }
}
TEST_CASE("a2: legato, slide and kill") {
    for (const char* id : kIds) {
        CAPTURE(id);
        auto m = make(id, 44100); m->setParam(m->def.index("mono"), 2, true); m->setParam(m->def.index("glide"), .05f, true);
        const Out o = run(*m, 44100, [] { return 97; }, [](int k, Instrument& s) {
            if (k == 0) s.noteOn({ 1, 45, .8f, 0, 0 }); if (k == 4096) s.noteOn({ 2, 57, .8f, 0, 0 }); if (k == 8192) s.noteOff(1);
            if (k == 8448) s.slide(69, .1); if (k == 16384) s.kill(-1); });
        CHECK(finite(o)); CHECK(peak(o) < 4);
        float held = 0; for (size_t i = 9000; i < 16000; i++) held = std::max(held, std::abs(o.l[i]));
        CHECK(held > .005f);                    // the stale noteOff of the first note must not end the legato voice
        CHECK(peak(o, 30000) < 1e-3f);          // killed
    }
}
TEST_CASE("a2: parameter sweeps stay finite") {
    for (const char* id : kIds) {
        CAPTURE(id);
        auto m = make(id, 48000); const auto& d = m->def; Rng rnd(11); int step = 0;
        const Out o = run(*m, 48000 * 3, [&] { return 1 + (int)(rnd.next() * 128); }, [&](int, Instrument& s) {
            const int i = step % (int)d.params.size(); const float n = (step / (int)d.params.size()) % 3 == 0 ? 0.f : (step / (int)d.params.size()) % 3 == 1 ? 1.f : (float)rnd.next();
            float v = d.params[(size_t)i].denorm(n); if (d.params[(size_t)i].id == "level") v = 0; s.setParam(i, v, false);
            if (step % 7 == 0) { s.noteOn({ step, (float)(12 + rnd.next() * 108), (float)rnd.next(), (float)rnd.bi(), 0 }); if (step > 40) s.noteOff(step - 35); }
            if (step % 31 == 0) s.setPitch(rnd.bi() * 2400);
            step++; });
        CHECK(finite(o)); CHECK(peak(o) < 40);
    }
}
TEST_CASE("a2: continuous parameters act on a held note") {
    const std::pair<const char*, const char*> list[] = { { "fm", "t1" }, { "fm", "vMod" }, { "fm", "s1" }, { "keys", "width" }, { "keys", "r" } };
    for (auto [id, name] : list) {
        CAPTURE(std::string(name));
        auto play = [&, id = id, name = name](bool change) {
            auto m = make(id, 44100); const int i = m->def.index(name); REQUIRE(i >= 0); if (std::string(name) == "t1") m->setParam(m->def.index("r2"), 3, true);
            return run(*m, 22050, [] { return 113; }, [&](int k, Instrument& s) { if (k == 0) s.noteOn({ 1, 52, .5f, 0, 0 }); if (k == 8192) { if (std::string(name) == "r") s.noteOff(1); if (change) s.setParam(i, s.def.params[(size_t)i].denorm(std::string(name) == "width" ? 0.f : 1.f), false); } });
        };
        const Out a = play(false), b = play(true); float d = 0; for (size_t i = 9000; i < a.l.size(); i++) d = std::max(d, std::abs(a.l[i] - b.l[i]));
        CHECK(finite(b)); CHECK(d > .002f);
    }
}
