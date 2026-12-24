// Controller B: the engine as a whole. Live output against the render, transport, big and hostile projects, automation, bad samples.
#include "doctest.h"
#include "tk/engine.h"
#include "json.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <random>

namespace tk::detail {
extern std::unique_ptr<Instrument> (*instrumentFactory)(std::string_view);
extern std::unique_ptr<Effect> (*effectFactory)(std::string_view);
}

using namespace tk;
namespace {
using json = nlohmann::json;
constexpr double kSr = 44100;

double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
ProjectPtr share(const Project& p) { return std::make_shared<const Project>(p); }

PChannel channel(const char* type, int insert, const std::string& id) {
    PChannel c {}; c.id = id; c.name = id; c.type = type; c.vol = .8f; c.insert = insert; c.arpOct = 1; c.data = "{}";
    if (const auto i = Defs::get().instruments.find(type); i != Defs::get().instruments.end()) c.params = i->second.defaults();
    return c;
}
PNote note(double t, double d, float key, float vel = .7f) { PNote n {}; n.t = t; n.d = d; n.key = key; n.vel = vel; return n; }
PFx fx(const char* type, const std::string& id = {}) {
    PFx f {}; f.id = id.empty() ? std::string("f") + type : id; f.type = type; f.on = true; f.mix = 1; f.data = "{}"; f.params = Defs::get().effects.at(type).defaults(); return f;
}
PClip patternClip(int track, int ref, double t, double d) { PClip c {}; c.type = PClip::Pattern; c.track = track; c.ref = ref; c.t = t; c.d = d; c.gain = 1; c.rate = 1; return c; }
PClip audioClip(int track, const std::string& sample, double t, double d, int insert) {
    PClip c {}; c.type = PClip::Audio; c.track = track; c.ref = -1; c.sample = sample; c.t = t; c.d = d; c.gain = 1; c.rate = 1; c.insert = insert; return c;
}
Project empty() {
    Project p; p.tempo = 120; p.tracks.resize(8);
    for (int i = 0; i < 9; i++) { PInsert m {}; m.name = "i" + std::to_string(i); m.vol = .8f; m.width = 1; m.fx.resize(8); if (i) m.sends[0] = .8f; p.inserts.push_back(m); }
    return p;
}
SamplePtr sine(const std::string& id, double seconds, double hz, float amp = .3f) {
    auto s = std::make_shared<Sample>(); s->id = id; s->sampleRate = kSr; s->ch[0].resize((size_t)(seconds * kSr));
    for (size_t i = 0; i < s->ch[0].size(); i++) s->ch[0][i] = amp * (float)std::sin(2 * 3.14159265358979 * hz * (double)i / kSr);
    return s;
}
/** notes, an audio clip, sends, effects and automation: everything the live path has to reproduce */
Project song(bool automate = true) {
    Project p = empty(); p.samples["s"] = sine("s", 9, 330, .2f);
    p.channels.push_back(channel("supersaw", 1, "a")); p.channels.push_back(channel("sampler", 2, "b")); p.channels[1].data = R"({"sample":"bi/kick-house"})"; p.channels.push_back(channel("fm", 3, "c"));
    PPattern pt {}; pt.id = "p"; pt.len = 384; pt.notes.resize(3);
    for (int k = 0; k < 4; k++) { pt.notes[0].push_back(note(k * 96, 60, 57 + k)); pt.notes[1].push_back(note(k * 96, 24, 60)); pt.notes[2].push_back(note(k * 96 + 48, 24, 72 - k)); }
    p.patterns.push_back(pt);
    for (int bar = 0; bar < 4; bar++) p.clips.push_back(patternClip(0, 0, bar * 384, 384));
    p.clips.push_back(audioClip(1, "s", 192, 960, 4));
    p.inserts[1].fx[0] = fx("delay"); p.inserts[2].fx[0] = fx("comp"); p.inserts[3].fx[0] = fx("reverb"); p.inserts[0].fx[0] = fx("limiter"); p.inserts[4].fx[0] = fx("filter");
    p.inserts[1].sends[5] = .5f; p.inserts[5].fx[0] = fx("chorus"); p.inserts[2].eqL = 3; p.inserts[3].pan = -.4f;
    if (!automate) return p;
    int n = 0;
    for (const auto& [target, a, b] : { std::tuple<const char*, float, float> { "tempo", .357f, .5f }, { "mx/1/vol", .8f, .3f }, { "mx/4/fx/ffilter/cut", .9f, .4f }, { "ch/a/pan", .2f, .9f } }) {
        PAuto au {}; au.id = "a" + std::to_string(n); au.target = target; au.len = 1536; au.pts = { { 0, a, 0, false, false }, { 1536, b, 0, false, false } }; au.addr = p.resolve(target); REQUIRE(au.addr.kind != ParamAddr::None); p.autos.push_back(au);
        PClip c {}; c.type = PClip::Auto; c.track = 2 + n; c.ref = n++; c.t = 0; c.d = 1536; p.clips.push_back(c);
    }
    return p;
}

/** drives the engine like an audio device: host blocks of the given sizes, cycled */
struct Live {
    Engine e; std::vector<float> l, r; size_t turn = 0; std::vector<int> sizes;
    Live(int workers, std::vector<int> s = { 128 }) : e(kSr, workers), sizes(std::move(s)) {}
    void start(const Project& p) { e.setProject(share(p)); e.setMode(Sequencer::Song); e.setLoop(false); e.play(); }
    void run(double seconds) {
        const size_t until = l.size() + (size_t)(seconds * kSr); std::vector<float> a, b;
        while (l.size() < until) {
            const int n = sizes[turn++ % sizes.size()]; a.assign((size_t)n, 0); b.assign((size_t)n, 0); e.process(a.data(), b.data(), n);
            l.insert(l.end(), a.begin(), a.end()); r.insert(r.end(), b.begin(), b.end());
        }
    }
    float peak(double from, double to) const { float m = 0; for (size_t i = (size_t)(from * kSr); i < std::min(l.size(), (size_t)(to * kSr)); i++) m = std::max({ m, std::abs(l[i]), std::abs(r[i]) }); return m; }
    float lastPeak(double seconds) const { const double end = (double)l.size() / kSr; return peak(end - seconds, end); }
};

/** largest second difference: a step or a kink shows up here */
float roughness(const std::vector<float>& x, size_t from, size_t to) { float m = 0; for (size_t i = std::max<size_t>(from, 2); i < std::min(to, x.size()); i++) m = std::max(m, std::abs(x[i] - 2 * x[i - 1] + x[i - 2])); return m; }
bool finite(const std::vector<float>& x) { return std::all_of(x.begin(), x.end(), [](float v) { return std::isfinite(v); }); }

std::string slurp(const std::string& path) { std::ifstream f(path, std::ios::binary); return { std::istreambuf_iterator<char>(f), {} }; }
}

TEST_CASE("ctrl-b: live output with odd host blocks equals the render") {
    std::vector<std::pair<std::string, Project>> list { { "synthetic", song() } };
    for (const auto* name : { "nachtfahrt", "betonhimmel", "hinterhof", "morgenroete", "walzwerk" }) {
        auto d = Project::loadFile(assetsDir() + "/demos/" + name + ".json"); Project p = *d; p.loopOn = false; list.push_back({ name, p });
    }
    const std::vector<std::vector<int>> sizes { { 1 }, { 37 }, { 441 }, { 1024 }, { 1, 441, 37, 128, 1024, 129, 3 } };
    size_t turn = 0;
    for (const auto& [name, p] : list) {
        const double seconds = name == "synthetic" ? 7 : 6;
        RenderOptions o; o.workers = 0; o.tail = 0; o.to = std::min(p.songLen(), 16 * p.barTicks());
        const Audio off = renderOffline(share(p), o); const size_t lat = (size_t)Mixer(share(p), kSr, nullptr).latency();
        const int runs = name == "synthetic" ? (int)sizes.size() : 2;
        for (int k = 0; k < runs; k++) {
            const auto& s = name == "synthetic" ? sizes[(size_t)k] : sizes[turn++ % sizes.size()];
            Live live(k % 3, s); live.start(p); live.run(seconds);
            const size_t n = std::min(off.l.size() * 3 / 4, live.l.size() - lat); float diff = 0; size_t first = 0;
            for (size_t i = 0; i < n; i++) { const float d = std::max(std::abs(live.l[i + lat] - off.l[i]), std::abs(live.r[i + lat] - off.r[i])); if (d > 1e-4f && !first) first = i; diff = std::max(diff, d); }
            if (std::getenv("TKB_DIFF")) for (double t = .9; t < 2.0; t += .05) { float d = 0, v = 0; for (size_t i = (size_t)(t * kSr); i < (size_t)((t + .05) * kSr); i++) { d = std::max(d, std::abs(live.l[i + lat] - off.l[i])); v = std::max(v, std::abs(off.l[i])); } std::printf("t %.2f diff %.6f level %.3f lat %zu\n", t, d, v, lat); }
            INFO(name << " block " << s[0] << (s.size() > 1 ? "+" : "") << " diff " << diff << " first " << (double)first / kSr << " s");
            // synthetic only: an effect falls asleep on a block boundary, so its glides stand still a few frames more or less
            // for another host block size (an automated filter wakes up to 2e-4 apart, -70 dB). The demos match exactly enough.
            CHECK(diff <= (name == "synthetic" ? 3e-4f : 1e-4f)); CHECK(n > (size_t)(3 * kSr));
        }
    }
}

TEST_CASE("ctrl-b: stop, seek, loop and edits leave no hanging notes") {
    Project p = empty(); p.channels.push_back(channel("supersaw", 0, "a")); p.channels.push_back(channel("organ", 0, "b"));
    PPattern pt {}; pt.id = "p"; pt.len = 384; pt.notes = { { note(0, 380, 60), note(360, 200, 67) }, { note(0, 380, 48) } }; p.patterns.push_back(pt);
    p.clips.push_back(patternClip(0, 0, 0, 1536)); p.clips.push_back(patternClip(0, 0, 7680, 384));
    for (int workers : { 0, 2 }) {
        Live x(workers, { 37, 441, 1024 }); x.start(p); x.run(1); CHECK(x.lastPeak(.2) > .01f);
        x.e.seek(3072); x.run(4); CHECK(x.lastPeak(.5) < 1e-4f);                                     // seek into a gap
        x.e.seek(0); x.run(1); x.e.stop(); x.run(4); CHECK(x.lastPeak(.5) < 1e-4f);
        x.e.play(); x.run(1); for (int k = 0; k < 60; k++) { x.e.seek(k % 2 ? 0 : 100); x.run(.013); } x.e.stop(); x.run(4); CHECK(x.lastPeak(.5) < 1e-4f);
        for (int k = 0; k < 40; k++) { x.e.play(); x.run(.007); x.e.stop(); x.run(.003); } x.run(4); CHECK(x.lastPeak(.5) < 1e-4f);
        Project loop = p; loop.loopOn = true; loop.loopA = 96; loop.loopB = 192;
        x.e.setProject(share(loop)); x.e.seek(96); x.e.play(); x.run(5); x.e.stop(); x.run(4); CHECK(x.lastPeak(.5) < 1e-4f);
        x.e.setProject(share(p)); x.e.seek(0); x.e.play(); x.run(1);
        Project cut = p; cut.patterns[0].notes = { {}, {} }; x.e.setProject(share(cut)); x.run(4); CHECK(x.lastPeak(.5) < 1e-4f);
        x.e.stop(); x.e.setProject(share(p)); x.e.noteOn(0, { 5, 64, .8f }); x.run(.5); CHECK(x.lastPeak(.2) > .01f); x.e.noteOff(0, 5); x.run(4); CHECK(x.lastPeak(.5) < 1e-4f);
    }
}

TEST_CASE("ctrl-b: a loop region repeats without a seam") {
    Project p = empty(); p.channels.push_back(channel("sampler", 1, "a")); p.channels[0].data = R"({"sample":"bi/kick-house"})";
    PPattern pt {}; pt.id = "p"; pt.len = 384; pt.notes = { { note(0, 24, 60), note(96, 24, 60), note(192, 24, 60), note(288, 24, 60) } }; p.patterns.push_back(pt);
    p.clips.push_back(patternClip(0, 0, 0, 1536)); p.loopOn = true; p.loopA = 384; p.loopB = 768;
    Live x(1, { 441, 37 }); x.e.setProject(share(p)); x.e.setMode(Sequencer::Song); x.e.seek(384); x.e.play(); x.run(9);
    const size_t len = 88200; float diff = 0; for (size_t i = 0; i < len; i++) diff = std::max(diff, std::abs(x.l[len + i] - x.l[2 * len + i]));
    CHECK(x.peak(2, 4) > .05f); CHECK(diff < 1e-4f);

    // a long audio clip across the wrap: the jump may not click
    Project q = empty(); q.samples["s"] = sine("s", 20, 220); q.clips.push_back(audioClip(0, "s", 0, 3840, 0)); q.loopOn = true; q.loopA = 384; q.loopB = 768;
    Live y(0); y.e.setProject(share(q)); y.e.setMode(Sequencer::Song); y.e.seek(384); y.e.play(); y.run(7);
    const float steady = roughness(y.l, 4410, len - 4410), seam = roughness(y.l, len - 2000, len + 2000);
    std::printf("[b] loop seam over an audio clip: roughness %.5f, steady %.5f\n", seam, steady);
    CHECK(seam < .012f);                                     // a hard cut of this sine would be about .1
}

TEST_CASE("ctrl-b: tempo automation keeps notes and audio clips in step") {
    Project p = empty(); p.samples["c"] = sine("c", .2, 1000, .5f);
    p.channels.push_back(channel("sampler", 0, "a")); p.channels[0].data = R"({"sample":"bi/kick-house"})";
    PPattern pt {}; pt.id = "p"; pt.len = 96; pt.notes = { { note(0, 24, 60) } }; p.patterns.push_back(pt);
    PAuto au {}; au.id = "t"; au.target = "tempo"; au.len = 3072; au.pts = { { 0, .2f, 0, false, false }, { 3072, .7f, 0, false, false } }; au.addr = p.resolve("tempo"); p.autos.push_back(au);
    PClip a {}; a.type = PClip::Auto; a.track = 2; a.ref = 0; a.d = 3072; p.clips.push_back(a);
    for (const double at : { 384.0, 1152.0, 2304.0 }) {
        Project notes = p, audio = p;
        notes.clips.push_back(patternClip(0, 0, at, 96)); audio.clips.push_back(audioClip(1, "c", at, 96, 0));
        notes.clips.push_back(audioClip(3, "none", 3000, 1, 0)); audio.clips.push_back(audioClip(3, "none", 3000, 1, 0));
        RenderOptions o; o.workers = 0; o.tail = 0;
        auto onset = [&](const Project& q) { const Audio x = renderOffline(share(q), o); for (size_t i = 0; i < x.l.size(); i++) if (std::abs(x.l[i]) > 1e-4f) return (long)i; return -1L; };
        const long n = onset(notes), c = onset(audio);
        INFO("tick " << at << " note " << n << " clip " << c); CHECK(n > 0); CHECK(std::labs(n - c) <= 8);
    }
}

TEST_CASE("ctrl-b: 200 channels and 5000 clips load and play") {
    json j = { { "format", "taktwerk" }, { "version", 1 }, { "tempo", 140 }, { "channels", json::array() }, { "patterns", json::array() }, { "clips", json::array() }, { "inserts", json::array() } };
    for (int i = 0; i < 17; i++) j["inserts"].push_back(json::object());
    for (int i = 0; i < 200; i++) j["channels"].push_back({ { "id", "c" + std::to_string(i) }, { "type", i % 2 ? "supersaw" : "organ" }, { "insert", i % 17 }, { "vol", .2 } });
    for (int i = 0; i < 100; i++) j["patterns"].push_back({ { "id", "p" + std::to_string(i) }, { "len", 384 }, { "notes", { { "c" + std::to_string(i * 2), { { { "t", 0 }, { "d", 90 }, { "k", 48 + i % 24 } } } } } } });
    for (int i = 0; i < 5000; i++) j["clips"].push_back({ { "type", "pattern" }, { "ref", "p" + std::to_string(i % 100) }, { "track", i % 20 }, { "t", (i / 20) * 384 }, { "d", 384 } });
    double t = now(); const ProjectPtr p = Project::load(j.dump()); const double load = now() - t;
    Engine e(kSr, 2); t = now(); e.setProject(p); const double build = now() - t; e.setMode(Sequencer::Song); e.play();
    float l[512], r[512]; t = now(); for (int k = 0; k < 172; k++) e.process(l, r, 512); const double run = now() - t;
    t = now(); e.setProject(p); const double edit = now() - t;
    for (int k = 0; k < 20; k++) e.process(l, r, 512);
    CHECK(p->channels.size() == 200); CHECK(p->clips.size() == 5000); CHECK(std::isfinite(l[0]));
    std::printf("[b] 200 channels, 5000 clips: load %.2f s, build %.2f s, edit %.2f s, 2 s of audio in %.2f s\n", load, build, edit, run);
    CHECK(load + build < 20); CHECK(edit < 5);
}

TEST_CASE("ctrl-b: damaged and hostile project files give an error or a playable project") {
    const json demo = json::parse(slurp(assetsDir() + "/demos/nachtfahrt.json"));
    std::mt19937 rng(7);
    auto pick = [&](size_t n) { return (size_t)(rng() % (uint32_t)std::max<size_t>(n, 1)); };
    const std::vector<json> junk { nullptr, true, -1, 0, 1, 1e-9, 1e9, -1e300, 1e300, 3.5, 2147483648.0, 4294967295.0, "", "x", "mx/0/fx//cut", "ch/x/p/y", std::string(10000, 'a'), json::array(), json::object(), json::array({ 1, 2 }), json::array({ nullptr }) };
    auto mutate = [&](json& root) {
        json* at = &root;
        for (int depth = 0; depth < 8; depth++) {
            if (!at->is_structured() || at->empty() || (depth > 1 && rng() % 4 == 0)) break;
            auto it = at->begin(); std::advance(it, (long)pick(at->size())); at = &*it;
        }
        switch (rng() % 6) {
            case 0: if (at->is_structured() && !at->empty()) { auto it = at->begin(); std::advance(it, (long)pick(at->size())); at->erase(it); } else *at = nullptr; break;
            case 1: if (at->is_array() && !at->empty()) { const json x = (*at)[pick(at->size())]; for (size_t k = 1 + pick(40); k--;) at->push_back(x); } else if (at->is_number()) *at = -at->get<double>(); else *at = junk[pick(junk.size())]; break;
            case 2: if (at->is_number()) *at = at->get<double>() * (rng() % 2 ? 1e4 : 1e-4); else if (at->is_string()) *at = at->get<std::string>() + "/.."; else *at = junk[pick(junk.size())]; break;
            default: *at = junk[pick(junk.size())]; break;
        }
    };
    int loaded = 0, played = 0, rejected = 0, other = 0; double slowest = 0; int slowestAt = -1;
    const char* only = std::getenv("TKB_FUZZ"); const int rounds = only ? std::atoi(only) : 2000;
    const std::string whole = demo.dump();
    for (int k = 0; k < rounds; k++) {
        std::string text;
        if (k % 10 == 9) { text = whole; for (int i = 0; i < 5; i++) text[pick(text.size())] = (char)rng(); if (rng() % 2) text.resize(pick(text.size())); }
        else { json j = demo; for (size_t i = 1 + pick(6); i--;) mutate(j); text = j.dump(-1, ' ', false, json::error_handler_t::replace); }
        const double t = now();
        try {
            const ProjectPtr p = Project::load(text); loaded++;
            // whatever loads must survive saving and loading again, and saving must be stable from then on
            const std::string saved = p->save(); const ProjectPtr again = Project::load(saved);
            const auto kept = (size_t)std::count_if(p->clips.begin(), p->clips.end(), [](const PClip& c) { return c.type == PClip::Audio || c.ref >= 0; });   // clips without content are not written
            CHECK_MESSAGE((again->channels.size() == p->channels.size() && again->clips.size() == kept && again->patterns.size() == p->patterns.size() && again->autos.size() == p->autos.size()), "mutation " << k << " loses content when saved");
            auto plain = [](const std::string& t) { json q = json::parse(t); for (auto& c : q["clips"]) c.erase("id"); for (auto& pt : q["patterns"]) for (auto& l : pt["notes"]) for (auto& n : l) n.erase("id"); return q; };   // uids are new on every load
            const bool stable = plain(Project::load(again->save())->save()) == plain(again->save()); CHECK_MESSAGE(stable, "mutation " << k << " does not save stably");
            if (k % 4 == 0 && p->channels.size() < 400) {
                Engine e(kSr, 1); e.setProject(p); e.setMode(Sequencer::Song); e.play();
                float l[512], r[512]; for (int b = 0; b < 8; b++) e.process(l, r, 512);
                e.seek(3000); for (int b = 0; b < 8; b++) e.process(l, r, 512);
                played++; CHECK(std::isfinite(l[511]));
            }
        } catch (const std::bad_alloc&) { other++; std::printf("[b] mutation %d: out of memory\n", k); }
        catch (const std::runtime_error&) { rejected++; }
        catch (const std::exception& e) { other++; std::printf("[b] mutation %d: %s\n", k, e.what()); }
        if (now() - t > slowest) { slowest = now() - t; slowestAt = k; }
    }
    std::printf("[b] fuzz: %d loaded, %d played, %d rejected, %d other errors, slowest %.2f s (mutation %d)\n", loaded, played, rejected, other, slowest, slowestAt);
    CHECK(other == 0); CHECK(slowest < 20);
}

TEST_CASE("ctrl-b: extreme but well formed projects stay cheap") {
    auto timed = [](const char* what, const json& j) {
        const double t = now(); double built = 0;
        try { const ProjectPtr p = Project::load(j.dump()); Engine e(kSr, 0); e.setProject(p); e.setMode(Sequencer::Song); e.play(); built = now() - t; float l[128], r[128]; for (int b = 0; b < 4; b++) e.process(l, r, 128); }
        catch (const std::exception& x) { std::printf("[b] %s: %s\n", what, x.what()); }
        std::printf("[b] %s: build %.2f s, total %.2f s\n", what, built, now() - t);
        CHECK_MESSAGE(now() - t < 3, what);
    };
    const json head = { { "format", "taktwerk" }, { "channels", json::array() } };
    {   // dense send graph with sidechains: routing must not explode
        json j = head; j["inserts"] = json::array();
        for (int i = 0; i < 26; i++) { json m = { { "sends", json::object() } }; for (int k = i + 1; k < 26; k++) m["sends"][std::to_string(k)] = .5; j["inserts"].push_back(m); }
        j["inserts"][25]["fx"] = { { { "type", "sidechain" }, { "params", { { "sc", 1 } } } } };
        timed("26 inserts all to all with a sidechain", j);
    }
    {
        json j = head; j["inserts"] = json::array();
        for (int i = 0; i < 256; i++) { json m = { { "sends", json::object() } }; for (int k = 0; k < 256; k++) m["sends"][std::to_string(k)] = .5; j["inserts"].push_back(m); }
        timed("256 inserts fully connected", j);
    }
    {   // a loop region far shorter than a frame
        json j = head; j["loop"] = { { "on", true }, { "a", 0 }, { "b", 2e-7 } }; j["clips"] = { { { "type", "audio" }, { "ref", "bi/kick-house" }, { "t", 0 }, { "d", 384 } } };
        timed("tiny loop region", j);
    }
}

TEST_CASE("ctrl-b: cyclic sends stay silent loops free") {
    std::mt19937 rng(3);
    for (int round = 0; round < 30; round++) {
        Project p = empty(); p.channels.push_back(channel("supersaw", 1 + (int)(rng() % 8), "a"));
        PPattern pt {}; pt.id = "p"; pt.len = 384; pt.notes = { { note(0, 96, 60) } }; p.patterns.push_back(pt); p.clips.push_back(patternClip(0, 0, 0, 384));
        for (int i = 0; i < 9; i++) for (int k = 0; k < 4; k++) p.inserts[(size_t)i].sends[(int)(rng() % 9)] = 1;
        for (int i = 1; i < 9; i += 3) { p.inserts[(size_t)i].fx[0] = fx("sidechain"); p.inserts[(size_t)i].fx[0].params[(size_t)Defs::get().effects.at("sidechain").index("sc")] = (float)(rng() % 9); }
        RenderOptions o; o.workers = round % 3; o.tail = 3; const Audio a = renderOffline(share(p), o);
        CHECK(finite(a.l)); float peak = 0; for (float v : a.l) peak = std::max(peak, std::abs(v)); CHECK(peak < 40);
        float end = 0; for (size_t i = a.l.size() - 2000; i < a.l.size(); i++) end = std::max(end, std::abs(a.l[i])); CHECK(end < 1e-2f);
    }
}

TEST_CASE("ctrl-b: every kind of automation target is audible and click free or known to do nothing") {
    Project base = empty();
    base.channels.push_back(channel("supersaw", 1, "a"));
    PPattern pt {}; pt.id = "p"; pt.len = 1536; pt.notes = { { note(0, 1536, 57), note(0, 1536, 64) } }; base.patterns.push_back(pt);
    base.clips.push_back(patternClip(0, 0, 0, 1536));
    base.inserts[1].fx[0] = fx("gain", "g"); base.inserts[1].sends[2] = .5f; base.inserts[2].fx[0] = fx("filter", "h");
    RenderOptions o; o.workers = 0; o.tail = 0;
    struct Case { const char* path; float from, to; bool works; };
    const Case cases[] = {
        { "tempo", .3f, .6f, true }, { "swing", 0, 1, false }, { "masterPitch", .5f, .7f, true },
        { "ch/a/vol", .8f, .2f, true }, { "ch/a/pan", 0, 1, true }, { "ch/a/pitch", .5f, .7f, true }, { "ch/a/p/fCut", .9f, .2f, true },
        { "ch/a/arpMode", 0, 1, false }, { "ch/a/arpGate", 0, 1, false }, { "ch/a/echoFb", 0, 1, false },
        { "mx/1/vol", .8f, .2f, true }, { "mx/1/pan", .5f, 1, true }, { "mx/1/width", .5f, 0, true },
        { "mx/1/eqL", .5f, 1, true }, { "mx/1/eqM", .5f, 1, true }, { "mx/1/eqH", .5f, 1, true },
        { "mx/1/send/2", 0, 1, true }, { "mx/1/fx/g/~mix", 1, 0, false /* gain at unity */ }, { "mx/2/fx/h/~mix", 1, 0, true }, { "mx/2/fx/h/cut", .9f, .2f, true },
        { "ch/a/mute", 0, 1, false }, { "mx/1/mute", 0, 1, false }, { "mx/2/fx/h/~on", 1, 0, true },
    };
    for (const Case& c : cases) {
        Project b = base; const bool tempo = std::string(c.path) == "tempo";
        if (tempo) for (int k = 1; k < 16; k++) b.patterns[0].notes[0].push_back(note(k * 96, 24, 76));   // a held chord alone does not show the tempo
        Project p = b; const ParamAddr addr = p.resolve(c.path);
        PAuto au {}; au.id = "x"; au.target = c.path; au.addr = addr; au.len = 1536; au.pts = { { 0, c.from, 0, false, false }, { 192, c.from, 0, false, false }, { 1344, c.to, 0, false, false } }; p.autos.push_back(au);
        PClip a {}; a.type = PClip::Auto; a.track = 1; a.ref = 0; a.d = 1536; p.clips.push_back(a);
        const Audio x = renderOffline(share(p), o), still = renderOffline(share(b), o);
        // a brighter sound is rougher by itself: compare with the target held constant at both ends of the fade
        float limit = std::max(roughness(still.l, 4410, still.l.size() - 4410), 1e-4f);
        for (const float v : { c.from, c.to }) {
            Project q = p; q.autos[0].pts = { { 0, v, 0, false, false } }; const Audio y = renderOffline(share(q), o);
            limit = std::max({ limit, roughness(y.l, 4410, y.l.size() - 4410), roughness(y.r, 4410, y.r.size() - 4410) });
        }
        double diff = 0, ref = 1e-12; const size_t n = std::min(x.l.size(), still.l.size());
        for (size_t i = n / 2; i < n; i++) { diff += std::pow((double)x.l[i] - still.l[i], 2) + std::pow((double)x.r[i] - still.r[i], 2); ref += std::pow((double)still.l[i], 2) + std::pow((double)still.r[i], 2); }
        const double change = std::sqrt(diff / ref); const float rough = std::max(roughness(x.l, 4410, x.l.size() - 4410), roughness(x.r, 4410, x.r.size() - 4410)) / limit;
        if (std::getenv("TKB_VERBOSE")) std::printf("[b] auto %-18s kind %2d change %.3f roughness %.1f\n", c.path, (int)addr.kind, change, rough);
        INFO(c.path << " change " << change << " roughness " << rough);
        if (c.works) { CHECK(change > .02); CHECK(rough < 3); }
        else CHECK(change < 1e-3);
    }
}

namespace {
const ModuleDef& nanDef() { static const ModuleDef d = [] { ModuleDef m; m.id = m.name = "nan"; return m; }(); return d; }
/** emits NaN and infinity while a note is held */
struct Broken final : Instrument {
    bool on = false; Broken() : Instrument(nanDef()) {}
    void prepare(double) override {}
    void noteOn(const Note&) override { on = true; }
    void noteOff(int64_t) override { on = false; }
    void kill(int64_t) override { on = false; }
    void render(float* l, float* r, int n) override { if (on) for (int k = 0; k < n; k++) { l[k] = k % 2 ? std::numeric_limits<float>::quiet_NaN() : std::numeric_limits<float>::infinity(); r[k] = l[k]; } }
    bool active() const override { return on; }
};
std::unique_ptr<Instrument> (*previousFactory)(std::string_view) = nullptr;
std::unique_ptr<Instrument> brokenFactory(std::string_view id) { if (id == "nan") return std::make_unique<Broken>(); return previousFactory(id); }
}

TEST_CASE("ctrl-b: non-finite samples from a module or a clip do not poison the mix") {
    previousFactory = detail::instrumentFactory; detail::instrumentFactory = brokenFactory;
    for (const bool fromClip : { false, true }) {
        Project p = empty(); p.channels.push_back(channel("organ", 0, "ok")); p.inserts[1].fx[0] = fx("reverb"); p.inserts[1].eqL = 3; p.inserts[0].fx[0] = fx("delay");
        PPattern pt {}; pt.id = "p"; pt.len = 1536; pt.notes = { { note(0, 1536, 60) } };
        if (fromClip) {
            auto s = std::make_shared<Sample>(); s->id = "bad"; s->sampleRate = kSr; s->ch[0].assign(4410, std::numeric_limits<float>::quiet_NaN()); p.samples["bad"] = s;
            p.clips.push_back(audioClip(1, "bad", 0, 384, 1));
        } else { p.channels.push_back(channel("nan", 1, "bad")); pt.notes.push_back({ note(0, 48, 60) }); }
        p.patterns.push_back(pt); p.clips.push_back(patternClip(0, 0, 0, 1536));
        RenderOptions o; o.workers = 0; o.tail = 0; const Audio a = renderOffline(share(p), o);
        INFO((fromClip ? "clip" : "instrument")); CHECK(finite(a.l)); CHECK(finite(a.r));
        float late = 0; for (size_t i = a.l.size() / 2; i < a.l.size(); i++) late = std::max(late, std::abs(a.l[i])); CHECK(late > .01f);
    }
    detail::instrumentFactory = previousFactory;
}

TEST_CASE("ctrl-b: a stop gets through while the project is replaced again and again") {
    Project a = song(false), b = a; b.inserts.resize(10, b.inserts[1]);           // other insert count: full swap each time
    Live x(1); x.start(a); x.run(.5);
    x.e.stop();
    int blocks = 0;
    for (; blocks < 600 && (blocks < 2 || x.e.tick() != 0); blocks++) { x.e.setProject(share(blocks % 2 ? a : b)); x.run(.003); }
    std::printf("[b] stop took effect after %d blocks under continuous setProject\n", blocks);
    CHECK(blocks < 40);
}

TEST_CASE("ctrl-b: no callbacks, then destruction while playing") {
    for (int k = 0; k < 20; k++) {
        auto e = std::make_unique<Engine>(kSr, k % 4); const Project p = song();
        e->setProject(share(p)); e->setMode(Sequencer::Song); e->play(); float l[256], r[256];
        for (int b = 0; b < k; b++) e->process(l, r, 256);
        // the device is gone: the control thread must never wait for it
        Project q = p; for (int n = 0; n < 8; n++) { q.channels[0].vol = .1f * (float)n; if (n == 4) q.inserts.push_back(q.inserts[1]); e->setProject(share(q)); e->noteOn(0, { n, 60, .8f }); }
        for (int n = 0; n < 3000; n++) { e->noteOff(0, n); e->seek(n); }
        if (k % 2) for (int b = 0; b < 3; b++) e->process(l, r, 256);
        e.reset();
    }
    CHECK(true);
}
