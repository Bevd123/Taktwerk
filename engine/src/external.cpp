// External modules: provider, instances, the guarding wrappers, and the ways between a plug-in and the project.
#include "external_host.h"
#include "tk/dsp.h"
#include "json.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <limits>
#include <map>
#include <set>
#include <thread>

namespace tk {
namespace detail { uint64_t enableFtz(); void restoreFp(uint64_t); }
namespace {
std::mutex providerLock; std::shared_ptr<ExternalProvider> provider;
constexpr int kMaxLatency = 1 << 18;          // about 6 s at 44.1 kHz: beyond that a report is nonsense
constexpr float kInsane = 1000.f;             // +60 dB: not a signal any more
constexpr int kHeld = 128, kQueue = 4096;
std::atomic<uint64_t> serials { 1 };
}
void setExternalProvider(std::shared_ptr<ExternalProvider> p) { const std::lock_guard g(providerLock); provider = std::move(p); }
std::shared_ptr<ExternalProvider> externalProvider() { const std::lock_guard g(providerLock); return provider; }
float ExternalPlugin::paramValue(int) const { return std::numeric_limits<float>::quiet_NaN(); }
bool PExt::operator==(const PExt& o) const {
    if (missing != o.missing) return false;                   // relinked: the project has changed
    if (def == o.def) return true;
    return def && o.def && std::equal(def->params.begin(), def->params.end(), o.def->params.begin(), o.def->params.end(), [](const ParamDef& a, const ParamDef& b) { return a.id == b.id; });
}

namespace ext {
namespace {
/** bounded lock free queue, any number of producers (Vyukov) */
struct Queue {
    struct Item { uint8_t type; int index; float value; };
    struct Cell { std::atomic<uint32_t> seq; Item item; };
    std::unique_ptr<Cell[]> cell; std::atomic<uint32_t> head { 0 }, tail { 0 }; std::atomic<bool> lost { false };
    Queue() : cell(std::make_unique<Cell[]>(kQueue)) { for (uint32_t i = 0; i < kQueue; i++) cell[i].seq.store(i, std::memory_order_relaxed); }
    void push(Item x) noexcept {
        for (uint32_t at = tail.load(std::memory_order_relaxed);;) {
            Cell& c = cell[at % kQueue]; const int32_t d = (int32_t)(c.seq.load(std::memory_order_acquire) - at);
            if (d == 0) { if (tail.compare_exchange_weak(at, at + 1, std::memory_order_relaxed)) { c.item = x; c.seq.store(at + 1, std::memory_order_release); return; } }
            else if (d < 0) { lost.store(true, std::memory_order_relaxed); return; }
            else at = tail.load(std::memory_order_relaxed);
        }
    }
    bool pop(Item& x) {                  // one consumer
        const uint32_t at = head.load(std::memory_order_relaxed); Cell& c = cell[at % kQueue];
        if (c.seq.load(std::memory_order_acquire) != at + 1) return false;
        x = c.item; c.seq.store(at + kQueue, std::memory_order_release); head.store(at + 1, std::memory_order_relaxed); return true;
    }
};
enum : uint8_t { kBegin, kChange, kEnd, kState };

struct HostLink;
thread_local const HostLink* setting = nullptr;          // inside our own setParam: the plug-in's echo is not a change

struct HostLink final : ExternalHost {
    Queue q; std::vector<int> back /* plug-in index -> project index */; std::unique_ptr<std::atomic<float>[]> applied /* by project index: what the plug-in has */; std::unique_ptr<std::atomic<bool>[]> touched /* between begin and end: the user's hand wins */, pushed /* set by the engine since the last project */;
    bool known(int i) const { return i >= 0 && i < (int)back.size() && back[(size_t)i] >= 0; }
    void gestureBegin(int i) noexcept override { if (setting != this && known(i)) { touched[(size_t)back[(size_t)i]].store(true); q.push({ kBegin, back[(size_t)i], 0 }); } }
    void parameterChanged(int i, float v) noexcept override { if (setting == this || !known(i) || !std::isfinite(v)) return; applied[(size_t)back[(size_t)i]].store(v, std::memory_order_relaxed); pushed[(size_t)back[(size_t)i]].store(false); q.push({ kChange, back[(size_t)i], v }); }
    void gestureEnd(int i) noexcept override { if (setting != this && known(i)) { touched[(size_t)back[(size_t)i]].store(false); q.push({ kEnd, back[(size_t)i], 0 }); } }
    void stateChanged() noexcept override { if (setting != this) q.push({ kState, 0, 0 }); }
};
enum : int { kOk, kThrew, kBadSignal, kNoInstance };
struct Held { int64_t id; float key, vel, pan, fine; };
struct Gesture { bool explicit_; std::chrono::steady_clock::time_point last; };
}

struct Core {
    std::string id, type, title; bool isFx = false, absent = false /* not installed */, offline = false; double sr = 44100;
    std::shared_ptr<const ModuleDef> def /* the project's order */, own /* the plug-in's */;
    std::vector<int> map;                                       // project index -> plug-in index, -1: not forwarded
    std::shared_ptr<HostLink> host = std::make_shared<HostLink>();
    std::unique_ptr<Instrument> inst; std::unique_ptr<Effect> fx; ExternalPlugin* plug = nullptr;
    std::atomic<uint64_t> owner { 0 }, borrower { 0 }; std::atomic<int> busy { 0 }, lat { 0 }, fail { kOk }, returns { 0 } /* times an export gave the instance back */;
    std::array<Held, kHeld> held {}; int nheld = 0;             // audio thread of the driving wrapper
    std::mutex control;                                         // everything below, and control side calls into the plug-in
    std::string wanted /* the data the project asked for last */, captured; bool reported = false; std::atomic<bool> retired { false };
    std::map<int, Gesture> gestures;
    bool alive() const { return (inst || fx) && fail.load(std::memory_order_relaxed) == kOk; }
    void broke(int why) { int ok = kOk; fail.compare_exchange_strong(ok, why); }
    int readLatency() { try { return clampv(fx ? fx->latency() : inst ? inst->latency() : 0, 0, kMaxLatency); } catch (...) { broke(kThrew); return 0; } }
};
int latency(const Core& c) { return c.lat.load(std::memory_order_relaxed); }
bool failed(const Core& c) { return c.fail.load(std::memory_order_relaxed) != kOk; }
bool missing(const Core& c) { return c.absent; }
const std::string& name(const Core& c) { return c.title; }

namespace {
/** a call into plug-in code: no exception gets out, the float mode survives. false: it is broken now */
template <class F> bool guarded(Core& c, F&& f) {
    const uint64_t fp = detail::enableFtz(); bool ok = true;
    try { f(); } catch (...) { c.broke(kThrew); ok = false; }
    detail::restoreFp(fp); return ok;
}
bool sane(const float* x, int n) { bool ok = true; for (int k = 0; k < n; k++) ok &= std::abs(x[k]) <= kInsane; return ok; }   // false for NaN too

/** exclusive use of the instance for one call of a wrapper */
struct Use {
    Core& c; bool ok;
    Use(Core& core, uint64_t serial) : c(core) {
        c.busy.fetch_add(1); const uint64_t b = c.borrower.load();
        ok = c.alive() && (b ? b == serial : c.owner.load() == serial);
    }
    ~Use() { c.busy.fetch_sub(1); }
    explicit operator bool() const { return ok; }
};

/** what both wrappers do; B is Instrument or Effect */
template <class B> struct Wrapper : B, Module {
    std::shared_ptr<Core> core; const uint64_t serial = serials.fetch_add(1);
    float tempo = 120; int seen = 0; bool rolling = false, haveTransport = false; double tick = 0;
    // an export borrows the live instance: how to give it back
    bool borrowed = false; std::string liveData; std::vector<float> liveValues; std::string liveWanted; double liveSr = 0;

    explicit Wrapper(const std::shared_ptr<Core>& c) : B(*c->def), core(c) {
        seen = c->returns.load(); uint64_t none = 0; c->owner.compare_exchange_strong(none, serial);            // a new instance is ours from the start
    }
    B* target() const { if constexpr (std::is_same_v<B, Instrument>) return core->inst.get(); else return core->fx.get(); }
    template <class F> void call(F&& f) { if (const Use u { *core, serial }) guarded(*core, [&] { f(*target()); }); }
    void send(int k, float v, bool immediate) {                   // inside a Use
        const int to = core->map[(size_t)k]; if (to < 0) return;
        core->host->applied[(size_t)k].store(v, std::memory_order_relaxed);
        setting = core->host.get(); guarded(*core, [&] { target()->setParam(to, v, immediate); }); setting = nullptr;
    }
    void param(int k, float v, bool immediate) {
        if (k < 0 || k >= (int)this->v.size()) return; this->v[(size_t)k] = v;
        // a value that comes back late through the project must not pull the knob the user is holding
        if (const Use u { *core, serial }) if (immediate || !core->host->touched[(size_t)k].load()) { send(k, v, immediate); core->host->pushed[(size_t)k].store(!immediate); }
    }
    /** only what the engine set itself is taken back: values a plug-in changed on its own (its programs) stay */
    void revert(const std::vector<float>& project, const std::vector<char>& automated) override {
        const Use u { *core, serial }; if (!u) return;
        for (size_t k = 0; k < std::min(this->v.size(), project.size()); k++) {
            if (!core->host->pushed[k].exchange(false) || (k < automated.size() && automated[k]) || core->host->touched[k].load()) continue;
            this->v[k] = project[k];
            if (core->host->applied[k].load(std::memory_order_relaxed) != project[k]) send((int)k, project[k], false);
        }
    }
    void sync() {                                                 // inside a Use
        for (size_t k = 0; k < this->v.size(); k++) if (core->host->applied[k].load(std::memory_order_relaxed) != this->v[k]) send((int)k, this->v[k], false);
        guarded(*core, [&] { target()->setTempo(tempo); if (haveTransport) target()->transport(rolling, tick); });
    }
    /** inside a Use: what changed while an export had the instance was not heard by it */
    void catchUp() { if (const int r = core->returns.load(); r != seen && !borrowed) { seen = r; sync(); } }
    void position(const ExternalPosition& p) override { if (core->plug) if (const Use u { *core, serial }) guarded(*core, [&] { core->plug->position(p); }); }
    void release() {
        if (!borrowed) return;
        const std::lock_guard g(core->control);
        guarded(*core, [&] {
            B& t = *target(); t.setOffline(false); t.prepare(liveSr); t.setData(core->wanted == liveWanted ? liveData : core->wanted, builtinSamples());
            for (size_t k = 0; k < liveValues.size(); k++) if (core->map[k] >= 0) { t.setParam(core->map[k], liveValues[k], true); core->host->applied[k].store(liveValues[k]); }
            t.setTempo(tempo); t.settle(); core->lat.store(core->readLatency());
        });
        core->nheld = 0; core->returns.fetch_add(1); core->borrower.store(0); borrowed = false;
    }
};

struct ExtInstrument final : Wrapper<Instrument> {
    float cents = 0;
    using Wrapper::Wrapper;
    ~ExtInstrument() override { release(); }
    void setOffline(bool o) override { call([&](Instrument& t) { t.setOffline(o); }); }
    void prepare(double sr) override { call([&](Instrument& t) { t.prepare(sr); }); }
    void setData(std::string_view j, const SampleBank& s) override { call([&](Instrument& t) { t.setData(j, s); }); }
    void setParam(int k, float x, bool immediate) override { param(k, x, immediate); }
    void setTempo(double b) override { tempo = (float)b; call([&](Instrument& t) { t.setTempo(b); }); }
    void transport(bool p, double at) override { rolling = p; tick = at; haveTransport = true; call([&](Instrument& t) { t.transport(p, at); }); }
    void settle() override { call([&](Instrument& t) { t.settle(); }); if (const Use u { *core, serial }) core->lat.store(core->readLatency()); }
    int latency() const override { return ext::latency(*core); }
    bool tunes() const { return core->plug && core->plug->tunes(); }
    /** what the plug-in gets: without its own tuning, fine and channel pitch become whole keys */
    Note bent(Note n) const { if (!tunes()) { n.key = std::round(n.key + (n.fine + cents) / 100); n.fine = 0; } return n; }
    void start(Instrument& t, const Note& n) { t.noteOn(bent(n)); }
    void noteOn(const Note& n) override {
        call([&](Instrument& t) { if (core->nheld < kHeld) core->held[(size_t)core->nheld++] = { n.id, n.key, n.vel, n.pan, n.fine }; start(t, n); });
    }
    void forget(int64_t id) { int to = 0; for (int i = 0; i < core->nheld; i++) if (core->held[(size_t)i].id != id && id >= 0) core->held[(size_t)to++] = core->held[(size_t)i]; core->nheld = to; }
    void noteOff(int64_t id) override { call([&](Instrument& t) { forget(id); t.noteOff(id); }); }
    void kill(int64_t id) override { call([&](Instrument& t) { forget(id); t.kill(id); }); }
    void slide(float key, double seconds) override {
        call([&](Instrument& t) {
            if (core->plug && core->plug->slides()) { t.slide(key, seconds); return; }
            for (int i = 0; i < core->nheld; i++) { Held& h = core->held[(size_t)i]; if (std::lround(h.key) == std::lround(key)) continue; h.key = key; h.fine = 0; t.noteOff(h.id); start(t, { h.id, h.key, h.vel, h.pan, 0 }); }
        });
    }
    void setPitch(float c) override { cents = c; call([&](Instrument& t) { if (tunes()) t.setPitch(c); }); }
    void claim() override {
        const uint64_t was = core->owner.exchange(serial); if (was == serial) return;
        call([&](Instrument& t) { for (int i = 0; i < core->nheld; i++) t.noteOff(core->held[(size_t)i].id); core->nheld = 0; if (tunes()) t.setPitch(cents); sync(); });
    }
    void render(float* l, float* r, int n) override {
        const Use u { *core, serial }; if (!u) return;
        catchUp();
        float a[kMaxBlock] = {}, b[kMaxBlock] = {};
        if (!guarded(*core, [&] { core->inst->render(a, b, n); })) return;
        if (!sane(a, n) || !sane(b, n)) { core->broke(kBadSignal); return; }
        for (int k = 0; k < n; k++) { l[k] += a[k]; r[k] += b[k]; }
    }
    bool active() const override {
        const Use u { *core, serial }; if (!u) return false;
        bool on = false; guarded(*core, [&] { on = core->inst->active(); }); return on;
    }
};

struct ExtEffect final : Wrapper<Effect> {
    using Wrapper::Wrapper;
    ~ExtEffect() override { release(); }
    void setOffline(bool o) override { call([&](Effect& t) { t.setOffline(o); }); }
    void prepare(double sr) override { call([&](Effect& t) { t.prepare(sr); }); }
    void setData(std::string_view j, const SampleBank& s) override { call([&](Effect& t) { t.setData(j, s); }); }
    void setParam(int k, float x, bool immediate) override { param(k, x, immediate); }
    void setTempo(double b) override { tempo = (float)b; call([&](Effect& t) { t.setTempo(b); }); }
    void transport(bool p, double at) override { rolling = p; tick = at; haveTransport = true; call([&](Effect& t) { t.transport(p, at); }); }
    void settle() override { call([&](Effect& t) { t.settle(); }); if (const Use u { *core, serial }) core->lat.store(core->readLatency()); }
    int latency() const override { return ext::latency(*core); }
    double tail() const override {
        const Use u { *core, serial }; if (!u) return 0;
        double s = 0; guarded(*core, [&] { s = core->fx->tail(); }); return s >= 0 ? std::min(s, 1e7) : 1e7;
    }
    float gainReduction() const override { const Use u { *core, serial }; float g = 0; if (u) guarded(*core, [&] { g = core->fx->gainReduction(); }); return std::isfinite(g) ? g : 0; }
    void claim() override { const uint64_t was = core->owner.exchange(serial); if (was != serial) call([&](Effect&) { sync(); }); }
    void process(float* l, float* r, int n, const float* sl, const float* sr_) override {
        const Use u { *core, serial }; if (!u) return;
        catchUp();
        float a[kMaxBlock], b[kMaxBlock]; std::copy(l, l + n, a); std::copy(r, r + n, b);
        if (guarded(*core, [&] { core->fx->process(a, b, n, sl, sr_); })) {
            if (sane(a, n) && sane(b, n)) { std::copy(a, a + n, l); std::copy(b, b + n, r); }
            else core->broke(kBadSignal);                          // the input stays as it is
        }
    }
};

std::shared_ptr<const ModuleDef> lookUp(const std::string& type, const std::string& data) {
    const auto p = externalProvider(); if (!p) return nullptr;
    try { return p->def(type, data); } catch (...) { return nullptr; }
}

void wire(Core& c) {
    const size_t n = c.def->params.size(); c.map.assign(n, -1);
    c.host->applied = std::make_unique<std::atomic<float>[]>(n); c.host->touched = std::make_unique<std::atomic<bool>[]>(n); c.host->pushed = std::make_unique<std::atomic<bool>[]>(n);
    for (size_t k = 0; k < n; k++) { c.host->applied[k].store(c.def->params[k].def); c.host->touched[k].store(false); c.host->pushed[k].store(false); }
    if (!c.own) return;
    c.host->back.assign(c.own->params.size(), -1);
    for (size_t k = 0; k < n; k++) { const int i = c.def->params[k].id == "sc" ? -1 : c.own->index(c.def->params[k].id); c.map[k] = i; if (i >= 0) c.host->back[(size_t)i] = (int)k; }
}
/** creates the plug-in of a core; leaves it empty if it is not installed or cannot be started */
void create(Core& c, const std::string& data) {
    const auto p = externalProvider(); const auto own = lookUp(c.type, data);
    if (p && own) { c.own = own; c.title = own->name; }
    wire(c);                                   // before the plug-in exists: it may report from its first moment on
    if (!c.own) { c.absent = true; return; }
    const ExternalSetup setup { c.sr, c.offline, c.host };
    try {
        if (c.isFx) c.fx = p->effect(c.type, data, own, setup); else c.inst = p->instrument(c.type, data, own, setup);
    } catch (...) {}
    if (c.fx) c.plug = dynamic_cast<ExternalPlugin*>(c.fx.get()); else if (c.inst) c.plug = dynamic_cast<ExternalPlugin*>(c.inst.get()); else c.broke(kNoInstance);
}
/** the project's data against the running instance (control thread, audio runs) */
void want(Core& c, const std::string& data) {
    const std::lock_guard g(c.control);
    if (data == c.wanted) return;
    c.wanted = data;
    if (data == c.captured || !c.plug || !c.alive() || c.borrower.load()) return;
    c.captured.clear(); guarded(c, [&] { c.plug->restoreData(data); });
}
bool sameIds(const ModuleDef& a, const ModuleDef& b) { return std::equal(a.params.begin(), a.params.end(), b.params.begin(), b.params.end(), [](const ParamDef& x, const ParamDef& y) { return x.id == y.id; }); }
}

std::vector<std::shared_ptr<Core>> Registry::all() const {
    const std::lock_guard g(lock); std::vector<std::shared_ptr<Core>> out;
    std::erase_if(cores, [](const std::weak_ptr<Core>& w) { return w.expired(); });
    for (const auto& w : cores) if (auto c = w.lock()) out.push_back(std::move(c));
    return out;
}
std::shared_ptr<Core> Registry::find(std::string_view id, std::string_view type) const {
    const auto list = all();
    for (auto i = list.rbegin(); i != list.rend(); ++i) if (!(*i)->retired && (*i)->id == id && (type.empty() || (*i)->type == type)) return *i;
    return nullptr;
}
void Registry::retire(const Core& c) { for (auto& x : all()) if (x.get() == &c) x->retired = true; }

std::shared_ptr<Core> Registry::acquire(const std::string& id, const std::string& type, bool fx, const PExt& e, const std::string& data, const std::vector<const Core*>& taken) {
    static const auto nothing = std::make_shared<const ModuleDef>();
    std::shared_ptr<const ModuleDef> def = e.def;
    if (!def) def = lookUp(type, data);
    if (!def) def = nothing;
    const auto list = all();
    for (auto i = list.rbegin(); i != list.rend(); ++i) {
        Core& c = **i;
        if (c.retired || c.id != id || c.type != type || c.isFx != fx || std::find(taken.begin(), taken.end(), &c) != taken.end()) continue;
        if (!sameIds(*c.def, *def) || (c.absent && !e.missing && lookUp(type, data))) continue;   // installed since: build it
        want(c, data); return *i;
    }
    auto c = std::make_shared<Core>(); c->id = id; c->type = type; c->isFx = fx; c->sr = sr; c->offline = offline; c->def = def; c->title = def->name.empty() ? type : def->name; c->wanted = data;
    create(*c, data);
    // an export whose plug-in exists only once borrows the playing one
    if (lender && !c->absent && !c->inst && !c->fx) if (auto live = lender->find(id, type); live && live->alive() && sameIds(*live->def, *def)) return live;
    { const std::lock_guard g(lock); cores.push_back(c); }
    return c;
}

namespace {
/** an export takes the playing instance: it pauses there until the wrapper is destroyed */
template <class W> void borrow(W& w) {
    Core& c = *w.core;
    const std::lock_guard g(c.control);
    w.liveSr = c.sr; w.liveData = w.liveWanted = c.wanted;
    guarded(c, [&] { if (c.plug) if (auto now = c.plug->captureData(); !now.empty()) w.liveData = std::move(now); });
    w.liveValues.resize(c.def->params.size()); for (size_t k = 0; k < w.liveValues.size(); k++) w.liveValues[k] = c.host->applied[k].load();
    uint64_t none = 0; if (!c.borrower.compare_exchange_strong(none, w.serial)) return;
    w.borrowed = true;
    while (c.busy.load() > 0) std::this_thread::yield();
    c.nheld = 0;
}
}
std::unique_ptr<Instrument> wrapInstrument(const std::shared_ptr<Core>& c, Module*& m, bool exporting) {
    auto w = std::make_unique<ExtInstrument>(c); if (exporting && !c->offline && c->inst) borrow(*w); m = w.get(); return w;
}
std::unique_ptr<Effect> wrapEffect(const std::shared_ptr<Core>& c, Module*& m, bool exporting) {
    auto w = std::make_unique<ExtEffect>(c); if (exporting && !c->offline && c->fx) borrow(*w); m = w.get(); return w;
}

void describe(const std::string& type, const std::string& data, const std::vector<std::pair<std::string, float>>& stored, std::vector<float>& params, PExt& out) {
    const auto own = lookUp(type, data);
    std::set<std::string> extra; for (const auto& [id, v] : stored) if (!own || own->index(id) < 0) extra.insert(id);
    out.missing = !own;
    if (own && extra.empty()) out.def = own;
    else {   // a stand-in that carries what the plug-in (if any) does not list, so that nothing gets lost
        auto d = own ? std::make_shared<ModuleDef>(*own) : std::make_shared<ModuleDef>();
        if (!own) {
            d->id = type; d->data = data; d->name = type;
            const auto j = nlohmann::json::parse(data, nullptr, false);
            if (j.is_object()) if (const auto n = j.find("name"); n != j.end() && n->is_string()) d->name = n->get<std::string>();
        }
        for (const auto& [id, v] : stored) if (d->index(id) < 0) { ParamDef q; q.id = q.name = id; q.min = std::min(0.f, v); q.max = std::max(1.f, v); q.def = v; d->params.push_back(std::move(q)); }
        out.def = std::move(d);
    }
    params = out.def->defaults();
    for (const auto& [id, v] : stored) if (const int i = out.def->index(id); i >= 0) params[(size_t)i] = v;
}

namespace {
struct Where { std::string path /* prefix of a parameter path */; const std::vector<float>* params; };
bool locate(const Project& p, const Core& c, Where& w) {
    if (!c.isFx) { for (const auto& ch : p.channels) if (ch.id == c.id && ch.type == c.type) { w = { "ch/" + ch.id + "/p/", &ch.params }; return true; } return false; }
    for (size_t i = 0; i < p.inserts.size(); i++) for (const auto& f : p.inserts[i].fx) if (f.id == c.id && f.type == c.type) { w = { "mx/" + std::to_string(i) + "/fx/" + f.id + "/", &f.params }; return true; }
    return false;
}
}

void poll(Registry& reg, const Project& p, std::vector<ExternalEvent>& out, bool& realign) {
    const auto now = std::chrono::steady_clock::now();
    for (const auto& held : reg.all()) {
        Core& c = *held; if (c.retired) continue;
        const std::lock_guard g(c.control);
        Where w; const bool here = locate(p, c, w);
        auto event = [&](ExternalEvent::Kind kind, int k = -1, float v = 0, std::string text = {}) {
            ExternalEvent e; e.kind = kind; e.id = c.id; e.value = v; e.message = std::move(text);
            if (k >= 0) { e.paramId = c.def->params[(size_t)k].id; e.path = w.path + e.paramId; }
            out.push_back(std::move(e));
        };
        auto open = [&](int k, bool explicit_) { auto [i, fresh] = c.gestures.try_emplace(k, Gesture { explicit_, now }); if (fresh) event(ExternalEvent::ParamBegin, k); else { i->second.explicit_ |= explicit_; i->second.last = now; } };
        auto close = [&](int k) { if (c.gestures.erase(k)) event(ExternalEvent::ParamEnd, k); };
        Queue::Item x; bool state = false;
        for (int budget = kQueue * 2; budget > 0 && c.host->q.pop(x); budget--) {
            if (!here) continue;
            const int k = x.index;
            switch (x.type) {
                case kBegin: open(k, true); break;
                case kEnd: close(k); break;
                case kState: state = true; break;
                default: {
                    open(k, false);
                    if (!out.empty() && out.back().kind == ExternalEvent::ParamChange && out.back().id == c.id && out.back().paramId == c.def->params[(size_t)k].id) out.back().value = x.value;
                    else event(ExternalEvent::ParamChange, k, x.value);
                }
            }
        }
        if (!here) { c.host->q.lost.store(false); c.gestures.clear(); continue; }
        const bool lost = c.host->q.lost.exchange(false);
        // plug-ins that never say when a gesture ends: half a second of rest ends it
        std::vector<int> done; for (const auto& [k, ge] : c.gestures) if (lost || (!ge.explicit_ && now - ge.last > std::chrono::milliseconds(500))) done.push_back(k);
        for (int k : done) close(k);
        if (lost) for (size_t k = 0; k < c.def->params.size(); k++) c.host->touched[k].store(false);   // an end may be among the dropped
        if (state || lost) event(ExternalEvent::StateChanged);
        if (const int why = c.fail.load(); why != kOk && !c.reported) {
            c.reported = true;
            const std::string who = "Plug-in „" + c.title + "“ ";
            event(ExternalEvent::Failed, -1, 0, who + (why == kNoInstance ? "konnte nicht gestartet werden." : why == kBadSignal ? "liefert ungültige Signale und wurde überbrückt." : "hat einen Fehler gemeldet und wurde überbrückt."));
        }
        if (c.alive() && !c.borrower.load()) if (const int l = c.readLatency(); l != c.lat.load()) { c.lat.store(l); realign = true; event(ExternalEvent::Latency, -1, (float)l); }
    }
}

bool capture(Registry& reg, Project& p, std::string_view only) {
    // parameters under automation keep the project's own value
    std::set<std::string> automated;
    for (const auto& clip : p.clips) if (clip.type == PClip::Auto && clip.ref >= 0 && clip.ref < (int)p.autos.size()) automated.insert(p.autos[(size_t)clip.ref].target);
    bool any = false;
    auto take = [&](const std::string& id, const std::string& type, std::string& data, std::vector<float>& params, const PExt& e, const std::string& path) {
        if (!isExternal(type) || (!only.empty() && only != id)) return;
        const auto held = reg.find(id, type); if (!held) return;
        Core& c = *held; const std::lock_guard g(c.control);
        if (!c.plug || !c.alive() || c.borrower.load()) return;
        std::string now; if (!guarded(c, [&] { now = c.plug->captureData(); })) return;
        if (!now.empty()) { c.captured = now; data = std::move(now); any = true; }
        if (!e.def) return;
        for (size_t k = 0; k < std::min(params.size(), e.def->params.size()); k++) {
            const std::string& pid = e.def->params[k].id; const int j = c.own->index(pid);
            if (j < 0 || pid == "sc" || automated.count(path + pid)) continue;
            float v = std::numeric_limits<float>::quiet_NaN(); guarded(c, [&] { v = c.plug->paramValue(j); });
            if (std::isfinite(v)) { params[k] = v; any = true; }
        }
    };
    for (auto& ch : p.channels) take(ch.id, ch.type, ch.data, ch.params, ch.ext, "ch/" + ch.id + "/p/");
    for (size_t i = 0; i < p.inserts.size(); i++) for (auto& f : p.inserts[i].fx) take(f.id, f.type, f.data, f.params, f.ext, "mx/" + std::to_string(i) + "/fx/" + f.id + "/");
    return any;
}
std::shared_ptr<ExternalPlugin> pluginOf(const Registry& reg, std::string_view id) {
    auto c = reg.find(id); if (!c || !c->plug) return nullptr;
    ExternalPlugin* p = c->plug; return { std::move(c), p };
}
} // namespace ext

const ModuleDef* moduleDef(const PChannel& c) { if (isExternal(c.type)) return c.ext.def.get(); auto i = Defs::get().instruments.find(c.type); return i == Defs::get().instruments.end() ? nullptr : &i->second; }
const ModuleDef* moduleDef(const PFx& f) { if (isExternal(f.type)) return f.ext.def.get(); auto i = Defs::get().effects.find(f.type); return i == Defs::get().effects.end() ? nullptr : &i->second; }

namespace {
/** a module of its own, outside any graph: the plug-in itself, not wrapped */
template <class F> auto standalone(std::string_view type, std::string_view data, F&& make) {
    decltype(make(*externalProvider(), std::shared_ptr<const ModuleDef>(), ExternalSetup())) out;
    const auto p = externalProvider(); if (!p) return out;
    try { if (const auto d = p->def(type, data)) out = make(*p, d, ExternalSetup {}); } catch (...) {}
    return out;
}
}
std::unique_ptr<Instrument> makeInstrument(std::string_view type, std::string_view data) {
    if (!isExternal(type)) return makeInstrument(type);
    return standalone(type, data, [&](ExternalProvider& p, const std::shared_ptr<const ModuleDef>& d, const ExternalSetup& s) { return p.instrument(type, data, d, s); });
}
std::unique_ptr<Effect> makeEffect(std::string_view type, std::string_view data) {
    if (!isExternal(type)) return makeEffect(type);
    return standalone(type, data, [&](ExternalProvider& p, const std::shared_ptr<const ModuleDef>& d, const ExternalSetup& s) { return p.effect(type, data, d, s); });
}
} // namespace tk
