// Transition assistant: preview in one gesture, mouse and keys, edits from elsewhere, listening, analysis, sizes and paint time.
#include "Driver.h"
#include "tk/stretch.h"
#include "views/SampleEditor.h"
#include "views/Transition.h"
#include <chrono>
#include <cmath>
using namespace ui;
namespace {
constexpr double bar = 384;
template <class F> bool waitFor(F f, int ms = 30000) { const auto end = juce::Time::getMillisecondCounter() + (juce::uint32)ms; while (!f()) { if (juce::Time::getMillisecondCounter() > end) return false; Driver::pump(10); } return true; }
/** a little song: kick on every beat, off beat hat, a bass note per bar; parts are louder or quieter like sections */
tk::SamplePtr tune(const std::string& id, const char* name, double bpm, int bars, double first, float bassHz) {
    auto x = std::make_shared<tk::Sample>(); x->id = id; x->name = name; x->sampleRate = 22050; const double beat = 60 / bpm; const int n = (int)((first + bars * 4 * beat) * x->sampleRate); x->ch[0].assign((size_t)n, 0.f); uint32_t r = 1;
    for (int i = 0; i < n; i++) {
        const double t = i / x->sampleRate - first; if (t < 0) continue; const int k = (int)(t / beat), b = k / 4; const double into = t - k * beat; const bool quiet = b < 8 || b >= bars - 8, brk = b >= bars / 2 && b < bars / 2 + 4;
        float v = 0; if (!brk) v += (float)(std::sin(2 * 3.14159265 * (50 + 90 * std::exp(-into * 30)) * into) * std::exp(-into * 9)) * .7f;
        r = r * 1664525u + 1013904223u; if (into > beat / 2) v += ((float)(r >> 16) / 32768.f - 1) * (float)std::exp(-(into - beat / 2) * 40) * .2f;
        v += (float)std::sin(2 * 3.14159265 * bassHz * t) * (quiet ? .12f : .25f);
        x->ch[0][(size_t)i] = v;
    }
    return x;
}
struct Pair {
    Rig r { nullptr }; Session& s = r.s; int64_t a = 0, b = 0;
    /** a: 48 bars at 124, b: 48 bars at 128 starting at bar 41 of the project */
    explicit Pair(bool grids = true, double bStart = 40 * bar) {
        auto p = std::make_shared<tk::Project>(*tk::Project::empty()); p->tempo = 124;
        p->samples["sa"] = tune("sa", "Nachtfahrt", 124, 48, 0, 55); p->samples["sb"] = tune("sb", "Morgenrot", 128, 48, .2, 65);
        if (grids) {
            tk::PSong ga; ga.bpm = 124; ga.root = 9; ga.minor = true; ga.gridSure = ga.keySure = 1; ga.sections = { { 0, "Intro" }, { 32, "Drop" }, { 96, "Break" }, { 112, "Drop" }, { 160, "Outro" } }; p->songs["sa"] = ga;
            tk::PSong gb = ga; gb.bpm = 128; gb.first = .2; gb.root = 4; p->songs["sb"] = gb;
        }
        auto clip = [&](const char* id, int track, double t, const char* colour) { tk::PClip c {}; c.type = tk::PClip::Audio; c.ref = -1; c.sample = id; c.track = track; c.t = t; c.d = 48 * bar; c.gain = 1; c.rate = 1; c.warp = grids; c.insert = track + 1; c.uid = tk::newUid(); c.color = colour; p->clips.push_back(c); return c.uid; };
        a = clip("sa", 0, 0, "#5aa9e6"); b = clip("sb", 1, bStart, "#f0c065"); s.open(p); s.ui.song = true;
    }
};
TransitionView& view(std::unique_ptr<View>& v) { return dynamic_cast<TransitionView&>(*v); }
juce::Point<float> lanePoint(TransitionView& v, bool b, double tick) { const auto r = v.laneArea(b); return { v.xOfTick(tick), (float)r.getCentreY() }; }
juce::Button* button(juce::Component& c, const juce::String& text) { for (auto* k : c.getChildren()) { if (auto* q = dynamic_cast<juce::Button*>(k)) if (q->getButtonText() == text) return q; if (auto* q = button(*k, text)) return q; } return nullptr; }
void clickButton(Driver& d, juce::Component& c, const juce::String& text) { auto* q = button(c, text); REQUIRE(q != nullptr); q->triggerClick(); d.pump(5); }
}

TEST_CASE("transition: opening changes nothing; dragging b and both edges lives in one gesture") {
    Pair t; auto& s = t.s; const auto before = s.project(); auto ptr = makeTransition(s, t.a, t.b); REQUIRE(ptr); auto& v = view(ptr); CHECK(v.getName() == "Übergang"_u); Driver d(v);
    REQUIRE(v.valid()); CHECK(s.project() == before); CHECK_FALSE(s.dirty()); CHECK_FALSE(v.pending()); v.setSize(880, 560); v.fit(); d.shot("fresh");
    const double s0 = v.overlapStart(), s1 = v.overlapEnd(), entry = v.entryBeat(); MESSAGE("proposed: bars " << s0 / bar << " .. " << s1 / bar << ", b enters at its beat " << entry); CHECK(s1 - s0 == doctest::Approx(8 * bar).epsilon(.01));
    // drag b four bars earlier
    const auto from = lanePoint(v, true, s0 + 3 * bar); d.drag(from, from.translated(v.xOfTick(0) - v.xOfTick(4 * bar), 0));
    CHECK(v.pending()); CHECK(v.overlapStart() == doctest::Approx(s0 - 4 * bar).epsilon(.001)); CHECK(v.entryBeat() == entry); CHECK(s.clip(t.b)->t == doctest::Approx(v.overlapStart()).epsilon(.001)); CHECK(v.overlapEnd() - v.overlapStart() == doctest::Approx(8 * bar).epsilon(.001)); CHECK(s.undoLabel().isEmpty());
    // shift: beat by beat
    double at = v.overlapStart(); d.drag(lanePoint(v, true, at + 2 * bar), lanePoint(v, true, at + 2 * bar + 96), juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::shiftModifier);
    CHECK(v.overlapStart() == doctest::Approx(at + 96).epsilon(.001));
    d.drag(lanePoint(v, true, v.overlapStart() + 2 * bar), lanePoint(v, true, v.overlapStart() + 2 * bar - 96), juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::shiftModifier);
    // the right edge: length
    const float y = (float)v.laneArea(false).getCentreY(); at = v.overlapStart(); d.drag({ v.xOfTick(v.overlapEnd()), y }, { v.xOfTick(at + 12 * bar), y });
    CHECK(v.overlapStart() == doctest::Approx(at).epsilon(.001)); CHECK(v.overlapEnd() - at == doctest::Approx(12 * bar).epsilon(.001));
    // the left edge: the end stays, b stays where it lies
    const double end = v.overlapEnd(), e0 = v.entryBeat(); d.drag({ v.xOfTick(v.overlapStart()), y }, { v.xOfTick(at + 4 * bar), y });
    CHECK(v.overlapStart() == doctest::Approx(at + 4 * bar).epsilon(.001)); CHECK(v.overlapEnd() == doctest::Approx(end).epsilon(.001)); CHECK(v.entryBeat() == e0 + 16);
    v.accept(); CHECK_FALSE(v.pending()); CHECK(s.undoLabel() == "Übergang"_u); CHECK(s.clip(t.b)->t == doctest::Approx(at + 4 * bar).epsilon(.001));
    s.undo(); CHECK(s.p() == *before); CHECK(s.undoLabel().isEmpty());
}

TEST_CASE("transition: bar buttons, kind tiles, keys, cancel and closing") {
    Pair t; auto& s = t.s; const auto before = s.project(); auto ptr = makeTransition(s, t.b, t.a); auto& v = view(ptr); Driver d(v); CHECK(v.clipA() == t.a); CHECK(v.clipB() == t.b);   // order by time
    int closed = 0; v.requestClose = [&] { closed++; };
    for (int n : { 16, 4, 8 }) { clickButton(d, v, juce::String(n)); CHECK(v.overlapEnd() - v.overlapStart() == doctest::Approx(n * bar).epsilon(.001)); CHECK(button(v, juce::String(n))->getToggleState()); }
    for (int k = 0; k < (int)tk::mix::Spec::count; k++) { clickButton(d, v, str(tk::mix::kindName((tk::mix::Spec::Kind)k))); CHECK(v.spec().kind == k); CHECK(v.pending()); CHECK(button(v, "8")->isEnabled() == (k < 3)); }
    CHECK(v.key(juce::KeyPress('2'))); CHECK(v.spec().kind == tk::mix::Spec::BassSwap);
    CHECK(v.key(juce::KeyPress(juce::KeyPress::upKey))); CHECK(button(v, "16")->getToggleState());
    double at = v.overlapStart(); CHECK(v.key(juce::KeyPress(juce::KeyPress::leftKey))); CHECK(v.overlapStart() == doctest::Approx(at - bar).epsilon(.001));
    CHECK(v.key(juce::KeyPress(juce::KeyPress::rightKey))); CHECK(v.overlapStart() == doctest::Approx(at).epsilon(.001));
    clickButton(d, v, "Tempo-Rampe"); CHECK_FALSE(v.spec().ramp); clickButton(d, v, "Beat-Sync"); CHECK_FALSE(v.spec().sync); CHECK_FALSE(button(v, "Tempo-Rampe")->isEnabled());
    CHECK(v.key(juce::KeyPress(juce::KeyPress::escapeKey))); CHECK(s.p() == *before); CHECK(s.undoLabel().isEmpty()); Driver::pump(5); CHECK(closed == 1); CHECK_FALSE(s.dirty());
    v.setBars(16); CHECK(v.pending()); ptr.reset(); CHECK(s.p() == *before); CHECK(s.undoLabel().isEmpty());                  // closing the window takes it back
    auto again = makeTransition(s, t.a, t.b); view(again).setBars(4); view(again).accept(); CHECK(s.undoLabel() == "Übergang"_u); const auto done = s.project(); again.reset(); CHECK(s.project() == done);
    again = makeTransition(s, t.a, t.b); CHECK(view(again).overlapEnd() - view(again).overlapStart() == doctest::Approx(4 * bar).epsilon(.001)); view(again).setKind(tk::mix::Spec::Cut); view(again).accept();     // a second run replaces the first
    s.undo(); s.undo(); CHECK(s.p() == *before);
}

TEST_CASE("transition: edits and undo from elsewhere are survived") {
    Pair t; auto& s = t.s; const auto before = s.project(); auto ptr = makeTransition(s, t.a, t.b); auto& v = view(ptr);
    v.setBars(16); const double moved = s.clip(t.b)->t;
    s.edit("Titel", Whole, [](tk::Project& q) { q.title = "x"; });                                        // commits the preview as its own step
    CHECK_FALSE(v.pending()); CHECK(v.status().contains("anderswo")); CHECK(s.undoLabel() == "Titel"); s.undo(); CHECK(s.undoLabel() == "Übergang"_u); CHECK(s.clip(t.b)->t == moved);
    v.setBars(4); CHECK(v.pending()); s.undo(); CHECK_FALSE(v.pending()); CHECK(s.clip(t.b)->t == moved);     // undo cancels the preview
    s.undo(); CHECK(s.p() == *before);
    // somebody moves a while nothing is pending: the view follows
    const double was = v.overlapStart(); s.edit("Clip verschieben", Playlist, [&](tk::Project& q) { q.clips[0].t = 4 * bar; }); CHECK(v.overlapStart() == doctest::Approx(was + 4 * bar).epsilon(.01));
    s.edit("Clip löschen"_u, Playlist, [&](tk::Project& q) { q.clips.pop_back(); }); CHECK_FALSE(v.valid()); v.setBars(8); v.accept(); v.reject(); s.undo();
    s.undo(); ptr = makeTransition(s, t.a, t.b); CHECK(view(ptr).valid()); s.open(tk::Project::empty()); CHECK_FALSE(view(ptr).valid());
}

TEST_CASE("transition: listening loops in the engine and never touches the project") {
    Pair t; auto& s = t.s; s.ui.song = false; const auto before = s.project(); auto ptr = makeTransition(s, t.a, t.b); auto& v = view(ptr); Driver d(v);
    clickButton(d, v, "Anhören"_u); CHECK(v.auditioning()); CHECK(s.playing()); CHECK(s.ui.song); CHECK_FALSE(s.p().loopOn); CHECK(s.p().loopB == before->loopB);
    const double from = std::floor(v.overlapStart() / bar + .01) * bar - 2 * bar, to = std::ceil(v.overlapEnd() / bar - .01) * bar + 2 * bar;
    t.r.advance(.5); CHECK(s.tick() >= from); CHECK(s.tick() < from + bar); v.frame(s.tick(), true);
    const double sec = (to - from) / 96 * 60 / 124; t.r.advance(sec); CHECK(s.tick() >= from); CHECK(s.tick() < from + 3 * bar);                        // wrapped around
    const double at = s.tick(); v.setKind(tk::mix::Spec::Cut); CHECK(s.playing()); t.r.advance(.1); CHECK(s.tick() > at);        // goes on without a jump
    v.setKind(tk::mix::Spec::Blend);
    clickButton(d, v, "Stopp"); CHECK_FALSE(v.auditioning()); CHECK_FALSE(s.playing()); CHECK_FALSE(s.ui.song); CHECK(v.pending()); CHECK(s.undoLabel().isEmpty());
    v.audition(true); s.stop(); Driver::pump(10); CHECK_FALSE(v.auditioning());                                               // space bar
    // Ctrl+Z while listening: the preview goes and so does the sound
    v.audition(true); s.undo(); Driver::pump(10); CHECK_FALSE(v.auditioning()); CHECK_FALSE(s.playing()); CHECK(s.p() == *before); CHECK(s.undoLabel().isEmpty());
    // somebody turns a knob while listening: two steps (transition, knob), nothing about loops, and it keeps playing
    v.setKind(tk::mix::Spec::BassSwap); v.audition(true); s.edit("Titel", Whole, [](tk::Project& q) { q.title = "y"; }); Driver::pump(10);
    CHECK(v.auditioning()); CHECK(s.playing()); CHECK(s.undoLabel() == "Titel"); s.undo(); CHECK(s.undoLabel() == "Übergang"_u); CHECK_FALSE(s.p().loopOn);
    v.audition(false); s.undo(); CHECK(s.p() == *before); CHECK(s.undoLabel().isEmpty());
    v.audition(true); v.reject(); CHECK_FALSE(s.playing()); CHECK(s.p() == *before);
    v.audition(true); ptr.reset(); CHECK_FALSE(s.playing()); CHECK(s.p() == *before);
    ptr = makeTransition(s, t.a, t.b); view(ptr).audition(true); view(ptr).accept(); CHECK_FALSE(s.playing()); CHECK_FALSE(s.p().loopOn);
}

TEST_CASE("transition: 16 bars after dragging b are 16 bars, or it is said") {
    Pair t; auto ptr = makeTransition(t.s, t.a, t.b); auto& v = view(ptr);
    v.setBars(8); const double was = v.exitBeat(); v.placeExit(was + 4); CHECK(v.overlapEnd() - v.overlapStart() == doctest::Approx(7 * bar).epsilon(.01));   // a ends
    v.setBars(16); CHECK(v.overlapEnd() - v.overlapStart() == doctest::Approx(16 * bar).epsilon(.001)); CHECK(v.overlapEnd() <= 48 * bar + 1); CHECK(v.status().contains("früher"_u));
    v.setBars(4); const double meet = v.exitBeat(); v.placeExit(meet - 64); v.setBars(8); CHECK(v.exitBeat() == meet - 64); CHECK(v.overlapEnd() - v.overlapStart() == doctest::Approx(8 * bar).epsilon(.001));   // room enough: the meeting place stays
    v.setBars(64); CHECK(v.overlapEnd() - v.overlapStart() < 63 * bar); CHECK(v.status().contains("möglich"_u));
}

TEST_CASE("transition: a clip deleted under the preview takes the preview with it") {
    for (int which = 0; which < 2; which++) {
        Pair t; auto& s = t.s; const auto before = s.project(); auto ptr = makeTransition(s, t.a, t.b); auto& v = view(ptr); int closed = 0; v.requestClose = [&] { closed++; }; juce::String said; s.toast = [&](const juce::String& x) { said = x; };
        v.setKind(tk::mix::Spec::BassSwap); if (which) v.audition(true); const auto gone = which ? t.b : t.a;
        s.edit("Clip löschen"_u, Playlist, [&](tk::Project& q) { std::erase_if(q.clips, [&](const tk::PClip& c) { return c.uid == gone; }); }); Driver::pump(20);
        CHECK_FALSE(v.valid()); CHECK_FALSE(s.playing()); CHECK(closed == 1); CHECK(said.isNotEmpty()); REQUIRE(s.p().clips.size() == 1); CHECK(s.p().clips[0] == before->clips[which ? 0 : 1]); CHECK(s.p().tempo == before->tempo); CHECK(s.p().autos.size() == before->autos.size()); CHECK(s.undoLabel() == "Clip löschen"_u);
        s.undo(); CHECK(s.p() == *before); CHECK(s.undoLabel().isEmpty());
    }
}

TEST_CASE("transition: stems count as one song") {
    Pair t; auto& s = t.s; std::vector<int64_t> second;
    s.edit("Stems", Playlist | Samples, [&](tk::Project& q) { q.samples["sa2"] = tune("sa2", "Nachtfahrt Bass", 124, 48, 0, 55); q.samples["sb2"] = tune("sb2", "Morgenrot Bass", 128, 48, .2, 65);
        const size_t n = q.clips.size(); for (size_t i = 0; i < n; i++) { q.clips[i].group = i ? "gb" : "ga"; auto c = q.clips[i]; c.sample = i ? "sb2" : "sa2"; c.uid = tk::newUid(); c.track = 2 + (int)i; second.push_back(c.uid); q.clips.push_back(c); } });
    auto ptr = makeTransition(s, t.a, t.b); auto& v = view(ptr); v.setSize(880, 560); v.setBars(8); CHECK_FALSE(v.analysing());             // the group's grid is enough
    for (int i = 0; i < 2; i++) { const auto *x = s.clip(i ? t.b : t.a), *y = s.clip(second[(size_t)i]); CHECK(y->t == doctest::Approx(x->t)); CHECK(y->d == doctest::Approx(x->d)); CHECK(y->fadeIn == x->fadeIn); CHECK(y->fadeOut == x->fadeOut); }
    Driver d(v); d.shot("stems"); v.halveTempo(false); CHECK(s.p().songs.at("sa").bpm == 62); CHECK(s.p().songs.at("sa2").bpm == 62); v.reject();
}

TEST_CASE("transition: default overlap, missing grids, the one, half and double tempo") {
    {   // clips side by side: 8 bars are proposed, only as a preview
        Pair t(true, 56 * bar); const auto before = t.s.project(); auto ptr = makeTransition(t.s, t.a, t.b); auto& v = view(ptr);
        CHECK(v.overlapEnd() - v.overlapStart() == doctest::Approx(8 * bar).epsilon(.01)); CHECK(v.overlapEnd() <= 48 * bar + 1); CHECK(t.s.project() == before);
    }
    Pair t(false); auto& s = t.s; auto ptr = makeTransition(s, t.a, t.b); auto& v = view(ptr); Driver d(v); v.setBars(8); CHECK(v.pending());
    CHECK(v.analysing()); s.edit("Titel", Whole, [](tk::Project& q) { q.title = "z"; }); s.undo(); const auto undoBefore = s.undoLabel(), redoBefore = s.redoLabel(); REQUIRE(waitFor([&] { return !v.analysing(); }, 120000));
    CHECK(s.undoLabel() == undoBefore); if (!v.pending()) CHECK(s.redoLabel() == redoBefore);                                  // no undo step of its own
    REQUIRE(s.p().songs.size() == 2); v.setBars(16); CHECK(v.pending()); MESSAGE("analysed: " << s.p().songs.at("sa").bpm << " / " << s.p().songs.at("sb").bpm);
    CHECK(s.p().songs.at("sa").bpm == doctest::Approx(124).epsilon(.01)); CHECK(s.p().songs.at("sb").bpm == doctest::Approx(128).epsilon(.01));
    const double bpm = s.p().songs.at("sa").bpm, first = s.p().songs.at("sa").first;
    v.halveTempo(false); CHECK(s.p().songs.at("sa").bpm == doctest::Approx(bpm / 2)); v.doubleTempo(false); CHECK(s.p().songs.at("sa").bpm == doctest::Approx(bpm));
    // "die Eins ist hier": button, then click on the second beat of a bar
    v.pickOne(false); CHECK(button(v, "Eins anklicken") != nullptr); const double beat = std::ceil(v.beatOfTick(false, v.overlapStart()) / 4) * 4 + 1; d.click(lanePoint(v, false, v.tickOfBeat(false, beat) + 5));
    CHECK(s.p().songs.at("sa").first == doctest::Approx(first + 60 / bpm).epsilon(.001)); CHECK(s.undoLabel() == "Die Eins setzen"); CHECK(v.pending());
    v.reject(); CHECK(s.p().songs.size() == 2); CHECK(s.p().songs.at("sa").first == doctest::Approx(first + 60 / bpm).epsilon(.001));    // grid edits stay, the transition does not
    v.setTempoByHand(true, 64); CHECK(s.p().songs.at("sb").bpm == 64);
}

TEST_CASE("transition: an existing transition can be removed") {
    Pair t; auto& s = t.s; const auto before = s.project(); auto ptr = makeTransition(s, t.a, t.b); auto& v = view(ptr); v.setSize(880, 560); CHECK_FALSE((button(v, "Übergang entfernen"_u) && button(v, "Übergang entfernen"_u)->isVisible()));
    v.setKind(tk::mix::Spec::BassSwap); v.accept(); ptr = makeTransition(s, t.a, t.b); auto& w = view(ptr); w.setSize(880, 560); Driver d(w); auto* x = button(w, "Übergang entfernen"_u); REQUIRE(x); CHECK(x->isVisible()); d.shot("remove");
    int closed = 0; w.requestClose = [&] { closed++; }; w.setSize(420, 360); CHECK(button(w, "Entfernen")->isVisible()); CHECK(w.getLocalBounds().contains(button(w, "Entfernen")->getBounds())); d.shot("remove-420", 2);
    clickButton(d, w, "Entfernen"); Driver::pump(5); CHECK(closed == 1); CHECK(s.undoLabel() == "Übergang entfernen"_u); CHECK(s.p().autos.size() == before->autos.size());
    for (int i = 0; i < 2; i++) { const auto &c = s.p().clips[(size_t)i], &o = before->clips[(size_t)i]; CHECK(c.t == doctest::Approx(o.t)); CHECK(c.d == doctest::Approx(o.d)); CHECK(c.fadeIn == 0); CHECK(c.fadeOut == 0); CHECK(c.env.empty()); }
    s.undo(); CHECK(s.undoLabel() == "Übergang"_u); s.undo(); CHECK(s.p() == *before);
}

TEST_CASE("transition: dragging without a grid at song a says why") {
    Pair t; auto& s = t.s; s.edit("Kein Takt", Samples, [](tk::Project& q) { q.songs["sa"] = tk::PSong {}; }); auto ptr = makeTransition(s, t.a, t.b); auto& v = view(ptr); v.setSize(880, 560); v.fit(); Driver d(v);
    auto* tempo = button(v, "Tempo eingeben"); REQUIRE(tempo); CHECK_FALSE(tempo->getToggleState()); const auto before = s.project();
    const auto from = lanePoint(v, true, v.overlapStart() + 2 * bar); d.drag(from, from.translated(-60, 0)); CHECK(tempo->getToggleState()); CHECK(s.project() == before); d.shot("no-grid");
    v.setSize(420, 360); d.shot("no-grid-420", 2); v.setTempoByHand(false, 124); CHECK_FALSE(tempo->getToggleState()); CHECK(tempo->getButtonText() == "124 BPM"); v.reject();
}

TEST_CASE("transition: in the middle of a chain the later songs move along; removal works in either order") {
    Pair t; auto& s = t.s; int64_t c = 0;
    s.edit("Dritter", Playlist | Samples, [&](tk::Project& q) { q.samples["sc"] = tune("sc", "Abendlied", 126, 48, 0, 73); q.songs["sc"] = q.songs["sa"]; q.songs["sc"].bpm = 126; auto x = q.clips[1]; x.sample = "sc"; x.uid = c = tk::newUid(); x.track = 2; x.insert = 3; x.t = 80 * bar; q.clips.push_back(x); });
    { auto p = makeTransition(s, t.b, c); view(p).accept(); } const double gap = s.clip(c)->t - s.clip(t.b)->t;
    auto ptr = makeTransition(s, t.a, t.b); auto& v = view(ptr); v.setSize(880, 560); v.setBars(8); const double bAt = s.clip(t.b)->t, cAt = s.clip(c)->t; v.placeExit(v.exitBeat() - 32);
    CHECK(s.clip(t.b)->t == doctest::Approx(bAt - 8 * bar).epsilon(.01)); CHECK(s.clip(c)->t == doctest::Approx(cAt - 8 * bar).epsilon(.01)); CHECK(s.clip(c)->t - s.clip(t.b)->t == doctest::Approx(gap).epsilon(.01)); CHECK(v.status().contains("danach"));
    Driver d(v); d.shot("chain"); v.accept();
    const auto with = s.project(); auto back = makeTransition(s, t.b, t.a); auto& w = view(back); CHECK(w.clipA() == t.a); w.remove(); CHECK(s.undoLabel() == "Übergang entfernen"_u); CHECK(s.clip(t.a)->env.empty()); CHECK(s.clip(c)->t - s.clip(t.b)->t == doctest::Approx(gap).epsilon(.01)); s.undo(); CHECK(s.p() == *with);
    tk::Project q = *with; CHECK(tk::mix::untransition(q, t.b, t.a));
}

TEST_CASE("transition: unsure grids and keys are said, stems may be named by any part, big stretches are warned") {
    Pair t; auto& s = t.s; std::string opened; openSampleEditorHook = [&](Session&, const std::string& id, int64_t) { opened = id; };
    s.edit("Unsicher", Samples, [](tk::Project& q) { q.songs["sa"].gridSure = .5f; q.songs["sb"].keySure = .5f; q.songs["sa"].keySure = .2f; });
    auto ptr = makeTransition(s, t.a, t.b); auto& v = view(ptr); v.setSize(880, 560); v.fit(); Driver d(v); d.shot("unsure");
    juce::Array<juce::Button*> checks; for (auto* k : v.getChildren()) if (auto* b = dynamic_cast<juce::Button*>(k)) if (b->getButtonText() == "Raster prüfen"_u && b->isVisible()) checks.add(b);
    REQUIRE(checks.size() == 1); checks[0]->triggerClick(); d.pump(5); CHECK(opened == "sa"); CHECK_FALSE(button(v, "Tonart passt"));
    v.setSize(420, 360); d.shot("unsure-420", 2); v.setSize(880, 560); v.halveTempo(false); CHECK(s.p().songs.at("sa").gridSure == 1); CHECK_FALSE(checks[0]->isVisible());
    v.setTempoByHand(true, 90); v.setKind(tk::mix::Spec::Blend); CHECK(v.status().contains("schneller")); v.reject();
    openSampleEditorHook = nullptr;
}

TEST_CASE("transition: needs two audio clips") {
    Rig r; auto ptr = makeTransition(r.s, 0, 0); REQUIRE(ptr); auto& v = view(ptr); CHECK_FALSE(v.valid()); v.setSize(860, 520); Driver d(v); d.shot("transition-empty"); v.setBars(8); v.audition(true); v.accept(); CHECK(r.s.undoLabel().isEmpty());
}

TEST_CASE("transition: sizes, screenshots and paint time") {
    Pair t; auto& s = t.s; auto ptr = makeTransition(s, t.a, t.b); auto& v = view(ptr); v.setSize(880, 560); v.setKind(tk::mix::Spec::BassSwap); v.setBars(16); CHECK(v.tempoAfter() == doctest::Approx(128).epsilon(.01));
    for (auto [w, h] : { std::pair { 420, 360 }, { 420, 620 }, { 560, 420 }, { 640, 480 }, { 880, 560 }, { 1400, 820 } }) {
        v.setSize(w, h); v.fit(); v.changed(Playlist); Driver d(v); d.shot("transition-" + juce::String(w) + "x" + juce::String(h), w < 700 ? 2.f : 1.f); INFO("size " << w << " x " << h);
        for (auto* c : v.getChildren()) { INFO(c->getTitle()); if (!c->isVisible()) continue; CHECK(v.getLocalBounds().contains(c->getBounds())); if (dynamic_cast<juce::Button*>(c)) { CHECK(c->getWidth() >= 24); CHECK(c->getHeight() >= 20); } }
        CHECK(v.laneArea(false).getHeight() >= 60); CHECK(v.laneArea(true).getHeight() >= 60); CHECK(button(v, "Übernehmen"_u)->isVisible()); CHECK(button(v, "Abbrechen")->isVisible()); }
    v.setSize(880, 560); for (int k = 0; k < (int)tk::mix::Spec::count; k++) { v.setKind((tk::mix::Spec::Kind)k); Driver d(v); d.shot("kind-" + juce::String(k)); }
    v.setKind(tk::mix::Spec::Filter); v.setSize(1600, 900); auto ms = [](auto a) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count(); };
    juce::Image img(juce::Image::ARGB, 1600, 900, true); auto paint = [&] { juce::Graphics g(img); v.paintEntireComponent(g, true); };
    auto t0 = std::chrono::steady_clock::now(); paint(); const double cold = ms(t0); t0 = std::chrono::steady_clock::now(); for (int i = 0; i < 20; i++) paint(); const double warm = ms(t0) / 20;
    t0 = std::chrono::steady_clock::now(); for (int i = 0; i < 20; i++) v.setAmount(.3f + .01f * (float)i); const double change = ms(t0) / 20;
    MESSAGE("paint ms: first " << cold << ", cached " << warm << "; change of a choice " << change); CHECK(warm < 25); CHECK(change < 50);
    v.reject();
}

TEST_CASE("transition: what is chosen is heard in the rendered audio") {
    Pair t; auto& s = t.s; auto ptr = makeTransition(s, t.a, t.b); auto& v = view(ptr);
    // a has its bass at 55 Hz, b at 65 Hz: who is playing can be read from the sound
    struct Sound { double rms, a, b; };
    auto hear = [&](double from, double to) { tk::RenderOptions o; o.from = from; o.to = to; o.tail = 0; o.workers = 0; const auto x = tk::renderOffline(s.project(), o); const size_t n = x.l.size(); double sum = 0; for (float q : x.l) sum += q * (double)q;
        auto at = [&](double hz) { double re = 0, im = 0; for (size_t i = 0; i < n; i++) { const double w = 6.283185307179586 * hz * (double)i / x.sampleRate; re += x.l[i] * std::cos(w); im += x.l[i] * std::sin(w); } return std::sqrt(re * re + im * im) / std::max<size_t>(1, n); };
        return Sound { std::sqrt(sum / std::max<size_t>(1, n)), at(55), at(65) }; };
    for (int k = 0; k < (int)tk::mix::Spec::count; k++) {
        v.setKind((tk::mix::Spec::Kind)k); if (k == 0) v.setBars(8); if (!v.pending()) v.setAmount(.6f); REQUIRE(v.pending()); const double s0 = v.overlapStart(), s1 = v.overlapEnd(); INFO("kind " << k << " bars " << s0 / bar << " .. " << s1 / bar);
        const auto before = hear(s0 - 4 * bar, s0 - bar), after = hear(s1 + bar, s1 + 5 * bar); CHECK(before.rms > .02); CHECK(after.rms > .02); CHECK(before.a > 3 * before.b); CHECK(after.b > 3 * after.a);
        if (s1 - s0 > 1) CHECK(hear(s0, s1).rms > .01);
        if (k == tk::mix::Spec::BassSwap) { const auto first = hear(s0, s0 + (s1 - s0) * .4), last = hear(s0 + (s1 - s0) * .6, s1); CHECK(first.a > 3 * first.b); CHECK(last.b > 3 * last.a); }
    }
    v.reject();
}
