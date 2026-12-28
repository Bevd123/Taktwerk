#include "doctest.h"
#include "json.hpp"
#include "tk/engine.h"
#include "tk/ops.h"
#include <cmath>
using namespace tk;
static void consistent(const Project& p) { for (auto& q : p.patterns) CHECK(q.notes.size() == p.channels.size()); for (auto& c : p.clips) { if (c.type == PClip::Pattern) CHECK((c.ref >= 0 && c.ref < (int)p.patterns.size())); if (c.type == PClip::Auto) CHECK((c.ref >= 0 && c.ref < (int)p.autos.size())); CHECK(c.uid != 0); } for (auto& a : p.autos) { CHECK(a.addr.kind != ParamAddr::None); CHECK(ops::path(p, a.addr) == a.target); } for (auto& c : p.channels) CHECK(c.insert < (int)p.inserts.size()); }
TEST_CASE("save and load round trip: identical file, identical sound") {
    for (const char* d : { "nachtfahrt", "hinterhof", "betonhimmel", "walzwerk", "morgenroete" }) { INFO(d); const auto a = Project::loadFile(assetsDir() + "/demos/" + d + ".json"); const auto s = a->save(); const auto b = Project::load(s); consistent(*b); CHECK(b->clips.size() == a->clips.size()); CHECK(b->markers.size() == a->markers.size()); CHECK(b->tracks[0].name == a->tracks[0].name); CHECK(b->channels[0].color == a->channels[0].color);
        if (std::string(d) == "betonhimmel") { RenderOptions o; o.workers = 0; o.tail = 0; o.from = 8 * 384; o.to = 12 * 384; const auto x = renderOffline(a, o), y = renderOffline(b, o); CHECK(x.l == y.l); CHECK(x.r == y.r); } }
}
TEST_CASE("structural edits keep every reference intact") {
    Project p = *Project::loadFile(assetsDir() + "/demos/nachtfahrt.json"); const auto name = p.channels[6].name; const int a = ops::addAuto(p, "ch/" + p.channels[6].id + "/vol", 384); REQUIRE(a >= 0); ops::moveChannel(p, 6, 0); consistent(p); CHECK(p.channels[0].name == name); CHECK(p.autos[(size_t)a].addr.a == 0); ops::removeChannel(p, 3); consistent(p); ops::cloneChannel(p, 1); consistent(p); ops::addChannel(p, "fm", 2); consistent(p); const auto pat = p.patterns[2].id; ops::removePattern(p, 0); consistent(p); CHECK(p.patterns[1].id == pat); ops::clonePattern(p, 1); consistent(p);
    p = *Project::loadFile(assetsDir() + "/demos/nachtfahrt.json"); int sc = 0, scTo = 0; for (size_t i = 0; i < p.inserts.size(); i++) for (auto& f : p.inserts[i].fx) if (f.type == "sidechain") { sc = (int)i; scTo = (int)f.params[(size_t)Defs::get().effects.at("sidechain").index("sc")]; } REQUIRE(sc > 3); REQUIRE(scTo == 1); const auto n = p.inserts[(size_t)sc].name; ops::removeInsert(p, 3); consistent(p); CHECK(p.inserts[(size_t)sc - 1].name == n); ops::removeInsert(p, 1); consistent(p); for (auto& f : p.inserts[(size_t)sc - 2].fx) if (f.type == "sidechain") CHECK(f.params[(size_t)Defs::get().effects.at("sidechain").index("sc")] == 0);
    CHECK_FALSE(ops::canRoute(p, 1, 1)); p.inserts[2].sends[1] = .5f; CHECK_FALSE(ops::canRoute(p, 1, 2)); CHECK(ops::canRoute(p, 1, 4)); while (!p.channels.empty()) ops::removeChannel(p, 0); consistent(p); CHECK(Project::load(p.save()));
}
TEST_CASE("values and formats") { Project p = *Project::empty(); ops::addChannel(p, "supersaw"); const auto a = p.resolve("ch/" + p.channels[0].id + "/p/fCut"); ops::setValue(p, a, 440); CHECK(ops::value(p, a) == doctest::Approx(440)); CHECK(ops::format(a.def, 440) == "440 Hz"); CHECK(ops::format(p.resolve("mx/0/vol").def, .8f) == "+0,0 dB"); ops::setValue(p, p.resolve("tempo"), 1000); CHECK(p.tempo == 300); }

TEST_CASE("ops: moveInsert keeps every reference and renumbers default names") {
    Project p = *Project::empty(); ops::addChannel(p, "supersaw"); p.channels[0].insert = 2; p.inserts[5].sends = { { 2, .5f }, { 0, .8f } };
    p.inserts[4].fx[0] = ops::newFx("sidechain"); const int sc = Defs::get().effects.at("sidechain").index("sc"); p.inserts[4].fx[0].params[(size_t)sc] = 2;
    p.inserts[3].name = "Drums"; ops::addAuto(p, "mx/2/vol", 384); ops::addAuto(p, "mx/5/send/2", 384); ops::addAuto(p, "mx/2/on", 384);
    ops::moveInsert(p, 2, 6);
    CHECK(p.channels[0].insert == 6); CHECK(p.inserts[4].sends.count(6) == 1); CHECK(p.inserts[3].fx[0].params[(size_t)sc] == 6); CHECK(p.inserts[2].name == "Drums"); CHECK(p.inserts[6].name == "Insert 6"); CHECK(p.inserts[4].name == "Insert 4");
    CHECK(p.autos[0].target == "mx/6/vol"); CHECK(p.autos[1].target == "mx/4/send/6"); CHECK(p.autos[2].target == "mx/6/on");
    for (auto& a : p.autos) CHECK(a.addr.kind != ParamAddr::None);
    ops::moveInsert(p, 6, 2); CHECK(p.channels[0].insert == 2); CHECK(p.autos[1].target == "mx/5/send/2"); CHECK(p.inserts[3].name == "Drums");
    ops::moveInsert(p, 0, 2); ops::moveInsert(p, 2, 99); CHECK(p.inserts[0].name == "Master");
}

TEST_CASE("ops: removeInsert gives orphaned inserts their Master send back") {
    Project p = *Project::empty(); p.inserts[1].sends = { { 2, .5f } }; p.inserts[3].sends.clear(); p.inserts[4].sends = { { 2, .3f }, { 5, .4f } };
    ops::removeInsert(p, 2);
    CHECK(p.inserts[1].sends == std::map<int, float> { { 0, .8f } }); CHECK(p.inserts[2].sends.empty()); CHECK(p.inserts[3].sends == std::map<int, float> { { 4, .4f } }); CHECK(p.inserts[2].name == "Insert 2");
}

TEST_CASE("ops: fadeable switches and crossfader") {
    Project p = *Project::empty(); ops::addChannel(p, "supersaw"); p.inserts[1].fx[0] = ops::newFx("gain");
    for (const std::string path : { "ch/" + p.channels[0].id + "/on", std::string("mx/1/on"), "mx/1/fx/" + p.inserts[1].fx[0].id + "/~on" }) {
        const ParamAddr a = p.resolve(path); REQUIRE(a.kind != ParamAddr::None); CHECK(ops::path(p, a) == path); CHECK(ops::value(p, a) == 1); CHECK(!ops::displayName(p, a).empty());
        ops::setValue(p, a, .4f); CHECK(ops::value(p, a) == 0); ops::setValue(p, a, .6f); CHECK(ops::value(p, a) == 1); ops::setValue(p, a, 0);
    }
    CHECK(p.channels[0].mute); CHECK(p.inserts[1].mute); CHECK(!p.inserts[1].fx[0].on);
    const ParamAddr x = p.resolve("xfade"); CHECK(ops::displayName(p, x) == "Crossfader"); CHECK(ops::path(p, x) == "xfade"); ops::setValue(p, x, 2); CHECK(p.xfade == 1);
    CHECK(ops::format(x.def, 0) == "A"); CHECK(ops::format(x.def, 1) == "B");
}

namespace {
PClip audioClip(const char* sample, double t, const char* group = "") { PClip c {}; c.type = PClip::Audio; c.ref = -1; c.sample = sample; c.t = t; c.d = 384; c.gain = c.rate = 1; c.uid = newUid(); c.group = group; return c; }
}

TEST_CASE("model: new clip and song fields are optional and round trip") {
    const auto old = Project::loadFile(assetsDir() + "/demos/nachtfahrt.json");
    const auto text = old->save();
    const auto j = nlohmann::json::parse(text);
    CHECK_FALSE(j.contains("songs"));
    for (const auto& c : j.at("clips")) for (const char* key : { "env", "warp", "keepPitch", "group" }) CHECK_FALSE(c.contains(key));
    for (const auto& c : old->clips) { CHECK(c.env.empty()); CHECK_FALSE(c.warp); CHECK(c.keepPitch); CHECK(c.group.empty()); }
    Project p = *Project::empty();
    p.clips.push_back(audioClip("bi/kick-house", 0, "g")); p.clips.push_back(audioClip("bi/kick-house", 384, "g"));
    p.clips[0].warp = true; p.clips[1].keepPitch = false; ops::setEnv(p.clips[0], "speed", { { 100, .25f, 0, false, false }, { 0, .5f, -.5f, true, true } });
    PSong s; s.bpm = 174; s.first = 1.5; s.beatsPerBar = 3; s.root = 0; s.minor = true; s.marks = { { 1, 0 }, { 2, 3 }, { 3.5, 7 } }; s.sections = { { 16, "Drop" } }; ops::setSong(p, "bi/kick-house", s);
    const auto q = Project::load(p.save());
    CHECK(q->songs == p.songs); REQUIRE(q->clips.size() == 2);
    for (size_t i = 0; i < 2; i++) { CHECK(q->clips[i].env == p.clips[i].env); CHECK(q->clips[i].warp == p.clips[i].warp); CHECK(q->clips[i].keepPitch == p.clips[i].keepPitch); CHECK(q->clips[i].group == "g"); }
    CHECK(Project::load(q->save())->songs == p.songs);
}

TEST_CASE("model: nonsense in songs and curves is cleaned or refused") {
    const auto p = Project::load(R"({"format":"taktwerk","channels":[],"clips":[{"type":"audio","ref":"x","env":[
        {"p":"gain","points":[{"t":50,"v":7,"c":-9},{"t":10,"v":-3}]},{"p":"gain","points":[{"t":0,"v":1}]},{"p":"","points":[{"t":0,"v":1}]},{"p":"pan","points":[]}]}],
        "songs":{"x":{"bpm":-5,"first":"no","beatsPerBar":99,"root":40,"marks":[[2,4],[1,0],[2,9],[3,2],["a",1],[5],[4,8]],"sections":[{"beat":8,"name":"b"},{"beat":0,"name":"a"}]},"y":{}}})");
    const auto& e = p->clips.at(0).env; REQUIRE(e.size() == 1); CHECK(e[0].pts.size() == 1);   // the later "gain" replaces the earlier one
    const PSong& s = p->songs.at("x"); CHECK(s.bpm == 0); CHECK(s.first == 0); CHECK(s.beatsPerBar == 32); CHECK(s.root == 11);
    CHECK(s.marks == std::vector<PWarp> { { 1, 0 }, { 2, 4 }, { 4, 8 } }); REQUIRE(s.sections.size() == 2); CHECK(s.sections[0].name == "a");
    CHECK(p->songs.count("y") == 0);
    PClip c {}; ops::setEnv(c, "gain", { { 50, 7, -9, false, false }, { NAN, .5f, 0, false, false }, { 10, -3, 0, false, false }, { 20, NAN, 0, false, false } });
    REQUIRE(c.env.at(0).pts.size() == 2); CHECK(c.env[0].pts[0] == PAutoPoint { 10, 0, 0, false, false }); CHECK(c.env[0].pts[1] == PAutoPoint { 50, 1, -1, false, false });
    Project q = *Project::empty(); PSong bad; bad.bpm = NAN; bad.first = INFINITY; bad.marks = { { NAN, 0 }, { 1, 0 } }; ops::setSong(q, "z", bad); CHECK(q.songs.empty());
    for (const char* t : { R"({"format":"taktwerk","channels":[],"songs":[1]})", R"({"format":"taktwerk","channels":[],"songs":{"a":3}})",
             R"({"format":"taktwerk","channels":[],"clips":[{"type":"audio","ref":"x","env":{}}]})", R"({"format":"taktwerk","channels":[],"songs":{"a":{"first":NaN}}})" }) { INFO(t); CHECK_THROWS_AS(Project::load(t), std::runtime_error); }
}

TEST_CASE("ops: curves, groups and song entries stay consistent") {
    Project p = *Project::empty();
    auto s = std::make_shared<Sample>(); s->id = "a"; s->ch[0].assign(10, 0); ops::addSample(p, s);
    auto u = std::make_shared<Sample>(*s); u->id = "u"; ops::addSample(p, u);
    auto d = std::make_shared<Sample>(*s); d->id = "d"; ops::addSample(p, d);
    for (const char* id : { "a", "u", "bi/kick-house", "gone" }) { PSong song; song.bpm = 120; ops::setSong(p, id, song); }
    ops::addChannel(p, "sampler"); p.channels[0].data = R"({"sample":"d"})";
    p.clips = { audioClip("a", 0, "g"), audioClip("a", 384, "g"), audioClip("bi/kick-house", 0, "h"), audioClip("bi/kick-house", 384, "h"), audioClip("bi/kick-house", 768, "h"), audioClip("a", 768) };

    std::vector<PClip> copies(p.clips.begin(), p.clips.end()); ops::regroup(copies);
    CHECK(copies[0].group == copies[1].group); CHECK(copies[2].group == copies[4].group); CHECK(copies[0].group != "g"); CHECK(copies[0].group != copies[2].group); CHECK(copies[5].group.empty());

    const int64_t two[] = { p.clips[2].uid, p.clips[0].uid }; ops::removeClips(p, two);
    REQUIRE(p.clips.size() == 4); CHECK(p.clips[0].group.empty()); CHECK(p.clips[1].group == "h"); CHECK(p.clips[2].group == "h");

    ops::setEnv(p.clips[0], "gain", { { 0, 1, 0, false, false } }); ops::setEnv(p.clips[0], "pan", { { 0, 1, 0, false, false } }); ops::setEnv(p.clips[0], "gain", { { 0, 0, 0, false, false } });
    CHECK(p.clips[0].env.size() == 2); ops::clearEnv(p.clips[0], "gain"); CHECK(p.clips[0].env.size() == 1); ops::setEnv(p.clips[0], "pan", {}); CHECK(p.clips[0].env.empty());

    ops::cleanSamples(p);
    CHECK(p.samples.count("a") == 1); CHECK(p.samples.count("d") == 1); CHECK(p.samples.count("u") == 0); CHECK(p.songs.count("u") == 0); CHECK(p.songs.count("gone") == 0); CHECK(p.songs.count("bi/kick-house") == 1);
    ops::removeSample(p, "a"); CHECK(p.samples.count("a") == 0); CHECK(p.songs.count("a") == 0); CHECK(p.clips.size() == 2);
    ops::setSong(p, "bi/kick-house", PSong {}); CHECK(p.songs.empty());
}

TEST_CASE("ops: transition records survive saving and editing, copies lose them") {
    Project p = *Project::empty(); p.clips = { audioClip("bi/kick-house", 0, "g"), audioClip("bi/kick-house", 384, "g") };
    PEnv rec { "tx:k1:a", {} };
    for (int i = 0; i < 3000; i++) rec.pts.push_back({ (double)i, (float)((i * 37) % 256) / 255.f, 0, true, false });
    PEnv odd { "tx:k2:b", { { 5, 3.5f, 0, false, false }, { -20, -1, 0, true, true } } };   // order and range are the owner's business
    CHECK(isRecord(rec)); CHECK_FALSE(isRecord(PEnv { "gain", {} }));
    ops::setEnv(p.clips[0], rec.param, rec.pts); ops::setEnv(p.clips[0], odd.param, odd.pts);
    for (int i = 0; i < 40; i++) ops::setEnv(p.clips[0], "x" + std::to_string(i), { { 0, 0, 0, false, false } });
    CHECK(p.clips[0].env.size() == 34);                       // 32 curves, records not counted
    p.clips[0].env.erase(p.clips[0].env.begin() + 2, p.clips[0].env.end()); ops::setEnv(p.clips[0], "gain", { { 0, 1, 0, false, false } });
    const auto q = Project::load(p.save());
    REQUIRE(q->clips[0].env.size() == 3); CHECK(q->clips[0].env[0] == rec); CHECK(q->clips[0].env[1] == odd);
    PClip c = q->clips[0]; ops::clearEnv(c); REQUIRE(c.env.size() == 2); CHECK(c.env[0] == rec);
    std::vector<PClip> copies { q->clips[0] }; ops::regroup(copies); REQUIRE(copies[0].env.size() == 1); CHECK(copies[0].env[0].param == "gain");
}
