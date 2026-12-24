// Pure note transformations (port of js/core/notetools.js). Every tool takes notes and returns a NEW list;
// a note that survives keeps its uid, notes created by a tool get fresh ones. Nothing here touches the project.
// Lists are not necessarily sorted afterwards: call sortByTime() before storing them in PPattern::notes.
#pragma once
#include <algorithm>
#include <functional>
#include <optional>
#include <string>
#include <vector>
#include "tk/ops.h"

namespace ui::nt {
using Notes = std::vector<tk::PNote>;

/* ---------- step sequencer (also used by the Channel Rack) ---------- */
bool isStepNote(const tk::PNote&);
bool isStepList(const Notes&);                                                      // true for an empty list
int stepIndex(const tk::PNote&);
tk::PNote stepNote(int step, float vel = .8f);                                      // C5, one step long, step flag, fresh uid
Notes everySteps(int every, int count, int offset = 0);                             // step notes at offset, offset+every … < count
/** rotates all notes before len by `by` ticks inside a pattern of len ticks; sorted */
Notes rotate(const Notes&, double by, double len);
Notes randomSteps(int count, unsigned seed = 1, double density = .35);

/* ---------- basics ---------- */
struct Rng { uint32_t a; explicit Rng(uint32_t seed) : a(seed * 2654435761u) {} double operator()(); };   // 0 ≤ x < 1, same sequence as the web version
bool before(const tk::PNote&, const tk::PNote&);                                    // by time, then key
void sortByTime(Notes&);                                                            // stable
Notes copyNotes(const Notes&, double dt = 0, int dk = 0);                           // fresh uids
struct Extent { double a = 0, b = 0; int lo = 60, hi = 60; };
Extent extent(const Notes&);
double blockSpan(const Notes&, double bar = 384);                                   // length to repeat a block after itself
std::vector<Notes> chordGroups(const Notes&, double tol = 5);                       // notes starting together, low to high

/* ---------- timing ---------- */
Notes quantize(const Notes&, double grid = 24, double strength = 1, bool start = true, bool end = false, double swing = 0);
Notes swing(const Notes&, double amount = .5, double grid = 24);
Notes claw(const Notes&, double period = 96, double amount = .3);
struct RandomOpts { uint32_t seed = 1; double time = 0, len = 0, vel = 0, pan = 0, fine = 0, keys = 0; int root = 0; const std::vector<int>* scale = nullptr; };
Notes randomize(const Notes&, const RandomOpts&);

/* ---------- chords and rhythm ---------- */
struct ArpOpts { int mode = 0; double rate = 24, gate = .9; int oct = 1, repeat = 1; uint32_t seed = 1; double accent = 0; };
Notes arpeggiate(const Notes&, const ArpOpts&);
Notes strum(const Notes&, double amount = 12, int dir = 0, double tension = 0, double vel = 0, bool keepEnd = true);
Notes flam(const Notes&, double time = 6, int count = 1, double vel = .5);
Notes chop(const Notes&, double rate = 24, double gate = 1, double fall = 0, bool absolute = false);
Notes glue(const Notes&, double gap = 2);
Notes legato(const Notes&, int mode = 0, double gap = 0, double mult = 1, double end = 0);
Notes slice(const Notes&, const std::function<std::optional<double>(const tk::PNote&)>& at);

/* ---------- pitch and mirror ---------- */
Notes flipH(const Notes&);
Notes flipV(const Notes&, int root = 0, const std::vector<int>* scale = nullptr);
Notes transpose(const Notes&, int by, int oct = 0, int root = 0, const std::vector<int>* scale = nullptr);
Notes invertChords(const Notes&, int by = 1);
Notes limitRange(const Notes&, int lo = 48, int hi = 72);
Notes toScale(const Notes&, int root, const std::vector<int>& scale);

/* ---------- LFO ---------- */
enum class Prop { Vel, Pan, Fine };
double lfoAt(int shape, double x);
Notes lfo(const Notes&, Prop prop = Prop::Vel, int shape = 0, double period = 384, double depth = .3, double phase = 0, std::optional<double> center = {});

/* ---------- generators (seeded, scale-aware) ---------- */
struct GenOpts { uint32_t seed = 1; int root = 0; std::vector<int> scale { 0, 2, 3, 5, 7, 8, 10 }; int bars = 4; double bar = 384, density = .5, gate = .9, grid = 24, leaps = .3, variation = .3, human = .3; int oct = 5, range = 7, prog = 0, style = 3, voices = 3, rhythm = 0, role = 0; bool bass = false, smooth = true, fill = true; };
Notes genMelody(const GenOpts&);
Notes genBass(const GenOpts&);
Notes genChords(const GenOpts&);
Notes genDrums(const GenOpts&);                                                     // steps of one drum voice
int drumRole(const std::string& channelName);                                       // -1 = none
extern const char* const kProgressions[8]; extern const char* const kBassStyles[6]; extern const char* const kChordRhythms[5]; extern const char* const kDrumStyles[6]; extern const char* const kDrumRoles[6]; extern const char* const kArpShapes[7]; extern const char* const kLfoShapes[5];   // UTF-8

/* ---------- text ---------- */
const char* noteClass(int key);                                                     // "C#"
std::string noteName(int key);                                                      // 60 = "C5"
std::string fmtPos(double tick, double bar = 384);                                  // bar:step:tick
std::string fmtLen(double ticks);                                                   // step:tick
std::optional<double> parsePos(const std::string&, double bar = 384);
std::optional<double> parseLen(const std::string&);
std::optional<int> parseKey(const std::string&);                                    // "C#5", "Db5", "61"

/** maps the transport position to a tick inside a pattern; empty when the song is not playing it */
std::optional<double> localTick(const tk::Project&, bool song, int pattern, double len, double tick);
} // namespace ui::nt
