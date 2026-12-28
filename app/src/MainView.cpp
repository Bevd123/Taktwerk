#include "vst/Ui.h"
#include "MainView.h"
#include "views/BrowserSongs.h"
#include "views/PlaylistParts.h"
#include "views/SampleEditor.h"
#include "views/Transition.h"
#include <thread>
namespace ui {
struct Tab { const char *id, *name, *icon, *key; };
static const Tab kTop[] = { { "playlist", "Playlist", "playlist", "F5" }, { "pianoroll", "Piano Roll", "piano", "F7" } }, kBottom[] = { { "rack", "Channel Rack", "rack", "F6" }, { "mixer", "Mixer", "mixer", "F9" } };
struct MainView::Pane : juce::Component {
    MainView& m; std::vector<Tab> tabs; std::vector<std::unique_ptr<View>> views; std::vector<std::unique_ptr<Btn>> buttons; Btn max { "max", "", "Bereich vergrößern"_u, [this] { m.full = m.full == this ? nullptr : this; m.resized(); } }; int cur = 0;
    Pane(MainView& x, std::initializer_list<std::pair<Tab, std::unique_ptr<View>>*> l) : m(x) { for (auto* q : l) { const int i = (int)tabs.size(); tabs.push_back(q->first); views.push_back(std::move(q->second)); buttons.push_back(std::make_unique<Btn>(q->first.icon, q->first.name, juce::String(q->first.name) + " (" + q->first.key + ")", [this, i] { show(i); })); buttons.back()->ghost = true; buttons.back()->onColour = col::btnHi; addAndMakeVisible(*buttons.back()); addChildComponent(*views.back()); if (auto* h = views.back()->header()) addChildComponent(h); } max.ghost = true; addAndMakeVisible(max); show(0); }
    void show(int i) { cur = i; for (size_t k = 0; k < views.size(); k++) { views[k]->setVisible((int)k == i); if (auto* h = views[k]->header()) h->setVisible((int)k == i); buttons[k]->setToggleState((int)k == i, juce::dontSendNotification); } resized(); views[(size_t)i]->changed(~0u); if (isShowing()) views[(size_t)i]->grabKeyboardFocus(); }
    void resized() override { auto r = getLocalBounds(); auto t = r.removeFromTop(28).reduced(3, 2); max.setBounds(t.removeFromRight(24)); for (auto& b : buttons) { b->setBounds(t.removeFromLeft(b->idealWidth())); t.removeFromLeft(2); } t.removeFromLeft(8); for (size_t k = 0; k < views.size(); k++) { views[k]->setBounds(r); if (auto* h = views[k]->header()) h->setBounds(t); } }
    void paint(juce::Graphics& g) override { g.fillAll(col::panel); g.setColour(col::panel2); g.fillRect(0, 0, getWidth(), 28); }
};
struct MainView::Divider : juce::Component { bool vertical; std::function<void(int)> f; Divider(bool v, std::function<void(int)> x) : vertical(v), f(std::move(x)) { setMouseCursor(v ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::UpDownResizeCursor); } void mouseDrag(const juce::MouseEvent& e) override { const auto p = e.getEventRelativeTo(getParentComponent()).getPosition(); f(vertical ? p.x : p.y); } };
struct MainView::Float : juce::Component {
    MainView& m; PluginRef ref; std::string type; std::unique_ptr<View> v; Btn close; juce::ComponentDragger d; juce::String title;
    Float(MainView& x, PluginRef r, std::unique_ptr<View> c) : m(x), ref(std::move(r)), v(std::move(c)), close("close", "", "Schließen"_u, [this] { juce::MessageManager::callAsync([p = juce::Component::SafePointer<Float>(this)] { if (p) std::erase_if(p->m.floats, [&](auto& f) { return f.get() == p.getComponent(); }); }); }) { close.ghost = true; addAndMakeVisible(close); addAndMakeVisible(*v); if (auto* h = v->header()) addAndMakeVisible(h); setSize(v->getWidth(), v->getHeight() + 28); setWantsKeyboardFocus(true); addMouseListener(this, true); }
    void resized() override { auto r = getLocalBounds(); auto t = r.removeFromTop(28); close.setBounds(t.removeFromRight(26).reduced(2)); if (auto* h = v->header()) h->setBounds(t.withTrimmedLeft(std::min(170, t.getWidth() / 3)).reduced(0, 2)); v->setBounds(r); }
    void childBoundsChanged(juce::Component* c) override { if (c == v.get() && (v->getWidth() != getWidth() || v->getHeight() != getHeight() - 28)) setSize(v->getWidth(), v->getHeight() + 28); }
    void paint(juce::Graphics& g) override { g.fillAll(col::panel); g.setColour(col::panel2); g.fillRect(0, 0, getWidth(), 28); g.setColour(col::ink); g.setFont(font(13, true)); g.drawText(v->getName(), 10, 0, std::min(160, getWidth() / 3 - 10), 28, juce::Justification::centredLeft, true); }
    void paintOverChildren(juce::Graphics& g) override { g.setColour(col::line); g.drawRect(getLocalBounds()); }
    void mouseDown(const juce::MouseEvent& e) override { toFront(false); if (e.eventComponent == this && e.y < 28) d.startDraggingComponent(this, e); } void mouseDrag(const juce::MouseEvent& e) override { if (e.eventComponent == this && e.mouseDownPosition.y < 28) { d.dragComponent(this, e, nullptr); setTopLeftPosition(juce::jlimit(60 - getWidth(), std::max(0, m.getWidth() - 60), getX()), juce::jlimit(44, std::max(44, m.getHeight() - 28), getY())); } }
};
/** level of the armed input; red top: it clipped (click to reset) */
struct InputMeter : juce::Component, juce::SettableTooltipClient {
    Recorder& r; float level = 0; bool clipped = false;
    explicit InputMeter(Recorder& x) : r(x) { setTooltip("Eingangspegel. Rot: übersteuert, Klick setzt zurück"_u); }
    void frame() { if (!isVisible()) return; const float v = std::max(r.takeInputPeak(), level * .85f); if (std::abs(v - level) > .003f || r.clipped() != clipped) { level = v; clipped = r.clipped(); repaint(); } }
    void paint(juce::Graphics& g) override {
        auto b = getLocalBounds().toFloat(); g.setColour(col::well); g.fillRoundedRectangle(b, 2); const auto top = b.removeFromTop(6).reduced(2, 1); g.setColour(clipped ? juce::Colour(0xffff3b30) : col::line2); g.fillRect(top);
        const float n = juce::jlimit(0.f, 1.f, 1 + juce::Decibels::gainToDecibels(level, -60.f) / 60); b = b.reduced(2, 1); g.setColour(level > .7f ? col::warn : col::green); g.fillRect(b.removeFromBottom(b.getHeight() * n));
    }
    void mouseDown(const juce::MouseEvent&) override { r.clearClip(); }
};
struct MainView::Bar : juce::Component {
    MainView& m; Session& s; std::vector<std::unique_ptr<Btn>> own; Btn *play, *song, *rec = nullptr; juce::Label tempo, pos, time; InputMeter meter; Btn* recMenu = nullptr; juce::ComboBox pat; Knob vol; juce::String hintText; juce::uint32 hintUntil = 0; double load = 0;
    Btn* add(const char* ic, const juce::String& t, const juce::String& tip, std::function<void()> f) { own.push_back(std::make_unique<Btn>(ic, t, tip, std::move(f))); addAndMakeVisible(*own.back()); return own.back().get(); }
    std::vector<std::pair<juce::Component*, int>> order;
    explicit Bar(MainView& x) : m(x), s(x.s), meter(*x.rec), vol(x.s, "mx/0/vol", "") {
        auto put = [&](juce::Component* c, int w) { order.push_back({ c, w }); }; auto* menu = add("menu", "", "Datei", [] {}); menu->onClick = [this, menu] { m.fileMenu(menu); }; put(menu, 34); song = add(nullptr, "Pat", "Pattern oder Song abspielen (L)", [this] { s.setSong(!s.ui.song); }); put(song, 52); play = add("play", "", "Start / Stopp (Leertaste)", [this] { s.toggle(); }); put(play, 40); put(add("stop", "", "Stopp, zum Anfang", [this] { s.stop(); s.seek(0); }), 34);
        rec = add("rec", "", "Aufnahme (R)", [this] { m.rec->toggle(); }); rec->onColour = juce::Colour(0xffd9362b); put(rec, 36); recMenu = add("down", "", "Aufnahme: Quelle, Vorzähler, Metronom, Resampling"_u, [] {}); recMenu->onClick = [this] { m.recordMenu(recMenu); }; put(recMenu, 20);
        addChildComponent(meter); put(&meter, 10); time.setFont(font(15, true)); time.setJustificationType(juce::Justification::centred); time.setColour(juce::Label::textColourId, juce::Colour(0xffff6a5c)); time.setColour(juce::Label::backgroundColourId, col::well); addChildComponent(time); put(&time, 52);
        pos.setFont(font(20, true)); pos.setJustificationType(juce::Justification::centred); pos.setColour(juce::Label::backgroundColourId, col::well); addAndMakeVisible(pos); put(&pos, 92); tempo.setFont(font(18, true)); tempo.setJustificationType(juce::Justification::centred); tempo.setColour(juce::Label::backgroundColourId, col::well); tempo.setEditable(false, true); tempo.setTooltip("Tempo: ziehen oder doppelklicken"); tempo.addMouseListener(this, false); tempo.onTextChange = [this] { const float v = tempo.getText().replaceCharacter(',', '.').getFloatValue(); if (v > 0) s.setValue("tempo", v); refresh(); }; addAndMakeVisible(tempo); put(&tempo, 70);
        pat.setTooltip("Pattern"); pat.onChange = [this] { const int i = pat.getSelectedId() - 1; if (i >= 0 && i < (int)s.p().patterns.size() && s.p().patterns[(size_t)i].id != s.ui.pattern) { s.ui.pattern = s.p().patterns[(size_t)i].id; s.ui.source = { tk::PClip::Pattern, s.ui.pattern }; s.flush(); s.uiChanged(); } }; addAndMakeVisible(pat); put(&pat, 170); put(add("plus", "", "Neues Pattern (F4)", [this] { newPattern(); }), 30); put(add("undo", "", "Rückgängig (Strg+Z)"_u, [this] { s.undo(); }), 30); put(add("redo", "", "Wiederholen (Strg+Y)", [this] { s.redo(); }), 30); addAndMakeVisible(vol); put(&vol, 34);
        for (auto* l : { kTop, kBottom }) for (int i = 0; i < 2; i++) { const auto t = l[i]; put(add(t.icon, "", juce::String(t.name) + " (" + t.key + ")", [this, t] { m.open(t.id); }), 34); } put(add("browser", "", "Browser (F8)", [this] { m.open("browser"); }), 34); refresh();
    }
    void newPattern() { std::string id; s.edit("Neues Pattern", Patterns, [&](tk::Project& p) { id = p.patterns[(size_t)tk::ops::addPattern(p, "")].id; }); s.ui.pattern = id; s.ui.source = { tk::PClip::Pattern, id }; s.uiChanged(); }
    void refresh() { song->setButtonText(s.ui.song ? "Song" : "Pat"); play->setIcon(s.playing() ? "pause" : "play"); play->setToggleState(s.playing(), juce::dontSendNotification); if (!tempo.isBeingEdited()) tempo.setText(juce::String(s.shown("tempo"), 2).trimCharactersAtEnd("0").trimCharactersAtEnd(".").replaceCharacter('.', ','), juce::dontSendNotification); pat.clear(juce::dontSendNotification); int i = 1; for (auto& p : s.p().patterns) pat.addItem(str(p.name), i++); pat.setSelectedId(s.curPattern() + 1, juce::dontSendNotification); vol.refresh(); repaint(); }
    std::unique_ptr<Session::Gesture> g; float t0 = 0;
    void mouseDown(const juce::MouseEvent& e) override { if (e.eventComponent == &tempo) { if (e.mods.isPopupMenu()) { Menu x; paramMenu(x.m, s, "tempo"); x.show(&tempo); return; } g = s.gesture("Tempo"); t0 = s.value("tempo"); } } void mouseDrag(const juce::MouseEvent& e) override { if (g) { s.setValue("tempo", e.mods.isShiftDown() ? t0 - (float)e.getDistanceFromDragStartY() * .02f : std::round(t0 - (float)e.getDistanceFromDragStartY() * .25f), g.get()); } } void mouseUp(const juce::MouseEvent&) override { g.reset(); }
    void resized() override {
        auto r = getLocalBounds().reduced(8, 6); auto shown = [&](juce::Component* c) { return (c != &meter && c != &time) || c->isVisible(); };
        int over = -r.getWidth(); for (auto& [c, w] : order) if (shown(c)) over += w + 5;
        for (auto [c, w] : order) { if (!shown(c)) continue; if (c == &pat && over > 0) w -= std::min(over, 90); c->setBounds(r.removeFromLeft(w)); r.removeFromLeft(5); }   // narrow windows: the pattern picker gives way
    }
    void recording() {
        const bool on = m.rec->active(), armed = m.rec->opt.audio && m.rec->inputChannels() > 0; rec->setToggleState(on, juce::dontSendNotification);
        const auto t = m.rec->state() == Recorder::State::CountIn ? juce::String("Vorz.") : juce::String((int)m.rec->elapsed() / 60) + ":" + juce::String((int)m.rec->elapsed() % 60).paddedLeft('0', 2);
        if (on && t != time.getText()) time.setText(t, juce::dontSendNotification);
        if (armed != meter.isVisible() || on != time.isVisible()) { meter.setVisible(armed); time.setVisible(on); resized(); repaint(); }
        meter.frame();
    }
    void frame() { recording(); const auto t = position(s.p(), s.ui.song || s.playing() ? s.tick() : 0); if (t != pos.getText()) pos.setText(t, juce::dontSendNotification); if (m.audioLoad) { const double l = m.audioLoad(); if (std::abs(l - load) > .01) { load = l; repaint(getWidth() - 60, 0, 60, getHeight()); } } vol.refresh(); if (hintUntil && juce::Time::getMillisecondCounter() > hintUntil) { hintUntil = 0; hintText = {}; repaint(); } }
    void paint(juce::Graphics& g2) override { g2.fillAll(col::panel); const int x = order.back().first->getRight() + 12; g2.setFont(font(13)); g2.setColour(col::ink2); g2.drawText(hintText.isNotEmpty() ? hintText : str(s.p().title) + (s.dirty() ? " •"_u : juce::String()), x, 0, getWidth() - x - 66, getHeight(), juce::Justification::centredRight, true); auto r = juce::Rectangle<float>((float)getWidth() - 54, 12, 42, (float)getHeight() - 24); g2.setColour(col::well); g2.fillRoundedRectangle(r, 3); g2.setColour(load > .7 ? col::acc : col::cool); g2.fillRoundedRectangle(r.reduced(2).withWidth((r.getWidth() - 4) * (float)juce::jlimit(0.0, 1.0, load)), 2); }
};
MainView::MainView(Session& x) : s(x) {
    s.addListener(this); setWantsKeyboardFocus(true); s.toast = [this](const juce::String& t) { toast(t); }; s.openView = [this](const juce::String& v) { open(v); }; s.openPlugin = [this](const PluginRef& r) { openPlugin(r); }; s.warn = [this](const juce::String& t, const juce::String& x) { juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, t, x, "Verstanden", this); }; s.stemsPlaced = [this](const std::vector<int64_t>& u, const juce::File& f) { song::placedStems(s, u, f); }; openTransitionHook = [this](Session&, int64_t a, int64_t b) { PluginRef r; r.clip = a; r.to = b; openPlugin(r); }; openSampleEditorHook = [this](Session&, const std::string& id, int64_t clip) { PluginRef r; r.sample = id; r.clip = clip; openPlugin(r); }; rec = std::make_unique<Recorder>(s); bar = std::make_unique<Bar>(*this); rec->changedState = [this] { bar->recording(); repaint(); }; s.renderClip = [this](int64_t uid) { bounce(clipJob(s, uid)); }; s.hint = [this](const juce::String& t) { bar->hintText = t; bar->hintUntil = juce::Time::getMillisecondCounter() + 5000; bar->repaint(); }; addAndMakeVisible(*bar);
    std::pair<Tab, std::unique_ptr<View>> a { kTop[0], makePlaylist(s) }, b { kTop[1], makePianoRoll(s) }, c { kBottom[0], makeRack(s) }, d { kBottom[1], makeMixer(s) }; top = std::make_unique<Pane>(*this, std::initializer_list<std::pair<Tab, std::unique_ptr<View>>*> { &a, &b }); bottom = std::make_unique<Pane>(*this, std::initializer_list<std::pair<Tab, std::unique_ptr<View>>*> { &c, &d }); browser = makeBrowser(s);
    dv = std::make_unique<Divider>(true, [this](int q) { dock = juce::jlimit(170, 460, q); resized(); }); dh = std::make_unique<Divider>(false, [this](int q) { split = juce::jlimit(.15f, .85f, (float)(q - 46) / (float)std::max(1, getHeight() - 46)); resized(); }); for (auto* q : std::initializer_list<juce::Component*> { top.get(), bottom.get(), browser.get(), dv.get(), dh.get() }) addAndMakeVisible(q);
    note.setFont(font(14)); note.setJustificationType(juce::Justification::centred); note.setColour(juce::Label::backgroundColourId, col::ink); note.setColour(juce::Label::textColourId, juce::Colour(0xff201c20)); addChildComponent(note); setSize(1440, 860); vblank = std::make_unique<juce::VBlankAttachment>(this, [this] { frame(); });
    juce::MessageManager::callAsync([self = juce::Component::SafePointer<MainView>(this)] { if (self) self->offerRecovery(); });
}
MainView::~MainView() { cancel = true; if (job.joinable()) job.join(); if (saver.joinable()) saver.join(); /* finishes writing */ floats.clear(); s.renderClip = nullptr; rec->changedState = nullptr; openSampleEditorHook = nullptr; openTransitionHook = nullptr; s.stemsPlaced = nullptr; s.warn = nullptr; s.removeListener(this); s.toast = s.hint = [](auto&) {}; s.openView = [](auto&) {}; s.openPlugin = [](auto&) {}; }
void MainView::paint(juce::Graphics& g) { g.fillAll(col::desk); }
/** the assistant has no fixed size: as large as it wants to be, but always completely visible */
void MainView::fitFloat(Float& f) {
    if (!f.ref.to) return; const int w = std::min(880, std::max(420, getWidth() - 16)), h = std::min(560, std::max(332, getHeight() - 46 - 28 - 8)); if (f.v->getWidth() != w || f.v->getHeight() != h) f.v->setSize(w, h);
    f.setTopLeftPosition(juce::jlimit(0, std::max(0, getWidth() - f.getWidth()), f.getX()), juce::jlimit(46, std::max(46, getHeight() - f.getHeight()), f.getY()));
}
void MainView::resized() {
    auto r = getLocalBounds(); bar->setBounds(r.removeFromTop(46)); const bool side = showBrowser && getWidth() >= 560; browser->setVisible(side); dv->setVisible(side); if (side) { browser->setBounds(r.removeFromLeft(std::min(dock, getWidth() * 2 / 5))); dv->setBounds(r.removeFromLeft(5)); } top->setVisible(!full || full == top.get()); bottom->setVisible(!full || full == bottom.get()); dh->setVisible(!full); if (full) full->setBounds(r); else { top->setBounds(r.removeFromTop((int)((float)r.getHeight() * split))); dh->setBounds(r.removeFromTop(5)); bottom->setBounds(r); } note.setBounds(getWidth() / 2 - 260, getHeight() - 56, 520, 32); for (auto& f : floats) { fitFloat(*f); f->toFront(false); } note.toFront(false);
}
View* MainView::view(const juce::String& id) { if (id == "browser") return browser.get(); for (auto* p : { top.get(), bottom.get() }) for (size_t i = 0; i < p->tabs.size(); i++) if (id == p->tabs[i].id) return p->views[i].get(); return nullptr; }
void MainView::open(const juce::String& id) { if (id == "browser") { showBrowser = !showBrowser; resized(); return; } for (auto* p : { top.get(), bottom.get() }) for (size_t i = 0; i < p->tabs.size(); i++) if (id == p->tabs[i].id) { if (full && full != p) { full = nullptr; resized(); } p->show((int)i); } }
void MainView::openPlugin(const PluginRef& r) { for (auto& f : floats) if (f->ref == r) { f->toFront(true); return; } if (r.to) std::erase_if(floats, [](auto& f) { return f->ref.to != 0; });   // one assistant at a time: it holds an open preview
    auto v = r.to ? makeTransition(s, r.clip, r.to) : r.sample.empty() ? makePluginView(s, r) : makeSampleEditor(s, r.sample, r.clip); if (!v) return toast("Dieses Plug-in ist nicht verfügbar."_u); auto f = std::make_unique<Float>(*this, r, std::move(v)); f->type = typeOf(r); if (auto* t = dynamic_cast<TransitionView*>(f->v.get())) t->requestClose = [this, w = juce::Component::SafePointer<Float>(f.get())] { std::erase_if(floats, [&](auto& x) { return x.get() == w.getComponent(); }); }; const int n = (int)floats.size() % 6; f->setTopLeftPosition(juce::jlimit(0, std::max(0, getWidth() - f->getWidth()), 280 + n * 34), juce::jlimit(46, std::max(46, getHeight() - f->getHeight()), 70 + n * 30)); addAndMakeVisible(*f); fitFloat(*f); floats.push_back(std::move(f)); }
void MainView::toast(const juce::String& t) { note.setText(t, juce::dontSendNotification); note.setVisible(true); note.toFront(false); noteUntil = juce::Time::getMillisecondCounter() + 3500; }
void MainView::frame() { const double t = s.tick(); const bool on = s.playing(); bar->frame(); for (auto* p : { top.get(), bottom.get() }) if (p->isVisible()) p->views[(size_t)p->cur]->frame(t, on); if (browser->isVisible()) browser->frame(t, on); for (auto& f : floats) f->v->frame(t, on); if (noteUntil && juce::Time::getMillisecondCounter() > noteUntil) { noteUntil = 0; note.setVisible(false); } }
std::string MainView::typeOf(const PluginRef& r) const {   // "" = the module is gone
    const auto& p = s.p(); if (r.to) { int n = 0; for (auto& c : p.clips) n += c.uid == r.clip || c.uid == r.to; return n == 2 ? "transition" : ""; } if (!r.sample.empty()) return p.sample(r.sample) ? "sample" : ""; if (!r.channel.empty()) { const int c = s.channel(r.channel); return c < 0 ? "" : p.channels[(size_t)c].type; }
    if (r.insert >= 0 && r.insert < (int)p.inserts.size()) for (auto& x : p.inserts[(size_t)r.insert].fx) if (x.id == r.fx) return x.type; return "";
}
void MainView::changed(uint32_t w) { bar->refresh(); if (w & (Whole | Channels | Mixer | Samples | Playlist)) {
        std::vector<std::pair<PluginRef, juce::Point<int>>> again; std::erase_if(floats, [&](auto& f) { const auto t = typeOf(f->ref); if (t == f->type) return false; if (!t.empty()) again.push_back({ f->ref, f->getPosition() }); return true; });
        for (auto& [r, at] : again) { const auto n = floats.size(); openPlugin(r); if (floats.size() > n) floats.back()->setTopLeftPosition(at); }   // replaced by another instrument or effect: fresh window in the same place
    }
}
bool MainView::keyPressed(const juce::KeyPress& raw) {
    const auto k = upperKey(raw);
    const auto m = k.getModifiers(); const int c = k.getKeyCode(); const bool ctrl = m.isCommandDown();
    if (c == juce::KeyPress::F5Key) return open("playlist"), true; if (c == juce::KeyPress::F6Key) return open("rack"), true; if (c == juce::KeyPress::F7Key) return open("pianoroll"), true; if (c == juce::KeyPress::F8Key) return open("browser"), true; if (c == juce::KeyPress::F9Key) return open("mixer"), true; if (c == juce::KeyPress::F4Key) return bar->newPattern(), true; if (c == juce::KeyPress::F12Key) return floats.clear(), true;
    if (c == juce::KeyPress::spaceKey) return s.toggle(), true; if (ctrl && c == 'Z') return m.isShiftDown() ? s.redo() : s.undo(), true; if (ctrl && c == 'Y') return s.redo(), true; if (ctrl && c == 'S') return save(m.isShiftDown()), true; if (ctrl && c == 'O') return guard([this] { openDialog(false); }), true; if (ctrl && c == 'N') return guard([this] { s.open(Session::newProject()); }), true; if (ctrl && c == 'R') return exportWav(), true;
    for (auto* f = juce::Component::getCurrentlyFocusedComponent(); f; f = f->getParentComponent()) if (auto* v = dynamic_cast<View*>(f)) { if (v->key(k)) return true; break; }
    if (!ctrl && !m.isAltDown() && !m.isShiftDown() && c == 'R') return rec->toggle(), true;
    if (!ctrl && !m.isAltDown() && c == 'L') return s.setSong(!s.ui.song), true; if (ctrl && (c == juce::KeyPress::upKey || c == juce::KeyPress::downKey)) { s.ui.octave = juce::jlimit(0, 8, s.ui.octave + (c == juce::KeyPress::upKey ? 1 : -1)); s.hint("Tastatur-Oktave " + juce::String(s.ui.octave)); return true; }
    if (!ctrl && !m.isAltDown() && s.ui.typing) { static const juce::String lo("YSXDCVGBHNJM"), hi("Q2W3E_5T6Z7UI9O0P")   /* R records */; int n = lo.indexOfChar((juce::juce_wchar)c); if (n >= 0) n += 12 * s.ui.octave; else if ((n = hi.indexOfChar((juce::juce_wchar)c)) >= 0) n += 12 * (s.ui.octave + 1); if (n >= 0) { if (!piano.count(c)) { piano[c] = { s.ui.channel, (float)n }; s.noteOn(s.ui.channel, (float)n); rec->keyNote((float)n, .8f, true); } return true; } }
    return false;
}
bool MainView::keyStateChanged(bool) { bool any = false; for (auto i = piano.begin(); i != piano.end();) if (!juce::KeyPress::isKeyCurrentlyDown(i->first)) { s.noteOff(i->second.first, i->second.second); rec->keyNote(i->second.second, 0, false); i = piano.erase(i); any = true; } else ++i; return any; }
void MainView::guard(std::function<void()> f) { if (!s.dirty()) return f(); sure("Änderungen verwerfen?"_u, "Das offene Projekt hat ungespeicherte Änderungen."_u, "Verwerfen", std::move(f)); }
void MainView::save(bool as) {
    if (saving) return toast("Es wird schon gespeichert …"_u); if (!as && s.file() != juce::File()) return saveTo(s.file());
    chooser = std::make_unique<juce::FileChooser>("Projekt speichern", juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile(juce::File::createLegalFileName(str(s.p().title)) + ".taktwerk"), "*.taktwerk;*.json");
    chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting, [this](const auto& c) { const auto f = c.getResult(); if (f == juce::File()) return; if (f.hasFileExtension("json;taktwerk")) return saveTo(f); const auto g = f.getSiblingFile(f.getFileName() + ".taktwerk"); if (!g.existsAsFile()) return saveTo(g); sure("Datei ersetzen?"_u, "„"_u + g.getFileName() + "“ gibt es schon."_u, "Ersetzen", [this, g] { saveTo(g); }); });
}
/** packs and writes a snapshot in the background: big songs take seconds, the music and the editing go on meanwhile */
void MainView::saveTo(const juce::File& f) {
    if (saver.joinable()) saver.join(); ui::vst::syncState(s); saving = true; toast("Speichert …"_u);
    saver = std::thread([this, f, p = s.settled(), doc = s.document(), self = juce::Component::SafePointer<MainView>(this)] {
        juce::String err; try { p->saveFile(utf8(f.getFullPathName())); } catch (const std::exception& e) { err = "Nicht gespeichert: " + str(e.what()); }
        saving = false; juce::MessageManager::callAsync([self, f, p, err, doc] { if (!self) return; if (err.isEmpty()) self->s.markSaved(p, f, doc); /* ignored if another project was opened meanwhile: it must not inherit this file */ self->toast(err.isEmpty() ? "Gespeichert: " + f.getFileName() : err); });
    });
}
void MainView::openDialog(bool stems) { chooser = std::make_unique<juce::FileChooser>(stems ? "Stems: eine .stem.mp4 oder mehrere Audiodateien"_u : "Projekt öffnen"_u, juce::File(), stems ? "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3;*.mp4;*.m4a" : "*.taktwerk;*.json"); chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles | (stems ? juce::FileBrowserComponent::canSelectMultipleItems : 0), [this, stems](const auto& c) { if (c.getResults().isEmpty()) return; if (stems) s.importStems(c.getResults(), 0); else s.openFile(c.getResult()); }); }
void MainView::load(const juce::StringArray& f) { if (f.isEmpty()) return; if (juce::File(f[0]).hasFileExtension("json;taktwerk")) return guard([this, x = juce::File(f[0])] { s.openFile(x); }); juce::Array<juce::File> l; for (auto& x : f) l.add(juce::File(x)); if (l.size() == 1 && !tk::isStemFile(utf8(l[0].getFileName()))) { s.importAudio(l[0]); return; } s.importStems(l, s.ui.song ? 0 : 0); }
void MainView::exportWav() {
    if (busy) { cancel = true; return; } chooser = std::make_unique<juce::FileChooser>("Als WAV exportieren", juce::File::getSpecialLocation(juce::File::userMusicDirectory).getChildFile(str(s.p().title) + ".wav"), "*.wav"); chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting, [this](const auto& c) { const auto f = c.getResult(); if (f == juce::File()) return; if (job.joinable()) job.join(); busy = true; cancel = false; ui::vst::syncState(s); toast("Export läuft …"_u); tk::RenderOptions o; o.live = s.engine(); if (!s.ui.song) o.pattern = std::max(0, s.curPattern()); o.progress = [this](double) { return !cancel.load(); };
        job = std::thread([this, f, o, p = s.settled(), live = s.engineRef(), self = juce::Component::SafePointer<MainView>(this)]() mutable { juce::String t; std::vector<std::string> warnings; try { const auto a = tk::renderOffline(p, o); warnings = a.warnings; if (!cancel) { tk::writeWav(utf8(f.getFullPathName()), a, 24); t = "Exportiert: " + f.getFileName(); } else t = "Export abgebrochen"; } catch (const std::exception& e) { t = str(e.what()); } busy = false; juce::MessageManager::callAsync([m = self, t, warnings, live = std::move(live)] { if (!m) return; m->toast(t); m->s.reportRender(warnings); }); }); });
}
void MainView::recordMenu(juce::Component* at) {
    auto& r = *rec; auto& o = r.opt; const bool on = r.active(); const int ins = r.inputChannels();
    auto flip = [this](bool& v) { v = !v; bar->recording(); };
    Menu m; m.item(on ? "Aufnahme stoppen" : "Aufnahme starten", [&r] { r.toggle(); }, true, false, "R").sep().head("Aufnehmen")
        .item("Audio (Eingang)", [&o, flip] { flip(o.audio); }, !on, o.audio).item("Noten (MIDI und Tastatur)", [&o, flip] { flip(o.notes); }, !on, o.notes).item("Automation (Regler bewegen)", [&o, flip] { flip(o.automation); }, !on, o.automation);
    juce::PopupMenu in; for (int c = 0; c + 1 < ins; c += 2) in.addItem("Stereo " + juce::String(c + 1) + "/" + juce::String(c + 2), !on, o.stereo && o.first == c, [&o, c] { o.first = c; o.stereo = true; });
    for (int c = 0; c < ins; c++) in.addItem("Mono " + juce::String(c + 1), !on, !o.stereo && o.first == c, [&o, c] { o.first = c; o.stereo = false; });
    if (ins == 0) in.addItem("Kein Eingang: in den Audio-Einstellungen wählen"_u, false, false, [] {});
    juce::PopupMenu to; for (int i = 0; i < (int)s.p().inserts.size(); i++) to.addItem(str(s.p().inserts[(size_t)i].name), !on, o.insert == i, [&o, i] { o.insert = i; });
    juce::PopupMenu count; for (int k = 0; k < 3; k++) count.addItem(k == 0 ? juce::String("Aus") : k == 1 ? juce::String("1 Takt") : juce::String("2 Takte"), !on, o.countIn == k, [&o, k] { o.countIn = k; });
    juce::PopupMenu level; for (const int v : { 25, 50, 75, 100 }) level.addItem(juce::String(v) + " %", true, juce::roundToInt(o.click * 100) == v, [&o, v] { o.click = (float)v / 100; });
    m.sub("Eingang", in).sub("Audio auf Insert", to).sep().sub("Vorzähler"_u, count).item("Metronom", [this] { s.ui.metronome = !s.ui.metronome; s.uiChanged(); }, true, s.ui.metronome).sub("Metronom-Lautstärke"_u, level)
        .item("Punch In/Out im Loop-Bereich", [&o, flip] { flip(o.punch); }, !on, o.punch).sep().head("Noten");
    juce::PopupMenu q; const std::pair<const char*, double> grid[] = { { "Aus", 0 }, { "1/32", 12 }, { "1/16", 24 }, { "1/8", 48 }, { "1/4", 96 } }; for (const auto& [name, t] : grid) q.addItem(name, !on, o.quantize == t, [&o, t = t] { o.quantize = t; });
    m.sub("Eingabe quantisieren", q).item("Dazuspielen (Overdub)", [&o] { o.replace = false; }, !on, !o.replace).item("Ersetzen", [&o] { o.replace = true; }, !on, o.replace).sep().head("Resampling");
    m.item("Master als Audio-Clip", [this] { bounce(resampleJob(s, 0)); }, !on && !busy);
    juce::PopupMenu one; for (int i = 1; i < (int)s.p().inserts.size(); i++) one.addItem(str(s.p().inserts[(size_t)i].name), [this, i] { bounce(resampleJob(s, i)); });
    m.sub("Insert als Audio-Clip", one).show(at);
}
void MainView::bounce(Bounce b) {
    if (!b.project) return toast("Hier gibt es nichts zu rendern."_u);
    if (busy || rec->active()) return toast("Es wird gerade schon gerechnet oder aufgenommen."_u);
    if (job.joinable()) job.join(); busy = true; cancel = false; toast("Rendert …"_u); b.options.progress = [this](double) { return !cancel.load(); };
    job = std::thread([this, b, live = s.engineRef(), self = juce::Component::SafePointer<MainView>(this), doc = s.document()]() mutable {
        auto a = std::make_shared<tk::Audio>(); juce::String error; try { *a = tk::renderOffline(b.project, b.options); } catch (const std::exception& e) { error = str(e.what()); }
        juce::MessageManager::callAsync([self, b, a, error, doc, live = std::move(live)] { if (!self) return; self->busy = false; if (error.isNotEmpty()) return self->toast(error); if (self->s.document() == doc && !placeBounce(self->s, b, std::move(*a))) self->toast("Nichts gerendert."_u); });
    });
}
void MainView::offerRecovery() {
    const auto found = rec->recoverable(); if (found.empty()) return;
    const auto text = (found.size() == 1 ? juce::String("Eine Aufnahme wurde"_u) : juce::String((int)found.size()) + " Aufnahmen wurden"_u) + " nicht gespeichert, weil das Programm unerwartet beendet wurde.\nIns offene Projekt einfügen?"_u;
    juce::AlertWindow::showAsync(juce::MessageBoxOptions().withTitle(juce::String("Aufnahme wiederherstellen")).withMessage(text).withButton(juce::String("Wiederherstellen"), 1).withButton(juce::String("Verwerfen"), 2).withButton("Später"_u, 0).withAssociatedComponent(this),
        [self = juce::Component::SafePointer<MainView>(this), found](int choice) { if (!self) return; for (const auto& f : found) { if (choice == 1) self->rec->recover(f); else if (choice == 2) self->rec->discard(f); } });
}
void MainView::fileMenu(juce::Component* at) {
    Menu m, d; const auto demos = juce::File(str(tk::assetsDir())).getChildFile("demos").findChildFiles(juce::File::findFiles, false, "*.json"); for (auto& f : demos) d.item(f.getFileNameWithoutExtension(), [this, f] { guard([this, f] { if (s.openFile(f)) s.setSong(true); }); });
    m.item("Neues Projekt", [this] { guard([this] { s.open(Session::newProject()); }); }, true, false, "Strg+N").item("Öffnen …"_u, [this] { guard([this] { openDialog(false); }); }, true, false, "Strg+O").sub("Demo-Songs", d.m).sep().item("Speichern", [this] { save(false); }, true, false, "Strg+S").item("Speichern unter …"_u, [this] { save(true); }, true, false, "Strg+Umschalt+S").sep().item("Stems importieren …"_u, [this] { openDialog(true); }).item(busy ? "Export abbrechen"_u : "Als WAV exportieren …"_u, [this] { exportWav(); }, true, false, "Strg+R").sep().item("Titel ändern …"_u, [this] { ask("Titel", str(s.p().title), [this](juce::String t) { s.edit("Titel", Whole, [&](tk::Project& p) { p.title = utf8(t); }); }); });
    if (audioSettings) m.item("Audio-Einstellungen …"_u, audioSettings); if (quit) m.sep().item("Beenden", [this] { guard(quit); }); m.show(at);
}
} // namespace ui
