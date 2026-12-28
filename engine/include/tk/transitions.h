// Mixing songs into each other. Pure edits on a project copy (control thread) that leave ordinary, editable clips, clip curves and automation.
#pragma once
#include "tk/cliptime.h"
namespace tk::mix {
/** how well two songs fit. Needs bpm of both; key optional */
struct Match { double tempoFactor = 1; /* speed of b so that it runs with a, half and double time considered: .5 .. 2 */ double beatRate = 1; /* .5, 1, 2 for PClip::rate */ int semitones = 0; /* smallest shift of b that fits the key of a, -6..6 */ float score = 0; /* 0..1 */ std::string text; /* German, one line */ double stretch = 0; /* tempoFactor - 1: how much faster b has to play (negative: slower). Worth a warning beyond .2 */ };
Match match(const PSong& a, const PSong& b);
/** clip follows the project tempo and its bar lines sit on the project's (moves it by less than one bar). false: no beat grid */
bool beatSync(Project&, int64_t clip);
/** tempo automation: hold bpmA before `from`, glide to bpmB at `to` (smooth in musical time), then hold. Joins existing tempo automation */
void tempoRamp(Project&, double from, double to, double bpmA, double bpmB);
struct Spec {
    enum Kind { Blend, BassSwap, Filter, EchoOut, Brake, BackSpin, LoopRoll, Cut, count } kind = Blend;
    double length = 0;            // ticks of the overlap; 0 = keep the present one, or 8 bars
    bool sync = true;             // beat sync both songs
    bool ramp = true;             // glide the project tempo from song a to song b during the overlap
    bool matchKey = false;        // transpose the incoming song by Match::semitones and glide back afterwards
    float amount = .5f;           // 0..1: how drastic (filter resonance, echo feedback, roll speed ...)
    // the places chosen by hand (beats of the songs, PSong numbering); -1e9 = let transition() choose
    double exit = -1e9;           // beat of song a where the overlap starts (kinds without overlap: where a is left)
    double entry = -1e9;          // beat of song b that is heard at that point
};
const char* kindName(Spec::Kind); const char* kindHint(Spec::Kind);      // German name and one sentence
/** song a goes, song b comes. Rearranges b so that phrases meet (sections, else 8 bar blocks). Returns the uids of all clips made or changed. Running it again on the same pair replaces the earlier transition */
std::vector<int64_t> transition(Project&, int64_t a, int64_t b, const Spec&);
/** takes the transition between a and b back (fades, curves, warp, places, tempo automation, added clips); what the user changed since stays. false: there is none */
bool untransition(Project&, int64_t a, int64_t b);
/** good places to leave / enter a song: beats, best first */
std::vector<double> outPoints(const PSong&, double lengthBeats); std::vector<double> inPoints(const PSong&, double lengthBeats);
}
