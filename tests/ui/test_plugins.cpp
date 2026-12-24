// Plug-in windows: every module opens, is drawn and timed; presets, handles, data edits and menus change the project.
#include <chrono>
#include "Driver.h"
#include "MainView.h"
#include "plugins/FxViews.h"
#include "plugins/Live.h"
#include "plugins/PluginView.h"
#include "plugins/SamplerViews.h"
#include "views/SampleEditor.h"
using namespace ui;
using namespace ui::plug;
namespace {
/** what MainView's floating window does: title row, header, view */
struct Host : juce::Component {
    std::unique_ptr<View> v; PluginView* p;
    explicit Host(std::unique_ptr<View> x) : v(std::move(x)), p(dynamic_cast<PluginView*>(v.get())) { addAndMakeVisible(*v); addAndMakeVisible(*v->header()); fit(); }
    void fit() { setSize(v->getWidth(), v->getHeight() + 28); resized(); }
    void resized() override { if (!v) return; v->setBounds(0, 28, v->getWidth(), v->getHeight()); v->header()->setBounds(std::min(170, getWidth() / 3), 2, getWidth() - std::min(170, getWidth() / 3) - 26, 24); }
    void paint(juce::Graphics& g) override { g.fillAll(col::panel); g.setColour(col::panel2); g.fillRect(0, 0, getWidth(), 28); g.setColour(col::ink); g.setFont(font(13, true)); g.drawText(v->getName(), 10, 0, std::min(160, getWidth() / 3 - 10), 28, juce::Justification::centredLeft, true); }
};
struct Win {
    Session& s; PluginRef ref; std::unique_ptr<Host> h; PluginView& v;
    static PluginRef channel(Session& s, const std::string& type) {
        std::string id; s.edit("Kanal", Channels, [&](tk::Project& p) { id = p.channels[(size_t)tk::ops::addChannel(p, type)].id; }); return { id, -1, {} };
    }
    static PluginRef effect(Session& s, const std::string& type, int insert = 3) {
        PluginRef r; r.insert = insert; s.edit("Effekt", Mixer, [&](tk::Project& p) { auto f = tk::ops::newFx(type); r.fx = f.id; for (auto& slot : p.inserts[(size_t)insert].fx) if (slot.type.empty()) { slot = f; return; } p.inserts[(size_t)insert].fx.back() = f; }); return r;
    }
    static std::unique_ptr<Host> open(Session& s, const PluginRef& r) { auto v = makePluginView(s, r); REQUIRE(v != nullptr); return std::make_unique<Host>(std::move(v)); }
    Win(Session& x, PluginRef r) : s(x), ref(std::move(r)), h(open(s, ref)), v(*h->p) {}
    const tk::PChannel& ch() const { return s.p().channels[(size_t)s.channel(ref.channel)]; }
    const tk::PFx& fx() const { for (auto& f : s.p().inserts[(size_t)ref.insert].fx) if (f.id == ref.fx) return f; FAIL("no fx"); static tk::PFx none; return none; }
};
template <class T> void collect(juce::Component& c, std::vector<T*>& out) { if (auto* t = dynamic_cast<T*>(&c)) out.push_back(t); for (auto* k : c.getChildren()) collect(*k, out); }
template <class T> std::vector<T*> all(juce::Component& c) { std::vector<T*> v; collect(c, v); return v; }
Graph& graph(Win& w, const juce::String& title) { for (auto* g : all<Graph>(w.v)) if (g->getTitle() == title) return *g; FAIL("no graph " << title.toStdString()); std::abort(); }
bool invoke(const juce::PopupMenu& m, const juce::String& text) {
    for (juce::PopupMenu::MenuItemIterator it(m, true); it.next();) { auto& i = it.getItem(); if (i.text == text && i.action) { i.action(); return true; } } return false;
}
/** drags handle i of a graph by (dx, dy) */
void pull(Graph& g, int i, float dx, float dy) { const auto l = g.list(); REQUIRE(i < (int)l.size()); Driver d(g); d.drag(l[(size_t)i].at, l[(size_t)i].at + juce::Point<float>(dx, dy)); }
double paintMs(juce::Component& c) { double best = 1e9; juce::Image img(juce::Image::ARGB, c.getWidth(), c.getHeight(), true); for (int i = 0; i < 5; i++) { const auto a = std::chrono::steady_clock::now(); { juce::Graphics g(img); c.paintEntireComponent(g, true); } best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count()); } return best; }
}

TEST_CASE("plugins: every instrument and effect opens with sensible size, controls and paint time") {
    Rig r; auto& s = r.s; setPresetFile(juce::File::createTempFile(".json"));
    CHECK(makePluginView(s, { "nope", -1, {} }) == nullptr);
    CHECK(tk::Defs::get().instruments.size() == 14); CHECK(tk::Defs::get().effects.size() == 26);
    double worst = 0; std::string worstName;
    for (const bool inst : { true, false }) {
        std::vector<std::string> ids; for (auto& [id, d] : inst ? tk::Defs::get().instruments : tk::Defs::get().effects) ids.push_back(id); std::sort(ids.begin(), ids.end());
        for (auto& id : ids) {
            CAPTURE(id); Win w(s, inst ? Win::channel(s, id) : Win::effect(s, id));
            CHECK(w.v.getName().isNotEmpty()); CHECK(w.v.getWidth() >= 340); CHECK(w.v.getWidth() <= 640); CHECK(w.v.getHeight() > 60); CHECK(w.v.getHeight() <= 780);
            for (auto* g : all<Graph>(w.v)) { CHECK(g->getWidth() > 40); for (auto& h : g->list()) { CHECK(std::isfinite(h.at.x)); CHECK(std::isfinite(h.at.y)); } }
            const double ms = paintMs(*w.h); if (ms > worst) { worst = ms; worstName = id; } CHECK(ms < 30);
            Driver d(*w.h); d.shot(juce::String(inst ? "i-" : "e-") + str(id));
            if (inst) { w.v.showTab(1); w.h->fit(); CHECK(w.v.tab() == 1); if (id == "sampler") d.shot("channel-tab"); w.v.showTab(0); }
            if (id == "sampler" || id == "eq" || id == "comp") { w.v.setSize(340, w.v.getHeight()); w.h->fit(); d.shot(juce::String("narrow-") + str(id)); }
        }
    }
    MESSAGE("slowest full repaint: " << worstName << " " << worst << " ms");
}

TEST_CASE("plugins: presets, own presets on disk, randomise, undo") {
    Rig r; auto& s = r.s; const auto file = juce::File::createTempFile(".json"); setPresetFile(file);
    Win w(s, Win::channel(s, "triosc")); const auto before = w.ch().params; const int factory = (int)w.v.ctx.def->presets.size(); REQUIRE(factory > 3);
    CHECK(w.v.presetCount() == factory); w.v.stepPreset(1); CHECK(w.v.presetIndex() == 0); CHECK(w.v.presetName() == str(w.v.ctx.def->presets[0].name)); w.v.stepPreset(-1); CHECK(w.v.presetIndex() == factory - 1);
    CHECK(invoke(w.v.presetMenu(), str(w.v.ctx.def->presets[2].name))); CHECK(w.v.presetIndex() == 2); CHECK(s.undoLabel().startsWith("Preset ")); s.undo(); s.undo(); s.undo(); CHECK(w.ch().params == before);
    w.v.ctx.set("fCut", 777); CHECK(w.v.savePreset("Meins")); CHECK(file.existsAsFile()); CHECK(w.v.presetCount() == factory + 1); CHECK(w.v.presetName() == "Meins");
    CHECK(invoke(w.v.presetMenu(), "Grundeinstellung")); CHECK(w.v.ctx.val("fCut") == doctest::Approx(6000));
    { Win again(s, w.ref); CHECK(again.v.presetCount() == factory + 1); again.v.applyPreset(factory); CHECK(again.v.ctx.val("fCut") == doctest::Approx(777)); }
    const auto p = w.ch().params; CHECK(invoke(w.v.presetMenu(), "Zufällig variieren"_u)); CHECK(w.ch().params != p); CHECK(s.undoLabel() == "Klang variieren"); s.undo(); CHECK(w.ch().params == p);
    for (size_t i = 0; i < p.size(); i++) CHECK(w.ch().params[i] >= w.v.ctx.def->params[i].min);
    w.v.removePreset(0); CHECK(w.v.presetCount() == factory);
    Win sc(s, Win::effect(s, "comp")); sc.v.ctx.set("sc", 1); sc.v.applyPreset(1); CHECK(sc.v.ctx.val("sc") == 1);
}

TEST_CASE("plugins: knobs, header, sidechain list, channel page, keyboard") {
    Rig r; auto& s = r.s;
    Win w(s, Win::effect(s, "comp", 4));
    Knob* ratio = nullptr; for (auto* k : all<Knob>(w.v)) if (k->path() == w.v.ctx.path("ratio")) ratio = k; REQUIRE(ratio != nullptr);
    const float a = w.v.ctx.val("ratio"); const auto label = s.undoLabel(); { Driver d(*ratio); d.drag({ 28, 30 }, { 28, -30 }); } CHECK(w.v.ctx.val("ratio") > a); s.undo(); CHECK(w.v.ctx.val("ratio") == doctest::Approx(a)); CHECK(s.undoLabel() == label);
    juce::ComboBox* side = nullptr; for (auto* b : all<juce::ComboBox>(w.v)) if (b->getTitle() == "Sidechain-Quelle") side = b; REQUIRE(side != nullptr);
    CHECK(side->getNumItems() == (int)s.p().inserts.size() - 1);            // "Aus" and every insert but the master and the own one
    side->setSelectedId(2, juce::sendNotificationSync); CHECK(w.v.ctx.val("sc") == 1); s.undo();
    Led* led = all<Led>(*w.h).at(0); REQUIRE(w.fx().on); led->click(); CHECK_FALSE(w.fx().on); CHECK(s.undoLabel() == "Effekt ein/aus"); s.undo(); CHECK(w.fx().on);
    for (auto* f : all<Fader>(*w.h)) { paintMs(*f); Driver d(*f); d.drag({ f->getWidth() - 14.f, 10 }, { 14, 10 }); CHECK(w.fx().mix < .6f); } s.undo(); CHECK(w.fx().mix == doctest::Approx(1));

    Win c(s, Win::channel(s, "supersaw")); c.v.showTab(1); c.h->fit();
    juce::ComboBox *arp = nullptr, *ins = nullptr; for (auto* b : all<juce::ComboBox>(c.v)) { if (b->getTitle() == "Arp") arp = b; if (b->getTitle() == "Mixer-Insert") ins = b; } REQUIRE(arp != nullptr); REQUIRE(ins != nullptr);
    arp->setSelectedId(2, juce::sendNotificationSync); CHECK(c.ch().arpMode == 1); ins->setSelectedId(6, juce::sendNotificationSync); CHECK(c.ch().insert == 5); CHECK(s.undoLabel() == "Routing"); s.undo(); s.undo(); CHECK(c.ch().arpMode == 0);
    for (auto* comp : all<juce::Component>(c.v)) if (comp->getTitle() == "Tastatur") { Driver d(*comp); d.press({ 30, 55 }); r.advance(.05); d.release({ 30, 55 }); }
    // the window follows the project: renamed, removed
    s.edit("Umbenennen", Channels, [&](tk::Project& p) { p.channels[(size_t)s.channel(c.ref.channel)].name = "Bass X"; }); CHECK(c.v.getName().startsWith("Bass X"));
    s.edit("Löschen"_u, Channels, [&](tk::Project& p) { tk::ops::removeChannel(p, s.channel(c.ref.channel)); }); CHECK_FALSE(c.v.ctx.alive()); paintMs(*c.h);
}

TEST_CASE("plugins: envelope, filter and EQ displays write parameters, menus offer automation") {
    Rig r; auto& s = r.s;
    Win w(s, Win::channel(s, "triosc")); auto& env = graph(w, "Hüllkurve"_u);
    const float a = w.v.ctx.val("a"), dec = w.v.ctx.val("d"); const auto label = s.undoLabel(); pull(env, 0, 40, 0); CHECK(w.v.ctx.val("a") > a); CHECK(s.undoLabel() == "Hüllkurve"_u); s.undo(); CHECK(w.v.ctx.val("a") == doctest::Approx(a)); CHECK(s.undoLabel() == label);
    pull(env, 1, 30, 20); CHECK(w.v.ctx.val("d") > dec); CHECK(w.v.ctx.val("s") < .7f); s.undo();
    { Driver d(env); d.click(env.list()[0].at); CHECK(s.undoLabel() == label); }        // a click alone changes nothing
    auto& flt = graph(w, "Filter"); const float cut = w.v.ctx.val("fCut"); pull(flt, 0, -80, 0); CHECK(w.v.ctx.val("fCut") < cut * .8f); s.undo();
    const auto autos = s.p().autos.size(); CHECK(invoke(flt.menuAtPoint(flt.list()[0].at), "Automation-Clip erstellen"_u)); CHECK(s.p().autos.size() == autos + 1); CHECK(s.p().autos.back().target == w.v.ctx.path("fCut")); s.undo();

    Win e(s, Win::effect(s, "eq")); auto& g = graph(e, "EQ"); CHECK(eqDb(e.v.ctx, 1000) == doctest::Approx(0).epsilon(.01));
    const float f4 = e.v.ctx.val("b4f"); pull(g, 3, 50, -40); CHECK(e.v.ctx.val("b4f") > f4); CHECK(e.v.ctx.val("b4g") > 3); CHECK(eqDb(e.v.ctx, e.v.ctx.val("b4f")) == doctest::Approx(e.v.ctx.val("b4g")).epsilon(.1));
    { Driver d(e.h.operator*()); d.shot("eq-edited"); }
    s.undo(); CHECK(e.v.ctx.val("b4g") == 0);
    const float q = e.v.ctx.val("b4q"); { Driver d(g); d.wheel(g.list()[3].at, .2f); } CHECK(e.v.ctx.val("b4q") > q); s.undo();
    pull(g, 3, 0, -40); { Driver d(g); d.doubleClick(g.list()[3].at); } CHECK(e.v.ctx.val("b4g") == 0);
    CHECK(invoke(g.menuAtPoint(g.list()[0].at), "Low Cut 24")); CHECK(e.v.ctx.val("b1t") == 5); CHECK(eqDb(e.v.ctx, 20) < -20); CHECK(eqDb(e.v.ctx, 1000) == doctest::Approx(0).epsilon(.05));
}

TEST_CASE("plugins: sampler markers and samples, drum pads, slicer, granular") {
    Rig r; auto& s = r.s;
    Win w(s, Win::channel(s, "sampler")); auto& wave = graph(w, "Sample-Bereich");
    pull(wave, 0, 100, 0); CHECK(w.v.ctx.val("start") > .1f); CHECK(s.undoLabel() == "Sample-Bereich"); pull(wave, 1, -100, 0); CHECK(w.v.ctx.val("end") < .9f); CHECK(w.v.ctx.val("end") > w.v.ctx.val("start"));
    const auto undo = w.ch().params; loadSample(w.v.ctx, "bi/snare-808"); CHECK(w.v.ctx.text("sample") == "bi/snare-808"); CHECK(w.v.ctx.val("start") == 0); CHECK(w.v.ctx.val("end") == 1); CHECK(s.undoLabel() == "Sample laden"); s.undo(); CHECK(w.ch().params == undo);
    DropZone* zone = all<DropZone>(w.v).at(0); zone->itemDropped({ dnd::make("sample", "bi/kick-909"), nullptr, {} }); CHECK(w.v.ctx.text("sample") == "bi/kick-909");

    Win d(s, Win::channel(s, "drumpad")); Pads* pads = all<Pads>(d.v).at(0);
    pads->itemDropped({ dnd::make("sample", "bi/kick-909"), nullptr, pads->padRect(5).getCentre() }); CHECK(pads->selected == 5); CHECK(pads->pad(5)["sample"].toString() == "bi/kick-909"); CHECK(s.undoLabel() == "Pad-Sample"); s.undo(); CHECK(pads->pad(5)["sample"].toString() != "bi/kick-909");
    { Driver q(*pads); q.click(pads->padRect(2).getCentre().toFloat()); } CHECK(pads->selected == 2);
    for (auto* c : all<juce::Component>(*pads)) if (c->getTitle() == "Stimmung") { const auto label = s.undoLabel(); Driver q(*c); q.drag({ 30, 30 }, { 30, 0 }); CHECK((float)pads->pad(2)["tune"] > 2); s.undo(); CHECK((float)pads->pad(2)["tune"] == 0); CHECK(s.undoLabel() == label); }
    CHECK(invoke(pads->padMenu(2), "Pad leeren")); CHECK(pads->pad(2)["name"].toString() == "Leer"); CHECK(pads->pad(2)["sample"].toString().isEmpty()); paintMs(*d.h);

    Win sl(s, Win::channel(s, "slicer")); auto& g = graph(sl, "Scheibe verschieben"); CHECK(slices(sl.v.ctx).size() == 16);
    const double third = slices(sl.v.ctx)[2]; pull(g, 1, 8, 0); CHECK(slices(sl.v.ctx)[2] > third); s.undo(); CHECK(slices(sl.v.ctx)[2] == doctest::Approx(third));
    const float step = (float)(g.getWidth() - 12) / 16; { Driver q(g); q.doubleClick({ 6 + step * 2.5f, 60 }); } CHECK(slices(sl.v.ctx).size() == 17);
    CHECK(g.keyPressed(juce::KeyPress(juce::KeyPress::deleteKey))); CHECK(slices(sl.v.ctx).size() == 16);
    CHECK(invoke(g.menuAtPoint({ 6 + step * 4.5f, 60 }), "Hier teilen")); CHECK(slices(sl.v.ctx).size() == 17); s.undo();
    Pick* cut = nullptr; for (auto* p : all<Pick>(sl.v)) if (p->text() == "Zerlegen") cut = p; REQUIRE(cut != nullptr);
    CHECK(invoke(cut->build(), "8 Teile")); CHECK(slices(sl.v.ctx).size() == 8); CHECK(invoke(cut->build(), "Normal")); CHECK(slices(sl.v.ctx).size() > 4);
    invoke(cut->build(), "16 Teile"); s.edit("Pattern", Patterns, [&](tk::Project& p) { tk::ops::addPattern(p, "Leer"); }); s.ui.pattern = s.p().patterns.back().id;
    CHECK(slicesToPattern(sl.v.ctx) == 16); const auto& notes = s.p().patterns[(size_t)s.curPattern()].notes[(size_t)s.channel(sl.ref.channel)]; REQUIRE(notes.size() == 16); CHECK(notes[0].key == 60); CHECK(notes[15].key == 75); CHECK(notes[1].t == doctest::Approx(notes[0].d)); CHECK(notes[0].uid != notes[1].uid); CHECK(s.undoLabel() == "Slices ins Pattern");

    Win gr(s, Win::channel(s, "granular")); auto& cloud = graph(gr, "Position und Streuung"); const float pos = gr.v.ctx.val("pos"); pull(cloud, 0, 60, 0); CHECK(gr.v.ctx.val("pos") > pos);
}

TEST_CASE("plugins: instrument and effect displays") {
    Rig r; auto& s = r.s;
    Win fm(s, Win::channel(s, "fm")); auto& alg = graph(fm, "Operator-Pegel"); { const auto l = alg.list(); REQUIRE(l.size() == 6); const float l2 = fm.v.ctx.val("l2"); pull(alg, 1, 0, -30); CHECK(fm.v.ctx.val("l2") > l2 + .2f); Driver d(*fm.h); d.shot("fm-op2"); s.undo(); CHECK(fm.v.ctx.val("l2") == doctest::Approx(l2)); }
    Win org(s, Win::channel(s, "organ")); auto& bars = graph(org, "Zugriegel"); { Driver d(bars); d.drag({ bars.getWidth() / 9.f * 4.5f, 20 }, { bars.getWidth() / 9.f * 4.5f, 150 }); } CHECK(org.v.ctx.val("db5") == 8); s.undo(); CHECK(org.v.ctx.val("db5") == 0);
    Win ds(s, Win::channel(s, "drumsynth")); Chips* chips = all<Chips>(ds.v).at(0); const float f = ds.v.ctx.val("body"); chips->select(3); CHECK(ds.v.ctx.val("model") == 3); CHECK(ds.v.ctx.val("body") != f); s.undo(); CHECK(ds.v.ctx.val("model") == 0); CHECK(ds.v.ctx.val("body") == doctest::Approx(f));
    auto drag = [&](const char* type, const char* title, int handle, float dx, float dy, const char* param) {
        CAPTURE(type); Win w(s, Win::effect(s, type)); auto& g = graph(w, str(title)); const float a = w.v.ctx.val(param); pull(g, handle, dx, dy); CHECK(w.v.ctx.val(param) != doctest::Approx(a)); s.undo(); CHECK(w.v.ctx.val(param) == doctest::Approx(a));
    };
    drag("filter", "Filter", 0, 60, 0, "cut"); drag("formant", "Formant", 0, 60, 0, "vowel"); drag("reverb", "Hall", 0, 60, 0, "decay"); drag("delay", "Delay", 0, 80, 0, "div"); drag("comp", "Kennlinie", 0, -50, 0, "thr"); drag("gate", "Kennlinie", 0, 40, 0, "thr"); drag("sidechain", "Kennlinie", 0, 0, 30, "amt"); drag("limiter", "Limiter", 0, 0, 40, "ceil");
    drag("transient", "Transienten", 0, 0, 30, "attack"); drag("multiband", "Multiband", 0, 30, 0, "x1"); drag("multiband", "Multiband", 3, 0, -30, "g2"); drag("distortion", "Distortion", 0, 0, -40, "drive"); drag("crusher", "Bitcrusher", 0, 40, 20, "rate"); drag("exciter", "Exciter", 0, 30, -20, "amt"); drag("vinyl", "Vinyl", 1, -40, 0, "hi");
    drag("chorus", "Chorus", 0, 40, 0, "rate"); drag("flanger", "Modulation", 0, -60, 0, "depth"); drag("phaser", "Modulation", 0, -60, 0, "depth"); drag("tremolo", "Tremolo", 0, 0, -30, "depth"); drag("ring", "Ringmodulator", 0, 40, 0, "freq"); drag("pitch", "Pitch", 0, 60, 0, "semi"); drag("stereo", "Stereo", 0, 30, 30, "width"); drag("gain", "Gain", 0, -60, 0, "gain");
    { Win c(s, Win::effect(s, "comp")); c.v.ctx.set("makeup", 0); c.v.ctx.set("knee", 0); CHECK(dynOut(c.v.ctx, -40) == doctest::Approx(-40)); CHECK(dynOut(c.v.ctx, 0) == doctest::Approx(c.v.ctx.val("thr") + -c.v.ctx.val("thr") / c.v.ctx.val("ratio"))); }
    { Win c(s, Win::effect(s, "conv")); graph(c, "Faltung"); DropZone* z = all<DropZone>(c.v).at(0); z->itemDropped({ dnd::make("sample", "bi/snare-808"), nullptr, {} }); CHECK(c.v.ctx.text("sample") == "bi/snare-808"); CHECK(c.v.ctx.val("ir") == 0); Driver d(*c.h); d.shot("conv-sample"); }
}

TEST_CASE("plugins: pump curve edits the effect data") {
    Rig r; auto& s = r.s; Win w(s, Win::effect(s, "pump")); auto& g = graph(w, "Pumpe zeichnen"); const auto start = pumpPoints(w.v.ctx); REQUIRE(start.size() == 4);
    const juce::Point<float> free(10 + (g.getWidth() - 20) * .8f, 120); const auto label = s.undoLabel();
    { Driver d(g); d.drag(free, free + juce::Point<float>(20, 30)); } auto p = pumpPoints(w.v.ctx); REQUIRE(p.size() == 5); CHECK(p[3].x == doctest::Approx(.8 + 20.0 / (g.getWidth() - 20)).epsilon(.02)); CHECK(p[3].y < .5); CHECK(w.fx().data.find("points") != std::string::npos);
    s.undo(); CHECK(pumpPoints(w.v.ctx).size() == 4); CHECK(s.undoLabel() == label);
    pull(g, 1, 40, 0); CHECK(pumpPoints(w.v.ctx)[1].x > start[1].x); s.undo();
    const int bend = 4;   // the first circle follows the points
    pull(g, bend, 0, -25); CHECK(pumpPoints(w.v.ctx)[1].c > start[1].c); CHECK(invoke(g.menuAtPoint(g.list()[bend].at), "Krümmung zurücksetzen"_u)); CHECK(pumpPoints(w.v.ctx)[1].c == 0);
    { Driver d(g); d.doubleClick(g.list()[1].at); } CHECK(pumpPoints(w.v.ctx).size() == 3);
    CHECK(invoke(g.menuAtPoint(free), "Gate 1/2")); CHECK(pumpPoints(w.v.ctx).size() == 5); CHECK(pumpAt(pumpPoints(w.v.ctx), .25) == doctest::Approx(1)); CHECK(pumpAt(pumpPoints(w.v.ctx), .75) == doctest::Approx(0));
    Driver d(*w.h); d.shot("pump-gate");
}

TEST_CASE("plugins: inside the main window, sized to fit, following automation") {
    Rig r; auto& s = r.s; MainView m(s); m.setSize(1200, 700); m.setVisible(true);
    const auto ref = Win::channel(s, "triosc"); m.openPlugin(ref); PluginView* v = nullptr; for (auto* p : all<PluginView>(m)) v = p; REQUIRE(v != nullptr);
    CHECK(v->getHeight() <= 700 - 90); CHECK(v->getParentComponent()->getHeight() == v->getHeight() + 28); CHECK(v->getParentComponent()->getBottom() <= 700);
    v->showTab(1); CHECK(v->getParentComponent()->getHeight() == v->getHeight() + 28); v->showTab(0);
    const auto path = v->ctx.path("fCut"); s.edit("Automation", Autos | Playlist, [&](tk::Project& p) { const int a = tk::ops::addAuto(p, path, 384 * 4); p.autos[(size_t)a].pts = { { 0, 0, 0, false, false }, { 384 * 4, 1, 0, false, false } }; tk::PClip c {}; c.type = tk::PClip::Auto; c.ref = a; c.d = 384 * 4; c.gain = c.rate = 1; c.uid = tk::newUid(); c.track = tk::ops::freeTrack(p, 0, c.d); tk::ops::growTracks(p, c.track + 1); p.clips.push_back(c); });
    s.setSong(true); s.seek(0); s.play(); r.advance(.2); m.frame(); const float first = v->ctx.get("fCut"); r.advance(1.5); m.frame(); CHECK(v->ctx.get("fCut") > first); CHECK(v->ctx.val("fCut") == doctest::Approx(6000));
    double worst = 0; for (int i = 0; i < 20; i++) { r.advance(.02); const auto a = std::chrono::steady_clock::now(); v->frame(s.tick(), true); worst = std::max(worst, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count()); } MESSAGE("frame() while automated: " << worst << " ms"); CHECK(worst < 8);
    s.stop(); m.openPlugin(Win::effect(s, "eq", 2)); Driver d(m); d.shot("main-window");
    s.edit("Kanal entfernen", Channels, [&](tk::Project& p) { tk::ops::removeChannel(p, s.channel(ref.channel)); }); CHECK(all<PluginView>(m).size() == 1);
}

TEST_CASE("plugins: sample instruments open the sample editor") {
    Rig r; auto& s = r.s; const auto before = openSampleEditorHook; std::string opened; openSampleEditorHook = [&](Session&, const std::string& id, int64_t) { opened = id; };
    { Win w(s, Win::channel(s, "sampler")); Btn* edit = nullptr; for (auto* b : all<Btn>(w.v)) if (b->getButtonText() == "Bearbeiten") edit = b; REQUIRE(edit != nullptr); edit->onClick(); CHECK(opened == "bi/kick-punch"); Driver d(*w.h); d.shot("sampler-edit"); }
    { Win w(s, Win::channel(s, "drumpad")); CHECK(invoke(all<Pads>(w.v).at(0)->padMenu(1), "Im Sample-Editor öffnen"_u)); CHECK(opened == "bi/kick-808"); }
    openSampleEditorHook = before;
}

namespace {
/** a plain sine A4 on its own channel into insert 3 */
std::string sineInto3(Session& s) {
    const auto ref = Win::channel(s, "triosc");
    s.edit("Sinus", Channels, [&](tk::Project& p) { auto& c = p.channels[(size_t)s.channel(ref.channel)]; const auto& d = *s.instrument("triosc"); c.insert = 3; c.vol = .8f; for (auto [id, v] : { std::pair<const char*, float> { "w1", 0 }, { "vol1", 1 }, { "vol2", 0 }, { "vol3", 0 }, { "fType", 5 }, { "s", 1 }, { "drive", 0 }, { "chorus", 0 } }) c.params[(size_t)d.index(id)] = v; });
    return ref.channel;
}
/** audio and display refreshes side by side */
void run(Rig& r, Host& h, double seconds) { for (double t = 0; t < seconds; t += .02) { r.advance(.02); h.p->frame(0, false); juce::Thread::sleep(2); } }
}

TEST_CASE("plugins: live spectrum, analyzer and gain reduction") {
    Rig r; auto& s = r.s; s.setEngine(std::make_unique<tk::Engine>(48000, 0));
    const auto channel = sineInto3(s);
    Win eq(s, Win::effect(s, "eq")), comp(s, Win::effect(s, "comp")), scope(s, Win::effect(s, "scope"));
    comp.v.ctx.set("thr", -50); comp.v.ctx.set("ratio", 15); comp.v.ctx.set("makeup", 0); s.flush();
    auto& g = graph(eq, "EQ"); REQUIRE(g.spectrum != nullptr); auto& red = graph(comp, "Absenkung"); REQUIRE(red.history != nullptr); auto& an = graph(scope, "Analyse"); REQUIRE(an.scope != nullptr);
    CHECK(all<Chips>(scope.v).size() == 1); CHECK(all<Knob>(scope.v).size() >= 3);      // the analyzer's controls are back
    // hidden windows read nothing
    s.noteOn(channel, 69, 1); run(r, *eq.h, .2); CHECK(g.spectrum->peakFrequency(48000) == 0);
    for (Win* w : { &eq, &comp, &scope }) w->h->setVisible(true);
    for (int i = 0; i < 40; i++) { r.advance(.02); eq.v.frame(0, false); comp.v.frame(0, false); scope.v.frame(0, false); juce::Thread::sleep(2); }
    CHECK(g.spectrum->peakFrequency(48000) == doctest::Approx(440).epsilon(.02));
    CHECK(an.scope->spectrum.peakFrequency(48000) == doctest::Approx(440).epsilon(.02));
    CHECK(red.history->now < -3); CHECK(an.scope->peakDb > -60); CHECK(an.scope->momentary > -60); CHECK(an.scope->correlation > .9f);
    { Driver d(*eq.h); d.shot("live-eq"); } { Driver d(*comp.h); d.shot("live-comp"); }
    double worst = 0; for (int mode = 0; mode < 5; mode++) { scope.v.ctx.set("mode", (float)mode); s.flush(); run(r, *scope.h, .05); paintMs(*scope.h); run(r, *scope.h, .3); worst = std::max(worst, paintMs(an)); Driver d(*scope.h); d.shot("live-analyzer-" + juce::String(mode)); }
    for (auto* b : all<Btn>(scope.v)) if (b->getButtonText() == "Zurücksetzen"_u) b->onClick(); CHECK(an.scope->integrated < -100);
    MESSAGE("slowest analyzer display repaint: " << worst << " ms");
    s.noteOff(channel, 69); run(r, *comp.h, 1.5); CHECK(red.history->now > -1);
}

TEST_CASE("plugins: live displays survive the effect and the engine going away") {
    Rig r; auto& s = r.s; const auto channel = sineInto3(s);
    std::vector<std::unique_ptr<Win>> wins; for (const char* t : { "eq", "filter", "comp", "sidechain", "gate", "limiter", "multiband", "transient", "pump", "scope" }) { wins.push_back(std::make_unique<Win>(s, Win::effect(s, t, 3 + (int)wins.size() / 8))); wins.back()->h->setVisible(true); }
    auto all_ = [&] { for (auto& w : wins) { w->v.frame(0, s.playing()); paintMs(*w->h); } };
    s.flush(); s.noteOn(channel, 69, 1); s.setSong(true); s.play(); r.advance(.2); all_(); r.advance(.2); all_();
    s.setEngine(nullptr); all_(); all_();
    s.setEngine(std::make_unique<tk::Engine>(44100, 0)); all_(); r.advance(.1); all_();
    s.edit("Effekte entfernen", Mixer, [&](tk::Project& p) { for (auto& slot : p.inserts[3].fx) slot = {}; }); s.flush(); r.advance(.1); all_();
    s.edit("Insert entfernen", Mixer, [&](tk::Project& p) { tk::ops::removeInsert(p, 3); }); s.flush(); r.advance(.1); all_();
    CHECK_FALSE(wins[0]->v.ctx.alive());
}

TEST_CASE("plugins: ring modulator marker sits on its frequency") {
    Rig r; auto& s = r.s; Win w(s, Win::effect(s, "ring")); auto& g = graph(w, "Ringmodulator");
    CHECK(g.list()[0].at.x == doctest::Approx(fx(w.v.ctx.val("freq"), (float)g.getWidth())).epsilon(.001)); w.v.ctx.set("freq", 2000); CHECK(g.list()[0].at.x == doctest::Approx(fx(2000, (float)g.getWidth())).epsilon(.001));
    pull(g, 0, -60, 0); CHECK(w.v.ctx.val("freq") < 1500);
    Driver d(*w.h); d.shot("ring");
}

TEST_CASE("plugins: preset names, replacing, deleting, undo, corrupt file") {
    Rig r; auto& s = r.s; const auto file = juce::File::createTempFile(".json"); setPresetFile(file); juce::String said; s.toast = [&](const juce::String& t) { said = t; };
    Win w(s, Win::channel(s, "triosc")); const int n = (int)w.v.ctx.def->presets.size();
    w.v.ctx.set("fCut", 500); CHECK(w.v.savePreset("A")); CHECK(w.v.savePreset("B")); w.v.ctx.set("fCut", 900);
    CHECK(w.v.hasOwnPreset("A")); CHECK_FALSE(w.v.hasOwnPreset("Z"));                     // what the menu asks before replacing
    CHECK(w.v.savePreset("A")); CHECK(w.v.presetCount() == n + 2); w.v.applyPreset(n); CHECK(w.v.ctx.val("fCut") == doctest::Approx(900));
    w.v.applyPreset(n + 1); CHECK(w.v.presetName() == "B"); w.v.removePreset(0); CHECK(w.v.presetName() == "B"); CHECK(w.v.presetIndex() == n);
    w.v.applyPreset(1); const auto second = w.v.presetName(); s.undo(); CHECK(w.v.presetName() == "B"); s.redo(); CHECK(w.v.presetName() == second); s.undo(); s.undo(); CHECK(w.v.presetName() == "Preset");          // "A" is deleted by now
    file.replaceWithText("{ kaputt"); CHECK(w.v.presetCount() == n); CHECK(said.contains(".bak")); const auto bak = file.getSiblingFile(file.getFileName() + ".bak"); CHECK(bak.loadFileAsString() == "{ kaputt");
    CHECK(w.v.savePreset("C")); CHECK(bak.loadFileAsString() == "{ kaputt"); bak.deleteFile(); s.toast = [](auto&) {};
}

TEST_CASE("plugins: wavetable display is cached and cheap") {
    Rig r; auto& s = r.s; Win w(s, Win::channel(s, "wavetable")); auto& g = graph(w, "Position"); const double ms = paintMs(g); MESSAGE("wavetable display: " << ms << " ms, window: " << paintMs(*w.h) << " ms"); CHECK(ms < 3);
    w.v.ctx.set("table", 5); paintMs(g); { Driver d(*w.h); d.shot("wavetable-cached", 2); }
}

TEST_CASE("plugins: effect titles fit beside the header") {
    Rig r; auto& s = r.s;
    for (auto& [id, def] : tk::Defs::get().effects) { CAPTURE(id); Win w(s, Win::effect(s, id)); CHECK(w.v.getName() == str(def.name)); CHECK(juce::GlyphArrangement::getStringWidth(font(13, true), w.v.getName()) <= (float)std::min(160, w.v.getWidth() / 3 - 10)); }
    Win w(s, Win::effect(s, "stereo")); Driver d(*w.h); d.shot("title");
}

TEST_CASE("plugins: a replaced instrument is not edited by the old window") {
    Rig r; auto& s = r.s; Win w(s, Win::channel(s, "triosc"));
    s.edit("Instrument ersetzen", Channels, [&](tk::Project& p) { auto& c = p.channels[(size_t)s.channel(w.ref.channel)]; const auto& d = *s.instrument("supersaw"); c.type = "supersaw"; c.params = d.defaults(); });
    const auto before = w.ch().params; const auto label = s.undoLabel();
    CHECK_FALSE(w.v.ctx.alive());
    CHECK_FALSE(all<juce::Viewport>(w.v).at(0)->isVisible()); CHECK_FALSE(w.v.header()->isVisible()); w.v.applyPreset(1); w.v.randomise(); CHECK(w.ch().params == before); CHECK(s.undoLabel() == label);
    s.undo(); CHECK(w.v.ctx.alive()); CHECK(all<juce::Viewport>(w.v).at(0)->isVisible());
}
