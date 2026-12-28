// Internal: how mixer and engine see external modules (tk/external.h). A Core is one live plug-in instance. It outlives mixers:
// every mixer holds its own thin wrapper around it, so no edit, however the graph changes, has to rebuild the plug-in.
#pragma once
#include <mutex>
#include "tk/external.h"

namespace tk::ext {
struct Core;

/** what the two wrappers share; both calls on the audio thread */
struct Module {
    virtual ~Module() = default;
    /** this wrapper is now the one that drives the instance; wrappers of older graphs pass through from here on */
    virtual void claim() = 0;
    virtual void position(const ExternalPosition&) = 0;
    /** a new project was taken over (audio thread): parameters set live and not in it go back; `automated` ones are left alone */
    virtual void revert(const std::vector<float>& project, const std::vector<char>& automated) = 0;
};

/** the instances of one engine (or of one offline render) */
class Registry {
public:
    explicit Registry(double sampleRate, bool offline = false, Registry* lender = nullptr) : sr(sampleRate), offline(offline), lender(lender) {}
    /** the instance for this channel (fx = false) or effect slot: the running one if it fits, else a new one; a changed state is handed
     *  to the running one. Never returns null. `taken`: instances already used by the graph being built (duplicate ids) */
    std::shared_ptr<Core> acquire(const std::string& id, const std::string& type, bool fx, const PExt&, const std::string& data, const std::vector<const Core*>& taken);
    std::shared_ptr<Core> find(std::string_view id, std::string_view type = {}) const;
    std::vector<std::shared_ptr<Core>> all() const;
    /** the next acquire for this id builds a new instance */
    void retire(const Core&);
    const double sr;
private:
    const bool offline; Registry* const lender;
    mutable std::mutex lock; mutable std::vector<std::weak_ptr<Core>> cores;
};
/** exporting: the graph is an offline render; a borrowed playing instance pauses until the wrapper is destroyed */
std::unique_ptr<Instrument> wrapInstrument(const std::shared_ptr<Core>&, Module*&, bool exporting);
std::unique_ptr<Effect> wrapEffect(const std::shared_ptr<Core>&, Module*&, bool exporting);
int latency(const Core&); bool failed(const Core&); bool missing(const Core&); const std::string& name(const Core&);

/** fills params and ext of a loaded or newly chosen external module from the values stored by id */
void describe(const std::string& type, const std::string& data, const std::vector<std::pair<std::string, float>>& stored, std::vector<float>& params, PExt& out);

/** control side of Engine::pollExternal and captureExternal */
void poll(Registry&, const Project&, std::vector<ExternalEvent>& out, bool& realign);
bool capture(Registry&, Project&, std::string_view id);
std::shared_ptr<ExternalPlugin> pluginOf(const Registry&, std::string_view id);
} // namespace tk::ext
