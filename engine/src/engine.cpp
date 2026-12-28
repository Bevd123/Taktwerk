// Engine: the control thread builds, the audio thread plays. They talk through lock-free queues only.
// renderOffline() drives the same sequencer and mixer without threads in between.
#include "tk/engine.h"
#include "external_host.h"
#include <array>
#include <chrono>
#include <thread>

namespace tk {
namespace detail { uint64_t enableFtz(); void restoreFp(uint64_t); }
namespace {
constexpr int kMaxInserts = 128;
constexpr int kTapFrames = 8192, kTaps = 9;         // per insert: post fader and eight effect slots
constexpr double kFade = .03;                       // crossfade when the project is swapped
constexpr size_t kMaxEvents = 24000;                // more than the sequencer can emit per block
constexpr int64_t kLiveId = INT64_C(1) << 62;       // live notes never collide with sequencer ids

/** half the cores minus the audio thread itself: measured on 4 cores, a second worker adds CPU load but no speed; the rest stays free for the system */
int autoWorkers(int w) { return w >= 0 ? w : clampv((int)std::thread::hardware_concurrency() / 2 - 1, 0, 3); }

void raise(std::atomic<float>& a, float v) { float cur = a.load(std::memory_order_relaxed); while (v > cur && !a.compare_exchange_weak(cur, v, std::memory_order_relaxed)) {} }

/** single producer, single consumer ring */
template <class T, int N> struct Spsc {
    T item[N] {}; std::atomic<uint32_t> head { 0 }, tail { 0 };
    bool push(const T& x) { const uint32_t t = tail.load(std::memory_order_relaxed); if (t - head.load(std::memory_order_acquire) >= N) return false; item[t % N] = x; tail.store(t + 1, std::memory_order_release); return true; }
    uint32_t end() const { return tail.load(std::memory_order_acquire); }
    bool pop(T& x, uint32_t until) { const uint32_t h = head.load(std::memory_order_relaxed); if (h == until) return false; x = item[h % N]; head.store(h + 1, std::memory_order_release); return true; }
    bool full() const { return tail.load(std::memory_order_relaxed) - head.load(std::memory_order_acquire) >= N; }
};

/** ring of one tap: the audio thread writes while somebody reads, any samples read may be overwritten meanwhile (display only) */
struct Tap {
    std::atomic<uint32_t> asked { 0 }; uint32_t ttl = 0;                 // ttl: audio thread only, frames left to record
    std::atomic<uint64_t> written { 0 }, start { 0 };                    // frames ever written; older than start = not valid
    std::atomic<float> l[kTapFrames] {}, r[kTapFrames] {};
    void write(const float* a, const float* b, int n) {
        const uint64_t w = written.load(std::memory_order_relaxed);
        for (int k = 0; k < n; k++) { const size_t at = (size_t)((w + (uint64_t)k) % kTapFrames); l[at].store(a ? a[k] : 0.f, std::memory_order_relaxed); r[at].store(b ? b[k] : 0.f, std::memory_order_relaxed); }
        written.store(w + (uint64_t)n, std::memory_order_release);
        ttl = ttl > (uint32_t)n ? ttl - (uint32_t)n : 0; if (!ttl) start.store(w + (uint64_t)n, std::memory_order_release);
    }
};

struct Command {
    enum Type { NoteOn, NoteOff, Param, Play, PlayIn, Stop, Seek, Mode, Loop, Preview } type = Stop;
    int a = 0, b = 0, c = 0; double d = 0, d2 = 0; float value = 0; ParamAddr::Kind kind = ParamAddr::None; Note note; uint32_t version = 0 /* of the project when sent */;
};

/** everything that belongs to one project version */
struct State {
    ProjectPtr project; uint32_t version = 0; std::unique_ptr<Mixer> mixer; std::unique_ptr<Sequencer> seq; std::vector<uint8_t> automated;
    // set when it continues the state `base` instead of replacing it
    const State* base = nullptr; std::shared_ptr<Sequencer::Update> update;
    std::vector<int> automatedFrom;                                    // new automation -> the old one with the same target
    struct Orphan { int old; ParamAddr addr; float value; }; std::vector<Orphan> orphans;   // targets that lost their automation
};

bool external(const Project& P, const ParamAddr& p) {
    if (p.kind == ParamAddr::ChParam) return p.a >= 0 && p.a < (int)P.channels.size() && isExternal(P.channels[(size_t)p.a].type);
    return p.kind == ParamAddr::FxParam && p.a >= 0 && p.a < (int)P.inserts.size() && p.b >= 0 && p.b < (int)P.inserts[(size_t)p.a].fx.size() && isExternal(P.inserts[(size_t)p.a].fx[(size_t)p.b].type);
}

/** the project's own value of an automated parameter */
float baseValue(const Project& P, const ParamAddr& p) {
    auto at = [](const std::vector<float>& v, int i) { return i >= 0 && i < (int)v.size() ? v[(size_t)i] : 0.f; };
    switch (p.kind) {
        case ParamAddr::Tempo: return (float)P.tempo;
        case ParamAddr::MasterPitch: return P.masterPitch;
        case ParamAddr::XFade: return P.xfade;
        case ParamAddr::ChOn: return P.channels[(size_t)p.a].mute ? 0.f : 1.f;
        case ParamAddr::InsOn: return P.inserts[(size_t)p.a].mute ? 0.f : 1.f;
        case ParamAddr::FxOn: return P.inserts[(size_t)p.a].fx[(size_t)p.b].on ? 1.f : 0.f;
        case ParamAddr::ChVol: return P.channels[(size_t)p.a].vol;
        case ParamAddr::ChPan: return P.channels[(size_t)p.a].pan;
        case ParamAddr::ChPitch: return P.channels[(size_t)p.a].pitch;
        case ParamAddr::ChParam: return at(P.channels[(size_t)p.a].params, p.c);
        case ParamAddr::InsVol: return P.inserts[(size_t)p.a].vol;
        case ParamAddr::InsPan: return P.inserts[(size_t)p.a].pan;
        case ParamAddr::InsWidth: return P.inserts[(size_t)p.a].width;
        case ParamAddr::InsEqL: return P.inserts[(size_t)p.a].eqL;
        case ParamAddr::InsEqM: return P.inserts[(size_t)p.a].eqM;
        case ParamAddr::InsEqH: return P.inserts[(size_t)p.a].eqH;
        case ParamAddr::Send: { const auto& s = P.inserts[(size_t)p.a].sends; const auto i = s.find(p.b); return i == s.end() ? 0.f : i->second; }
        case ParamAddr::FxMix: return P.inserts[(size_t)p.a].fx[(size_t)p.b].mix;
        case ParamAddr::FxParam: return at(P.inserts[(size_t)p.a].fx[(size_t)p.b].params, p.c);
        default: return 0;
    }
}
}

struct Engine::Impl {
    const double sr;
    std::unique_ptr<ThreadPool> pool;
    // control thread
    ProjectPtr project; State* last = nullptr;          // the newest state handed over
    ext::Registry externals;                            // plug-in instances
    uint32_t version = 0;
    bool realign = false; std::chrono::steady_clock::time_point realigned {};
    // exchange
    std::atomic<State*> pending { nullptr };
    Spsc<Command, 1024> commands;
    Spsc<State*, 8> retired;
    std::atomic<bool> playing { false };
    std::atomic<double> tick { 0 };
    std::atomic<float> load { 0 };
    std::atomic<float> peaks[kMaxInserts][2] {}, reductions[kMaxInserts][kTaps - 1] {};
    mutable std::atomic<Tap*> taps[kMaxInserts][kTaps] {};               // created by the reader, kept until the engine goes
    // audio thread
    State* cur = nullptr; State* old = nullptr; int fadeAt = 0, fadeLen = 1;
    std::vector<Event> events, live, none;
    int64_t startIn = -1;                                // frames until a playIn starts, -1: none
    static constexpr int kKeys = 512; std::array<Event, kKeys> keys {}; int nkeys = 0;   // liveNoteOn/Off not played yet, in call order
    Sequencer::Mode mode = Sequencer::Pattern; int pattern = 0; bool userLoop = false, running = false;
    double cursor = 0, playFrom = 0, previewA = 0, previewB = 0;
    bool previewing() const { return mode == Sequencer::Song && previewB - previewA >= 6; }

    Impl(double rate, int workers) : sr(rate), externals(rate) {
        const int w = autoWorkers(workers); if (w > 0) pool = std::make_unique<ThreadPool>(w);
        events.reserve(kMaxEvents); live.reserve(1024); fadeLen = std::max(1, (int)(kFade * sr));
    }
    ~Impl() { collect(); delete pending.exchange(nullptr); delete cur; delete old; for (auto& row : taps) for (auto& t : row) delete t.load(); }

    /** which taps are being read, and therefore which effect outputs the mixer has to keep */
    void arm(Mixer& mixer, int inserts) {
        for (int i = 0; i < inserts; i++) {
            unsigned slots = 0;
            for (int k = 0; k < kTaps; k++) if (Tap* t = taps[i][k].load(std::memory_order_acquire)) {
                if (t->asked.exchange(0, std::memory_order_relaxed)) t->ttl = (uint32_t)sr;
                if (t->ttl && k) slots |= 1u << (k - 1);
            }
            mixer.capture(i, slots);
        }
    }
    void record(const Mixer& mixer, int inserts, int n) {
        for (int i = 0; i < inserts; i++) {
            for (int k = 0; k < kTaps; k++) if (Tap* t = taps[i][k].load(std::memory_order_acquire)) if (t->ttl) {
                const float* a = nullptr; const float* b = nullptr; if (!mixer.output(i, k - 1, a, b)) a = b = nullptr;
                t->write(a, b, n);
            }
            for (int j = 0; j < kTaps - 1; j++) reductions[i][j].store(mixer.reduction(i, j), std::memory_order_relaxed);
        }
    }

    /* ---- control side ---- */
    void collect() { State* s = nullptr; while (retired.pop(s, retired.end())) delete s; }
    void send(Command c) { collect(); c.version = version; commands.push(c); }
    /** what has to happen besides building, so that `s` can continue `b` */
    static void plan(State& s, const State& b) {
        const Project& A = *b.project; const Project& B = *s.project; bool resend = A.tempo != B.tempo || s.mixer->fresh() || A.autos.size() != B.autos.size();
        auto samePoint = [](const PAutoPoint& x, const PAutoPoint& y) { return x.t == y.t && x.v == y.v && x.c == y.c && x.hold == y.hold && x.smooth == y.smooth; };
        for (size_t i = 0; !resend && i < A.autos.size(); i++) {
            const PAuto& x = A.autos[i]; const PAuto& y = B.autos[i];
            resend = x.target != y.target || x.addr.kind != y.addr.kind || x.addr.a != y.addr.a || x.addr.b != y.addr.b || x.addr.c != y.addr.c || x.len != y.len || x.fine != y.fine
                || !std::equal(x.pts.begin(), x.pts.end(), y.pts.begin(), y.pts.end(), samePoint) || (x.addr.kind != ParamAddr::None && baseValue(A, x.addr) != baseValue(B, y.addr));
        }
        std::vector<std::array<double, 6>> was, now;
        for (auto* side : { &A, &B }) for (const PClip& c : side->clips) if (c.type == PClip::Auto) (side == &A ? was : now).push_back({ (double)c.ref, c.t, c.d, c.off, (double)c.mute, (double)c.track });
        resend |= was != now || A.tracks.size() != B.tracks.size() || !std::equal(A.tracks.begin(), A.tracks.end(), B.tracks.begin(), [](const PTrack& x, const PTrack& y) { return x.mute == y.mute && x.solo == y.solo; });
        s.automatedFrom.assign(B.autos.size(), -1);
        for (size_t i = 0; i < B.autos.size(); i++) for (size_t o = 0; o < A.autos.size(); o++) if (A.autos[o].target == B.autos[i].target) { s.automatedFrom[i] = (int)o; break; }
        for (size_t o = 0; o < A.autos.size(); o++) {
            const bool automated = std::any_of(B.clips.begin(), B.clips.end(), [&](const PClip& c) { return c.type == PClip::Auto && !c.mute && c.ref >= 0 && c.ref < (int)B.autos.size() && B.autos[(size_t)c.ref].target == A.autos[o].target; });
            if (automated) continue;
            ParamAddr a = B.resolve(A.autos[o].target); if (a.kind == ParamAddr::None) continue;
            a.def = {}; s.orphans.push_back({ (int)o, a, baseValue(B, a) });
        }
        s.update = Sequencer::makeUpdate(A, s.project, resend); s.base = &b;
    }

    /* ---- audio side ---- */
    bool looping() const { return mode == Sequencer::Pattern || previewing() || userLoop || (cur && cur->project->loopOn); }
    void configure(State& s) {
        s.seq->setMode(mode, pattern); s.seq->setLoop(mode == Sequencer::Pattern || previewing() || userLoop || s.project->loopOn);
        s.seq->setRange(previewing() ? previewA : 0, previewing() ? previewB : 0);
    }
    void accept() {
        if (old || retired.full() || (cur && cur->mixer->busy())) return;          // one fade at a time
        State* next = pending.exchange(nullptr, std::memory_order_acq_rel); if (!next) return;
        if (next->base && next->base == cur) { carryOn(*next); return; }
        next->mixer->claim();
        configure(*next);
        if (running && cur) next->seq->play(cur->seq->tick());
        old = cur; cur = next; fadeAt = 0;
    }
    /** the running parts move into the new state; nothing is interrupted */
    void carryOn(State& next) {
        next.mixer->adopt(*cur->mixer);
        next.seq = std::move(cur->seq); configure(next); next.seq->apply(*next.update);
        for (size_t i = 0; i < next.automated.size(); i++) { const int o = next.automatedFrom[i]; if (o >= 0 && o < (int)cur->automated.size()) next.automated[i] = cur->automated[(size_t)o]; }
        for (const auto& x : next.orphans) if (x.old < (int)cur->automated.size() && cur->automated[(size_t)x.old]) next.mixer->setParam(x.addr, x.value);
        retired.push(cur); cur = &next;                     // room was checked in accept()
    }
    void restore() {
        State& s = *cur;
        for (size_t i = 0; i < s.automated.size(); i++) if (s.automated[i]) { const ParamAddr& a = s.project->autos[i].addr; s.mixer->setParam(a, baseValue(*s.project, a)); s.automated[i] = 0; }
    }
    void start(double at) {
        if (!looping() && mode == Sequencer::Song && at >= cur->project->songLen()) at = 0;
        configure(*cur); cur->seq->play(at); running = true; playFrom = at;
    }
    void halt() { cur->seq->stop(); running = false; restore(); cursor = playFrom; }
    void handle(const Command& c) {
        if (c.type == Command::Preview) { previewA = c.d; previewB = c.d2; if (cur) configure(*cur); return; }
        if (!cur) { if (c.type == Command::Mode) { mode = (Sequencer::Mode)c.a; pattern = c.b; } else if (c.type == Command::Loop) userLoop = c.a != 0; return; }
        switch (c.type) {
            case Command::NoteOn: case Command::NoteOff: {
                if (live.size() == live.capacity()) break;
                Event e {}; e.type = c.type == Command::NoteOn ? Event::NoteOn : Event::NoteOff; e.channel = c.a; e.note = c.note; e.note.id |= kLiveId; live.push_back(e); break;
            }
            case Command::Param: {
                ParamAddr p; p.kind = c.kind; p.a = c.a; p.b = c.b; p.c = c.c;
                if (c.version < cur->version && external(*cur->project, p)) break;     // a newer project has the last word for plug-ins
                cur->mixer->setParam(p, c.value); break;
            }
            case Command::Play: startIn = -1; if (!running) start(cursor); break;
            case Command::PlayIn: startIn = running ? -1 : (int64_t)c.d; break;
            case Command::Stop: startIn = -1; cur->mixer->silence(); if (running) halt(); else cursor = 0; break;
            case Command::Seek: cursor = std::max(0.0, c.d); if (running) { cur->mixer->silence(); playFrom = cursor; cur->seq->play(cursor); } break;
            case Command::Mode: {
                const bool other = mode != (Sequencer::Mode)c.a; mode = (Sequencer::Mode)c.a; pattern = c.b;
                if (!other) { configure(*cur); break; }
                const bool was = running; if (was) { cur->mixer->silence(); halt(); } cursor = 0; configure(*cur); if (was) start(0); break;
            }
            case Command::Loop: userLoop = c.a != 0; configure(*cur); break;
            case Command::Preview: break;
        }
    }

    void key(Event::Type type, int channel, const Note& note, int offset) {
        if (nkeys >= kKeys) return;
        Event e {}; e.type = type; e.channel = channel; e.note = note; e.note.id |= kLiveId; e.offset = std::max(0, offset); keys[(size_t)nkeys++] = e;
    }
    /** the keys due in this block go where their frame is among the sequencer's events (which are sorted); call order stays */
    void merge(int n) {
        int kept = 0;
        for (int k = 0; k < nkeys; k++) {
            Event e = keys[(size_t)k];
            if (e.offset >= n) { e.offset -= n; keys[(size_t)kept++] = e; continue; }
            if (events.size() < events.capacity()) events.insert(std::upper_bound(events.begin(), events.end(), e.offset, [](int at, const Event& x) { return at < x.offset; }), e);
        }
        nkeys = kept;
    }

    void block(float* l, float* r, int n) {
        const uint32_t until = commands.end();      // read first: a command sent after setProject() then finds the new state
        accept();
        live.clear();
        if (!pending.load(std::memory_order_acquire)) { Command c; while (commands.pop(c, until)) handle(c); }
        if (!cur) { nkeys = 0; std::fill(l, l + n, 0.f); std::fill(r, r + n, 0.f); return; }
        State& s = *cur;
        events.assign(live.begin(), live.end());
        if (startIn >= 0 && startIn < n) {               // the count-in ends inside this block
            const int at = (int)startIn; startIn = -1;
            if (at > 0) s.seq->advance(at, events);
            if (!running) start(cursor);
            const size_t first = events.size(); s.seq->advance(n - at, events);
            for (size_t k = first; k < events.size(); k++) events[k].offset += at;
        } else { s.seq->advance(n, events); if (startIn >= 0) startIn -= n; }
        merge(n);
        for (const Event& e : events) if ((e.type == Event::Param || e.type == Event::Tempo) && e.autoIndex >= 0 && e.autoIndex < (int)s.automated.size() && running) s.automated[(size_t)e.autoIndex] = 1;
        const int inserts = std::min<int>((int)s.project->inserts.size(), kMaxInserts);
        arm(*s.mixer, inserts);
        s.mixer->process(events, l, r, n);
        record(*s.mixer, inserts, n);
        if (running && s.seq->ended()) halt();
        for (int i = 0; i < inserts; i++) {
            const Mixer::Level v = s.mixer->peak(i); raise(peaks[i][0], v.l); raise(peaks[i][1], v.r);
        }
        if (old) crossfade(l, r, n);
    }
    void crossfade(float* l, float* r, int n) {
        float ol[kMaxBlock], orr[kMaxBlock]; old->mixer->process(none, ol, orr, n);
        for (int k = 0; k < n; k++) { const float g = std::min(1.f, (float)(fadeAt + k) / (float)fadeLen); l[k] = ol[k] + (l[k] - ol[k]) * g; r[k] = orr[k] + (r[k] - orr[k]) * g; }
        fadeAt += n; if (fadeAt >= fadeLen && retired.push(old)) old = nullptr;
    }
};

Engine::Engine(double sampleRate, int workers) : i(std::make_unique<Impl>(sampleRate, workers)) {}
double Engine::sampleRate() const { return i->sr; }
Engine::~Engine() = default;
void Engine::setProject(ProjectPtr p) {
    i->collect(); if (!p) return;
    // a state the audio thread has not picked up yet is replaced; we continue from the one it has
    // it is only deleted once its successor exists: if building throws, it goes back and `last` stays valid
    struct Held { std::atomic<State*>& slot; std::unique_ptr<State> state; ~Held() { if (state) slot.store(state.release(), std::memory_order_release); } }
        unpicked { i->pending, std::unique_ptr<State>(i->pending.exchange(nullptr, std::memory_order_acq_rel)) };
    const State* base = unpicked.state ? unpicked.state->base : i->last;
    if (base && !Mixer::canAdopt(*base->project, *p)) base = nullptr;
    auto s = std::make_unique<State>(); s->project = p; s->version = i->version + 1;
    s->mixer = std::make_unique<Mixer>(p, i->sr, i->pool.get(), false, base ? base->mixer.get() : nullptr, &i->externals);
    s->automated.assign(p->autos.size(), 0);
    if (base) Impl::plan(*s, *base);
    else { s->seq = std::make_unique<Sequencer>(); s->seq->prepare(i->sr); s->seq->setProject(p); }
    i->project = std::move(p); i->last = s.get(); i->version = s->version; unpicked.state.reset();
    i->pending.store(s.release(), std::memory_order_release);
}
ProjectPtr Engine::project() const { return i->project; }
std::vector<ExternalEvent> Engine::pollExternal() {
    std::vector<ExternalEvent> out; i->collect(); if (!i->project) return out;
    ext::poll(i->externals, *i->project, out, i->realign);
    // a plug-in that changes its latency all the time must not keep the engine busy building graphs
    if (const auto now = std::chrono::steady_clock::now(); i->realign && now - i->realigned > std::chrono::milliseconds(200)) { i->realign = false; i->realigned = now; setProject(i->project); }
    return out;
}
bool Engine::captureExternal(Project& p, std::string_view id) { return ext::capture(i->externals, p, id); }
std::shared_ptr<ExternalPlugin> Engine::externalPlugin(std::string_view id) const { return ext::pluginOf(i->externals, id); }
bool Engine::reviveExternal(std::string_view id) {
    const auto c = i->externals.find(id); if (!c || !i->project) return false;
    i->externals.retire(*c); setProject(i->project); return true;
}
int Engine::latency() const { return i->last ? i->last->mixer->latency() : 0; }
ext::Registry& Engine::externalRegistry() { return i->externals; }
void Engine::setPreviewRange(double a, double b) { Command c; c.type = Command::Preview; c.d = std::isfinite(a) ? std::max(0.0, a) : 0; c.d2 = std::isfinite(b) ? b : 0; i->send(c); }
void Engine::setMode(Sequencer::Mode m, int pattern) { Command c; c.type = Command::Mode; c.a = m; c.b = pattern; i->send(c); }
void Engine::setLoop(bool on) { Command c; c.type = Command::Loop; c.a = on; i->send(c); }
void Engine::play() { Command c; c.type = Command::Play; if (i->project) i->playing = true; i->send(c); }
void Engine::playIn(int64_t frames) { Command c; c.type = Command::PlayIn; c.d = (double)std::max<int64_t>(0, frames); i->send(c); }
void Engine::livePlayIn(int64_t frames) { if (i->cur && !i->running) i->startIn = std::max<int64_t>(0, frames); }
void Engine::stop() { Command c; c.type = Command::Stop; i->playing = false; i->send(c); }
void Engine::seek(double t) { Command c; c.type = Command::Seek; c.d = t; i->tick = std::max(0.0, t); i->send(c); }
bool Engine::playing() const { return i->playing.load(); }
double Engine::tick() const { return i->tick.load(); }
void Engine::noteOn(int channel, const Note& n) { Command c; c.type = Command::NoteOn; c.a = channel; c.note = n; i->send(c); }
void Engine::noteOff(int channel, int64_t id) { Command c; c.type = Command::NoteOff; c.a = channel; c.note.id = id; i->send(c); }
void Engine::liveNoteOn(int channel, const Note& n, int offset) { i->key(Event::NoteOn, channel, n, offset); }
void Engine::liveNoteOff(int channel, int64_t id, int offset) { Note n; n.id = id; i->key(Event::NoteOff, channel, n, offset); }
void Engine::setParam(const ParamAddr& p, float value) { Command c; c.type = Command::Param; c.kind = p.kind; c.a = p.a; c.b = p.b; c.c = p.c; c.value = value; i->send(c); }
void Engine::process(float* l, float* r, int n) {
    const auto t0 = std::chrono::steady_clock::now(); const uint64_t fp = detail::enableFtz(); const int frames = n;
    while (n > 0) { const int k = std::min(n, kMaxBlock); i->block(l, r, k); l += k; r += k; n -= k; }
    if (i->cur) { i->playing = i->running; i->tick = i->running ? i->cur->seq->tick() : i->cursor; }
    detail::restoreFp(fp);
    if (frames > 0) { const float used = (float)(std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() * i->sr / frames); const float prev = i->load.load(std::memory_order_relaxed); i->load.store(prev + .05f * (used - prev), std::memory_order_relaxed); }
}
float Engine::load() const { return i->load.load(); }
Mixer::Level Engine::peak(int insert) {
    if (insert < 0 || insert >= kMaxInserts) return { 0, 0 };
    return { i->peaks[insert][0].exchange(0.f, std::memory_order_relaxed), i->peaks[insert][1].exchange(0.f, std::memory_order_relaxed) };
}

int Engine::readScope(int insert, int fxSlot, float* l, float* r, int n) const {
    if (insert < 0 || insert >= kMaxInserts || fxSlot < -1 || fxSlot >= kTaps - 1 || n <= 0) return 0;
    auto& place = i->taps[insert][fxSlot + 1]; Tap* t = place.load(std::memory_order_acquire);
    if (!t) { auto made = std::make_unique<Tap>(); Tap* none = nullptr; if (place.compare_exchange_strong(none, made.get(), std::memory_order_acq_rel)) t = made.release(); else t = none; }
    t->asked.store(1, std::memory_order_relaxed);
    const uint64_t end = t->written.load(std::memory_order_acquire), first = t->start.load(std::memory_order_acquire);
    const uint64_t have = std::min<uint64_t>(end > first ? end - first : 0, kTapFrames - kMaxBlock);       // the block being written is not readable
    const int m = (int)std::min<uint64_t>(have, (uint64_t)n);
    for (int k = 0; k < m; k++) { const size_t at = (size_t)((end - (uint64_t)m + (uint64_t)k) % kTapFrames); l[k] = t->l[at].load(std::memory_order_relaxed); r[k] = t->r[at].load(std::memory_order_relaxed); }
    return m;
}
float Engine::gainReduction(int insert, int fxSlot) const {
    if (insert < 0 || insert >= kMaxInserts || fxSlot < 0 || fxSlot >= kTaps - 1) return 0;
    return i->reductions[insert][fxSlot].load(std::memory_order_relaxed);
}

Audio renderOffline(ProjectPtr p, const RenderOptions& o) {
    Audio out; out.sampleRate = o.sampleRate; if (!p) return out;
    const double sr = o.sampleRate; const bool song = o.pattern < 0;
    double end = o.to;
    if (end <= o.from) end = song ? p->songLen() : o.pattern < (int)p->patterns.size() ? p->patLen(p->patterns[(size_t)o.pattern]) : 384;
    const int workers = autoWorkers(o.workers); std::unique_ptr<ThreadPool> pool; if (workers > 0) pool = std::make_unique<ThreadPool>(workers);
    ext::Registry externals(sr, true, o.live ? &o.live->externalRegistry() : nullptr);
    Mixer mixer(p, sr, pool.get(), true, nullptr, &externals);
    Sequencer seq; seq.prepare(sr); seq.setProject(p); seq.setMode(song ? Sequencer::Song : Sequencer::Pattern, song ? 0 : o.pattern); seq.setLoop(false); seq.setRange(o.from, end);
    const size_t main = (size_t)std::llround(seq.seconds(o.from, end) * sr), tail = (size_t)std::llround(std::max(0.0, o.tail) * sr), lead = (size_t)mixer.latency(), total = lead + main + tail;
    seq.play(o.from);
    std::vector<Event> events; events.reserve(kMaxEvents);
    out.l.resize(total); out.r.resize(total);
    for (size_t at = 0, block = 0; at < total; block++) {
        const int n = (int)std::min<size_t>(kMaxBlock, total - at);
        events.clear(); seq.advance(n, events);
        mixer.process(events, &out.l[at], &out.r[at], n); at += (size_t)n;
        if (o.progress && block % 172 == 0 && !o.progress((double)at / (double)total)) return Audio { sr, {}, {} };
    }
    out.warnings = mixer.warnings();
    // cut the latency lead-in and the silent end of the tail
    size_t last = total; while (last > lead + main && std::abs(out.l[last - 1]) < 1e-4f && std::abs(out.r[last - 1]) < 1e-4f) last--;
    for (auto* c : { &out.l, &out.r }) { c->resize(last); c->erase(c->begin(), c->begin() + (std::ptrdiff_t)lead); }
    if (o.progress && !o.progress(1)) return Audio { sr, {}, {} };
    return out;
}
} // namespace tk
