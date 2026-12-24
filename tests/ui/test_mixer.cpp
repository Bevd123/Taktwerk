#include "Driver.h"
#include "views/Mixer.h"
#include <chrono>
using namespace ui;
using mix::MixerView;
namespace {
struct MixRig : Rig {
    std::unique_ptr<View> view; MixerView* m; std::unique_ptr<Driver> d; juce::StringArray toasts; PluginRef opened;
    explicit MixRig(int w = 1440, int h = 400, const char* demo = "nachtfahrt") : Rig(demo) {
        s.toast = [this](const juce::String& t) { toasts.add(t); }; s.openPlugin = [this](const PluginRef& r) { opened = r; };
        view = makeMixer(s); m = dynamic_cast<MixerView*>(view.get()); REQUIRE(m); m->setSize(w, h); m->setVisible(true); d = std::make_unique<Driver>(*m);
    }
    const tk::PInsert& ins(int i) { return s.p().inserts[(size_t)i]; } int n() { return (int)s.p().inserts.size(); }
    juce::Point<float> at(juce::Component& c, float x, float y) { return m->getLocalPoint(&c, juce::Point<float>(x, y)); }
    juce::Point<float> centre(juce::Component& c) { return at(c, (float)c.getWidth() / 2, (float)c.getHeight() / 2); }
    juce::Component* named(juce::Component& c, const juce::String& title) { for (auto* x : c.getChildren()) { if (x->isVisible() && x->getTitle() == title) return x; if (auto* y = named(*x, title)) return y; } return nullptr; }
    juce::Component* tip(juce::Component& c, const juce::String& t) { for (auto* x : c.getChildren()) { if (auto* k = dynamic_cast<juce::SettableTooltipClient*>(x); k && x->isVisible() && k->getTooltip().startsWith(t)) return x; if (auto* y = tip(*x, t)) return y; } return nullptr; }
};
/** run the action of the first menu entry with this text, anywhere in the menu */
bool choose(const juce::PopupMenu& m, const juce::String& text, const juce::String& within = {}) {
    for (juce::PopupMenu::MenuItemIterator it(m); it.next();) {
        auto& i = it.getItem(); if (within.isNotEmpty()) { if (i.subMenu && i.text == within) return choose(*i.subMenu, text); if (i.subMenu && choose(*i.subMenu, text, within)) return true; continue; }
        if (i.text == text && i.action && i.isEnabled) { i.action(); return true; } if (i.subMenu && choose(*i.subMenu, text)) return true;
    }
    return false;
}
const auto kRight = juce::ModifierKeys(juce::ModifierKeys::rightButtonModifier);
}
TEST_CASE("mixer: strips, selection, fader, mute, solo, sends") {
    MixRig r; auto& s = r.s; auto& m = *r.m; auto& d = *r.d; CHECK(m.strips() == r.n()); d.shot("mixer-1440x400");
    auto& s2 = m.strip(2); d.click(r.at(s2, 30, 8)); CHECK(s.ui.insert == 2);
    // fader drag is one undo step, double click = default
    const float v0 = r.ins(2).vol; auto* fader = r.named(s2, "Lautstärke"_u); REQUIRE(fader); const auto c = r.centre(*fader); d.drag(c, c.translated(0, 40)); CHECK(r.ins(2).vol < v0 - .05f); s.undo(); CHECK(r.ins(2).vol == doctest::Approx(v0));
    // led: mute, right click: only this one
    auto* led = r.tip(s2, "Stumm"); REQUIRE(led); d.click(r.centre(*led)); CHECK(r.ins(2).mute); d.click(r.centre(*led)); CHECK_FALSE(r.ins(2).mute);
    mix::solo(s, 3); d.click(r.centre(*led), kRight); CHECK(r.ins(2).solo); CHECK_FALSE(r.ins(3).solo); auto* so = r.tip(s2, "Solo"); REQUIRE(so); d.click(r.centre(*so)); CHECK_FALSE(r.ins(2).solo);
    // send buttons of the other strips route the selected insert there, loops are refused
    mix::select(s, 2); auto* to3 = r.tip(m.strip(3), r.ins(2).sends.count(3) ? "Routing" : mix::insertName(s.p(), 0).substring(0, 0) + juce::String::fromUTF8(r.ins(2).name.c_str())); REQUIRE(to3);
    REQUIRE_FALSE(r.ins(2).sends.count(3)); d.click(r.centre(*to3)); CHECK(r.ins(2).sends.count(3) == 1); d.shot("mixer-send");
    mix::select(s, 3); const auto before = s.project(); r.toasts.clear(); auto* back = r.tip(m.strip(2), juce::String::fromUTF8(r.ins(3).name.c_str())); REQUIRE(back); d.click(r.centre(*back)); CHECK(s.project() == before); REQUIRE(r.toasts.size() == 1); CHECK(r.toasts[0].contains("Rückkopplung"_u));
    mix::select(s, 2); d.click(r.centre(*r.tip(m.strip(3), "Routing"))); CHECK_FALSE(r.ins(2).sends.count(3));
}
TEST_CASE("mixer: keyboard") {
    MixRig r(900, 400); auto& s = r.s; auto& m = *r.m; auto key = [&](int c) { return m.key(juce::KeyPress(c)); };
    mix::select(s, 1); CHECK(key(juce::KeyPress::rightKey)); CHECK(s.ui.insert == 2); key(juce::KeyPress::leftKey); key(juce::KeyPress::leftKey); key(juce::KeyPress::leftKey); CHECK(s.ui.insert == 0);
    for (int i = 0; i < 40; i++) key(juce::KeyPress::rightKey); CHECK(s.ui.insert == r.n() - 1); CHECK(m.scroller().getViewPositionX() > 0); CHECK(m.scroller().getViewArea().contains(m.strip(r.n() - 1).getBounds().getCentre()));
    mix::select(s, 2); key('M'); CHECK(r.ins(2).mute); key('S'); CHECK(r.ins(2).solo); s.undo(); s.undo(); CHECK_FALSE(r.ins(2).mute);
    mix::putFx(s, 2, 0, "delay", -1, false); key(juce::KeyPress::deleteKey); CHECK(r.ins(2).fx[0].type.empty()); s.undo(); CHECK(r.ins(2).fx[0].type == "delay");
    CHECK_FALSE(m.key(juce::KeyPress('S', juce::ModifierKeys::commandModifier, 0)));
}
TEST_CASE("mixer: effect slots, menus, drag and drop, automation follows") {
    MixRig r; auto& s = r.s; auto& m = *r.m; auto& pane = m.fxPane(); mix::select(s, 4); for (int k = 0; k < 8; k++) mix::removeSlot(s, 4, k);
    CHECK(choose(mix::slotMenu(s, 4, 0), "Delay")); CHECK(r.ins(4).fx[0].type == "delay"); CHECK(r.opened.fx == r.ins(4).fx[0].id);
    const auto& def = tk::Defs::get().effects.at("reverb"); CHECK(choose(mix::slotMenu(s, 4, 1), str(def.presets[2].name), "Hall")); CHECK(r.ins(4).fx[1].type == "reverb"); CHECK(r.ins(4).fx[1].params != def.defaults());
    CHECK(choose(mix::slotMenu(s, 4, 1), str(def.presets[0].name), "Presets"));
    CHECK(choose(mix::slotMenu(s, 4, 0), "Eingeschaltet")); CHECK_FALSE(r.ins(4).fx[0].on);
    // copy and paste: new id
    CHECK(choose(mix::slotMenu(s, 4, 0), "Kopieren")); mix::pasteSlot(s, 4, 5); CHECK(r.ins(4).fx[5].type == "delay"); CHECK(r.ins(4).fx[5].id != r.ins(4).fx[0].id);
    CHECK(choose(mix::slotMenu(s, 4, 0), "Nach unten")); CHECK(r.ins(4).fx[1].type == "delay"); CHECK(r.ins(4).fx[0].type == "reverb");
    // automation of a slot's mix follows it to another slot and another insert
    const auto id = r.ins(4).fx[1].id; int a = -1; s.edit("auto", Autos, [&](tk::Project& p) { a = tk::ops::addAuto(p, "mx/4/fx/" + id + "/~mix", 384); }); REQUIRE(a >= 0);
    mix::moveSlot(s, 4, 1, 4, 3, false); CHECK(s.p().autos[(size_t)a].addr.b == 3);
    pane.row(3).repaint(); auto* src = &pane.row(3); juce::DragAndDropTarget::SourceDetails det(dnd::make("fxslot", str(id)), src, {});
    auto* strip6 = dynamic_cast<juce::DragAndDropTarget*>(&m.strip(6)); REQUIRE(strip6); CHECK(strip6->isInterestedInDragSource(det)); for (int k = 0; k < 8; k++) mix::removeSlot(s, 6, k); strip6->itemDropped(det);
    CHECK(r.ins(6).fx[0].id == id); CHECK(s.p().autos[(size_t)a].target.rfind("mx/6/", 0) == 0); CHECK(s.p().autos[(size_t)a].addr.a == 6); CHECK(r.ins(4).fx[3].type.empty());
    // drop an effect on a slot (replaces) and a channel on a strip
    auto* row2 = dynamic_cast<juce::DragAndDropTarget*>(&pane.row(2)); mix::select(s, 4); row2->itemDropped({ dnd::make("effect", "filter", 1), src, {} }); CHECK(r.ins(4).fx[2].type == "filter");
    const auto ch = s.p().channels[0].id; strip6->itemDropped({ dnd::make("channel", str(ch)), src, {} }); CHECK(s.p().channels[0].insert == 6); CHECK_FALSE(row2->isInterestedInDragSource({ dnd::make("channel", str(ch)), src, {} }));
    // chain copy / paste, reset, rename, colour
    mix::select(s, 4); CHECK(choose(mix::stripMenu(s, 4, [] {}), "Effektkette kopieren")); CHECK(choose(mix::stripMenu(s, 7, [] {}), "Effektkette einfügen"_u)); CHECK(r.ins(7).fx[2].type == "filter"); CHECK(r.ins(7).fx[2].id != r.ins(4).fx[2].id);
    CHECK(choose(mix::stripMenu(s, 7, [] {}), "Alles zurücksetzen"_u)); CHECK(r.ins(7).fx[2].type.empty()); CHECK(r.ins(7).name == "Insert 7");
    mix::rename(s, 7, "  Deck B "); CHECK(r.ins(7).name == "Deck B"); mix::setColour(s, 7, "#62a5c4"); CHECK(r.ins(7).color == "#62a5c4");
    m.renameUi(7); Driver::pump(5);
    s.setValue("mx/7/vol", .3f); mix::reset(s, 7, false); CHECK(r.ins(7).vol == doctest::Approx(.8f));
    mix::select(s, 6); CHECK(choose(mix::stripMenu(s, 8, [] {}), "Nur diesen hören"_u)); CHECK(r.ins(8).solo); s.undo();
}
TEST_CASE("mixer: add, move and remove inserts keep references") {
    MixRig r; auto& s = r.s; auto& m = *r.m; const int n = r.n(); mix::addInsert(s); CHECK(r.n() == n + 1); CHECK(s.ui.insert == n); CHECK(m.strips() == n + 1); s.undo(); CHECK(m.strips() == n);
    const auto ch = s.p().channels[0].id; mix::routeChannel(s, ch, 3); const auto name = r.ins(3).name; int a = -1; s.edit("auto", Autos, [&](tk::Project& p) { a = tk::ops::addAuto(p, "mx/3/vol", 384); p.inserts[5].sends[3] = .5f; });
    mix::select(s, 3); CHECK(choose(mix::stripMenu(s, 3, [] {}), "Nach rechts verschieben")); CHECK(r.ins(4).name == name); CHECK(s.p().channels[0].insert == 4); CHECK(s.p().autos[(size_t)a].target == "mx/4/vol"); CHECK(s.p().autos[(size_t)a].addr.a == 4); CHECK(r.ins(5).sends.count(4) == 1); CHECK(s.ui.insert == 4);
    CHECK(choose(mix::stripMenu(s, 4, [] {}), "Insert entfernen")); CHECK(r.n() == n - 1); CHECK(m.strips() == n - 1); CHECK(s.p().channels[0].insert == 0); for (auto& x : s.p().autos) CHECK(x.addr.kind != tk::ParamAddr::None); s.undo(); CHECK(r.n() == n); CHECK(s.p().channels[0].insert == 4);
    while (r.n() < mix::kMaxInserts) mix::addInsert(s); r.toasts.clear(); mix::addInsert(s); CHECK(r.n() == mix::kMaxInserts); CHECK(r.toasts.size() == 1);
}
TEST_CASE("mixer: insert EQ graph and pane") {
    MixRig r(1440, 700); auto& s = r.s; auto& m = *r.m; auto& d = *r.d; mix::select(s, 2); auto& eq = m.fxPane().eqGraph(); const auto mid = r.at(eq, (float)eq.getWidth() * .55f, 42);
    d.drag(mid, mid.translated(0, -21)); CHECK(r.ins(2).eqM == doctest::Approx(10).epsilon(.05)); CHECK(s.undoLabel() == "Insert-EQ"); d.shot("mixer-eq-1440x700"); s.undo(); CHECK(r.ins(2).eqM == 0);
    s.setValue("mx/2/eqL", 6); d.doubleClick(r.at(eq, 10, 40)); CHECK(r.ins(2).eqL == 0);
    CHECK(mix::eqDb(0, 12, 0, 1200) == doctest::Approx(12).epsilon(.01)); CHECK(mix::eqDb(12, 0, 0, 30) == doctest::Approx(12).epsilon(.03)); CHECK(std::abs(mix::eqDb(0, 0, -12, 100)) < .1);
    mix::putFx(s, 2, 0, "comp", -1, false); mix::putFx(s, 2, 1, "delay", -1, false); mix::togglePower(s, 2, 1); s.edit("x", Mixer, [](tk::Project& p) { p.inserts[2].sends[3] = .6f; p.inserts[5].sends[2] = .5f; }); d.shot("mixer-pane-1440x700"); d.shot("mixer-pane-hidpi", 2);
}
TEST_CASE("mixer: meters, peak hold, clip light") {
    MixRig r; auto& s = r.s; auto& m = *r.m; s.setSong(true); s.play(); m.frame(0, true);
    for (int i = 0; i < 180; i++) { r.advance(1.0 / 60); juce::Thread::sleep(2); m.frame(s.tick(), true); }
    CHECK(m.level(0) > .01f); CHECK(m.held(0) >= m.level(0)); r.d->shot("mixer-playing");
    s.stop(); const float h = m.held(0); for (int i = 0; i < 40; i++) { r.advance(.1); juce::Thread::sleep(60); m.frame(0, false); } CHECK(m.level(0) < .02f); CHECK(m.held(0) < h * .8f);
    CHECK_FALSE(m.clipped(0)); s.setValue("mx/0/vol", 1.25f); s.setValue("mx/1/vol", 1.25f); for (int i = 1; i < r.n(); i++) s.setValue("mx/" + std::to_string(i) + "/vol", 1.25f);
    s.setValue("mx/0/eqL", 18); s.setValue("mx/0/eqM", 18); s.seek(0); s.play(); for (int i = 0; i < 120; i++) { r.advance(1.0 / 30); m.frame(s.tick(), true); }
    CHECK(m.clipped(0)); r.d->shot("mixer-clip"); s.stop(); m.resetPeaks(); CHECK_FALSE(m.clipped(0));
}
TEST_CASE("mixer: sizes") {
    for (auto [w, h] : { std::pair { 1600, 620 }, { 900, 330 }, { 560, 640 }, { 560, 300 }, { 360, 700 }, { 360, 240 } }) {
        MixRig r(w, h); mix::select(r.s, 2); r.d->shot("mixer-" + juce::String(w) + "x" + juce::String(h)); CHECK(r.m->scroller().getWidth() > 40);
        if (w < 600) { auto* head = r.m->header(); head->setSize(160, 24); auto* fx = r.named(*head, "Effekte und Routing zeigen"); REQUIRE(fx); static_cast<juce::Button*>(fx)->onClick(); r.d->shot("mixer-" + juce::String(w) + "x" + juce::String(h) + "-fx"); }
    }
}
TEST_CASE("mixer: 64 strips paint and scroll fast") {
    MixRig r(1600, 900); auto& s = r.s; auto& m = *r.m; while (r.n() < 64) mix::addInsert(s); mix::select(s, 1); for (int i = 1; i < 64; i++) if (i % 3 == 0) mix::putFx(s, i, -1, "delay", -1, false);
    mix::select(s, 1); m.reveal(1);
    auto ms = [](auto f, int n) { const auto t = std::chrono::steady_clock::now(); for (int i = 0; i < n; i++) f(i); return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count() / n; };
    juce::Image img(juce::Image::ARGB, 1600, 900, true); auto paint = [&] { juce::Graphics g(img); m.paintEntireComponent(g, false); };
    const double cold = ms([&](int) { m.dropPictures(); paint(); }, 10);
    paint(); const double full = ms([&](int) { paint(); }, 40);
    const double scroll = ms([&](int i) { m.scroller().setViewPosition((i * 97) % (63 * 68), 0); paint(); }, 120);
    s.setSong(true); s.play(); const double frame = ms([&](int) { r.advance(1.0 / 60); m.frame(s.tick(), true); paint(); }, 60); const double idle = ms([&](int) { m.frame(s.tick(), true); }, 500);
    const double sync = ms([&](int i) { s.setValue("mx/1/vol", .5f + (float)(i % 10) * .01f); }, 100);
    MESSAGE("paint 1600x900, 64 strips: full " << full << " ms, after dropping all pictures " << cold << " ms, scroll step " << scroll << " ms, frame+paint " << frame << " ms, frame " << idle << " ms, fader step " << sync << " ms");
    r.d->shot("mixer-64"); CHECK(full < 8); CHECK(cold < 60); CHECK(scroll < 10); CHECK(idle < 1); CHECK(sync < 6);
}
namespace {
/** drives a real popup menu with key events; `path` leads through sub menus */
void pickByKeys(const juce::PopupMenu& model, juce::StringArray path) {
    auto window = [] { auto& d = juce::Desktop::getInstance(); juce::Component* w = nullptr; for (int i = 0; i < d.getNumComponents(); i++) if (auto* c = d.getComponent(i); c->getName() == "menu" && c->isVisible()) w = c; return w; };
    // no pumping while the menu is open: without a window manager JUCE closes it at its next timer tick
    const juce::PopupMenu* m = &model; juce::Component* last = nullptr;
    for (int level = 0; level < path.size(); level++) {
        auto* w = window(); REQUIRE(w); REQUIRE(w != last); last = w; int steps = 0; const juce::PopupMenu* next = nullptr; bool found = false;
        for (juce::PopupMenu::MenuItemIterator it(*m); !found && it.next();) { auto& i = it.getItem(); const bool sub = i.subMenu && i.subMenu->getNumItems() > 0; if (i.isSeparator || i.isSectionHeader || !i.isEnabled || (i.itemID == 0 && !sub)) continue; steps++; if (i.text == path[level]) { found = true; next = i.subMenu.get(); } }
        REQUIRE(found); if (level) steps--; /* a sub menu opened by key already highlights its first entry */ for (int k = 0; k < steps; k++) { w->keyPressed(juce::KeyPress(juce::KeyPress::downKey)); }
        if (level + 1 < path.size()) { w->keyPressed(juce::KeyPress(juce::KeyPress::rightKey)); m = next; } else { w->keyPressed(juce::KeyPress(juce::KeyPress::returnKey)); Driver::pump(60); }
    }
}
bool hasAuto(Session& s, const std::string& target) { for (auto& a : s.p().autos) if (a.target == target) return true; return false; }
double tone(const std::vector<float>& x, double hz) { double re = 0, im = 0; for (size_t k = 0; k < x.size(); k++) { const double w = juce::MathConstants<double>::twoPi * hz * (double)k / 44100; re += x[k] * std::cos(w); im += x[k] * std::sin(w); } return 2 * std::sqrt(re * re + im * im) / (double)x.size(); }
/** two decks: a 220 Hz clip on insert 1, a 1 kHz clip on insert 2 */
void decks(Session& s) {
    s.open(tk::Project::empty());
    s.edit("Decks", Whole, [](tk::Project& p) {
        const double hz[2] = { 220, 1000 }; tk::ops::growTracks(p, 2);
        for (int d = 0; d < 2; d++) { auto m = std::make_shared<tk::Sample>(); m->id = "sine" + std::to_string(d); m->name = d ? "Song B" : "Song A"; m->sampleRate = 44100; m->ch[0].resize(44100 * 30); for (size_t k = 0; k < m->ch[0].size(); k++) m->ch[0][k] = .25f * (float)std::sin(juce::MathConstants<double>::twoPi * hz[d] * (double)k / 44100);
            tk::PClip c {}; c.type = tk::PClip::Audio; c.ref = -1; c.sample = tk::ops::addSample(p, m); c.track = d; c.d = 96 * 4 * 12; c.gain = c.rate = 1; c.insert = d + 1; c.uid = tk::newUid(); p.clips.push_back(c); }
    });
    s.setSong(true);
}
}
TEST_CASE("mixer: crossfader fades A into B, insert volumes stay untouched") {
    MixRig r(1200, 420, nullptr); auto& s = r.s; auto& m = *r.m; auto& d = *r.d; decks(s); auto& x = m.crossfader(); REQUIRE(x.isVisible());
    // side buttons: none -> A -> B -> none, one undo step each
    auto* a = r.tip(m.strip(1), "Crossfader"); auto* b = r.tip(m.strip(2), "Crossfader"); REQUIRE(a); REQUIRE(b);
    d.click(r.centre(*a)); CHECK(r.ins(1).xside == 1); d.click(r.centre(*a)); CHECK(r.ins(1).xside == 2); d.click(r.centre(*a)); CHECK(r.ins(1).xside == 0); s.undo(); CHECK(r.ins(1).xside == 2); s.undo(); CHECK(r.ins(1).xside == 1);
    d.click(r.centre(*b)); d.click(r.centre(*b)); CHECK(r.ins(2).xside == 2);
    const float v1 = r.ins(1).vol, v2 = r.ins(2).vol;
    auto level = [&] { r.advance(.4); std::vector<float> all, l(512), rr(512); for (int i = 0; i < 40; i++) { s.engine()->process(l.data(), rr.data(), 512); all.insert(all.end(), l.begin(), l.end()); } return std::pair { tone(all, 220), tone(all, 1000) }; };
    s.play(); const auto mid = level(); CHECK(mid.first > .05); CHECK(mid.second > .05);
    const auto c = r.centre(x); d.drag(c, r.at(x, 0, (float)x.getHeight() / 2)); CHECK(s.p().xfade == 0); const auto onlyA = level(); CHECK(onlyA.first > mid.first * 1.3); CHECK(onlyA.second < .002);
    d.drag(r.at(x, 90, 17), r.at(x, (float)x.getWidth(), 17)); CHECK(s.p().xfade == 1); const auto onlyB = level(); CHECK(onlyB.second > mid.second * 1.3); CHECK(onlyB.first < .002);
    CHECK(r.ins(1).vol == v1); CHECK(r.ins(2).vol == v2); CHECK(s.undoLabel().contains("Crossfader"));
    d.doubleClick(c); CHECK(s.p().xfade == .5f);
    d.drag(c, c.translated(5, 0)); CHECK(s.p().xfade == .5f); /* detent */ d.drag(c, c.translated(120, 0)); CHECK(s.p().xfade > .55f);
    s.stop(); s.setValue("xfade", .25f); d.shot("mixer-crossfader");
}
TEST_CASE("mixer: menus and rename with real events, switch automation, spectrum") {
    MixRig r(1200, 420, nullptr); auto& s = r.s; auto& m = *r.m; auto& d = *r.d; decks(s); s.openView = [](const juce::String&) {}; m.addToDesktop(0); m.setVisible(true);
    mix::select(s, 3); d.press(r.at(m.strip(1), 30, 8), kRight); pickByKeys(mix::stripMenu(s, 1, [] {}), { "Stumm" }); CHECK(r.ins(1).mute); mix::mute(s, 1);
    d.press(r.at(m.strip(1), 30, 8), kRight); pickByKeys(mix::stripMenu(s, 1, [] {}), { "Stumm automatisieren", "Automation-Clip erstellen" }); CHECK(hasAuto(s, "mx/1/on"));
    d.press(r.at(m.strip(3), 30, 8), kRight); const auto model = mix::stripMenu(s, 3, [] {}); pickByKeys(model, { "Effekt hinzufügen"_u, "Raum", "Delay", "Standard" }); CHECK(r.ins(3).fx[0].type == "delay");
    auto& pane = m.fxPane(); d.press(r.at(pane.row(0), 100, 12), kRight); pickByKeys(mix::slotMenu(s, 3, 0), { "An/Aus automatisieren", "Automation-Clip erstellen" }); CHECK(hasAuto(s, mix::fxOnPath(3, r.ins(3).fx[0].id)));
    d.press(r.centre(m.crossfader()), kRight); pickByKeys(m.crossfader().menu(), { "Automation-Clip erstellen" }); CHECK(hasAuto(s, "xfade"));
    // rename: double click, type, return; escape keeps the old name
    auto editor = [&](juce::Component& c) -> juce::TextEditor* { for (auto* k : c.getChildren()) if (auto* t = dynamic_cast<juce::TextEditor*>(k)) return t; return nullptr; };
    d.doubleClick(r.at(m.strip(2), 30, 30)); auto* e = editor(m.strip(2)); REQUIRE(e); e->selectAll(); e->insertTextAtCaret("Deck B"); e->keyPressed(juce::KeyPress(juce::KeyPress::returnKey)); Driver::pump(60); CHECK(r.ins(2).name == "Deck B"); CHECK(editor(m.strip(2)) == nullptr);
    d.doubleClick(r.at(m.strip(2), 30, 30)); e = editor(m.strip(2)); REQUIRE(e); e->selectAll(); e->insertTextAtCaret("nein"); e->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)); Driver::pump(60); CHECK(r.ins(2).name == "Deck B");
    // automated mute shows on the led while the song plays; the spectrum follows the selected insert
    mix::select(s, 2); s.play(); for (int i = 0; i < 60; i++) { r.advance(1.0 / 60); juce::Thread::sleep(3); m.frame(s.tick(), true); }
    CHECK(pane.spectrumDb(1000) > -50); CHECK(pane.spectrumDb(1000) > pane.spectrumDb(100) + 25); d.shot("mixer-spectrum");
    s.stop(); const float was = pane.spectrumDb(1000); for (int i = 0; i < 30; i++) { r.advance(.05); juce::Thread::sleep(30); m.frame(0, false); } CHECK(pane.spectrumDb(1000) < was - 20);
    m.removeFromDesktop();
}
TEST_CASE("mixer: short height hides the crossfader behind a toggle") {
    MixRig r(1000, 300); CHECK_FALSE(r.m->crossfader().isVisible()); auto* head = r.m->header(); head->setSize(240, 24); auto* ab = r.named(*head, "Crossfader zeigen"); REQUIRE(ab); CHECK(ab->isVisible()); static_cast<juce::Button*>(ab)->onClick(); CHECK(r.m->crossfader().isVisible()); r.d->shot("mixer-1000x300-ab");
}
TEST_CASE("mixer: an open name field is dropped when the inserts change") {
    MixRig r(1200, 420, nullptr); auto& s = r.s; auto& m = *r.m; mix::rename(s, 4, "Vier"); m.renameUi(3);
    auto editor = [&]() -> juce::TextEditor* { for (auto* k : m.strip(3).getChildren()) if (auto* t = dynamic_cast<juce::TextEditor*>(k)) return t; return nullptr; };
    auto* e = editor(); REQUIRE(e); e->selectAll(); e->insertTextAtCaret("Drei"); mix::removeInsert(s, 2); CHECK(editor() == nullptr); Driver::pump(60);
    CHECK(r.ins(3).name == "Vier"); for (int i = 0; i < r.n(); i++) CHECK(r.ins(i).name != "Drei");
}
TEST_CASE("mixer: low windows keep a usable fader") {
    MixRig r(399, 132);   // what a 640x420 window leaves for the mixer
    for (auto [w, h] : { std::pair { 399, 132 }, { 640, 420 }, { 640, 200 }, { 500, 170 }, { 500, 150 }, { 400, 116 } }) {
        r.m->setSize(w, h); mix::select(r.s, 1); auto* f = r.named(r.m->strip(2), "Lautst\xc3\xa4rke"_u); REQUIRE(f); CHECK(f->getHeight() >= 56); CHECK(f->getBottom() <= r.m->strip(2).getHeight()); r.d->shot("mixer-low-" + juce::String(w) + "x" + juce::String(h));
    }
}
