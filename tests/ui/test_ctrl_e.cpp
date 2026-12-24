// Independent check of team E (piano roll, channel rack, plug-in windows), end to end with synthetic mouse and key events.
#include <chrono>
#include <cstdio>
#include <set>
#include "Driver.h"
#include "MainView.h"
#include "logic/NoteTools.h"
#include "plugins/FxViews.h"
#include "plugins/PluginView.h"
#include "tk/dsp.h"
#include "views/PianoRoll.h"
#include "views/RackView.h"
using namespace ui;
using namespace ui::plug;
using rack::RackView;
namespace {
using juce::Point;
const auto kLeft = juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier), kRight = juce::ModifierKeys(juce::ModifierKeys::rightButtonModifier);
double ms(std::function<void()> f) { const auto a = std::chrono::steady_clock::now(); f(); return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count(); }
template <class T> void collect(juce::Component& c, std::vector<T*>& out) { if (auto* t = dynamic_cast<T*>(&c)) out.push_back(t); for (auto* k : c.getChildren()) collect(*k, out); }
template <class T> std::vector<T*> all(juce::Component& c) { std::vector<T*> v; collect(c, v); return v; }
/** snapshots remembered with their text: nothing may ever change behind a pointer */
std::vector<std::pair<tk::ProjectPtr, std::string>> kept;
void keep(Session& s) { kept.emplace_back(s.project(), s.p().save()); }
bool intact() { for (auto& [p, t] : kept) if (p->save() != t) return false; return true; }
bool sorted(const tk::Project& p) { for (auto& q : p.patterns) for (auto& l : q.notes) for (size_t i = 1; i < l.size(); i++) if (l[i].t < l[i - 1].t) return false; return true; }
/** f must be exactly one undo step (or none). returns true if the project changed */
bool oneStep(Session& s, const char* what, const std::function<void()>& f) {
    const auto before = s.project(); const auto label = s.undoLabel(); f(); const auto after = s.project();
    if (before == after) { INFO(what); CHECK(s.undoLabel() == label); return false; }
    if (before->save() == after->save()) MESSAGE("EMPTY undo step: " << std::string(what) << " (label " << s.undoLabel().toStdString() << ")");
    INFO(what, " label=", s.undoLabel().toStdString()); s.undo(); CHECK(s.project() == before); CHECK(s.undoLabel() == label); s.redo(); CHECK(s.project() == after); CHECK(sorted(s.p())); return true;
}
juce::Component* modal() { Driver::pump(30); return juce::Component::getCurrentlyModalComponent(); }
/** drives an open popup menu with the keyboard */
bool popup(int downs, bool enter = true) {
    auto* m = juce::Component::getCurrentlyModalComponent(); /* no pumping first: JUCE closes menus of a process in the background at its next timer tick */ if (!m) m = modal(); if (!m) return false; for (int i = 0; i < downs; i++) m->keyPressed(juce::KeyPress(juce::KeyPress::downKey)); m->keyPressed(juce::KeyPress(enter ? juce::KeyPress::returnKey : juce::KeyPress::escapeKey)); Driver::pump(60); return true;
}
tk::Audio render(Session& s, int pattern = 0, double sr = 44100, double tail = 1) { tk::RenderOptions o; o.pattern = pattern; o.sampleRate = sr; o.tail = tail; return tk::renderOffline(s.project(), o); }
float peak(const tk::Audio& a, double from, double to) { float m = 0; for (int i = std::max(0, (int)(from * a.sampleRate)); i < std::min((int)a.l.size(), (int)(to * a.sampleRate)); i++) m = std::max(m, std::abs(a.l[(size_t)i])); return m; }
double goertzel(const tk::Audio& a, double from, double to, double f) { double re = 0, im = 0; const int i0 = (int)(from * a.sampleRate), i1 = std::min((int)a.l.size(), (int)(to * a.sampleRate)); for (int i = i0; i < i1; i++) { const double w = .5 - .5 * std::cos(2 * M_PI * (i - i0) / (i1 - i0)), p = 2 * M_PI * f * i / a.sampleRate; re += a.l[(size_t)i] * w * std::cos(p); im += a.l[(size_t)i] * w * std::sin(p); } return std::hypot(re, im); }
/** the strongest key 24..100 in a window */
int heardKey(const tk::Audio& a, double from, double to) { int best = -1; double bv = 1e-3; for (int k = 24; k <= 100; k++) { const double v = goertzel(a, from, to, 440 * std::pow(2.0, (k - 69) / 12.0)); if (v > bv) { bv = v; best = k; } } return best; }
int onsets(const tk::Audio& a, float th) { int n = 0; const int H = (int)(a.sampleRate * .005); float prev = 0; int last = -100000; for (int i = 0; i + H < (int)a.l.size(); i += H) { float m = 0; for (int k = i; k < i + H; k++) m = std::max(m, std::abs(a.l[(size_t)k])); if (m > th && prev < th * .5f && i - last > a.sampleRate * .08) { n++; last = i; } prev = m; } return n; }

struct Roll {
    Session& s; std::unique_ptr<View> owner; PianoRoll* r; std::unique_ptr<Driver> d;
    Roll(Session& x, int w = 1100, int h = 620) : s(x), owner(makePianoRoll(x)) { r = dynamic_cast<PianoRoll*>(owner.get()); r->setSize(w, h); d = std::make_unique<Driver>(*r); }
    Point<float> at(double t, int key) { return { r->X(t) + (float)r->canvas().getX(), r->Y(key) + (float)r->v.zy * .5f + (float)r->canvas().getY() }; }
    bool press(const juce::String& text) { for (auto* b : all<juce::Button>(*r)) if (b->getButtonText() == text && b->isShowing() == r->isShowing()) { auto c = r->getLocalPoint(b, b->getLocalBounds().getCentre()).toFloat(); CHECK(r->getComponentAt(c) == b); b->triggerClick(); Driver::pump(60); return true; } return false; }
    const std::vector<tk::PNote>& n() { return r->notes(); }
};
struct Rk {
    Session& s; std::unique_ptr<View> owner; RackView* v; std::unique_ptr<Driver> d;
    Rk(Session& x, int w = 900, int h = 420) : s(x), owner(makeRack(x)) { v = dynamic_cast<RackView*>(owner.get()); v->setSize(w, h); d = std::make_unique<Driver>(*v); }
    Point<float> step(int c, int i) { return { (float)v->labelWidth() + ((float)i + .5f) * v->stepWidth() - v->scrollX(), (float)v->rowBounds(c).getCentreY() }; }
    Point<float> name(int c) { return { (float)v->labelWidth() - 80, (float)v->rowBounds(c).getCentreY() }; }
};
struct Fresh { Rig r { nullptr }; std::vector<juce::String> toasts; std::vector<std::string> views; Fresh() { r.s.toast = [this](const juce::String& t) { toasts.push_back(t); }; r.s.openView = [this](const juce::String& v) { views.push_back(utf8(v)); }; r.s.setSong(false); } Session& s() { return r.s; } };
std::string addCh(Session& s, const std::string& type) { std::string id; s.edit("Kanal", Channels, [&](tk::Project& p) { id = p.channels[(size_t)tk::ops::addChannel(p, type)].id; }); return id; }
void selectCh(Session& s, const std::string& id) { s.ui.channel = id; s.uiChanged(); }
struct Host : juce::Component {
    std::unique_ptr<View> v; PluginView* p;
    explicit Host(std::unique_ptr<View> x) : v(std::move(x)), p(dynamic_cast<PluginView*>(v.get())) { addAndMakeVisible(*v); addAndMakeVisible(*v->header()); fit(); }
    void fit() { setSize(v->getWidth(), v->getHeight() + 28); v->setBounds(0, 28, v->getWidth(), v->getHeight()); v->header()->setBounds(std::min(170, getWidth() / 3), 2, getWidth() - std::min(170, getWidth() / 3) - 26, 24); }
    void paint(juce::Graphics& g) override { g.fillAll(col::panel); g.setColour(col::panel2); g.fillRect(0, 0, getWidth(), 28); g.setColour(col::ink); g.setFont(font(13, true)); g.drawText(v->getName(), 10, 0, std::min(160, getWidth() / 3 - 10), 28, juce::Justification::centredLeft, true); }
};
juce::Viewport* port(PluginView& v) { for (auto* c : v.getChildren()) if (auto* p = dynamic_cast<juce::Viewport*>(c)) return p; return nullptr; }
/** scrolls c into view and says whether a click on its centre would reach it */
bool reachable(PluginView& v, juce::Component& c) {
    auto* vp = port(v); if (vp && vp->getViewedComponent() && vp->getViewedComponent()->isParentOf(&c)) { const int y = vp->getViewedComponent()->getLocalPoint(&c, c.getLocalBounds().getCentre()).y; vp->setViewPosition(0, std::max(0, y - vp->getHeight() / 2)); }
    auto* hit = v.getComponentAt(v.getLocalPoint(&c, c.getLocalBounds().getCentre())); return hit == &c || (hit && c.isParentOf(hit));
}
}

/* ================= end to end ================= */
TEST_CASE("ctrl-e: beat in the rack, melody with every tool, undo, save, reload, render") {
    Fresh f; auto& s = f.s(); const auto kick = addCh(s, "drumsynth"), lead = addCh(s, "triosc");
    s.edit("sine", Channels, [&](tk::Project& p) { auto& c = p.channels[1]; const auto& d = *s.instrument("triosc"); for (auto [id, v] : { std::pair<const char*, float> { "w1", 0 }, { "vol1", .8f }, { "vol2", 0 }, { "vol3", 0 }, { "a", .001f }, { "r", .02f }, { "s", 1 }, { "fType", 5 } }) if (d.index(id) >= 0) c.params[(size_t)d.index(id)] = v; });
    Rk rk(s); keep(s);
    for (int i : { 0, 4, 8, 12 }) CHECK(oneStep(s, "rack step click", [&] { rk.d->click(rk.step(0, i)); }));
    CHECK(s.p().patterns[0].notes[0].size() == 4);
    CHECK(oneStep(s, "rack paint drag", [&] { rk.d->drag(rk.step(0, 1), rk.step(0, 3)); })); CHECK(s.p().patterns[0].notes[0].size() == 7);
    CHECK(oneStep(s, "rack right drag delete", [&] { rk.d->drag(rk.step(0, 1), rk.step(0, 3), kRight); })); CHECK(s.p().patterns[0].notes[0].size() == 4);
    { const auto before = s.project(); rk.d->click(rk.step(0, 2), kRight); if (before != s.project()) MESSAGE("DEFECT phantom undo: right click on an empty step creates entry '" << s.undoLabel().toStdString() << "'"); CHECK(before == s.project()); }
    { rk.d->click(rk.step(0, 5)); s.undo(); const auto redoBefore = s.redoLabel(); rk.d->click(rk.step(0, 2), kRight); CHECK(s.redoLabel() == redoBefore); if (s.redoLabel() != redoBefore) MESSAGE("DEFECT right click on empty step destroys redo: was '" << redoBefore.toStdString() << "' now '" << s.redoLabel().toStdString() << "'"); }
    CHECK(s.p().patterns[0].notes[0].size() == 4);
    auto beat = render(s); MESSAGE("beat: peak " << peak(beat, 0, 2) << " onsets " << onsets(beat, peak(beat, 0, 2) * .3f));
    CHECK(onsets(beat, peak(beat, 0, 2) * .3f) == 4);
    s.edit("mute kick", Channels, [&](tk::Project& p) { p.channels[0].mute = true; });

    selectCh(s, lead); Roll pr(s); auto& r = *pr.r; keep(s);
    r.v.zx = 1.6; r.v.zy = 20; r.redraw(); r.centre(true);
    auto view = [&] { r.v.zx = .9; r.v.zy = 18; r.v.sx = 0; r.v.sy = (127 - 66 + .5) * r.v.zy - (r.gridBottom() - 24) / 2; r.bound(); r.redraw(); }; view();
    auto y = [&](int k) { return pr.at(0, k).y; }; REQUIRE(y(72) > r.canvas().getY() + 24); REQUIRE(y(60) < r.canvas().getY() + r.gridBottom());
    // Draw
    r.setTool(PianoRoll::Draw); r.v.len = 48;
    for (auto [t, k] : { std::pair<int, int> { 0, 60 }, { 96, 64 }, { 192, 67 }, { 288, 72 } }) CHECK(oneStep(s, "draw click", [&] { pr.d->click(pr.at(t + 2, k)); }));
    REQUIRE(pr.n().size() == 4); CHECK(pr.n()[1].t == 96); CHECK(pr.n()[1].key == 64); CHECK_FALSE(pr.n()[0].step);
    CHECK(oneStep(s, "draw drag sets position", [&] { pr.d->drag(pr.at(50, 62), pr.at(50 + 24, 65)); })); CHECK(pr.n().size() == 5);
    CHECK(oneStep(s, "shift-draw resize", [&] { pr.d->drag(pr.at(340, 62), pr.at(380, 62), juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::shiftModifier)); }));
    const auto six = s.project();
    CHECK(oneStep(s, "move note", [&] { pr.d->drag(pr.at(100, 64), pr.at(124, 66)); }));
    CHECK_FALSE(oneStep(s, "move away and back", [&] { pr.d->press(pr.at(124 + 4, 66)); pr.d->moveTo(pr.at(200, 70)); pr.d->moveTo(pr.at(124 + 4, 66)); pr.d->release(pr.at(124 + 4, 66)); }));
    CHECK(oneStep(s, "resize right edge", [&] { pr.d->drag(pr.at(168 - 1, 66), pr.at(216, 66)); }));
    oneStep(s, "resize away and back", [&] { const auto e = pr.at(216 - 1, 66); pr.d->press(e); pr.d->moveTo(e + Point<float>(80, 0)); pr.d->moveTo(e); pr.d->release(e); });
    { const auto before = s.project(); const auto p = pr.at(4, 60); CHECK_FALSE(oneStep(s, "click on a note without moving", [&] { pr.d->click(p); })); CHECK(s.project() == before); }
    { const size_t n0 = pr.n().size(); const bool ch = oneStep(s, "shift click without drag", [&] { pr.d->click(pr.at(4, 60), juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::shiftModifier)); }); if (pr.n().size() > n0) { MESSAGE("NOTE shift+click without drag leaves " << pr.n().size() - n0 << " invisible duplicate(s) on top (web does the same)"); s.undo(); } (void)ch; }
    // cancel a running drag with escape and ctrl+z
    { const auto before = s.project(); pr.d->press(pr.at(4, 60)); pr.d->moveTo(pr.at(80, 70)); r.key(juce::KeyPress(juce::KeyPress::escapeKey)); CHECK(s.project() == before); pr.d->release(pr.at(80, 70)); CHECK(s.project() == before); }
    // Paint
    s.ui.snap = 24; r.setTool(PianoRoll::Paint); r.v.len = 24;
    { const size_t n0 = pr.n().size(); CHECK(oneStep(s, "paint drag", [&] { pr.d->drag(pr.at(400, 71), pr.at(500, 71)); })); CHECK(pr.n().size() == n0 + 5); }
    CHECK_FALSE(oneStep(s, "paint over itself", [&] { pr.d->drag(pr.at(402, 71), pr.at(470, 71), juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::shiftModifier)); })) ;
    view(); // Mute
    r.setTool(PianoRoll::Mute); CHECK(oneStep(s, "mute drag", [&] { pr.d->drag(pr.at(404, 71), pr.at(470, 71)); })); CHECK(std::count_if(pr.n().begin(), pr.n().end(), [](auto& n) { return n.mute; }) == 4);
    CHECK_FALSE(oneStep(s, "mute tool on empty", [&] { pr.d->drag(pr.at(600, 62), pr.at(650, 62)); }));
    view(); // Erase
    r.setTool(PianoRoll::Erase); { const size_t n0 = pr.n().size(); CHECK(oneStep(s, "erase drag", [&] { pr.d->drag(pr.at(404, 71), pr.at(510, 71)); })); CHECK(pr.n().size() == n0 - 5); }
    CHECK_FALSE(oneStep(s, "erase on empty", [&] { pr.d->drag(pr.at(600, 62), pr.at(650, 62)); }));
    view(); // Slice
    r.setTool(PianoRoll::Slice); { const size_t n0 = pr.n().size(); CHECK(oneStep(s, "slice vertical", [&] { pr.d->drag(pr.at(24, 58), pr.at(24, 62)); })); CHECK(pr.n().size() == n0 + 1); }
    CHECK_FALSE(oneStep(s, "slice beside", [&] { pr.d->drag(pr.at(600, 58), pr.at(600, 62)); }));
    view(); // Select
    r.setTool(PianoRoll::Select);
    CHECK_FALSE(oneStep(s, "marquee", [&] { pr.d->drag(pr.at(0, 75), pr.at(380, 57)); })); CHECK(r.v.sel.size() >= 5);
    CHECK(oneStep(s, "move selection", [&] { pr.d->drag(pr.at(4, 60), pr.at(4 + 24, 60)); }));
    s.undo();
    CHECK(oneStep(s, "key nudge", [&] { r.key(juce::KeyPress(juce::KeyPress::upKey)); })); s.undo();
    CHECK(oneStep(s, "ctrl+b duplicate", [&] { r.key(juce::KeyPress('B', juce::ModifierKeys::ctrlModifier, 0)); })); s.undo();
    r.selectAll(); CHECK(oneStep(s, "delete key", [&] { r.key(juce::KeyPress(juce::KeyPress::deleteKey)); })); s.undo();
    r.key(juce::KeyPress('A', juce::ModifierKeys::ctrlModifier, 0)); r.key(juce::KeyPress('C', juce::ModifierKeys::ctrlModifier, 0));
    CHECK(oneStep(s, "ctrl+v", [&] { r.key(juce::KeyPress('V', juce::ModifierKeys::ctrlModifier, 0)); })); s.undo();
    // Zoom, Listen: the project stays
    r.selectNone(); r.setTool(PianoRoll::Zoom); { const double zx = r.v.zx; CHECK_FALSE(oneStep(s, "zoom drag", [&] { pr.d->drag(pr.at(0, 72), pr.at(200, 60)); })); CHECK(r.v.zx != zx); }
    view();
    r.setTool(PianoRoll::Listen); CHECK_FALSE(oneStep(s, "listen", [&] { pr.d->drag(pr.at(0, 65), pr.at(300, 65)); }));
    view(); // event lane
    r.setTool(PianoRoll::Draw);
    { const float ly = (float)r.canvas().getY() + r.gridBottom() + PianoRoll::kSplit + (float)r.laneHeight() * .5f; CHECK(oneStep(s, "velocity drag", [&] { pr.d->drag({ pr.at(0, 60).x, ly }, { pr.at(300, 60).x, ly }); }));
      oneStep(s, "velocity drag in empty area", [&] { pr.d->drag({ pr.at(600, 60).x, ly }, { pr.at(650, 60).x, ly }); });
      oneStep(s, "velocity line in empty area", [&] { pr.d->drag({ pr.at(600, 60).x, ly }, { pr.at(650, 60).x, ly + 10 }, kRight); }); }
    view(); // ruler: length marker
    { const auto ry = (float)r.canvas().getY() + 10; const double len = r.patLen(); CHECK(oneStep(s, "length drag", [&] { pr.d->drag({ pr.at(len, 60).x - 3, ry }, { pr.at(len + 384, 60).x - 3, ry }); })); CHECK(r.patLen() == len + 384); s.undo();
      oneStep(s, "length away and back", [&] { pr.d->press({ pr.at(len, 60).x - 3, ry }); pr.d->moveTo({ pr.at(len + 384, 60).x, ry }); pr.d->moveTo({ pr.at(len, 60).x - 3, ry }); pr.d->release({ pr.at(len, 60).x - 3, ry }); }); }
    view(); // properties dialog
    { r.selectNone(); r.setTool(PianoRoll::Draw); const auto n = pr.n()[0]; pr.d->doubleClick(pr.at(n.t + 4, (int)n.key)); CHECK(r.propsOpen()); if (r.propsOpen()) { const auto before = s.project(); CHECK(pr.press("Abbrechen")); CHECK(s.project() == before); CHECK_FALSE(r.propsOpen()); } }
    keep(s);

    // every note tool: preview, cancel, apply
    r.selectNone(); const auto melody = s.project();
    for (auto& id : PianoRoll::toolIds()) {
        INFO("tool ", id); const auto before = s.project(); const auto label = s.undoLabel();
        r.openTool(id); REQUIRE(r.toolOpen()); CHECK(s.undoLabel() == label); CHECK(sorted(s.p()));
        CHECK(pr.press("Abbrechen")); CHECK_FALSE(r.toolOpen()); CHECK(s.project() == before); CHECK(s.undoLabel() == label);
        r.openTool(id); CHECK(pr.press(juce::String::fromUTF8("Übernehmen"))); CHECK_FALSE(r.toolOpen()); CHECK(sorted(s.p()));
        if (s.project() != before) { if (s.p().save() == before->save()) MESSAGE("note tool " << id << " with defaults: undo step without any change"); CHECK(s.undoLabel() != label); s.undo(); CHECK(s.project() == before); CHECK(s.undoLabel() == label); }
    }
    CHECK(s.project() == melody);
    // Escape and Ctrl+Z cancel a preview
    r.openTool("transpose"); r.setToolValue("by", 3); r.key(juce::KeyPress(juce::KeyPress::escapeKey)); CHECK(s.project() == melody);
    r.openTool("transpose"); r.setToolValue("by", 3); CHECK(r.keyPressed(juce::KeyPress('Z', juce::ModifierKeys::ctrlModifier, 0))); CHECK(s.project() == melody);
    CHECK(intact());

    // ---- editing while a preview is open
    { const auto t0 = s.project(); const size_t n0 = pr.n().size(); r.openTool("transpose"); r.setToolValue("by", 2); r.setTool(PianoRoll::Draw);
      pr.d->click(pr.at(600, 62)); const size_t n1 = pr.n().size(); CHECK(n1 == n0 + 1);
      r.setToolValue("by", 3); if (pr.n().size() < n1) MESSAGE("DEFECT note drawn while a tool preview is open is deleted by the next slider move (" << n1 << " -> " << pr.n().size() << ")");
      pr.press("Abbrechen"); if (pr.n().size() != n1) MESSAGE("DEFECT cancel of the preview leaves " << pr.n().size() << " notes, user had " << n1 << " (the separately drawn note is " << (pr.n().size() == n0 ? "lost" : "?") << "; its undo entry remains: '" << s.undoLabel().toStdString() << "')");
      while (s.project() != t0 && s.undoLabel().isNotEmpty()) { s.undo(); if (s.undoLabel() == "Kanal") break; if (s.p().save() == t0->save()) break; }
      s.open(melody); selectCh(s, lead); }
    { const auto t0 = s.project(); const size_t n0 = s.p().patterns[0].notes[1].size(); s.edit("marker", Channels, [](tk::Project& p) { p.title = "x"; }); const auto base = s.project(); r.openTool("transpose"); r.setToolValue("by", 2); r.setTool(PianoRoll::Draw); pr.d->click(pr.at(600, 62)); pr.press(juce::String::fromUTF8("Übernehmen"));
      s.undo(); const size_t a = s.p().patterns[0].notes[1].size(); s.undo(); const size_t b = s.p().patterns[0].notes[1].size(); const bool wrong = b != n0 || s.project() != base;
      if (wrong) MESSAGE("DEFECT undo order after apply: 1st undo -> " << a << " notes, 2nd undo -> " << b << " notes (expected " << n0 << " and the state before the tool)"); (void)t0; s.open(melody); selectCh(s, lead); }
    // ---- the preview stays alive when the view is hidden and another view edits
    { r.openTool("transpose"); r.setToolValue("by", 2); r.setVisible(false); if (r.toolOpen()) MESSAGE("NOTE: tool preview stays open (uncommitted) when the piano roll is hidden"); r.setVisible(true);
      rk.d->click(rk.step(0, 2)); const size_t k = s.p().patterns[0].notes[0].size(); r.closeTool(false); if (s.p().patterns[0].notes[0].size() != k) MESSAGE("DEFECT cancelling the piano roll preview also reverts a step set in the rack afterwards (" << k << " -> " << s.p().patterns[0].notes[0].size() << ")"); s.open(melody); selectCh(s, lead); }
    // ---- step flags: rack <-> piano roll
    { s.edit("unmute", Channels, [](tk::Project& p) { p.channels[0].mute = false; }); selectCh(s, kick); r.setTool(PianoRoll::Draw); r.v.zx = 1.6; r.v.sx = 0; r.centre(true); r.redraw();
      CHECK(nt::isStepList(pr.n())); pr.d->drag(pr.at(4, 60), pr.at(4, 62)); CHECK_FALSE(nt::isStepList(pr.n())); s.undo(); CHECK(nt::isStepList(pr.n()));
      selectCh(s, lead); const size_t n0 = pr.n().size(); rk.v->toggleStep(lead, 0); MESSAGE("toggleStep(0) on a melody channel: " << n0 << " -> " << pr.n().size() << " notes"); s.undo(); }
    s.open(melody); selectCh(s, lead);

    // ---- render the melody, then save, reload, render again
    const auto notes = s.p().patterns[0].notes[1]; const double spt = 60.0 / s.p().tempo / 96;
    auto a = render(s); int wrong = 0, checked = 0;
    for (auto& n : notes) { bool overlapped = false; for (auto& m : notes) if (m.uid != n.uid && !m.mute && m.t < n.t + n.d && m.t + m.d > n.t) overlapped = true; if (overlapped || n.mute) continue; checked++; const int k = heardKey(a, n.t * spt + .01, (n.t + n.d) * spt - .01); if (k != (int)n.key) { wrong++; MESSAGE("note key " << n.key << " at " << n.t << " heard " << k); } }
    MESSAGE("melody: " << notes.size() << " notes, " << checked << " pitches checked, wrong " << wrong << ", peak " << peak(a, 0, 3)); CHECK(wrong == 0); CHECK(peak(a, 0, 3) > .05f);
    s.edit("unmute", Channels, [](tk::Project& p) { p.channels[0].mute = false; });
    const auto file = juce::File::createTempFile(".json"); const auto full = render(s); CHECK(s.saveFile(file)); REQUIRE(s.openFile(file)); CHECK_FALSE(s.dirty()); const auto again = render(s);
    CHECK(full.l.size() == again.l.size()); float diff = 0; for (size_t i = 0; i < std::min(full.l.size(), again.l.size()); i++) diff = std::max(diff, std::abs(full.l[i] - again.l[i])); MESSAGE("save/reload render difference " << diff); CHECK(diff < 1e-3f);
    bool uids = true; std::set<int64_t> seen; for (auto& l : s.p().patterns[0].notes) for (auto& n : l) uids &= n.uid != 0 && seen.insert(n.uid).second; CHECK(uids); CHECK(intact());
    file.deleteFile();
}

/* ================= menus, dialogs, automation by right click ================= */
TEST_CASE("ctrl-e: popup menus, rename dialogs, automation by right click") {
    Fresh f; auto& s = f.s(); const auto a = addCh(s, "triosc"), b = addCh(s, "drumsynth"); Rk rk(s); juce::Component top; top.addToDesktop(0); top.addAndMakeVisible(*rk.v); top.setSize(900, 420); top.setVisible(true);
    // right click on the volume knob, third selectable entry
    auto knobs = all<Knob>(*rk.v); REQUIRE(knobs.size() >= 3);
    Knob* vol = nullptr; for (auto* k : knobs) if (k->path() == "ch/" + a + "/vol") vol = k; REQUIRE(vol);
    const auto c = rk.v->getLocalPoint(vol, vol->getLocalBounds().getCentre()).toFloat(); CHECK(rk.v->getComponentAt(c.toInt()) == vol);
    const size_t autos = s.p().autos.size(); const auto before = s.project(); rk.d->press(c, kRight); REQUIRE(popup(3)); rk.d->release(c);
    MESSAGE("autos after right click menu: " << s.p().autos.size());
    CHECK(s.p().autos.size() == autos + 1);
    if (s.p().autos.size() > autos) { CHECK(s.p().autos.back().target == "ch/" + a + "/vol"); const auto after = s.project(); s.undo(); CHECK(s.project() == before); s.redo(); CHECK(s.project() == after); }
    // double click and wheel on the knob: one step each
    s.ui.song = false; CHECK(oneStep(s, "knob drag", [&] { Driver d(*vol); d.drag({ 12, 12 }, { 12, 40 }); })); CHECK(oneStep(s, "knob double click", [&] { Driver d(*vol); d.doubleClick({ 12, 12 }); }));
    // rename through the menu and the real dialog
    REQUIRE(true); { rk.d->press(rk.name(0), kRight); auto* m = modal(); REQUIRE(m != nullptr); m->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)); Driver::pump(60); rk.d->release(rk.name(0)); CHECK(modal() == nullptr); }
    auto item = [](Menu m, const juce::String& t) { for (juce::PopupMenu::MenuItemIterator it(m.m, true); it.next();) { auto& i = it.getItem(); if (i.text.startsWith(t) && i.action) { i.action(); Driver::pump(60); return true; } } return false; };
    auto dialog = [](const juce::String& text, int key) { auto* w = dynamic_cast<juce::AlertWindow*>(modal()); if (!w) return false; if (auto* e = w->getTextEditor("v")) e->setText(text); if (key == juce::KeyPress::returnKey) w->exitModalState(1); else static_cast<juce::Component*>(w)->keyPressed(juce::KeyPress(key)); Driver::pump(60); return true; };
    CHECK(item(rk.v->channelMenu(a), "Umbenennen")); { const auto p = s.project(); REQUIRE(dialog("Zz", juce::KeyPress::escapeKey)); CHECK(s.project() == p); }
    CHECK(item(rk.v->channelMenu(a), "Umbenennen")); CHECK(oneStep(s, "rename", [&] { REQUIRE(dialog(juce::String::fromUTF8("Flöte ☺ mit einem sehr langen Namen der nicht passt"), juce::KeyPress::returnKey)); }));
    CHECK(s.p().channels[0].name.find("Fl") == 0);
    CHECK(item(rk.v->channelMenu(a), "Umbenennen")); CHECK_FALSE(oneStep(s, "rename to blank", [&] { REQUIRE(dialog("   ", juce::KeyPress::returnKey)); }));
    CHECK(item(rk.v->patternMenu(), "Umbenennen")); CHECK(oneStep(s, "rename pattern", [&] { REQUIRE(dialog("Strophe", juce::KeyPress::returnKey)); }));
    // rename dialog open while the channel disappears
    CHECK(item(rk.v->channelMenu(b), "Umbenennen")); rk.v->deleteChannel(b); { const auto p = s.project(); REQUIRE(dialog("weg", juce::KeyPress::returnKey)); CHECK(s.project() == p); }
    // open menu whose channel was deleted: actions must do nothing harmful
    s.undo(); { auto m = rk.v->channelMenu(b); rk.v->deleteChannel(b); const auto p = s.project(); for (juce::PopupMenu::MenuItemIterator it(m.m, true); it.next();) { auto& i = it.getItem(); if (i.action && !i.text.startsWith("Umbenennen") && !i.text.startsWith("Plug-in") && !i.text.startsWith("Piano")) i.action(); } CHECK(s.project()->channels.size() == p->channels.size()); }
    // drag and reorder through the drop target
    { const auto n0 = s.p().channels.size(); (void)n0; s.open(tk::Project::empty()); const auto x = addCh(s, "triosc"), y = addCh(s, "fm"), z = addCh(s, "keys");
      auto drop = [&](const std::string& id, const char* kind, Point<int> at) { juce::DragAndDropTarget::SourceDetails d(dnd::make(kind, str(id)), rk.v, at); rk.v->itemDragMove(d); rk.v->itemDropped(d); };
      CHECK(oneStep(s, "reorder to top", [&] { drop(z, "channel", { 150, rk.v->rowBounds(0).getY() + 3 }); })); CHECK(s.p().channels[0].id == z);
      CHECK_FALSE(oneStep(s, "drop on itself", [&] { drop(z, "channel", { 150, rk.v->rowBounds(0).getY() + 3 }); }));
      CHECK(oneStep(s, "instrument dropped on a channel", [&] { drop("organ", "instrument", { 150, rk.v->rowBounds(1).getCentreY() }); })); (void)y; }
    top.removeChildComponent(rk.v); CHECK(intact());
}

TEST_CASE("ctrl-e: rack graph editor, gestures, 100 channels") {
    Fresh f; auto& s = f.s(); addCh(s, "drumsynth"); Rk rk(s, 900, 420); for (int i : { 0, 4 }) rk.d->click(rk.step(0, i)); rk.v->setGraph(true); const auto g = rk.v->graphArea(); REQUIRE(!g.isEmpty());
    auto gp = [&](int step, float fy) { return Point<float>((float)rk.v->labelWidth() + ((float)step + .5f) * rk.v->stepWidth(), (float)g.getY() + fy * (float)g.getHeight()); };
    for (int prop = 0; prop < 4; prop++) { rk.v->setGraphProperty(prop); INFO("prop ", prop); CHECK(oneStep(s, "graph drag", [&] { rk.d->drag(gp(0, .2f), gp(6, .7f)); })); oneStep(s, "graph click on empty step", [&] { rk.d->click(gp(9, .3f)); }); oneStep(s, "graph right click reset", [&] { rk.d->click(gp(0, .3f), kRight); }); }
    
    MESSAGE("after shifting and pitching in the graph the row is a " << std::string(nt::isStepList(s.p().patterns[0].notes[0]) ? "step list" : "piano roll row"));
    CHECK(s.p().patLen(s.p().patterns[0]) == 384);
    s.open(tk::Project::empty()); s.ui.song = false;
    s.edit("100", Channels, [](tk::Project& p) { for (int i = 0; i < 100; i++) { const int c = tk::ops::addChannel(p, "drumsynth"); for (int k = 0; k < 16; k += 2) { auto n = nt::stepNote(k); p.patterns[0].notes[(size_t)c].push_back(n); } } });
    for (auto [w, h] : { std::pair<int, int> { 900, 420 }, { 1600, 900 } }) { rk.v->setSize(w, h); double paint = 1e9; juce::Image img(juce::Image::ARGB, w, h, true); for (int i = 0; i < 12; i++) paint = std::min(paint, ms([&] { juce::Graphics gr(img); rk.v->paintEntireComponent(gr, true); })); MESSAGE("rack 100 channels " << w << "x" << h << ": full paint " << paint << " ms"); }
    { double t = ms([&] { rk.d->click(rk.step(3, 1)); }); MESSAGE("step click with 100 channels " << t << " ms"); double fr = 1e9; for (int i = 0; i < 10; i++) fr = std::min(fr, ms([&] { rk.v->frame(i * 24.0, true); })); MESSAGE("frame() with 100 channels " << fr << " ms"); rk.v->frame(0, false); }
    rk.v->setSize(900, 420);
    // drag from the first to a row beyond the visible area: scroll to the end and click
    for (auto* vp : all<juce::Viewport>(*rk.v)) vp->setViewPosition(0, 100000); CHECK(oneStep(s, "click in row 99", [&] { rk.d->click(rk.step(99, 1)); })); CHECK(s.p().patterns[0].notes[99].size() == 9);
    CHECK(oneStep(s, "delete channel 99", [&] { rk.v->deleteChannel(s.p().channels[99].id); }));
    for (int w : { 360, 520, 700 }) { rk.v->setSize(w, 420); rk.d->shot("rack-" + juce::String(w)); }
    rk.v->setSize(900, 420); rk.v->setGraph(true); rk.d->shot("rack-graph-100"); rk.v->setGraph(false); rk.v->showArp(s.p().channels[0].id); rk.d->shot("rack-arp"); rk.v->setSize(900, 260); rk.d->shot("rack-arp-small");
    if (auto* a = rk.v->arpPanel()) { rk.v->deleteChannel(s.p().channels[0].id); CHECK(rk.v->arpPanel() == nullptr); (void)a; }
}

TEST_CASE("ctrl-e: piano roll with 5000 notes") {
    Fresh f; auto& s = f.s(); addCh(s, "triosc"); s.edit("n", Notes, [](tk::Project& p) { for (int i = 0; i < 5000; i++) { tk::PNote n {}; n.t = (i / 8) * 24; n.d = 20; n.key = (float)(40 + (i % 8) * 4); n.vel = .7f; n.uid = tk::newUid(); p.patterns[0].notes[0].push_back(n); } });
    Roll pr(s, 1600, 900); auto& r = *pr.r; juce::Image img(juce::Image::ARGB, 1600, 900, true);
    auto paint = [&](const char* what) { double t = 1e9; for (int i = 0; i < 8; i++) { r.redraw(); t = std::min(t, ms([&] { juce::Graphics g(img); r.paintEntireComponent(g, true); })); } MESSAGE("piano roll 5000 notes " << std::string(what) << ": paint " << t << " ms"); };
    paint("default zoom"); r.fit(true); paint("all visible"); pr.d->shot("roll-5000");
    r.selectAll(); paint("all selected"); r.setTool(PianoRoll::Draw);
    r.selectAll(); { const double t = ms([&] { r.key(juce::KeyPress(juce::KeyPress::upKey)); }); MESSAGE("nudge 5000 notes " << t << " ms"); s.undo(); }
    r.v.zx = 2; r.v.zy = 20; r.v.sx = 0; r.centre(true); r.redraw(); r.selectAll();
    { const auto n = r.notes()[3]; const auto a = pr.at(n.t + 4, (int)n.key); pr.d->press(a); double worst = 0; for (int i = 1; i <= 8; i++) worst = std::max(worst, ms([&] { pr.d->moveTo(a + Point<float>((float)i * 50, 0)); })); MESSAGE("drag 5000 selected notes, worst move " << worst << " ms"); pr.d->release(a + Point<float>(400, 0)); CHECK(sorted(s.p())); s.undo(); }
    r.selectNone(); r.setTool(PianoRoll::Erase); { const auto a = pr.at(4, 52), b = pr.at(700, 52); const double t = ms([&] { pr.d->drag(a, b); }); MESSAGE("erase drag across 5000 notes " << t << " ms"); }
    { const double t = ms([&] { r.openTool("random"); }); const double t2 = ms([&] { r.setToolValue("vel", .5); }); r.closeTool(false); MESSAGE("note tool on 5000 notes: open " << t << " ms, slider " << t2 << " ms"); }
}

/* ================= every control of every plug-in window ================= */
namespace {
struct State { std::map<std::string, float> v; std::string data; };
struct Target {
    Session& s; PluginRef ref; const tk::ModuleDef* def; bool isCh;
    State read() const {
        State st; if (isCh) { const auto& c = s.p().channels[(size_t)s.channel(ref.channel)]; for (size_t i = 0; i < def->params.size(); i++) st.v[def->params[i].id] = c.params[i]; st.data = c.data; st.v["@vol"] = c.vol; st.v["@pan"] = c.pan; st.v["@pitch"] = c.pitch; st.v["@insert"] = (float)c.insert; st.v["@cut"] = (float)c.cut; st.v["@arpMode"] = (float)c.arpMode; st.v["@arpRate"] = (float)c.arpRate; st.v["@arpOct"] = (float)c.arpOct; st.v["@arpGate"] = c.arpGate; st.v["@echoN"] = (float)c.echoN; st.v["@echoTime"] = c.echoTime; st.v["@echoFb"] = c.echoFb; st.v["@echoPitch"] = (float)c.echoPitch; }
        else for (auto& x : s.p().inserts[(size_t)ref.insert].fx) if (x.id == ref.fx) { for (size_t i = 0; i < def->params.size(); i++) st.v[def->params[i].id] = x.params[i]; st.data = x.data; st.v["@mix"] = x.mix; }
        return st;
    }
};
std::set<std::string> changedKeys(const State& a, const State& b) { std::set<std::string> r; for (auto& [k, v] : a.v) if (b.v.at(k) != v) r.insert(k); if (a.data != b.data) r.insert("@data"); return r; }
std::string keyOf(const std::string& path) { const auto slash = path.rfind('/'); const auto last = path.substr(slash + 1); if (path.find("/p/") != std::string::npos) return last; if (last == "~mix") return "@mix"; if (path.rfind("ch/", 0) == 0) return "@" + last; return last; }
std::string join(const std::set<std::string>& s) { std::string r; for (auto& x : s) r += x + " "; return r; }
}
TEST_CASE("ctrl-e: all 40 windows, every control changes exactly its parameter") {
    Fresh f; auto& s = f.s(); plug::setPresetFile(juce::File::createTempFile(".json"));
    int windows = 0; double worstPaint = 0; std::string worstName; std::vector<std::pair<std::string, double>> paints;
    std::vector<std::pair<std::string, bool>> mods; for (auto& [id, d] : tk::Defs::get().instruments) mods.push_back({ id, true }); for (auto& [id, d] : tk::Defs::get().effects) mods.push_back({ id, false });
    for (auto& [type, isCh] : mods) {
        s.open(tk::Project::empty()); s.ui.song = false; Target t { s, {}, isCh ? s.instrument(type) : s.effect(type), isCh };
        if (isCh) t.ref.channel = addCh(s, type); else { t.ref.insert = 3; s.edit("fx", Mixer, [&](tk::Project& p) { auto x = tk::ops::newFx(type); t.ref.fx = x.id; p.inserts[3].fx[0] = x; }); }
        auto view = makePluginView(s, t.ref); REQUIRE(view != nullptr); Host h(std::move(view)); auto& v = *h.p; windows++;
        { juce::Image img(juce::Image::ARGB, h.getWidth(), h.getHeight(), true); double p = 1e9; for (int i = 0; i < 6; i++) p = std::min(p, ms([&] { juce::Graphics g(img); h.paintEntireComponent(g, true); })); paints.push_back({ type, p }); }
        std::set<std::string> reached; const int pages = isCh ? 2 : 1;
        for (int page = 0; page < pages; page++) {
            v.showTab(page);
            // bound knobs and faders: real wheel and drag
            const size_t nk = all<ParamControl>(h).size();
            for (size_t i = 0; i < nk; i++) {
                auto list = all<ParamControl>(h); if (i >= list.size()) break; auto* k = list[i]; if (!k->isShowing() && !k->isVisible()) continue; if (k->getWidth() == 0) { MESSAGE(type << ": control " << k->path() << " has zero width"); continue; }
                const auto key = keyOf(k->path()); if (!reachable(v, *k) && !h.v->header()->isParentOf(k)) MESSAGE("DEFECT " << type << ": knob " << k->path() << " is not hittable (covered or clipped)");
                const auto before = t.read(); Driver d(*k); const auto c = k->getLocalBounds().getCentre().toFloat(); const bool horiz = dynamic_cast<Fader*>(k) != nullptr;
                bool stepped = oneStep(s, k->path().c_str(), [&] { d.drag(c, c + (horiz ? Point<float>(-30, 0) : Point<float>(0, -40))); }); if (changedKeys(before, t.read()).empty()) { if (stepped) s.undo(); stepped = oneStep(s, k->path().c_str(), [&] { d.drag(c, c + (horiz ? Point<float>(60, 0) : Point<float>(0, 80))); }); }
                const auto ch = changedKeys(before, t.read()); if (!stepped || ch.empty()) MESSAGE("DEFECT? " << type << ": dragging " << k->path() << " changes nothing"); else if (ch != std::set<std::string> { key }) MESSAGE("DEFECT " << type << ": " << k->path() << " changed [" << join(ch) << "]"); reached.insert(key);
                if (stepped) s.undo();
            }
            // pickers
            const size_t np = all<Picker>(h).size();
            for (size_t i = 0; i < np; i++) { auto list = all<Picker>(h); if (i >= list.size()) break; auto* p = list[i]; if (p->getNumItems() < 2) continue; const auto before = t.read(); if (!reachable(v, *p)) MESSAGE("DEFECT " << type << ": picker " << p->getTitle().toStdString() << " not hittable"); p->setSelectedId(p->getSelectedId() % p->getNumItems() + 1, juce::sendNotificationSync); const auto ch = changedKeys(before, t.read()); CHECK_MESSAGE(ch.size() == 1, type << " picker " << p->getTitle().toStdString() << " changed " << join(ch)); for (auto& c : ch) { reached.insert(c); if (t.def->index(c) >= 0) CHECK(str(t.def->params[(size_t)t.def->index(c)].name) == p->getTitle()); } if (!ch.empty()) s.undo(); v.showTab(page); }
            // two-state toggles (juce::Button titled like a parameter)
            const size_t nb = all<juce::Button>(h).size();
            for (size_t i = 0; i < nb; i++) { auto list = all<juce::Button>(h); if (i >= list.size()) break; auto* b = list[i]; std::string id; for (auto& p : t.def->params) if (str(p.name) == b->getButtonText() && p.options.size() == 2) id = p.id; if (id.empty() || dynamic_cast<juce::TextButton*>(b) || dynamic_cast<Btn*>(b)) continue; const auto before = t.read(); if (!reachable(v, *b)) MESSAGE("DEFECT " << type << ": toggle " << id << " not hittable"); b->triggerClick(); Driver::pump(20); const auto ch = changedKeys(before, t.read()); CHECK_MESSAGE(ch == std::set<std::string> { id }, type << " toggle " << id << " changed " << join(ch)); reached.insert(id); if (!ch.empty()) s.undo(); }
            // chips and band / operator tabs
            const size_t nt_ = all<juce::TextButton>(h).size();
            for (size_t i = 0; i < nt_; i++) { auto list = all<juce::TextButton>(h); if (i >= list.size()) break; auto* b = list[i]; if (!b->isVisible()) continue; const auto before = t.read(); if (!reachable(v, *b)) MESSAGE("DEFECT " << type << ": button '" << b->getButtonText().toStdString() << "' not hittable"); b->triggerClick(); Driver::pump(20); const auto ch = changedKeys(before, t.read());
                if (ch.count("model")) reached.insert("model");
                // tabs select what the knobs show: walk those knobs too
                for (auto* k : all<ParamControl>(h)) if (k->isVisible() && k->getWidth() > 0 && !reached.count(keyOf(k->path()))) { const auto key = keyOf(k->path()); if (!reachable(v, *k)) MESSAGE("DEFECT " << type << ": knob " << k->path() << " not hittable"); const auto b0 = t.read(); Driver d(*k); const auto c = k->getLocalBounds().getCentre().toFloat(); d.drag(c, c + Point<float>(0, -40)); if (changedKeys(b0, t.read()).empty()) d.drag(c, c + Point<float>(0, 80)); const auto cc = changedKeys(b0, t.read()); CHECK_MESSAGE(cc == std::set<std::string> { key }, type << " " << k->path() << " changed " << join(cc)); reached.insert(key); if (!cc.empty()) s.undo(); }
                for (auto* p : all<Picker>(h)) if (p->getNumItems() > 1) { const auto b0 = t.read(); p->setSelectedId(p->getSelectedId() % p->getNumItems() + 1, juce::sendNotificationSync); const auto cc = changedKeys(b0, t.read()); for (auto& c : cc) reached.insert(c); if (!cc.empty()) s.undo(); }
            }
            // combo boxes that are not Pickers (insert, cut group, sidechain)
            const size_t ncb = all<juce::ComboBox>(h).size();
            for (size_t i = 0; i < ncb; i++) { auto list = all<juce::ComboBox>(h); if (i >= list.size()) break; auto* p = list[i]; if (dynamic_cast<Picker*>(p) || p->getNumItems() < 2) continue; const auto before = t.read(); if (!reachable(v, *p)) MESSAGE("DEFECT " << type << ": combo " << p->getTitle().toStdString() << " not hittable"); p->setSelectedId(p->getSelectedId() % p->getNumItems() + 1, juce::sendNotificationSync); const auto ch = changedKeys(before, t.read()); CHECK_MESSAGE(ch.size() == 1, type << " combo " << p->getTitle().toStdString() << " changed " << join(ch)); for (auto& c : ch) reached.insert(c); if (!ch.empty()) s.undo(); v.showTab(page); }
            // graph handles: each handle, and only the parameters it names
            const size_t ng = all<Graph>(h).size();
            for (size_t gi = 0; gi < ng; gi++) {
                auto gs = all<Graph>(h); if (gi >= gs.size()) break; auto* g = gs[gi]; if (!reachable(v, *g)) MESSAGE("DEFECT " << type << ": graph " << g->getTitle().toStdString() << " not hittable");
                const size_t nh = g->list().size();
                for (size_t hi = 0; hi < nh; hi++) {
                    auto l = g->list(); if (hi >= l.size()) break; const auto hnd = l[hi]; if (!hnd.move || (hnd.hidden && hnd.ids.empty())) continue;
                    if (!hnd.xOnly && g->pick(hnd.at) != (int)hi) MESSAGE("NOTE " << type << ": handle " << hi << " of " << g->getTitle().toStdString() << " is shadowed by handle " << g->pick(hnd.at));
                    if (!g->getLocalBounds().toFloat().expanded(2).contains(hnd.at)) MESSAGE("DEFECT " << type << ": handle " << hi << " (" << join({ hnd.ids.begin(), hnd.ids.end() }) << ") of " << g->getTitle().toStdString() << " lies outside the graph at " << hnd.at.x << "," << hnd.at.y << " size " << g->getWidth() << "x" << g->getHeight());
                    std::set<std::string> got; bool any = false;
                    for (auto delta : { Point<float>(30, -25), Point<float>(-30, 25) }) { l = g->list(); if (hi >= l.size()) break; const auto before = t.read(); const bool st = oneStep(s, g->getTitle().toRawUTF8(), [&] { Driver d(*g); d.drag(l[hi].at, l[hi].at + delta); }); for (auto& c : changedKeys(before, t.read())) got.insert(c); if (st) { any = true; s.undo(); } }
                    if (!any) MESSAGE("DEFECT? " << type << ": handle " << hi << " of " << g->getTitle().toStdString() << " changes nothing");
                    std::set<std::string> want(hnd.ids.begin(), hnd.ids.end()); if (!want.empty()) for (auto& c : got) if (!want.count(c)) MESSAGE("DEFECT " << type << ": handle " << hi << " of " << g->getTitle().toStdString() << " names [" << join(want) << "] but changed " << c);
                    for (auto& c : got) reached.insert(c);
                }
                if (g->paintDrag) { const auto before = t.read(); Driver d(*g); d.drag({ 5, (float)g->getHeight() * .4f }, { (float)g->getWidth() - 5, (float)g->getHeight() * .7f }, kLeft, 40); for (auto& c : changedKeys(before, t.read())) reached.insert(c); if (s.undoLabel().isNotEmpty() && !changedKeys(before, t.read()).empty()) s.undo(); }
            }
        }
        v.showTab(0);
        std::set<std::string> missing; for (auto& p : t.def->params) if (!reached.count(p.id)) missing.insert(p.id);
        if (isCh) for (const char* id : { "@vol", "@pan", "@pitch", "@insert", "@cut", "@arpMode", "@arpRate", "@arpOct", "@arpGate", "@echoN", "@echoTime", "@echoFb", "@echoPitch" }) if (!reached.count(id)) missing.insert(id); if (!isCh && !reached.count("@mix")) missing.insert("@mix");
        if (!missing.empty()) MESSAGE("MISSING " << type << ": [" << join(missing) << "]");
        // factory presets: each applies as one step and is restorable
        for (int i = 0; i < (int)t.def->presets.size(); i++) { const auto before = s.project(); v.applyPreset(i); if (s.project() != before) { CHECK(s.undoLabel().startsWith("Preset")); s.undo(); CHECK(s.project() == before); s.redo(); } }
        // right click on a graph opens a menu
        { auto gs = all<Graph>(h); if (!gs.empty()) { auto m = gs[0]->menuAtPoint({ 10, 10 }); if (m.getNumItems() == 0) MESSAGE("NOTE " << type << ": graph " << gs[0]->getTitle().toStdString() << " has no right click menu"); } }
        h.fit();
    }
    CHECK(windows == 40);
    std::sort(paints.begin(), paints.end(), [](auto& a, auto& b) { return a.second > b.second; }); std::string r; for (auto& [n, p] : paints) r += n + " " + juce::String(p, 1).toStdString() + ", "; MESSAGE("plug-in paint ms (min of 6, software): " << r);
    plug::presetFile().deleteFile(); plug::setPresetFile({});
}

/* ================= presets on disk ================= */
TEST_CASE("ctrl-e: own presets survive a restart, data included") {
    const auto file = juce::File::createTempFile(".json"); plug::setPresetFile(file); std::string saved; std::vector<float> params;
    { Fresh f; auto& s = f.s(); PluginRef r { addCh(s, "slicer"), -1, {} }; auto v = makePluginView(s, r); auto* p = dynamic_cast<PluginView*>(v.get()); p->ctx.editData("d", [](juce::DynamicObject& o) { juce::Array<juce::var> a; a.add(0.0); a.add(0.5); o.setProperty("slices", a); }); p->ctx.set("fCut", 1234); CHECK(p->savePreset(juce::String::fromUTF8("Mein Ölklang"))); saved = s.p().channels[0].data; params = s.p().channels[0].params; CHECK(p->savePreset("Zwei")); CHECK(p->savePreset("Zwei")); MESSAGE("saving 'Zwei' twice gives " << ownPresets(*p->ctx.def).size() << " own presets"); }
    { Fresh f; auto& s = f.s(); PluginRef r { addCh(s, "slicer"), -1, {} }; auto v = makePluginView(s, r); auto* p = dynamic_cast<PluginView*>(v.get()); const int n = (int)p->ctx.def->presets.size(); REQUIRE(p->presetCount() >= n + 2);
      p->applyPreset(n); CHECK(p->presetName() == juce::String::fromUTF8("Mein Ölklang")); CHECK(s.p().channels[0].params == params); CHECK(juce::JSON::parse(str(s.p().channels[0].data)).getProperty("slices", {}).size() == 2); 
      p->applyPreset(n + 1); const auto name = p->presetName(); p->removePreset(0); if (p->presetName() != name) MESSAGE("DEFECT after deleting an earlier own preset the header shows '" << p->presetName().toStdString() << "' instead of '" << name.toStdString() << "'");
      p->applyPreset(0); s.undo(); MESSAGE("after undoing a preset the header still says '" << p->presetName().toStdString() << "'"); }
    file.replaceWithText("{ broken"); { Fresh f; auto& s = f.s(); PluginRef r { addCh(s, "slicer"), -1, {} }; auto v = makePluginView(s, r); auto* p = dynamic_cast<PluginView*>(v.get()); CHECK(p->savePreset("neu")); MESSAGE("save over an unreadable presets file keeps the old file: " << (file.getSiblingFile(file.getFileName() + ".bak").existsAsFile() ? std::string("yes") : std::string("no (overwritten)"))); }
    file.deleteFile(); plug::setPresetFile({});
}

/* ================= windows and the things they show disappearing ================= */
TEST_CASE("ctrl-e: remove or replace what an open window shows") {
    Fresh f; auto& s = f.s(); MainView m(s); m.setSize(1440, 860); const auto a = addCh(s, "triosc"), b = addCh(s, "fm"); std::string fx; s.edit("fx", Mixer, [&](tk::Project& p) { auto x = tk::ops::newFx("eq"); fx = x.id; p.inserts[2].fx[0] = x; });
    auto views = [&] { return all<PluginView>(m); };
    m.openPlugin({ a }); m.openPlugin({ b }); PluginRef er; er.insert = 2; er.fx = fx; m.openPlugin(er); CHECK(views().size() == 3);
    Driver d(m); d.shot("main-three-windows");
    s.edit("del", Channels | Notes | Patterns, [&](tk::Project& p) { tk::ops::removeChannel(p, 0); }); Driver::pump(); CHECK(views().size() == 2);
    s.undo(); CHECK(views().size() == 2);
    m.openPlugin({ a }); CHECK(views().size() == 3);
    // replace the instrument while its window is open (rack menu "Instrument ersetzen")
    auto* rk = dynamic_cast<RackView*>(m.view("rack")); REQUIRE(rk); rk->replaceInstrument(b, "keys", -1); Driver::pump();
    int dead = 0; for (auto* v : views()) if (!v->ctx.alive()) dead++; if (dead) MESSAGE("DEFECT after 'Instrument ersetzen' " << dead << " open window(s) stay dead (stale controls of the old instrument)");
    m.openPlugin({ b }); int alive = 0; for (auto* v : views()) if (v->ctx.alive() && v->ctx.ref.channel == b) alive++; if (!alive) MESSAGE("DEFECT and opening the channel again only raises the dead window: the new instrument has no window until it is closed by hand");
    for (auto* v : views()) if (!v->ctx.alive()) { for (auto* k : all<ParamControl>(*v)) { const auto p0 = s.project(); Driver kd(*k); kd.drag({ 10, 10 }, { 10, -30 }); if (s.project() != p0) { MESSAGE("DEFECT dead window: " << k->path() << " still edits the new instrument"); s.undo(); break; } } d.shot("main-dead-window"); }
    // remove the effect under its window, while a drag is running
    { PluginView* ev = nullptr; for (auto* v : views()) if (!v->ctx.isCh) ev = v; REQUIRE(ev); auto ks = all<Knob>(*ev); REQUIRE(!ks.empty()); Driver kd(*ks[0]); kd.press({ 20, 20 }); kd.moveTo({ 20, 0 });
      juce::Component::SafePointer<juce::Component> sp(ks[0]); s.edit("fx weg", Mixer, [&](tk::Project& p) { p.inserts[2].fx[0] = tk::PFx {}; p.inserts[2].fx[0].on = true; }); Driver::pump(); CHECK(sp == nullptr); }
    s.undo(); s.undo(); Driver::pump(); CHECK(intact());
}

/* ================= graphs against the rendered audio ================= */
namespace {
/** song with one audio clip on insert 1 */
void clipSong(Session& s, std::vector<float> x, double sr) {
    s.open(tk::Project::empty()); auto smp = std::make_shared<tk::Sample>(); smp->id = "sx"; smp->name = "x"; smp->sampleRate = sr; smp->ch[0] = std::move(x);
    s.edit("clip", Playlist, [&](tk::Project& p) { const auto id = tk::ops::addSample(p, smp); tk::PClip c {}; c.type = tk::PClip::Audio; c.ref = -1; c.sample = id; c.t = 0; c.d = smp->ch[0].size() / sr * p.tempo / 60 * 96; c.gain = 1; c.rate = 1; c.insert = 1; c.uid = tk::newUid(); p.clips.push_back(c); });
}
std::string putFx(Session& s, const std::string& type, std::map<std::string, float> set) {
    std::string id; s.edit("fx", Mixer, [&](tk::Project& p) { auto x = tk::ops::newFx(type); id = x.id; for (auto& [k, v] : set) { const int i = s.effect(type)->index(k); if (i >= 0) x.params[(size_t)i] = v; else MESSAGE("no param " << k << " in " << type); } p.inserts[1].fx[0] = x; }); return id;
}
tk::Audio song(Session& s, double sr, double tail = 1) { tk::RenderOptions o; o.sampleRate = sr; o.tail = tail; return tk::renderOffline(s.project(), o); }
std::complex<double> dft(const std::vector<float>& x, double f, double sr) { std::complex<double> r = 0; const auto w = std::polar(1.0, -2 * M_PI * f / sr); std::complex<double> z = 1; for (float v : x) { r += (double)v * z; z *= w; } return r; }
}
TEST_CASE("ctrl-e: graphs against the rendered response") {
    Fresh f; auto& s = f.s(); const double sr = 48000; std::vector<float> imp(48000, 0.f); imp[4800] = .25f;
    clipSong(s, imp, sr); const auto dry = song(s, sr);
    auto measure = [&](const tk::Audio& wet, double hz) { return 20 * std::log10(std::abs(dft(wet.l, hz, sr)) / std::abs(dft(dry.l, hz, sr)) + 1e-12); };
    const double hz[] { 40, 80, 150, 300, 700, 1000, 2500, 5000, 9000, 15000 };
    { clipSong(s, imp, sr); const auto id = putFx(s, "eq", { { "b1t", 4 }, { "b1f", 80 }, { "b2g", 9 }, { "b2f", 300 }, { "b2q", 2 }, { "b4g", -12 }, { "b4f", 2500 }, { "b4q", 4 }, { "b7t", 3 }, { "b7f", 9000 }, { "b7g", 6 }, { "out", -3 } });
      PluginRef r; r.insert = 1; r.fx = id; Ctx c(s, r); const auto wet = song(s, sr); double worst = 0; for (double h : hz) { const double g = eqDb(c, (float)h), m = measure(wet, h); if (std::abs(g - m) > worst) worst = std::abs(g - m); if (std::abs(g - m) > 1) MESSAGE("eq " << h << " Hz: graph " << g << " render " << m); } MESSAGE("EQ graph vs render: worst " << worst << " dB"); CHECK(worst < 1.0); }
    for (int slope = 0; slope < 2; slope++) for (int type = 0; type < 4; type++) { clipSong(s, imp, sr); putFx(s, "filter", { { "type", (float)type }, { "slope", (float)slope }, { "cut", 700 }, { "res", .6f }, { "amt", 0 }, { "env", 0 }, { "drive", 0 } }); const auto wet = song(s, sr);
        static const tk::Svf::Type k[] { tk::Svf::LP, tk::Svf::HP, tk::Svf::BP, tk::Svf::Notch }; const float res = .6f, Q = .5f + res * res * 16, q1 = type < 2 ? -3 + res * res * 27 : type == 3 ? .4f + res * 6 : Q, q2 = type < 2 ? -3 + res * 8 : type == 3 ? .4f + res * 6 : Q * .6f; double worst = 0, at = 0, off = 0;
        for (double h : { 80.0, 300.0, 500.0, 700.0, 1000.0, 2500.0 }) { tk::Svf a, b; a.set(k[type], 700, q1, 0, 48000); b.set(k[type], 700, q2, 0, 48000); double g = a.magnitude((float)h, 48000); if (slope) g *= b.magnitude((float)h, 48000); const double gd = 20 * std::log10(g + 1e-9), m = measure(wet, h); if (gd > -40 && std::abs(gd - m) > worst) { worst = std::abs(gd - m); at = h; off = m - gd; } } MESSAGE("filter type " << type << " slope " << slope << ": graph vs render worst " << worst << " dB at " << at << " (render-graph " << off << ")"); }
    // compressor, gate, limiter: static curve
    for (auto [type, set] : std::vector<std::pair<std::string, std::map<std::string, float>>> { { "comp", { { "thr", -30 }, { "ratio", 4 }, { "knee", 6 }, { "makeup", 0 }, { "mix", 1 }, { "att", .005f }, { "rel", .1f } } }, { "gate", { { "thr", -25 }, { "amt", 40 } } }, { "limiter", { { "ceil", -6 }, { "gain", 6 } } } }) {
        std::string line = type + ":"; double worst = 0; for (float in : { -48.f, -36.f, -30.f, -24.f, -12.f, -3.f }) { std::vector<float> x(48000); for (int i = 0; i < 48000; i++) x[(size_t)i] = std::pow(10.f, in / 20) * (float)std::sin(2 * M_PI * 1000 * i / sr); clipSong(s, x, sr); const auto ref = song(s, sr, 0); const auto id = putFx(s, type, set); PluginRef r; r.insert = 1; r.fx = id; Ctx c(s, r); const auto wet = song(s, sr, 0);
            const double inDb = 20 * std::log10(peak(ref, .6, .9) + 1e-9), outDb = 20 * std::log10(peak(wet, .6, .9) + 1e-9), g = dynOut(c, (float)inDb); line += " in " + std::to_string((int)std::lround(inDb)) + " graph " + juce::String(g, 1).toStdString() + " render " + juce::String(outDb, 1).toStdString() + ";"; if (g > -70) worst = std::max(worst, std::abs(g - outDb)); }
        MESSAGE(line << " worst " << worst << " dB"); }
    // delay taps
    for (int mode = 0; mode < 2; mode++) { std::vector<float> x(48000 * 2, 0.f); x[0] = .8f; clipSong(s, x, sr); putFx(s, "delay", { { "sync", 0 }, { "time", .25f }, { "fb", .5f }, { "mode", (float)mode }, { "off", .2f }, { "wet", 1 }, { "dry", 0 } }); const auto w = song(s, sr, 1);
        for (int ch = 0; ch < 2; ch++) { auto& v = ch ? w.r : w.l; std::string line = "delay mode " + std::to_string(mode) + (ch ? " R" : " L") + " taps:"; const float top = std::max(1e-4f, *std::max_element(v.begin(), v.end(), [](float p, float q) { return std::abs(p) < std::abs(q); })); int last = -5000, n = 0; for (int i = 100; i < (int)v.size() && n < 4; i++) if (std::abs(v[(size_t)i]) > std::abs(top) * .08f && i - last > 4000) { int best = i; for (int k = i; k < i + 2000 && k < (int)v.size(); k++) if (std::abs(v[(size_t)k]) > std::abs(v[(size_t)best])) best = k; line += " " + juce::String(best / sr, 3).toStdString() + "s/" + juce::String(std::abs(v[(size_t)best]), 3).toStdString(); last = best; n++; } MESSAGE(line); }
        MESSAGE("  graph: mode " << mode << " L " << std::string(mode ? "0.25 0.80 alternating" : "0.25 0.50 0.75") << ", R " << std::string(mode ? "0.55 1.10" : "0.30 0.60 0.90") << ", amplitude ratio 0.5 per tap"); }
    // ADSR of the synth against the shown times
    { s.open(tk::Project::empty()); s.ui.song = false; addCh(s, "triosc"); s.edit("p", Channels | Notes, [&](tk::Project& p) { auto& c = p.channels[0]; const auto& d = *s.instrument("triosc"); for (auto [id, v] : { std::pair<const char*, float> { "w1", 3 }, { "vol1", .5f }, { "vol2", 0 }, { "vol3", 0 }, { "a", .5f }, { "d", .5f }, { "s", .4f }, { "r", .5f }, { "fType", 5 } }) if (d.index(id) >= 0) c.params[(size_t)d.index(id)] = v; tk::PNote n {}; n.t = 0; n.d = p.tempo / 60 * 96 * 2.0; n.key = 72; n.vel = .8f; n.uid = tk::newUid(); p.patterns[0].notes[0].push_back(n); p.patterns[0].len = p.barTicks() * 2; });
      const auto w = render(s, 0, sr, 1); const float top = peak(w, 0, 2); std::string line = "ADSR a=.5 d=.5 s=.4 r=.5, envelope/peak at:"; for (double t : { .125, .25, .5, .6, .75, 1.0, 1.5, 2.1, 2.25, 2.5, 2.6 }) line += " " + juce::String(t, 3).toStdString() + "s=" + juce::String(peak(w, t - .004, t + .004) / top, 2).toStdString(); MESSAGE(line); }
}
TEST_CASE("ctrl-e: screenshots") {
    Fresh f; auto& s = f.s(); REQUIRE(s.openFile(juce::File(str(tk::assetsDir())).getChildFile("demos/nachtfahrt.json"))); s.ui.song = false;
    Rk rk(s, 900, 420); rk.d->shot("rack-demo"); rk.v->setSize(1600, 500); rk.d->shot("rack-wide");
    for (auto& c : s.p().channels) if (c.name.find("Bass") != std::string::npos || c.type == "acid") selectCh(s, c.id);
    Roll pr(s, 1100, 620); pr.d->shot("roll"); pr.r->openTool("melody"); pr.d->shot("roll-melody"); pr.r->closeTool(false); pr.r->openTool("chords"); pr.r->setSize(420, 700); pr.d->shot("roll-narrow-tool"); pr.r->closeTool(false); pr.r->setSize(360, 640); pr.d->shot("roll-360"); pr.r->setSize(1100, 620); if (!pr.n().empty()) { pr.r->openProps(pr.n()[0].uid); pr.d->shot("roll-props"); pr.r->closeProps(0); }
    plug::setPresetFile(juce::File::createTempFile(".json"));
    std::vector<std::pair<std::string, bool>> mods; for (auto& [id, d] : tk::Defs::get().instruments) mods.push_back({ id, true }); for (auto& [id, d] : tk::Defs::get().effects) mods.push_back({ id, false });
    for (auto& [type, isCh] : mods) { s.open(tk::Project::empty()); PluginRef r; if (isCh) r.channel = addCh(s, type); else { r.insert = 3; s.edit("fx", Mixer, [&](tk::Project& p) { auto x = tk::ops::newFx(type); r.fx = x.id; p.inserts[3].fx[0] = x; }); } Host h(makePluginView(s, r)); Driver d(h); d.shot(juce::String("plug-") + type); }
    plug::setPresetFile({});
}

TEST_CASE("ctrl-e: probes") {
    Fresh f; auto& s = f.s(); const auto a = addCh(s, "triosc"); for (int i = 0; i < 99; i++) addCh(s, "drumsynth"); Rk rk(s, 900, 420);
    { double t = 1e9; for (int i = 1; i < 6; i++) t = std::min(t, ms([&] { rk.v->toggleStep(a, i); })); double e = 1e9; for (int i = 0; i < 5; i++) e = std::min(e, ms([&] { s.edit("x", Notes, [](tk::Project& p) { p.title += "x"; }); })); s.engine()->stop(); MESSAGE("100 channels: toggleStep " << t << " ms, bare Session::edit " << e << " ms"); }
    // knob drag at its limit
    { auto ks = all<Knob>(*rk.v); Knob* vol = nullptr; for (auto* k : ks) if (k->path() == "ch/" + a + "/vol") vol = k; REQUIRE(vol); s.setValue("ch/" + a + "/vol", 1e9f); const auto p = s.project(); Driver d(*vol); d.drag({ 12, 12 }, { 12, -60 }); if (s.project() != p) MESSAGE("knob dragged beyond its limit leaves an empty undo step: " << std::string(p->save() == s.p().save() ? "yes" : "no")); }
    // toolbar undo (MainView button calls Session::undo) while a preview is open
    { s.open(tk::Project::empty()); const auto b = addCh(s, "triosc"); selectCh(s, b); s.edit("n", Notes, [](tk::Project& p) { tk::PNote n {}; n.t = 0; n.d = 48; n.key = 60; n.vel = .8f; n.uid = tk::newUid(); p.patterns[0].notes[0].push_back(n); }); Roll pr(s); const auto base = s.project(); pr.r->openTool("transpose"); pr.r->setToolValue("by", 4); s.undo(); CHECK(s.project() == base); MESSAGE("undo button with preview open: panel closed " << !pr.r->toolOpen()); }
    // pattern switch and channel switch with a drag running
    { Roll pr(s); pr.r->v.sy = (127 - 60) * pr.r->v.zy - 150; pr.r->bound(); pr.r->redraw(); pr.d->press(pr.at(4, 60)); pr.d->moveTo(pr.at(100, 62)); const auto other = addCh(s, "fm"); selectCh(s, other); pr.d->moveTo(pr.at(200, 64)); pr.d->release(pr.at(200, 64)); CHECK(s.p().patterns[0].notes[0].size() == 1); CHECK(sorted(s.p())); }
}

TEST_CASE("ctrl-e: probes 2") {
    Fresh f; auto& s = f.s(); const auto a = addCh(s, "triosc");
    s.edit("n", Notes, [](tk::Project& p) { for (auto [t, k] : { std::pair<int, int> { 0, 60 }, { 96, 64 } }) { tk::PNote n {}; n.t = t; n.d = 48; n.key = (float)k; n.vel = .8f; n.uid = tk::newUid(); p.patterns[0].notes[0].push_back(n); } });
    Roll pr(s); auto& r = *pr.r;
    auto dump = [&] { std::string t; for (auto& n : pr.n()) t += std::to_string((int)n.t) + ":" + std::to_string((int)n.key) + " "; return t; };
    // properties by double click on an existing note
    pr.d->doubleClick(pr.at(100, 64)); MESSAGE("double click on a note opens properties: " << r.propsOpen()); if (r.propsOpen()) { pr.d->shot("roll-props-real"); CHECK(pr.press("Abbrechen")); }
    r.selectNone(); const auto base = s.project(); MESSAGE("start " << dump());
    r.openTool("transpose"); r.setToolValue("by", 4); MESSAGE("preview " << dump()); r.setTool(PianoRoll::Draw); pr.d->click(pr.at(290, 62)); MESSAGE("drawn during preview " << dump()); pr.press(juce::String::fromUTF8("Übernehmen")); MESSAGE("applied " << dump() << " undo label " << s.undoLabel().toStdString());
    s.undo(); MESSAGE("undo 1 -> " << dump()); s.undo(); MESSAGE("undo 2 -> " << dump() << " label now " << s.undoLabel().toStdString());
    // engine hand-over with 100 channels
    for (int i = 0; i < 99; i++) addCh(s, "drumsynth"); double t = 1e9; for (int i = 0; i < 5; i++) { s.edit("x", Notes, [](tk::Project& p) { p.title += "x"; }); Driver::pump(40); s.edit("y", Notes, [](tk::Project& p) { p.title += "y"; }); juce::Thread::sleep(30); t = std::min(t, ms([&] { s.edit("z", Notes, [](tk::Project& p) { p.title += "z"; }); })); } MESSAGE("edit including engine hand-over, 100 channels: " << t << " ms");
}
TEST_CASE("ctrl-e: probes 3, paint split") {
    Fresh f; auto& s = f.s(); addCh(s, "triosc"); s.edit("n", Notes, [](tk::Project& p) { for (int i = 0; i < 5000; i++) { tk::PNote n {}; n.t = (i / 8) * 24; n.d = 20; n.key = (float)(40 + (i % 8) * 4); n.vel = .7f; n.uid = tk::newUid(); p.patterns[0].notes[0].push_back(n); } });
    Roll pr(s, 1600, 900); auto& r = *pr.r; r.fit(true);
    for (juce::Component* c : { &r.canvas(), &r.minimap() }) { juce::Image img(juce::Image::ARGB, c->getWidth(), c->getHeight(), true); double t = 1e9; for (int i = 0; i < 8; i++) { c->repaint(); t = std::min(t, ms([&] { juce::Graphics g(img); c->paintEntireComponent(g, true); })); } MESSAGE(std::string(c == &r.canvas() ? "canvas " : "minimap ") << t << " ms"); }
    const int lane = (int)r.v.lane; r.v.lane = 0; r.bound(); r.redraw(); juce::Image img(juce::Image::ARGB, r.canvas().getWidth(), r.canvas().getHeight(), true); double t = 1e9; for (int i = 0; i < 8; i++) { r.canvas().repaint(); t = std::min(t, ms([&] { juce::Graphics g(img); r.canvas().paintEntireComponent(g, true); })); } MESSAGE("canvas without event lane " << t << " ms (lane height was " << lane << ")");
}
