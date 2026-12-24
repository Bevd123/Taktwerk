#include <filesystem>
// Browser dock: tree, actions, drag payloads, own samples, music folders, preview and analysis.
#include "Driver.h"
#include "views/Browser.h"
#include <chrono>
using namespace ui;
namespace {
juce::File tmp(const char* n) { auto d = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("tk-browser-test"); d.createDirectory(); return d.getChildFile(n); }
juce::File fresh(const char* n) { auto f = tmp(n); f.deleteRecursively(); return f; }
template <class F> bool waitFor(F f, int ms = 30000) { const auto end = juce::Time::getMillisecondCounter() + (juce::uint32)ms; while (!f()) { if (juce::Time::getMillisecondCounter() > end) return false; Driver::pump(10); } return true; }
void wav(const juce::File& f, double hz, double sec) { tk::Audio a; for (int i = 0; i < (int)(sec * 44100); i++) { a.l.push_back(.3f * (float)std::sin(6.283185 * hz * i / 44100)); a.r.push_back(a.l.back()); } f.getParentDirectory().createDirectory(); tk::writeWav(f.getFullPathName().toStdString(), a, 16); }
juce::Point<float> at(Browser& b, const juce::String& id, int x = 90) { REQUIRE(b.rowY(id) >= 0); return b.getLocalPoint(&b.treeArea(), juce::Point<int>(x, b.rowY(id))).toFloat(); }
void open(Browser& b, std::initializer_list<const char*> ids) { for (auto* id : ids) { const auto* r = b.find(id); REQUIRE(r != nullptr); if (!r->open) b.toggle(id); } }
}
TEST_CASE("browser: tree, search, favourites, screenshots") {
    Rig r; auto& s = r.s; const auto set = fresh("a.xml"); std::unique_ptr<Browser> b = std::make_unique<Browser>(s, set); b->setSize(236, 760); Driver d(*b);
    CHECK(b->find("project/channels")->open); CHECK(b->find("pc:" + str(s.p().channels[0].id)) != nullptr); d.shot("browser-start");
    open(*b, { "inst", "inst/Synth", "fx", "fx/Raum", "e:reverb", "samples" }); CHECK(b->find("i:supersaw")); CHECK(b->find("e:reverb")->kids); CHECK(b->find("samples/Loops")); d.shot("browser-open");
    d.click(at(*b, "project")); CHECK(b->find("project/channels") == nullptr); d.click(at(*b, "project")); CHECK(b->find("project/channels"));
    b->setQuery("loop house"); REQUIRE(!b->rows().empty()); CHECK(b->rows()[0].label.contains("House")); b->setQuery("supersaw"); CHECK(b->rows().size() > 5); d.shot("browser-search"); b->setQuery("gibtesnicht"); CHECK(b->rows().empty()); d.shot("browser-none"); b->setQuery({});
    b->toggleFavourite("i:supersaw"); b->toggleFavourite("s:bi/loop-house"); CHECK(b->find("fav")); b->setOnlyFavourites(true); CHECK(b->rows().size() == 2); b->setOnlyFavourites(false);
    b.reset(); Browser again(s, set); again.setSize(236, 600); CHECK(again.find("fav")); CHECK(again.find("e:reverb") != nullptr);
    for (auto [w, h] : { std::pair { 170, 600 }, { 360, 640 } }) { again.setSize(w, h); Driver q(again); q.shot("browser-" + juce::String(w), 2); }
}
TEST_CASE("browser: instruments, effects, samples; one undo step each") {
    Rig r; auto& s = r.s; Browser b(s, fresh("b.xml")); b.setSize(236, 900); Driver d(b); open(b, { "inst", "inst/Synth", "fx", "fx/Raum", "e:reverb" });
    auto n = s.p().channels.size(); d.doubleClick(at(b, "i:supersaw")); REQUIRE(s.p().channels.size() == n + 1); CHECK(s.p().channels.back().type == "supersaw"); CHECK(s.ui.channel == s.p().channels.back().id); CHECK(s.undoLabel() == "Channel hinzufügen"_u); s.undo(); CHECK(s.p().channels.size() == n);
    s.ui.channel = s.p().channels[0].id; const auto keep = s.p().channels[0].insert; addInstrument(s, "fm", 0, true); CHECK(s.p().channels.size() == n); CHECK(s.p().channels[0].type == "fm"); CHECK(s.p().channels[0].insert == keep); CHECK(s.p().channels[0].name == s.instrument("fm")->presets[0].name); s.undo();
    s.ui.insert = 7; const auto free = [&] { int c = 0; for (auto& f : s.p().inserts[7].fx) c += f.type.empty(); return c; }; const int before = free(); b.activate("e:reverb"); CHECK(free() == before - 1);
    const juce::String preset = "ep:reverb:" + str(s.effect("reverb")->presets[1].name); b.activate(preset); CHECK(free() == before - 2); for (int i = 0; i < 10; i++) b.activate("e:reverb"); CHECK(free() == 0);
    b.setQuery("loop house"); int played = 0; s.previewSample = [&](tk::SamplePtr x) { played += x != nullptr; }; s.stopPreview = [] {};
    b.select("s:bi/loop-house", true); CHECK(played == 1); CHECK(b.previewing() == "s:bi/loop-house"); b.frame(0, false); d.shot("browser-preview"); b.resized();
    n = s.p().channels.size(); CHECK(b.key(juce::KeyPress(juce::KeyPress::returnKey))); REQUIRE(s.p().channels.size() == n + 1); CHECK(juce::String(s.p().channels.back().data).contains("bi/loop-house"));
    const auto clips = s.p().clips.size(); addToPlaylist(s, "bi/loop-house"); REQUIRE(s.p().clips.size() == clips + 1); const auto& c = s.p().clips.back(); CHECK(c.type == tk::PClip::Audio); CHECK(c.uid != 0); CHECK(c.d == doctest::Approx(s.p().sample(c.sample)->seconds() * s.p().tempo / 60 * 96).epsilon(.01));
    for (auto& o : s.p().clips) if (&o != &c && o.track == c.track) CHECK((o.t >= c.t + c.d || o.t + o.d <= c.t));
    b.setQuery({}); CHECK(dnd::is(b.dragPayload("i:supersaw"), "instrument")); b.setQuery("supersaw"); const auto v = b.dragPayload(b.rows()[2].id); CHECK(dnd::id(v) == "supersaw"); CHECK(dnd::preset(v) >= 0); b.setQuery({});
    CHECK(dnd::id(b.dragPayload("pc:" + str(s.p().channels[0].id))) == str(s.p().channels[0].id));
    CHECK(b.menuFor("i:supersaw").getNumItems() >= 3); CHECK(b.menuFor("e:reverb").getNumItems() >= 2); CHECK(b.menuFor("project/channels").getNumItems() <= 1);
}
TEST_CASE("browser: own samples: import, rename, delete with usage check") {
    Rig r; auto& s = r.s; Browser b(s, fresh("c.xml")); b.setSize(236, 700); const auto f = tmp("Lauf.wav"); wav(f, 220, 2);
    const auto ids = b.importFiles({ f }); REQUIRE(ids.size() == 1); const juce::String row = "s:" + str(ids[0]); REQUIRE(b.find(row)); CHECK(b.find(row)->note.contains("2,00 s"));
    b.renameSample(ids[0], "Neuer Name"); CHECK(b.find(row)->label == "Neuer Name"); s.undo(); CHECK(b.find(row)->label == "Lauf"); s.redo();
    addSampler(s, ids[0]); addToPlaylist(s, ids[0]); CHECK(sampleUses(s.p(), ids[0]).size() == 2); const auto clips = s.p().clips.size();
    b.removeSample(ids[0]); CHECK(s.p().samples.count(ids[0]) == 0); CHECK(s.p().clips.size() == clips - 1); CHECK(b.find(row) == nullptr); s.undo(); CHECK(s.p().clips.size() == clips); CHECK(b.find(row));
    const auto bad = tmp("kaputt.wav"); bad.replaceWithText("kein audio"); juce::String said; s.toast = [&](const juce::String& t) { said = t; }; CHECK(b.importFiles({ bad }).empty()); CHECK(said.contains("keine lesbare"));
    Driver d(b); b.select(row, false); b.resized(); d.shot("browser-user");
}
TEST_CASE("browser: music folders, preview without import, analysis in the background" * doctest::skip(!std::filesystem::exists(tk::assetsDir() + "/../reference/demos/walzwerk.wav"))) {
    Rig r; auto& s = r.s; const auto music = fresh("Musik"); wav(music.getChildFile("ton.wav"), 330, 1); wav(music.getChildFile("Unter/tief.wav"), 80, 1);
    const auto song = music.getChildFile("Nachtfahrt Kopie.wav"); REQUIRE(juce::File(str(tk::assetsDir())).getSiblingFile("reference/demos/nachtfahrt.wav").copyFileTo(song));
    const auto set = fresh("d.xml"); Browser b(s, set); b.setSize(236, 700); Driver d(b); int played = 0; s.previewSample = [&](tk::SamplePtr x) { played += x != nullptr; }; s.stopPreview = [] {};
    b.addFolder(music); CHECK(b.folders().size() == 1); const auto id = "f:" + song.getFullPathName(); REQUIRE(b.find(id)); CHECK(b.find("dir:" + music.getChildFile("Unter").getFullPathName()));
    const auto n = s.p().samples.size(); const auto undoBefore = s.undoLabel();
    const auto t0 = std::chrono::steady_clock::now(); b.select(id, true); const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); CHECK_MESSAGE(ms < 100, "selecting a long song must not block: " << ms);
    REQUIRE(waitFor([&] { return b.info(id) && b.info(id)->done && played == 1; })); CHECK(b.info(id)->bpm == doctest::Approx(118)); CHECK(b.info(id)->key.root == 9); CHECK(b.info(id)->key.minor); CHECK(s.p().samples.size() == n); CHECK(s.undoLabel() == undoBefore);
    CHECK(b.find(id)->sub.contains("118 BPM")); CHECK(b.find(id)->sub.contains("A-Moll")); b.frame(0, false); d.shot("browser-folder", 2);
    b.setQuery("tief"); REQUIRE(waitFor([&] { return !b.rows().empty(); })); b.setQuery({});
    const auto tone = "f:" + music.getChildFile("ton.wav").getFullPathName();
    b.activate(tone); CHECK(s.p().samples.size() == n + 1); s.undo(); CHECK(s.p().samples.size() == n); CHECK(s.p().channels.size() == s.project()->channels.size());
    { Browser again(s, set); again.setSize(236, 700); CHECK(again.folders().size() == 1); REQUIRE(again.find(id)); CHECK(again.find(id)->sub.contains("118 BPM")); }   // remembered
    b.removeFolder(music); CHECK(b.folders().isEmpty()); CHECK(b.find(id) == nullptr);
}
TEST_CASE("browser: imported songs show tempo, key and length; keyboard; demos; paint time" * doctest::skip(!std::filesystem::exists(tk::assetsDir() + "/../reference/demos/walzwerk.wav"))) {
    Rig r; auto& s = r.s; Browser b(s, fresh("e.xml")); b.setSize(236, 700); Driver d(b);
    const auto ids = b.importFiles({ juce::File(str(tk::assetsDir())).getSiblingFile("reference/demos/walzwerk.wav") }); REQUIRE(ids.size() == 1); const juce::String row = "s:" + str(ids[0]);
    REQUIRE(waitFor([&] { const auto* i = b.info(row); return i && i->done; })); CHECK(b.find(row)->sub.contains("134 BPM")); CHECK(b.find(row)->sub.contains("2:11")); b.select(row, false); d.shot("browser-song", 2);
    CHECK(b.key(juce::KeyPress(juce::KeyPress::upKey))); CHECK(b.selected() != row); CHECK(b.key(juce::KeyPress(juce::KeyPress::downKey))); CHECK(b.selected() == row);
    open(b, { "inst", "fx", "samples", "samples/Loops", "samples/Kicks", "presets" }); for (auto& x : std::vector<Browser::Row>(b.rows())) if (x.kids && !x.open) b.toggle(x.id); CHECK(b.rows().size() > 350);
    b.setSize(360, 900); juce::Image img(juce::Image::ARGB, 360, 900, true); const auto t0 = std::chrono::steady_clock::now(); for (int i = 0; i < 20; i++) { juce::Graphics g(img); b.paintEntireComponent(g, true); } const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 20;
    MESSAGE("browser full paint " << ms << " ms, " << b.rows().size() << " rows"); CHECK(ms < 8);
    b.activate("d:hinterhof.json"); Driver::pump(50); if (auto* w = juce::Component::getCurrentlyModalComponent()) w->exitModalState(1); REQUIRE(waitFor([&] { return s.p().title == "Hinterhof"; }, 3000)); CHECK(s.ui.song);
}
TEST_CASE("browser: a file drag touches the project only at the drop, and then in one step") {
    struct Target : juce::Component, juce::FileDragAndDropTarget { Session& s; int entered = 0, left = 0; explicit Target(Session& x) : s(x) {}
        bool isInterestedInFileDrag(const juce::StringArray&) override { return true; } void fileDragEnter(const juce::StringArray&, int, int) override { entered++; } void fileDragExit(const juce::StringArray&) override { left++; }
        void filesDropped(const juce::StringArray& f, int, int) override { auto x = std::make_shared<tk::Sample>(); x->id = tk::ops::freshId("s"); x->name = "t"; x->ch[0].assign(100, .1f); REQUIRE(f.size() == 1); s.edit("Audio", Samples | Playlist, [&](tk::Project& q) { addAudioClip(q, tk::ops::addSample(q, x), 0); }); } };
    Rig r; auto& s = r.s; const auto music = fresh("Zug"); wav(music.getChildFile("ton.wav"), 330, 1);
    juce::Component top; Browser b(s, fresh("f.xml")); Target target(s); top.setSize(600, 700); top.addAndMakeVisible(b); b.setBounds(0, 0, 236, 700); top.addAndMakeVisible(target); target.setBounds(240, 0, 360, 700); top.setVisible(true);
    b.addFolder(music); const auto path = music.getChildFile("ton.wav").getFullPathName();
    s.edit("Titel", Whole, [](tk::Project& p) { p.title = "X"; }); s.undo(); const auto before = s.project();
    const auto v = b.dragPayload("f:" + path); CHECK(dnd::is(v, "file")); CHECK(dnd::id(v) == path); CHECK(s.project() == before);
    b.fileDragAt(path, top, { 400, 100 }, false); b.fileDragAt(path, top, { 100, 100 }, false); CHECK(target.entered == 1); CHECK(target.left == 1);
    b.fileDragAt(path, top, { 100, 600 }, true); CHECK(s.project() == before); CHECK(s.redoLabel() == "Titel");                // dropped nowhere
    b.fileDragAt(path, top, { 400, 100 }, false); b.fileDragAt(path, top, { 400, 100 }, true); CHECK(s.p().samples.size() == 1); s.undo(); CHECK(s.project() == before);
}
