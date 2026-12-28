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
/** per-voice glide of a setting that a new note takes over at once: call once per control chunk, true while it moves */
inline bool follow(float& cur, float to, float k) {
    if (cur == to) return false;
    cur += k * (to - cur); if (std::abs(to - cur) <= 1e-4f * (1 + std::abs(to))) cur = to;
    return true;
}
/** coefficient of follow() with the 12 ms time constant used everywhere */
inline float followCoef(double sr) { return (float)(1 - std::exp(-SynthBase::kChunk / (.012 * sr))); }
/** crossfade after a switch on a sounding note: weight of the old signal k frames ahead */
struct XFade {
    int left = 0, len = 1;
    void start(double sr) { len = left = (int)(.02 * sr); }
    float old(int k) const { return (float)std::max(0, left - k) / (float)len; }
    void advance(int n) { left = std::max(0, left - n); }
};
/** frequency ratio of a pitch offset decaying exponentially to zero; exact every kStep samples, linear in between */
struct Punch {
    static constexpr int kStep = 4;
    float cents = 0, k = 0, ratio = 1, inc = 0; int left = 0;
    void start(float c, double tau, double sr) { cents = c; k = (float)std::exp(-kStep / (tau * sr)); ratio = std::exp2(c / 1200); inc = 0; left = 0; }
    void scale(float amount) { cents *= amount; }                  // depth changed while the punch is running
    void retime(double tau, double sr) { k = (float)std::exp(-kStep / (tau * sr)); }
    float next() {
        if (left == 0) {
            left = kStep;
            if (cents > .05f) { cents *= k; inc = (std::exp2(cents / 1200) - ratio) / kStep; } else { ratio = 1; inc = 0; }
        }
        const float r = ratio; ratio += inc; left--; return r;
    }
};
}
