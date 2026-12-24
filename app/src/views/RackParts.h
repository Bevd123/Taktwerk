// Parts of the Channel Rack: one channel row, the per-step graph editor and the arpeggiator / echo panel.
#pragma once
#include "RackSteps.h"
#include "RackView.h"
namespace ui::rack {
constexpr int kRowH = 34, kGraphH = 92, kBarH = 36, kArpH = 342;
inline juce::Colour ramp(juce::Colour c, float v) { return c.interpolatedWith(juce::Colour(0xff2a262c), juce::jlimit(0.f, 1.f, (1 - v) * .5f)); }

class Row final : public juce::Component, public juce::TooltipClient {
public:
    Row(RackView&, std::string id);
    void paint(juce::Graphics&) override; void resized() override; juce::String getTooltip() override;
    void mouseDown(const juce::MouseEvent&) override; void mouseDrag(const juce::MouseEvent&) override; void mouseUp(const juce::MouseEvent&) override; void mouseMove(const juce::MouseEvent&) override; void mouseExit(const juce::MouseEvent&) override; void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void sync(); void place(); void refreshKnobs(); void light(float level); void stepChanged(int from, int to); void headChanged(double from, double to);
    bool isRoll() const { return roll; } float level() const { return lit; }
    const std::string id;
    // hit zones, x in row coordinates
    enum Zone { None, Led, Ins, Name, Act, Steps };
    juce::Rectangle<int> zone(Zone) const; Zone zoneAt(juce::Point<int>) const; int stepAt(float x) const;
private:
    void paintSteps(juce::Graphics&, const tk::PChannel&); void paintRoll(juce::Graphics&, const tk::PChannel&); const std::vector<tk::PNote>* notes() const;
    RackView& r; Knob pan, vol; std::unique_ptr<Session::Gesture> g; Zone down = None, hover = None;
    int lastStep = 0, insert0 = 0; bool paintOn = true, dragged = false, roll = false; float lit = 0, panFrom = 0; size_t signature = 0; std::string pat;
};

class Graph final : public juce::Component {
public:
    explicit Graph(RackView&);
    void paint(juce::Graphics&) override; void resized() override; void mouseDown(const juce::MouseEvent&) override; void mouseDrag(const juce::MouseEvent&) override; void mouseUp(const juce::MouseEvent&) override; void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void sync();
private:
    struct Prop { const char* name; float lo, hi, def; }; static const Prop kProps[4];
    float read(const tk::PNote&) const; juce::String describe(float) const; void write(int fromStep, float fromY, int toStep, float toY); float valueAt(float y) const; float yOf(float value) const;
    RackView& r; std::unique_ptr<Btn> tabs[4]; std::unique_ptr<Session::Gesture> g; std::string channel, pattern; int prevStep = 0; float prevY = 0, fixY = -1; double len0 = 0;
};

class ArpPanel final : public juce::Component {
public:
    ArpPanel(RackView&, std::string id);
    void paint(juce::Graphics&) override; void resized() override; void refresh();
    const std::string id;
private:
    RackView& r; std::vector<std::unique_ptr<juce::Component>> controls; Btn close;
};
} // namespace ui::rack
