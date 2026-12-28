// What the views need from the VST3 host: one service per session (parameter gestures, warnings), names, menus, the plug-in window.
#pragma once
#include "../Kit.h"
#include "Host.h"

namespace ui::vst {
/** installs the provider for the whole program and drives the plug-ins of this session. Keep it as long as the session is in use */
class Service final : public juce::ChangeListener, public Session::Listener, private juce::Timer {
public:
    explicit Service(Session&); ~Service() override;
    static std::shared_ptr<Service> of(Session&);                          // the session's service, created on first use
    Provider& provider() { return *host; }
    void tick();                                                           // one poll of the engine (timer, 30 per second)
    void changed(uint32_t) override {}
    /** the last parameter moved in a plug-in's window: path and name ("" = none yet) */
    struct Touched { std::string id, path; juce::String name; }; Touched last(const std::string& moduleId) const;
    /** an undoable change made inside the plug-in (program, own preset): one step holding the state before and after */
    void change(const std::string& moduleId, const juce::String& label, const std::function<void()>& apply, int settleMs = 250);
    void handle(const tk::ExternalEvent&);                                 // what tick() does with each event (tests)
    void finish();                                                         // closes pending steps now
    std::function<void(const guard::Suspect&)> ask;                        // default: a dialog that offers to load it anyway
    void allow(const std::string& type);                                   // "Trotzdem laden"
    void relink();                                                         // after a scan: missing plug-ins that are there now
    /** takes over the current state of a running plug-in without an undo step */
    void sync(const std::string& moduleId);
private:
    void changeListenerCallback(juce::ChangeBroadcaster*) override; void timerCallback() override { tick(); }
    bool pull(tk::Project&, const std::string& id);
    Session& s; std::shared_ptr<Provider> host; std::unique_ptr<Session::Gesture> gesture, settle; std::string settling; int open = 0; juce::uint32 settleAt = 0;
    std::map<std::string, Touched> touched;
};

/** built-in or installed plug-in; nullptr if not there */
const tk::ModuleDef* lookup(Session&, const std::string& type);
/** name and maker kept in the project, for plug-ins that are not installed */
juce::String storedName(const std::string& data), storedMaker(const std::string& data);
juce::String moduleName(const tk::PChannel&); juce::String moduleName(const tk::PFx&);   // "… (fehlt)" for missing ones
/** adds the submenu "Plug-ins" (by maker) if any are known */
void addPluginMenu(juce::PopupMenu&, bool instruments, const std::function<void(std::string)>& run);
/** takes the current state of all running plug-ins into the project (no undo step): call before saving or exporting */
void syncState(Session&);
/** window content for an external channel or effect (also when it is missing) */
std::unique_ptr<View> makeView(Session&, const PluginRef&);
/** own presets of plug-ins */
struct OwnPreset { juce::String name, state; };
std::vector<OwnPreset> ownPresets(const std::string& type); bool savePreset(const std::string& type, const juce::String& name, const juce::String& state); void removePreset(const std::string& type, const juce::String& name);
} // namespace ui::vst
