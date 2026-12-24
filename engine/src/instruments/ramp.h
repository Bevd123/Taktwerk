// Block-split independent parameter ramps and pitch punch for synths on SynthBase.
#pragma once
#include "tk/synth.h"
namespace tk {
/** smoothed parameter: advanced once per control chunk, interpolated by the position inside it */
struct Glide {
    Smooth s; float from = 0, to = 0;
    void time(double tau, double sr) { s.time(tau, sr); }
    void set(float x, bool now) { if (now) { s.snap(x); from = to = x; } else s.set(x); }
    void step() { from = s.y; to = s.skip(SynthBase::kChunk); }
    float at(int pos) const { return from + (to - from) * (float)(pos + 1) / (float)SynthBase::kChunk; }
    bool moving() const { return from != to; }
};
/** frequency ratio of a pitch offset decaying exponentially to zero; exact every kStep samples, linear in between */
struct Punch {
    static constexpr int kStep = 4;
    float cents = 0, k = 0, ratio = 1, inc = 0; int left = 0;
    void start(float c, double tau, double sr) { cents = c; k = (float)std::exp(-kStep / (tau * sr)); ratio = std::exp2(c / 1200); inc = 0; left = 0; }
    float next() {
        if (left == 0) {
            left = kStep;
            if (cents > .05f) { cents *= k; inc = (std::exp2(cents / 1200) - ratio) / kStep; } else { ratio = 1; inc = 0; }
        }
        const float r = ratio; ratio += inc; left--; return r;
    }
};
}
