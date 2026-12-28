// The scan child as a program of its own, for the tests (the application handles the same arguments in Main.cpp).
#include "vst/Vst.h"
int main(int argc, char** argv) {
    juce::StringArray a; for (int i = 1; i < argc; i++) a.add(juce::String::fromUTF8(argv[i]));
    int code = 2; return ui::vst::runScanChild(a, code) ? code : 2;
}
