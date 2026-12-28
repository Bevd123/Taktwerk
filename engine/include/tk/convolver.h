// Zero latency stereo convolution (L*irL, R*irR like ConvolverNode with a stereo IR) and exchange of impulse responses at run time.
#pragma once
#include "tk/crossfade.h"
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
    int length() const;
    static constexpr int kBlock = 64;
    struct History; struct Kernel;                                     // input side and response side (convolver.cpp)
private:
    std::unique_ptr<History> in; std::unique_ptr<Kernel> ir;
};

/** converts an impulse response to another sample rate so that its frequency response (and so the wet level) stays the same */
void resampleIr(std::vector<float>& h, double from, double to);

/** what the impulse response is made from */
struct IrSpec { float p[6] = {}; bool operator==(const IrSpec&) const = default; };
using IrBuilder = std::function<void(const IrSpec&, std::vector<float>& l, std::vector<float>& r)>;

/** The convolver of one effect. All impulse responses share the input history, so a new one is complete at once and keeps the tail.
 *  New responses are built on one background thread per process, at most every 0.4 s while parameters move, and crossfaded in;
 *  the fades follow each other without pause, so a sweep has no steps. The builder runs on that thread: it must own what it reads. */
class ConvSlot {
public:
    ConvSlot(); ~ConvSlot();
    void setBuilder(IrBuilder);                                        // not while audio runs
    /** maxSeconds: longest response the builder makes (longer ones are cut) */
    void prepare(double sampleRate, double maxSeconds);
    /** bit i set: a change of IrSpec::p[i] swaps the kind of response and fades quickly */
    void setSwitches(unsigned mask) { switches = mask; }
    void buildNow(const IrSpec&);                                      // synchronous, without fade, clears the history (allocates)
    /** realtime safe. Offline: built in process() itself, at a frame that does not depend on the block size */
    void request(const IrSpec&);
    void setOffline(bool b) { offline = b; }
    /** true if the current or requested impulse response is the one of this spec */
    bool matches(const IrSpec& s) const { return s == want; }
    /** overwrites outL/outR (may alias the inputs) */
    void process(const float* inL, const float* inR, float* outL, float* outR, int n);
    int irLength() const;
    struct Core;
private:
    using History = Convolver::History; using Kernel = Convolver::Kernel;
    void clear(); void retire();
    std::shared_ptr<Core> core; std::unique_ptr<History> history; Kernel* run[3] = {}; CrossFade fade; bool fading = false;
    IrSpec want, target; int64_t clock = 0, allowed = 0; int count = 0, period = 1; unsigned switches = 0; bool offline = false;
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
