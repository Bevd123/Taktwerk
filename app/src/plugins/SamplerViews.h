// Sample based instruments: what tests reach into.
#pragma once
#include "Base.h"

namespace ui::plug {
/** 4 x 4 pads (pad 1 bottom left) with the editor of the selected one */
class Pads final : public Part, public juce::DragAndDropTarget, public juce::FileDragAndDropTarget {
public:
    explicit Pads(Ctx&);
    int selected = 0;
    juce::Rectangle<int> padRect(int i) const;
    void select(int i); void load(int i, const std::string& sample);
    void edit(int i, const juce::String& label, const std::function<void(juce::DynamicObject&)>&, Session::Gesture* = nullptr);
    juce::var pad(int i) const;
    juce::PopupMenu padMenu(int i);
    int heightFor(int width) override; void resized() override; void paint(juce::Graphics&) override; void refresh() override;
    void mouseDown(const juce::MouseEvent&) override;
    bool isInterestedInDragSource(const SourceDetails& d) override { return dnd::is(d.description, "sample"); }
    void itemDragMove(const SourceDetails& d) override { setOver(padAt(d.localPosition)); } void itemDragExit(const SourceDetails&) override { setOver(-1); }
    void itemDropped(const SourceDetails& d) override { const int i = padAt(d.localPosition); setOver(-1); if (i >= 0) load(i, utf8(dnd::id(d.description))); }
    bool isInterestedInFileDrag(const juce::StringArray& f) override { return f.size() > 0 && juce::String("wav;aif;aiff;flac;ogg;mp3;m4a").containsIgnoreCase(juce::File(f[0]).getFileExtension().substring(1)); }
    void fileDragMove(const juce::StringArray&, int x, int y) override { setOver(padAt({ x, y })); } void fileDragExit(const juce::StringArray&) override { setOver(-1); }
    void filesDropped(const juce::StringArray&, int x, int y) override;
private:
    class Value;                                                            // knob of a pad value in the data
    Ctx& c; int over = -1;
    std::unique_ptr<Value> vol, pan, tune; std::unique_ptr<Pick> sample, choke, key;
    int padAt(juce::Point<int>) const; void setOver(int i) { if (i != over) { over = i; repaint(); } }
    juce::Rectangle<int> editorArea() const, kitArea() const;
};
/** slice edits of the slicer (the display, its buttons and tests use these) */
std::vector<double> slices(const Ctx&);
void setSlices(Ctx&, const juce::String& label, std::vector<double>, Session::Gesture* = nullptr);
std::vector<double> transients(const tk::Sample&, float sensitivity);
int slicesToPattern(Ctx&);
void loadSample(Ctx&, const std::string& id);
} // namespace ui::plug
