// Sample playback shared by sampler, drum pads and slicer: 4-point cubic reader with an optional crossfaded loop.
#pragma once
#include "tk/synth.h"

namespace tk {
/** built at program start, so the audio thread never initialises it */
struct QuarterSine { float v[1026]; QuarterSine() { for (int i = 0; i < 1026; i++) v[i] = std::sin((float)i / 1024 * kPi / 2); } };
inline const QuarterSine kQuarter;

struct SampleCursor {
    const Sample* s = nullptr; double pos = 0;                  // frames of the sample
    int a = 0, e = 0, x = 0; bool loop = false;                 // loop [a,e); the last x frames are blended with the x frames before a

    static float quarterSine(float w) {
        const float p = w * 1024; const int i = (int)p; return kQuarter.v[i] + (p - (float)i) * (kQuarter.v[i + 1] - kQuarter.v[i]);
    }
    float at(const float* d, int i) const {
        if (loop) {
            while (i >= e) i -= e - a;
            if (i >= e - x && i >= 0) { const int k = i - (e - x); const float w = (float)(k + 1) / (float)x; return d[i] * quarterSine(1 - w) + d[a - x + k] * quarterSine(w); }
        }
        return i >= 0 && i < s->frames() ? d[i] : 0.f;
    }
    float read(const float* d, int i, float f) const {
        float y0, y1, y2, y3;
        if (i >= 1 && i + 2 < (loop ? e - x : s->frames())) { y0 = d[i - 1]; y1 = d[i]; y2 = d[i + 1]; y3 = d[i + 2]; }
        else { y0 = at(d, i - 1); y1 = at(d, i); y2 = at(d, i + 1); y3 = at(d, i + 2); }
        return y1 + .5f * f * (y2 - y0 + f * (2 * y0 - 5 * y1 + 4 * y2 - y3 + f * (3 * (y1 - y2) + y3 - y0)));
    }
    /** OVERWRITES n frames, silence past the end of the sample. Tag makes a second copy for a second call site, so the compiler
     *  keeps inlining (and rounding) the main one as if it were alone */
    template <int Tag = 0> void render(float* l, float* r, int n, double step) {
        const float *dl = s->left(), *dr = s->right(); const bool stereo = !s->ch[1].empty(); const double end = s->frames();
        for (int k = 0; k < n; k++) {
            if (loop) { while (pos >= e) pos -= e - a; }
            else if (pos >= end) { std::fill(l + k, l + n, 0.f); std::fill(r + k, r + n, 0.f); return; }
            const int i = (int)pos; const float f = (float)(pos - i);
            l[k] = read(dl, i, f); r[k] = stereo ? read(dr, i, f) : l[k];
            pos += step;
        }
    }
};

/** frequency the base reports for an unbent note, so that the playback ratio is exactly 1 */
inline double nominalFreq(float key, float fine) { return std::exp2(std::log2(keyFreq(key) * cents(fine))); }

/** Voices that ignore note-off: hide them from the base while it handles a note, then restore. */
template <class Voices, class Pred, class Fn>
void whileReleased(Voices& voices, Pred oneShot, Fn fn) {
    uint64_t hidden[2] = {}; int64_t order[128];
    const size_t n = std::min<size_t>(voices.size(), 128);
    for (size_t i = 0; i < n; i++) { auto& x = voices[i]; if (x.used && x.held && oneShot(i)) { x.held = false; order[i] = x.order; hidden[i / 64] |= 1ull << (i % 64); } }
    fn();
    for (size_t i = 0; i < n; i++) if (hidden[i / 64] >> (i % 64) & 1) { auto& x = voices[i]; if (x.used && !x.dying && x.order == order[i]) x.held = true; }
}
} // namespace tk
