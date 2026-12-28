// Songs in the browser, the playlist and the sample editor: analysis with a disk cache, putting a song's grid into the project, taking songs apart.
#pragma once
#include <optional>
#include "Kit.h"
#include "tk/remix.h"
#include "tk/songinfo.h"
#include "tk/transitions.h"
namespace ui::song {
struct Analysis { tk::PSong song; double seconds = 0; bool reliable = false; /* the grid sits: clips may follow the project tempo */ };
/* how much the analysis is believed (PSong::gridSure, keySure) */
constexpr float kSureGrid = .8f, kSureKey = .7f, kMaybeKey = .35f;
/** tk::st::analyseSong; empty song if stopped. reliable = gridSure >= kSureGrid */
Analysis analyse(const tk::Sample&, const std::function<bool(double)>& progress = {});
extern std::function<tk::PSong(const tk::Sample&, std::function<bool(double)>)> analyser;     // tk::st::analyseSong; tests replace it
/** "A-Moll 8A", "vermutlich A-Moll 8A", "Tonart unklar"; "" without a key */
juce::String keyText(int root, bool minor, float sure);
/** tk::mix::match, but a key that nobody can vouch for does not count, and the text says so */
tk::mix::Match match(const tk::PSong&, const tk::PSong&);
/** an audio clip of a song that lies unwarped because its grid is doubtful: the playlist should mark it "Raster prüfen" */
bool needsGridCheck(const tk::Project&, const tk::PClip&);
/** opens the sample editor's ten second check for this sample */
void checkGrid(Session&, const std::string& sampleId);
bool takeCheckRequest(const std::string& sampleId);
/** call inside an edit: the grid was confirmed by ear. Stores it (for all stems of its group) and switches warp on */
void confirmed(tk::Project&, const std::string& sampleId, tk::PSong);

/** results for files (path, size, date) on disk, and for samples of this run in memory. Message thread only */
class Cache {
public:
    void open(const juce::File&); void flush();
    std::optional<Analysis> find(const juce::File&) const; void put(const juce::File&, const Analysis&);
    std::optional<Analysis> find(const tk::SamplePtr&) const; void put(const tk::SamplePtr&, const Analysis&);
    /** every analysed file that still exists */
    std::vector<std::pair<juce::File, Analysis>> files() const;
private:
    static juce::String key(const juce::File&); juce::File path; std::map<juce::String, Analysis> byFile; std::vector<std::pair<std::weak_ptr<const tk::Sample>, Analysis>> bySample; bool changed = false;
};
Cache& cache();
extern bool followTempo;                   // new songs follow the project tempo (browser menu)

/** call inside the edit that added clip `uid`: stores the song's grid in the project (same undo step) and lets the clip follow the tempo.
 *  `file` is where the sample came from, if known. Does nothing for short or not yet analysed material */
void intoProject(tk::Project&, int64_t uid, const juce::File& file = {});
/** call after that edit: analyses what was not known yet (then a second step) and offers the tempo of the first song of an empty project */
void placed(Session&, int64_t uid, const juce::File& file = {});

/** call after a stems import with the new clips (grouped, same start): analyses their sum (of a .stem.mp4 the full mix, if it can be decoded)
 *  in the background, then one grid for every part and warp for all of them, without an undo step of its own */
void placedStems(Session&, const std::vector<int64_t>& uids, const juce::File& stemFile = {});
/** several files are stems of one song if they are equally long (within half a second); otherwise they are separate songs */
bool looksLikeStems(const std::vector<double>& seconds);

/* ---------- "In Teile zerlegen" ---------- */
inline const char* const kTakeApartName = "In Teile zerlegen (Experiment)";
/** the honest word about quality, shown wherever the command is offered */
inline const char* const kTakeApartHint = "Drums sind brauchbar, Bass enthält fast nur die tiefen Töne, Stimme ist lückenhaft, der Rest enthält viel vom anderen. Für sauberes Trennen Stems-Dateien verwenden.";   // UTF-8
constexpr double kTakeApartLong = 600;       // seconds: longer songs ask first, four unpacked parts of that length are large
using Separator = std::function<tk::st::Parts(const tk::Sample&, std::function<bool(double)>)>;
using PartsMaker = std::function<std::vector<int64_t>(tk::Project&, int64_t, const tk::st::Parts&)>;
extern Separator separator; extern PartsMaker partsMaker;       // tk::st::separate and tk::remix::toParts; tests replace them
void setSplitters(Separator, PartsMaker);                       // {} restores the real ones
bool canTakeApart();                                            // false while either of the two does nothing: then hide the command
void takeApart(Session&, int64_t clipUid);                      // with a progress window and cancel; one undo step
void takeApartSample(Session&, tk::SamplePtr);                   // puts the song into the playlist first, in the same step (and into the project, if it is not there)
bool takingApart(); void stopJobs();
bool canMatch();                                                // false while tk::mix::match() is not there
juce::String describe(const tk::PSong&, double seconds);
}
