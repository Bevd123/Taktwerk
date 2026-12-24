// Look, controls and helpers shared by all views. Use these instead of own versions.
#pragma once
#include "Session.h"
namespace ui {
namespace col { const juce::Colour desk { 0xff1b191c }, well { 0xff141215 }, panel { 0xff2b282d }, panel2 { 0xff353137 }, btn { 0xff423d45 }, btnHi { 0xff514b55 }, line { 0xff1a181b }, line2 { 0xff4a444d }, ink { 0xffefe9e4 }, ink2 { 0xffb9b0b4 }, ink3 { 0xff8d8489 }, acc { 0xffff6f59 }, accInk { 0xff2a0d08 }, cool { 0xff9fd3d6 }, warn { 0xfff0c065 }, green { 0xff8fb573 }; }
juce::Colour hex(const std::string& s, juce::Colour fallback = juce::Colour(0xff6d666b));
juce::Font font(float size = 13.f, bool bold = false); juce::Font cond(float size = 12.f, bool bold = false);       // never below 12 (11 inside canvases)
void icon(juce::Graphics&, const char* name, juce::Rectangle<float>, juce::Colour);                                 // names: app/src/Icons.h
class Look : public juce::LookAndFeel_V4 {
public:
    Look(); ~Look() override; juce::Typeface::Ptr getTypefaceForFont(const juce::Font&) override; juce::Font getPopupMenuFont() override { return font(14); } juce::Font getTextButtonFont(juce::TextButton&, int) override { return font(13); } juce::Font getComboBoxFont(juce::ComboBox&) override { return font(13); } juce::Font getLabelFont(juce::Label& l) override { return l.getFont(); }
    void drawButtonBackground(juce::Graphics&, juce::Button&, const juce::Colour&, bool over, bool down) override; void drawComboBox(juce::Graphics&, int w, int h, bool, int, int, int, int, juce::ComboBox&) override; void positionComboBoxText(juce::ComboBox&, juce::Label&) override; void drawPopupMenuBackground(juce::Graphics&, int, int) override; void drawScrollbar(juce::Graphics&, juce::ScrollBar&, int, int, int, int, bool, int, int, bool, bool) override; int getDefaultScrollbarWidth() override { return 11; }
};
/** flat button with icon and/or text; tooltip doubles as accessible name */
class Btn : public juce::Button { public: Btn(const char* icon, const juce::String& text, const juce::String& tip, std::function<void()> click); void paintButton(juce::Graphics&, bool, bool) override; bool ghost = false; const char* ic; juce::Colour onColour = col::acc; int idealWidth() const; void setIcon(const char* i) { ic = i; repaint(); } };
class Led : public juce::Component, public juce::SettableTooltipClient { public: std::function<void()> click, alt; /* right click */ juce::Colour colour = col::green; void set(bool b) { if (b != on) { on = b; repaint(); } } void paint(juce::Graphics&) override; void mouseDown(const juce::MouseEvent&) override; private: bool on = false; };

/** base of all controls bound to a parameter path: drag (shift = fine), wheel, double click = default, right click menu, hint text, one undo step per drag */
class ParamControl : public juce::Component {
public:
    ParamControl(Session&, std::string path); void setPath(std::string); const std::string& path() const { return p; }
    /** call from View::changed / View::frame; repaints only if the shown value moved */
    void refresh(); void mouseDown(const juce::MouseEvent&) override; void mouseDrag(const juce::MouseEvent&) override; void mouseUp(const juce::MouseEvent&) override; void mouseDoubleClick(const juce::MouseEvent&) override; void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override; void mouseEnter(const juce::MouseEvent&) override; bool keyPressed(const juce::KeyPress&) override;
    std::function<void(juce::PopupMenu&)> extendMenu; juce::Colour colour = col::cool; float travel = 170;             // pixels for the full range
protected:
    Session& s; std::string p; tk::ParamDef def; bool valid = false, horizontal = false; float n = 0, v = 0; bool automated = false;   // n: normalised shown value
private: void write(float norm); void once(float value); void tell(); void menu(); std::unique_ptr<Session::Gesture> g; float dragN = 0; juce::Point<float> lastPos;
};
class Knob : public ParamControl { public: Knob(Session& s, std::string path, juce::String label = "\1"); /* "\1": name of the parameter, "": no label */ void paint(juce::Graphics&) override; juce::String label; };
class Fader : public ParamControl { public: Fader(Session& s, std::string path, bool horizontal = false); void paint(juce::Graphics&) override; };
/** letters in upper case: X11 reports ctrl+z as 'z', Windows as 'Z' */
inline juce::KeyPress upperKey(const juce::KeyPress& k) { const int c = k.getKeyCode(); return c >= 'a' && c <= 'z' ? juce::KeyPress(c - 32, k.getModifiers(), k.getTextCharacter()) : k; }
class Picker : public juce::ComboBox { public: Picker(Session&, std::string path); void refresh(); void mouseDown(const juce::MouseEvent&) override; private: Session& s; std::string p; };   // enum parameter; right click: automation
/** knob, picker or toggle, whatever fits the parameter; refresh through refreshControl() */
std::unique_ptr<juce::Component> makeControl(Session&, const std::string& path); void refreshControl(juce::Component&);
/** adds "Automation-Clip erstellen" and further standard entries */
void paramMenu(juce::PopupMenu&, Session&, const std::string& path);

struct Menu { juce::PopupMenu m; Menu& item(const juce::String& text, std::function<void()> f, bool enabled = true, bool ticked = false, const juce::String& key = {}); Menu& sep() { m.addSeparator(); return *this; } Menu& head(const juce::String& t) { m.addSectionHeader(t); return *this; } Menu& sub(const juce::String& t, juce::PopupMenu x) { m.addSubMenu(t, std::move(x)); return *this; } Menu& colours(std::function<void(std::string)>); void show(juce::Component* at = nullptr); };   // at = nullptr: mouse position
void ask(const juce::String& title, const juce::String& value, std::function<void(juce::String)> ok, const juce::String& note = {}); void sure(const juce::String& title, const juce::String& text, const juce::String& yes, std::function<void()> ok);
void drawWave(juce::Graphics&, const Peaks&, juce::Rectangle<float> area, double firstFrame, double framesPerPixel, float gain, juce::Colour);
juce::String position(const tk::Project&, double tick);                                                            // "5:2:1" bar:beat:step
const std::vector<std::pair<double, const char*>>& snapChoices();                                                     // ticks, German name

/** internal drag & drop: DragAndDropContainer description strings */
namespace dnd { juce::var make(const char* kind, const juce::String& id, int preset = -1); bool is(const juce::var&, const char* kind); juce::String id(const juce::var&); int preset(const juce::var&); }   // kinds: sample, instrument, effect, pattern, auto, channel, fxslot

/** one of the big areas (playlist, rack, piano roll, mixer, browser) */
class View : public juce::Component, public Session::Listener {
public:
    explicit View(Session& x) : s(x) { s.addListener(this); setWantsKeyboardFocus(true); } ~View() override { s.removeListener(this); }
    virtual juce::Component* header() { return nullptr; }                                                         // small controls shown in the title row
    virtual bool key(const juce::KeyPress&) { return false; }                                                     // called before global shortcuts; space, F-keys, ctrl+z/y/s/o/n are global
    virtual void frame(double tick, bool playing) {}                                                               // display refresh, only while visible
    void changed(uint32_t) override {}
protected: Session& s;
};
std::unique_ptr<View> makePlaylist(Session&), makeMixer(Session&), makeBrowser(Session&), makePianoRoll(Session&), makeRack(Session&);
/** content of a plug-in window; nullptr if the module does not exist */
std::unique_ptr<View> makePluginView(Session&, const PluginRef&);
} // namespace ui
