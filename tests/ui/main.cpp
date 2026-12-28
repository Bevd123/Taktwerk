#define DOCTEST_CONFIG_IMPLEMENT
#include "../../libs/doctest.h"
#include "Kit.h"
#if JUCE_LINUX
#include <dlfcn.h>
/** JUCE installs its X error handler only in applications. Without one Xlib ends the whole test run silently (exit code 1) when a dialog's window is already gone while JUCE tidies it up */
static void keepRunningOnXErrors() { using Handler = int (*)(void*, void*); if (void* x = dlopen("libX11.so.6", RTLD_NOW)) if (auto set = (Handler (*)(Handler))dlsym(x, "XSetErrorHandler")) set([](void*, void*) { return 0; }); }
#else
static void keepRunningOnXErrors() {}
#endif
int main(int c, char** v) { juce::ScopedJuceInitialiser_GUI init; juce::Desktop::getInstance().getDisplays(); keepRunningOnXErrors(); int r; { ui::Look look; juce::LookAndFeel::setDefaultLookAndFeel(&look); { doctest::Context x(c, v); r = x.run(); } juce::LookAndFeel::setDefaultLookAndFeel(nullptr); } return r; }
