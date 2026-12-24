// Channel Rack: step sequencer, channel strip, per-step graph editor, drag & drop and channel commands (js/views/rack.js).
// The class is visible so that tests can call the commands behind the menus.
#pragma once
#include "../Kit.h"
#include "tk/stems.h"
namespace ui::rack {
class Row; class Graph; class ArpPanel;
class RackView final : public View, public juce::DragAndDropTarget, public juce::FileDragAndDropTarget, private juce::ScrollBar::Listener {
public:
    explicit RackView(Session&); ~RackView() override;
    void paint(juce::Graphics&) override; void resized() override; void changed(uint32_t) override; bool key(const juce::KeyPress&) override; void frame(double tick, bool playing) override;

    // channel commands, one undo step each
    std::string addChannel(const std::string& type, int at = -1, int preset = -1); std::string addSample(const std::string& sampleId, int at = -1);
    void replaceInstrument(const std::string& id, const std::string& type, int preset = -1); void useSample(const std::string& id, const std::string& sampleId);
    void deleteChannel(const std::string& id); void cloneChannel(const std::string& id, bool withNotes); void moveChannel(const std::string& id, int to /* insert position */); void nudge(const std::string& id, int dir);
    void routeToFreeInsert(const std::string& id); void setInsert(const std::string& id, int insert); void toggleMute(const std::string& id); void solo(const std::string& id); void select(const std::string& id);
    void rename(const std::string& id, const juce::String&); void setColour(const std::string& id, const std::string&); void setCut(const std::string& id, int group);
    void importFiles(const juce::StringArray&, const std::string& onto = {}, int at = -1);
    // notes of one channel in the current pattern
    void fill(const std::string& id, int every, int offset = 0); void clearNotes(const std::string& id); void rotate(const std::string& id, int steps); void randomise(const std::string& id, float density, uint32_t seed = 0);
    void copyNotes(const std::string& id); void cutNotes(const std::string& id); void pasteNotes(const std::string& id); void toggleStep(const std::string& id, int step);
    // patterns
    void selectPattern(const std::string& id); void stepPattern(int dir); void addPattern(bool clone); void renamePattern(const juce::String&); void colourPattern(const std::string&); void setLength(int bars /* 0 = automatic */); void clearPattern(); void deletePattern(bool ask = true);

    Menu channelMenu(const std::string& id); Menu patternMenu(); Menu addMenu(); Menu insertMenu(const std::string& id);
    void showArp(const std::string& id); void closeArp(); juce::Component* arpPanel() const;
    void setGraph(bool); void setGraphProperty(int /* 0 velocity, 1 pan, 2 pitch, 3 shift */); void setStrip(bool);
    // geometry, for tests
    juce::Rectangle<int> rowBounds(int i) const; juce::Rectangle<int> graphArea() const; juce::Rectangle<int> scrollArea() const; int labelWidth() const { return lw; } float stepWidth() const { return sw; } int steps() const { return nSteps; } float scrollX() const { return off; } void setScrollX(float); int playingStep() const { return playStep; } int stepCursor() const { return cursor; }

    bool isInterestedInDragSource(const SourceDetails&) override; void itemDragMove(const SourceDetails&) override; void itemDragExit(const SourceDetails&) override; void itemDropped(const SourceDetails&) override;
    bool isInterestedInFileDrag(const juce::StringArray&) override; void fileDragMove(const juce::StringArray&, int, int) override; void fileDragExit(const juce::StringArray&) override; void filesDropped(const juce::StringArray&, int, int) override;
private:
    friend class Row; friend class Graph; friend class ArpPanel;
    struct Bar; struct Content; struct Drop { int row = -1, side = 0; /* -1 above, 0 onto, 1 below */ bool on = false; } drop;
    void sync(); void layout(); void syncRows(); void scrollBarMoved(juce::ScrollBar*, double) override; void scrollToChannel(int); void showStep(int); void zoomAt(float x, float factor);
    Drop dropAt(juce::Point<int>, bool channelDrag) const; void setDrop(Drop); int insertIndex(Drop) const; std::string channelAt(int row) const;
    void setNotes(const std::string& id, const juce::String& label, const std::function<void(std::vector<tk::PNote>&, double patLen)>&);
    std::unique_ptr<Bar> bar; std::unique_ptr<juce::Viewport> vp; std::unique_ptr<Content> content; std::unique_ptr<Graph> graph; std::unique_ptr<juce::ScrollBar> hbar; std::unique_ptr<ArpPanel> arp; std::unique_ptr<Btn> emptyAdd; std::unique_ptr<juce::FileChooser> chooser;
    std::vector<std::unique_ptr<Row>> rows;
    int lw = 276, nSteps = 16, hold = 0, playStep = -1, cursor = -1, prop = 0; float sw = 24, off = 0, zoom = 1; bool graphOn = false, stripOn = false, narrow = false, wasPlaying = false; double playTick = -1;
    std::vector<std::pair<int, double>> live;                                   // pattern index, local tick (reused every frame)
};
} // namespace ui::rack
