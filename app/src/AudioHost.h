// Audio and MIDI devices: owns the driver, feeds the engine, hands the input to listeners (recording), MIDI keyboards and MIDI learn.
// Contract for recording (P4): InputListener, InputSource, inputSource(). Everything not marked "audio thread" is for the message thread.
#pragma once
#include <array>
#include <atomic>
#include <set>
#include "Session.h"

namespace ui {
/** hostFrame counts samples since the program started: it never goes back, also not when the device is reopened. */
struct InputListener {
    virtual ~InputListener() = default;
    /** audio thread, once per block: no locks, no allocation. ch[0..channels-1] are the enabled inputs (never null), channels may be 0.
     *  hostFrame = number of the first sample; the output of the same block has the same number */
    virtual void audioIn(const float* const* ch, int channels, int frames, int64_t hostFrame) = 0;
    /** audio thread, before audioIn of the next block after the message arrived (same thread as audioIn, so one queue is enough).
     *  hostFrame = estimated frame of arrival, at or shortly before the start of this block. Raw messages: sustain is not applied */
    virtual void midiIn(const juce::MidiMessage&, int64_t hostFrame) = 0;
    /** audio thread, after the engine has rendered the block: may add to what is heard (metronome). Same hostFrame as audioIn */
    virtual void audioOut(float* /*l*/, float* /*r*/, int /*frames*/, int64_t /*hostFrame*/) {}
    /** audio thread, right before the engine renders the block that starts at hostFrame: >= 0 = the transport starts that many samples
     *  into it (Engine::livePlayIn) */
    virtual int64_t playIn(int64_t /*hostFrame*/) { return -1; }
    /** message thread, while no audio callback runs for this listener: sample rate, channels or latency may be new */
    virtual void inputChanged() {}
};
/** what a recorder needs from the host; tests implement it themselves */
struct InputSource {
    struct Info {
        double sampleRate = 0; int channels = 0, blockSize = 0;
        int inputLatency = 0, outputLatency = 0;     // samples, as the driver reports them
        int measuredRoundTrip = 0;                   // samples from the loopback test, 0 = never measured
        bool running = false;
        /** an input sample hostFrame belongs to the output that was rendered this many samples earlier */
        int roundTrip() const { return measuredRoundTrip > 0 ? measuredRoundTrip : inputLatency + outputLatency; }
    };
    /** transport at the start of the current block. Read it inside audioIn for an exact pairing with hostFrame */
    struct Clock { int64_t frame = 0; double tick = 0; bool playing = false; };
    virtual ~InputSource() = default;
    virtual void addInputListener(InputListener*) = 0;
    virtual void removeInputListener(InputListener*) = 0;   // returns only when the audio thread has let go of it
    virtual Info info() const = 0;
    virtual Clock clock() const = 0;                        // any thread
};
/** the running AudioHost, nullptr without one */
InputSource* inputSource();
/** entries "MIDI-Regler zuweisen" / "... entfernen" for a parameter menu; adds nothing without an AudioHost */
void midiMenu(juce::PopupMenu&, const std::string& path);

class AudioHost final : public InputSource, public juce::ChangeBroadcaster, private juce::Timer, private juce::AsyncUpdater, private juce::AudioIODeviceCallback,
                        private juce::MidiInputCallback, private juce::AudioIODeviceType::Listener,
                        private Session::Listener {
public:
    /** what the user chose; "" / 0 = automatic. Remembered even while the device is missing */
    struct Setup {
        juce::String type, output, input;            // input: device name, "" = no input
        double rate = 0; int buffer = 0, outPair = 0;
        uint32_t inputs = 3;                         // bit per input channel of the device
        bool operator==(const Setup&) const = default;
    };
    enum class Status { Ok, Fallback /* another device than the chosen one plays */, Silent /* nothing plays */ };
    using Types = std::vector<std::unique_ptr<juce::AudioIODeviceType>>;

    /** settings: file that remembers everything ({} = per computer, or $TK_SETTINGS/audio.xml). types: empty = the system's drivers (tests pass fakes) */
    AudioHost(Session&, juce::File settings = {}, Types types = {});
    ~AudioHost() override;

    // devices
    juce::StringArray typeNames() const;
    juce::StringArray deviceNames(const juce::String& type, bool inputs) const;
    bool separateInputs(const juce::String& type) const;
    const Setup& wanted() const { return want; }
    const Setup& actual() const { return used; }         // what is open now; output empty = nothing
    /** user choice: remembered, then opened. Returns the German error, "" if the chosen device plays */
    juce::String apply(const Setup&);
    Status status() const { return state; }
    juce::String message() const { return note; }        // German, empty when all is well
    juce::Array<double> rates() const; juce::Array<int> bufferSizes() const;
    juce::StringArray outputChannels() const, inputChannels() const;
    bool hasControlPanel() const; void showControlPanel();
    int workers() const { return threads; } void setWorkers(int);   // -1 = automatic; rebuilds the engine

    // performance
    double load() const { return cpu.load(); }           // share of the block time, smoothed
    int dropouts() const; void resetDropouts();

    // levels (0..1 peak since the last call) and helpers
    std::array<float, 2> takeOutputPeak();
    float takeInputPeak(int channel);
    void testTone();
    bool monitoring() const { return monOn.load(); } void setMonitoring(bool);      // never remembered: off at every start
    float monitorLevel() const { return monGain.load(); } void setMonitorLevel(float);

    // loopback latency test: output must be connected (cable or microphone) to an input
    enum class Measure { Idle, Running, Done, Failed };
    bool startMeasure();                                 // false without input or device
    Measure measureState() const { return measureRes; }

    // MIDI
    struct MidiDevice { juce::String id, name; bool enabled, open; };
    std::vector<MidiDevice> midiDevices() const;
    void setMidiEnabled(const juce::String& id, bool);
    uint32_t midiCount() const { return midiSeen.load(); }   // for an activity lamp
    /** any thread (the MIDI callback ends here) */
    void postMidi(const juce::MidiMessage&);
    void learn(const std::string& path);                 // the next controller that moves gets this parameter
    void cancelLearn() { learnPath.clear(); sendChangeMessage(); }
    const std::string& learning() const { return learnPath; }
    struct Mapping { int channel, controller; std::string path; };
    const std::vector<Mapping>& mappings() const { return maps; }
    void unmap(const std::string& path);
    bool mapped(const std::string& path) const;
    juce::String parameterName(const std::string& path) const;   // "" if the open project has no such parameter

    // InputSource
    void addInputListener(InputListener*) override; void removeInputListener(InputListener*) override;
    Info info() const override; Clock clock() const override;

    /** what the timer does. Tests switch the timer off and call it with their own time in seconds */
    void ownClock() { stopTimer(); }
    void poll(double now);
    double stallSeconds = 2.0;                           // no callback for this long = device gone

private:
    static constexpr int kListeners = 8, kQueue = 1024, kMaxIn = 32, kChunk = 1024;
    struct Midi { uint8_t d[3]; uint8_t size; double time; };
    struct Queue { juce::AbstractFifo fifo { kQueue }; Midi item[kQueue]; void push(const Midi&); bool pop(Midi&); };

    void timerCallback() override;
    void audioDeviceIOCallbackWithContext(const float* const*, int, float* const*, int, int, const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart(juce::AudioIODevice*) override; void audioDeviceStopped() override; void audioDeviceError(const juce::String&) override;
    void handleIncomingMidiMessage(juce::MidiInput*, const juce::MidiMessage& m) override { postMidi(m); }
    void audioDeviceListChanged() override;
    void handleAsyncUpdate() override;

    juce::AudioIODeviceType* type(const juce::String&) const;
    /** opens a device. The one playing goes on until the new one is open (unless it is the same). "" = playing */
    juce::String open(const Setup&);
    void close();
    void start(const Setup* skip = nullptr);             // wanted device, else the best that works
    void lose(const juce::String& why);
    std::vector<Setup> candidates() const;
    bool present(const Setup&) const;
    void listChanged();
    void report(Status, const juce::String&);
    void syncEngine();                                   // engine matches rate and workers, transport kept
    void detach(); void attach();                        // engine pointer of the audio thread
    void tellInputs();
    void waitForCallback() const;
    void load(const juce::File&); void save(); juce::String roundTripKey() const;
    void scanMidi(); void handleMidi(const Midi&); void allMidiOff(); void bendTo(float);
    void changed(uint32_t) override { publishChannels(); }
    void publishChannels();                              // which engine channel the MIDI keyboard plays, and where held notes' channels are now
    void playMidi(tk::Engine&, const Midi&, int offset); void releaseKey(tk::Engine&, int key, int offset); void releaseKeys(tk::Engine&, int offset);   // audio thread
    void finishMeasure();
    void render(const float* const* in, int ins, float* const* out, int outs, int offset, int n);

    Session& s; juce::File file; Types types;
    std::unique_ptr<juce::AudioIODevice> dev; Setup want, used; Status state = Status::Silent; juce::String note;
    int threads = -1, builtThreads = -2; double builtRate = 0;
    double clockNow = 0, lastAlive = -1, nextRetry = 0, retryWait = 3; uint32_t lastBlocks = 0; bool inStart = false;

    // audio thread
    std::atomic<tk::Engine*> live { nullptr }; std::atomic<uint32_t> epoch { 0 }, blocks { 0 };
    std::atomic<InputListener*> listeners[kListeners] {};
    std::atomic<double> rate { 0 }; std::atomic<bool> failed { false }, restarted { false }, quiet { false };
    std::atomic<int64_t> frames { 0 };
    std::atomic<uint32_t> clockSeq { 0 }; std::atomic<int64_t> clockFrame { 0 }; std::atomic<double> clockTick { 0 }; std::atomic<bool> clockPlaying { false };
    std::atomic<float> cpu { 0 }, outPeak[2] {}, inPeak[kMaxIn] {}; std::atomic<int> late { 0 };
    std::atomic<bool> monOn { false }; std::atomic<float> monGain { .7f }; float monNow = 0;
    std::atomic<int> toneLeft { 0 }; int toneTotal = 1; double tonePhase = 0, lastStart = 0; int warmup = 0;
    float mixL[kChunk] {}, mixR[kChunk] {}, silence[kChunk] {};
    // sample preview
    tk::SamplePtr previewKeep; std::atomic<const tk::Sample*> preview { nullptr }; double previewAt = 0;
    // latency test
    std::vector<float> probe, heard[2]; std::atomic<int> probePos { -1 }; Measure measureRes = Measure::Idle; int measured = 0; std::map<juce::String, int> roundTrips;
    // MIDI
    juce::SpinLock midiWrite; Queue toAudio, toUi; std::atomic<uint32_t> midiSeen { 0 };
    std::map<juce::String, std::unique_ptr<juce::MidiInput>> inputs; juce::Array<juce::MidiDeviceInfo> midiList; juce::StringArray midiOff;
    juce::MidiDeviceListConnection midiWatch; double nextMidiScan = 0;
    std::string bendChannel; float bend = 0;
    // MIDI notes go from the audio thread straight into the engine (liveNoteOn), placed by their arrival time, one block later.
    // A held key remembers a slot, not a channel index: indices move when channels are edited
    static constexpr int kSlots = 256; static constexpr int64_t kMidiNote = int64_t(1) << 40;   // ids apart from Session::noteOn's
    struct Key { int slot = -1; int64_t id = 0; bool sustained = false; };
    Key keys[128]; bool keyPedal = false; tk::Engine* keyEngine = nullptr; int64_t keySerial = 0;   // audio thread
    std::atomic<int> slotIndex[kSlots] {}, slotSelected { -1 }; std::atomic<bool> releaseAll { false };
    std::vector<std::string> slotIds;                                                              // message thread
    std::string learnPath; std::vector<Mapping> maps;
    std::unique_ptr<Session::Gesture> knob; std::string knobPath; double knobAt = -1;
    int devXrunBase = 0;

    JUCE_DECLARE_NON_COPYABLE(AudioHost)
};
} // namespace ui
