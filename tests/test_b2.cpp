// ThreadPool, Mixer, Engine, renderOffline. The mixer checks mirror test/engine.test.cjs of the web version.
// Test modules are injected through the mixer's factory hooks, so no real instrument or effect is needed.
#include "doctest.h"
#include "tk/engine.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <limits>
#include <stdexcept>
#include <new>
#include <thread>

namespace tk::detail {
extern std::unique_ptr<Instrument> (*instrumentFactory)(std::string_view);
extern std::unique_ptr<Effect> (*effectFactory)(std::string_view);
extern float parallelThreshold;
}

// counts every allocation on any thread while armed
namespace { std::atomic<bool> armed { false }; std::atomic<int> allocations { 0 };
#ifdef _MSC_VER
void* alignedAlloc(std::size_t a, std::size_t n) { return _aligned_malloc(n, a); } void alignedFree(void* p) { _aligned_free(p); }
#else
void* alignedAlloc(std::size_t a, std::size_t n) { a = std::max(a, alignof(std::max_align_t)); return std::aligned_alloc(a, (n + a - 1) / a * a); } void alignedFree(void* p) { std::free(p); }
#endif
#ifdef _MSC_VER
}
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbghelp.h>
#pragma comment(lib, "dbghelp")
#undef near
#undef far
#undef small
namespace {
void* where[8][24]; std::size_t sizes[8]; std::atomic<int> seen { 0 };
void note(std::size_t n) { const int i = seen++; if (i < 8) { sizes[i] = n; CaptureStackBackTrace(1, 24, where[i], nullptr); } }
void showAllocations() { SymInitialize(GetCurrentProcess(), nullptr, TRUE); SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME); for (int i = 0; i < std::min(8, (int)seen); i++) { std::printf("DIAG alloc %d size %d\n", i, (int)sizes[i]); for (void* p : where[i]) if (p) { alignas(SYMBOL_INFO) char b[sizeof(SYMBOL_INFO) + 600]; auto* s = (SYMBOL_INFO*)b; s->SizeOfStruct = sizeof(SYMBOL_INFO); s->MaxNameLen = 500; DWORD64 d = 0; IMAGEHLP_LINE64 l {}; l.SizeOfStruct = sizeof l; DWORD q = 0; const bool ok = SymFromAddr(GetCurrentProcess(), (DWORD64)p, &d, s), li = SymGetLineFromAddr64(GetCurrentProcess(), (DWORD64)p, &q, &l); std::printf("DIAG    %.150s : %d\n", ok ? s->Name : "?", li ? (int)l.LineNumber : 0); } } }
#else
void note(std::size_t) {} void showAllocations() {}
#endif
void* count(std::size_t n, std::size_t align) { if (armed.load(std::memory_order_relaxed)) { allocations++; note(n); } void* p = align ? alignedAlloc(align, n ? n : 1) : std::malloc(n ? n : 1); if (!p) throw std::bad_alloc(); return p; }
}
void* operator new(std::size_t n) { return count(n, 0); }
void* operator new[](std::size_t n) { return count(n, 0); }
void* operator new(std::size_t n, std::align_val_t a) { return count(n, (std::size_t)a); }
void* operator new[](std::size_t n, std::align_val_t a) { return count(n, (std::size_t)a); }
void* operator new(std::size_t n, const std::nothrow_t&) noexcept { if (armed.load(std::memory_order_relaxed)) { allocations++; note(n); } return std::malloc(n ? n : 1); }
void* operator new[](std::size_t n, const std::nothrow_t& t) noexcept { return operator new(n, t); }
void operator delete(void* p, const std::nothrow_t&) noexcept { std::free(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { std::free(p); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
void operator delete(void* p, std::align_val_t) noexcept { alignedFree(p); }
void operator delete[](void* p, std::align_val_t) noexcept { alignedFree(p); }
void operator delete(void* p, std::size_t, std::align_val_t) noexcept { alignedFree(p); }
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept { alignedFree(p); }

using namespace tk;
namespace {
ParamDef param(const char* id, float min, float max, float def) { ParamDef d; d.id = d.name = id; d.min = min; d.max = max; d.def = def; return d; }
ModuleDef module(const char* id, std::vector<ParamDef> p) { ModuleDef d; d.id = d.name = id; d.params = std::move(p); return d; }
const ModuleDef kConst = module("tst", { param("g", 0, 1, 1) }), kSine = module("sine", { param("g", 0, 1, 1) });
const ModuleDef kGain = module("dc", { param("a", -2, 2, .5f) }), kLat = module("lat", { param("frames", 0, 4000, 100) }), kDuck = module("sub", { param("sc", 0, 16, 0) }), kEcho = module("echo", { param("fb", 0, 1, .5f) });

/** constant vel (like the ConstantSource of the web test) or a sine per note */
struct TestInst final : Instrument {
    struct V { bool on = false; int64_t id = 0; float vel = 0, key = 0; double ph = 0; } v_[16]; bool sine; double sr = 44100;
    TestInst(const ModuleDef& d, bool s) : Instrument(d), sine(s) {}
    void prepare(double r) override { sr = r; }
    void noteOn(const Note& n) override { for (auto& x : v_) if (!x.on) { x = { true, n.id, n.vel, n.key, 0 }; return; } }
    void noteOff(int64_t id) override { for (auto& x : v_) if (x.id == id) x.on = false; }
    void kill(int64_t id) override { for (auto& x : v_) if (id < 0 || x.id == id) x.on = false; }
    void render(float* l, float* r, int n) override { for (auto& x : v_) if (x.on) for (int k = 0; k < n; k++) { const float s = (sine ? (float)std::sin(x.ph) : 1.f) * x.vel * v[0]; x.ph += 6.283185307 * keyFreq(x.key) / sr; l[k] += s; r[k] += s; } }
    bool active() const override { for (auto& x : v_) if (x.on) return true; return false; }
};
struct Gain final : Effect {
    Smooth g; Gain() : Effect(kGain) { g.snap(.5f); }
    void prepare(double sr) override { g.time(.002, sr); }
    static int offlineSettled, onlineSettled; bool offline = false, prepared = false;
    void setOffline(bool o) override { CHECK(!prepared); offline = o; }
    void settle() override { (offline ? offlineSettled : onlineSettled)++; prepared = true; }
    void setParam(int i, float x, bool now) override { Effect::setParam(i, x, now); now ? g.snap(x) : g.set(x); }
    void process(float* l, float* r, int n, const float*, const float*) override { for (int k = 0; k < n; k++) { const float a = g.next(); l[k] *= a; r[k] *= a; } }
};
int Gain::offlineSettled = 0, Gain::onlineSettled = 0;
struct Latency final : Effect {
    Delay l_, r_; Latency() : Effect(kLat) {}
    void prepare(double) override { l_.prepare(4096); r_.prepare(4096); }
    int latency() const override { return (int)v[0]; }
    void process(float* l, float* r, int n, const float*, const float*) override { const int d = (int)v[0]; for (int k = 0; k < n; k++) { l_.push(l[k]); r_.push(r[k]); l[k] = l_.at(d); r[k] = r_.at(d); } }
};
struct Subtract final : Effect {      // input minus sidechain: silent only if both arrive aligned
    Subtract() : Effect(kDuck) {}
    void prepare(double) override {}
    void process(float* l, float* r, int n, const float* sl, const float* sr) override { if (sl) for (int k = 0; k < n; k++) { l[k] -= sl[k]; r[k] -= sr[k]; } }
};
struct Echo final : Effect {
    Delay l_, r_; int calls = 0; static std::atomic<int> processed; Echo() : Effect(kEcho) {}
    void prepare(double) override { l_.prepare(5000); r_.prepare(5000); }
    double tail() const override { return 1; }
    void process(float* l, float* r, int n, const float*, const float*) override { processed += n; for (int k = 0; k < n; k++) { l[k] += v[0] * l_.at(4409); r[k] += v[0] * r_.at(4409); l_.push(l[k]); r_.push(r[k]); } }
};
std::atomic<int> Echo::processed { 0 };

std::unique_ptr<Instrument> testInstrument(std::string_view id) {
    if (id == "tst") return std::make_unique<TestInst>(kConst, false);
    if (id == "sine") return std::make_unique<TestInst>(kSine, true);
    return makeInstrument(id);
}
std::unique_ptr<Effect> testEffect(std::string_view id) {
    if (id == "dc") return std::make_unique<Gain>();
    if (id == "lat") return std::make_unique<Latency>();
    if (id == "sub") return std::make_unique<Subtract>();
    if (id == "echo") return std::make_unique<Echo>();
    return makeEffect(id);
}
struct Hooks { Hooks() { detail::instrumentFactory = testInstrument; detail::effectFactory = testEffect; } } hooks;
/** every block goes through the pool, however little there is to do */
struct AlwaysParallel { const float was = detail::parallelThreshold; AlwaysParallel() { detail::parallelThreshold = 0; } ~AlwaysParallel() { detail::parallelThreshold = was; } };

PChannel channel(const char* type, int insert, const char* id = "c1") {
    PChannel c {}; c.id = id; c.name = id; c.type = type; c.vol = .8f; c.insert = insert; c.arpOct = 1;
    if (std::string_view(type) == "tst" || std::string_view(type) == "sine") c.params = { 1 };
    else if (const auto i = Defs::get().instruments.find(type); i != Defs::get().instruments.end()) c.params = i->second.defaults();
    return c;
}
PNote note(double t, double d, float key, float vel) { PNote n {}; n.t = t; n.d = d; n.key = key; n.vel = vel; return n; }
PFx fx(const char* type, std::vector<float> params, bool on = true, float mix = 1) { PFx f {}; f.id = std::string("f") + type; f.type = type; f.params = std::move(params); f.on = on; f.mix = mix; return f; }
/** one pattern of one bar (2 s at 120 BPM) with one held note, 17 inserts as in the web version */
Project base(const char* type = "tst") {
    Project p; p.tempo = 120; p.tracks.resize(4);
    for (int i = 0; i < 17; i++) { PInsert m {}; m.vol = .8f; m.width = 1; m.fx.resize(8); if (i) m.sends[0] = .8f; p.inserts.push_back(m); }
    p.channels.push_back(channel(type, 0));
    PPattern pt {}; pt.id = "p1"; pt.len = 384; pt.notes = { { note(0, 384, 60, .5f) } }; p.patterns.push_back(pt);
    return p;
}
ProjectPtr share(const Project& p) { return std::make_shared<const Project>(p); }
Audio render(const Project& p, int workers = 0, int pattern = 0, double tail = 0) { RenderOptions o; o.workers = workers; o.pattern = pattern; o.tail = tail; return renderOffline(share(p), o); }
float at(const Audio& a, double t) { return a.l[(size_t)std::llround(t * a.sampleRate)]; }
bool near(float a, float b, float e = .02f) { return std::abs(a - b) < e; }
float maxDiff(const Audio& a, const Audio& b) { float m = a.l.size() == b.l.size() ? 0.f : 1e9f; for (size_t i = 0; i < std::min(a.l.size(), b.l.size()); i++) m = std::max({ m, std::abs(a.l[i] - b.l[i]), std::abs(a.r[i] - b.r[i]) }); return m; }
bool same(const Audio& a, const Audio& b) { return a.l.size() == b.l.size() && !a.l.empty() && !std::memcmp(a.l.data(), b.l.data(), a.l.size() * 4) && !std::memcmp(a.r.data(), b.r.data(), a.r.size() * 4); }
float peak(const std::vector<float>& x) { float m = 0; for (float v : x) m = std::max(m, std::abs(v)); return m; }

/** several channels, inserts, sends, a sidechain, effects and latencies */
Project busy() {
    Project p = base("supersaw"); p.channels.clear(); p.patterns[0].notes.clear();
    const char* types[] = { "supersaw", "sine", "sine", "supersaw", "tst", "sine" };
    for (int c = 0; c < 6; c++) {
        auto ch = channel(types[c], 1 + c, ("c" + std::to_string(c)).c_str()); ch.pan = -.5f + .2f * (float)c; ch.vol = .5f; if (c == 1 || c == 2) ch.cut = 1; p.channels.push_back(ch);
        std::vector<PNote> n; for (int k = 0; k < 8; k++) n.push_back(note(k * 48 + c * 5, 20 + c * 7, 40 + c * 5 + k, .6f)); p.patterns[0].notes.push_back(n);
    }
    p.inserts[1].fx[0] = fx("echo", { .4f }); p.inserts[1].eqL = 4; p.inserts[1].eqH = -3;
    p.inserts[2].fx[0] = fx("lat", { 300 }); p.inserts[2].width = .3f; p.inserts[2].sends[7] = .6f;
    p.inserts[3].fx[2] = fx("dc", { .7f }, true, .5f); p.inserts[3].pan = .4f; p.inserts[3].sends[7] = .6f;
    p.inserts[4].fx[0] = fx("sub", { 1 }); p.inserts[4].eqM = 6;
    p.inserts[7].fx[0] = fx("lat", { 64 }); p.inserts[7].fx[1] = fx("echo", { .5f });
    p.inserts[0].fx[0] = fx("dc", { .8f });
    return p;
}
}

TEST_CASE("mixer: fx, mix, bypass, sends, mute, cycle, solo") {
    Project p = base(); auto value = [&] { return at(render(p), 1); };
    const float lv = value(); CHECK(near(lv, .5f));
    p.inserts[0].fx[0] = fx("dc", { .5f }); CHECK(near(value(), lv / 2));
    p.inserts[0].fx[0].mix = .5f; CHECK(near(value(), lv * .75f));
    p.inserts[0].fx[0].on = false; CHECK(near(value(), lv));
    p.channels[0].insert = 1; p.inserts[1].sends[2] = .8f; CHECK(near(value(), lv * 2, .04f));
    p.inserts[2].mute = true; CHECK(near(value(), lv));
    p.inserts[2].mute = false; p.inserts[2].sends[1] = .8f; { const float v = value(); CHECK(std::isfinite(v)); CHECK(near(v, lv)); }   // both edges of the cycle are dropped
    p.inserts[2].sends.erase(1); p.inserts[1].sends.erase(2); p.inserts[5].solo = true; CHECK(near(value(), 0));
    p.inserts[5].solo = false; p.inserts[1].solo = true; CHECK(near(value(), lv));
    p.inserts[1].solo = false; p.channels[0].mute = true; CHECK(near(value(), 0));
    p.channels[0].mute = false; p.channels.push_back(channel("tst", 0, "c2")); p.patterns[0].notes.push_back({}); p.channels[1].solo = true; CHECK(near(value(), 0));
}

TEST_CASE("mixer: audio clip with offset, gain, fade and length") {
    Project p = base(); p.patterns[0].notes.clear();
    auto s = std::make_shared<Sample>(); s->id = "dc"; s->sampleRate = 44100; s->ch[0].assign(88200, .5f); p.samples["dc"] = s;
    PClip c {}; c.type = PClip::Audio; c.ref = -1; c.sample = "dc"; c.t = 96; c.d = 192; c.gain = 1; c.fadeIn = 48; c.rate = 1; p.clips.push_back(c);
    const Audio a = render(p, 0, -1);
    CHECK(near(at(a, .45), 0)); CHECK(near(at(a, .625), .25f, .04f)); CHECK(near(at(a, 1), .5f)); CHECK(near(at(a, 1.45), .5f)); CHECK(near(at(a, 1.52), 0));
    p.clips[0].off = 24; p.clips[0].fadeIn = 0; p.clips[0].fadeOut = 96; p.clips[0].gain = .5f; const Audio b = render(p, 0, -1);
    CHECK(near(at(b, .75), .25f)); CHECK(near(at(b, 1.25), .125f)); CHECK(at(b, .4999) == 0); CHECK(near(at(b, .5 + .0031), .25f));
}

TEST_CASE("mixer: latency is compensated between inserts (null test)") {
    Project p = base("sine"); p.channels[0].insert = 1;
    p.inserts[1].sends.clear(); p.inserts[1].sends[2] = .8f; p.inserts[1].sends[3] = .8f;
    p.inserts[3].fx[0] = fx("dc", { -1 });
    p.inserts[2].fx[0] = fx("lat", { 0 }); CHECK(peak(render(p).l) == 0);
    p.inserts[2].fx[0] = fx("lat", { 300 }); CHECK(peak(render(p).l) == 0);
    Mixer m(share(p), 44100, nullptr); CHECK(m.latency() == 300);
    p.inserts[2].fx[0].mix = .5f; CHECK(peak(render(p).l) < 1e-6f);        // dry path delayed like the wet one
    p.inserts[2].fx[0].on = false; CHECK(peak(render(p).l) == 0);

    Project q = base("sine"); q.channels[0].insert = 1; const Audio plain = render(q);
    q.inserts[1].fx[0] = fx("lat", { 500 }); q.inserts[0].fx[3] = fx("lat", { 37 });
    CHECK(maxDiff(plain, render(q)) == 0);                                   // audio starts at frame 0
}

TEST_CASE("mixer: sidechain is aligned, loops are refused") {
    Project p = base("sine"); p.channels[0].insert = 1; p.channels.push_back(channel("sine", 2, "c2")); p.patterns[0].notes.push_back({ note(0, 384, 60, .5f) });
    p.inserts[2].fx[1] = fx("sub", { 1 });
    CHECK(peak(render(p).l) > .2f);                  // the source itself is still heard
    p.inserts[1].sends.clear();                       // now only insert 2 minus sidechain
    CHECK(peak(render(p).l) < 1e-6f);
    p.inserts[1].fx[0] = fx("lat", { 200 }); CHECK(peak(render(p).l) < 1e-6f);     // source later than the input
    p.inserts[1].fx[0] = {}; p.inserts[2].fx[0] = fx("lat", { 200 }); CHECK(peak(render(p).l) < 1e-6f);   // input later than the source
    p.inserts[1].fx[0] = fx("sub", { 2 });            // mutual sidechain: one of them is refused, nothing blows up
    const Audio a = render(p); CHECK(std::isfinite(peak(a.l))); CHECK(peak(a.l) < 2);
}

TEST_CASE("mixer: effects sleep after their tail, instruments and pool results are independent of workers") {
    const AlwaysParallel parallel;
    Project p = base(); p.channels[0].insert = 1; p.inserts[1].fx[0] = fx("echo", { .5f }); p.patterns[0].notes = { { note(0, 24, 60, .5f) } }; p.patterns[0].len = 1920;
    Echo::processed = 0; const Audio a = render(p);
    CHECK(Echo::processed < (int)a.l.size() / 2); CHECK(near(at(a, .3), .1875f, .001f));            // third repeat still there

    const Project q = busy(); const Audio one = render(q, 0, 0, 1);
    CHECK(peak(one.l) > .05f);
    for (int w : { 1, 3, 7 }) for (int k = 0; k < 3; k++) CHECK(same(one, render(q, w, 0, 1)));
}

TEST_CASE("mixer: effects are told about offline rendering and settled once") {
    Project p = base(); p.inserts[0].fx[0] = fx("dc", { .5f });
    Gain::offlineSettled = Gain::onlineSettled = 0; render(p); CHECK(Gain::offlineSettled == 1); CHECK(Gain::onlineSettled == 0);
    Mixer live(share(p), 44100, nullptr); CHECK(Gain::onlineSettled == 1);
}

TEST_CASE("renderOffline: range, tail and cancel") {
    Project p = base(); RenderOptions o; o.pattern = 0; o.tail = 0; o.workers = 0;
    CHECK(renderOffline(share(p), o).l.size() == 88200);
    o.from = 96; o.to = 192; CHECK(renderOffline(share(p), o).l.size() == 22050);
    o = {}; o.pattern = 0; o.tail = 3; o.workers = 0; CHECK(renderOffline(share(p), o).l.size() == 88200);        // silent tail is trimmed
    int calls = 0; o.progress = [&](double) { return ++calls < 2; }; CHECK(renderOffline(share(p), o).l.empty()); CHECK(calls == 2);
}

namespace {
struct Out { std::vector<float> l, r; void run(Engine& e, int frames, int block = 128) { const size_t s = l.size(); l.resize(s + (size_t)frames); r.resize(s + (size_t)frames); for (int k = 0; k < frames; k += block) e.process(&l[s + (size_t)k], &r[s + (size_t)k], std::min(block, frames - k)); } };
ParamAddr addr(ParamAddr::Kind k, int a, int b = 0, int c = 0) { ParamAddr p; p.kind = k; p.a = a; p.b = b; p.c = c; return p; }
}

TEST_CASE("engine: transport, live notes, parameters, swap and stop") {
    const AlwaysParallel parallel;
    Project p = base(); p.channels[0].insert = 1; p.inserts[1].fx[0] = fx("echo", { .6f });
    Engine e(44100, 2); Out o; o.run(e, 500); CHECK(peak(o.l) == 0);
    e.setProject(share(p)); o = {}; o.run(e, 1000); CHECK(peak(o.l) == 0); CHECK(!e.playing());

    Note n { 7, 60, .5f, 0, 0 }; e.noteOn(0, n); o = {}; o.run(e, 2000, 333); CHECK(near(o.l[100], .5f)); { const auto m = e.peak(0); CHECK(m.l > .4f); CHECK(m.r > .4f); } CHECK(e.peak(1).l > .4f);
    e.noteOff(0, 7); o = {}; o.run(e, 10000); CHECK(o.l[100] == 0); CHECK(peak(o.l) > .2f);      // only the echo rings

    o = {}; o.run(e, 44100); e.play(); CHECK(e.playing()); o = {}; o.run(e, 22050); CHECK(near(o.l[1000], .5f)); CHECK(e.tick() == doctest::Approx(96).epsilon(.01));
    e.setParam(addr(ParamAddr::ChVol, 0), 0); o = {}; o.run(e, 4410); CHECK(near(o.l[0], .5f + .6f * .5f * 1.6f, .5f)); CHECK(o.l.back() < o.l[0]);
    e.setParam(addr(ParamAddr::ChVol, 0), .8f);

    // swapping the project keeps the transport and does not click
    Project q = p; q.inserts[0].vol = .4f; const double before = e.tick(); e.setProject(share(q)); o = {}; o.run(e, 4410);
    CHECK(e.playing()); CHECK(e.tick() > before); CHECK(e.project()->inserts[0].vol == .4f);
    float step = 0; for (size_t i = 1; i < 1300; i++) step = std::max(step, std::abs(o.l[i] - o.l[i - 1])); CHECK(step < .02f);

    e.seek(192); o = {}; o.run(e, 128); CHECK(e.tick() >= 192); CHECK(e.tick() < 200);
    e.noteOn(0, n); o = {}; o.run(e, 8000);
    e.stop(); CHECK(!e.playing()); o = {}; o.run(e, 30000); CHECK(peak(o.l) > .05f);              // voices stop, tails ring
    o = {}; o.run(e, 44100 * 5); o = {}; o.run(e, 1000); CHECK(peak(o.l) < 1e-3f);
    CHECK(e.load() > 0);

    e.setMode(Sequencer::Song); e.play(); o = {}; o.run(e, 100000); CHECK(!e.playing()); CHECK(e.tick() == 0);   // song end stops the transport
}

TEST_CASE("engine and mixer: process() does not allocate") {
    const AlwaysParallel parallel;
    Project p = busy(); PAuto a {}; a.id = "a"; a.target = "mx/3/vol"; a.addr = addr(ParamAddr::InsVol, 3); a.addr.def = param("vol", 0, 1, .8f); a.len = 384; a.pts = { { 0, .2f, 0, false, false }, { 384, .9f, 0, false, false } };
    p.autos.push_back(a); PClip c {}; c.type = PClip::Auto; c.ref = 0; c.d = 384; p.clips.push_back(c);
    PClip k {}; k.type = PClip::Pattern; k.ref = 0; k.d = 768; k.track = 1; p.clips.push_back(k);
    auto s = std::make_shared<Sample>(); s->id = "n"; s->ch[0].assign(30000, .1f); p.samples["n"] = s;
    PClip u {}; u.type = PClip::Audio; u.ref = -1; u.sample = "n"; u.t = 48; u.d = 100; u.gain = 1; u.rate = 1; u.track = 2; u.insert = 5; p.clips.push_back(u);
    for (int workers : { 0, 3 }) {
        Engine e(44100, workers); e.setMode(Sequencer::Song); e.setProject(share(p)); e.setLoop(true); e.play();
        std::vector<float> l(4096), r(4096); allocations = 0; float top = 0;
        for (int i = 0; i < 400; i++) {
            if (i == 100) e.noteOn(0, { 1, 50, .7f, 0, 0 });
            if (i == 120) e.noteOff(0, 1);
            if (i == 130) e.setParam(addr(ParamAddr::FxParam, 4, 0, 0), 2);      // rewire the sidechain
            if (i == 150) e.setProject(share(p));
            if (i == 200) e.seek(300);
            if (i == 300) e.stop();
            if (i == 320) e.play();
            armed = true; e.process(l.data(), r.data(), 512); armed = false;
            for (float x : l) top = std::max(top, std::abs(x));
        }
        showAllocations(); CHECK(allocations.load() == 0); CHECK(top > .05f); CHECK(std::isfinite(top));
    }
}

TEST_CASE("engine: stress with project swaps while processing") {
    const AlwaysParallel parallel;
    const Project a = busy(); Project b = busy(); b.inserts.resize(9); b.channels.resize(3); b.patterns[0].notes.resize(3); b.inserts[2].fx[0] = {};
    const ProjectPtr list[] = { share(a), share(b), share(base()) };
    Engine e(48000, 3); std::atomic<bool> quit { false }; std::atomic<bool> finite { true }; std::atomic<int> blocks { 0 };
    std::thread audio([&] { float l[700], r[700]; for (int i = 0; !quit; i++) { const int n = 1 + i * 37 % 700; e.process(l, r, n); for (int k = 0; k < n; k++) if (!std::isfinite(l[k]) || !std::isfinite(r[k])) finite = false; blocks++; } });
    for (int i = 0; i < 150; i++) {
        e.setProject(list[i % 3]); e.play(); e.noteOn(0, { i, 40.f + (float)(i % 30), .7f, 0, 0 }); e.setParam(addr(ParamAddr::InsVol, 1), .5f + .002f * (float)i);
        if (i % 7 == 0) e.stop();
        if (i % 11 == 0) e.seek(i % 384);
        if (i % 5 == 0) e.setMode(i % 10 ? Sequencer::Pattern : Sequencer::Song);
        (void)e.peak(0); (void)e.tick(); (void)e.playing(); (void)e.load(); e.noteOff(0, i);
        const int seen = blocks; while (blocks < seen + (i % 4)) std::this_thread::yield();
    }
    quit = true; audio.join(); CHECK(finite); CHECK(blocks > 50);
}

TEST_CASE("demo song renders identically with any worker count" * doctest::skip(!std::filesystem::exists(assetsDir() + "/demos/nachtfahrt.json"))) {
    const auto p = Project::loadFile(assetsDir() + "/demos/nachtfahrt.json");
    RenderOptions o; o.to = 4 * p->barTicks(); o.tail = 1; o.workers = 0; const Audio a = renderOffline(p, o); const Audio again = renderOffline(p, o); o.workers = 3; const Audio b = renderOffline(p, o);
    CHECK(peak(a.l) > .05f); CHECK(peak(a.l) < 4); CHECK(same(a, again)); CHECK(same(a, b));
}

/* ---------- editing while playing ---------- */
namespace {
/** busy() as a song: automation, pattern clips, an audio clip, arpeggio and echo */
Project song() {
    Project p = busy(); p.channels[3].arpMode = 1; p.channels[3].arpRate = 3; p.channels[3].arpGate = .8f; p.channels[1].echoN = 2; p.channels[1].echoTime = 36; p.channels[1].echoFb = .5f;
    PAuto a {}; a.id = "a"; a.target = "mx/3/vol"; a.addr = addr(ParamAddr::InsVol, 3); a.addr.def = param("vol", 0, 1, .8f); a.len = 768; a.pts = { { 0, .2f, 0, false, false }, { 768, .9f, 0, false, false } }; p.autos.push_back(a);
    PClip k {}; k.type = PClip::Pattern; k.ref = 0; k.d = 1536; p.clips.push_back(k);
    PClip c {}; c.type = PClip::Auto; c.ref = 0; c.d = 768; c.track = 1; p.clips.push_back(c);
    auto s = std::make_shared<Sample>(); s->id = "n"; s->ch[0].resize(200000); for (size_t i = 0; i < s->ch[0].size(); i++) s->ch[0][i] = .2f * (float)std::sin((double)i * .03); p.samples["n"] = s;
    PClip u {}; u.type = PClip::Audio; u.ref = -1; u.sample = "n"; u.t = 24; u.d = 700; u.gain = 1; u.rate = 1; u.track = 2; u.insert = 5; p.clips.push_back(u);
    return p;
}
/** plays `p` in song mode and calls edit() before the block `at` */
std::vector<float> session(const Project& p, int blocks, int at = -1, const std::function<void(Engine&)>& edit = {}) {
    Engine e(44100, 0); e.setMode(Sequencer::Song); e.setProject(share(p)); e.play();
    std::vector<float> out((size_t)blocks * 256); float r[128];
    for (int i = 0; i < blocks; i++) { if (i == at) edit(e); e.process(&out[(size_t)i * 256], r, 128); std::copy(r, r + 128, &out[(size_t)i * 256 + 128]); }
    return out;
}
/** left channel only */
std::vector<float> left(const std::vector<float>& x) { std::vector<float> l; for (size_t i = 0; i < x.size(); i += 256) l.insert(l.end(), x.begin() + (std::ptrdiff_t)i, x.begin() + (std::ptrdiff_t)i + 128); return l; }
bool bits(const std::vector<float>& a, const std::vector<float>& b, size_t from = 0) { return a.size() == b.size() && !std::memcmp(a.data() + from, b.data() + from, (a.size() - from) * sizeof(float)); }
float maxStep(const std::vector<float>& x, size_t a, size_t b) { float m = 0; for (size_t i = a + 1; i < b; i++) m = std::max(m, std::abs(x[i] - x[i - 1])); return m; }
}

TEST_CASE("edit: setProject with an identical project is bit-identical") {
    const Project p = song();
    Project q = p; q.samples["n"] = std::make_shared<Sample>(*p.samples.at("n"));       // as after loading the file again
    const auto plain = session(p, 700);
    CHECK(peak(plain) > .05f);
    for (int at : { 1, 101, 350 }) CHECK(bits(plain, session(p, 700, at, [&](Engine& e) { e.setProject(share(q)); })));
    CHECK(bits(plain, session(p, 700, 200, [&](Engine& e) { e.setProject(share(q)); e.setProject(share(p)); })));
}

TEST_CASE("edit: moving a clip far ahead does not change what plays now") {
    Project p = song(); PClip k = p.clips[0]; k.t = 6144; k.d = 384; p.clips.push_back(k);
    Project q = p; q.clips.back().t = 9216;
    CHECK(bits(session(p, 700), session(p, 700, 150, [&](Engine& e) { e.setProject(share(q)); })));
}

TEST_CASE("edit: a mute click fades within 20 ms and leaves the other channels bit-identical") {
    Project p = base(); p.channels[0].insert = 1; p.channels.push_back(channel("sine", 2, "c2")); p.patterns[0].notes.push_back({ note(0, 384, 72, .3f) });
    PClip k {}; k.type = PClip::Pattern; k.d = 384; p.clips.push_back(k);
    Project muted = p; muted.channels[0].mute = true;
    const auto reference = left(session(muted, 300)), got = left(session(p, 300, 100, [&](Engine& e) { e.setProject(share(muted)); }));
    const size_t at = 100 * 128, done = at + 882;
    CHECK(std::equal(got.begin() + (std::ptrdiff_t)done, got.end(), reference.begin() + (std::ptrdiff_t)done));
    CHECK(got[at + 100] != reference[at + 100]);
    CHECK(maxStep(got, at - 64, done) < maxStep(reference, at, done) + .5f / 600);
    // the same for muting an insert, and back on: the held note is still there
    Project im = p; im.inserts[1].mute = true;
    const auto plain = left(session(p, 300));
    const auto back = left(session(p, 300, 100, [&](Engine& e) { e.setProject(share(im)); float l[128], r[128]; for (int i = 0; i < 20; i++) e.process(l, r, 128); e.setProject(share(p)); }));
    // the 20 blocks processed inside the edit are not captured
    CHECK(std::equal(back.begin() + 110 * 128, back.begin() + 250 * 128, plain.begin() + 130 * 128));
}

TEST_CASE("edit: effect tails survive a note edit, deleted notes end") {
    Project p = base("sine"); p.channels[0].insert = 1; p.inserts[1].fx[0] = fx("echo", { .7f }); p.patterns[0].len = 1536; p.patterns[0].notes = { { note(0, 48, 60, .5f) } };
    PClip k {}; k.type = PClip::Pattern; k.d = 1536; p.clips.push_back(k);
    Project q = p; q.patterns[0].notes[0].push_back(note(768, 48, 64, .5f));
    const auto plain = left(session(p, 250)), edited = left(session(p, 250, 120, [&](Engine& e) { e.setProject(share(q)); }));
    CHECK(peak({ plain.begin() + 150 * 128, plain.end() }) > .02f); CHECK(bits(plain, edited));

    Project held = base("sine"); held.patterns[0].notes = { { note(0, 384, 60, .5f) } }; held.clips.push_back(k);
    Project longer = held; longer.patterns[0].notes[0][0].vel = .5f; longer.patterns[0].notes[0].push_back(note(1200, 24, 64, .5f));
    CHECK(bits(session(held, 300), session(held, 300, 100, [&](Engine& e) { e.setProject(share(longer)); })));    // the sounding note stays
    Project gone = held; gone.patterns[0].notes[0].clear();
    const auto cut = left(session(held, 300, 100, [&](Engine& e) { e.setProject(share(gone)); }));
    CHECK(peak({ cut.begin(), cut.begin() + 100 * 128 }) > .4f); CHECK(peak({ cut.begin() + 110 * 128, cut.end() }) == 0);
    Project away = held; away.clips[0].t = 768;                                                                   // the clip moved away: note off
    const auto moved = left(session(held, 300, 100, [&](Engine& e) { e.setProject(share(away)); }));
    CHECK(peak({ moved.begin() + 110 * 128, moved.begin() + 200 * 128 }) == 0);
}

TEST_CASE("edit: an unchanged audio clip plays on without a gap") {
    Project p = base("sine"); p.patterns[0].notes = { {} };
    auto s = std::make_shared<Sample>(); s->id = "dc"; s->ch[0].assign(400000, .25f); p.samples["dc"] = s;
    PClip c {}; c.type = PClip::Audio; c.ref = -1; c.sample = "dc"; c.d = 768; c.gain = 1; c.rate = 1; p.clips.push_back(c);
    Project q = p; q.channels.push_back(channel("sine", 3, "c2")); q.patterns[0].notes.push_back({}); q.inserts[2].fx[0] = fx("dc", { .5f });
    PClip other = c; other.t = 3000; q.clips.insert(q.clips.begin(), other);           // indices shift
    const auto out = left(session(p, 300, 100, [&](Engine& e) { e.setProject(share(q)); }));
    for (size_t i = 100 * 128 - 500; i < 200 * 128; i++) REQUIRE(out[i] == .25f);
}

TEST_CASE("edit: adding and removing channels and effects makes no step") {
    Project p = base("sine"); p.channels[0].insert = 1; p.patterns[0].notes = { { note(0, 3000, 60, .5f) } }; p.patterns[0].len = 3072;
    PClip k {}; k.type = PClip::Pattern; k.d = 3072; p.clips.push_back(k);
    auto withFx = p; withFx.inserts[1].fx[0] = fx("dc", { .4f });
    auto withLatency = withFx; withLatency.inserts[1].fx[1] = fx("lat", { 300 });
    auto swapped = withLatency; std::swap(swapped.inserts[1].fx[0], swapped.inserts[1].fx[1]);
    auto two = p; two.channels.push_back(channel("sine", 2, "c2")); two.patterns[0].notes.push_back({ note(96, 2000, 67, .3f) });
    auto moved = p; moved.channels[0].insert = 4;
    auto replaced = p; replaced.channels[0].data = "{\"x\":1}";
    const Project* steps[] = { &withFx, &p, &withFx, &withLatency, &swapped, &withFx, &two, &p, &moved, &p, &replaced, &p };
    Engine e(44100, 0); e.setMode(Sequencer::Song); e.setProject(share(p)); e.play();
    std::vector<float> l, r(128); auto run = [&](int blocks) { for (int i = 0; i < blocks; i++) { l.resize(l.size() + 128); e.process(&l[l.size() - 128], r.data(), 128); } };
    run(60);
    for (const Project* next : steps) { e.setProject(share(*next)); run(25); }
    // the steepest the two sines and a 30 ms fade can be
    const float slope = 6.2832f / 44100 * (.5f * 261.7f + .3f * 392) + .5f / 1300;
    CHECK(peak(l) > .4f); CHECK(maxStep(l, 1000, l.size()) < slope * 1.05f);
}

namespace {
/** one random edit of the kind a user makes */
void mutate(Project& p, Rng& rng, int serial) {
    auto pick = [&](size_t n) { return n ? (size_t)(rng.next() * (double)n) % n : 0; };
    auto& notes = p.patterns[0].notes; const size_t c = pick(p.channels.size()); const size_t i = 1 + pick(p.inserts.size() - 1);
    switch ((int)pick(16)) {
        case 0: if (c < notes.size()) notes[c].push_back(note((double)pick(380), 10 + (double)pick(200), 40 + (float)pick(40), .5f)); std::stable_sort(notes[c].begin(), notes[c].end(), [](auto& a, auto& b) { return a.t < b.t; }); break;
        case 1: if (!notes[c].empty()) notes[c].erase(notes[c].begin() + (std::ptrdiff_t)pick(notes[c].size())); break;
        case 2: if (!p.clips.empty()) { auto& k = p.clips[pick(p.clips.size())]; k.t = (double)pick(8) * 96; } break;
        case 3: if (p.channels.size() < 9) { p.channels.push_back(channel(rng.next() < .5 ? "sine" : "supersaw", (int)i, ("n" + std::to_string(serial)).c_str())); notes.push_back({ note((double)pick(300), 80, 60, .5f) }); } break;
        case 4: if (p.channels.size() > 1) { p.channels.erase(p.channels.begin() + (std::ptrdiff_t)c); notes.erase(notes.begin() + (std::ptrdiff_t)c); } break;
        case 5: { const char* t[] = { "dc", "lat", "echo", "sub" }; const size_t q = pick(4); auto f = fx(t[q], { q == 1 ? (float)pick(500) : q == 3 ? (float)pick(8) : .5f }, rng.next() < .8); f.id += std::to_string(serial); p.inserts[i].fx[pick(3)] = f; break; }
        case 6: p.inserts[i].fx[pick(3)] = {}; break;
        case 7: std::swap(p.inserts[i].fx[0], p.inserts[i].fx[pick(3)]); break;
        case 8: p.channels[c].mute = !p.channels[c].mute; break;
        case 9: p.inserts[i].solo = !p.inserts[i].solo && rng.next() < .3; p.inserts[i].mute = rng.next() < .3; break;
        case 10: p.channels[c].insert = (int)pick(p.inserts.size()); break;
        case 11: if (rng.next() < .5) p.inserts[i].sends[(int)(1 + pick(8))] = .5f; else if (!p.inserts[i].sends.empty()) p.inserts[i].sends.erase(p.inserts[i].sends.begin()); break;
        case 12: p.channels[c].data = "{\"v\":" + std::to_string(serial) + "}"; p.channels[c].vol = .3f + (float)rng.next() * .5f; p.inserts[i].eqM = (float)pick(12) - 6; p.inserts[i].width = (float)rng.next(); break;
        case 13: p.tempo = 90 + (double)pick(80); if (!p.autos.empty()) p.autos[0].pts[0].v = (float)rng.next(); break;
        case 14: if (!p.clips.empty() && rng.next() < .5) p.clips.erase(p.clips.begin() + (std::ptrdiff_t)pick(p.clips.size())); else { PClip u {}; u.type = PClip::Audio; u.ref = -1; u.sample = "n"; u.t = (double)pick(400); u.d = 200; u.gain = .5f; u.rate = 1; u.insert = (int)i; p.clips.push_back(u); } break;
        default: p.tracks[pick(p.tracks.size())].mute = rng.next() < .3; if (rng.next() < .2) p.autos.clear(), std::erase_if(p.clips, [](const PClip& k) { return k.type == PClip::Auto; }); break;
    }
}
}

TEST_CASE("edit: 500 random edits while the audio thread plays") {
    const AlwaysParallel parallel;
    Project p = song(); Rng rng(7);
    Engine e(44100, 3); e.setMode(Sequencer::Song); e.setLoop(true); e.setProject(share(p)); e.play();
    std::atomic<bool> quit { false }, finite { true }; std::atomic<int> blocks { 0 }; std::atomic<float> top { 0 };
    std::thread audio([&] { float l[512], r[512]; for (int i = 0; !quit; i++) { const int n = 1 + i * 53 % 512; e.process(l, r, n); for (int k = 0; k < n; k++) { if (!std::isfinite(l[k]) || !std::isfinite(r[k])) finite = false; if (std::abs(l[k]) > top) top = std::abs(l[k]); } blocks++; } });
    for (int i = 0; i < 500; i++) {
        if (i % 90 == 89) p = song();
        mutate(p, rng, i); e.setProject(share(p)); e.noteOn(0, { i, 60, .5f, 0, 0 }); e.noteOff(0, i - 1);
        const int seen = blocks; while (blocks < seen + (int)(rng.next() * 6)) std::this_thread::yield();      // sometimes faster than the audio
    }
    quit = true; audio.join(); CHECK(finite); CHECK(top > .05f); CHECK(top < 50);
}

TEST_CASE("edit: taking over parts does not allocate on the audio thread") {
    const AlwaysParallel parallel;
    Project p = song(); Rng rng(3);
    Engine e(44100, 2); e.setMode(Sequencer::Song); e.setLoop(true); e.setProject(share(p)); e.play();
    std::vector<float> l(512), r(512); allocations = 0;
    for (int i = 0; i < 600; i++) {
        if (i % 4 == 0) { mutate(p, rng, i); e.setProject(share(p)); }
        armed = true; e.process(l.data(), r.data(), 512); armed = false;
    }
    CHECK(allocations == 0);
}

TEST_CASE("pool: every job runs exactly once, whatever number of helpers is woken") {
    ThreadPool pool(3);
    struct Ctx { std::atomic<int> runs[64]; } c;
    for (int round = 0; round < 3000; round++) {
        const int jobs = 1 + round % 64; for (auto& x : c.runs) x = 0;
        pool.run(jobs, [](void* p, int k) { ((Ctx*)p)->runs[k]++; }, &c, round % 5);
        for (int k = 0; k < 64; k++) REQUIRE(c.runs[k] == (k < jobs ? 1 : 0));
    }
}

TEST_CASE("engine: a project that fails to build leaves the engine usable") {
    static bool broken = false; broken = false;
    detail::effectFactory = [](std::string_view id) -> std::unique_ptr<Effect> { if (broken && id == "lat") throw std::runtime_error("broken"); return testEffect(id); };
    Project p = base(); Project bad = p; bad.inserts[1].fx[0] = fx("lat", { 10 });
    for (const bool picked : { false, true }) {
        Engine e(44100, 0); e.setMode(Sequencer::Song); broken = false;
        Project edited = p; edited.inserts[0].vol = .5f;
        e.setProject(share(p)); float l[128], r[128]; e.process(l, r, 128);
        e.setProject(share(edited)); if (picked) e.process(l, r, 128);          // else: an edit nobody has picked up yet
        broken = true; CHECK_THROWS(e.setProject(share(bad)));
        CHECK(e.project()->inserts[0].vol == .5f);
        e.process(l, r, 128); e.noteOn(0, { 1, 60, .5f, 0, 0 }); for (int i = 0; i < 40; i++) e.process(l, r, 128);
        CHECK(l[127] == doctest::Approx(.5f * volToGain(.5f)).epsilon(.01));     // the edit before the failure is playing
        broken = false; e.setProject(share(p)); for (int i = 0; i < 40; i++) e.process(l, r, 128); CHECK(near(l[127], .5f));
        broken = true; CHECK_THROWS(e.setProject(share(bad))); CHECK_THROWS(e.setProject(share(bad)));
        broken = false; e.setProject(share(p)); e.process(l, r, 128);
    }
    detail::effectFactory = testEffect;
}

TEST_CASE("mixer: non-finite samples of one source do not take the others with them") {
    Project p = base(); auto s = std::make_shared<Sample>(); s->id = "bad"; s->ch[0].assign(44100, std::numeric_limits<float>::quiet_NaN()); p.samples["bad"] = s;
    PClip c {}; c.type = PClip::Audio; c.ref = -1; c.sample = "bad"; c.d = 384; c.gain = 1; c.rate = 1; p.clips.push_back(c);
    PClip k {}; k.type = PClip::Pattern; k.d = 384; p.clips.push_back(k);
    p.inserts[0].fx[0] = fx("echo", { .5f }); p.inserts[0].eqL = 3;
    const Audio a = render(p, 0, -1); CHECK(std::isfinite(peak(a.l))); CHECK(peak(a.l) > .4f);
}

TEST_CASE("edit: an edited audio clip continues without a gap") {
    Project p = base("sine"); p.patterns[0].notes = { {} };
    auto s = std::make_shared<Sample>(); s->id = "dc"; s->ch[0].assign(400000, .25f); p.samples["dc"] = s;
    PClip c {}; c.type = PClip::Audio; c.ref = -1; c.sample = "dc"; c.d = 768; c.gain = 1; c.rate = 1; p.clips.push_back(c);
    Project trimmed = p; trimmed.clips[0].d = 700; trimmed.clips[0].off = 3;
    for (int at : { 100, 101, 137 }) {
        const auto out = left(session(p, 300, at, [&](Engine& e) { e.setProject(share(trimmed)); }));
        float low = 1, high = 0; for (size_t i = 50 * 128; i < 250 * 128; i++) { low = std::min(low, out[i]); high = std::max(high, out[i]); }
        CHECK(low > .15f); CHECK(high < .38f); CHECK(out[250 * 128] == .25f);
    }
    Project added = p; added.clips.clear();                                   // a clip dropped onto the playhead sounds at once
    const auto out = left(session(added, 300, 100, [&](Engine& e) { e.setProject(share(p)); }));
    CHECK(out[100 * 128 - 1] == 0); CHECK(out[100 * 128 + 200] == .25f);
}

/* ---------- crossfader, fadeable switches, taps ---------- */
namespace {
/** two held constant sources: 0.5 into insert 1 (side A), 0.25 into insert 2 (side B) */
Project decks() {
    Project p = base(); p.channels[0].insert = 1; p.channels.push_back(channel("tst", 2, "c2")); p.patterns[0].notes.push_back({ note(0, 384, 62, .25f) });
    p.inserts[1].xside = 1; p.inserts[2].xside = 2;
    PClip k {}; k.type = PClip::Pattern; k.d = 384; p.clips.push_back(k);
    return p;
}
void automate(Project& p, const std::string& path, std::vector<PAutoPoint> pts) {
    PAuto a {}; a.id = a.target = path; a.addr = p.resolve(path); REQUIRE(a.addr.kind != ParamAddr::None); a.len = 384; a.pts = std::move(pts); p.autos.push_back(a);
    PClip c {}; c.type = PClip::Auto; c.ref = (int)p.autos.size() - 1; c.d = 384; c.track = (int)p.autos.size() % 4; p.clips.push_back(c);
}
Audio song1(const Project& p) { RenderOptions o; o.workers = 0; o.tail = 0; return renderOffline(share(p), o); }
}

TEST_CASE("crossfader: equal power over the whole range, exact ends, volumes untouched") {
    Project p = decks();
    for (int i = 0; i <= 20; i++) {
        p.xfade = (float)i / 20; Project a = p, b = p; a.channels[1].mute = true; b.channels[0].mute = true;
        const float ga = at(song1(a), 1) / .5f, gb = at(song1(b), 1) / .25f;
        CHECK(std::abs(10 * std::log10(ga * ga + gb * gb)) < .1f);
        CHECK(ga == doctest::Approx(std::cos(p.xfade * kPi / 2)).epsilon(.002)); CHECK(gb == doctest::Approx(std::sin(p.xfade * kPi / 2)).epsilon(.002));
        if (i == 0) CHECK(peak(song1(b).l) == 0);
        if (i == 20) CHECK(peak(song1(a).l) == 0);
    }
    CHECK(p.inserts[1].vol == .8f);
    p.inserts[1].xside = p.inserts[2].xside = 0; p.xfade = 0; CHECK(at(song1(p), 1) == doctest::Approx(.75f));
}

TEST_CASE("fadeable: automation of crossfader, channel, insert and effect switches is click free") {
    const float step = .5f / 500;       // a .5 signal may move this much per sample while fading
    auto ramp = [](float from, float to) { return std::vector<PAutoPoint> { { 0, from, 0, false, false }, { 96, from, 0, false, false }, { 288, to, 0, false, false } }; };
    for (const std::string path : { "xfade", "ch/c1/on", "mx/1/on", "mx/1/fx/fdc/~on" }) {
        INFO(path);
        Project p = decks(); p.channels[1].mute = true;
        if (path.find("fx") != std::string::npos) p.inserts[1].fx[0] = fx("dc", { 0 });          // silences when fully on
        p.xfade = 0;
        const bool up = path == "xfade" || path.find("fx") != std::string::npos;
        automate(p, path, ramp(up ? 0.f : 1.f, up ? 1.f : 0.f));
        const Audio a = song1(p); CHECK(at(a, .25) == doctest::Approx(.5f)); CHECK(at(a, 1.9) < 1e-5f);
        CHECK(at(a, 1) == doctest::Approx(path == "xfade" ? .5f * std::cos(kPi / 4) : .25f).epsilon(.03));
        size_t worst = 101; for (size_t i = 101; i < a.l.size(); i++) if (std::abs(a.l[i] - a.l[i - 1]) > std::abs(a.l[worst] - a.l[worst - 1])) worst = i;
        CAPTURE(worst); CAPTURE(a.l[worst - 1]); CAPTURE(a.l[worst]); CHECK(maxStep(a.l, 100, a.l.size()) < step);
    }
    // a channel or insert stored as muted can be faded in by automation
    for (const std::string path : { "ch/c1/on", "mx/1/on", "mx/1/fx/fdc/~on" }) {
        INFO(path);
        Project p = decks(); p.channels[1].mute = true; p.inserts[1].xside = 0; p.inserts[1].fx[0] = fx("dc", { 2 }, false);
        if (path == "ch/c1/on") p.channels[0].mute = true; if (path == "mx/1/on") p.inserts[1].mute = true;
        automate(p, path, ramp(0, 1));
        const Audio a = song1(p); const bool isFx = path.find("fx") != std::string::npos;
        CHECK(at(a, .25) == doctest::Approx(isFx ? .5f : 0.f)); CHECK(at(a, 1.9) == doctest::Approx(isFx ? 1.f : .5f)); CHECK(maxStep(a.l, 100, a.l.size()) < 2 * step);
    }
    // solo decides alone
    Project p = decks(); p.channels[0].solo = true; automate(p, "ch/c1/on", ramp(0, 0)); CHECK(at(song1(p), 1) > .3f);
}

TEST_CASE("fadeable: live edits and live parameters glide, stop restores the project") {
    Project p = decks(); p.channels[1].mute = true;
    Project muted = p; muted.inserts[1].mute = true;
    Project crossed = p; crossed.xfade = 1;
    Engine e(44100, 0); e.setMode(Sequencer::Song); e.setProject(share(p)); e.play();
    std::vector<float> l, r(128); auto run = [&](int blocks) { for (int i = 0; i < blocks; i++) { l.resize(l.size() + 128); e.process(&l[l.size() - 128], r.data(), 128); } };
    run(40); const float full = l.back(); CHECK(full == doctest::Approx(.5f * std::cos(kPi / 4)).epsilon(.01));
    e.setProject(share(crossed)); run(60); CHECK(l.back() == 0);
    e.setProject(share(p)); run(60); CHECK(l.back() == doctest::Approx(full));
    e.setProject(share(muted)); run(40); CHECK(l.back() == 0);
    e.setProject(share(p)); run(40); CHECK(l.back() == doctest::Approx(full));
    for (const char* path : { "xfade", "ch/c1/on", "mx/1/on" }) {
        const ParamAddr a = p.resolve(path); e.setParam(a, path[0] == 'x' ? 1.f : 0.f); run(60); CHECK(l.back() == 0); e.setParam(a, path[0] == 'x' ? .5f : 1.f); run(60); CHECK(l.back() == doctest::Approx(full));
    }
    CHECK(maxStep(l, 1000, l.size()) < .5f / 500);
}

TEST_CASE("fadeable: crossfader and crossfader sides survive save and load") {
    Project p = *Project::empty(); p.xfade = .25f; p.inserts[2].xside = 1; p.inserts[3].xside = 2;
    const auto q = Project::load(p.save()); CHECK(q->xfade == .25f); CHECK(q->inserts[2].xside == 1); CHECK(q->inserts[3].xside == 2); CHECK(q->inserts[1].xside == 0);
    CHECK(Project::empty()->save().find("xfade") == std::string::npos);
    CHECK(q->resolve("xfade").kind == ParamAddr::XFade); CHECK(q->resolve("mx/2/on").kind == ParamAddr::InsOn);
}

TEST_CASE("audio clips: equal power and linear fade shapes") {
    Project p = base(); p.patterns[0].notes = { {} };
    Rng rng(11);
    auto noise = [&](const char* id) { auto s = std::make_shared<Sample>(); s->id = id; s->ch[0].resize(200000); for (float& x : s->ch[0]) x = .25f * rng.bi(); p.samples[id] = s; };
    noise("a"); noise("b");
    auto dc = std::make_shared<Sample>(); dc->id = "dc"; dc->ch[0].assign(200000, .25f); p.samples["dc"] = dc;
    PClip a {}; a.type = PClip::Audio; a.ref = -1; a.sample = "a"; a.d = 384; a.gain = 1; a.rate = 1; a.fadeOut = 384; a.fadeShape = 1;
    PClip b = a; b.sample = "b"; b.fadeOut = 0; b.fadeIn = 384; b.track = 1; p.clips = { a, b };
    auto level = [](const Audio& x, size_t from, size_t n) { double s = 0; for (size_t i = from; i < from + n; i++) s += (double)x.l[i] * x.l[i]; return 10 * std::log10(s / (double)n); };
    const Audio x = song1(p); Project alone = p; alone.clips = { a }; alone.clips[0].fadeOut = 0; const double full = level(song1(alone), 1000, 80000);
    { auto one = [&](int i, int shape) { Project q = p; q.clips = { p.clips[(size_t)i] }; q.clips[0].fadeShape = shape; const Audio z = song1(q); std::printf("DIAG clip %d shape %d full %.2f:", i, shape, full); for (size_t at = 1000; at + 8000 < 88000; at += 8000) std::printf(" %.2f", level(z, at, 8000)); std::printf("\nDIAG   first"); for (size_t k = 0; k < 88000; k += 9777) std::printf(" %g", z.l[k]); std::printf("\n"); }; one(0, 0); one(0, 1); one(1, 0); one(1, 1); for (int i = 0; i < 6; i++) std::printf("DIAG noise %g %g\n", p.samples["a"]->ch[0][(size_t)i * 1000], p.samples["b"]->ch[0][(size_t)i * 1000]); std::fflush(stdout); }
    for (size_t at = 1000; at + 8000 < 88000; at += 8000) CHECK(std::abs(level(x, at, 8000) - full) < .3);
    p.clips[0].fadeShape = p.clips[1].fadeShape = 0; CHECK(level(song1(p), 40000, 8000) - full < -2.5);      // linear dips by 3 dB
    p.clips[0].sample = p.clips[1].sample = "dc";
    const Audio y = song1(p); for (size_t i = 200; i < 88000; i++) REQUIRE(y.l[i] == doctest::Approx(.25f).epsilon(.001));

    p.clips[0].fadeShape = 1;
    const auto q = Project::load(Project(p).save()); CHECK(q->clips[0].fadeShape == 1); CHECK(q->clips[1].fadeShape == 0);
    Project old = p; old.clips[0].fadeShape = 0; CHECK(old.save().find("fadeShape") == std::string::npos);
    // changing the shape while the clip plays is a short crossfade, not a step
    const auto live = left(session(old, 300, 150, [&](Engine& e) { e.setProject(share(p)); }));
    CHECK(maxStep(live, 1000, 250 * 128) < .25f / 100); CHECK(live[250 * 128] > .27f);
}

TEST_CASE("taps: post fader and effect slot signals, gain reduction") {
    Project p = base(); p.channels[0].insert = 1; p.inserts[1].fx[0] = fx("dc", { .5f }); p.inserts[1].fx[1] = fx("dc", { .5f }); p.inserts[1].vol = .4f;
    PClip k {}; k.type = PClip::Pattern; k.d = 384; p.clips.push_back(k);
    Engine e(44100, 2); std::vector<float> l(9000), r(9000), a(9000), b(9000);
    CHECK(e.readScope(1, -1, a.data(), b.data(), 100) == 0);
    e.setMode(Sequencer::Song); e.setProject(share(p)); e.play();
    CHECK(e.readScope(1, 0, a.data(), b.data(), 100) == 0); CHECK(e.readScope(9999, 0, a.data(), b.data(), 100) == 0);
    for (int i = 0; i < 30; i++) e.process(l.data(), r.data(), 128);
    CHECK(e.readScope(1, -1, a.data(), b.data(), 100) == 100); CHECK(a[99] == doctest::Approx(.125f * volToGain(.4f))); CHECK(b[0] == a[0]);
    CHECK(e.readScope(1, 0, a.data(), b.data(), 9000) == 30 * 128); CHECK(a[3000] == doctest::Approx(.25f));
    CHECK(e.readScope(1, 1, a.data(), b.data(), 10) == 0);                              // asked for the first time only now
    e.process(l.data(), r.data(), 512); CHECK(e.readScope(1, 1, a.data(), b.data(), 9000) == 512); CHECK(a[0] == doctest::Approx(.125f));
    armed = true; allocations = 0; e.process(l.data(), r.data(), 512); armed = false; CHECK(allocations == 0);
    for (int i = 0; i < 100; i++) e.process(l.data(), r.data(), 512);                  // not read for over a second: recording ends
    CHECK(e.readScope(1, -1, a.data(), b.data(), 100) == 0);
    CHECK(e.gainReduction(1, 0) == 0);

    Project q = p; q.inserts[1].fx[0] = fx("comp", Defs::get().effects.at("comp").defaults()); q.inserts[1].fx[0].params[(size_t)Defs::get().effects.at("comp").index("thr")] = -40;
    q.patterns[0].notes = { { note(0, 384, 60, .8f) } };
    Engine c(44100, 0); c.setMode(Sequencer::Pattern); c.setLoop(true); c.setProject(share(q)); c.play();
    // the constant test source is removed by the detector's high-pass, so measure right at the onset
    float low = 0; for (int i = 0; i < 20; i++) { c.process(l.data(), r.data(), 64); low = std::min(low, c.gainReduction(1, 0)); }
    CHECK(low < -3); CHECK(c.gainReduction(1, 1) == 0); CHECK(c.gainReduction(2, 0) == 0);
}

TEST_CASE("taps: the reader may run while the audio thread writes") {
    Engine e(44100, 2); e.setMode(Sequencer::Song); e.setProject(share(song())); e.setLoop(true); e.play();
    std::atomic<bool> quit { false }, ok { true };
    std::thread audio([&] { float l[512], r[512]; while (!quit) e.process(l, r, 512); });
    std::vector<float> a(8192), b(8192);
    for (int i = 0; i < 3000; i++) { const int n = e.readScope(i % 9, i % 3 - 1, a.data(), b.data(), 1 + i % 8192); for (int k = 0; k < n; k++) if (!std::isfinite(a[(size_t)k])) ok = false; (void)e.gainReduction(i % 9, i % 8); }
    quit = true; audio.join(); CHECK(ok);
}
