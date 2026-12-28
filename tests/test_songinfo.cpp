// Beat grid, bar start, sections and key of whole songs (engine/src/songinfo.cpp).
#include "doctest.h"
#include "tk/cliptime.h"
#include "tk/sampletools.h"
#include "tk/songinfo.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <functional>
#include "tk/engine.h"
#include "tk/dsp.h"
using namespace tk;
namespace {
constexpr double kTau = 6.28318530717958647692;
/** a song in A minor: kick on every beat, snare on 2 and 4, hats, a bass note and a chord per bar. part(bar) says whether drums (1) and bass (2) play */
struct Track {
    Sample s; std::vector<double> beats; uint32_t z = 7;
    float noise() { z = z * 1664525u + 1013904223u; return (float)((int)(z >> 16) - 32768) / 32768.f; }
    void add(double t, double dur, float amp, const std::function<float(double)>& f) { const long a = (long)std::floor(t * 44100 + .5); for (long i = 0; i < (long)(dur * 44100); i++) if (a + i >= 0 && a + i < (long)s.ch[0].size()) s.ch[0][(size_t)(a + i)] += amp * f(i / 44100.0); }
    /** time of beat i (from the first bar line on) is given by at(i) */
    Track(int bars, const std::function<double(double)>& at, const std::function<int(int)>& part) {
        s.sampleRate = 44100; s.ch[0].assign((size_t)((at(bars * 4) + .5) * 44100), 0.f);
        const int root[4] = { 57, 53, 62, 64 }; const bool minor[4] = { true, false, true, true };   // Am F Dm Em
        auto saw = [](double f, double decay) { return [f, decay](double u) { double v = 0; for (int h = 1; h <= 5; h++) v += std::sin(kTau * f * h * u) / h; return (float)(v * std::min(1.0, u * 300) * std::exp(-u * decay)); }; };
        for (int bar = 0; bar < bars; bar++) {
            const int p = part(bar), c = bar % 4; const double len = at(bar * 4 + 4) - at(bar * 4);
            for (int n : { 0, minor[c] ? 3 : 4, 7 }) add(at(bar * 4), len, .05f, saw(440 * std::pow(2, (root[c] + n - 69) / 12.0), .6));
            for (int b = 0; b < 4; b++) {
                const double t = at(bar * 4 + b), half = at(bar * 4 + b + .5); beats.push_back(t);
                if (p & 1) { add(t, .22, .6f, [](double u) { return (float)(std::sin(kTau * (48 * u + 2.5 * (1 - std::exp(-u * 35)))) * std::exp(-u * 16)); });
                    if (b % 2) add(t, .15, .25f, [this](double u) { return noise() * (float)std::exp(-u * 30); });
                    add(half, .04, .12f, [this](double u) { return noise() * (float)std::exp(-u * 120); }); }
                if (p & 2) add(half, (len / 8) * .9, .22f, saw(440 * std::pow(2, (root[c] - 24 - 69) / 12.0), 4));
            }
        }
    }
};
double worst(const PSong& g, const std::vector<double>& beats, int every = 1) {   // how far true beats are off the grid, and whether bar lines meet bar lines
    double w = 0; for (size_t i = 0; i < beats.size(); i += (size_t)every) { const double beat = beatAt(g, beats[i]); w = std::max(w, std::abs(secAt(g, std::round(beat)) - beats[i])); } return w;
}
}

TEST_CASE("songinfo: a produced song gets the exact tempo, one bar line and no markers") {
    const double bpm = 127.37, lead = .731; Track t(128, [&](double i) { return lead + i * 60 / bpm; }, [](int) { return 3; });
    const auto t0 = std::chrono::steady_clock::now(); const PSong g = st::analyseSong(t.s); const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("  constant: %.0f s of audio in %.2f s, bpm %.4f (true %.2f), first %.4f, marks %zu, worst beat %.1f ms, key %s\n", t.s.seconds(), sec, g.bpm, bpm, g.first, g.marks.size(), 1000 * worst(g, t.beats), st::keyName({ g.root, g.minor, 1 }).c_str());
    CHECK(std::abs(g.bpm - bpm) < .01); CHECK(g.marks.empty()); CHECK(worst(g, t.beats) < .005);
    CHECK(std::abs(beatAt(g, lead) - std::round(beatAt(g, lead) / 4) * 4) < .05);
    CHECK(g.root == 9); CHECK(g.minor); CHECK(sec < 5);
}
TEST_CASE("songinfo: a passage with late attacks is no change of tempo") {
    Track t(64, [](double i) { return .25 + i * 60 / 126; }, [](int bar) { return bar >= 28 && bar < 36 ? 0 : 3; });
    // eight bars without drums, and what there is comes 45 ms late: the grid before and after is still the same one
    for (int i = 28 * 4; i < 36 * 4; i++) t.add(t.beats[(size_t)i] + .045, .12, .3f, [](double u) { return (float)(std::sin(kTau * 660 * u) * std::exp(-u * 40)); });
    const PSong g = st::analyseSong(t.s); CHECK(g.marks.empty()); CHECK(std::abs(g.bpm - 126) < .01); CHECK(worst(g, t.beats) < .005);
}
TEST_CASE("songinfo: the demo songs have one steady grid" * doctest::skip(!std::filesystem::exists(assetsDir() + "/../reference/demos/walzwerk.wav"))) {
    struct D { const char* name; double bpm; }; 
    for (const D d : { D { "betonhimmel", 142 }, D { "hinterhof", 78 }, D { "morgenroete", 174 }, D { "nachtfahrt", 118 }, D { "walzwerk", 134 } }) {
        const Audio a = readWav(assetsDir() + "/../reference/demos/" + d.name + ".wav"); Sample s; s.sampleRate = a.sampleRate; s.ch[0] = a.l; s.ch[1] = a.r;
        const PSong g = st::analyseSong(s); INFO(d.name); CHECK(g.marks.empty()); CHECK(std::abs(g.bpm - d.bpm) < .01); const double bar = 240 / d.bpm, off = std::fmod(g.first, bar); CHECK(std::min(off, bar - off) < .03);
    }
}
TEST_CASE("songinfo: songs that drift get markers") {
    for (int kind = 0; kind < 2; kind++) {
        // a band that speeds up from 100 to 104 over the song; a set that jumps from 122 to 128 half way
        const std::function<double(double)> at = kind == 0 ? std::function<double(double)>([](double i) { double t = .3; const int n = (int)i; for (int k = 0; k < n; k++) t += 60 / (100 + 4.0 * k / 256); return t + (i - n) * 60 / (100 + 4.0 * n / 256); })
                                                           : std::function<double(double)>([](double i) { return .3 + std::min(i, 128.0) * 60 / 122 + std::max(0.0, i - 128) * 60 / 128; });
        Track t(64, at, [](int) { return 3; }); const PSong g = st::analyseSong(t.s);
        std::printf("  drift %d: bpm %.3f, %zu markers, worst beat %.1f ms\n", kind, g.bpm, g.marks.size(), 1000 * worst(g, t.beats));
        CHECK(g.marks.size() >= 3); CHECK(g.marks.size() < 24); CHECK(worst(g, t.beats) < .02);
    }
}
TEST_CASE("songinfo: phrases and sections follow drums and bass") {
    const double bpm = 126; auto part = [](int bar) { return bar < 16 ? 1 : bar < 48 ? 3 : bar < 56 ? 0 : bar < 80 ? 3 : 1; };
    Track t(96, [&](double i) { return .25 + i * 60 / bpm; }, part); const PSong g = st::analyseSong(t.s);
    std::printf("  sections:"); for (const auto& q : g.sections) std::printf(" %s@%.0f", q.name.c_str(), secAt(g, q.beat) * bpm / 60); std::printf("\n");
    CHECK(std::abs(g.bpm - bpm) < .01); REQUIRE(!g.sections.empty()); CHECK(g.sections[0].name == "Intro"); CHECK(g.sections.back().name == "Outro");
    for (int bar : { 16, 48, 56, 80 }) { bool found = false; for (const auto& q : g.sections) found |= std::abs(secAt(g, q.beat) - (.25 + bar * 4 * 60 / bpm)) < .05; CHECK_MESSAGE(found, "section at bar " << bar); }
    bool drop = false; for (const auto& q : g.sections) drop |= q.name == "Drop"; CHECK(drop);
}
TEST_CASE("songinfo: progress, cancel, correcting by hand, silence") {
    Track t(32, [](double i) { return i * .5; }, [](int) { return 3; });
    double last = 0; bool rising = true; const PSong g = st::analyseSong(t.s, [&](double p) { rising &= p >= last && p <= 1; last = p; return true; }); CHECK(rising); CHECK(last == 1); CHECK(g.bpm == doctest::Approx(120).epsilon(.0001));
    CHECK(st::analyseSong(t.s, [](double p) { return p < .4; }) == PSong {});
    const PSong later = st::shiftBeats(g, 1); CHECK(later.first == doctest::Approx(g.first + .5)); CHECK(later.sections == g.sections);
    const PSong set = st::regrid(g, 60, 1); CHECK(set.bpm == 60); CHECK(set.first == 1); CHECK(set.marks.empty()); CHECK(set.root == g.root);
    PSong warped = g; warped.marks = { { 0, 0 }, { 1, 2 }, { 2.2, 4 } }; const PSong w = st::shiftBeats(warped, 2); CHECK(beatAt(w, 1) == doctest::Approx(0));
    Sample none; none.ch[0].assign(44100 * 10, 0.f); const PSong e = st::analyseSong(none); CHECK(e.bpm == 0); CHECK(e.root == -1);
    CHECK(st::analyseSong(Sample {}).bpm == 0);
}

TEST_CASE("songinfo: plain steady songs are right and sure of their beat grid") {
    // click per beat, kick per beat, kick and offbeat hat, four to the floor with clap on 2 and 4, a breakbeat
    const char* const kinds[] = { "click", "kick", "kick+offbeat hat", "house", "breakbeat" };
    for (int kind = 0; kind < 5; kind++) for (double bpm : { 70.0, 95.0, 124.0, 128.0, 140.0, 174.0 }) {
        Sample s; s.sampleRate = 44100; const double beat = 60 / bpm; const int beats = (int)(32 * bpm / 120) / 4 * 4; s.ch[0].assign((size_t)(beats * beat * 44100), 0.f); uint32_t z = 3;
        auto noise = [&] { z = z * 1664525u + 1013904223u; return (float)((int)(z >> 16) - 32768) / 32768.f; };
        auto add = [&](double at, double dur, float amp, auto f) { const long a = (long)std::floor(at * beat * 44100 + .5); for (long i = 0; i < (long)(dur * 44100); i++) if (a + i < (long)s.ch[0].size()) s.ch[0][(size_t)(a + i)] += amp * f(i / 44100.0); };
        auto kick = [](double u) { return (float)(std::sin(kTau * (48 * u + 2.5 * (1 - std::exp(-u * 35)))) * std::exp(-u * 16)); };
        auto hat = [&](double u) { return noise() * (float)std::exp(-u * 120); };
        auto snare = [&](double u) { return (float)((noise() * .8 + .5 * std::sin(kTau * 190 * u)) * std::exp(-u * 25)); };
        for (int b = 0; b < beats; b++) {
            if (kind == 0) add(b, .08, .5f, [](double u) { return (float)(std::sin(kTau * 1000 * u) * std::exp(-u * 50)); });
            if (kind >= 1 && kind <= 3) add(b, .2, .6f, kick);
            if (kind == 2 || kind == 3) add(b + .5, .04, .2f, hat);
            if (kind == 3 && b % 2) add(b, .15, .35f, snare);
            if (kind == 4) { const int q = b % 4; if (q == 0) { add(b, .2, .6f, kick); add(b + .75, .2, .4f, kick); } if (q == 2) add(b + .5, .2, .55f, kick); if (q % 2) add(b, .18, .45f, snare); add(b, .04, .15f, hat); add(b + .5, .04, .1f, hat); }
        }
        const PSong g = st::analyseSong(s); std::vector<double> truth; for (int b = 1; b + 1 < beats; b++) truth.push_back(b * beat);
        std::printf("  %-16s %3.0f: bpm %8.3f first %.4f gridSure %.2f, worst %.1f ms\n", kinds[kind], bpm, g.bpm, g.first, g.gridSure, g.bpm > 0 ? 1000 * worst(g, truth) : -1);
        INFO(kinds[kind] << " " << bpm); CHECK(std::abs(g.bpm - bpm) < .1); CHECK(worst(g, truth) < .02); CHECK(g.gridSure >= .8f);
    }
    Sample flat; flat.ch[0].assign(441000, .25f); CHECK(st::analyseSong(flat).bpm == 0); CHECK(st::detectBpm(flat) == 0);
}
