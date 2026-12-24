// Child components and helper types shared by the PianoRoll*.cpp files.
#pragma once
#include "PianoRoll.h"

namespace ui {
std::string altTool(int upperCaseChar);                                             // tool id of an Alt shortcut, "" if none

/** the whole stage: ruler, keyboard, grid, notes, event lane. Buffered, so the playhead costs a blit */
struct PianoRoll::Canvas : juce::Component, juce::SettableTooltipClient {
    PianoRoll& r; explicit Canvas(PianoRoll& x) : r(x) { setBufferedToImage(true); setOpaque(true); }
    void paint(juce::Graphics& g) override { r.paintCanvas(g); }
    void mouseDown(const juce::MouseEvent& e) override { r.down(e); } void mouseDrag(const juce::MouseEvent& e) override { r.drag(e); } void mouseUp(const juce::MouseEvent& e) override { r.up(e); }
    void mouseMove(const juce::MouseEvent& e) override { r.hover(e); } void mouseExit(const juce::MouseEvent&) override { r.leave(); } void mouseDoubleClick(const juce::MouseEvent& e) override { r.dbl(e); }
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override { r.wheel(e, w); }
    void mouseMagnify(const juce::MouseEvent& e, float f) override { r.zoomAt(e.position.x, e.position.y, f, 1); }
};
/** overview that doubles as horizontal scrollbar and zoom handle */
struct PianoRoll::Mini : juce::Component, juce::SettableTooltipClient {
    PianoRoll& r; explicit Mini(PianoRoll& x) : r(x) { setBufferedToImage(true); setOpaque(true); setTooltip("Übersicht: ziehen verschiebt, Ränder ziehen zoomt"_u); setMouseCursor(juce::MouseCursor::DraggingHandCursor); }
    void paint(juce::Graphics& g) override { r.paintMini(g); }
    void mouseDown(const juce::MouseEvent& e) override { r.miniDown(e); } void mouseDrag(const juce::MouseEvent& e) override { r.miniDrag(e); }
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override { r.wheel(e.getEventRelativeTo(&r.canvas()).withNewPosition(juce::Point<float>((float)r.keyWidth() + e.position.x, 2)), w); }
};
/** marquee, lit keys, hover row, lines */
struct PianoRoll::Overlay : juce::Component {
    PianoRoll& r; explicit Overlay(PianoRoll& x) : r(x) { setInterceptsMouseClicks(false, false); }
    void paint(juce::Graphics& g) override { r.paintOverlay(g); }
};
struct PianoRoll::Head : juce::Component {
    bool running = false; Head() { setInterceptsMouseClicks(false, false); }
    void paint(juce::Graphics& g) override { g.setColour(col::acc.withAlpha(running ? 1.f : .7f)); g.fillRect(5.5f, 0.f, 1.5f, (float)getHeight()); juce::Path p; p.addTriangle(0, 0, 13, 0, 6.25f, 11); g.fillPath(p); }
};
/** one drag from mouse down to mouse up. Destroying it keeps the result, cancel() restores the start */
struct PianoRoll::Op {
    std::function<void(const Pt&)> move; std::function<void(float, float)> raw; std::function<void(bool)> end; std::function<void()> abort;
    std::unique_ptr<Session::Gesture> g; juce::MouseCursor cursor { juce::MouseCursor::NormalCursor }; bool scrolls = false;
    void cancel() { if (abort) abort(); if (g) g->cancel(); }
};
struct PianoRoll::ToolPanel : juce::Component {
    struct Ctl { std::string id; juce::String name; enum Kind { Value, Choice, Toggle, Seed } kind = Value; double min = 0, max = 1, def = 0, step = 0; std::vector<std::pair<juce::String, double>> opts; std::function<juce::String(double)> fmt; };
    struct Row { std::unique_ptr<juce::Component> a; std::unique_ptr<juce::Label> value; int y = 0; };
    PianoRoll& r; std::string tool, context, pattern, channel; std::vector<Ctl> ctl; std::map<std::string, double> o; std::vector<Row> rows; bool busy = false, gen = false, had = false; juce::String title, note;
    std::unique_ptr<Session::Gesture> g; std::map<std::string, std::vector<tk::PNote>> base; std::vector<tk::PNote> src; std::vector<std::pair<std::string, int>> kit; int role = -1;
    int ctxBars = 1; double ctxBar = 384, ctxEnd = 0; std::unordered_set<int64_t> selBefore; std::unique_ptr<juce::Component> labelLayer; juce::Viewport view; juce::Component body; Btn cancel { nullptr, "Abbrechen", "", {} }, apply { nullptr, "Übernehmen"_u, "", {} };
    explicit ToolPanel(PianoRoll&); void build(); void run(); void set(const std::string&, double); void place(PianoRoll&); void resized() override; void paint(juce::Graphics&) override; void mouseDown(const juce::MouseEvent&) override {}
};
struct PianoRoll::Props : juce::Component {
    PianoRoll& r; int64_t uid; std::vector<int64_t> ids; juce::Component box; ValueBar vel, pan, fine; juce::Label velV, panV, fineV; juce::TextEditor key, start, length; juce::ToggleButton slide { "Slide-Note" }, mute { "Stumm" };
    Btn cancel { nullptr, "Abbrechen", "", {} }, del { "trash", "Löschen"_u, "", {} }, okay { nullptr, "OK", "", {} }; juce::String title; juce::Rectangle<int> panelArea;
    Props(PianoRoll&, const tk::PNote&, std::vector<int64_t>); void resized() override; void paint(juce::Graphics&) override; void mouseDown(const juce::MouseEvent& e) override { if (!panelArea.contains(e.getPosition())) r.closeProps(0); }
};
} // namespace ui
