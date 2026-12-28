// Offline sample processing and analysis (port of js/audio/sampletools.js, plus key and downbeat detection for beat matching).
// Pure functions, never on the audio thread: Sample in, new Sample out. id, name and cat are kept, bpm and bars are cleared when the length changes.
// Regions are in seconds; end < 0 means "to the end". reversed() and stretched() are in tk/stretch.h.
#pragma once
#include "tk/api.h"
#include <array>
#include <functional>
namespace tk::st {
float peakLevel(const Sample&, double start = 0, double end = -1);
SamplePtr gain(const Sample&, float factor, double start = 0, double end = -1);
SamplePtr normalize(const Sample&, float target = .985f, double start = 0, double end = -1);
SamplePtr fadeIn(const Sample&, double start = 0, double end = -1);      // sine squared over the region
SamplePtr fadeOut(const Sample&, double start = 0, double end = -1);
SamplePtr trim(const Sample&, double start, double end = -1);
SamplePtr cutOut(const Sample&, double start, double end = -1);          // 2 ms crossfade at the cut
SamplePtr insertAt(const Sample&, const Sample& other, double at);       // other is resampled to the rate of the first
SamplePtr silence(const Sample&, double start = 0, double end = -1);
SamplePtr dcRemove(const Sample&);
SamplePtr toMono(const Sample&);
SamplePtr toStereo(const Sample&);
SamplePtr swapStereo(const Sample&);
SamplePtr resample(const Sample&, double rate);                          // new sample rate, same duration
SamplePtr crossfadeLoop(const Sample&, double start = 0, double end = -1, double fadeSec = .03);
SamplePtr gate(const Sample&, float thresholdDb = -45, double attack = .002, double release = .06);
SamplePtr denoise(const Sample&, double amount = .7, double noiseStart = 0, double noiseEnd = 0);  // noiseEnd > noiseStart: noise print
std::vector<SamplePtr> sliceAt(const Sample&, const std::vector<double>& times);
/** onset times in seconds; sens 0..1, more = more onsets */
std::vector<double> detectOnsets(const Sample&, double sens = .5);
/** tempo in BPM, 0 if nothing rhythmic was found. Long files are refined over many bars */
double detectBpm(const Sample&, double lo = 70, double hi = 180);
/** possible tempos, most likely first (the first one is detectBpm). Half and double of it are always among them: what counts as the beat
 *  is often a matter of taste. Empty if nothing rhythmic was found */
std::vector<double> tempoCandidates(const Sample&, double lo = 70, double hi = 180);
/** the most likely tempo, or its half or double from the list if that is closer to the project tempo (for matching); 0 if the list is empty */
double matchingTempo(const std::vector<double>& candidates, double projectTempo);
struct Key { int root = -1; /* 0 = C .. 11 = B, -1 = none found */ bool minor = false; float confidence = 0; /* 0..1 */ };
Key detectKey(const Sample&);
std::string keyName(const Key&);                                          // "A-Moll", "F#-Dur", "" if none
std::string camelot(const Key&);                                          // "8A", "" if none
/** seconds to the first bar line (4/4), in 0 .. one bar. bpm <= 0: detected first */
double detectDownbeat(const Sample&, double bpm, int beatsPerBar = 4);
// What detectBpm, detectDownbeat and detectKey are made of, for analyseSong (songinfo.cpp).
namespace detail {
struct Novelty { double rate = 0; std::vector<float> band[4] /* onset strength: all, under 150 Hz, 150..2500, above */, thump /* rise in plain level, the low end counts most */; };
bool novelty(const Sample&, Novelty&, double maxSeconds, const std::function<bool(double)>& progress);   // false: stopped
std::vector<float> pulseCurve(const Novelty&);
std::vector<double> tempos(const Novelty&, double lo, double hi, double seconds, float* sureness = nullptr /* 3: share of the first choice, of its half or double, 1 if there is a kick on every beat */);
struct Grid { double period = 0, first = 0, score = -1; };
Grid combFit(const std::vector<float>& curve, double rate, double bpm, double span, long from, long to);
double attackAt(const Sample&, double t, double radius, float* strength);
struct Beat { float chroma[12] = {}, bass[12] = {}; float low = 0, mid = 0, high = 0 /* log energy */, sub = 0 /* low end between the beats */, kick = 0, snare = 0, hat = 0 /* onset on the beat */, kickIn = 0, hitIn = 0 /* onsets within */; };
std::vector<Beat> beatFeatures(const Sample&, const Novelty&, const std::vector<double>& beatTimes);      // one entry per interval
double changeAt(const std::vector<Beat>&, long beat, int width);
constexpr int kBarFeatures = 26;
std::vector<std::array<float, kBarFeatures>> barFeatures(const std::vector<Beat>&, int beatsPerBar);   // one per possible "one"
int barPhase(const std::vector<Beat>&, int beatsPerBar, double startPrior);
double startPrior(const Sample&, double first, double period);
constexpr int kPhaseFeatures = 55;
struct PhaseCand { double offset = 0; /* in beats after the given ones, 0..1 */ std::array<float, kPhaseFeatures> f {}; };
std::vector<PhaseCand> phaseCandidates(const Sample&, const Novelty&, const std::vector<double>& beats);   // beats of any phase, one period apart
/** which candidate is the beat. prob: how sure the ranking is of it, other: share of the best candidate that is clearly elsewhere */
struct PhaseChoice { double offset = 0; float prob = 0, other = 0; };
PhaseChoice choosePhase(const std::vector<PhaseCand>&);
/** moves the times by the median distance to the attacks heard there; returns the share of beats that have one near the result */
double snapTimes(const Sample&, std::vector<double>& times, double* shift);
struct KeyProfile { float chroma[12] = {}, bass[12] = {}, major[12] = {}, minor[12] = {}; bool ok = false; };
KeyProfile keyProfile(const Sample&);
float keySureness(const Key&);                                             // calibrated: .9 is right nine times in ten
}
} // namespace tk::st
