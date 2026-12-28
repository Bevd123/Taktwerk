// Recording: audio from the input (InputListener), notes (MIDI, computer keyboard), knob rides as automation, count-in and metronome,
// resampling and "Clip rendern". All positions are taken from the transport clock of each audio block and moved back by the latency,
// so a take lands on the time line where it was heard, also under tempo automation and in a loop.
#pragma once
#include <mutex>
#include <set>
#include "AudioHost.h"
#include "Session.h"
#include "tk/cliptime.h"

namespace ui {
namespace rec {
struct Anchor { double frame = 0, tick = 0; bool playing = false; };          // frame: output frames since the take began
struct NoteEvent { double on = 0, off = 0; float key = 60, vel = .8f; };      // frames as heard
struct RideEvent { std::string path; double frame = 0; float before = 0, value = 0; };   // normalised 0..1
struct Header {
    double sr = 44100; int channels = 0;
    double latency = 0;                              // audio: sample i of the file belongs to output frame i - latency
    bool song = true, replace = false; double tempo = 130, bar = 384, loopA = 0, loopB = 0 /* the transport loops here */, punchA = 0, punchB = 0, startTick = 0, quantize = 0; int insert = 0;
    std::string channel, pattern;
};
struct Take { Header h; std::vector<Anchor> anchors; std::vector<NoteEvent> notes; std::vector<RideEvent> rides; juce::File wav, journal; double end = 0 /* last output frame */; };
/** one run of the transport without a jump: a loop pass, or what lies between two seeks */
struct Pass {
    double f0 = 0, f1 = 0, t0 = 0, t1 = 0; std::vector<std::pair<double, double>> pts;   // (frame, tick), both rising
    double tick(double frame) const; double frame(double tick) const;
};
std::vector<Pass> passes(const Take&);
/** beat grid of audio recorded or rendered along the time line. pts: (sample index, ticks played since sample 0), startTick = song position of sample 0 */
tk::PSong grid(const std::vector<std::pair<double, double>>& pts, double sr, double startTick, double bar, int beatsPerBar);
/** puts a take into the project: one undo step. Returns what was made, empty if nothing was usable */
juce::String commit(Session&, const Take&);
/** the automation of `target` between a and b is taken out (clips are trimmed or cut in two) */
void cutAutomation(tk::Project&, const std::string& target, double a, double b);
}

struct RecSettings {
    bool audio = true, notes = true, automation = true, punch = false, replace = false;
    int first = 0; bool stereo = true;              // input channels
    int countIn = 0 /* bars */, insert = 0; double quantize = 0 /* ticks, 0 = off */; float click = .5f;
};

class Recorder final : public InputListener, private Session::Listener, private juce::Timer {
public:
    enum class State { Idle, CountIn, Recording, Stopping };
    /** source: how to find the audio host (tests pass a fake). dir: where takes are kept until the project is saved */
    explicit Recorder(Session&, std::function<InputSource*()> source = {}, juce::File dir = {});
    ~Recorder() override;

    RecSettings opt;
    void setSource(std::function<InputSource*()> f) { source = std::move(f); }
    bool start(); void stop(); void toggle() { state_ == State::Idle ? (void)start() : stop(); }
    State state() const { return state_; } bool active() const { return state_ != State::Idle; }
    /** what the timer does; tests call it after feeding blocks */
    void poll();
    std::function<void()> changedState;             // for the toolbar
    std::function<double()> now;                    // seconds; tests replace it

    /** computer keyboard (MIDI keyboards arrive through midiIn) */
    void keyNote(float key, float vel, bool on);

    // InputListener
    void audioIn(const float* const* ch, int channels, int frames, int64_t hostFrame) override;
    void midiIn(const juce::MidiMessage&, int64_t hostFrame) override;
    void inputChanged() override { dropBlocks = true; }
    /** audio thread, before the engine renders: arms the count-in */
    int64_t playIn(int64_t hostFrame) override;
    /** audio thread, after the engine: adds the metronome. Never part of an export, which does not go through the host */
    void audioOut(float* l, float* r, int frames, int64_t hostFrame) override;

    // for the interface
    float takeInputPeak() { return peak.exchange(0.f); } bool clipped() const { return clip.load(); } void clearClip() { clip = false; } int inputChannels() const;
    double elapsed() const;                         // seconds since the first recorded beat
    /** what is being recorded, for the growing clip */
    struct Live { double from = 0, to = 0; bool audio = false; std::vector<std::pair<double, std::pair<float, float>>> wave; /* tick, min/max */ std::vector<std::array<double, 3>> notes; /* tick, length, key */ };
    Live live() const;

    // after a crash
    std::vector<juce::File> recoverable() const;    // journals of takes nobody holds
    bool recover(const juce::File& journal); void discard(const juce::File& journal);
    static bool read(const juce::File& journal, rec::Take&);
    juce::File directory() const { return dir; }
    double mixLatency();                            // frames the mixer delays the signal by

private:
    struct Block { double frame, tick, wall; bool playing; };
    struct MidiRaw { int64_t frame; uint8_t d[3]; };
    struct Writer final : juce::Thread { Recorder& r; explicit Writer(Recorder& x) : juce::Thread("Aufnahme"), r(x) {} void run() override { while (!threadShouldExit()) { r.drain(); wait(10); } } };

    void timerCallback() override { poll(); }
    void changed(uint32_t) override;
    void attach(); void drain(); void begin(); void finish(); void reset();
    void ride(const std::string& path, float before, float after);
    void noteOn(int key, float vel, double frame); void noteOff(int key, double frame); void endNote(int key, double frame);
    double heardFrame(double wall) const;           // output frame (absolute) produced at that moment
    double sinceStart(double hostFrame) const { return hostFrame - (double)h0.load(); }
    void journalLine(const juce::String&);
    void writeAnchor(const rec::Anchor&);
    void applyLiveNotes(); void keepRunning(); void unrecord(tk::Project&) const; /* takes the take's aids out again */

    Session& s; std::function<InputSource*()> source; juce::File dir; InputSource* src = nullptr; State state_ = State::Idle;

    // audio thread -> writer
    std::atomic<InputSource*> srcAudio { nullptr };
    std::atomic<bool> capturing { false }, clip { false }, dropBlocks { false }, clickOn { false };
    std::atomic<int64_t> h0 { -1 }, lastFrame { 0 }, countFrom { -1 }, countFrames { 0 };
    std::atomic<double> offset { 1e300 } /* wall - frame / rate */, rateNow { 44100 }, beatFrames { 0 }, clickDelay { 0 };
    std::atomic<float> peak { 0 }, clickLevel { .5f }; std::atomic<int> chFirst { 0 }, chCount { 2 }, sigNow { 4 };
    juce::AbstractFifo audioFifo { 1 }, blockFifo { 8192 }, midiFifo { 2048 };
    std::vector<float> audioBuf; std::vector<Block> blockBuf; std::vector<MidiRaw> midiBuf;
    int64_t pushed = 0;                              // audio thread: frames handed over so far
    // metronome, audio thread
    struct Voice { int64_t at = -1; double freq = 1000; }; Voice voices[8]; int nextVoice = 0; double expectTick = -1, lastSlope = 0; bool wasPlaying = false;
    void click(int64_t at, bool accent) { voices[nextVoice] = { at, accent ? 1760.0 : 1175.0 }; nextVoice = (nextVoice + 1) % 8; }

    // writer thread (and the message thread when the writer stands)
    Writer writer { *this }; std::mutex lock; std::FILE* wavFile = nullptr; std::FILE* journalFile = nullptr; int64_t written = 0; std::vector<float> chunk;
    std::vector<rec::Anchor> anchors; rec::Anchor pending; bool hasPending = false; double pendingSince = 0;
    std::vector<std::pair<float, float>> wave; std::pair<float, float> waveAcc { 0, 0 }; int waveFill = 0; static constexpr int kWave = 256;

    // message thread
    rec::Take take; std::unique_ptr<juce::InterProcessLock> takeLock; int document = 0; double midiDelay = 0, stopWall = 0, startWall = 0;
    bool started = false, silentSoFar = true; double stopFrame = -1;
    struct Held { double on; float vel; bool sustained = false; }; std::map<int, Held> down; bool pedal = false;
    std::map<std::string, float> original;           // parameters ridden in this take: value before
    std::set<int64_t> muted;                         // automation clips silenced while their parameter is ridden
    size_t liveNotes = 0;                            // notes already put into the pattern while recording
    int64_t guard = 0; double guardEnd = 0;          // a silent clip ahead of the playhead, so that the song does not end under the recording
    std::vector<std::pair<std::string, std::unique_ptr<juce::InterProcessLock>>> kept;   // takes not yet in a saved project
    std::vector<juce::File> keptFiles;
};

/** master (insert 0) or one insert as a new audio clip, rendered offline. Loop region if set, else the whole song or pattern */
struct Bounce {
    tk::ProjectPtr project; tk::RenderOptions options; double from = 0, to = 0; int insert = 0; int64_t clip = 0; std::string name;
};
Bounce resampleJob(Session&, int insert);
/** "Clip rendern": the clip with its curves, fades, pitch and speed as a new sample. project is null if it is no audio clip */
Bounce clipJob(Session&, int64_t uid);
/** message thread: puts the rendered audio into the project, one undo step */
bool placeBounce(Session&, const Bounce&, tk::Audio);
inline bool runBounce(Session& s, const Bounce& b) { return b.project && placeBounce(s, b, tk::renderOffline(b.project, b.options)); }
} // namespace ui
