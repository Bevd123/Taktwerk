// Browser dock: project contents, presets, plug-ins, samples, demos and music folders of the computer (port of js/views/browser.js).
#pragma once
#include <set>
#include "Kit.h"
#include "tk/sampletools.h"
#include "BrowserSongs.h"
#include "../vst/Ui.h"
namespace ui {
/* ---------- actions, also usable from other views. The add* helpers work inside an edit; the others are one undo step ---------- */
int addSamplerChannel(tk::Project&, const std::string& sampleId, const std::string& name);             // channel index, -1 if there is no sampler
int64_t addAudioClip(tk::Project&, const std::string& sampleId, double tick);                          // on the first free track; its uid, 0 if the sample is missing
double playlistTick(const Session&);                                                                   // where "into the playlist" puts things: the bar at the playhead
void addInstrument(Session&, const std::string& type, int preset = -1, bool replace = false);
void addEffect(Session&, const std::string& type, int preset = -1);                                    // first free slot of ui.insert
void addSampler(Session&, const std::string& sampleId);
void addToPlaylist(Session&, const std::string& sampleId);
std::vector<juce::String> sampleUses(const tk::Project&, const std::string& sampleId);                 // names of the places that use it

struct SongInfo { double seconds = 0, bpm = 0, downbeat = 0; tk::st::Key key; bool done = false, reliable = false; tk::PSong song; };

class Browser final : public View, public juce::FileDragAndDropTarget, private juce::Timer, private juce::ChangeListener {
public:
    enum class Kind { Group, Hint, Channel, Pattern, Auto, UsedFx, Insert, Instrument, Effect, Sample, Demo, Folder, File, Blocked };
    struct Row { juce::String id, label, note, sub; const char* ic = nullptr; juce::Colour colour; Kind kind = Kind::Group; std::string ref; int preset = -1, insert = -1; bool kids = false, open = false, fav = false; int depth = 0, y = 0, h = 24; };
    /** settings: where favourites, open folders and music folders are stored; default: the user's application data */
    explicit Browser(Session&, const juce::File& settings = {}); ~Browser() override;
    void paint(juce::Graphics&) override; void resized() override; void changed(uint32_t) override; void frame(double, bool) override; bool key(const juce::KeyPress&) override;
    bool isInterestedInFileDrag(const juce::StringArray&) override { return true; } void filesDropped(const juce::StringArray&, int, int) override; void fileDragEnter(const juce::StringArray&, int, int) override; void fileDragExit(const juce::StringArray&) override;

    const std::vector<Row>& rows() const { return list; } const Row* find(const juce::String& id) const; juce::String selected() const { return sel; }
    void toggle(const juce::String& id); void select(const juce::String& id, bool audition); void activate(const juce::String& id); juce::PopupMenu menuFor(const juce::String& id);
    void setQuery(const juce::String&); void toggleFavourite(const juce::String& id); void setOnlyFavourites(bool);
    void addFolder(const juce::File&); void removeFolder(const juce::File&); juce::StringArray folders() const;
    std::vector<std::string> importFiles(const juce::Array<juce::File>&);                               // sample ids
    void renameSample(const std::string& id, const juce::String& name); void removeSample(const std::string& id);
    const SongInfo* info(const juce::String& rowId) const; bool analysing() const; juce::String previewing() const { return shown; }
    juce::var dragPayload(const juce::String& rowId);                                                    // void if it cannot be dragged; kind "file": id is the path
    /** the file drag over the window "top" at "at": hover, or drop when released. An empty path ends the hover */
    void fileDragAt(const juce::String& path, juce::Component& top, juce::Point<int> at, bool release);
    /* songs: order, matching and background analysis of folders */
    enum class Sort { Name, Tempo, Key, Fit };
    void setSort(Sort); Sort sorting() const { return order; }
    void setMatching(bool, const juce::String& rowId = {});  bool matching() const { return matchMode; }   // "Passt zu …": every analysed song, ranked against rowId, the selected playlist song or the project tempo
    void analyseFolder(const juce::File&); void cancelFolder(); std::pair<int, int> folderProgress() const;  // done, total; total 0 = not running
    juce::PopupMenu viewMenu();
    juce::Component& treeArea(); int rowY(const juce::String& id) const;                                // in treeArea coordinates, -1 if not listed
private:
    struct Tree; struct Wave; struct Worker;
    void changeListenerCallback(juce::ChangeBroadcaster*) override; void pluginRows(const std::function<bool(Row, int)>& add); std::shared_ptr<vst::Service> plugins; std::unique_ptr<juce::FileChooser> pluginChooser;
    void timerCallback() override; void arrange(std::vector<Row>&) const; void ranked(std::vector<Row>&); tk::PSong reference(juce::String& name) const; std::optional<SongInfo> songOf(const Row&) const; void setInfo(const juce::String& id, const song::Analysis&);
    void rebuild(); void build(std::vector<Row>&); void everything(std::vector<Row>&); void leafInfo(Row&); juce::String signature() const;
    void showPreview(const juce::String& rowId, bool play); void play(double from); void stopPlaying(); void analyse(const juce::String& rowId); void load(const juce::File&, bool audition);
    void save(); void indexFolders(); std::string importOne(const juce::File&); std::string sampleOf(const Row&); void openDemo(const juce::File&); void use(const Row&, bool playlist); void takeApart(const Row&); void chooseFiles(bool stems); void chooseFolder(); void step(int);
    const juce::Array<juce::File>& listing(const juce::File&);

    juce::TextEditor search; std::unique_ptr<Btn> viewB, stopB, favB, stemsB, playB, autoB, editB, useB; std::unique_ptr<juce::Viewport> port; std::unique_ptr<Tree> tree; std::unique_ptr<Wave> wave; std::unique_ptr<juce::FileChooser> chooser;
    std::vector<Row> list; juce::String sel, query, sig, shown, pendingLoad; std::set<juce::String> opened, favs; bool autoPlay = true, onlyFav = false; juce::Component::SafePointer<juce::Component> over;
    juce::File settingsFile; std::unique_ptr<juce::PropertiesFile> props; juce::StringArray dirs, demoTitles; juce::Array<juce::File> demos, indexed; std::map<juce::String, juce::Array<juce::File>> cache;
    std::map<juce::String, SongInfo> infos; std::map<juce::String, tk::SamplePtr> analysed; std::map<juce::String, tk::SamplePtr> loaded; std::map<juce::String, std::string> imported;
    tk::SamplePtr preview; Peaks previewPeaks; double playFrom = 0; juce::uint32 playStart = 0; bool playing = false; juce::Rectangle<int> foot, strip; std::unique_ptr<Worker> worker; Sort order = Sort::Name; int shownDone = 0; bool matchMode = false; juce::String matchRow;
};
} // namespace ui
