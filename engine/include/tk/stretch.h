// Offline sample processing for audio clips (never on the audio thread). Port of js/audio/sampletools.js.
#pragma once
#include "tk/api.h"
namespace tk {
SamplePtr reversed(const Sample&);
/** WSOLA. ratio = output length / input length, pitch in semitones, both independent */
SamplePtr stretched(const Sample&, double ratio, double semitones);
/** what an audio clip plays: applies reverse and, if stretch is set, time and pitch (rate = source seconds per second). Cached. */
SamplePtr clipSample(SamplePtr, bool reverse, bool stretch, double rate, double semitones);
}
