// Port of js/audio/sequencer.js, frame accurate.
// The song is scheduled in quanta of 6 ticks like the web version (automation, tempo, note lookup). Each quantum puts
// events with absolute frame times into a priority queue; advance() drains it, so results do not depend on block sizes.
#include "tk/engine.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <type_traits>
#include <unordered_map>

namespace tk {
namespace {
constexpr double Q = 6;                 // ticks per quantum
constexpr double kEps = 1e-7;           // ticks; absorbs rounding of the accumulated position
constexpr double kMinSpan = Q;          // shortest loop, range or pattern: bounds the quanta and wraps per block
constexpr size_t kMaxPending = 16384, kMaxEchoes = 16384, kMaxSounding = 4096, kMaxHits = 4096, kMaxArpNotes = 512;
constexpr size_t kMaxRuns = 128, kRunNotes = 32;
constexpr int kChFirst = 3, kChCount = 8;    // ParamAddr::ChOther: arpMode, arpRate, arpOct, arpGate, echoN, echoTime, echoFb, echoPitch
constexpr int kArpTicks[] = { 96, 48, 32, 24, 16, 12 };
// order of events at the same frame
enum Prio : uint8_t { PrioOff, PrioClipStop, PrioTransport, PrioTempo, PrioParam, PrioClipStart, PrioNote };

// at/okey: song position and key of the pattern note a sound comes from (arp and echo keep them), to find it again after an edit
struct SNote { double t, d; float key, vel, pan, fine; bool slide; int ch; double at = 0; float okey = 0; };
struct Src { double at = 0, d = 0; float key = 0; bool direct = false; };     // direct: the note's own length applies
struct Pat { double len = 384; std::vector<SNote> notes; };
struct Hit { SNote n; double at, d; bool done; };
struct Echo { double at, sw, d; SNote n; bool isEcho; };                  // arp/echo note waiting for its quantum (absolute ticks)
struct Pending { int64_t frame; uint64_t seq; Prio prio; double seconds /* note length */; Event e; Src src {}; };
struct Knobs { int mode, rate, oct; float gate; int echoN; float time, fb; int pitch; };   // arp and echo of a channel right now
// an arpeggio with automated settings; its steps are made quantum by quantum so that changes reach it
struct Run { double at, start /* ticks played */, d, off; int i, ch, count; SNote held[kRunNotes]; };
struct Sounding { int64_t id; int ch; Src src; };
struct Later { bool operator()(const Pending& a, const Pending& b) const {
    return a.frame != b.frame ? a.frame > b.frame : a.prio != b.prio ? a.prio > b.prio : a.seq > b.seq; } };

double rnd(double seed) {
    uint32_t x = ((uint32_t)(int64_t)seed ^ 0x9e3779b9u) * 0x85ebca6bu;
    x ^= x >> 13; x *= 0xc2b2ae35u;
    return (x ^ x >> 16) / 4294967296.0;
}
double paramValue(const PAuto& a, double local) {
    const float n = a.value(local);
    // tempo in double: a float BPM would drift over a long song
    if (a.addr.kind == ParamAddr::Tempo) return std::round((20 + (double)n * 280) * 100) / 100;
    return std::round((double)a.addr.def.denorm(n) * 1e6) / 1e6;   // rounded like the web version, so repeats are dropped alike
}
Event make(Event::Type t) { Event e {}; e.type = t; return e; }
} // namespace

struct Sequencer::Impl {
    double sr = 44100;
    ProjectPtr P;
    // compiled project
    std::vector<Pat> pats;
    std::vector<int> patClips, autoClips, audioClips;   // audible, unmuted clip indices in file order
    std::vector<int> autoSlot;                          // auto index -> slot of its target
    std::vector<std::array<int, kChCount>> chSlot;      // per channel: slot that automates the arp/echo setting, -1
    int swingSlot = -1;
    // settings
    Mode mode = Mode::Pattern; int pattern = 0; bool loop = false; double ra = 0, rb = 0;
    // transport
    bool playing = false, ended = false, startReq = false, flushReq = false, resync = false;
    double startTick = 0, stopTick = 0;
    double qa = 0, qb = 0, qt = 0, qEnd = 0;            // current quantum: ticks qa..qb, frames qt..qEnd
    double fpt = 1, abs = 0, bpm = 130;                 // frames per tick, ticks played since start
    int64_t now = 0, nextId = 1;
    uint64_t seq = 0;
    // fixed storage
    std::vector<Pending> queue;
    std::vector<Echo> echoes;
    std::vector<Sounding> sounding;
    std::vector<uint8_t> clipOn;
    std::vector<double> lastValue;                      // per target slot
    std::vector<uint8_t> hasValue;
    std::vector<int> best, bestOrder;                   // chase scratch, per slot
    std::vector<Hit> hits;
    std::vector<SNote> arp;
    std::vector<Run> runs;

    Impl() { queue.reserve(kMaxPending); echoes.reserve(kMaxEchoes); sounding.reserve(kMaxSounding); hits.reserve(kMaxHits); arp.reserve(kMaxArpNotes); runs.reserve(kMaxRuns); }

    // ---- compile (not realtime) ----
    void compile(ProjectPtr p) {
        const ProjectPtr old = std::move(P);
        P = std::move(p);
        pats.clear(); patClips.clear(); autoClips.clear(); audioClips.clear(); autoSlot.clear();
        std::vector<std::string_view> targets;
        if (P) {
            for (const auto& pt : P->patterns) {
                Pat c; c.len = std::max(kMinSpan, P->patLen(pt));
                for (size_t ch = 0; ch < pt.notes.size() && ch < P->channels.size(); ch++)
                    for (const auto& n : pt.notes[ch]) if (!n.mute) c.notes.push_back({ n.t, n.d, n.key, n.vel, n.pan, n.fine, n.slide, (int)ch });
                std::stable_sort(c.notes.begin(), c.notes.end(), [](const SNote& a, const SNote& b) { return a.t < b.t; });
                pats.push_back(std::move(c));
            }
            bool solo = false;
            for (const auto& t : P->tracks) solo |= t.solo;
            for (size_t i = 0; i < P->clips.size(); i++) {
                const PClip& c = P->clips[i];
                const bool heard = c.track < 0 || c.track >= (int)P->tracks.size() || (solo ? P->tracks[(size_t)c.track].solo : !P->tracks[(size_t)c.track].mute);
                if (c.mute || !heard) continue;
                if (c.type == PClip::Audio) audioClips.push_back((int)i);
                else if (c.ref < 0) continue;
                else if (c.type == PClip::Pattern && c.ref < (int)P->patterns.size()) patClips.push_back((int)i);
                else if (c.type == PClip::Auto && c.ref < (int)P->autos.size() && P->autos[(size_t)c.ref].addr.kind != ParamAddr::None) autoClips.push_back((int)i);
            }
            for (const auto& a : P->autos) {
                const auto it = std::find(targets.begin(), targets.end(), a.target);
                autoSlot.push_back((int)(it - targets.begin()));
                if (it == targets.end()) targets.push_back(a.target);
            }
        }
        chSlot.assign(P ? P->channels.size() : 0, {});
        for (auto& c : chSlot) c.fill(-1);
        swingSlot = -1;
        for (const int i : autoClips) {
            const int ref = P->clips[(size_t)i].ref; const ParamAddr& to = P->autos[(size_t)ref].addr;
            if (to.kind == ParamAddr::Swing) swingSlot = autoSlot[(size_t)ref];
            else if (to.kind == ParamAddr::ChOther && to.a >= 0 && to.a < (int)chSlot.size() && to.c >= kChFirst && to.c < kChFirst + kChCount)
                chSlot[(size_t)to.a][(size_t)(to.c - kChFirst)] = autoSlot[(size_t)ref];
        }
        clipOn.assign(P ? P->clips.size() : 0, 0);
        lastValue.assign(targets.size(), 0); hasValue.assign(targets.size(), 0);
        best.assign(targets.size(), -1); bestOrder.clear(); bestOrder.reserve(targets.size());
        if (old) remap(*old);
    }
    /** keeps held and queued notes across an edit; channels are matched by id */
    void remap(const Project& old) {
        auto to = [&](int ch) {
            if (P && ch >= 0 && ch < (int)old.channels.size())
                for (size_t i = 0; i < P->channels.size(); i++) if (P->channels[i].id == old.channels[(size_t)ch].id) return (int)i;
            return -1;
        };
        std::erase_if(sounding, [&](Sounding& s) { s.ch = to(s.ch); return s.ch < 0; });
        std::erase_if(echoes, [&](Echo& q) { q.n.ch = to(q.n.ch); return q.n.ch < 0; });
        std::erase_if(runs, [&](Run& r) { r.ch = to(r.ch); for (int k = 0; k < r.count; k++) r.held[k].ch = r.ch; return r.ch < 0; });
        std::erase_if(queue, [&](Pending& q) {
            if (q.e.type != Event::NoteOn && q.e.type != Event::NoteOff && q.e.type != Event::Slide) return true;
            q.e.channel = to(q.e.channel); return q.e.channel < 0; });
        std::make_heap(queue.begin(), queue.end(), Later {});
        if (playing && !startReq) resync = true;       // the engine builds a new mixer: send tempo and automation again
    }

    // ---- live update ----
    /** the pattern note that sounds since song tick `at`, if it still exists; end = where its clip cuts it */
    const SNote* locate(int ch, double at, float key, double& end) const {
        auto in = [&](const Pat& p, double local) -> const SNote* {
            local = std::fmod(local, p.len); if (local < 0) local += p.len; if (p.len - local < kEps) local = 0;
            auto it = std::lower_bound(p.notes.begin(), p.notes.end(), local - 1e-5, [](const SNote& n, double t) { return n.t < t; });
            for (; it != p.notes.end() && it->t < local + 1e-5; ++it) if (it->ch == ch && it->key == key) return &*it;
            return nullptr;
        };
        end = INFINITY;
        if (mode != Mode::Song) return pattern >= 0 && pattern < (int)pats.size() ? in(pats[(size_t)pattern], at) : nullptr;
        for (const int i : patClips) {
            const PClip& c = P->clips[(size_t)i];
            if (at < c.t - kEps || at >= c.t + c.d) continue;
            if (const SNote* n = in(pats[(size_t)c.ref], at - c.t + c.off)) { end = c.t + c.d; return n; }
        }
        return nullptr;
    }
    /** swaps in data compiled elsewhere; no allocation. Everything that still exists goes on as it was */
    void adopt(Impl& n, const std::vector<int>& channelTo, const std::vector<int>& clipFrom, const std::vector<int>& clipTo, bool resend) {
        auto map = [](const std::vector<int>& m, int i) { return i >= 0 && i < (int)m.size() ? m[(size_t)i] : -1; };
        if (!resend && n.lastValue.size() == lastValue.size()) { std::copy(lastValue.begin(), lastValue.end(), n.lastValue.begin()); std::copy(hasValue.begin(), hasValue.end(), n.hasValue.begin()); }
        for (size_t k = 0; k < n.clipOn.size(); k++) { const int o = map(clipFrom, (int)k); n.clipOn[k] = o >= 0 && o < (int)clipOn.size() ? clipOn[(size_t)o] : 0; }
        P.swap(n.P); pats.swap(n.pats); patClips.swap(n.patClips); autoClips.swap(n.autoClips); audioClips.swap(n.audioClips); autoSlot.swap(n.autoSlot);
        chSlot.swap(n.chSlot); swingSlot = n.swingSlot; clipOn.swap(n.clipOn); lastValue.swap(n.lastValue); hasValue.swap(n.hasValue); best.swap(n.best); bestOrder.swap(n.bestOrder);
        if (!playing) setBpm(P->tempo);
        std::erase_if(echoes, [&](Echo& q) { double end; q.n.ch = map(channelTo, q.n.ch); return q.n.ch < 0 || !locate(q.n.ch, q.n.at, q.n.okey, end); });
        std::erase_if(runs, [&](Run& r) {
            const int ch = map(channelTo, r.ch); int keep = 0;
            for (int k = 0; ch >= 0 && k < r.count; k++) { double end; if (locate(ch, r.held[k].at, r.held[k].okey, end)) { r.held[keep] = r.held[k]; r.held[keep++].ch = ch; } }
            r.ch = ch; r.count = keep; return keep == 0;
        });
        std::erase_if(sounding, [&](Sounding& x) { x.ch = map(channelTo, x.ch); return x.ch < 0; });   // the channel and its voices are gone
        for (auto& x : sounding) {
            double end; const SNote* note = locate(x.ch, x.src.at, x.src.key, end);
            const double d = note && x.src.direct ? std::min(note->d, end - x.src.at) : x.src.d;
            const int64_t shift = std::llround((d - x.src.d) * fpt); x.src.d = d;
            if (note && !shift) continue;
            for (auto& q : queue) if (q.e.type == Event::NoteOff && q.e.note.id == x.id) q.frame = note ? std::max(now, q.frame + shift) : now;
        }
        std::erase_if(queue, [&](Pending& q) {
            switch (q.e.type) {
                case Event::NoteOn: case Event::Slide: case Event::NoteOff: {
                    q.e.channel = map(channelTo, q.e.channel); if (q.e.channel < 0) return true;
                    if (q.e.type != Event::NoteOn) return false;
                    double end; const SNote* note = locate(q.e.channel, q.src.at, q.src.key, end); if (!note) return true;
                    if (q.src.direct) { q.src.d = std::min(note->d, end - q.src.at); q.seconds = std::max(.012, q.src.d * fpt / sr); }
                    return false;
                }
                case Event::ClipStart: case Event::ClipStop: q.e.clip = map(clipTo, q.e.clip); return q.e.clip < 0;
                case Event::Param: case Event::Tempo: return resend;
                default: return false;
            }
        });
        std::make_heap(queue.begin(), queue.end(), Later {});
        // clips that stay but are not heard any more (track muted)
        for (size_t k = 0; k < clipOn.size(); k++) if (clipOn[k] && std::find(audioClips.begin(), audioClips.end(), (int)k) == audioClips.end()) {
            clipOn[k] = 0; Event e = make(Event::ClipStop); e.clip = (int)k; push((double)now, PrioClipStop, e);
        }
        if (resend && playing && !startReq) resync = true;
        // an audio clip that is new or was edited and covers the playhead starts now, not with the next quantum
        if (!playing || startReq || ended || mode != Mode::Song) return;
        const double pos = position();
        for (const int i : audioClips) {
            const PClip& c = P->clips[(size_t)i]; const double from = std::max(pos, c.t);
            if (clipOn[(size_t)i] || from >= qb - kEps || c.t + c.d <= from) continue;
            clipOn[(size_t)i] = 1;
            Event e = make(Event::ClipStart); e.clip = i; e.clipTick = from; e.secPerTick = fpt / sr;
            push(std::max((double)now, qt + (from - qa) * fpt), PrioClipStart, e);
        }
    }

    // ---- queue ----
    bool push(double frame, Prio prio, const Event& e, double seconds = 0, const Src& src = {}) {
        if (queue.size() >= kMaxPending) return false;
        queue.push_back({ (int64_t)std::llround(frame), seq++, prio, seconds, e, src });
        std::push_heap(queue.begin(), queue.end(), Later {});
        return true;
    }
    void emit(Event e, int64_t frame, int64_t base, std::vector<Event>& out) { e.offset = (int)std::max<int64_t>(0, frame - base); out.push_back(e); }
    void noteOff(const Sounding& s, int64_t frame, int64_t base, std::vector<Event>& out) {
        Event e = make(Event::NoteOff); e.channel = s.ch; e.note.id = s.id; emit(e, frame, base, out);
    }
    /** move everything before `until` to out */
    void drain(int64_t until, int64_t base, std::vector<Event>& out) {
        while (!queue.empty() && queue.front().frame < until) {
            std::pop_heap(queue.begin(), queue.end(), Later {});
            Pending q = queue.back(); queue.pop_back();
            if (q.e.type == Event::NoteOn) {
                if (sounding.size() >= kMaxSounding || queue.size() >= kMaxPending) continue;
                q.e.note.id = nextId++;                  // assigned in output order, so ids increase with time
                sounding.push_back({ q.e.note.id, q.e.channel, q.src });
                Event off = make(Event::NoteOff); off.channel = q.e.channel; off.note.id = q.e.note.id;
                push((double)(q.frame + std::max<int64_t>(1, std::llround(q.seconds * sr))), PrioOff, off);
            } else if (q.e.type == Event::NoteOff) {
                const auto it = std::find_if(sounding.begin(), sounding.end(), [&](const Sounding& s) { return s.id == q.e.note.id; });
                if (it == sounding.end()) continue;     // already released by a loop wrap
                *it = sounding.back(); sounding.pop_back();
            } else if (q.e.type == Event::Transport) {
                // a wrap releases everything that sounds at that frame
                if (q.seconds != 0) { for (const auto& s : sounding) noteOff(s, q.frame, base, out); sounding.clear(); }
            }
            emit(q.e, q.frame, base, out);
        }
    }

    // ---- automation ----
    void apply(int autoIndex, double local) { apply(autoIndex, local, qt); }
    void apply(int autoIndex, double local, double frame) {
        const PAuto& a = P->autos[(size_t)autoIndex];
        const double v = paramValue(a, local);
        const auto slot = (size_t)autoSlot[(size_t)autoIndex];
        if (hasValue[slot] && lastValue[slot] == v) return;
        hasValue[slot] = 1; lastValue[slot] = v;
        const bool tempo = a.addr.kind == ParamAddr::Tempo;
        if (tempo) setBpm(v);
        Event e = make(tempo ? Event::Tempo : Event::Param); e.autoIndex = autoIndex; e.value = (float)v;
        push(frame, tempo ? PrioTempo : PrioParam, e);
    }
    /** curves that are only heard (no influence on the tempo map or on which notes play) follow tick by tick between the grid points */
    void follow(double a, double b) {
        for (double k = std::floor(a + kEps) + 1; k < b + kEps; k += 1)
            for (const int i : autoClips) {
                const PClip& c = P->clips[(size_t)i]; const PAuto& curve = P->autos[(size_t)c.ref]; const auto kind = curve.addr.kind;
                if (!curve.fine || kind == ParamAddr::Tempo || kind == ParamAddr::Swing || kind == ParamAddr::ChOther) continue;
                // up to and including the clip's end, so that a ride arrives where it was let go; the grid point b belongs to the next quantum
                if (k > c.t + kEps && k <= c.t + c.d + kEps && (k < b - kEps || std::abs(k - (c.t + c.d)) < kEps)) apply(c.ref, k - c.t + c.off, qt + (k - a) * fpt);
            }
    }
    void setBpm(double v) { bpm = v; fpt = 60 / (v * kPPQ) * sr; }
    void sendTempo() { Event e = make(Event::Tempo); e.autoIndex = -1; e.value = (float)bpm; push(qt, PrioTempo, e); }
    /** automation state at a position we jump to */
    void chase(double tick) {
        if (mode != Mode::Song) return;
        bestOrder.clear();
        std::fill(best.begin(), best.end(), -1);
        for (const int i : autoClips) {
            const PClip& c = P->clips[(size_t)i];
            if (c.t > tick) continue;
            const int slot = autoSlot[(size_t)c.ref];
            if (best[(size_t)slot] < 0) { bestOrder.push_back(slot); best[(size_t)slot] = i; }
            else if (P->clips[(size_t)best[(size_t)slot]].t < c.t) best[(size_t)slot] = i;
        }
        for (const int slot : bestOrder) {
            const PClip& c = P->clips[(size_t)best[(size_t)slot]];
            apply(c.ref, std::min(tick, c.t + c.d) - c.t + c.off);
        }
    }

    // ---- transport ----
    void range(double& lo, double& hi) const {
        lo = 0;
        if (rb - ra >= kMinSpan) { lo = ra; hi = rb; return; }
        if (mode == Mode::Pattern) { hi = pattern >= 0 && pattern < (int)pats.size() ? pats[(size_t)pattern].len : 384; return; }
        // the loop region only matters while looping; a render plays the whole song
        if (loop && P && P->loopOn && P->loopB - P->loopA >= kMinSpan) { lo = P->loopA; hi = P->loopB; return; }
        hi = P ? P->songLen() : 0;
    }
    void stopClips() {
        for (size_t i = 0; i < clipOn.size(); i++) if (clipOn[i]) {
            clipOn[i] = 0;
            Event e = make(Event::ClipStop); e.clip = (int)i; push(qt, PrioClipStop, e);
        }
    }
    void transport(double tick, bool wrap) {
        Event e = make(Event::Transport); e.playing = true; e.tick = tick;
        push(qt, wrap ? PrioOff : PrioTransport, e, wrap ? 1 : 0);
    }

    // ---- settings that automation can override ----
    bool automated(int slot) const { return mode == Mode::Song && slot >= 0 && hasValue[(size_t)slot]; }
    Knobs knobs(int ch) const {
        const PChannel& c = P->channels[(size_t)ch];
        Knobs k { c.arpMode, c.arpRate, c.arpOct, c.arpGate, c.echoN, c.echoTime, c.echoFb, c.echoPitch };
        const auto& slot = chSlot[(size_t)ch];
        auto get = [&](int j, auto& x) {
            if (!automated(slot[(size_t)j])) return;
            const double v = lastValue[(size_t)slot[(size_t)j]];
            if constexpr (std::is_same_v<std::remove_reference_t<decltype(x)>, int>) x = (int)std::lround(v); else x = (float)v;
        };
        get(0, k.mode); get(1, k.rate); get(2, k.oct); get(3, k.gate); get(4, k.echoN); get(5, k.time); get(6, k.fb); get(7, k.pitch);
        return k;
    }

    // ---- notes ----
    void fire(const SNote& n, double frame, double d, double at, bool isEcho) {
        const Knobs k = knobs(n.ch);
        const double spt = fpt / sr;
        const float key = n.slide ? n.key + n.fine / 100 : n.key;
        if (n.slide) {
            Event e = make(Event::Slide); e.channel = n.ch; e.note.key = key; e.seconds = std::max(.012, d * spt); push(frame, PrioNote, e); return;
        }
        if (key >= 0 && key <= 127) {
            Event e = make(Event::NoteOn); e.channel = n.ch; e.note = { 0, key, n.vel, n.pan, n.fine };
            push(frame, PrioNote, e, std::max(.012, d * spt), { n.at, d, n.okey, !isEcho && k.mode == 0 && n.d >= 0 });   // d < 0: rest of an arpeggio
        }
        if (isEcho || k.echoN <= 0) return;
        float v = n.vel;
        for (int i = 1; i <= k.echoN; i++) {
            v *= k.fb;
            if (v < .02f || echoes.size() >= kMaxEchoes) break;
            SNote m = n; m.vel = v; m.key = n.key + (float)(i * k.pitch);
            echoes.push_back({ at + i * (double)k.time, 0, d, m, true });
        }
    }
    /** notes of a pattern that start in its local window la..lb; shift = song tick of local 0, max = clip end */
    void take(const Pat& p, double la, double lb, double shift, double max) {
        const double len = p.len, w = std::floor(la / len);
        double x = la - w * len, y = x + lb - la, base = shift + w * len;
        for (;;) {
            auto it = std::lower_bound(p.notes.begin(), p.notes.end(), x - kEps, [](const SNote& n, double t) { return n.t < t; });
            for (; it != p.notes.end() && it->t < std::min(y - kEps, len); ++it) {
                if (hits.size() >= kMaxHits) return;
                const double at = base + it->t;
                hits.push_back({ *it, at, std::min(it->d, max - at), false });
                hits.back().n.at = at; hits.back().n.okey = it->key;
            }
            if (y <= len + kEps) return;
            x = 0; y -= len; base += len;
        }
    }
    double swing(double tick) const {
        if (std::abs(std::fmod(tick, 2.0 * kStep) - kStep) >= 1) return 0;
        return automated(swingSlot) ? lastValue[(size_t)swingSlot] * kStep * .5 : P->swing * kStep * .5;
    }

    /** key number k of the arpeggio over the held notes (sorted by key) and their octaves */
    static SNote arpNote(const SNote* held, int count, int k) { SNote n = held[k % count]; n.key += (float)(12 * (k / count)); n.slide = false; return n; }
    /** appends what step i of the pattern note at `at` plays */
    void arpStep(const SNote* held, int count, const Knobs& k, double at, int i, double when, double sw, double len) {
        const int n = count * k.oct, cycle = k.mode == 3 && n > 2 ? 2 * n - 2 : n;
        auto add = [&](int j) { if (echoes.size() < kMaxEchoes) echoes.push_back({ when, sw, len, arpNote(held, count, j), false }); };
        if (k.mode == 5) { for (int j = 0; j < n; j++) add(j); return; }
        if (k.mode == 4) { add(std::min(n - 1, (int)std::floor(rnd(at * 31 + i) * n))); return; }
        const int j = i % cycle;
        add(k.mode == 2 ? n - 1 - j : j < n ? j : 2 * n - 2 - j);
    }
    /** adds the steps of running arpeggios that fall before `end` (ticks played) */
    void runSteps(double end) {
        std::erase_if(runs, [&](Run& r) {
            while (r.off < r.d - .5 && r.start + r.off < end - kEps) {
                const Knobs k = knobs(r.ch);
                const double when = r.start + r.off, rest = r.d - r.off;
                if (k.mode == 0) {                      // switched off: the chord holds for the rest of the note
                    for (int j = 0; j < r.count && echoes.size() < kMaxEchoes; j++) { SNote m = r.held[j]; m.d = -1; echoes.push_back({ when, 0, rest, m, false }); }
                    return true;
                }
                const double rate = kArpTicks[k.rate];
                arpStep(r.held, r.count, k, r.at, r.i, when, swing(r.at + r.off), std::min(rate, rest) * k.gate);
                r.off += rate; r.i++;
            }
            return !(r.off < r.d - .5);
        });
    }
    void arpeggiate(size_t first, double a) {
        const int ch = hits[first].n.ch;
        const double at = hits[first].at;
        double d = 0;
        arp.clear();
        for (size_t i = first; i < hits.size(); i++) {
            Hit& h = hits[i];
            if (h.done || h.n.ch != hits[first].n.ch || h.at != at || h.n.slide || h.d <= 1) continue;
            h.done = true; d = std::max(d, h.d);
            if (arp.size() < kMaxArpNotes / 4) {       // insertion sort: stable and allocation free
                size_t k = arp.size();
                arp.push_back(h.n);
                for (; k > 0 && arp[k - 1].key > h.n.key; k--) arp[k] = arp[k - 1];
                arp[k] = h.n;
            }
        }
        const int held = (int)arp.size();
        const auto& slot = chSlot[(size_t)ch];
        if (mode == Mode::Song && std::any_of(slot.begin(), slot.begin() + 4, [](int x) { return x >= 0; }) && runs.size() < kMaxRuns) {
            runs.push_back({ at, abs + at - a, d, 0, 0, ch, std::min(held, (int)kRunNotes), {} });
            std::copy_n(arp.begin(), runs.back().count, runs.back().held);
            return;
        }
        const Knobs k = knobs(ch);
        const int rate = kArpTicks[k.rate];
        for (int i = 0; i * (double)rate < d - .5 && echoes.size() < kMaxEchoes; i++)
            arpStep(arp.data(), held, k, at, i, abs + at - a + i * (double)rate, swing(at + i * (double)rate), std::min((double)rate, d - i * (double)rate) * k.gate);
    }

    // ---- one quantum ----
    void quantum(double a, double b) {
        const bool song = mode == Mode::Song;
        if (song) for (const int i : autoClips) {
            const PClip& c = P->clips[(size_t)i];
            if (c.t < b && c.t + c.d > a) apply(c.ref, a - c.t + c.off);
        }
        auto T = [&](double tick) { return qt + (tick - a) * fpt; };
        if (song) follow(a, b);
        hits.clear();
        if (song) {
            for (const int i : patClips) {
                const PClip& c = P->clips[(size_t)i];
                if (!(c.t < b && c.t + c.d > a)) continue;
                const double x = std::max(a, c.t), y = std::min(b, c.t + c.d);
                take(pats[(size_t)c.ref], x - c.t + c.off, y - c.t + c.off, c.t - c.off, c.t + c.d);
            }
        } else if (pattern >= 0 && pattern < (int)pats.size()) take(pats[(size_t)pattern], a, b, 0, INFINITY);

        // arpeggios go last, as in the web version
        for (auto& h : hits) {
            if (knobs(h.n.ch).mode > 0 && !h.n.slide && h.d > 1) continue;
            fire(h.n, T(h.at + swing(h.at)), h.d, abs + h.at - a, false);
            h.done = true;
        }
        for (size_t i = 0; i < hits.size(); i++) if (!hits[i].done) arpeggiate(i, a);

        // queued arp/echo notes of this quantum; echoes appended meanwhile are later than this window
        const double end = abs + b - a;
        runSteps(end);
        const size_t count = echoes.size();
        for (size_t i = 0; i < count; i++) {
            const Echo q = echoes[i];
            if (q.at < end - kEps) fire(q.n, qt + (q.at - abs + q.sw) * fpt, q.d, q.at, q.isEcho);
        }
        size_t keep = 0;
        for (size_t i = 0; i < echoes.size(); i++) if (i >= count || !(echoes[i].at < end - kEps)) echoes[keep++] = echoes[i];
        echoes.resize(keep);

        if (!song) { stopClips(); return; }
        for (const int i : audioClips) {
            const PClip& c = P->clips[(size_t)i];
            if (!(c.t < b && c.t + c.d > a)) { clipOn[(size_t)i] = 0; continue; }   // ran out: the clip ends by itself
            if (clipOn[(size_t)i]) continue;
            clipOn[(size_t)i] = 1;
            const double p = std::max(a, c.t);
            Event e = make(Event::ClipStart); e.clip = i; e.clipTick = p; e.secPerTick = fpt / sr;
            push(T(p), PrioClipStart, e);
        }
    }

    /** advances to the next quantum; false at the end of the song */
    bool step() {
        double lo, hi;
        range(lo, hi);
        if (resync) { resync = false; setBpm(P->tempo); sendTempo(); std::fill(hasValue.begin(), hasValue.end(), 0); chase(qb); }
        double a = qb;
        if (a >= hi - kEps) {
            if (!loop || hi - lo <= kEps) return false;
            a = lo;
            stopClips(); transport(lo, true); chase(lo);
        }
        const double b = std::min(hi, (std::floor(a / Q + kEps) + 1) * Q);
        quantum(a, b);
        qa = a; qb = b; qEnd = qt + (b - a) * fpt;
        abs += b - a;
        return true;
    }

    void advance(int n, std::vector<Event>& out) {
        const int64_t base = now, limit = now + n;
        if (flushReq) {
            flushReq = false;
            for (const auto& s : sounding) noteOff(s, base, base, out);
            sounding.clear(); queue.clear(); echoes.clear(); runs.clear();
            qt = (double)base; stopClips(); drain(base + 1, base, out);
            if (!startReq) { Event e = make(Event::Transport); e.tick = stopTick; emit(e, base, base, out); }
        }
        if (startReq && P) {
            startReq = false; resync = false;
            qa = qb = startTick; qt = qEnd = (double)base; abs = 0;
            setBpm(P->tempo);
            std::fill(hasValue.begin(), hasValue.end(), 0);
            transport(startTick, false); sendTempo(); chase(startTick);
        }
        while (P && playing && !ended && !startReq) {
            const double at = qEnd;
            if (std::llround(at) >= limit) break;
            drain(std::llround(at), base, out);        // nothing later can precede these
            qt = at;
            if (!step()) { ended = true; break; }
        }
        drain(limit, base, out);
        now = limit;
    }

    double position() const {
        if (!playing) return stopTick;
        if (startReq) return startTick;
        if (ended) return qb;
        return clampv(qa + ((double)now - qt) / fpt, qa, qb);
    }
};

std::vector<int> matchClips(const Project& a, const Project& b) {
    std::vector<int> from(b.clips.size(), -1); std::vector<char> used(a.clips.size(), 0);
    auto heard = [](const PClip& c) { return c.type == PClip::Audio && !c.mute; };
    // the same audio from the same place into the same insert: the running voice can carry on
    auto sound = [](const PClip& x, const PClip& y) { return x.sample == y.sample && x.t == y.t && x.off == y.off && x.pitch == y.pitch && x.rate == y.rate && x.stretch == y.stretch && x.reverse == y.reverse && x.insert == y.insert; };
    // by identity first: length, fades, track and group of a clip may change while it plays
    std::unordered_map<int64_t, size_t> ids;
    for (size_t o = 0; o < a.clips.size(); o++) if (heard(a.clips[o]) && a.clips[o].uid) ids.emplace(a.clips[o].uid, o);
    for (size_t k = 0; k < b.clips.size(); k++) {
        const PClip& y = b.clips[k]; if (!heard(y) || !y.uid) continue;
        const auto i = ids.find(y.uid); if (i == ids.end() || used[i->second] || !sound(a.clips[i->second], y)) continue;
        from[k] = (int)i->second; used[i->second] = 1;
    }
    // then by content (a project loaded again has new ids): everything has to agree
    for (size_t k = 0; k < b.clips.size(); k++) {
        const PClip& y = b.clips[k]; if (!heard(y) || from[k] >= 0) continue;
        for (size_t o = 0; o < a.clips.size(); o++) {
            const PClip& x = a.clips[o];
            if (used[o] || !heard(x) || !sound(x, y) || x.d != y.d || x.fadeIn != y.fadeIn || x.fadeOut != y.fadeOut || x.fadeShape != y.fadeShape || x.track != y.track) continue;
            from[k] = (int)o; used[o] = 1; break;
        }
    }
    return from;
}

struct Sequencer::Update { Impl next; std::vector<int> channelTo, clipFrom, clipTo; bool resend = false; };
std::shared_ptr<Sequencer::Update> Sequencer::makeUpdate(const Project& prev, ProjectPtr next, bool resend) {
    auto u = std::make_shared<Update>(); u->resend = resend;
    u->clipFrom = matchClips(prev, *next); u->clipTo.assign(prev.clips.size(), -1);
    for (size_t k = 0; k < u->clipFrom.size(); k++) if (u->clipFrom[k] >= 0) u->clipTo[(size_t)u->clipFrom[k]] = (int)k;
    u->channelTo.assign(prev.channels.size(), -1);
    for (size_t o = 0; o < prev.channels.size(); o++) for (size_t k = 0; k < next->channels.size(); k++) if (next->channels[k].id == prev.channels[o].id) { u->channelTo[o] = (int)k; break; }
    u->next.compile(std::move(next));
    return u;
}
void Sequencer::apply(Update& u) { i->adopt(u.next, u.channelTo, u.clipFrom, u.clipTo, u.resend); }

Sequencer::Sequencer() : i(std::make_unique<Impl>()) {}
Sequencer::~Sequencer() = default;

void Sequencer::prepare(double sampleRate) {
    i->sr = sampleRate;
    i->playing = i->ended = i->startReq = i->flushReq = i->resync = false;
    i->queue.clear(); i->echoes.clear(); i->runs.clear(); i->sounding.clear();
    std::fill(i->clipOn.begin(), i->clipOn.end(), 0);
    i->now = 0; i->stopTick = 0;
    i->setBpm(i->P ? i->P->tempo : 130);
}
void Sequencer::setProject(ProjectPtr p) {
    i->compile(std::move(p));
    if (!i->playing) i->setBpm(i->P ? i->P->tempo : 130);
}
void Sequencer::setMode(Mode m, int patternIndex) { i->mode = m; i->pattern = patternIndex; }
void Sequencer::setLoop(bool on) { i->loop = on; if (on) i->ended = false; }
void Sequencer::setRange(double a, double b) { i->ra = a; i->rb = b; }
void Sequencer::play(double tick) {
    if (!i->P) return;
    if (i->playing) i->flushReq = true;                // a seek: release what sounds first
    i->playing = i->startReq = true; i->ended = false; i->startTick = std::max(0.0, tick);
}
void Sequencer::stop() {
    if (!i->playing) return;
    i->stopTick = i->position();
    i->playing = i->startReq = false; i->flushReq = true;
}
void Sequencer::advance(int n, std::vector<Event>& out) { if (n > 0) i->advance(n, out); }
bool Sequencer::playing() const { return i->playing; }
bool Sequencer::ended() const { return i->ended; }
double Sequencer::tick() const { return i->position(); }
double Sequencer::tempo() const { return i->bpm; }

double Sequencer::seconds(double a, double b) const {
    const Impl& s = *i;
    if (!s.P || b <= a) return 0;
    double bpm = s.P->tempo;
    auto isTempo = [&](const PClip& c) { return s.P->autos[(size_t)c.ref].addr.kind == ParamAddr::Tempo; };
    auto value = [&](const PClip& c, double local) { return paramValue(s.P->autos[(size_t)c.ref], local); };
    if (s.mode != Mode::Song) return (b - a) * 60 / (bpm * kPPQ);
    const PClip* last = nullptr;
    for (const int k : s.autoClips) { const PClip& c = s.P->clips[(size_t)k]; if (isTempo(c) && c.t <= a && (!last || last->t < c.t)) last = &c; }
    if (last) bpm = value(*last, std::min(a, last->t + last->d) - last->t + last->off);
    double sec = 0;
    for (double x = a; x < b - kEps;) {
        const double y = std::min(b, (std::floor(x / Q + kEps) + 1) * Q);
        for (const int k : s.autoClips) { const PClip& c = s.P->clips[(size_t)k]; if (isTempo(c) && c.t < y && c.t + c.d > x) bpm = value(c, x - c.t + c.off); }
        sec += (y - x) * 60 / (bpm * kPPQ);
        x = y;
    }
    return sec;
}
} // namespace tk
