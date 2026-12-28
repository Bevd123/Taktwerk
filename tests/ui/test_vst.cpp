// VST3 host: scanning in child processes, plug-ins as engine modules, their windows, the browser and menus, the crash guard.
// Loads the plug-ins built from tests/ui/vstplugins (see app/src/vst/vst.cmake).
#ifdef TK_VST_TESTDIR
#include "Driver.h"
#include "MainView.h"
#include "Recorder.h"
#include "vst/Ui.h"
#include "views/Browser.h"
#include "views/Mixer.h"
#include "views/RackView.h"
#include <chrono>
#include <cstdlib>
#if JUCE_LINUX
#include <dlfcn.h>
#endif
using namespace ui;

namespace {
void pump(int ms) { Driver::pump(ms); }
bool waitFor(const std::function<bool()>& f, int ms = 20000) { for (int i = 0; i < ms / 10; i++) { if (f()) return true; pump(10); } return f(); }

/** own settings folder, the test plug-ins plus a crashing and a hanging copy, and a catalogue that knows only them */
struct Plugins {
    juce::File root, folder, cache; std::string synth, fx;
    Plugins() {
        root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("tkvst-" + juce::String::toHexString(juce::Random::getSystemRandom().nextInt64()));
        folder = root.getChildFile(".vst3"); folder.createDirectory(); /* as on Linux: a folder that looks like a plug-in by its name */ cache = root.getChildFile("vst/plugins.xml");
#if JUCE_WINDOWS
        _putenv_s("TK_SETTINGS", root.getFullPathName().toRawUTF8());
#else
        setenv("TK_SETTINGS", root.getFullPathName().toRawUTF8(), 1);
#endif
        const juce::File built(TK_VST_TESTDIR);
        for (auto* n : { "TkTestSynth", "TkTestFx" }) REQUIRE(built.getChildFile(juce::String(n) + ".vst3").copyDirectoryTo(folder.getChildFile(juce::String(n) + ".vst3")));
        for (auto* n : { "TkCrash", "TkHang" }) {
            const auto d = folder.getChildFile(juce::String(n) + ".vst3"); REQUIRE(built.getChildFile("TkTestFx.vst3").copyDirectoryTo(d));
            for (const auto& e : juce::RangedDirectoryIterator(d, true, "TkTestFx*", juce::File::findFiles)) REQUIRE(e.getFile().moveFileTo(e.getFile().getSiblingFile(juce::String(n) + e.getFile().getFileExtension())));
        }
    }
    ~Plugins() { vst::Catalog::install(nullptr); root.deleteRecursively(); }
    std::unique_ptr<vst::Catalog> make(int timeout = 4000) const { auto c = std::make_unique<vst::Catalog>(cache, juce::File(TK_VST_SCANNER)); c->setUseStandardFolders(false); c->timeoutMs = timeout; return c; }
    /** the catalogue of the program, scanned */
    void install() {
        vst::Catalog::install(make()); auto& c = vst::Catalog::get(); if (!c.everScanned()) { c.addFolder(folder); c.scan(); REQUIRE(waitFor([&] { return !c.scanning(); })); }
        for (auto& p : c.plugins()) (p.instrument ? synth : fx) = p.type;
        REQUIRE(!synth.empty()); REQUIRE(!fx.empty());
    }
};
Plugins& plugins() { static std::unique_ptr<Plugins> p; if (!p) p = std::make_unique<Plugins>(); return *p; }
/** removes the files when the last test of this file is done */
struct Installed { Installed() { plugins().install(); } ~Installed() { vst::Catalog::install(nullptr); } };

/** a session with an engine and the plug-in service; advance() pulls audio */
struct VstRig : Installed, Rig {
    std::shared_ptr<vst::Service> svc; juce::StringArray toasts;
    VstRig() : Rig(nullptr) { svc = vst::Service::of(s); s.toast = [this](const juce::String& t) { toasts.add(t); }; s.open(Session::newProject()); }
    std::string addSynth() { addInstrument(s, synth()); return s.ui.channel; }
    static std::string synth() { return plugins().synth; } static std::string fx() { return plugins().fx; }
    const tk::PChannel& ch(const std::string& id) { return s.p().channels[(size_t)s.channel(id)]; }
    std::shared_ptr<vst::Plug> plug(const std::string& id) { s.flush(); const auto x = s.engine()->externalPlugin(id); auto* m = dynamic_cast<const vst::Module*>(x.get()); return m ? m->plug() : nullptr; }
    int index(const tk::ModuleDef& d, const char* name) { for (size_t i = 0; i < d.params.size(); i++) if (d.params[i].name == name) return (int)i; FAIL("no parameter " << name); return -1; }
    std::string path(const std::string& cid, const char* name) { const auto* d = tk::moduleDef(ch(cid)); REQUIRE(d); return "ch/" + cid + "/p/" + d->params[(size_t)index(*d, name)].id; }
    /** what the plug-in's own window does when a control is dragged */
    void turn(vst::Plug& p, int defIndex, std::initializer_list<float> values) { auto* q = p.parameter(defIndex); REQUIRE(q); q->beginChangeGesture(); for (float v : values) { q->setValueNotifyingHost(v); svc->tick(); } q->endChangeGesture(); svc->tick(); }
    float loudness(double seconds) { std::vector<float> l(512), r(512); double sum = 0; int n = 0; for (int i = 0; i < (int)(seconds * 44100 / 512); i++) { s.engine()->process(l.data(), r.data(), 512); for (float v : l) sum += (double)v * v; n += 512; } return (float)std::sqrt(sum / std::max(1, n)); }
};
double rms(const tk::Audio& a) { double s = 0; for (float v : a.l) s += (double)v * v; return std::sqrt(s / std::max<size_t>(1, a.l.size())); }
tk::Audio render(Session& s) { tk::RenderOptions o; o.pattern = std::max(0, s.curPattern()); o.live = s.engine(); o.tail = .2; return tk::renderOffline(s.project(), o); }
void addNote(Session& s, const std::string& cid, double at = 0, float key = 69) {
    s.edit("Note", Notes, [&](tk::Project& p) { int c = -1; for (int i = 0; i < (int)p.channels.size(); i++) if (p.channels[(size_t)i].id == cid) c = i; auto& v = p.patterns[0].notes; if ((int)v.size() <= c) v.resize((size_t)c + 1); v[(size_t)c].push_back({ at, 96, key, .8f, 0, 0, false, false, false, tk::newUid() }); });
}
bool choose(const juce::PopupMenu& m, const juce::String& text) { for (juce::PopupMenu::MenuItemIterator it(m, true); it.next();) if (it.getItem().text == text && it.getItem().action && it.getItem().isEnabled) { it.getItem().action(); return true; } return false; }
bool offers(const juce::PopupMenu& m, const juce::String& text) { for (juce::PopupMenu::MenuItemIterator it(m, true); it.next();) if (it.getItem().text == text) return true; return false; }
}

TEST_CASE("vst: scanning in child processes, block list, cache, rescan of changed files") {
    auto& t = plugins(); const auto t0 = std::chrono::steady_clock::now();
    {
        auto c = t.make(); c->addFolder(t.folder); CHECK_FALSE(c->everScanned()); int messages = 0, most = 0; c->scan();
        REQUIRE(waitFor([&] { most = std::max(most, c->progress().total); messages++; return !c->scanning(); }));
        CHECK(most == 4); CHECK(c->started() == 4); CHECK(c->everScanned());
        REQUIRE(c->plugins().size() == 2); CHECK(c->plugins()[0].name == "TkTestFx"); CHECK_FALSE(c->plugins()[0].instrument); CHECK(c->plugins()[1].instrument); CHECK(c->plugins()[1].maker == "Taktwerk Test");
        CHECK(c->plugins()[1].type.rfind("ext:vst3:", 0) == 0);
        const auto blocked = c->blocked(); REQUIRE(blocked.size() == 2);
        for (auto& b : blocked) { MESSAGE(b.file << ": " << b.reason); CHECK(b.reason.contains(b.file.contains("TkCrash") ? "abgestürzt"_u : "Zeitüberschreitung"_u)); }
    }
    MESSAGE("first scan " << std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() << " s (4 s timeout for the hanging one)");
    auto c = t.make(); REQUIRE(c->plugins().size() == 2); REQUIRE(c->blocked().size() == 2); CHECK(c->folders().size() == 1);
    c->scan(); REQUIRE(waitFor([&] { return !c->scanning(); })); CHECK(c->started() == 0);                       // nothing changed
    juce::File changed; for (const auto& e : juce::RangedDirectoryIterator(t.folder.getChildFile("TkTestFx.vst3"), true, "*.so;*.vst3", juce::File::findFiles)) changed = e.getFile();
    REQUIRE(changed.existsAsFile()); changed.setLastModificationTime(changed.getLastModificationTime() + juce::RelativeTime::seconds(7));
    c->scan(); REQUIRE(waitFor([&] { return !c->scanning(); })); CHECK(c->started() == 1);
    juce::String crash; for (auto& b : c->blocked()) if (b.file.contains("TkCrash")) crash = b.file;
    c->retry(crash); REQUIRE(waitFor([&] { return !c->scanning(); })); CHECK(c->started() == 2); CHECK(c->blocked().size() == 2);
    // a plug-in that was removed leaves the catalogue
    const auto synth = t.folder.getChildFile("TkTestSynth.vst3"), away = t.root.getChildFile("away.vst3"); REQUIRE(synth.moveFileTo(away));
    c->scan(); REQUIRE(waitFor([&] { return !c->scanning(); })); CHECK(c->plugins().size() == 1);
    REQUIRE(away.moveFileTo(synth)); c->scan(); REQUIRE(waitFor([&] { return !c->scanning(); })); CHECK(c->plugins().size() == 2);
}

TEST_CASE("vst: parameters have stable ids, names, ranges and value texts") {
    VstRig r; const auto* d = vst::lookup(r.s, r.synth()); REQUIRE(d); CHECK(d->name == "TkTestSynth"); CHECK(d->id == r.synth());
    REQUIRE(d->params.size() == 4);                                        // no bypass, programs or MIDI controllers
    const auto& level = d->params[(size_t)r.index(*d, "Level")]; CHECK(level.min == 0); CHECK(level.max == 1); CHECK(level.unit == "%"); CHECK(level.def == doctest::Approx(.5)); CHECK(tk::ops::format(level, .5f) == "50 %");
    const auto& tune = d->params[(size_t)r.index(*d, "Tune")]; CHECK(tune.min == -12); CHECK(tune.max == 12); CHECK(tune.unit == "st"); CHECK(tune.def == doctest::Approx(0));
    const auto& wave = d->params[(size_t)r.index(*d, "Wave")]; REQUIRE(wave.options.size() == 3); CHECK(wave.options[2] == "Saw");
    CHECK(d->params[(size_t)r.index(*d, "Bright")].options == std::vector<std::string> { "Aus", "An" });
    for (auto& p : d->params) { CHECK(!p.id.empty()); CHECK(p.id.find('/') == std::string::npos); }
    const auto* f = vst::lookup(r.s, r.fx()); REQUIRE(f); REQUIRE(f->index("sc") >= 0);
    const auto& gain = f->params[(size_t)r.index(*f, "Gain")]; CHECK(gain.min == -24); CHECK(gain.max == 24); CHECK(gain.unit == "dB");
    const auto& delay = f->params[(size_t)r.index(*f, "Delay")]; CHECK(delay.min == 0); CHECK(delay.max == 4096);
    const auto v = juce::JSON::parse(str(d->data)); CHECK(v["name"].toString() == "TkTestSynth"); CHECK(v["maker"].toString() == "Taktwerk Test"); CHECK(v["state"].toString().isNotEmpty()); CHECK(v["file"].toString().isNotEmpty());
}

TEST_CASE("vst: instrument and effect sound in the engine, edits rebuild nothing, latency, sidechain") {
    VstRig r; auto& s = r.s; const auto id = r.addSynth(); REQUIRE(s.channel(id) >= 0); CHECK(r.ch(id).type == r.synth()); CHECK_FALSE(tk::moduleMissing(r.ch(id))); addNote(s, id);
    const double dry = rms(render(s)); CHECK(dry > .01);
    s.setValue(r.path(id, "Level"), .25f); CHECK(rms(render(s)) == doctest::Approx(dry / 2).epsilon(.1)); s.undo(); CHECK(rms(render(s)) == doctest::Approx(dry).epsilon(.02));
    // live: audition a key
    s.flush(); r.advance(.1); s.noteOn(id, 60); CHECK(r.loudness(.2) > .01f); s.noteOff(id, 60); r.advance(1.0); CHECK(r.loudness(.1) < 1e-4f);
    // effect on the channel's insert
    const int ins = r.ch(id).insert; s.ui.insert = ins; addEffect(s, r.fx()); const auto& slot = s.p().inserts[(size_t)ins].fx[0]; REQUIRE(slot.type == r.fx()); const auto fxId = slot.id;
    const auto fxPath = [&](const char* name) { const auto* d = tk::moduleDef(s.p().inserts[(size_t)ins].fx[0]); return "mx/" + std::to_string(ins) + "/fx/" + fxId + "/" + d->params[(size_t)r.index(*d, name)].id; };
    s.flush(); r.advance(.1); const int made = r.svc->provider().created; auto before = r.plug(id); REQUIRE(before);
    s.setValue("tempo", 128); s.setValue("ch/" + id + "/vol", .5f); addNote(s, id, 96, 60); s.flush(); r.advance(.1);
    CHECK(r.plug(id) == before); CHECK(r.svc->provider().created == made);
    s.undo(); s.undo(); s.undo(); s.flush();
    s.setValue(fxPath("Gain"), -12); const double quiet = rms(render(s)); CHECK(quiet < dry * .4); s.undo();
    // reported latency reaches the engine
    s.setValue(fxPath("Delay"), 1024); s.flush(); auto effect = r.plug(fxId); REQUIRE(effect);
    REQUIRE(waitFor([&] { r.advance(.05); r.svc->tick(); return effect->latency.load() == 1024; }, 3000));
    s.undo(); s.flush();
    // sidechain: the plug-in adds what arrives on its second bus
    s.setValue(fxPath("Sidechain Mix"), 100);
    std::string other; addInstrument(s, r.synth()); other = s.ui.channel; s.edit("Routing", Channels, [&](tk::Project& p) { p.channels[(size_t)s.channel(other)].insert = ins + 1; });
    s.edit("Ziel", Notes, [&](tk::Project& p) { auto& v = p.patterns[0].notes; v.resize(p.channels.size()); v[(size_t)s.channel(id)].clear(); }); addNote(s, other);
    s.edit("Send weg", Mixer, [&](tk::Project& p) { p.inserts[(size_t)ins + 1].sends = { { ins, 0.f } }; });
    const double without = rms(render(s)); s.setValue("mx/" + std::to_string(ins) + "/fx/" + fxId + "/sc", (float)(ins + 1)); const double with = rms(render(s));
    MESSAGE("sidechain off " << without << ", on " << with); CHECK(with > without + .01);
}

TEST_CASE("vst: state is saved, a missing plug-in loses nothing") {
    VstRig r; auto& s = r.s; const auto id = r.addSynth(); addNote(s, id); s.setValue(r.path(id, "Tune"), 7); s.setValue(r.path(id, "Wave"), 2);
    auto p = r.plug(id); REQUIRE(p); const auto before = r.ch(id).data;
    const auto step = s.undoLabel(); vst::syncState(s); const auto saved = s.project(); CHECK(saved->channels[(size_t)s.channel(id)].data != before); CHECK(s.undoLabel() == step);
    const auto json = saved->save(); const double sound = rms(render(s));
    s.open(tk::Project::load(json)); const auto& c = s.p().channels.back(); CHECK_FALSE(tk::moduleMissing(c)); CHECK(s.value("ch/" + c.id + "/p/" + tk::moduleDef(c)->params[(size_t)r.index(*tk::moduleDef(c), "Tune")].id) == doctest::Approx(7));
    CHECK(rms(render(s)) == doctest::Approx(sound).epsilon(.02));
    // without the plug-in: opens, keeps everything, saves the same
    r.s.setEngine(std::make_unique<tk::Engine>(44100, 0)); auto provider = tk::externalProvider(); tk::setExternalProvider(nullptr);
    const auto gone = tk::Project::load(json); REQUIRE(tk::moduleMissing(gone->channels.back())); CHECK(vst::moduleName(gone->channels.back()) == "TkTestSynth (fehlt)");
    const auto again = tk::Project::load(gone->save()); CHECK(juce::JSON::parse(str(again->channels.back().data))["state"] == juce::JSON::parse(str(saved->channels.back().data))["state"]); CHECK(again->channels.back().params.size() == saved->channels.back().params.size());
    s.open(gone); auto view = vst::makeView(s, { gone->channels.back().id }); REQUIRE(view); view->setVisible(true); Driver(*view).shot("vst-fehlt");
    tk::setExternalProvider(provider); r.svc->relink(); CHECK_FALSE(tk::moduleMissing(s.p().channels.back())); CHECK(juce::JSON::parse(str(s.p().channels.back().data))["state"] == juce::JSON::parse(str(saved->channels.back().data))["state"]);
}

TEST_CASE("vst: a control moved in the plug-in's window is one undo step and can be automated") {
    VstRig r; auto& s = r.s; const auto id = r.addSynth(); auto p = r.plug(id); REQUIRE(p); const auto* d = tk::moduleDef(r.ch(id)); const int level = r.index(*d, "Level"); const auto path = r.path(id, "Level");
    const auto undo = s.undoLabel();
    r.turn(*p, level, { .6f, .7f, .8f }); pump(50); s.flush(); r.advance(.1); CHECK(s.value(path) == doctest::Approx(.8).epsilon(.01)); CHECK(s.undoLabel().contains("Level")); CHECK(r.svc->last(id).path == path); CHECK(r.svc->last(id).name.contains("Level"));
    s.undo(); s.flush(); r.advance(.1); CHECK(s.value(path) == doctest::Approx(.5)); CHECK(s.undoLabel() == undo); CHECK(p->parameter(level)->getValue() == doctest::Approx(.5f));
    s.redo(); CHECK(s.value(path) == doctest::Approx(.8).epsilon(.01));
    auto view = vst::makeView(s, { id }); REQUIRE(view); view->setVisible(true);
    juce::Button* autoB = nullptr; for (auto* c : view->getChildren()) if (auto* b = dynamic_cast<juce::Button*>(c); b && b->getButtonText() == "Automation-Clip erstellen") autoB = b;
    REQUIRE(autoB); autoB->onClick(); REQUIRE(s.p().autos.size() == 1); CHECK(s.p().autos[0].target == path); CHECK(s.undoLabel() == "Automation-Clip"); CHECK_FALSE(s.p().autos[0].fine);
    // every gesture in the plug-in's window is a step of its own
    r.turn(*p, level, { .3f }); r.turn(*p, level, { .6f }); CHECK(s.value(path) == doctest::Approx(.6).epsilon(.01)); s.undo(); CHECK(s.value(path) == doctest::Approx(.3).epsilon(.01));
}

TEST_CASE("vst: programs and own presets, one undo step each") {
    VstRig r; auto& s = r.s; const auto id = r.addSynth(); auto p = r.plug(id); REQUIRE(p);
    const auto level = r.path(id, "Level"), wave = r.path(id, "Wave"); r.advance(.1);
    auto view = vst::makeView(s, { id }); REQUIRE(view); view->setVisible(true);
    const auto menu = [&] { r.svc->change(id, "Preset Leise", [&] { p->instance().setCurrentProgram(1); }, 100000); };
    menu();  for (int i = 0; i < 20; i++) { r.advance(.02); pump(20); r.svc->tick(); } r.svc->finish();
    CHECK(s.value(level) == doctest::Approx(.2).epsilon(.01)); CHECK(s.undoLabel() == "Preset Leise");
    pump(50); s.flush(); s.undo(); pump(50); s.flush(); r.advance(.1); CHECK(s.value(level) == doctest::Approx(.5)); CHECK(p->parameter(r.index(*tk::moduleDef(r.ch(id)), "Level"))->getValue() == doctest::Approx(.5f)); s.redo(); pump(50); s.flush(); r.advance(.1);
    CHECK(s.value(level) == doctest::Approx(.2).epsilon(.01));
    // own preset from the current sound, applied over another one
    s.setValue(wave, 1); r.advance(.1); REQUIRE(vst::savePreset(r.synth(), "Meins", juce::JSON::parse(str(p->capture()))["state"].toString())); REQUIRE(vst::ownPresets(r.synth()).size() == 1);
    s.setValue(wave, 2); s.setValue(level, .9f); r.advance(.1); s.flush();
    const auto entry = view->header(); REQUIRE(entry);
    r.svc->change(id, "Preset Meins", [&] { auto* o = new juce::DynamicObject; o->setProperty("state", vst::ownPresets(r.synth())[0].state); p->restore(utf8(juce::JSON::toString(juce::var(o), true))); }, 0);
    CHECK(s.value(level) == doctest::Approx(.2).epsilon(.01)); CHECK(s.value(wave) == 1); s.undo(); CHECK(s.value(level) == doctest::Approx(.9).epsilon(.01)); CHECK(s.value(wave) == 2);
    vst::removePreset(r.synth(), "Meins"); CHECK(vst::ownPresets(r.synth()).empty());
}

TEST_CASE("vst: plug-ins in the browser, the slot menu and the rack") {
    VstRig r; auto& s = r.s; const auto fav = plugins().root.getChildFile("browser.xml"); Browser b(s, fav); b.setSize(300, 760); b.setVisible(true); Driver d(b);
    REQUIRE(b.find("plugins")); b.toggle("plugins"); b.toggle("plugins/inst"); b.toggle("plugins/inst/Taktwerk Test"); b.toggle("plugins/fx"); b.toggle("plugins/blocked");
    const juce::String vi = "vi:" + str(r.synth()), ve = "ve:" + str(r.fx()); REQUIRE(b.find(vi)); b.toggle("plugins/fx/Taktwerk Test"); if (!b.find(ve)) b.toggle("plugins/fx/Taktwerk Test"); REQUIRE(b.find(ve));
    b.toggle("project"); if (b.find("project/channels")) b.toggle("project"); d.shot("vst-browser");
    int blockedRows = 0; juce::String vb; for (auto& row : b.rows()) if (row.kind == Browser::Kind::Blocked) { blockedRows++; vb = row.id; } CHECK(blockedRows == 2); CHECK(offers(b.menuFor(vb), "Erneut versuchen"));
    CHECK(offers(b.menuFor("plugins"), "Nach neuen Plug-ins suchen"));
    b.setQuery("taktwerk test"); CHECK(b.find(vi)); CHECK(b.find(ve)); d.shot("vst-browser-suche"); b.toggleFavourite(vi); b.setQuery({}); b.setOnlyFavourites(true); CHECK(b.find(vi)); CHECK_FALSE(b.find(ve)); b.setOnlyFavourites(false);
    b.setQuery("TkTest"); const size_t channels = s.p().channels.size(); b.activate(vi); CHECK(s.p().channels.size() == channels + 1); CHECK(s.p().channels.back().type == r.synth()); CHECK(s.p().channels.back().name == "TkTestSynth"); s.undo(); CHECK(s.p().channels.size() == channels);
    // mixer slot
    s.ui.insert = 2; CHECK(offers(mix::slotMenu(s, 2, 0), "TkTestFx")); REQUIRE(choose(mix::slotMenu(s, 2, 0), "TkTestFx")); CHECK(s.p().inserts[2].fx[0].type == r.fx()); CHECK(s.undoLabel() == "TkTestFx einfügen"_u);
    CHECK(mix::slotMenu(s, 2, 0).containsAnyActiveItems());
    // rack
    auto rack = makeRack(s); rack->setSize(900, 300); auto* rv = dynamic_cast<rack::RackView*>(rack.get()); REQUIRE(rv);
    CHECK(offers(rv->addMenu().m, "TkTestSynth")); REQUIRE(choose(rv->addMenu().m, "TkTestSynth")); CHECK(s.p().channels.back().type == r.synth());
}

TEST_CASE("vst: definitions of placed plug-ins, replacing, deleting, cloning, engine rebuild, warnings of a render") {
    VstRig r; auto& s = r.s; const auto id = r.addSynth(); addNote(s, id);
    REQUIRE(s.instrument(r.synth())); CHECK(s.instrument(r.synth())->params.size() == 4); REQUIRE(s.effect(r.fx()));
    s.ui.insert = 2; addEffect(s, r.fx()); const auto fxId = s.p().inserts[2].fx[0].id;
    { Browser b(s, plugins().root.getChildFile("used.xml")); b.setSize(300, 760); b.toggle("project"); if (!b.find("project/fx")) b.toggle("project"); b.toggle("project/fx"); CHECK(b.find("pf:" + str(fxId))); }
    // replacing: ext follows the type, both ways
    auto rack = makeRack(s); rack->setSize(900, 300); auto* rv = dynamic_cast<rack::RackView*>(rack.get()); REQUIRE(rv);
    rv->replaceInstrument(id, "sampler", -1); CHECK(r.ch(id).type == "sampler"); CHECK_FALSE(r.ch(id).ext.def);
    rv->replaceInstrument(id, r.synth(), -1); REQUIRE(r.ch(id).ext.def); CHECK(r.ch(id).params.size() == 4);
    s.ui.channel = id; s.uiChanged(); addInstrument(s, r.synth(), -1, true); REQUIRE(r.ch(id).ext.def); CHECK(r.ch(id).params.size() == 4);
    const auto path = r.path(id, "Level"); const int level = r.index(*tk::moduleDef(r.ch(id)), "Level");
    // the plug-in changes without telling anybody: deleting, cloning and a new engine still know it
    auto silently = [&](float v) { auto p = r.plug(id); REQUIRE(p); r.advance(.05); p->parameter(level)->setValue(v); };
    silently(.9f); rv->cloneChannel(id, false); CHECK(s.value("ch/" + s.ui.channel + "/p/" + tk::moduleDef(r.ch(id))->params[(size_t)level].id) == doctest::Approx(.9).epsilon(.01));
    silently(.8f); rv->deleteChannel(id); CHECK(s.channel(id) < 0); s.undo(); CHECK(s.value(path) == doctest::Approx(.8).epsilon(.01));
    silently(.7f); s.setEngine(std::make_unique<tk::Engine>(44100, 0)); CHECK(s.value(path) == doctest::Approx(.7).epsilon(.01)); CHECK(r.plug(id)->parameter(level)->getValue() == doctest::Approx(.7f));
    // a render without the plug-in says what is missing
    juce::String said; s.warn = [&](const juce::String&, const juce::String& t) { said = t; };
    CHECK(runBounce(s, resampleJob(s, 0))); CHECK(said.isEmpty()); s.undo();
    const auto json = s.p().save(); auto provider = tk::externalProvider(); tk::setExternalProvider(nullptr); s.open(tk::Project::load(json)); REQUIRE(tk::moduleMissing(s.p().channels[(size_t)s.channel(id)]));
    CHECK(runBounce(s, resampleJob(s, 0))); CHECK(said.contains("TkTestSynth")); tk::setExternalProvider(provider);
    s.warn = nullptr;
}

TEST_CASE("vst: the crash guard leaves a plug-in out until the user says otherwise") {
    Installed installed; const auto dir = plugins().root.getChildFile("guard"); const std::string synth = VstRig::synth(); dir.createDirectory();
    dir.getChildFile("lade-1.txt").replaceWithText(juce::String(synth) + "\tTkTestSynth");
    vst::guard::start(dir); REQUIRE(vst::guard::isSuspect(synth)); CHECK(dir.getChildFile("lade-1.txt").exists() == false); CHECK(vst::guard::suspects()[0].name == "TkTestSynth");
    {
        Rig rig(nullptr); auto svc = vst::Service::of(rig.s); std::vector<vst::guard::Suspect> asked; svc->ask = [&](const vst::guard::Suspect& q) { asked.push_back(q); };
        const auto json = [&] { vst::guard::trust(synth); Rig x(nullptr); auto other = vst::Service::of(x.s); x.s.open(Session::newProject()); addInstrument(x.s, synth); const auto j = x.s.p().save(); dir.getChildFile("verdacht.txt").replaceWithText(juce::String(synth) + "\tTkTestSynth\n"); return j; }();
        svc->provider().forget(synth); rig.s.open(tk::Project::load(json)); const auto id = rig.s.p().channels.back().id;
        CHECK(tk::moduleMissing(rig.s.p().channels.back())); rig.s.flush(); CHECK_FALSE(rig.s.engine()->externalPlugin(id)); svc->tick(); REQUIRE(asked.size() == 1); CHECK(asked[0].name == "TkTestSynth"); svc->tick(); CHECK(asked.size() == 1);
        svc->allow(synth); CHECK_FALSE(tk::moduleMissing(rig.s.p().channels.back())); CHECK(rig.s.engine()->externalPlugin(id)); CHECK_FALSE(vst::guard::isSuspect(synth));
    }
    // the trace of a crash while a plug-in ran, and no trace left after loading one without a crash
    char tag[256]; vst::guard::makeTag(tag, synth, "TkTestSynth"); { vst::guard::Running running(tag); vst::guard::noteCrash(); }
    CHECK(dir.getChildFile("absturz.txt").loadFileAsString().contains("TkTestSynth")); CHECK(dir.findChildFiles(juce::File::findFiles, false, "lade-*.txt").isEmpty());
    { vst::guard::Loading l(synth, "TkTestSynth"); CHECK(dir.findChildFiles(juce::File::findFiles, false, "lade-*.txt").size() == 1); }
    vst::guard::start(dir); CHECK(vst::guard::isSuspect(synth)); vst::guard::trust(synth);
    vst::guard::start(plugins().root.getChildFile("vst"));
}

#if JUCE_LINUX
namespace {
/** real X11 input: the editor is a native window of the plug-in */
struct XT {
    void* d = nullptr; int (*motion)(void*, int, int, int, unsigned long); int (*button)(void*, unsigned, int, unsigned long); int (*flush)(void*);
    XT() { void* x = dlopen("libX11.so.6", RTLD_NOW); void* t = dlopen("libXtst.so.6", RTLD_NOW); REQUIRE(x); REQUIRE(t); d = ((void* (*)(const char*))dlsym(x, "XOpenDisplay"))(nullptr); REQUIRE(d); flush = (int (*)(void*))dlsym(x, "XFlush"); motion = (int (*)(void*, int, int, int, unsigned long))dlsym(t, "XTestFakeMotionEvent"); button = (int (*)(void*, unsigned, int, unsigned long))dlsym(t, "XTestFakeButtonEvent"); }
    void move(juce::Point<int> p) { motion(d, -1, p.x, p.y, 0); flush(d); pump(30); }
    void drag(juce::Point<int> a, juce::Point<int> b) { move(a); button(d, 1, 1, 0); flush(d); pump(60); for (int i = 1; i <= 8; i++) move(a + (b - a) * i / 8); button(d, 1, 0, 0); flush(d); pump(150); }
};
/** the whole screen, native windows included */
void screen(const juce::String& name) { if (const char* dir = std::getenv("SHOTS")) { juce::File(dir).createDirectory(); REQUIRE(std::system(("import -window root '" + juce::String(dir) + "/" + name + ".png'").toRawUTF8()) == 0); } }
}

TEST_CASE("vst: windows inside Taktwerk, the plug-in's editor and our knobs") {
    VstRig r; auto& s = r.s; auto v = std::make_unique<MainView>(s); v->setSize(1440, 860); v->addToDesktop(0); v->setTopLeftPosition(0, 0); v->setVisible(true); pump(200);
    const auto id = r.addSynth(); s.ui.insert = r.ch(id).insert; addEffect(s, r.fx()); const auto fxId = s.p().inserts[(size_t)s.ui.insert].fx[0].id; s.flush(); r.advance(.1);
    v->openPlugin({ id }); pump(500);
    juce::AudioProcessorEditor* ed = nullptr; std::function<void(juce::Component&)> find = [&](juce::Component& c) { if (auto* e = dynamic_cast<juce::AudioProcessorEditor*>(&c)) ed = e; for (auto* k : c.getChildren()) find(*k); };
    find(*v); REQUIRE(ed); auto* window = dynamic_cast<View*>(ed->getParentComponent()->getParentComponent()); REQUIRE(window); auto* frame = window->getParentComponent();
    CHECK(ed->getWidth() == 360); CHECK(ed->getHeight() == 220); CHECK(ed->isResizable()); CHECK(window->getHeight() == 250); CHECK(frame->getHeight() == 278); screen("vst-editor");
    // drag the plug-in's own first knob with the real mouse
    const auto level = r.path(id, "Level"); const auto before = s.value(level); XT x; const auto knob = ed->getScreenPosition() + juce::Point<int>(100, 100);
    x.drag(knob, knob.translated(0, -40)); REQUIRE(waitFor([&] { v->frame(); r.advance(.02); return s.value(level) > before + .05f; }, 3000));
    pump(200); CHECK(s.undoLabel().contains("Level")); v->frame(); screen("vst-editor-bewegt"); const float moved = s.value(level); s.undo(); CHECK(s.value(level) == doctest::Approx(before)); s.redo(); CHECK(s.value(level) == doctest::Approx(moved));
    // the corner of a resizable editor
    juce::ResizableCornerComponent* corner = nullptr; for (auto* c : window->getChildren()) if (auto* k = dynamic_cast<juce::ResizableCornerComponent*>(c)) corner = k; REQUIRE(corner); CHECK(corner->isVisible());
    { const auto a = corner->getScreenBounds().getCentre(); x.drag(a, a + juce::Point<int>(60, 40)); pump(200); CHECK(ed->getWidth() == 500); CHECK(ed->getHeight() == 260); /* the window was 440 wide at least */ CHECK(window->getHeight() == 290); CHECK(frame->getWidth() == window->getWidth()); }
    // the editor resizes itself, the frame follows
    ed->setSize(480, 300); pump(200); CHECK(window->getWidth() == 480); CHECK(window->getHeight() == 330); CHECK(frame->getWidth() == 480);
    // a second window over it: the native editor steps aside
    v->openPlugin({ {}, s.ui.insert, fxId }); pump(300); juce::Component* other = nullptr; for (auto* c : v->getChildren()) if (c->isVisible() && !dynamic_cast<juce::Label*>(c)) other = c; REQUIRE(other); REQUIRE(other != frame); other->setTopLeftPosition(frame->getPosition() + juce::Point<int>(60, 40)); v->frame(); pump(100); CHECK_FALSE(ed->isVisible()); screen("vst-verdeckt");
    other->setTopLeftPosition(820, 90); v->frame(); pump(100); CHECK(ed->isVisible()); v->frame(); pump(100); screen("vst-zwei-fenster");
    // closing the window takes over what was changed only inside the plug-in, without an undo step
    { auto p = r.plug(id); REQUIRE(p); p->parameter(r.index(*tk::moduleDef(r.ch(id)), "Tune"))->setValue(.75f); r.advance(.1); const auto step = s.undoLabel(); const auto had = r.ch(id).data;
      juce::Button* close = nullptr; for (auto* c : frame->getChildren()) if (auto* b = dynamic_cast<juce::Button*>(c); b && b->getTooltip() == "Schließen"_u) close = b; REQUIRE(close); close->onClick(); pump(300); CHECK(r.ch(id).data != had); CHECK(s.undoLabel() == step);
      v->openPlugin({ id }); pump(500); frame = nullptr; ed = nullptr; find(*v); REQUIRE(ed); window = dynamic_cast<View*>(ed->getParentComponent()->getParentComponent()); frame = window->getParentComponent(); }
    // our knobs for the same plug-in
    juce::Button* gear = nullptr; std::function<void(juce::Component&)> findGear = [&](juce::Component& c) { if (auto* b = dynamic_cast<juce::Button*>(&c); b && b->getTooltip().startsWith("Oberfläche"_u)) gear = b; for (auto* k : c.getChildren()) findGear(*k); };
    findGear(*frame); REQUIRE(gear); gear->onClick(); pump(200); v->frame(); ed = nullptr; find(*frame); CHECK(ed == nullptr); screen("vst-regler");
    findGear(*frame); gear->onClick(); pump(200); ed = nullptr; find(*frame); CHECK(ed != nullptr);
    // removing the channel closes its window
    s.edit("Channel entfernen", Channels | Notes | Autos | Playlist, [&](tk::Project& p) { tk::ops::removeChannel(p, s.channel(id)); }); pump(200);
    v->removeFromDesktop(); v = nullptr; pump(100);
}

TEST_CASE("vst: windows at 150 percent") {
    VstRig r; auto& s = r.s; juce::Desktop::getInstance().setGlobalScaleFactor(1.5f);
    auto v = std::make_unique<MainView>(s); v->setSize(1100, 640); v->addToDesktop(0); v->setTopLeftPosition(0, 0); v->setVisible(true); pump(200);
    const auto id = r.addSynth(); s.flush(); r.advance(.1); v->openPlugin({ id }); pump(700); v->frame(); pump(200); screen("vst-editor-150");
    juce::AudioProcessorEditor* ed = nullptr; std::function<void(juce::Component&)> find = [&](juce::Component& c) { if (auto* e = dynamic_cast<juce::AudioProcessorEditor*>(&c)) ed = e; for (auto* k : c.getChildren()) find(*k); };
    find(*v); REQUIRE(ed); CHECK(ed->getWidth() == 360); CHECK(ed->getHeight() == 220);      // in logical units: on screen 540 x 330
    v->removeFromDesktop(); v = nullptr; juce::Desktop::getInstance().setGlobalScaleFactor(1.f); pump(100);
}
#endif
#endif
