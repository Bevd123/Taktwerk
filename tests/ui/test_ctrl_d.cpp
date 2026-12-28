// Controller tests of team D: real X11 input (XTest) on a MainView on the desktop. Run with xvfb-run -a -s "-screen 0 1920x1200x24".
#ifdef __linux__
#include <cmath>
#include <dlfcn.h>
#include <map>
#include "Driver.h"
#include "MainView.h"
#include "views/PlaylistView.h"
#include "views/Mixer.h"
#include "views/Browser.h"
#include "views/SampleEditor.h"
#include "logic/ClipTools.h"
using namespace ui;
using P = juce::Point<float>;

namespace {
struct XT {
    void* d = nullptr; void* (*open)(const char*) = nullptr; int (*sync)(void*, int) = nullptr; unsigned char (*code)(void*, unsigned long) = nullptr; int (*setFocus)(void*, unsigned long, int, unsigned long) = nullptr; int (*remap)(void*, int, int, unsigned long*, int) = nullptr;
    int (*motion)(void*, int, int, int, unsigned long) = nullptr; int (*button)(void*, unsigned, int, unsigned long) = nullptr; int (*key)(void*, unsigned, int, unsigned long) = nullptr;
    XT() { void* x = dlopen("libX11.so.6", RTLD_NOW); void* t = dlopen("libXtst.so.6", RTLD_NOW); REQUIRE(x); REQUIRE(t);
        open = (void* (*)(const char*))dlsym(x, "XOpenDisplay"); sync = (int (*)(void*, int))dlsym(x, "XSync"); code = (unsigned char (*)(void*, unsigned long))dlsym(x, "XKeysymToKeycode");
        motion = (int (*)(void*, int, int, int, unsigned long))dlsym(t, "XTestFakeMotionEvent"); button = (int (*)(void*, unsigned, int, unsigned long))dlsym(t, "XTestFakeButtonEvent"); key = (int (*)(void*, unsigned, int, unsigned long))dlsym(t, "XTestFakeKeyEvent");
        setFocus = (int (*)(void*, unsigned long, int, unsigned long))dlsym(x, "XSetInputFocus"); remap = (int (*)(void*, int, int, unsigned long*, int))dlsym(x, "XChangeKeyboardMapping"); d = open(nullptr); REQUIRE(d); }
};
XT& xt() { static XT x; return x; }
void wait(int ms = 40) { Driver::pump(ms); }
constexpr unsigned long kCtrlKey = 0xffe3, kShiftKey = 0xffe1, kReturn = 0xff0d, kEscape = 0xff1b, kDelete = 0xffff;
void keyRaw(unsigned long sym, bool down) { xt().key(xt().d, xt().code(xt().d, sym), down, 0); xt().sync(xt().d, 0); wait(15); }
/** without a window manager X loses the input focus when a popup closes: give it back to the top window */
void refocus() { auto& d = juce::Desktop::getInstance(); if (d.getNumComponents() == 0) return; auto* c = juce::ModalComponentManager::getInstance()->getNumModalComponents() ? juce::Component::getCurrentlyModalComponent() : d.getComponent(0); if (auto* p = c->getPeer()) { p->grabFocus(); wait(40); } }
void tap(unsigned long sym, bool ctrl = false, bool shift = false) { refocus(); if (ctrl) keyRaw(kCtrlKey, true); if (shift) keyRaw(kShiftKey, true); keyRaw(sym, true); keyRaw(sym, false); if (shift) keyRaw(kShiftKey, false); if (ctrl) keyRaw(kCtrlKey, false); wait(60); }
/** a letter shortcut as Windows and macOS deliver it (upper case key code) */
void winTap(char c, bool ctrl = false) { const int k = xt().code(xt().d, (unsigned long)std::tolower(c)); unsigned long up[2] = { (unsigned long)std::toupper(c), (unsigned long)std::toupper(c) }, lo[2] = { (unsigned long)std::tolower(c), (unsigned long)std::toupper(c) }; xt().remap(xt().d, k, 2, up, 1); xt().sync(xt().d, 0); wait(200); refocus(); if (ctrl) keyRaw(kCtrlKey, true); xt().key(xt().d, (unsigned)k, 1, 0); xt().sync(xt().d, 0); wait(30); xt().key(xt().d, (unsigned)k, 0, 0); xt().sync(xt().d, 0); wait(30); if (ctrl) keyRaw(kCtrlKey, false); wait(60); xt().remap(xt().d, k, 2, lo, 1); xt().sync(xt().d, 0); wait(200); }
void type(const char* t) { for (; *t; ++t) tap((unsigned long)(unsigned char)*t, false, *t >= 'A' && *t <= 'Z'); }
void moveScreen(juce::Point<int> p) { xt().motion(xt().d, -1, p.x, p.y, 0); xt().sync(xt().d, 0); wait(12); }
void btn(int b, bool down) { xt().button(xt().d, (unsigned)b, down, 0); xt().sync(xt().d, 0); wait(25); }
juce::Point<int> scr(juce::Component& c, P p) { return c.localPointToGlobal(p).roundToInt(); }
void click(juce::Component& c, P p, int b = 1) { wait(420); moveScreen(scr(c, p)); btn(b, true); btn(b, false); wait(90); }
void dbl(juce::Component& c, P p) { wait(420); moveScreen(scr(c, p)); btn(1, true); btn(1, false); btn(1, true); btn(1, false); wait(90); }
void drag(juce::Component& a, P from, juce::Component& b, P to, unsigned long mod = 0, int steps = 10, unsigned long lateMod = 0) {
    wait(420); const auto s = scr(a, from), e = scr(b, to); moveScreen(s); if (mod) keyRaw(mod, true); btn(1, true);
    for (int i = 1; i <= steps; i++) { moveScreen(s + ((e - s).toFloat() * ((float)i / (float)steps)).roundToInt()); if (lateMod && i == 2) keyRaw(lateMod, true); }
    wait(80); btn(1, false); if (lateMod) keyRaw(lateMod, false); if (mod) keyRaw(mod, false); wait(150);
}
void drag(juce::Component& c, P from, P to, unsigned long mod = 0) { drag(c, from, c, to, mod); }
void wheel(juce::Component& c, P p, bool up, int n = 1) { moveScreen(scr(c, p)); for (int i = 0; i < n; i++) { btn(up ? 4 : 5, true); btn(up ? 4 : 5, false); } wait(80); }

juce::Component* findItem(juce::Component& c, const juce::String& text) {
    if (auto* h = c.getAccessibilityHandler(); h && h->getTitle() == text && c.getHeight() < 60 && c.getHeight() > 8) return &c;
    for (auto* k : c.getChildren()) if (auto* r = findItem(*k, text)) return r;
    return nullptr;
}
void collect(juce::Component& c, juce::StringArray& out) { if (auto* h = c.getAccessibilityHandler(); h && h->getTitle().isNotEmpty() && c.getHeight() < 60) out.add(h->getTitle()); for (auto* k : c.getChildren()) collect(*k, out); }
/** click an entry of the open popup menu (real mouse); sub menus: hover the parent first */
bool pick(const juce::String& text) {
    wait(250);
    for (int k = 0; k < juce::Desktop::getInstance().getNumComponents(); k++) { auto* w = juce::Desktop::getInstance().getComponent(k); if (auto* it = findItem(*w, text)) { click(*it, it->getLocalBounds().getCentre().toFloat()); wait(200); return true; } }
    juce::StringArray all; for (int k = 0; k < juce::Desktop::getInstance().getNumComponents(); k++) collect(*juce::Desktop::getInstance().getComponent(k), all);
    MESSAGE("menu entry not found: " << text << " | have: " << all.joinIntoString("; ").substring(all.joinIntoString("; ").length() - 600));
    return false;
}
void noMenu() { juce::PopupMenu::dismissAllActiveMenus(); wait(100); }

juce::File scratch() { const char* d = std::getenv("CTRL_D"); return d ? juce::File(d) : juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("tk-ctrl-d"); }
struct KeyLog : juce::KeyListener { juce::String t; bool keyPressed(const juce::KeyPress& k, juce::Component*) override { t << k.getKeyCode() << " "; return false; } };
struct App {
    Rig r { nullptr }; Session& s = r.s; MainView m { s };
    explicit App(int w = 1440, int h = 900) { m.setSize(w, h); m.addToDesktop(0); m.setVisible(true); m.setTopLeftPosition(0, 0); wait(250); m.grabKeyboardFocus(); }
    ~App() { noMenu(); juce::ModalComponentManager::getInstance()->cancelAllModalComponents(); m.removeFromDesktop(); wait(50); }
    PlaylistView& pl() { return *static_cast<PlaylistView*>(m.view("playlist")); }
    mix::MixerView& mx() { return *static_cast<mix::MixerView*>(m.view("mixer")); }
    Browser& br() { return *static_cast<Browser*>(m.view("browser")); }
    const tk::PClip& clip(size_t i) { return s.p().clips.at(i); }
    void shot(const juce::String& n, juce::Component* c = nullptr) { auto& x = c ? *c : static_cast<juce::Component&>(m); const juce::File f = scratch().getChildFile("shots/" + n + ".png"); f.getParentDirectory().createDirectory(); f.deleteFile(); juce::FileOutputStream o(f); juce::PNGImageFormat().writeImageToStream(x.createComponentSnapshot(x.getLocalBounds()), o); }
};
/** steady sine with amplitude a; a different frequency per song makes every song measurable in the mix */
juce::File tone(const juce::String& name, double hz, float a, double sec, double sr = 44100) {
    auto f = scratch().getChildFile("music/" + name + ".wav"); f.getParentDirectory().createDirectory(); tk::Audio x; x.sampleRate = sr; const size_t n = (size_t)(sec * sr); x.l.resize(n); for (size_t i = 0; i < n; i++) x.l[i] = a * (float)std::sin(2 * juce::MathConstants<double>::pi * hz * (double)i / sr); x.r = x.l; tk::writeWav(utf8(f.getFullPathName()), x, 24); return f;
}
/** amplitude of one frequency in from..to seconds */
double amp(const tk::Audio& a, double hz, double from, double to) { const size_t i0 = (size_t)(from * a.sampleRate), i1 = std::min(a.l.size(), (size_t)(to * a.sampleRate)); double re = 0, im = 0; for (size_t i = i0; i < i1; i++) { const double ph = 2 * juce::MathConstants<double>::pi * hz * (double)i / a.sampleRate; re += a.l[i] * std::cos(ph); im += a.l[i] * std::sin(ph); } return 2 * std::sqrt(re * re + im * im) / (double)std::max<size_t>(1, i1 - i0); }
double db(double x) { return 20 * std::log10(x + 1e-12); }
}

TEST_CASE("ctrl-d: main use case with real input") {
    const auto music = scratch().getChildFile("music"); music.deleteRecursively();
    tone("SongA", 220, .25f, 16); tone("SongB", 8000, .25f, 16);
    scratch().getChildFile("settings").deleteRecursively(); setenv("TK_SETTINGS", scratch().getChildFile("settings").getFullPathName().toRawUTF8(), 1);
    App a; auto& s = a.s; auto& pl = a.pl(); auto& br = a.br();
    s.edit("tempo", Params, [](tk::Project& p) { p.tempo = 120; }); br.addFolder(music); wait(300);
    std::vector<std::pair<juce::String, tk::ProjectPtr>> steps { { "start", s.project() } }; std::vector<size_t> saved { std::hash<std::string>{}(s.p().save()) };
    auto undoCount = [&] { int n = 0; while (s.undoLabel().isNotEmpty() && s.undoLabel() != "tempo") { s.undo(); n++; } for (int i = 0; i < n; i++) s.redo(); return n; };
    int done = 0;
    auto step = [&](const char* what) { const int n = undoCount(); MESSAGE(std::string(what) << ": undo entries added " << (n - done) << " (top: " << s.undoLabel() << ")"); CHECK_MESSAGE(n - done == 1, std::string(what)); done = n; steps.push_back({ what, s.project() }); saved.push_back(std::hash<std::string>{}(s.p().save())); };
    pl.px = .14; pl.zy = 1.6f; pl.changed(~0u); wait(100);
    a.m.grabKeyboardFocus(); tap(0xffc6); REQUIRE(a.mx().isShowing());
    const auto row = [&](const char* n) { const int y = br.rowY("f:" + music.getChildFile(n).getFullPathName()); REQUIRE(y >= 0); return P(60, (float)y); };
    a.shot("e2e-0");
    drag(br.treeArea(), row("SongA.wav"), pl, pl.at(3, .5)); REQUIRE(s.p().clips.size() == 1); step("drag file A from browser to playlist");
    CHECK(a.clip(0).t == 0); CHECK(a.clip(0).track == 0); CHECK(a.clip(0).d == 8 * 384);
    // start the check of the next step from here even if the first one added two entries
    drag(br.treeArea(), row("SongB.wav"), pl, pl.at(384 * 4 + 40, 0.5)); REQUIRE(s.p().clips.size() == 2); step("drag file B from browser to playlist");
    CHECK(a.clip(1).t == 4 * 384); CHECK(a.clip(1).track == 0);
    const auto ua = a.clip(0).uid, ub = a.clip(1).uid; a.shot("e2e-1-overlap");
    { const auto ra = pl.clipRect(ua), rb = pl.clipRect(ub); click(pl, { (rb.getX() + ra.getRight()) / 2, rb.getY() + 15 + (rb.getHeight() - 15) / 2 }); }
    step("click crossfade badge"); CHECK(ct::find(s.p(), ua)->fadeOut == 4 * 384); CHECK(ct::find(s.p(), ub)->fadeIn == 4 * 384); a.shot("e2e-2-crossfade");
    // master volume automation via the right click menu of the master fader
    auto& master = a.mx().strip(0); juce::Component* fader = nullptr; for (auto* c : master.getChildren()) if (auto* f = dynamic_cast<Fader*>(c)) fader = f; REQUIRE(fader);
    click(*fader, fader->getLocalBounds().getCentre().toFloat(), 3); REQUIRE(pick("Automation-Clip erstellen"_u)); REQUIRE(s.p().autos.size() == 1); step("create volume automation from fader menu");
    CHECK(s.p().autos[0].target == "mx/0/vol");
    const auto uv = a.clip(2).uid; const int tv = a.clip(2).track; CHECK(a.clip(2).d == 12 * 384); pl.vx = 0; pl.changed(~0u); wait(100);
    auto yOf = [&](int64_t u, float v) { const auto p0 = pl.pointPos(u, 0); const auto r = pl.clipRect(u); const float y1 = r.getBottom() - 4, y0 = r.getY() + 19; juce::ignoreUnused(p0); return y1 - v * (y1 - y0); };
    const float v0 = s.p().autos[0].pts[0].v;
    // points: bar 11 keeps the value, the end goes to silence
    click(pl, { pl.at(384 * 10, tv).x, pl.pointPos(uv, 0).y }); REQUIRE(s.p().autos[0].pts.size() == 3); step("draw volume point"); CHECK(s.p().autos[0].pts[1].t == 3840);
    drag(pl, pl.pointPos(uv, 2), { pl.pointPos(uv, 2).x, pl.clipRect(uv).getBottom() - 2 }); step("drag last volume point to zero"); CHECK(s.p().autos[0].pts[2].v == 0); juce::ignoreUnused(yOf, v0);
    // EQ automation: select the master, right click the Hoch knob area of the EQ graph
    click(master, { 40, 12 }); CHECK(s.ui.insert == 0); auto& eq = a.mx().fxPane().eqGraph();
    click(eq, { (float)eq.getWidth() * .9f, (float)eq.getHeight() / 2 }, 3); REQUIRE(pick("Automation-Clip erstellen"_u)); REQUIRE(s.p().autos.size() == 2); step("create EQ automation from EQ graph menu"); CHECK(s.p().autos[1].target == "mx/0/eqH");
    const auto ue = a.clip(3).uid; const int te = a.clip(3).track; pl.vx = 0; pl.changed(~0u); wait(100); a.shot("e2e-3-autos");
    click(pl, { pl.at(384 * 8, te).x, pl.pointPos(ue, 0).y }); REQUIRE(s.p().autos[1].pts.size() == 3); step("draw EQ point A");
    drag(pl, pl.pointPos(ue, 2), { pl.pointPos(ue, 2).x, pl.clipRect(ue).getBottom() - 2 }); step("drag EQ end to -18 dB"); CHECK(s.p().autos[1].pts[2].v == 0);
    a.shot("e2e-4-drawn");
    // audible result
    tk::RenderOptions o; o.tail = 0; const auto au = tk::renderOffline(s.project(), o);
    const double A1 = amp(au, 220, 2, 6), B1 = amp(au, 8000, 2, 6), Ax = amp(au, 220, 11.8, 12.2), Bx = amp(au, 8000, 11.8, 12.2), B2 = amp(au, 8000, 16.2, 16.6), Bend = amp(au, 8000, 23.0, 23.4), Aend = amp(au, 220, 18, 20);
    MESSAGE("render " << au.l.size() / au.sampleRate << " s; A alone " << db(A1) << " dB (B " << db(B1) << "), crossfade middle A " << db(Ax) << " B " << db(Bx) << ", B alone " << db(B2) << " dB, end B " << db(Bend) << " dB, A after its end " << db(Aend));
    for (int sec = 0; sec < 24; sec += 2) MESSAGE("  t=" << sec + 1 << "s  A " << db(amp(au, 220, sec + .8, sec + 1.2)) << "  B " << db(amp(au, 8000, sec + .8, sec + 1.2)));
    CHECK(B1 < 1e-4); CHECK(Aend < 1e-4); CHECK(Ax / A1 == doctest::Approx(.707).epsilon(.08)); CHECK(Bx / B2 > .3); CHECK(db(Bend) < db(B2) - 20);
    // undo everything with Ctrl+Z, one step per gesture, then redo with Ctrl+Y
    a.m.grabKeyboardFocus(); wait(50);
    { struct Log : juce::KeyListener { juce::String t; bool keyPressed(const juce::KeyPress& k, juce::Component*) override { t << k.getKeyCode() << (k.getModifiers().isCommandDown() ? "+cmd " : " "); return false; } } log; a.m.addKeyListener(&log); const auto before = s.project(); tap('z', true); MESSAGE("native X11 ctrl+z arrives as key code " << log.t.toStdString() << "; undone: " << (s.project() != before)); if (s.project() != before) { tap('y', true); } a.m.removeKeyListener(&log); }
    for (int i = (int)steps.size() - 1; i > 0; i--) { winTap('z', true); CHECK_MESSAGE(std::hash<std::string>{}(s.p().save()) == saved[(size_t)i - 1], "undo of " << steps[(size_t)i].first); }
    CHECK(s.p().clips.empty()); CHECK(s.p().autos.empty()); CHECK(s.p().samples.empty());
    for (size_t i = 1; i < steps.size(); i++) { winTap('y', true); CHECK_MESSAGE(s.project() == steps[i].second, "redo of " << steps[i].first); }
    for (size_t i = 0; i < steps.size(); i++) CHECK_MESSAGE(std::hash<std::string>{}(steps[i].second->save()) == saved[i], "snapshot mutated: " << steps[i].first);
    // save with Ctrl+S, reload into a new session, render again
    const auto file = scratch().getChildFile("e2e.json"); file.deleteFile(); REQUIRE(s.saveFile(file)); Session t; REQUIRE(t.openFile(file)); { auto strip = [](std::string v) { for (size_t at = 0; (at = v.find("\"id\":\"k", at)) != std::string::npos; at += 6) { size_t e = v.find('"', at + 7); v.erase(at + 7, e - at - 7); } return v; }; const auto x = strip(s.p().save()), y = strip(t.p().save()); size_t k = 0; while (k < std::min(x.size(), y.size()) && x[k] == y[k]) k++; CHECK(x == y); if (x != y) MESSAGE("save differs after reload at " << k << ": ..." << x.substr(k > 80 ? k - 80 : 0, 160) << "  VS  " << y.substr(k > 80 ? k - 80 : 0, 160)); }
    const auto bu = tk::renderOffline(t.project(), o); REQUIRE(bu.l.size() == au.l.size()); double worst = 0; for (size_t i = 0; i < au.l.size(); i++) worst = std::max(worst, (double)std::abs(au.l[i] - bu.l[i])); MESSAGE("after reload: max sample difference " << worst << ", file " << file.getSize() / 1024 << " KB"); CHECK(worst < 1e-3);
}

TEST_CASE("ctrl-d: browser drag is one undo step, a dropped-nowhere drag leaves no trace") {
    const auto music = scratch().getChildFile("music"); tone("SongA", 220, .25f, 4);
    scratch().getChildFile("settings2").deleteRecursively(); setenv("TK_SETTINGS", scratch().getChildFile("settings2").getFullPathName().toRawUTF8(), 1);
    App a; auto& s = a.s; a.br().addFolder(music); wait(300); a.pl().px = .25; a.pl().changed(~0u);
    const int y = a.br().rowY("f:" + music.getChildFile("SongA.wav").getFullPathName()); REQUIRE(y >= 0);
    drag(a.br().treeArea(), { 60, (float)y }, a.pl(), a.pl().at(0, .5)); REQUIRE(s.p().clips.size() == 1);
    s.undo(); CHECK_MESSAGE(s.p().clips.empty(), "first undo removes the clip"); CHECK_MESSAGE(s.p().samples.empty(), "one undo removes clip AND imported sample; left: " << s.p().samples.size() << " undo label '" << s.undoLabel() << "'");
    while (s.undoLabel().isNotEmpty()) s.undo();
    // a redo history must survive a drag that is dropped nowhere
    s.edit("Titel", Whole, [](tk::Project& p) { p.title = "X"; }); s.undo(); REQUIRE(s.redoLabel() == "Titel");
    scratch().getChildFile("settings3").deleteRecursively(); setenv("TK_SETTINGS", scratch().getChildFile("settings3").getFullPathName().toRawUTF8(), 1);
    App b; b.br().addFolder(music); wait(300); b.s.edit("Titel", Whole, [](tk::Project& p) { p.title = "X"; }); b.s.undo(); REQUIRE(b.s.redoLabel() == "Titel");
    const int y2 = b.br().rowY("f:" + music.getChildFile("SongA.wav").getFullPathName()); drag(b.br().treeArea(), { 60, (float)y2 }, b.br().treeArea(), { 100, (float)y2 + 200 });
    MESSAGE("after drag to nowhere: samples " << b.s.p().samples.size() << " undo '" << b.s.undoLabel() << "' redo '" << b.s.redoLabel() << "'");
    CHECK(b.s.p().samples.empty()); CHECK(b.s.redoLabel() == "Titel");
}

TEST_CASE("ctrl-d: playlist gestures with real input, one undo step each") {
    App a; auto& s = a.s; auto& pl = a.pl(); pl.px = .25; pl.changed(~0u); wait(100);
    int n = 0; auto depth = [&] { int k = 0; while (s.undoLabel().isNotEmpty()) { s.undo(); k++; } for (int i = 0; i < k; i++) s.redo(); return k; };
    auto one = [&](const char* what, int expect = 1) { const int k = depth(); CHECK_MESSAGE(k - n == expect, std::string(what) << ": " << (k - n) << " undo entries, label '" << s.undoLabel() << "'"); n = k; };
    click(pl, pl.at(400, .5)); one("draw a pattern clip"); REQUIRE(s.p().clips.size() == 1); const auto u = a.clip(0).uid;
    auto head = [&](int64_t id) { const auto r = pl.clipRect(id); return P(r.getX() + 40, r.getY() + 6); };
    drag(pl, head(u), head(u) + P(96, 92)); one("move"); CHECK(a.clip(0).t == 768); CHECK(a.clip(0).track == 2);
    { const auto r = pl.clipRect(u); drag(pl, { r.getRight() - 2, r.getCentreY() + 6 }, { r.getRight() + 94, r.getCentreY() + 6 }); } one("resize"); CHECK(a.clip(0).d == 768);
    click(pl, head(u)); one("plain click changes nothing", 0);
    dbl(pl, pl.at(384 * 8 + 40, 4.5)); one("double click on empty grid places one clip"); REQUIRE(s.p().clips.size() == 2);
    pl.grabKeyboardFocus(); winTap('a', true); CHECK(pl.selection.size() == 2); winTap('b', true); CHECK(s.p().clips.size() == 4); one("ctrl+b duplicate"); pl.selectAll(); tap(kDelete); CHECK(s.p().clips.empty()); one("delete key");
    winTap('z', true); CHECK(s.p().clips.size() == 4); winTap('z', true); CHECK(s.p().clips.size() == 2);
    n = depth();
    // ctrl+z while dragging cancels the drag
    { wait(420); const auto before = s.project(); const auto from = scr(pl, head(u)); moveScreen(from); btn(1, true); moveScreen(from + juce::Point<int>(100, 0)); moveScreen(from + juce::Point<int>(200, 0)); CHECK(s.project() != before); winTap('z', true); CHECK(s.project() == before); moveScreen(from + juce::Point<int>(300, 0)); btn(1, false); CHECK(s.project() == before); one("cancelled drag", 0); }
    // right click deletes; right drag over several
    { const auto r = pl.clipRect(u); click(pl, r.getCentre(), 3); one("right click delete"); }
    // track rename by double click on the header
    dbl(pl, pl.at(0, 1.5).withX((float)pl.canvasComponent().getX() + 30)); wait(400); MESSAGE("modals " << juce::ModalComponentManager::getInstance()->getNumModalComponents() << " desktop " << juce::Desktop::getInstance().getNumComponents() << " head at " << pl.at(0, 1.5).withX((float)pl.canvasComponent().getX() + 30).toString().toStdString()); a.shot("playlist-after-dbl"); if (auto* m = juce::Component::getCurrentlyModalComponent()) { juce::ignoreUnused(m); for (const char* c = "Drums"; *c; c++) type(std::string(1, *c).c_str()); tap(kReturn); one("rename track"); CHECK(s.p().tracks[1].name == "Drums"); } else FAIL_CHECK("no rename dialog");
    // wheel zoom and scroll do not touch the project
    wheel(pl, pl.at(0, 3), true, 3); keyRaw(kCtrlKey, true); wheel(pl, pl.at(384, 3), false, 3); keyRaw(kCtrlKey, false); one("wheel", 0);
}

TEST_CASE("ctrl-d: mixer gestures with real input") {
    App a; auto& s = a.s; auto& mx = a.mx(); wait(100); tap(0xffc6); REQUIRE(mx.isShowing());
    int n = 0; auto depth = [&] { int k = 0; while (s.undoLabel().isNotEmpty()) { s.undo(); k++; } for (int i = 0; i < k; i++) s.redo(); return k; };
    auto one = [&](const char* what, int expect = 1) { const int k = depth(); CHECK_MESSAGE(k - n == expect, std::string(what) << ": " << (k - n) << " undo entries, label '" << s.undoLabel() << "'"); n = k; };
    auto& st = mx.strip(3); juce::Component* fader = nullptr; for (auto* c : st.getChildren()) if (auto* f = dynamic_cast<Fader*>(c)) fader = f; REQUIRE(fader);
    const P mid = fader->getLocalBounds().getCentre().toFloat();
    drag(*fader, mid, mid + P(0, 30)); one("fader drag"); CHECK(s.p().inserts[3].vol < .8f); CHECK(s.ui.insert == 3);
    dbl(*fader, mid); one("fader double click = default"); CHECK(s.p().inserts[3].vol == doctest::Approx(.8f));
    wheel(*fader, mid, false, 1); one("one wheel notch");
    auto& led = *st.getChildren()[2]; juce::ignoreUnused(led);
    mx.grabKeyboardFocus(); winTap('m'); one("M key"); CHECK(s.p().inserts[3].mute); winTap('m'); one("M key"); winTap('s'); one("S key"); winTap('s'); one("S key");
    // rename a strip by double clicking its name
    dbl(st, { 33, 31 }); wait(100); type("Bass"); tap(kReturn); one("rename by double click"); CHECK(s.p().inserts[3].name == "Bass");
    // defect probe: an open rename field must not rename another insert when inserts are removed
    mix::removeInsert(s, 5); n = depth(); s.edit("Namen", Mixer, [](tk::Project& p) { p.inserts[2].name = "Zwei"; p.inserts[3].name = "Drei"; p.inserts[4].name = "Vier"; }); n = depth();
    dbl(mx.strip(3), { 33, 31 }); wait(100); mix::removeInsert(s, 2); wait(100); click(a.pl(), a.pl().at(0, 8)); wait(200);
    juce::StringArray names; for (int i = 1; i <= 4; i++) names.add(str(s.p().inserts[(size_t)i].name)); MESSAGE("after removing insert 2 while renaming 'Drei': " << names.joinIntoString(", "));
    CHECK_MESSAGE(names[2] != "Drei", "open rename field renamed the insert that moved into position 3"); 
}

TEST_CASE("ctrl-d: sample editor undo keeps tempo consistent, long operations") {
    App a; auto& s = a.s; s.edit("t", Params, [](tk::Project& p) { p.tempo = 120; });
    auto x = std::make_shared<tk::Sample>(); x->id = "sx"; x->name = "Loop100"; x->sampleRate = 44100; x->ch[0].assign((size_t)(44100 * 4.8), 0.f); for (int b = 0; b < 8; b++) for (int i = 0; i < 2000; i++) x->ch[0][(size_t)(b * .6 * 44100) + (size_t)i] = .8f * (float)(std::sin(i * .02) * std::exp(-i / 500.0));
    s.edit("s", Samples, [&](tk::Project& p) { tk::ops::addSample(p, x); });
    s.openPlugin({ "", -1, "", "sx", 0 }); wait(300); SampleEditor* ed = nullptr; std::function<void(juce::Component&)> find = [&](juce::Component& c) { if (auto* e = dynamic_cast<SampleEditor*>(&c)) ed = e; for (auto* k : c.getChildren()) find(*k); }; find(a.m); REQUIRE(ed);
    ed->setTempo(100); ed->toProjectTempo(); wait(100); CHECK(ed->duration() == doctest::Approx(4.0).epsilon(.01)); ed->undo(); wait(100);
    CHECK(ed->duration() == doctest::Approx(4.8).epsilon(.01)); CHECK_MESSAGE(ed->tempo() == doctest::Approx(100), "tempo after undo is " << ed->tempo() << " (audio is back at 100 BPM)");
    // real drag selects, button normalises, Ctrl+Z inside the editor does not undo the project
    auto& w = ed->waveArea(); drag(w, { (float)w.getWidth() * .25f, (float)w.getHeight() * .7f }, { (float)w.getWidth() * .5f, (float)w.getHeight() * .7f }); CHECK(ed->hasSelection()); const auto label = s.undoLabel(); const auto proj = s.project();
    for (auto* c : ed->getChildren()) if (auto* b = dynamic_cast<juce::Button*>(c)) if (b->getButtonText() == "Stille") click(*b, b->getLocalBounds().getCentre().toFloat());
    CHECK(ed->dirty()); winTap('z', true); CHECK_FALSE(ed->dirty()); CHECK(s.project() == proj); CHECK(s.undoLabel() == label);
    a.shot("sample-editor");
}

/* ---- tempo / downbeat / key on material the detector was not tuned on ---- */
namespace {
struct Gen {
    double sr = 44100; std::vector<float> x; juce::Random rnd { 4711 };
    void add(double t, double dur, const std::function<float(double)>& f) { const long i0 = (long)(t * sr); for (long i = 0; i < (long)(dur * sr) && i0 + i < (long)x.size(); i++) if (i0 + i >= 0) x[(size_t)(i0 + i)] += f((double)i / sr); }
    void kick(double t, float a) { add(t, .25, [a](double u) { return a * (float)(std::sin(2 * 3.14159265 * (45 * u + 90 * (1 - std::exp(-u * 30)) / 30)) * std::exp(-u * 14)); }); }
    void snare(double t, float a) { add(t, .2, [this, a](double u) { return a * (float)(((rnd.nextFloat() * 2 - 1) * .8 + std::sin(u * 2 * 3.14159265 * 190) * .5) * std::exp(-u * 22)); }); }
    void hat(double t, float a) { float prev = 0; add(t, .05, [this, a, prev](double u) mutable { const float n = rnd.nextFloat() * 2 - 1, y = n - prev; prev = n; return a * y * (float)std::exp(-u * 90); }); }
    void tone(double t, double dur, double midi, float a, double decay = 1.5) { const double f = 440 * std::pow(2.0, (midi - 69) / 12); add(t, dur, [=](double u) { double v = 0; for (int h = 1; h <= 4; h++) v += std::sin(2 * 3.14159265 * f * h * u) / (h * h); const double env = std::min(1.0, u * 200) * std::exp(-u * decay) * std::min(1.0, (dur - u) * 100); return a * (float)(v * env); }); }
};
enum Style { House, Rock, Trap, DnB, Swing, Break, NoDrums, Arp, KickOnly, Pop };
const char* const kStyle[] = { "house", "rock", "halftime-trap", "dnb", "swing", "breakbeat", "chords-only", "arpeggio", "kick+hats", "pop+syncope" };
struct Made { tk::Sample s; double bpm, one; int root; bool minor; };
/** bars 4/4 with a I-VI-IV-V style progression; pickup = beats of material before the first bar line */
Made make(Style st, double bpm, int bars, double pickup, int root, bool minor, double lead = 0) {
    Gen g; const double beat = 60 / bpm, start = lead + pickup * beat; g.x.assign((size_t)((start + bars * 4 * beat) * g.sr), 0.f);
    const int maj[4] = { 0, 9, 5, 7 }, min[4] = { 0, 8, 5, 7 }; const bool majQ[4] = { true, false, true, true }, minQ[4] = { false, true, false, true };
    auto at = [&](int bar, double b) { return start + (bar * 4 + b) * beat; };
    for (int i = 0; i < (int)(pickup * 2); i++) { const double t = lead + i * beat / 2; if (st == NoDrums || st == Arp) g.tone(t, beat / 2, 48 + root + 7 + i, .15f, 3); else g.snare(t, .12f + .06f * (float)i); }
    for (int bar = 0; bar < bars; bar++) {
        const int c = bar % 4, r = root + (minor ? min[c] : maj[c]); const int third = (minor ? minQ[c] : majQ[c]) ? 4 : 3;
        const float chordA = st == NoDrums ? .16f : .07f;
        if (st == Arp) for (int i = 0; i < 8; i++) g.tone(at(bar, i * .5), beat * .6, 60 + r + (i % 4 == 0 ? 0 : i % 4 == 1 ? third : i % 4 == 2 ? 7 : 12), i == 0 ? .3f : .17f, 4);
        else for (int n : { 0, third, 7 }) g.tone(at(bar, 0), 4 * beat * .95, 60 + r + n, chordA, st == NoDrums ? .9 : .5);
        const bool bassRoot = st != Arp;
        if (bassRoot) { if (st == House) for (int b = 0; b < 4; b++) g.tone(at(bar, b + .5), beat * .4, 36 + r, .25f, 5); else if (st == NoDrums) g.tone(at(bar, 0), 4 * beat * .9, 36 + r, .25f, .8); else { g.tone(at(bar, 0), beat * 1.4, 36 + r, .3f, 2.5); g.tone(at(bar, 2.5), beat, 36 + r + 7, .2f, 3); } }
        switch (st) {
            case House: for (int b = 0; b < 4; b++) { g.kick(at(bar, b), .7f); g.hat(at(bar, b + .5), .2f); if (b % 2) g.snare(at(bar, b), .25f); } break;
            case Rock: g.kick(at(bar, 0), .8f); g.kick(at(bar, 2), .65f); g.kick(at(bar, 2.5), .45f); g.snare(at(bar, 1), .45f); g.snare(at(bar, 3), .45f); for (int i = 0; i < 8; i++) g.hat(at(bar, i * .5), .15f); break;
            case Trap: g.kick(at(bar, 0), .8f); g.kick(at(bar, 1.75), .5f); g.snare(at(bar, 2), .5f); for (int i = 0; i < 16; i++) g.hat(at(bar, i * .25), i % 2 ? .08f : .14f); if (bar % 2) g.kick(at(bar, 2.75), .5f); break;
            case DnB: g.kick(at(bar, 0), .8f); g.snare(at(bar, 1), .5f); g.kick(at(bar, 2.5), .7f); g.snare(at(bar, 3), .5f); for (int i = 0; i < 8; i++) g.hat(at(bar, i * .5), .12f); break;
            case Swing: for (int b = 0; b < 4; b++) { g.hat(at(bar, b), .18f); g.hat(at(bar, b + 2.0 / 3), .11f); if (b % 2) g.snare(at(bar, b), .3f); } g.kick(at(bar, 0), .7f); g.kick(at(bar, 2), .55f); break;
            case Break: g.kick(at(bar, 0), .8f); g.kick(at(bar, .75), .5f); g.snare(at(bar, 1), .5f); g.kick(at(bar, 1.75), .4f); g.snare(at(bar, 2.25), .2f); g.kick(at(bar, 2.5), .7f); g.snare(at(bar, 3), .5f); g.snare(at(bar, 3.75), .2f); for (int i = 0; i < 8; i++) g.hat(at(bar, i * .5), .12f); break;
            case KickOnly: for (int b = 0; b < 4; b++) { g.kick(at(bar, b), .7f); g.hat(at(bar, b + .5), .2f); } break;
            case Pop: g.kick(at(bar, 0), .7f); g.kick(at(bar, 1.5), .6f); g.snare(at(bar, 1), .4f); g.kick(at(bar, 2.5), .6f); g.snare(at(bar, 3), .4f); for (int i = 0; i < 16; i++) g.hat(at(bar, i * .25), .07f); for (int i : { 1, 3, 6, 9, 11, 14 }) g.tone(at(bar, i * .25), beat * .3, 72 + r + (i % 3 == 0 ? 7 : third), .12f, 6); break;
            default: break;
        }
    }
    Made m; m.s.sampleRate = g.sr; m.s.name = "g"; m.s.ch[0] = std::move(g.x); m.bpm = bpm; m.one = start; m.root = root; m.minor = minor; return m;
}
}

TEST_CASE("ctrl-d: tempo, downbeat and key on unseen material") {
    struct V { Style st; double bpm, pickup; int bars, root; bool minor; double lead; };
    std::vector<V> v;
    const double tempi[] = { 70, 76, 83, 87, 92, 97, 101, 107, 112, 118, 123, 128.5, 134, 140, 147, 153, 160, 168, 172, 175 };
    for (int i = 0; i < 20; i++) v.push_back({ (Style)(i % 10), tempi[i], 0, 16, (i * 5) % 12, i % 3 == 0, 0 });
    for (int i = 0; i < 20; i++) v.push_back({ (Style)((i + 3) % 10), tempi[(i * 7 + 3) % 20], 0, 32, (i * 7 + 2) % 12, i % 2 == 0, 0 });
    for (int i = 0; i < 10; i++) v.push_back({ (Style)i, tempi[(i * 3 + 5) % 20], 1.0 + (i % 3), 16, (i * 5 + 1) % 12, i % 2 == 0, 0 });    // pickup before the first bar
    for (int i = 0; i < 10; i++) v.push_back({ (Style)i, tempi[(i * 9 + 1) % 20], 0, 16, (i * 11 + 4) % 12, i % 2 == 1, .37 });              // silence before the first bar
    int n = 0, exact = 0, octave = 0, wrong = 0, oneOk = 0, oneN = 0, keyOk = 0, keyRel = 0, keyN = 0; std::map<std::string, std::pair<int, int>> group; const char* const groups[] = { "plain 16 bars", "32 bars", "pickup", "leading silence" };
    for (size_t k = 0; k < v.size(); k++) {
        const auto& q = v[k]; const auto m = make(q.st, q.bpm, q.bars, q.pickup, q.root, q.minor, q.lead); const int gi = k < 20 ? 0 : k < 40 ? 1 : k < 50 ? 2 : 3;
        const double bpm = tk::st::detectBpm(m.s); n++; const double r = bpm / q.bpm; const bool ok = std::abs(r - 1) < .01, oct = std::abs(r - 2) < .02 || std::abs(r - .5) < .005;
        exact += ok; octave += oct; wrong += !ok && !oct; group[groups[gi]].second++; group[groups[gi]].first += ok;
        double err = -1; if (ok) { const double d = tk::st::detectDownbeat(m.s, bpm), bar = 240 / q.bpm; err = std::fmod(d - m.one, bar); if (err < -bar / 2) err += bar; if (err > bar / 2) err -= bar; oneN++; oneOk += std::abs(err) < .06; }
        std::string key = "-"; if (q.st != KickOnly) { const auto kk = tk::st::detectKey(m.s); keyN++; const bool good = kk.root == q.root && kk.minor == q.minor; const bool rel = q.minor ? (kk.root == (q.root + 3) % 12 && !kk.minor) : (kk.root == (q.root + 9) % 12 && kk.minor); keyOk += good; keyRel += rel && !good; key = tk::st::keyName(kk) + (good ? "" : " != " + tk::st::keyName({ q.root, q.minor, 1 })); }
        if (!ok || std::abs(err) >= .06) MESSAGE(std::string(groups[gi]) << " | " << std::string(kStyle[q.st]) << " " << q.bpm << " pickup " << q.pickup << ": bpm " << bpm << ", one off " << (ok ? juce::String(err / (60 / q.bpm), 2).toStdString() + " beats" : std::string("-")) << ", key " << key);
    }
    MESSAGE("TEMPO " << exact << "/" << n << " right, " << octave << " half/double, " << wrong << " wrong. DOWNBEAT " << oneOk << "/" << oneN << " within 60 ms (of the right tempos). KEY " << keyOk << "/" << keyN << " right, " << keyRel << " relative key");
    for (auto& [g, p] : group) MESSAGE("  tempo " << g << ": " << p.first << "/" << p.second);
}

TEST_CASE("ctrl-d: drag and drop between browser, mixer and playlist") {
    scratch().getChildFile("settings4").deleteRecursively(); setenv("TK_SETTINGS", scratch().getChildFile("settings4").getFullPathName().toRawUTF8(), 1);
    App a; auto& s = a.s; a.s.openFile(juce::File(str(tk::assetsDir())).getChildFile("demos/nachtfahrt.json")); wait(100); a.m.grabKeyboardFocus(); tap(0xffc6); auto& mx = a.mx(); auto& br = a.br(); REQUIRE(mx.isShowing());
    auto depth = [&] { int k = 0; while (s.undoLabel().isNotEmpty()) { s.undo(); k++; } for (int i = 0; i < k; i++) s.redo(); return k; }; int n = depth();
    auto one = [&](const char* what, int expect = 1) { const int k = depth(); CHECK_MESSAGE(k - n == expect, std::string(what) << ": " << (k - n) << " undo entries, top '" << s.undoLabel() << "'"); n = k; };
    auto used = [&](int i) { int c = 0; for (auto& f : s.p().inserts[(size_t)i].fx) c += !f.type.empty(); return c; };
    br.setQuery(str(tk::Defs::get().effects.at("reverb").name)); wait(150); const int y = br.rowY("e:reverb"); REQUIRE(y >= 0); const int before = used(2);
    drag(br.treeArea(), { 60, (float)y }, mx.strip(2), { 30, 150 }); one("drag effect from browser to strip"); CHECK(used(2) == before + 1);
    br.setQuery(str(tk::Defs::get().effects.at("delay").name)); wait(150); const int y2 = br.rowY("e:delay"); REQUIRE(y2 >= 0); auto& row7 = mx.fxPane().row(7);
    drag(br.treeArea(), { 60, (float)y2 }, row7, { 60, 12 }); one("drag effect from browser to slot"); CHECK(s.ui.insert == 2); CHECK_FALSE(s.p().inserts[2].fx[7].type.empty());
    drag(row7, { 60, 12 }, mx.strip(3), { 30, 150 }); one("drag slot to another strip"); CHECK(s.p().inserts[2].fx[7].type.empty()); CHECK(used(3) > 0);
    br.setQuery(""); wait(150); const auto ch = s.p().channels[0].id; const int y3 = br.rowY("pc:" + str(ch));
    if (y3 >= 0) { drag(br.treeArea(), { 60, (float)y3 }, mx.strip(4), { 30, 150 }); one("drag channel to strip"); CHECK(s.p().channels[0].insert == 4); } else MESSAGE("channel row not visible");
    // browser -> playlist: instrument
    br.setQuery(str(tk::Defs::get().instruments.at("supersaw").name)); wait(150); const auto chans = s.p().channels.size(); a.pl().px = .1; a.pl().changed(~0u); drag(br.treeArea(), { 60, (float)br.rowY("i:supersaw") }, a.pl(), a.pl().at(384 * 2 + 40, 2.5)); one("drag instrument to playlist"); CHECK(s.p().channels.size() == chans + 1);
    // send knob and route button on a strip
    a.m.open("mixer"); click(mx.strip(2), { 40, 12 }); n = depth();
    juce::Component* route = nullptr; for (auto* c : mx.strip(3).getChildren()) if (auto* t = dynamic_cast<mix::Tile*>(c)) if (t->getTooltip().contains("leiten") || t->getTooltip().contains("trennen")) route = t;
    REQUIRE(route); click(*route, route->getLocalBounds().getCentre().toFloat()); one("route button"); CHECK(s.p().inserts[2].sends.count(3) == 1);
    a.shot("mixer-demo");
    // effect via the popup of an empty slot
    click(mx.fxPane().row(5), { 60, 12 }); juce::StringArray all; wait(200); for (int k = 0; k < juce::Desktop::getInstance().getNumComponents(); k++) collect(*juce::Desktop::getInstance().getComponent(k), all); CHECK(juce::ModalComponentManager::getInstance()->getNumModalComponents() > 0); tap(kEscape); tap(kEscape); one("escape in slot menu", 0);
}

TEST_CASE("ctrl-d: deleting things that are in use") {
    Rig r("nachtfahrt"); auto& s = r.s; MainView m(s); m.setSize(1440, 900); m.open("mixer"); auto& mx = *static_cast<mix::MixerView*>(m.view("mixer")); auto& pl = *static_cast<PlaylistView*>(m.view("playlist")); auto& br = *static_cast<Browser*>(m.view("browser"));
    auto check = [&](const char* what) { INFO(what); for (const auto& c : s.p().clips) { if (c.type == tk::PClip::Pattern) CHECK((c.ref >= 0 && c.ref < (int)s.p().patterns.size())); if (c.type == tk::PClip::Auto) CHECK((c.ref >= 0 && c.ref < (int)s.p().autos.size())); if (c.type == tk::PClip::Audio) CHECK(s.p().sample(c.sample)); CHECK((c.insert >= 0 && c.insert < (int)s.p().inserts.size())); }
        for (const auto& c : s.p().channels) CHECK((c.insert >= 0 && c.insert < (int)s.p().inserts.size())); const auto q = tk::Project::load(s.p().save()); CHECK(q->clips.size() == s.p().clips.size()); tk::RenderOptions o; o.to = 384 * 2; o.tail = 0; const auto a = tk::renderOffline(s.project(), o); CHECK_FALSE(a.l.empty()); m.frame(); juce::Image img = m.createComponentSnapshot(m.getLocalBounds()); Driver::pump(20); };
    auto x = std::make_shared<tk::Sample>(); x->id = "used1"; x->name = "Benutzt"; x->sampleRate = 44100; x->ch[0].assign(44100, .1f);
    s.edit("s", Samples, [&](tk::Project& p) { tk::ops::addSample(p, x); }); br.removeSample("zzz");
    s.edit("u", Playlist | Channels, [&](tk::Project& p) { addSamplerChannel(p, "used1", "Sampler"); addAudioClip(p, "used1", 0); });
    s.openPlugin({ "", -1, "", "used1", 0 }); br.removeSample("used1"); check("delete sample used by channel and clip (editor open)"); s.undo(); check("undo"); s.redo(); check("redo");

    mix::putFx(s, 2, -1, "comp", -1, false); pl.createAutomation("mx/2/vol", 10, 0); pl.createAutomation("mx/3/vol", 11, 0); mix::toggleRoute(s, 3, 2);
    const auto nAutos = s.p().autos.size(); mix::removeInsert(s, 2); check("delete insert with effects, automation, inputs"); MESSAGE("autos " << nAutos << " -> " << s.p().autos.size()); CHECK(s.p().autos.size() == nAutos - 1); CHECK(s.p().autos.back().target == "mx/2/vol"); s.undo(); check("undo insert"); CHECK(s.p().autos.size() == nAutos);
    mix::moveInsert(s, 2, 1); check("move insert"); CHECK(s.p().autos[s.p().autos.size() - 2].target == "mx/3/vol"); s.undo();
    const auto pid = s.p().patterns[0].id; auto menu = pl.sourceMenu(tk::PClip::Pattern, pid); for (juce::PopupMenu::MenuItemIterator it(menu.m, true); it.next();) if (it.getItem().text == "Löschen"_u) it.getItem().action(); check("delete pattern in use"); CHECK(s.pattern(pid) < 0); s.undo(); check("undo pattern");
    while (!s.p().patterns.empty() && s.p().patterns.size() > 1) s.edit("rm", Patterns | Playlist, [](tk::Project& p) { tk::ops::removePattern(p, 0); }); s.edit("rm", Patterns | Playlist, [](tk::Project& p) { tk::ops::removePattern(p, 0); }); check("remove all patterns");
    while (!s.p().channels.empty()) s.edit("rm", Channels, [](tk::Project& p) { tk::ops::removeChannel(p, 0); }); check("no channels");
    for (int i = 0; i < 40; i++) { auto t = pl.trackMenu(0); for (juce::PopupMenu::MenuItemIterator it(t.m, true); it.next();) if (it.getItem().text == "Spur löschen"_u) it.getItem().action(); } check("delete every track"); MESSAGE("tracks left " << s.p().tracks.size() << " clips " << s.p().clips.size());
    Driver d(pl); d.click(pl.at(400, .5)); check("click into the trackless playlist");
}

TEST_CASE("ctrl-d: empty project, every view, keys") {
    Rig r(nullptr); auto& s = r.s; MainView m(s); m.setSize(1280, 800);
    for (const char* v : { "playlist", "mixer", "pianoroll", "rack" }) { m.open(v); m.frame(); auto& view = *m.view(v); for (int k : { (int)juce::KeyPress::deleteKey, (int)juce::KeyPress::leftKey, (int)juce::KeyPress::rightKey, (int)juce::KeyPress::upKey, (int)juce::KeyPress::returnKey, (int)juce::KeyPress::escapeKey, (int)'M', (int)'S' }) view.key(juce::KeyPress(k)); view.key(juce::KeyPress('A', juce::ModifierKeys::ctrlModifier, 0)); view.key(juce::KeyPress(juce::KeyPress::deleteKey)); juce::PopupMenu::dismissAllActiveMenus(); Driver::pump(10); }
    juce::ModalComponentManager::getInstance()->cancelAllModalComponents(); Driver d(m); d.shot("empty-1280");
    m.open("mixer"); d.shot("empty-mixer");
}

TEST_CASE("ctrl-d: sizes, 64 inserts, 1000 clips, paint times") {
    Rig r("nachtfahrt"); auto& s = r.s; MainView m(s);
    for (auto [w, h] : { std::pair { 360, 300 }, { 640, 420 }, { 1024, 600 }, { 1440, 900 }, { 3840, 2160 } }) { m.setSize(w, h); for (const char* v : { "playlist", "mixer" }) { m.open(v); m.frame(); } Driver d(m); d.shot("size-" + juce::String(w) + "x" + juce::String(h)); }
    m.setSize(360, 640); m.open("browser"); m.open("mixer"); { Driver d(m); d.shot("size-360-nobrowser"); } m.open("browser");
    s.edit("big", Whole, [&](tk::Project& p) { while (p.inserts.size() < 64) tk::ops::addInsert(p); for (size_t i = 1; i < 64; i++) { p.inserts[i].fx[0] = tk::ops::newFx("eq"); p.inserts[i].fx[1] = tk::ops::newFx("comp"); }
        for (int i = 0; i < 1000; i++) { const int track = i % 20, k = i / 20; ct::addClip(p, ct::makeClip(p, tk::PClip::Pattern, i % (int)p.patterns.size(), {}, track, k * 384.0, 384)); } });
    m.setSize(1600, 900);
    auto time = [&](juce::Component& c, int reps) { juce::Image img(juce::Image::ARGB, c.getWidth(), c.getHeight(), true, juce::SoftwareImageType()); { juce::Graphics g(img); c.paintEntireComponent(g, true); } const auto t0 = juce::Time::getMillisecondCounterHiRes(); for (int i = 0; i < reps; i++) { juce::Graphics g(img); c.paintEntireComponent(g, true); } return (juce::Time::getMillisecondCounterHiRes() - t0) / reps; };
    for (const char* v : { "playlist", "mixer" }) { m.open(v); m.frame(); auto& c = *m.view(v); c.setSize(1600, 900); auto ms = time(c, 30); MESSAGE(v << " full repaint 1600x900: " << ms << " ms"); }
    auto& pl = *static_cast<PlaylistView*>(m.view("playlist")); pl.setSize(1600, 900); pl.fit(); MESSAGE("playlist zoomed to all 1000+ clips: " << time(pl, 30) << " ms");
    auto& mx = *static_cast<mix::MixerView*>(m.view("mixer")); m.open("mixer"); mx.setSize(1600, 900);
    { juce::Image img(juce::Image::ARGB, 1600, 900, true, juce::SoftwareImageType()); double sum = 0; for (int i = 0; i < 30; i++) { s.edit("v", Mixer, [i](tk::Project& p) { p.inserts[0].vol = .5f + .01f * (float)i; }); const auto t0 = juce::Time::getMillisecondCounterHiRes(); juce::Graphics g(img); mx.paintEntireComponent(g, true); sum += juce::Time::getMillisecondCounterHiRes() - t0; } MESSAGE("mixer repaint after an edit: " << sum / 30 << " ms"); }
    { const auto t0 = juce::Time::getMillisecondCounterHiRes(); for (int i = 0; i < 20; i++) mx.changed(Mixer); MESSAGE("mixer changed(): " << (juce::Time::getMillisecondCounterHiRes() - t0) / 20 << " ms"); }
    Driver d(m); d.shot("big-mixer"); m.open("playlist"); d.shot("big-playlist");
}

TEST_CASE("ctrl-d: very long file" * doctest::skip()) {
    Rig r(nullptr); auto& s = r.s; s.edit("t", Params, [](tk::Project& p) { p.tempo = 124; });
    const double minutes = 20; const auto f = scratch().getChildFile("music-long/long.wav"); f.getParentDirectory().createDirectory();
    { auto g = make(House, 124, (int)(minutes * 60 / (240.0 / 124)), 0, 9, true); tk::Audio a; a.sampleRate = 44100; a.l = g.s.ch[0]; a.r = a.l; for (auto& v : a.r) v *= .9f; tk::writeWav(utf8(f.getFullPathName()), a, 16); }
    PlaylistView pl(s); pl.setSize(1600, 600); pl.changed(~0u);
    auto ms = [](const std::function<void()>& fn) { const auto t0 = juce::Time::getMillisecondCounterHiRes(); fn(); return juce::Time::getMillisecondCounterHiRes() - t0; };
    const double drop = ms([&] { pl.dropFiles({ f }, 0, 0); }); REQUIRE(s.p().clips.size() == 1); MESSAGE("20 min file (" << f.getSize() / 1000000 << " MB): drop on playlist blocks " << drop << " ms");
    juce::Image img(juce::Image::ARGB, 1600, 600, true, juce::SoftwareImageType()); auto paint = [&] { juce::Graphics g(img); pl.paintEntireComponent(g, true); };
    MESSAGE("first paint " << ms(paint) << " ms, second " << ms(paint) << " ms"); pl.px = 2; pl.changed(Playlist); MESSAGE("zoomed in: " << ms(paint) << " ms, again " << ms(paint));
    pl.fit(); paint(); MESSAGE("fit: paint " << ms(paint) << " ms");
    const auto id = s.p().clips[0].sample; SampleEditor ed(s, id, s.p().clips[0].uid); ed.setSize(900, 500); juce::Image img2(juce::Image::ARGB, 900, 500, true, juce::SoftwareImageType());
    MESSAGE("sample editor first paint " << ms([&] { juce::Graphics g(img2); ed.paintEntireComponent(g, true); }) << " ms");
    MESSAGE("slicesOnGrid without a known tempo blocks " << ms([&] { ed.slicesOnGrid(4); }) << " ms; slices " << ed.slicePoints().size() + 1);
    const auto proj = scratch().getChildFile("long.json"); MESSAGE("save " << ms([&] { s.saveFile(proj); }) << " ms, " << proj.getSize() / 1000000 << " MB"); Session t; MESSAGE("load " << ms([&] { t.openFile(proj); }) << " ms"); proj.deleteFile();
    f.deleteFile();
}
#endif
