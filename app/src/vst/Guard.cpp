#include "Guard.h"
#include <atomic>
#include <cstring>
#include <fcntl.h>
#if JUCE_WINDOWS
 #include <io.h>
 #include <share.h>
 #include <sys/stat.h>
#else
 #include <unistd.h>
#endif

namespace ui::vst::guard {
namespace {
thread_local const char* current = nullptr;
std::atomic<const char*> editor { nullptr };
juce::File folder;
#if JUCE_WINDOWS
wchar_t crashPath[1024] = {};
#else
char crashPath[1024] = {};
#endif
void onCrash(void*) { noteCrash(); }
juce::File suspectFile() { return folder.getChildFile("verdacht.txt"); }
void write(const std::vector<Suspect>& l) {
    juce::String t; for (auto& s : l) t << juce::String(s.type) << "\t" << s.name << "\n";
    if (l.empty()) suspectFile().deleteFile(); else writeText(suspectFile(), t);
}
void add(std::vector<Suspect>& l, const juce::String& line) {
    const auto type = line.upToFirstOccurrenceOf("\t", false, false).trim().toStdString(); if (!isExternal(type)) return;
    for (auto& s : l) if (s.type == type) return;
    l.push_back({ type, line.fromFirstOccurrenceOf("\t", false, false).upToFirstOccurrenceOf("\n", false, false).trim() });
}
}

void start(const juce::File& dir) {
    folder = dir; folder.createDirectory();
    auto list = suspects();
    for (auto& f : folder.findChildFiles(juce::File::findFiles, false, "lade-*.txt;absturz.txt")) { add(list, f.loadFileAsString()); f.deleteFile(); }
    write(list);
    const auto path = folder.getChildFile("absturz.txt").getFullPathName();
#if JUCE_WINDOWS
    path.copyToUTF16(reinterpret_cast<juce::CharPointer_UTF16::CharType*>(crashPath), sizeof(crashPath) - 2);
#else
    path.copyToUTF8(crashPath, sizeof(crashPath) - 1);
#endif
    juce::SystemStats::setApplicationCrashHandler(onCrash);
}
std::vector<Suspect> suspects() { std::vector<Suspect> l; juce::StringArray lines; suspectFile().readLines(lines); for (auto& x : lines) add(l, x); return l; }
bool isSuspect(const std::string& type) { for (auto& s : suspects()) if (s.type == type) return true; return false; }
void trust(const std::string& type) { auto l = suspects(); std::erase_if(l, [&](auto& s) { return s.type == type; }); write(l); }

void makeTag(char (&tag)[256], const std::string& type, const juce::String& name) { (juce::String(type) + "\t" + name.removeCharacters("\t\n")).copyToUTF8(tag, sizeof(tag) - 1); }
void noteCrash() noexcept {
    const char* who = current ? current : editor.load(); if (!who || !crashPath[0]) return;
#if JUCE_WINDOWS
    int fd = -1; if (_wsopen_s(&fd, crashPath, _O_WRONLY | _O_CREAT | _O_TRUNC, _SH_DENYNO, _S_IREAD | _S_IWRITE) != 0) return;
    _write(fd, who, (unsigned)std::strlen(who)); _close(fd);
#else
    const int fd = ::open(crashPath, O_WRONLY | O_CREAT | O_TRUNC, 0644); if (fd < 0) return;
    if (::write(fd, who, std::strlen(who)) < 0) {}
    ::close(fd);
#endif
}
Loading::Loading(const std::string& type, const juce::String& name) : before(current) {
    makeTag(tag, type, name); current = tag;
    if (folder != juce::File()) { file = folder.getChildFile("lade-" + juce::String::toHexString(juce::Random::getSystemRandom().nextInt64()) + ".txt"); file.replaceWithText(juce::String::fromUTF8(tag)); }
}
Loading::~Loading() { current = before; if (file != juce::File()) file.deleteFile(); }
Running::Running(const char* tag) noexcept : before(current) { current = tag; }
Running::~Running() noexcept { current = before; }
void setOpenEditor(const char* tag) noexcept { editor = tag; }
} // namespace ui::vst::guard
