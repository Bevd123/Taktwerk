// Taking a finished song apart without a neural network: drums, bass, voice, rest. The parts add up to the original exactly.
#pragma once
#include <functional>
#include "tk/api.h"
namespace tk::st {
// All four parts have the length, rate and channel count of the input. Without a model the split is rough: drums lose some attack to the other parts,
// bass holds only the low end (fundamental and octave), voice is the non-repeating middle of the mix (a lead instrument there counts as voice).
// progress is called on the calling thread; returning false stops.
struct Parts { SamplePtr drums, bass, voice, rest; };                   // null = stopped
Parts separate(const Sample&, std::function<bool(double)> progress = {});
}
