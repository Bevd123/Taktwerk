#define DOCTEST_CONFIG_IMPLEMENT
#include "../../libs/doctest.h"
#include "Kit.h"
int main(int c, char** v) { juce::ScopedJuceInitialiser_GUI init; int r; { ui::Look look; juce::LookAndFeel::setDefaultLookAndFeel(&look); { doctest::Context x(c, v); r = x.run(); } juce::LookAndFeel::setDefaultLookAndFeel(nullptr); } return r; }
