// The window of one instrument or effect: presets in the header, the dedicated view, knob groups, channel page and keyboard.
#pragma once
#include "Base.h"

namespace ui::plug {
/** where own presets are stored; empty = the user's application data folder (tests set their own) */
juce::File presetFile(); void setPresetFile(const juce::File&);
struct OwnPreset { juce::String name; tk::Preset preset; };
std::vector<OwnPreset> ownPresets(const tk::ModuleDef&, Session* = nullptr);   // puts a corrupt file aside; the session tells the user

class PluginView final : public View {
public:
    PluginView(Session&, const PluginRef&); ~PluginView() override;
    Ctx ctx;
    juce::Component* header() override; bool key(const juce::KeyPress&) override; void changed(uint32_t) override; void frame(double, bool) override;
    void resized() override; void paint(juce::Graphics&) override; void parentHierarchyChanged() override;

    // presets (what the header menu does); index over factory presets followed by own ones, -1 = Grundeinstellung
    int presetCount() const; juce::String presetName() const; int presetIndex() const;
    void applyPreset(int); void stepPreset(int); bool hasOwnPreset(const juce::String& name) const; bool savePreset(const juce::String& name) /* replaces one of the same name; askToSave() asks first */; void askToSave(); void removePreset(int own); void randomise(); juce::PopupMenu presetMenu();
    void showTab(int); int tab() const { return page; }
    int contentHeight() const;
private:
    struct Header; struct Body; struct Keys;
    void refresh(); void layoutContent(); void build();
    std::unique_ptr<Header> head; std::unique_ptr<Body> body, chan; juce::Viewport view; std::unique_ptr<Keys> keys; std::vector<std::unique_ptr<Btn>> tabs;
    struct Choice { int factory = -1; juce::String own; };
    struct Sound { std::vector<float> params; std::string data; bool operator==(const Sound&) const = default; };
    struct Step { Choice from, to; Sound before, after; };
    Sound sound() const; void followUndo(); Choice choice; std::vector<Step> steps; size_t at = 0; bool applying = false;
    int page = 0, maxH = 780; std::vector<float> shown;
    std::vector<Graph*> liveGraphs; double lastFrame = 0; bool visibleOnScreen() const; void liveFrame();
};
} // namespace ui::plug
