// Effect views: what tests reach into.
#pragma once
#include "Base.h"

namespace ui::plug {
/** response of the seven EQ bands plus output gain in dB, from the same filters as the engine */
float eqDb(const Ctx&, float frequency);
/** one point of the pump curve and its evaluation, as in pump.cpp */
struct PumpPoint { double x, y, c; };
std::vector<PumpPoint> pumpPoints(const Ctx&);
void setPumpPoints(Ctx&, const juce::String& label, const std::vector<PumpPoint>&, Session::Gesture* = nullptr);
double pumpAt(const std::vector<PumpPoint>&, double x);
/** static curve of the dynamics effects: output level in dB for an input level */
float dynOut(const Ctx&, float inDb);
} // namespace ui::plug
