// Playlist arrangement logic without UI or audio (port of js/core/cliptools.js and the curve helpers of autocurve.js).
// Functions mutate the given project and are meant to be called inside Session::edit / a Gesture. Clips are named by uid.
#pragma once
#include <map>
#include <set>
#include <string>
#include <vector>
#include "tk/cliptime.h"
#include "tk/ops.h"

namespace ui::ct {
using Ids = std::set<int64_t>;
inline constexpr int kMinTracks = 24, kMaxTracks = 200;

tk::PClip* find(tk::Project&, int64_t uid); const tk::PClip* find(const tk::Project&, int64_t uid);
double secToTicks(double sec, double tempo);
/** source seconds consumed per real second: without stretch, pitch also changes speed (tape) */
double clipSpeed(const tk::PClip&);
double audioTicks(const tk::Project&, double seconds, const tk::PClip&);             // whole content at the project tempo
double contentLen(const tk::Project&, const tk::PClip&);
double maxLength(const tk::Project&, const tk::PClip&);                              // longest d from the present offset
const tk::PSong* songOf(const tk::Project&, const tk::PClip&);                        // only with a known tempo
bool warps(const tk::Project&, const tk::PClip&);

/** warp on: the beats follow the project, the clip moves by less than half a bar so that bar lines meet. false: no beat grid */
bool setWarp(tk::Project&, tk::PClip&, bool on);
/** playback rate .5 / 1 / 2: the clip keeps its material */
void setRate(const tk::Project&, tk::PClip&, double rate);
/** linear factor of the clip's gain curve and fades at t ticks after its start */
double envelopeAt(const tk::PClip&, double tick);
/** ref: pattern/auto index, sample: id for audio. d = 0 uses the content length */
tk::PClip makeClip(const tk::Project&, tk::PClip::Type, int ref, const std::string& sample, int track, double t, double d = 0);
tk::PClip& addClip(tk::Project&, tk::PClip);                                          // grows the track list; returns the clip inside the project
void ensureTracks(tk::Project&, int count);
bool overlaps(const tk::Project&, int track, double t, double d);

// edges, slip, slice
void clampFades(tk::PClip&);
/** moves the left edge to tick t; the content stays where it is */
void resizeLeft(const tk::Project&, tk::PClip&, double t, double min = 6);
/** moves the right edge; audio cannot grow beyond its material; automations get longer as needed */
void resizeRight(tk::Project&, tk::PClip&, double end, double min = 6);
/** audio stretch: orig is the clip before the drag, the new edge is dt ticks away; rate and stretch follow so the content is kept */
void stretchEdge(const tk::PClip& orig, tk::PClip&, bool left, double dt);
/** shifts the content by dt ticks (positive: content moves right), relative to off0 */
void slip(const tk::Project&, tk::PClip&, double dt, double off0);
/** cuts at tick t; uid of the right half or 0 */
int64_t splitClip(tk::Project&, int64_t uid, double t, int64_t newUid = 0);
std::vector<int64_t> splitAt(tk::Project&, const Ids&, double t);

// moving, copying
struct Pos { double t; int track; };
struct Moved { double dt; int dTrack; };
Moved moveClips(tk::Project&, const std::map<int64_t, Pos>& orig, double dt, int dTrack);
/** appends copies; uids[i] is used for the i-th copy (made if missing) */
std::vector<int64_t> cloneClips(tk::Project&, const std::vector<tk::PClip>&, double dt, int dTrack, const std::vector<int64_t>* uids = nullptr);
struct Bounds { double a = 0, b = 0; int t0 = 0, t1 = 0; bool any = false; };
Bounds bounds(const tk::Project&, const Ids&); Bounds bounds(const std::vector<tk::PClip>&);
std::vector<tk::PClip> pick(const tk::Project&, const Ids&);
std::vector<int64_t> duplicateAfter(tk::Project&, const Ids&, double grid);
void removeClips(tk::Project&, const Ids&);
void quantizeClips(tk::Project&, const Ids&, double grid);
Ids similar(const tk::Project&, int64_t uid);
/** own copy of the pattern / automation; clips sharing a source keep sharing the copy. Returns the number of copies */
int makeUnique(tk::Project&, const Ids&);
std::string nextName(const std::vector<std::string>& used, const std::string& name);

// pattern content
struct SongNote { int channel; tk::PNote note; double t, d; };
std::vector<SongNote> clipNotes(const tk::Project&, const tk::PClip&);
/** merges the selected pattern clips into one new pattern + clip; returns the clip uid or 0 */
int64_t patternFromClips(tk::Project&, const Ids&, const std::string& name = "Pattern aus Auswahl");

// tracks and time
void insertTrack(tk::Project&, int at); void deleteTrack(tk::Project&, int); void moveTrack(tk::Project&, int from, int to);
void insertTime(tk::Project&, double t, double d);                                    // opens a gap, clips crossing t are cut
void deleteTime(tk::Project&, double a, double b);                                    // removes a..b and closes the gap

// crossfades between overlapping audio clips of one track
struct Overlap { int64_t a, b; double from, to; bool matched; };                       // a starts first
std::vector<Overlap> overlapsOf(const tk::Project&);
/** fade shape for a transition between the two clips: equal power for different samples, linear for the same one */
int fadeShapeFor(const tk::PClip&, const tk::PClip&);
/** gain of a fade at x (0 silent .. 1 full), as the engine plays it */
double fadeGain(int shape, double x);

// transitions from one audio clip into another that overlaps it
enum class Transition { Fade, BassSwap, Filter, Volume };
struct Pair { int64_t a = 0, b = 0; };                                                  // a starts and ends first
/** two selected audio clips that overlap in time (any track), else the clip's overlap on its own track */
Pair transitionPair(const tk::Project&, int64_t clip, const Ids& selection);
/** crossfade plus ordinary automation clips; moves clips to own inserts where needed. Returns the new automation clips */
std::vector<int64_t> transition(tk::Project&, Pair, Transition);
/** fades every overlap that touches one of the clips; returns how many */
int crossfade(tk::Project&, const Ids&);

// audio clip properties
enum class AudioProp { Gain, Pitch, Rate, FadeIn, FadeOut, Stretch, Reverse, Insert, FadeShape };
void setAudio(const tk::Project&, tk::PClip&, AudioProp, double v);                   // speed changes keep the content position and end
void fitTempo(const tk::Project&, tk::PClip&, double sampleBpm);
double guessBpm(double seconds);                                                      // assumes a whole number of beats

// automation curves (same shapes as tk::PAuto::value)
double segValue(const tk::PAutoPoint& a, const tk::PAutoPoint& b, double x);
float curvatureFor(const tk::PAutoPoint& a, const tk::PAutoPoint& b, double v);
double curveValue(const std::vector<tk::PAutoPoint>&, double tick);
using Points = std::vector<tk::PAutoPoint>;
struct Shape { const char* id; const char* name; };
const std::vector<Shape>& shapes();
struct ShapeOpts { double min = 0, max = 1, phase = 0, duty = .5; uint32_t seed = 1; };
Points genShape(const std::string& kind, double len, double period, const ShapeOpts& = {});
/** replaces off..off+len of the curve with the shape */
void applyShape(tk::PAuto&, double off, double len, const Points& shape);
Points flipV(Points); Points flipH(const Points&, double len); Points scaleV(Points, double lo, double hi); Points scaleT(Points, double f); Points thin(const Points&, double eps = .008);
} // namespace ui::ct
