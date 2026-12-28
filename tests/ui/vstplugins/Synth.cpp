// Test instrument for the VST3 host: sine/square/saw voices, state with a text, programs, a resizable editor with sliders.
#include <juce_audio_processors/juce_audio_processors.h>

namespace {
struct Synth final : juce::AudioProcessor {
    juce::AudioParameterFloat* gain; juce::AudioParameterFloat* tune; juce::AudioParameterChoice* wave; juce::AudioParameterBool* bright;
    juce::String marker = "neu"; int program = 0;
    struct Voice { int note = -1; double phase = 0; float vel = 0; } voices[16]; double rate = 44100;
    Synth() : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)) {
        addParameter(gain = new juce::AudioParameterFloat({ "gain", 1 }, "Level", { 0.f, 1.f }, .5f, juce::AudioParameterFloatAttributes().withStringFromValueFunction([](float v, int) { return juce::String(juce::roundToInt(v * 100)) + " %"; })));
        addParameter(tune = new juce::AudioParameterFloat({ "tune", 1 }, "Tune", { -12.f, 12.f }, 0.f, juce::AudioParameterFloatAttributes().withLabel("st")));
        addParameter(wave = new juce::AudioParameterChoice({ "wave", 1 }, "Wave", { "Sine", "Square", "Saw" }, 0));
        addParameter(bright = new juce::AudioParameterBool({ "bright", 1 }, "Bright", false));
    }
    const juce::String getName() const override { return "TK Test Synth"; }
    void prepareToPlay(double r, int) override { rate = r; for (auto& v : voices) v = {}; }
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& l) const override { return l.getMainOutputChannelSet() == juce::AudioChannelSet::stereo() || l.getMainOutputChannelSet() == juce::AudioChannelSet::mono(); }
    void processBlock(juce::AudioBuffer<float>& b, juce::MidiBuffer& midi) override {
        b.clear(); auto it = midi.begin(); const float g = *gain, semis = *tune;
        for (int i = 0; i < b.getNumSamples(); i++) {
            for (; it != midi.end() && (*it).samplePosition <= i; ++it) {
                const auto m = (*it).getMessage();
                if (m.isNoteOn()) { for (auto& v : voices) if (v.note < 0) { v = { m.getNoteNumber(), 0, m.getFloatVelocity() }; break; } }
                else if (m.isNoteOff()) { for (auto& v : voices) if (v.note == m.getNoteNumber()) v.note = -1; }
                else if (m.isAllNotesOff() || m.isAllSoundOff()) for (auto& v : voices) v.note = -1;
            }
            float x = 0;
            for (auto& v : voices) if (v.note >= 0) {
                const float s = (float)std::sin(v.phase * juce::MathConstants<double>::twoPi);
                x += v.vel * (wave->getIndex() == 1 ? (s > 0 ? .7f : -.7f) : wave->getIndex() == 2 ? (float)(2 * v.phase - 1) : s);
                v.phase += 440.0 * std::pow(2.0, (v.note - 69 + semis) / 12.0) / rate; v.phase -= std::floor(v.phase);
            }
            for (int c = 0; c < b.getNumChannels(); c++) b.setSample(c, i, x * g * .5f);
        }
    }
    double getTailLengthSeconds() const override { return .1; }
    bool acceptsMidi() const override { return true; } bool producesMidi() const override { return false; }
    int getNumPrograms() override { return 3; } int getCurrentProgram() override { return program; }
    const juce::String getProgramName(int i) override { return i == 1 ? "Leise" : i == 2 ? juce::String::fromUTF8("Säge") : juce::String("Init"); }
    void setCurrentProgram(int i) override { program = i; *gain = i == 1 ? .2f : .5f; *wave = i == 2 ? 2 : 0; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock& d) override { juce::ValueTree t("synth"); t.setProperty("gain", gain->get(), nullptr); t.setProperty("tune", tune->get(), nullptr); t.setProperty("wave", wave->getIndex(), nullptr); t.setProperty("bright", bright->get(), nullptr); t.setProperty("marker", marker, nullptr); juce::MemoryOutputStream o(d, false); t.writeToStream(o); }
    void setStateInformation(const void* d, int n) override { const auto t = juce::ValueTree::readFromData(d, (size_t)n); if (!t.isValid()) return; *gain = (float)t["gain"]; *tune = (float)t["tune"]; *wave = (int)t["wave"]; *bright = (bool)t["bright"]; marker = t["marker"].toString(); }
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;
};
struct Editor final : juce::AudioProcessorEditor {
    juce::Slider gain, tune; juce::SliderParameterAttachment a, b;
    explicit Editor(Synth& s) : AudioProcessorEditor(s), a(*s.gain, gain), b(*s.tune, tune) {
        for (auto* x : { &gain, &tune }) { x->setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag); x->setTextBoxStyle(juce::Slider::TextBoxBelow, true, 80, 18); addAndMakeVisible(x); }
        setResizable(true, false); setResizeLimits(240, 160, 700, 500); setSize(360, 220);
    }
    void paint(juce::Graphics& g) override { g.fillAll(juce::Colour(0xff1d3b4a)); g.setColour(juce::Colours::white); g.setFont(juce::Font(juce::FontOptions(18.f))); g.drawText("TK Test Synth", getLocalBounds().removeFromTop(40), juce::Justification::centred); g.setColour(juce::Colour(0xffffb03a)); g.drawRect(getLocalBounds(), 3); }
    void resized() override { auto r = getLocalBounds().reduced(20).withTrimmedTop(30); gain.setBounds(r.removeFromLeft(r.getWidth() / 2)); tune.setBounds(r); }
};
juce::AudioProcessorEditor* Synth::createEditor() { return new Editor(*this); }
}
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Synth(); }
