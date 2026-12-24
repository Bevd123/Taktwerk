// The audio graph: channels, inserts with FX chains, sends, sidechains, audio clips. Port of js/audio/graph.js,
// plus latency compensation: every path into a node is delayed to the latest one.
#include "tk/engine.h"
#include "tk/stretch.h"
#include <chrono>
#include <cstdint>

namespace tk {
namespace detail {
uint64_t enableFtz(); void restoreFp(uint64_t);
// module factories, replaceable by tests
std::unique_ptr<Instrument> (*instrumentFactory)(std::string_view) = makeInstrument;
std::unique_ptr<Effect> (*effectFactory)(std::string_view) = makeEffect;
// nanoseconds of work beside the longest job from which on a worker is worth waking; tests set 0
float parallelThreshold = 6000;
}
namespace {
constexpr double kGlide = .006, kCross = .01;     // the crossfader moves whole decks: a slower glide
constexpr float kSilent = 1e-6f;
constexpr int kSlots = 8, kEqChunk = 16, kMaxCmds = 8192;
constexpr double kFadeIn = .03, kMute = .015, kDeclick = .004;   // parts coming and going, mute clicks, step removal
constexpr int64_t kForever = INT64_C(1) << 40;

struct Buf { alignas(32) float l[kMaxBlock], r[kMaxBlock]; };
void zero(float* l, float* r, int n) { std::fill(l, l + n, 0.f); std::fill(r, r + n, 0.f); }
void copy(float* dl, float* dr, const float* l, const float* r, int n) { std::copy(l, l + n, dl); std::copy(r, r + n, dr); }
void add(float* dl, float* dr, const float* l, const float* r, int n) { for (int k = 0; k < n; k++) { dl[k] += l[k]; dr[k] += r[k]; } }
/** crossfader gain of one side, exactly 1 and 0 at the ends */
float crossGain(int side, float x) { if (side == 0) return 1; if (side == 2) x = 1 - x; return x <= 0 ? 1.f : x >= 1 ? 0.f : std::cos(x * kPi / 2); }
float peakOf(const float* l, const float* r, int n) { float p = 0; for (int k = 0; k < n; k++) p = std::max(p, std::max(std::abs(l[k]), std::abs(r[k]))); return p; }
void settle(Smooth& s) { s.y = s.t; }
/** NaN and infinity from a module or a sample must not reach filters, reverbs and the master */
void scrub(float* l, float* r, int n) { for (int k = 0; k < n; k++) { l[k] = l[k] - l[k] == 0 ? l[k] : 0.f; r[k] = r[k] - r[k] == 0 ? r[k] : 0.f; } }
/** out = in * gain (smoothed), may be in place */
void scale(Smooth& g, float* dl, float* dr, const float* l, const float* r, int n) {
    if (!g.still()) { for (int k = 0; k < n; k++) { const float x = g.next(); dl[k] = l[k] * x; dr[k] = r[k] * x; } return; }
    settle(g); const float x = g.y; for (int k = 0; k < n; k++) { dl[k] = l[k] * x; dr[k] = r[k] * x; }
}
void pan(Smooth& p, float* l, float* r, int n) {
    if (!p.still()) { for (int k = 0; k < n; k++) panStereo(l + k, r + k, 1, p.next()); return; }
    settle(p); panStereo(l, r, n, p.y);
}
/** linear fade that really arrives */
struct Ramp {
    float y = 1, t = 1, step = 1;
    void init(float from, float to, int frames) { y = from; t = to; step = 1.f / (float)std::max(1, frames); }
    bool done() const { return y == t; }
    bool unity() const { return y == 1 && t == 1; }
    float next() { return y = y < t ? std::min(t, y + step) : std::max(t, y - step); }
    void skip(int n) { y = y < t ? std::min(t, y + step * (float)n) : std::max(t, y - step * (float)n); }
    void apply(float* l, float* r, int n) { if (unity()) return; for (int k = 0; k < n; k++) { const float g = next(); l[k] *= g; r[k] *= g; } }
};
/** stereo delay by a fixed number of frames */
struct Line {
    Delay l, r; int d = 0;
    void prepare(int frames, int capacity) { d = frames; if (capacity > 0) { l.prepare(capacity); r.prepare(capacity); } }
    void run(float* L, float* R, int n) { if (d <= 0) return; for (int k = 0; k < n; k++) { l.push(L[k]); r.push(R[k]); L[k] = l.at(d); R[k] = r.at(d); } }
    /** continue with the history of another line; no allocation */
    void take(Line& o) {
        if (l.b.empty() || o.l.b.empty()) return;
        if (l.b.size() == o.l.b.size()) { std::swap(l, o.l); std::swap(r, o.r); return; }
        for (int k = (int)std::min(l.b.size(), o.l.b.size()) - 1; k >= 0; k--) { l.push(o.l.at(k)); r.push(o.r.at(k)); }
    }
};

struct Bank final : SampleBank { ProjectPtr p; SamplePtr get(std::string_view id) const override { return p->sample(id); } };

enum class Op : uint8_t { NoteOn, NoteOff, Slide, Kill, Param, Tempo, ClipStart, ClipStop, Transport };
struct Cmd { const Event* e; Op op; int offset, next; };
struct Queue { int head = -1, tail = -1; bool empty() const { return head < 0; } };

// `from` = index in the running mixer of the part that is taken over, -1 = built here. `has` never changes after construction
struct Channel {
    std::unique_ptr<Instrument> inst; bool has = false, ghost = false, live = false, silent = true; int from = -1, insert = 0, cut = 0; float pitch = 0;
    Smooth gain, panner; Ramp mute, presence; Queue q; Buf out; float cost = 0 /* ns, smoothed */;
    float base = 1 /* mute gate as the project says */; int soloGate = -1 /* 0 or 1 while a solo decides */;
};
struct Voice {
    bool on = false, stopping = false, power = false /* equal power fades */; double pos = 0, inc = 0, into = 0, len = 0, fi = 0, fo = 0, left = 0; int64_t k = 0; int stopLeft = 0; float stop = 1;
};
struct Clip { SamplePtr s; double speed = 1; int insert = 0, from = -1; bool ghost = false; Smooth gain; Voice v[2]; int cur = 0; bool sounding() const { return v[0].on || v[1].on; } };
struct Unit {
    std::unique_ptr<Effect> fx; bool has = false, canSc = false, ran = false; int from = -1, lat = 0, sc = 0;
    Ramp gate /* switch or ~on automation */; bool on() const { return gate.t > 0 || gate.y > 0; }
    Smooth mix; Line dry, scLine; int64_t silentIn = 0, silentOut = 0;
};
/** an effect slot; while fade < 1 the leaving unit (ghost) is crossfaded into the current one */
struct Slot { Unit cur, ghost; Ramp fade; };
struct Edge { int src = 0; bool ghost = false; Smooth gain; Line line; int64_t zeroRun = kForever; };
struct Insert {
    bool audible = true, needed = true, silent = true, declick = false;
    Smooth gain, panner, width, eq[3]; Svf f[3]; bool eqOn[3] = {}; Ramp mute;
    Slot slot[kSlots]; std::vector<Edge> in; std::vector<int> channels; std::vector<int> clips;
    Line direct; int64_t directZero = kForever, stripZero = kForever;
    int latIn = 0, latOut = 0; float lastL = 0, lastR = 0, offL = 0, offR = 0;
    Queue q; Buf out; float cost = 0;
    int xside = 0; Smooth cross; float muteBase = 1; bool inGate = true, forced = false;
    unsigned taps = 0; Buf tapped[kSlots];
};
/** is what instruments and effects build from data the same, including the samples it names? */
bool sameSample(const SamplePtr& a, const SamplePtr& b) { return a == b || (a && b && a->sampleRate == b->sampleRate && a->ch[0] == b->ch[0] && a->ch[1] == b->ch[1]); }
bool sameData(const Project& a, const Project& b, const std::string& x, const std::string& y) {
    if (x != y) return false;
    auto check = [&](const Project& from) { for (auto& [id, s] : from.samples) if (x.find(id) != std::string::npos && !sameSample(a.sample(id), b.sample(id))) return false; return true; };
    return check(a) && check(b);
}
void raisePeak(std::atomic<float>& a, float v) { float cur = a.load(std::memory_order_relaxed); while (v > cur && !a.compare_exchange_weak(cur, v, std::memory_order_relaxed)) {} }
const float kEqFreq[3] = { 180, 1200, 5500 };
const Svf::Type kEqType[3] = { Svf::LowShelf, Svf::Peak, Svf::HighShelf };
}

struct Mixer::Impl {
    ProjectPtr project; double sr; ThreadPool* pool; const bool offline; Bank bank;
    int nch = 0; float xfade = .5f; std::vector<char> chFaded, insFaded /* has on-automation */; bool isFresh = false, changes = false, rolling = false; int transFrames = 0; float declickDecay = 0;
    std::vector<std::unique_ptr<Channel>> ch; std::vector<std::unique_ptr<Insert>> ins; std::vector<Clip> clips; std::vector<int> clipSlot; /* project clip -> clips */
    std::vector<Cmd> cmds; int ncmds = 0;
    std::vector<int> chJobs, order, levelStart, level, insJobs;
    std::unique_ptr<std::atomic<float>[]> peaks;
    int n = 0, total = 0; int64_t frame = 0, ringFrames = 0, holdFrames = 0; float tempo = 130, masterPitch = 0; double tick = 0; bool sounding = false;
    float zeros[kMaxBlock] = {};

    static inline const std::vector<PFx> noFx;
    Impl(ProjectPtr p, double rate, ThreadPool* tp, bool off, const Impl* base) : project(std::move(p)), sr(rate), pool(tp), offline(off) {
        bank.p = project; const Project& P = *project; tempo = (float)P.tempo; masterPitch = P.masterPitch; xfade = P.xfade;
        ringFrames = (int64_t)(.1 * sr); holdFrames = (int64_t)(.25 * sr); declickDecay = (float)std::exp(-1 / (kDeclick * sr));
        const int ni = std::max<int>(1, (int)P.inserts.size());
        for (int i = 0; i < ni; i++) ins.push_back(std::make_unique<Insert>());
        peaks = std::make_unique<std::atomic<float>[]>((size_t)ni * 2); for (int i = 0; i < ni * 2; i++) peaks[(size_t)i] = 0.f;   // l, r per insert
        chFaded.assign(P.channels.size(), 0); insFaded.assign((size_t)ni, 0);
        for (const PAuto& a : P.autos) { if (a.addr.kind == ParamAddr::ChOn && a.addr.a >= 0 && a.addr.a < (int)chFaded.size()) chFaded[(size_t)a.addr.a] = 1; if (a.addr.kind == ParamAddr::InsOn && a.addr.a >= 0 && a.addr.a < ni) insFaded[(size_t)a.addr.a] = 1; }
        buildChannels(base); buildInserts(base); buildClips(base); buildRouting(base); buildDelays();
        if (base) markChanges(*base);
        cmds.resize(kMaxCmds); chJobs.reserve(ch.size()); insJobs.reserve((size_t)ni); order.resize((size_t)ni); levelStart.reserve((size_t)ni + 1); level.resize((size_t)ni);
        sortLevels();
    }

    void smooth(Smooth& s, float value) const { s.time(kGlide, sr); s.snap(value); }
    int frames(double seconds) const { return (int)(seconds * sr); }

    void buildChannels(const Impl* base) {
        const Project& P = *project; const bool anySolo = std::any_of(P.channels.begin(), P.channels.end(), [](const PChannel& c) { return c.solo; });
        std::vector<char> taken(base ? (size_t)base->nch : 0, 0); nch = (int)P.channels.size();
        for (const PChannel& c : P.channels) {
            auto x = std::make_unique<Channel>();
            x->insert = c.insert >= 0 && c.insert < (int)ins.size() ? c.insert : 0; x->cut = c.cut; x->pitch = c.pitch;
            const float heard = (anySolo ? c.solo : !c.mute) ? 1.f : 0.f; x->mute.init(heard, heard, frames(kMute)); x->presence.init(1, 1, frames(kFadeIn)); x->base = heard; if (anySolo) x->soloGate = c.solo;
            smooth(x->gain, volToGain(c.vol)); smooth(x->panner, c.pan);
            for (size_t o = 0; base && o < taken.size(); o++) {
                const PChannel& was = base->project->channels[o];
                if (!taken[o] && was.id == c.id && was.type == c.type && base->ch[o]->has && sameData(*base->project, P, was.data, c.data)) { taken[o] = 1; x->from = (int)o; x->has = true; break; }
            }
            if (x->from < 0) {
                x->inst = detail::instrumentFactory(c.type);
                if (x->inst) {
                    x->has = true;
                    Instrument& in = *x->inst; in.setPitch(c.pitch + masterPitch);   // set before prepare so that it does not glide
                    in.prepare(sr); in.setTempo(tempo); in.setData(c.data.empty() ? std::string_view("{}") : std::string_view(c.data), bank);
                    for (size_t k = 0; k < std::min(c.params.size(), in.def.params.size()); k++) in.setParam((int)k, c.params[k], true);
                    in.setPitch(c.pitch + masterPitch);
                    in.settle();
                    if (base) { x->presence.init(0, 1, frames(kFadeIn)); isFresh = changes = true; }
                }
            }
            x->live = x->has && (!offline || heard > 0 || chFaded[ch.size()]);
            ch.push_back(std::move(x));
        }
        // what left stays for a moment to fade out
        for (size_t o = 0; o < taken.size(); o++) if (!taken[o] && base->ch[o]->has) {
            auto x = std::make_unique<Channel>(); x->from = (int)o; x->has = x->ghost = x->live = true; x->insert = std::min(base->ch[o]->insert, (int)ins.size() - 1);
            smooth(x->gain, 0); smooth(x->panner, 0); x->mute.init(1, 1, frames(kMute)); x->presence.init(1, 0, frames(kFadeIn)); changes = true;
            ch.push_back(std::move(x));
        }
    }

    void buildInserts(const Impl* base) {
        const Project& P = *project;
        for (size_t i = 0; i < ins.size(); i++) {
            Insert& s = *ins[i]; s.mute.init(1, 1, frames(kMute)); for (Slot& x : s.slot) x.fade.init(1, 1, frames(kFadeIn));
            if (i >= P.inserts.size()) { smooth(s.gain, 1); smooth(s.panner, 0); smooth(s.width, 1); smooth(s.cross, 1); s.cross.time(kCross, sr); continue; }
            const PInsert& m = P.inserts[i];
            s.xside = m.xside; smooth(s.cross, crossGain(m.xside, xfade)); s.cross.time(kCross, sr);
            smooth(s.gain, volToGain(m.vol)); smooth(s.panner, m.pan); smooth(s.width, m.width);
            const float g[3] = { m.eqL, m.eqM, m.eqH };
            for (int k = 0; k < 3; k++) { smooth(s.eq[k], g[k]); s.eqOn[k] = g[k] != 0; if (s.eqOn[k]) s.f[k].set(kEqType[k], kEqFreq[k], .7f, g[k], sr); }
            bool taken[kSlots] = {};
            for (size_t j = 0; j < std::min<size_t>(kSlots, m.fx.size()); j++) {
                const PFx& f = m.fx[j]; if (f.type.empty()) continue;
                Unit& x = s.slot[j].cur; const float g = f.on ? 1.f : 0.f; x.gate.init(g, g, frames(kMute)); smooth(x.mix, f.mix);
                const auto& bfx = base && i < base->project->inserts.size() ? base->project->inserts[i].fx : noFx;
                for (size_t k = 0; k < std::min<size_t>(kSlots, bfx.size()); k++) {
                    const Unit& was = base->ins[i]->slot[k].cur;
                    if (!taken[k] && was.has && bfx[k].id == f.id && bfx[k].type == f.type && sameData(*base->project, P, bfx[k].data, f.data)) { taken[k] = true; x.from = (int)k; x.has = true; x.canSc = was.canSc; x.lat = was.lat; x.sc = scParam(f, x.canSc); break; }
                }
                if (x.from >= 0) continue;
                x.fx = detail::effectFactory(f.type); if (!x.fx) continue;
                Effect& e = *x.fx; e.setOffline(offline); e.prepare(sr); e.setData(f.data.empty() ? std::string_view("{}") : std::string_view(f.data), bank);
                for (size_t k = 0; k < std::min(f.params.size(), e.def.params.size()); k++) e.setParam((int)k, f.params[k], true);
                e.setTempo(tempo); e.settle(); x.has = true; x.lat = std::max(0, e.latency());
                const int sc = e.def.index("sc"); x.canSc = sc >= 0;
                if (x.canSc) x.sc = (size_t)sc < f.params.size() ? (int)std::lround(f.params[(size_t)sc]) : 0;
                if (base) { s.slot[j].fade.init(0, 1, frames(kFadeIn)); isFresh = changes = true; }
            }
            if (!base) continue;
            for (int k = 0; k < kSlots; k++) if (!taken[k] && base->ins[i]->slot[k].cur.has) {
                const Unit& was = base->ins[i]->slot[k].cur; Unit& g2 = s.slot[k].ghost;
                g2.from = k; g2.has = true; g2.canSc = was.canSc; g2.lat = was.lat; g2.sc = scParam(base->project->inserts[i].fx[(size_t)k], g2.canSc); smooth(g2.mix, 0);
                s.slot[k].fade.init(0, 1, frames(kFadeIn)); changes = true;
            }
        }
    }
    /** which insert the parameter "sc" of an effect taken over from the project names */
    static int scParam(const PFx& f, bool canSc) {
        if (!canSc) return 0; const auto d = Defs::get().effects.find(f.type); int k = d == Defs::get().effects.end() ? -1 : d->second.index("sc");
        if (k < 0) k = 0;                                              // modules that are not in the definitions have sc first
        return (size_t)k < f.params.size() ? (int)std::lround(f.params[(size_t)k]) : 0;
    }

    void buildClips(const Impl* base) {
        const Project& P = *project; clipSlot.assign(P.clips.size(), -1);
        const std::vector<int> same = base ? matchClips(*base->project, P) : std::vector<int>(P.clips.size(), -1);
        auto put = [&](Clip&& x, int clip) { ins[(size_t)x.insert]->clips.push_back((int)clips.size()); if (clip >= 0) clipSlot[(size_t)clip] = (int)clips.size(); clips.push_back(std::move(x)); };
        std::vector<char> taken(base ? base->clips.size() : 0, 0);
        for (size_t i = 0; i < P.clips.size(); i++) {
            const PClip& c = P.clips[i]; if (c.type != PClip::Audio || c.mute) continue;
            Clip x; x.insert = c.insert >= 0 && c.insert < (int)ins.size() ? c.insert : 0; smooth(x.gain, c.gain);
            if (same[i] >= 0 && base->clipSlot[(size_t)same[i]] >= 0) {
                x.from = base->clipSlot[(size_t)same[i]]; const Clip& was = base->clips[(size_t)x.from]; taken[(size_t)x.from] = 1; x.s = was.s; x.speed = was.speed;
            } else {
                SamplePtr s = P.sample(c.sample); if (!s) continue;
                const double rate = c.rate > 0 ? c.rate : 1; const bool st = c.stretch && (std::abs(rate - 1) > .0005 || c.pitch != 0);
                if (st || c.reverse) s = clipSample(s, c.reverse, c.stretch, rate, c.pitch);
                if (!s || s->frames() == 0) continue;
                x.s = std::move(s); x.speed = c.stretch ? 1 : rate * std::exp2(c.pitch / 12.0);
            }
            put(std::move(x), (int)i);
        }
        for (size_t o = 0; o < taken.size(); o++) if (!taken[o] && !base->clips[o].ghost) {
            const Clip& was = base->clips[o]; Clip x; x.ghost = true; x.from = (int)o; x.s = was.s; x.speed = was.speed; x.insert = std::min(was.insert, (int)ins.size() - 1); smooth(x.gain, 0);
            put(std::move(x), -1);
        }
    }

    /** inserts whose signal could jump: they get the step removed */
    void markChanges(const Impl& base) {
        bool any = false;
        for (size_t i = 0; i < ins.size(); i++) {
            Insert& s = *ins[i]; const Insert& was = *base.ins[i]; bool jump = s.latIn != was.latIn || s.latOut != was.latOut; int last = -1;
            for (const Slot& x : s.slot) if (x.cur.from >= 0) { jump |= x.cur.from < last; last = x.cur.from; }
            for (const auto& c : ch) if (c->from >= 0 && !c->ghost && (c->insert == (int)i) != (base.ch[(size_t)c->from]->insert == (int)i)) jump = true;
            s.declick = jump; any |= jump;
        }
        if (any) ins[0]->declick = true;
    }

    /* ---- routing, as in graph.js ---- */
    /** reaches_static[a * n + b]: the project's sends lead from a to b. One search per insert, cycles included */
    void closure() {
        const Project& P = *project; const size_t ni = ins.size(); reaches_static.assign(ni * ni, 0);
        std::vector<std::vector<int>> to(ni); for (size_t a = 0; a < std::min(ni, P.inserts.size()); a++) for (auto& [b, v] : P.inserts[a].sends) if (b >= 0 && b < (int)ni) to[a].push_back(b);
        std::vector<int> open;
        for (size_t a = 0; a < ni; a++) {
            char* row = &reaches_static[a * ni]; row[a] = 1; open.assign(1, (int)a);
            while (!open.empty()) { const int x = open.back(); open.pop_back(); for (int b : to[(size_t)x]) if (!row[b]) { row[b] = 1; open.push_back(b); } }
        }
        visited.assign(ni, 0);
    }

    /** does signal of a arrive at b along the edges actually built? Used to keep sidechains acyclic. No allocation. */
    bool feeds(int a, int b) { if (++stamp == 0) { std::fill(visited.begin(), visited.end(), 0u); stamp = 1; } return search(a, b); }
    bool search(int a, int b) {
        if (a == b) return true;
        if (visited[(size_t)b] == stamp) return false; visited[(size_t)b] = stamp;
        const Insert& d = *ins[(size_t)b];
        for (const Edge& e : d.in) if (search(a, e.src)) return true;
        for (const Slot& x : d.slot) for (const Unit* u : { &x.cur, &x.ghost }) if (u->sc > 0 && u->has && search(a, u->sc)) return true;
        return false;
    }
    bool scAllowed(int dst, int src) { return src > 0 && src != dst && src < (int)ins.size() && !reaches_static[(size_t)dst * ins.size() + (size_t)src] && !feeds(dst, src); }
    std::vector<char> reaches_static; std::vector<uint32_t> visited; uint32_t stamp = 0;

    void buildRouting(const Impl* base) {
        const Project& P = *project; const size_t ni = ins.size();
        closure();
        // feedback edges are dropped: a send i -> k only exists if k cannot get back to i
        for (size_t i = 0; i < P.inserts.size(); i++) for (auto& [k, v] : P.inserts[i].sends) {
            if (k < 0 || k >= (int)ni || k == (int)i || reaches_static[(size_t)k * ni + i]) continue;
            Edge e; e.src = (int)i; smooth(e.gain, volToGain(v)); ins[(size_t)k]->in.push_back(std::move(e));
        }
        // sidechains: wire one by one so that feeds() only sees accepted ones; leaving effects come last
        std::vector<std::pair<Unit*, std::pair<int, int>>> want;
        for (const bool ghost : { false, true }) for (size_t i = 0; i < ni; i++) for (Slot& s : ins[i]->slot) { Unit& x = ghost ? s.ghost : s.cur; if (x.has && x.sc != 0) { want.push_back({ &x, { (int)i, x.sc } }); x.sc = 0; } }
        for (auto& [x, w] : want) if (scAllowed(w.first, w.second)) x->sc = w.second;
        // removed sends fade out, unless the new routing runs the other way
        if (base) for (size_t i = 0; i < ni; i++) for (const Edge& was : base->ins[i]->in) {
            auto& in = ins[i]->in;
            if (was.ghost || std::any_of(in.begin(), in.end(), [&](const Edge& e) { return e.src == was.src; }) || feeds((int)i, was.src)) continue;
            Edge e; e.src = was.src; e.ghost = true; smooth(e.gain, 0); in.push_back(std::move(e));
        }
        // mute and solo
        std::vector<int> solos; for (size_t i = 0; i < P.inserts.size(); i++) if (P.inserts[i].solo) solos.push_back((int)i);
        for (size_t i = 0; i < P.inserts.size(); i++) {
            const PInsert& m = P.inserts[i];
            const bool in = solos.empty() || i == 0 || std::any_of(solos.begin(), solos.end(), [&](int j) { return reaches_static[(size_t)j * ni + i] || reaches_static[i * ni + (size_t)j]; });
            Insert& s = *ins[i]; s.inGate = in; s.forced = m.solo && !solos.empty();
            const float g = (!m.mute && in) || s.forced ? 1.f : 0.f; s.mute.init(g, g, frames(kMute)); s.muteBase = g;
            s.audible = g > 0 || (insFaded[i] && (s.inGate || s.forced));      // can it be heard at any time of the song?
        }
        for (size_t c = 0; c < ch.size(); c++) { if (offline && !ins[(size_t)ch[c]->insert]->audible) ch[c]->live = false; if (ch[c]->live) ins[(size_t)ch[c]->insert]->channels.push_back((int)c); }
    }

    /* ---- processing order and latency ---- */
    void sortLevels() {
        const int ni = (int)ins.size(); std::fill(level.begin(), level.end(), 0); int top = 0;
        for (bool changed = true; changed && top <= ni;) {
            changed = false;
            for (int i = 0; i < ni; i++) {
                int l = 0; for (const Edge& e : ins[(size_t)i]->in) l = std::max(l, level[(size_t)e.src] + 1);
                for (const Slot& x : ins[(size_t)i]->slot) for (const Unit* u : { &x.cur, &x.ghost }) if (u->sc > 0 && u->has) l = std::max(l, level[(size_t)u->sc] + 1);
                if (l != level[(size_t)i]) { level[(size_t)i] = l; changed = true; top = std::max(top, l); }
            }
        }
        levelStart.clear(); int at = 0;
        for (int l = 0; l <= top; l++) { levelStart.push_back(at); for (int i = 0; i < ni; i++) if (level[(size_t)i] == l) order[(size_t)at++] = i; }
        levelStart.push_back(at);
    }

    void buildDelays() {
        const int ni = (int)ins.size(); int sum = 0; for (auto& s : ins) for (auto& x : s->slot) sum += x.cur.lat + x.ghost.lat;
        order.resize((size_t)ni); level.resize((size_t)ni); levelStart.reserve((size_t)ni + 1); sortLevels();
        for (int i : order) {
            Insert& s = *ins[(size_t)i];
            int lin = 0; for (const Edge& e : s.in) if (!e.ghost) lin = std::max(lin, ins[(size_t)e.src]->latOut);
            int before = 0; for (const Slot& x : s.slot) { if (x.cur.sc > 0 && x.cur.has) lin = std::max(lin, ins[(size_t)x.cur.sc]->latOut - before); before += x.cur.lat; }
            s.latIn = lin; s.latOut = lin + before;
            s.direct.prepare(lin, lin);
            for (Edge& e : s.in) { const int d = std::max(0, lin - ins[(size_t)e.src]->latOut); e.line.prepare(d, d); }
            before = 0;
            for (Slot& x : s.slot) {
                for (Unit* u : { &x.cur, &x.ghost }) {
                    u->dry.prepare(u->lat, u->lat);
                    if (u->canSc) u->scLine.prepare(u->sc > 0 ? std::max(0, lin + before - ins[(size_t)u->sc]->latOut) : 0, sum);
                }
                before += x.cur.lat;
            }
        }
        total = ins[0]->latOut;
    }

    /** automation of a sidechain source: rewire without allocation */
    void rewire(int i, int j, int src) {
        Unit& x = ins[(size_t)i]->slot[j].cur; if (!x.canSc || x.sc == src) return;
        x.sc = 0; if (scAllowed(i, src)) x.sc = src;
        int before = 0; for (int k = 0; k < j; k++) before += ins[(size_t)i]->slot[k].cur.lat;
        x.scLine.d = x.sc > 0 ? std::max(0, ins[(size_t)i]->latIn + before - ins[(size_t)x.sc]->latOut) : 0;
        sortLevels();
    }

    /* ---- taking over from the running mixer (audio thread: no allocation) ---- */
    void adopt(Impl& o) {
        const Project& A = *o.project; const Project& B = *project;
        frame = o.frame; tick = o.tick; rolling = o.rolling; sounding = o.sounding; tempo = o.tempo; masterPitch = o.masterPitch; xfade = B.xfade != A.xfade ? B.xfade : o.xfade;
        const bool newPitch = B.masterPitch != A.masterPitch; if (newPitch) masterPitch = B.masterPitch;
        for (size_t c = 0; c < ch.size(); c++) {
            Channel& x = *ch[c];
            if (x.from < 0) { if (x.inst) { if (tempo != (float)B.tempo) x.inst->setTempo(tempo); if (masterPitch != B.masterPitch) x.inst->setPitch(x.pitch + masterPitch); } continue; }
            Channel& y = *o.ch[(size_t)x.from];
            x.inst = std::move(y.inst); x.cost = y.cost; x.silent = y.silent; x.mute.y = y.mute.y; if (x.ghost) x.mute.t = x.mute.y; else if (x.base == y.base) x.mute.t = y.mute.t; x.presence.y = y.presence.y;
            const float wantGain = x.gain.t, wantPan = x.panner.t; x.gain = y.gain; x.panner = y.panner; x.pitch = y.pitch;
            if (x.ghost) continue;
            const PChannel& n = B.channels[c]; const PChannel& was = A.channels[(size_t)x.from];
            if (n.vol != was.vol) x.gain.set(wantGain);
            if (n.pan != was.pan) x.panner.set(wantPan);
            if (n.pitch != was.pitch) x.pitch = n.pitch;
            if (n.pitch != was.pitch || newPitch) x.inst->setPitch(x.pitch + masterPitch);
            for (size_t k = 0; k < std::min({ n.params.size(), was.params.size(), x.inst->def.params.size() }); k++) if (n.params[k] != was.params[k]) x.inst->setParam((int)k, n.params[k], false);
        }
        for (size_t i = 0; i < ins.size(); i++) adoptInsert(i, o);
        for (Clip& x : clips) {
            if (x.from < 0) continue; const Clip& y = o.clips[(size_t)x.from];
            x.v[0] = y.v[0]; x.v[1] = y.v[1]; x.cur = y.cur; const float want = x.gain.t; x.gain = y.gain; x.gain.set(want);
            if (x.ghost) { x.gain.set(y.gain.t); for (int k = 0; k < 2; k++) { x.cur = k; stopClip(x); } }
        }
        // runtime sidechain sources (automation) survive unless the project changed them
        for (size_t i = 0; i < ins.size(); i++) for (int j = 0; j < kSlots; j++) {
            Unit& x = ins[i]->slot[j].cur; if (x.from < 0 || !x.canSc) continue;
            const Unit& y = o.ins[i]->slot[x.from].cur;
            if (scParam(B.inserts[i].fx[(size_t)j], true) == scParam(A.inserts[i].fx[(size_t)x.from], true)) rewire((int)i, j, y.sc);
        }
        for (size_t k = 0; k < ins.size() * 2; k++) peaks[k].store(o.peaks[k].load(std::memory_order_relaxed), std::memory_order_relaxed);
        if ((float)B.tempo != (float)A.tempo) allTempo((float)B.tempo);
        transFrames = changes ? frames(kFadeIn) + 1 : 0;
    }
    void adoptInsert(size_t i, Impl& o) {
        Insert& s = *ins[i]; Insert& p = *o.ins[i];
        const bool named = i < project->inserts.size() && i < o.project->inserts.size();
        const float gain = s.gain.t, panner = s.panner.t, width = s.width.t, eq[3] = { s.eq[0].t, s.eq[1].t, s.eq[2].t };
        s.gain = p.gain; s.panner = p.panner; s.width = p.width; s.mute.y = p.mute.y; if (s.muteBase == p.muteBase) s.mute.t = p.mute.t;
        s.cross = p.cross; if (named && (s.xside != p.xside || project->xfade != o.project->xfade)) s.cross.set(crossGain(s.xside, xfade));
        for (int k = 0; k < 3; k++) { s.eq[k] = p.eq[k]; s.f[k] = p.f[k]; s.eqOn[k] = p.eqOn[k]; }
        if (named) {
            const PInsert& n = project->inserts[i]; const PInsert& was = o.project->inserts[i];
            if (n.vol != was.vol) s.gain.set(gain);
            if (n.pan != was.pan) s.panner.set(panner);
            if (n.width != was.width) s.width.set(width);
            const float now[3] = { n.eqL, n.eqM, n.eqH }, old[3] = { was.eqL, was.eqM, was.eqH };
            for (int k = 0; k < 3; k++) if (now[k] != old[k]) { ParamAddr a; a.kind = (ParamAddr::Kind)(ParamAddr::InsEqL + k); insertParam(s, a, eq[k]); }
        }
        s.cost = p.cost; s.direct.take(p.direct); s.directZero = p.directZero; s.stripZero = p.stripZero; s.silent = p.silent;
        s.lastL = p.lastL; s.lastR = p.lastR; s.offL = p.offL; s.offR = p.offR;
        for (Edge& e : s.in) for (Edge& was : p.in) {
            if (was.src != e.src) continue;
            const float want = e.gain.t; const bool same = e.line.d == was.line.d;
            e.gain = was.gain; e.line.take(was.line); e.zeroRun = same ? was.zeroRun : 0;
            if (e.ghost) e.gain.set(0);
            else { const auto a = o.project->inserts[(size_t)e.src].sends.find((int)i), b = project->inserts[(size_t)e.src].sends.find((int)i); if (was.ghost || a == o.project->inserts[(size_t)e.src].sends.end() || a->second != b->second) e.gain.set(want); }
            break;
        }
        for (Edge& e : s.in) if (std::none_of(p.in.begin(), p.in.end(), [&](const Edge& was) { return was.src == e.src; })) e.gain.y = 0;   // a new send fades in
        for (int j = 0; j < kSlots; j++) {
            Slot& slot = s.slot[j];
            for (Unit* u : { &slot.cur, &slot.ghost }) {
                if (!u->has) continue;
                if (u->from < 0) { if (tempo != (float)project->tempo) u->fx->setTempo(tempo); u->fx->transport(rolling, tick); continue; }
                Unit& y = p.slot[u->from].cur; const Smooth mix = y.mix;
                u->fx = std::move(y.fx); u->silentIn = y.silentIn; u->silentOut = y.silentOut; u->dry.take(y.dry); u->scLine.take(y.scLine);
                const float want = u->mix.t; u->mix = mix;
                if (u == &slot.ghost) { u->gate = y.gate; continue; }
                const PFx& n = project->inserts[i].fx[(size_t)j]; const PFx& was = o.project->inserts[i].fx[(size_t)u->from];
                if (n.mix != was.mix) u->mix.set(want);
                const float to = u->gate.t; u->gate = y.gate; if (n.on != was.on) u->gate.t = to;
                for (size_t k = 0; k < std::min({ n.params.size(), was.params.size(), u->fx->def.params.size() }); k++) if (n.params[k] != was.params[k]) u->fx->setParam((int)k, n.params[k], false);
            }
        }
    }
    void allTempo(float v) {
        if (v == tempo) return; tempo = v;
        for (auto& c : ch) if (c->inst) c->inst->setTempo(v);
        for (auto& s : ins) for (auto& x : s->slot) for (Unit* u : { &x.cur, &x.ghost }) if (u->fx) u->fx->setTempo(v);
    }

    /* ---- parameters ---- */
    bool validChannel(int a) const { return a >= 0 && a < nch; }
    bool validInsert(int a) const { return a >= 0 && a < (int)ins.size(); }
    void channelParam(Channel& c, const ParamAddr& p, float v) {
        switch (p.kind) {
            case ParamAddr::ChVol: c.gain.set(volToGain(v)); break;
            case ParamAddr::ChPan: c.panner.set(v); break;
            case ParamAddr::ChOn: c.mute.t = c.soloGate < 0 ? clampv(v, 0.f, 1.f) : (float)c.soloGate; break;
            case ParamAddr::ChPitch: c.pitch = v; if (c.inst) c.inst->setPitch(v + masterPitch); break;
            case ParamAddr::MasterPitch: if (c.inst) c.inst->setPitch(c.pitch + v); break;
            case ParamAddr::ChParam: if (c.inst && p.c >= 0 && p.c < (int)c.inst->def.params.size()) c.inst->setParam(p.c, v, false); break;
            default: break;
        }
    }
    void insertParam(Insert& s, const ParamAddr& p, float v) {
        switch (p.kind) {
            case ParamAddr::InsVol: s.gain.set(volToGain(v)); break;
            case ParamAddr::InsPan: s.panner.set(v); break;
            case ParamAddr::InsOn: s.mute.t = s.forced ? 1.f : s.inGate ? clampv(v, 0.f, 1.f) : 0.f; break;
            case ParamAddr::XFade: s.cross.set(crossGain(s.xside, v)); break;
            case ParamAddr::InsWidth: s.width.set(v); break;
            case ParamAddr::InsEqL: case ParamAddr::InsEqM: case ParamAddr::InsEqH: { const int k = p.kind - ParamAddr::InsEqL; s.eq[k].set(v); if (v != 0 && !s.eqOn[k]) { s.eqOn[k] = true; s.f[k].reset(); s.f[k].set(kEqType[k], kEqFreq[k], .7f, s.eq[k].y, sr); } break; }
            case ParamAddr::FxMix: case ParamAddr::FxOn: case ParamAddr::FxParam: {
                if (p.b < 0 || p.b >= kSlots) break; Unit& x = s.slot[p.b].cur; if (!x.fx) break;
                if (p.kind == ParamAddr::FxMix) x.mix.set(v);
                else if (p.kind == ParamAddr::FxOn) x.gate.t = clampv(v, 0.f, 1.f);
                else if (p.c >= 0 && p.c < (int)x.fx->def.params.size()) x.fx->setParam(p.c, v, false);
                break;
            }
            default: break;
        }
    }
    /** switches and crossfader automated from the first frame on: no fade from the stored value */
    static void jump(Insert& s, const ParamAddr& p) {
        if (p.kind == ParamAddr::InsOn) s.mute.y = s.mute.t; else if (p.kind == ParamAddr::XFade) settle(s.cross);
        else if (p.kind == ParamAddr::FxOn && p.b >= 0 && p.b < kSlots) { Ramp& g = s.slot[p.b].cur.gate; g.y = g.t; }
    }
    void sendParam(int src, int dst, float v) { if (validInsert(dst)) for (Edge& e : ins[(size_t)dst]->in) if (e.src == src) e.gain.set(volToGain(v)); }

    /* ---- event dispatch (serial) ---- */
    void post(Queue& q, const Event* e, Op op, int offset) {
        if (ncmds >= kMaxCmds) return;
        cmds[(size_t)ncmds] = { e, op, offset, -1 };
        if (q.tail < 0) q.head = ncmds; else cmds[(size_t)q.tail].next = ncmds;
        q.tail = ncmds++;
    }
    void dispatch(const std::vector<Event>& events) {
        ncmds = 0; for (auto& c : ch) c->q = {}; for (auto& s : ins) s->q = {};
        const Project& P = *project;
        for (const Event& e : events) {
            const int at = clampv(e.offset, 0, n - 1);
            switch (e.type) {
                case Event::NoteOn: {
                    if (!validChannel(e.channel)) break; Channel& c = *ch[(size_t)e.channel];
                    if (c.cut) for (auto& o : ch) if (o->cut == c.cut && o->live) post(o->q, &e, Op::Kill, at);
                    if (c.live) post(c.q, &e, Op::NoteOn, at);
                    break;
                }
                case Event::NoteOff: case Event::Slide:
                    if (validChannel(e.channel) && ch[(size_t)e.channel]->live) post(ch[(size_t)e.channel]->q, &e, e.type == Event::NoteOff ? Op::NoteOff : Op::Slide, at);
                    break;
                case Event::Param: {
                    if (e.autoIndex < 0 || e.autoIndex >= (int)P.autos.size()) break; const ParamAddr& p = P.autos[(size_t)e.autoIndex].addr;
                    switch (p.kind) {
                        case ParamAddr::Tempo: broadcast(&e, Op::Tempo, at); break;
                        case ParamAddr::MasterPitch: masterPitch = e.value; for (auto& c : ch) if (c->live && !c->ghost) post(c->q, &e, Op::Param, at); break;
                        case ParamAddr::XFade: xfade = e.value; for (auto& s : ins) if (s->xside) post(s->q, &e, Op::Param, at); break;
                        case ParamAddr::ChVol: case ParamAddr::ChPan: case ParamAddr::ChPitch: case ParamAddr::ChParam: case ParamAddr::ChOn: if (validChannel(p.a) && ch[(size_t)p.a]->live) post(ch[(size_t)p.a]->q, &e, Op::Param, at); break;
                        case ParamAddr::Send: if (validInsert(p.b)) post(ins[(size_t)p.b]->q, &e, Op::Param, at); break;
                        case ParamAddr::None: case ParamAddr::Swing: case ParamAddr::ChOther: break;
                        default:
                            if (!validInsert(p.a)) break;
                            if (p.kind == ParamAddr::FxParam && p.b >= 0 && p.b < kSlots) { const Unit& x = ins[(size_t)p.a]->slot[p.b].cur; if (x.canSc && x.fx && p.c == x.fx->def.index("sc")) rewire(p.a, p.b, (int)std::lround(e.value)); }
                            post(ins[(size_t)p.a]->q, &e, Op::Param, at);
                    }
                    break;
                }
                case Event::Tempo: broadcast(&e, Op::Tempo, at); break;
                case Event::Transport: tick = e.tick; rolling = e.playing; for (auto& s : ins) post(s->q, &e, Op::Transport, at); break;
                case Event::ClipStart: case Event::ClipStop: {
                    if (e.clip < 0 || e.clip >= (int)clipSlot.size() || clipSlot[(size_t)e.clip] < 0) break;
                    const int dst = P.clips[(size_t)e.clip].insert;
                    post(ins[(size_t)(validInsert(dst) ? dst : 0)]->q, &e, e.type == Event::ClipStart ? Op::ClipStart : Op::ClipStop, at);
                    break;
                }
            }
        }
    }
    void broadcast(const Event* e, Op op, int at) {
        if (e->value == tempo) return; tempo = e->value;
        for (auto& c : ch) if (c->live) post(c->q, e, op, at);
        for (auto& s : ins) post(s->q, e, op, at);
    }

    /* ---- channel job ---- */
    void apply(Channel& c, const Cmd& m) {
        const Event& e = *m.e;
        switch (m.op) {
            case Op::NoteOn: c.inst->noteOn(e.note); break;
            case Op::NoteOff: c.inst->noteOff(e.note.id); break;
            case Op::Slide: c.inst->slide(e.note.key + e.note.fine / 100, e.seconds); break;
            case Op::Kill: c.inst->kill(-1); break;
            case Op::Tempo: c.inst->setTempo(e.value); break;
            case Op::Param: channelParam(c, project->autos[(size_t)e.autoIndex].addr, e.value); if (frame + m.offset == 0) c.mute.y = c.mute.t; break;   // the song starts there
            default: break;
        }
    }
    void runChannel(Channel& c) {
        Buf& b = c.out; zero(b.l, b.r, n); c.silent = true; bool started = false;
        int next = c.q.head;
        for (int at = 0; at < n;) {
            while (next >= 0 && cmds[(size_t)next].offset <= at) { apply(c, cmds[(size_t)next]); started |= cmds[(size_t)next].op == Op::NoteOn; next = cmds[(size_t)next].next; }
            const int end = next >= 0 ? cmds[(size_t)next].offset : n, m = end - at;
            if (started || c.inst->active()) {
                c.inst->render(b.l + at, b.r + at, m); scrub(b.l + at, b.r + at, m); c.silent = false;
                pan(c.panner, b.l + at, b.r + at, m); scale(c.gain, b.l + at, b.r + at, b.l + at, b.r + at, m); c.mute.apply(b.l + at, b.r + at, m); c.presence.apply(b.l + at, b.r + at, m);
            } else { c.panner.skip(m); c.gain.skip(m); c.mute.y = c.mute.t; c.presence.skip(m); }
            at = end;
        }
    }

    /* ---- audio clips ---- */
    void startClip(const Event& e) {
        Clip& x = clips[(size_t)clipSlot[(size_t)e.clip]]; const PClip& c = project->clips[(size_t)e.clip]; const double spt = e.secPerTick;
        stopClip(x);
        const double into = (e.clipTick - c.t) * spt, off = (c.off * spt + into) * x.speed, left = (c.t + c.d - e.clipTick) * spt;
        if (off < 0 || off >= x.s->seconds() || left <= 0) return;
        x.cur ^= 1; Voice& v = x.v[x.cur];
        v = {}; v.on = true; v.pos = off * x.s->sampleRate; v.inc = x.speed * x.s->sampleRate / sr; v.into = into; v.left = left; v.len = c.d * spt; v.fi = c.fadeIn * spt; v.fo = c.fadeOut * spt; v.power = c.fadeShape == 1;
    }
    void stopClip(Clip& x) { Voice& v = x.v[x.cur]; if (v.on && !v.stopping) { v.stopping = true; v.stopLeft = (int)(.03 * sr); } }
    void renderClip(Clip& x, float* L, float* R, int m) {
        const float* sl = x.s->left(); const float* sr_ = x.s->right(); const int frames = x.s->frames();
        float gains[kMaxBlock]; for (int k = 0; k < m; k++) gains[k] = x.gain.next();
        const float decay = (float)std::exp(-1 / (.004 * sr));
        for (Voice& v : x.v) {
            if (!v.on) continue;
            for (int k = 0; k < m; k++) {
                const double t = (double)v.k / sr, at = v.into + t, p = v.pos + (double)v.k * v.inc; const int i = (int)p;
                if (t >= v.left || i >= frames) { v.on = false; break; }
                auto shaped = [&](double x) { x = clampv(x, 0.0, 1.0); return v.power && x < 1 ? std::sin(x * (double)kPi / 2) : x; };
                double g = 1;
                if (v.fi > 0) g = shaped(at / v.fi);
                if (v.fo > 0) g = std::min(g, shaped((v.len - at) / v.fo));
                if (v.into > 0 || v.fi > 0) g *= std::min(1.0, t / .003);      // declick a start inside the clip
                if (v.fo <= 0) g *= std::min(1.0, (v.left - t) / .004);
                if (v.stopping) { if (--v.stopLeft < 0) { v.on = false; break; } v.stop *= decay; g *= v.stop; }
                const float f = (float)(p - i), a = (float)g * gains[k];
                const float l1 = i + 1 < frames ? sl[i + 1] : 0.f, r1 = i + 1 < frames ? sr_[i + 1] : 0.f;
                const float x = (sl[i] + f * (l1 - sl[i])) * a, y = (sr_[i] + f * (r1 - sr_[i])) * a; L[k] += x - x == 0 ? x : 0.f; R[k] += y - y == 0 ? y : 0.f;
                v.k++;
            }
        }
    }

    /* ---- insert job ---- */
    void apply(Insert& s, const Cmd& m) {
        const Event& e = *m.e;
        switch (m.op) {
            case Op::Param: { const ParamAddr& p = project->autos[(size_t)e.autoIndex].addr; if (p.kind == ParamAddr::Send) sendParam(p.a, p.b, e.value); else insertParam(s, p, e.value); if (frame + m.offset == 0) jump(s, p); break; }
            case Op::Tempo: for (auto& x : s.slot) for (Unit* u : { &x.cur, &x.ghost }) if (u->fx) u->fx->setTempo(e.value); break;
            case Op::Transport: for (auto& x : s.slot) for (Unit* u : { &x.cur, &x.ghost }) if (u->fx) u->fx->transport(e.playing, e.tick); break;
            case Op::ClipStart: if (s.needed) startClip(e); break;
            case Op::ClipStop: stopClip(clips[(size_t)clipSlot[(size_t)e.clip]]); break;
            default: break;
        }
    }
    int64_t tailFrames(const Unit& x) const { return (int64_t)(std::min(x.fx->tail(), 1e7) * sr) + x.lat; }

    /** nothing can come out of this insert in this block */
    bool idle(const Insert& s) const {
        for (int i = s.q.head; i >= 0; i = cmds[(size_t)i].next) if (cmds[(size_t)i].op == Op::ClipStart) return false;
        for (int c : s.clips) if (clips[(size_t)c].sounding()) return false;
        for (int c : s.channels) if (!ch[(size_t)c]->silent) return false;
        if (s.directZero < s.direct.d || s.stripZero < ringFrames || s.declick || s.offL != 0 || s.offR != 0 || !s.mute.done()) return false;
        for (const Edge& e : s.in) if (!ins[(size_t)e.src]->silent || e.zeroRun < e.line.d) return false;
        for (const Slot& t : s.slot) {
            if (!t.fade.done()) return false;
            const Unit& x = t.cur; if (x.fx && (x.on() ? x.silentIn <= tailFrames(x) || x.silentOut <= holdFrames : x.silentIn <= x.lat)) return false;
        }
        return true;
    }

    void strip(Insert& s, float* l, float* r, int m, int64_t pos) {
        for (int k = 0; k < 3; k++) {
            if (!s.eqOn[k]) continue;
            if (s.eq[k].still()) { s.f[k].process(l, r, m); continue; }
            // coefficients follow on a fixed grid so that the block split does not matter
            for (int at = 0; at < m;) {
                const int phase = (int)((pos + at) % kEqChunk), run = std::min(m - at, kEqChunk - phase);
                if (phase == 0) { s.eq[k].skip(kEqChunk); s.f[k].set(kEqType[k], kEqFreq[k], .7f, s.eq[k].y, sr); }
                s.f[k].process(l + at, r + at, run); at += run;
            }
            if (s.eq[k].still()) { settle(s.eq[k]); s.f[k].set(kEqType[k], kEqFreq[k], .7f, s.eq[k].y, sr); }
        }
        if (s.width.t != 1 || s.width.y != 1) {
            for (int k = 0; k < m; k++) { const float w = s.width.still() ? s.width.t : s.width.next(), a = (1 + w) * .5f, b = (1 - w) * .5f, x = l[k], y = r[k]; l[k] = x * a + y * b; r[k] = y * a + x * b; }
            if (s.width.still()) settle(s.width);
        }
        if (s.panner.t != 0 || s.panner.y != 0) pan(s.panner, l, r, m);
        scale(s.gain, l, r, l, r, m); s.mute.apply(l, r, m);
        // a float glide towards 1 stops a few millionths short: snap, the ends are exact
        if (std::abs(s.cross.t - s.cross.y) < 1e-4f) settle(s.cross);
        if (s.cross.t != 1 || s.cross.y != 1) scale(s.cross, l, r, l, r, m);
    }

    void effect(Unit& x, float* l, float* r, int m, const float* sl, const float* sr_) {
        x.ran = false;
        const bool quiet = peakOf(l, r, m) < kSilent;
        x.silentIn = quiet ? std::min(x.silentIn + m, kForever) : 0;
        if (!x.on()) { settle(x.mix); x.dry.run(l, r, m); return; }
        if (quiet && x.silentIn > tailFrames(x) && x.silentOut > holdFrames) { zero(l, r, m); settle(x.mix); x.gate.y = x.gate.t; return; }
        Buf wet; copy(wet.l, wet.r, l, r, m);
        x.fx->process(wet.l, wet.r, m, sl, sr_); scrub(wet.l, wet.r, m); x.ran = true;
        x.silentOut = peakOf(wet.l, wet.r, m) < kSilent ? std::min(x.silentOut + m, kForever) : 0;
        x.dry.run(l, r, m);
        if (!x.mix.still() || !x.gate.done()) { for (int k = 0; k < m; k++) { const float w = x.gate.unity() ? x.mix.next() : x.mix.next() * x.gate.next(); l[k] = l[k] * (1 - w) + wet.l[k] * w; r[k] = r[k] * (1 - w) + wet.r[k] * w; } return; }
        settle(x.mix); const float w = x.gate.unity() ? x.mix.y : x.mix.y * x.gate.y;
        if (w == 1) copy(l, r, wet.l, wet.r, m);
        else for (int k = 0; k < m; k++) { l[k] = l[k] * (1 - w) + wet.l[k] * w; r[k] = r[k] * (1 - w) + wet.r[k] * w; }
    }

    /** an effect with its sidechain input */
    void unit(Unit& x, float* l, float* r, int at, int m) {
        if (x.sc <= 0) { effect(x, l, r, m, nullptr, nullptr); return; }
        const Insert& from = *ins[(size_t)x.sc]; Buf sc;
        if (from.silent) zero(sc.l, sc.r, m); else copy(sc.l, sc.r, from.out.l + at, from.out.r + at, m);
        x.scLine.run(sc.l, sc.r, m); effect(x, l, r, m, sc.l, sc.r);
    }
    void slot(Slot& s, float* l, float* r, int at, int m) {
        if (s.fade.done()) { if (s.cur.fx) unit(s.cur, l, r, at, m); return; }
        Buf in, was; copy(in.l, in.r, l, r, m); copy(was.l, was.r, l, r, m);
        if (s.ghost.fx) unit(s.ghost, was.l, was.r, at, m);
        if (s.cur.fx) unit(s.cur, l, r, at, m);
        const bool stays = s.cur.fx && s.cur.from >= 0;     // an effect that moved here keeps its level; only the leaving one fades
        for (int k = 0; k < m; k++) {
            const float p = s.fade.next();
            if (stays) { l[k] += (was.l[k] - in.l[k]) * (1 - p); r[k] += (was.r[k] - in.r[k]) * (1 - p); }
            else { l[k] = was.l[k] + (l[k] - was.l[k]) * p; r[k] = was.r[k] + (r[k] - was.r[k]) * p; }
        }
    }
    /** remove the step a change of the chain would leave in the output */
    void declick(Insert& s) {
        if (s.declick) { s.declick = false; s.offL = s.lastL - s.out.l[0]; s.offR = s.lastR - s.out.r[0]; }
        if (s.offL == 0 && s.offR == 0) return;
        for (int k = 0; k < n; k++) { s.out.l[k] += s.offL; s.out.r[k] += s.offR; s.offL *= declickDecay; s.offR *= declickDecay; }
        if (std::abs(s.offL) < 1e-6f) s.offL = 0; if (std::abs(s.offR) < 1e-6f) s.offR = 0;
    }

    void skip(Insert& s) {
        for (int i = s.q.head; i >= 0; i = cmds[(size_t)i].next) apply(s, cmds[(size_t)i]);
        settle(s.gain); settle(s.panner); settle(s.width);
        for (int k = 0; k < 3; k++) if (s.eqOn[k] && !s.eq[k].still()) { settle(s.eq[k]); s.f[k].set(kEqType[k], kEqFreq[k], .7f, s.eq[k].y, sr); }
        for (Edge& e : s.in) { settle(e.gain); e.zeroRun = std::min(e.zeroRun + n, kForever); }
        s.mute.y = s.mute.t; settle(s.cross); s.lastL = s.lastR = 0;
        for (Slot& t : s.slot) { t.fade.y = t.fade.t; Unit& x = t.cur; if (x.fx) { x.ran = false; x.gate.y = x.gate.t; settle(x.mix); x.silentIn = std::min(x.silentIn + n, kForever); } }
        s.directZero = std::min(s.directZero + n, kForever); s.stripZero = std::min(s.stripZero + n, kForever);
    }

    void runInsert(int i) {
        Insert& s = *ins[(size_t)i];
        if (!s.needed || idle(s)) { skip(s); s.silent = true; return; }
        Buf direct; zero(direct.l, direct.r, n); bool fed = false;
        for (int c : s.channels) if (!ch[(size_t)c]->silent) { add(direct.l, direct.r, ch[(size_t)c]->out.l, ch[(size_t)c]->out.r, n); fed = true; }
        int next = s.q.head;
        for (int at = 0; at < n;) {
            while (next >= 0 && cmds[(size_t)next].offset <= at) { apply(s, cmds[(size_t)next]); next = cmds[(size_t)next].next; }
            const int end = next >= 0 ? cmds[(size_t)next].offset : n, m = end - at;
            float* l = s.out.l + at; float* r = s.out.r + at;
            bool live = fed;
            for (int c : s.clips) if (clips[(size_t)c].sounding()) { renderClip(clips[(size_t)c], direct.l + at, direct.r + at, m); live = true; }
            s.directZero = live ? 0 : std::min(s.directZero + m, kForever);
            copy(l, r, direct.l + at, direct.r + at, m); s.direct.run(l, r, m);
            for (Edge& e : s.in) {
                const Insert& from = *ins[(size_t)e.src];
                if (from.silent && e.zeroRun >= e.line.d) { e.gain.skip(m); continue; }
                e.zeroRun = from.silent ? e.zeroRun + m : 0;
                Buf t; if (from.silent) zero(t.l, t.r, m); else scale(e.gain, t.l, t.r, from.out.l + at, from.out.r + at, m);
                e.line.run(t.l, t.r, m); add(l, r, t.l, t.r, m);
            }
            for (int j = 0; j < kSlots; j++) { slot(s.slot[j], l, r, at, m); if (s.taps >> j & 1) copy(s.tapped[j].l + at, s.tapped[j].r + at, l, r, m); }
            s.stripZero = peakOf(l, r, m) < kSilent ? std::min(s.stripZero + m, kForever) : 0;
            strip(s, l, r, m, frame + at);
            at = end;
        }
        s.silent = false;
        declick(s); s.lastL = s.out.l[n - 1]; s.lastR = s.out.r[n - 1];
        raisePeak(peaks[(size_t)i * 2], peakOf(s.out.l, s.out.l, n)); raisePeak(peaks[(size_t)i * 2 + 1], peakOf(s.out.r, s.out.r, n));
    }

    /* ---- scheduling: only timing depends on the measured costs, never the result ---- */
    template <class F> void timed(float& cost, F&& work) {
        if (!pool) { work(); return; }
        const auto t = std::chrono::steady_clock::now(); work();
        cost += .25f * ((float)std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t).count() - cost);
    }
    static void channelJob(void* self, int k) { auto& m = *(Impl*)self; Channel& c = *m.ch[(size_t)m.chJobs[(size_t)k]]; m.timed(c.cost, [&] { m.runChannel(c); }); }
    static void insertJob(void* self, int k) { auto& m = *(Impl*)self; const int i = m.insJobs[(size_t)k]; m.timed(m.ins[(size_t)i]->cost, [&] { m.runInsert(i); }); }
    /** longest job first; workers are woken only for work that pays for the wake-up */
    template <class C> void parallel(std::vector<int>& jobs, const C& cost, void (*fn)(void*, int)) {
        if (pool && jobs.size() > 1 && n >= 32) {
            float sum = 0, longest = 0; for (int j : jobs) { sum += cost(j); longest = std::max(longest, cost(j)); }
            const float beside = sum - longest;
            if (beside >= detail::parallelThreshold) {
                std::sort(jobs.begin(), jobs.end(), [&](int a, int b) { return cost(a) > cost(b) || (cost(a) == cost(b) && a < b); });
                pool->run((int)jobs.size(), fn, this, detail::parallelThreshold > 0 ? (int)std::min(1000.f, 1 + beside / detail::parallelThreshold) : 1000);
                return;
            }
        }
        for (size_t k = 0; k < jobs.size(); k++) fn(this, (int)k);
    }

    void process(const std::vector<Event>& events, float* l, float* r, int frames) {
        n = frames; const uint64_t fp = detail::enableFtz();
        dispatch(events);
        chJobs.clear();
        for (size_t c = 0; c < ch.size(); c++) {
            Channel& x = *ch[c];
            if (x.live && !(x.ghost && x.presence.done()) && (!x.q.empty() || x.inst->active())) chJobs.push_back((int)c); else { x.silent = true; x.mute.y = x.mute.t; }
        }
        parallel(chJobs, [&](int c) { return ch[(size_t)c]->cost; }, channelJob);
        for (size_t lv = 0; lv + 1 < levelStart.size(); lv++) {
            insJobs.assign(order.begin() + levelStart[lv], order.begin() + levelStart[lv + 1]);
            parallel(insJobs, [&](int i) { return ins[(size_t)i]->cost; }, insertJob);
        }
        const Insert& master = *ins[0];
        if (master.silent) zero(l, r, n); else copy(l, r, master.out.l, master.out.r, n);
        sounding = !master.silent || !chJobs.empty() || std::any_of(ins.begin(), ins.end(), [](auto& s) { return !s->silent; });
        frame += n; transFrames = std::max(0, transFrames - n); detail::restoreFp(fp);
    }

    void markNeeded() {
        for (int i : order) {
            Insert& s = *ins[(size_t)i]; bool source = !s.channels.empty() || !s.clips.empty();
            for (const Slot& x : s.slot) source |= x.cur.has;            // effects may generate sound on their own
            for (const Edge& e : s.in) source |= ins[(size_t)e.src]->needed;
            s.needed = !offline || (s.audible && (source || i == 0));    // live: everything runs, mute and solo can change any time
        }
    }
};

Mixer::Mixer(ProjectPtr p, double sr, ThreadPool* pool, bool offline, const Mixer* base)
    : i(std::make_unique<Impl>(p, sr, pool, offline, base && canAdopt(*base->i->project, *p) ? base->i.get() : nullptr)) { i->markNeeded(); }
bool Mixer::canAdopt(const Project& a, const Project& b) { return a.inserts.size() == b.inserts.size(); }
void Mixer::adopt(Mixer& base) { i->adopt(*base.i); }
bool Mixer::busy() const { return i->transFrames > 0; }
bool Mixer::fresh() const { return i->isFresh; }
Mixer::~Mixer() = default;
void Mixer::process(const std::vector<Event>& e, float* l, float* r, int n) { i->process(e, l, r, n); }
int Mixer::latency() const { return i->total; }
Mixer::Level Mixer::peak(int insert) {
    if (!i->validInsert(insert)) return { 0, 0 };
    auto take = [&](int k) { return i->peaks[(size_t)(insert * 2 + k)].exchange(0.f, std::memory_order_relaxed); };
    return { take(0), take(1) };
}
void Mixer::setParam(const ParamAddr& p, float v) {
    Impl& m = *i;
    switch (p.kind) {
        case ParamAddr::Tempo: m.allTempo(v); break;
        case ParamAddr::MasterPitch: m.masterPitch = v; for (auto& c : m.ch) m.channelParam(*c, p, v); break;
        case ParamAddr::XFade: m.xfade = v; for (auto& s : m.ins) m.insertParam(*s, p, v); break;
        case ParamAddr::ChVol: case ParamAddr::ChPan: case ParamAddr::ChPitch: case ParamAddr::ChParam: case ParamAddr::ChOn: if (m.validChannel(p.a)) m.channelParam(*m.ch[(size_t)p.a], p, v); break;
        case ParamAddr::Send: m.sendParam(p.a, p.b, v); break;
        case ParamAddr::None: case ParamAddr::Swing: case ParamAddr::ChOther: break;
        default:
            if (!m.validInsert(p.a)) break;
            if (p.kind == ParamAddr::FxParam && p.b >= 0 && p.b < kSlots) { const Unit& x = m.ins[(size_t)p.a]->slot[p.b].cur; if (x.canSc && x.fx && p.c == x.fx->def.index("sc")) m.rewire(p.a, p.b, (int)std::lround(v)); }
            m.insertParam(*m.ins[(size_t)p.a], p, v);
    }
}
void Mixer::capture(int insert, unsigned slots) { if (i->validInsert(insert)) i->ins[(size_t)insert]->taps = slots; }
bool Mixer::output(int insert, int slot, const float*& l, const float*& r) const {
    if (!i->validInsert(insert) || slot >= kSlots) return false;
    const Insert& s = *i->ins[(size_t)insert]; if (s.silent || (slot >= 0 && !(s.taps >> slot & 1))) return false;
    const Buf& b = slot < 0 ? s.out : s.tapped[slot]; l = b.l; r = b.r; return true;
}
float Mixer::reduction(int insert, int slot) const {
    if (!i->validInsert(insert) || slot < 0 || slot >= kSlots) return 0;
    const Unit& x = i->ins[(size_t)insert]->slot[slot].cur; return x.fx && x.ran ? x.fx->gainReduction() : 0;
}
void Mixer::silence() {
    for (auto& c : i->ch) if (c->inst) c->inst->kill(-1);
    for (auto& x : i->clips) i->stopClip(x);
}
bool Mixer::active() const { return i->sounding; }
} // namespace tk
