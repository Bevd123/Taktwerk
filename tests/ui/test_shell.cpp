#include <set>
#include "Driver.h"
#include "MainView.h"
using namespace ui;
TEST_CASE("session: edits, gestures, undo, live parameters") {
    Rig r; auto& s = r.s; const auto a = s.project(); s.edit("Umbenennen", Channels, [](tk::Project& p) { p.channels[0].name = "X"; }); CHECK(s.p().channels[0].name == "X"); CHECK(s.undoLabel() == "Umbenennen"); s.undo(); CHECK(s.project() == a); s.redo(); CHECK(s.p().channels[0].name == "X"); s.undo();
    { auto g = s.gesture("Ziehen"); for (int i = 1; i <= 20; i++) g->fromStart(Playlist, [i](tk::Project& p) { p.clips[0].t += i * 24; }); } CHECK(s.p().clips[0].t == a->clips[0].t + 480); s.undo(); CHECK(s.p().clips[0].t == a->clips[0].t); { auto g = s.gesture("Abbruch"); g->add(Playlist, [](tk::Project& p) { p.clips.clear(); }); g->cancel(); } CHECK(s.p().clips.size() == a->clips.size()); CHECK(s.undoLabel().isEmpty());
    { auto g = s.gesture("Vorschau"); g->add(Playlist, [](tk::Project& p) { p.clips.pop_back(); }); s.undo(); CHECK(s.p().clips.size() == a->clips.size()); } CHECK(s.undoLabel().isEmpty());
    s.setValue("mx/1/vol", .5f); CHECK(s.value("mx/1/vol") == doctest::Approx(.5f)); s.undo(); CHECK(s.value("mx/1/vol") == doctest::Approx(a->inserts[1].vol));
    s.setSong(true); s.play(); r.advance(2); CHECK(s.playing()); CHECK(s.tick() > 100); const auto& x = s.p().autos[0]; CHECK(std::abs(s.shown(x.target) - s.value(x.target)) > 1e-4f); s.stop();
}
TEST_CASE("shell: window, tabs, knob drag, screenshots") {
    Rig r; MainView m(r.s); m.setSize(1440, 860); m.frame(); Driver d(m); d.shot("shell"); for (auto* v : { "pianoroll", "mixer", "playlist", "rack" }) { m.open(v); CHECK(m.view(v)->isVisible()); d.shot(juce::String("shell-") + v); }
    Knob k(r.s, "mx/1/pan"); k.setSize(58, 56); Driver q(k); q.drag({ 29, 20 }, { 29, -20 }); CHECK(r.s.value("mx/1/pan") > .3f); const auto l = r.s.undoLabel(); CHECK(l.contains("Panorama")); r.s.undo(); CHECK(r.s.value("mx/1/pan") == doctest::Approx(0)); q.shot("knob", 3);
    CHECK(m.keyPressed(juce::KeyPress(juce::KeyPress::spaceKey))); CHECK(r.s.playing()); CHECK(m.keyPressed(juce::KeyPress(juce::KeyPress::spaceKey))); CHECK_FALSE(r.s.playing());
}
TEST_CASE("session: choosing another pattern reaches the engine while playing") {
    Rig r; auto& s = r.s; std::string beat, empty; for (auto& p : s.p().patterns) if (p.name == "Beat") beat = p.id; REQUIRE(!beat.empty()); s.edit("Neu", Patterns, [&](tk::Project& p) { empty = p.patterns[(size_t)tk::ops::addPattern(p, "Leer")].id; });
    auto loud = [&] { float l = 0, q = 0; const auto x = s.engine()->peak(1); l = x.l; q = x.r; return std::max(l, q); };
    s.setSong(false); s.ui.pattern = empty; s.uiChanged(); s.play(); r.advance(1); loud(); r.advance(1); CHECK(loud() < 1e-3f); s.ui.pattern = beat; s.uiChanged(); r.advance(1); CHECK(loud() > .05f); s.stop();
}
TEST_CASE("session: no empty undo steps, redo survives, foreign edits commit an open gesture") {
    Rig r; auto& s = r.s; const auto a = s.project(); s.setValue("mx/1/vol", .5f); s.undo(); CHECK(s.redoLabel().isNotEmpty());
    s.edit("Nichts", Whole, [](tk::Project&) {}); { auto g = s.gesture("Hin und her"); g->fromStart(Playlist, [](tk::Project& p) { p.clips[0].t += 96; }); g->fromStart(Playlist, [](tk::Project&) {}); } CHECK(s.undoLabel().isEmpty()); CHECK(s.redoLabel().isNotEmpty()); CHECK(s.project() == a);
    auto g = s.gesture("Vorschau"); g->fromStart(Playlist, [](tk::Project& p) { p.clips[0].t += 96; }); s.setValue("mx/1/vol", .5f); CHECK(g->done()); g->fromStart(Playlist, [](tk::Project& p) { p.clips.clear(); }); g->cancel(); g.reset();
    CHECK(s.p().clips[0].t == a->clips[0].t + 96); CHECK(s.value("mx/1/vol") == doctest::Approx(.5f)); s.undo(); CHECK(s.p().clips[0].t == a->clips[0].t + 96); CHECK(s.undoLabel() == "Vorschau"); s.undo(); CHECK(*s.project() == *a);
}
TEST_CASE("shell: replacing an instrument rebuilds its open window") {
    Rig r; auto& s = r.s; MainView m(s); m.setSize(1440, 860); const auto id = s.p().channels[7].id; std::set<juce::Component*> docked(m.getChildren().begin(), m.getChildren().end()); s.openPlugin({ id, -1, {} }); auto views = [&] { std::vector<juce::Component*> v; for (auto* c : m.getChildren()) if (!docked.count(c)) for (auto* q : c->getChildren()) if (auto* x = dynamic_cast<View*>(q); x && c->getHeight() == x->getHeight() + 28 && x->getY() == 28) v.push_back(x); return v; };
    REQUIRE(views().size() == 1); const auto name = views()[0]->getName(); const auto* d = &tk::Defs::get().instruments.at("fm"); s.edit("Instrument ersetzen", Channels, [&](tk::Project& p) { auto& c = p.channels[7]; c.type = "fm"; c.data.clear(); c.params.clear(); for (auto& q : d->params) c.params.push_back(q.def); });
    REQUIRE(views().size() == 1); CHECK(views()[0]->getName() != name); s.undo(); REQUIRE(views().size() == 1); CHECK(views()[0]->getName() == name); s.edit("Channel entfernen", Channels, [&](tk::Project& p) { tk::ops::removeChannel(p, 7); }); CHECK(views().empty());
}
TEST_CASE("shell: lower case key codes work, narrow windows hide the browser") {
    Rig r; auto& s = r.s; MainView m(s); m.setSize(1200, 800); s.setValue("mx/1/vol", .5f); m.keyPressed(juce::KeyPress('z', juce::ModifierKeys::ctrlModifier, 0)); CHECK(s.undoLabel().isEmpty()); m.keyPressed(juce::KeyPress('Y', juce::ModifierKeys::ctrlModifier, 0)); CHECK(s.undoLabel().isNotEmpty());
    CHECK(m.view("browser")->isVisible()); m.setSize(360, 640); CHECK(!m.view("browser")->isVisible()); CHECK(m.view("playlist")->getWidth() == 360); m.setSize(1200, 800); CHECK(m.view("browser")->isVisible());
}
