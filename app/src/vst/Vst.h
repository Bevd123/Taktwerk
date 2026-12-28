// VST3 hosting: the catalogue of installed plug-ins, scanning in a child process and the guard against crashing plug-ins.
// The engine side (the ExternalProvider) is in Host.h.
#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <map>
#include <mutex>
#include <optional>
#include <set>

namespace ui::vst {
/** one plug-in of the catalogue. type is the module type stored in projects: "ext:vst3:<unique id>" */
struct Info { std::string type; juce::String name, maker, version, category, file; bool instrument = false; juce::PluginDescription desc; };
struct Blocked { juce::String file, reason; };

/** the program started as scan child ("--tk-vst-scan <plug-in> <result file>"): does the job and returns true; the application then quits with code */
bool runScanChild(const juce::StringArray& args, int& code);
constexpr const char* kScanArg = "--tk-vst-scan";
/** true once the program has asked runScanChild at its start: only then may it start itself to scan */
bool canScanItself();

/** where catalogue, guard files and own plug-in presets live: $TK_SETTINGS/vst, else the user's application data */
juce::File dataDir();
/** writes a file in one step (temporary file, then rename) */
bool writeText(const juce::File&, const juce::String&);

/** all known plug-ins, cached on disk. Change messages arrive on the message thread; reading is safe from any thread */
class Catalog : public juce::ChangeBroadcaster, private juce::Thread, private juce::DeletedAtShutdown {
public:
    /** file = cache; scanner = program started for each plug-in (default: this program, if it can; else no scanning) */
    explicit Catalog(const juce::File& file, const juce::File& scanner = {}); ~Catalog() override;
    static Catalog& get();                                                  // the application's catalogue (created on first use)
    static void install(std::unique_ptr<Catalog>);                          // tests: an own one; nullptr removes it

    std::vector<Info> plugins() const; std::vector<Blocked> blocked() const;
    std::optional<Info> find(const std::string& type) const; int count() const;
    juce::StringArray folders() const; void addFolder(const juce::File&); void removeFolder(const juce::File&);   // own ones
    static juce::FileSearchPath standardFolders();
    void setUseStandardFolders(bool b) { standard = b; }

    /** looks for new, changed and removed files in the background; unchanged ones keep their cache entry. all = also what did not change */
    void scan(bool all = false); void retry(const juce::String& file); void cancel();
    bool scanning() const { return busy; }
    struct Progress { int done = 0, total = 0; juce::String current; }; Progress progress() const;
    bool everScanned() const;
    int timeoutMs = 40000;
    int started() const { return children; }                                // scan children started so far
private:
    struct Entry { juce::int64 stamp = 0, size = 0; juce::String blocked; std::vector<juce::PluginDescription> found; };
    void run() override; void load(); void save() const; void scanFile(const juce::String& file); juce::StringArray findFiles() const;
    static std::pair<juce::int64, juce::int64> stampOf(const juce::File&);
    mutable std::mutex m; std::map<juce::String, Entry> entries; juce::StringArray own, retries; Progress prog; bool full = false, again = false, scanned = false;
    juce::File file, scanner; std::atomic<bool> busy { false }, standard { true }; std::atomic<int> children { 0 };
};

/** module type of a description, and the other way round */
std::string typeOf(const juce::PluginDescription&);
inline bool isExternal(const std::string& type) { return type.rfind("ext:", 0) == 0; }
} // namespace ui::vst
