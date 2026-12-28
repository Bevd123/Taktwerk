// Switching inside an effect: the old and the new path run side by side and are blended. Realtime safe, per sample, block split invariant.
#pragma once
#include "tk/dsp.h"

namespace tk {
constexpr double kSwitchFade = .03, kSwitchWarm = .01;

/** First `warm` frames: only the old path is heard while the new one settles and their correlation is measured. Then a fade whose
 *  gains keep the power constant for that correlation: linear for identical signals, equal power for unrelated ones. */
class CrossFade {
public:
    /** leastRho: lower bound of the assumed correlation. -0.5 lets the weights sum to 2; paths inside a feedback loop use 0 (at most 1.41) */
    void prepare(double sr, double fadeSeconds = kSwitchFade, double warmSeconds = kSwitchWarm, float leastRho = -.5f) { rate = sr; least = leastRho; stdLen = frames(fadeSeconds); stdWarm = frames(warmSeconds); stop(); }
    void start() { start(stdWarm, stdLen); }
    void startSeconds(double warmSeconds, double fadeSeconds) { start(frames(warmSeconds), frames(fadeSeconds)); }
    void stop() { pos = end = 0; }
    bool running() const { return pos < end; }
    /** weights of this frame for the old (a) and the new (b) signal; the four inputs are the two stereo frames */
    void step(float al, float ar, float bl, float br, float& a, float& b) {
        if (pos >= end) { a = 0; b = 1; return; }
        if (pos < warm) { aa += al * al + ar * ar; bb += bl * bl + br * br; ab += al * bl + ar * br; a = 1; b = 0; pos++; return; }
        if (pos == warm) rho = aa > 1e-12f && bb > 1e-12f ? clampv(ab / std::sqrt(aa * bb), least, 1.f) : 1.f;
        pos++;
        const float g = (float)(pos - warm) / (float)(end - warm), h = 1 - g, k = 1 / std::sqrt(g * g + h * h + 2 * rho * g * h);
        a = h * k; b = g * k;
    }
    /** out = blend of old and new; out may be either of them */
    void mix(const float* al, const float* ar, const float* bl, const float* br, float* l, float* r, int n) {
        for (int i = 0; i < n; i++) { float a, b; step(al[i], ar[i], bl[i], br[i], a, b); const float x = a * al[i] + b * bl[i], y = a * ar[i] + b * br[i]; l[i] = x; r[i] = y; }
    }
private:
    int frames(double s) const { return std::max(1, (int)(s * rate)); }
    void start(int w, int len) { warm = w; end = w + len; pos = 0; aa = bb = ab = 0; rho = 1; }
    double rate = 44100; int pos = 0, end = 0, warm = 0, stdLen = 1, stdWarm = 1; float aa = 0, bb = 0, ab = 0, rho = 1, least = -.5f;
};

/** Delay time changes without pitch bending: two read positions, blended. A change during a fade is taken up after it. */
struct TapJump {
    double at[2] = {}, to[2] = {}; CrossFade fade;
    void prepare(double sr) { fade.prepare(sr, kSwitchFade, kSwitchWarm, 0); }
    void snap(double l, double r) { at[0] = to[0] = l; at[1] = to[1] = r; fade.stop(); }
    void aim(double l, double r) { if (!fade.running() && (l != at[0] || r != at[1])) { to[0] = l; to[1] = r; fade.start(); } }
    /** read(channel, delay) returns the sample `delay` back */
    template <class Read> void read(Read&& get, float& l, float& r) {
        l = get(0, at[0]); r = get(1, at[1]);
        if (!fade.running()) return;
        const float nl = get(0, to[0]), nr = get(1, to[1]); float a, b; fade.step(l, r, nl, nr, a, b); l = a * l + b * nl; r = a * r + b * nr;
        if (!fade.running()) { at[0] = to[0]; at[1] = to[1]; }
    }
};

/** Freeze for effects without a feedback loop of their own: the input of the last second keeps playing instead of the live signal.
 *  The live input is always recorded; freezing copies it into the loop (allocation free). */
class InputHold {
public:
    void prepare(double sr) {
        len = (int)sr; seam = (int)(.1 * sr); for (auto* r : { &ring, &loop }) for (auto& c : *r) c.assign((size_t)(len + seam), 0.f);
        w = p = count = 0; period = len; on = false; amount.time(.012, sr); amount.snap(amount.t);
    }
    void set(float v, bool immediate) { if (immediate) amount.snap(v); else amount.set(v); }
    bool held() const { return amount.t > 0; }
    void process(float* l, float* r, int n) {
        const int size = len + seam;
        for (int i = 0; i < n; i++) {
            float f = amount.y + amount.k * (amount.t - amount.y); if (std::abs(amount.t - f) < 1e-5f) f = amount.t; amount.y = f;
            if (f > 0 && !on) capture();
            on = f > 0;
            ring[0][(size_t)w] = l[i]; ring[1][(size_t)w] = r[i]; if (++w == size) w = 0; if (count < size) count++;
            if (!on) continue;
            // the loop is loop[0 .. period); its first `seam` frames are blended with what followed its end
            float a = 0, b = 1; if (p < seam) { const float u = (float)p / (float)seam * kPi / 2; a = std::cos(u); b = std::sin(u); }
            const float g = std::cos(f * kPi / 2), h = std::sin(f * kPi / 2);
            float* io[2] = { l + i, r + i };
            for (int c = 0; c < 2; c++) { const float x = loop[c][(size_t)p] * b + (p < seam ? loop[c][(size_t)(period + p)] * a : 0.f); *io[c] = *io[c] * g + x * h; }
            if (++p >= period) p = 0;
        }
    }
private:
    /** the newest recorded frames, oldest first: one period and the seam behind it */
    void capture() {
        const int size = len + seam, have = std::max(count, 2 * seam), from = (w - have + size) % size, first = std::min(have, size - from);
        for (int c = 0; c < 2; c++) { std::copy(ring[c].begin() + from, ring[c].begin() + from + first, loop[c].begin()); std::copy(ring[c].begin(), ring[c].begin() + (have - first), loop[c].begin() + first); }
        period = have - seam; p = 0;
    }
    std::vector<float> ring[2], loop[2]; Smooth amount; int len = 1, seam = 1, period = 1, w = 0, p = 0, count = 0; bool on = false;
};
} // namespace tk
