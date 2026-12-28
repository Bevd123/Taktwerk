// Plug-in instances as engine modules (tk/external.h). Instances are created and destroyed on the message thread and processed by the engine.
#pragma once
#include <atomic>
#include "Guard.h"
#include "tk/external.h"

namespace ui::vst {
/** one loaded plug-in. Shared by its engine module and its window, destroyed on the message thread */
class Plug final : public juce::AudioProcessorListener, public juce::AudioPlayHead {
public:
    Plug(std::unique_ptr<juce::AudioPluginInstance>, const Info&); ~Plug() override;
    juce::AudioPluginInstance& instance() { return *inst; }
    const Info info; char tag[256] = {};
    /** the data JSON of tk/external.h with the current state; any thread that may lock the message thread */
    std::string capture(); void restore(std::string_view json);
    /** takes the definition: from then on parameter changes of the plug-in reach the host with its indexes */
    void bind(const tk::ModuleDef&, std::shared_ptr<tk::ExternalHost>);
    juce::AudioProcessorParameter* parameter(int defIndex) const { return defIndex >= 0 && defIndex < (int)params.size() ? params[(size_t)defIndex] : nullptr; }
    std::atomic<int> latency { 0 }, watchers { 0 };                        // watchers: open windows (the instrument then keeps running)
    juce::Optional<PositionInfo> getPosition() const override { return position; }
    PositionInfo position;
private:
    void audioProcessorParameterChanged(juce::AudioProcessor*, int, float) override;
    void audioProcessorChanged(juce::AudioProcessor*, const ChangeDetails&) override;
    void audioProcessorParameterChangeGestureBegin(juce::AudioProcessor*, int) override;
    void audioProcessorParameterChangeGestureEnd(juce::AudioProcessor*, int) override;
    std::unique_ptr<juce::AudioPluginInstance> inst; std::shared_ptr<tk::ExternalHost> host; const tk::ModuleDef* def = nullptr;
    std::vector<int> toDef; std::vector<juce::AudioProcessorParameter*> params;
};
/** what the engine's instances offer to the interface (Engine::externalPlugin, then dynamic_cast) */
struct Module : tk::ExternalPlugin { virtual std::shared_ptr<Plug> plug() const = 0; };

class Provider final : public tk::ExternalProvider {
public:
    std::shared_ptr<const tk::ModuleDef> def(std::string_view type, std::string_view data) override;
    std::unique_ptr<tk::Instrument> instrument(std::string_view, std::string_view, const std::shared_ptr<const tk::ModuleDef>&, const tk::ExternalSetup&) override;
    std::unique_ptr<tk::Effect> effect(std::string_view, std::string_view, const std::shared_ptr<const tk::ModuleDef>&, const tk::ExternalSetup&) override;
    /** plug-ins left out because they crashed last time and were asked for since (each reported once) */
    std::vector<guard::Suspect> takeAsked();
    void forget(const std::string& type);                                  // after a rescan: read its parameters again
    void dropSpares();
    int created = 0;                                                        // instances made (tests: nothing is rebuilt by an edit)
private:
    std::shared_ptr<Plug> make(const std::string& type); std::shared_ptr<Plug> take(const std::string& type);
    std::map<std::string, std::shared_ptr<const tk::ModuleDef>> defs; std::map<std::string, std::shared_ptr<Plug>> spares;
    std::vector<guard::Suspect> asked; std::set<std::string> told;
};
/** 0..1 -> parameters as the engine and the knobs understand them (public for the tests) */
tk::ParamDef describe(juce::AudioProcessorParameter&);
/** runs f on the message thread and waits (export thread); runs it directly if this is the message thread */
void onMessageThread(const std::function<void()>& f);
} // namespace ui::vst
