// Displays of the running audio: spectrum, level and gain-reduction history, the analyzer. Fed once per display refresh from the engine's
// taps; everything is preallocated, and the engine is looked up afresh each time (it can be gone or replaced).
#pragma once
#include <array>
#include <complex>
#include "Base.h"
#include "tk/dsp.h"

namespace ui::plug {
/** the newest frames of this effect's output; 0 without engine or effect */
int readTap(Ctx&, std::vector<float>& l, std::vector<float>& r);
float gainReduction(Ctx&);                                                  // dB
double engineRate(const Ctx&);

class Spectrum {
public:
    static constexpr int kSize = 4096;
    Spectrum();
    /** smooth: 0..0.95 as the web analyser; returns whether there is something to redraw */
    bool update(const float* l, const float* r, int frames, float smooth, float dt);
    float level(float f1, float f2, double rate, float tilt) const;          // dB of the loudest bin between two frequencies, tilted around 1 kHz
    float peakFrequency(double rate) const;
    void draw(juce::Graphics&, float w, float h, double rate, float lo, float hi, juce::Colour, float tilt = 3);
private:
    tk::Fft fft { kSize }; std::vector<std::complex<float>> buffer; std::vector<float> window, mag; juce::Path path; bool shown = false;
};

/** what moved lately: one value per display refresh */
struct History {
    static constexpr int kLength = 300;
    std::array<float, kLength> gr {}, out {}; int at = 0; float now = 0, hold = 0, holdAge = 0;
    History() { out.fill(-120); }
    void push(float reduction, float outputDb, float dt);
    bool quiet() const;
};
std::unique_ptr<Cell> historyCell(Ctx&, juce::String title, float range, bool bothWays);

/** the analyzer: spectrum, spectrogram, oscilloscope, vectorscope and levels */
class Scope {
public:
    explicit Scope(Ctx&);
    bool frozen = false; float hoverX = -1;
    Spectrum spectrum; float correlation = 1, momentary = -120, shortTerm = -120, integrated = -120, peakDb = -120, rmsDb = -120;
    bool update(float dt); void reset(); void draw(juce::Graphics&, float w, float h);
private:
    Ctx& c; std::vector<float> l, r, sl, sr, hold, tail, blocks; juce::Image image; juce::Path path;
    int frames = 0, blockFill = 0, blockCount = 0, lastMode = -1; double blockEnergy = 0; float peakL = 0, peakR = 0, shownL = 0, shownR = 0, rmsL = 0, rmsR = 0, maxPeak = 0;
    struct Biquad { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0; double run(double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; } } k[2][2]; double kRate = 0;
    void levels(double rate, float dt); void column(double rate);
};
void analyzerView(Ctx&, Layout&);
} // namespace ui::plug
