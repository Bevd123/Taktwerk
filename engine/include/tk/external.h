// External modules (VST3 and other plug-ins supplied by the application). The engine knows no plug-in format: a module type
// "ext:<format>:<unique id>" is not in Defs, the ExternalProvider creates it. No JUCE here.
//
// The project keeps for every external channel or effect: type, data (JSON text: name, maker, file, version, the plug-in's state as base64)
// and the parameter values by stable id (never by index). PChannel::params / PFx::params follow PChannel::ext.def / PFx::ext.def:
// use moduleDef() below instead of Defs to look a module up.
#pragma once
#include "tk/model.h"

namespace tk {
inline bool isExternal(std::string_view type) { return type.substr(0, 4) == "ext:"; }

/** where the song is, handed to a plug-in before every process()/render() (audio thread) */
struct ExternalPosition { bool playing = false; double tick = 0 /* 96 per quarter */, bpm = 120; int64_t frame = 0 /* runs on while stopped */; int sigN = 4, sigD = 4; };

/** the way back from a plug-in (its window, or itself) into the application. Every call is lock free and may come from any thread,
 *  also from inside process(). `index` is the parameter index in the plug-in's ModuleDef. Do not report changes the engine made itself
 *  (those made inside setParam on the calling thread are ignored anyway) */
struct ExternalHost {
    virtual ~ExternalHost() = default;
    virtual void gestureBegin(int index) noexcept = 0;                    // until gestureEnd the engine does not set this parameter
    virtual void parameterChanged(int index, float value) noexcept = 0;   // value in the range of its ParamDef
    virtual void gestureEnd(int index) noexcept = 0;
    virtual void stateChanged() noexcept = 0;                             // program change, loaded sample, ...: capture again
};
struct ExternalSetup { double sampleRate = 44100; bool offline = false; std::shared_ptr<ExternalHost> host; };

/** what an external Instrument or Effect implements besides its base class (derive from both). All of it is optional.
 *  captureData/restoreData: control thread or export thread, WHILE process() may be running (as VST3 getState/setState).
 *  An instrument with latency must report active() until its delayed sound is out.
 *  latency() (of the base class) is polled from the control thread and must be cheap and thread safe, for example a cached atomic */
struct ExternalPlugin {
    virtual ~ExternalPlugin() = default;
    /** the complete data JSON with the current state; "" = not possible, the old data is kept */
    virtual std::string captureData() { return {}; }
    /** a new state for the running instance (undo, preset) */
    virtual void restoreData(std::string_view json) {}
    /** current value of a parameter; NaN = unknown */
    virtual float paramValue(int index) const;
    virtual void position(const ExternalPosition&) {}                     // audio thread
    /** false: the engine rounds Note::fine and the channel pitch to whole keys at note on */
    virtual bool tunes() const { return false; }
    /** false: the engine plays a slide as a legato change to the target key */
    virtual bool slides() const { return false; }
};

/** Supplied by the application. The engine calls def/instrument/effect from the control thread (and from the export thread during
 *  renderOffline). Instances must derive from tk::Instrument / tk::Effect with exactly the ModuleDef passed in (keep the shared_ptr).
 *  The engine then calls setOffline, prepare, setTempo, setData(data), setParam(..., true) for every parameter and settle.
 *  Latency: Instrument::latency() / Effect::latency(). A plug-in with a sidechain bus lists a parameter "sc" (0..256, step 1, default 0)
 *  and gets sl/sr in process(); "sc" itself is never passed to setParam. Parameter ids must not contain '/' and not start with '~'.
 *  nullptr from instrument()/effect(): cannot be created (for example a second instance is impossible) */
struct ExternalProvider {
    virtual ~ExternalProvider() = default;
    /** nullptr = not installed. ModuleDef::id = type, name = plug-in name, data = data JSON of a fresh instance */
    virtual std::shared_ptr<const ModuleDef> def(std::string_view type, std::string_view data) = 0;
    virtual std::unique_ptr<Instrument> instrument(std::string_view type, std::string_view data, const std::shared_ptr<const ModuleDef>&, const ExternalSetup&) = 0;
    virtual std::unique_ptr<Effect> effect(std::string_view type, std::string_view data, const std::shared_ptr<const ModuleDef>&, const ExternalSetup&) = 0;
};
void setExternalProvider(std::shared_ptr<ExternalProvider>);
std::shared_ptr<ExternalProvider> externalProvider();
// Presets (ModuleDef::presets, ops::applyPreset): Preset::data is the data JSON with the state, Preset::params the values it sets.
// A preset with data but no params leaves the project's values: call Engine::captureExternal into the project afterwards.

/** built-in or external. nullptr only for unknown built-in types; a missing plug-in has a stand-in definition made from its stored parameters */
const ModuleDef* moduleDef(const PChannel&);
const ModuleDef* moduleDef(const PFx&);
/** the plug-in was not installed when the project was loaded: silent instrument, effect passes through, all data kept */
inline bool moduleMissing(const PChannel& c) { return isExternal(c.type) && c.ext.missing; }
inline bool moduleMissing(const PFx& f) { return isExternal(f.type) && f.ext.missing; }
/** like makeInstrument(id) / makeEffect(id), for external types too (not prepared; nullptr if unknown or missing) */
std::unique_ptr<Instrument> makeInstrument(std::string_view type, std::string_view data);
std::unique_ptr<Effect> makeEffect(std::string_view type, std::string_view data);

/** what Engine::pollExternal() reports (control thread) */
struct ExternalEvent {
    enum Kind {
        ParamBegin,     // a gesture starts: open one undo step
        ParamChange,    // write `value` to `path` (Session::setValue with the gesture)
        ParamEnd,       // close the undo step
        StateChanged,   // Engine::captureExternal(project, id) into the project, one undo step
        Latency,        // the engine has already realigned the mix; nothing to do
        Failed          // the plug-in was bypassed; show `message`
    } kind;
    std::string id;          // PChannel::id or PFx::id
    std::string path, paramId, message;
    float value = 0;
};
} // namespace tk
