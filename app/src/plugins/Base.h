// Plug-in windows: what all of them share. A Ctx finds the channel or effect afresh on every use; Graph is a display with draggable handles.
#pragma once
#include "../Kit.h"

namespace ui::plug {
using Ids = std::vector<std::string>;
class Spectrum; struct History; class Scope;

class Ctx {
public:
    Ctx(Session&, const PluginRef&);
    Session& s; PluginRef ref; bool isCh = false; std::string type; const tk::ModuleDef* def = nullptr;

    const tk::PChannel* channel() const; const tk::PFx* fx() const;
    bool alive() const { return isCh ? channel() != nullptr : fx() != nullptr; }
    uint32_t what() const { return (isCh ? Channels : Mixer) | Params; }
    std::string path(const std::string& id) const;
    const tk::ParamDef& pd(const std::string& id) const;
    bool has(const std::string& id) const { return def && def->index(id) >= 0; }
    float val(const std::string& id) const;                                 // stored
    float get(const std::string& id) const;                                 // shown: follows automation
    float norm(const std::string& id) const { return pd(id).norm(get(id)); }
    bool on(const std::string& id) const { return get(id) > .5f; }
    int index(const std::string& id) const { return (int)std::lround(get(id)); }
    juce::String fmt(const std::string& id) const { return str(tk::ops::format(pd(id), get(id))); }
    /** clamps and rounds; writes only if the value changes, so that a click without movement leaves no undo step */
    void set(const std::string& id, float v, Session::Gesture* = nullptr);
    void setN(const std::string& id, float n, Session::Gesture* g = nullptr) { set(id, pd(id).denorm(juce::jlimit(0.f, 1.f, n)), g); }
    void one(const juce::String& label, const std::function<void(Session::Gesture&)>&);    // several values, one undo step

    /** channel.data / fx.data, parsed; cached until the text changes */
    const juce::var& data() const;
    juce::String text(const char* key) const { return data().getProperty(key, {}).toString(); }
    void editData(const juce::String& label, const std::function<void(juce::DynamicObject&)>&, Session::Gesture* = nullptr);
    /** change of the channel or effect itself inside an edit */
    void apply(const juce::String& label, const std::function<void(tk::Project&, tk::PChannel*, tk::PFx*)>&);

    void audition(float key, float vel = .8f);
    std::shared_ptr<int> token = std::make_shared<int>(0);                  // expires with the window: for late callbacks
private:
    mutable std::string cacheText; mutable juce::var cache; mutable bool cached = false;
    mutable int slotI = -1, slotS = -1;
};

/** fresh deep copy of a parsed JSON value */
juce::var copyOf(const juce::var&);
juce::PopupMenu handleMenu(Ctx&, const Ids&);

struct Handle {
    juce::Point<float> at; juce::Colour colour; Ids ids;
    std::function<void(float x, float y, Session::Gesture&)> move;
    juce::String label; bool xOnly = false, hidden = false; float radius = 5.5f;
};

/** a static display drawn from the parameters, with handles. Drag (shift = fine), wheel, double click, right click; one undo step per drag */
class Graph : public juce::Component, public juce::SettableTooltipClient {
public:
    Graph(Ctx&, int height, juce::String undoName);
    std::function<void(juce::Graphics&, float w, float h)> draw;
    std::function<std::vector<Handle>(float w, float h)> handles;
    std::function<void(Menu&, int handle, juce::Point<float>)> menu;
    std::function<void(int handle, int dir, juce::Point<float>, Session::Gesture&)> wheel;
    std::function<void(int handle, juce::Point<float>)> dbl;
    std::function<void(juce::Point<float>)> press;                          // left click beside all handles
    std::function<void(int handle)> picked;
    std::function<void()> released;
    std::function<bool(float dt)> live;                                     // once per refresh while the window is visible; true = redraw
    std::shared_ptr<Spectrum> spectrum; std::shared_ptr<History> history; std::shared_ptr<Scope> scope;   // what live feeds
    std::function<void(juce::Point<float>, Session::Gesture&)> paintDrag;   // drag beside all handles (drawbars, bars)
    std::function<bool(const juce::KeyPress&)> onKey;
    bool keyPressed(const juce::KeyPress& k) override { const bool used = onKey && onKey(k); if (used) repaint(); return used; }
    float reach = 16; bool anywhere = false;                                // anywhere: a press always grabs the nearest handle
    int hot = -1;
    int height;

    int pick(juce::Point<float>) const; std::vector<Handle> list() const;
    juce::PopupMenu menuAtPoint(juce::Point<float>);
    void paint(juce::Graphics&) override; void mouseDown(const juce::MouseEvent&) override; void mouseDrag(const juce::MouseEvent&) override; void mouseUp(const juce::MouseEvent&) override; void mouseMove(const juce::MouseEvent&) override; void mouseExit(const juce::MouseEvent&) override; void mouseDoubleClick(const juce::MouseEvent&) override; void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
private:
    void tell(const Ids&);
    Ctx& c; juce::String name; std::unique_ptr<Session::Gesture> g; int act = -1; bool painting = false; juce::Point<float> last, pos;
};

// drawing
void grid(juce::Graphics&, float w, float h, int nx, int ny);
void curve(juce::Graphics&, const std::vector<juce::Point<float>>&, juce::Colour, float fillTo = -1e9f, float width = 1.8f);
void fn(juce::Graphics&, float w, juce::Colour, const std::function<float(float x)>& y, float fillTo = -1e9f, float width = 1.8f, float step = 1.5f);
void label(juce::Graphics&, const juce::String&, float x, float y, juce::Colour, juce::Justification = juce::Justification::left, float size = 11.f);
void freqGrid(juce::Graphics&, float w, float h, bool labels = true);
void dbGrid(juce::Graphics&, float w, float h, float lo, float hi, float step, bool labels = true);
inline float fx(float f, float w) { return std::log(f / 20.f) / std::log(1000.f) * w; }
inline float xf(float x, float w) { return 20.f * std::pow(1000.f, juce::jlimit(0.f, 1.f, x / w)); }
inline float dy(float d, float h, float lo, float hi) { return h * (hi - d) / (hi - lo); }
inline float yd(float y, float h, float lo, float hi) { return hi - juce::jlimit(0.f, 1.f, y / h) * (hi - lo); }
inline float db(float g) { return 20.f * std::log10(std::max(g, 1e-6f)); }

/** a block of a plug-in window */
class Part : public juce::Component {
public:
    virtual int heightFor(int width) = 0;
    virtual void refresh() { repaint(); }
};

/** titled cell: title (or a title control) on the left, info and tools on the right, content below */
class Cell : public Part {
public:
    Cell(juce::String title, juce::Component* body /* owned */, int bodyHeight);
    std::function<juce::String()> info, titleFn;
    void addTool(std::unique_ptr<juce::Component>, int width); void setTitleControl(std::unique_ptr<juce::Component>, int width);
    juce::Component* content() { return body.get(); }
    int heightFor(int) override { return bodyH + (head() ? 26 : 8); }
    void paint(juce::Graphics&) override; void resized() override; void refresh() override;
private:
    bool head() const { return title.isNotEmpty() || titleControl || !tools.empty() || info || titleFn; }
    juce::String title; std::unique_ptr<juce::Component> body, titleControl; std::vector<std::pair<std::unique_ptr<juce::Component>, int>> tools; int bodyH, titleW = 0; juce::String shownInfo;
};

/** controls in a row (with an optional caption each): pickers, knobs, buttons, notes */
class Strip : public Part {
public:
    explicit Strip(Ctx& x) : c(x) {}
    Strip& control(const std::string& id, int width = 0);
    Strip& add(std::unique_ptr<juce::Component>, int width, int height = 26, std::function<void()> refresh = {});
    Strip& gap() { items.push_back({ nullptr, -1, 0, {} }); return *this; }
    int heightFor(int) override; void resized() override; void refresh() override;
private:
    struct Item { std::unique_ptr<juce::Component> c; int w, h; std::function<void()> refresh; };
    Ctx& c; std::vector<Item> items; int place(int width, bool apply);
};

/** a button that opens a menu built on demand; text() is re-read on refresh */
class Pick : public juce::Button {
public:
    Pick(std::function<juce::String()> text, std::function<void(Menu&)> fill);
    std::function<juce::String()> text; std::function<void(Menu&)> fill; bool accent = false;
    juce::PopupMenu build() const; void refresh() { setTitle(text()); repaint(); }
    void paintButton(juce::Graphics&, bool, bool) override; void clicked() override;
};
/** exclusive buttons for an enum parameter */
class Chips : public Part {
public:
    Chips(Ctx&, std::string id); std::function<void(int)> picked;
    void select(int);
    int heightFor(int width) override; void resized() override; void refresh() override;
private: Ctx& c; std::string id; juce::OwnedArray<juce::TextButton> b; int place(int width, bool apply);
};

/** the built-in samples of assets/samples/index.json */
struct Builtin { std::string id, name, cat; int bpm, bars; };
const std::vector<Builtin>& builtins();
juce::String sampleName(Ctx&, const std::string& id);
void sampleMenu(Menu&, Ctx&, const std::string& current, std::function<void(std::string)> pick);
/** makes a component a drop target for samples from the browser and for audio files */
class DropZone : public juce::Component, public juce::DragAndDropTarget, public juce::FileDragAndDropTarget {
public:
    explicit DropZone(Ctx& x) : c(x) { setInterceptsMouseClicks(false, true); }
    std::function<void(std::string)> dropped;
    bool isInterestedInDragSource(const SourceDetails& d) override { return dnd::is(d.description, "sample"); }
    void itemDropped(const SourceDetails& d) override { over = false; repaint(); if (dropped) dropped(utf8(dnd::id(d.description))); }
    void itemDragEnter(const SourceDetails&) override { over = true; repaint(); } void itemDragExit(const SourceDetails&) override { over = false; repaint(); }
    bool isInterestedInFileDrag(const juce::StringArray& f) override { return f.size() > 0 && juce::String("wav;aif;aiff;flac;ogg;mp3;m4a").containsIgnoreCase(juce::File(f[0]).getFileExtension().substring(1)); }
    void filesDropped(const juce::StringArray& f, int, int) override { over = false; repaint(); const auto id = c.s.importAudio(juce::File(f[0])); if (!id.empty() && dropped) dropped(id); }
    void fileDragEnter(const juce::StringArray&, int, int) override { over = true; repaint(); } void fileDragExit(const juce::StringArray&) override { over = false; repaint(); }
    void paintOverChildren(juce::Graphics& g) override { if (over) { g.setColour(col::acc); g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(1), 5, 2); } }
    void resized() override { for (auto* k : getChildren()) k->setBounds(getLocalBounds()); }
private: Ctx& c; bool over = false;
};

/** what a dedicated view adds to the generic frame */
struct Layout {
    std::vector<std::vector<std::unique_ptr<Part>>> rows;                   // parts of a row share the width
    std::vector<int> weights;                                               // unused parts: equal
    Ids covered;                                                            // parameters that need no knob in the groups
    int width = 480; juce::Colour colour = col::cool;
    template <class... T> void row(std::unique_ptr<T>... p) { std::vector<std::unique_ptr<Part>> r; (r.push_back(std::move(p)), ...); rows.push_back(std::move(r)); }
};
void instrumentView(Ctx&, Layout&); void sampleView(Ctx&, Layout&); void effectView(Ctx&, Layout&); void dynamicsView(Ctx&, Layout&);

// shared graphics (Shared.cpp)
std::unique_ptr<Cell> adsrCell(Ctx&, std::function<Ids()> ids /* a d s r; s and r may be "" */, juce::Colour, juce::String title = juce::String::fromUTF8("Hüllkurve"), int height = 96);
inline std::unique_ptr<Cell> adsrCell(Ctx& c, Ids ids, juce::Colour col, juce::String title = juce::String::fromUTF8("Hüllkurve"), int height = 96) { return adsrCell(c, std::function<Ids()>([ids] { return ids; }), col, title, height); }
std::unique_ptr<Cell> filterCell(Ctx&, int height = 96, int fixedType = -1);
std::unique_ptr<Cell> lfoCell(Ctx&, juce::Colour, int height = 60);
/** magnitude of the voice filter of the instruments, dB */
float voiceFilterDb(int type, float cut, float res, float f);
/** single cycle of an oscillator wave (voice.js) */
float waveShape(int w, float x);
/** waveform of a sample between a..b, optionally mirrored */
bool sampleWave(juce::Graphics&, Ctx&, const std::string& id, juce::Rectangle<float>, juce::Colour, bool reversed = false, float a = 0, float b = 1);
} // namespace ui::plug
