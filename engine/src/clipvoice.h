// One audio clip as a voice of the mixer. Two ways to play:
//  plain  - no curves, no warp: the old linear playback, sample exact with earlier versions
//  shaped - warp and clip curves: evaluated on a 32 frame grid of the song, resampled or time stretched, with own EQ, filter and pan
// Built on the control thread; start(), stop(), render() and adopt() are realtime safe.
#pragma once
#include <array>
#include <atomic>
#include "tk/cliptime.h"
#include "tk/dsp.h"
#include "tk/rtstretch.h"

namespace tk {
/** where the song is, in mixer frames: fed by the sequencer's events */
struct SongClock {
    struct At { int64_t frame; double origin /* exact frame of `tick` */, tick, spt; };
    std::array<At, 32> a {}; int n = 0; double sr = 44100;
    void set(int64_t frame, double tick, double secPerTick);
    const At& at(int64_t frame) const;                                   // the change in force at that frame
    double tick(int64_t frame) const { const At& x = at(frame); return x.tick + ((double)frame - x.origin) / (sr * x.spt); }
};

/** spare stretchers for the moments when a clip sounds twice (a cross fade, a restart); lock free, shared by all insert jobs */
class StretchPool {
public:
    ~StretchPool() { for (auto& x : slot) delete x.load(); }
    void prepare(double sampleRate, int spares);
    std::unique_ptr<RtStretch> take();                                   // empty if none is left
    void give(std::unique_ptr<RtStretch>&);                              // keeps it if there is no room
private:
    std::array<std::atomic<RtStretch*>, 32> slot {};
};

class ClipPlayer {
public:
    static constexpr int kGrid = 32;
    /** clip = index into project->clips; `was`: the player of the same clip in the running mixer, whose parts adopt() will take over */
    ClipPlayer(ProjectPtr, std::shared_ptr<const TempoMap>, int clip, SamplePtr buffer, double sampleRate, const ClipPlayer* was);
    /** a removed clip: only fades out what `was` is playing */
    static ClipPlayer ghost(const ClipPlayer& was);
    /** Joins clips that continue each other (same track, sound and settings, continuous position and curves) so that one voice plays
     *  through the joint, then finishes preparing every player. Call once after all players are built; `was[i]` as in the constructor */
    static void link(std::vector<ClipPlayer>&, const std::vector<const ClipPlayer*>& was, StretchPool&);
    int before() const { return prev; }                                  // player that hands its voice over to this one, -1
    /** the audio a clip reads: reversed and offline stretched where the clip says so */
    static SamplePtr bufferFor(const Project&, const PClip&);
    bool sameBuffer(const PClip&) const;                                 // does `c` read the same audio as this player?
    /** from: the player of before(), if it is one */
    void start(double clipTick, int64_t frame, double secPerTick, const SongClock&, ClipPlayer* from);
    void stop();
    bool sounding() const { return v[0].on || v[1].on; }
    void render(float* l, float* r, int n, int64_t frame, const SongClock&);    // adds n <= kMaxBlock frames
    void adopt(ClipPlayer& old, int64_t frame, const SongClock&, bool timingChanged);
    const SamplePtr& buffer() const { return s; }

    Smooth gain;                                                          // the clip's static gain
    int insert = 0, from = -1; bool isGhost = false;
private:
    /** shaped values at one grid point; pan is a 2x2 matrix */
    struct Par { float gain = 1, ll = 1, lr = 0, rl = 0, rr = 1, eqL = 1, eqM = 1, eqH = 1, eqWet = 0, filter = 0, reso = 10; };
    struct Voice {
        bool on = false, stopping = false, power = false, shaped = false, stretching = false, declick = false, smooth = false;
        const Sample* src = nullptr;
        // plain
        double pos = 0, inc = 0, into = 0, len = 0, fi = 0, fo = 0, left = 0; int64_t k = 0;
        double ease = 0 /* source frames still to make up after a joint */, easeStep = 0, lift = 0 /* level still to come down after an edit */, liftStep = 0;
        // stop: a fast decay, or a linear cross fade when another voice takes over
        int stopLeft = 0; float stop = 1; bool cross = false; int join = 0, joinLen = 0;
        // shaped: the segment already rendered, and what to go on with
        float l[kGrid], r[kGrid]; int have = 0, used = 0; double sec = 0 /* source position */, speed = 1, pitch = 1; int64_t played = 0;
        Par now, was; float blend = 0;                                    // blend: from `was` to the curves after an edit
        Svf eq[8], filter[2];
    };
    ClipPlayer() = default;
    Voice v[2]; int cur = 0;
    std::unique_ptr<RtStretch> st[2];                                     // one per voice; a player keeps one, the second is borrowed
    StretchPool* pool = nullptr;
    void claim(int voice);
    ProjectPtr project; std::shared_ptr<const TempoMap> map; const PClip* clip = nullptr; ClipTime time; SamplePtr s, held[2] /* buffers of fading voices */;
    double sr = 44100, plainSpeed = 1, base = 1 /* buffer seconds per source second */, natural = 1 /* speed without curves and warp */;
    bool shaped = false, stretching = false, smooth = false /* sinc instead of linear interpolation */;
    int prev = -1; const ClipPlayer* next = nullptr;                    // seamless neighbours
    double rampIn = 0, rampOut = 0;                                      // of the clip; tiny ones count as none
    const PEnv* env[9] = {};

    bool continues(const ClipPlayer& b) const;                          // b carries this clip on without a seam
    void takeOver(ClipPlayer& from, double clipTick);
    double position(double local) const { return time.source(local) * base; }
    float value(int param, double local) const;
    Par evaluate(double local, double speed) const;
    void begin(Voice&, double tick, bool join);
    bool jumped(const Voice&, double tick) const;
    void segment(int which, int64_t frame, const SongClock&);
    void makeAudio(int which, float* l, float* r, int n);
    void relock(int64_t frame, const SongClock&);
    void plain(Voice&, float* l, float* r, int n, const float* gains);
    void retime(Voice&, double tick);
    double level(const Voice&, double t) const;                          // fades and declicks of a plain voice, t seconds after its start
    void fadeOut(Voice&, bool cross);
};
}
