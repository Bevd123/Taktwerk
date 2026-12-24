// Project model and sequencer (timing checks of the web version's engine.test.cjs, plus a comparison with the original).
#include "doctest.h"
#include "json.hpp"
#include "tk/engine.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <stdexcept>
#include <string>
#include <tuple>

using namespace tk;
using nlohmann::json;

namespace {
constexpr double kSr = 44100;
const char* const kDemos[] = { "betonhimmel", "hinterhof", "morgenroete", "nachtfahrt", "walzwerk" };
std::string demo(const char* n) { return assetsDir() + "/demos/" + n + ".json"; }

// one sampler channel "c", one pattern "p", 120 BPM
json base() {
    return { { "format", "taktwerk" }, { "version", 1 }, { "tempo", 120 },
        { "channels", json::array({ { { "id", "c" }, { "type", "sampler" } } }) },
        { "patterns", json::array({ { { "id", "p" }, { "name", "P" }, { "len", 0 }, { "notes", { { "c", json::array() } } } } }) },
        { "clips", json::array() }, { "autos", json::array() } };
}
json note(double t, double d, int k, double v = .8) { return { { "t", t }, { "d", d }, { "k", k }, { "v", v } }; }
json& notes(json& j) { return j["patterns"][0]["notes"]["c"]; }
ProjectPtr load(const json& j) { return Project::load(j.dump()); }

struct Ev { Event e; int64_t frame; };
struct Run { std::vector<Ev> ev; int64_t frames = 0; };
/** plays until the end plus `tail` seconds; block sizes from next() */
template <class F> Run run(Sequencer& s, F next, double tail = 3) {
    Run r; std::vector<Event> out; out.reserve(65536);
    int64_t after = -1;
    while (after < 0 || r.frames < after) {
        const int n = next();
        out.clear(); s.advance(n, out);
        for (const auto& e : out) { REQUIRE(e.offset >= 0); REQUIRE(e.offset < n); r.ev.push_back({ e, r.frames + e.offset }); }
        r.frames += n;
        if (after < 0 && s.ended()) after = r.frames + (int64_t)(tail * kSr);
        REQUIRE(r.frames < (int64_t)(kSr * 1200));
    }
    return r;
}
Run play(const ProjectPtr& p, Sequencer::Mode mode = Sequencer::Song, int block = 128, double from = 0) {
    Sequencer s; s.prepare(kSr); s.setProject(p); s.setMode(mode, 0); s.play(from);
    return run(s, [block] { return block; });
}
struct On { double time, dur; int ch; float key, vel; };
std::vector<On> ons(const Run& r) {
    std::vector<On> o; std::map<int64_t, size_t> open;
    for (const auto& x : r.ev) {
        if (x.e.type == Event::NoteOn) { open[x.e.note.id] = o.size(); o.push_back({ x.frame / kSr, -1, x.e.channel, x.e.note.key, x.e.note.vel }); }
        if (x.e.type == Event::NoteOff) { const auto i = open.find(x.e.note.id); REQUIRE(i != open.end()); o[i->second].dur = x.frame / kSr - o[i->second].time; open.erase(i); }
    }
    CHECK(open.empty());   // every note is released
    return o;
}
std::vector<double> times(const std::vector<On>& o) { std::vector<double> t; for (const auto& n : o) t.push_back(std::round(n.time * 1e4) / 1e4); return t; }
int count(const Run& r, Event::Type t) { return (int)std::count_if(r.ev.begin(), r.ev.end(), [t](const Ev& x) { return x.e.type == t; }); }

std::string b64(const std::string& s) {
    static const char* A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o; int bits = 0; uint32_t acc = 0;
    for (const unsigned char c : s) { acc = (acc << 8) | c; bits += 8; while (bits >= 6) { bits -= 6; o += A[(acc >> bits) & 63]; } }
    if (bits) o += A[(acc << (6 - bits)) & 63];
    while (o.size() % 4) o += '=';
    return o;
}

/** runs the original JS sequencer; false if node or the web sources are not there */
bool dumpJs(const std::string& project, json& out) {
    namespace fs = std::filesystem;
    const char* env = std::getenv("TK_WEB");
    const fs::path web = env ? fs::path(env) : fs::path(assetsDir()).parent_path().parent_path() / "taktwerk";
    if (!fs::exists(web / "js/audio/sequencer.js")) return false;
    const fs::path script = fs::path(__FILE__).parent_path() / "tools/dump_js.mjs", file = fs::temp_directory_path() / "tk_b1_js.json";
    const auto q = [](const fs::path& p) { return "\"" + p.string() + "\""; };
    fs::remove(file);
    if (std::system(("node " + q(script) + " " + q(web) + " " + q(fs::path(assetsDir()) / "defs.json") + " " + q(project) + " " + q(file)).c_str()) != 0) return false;
    std::ifstream f(file); out = json::parse(f); return true;
}

/** notes, slides, parameter changes and clip starts of a whole song against the original */
void compare(const std::string& file) {
    json js;
    if (!dumpJs(file, js)) { MESSAGE("node or web sources missing, comparison skipped"); return; }
    const auto P = Project::loadFile(file);
    const Run r = play(P);
    auto cpp = ons(r);
    using Key = std::tuple<int, double, double, double>;           // channel, key, velocity, time
    const auto order = [](const Key& a, const Key& b) {
        const auto g = [](const Key& k) { return std::make_tuple(std::get<0>(k), std::llround(std::get<1>(k) * 100), std::llround(std::get<2>(k) * 1000), std::get<3>(k)); };
        return g(a) < g(b); };
    std::vector<std::pair<Key, double>> a, b;
    for (const auto& n : cpp) a.push_back({ { n.ch, n.key, n.vel, n.time }, n.dur });
    for (const auto& n : js["notes"]) b.push_back({ { n["ch"], n["key"], n["vel"], n["time"] }, n["dur"] });
    const auto byKey = [&](const auto& x, const auto& y) { return order(x.first, y.first); };
    std::sort(a.begin(), a.end(), byKey); std::sort(b.begin(), b.end(), byKey);
    REQUIRE(a.size() == b.size());
    int bad = 0; double worst = 0;
    for (size_t i = 0; i < a.size(); i++) {
        const double dt = std::abs(std::get<3>(a[i].first) - std::get<3>(b[i].first)), dd = std::abs(a[i].second - b[i].second);
        worst = std::max({ worst, dt, dd });
        if (std::get<0>(a[i].first) != std::get<0>(b[i].first) || std::abs(std::get<1>(a[i].first) - std::get<1>(b[i].first)) > 1e-3 || std::abs(std::get<2>(a[i].first) - std::get<2>(b[i].first)) > 1e-4 || dt > .001 || dd > .001) bad++;
    }
    CHECK(bad == 0);
    std::vector<const Ev*> params, clips, slides;
    for (const auto& x : r.ev) {
        if (x.e.type == Event::Param || (x.e.type == Event::Tempo && x.e.autoIndex >= 0)) params.push_back(&x);
        if (x.e.type == Event::ClipStart) clips.push_back(&x);
        if (x.e.type == Event::Slide) slides.push_back(&x);
    }
    REQUIRE(params.size() == js["params"].size()); REQUIRE(clips.size() == js["clips"].size()); REQUIRE(slides.size() == js["slides"].size());
    for (size_t i = 0; i < params.size(); i++) {
        const auto& w = js["params"][i]; const Event& e = params[i]->e;
        REQUIRE(P->autos[(size_t)e.autoIndex].target == w["target"].get<std::string>());
        CHECK(e.value == doctest::Approx(w["value"].get<double>()).epsilon(1e-4));
        CHECK(std::abs(params[i]->frame / kSr - w["time"].get<double>()) < .001);
    }
    const auto at = [](const json& list) { std::vector<std::pair<double, int>> v; for (const auto& c : list) v.push_back({ c["time"], c.value("clip", c.value("ch", 0)) }); std::sort(v.begin(), v.end()); return v; };
    const auto wc = at(js["clips"]), ws = at(js["slides"]);
    for (size_t i = 0; i < clips.size(); i++) { CHECK(std::abs(clips[i]->frame / kSr - wc[i].first) < .001); }
    for (size_t i = 0; i < slides.size(); i++) { CHECK(std::abs(slides[i]->frame / kSr - ws[i].first) < .001); }
    MESSAGE(file.substr(file.find_last_of('/') + 1), ": ", a.size(), " notes, ", params.size(), " params, ", clips.size(), " clips, ", slides.size(), " slides, worst ", worst * 1000, " ms");
}

/** everything the sequencer does at once */
json stress() {
    json j = base();
    j["swing"] = .7;
    j["channels"] = json::array({ { { "id", "c" }, { "type", "sampler" }, { "echoN", 3 }, { "echoTime", 18 }, { "echoFb", .6 }, { "echoPitch", 5 } },
        { { "id", "a" }, { "type", "supersaw" }, { "arpMode", 3 }, { "arpRate", 5 }, { "arpOct", 2 } },
        { { "id", "r" }, { "type", "supersaw" }, { "arpMode", 4 }, { "arpRate", 3 }, { "echoN", 1 } },
        { { "id", "k" }, { "type", "acid" }, { "arpMode", 5 }, { "arpRate", 1 } } });
    auto& n = j["patterns"][0]["notes"];
    n["c"] = json::array({ note(0, 24, 60), note(24, 12, 62, .7), note(96, 200, 36), note(120, 48, 48), note(360, 96, 72, .03) });
    n["c"][3]["slide"] = true;
    n["a"] = json::array({ note(0, 100, 67), note(0, 100, 60), note(0, 90, 64), note(192, 50, 55) });
    n["r"] = json::array({ note(48, 144, 50), note(48, 144, 57), note(48, 144, 62) });
    n["k"] = json::array({ note(288, 96, 40), note(288, 96, 47) });
    j["clips"] = json::array({ { { "type", "pattern" }, { "ref", "p" }, { "track", 0 }, { "t", 0 }, { "d", 1000 }, { "off", 30 } },
        { { "type", "pattern" }, { "ref", "p" }, { "track", 1 }, { "t", 1011 }, { "d", 500 } },
        { { "type", "auto" }, { "ref", "t" }, { "track", 2 }, { "t", 200 }, { "d", 700 }, { "off", 10 } },
        { { "type", "auto" }, { "ref", "v" }, { "track", 3 }, { "t", 0 }, { "d", 1500 } },
        { { "type", "audio" }, { "ref", "bi/loop-dnb" }, { "track", 4 }, { "t", 387 }, { "d", 384 } } });
    j["autos"] = json::array({ { { "id", "t" }, { "target", "tempo" }, { "len", 700 }, { "points", json::array({ { { "t", 0 }, { "v", .2 }, { "c", .6 } }, { { "t", 300 }, { "v", .7 }, { "smooth", true } }, { { "t", 450 }, { "v", .3 }, { "hold", true } }, { { "t", 600 }, { "v", .5 } } }) } },
        { { "id", "v" }, { "target", "ch/c/vol" }, { "len", 1500 }, { "points", json::array({ { { "t", 0 }, { "v", 0 }, { "c", -.8 } }, { { "t", 1400 }, { "v", 1 } } }) } } });
    return j;
}
} // namespace

TEST_CASE("sequencer: pattern length and beats") {
    json j = base(); for (int i = 0; i < 4; i++) notes(j).push_back(note(i * 96, 48, 60, .5));
    const auto P = load(j);
    CHECK(P->patLen(P->patterns[0]) == 384);
    const Run r = play(P, Sequencer::Pattern);
    CHECK(times(ons(r)) == std::vector<double> { 0, .5, 1, 1.5 });
    CHECK(ons(r)[0].dur == doctest::Approx(.25).epsilon(1e-4));
    Sequencer s; s.prepare(kSr); s.setProject(P);
    CHECK(s.seconds(0, 384) == doctest::Approx(2));
}

TEST_CASE("sequencer: clip offset wraps, clip end truncates, track mute and solo") {
    json j = base(); for (int i = 0; i < 4; i++) notes(j).push_back(note(i * 96, 48, 60, .5));
    j["clips"].push_back({ { "type", "pattern" }, { "ref", "p" }, { "track", 0 }, { "t", 384 }, { "d", 600 }, { "off", 96 } });
    auto o = ons(play(load(j)));
    CHECK(times(o) == std::vector<double> { 2, 2.5, 3, 3.5, 4, 4.5, 5 });
    CHECK(o.back().dur == doctest::Approx(.125).epsilon(1e-3));   // 24 ticks left of the clip
    j["tracks"] = json::array({ { { "mute", true } } });
    CHECK(ons(play(load(j))).empty());
    j["tracks"] = json::array({ { { "mute", false } }, { { "solo", true } } });
    CHECK(ons(play(load(j))).empty());
}

TEST_CASE("sequencer: swing, arpeggio, echo") {
    json j = base(); j["swing"] = 1; notes(j) = json::array({ note(24, 12, 60) });
    CHECK(ons(play(load(j), Sequencer::Pattern)).at(0).time == doctest::Approx(.125 + 12 * 60.0 / 120 / 96).epsilon(1e-4));

    j = base(); j["channels"][0]["arpMode"] = 1; j["channels"][0]["arpRate"] = 3;
    notes(j) = json::array({ note(0, 96, 60), note(0, 96, 64), note(0, 96, 67) });
    std::vector<float> keys; for (const auto& n : ons(play(load(j), Sequencer::Pattern))) keys.push_back(n.key);
    CHECK(keys == std::vector<float> { 60, 64, 67, 60 });

    j = base(); j["channels"][0]["echoN"] = 2; j["channels"][0]["echoTime"] = 36; j["channels"][0]["echoFb"] = .5;
    notes(j) = json::array({ note(0, 24, 60, .8) });
    const auto o = ons(play(load(j), Sequencer::Pattern));
    REQUIRE(o.size() == 3);
    CHECK(o[2].time == doctest::Approx(72 * 60.0 / 120 / 96).epsilon(1e-3)); CHECK(o[2].vel == doctest::Approx(.2));
}

TEST_CASE("sequencer: tempo and volume automation") {
    json j = base(); notes(j) = json::array({ note(0, 384, 60) });
    j["clips"] = json::array({ { { "type", "pattern" }, { "ref", "p" }, { "track", 0 }, { "t", 0 }, { "d", 384 } }, { { "type", "auto" }, { "ref", "a" }, { "track", 1 }, { "t", 0 }, { "d", 384 } } });
    j["autos"] = json::array({ { { "id", "a" }, { "target", "tempo" }, { "points", json::array({ { { "t", 0 }, { "v", (60 - 20) / 280.0 } } }) } } });
    auto P = load(j);
    Sequencer s; s.prepare(kSr); s.setProject(P); s.setMode(Sequencer::Song, 0);
    CHECK(s.seconds(0, 384) == doctest::Approx(4));
    const Run r = play(P);
    CHECK(ons(r).at(0).dur == doctest::Approx(4));
    j["autos"][0]["target"] = "ch/c/vol"; j["autos"][0]["points"] = json::array({ { { "t", 0 }, { "v", 0 } }, { { "t", 384 }, { "v", .8 } } });
    const Run v = play(load(j));
    float last = -1; int n = 0;
    for (const auto& x : v.ev) if (x.e.type == Event::Param) { CHECK(x.e.value > last); last = x.e.value; CHECK(x.frame == std::llround(n * 6 * kSr * 60 / (120 * 96))); n++; }
    CHECK(n == 64);
}

TEST_CASE("automation curves match autocurve.js") {
    PAuto a; a.pts = { { 0, .2f, 0, false, false }, { 100, 1, .5f, false, false }, { 200, 0, -1, false, false }, { 300, 1, 0, true, false }, { 400, .5f, 0, false, true }, { 500, 1.5f, 0, false, false } };
    CHECK(a.value(-5) == doctest::Approx(.2)); CHECK(a.value(50) == doctest::Approx(.6));
    CHECK(a.value(150) == doctest::Approx(1 - (.5 + .49 * .5)));          // curvature: middle maps to .5 + .49c
    CHECK(a.value(250) == doctest::Approx(.01));
    CHECK(a.value(399) == doctest::Approx(1)); CHECK(a.value(400) == doctest::Approx(.5));
    CHECK(a.value(425) == doctest::Approx(.5 + 1.0 * (.25 * .25 * (3 - .5))));
    CHECK(a.value(900) == 1);
    CHECK(PAuto {}.value(3) == .5f);
}

TEST_CASE("model: parameter paths and ranges") {
    const auto P = Project::loadFile(demo("nachtfahrt"));
    const auto t = P->resolve("tempo"); CHECK(t.kind == ParamAddr::Tempo); CHECK(t.def.min == 20); CHECK(t.def.max == 300);
    CHECK(P->resolve("masterPitch").def.min == -1200);
    const std::string c = P->channels[0].id;
    CHECK(P->resolve("ch/" + c + "/vol").kind == ParamAddr::ChVol);
    CHECK(P->resolve("ch/" + c + "/echoTime").def.max == 192);
    const auto cp = P->resolve("ch/" + c + "/p/fCut"); CHECK(cp.kind == ParamAddr::ChParam); CHECK(cp.def.id == "fCut"); CHECK(cp.def.max > 1000);
    CHECK(P->resolve("mx/3/eqM").def.min == -18); CHECK(P->resolve("mx/3/width").def.max == 2);
    const auto send = P->resolve("mx/9/send/11"); CHECK(send.kind == ParamAddr::Send); CHECK(send.a == 9); CHECK(send.b == 11);
    for (const auto& a : P->autos) CHECK(a.addr.kind != ParamAddr::None);
    for (const auto& a : P->autos) if (a.addr.kind == ParamAddr::FxParam) { CHECK(a.addr.a == 7); CHECK(a.addr.def.id == "cut"); CHECK(P->resolve("mx/7/fx/" + P->inserts[7].fx[(size_t)a.addr.b].id + "/~mix").kind == ParamAddr::FxMix); }
    for (const char* bad : { "", "x", "ch/nope/vol", "ch//p/a", "mx/99/vol", "mx/1/fx/none/a", "mx/-1/pan", "mx/1/send/99", "ch/a/p" }) CHECK(P->resolve(bad).kind == ParamAddr::None);
}

TEST_CASE("model: demos load") {
    for (const char* d : kDemos) {
        CAPTURE(std::string(d));
        const auto P = Project::loadFile(demo(d));
        CHECK(P->channels.size() > 3); CHECK(P->inserts.size() == 17); CHECK(P->tracks.size() >= 24); CHECK(P->songLen() > 384);
        for (const auto& c : P->channels) CHECK(c.params.size() == Defs::get().instruments.at(c.type).params.size());
        for (const auto& c : P->clips) { if (c.type == PClip::Audio) CHECK(P->sample(c.sample)); else CHECK(c.ref >= 0); }
    }
}

TEST_CASE("model: embedded samples, defaults, unknown types and damaged files") {
    std::string wav = "RIFF"; auto w = [&](uint32_t x, int n) { for (int i = 0; i < n; i++) wav += (char)(x >> (8 * i)); };
    w(36 + 6, 4); wav += "WAVEfmt "; w(16, 4); w(1, 2); w(1, 2); w(48000, 4); w(144000, 4); w(3, 2); w(24, 2); wav += "data"; w(6, 4); w(0x400000, 3); w(0xC00000, 3);
    json j = base();
    j["samples"] = { { "s1", { { "name", "Ich" } } } }; j["audio"] = { { "s1", b64(wav) }, { "s2", "!!!" } };
    j["channels"].push_back({ { "id", "x" }, { "type", "no-such-instrument" }, { "params", { { "q", 1 } } } });
    j["inserts"] = json::array({ { { "fx", json::array({ { { "id", "f" }, { "type", "no-such-fx" } }, nullptr }) } }, json::object() });
    const auto P = load(j);
    const auto s = P->sample("s1"); REQUIRE(s);
    CHECK(s->name == "Ich"); CHECK(s->sampleRate == 48000); CHECK(s->frames() == 2); CHECK(s->ch[1].empty()); CHECK(s->ch[0][0] == .5f); CHECK(s->ch[0][1] == -.5f);
    CHECK_FALSE(P->sample("s2")); CHECK(P->sample("bi/kick-house"));
    CHECK(P->channels[0].vol == .8f); CHECK(P->channels[0].echoTime == 36); CHECK(P->channels[0].arpRate == 3); CHECK(P->channels[1].params.empty());
    CHECK(P->inserts.size() == 2); CHECK(P->inserts[1].sends.at(0) == .8f); CHECK(P->inserts[0].sends.empty()); CHECK(P->inserts[0].fx.size() == 8); CHECK(P->inserts[0].fx[0].on);
    CHECK(P->loopB == 1536); CHECK(P->sigN == 4);

    for (const char* bad : { "", "{", "[1,2]", "{\"format\":\"x\",\"channels\":[]}", "{\"format\":\"taktwerk\"}", "{\"format\":\"taktwerk\",\"channels\":[1]}",
             "{\"format\":\"taktwerk\",\"channels\":[],\"patterns\":{}}", "{\"format\":\"taktwerk\",\"channels\":[],\"patterns\":[{\"notes\":{\"c\":5}}]}",
             "{\"format\":\"taktwerk\",\"channels\":[],\"inserts\":[7]}" }) { CAPTURE(bad); CHECK_THROWS_AS(Project::load(bad), std::runtime_error); }
    CHECK_THROWS_AS(Project::loadFile("/no/such/file.json"), std::runtime_error);
    // truncated and bit-flipped demo files must load or throw, never crash
    std::ifstream f(demo("walzwerk"), std::ios::binary); const std::string text((std::istreambuf_iterator<char>(f)), {});
    std::mt19937 rng(7);
    for (int i = 0; i < 60; i++) {
        std::string t = i < 10 ? text.substr(0, rng() % text.size()) : text;
        if (i >= 10) for (int k = 0; k < 3; k++) t[rng() % t.size()] = "0123456789{}[]\",:-e"[rng() % 19];
        try { const auto p = Project::load(t); Sequencer s; s.prepare(kSr); s.setProject(p); s.setMode(Sequencer::Song, 0); s.play(0); std::vector<Event> out; s.advance(20000, out); }
        catch (const std::runtime_error&) {}
    }
}

TEST_CASE("sequencer: events do not depend on the block size") {
    std::vector<ProjectPtr> all { load(stress()), Project::loadFile(demo("nachtfahrt")), Project::loadFile(demo("walzwerk")) };
    std::mt19937 rng(3);
    for (const auto& P : all) for (const bool loop : { false, true }) {
        std::vector<std::vector<std::tuple<int64_t, int, int, int64_t, float, float>>> got;
        for (const int block : { 1, 64, 128, 0 }) {
            Sequencer s; s.prepare(kSr); s.setProject(P); s.setMode(Sequencer::Song, 0); s.setLoop(loop); s.setRange(0, loop ? 700 : 1600); s.play(0);
            Run r; std::vector<Event> out; out.reserve(65536);
            const int64_t total = (int64_t)(kSr * 14);
            while (r.frames < total) {
                const int n = (int)std::min<int64_t>(block ? block : 1 + rng() % 3000, total - r.frames);
                out.clear(); s.advance(n, out);
                for (const auto& e : out) r.ev.push_back({ e, r.frames + e.offset });
                r.frames += n;
            }
            got.emplace_back();
            for (const auto& x : r.ev) got.back().push_back({ x.frame, x.e.type, x.e.channel, x.e.note.id, x.e.note.key, x.e.value });
        }
        CHECK(got[0].size() > 20);
        for (size_t k = 1; k < got.size(); k++) CHECK(got[0] == got[k]);
    }
}

TEST_CASE("sequencer: order, ids, loop wrap, stop and seek") {
    json j = base(); notes(j) = json::array({ note(0, 96, 60), note(96, 96, 60), note(192, 1000, 40) });
    j["clips"] = json::array({ { { "type", "pattern" }, { "ref", "p" }, { "track", 0 }, { "t", 0 }, { "d", 2000 } }, { { "type", "audio" }, { "ref", "bi/loop-dnb" }, { "track", 1 }, { "t", 0 }, { "d", 2000 } } });
    j["loop"] = { { "on", true }, { "a", 0 }, { "b", 384 } };
    Sequencer s; s.prepare(kSr); s.setProject(load(j)); s.setMode(Sequencer::Song, 0); s.setLoop(true); s.play(0);
    std::vector<Event> out; out.reserve(1024);
    std::vector<Ev> ev; int64_t pos = 0;
    auto adv = [&](int n) { out.clear(); s.advance(n, out); for (const auto& e : out) ev.push_back({ e, pos + e.offset }); pos += n; };
    while (pos < (int64_t)(kSr * 4.5)) adv(100);   // one loop is 2 s
    int64_t lastId = 0; std::map<int64_t, int> open;
    for (size_t i = 0; i < ev.size(); i++) {
        const Event& e = ev[i].e;
        if (i) { CHECK(ev[i].frame >= ev[i - 1].frame); if (ev[i].frame == ev[i - 1].frame && ev[i - 1].e.type == Event::NoteOn) CHECK(e.type != Event::NoteOff); }
        if (e.type == Event::NoteOn) { CHECK(e.note.id > lastId); lastId = e.note.id; open[e.note.id] = 1; }
        if (e.type == Event::NoteOff) CHECK(open.erase(e.note.id) == 1);
        if (e.type == Event::Transport && e.tick == 0 && ev[i].frame > 0) CHECK(open.empty());   // wrap released everything
    }
    const Run r { ev, pos };
    CHECK(count(r, Event::Transport) == 3); CHECK(count(r, Event::ClipStart) == 3); CHECK(count(r, Event::ClipStop) == 2);
    CHECK(s.tick() == doctest::Approx(96).epsilon(.01));

    ev.clear(); s.stop(); CHECK_FALSE(s.playing()); adv(64);
    CHECK(count({ ev, 0 }, Event::NoteOff) == (int)open.size()); CHECK(count({ ev, 0 }, Event::ClipStop) == 1);
    REQUIRE(!ev.empty()); CHECK(ev.back().e.type == Event::Transport); CHECK_FALSE(ev.back().e.playing);
    ev.clear(); adv(5000); CHECK(ev.empty());

    s.play(200); adv(64);                          // inside the long note's clip: clips restart at the position
    REQUIRE(count({ ev, 0 }, Event::ClipStart) == 1);
    for (const auto& x : ev) if (x.e.type == Event::ClipStart) CHECK(x.e.clipTick == 200);
}

TEST_CASE("sequencer: chase applies automation at the start position") {
    json j = stress();
    Sequencer s; s.prepare(kSr); s.setProject(load(j)); s.setMode(Sequencer::Song, 0); s.play(1200);
    std::vector<Event> out; s.advance(64, out);
    int vol = 0, tempo = 0;
    for (const auto& e : out) { vol += e.type == Event::Param; tempo += e.type == Event::Tempo && e.autoIndex == 0; }
    CHECK(vol >= 1); CHECK(tempo == 1); CHECK(s.tempo() == doctest::Approx(160));
}

TEST_CASE("sequencer: same events as the web version") {
    for (const char* d : kDemos) { CAPTURE(std::string(d)); compare(demo(d)); }
    const auto file = (std::filesystem::temp_directory_path() / "tk_b1_stress.json").string();
    std::ofstream(file) << stress().dump();
    CAPTURE("stress"); compare(file);
}

TEST_CASE("sequencer: the project can be swapped while playing") {
    json j = base(); notes(j) = json::array({ note(0, 200, 60), note(200, 100, 62) });
    Sequencer s; s.prepare(kSr); s.setProject(load(j)); s.setMode(Sequencer::Pattern, 0); s.play(0);
    std::vector<Event> out; out.reserve(64); s.advance(4410, out);
    REQUIRE(out.size() == 3);                                   // transport, tempo, note
    const int64_t id = out[2].note.id;
    j["channels"].insert(j["channels"].begin(), json { { "id", "new" }, { "type", "sampler" } });
    j["tempo"] = 60; s.setProject(load(j));
    out.clear(); s.advance((int)(kSr * 3), out);
    bool off = false, tempo = false;
    for (const auto& e : out) { off |= e.type == Event::NoteOff && e.note.id == id && e.channel == 1; tempo |= e.type == Event::Tempo && e.value == 60; }
    CHECK(off); CHECK(tempo);
}

TEST_CASE("sequencer: degenerate loops, ranges and patterns stay cheap") {
    json j = base(); notes(j) = json::array({ note(0, 24, 60) });
    j["clips"] = json::array({ { { "type", "pattern" }, { "ref", "p" }, { "track", 0 }, { "t", 0 }, { "d", 384 } } });
    j["loop"] = { { "on", true }, { "a", 0 }, { "b", 2e-7 } };
    j["patterns"][0]["len"] = 1;
    const auto P = load(j);
    for (const auto mode : { Sequencer::Song, Sequencer::Pattern }) for (const bool range : { false, true }) {
        Sequencer s; s.prepare(kSr); s.setProject(P); s.setMode(mode, 0); s.setLoop(true); if (range) s.setRange(10, 10 + 1e-6); s.play(0);
        std::vector<Event> out; out.reserve(1024); const Event* data = out.data(); size_t most = 0;
        for (int b = 0; b < 1000; b++) { out.clear(); s.advance(128, out); most = std::max(most, out.size()); }
        CHECK(out.data() == data); CHECK(most < 64);
    }
}

TEST_CASE("model: oversized projects are rejected") {
    const auto many = [](size_t n, json item) { json a = json::array(); for (size_t i = 0; i < n; i++) a.push_back(item); return a; };
    const auto bad = [&](const char* key, json value) { json j = base(); j[key] = std::move(value); CAPTURE(std::string(key)); CHECK_THROWS_AS(load(j), std::runtime_error); };
    bad("channels", many(2001, json::object()));
    bad("patterns", many(10001, json::object()));
    bad("clips", many(100001, json::object()));
    bad("autos", many(10001, json::object()));
    bad("tracks", many(10001, json::object()));
    json j = base(); j["channels"] = many(2000, json::object()); j["patterns"] = many(1001, json::object()); CHECK_THROWS_AS(load(j), std::runtime_error);
    j = base(); j["channels"] = many(200, json::object()); j["clips"] = many(5000, { { "type", "pattern" }, { "ref", "p" } });
    const auto P = load(j); CHECK(P->clips.size() == 5000); CHECK(P->clips[0].ref == 0);
}

namespace {
/** one pattern of 1536 ticks in a song, plus one automation of `target` with points (tick, value in the target's own range) */
json knob(const json& notesList, const std::string& target, std::vector<std::pair<double, double>> pts) {
    json j = base(); notes(j) = notesList; j["patterns"][0]["len"] = 1536;
    j["clips"] = json::array({ { { "type", "pattern" }, { "ref", "p" }, { "track", 0 }, { "t", 0 }, { "d", 1536 } }, { { "type", "auto" }, { "ref", "a" }, { "track", 1 }, { "t", 0 }, { "d", 1536 } } });
    const ParamDef d = load(j)->resolve(target).def;
    json points = json::array(); for (const auto& [t, v] : pts) points.push_back({ { "t", t }, { "v", d.norm((float)v) }, { "hold", true } });
    j["autos"] = json::array({ { { "id", "a" }, { "target", target }, { "points", points } } });
    return j;
}
constexpr double kTick = 60.0 / (120 * 96);
std::vector<std::pair<int, int>> tickKeys(const ProjectPtr& p) {
    std::vector<std::pair<int, int>> o; for (const auto& n : ons(play(p))) o.push_back({ (int)std::lround(n.time / kTick), (int)std::lround(n.key) }); return o;
}
using TK = std::vector<std::pair<int, int>>;
} // namespace

TEST_CASE("sequencer: swing automation") {
    json n = json::array(); for (int i = 0; i < 16; i++) n.push_back(note(i * 24, 6, 60 + i));
    const auto got = tickKeys(load(knob(n, "swing", { { 0, 0 }, { 96, 1 }, { 288, .5 } })));
    REQUIRE(got.size() == 16);
    for (int i = 0; i < 16; i++) { const int sw = i % 2 == 0 || i < 4 ? 0 : i < 12 ? 12 : 6; CHECK(got[(size_t)i] == std::make_pair(i * 24 + sw, 60 + i)); }
}

TEST_CASE("sequencer: arpeggio automation reaches a running arpeggio") {
    const json chord = json::array({ note(0, 192, 60), note(0, 192, 64) });
    auto run1 = [&](const std::string& what, double first, double then, int mode = 1) {
        json j = knob(chord, "ch/c/" + what, { { 0, first }, { 72, then } });
        if (what != "arpMode") j["channels"][0]["arpMode"] = mode;
        j["channels"][0]["arpRate"] = 3; return tickKeys(load(j)); };
    CHECK(run1("arpRate", 3, 1) == TK { { 0, 60 }, { 24, 64 }, { 48, 60 }, { 72, 64 }, { 120, 60 }, { 168, 64 } });
    CHECK(run1("arpMode", 1, 2) == TK { { 0, 60 }, { 24, 64 }, { 48, 60 }, { 72, 60 }, { 96, 64 }, { 120, 60 }, { 144, 64 }, { 168, 60 } });
    CHECK(run1("arpMode", 1, 0) == TK { { 0, 60 }, { 24, 64 }, { 48, 60 }, { 72, 60 }, { 72, 64 } });   // off: the chord holds
    CHECK(run1("arpOct", 1, 2).at(3) == std::make_pair(72, 76));
    json g = knob(chord, "ch/c/arpGate", { { 0, .5 }, { 72, 1 } }); g["channels"][0]["arpMode"] = 1;
    const auto o = ons(play(load(g)));
    CHECK(o.at(2).dur == doctest::Approx(12 * kTick).epsilon(.001)); CHECK(o.at(3).dur == doctest::Approx(24 * kTick).epsilon(.001));
    // a later start picks the value up
    Sequencer s; s.prepare(kSr); s.setProject(load(knob(chord, "ch/c/arpMode", { { 0, 2 } }))); s.setMode(Sequencer::Song, 0); s.play(0);
    std::vector<Event> out; s.advance(64, out);
    CHECK(std::any_of(out.begin(), out.end(), [](const Event& e) { return e.type == Event::NoteOn && e.note.key == 64; }));
    CHECK(std::none_of(out.begin(), out.end(), [](const Event& e) { return e.type == Event::NoteOn && e.note.key == 60; }));
}

TEST_CASE("sequencer: echo automation") {
    const json two = json::array({ note(0, 12, 60), note(384, 12, 60) });
    auto with = [&](const std::string& what, double first, double then) {
        json j = knob(two, "ch/c/" + what, { { 0, first }, { 192, then } });
        if (what != "echoN") j["channels"][0]["echoN"] = 1;
        return load(j); };
    CHECK(tickKeys(with("echoN", 0, 2)) == TK { { 0, 60 }, { 384, 60 }, { 420, 60 }, { 456, 60 } });
    CHECK(tickKeys(with("echoTime", 24, 96)) == TK { { 0, 60 }, { 24, 60 }, { 384, 60 }, { 480, 60 } });
    CHECK(tickKeys(with("echoPitch", 0, 7)) == TK { { 0, 60 }, { 36, 60 }, { 384, 60 }, { 420, 67 } });
    const auto o = ons(play(with("echoFb", .5, .9)));
    CHECK(o.at(1).vel == doctest::Approx(.4)); CHECK(o.at(3).vel == doctest::Approx(.72));
}
