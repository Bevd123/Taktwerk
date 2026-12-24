// Child components of the playlist.
#pragma once
#include "views/PlaylistView.h"

namespace ui {
inline constexpr const char* kAudioColour = "#6f9fa8";
inline juce::Colour mix(juce::Colour a, float amount, juce::uint32 b) { return a.interpolatedWith(juce::Colour(b), amount); }

struct PlaylistView::Canvas : juce::Component {
    PlaylistView& v; explicit Canvas(PlaylistView& x) : v(x) { setOpaque(true); }
    void paint(juce::Graphics& g) override { v.paintCanvas(g); }
    void mouseDown(const juce::MouseEvent& e) override { v.down(e); } void mouseDrag(const juce::MouseEvent& e) override { v.drag(e); } void mouseUp(const juce::MouseEvent& e) override { v.up(e); }
    void mouseMove(const juce::MouseEvent& e) override { v.hover(e); } void mouseDoubleClick(const juce::MouseEvent& e) override { v.doubleClick(e); } void mouseExit(const juce::MouseEvent&) override { v.ghost.reset(); v.hot = {}; v.repaintCanvas(); }
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override { v.wheel(e, w); }
    void mouseMagnify(const juce::MouseEvent& e, float k) override { v.zoomAt(k, e.position.x); }
};
struct PlaylistView::Over : juce::Component {
    PlaylistView& v; explicit Over(PlaylistView& x) : v(x) { setInterceptsMouseClicks(false, false); }
    void paint(juce::Graphics& g) override { v.paintOver(g); }
};
struct PlaylistView::Head : juce::Component {
    juce::Colour colour; explicit Head(juce::Colour c) : colour(c) { setInterceptsMouseClicks(false, false); setOpaque(true); }
    void paint(juce::Graphics& g) override { g.fillAll(colour); }
};
/** patterns, audio and automations that can be put into the playlist */
struct PlaylistView::Sources : juce::Component {
    struct Item { tk::PClip::Type type; std::string id; juce::String name; juce::Colour colour; };
    static constexpr int kTabs = 28, kItem = 42;
    PlaylistView& v; std::vector<std::unique_ptr<Btn>> tabs; Btn add; int scroll = 0; bool dragging = false;
    explicit Sources(PlaylistView&);
    std::vector<Item> items() const; void paint(juce::Graphics&) override; void resized() override; void refresh();
    int indexAt(int y) const; void mouseDown(const juce::MouseEvent&) override; void mouseDrag(const juce::MouseEvent&) override; void mouseDoubleClick(const juce::MouseEvent&) override;
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void addNew(); void importDialog(); void open(const Item&);
};
struct PlaylistView::Panel : juce::Component {
    PlaylistView& v; juce::String title; Btn close;
    Panel(PlaylistView&, const juce::String& title, int w, int h);
    void paint(juce::Graphics&) override; void resized() override;
    virtual void body(juce::Rectangle<int>) {} virtual void refresh() {} virtual bool stale() const { return false; }
};
struct PlaylistView::Props : Panel {
    int64_t clip; juce::Slider gain, pitch, rate, fadeIn, fadeOut; juce::ComboBox insert, shape; Btn stretch, reverse, fitTempo; std::unique_ptr<Session::Gesture> g;
    Props(PlaylistView&, int64_t clip); void body(juce::Rectangle<int>) override; void refresh() override; bool stale() const override; void paint(juce::Graphics&) override;
    void set(ct::AudioProp, double); void askTempo();
};
struct PlaylistView::Shapes : Panel {
    std::string autoId; double off, len; juce::ComboBox shape, period; juce::Slider lo, hi, phase, duty; Btn dice, ok; uint32_t seed = 1;
    Shapes(PlaylistView&, const std::string&, double off, double len); void body(juce::Rectangle<int>) override; void paint(juce::Graphics&) override; bool stale() const override;
    ct::Points points() const; void apply();
};
struct PlaylistView::Scale : Panel {
    std::string autoId; juce::Slider lo, hi; Btn ok;
    Scale(PlaylistView&, const std::string&); void body(juce::Rectangle<int>) override; void paint(juce::Graphics&) override; bool stale() const override; void apply();
};
} // namespace ui
