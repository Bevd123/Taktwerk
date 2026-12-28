#include <filesystem>
// Sample processing, tempo, key and downbeat detection (engine/src/sampletools.cpp).
#include "doctest.h"
#include "tk/engine.h"
#include "tk/sampletools.h"
#include "tk/dsp.h"
#include <chrono>
#include <cstdio>
using namespace tk;
namespace {
Sample tone(double hz, double sec, float amp = .5f, double sr = 44100) { Sample s; s.sampleRate = sr; for (int i = 0; i < (int)(sec * sr); i++) s.ch[0].push_back(amp * (float)std::sin(2 * 3.14159265358979 * hz * i / sr)); return s; }
/** chords as sawtooth-like tones, one per second, with the root in the bass */
Sample chords(const std::vector<std::vector<int>>& list, double cents = 0) {
    Sample s; s.sampleRate = 44100; for (const auto& c : list) for (int i = 0; i < 44100; i++) { double v = 0; std::vector<int> all = c; all.push_back(c[0] - 12); for (int n : all) { const double f = 440 * std::pow(2, (n - 69 + cents / 100) / 12.0); for (int h = 1; h <= 4; h++) v += std::sin(2 * 3.14159265358979 * f * h * i / 44100) / h; } s.ch[0].push_back((float)(v * .08 * std::min(1.0, std::min(i, 44099 - i) / 400.0))); } return s;
}
Sample demo(const char* name) { const Audio a = readWav(assetsDir() + "/../reference/demos/" + name + ".wav"); Sample s; s.sampleRate = a.sampleRate; s.ch[0] = a.l; s.ch[1] = a.r; return s; }
}
TEST_CASE("sampletools: level, fades and editing") {
    const Sample s = tone(100, 1, .25f);
    CHECK(st::peakLevel(*st::normalize(s)) == doctest::Approx(.985f)); CHECK(st::peakLevel(*st::gain(s, 2)) == doctest::Approx(.5f).epsilon(.001)); CHECK(st::peakLevel(*st::gain(s, 2, .5, 1), 0, .5) == doctest::Approx(.25f).epsilon(.001));
    const auto in = st::fadeIn(s), out = st::fadeOut(s); CHECK(st::peakLevel(*in, 0, .05) < .01f); CHECK(st::peakLevel(*in, .95, 1) > .24f); CHECK(st::peakLevel(*out, .95, 1) < .01f);
    CHECK(st::trim(s, .25, .75)->frames() == 22050); CHECK(st::cutOut(s, .25, .75)->frames() == 22050); CHECK(st::insertAt(s, *st::trim(s, 0, .5), .25)->frames() == 66150);
    CHECK(st::peakLevel(*st::silence(s, .2, .8), .3, .7) == 0.f); CHECK(st::peakLevel(*st::silence(s, .2, .8), 0, .2) > .2f);
    Sample d = s; for (float& v : d.ch[0]) v += .2f; CHECK(st::peakLevel(*st::dcRemove(d)) == doctest::Approx(.25f).epsilon(.01));
    const auto r = st::resample(s, 22050); CHECK(r->frames() == 22050); CHECK(r->sampleRate == 22050); CHECK(st::peakLevel(*r, .1, .9) == doctest::Approx(.25f).epsilon(.02));
    CHECK(st::toStereo(s)->ch[1].size() == s.ch[0].size()); CHECK(st::toMono(*st::toStereo(s))->ch[1].empty());
    const auto parts = st::sliceAt(s, { .5, .25, .5, 2.0 }); REQUIRE(parts.size() == 3); CHECK(parts[0]->frames() + parts[1]->frames() + parts[2]->frames() == 44100);
    const Sample t = tone(100.7, 1); const auto loop = st::crossfadeLoop(t, .2, .8, .05); CHECK(loop->frames() == t.frames()); const long z = 35280, a = 8820; CHECK(std::abs(loop->ch[0][z - 1] - t.ch[0][a - 1]) < .02f);
    CHECK(st::crossfadeLoop(t, 0, -1, .05)->frames() == t.frames() - 2205);
    Sample q = tone(200, .5, .001f); const Sample loud = tone(200, .5); q.ch[0].insert(q.ch[0].end(), loud.ch[0].begin(), loud.ch[0].end()); const auto g = st::gate(q, -40); CHECK(st::peakLevel(*g, 0, .3) < .0002f); CHECK(st::peakLevel(*g, .7, 1) > .45f);
    CHECK(st::denoise(t, .5)->frames() == t.frames());
}
TEST_CASE("sampletools: onsets") {
    Sample s; s.sampleRate = 44100; s.ch[0].assign(88200, 0.f); uint32_t z = 1; for (double at : { .25, .75, 1.25, 1.75 }) for (int i = 0; i < 4000; i++) { z = z * 1664525u + 1013904223u; s.ch[0][(size_t)(at * 44100) + i] = ((int)(z >> 16) - 32768) / 40000.f * std::exp(-i / 700.f); }
    const auto o = st::detectOnsets(s); REQUIRE(o.size() == 4); for (int i = 0; i < 4; i++) CHECK(o[(size_t)i] == doctest::Approx(.25 + .5 * i).epsilon(.01));
}
TEST_CASE("sampletools: tempo and downbeat of the built-in loops") {
    int n = 0; for (const char* id : { "house", "techno", "trap", "boombap", "lofi", "dnb", "funk", "afro" }) {
        const auto s = builtinSamples().get(std::string("bi/loop-") + id); REQUIRE(s); const double bpm = st::detectBpm(*s), d = st::detectDownbeat(*s, s->bpm);
        std::printf("  loop-%-8s true %3.0f  found %7.2f  downbeat %.3f s\n", id, s->bpm, bpm, d);
        CHECK_MESSAGE(std::abs(bpm - s->bpm) < .6, id); CHECK_MESSAGE(std::min(d, 240 / s->bpm - d) < .03, id); n++;
    }
    CHECK(n == 8);
}
TEST_CASE("sampletools: tempo candidates show the other readings, matching picks the closest") {
    const auto s = builtinSamples().get("bi/loop-house"); const auto c = st::tempoCandidates(*s); REQUIRE(!c.empty()); CHECK(c[0] == st::detectBpm(*s));
    auto has = [&](double v) { for (double x : c) if (std::abs(x / v - 1) < .02) return true; return false; }; CHECK(has(64)); CHECK(has(256));
    CHECK(st::matchingTempo(c, 126) == c[0]); CHECK(st::matchingTempo(c, 66) == doctest::Approx(64).epsilon(.02)); CHECK(st::matchingTempo({}, 120) == 0); CHECK(st::tempoCandidates(tone(100, .5)).empty());
}
TEST_CASE("sampletools: tempo, downbeat and key of rendered songs" * doctest::skip(!std::filesystem::exists(assetsDir() + "/../reference/demos/walzwerk.wav"))) {
    struct D { const char* name; double bpm; int root; bool minor; };   // morgenroete: A flat major and F minor share all notes, the chords sit on A flat
    for (const D d : { D { "betonhimmel", 142, 0, true }, D { "hinterhof", 78, 9, true }, D { "morgenroete", 174, 8, false }, D { "nachtfahrt", 118, 9, true }, D { "walzwerk", 134, 5, true } }) {
        const Sample s = demo(d.name); const auto t0 = std::chrono::steady_clock::now(); const double bpm = st::detectBpm(s); const auto t1 = std::chrono::steady_clock::now(); const auto k = st::detectKey(s); const auto t2 = std::chrono::steady_clock::now(); const double down = st::detectDownbeat(s, d.bpm); const auto t3 = std::chrono::steady_clock::now();
        auto ms = [](auto a, auto b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
        std::printf("  %-12s bpm %3.0f -> %7.2f   key %-7s (%s, %.2f)   downbeat %.3f s   [%.0f s long: %.0f + %.0f + %.0f ms]\n", d.name, d.bpm, bpm, st::keyName(k).c_str(), st::camelot(k).c_str(), k.confidence, down, s.seconds(), ms(t0, t1), ms(t1, t2), ms(t2, t3));
        CHECK_MESSAGE(std::abs(bpm - d.bpm) < .05, d.name);
        CHECK_MESSAGE(std::min(down, 240 / d.bpm - down) < .03, d.name);
        CHECK_MESSAGE(k.root == d.root, d.name); CHECK_MESSAGE(k.minor == d.minor, d.name);
    }
}
TEST_CASE("sampletools: a shifted song still finds the one" * doctest::skip(!std::filesystem::exists(assetsDir() + "/../reference/demos/walzwerk.wav"))) {
    const Sample s = demo("nachtfahrt"); const double bar = 240.0 / 118;
    for (double cut : { .31, 1.2 }) { const auto t = st::trim(s, cut, cut + 60); const double want = std::fmod(bar * 4 - cut, bar), got = st::detectDownbeat(*t, 118); std::printf("  cut %.2f s: want %.3f, found %.3f\n", cut, want, got); CHECK(std::abs(got - want) < .03); }
}
TEST_CASE("sampletools: key of synthetic chords") {
    // I IV V I in C major, i iv V i in A minor, the same 30 cents sharp, i iv v in F# minor
    const auto cmaj = st::detectKey(chords({ { 60, 64, 67 }, { 65, 69, 72 }, { 67, 71, 74 }, { 60, 64, 67 } })); CHECK(st::keyName(cmaj) == "C-Dur"); CHECK(st::camelot(cmaj) == "8B"); CHECK(cmaj.confidence > .4f);
    const auto amin = st::detectKey(chords({ { 57, 60, 64 }, { 62, 65, 69 }, { 64, 68, 71 }, { 57, 60, 64 } })); CHECK(st::keyName(amin) == "A-Moll"); CHECK(st::camelot(amin) == "8A");
    CHECK(st::keyName(st::detectKey(chords({ { 57, 60, 64 }, { 62, 65, 69 }, { 64, 68, 71 }, { 57, 60, 64 } }, 30))) == "A-Moll");
    CHECK(st::keyName(st::detectKey(chords({ { 54, 57, 61 }, { 59, 62, 66 }, { 61, 64, 68 }, { 54, 57, 61 } }))) == "F#-Moll");
    Sample none; none.ch[0].assign(44100, 0.f); CHECK(st::detectKey(none).root == -1); CHECK(st::detectBpm(none) == 0);
}
TEST_CASE("sampletools: an edited sample drops the imported file, so the edit is what gets saved") {
    Sample s = tone(100, .5); s.file = std::make_shared<const std::vector<uint8_t>>(std::vector<uint8_t> { 1, 2, 3 }); s.fileType = "mp3";
    std::vector<SamplePtr> out { st::gain(s, 2), st::normalize(s), st::fadeIn(s), st::fadeOut(s), st::trim(s, .1, .4), st::cutOut(s, .1, .2), st::insertAt(s, s, .2),
        st::silence(s, .1, .2), st::dcRemove(s), st::toMono(s), st::toStereo(s), st::swapStereo(s), st::resample(s, 22050), st::resample(s, s.sampleRate), st::crossfadeLoop(s), st::crossfadeLoop(s, .1, .4),
        st::crossfadeLoop(s, 0, .000001), st::gate(s), st::denoise(s) };
    for (const auto& p : st::sliceAt(s, { .2 })) out.push_back(p);
    Sample quiet = s; std::fill(quiet.ch[0].begin(), quiet.ch[0].end(), 0.f); out.push_back(st::normalize(quiet));
    for (size_t i = 0; i < out.size(); i++) { INFO("result " << i); CHECK(!out[i]->file); CHECK(out[i]->fileType.empty()); }
}
