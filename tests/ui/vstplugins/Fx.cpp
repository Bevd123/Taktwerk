// Test effect for the VST3 host: gain, sidechain, reported latency, state, no editor, and faults on demand.
// A copy of the bundle whose name contains "Crash" or "Hang" crashes or hangs as soon as it is loaded (for the scanner).
#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <thread>
#if JUCE_WINDOWS
 #include <windows.h>
#else
 #include <dlfcn.h>
#endif

namespace {
struct Trap {
    Trap() {
        char path[4096] = {};
#if JUCE_WINDOWS
        HMODULE m = nullptr; GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)(void*)&JUCEApplicationMarker, &m); GetModuleFileNameA(m, path, sizeof(path) - 1);
#else
        Dl_info info {}; static int here; if (dladdr(&here, &info) && info.dli_fname) std::strncpy(path, info.dli_fname, sizeof(path) - 1);
#endif
        if (std::strstr(path, "TkCrash")) std::abort();
        if (std::strstr(path, "TkHang")) for (;;) std::this_thread::sleep_for(std::chrono::seconds(1));
    }
#if JUCE_WINDOWS
    static void JUCEApplicationMarker() {}
#endif
} trap;

struct Fx final : juce::AudioProcessor, juce::AudioProcessorParameter::Listener, juce::AsyncUpdater {
    juce::AudioParameterFloat* gain; juce::AudioParameterFloat* side; juce::AudioParameterInt* delay; juce::AudioParameterChoice* fault;
    juce::AudioBuffer<float> line; int pos = 0;
    Fx() : AudioProcessor(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true).withInput("Sidechain", juce::AudioChannelSet::stereo(), false).withOutput("Output", juce::AudioChannelSet::stereo(), true)) {
        addParameter(gain = new juce::AudioParameterFloat({ "gain", 1 }, "Gain", { -24.f, 24.f }, 0.f, juce::AudioParameterFloatAttributes().withLabel("dB")));
        addParameter(side = new juce::AudioParameterFloat({ "side", 1 }, "Sidechain Mix", { 0.f, 1.f }, 0.f));
        addParameter(delay = new juce::AudioParameterInt({ "delay", 1 }, "Delay", 0, 4096, 0));
        addParameter(fault = new juce::AudioParameterChoice({ "fault", 1 }, "Fault", { "None", "Crash", "NaN" }, 0));
        delay->addListener(this);
    }
    ~Fx() override { delay->removeListener(this); cancelPendingUpdate(); }
    void parameterValueChanged(int, float) override { triggerAsyncUpdate(); } void parameterGestureChanged(int, bool) override {}
    void handleAsyncUpdate() override { setLatencySamples(delay->get()); }
    const juce::String getName() const override { return "TK Test Effect"; }
    void prepareToPlay(double, int) override { line.setSize(2, 8192); line.clear(); pos = 0; setLatencySamples(delay->get()); }
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& l) const override { return l.getMainOutputChannelSet() == juce::AudioChannelSet::stereo() && l.getMainInputChannelSet() == juce::AudioChannelSet::stereo(); }
    void processBlock(juce::AudioBuffer<float>& b, juce::MidiBuffer&) override {
        if (fault->getIndex() == 1) std::abort();
        auto main = getBusBuffer(b, true, 0); auto sc = getBusCount(true) > 1 && getBus(true, 1)->isEnabled() ? getBusBuffer(b, true, 1) : juce::AudioBuffer<float>();
        const float g = juce::Decibels::decibelsToGain(gain->get()), s = side->get(); const int d = delay->get();
        for (int i = 0; i < b.getNumSamples(); i++) {
            for (int c = 0; c < 2; c++) {
                line.setSample(c, pos, main.getSample(c, i));
                float x = line.getSample(c, (pos - d + line.getNumSamples()) % line.getNumSamples()) * g;
                if (sc.getNumChannels() > 0) x += s * sc.getSample(juce::jmin(c, sc.getNumChannels() - 1), i);
                main.setSample(c, i, fault->getIndex() == 2 ? std::numeric_limits<float>::quiet_NaN() : x);
            }
            pos = (pos + 1) % line.getNumSamples();
        }
    }
    double getTailLengthSeconds() const override { return delay->get() / juce::jmax(1.0, getSampleRate()); }
    bool acceptsMidi() const override { return false; } bool producesMidi() const override { return false; }
    int getNumPrograms() override { return 1; } int getCurrentProgram() override { return 0; } void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; } void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock& d) override { juce::MemoryOutputStream o(d, false); o.writeFloat(gain->get()); o.writeFloat(side->get()); o.writeInt(delay->get()); o.writeInt(fault->getIndex()); }
    void setStateInformation(const void* d, int n) override { if (n < 16) return; juce::MemoryInputStream i(d, (size_t)n, false); *gain = i.readFloat(); *side = i.readFloat(); *delay = i.readInt(); *fault = i.readInt(); }
    bool hasEditor() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
};
}
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Fx(); }
