// Scanning. A plug-in that crashes or hangs does so in a child process: it ends up on the block list, the program goes on.
#include "Vst.h"

namespace ui::vst {
namespace {
Catalog* installed = nullptr;
bool itself = false;
juce::String utf(const char* s) { return juce::String::fromUTF8(s); }
}

std::string typeOf(const juce::PluginDescription& d) { return ("ext:vst3:" + juce::String::toHexString(d.uniqueId).paddedLeft('0', 8)).toStdString(); }

juce::File dataDir() {
    const auto env = juce::SystemStats::getEnvironmentVariable("TK_SETTINGS", {});
    return (env.isNotEmpty() ? juce::File(env) : juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Taktwerk")).getChildFile("vst");
}
bool writeText(const juce::File& f, const juce::String& text) {
    if (!f.getParentDirectory().createDirectory().wasOk()) return false;
    juce::TemporaryFile t(f); return t.getFile().replaceWithText(text) && t.overwriteTargetFileWithTemporary();
}

bool canScanItself() { return itself; }
bool runScanChild(const juce::StringArray& args, int& code) {
    itself = true; const int at = args.indexOf(kScanArg); if (at < 0) return false;
    code = 2; if (at + 2 >= args.size()) return true;
    juce::VST3PluginFormatHeadless format; juce::OwnedArray<juce::PluginDescription> found;
    format.findAllTypesForFile(found, args[at + 1].unquoted());
    juce::XmlElement x("scan"); for (auto* d : found) x.addChildElement(d->createXml().release());
    code = writeText(juce::File(args[at + 2].unquoted()), x.toString()) ? 0 : 2;
    return true;
}

Catalog& Catalog::get() { if (!installed) installed = new Catalog(dataDir().getChildFile("plugins.xml")); return *installed; }   // JUCE deletes it at shutdown
void Catalog::install(std::unique_ptr<Catalog> c) { delete installed; installed = c.release(); }
Catalog::Catalog(const juce::File& f, const juce::File& s) : Thread("VST-Suche"), file(f), scanner(s != juce::File() ? s : canScanItself() ? juce::File::getSpecialLocation(juce::File::currentExecutableFile) : juce::File()) { load(); }
Catalog::~Catalog() { cancel(); if (installed == this) installed = nullptr; }
void Catalog::cancel() { signalThreadShouldExit(); stopThread(timeoutMs + 5000); busy = false; }

juce::FileSearchPath Catalog::standardFolders() { return juce::VST3PluginFormatHeadless().getDefaultLocationsToSearch(); }

std::vector<Info> Catalog::plugins() const {
    std::vector<Info> out; std::set<std::string> seen; std::lock_guard l(m);
    for (auto& [f, e] : entries) for (auto& d : e.found) {
        const auto t = typeOf(d); if (!seen.insert(t).second) continue;           // the same plug-in installed twice
        out.push_back({ t, d.name, d.manufacturerName, d.version, d.category, f, d.isInstrument, d });
    }
    std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.name.compareNatural(b.name) < 0; });
    return out;
}
std::optional<Info> Catalog::find(const std::string& type) const { for (auto& p : plugins()) if (p.type == type) return p; return {}; }
int Catalog::count() const { return (int)plugins().size(); }
std::vector<Blocked> Catalog::blocked() const { std::vector<Blocked> out; std::lock_guard l(m); for (auto& [f, e] : entries) if (e.blocked.isNotEmpty()) out.push_back({ f, e.blocked }); return out; }
juce::StringArray Catalog::folders() const { std::lock_guard l(m); return own; }
void Catalog::addFolder(const juce::File& d) { { std::lock_guard l(m); own.addIfNotAlreadyThere(d.getFullPathName()); } save(); sendChangeMessage(); }
void Catalog::removeFolder(const juce::File& d) { { std::lock_guard l(m); own.removeString(d.getFullPathName()); } save(); sendChangeMessage(); }
bool Catalog::everScanned() const { std::lock_guard l(m); return scanned; }
Catalog::Progress Catalog::progress() const { std::lock_guard l(m); return prog; }

void Catalog::load() {
    const auto x = juce::parseXML(file); if (!x || !x->hasTagName("catalogue")) return;
    scanned = x->getBoolAttribute("scanned");
    for (auto* e : x->getChildIterator()) {
        if (e->hasTagName("folder")) own.add(e->getStringAttribute("path"));
        if (!e->hasTagName("file")) continue;
        Entry n; n.stamp = e->getStringAttribute("stamp").getLargeIntValue(); n.size = e->getStringAttribute("size").getLargeIntValue(); n.blocked = e->getStringAttribute("blocked");
        for (auto* d : e->getChildIterator()) { juce::PluginDescription q; if (q.loadFromXml(*d)) n.found.push_back(q); }
        entries[e->getStringAttribute("path")] = std::move(n);
    }
}
void Catalog::save() const {
    juce::XmlElement x("catalogue");
    {
        std::lock_guard l(m); x.setAttribute("scanned", scanned);
        for (auto& f : own) x.createNewChildElement("folder")->setAttribute("path", f);
        for (auto& [f, e] : entries) {
            auto* n = x.createNewChildElement("file"); n->setAttribute("path", f); n->setAttribute("stamp", juce::String(e.stamp)); n->setAttribute("size", juce::String(e.size));
            if (e.blocked.isNotEmpty()) n->setAttribute("blocked", e.blocked);
            for (auto& d : e.found) n->addChildElement(d.createXml().release());
        }
    }
    writeText(file, x.toString());
}

/** newest change and total size; a bundle counts all its files */
std::pair<juce::int64, juce::int64> Catalog::stampOf(const juce::File& f) {
    if (!f.isDirectory()) return { f.getLastModificationTime().toMilliseconds(), f.getSize() };
    juce::int64 stamp = 0, size = 0;
    for (const auto& e : juce::RangedDirectoryIterator(f, true, "*", juce::File::findFiles)) { stamp = std::max(stamp, e.getModificationTime().toMilliseconds()); size += e.getFileSize(); }
    return { stamp, size };
}
/** every *.vst3 below the folders, without looking inside bundles */
juce::StringArray Catalog::findFiles() const {
    juce::StringArray out; juce::FileSearchPath paths; if (standard) paths = standardFolders(); for (auto& f : folders()) paths.add(juce::File(f));
    std::function<void(const juce::File&, int)> walk = [&](const juce::File& d, int depth) {
        if (depth > 6 || threadShouldExit()) return;
        for (auto& f : d.findChildFiles(juce::File::findFilesAndDirectories | juce::File::ignoreHiddenFiles, false)) {
            if (f.hasFileExtension("vst3")) out.addIfNotAlreadyThere(f.getFullPathName()); else if (f.isDirectory() && !f.isSymbolicLink()) walk(f, depth + 1);
        }
    };
    for (int i = 0; i < paths.getNumPaths(); i++) { const auto d = paths[i]; if (d.hasFileExtension("vst3") && !d.getFileName().startsWithChar('.')) out.addIfNotAlreadyThere(d.getFullPathName()); else walk(d, 0); }
    out.sortNatural(); return out;
}

void Catalog::scan(bool all) {
    if (scanner == juce::File()) return;
    { std::lock_guard l(m); full = full || all; again = true; }
    if (!isThreadRunning()) { busy = true; startThread(juce::Thread::Priority::low); }
    else notify();
}
void Catalog::retry(const juce::String& f) { { std::lock_guard l(m); retries.addIfNotAlreadyThere(f); } scan(false); }

void Catalog::run() {
    while (!threadShouldExit()) {
        bool all; juce::StringArray forced;
        { std::lock_guard l(m); if (!again) { busy = false; break; } again = false; all = full; full = false; forced = retries; retries.clear(); prog = {}; }
        const auto files = findFiles(); juce::StringArray todo;
        for (auto& f : files) {
            const auto [stamp, size] = stampOf(juce::File(f)); std::lock_guard l(m); const auto i = entries.find(f);
            if (all || forced.contains(f) || i == entries.end() || i->second.stamp != stamp || i->second.size != size) todo.add(f);
        }
        { std::lock_guard l(m); std::erase_if(entries, [&](auto& e) { return !files.contains(e.first); }); prog.total = todo.size(); }
        sendChangeMessage();
        for (auto& f : todo) {
            if (threadShouldExit()) break;
            { std::lock_guard l(m); prog.current = juce::File(f).getFileNameWithoutExtension(); }
            sendChangeMessage(); scanFile(f);
            { std::lock_guard l(m); prog.done++; }
            save(); sendChangeMessage();
        }
        if (!threadShouldExit()) { { std::lock_guard l(m); scanned = true; prog.current.clear(); } save(); }
    }
    busy = false; sendChangeMessage();
}

void Catalog::scanFile(const juce::String& f) {
    Entry e; std::tie(e.stamp, e.size) = stampOf(juce::File(f));
    const auto result = juce::File::createTempFile(".tkscan"); juce::ChildProcess child; children++;
    if (!child.start(juce::StringArray { scanner.getFullPathName(), kScanArg, f, result.getFullPathName() }, 0)) e.blocked = utf("Prüfprogramm ließ sich nicht starten");
    else {
        const auto t0 = juce::Time::getMillisecondCounter();
        while (child.isRunning() && !threadShouldExit() && juce::Time::getMillisecondCounter() - t0 < (juce::uint32)timeoutMs) wait(15);
        if (child.isRunning()) { child.kill(); if (threadShouldExit()) { result.deleteFile(); return; } e.blocked = utf("antwortet nicht (Zeitüberschreitung)"); }
        else if (const auto x = juce::parseXML(result); x && x->hasTagName("scan")) { for (auto* d : x->getChildIterator()) { juce::PluginDescription q; if (q.loadFromXml(*d)) e.found.push_back(q); } if (e.found.empty()) e.blocked = utf("enthält kein ladbares Plug-in"); }
        else e.blocked = utf("beim Prüfen abgestürzt");
    }
    result.deleteFile(); std::lock_guard l(m); entries[f] = std::move(e);
}
} // namespace ui::vst
