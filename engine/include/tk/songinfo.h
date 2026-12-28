// Analysis of whole songs for mixing: beat grid (constant or drifting), key, sections. Pure, never on the audio thread; progress gets 0..1 and returns false to stop.
#pragma once
#include <functional>
#include "tk/model.h"
namespace tk::st {
PSong analyseSong(const Sample&, std::function<bool(double)> progress = {});
namespace detail { PSong analyse(const Sample&, const std::function<bool(double)>&, std::vector<float>* evidence /* what gridSure is made of, for calibration */); }
PSong regrid(PSong, double bpm, double first);                          // set tempo and first bar by hand: constant grid, key and sections stay
PSong shiftBeats(PSong, int beats);                                      // "the one" is n beats later
}
