// Zero latency stereo convolution (L*irL, R*irR like ConvolverNode with a stereo IR) and exchange of impulse responses at run time.
#pragma once
#include "tk/fxlfo.h"
#include <functional>
#include <memory>
#include <vector>

namespace tk {
/** Direct FIR head of 64 samples, then uniformly partitioned overlap-save stages of 64, 1024 and 8192 samples.
 *  The two large stages spread their FFTs and spectrum products over the following block, so the load stays even. */
class Convolver {
public:
    Convolver(const float* irL, const float* irR, int length);        // allocates everything
    ~Convolver();
    void reset();
    /** overwrites outL/outR; they may alias the inputs */
    void process(const float* inL, const float* inR, float* outL, float* outR, int n);
    int length() const { return len; }
    static constexpr int kBlock = 64;
private:
    struct Stage;
    int len, fill = 0; float head[2][kBlock] = {}, hist[2][2 * kBlock] = {};
    std::vector<std::unique_ptr<Stage>> stages;
};

/** converts an impulse response to another sample rate so that its frequency response (and so the wet level) stays the same */
void resampleIr(std::vector<float>& h, double from, double to);

/** what the impulse response is made from */
struct IrSpec { float p[6] = {}; bool operator==(const IrSpec&) const = default; };
using IrBuilder = std::function<void(const IrSpec&, std::vector<float>& l, std::vector<float>& r)>;

/** The convolver of one effect. New impulse responses are built on one background thread per process and crossfaded in.
 *  The builder runs on that thread: it must own everything it reads. */
class ConvSlot {
public:
    ConvSlot(); ~ConvSlot();
    void setBuilder(IrBuilder);                                        // not while audio runs
    void prepare(double sampleRate);
    void buildNow(const IrSpec&);                                      // synchronous and without fade (allocates)
    /** realtime safe. Offline: built in process() itself, at most every 0.25 s of audio (like the web export) */
    void request(const IrSpec&);
    void setOffline(bool b) { offline = b; }
    /** true if the current or requested impulse response is the one of this spec */
    bool matches(const IrSpec& s) const { return s == want; }
    /** overwrites outL/outR, n <= 128 */
    void process(const float* inL, const float* inR, float* outL, float* outR, int n);
    int irLength() const { return std::max(cur ? cur->length() : 0, old && pos < fadeEnd ? old->length() : 0); }
    struct Core;
private:
    void start(Convolver* next);
    void mixDown(const float* inL, const float* inR, float* outL, float* outR, int n);
    bool pending() const { return offline && !(target == want); }
    bool offline = false; IrSpec target; int64_t clock = 0, allowed = 0; int gap = 1;
    std::shared_ptr<Core> core; Convolver* cur = nullptr; Convolver* old = nullptr; IrSpec want;
    int pos = 0, warm = 0, warmMax = 0, fadeLen = 1, fadeEnd = 0;          // frames of the running change
};

/** predelay -> low cut -> high cut in front of the convolver (reverb and conv) */
class ConvFront {
public:
    void prepare(double sampleRate);
    void setPre(float seconds, bool now) { pre.set(seconds * sr, now); }
    void setLowCut(float hz, bool now) { put(lc, hz, now); dirty = true; }
    void setHighCut(float hz, bool now) { put(hc, hz, now); dirty = true; }
    void process(const float* inL, const float* inR, float* outL, float* outR, int n);
private:
    static void put(Smooth& s, float v, bool now) { if (now) s.snap(v); else s.set(v); }
    static constexpr int kGrid = 32;                                    // filter coefficients change on a fixed grid: same result for any block split
    Delay dl[2]; Svf hp, lp; Glide pre; Smooth lc, hc; double sr = 44100; int count = 0; bool dirty = true;
};
} // namespace tk
