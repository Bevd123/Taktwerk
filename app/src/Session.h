// The open project, undo, UI state and the engine. Everything here runs on the message thread.
// The project is an immutable snapshot: views read session.p(), edits build a new snapshot. Never keep pointers or indices across an edit,
// keep ids (channel.id, pattern.id, clip.uid, note.uid, fx.id) and look them up again.
#pragma once
#include <functional>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_gui_extra/juce_gui_extra.h>
#include <memory>
#include <set>
#include "tk/engine.h"
#include "tk/ops.h"

namespace ui {
class Recorder;
juce::String str(const std::string& utf8); std::string utf8(const juce::String&);
inline juce::String operator""_u(const char* s, size_t n) { return juce::String::fromUTF8(s, (int)n); }   // "Öffnen"_u: use it for every literal with umlauts

enum Change : uint32_t { Channels = 1, Notes = 2, Patterns = 4, Playlist = 8, Mixer = 16, Autos = 32, Samples = 64, Params = 128, Whole = 256 /* other project loaded, undo */, State = 512 /* UiState */, Transport = 1024 };

struct ClipSource { tk::PClip::Type type = tk::PClip::Pattern; std::string id; };                             // pattern id, auto id or sample id
struct PluginRef { std::string channel; int insert = -1; std::string fx, sample; int64_t clip = 0, to = 0; bool operator==(const PluginRef&) const = default; };   // channel id, insert + fx id, sample id (+ clip) for the sample editor, or two clips for the transition assistant
struct UiState {
    bool song = false; std::string channel, pattern; int insert = 1; ClipSource source;
    double snap = 24, playlistSnap = 384;                                                                      // ticks, 0 = off
    bool follow = true, metronome = false, loop = true, typing = true; int octave = 4;
};
/** min/max overview of a sample for drawing; built once per sample */
struct Peaks { static constexpr int kStep = 64; std::vector<std::vector<std::pair<float, float>>> levels; /* 64, 256, 1024 … frames per entry */ std::pair<float, float> range(int a, int b) const; int frames = 0; };

/** reads an audio file into a new sample (fresh id, name of the file, original bytes of compressed songs for the project file). Any thread; throws std::runtime_error with a German message */
std::shared_ptr<tk::Sample> loadSample(const juce::File&);
class Session : private juce::Timer {
public:
    struct Listener { virtual ~Listener() = default; virtual void changed(uint32_t what) = 0; };
    Session(); ~Session() override;
    void addListener(Listener* l) { listeners.add(l); } void removeListener(Listener* l) { listeners.remove(l); }

    const tk::Project& p() const { return *cur; } tk::ProjectPtr project() const { return cur; }
    UiState ui; void uiChanged() { syncMode(); notify(State); }   // also hands a new pattern choice to the engine

    /** one undoable edit */
    void edit(const juce::String& label, uint32_t what, const std::function<void(tk::Project&)>&);
    /** a drag: many steps, one undo entry. Destroying it without cancel() keeps the result */
    class Gesture {
    public:
        ~Gesture(); void fromStart(uint32_t what, const std::function<void(tk::Project&)>&);                    // start snapshot + change: right for moving things
        void add(uint32_t what, const std::function<void(tk::Project&)>&);                                      // change on top of the last step: painting
        void cancel(); const tk::Project& start() const { return *begin; }
    bool done() const { return over; }                                                                      // committed by another edit, or cancelled
    bool silent = false; /* only values ridden while recording: no undo step of its own */
    private: friend class Session; void commit(); Gesture(Session&, juce::String); Session& s; juce::String label; tk::ProjectPtr begin; uint32_t touched = 0; bool over = false;
    };
    std::unique_ptr<Gesture> gesture(const juce::String& label);
    tk::ProjectPtr settled() const { return clean(active ? active->begin : cur); }                          // without an open preview, drag or recording aid: what may be saved
    std::function<void(tk::Project&)> unrecorded;                                                              // while recording: takes out what only the running take put in
    tk::ProjectPtr clean(const tk::ProjectPtr& p) const { if (!unrecorded) return p; auto n = std::make_shared<tk::Project>(*p); unrecorded(*n); return *n == *p ? p : tk::ProjectPtr(n); }
    /** results of background work about things already in the project (song analysis): no undo step of its own, every remembered state gets it too. f must do nothing where it does not apply */
    void amend(uint32_t what, const std::function<void(tk::Project&)>& f);
    /** a change that is heard and seen at once but makes no undo step (recording: the take becomes one step at the end) */
    void quiet(uint32_t what, const std::function<void(tk::Project&)>&);
    std::function<bool(const std::string& path, float value)> ride;                                             // set while recording automation; true: it took the change
    std::set<std::string> ridden;                                                                              // parameters held by the hand: their old curve is not shown
    bool locked = false;                                                                                       // recording: no undo, redo
    Recorder* recorder = nullptr;
    void undo(); void redo();   // while a gesture is open, undo cancels it instead
    juce::String undoLabel() const, redoLabel() const; bool dirty() const { return cur != saved; } int document() const { return docs; } /* counts opened projects */ void markSaved(tk::ProjectPtr p, const juce::File& f, int doc) { if (doc != docs) return; saved = std::move(p); path = f; notify(State); }   // after saving a snapshot in the background

    // files
    void open(tk::ProjectPtr, const juce::File& = {}); bool openFile(const juce::File&); bool saveFile(const juce::File&); juce::File file() const { return path; }
    static void installDecoder(); static tk::ProjectPtr newProject(); /* empty, with a limiter on the master: two mastered songs at once exceed full scale */ std::string importAudio(const juce::File&); tk::Audio decode(const juce::File&); juce::AudioFormatManager formats;    // importAudio: sample id, "" and a toast on failure
    std::function<void(const juce::String& title, const juce::String& text)> warn; /* message that has to be read */ std::function<void(const std::vector<int64_t>&, const juce::File& stemFile /* a single .stem.mp4, else none */)> stemsPlaced; /* new clips, one group: gets them a common beat grid */ bool importStems(const juce::Array<juce::File>&, double tick);
    std::shared_ptr<const Peaks> peaks(const std::string& sampleId);

    // parameters by path ("mx/1/vol", "ch/<id>/p/fCut" …)
    float value(const std::string& path) const; float shown(const std::string& path) const;                   // shown: follows automation while the song plays
    /** live: heard at once. Pass the gesture of a drag, or nullptr for a single undoable change */
    void setValue(const std::string& path, float v, Gesture* = nullptr);

    // lookups; -1 / nullptr if missing
    int channel(const std::string& id) const, pattern(const std::string& id) const, autom(const std::string& id) const; int curChannel() const, curPattern() const;
    const tk::PClip* clip(int64_t uid) const; const tk::ModuleDef* instrument(const std::string& type) const; const tk::ModuleDef* effect(const std::string& type) const;

    // transport and audio
    void setEngine(std::unique_ptr<tk::Engine>); /* what running plug-ins know goes into the project first */ tk::Engine* engine() const { return eng.get(); }
    std::shared_ptr<tk::Engine> engineRef() const { return eng; }                                             // an export holds the engine it borrows plug-ins from
    void prepareTransport();                                                                                  // what play() does before the transport starts (also before a count-in)
    void reportRender(const std::vector<std::string>& warnings);                                              // Audio::warnings of an export or bounce, shown to the user
    void play(); void stop(); void toggle() { playing() ? stop() : play(); } bool playing() const; void seek(double tick); double tick() const; void setSong(bool);
    void noteOn(const std::string& channel, float key, float vel = .8f); void noteOff(const std::string& channel, float key); void allNotesOff();   // audition
    std::function<void(int64_t clip)> renderClip;                                                            // "Clip rendern" in the background; set by the main window
    std::function<void(tk::SamplePtr)> previewSample; std::function<void()> stopPreview;

    // set by the main window
    std::function<void(const juce::String&)> toast = [](auto&) {}, hint = [](auto&) {}; std::function<void(const juce::String& view)> openView = [](auto&) {}; std::function<void(const PluginRef&)> openPlugin = [](auto&) {};
    void syncMode();
    void flush();                                                                                              // hand the current snapshot to the engine now
private:
    void set(tk::ProjectPtr, uint32_t what); void notify(uint32_t what); void timerCallback() override; void fixState();
    tk::ProjectPtr cur, saved; std::vector<std::pair<juce::String, tk::ProjectPtr>> undos, redos; juce::File path; juce::ListenerList<Listener> listeners; std::shared_ptr<tk::Engine> eng; bool stale = false; juce::uint32 flushed = 0; int sentMode = -1, docs = 0; Gesture* active = nullptr;
    std::map<std::string, std::pair<tk::SamplePtr, std::shared_ptr<const Peaks>>> peakCache; std::map<std::pair<std::string, int>, int64_t> held; int64_t liveId = 1;
};
} // namespace ui
