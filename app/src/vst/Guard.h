// Notes on disk which plug-in was being loaded or running when the program died, so that the next start can leave it out.
#pragma once
#include "Vst.h"

namespace ui::vst::guard {
/** reads the traces of the last run and installs the crash handler. dir: see dataDir() */
void start(const juce::File& dir);
struct Suspect { std::string type; juce::String name; };
std::vector<Suspect> suspects(); bool isSuspect(const std::string& type); void trust(const std::string& type);   // trust: load it again

/** around creating an instance or restoring its state: written to disk before, removed after. A crash in between leaves it */
struct Loading { Loading(const std::string& type, const juce::String& name); ~Loading(); juce::File file; const char* before; char tag[256]; };
/** around calls into a plug-in (any thread, no I/O): the crash handler knows whom to blame. tag stays valid while this lives */
struct Running { explicit Running(const char* tag) noexcept; ~Running() noexcept; const char* before; };
/** "type\tname", the form Running takes */
void makeTag(char (&tag)[256], const std::string& type, const juce::String& name);
/** what the crash handler would do; public for the tests */
void noteCrash() noexcept;
void setOpenEditor(const char* tag) noexcept;                             // a plug-in window is on screen: its timers may crash too
} // namespace ui::vst::guard
