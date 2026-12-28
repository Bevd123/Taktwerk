// Transition assistant: two audio clips, their beat grids and the kinds of tk::mix, drawn from a preview of the real result.
// Everything the user chooses lives in one Session::Gesture: "Übernehmen" makes it one undo step, "Abbrechen" or closing takes it back.
#pragma once
#include <atomic>
#include <thread>
#include "Kit.h"
#include "tk/sampletools.h"
#include "tk/songinfo.h"
#include "tk/transitions.h"
namespace ui {
/** a = the clip that ends, b = the clip that comes (swapped if b starts first). Floating window content, name "Übergang" */
std::unique_ptr<View> makeTransition(Session&, int64_t clipA, int64_t clipB);

class TransitionView final : public View, private juce::Timer {
public:
    TransitionView(Session&, int64_t clipA, int64_t clipB); ~TransitionView() override;
    /** set by the window manager: close this window (called after Übernehmen and Abbrechen, never from inside an event of this view) */
    std::function<void()> requestClose;

    void paint(juce::Graphics&) override; void resized() override; void changed(uint32_t) override; void frame(double tick, bool playing) override;
    bool key(const juce::KeyPress&) override; bool keyPressed(const juce::KeyPress& k) override { return key(upperKey(k)); }

    // the choice. Places are beats of the songs (Spec::exit / entry), ticks are project ticks; untouched places are chosen by tk::mix
    const tk::mix::Spec& spec() const { return sp; }
    void setKind(tk::mix::Spec::Kind); void setSync(bool); void setRamp(bool); void setMatchKey(bool); void setAmount(float);
    void setBars(int bars);                       // overlap length; the meeting place stays if the songs are long enough
    void pickOne(bool b);                         // the next click on that lane marks a "one"
    void placeExit(double beatA);                 // the overlap starts at this beat of song a (dragging b); effect kinds: a is left there
    void placeEntry(double beatB);                // this beat of song b is heard there
    void endAt(double tick);                      // the overlap ends here (right edge)
    void startAt(double tick);                    // the overlap starts here, both songs stay where they are (left edge)
    double exitBeat() const, entryBeat() const;   // as heard now
    double overlapStart() const, overlapEnd() const;
    void audition(bool on); bool auditioning() const { return listening; }
    void accept(); void reject();
    void remove();                                // take an existing transition back ("Übergang entfernen")
    bool pending() const { return gest && !gest->done(); }   // a preview sits in the project
    bool valid() const { return ok; }
    int64_t clipA() const { return ua; } int64_t clipB() const { return ub; }

    // song grids
    bool analysing() const; void halveTempo(bool b); void doubleTempo(bool b);
    void setOne(bool b, double beat);             // this beat of song a (b = false) or b is a "one"
    void setTempoByHand(bool b, double bpm);

    // for tests
    juce::String status() const { return message; } void fit(); double tempoAfter() const { return tempo1; }
    juce::Rectangle<int> canvasArea() const; juce::Rectangle<int> laneArea(bool b) const; // waveform area of a lane, view coordinates
    float xOfTick(double tick) const; double tickOfX(float x) const; double tickOfBeat(bool b, double beat) const; double beatOfTick(bool b, double tick) const;
    const tk::Project& preview() const { return *shown; }

private:
    struct Canvas; struct Tile; struct Amount; struct Strip;
    struct Map { int64_t uid = 0; std::vector<std::pair<double, double>> pts; /* project tick, seconds in the song */ double sec(double tick) const, tick(double sec) const; };
    struct Job { std::string sample; std::atomic<float> progress { 0 }; std::atomic<bool> done { false }, stop { false }; tk::PSong result; std::thread thread; };
    void timerCallback() override;
    const tk::Project& base() const { return pending() ? gest->start() : s.p(); }
    void apply(tk::Project&); void previewRange(); void lost(); void placeTiles(); void correct(bool b, juce::Component*); void askTempo(bool b); void checkGrid(bool b);
    const tk::PSong* songFor(const tk::Project&, const tk::PClip&) const; std::vector<const tk::PClip*> stems(const tk::Project&, const tk::PClip&) const; void choose(); void rebuild(); void refreshControls(); void keepVisible(); void forget(); void finish(); void pin(); bool overlapping() const; bool member(const tk::PClip&, bool b) const;
    void analyse(); void editSong(bool b, const juce::String& label, const std::function<void(tk::Project&, const std::string&)>&);
    void outsideOfPreview(const std::function<void()>&); void stopListening(bool restoreTransport); void later(std::function<void(TransitionView&)>);
    const tk::PClip* find(const tk::Project&, int64_t uid) const; const tk::PSong* songOf(const tk::Project&, int64_t uid) const;
    Map mapOf(const tk::ProjectPtr&, const tk::PClip&, tk::Sequencer&) const; const Map* mapFor(int64_t uid) const; const Map* lane(bool b) const { return mapFor(b ? ub : ua); }
    std::vector<double> marks(bool b) const;

    int64_t ua = 0, ub = 0; bool ok = false;
    tk::mix::Spec sp;
    std::unique_ptr<Session::Gesture> gest, retired /* kept until it is safe to destroy */; tk::ProjectPtr shown; std::vector<int64_t> made; std::vector<Map> maps;
    bool quiet = false, applied = false, sticky = false, listening = false, wasPlaying = false, wasSong = false, oneA = false, oneB = false, needGrid = false /* somebody tried to drag without a grid at song a */; double wasTick = 0, v0 = 0, v1 = 1, tempo0 = 0, tempo1 = 0; /* project tempo before and at the end of the overlap */
    juce::String message; std::vector<std::unique_ptr<Job>> jobs;

    std::unique_ptr<Canvas> canvas; std::unique_ptr<Strip> strip; juce::Viewport tileView; std::vector<std::unique_ptr<Tile>> tiles; std::unique_ptr<Amount> amount;
    Btn bars4, bars8, bars16, bars32, listen, syncBtn, rampBtn, keyBtn, cancelBtn, okBtn, removeBtn;
    Btn checkA, checkB, tempoA, fixA, tempoB, fixB;
    juce::Rectangle<int> infoArea, hintArea;
};
} // namespace ui
