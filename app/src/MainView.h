// Window content: toolbar, browser dock, two panes (top: playlist / piano roll, bottom: rack / mixer), floating plug-in windows, shortcuts.
#pragma once
#include "Kit.h"
#include "Recorder.h"
#include "tk/stems.h"
#include <atomic>
#include <thread>
namespace ui {
namespace vst { class Service; }
class MainView final : public juce::Component, public juce::DragAndDropContainer, public juce::FileDragAndDropTarget, Session::Listener {
public:
    explicit MainView(Session&); ~MainView() override; void paint(juce::Graphics&) override; void resized() override; bool keyPressed(const juce::KeyPress&) override; bool keyStateChanged(bool) override; void changed(uint32_t) override;
    void open(const juce::String& view); void openPlugin(const PluginRef&); void toast(const juce::String&); void frame(); void load(const juce::StringArray& files); View* view(const juce::String& id);
    bool isInterestedInFileDrag(const juce::StringArray&) override { return true; } void filesDropped(const juce::StringArray& f, int, int) override { load(f); }
    Recorder& recorder() { return *rec; }
    void recordMenu(juce::Component*); void bounce(Bounce); /* renders in the background, then one undo step */ void offerRecovery();
    std::function<void()> audioSettings, quit; std::function<double()> audioLoad;
    void saveTo(const juce::File&); std::atomic<bool> saving { false };
private:
    std::shared_ptr<vst::Service> plugins;   // drives the external plug-ins of this session (pollExternal, 30 per second)
    std::thread saver; struct Pane; struct Bar; struct Float; struct Divider; void fileMenu(juce::Component*); void save(bool as); void openDialog(bool stems); void guard(std::function<void()>); void exportWav();
    std::string typeOf(const PluginRef&) const; void fitFloat(Float&); Session& s; std::unique_ptr<Recorder> rec; std::unique_ptr<Bar> bar; std::unique_ptr<Pane> top, bottom; std::unique_ptr<View> browser; std::unique_ptr<Divider> dv, dh; std::vector<std::unique_ptr<Float>> floats; float split = .56f; int dock = 236; bool showBrowser = true; Pane* full = nullptr; juce::Label note; juce::uint32 noteUntil = 0; std::unique_ptr<juce::FileChooser> chooser; std::map<int, std::pair<std::string, float>> piano; juce::TooltipWindow tips { this, 600 }; std::unique_ptr<juce::VBlankAttachment> vblank; std::thread job; std::atomic<bool> cancel { false }, busy { false };
};
}
