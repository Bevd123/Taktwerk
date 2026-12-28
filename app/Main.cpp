// Application: window, audio and MIDI devices (src/AudioHost), command line.
#include "src/AudioHost.h"
#include "src/MainView.h"
#include "src/vst/Vst.h"
#include "src/views/AudioSettings.h"
namespace {
struct App final : juce::JUCEApplication {
    struct Window final : juce::DocumentWindow { Window(ui::MainView* v) : DocumentWindow("Taktwerk", ui::col::panel, allButtons) { setUsingNativeTitleBar(true); setContentOwned(v, true); setResizable(true, true); setResizeLimits(900, 560, 6000, 4000); if (auto* d = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()) { const auto a = d->userBounds.toNearestInt(); centreWithSize(std::min(getWidth(), a.getWidth()), std::min(getHeight(), a.getHeight() - 80)); } setVisible(true); } void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); } };
    std::unique_ptr<ui::Look> look; std::unique_ptr<ui::Session> s; std::unique_ptr<Window> w; std::unique_ptr<ui::AudioHost> host; std::unique_ptr<ui::AudioBanner> banner;
    const juce::String getApplicationName() override { return "Taktwerk"; } const juce::String getApplicationVersion() override { return TK_VERSION; } bool moreThanOneInstanceAllowed() override { return true; }
    void initialise(const juce::String&) override {
        { int code = 0; if (ui::vst::runScanChild(getCommandLineParameterArray(), code)) { setApplicationReturnValue(code); quit(); return; } }   // a hidden scan of a plug-in in its own process; must be the first thing
        const auto a = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getSiblingFile("assets"); if (a.isDirectory()) tk::setAssetsDir(ui::utf8(a.getFullPathName())); look = std::make_unique<ui::Look>(); juce::LookAndFeel::setDefaultLookAndFeel(look.get());
        try { tk::Defs::get(); s = std::make_unique<ui::Session>(); auto* v = new ui::MainView(*s); w = std::make_unique<Window>(v); host = std::make_unique<ui::AudioHost>(*s); auto settings = [this] { if (host) ui::AudioSettings::show(*host); }; v->audioLoad = [this] { return host ? host->load() : 0; }; v->quit = [this] { quit(); }; v->audioSettings = settings; banner = std::make_unique<ui::AudioBanner>(*host, settings); v->addChildComponent(*banner); banner->update();
            juce::StringArray f; for (auto& x : getCommandLineParameterArray()) { const auto y = juce::File::getCurrentWorkingDirectory().getChildFile(x.unquoted()); if (y.existsAsFile()) f.add(y.getFullPathName()); } if (f.isEmpty()) { s->openFile(juce::File(ui::str(tk::assetsDir())).getChildFile("demos/nachtfahrt.json")); } else v->load(f); v->grabKeyboardFocus(); }
        catch (const std::exception& e) { juce::AlertWindow::showAsync(juce::MessageBoxOptions().withTitle("Taktwerk").withMessage(ui::str(e.what())).withButton("Beenden", 0), [this](int) { quit(); }); }
    }
    void systemRequestedQuit() override { if (s && s->dirty()) ui::sure("Taktwerk beenden?", ui::operator""_u("Das Projekt hat ungespeicherte Änderungen.", 43), "Beenden", [this] { quit(); }); else quit(); }
    void shutdown() override { ui::AudioSettings::closeWindow(); banner = nullptr; host = nullptr; w = nullptr; s = nullptr; juce::LookAndFeel::setDefaultLookAndFeel(nullptr); look = nullptr; }
};
}
START_JUCE_APPLICATION(App)
