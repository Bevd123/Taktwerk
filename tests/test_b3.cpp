// Tests of the sample based instruments, the clip stretcher and the WAV reader/writer.
#include "doctest.h"
#include "tk/engine.h"
#include "tk/stretch.h"
#include <cstdio>
#include <filesystem>
#include <map>

using namespace tk;
namespace {
struct Bank : SampleBank {
    std::map<std::string, SamplePtr, std::less<>> m;
    SamplePtr get(std::string_view id) const override { const auto i = m.find(id); return i == m.end() ? nullptr : i->second; }
    template <class F> void add(const std::string& id, double seconds, F value, double rate = 44100) {
        auto s = std::make_shared<Sample>(); s->id = id; s->sampleRate = rate; s->ch[0].resize((size_t)std::llround(seconds * rate));
        for (size_t i = 0; i < s->ch[0].size(); i++) s->ch[0][i] = (float)value((double)i / rate);
        m[id] = s;
    }
};
double sine(double f, double t) { return .5 * std::sin(2 * 3.141592653589793 * f * t); }
const Bank& bank() {
    static const Bank b = [] {
        Bank o; o.add("sine", 2, [](double t) { return sine(440, t); }); o.add("ramp", 1, [](double t) { return t; }); o.add("short", .1, [](double t) { return sine(1000, t); });
        o.add("grid", 8, [](double t) { return t / 8; });             // 4 bars at 120 BPM; the value tells the source position
        { auto s = std::make_shared<Sample>(*o.m["grid"]); s->bars = 4; o.m["grid"] = s; }
        return o;
    }();
    return b;
}
using Params = std::vector<std::pair<const char*, float>>;
std::unique_ptr<Instrument> make(const char* id, const std::string& data, const Params& params = {}, double sr = 44100) {
    auto m = makeInstrument(id); REQUIRE(m); m->prepare(sr); m->setTempo(120); m->setData(data, bank());
    for (const auto& [name, value] : params) { REQUIRE(m->def.index(name) >= 0); m->setParam(m->def.index(name), value, true); }
    return m;
}
/** renders into a.l / a.r from frame `from` to `to` in blocks of at most `block` frames */
void run(Instrument& m, Audio& a, size_t from, size_t to, int block = 128) {
    a.l.resize(std::max(a.l.size(), to), 0.f); a.r.resize(a.l.size(), 0.f);
    for (size_t k = from; k < to;) { const int n = (int)std::min<size_t>((size_t)block, to - k); m.render(&a.l[k], &a.r[k], n); k += (size_t)n; }
}
Audio play(Instrument& m, float key, size_t frames, size_t off = SIZE_MAX) {
    Audio a; m.noteOn({ 1, key, .8f, 0, 0 });
    if (off < frames) { run(m, a, 0, off); m.noteOff(1); run(m, a, off, frames); } else run(m, a, 0, frames);
    return a;
}
float peak(const std::vector<float>& x, size_t a, size_t b) { float p = 0; for (size_t i = a; i < b; i++) p = std::max(p, std::abs(x[i])); return p; }
/** frequency from the interpolated upward zero crossings */
double frequency(const float* x, size_t n, double sr) {
    double first = -1, last = 0; int count = 0;
    for (size_t i = 1; i < n; i++) if (x[i - 1] < 0 && x[i] >= 0) { const double t = (double)(i - 1) + x[i - 1] / (x[i - 1] - x[i]); if (first < 0) first = t; else count++; last = t; }
    return count ? count * sr / (last - first) : 0;
}
const std::string kSine = R"({"sample":"sine"})";
}

TEST_CASE("sample instruments: any block split gives the same output") {
    const struct { const char* id; std::string data; Params params; } cases[] = {
        { "sampler", kSine, { { "loop", 1 }, { "one", 0 }, { "drive", .3f }, { "r", .1f } } },
        { "drumpad", R"({"pads":[{"sample":"sine","key":60,"pan":0.3,"tune":-5,"cut":0}]})", { { "tone", 3000 }, { "punch", 4 }, { "decay", .3f } } },
        { "slicer", R"({"sample":"sine","slices":[0,0.1,0.6]})", { { "d", .2f }, { "rev", 1 } } },
    };
    for (const auto& c : cases) {
        CAPTURE(std::string(c.id));
        auto a = make(c.id, c.data, c.params), b = make(c.id, c.data, c.params);
        const float key = std::string(c.id) == "sampler" ? 67.f : std::string(c.id) == "slicer" ? 61.f : 60.f;
        Audio x, y;
        for (auto [m, out, block] : { std::tuple { a.get(), &x, 128 }, std::tuple { b.get(), &y, 37 } }) {
            m->noteOn({ 1, key, .8f, 0, 0 }); run(*m, *out, 0, 9000, block); m->noteOff(1); run(*m, *out, 9000, 20000, block);
        }
        REQUIRE(peak(x.l, 0, 9000) > .01f);
        float worst = 0; size_t at = 0; for (size_t i = 0; i < x.l.size(); i++) { const float d = std::max(std::abs(x.l[i] - y.l[i]), std::abs(x.r[i] - y.r[i])); if (d > worst) { worst = d; at = i; } }
        CAPTURE(at);
        CHECK(worst < 1e-4f);                                       // the base ends released voices below -80 dB, per chunk
    }
}

TEST_CASE("sampler keeps the pitch at 48 and 96 kHz") {
    for (double sr : { 44100.0, 48000.0, 96000.0 }) {
        CAPTURE(sr);
        auto m = make("sampler", kSine, {}, sr); const Audio a = play(*m, 60, (size_t)sr);
        CHECK(frequency(&a.l[1000], (size_t)sr - 1000, sr) == doctest::Approx(440).epsilon(.001));
        m = make("sampler", kSine, {}, sr); const Audio up = play(*m, 72, (size_t)(sr / 2));
        CHECK(frequency(&up.l[1000], (size_t)(sr / 2) - 1000, sr) == doctest::Approx(880).epsilon(.001));
    }
}

TEST_CASE("one-shot ignores the note-off, a gated note stops") {
    auto one = make("sampler", kSine, { { "one", 1 } }), gated = make("sampler", kSine, { { "one", 0 } });
    const Audio a = play(*one, 60, 44100, 4410), b = play(*gated, 60, 44100, 4410);
    CHECK(peak(a.l, 30000, 40000) > .1f);
    CHECK(peak(b.l, 8000, 44100) < 1e-3f);
    CHECK_FALSE(gated->active());
}

TEST_CASE("sampler loop holds without clicks") {
    auto m = make("sampler", kSine, { { "loop", 1 }, { "one", 0 }, { "lStart", .2013f }, { "end", .4571f }, { "lXf", .5f } });
    const Audio a = play(*m, 60, 3 * 44100);
    CHECK(peak(a.l, 2 * 44100, 3 * 44100) > .05f);                 // far beyond the end of the sample
    float step = 0; for (size_t i = 200; i < a.l.size(); i++) step = std::max(step, std::abs(a.l[i] - a.l[i - 1]));
    CHECK(step < .3f * .5f * 1.45f * 2 * 3.1416f * 440 / 44100);   // no steeper than the sine itself (equal-power blend: up to 1.41x)
}

TEST_CASE("reverse plays the sample backwards") {
    auto fwd = make("sampler", R"({"sample":"ramp"})"), rev = make("sampler", R"({"sample":"ramp"})", { { "rev", 1 } });
    const Audio a = play(*fwd, 60, 40000), b = play(*rev, 60, 40000);
    CHECK(a.l[4000] == doctest::Approx(.3 * 4000 / 44100).epsilon(.001));
    CHECK(b.l[4000] == doctest::Approx(.3 * (44099 - 4000) / 44100).epsilon(.001));
}

TEST_CASE("pads of one choke group cut each other") {
    const std::string data = R"({"pads":[{"sample":"sine","key":60,"cut":1},{"sample":"short","key":61,"cut":1},{"sample":"short","key":62,"cut":0}]})";
    for (int choke : { 61, 62 }) {
        CAPTURE(choke);
        auto m = make("drumpad", data); Audio a;
        m->noteOn({ 1, 60, .8f, 0, 0 }); run(*m, a, 0, 4410);
        m->noteOn({ 2, (float)choke, .8f, 0, 0 }); run(*m, a, 4410, 30000);
        if (choke == 61) CHECK(peak(a.l, 15000, 30000) < 1e-3f); else CHECK(peak(a.l, 15000, 30000) > .05f);
    }
}

TEST_CASE("slicer plays only its own slice") {
    auto m = make("slicer", R"({"sample":"sine","slices":[0,0.25,0.5]})");
    const Audio a = play(*m, 61, 44100);                             // second slice: 0.5 s
    CHECK(peak(a.l, 2000, 21000) > .1f);
    CHECK(peak(a.l, 22100, 44100) < 1e-4f);
    m = make("slicer", R"({"sample":"sine","slices":[0]})");
    const Audio silent = play(*m, 70, 4000);
    CHECK(peak(silent.l, 0, 4000) == 0);
}

TEST_CASE("stretch changes length and pitch independently") {
    const Sample& s = *bank().get("sine");
    const struct { double ratio, semitones; } cases[] = { { 1.5, 0 }, { .75, 0 }, { 1, 12 }, { 1, -7 }, { 1.25, 5 } };
    for (const auto& c : cases) {
        CAPTURE(c.ratio); CAPTURE(c.semitones);
        const auto o = stretched(s, c.ratio, c.semitones);
        CHECK(o->frames() == doctest::Approx(s.frames() * c.ratio).epsilon(.0001));
        const size_t n = (size_t)o->frames();
        CHECK(frequency(o->ch[0].data() + n / 10, n * 8 / 10, 44100) == doctest::Approx(440 * std::exp2(c.semitones / 12)).epsilon(.005));
        CHECK(peak(o->ch[0], n / 10, n * 9 / 10) == doctest::Approx(.5).epsilon(.1));
    }
}

TEST_CASE("clipSample returns the input or a cached result") {
    const SamplePtr s = bank().get("sine");
    CHECK(clipSample(s, false, false, 1.3, 2) == s);
    CHECK(clipSample(s, false, true, 1, 0) == s);
    const auto a = clipSample(s, true, true, 2, 0);
    CHECK(a == clipSample(s, true, true, 2, 0));
    CHECK(a->frames() == doctest::Approx(s->frames() / 2.0).epsilon(.0001));
    CHECK(reversed(*s)->ch[0].front() == s->ch[0].back());
}

TEST_CASE("WAV round trip in 16, 24 and 32 bit") {
    Audio a; a.sampleRate = 48000; for (int i = 0; i < 1000; i++) { a.l.push_back((float)sine(300, i / 48000.0)); a.r.push_back(-.7f * a.l.back()); }
    for (int bits : { 16, 24, 32 }) {
        CAPTURE(bits);
        const auto path = (std::filesystem::temp_directory_path() / ("tk_b3_" + std::to_string(bits) + ".wav")).string();
        writeWav(path, a, bits); const Audio b = readWav(path); std::remove(path.c_str());
        CHECK(b.sampleRate == 48000); REQUIRE(b.l.size() == a.l.size()); REQUIRE(b.r.size() == a.r.size());
        float worst = 0; for (size_t i = 0; i < a.l.size(); i++) worst = std::max({ worst, std::abs(a.l[i] - b.l[i]), std::abs(a.r[i] - b.r[i]) });
        CHECK(worst <= (bits == 16 ? 2.f / 32768 : bits == 24 ? 2.f / 8388608 : 0.f));
    }
}

TEST_CASE("sustain faded up on a sounding sampler note keeps it alive") {
    auto m = make("sampler", kSine, { { "s", 0 }, { "d", .1f }, { "one", 0 } });
    Audio a; m->noteOn({ 1, 60, .8f, 0, 0 }); run(*m, a, 0, 4410);
    m->setParam(m->def.index("s"), 1, false); run(*m, a, 4410, 30000);
    CHECK(peak(a.l, 20000, 30000) > .02f);                          // past attack + 2.2 decay, where a silent note ends
}

namespace {
/** starts a note on a 440 Hz sine, fades one parameter at 0.1 s and returns the output */
Audio fade(const char* id, const std::string& data, const char* name, float to, const Params& params = {}) {
    auto m = make(id, data, params); Audio a; m->noteOn({ 1, 60, .8f, 0, 0 }); run(*m, a, 0, 4410);
    m->setParam(m->def.index(name), to, false); run(*m, a, 4410, 30000);
    return a;
}
/** largest sample step relative to the steepest step of a sine with that peak and frequency; a click is far above 1 */
float steepness(const std::vector<float>& x, double freq) {
    float step = 0; for (size_t i = 400; i < x.size(); i++) step = std::max(step, std::abs(x[i] - x[i - 1]));
    return step / (float)(peak(x, 400, x.size()) * 2 * 3.141592653589793 * freq / 44100);
}
const std::string kPad = R"({"pads":[{"sample":"sine","key":60,"pan":0.8}]})", kSlice = R"({"sample":"sine","slices":[0]})";
}

TEST_CASE("drum pad tune follows a fade on a sounding note") {
    const Audio a = fade("drumpad", kPad, "tune", 12);
    CHECK(frequency(&a.l[10000], 15000, 44100) == doctest::Approx(880).epsilon(.002));
    CHECK(steepness(a.l, 880) < 1.05f);
}

TEST_CASE("drum pad width follows a fade on a sounding note") {
    const Audio a = fade("drumpad", kPad, "width", 0);
    CHECK(peak(a.l, 1000, 4000) < .5f * peak(a.r, 1000, 4000));
    CHECK(peak(a.l, 20000, 30000) == doctest::Approx(peak(a.r, 20000, 30000)).epsilon(.001));
    CHECK(steepness(a.l, 440) < 1.05f);
}

TEST_CASE("drum pad decay follows a fade on a sounding note, both ways") {
    const Audio a = fade("drumpad", kPad, "decay", .1f);
    CHECK(peak(a.r, 20000, 30000) < .001f * peak(a.r, 1000, 4000));
    CHECK(steepness(a.r, 440) < 1.05f);
    const Audio b = fade("drumpad", kPad, "decay", 8, { { "decay", .3f } });    // a short note is opened up again
    CHECK(peak(b.r, 25000, 30000) > .1f * peak(b.r, 1000, 4000));               // without the fade it is below .001
    CHECK(steepness(b.r, 440) < 1.05f);
}

TEST_CASE("slicer decay follows a fade on a sounding note") {
    const Audio a = fade("slicer", kSlice, "d", .1f);
    CHECK(peak(a.l, 20000, 30000) < .001f * peak(a.l, 1000, 4000));
    CHECK(steepness(a.l, 440) < 1.05f);
}

TEST_CASE("slicer tune follows a fade on a sounding note and moves the slice end") {
    const Audio a = fade("slicer", kSlice, "tune", 12);
    CHECK(frequency(&a.l[10000], 15000, 44100) == doctest::Approx(880).epsilon(.002));
    CHECK(steepness(a.l, 880) < 1.05f);
    auto m = make("slicer", R"({"sample":"sine","slices":[0,0.25]})"); Audio b;   // 0.5 s slice, an octave up after 0.1 s
    m->noteOn({ 1, 60, .8f, 0, 0 }); run(*m, b, 0, 4410); m->setParam(m->def.index("tune"), 12, false); run(*m, b, 4410, 30000);
    CHECK(peak(b.l, 12000, 13000) > .1f);
    CHECK(peak(b.l, 14500, 30000) < 1e-4f);                                      // would reach 22050 without the fade
}

TEST_CASE("sampler tune, fine and root follow a fade on a sounding note") {
    const struct { const char* name; float to; double freq; } cases[] = { { "tune", 12, 880 }, { "fine", 100, 440 * std::exp2(1 / 12.0) }, { "root", 48, 880 } };
    for (const auto& c : cases) {
        CAPTURE(std::string(c.name));
        const Audio a = fade("sampler", kSine, c.name, c.to);
        CHECK(frequency(&a.l[10000], 15000, 44100) == doctest::Approx(c.freq).epsilon(.002));
        CHECK(steepness(a.l, c.freq) < 1.05f);
    }
}

TEST_CASE("fitted slice stays on the grid through a 4 bar tempo ramp") {
    auto m = make("slicer", R"({"sample":"grid","slices":[0]})", { { "fit", 1 } });
    Audio a; m->noteOn({ 1, 60, .8f, 0, 0 });
    std::vector<std::pair<size_t, double>> grid;                     // output frame -> source frame the grid asks for
    double frame = 0, source = 0;
    for (int q = 0; q < 16 * 16; q++) {                              // 16 beats in quanta of 6 ticks, tempo steps like the sequencer
        const double bpm = 120 + 20.0 * q / 256, len = 60 / bpm / 16 * 44100;
        const size_t from = (size_t)std::llround(frame), to = (size_t)std::llround(frame + len);
        m->setTempo(bpm); run(*m, a, from, to);
        source += (double)(to - from) * bpm / 120; frame += len; grid.push_back({ to - 1, source - bpm / 120 });
    }
    const double gain = a.l[1000] / (1000 / 352800.0);              // still inside the first quantum at 120 BPM
    double worst = 0; for (const auto& [at, want] : grid) if (at > 1100 && want < 351000) worst = std::max(worst, std::abs(a.l[at] / gain * 352800 - want));
    CHECK(worst < 44);                                               // 1 ms
    float bend = 0; for (size_t i = 1000; i < 300000; i++) bend = std::max(bend, std::abs(a.l[i + 1] - 2 * a.l[i] + a.l[i - 1]));
    CHECK(bend < 1e-5f);                                             // no jumps in position
}
