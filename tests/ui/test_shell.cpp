#include <set>
#include "Driver.h"
#include "MainView.h"
#include "views/PlaylistParts.h"
#include "views/Transition.h"
using namespace ui;
TEST_CASE("session: edits, gestures, undo, live parameters") {
    Rig r; auto& s = r.s; const auto a = s.project(); s.edit("Umbenennen", Channels, [](tk::Project& p) { p.channels[0].name = "X"; }); CHECK(s.p().channels[0].name == "X"); CHECK(s.undoLabel() == "Umbenennen"); s.undo(); CHECK(s.project() == a); s.redo(); CHECK(s.p().channels[0].name == "X"); s.undo();
    { auto g = s.gesture("Ziehen"); for (int i = 1; i <= 20; i++) g->fromStart(Playlist, [i](tk::Project& p) { p.clips[0].t += i * 24; }); } CHECK(s.p().clips[0].t == a->clips[0].t + 480); s.undo(); CHECK(s.p().clips[0].t == a->clips[0].t); { auto g = s.gesture("Abbruch"); g->add(Playlist, [](tk::Project& p) { p.clips.clear(); }); g->cancel(); } CHECK(s.p().clips.size() == a->clips.size()); CHECK(s.undoLabel().isEmpty());
    { auto g = s.gesture("Vorschau"); g->add(Playlist, [](tk::Project& p) { p.clips.pop_back(); }); s.undo(); CHECK(s.p().clips.size() == a->clips.size()); } CHECK(s.undoLabel().isEmpty());
    s.setValue("mx/1/vol", .5f); CHECK(s.value("mx/1/vol") == doctest::Approx(.5f)); s.undo(); CHECK(s.value("mx/1/vol") == doctest::Approx(a->inserts[1].vol));
    s.setSong(true); s.play(); r.advance(2); CHECK(s.playing()); CHECK(s.tick() > 100); const auto& x = s.p().autos[0]; CHECK(std::abs(s.shown(x.target) - s.value(x.target)) > 1e-4f); s.stop();
}
TEST_CASE("shell: window, tabs, knob drag, screenshots") {
    Rig r; MainView m(r.s); m.setSize(1440, 860); m.frame(); Driver d(m); d.shot("shell"); for (auto* v : { "pianoroll", "mixer", "playlist", "rack" }) { m.open(v); CHECK(m.view(v)->isVisible()); d.shot(juce::String("shell-") + v); }
    Knob k(r.s, "mx/1/pan"); k.setSize(58, 56); Driver q(k); q.drag({ 29, 20 }, { 29, -20 }); CHECK(r.s.value("mx/1/pan") > .3f); const auto l = r.s.undoLabel(); CHECK(l.contains("Panorama")); r.s.undo(); CHECK(r.s.value("mx/1/pan") == doctest::Approx(0)); q.shot("knob", 3);
    CHECK(m.keyPressed(juce::KeyPress(juce::KeyPress::spaceKey))); CHECK(r.s.playing()); CHECK(m.keyPressed(juce::KeyPress(juce::KeyPress::spaceKey))); CHECK_FALSE(r.s.playing());
}
TEST_CASE("session: choosing another pattern reaches the engine while playing") {
    Rig r; auto& s = r.s; std::string beat, empty; for (auto& p : s.p().patterns) if (p.name == "Beat") beat = p.id; REQUIRE(!beat.empty()); s.edit("Neu", Patterns, [&](tk::Project& p) { empty = p.patterns[(size_t)tk::ops::addPattern(p, "Leer")].id; });
    auto loud = [&] { float l = 0, q = 0; const auto x = s.engine()->peak(1); l = x.l; q = x.r; return std::max(l, q); };
    s.setSong(false); s.ui.pattern = empty; s.uiChanged(); s.play(); r.advance(1); loud(); r.advance(1); CHECK(loud() < 1e-3f); s.ui.pattern = beat; s.uiChanged(); r.advance(1); CHECK(loud() > .05f); s.stop();
}
TEST_CASE("session: no empty undo steps, redo survives, foreign edits commit an open gesture") {
    Rig r; auto& s = r.s; const auto a = s.project(); s.setValue("mx/1/vol", .5f); s.undo(); CHECK(s.redoLabel().isNotEmpty());
    s.edit("Nichts", Whole, [](tk::Project&) {}); { auto g = s.gesture("Hin und her"); g->fromStart(Playlist, [](tk::Project& p) { p.clips[0].t += 96; }); g->fromStart(Playlist, [](tk::Project&) {}); } CHECK(s.undoLabel().isEmpty()); CHECK(s.redoLabel().isNotEmpty()); CHECK(s.project() == a);
    auto g = s.gesture("Vorschau"); g->fromStart(Playlist, [](tk::Project& p) { p.clips[0].t += 96; }); s.setValue("mx/1/vol", .5f); CHECK(g->done()); g->fromStart(Playlist, [](tk::Project& p) { p.clips.clear(); }); g->cancel(); g.reset();
    CHECK(s.p().clips[0].t == a->clips[0].t + 96); CHECK(s.value("mx/1/vol") == doctest::Approx(.5f)); s.undo(); CHECK(s.p().clips[0].t == a->clips[0].t + 96); CHECK(s.undoLabel() == "Vorschau"); s.undo(); CHECK(*s.project() == *a);
}
TEST_CASE("shell: replacing an instrument rebuilds its open window") {
    Rig r; auto& s = r.s; MainView m(s); m.setSize(1440, 860); const auto id = s.p().channels[7].id; std::set<juce::Component*> docked(m.getChildren().begin(), m.getChildren().end()); s.openPlugin({ id, -1, {} }); auto views = [&] { std::vector<juce::Component*> v; for (auto* c : m.getChildren()) if (!docked.count(c)) for (auto* q : c->getChildren()) if (auto* x = dynamic_cast<View*>(q); x && c->getHeight() == x->getHeight() + 28 && x->getY() == 28) v.push_back(x); return v; };
    REQUIRE(views().size() == 1); const auto name = views()[0]->getName(); const auto* d = &tk::Defs::get().instruments.at("fm"); s.edit("Instrument ersetzen", Channels, [&](tk::Project& p) { auto& c = p.channels[7]; c.type = "fm"; c.data.clear(); c.params.clear(); for (auto& q : d->params) c.params.push_back(q.def); });
    REQUIRE(views().size() == 1); CHECK(views()[0]->getName() != name); s.undo(); REQUIRE(views().size() == 1); CHECK(views()[0]->getName() == name); s.edit("Channel entfernen", Channels, [&](tk::Project& p) { tk::ops::removeChannel(p, 7); }); CHECK(views().empty());
}
TEST_CASE("shell: lower case key codes work, narrow windows hide the browser") {
    Rig r; auto& s = r.s; MainView m(s); m.setSize(1200, 800); s.setValue("mx/1/vol", .5f); m.keyPressed(juce::KeyPress('z', juce::ModifierKeys::ctrlModifier, 0)); CHECK(s.undoLabel().isEmpty()); m.keyPressed(juce::KeyPress('Y', juce::ModifierKeys::ctrlModifier, 0)); CHECK(s.undoLabel().isNotEmpty());
    CHECK(m.view("browser")->isVisible()); m.setSize(360, 640); CHECK(!m.view("browser")->isVisible()); CHECK(m.view("playlist")->getWidth() == 360); m.setSize(1200, 800); CHECK(m.view("browser")->isVisible());
}
TEST_CASE("shell: saving in the background, editing goes on, the file opens again") {
    Rig r; auto& s = r.s; MainView m(s); m.setSize(900, 600); const auto f = juce::File::createTempFile("taktwerk"); s.setValue("mx/1/vol", .5f); const auto snap = s.project(); m.saveTo(f); s.setValue("mx/1/vol", .7f); for (int i = 0; i < 400 && s.file() != f; i++) Driver::pump(10);
    REQUIRE(s.file() == f); CHECK(s.dirty()); s.undo(); CHECK_FALSE(s.dirty()); CHECK(f.getSize() > 1000); m.load({ f.getFullPathName() }); CHECK(s.value("mx/1/vol") == doctest::Approx(.5f)); CHECK(s.p().clips.size() == snap->clips.size()); f.deleteFile();
}
TEST_CASE("session: an imported MP3 stays in the project file as it is and sounds the same after loading") {
    const auto d = juce::File::createTempFile(""); d.createDirectory(); const auto mp3 = d.getChildFile("Lied.mp3"), wav = d.getChildFile("Lied.wav"); { tk::Audio a; a.sampleRate = 44100; for (int i = 0; i < 44100 * 20; i++) { const double t = i / 44100.0, e = std::exp(-std::fmod(t, .5) * 9); a.l.push_back((float)(.5 * e * std::sin(6.2831853 * 90 * t) + .1 * std::sin(6.2831853 * 440 * t))); a.r.push_back((float)(.5 * e * std::sin(6.2831853 * 90 * t) + .1 * std::sin(6.2831853 * 554 * t))); } tk::writeWav(utf8(wav.getFullPathName()), a, 16); }
    juce::ChildProcess ff; if (!ff.start(juce::StringArray { "ffmpeg", "-v", "error", "-y", "-i", wav.getFullPathName(), "-b:a", "192k", mp3.getFullPathName() })) { MESSAGE("ffmpeg fehlt"); return; } ff.waitForProcessToFinish(20000); if (!mp3.existsAsFile()) { MESSAGE("kein MP3-Encoder"); return; }
    Rig r; auto& s = r.s; const auto id = s.importAudio(mp3); REQUIRE(!id.empty()); const auto x = s.p().sample(id); REQUIRE(x->file); CHECK((juce::int64)x->file->size() == mp3.getSize()); const auto f = d.getChildFile("p.taktwerk"); REQUIRE(s.saveFile(f)); CHECK(f.getSize() < mp3.getSize() + 200000); MESSAGE("MP3 " << mp3.getSize() << ", Projekt " << f.getSize() << ", WAV " << wav.getSize());
    REQUIRE(s.openFile(f)); const auto y = s.p().sample(id); REQUIRE(y); CHECK(y->ch[0] == x->ch[0]); CHECK(y->ch[1] == x->ch[1]); CHECK(y->name == "Lied"); d.deleteRecursively();
}
TEST_CASE("shell: the transition assistant opens for two clips, applies one undo step and closes") {
    Rig r { nullptr }; auto& s = r.s; MainView m(s); m.setSize(1440, 860); int64_t a = 0, b = 0;
    s.edit("Songs", Playlist | Samples, [&](tk::Project& p) { p.tempo = 120; for (int k = 0; k < 2; k++) { auto x = std::make_shared<tk::Sample>(); x->id = k ? "sb" : "sa"; x->name = k ? "Song B" : "Song A"; x->ch[0].resize(44100 * 64); for (size_t i = 0; i < x->ch[0].size(); i++) { const double q = std::fmod((double)i / 44100, .5); x->ch[0][i] = (float)(.6 * std::exp(-q * 20) * std::sin(6.2831853 * (k ? 70 : 55) * q)); } p.samples[x->id] = x; tk::PSong g; g.bpm = 120; p.songs[x->id] = g; tk::PClip c {}; c.type = tk::PClip::Audio; c.ref = -1; c.sample = x->id; c.t = k * 96 * 4 * 24; c.d = 96 * 4 * 32; c.gain = 1; c.rate = 1; c.track = k; c.insert = 1 + k; c.uid = tk::newUid(); (k ? b : a) = c.uid; p.clips.push_back(c); } });
    auto find = [&]() -> TransitionView* { for (auto* c : m.getChildren()) for (auto* q : c->getChildren()) if (auto* t = dynamic_cast<TransitionView*>(q)) return t; return nullptr; };
    REQUIRE(openTransitionHook); const auto before = s.project(); openTransitionHook(s, a, b); auto* v = find(); REQUIRE(v); CHECK(v->valid()); v->setKind(tk::mix::Spec::BassSwap); REQUIRE(find() == v); CHECK(v->pending()); Driver(m).shot("shell-transition"); v->accept(); for (int i = 0; i < 100 && find(); i++) Driver::pump(5); CHECK(find() == nullptr); CHECK(*s.project() != *before); s.undo(); CHECK(*s.project() == *before);
    openTransitionHook(s, a, b); v = find(); REQUIRE(v); v->setKind(tk::mix::Spec::Brake); CHECK(s.project() != before); CHECK(*s.settled() == *before); m.setSize(900, 560); { auto* w = v->getParentComponent(); CHECK(m.getLocalBounds().contains(w->getBounds())); CHECK(v->getHeight() <= 480); } m.keyPressed(juce::KeyPress(juce::KeyPress::F12Key)); CHECK(find() == nullptr); CHECK(*s.project() == *before);
}
TEST_CASE("session: results of background work are no undo step and survive undo and redo") {
    Rig r; auto& s = r.s; const auto uid = s.p().clips[0].uid; s.setValue("mx/1/vol", .5f); s.setValue("mx/1/vol", .6f); s.undo(); auto g = s.gesture("Ziehen"); g->fromStart(Playlist, [](tk::Project& p) { p.clips[0].t += 96; });
    s.amend(Playlist, [&](tk::Project& p) { for (auto& c : p.clips) if (c.uid == uid) c.group = "x"; }); auto tagged = [&] { for (auto& c : s.p().clips) if (c.uid == uid) return c.group == "x"; return false; };
    CHECK(tagged()); g.reset(); CHECK(s.undoLabel() == "Ziehen"); s.undo(); CHECK(tagged()); s.undo(); CHECK(tagged()); CHECK(s.undoLabel().isEmpty()); s.redo(); CHECK(tagged()); CHECK(s.value("mx/1/vol") == doctest::Approx(.5f));
}
TEST_CASE("session: imported stems are one group and saved together") {
    const auto d = juce::File::createTempFile(""); d.createDirectory(); juce::Array<juce::File> l; for (int k = 0; k < 3; k++) { tk::Audio a; a.sampleRate = 44100; for (int i = 0; i < 44100 * 4; i++) a.l.push_back(.2f * (float)std::sin(.01 * (k + 1) * i)); a.r = a.l; const auto f = d.getChildFile("Teil " + juce::String(k) + ".wav"); tk::writeWav(utf8(f.getFullPathName()), a, 16); l.add(f); }
    Rig r { nullptr }; auto& s = r.s; std::vector<int64_t> got; s.stemsPlaced = [&](const std::vector<int64_t>& u, const juce::File&) { got = u; }; REQUIRE(s.importStems(l, 96)); REQUIRE(got.size() == 3); const auto g = s.clip(got[0])->group; CHECK(!g.empty()); for (auto u : got) CHECK(s.clip(u)->group == g); s.undo(); CHECK(s.p().clips.empty()); d.deleteRecursively();
}
TEST_CASE("shell: a new project never inherits the file of one that is still being saved") {
    Rig r; auto& s = r.s; MainView m(s); m.setSize(900, 600); const auto f = juce::File::createTempFile("taktwerk"); s.setValue("mx/1/vol", .5f); m.saveTo(f); s.open(tk::Project::empty()); for (int i = 0; i < 400 && m.saving; i++) Driver::pump(5); Driver::pump(50); CHECK(s.file() == juce::File()); CHECK_FALSE(s.dirty()); CHECK(tk::Project::loadFile(utf8(f.getFullPathName()))->clips.size() > 10); f.deleteFile();
}
TEST_CASE("session: a song with the wrong file extension imports, saves and opens again") {
    const auto d = juce::File::createTempFile(""); d.createDirectory(); const auto wav = d.getChildFile("a.wav"), ogg = d.getChildFile("a.ogg"), fake = d.getChildFile("Lied.mp3"); { tk::Audio a; a.sampleRate = 44100; for (int i = 0; i < 44100 * 3; i++) a.l.push_back(.3f * (float)std::sin(.05 * i)); a.r = a.l; tk::writeWav(utf8(wav.getFullPathName()), a, 16); }
    juce::ChildProcess ff; if (!ff.start(juce::StringArray { "ffmpeg", "-v", "error", "-y", "-i", wav.getFullPathName(), ogg.getFullPathName() })) return; ff.waitForProcessToFinish(20000); if (!ogg.copyFileTo(fake)) { MESSAGE("kein OGG-Encoder"); return; }
    Rig r { nullptr }; auto& s = r.s; const auto id = s.importAudio(fake); REQUIRE(!id.empty()); const auto x = s.p().sample(id); const auto f = d.getChildFile("p.taktwerk"); REQUIRE(s.saveFile(f)); REQUIRE(s.openFile(f)); REQUIRE(s.p().sample(id)); CHECK(s.p().sample(id)->ch[0] == x->ch[0]); d.deleteRecursively();
}
TEST_CASE("session: a new project keeps two loud songs below full scale") {
    Rig r { nullptr }; auto& s = r.s; s.open(Session::newProject()); s.edit("Songs", Playlist | Samples, [](tk::Project& p) { for (int k = 0; k < 2; k++) { auto x = std::make_shared<tk::Sample>(); x->id = k ? "b" : "a"; for (int i = 0; i < 44100 * 3; i++) x->ch[0].push_back(.95f * (float)std::sin(.02 * (k + 1) * i)); p.samples[x->id] = x; tk::PClip c {}; c.type = tk::PClip::Audio; c.ref = -1; c.sample = x->id; c.d = 384; c.gain = 1; c.rate = 1; c.track = k; c.insert = 1 + k; c.uid = tk::newUid(); p.clips.push_back(c); } });
    auto top = [&](const tk::Project& p) { tk::RenderOptions o; const auto a = tk::renderOffline(std::make_shared<tk::Project>(p), o); float m = 0; for (float v : a.l) m = std::max(m, std::abs(v)); return m; }; auto bare = s.p(); bare.inserts[0].fx.back() = {}; bare.inserts[0].fx.back().on = true; const float with = top(s.p()), without = top(bare); MESSAGE("Spitze ohne " << without << ", mit Limiter " << with); CHECK(without > 1.05f); CHECK(with <= 1.f); CHECK(with > .8f);
}
TEST_CASE("session: a damaged project opens as far as possible and is never overwritten") {
    Rig r; auto& s = r.s; s.edit("Song", Samples, [](tk::Project& p) { for (int k = 0; k < 2; k++) { auto x = std::make_shared<tk::Sample>(); x->id = k ? "b" : "a"; x->name = k ? "Heil" : "Kaputt"; for (int i = 0; i < 44100 * 8; i++) x->ch[0].push_back(.4f * (float)std::sin(.013 * i * (k + 1)) + .1f * (float)std::sin(i * .37)); p.samples[x->id] = x; } });
    const auto f = juce::File::createTempFile("taktwerk"); REQUIRE(s.saveFile(f)); const auto clips = s.p().clips.size(); juce::MemoryBlock b; f.loadFileAsData(b); for (int k = 0; k < 64; k++) static_cast<char*>(b.getData())[b.getSize() / 3 + (size_t)k] ^= 0x5a; f.replaceWithData(b.getData(), b.getSize()); const auto before = f.loadFileAsString().hashCode64();
    juce::String title, text; s.warn = [&](const juce::String& t, const juce::String& x) { title = t; text = x; }; REQUIRE(s.openFile(f)); CHECK(title.isNotEmpty()); MESSAGE(text.toStdString()); CHECK(s.file() == juce::File()); CHECK(s.dirty()); CHECK(s.p().clips.size() == clips); CHECK(s.p().samples.size() == 2); CHECK(f.loadFileAsString().hashCode64() == before); f.deleteFile();
}
