// The real piano roll driven with synthetic mouse and key events; the project is checked afterwards.
#include <array>
#include <cstdio>
#include "Driver.h"
#include "MainView.h"
#include "views/PianoRoll.h"
using namespace ui;
namespace {
using M = juce::ModifierKeys;
const M kLeft = M::leftButtonModifier, kRight = M::rightButtonModifier, kCtrl = M::leftButtonModifier | M::commandModifier, kShift = M::leftButtonModifier | M::shiftModifier, kAlt = M::leftButtonModifier | M::altModifier;
struct Roll {
    Rig r { nullptr }; std::unique_ptr<PianoRoll> v; std::unique_ptr<Driver> d;
    explicit Roll(int w = 1100, int h = 640, const char* demo = nullptr) {
        if (demo) REQUIRE(r.s.openFile(juce::File(str(tk::assetsDir())).getChildFile("demos/" + juce::String(demo) + ".json")));
        else r.s.edit("Test", Whole, [](tk::Project& p) { const auto& t = tk::Defs::get().instruments.begin()->first; while (p.channels.size() < 2) tk::ops::addChannel(p, t); p.channels[0].name = "Lead"; p.channels[1].name = "Kick"; });
        v = std::make_unique<PianoRoll>(r.s); v->setSize(w, h); d = std::make_unique<Driver>(*v);
    }
    Session& s() { return r.s; }
    juce::Point<float> at(double t, int k) { return { v->canvas().getX() + v->X(t), v->canvas().getY() + v->Y(k) + (float)v->v.zy / 2 }; }
    juce::Point<float> ruler(double t) { return { v->canvas().getX() + v->X(t), v->canvas().getY() + 10.f }; }
    void set(std::vector<std::array<double, 3>> list) {
        r.s.edit("set", Notes, [&](tk::Project& p) { auto& l = p.patterns[0].notes[0]; l.clear(); for (auto& a : list) { tk::PNote n {}; n.t = a[0]; n.d = a[1]; n.key = (float)a[2]; n.vel = .8f; n.uid = tk::newUid(); l.push_back(n); } std::stable_sort(l.begin(), l.end(), [](auto& x, auto& y) { return x.t < y.t; }); });
        v->v.sel.clear(); v->centre(false);
    }
    std::vector<std::array<int, 3>> list(int ch = 0) { std::vector<std::array<int, 3>> a; const auto& l = r.s.p().patterns[(size_t)r.s.curPattern()].notes[(size_t)ch]; CHECK(std::is_sorted(l.begin(), l.end(), [](auto& x, auto& y) { return x.t < y.t; })); for (auto& n : l) a.push_back({ (int)n.t, (int)n.d, (int)n.key }); std::sort(a.begin(), a.end()); return a; }
    const std::vector<tk::PNote>& notes() { return v->notes(); }
    void key(int code, M m = {}, juce::juce_wchar ch = 0) { const juce::KeyPress k(code, m, ch); if (!v->keyPressed(k)) v->key(k); Driver::pump(); }
};
using L = std::vector<std::array<int, 3>>;
}

TEST_CASE("pianoroll: add, move, resize, delete, undo") {
    Roll q; q.d->click(q.at(100, 62)); CHECK(q.list() == L { { 96, 48, 62 } }); CHECK(q.s().undoLabel() == "Note setzen");
    q.d->press(q.at(110, 62)); CHECK(q.v->litKeys().test(62)); q.d->moveTo(q.at(160, 65)); CHECK(q.v->litKeys().test(65)); q.d->release(q.at(160, 65)); CHECK(q.v->litKeys().none()); CHECK(q.list() == L { { 144, 48, 65 } }); CHECK(q.s().undoLabel() == "Note verschieben");
    const auto e = q.at(192, 65); q.d->drag({ e.x - 3, e.y }, { q.at(288, 65).x - 3, e.y }); CHECK(q.list() == L { { 144, 144, 65 } }); CHECK(q.s().undoLabel() == juce::String::fromUTF8("Notenlänge ändern"));
    q.s().undo(); CHECK(q.list() == L { { 144, 48, 65 } });
    q.d->click(q.at(150, 65), kRight); CHECK(q.list().empty()); q.s().undo(); q.s().undo(); q.s().undo(); CHECK(q.list().empty());
    // a drag that ends where it started leaves no undo entry
    q.set({ { 0, 48, 60 } }); const auto label = q.s().undoLabel(); q.d->press(q.at(5, 60)); q.d->moveTo(q.at(200, 62)); q.d->moveTo(q.at(5, 60)); q.d->release(q.at(5, 60)); CHECK(q.list() == L { { 0, 48, 60 } }); CHECK(q.s().undoLabel() == label);
    // escape abandons the drag
    q.d->press(q.at(5, 60)); q.d->moveTo(q.at(300, 64)); q.key(juce::KeyPress::escapeKey); q.d->release(q.at(300, 64)); CHECK(q.list() == L { { 0, 48, 60 } });
}
TEST_CASE("pianoroll: marquee, clipboard, duplicate, arrows, delete key") {
    Roll q; q.set({ { 0, 24, 60 }, { 24, 24, 64 }, { 192, 24, 67 } });
    q.d->drag(q.at(60, 69), q.at(2, 58), kCtrl); CHECK(q.v->v.sel.size() == 2);
    q.key('C', M::commandModifier); q.key('V', M::commandModifier); CHECK(q.list() == L { { 0, 24, 60 }, { 24, 24, 64 }, { 48, 24, 60 }, { 72, 24, 64 }, { 192, 24, 67 } });
    q.key(juce::KeyPress::upKey); q.key(juce::KeyPress::downKey, M::commandModifier); q.key(juce::KeyPress::rightKey);
    auto l = q.list(); CHECK(l[2] == std::array<int, 3> { 72, 24, 49 }); CHECK(l[3] == std::array<int, 3> { 96, 24, 53 });
    q.key(juce::KeyPress::rightKey, M::shiftModifier); CHECK(q.list()[2][1] == 48);
    q.key(juce::KeyPress::deleteKey); CHECK(q.list().size() == 3);
    q.key('A', M::commandModifier); q.key('B', M::commandModifier); CHECK(q.list().size() == 6); CHECK(q.list().back()[0] == 576);
    q.key('X', M::commandModifier); CHECK(q.list().size() == 3); q.key('V', M::commandModifier); CHECK(q.list().size() == 6);
}
TEST_CASE("pianoroll: shift clones, alt ignores snap, a group stays inside the bounds") {
    Roll q; q.set({ { 48, 48, 60 } }); q.d->drag(q.at(60, 60), q.at(156, 62), kShift); CHECK(q.list() == L { { 48, 48, 60 }, { 144, 48, 62 } }); CHECK(q.s().undoLabel() == "Noten klonen");
    q.d->drag(q.at(60, 60), q.at(71, 60), kAlt); const int t = q.list()[0][0] - 48; CHECK(t >= 9); CHECK(t <= 13);
    q.key('A', M::commandModifier); q.d->drag(q.at(170, 62), q.at(-90, 62)); CHECK(q.list()[0][0] == 0);
}
TEST_CASE("pianoroll: every tool") {
    Roll q; q.v->v.len = 24;
    q.key('B'); CHECK(q.v->v.tool == PianoRoll::Paint); q.d->drag(q.at(5, 60), q.at(180, 60)); std::vector<int> t; for (auto& a : q.list()) t.push_back(a[0]); CHECK(t == std::vector<int> { 0, 24, 48, 72, 96, 120, 144, 168 }); CHECK(q.s().undoLabel() == "Noten malen");
    q.key('D'); q.d->drag(q.at(5, 60), q.at(60, 60)); CHECK(q.list().size() == 5);
    q.key('T'); q.d->drag(q.at(80, 60), q.at(100, 60)); CHECK(std::count_if(q.notes().begin(), q.notes().end(), [](auto& n) { return n.mute; }) == 2);
    q.set({ { 0, 96, 60 }, { 0, 96, 62 }, { 0, 96, 64 } }); q.key('C'); q.d->drag(q.at(48, 63), q.at(48, 60)); CHECK(q.list().size() == 5); CHECK(q.s().undoLabel() == "Noten schneiden");
    q.key('E'); q.d->drag(q.at(200, 66), q.at(2, 63)); CHECK(q.v->v.sel.size() == 1);
    const double z = q.v->v.zx; q.key('Z'); q.d->drag(q.at(0, 66), q.at(96, 60)); CHECK(q.v->v.zx > z * 3);
    q.v->fit(true); q.key('Y'); q.d->press(q.at(2, 62)); CHECK(q.v->litKeys().any()); q.d->moveTo(q.at(60, 62)); q.d->release(q.at(60, 62)); CHECK(q.v->litKeys().none());
    q.key('P'); CHECK(q.v->v.tool == PianoRoll::Draw); CHECK(q.list().size() == 5);
}
TEST_CASE("pianoroll: event lane draw, line, splitter, property") {
    Roll q; std::vector<std::array<double, 3>> l; for (int i = 0; i < 8; i++) l.push_back({ i * 48.0, 24, 60 }); q.set(l);
    auto y = [&](float f) { return q.v->canvas().getY() + q.v->gridBottom() + PianoRoll::kSplit + 4 + ((float)q.v->laneHeight() - 10) * (1 - f); };
    auto x = [&](double t) { return q.at(t, 60).x; };
    q.d->drag({ x(0), y(.1f) }, { x(336), y(.95f) }, kRight); std::vector<float> vel; for (auto& n : q.notes()) vel.push_back(n.vel);
    CHECK(vel[0] < .2f); CHECK(vel[7] > .85f); CHECK(std::is_sorted(vel.begin(), vel.end())); CHECK(q.s().undoLabel() == "Velocity zeichnen");
    q.d->click({ x(96), y(.5f) }); CHECK(q.notes()[2].vel == doctest::Approx(.5).epsilon(.12));
    q.v->v.prop = PianoRoll::LanePan; q.v->redraw(); q.d->click({ x(0), y(1) }); CHECK(q.notes()[0].pan > .9f);
    q.v->v.prop = PianoRoll::LaneFine; q.v->redraw(); q.d->drag({ x(0), y(1) }, { x(100), y(1) }); CHECK(q.notes()[1].fine > 80);
    const double l0 = q.v->laneHeight(); const juce::Point<float> split(300, q.v->canvas().getY() + q.v->gridBottom() + 3); q.d->drag(split, split.translated(0, -60)); CHECK(q.v->laneHeight() > l0 + 50);
}
TEST_CASE("pianoroll: chord stamp, scale lock, slide, step flag") {
    Roll q; q.v->v.chord = "min7"; q.v->syncBar(); q.d->click(q.at(2, 60)); L got = q.list(); REQUIRE(got.size() == 4); CHECK((got[0][2] == 60 && got[1][2] == 63 && got[2][2] == 67 && got[3][2] == 70)); CHECK(q.s().undoLabel() == "Akkord setzen");
    q.set({}); q.v->v.chord.clear(); q.v->v.scale = "major"; q.v->v.lock = true; q.v->syncBar(); q.d->click(q.at(192, 66)); REQUIRE(q.notes().size() == 1); CHECK(q.notes()[0].key == 65);
    q.key('A', M::commandModifier); q.key('S'); CHECK(q.notes()[0].slide);
    q.v->v.scale.clear(); q.v->v.lock = false;
    q.s().edit("steps", Notes, [](tk::Project& p) { p.patterns[0].notes[0].clear(); for (int i = 0; i < 4; i++) { tk::PNote n {}; n.t = i * 96; n.d = 24; n.key = 60; n.vel = .8f; n.step = true; n.uid = tk::newUid(); p.patterns[0].notes[0].push_back(n); } }); q.v->centre(true);
    q.d->drag(q.at(5, 60), q.at(5, 63)); int steps = 0; for (auto& n : q.notes()) { steps += n.step; if (n.key == 63) { CHECK(!n.step); CHECK(n.d == 24); } } CHECK(steps == 3);
}
TEST_CASE("pianoroll: properties dialog") {
    Roll q; q.set({ { 0, 96, 60 } }); q.d->doubleClick(q.at(30, 60)); REQUIRE(q.v->propsOpen()); auto* dlg = q.v->propsDialog();
    std::vector<juce::TextEditor*> ed; juce::ToggleButton* muteBox = nullptr; for (auto* c : dlg->getChildren()) { if (auto* t = dynamic_cast<juce::TextEditor*>(c)) ed.push_back(t); if (auto* b = dynamic_cast<juce::ToggleButton*>(c)) if (b->getButtonText() == "Stumm") muteBox = b; }
    REQUIRE(ed.size() == 3); ed[0]->setText("D5", false); ed[1]->setText("1:03:00", false); muteBox->setToggleState(true, juce::dontSendNotification); q.d->shot("pr-props");
    q.v->closeProps(1); const auto& n = q.notes()[0]; CHECK(n.t == 48); CHECK(n.key == 62); CHECK(n.mute); CHECK(q.s().undoLabel() == "Noteneigenschaften");
    q.v->openProps(n.uid); q.v->closeProps(2); CHECK(q.list().empty());
}
TEST_CASE("pianoroll: tool panel previews live, cancel restores, apply is one undo step") {
    Roll q; q.set({ { 0, 192, 60 }, { 0, 192, 64 }, { 0, 192, 67 } }); const auto before = q.s().undoLabel();
    q.key('A', M::altModifier); REQUIRE(q.v->toolOpen()); CHECK(q.list().size() == 8);
    q.key(juce::KeyPress::escapeKey); CHECK(!q.v->toolOpen()); CHECK(q.list().size() == 3); CHECK(q.s().undoLabel() == before);
    q.key('A', M::altModifier); q.v->setToolValue("rate", 12); CHECK(q.list().size() == 16); q.d->shot("pr-arp"); q.key(juce::KeyPress::returnKey); CHECK(q.list().size() == 16); CHECK(q.s().undoLabel() == "Arpeggieren"); q.s().undo(); CHECK(q.list().size() == 3);
    q.key('A', M::altModifier); q.key('Z', M::commandModifier); CHECK(!q.v->toolOpen()); CHECK(q.list().size() == 3);
    for (int k : { 'Q', 'R', 'S', 'F', 'U', 'L', 'K', 'O', 'W' }) { q.key(k, M::altModifier); CHECK_MESSAGE(q.v->toolOpen(), (char)k); q.key(juce::KeyPress::escapeKey); CHECK(q.list().size() == 3); }
    for (auto& id : PianoRoll::toolIds()) { q.v->openTool(id); CHECK_MESSAGE(q.v->toolOpen(), id); q.v->closeTool(false); CHECK_MESSAGE(q.list().size() == 3, id); }
    for (const char* id : { "glue", "flipH", "flipV", "invUp", "invDown" }) { q.v->quick(id); CHECK(!q.notes().empty()); }
}
TEST_CASE("pianoroll: generators") {
    Roll q; q.key('E', M::altModifier); const auto a = q.list(); CHECK(a.size() > 3); q.v->setToolValue("seed", 99); CHECK(q.list() != a); q.d->shot("pr-generator"); q.key(juce::KeyPress::returnKey); CHECK(!q.v->toolOpen()); CHECK(q.s().undoLabel() == "Melodie erzeugen");
    q.s().edit("kit", Channels, [](tk::Project& p) { const int c = tk::ops::addChannel(p, tk::Defs::get().instruments.begin()->first); p.channels[(size_t)c].name = "Hat"; });
    q.v->openTool("drums"); q.v->setToolValue("target", 1); CHECK(q.list(1).size() >= 2); CHECK(q.list(2).size() >= 2); q.v->closeTool(false); CHECK(q.list(1).empty()); CHECK(q.list(2).empty());
}
TEST_CASE("pianoroll: ruler seeks, right drag selects time, wheel zooms, keys play, length marker") {
    Roll q; q.set({ { 0, 24, 60 }, { 96, 24, 60 }, { 240, 24, 60 } });
    q.d->click(q.ruler(96)); CHECK(q.v->headTick() == doctest::Approx(96)); q.r.advance(.05); q.v->frame(q.s().tick(), false); CHECK(q.s().tick() == doctest::Approx(96).epsilon(.05));
    q.d->drag(q.ruler(90).translated(-5, 0), q.ruler(260), kRight); CHECK(q.v->v.sel.size() == 2); CHECK(q.v->v.hasTime);
    const double z = q.v->v.zx; const auto a = q.at(96, 60); q.d->wheel(a, .2f, M::commandModifier); CHECK(q.v->v.zx > z); CHECK(std::abs(q.at(96, 60).x - a.x) < 2);
    const double zy = q.v->v.zy; q.d->wheel({ 20, a.y }, .2f, M::commandModifier); CHECK(q.v->v.zy > zy);
    q.d->press({ 20, q.at(0, 60).y }); CHECK(q.v->litKeys().test(60)); q.d->release({ 20, q.at(0, 60).y }); CHECK(q.v->litKeys().none());
    q.v->v.zx = .9; q.v->v.sx = 0; q.v->redraw(); const auto m = q.ruler(384).translated(-4, 0); q.d->drag(m, q.ruler(768).translated(-4, 0)); CHECK(q.s().p().patterns[0].len == 768); CHECK(q.s().undoLabel() == juce::String::fromUTF8("Pattern-Länge"));
    q.d->doubleClick(q.ruler(768).translated(-4, 0)); CHECK(q.s().p().patterns[0].len == 0);
    // song mode: the playhead is local to the pattern's clip
    q.s().edit("clip", Playlist, [](tk::Project& p) { tk::PClip c {}; c.type = tk::PClip::Pattern; c.ref = 0; c.t = 768; c.d = 768; c.gain = c.rate = 1; c.uid = tk::newUid(); p.clips.push_back(c); });
    q.s().setSong(true); q.v->frame(768 + 100, false); CHECK(q.v->headTick() == doctest::Approx(100)); q.v->frame(10, false); CHECK(!q.v->headTick()); CHECK(!q.v->playhead().isVisible());
    // playing: sounding keys light up and the view follows
    q.s().setSong(false); q.v->v.zx = 6; q.v->v.sx = 0; q.v->redraw(); q.v->frame(250, true); CHECK(q.v->litKeys().test(60)); CHECK(q.v->v.sx > 1000);
}
TEST_CASE("pianoroll: minimap scrolls and zooms, narrow widths") {
    Roll q; q.set({ { 0, 24, 60 }, { 3000, 24, 72 } }); auto& mini = q.v->minimap(); const float y = (float)mini.getY() + 8;
    q.d->click({ (float)mini.getWidth() * .7f, y }); CHECK(q.v->v.sx > 0);
    const double z = q.v->v.zx; const float right = (float)((q.v->v.sx + q.v->rightEdge() - q.v->keyWidth()) / z / (3024 + 4 * 384) * mini.getWidth()); q.d->drag({ right - 2, y }, { right + 150, y }); CHECK(q.v->v.zx < z);
    for (int w : { 360, 520, 800 }) { q.v->setSize(w, 420); CHECK(q.v->canvas().getHeight() > 200); for (auto* c : q.v->getChildren()) if (c->isVisible() && dynamic_cast<Btn*>(c)) CHECK_MESSAGE(c->getRight() <= w, w); }
}
TEST_CASE("pianoroll: screenshots") {
    for (auto [w, h] : { std::pair { 1200, 640 }, { 760, 520 }, { 360, 640 } }) {
        Roll q(w, h, "nachtfahrt"); auto& s = q.s(); for (auto& p : s.p().patterns) if (p.name == "Lead") s.ui.pattern = p.id; for (auto& c : s.p().channels) if (c.name == "Lead") s.ui.channel = c.id; s.uiChanged(); q.v->fit(false);
        q.d->shot("pr-" + juce::String(w));
        if (w == 1200) {
            q.v->v.scale = "minor"; q.v->v.root = 9; q.v->syncBar(); q.v->v.zx = 2.2; q.v->v.zy = 20; q.v->bound(); q.v->centre(true); q.v->redraw(); int i = 0; for (auto& n : q.notes()) if (i++ % 3 == 1 && i < 12) q.v->v.sel.insert(n.uid); q.v->redraw(); q.v->frame(200, true); q.d->hover(q.at(300, 70)); q.d->shot("pr-zoomed"); q.d->shot("pr-zoomed-2x", 2);
            q.v->v.prop = PianoRoll::LanePan; q.v->openTool("strum"); q.d->shot("pr-strum"); q.v->closeTool(false);
        }
        if (w == 360) { q.v->openTool("chords"); q.d->shot("pr-360-tool"); q.v->closeTool(false); q.v->openProps(q.notes()[0].uid); q.d->shot("pr-360-props"); }
    }
    Rig r; MainView m(r.s); m.setSize(1440, 860); m.open("pianoroll"); for (auto& p : r.s.p().patterns) if (p.name == "Arp") r.s.ui.pattern = p.id; for (auto& c : r.s.p().channels) if (c.name == "Arp") r.s.ui.channel = c.id; r.s.uiChanged(); m.frame(); Driver d(m); d.shot("pr-shell");
}
TEST_CASE("pianoroll: 5000 notes stay fluid") {
    Roll q(1600, 900); std::vector<std::array<double, 3>> l; for (int i = 0; i < 5000; i++) l.push_back({ i * 12.0, 20, 36.0 + i * 7 % 60 }); q.set(l);
    juce::Image img(juce::Image::RGB, 1600, q.v->canvas().getHeight(), true, juce::SoftwareImageType());
    auto time = [&](const char* what) {
        auto& c = q.v->canvas(); double best = 1e9, sum = 0; const int N = 40;
        for (int i = 0; i < N; i++) { q.v->v.sx = i; juce::Graphics g(img); const auto t = juce::Time::getMillisecondCounterHiRes(); c.paintEntireComponent(g, false); const double ms = juce::Time::getMillisecondCounterHiRes() - t; best = std::min(best, ms); sum += ms; }
        std::printf("      paint %s: avg %.2f ms, best %.2f ms\n", what, sum / N, best); return sum / N;
    };
    q.v->v.zx = .03; q.v->v.zy = 7; q.v->bound(); CHECK(time("all 5000 notes visible") < 40);
    q.v->selectAll(); CHECK(time("all 5000 selected") < 40); q.v->selectNone();
    q.v->v.zx = 1; q.v->v.zy = 18; q.v->bound(); q.v->centre(true); CHECK(time("normal zoom") < 25);
    auto whole = [&](const char* what) {
        juce::Image im(juce::Image::RGB, 1600, 900, true, juce::SoftwareImageType()); double sum = 0; const int N = 40;
        for (int i = 0; i < N; i++) { q.v->v.sx = i; q.v->canvas().repaint(); q.v->minimap().repaint(); juce::Graphics g(im); const auto t = juce::Time::getMillisecondCounterHiRes(); q.v->paintEntireComponent(g, false); sum += juce::Time::getMillisecondCounterHiRes() - t; }
        std::printf("      whole view, %s: %.2f ms\n", what, sum / N); return sum / N;
    };
    q.v->v.zx = .9; q.v->v.zy = 17; q.v->bound(); q.v->centre(true); CHECK(whole("default zoom") < 30);
    q.v->v.zx = .03; q.v->v.zy = 7; q.v->bound(); CHECK(whole("all visible") < 40);
    q.v->v.zx = 1; q.v->v.zy = 18; q.v->bound(); q.v->centre(true);
    double t0 = juce::Time::getMillisecondCounterHiRes(); for (int i = 0; i < 2000; i++) q.v->frame(i * 7.0, true); std::printf("      frame(): %.3f ms\n", (juce::Time::getMillisecondCounterHiRes() - t0) / 2000);
    q.v->v.sx = 0; q.v->v.sy = (127 - 36) * q.v->v.zy - 300; q.v->bound(); q.v->redraw(); t0 = juce::Time::getMillisecondCounterHiRes(); q.d->press(q.at(q.notes()[0].t + 3, (int)q.notes()[0].key)); for (int i = 1; i <= 40; i++) q.d->moveTo(q.at(q.notes()[0].t + 3 + i * 24, 40)); q.d->release(q.at(500, 40)); std::printf("      drag step among 5000: %.2f ms\n", (juce::Time::getMillisecondCounterHiRes() - t0) / 40);
}
TEST_CASE("pianoroll: an open preview is committed before any other edit") {
    Roll q; q.set({ { 0, 48, 60 } }); q.v->openTool("transpose"); q.v->setToolValue("by", 2); CHECK(q.list() == L { { 0, 48, 62 } });
    q.d->click(q.at(192, 65)); CHECK(!q.v->toolOpen()); CHECK(q.list() == L { { 0, 48, 62 }, { 192, 48, 65 } });
    q.v->setToolValue("by", 5); q.v->closeTool(false); CHECK(q.list() == L { { 0, 48, 62 }, { 192, 48, 65 } });
    q.s().undo(); CHECK(q.list() == L { { 0, 48, 62 } }); q.s().undo(); CHECK(q.list() == L { { 0, 48, 60 } });
    // a keyboard edit and an edit from somewhere else in the app
    q.v->openTool("transpose"); q.v->setToolValue("by", 2); q.key('B', M::commandModifier); CHECK(!q.v->toolOpen()); CHECK(q.list().size() == 2);
    q.v->openTool("transpose"); q.v->setToolValue("by", 1); const auto preview = q.list(); q.s().edit("Fremd", Channels, [](tk::Project& p) { p.channels[1].name = "X"; }); CHECK(!q.v->toolOpen()); CHECK(q.list() == preview); CHECK(q.s().p().channels[1].name == "X");
    q.s().undo(); CHECK(q.list() == preview); CHECK(q.s().p().channels[1].name != "X");
}
TEST_CASE("pianoroll: nothing changed means no undo step, and redo survives") {
    Roll q; q.set({ { 0, 96, 60 }, { 192, 96, 64 } }); q.s().edit("Weg", Channels, [](tk::Project& p) { p.channels[1].name = "Y"; }); q.s().undo();
    const auto undo = q.s().undoLabel(), redo = q.s().redoLabel(); REQUIRE(redo == "Weg"); const L start = q.list();
    auto check = [&](const char* what) { CHECK_MESSAGE(q.s().undoLabel() == undo, what); CHECK_MESSAGE(q.s().redoLabel() == redo, what); CHECK_MESSAGE(q.list() == start, what); CHECK_MESSAGE(q.s().p().patterns[0].len == 0, what); };
    const auto e = q.at(96, 60).translated(-3, 0); q.d->click(e); check("click on the edge");
    q.d->press(e); q.d->moveTo(e.translated(2, 6)); q.d->release(e.translated(2, 6)); check("edge wobble");
    q.d->press(e); q.d->moveTo(e.translated(120, 0)); q.d->moveTo(e); q.d->release(e); CHECK(q.s().undoLabel() == undo); CHECK(q.list() == start);
    // a real change and back clears redo in the session at most once: set it up again
    q.s().edit("Weg", Channels, [](tk::Project& p) { p.channels[1].name = "Y"; }); q.s().undo();
    const float ly = q.v->canvas().getY() + q.v->gridBottom() + PianoRoll::kSplit + 30; q.d->drag({ q.at(120, 60).x + 40, ly }, { q.at(170, 60).x, ly + 10 }); check("lane over empty area");
    const auto m = q.ruler(384).translated(-4, 0); q.d->click(m); check("click on the length marker");
    q.v->openTool("transpose"); q.v->closeTool(true); check("apply without change");
    q.d->click(q.at(30, 60), kShift); check("shift click"); CHECK(q.v->v.sel.count(q.notes()[0].uid) <= 1);
    q.d->press(q.at(30, 60), kShift); q.d->moveTo(q.at(300, 62)); CHECK(q.list().size() == 3); q.d->moveTo(q.at(30, 60)); q.d->release(q.at(30, 60)); CHECK(q.list() == start); CHECK(q.s().undoLabel() == undo);
    q.d->press(m); q.d->moveTo(q.ruler(768).translated(-4, 0)); q.d->moveTo(m); q.d->release(m); CHECK(q.s().undoLabel() == undo); CHECK(q.s().p().patterns[0].len == 0);
    q.d->drag(q.at(30, 60), q.at(126, 60), kShift); CHECK(q.list().size() == 3); CHECK(q.s().undoLabel() == "Noten klonen");
}
