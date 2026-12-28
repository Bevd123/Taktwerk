// Sample editor: view, select, process, slice and save one sample (port of js/views/sampleeditor.js), plus tempo, key and first bar line.
#pragma once
#include <thread>
#include "Kit.h"
#include "tk/sampletools.h"
#include "BrowserSongs.h"
namespace ui {
std::unique_ptr<View> makeSampleEditor(Session&, std::string sampleId, int64_t clipUid);
/** set by the window manager: show makeSampleEditor() in a floating window. Views offer "open in editor" only if set */
extern std::function<void(Session&, const std::string& sampleId, int64_t clipUid)> openSampleEditorHook;
/** min/max pyramid as Session::peaks builds it; channel -1 = both together */
Peaks makePeaks(const tk::Sample&, int channel = -1);

class SampleEditor final : public View {
public:
    SampleEditor(Session&, std::string sampleId, int64_t clipUid); ~SampleEditor() override;
    void paint(juce::Graphics&) override; void resized() override; void changed(uint32_t) override; void frame(double, bool) override;
    bool key(const juce::KeyPress&) override; bool keyPressed(const juce::KeyPress& k) override { return key(upperKey(k)); }   // own undo wins while the editor has focus

    // state
    const tk::Sample& buffer() const { return *hist[(size_t)at].buf; } const std::string& sampleId() const { return id; }
    double duration() const { return buffer().seconds(); } bool dirty() const { return at != saved; } bool busy() const { return working; }
    double selStart() const { return selA; } double selEnd() const { return selB; } bool hasSelection() const { return selB - selA > 1e-5; }
    double viewStart() const { return v0; } double viewEnd() const { return v1; } double cursorPos() const { return cursor; }
    const std::vector<double>& slicePoints() const { return cuts; } double tempo() const { return bpm; } double firstBar() const { return down; } tk::st::Key songKey() const { return found; }
    const std::vector<double>& tempoAlternatives() const { return offered; }                             // what the buttons offer besides tempo()
    juce::Component& waveArea();

    // view and selection
    void select(double a, double b); void selectAll() { select(0, duration()); } void setView(double a, double b); void zoom(double factor, double around = -1); void zoomSelection() { if (hasSelection()) setView(selA, selB); }
    // processing: on the selection where it makes sense, else on everything
    void normalize(), gainDb(double db), fadeIn(), fadeOut(), reverse(), crop(), silenceSelection(), cutSelection(), copySelection(), paste(), toMono(), toStereo(), swapChannels(), invert(), removeDc(), trimSilence(), seamlessLoop();
    void denoise(double amount), noiseGate(double thresholdDb), stretch(double ratio, double semitones), toProjectTempo();
    void undo(), redo();
    // analysis and slicing
    void detectTempo(), detectKey(), setTempo(double), setFirstBar(double), cutBeforeFirstBar();
    void slicesAtOnsets(double sensitivity), slicesOnGrid(double beats), sliceAtTime(double), clearSlices(), saveSlices(), slicesToChannels(), openInSlicer();
    // saving
    void save(); void saveAs(const std::string& name); void replaceInClip(); void sendToSampler(); void sendToPlaylist(); void selectionToSample(); void selectionToPlaylist(); void stretchToSeconds(double), stretchTempo(double fromBpm, double toBpm); void playToggle();

    /* beat grid of the song (Project::songs), drawn over the waveform. In grid mode undo and redo are the project's */
    void setGridMode(bool); bool gridMode() const { return gridOn; } std::optional<tk::PSong> grid() const;
    void dragBeat(int beat, double sec), deleteMarker(int beat), scaleTempo(double factor), typeTempo(double bpm), tap(double milliseconds), oneIsHere(double sec), setSongKey(int root, bool minor);
    void addSection(double sec, const std::string& name), renameSection(int i, const std::string& name), moveSection(int i, double sec, bool toBeat = false), removeSection(int i);
    void reanalyse(), cancelAnalysis(); bool analysing() const { return analysis != nullptr; } void setClick(bool); bool clickOn() const { return click; } void takeApart();
    /** what the preview plays: the song from..to, with the metronome on the grid if it is on */
    tk::SamplePtr previewBuffer(double from, double to) const;
    juce::PopupMenu keyMenu(), gridMenu(double time);
    /** ten seconds "does the grid sit": a loud place loops with the click, big buttons, space taps along */
    void startCheck(); bool checking() const { return check; } void endCheck(); void confirmGrid(), shiftHalfBeat(), nextBeat(); void tapAlong(double milliseconds, double songSeconds); double loudPlace() const;
    juce::PopupMenu toolMenu(), sliceMenu(), tempoMenu(), stretchMenu(), sendMenu(), contextMenu(double time);
private:
    struct Canvas; struct Analyse;
    void paintGrid(juce::Graphics&, int w, int h); bool gridDown(const juce::MouseEvent&); bool gridDrag(const juce::MouseEvent&); void gridUp(); bool gridHover(const juce::MouseEvent&); void adoptGrid(); void gridFrame(); void buildGridBar(); void listen(); void showRows(); double playPosition() const; void changeGrid(const juce::String& label, const std::function<void(tk::PSong&)>&);
    double xOf(double t) const, tOf(double x) const; int beatAtX(double x) const; int waveWidth() const; void canvasRepaint(); int sectionAt(juce::Point<float>) const;
    bool gridOn = false, click = true, check = false, listenWhenReady = false; std::vector<std::pair<double, double>> hits; std::vector<std::unique_ptr<Btn>> row4, row5; Btn *gridB = nullptr, *againB = nullptr, *clickB = nullptr, *partsB = nullptr, *keyB = nullptr;
    std::shared_ptr<Analyse> analysis; std::unique_ptr<Session::Gesture> gridDragging, tapping; std::vector<double> taps; int dragBeatNo = 0, dragSection = -1; bool dragMoved = false;
    struct Step { juce::String label; tk::SamplePtr buf; std::vector<double> cuts; double bpm = 0, down = 0; };
    /** how an operation changes the tempo of the material */
    using Retime = std::function<void(double& bpm, double& down)>;
    using Op = std::function<tk::SamplePtr(const tk::Sample&, double, double)>;
    void apply(const juce::String& label, Op, bool keepCuts = true, Retime = {}); void job(const juce::String& label, std::function<std::function<void()>()>); void splice(const juce::String& label, std::function<tk::SamplePtr(const tk::Sample&)>, bool keepCuts, Retime = {}); void keep();
    void push(const juce::String& label, tk::SamplePtr, std::vector<double> newCuts, const Retime& = {}); void learnTempo(); juce::String gridStatus() const; void offerTempos(); void go(int i); void reload(); void refresh(); void layoutBars(); void play(); void stopPlaying();
    std::string store(tk::Project&, const juce::String& name) const; std::string currentId(tk::Project&) const; void refit(tk::Project&, tk::PClip&, double seconds) const; void bind(tk::Project&, const std::string& nid, bool channels) const;
    juce::String sampleName() const; bool builtin() const { return !s.p().samples.count(id); }

    std::string id; int64_t clip; std::vector<Step> hist; int at = 0, saved = 0; tk::SamplePtr synced; std::vector<double> cuts;
    double selA = 0, selB = 0, cursor = 0, v0 = 0, v1 = 1, bpm = 0, down = 0, playFrom = 0, playTo = 0; juce::uint32 playStart = 0; bool playing = false, loop = false, working = false; tk::st::Key found;
    std::unique_ptr<Canvas> canvas; std::vector<std::unique_ptr<Btn>> row1, row2, row3 /* other readings of the tempo */; std::vector<double> candidates, offered; Btn *playB = nullptr, *loopB = nullptr, *undoB = nullptr, *redoB = nullptr, *saveB = nullptr, *clipB = nullptr; juce::String status; juce::Rectangle<int> statusArea; std::thread worker;
};
} // namespace ui
