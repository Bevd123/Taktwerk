// The playlist (song arrangement): toolbar, clip source picker, canvas with tracks, clips and curves, playhead.
#pragma once
#include <list>
#include <optional>
#include <unordered_map>
#include "Kit.h"
#include "logic/ClipTools.h"

namespace ui {
class PlaylistView final : public View, public juce::DragAndDropTarget, public juce::FileDragAndDropTarget {
public:
    enum Tool { Draw, Paint, Delete, Mute, Slip, Slice, Select, Zoom, Play };
    static constexpr int kBar = 32, kOv = 18, kLoop = 15, kBars = 20, kTop = kOv + kLoop + kBars, kHead = 15, kRow = 46, kScroll = 11;
    explicit PlaylistView(Session&); ~PlaylistView() override;

    void paint(juce::Graphics&) override; void resized() override; void changed(uint32_t) override; void frame(double tick, bool playing) override; bool key(const juce::KeyPress&) override; bool keyPressed(const juce::KeyPress& k) override { return key(k); }
    juce::Component* header() override;
    bool isInterestedInDragSource(const SourceDetails&) override; void itemDragEnter(const SourceDetails& d) override { itemDragMove(d); } void itemDragMove(const SourceDetails&) override; void itemDragExit(const SourceDetails&) override; void itemDropped(const SourceDetails&) override;
    bool isInterestedInFileDrag(const juce::StringArray&) override; void fileDragMove(const juce::StringArray&, int x, int y) override; void fileDragExit(const juce::StringArray&) override; void filesDropped(const juce::StringArray&, int x, int y) override;

    // view state
    Tool tool = Draw; bool stretchMode = false; double vx = 0, vy = 0, px = .125; float zy = 1; int curTrack = 0, tab = 0; std::set<int> tall;
    ct::Ids selection;
    void setTool(Tool); void zoomAt(double factor, float x); void fit(bool selectedOnly = false); void toggleTall(int track);

    // geometry in this component's coordinates (used by the tests too)
    juce::Point<float> at(double tick, double track) const;                            // track 1.5 = middle of the second row
    juce::Rectangle<float> clipRect(int64_t uid) const; juce::Point<float> pointPos(int64_t clip, int point) const;
    juce::Component& canvasComponent();

    // commands
    void selectAll(); void removeSelected(); void copy(); void cut(); void paste(std::optional<double> at = {}); void duplicate(); void nudge(double dt, int dTrack);
    void muteSelected(); void uniqueSelected(); void splitSelected(double tick); void loopSelection(); void crossfadeSelected(); void mergeSelected(); void makeTransition(ct::Pair, ct::Transition);
    void openClip(int64_t uid); void placeAt(int track, double tick); void createAutomation(const std::string& path, int track, double tick, double len = 0);
    void addMarker(double tick, const juce::String& name);
    void curveCommand(const std::string& autoId, const juce::String& label, const std::function<void(tk::PAuto&)>&);
    void showShapes(const std::string& autoId, int64_t clip); void showScale(const std::string& autoId); void showProperties(int64_t clip); void closePanel(); juce::Component* panel() const;
    void dropFiles(const juce::Array<juce::File>&, int track, double tick);
    void setSource(tk::PClip::Type, const std::string& id);

    // context menus
    Menu clipMenu(int64_t uid, std::optional<double> tick); Menu trackMenu(int track); Menu rulerMenu(double tick); Menu gridMenu(int track, double tick); Menu markerMenu(int marker);
    Menu pointMenu(int64_t clip, int point); Menu sourceMenu(tk::PClip::Type, const std::string& id); Menu mainMenu(); Menu curveMenu(const std::string& autoId, int64_t clip);

private:
    struct Canvas; struct Over; struct Head; struct Sources; struct Panel; struct Props; struct Shapes; struct Scale;
    struct Ghost { int track; double t, d; juce::Colour colour; juce::String name; };
    struct Act { std::function<void(juce::Point<float>, juce::ModifierKeys)> move; std::function<void(juce::ModifierKeys, bool moved)> end; std::function<void()> cancel; bool scroll = false, moved = false; };
    struct Hit { enum Zone { None, Over, Corner, Loop, Ruler, Head, Add, VBar, Grid } zone = None; enum Part { Body, Left, Right, MenuBtn, Point, Mid, Curve, FadeIn, FadeOut, Gain, Fade, Size, Led, Name } part = Body; int track = -1, index = -1, marker = -1; double t = 0; int64_t clip = 0, other = 0; };

    // geometry (canvas coordinates)
    void layout(); void clampView(); float X(double t) const { return (float)(headW + (t - vx) * px); } double T(float x) const { return vx + (x - headW) / px; } float Y(int i) const { return (float)(kTop + rows[(size_t)std::clamp(i, 0, (int)rows.size() - 1)] - vy); }
    int rowH(int i) const { return rows[(size_t)i + 1] - rows[(size_t)i]; } int trackAt(float y) const; juce::Rectangle<float> rectOf(const tk::PClip&) const; std::pair<float, float> autoY(juce::Rectangle<float>) const;
    double lineSnap() const; double grid(juce::ModifierKeys) const; double pointGrid(juce::ModifierKeys) const; double endTick() const;

    // drawing
    struct PatInfo { uint64_t gen = 0, hash = 0; double len = 0; struct N { double t, d; float y, h; bool mute; }; std::vector<N> notes; };
    const PatInfo& patInfo(int pattern);
    void paintCanvas(juce::Graphics&); void paintClip(juce::Graphics&, const tk::PClip&, bool quiet, float scale); void drawClip(juce::Graphics&, const tk::PClip&, bool quiet, float scale); void paintAudio(juce::Graphics&, const tk::PClip&, juce::Rectangle<float> body, juce::Colour line, float alpha, float scale);
    void paintPattern(juce::Graphics&, const tk::PClip&, juce::Rectangle<float> body, juce::Colour line, float scale); void paintAuto(juce::Graphics&, const tk::PClip&, juce::Rectangle<float> clip, juce::Colour fill, juce::Colour line, juce::Colour body, float alpha);
    void paintOverlaps(juce::Graphics&); void paintHeads(juce::Graphics&, int i0, int i1, float scale); void paintTop(juce::Graphics&, float scale); void paintOver(juce::Graphics&);
    void text(juce::Graphics&, const juce::String&, float x, float y, float maxW, float size, juce::Colour, float scale, bool bold = false);
    juce::Image& cached(const juce::String& key, int w, int h, const std::function<void(juce::Graphics&)>& draw);
    juce::Colour colourOf(const tk::PClip&) const; juce::String nameOf(tk::PClip::Type, int ref, const std::string& sample) const; juce::String nameOf(const tk::PClip& c) const { return nameOf(c.type, c.ref, c.sample); }

    // mouse
    Hit hit(juce::Point<float>) const; void down(const juce::MouseEvent&); void drag(const juce::MouseEvent&); void up(const juce::MouseEvent&); void hover(const juce::MouseEvent&); void doubleClick(const juce::MouseEvent&); void wheel(const juce::MouseEvent&, const juce::MouseWheelDetails&);
    std::optional<Act> begin(juce::Point<float>, juce::ModifierKeys); std::optional<Act> rightDown(juce::Point<float>, juce::ModifierKeys);
    Act moveAct(juce::Point<float>, int64_t lead, std::shared_ptr<Session::Gesture>, std::vector<tk::PClip> added, bool keepUnmoved);
    Act edgeAct(juce::Point<float>, int64_t clip, bool left, juce::ModifierKeys); Act fadeAct(int64_t clip, bool in); Act gainAct(juce::Point<float>, int64_t clip);
    Act pointAct(int64_t clip, int point, std::shared_ptr<Session::Gesture>, std::optional<tk::PAutoPoint> added); Act bendAct(int64_t clip, int seg, juce::Point<float> from);
    Act paintAct(const Hit&, juce::ModifierKeys); Act eraseAct(const Hit&); Act muteAct(const Hit&); Act marqueeAct(juce::Point<float>, bool add, bool zoom); Act sliceAct(const Hit&, juce::ModifierKeys); Act panAct(juce::Point<float>);
    Act loopAct(const Hit&, juce::Point<float>); Act headAct(const Hit&, juce::Point<float>); Act slipAct(juce::Point<float>, int64_t clip);
    void stopAct(juce::ModifierKeys, bool ok);

    // helpers
    void seek(double tick); void soloTrack(int); void renameTrack(int); void renameSource(tk::PClip::Type, const std::string& id); void pointValue(int64_t clip, int point); void select(ct::Ids); void change(const juce::String& label, uint32_t what, const std::function<void(tk::Project&)>&);
    tk::PClip sourceClip(const tk::Project&, int track, double t) const; void targets(juce::PopupMenu&, const std::function<void(std::string)>&); std::string sourceId(const tk::PClip&) const; std::optional<Ghost> dropInfo(const juce::var&) const; std::pair<int, double> dropPlace(juce::Point<int>) const; void updateHead(double tick); void syncBar(); void syncLoop(); void repaintCanvas(); juce::String lengthText(double) const; juce::String autoText(int autoIndex, double v) const;
    bool fadeHandles(const tk::PClip&, juce::Rectangle<float>) const; float gainY(const tk::PClip&, juce::Rectangle<float> body) const;

    std::unique_ptr<Canvas> canvas; std::unique_ptr<Over> over; std::unique_ptr<Head> head, ovTick; std::unique_ptr<Sources> sources; std::unique_ptr<Panel> pane; std::unique_ptr<juce::Component> chip;
    std::vector<std::unique_ptr<Btn>> toolBtns; std::unique_ptr<Btn> pickBtn, stretchBtn, followBtn, outBtn, inBtn, fitBtn, menuBtn; juce::ComboBox snapBox; std::unique_ptr<juce::FileChooser> chooser;
    std::vector<int> rows { 0 }; int headW = 118; bool narrow = false, pickerOpen = true, pickerForced = false, sized = false;

    std::optional<Act> act; juce::Point<float> actFrom, lastPos; juce::ModifierKeys lastMods;
    Hit hot; std::optional<Ghost> ghost, dropGhost; std::optional<juce::Rectangle<float>> marquee; struct Cut { double t; int a, b; }; std::optional<Cut> cutLine; juce::Rectangle<int> overDirty;
    bool freshClick = false; Hit lastClick; std::vector<std::pair<tk::PClip, std::string>> clipboard; std::optional<double> pastePos, pasteAt;

    uint64_t gen = 1; std::map<std::string, PatInfo> infos; std::unordered_map<juce::String, juce::Image> images; size_t imagePixels = 0; std::unordered_map<uint64_t, juce::Image> composed; size_t composedPixels = 0;
    double lastTempo = 0; bool prevFresh = false; std::string lastSource; juce::String shownPos;
};
} // namespace ui
