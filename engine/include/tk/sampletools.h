// Offline sample processing and analysis (port of js/audio/sampletools.js, plus key and downbeat detection for beat matching).
// Pure functions, never on the audio thread: Sample in, new Sample out. id, name and cat are kept, bpm and bars are cleared when the length changes.
// Regions are in seconds; end < 0 means "to the end". reversed() and stretched() are in tk/stretch.h.
#pragma once
#include "tk/api.h"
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
} // namespace tk::st
