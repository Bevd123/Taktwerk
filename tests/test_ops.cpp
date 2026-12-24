#include "doctest.h"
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
