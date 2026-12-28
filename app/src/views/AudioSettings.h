// Settings page for audio and MIDI devices, and the message bar that appears when there is no sound.
#pragma once
#include "../AudioHost.h"
#include "../Kit.h"

namespace ui {
class AudioSettings final : public juce::Component, private juce::ChangeListener, private juce::Timer {
public:
    explicit AudioSettings(AudioHost&); ~AudioSettings() override;
    void resized() override; void paint(juce::Graphics&) override;
    void refresh();                                      // rebuild the lists from the host
    void tick();                                         // meters and figures; the timer calls it
    /** for tests */
    juce::ComboBox &drivers() { return driver; } juce::ComboBox &devices() { return device; } juce::ComboBox &buffers() { return buffer; } juce::String latencyText() const { return latency.getText(); } juce::String hintText() const { return hint.getText(); }
    int contentHeight() const { return page.getHeight(); }
    /** the one settings window; opens it or brings it to the front */
    static void show(AudioHost&);
    static void closeWindow();

private:
    struct Meter : juce::Component { float level = 0; void set(float); void paint(juce::Graphics&) override; };
    struct Page : juce::Component { AudioSettings* owner = nullptr; void paint(juce::Graphics&) override; };
    void changeListenerCallback(juce::ChangeBroadcaster*) override { refresh(); }
    void timerCallback() override { tick(); }
    void layout(); void choose(std::function<void(AudioHost::Setup&)>);
    juce::Label* text(juce::Label&, const juce::String& = {}, float size = 13, juce::Colour = col::ink);

    AudioHost& host; juce::Viewport view; Page page;
    juce::Label status, lDriver, lDevice, lOut, lRate, lBuffer, lInput, lWorkers, latency, monitorNote, measureText, cpuText, dropText, hint, midiNone, mapHead;
    juce::ComboBox driver, device, outPair, rate, buffer, input, workers;
    juce::TextButton automatic { "Automatisch wählen"_u }, tone { "Testton" }, panel { "Treiber-Fenster" }, measure { "Latenz messen" }, reset { "Zurücksetzen"_u }, cancelLearn { "Abbrechen" };
    juce::ToggleButton monitor { "Mithören"_u };
    juce::Slider monitorLevel;
    Meter outL, outR, cpu, midiLamp;
    struct Channel { std::unique_ptr<juce::ToggleButton> on; std::unique_ptr<Meter> meter; int index; }; std::vector<Channel> channels;
    std::vector<std::unique_ptr<juce::ToggleButton>> midi;
    struct Map { std::unique_ptr<juce::Label> text; std::unique_ptr<juce::TextButton> remove; }; std::vector<Map> maps;
    struct Head { juce::String title; juce::Rectangle<int> area; }; std::vector<Head> heads;
    uint32_t midiSeen = 0; std::string learnShown;
};

/** bar at the bottom of the main window while nothing or another device plays. Add it to the window content; it places itself */
class AudioBanner final : public juce::Component, private juce::ChangeListener {
public:
    AudioBanner(AudioHost&, std::function<void()> openSettings); ~AudioBanner() override;
    void resized() override; void paint(juce::Graphics&) override; void parentSizeChanged() override { place(); } void parentHierarchyChanged() override { place(); }
    void update();
private:
    void changeListenerCallback(juce::ChangeBroadcaster*) override { update(); }
    void place();
    AudioHost& host; juce::Label text; juce::TextButton settings { "Einstellungen" }; juce::TextButton close { "OK" }; juce::String dismissed;
};
} // namespace ui
