#include <chrono>
#include <cstdio>
#include "Driver.h"
#include "MainView.h"
#include "views/RackView.h"
#include "views/SampleEditor.h"
using namespace ui;
using rack::RackView;
namespace {
struct Fx {
    Rig r; std::unique_ptr<View> owner; RackView* v; std::unique_ptr<Driver> d; std::vector<std::string> opened, plugins; std::vector<juce::String> toasts;
    explicit Fx(int w = 900, int h = 420, const char* demo = "nachtfahrt") : r(demo) {
        r.s.openView = [this](const juce::String& x) { opened.push_back(utf8(x)); }; r.s.openPlugin = [this](const PluginRef& p) { plugins.push_back(p.channel); }; r.s.toast = [this](const juce::String& t) { toasts.push_back(t); };
        r.s.setSong(false); owner = makeRack(r.s); v = dynamic_cast<RackView*>(owner.get()); REQUIRE(v != nullptr); v->setSize(w, h); d = std::make_unique<Driver>(*v);
    }
    Session& s() { return r.s; }
    std::string id(int i) const { return r.s.p().channels[(size_t)i].id; }
    int count() const { return (int)r.s.p().channels.size(); }
    const std::vector<tk::PNote>& notes(int c) const { return r.s.p().patterns[(size_t)r.s.curPattern()].notes[(size_t)c]; }
    std::vector<int> on(int c) const { std::vector<int> l; for (auto& n : notes(c)) l.push_back((int)(n.t / 24)); return l; }
    juce::Point<float> row(int i, float x) const { return { x, (float)v->rowBounds(i).getCentreY() }; }
    juce::Point<float> step(int c, int i) const { return row(c, (float)v->labelWidth() + ((float)i + .5f) * v->stepWidth() - v->scrollX()); }
    float nameX() const { return (float)v->labelWidth() - 80; }
};
bool run(Menu m, const juce::String& path) {                                  // "Steps/Offbeat füllen"
    const auto head = path.upToFirstOccurrenceOf("/", false, false), rest = path.fromFirstOccurrenceOf("/", false, false);
    for (juce::PopupMenu::MenuItemIterator it(m.m); it.next();) {
        auto& i = it.getItem(); if (i.isSectionHeader || !i.text.startsWith(head)) continue;
        if (rest.isNotEmpty()) { REQUIRE(i.subMenu != nullptr); Menu sub; sub.m = *i.subMenu; return run(sub, rest); }
        REQUIRE(i.isEnabled); REQUIRE(i.action != nullptr); i.action(); return true;
    }
    FAIL("no menu entry " << utf8(path)); return false;
}
juce::KeyPress key(int code, int mods = 0) { return { code, juce::ModifierKeys(mods), 0 }; }
}

TEST_CASE("rack: painting steps by mouse, right erases, one undo step per drag") {
    Fx f; auto& s = f.s(); const int c = 1; f.v->clearNotes(f.id(c)); CHECK(f.on(c).empty()); const auto before = s.project();
    f.d->drag(f.step(c, 0), f.step(c, 5)); CHECK(f.on(c) == std::vector<int> { 0, 1, 2, 3, 4, 5 }); CHECK(s.ui.channel == f.id(c)); CHECK(s.undoLabel() == "Steps");
    s.undo(); CHECK(s.project() == before);
    s.redo(); f.d->drag(f.step(c, 3), f.step(c, 1), juce::ModifierKeys::rightButtonModifier); CHECK(f.on(c) == std::vector<int> { 0, 4, 5 }); CHECK(s.undoLabel() == "Steps löschen"_u);
    f.d->click(f.step(c, 4)); CHECK(f.on(c) == std::vector<int> { 0, 5 }); f.d->click(f.step(c, 4)); CHECK(f.on(c) == std::vector<int> { 0, 4, 5 });
    CHECK(f.notes(c)[1].uid != 0); CHECK(f.notes(c)[1].step);
}
TEST_CASE("rack: led, solo, insert drag and wheel, name opens the instrument, knobs") {
    Fx f; auto& s = f.s(); const auto id = f.id(0);
    f.d->click(f.row(0, 15)); CHECK(s.p().channels[0].mute); f.d->click(f.row(0, 15)); CHECK_FALSE(s.p().channels[0].mute);
    f.d->click(f.row(1, 15), juce::ModifierKeys::rightButtonModifier); CHECK(s.p().channels[1].solo); f.d->click(f.row(1, 15), juce::ModifierKeys::rightButtonModifier); CHECK_FALSE(s.p().channels[1].solo);
    const int ins = s.p().channels[0].insert; f.d->drag(f.row(0, 100), f.row(0, 100).translated(0, -28)); CHECK(s.p().channels[0].insert == ins + 3); CHECK(s.undoLabel() == "Mixer-Insert"); s.undo(); CHECK(s.p().channels[0].insert == ins);
    f.d->wheel(f.row(0, 100), .1f); CHECK(s.p().channels[0].insert == ins + 1); s.undo();
    s.ui.channel = f.id(1); f.d->click(f.row(0, f.nameX())); CHECK(s.ui.channel == id); REQUIRE(f.plugins.size() == 1); CHECK(f.plugins[0] == id);
    const float vol = s.p().channels[0].vol; f.d->drag(f.row(0, 68), f.row(0, 68).translated(0, 40)); CHECK(s.p().channels[0].vol < vol); s.undo(); CHECK(s.p().channels[0].vol == doctest::Approx(vol));
    CHECK(run(f.v->insertMenu(id), "Freiem Insert zuweisen")); const int now = s.p().channels[0].insert; CHECK(now != ins); CHECK(s.p().inserts[(size_t)now].name == s.p().channels[0].name); s.undo();
}
TEST_CASE("rack: channel menu commands") {
    Fx f; auto& s = f.s(); const int n = f.count(); auto id = f.id(0);
    CHECK(run(f.v->channelMenu(id), "Steps/Alle 4")); CHECK(f.on(0) == std::vector<int> { 0, 4, 8, 12 });
    CHECK(run(f.v->channelMenu(id), "Steps/Nach rechts")); CHECK(f.on(0) == std::vector<int> { 1, 5, 9, 13 }); s.undo(); CHECK(f.on(0) == std::vector<int> { 0, 4, 8, 12 });
    CHECK(run(f.v->channelMenu(id), "Steps/Offbeat")); CHECK(f.on(0) == std::vector<int> { 2, 6, 10, 14 });
    CHECK(run(f.v->channelMenu(id), "Steps/Zufall, dicht")); CHECK(f.notes(0).size() > 3);
    CHECK(run(f.v->channelMenu(id), "Noten kopieren")); const auto copied = f.on(0); CHECK(run(f.v->channelMenu(f.id(1)), "Noten einfügen"_u)); CHECK(f.on(1) == copied); CHECK(f.notes(1)[0].uid != f.notes(0)[0].uid);
    CHECK(run(f.v->channelMenu(id), "Noten leeren")); CHECK(f.notes(0).empty()); s.undo();
    CHECK(run(f.v->channelMenu(id), "Klonen mit Noten")); CHECK(f.count() == n + 1); CHECK(f.on(1) == f.on(0)); CHECK(s.p().channels[1].name == s.p().channels[0].name + " 2"); CHECK(s.ui.channel == f.id(1)); s.undo(); CHECK(f.count() == n);
    CHECK(run(f.v->channelMenu(id), "Klonen")); CHECK(f.notes(1).empty()); s.undo();
    CHECK(run(f.v->channelMenu(id), "Position/Nach unten")); CHECK(f.id(1) == id); s.undo(); CHECK(f.id(0) == id);
    CHECK(run(f.v->channelMenu(id), "Cut-Gruppe/Gruppe 2")); CHECK(s.p().channels[0].cut == 2);
    CHECK(run(f.v->channelMenu(id), "Instrument ersetzen/Supersaw")); CHECK(s.p().channels[0].type == "supersaw"); CHECK(s.p().channels[0].id == id); CHECK_FALSE(s.p().channels[0].params.empty()); CHECK(s.undoLabel() == "Instrument ersetzen"); s.undo();
    CHECK(run(f.v->channelMenu(id), "Löschen"_u)); CHECK(f.count() == n - 1); CHECK(s.channel(id) < 0); s.undo(); CHECK(f.count() == n);
    f.v->rename(id, "  Bumm "); CHECK(s.p().channels[0].name == "Bumm"); f.v->setColour(id, "#62a5c4"); CHECK(s.p().channels[0].color == "#62a5c4");
    CHECK(run(f.v->channelMenu(id), "Piano Roll")); CHECK(f.opened.back() == "pianoroll");
    std::string edited; openSampleEditorHook = [&](Session&, const std::string& x, int64_t) { edited = x; }; f.v->useSample(id, "bi/cowbell"); CHECK(run(f.v->channelMenu(id), "Sample bearbeiten")); CHECK(edited == "bi/cowbell"); openSampleEditorHook = nullptr;
}
TEST_CASE("rack: add menu, drag and drop, audio files, reorder") {
    Fx f(900, 700); auto& s = f.s(); const int n = f.count();
    CHECK(run(f.v->addMenu(), "Acid")); CHECK(f.count() == n + 1); CHECK(s.p().channels.back().type == "acid"); CHECK(s.ui.channel == f.id(n)); s.undo();
    auto drop = [&](const juce::var& what, juce::Point<float> at) { juce::DragAndDropTarget::SourceDetails d(what, f.v, at.toInt()); CHECK(f.v->isInterestedInDragSource(d)); f.v->itemDragMove(d); f.d->shot("e2-drop"); f.v->itemDropped(d); };
    drop(dnd::make("instrument", "fm", 2), { 200, 650 }); CHECK(f.count() == n + 1); CHECK(s.p().channels.back().type == "fm"); CHECK(s.p().channels.back().name == s.instrument("fm")->presets[2].name); s.undo();
    drop(dnd::make("sample", "bi/cowbell"), { 200, (float)f.v->rowBounds(2).getY() + 2 }); CHECK(f.count() == n + 1); CHECK(s.p().channels[2].type == "sampler"); CHECK(s.p().channels[2].data.find("bi/cowbell") != std::string::npos); s.undo();
    const auto id = f.id(0); drop(dnd::make("sample", "bi/cowbell"), f.row(0, f.nameX())); CHECK(f.count() == n); CHECK(f.id(0) == id); CHECK(s.p().channels[0].data.find("bi/cowbell") != std::string::npos); s.undo();
    drop(dnd::make("channel", str(id)), { 200, (float)f.v->rowBounds(3).getBottom() - 3 }); CHECK(f.id(3) == id); CHECK(s.undoLabel() == "Channel verschieben"); s.undo(); CHECK(f.id(0) == id);
    const juce::File wav = juce::File(str(tk::assetsDir())).getChildFile("samples/cowbell.wav"); juce::StringArray files { wav.getFullPathName() };
    CHECK(f.v->isInterestedInFileDrag(files)); CHECK_FALSE(f.v->isInterestedInFileDrag(juce::StringArray { "song.json" })); f.v->filesDropped(files, 200, 660);
    CHECK(f.count() == n + 1); CHECK(s.p().channels.back().name == "cowbell"); CHECK(s.p().samples.size() >= 1); const auto samples = s.p().samples.size(); s.undo(); CHECK(f.count() == n); CHECK(s.p().samples.size() == samples - 1);
}
TEST_CASE("rack: patterns") {
    Fx f; auto& s = f.s(); const int n = (int)s.p().patterns.size(); const auto first = s.ui.pattern;
    f.v->stepPattern(1); CHECK(s.curPattern() == 1); f.v->stepPattern(-1); f.v->stepPattern(-1); CHECK(s.curPattern() == n - 1); f.v->selectPattern(first);
    CHECK(run(f.v->patternMenu(), "Neues Pattern")); CHECK((int)s.p().patterns.size() == n + 1); CHECK(s.ui.pattern != first); CHECK(f.notes(0).empty()); CHECK(f.v->steps() == 16);
    f.v->setLength(4); CHECK(f.v->steps() == 64); CHECK(s.p().patterns[(size_t)s.curPattern()].len == 4 * s.p().barTicks()); f.v->setLength(0); CHECK(f.v->steps() == 16);
    f.v->renamePattern("Drop"); CHECK(s.p().patterns[(size_t)s.curPattern()].name == "Drop");
    f.v->deletePattern(false); CHECK((int)s.p().patterns.size() == n); CHECK(s.pattern(s.ui.pattern) >= 0);
    f.v->selectPattern(first); CHECK(run(f.v->patternMenu(), "Klonen")); CHECK(f.notes(0).size() == s.p().patterns[0].notes[0].size());
    f.v->selectPattern(first); CHECK(run(f.v->patternMenu(), "Länge: /2 Takte"_u)); CHECK(f.v->steps() == 32);
}
TEST_CASE("rack: graph editor") {
    Fx f; auto& s = f.s(); f.v->fill(f.id(0), 4); f.v->select(f.id(0)); f.v->setGraph(true); const auto area = f.v->graphArea(); REQUIRE_FALSE(area.isEmpty());
    const float top = (float)area.getY() + 5, bottom = (float)area.getBottom() - 3, mid = (float)area.getCentreY(); auto x = [&](int i) { return (float)f.v->labelWidth() + ((float)i + .5f) * f.v->stepWidth(); };
    const auto before = s.project(); f.d->drag({ x(0), bottom }, { x(12), bottom }); for (auto& n : f.notes(0)) CHECK(n.vel < .05f); CHECK(s.undoLabel() == "Step-Velocity"); s.undo(); CHECK(s.project() == before);
    f.d->drag({ x(0), bottom }, { x(12), top }); CHECK(f.notes(0)[0].vel < f.notes(0)[1].vel); CHECK(f.notes(0)[2].vel < f.notes(0)[3].vel);
    f.d->click({ x(0), top }, juce::ModifierKeys::rightButtonModifier); CHECK(f.notes(0)[0].vel == doctest::Approx(.8f));
    f.v->setGraphProperty(1); f.d->click({ x(4), bottom }); CHECK(f.notes(0)[1].pan == doctest::Approx(-1)); f.d->click({ x(4), mid }); CHECK(f.notes(0)[1].pan == 0);
    f.v->setGraphProperty(2); f.d->click({ x(8), top }); CHECK(f.notes(0)[2].key == 72); CHECK(f.notes(0)[2].step);
    f.v->setGraphProperty(3); f.d->click({ x(12), top }); CHECK(f.notes(0)[3].t == 12 * 24 + 23); CHECK(f.v->steps() == 16); f.d->shot("e2-graph-shift");
}
TEST_CASE("rack: keyboard") {
    Fx f; auto& s = f.s(); f.v->select(f.id(0)); f.v->clearNotes(f.id(0));
    CHECK(f.v->key(key(juce::KeyPress::downKey))); CHECK(s.ui.channel == f.id(1)); CHECK(f.v->key(key(juce::KeyPress::upKey))); CHECK(s.ui.channel == f.id(0));
    f.v->key(key(juce::KeyPress::rightKey)); f.v->key(key(juce::KeyPress::rightKey)); CHECK(f.v->stepCursor() == 1); CHECK(f.v->key(key(juce::KeyPress::returnKey))); CHECK(f.on(0) == std::vector<int> { 1 }); f.v->key(key(juce::KeyPress::returnKey)); CHECK(f.on(0).empty()); f.v->key(key(juce::KeyPress::returnKey));
    CHECK(f.v->key(key('C', juce::ModifierKeys::commandModifier))); f.v->key(key(juce::KeyPress::downKey)); f.v->clearNotes(f.id(1)); CHECK(f.v->key(key('V', juce::ModifierKeys::commandModifier))); CHECK(f.on(1) == std::vector<int> { 1 });
    CHECK(f.v->key(key(juce::KeyPress::deleteKey))); CHECK(f.on(1).empty()); CHECK_FALSE(f.v->key(key('Z', juce::ModifierKeys::commandModifier)));
    const auto id = s.ui.channel; CHECK(f.v->key(key(juce::KeyPress::upKey, juce::ModifierKeys::altModifier))); CHECK(f.id(0) == id); CHECK(f.v->key(key(juce::KeyPress::downKey, juce::ModifierKeys::altModifier))); CHECK(f.id(1) == id);
}
TEST_CASE("rack: roll rows, long patterns, playhead, activity, arpeggiator panel, screenshots") {
    Fx f(760, 420); auto& s = f.s(); int roll = -1; for (int i = 0; i < f.count() && roll < 0; i++) for (auto& n : f.notes(i)) if (n.key != 60) { roll = i; break; }
    for (int q = 0; roll < 0 && q < (int)s.p().patterns.size(); q++) { f.v->selectPattern(s.p().patterns[(size_t)q].id); for (int i = 0; i < f.count() && roll < 0; i++) for (auto& n : f.notes(i)) if (n.key != 60) { roll = i; break; } }
    REQUIRE(roll >= 0); f.d->shot("e2-roll"); f.d->click(f.row(roll, (float)f.v->labelWidth() + 30)); REQUIRE_FALSE(f.opened.empty()); CHECK(f.opened.back() == "pianoroll"); CHECK(s.ui.channel == f.id(roll));
    f.v->selectPattern(s.p().patterns[0].id); f.v->setLength(4); CHECK(f.v->steps() == 64); CHECK(f.v->scrollX() == 0); f.v->setScrollX(1e6f); CHECK(f.v->scrollX() > 0); f.d->shot("e2-long"); f.d->click(f.step(0, 63)); CHECK_FALSE(f.on(0).empty()); CHECK(f.on(0).back() == 63); f.v->setScrollX(0); s.undo();
    f.v->selectPattern(s.p().patterns[0].id); f.v->setLength(0); s.ui.follow = true; s.play(); f.r.advance(.6); f.v->frame(s.tick(), s.playing()); CHECK(f.v->playingStep() >= 0); f.d->shot("e2-playing"); s.stop(); f.v->frame(s.tick(), false); CHECK(f.v->playingStep() == -1);
    f.v->showArp(f.id(0)); REQUIRE(f.v->arpPanel() != nullptr); f.d->shot("e2-arp", 1); s.setValue("ch/" + f.id(0) + "/arpMode", 1); CHECK(s.p().channels[0].arpMode == 1); CHECK(f.v->key(key(juce::KeyPress::escapeKey))); CHECK(f.v->arpPanel() == nullptr);
}
TEST_CASE("rack: screenshots at several sizes") {
    Fx f(640, 330); f.d->shot("e2-web-size"); f.v->setGraph(true); f.d->shot("e2-web-size-graph"); f.v->setGraph(false);
    f.v->setSize(360, 500); f.d->shot("e2-360"); f.v->setStrip(true); f.d->shot("e2-360-strip"); f.v->setStrip(false); f.v->setGraph(true); f.d->shot("e2-360-graph");
    f.v->setSize(1600, 600); f.d->shot("e2-1600", 1); f.v->setSize(640, 330); f.d->shot("e2-hidpi", 2);
    Fx e(640, 330, nullptr); e.d->shot("e2-empty"); CHECK(e.count() == 0); e.v->setGraph(true); CHECK(e.v->graphArea().isEmpty()); CHECK_FALSE(e.v->key(key(juce::KeyPress::downKey)));
    MainView m(f.r.s); m.setSize(1440, 860); m.open("rack"); m.frame(); Driver q(m); q.shot("e2-main");
}
TEST_CASE("rack: 100 channels stay fast") {
    Fx f(1600, 900); auto& s = f.s();
    s.edit("Viele", Channels | Notes, [](tk::Project& p) {
        while (p.channels.size() < 100) tk::ops::addChannel(p, "sampler");
        auto& q = p.patterns[0]; q.len = 4 * p.barTicks(); for (size_t c = 0; c < q.notes.size(); c++) { q.notes[c].clear(); for (int i = 0; i < 64; i += (c % 3 ? 1 : 4)) q.notes[c].push_back({ i * 24.0, 24, (float)(c % 7 == 6 ? 55 + i % 12 : 60), .7f, 0, 0, false, false, true, tk::newUid() }); }
    });
    CHECK(f.count() == 100); s.flush(); f.r.advance(.1);                       // let the engine take over the new channels, as a running device would
    juce::Image img(juce::Image::ARGB, 1600, 900, true); auto ms = [](auto&& fn) { const auto a = std::chrono::steady_clock::now(); for (int i = 0; i < 20; i++) fn(i); return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count() / 20; };
    auto paint = [&] { juce::Graphics g(img); f.v->paintEntireComponent(g, true); };
    paint(); const double full = ms([&](int) { paint(); });
    const double edit = ms([&](int i) { f.v->toggleStep(f.id(3), i % 8); });
    s.play(); const double frame = ms([&](int) { f.r.advance(.05); f.v->frame(s.tick(), true); }); s.stop();
    const double scroll = ms([&](int i) { f.v->setScrollX((float)i * 7); paint(); });
    f.d.reset(); f.owner.reset(); const double bare = ms([&](int i) { s.edit("Basis", Notes, [i](tk::Project& p) { p.patterns[0].notes[3][0].vel = (float)i / 40; }); s.flush(); });
    std::printf("same edit without any view (session and engine): %.2f ms\n", bare);
    std::printf("rack 100 channels, 64 steps: full paint %.2f ms, scroll+paint %.2f ms, step edit %.2f ms, frame %.2f ms (incl. 50 ms audio)\n", full, scroll, edit, frame);
    CHECK(full < 40); CHECK(edit - bare < 12);                                       // generous: the build may be unoptimised and the machine busy
}

TEST_CASE("rack: right click on an empty step adds no undo step and keeps redo") {
    Fx f; auto& s = f.s(); const int c = 1; f.v->fill(f.id(c), 4); f.v->clearNotes(f.id(c)); s.undo(); const auto label = s.undoLabel(), redo = s.redoLabel(); const auto before = s.project(); REQUIRE(redo.isNotEmpty());
    f.d->click(f.step(c, 1), juce::ModifierKeys::rightButtonModifier); f.d->drag(f.step(c, 1), f.step(c, 3), juce::ModifierKeys::rightButtonModifier); CHECK(s.project() == before); CHECK(s.undoLabel() == label); CHECK(s.redoLabel() == redo);
    f.d->drag(f.step(c, 1), f.step(c, 4), juce::ModifierKeys::rightButtonModifier); CHECK(f.on(c) == std::vector<int> { 0, 8, 12 });
}
TEST_CASE("rack: graph click on an empty step adds no undo step") {
    Fx f; auto& s = f.s(); f.v->fill(f.id(0), 4); f.v->select(f.id(0)); f.v->setGraph(true); const auto area = f.v->graphArea(); const auto label = s.undoLabel(); const auto before = s.project();
    for (int prop = 0; prop < 4; prop++) { f.v->setGraphProperty(prop); f.d->click({ (float)f.v->labelWidth() + 1.5f * f.v->stepWidth(), (float)area.getY() + 20 }); CHECK(s.project() == before); CHECK(s.undoLabel() == label); }
}
TEST_CASE("rack: add button text after widening") {
    Fx f(400, 330); f.v->setSize(900, 330); bool found = false;
    std::function<void(juce::Component&)> walk = [&](juce::Component& c) { if (auto* b = dynamic_cast<Btn*>(&c); b && b->getButtonText() == "Channel") { found = true; CHECK(b->getWidth() >= b->idealWidth()); } for (auto* x : c.getChildren()) walk(*x); }; walk(*f.v); CHECK(found);
}
TEST_CASE("rack: arpeggio panel fits a low rack") {
    for (int w : { 760, 360 }) {
        Fx f(w, 260); f.v->showArp(f.id(0)); auto* a = f.v->arpPanel(); REQUIRE(a != nullptr); CHECK(f.v->getLocalBounds().contains(a->getBounds()));
        for (auto* c : a->getChildren()) CHECK(a->getLocalBounds().contains(c->getBounds())); f.d->shot("e2-arp-low-" + juce::String(w));
    }
}
TEST_CASE("rack: channel menu offers mute automation") {
    Fx f; auto& s = f.s(); const auto id = f.id(0); const auto autos = s.p().autos.size();
    CHECK(run(f.v->channelMenu(id), "Stummschalten/Automation-Clip")); REQUIRE(s.p().autos.size() == autos + 1); CHECK(s.p().autos.back().target == "ch/" + id + "/on");
    CHECK(run(f.v->channelMenu(id), "Stummschalten/Stumm")); CHECK(s.p().channels[0].mute);
}
