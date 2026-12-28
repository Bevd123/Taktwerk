#include <cmath>
#include "Driver.h"
#include "views/PlaylistParts.h"
#include "views/PlaylistView.h"
#include "views/SampleEditor.h"
#include "views/BrowserSongs.h"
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
    const auto id = s.p().autos[0].id; const float v1 = pts()[1].v; CHECK(run(e.v.curveMenu({ id, u, {} }), "Vertikal spiegeln")); CHECK(pts()[1].v == doctest::Approx(1 - v1)); s.undo();
    CHECK(run(e.v.curveMenu({ id, u, {} }), "Doppelt so schnell")); CHECK(s.p().autos[0].len == bar * 2); s.undo();
    e.v.showShapes({ id, u, {} }); REQUIRE(e.v.panel()); e.d.shot("playlist-shapes"); for (auto* c : e.v.panel()->getChildren()) if (auto* x = dynamic_cast<juce::Button*>(c)) if (x->getButtonText() == juce::String::fromUTF8("Übernehmen")) x->triggerClick(); Driver::pump(40); CHECK(pts().size() > 8); CHECK_FALSE(e.v.panel()); s.undo();
    e.v.showScale({ id, 0, {} }); REQUIRE(e.v.panel()); e.d.shot("playlist-scale"); e.v.closePanel();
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
std::string makeSong(Ed& e, const char* name, uint32_t seed, float bassHz, double beats, float noise = .12f, float bass = .2f) {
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
    auto setup = [&](Ed& e, float bass) { const auto a = makeSong(e, "Alt", 1, 55, 32, .12f, bass), b = makeSong(e, "Neu", 99, 82, 32, .12f, bass); return std::pair { e.add(tk::PClip::Audio, -1, a, 0, 0), e.add(tk::PClip::Audio, -1, b, 0, from) }; };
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
        Ed e; const auto a = makeSong(e, "Alt", 1, 55, 16), b = makeSong(e, "Neu", 2, 82, 16); const auto x = e.add(tk::PClip::Audio, -1, a, 0, 0), y = e.add(tk::PClip::Audio, -1, b, 1, bar * 2);
        e.v.selection = { x, y }; REQUIRE(run(e.v.clipMenu(y, {}), "Mit Bass-Tausch")); CHECK(e.get(x).fadeOut == doctest::Approx(e.get(x).d - bar * 2)); CHECK(e.get(y).fadeIn == e.get(x).fadeOut); CHECK(e.n() == 4);
        for (int i = 2; i < 4; i++) CHECK(e.clip(i).track > 1);
    }
}

TEST_CASE("playlist: transition leaves material on a shared insert alone; long overlap, rate and stretch") {
    const double bar = 384, from = bar * 2, to = bar * 8;                                             // the overlap is 3/4 of the shorter clip
    Ed e; auto& s = e.s; const auto a = makeSong(e, "Alt", 1, 55, 32), b = makeSong(e, "Neu", 99, 82, 32), third = makeSong(e, "Dritter", 5, 131, 48, 0, .2f);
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

namespace {
/** a click on every beat of a song at `bpm`, the bar's first one louder; its beat grid is stored when known */
std::string clicks(Ed& e, double bpm, int beats, bool known = true, const char* name = "Klick") {
    auto q = std::make_shared<tk::Sample>(); q->id = tk::ops::freshId("s"); q->name = name; q->sampleRate = 22050; const double spb = 60 / bpm; q->ch[0].assign((size_t)(beats * spb * q->sampleRate), 0.f);
    for (int b = 0; b < beats; b++) for (int i = 0; i < 900; i++) { const size_t k = (size_t)(b * spb * q->sampleRate) + (size_t)i; if (k < q->ch[0].size()) q->ch[0][k] = (b % 4 ? .5f : .9f) * (float)(std::sin(i * .4) * std::exp(-i / 250.0)); }
    std::string id; e.s.edit("s", Samples, [&](tk::Project& p) { id = tk::ops::addSample(p, q); if (known) { tk::PSong g; g.bpm = bpm; p.songs[id] = g; } }); return id;
}
bool has(Menu m, const juce::String& text) { for (juce::PopupMenu::MenuItemIterator it(m.m, true); it.next();) if (it.getItem().text == text) return true; return false; }
void dismiss() { juce::PopupMenu::dismissAllActiveMenus(); Driver::pump(30); }
}

TEST_CASE("playlist: clip curves are edited in the clip") {
    Ed e(nullptr, 1100, 620); auto& s = e.s; const double bar = 384; const auto smp = e.sample(16, "Lied"), smp2 = e.sample(16, "Zwei");
    e.v.zy = 3; e.v.changed(~0u); const auto a = e.add(tk::PClip::Audio, -1, smp, 0, 0), b = e.add(tk::PClip::Audio, -1, smp2, 1, 0);
    const auto box = e.v.chooserRect(a); REQUIRE_FALSE(box.isEmpty()); e.d.click(box.getCentre()); dismiss(); CHECK(e.get(a).t == 0); CHECK(e.n() == 2);
    REQUIRE(run(e.v.chooserMenu(a), "Bass")); CHECK(e.v.shownCurve[a] == "eqL"); CHECK(e.get(a).env.empty());
    auto pts = [&]() -> const ct::Points& { const auto* c = tk::clipEnv(e.get(a), "eqL"); REQUIRE(c); return c->pts; };
    const auto q = e.v.clipRect(a); const float y0 = q.getY() + 20, y1 = q.getBottom() - 5; auto Y = [&](float v) { return y1 - v * (y1 - y0); }; auto at = [&](double t, float v) { return P(e.at(t, 0).x, Y(v)); };
    // double click on the empty area sets the first point
    e.d.doubleClick(at(bar, .5f)); REQUIRE(e.get(a).env.size() == 1); REQUIRE(pts().size() == 1); CHECK(pts()[0].t == bar); CHECK(pts()[0].v == doctest::Approx(.5f).epsilon(.03)); s.undo(); CHECK(e.get(a).env.empty()); s.redo(); REQUIRE(pts().size() == 1);
    // one click adds, dragging moves (snap, alt = free), one undo step each
    e.d.click(at(bar * 3, .75f)); REQUIRE(pts().size() == 2); CHECK(pts()[1].t == bar * 3); CHECK(e.get(a).t == 0);
    e.d.drag(e.v.pointPos(a, 1), e.v.pointPos(a, 1)); e.d.drag(at(bar * 3, pts()[1].v), at(bar * 2, .25f)); CHECK(pts()[1].t == bar * 2); CHECK(pts()[1].v == doctest::Approx(.25f).epsilon(.03)); s.undo(); CHECK(pts()[1].t == bar * 3); s.redo();
    e.d.drag(at(bar * 2, pts()[1].v), at(bar * 2 + 52, .25f), kAlt); CHECK(pts()[1].t == doctest::Approx(bar * 2 + 52).epsilon(.002)); s.undo();
    // bend the segment, delete with right click
    const auto mid = (at(bar, pts()[0].v) + at(bar * 2, pts()[1].v)) * .5f; e.d.drag(mid, mid - P(0, 30)); CHECK(std::abs(pts()[0].c) > .1f); s.undo(); CHECK(pts()[0].c == 0);
    e.d.click(at(bar * 2, pts()[1].v), kRight); CHECK(pts().size() == 1); s.undo(); CHECK(pts().size() == 2);
    CHECK(run(e.v.pointMenu(a, 0), "Stufe halten")); CHECK(pts()[0].hold); s.undo(); CHECK(run(e.v.pointMenu(a, 0), "Weich")); CHECK(pts()[0].smooth); s.undo();
    CHECK(run(e.v.curveMenu(e.v.curveOf(a)), "Vertikal spiegeln")); CHECK(pts()[1].v == doctest::Approx(.75f).epsilon(.04)); s.undo();
    // the title bar still moves the clip, and the curve moves with it
    e.d.drag(e.head(a), e.head(a) + P(bar * .25f, 0)); CHECK(e.get(a).t == bar); CHECK(pts()[0].t == bar); s.undo();
    // copy to other clips, then clear
    e.v.selection = { a, b }; CHECK(run(e.v.chooserMenu(a), "Kurve auf Auswahl übertragen"_u)); REQUIRE(tk::clipEnv(e.get(b), "eqL")); CHECK(tk::clipEnv(e.get(b), "eqL")->pts == pts()); s.undo(); CHECK(e.get(b).env.empty());
    // other curves stay visible; gain curve and shapes
    REQUIRE(run(e.v.chooserMenu(a), "Lautstärke"_u)); e.d.doubleClick(at(0, .83f)); e.d.click(at(bar * 4 - 96, .1f)); REQUIRE(tk::clipEnv(e.get(a), "gain")); CHECK(e.get(a).env.size() == 2); e.d.shot("curves");
    e.v.showShapes(e.v.curveOf(a)); REQUIRE(e.v.panel()); for (auto* c : e.v.panel()->getChildren()) if (auto* x = dynamic_cast<juce::Button*>(c)) if (x->getButtonText() == juce::String::fromUTF8("Übernehmen")) x->triggerClick(); Driver::pump(60); CHECK(tk::clipEnv(e.get(a), "gain")->pts.size() > 8); s.undo(); CHECK(tk::clipEnv(e.get(a), "gain")->pts.size() == 2);
    CHECK(run(e.v.chooserMenu(a), "Kurve löschen"_u)); CHECK_FALSE(tk::clipEnv(e.get(a), "gain")); CHECK(tk::clipEnv(e.get(a), "eqL")); s.undo(); CHECK(tk::clipEnv(e.get(a), "gain"));
    CHECK(run(e.v.chooserMenu(a), "Keine Kurve anzeigen")); CHECK(e.v.curveOf(a).param.empty()); e.d.drag(e.body(a), e.body(a) + P(bar * .25f, 0)); CHECK(e.get(a).t == bar);
}

TEST_CASE("playlist: warped clips sit on the bar lines, also through a tempo ramp") {
    Ed e(nullptr, 1200, 520); auto& s = e.s; const double bar = 384; e.v.px = .2; e.v.zy = 2; e.v.changed(~0u);
    const auto smp = clicks(e, 100, 32); const auto a = e.add(tk::PClip::Audio, -1, smp, 0, bar);
    e.v.selection = { a }; REQUIRE(run(e.v.clipMenu(a, {}), "Dem Projekttempo folgen")); CHECK(e.get(a).warp); CHECK(e.get(a).t == bar); CHECK(e.get(a).d == doctest::Approx(32 * 96).epsilon(.001)); CHECK(s.undoLabel() == "Dem Projekttempo folgen");
    auto onBars = [&] { for (int k = 0; k < 8; k++) { CAPTURE(k); CHECK(e.v.sourceAt(a, k * bar) == doctest::Approx(k * 4 * .6).epsilon(.0005)); CHECK(e.v.sourceAt(a, k * bar) == doctest::Approx(tk::clipSource(s.p(), e.get(a), k * bar)).epsilon(.0005)); } };
    onBars();
    e.v.createAutomation("tempo", 3, bar * 3, bar * 4); s.edit("ramp", Autos, [](tk::Project& p) { auto& q = p.autos.back(); q.pts = { { 0, q.addr.def.norm(130), 0, false, false }, { 1536, q.addr.def.norm(90), 0, false, false } }; });
    onBars();                                                                                        // beats follow the ramp
    e.v.selection = {}; e.v.changed(Playlist); e.d.shot("warp-ramp");
    // what is drawn: a tall click right on every project bar line, silence just before it
    juce::Image img = e.v.createComponentSnapshot(e.v.getLocalBounds(), true, 1); const auto r = e.v.clipRect(a);
    auto lit = [&](int x) { int n = 0; for (int y = (int)r.getY() + 18; y < (int)r.getBottom() - 8; y++) if (img.getPixelAt(x, y).getBrightness() > .55f) n++; return n; };
    for (int k = 1; k < 5; k++) { const int x = (int)e.at(bar + k * bar, 0).x; CAPTURE(k); CHECK(std::max(lit(x), lit(x + 1)) > 20); CHECK(lit(x - 4) < 6); }
    s.undo(); s.undo();
    // half and double speed keep the material
    REQUIRE(run(e.v.clipMenu(a, {}), "Halbes Tempo (1/2)")); CHECK(e.get(a).rate == .5f); CHECK(e.get(a).d == doctest::Approx(64 * 96).epsilon(.001)); CHECK(e.v.sourceAt(a, bar) == doctest::Approx(1.2).epsilon(.001)); s.undo();
    REQUIRE(run(e.v.clipMenu(a, {}), "Doppeltes Tempo (2)")); CHECK(e.get(a).d == doctest::Approx(16 * 96).epsilon(.001)); s.undo();
    CHECK(e.get(a).keepPitch); REQUIRE(run(e.v.clipMenu(a, {}), "Tonhöhe halten"_u)); CHECK_FALSE(e.get(a).keepPitch); s.undo();
    // trimming the left edge keeps what is heard at a given bar
    const auto q = e.v.clipRect(a); e.d.drag({ q.getX() + 2, q.getBottom() - 8 }, { q.getX() + 2 + (float)bar * .2f, q.getBottom() - 8 }); CHECK(e.get(a).t == bar * 2); CHECK(e.get(a).off == bar); CHECK(e.v.sourceAt(a, 0) == doctest::Approx(2.4).epsilon(.001)); s.undo();
    REQUIRE(run(e.v.clipMenu(a, {}), "Dem Projekttempo folgen")); CHECK_FALSE(e.get(a).warp); CHECK(e.get(a).d == doctest::Approx(32 * .6 * 130 / 60 * 96).epsilon(.002)); s.undo();
    // a sample without a beat grid is analysed off the message thread first
    const auto other = clicks(e, 120, 32, false, "Neu"); const auto b = e.add(tk::PClip::Audio, -1, other, 1, 0); const auto before = s.undoLabel(); e.v.selection = { b };
    REQUIRE(run(e.v.clipMenu(b, {}), "Dem Projekttempo folgen")); for (int i = 0; i < 600 && !e.get(b).warp; i++) Driver::pump(50);
    REQUIRE(e.get(b).warp); CHECK(s.p().songs.at(other).bpm == doctest::Approx(120).epsilon(.01)); s.undo(); CHECK_FALSE(e.get(b).warp); CHECK(s.p().songs.count(other) == 0); CHECK(s.undoLabel() == before);
}

TEST_CASE("playlist: bookkeeping records of transitions stay untouched") {
    Ed e; auto& s = e.s; const double bar = 384; e.v.zy = 2; e.v.changed(~0u); const auto smp = e.sample(16, "Lied"); const auto a = e.add(tk::PClip::Audio, -1, smp, 0, bar);
    const tk::PEnv rec { "tx:test", { { 100, .5f, 0, false, false } } }; s.edit("r", Playlist, [&](tk::Project& p) { ct::find(p, a)->env.push_back(rec); });
    auto has = [&](int64_t u) { for (const auto& k : e.get(u).env) if (k.param == rec.param) return k.pts == rec.pts; return false; };
    CHECK_FALSE(e.v.chooserRect(a).isEmpty()); e.v.selection = { a };
    auto q = e.v.clipRect(a); e.d.drag({ q.getX() + 2, q.getBottom() - 8 }, { q.getX() + 2 + (float)bar * .25f, q.getBottom() - 8 }); CHECK(e.get(a).t == bar * 2); CHECK(has(a)); s.undo();
    e.d.drag(e.head(a), e.head(a) + P(bar * .25f, 0)); CHECK(has(a)); s.undo();
    e.d.drag(e.head(a), e.head(a) + P(bar * 8 * .25f, 0), kShift); REQUIRE(e.n() == 2); CHECK(e.clip(1).env.empty()); s.undo();
    e.v.selection = { a }; e.v.duplicate(); REQUIRE(e.n() == 2); CHECK(e.clip(1).env.empty()); s.undo(); e.v.selection = { a }; e.v.copy(); e.v.paste(); REQUIRE(e.n() == 2); CHECK(e.clip(1).env.empty()); s.undo();
    // copies of a group are a group of their own
    const auto b = e.add(tk::PClip::Audio, -1, smp, 1, bar); e.v.selection = { a, b }; e.v.groupSelected(); e.v.duplicate(); REQUIRE(e.n() == 4); CHECK_FALSE(e.clip(2).group.empty()); CHECK(e.clip(2).group == e.clip(3).group); CHECK(e.clip(2).group != e.get(a).group);
}

TEST_CASE("playlist: grouped clips act together") {
    Ed e; auto& s = e.s; const double bar = 384; e.v.zy = 2; e.v.changed(~0u); const auto x = e.sample(16, "Drums"), y = e.sample(16, "Bass");
    const auto a = e.add(tk::PClip::Audio, -1, x, 0, 0), b = e.add(tk::PClip::Audio, -1, y, 1, 0);
    e.v.selection = { a, b }; CHECK(e.key('G', ModifierKeys::commandModifier)); CHECK_FALSE(e.get(a).group.empty()); CHECK(e.get(a).group == e.get(b).group); CHECK(s.undoLabel() == "Gruppieren");
    e.v.selection = {}; e.d.click(e.head(a)); CHECK(e.v.selection.size() == 2); e.d.shot("group");
    e.d.click(e.head(a), kAlt); CHECK(e.v.selection == ct::Ids { a });                                                  // Alt picks one
    e.v.selection = {}; e.d.drag(e.head(a), e.head(a) + P(bar * .25f, 0)); CHECK(e.get(a).t == bar); CHECK(e.get(b).t == bar); s.undo(); CHECK(e.get(b).t == 0);
    e.v.selection = {}; auto q = e.v.clipRect(a); e.d.drag({ q.getRight() - 2, q.getBottom() - 8 }, { q.getRight() - 2 - (float)bar * .25f, q.getBottom() - 8 }); CHECK(e.get(a).d == e.get(b).d); CHECK(e.get(a).d < bar * 4); s.undo();
    e.v.selection = {}; q = e.v.clipRect(a); e.d.drag({ q.getX() + 3, q.getY() + 19 }, { q.getX() + (float)bar * .25f, q.getY() + 19 }); CHECK(e.get(a).fadeIn == doctest::Approx(bar)); CHECK(e.get(b).fadeIn == e.get(a).fadeIn); s.undo(); CHECK(e.get(b).fadeIn == 0);
    e.key('C'); e.d.click(e.at(bar * 2, .5)); CHECK(e.n() == 4); CHECK(s.undoLabel() == "Clips schneiden"); s.undo(); CHECK(e.n() == 2); e.key('P');
    e.d.click(e.body(a), kRight); CHECK(e.n() == 0); s.undo(); CHECK(e.n() == 2);
    e.v.selection = { a }; CHECK(run(e.v.clipMenu(a, {}), "Gruppierung lösen"_u)); CHECK(e.get(a).group.empty()); CHECK(e.get(b).group.empty()); s.undo(); CHECK_FALSE(e.get(b).group.empty());
}

TEST_CASE("playlist: remix menu on a time selection") {
    Ed e; auto& s = e.s; const double bar = 384; e.v.zy = 2; e.v.changed(~0u); const auto smp = e.sample(16, "Lied"); const auto a = e.add(tk::PClip::Audio, -1, smp, 0, 0);
    CHECK_FALSE(e.v.remixRange(a)); auto m = e.v.remixMenu(a); CHECK(has(m, "An Taktgrenzen schneiden")); CHECK_FALSE(has(m, "Rückwärts abspielen"_u));
    CHECK(run(e.v.remixMenu(a), "An Taktgrenzen schneiden")); CHECK(e.n() == 4); CHECK(s.undoLabel() == "An Taktgrenzen schneiden"); s.undo(); CHECK(e.n() == 1);
    // a range drawn with the select tool inside the clip
    e.key('E'); const auto q = e.v.clipRect(a); const float y = q.getCentreY() + 12; e.d.drag({ e.at(bar, 0).x, y }, { e.at(bar * 2, 0).x, y }); REQUIRE(e.v.range); CHECK(e.v.range->from == bar); CHECK(e.v.range->to == bar * 2); CHECK(e.get(a).t == 0); e.d.shot("range");
    const auto before = s.project();
    for (const char* item : { "1/16", "Rückwärts abspielen", "Beats mischen", "Zweimal spielen", "Bereich entfernen", "Bereich entfernen und Lücke schließen" }) {
        CAPTURE(item); e.v.range = PlaylistView::Range { a, bar, bar * 2 }; REQUIRE(run(e.v.remixMenu(a), juce::String::fromUTF8(item))); CHECK_FALSE(s.p() == *before); s.undo(); CHECK(s.project() == before); }
    // without a drawn range the loop region counts
    e.v.range.reset(); CHECK_FALSE(e.v.remixRange(a)); s.edit("l", Playlist, [&](tk::Project& p) { p.loopOn = true; p.loopA = bar * 2; p.loopB = bar * 3; }); REQUIRE(e.v.remixRange(a)); CHECK(e.v.remixRange(a)->from == bar * 2);
    // the transition hook replaces the built-in menu
    const auto b = e.add(tk::PClip::Audio, -1, smp, 0, bar * 3); CHECK(has(e.v.clipMenu(b, {}), "Mit Bass-Tausch"));
    std::pair<int64_t, int64_t> got {}; openTransitionHook = [&](Session&, int64_t x, int64_t yy) { got = { x, yy }; }; CHECK_FALSE(has(e.v.clipMenu(b, {}), "Mit Bass-Tausch")); CHECK(run(e.v.clipMenu(b, {}), "Übergang …"_u)); CHECK(got.first == a); CHECK(got.second == b); openTransitionHook = nullptr;
}

namespace {
/** kick on every beat (lower on the bar's first), a short hat between; written as a 16 bit WAV */
juce::File songFile(const char* name, double bpm, int beats, float tone) {
    tk::Audio a; a.sampleRate = 44100; const double spb = 60 / bpm; a.l.assign((size_t)(beats * spb * a.sampleRate), 0.f); uint32_t seed = 7;
    for (int b = 0; b < beats; b++) {
        const size_t at = (size_t)std::llround(b * spb * a.sampleRate), half = at + (size_t)std::llround(spb / 2 * a.sampleRate);
        for (int i = 0; i < 6000 && at + (size_t)i < a.l.size(); i++) a.l[at + (size_t)i] += (b % 4 ? .45f : .7f) * (float)(std::sin(i * 6.283185307 * tone / 44100) * std::exp(-i / 1400.0));
        for (int i = 0; i < 700 && half + (size_t)i < a.l.size(); i++) { seed = seed * 1664525u + 1013904223u; a.l[half + (size_t)i] += .1f * ((float)(seed >> 8) / 8388608.f - 1) * (float)std::exp(-i / 160.0); }
    }
    a.r = a.l; auto f = juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile(name, ".wav"); tk::writeWav(utf8(f.getFullPathName()), a, 16); return f;
}
/** where the attack near `sec` starts: first sample above a quarter of the peak around it; -1 if silent */
double attack(const tk::Audio& a, double sec) {
    const int mid = (int)(sec * a.sampleRate), w = (int)(.06 * a.sampleRate); if (mid - w < 0 || mid + w >= (int)a.l.size()) return -1;
    float peak = 0; for (int i = mid - w; i < mid + w; i++) peak = std::max(peak, std::abs(a.l[(size_t)i])); if (peak < .02f) return -1;
    for (int i = mid - w; i < mid + w; i++) if (std::abs(a.l[(size_t)i]) > peak * .25f) return i / a.sampleRate; return -1;
}
/** synthetic songs are not believed by the analysis; these tests are about placing, so the real grid counts as certain */
struct SureGrids { decltype(song::analyser) was = song::analyser; SureGrids() { song::analyser = [](const tk::Sample& s, std::function<bool(double)> f) { auto g = tk::st::analyseSong(s, std::move(f)); g.gridSure = 1; return g; }; } ~SureGrids() { song::analyser = was; } };
}

TEST_CASE("playlist: two songs from files, beat matched, overlapped and handed to the transition assistant") {
    const SureGrids sure_; Ed e(nullptr, 1400, 620); auto& s = e.s; const double bar = 384; e.v.px = .06; e.v.zy = 1.6f; e.v.changed(~0u);
    const auto fa = songFile("lied-124", 124, 96, 55), fb = songFile("lied-128", 128, 96, 82);
    // first drop: not analysed yet, so the clip arrives at once and the grid follows as a second step
    auto drop = [&](const juce::File& f, double tick, int track) { const auto p = e.at(tick, track + .5).toInt(); REQUIRE(e.v.isInterestedInFileDrag({ f.getFullPathName() })); e.v.filesDropped({ f.getFullPathName() }, p.x, p.y); };
    auto warped = [&](int i) { return e.n() > i && e.clip(i).warp; };
    drop(fa, 0, 0); REQUIRE(e.n() == 1); CHECK(s.undoLabel() == "Audio einfügen"_u);
    for (int i = 0; i < 1200 && !warped(0); i++) Driver::pump(50);
    REQUIRE(warped(0)); CHECK(s.undoLabel() == juce::String::fromUTF8("Audio einf\xc3\xbcgen")); juce::ModalComponentManager::getInstance()->cancelAllModalComponents(); Driver::pump(30);   // the offer to take over the tempo
    drop(fb, bar * 40, 1); REQUIRE(e.n() == 2); for (int i = 0; i < 1200 && !warped(1); i++) Driver::pump(50); REQUIRE(warped(1));
    const auto a = e.clip(0).uid, b = e.clip(1).uid;
    CHECK(s.p().songs.at(e.get(a).sample).bpm == doctest::Approx(124).epsilon(.002)); CHECK(s.p().songs.at(e.get(b).sample).bpm == doctest::Approx(128).epsilon(.002));
    s.undo(); CHECK(e.n() == 1); s.redo(); REQUIRE(e.n() == 2); REQUIRE(e.get(b).warp);   // the analysis is no step of its own
    // a song analysed once arrives with its grid in one step
    drop(fb, bar * 80, 3); REQUIRE(e.n() == 3); CHECK(e.clip(2).warp); CHECK(s.undoLabel() == "Audio einfügen"_u); s.undo(); CHECK(e.n() == 2);
    // overlap the second onto the first: one drag, one step
    const double want = e.get(a).t + std::floor(e.get(a).d / bar - 8) * bar;
    e.d.drag(e.head(b), e.head(b) + P((float)((want - e.get(b).t) * e.v.px), (float)(e.at(0, .5).y - e.at(0, 1.5).y)));
    CHECK(e.get(b).track == e.get(a).track); CHECK(std::fmod(e.get(b).t - e.get(a).t, bar) == doctest::Approx(0).epsilon(1)); CHECK(e.get(b).t < e.get(a).t + e.get(a).d); CHECK(s.undoLabel() == "Clip verschieben");
    std::pair<int64_t, int64_t> got {}; openTransitionHook = [&](Session&, int64_t x, int64_t y) { got = { x, y }; };
    CHECK(run(e.v.clipMenu(b, {}), "Übergang …"_u)); CHECK(got.first == a); CHECK(got.second == b); openTransitionHook = nullptr; e.d.shot("two-songs");
    // the kicks of both songs, rendered one at a time through the engine
    const double from = e.get(b).t, to = std::min(e.get(a).t + e.get(a).d, from + bar * 8);
    auto solo = [&](int64_t mute) { auto q = std::make_shared<tk::Project>(s.p()); ct::find(*q, mute)->mute = true; tk::RenderOptions o; o.to = to + 96; o.tail = 0; return tk::renderOffline(q, o); };
    const auto ra = solo(b), rb = solo(a); double worst = 0, offGrid = 0; int n = 0; const tk::TempoMap map(s.p());
    for (double t = from + 96; t < to - 96; t += 96) { const double at = map.seconds(t), x = attack(ra, at), y = attack(rb, at); CAPTURE(t); REQUIRE(x >= 0); REQUIRE(y >= 0); worst = std::max(worst, std::abs(x - y)); offGrid = std::max({ offGrid, std::abs(x - at), std::abs(y - at) }); n++; }
    MESSAGE("beats of both songs in the overlap: " << n << ", largest distance " << worst * 1000 << " ms, largest distance from the project beat " << offGrid * 1000 << " ms (project " << s.p().tempo << " BPM)");
    CHECK(n >= 24); CHECK(worst < .005);
    fa.deleteFile(); fb.deleteFile();
}

TEST_CASE("playlist: several dropped files are stems or songs by their lengths") {
    const SureGrids sure_; juce::ModalComponentManager::getInstance()->cancelAllModalComponents(); Driver::pump(30);
    Ed e(nullptr, 1400, 620); auto& s = e.s; const double bar = 384; e.v.px = .02; e.v.changed(~0u);
    const auto a = songFile("eins", 124, 160, 55), b = songFile("zwei", 128, 152, 82), c = songFile("drei", 120, 64, 65);
    auto drop = [&](std::initializer_list<juce::File> files, int track) { juce::StringArray l; for (const auto& f : files) l.add(f.getFullPathName()); const auto p = e.at(0, track + .5).toInt(); REQUIRE(e.v.isInterestedInFileDrag(l)); e.v.filesDropped(l, p.x, p.y); };
    auto close = [] { juce::ModalComponentManager::getInstance()->cancelAllModalComponents(); juce::PopupMenu::dismissAllActiveMenus(); Driver::pump(30); };
    const auto step = s.undoLabel(); drop({ a, b, c }, 1); REQUIRE(e.n() == 3);   // there at once, before the analysis
    CHECK_FALSE(e.clip(0).warp); CHECK(e.clip(1).t == doctest::Approx(e.clip(0).t + e.clip(0).d - 8 * bar).epsilon(.001));
    auto wait = [&](int n) { for (int i = 0; i < 2400 && !(e.n() >= n && e.clip(n - 1).warp); i++) Driver::pump(50); };
    wait(3); CHECK(juce::ModalComponentManager::getInstance()->getNumModalComponents() == 1); close();   // the offer to take over the tempo CHECK(s.undoLabel() == "Songs einfügen"_u);
    const auto x = e.clip(0), y = e.clip(1), z = e.clip(2);
    CHECK(x.warp); CHECK(y.warp); CHECK(z.warp); CHECK(x.track == 1); CHECK(y.track == 1); CHECK(z.track == 1); CHECK(x.group.empty());
    CHECK(x.d > 32 * bar); CHECK(y.d > 32 * bar); CHECK(std::abs(x.t + x.d - y.t - 8 * bar) <= bar);       // two long songs: mixed over 8 bars
    CHECK(z.t >= y.t + y.d - 1); CHECK(z.t < y.t + y.d + bar);                                                // the short one follows
    for (const auto& k : { x, y, z }) { const double at = std::ceil(k.t / bar) * bar - k.t, beat = tk::beatAt(s.p().songs.at(k.sample), e.v.sourceAt(k.uid, at)); CHECK(std::abs(beat / 4 - std::round(beat / 4)) < .01); }   // bar lines on bar lines
    s.undo(); CHECK(e.n() == 0); CHECK(s.undoLabel() == step); CHECK(s.p().songs.empty());
    // nearly equal lengths (1.4 s apart): nothing happens until the question is answered
    const auto d = songFile("vier", 124, 96, 55), f = songFile("fuenf", 128, 96, 82);
    drop({ d, f }, 0); CHECK(e.n() == 0); close(); CHECK(e.n() == 0);
    REQUIRE(run(e.v.dropMenu({ d, f }, 0, 0), "Als einzelne Songs")); REQUIRE(e.n() == 2);
    // touched before the analysis is done: the clips stay where the user put them, only the grids arrive
    s.edit("t", Playlist, [&](tk::Project& p) { p.clips[1].t += bar * 3; }); const auto moved = e.clip(1); for (int i = 0; i < 2400 && s.p().songs.size() < 2; i++) Driver::pump(50); CHECK(s.p().songs.size() == 2); CHECK(e.clip(1).t == moved.t); CHECK_FALSE(e.clip(1).warp); close(); s.undo(); CHECK(e.clip(0).group.empty()); CHECK(e.clip(1).t >= e.clip(0).t + e.clip(0).d - 1); s.undo(); CHECK(e.n() == 0);
    REQUIRE(run(e.v.dropMenu({ d, f }, 0, 0), "Als Stems eines Songs")); REQUIRE(e.n() == 2); CHECK(e.clip(0).t == e.clip(1).t); CHECK_FALSE(e.clip(0).group.empty()); s.undo(); close();
    // equal lengths are stems, as before
    const auto g = d.getSiblingFile("kopie-" + d.getFileName()); d.copyFileTo(g); drop({ d, g }, 0); close(); REQUIRE(e.n() == 2); CHECK(e.clip(0).t == e.clip(1).t); CHECK(e.clip(0).group == e.clip(1).group); CHECK_FALSE(e.clip(0).group.empty());
    for (const auto& q : { a, b, c, d, f, g }) q.deleteFile();
}

TEST_CASE("playlist: songs dropped together are crossfaded, the mix stays at the same loudness") {
    const SureGrids sure_; juce::ModalComponentManager::getInstance()->cancelAllModalComponents(); Driver::pump(30);
    Ed e(nullptr, 1400, 620); auto& s = e.s; const double bar = 384;
    auto file = [](const char* name, double bpm, int beats, float tone, uint32_t seed) {   // a steady noise bed (uncorrelated between songs) under a quiet kick
        tk::Audio a; a.sampleRate = 44100; const double spb = 60 / bpm; a.l.assign((size_t)(beats * spb * a.sampleRate), 0.f);
        for (auto& x : a.l) { seed = seed * 1664525u + 1013904223u; x = .12f * ((float)(seed >> 8) / 8388608.f - 1); }
        for (int b = 0; b < beats; b++) { const size_t at = (size_t)std::llround(b * spb * a.sampleRate); for (int i = 0; i < 3000 && at + (size_t)i < a.l.size(); i++) a.l[at + (size_t)i] += (b % 4 ? .18f : .26f) * (float)(std::sin(i * 6.283185307 * tone / 44100) * std::exp(-i / 700.0)); }
        a.r = a.l; auto f = juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile(name, ".wav"); tk::writeWav(utf8(f.getFullPathName()), a, 16); return f; };
    const auto a = file("laut-124", 124, 160, 55, 3), b = file("laut-128", 128, 152, 82, 91);
    const auto step = s.undoLabel(); const auto at = e.at(0, .5).toInt(); e.v.filesDropped({ a.getFullPathName(), b.getFullPathName() }, at.x, at.y);
    auto check = [&](const char* when) {
        CAPTURE(when); REQUIRE(e.n() == 2); const auto x = e.clip(0), y = e.clip(1); const double ov = x.t + x.d - y.t;
        CHECK(ov > 6 * bar); CHECK(x.fadeOut == doctest::Approx(ov)); CHECK(y.fadeIn == doctest::Approx(ov)); CHECK(x.fadeShape == 1); CHECK(y.fadeShape == 1); CHECK(x.fadeIn == 0); CHECK(y.fadeOut == 0); };
    check("placed"); for (int i = 0; i < 2400 && !(e.clip(0).warp && e.clip(1).warp); i++) Driver::pump(50); REQUIRE(e.clip(0).warp); REQUIRE(e.clip(1).warp); check("after the analysis");
    juce::ModalComponentManager::getInstance()->cancelAllModalComponents(); Driver::pump(30);
    const auto x = e.clip(0), y = e.clip(1); const double end = x.t + x.d; const auto out = render(e, end + 8 * bar); const double tempo = s.p().tempo;
    auto rms = [&](double from) { const size_t i0 = (size_t)(from / tk::kPPQ * 60 / tempo * out.sampleRate), i1 = (size_t)((from + bar) / tk::kPPQ * 60 / tempo * out.sampleRate); REQUIRE(i1 <= out.l.size()); double q = 0, peak = 0; for (size_t i = i0; i < i1; i++) { q += out.l[i] * out.l[i]; peak = std::max(peak, (double)std::abs(out.l[i])); } CHECK(peak < 1); return std::sqrt(q / (double)(i1 - i0)); };
    const double before = rms(y.t - 4 * bar), after = rms(end + 2 * bar); double worst = 0;
    for (double t = y.t; t + bar <= end + 1; t += bar) { CAPTURE(t); const double d = db(rms(t), before); worst = std::max(worst, std::abs(d)); CHECK(std::abs(d) < 1); }
    CHECK(std::abs(db(after, before)) < 1); MESSAGE("loudness through the overlap: within " << worst << " dB of the first song alone");
    s.undo(); CHECK(e.n() == 0); CHECK(s.undoLabel() == step); a.deleteFile(); b.deleteFile();
}

TEST_CASE("playlist: a doubtful beat grid is marked and opens the check") {
    Ed e(nullptr, 1200, 420); auto& s = e.s; e.v.zy = 2; e.v.changed(~0u); const auto smp = clicks(e, 100, 48); const auto a = e.add(tk::PClip::Audio, -1, smp, 0, 0);
    const auto hook = openSampleEditorHook; std::string opened; openSampleEditorHook = [&](Session&, const std::string& id, int64_t) { opened = id; };
    s.edit("g", Samples, [&](tk::Project& p) { p.songs[smp].gridSure = .5f; }); REQUIRE_FALSE(e.v.checkRect(a).isEmpty()); e.d.shot("check");
    e.d.click(e.v.checkRect(a).getCentre()); CHECK(opened == smp); CHECK(e.get(a).t == 0);
    s.edit("g", Samples, [&](tk::Project& p) { p.songs[smp].gridSure = .8f; }); CHECK(e.v.checkRect(a).isEmpty());
    openSampleEditorHook = hook;
}

TEST_CASE("playlist: screenshots") {
    for (auto [w, h, name] : { std::tuple<int, int, const char*> { 1440, 560, "wide" }, { 760, 480, "medium" }, { 360, 520, "narrow" } }) {
        Ed e("nachtfahrt", w, h); e.v.px = w > 1000 ? .06 : .09; e.s.setSong(true); e.v.changed(~0u); e.s.seek(1900); e.r.advance(.02); e.v.frame(e.s.tick(), false); e.d.shot(juce::String("playlist-") + name);
        if (w > 1000) { e.d.shot("playlist-wide-2x", 2); }
    }
    Ed e(nullptr, 1200, 520); const auto a = e.sample(16, "Song A"), b = e.sample(16, "Song B", .6f); e.v.zy = 2.2f; e.v.px = .3; e.v.changed(~0u);
    const auto x = e.add(tk::PClip::Audio, -1, a, 0, 0), y = e.add(tk::PClip::Audio, -1, b, 0, 384 * 3); e.s.edit("c", Playlist, [&](tk::Project& p) { ct::crossfade(p, { x }); ct::find(p, y)->gain = 1.6f; ct::find(p, x)->fadeIn = 192; });
    e.add(tk::PClip::Audio, -1, b, 1, 384); e.v.createAutomation("mx/0/eqL", 2, 0, 384 * 7); const auto id = e.s.p().autos[0].id; e.v.curveCommand({ id, 0, {} }, "s", [](ct::Points& q, double&) { q = { { 0, .5f, 0, false, false }, { 1152, .5f, .5f, false, false }, { 1536, .05f, 0, true, false }, { 1920, .7f, 0, false, true }, { 2688, .5f, 0, false, false } }; });
    e.v.addMarker(0, "Intro"); e.v.addMarker(384 * 3, "Übergang"_u); e.s.edit("l", Playlist, [](tk::Project& p) { p.loopOn = true; p.loopA = 1152; p.loopB = 1536; p.tracks[1].mute = true; p.tracks[0].color = "#62a5c4"; });
    e.v.selection = { y }; e.v.changed(Playlist); e.d.shot("playlist-transition");
}
