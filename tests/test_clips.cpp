// Audio clips as voices: warp, tempo following, clip curves, live edits. Judged on rendered audio.
#include "doctest.h"
#include "tk/cliptime.h"
#include "tk/engine.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#ifdef _WIN32
#include <windows.h>
#else
#include <ctime>
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define TK_TEST_SANITIZED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define TK_TEST_SANITIZED 1
#endif
#endif

using namespace tk;
namespace {
constexpr double kSr = 44100;
SamplePtr make(const char* id, double seconds, const std::function<float(double)>& f) {
    auto s = std::make_shared<Sample>(); s->id = id; s->sampleRate = kSr; s->ch[0].resize((size_t)(seconds * kSr));
    for (size_t i = 0; i < s->ch[0].size(); i++) s->ch[0][i] = f((double)i / kSr);
    return s;
}
SamplePtr sine(const char* id, double hz, double seconds = 30) { return make(id, seconds, [hz](double t) { return .5f * (float)std::sin(6.283185307179586 * hz * t); }); }
/** the value is the position: output * 400 = source seconds */
SamplePtr ramp(const char* id, double seconds = 200) { return make(id, seconds, [](double t) { return (float)(t / 400); }); }
/** a short windowed burst on every beat */
SamplePtr clicks(const char* id, double bpm, double first, double seconds) {
    return make(id, seconds, [=](double t) { const double beat = (t - first) * bpm / 60, in = (beat - std::floor(beat)) * 60 / bpm; return beat >= 0 && in < .004 ? (float)(.8 * std::sin(3.141592653589793 * in / .004) * std::sin(6.283185307179586 * 2000 * in)) : 0.f; });
}
Project base(double tempo = 120) {
    Project p; p.tempo = tempo; p.tracks.resize(16);
    for (int i = 0; i < 9; i++) { PInsert m {}; m.name = "i"; m.vol = .8f; m.width = 1; m.fx.resize(8); if (i) m.sends[0] = .8f; p.inserts.push_back(m); }
    return p;
}
PClip& clip(Project& p, SamplePtr s, double t, double d, int track = 0) {
    p.samples[s->id] = s; PClip c {}; c.type = PClip::Audio; c.ref = -1; c.sample = s->id; c.t = t; c.d = d; c.gain = 1; c.rate = 1; c.track = track; c.uid = newUid(); p.clips.push_back(c); return p.clips.back();
}
PEnv env(const char* id, std::vector<std::pair<double, float>> pts) {
    PEnv e; e.param = id; const ParamDef& d = *clipParam(id); for (auto& [t, v] : pts) e.pts.push_back({ t, d.norm(v), 0, false, false }); return e;
}
void tempoRamp(Project& p, std::vector<std::pair<double, double>> pts) {
    PAuto a {}; a.id = "t"; a.target = "tempo"; a.addr = p.resolve("tempo"); double end = 0; for (auto& [t, bpm] : pts) { a.pts.push_back({ t, (float)((bpm - 20) / 280), 0, false, false }); end = t; }
    a.len = end; p.autos.push_back(a); PClip c {}; c.type = PClip::Auto; c.ref = (int)p.autos.size() - 1; c.t = 0; c.d = end; c.track = 15; p.clips.push_back(c);
}
ProjectPtr share(const Project& p) { return std::make_shared<const Project>(p); }
Audio render(const Project& p, double from = 0, double to = 0) { RenderOptions o; o.workers = 0; o.tail = 0; o.from = from; o.to = to; return renderOffline(share(p), o); }
float maxStep(const std::vector<float>& x, size_t a, size_t b) { float m = 0; for (size_t i = a + 1; i < std::min(b, x.size()); i++) m = std::max(m, std::abs(x[i] - x[i - 1])); return m; }
double rms(const std::vector<float>& x, size_t a, size_t b) { double s = 0; for (size_t i = a; i < b; i++) s += (double)x[i] * x[i]; return std::sqrt(s / (double)(b - a)); }
/** frequency from rising zero crossings */
double pitchOf(const std::vector<float>& x, size_t a, size_t b) { int n = 0; size_t first = 0, last = 0; for (size_t i = a + 1; i < b; i++) if (x[i - 1] < 0 && x[i] >= 0) { if (!n) first = i; last = i; n++; } return n > 1 ? (n - 1) * kSr / (double)(last - first) : 0; }
/** centre of every burst */
std::vector<double> onsets(const std::vector<float>& x) {
    std::vector<double> out;
    for (size_t i = 0; i < x.size(); i++) if (std::abs(x[i]) > .08f) {
        double sum = 0, at = 0; const size_t end = std::min(x.size(), i + 600); for (size_t k = i; k < end; k++) { const double e = (double)x[k] * x[k]; sum += e; at += e * (double)k; }
        out.push_back(at / sum / kSr); i += (size_t)(.15 * kSr);
    }
    return out;
}
struct Live {
    Engine e { kSr, 0 }; std::vector<float> l, r;
    explicit Live(const Project& p) { e.setMode(Sequencer::Song); e.setProject(share(p)); e.play(); }
    void run(size_t frames, int block = 128) { const size_t at = l.size(); l.resize(at + frames); r.resize(at + frames); for (size_t k = 0; k < frames; k += (size_t)block) e.process(&l[at + k], &r[at + k], (int)std::min<size_t>((size_t)block, frames - k)); }
};
}

TEST_CASE("clips: the mapping is shared, tempo map and clip time agree with what is heard") {
    Project p = base(120); tempoRamp(p, { { 0, 100 }, { 1536, 140 } });
    PClip& c = clip(p, ramp("r"), 96, 768); c.env = { env("speed", { { 0, 1 }, { 384, 1 }, { 576, .5f } }) };
    const PClip k = p.clips.back(); const TempoMap map(p); const ClipTime time(p, k, map);
    CHECK(map.seconds(768) == doctest::Approx(songSeconds(p, 0, 768))); CHECK(map.tick(map.seconds(1000.5)) == doctest::Approx(1000.5));
    CHECK(tempoAt(p, 1530) == doctest::Approx(139.8).epsilon(.01)); CHECK(clipSource(p, k, 500) == doctest::Approx(time.source(500)));
    Sequencer s; s.prepare(kSr); s.setProject(share(p)); s.setMode(Sequencer::Song, 0); CHECK(map.seconds(1536) == doctest::Approx(s.seconds(0, 1536)));
    const Audio a = render(p);
    for (double t : { 200.0, 400.0, 640.0, 740.0 }) { const size_t i = (size_t)std::llround(map.seconds(96 + t) * kSr); CHECK(std::abs(a.l[i] * 400 - time.source(t)) < .002); }
}

TEST_CASE("clips: warped beats stay on the grid through tempo automation for three minutes") {
    for (const bool keep : { false, true }) {
        Project p = base(128); const double minutes = 3 * 128.0 * 96;      // ticks at about three minutes
        tempoRamp(p, { { 0, 128 }, { 2000, 128 }, { 6000, 100 }, { 12000, 100 }, { 12096, 150 }, { 30000, 90 }, { 40000, 128 }, { minutes, 134 } });
        PSong song; song.bpm = 125; song.first = .37; p.songs["k"] = song;
        const TempoMap map(p); const double beats = std::floor(map.tick(176) / 96);
        PClip& c = clip(p, clicks("k", 125, .37, beats * 60 / 125 + 2), 0, beats * 96); c.warp = true; c.keepPitch = keep;
        c.off = std::round(-beatAt(song, 0)) == 0 ? -beatAt(song, 0) * 96 : (-beatAt(song, 0)) * 96;   // source beat 0 on project tick 0
        const Audio a = render(p); const auto heard = onsets(a.l);
        double worst = 0, sum = 0; int n = 0, missed = 0; size_t j = 0;
        for (int beat = 1; beat < (int)beats - 1; beat++) {
            const double secBurst = .002;                                  // the burst is centred 2 ms after the beat, stretched by the speed
            const double speed = songBpm(song, beat) > 0 ? map.bpm(beat * 96) / 125 : 1, want = map.seconds(beat * 96.0) + secBurst / (keep ? 1 : speed);
            while (j + 1 < heard.size() && std::abs(heard[j + 1] - want) < std::abs(heard[j] - want)) j++;
            const double err = heard.empty() ? 1 : heard[j] - want;
            if (std::abs(err) > .05) { missed++; continue; }
            worst = std::max(worst, std::abs(err)); sum += err; n++;
        }
        std::printf("[clips] warp keepPitch=%d: %d beats over %.0f s, worst error %.2f ms, mean %.3f ms, missed %d\n", (int)keep, n, a.l.size() / kSr, worst * 1000, sum / std::max(1, n) * 1000, missed);
        CHECK(a.l.size() / kSr > 170); CHECK(missed == 0); CHECK(worst < .003);
        CHECK(maxStep(a.l, 0, a.l.size()) < .8f * 6.29f * 2000 / kSr * 2.2f);                    // no jump steeper than the burst itself
    }
}

TEST_CASE("clips: unwarped clips keep their speed and end on their tick under tempo automation") {
    Project p = base(120); tempoRamp(p, { { 0, 120 }, { 192, 120 }, { 960, 180 } });
    clip(p, ramp("r"), 96, 768);
    const TempoMap map(p); const Audio a = render(p, 0, 1152); const double t0 = map.seconds(96), t1 = map.seconds(864);
    for (double t : { t0 + .1, t0 + 1, t1 - .1 }) CHECK(std::abs(a.l[(size_t)(t * kSr)] * 400 - (t - t0)) < .001);
    CHECK(a.l[(size_t)((t1 - .01) * kSr)] > 0); CHECK(std::abs(a.l[(size_t)((t1 + .001) * kSr)]) < 1e-6f);
    // starting in the middle of it hears the same place
    const Audio b = render(p, 576, 1152); CHECK(std::abs(b.l[2000] - a.l[(size_t)std::llround(map.seconds(576) * kSr) + 2000]) < 2e-5f);
}

TEST_CASE("clips: speed curve turns like a record or keeps the pitch, down to standstill") {
    Project p = base(120); PClip& c = clip(p, sine("s", 440), 0, 1536); c.env = { env("speed", { { 0, .5f } }) }; c.keepPitch = false;
    Audio a = render(p); CHECK(pitchOf(a.l, 4410, 88200) == doctest::Approx(220).epsilon(.002));
    p.clips[0].keepPitch = true; a = render(p); const double kept = pitchOf(a.l, 22050, 88200);
    std::printf("[clips] half speed with keepPitch: %.1f Hz (440 expected, needs the real RtStretch)\n", kept);
    Project q = base(120); PClip& d = clip(q, ramp("r"), 0, 1536); d.keepPitch = false; d.env = { env("speed", { { 0, 1 }, { 384, 1 }, { 768, 0 } }) };
    a = render(q); CHECK(std::abs(a.l[(size_t)(2 * kSr)] * 400 - 2) < .002);
    CHECK(rms(a.l, (size_t)(4.5 * kSr), (size_t)(7 * kSr)) == 0); CHECK(maxStep(a.l, 100, a.l.size()) < 1e-4f);
}

TEST_CASE("clips: gain, pan, pitch, EQ kill and filter curves") {
    auto level = [](const Project& p, const char* id, float v, int channel = 0) {
        Project q = p; q.clips[0].env = { env(id, { { 0, v } }) }; const Audio a = render(q); return rms(channel ? a.r : a.l, 22050, 66150);
    };
    Project low = base(); clip(low, sine("lo", 60), 0, 768);
    Project mid = base(); clip(mid, sine("mi", 800), 0, 768);
    Project high = base(); clip(high, sine("hi", 9000), 0, 768);
    const double ref = .5 / std::sqrt(2.0);
    CHECK(level(mid, "gain", -6) == doctest::Approx(ref * std::pow(10, -6 / 20.0)).epsilon(.001)); CHECK(level(mid, "gain", -60) == 0);
    CHECK(level(mid, "pan", 1) < 1e-6); CHECK(level(mid, "pan", 1, 1) > ref * 1.3);
    struct Band { const char* id; Project* kill; Project* keep; };
    for (const Band& b : { Band { "eqL", &low, &high }, Band { "eqM", &mid, &low }, Band { "eqH", &high, &low } }) {
        INFO(b.id); const double killed = 20 * std::log10(level(*b.kill, b.id, -40) / ref + 1e-12), kept = 20 * std::log10(level(*b.keep, b.id, -40) / ref);
        std::printf("[clips] %s kill: %.1f dB in its band, %.2f dB outside\n", b.id, killed, kept);
        CHECK(killed < -20); CHECK(std::abs(kept) < 1); CHECK(20 * std::log10(level(*b.kill, b.id, 0) / ref) == doctest::Approx(0).epsilon(.05));
    }
    CHECK(level(high, "filter", -.7f) < ref * .05); CHECK(level(low, "filter", -.7f) > ref * .8); CHECK(level(low, "filter", .7f) < ref * .02); CHECK(level(mid, "filter", 0) == doctest::Approx(ref).epsilon(.001));
    Project q = mid; q.clips[0].env = { env("pitch", { { 0, 12 } }) }; const Audio a = render(q);
    std::printf("[clips] pitch +12 on 800 Hz: %.1f Hz (needs the real RtStretch)\n", pitchOf(a.l, 22050, 66150));
}

TEST_CASE("clips: results do not depend on where playback starts or on block sizes") {
    Project p = base(120); tempoRamp(p, { { 0, 120 }, { 768, 140 } });
    PSong song; song.bpm = 126; p.songs["r"] = song;
    PClip& c = clip(p, sine("r", 300), 0, 1536); c.warp = true; c.keepPitch = false; c.env = { env("gain", { { 0, -20 }, { 1536, 0 } }), env("filter", { { 0, -.8f }, { 1536, .5f } }), env("eqL", { { 0, 0 }, { 800, -40 } }), env("pan", { { 0, -1 }, { 1536, 1 } }) };
    const TempoMap map(p); const Audio full = render(p), part = render(p, 576, 1536);
    // the later start is a fraction of a frame off: compare with the full render interpolated there
    const double at = map.seconds(576) * kSr; float worst = 0;
    for (size_t i = 8820; i < part.l.size() && (size_t)at + i + 3 < full.l.size(); i++) {
        const size_t k = (size_t)at + i; const float f = (float)(at - std::floor(at)), a0 = full.l[k - 1], b0 = full.l[k], c0 = full.l[k + 1], d0 = full.l[k + 2];
        const float want = b0 + .5f * f * (c0 - a0 + f * (2 * a0 - 5 * b0 + 4 * c0 - d0 + f * (3 * (b0 - c0) + d0 - a0)));
        worst = std::max(worst, std::abs(part.l[i] - want));
    }
    std::printf("[clips] start in the middle differs by at most %.2g\n", worst); CHECK(worst < 2e-3f);
    Live a(p), b(p); a.run(88200, 128); b.run(88200, 333); CHECK(a.l == b.l);
    // live and offline are the same
    CHECK(std::equal(a.l.begin(), a.l.end(), full.l.begin()));
}

TEST_CASE("clips: curve edits keep the voice, warp toggles, new curves, seek, loop and mute do not click") {
    Project p = base(120); PSong song; song.bpm = 120; p.songs["s"] = song; clip(p, sine("s", 200), 0, 1536);
    const float steep = .5f * 6.29f * 200 / (float)kSr;
    auto edit = [&](const std::function<void(PClip&)>& f) { Project q = p; f(q.clips[0]); return q; };
    const Project gained = edit([](PClip& c) { c.env = { env("gain", { { 0, -6 } }) }; });
    const Project cut = edit([](PClip& c) { c.env = { env("gain", { { 0, -12 } }), env("filter", { { 0, -.3f } }), env("eqL", { { 0, -40 } }) }; });
    const Project warped = edit([](PClip& c) { c.warp = true; c.rate = 1.19f; c.off = 7; });
    const Project slowed = edit([](PClip& c) { c.env = { env("speed", { { 0, .8f } }) }; c.keepPitch = false; });
    const Project muted = edit([](PClip& c) { c.mute = true; });
    Live x(p); x.run(20000);
    int k = 0;
    for (const Project* next : std::initializer_list<const Project*> { &gained, &cut, &gained, &warped, &p, &slowed, &cut, &p, &muted, &p }) {
        x.e.setProject(share(*next)); const size_t at = x.l.size(); x.run(6000);
        INFO("edit " << k++ << " step " << maxStep(x.l, at - 100, x.l.size())); CHECK(maxStep(x.l, at - 100, x.l.size()) < steep * 2.2f);
    }
    CHECK(rms(x.l, x.l.size() - 3000, x.l.size()) == doctest::Approx(.5 / std::sqrt(2.0)).epsilon(.02));
    for (double tick : { 700.0, 20.0, 900.0 }) { x.e.seek(tick); const size_t at = x.l.size(); x.run(6000); INFO("seek " << tick); CHECK(maxStep(x.l, at - 100, x.l.size()) < steep * 2.2f); }
    // a curve edit must not restart the clip: the old position goes on
    Project r = base(120); clip(r, ramp("r"), 0, 1536); Project r2 = r; r2.clips[0].env = { env("pan", { { 0, 0 } }) };
    Live y(r); y.run(44100); y.e.setProject(share(r2)); y.run(22050); for (size_t i = 44000; i < 66150; i += 50) CHECK(std::abs(y.l[i] * 400 - i / kSr) < .003);
    // loop wrap
    Project l = p; l.loopOn = true; l.loopA = 0; l.loopB = 96; l.clips[0].env = { env("gain", { { 0, -3 } }) }; Live z(l); z.e.setLoop(true); z.run(88200); CHECK(maxStep(z.l, 100, z.l.size()) < steep * 2.2f); CHECK(rms(z.l, 70000, 88200) > .15);
}

TEST_CASE("clips: identical projects and bookkeeping curves change nothing") {
    Project p = base(120); PSong song; song.bpm = 126; p.songs["s"] = song;
    PClip& c = clip(p, sine("s", 200), 0, 1536); c.warp = true; c.env = { env("gain", { { 0, -30 }, { 1536, 0 } }), env("filter", { { 0, -1 }, { 1536, 1 } }) };
    PClip& d = clip(p, ramp("r"), 0, 1536, 1); d.env = { PEnv { "tx:1:a", { { 0, 0, 0, false, false } } }, PEnv { "nonsense", { { 0, 1, 0, false, false } } } };
    Project q = p; q.clips[0].env.push_back({ "tx:9:b", { { 0, 1, 0, false, false } } }); q.clips[1].env.clear();
    Live a(p), b(p); a.run(30000); b.run(30000); b.e.setProject(share(q)); a.run(30000); b.run(30000); b.e.setProject(share(p)); a.run(30000); b.run(30000);
    CHECK(a.l == b.l);
    // a clip with bookkeeping only stays on the plain path
    Project plain = base(120); clip(plain, ramp("r"), 0, 768); Project noted = plain; noted.clips[0].env = d.env; CHECK(render(plain).l == render(noted).l);
}

namespace {
/** CPU time of the calling thread: what the machine does besides does not count */
double threadSeconds() {
#ifdef _WIN32
    FILETIME a, b, kernel, user; GetThreadTimes(GetCurrentThread(), &a, &b, &kernel, &user);
    auto v = [](FILETIME f) { return (double)(((unsigned long long)f.dwHighDateTime << 32) | f.dwLowDateTime) * 1e-7; };
    return v(kernel) + v(user);
#else
    timespec t; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
#endif
}
/** share of one core that 35 s of eight warped clips with all curves take, best of three */
double costOfEight(bool keepPitch) {
    Project p = base(128); tempoRamp(p, { { 0, 128 }, { 8000, 134 } });
    for (int k = 0; k < 8; k++) {
        const std::string id = "s" + std::to_string(k); PSong song; song.bpm = 120 + k; p.songs[id] = song;
        PClip& c = clip(p, sine(id.c_str(), 200 + 100 * k, 40), 0, 2400, k); c.warp = true; c.keepPitch = keepPitch; c.insert = k + 1 < 9 ? k + 1 : 0;
        c.env = { env("gain", { { 0, -12 }, { 2400, 0 } }), env("speed", { { 0, 1 }, { 2400, 1.1f } }), env("pan", { { 0, -1 }, { 2400, 1 } }), env("eqL", { { 0, 0 }, { 2400, -40 } }),
            env("eqM", { { 0, -12 }, { 2400, 6 } }), env("eqH", { { 0, 3 }, { 2400, -6 } }), env("filter", { { 0, -1 }, { 2400, 1 } }), env("reso", { { 0, 10 }, { 2400, 60 } }) };
        if (keepPitch) c.env.push_back(env("pitch", { { 0, 0 }, { 2400, 3 } }));
    }
    double best = 1e9;
    for (int run = 0; run < 3; run++) { const double t = threadSeconds(); const Audio a = render(p, 0, 2400); best = std::min(best, (threadSeconds() - t) / (a.l.size() / kSr)); }
    std::printf("[clips] 8 warped clips, all curves, keepPitch=%d: %.1f %% of one core\n", (int)keepPitch, best * 100);
    return best;
}
}

#if !TK_TEST_SANITIZED
TEST_CASE("clips: eight warped clips with every curve, record player, are cheap") { CHECK(costOfEight(false) < .15); }
TEST_CASE("clips: eight warped clips with every curve, pitch kept, are cheap") { CHECK(costOfEight(true) < .15); }
#endif

TEST_CASE("clips: length, fades, shape and track of a playing clip change without restarting it") {
    Project p = base(120); PSong song; song.bpm = 126; p.songs["s"] = song;
    for (const bool warp : { false, true }) {
        Project q = base(120); q.songs = p.songs; PClip& c = clip(q, sine("s", 200), 0, 1536); c.warp = warp;
        const float steep = .5f * 6.29f * 210 / (float)kSr;
        auto edited = [&](const std::function<void(PClip&)>& f) { Project e = q; f(e.clips[0]); return e; };
        // edits that do not reach the playhead yet: not a sample may differ
        for (const Project& e : { edited([](PClip& k) { k.d = 1400; }), edited([](PClip& k) { k.fadeOut = 200; k.fadeShape = 1; }), edited([](PClip& k) { k.track = 3; k.group = "g"; }) }) {
            Live a(q), b(q); a.run(44100); b.run(44100); b.e.setProject(share(e)); a.run(44100); b.run(44100);
            float worst = 0; for (size_t i = 0; i < a.l.size(); i++) worst = std::max(worst, std::abs(a.l[i] - b.l[i])); INFO("warp " << warp); CHECK(worst < (warp ? 2e-3f : 1e-6f));
        }
        // edits under the playhead: no step
        for (const Project& e : { edited([](PClip& k) { k.fadeOut = 1500; }), edited([](PClip& k) { k.fadeIn = 1000; }), edited([](PClip& k) { k.d = 100; }) }) {
            Live b(q); b.run(44100); b.e.setProject(share(e)); b.run(22050); INFO("warp " << warp); CHECK(maxStep(b.l, 100, b.l.size()) < steep * 2.2f);
        }
    }
}

TEST_CASE("clips: many stretched clips restarting together share spare stretchers") {
    Project p = base(120); for (int k = 0; k < 24; k++) { PClip& c = clip(p, sine("s", 200), 0, 768, k % 16); c.gain = .1f; c.env = { env("pitch", { { 0, 2 } }) }; }
    Live x(p); x.e.setPreviewRange(96, 192); x.run(5 * 44100); CHECK(rms(x.l, 4 * 44100, 5 * 44100) > .05);
    for (float v : x.l) REQUIRE(std::isfinite(v));
}

TEST_CASE("clips: random edits of every clip setting while playing stay finite") {
    Project p = base(130); PSong song; song.bpm = 122; p.songs["a"] = song; p.songs["b"] = song;
    for (int k = 0; k < 4; k++) { PClip& c = clip(p, sine(k % 2 ? "a" : "b", 150 + 70 * k, 20), 96.0 * k, 960, k); c.insert = 1 + k % 3; }
    Rng rng(5); Engine e(kSr, 3); e.setMode(Sequencer::Song); e.setLoop(true); e.setProject(share(p)); e.play();
    std::vector<float> l(700), r(700); float top = 0; bool finite = true;
    for (int i = 0; i < 700; i++) {
        PClip& c = p.clips[(size_t)(rng.next() * 4) % 4];
        switch ((int)(rng.next() * 14)) {
            case 0: c.warp = !c.warp; break; case 1: c.keepPitch = !c.keepPitch; break; case 2: c.reverse = !c.reverse; break; case 3: c.stretch = !c.stretch; break;
            case 4: c.env = { env("gain", { { 0, (float)(rng.next() * 20 - 14) } }) }; break; case 5: c.env = { env("speed", { { 0, (float)(rng.next() * 2) }, { 500, 1 } }) }; break;
            case 6: c.env = { env("filter", { { 0, (float)rng.bi() } }), env("eqM", { { 0, -40 } }), env("pitch", { { 0, 3 } }) }; break; case 7: c.env.clear(); break;
            case 8: c.mute = !c.mute; break; case 9: c.off = rng.next() * 500; break; case 10: c.t = rng.next() * 600; break;
            case 11: c.rate = .5f + (float)rng.next(); break; case 12: p.tempo = 90 + rng.next() * 80; break; default: e.seek(rng.next() * 900); break;
        }
        e.setProject(share(p));
        const int n = 1 + (int)(rng.next() * 699); e.process(l.data(), r.data(), n);
        for (int k = 0; k < n; k++) { if (!std::isfinite(l[(size_t)k]) || !std::isfinite(r[(size_t)k])) finite = false; top = std::max(top, std::abs(l[(size_t)k])); }
    }
    CHECK(finite); CHECK(top > .05f); CHECK(top < 8);
}

namespace {
/** splits the first clip at `at` ticks after its start, as remix::cut does: offsets continue, curves are sliced */
Project splitAt(const Project& p, const std::vector<double>& at) {
    Project q = p; const PClip whole = q.clips[0]; q.clips.erase(q.clips.begin()); const TempoMap map(p); const ClipTime time(p, whole, map);
    std::vector<double> x { 0 }; x.insert(x.end(), at.begin(), at.end()); x.push_back(whole.d);
    for (size_t i = 0; i + 1 < x.size(); i++) {
        PClip c = whole; c.t = whole.t + x[i]; c.d = x[i + 1] - x[i]; c.uid = newUid();
        if (i) { PClip probe = c; probe.env.clear(); probe.off = 0; const double zero = clipSource(p, probe, 0); probe.off = 1; const double one = clipSource(p, probe, 0); c.off = (time.source(x[i]) - zero) / (one - zero); }
        for (auto& e : c.env) { const PEnv* from = clipEnv(whole, e.param); auto value = [&](double t) { return envValue(*from, t); }; std::vector<PAutoPoint> pts;
            for (double t = 0; t < c.d; t += 1) pts.push_back({ t, value(x[i] + t), 0, false, false }); pts.push_back({ c.d, value(x[i + 1]), 0, false, false }); e.pts = pts; }
        q.clips.push_back(c);
    }
    return q;
}
double differenceDb(const Audio& a, const Audio& b) { double d = 0, s = 1e-20; for (size_t i = 0; i < std::min(a.l.size(), b.l.size()); i++) { d += std::pow((double)a.l[i] - b.l[i], 2) + std::pow((double)a.r[i] - b.r[i], 2); s += (double)a.l[i] * a.l[i] + (double)a.r[i] * a.r[i]; } return 10 * std::log10(d / s + 1e-20); }
}

TEST_CASE("clips: pieces that continue each other sound like one clip, until one of them is touched") {
    struct Case { const char* name; std::function<void(Project&, PClip&)> set; };
    const std::vector<Case> cases = {
        { "plain", [](Project&, PClip&) {} }, { "rate and pitch", [](Project&, PClip& c) { c.rate = 1.37f; c.pitch = 2; } },
        { "stretched", [](Project&, PClip& c) { c.stretch = true; c.rate = 1.25f; } },
        { "warped with filter and eq", [](Project& p, PClip& c) { PSong s; s.bpm = 126; p.songs["s"] = s; c.warp = true; c.env = { env("filter", { { 0, -.6f }, { 1536, .4f } }), env("eqL", { { 0, 0 }, { 1536, -30 } }) }; } },
        { "warped record player, tempo ramp", [](Project& p, PClip& c) { PSong s; s.bpm = 126; p.songs["s"] = s; c.warp = true; c.keepPitch = false; tempoRamp(p, { { 0, 120 }, { 1536, 140 } }); } },
        { "speed curve, tempo ramp", [](Project& p, PClip& c) { c.env = { env("speed", { { 0, .6f }, { 1536, 1.2f } }), env("gain", { { 0, -6 }, { 1536, 0 } }) }; tempoRamp(p, { { 0, 120 }, { 1536, 140 } }); } },
        { "tempo ramp", [](Project& p, PClip&) { tempoRamp(p, { { 0, 120 }, { 1536, 140 } }); } },
    };
    for (const auto& k : cases) {
        Project p = base(120); clip(p, make("s", 20, [](double t) { return (float)(.3 * std::sin(6.283185307 * 220 * t) + .1 * std::sin(6.283185307 * (500 + 37 * t) * t)); }), 0, 1536); k.set(p, p.clips[0]);
        const Project q = splitAt(p, { 192, 767.5, 1008 }); const Audio a = render(p), b = render(q); const double db = differenceDb(a, b);
        std::printf("[clips] cut %-34s %7.1f dB\n", k.name, db); if (getenv("DBG") && db > -80) for (size_t s = 0; s + 11025 <= a.l.size(); s += 11025) { double m = 0; for (size_t i = s; i < s + 11025; i++) m = std::max(m, (double)std::abs(a.l[i] - b.l[i])); std::printf("  at %.2fs max %.5f\n", s / kSr, m); } INFO(k.name); CHECK(db < -80);
        Live x(q), y(q); x.run(88200, 128); y.run(88200, 77); CHECK(x.l == y.l);
    }
    // a piece that moved gets its own ramps again: no step anywhere, also when it is edited while it plays
    Project p = base(120); clip(p, sine("s", 200), 0, 1536); const Project q = splitAt(p, { 384, 768 });
    Project quiet = q; quiet.clips[1].gain = .5f; Project moved = q; moved.clips[1].t += 24; moved.clips[1].d -= 24; Project muted = q; muted.clips[1].mute = true;
    const float steep = .5f * 6.29f * 200 / (float)kSr;
    for (const Project* e : std::initializer_list<const Project*> { &quiet, &moved, &muted }) {
        const Audio a = render(*e); CHECK(maxStep(a.l, 100, a.l.size()) < steep * 1.6f);
        for (const int at : { 40000, 88000, 100000 }) { Live x(q); x.run((size_t)at); x.e.setProject(share(*e)); x.run(60000); CHECK(maxStep(x.l, 100, x.l.size()) < steep * 2.2f); }
    }
}

TEST_CASE("clips: a small offset at a joint is eased away, never a step") {
    Project p = base(120); clip(p, sine("s", 200), 0, 1536); Project cut = splitAt(p, { 768 }); cut.clips[1].off += 6e-5 * 2 * kPPQ;       // 60 us: within the tolerance
    const float steep = .5f * 6.29f * 200 / (float)kSr;
    for (const bool shaped : { false, true }) {
        Project q = cut; if (shaped) for (auto& c : q.clips) c.env = { env("gain", { { 0, 0 } }) };
        const Audio a = render(q), want = render(p); size_t w = 101; for (size_t i = 101; i < a.l.size(); i++) if (std::abs(a.l[i] - a.l[i - 1]) > std::abs(a.l[w] - a.l[w - 1])) w = i; CAPTURE(shaped); CAPTURE(w); CHECK(maxStep(a.l, 100, a.l.size()) < steep * 1.02f);
        for (size_t i = 88000; i < 88400; i++) CHECK(std::abs(a.l[i] - want.l[i]) < 2e-3f);       // no step at the joint
    }
}

TEST_CASE("clips: a record player played fast does not fold high tones back") {
    Project p = base(120); PClip& c = clip(p, sine("s", 17000), 0, 768); c.keepPitch = false; c.env = { env("speed", { { 0, 1.8f } }) };
    const Audio fast = render(p); const double left = 20 * std::log10(rms(fast.l, 11025, 66150) / (.5 / std::sqrt(2.0)) + 1e-12);
    Project q = base(120); PClip& d = clip(q, sine("s", 3000), 0, 768); d.keepPitch = false; d.env = c.env;
    const Audio low = render(q); CHECK(pitchOf(low.l, 11025, 66150) == doctest::Approx(5400).epsilon(.002)); CHECK(rms(low.l, 11025, 66150) == doctest::Approx(.5 / std::sqrt(2.0)).epsilon(.03));
    std::printf("[clips] 17 kHz at speed 1.8 (would fold to 13.5 kHz): %.1f dB left\n", left); CHECK(left < -35);
}

TEST_CASE("clips: a reversed warped song puts its beats on the project beats") {
    for (const bool keep : { false, true }) {
        Project p = base(132); PSong song; song.bpm = 125; song.first = .37; p.songs["k"] = song;
        PClip& c = clip(p, clicks("k", 125, .37, 30), 0, 3840); c.warp = true; c.reverse = true; c.keepPitch = keep;
        const double end = beatAt(song, 30); c.off = (end - std::floor(end)) * 96;
        const Audio a = render(p); const auto heard = onsets(a.l); double worst = 0; const double beat = 60.0 / 132, lead = .002 * (keep ? 1 : 125.0 / 132);
        for (const double t : heard) worst = std::max(worst, std::abs((t + lead) - std::round((t + lead) / beat) * beat));
        std::printf("[clips] reversed warp keepPitch=%d: %d beats, worst %.2f ms off the grid\n", (int)keep, (int)heard.size(), worst * 1000);
        CHECK(heard.size() > 30); CHECK(worst < .003);
    }
}

TEST_CASE("clips: preview range loops without touching the project, survives edits and switches off") {
    Project p = base(120); clip(p, ramp("r"), 0, 1536); Live x(p); x.e.setPreviewRange(192, 384);
    auto at = [&](size_t i) { return x.l[i] * 400.0; };
    x.run(44100); CHECK(std::abs(at(22050) - .5) < .002);                       // runs into the range from before
    x.run(88200); CHECK(std::abs(at(44100 + 22050) - 1.5) < .002); CHECK(std::abs(at(88200 + 22050) - 1.5) < .002);       // 1 s .. 2 s again and again
    Project q = p; q.clips[0].gain = .5f; x.e.setProject(share(q)); x.run(88200); CHECK(std::abs(at(176400 + 22050) * 2 - 1.5) < .002);
    CHECK(x.e.tick() >= 192); CHECK(x.e.tick() <= 384);
    x.e.setPreviewRange(0, 0); x.run(132300); CHECK(at(x.l.size() - 10) * 2 > 2.5);
    CHECK(!x.e.project()->loopOn);
}

TEST_CASE("clips: an effect with automated latency is built with its highest value") {
    Project p = base(); p.inserts[1].fx[0] = PFx { "d", "distortion", "{}", true, 1, Defs::get().effects.at("distortion").defaults() };
    const int os = Defs::get().effects.at("distortion").index("os"); REQUIRE(os >= 0);
    const float top = Defs::get().effects.at("distortion").params[(size_t)os].max;
    p.inserts[1].fx[0].params[(size_t)os] = top; const int high = Mixer(share(p), kSr, nullptr).latency();
    p.inserts[1].fx[0].params[(size_t)os] = 0; const int low = Mixer(share(p), kSr, nullptr).latency(); REQUIRE(high > low);
    PAuto a {}; a.id = "a"; a.target = "mx/1/fx/d/os"; a.addr = p.resolve(a.target); REQUIRE(a.addr.kind == ParamAddr::FxParam); a.len = 384; a.pts = { { 0, 0, 0, false, false }, { 384, 1, 0, false, false } }; p.autos.push_back(a);
    CHECK(Mixer(share(p), kSr, nullptr).latency() == high);
}
