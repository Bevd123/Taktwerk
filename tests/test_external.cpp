// External modules: a fake provider with well behaved and nasty plug-ins against the engine.
#include "doctest.h"
#include "tk/engine.h"
#include "tk/ops.h"
#include "tk/dsp.h"
#include "json.hpp"
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <thread>
using namespace tk;
using nlohmann::json;

#if defined(__GLIBC__) && !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
namespace tk_test { extern thread_local bool counting; extern thread_local int mallocs; }   // test_ctrl_c.cpp
#define TK_COUNT_HEAP 1
#endif

namespace {
constexpr double kSr = 44100;

/** what the tests see of all instances */
struct Stats {
    std::atomic<int> made { 0 }, alive { 0 }, offline { 0 }, restored { 0 }, largest { 0 }, blocks { 0 };
    bool once = false;                        // "ext:fake:once" can exist once only
    std::atomic<int> onceAlive { 0 };
    std::set<std::string> installed { "synth", "plain", "fx", "sc", "throw", "nan", "inf", "loud", "nostart", "lat", "chatty", "once", "slow", "keys" };
};

/** the common part of all fake plug-ins: parameters "1" (level / gain) and "2", a state number, latency as a real delay */
struct Core : ExternalPlugin {
    std::shared_ptr<Stats> stats; std::shared_ptr<const ModuleDef> d; ExternalSetup setup; std::string kind;
    std::atomic<float> p1 { .5f }, p2 { 0 }; std::atomic<int> state { 1 }, delay { 0 }, blocks { 0 };
    std::atomic<double> bpm { 0 }, tick { -1 }; std::atomic<bool> rolling { false }; std::atomic<int> transports { 0 };
    std::vector<float> ring[2]; size_t at = 0; int prepared = 0;
    Core(std::shared_ptr<Stats> s, std::shared_ptr<const ModuleDef> def, ExternalSetup e, std::string k) : stats(std::move(s)), d(std::move(def)), setup(std::move(e)), kind(std::move(k)) {
        stats->made++; stats->alive++; if (setup.offline) stats->offline++; if (kind == "once") stats->onceAlive++;
        if (kind == "lat") delay = 300;
        for (auto& r : ring) r.assign(8192, 0.f);
    }
    ~Core() override { stats->alive--; if (kind == "once") stats->onceAlive--; }
    void set(int i, float v) { if (d->params[(size_t)i].id == "1") p1 = v; else if (d->params[(size_t)i].id == "2") p2 = v; setup.host->parameterChanged(i, v); /* an echo the engine must ignore */ }
    void load(std::string_view text) { const auto j = json::parse(text, nullptr, false); if (j.is_object() && j.contains("state")) state = j["state"].get<int>(); }
    std::string captureData() override { return json { { "name", d->name }, { "maker", "Test" }, { "state", state.load() } }.dump(); }
    void restoreData(std::string_view j) override { stats->restored++; load(j); }
    float paramValue(int i) const override { return d->params[(size_t)i].id == "1" ? p1.load() : d->params[(size_t)i].id == "2" ? p2.load() : std::numeric_limits<float>::quiet_NaN(); }
    void position(const ExternalPosition& x) override { rolling = x.playing; tick = x.tick; bpm = x.bpm; }
    void lag(float* l, float* r, int n) {
        const int D = delay.load();
        for (int k = 0; k < n; k++, at++) { ring[0][at % 8192] = l[k]; ring[1][at % 8192] = r[k]; l[k] = ring[0][(at + 8192 - (size_t)D) % 8192]; r[k] = ring[1][(at + 8192 - (size_t)D) % 8192]; }
    }
    void count(int n) { int big = stats->largest.load(); while (n > big && !stats->largest.compare_exchange_weak(big, n)) {} blocks++; stats->blocks++; }
    /** the nasty ones */
    void misbehave(float* l, float* r, int n) {
        const int b = blocks.load();
        if (kind == "throw" && b > 20) throw std::runtime_error("boom");
        if (kind == "nan" && b > 20) l[n / 2] = std::numeric_limits<float>::quiet_NaN();
        if (kind == "inf" && b > 20) r[0] = std::numeric_limits<float>::infinity();
        if (kind == "loud" && b > 20) l[0] = 1e30f;
        if (kind == "slow" && b % 50 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(3));
        if (kind == "chatty") { for (int i = 0; i < 300; i++) setup.host->parameterChanged(1, (float)(i % 2)); setup.host->stateChanged(); }
    }
};

struct FakeSynth final : Instrument, Core {
    struct V { int64_t id; float key, vel; };
    std::vector<V> voices; std::vector<V> log; std::atomic<int> ons { 0 }, offs { 0 }; float cents = 0;
    FakeSynth(std::shared_ptr<Stats> s, const std::shared_ptr<const ModuleDef>& def, const ExternalSetup& e, std::string k) : Instrument(*def), Core(std::move(s), def, e, std::move(k)) { voices.reserve(256); log.reserve(256); }
    void prepare(double) override { prepared++; voices.clear(); }
    void setData(std::string_view j, const SampleBank&) override { load(j); }
    void setParam(int i, float x, bool) override { set(i, x); }
    int latency() const override { return delay.load(); }
    bool tunes() const override { return kind != "keys"; }
    bool slides() const override { return kind != "keys"; }
    void noteOn(const Note& n) override { voices.push_back({ n.id, n.key + n.fine / 100, n.vel }); if (log.size() < 256) log.push_back(voices.back()); ons++; }
    void noteOff(int64_t id) override { std::erase_if(voices, [&](const V& v) { return v.id == id; }); offs++; }
    void kill(int64_t id) override { std::erase_if(voices, [&](const V& v) { return id < 0 || v.id == id; }); }
    void setPitch(float c) override { cents = c; }
    void transport(bool, double) override { transports++; }
    bool active() const override { return !voices.empty() || delay.load() > 0; }
    void render(float* l, float* r, int n) override {
        count(n); float x[kMaxBlock], y[kMaxBlock]; float sum = 0; for (const V& v : voices) sum += v.vel * p1.load();
        std::fill(x, x + n, sum * .25f); std::copy(x, x + n, y); lag(x, y, n); misbehave(x, y, n);
        for (int k = 0; k < n; k++) { l[k] += x[k]; r[k] += y[k]; }
    }
};

/** out = in * 2 * level, plus the sidechain for "sc" */
struct FakeFx final : Effect, Core {
    FakeFx(std::shared_ptr<Stats> s, const std::shared_ptr<const ModuleDef>& def, const ExternalSetup& e, std::string k) : Effect(*def), Core(std::move(s), def, e, std::move(k)) {}
    void prepare(double) override { prepared++; for (auto& r : ring) std::fill(r.begin(), r.end(), 0.f); }
    void setData(std::string_view j, const SampleBank&) override { load(j); }
    void setParam(int i, float x, bool) override { CHECK(d->params[(size_t)i].id != "sc"); set(i, x); }
    int latency() const override { return delay.load(); }
    void process(float* l, float* r, int n, const float* sl, const float* sr_) override {
        count(n); const float g = 2 * p1.load();
        for (int k = 0; k < n; k++) { l[k] *= g; r[k] *= g; }
        if (kind == "sc" && sl) for (int k = 0; k < n; k++) { l[k] += sl[k]; r[k] += sr_[k]; }
        lag(l, r, n); misbehave(l, r, n);
    }
};

struct Fake final : ExternalProvider {
    std::shared_ptr<Stats> stats = std::make_shared<Stats>();
    std::vector<Core*> last;                  // every instance ever made (only read while it is alive)
    static std::string kindOf(std::string_view type) { return std::string(type.substr(type.rfind(':') + 1)); }
    std::shared_ptr<const ModuleDef> def(std::string_view type, std::string_view) override {
        const std::string k = kindOf(type); if (!stats->installed.count(k)) return nullptr;
        auto d = std::make_shared<ModuleDef>(); d->id = std::string(type); d->name = "Fake " + k; d->data = json { { "name", "Fake " + k }, { "maker", "Test" }, { "state", 1 } }.dump();
        ParamDef a; a.id = a.name = "1"; a.def = .5f; ParamDef b; b.id = b.name = "2"; d->params = { a, b };
        if (k == "sc") { ParamDef s; s.id = s.name = "sc"; s.max = 256; s.step = 1; d->params.push_back(s); }
        return d;
    }
    std::unique_ptr<Instrument> instrument(std::string_view type, std::string_view, const std::shared_ptr<const ModuleDef>& d, const ExternalSetup& e) override {
        const auto k = kindOf(type);
        if (k == "nostart") throw std::runtime_error("no");
        if (k == "once" && stats->onceAlive > 0) return nullptr;
        auto x = std::make_unique<FakeSynth>(stats, d, e, k); last.push_back(x.get()); return x;
    }
    std::unique_ptr<Effect> effect(std::string_view type, std::string_view, const std::shared_ptr<const ModuleDef>& d, const ExternalSetup& e) override {
        const auto k = kindOf(type);
        if (k == "nostart") return nullptr;
        if (k == "once" && stats->onceAlive > 0) return nullptr;
        auto x = std::make_unique<FakeFx>(stats, d, e, k); last.push_back(x.get()); return x;
    }
};

struct Setup {
    std::shared_ptr<Fake> fake = std::make_shared<Fake>();
    Setup() { setExternalProvider(fake); }
    ~Setup() { setExternalProvider(nullptr); }
};

/** one channel of `synth` on insert 1 playing a long note on a two bar pattern */
Project song(const std::string& synth = "ext:fake:synth", double noteAt = 0) {
    Project p = *Project::empty();
    const int c = ops::addChannel(p, synth); REQUIRE(c == 0); p.channels[0].insert = 1; p.channels[0].vol = .8f;
    p.patterns[0].len = 768; p.patterns[0].notes[0].push_back({ noteAt, 700, 60, .8f, 0, 0, false, false, false, newUid() });
    return p;
}
ProjectPtr share(const Project& p) { return std::make_shared<const Project>(p); }
PFx& addFx(Project& p, int insert, int slot, const std::string& type) { p.inserts[(size_t)insert].fx[(size_t)slot] = ops::newFx(type); return p.inserts[(size_t)insert].fx[(size_t)slot]; }

struct Player {
    Engine e { kSr, 0 }; std::vector<float> l, r;
    explicit Player(const Project& p) { e.setProject(share(p)); e.play(); }
    /** returns the last sample */
    float run(int frames) {
        const size_t at = l.size(); l.resize(at + (size_t)frames); r.resize(at + (size_t)frames);
        e.process(&l[at], &r[at], frames); return l.back();
    }
    void edit(const Project& p) { e.setProject(share(p)); }
    std::vector<ExternalEvent> poll() { return e.pollExternal(); }
};
bool finite(const std::vector<float>& v) { for (float x : v) if (!std::isfinite(x) || std::abs(x) > 100) return false; return true; }
int count(const std::vector<ExternalEvent>& v, ExternalEvent::Kind k) { int n = 0; for (auto& e : v) n += e.kind == k; return n; }
constexpr float kNote = .8f * .5f * .25f;     // velocity, level, the fake's own scale
}

TEST_CASE("external: lookup, parameter paths, save and load keep everything") {
    Setup s; Project p = song(); addFx(p, 1, 0, "ext:fake:fx");
    CHECK(p.channels[0].name == "Fake synth"); CHECK(p.channels[0].params.size() == 2); CHECK(moduleDef(p.channels[0]));
    p.channels[0].params[0] = .25f; p.inserts[1].fx[0].params[1] = .75f;
    const std::string fx = "mx/1/fx/" + p.inserts[1].fx[0].id + "/2", ch = "ch/" + p.channels[0].id + "/p/1";
    CHECK(p.resolve(fx).kind == ParamAddr::FxParam); CHECK(p.resolve(fx).c == 1); CHECK(p.resolve(ch).kind == ParamAddr::ChParam);
    CHECK(ops::displayName(p, p.resolve(fx)).find("Fake fx") != std::string::npos);
    const int a = ops::addAuto(p, fx, 384); REQUIRE(a >= 0);
    const std::string saved = p.save();
    auto kept = [](const std::string& text) { const auto j = json::parse(text); return json { j["channels"], j["inserts"], j["autos"] }; };   // note ids are new on every load
    const auto q = Project::load(saved); CHECK(kept(q->save()) == kept(saved)); CHECK_FALSE(moduleMissing(q->channels[0]));
    CHECK(q->channels[0].params == p.channels[0].params);
    CHECK(makeInstrument("ext:fake:synth", "{}")); CHECK(makeEffect("ext:fake:fx", "{}")); CHECK_FALSE(makeEffect("ext:fake:none", "{}")); CHECK(makeInstrument("supersaw", ""));

    // the plug-in is gone: nothing is lost, the project still edits and saves the same
    s.fake->stats->installed = {};
    const auto m = Project::load(saved);
    CHECK(moduleMissing(m->channels[0])); CHECK(moduleMissing(m->inserts[1].fx[0])); CHECK(m->channels[0].name == "Fake synth");
    CHECK(moduleDef(m->channels[0])->name == "Fake synth");
    CHECK(m->resolve(fx).kind == ParamAddr::FxParam); CHECK(m->autos[0].addr.kind == ParamAddr::FxParam);
    CHECK(kept(m->save()) == kept(saved));
    Project e = *m; ops::addChannel(e, "supersaw"); ops::moveChannel(e, 0, 1); ops::moveInsert(e, 1, 3); CHECK(e.autos.size() == 1); CHECK(e.autos[0].addr.kind == ParamAddr::FxParam);
    // installed again
    s.fake->stats->installed = { "synth", "fx" };
    Project back = *m; ops::relinkExternal(back); CHECK_FALSE(moduleMissing(back.channels[0])); CHECK(back.channels[0].params == p.channels[0].params); CHECK(back.inserts[1].fx[0].params == p.inserts[1].fx[0].params);
}

TEST_CASE("external: a missing plug-in is silent as instrument and passes the signal as effect") {
    Setup s; Project p = song("supersaw"); const std::string plain = p.save();
    Project q = p; addFx(q, 1, 0, "ext:fake:fx"); q.inserts[1].fx[0].params[0] = .9f;
    Project w = song(); const std::string both = q.save(), synth = w.save();
    s.fake->stats->installed = {};
    RenderOptions o; o.pattern = 0; o.workers = 0; o.tail = .1;
    const Audio a = renderOffline(Project::load(plain), o), b = renderOffline(Project::load(both), o);
    CHECK(a.l == b.l); CHECK(a.r == b.r); CHECK(*std::max_element(a.l.begin(), a.l.end()) > .01f); REQUIRE(b.warnings.size() == 1); CHECK(b.warnings[0].find("fehlt") != std::string::npos);
    const Audio c = renderOffline(Project::load(synth), o);
    CHECK(std::all_of(c.l.begin(), c.l.end(), [](float x) { return x == 0; })); CHECK(c.warnings.size() == 1);
    Player live(*Project::load(synth)); live.run(4000); CHECK(live.run(100) == 0);
}

TEST_CASE("external: plays with its parameters in small blocks, gets tempo and position, parameters glide into the instance") {
    Setup s; Project p = song(); addFx(p, 1, 0, "ext:fake:fx"); p.inserts[1].fx[0].params[0] = .25f;   // gain .5
    Player a(p); CHECK(a.run(3000) == doctest::Approx(kNote * .5f));
    CHECK(s.fake->stats->largest <= kMaxBlock);
    auto* synth = static_cast<FakeSynth*>(s.fake->last[0]); auto* fx = static_cast<FakeFx*>(s.fake->last[1]);
    CHECK(fx->bpm == doctest::Approx(130)); CHECK(fx->rolling); CHECK(fx->tick > 5); CHECK(synth->transports >= 1); CHECK(fx->prepared == 1);
    p.channels[0].params[0] = 1; a.edit(p); CHECK(a.run(3000) == doctest::Approx(kNote)); CHECK(s.fake->stats->made == 2);
    a.e.setParam(p.resolve("mx/1/fx/" + p.inserts[1].fx[0].id + "/1"), .5f); CHECK(a.run(500) == doctest::Approx(kNote * 2));
    CHECK(count(a.poll(), ExternalEvent::ParamChange) == 0);                                   // the echo of our own setParam
    a.e.stop(); a.run(500); CHECK_FALSE(fx->rolling);
}

TEST_CASE("external: no edit elsewhere builds an instance again, moving keeps it") {
    Setup s; Project p = song(); addFx(p, 1, 0, "ext:fake:fx"); p.inserts[1].fx[0].params[0] = .25f;
    Player a(p); const float want = kNote * .5f; a.run(3000);
    auto& st = *s.fake->stats; REQUIRE(st.made == 2);
    auto step = [&](const char* what, float level, bool rebuilt = false) {
        CAPTURE(std::string(what)); a.edit(p); if (rebuilt) a.e.seek(0 /* a new graph does not restart the sounding note */); const float x = a.run(6000); CHECK(st.made == 2); CHECK(st.alive == 2); if (level >= 0) CHECK(x == doctest::Approx(level).epsilon(.001)); CHECK(finite(a.l));
    };
    p.inserts[2].vol = .5f; step("volume elsewhere", want);
    ops::addChannel(p, "supersaw"); step("channel added", want);
    ops::addPattern(p, "x"); step("pattern added", want);
    std::swap(p.inserts[1].fx[0], p.inserts[1].fx[3]); step("slot moved", want);
    ops::addInsert(p); step("insert added: full rebuild", want, true);
    ops::moveInsert(p, 1, 4); step("insert moved", want);
    p.inserts[5].fx[1] = p.inserts[4].fx[3]; p.inserts[4].fx[3] = {}; step("effect to another insert", -1);
    p.channels[0].insert = 5; step("channel to that insert", want);
    ops::moveChannel(p, 0, 1); step("channel moved", want);
    ops::removeChannel(p, 0); step("other channel removed", want);
    CHECK(s.fake->last[0]->prepared == 1); CHECK(s.fake->last[1]->prepared == 1);
    // two edits before the audio thread looks
    p.inserts[2].vol = .6f; a.edit(p); ops::addInsert(p); a.edit(p); step("edits in a row", want, true);
    ops::removeChannel(p, 0); a.edit(p); CHECK(a.run(20000) == doctest::Approx(0)); a.edit(p); a.run(100); a.edit(p); CHECK(st.alive == 1);
}

TEST_CASE("external: state capture for saving, restore on undo, without disturbing the sound") {
    Setup s; Project p = song(); addFx(p, 1, 0, "ext:fake:fx"); const std::string fxId = p.inserts[1].fx[0].id;
    Player a(p); a.run(3000);
    auto plug = a.e.externalPlugin(fxId); REQUIRE(plug); auto* fx = static_cast<FakeFx*>(s.fake->last[1]); CHECK(plug.get() == static_cast<ExternalPlugin*>(fx));
    fx->state = 7; fx->p1 = .75f;                                   // the user works in the plug-in's window
    Project copy = p; CHECK(a.e.captureExternal(copy));
    CHECK(json::parse(copy.inserts[1].fx[0].data)["state"] == 7); CHECK(copy.inserts[1].fx[0].params[0] == .75f);
    // an edit of the project that still has the old data must not throw the window's work away
    p.inserts[2].vol = .5f; a.edit(p); a.run(3000); CHECK(fx->state == 7); CHECK(s.fake->stats->restored == 0);
    // the application writes the capture into the project, then undoes it
    const Project before = p; p = copy; a.edit(p); a.run(3000); CHECK(s.fake->stats->restored == 0); CHECK(a.run(10) == doctest::Approx(kNote * 1.5f));
    a.edit(before); a.run(3000); CHECK(fx->state == 1); CHECK(s.fake->stats->restored == 1); CHECK(fx->p1 == .5f); CHECK(a.run(10) == doctest::Approx(kNote));
    a.edit(p); a.run(3000); CHECK(fx->state == 7); CHECK(s.fake->stats->made == 2);
    // a saved file restores the state in a new engine
    Player b(*Project::load(p.save())); b.run(3000);
    CHECK(s.fake->last.back()->state == 7); CHECK(b.run(10) == doctest::Approx(a.run(10)));
    // an automated parameter keeps the project's value
    Project au = p; const int k = ops::addAuto(au, "mx/1/fx/" + fxId + "/1", 768); PClip c {}; c.type = PClip::Auto; c.ref = k; c.d = 768; c.track = 3; c.uid = newUid(); au.clips.push_back(c);
    fx->p1 = .1f; Project cap = au; a.e.captureExternal(cap, fxId); CHECK(cap.inserts[1].fx[0].params[0] == au.inserts[1].fx[0].params[0]);
}

TEST_CASE("external: parameter gestures from the plug-in window") {
    Setup s; Project p = song(); addFx(p, 1, 0, "ext:fake:fx"); const std::string fxId = p.inserts[1].fx[0].id;
    Player a(p); a.run(1000); CHECK(a.poll().empty());
    auto* fx = s.fake->last[1]; auto& host = *fx->setup.host;
    std::thread t([&] { host.gestureBegin(0); for (int i = 1; i <= 100; i++) host.parameterChanged(0, (float)i / 100); host.gestureEnd(0); }); t.join();
    auto ev = a.poll(); REQUIRE(ev.size() == 3);
    CHECK(ev[0].kind == ExternalEvent::ParamBegin); CHECK(ev[1].kind == ExternalEvent::ParamChange); CHECK(ev[2].kind == ExternalEvent::ParamEnd);
    CHECK(ev[1].value == 1); CHECK(ev[1].path == "mx/1/fx/" + fxId + "/1"); CHECK(ev[1].id == fxId); CHECK(p.resolve(ev[1].path).kind == ParamAddr::FxParam);
    // written into the project and undone again: the instance follows
    const Project before = p; ops::setValue(p, p.resolve(ev[1].path), ev[1].value); fx->p1 = 1; a.edit(p); a.run(2000); CHECK(fx->p1 == 1);
    a.edit(before); a.run(2000); CHECK(fx->p1 == .5f);
    // without begin and end: the gesture closes after half a second of rest
    host.parameterChanged(1, .5f); ev = a.poll(); CHECK(count(ev, ExternalEvent::ParamBegin) == 1); CHECK(count(ev, ExternalEvent::ParamEnd) == 0);
    host.parameterChanged(1, .6f); ev = a.poll(); CHECK(ev.size() == 1);
    std::this_thread::sleep_for(std::chrono::milliseconds(550)); ev = a.poll(); REQUIRE(ev.size() == 1); CHECK(ev[0].kind == ExternalEvent::ParamEnd);
    // while the user holds a knob, late values from the project do not pull it back
    host.gestureBegin(0); fx->p1 = .9f; host.parameterChanged(0, .9f); a.e.setParam(p.resolve("mx/1/fx/" + fxId + "/1"), .2f); a.run(500); CHECK(fx->p1 == .9f);
    host.gestureEnd(0); a.e.setParam(p.resolve("mx/1/fx/" + fxId + "/1"), .3f); a.run(500); CHECK(fx->p1 == .3f); a.poll();
    host.stateChanged(); host.stateChanged(); CHECK(count(a.poll(), ExternalEvent::StateChanged) == 1);
    host.parameterChanged(77, 1); host.parameterChanged(0, std::numeric_limits<float>::quiet_NaN()); CHECK(a.poll().empty());
}

TEST_CASE("external: a plug-in that asks for parameters inside process floods the queue without harm") {
    Setup s; Project p = song(); addFx(p, 1, 0, "ext:fake:chatty"); Player a(p);
    std::atomic<bool> stop { false }; std::thread audio([&] { while (!stop) a.run(512); });
    int changes = 0, states = 0, depth = 0;
    for (int i = 0; i < 200; i++) { for (const auto& e : a.e.pollExternal()) { changes += e.kind == ExternalEvent::ParamChange; states += e.kind == ExternalEvent::StateChanged; depth += e.kind == ExternalEvent::ParamBegin; depth -= e.kind == ExternalEvent::ParamEnd; } std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    stop = true; audio.join();
    CHECK(changes > 0); CHECK(states > 0); CHECK(depth >= 0); CHECK(depth <= 2);
}

TEST_CASE("external: latency of effects and instruments is compensated, also when it changes while playing") {
    Setup s;
    // two identical notes: one through the delaying plug-in, one dry on another insert; they must start together
    for (const bool instrument : { false, true }) {
        CAPTURE(instrument);
        Project p = song(instrument ? "ext:fake:synth" : "supersaw", 96); ops::addChannel(p, "supersaw"); p.channels[1].insert = 2;
        p.patterns[0].notes[1] = p.patterns[0].notes[0]; p.patterns[0].notes[1][0].uid = newUid();
        Project ref = p; ref.channels[1].mute = true; Project other = p; other.channels[0].mute = true;
        if (!instrument) addFx(p, 1, 0, "ext:fake:lat"), p.inserts[1].fx[0].params[0] = .5f, ref.inserts[1].fx[0] = {}, other.inserts[1].fx[0] = p.inserts[1].fx[0];
        RenderOptions o; o.pattern = 0; o.workers = 0; o.tail = .1;
        if (instrument) {
            // same channel twice as fake synths, one with 300 frames of latency
            auto render = [&](int delay, bool both) {
                Project q = song("ext:fake:synth", 96); ops::addChannel(q, "ext:fake:synth"); q.channels[1].insert = 2; q.patterns[0].notes[1] = q.patterns[0].notes[0];
                if (delay) { q.channels[0].type = "ext:fake:lat"; }
                if (!both) q.channels[1].mute = true;
                return renderOffline(share(q), o);
            };
            const Audio d = render(1, true), n = render(0, true);
            REQUIRE(d.l.size() >= 40000); REQUIRE(n.l.size() >= 40000);
            size_t first = 0; while (first < 40000 && n.l[first] == 0) first++;
            CHECK(first > 0); CHECK(first < 39000); CHECK(n.l[first] > 0); CHECK(d.l[first - 1] == 0); CHECK(d.l[first] == doctest::Approx(n.l[first])); CHECK(d.l[first + 400] == doctest::Approx(n.l[first + 400]));
        } else {
            const Audio both = renderOffline(share(p), o), a = renderOffline(share(ref), o), b = renderOffline(share(other), o);
            double worst = 0; for (size_t i = 0; i < 40000; i++) worst = std::max(worst, (double)std::abs(both.l[i] - a.l[i] - b.l[i]));
            double same = 0; for (size_t i = 0; i < 40000; i++) same = std::max(same, (double)std::abs(a.l[i] - b.l[i]));
            CHECK(worst < 1e-4); CHECK(same < 1e-4); CHECK(*std::max_element(a.l.begin(), a.l.end()) > .01f);
        }
    }
    // at runtime
    Project p = song(); addFx(p, 2, 0, "ext:fake:fx"); Player a(p); CHECK(a.run(3000) == doctest::Approx(kNote)); CHECK(a.e.latency() == 0);
    const int made = s.fake->stats->made; auto* fx = static_cast<FakeFx*>(s.fake->last.back());
    fx->delay = 256; auto ev = a.poll(); CHECK(count(ev, ExternalEvent::Latency) == 1); CHECK(a.e.latency() == 256);
    CHECK(a.run(5000) == doctest::Approx(kNote)); CHECK(s.fake->stats->made == made);
    // a plug-in that changes it all the time
    for (int i = 0; i < 100; i++) { fx->delay = 100 + i % 7; a.poll(); a.run(256); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    CHECK(finite(a.l)); CHECK(s.fake->stats->made == made);
    fx->delay = 1 << 30; a.poll(); std::this_thread::sleep_for(std::chrono::milliseconds(220)); a.poll(); CHECK(a.e.latency() <= (1 << 18)); a.run(1000);
}

TEST_CASE("external: exceptions, NaN, infinity and absurd levels bypass the plug-in and report it") {
    for (const char* kind : { "throw", "nan", "inf", "loud" }) for (const bool instrument : { false, true }) {
        CAPTURE(kind); CAPTURE(instrument); Setup s;
        Project p = song(instrument ? std::string("ext:fake:") + kind : "ext:fake:synth"); if (!instrument) addFx(p, 1, 0, std::string("ext:fake:") + kind);
        ops::addChannel(p, "ext:fake:synth"); p.patterns[0].notes[1] = p.patterns[0].notes[0]; p.patterns[0].notes[1][0].uid = newUid(); p.channels[1].insert = 2;
        Player a(p); a.run(20000); CHECK(finite(a.l)); CHECK(finite(a.r));
        CHECK(a.run(10) == doctest::Approx(instrument ? kNote : 2 * kNote));    // the other one plays on; the broken effect is out
        auto ev = a.poll(); REQUIRE(count(ev, ExternalEvent::Failed) == 1); CHECK(count(a.poll(), ExternalEvent::Failed) == 0);
        for (auto& e : ev) if (e.kind == ExternalEvent::Failed) { CHECK(e.message.find("Fake") != std::string::npos); CHECK(e.id == (instrument ? p.channels[0].id : p.inserts[1].fx[0].id)); }
        Project copy = p; a.e.captureExternal(copy);
        const int made = s.fake->stats->made; a.edit(p); a.run(1000); CHECK(s.fake->stats->made == made);    // stays out, no rebuild by edits
        CHECK(a.e.reviveExternal(instrument ? p.channels[0].id : p.inserts[1].fx[0].id)); CHECK(s.fake->stats->made == made + 1); a.run(500); CHECK(finite(a.l));
        RenderOptions o; o.pattern = 0; o.workers = 0; o.tail = 0; const Audio r = renderOffline(share(p), o); CHECK(finite(r.l)); CHECK_FALSE(r.warnings.empty());
    }
}

TEST_CASE("external: plug-ins that cannot start, slow ones, worker threads") {
    Setup s; Project p = song(); addFx(p, 1, 0, "ext:fake:nostart"); addFx(p, 2, 0, "ext:fake:slow");
    ops::addChannel(p, "ext:fake:nostart"); p.patterns[0].notes[1] = p.patterns[0].notes[0];
    Engine e(kSr, 3); e.setProject(share(p)); e.play(); std::vector<float> l(44100), r(44100); e.process(l.data(), r.data(), 44100);
    CHECK(l.back() == doctest::Approx(kNote)); CHECK(count(e.pollExternal(), ExternalEvent::Failed) == 2);
}

TEST_CASE("external: sidechain, also after an insert moved") {
    Setup s; Project p = song(); addFx(p, 2, 0, "ext:fake:sc"); p.inserts[2].fx[0].params[2] = 1;
    Player a(p); CHECK(a.run(5000) == doctest::Approx(2 * kNote));               // insert 1 itself and through the sidechain
    ops::moveInsert(p, 1, 3); CHECK(p.inserts[1].fx[0].params[2] == 3); a.edit(p); CHECK(a.run(8000) == doctest::Approx(2 * kNote)); CHECK(s.fake->stats->made == 2);
    a.e.setParam(p.resolve("mx/1/fx/" + p.inserts[1].fx[0].id + "/sc"), 0); CHECK(a.run(3000) == doctest::Approx(kNote));
}

TEST_CASE("external: offline renders use their own instances with the captured state; a single instance is borrowed") {
    Setup s; Project p = song(); addFx(p, 1, 0, "ext:fake:fx"); Player a(p); a.run(3000);
    static_cast<FakeFx*>(s.fake->last[1])->state = 9;
    Project copy = p; a.e.captureExternal(copy);
    RenderOptions o; o.pattern = 0; o.workers = 0; o.tail = 0; o.live = &a.e;
    const int made = s.fake->stats->made; Audio r = renderOffline(share(copy), o);
    CHECK(s.fake->stats->made == made + 2); CHECK(s.fake->stats->offline == 2); CHECK(s.fake->stats->alive == 2); CHECK(r.l[10000] == doctest::Approx(kNote)); CHECK(r.warnings.empty());

    for (const bool instrument : { true, false }) {
        CAPTURE(instrument);
        Project q = song(instrument ? "ext:fake:once" : "ext:fake:synth"); if (!instrument) addFx(q, 1, 0, "ext:fake:once");
        Player b(q); const float level = b.run(3000); Core* once = s.fake->last.back(); const std::string id = instrument ? q.channels[0].id : q.inserts[1].fx[0].id;
        once->state = 5;
        // without the live engine the render goes on without it
        RenderOptions n; n.pattern = 0; n.workers = 0; n.tail = 0; const Audio without = renderOffline(share(q), n); CHECK(without.warnings.size() == 1);
        std::atomic<bool> stop { false }; std::thread audio([&] { std::vector<float> l(256), rr(256); while (!stop) b.e.process(l.data(), rr.data(), 256); });
        n.live = &b.e; Audio with; std::thread exporter([&] { with = renderOffline(share(q), n); }); exporter.join(); stop = true; audio.join();
        CHECK(with.warnings.empty()); CHECK(with.l[10000] == doctest::Approx(level));
        CHECK(once->state == 5); b.run(100); b.e.seek(0); CHECK(b.run(10000) == doctest::Approx(level)); CHECK(b.e.externalPlugin(id).get() == static_cast<ExternalPlugin*>(once));
    }
}

TEST_CASE("external: note expression, and fallbacks for plug-ins without it") {
    Setup s;
    for (const bool keys : { false, true }) {
        CAPTURE(keys);
        Project p = song(keys ? "ext:fake:keys" : "ext:fake:synth"); p.channels[0].pitch = 200; p.patterns[0].notes[0][0].fine = 60;
        p.patterns[0].notes[0].push_back({ 96, 96, 72, .8f, 0, 0, true, false, false, newUid() });      // slide note
        Player a(p); a.run(30000);
        auto* x = static_cast<FakeSynth*>(s.fake->last.back());
        REQUIRE(x->log.size() >= 1);
        if (keys) { CHECK(x->log[0].key == 63); REQUIRE(x->log.size() >= 2); CHECK(x->log[1].key == 74); CHECK(x->cents == 0); CHECK(x->voices.size() == 1); }
        else { CHECK(x->log[0].key == doctest::Approx(60.6f)); CHECK(x->cents == 200); }
        a.e.stop(); a.run(5000); CHECK(x->voices.empty());
    }
}

TEST_CASE("external: a full rebuild does not leave notes hanging") {
    Setup s; Project p = song(); Player a(p); a.run(3000); auto* x = static_cast<FakeSynth*>(s.fake->last[0]); CHECK(x->voices.size() == 1);
    ops::addInsert(p); a.edit(p); a.run(3000); CHECK(x->voices.size() <= 1); a.e.stop(); a.run(3000); CHECK(x->voices.empty());
}

TEST_CASE("external: edits, polling and captures while another thread plays") {
    Setup s; Project p = song(); addFx(p, 1, 0, "ext:fake:fx"); addFx(p, 3, 0, "ext:fake:lat"); Engine e(kSr, 2); e.setProject(share(p)); e.play();
    std::atomic<bool> stop { false }; std::vector<float> worst; std::thread audio([&] { std::vector<float> l(300), r(300); while (!stop) { e.process(l.data(), r.data(), 300); if (!finite(l)) worst.push_back(0); } });
    for (int i = 0; i < 150; i++) {
        switch (i % 6) {
            case 0: ops::addInsert(p); break;
            case 1: std::swap(p.inserts[1].fx[0], p.inserts[1].fx[1 + i % 3]); std::swap(p.inserts[1].fx[0], p.inserts[1].fx[1 + i % 3]); p.channels[0].params[0] = (float)(i % 10) / 10; break;
            case 2: p.inserts[1].fx[0].data = json { { "state", i } }.dump(); break;
            case 3: p.channels[0].insert = 1 + i % 3; break;
            case 4: { Project c = p; e.captureExternal(c); break; }
            default: e.pollExternal(); break;
        }
        e.setProject(share(p)); std::this_thread::sleep_for(std::chrono::microseconds(700 * (i % 5)));
        if (p.inserts.size() > 40) ops::removeInsert(p, 20);
    }
    stop = true; audio.join(); CHECK(worst.empty()); CHECK(s.fake->stats->made == 3);
}

TEST_CASE("external: presets, swapping modules and the archive format") {
    Setup s; Project p = song(); addFx(p, 1, 0, "ext:fake:sc"); PFx& f = p.inserts[1].fx[0]; f.params[2] = 4;
    const ModuleDef def = *s.fake->def("ext:fake:sc", "");
    ops::applyPreset(f, def, Preset { "a", "", { { 0, .9f } }, "{\"state\":3}" }); CHECK(f.params[0] == .9f); CHECK(f.params[2] == 4); CHECK(f.data == "{\"state\":3}");
    ops::applyPreset(f, *moduleDef(f), Preset { "b", "", {}, "{\"state\":4}" }); CHECK(f.params[0] == .9f); CHECK(f.data == "{\"state\":4}");
    ops::setModule(f, "gain"); CHECK_FALSE(f.ext.def); CHECK(moduleDef(f)); ops::setModule(f, "ext:fake:fx"); CHECK(f.params.size() == 2); CHECK(json::parse(f.data)["state"] == 1);
    ops::setModule(p.channels[0], "supersaw"); CHECK(moduleDef(p.channels[0])->id == "supersaw"); ops::setModule(p.channels[0], "ext:fake:synth"); CHECK(p.channels[0].params.size() == 2);
    const auto file = (std::filesystem::temp_directory_path() / "tk-external-test.taktwerk").string();
    f.params[1] = .3f; p.saveFile(file); const auto q = Project::loadFile(file); std::filesystem::remove(file);
    CHECK(q->inserts[1].fx[0].params == f.params); CHECK(json::parse(q->inserts[1].fx[0].data) == json::parse(f.data)); CHECK(q->channels[0].type == "ext:fake:synth");
}

#ifdef TK_COUNT_HEAP
TEST_CASE("external: playing, taking edits over and reports from process() do not touch the heap") {
    Setup s; Project p = song(); addFx(p, 1, 0, "ext:fake:chatty"); addFx(p, 2, 0, "ext:fake:lat"); addFx(p, 2, 1, "ext:fake:nan"); ops::addChannel(p, "ext:fake:keys"); p.patterns[0].notes[1] = p.patterns[0].notes[0]; p.channels[1].insert = 2;
    Engine e(kSr, 0); e.setProject(share(p)); e.play(); std::vector<float> l(512), r(512); e.process(l.data(), r.data(), 512);
    auto heard = [&] { tk_test::mallocs = 0; tk_test::counting = true; for (int i = 0; i < 40; i++) e.process(l.data(), r.data(), 512); tk_test::counting = false; return tk_test::mallocs; };
    CHECK(heard() == 0);
    { tk_test::mallocs = 0; tk_test::counting = true; Note n; n.id = 3; e.liveNoteOn(0, n, 5); e.liveNoteOff(0, 3, 90); e.process(l.data(), r.data(), 512); tk_test::counting = false; CHECK(tk_test::mallocs == 0); }
    p.channels[0].params[0] = .9f; std::swap(p.inserts[2].fx[0], p.inserts[2].fx[4]); e.setProject(share(p)); CHECK(heard() == 0);
    ops::addInsert(p); e.setProject(share(p)); CHECK(heard() == 0);
}
#endif

TEST_CASE("live notes from the audio callback sound at their exact frame") {
    Setup s; Project p = song(); p.patterns[0].notes[0].clear(); addFx(p, 1, 0, "ext:fake:fx");
    for (const bool playing : { false, true }) {
        CAPTURE(playing);
        Engine e(kSr, 0); e.setProject(share(p)); if (playing) e.play();
        std::vector<float> l(2048), r(2048); e.process(l.data(), r.data(), 512);
        auto first = [&](int n) { for (int i = 0; i < n; i++) if (l[(size_t)i] != 0) return i; return -1; };
        auto last = [&](int n) { for (int i = n; i-- > 0;) if (l[(size_t)i] != 0) return i; return -1; };
        Note note; note.id = 5; note.vel = .8f;
        e.liveNoteOn(0, note, 77); e.process(l.data(), r.data(), 512); CHECK(first(512) == 77); CHECK(l[511] == doctest::Approx(kNote));
        e.liveNoteOff(0, 5, 301); e.process(l.data(), r.data(), 512); CHECK(last(512) == 300);
        // beyond the first block of the call, beyond the whole call, and on and off in one call
        e.liveNoteOn(0, note, 700); e.liveNoteOff(0, 5, 900); e.process(l.data(), r.data(), 512); CHECK(first(512) == -1);
        e.process(l.data(), r.data(), 512); CHECK(first(512) == 188); CHECK(last(512) == 387);
        e.liveNoteOn(0, note, 10); e.liveNoteOff(0, 5, 10); e.process(l.data(), r.data(), 512); CHECK(first(512) == -1);
        // the message thread's noteOff ends a live note; a wrong channel is ignored
        e.liveNoteOn(0, note, 0); e.liveNoteOn(99, note, 0); e.process(l.data(), r.data(), 512); CHECK(first(512) == 0);
        e.noteOff(0, 5); e.process(l.data(), r.data(), 512); CHECK(first(512) == -1);
        // they survive an edit that is taken over in the same call
        e.liveNoteOn(0, note, 100); p.inserts[3].vol = .5f; e.setProject(share(p)); e.process(l.data(), r.data(), 512); CHECK(first(512) == 100);
    }
}

TEST_CASE("fine automation follows the curve tick by tick; old curves stay on the 6 tick grid") {
    Project p = *Project::empty(); const int k = ops::addAuto(p, "mx/1/vol", 384); REQUIRE(k == 0); CHECK(p.autos[0].fine);
    p.autos[0].pts = { { 0, 0, 0, false, false }, { 384, 1, 0, false, false } };
    PClip c {}; c.type = PClip::Auto; c.ref = 0; c.d = 100; c.track = 1; c.uid = newUid(); p.clips.push_back(c);
    PClip fill {}; fill.type = PClip::Pattern; fill.ref = 0; fill.d = 384; fill.uid = newUid(); p.clips.push_back(fill);
    CHECK(Project::load(p.save())->autos[0].fine);
    for (const bool fine : { false, true }) for (const int block : { 128, 37 }) {
        CAPTURE(fine); CAPTURE(block); p.autos[0].fine = fine;
        Sequencer q; q.prepare(kSr); q.setProject(share(p)); q.setMode(Sequencer::Song, 0); q.setLoop(false); q.play(0);
        std::vector<Event> ev; ev.reserve(4096); std::vector<std::pair<int64_t, float>> got; int64_t at = 0;
        for (int i = 0; i < 40000 / block; i++, at += block) { ev.clear(); q.advance(block, ev); for (const auto& e : ev) if (e.type == Event::Param) got.push_back({ at + e.offset, e.value }); }
        const double fpt = 60 / (130.0 * kPPQ) * kSr;
        REQUIRE(got.size() == (fine ? 101u : 17u));
        const float to = p.autos[0].addr.def.max, from = p.autos[0].addr.def.min;
        for (size_t i = 0; i < got.size(); i++) {
            const double tick = fine ? (double)i : 6.0 * (double)i;
            CHECK(std::abs((double)got[i].first - tick * fpt) <= 1);
            CHECK(got[i].second == doctest::Approx(from + (to - from) * tick / 384).epsilon(1e-4));
        }
    }
}

TEST_CASE("playIn starts the transport at the exact frame") {
    Setup s; Project p = song();
    for (const bool audioThread : { false, true }) for (const int wait : { 0, 1, 127, 128, 5000, 44117 }) {
        CAPTURE(audioThread); CAPTURE(wait);
        Engine e(kSr, 0); e.setProject(share(p)); std::vector<float> l(512), r(512); e.process(l.data(), r.data(), 512);
        std::vector<float> all;
        if (audioThread) e.livePlayIn(wait); else e.playIn(wait);
        while (all.size() < 46000) { e.process(l.data(), r.data(), 300); all.insert(all.end(), l.begin(), l.begin() + 300); CHECK(e.playing() == ((int)all.size() > wait)); }
        size_t first = 0; while (first < all.size() && all[first] == 0) first++;
        CHECK((int)first == wait);
    }
    Engine e(kSr, 0); e.setProject(share(p)); std::vector<float> l(512), r(512);
    e.playIn(1000); e.process(l.data(), r.data(), 512); e.stop(); e.process(l.data(), r.data(), 512); e.process(l.data(), r.data(), 512); CHECK_FALSE(e.playing()); CHECK(l[511] == 0);
    e.playIn(100000); e.play(); e.process(l.data(), r.data(), 512); CHECK(e.playing()); CHECK(l[0] != 0);
}

TEST_CASE("external: a project reloaded without the plug-in becomes a different one when it is found again") {
    Setup s; Project p = song(); addFx(p, 1, 0, "ext:fake:fx"); p.inserts[1].fx[0].params[0] = .25f; const std::string saved = p.save();
    s.fake->stats->installed = {};
    const Project gone = *Project::load(saved);
    Player a(gone); a.run(3000); CHECK(a.run(10) == 0); CHECK(s.fake->stats->made == 0);
    s.fake->stats->installed = { "synth", "fx" };
    Project back = gone; ops::relinkExternal(back);
    CHECK_FALSE(back == gone); CHECK_FALSE(back.channels[0].ext == gone.channels[0].ext); CHECK_FALSE(back.inserts[1].fx[0] == gone.inserts[1].fx[0]);
    CHECK(back.channels[0].data == gone.channels[0].data);
    a.edit(back); a.e.seek(0); CHECK(a.run(6000) == doctest::Approx(kNote * .5f)); CHECK(s.fake->stats->made == 2);
    Project other = back; other.inserts[3].vol = .3f; a.edit(other); a.run(3000); CHECK(s.fake->stats->made == 2);
}

TEST_CASE("external: a value set live and not in the next project goes back; what the plug-in changed itself stays") {
    Setup s; Project p = song(); addFx(p, 1, 0, "ext:fake:fx"); const std::string path = "mx/1/fx/" + p.inserts[1].fx[0].id + "/1", ch = "ch/" + p.channels[0].id + "/p/1";
    Player a(p); a.run(3000); auto* synth = s.fake->last[0]; auto* fx = s.fake->last[1];
    // heard, then undone before the engine saw a project with the value
    a.e.setParam(p.resolve(path), .9f); a.e.setParam(p.resolve(ch), 1); a.run(500); CHECK(fx->p1 == .9f); CHECK(synth->p1 == 1);
    a.edit(p); a.run(500); CHECK(fx->p1 == .5f); CHECK(synth->p1 == .5f); CHECK(a.run(3000) == doctest::Approx(kNote));
    // both sent before the audio thread looks
    a.e.setParam(p.resolve(path), .9f); a.edit(p); a.run(500); CHECK(fx->p1 == .5f);
    // a value sent after the project stays
    a.edit(p); a.e.setParam(p.resolve(path), .8f); a.run(500); CHECK(fx->p1 == .8f);
    a.edit(p); a.run(500); CHECK(fx->p1 == .5f);
    // a program change inside the plug-in, not yet captured, survives an unrelated edit
    fx->p1 = .7f; p.inserts[3].vol = .3f; a.edit(p); a.run(500); CHECK(fx->p1 == .7f);
    a.e.setParam(p.resolve(path), .2f); a.run(100); fx->setup.host->parameterChanged(0, .6f); fx->p1 = .6f; a.edit(p); a.run(500); CHECK(fx->p1 == .6f);
}
