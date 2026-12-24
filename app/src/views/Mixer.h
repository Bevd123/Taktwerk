// Mixer: operations (MixerOps.cpp), effect pane (MixerPane.cpp) and strips (Mixer.cpp). Declared here so tests can drive them.
#pragma once
#include "../Kit.h"
#include <set>
namespace ui::mix {
constexpr int kMaxInserts = 64, kSlots = 8;
struct FxRef { int insert = -1, slot = -1; };
FxRef findFx(const tk::Project&, const std::string& fxId);
juce::String insertName(const tk::Project&, int);                       // "3 · Bass"
/* every function is one undo step (or none if it refuses) */
void select(Session&, int insert);
void toggleRoute(Session&, int from, int to);                           // refuses loops with a toast
bool putFx(Session&, int insert, int slot /* -1: first free */, const std::string& type, int preset = -1, bool open = true);
void openFx(Session&, int insert, int slot);
void moveSlot(Session&, int a, int slotA, int b, int slotB, bool copy);
void removeSlot(Session&, int insert, int slot); void togglePower(Session&, int insert, int slot); void loadPreset(Session&, int insert, int slot, int preset);
void copySlot(Session&, int insert, int slot); void pasteSlot(Session&, int insert, int slot); void copyChain(Session&, int insert); void pasteChain(Session&, int insert);
void addInsert(Session&); void removeInsert(Session&, int); void moveInsert(Session&, int insert, int dir);
void mute(Session&, int); void solo(Session&, int, bool only = false); void rename(Session&, int, const juce::String&); void setColour(Session&, int, const std::string&); void reset(Session&, int, bool all); void routeChannel(Session&, const std::string& channelId, int insert); void cycleSide(Session&, int insert); /* crossfader: none, A, B */
std::string onPath(int insert); std::string fxOnPath(int insert, const std::string& fxId);
/* menus */
juce::PopupMenu effectMenu(std::function<void(std::string type, int preset)>);   // by category; an entry inserts the default, its sub menu a preset
juce::PopupMenu stripMenu(Session&, int insert, std::function<void()> renameUi);
juce::PopupMenu slotMenu(Session&, int insert, int slot);
/* drag & drop on a strip (slot < 0) or an FX slot */
bool wantsDrop(const juce::var&, bool slotRow);
void drop(Session&, const juce::var&, int insert, int slot, bool copy);
/** |H| of the three insert EQ bands together, in dB */
double eqDb(float low, float mid, float high, double freq, double sampleRate = 48000);

/** pictures of small widgets, drawn once per look and display scale and shared by all strips */
class Stamps {
public:
    void draw(juce::Graphics&, int kind, int64_t look, uint32_t colour, int w, int h, const std::function<void(juce::Graphics&)>& paint, float opacity = 1);
    void clear() { images.clear(); }
private: std::map<std::tuple<int, int64_t, uint32_t, int, int, int>, juce::Image> images;
};
/** wide crossfader, path "xfade": centre detent, double click = centre, right click = automation */
class CrossFader : public juce::Component {
public:
    explicit CrossFader(Session&); void sync(); void paint(juce::Graphics&) override; juce::PopupMenu menu();
    void mouseDown(const juce::MouseEvent&) override; void mouseDrag(const juce::MouseEvent&) override; void mouseUp(const juce::MouseEvent&) override; void mouseDoubleClick(const juce::MouseEvent&) override; void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    float position() const { return shown; }
private:
    float travel() const; void put(float, Session::Gesture*);
    Session& s; float shown = .5f, drag = .5f, lastX = 0; bool automated = false; juce::String a, b; std::unique_ptr<Session::Gesture> g;
};
/** small flat button that paints itself; right click = alt */
class Tile : public juce::Component, public juce::SettableTooltipClient {
public:
    std::function<void()> click, alt; std::function<void(juce::Graphics&, juce::Rectangle<float>, bool over)> draw;
    Tile() { setRepaintsOnMouseActivity(true); }
    void paint(juce::Graphics& g) override { if (draw) draw(g, getLocalBounds().toFloat(), isMouseOver()); }
    void mouseDown(const juce::MouseEvent& e) override { auto f = e.mods.isPopupMenu() ? alt : click; if (f) f(); }
};

/** right hand side: FX slots, insert EQ, inputs and outputs of the selected insert */
class Pane : public juce::Component {
public:
    explicit Pane(Session&); ~Pane() override;
    void sync(bool force = false);                                       // after any change
    void frame(const std::set<std::string>& automated);
    /** live spectrum behind the EQ; dt in ms */
    void analyse(float dt); float spectrumDb(double hz) const;
    int slot = 0; void setSlot(int);
    int contentHeight() const { return height; }
    void paint(juce::Graphics&) override; void resized() override;
    struct Row; struct Eq; struct Chip; struct Out;
    juce::Component& row(int k); juce::Component& eqGraph();
private:
    void layout(); Session& s; int ins = 0, height = 400; juce::String sig;
    std::vector<std::unique_ptr<Row>> rows; std::unique_ptr<Eq> eq; std::vector<std::unique_ptr<Knob>> eqKnobs; std::vector<std::unique_ptr<Chip>> chips; std::vector<std::unique_ptr<Out>> outs; Btn menu, addOut;
};

class MixerView : public View {
public:
    explicit MixerView(Session&); ~MixerView() override;
    juce::Component* header() override; void resized() override; void paint(juce::Graphics&) override; void changed(uint32_t) override; void frame(double tick, bool playing) override; bool key(const juce::KeyPress&) override; void visibilityChanged() override;
    void dropPictures();                                                  // forget all cached drawings
    CrossFader& crossfader() { return *xfader; }
    struct XRow; struct Strip; struct Content; struct Scroller; struct Head;
    /* for tests */
    juce::Component& strip(int i); Pane& fxPane() { return *pane; } juce::Viewport& scroller(); int strips() const; float level(int insert) const; float held(int insert) const; bool clipped(int insert) const; void resetPeaks(); void renameUi(int insert); void reveal(int insert); void pan(const juce::MouseEvent&); void wheel(const juce::MouseWheelDetails&);
private:
    struct Meter { float l = 0, r = 0, pl = 0, pr = 0, max = 0; double hl = 0, hr = 0; bool clip = false; };
    void sync(); void rebuild(); void showVisible(); void layoutStrips();
    std::unique_ptr<Head> head; std::unique_ptr<Strip> master; std::unique_ptr<Content> content; std::unique_ptr<Scroller> scroll; std::unique_ptr<Pane> pane; juce::Viewport paneScroll; Stamps stamps; std::unique_ptr<CrossFader> xfader; std::vector<Meter> meters; std::set<std::string> automated;
    double lastFrame = 0; int lastSel = -1, panFrom = 0; bool panning = false; juce::Time panTime; bool showPane = false, showFader = false, narrow = false;
};
} // namespace ui::mix
