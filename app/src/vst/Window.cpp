// The window of a plug-in inside Taktwerk's floating frame: the plug-in's own editor or our knobs, presets, the last moved
// parameter. The editor is a native child window: it lies above everything Taktwerk draws, so it steps aside when covered.
#include "Ui.h"

namespace ui::vst {
namespace {
constexpr int kFoot = 30, kMinW = 440, kCellW = 92, kCellH = 92;
std::set<std::string> generic;                                             // types whose window the user switched to knobs

struct Window final : View, private juce::ComponentListener {
    struct Header final : juce::Component {
        Window& w; Led led; std::unique_ptr<Fader> mix; Btn prev, next, preset, view;
        explicit Header(Window& x) : w(x), prev("left", "", "Voriges Preset", [this] { w.stepProgram(-1); }), next("right", "", "Nächstes Preset"_u, [this] { w.stepProgram(1); }),
            preset(nullptr, "Preset", "Preset wählen"_u, [this] { Menu m; m.m = w.presetMenu(); m.show(&preset); }), view("gear", "", "Oberfläche des Plug-ins oder Regler von Taktwerk"_u, [this] { w.setGeneric(!w.showsKnobs()); }) {
            prev.ghost = next.ghost = view.ghost = true; view.onColour = col::btnHi;
            for (auto* c : std::initializer_list<juce::Component*> { &prev, &preset, &next, &view }) addAndMakeVisible(c);
            setSize(240, 24);
        }
        void resized() override {
            auto r = getLocalBounds(); r.removeFromRight(2); if (mix) { led.setBounds(r.removeFromLeft(18)); mix->setBounds(r.removeFromLeft(getWidth() > 300 ? 90 : 60)); r.removeFromLeft(4); }
            view.setBounds(r.removeFromRight(26)); r.removeFromRight(4); r = r.removeFromRight(std::min(r.getWidth(), 210)); prev.setBounds(r.removeFromLeft(22)); next.setBounds(r.removeFromRight(22)); preset.setBounds(r.reduced(2, 1));
        }
    };
    /** holds the plug-in's editor */
    struct Box final : juce::Component {
        Window& w; std::unique_ptr<juce::AudioProcessorEditor> ed; bool hidden = false;
        explicit Box(Window& x) : w(x) {}
        void childBoundsChanged(juce::Component* c) override { if (c == ed.get() && !w.placing) w.layout(); }
        void paint(juce::Graphics& g) override { g.fillAll(col::well); if (hidden) { g.setColour(col::ink2); g.setFont(font(13)); g.drawFittedText("Fenster verdeckt. Zum Anzeigen hier klicken."_u, getLocalBounds().reduced(12), juce::Justification::centredBottom, 3); } }
    };
    /** our own knobs for the parameters */
    struct Knobs final : juce::Component {
        struct Cell { std::string id, path; juce::String name; std::unique_ptr<juce::Component> c; };
        struct Grid final : juce::Component {
            Knobs& k; std::vector<Cell> cells;
            explicit Grid(Knobs& x) : k(x) {}
            void paint(juce::Graphics& g) override {
                const auto clip = g.getClipBounds();
                for (auto& c : cells) {
                    const auto a = juce::Rectangle<int>(c.c->getX() / kCellW * kCellW, c.c->getY() / kCellH * kCellH, kCellW, kCellH); if (!a.intersects(clip)) continue;
                    g.setColour(col::panel2); g.fillRoundedRectangle(a.reduced(2).toFloat(), 5);
                    g.setColour(col::ink2); g.setFont(cond(12)); g.drawFittedText(c.name, a.reduced(5, 3).removeFromTop(16), juce::Justification::centred, 1, .8f);
                    if (const auto q = k.w.s.p().resolve(c.path); q.kind != tk::ParamAddr::None) { g.setColour(col::ink); g.drawFittedText(str(tk::ops::format(q.def, k.w.s.shown(c.path))), a.reduced(5, 3).removeFromBottom(16), juce::Justification::centred, 1, .8f); }
                }
            }
        };
        Window& w; juce::TextEditor search; juce::Viewport port; Grid grid; int matches = 0; std::vector<float> seen;
        explicit Knobs(Window& x) : w(x), grid(*this) {
            search.setTextToShowWhenEmpty("Parameter suchen", col::ink3); search.setFont(font(13)); search.setIndents(8, 5); search.setTitle("Parameter suchen"); search.onTextChange = [this] { fill(); };
            addAndMakeVisible(search); port.setViewedComponent(&grid, false); port.setScrollBarsShown(true, false); addAndMakeVisible(port);
        }
        /** at most 240 at once: plug-ins can have thousands */
        void fill() {
            grid.cells.clear(); seen.clear(); matches = 0; const auto q = search.getText().trim();
            if (const auto* d = w.def()) for (auto& p : d->params) {
                const auto name = str(p.name); if (q.isNotEmpty() && !name.containsIgnoreCase(q)) continue; if (++matches > 240) continue;
                const auto path = w.path(p.id); if (w.s.p().resolve(path).kind == tk::ParamAddr::None) continue;
                std::unique_ptr<juce::Component> c;
                if (p.id == "sc") c = w.sidechain(); else if (p.options.empty()) c = std::make_unique<Knob>(w.s, path, ""); else c = makeControl(w.s, path);
                grid.addAndMakeVisible(*c); grid.cells.push_back({ p.id, path, name, std::move(c) });
            }
            resized(); grid.repaint();
        }
        void resized() override {
            auto r = getLocalBounds(); search.setBounds(r.removeFromTop(32).reduced(6, 4)); port.setBounds(r);
            const int width = std::max(kCellW, r.getWidth() - 12), cols = std::max(1, width / kCellW), rows = ((int)grid.cells.size() + cols - 1) / cols;
            grid.setSize(width, rows * kCellH + 4);
            for (int i = 0; i < (int)grid.cells.size(); i++) {
                auto a = juce::Rectangle<int>(i % cols * kCellW, i / cols * kCellH, kCellW, kCellH).reduced(4, 18); auto* c = grid.cells[(size_t)i].c.get();
                if (dynamic_cast<Knob*>(c)) c->setBounds(a.withSizeKeepingCentre(52, 54)); else c->setBounds(a.withSizeKeepingCentre(kCellW - 8, 24));
            }
        }
        void refresh() { for (auto& c : grid.cells) { if (c.id == "sc") { if (auto* b = dynamic_cast<juce::ComboBox*>(c.c.get())) b->setSelectedId((int)std::lround(w.s.value(c.path)) + 1, juce::dontSendNotification); } else refreshControl(*c.c); } grid.repaint(); }
    };

    PluginRef ref; std::shared_ptr<Service> service; bool isCh; std::string type;
    Header head { *this }; Box box { *this }; Knobs knobs { *this }; Btn autoB, scan;
    struct Target final : juce::Component { Window* w = nullptr; void resized() override { if (w) w->userResized(); } } target;   // what the corner drags
    juce::ComponentBoundsConstrainer limits; juce::ResizableCornerComponent corner;
    std::shared_ptr<Plug> plug; bool knobsMode = false, placing = false, sized = false; juce::String touchedName, ownName;

    Window(Session& x, const PluginRef& r) : View(x), ref(r), service(Service::of(x)), isCh(!r.channel.empty()),
        autoB("auto", "Automation-Clip erstellen", "Automation für den zuletzt bewegten Regler"_u, [this] { automate(); }),
        scan(nullptr, "Plug-ins neu suchen", "Plug-ins neu suchen", [] { Catalog::get().scan(); }), corner(&target, &limits) {
        if (const auto* c = channel()) type = c->type; else if (const auto* f = fx()) type = f->type;
        target.w = this; knobsMode = generic.count(type) > 0;
        addChildComponent(box); addChildComponent(knobs); addAndMakeVisible(autoB); addChildComponent(scan); addChildComponent(corner);
        if (!isCh) {
            head.led.setTooltip("Effekt ein/aus"); head.led.setTitle("Effekt ein/aus"); head.addAndMakeVisible(head.led);
            head.led.click = [this] { s.edit("Effekt ein/aus", Mixer, [this](tk::Project& p) { for (auto& m : p.inserts) for (auto& f : m.fx) if (f.id == ref.fx) f.on = !f.on; }); };
            head.mix = std::make_unique<Fader>(s, path("~mix"), true); head.mix->setTitle("Mix"); head.addAndMakeVisible(*head.mix);
        }
        placing = true; setSize(520, 360); placing = false;
        attach(); updateName(); layout();
    }
    ~Window() override {
        // what was only changed inside the plug-in (a loaded file, a browser choice) reaches the project when its window closes;
        // later, because the window may be closing while the project's listeners are being told about a change
        if (plug) juce::MessageManager::callAsync([w = std::weak_ptr<Service>(service), id = moduleId()] { if (auto x = w.lock()) x->sync(id); });
        closeEditor();
    }

    const tk::PChannel* channel() const { const int c = isCh ? s.channel(ref.channel) : -1; return c < 0 ? nullptr : &s.p().channels[(size_t)c]; }
    const tk::PFx* fx() const { if (!isCh && ref.insert >= 0 && ref.insert < (int)s.p().inserts.size()) for (auto& f : s.p().inserts[(size_t)ref.insert].fx) if (f.id == ref.fx) return &f; return nullptr; }
    std::string moduleId() const { return isCh ? ref.channel : ref.fx; }
    std::string path(const std::string& p) const { return isCh ? "ch/" + ref.channel + "/p/" + p : "mx/" + std::to_string(ref.insert) + "/fx/" + ref.fx + "/" + p; }
    const tk::ModuleDef* def() const { if (auto* c = channel()) return tk::moduleDef(*c); if (auto* f = fx()) return tk::moduleDef(*f); return nullptr; }
    bool missing() const { if (auto* c = channel()) return tk::moduleMissing(*c); if (auto* f = fx()) return tk::moduleMissing(*f); return true; }
    std::string data() const { if (auto* c = channel()) return c->data; if (auto* f = fx()) return f->data; return {}; }
    bool showsKnobs() const { return knobs.isVisible(); }

    std::unique_ptr<juce::Component> sidechain() {
        auto b = std::make_unique<juce::ComboBox>(); b->setTitle("Sidechain-Quelle"); b->setWantsKeyboardFocus(false); b->addItem("Aus", 1);
        const auto& m = s.p().inserts; for (int i = 1; i < (int)m.size(); i++) if (i != ref.insert) b->addItem(juce::String(i) + " · "_u + str(m[(size_t)i].name), i + 1);
        b->setSelectedId((int)std::lround(s.value(path("sc"))) + 1, juce::dontSendNotification);
        b->onChange = [this, raw = b.get()] { s.setValue(path("sc"), (float)(raw->getSelectedId() - 1)); };
        return b;
    }

    // ---------------- the instance behind the window
    std::shared_ptr<Plug> live() const {
        if (!s.engine()) return {}; const auto x = s.engine()->externalPlugin(moduleId()); const auto* m = dynamic_cast<const Module*>(x.get()); return m ? m->plug() : nullptr;
    }
    void closeEditor() {
        if (box.ed) { box.ed->removeComponentListener(this); guard::Running r(plug->tag); box.ed.reset(); }
        guard::setOpenEditor(nullptr); if (plug) plug->watchers--; plug.reset();
    }
    void attach() {
        auto next = live(); if (next == plug) return;
        closeEditor(); plug = std::move(next); if (plug) plug->watchers++;
        sized = false; setGeneric(generic.count(type) > 0, false);
    }
    void openEditor() {
        if (box.ed || !plug || !plug->instance().hasEditor()) return;
        guard::Loading l(plug->info.type, plug->info.name);
        box.ed.reset(plug->instance().createEditorIfNeeded()); if (!box.ed) return;
        box.addAndMakeVisible(*box.ed); box.ed->setScaleFactor(juce::Desktop::getInstance().getGlobalScaleFactor()); box.ed->addComponentListener(this); guard::setOpenEditor(plug->tag);
    }
    /** knobs: the generic view; a plug-in without an editor always shows it */
    void setGeneric(bool want, bool remember = true) {
        if (remember) { if (want) generic.insert(type); else generic.erase(type); }
        const bool gone = missing(); const bool has = plug && plug->instance().hasEditor();
        if (!gone && !want && has) openEditor();
        const bool useKnobs = !gone && (want || !box.ed);
        if (useKnobs && box.ed) { box.ed->removeComponentListener(this); guard::Running r(plug->tag); box.ed.reset(); guard::setOpenEditor(nullptr); }
        box.setVisible(!gone && !useKnobs); knobs.setVisible(useKnobs); if (useKnobs) knobs.fill();
        head.view.setToggleState(useKnobs, juce::dontSendNotification); head.view.setEnabled(has);
        head.prev.setVisible(!gone); head.next.setVisible(!gone); head.preset.setVisible(!gone); head.view.setVisible(!gone); autoB.setVisible(!gone); scan.setVisible(gone);
        layout(); repaint();
    }
    void componentMovedOrResized(juce::Component&, bool, bool resized) override { if (resized && !placing) layout(); }
    void layout() {
        if (placing) return; placing = true;
        int w = getWidth(), h = getHeight();
        if (box.isVisible() && box.ed) { w = std::max(kMinW, box.ed->getWidth()); h = box.ed->getHeight() + kFoot; }
        else if (missing()) { w = 460; h = 220; }
        else if (!sized) { const int n = def() ? (int)def()->params.size() : 0; w = 560; h = 32 + kFoot + kCellH * juce::jlimit(1, 4, (n + 5) / 6) + 6; sized = true; }
        setSize(w, h); placing = false; resized();
    }
    void resized() override {
        if (placing) return; auto r = getLocalBounds(); auto foot = r.removeFromBottom(kFoot);
        const bool sizeable = box.isVisible() && box.ed && box.ed->isResizable();
        corner.setVisible(sizeable || knobs.isVisible()); corner.setBounds(foot.removeFromRight(16).withTrimmedTop(kFoot - 16));
        autoB.setBounds(foot.removeFromRight(autoB.idealWidth() + 6).reduced(3, 4)); autoB.setVisible(!missing());
        box.setBounds(r); knobs.setBounds(r); if (box.ed) { placing = true; box.ed->setTopLeftPosition((r.getWidth() - box.ed->getWidth()) / 2, 0); placing = false; }
        scan.setBounds(getLocalBounds().withSizeKeepingCentre(scan.idealWidth() + 16, 28).withY(getHeight() - 70));
        target.setBounds(getLocalBounds());
    }
    /** dragging the corner: the editor takes the new size (as far as it allows), the window follows it */
    void userResized() {
        const auto want = target.getBounds(); if (placing || want == getLocalBounds()) return;
        if (box.isVisible() && box.ed) { if (box.ed->isResizable()) box.ed->setBoundsConstrained({ box.ed->getX(), 0, want.getWidth(), std::max(60, want.getHeight() - kFoot) }); }
        else if (knobs.isVisible()) setSize(juce::jlimit(kMinW, 1200, want.getWidth()), juce::jlimit(220, 900, want.getHeight()));
    }
    void mouseDown(const juce::MouseEvent& e) override { if (e.eventComponent == this && box.hidden && getParentComponent()) getParentComponent()->toFront(true); }

    // ---------------- header, footer
    juce::Component* header() override { return &head; }
    void updateName() {
        juce::String n; if (auto* c = channel()) { const auto m = moduleName(*c); n = str(c->name) == m || missing() ? m : str(c->name) + " · "_u + m; } else if (auto* f = fx()) n = moduleName(*f);
        setName(n); juce::String p = ownName; if (p.isEmpty() && plug && plug->instance().getNumPrograms() > 1) p = plug->instance().getProgramName(plug->instance().getCurrentProgram());
        head.preset.setButtonText(p.isEmpty() ? juce::String("Preset") : p);
        const bool programs = plug && plug->instance().getNumPrograms() > 1; head.prev.setEnabled(programs); head.next.setEnabled(programs);
    }
    void paint(juce::Graphics& g) override {
        g.fillAll(col::panel); auto foot = getLocalBounds().removeFromBottom(kFoot); g.setColour(col::line); g.fillRect(foot.withHeight(1));
        if (missing()) {
            auto r = getLocalBounds().reduced(20); g.setColour(col::warn); g.setFont(font(15, true)); g.drawFittedText("Dieses Plug-in ist nicht installiert."_u, r.removeFromTop(24), juce::Justification::centred, 1);
            const auto maker = storedMaker(data()); g.setColour(col::ink); g.setFont(font(14)); g.drawFittedText(storedName(data()) + (maker.isNotEmpty() ? " von " + maker : juce::String()), r.removeFromTop(24), juce::Justification::centred, 1);
            g.setColour(col::ink2); g.setFont(font(13)); g.drawFittedText(isCh ? "Der Kanal bleibt stumm. Alle Einstellungen bleiben im Projekt erhalten."_u : "Der Effekt lässt das Signal durch. Alle Einstellungen bleiben im Projekt erhalten."_u, r.removeFromTop(44), juce::Justification::centred, 3);
            return;
        }
        const auto t = service->last(moduleId()); g.setFont(cond(12)); g.setColour(col::ink2);
        const juce::String text = !plug ? "Kein Audiogerät: die Oberfläche des Plug-ins ist nicht verfügbar."_u : t.path.empty() ? "Regler bewegen, dann lässt er sich automatisieren."_u : "Zuletzt bewegt: " + t.name;
        g.drawFittedText(text, foot.reduced(8, 2).withTrimmedRight(autoB.getWidth() + 16), juce::Justification::centredLeft, 2, .85f);
    }
    void automate() {
        const auto t = service->last(moduleId()); if (t.path.empty()) return s.toast("Zuerst einen Regler im Plug-in bewegen."_u);
        juce::PopupMenu m; paramMenu(m, s, t.path); for (juce::PopupMenu::MenuItemIterator i(m); i.next();) if (i.getItem().action) { i.getItem().action(); break; }
    }

    // ---------------- presets
    void setProgram(int i) {
        if (!plug) return; auto p = plug; ownName.clear();
        service->change(moduleId(), "Preset " + p->instance().getProgramName(i), [p, i] { guard::Running r(p->tag); p->instance().setCurrentProgram(i); });
        updateName();
    }
    void stepProgram(int d) { if (!plug) return; const int n = plug->instance().getNumPrograms(); if (n > 1) setProgram((plug->instance().getCurrentProgram() + d + n) % n); }
    bool applyOwn(const juce::String& name) {
        if (!plug) return false;
        for (auto& o : ownPresets(type)) if (o.name == name) {
            auto p = plug; service->change(moduleId(), "Preset " + name, [p, state = o.state] { auto* v = new juce::DynamicObject; v->setProperty("state", state); p->restore(utf8(juce::JSON::toString(juce::var(v), true))); }, 0);
            ownName = name; updateName(); knobs.refresh(); return true;
        }
        return false;
    }
    bool saveOwn(const juce::String& name) {
        const auto n = name.trim(); if (!plug || n.isEmpty()) return false;
        const auto state = juce::JSON::parse(str(plug->capture())).getProperty("state", {}).toString();
        if (!savePreset(type, n, state)) { s.toast("Das Preset ließ sich nicht speichern."_u); return false; }
        ownName = n; updateName(); s.toast("Preset „"_u + n + "“ gespeichert"_u); return true;
    }
    juce::PopupMenu presetMenu() {
        Menu m; if (!plug) return m.m; auto& x = plug->instance(); const juce::Component::SafePointer<Window> self(this);
        const int n = x.getNumPrograms(), cur = x.getCurrentProgram();
        if (n > 1) { Menu sub; for (int i = 0; i < std::min(n, 256); i++) sub.item(x.getProgramName(i), [self, i] { if (self) self->setProgram(i); }, true, ownName.isEmpty() && i == cur); m.sub("Programme des Plug-ins", sub.m); }
        const auto own = ownPresets(type);
        if (!own.empty()) { m.head("Eigene Presets"); for (auto& o : own) m.item(o.name, [self, name = o.name] { if (self) self->applyOwn(name); }, true, o.name == ownName); }
        m.sep().item("Als eigenes Preset speichern …"_u, [self] { if (self) ask("Preset speichern", self->ownName.isNotEmpty() ? self->ownName : self->plug ? self->plug->info.name : juce::String(), [self](juce::String t) { if (self) self->saveOwn(t); }); });
        if (!own.empty()) { Menu sub; for (auto& o : own) sub.item(o.name, [self, name = o.name] { if (self) { removePreset(self->type, name); if (self->ownName == name) { self->ownName.clear(); self->updateName(); } } }); m.sub("Eigenes Preset löschen"_u, sub.m); }
        return m.m;
    }

    // ---------------- updates
    void changed(uint32_t w) override {
        if (!(w & (Channels | Mixer | Params | Autos | Whole | Playlist))) return;
        if (!channel() && !fx()) return;
        updateName(); if (head.mix) head.mix->refresh(); if (const auto* f = fx()) head.led.set(f->on);
        if (knobs.isVisible()) knobs.refresh(); repaint(); if (getParentComponent()) getParentComponent()->repaint(0, 0, getParentWidth(), 28);
    }
    /** something of Taktwerk lies over the window: the native editor would hide it */
    bool covered() const {
        const auto* frame = getParentComponent(); const auto* main = frame ? frame->getParentComponent() : nullptr; if (!main) return false;
        const auto area = main->getLocalArea(&box, box.getLocalBounds());
        if (auto* modal = juce::Component::getCurrentlyModalComponent()) if (modal->getPeer() == getPeer() && main->getLocalArea(modal, modal->getLocalBounds()).intersects(area)) return true;
        for (int i = main->getIndexOfChildComponent(frame) + 1; i < main->getNumChildComponents(); i++) { const auto* c = main->getChildComponent(i); if (c->isVisible() && !dynamic_cast<const juce::Label*>(c) && c->getBounds().intersects(area)) return true; }
        return false;
    }
    void frame(double, bool playing) override {
        attach();
        if (box.ed) { const bool under = covered(); if (under != box.hidden) { box.hidden = under; box.ed->setVisible(!under); box.repaint(); } }
        const auto t = service->last(moduleId()); if (t.name != touchedName) { touchedName = t.name; repaint(getLocalBounds().removeFromBottom(kFoot)); }
        if (playing && knobs.isVisible() && s.ui.song && !s.p().autos.empty()) knobs.refresh();
    }
};
} // namespace

std::unique_ptr<View> makeView(Session& s, const PluginRef& r) {
    auto w = std::make_unique<Window>(s, r); if (!w->channel() && !w->fx()) return nullptr;
    return w;
}
} // namespace ui::vst
