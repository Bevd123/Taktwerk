// Common base of the synths: port of synth()/Voice in js/audio/voice.js.
// Handles polyphony, mono/legato, glide, slide, pitch, LFO, voice filter, amp envelope, velocity, pan, drive, chorus and level.
// A synth only starts its oscillators and renders the raw voice signal.
#pragma once
#include "tk/api.h"
#include "tk/dsp.h"

namespace tk {
struct SynthVoice {
    bool used = false, held = false, dying = false, stop = false, done = false;   /* stop: ended by itself, the gate closes at the next control chunk; done: envelope has died away */
     int64_t id = 0, order = 0;
    float key = 60, vel = .8f, velGain = 1, pan = 0, pl = 1, pr = 1;
    // log2 frequency glide
    float lf = 0, lfTo = 0, lfInc = 0; int lfLeft = 0;
    Env amp, fenv; int gateLeft = -1, gateLen = 0;   /* own envelopes: frames until the gate closes, and the whole time from note off */ bool own = false, keep = false; /* keep: sustain was faded while held, so silence does not end the voice */ Svf f[2]; float fKeyMul = 1; int fType = 5; float fAmt = 0; float hz = 0; bool fresh = true;   // hz: held for a control chunk; fresh: recompute now
    Svf g[2]; int gType = 5, xfade = 0;   // filter type changed on a sounding note: the old filter g runs out over xfade frames
    float freq() const { return std::exp2(lf); }
};
/** per-chunk information for renderVoice */
struct VoiceBlock { int n; float freq; /* Hz incl. glide, pitch, LFO; middle of the chunk */ const float* env; /* amp envelope 0..1 without velocity, already applied by the base */ float bend = 1; /* part of freq that comes from pitch bend and LFO: freq / bend is the plain glide pitch */ };

class SynthBase : public Instrument {
public:
    static constexpr int kChunk = 32;                    // modulation granularity
    SynthBase(const ModuleDef&, float trim, int maxPoly);
    void prepare(double sampleRate) override;
    void setParam(int, float, bool) override;
    void noteOn(const Note&) override; void noteOff(int64_t) override; void kill(int64_t) override;
    void slide(float key, double seconds) override; void setPitch(float c) override { pitchTarget = c; }
    void render(float* l, float* r, int n) override; bool active() const override { return tailLeft > 0; }
protected:
    /** oscillator setup for voice index i. legato = the voice keeps sounding and only changes pitch (do not reset phases) */
    virtual void startVoice(int i, bool legato) = 0;
    /** the voice was released / is retriggered from release (own envelopes); default nothing */
    virtual void releaseVoice(int i) {}
    /** OVERWRITE l/r with b.n frames of raw signal, before filter and amp envelope. Return false when the voice has ended by itself */
    virtual bool renderVoice(int i, const VoiceBlock& b, float* l, float* r) = 0;
    /** shared stage before drive and chorus */
    virtual void post(float* l, float* r, int n) {}
    /** once per kChunk frames on a fixed grid, independent of how the host splits blocks: advance own smoothers here */
    virtual void control() {}
    virtual void prepared() {}                           // after prepare()
    virtual void paramChanged(int index) {}              // after v[] changed
    /** true: the base applies velocity and a gate only; the synth has own per-layer envelopes and reports the longest release in seconds */
    virtual bool ownEnvelope(float& longestRelease) { return false; }

    std::vector<SynthVoice> voices; double sr = 44100; int64_t counter = 0;   // counter = notes started so far (phase variation)
    float par(int idx, float fallback = 0) const { return idx < 0 ? fallback : v[(size_t)idx]; }
    bool endsAtStart = false;                            // renderVoice reports the end from its state at the start of the block, not at its end
    bool monoOut = false;                                // set by a synth whose voices are a true mono signal: the chorus then pans it like a mono source
    float lfoVal = 0;                                    // raw LFO, -1..1, current chunk
private:
    void updateFilter(SynthVoice&, float detuneCents);
    void changeFilter(SynthVoice&, int type);
    int gateFrames(float release) const;
    void purge();
    struct Ids { int a, d, s, r, fType, fCut, fRes, fEnv, fKey, fA, fD, fS, fR, lfoShape, lfoRate, lfoPitch, lfoCut, lfoAmp, mono, glide, drive, chorus, level; } I;
    float trim; int poly; Lfo lfo; Smooth sSus, sFEnv, sFSus, sKey; bool timesChanged = false;   // envelope settings that follow a fade on sounding notes
    Smooth sCut, sRes, sLevel, sAmp, sLfoCut, sDry, sPre, sWet, sCh, sPitch; float pitchTarget = 0; int last = -1; float lastLf = 0; int64_t tailLeft = 0, tailLen = 0;
    bool faded = false;   // a setting has been faded since prepare(): voices then end only where every block size sees the same
    int grid = 0; float bend = 0, cutMod = 0, amp = 0, cm0[2] = {}, cm1[2] = {};                     // position inside the control chunk and the values held for it
    Oversampler osU[2], osD[2]; Delay ch[2]; Lfo cl[2]; Svf chHp;
};
} // namespace tk
