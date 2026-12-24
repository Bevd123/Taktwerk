#include <cmath>
#include "Driver.h"
#include "views/PlaylistView.h"
#include "views/SampleEditor.h"
#include "logic/ClipTools.h"
using namespace ui;
using juce::ModifierKeys;
using P = juce::Point<float>;

namespace {
const ModifierKeys kLeft(ModifierKeys::leftButtonModifier), kRight(ModifierKeys::rightButtonModifier), kShift(ModifierKeys::leftButtonModifier | ModifierKeys::shiftModifier), kCtrl(ModifierKeys::leftButtonModifier | ModifierKeys::ctrlModifier), kAlt(ModifierKeys::leftButtonModifier | ModifierKeys::altModifier);
struct Ed {
    Rig r; Session& s = r.s; PlaylistView v { s }; Driver d { v };
    explicit Ed(const char* demo = nullptr, int w = 1100, int h = 620) : r(demo) { v.setSize(w, h); v.px = .25; v.changed(~0u); }
    int n() const { return (int)s.p().clips.size(); }
    const tk::PClip& clip(int i) const { return s.p().clips[(size_t)i]; }
    const tk::PClip& get(int64_t u) const { const auto* c = ct::find(s.p(), u); REQUIRE(c); return *c; }
    int64_t add(tk::PClip::Type type, int ref, const std::string& sample, int track, double t, double len = 0) { int64_t u = 0; s.edit("add", Playlist, [&](tk::Project& p) { auto c = ct::makeClip(p, type, ref, sample, track, t, len); u = c.uid; ct::addClip(p, c); }); return u; }
    P at(double t, double track) const { return v.at(t, track); }
    P head(int64_t u, float dx = 40) const { const auto q = v.clipRect(u); return { q.getX() + std::min(dx, q.getWidth() / 2), q.getY() + 6 }; }
    P body(int64_t u) const { const auto q = v.clipRect(u); return { q.getCentreX(), q.getY() + 20 }; }
    bool key(int code, int mods = 0, juce::juce_wchar ch = 0) { return v.key(juce::KeyPress(code, ModifierKeys(mods), ch)); }
    std::string sample(double beats, const char* name = "Beat", float level = .8f) {
        auto q = std::make_shared<tk::Sample>(); q->id = tk::ops::freshId("s"); q->name = name; q->sampleRate = 22050; const double spb = 60 / s.p().tempo; const int n = (int)(beats * spb * q->sampleRate);
        q->ch[0].resize((size_t)n); for (int i = 0; i < n; i++) { const double t = i / q->sampleRate, b = std::fmod(t, spb / 2); q->ch[0][(size_t)i] = level * (float)(std::sin(t * 600) * std::exp(-b * 14) + .15 * std::sin(t * 2300)); }
        std::string id; s.edit("s", Samples, [&](tk::Project& p) { id = tk::ops::addSample(p, q); }); return id;
    }
};
bool run(Menu m, const juce::String& text) {
    for (juce::PopupMenu::MenuItemIterator it(m.m, true); it.next();) { auto& i = it.getItem(); if (i.text == text && i.action) { REQUIRE(i.isEnabled); i.action(); Driver::pump(); return true; } }
    return false;
}
}

TEST_CASE("playlist logic: edges, slip, split, tracks, time, curves") {
    Rig r(nullptr); tk::Project p = r.s.p();
    auto c = ct::makeClip(p, tk::PClip::Pattern, 0, {}, 2, 384, 768); const auto u = c.uid; ct::addClip(p, c);
    ct::resizeLeft(p, *ct::find(p, u), 480); CHECK(ct::find(p, u)->t == 480); CHECK(ct::find(p, u)->off == 96); CHECK(ct::find(p, u)->d == 672);
    const auto right = ct::splitClip(p, u, 672); REQUIRE(right); CHECK(ct::find(p, u)->d == 192); CHECK(ct::find(p, right)->off == 288); CHECK(ct::find(p, right)->d == 480);
    ct::insertTrack(p, 0); CHECK(ct::find(p, u)->track == 3); CHECK(p.tracks[0].name == "Spur 1"); ct::moveTrack(p, 3, 0); CHECK(ct::find(p, u)->track == 0); ct::deleteTrack(p, 0); CHECK(p.clips.empty());
    ct::addClip(p, ct::makeClip(p, tk::PClip::Pattern, 0, {}, 0, 0, 1152)); p.markers.push_back({ 768, "A" }); ct::insertTime(p, 384, 384); CHECK(p.clips.size() == 2); CHECK(p.markers[0].t == 1152); ct::deleteTime(p, 384, 768); CHECK(p.markers[0].t == 768); CHECK(p.clips[1].t == 384);
    CHECK(ct::nextName({ "Pattern 1", "Pattern 1 #2" }, "Pattern 1 #2") == "Pattern 1 #3");
    // shapes evaluate exactly like the engine's automation
    for (const auto& k : ct::shapes()) { tk::PAuto a {}; a.pts = ct::genShape(k.id, 1536, 384, { .2, .9, .25, .5, 7 }); CHECK(a.pts.front().t == 0); CHECK(a.pts.back().t == 1536); for (double t = 0; t <= 1536; t += 37) CHECK(a.value(t) == doctest::Approx(ct::curveValue(a.pts, t)).epsilon(1e-4)); }
    ct::Points q { { 0, 0, .6f, false, false }, { 100, 1, 0, false, false } }; const auto f = ct::flipH(q, 100); CHECK(f[0].v == 1); CHECK(f[0].c == doctest::Approx(-.6)); CHECK(ct::curvatureFor(q[0], q[1], ct::segValue(q[0], q[1], .5)) == doctest::Approx(.6).epsilon(.001));
    CHECK(ct::guessBpm(8 * 60.0 / 128) == doctest::Approx(128));
}

TEST_CASE("playlist: draw, move, resize, clone, delete, undo") {
    Ed e; auto& s = e.s; const double bar = 384;
    e.d.click(e.at(bar * 1 + 40, 0.5)); REQUIRE(e.n() == 1); CHECK(e.clip(0).t == bar); CHECK(e.clip(0).track == 0); CHECK(e.clip(0).d == bar); CHECK(s.undoLabel() == "Clip setzen");
    s.undo(); CHECK(e.n() == 0); s.redo(); const auto u = e.clip(0).uid;
    e.d.drag(e.at(bar * 5, 1.5), e.at(bar * 7, 1.5)); REQUIRE(e.n() == 2); CHECK(e.clip(1).t == bar * 7); s.undo(); CHECK(e.n() == 1);                           // place and drag in one step
    e.d.drag(e.head(u), e.head(u) + P(bar * 2 * .25f, 46 * 2)); CHECK(e.get(u).t == bar * 3); CHECK(e.get(u).track == 2); CHECK(s.undoLabel() == "Clip verschieben"); s.undo(); CHECK(e.get(u).t == bar); s.redo();
    const auto before = s.project(); const auto label = s.undoLabel(); e.d.click(e.body(u)); CHECK(s.project() == before); CHECK(s.undoLabel() == label);                      // a click changes nothing
    auto q = e.v.clipRect(u); e.d.drag({ q.getRight() - 2, q.getCentreY() + 6 }, { q.getRight() - 2 + (float)bar * 2 * .25f, q.getCentreY() + 6 }); CHECK(e.get(u).d == bar * 3); CHECK(s.undoLabel() == juce::String::fromUTF8("Cliplänge ändern"));
    q = e.v.clipRect(u); e.d.drag({ q.getX() + 2, q.getCentreY() + 6 }, { q.getX() + 2 + (float)bar * .25f, q.getCentreY() + 6 }); CHECK(e.get(u).t == bar * 4); CHECK(e.get(u).off == 0); CHECK(e.get(u).d == bar * 2);
    e.d.drag(e.head(u), e.head(u) + P(bar * 4 * .25f, 0), kShift); CHECK(e.n() == 2); CHECK(e.get(u).t == bar * 4); CHECK(e.clip(1).t == bar * 8); s.undo(); CHECK(e.n() == 1);
    e.d.drag(e.head(u), e.head(u) + P(13, 0), kAlt); CHECK(e.get(u).t == doctest::Approx(bar * 4 + 52).epsilon(.001)); s.undo();
    e.d.click(e.body(u), kRight); CHECK(e.n() == 0); s.undo(); CHECK(e.n() == 1);
}

TEST_CASE("playlist: tools, marquee and keyboard") {
    Ed e; auto& s = e.s; const double bar = 384;
    CHECK(e.key('B')); CHECK(e.v.tool == PlaylistView::Paint); e.d.drag(e.at(10, .5), e.at(bar * 4 - 10, .5), kLeft, 16); CHECK(e.n() == 4); s.undo(); CHECK(e.n() == 0); s.redo();
    CHECK(e.key('E')); e.d.drag(e.at(bar * 5, 1.9), e.at(10, .2)); CHECK(e.v.selection.size() == 4); CHECK(e.key(juce::KeyPress::escapeKey)); CHECK(e.v.selection.empty());
    CHECK(e.key('C')); e.d.click(e.at(bar * 1.5, .5), kAlt); CHECK(e.n() == 5); s.undo(); e.d.drag(e.at(bar * 2.5, .2), e.at(bar * 2.5, 2.5), kAlt); CHECK(e.n() == 5); s.undo();
    CHECK(e.key('T')); e.d.drag(e.at(50, .6), e.at(bar * 2 - 20, .6)); CHECK(e.clip(0).mute); CHECK(e.clip(1).mute); CHECK_FALSE(e.clip(2).mute); s.undo(); CHECK_FALSE(e.clip(0).mute);
    CHECK(e.key('S')); const auto u = e.clip(0).uid; e.d.drag(e.body(u), e.body(u) - P(bar / 2 * .25f, 0)); CHECK(e.get(u).off == doctest::Approx(192)); CHECK(e.get(u).t == 0); s.undo();
    CHECK(e.key('D')); e.d.drag(e.at(20, .5), e.at(bar * 2 - 20, .5), kLeft, 12); CHECK(e.n() == 2); s.undo(); CHECK(e.n() == 4);
    CHECK(e.key('Z')); const double z = e.v.px; e.d.click(e.at(bar, 3)); CHECK(e.v.px > z); e.d.click(e.at(bar, 3), kRight); CHECK(e.v.px == doctest::Approx(z));
    CHECK(e.key('P'));
    CHECK(e.key('A', ModifierKeys::commandModifier)); CHECK(e.v.selection.size() == 4);
    CHECK(e.key(juce::KeyPress::rightKey, ModifierKeys::shiftModifier)); CHECK(e.clip(0).t == bar); CHECK(e.key(juce::KeyPress::downKey)); CHECK(e.clip(0).track == 1); s.undo(); s.undo();
    CHECK(e.key('B', ModifierKeys::commandModifier)); CHECK(e.n() == 8); CHECK(e.clip(4).t == bar * 4); s.undo();
    CHECK(e.key('A', ModifierKeys::commandModifier)); CHECK(e.key('C', ModifierKeys::commandModifier)); CHECK(e.key('V', ModifierKeys::commandModifier)); CHECK(e.n() == 8); CHECK(e.clip(4).t == bar * 4); CHECK(e.key('V', ModifierKeys::commandModifier)); CHECK(e.clip(8).t == bar * 8); s.undo(); s.undo(); CHECK(e.n() == 4);
    e.key('A', ModifierKeys::commandModifier); CHECK(e.key(juce::KeyPress::deleteKey)); CHECK(e.n() == 0); s.undo(); CHECK(e.n() == 4);
    e.key('A', ModifierKeys::commandModifier); CHECK(e.key('M', ModifierKeys::altModifier)); CHECK(e.clip(3).mute); s.undo();
    e.key('A', ModifierKeys::commandModifier); CHECK(e.key('L', ModifierKeys::commandModifier)); CHECK(s.p().loopOn); CHECK(s.p().loopB == bar * 4); CHECK(s.ui.song);
    e.v.vx = 0; e.d.click(e.at(10, .5), kCtrl); CHECK(e.v.selection.size() == 3);                                                                                                  // ctrl click toggles
}

TEST_CASE("playlist: clip menu, unique, merge, wheel") {
    Ed e; auto& s = e.s; const auto a = e.add(tk::PClip::Pattern, 0, {}, 0, 0), b = e.add(tk::PClip::Pattern, 0, {}, 0, 384);
    e.v.selection = { b }; CHECK(run(e.v.clipMenu(b, {}), "Eigene Kopie erstellen")); CHECK(s.p().patterns.size() == 2); CHECK(e.get(a).ref == 0); CHECK(e.get(b).ref == 1); CHECK(s.ui.pattern == s.p().patterns[1].id); s.undo(); CHECK(s.p().patterns.size() == 1);
    e.v.selection = {}; CHECK(run(e.v.clipMenu(a, {}), juce::String::fromUTF8("Gleiche auswählen"))); CHECK(e.v.selection.size() == 2);
    s.ui.playlistSnap = 24; CHECK(run(e.v.clipMenu(a, 192.0), "Hier schneiden")); CHECK(e.n() == 3); s.undo();
    CHECK(run(e.v.clipMenu(a, {}), "Pattern aus Auswahl")); CHECK(e.n() == 1); CHECK(e.clip(0).d == 768); s.undo(); CHECK(e.n() == 2);
    e.v.selection = { a }; CHECK(run(e.v.clipMenu(a, {}), juce::String::fromUTF8("Löschen"))); CHECK(e.n() == 1); s.undo();
    s.openView = [](const juce::String&) {}; e.d.doubleClick(e.body(a)); CHECK(s.ui.pattern == s.p().patterns[0].id); CHECK(e.n() == 2);
    const double px = e.v.px; const P p = e.at(768, 2); e.d.wheel(p, .5f, ModifierKeys(ModifierKeys::commandModifier)); CHECK(e.v.px > px); CHECK(std::abs(e.v.at(768, 2).x - p.x) < 1); const double vy = e.v.vy; e.d.wheel(p, -.5f); CHECK(e.v.vy > vy);
}

TEST_CASE("playlist: tracks, ruler, loop, markers") {
    Ed e; auto& s = e.s; const double bar = 384; e.add(tk::PClip::Pattern, 0, {}, 1, 0);
    const float led = e.v.canvasComponent().getX() + 118 - 14; auto ledAt = [&](int i) { return P(led, e.at(0, i).y + 22); };
    e.d.click(ledAt(1)); CHECK(s.p().tracks[1].mute); s.undo(); CHECK_FALSE(s.p().tracks[1].mute);
    e.d.drag(ledAt(0), ledAt(2)); CHECK(s.p().tracks[0].mute); CHECK(s.p().tracks[2].mute); s.undo(); CHECK_FALSE(s.p().tracks[2].mute);
    e.d.click(ledAt(2), kRight); CHECK(s.p().tracks[2].solo); s.undo();
    const float nameX = e.v.canvasComponent().getX() + 40;
    e.d.drag({ nameX, e.at(0, 1).y + 20 }, { nameX, e.at(0, 3).y + 20 }); CHECK(e.clip(0).track == 3); CHECK(s.p().tracks[3].name == "Spur 4"); s.undo();
    e.d.drag({ nameX, e.at(0, 1).y - 2 }, { nameX, e.at(0, 1).y + 44 }); CHECK(s.p().tracks[0].height > 1.8f); s.undo();
    CHECK(run(e.v.trackMenu(1), juce::String::fromUTF8("Spur einfügen"))); CHECK(e.clip(0).track == 2); s.undo();
    CHECK(run(e.v.trackMenu(1), "Spur leeren")); CHECK(e.n() == 0); s.undo(); CHECK(run(e.v.trackMenu(0), juce::String::fromUTF8("Spur löschen"))); CHECK(e.clip(0).track == 0); s.undo();
    CHECK(run(e.v.trackMenu(1), "Nach unten")); CHECK(e.clip(0).track == 2); s.undo();
    const float top = e.v.canvasComponent().getY(); auto ruler = [&](double t) { return P(e.at(t, 0).x, top + 43); }; auto lane = [&](double t) { return P(e.at(t, 0).x, top + 25); };
    s.ui.song = false; e.d.click(ruler(bar * 3)); CHECK(s.ui.song); e.r.advance(.02); CHECK(s.tick() == doctest::Approx(bar * 3).epsilon(.02));
    e.d.drag(lane(bar * 1 + 10), lane(bar * 4)); CHECK(s.p().loopOn); CHECK(s.p().loopA == bar); CHECK(s.p().loopB == bar * 4);
    e.d.click(lane(bar * 2)); CHECK_FALSE(s.p().loopOn); s.undo(); CHECK(s.p().loopOn);
    e.d.drag(lane(bar * 4) - P(1, 0), lane(bar * 6)); CHECK(s.p().loopB == bar * 6); e.d.drag(lane(bar * 3), lane(bar * 5)); CHECK(s.p().loopA == bar * 3);
    e.v.addMarker(bar * 2, "Drop"); e.v.addMarker(0, "Intro"); CHECK(s.p().markers[0].name == "Intro");
    e.d.drag(ruler(bar * 2) + P(8, 0), ruler(bar * 5) + P(8, 0)); CHECK(s.p().markers[1].t == bar * 5); s.undo(); CHECK(s.p().markers[1].t == bar * 2);
    CHECK(run(e.v.markerMenu(0), "Abschnitt als Loop")); CHECK(s.p().loopA == 0); CHECK(s.p().loopB == bar * 2);
    CHECK(run(e.v.rulerMenu(0), juce::String::fromUTF8("Takt einfügen"))); CHECK(e.clip(0).t == bar); CHECK(s.p().markers[1].t == bar * 3); s.undo();
    // the minimap scrolls, follow keeps the playhead visible
    e.d.drag({ e.v.canvasComponent().getX() + 200.f, top + 8 }, { e.v.canvasComponent().getX() + 600.f, top + 8 }); CHECK(e.v.vx > 0);
    e.v.vx = 0; s.ui.follow = true; s.edit("off", Playlist, [&](tk::Project& p) { p.loopOn = false; }); e.add(tk::PClip::Pattern, 0, {}, 2, bar * 40); s.play(); s.seek(bar * 30); e.r.advance(.05); e.v.frame(s.tick(), true); CHECK(e.v.vx > bar * 25); s.stop();
}

TEST_CASE("playlist: audio clips, fades, gain, stretch, crossfade, properties") {
    Ed e; auto& s = e.s; const double bar = 384; const auto smp = e.sample(16), smp2 = e.sample(16, "Zweiter");
    e.v.zy = 2; e.v.changed(~0u); const auto a = e.add(tk::PClip::Audio, -1, smp, 0, 0); CHECK(e.get(a).d == doctest::Approx(bar * 4).epsilon(.002));
    auto q = e.v.clipRect(a); const float top = q.getY() + 15 + 4;
    e.d.drag({ q.getX() + 3, top }, { q.getX() + (float)bar * .25f, top }); CHECK(e.get(a).fadeIn == doctest::Approx(bar)); CHECK(s.undoLabel() == "Einblenden"); s.undo(); CHECK(e.get(a).fadeIn == 0); s.redo();
    e.d.drag({ q.getRight() - 3, top }, { q.getRight() - 96 * .25f, top }); CHECK(e.get(a).fadeOut == doctest::Approx(96));
    const float bt = q.getY() + 15, bh = q.getHeight() - 15, gy = bt + bh - .5f * bh;
    e.d.drag({ q.getCentreX(), gy }, { q.getCentreX(), gy + bh * .25f }); CHECK(e.get(a).gain == doctest::Approx(.25f).epsilon(.03)); CHECK(s.undoLabel() == "Clip-Pegel"); s.undo(); CHECK(e.get(a).gain == 1);
    q = e.v.clipRect(a); e.d.drag({ q.getRight() - 2, q.getBottom() - 8 }, { q.getRight() - 2 + (float)bar * 4 * .25f, q.getBottom() - 8 }, kShift); CHECK(e.get(a).stretch); CHECK(e.get(a).rate == doctest::Approx(.5f).epsilon(.01)); CHECK(e.get(a).d == doctest::Approx(bar * 8).epsilon(.01)); s.undo(); CHECK_FALSE(e.get(a).stretch);
    q = e.v.clipRect(a); e.d.drag({ q.getRight() - 2, q.getBottom() - 8 }, { q.getRight() + 300, q.getBottom() - 8 }); CHECK(e.get(a).d <= bar * 4 + 1);                           // not beyond the material
    // overlapping: ctrl while dragging makes the crossfade
    s.edit("x", Playlist, [&](tk::Project& p) { auto* c = ct::find(p, a); c->fadeIn = c->fadeOut = 0; }); const auto b = e.add(tk::PClip::Audio, -1, smp2, 0, bar * 6);
    auto p0 = e.head(b); e.d.press(p0); e.d.mods = kCtrl; e.d.moveTo(p0 - P(bar * 3 * .25f, 0)); e.d.release(p0 - P(bar * 3 * .25f, 0));
    CHECK(e.get(b).t == bar * 3); CHECK(e.get(a).fadeOut == doctest::Approx(e.get(a).d - bar * 3)); CHECK(e.get(b).fadeIn == e.get(a).fadeOut); s.undo(); CHECK(e.get(a).fadeOut == 0); CHECK(e.get(b).t == bar * 6);
    // without ctrl: offered by a button on the overlap and in the menu
    e.d.drag(e.head(b), e.head(b) - P(bar * 4 * .25f, 0)); CHECK(e.get(a).fadeOut == 0); REQUIRE(ct::overlapsOf(s.p()).size() == 1);
    e.d.shot("playlist-overlap"); q = e.v.clipRect(b); const auto o = ct::overlapsOf(s.p())[0]; const P badge((e.at(o.from, 0).x + e.at(o.to, 0).x) / 2, q.getY() + 15 + (q.getHeight() - 15) / 2);
    e.d.click(badge); CHECK(e.get(a).fadeOut == doctest::Approx(o.to - o.from)); CHECK(e.get(b).fadeIn == e.get(a).fadeOut); e.d.shot("playlist-crossfade"); s.undo();
    e.v.selection = {}; CHECK(run(e.v.clipMenu(b, {}), "Crossfade")); CHECK(e.get(b).fadeIn > 0); s.undo();
    e.v.selection = { b }; CHECK(run(e.v.mainMenu(), "Crossfade der Auswahl")); CHECK(e.get(b).fadeIn > 0);
    // properties panel
    e.v.showProperties(a); REQUIRE(e.v.panel()); e.d.shot("playlist-props");
    std::vector<juce::Slider*> sl; std::vector<juce::Button*> bt2; for (auto* c : e.v.panel()->getChildren()) { if (auto* x = dynamic_cast<juce::Slider*>(c)) sl.push_back(x); if (auto* x = dynamic_cast<juce::Button*>(c)) bt2.push_back(x); }
    REQUIRE(sl.size() == 5); const auto d0 = e.get(a).d; sl[2]->setValue(2, juce::sendNotificationSync); CHECK(e.get(a).rate == 2); CHECK(e.get(a).d == doctest::Approx(d0 / 2).epsilon(.01)); s.undo(); CHECK(e.get(a).d == d0);
    for (auto* x : bt2) if (x->getButtonText() == juce::String::fromUTF8("Rückwärts")) x->triggerClick(); Driver::pump(20); CHECK(e.get(a).reverse);
    CHECK(run(e.v.clipMenu(a, {}), "Volumen") == false);
    const auto autos = s.p().autos.size(); auto m = e.v.clipMenu(a, {}); bool made = false; for (juce::PopupMenu::MenuItemIterator it(m.m, true); it.next();) if (!made && it.getItem().text.startsWith("EQ") && it.getItem().action) { it.getItem().action(); made = true; } CHECK(made); CHECK(s.p().autos.size() == autos + 1); CHECK(s.p().autos.back().target.find("/eqL") != std::string::npos); CHECK(s.p().clips.back().d == e.get(a).d); s.undo();
    e.v.closePanel(); const auto hook = openSampleEditorHook; openSampleEditorHook = nullptr; e.v.selection = { a }; CHECK(e.key(juce::KeyPress::returnKey)); CHECK(e.v.panel()); e.v.closePanel();
    std::vector<std::pair<std::string, int64_t>> opened; openSampleEditorHook = [&](Session&, const std::string& id, int64_t clip) { opened.push_back({ id, clip }); };
    CHECK(e.key(juce::KeyPress::returnKey)); e.d.doubleClick(e.head(a)); CHECK(run(e.v.clipMenu(a, {}), "Im Sample-Editor öffnen"_u)); CHECK(opened.size() == 3); for (auto& o : opened) { CHECK(o.first == e.get(a).sample); CHECK(o.second == a); } CHECK_FALSE(e.v.panel());
    openSampleEditorHook = hook; e.v.showProperties(a); s.edit("del", Playlist, [&](tk::Project& p) { ct::removeClips(p, { a }); }); CHECK_FALSE(e.v.panel());
}

TEST_CASE("playlist: automation clips are edited directly") {
    Ed e; auto& s = e.s; const double bar = 384; e.v.zy = 2.5f; e.v.changed(~0u);
    e.v.createAutomation("mx/1/vol", 0, 0); REQUIRE(e.n() == 1); REQUIRE(s.p().autos.size() == 1); const auto u = e.clip(0).uid; CHECK(s.ui.source.type == tk::PClip::Auto); CHECK(s.undoLabel() == "Automation anlegen");
    auto pts = [&]() -> const std::vector<tk::PAutoPoint>& { return s.p().autos[0].pts; };
    const auto q = e.v.clipRect(u); const float y0 = q.getY() + 20, y1 = q.getBottom() - 5;
    e.d.click({ e.at(bar * 2, 0).x, y1 - .25f * (y1 - y0) }); REQUIRE(pts().size() == 3); CHECK(pts()[1].t == bar * 2); CHECK(pts()[1].v == doctest::Approx(.25f).epsilon(.03));
    e.d.drag(e.v.pointPos(u, 1), { e.at(bar * 3, 0).x, y0 }); CHECK(pts()[1].t == bar * 3); CHECK(pts()[1].v == 1); CHECK(s.undoLabel() == "Automationspunkt"); s.undo(); CHECK(pts()[1].t == bar * 2); s.redo();
    const auto mid = (e.v.pointPos(u, 0) + e.v.pointPos(u, 1)) * .5f; e.d.drag(mid, mid - P(0, 25)); CHECK(std::abs(pts()[0].c) > .1f); CHECK(s.undoLabel() == "Kurve biegen"); s.undo(); CHECK(pts()[0].c == 0);
    e.d.click((e.v.pointPos(u, 0) + e.v.pointPos(u, 1)) * .5f); CHECK(pts().size() == 4); s.undo();                                                              // click on the line adds a point
    e.d.click(e.v.pointPos(u, 1), kRight); CHECK(pts().size() == 2); s.undo(); CHECK(pts().size() == 3);
    CHECK(run(e.v.pointMenu(u, 0), "Stufe halten")); CHECK(pts()[0].hold); s.undo(); CHECK(run(e.v.pointMenu(u, 0), "Weich")); CHECK(pts()[0].smooth); s.undo();
    const auto id = s.p().autos[0].id; const float v1 = pts()[1].v; CHECK(run(e.v.curveMenu(id, u), "Vertikal spiegeln")); CHECK(pts()[1].v == doctest::Approx(1 - v1)); s.undo();
    CHECK(run(e.v.curveMenu(id, u), "Doppelt so schnell")); CHECK(s.p().autos[0].len == bar * 2); s.undo();
    e.v.showShapes(id, u); REQUIRE(e.v.panel()); e.d.shot("playlist-shapes"); for (auto* c : e.v.panel()->getChildren()) if (auto* x = dynamic_cast<juce::Button*>(c)) if (x->getButtonText() == juce::String::fromUTF8("Übernehmen")) x->triggerClick(); Driver::pump(40); CHECK(pts().size() > 8); CHECK_FALSE(e.v.panel()); s.undo();
    e.v.showScale(id); REQUIRE(e.v.panel()); e.d.shot("playlist-scale"); e.v.closePanel();
    e.v.selection = { u }; CHECK(e.key(juce::KeyPress::returnKey)); CHECK(e.v.tall.count(0)); CHECK(e.v.clipRect(u).getHeight() > 180);
}

TEST_CASE("playlist: source picker and drag and drop") {
    Ed e; auto& s = e.s; const auto smp = e.sample(8); juce::Component dummy;
    using Info = juce::DragAndDropTarget::SourceDetails; auto drop = [&](const juce::var& what, P at) { Info d(what, &dummy, at.toInt()); REQUIRE(e.v.isInterestedInDragSource(d)); e.v.itemDragMove(d); e.d.shot("playlist-dragging"); e.v.itemDropped(d); };
    drop(dnd::make("sample", str(smp)), e.at(384 * 2 + 30, 1.5)); REQUIRE(e.n() == 1); CHECK(e.clip(0).type == tk::PClip::Audio); CHECK(e.clip(0).t == 768); CHECK(e.clip(0).track == 1); CHECK(s.ui.source.id == smp); s.undo(); CHECK(e.n() == 0);
    drop(dnd::make("pattern", str(s.p().patterns[0].id)), e.at(400, .5)); CHECK(e.n() == 1); CHECK(e.clip(0).t == 384); s.undo();
    const auto channels = s.p().channels.size(); s.openView = [](const juce::String&) {}; drop(dnd::make("instrument", "supersaw", 1), e.at(0, 2.5)); CHECK(s.p().channels.size() == channels + 1); CHECK(e.n() == 1); s.undo(); CHECK(s.p().channels.size() == channels); CHECK(e.n() == 0);
    // files from the desktop
    const auto f = juce::File::createTempFile(".wav"); { tk::Audio a; a.sampleRate = 44100; a.l.assign(44100, .3f); a.r = a.l; tk::writeWav(utf8(f.getFullPathName()), a, 16); }
    CHECK(e.v.isInterestedInFileDrag({ f.getFullPathName() })); CHECK_FALSE(e.v.isInterestedInFileDrag({ "x.json" }));
    const auto p = e.at(768, 3.5).toInt(); const auto n = s.p().samples.size(); e.v.filesDropped({ f.getFullPathName() }, p.x, p.y); CHECK(e.n() == 1); CHECK(e.clip(0).t == 768); CHECK(e.clip(0).track == 3); CHECK(s.p().samples.size() == n + 1); s.undo(); CHECK(e.n() == 0); CHECK(s.p().samples.size() == n);
    const auto g = f.getSiblingFile("zwei-" + f.getFileName()); f.copyFileTo(g); e.v.filesDropped({ f.getFullPathName(), g.getFullPathName() }, p.x, p.y); CHECK(e.n() == 2); CHECK(e.clip(0).t == 768); CHECK(e.clip(1).t == 768); f.deleteFile(); g.deleteFile(); s.undo(); CHECK(e.n() == 0);
    // picker: a click chooses the source that the draw tool places
    e.v.createAutomation("mx/0/vol", 5, 0); s.ui.source = { tk::PClip::Pattern, s.p().patterns[0].id }; e.v.tab = 2; s.uiChanged(); e.v.tab = 2; e.v.changed(Autos);
    e.d.click({ 60, 32 + 28 + 20 }); CHECK(s.ui.source.type == tk::PClip::Auto); e.d.click(e.at(384 * 8, 6.5)); CHECK(e.clip(1).type == tk::PClip::Auto);
    CHECK(run(e.v.sourceMenu(tk::PClip::Pattern, s.p().patterns[0].id), "Duplizieren")); CHECK(s.p().patterns.size() == 2);
}

TEST_CASE("playlist: paint times") {
    Ed e(nullptr, 1600, 900); auto& s = e.s; const auto smp = e.sample(16);
    s.edit("big", Whole, [&](tk::Project& p) {
        auto& n = p.patterns[0].notes; if (p.channels.empty()) tk::ops::addChannel(p, "supersaw"); for (int i = 0; i < 64; i++) n[0].push_back({ i * 6.0, 12, 48.f + (float)(i * 7 % 24), .8f, 0, 0, false, false, false, tk::newUid() });
        const int a = tk::ops::addAuto(p, "mx/1/vol", 768); p.autos[(size_t)a].pts = ct::genShape("sine", 768, 192);
        for (int i = 0; i < 1000; i++) { const int track = i % 20, k = i / 20; const double t = k * 384.0; const auto type = track < 10 ? tk::PClip::Pattern : track < 18 ? tk::PClip::Audio : tk::PClip::Auto; ct::addClip(p, ct::makeClip(p, type, type == tk::PClip::Auto ? a : 0, smp, track, t, 384)); }
    });
    e.v.zy = .9f; e.v.changed(~0u); e.v.fit(); e.v.zy = .9f;
    juce::Image img(juce::Image::ARGB, 1600, 900, true, juce::SoftwareImageType());
    auto paint = [&](juce::Rectangle<int> clip) { juce::Graphics g(img); g.reduceClipRegion(clip); e.v.paintEntireComponent(g, true); };
    paint(img.getBounds()); paint(img.getBounds());
    auto time = [&](juce::Rectangle<int> clip, int reps) { const auto t0 = juce::Time::getMillisecondCounterHiRes(); for (int i = 0; i < reps; i++) paint(clip); return (juce::Time::getMillisecondCounterHiRes() - t0) / reps; };
    const double full = time(img.getBounds(), 40), strip = time({ 700, 66, 2, 830 }, 100);
    MESSAGE("1000 clips, 1600x900: full repaint " << full << " ms, playhead strip " << strip << " ms");
    CHECK(full < 12); CHECK(strip < 2);
    e.d.shot("playlist-1000");
}

namespace {
/** seeded noise plus a bass tone */
std::string song(Ed& e, const char* name, uint32_t seed, float bassHz, double beats, float noise = .12f, float bass = .2f) {
    auto q = std::make_shared<tk::Sample>(); q->id = tk::ops::freshId("s"); q->name = name; q->sampleRate = 44100; const int n = (int)(beats * 60 / e.s.p().tempo * 44100); q->ch[0].resize((size_t)n);
    for (int i = 0; i < n; i++) { seed = seed * 1664525u + 1013904223u; q->ch[0][(size_t)i] = noise * ((float)(seed >> 8) / 8388608.f - 1) + bass * (float)std::sin(i * 6.283185307179586 * bassHz / 44100); }
    std::string id; e.s.edit("s", Samples, [&](tk::Project& p) { id = tk::ops::addSample(p, q); }); return id;
}
struct Level { double rms, lowA, lowB; };
/** level and the two bass tones around a tick of the rendered song */
Level listen(const tk::Audio& a, double tempo, double tick, double hzA = 55, double hzB = 82) {
    const int mid = (int)(tick / tk::kPPQ * 60 / tempo * a.sampleRate), n = (int)(.4 * a.sampleRate), from = mid - n / 2; REQUIRE(from >= 0); REQUIRE(from + n <= (int)a.l.size());
    double sq = 0; for (int i = 0; i < n; i++) sq += a.l[(size_t)(from + i)] * a.l[(size_t)(from + i)];
    auto tone = [&](double hz) { double re = 0, im = 0, w = 0; for (int i = 0; i < n; i++) { const double h = .5 - .5 * std::cos(6.283185307179586 * i / n), ph = 6.283185307179586 * hz * i / a.sampleRate; re += h * a.l[(size_t)(from + i)] * std::cos(ph); im += h * a.l[(size_t)(from + i)] * std::sin(ph); w += h; } return 2 * std::sqrt(re * re + im * im) / w; };
    return { std::sqrt(sq / n), tone(hzA), tone(hzB) };
}
double db(double a, double b) { return 20 * std::log10(a / b); }
tk::Audio render(Ed& e, double to) { tk::RenderOptions o; o.to = to; o.tail = 0; return tk::renderOffline(e.s.project(), o); }
}

TEST_CASE("playlist: fade shapes and new automation targets") {
    Ed e; auto& s = e.s; const double bar = 384; const auto a = e.sample(16, "A"), b = e.sample(16, "B");
    const auto x = e.add(tk::PClip::Audio, -1, a, 0, 0), y = e.add(tk::PClip::Audio, -1, b, 0, bar * 2), z = e.add(tk::PClip::Audio, -1, a, 1, 0), w = e.add(tk::PClip::Audio, -1, a, 1, bar * 2);
    e.v.selection = { y }; e.v.crossfadeSelected(); CHECK(e.get(x).fadeShape == 1); CHECK(e.get(y).fadeShape == 1);
    e.v.selection = { w }; e.v.crossfadeSelected(); CHECK(e.get(z).fadeShape == 0); CHECK(e.get(w).fadeShape == 0);
    e.v.selection = { z }; CHECK(run(e.v.clipMenu(z, {}), "Gleiche Lautheit")); CHECK(e.get(z).fadeShape == 1); s.undo(); CHECK(e.get(z).fadeShape == 0);
    e.v.showProperties(x); REQUIRE(e.v.panel()); e.v.zy = 2; e.v.changed(~0u); e.d.shot("playlist-shape"); e.v.closePanel();
    juce::PopupMenu m = e.v.gridMenu(5, 0).m; juce::StringArray targets; for (juce::PopupMenu::MenuItemIterator it(m, true); it.next();) targets.add(it.getItem().text);
    for (const char* n : { "Crossfader", "Swing", "Aktiv", "Arp", "Arp-Rate", "Echos", "Echo-Zeit" }) CHECK(targets.contains(juce::String::fromUTF8(n)) == (s.p().channels.size() > 0 || juce::String(n) == "Crossfader" || juce::String(n) == "Swing" || juce::String(n) == "Aktiv"));
    s.edit("c", Channels, [](tk::Project& p) { tk::ops::addChannel(p, "supersaw"); tk::ops::newFx("filter"); p.inserts[1].fx[0] = tk::ops::newFx("filter"); });
    const std::string ch = "ch/" + s.p().channels.back().id + "/", fx = "mx/1/fx/" + s.p().inserts[1].fx[0].id + "/~on";
    for (const auto& path : { std::string("xfade"), std::string("swing"), ch + "on", std::string("mx/1/on"), fx, ch + "arpGate", ch + "echoFb" }) { CAPTURE(path); const auto n = s.p().autos.size(); e.v.createAutomation(path, 8, 0); CHECK(s.p().autos.size() == n + 1); s.undo(); }
    m = e.v.gridMenu(5, 0).m; targets.clear(); for (juce::PopupMenu::MenuItemIterator it(m, true); it.next();) targets.add(it.getItem().text);
    for (const char* n : { "Aktiv", "An", "Arp", "Arp-Rate", "Echos", "Echo-Zeit" }) CHECK(targets.contains(juce::String::fromUTF8(n)));
}

TEST_CASE("playlist: transition helper, heard in the rendered song") {
    const double bar = 384, from = bar * 4, to = bar * 8;
    auto setup = [&](Ed& e, float bass) { const auto a = song(e, "Alt", 1, 55, 32, .12f, bass), b = song(e, "Neu", 99, 82, 32, .12f, bass); return std::pair { e.add(tk::PClip::Audio, -1, a, 0, 0), e.add(tk::PClip::Audio, -1, b, 0, from) }; };
    for (const char* variant : { "Nur Crossfade", "Über die Lautstärkeregler" }) {
        CAPTURE(variant); Ed e; auto& s = e.s; const auto [x, y] = setup(e, 0); e.v.selection = { x };
        const auto before = s.project(); REQUIRE(run(e.v.clipMenu(x, {}), juce::String::fromUTF8(variant)));
        const auto a = render(e, bar * 12); const double tempo = s.p().tempo, ref = listen(a, tempo, bar * 2).rms;
        for (double t = from + 96; t <= to - 96; t += 96) { CAPTURE(t); CHECK(std::abs(db(listen(a, tempo, t).rms, ref)) < 1.0); }
        CHECK(std::abs(db(listen(a, tempo, bar * 10).rms, ref)) < .7);                               // the new song plays at full level afterwards
        s.undo(); CHECK(s.project() == before);
    }
    {
        Ed e; auto& s = e.s; const auto [x, y] = setup(e, .2f); const auto before = s.project(); const auto autos = s.p().autos.size();
        e.v.selection = { y }; REQUIRE(run(e.v.clipMenu(y, {}), "Mit Bass-Tausch")); CHECK(s.undoLabel() == juce::String::fromUTF8("Übergang"));
        CHECK(e.get(x).insert > 0); CHECK(e.get(y).insert > 0); CHECK(e.get(x).insert != e.get(y).insert); CHECK(s.p().autos.size() == autos + 2); CHECK(e.n() == 4); CHECK(e.get(y).fadeShape == 1);
        const auto a = render(e, bar * 12); const double tempo = s.p().tempo;
        const auto solo = listen(a, tempo, bar * 2), early = listen(a, tempo, from + (to - from) * .35), late = listen(a, tempo, from + (to - from) * .65), after = listen(a, tempo, bar * 10);
        MESSAGE("bass old/new: before the swap " << db(early.lowA, solo.lowA) << " / " << db(early.lowB, after.lowB) << " dB, after " << db(late.lowA, solo.lowA) << " / " << db(late.lowB, after.lowB) << " dB");
        CHECK(db(early.lowA, solo.lowA) > -4); CHECK(db(early.lowB, after.lowB) < -14); CHECK(db(late.lowB, after.lowB) > -4); CHECK(db(late.lowA, solo.lowA) < -14);
        CHECK(std::abs(db(after.lowB, solo.lowA)) < 1);
        e.v.zy = 1.6f; e.v.px = .3; e.v.changed(~0u); e.d.shot("playlist-bass-swap");
        s.undo(); CHECK(s.project() == before); CHECK(e.n() == 2);
    }
    {
        Ed e; auto& s = e.s; const auto [x, y] = setup(e, .2f); const auto before = s.project();
        // already on separate inserts: nothing is rerouted
        s.edit("r", Playlist, [&](tk::Project& p) { ct::find(p, x)->insert = 2; ct::find(p, y)->insert = 3; }); const auto routed = s.project(); e.v.selection = { x };
        REQUIRE(run(e.v.clipMenu(x, {}), "Mit Filterfahrt")); CHECK(e.get(x).insert == 2); CHECK(e.get(y).insert == 3); CHECK(e.n() == 3); CHECK(s.p().inserts[2].fx[0].type == "filter");
        const auto a = render(e, bar * 12); const double tempo = s.p().tempo; CHECK(db(listen(a, tempo, from + (to - from) * .6).lowA, listen(a, tempo, bar * 2).lowA) < -20);
        s.undo(); CHECK(s.project() == routed);
    }
    {   // two tracks, both selected
        Ed e; const auto a = song(e, "Alt", 1, 55, 16), b = song(e, "Neu", 2, 82, 16); const auto x = e.add(tk::PClip::Audio, -1, a, 0, 0), y = e.add(tk::PClip::Audio, -1, b, 1, bar * 2);
        e.v.selection = { x, y }; REQUIRE(run(e.v.clipMenu(y, {}), "Mit Bass-Tausch")); CHECK(e.get(x).fadeOut == doctest::Approx(e.get(x).d - bar * 2)); CHECK(e.get(y).fadeIn == e.get(x).fadeOut); CHECK(e.n() == 4);
        for (int i = 2; i < 4; i++) CHECK(e.clip(i).track > 1);
    }
}

TEST_CASE("playlist: transition leaves material on a shared insert alone; long overlap, rate and stretch") {
    const double bar = 384, from = bar * 2, to = bar * 8;                                             // the overlap is 3/4 of the shorter clip
    Ed e; auto& s = e.s; const auto a = song(e, "Alt", 1, 55, 32), b = song(e, "Neu", 99, 82, 32), third = song(e, "Dritter", 5, 131, 48, 0, .2f);
    const auto x = e.add(tk::PClip::Audio, -1, a, 0, 0), y = e.add(tk::PClip::Audio, -1, b, 0, from), z = e.add(tk::PClip::Audio, -1, third, 5, 0);
    s.edit("r", Playlist, [&](tk::Project& p) { ct::find(p, x)->insert = ct::find(p, y)->insert = ct::find(p, z)->insert = 2; p.inserts[2].eqM = 1; ct::setAudio(p, *ct::find(p, x), ct::AudioProp::Rate, 1.02); ct::setAudio(p, *ct::find(p, y), ct::AudioProp::Stretch, 1); ct::setAudio(p, *ct::find(p, y), ct::AudioProp::Rate, .9); ct::find(p, x)->d = to; });
    const auto before = s.project(); const double rateX = e.get(x).rate, rateY = e.get(y).rate, endY = e.get(y).t + e.get(y).d;
    e.v.selection = { x }; REQUIRE(run(e.v.clipMenu(x, {}), "Mit Bass-Tausch"));
    CHECK(e.get(z).insert == 2); CHECK(e.get(x).insert != 2); CHECK(e.get(y).insert != 2); CHECK(e.get(x).insert != e.get(y).insert); CHECK(s.p().inserts[(size_t)e.get(x).insert].eqM == 1);
    CHECK(e.get(x).rate == rateX); CHECK(e.get(y).rate == rateY); CHECK(e.get(y).t + e.get(y).d == endY); CHECK(e.get(x).fadeOut == to - from); CHECK(e.get(y).fadeIn == to - from);
    const auto out = render(e, bar * 10); const double tempo = s.p().tempo, solo = listen(out, tempo, bar, 131).lowA;
    for (double t : { from + (to - from) * .25, from + (to - from) * .75 }) { CAPTURE(t); CHECK(std::abs(db(listen(out, tempo, t, 131).lowA, solo)) < .7); }
    s.undo(); CHECK(s.project() == before);
    // no free insert left: one is added
    s.edit("full", Mixer, [](tk::Project& p) { for (size_t i = 1; i < p.inserts.size(); i++) p.inserts[i].eqH = 1; }); const auto count = s.p().inserts.size();
    REQUIRE(run(e.v.clipMenu(x, {}), "Mit Bass-Tausch")); CHECK(s.p().inserts.size() == count + 2); CHECK(e.get(z).insert == 2); s.undo(); CHECK(s.p().inserts.size() == count);
}

TEST_CASE("playlist: screenshots") {
    for (auto [w, h, name] : { std::tuple<int, int, const char*> { 1440, 560, "wide" }, { 760, 480, "medium" }, { 360, 520, "narrow" } }) {
        Ed e("nachtfahrt", w, h); e.v.px = w > 1000 ? .06 : .09; e.s.setSong(true); e.v.changed(~0u); e.s.seek(1900); e.r.advance(.02); e.v.frame(e.s.tick(), false); e.d.shot(juce::String("playlist-") + name);
        if (w > 1000) { e.d.shot("playlist-wide-2x", 2); }
    }
    Ed e(nullptr, 1200, 520); const auto a = e.sample(16, "Song A"), b = e.sample(16, "Song B", .6f); e.v.zy = 2.2f; e.v.px = .3; e.v.changed(~0u);
    const auto x = e.add(tk::PClip::Audio, -1, a, 0, 0), y = e.add(tk::PClip::Audio, -1, b, 0, 384 * 3); e.s.edit("c", Playlist, [&](tk::Project& p) { ct::crossfade(p, { x }); ct::find(p, y)->gain = 1.6f; ct::find(p, x)->fadeIn = 192; });
    e.add(tk::PClip::Audio, -1, b, 1, 384); e.v.createAutomation("mx/0/eqL", 2, 0, 384 * 7); const auto id = e.s.p().autos[0].id; e.v.curveCommand(id, "s", [](tk::PAuto& q) { q.pts = { { 0, .5f, 0, false, false }, { 1152, .5f, .5f, false, false }, { 1536, .05f, 0, true, false }, { 1920, .7f, 0, false, true }, { 2688, .5f, 0, false, false } }; });
    e.v.addMarker(0, "Intro"); e.v.addMarker(384 * 3, "Übergang"_u); e.s.edit("l", Playlist, [](tk::Project& p) { p.loopOn = true; p.loopA = 1152; p.loopB = 1536; p.tracks[1].mute = true; p.tracks[0].color = "#62a5c4"; });
    e.v.selection = { y }; e.v.changed(Playlist); e.d.shot("playlist-transition");
}
