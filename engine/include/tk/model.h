// Project model: plain structs filled from the web version's project JSON (format "taktwerk", version 1). Immutable while playing.
#pragma once
#include <map>
#include "tk/api.h"
namespace tk {
/** unique within the process; identifies notes and clips across edits. 0 = none */
int64_t newUid();
struct PNote { double t, d; float key, vel, pan, fine; bool slide, mute; bool step = false; /* set by the step sequencer */ int64_t uid = 0; bool operator==(const PNote&) const = default; };             // ticks
struct PChannel { std::string id, name, type, data; float vol, pan, pitch; bool mute, solo; int insert, cut; int arpMode, arpRate, arpOct; float arpGate; int echoN; float echoTime, echoFb; int echoPitch; std::vector<float> params; /* in ModuleDef order */ std::string color; bool operator==(const PChannel&) const = default; };
struct PPattern { std::string id, name; double len; /* 0 = automatic */ std::vector<std::vector<PNote>> notes; /* per channel index, sorted by t */ std::string color; bool operator==(const PPattern&) const = default; };
struct PClip { enum Type { Pattern, Audio, Auto } type; int track, ref; /* index into patterns / autos, -1 for audio */ std::string sample; double t, d, off; bool mute; float gain, pitch, rate; double fadeIn, fadeOut; bool stretch, reverse; int insert; int64_t uid = 0; std::string color; /* empty: colour of the content */ int fadeShape = 0; /* fade in and out: 0 linear, 1 equal power */ bool operator==(const PClip&) const = default; };
struct PAutoPoint { double t; float v, c; bool hold, smooth; bool operator==(const PAutoPoint&) const = default; };
struct ParamAddr {                                                                       // resolved parameter path
    enum Kind { None, Tempo, Swing, MasterPitch, ChVol, ChPan, ChPitch, ChParam, ChOther, InsVol, InsPan, InsWidth, InsEqL, InsEqM, InsEqH, Send, FxMix, FxParam, XFade, ChOn, InsOn, FxOn } kind = None;   // ...On: 1 = audible/active, between: a gain or slot mix factor
    int a = 0, b = 0, c = 0;                                                             // channel or insert / fx slot or send target / param index
    ParamDef def;                                                                        // range for normalised automation values
    bool operator==(const ParamAddr& o) const { return kind == o.kind && a == o.a && b == o.b && c == o.c; }
};
struct PAuto { std::string id, name, target; ParamAddr addr; double len; std::vector<PAutoPoint> pts; float value(double tick) const; /* 0..1, autoValue() of autocurve.js */ std::string color; bool operator==(const PAuto&) const = default; };
struct PTrack { bool mute = false, solo = false; std::string id, name, color; float height = 1; bool operator==(const PTrack&) const = default; };
struct PMarker { double t = 0; std::string name; bool operator==(const PMarker&) const = default; };
struct PFx { std::string id, type, data; bool on; float mix; std::vector<float> params; bool operator==(const PFx&) const = default; };
struct PInsert { std::string name; float vol, pan, width, eqL, eqM, eqH; bool mute, solo; std::vector<PFx> fx; /* 8 slots, empty type = free */ std::map<int, float> sends; std::string color; int xside = 0; /* crossfader: 0 none, 1 = A, 2 = B */ bool operator==(const PInsert&) const = default; };
struct Project {
    std::string title; double tempo = 130; float swing = 0, masterPitch = 0, xfade = .5f /* crossfader, 0 = A, 1 = B */; int sigN = 4, sigD = 4;
    std::vector<PChannel> channels; std::vector<PPattern> patterns; std::vector<PClip> clips; std::vector<PAuto> autos; std::vector<PTrack> tracks; std::vector<PInsert> inserts;
    bool loopOn = false; double loopA = 0, loopB = 0; std::map<std::string, SamplePtr> samples;   // user samples embedded in the file ("audio": base64 WAV)
    std::string author, notes; std::vector<PMarker> markers;
    double barTicks() const { return sigN * kPPQ * 4.0 / sigD; }
    double patLen(const PPattern&) const; double songLen() const;                         // same rules as store.js
    ParamAddr resolve(std::string_view path) const;                                       // e.g. "mx/3/fx/<fxId>/cut"
    SamplePtr sample(std::string_view id) const;                                          // user sample, else built-in
    static std::shared_ptr<const Project> load(std::string_view json);                    // throws std::runtime_error with a readable message
    static std::shared_ptr<const Project> loadFile(const std::string& path);
    /** the same JSON format; user samples are embedded as 24 bit WAV */
    std::string save() const; void saveFile(const std::string& path) const;                // saveFile writes to a temporary file first
    static std::shared_ptr<const Project> empty();                                        // one pattern, 16 inserts, 32 tracks
    bool operator==(const Project&) const = default;                                       // same content; samples are compared by pointer
};
using ProjectPtr = std::shared_ptr<const Project>;
} // namespace tk
