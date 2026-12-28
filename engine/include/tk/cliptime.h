// Time and curves of audio clips: the one place that says which part of a song is heard at which project tick. Engine, tools and interface all use it.
#pragma once
#include <memory>
#include <span>
#include "tk/model.h"
namespace tk {
double beatAt(const PSong&, double sec); double secAt(const PSong&, double beat);        // bpm must be known
double songBpm(const PSong&, double beat);                                               // local tempo at a beat
/** parameters an audio clip can draw curves for: gain (dB), pitch (semitones), speed (factor, 0 = standstill), pan, eqL, eqM, eqH (dB, the minimum kills the band), filter (-1..0 low-pass closing, 0..1 high-pass opening), reso */
std::span<const ParamDef> clipParams(); const ParamDef* clipParam(std::string_view id);
const PEnv* clipEnv(const PClip&, std::string_view param);
/** 0..1 like PAuto::value(); real = in the unit of the parameter, the default of the parameter if the clip has no such curve */
float envValue(const PEnv&, double tick); float envReal(const PClip&, std::string_view param, double tick);
/** tempo of a song including its tempo automation, built once per project version. Queries are allocation free and fast */
class TempoMap {
public:
    explicit TempoMap(const Project&);
    double seconds(double tick) const; double tick(double seconds) const; double bpm(double tick) const; bool constant() const { return s.size() == 1; }
private:
    struct Seg { double tick, sec, bpm; }; std::vector<Seg> s;
};
/** time mapping of one audio clip with everything that can be prepared, for repeated queries (per pixel, per audio block; then allocation free).
 *  Project, clip and map must outlive it and stay unchanged */
class ClipTime {
public:
    ClipTime() = default; ClipTime(const Project&, const PClip&, const TempoMap&);
    double progress(double tick) const;                  // like clipProgress()
    double source(double tick) const;                    // like clipSource()
    bool warped() const { return song != nullptr; }
private:
    const PClip* c = nullptr; const TempoMap* map = nullptr; const PSong* song = nullptr; const PEnv* speed = nullptr;
    std::vector<double> node, sum, secs; double beat0 = 0, spt = 0, rate = 1;
    double mirror = 0 /* reversed and warped: file length in seconds */, mirrorBeat = 0;
    double integral(const std::vector<double>&, double tick, bool seconds) const;
};
/** integral of the speed curve from the clip start, in ticks (equals tick without a curve) */
double clipProgress(const PClip&, double tick);
/** heard position in the source file in seconds at `tick` ticks after the clip start, for a clip that starts at project tick c.t.
 *  warp: from the beat grid, independent of the project tempo. Otherwise seconds of the project (tempo changes included) * rate, starting at off; without
 *  stretch the clip's pitch is part of that rate (record player). Builds a ClipTime per call: use ClipTime for many queries */
double clipSource(const Project&, const PClip&, double tick);
double songSeconds(const Project&, double a, double b);                                  // duration of a song range with tempo automation
double tempoAt(const Project&, double tick);
}
