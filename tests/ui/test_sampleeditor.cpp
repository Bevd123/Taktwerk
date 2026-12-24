#include <filesystem>
// Sample editor: selection by mouse, processing with its own undo, tempo and key, slicing, saving.
#include "Driver.h"
#include "views/Browser.h"
#include "views/SampleEditor.h"
#include <chrono>
using namespace ui;
namespace {
template <class F> bool waitFor(F f, int ms = 30000) { const auto end = juce::Time::getMillisecondCounter() + (juce::uint32)ms; while (!f()) { if (juce::Time::getMillisecondCounter() > end) return false; Driver::pump(10); } return true; }
std::string userLoop(Session& s, const char* from = "bi/loop-house") { auto x = std::make_shared<tk::Sample>(*tk::builtinSamples().get(from)); x->id = tk::ops::freshId("s"); x->name = "Meine Loop"; std::string id; s.edit("Test", Samples, [&](tk::Project& q) { id = tk::ops::addSample(q, x); }); return id; }
}
TEST_CASE("sample editor: factory, mouse selection, zoom, processing and own undo") {
    Rig r; auto& s = r.s; CHECK(makeSampleEditor(s, "gibt es nicht", 0) == nullptr); auto view = makeSampleEditor(s, "bi/loop-house", 0); REQUIRE(view); auto& e = dynamic_cast<SampleEditor&>(*view); e.setSize(860, 440); Driver d(e);
    d.shot("editor", 1); auto& w = e.waveArea(); const float y = (float)w.getY() + 140, x0 = (float)w.getX(); const double len = e.duration();
    d.drag({ x0 + 215, y }, { x0 + 430, y }); CHECK(e.selStart() == doctest::Approx(len * .25).epsilon(.02)); CHECK(e.selEnd() == doctest::Approx(len * .5).epsilon(.02));
    d.drag({ x0 + 430, y }, { x0 + 645, y }); CHECK(e.selStart() == doctest::Approx(len * .25).epsilon(.02)); CHECK(e.selEnd() == doctest::Approx(len * .75).epsilon(.02));     // edge
    d.shot("editor-selection", 2);
    d.wheel({ x0 + 430, y }, .8f, juce::ModifierKeys::commandModifier); CHECK(e.viewEnd() - e.viewStart() < len * .5); const double v = e.viewStart(); d.wheel({ x0 + 430, y }, -.3f); CHECK(e.viewStart() > v); e.setView(0, len);
    const auto before = e.buffer().ch[0]; const auto undoLabel = s.undoLabel();
    e.fadeIn(); CHECK(e.dirty()); CHECK(e.buffer().ch[0] != before); CHECK(s.undoLabel() == undoLabel); CHECK(e.key(juce::KeyPress('Z', juce::ModifierKeys::commandModifier, 0))); CHECK(e.buffer().ch[0] == before); CHECK_FALSE(e.dirty()); e.redo(); CHECK(e.dirty()); e.undo();
    const int frames = e.buffer().frames(); e.reverse(); CHECK(e.buffer().frames() == frames); e.undo(); e.stretch(.5, 0); CHECK(e.buffer().frames() == doctest::Approx(frames * .75).epsilon(.001)); e.undo();    // only the selection
    e.select(len * .25, len * .75); e.crop(); CHECK(e.duration() == doctest::Approx(len * .5).epsilon(.02)); CHECK_FALSE(e.hasSelection()); e.undo(); CHECK(e.duration() == doctest::Approx(len));
    e.select(0, len / 4); e.copySelection(); e.selectAll(); e.select(len / 2, len / 2); e.paste(); CHECK(e.duration() == doctest::Approx(len * 1.25).epsilon(.001)); e.undo(); e.select(len / 4, len / 2); e.key(juce::KeyPress(juce::KeyPress::deleteKey)); CHECK(e.duration() == doctest::Approx(len * .75).epsilon(.001)); e.undo();
    e.normalize(); e.gainDb(-6); e.invert(); e.removeDc(); e.toMono(); e.toStereo(); e.swapChannels(); e.noiseGate(-60); e.denoise(.3); e.trimSilence(); e.fadeOut(); e.silenceSelection(); e.seamlessLoop(); CHECK(e.buffer().frames() > 1000);
    int items = e.toolMenu().getNumItems() + e.sliceMenu().getNumItems() + e.tempoMenu().getNumItems() + e.stretchMenu().getNumItems() + e.sendMenu().getNumItems() + e.contextMenu(1).getNumItems(); CHECK(items > 30);
    int played = 0; s.previewSample = [&](tk::SamplePtr p) { played += p != nullptr; }; s.stopPreview = [] {}; e.playToggle(); CHECK(played == 1); e.frame(0, false); e.playToggle();
}
TEST_CASE("sample editor: tempo, key, first bar, slices to channels and pattern") {
    Rig r; auto& s = r.s; SampleEditor e(s, "bi/loop-funk", 0); e.setSize(860, 440); Driver d(e);
    CHECK(e.tempo() == 105); e.detectTempo(); CHECK(e.tempo() == doctest::Approx(105)); CHECK(e.firstBar() == doctest::Approx(0).epsilon(.01)); e.detectKey();
    e.slicesOnGrid(1); REQUIRE(e.slicePoints().size() == 7); CHECK(e.slicePoints()[0] == doctest::Approx(60.0 / 105).epsilon(.01)); d.shot("editor-slices", 2);
    const double c0 = e.slicePoints()[0]; const float x = (float)(c0 / e.duration() * e.waveArea().getWidth()) + (float)e.waveArea().getX(), y = (float)e.waveArea().getY() + 150;
    d.drag({ x, y - 118 }, { x + 30, y - 118 }); CHECK(e.slicePoints()[0] > c0 + .05); e.undo(); CHECK(e.slicePoints()[0] == c0);
    e.clearSlices(); CHECK(e.slicePoints().empty()); e.slicesAtOnsets(.5); CHECK(e.slicePoints().size() > 4); e.slicesOnGrid(2);
    const auto ch = s.p().channels.size(), pt = s.p().patterns.size(), sm = s.p().samples.size(); const size_t parts = e.slicePoints().size() + 1;
    e.slicesToChannels(); REQUIRE(s.p().channels.size() == ch + parts); REQUIRE(s.p().patterns.size() == pt + 1); CHECK(s.p().samples.size() == sm + parts);
    const auto& p = s.p().patterns.back(); CHECK(p.notes[ch + 1].size() == 1); CHECK(p.notes[ch + 1][0].t == doctest::Approx(192).epsilon(.02)); CHECK(p.notes[ch + 1][0].uid != 0); CHECK(s.ui.pattern == p.id);
    s.undo(); CHECK(s.p().channels.size() == ch); CHECK(s.p().samples.size() == sm);
    e.saveSlices(); CHECK(s.p().samples.size() == sm + parts); s.undo(); e.openInSlicer(); CHECK(s.p().channels.back().type == "slicer"); CHECK(juce::String(s.p().channels.back().data).contains("slices")); s.undo();
}
TEST_CASE("sample editor: built-ins are never overwritten; save, save as, replace in clip") {
    Rig r; auto& s = r.s;
    { SampleEditor e(s, "bi/loop-house", 0); e.setSize(800, 400); const auto orig = tk::builtinSamples().get("bi/loop-house")->ch[0]; e.gainDb(-6); const auto n = s.p().samples.size(); e.save(); CHECK(s.p().samples.size() == n + 1); CHECK(e.sampleId().rfind("bi/", 0) != 0); CHECK_FALSE(e.dirty()); CHECK(tk::builtinSamples().get("bi/loop-house")->ch[0] == orig); }
    const auto id = userLoop(s); addToPlaylist(s, id); addToPlaylist(s, id); addSampler(s, id); const auto uid = s.p().clips.back().uid; const double d0 = s.p().clips.back().d;
    SampleEditor e(s, id, uid); e.setSize(800, 400); e.select(0, e.duration() / 2); e.crop(); e.save(); CHECK(s.p().samples.at(id)->seconds() == doctest::Approx(e.duration()));
    int n = 0; for (auto& c : s.p().clips) if (c.sample == id) { n++; CHECK(c.d == doctest::Approx(d0 / 2).epsilon(.01)); } CHECK(n == 2); CHECK_FALSE(e.dirty());
    s.undo(); CHECK(s.p().clips.back().d == d0); CHECK(e.duration() == doctest::Approx(s.p().samples.at(id)->seconds()));                       // project undo reaches the editor
    e.fadeOut(); e.replaceInClip(); CHECK(s.clip(uid)->sample != id); CHECK(e.sampleId() == s.clip(uid)->sample); int others = 0; for (auto& c : s.p().clips) others += c.sample == id; CHECK(others == 1); CHECK(s.undoLabel() == "Als neues Sample speichern");
    s.ui.channel = s.p().channels.back().id; SampleEditor f(s, id, 0); f.reverse(); f.saveAs("Rueckwaerts"); CHECK(juce::String(s.p().channels.back().data).contains(str(f.sampleId())));
    f.gainDb(-3); const auto samples = s.p().samples.size(); const auto clips = s.p().clips.size(); f.sendToPlaylist(); CHECK(s.p().clips.size() == clips + 1); CHECK(s.p().samples.size() == samples + 1); s.undo(); CHECK(s.p().samples.size() == samples); CHECK(s.p().clips.size() == clips);
    f.sendToSampler(); f.select(0, .5); f.selectionToSample(); CHECK(s.p().samples.size() > samples);
}
TEST_CASE("sample editor: long songs, sizes and paint time" * doctest::skip(!std::filesystem::exists(tk::assetsDir() + "/../reference/demos/walzwerk.wav"))) {
    Rig r; auto& s = r.s; s.ui.song = true; const auto song = juce::File(str(tk::assetsDir())).getSiblingFile("reference/demos/nachtfahrt.wav"); const auto id = s.importAudio(song); REQUIRE(!id.empty());
    SampleEditor e(s, id, 0); e.setSize(860, 440);
    const auto t0 = std::chrono::steady_clock::now(); e.detectTempo(); CHECK(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() < 100); CHECK(e.busy()); REQUIRE(waitFor([&] { return !e.busy(); })); CHECK(e.tempo() == doctest::Approx(118));
    e.detectKey(); REQUIRE(waitFor([&] { return !e.busy(); })); CHECK(e.songKey().root == 9); e.zoom(4, 30);
    for (auto [w, h] : { std::pair { 860, 440 }, { 360, 420 }, { 1400, 700 } }) { e.setSize(w, h); Driver d(e); d.shot("editor-song-" + juce::String(w), w < 500 ? 2.f : 1.f); }
    e.setSize(1600, 900); juce::Image img(juce::Image::ARGB, 1600, 900, true); auto paint = [&] { juce::Graphics g(img); e.paintEntireComponent(g, true); };
    auto ms = [](auto a) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count(); };
    paint(); auto t = std::chrono::steady_clock::now(); for (int i = 0; i < 20; i++) paint(); const double cached = ms(t) / 20; t = std::chrono::steady_clock::now(); for (int i = 0; i < 10; i++) { e.setView(i * .5, i * .5 + 20); paint(); } const double zooming = ms(t) / 10;
    MESSAGE("editor full paint " << cached << " ms cached, " << zooming << " ms while scrolling"); CHECK(cached < 8);
}
TEST_CASE("sample editor: the grid without a known tempo does not block; undo brings tempo and first bar back" * doctest::skip(!std::filesystem::exists(tk::assetsDir() + "/../reference/demos/walzwerk.wav"))) {
    Rig r; auto& s = r.s; const auto id = s.importAudio(juce::File(str(tk::assetsDir())).getSiblingFile("reference/demos/walzwerk.wav")); SampleEditor e(s, id, 0);
    const auto t0 = std::chrono::steady_clock::now(); e.slicesOnGrid(4); CHECK(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() < 100); CHECK(e.busy()); REQUIRE(waitFor([&] { return !e.busy(); })); CHECK(e.tempo() == doctest::Approx(134)); CHECK(e.slicePoints().size() > 60);
    e.setFirstBar(.5); e.stretch(2, 0); REQUIRE(waitFor([&] { return !e.busy(); })); CHECK(e.tempo() == doctest::Approx(67)); CHECK(e.firstBar() == doctest::Approx(1)); e.undo(); CHECK(e.tempo() == doctest::Approx(134)); CHECK(e.firstBar() == doctest::Approx(.5)); e.redo(); CHECK(e.tempo() == doctest::Approx(67));
}
TEST_CASE("sample editor: selection into the playlist, stretch to seconds and from BPM to BPM") {
    Rig r; auto& s = r.s; SampleEditor e(s, "bi/loop-house", 0); const double len = e.duration();
    e.stretchToSeconds(5); CHECK(e.duration() == doctest::Approx(5).epsilon(.001)); e.undo(); e.stretchTempo(128, 64); CHECK(e.duration() == doctest::Approx(len * 2).epsilon(.001)); e.undo();
    const auto clips = s.p().clips.size(); e.select(0, len / 2); e.selectionToPlaylist(); REQUIRE(s.p().clips.size() == clips + 1); CHECK(s.p().sample(s.p().clips.back().sample)->seconds() == doctest::Approx(len / 2).epsilon(.001)); s.undo(); CHECK(s.p().clips.size() == clips); CHECK(s.p().samples.empty());
}
TEST_CASE("sample editor: the other readings of the tempo are buttons") {
    Rig r; auto& s = r.s; s.edit("t", Params, [](tk::Project& p) { p.tempo = 66; }); SampleEditor e(s, "bi/loop-funk", 0); e.setSize(860, 440); e.detectTempo(); REQUIRE(e.tempo() == doctest::Approx(105)); REQUIRE(e.tempoAlternatives().size() >= 2); CHECK(e.tempoAlternatives()[0] == doctest::Approx(52.5)); CHECK(e.tempoAlternatives()[1] == doctest::Approx(210));
    juce::Button* half = nullptr; for (auto* c : e.getChildren()) if (auto* b = dynamic_cast<juce::Button*>(c)) if (b->isVisible() && b->getButtonText().startsWith("½"_u)) half = b; REQUIRE(half); CHECK(half->getToggleState());   // closest to the project's 66
    Driver d(e); d.shot("editor-tempo"); half->onClick(); CHECK(e.tempo() == doctest::Approx(52.5)); CHECK(e.tempoAlternatives()[0] == doctest::Approx(105));
}
