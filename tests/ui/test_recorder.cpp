// Recording against a simulated sound card: the engine's own output is looped back into the input with the card's delay,
// so where a sound lands on the time line can be measured to the sample.
#include <cmath>
#include "Driver.h"
#include "MainView.h"
#include "tk/cliptime.h"
#include "views/PlaylistView.h"
using ui::Recorder;

namespace {
constexpr double kSr = 44100;
struct Card : ui::InputSource {
    ui::Session& s; ui::InputListener* l = nullptr; Recorder* rec = nullptr;
    int64_t frame = 0; int block = 256, inLat = 200, outLat = 317, measured = 0, channels = 2; Clock last;
    std::vector<float> line = std::vector<float>(1 << 16, 0.f);          // the cable: output, delayed by the round trip
    std::function<float(int64_t)> signal;                                // replaces the loop back
    std::vector<std::pair<int64_t, juce::MidiMessage>> midi;             // (arrival frame, message)
    std::vector<float> out; bool keep = false;
    explicit Card(ui::Session& x) : s(x) {}
    void addInputListener(ui::InputListener* x) override { l = x; } void removeInputListener(ui::InputListener*) override { l = nullptr; }
    Info info() const override { Info i; i.sampleRate = kSr; i.channels = channels; i.blockSize = block; i.inputLatency = inLat; i.outputLatency = outLat; i.measuredRoundTrip = measured; i.running = true; return i; }
    Clock clock() const override { return last; }
    int roundTrip() const { return measured > 0 ? measured : inLat + outLat; }
    double seconds() const { return (double)frame / kSr; }
    void attach(Recorder& r) { rec = &r; r.now = [this] { return seconds() + .5; }; }   // the clock of the computer starts elsewhere
    void step() {
        s.flush(); auto* e = s.engine(); std::vector<float> a((size_t)block), b((size_t)block), L((size_t)block), R((size_t)block);
        for (int i = 0; i < block; i++) a[(size_t)i] = b[(size_t)i] = signal ? signal(frame + i) : frame + i >= roundTrip() ? line[(size_t)((frame + i - roundTrip()) & 0xffff)] : 0.f;
        last = { frame, e->tick(), e->playing() };
        for (auto it = midi.begin(); it != midi.end();) if (it->first < frame + block) { if (l) l->midiIn(it->second, it->first); it = midi.erase(it); } else ++it;
        const float* ch[2] = { a.data(), b.data() }; if (l) l->audioIn(ch, channels, block, frame);
        if (l) if (const int64_t in = l->playIn(frame); in >= 0) e->livePlayIn(in);   // as the audio host does
        e->process(L.data(), R.data(), block);
        for (int i = 0; i < block; i++) line[(size_t)((frame + i) & 0xffff)] = L[(size_t)i];
        if (l) l->audioOut(L.data(), R.data(), block, frame);
        if (keep) out.insert(out.end(), L.begin(), L.end());
        frame += block; if (rec) rec->poll();
    }
    void run(double sec) { for (int64_t end = frame + (int64_t)(sec * kSr); frame < end;) step(); }
    void until(double tick) { for (int i = 0; i < 100000 && s.engine()->tick() < tick; i++) step(); }
    void finish() { rec->stop(); for (int i = 0; i < 4000 && rec->active(); i++) step(); REQUIRE(!rec->active()); }
};
struct Studio {
    Rig r { nullptr }; ui::Session& s = r.s; Card card { r.s }; juce::File dir = juce::File::createTempFile("tkrec"); std::unique_ptr<Recorder> rec;
    Studio() {
        s.open(ui::Session::newProject()); s.ui.song = true; dir.createDirectory();
        rec = std::make_unique<Recorder>(s, [this] { return &card; }, dir); card.attach(*rec);
        rec->opt.notes = false; rec->opt.automation = false; rec->poll(); card.run(.05);
    }
    ~Studio() { rec = nullptr; dir.deleteRecursively(); }
};
/** single clicks at the given ticks on their own track, the thing a loop back recording has to reproduce */
void clicks(ui::Session& s, const std::vector<double>& ticks, double loopA = 0, double loopB = 0, std::function<void(tk::Project&)> more = {}) {
    s.edit("t", ui::Whole, [&](tk::Project& p) {
        auto smp = std::make_shared<tk::Sample>(); smp->id = "imp"; smp->name = "imp"; smp->sampleRate = kSr; smp->ch[0].assign(600, 0.f); smp->ch[0][100] = smp->ch[0][101] = .4f; tk::ops::addSample(p, smp);
        tk::ops::growTracks(p, 1); if (more) more(p);
        for (double t : ticks) { tk::PClip c {}; c.type = tk::PClip::Audio; c.ref = -1; c.sample = "imp"; c.track = 0; c.t = t; c.d = 8; c.gain = 1; c.rate = 1; c.insert = 1; c.uid = tk::newUid(); p.clips.push_back(c); }
        if (loopB > loopA) { p.loopOn = true; p.loopA = loopA; p.loopB = loopB; }
    });
}
std::vector<int> peaks(const std::vector<float>& v, float over = .1f) {
    std::vector<int> out; for (size_t i = 1; i + 1 < v.size(); i++) if (std::abs(v[i]) > over && std::abs(v[i]) >= std::abs(v[i - 1]) && std::abs(v[i]) > std::abs(v[i + 1]) && (out.empty() || (int)i - out.back() > 200)) out.push_back((int)i);
    return out;
}
tk::Audio render(const tk::Project& p) { tk::RenderOptions o; o.tail = .5; o.workers = 0; auto q = std::make_shared<tk::Project>(p); q->loopOn = false; return tk::renderOffline(q, o); }
std::vector<tk::PClip> recorded(const ui::Session& s) { std::vector<tk::PClip> v; for (auto& c : s.p().clips) if (c.type == tk::PClip::Audio && c.sample != "imp") v.push_back(c); return v; }
/** the originals muted, one take heard: where do its clicks come out? */
std::vector<int> playTake(const ui::Session& s, int64_t uid) {
    auto p = s.p(); for (auto& c : p.clips) c.mute = c.sample == "imp" || (c.type == tk::PClip::Audio && c.uid != uid);
    return peaks(render(p).l);
}
/** largest distance in samples between the clicks of the take and the originals that lie inside it */
int worst(const std::vector<int>& want, const std::vector<int>& got, int& found) {
    int bad = 0; found = 0; for (int g : got) { int best = 1 << 30; for (int w : want) best = std::min(best, std::abs(w - g)); bad = std::max(bad, best); found++; } return bad;
}
}

TEST_CASE("recorder: a loop back lands where it was heard, sample exact, one undo step") {
    for (const bool measured : { false, true }) {
        Studio st; auto& s = st.s; if (measured) st.card.measured = 1234;
        const std::vector<double> at { 96, 200, 384, 500, 672 }; clicks(s, at);
        const auto want = peaks(render(s.p()).l); REQUIRE(want.size() == at.size());
        const auto before = s.project();
        REQUIRE(st.rec->start()); st.card.until(760); st.card.finish();
        const auto takes = recorded(s); REQUIRE(takes.size() == 1);
        CHECK(takes[0].t == doctest::Approx(0).epsilon(.001)); CHECK(takes[0].warp); CHECK_FALSE(takes[0].mute); CHECK(takes[0].d >= 759);
        const auto song = s.p().songs.at(takes[0].sample); CHECK(song.gridSure == 1); CHECK(song.bpm == doctest::Approx(s.p().tempo).epsilon(1e-6)); CHECK(song.marks.empty());
        int n; const auto got = playTake(s, takes[0].uid); const int bad = worst(want, got, n);
        MESSAGE((measured ? "measured round trip: " : "reported latency: ") << "clicks " << n << ", worst timing error " << bad << " samples, mixer latency " << st.rec->mixLatency());
        CHECK(n == (int)at.size()); CHECK(bad <= 1);
        CHECK(s.undoLabel() == "Aufnahme"); s.undo(); CHECK(s.p() == *before);
    }
}

TEST_CASE("recorder: exact under tempo automation, and the take follows a new tempo") {
    Studio st; auto& s = st.s;
    const std::vector<double> at { 96, 384, 700, 960, 1300, 1440 };
    clicks(s, at, 0, 0, [](tk::Project& p) {
        const int a = tk::ops::addAuto(p, "tempo", 1536); p.autos[(size_t)a].pts = { { 0, (110 - 20) / 280.f, 0, false, false }, { 1536, (170 - 20) / 280.f, 0, false, false } };
        tk::ops::growTracks(p, 2); tk::PClip c {}; c.type = tk::PClip::Auto; c.ref = a; c.track = 1; c.d = 1536; c.gain = 1; c.rate = 1; c.uid = tk::newUid(); p.clips.push_back(c);
    });
    const auto want = peaks(render(s.p()).l); REQUIRE(want.size() == at.size());
    REQUIRE(st.rec->start()); st.card.until(1510); st.card.finish();
    const auto takes = recorded(s); REQUIRE(takes.size() == 1);
    const auto song = s.p().songs.at(takes[0].sample); CHECK(song.marks.size() > 4);
    int n; const auto got = playTake(s, takes[0].uid); const int bad = worst(want, got, n);
    MESSAGE("tempo 110 -> 170: clicks " << n << ", worst timing error " << bad << " samples, " << song.marks.size() << " grid marks");
    CHECK(n == (int)at.size()); CHECK(bad <= 8);
}

TEST_CASE("recorder: every loop pass is a take, the last full one is heard, punch cuts to the loop region") {
    Studio st; auto& s = st.s; const std::vector<double> at { 48, 200, 310 };
    clicks(s, at, 0, 384);
    auto once = s.p(); once.loopOn = false; const auto want = peaks(render(once).l);
    REQUIRE(st.rec->start()); const double bar = 384 * 60 / (s.p().tempo * 96); st.card.run(3 * bar + .2); st.card.finish();
    auto takes = recorded(s); REQUIRE(takes.size() == 4);
    int heard = 0; for (auto& c : takes) heard += !c.mute; CHECK(heard == 1);
    const auto& last = takes.back(); CHECK_FALSE(last.mute); CHECK(last.d == doctest::Approx(384).epsilon(.001));   // the fourth was only begun
    for (auto& c : takes) { CHECK(c.track == takes[0].track); CHECK(c.group == takes[0].group); CHECK_FALSE(c.group.empty()); CHECK(std::abs(c.t) < .01); }
    int full = 0, bad = 0; for (auto& c : takes) if (c.d > 300) { int n; bad = std::max(bad, worst(want, playTake(s, c.uid), n)); CHECK(n == 3); full++; }
    MESSAGE("loop: " << takes.size() << " takes, " << full << " full, worst timing error " << bad << " samples"); CHECK(full == 3); CHECK(bad <= 2);
    {   // the take menu of the playlist: another pass is heard, one undo step
        const auto view = ui::makePlaylist(s); auto& pl = dynamic_cast<ui::PlaylistView&>(*view); pl.chooseTake(takes[0].group, takes[0].uid);
        int on = 0; for (auto& c : recorded(s)) { on += !c.mute; if (!c.mute) CHECK(c.uid == takes[0].uid); } CHECK(on == 1); CHECK(s.undoLabel() == juce::String(juce::CharPointer_UTF8("Take w\xc3\xa4hlen"))); s.undo();
    }
    s.undo(); CHECK(recorded(s).empty());
    // punch: only the loop region is kept, the transport starts a bar before it
    s.edit("t", ui::Playlist, [](tk::Project& p) { p.loopOn = false; p.loopA = 192; p.loopB = 480; });
    st.rec->opt.punch = true; st.card.run(.5); s.seek(0); st.card.run(.05);
    REQUIRE(st.rec->start()); st.card.until(620); st.card.finish();
    takes = recorded(s); REQUIRE(takes.size() == 1); CHECK(takes[0].t == doctest::Approx(192).epsilon(.001)); CHECK(takes[0].d == doctest::Approx(288).epsilon(.001));
    int n; const auto got = playTake(s, takes[0].uid); CHECK(worst(want, got, n) <= 1); CHECK(n == 2);
}

TEST_CASE("recorder: MIDI and computer keyboard into the pattern or a new clip") {
    Studio st; auto& s = st.s; auto& o = st.rec->opt; o.audio = false; o.notes = true;
    s.edit("t", ui::Channels | ui::Patterns, [](tk::Project& p) { tk::ops::addChannel(p, "supersaw"); p.patterns[0].len = 768; });
    s.ui.channel = s.p().channels[0].id; s.ui.song = false; s.uiChanged(); st.card.run(.05);
    const double fpt = kSr * 60 / (s.p().tempo * 96);
    // a key is struck when the player hears the tick: that reaches the host one output latency later
    auto play = [&](double tick, double len, int key, int vel) {
        const int64_t start = st.card.frame, mix = (int64_t)st.rec->mixLatency();
        auto when = [&](double t) { return start + (int64_t)std::llround(t * fpt) + st.card.outLat + mix; };
        st.card.midi.push_back({ when(tick), juce::MidiMessage::noteOn(1, key, (juce::uint8)vel) }); st.card.midi.push_back({ when(tick + len), juce::MidiMessage::noteOff(1, key) });
    };
    auto notes = [&] { const auto& v = s.p().patterns[0].notes; return v.empty() ? std::vector<tk::PNote>() : v[0]; };
    REQUIRE(st.rec->start()); play(96, 48, 60, 100); play(203, 48, 64, 50);
    st.card.midi.push_back({ st.card.frame + (int64_t)(300 * fpt), juce::MidiMessage::controllerEvent(1, 64, 127) });
    play(384, 24, 67, 127); st.card.midi.push_back({ st.card.frame + (int64_t)(500 * fpt) + st.card.outLat + (int64_t)st.rec->mixLatency(), juce::MidiMessage::controllerEvent(1, 64, 0) });
    st.card.until(700); CHECK(notes().size() == 3);           // already in the pattern while recording, for the next round
    st.card.finish();
    auto v = notes(); REQUIRE(v.size() == 3);
    MESSAGE("note starts " << v[0].t << " " << v[1].t << " " << v[2].t << " (played at 96, 203, 384)");
    CHECK(v[0].t == doctest::Approx(96).epsilon(.001)); CHECK(v[1].t == doctest::Approx(203).epsilon(.001)); CHECK(v[0].d == doctest::Approx(48).epsilon(.01)); CHECK(v[0].vel == doctest::Approx(100 / 127.f)); CHECK(v[1].key == 64);
    CHECK(v[2].d == doctest::Approx(116).epsilon(.01));     // held by the pedal until 500
    CHECK(s.undoLabel() == "Aufnahme"); s.undo(); CHECK(notes().empty());
    // quantise, then overdub and replace
    o.quantize = 24; REQUIRE(st.rec->start()); play(101, 40, 60, 100); st.card.until(300); st.card.finish(); v = notes(); REQUIRE(v.size() == 1); CHECK(v[0].t == 96);
    REQUIRE(st.rec->start()); play(190, 20, 62, 90); st.card.until(300); st.card.finish(); CHECK(notes().size() == 2);
    o.replace = true; REQUIRE(st.rec->start()); play(48, 20, 70, 90); st.card.until(300); st.card.finish(); v = notes(); REQUIRE(v.size() == 1); CHECK(v[0].key == 70);
    // song mode: a new pattern and its clip
    o.replace = false; o.quantize = 0; s.setSong(true); s.seek(384); st.card.run(.05); const auto patterns = s.p().patterns.size();
    REQUIRE(st.rec->start()); const int64_t f0 = st.card.frame, mix = (int64_t)st.rec->mixLatency();
    st.card.midi.push_back({ f0 + (int64_t)(96 * fpt) + st.card.outLat + mix, juce::MidiMessage::noteOn(1, 72, (juce::uint8)100) });
    st.card.run(1.0); st.rec->keyNote(50, .8f, true); st.card.run(.2); st.rec->keyNote(50, 0, false); st.card.finish();
    REQUIRE(s.p().patterns.size() == patterns + 1); const auto& made = s.p().patterns.back(); REQUIRE(made.notes[0].size() == 2);
    CHECK(made.notes[0][0].t == doctest::Approx(96).epsilon(.005)); CHECK(made.notes[0][0].key == 72); CHECK(made.notes[0][0].d > 100);   // never released: ends with the recording
    const auto it = std::find_if(s.p().clips.begin(), s.p().clips.end(), [&](const tk::PClip& c) { return c.type == tk::PClip::Pattern; }); REQUIRE(it != s.p().clips.end()); CHECK(it->t == 384); CHECK(it->d == made.len);
}

namespace {
/** what the knob did, as the player heard it */
struct Ride {
    std::vector<std::pair<double, double>> moves;                 // (song tick heard, value)
    double at(double tick) const { auto i = std::upper_bound(moves.begin(), moves.end(), tick, [](double t, const auto& m) { return t < m.first; }); if (i == moves.begin()) return moves.front().second; if (i == moves.end()) return moves.back().second; const auto &a = *(i - 1), &b = *i; return b.first - a.first > 8 ? (tick < b.first ? a.second : b.second) : a.second + (tick - a.first) / (b.first - a.first) * (b.second - a.second); }   // a long rest holds
};
const tk::PClip* autoClip(const ui::Session& s, const std::string& path, double tick) { const tk::PClip* best = nullptr; for (auto& c : s.p().clips) if (c.type == tk::PClip::Auto && !c.mute && s.p().autos[(size_t)c.ref].target == path && c.t <= tick && tick < c.t + c.d) best = &c; return best; }
double played(const ui::Session& s, const std::string& path, double tick) { const auto* c = autoClip(s, path, tick); return c ? s.p().autos[(size_t)c->ref].value(tick - c->t + c->off) : -1; }
}

TEST_CASE("recorder: knob rides become automation within 1 % and 5 ms") {
    Studio st; auto& s = st.s; st.rec->opt.audio = false; st.rec->opt.automation = true;
    const std::vector<std::string> paths { "mx/1/vol", "mx/1/eqL", "xfade" };
    const auto before = s.project(); std::vector<Ride> truth(paths.size());
    REQUIRE(st.rec->start()); st.card.block = 128; st.card.run(.5);
    const double fpt = kSr * 60 / (s.p().tempo * 96), mix = st.rec->mixLatency();
    const int64_t start = st.card.frame - (int64_t)std::llround(s.engine()->tick() * fpt);
    auto g = s.gesture("Regler");
    double moveStart = 0, moveEnd = 0;
    for (int i = 0; i < 600; i++) {
        const double x = i / 600.0;                                                   // about three and a half seconds of movement
        for (size_t k = 0; k < paths.size(); k++) {
            if (k == 2 && i > 250 && i < 350) continue;                                // the crossfader rests in between
            const auto def = s.p().resolve(paths[k]).def;
            const double n = k == 0 ? .5 + .45 * std::sin(x * 9) : k == 1 ? .5 - .5 * std::sin(x * 14) : x < .5 ? .5 : std::min(1.0, .5 + (x - .5) * 3);
            const double tick = ((double)(st.card.frame - start) - st.card.outLat - mix) / fpt;
            s.setValue(paths[k], def.denorm((float)n), g.get()); truth[k].moves.push_back({ tick, (double)def.norm(def.denorm((float)n)) });
            CHECK(s.shown(paths[k]) == doctest::Approx(def.denorm((float)n)));       // the control follows the hand
        }
        st.card.step(); st.card.step();
    }
    g.reset(); st.card.run(.3); st.card.finish();
    const double ms5 = .005 * kSr / fpt;
    for (size_t k = 0; k < paths.size(); k++) {
        double bad = 0; int points = 0; moveStart = truth[k].moves.front().first; moveEnd = truth[k].moves.back().first;
        CHECK(played(s, paths[k], moveStart - ms5 * .4) == doctest::Approx(before->resolve(paths[k]).def.norm(tk::ops::value(*before, before->resolve(paths[k])))).epsilon(.01));   // as it was until the hand moved
        for (double t = moveStart + ms5 / 3; t <= moveEnd; t += ms5 / 3) {
            if (k == 2 && t > truth[k].moves[250].first && t < truth[k].moves[251].first - ms5) { bad = std::max(bad, std::abs(played(s, paths[k], t) - truth[k].moves[250].second)); continue; }
            double e = 1e9; for (double d = -ms5; d <= ms5 + 1e-9; d += ms5 / 10) e = std::min(e, std::abs(played(s, paths[k], t) - truth[k].at(t + d))); bad = std::max(bad, e);
        }
        const auto* c = autoClip(s, paths[k], (moveStart + moveEnd) / 2); REQUIRE(c); points = (int)s.p().autos[(size_t)c->ref].pts.size(); CHECK(s.p().autos[(size_t)c->ref].fine);   // rides play at every tick
        MESSAGE(paths[k] << ": worst error " << bad * 100 << " % (within 5 ms), " << points << " points for " << truth[k].moves.size() << " movements");
        CHECK(bad <= .01); CHECK(points < (int)truth[k].moves.size() / 2);
        CHECK(played(s, paths[k], moveStart - ms5 * 3) == -1);                        // nothing written before the hand moved
    }
    CHECK(s.undoLabel() == "Aufnahme");
    for (const auto& p : paths) CHECK(s.value(p) == tk::ops::value(*before, before->resolve(p)));   // the knobs are back, the clips carry the movement
    s.undo(); CHECK(s.p().autos.size() == before->autos.size()); CHECK(s.p().clips.size() == before->clips.size()); for (const auto& p : paths) CHECK(s.value(p) == tk::ops::value(*before, before->resolve(p)));
}

TEST_CASE("recorder: a new ride replaces the old curve only where it was made; every loop pass its own clip") {
    Studio st; auto& s = st.s; st.rec->opt.audio = false; st.rec->opt.automation = true;
    s.edit("t", ui::Playlist, [](tk::Project& p) {
        const int a = tk::ops::addAuto(p, "mx/1/vol", 1536); p.autos[(size_t)a].pts = { { 0, .2f, 0, false, false }, { 1536, .2f, 0, false, false } };
        tk::ops::growTracks(p, 1); tk::PClip c {}; c.type = tk::PClip::Auto; c.ref = a; c.d = 1536; c.gain = 1; c.rate = 1; c.uid = tk::newUid(); p.clips.push_back(c);
    });
    const auto before = s.project(); const auto def = s.p().resolve("mx/1/vol").def;
    REQUIRE(st.rec->start()); st.card.until(400);
    for (int i = 0; i < 100; i++) { s.setValue("mx/1/vol", def.denorm(.2f + i * .006f)); st.card.step(); }
    CHECK(s.shown("mx/1/vol") == doctest::Approx(def.denorm(.2f + 99 * .006f)));      // the old curve does not take the knob back
    st.card.until(800); st.card.finish();
    CHECK(played(s, "mx/1/vol", 200) == doctest::Approx(.2).epsilon(.01)); CHECK(played(s, "mx/1/vol", 700) == doctest::Approx(.794).epsilon(.01)); CHECK(played(s, "mx/1/vol", 1200) == doctest::Approx(.2).epsilon(.01));
    int clips = 0; for (auto& c : s.p().clips) clips += c.type == tk::PClip::Auto && !c.mute; CHECK(clips == 3);
    s.undo(); CHECK(s.p() == *before);
    // in a loop
    s.edit("t", ui::Playlist, [](tk::Project& p) { p.clips.clear(); p.autos.clear(); p.loopOn = true; p.loopA = 0; p.loopB = 384; });
    s.seek(0); st.card.run(.1);
    REQUIRE(st.rec->start());
    for (int pass = 0; pass < 2; pass++) { st.card.until(100); for (int i = 0; i < 40; i++) { s.setValue("mx/1/vol", def.denorm(pass ? .9f : .3f)); st.card.step(); } st.card.until(370); while (s.engine()->tick() > 100) st.card.step(); }
    st.card.finish();
    CHECK(played(s, "mx/1/vol", 300) == doctest::Approx(.9).epsilon(.01));            // the later pass counts
    CHECK(s.undoLabel() == "Aufnahme");
}

TEST_CASE("recorder: saving while recording writes the project without any trace of the running take") {
    Studio st; auto& s = st.s; st.rec->opt.audio = false; st.rec->opt.automation = true;
    const auto a = juce::File::createTempFile("a.json"), b = juce::File::createTempFile("b.json");
    auto text = [](const juce::File& f) { return tk::Project::loadFile(ui::utf8(f.getFullPathName()))->save(); };
    REQUIRE(s.saveFile(a)); const auto before = s.project();
    REQUIRE(st.rec->start()); st.card.run(.3); s.setValue("mx/1/vol", .3f); st.card.run(.1);
    CHECK(std::any_of(s.p().clips.begin(), s.p().clips.end(), [](const tk::PClip& c) { return c.track < 0; }));   // the helper is there while it runs
    REQUIRE(s.saveFile(b)); CHECK(text(a) == text(b));
    for (const auto& c : tk::Project::loadFile(ui::utf8(b.getFullPathName()))->clips) CHECK(c.track >= 0);
    s.edit("t", ui::Playlist, [](tk::Project& p) { p.title = "mitten drin"; });   // an edit during the take: its undo step must be clean too
    st.card.finish(); s.undo(); s.undo(); CHECK(s.p() == *before);
    a.deleteFile(); b.deleteFile();
}

TEST_CASE("recorder: what was on the disk when the program died comes back") {
    Studio st; auto& s = st.s; const std::vector<double> at { 96, 384 }; clicks(s, at);
    const auto want = peaks(render(s.p()).l); const auto project = s.project();
    REQUIRE(st.rec->start()); st.card.until(600);
    juce::Thread::sleep(200);                                     // the writer has caught up
    const auto crash = juce::File::createTempFile("tkcrash"); crash.createDirectory();
    for (auto& f : st.dir.findChildFiles(juce::File::findFiles, false)) REQUIRE(f.copyFileTo(crash.getChildFile(f.getFileName())));
    st.card.finish(); s.undo(); REQUIRE(s.p() == *project);
    {
        Recorder next(s, [&] { return &st.card; }, crash); const auto found = next.recoverable(); REQUIRE(found.size() == 1);
        REQUIRE(next.recover(found[0]));
        const auto takes = recorded(s); REQUIRE(takes.size() == 1); CHECK(takes[0].d > 590);
        int n; CHECK(worst(want, playTake(s, takes[0].uid), n) <= 1); CHECK(n == 2); MESSAGE("recovered " << takes[0].d << " of 600 ticks");
    }
    crash.deleteRecursively();
}

TEST_CASE("recorder: metronome to the sample, count-in, never in an export") {
    Studio st; auto& s = st.s; st.card.signal = [](int64_t) { return 0.f; }; st.rec->opt.audio = false; st.rec->opt.automation = true;
    s.ui.metronome = true; s.uiChanged(); st.card.run(.1);
    st.card.keep = true; s.play(); const int64_t start = st.card.frame; st.card.run(1.5); st.card.keep = false; s.stop(); st.card.run(.1);
    const int mix = (int)st.rec->mixLatency(); const double beat = kSr * 60 / s.p().tempo;
    int bad = 0, n = 0; for (int k = 0; k < 3; k++) { const size_t at = (size_t)((int)std::llround(k * beat) + mix); size_t i = k ? at - 200 : 0; while (i < st.card.out.size() && std::abs(st.card.out[i]) < .05f) i++; bad = std::max(bad, std::abs((int)i - (int)at)); n++; }
    MESSAGE("metronome: " << n << " clicks, worst offset " << bad << " samples (click delayed with the music by " << mix << ")"); CHECK(bad <= 1); juce::ignoreUnused(start);
    for (float v : render(s.p()).l) REQUIRE(v == 0);
    // count-in of one bar: the song starts after it, clicks count it
    s.ui.metronome = false; s.uiChanged(); st.rec->opt.countIn = 1; s.seek(0); st.card.run(.1); st.card.out.clear(); st.card.keep = true;
    const int64_t pressed = st.card.frame; REQUIRE(st.rec->start()); CHECK(st.rec->state() == Recorder::State::CountIn); CHECK_FALSE(s.playing());
    while (!s.playing() && st.card.frame < pressed + 400000) st.card.step();
    const double waited = (double)(st.card.frame - pressed) / kSr, barSec = 4 * 60 / s.p().tempo;
    MESSAGE("count-in of " << barSec << " s: transport started after " << waited << " s");
    CHECK(std::abs(waited - barSec) < .02); CHECK(peaks(st.card.out, .1f).size() >= 4); st.card.run(.3); st.card.finish();
}

TEST_CASE("recorder: the count-in ends to the sample, with the downbeat, and the stop button cancels it") {
    Studio st; auto& s = st.s; st.card.signal = [](int64_t) { return 0.f; }; st.rec->opt.audio = false; st.rec->opt.automation = true; st.rec->opt.countIn = 1;
    clicks(s, { 0 }); s.seek(0); st.card.run(.2);
    const double len = std::llround(4 * 60 / s.p().tempo * kSr); const int mix = (int)st.rec->mixLatency();
    auto record = [&] { st.card.out.clear(); st.card.keep = true; REQUIRE(st.rec->start()); st.card.run(2.5); st.card.keep = false; st.card.finish(); s.stop(); s.seek(0); st.card.run(1.0); };
    auto firstAfter = [&](int from) { int i = from; while (i < (int)st.card.out.size() && std::abs(st.card.out[(size_t)i]) < .02f) i++; return i; };
    for (int block : { 128, 512, 700 }) {
        st.card.block = block; record(); const int want = (int)len + 100 + mix, got = firstAfter((int)len - 2000);
        MESSAGE("block " << block << ": the first sound of the song " << got - want << " samples off"); CHECK(std::abs(got - want) <= 1);
    }
    // metronome: it goes on with the downbeat
    s.edit("leer", ui::Whole, [](tk::Project& p) { p.clips.clear(); }); s.ui.metronome = true; s.uiChanged(); st.card.run(.2); record();
    CHECK(std::abs(firstAfter((int)len - 2000) - ((int)len + mix)) <= 2);
    s.ui.metronome = false; s.uiChanged(); st.card.run(.2);
    // cancelled while counting
    const auto clips = s.p().clips.size(); s.seek(96); st.card.run(.1);
    REQUIRE(st.rec->start()); st.card.run(.3); st.rec->stop(); st.card.run(3); CHECK_FALSE(st.rec->active()); CHECK_FALSE(s.playing()); CHECK(s.p().clips.size() == clips); CHECK(s.tick() == doctest::Approx(96));
    REQUIRE(st.rec->start()); st.card.run(.3); s.stop(); st.card.run(4); CHECK_FALSE(st.rec->active()); CHECK_FALSE(s.playing()); CHECK(s.p().clips.size() == clips);
}

TEST_CASE("recorder: resampling master or one insert, and rendering a clip") {
    Studio st; auto& s = st.s; clicks(s, { 96, 384 });
    const auto want = peaks(render(s.p()).l);
    for (int insert : { 0, 1 }) {
        REQUIRE(ui::runBounce(s, ui::resampleJob(s, insert))); auto takes = recorded(s); REQUIRE(takes.size() == 1); CHECK(takes[0].mute);
        int n; CHECK(worst(want, playTake(s, takes[0].uid), n) <= 1); CHECK(n == 2); CHECK(s.undoLabel() == "Resampling"); s.undo(); CHECK(recorded(s).empty());
    }
    const int64_t uid = s.p().clips[1].uid;
    s.edit("t", ui::Playlist, [](tk::Project& p) { auto& c = p.clips[1]; c.d = 96; tk::ops::setEnv(c, "gain", { { 0, .8333f, 0, false, false }, { 96, .8333f, 0, false, false } }); c.pitch = 0; });
    const auto before = peaks(render(s.p()).l);
    REQUIRE(ui::runBounce(s, ui::clipJob(s, uid)));
    const auto* c = s.clip(uid); REQUIRE(c); CHECK(c->sample != "imp"); CHECK(c->env.empty()); CHECK(c->t == 384); CHECK(c->d == 96); CHECK(c->warp);
    const auto after = peaks(render(s.p()).l); REQUIRE(after.size() == before.size()); for (size_t i = 0; i < after.size(); i++) CHECK(std::abs(after[i] - before[i]) <= 1);
    CHECK(s.undoLabel() == "Clip rendern");
}

TEST_CASE("recorder: toolbar, menu, key R, growing clip (screenshots)") {
    Rig r("nachtfahrt"); Card card(r.s); ui::MainView v(r.s); v.setSize(1440, 860); Driver d(v);
    v.recorder().setSource([&] { return &card; }); card.attach(v.recorder()); v.recorder().poll();
    card.signal = [](int64_t f) { const double t = (double)f / kSr; return (float)(std::sin(t * 2 * 3.14159265 * 220) * (.15 + .75 * std::pow(std::max(0.0, std::sin(t * 7)), 3))); };
    r.s.setSong(true); r.s.edit("t", ui::Playlist, [](tk::Project& p) { p.loopOn = false; }); card.run(.1);
    v.recorder().opt.notes = false; v.open("playlist");
    REQUIRE(v.keyPressed(juce::KeyPress('r'))); CHECK(v.recorder().active()); CHECK(r.s.locked);
    for (int i = 0; i < 700; i++) { card.step(); if (i % 40 == 0) v.frame(); }
    r.s.setValue("mx/1/vol", .4f); card.step(); v.frame(); d.pump(20); v.frame();
    CHECK(v.recorder().elapsed() > 3); CHECK_FALSE(v.recorder().live().wave.empty()); d.shot("rec-running");
    v.setSize(960, 600); v.frame(); d.shot("rec-small"); v.setSize(1440, 860);
    v.keyPressed(juce::KeyPress('r')); for (int i = 0; i < 2000 && v.recorder().active(); i++) card.step(); v.frame(); d.pump(20);
    CHECK_FALSE(v.recorder().active()); CHECK(r.s.undoLabel() == "Aufnahme"); d.shot("rec-done");
    v.addToDesktop(0); v.recordMenu(&v); d.pump(100);
    juce::PopupMenu::dismissAllActiveMenus(); d.pump(50);
    // typing keyboard: the other keys still play, R records
    v.recorder().setSource([]() -> ui::InputSource* { return nullptr; }); v.recorder().poll();
}
