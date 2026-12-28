// Controller tests of team I (step 3): real X11 input, songs from files, everything judged in rendered audio. Run with xvfb-run -a -s "-screen 0 1920x1200x24"; CTRL_I = scratch folder.
#ifdef __linux__
#include <atomic>
#include <cmath>
#include <dlfcn.h>
#include <thread>
#include "Driver.h"
#include "MainView.h"
#include "views/PlaylistView.h"
#include "views/Browser.h"
#include "views/BrowserSongs.h"
#include "views/SampleEditor.h"
#include "views/PlaylistParts.h"
#include "views/Transition.h"
#include "logic/ClipTools.h"
#include "tk/cliptime.h"
#include "tk/archive.h"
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


juce::File scratch() { const char* d = std::getenv("CTRL_I"); return d ? juce::File(d) : juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("tk-ctrl-i"); }
constexpr double kPi = 3.14159265358979323846;
/** a finished song: intro 8, verse 16, break 4, verse 8, outro 8 bars. A click of its own pitch on every beat (louder on the one) makes its beats measurable in any mix; nothing else reaches above 9 kHz */
struct Song { const char* name; double bpm; int root; bool minor; double click; double sr; double lead; };
double bassHz(const Song& q) { return 440 * std::pow(2.0, (33 + (q.root + 3) % 12 - 69 + 0.0) / 12); }
tk::Audio make(const Song& q, int bars = 44) {
    tk::Audio a; a.sampleRate = q.sr; const bool full = bars % 2 != 0; const double beat = 60 / q.bpm; a.l.assign((size_t)((q.lead + bars * 4 * beat) * q.sr), 0.f);
    auto add = [&](double t, double dur, const std::function<double(double)>& f) { const long i0 = (long)std::llround(t * q.sr); for (long i = 0; i < (long)(dur * q.sr) && i0 + i < (long)a.l.size(); i++) a.l[(size_t)(i0 + i)] += (float)f((double)i / q.sr); };
    auto tone = [&](double t, double dur, double hz, double amp) { add(t, dur, [=](double u) { return amp * std::sin(2 * kPi * hz * u) * std::min({ 1.0, u / .012, (dur - u) / .012 }); }); };
    const int triad[3] = { 0, q.minor ? 3 : 4, 7 }, prog[4] = { 0, 5, 7, 0 };
    for (int bar = 0; bar < bars; bar++) {
        const bool edge = !full && bars > 16 && (bar < 8 || bar >= bars - 8), brk = !full && bars > 30 && bar >= 24 && bar < 28; const double t = q.lead + bar * 4 * beat; const int step = prog[bar % 4];
        for (int n : triad) tone(t, 4 * beat * .98, 440 * std::pow(2.0, (60 + q.root + (step + n) % 12 - 69) / 12.0), edge ? .025 : .06);
        for (int b = 0; b < 4; b++) {
            const double tb = t + b * beat;
            add(tb, .008, [&](double u) { return (b == 0 ? .3 : .16) * std::sin(2 * kPi * q.click * u) * (.5 - .5 * std::cos(2 * kPi * u / .008)); });
            if (!brk) add(tb, .18, [](double u) { return .45 * std::sin(2 * kPi * (50 * u + 70 * (1 - std::exp(-u * 35)) / 35)) * std::exp(-u * 18) * std::min(1.0, u / .003); });
            if (!edge && !brk) tone(tb + beat * .5, beat * .45, bassHz(q), .22);
            if (!edge && b % 2) add(tb, .1, [](double u) { return .12 * (std::sin(2 * kPi * 190 * u) + std::sin(2 * kPi * 1117 * u) * .4) * std::exp(-u * 35) * std::min(1.0, u / .002); });
        }
    }
    a.r = a.l; return a;
}
juce::File write(const Song& q, const char* ext = "wav", int bars = 44, const char* folder = "music") {
    auto f = scratch().getChildFile(juce::String(folder) + "/" + q.name + ".wav"); f.getParentDirectory().createDirectory(); tk::writeWav(utf8(f.getFullPathName()), make(q, bars), 24);
    if (juce::String(ext) == "wav") return f; const auto g = f.withFileExtension(ext); g.deleteFile(); juce::ChildProcess c; c.start(juce::StringArray { "ffmpeg", "-loglevel", "error", "-y", "-i", f.getFullPathName(), "-b:a", "256k", g.getFullPathName() }); c.waitForProcessToFinish(60000); f.deleteFile(); return g;
}
const Song kA { "Alpha", 122, 9, true, 3000, 44100, 0 }, kB { "Bravo", 128, 1, true, 5000, 44100, .37 }, kC { "Charlie", 125, 5, false, 7000, 48000, 0 };

/* ---------- judging rendered audio ---------- */
double amp(const std::vector<float>& x, double sr, double hz, double from, double to) { const size_t i0 = (size_t)std::max(0.0, from * sr), i1 = std::min(x.size(), (size_t)std::max(0.0, to * sr)); double re = 0, im = 0; for (size_t i = i0; i < i1; i++) { const double ph = 2 * kPi * hz * (double)i / sr; re += x[i] * std::cos(ph); im += x[i] * std::sin(ph); } return i1 > i0 ? 2 * std::sqrt(re * re + im * im) / (double)(i1 - i0) : 0; }
double rms(const std::vector<float>& x, double sr, double from, double to) { const size_t i0 = (size_t)std::max(0.0, from * sr), i1 = std::min(x.size(), (size_t)std::max(0.0, to * sr)); double s = 0; for (size_t i = i0; i < i1; i++) s += (double)x[i] * x[i]; return i1 > i0 ? std::sqrt(s / (double)(i1 - i0)) : 0; }
double db(double v) { return 20 * std::log10(v + 1e-12); }
/** peak above 12 kHz: the songs have nothing there, so this is splices, jumps and drop-outs */
struct Hf { double peak = 0, at = 0; };
Hf highs(const std::vector<float>& x, double sr, double from = 0, double to = 1e9) {
    const double w = 2 * kPi * 12000 / sr, c = std::cos(w), al = std::sin(w) / 1.414, a0 = 1 + al, b0 = (1 + c) / 2 / a0, b1 = -(1 + c) / a0, a1 = -2 * c / a0, a2 = (1 - al) / a0; double z[4][4] = {}; Hf r;
    for (size_t i = 0; i < x.size(); i++) { double v = x[i]; for (auto& s : z) { const double y = b0 * v + b1 * s[0] + b0 * s[1] - a1 * s[2] - a2 * s[3]; s[1] = s[0]; s[0] = v; s[3] = s[2]; s[2] = y; v = y; } const double t = (double)i / sr; if (t >= from && t < to && std::abs(v) > r.peak) r = { std::abs(v), t }; }
    return r;
}
/** where the click of pitch hz sits, relative to `want` seconds; false if there is none */
bool clickAt(const std::vector<float>& x, double sr, double hz, double want, double& off, double floor = .02) {
    const int n = (int)(.008 * sr); double best = 0, bt = 0;
    for (double t = want - .12; t < want + .12; t += .00025) { const long i0 = (long)(t * sr); if (i0 < 0 || i0 + n >= (long)x.size()) continue; double re = 0, im = 0; for (int i = 0; i < n; i++) { const double win = .5 - .5 * std::cos(2 * kPi * i / n), ph = 2 * kPi * hz * i / sr, v = x[(size_t)(i0 + i)] * win; re += v * std::cos(ph); im += v * std::sin(ph); } const double e = std::hypot(re, im) / n; if (e > best) { best = e; bt = t; } }
    off = bt - want; return best > floor * .25;
}
tk::Audio render(const tk::ProjectPtr& p, double from = 0, double to = 0) { tk::RenderOptions o; o.from = from; o.to = to; o.tail = 0; o.workers = 0; return tk::renderOffline(p, o); }
struct Sync { int n = 0; double worstA = 0, worstB = 0, worstDiff = 0, meanDiff = 0; };
/** beats of two songs between two ticks, in audio rendered from tick 0 */
Sync sync(const tk::Project& p, const tk::Audio& au, double ha, double hb, double t0, double t1) {
    Sync r; const tk::TempoMap map(p);
    for (double k = std::ceil(t0 / 96); k * 96 < t1; k++) { double a, b; const double want = map.seconds(k * 96); const bool fa = clickAt(au.l, au.sampleRate, ha, want, a), fb = clickAt(au.l, au.sampleRate, hb, want, b); if (fa) r.worstA = std::max(r.worstA, std::abs(a)); if (fb) r.worstB = std::max(r.worstB, std::abs(b)); if (fa && fb) { r.n++; r.worstDiff = std::max(r.worstDiff, std::abs(a - b)); r.meanDiff += a - b; } }
    r.meanDiff /= std::max(1, r.n); return r;
}
juce::String describe(const Sync& s) { return "beats measured " + juce::String(s.n) + ", off the grid A " + juce::String(s.worstA * 1000, 1) + " ms B " + juce::String(s.worstB * 1000, 1) + " ms, A to B worst " + juce::String(s.worstDiff * 1000, 1) + " ms mean " + juce::String(s.meanDiff * 1000, 1) + " ms"; }

/* ---------- the application ---------- */
template <class T> T* findChild(juce::Component& c) { if (auto* t = dynamic_cast<T*>(&c)) return t; for (auto* k : c.getChildren()) if (auto* r = findChild<T>(*k)) return r; return nullptr; }
juce::Button* button(juce::Component& c, const juce::String& text) { if (auto* b = dynamic_cast<juce::Button*>(&c)) if (b->getButtonText() == text && b->isVisible()) return b; for (auto* k : c.getChildren()) if (auto* r = button(*k, text)) return r; return nullptr; }
void texts(juce::Component& c, juce::String& o) { if (auto* b = dynamic_cast<juce::Button*>(&c)) o << "[" << b->getButtonText() << (b->isVisible() ? "" : " hidden") << "] "; for (auto* k : c.getChildren()) texts(*k, o); }
void press(juce::Component& root, const juce::String& text) { auto* b = button(root, text); if (!b) { juce::String o; texts(root, o); MESSAGE("buttons: " << o.toStdString()); } REQUIRE_MESSAGE(b, (std::string("button ") + text.toStdString())); REQUIRE_MESSAGE(b->isEnabled(), (std::string("enabled ") + text.toStdString())); click(*b, b->getLocalBounds().getCentre().toFloat()); wait(150); }
/** the audio device: pulls blocks in real time and keeps what came out */
struct Device {
    Session& s; double sr; std::atomic<bool> run { true }; std::vector<float> out; std::thread t;
    explicit Device(Session& x, double rate = 44100) : s(x), sr(rate) { t = std::thread([this, e = x.engine()] { std::vector<float> l(512), r(512); auto next = std::chrono::steady_clock::now(); while (run) { e->process(l.data(), r.data(), 512); out.insert(out.end(), l.begin(), l.end()); next += std::chrono::microseconds((long)(512e6 / sr)); std::this_thread::sleep_until(next); } }); }
    void stop() { if (t.joinable()) { run = false; t.join(); } }
    ~Device() { stop(); }
};
struct App {
    Rig r { nullptr }; Session& s = r.s; MainView m { s };
    explicit App(int w = 1600, int h = 1000, const char* cache = "cache.json") { m.setSize(w, h); m.addToDesktop(0); m.setVisible(true); m.setTopLeftPosition(0, 0); ui::song::cache().open(scratch().getChildFile(cache)); wait(250); m.grabKeyboardFocus(); }
    ~App() { noMenu(); juce::ModalComponentManager::getInstance()->cancelAllModalComponents(); m.removeFromDesktop(); wait(50); ui::song::stopJobs(); }
    PlaylistView& pl() { return *static_cast<PlaylistView*>(m.view("playlist")); }
    Browser& br() { return *static_cast<Browser*>(m.view("browser")); }
    TransitionView* tr() { return findChild<TransitionView>(m); }
    void shot(const juce::String& n, juce::Component* c = nullptr) { auto& x = c ? *c : static_cast<juce::Component&>(m); const juce::File f = scratch().getChildFile("shots/" + n + ".png"); f.getParentDirectory().createDirectory(); f.deleteFile(); juce::FileOutputStream o(f); juce::PNGImageFormat().writeImageToStream(x.createComponentSnapshot(x.getLocalBounds()), o); }
    void frames(int ms) { for (int i = 0; i < ms; i += 30) { m.frame(); wait(30); } }
    int depth() { int k = 0; while (s.undoLabel().isNotEmpty()) { s.undo(); k++; } for (int i = 0; i < k; i++) s.redo(); return k; }
    juce::StringArray history() { juce::StringArray h; int k = 0; while (s.undoLabel().isNotEmpty()) { h.add(s.undoLabel()); s.undo(); k++; } for (int i = 0; i < k; i++) s.redo(); return h; }
    const tk::PClip* byName(const juce::String& n) { for (auto& c : s.p().clips) if (c.type == tk::PClip::Audio) if (auto x = s.p().sample(c.sample); x && str(x->name) == n) return &c; return nullptr; }
    juce::String modalText() { auto* c = juce::Component::getCurrentlyModalComponent(); if (auto* a = dynamic_cast<juce::AlertWindow*>(c)) return a->getName(); return c ? "other" : ""; }
    void openAssistant(int64_t uid) { m.open("playlist"); const auto r = pl().clipRect(uid); REQUIRE(r.getWidth() > 0); click(pl(), { std::max(r.getX(), (float)pl().canvasComponent().getX() + 118) + 9, r.getY() + 7 }); REQUIRE(pick("Übergang …"_u)); frames(200); REQUIRE(tr()); }
};
}

namespace {
/** drop two songs from the browser with the mouse, wait for the grids, take the tempo, move B so that it overlaps A by `bars` bars */
void dropTwo(App& a, const juce::File& fa, const juce::File& fb, int bars = 8, bool check = true) {
    auto& s = a.s; a.br().addFolder(fa.getParentDirectory()); wait(400); a.pl().px = .03; a.pl().changed(~0u); wait(100);
    auto row = [&](const juce::File& f) { const int y = a.br().rowY("f:" + f.getFullPathName()); REQUIRE_MESSAGE(y >= 0, (std::string("row ") + f.getFileName().toStdString())); return P(60, (float)y); };
    drag(a.br().treeArea(), row(fa), a.pl(), a.pl().at(8, .5)); for (int i = 0; i < 100 && (s.p().songs.empty() || a.modalText().isEmpty()); i++) wait(100);
    if (check) { MESSAGE("after drop 1: dialog '" << a.modalText().toStdString() << "', history " << a.history().joinIntoString(" | ").toStdString()); a.shot("tempo-dialog"); }
    if (a.modalText().isNotEmpty()) { tap(kReturn); wait(300); if (a.modalText().isNotEmpty()) { auto* w = juce::Component::getCurrentlyModalComponent(); press(*w, "Tempo übernehmen"_u); } }
    drag(a.br().treeArea(), row(fb), a.pl(), a.pl().at(384 * 60, 1.5)); for (int i = 0; i < 100 && s.p().songs.size() < 2; i++) wait(100); wait(300);
    REQUIRE(s.p().clips.size() == 2); REQUIRE(s.p().songs.size() == 2);
}
void moveB(App& a, int bars) {
    const auto* A = a.byName("Alpha"); const auto* B = a.byName("Bravo"); REQUIRE(A); REQUIRE(B); const auto ub = B->uid; const double bar = a.s.p().barTicks();
    const double endA = A->t + A->d, want = std::round((endA - bars * bar) / bar) * bar; const auto r = a.pl().clipRect(ub);
    const P from(r.getX() + 60, r.getY() + 7); const P to(from.x + (float)((want - B->t) * a.pl().px), a.pl().at(0, A->track + .1).y + 6);
    drag(a.pl(), from, to); wait(200);
}
}

TEST_CASE("ctrl-i: main use case, drop, overlap, assistant while it plays, apply, undo, save, reload, render") {
    scratch().getChildFile("cache.json").deleteFile(); scratch().getChildFile("settings").deleteRecursively(); setenv("TK_SETTINGS", scratch().getChildFile("settings").getFullPathName().toRawUTF8(), 1);
    const auto fa = write(kA), fb = write(kB); App a; auto& s = a.s;
    dropTwo(a, fa, fb);
    for (const auto* q : { &kA, &kB }) { const auto* c = a.byName(q->name); REQUIRE(c); const auto& g = s.p().songs.at(c->sample); MESSAGE(q->name << " grid: bpm " << g.bpm << " (true " << q->bpm << "), first " << g.first << " s (true " << q->lead << "), key " << g.root << (g.minor ? "m" : "") << " (true " << q->root << (q->minor ? "m" : "") << "), warp " << (int)c->warp << ", clip at bar " << c->t / 384 + 1 << ", " << g.sections.size() << " sections"); }
    MESSAGE("project tempo " << s.p().tempo << ", history " << a.history().joinIntoString(" | ").toStdString());
    moveB(a, 8); { const auto* A = a.byName("Alpha"); const auto* B = a.byName("Bravo"); MESSAGE("moved B: A " << A->t / 384 << ".." << (A->t + A->d) / 384 << " B " << B->t / 384 << " bars, tracks " << A->track << " " << B->track); }
    a.shot("overlap");
    const auto ua = a.byName("Alpha")->uid, ub = a.byName("Bravo")->uid; const auto before = s.p().save(); const int d0 = a.depth();
    a.openAssistant(ua); auto* v = a.tr(); a.shot("assistant"); a.shot("assistant-window", v);
    MESSAGE("assistant opens: kind " << (int)v->spec().kind << ", valid " << v->valid() << ", pending " << v->pending() << ", overlap bars " << (v->overlapEnd() - v->overlapStart()) / 384 << ", status '" << v->status().toStdString() << "', top undo " << s.undoLabel().toStdString()); juce::ignoreUnused(d0);
    Device dev(s); press(*v, "Anhören"_u); a.frames(600); CHECK(v->auditioning()); CHECK(s.playing());
    for (int k = 0; k < (int)tk::mix::Spec::count; k++) {
        const auto name = str(tk::mix::kindName((tk::mix::Spec::Kind)k)); press(*v, name); a.frames(700); CHECK((int)v->spec().kind == k); CHECK_MESSAGE(s.playing(), (std::string("still playing: ") + name.toStdString()));
        MESSAGE("kind " << name.toStdString() << ": overlap " << (v->overlapEnd() - v->overlapStart()) / 384 << " bars at bar " << v->overlapStart() / 384 + 1 << ", loop " << s.p().loopA / 384 << ".." << s.p().loopB / 384 << ", status '" << v->status().toStdString() << "'"); a.shot("kind-" + juce::String(k), v);
    }
    press(*v, str(tk::mix::kindName(tk::mix::Spec::BassSwap))); a.frames(1500); dev.stop();
    { const auto h = highs(dev.out, 44100); MESSAGE("while switching all kinds during playback: peak above 12 kHz " << db(h.peak) << " dB at " << h.at << " s of " << dev.out.size() / 44100.0 << " s played"); }
    // drag the meeting point: B earlier by about 4 bars, then the right edge
    auto lanes = [&](bool b) { return v->laneArea(b).toFloat(); };
    { const double s0 = v->overlapStart(), s1 = v->overlapEnd(); const float y = lanes(true).getCentreY(), x = v->xOfTick((s0 + s1) / 2); drag(*v, { x, y }, { x + (v->xOfTick(s0 - 4 * 384) - v->xOfTick(s0)), y }); a.frames(200); MESSAGE("dragged B: overlap start bar " << s0 / 384 + 1 << " -> " << v->overlapStart() / 384 + 1 << ", length " << (v->overlapEnd() - v->overlapStart()) / 384 << " status '" << v->status().toStdString() << "'"); CHECK(std::abs(v->overlapStart() - s0) > 300); }
    { const double e0 = v->overlapEnd(), len0 = e0 - v->overlapStart(); const float y = lanes(false).getCentreY(); drag(*v, { v->xOfTick(e0), y }, { v->xOfTick(e0 + 4 * 384), y }); a.frames(200); MESSAGE("dragged right edge: length " << len0 / 384 << " -> " << (v->overlapEnd() - v->overlapStart()) / 384 << " bars"); }
    press(*v, "16"); a.frames(200); MESSAGE("button 16: " << (v->overlapEnd() - v->overlapStart()) / 384 << " bars, status '" << v->status().toStdString() << "'"); a.shot("assistant-16", v);
    press(*v, "Übernehmen"_u); wait(400); CHECK_MESSAGE(a.tr() == nullptr, "window closed after apply"); const auto added = a.history(); MESSAGE("after apply: " << added.joinIntoString(" | ").toStdString()); CHECK(a.depth() == d0 + 1); CHECK_FALSE(s.playing()); CHECK(s.ui.loop);
    const auto after = s.p().save(); const auto applied = s.project(); a.shot("applied");
    tap('z', true); wait(200); CHECK_MESSAGE(s.p().save() == before, "undo restores the state before the assistant"); tap('y', true); wait(200); CHECK_MESSAGE(s.project() == applied, "redo");
    // edit a created curve in the clip with the mouse
    { const tk::PClip* c = nullptr; std::string param; for (auto& k : s.p().clips) if (k.type == tk::PClip::Audio) for (auto& e : k.env) if (e.param.rfind("tx:", 0) != 0 && e.pts.size() > 2 && !c) { c = &k; param = e.param; }
      juce::StringArray curves; for (auto& k : s.p().clips) if (k.type == tk::PClip::Audio) for (auto& e : k.env) curves.add(str(e.param) + "(" + juce::String((int)e.pts.size()) + ")"); MESSAGE("curves created: " << curves.joinIntoString(" ").toStdString()); }
    // save, reopen, render
    const auto file = scratch().getChildFile("set.taktwerk"); file.deleteFile(); REQUIRE(s.saveFile(file)); Session t; const bool opened = t.openFile(file); REQUIRE(opened);
    const auto x = render(s.project()), y = render(t.project()); REQUIRE(x.l.size() == y.l.size()); double worst = 0; for (size_t i = 0; i < x.l.size(); i++) worst = std::max(worst, (double)std::abs(x.l[i] - y.l[i])); MESSAGE("reload: max sample difference " << worst << ", file " << file.getSize() / 1024 << " KB, audio " << x.l.size() / 44100.0 << " s"); CHECK(worst < 1e-3);
    // judge the audio
    const auto& p = s.p(); const tk::TempoMap map(p); const double s0 = a.byName("Bravo")->t; double s1 = 0; for (auto& c : p.clips) if (c.type == tk::PClip::Audio && p.sample(c.sample)->name == "Alpha") s1 = std::max(s1, c.t + c.d);
    const auto sy = sync(p, x, kA.click, kB.click, s0, s1); MESSAGE("bass swap, " << (s1 - s0) / 384 << " bars at bar " << s0 / 384 + 1 << ", tempo " << map.bpm(s0) << " -> " << map.bpm(s1) << ": " << describe(sy).toStdString()); CHECK(sy.n > 8); CHECK(sy.worstDiff < .005);
    const auto h = highs(x.l, 44100); const auto h0 = highs(render(t.project(), 0, 8 * 384).l, 44100); MESSAGE("clicks: peak above 12 kHz " << db(h.peak) << " dB at " << h.at << " s; a song alone " << db(h0.peak) << " dB");
    const double bar = 384; juce::String lv, ba, bb; for (double k = std::floor(s0 / bar) - 4; k < s1 / bar + 4; k++) { const double t0 = map.seconds(k * bar), t1 = map.seconds((k + 1) * bar); lv << juce::String(db(rms(x.l, 44100, t0, t1)), 1) << " "; ba << juce::String(db(amp(x.l, 44100, bassHz(kA), t0, t1)), 0) << " "; bb << juce::String(db(amp(x.l, 44100, bassHz(kB), t0, t1)), 0) << " "; }
    MESSAGE("RMS dB per bar from 4 before: " << lv.toStdString()); MESSAGE("bass A " << bassHz(kA) << " Hz: " << ba.toStdString()); MESSAGE("bass B " << bassHz(kB) << " Hz: " << bb.toStdString());
}

namespace {
/** songs put into the playlist through the drop entry point, grids from the real background analysis; A from bar 1, every next one overlapping the one before by `bars` */
std::vector<int64_t> place(App& a, std::initializer_list<juce::File> files, int bars = 8, bool sameTrack = false) {
    auto& s = a.s; std::vector<int64_t> ids; int track = 0; a.pl().px = .02; a.pl().changed(~0u);
    for (const auto& f : files) {
        double at = 0; if (!ids.empty()) { const auto* c = s.clip(ids.back()); at = std::max(0.0, std::floor((c->t + c->d) / 384) - bars) * 384; }
        const auto n = s.p().clips.size(); a.pl().dropFiles({ f }, track, at); REQUIRE(s.p().clips.size() == n + 1); ids.push_back(s.p().clips.back().uid);
        const auto smp = s.p().clips.back().sample; const double len = s.p().sample(smp)->seconds();
        for (int i = 0; i < 300 && len >= 20 && !s.p().songs.count(smp); i++) wait(100); wait(250);
        if (a.modalText().isNotEmpty()) { tap(kReturn); wait(300); }
        if (!sameTrack) track++;
    }
    return ids;
}
juce::String state(App& a) { return "song " + juce::String((int)a.s.ui.song) + " playing " + juce::String((int)a.s.playing()) + " loopOn " + juce::String((int)a.s.p().loopOn) + " " + juce::String(a.s.p().loopA / 384) + ".." + juce::String(a.s.p().loopB / 384) + " ui.loop " + juce::String((int)a.s.ui.loop); }
TransitionView* open(App& a, int64_t x, int64_t y) { openTransitionHook(a.s, x, y); wait(300); auto* v = a.tr(); REQUIRE(v); return v; }
}

TEST_CASE("ctrl-i: assistant closed by every way leaves the project and the transport as before") {
    const auto fa = write(kA), fb = write(kB);
    for (const char* way : { "x", "Abbrechen", "esc", "f12", "new project", "destroy window" }) {
        INFO(way); auto a = std::make_unique<App>(); auto& s = a->s; const auto ids = place(*a, { fa, fb }); const auto before = s.project(); const auto saved = s.p().save(); const auto label = s.undoLabel(); const auto st = state(*a);
        auto* v = open(*a, ids[0], ids[1]); Device dev(s); press(*v, "Anhören"_u); press(*v, str(tk::mix::kindName(tk::mix::Spec::BassSwap))); a->frames(400); CHECK(s.playing()); CHECK(v->pending());
        const juce::String w = way;
        if (w == "x") { auto* f = v->getParentComponent(); juce::Component* x = nullptr; for (auto* c : f->getChildren()) if (auto* b = dynamic_cast<Btn*>(c)) x = b; REQUIRE(x); click(*x, x->getLocalBounds().getCentre().toFloat()); }
        else if (w == "Abbrechen") press(*v, "Abbrechen");
        else if (w == "esc") { v->grabKeyboardFocus(); tap(kEscape); }
        else if (w == "f12") tap(0xffc9);
        else if (w == "new project") s.open(tk::Project::empty());
        else { dev.stop(); a->m.removeFromDesktop(); a.reset(); MESSAGE("destroy window while listening: no crash"); continue; }
        wait(400); dev.stop();
        const bool closed = a->tr() == nullptr; MESSAGE(std::string(way) << ": closed " << closed << ", before [" << st.toStdString() << "] after [" << state(*a).toStdString() << "], top undo '" << s.undoLabel().toStdString() << "'");
        if (w == "new project") { CHECK_FALSE(s.playing()); CHECK(s.p().clips.empty()); CHECK(s.undoLabel().isEmpty()); }
        else { CHECK(closed); CHECK(s.p().save() == saved); CHECK(s.undoLabel() == label); CHECK_FALSE(s.playing()); }
    }
}

TEST_CASE("ctrl-i: other actions while the preview is in the project") {
    const auto fa = write(kA), fb = write(kB);
    { App a; auto& s = a.s; const auto ids = place(a, { fa, fb }); const auto st = state(a); auto* v = open(a, ids[0], ids[1]); press(*v, str(tk::mix::kindName(tk::mix::Spec::BassSwap))); Device dev(s); press(*v, "Anhören"_u); a.frames(300);
      // save while listening
      const auto file = scratch().getChildFile("preview.taktwerk"); file.deleteFile(); v->grabKeyboardFocus(); s.saveFile(file); auto q = tk::Project::loadFile(utf8(file.getFullPathName())); MESSAGE("saved while previewing: clips " << q->clips.size() << " (without preview 2), loop " << q->loopOn << " " << q->loopA / 384 << ".." << q->loopB / 384 << ", before [" << st.toStdString() << "]"); CHECK(q->clips.size() == 2); CHECK_FALSE(q->loopOn);
      // undo in the middle of the preview
      const auto top = s.undoLabel(); tap('z', true); a.frames(300); MESSAGE("ctrl+z while listening: song mode " << s.ui.song << " playing " << s.playing() << ", listening " << v->auditioning() << ", pending " << v->pending() << ", clips " << s.p().clips.size() << ", top '" << s.undoLabel().toStdString() << "' (was '" << top.toStdString() << "'), loop " << s.p().loopOn << ", status '" << v->status().toStdString() << "'"); CHECK(s.undoLabel() == top); CHECK(s.p().clips.size() == 2); dev.stop(); }
    { App a; auto& s = a.s; const auto ids = place(a, { fa, fb }); auto* v = open(a, ids[0], ids[1]); press(*v, str(tk::mix::kindName(tk::mix::Spec::BassSwap))); const auto n0 = s.undoLabel();
      s.setValue("mx/0/vol", .6f); a.frames(300); a.shot("committed-by-fader", v); const auto told = v->status().toStdString(); MESSAGE("mixer fader moved while assistant open: status '" << told << "', history " << a.history().joinIntoString(" | ").toStdString()); }
    { App a; auto& s = a.s; const auto ids = place(a, { fa, fb }); auto* v = open(a, ids[0], ids[1]); Device dev(s); press(*v, str(tk::mix::kindName(tk::mix::Spec::BassSwap))); press(*v, "Anhören"_u); a.frames(300);
      s.setValue("mx/0/vol", .6f); a.frames(600); const auto st2 = state(a).toStdString(); dev.stop(); MESSAGE("fader moved while listening: [" << st2 << "], history " << a.history().joinIntoString(" | ").toStdString()); }
    { App a; auto& s = a.s; const auto ids = place(a, { fa, fb }); auto* v = open(a, ids[0], ids[1]); press(*v, str(tk::mix::kindName(tk::mix::Spec::BassSwap)));
      s.edit("Clip löschen"_u, Playlist, [&](tk::Project& p) { ct::removeClips(p, { ids[1] }); }); a.frames(300); auto* w = a.tr(); MESSAGE("clip B deleted while open: window " << (w != nullptr) << " valid " << (w ? (int)w->valid() : -1) << " status '" << (w ? w->status().toStdString() : "") << "'"); if (w) { a.shot("clip-deleted", w); CHECK_FALSE(w->valid()); }
      s.undo(); a.frames(200); if (a.tr()) MESSAGE("after undo of the delete: valid " << a.tr()->valid() << " status '" << a.tr()->status().toStdString() << "' clips " << s.p().clips.size()); }
    { App a; auto& s = a.s; const auto ids = place(a, { fa, fb }); auto* v = open(a, ids[0], ids[1]); press(*v, str(tk::mix::kindName(tk::mix::Spec::Blend))); const double s0 = v->overlapStart();
      s.edit("Clip verschieben", Playlist, [&](tk::Project& p) { ct::find(p, ids[1])->t += 384 * 40; }); a.frames(300); MESSAGE("clip B moved far away while open: overlap " << s0 / 384 << " -> " << v->overlapStart() / 384 << ".." << v->overlapEnd() / 384 << ", status '" << v->status().toStdString() << "'"); }
}

TEST_CASE("ctrl-i: engine replaced during a preview") {
    const auto fa = write(kA), fb = write(kB); App a; auto& s = a.s; const auto ids = place(a, { fa, fb }); auto* v = open(a, ids[0], ids[1]); auto dev = std::make_unique<Device>(s); press(*v, "Anhören"_u); a.frames(600); REQUIRE(s.playing());
    dev->stop(); s.setEngine(nullptr); a.frames(200); MESSAGE("engine gone: listening " << v->auditioning() << " " << state(a).toStdString());
    s.setEngine(std::make_unique<tk::Engine>(48000, 0)); dev = std::make_unique<Device>(s, 48000); a.frames(600); MESSAGE("new engine: listening " << v->auditioning() << ", button " << (button(*v, "Stopp") ? "Stopp" : "Anhören") << ", " << state(a).toStdString()); CHECK(v->auditioning() == s.playing());
    if (button(*v, "Stopp")) press(*v, "Stopp"); press(*v, "Anhören"_u); a.frames(500); CHECK(s.playing()); press(*v, "Abbrechen"); a.frames(300); CHECK_FALSE(s.playing()); dev->stop();
}

TEST_CASE("ctrl-i: overlap length buttons keep the end of A") {
    const auto fa = write(kA), fb = write(kB); App a; const auto ids = place(a, { fa, fb }); auto* v = open(a, ids[0], ids[1]); const double end = v->overlapEnd();
    for (const char* n : { "16", "8", "4", "16" }) { press(*v, n); MESSAGE("button " << std::string(n) << " (fresh): " << (v->overlapEnd() - v->overlapStart()) / 384 << " bars, end " << v->overlapEnd() / 384 << " (A ended at " << end / 384 << ")"); }
    press(*v, "8"); { const float y = (float)v->laneArea(true).getCentreY(), x = v->xOfTick((v->overlapStart() + v->overlapEnd()) / 2); drag(*v, { x, y }, { x + v->xOfTick(0) - v->xOfTick(4 * 384), y }); } const double e2 = v->overlapEnd();
    press(*v, "16"); MESSAGE("button 16 after dragging B: " << (v->overlapEnd() - v->overlapStart()) / 384 << " bars, status '" << v->status().toStdString() << "', end " << v->overlapEnd() / 384 << " was " << e2 / 384); CHECK((v->overlapEnd() - v->overlapStart()) / 384 == doctest::Approx(16).epsilon(.02));
}

TEST_CASE("ctrl-i: one Ctrl+Z removes a dropped song, grid correction by hand, song analysed by the assistant") {
    const auto fa = write(kA), fb = write(kB); scratch().getChildFile("cache2.json").deleteFile();
    { App a(1600, 1000, "cache2.json"); auto& s = a.s; a.pl().dropFiles({ fa }, 0, 0); for (int i = 0; i < 100 && !s.p().songs.size(); i++) wait(100); wait(300); if (a.modalText().isNotEmpty()) tap(kEscape); wait(200); const auto top = s.undoLabel(); s.undo(); MESSAGE("drop then one undo: clips " << s.p().clips.size() << " samples " << s.p().samples.size() << " songs " << s.p().songs.size() << " remaining label '" << s.undoLabel().toStdString() << "', step was '" << top.toStdString() << "'"); CHECK(s.p().clips.empty()); CHECK(s.p().samples.empty()); s.redo(); CHECK(s.p().clips.size() == 1); CHECK(s.p().songs.size() == 1); }
    { App a; auto& s = a.s; const auto ids = place(a, { fa, fb }); const auto smp = s.clip(ids[1])->sample; const auto g0 = s.p().songs.at(smp); const double off0 = s.clip(ids[1])->off, d0 = s.clip(ids[1])->d, t0 = s.clip(ids[1])->t;
      auto* v = open(a, ids[0], ids[1]);
      auto song = [&] { return s.p().songs.at(smp); }; auto say = [&](const char* what) { MESSAGE(std::string(what) << ": bpm " << song().bpm << " first " << song().first << " beat0 at " << tk::beatAt(song(), 0) << ", clip t " << s.clip(ids[1])->t / 384 << " off " << s.clip(ids[1])->off << " d " << s.clip(ids[1])->d / 384 << " top '" << s.undoLabel().toStdString() << "' status '" << v->status().toStdString() << "'"); };
      auto nth = [&](const juce::String& text, int k) { juce::Button* out = nullptr; int i = 0; std::function<void(juce::Component&)> f = [&](juce::Component& c) { if (auto* b = dynamic_cast<juce::Button*>(&c)) if (b->getButtonText() == text && i++ == k) out = b; for (auto* q : c.getChildren()) f(*q); }; f(*v); REQUIRE(out); click(*out, out->getLocalBounds().getCentre().toFloat()); wait(300); };
      auto fix = [&](const juce::String& entry) { nth("Takt korrigieren", 1); REQUIRE(pick(entry)); wait(300); };
      fix("Halbes Tempo (erkannt wurde doppelt so schnell)"); say("B half"); CHECK(song().bpm == doctest::Approx(g0.bpm / 2)); fix("Doppeltes Tempo (erkannt wurde halb so schnell)"); say("B double"); CHECK(song().bpm == doctest::Approx(g0.bpm)); CHECK(s.clip(ids[1])->d == doctest::Approx(d0)); CHECK(s.clip(ids[1])->off == doctest::Approx(off0));
      fix("Die Eins anklicken (erster Schlag eines Takts)"); { const auto r = v->laneArea(true); const double beat1 = std::round(v->beatOfTick(true, (v->overlapStart() + v->overlapEnd()) / 2) / 4) * 4 + 1; click(*v, { v->xOfTick(v->tickOfBeat(true, beat1)), (float)r.getCentreY() }); } wait(300); say("B one moved by one beat"); CHECK(tk::beatAt(song(), 0) != doctest::Approx(tk::beatAt(g0, 0)));
      nth("128 BPM", 0); CHECK(a.modalText().isNotEmpty()); keyRaw(kCtrlKey, true); keyRaw('a', true); keyRaw('a', false); keyRaw(kCtrlKey, false); type("127"); tap(kReturn); wait(300); say("B tempo typed 127"); CHECK(song().bpm == doctest::Approx(127));
      juce::ignoreUnused(t0); press(*v, "Abbrechen"); wait(300); MESSAGE("after Abbrechen: history " << a.history().joinIntoString(" | ").toStdString()); }
    { // song without a grid when the assistant opens: it analyses itself
      App a; auto& s = a.s; const auto ids = place(a, { fa, fb }); s.amend(Samples, [](tk::Project& p) { p.songs.clear(); }); s.edit("Marke", Playlist, [](tk::Project& p) { p.markers.push_back({ 0, "x" }); }); s.undo(); REQUIRE(s.redoLabel() == "Marke"); const auto top = s.undoLabel();
      auto* v = open(a, ids[0], ids[1]); for (int i = 0; i < 200 && v->analysing(); i++) wait(100); wait(400); MESSAGE("assistant analysed by itself: top undo '" << s.undoLabel().toStdString() << "' (was '" << top.toStdString() << "'), redo '" << s.redoLabel().toStdString() << "', songs " << s.p().songs.size()); CHECK(s.undoLabel() == top); CHECK(s.redoLabel() == "Marke"); }
}

namespace {
/** every kind through the assistant on full songs (no quiet intro or outro): beats, level and clicks of the rendered transition */
void judge(App& a, const Song& x, const Song& y, const std::vector<int64_t>& ids, tk::mix::Spec::Kind k, const std::string& tag) {
    auto& s = a.s; auto* v = open(a, ids[0], ids[1]); v->setKind(k); const double s0 = v->overlapStart(), s1 = v->overlapEnd(); const auto status = v->status().toStdString(); v->accept(); wait(300);
    const auto au = render(s.project()); const auto& p = s.p(); const tk::TempoMap map(p); const double bar = 384, sr = au.sampleRate;
    double from = std::max(0.0, std::floor(s0 / bar) - 2), to = std::ceil(s1 / bar) + 2; double mn = 0, mx = -200; for (double b = from; b < to; b++) { const double v2 = db(rms(au.l, sr, map.seconds(b * bar), map.seconds((b + 1) * bar))); if (b == from || v2 < mn) mn = v2; mx = std::max(mx, v2); }
    double peak = 0; for (float q : au.l) peak = std::max(peak, (double)std::abs(q)); const auto h = highs(au.l, sr, map.seconds(from * bar), map.seconds(to * bar)); const auto sy = sync(p, au, x.click, y.click, s0, s1);
    MESSAGE(tag << " " << std::string(tk::mix::kindName(k)) << ": " << (s1 - s0) / bar << " bars, tempo " << map.bpm(s0) << "->" << map.bpm(s1 + 1) << ", RMS/bar " << mn << ".." << mx << " dB, peak " << db(peak) << ", >12k " << db(h.peak) << " dB at bar " << map.tick(h.at) / bar << " | " << describe(sy).toStdString() << (status.empty() ? "" : " | status: " + status));
    s.undo(); wait(100);
}
Song full(Song q) { return q; }
}

TEST_CASE("ctrl-i: all eight kinds on full songs, rendered; bass swap measured per beat") {
    const Song x = kA, y = kB; const auto fa = write(x, "wav", 45, "full"), fb = write(y, "wav", 45, "full"); App a; auto& s = a.s; const auto ids = place(a, { fa, fb });
    for (int k = 0; k < (int)tk::mix::Spec::count; k++) judge(a, x, y, ids, (tk::mix::Spec::Kind)k, "122->128");
    auto* v = open(a, ids[0], ids[1]); v->setKind(tk::mix::Spec::BassSwap); const double s0 = v->overlapStart(), s1 = v->overlapEnd(); v->accept(); wait(300); const auto au = render(s.project()); const tk::TempoMap map(s.p());
    juce::String la, lb; for (double b = std::floor(s0 / 384) - 2; b < s1 / 384 + 2; b++) { double ea = 0, eb = 0; for (int q = 0; q < 4; q++) { const double t0 = map.seconds(b * 384 + q * 96 + 48), t1 = map.seconds(b * 384 + q * 96 + 48 + 40); ea += amp(au.l, au.sampleRate, bassHz(x), t0, t1) / 4; eb += amp(au.l, au.sampleRate, bassHz(y), t0, t1) / 4; } la << juce::String(db(ea), 0) << " "; lb << juce::String(db(eb), 0) << " "; }
    MESSAGE("overlap bars " << s0 / 384 << ".." << s1 / 384 << "; bass A per bar from 2 before: " << la.toStdString()); MESSAGE("bass B: " << lb.toStdString());
}

TEST_CASE("ctrl-i: chain of three songs, first transition redone; mp3; song twice; same track") {
    const auto fa = write(kA, "wav", 45, "full"), fb = write(kB, "wav", 45, "full"), fc = write(kC, "ogg", 45, "full");
    { App a; auto& s = a.s; const auto mp3 = write({ "Mp", 120, 0, false, 3000, 44100, 0 }, "mp3", 24, "mp3"); const auto n = s.p().clips.size(); const auto id = s.importAudio(mp3); MESSAGE("mp3 import on this system: " << (id.empty() ? "FAILS" : "works") << " (" << mp3.getSize() << " bytes)"); juce::ignoreUnused(n); }
    App a; auto& s = a.s; const auto ids = place(a, { fa, fb, fc });
    MESSAGE("three placed: A " << s.clip(ids[0])->t / 384 << " B " << s.clip(ids[1])->t / 384 << " C " << s.clip(ids[2])->t / 384 << " tracks " << s.clip(ids[0])->track << s.clip(ids[1])->track << s.clip(ids[2])->track << ", tempo " << s.p().tempo << ", C keeps file " << (int)(bool)s.p().sample(s.clip(ids[2])->sample)->file);
    auto apply = [&](int64_t x, int64_t y, tk::mix::Spec::Kind k, const char* tag) { auto* v = open(a, x, y); v->setKind(k); const auto st = v->status().toStdString(); v->accept(); wait(300); MESSAGE(tag << ": status '" << st << "', clips " << s.p().clips.size() << ", autos " << s.p().autos.size()); };
    apply(ids[0], ids[1], tk::mix::Spec::BassSwap, "A>B"); apply(ids[1], ids[2], tk::mix::Spec::Blend, "B>C"); apply(ids[0], ids[1], tk::mix::Spec::Filter, "A>B redone as filter");
    const auto au = render(s.project()); const tk::TempoMap map(s.p());
    for (auto [x, y, hx, hy, tag] : { std::tuple { ids[0], ids[1], kA.click, kB.click, "A>B" }, { ids[1], ids[2], kB.click, kC.click, "B>C" } }) { const auto* cx = s.clip(x); const auto* cy = s.clip(y); REQUIRE(cx); REQUIRE(cy); const double s0 = cy->t, s1 = cx->t + cx->d; const auto sy = sync(s.p(), au, hx, hy, s0, s1); MESSAGE(tag << " overlap bars " << s0 / 384 << ".." << s1 / 384 << ", tempo " << map.bpm(s0) << "->" << map.bpm(s1) << ": " << describe(sy).toStdString()); CHECK(sy.worstDiff < .005); }
    double end = 0; for (auto& c : s.p().clips) if (c.type == tk::PClip::Audio) end = std::max(end, c.t + c.d); juce::String lv; for (double b = 1; b < end / 384; b += 1) lv << juce::String(db(rms(au.l, au.sampleRate, map.seconds(b * 384), map.seconds((b + 1) * 384))), 0) << " "; MESSAGE("chain RMS per bar: " << lv.toStdString()); MESSAGE("chain >12k " << db(highs(au.l, au.sampleRate).peak) << " dB");
    const auto file = scratch().getChildFile("chain.taktwerk"); file.deleteFile(); REQUIRE(s.saveFile(file)); Session t; REQUIRE(t.openFile(file)); const auto bu = render(t.project()); REQUIRE(bu.l.size() == au.l.size()); double worst = 0; for (size_t i = 0; i < au.l.size(); i++) worst = std::max(worst, (double)std::abs(au.l[i] - bu.l[i])); MESSAGE("chain with ogg song after reload: max diff " << worst << ", " << file.getSize() / 1024 << " KB"); CHECK(worst < 1e-3); a.shot("chain");
    // the same song twice, and two songs on one track
    { App b; auto& z = b.s; const auto two = place(b, { fa, fa }); auto* v = open(b, two[0], two[1]); v->setKind(tk::mix::Spec::BassSwap); MESSAGE("same song twice: valid " << v->valid() << " overlap " << (v->overlapEnd() - v->overlapStart()) / 384 << " bars, status '" << v->status().toStdString() << "'"); b.shot("same-song", v); v->accept(); wait(300); int curves = 0; for (auto& c : z.p().clips) curves += (int)c.env.size(); MESSAGE("same song twice applied: clips " << z.p().clips.size() << ", curves " << curves); }
    { App b; auto& z = b.s; const auto two = place(b, { fa, fb }, 8, true); MESSAGE("same track: tracks " << z.clip(two[0])->track << " " << z.clip(two[1])->track); auto* v = open(b, two[0], two[1]); v->setKind(tk::mix::Spec::BassSwap); b.shot("same-track", v); MESSAGE("same track: overlap " << (v->overlapEnd() - v->overlapStart()) / 384 << " status '" << v->status().toStdString() << "'"); v->accept(); wait(300); const auto au2 = render(z.project()); const auto sy = sync(z.p(), au2, kA.click, kB.click, z.clip(two[1])->t, z.clip(two[0])->t + z.clip(two[0])->d); MESSAGE("same track applied: tracks " << z.clip(two[0])->track << " " << z.clip(two[1])->track << " | " << describe(sy).toStdString()); }
}

TEST_CASE("ctrl-i: curve chooser and editing a curve the assistant made") {
    const auto fa = write(kA), fb = write(kB); App a; auto& s = a.s; const auto ids = place(a, { fa, fb }); { auto* v = open(a, ids[0], ids[1]); v->setKind(tk::mix::Spec::BassSwap); v->accept(); wait(300); }
    auto& pl = a.pl(); pl.px = .08; pl.zy = 3.5f; pl.changed(~0u); wait(100); pl.fit(); pl.zy = 3.5f; pl.changed(~0u); wait(150); a.shot("curves-in-playlist");
    const auto ua = ids[0]; auto r = pl.clipRect(ua); REQUIRE(r.getWidth() > 0); const P chip(std::min(r.getRight(), (float)pl.getWidth() - 14) - 24, r.getY() + 8);
    const auto depth = a.depth(); click(pl, chip); wait(300); juce::StringArray all; for (int k = 0; k < juce::Desktop::getInstance().getNumComponents(); k++) collect(*juce::Desktop::getInstance().getComponent(k), all); MESSAGE("modal after chip click " << juce::ModalComponentManager::getInstance()->getNumModalComponents());
    { auto& d = juce::Desktop::getInstance(); auto* menu = d.getComponent(d.getNumComponents() - 1); if (menu != &a.m) a.shot("chooser-menu", menu); }
    juce::String bass; for (const auto& q : tk::clipParams()) if (q.id == "eqL") bass = str(q.name); REQUIRE(pick(bass + " •"_u)); wait(200); CHECK_MESSAGE(a.depth() == depth, "choosing a curve is not an edit"); a.shot("curve-bass-shown");
    const auto* c = s.clip(ua); const auto* e = tk::clipEnv(*c, "eqL"); REQUIRE(e); const int n = (int)e->pts.size(); juce::String pts; for (auto& q : e->pts) pts << "(" << juce::String(q.t / 384, 2) << "," << juce::String(q.v, 2) << ") "; MESSAGE("bass curve of A: " << pts.toStdString());
    int i = 1; const auto cr = pl.clipRect(ua); const float y0 = cr.getY() + PlaylistView::kHead + 5, y1 = cr.getBottom() - 5; const P from(cr.getX() + (float)(e->pts[(size_t)i].t * pl.px), y1 - e->pts[(size_t)i].v * (y1 - y0)); const float v0 = e->pts[(size_t)i].v; drag(pl, from, from + P(0, 30)); const auto* e2 = tk::clipEnv(*s.clip(ua), "eqL"); MESSAGE("after dragging point 1 down: v " << v0 << " -> " << e2->pts[(size_t)i].v << ", points " << n << " -> " << e2->pts.size() << ", top '" << s.undoLabel().toStdString() << "'"); CHECK(a.depth() == depth + 1); CHECK(e2->pts[(size_t)i].v != v0);
}

TEST_CASE("ctrl-i: unhappy material") {
    App a(1600, 1000, "cache3.json"); auto& s = a.s; scratch().getChildFile("cache3.json").deleteFile();
    auto timed = [](const std::function<void()>& f) { const auto t = juce::Time::getMillisecondCounterHiRes(); f(); return juce::Time::getMillisecondCounterHiRes() - t; };
    // no grid: a noise pad without any beat
    const auto pad = scratch().getChildFile("music/pad.wav"); { tk::Audio x; x.sampleRate = 44100; x.l.resize(44100 * 40); juce::Random rn(1); float lp = 0; for (auto& v : x.l) { lp += .01f * (rn.nextFloat() * 2 - 1 - lp); v = lp; } x.r = x.l; tk::writeWav(utf8(pad.getFullPathName()), x, 16); }
    const auto fa = write(kA);
    { const auto ids = place(a, { fa, pad }); const auto smp = s.clip(ids[1])->sample; const auto g = s.p().songs.count(smp) ? s.p().songs.at(smp) : tk::PSong(); MESSAGE("noise pad: bpm " << g.bpm << " warp " << (int)s.clip(ids[1])->warp);
      auto* v = open(a, ids[0], ids[1]); for (int i = 0; i < 100 && v->analysing(); i++) wait(100); v->setKind(tk::mix::Spec::BassSwap); MESSAGE("assistant with a song without beat: status '" << v->status().toStdString() << "' pending " << v->pending()); a.shot("no-grid", v); v->reject(); wait(200); s.open(tk::Project::empty()); wait(100); }
    // short, long, mono, 48 and 96 kHz, half and double time
    const auto shortF = write({ "Kurz", 120, 0, false, 3000, 44100, 0 }, "wav", 3);
    { const auto ids = place(a, { fa, shortF }); auto* v = open(a, ids[0], ids[1]); v->setKind(tk::mix::Spec::Blend); MESSAGE("6 s clip: valid " << v->valid() << " overlap " << (v->overlapEnd() - v->overlapStart()) / 384 << " status '" << v->status().toStdString() << "' songs " << s.p().songs.size()); a.shot("short", v); v->accept(); wait(200); render(s.project()); s.open(tk::Project::empty()); wait(100); }
    const auto longF = write({ "Lang", 126, 0, false, 5000, 44100, 0 }, "wav", 378, "long");
    { a.pl().px = .002; const double block = timed([&] { a.pl().dropFiles({ longF }, 0, 0); }); const double wall = timed([&] { for (int i = 0; i < 1200 && !s.p().songs.size(); i++) wait(100); }); if (a.modalText().isNotEmpty()) tap(kReturn); wait(200); MESSAGE("12 min song: drop blocks " << block << " ms, grid after " << wall << " ms, bpm " << (s.p().songs.size() ? s.p().songs.begin()->second.bpm : 0.0));
      const auto ua = s.p().clips[0].uid; a.pl().dropFiles({ fa }, 1, std::floor(s.clip(ua)->d / 384 - 8) * 384); for (int i = 0; i < 100 && s.p().songs.size() < 2; i++) wait(100); wait(200); const auto ub = s.p().clips.back().uid; TransitionView* v = nullptr; const double o = timed([&] { openTransitionHook(s, ua, ub); }); wait(200); v = a.tr(); REQUIRE(v); const double k = timed([&] { v->setKind(tk::mix::Spec::BassSwap); }); juce::Image img(juce::Image::RGB, v->getWidth(), v->getHeight(), true, juce::SoftwareImageType()); const double pt = timed([&] { juce::Graphics g(img); v->paintEntireComponent(g, true); }); MESSAGE("assistant on a 12 min song: open " << o << " ms, change kind " << k << " ms, repaint " << pt << " ms"); v->reject(); wait(200); s.open(tk::Project::empty()); wait(100); }
    longF.deleteFile();
    for (const auto& q : { Song { "Mono48", 124, 2, true, 3000, 48000, 0 }, Song { "Hi96", 124, 7, false, 5000, 96000, 0 } }) write(q, "wav", 45, "rates");
    { const Song m { "Mono48", 124, 2, true, 3000, 48000, 0 }, h { "Hi96", 124, 7, false, 5000, 96000, 0 }; const auto fm = scratch().getChildFile("rates/Mono48.wav"), fh = scratch().getChildFile("rates/Hi96.wav");
      // make the first one a true mono file
      { auto x = make(m, 45); juce::AudioBuffer<float> b(1, (int)x.l.size()); b.copyFrom(0, 0, x.l.data(), (int)x.l.size()); fm.deleteFile(); juce::WavAudioFormat w; std::unique_ptr<juce::OutputStream> out = fm.createOutputStream(); auto wr = w.createWriterFor(out, juce::AudioFormatWriterOptions().withSampleRate(48000).withNumChannels(1).withBitsPerSample(24)); REQUIRE(wr); wr->writeFromAudioSampleBuffer(b, 0, b.getNumSamples()); }
      const auto ids = place(a, { fm, fh }); MESSAGE("mono 48k: channels " << (s.p().sample(s.clip(ids[0])->sample)->ch[1].empty() ? 1 : 2) << " rate " << s.p().sample(s.clip(ids[0])->sample)->sampleRate << ", 96k rate " << s.p().sample(s.clip(ids[1])->sample)->sampleRate << ", bpm " << s.p().songs.at(s.clip(ids[0])->sample).bpm << " " << s.p().songs.at(s.clip(ids[1])->sample).bpm); judge(a, m, h, ids, tk::mix::Spec::BassSwap, "mono48+96k"); s.open(tk::Project::empty()); wait(100); }
    { const Song x { "Half", 87, 0, false, 3000, 44100, 0 }, y { "Double", 174, 7, false, 5000, 44100, 0 }; const auto f1 = write(x, "wav", 45, "half"), f2 = write(y, "wav", 89, "half"); const auto ids = place(a, { f1, f2 }); const auto g1 = s.p().songs.at(s.clip(ids[0])->sample), g2 = s.p().songs.at(s.clip(ids[1])->sample); MESSAGE("87/174: detected " << g1.bpm << " and " << g2.bpm << ", project " << s.p().tempo); auto* v = open(a, ids[0], ids[1]); v->setKind(tk::mix::Spec::Blend); MESSAGE("status '" << v->status().toStdString() << "', B rate " << s.p().clips[1].rate << " overlap " << (v->overlapEnd() - v->overlapStart()) / 384); a.shot("half-double", v); v->reject(); wait(200); judge(a, x, y, ids, tk::mix::Spec::Blend, "87+174"); s.open(tk::Project::empty()); wait(100); }
}

TEST_CASE("ctrl-i: project closed or clip removed while the analysis runs; groups") {
    const auto f1 = write({ "An1", 123, 4, true, 3000, 44100, 0 }, "wav", 180, "an"), f2 = write({ "An2", 127, 6, false, 5000, 44100, 0 }, "wav", 180, "an");
    scratch().getChildFile("cache4.json").deleteFile(); App a(1600, 1000, "cache4.json"); auto& s = a.s;
    a.pl().dropFiles({ f1 }, 0, 0); wait(100); s.open(tk::Project::empty()); wait(5000); MESSAGE("project closed during analysis: clips " << s.p().clips.size() << " songs " << s.p().songs.size() << " dialog '" << a.modalText().toStdString() << "' undo '" << s.undoLabel().toStdString() << "' dirty " << s.dirty()); CHECK(s.p().songs.empty()); CHECK(a.modalText().isEmpty()); noMenu();
    a.pl().dropFiles({ f2 }, 0, 0); wait(100); s.undo(); wait(5000); MESSAGE("drop undone during analysis: clips " << s.p().clips.size() << " songs " << s.p().songs.size() << " dialog '" << a.modalText().toStdString() << "' redo '" << s.redoLabel().toStdString() << "'"); CHECK(a.modalText().isEmpty()); s.redo(); wait(300); MESSAGE("redo after that: clips " << s.p().clips.size() << " songs " << s.p().songs.size() << " warp " << (s.p().clips.size() ? (int)s.p().clips[0].warp : -1));
    s.open(tk::Project::empty()); wait(100);
    // assistant closed / project closed while it analyses
    { const auto ids = place(a, { f1, f2 }); s.amend(Samples, [](tk::Project& p) { p.songs.clear(); }); openTransitionHook(s, ids[0], ids[1]); wait(50); REQUIRE(a.tr()); const bool busy = a.tr()->analysing(); const auto t = juce::Time::getMillisecondCounterHiRes(); tap(0xffc9); wait(100); MESSAGE("F12 while the assistant analyses (" << busy << "): closed " << (a.tr() == nullptr) << " after " << juce::Time::getMillisecondCounterHiRes() - t << " ms");
      openTransitionHook(s, ids[0], ids[1]); wait(50); s.open(tk::Project::empty()); wait(3000); MESSAGE("project closed while assistant analyses: window " << (a.tr() != nullptr) << " songs " << s.p().songs.size() << " undo '" << s.undoLabel().toStdString() << "'"); CHECK(a.tr() == nullptr); }
    // stems: a group of two tracks into a third song
    { const auto g1 = write({ "St1", 124, 0, false, 3000, 44100, 0 }, "wav", 45, "st"), g2 = write({ "St2", 124, 0, false, 7000, 44100, 0 }, "wav", 45, "st"), fb = write(kB, "wav", 45, "full");
      a.pl().dropFiles({ g1, g2 }, 0, 0); for (int i = 0; i < 100 && s.p().songs.empty(); i++) wait(100); wait(1000); if (a.modalText().isNotEmpty()) tap(kReturn); wait(300); REQUIRE(s.p().clips.size() == 2);
      juce::String g; for (auto& c : s.p().clips) g << "[group '" << str(c.group) << "' warp " << (int)c.warp << " t " << c.t / 384 << " song " << (int)s.p().songs.count(c.sample) << "] "; MESSAGE("stems dropped: " << g.toStdString() << "tempo " << s.p().tempo);
      const auto u1 = s.p().clips[0].uid; a.pl().dropFiles({ fb }, 4, 384 * 37); for (int i = 0; i < 100 && !s.p().songs.count(s.p().clips.back().sample); i++) wait(100); wait(300); const auto ub = s.p().clips.back().uid; auto* v = open(a, u1, ub); v->setKind(tk::mix::Spec::BassSwap); MESSAGE("stems into a song: status '" << v->status().toStdString() << "'"); a.shot("stems", v); v->accept(); wait(300);
      juce::String e; for (auto& c : s.p().clips) if (c.type == tk::PClip::Audio) { e << str(s.p().sample(c.sample)->name) << ": " << c.t / 384 << ".." << (c.t + c.d) / 384 << " fadeOut " << c.fadeOut / 384 << " curves "; for (auto& q : c.env) e << str(q.param).substring(0, 8) << " "; e << "; "; } MESSAGE("after apply: " << e.toStdString()); }
}

TEST_CASE("ctrl-i: sizes and paint times of the new views") {
    const auto fa = write(kA), fb = write(kB); App a; auto& s = a.s; const auto ids = place(a, { fa, fb }); auto* v = open(a, ids[0], ids[1]); v->setKind(tk::mix::Spec::BassSwap);
    auto paint = [](juce::Component& c, int reps) { juce::Image img(juce::Image::RGB, c.getWidth(), c.getHeight(), true, juce::SoftwareImageType()); const auto t = juce::Time::getMillisecondCounterHiRes(); for (int i = 0; i < reps; i++) { juce::Graphics g(img); c.paintEntireComponent(g, true); } return (juce::Time::getMillisecondCounterHiRes() - t) / reps; };
    for (auto [w, h] : { std::pair { 360, 480 }, { 560, 420 }, { 880, 560 }, { 1400, 800 } }) { v->setSize(w, h); wait(100); v->fit(); v->setKind(tk::mix::Spec::Filter); v->setKind(tk::mix::Spec::BassSwap); a.shot("assistant-" + juce::String(w), v); MESSAGE("assistant " << w << "x" << h << ": cached repaint " << paint(*v, 20) << " ms"); }
    v->setSize(880, 560); double k = 0; for (int i = 0; i < 16; i++) { const auto t = juce::Time::getMillisecondCounterHiRes(); v->setKind(i % 2 ? tk::mix::Spec::Blend : tk::mix::Spec::BassSwap); juce::Image img(juce::Image::RGB, 880, 560, true, juce::SoftwareImageType()); juce::Graphics g(img); v->paintEntireComponent(g, true); k += juce::Time::getMillisecondCounterHiRes() - t; } MESSAGE("assistant: change + full repaint " << k / 16 << " ms (a drag of B does this per mouse move)");
    v->accept(); wait(200); auto& pl = a.pl(); pl.setSize(1600, 900); pl.fit(); MESSAGE("playlist with transition 1600x900: " << paint(pl, 20) << " ms"); pl.zy = 3; pl.changed(~0u); MESSAGE("playlist zoomed rows with curves: " << paint(pl, 20) << " ms");
    for (auto [w, h] : { std::pair { 360, 400 }, { 900, 500 } }) { s.openPlugin({ "", -1, "", s.clip(ids[1])->sample, ids[1] }); wait(300); auto* ed = findChild<SampleEditor>(a.m); REQUIRE(ed); ed->setSize(w, h); wait(200); a.shot("editor-grid-" + juce::String(w), ed); MESSAGE("sample editor " << w << ": repaint " << paint(*ed, 10) << " ms"); tap(0xffc9); wait(200); }
    a.br().setSize(360, 700); a.shot("browser-360", &a.br()); MESSAGE("browser repaint " << paint(a.br(), 20) << " ms");
}

namespace {
/** the analysis with a chosen sureness, so that the clips follow the tempo whatever tk::st thinks */
struct Sure { decltype(ui::song::analyser) real = ui::song::analyser; Sure(float v) { ui::song::analyser = [v](const tk::Sample& x, std::function<bool(double)> f) { auto g = tk::st::analyseSong(x, std::move(f)); g.gridSure = v; return g; }; } ~Sure() { ui::song::analyser = real; } };
}

TEST_CASE("ctrl-i: stems stay together through a transition") {
    const Song p1 { "St1", 124, 0, false, 3000, 44100, 0 }, p2 { "St2", 124, 0, false, 7000, 44100, 0 }; const auto g1 = write(p1, "wav", 45, "st"), g2 = write(p2, "wav", 45, "st"), fb = write(kB, "wav", 45, "full");
    const Sure sure(.95f); App a; auto& s = a.s; a.pl().dropFiles({ g1, g2 }, 0, 0); wait(4000); if (a.modalText().isNotEmpty()) tap(kReturn); wait(300); REQUIRE(s.p().clips.size() == 2); CHECK_MESSAGE(!s.p().clips[0].group.empty(), "imported stems form a group"); CHECK(s.p().clips[0].group == s.p().clips[1].group); MESSAGE("stems dropped: warp " << (int)s.p().clips[0].warp << "/" << (int)s.p().clips[1].warp << ", grids " << (int)s.p().songs.size() << ", history " << a.history().joinIntoString(" | ").toStdString());
    const auto u1 = s.p().clips[0].uid, u2 = s.p().clips[1].uid; a.pl().dropFiles({ fb }, 4, 384 * 37); for (int i = 0; i < 100 && !s.p().songs.count(s.p().clips.back().sample); i++) wait(100); wait(400); const auto ub = s.p().clips.back().uid;
    auto* v = open(a, u1, ub); for (int i = 0; i < 100 && v->analysing(); i++) wait(100); v->setKind(tk::mix::Spec::BassSwap); v->accept(); wait(300); const auto au = render(s.project()); const auto* b = s.clip(ub);
    const auto sy = sync(s.p(), au, p1.click, p2.click, 384, b->t); MESSAGE("stem 1 against stem 2 before the transition: warp " << (int)s.clip(u1)->warp << "/" << (int)s.clip(u2)->warp << ", clip start " << s.clip(u1)->t << "/" << s.clip(u2)->t << " | " << describe(sy).toStdString()); CHECK(sy.worstDiff < .005);
    const auto sb = sync(s.p(), au, p2.click, kB.click, b->t, s.clip(u1)->t + s.clip(u1)->d); MESSAGE("stem 2 against the incoming song: " << describe(sb).toStdString() << ", stem 2 fadeOut " << s.clip(u2)->fadeOut << ", curves " << s.clip(u2)->env.size()); CHECK(sb.worstDiff < .005);
}

TEST_CASE("ctrl-i: small main window, grid drag in the sample editor, clip deleted under a preview") {
    const auto fa = write(kA), fb = write(kB);
    { App a(900, 560); const auto ids = place(a, { fa, fb }); auto* v = open(a, ids[0], ids[1]); auto* f = v->getParentComponent(); auto* ok = button(*v, "Übernehmen"_u); REQUIRE(ok); const auto r = a.m.getLocalArea(ok, ok->getLocalBounds()); MESSAGE("900x560 window: assistant frame " << f->getBounds().toString().toStdString() << ", Übernehmen at " << r.toString().toStdString()); a.shot("small-main-window"); CHECK(a.m.getLocalBounds().contains(r)); }
    { App a; auto& s = a.s; const auto ids = place(a, { fa, fb }); const auto smp = s.clip(ids[1])->sample; s.openPlugin({ "", -1, "", smp, ids[1] }); wait(300); auto* ed = findChild<SampleEditor>(a.m); REQUIRE(ed); auto& w = ed->waveArea(); press(*ed, "Raster"); if (auto* b = button(*ed, "Raster"); b && !b->getToggleState()) press(*ed, "Raster"); ed->setView(0, 8); wait(200);
      const auto g0 = s.p().songs.at(smp); const double beatSec = tk::secAt(g0, 4); const float x = (float)(beatSec / 8 * w.getWidth()); const auto top = s.undoLabel(); drag(w, { x, (float)w.getHeight() * .6f }, { x + (float)(.1 / 8 * w.getWidth()), (float)w.getHeight() * .6f }); wait(200); const auto g1 = s.p().songs.at(smp); a.shot("editor-grid-dragged");
      MESSAGE("dragging beat 4 by +100 ms: bpm " << g0.bpm << " -> " << g1.bpm << ", beat 4 at " << beatSec << " -> " << tk::secAt(g1, 4) << " s, marks " << g1.marks.size() << ", undo label '" << s.undoLabel().toStdString() << "' (was '" << top.toStdString() << "')"); s.undo(); wait(100); MESSAGE("one undo: beat 4 back at " << tk::secAt(s.p().songs.at(smp), 4)); }
    { App a; auto& s = a.s; const auto ids = place(a, { fa, fb }); auto* v = open(a, ids[0], ids[1]); v->setKind(tk::mix::Spec::BassSwap); s.edit("Clip löschen"_u, Playlist, [&](tk::Project& p) { ct::removeClips(p, { ids[1] }); }); wait(300); int curves = 0; for (auto& c : s.p().clips) curves += (int)c.env.size(); MESSAGE("B deleted under a preview: history " << a.history().joinIntoString(" | ").toStdString() << "; curves left on A " << curves << ", automation clips " << s.p().autos.size() << ", window " << (a.tr() != nullptr)); }
}

TEST_CASE("ctrl-i: two mp3 songs, transition, save, reload, render") {
    const auto fa = write(kA, "mp3", 45, "mp3"), fb = write(kB, "mp3", 45, "mp3"); App a; auto& s = a.s; const auto ids = place(a, { fa, fb }); { auto* v = open(a, ids[0], ids[1]); v->setKind(tk::mix::Spec::BassSwap); v->accept(); wait(300); }
    const auto au = render(s.project()); const auto sy = sync(s.p(), au, kA.click, kB.click, s.clip(ids[1])->t, s.clip(ids[0])->t + s.clip(ids[0])->d); MESSAGE("mp3: " << describe(sy).toStdString()); CHECK(sy.worstDiff < .005);
    const auto file = scratch().getChildFile("mp3.taktwerk"); file.deleteFile(); tap('s', true); juce::ignoreUnused(file); noMenu(); juce::ModalComponentManager::getInstance()->cancelAllModalComponents(); REQUIRE(s.saveFile(file)); Session t; REQUIRE(t.openFile(file)); const auto bu = render(t.project()); REQUIRE(bu.l.size() == au.l.size()); double worst = 0; for (size_t i = 0; i < au.l.size(); i++) worst = std::max(worst, (double)std::abs(au.l[i] - bu.l[i])); MESSAGE("mp3 reload: max diff " << worst << ", project file " << file.getSize() / 1024 << " KB, the two mp3 " << (fa.getSize() + fb.getSize()) / 1024 << " KB"); CHECK(worst < 1e-3);
}

namespace {
juce::String buttonsOutside(juce::Component& root, juce::Component& v) { juce::String out; std::function<void(juce::Component&)> f = [&](juce::Component& c) { if (!c.isVisible()) return; if (auto* b = dynamic_cast<juce::Button*>(&c)) { bool scrolled = false; for (auto* q = c.getParentComponent(); q && q != &v; q = q->getParentComponent()) scrolled |= dynamic_cast<juce::Viewport*>(q) != nullptr; const auto r = root.getLocalArea(&c, c.getLocalBounds()); if (!scrolled && (!root.getLocalBounds().contains(r) || r.getWidth() < 12 || r.getHeight() < 12)) out << "[" << b->getButtonText() << " " << r.toString() << "] "; } for (auto* k : c.getChildren()) f(*k); }; f(v); return out; }
juce::String clipsText(Session& s) { juce::String o; for (auto& c : s.p().clips) if (c.type == tk::PClip::Audio) { auto x = s.p().sample(c.sample); o << str(x ? x->name : "?") << " t " << juce::String(c.t / 384, 2) << " d " << juce::String(c.d / 384, 1) << " tr " << c.track << " warp " << (int)c.warp << " grp " << (c.group.empty() ? "-" : "g") << " env " << (int)c.env.size() << "; "; } return o; }
void modalDrop() { if (juce::ModalComponentManager::getInstance()->getNumModalComponents()) tap(kReturn); wait(300); }
}

TEST_CASE("ctrl-i2: assistant in a 900x560 and a 420 px window") {
    const auto fa = write(kA), fb = write(kB);
    for (auto [w, h] : { std::pair { 900, 560 }, { 420, 640 } }) {
        App a(w, h); const auto ids = place(a, { fa, fb }); auto* v = open(a, ids[0], ids[1]); wait(200); const auto out = buttonsOutside(a.m, *v); const auto la = v->laneArea(false), lb = v->laneArea(true);
        MESSAGE("window " << w << "x" << h << ": frame " << v->getParentComponent()->getBounds().toString().toStdString() << ", lanes " << la.getHeight() << "/" << lb.getHeight() << " px, buttons outside: " << out.toStdString()); a.shot("r2-assistant-" + juce::String(w)); CHECK(out.isEmpty()); CHECK(la.getHeight() > 20);
        press(*v, str(tk::mix::kindName(tk::mix::Spec::BassSwap))); a.shot("r2-assistant-" + juce::String(w) + "-bass"); press(*v, "Übernehmen"_u); wait(300); CHECK(a.tr() == nullptr); CHECK(a.s.undoLabel() == "Übergang"_u);
    }
}

TEST_CASE("ctrl-i2: Uebergang entfernen") {
    const auto fa = write(kA), fb = write(kB); App a; auto& s = a.s; const auto ids = place(a, { fa, fb }); const auto clean = render(s.project()); const auto n0 = s.p().clips.size(); const auto autos0 = s.p().autos.size();
    { auto* v = open(a, ids[0], ids[1]); CHECK(button(*v, "Übergang entfernen"_u) == nullptr); press(*v, str(tk::mix::kindName(tk::mix::Spec::BassSwap))); press(*v, "Übernehmen"_u); wait(300); }
    const auto applied = s.project(); auto* v = open(a, ids[0], ids[1]); wait(200); a.shot("r2-remove", v); press(*v, "Übergang entfernen"_u); wait(400);
    int env = 0; for (auto& c : s.p().clips) env += (int)c.env.size(); const auto au = render(s.project()); double worst = 0; for (size_t i = 0; i < std::min(au.l.size(), clean.l.size()); i++) worst = std::max(worst, (double)std::abs(au.l[i] - clean.l[i]));
    MESSAGE("removed: clips " << n0 << "->" << s.p().clips.size() << ", autos " << autos0 << "->" << s.p().autos.size() << ", curves " << env << ", window open " << (a.tr() != nullptr) << ", top '" << s.undoLabel().toStdString() << "', render vs before the transition: max diff " << worst << " length " << au.l.size() << "/" << clean.l.size() << " | " << clipsText(s).toStdString());
    CHECK(env == 0); CHECK(s.p().autos.size() == autos0); CHECK(s.p().clips.size() == n0); tap('z', true); wait(200); CHECK_MESSAGE(*s.project() == *applied, "one undo brings the transition back");
}

TEST_CASE("ctrl-i2: chain of three, first transition redone through the window") {
    const auto fa = write(kA, "wav", 45, "full"), fb = write(kB, "wav", 45, "full"), fc = write(kC, "wav", 45, "full"); App a; auto& s = a.s; const auto ids = place(a, { fa, fb, fc });
    auto apply = [&](int64_t x, int64_t y, tk::mix::Spec::Kind k, const char* tag) { auto* v = open(a, x, y); press(*v, str(tk::mix::kindName(k))); MESSAGE(std::string(tag) << ": status '" << v->status().toStdString() << "'"); press(*v, "Übernehmen"_u); wait(300); };
    apply(ids[0], ids[1], tk::mix::Spec::BassSwap, "A>B"); apply(ids[1], ids[2], tk::mix::Spec::Blend, "B>C"); const auto second = render(s.project()); const double cT = s.clip(ids[2])->t;
    apply(ids[0], ids[1], tk::mix::Spec::Filter, "A>B redone"); const auto au = render(s.project()); const tk::TempoMap map(s.p()); MESSAGE(clipsText(s).toStdString() << " autos " << s.p().autos.size() << ", C moved " << (s.clip(ids[2])->t - cT) / 384 << " bars");
    for (auto [x, y, hx, hy, tag] : { std::tuple { ids[0], ids[1], kA.click, kB.click, "A>B" }, { ids[1], ids[2], kB.click, kC.click, "B>C" } }) { const auto* cx = s.clip(x); const auto* cy = s.clip(y); REQUIRE(cx); REQUIRE(cy); const auto sy = sync(s.p(), au, hx, hy, cy->t, cx->t + cx->d); MESSAGE(std::string(tag) << " bars " << cy->t / 384 << ".." << (cx->t + cx->d) / 384 << " " << describe(sy).toStdString()); CHECK(sy.n > 2); CHECK(sy.worstDiff < .005); }
    MESSAGE("peak " << db([&] { double m = 0; for (float q : au.l) m = std::max(m, (double)std::abs(q)); return m; }()) << " dB, >12k " << db(highs(au.l, au.sampleRate).peak) << " dB"); juce::ignoreUnused(second, map);
}

TEST_CASE("ctrl-i2: two finished songs dropped together") {
    const Sure sure(.95f); scratch().getChildFile("cache.json").deleteFile();
    const auto fa = write(kA, "wav", 45, "full"), fb = write(kB, "wav", 45, "full");
    { App a; auto& s = a.s; a.pl().px = .02; a.pl().changed(~0u); a.pl().filesDropped({ fa.getFullPathName(), fb.getFullPathName() }, (int)a.pl().at(0, .5).x, (int)a.pl().at(0, .5).y); wait(300); CHECK(a.modalText().isEmpty()); for (int i = 0; i < 200 && s.p().songs.size() < 2; i++) wait(100); wait(800); modalDrop();
      MESSAGE("different length: " << clipsText(s).toStdString() << "tempo " << s.p().tempo << ", history " << a.history().joinIntoString(" | ").toStdString()); a.shot("r2-two-songs"); REQUIRE(s.p().clips.size() == 2); { const auto au = render(s.project()); const tk::TempoMap map(s.p()); const double s0 = s.p().clips[1].t, s1 = s.p().clips[0].t + s.p().clips[0].d; double pk = 0; for (float q : au.l) pk = std::max(pk, (double)std::abs(q)); MESSAGE("overlap " << (s1 - s0) / 384 << " bars, RMS alone " << db(rms(au.l, au.sampleRate, map.seconds(s0 - 4 * 384), map.seconds(s0))) << " dB, in the overlap " << db(rms(au.l, au.sampleRate, map.seconds(s0), map.seconds(s1))) << " dB, peak " << db(pk) << " dB, fades " << s.p().clips[0].fadeOut / 384 << "/" << s.p().clips[1].fadeIn / 384 << " | " << describe(sync(s.p(), au, kA.click, kB.click, s0, s1)).toStdString()); } CHECK(s.p().clips[0].group.empty()); CHECK(s.p().clips[0].warp); CHECK(s.p().clips[1].warp); s.undo(); s.undo(); CHECK(s.p().clips.empty()); }
    // within two seconds of each other: the program asks
    const auto g = write({ "Gleich", 122, 0, false, 5000, 44100, .9 }, "wav", 45, "full");
    { App a; auto& s = a.s; a.pl().filesDropped({ fa.getFullPathName(), g.getFullPathName() }, (int)a.pl().at(0, .5).x, (int)a.pl().at(0, .5).y); wait(600); juce::StringArray all; for (int k = 0; k < juce::Desktop::getInstance().getNumComponents(); k++) collect(*juce::Desktop::getInstance().getComponent(k), all); MESSAGE("nearly equal length: popup " << (int)all.contains("Als einzelne Songs") << ", clips " << s.p().clips.size());
      REQUIRE(pick("Als einzelne Songs")); for (int i = 0; i < 200 && s.p().songs.size() < 2; i++) wait(100); wait(800); modalDrop(); MESSAGE("as songs: " << clipsText(s).toStdString()); REQUIRE(s.p().clips.size() == 2); CHECK(s.p().clips[0].group.empty()); }
}

TEST_CASE("ctrl-i2: Raster pruefen, key shown as vermutlich") {
    const auto real = ui::song::analyser; ui::song::analyser = [](const tk::Sample& x, std::function<bool(double)> f) { auto g = tk::st::analyseSong(x, std::move(f)); g.gridSure = .5f; g.keySure = .5f; return g; };
    const auto fa = write({ "Zweifel", 122, 9, true, 3000, 44100, 0 }, "wav", 45, "doubt"), fb = write({ "Vielleicht", 128, 1, true, 5000, 44100, 0 }, "wav", 45, "doubt"); scratch().getChildFile("cache5.json").deleteFile();
    { App a(1600, 1000, "cache5.json"); auto& s = a.s; int played = 0; s.previewSample = [&](tk::SamplePtr) { played++; }; s.stopPreview = [] {}; juce::String told; const auto toast = s.toast; s.toast = [&told, toast](const juce::String& t) { told << t << " / "; toast(t); };
      a.br().addFolder(fa.getParentDirectory()); wait(300); a.pl().px = .03; a.pl().changed(~0u); a.pl().dropFiles({ fa }, 0, 0); for (int i = 0; i < 200 && s.p().songs.empty(); i++) wait(100); wait(800); MESSAGE("after drop: dialog '" << a.modalText().toStdString() << "', " << clipsText(s).toStdString() << "toast '" << told.toStdString() << "'"); modalDrop(); a.shot("r2-check-playlist");
      REQUIRE(s.p().clips.size() == 1); CHECK_FALSE(s.p().clips[0].warp); const auto uid = s.p().clips[0].uid; const auto note = a.pl().checkRect(uid); CHECK_MESSAGE(!note.isEmpty(), "note in the clip");
      a.br().select("f:" + fa.getFullPathName(), false); for (int i = 0; i < 100 && a.br().analysing(); i++) wait(100); wait(300); const auto* info = a.br().info("f:" + fa.getFullPathName()); MESSAGE("browser info " << (info != nullptr) << ", key text '" << ui::song::keyText(9, true, .5f).toStdString() << "'"); a.shot("r2-check-browser", &a.br());
      { const auto rr = a.pl().checkRect(uid); const auto cv = a.pl().canvasComponent().getPosition().toFloat(); const auto cr = a.pl().clipRect(uid); P where = rr.getCentre(); if (!cr.expanded(2).contains(where)) where += cv; const auto t0 = juce::Time::getMillisecondCounterHiRes(); click(a.pl(), where); wait(500); auto* ed = findChild<SampleEditor>(a.m); MESSAGE("click on the note: editor " << (ed != nullptr) << ", preview started " << played << " after " << juce::Time::getMillisecondCounterHiRes() - t0 << " ms"); REQUIRE(ed); a.shot("r2-check-editor"); a.shot("r2-check-editor-window", ed);
        MESSAGE("selection " << ed->selStart() << ".." << ed->selEnd() << " s, button Passt " << (button(*ed, "Passt") != nullptr)); CHECK(played > 0); CHECK(ed->selEnd() - ed->selStart() > 8); const auto top = s.undoLabel(); press(*ed, "Passt"); wait(400); MESSAGE("after Passt: " << clipsText(s).toStdString() << "top '" << s.undoLabel().toStdString() << "', note still there " << (int)!a.pl().checkRect(uid).isEmpty() << ", gridSure " << s.p().songs.at(s.clip(uid)->sample).gridSure); CHECK(s.clip(uid)->warp); CHECK(a.pl().checkRect(uid).isEmpty()); tap(0xffc9); wait(200); s.undo(); CHECK_FALSE(s.clip(uid)->warp); s.redo(); }
      a.pl().dropFiles({ fb }, 1, 384 * 36); for (int i = 0; i < 200 && s.p().songs.size() < 2; i++) wait(100); wait(800); modalDrop(); auto* v = open(a, s.p().clips[0].uid, s.p().clips[1].uid); wait(300); a.shot("r2-doubt-assistant", v); v->setKind(tk::mix::Spec::BassSwap); MESSAGE("assistant with a doubtful B: status '" << v->status().toStdString() << "', match '" << ui::song::match(s.p().songs.begin()->second, s.p().songs.rbegin()->second).text << "', B warp after preview " << (int)s.p().clips[1].warp << ", Raster button " << (button(*v, "Raster prüfen"_u) != nullptr)); v->reject(); }
    ui::song::analyser = real;
}

TEST_CASE("ctrl-i2: rescued project after damage, new project has a master limiter") {
    const auto fa = write(kA, "wav", 45, "full"), fb = write(kB, "wav", 45, "full"); const auto file = scratch().getChildFile("damaged.taktwerk"); file.deleteFile();
    { App a; const auto ids = place(a, { fa, fb }); juce::ignoreUnused(ids); REQUIRE(a.s.saveFile(file)); }
    for (const char* how : { "a few bytes overwritten", "cut off at 60 %" }) {
        MESSAGE("case: " << std::string(how) << ", file " << file.getSize());
        juce::MemoryBlock d; const auto bad = scratch().getChildFile("bad.taktwerk"); file.copyFileTo(bad); REQUIRE(bad.loadFileAsData(d)); if (std::string(how) == "cut off at 60 %") d.setSize(d.getSize() * 6 / 10); else for (size_t i = d.getSize() / 3; i < d.getSize() / 3 + 64; i++) d[i] = (char)~d[i]; bad.replaceWithData(d.getData(), d.getSize()); const auto size = bad.getSize();
        App a; auto& s = a.s; juce::String box;
        // the rescue box runs a loop of its own inside openFile: look at it and close it from a timer
        juce::Timer::callAfterDelay(1500, [&, how] { box = a.modalText(); a.shot("r2-rescue"); if (auto* w = juce::Component::getCurrentlyModalComponent()) { a.shot("r2-rescue-box-" + juce::String(how).substring(0, 3), w); w->exitModalState(1); } });
        const bool ok = s.openFile(bad); wait(2000);
        MESSAGE(std::string(how) << ": opened " << (int)ok << ", dialog '" << box.toStdString() << "', clips " << s.p().clips.size() << " samples " << s.p().samples.size() << ", file name after open '" << s.file().getFileName().toStdString() << "', dirty " << (int)s.dirty());
        if (ok && !box.isEmpty()) { CHECK(s.file() == juce::File()); CHECK(s.dirty()); tap('s', true); wait(500); MESSAGE("ctrl+s after rescue: dialog '" << a.modalText().toStdString() << "' " << juce::ModalComponentManager::getInstance()->getNumModalComponents() << " modal, damaged file size " << bad.getSize() << " was " << size); CHECK(bad.getSize() == size); render(s.project()); }
    }
    { App a; auto& s = a.s; tap('n', true); wait(400); if (a.modalText().isNotEmpty()) tap(kReturn); wait(300); const auto& m = s.p().inserts.at(0); juce::String fx; for (auto& f : m.fx) fx << (f.type.empty() ? "-" : str(f.type)) << (f.type.empty() ? "" : (f.on ? "(on)" : "(off)")) << " "; MESSAGE("ctrl+n: master slots " << fx.toStdString() << ", dirty " << (int)s.dirty() << ", title '" << str(s.p().title).toStdString() << "'"); CHECK(fx.contains("limiter(on)")); CHECK_FALSE(s.dirty());
      // hot material through the new master
      a.pl().dropFiles({ fa }, 0, 0); a.pl().dropFiles({ fa }, 1, 0); wait(3000); modalDrop(); const auto au = render(s.project()); double pk = 0; for (float q : au.l) pk = std::max(pk, (double)std::abs(q)); MESSAGE("two copies on top of each other through the new project: peak " << db(pk) << " dB"); CHECK(pk <= 1.0); }
}
#endif
