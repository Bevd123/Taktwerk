// Drives views with synthetic mouse and key events and writes screenshots. Run with: xvfb-run -a build/<you>/app/tk-ui-tests -sf='*test_<yours>*'
#pragma once
#include "../../libs/doctest.h"
#include "Kit.h"
struct Driver {
    juce::Component& root; juce::Component* target = nullptr; juce::Point<float> down; juce::ModifierKeys mods; juce::Time t0; bool dragged = false; int clicks = 1;
    explicit Driver(juce::Component& r) : root(r) { root.setVisible(true); }
    juce::MouseEvent ev(juce::Component* c, juce::Point<float> p, juce::ModifierKeys m) { auto src = juce::Desktop::getInstance().getMainMouseSource(); const auto q = c->getLocalPoint(&root, p), d = c->getLocalPoint(&root, down); return { src, q, m, juce::MouseInputSource::defaultPressure, 0, 0, 0, 0, c, c, juce::Time::getCurrentTime(), d, t0, clicks, dragged }; }
    void press(juce::Point<float> p, juce::ModifierKeys m = juce::ModifierKeys::leftButtonModifier) { down = p; mods = m; dragged = false; t0 = juce::Time::getCurrentTime(); target = root.getComponentAt(p); REQUIRE(target != nullptr); target->mouseDown(ev(target, p, m)); }
    void moveTo(juce::Point<float> p) { dragged = true; if (target) target->mouseDrag(ev(target, p, mods)); }
    void release(juce::Point<float> p) { auto* t = target; target = nullptr; if (t) t->mouseUp(ev(t, p, mods)); pump(); }
    void click(juce::Point<float> p, juce::ModifierKeys m = juce::ModifierKeys::leftButtonModifier) { press(p, m); release(p); }
    void doubleClick(juce::Point<float> p) { click(p); clicks = 2; press(p); auto* c = root.getComponentAt(p); c->mouseDoubleClick(ev(c, p, mods)); release(p); clicks = 1; }
    void drag(juce::Point<float> a, juce::Point<float> b, juce::ModifierKeys m = juce::ModifierKeys::leftButtonModifier, int steps = 8) { press(a, m); for (int i = 1; i <= steps; i++) moveTo(a + (b - a) * ((float)i / (float)steps)); release(b); }
    void hover(juce::Point<float> p) { auto* c = root.getComponentAt(p); if (c) { mods = {}; c->mouseMove(ev(c, p, {})); } }
    void wheel(juce::Point<float> p, float dy, juce::ModifierKeys m = {}, float dx = 0) { auto* c = root.getComponentAt(p); if (c) c->mouseWheelMove(ev(c, p, m), { dx, dy, false, false, false }); }
    static void pump(int ms = 1) { if (auto* m = juce::MessageManager::getInstanceWithoutCreating()) m->runDispatchLoopUntil(ms); }
    /** env SHOTS=<dir> saves PNGs */
    void shot(const juce::String& name, float scale = 1) { const char* d = std::getenv("SHOTS"); if (!d) return; juce::File f(juce::String(d) + "/" + name + ".png"); f.getParentDirectory().createDirectory(); f.deleteFile(); juce::FileOutputStream o(f); juce::PNGImageFormat().writeImageToStream(root.createComponentSnapshot(root.getLocalBounds(), true, scale), o); }
};
/** session with a demo and a silent engine; advance() runs the engine as if a device pulled audio */
struct Rig { ui::Session s; explicit Rig(const char* demo = "nachtfahrt") { s.setEngine(std::make_unique<tk::Engine>(44100, 0)); if (demo) REQUIRE(s.openFile(juce::File(ui::str(tk::assetsDir())).getChildFile("demos/" + juce::String(demo) + ".json"))); } void advance(double sec) { std::vector<float> l(512), r(512); for (int n = (int)(sec * 44100); n > 0; n -= 512) s.engine()->process(l.data(), r.data(), 512); } };
