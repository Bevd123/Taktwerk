// Application: window, audio device, command line.
#include "src/MainView.h"
namespace {
class Host final : juce::AudioIODeviceCallback {                              // audio device -> engine, plus sample preview
public:
    explicit Host(ui::Session& x) : s(x) { s.previewSample = [this](tk::SamplePtr p) { const juce::SpinLock::ScopedLockType l(pl); std::swap(prev, p); at = 0; }; s.stopPreview = [this] { tk::SamplePtr p; const juce::SpinLock::ScopedLockType l(pl); std::swap(prev, p); }; error = dev.initialiseWithDefaultDevices(0, 2); dev.addAudioCallback(this); }
    ~Host() override { dev.removeAudioCallback(this); dev.closeAudioDevice(); s.setEngine(nullptr); s.previewSample = nullptr; s.stopPreview = nullptr; }
    juce::AudioDeviceManager dev; juce::String error; double load() const { return s.engine() ? s.engine()->load() : 0; }
private:
    void audioDeviceAboutToStart(juce::AudioIODevice* d) override { rate = d->getCurrentSampleRate(); auto e = std::make_unique<tk::Engine>(rate, -1); auto* raw = e.get(); auto put = [this, raw] { cur = nullptr; { const juce::SpinLock::ScopedLockType l(el); cur = nullptr; } s.setEngine(std::unique_ptr<tk::Engine>(raw)); const juce::SpinLock::ScopedLockType l(el); cur = raw; }; e.release(); if (juce::MessageManager::getInstance()->isThisTheMessageThread()) put(); else juce::MessageManager::callAsync(put); }
    void audioDeviceStopped() override {}
    void audioDeviceIOCallbackWithContext(const float* const*, int, float* const* o, int ch, int n, const juce::AudioIODeviceCallbackContext&) override {
        for (int c = 0; c < ch; c++) juce::FloatVectorOperations::clear(o[c], n); if (ch < 2) return; { const juce::SpinLock::ScopedTryLockType l(el); if (l.isLocked() && cur) cur->process(o[0], o[1], n); }
        const juce::SpinLock::ScopedTryLockType l(pl); if (l.isLocked() && prev) { const double st = prev->sampleRate / rate; for (int i = 0; i < n && at < prev->frames() - 1; i++, at += st) { const int k = (int)at; const float f = (float)(at - k); o[0][i] += .7f * (prev->left()[k] * (1 - f) + prev->left()[k + 1] * f); o[1][i] += .7f * (prev->right()[k] * (1 - f) + prev->right()[k + 1] * f); } }
    }
    ui::Session& s; double rate = 44100, at = 0; tk::Engine* cur = nullptr; juce::SpinLock el, pl; tk::SamplePtr prev;
};
struct App final : juce::JUCEApplication {
    struct Window final : juce::DocumentWindow { Window(ui::MainView* v) : DocumentWindow("Taktwerk", ui::col::panel, allButtons) { setUsingNativeTitleBar(true); setContentOwned(v, true); setResizable(true, true); setResizeLimits(900, 560, 6000, 4000); if (auto* d = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()) { const auto a = d->userArea; centreWithSize(std::min(getWidth(), a.getWidth()), std::min(getHeight(), a.getHeight() - 30)); } setVisible(true); } void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); } };
    std::unique_ptr<ui::Look> look; std::unique_ptr<ui::Session> s; std::unique_ptr<Host> host; std::unique_ptr<Window> w;
    const juce::String getApplicationName() override { return "Taktwerk"; } const juce::String getApplicationVersion() override { return TK_VERSION; } bool moreThanOneInstanceAllowed() override { return true; }
    void initialise(const juce::String&) override {
        const auto a = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getSiblingFile("assets"); if (a.isDirectory()) tk::setAssetsDir(ui::utf8(a.getFullPathName())); look = std::make_unique<ui::Look>(); juce::LookAndFeel::setDefaultLookAndFeel(look.get());
        try { tk::Defs::get(); s = std::make_unique<ui::Session>(); auto* v = new ui::MainView(*s); w = std::make_unique<Window>(v); host = std::make_unique<Host>(*s); v->audioLoad = [this] { return host ? host->load() : 0; }; v->quit = [this] { quit(); }; v->audioSettings = [this] { auto* q = new juce::AudioDeviceSelectorComponent(host->dev, 0, 0, 2, 2, false, false, true, false); q->setSize(540, 400); juce::DialogWindow::LaunchOptions o; o.content.setOwned(q); o.dialogTitle = "Audio-Einstellungen"; o.dialogBackgroundColour = ui::col::panel; o.launchAsync(); };
            juce::StringArray f; for (auto& x : getCommandLineParameterArray()) { const auto y = juce::File::getCurrentWorkingDirectory().getChildFile(x.unquoted()); if (y.existsAsFile()) f.add(y.getFullPathName()); } if (f.isEmpty()) { s->openFile(juce::File(ui::str(tk::assetsDir())).getChildFile("demos/nachtfahrt.json")); } else v->load(f); if (host->error.isNotEmpty()) v->toast(host->error); v->grabKeyboardFocus(); }
        catch (const std::exception& e) { juce::AlertWindow::showAsync(juce::MessageBoxOptions().withTitle("Taktwerk").withMessage(ui::str(e.what())).withButton("Beenden", 0), [this](int) { quit(); }); }
    }
    void systemRequestedQuit() override { if (s && s->dirty()) ui::sure("Taktwerk beenden?", ui::operator""_u("Das Projekt hat ungespeicherte Änderungen.", 43), "Beenden", [this] { quit(); }); else quit(); }
    void shutdown() override { if (host) host.reset(); w = nullptr; s = nullptr; juce::LookAndFeel::setDefaultLookAndFeel(nullptr); look = nullptr; }
};
}
START_JUCE_APPLICATION(App)
