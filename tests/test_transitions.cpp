// Mixing songs into each other: structure of what is written, the way back, and the rendered sound.
#include "doctest.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <algorithm>
#include "tk/engine.h"
#include "tk/ops.h"
#include "tk/transitions.h"
using namespace tk;

namespace {
constexpr double kSr = 44100, kPi_ = 3.14159265358979323846;
constexpr int kBar = 4 * kPPQ;

struct SongSpec { double bpm = 128; int beats = 192, root = 9; bool minor = true; double kick = 52, bass = 82; bool click = true, drums = true; };
/** kick and click on every beat (the click is the beat marker the tests look for), a bass note after each kick, a quiet chord */
SamplePtr makeSong(const SongSpec& g) {
    auto s = std::make_shared<Sample>(); const double spb = 60 / g.bpm * kSr; const int n = (int)std::ceil(g.beats * spb);
    s->sampleRate = kSr; s->ch[0].assign((size_t)n, 0.f);
    unsigned rnd = 12345;
    const double f0 = 220 * std::pow(2.0, ((g.root + 3) % 12) / 12.0);
    for (int i = 0; i < n; i++) {
        const double beat = i / spb, in = (beat - std::floor(beat)) * spb / kSr, t = i / kSr;
        double v = 0;
        if (g.drums) v += .35 * std::sin(2 * kPi_ * g.kick * in) * std::exp(-in / .06) * (std::min)(1.0, in / .002);
        const double b = beat - std::floor(beat);
        if (b > .45 && b < .95) v += .22 * std::sin(2 * kPi_ * g.bass * t) * (std::min)({ 1.0, (b - .45) * 20, (.95 - b) * 20 });
        for (const double r : { 1.0, 1.189207, 1.498307 }) v += .05 * std::sin(2 * kPi_ * f0 * r * t);
        rnd = rnd * 1664525u + 1013904223u;
        if (g.click && in < .003) v += .45 * ((rnd >> 16 & 1) ? 1 : -1) * (in < 2 / kSr ? 1.0 : std::exp(-in / .0015));
        s->ch[0][(size_t)i] = (float)v;
    }
    return s;
}
PSong grid(const SongSpec& g) {
    PSong s; s.bpm = g.bpm; s.first = 0; s.root = g.root; s.minor = g.minor;
    s.sections = { { 0, "Intro" }, { 32, "Drop" }, { (double)g.beats - 64, "Outro" } };
    return s;
}
int64_t put(Project& p, const std::string& id, const SamplePtr& smp, const PSong* g, int track, double t, double seconds = 0) {
    p.samples[id] = smp; if (g) p.songs[id] = *g;
    PClip c {}; c.type = PClip::Audio; c.track = track; c.ref = -1; c.sample = id; c.t = t; c.gain = 1; c.rate = 1; c.insert = 1; c.uid = newUid();
    c.d = (seconds > 0 ? seconds : smp->seconds()) * p.tempo * kPPQ / 60;
    p.clips.push_back(c); return c.uid;
}
struct Pair { Project p; int64_t a, b; };
const SongSpec kA {}, kB { 134, 192, 4, true, 63, 98 };
Pair make(const SongSpec& sa = kA, const SongSpec& sb = kB, double bStart = 40 * kBar, int bTrack = 1) {
    Pair x { *Project::empty(), 0, 0 }; x.p.tempo = 128;
    const auto ga = grid(sa), gb = grid(sb);
    x.a = put(x.p, "a", makeSong(sa), &ga, 0, 0); x.b = put(x.p, "b", makeSong(sb), &gb, bTrack, bStart);
    return x;
}
const PClip& get(const Project& p, int64_t id) { for (auto& c : p.clips) if (c.uid == id) return c; FAIL("clip gone"); return p.clips[0]; }
/** the same content: ids that are new by nature (uids, the transition's key) taken out */
Project canon(Project p) {
    for (auto& c : p.clips) { c.uid = 0; for (auto& e : c.env) if (e.param.rfind("tx:", 0) == 0) e.param = "tx:" + e.param.substr(e.param.size() - 1); }
    for (auto& a : p.autos) if (a.id.rfind("tx-", 0) == 0) a.id = "tx";
    return p;
}
/** "" if both sound the same: clips in any order, curves and lengths to a hundredth of a tick; extra records of clips that only followed are ignored */
std::string same(const Project& x, const Project& y) {
    auto text = [](const Project& p) {
        char b[256]; std::vector<std::string> lines;
        for (const auto& c : p.clips) {
            std::snprintf(b, sizeof b, "%s ty%d tr%d t%.2f d%.2f off%.2f r%.4f fi%.2f fo%.2f fs%d m%d w%d st%d rv%d kp%d pi%.3f", c.sample.c_str(), (int)c.type, c.track, c.t + 0.0, c.d, c.off + 0.0, c.rate, c.fadeIn, c.fadeOut, c.fadeShape, c.mute, c.warp, c.stretch, c.reverse, c.keepPitch, c.pitch);
            std::string l = b; std::vector<std::string> es;
            for (const auto& e : c.env) { if (e.param.rfind("tx:", 0) == 0) continue; std::string q = " " + e.param; for (const auto& pt : e.pts) { std::snprintf(b, sizeof b, " %.2f:%.3f", pt.t + 0.0, pt.v); q += b; } es.push_back(q); }
            std::sort(es.begin(), es.end()); for (const auto& e : es) l += e; lines.push_back(l);
        }
        std::sort(lines.begin(), lines.end());
        std::snprintf(b, sizeof b, "tempo %.4f tracks %zu autos %zu songs %zu markers %zu\n", p.tempo, p.tracks.size(), p.autos.size(), p.songs.size(), p.markers.size());
        std::string o = b; for (const auto& l : lines) o += l + "\n"; return o;
    };
    const auto a = text(x), b = text(y); if (a == b) return "";
    size_t i = 0; while (i < a.size() && i < b.size() && a[i] == b[i]) i++;
    const size_t from = i > 90 ? i - 90 : 0; return "got ..." + a.substr(from, 180) + " | want ..." + b.substr(from, 180);
}
void tidy(const Project& p) {
    for (size_t i = 0; i < p.clips.size(); i++) {
        const auto& c = p.clips[i];
        CHECK(c.d >= 1); CHECK(c.t >= 0); CHECK(c.track < (int)p.tracks.size()); CHECK(c.env.size() <= 32);
        for (size_t k = i + 1; k < p.clips.size(); k++) { const auto& o = p.clips[k]; if (o.track == c.track) CHECK((o.t >= c.t + c.d - .01 || o.t + o.d <= c.t + .01)); }
    }
}
Audio render(const Project& p, double from, double to, int64_t only = 0) {
    Project q = p;
    if (only) for (auto& c : q.clips) if (c.type == PClip::Audio && c.uid != only) c.mute = true;
    RenderOptions o; o.from = from; o.to = to; o.tail = 0; o.workers = 0;
    return renderOffline(std::make_shared<Project>(q), o);
}
double rms(const std::vector<float>& v, size_t a, size_t b) { double s = 0; b = (std::min)(b, v.size()); for (size_t i = a; i < b; i++) s += (double)v[i] * v[i]; return std::sqrt(s / (double)(std::max<size_t>)(1, b - a)); }
double db(double x) { return 20 * std::log10((std::max)(x, 1e-9)); }
std::vector<float> lows(const std::vector<float>& v) {       // 4th order low-pass at 130 Hz
    std::vector<float> o = v;
    for (int pass = 0; pass < 2; pass++) { Svf f; f.set(Svf::LP, 130, -3, 0, kSr); for (auto& x : o) x = f.tick(x, 0); }
    return o;
}
std::vector<double> onsets(const std::vector<float>& v) {
    std::vector<double> o; size_t dead = 0;
    for (size_t i = 1; i < v.size(); i++) if (i >= dead && std::abs(v[i] - v[i - 1]) > .12f) { o.push_back((double)i / kSr); dead = i + (size_t)(.2 * kSr); }
    return o;
}
/** overlap of the pair in project ticks, from where b starts to where a ends */
struct Range { double s, e; };
Range overlap(const Pair& x) { return { get(x.p, x.b).t, get(x.p, x.a).t + get(x.p, x.a).d }; }
}

TEST_CASE("transitions: match reads tempo and key") {
    PSong a, b; a.bpm = 128; a.root = 9; a.minor = true; b.bpm = 134; b.root = 4; b.minor = true;
    auto m = mix::match(a, b); CHECK(m.beatRate == 1); CHECK(m.tempoFactor == doctest::Approx(128.0 / 134)); CHECK(m.semitones == 0); CHECK(m.text == "128 auf 134 BPM, Tonarten passen (8A, 9A)");
    b.root = 0; b.minor = false; CHECK(mix::match(a, b).semitones == 0);                       // relative
    b.root = 11; b.minor = true; CHECK(mix::match(a, b).semitones == 0);                       // +2 on the wheel: energy boost
    b.root = 10; b.minor = true; m = mix::match(a, b); CHECK(std::abs(m.semitones) == 1); MESSAGE(m.text);
    b.bpm = 64; CHECK(mix::match(a, b).beatRate == .5); CHECK(mix::match(a, b).tempoFactor == doctest::Approx(1));
    b.bpm = 256; CHECK(mix::match(a, b).beatRate == 2);
    for (double bpm = 40; bpm <= 300; bpm += 7) { b.bpm = bpm; const auto f = mix::match(a, b).tempoFactor; CHECK(f >= .5); CHECK(f <= 2); }
    b.bpm = 0; b.root = -1; m = mix::match(a, b); CHECK(m.tempoFactor == 1); CHECK(m.score < .5f); MESSAGE(m.text);
}

TEST_CASE("transitions: in and out points") {
    const auto s = grid(kA);
    const auto o = mix::outPoints(s, 32); REQUIRE(!o.empty()); CHECK(o.front() == 128);
    const auto i = mix::inPoints(s, 32); REQUIRE(!i.empty()); CHECK(i.front() == 0);
    CHECK(mix::outPoints(PSong {}, 32).empty());
}

TEST_CASE("transitions: beatSync puts bar lines on bar lines, pickup and offset kept") {
    Project p = *Project::empty(); p.tempo = 128;
    SongSpec g { 120 }; auto s = grid(g); s.first = .31;
    const auto id = put(p, "a", makeSong(g), &s, 0, 3 * kBar + 50);
    p.clips[0].off = 40;                                                   // trimmed by hand
    const double heard = clipSource(p, p.clips[0], 0), before = p.clips[0].t;
    REQUIRE(mix::beatSync(p, id));
    const auto& c = get(p, id);
    CHECK(c.warp); CHECK(std::abs(c.t - before) <= kBar / 2.0);
    CHECK(clipSource(p, c, 0) == doctest::Approx(heard).epsilon(1e-6));
    CHECK(std::remainder(c.t - (beatAt(s, clipSource(p, c, 0))) * kPPQ, (double)kBar) == doctest::Approx(0).epsilon(1e-6));
    const double t = c.t; REQUIRE(mix::beatSync(p, id)); CHECK(get(p, id).t == doctest::Approx(t));
    const auto plain = put(p, "n", makeSong(g), nullptr, 1, 0); CHECK_FALSE(mix::beatSync(p, plain));
}

TEST_CASE("transitions: tempoRamp is one smooth automation and leaves the rest alone") {
    Project p = *Project::empty(); p.tempo = 120;
    mix::tempoRamp(p, 8 * kBar, 16 * kBar, 128, 134);
    CHECK(p.tempo == 128); CHECK(tempoAt(p, 0) == 128); CHECK(tempoAt(p, 16 * kBar) == 134); CHECK(tempoAt(p, 100 * kBar) == 134);
    double last = 128; for (double t = 8 * kBar; t <= 16 * kBar; t += 6) { const double v = tempoAt(p, t); CHECK(v >= last - 1e-9); CHECK(v - last < .1); last = v; }
    mix::tempoRamp(p, 20 * kBar, 24 * kBar, 134, 100);
    CHECK(tempoAt(p, 12 * kBar) > 128); CHECK(tempoAt(p, 18 * kBar) == 134); CHECK(tempoAt(p, 30 * kBar) == 100);
    mix::tempoRamp(p, 10 * kBar, 14 * kBar, tempoAt(p, 10 * kBar), 140);                  // into the first one
    CHECK(tempoAt(p, 14 * kBar) == 140); CHECK(tempoAt(p, 18 * kBar) == doctest::Approx(134).epsilon(.001)); CHECK(tempoAt(p, 30 * kBar) == 100);
}

TEST_CASE("transitions: every kind writes tidy clips, and another run replaces it completely") {
    const Pair base = make();
    for (int k = 0; k < mix::Spec::count; k++) {
        INFO(mix::kindName((mix::Spec::Kind)k));
        CHECK(std::string(mix::kindHint((mix::Spec::Kind)k)).size() > 20);
        mix::Spec sp; sp.kind = (mix::Spec::Kind)k;
        Pair x = base; const auto made = mix::transition(x.p, x.a, x.b, sp);
        CHECK(made.size() >= 2); tidy(x.p);
        const auto r = overlap(x); const bool over = k <= mix::Spec::Filter;
        if (over) CHECK(r.e - r.s == doctest::Approx(8 * kBar));
        CHECK(std::remainder(get(x.p, x.b).t, (double)kBar) == doctest::Approx(0));
        for (int other = 0; other < mix::Spec::count; other++) {
            INFO("then " << mix::kindName((mix::Spec::Kind)other));
            mix::Spec n; n.kind = (mix::Spec::Kind)other;
            Pair again = x; mix::transition(again.p, again.a, again.b, n);
            Pair fresh = base; mix::transition(fresh.p, fresh.a, fresh.b, n);
            fresh.p.tracks.resize((std::max)(fresh.p.tracks.size(), again.p.tracks.size()), { false, false }); again.p.tracks.resize(fresh.p.tracks.size(), { false, false });
            CHECK((canon(again.p) == canon(fresh.p)));
        }
    }
}

TEST_CASE("transitions: curves the user drew survive, and saving keeps the way back") {
    Pair x = make(); const Pair base = x;
    PClip* a = nullptr; for (auto& c : x.p.clips) if (c.uid == x.a) a = &c;
    ops::setEnv(*a, "eqL", { { 0, .5f, 0, false, false }, { 4 * kBar, .77f, 0, false, false }, { 8 * kBar, .77f, 0, false, false } });
    ops::setEnv(*a, "pan", { { 0, .2f, 0, false, false }, { kBar, .8f, 0, false, false } });
    const Project drawn = x.p;
    mix::Spec sp; sp.kind = mix::Spec::BassSwap; mix::transition(x.p, x.a, x.b, sp);
    for (const double t : { 0.0, 2.0 * kBar, 4.0 * kBar, 8.0 * kBar, 20.0 * kBar }) CHECK(envReal(get(x.p, x.a), "eqL", t) == doctest::Approx(envReal(get(drawn, x.a), "eqL", t)).epsilon(1e-4));
    CHECK(*clipEnv(get(x.p, x.a), "pan") == *clipEnv(get(drawn, x.a), "pan"));

    // through the file and back: the records survive, so another kind still replaces the first
    const auto loaded = Project::load(x.p.save());
    Project q = *loaded; int64_t na = 0, nb = 0; for (auto& c : q.clips) if (c.type == PClip::Audio) { if (c.sample == "a") na = c.uid; if (c.sample == "b") nb = c.uid; }
    mix::Spec cut; cut.kind = mix::Spec::Cut; mix::transition(q, na, nb, cut);
    CHECK(q.clips.size() == drawn.clips.size() + 1);                                        // the tempo automation
    for (auto& c : q.clips) if (c.uid == na) { for (const double t : { 0.0, 4.0 * kBar, 20.0 * kBar }) CHECK(envReal(c, "eqL", t) == doctest::Approx(envReal(get(drawn, x.a), "eqL", t)).epsilon(1e-4)); CHECK(c.env.size() == 3); }
}

TEST_CASE("transitions: exit and entry are taken as given, clamped, and never creep") {
    const Pair base = make();
    const PSong sa = base.p.songs.at("a"), sb = base.p.songs.at("b");
    auto heardA = [&](const Pair& x, double tick) { const auto& c = get(x.p, x.a); return beatAt(sa, clipSource(x.p, c, tick - c.t)); };
    auto entryOf = [&](const Pair& x) { const auto& c = get(x.p, x.b); return beatAt(sb, clipSource(x.p, c, 0)); };
    for (int k = 0; k < mix::Spec::count; k++) {
        INFO(mix::kindName((mix::Spec::Kind)k));
        const bool over = k <= mix::Spec::Filter;
        mix::Spec sp; sp.kind = (mix::Spec::Kind)k;
        sp.exit = 101; sp.entry = 17;
        Pair x = base; mix::transition(x.p, x.a, x.b, sp); tidy(x.p);
        CHECK(entryOf(x) == doctest::Approx(17));
        if (over) { CHECK(heardA(x, get(x.p, x.b).t) == doctest::Approx(101)); CHECK(std::fmod(get(x.p, x.b).t, (double)kPPQ) == doctest::Approx(0)); }
        else if (k == mix::Spec::Cut || k == mix::Spec::EchoOut) { CHECK(get(x.p, x.b).t == doctest::Approx(101 * kPPQ)); CHECK(get(x.p, x.a).d == doctest::Approx(101 * kPPQ)); }
        else CHECK(get(x.p, x.b).t == doctest::Approx(101 * kPPQ));

        mix::Spec only = sp; only.entry = -1e9;
        x = base; mix::transition(x.p, x.a, x.b, only); tidy(x.p);
        CHECK(get(x.p, x.b).t == doctest::Approx(101 * kPPQ));
        only = sp; only.exit = -1e9;
        x = base; mix::transition(x.p, x.a, x.b, only); tidy(x.p); CHECK(entryOf(x) == doctest::Approx(17));

        // a fraction of a beat: b moves by less than half a beat, beats stay on beats
        mix::Spec odd = sp; odd.exit = 101.3; odd.entry = 16.6;
        x = base; mix::transition(x.p, x.a, x.b, odd); tidy(x.p);
        { const auto& b = get(x.p, x.b); CHECK(entryOf(x) == doctest::Approx(16.6)); CHECK(std::abs(b.t - 101.3 * kPPQ) <= kPPQ / 2.0 + .01);
          CHECK(std::remainder(b.t + (17 - 16.6) * kPPQ, (double)kPPQ) == doctest::Approx(0).epsilon(1e-6)); }

        for (const double v : { -500.0, 1e6 }) {
            mix::Spec far = sp; far.exit = v; far.entry = v;
            x = base; CHECK(mix::transition(x.p, x.a, x.b, far).size() >= 2); tidy(x.p);
            CHECK(entryOf(x) >= -.01); CHECK(entryOf(x) <= 192);
        }

        Pair once = base; mix::transition(once.p, once.a, once.b, sp);
        Pair many = base;
        for (int i = 0; i < 50; i++) { mix::Spec m = sp; m.exit = 20 + i * 3.37; m.entry = (i * 11) % 90 + .25 * (i % 3); mix::transition(many.p, many.a, many.b, m); }
        mix::transition(many.p, many.a, many.b, sp);
        once.p.tracks.resize((std::max)(once.p.tracks.size(), many.p.tracks.size()), { false, false }); many.p.tracks.resize(once.p.tracks.size(), { false, false });
        CHECK((canon(once.p) == canon(many.p)));
    }
}

TEST_CASE("transitions: fast enough to drag") {
    Pair x = make();
    for (int i = 0; i < 100; i++) put(x.p, "other", x.p.samples["a"], &x.p.songs["a"], 4 + i % 20, (100 + 9.0 * i) * kBar);
    mix::tempoRamp(x.p, 1000 * kBar, 1010 * kBar, 128, 130);                   // a tempo change half an hour in
    for (int k = 0; k < mix::Spec::count; k++) {
        mix::Spec sp; sp.kind = (mix::Spec::Kind)k; sp.exit = 96; sp.entry = 0;
        mix::transition(x.p, x.a, x.b, sp);
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 40; i++) { sp.exit = 64 + i; mix::transition(x.p, x.a, x.b, sp); }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 40;
        std::printf("  %-14s %.2f ms per call\n", mix::kindName(sp.kind), ms);
        CHECK(ms < 5);
    }
}

TEST_CASE("transitions: stems, same track, short songs, no grid") {
    {   // two stems per song, b on a's track
        Project p = *Project::empty(); p.tempo = 128;
        const auto ga = grid(kA), gb = grid(kB);
        const auto a1 = put(p, "a1", makeSong(kA), &ga, 0, 0); const auto a2 = put(p, "a2", makeSong(kA), nullptr, 1, 0);
        const auto b1 = put(p, "b1", makeSong(kB), &gb, 0, 90.0 * kBar); const auto b2 = put(p, "b2", makeSong(kB), nullptr, 1, 90.0 * kBar);
        for (auto& c : p.clips) c.group = c.sample[0] == 'a' ? "A" : "B";
        mix::Spec sp; sp.kind = mix::Spec::BassSwap; CHECK(mix::transition(p, a1, b1, sp).size() >= 4); tidy(p);
        CHECK(get(p, a1).d == get(p, a2).d); CHECK(get(p, b1).t == get(p, b2).t); CHECK(get(p, b2).warp);
        CHECK(*clipEnv(get(p, a1), "eqL") == *clipEnv(get(p, a2), "eqL")); CHECK(get(p, b2).fadeIn == get(p, b1).fadeIn);
        sp.kind = mix::Spec::EchoOut; mix::transition(p, a1, b2, sp); tidy(p);
        CHECK(p.clips.size() == 4 + 16 + 1);                                                // echoes of both stems, tempo
        CHECK(mix::transition(p, a1, a2, sp).empty());
    }
    for (const int beats : { 4, 8, 16 }) for (int k = 0; k < mix::Spec::count; k++) {
        INFO(beats << " beats, " << mix::kindName((mix::Spec::Kind)k));
        SongSpec s1; s1.beats = beats; SongSpec s2 = kB; s2.beats = beats;
        Pair x = make(s1, s2, 0, 0); mix::Spec sp; sp.kind = (mix::Spec::Kind)k;
        CHECK(!mix::transition(x.p, x.a, x.b, sp).empty()); tidy(x.p);
        CHECK(!mix::transition(x.p, x.a, x.b, sp).empty()); tidy(x.p);
    }
    for (int k = 0; k < mix::Spec::count; k++) {
        INFO("no grid, " << mix::kindName((mix::Spec::Kind)k));
        Pair x = make(); x.p.songs.erase("b"); const Pair base = x;
        mix::Spec sp; sp.kind = (mix::Spec::Kind)k;
        CHECK(!mix::transition(x.p, x.a, x.b, sp).empty()); tidy(x.p);
        CHECK(x.p.autos.empty()); CHECK(x.p.tempo == 128); CHECK_FALSE(get(x.p, x.b).warp);
        CHECK(std::remainder(get(x.p, x.b).t, (double)kBar) == doctest::Approx(0));
    }
}

TEST_CASE("transitions: chain of three songs, the first one can still be redone") {
    Pair x = make(); const auto gc = grid(kA); const auto c = put(x.p, "c", makeSong(kA), &gc, 2, 200.0 * kBar);
    mix::Spec sp; mix::transition(x.p, x.a, x.b, sp); mix::transition(x.p, x.b, c, sp); tidy(x.p);
    const double endB = get(x.p, x.b).t + get(x.p, x.b).d;
    sp.kind = mix::Spec::Filter; mix::transition(x.p, x.a, x.b, sp);
    CHECK(get(x.p, x.b).t + get(x.p, x.b).d == doctest::Approx(endB));                      // its end belongs to the second one
    CHECK(clipEnv(get(x.p, x.b), "filter") != nullptr);
}

TEST_CASE("transitions: rendered sound of Blend and BassSwap with a ramp from 128 to 134") {
    for (const auto kind : { mix::Spec::Blend, mix::Spec::BassSwap }) {
        INFO(mix::kindName(kind));
        Pair x = make(); mix::Spec sp; sp.kind = kind; mix::transition(x.p, x.a, x.b, sp);
        const auto r = overlap(x); const double from = r.s - 2 * kBar, to = r.e + 2 * kBar;
        CHECK(tempoAt(x.p, r.s) == 128); CHECK(tempoAt(x.p, r.e) == 134);
        const auto all = render(x.p, from, to), a = render(x.p, from, to, x.a), b = render(x.p, from, to, x.b);
        const auto la = lows(a.l), lb = lows(b.l), lm = lows(all.l);
        auto at = [&](double tick) { return (size_t)std::llround((std::max)(0.0, songSeconds(x.p, from, tick)) * kSr); };
        const double loudA = db(rms(a.l, at(from), at(r.s))), loudB = db(rms(b.l, at(r.e), at(to)));
        const double bassA = db(rms(la, at(from), at(r.s))), bassB = db(rms(lb, at(r.e), at(to))), bassRef = (std::max)(bassA, bassB);
        double worst = 0, bassMax = -99, both = -99;
        const int bars = (int)std::lround((r.e - r.s) / kBar);
        for (int i = 0; i < bars; i++) {
            const double t = r.s + i * kBar, ref = loudA + (loudB - loudA) * (i + .5) / bars, got = db(rms(all.l, at(t), at(t + kBar)));
            worst = (std::max)(worst, std::abs(got - ref));
            bassMax = (std::max)(bassMax, db(rms(lm, at(t), at(t + kBar))) - bassRef);
        }
        for (double t = r.s; t < r.e - 1; t += kPPQ) both = (std::max)(both, (std::min)(db(rms(la, at(t), at(t + kPPQ))), db(rms(lb, at(t), at(t + kPPQ)))) - bassRef);
        std::printf("  %s: loudness %.2f/%.2f dB, worst bar off by %.2f dB, bass at most %+.2f dB, weaker bass at most %.1f dB\n", mix::kindName(kind), loudA, loudB, worst, bassMax, both);
        CHECK(worst < 1.5); CHECK(bassMax < 1.5);
        if (kind == mix::Spec::BassSwap) CHECK(both < -18);

        // every beat of each song, alone, where the project's beat is
        double worstA = 0, worstB = 0, apart = 0; int counted = 0;
        const auto oa = onsets(a.l), ob = onsets(b.l);
        auto nearest = [](const std::vector<double>& v, double t) { double best = 1e9; for (const double o : v) if (std::abs(o - t) < std::abs(best)) best = o - t; return best; };
        for (double t = r.s + kBar; t < r.e - kBar - 1; t += kPPQ) {          // the faded ends are below the detector
            const double want = songSeconds(x.p, from, t), da = nearest(oa, want), db_ = nearest(ob, want);
            if (std::abs(da) < .1) worstA = (std::max)(worstA, std::abs(da));
            if (std::abs(db_) < .1) worstB = (std::max)(worstB, std::abs(db_));
            if (std::abs(da) < .1 && std::abs(db_) < .1) { apart = (std::max)(apart, std::abs(da - db_)); counted++; }
        }
        std::printf("  beats: %d compared, a off %.2f ms, b off %.2f ms, apart %.2f ms\n", counted, worstA * 1000, worstB * 1000, apart * 1000);
        CHECK(counted >= 12); CHECK(apart < .005); CHECK(worstA < .005); CHECK(worstB < .005);
    }
}

TEST_CASE("transitions: no clicks in any kind") {
    SongSpec s1; s1.click = false; s1.drums = false; SongSpec s2 = kB; s2.click = false; s2.drums = false;
    const Pair base = make(s1, s2);
    auto jump = [](const std::vector<float>& v) { double m = 0; for (size_t i = 2; i < v.size(); i++) m = (std::max)(m, (double)std::abs(v[i] - 2 * v[i - 1] + v[i - 2])); return m; };
    const double own = jump(render(base.p, 0, 8 * kBar).l);
    for (int k = 0; k < mix::Spec::count; k++) {
        Pair x = base; mix::Spec sp; sp.kind = (mix::Spec::Kind)k; mix::transition(x.p, x.a, x.b, sp);
        const double e = get(x.p, x.a).t + get(x.p, x.a).d;
        const double s = k <= mix::Spec::Filter ? get(x.p, x.b).t : e - 4 * kBar;
        const auto y = render(x.p, s - kBar, (std::max)(e, get(x.p, x.b).t) + 3 * kBar);
        const double j = jump(y.l); double peak = 0; for (const float v : y.l) peak = (std::max)(peak, (double)std::abs(v));
        std::printf("  %-14s sharpest corner %.4f (songs alone %.4f), peak %.2f\n", mix::kindName(sp.kind), j, own, peak);
        INFO(mix::kindName(sp.kind)); CHECK(j < 4 * own);
    }
}

TEST_CASE("transitions: matchKey transposes the incoming song and glides back") {
    SongSpec sb = kB; sb.root = 10;                                                        // Bb minor over A minor
    Pair x = make(kA, sb); mix::Spec sp; sp.matchKey = true; mix::transition(x.p, x.a, x.b, sp);
    const int st = mix::match(x.p.songs["a"], x.p.songs["b"]).semitones; REQUIRE(st != 0);
    const auto& b = get(x.p, x.b);
    CHECK(envReal(b, "pitch", 0) == doctest::Approx(st)); CHECK(envReal(b, "pitch", 8 * kBar) == doctest::Approx(st)); CHECK(envReal(b, "pitch", 12 * kBar) == doctest::Approx(0).epsilon(1e-4));
}

TEST_CASE("transitions: two of the demo songs") {
    auto load = [](const char* name, double& bpm) {
        bpm = Project::loadFile(assetsDir() + "/demos/" + name + ".json")->tempo;
        const Audio w = readWav(assetsDir() + "/../reference/demos/" + name + ".wav");
        auto s = std::make_shared<Sample>(); s->sampleRate = w.sampleRate; s->ch[0] = w.l; s->ch[1] = w.r; return SamplePtr(s);
    };
    double ta = 0, tb = 0; const auto wa = load("nachtfahrt", ta), wb = load("hinterhof", tb);
    for (const auto kind : { mix::Spec::Blend, mix::Spec::BassSwap }) {
        Pair x { *Project::empty(), 0, 0 }; x.p.tempo = ta;
        PSong ga, gb; ga.bpm = ta; gb.bpm = tb;
        x.a = put(x.p, "a", wa, &ga, 0, 0); x.b = put(x.p, "b", wb, &gb, 1, 400 * kBar);
        mix::Spec sp; sp.kind = kind; sp.length = 8 * kBar; CHECK(!mix::transition(x.p, x.a, x.b, sp).empty()); tidy(x.p);
        const auto r = overlap(x); const double from = r.s - 4 * kBar, to = r.e + 4 * kBar;
        const auto all = render(x.p, from, to), a = render(x.p, from, to, x.a), b = render(x.p, from, to, x.b);
        auto at = [&](double tick) { return (size_t)std::llround((std::max)(0.0, songSeconds(x.p, from, tick)) * kSr); };
        const double loudA = db(rms(a.l, at(from), at(r.s))), loudB = db(rms(b.l, at(r.e), at(to)));
        double lo = 0, hi = 0; const int bars = (int)std::lround((r.e - r.s) / kBar);
        for (int i = 0; i < bars; i++) {
            const double t = r.s + i * kBar, got = db(rms(all.l, at(t), at(t + kBar))) - (loudA + (loudB - loudA) * (i + .5) / bars);
            lo = (std::min)(lo, got); hi = (std::max)(hi, got);
        }
        std::printf("    bar: a / b / both (dB):");
        for (int i = -1; i <= bars; i++) { const double t = r.s + i * kBar; std::printf(" %.0f/%.0f/%.0f", db(rms(a.l, at(t), at(t + kBar))), db(rms(b.l, at(t), at(t + kBar))), db(rms(all.l, at(t), at(t + kBar)))); }
        std::printf("\n");
        std::printf("  %s nachtfahrt %.0f -> hinterhof %.0f, %d bars: before %.1f dB, after %.1f dB, bars %+.2f .. %+.2f dB against a straight line\n", mix::kindName(kind), ta, tb, bars, loudA, loudB, lo, hi);
    }
}

TEST_CASE("transitions: a silent tail is no place to leave a song") {
    Pair x = make(); auto quiet = std::make_shared<Sample>(*x.p.samples["a"]);
    quiet->ch[0].resize(quiet->ch[0].size() + (size_t)(8 * 4 * 60 / 128.0 * kSr), 0.f);      // eight silent bars
    x.p.samples["a"] = quiet; x.p.songs["a"].sections.clear();
    for (auto& c : x.p.clips) if (c.uid == x.a) c.d = quiet->seconds() * 128 * kPPQ / 60;
    mix::transition(x.p, x.a, x.b, {});
    CHECK(get(x.p, x.a).d == doctest::Approx(48.0 * kBar));
}

TEST_CASE("transitions: the default overlap ends where song a ends") {
    for (const int beats : { 192, 200, 220 }) for (const int bars : { 4, 8, 16 }) for (int k = 0; k < mix::Spec::count; k++) {
        SongSpec s1; s1.beats = beats; Pair x = make(s1); x.p.songs["a"].sections = { { 0, "Intro" }, { 32, "Drop" }, { (double)beats - 64, "Outro" } };
        const double end = get(x.p, x.a).d; mix::Spec sp; sp.kind = (mix::Spec::Kind)k; sp.length = bars * kBar;
        mix::transition(x.p, x.a, x.b, sp);
        double left = 0; for (auto& c : x.p.clips) if (c.type == PClip::Audio && c.sample == "a") left = (std::max)(left, c.t + c.d);
        if (k == mix::Spec::EchoOut) left = get(x.p, x.a).d;
        INFO(beats << " beats, " << bars << " bars, " << mix::kindName(sp.kind));
        CHECK(left <= end + 1); CHECK(left > end - 2 * kBar);
    }
}

TEST_CASE("transitions: all stems get the same, however they are named, trimmed or analysed") {
    for (const bool trimmed : { false, true }) for (int k = 0; k < mix::Spec::count; k++) {
        INFO((trimmed ? "trimmed, " : "") << mix::kindName((mix::Spec::Kind)k));
        Project p = *Project::empty(); p.tempo = 130;                      // not the songs' tempo: warping changes lengths
        const auto ga = grid(kA), gb = grid(kB); const auto wa = makeSong(kA), wb = makeSong(kB);
        const auto a1 = put(p, "a1", wa, nullptr, 0, 0), a2 = put(p, "a2", wa, &ga, 1, 0), b1 = put(p, "b1", wb, &gb, 2, 200.0 * kBar), b2 = put(p, "b2", wb, nullptr, 3, 200.0 * kBar);
        for (auto& c : p.clips) c.group = c.sample[0] == 'a' ? "A" : "B";
        const double cutOff = 2.0 * kBar;
        if (trimmed) for (auto& c : p.clips) if (c.uid == a2 || c.uid == b2) { c.t += cutOff; c.off += cutOff; c.d -= cutOff; }
        const Project base = p;
        auto ticks = [&](const Project& q, int64_t id, double tick) { const auto& c = get(q, id); return clipSource(q, c, tick - c.t); };
        mix::Spec sp; sp.kind = (mix::Spec::Kind)k; CHECK(!mix::transition(p, a1, b1, sp).empty()); tidy(p);
        for (const auto [one, two] : { std::pair { a1, a2 }, std::pair { b1, b2 } }) {
            const auto &x = get(p, one), &y = get(p, two);
            CHECK(y.warp); CHECK(x.warp); CHECK(y.rate == x.rate); CHECK(y.t + y.d == doctest::Approx(x.t + x.d));
            if (!trimmed) { CHECK(y.t == x.t); CHECK(y.off == doctest::Approx(x.off)); CHECK(y.fadeIn == x.fadeIn); CHECK(y.fadeOut == x.fadeOut); }
            const double both = (std::max)(x.t, y.t), end = (std::min)(x.t + x.d, y.t + y.d);
            CHECK(ticks(p, two, both) == doctest::Approx(ticks(p, one, both)).epsilon(1e-6));
            for (const char* name : { "eqL", "filter", "reso" }) {
                CHECK((clipEnv(x, name) != nullptr) == (clipEnv(y, name) != nullptr));
                if (clipEnv(x, name)) for (double t = both + 1; t < end; t += kBar / 3.0) CHECK(envReal(y, name, t - y.t) == doctest::Approx(envReal(x, name, t - x.t)).epsilon(1e-2));
            }
        }
        for (const auto [m, n] : { std::pair { a2, b1 }, std::pair { a1, b2 }, std::pair { a2, b2 } }) { Project q = base; mix::transition(q, m, n, sp); CHECK((canon(q) == canon(p))); }
        Project again = p; mix::transition(again, a2, b2, sp); again.tracks = p.tracks; CHECK((canon(again) == canon(p)));
        Project back = p; CHECK(mix::untransition(back, a2, b2)); CHECK(same(back, base) == "");
    }
}

TEST_CASE("transitions: redoing a->b in a set moves everything behind it and keeps b->c") {
    for (const int first : { 0, 1, 2 }) for (const int second : { 0, 1, 2 }) {
        INFO(first << " then " << second);
        Pair x = make(); const auto gc = grid(kA); const auto c = put(x.p, "c", makeSong(kA), &gc, 2, 200.0 * kBar);
        x.p.markers.push_back({ 210.0 * kBar, "spaet" });
        mix::Spec s1; s1.kind = (mix::Spec::Kind)first; mix::Spec s2; s2.kind = (mix::Spec::Kind)second;
        const Project base = x.p;
        mix::transition(x.p, x.a, x.b, s1); mix::transition(x.p, x.b, c, s2);
        auto lap = [&](const Project& p) { const auto &b = get(p, x.b), &cc = get(p, c); return std::pair { b.t + b.d - cc.t, clipSource(p, b, cc.t - b.t) }; };
        const auto was = lap(x.p); const double gap = x.p.markers[0].t - get(x.p, c).t;
        for (const double len : { 16.0 * kBar, 4.0 * kBar }) {
            mix::Spec s3 = s1; s3.length = len; mix::transition(x.p, x.a, x.b, s3); tidy(x.p);
            CHECK(lap(x.p).first == doctest::Approx(was.first)); CHECK(lap(x.p).second == doctest::Approx(was.second).epsilon(1e-6));
            CHECK(x.p.markers[0].t - get(x.p, c).t == doctest::Approx(gap));
            CHECK(tempoAt(x.p, get(x.p, c).t + was.first) == doctest::Approx(128));       // c's own ramp came along
        }
        // back in the order they were made: everything is as before
        CHECK(mix::untransition(x.p, x.b, c)); CHECK(mix::untransition(x.p, x.a, x.b)); tidy(x.p);
        Project want = base; want.markers = x.p.markers; for (auto& cl : want.clips) if (cl.uid == c) cl.t = get(x.p, c).t;       // c stays behind b
        CHECK(same(x.p, want) == "");
        // and in the other order
        Project other = base; mix::transition(other, x.a, x.b, s1); mix::transition(other, x.b, c, s2);
        CHECK(mix::untransition(other, x.a, x.b)); CHECK(mix::untransition(other, x.b, c)); tidy(other);
        want = base; want.markers = other.markers; for (auto& cl : want.clips) if (cl.uid == c) cl.t = get(other, c).t;
        CHECK(same(other, want) == "");
    }
}

TEST_CASE("transitions: other material keeps its sound, a cut up song keeps its pieces together") {
    Pair x = make(); x.p.tempo = 130;
    const auto v = put(x.p, "v", makeSong(kA), nullptr, 3, 0, 10);
    const auto late = put(x.p, "w", makeSong(kA), nullptr, 4, 300.0 * kBar, 10);
    auto heard = [&](const Project& p, int64_t id) { const auto& c = get(p, id); const TempoMap m(p); return std::pair { m.seconds(c.t + c.d) - m.seconds(c.t), clipSource(p, c, c.d) }; };
    const auto hv = heard(x.p, v), hw = heard(x.p, late); const Project base = x.p;
    mix::transition(x.p, x.a, x.b, {}); tidy(x.p);
    CHECK(x.p.tempo == 130); CHECK(get(x.p, v).t == 0);
    CHECK(heard(x.p, v).first == doctest::Approx(hv.first).epsilon(1e-4)); CHECK(heard(x.p, late).first == doctest::Approx(hw.first).epsilon(1e-4));
    CHECK(heard(x.p, late).second == doctest::Approx(hw.second).epsilon(1e-4));
    CHECK(mix::untransition(x.p, x.a, x.b)); CHECK(same(x.p, base) == "");

    Pair y = make(); y.p.tempo = 120;                                         // a in two pieces, one after the other
    { PClip head = get(y.p, y.a), rest = head; const double at = 40 * kBar - 30; rest.uid = newUid(); rest.t = at; rest.off = at; rest.d = head.d - at; head.d = at;
      for (auto& c : y.p.clips) if (c.uid == y.a) c = head; y.p.clips.push_back(rest); y.b = y.b; const auto tail = rest.uid;
      const Project two = y.p; mix::transition(y.p, tail, y.b, {}); tidy(y.p);
      const auto &h = get(y.p, y.a), &t = get(y.p, tail); CHECK(h.warp); CHECK(t.warp); CHECK(t.t == doctest::Approx(h.t + h.d));
      CHECK(clipSource(y.p, t, 0) == doctest::Approx(clipSource(y.p, h, h.d)));
      CHECK(mix::untransition(y.p, tail, y.b)); CHECK(same(y.p, two) == "");
      Project q = two; CHECK(mix::beatSync(q, tail)); CHECK(get(q, y.a).warp); CHECK(get(q, tail).t == doctest::Approx(get(q, y.a).t + get(q, y.a).d)); }
}

TEST_CASE("transitions: Filter keeps level and peak, Loop-Roll level") {
    Pair base = make();
    for (auto& [id, s] : base.p.samples) {                                                 // mastered to full scale
        auto n = std::make_shared<Sample>(*s); float m = 0; for (const float v : n->ch[0]) m = (std::max)(m, std::abs(v));
        for (auto& v : n->ch[0]) v *= .98f / m; s = n;
    }
    for (const auto kind : { mix::Spec::Filter, mix::Spec::LoopRoll }) for (const float amount : { 0.f, .5f, 1.f }) {
        Pair x = base; mix::Spec sp; sp.kind = kind; sp.amount = amount; mix::transition(x.p, x.a, x.b, sp);
        const bool filter = kind == mix::Spec::Filter;
        const double s = filter ? get(x.p, x.b).t : get(x.p, x.b).t - 2 * kBar, e = get(x.p, x.b).t + (filter ? 8 * kBar : 0);
        const double from = s - 2 * kBar, to = e + 2 * kBar;
        const auto all = render(x.p, from, to), a = render(x.p, from, to, x.a), b = render(x.p, from, to, x.b);
        auto at = [&](double tick) { return (size_t)std::llround((std::max)(0.0, songSeconds(x.p, from, tick)) * kSr); };
        const double loudA = db(rms(a.l, at(from), at(s))), loudB = db(rms(b.l, at(e), at(to)));
        auto peak = [&](const std::vector<float>& v, size_t i, size_t j) { double m = 0; for (size_t k = i; k < j && k < v.size(); k++) m = (std::max)(m, (double)std::abs(v[k])); return m; };
        const double solo = (std::max)(peak(a.l, 0, at(s)), peak(b.l, at(e), a.l.size())), mine = peak(all.l, 0, all.l.size());
        double lo = 0, hi = 0; const int bars = (int)std::lround((e - s) / kBar);
        for (int i = 0; i < bars; i++) {
            const double t = s + i * kBar, off = db(rms(all.l, at(t), at(t + kBar))) - (loudA + (loudB - loudA) * (i + .5) / bars);
            lo = (std::min)(lo, off); hi = (std::max)(hi, off);
        }
        std::printf("  %s amount %.1f: bars %+.2f .. %+.2f dB, peak %+.2f dB, songs %+.2f dB\n", mix::kindName(kind), amount, lo, hi, db(mine), db(solo));
        if (filter) { CHECK(hi < 1); CHECK(lo > -1); CHECK(db(mine) <= db(solo) + 2.5); }      // transients of two songs add: not below one song's peak
    }
}

TEST_CASE("transitions: 300 random pairs: finite, sorted, no overlaps, rerun = fresh, untransition gives the project back") {
    const double bpms[] = { 74, 93, 120, 128, 134, 172 };
    std::vector<SamplePtr> waves; std::vector<PSong> grids;
    for (int i = 0; i < 6; i++) { SongSpec s; s.bpm = bpms[i]; s.beats = i == 1 ? 24 : 96; s.root = (i * 5) % 12; waves.push_back(makeSong(s)); grids.push_back(grid(s)); grids.back().sections = { { 0, "Intro" }, { 16, "Drop" } }; }
    Rng g(7); auto r = [&](int n) { return (int)(g.next() * n) % n; };
    std::map<std::string, int> bad; int cases = 0;
    for (int i = 0; i < 300; i++) {
        Project p = *Project::empty(); p.tempo = 70 + r(110);
        const int ia = r(6), ib = r(6); const bool ga = r(12) != 0, gb = r(12) != 0;
        const auto a = put(p, "a", waves[(size_t)ia], ga ? &grids[(size_t)ia] : nullptr, 0, r(3) ? 0 : r(3000));
        const auto b = put(p, "b", waves[(size_t)ib], gb ? &grids[(size_t)ib] : nullptr, r(5) ? 1 : 0, 150.0 * kBar + r(2000));
        if (r(4) == 0) put(p, "v", waves[0], nullptr, 3, r(20000), 4 + r(20));
        if (r(4) == 0) ops::setEnv(p.clips[0], "gain", { { 0, .6f, 0, false, false }, { p.clips[0].d * .1, .7f, 0, false, false } });
        auto spec = [&] {
            mix::Spec s; s.kind = (mix::Spec::Kind)r(mix::Spec::count); s.length = r(3) ? 0 : (1 + r(32)) * (r(8) ? kBar : kPPQ);
            s.sync = r(8) != 0; s.ramp = r(6) != 0; s.matchKey = r(3) == 0; s.amount = (float)g.next();
            if (r(4) == 0) s.exit = -10 + r(270); if (r(4) == 0) s.entry = -10 + r(210) + .1 * r(10); return s;
        };
        const Project base = p; const auto s1 = spec(); auto s2 = spec(); if (s2.length == 0) s2.length = 8 * kBar;
        if (mix::transition(p, a, b, s1).empty()) continue;
        cases++;
        auto note = [&](const char* what) { if (!bad[what]++) std::printf("  case %d (%d/%d grid %d%d kind %d len %.0f sync %d exit %.1f entry %.1f): %s\n", i, ia, ib, ga, gb, (int)s1.kind, s1.length, s1.sync, s1.exit, s1.entry, what); };
        auto look = [&](const Project& q) {
            for (size_t k = 0; k < q.clips.size(); k++) {
                const auto& c = q.clips[k];
                if (!std::isfinite(c.t + c.d + c.off + c.fadeIn + c.fadeOut) || c.d < 1 - 1e-9 || c.t < -1e-9) note("clip");
                if (c.fadeIn < 0 || c.fadeOut < 0 || c.fadeIn > c.d + 1 || c.fadeOut > c.d + 1) note("fade");
                for (const auto& e : c.env) { if (e.param.rfind("tx:", 0) == 0) continue; double last = -1e18; for (const auto& pt : e.pts) { if (!std::isfinite(pt.t) || !(pt.v >= 0 && pt.v <= 1) || pt.t < last) note("point"); last = pt.t; } }
                for (size_t j = k + 1; j < q.clips.size(); j++) if (q.clips[j].track == c.track && q.clips[j].t < c.t + c.d - .01 && q.clips[j].t + q.clips[j].d > c.t + .01) note("overlap");
            }
        };
        look(p);
        Project two = p; mix::transition(two, a, b, s2); look(two);
        Project fresh = base; mix::transition(fresh, a, b, s2);
        if (!same(two, fresh).empty()) note("rerun differs from fresh");
        if (!mix::untransition(two, a, b)) note("no way back");
        else if (const auto d = same(two, base); !d.empty()) { note("untransition differs"); if (bad["untransition differs"] == 1) std::printf("    %s\n", d.c_str()); }
    }
    for (const auto& [k, n] : bad) std::printf("  %d x %s\n", n, k.c_str());
    CHECK(cases > 250); CHECK(bad.empty());
}
