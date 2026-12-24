// Piano roll: note editor with event lane, tools, chord stamps, scales and note tools (port of js/views/pianoroll.js).
// PianoRoll.cpp: view, toolbar, commands, keys, playback · PianoRollPaint.cpp: drawing · PianoRollMouse.cpp: gestures · PianoRollPanels.cpp: menus, dialogs, tool panel
#pragma once
#include <array>
#include <bitset>
#include <unordered_set>
#include "../Kit.h"
#include "../logic/NoteTools.h"
#include "../logic/Theory.h"

namespace ui {
/** horizontal value slider used by the tool panel and the note properties dialog */
class ValueBar : public juce::Component {
public:
    ValueBar(double lo, double hi, double def, double step, double value);
    std::function<void(double)> onChange; double get() const { return v; } void set(double);
    void paint(juce::Graphics&) override; void mouseDown(const juce::MouseEvent&) override; void mouseDrag(const juce::MouseEvent&) override; void mouseDoubleClick(const juce::MouseEvent&) override; void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
private:
    double lo, hi, def, step, v;
};

class PianoRoll final : public View {
public:
    enum Tool { Draw, Paint, Erase, Mute, Slice, Select, Zoom, Listen, kTools };
    enum LaneProp { LaneVel, LanePan, LaneFine };
    /** editor state, survives pattern and channel changes. sx/sy are scroll offsets in pixels */
    struct EditorState {
        double zx = .9, zy = 17, sx = 0, sy = 0, lane = 96; int prop = LaneVel; int tool = Draw; double snap = 24 /* -1 = bar */, len = 48; float vel = .8f, pan = 0;
        bool ghost = true, labels = true; int root = 0; std::string scale; bool lock = false; std::string chord; int inv = 0; bool slide = false;
        bool hasTime = false; double ta = 0, tb = 0; std::unordered_set<int64_t> sel; std::map<std::string, std::map<std::string, double>> opts;
    } v;

    explicit PianoRoll(Session&); ~PianoRoll() override;
    juce::Component* header() override; bool key(const juce::KeyPress&) override; bool keyPressed(const juce::KeyPress&) override; void frame(double tick, bool playing) override; void changed(uint32_t) override;
    void resized() override; void paint(juce::Graphics&) override; void visibilityChanged() override;

    /* geometry, in coordinates of canvas() */
    float X(double t) const { return (float)(kw + t * v.zx - v.sx); }
    float Y(int k) const { return (float)(kRuler + (127 - k) * v.zy - v.sy); }
    double tAt(double x) const { return (x - kw + v.sx) / v.zx; }
    int kAt(double y) const { return juce::jlimit(0, 127, 127 - (int)std::floor((y - kRuler + v.sy) / v.zy)); }
    juce::Component& canvas(); juce::Component& minimap(); juce::Component& overlay(); juce::Component& playhead();
    int keyWidth() const { return kw; } float gridBottom() const; double laneHeight() const; int rightEdge() const;                  // x of the vertical scrollbar
    static constexpr int kRuler = 24, kSplit = 7, kScroll = 11;

    /* commands (also used by menus, shortcuts and tests) */
    void setTool(int); void syncBar(); void redraw(); void bound(); void centre(bool force); void fit(bool all); void zoomAt(float x, float y, double fx, double fy);
    void selectAll(); void selectNone(); void invertSelection(); bool copy(); void cut(); void paste(); void duplicate(); void remove(); void toggleMute(); void toggleSlide();
    bool nudge(double dt, int dk); bool resizeSel(double dd); bool level(float d); void snapToScale(); void quick(const std::string& id);
    void openTool(const std::string& id); void closeTool(bool apply); bool toolOpen() const { return panel != nullptr; } void setToolValue(const std::string& id, double value);
    void openProps(int64_t uid); void closeProps(int result /* 0 cancel, 1 ok, 2 delete */); bool propsOpen() const { return props != nullptr; } juce::Component* propsDialog();
    static const std::vector<std::string>& toolIds();

    const std::vector<tk::PNote>& notes() const; const tk::PNote* note(int64_t uid) const; std::vector<tk::PNote> selected() const; std::vector<tk::PNote> target() const;
    double patLen() const; double bar() const { return s.p().barTicks(); } double snapTicks() const { return v.snap < 0 ? bar() : v.snap; }
    std::optional<double> headTick() const { return head; }
    const std::bitset<128>& litKeys() const { return lit; }

private:
    struct Canvas; struct Mini; struct Overlay; struct Head; struct Header; struct ToolPanel; struct Props; struct Op;
    struct Pt { float x = 0, y = 0; double t = 0; int k = 0; bool alt = false, shift = false, ctrl = false; };
    enum class Zone { Corner, Ruler, Keys, Grid, Split, LaneHead, Lane, VScroll };

    bool ok() const { return s.curPattern() >= 0 && s.curChannel() >= 0; }
    std::string channelId() const; std::string patternId() const; const std::vector<int>* scaleSteps() const;
    juce::Colour channelColour() const;
    using ListFn = std::function<void(std::vector<tk::PNote>&)>;
    static std::function<void(tk::Project&)> inList(std::string pattern, std::string channel, ListFn);
    void change(const juce::String& label, const ListFn&);
    void commitPreview() { if (panel) closeTool(true); }                                  // before any other edit of the roll: the preview becomes its own undo step
    std::unique_ptr<Session::Gesture> gesture(const juce::String& label) { commitPreview(); return s.gesture(label); }
    bool edit(Session::Gesture&, const std::string& pattern, const std::string& channel, const ListFn&);   // add() only if the notes really change
    static bool same(std::vector<tk::PNote>, std::vector<tk::PNote>);                       // same notes, whatever their order
    bool unchanged(const tk::Project& since, const std::string& pattern, const std::string& channel) const;
    void transform(const juce::String& label, const std::function<std::vector<tk::PNote>(const std::vector<tk::PNote>&)>&);
    double maxT() const; void sync(); void layoutBar(); void updateHead();
    void reveal(const std::vector<tk::PNote>&); void selInfo() ; void seek(double t);
    juce::String describe(const tk::PNote&) const;

    // drawing
    void paintCanvas(juce::Graphics&); void paintMini(juce::Graphics&); void paintOverlay(juce::Graphics&);
    void paintGrid(juce::Graphics&); void paintNotes(juce::Graphics&); void paintRuler(juce::Graphics&); void paintKeys(juce::Graphics&); void paintLane(juce::Graphics&); void gridLines(juce::Graphics&, float y0, float y1);
    juce::Colour ramp(juce::Colour, float) const; float laneNorm(const tk::PNote&) const;

    // pointer
    Zone zone(juce::Point<float>) const; Pt point(const juce::MouseEvent&) const; const tk::PNote* hit(float x, float y) const; bool onEdge(const tk::PNote&, float x) const;
    void down(const juce::MouseEvent&); void drag(const juce::MouseEvent&); void up(const juce::MouseEvent&); void hover(const juce::MouseEvent&); void leave(); void dbl(const juce::MouseEvent&); void wheel(const juce::MouseEvent&, const juce::MouseWheelDetails&);
    void miniDown(const juce::MouseEvent&); void miniDrag(const juce::MouseEvent&); void cancelDrag(); void autoScroll();
    std::unique_ptr<Op> opGrid(const Pt&, const juce::MouseEvent&); std::unique_ptr<Op> opMove(const Pt&, const std::unordered_set<int64_t>&, int64_t grab, std::unique_ptr<Session::Gesture>, bool fresh, std::vector<tk::PNote> clones = {});
    std::unique_ptr<Op> opSize(const Pt&, const std::unordered_set<int64_t>&, int64_t grab, std::unique_ptr<Session::Gesture>, bool fresh = false); std::unique_ptr<Op> opAdd(const Pt&, bool resize);
    std::unique_ptr<Op> opPaint(const Pt&); std::unique_ptr<Op> opErase(const Pt&); std::unique_ptr<Op> opMute(const Pt&); std::unique_ptr<Op> opSlice(const Pt&); std::unique_ptr<Op> opMarquee(const Pt&, bool add, bool zoomRect);
    std::unique_ptr<Op> opPan(); std::unique_ptr<Op> opListen(const Pt&); std::unique_ptr<Op> opRuler(const Pt&); std::unique_ptr<Op> opTime(const Pt&); std::unique_ptr<Op> opLength(const Pt&); std::unique_ptr<Op> opKeys(const Pt&); std::unique_ptr<Op> opSplit(); std::unique_ptr<Op> opLane(const Pt&, bool straight); std::unique_ptr<Op> opVScroll(const Pt&);
    std::vector<tk::PNote> make(double t, int k, double d) const; int lockKey(int k) const; double snapped(double t, bool alt) const;

    // audition
    void play(const std::vector<int>&, float vel); void stopAudition(); void blip(const std::vector<int>&, float vel = -1);

    // menus
    void mainMenu(juce::Component*); void noteMenu(int64_t uid); void keyMenu(int k); void chordMenu(juce::Component*); void scaleMenu(juce::Component*); void propMenu();
    juce::PopupMenu toolMenu(bool generators); juce::PopupMenu quickMenu(); juce::PopupMenu editMenu();

    // children
    std::unique_ptr<Canvas> cv; std::unique_ptr<Mini> mini; std::unique_ptr<Overlay> over; std::unique_ptr<Head> headLine; std::unique_ptr<Header> hdr; std::unique_ptr<ToolPanel> panel; std::unique_ptr<Props> props;
    Btn menuBtn, chordBtn, scaleBtn, slideBtn, ghostBtn, zoomOut, zoomIn, fitBtn, propBtn; std::vector<std::unique_ptr<Btn>> tools; juce::ComboBox snapBox;
    int barHeight = 34; std::vector<juce::Rectangle<int>> separators; juce::Point<int> magnetAt;

    int kw = 62; bool placed = false; std::string shown; std::optional<double> head; std::bitset<128> lit, held; int hoverKey = -1;
    std::unique_ptr<Op> op; juce::Point<float> downPos, lastPos; bool moved = false; Pt lastPt; int64_t lastAdded = 0; juce::uint32 lastAddedAt = 0;
    std::optional<juce::Rectangle<float>> mark; std::optional<juce::Line<float>> line; bool dashed = false;
    std::vector<int> audKeys; std::string audChannel;
    struct Tick : juce::Timer { std::function<void()> f; void timerCallback() override { if (f) f(); } } blipTimer, scrollTimer;
    struct Clip { std::vector<tk::PNote> notes; double a = 0, span = 0; std::string src; int n = 0; } clip;
    struct MiniDrag { int part = 0; double s = 1, gw = 1, t0 = 0, t1 = 0, m = 0; } md;
    std::map<int, juce::GlyphArrangement> keyGlyphs; std::array<juce::RectangleList<float>, 12> fills; juce::RectangleList<float> shineList, shadeList, gripList;
};
} // namespace ui
