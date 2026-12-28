// Editing operations on a project copy (control thread). They keep every index reference consistent:
// channel <-> pattern.notes / autos, patterns and autos <-> clips, inserts <-> channel.insert, clip.insert, sends, sidechain parameters, autos.
#pragma once
#include <span>
#include "tk/model.h"
namespace tk::ops {
/** current value of a parameter (0 if the address is empty) and its inverse. setValue clamps to the range */
float value(const Project&, const ParamAddr&); void setValue(Project&, const ParamAddr&, float);
/** path string that survives edits, e.g. "ch/<id>/p/fCut", "mx/3/fx/<id>/~mix"; "" if empty */
std::string path(const Project&, const ParamAddr&); std::string displayName(const Project&, const ParamAddr&);   // "Bass: Cutoff"
std::string format(const ParamDef&, float value);                                                                 // "440 Hz", "+3.0 dB", "Mitte", option names …

std::string freshId(const char* prefix);
int addChannel(Project&, const std::string& type, int at = -1); void removeChannel(Project&, int); void moveChannel(Project&, int from, int to); int cloneChannel(Project&, int);
void applyPreset(PChannel&, const ModuleDef&, const Preset&); void applyPreset(PFx&, const ModuleDef&, const Preset&);   // keeps the sidechain source
/** gives a channel or effect slot another module (built-in or external): type, data, parameters. Name, mix and switches stay */
void setModule(PChannel&, const std::string& type); void setModule(PFx&, const std::string& type);
/** after plug-ins were installed or rescanned: looks up external modules again, values are kept by id */
void relinkExternal(Project&);
int addPattern(Project&, const std::string& name); void removePattern(Project&, int) /* its clips too */; int clonePattern(Project&, int);
int addAuto(Project&, const std::string& path, double len); void removeAuto(Project&, int);                      // starts as a flat line at the current value
int addInsert(Project&); PFx newFx(const std::string& type);
/** inserts that only fed the removed one get their send to the Master back. Both keep all references and number untouched names "Insert N" */
void removeInsert(Project&, int); void moveInsert(Project&, int from, int to);
/** false if the route would close a loop */
bool canRoute(const Project&, int from, int to);
void growTracks(Project&, int count); int freeTrack(const Project&, double t, double d, int from = 0);
std::string addSample(Project&, SamplePtr);                                                                       // returns the id to use in clips and sampler data
/** the sample, its audio clips and its song entry */
void removeSample(Project&, const std::string& id);
/** drops user samples that no clip, channel or effect mentions, and song entries without a sample */
void cleanSamples(Project&);
/** removes clips by uid; a group of which only one clip stays is dissolved */
void removeClips(Project&, std::span<const int64_t> uids);
/** for freshly duplicated or pasted clips (the copies only): clips that shared a group share a new one, transition records are dropped */
void regroup(std::span<PClip> copies);
/** replaces the curve of one parameter; points are sorted and clamped, unusable ones dropped, no points = no curve */
void setEnv(PClip&, const std::string& param, std::vector<PAutoPoint> points); void clearEnv(PClip&, std::string_view param = {} /* empty: all */);
/** stores the beat grid, key and sections of a sample, cleaned the same way as on loading; an empty PSong removes the entry */
void setSong(Project&, const std::string& sampleId, PSong);
extern const char* const kPalette[10];
}
