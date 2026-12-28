// Taking songs apart and rearranging them in the playlist. Pure edits on a project copy (control thread); clips are named by uid, new uids are returned.
// All ticks are project ticks. An edit that cannot be done (unknown clip, nothing in range, it would run into another clip) changes nothing and returns empty.
#pragma once
#include "tk/cliptime.h"
#include "tk/separate.h"
namespace tk::remix {
constexpr double kMinTicks = 1;                              // no clips shorter than this are made
/** all clips that belong together (the clip itself if it has no group) */
std::vector<int64_t> members(const Project&, int64_t clip); void group(Project&, const std::vector<int64_t>&); void ungroup(Project&, int64_t clip);
/** cuts the clip and the rest of its group at project ticks; curves, fades, offsets and groups stay right on both sides, the sound does not change.
 *  The first piece keeps its uid; returns the uids of the others */
std::vector<int64_t> cut(Project&, int64_t clip, const std::vector<double>& ticks); std::vector<int64_t> cutGrid(Project&, int64_t clip, double step);
/** beat tricks on a range (project ticks) of the whole group, result has the same length; returns the clips that now make up the range.
 *  shuffle leaves a rest shorter than a step where it is */
std::vector<int64_t> stutter(Project&, int64_t clip, double from, double to, double step); std::vector<int64_t> reverseRange(Project&, int64_t clip, double from, double to);
std::vector<int64_t> shuffle(Project&, int64_t clip, double from, double to, double step, unsigned seed);
/** the range is heard `times` times in total; later clips of the group (and, only if needed to avoid an overlap, others on its tracks) move back */
std::vector<int64_t> repeat(Project&, int64_t clip, double from, double to, int times);
/** returns the pieces that begin after the removed range */
std::vector<int64_t> removeRange(Project&, int64_t clip, double from, double to, bool closeGap);
/** replaces a clip by its parts on tracks below, grouped, each on its own insert (feeding the old one) */
std::vector<int64_t> toParts(Project&, int64_t clip, const st::Parts&);
/** "nur Drums behalten": mutes the members of the group that are not on the track of `clip`, unmutes those that are */
void keepOnly(Project&, int64_t clip); void unmuteGroup(Project&, int64_t clip);
/** moves the whole group by ticks and tracks, keeping what is heard; false (nothing changed) if a member would leave the playlist or hit another clip */
bool moveGroup(Project&, int64_t clip, double ticks, int tracks);
/** copy of the whole group as a new group, its first clip at `at`; on the same tracks if free there, else below */
std::vector<int64_t> duplicateGroup(Project&, int64_t clip, double at);
/** replaces an audio clip by a slicer channel (one slice per step, at most 64) and a pattern clip that plays them in order; returns that clip */
std::vector<int64_t> toSlicer(Project&, int64_t clip, double step);
}
