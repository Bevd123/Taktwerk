// Sequencer -> events -> mixer graph.
#pragma once
#include <atomic>
#include <functional>
#include "tk/dsp.h"
#include "tk/external.h"
namespace tk {
namespace ext { class Registry; }
struct Event {
    enum Type : uint8_t { NoteOn, NoteOff, Slide, Param, Tempo, ClipStart, ClipStop, Transport } type; int offset; /* frame in this block, events are sorted by it; at equal offsets NoteOff comes before NoteOn */
    int channel; Note note; double seconds; /* Slide */ int autoIndex; float value; /* Param: real value for project.autos[autoIndex].addr; Tempo: BPM */
    int clip; double clipTick, secPerTick; /* ClipStart: song position inside the clip's span */ bool playing; double tick; /* Transport */
};
class Sequencer {
public:
    enum Mode { Pattern, Song };
    void prepare(double sampleRate); void setProject(ProjectPtr);
    void setMode(Mode, int patternIndex); void setLoop(bool); void setRange(double a, double b);   // b <= a: whole song/pattern
    /** edit while playing: makeUpdate() on the control thread, apply() on the audio thread (realtime safe, afterwards the update holds the old data).
     *  Sounding notes whose note still exists go on, deleted ones get a NoteOff, unchanged audio clips keep playing. resend = send tempo and automation again */
    struct Update; static std::shared_ptr<Update> makeUpdate(const Project& previous, ProjectPtr next, bool resend); void apply(Update&);
    void play(double tick); void stop();
    /** append events of the next n frames; realtime safe (all storage reserved) */
    void advance(int n, std::vector<Event>& out);
    bool playing() const, ended() const; double tick() const; double tempo() const;
    double seconds(double a, double b) const;                                                       // duration of a song range with tempo automation
    struct Impl; Sequencer(); ~Sequencer(); private: std::unique_ptr<Impl> i;
};
/** new clip index -> index of the identical audio clip before the edit, or -1 (everything but the gain identifies a clip) */
std::vector<int> matchClips(const Project& before, const Project& after);
class ThreadPool {                                                                                  // realtime worker pool: run() returns when all jobs are done, the caller helps
public:
    explicit ThreadPool(int workers); ~ThreadPool(); int workers() const; void run(int jobs, void (*fn)(void*, int), void* ctx, int helpers = 1 << 30 /* workers to wake at most */);
    struct Impl; private: std::unique_ptr<Impl> i;
};
class Mixer {                                                                                       // port of graph.js
public:
    // base: the mixer that is running now. Instruments, effects and clips that did not change are not built but taken over by adopt()
    Mixer(ProjectPtr, double sampleRate, ThreadPool* pool, bool offline = false, const Mixer* base = nullptr, ext::Registry* external = nullptr); ~Mixer();   // allocates everything
    static bool canAdopt(const Project& before, const Project& after);                              // false: only a full rebuild will do
    void adopt(Mixer& base);                                                                        // audio thread, realtime safe: take over parts and state
    bool busy() const; bool fresh() const;                                                          // a fade is running; new instances were built
    void claim();                                                                                   // audio thread: this graph now drives the plug-ins (adopt does it too)
    std::vector<std::string> warnings() const;                                                      // plug-ins that are missing or bypassed (German)
    void process(const std::vector<Event>&, float* l, float* r, int n);                             // n <= kMaxBlock
    int latency() const; struct Level { float l, r; }; Level peak(int insert); /* since last call */
    void setParam(const ParamAddr&, float value); void silence(); bool active() const;
    // taps, audio thread: capture() before process() selects effect slots (bit per slot), output() after it gives the last block
    void capture(int insert, unsigned slots); bool output(int insert, int slot /* -1 = post fader */, const float*& l, const float*& r) const;   // false = silent
    float reduction(int insert, int slot) const;                                                    // dB, 0 if the effect did not run
    struct Impl; private: std::unique_ptr<Impl> i;
};
class Engine {                                                                                      // what app and CLI use. process() is called on the audio thread, the rest on one control thread
public:
    explicit Engine(double sampleRate, int workers /* 0 = single threaded, -1 = automatic */); ~Engine();
    void setProject(ProjectPtr); ProjectPtr project() const;                                        // builds a new mixer off the audio thread and swaps it click-free
    /** loops the song ticks a..b without touching the project's loop; b <= a (or less than 6 ticks) switches it off. Playback that starts before a runs into the range */
    void setPreviewRange(double a, double b);
    void setMode(Sequencer::Mode, int pattern = 0); void setLoop(bool); void play(); void stop(); void seek(double tick); bool playing() const; double tick() const;
    void noteOn(int channel, const Note&); void noteOff(int channel, int64_t id); void setParam(const ParamAddr&, float);
    /** notes from a keyboard, ONLY on the thread that calls process(), before that call: they sound `offset` frames into it (later than
     *  its end: in a following call). Realtime safe. `channel` is the project's channel index; ids as in noteOn/noteOff, which may end them too */
    void liveNoteOn(int channel, const Note&, int offset = 0); void liveNoteOff(int channel, int64_t id, int offset = 0);
    /** count-in: the transport starts exactly `frames` samples after the start of the next processed block. Nothing happens if already
     *  playing; play() starts at once, stop() cancels. playIn: control thread; livePlayIn: like liveNoteOn, on the thread of process() */
    void playIn(int64_t frames); void livePlayIn(int64_t frames);
    void process(float* l, float* r, int n);                                                        // any n
    float load() const; double sampleRate() const; Mixer::Level peak(int insert);
    /** newest frames of an insert (fxSlot -1: post fader) or of one effect slot's output; returns how many were delivered. Message thread.
     *  A tap records only while it was read within the last second, so the first call returns 0 */
    int readScope(int insert, int fxSlot, float* l, float* r, int n) const;
    float gainReduction(int insert, int fxSlot) const;                                              // dB, <= 0
    /* ---- external modules (tk/external.h), control thread ---- */
    /** call regularly (about 30 times per second): parameter gestures from plug-in windows, failures; realigns the mix after a latency change */
    std::vector<ExternalEvent> pollExternal();
    /** writes the live state and parameter values of all external modules (or of the one with this channel / effect id) into `p`,
     *  usually a copy that is about to be saved or exported. Audio runs on undisturbed. false: nothing to capture */
    bool captureExternal(Project& p, std::string_view id = {});
    /** the live instance of a channel or effect (for its window); nullptr if none or missing. Holding the pointer keeps it alive */
    std::shared_ptr<ExternalPlugin> externalPlugin(std::string_view id) const;
    /** replaces a bypassed (failed) instance by a new one from the project's data */
    bool reviveExternal(std::string_view id);
    /** latency of the newest graph in frames (includes plug-ins) */
    int latency() const;
    ext::Registry& externalRegistry();                                                              // for renderOffline
    struct Impl; private: std::unique_ptr<Impl> i;
};
struct RenderOptions { double sampleRate = 44100, tail = 2; double from = 0, to = 0; /* ticks */ int workers = -1, pattern = -1; std::function<bool(double)> progress;
    Engine* live = nullptr; /* a plug-in that cannot be instantiated twice is borrowed from this engine for the render (it pauses there) */ };
struct Audio { double sampleRate = 44100; std::vector<float> l, r; std::vector<std::string> warnings; /* German: what is missing in the render */ };
Audio renderOffline(ProjectPtr, const RenderOptions&);
Audio readWav(const std::string& path); void writeWav(const std::string& path, const Audio&, int bits); // 16, 24, 32 (float)
} // namespace tk
