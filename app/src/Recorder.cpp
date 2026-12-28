#include "Recorder.h"
#include "vst/Ui.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace ui {
namespace {
constexpr double kPre = .004, kHoldGap = .040;          // seconds: the old value ends this long before the first movement; a longer gap is a rest
constexpr int kWavHeader = 44;

void wavHeader(std::FILE* f, double sr, int channels, int64_t frames) {
    const uint32_t data = (uint32_t)std::min<int64_t>(frames * channels * 4, 0xffffff00LL);   // readers of a take go by the file length
    uint8_t h[kWavHeader]; auto u32 = [&](int at, uint32_t v) { for (int i = 0; i < 4; i++) h[at + i] = (uint8_t)(v >> (8 * i)); }; auto u16 = [&](int at, int v) { h[at] = (uint8_t)v; h[at + 1] = (uint8_t)(v >> 8); };
    std::memcpy(h, "RIFF", 4); u32(4, data + 36); std::memcpy(h + 8, "WAVEfmt ", 8); u32(16, 16); u16(20, 3); u16(22, channels); u32(24, (uint32_t)sr); u32(28, (uint32_t)(sr * channels * 4)); u16(32, channels * 4); u16(34, 32); std::memcpy(h + 36, "data", 4); u32(40, data);
    const auto at = std::ftell(f); std::fseek(f, 0, SEEK_SET); std::fwrite(h, 1, kWavHeader, f); std::fseek(f, std::max<long>(at, kWavHeader), SEEK_SET);
}
std::FILE* openFile(const juce::File& f, const char* mode) {
#if JUCE_WINDOWS
    return _wfopen(f.getFullPathName().toWideCharPointer(), juce::String(mode).toWideCharPointer());
#else
    return std::fopen(f.getFullPathName().toRawUTF8(), mode);
#endif
}
double at(const std::vector<std::pair<double, double>>& p, double x, bool inverse) {
    auto in = [&](const std::pair<double, double>& q) { return inverse ? q.second : q.first; }; auto out = [&](const std::pair<double, double>& q) { return inverse ? q.first : q.second; };
    if (p.size() < 2) return p.empty() ? 0 : out(p[0]);
    size_t i = (size_t)(std::upper_bound(p.begin(), p.end(), x, [&](double v, const auto& q) { return v < in(q); }) - p.begin());
    i = std::clamp<size_t>(i, 1, p.size() - 1); const auto &a = p[i - 1], &b = p[i];
    return in(b) - in(a) <= 0 ? out(a) : out(a) + (x - in(a)) * (out(b) - out(a)) / (in(b) - in(a));
}
/** keeps the points a polyline needs to stay within tol (vertical distance) */
void thin(const std::vector<std::pair<double, double>>& p, double tol, std::vector<char>& keep) {
    keep.assign(p.size(), 0); if (p.empty()) return; keep.front() = keep.back() = 1;
    std::vector<std::pair<size_t, size_t>> todo { { 0, p.size() - 1 } };
    while (!todo.empty()) {
        const auto [a, b] = todo.back(); todo.pop_back(); if (b - a < 2) continue; size_t worst = 0; double far = tol;
        const double dx = p[b].first - p[a].first;
        for (size_t i = a + 1; i < b; i++) { const double y = dx > 0 ? p[a].second + (p[i].first - p[a].first) / dx * (p[b].second - p[a].second) : p[a].second; const double d = std::abs(p[i].second - y); if (d > far) { far = d; worst = i; } }
        if (worst) { keep[worst] = 1; todo.push_back({ a, worst }); todo.push_back({ worst, b }); }
    }
}
tk::PClip newClip(tk::PClip::Type type, int track, double t, double d) {
    tk::PClip c {}; c.type = type; c.track = track; c.ref = -1; c.t = t; c.d = d; c.gain = 1; c.rate = 1; c.uid = tk::newUid(); return c;
}
int newTrack(tk::Project& p, double t, double d, const char* name) {
    const int i = tk::ops::freeTrack(p, t, d); tk::ops::growTracks(p, i + 1);
    if (std::none_of(p.clips.begin(), p.clips.end(), [&](const tk::PClip& c) { return c.track == i; })) p.tracks[(size_t)i].name = name;
    return i;
}
/** the master without its effects, for renders that must not go through it twice */
void neutralMaster(tk::Project& p) {
    const auto e = tk::Project::empty(); if (!p.inserts.empty() && !e->inserts.empty()) p.inserts[0] = e->inserts[0];
    std::erase_if(p.clips, [&](const tk::PClip& c) { return c.type == tk::PClip::Auto && c.ref >= 0 && c.ref < (int)p.autos.size() && p.autos[(size_t)c.ref].target.rfind("mx/0/", 0) == 0; });
}
}

/* ====================================================== from a take to the project ====================================================== */
namespace rec {
double Pass::tick(double f) const { return at(pts, f, false); }
double Pass::frame(double t) const { return at(pts, t, true); }

std::vector<Pass> passes(const Take& take) {
    std::vector<Pass> out; Pass p; bool open = false, played = false; const auto& h = take.h; const bool loop = h.loopB > h.loopA;
    double slope = h.tempo * tk::kPPQ / 60 / h.sr;                     // ticks per frame
    auto start = [&](double f, double t) { p = {}; p.pts = { { f, t } }; open = true; };
    auto close = [&](double f, double t) {
        if (!open) return; open = false; if (f > p.pts.back().first + 1e-6) p.pts.push_back({ f, std::max(t, p.pts.back().second) });
        p.f0 = p.pts.front().first; p.t0 = p.pts.front().second; p.f1 = p.pts.back().first; p.t1 = p.pts.back().second; if (p.f1 - p.f0 > 1) out.push_back(p);
    };
    auto carry = [&](double f) { double t = p.pts.back().second + (f - p.pts.back().first) * slope; if (loop && p.pts.back().second <= h.loopB) t = std::min(t, h.loopB); return t; };
    for (const auto& a : take.anchors) {
        if (!a.playing) { if (open) close(a.frame, carry(a.frame)); continue; }
        if (!open) {
            double f = a.frame, t = a.tick;
            // the block in which the transport started may have been reported as standing: go back to the start position
            if (!played && t > h.startTick && (t - h.startTick) / slope < .1 * h.sr) { f -= (t - h.startTick) / slope; t = h.startTick; }
            start(f, t); played = true; continue;
        }
        const auto last = p.pts.back(); const double df = a.frame - last.first, dt = a.tick - last.second;
        if (dt < -1e-6 && loop && last.second <= h.loopB + 1e-6 && a.tick >= h.loopA - 1e-6) {
            const double w = std::min(a.frame, last.first + std::max(0.0, h.loopB - last.second) / slope);
            close(w, h.loopB); start(w, h.loopA); if (a.frame > w + .5) p.pts.push_back({ a.frame, a.tick });
        } else if (dt < -1e-6 || dt > df * slope * 1.5 + 24) { close(a.frame, carry(a.frame)); start(a.frame, a.tick); }
        else if (df > 0) { p.pts.push_back({ a.frame, a.tick }); if (dt > 0) slope = dt / df; }
    }
    if (open) { const double f = std::max(take.end, p.pts.back().first); close(f, carry(f)); }
    return out;
}

tk::PSong grid(const std::vector<std::pair<double, double>>& pts, double sr, double startTick, double bar, int beats) {
    tk::PSong g; g.beatsPerBar = std::max(1, beats); g.gridSure = 1; if (pts.size() < 2) return g;
    const double bars = std::ceil(startTick / bar - 1e-6) * bar - startTick, u = std::max(0.0, bars);   // ticks to the first bar line
    const auto &a = pts.front(), &b = pts.back(); const double slope = (b.second - a.second) / std::max(1.0, b.first - a.first);
    g.bpm = slope * sr * 60 / tk::kPPQ;
    const bool straight = std::all_of(pts.begin(), pts.end(), [&](const auto& q) { return std::abs(q.second - a.second - (q.first - a.first) * slope) < .02; });
    if (straight) g.first = u / slope / sr;
    else {
        std::vector<char> keep; thin(pts, .02, keep);
        for (size_t i = 0; i < pts.size(); i++) if (keep[i]) { const tk::PWarp w { pts[i].first / sr, (pts[i].second - u) / tk::kPPQ }; if (g.marks.empty() || (w.sec > g.marks.back().sec + 1e-6 && w.beat > g.marks.back().beat + 1e-6)) g.marks.push_back(w); }
        g.first = at(pts, u, true) / sr;
    }
    return g;
}

void cutAutomation(tk::Project& p, const std::string& target, double a, double b) {
    std::set<int64_t> gone; const size_t n = p.clips.size();
    for (size_t i = 0; i < n; i++) {
        const tk::PClip c = p.clips[i];
        if (c.type != tk::PClip::Auto || c.mute || c.ref < 0 || c.ref >= (int)p.autos.size() || p.autos[(size_t)c.ref].target != target || c.t >= b - 1e-6 || c.t + c.d <= a + 1e-6) continue;
        if (c.t + c.d > b + 1e-6) { auto r = c; r.t = b; r.off = c.off + b - c.t; r.d = c.t + c.d - b; r.uid = tk::newUid(); p.clips.push_back(r); }
        if (c.t < a - 1e-6) p.clips[i].d = a - c.t; else gone.insert(c.uid);
    }
    std::erase_if(p.clips, [&](const tk::PClip& c) { return gone.count(c.uid) > 0; });
}

namespace {
struct Note { size_t pass; double t, d; float key, vel; };
/** notes as song (or pattern) ticks, before quantising */
std::vector<Note> place(const Take& take, const std::vector<Pass>& ps) {
    std::vector<Note> out; const auto& h = take.h; const bool punch = h.punchB > h.punchA;
    for (const auto& n : take.notes) {
        size_t k = 0; while (k + 1 < ps.size() && n.on >= ps[k + 1].f0) k++;
        double on = n.on; if (on < ps[k].f0) { if (ps[k].tick(on) < ps[k].t0 - tk::kStep) continue; on = ps[k].f0; }   // a little early: on the first beat
        if (on > ps[k].f1) continue;
        const double t = ps[k].tick(on), end = n.off >= ps[k].f1 ? ps[k].t1 : ps[k].tick(n.off);
        if (punch && (t < h.punchA - 6 || t >= h.punchB)) continue;
        out.push_back({ k, t, std::max(6.0, end - t), n.key, n.vel });
    }
    return out;
}
tk::PNote pnote(double t, double d, float key, float vel) { tk::PNote n {}; n.t = t; n.d = d; n.key = key; n.vel = vel; n.uid = tk::newUid(); return n; }
double snapTo(double t, double q) { return q > 0 ? std::round(t / q) * q : t; }
void sortNotes(std::vector<tk::PNote>& v) { std::stable_sort(v.begin(), v.end(), [](const tk::PNote& a, const tk::PNote& b) { return a.t < b.t; }); }

struct Audio { std::shared_ptr<tk::Sample> sample; tk::PSong song; std::vector<tk::PClip> clips; size_t heard = 0; };
Audio audio(const Take& take, const std::vector<Pass>& ps) {
    Audio out; const auto& h = take.h; if (h.channels <= 0 || !take.wav.existsAsFile()) return out;
    const int64_t n = (take.wav.getSize() - kWavHeader) / (4 * h.channels); const double L = h.latency; const bool punch = h.punchB > h.punchA;
    struct Region { size_t pass; int64_t a, b; }; std::vector<Region> regions;
    for (size_t k = 0; k < ps.size(); k++) {
        const double a = punch ? std::max(ps[k].t0, h.punchA) : ps[k].t0, b = punch ? std::min(ps[k].t1, h.punchB) : ps[k].t1; if (b <= a) continue;
        const int64_t ia = std::clamp<int64_t>(std::llround(ps[k].frame(a) + L), 0, n), ib = std::clamp<int64_t>(std::llround(ps[k].frame(b) + L), 0, n);
        if (ib - ia >= 64) regions.push_back({ k, ia, ib });
    }
    if (regions.empty()) return out;
    const int64_t i0 = regions.front().a, limit = i0 + INT32_MAX / 2;          // a sample counts in int: beyond six hours the end is left off
    std::erase_if(regions, [&](const Region& r) { return r.a >= limit; }); regions.back().b = std::min(regions.back().b, limit); const int64_t i1 = regions.back().b;
    auto s = std::make_shared<tk::Sample>(); s->id = tk::ops::freshId("s"); s->sampleRate = h.sr; s->name = utf8("Aufnahme " + juce::Time::getCurrentTime().formatted("%H-%M-%S"));
    s->ch[0].resize((size_t)(i1 - i0)); if (h.channels > 1) s->ch[1].resize((size_t)(i1 - i0));
    {
        juce::FileInputStream in(take.wav); if (!in.openedOk() || !in.setPosition(kWavHeader + i0 * 4 * h.channels)) return out;
        std::vector<float> block((size_t)(4096 * h.channels));
        for (int64_t i = 0; i < i1 - i0;) {
            const int m = (int)std::min<int64_t>(4096, i1 - i0 - i); if (in.read(block.data(), m * 4 * h.channels) != m * 4 * h.channels) return out;
            for (int k = 0; k < m; k++) for (int c = 0; c < h.channels; c++) s->ch[c][(size_t)(i + k)] = block[(size_t)(k * h.channels + c)];
            i += m;
        }
    }
    // ticks played since the first sample, over all passes: the file runs on while the song loops
    std::vector<std::pair<double, double>> u; const size_t k0 = regions.front().pass, k1 = regions.back().pass; double acc = 0;
    const double songStart = ps[k0].tick((double)i0 - L);
    for (size_t k = k0; k <= k1; k++) {
        const double a = k == k0 ? (double)i0 : ps[k].f0 + L, b = k == k1 ? (double)i1 : ps[k + 1].f0 + L, base = ps[k].tick(a - L);
        auto add = [&](double i, double t) { const std::pair<double, double> q { i - (double)i0, acc + t - base }; if (u.empty() || (q.first > u.back().first + 1e-6 && q.second > u.back().second)) u.push_back(q); };
        add(a, base); for (const auto& q : ps[k].pts) if (q.first + L > a && q.first + L < b) add(q.first + L, q.second); add(b, ps[k].tick(b - L));
        acc += ps[k].tick(b - L) - base;
    }
    double longest = 0;
    for (const auto& r : regions) {
        const double t = ps[r.pass].tick((double)r.a - L), e = ps[r.pass].tick((double)r.b - L);
        auto c = newClip(tk::PClip::Audio, 0, t, e - t); c.sample = s->id; c.off = at(u, (double)(r.a - i0), false); c.warp = true; c.insert = h.insert; out.clips.push_back(c); longest = std::max(longest, c.d);
    }
    for (size_t k = 0; k < out.clips.size(); k++) if (out.clips[k].d >= .5 * longest) out.heard = k;   // the last pass, unless it was only just begun
    out.song = grid(u, h.sr, songStart, h.bar, 4); out.sample = std::move(s); return out;
}
}

juce::String commit(Session& s, const Take& take) {
    const auto ps = passes(take); if (ps.empty()) return {};
    const auto& h = take.h; auto a = audio(take, ps); const auto notes = place(take, ps);
    bool silent = true; if (a.sample) for (int c = 0; c < 2 && silent; c++) for (const float v : a.sample->ch[c]) if (std::abs(v) > 1e-4f) { silent = false; break; }
    if (silent && (!notes.empty() || !take.rides.empty())) a = {};     // an open but unused input leaves no empty clip behind
    if (!a.sample && notes.empty() && take.rides.empty()) return {};
    int takes = 0, curves = 0; std::set<std::string> ridden;
    s.edit("Aufnahme", Playlist | Notes | Patterns | Autos | Samples | Params, [&](tk::Project& p) {
        if (a.sample) {
            const auto id = tk::ops::addSample(p, a.sample); a.song.beatsPerBar = p.sigN; tk::ops::setSong(p, id, a.song);
            double from = 1e18, to = 0; for (auto& c : a.clips) { c.sample = id; from = std::min(from, c.t); to = std::max(to, c.t + c.d); }
            const int track = newTrack(p, from, to - from, "Aufnahme"); const auto group = a.clips.size() > 1 ? tk::ops::freshId("g") : std::string();
            auto add = [&](size_t k) { auto c = a.clips[k]; c.track = track; c.group = group; c.mute = k != a.heard; p.clips.push_back(c); };
            for (size_t k = 0; k < a.clips.size(); k++) if (k != a.heard) add(k);
            add(a.heard); takes = (int)a.clips.size();                  // last: drawn on top
        }
        int ch = -1; for (size_t i = 0; i < p.channels.size(); i++) if (p.channels[i].id == h.channel) ch = (int)i;
        if (ch >= 0 && !notes.empty()) {
            if (!h.song) {
                for (auto& pat : p.patterns) if (pat.id == h.pattern) {
                    pat.notes.resize(p.channels.size()); auto& v = pat.notes[(size_t)ch]; const double len = h.loopB;
                    if (h.replace) std::erase_if(v, [&](const tk::PNote& n) { return std::any_of(ps.begin(), ps.end(), [&](const Pass& q) { return n.t >= q.t0 - 1e-6 && n.t < q.t1; }); });
                    for (const auto& n : notes) { double t = snapTo(n.t, h.quantize); if (len > 0 && t >= len - 1e-6) t -= len; v.push_back(pnote(std::max(0.0, t), n.d, n.key, n.vel)); }
                    sortNotes(v);
                }
            } else {
                double lo = 1e18, hi = 0; for (const auto& n : notes) { const double t = snapTo(n.t, h.quantize); lo = std::min(lo, t); hi = std::max(hi, t + n.d); }
                double base = std::floor(lo / h.bar + 1e-9) * h.bar, end = std::max(base + h.bar, std::ceil(hi / h.bar - 1e-9) * h.bar);
                if (h.loopB > h.loopA && lo >= h.loopA - 1e-6 && lo < h.loopB) { base = h.loopA; end = h.loopB; }
                const int i = tk::ops::addPattern(p, ""); auto& pat = p.patterns[(size_t)i]; pat.len = end - base; pat.notes.resize(p.channels.size());
                for (const auto& n : notes) { double t = snapTo(n.t, h.quantize) - base; if (t >= pat.len - 1e-6) t -= pat.len; pat.notes[(size_t)ch].push_back(pnote(std::max(0.0, t), n.d, n.key, n.vel)); }
                sortNotes(pat.notes[(size_t)ch]);
                auto c = newClip(tk::PClip::Pattern, newTrack(p, base, end - base, "Aufnahme"), base, end - base); c.ref = i; p.clips.push_back(c);
            }
        }
        // one automation clip per parameter and pass; it replaces what was there for its time
        std::map<std::string, std::map<size_t, std::vector<const RideEvent*>>> rides;
        for (const auto& r : take.rides) { size_t k = 0; while (k + 1 < ps.size() && r.frame >= ps[k + 1].f0) k++; rides[r.path][k].push_back(&r); }
        for (const auto& [path, byPass] : rides) {
            const auto addr = p.resolve(path); if (addr.kind == tk::ParamAddr::None) continue;
            const bool step = !addr.def.options.empty() || (addr.def.step > 0 && addr.def.step >= (addr.def.max - addr.def.min) * .5f);
            struct Curve { double a, b; std::vector<tk::PAutoPoint> pts; }; std::vector<Curve> made;
            for (const auto& [k, ev] : byPass) {
                const Pass& q = ps[k]; auto tickOf = [&](double f) { return q.tick(std::clamp(f, q.f0, q.f1)); };
                std::vector<std::pair<double, double>> line; std::vector<char> hold;   // (tick, value); hold: the value rests until the next point
                auto add = [&](double t, double v) { if (!line.empty() && t <= line.back().first + 1e-6) line.back().second = v; else { line.push_back({ t, v }); hold.push_back(step); } };
                add(tickOf(ev[0]->frame - kPre * h.sr), ev[0]->before); hold.back() = 1;
                for (size_t i = 0; i < ev.size(); i++) {
                    if (i && ev[i]->frame - ev[i - 1]->frame > kHoldGap * h.sr) hold.back() = 1;   // the hand rested: flat, then on from there
                    add(tickOf(ev[i]->frame), ev[i]->value);
                }
                add(std::max(q.t1, line.back().first + 6), line.back().second);
                Curve c { line.front().first, line.back().first, {} };
                for (size_t a0 = 0; a0 < line.size();) {       // thin each stretch of continuous movement on its own
                    size_t b0 = a0; while (b0 + 1 < line.size() && !hold[b0]) b0++;
                    const std::vector<std::pair<double, double>> part(line.begin() + (std::ptrdiff_t)a0, line.begin() + (std::ptrdiff_t)b0 + 1); std::vector<char> keep; thin(part, .003, keep);
                    for (size_t i = 0; i < part.size(); i++) if (keep[i]) c.pts.push_back({ part[i].first - c.a, (float)part[i].second, 0, hold[a0 + i] != 0, false });
                    a0 = b0 + 1;
                }
                made.push_back(std::move(c));
            }
            double from = 1e18, to = 0; for (const auto& c : made) { from = std::min(from, c.a); to = std::max(to, c.b); }
            for (const auto& c : made) cutAutomation(p, path, c.a, c.b);
            const int track = newTrack(p, from, to - from, utf8("Automation: " + str(tk::ops::displayName(p, addr))).c_str());
            for (const auto& c : made) {
                const int i = tk::ops::addAuto(p, path, c.b - c.a); if (i < 0) continue;
                p.autos[(size_t)i].pts = c.pts; p.autos[(size_t)i].fine = true /* a ride plays back at every tick */; auto clip = newClip(tk::PClip::Auto, track, c.a, c.b - c.a); clip.ref = i; p.clips.push_back(clip); curves++;
            }
        }
    });
    juce::StringArray what;
    if (takes) what.add(takes > 1 ? juce::String(takes) + " Takes" : juce::String("Audio"));
    if (!notes.empty()) what.add(juce::String((int)notes.size()) + (notes.size() == 1 ? " Note" : " Noten"));
    if (curves) what.add(juce::String(curves) + (curves == 1 ? " Automation" : " Automationen"));
    return what.joinIntoString(", ");
}
} // namespace rec

/* ====================================================== recorder ====================================================== */
Recorder::Recorder(Session& session, std::function<InputSource*()> from, juce::File where) : s(session), source(from ? std::move(from) : [] { return inputSource(); }), dir(std::move(where)) {
    now = [] { return juce::Time::getMillisecondCounterHiRes() * .001; };
    if (dir == juce::File()) { const auto t = juce::SystemStats::getEnvironmentVariable("TK_SETTINGS", {}); dir = (t.isNotEmpty() ? juce::File(t) : juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Taktwerk")).getChildFile("recording"); }
    blockBuf.resize((size_t)blockFifo.getTotalSize()); midiBuf.resize((size_t)midiFifo.getTotalSize()); chunk.reserve(1 << 16);
    s.addListener(this); s.recorder = this; startTimer(30);
}
Recorder::~Recorder() {
    stopTimer(); const bool was = active(); capturing = false; writer.stopThread(2000);
    if (src && source() == src) src->removeInputListener(this);
    if (was) { drain(); s.ride = nullptr; s.locked = false; s.ridden.clear(); s.unrecorded = nullptr; }   // the files stay: offered at the next start
    { const std::lock_guard<std::mutex> g(lock); if (wavFile) { wavHeader(wavFile, take.h.sr, std::max(1, take.h.channels), written); std::fclose(wavFile); wavFile = nullptr; } if (journalFile) { std::fclose(journalFile); journalFile = nullptr; } }
    for (const auto& f : keptFiles) { f.deleteFile(); f.withFileExtension("wav").deleteFile(); }     // a regular end: saved or thrown away on purpose
    s.removeListener(this); if (s.recorder == this) s.recorder = nullptr;
}
void Recorder::attach() {
    InputSource* x = source();
    if (x != src) { src = x; srcAudio = x; if (x) { rateNow = x->info().sampleRate > 0 ? x->info().sampleRate : 44100; x->addInputListener(this); } }
}
int Recorder::inputChannels() const { return src && source() == src ? src->info().channels : 0; }
double Recorder::mixLatency() {
    if (!s.engine()) return 0;
    s.flush(); return (double)s.engine()->latency();                    // of the graph that holds the current project
}
void Recorder::reset() {
    audioFifo.reset(); blockFifo.reset(); midiFifo.reset(); pushed = 0; written = 0; anchors.clear(); hasPending = false; wave.clear(); waveAcc = { 0, 0 }; waveFill = 0;
    take = {}; down.clear(); pedal = false; original.clear(); muted.clear(); liveNotes = 0; guard = 0; guardEnd = 0; started = false; stopFrame = -1; h0 = -1; countFrom = -1; countFrames = 0;
}
bool Recorder::start() {
    if (active()) return true;
    attach(); const auto info = src ? src->info() : InputSource::Info {};
    if (!src || !info.running || info.sampleRate <= 0 || !s.engine()) { s.toast("Kein Audiogerät gefunden."_u); return false; }
    if (!s.ui.song && !opt.notes) s.setSong(true);                     // audio and knob rides live on the time line
    const bool song = s.ui.song, wantAudio = song && opt.audio && info.channels > 0;
    if (!wantAudio && !opt.notes && !(song && opt.automation)) { s.toast(opt.audio && info.channels == 0 ? "Kein Audioeingang gewählt."_u : "Nichts zum Aufnehmen gewählt."_u); return false; }
    if (opt.notes && s.curChannel() < 0 && !wantAudio && !opt.automation) { s.toast("Kein Kanal für Noten."_u); return false; }
    reset(); const auto& p = s.p(); rateNow = info.sampleRate;
    if (!song) s.hint("Pattern-Modus: aufgenommen werden nur Noten."_u);
    auto& h = take.h; h.sr = info.sampleRate; h.song = song; h.tempo = p.tempo; h.bar = p.barTicks(); h.quantize = opt.quantize; h.replace = opt.replace; h.insert = juce::jlimit(0, std::max(0, (int)p.inserts.size() - 1), opt.insert);
    const int first = juce::jlimit(0, std::max(0, info.channels - 1), opt.first); h.channels = wantAudio ? (opt.stereo && first + 1 < info.channels ? 2 : 1) : 0; chFirst = first; chCount = std::max(1, h.channels);
    const double delay = mixLatency(), out = info.measuredRoundTrip > 0 ? std::max(0, info.measuredRoundTrip - info.inputLatency) : info.outputLatency;
    h.latency = info.roundTrip() + delay; midiDelay = out + delay; clickDelay = delay;
    h.channel = s.curChannel() >= 0 && opt.notes ? s.ui.channel : std::string(); h.pattern = s.ui.pattern;
    if (!song) { const int pat = std::max(0, s.curPattern()); h.loopB = p.patLen(p.patterns[(size_t)pat]); }
    else if (p.loopOn && p.loopB > p.loopA) { h.loopA = p.loopA; h.loopB = p.loopB; }
    if (song && opt.punch) {
        if (p.loopB > p.loopA) { h.punchA = p.loopA; h.punchB = p.loopB; if (!s.playing() && s.tick() >= p.loopA) s.seek(std::max(0.0, p.loopA - h.bar)); }
        else s.hint("Punch braucht einen Loop-Bereich."_u);
    }
    h.startTick = s.tick();
    // files: everything goes to disk as it comes in
    dir.createDirectory(); const auto name = "take-" + juce::String(juce::Time::currentTimeMillis()) + "-" + juce::String(juce::Random::getSystemRandom().nextInt(100000));
    take.journal = dir.getChildFile(name + ".take"); take.wav = dir.getChildFile(name + ".wav");
    takeLock = std::make_unique<juce::InterProcessLock>("taktwerk-" + name); takeLock->enter(0);
    {
        const std::lock_guard<std::mutex> g(lock);
        journalFile = openFile(take.journal, "wb"); if (h.channels) wavFile = openFile(take.wav, "w+b");
        if (!journalFile || (h.channels && !wavFile)) { if (journalFile) std::fclose(journalFile); journalFile = nullptr; s.toast("Die Aufnahme kann nicht geschrieben werden: "_u + dir.getFullPathName()); return false; }
        if (wavFile) wavHeader(wavFile, h.sr, h.channels, 0);
        auto num = [](double v) { return juce::String(v, 9); };
        journalLine("H " + num(h.sr) + " " + juce::String(h.channels) + " " + num(h.latency) + " " + juce::String((int)h.song) + " " + juce::String((int)h.replace) + " " + num(h.tempo) + " " + num(h.bar) + " " + num(h.loopA) + " " + num(h.loopB) + " " + num(h.punchA) + " " + num(h.punchB) + " " + num(h.startTick) + " " + num(h.quantize) + " " + juce::String(h.insert));
        journalLine("C " + (h.channel.empty() ? juce::String("-") : str(h.channel)) + " " + (h.pattern.empty() ? juce::String("-") : str(h.pattern)));
    }
    if (h.channels && audioBuf.size() < (size_t)(h.sr * 20 * 2)) audioBuf.resize((size_t)(h.sr * 20 * 2));
    audioFifo.setTotalSize(std::max(1, (int)audioBuf.size())); document = s.document(); clip = false; capturing = true; writer.startThread();
    s.locked = true; s.unrecorded = [this](tk::Project& q) { unrecord(q); };
    if (opt.countIn > 0 && !s.playing()) {
        const double beat = 60 / std::max(20.0, (double)s.shown("tempo")) * 4.0 / p.sigD * h.sr; const int beats = p.sigN; beatFrames = beat; sigNow = beats;
        state_ = State::CountIn; startTimer(5);
        keepRunning(); s.prepareTransport();                           // the engine must have all of it when the count ends
        countFrames = (int64_t)std::llround(beat * beats * opt.countIn);   // last: playIn() takes it at the next block
    } else begin();
    if (changedState) changedState(); return true;
}
void Recorder::begin() {
    state_ = State::Recording; countFrames = 0; startWall = now(); startTimer(5);
    if (take.h.song && opt.automation) s.ride = [this](const std::string& path, float v) {
        const auto addr = s.p().resolve(path); if (addr.kind == tk::ParamAddr::None || state_ != State::Recording) return false;
        const bool first = !original.count(path); const float before = first ? s.shown(path) : s.value(path); if (first) original[path] = s.value(path);
        ride(path, addr.def.norm(before), addr.def.norm(juce::jlimit(addr.def.min, addr.def.max, v))); s.ridden.insert(path);
        const double tick = s.tick(); std::set<int64_t> off;
        for (const auto& c : s.p().clips) if (c.type == tk::PClip::Auto && !c.mute && c.ref >= 0 && s.p().autos[(size_t)c.ref].target == path && c.t + c.d > tick - 6) off.insert(c.uid);
        muted.insert(off.begin(), off.end());     // the old curve must not pull against the hand
        s.quiet(off.empty() ? Params : Params | Playlist, [&](tk::Project& q) { tk::ops::setValue(q, addr, v); for (auto& c : q.clips) if (off.count(c.uid)) c.mute = true; });
        return true;
    };
    keepRunning();
    s.play();                                                          // after a count-in the engine has started already
}
/** playback stops at the end of the song; a muted clip that moves ahead of the playhead keeps it going */
void Recorder::keepRunning() {
    if (!take.h.song || take.h.loopB > take.h.loopA) return;
    const double bar = take.h.bar, at = std::max(s.tick(), take.h.startTick);
    if (guard && at < guardEnd - 4 * bar) return;
    if (!guard && s.p().songLen() > at + 16 * bar) return;
    guardEnd = std::ceil(at / bar + 16) * bar; if (!guard) guard = tk::newUid();
    s.quiet(Playlist, [&](tk::Project& q) {
        std::erase_if(q.clips, [&](const tk::PClip& c) { return c.uid == guard; });
        auto c = newClip(tk::PClip::Pattern, -1, guardEnd - 1, 1); c.ref = 0; c.mute = true; c.uid = guard; q.clips.push_back(c);
    });
}
/** helper clip, ridden values, silenced curves and notes heard again in the next round: none of it belongs to the project yet */
void Recorder::unrecord(tk::Project& q) const {
    for (const auto& [path, v] : original) tk::ops::setValue(q, q.resolve(path), v);
    std::erase_if(q.clips, [&](const tk::PClip& c) { return guard && c.uid == guard; });
    for (auto& c : q.clips) if (muted.count(c.uid)) c.mute = false;
    for (auto& pat : q.patterns) for (auto& list : pat.notes) std::erase_if(list, [&](const tk::PNote& n) { return muted.count(-n.uid) > 0; });
}
void Recorder::ride(const std::string& path, float before, float after) {
    if (h0.load() < 0) return;
    rec::RideEvent e { path, sinceStart(heardFrame(now())) - midiDelay, before, after }; take.rides.push_back(e);
    const std::lock_guard<std::mutex> g(lock); journalLine("R " + juce::String(e.frame, 3) + " " + juce::String(e.before, 7) + " " + juce::String(e.value, 7) + " " + str(e.path));
}
double Recorder::heardFrame(double wall) const { const double o = offset.load(); return o > 1e299 ? (double)lastFrame.load() : (wall - o) * rateNow.load(); }

/* ---------- notes ---------- */
void Recorder::endNote(int key, double f) {
    const auto it = down.find(key); if (it == down.end()) return;
    const rec::NoteEvent n { it->second.on, std::max(f, it->second.on + 1), (float)key, it->second.vel }; down.erase(it); take.notes.push_back(n);
    const std::lock_guard<std::mutex> g(lock); journalLine("N " + juce::String(n.on, 3) + " " + juce::String(n.off, 3) + " " + juce::String(n.key) + " " + juce::String(n.vel, 4));
}
void Recorder::noteOn(int key, float vel, double f) { endNote(key, f); down[key] = { f, vel, false }; }
void Recorder::noteOff(int key, double f) { const auto it = down.find(key); if (it == down.end()) return; if (pedal) it->second.sustained = true; else endNote(key, f); }
void Recorder::keyNote(float key, float vel, bool on) {
    if (!active() || h0.load() < 0 || take.h.channel.empty()) return;
    const double f = sinceStart(heardFrame(now())) - midiDelay; on ? noteOn((int)std::lround(key), vel, f) : noteOff((int)std::lround(key), f);
}
void Recorder::midiIn(const juce::MidiMessage& m, int64_t frame) {
    if (!capturing.load() || m.getRawDataSize() < 1 || m.getRawDataSize() > 3) return;
    int a, na, b, nb; midiFifo.prepareToWrite(1, a, na, b, nb); if (na + nb < 1) return;
    auto& x = midiBuf[(size_t)(na ? a : b)]; x = {}; x.frame = frame; std::memcpy(x.d, m.getRawData(), (size_t)m.getRawDataSize()); midiFifo.finishedWrite(1);
}

/* ---------- audio thread ---------- */
void Recorder::audioIn(const float* const* ch, int channels, int frames, int64_t hostFrame) {
    const double sr = rateNow.load(), wall = now();
    // callbacks come late, never early: the smallest difference is the true relation between frames and the clock
    const double d = wall - (double)hostFrame / sr, was = offset.load(); offset = std::abs(d - was) > .5 ? d : std::min(was + frames / sr * 2e-4, d);
    lastFrame = hostFrame + frames;
    const int first = chFirst.load(), count = chCount.load(); float top = 0;
    for (int c = first; c < std::min(channels, first + count); c++) for (int i = 0; i < frames; i++) top = std::max(top, std::abs(ch[c][i]));
    float old = peak.load(); while (top > old && !peak.compare_exchange_weak(old, top)) {} if (top >= .999f) clip = true;
    InputSource* from = srcAudio.load(); if (!capturing.load() || !from) return;
    const auto clock = from->clock(); if (h0.load() < 0) h0 = hostFrame; const int64_t rel = hostFrame - h0.load();
    int a, na, b, nb; blockFifo.prepareToWrite(1, a, na, b, nb); if (na + nb) { blockBuf[(size_t)(na ? a : b)] = { (double)rel, clock.tick, wall, clock.playing }; blockFifo.finishedWrite(1); }
    if (take.h.channels <= 0) return;
    const int w = take.h.channels;
    // gaps (the engine is being swapped, the disk stalled) stay silent, so that everything after them keeps its place
    auto push = [&](int64_t n, bool silence, int offsetFrames) {
        n = std::min<int64_t>(n, audioFifo.getFreeSpace() / w); if (n <= 0) return;
        audioFifo.prepareToWrite((int)n * w, a, na, b, nb);
        auto put = [&](int at, int len, int from0) { for (int k = 0; k < len; k++) { const int i = from0 + k, c = i % w, f = offsetFrames + i / w, in = std::min(first + c, channels - 1); audioBuf[(size_t)(at + k)] = silence || channels <= 0 ? 0.f : ch[in][f]; } };
        put(a, na, 0); put(b, nb, na); audioFifo.finishedWrite(na + nb); pushed += n;
    };
    if (rel > pushed) push(rel - pushed, true, 0);
    if (rel + frames > pushed) { const int skip = (int)std::max<int64_t>(0, pushed - rel); push(frames - skip, false, skip); }
}
int64_t Recorder::playIn(int64_t hostFrame) {
    const int64_t len = countFrames.load(); if (len <= 0 || countFrom.load() >= 0) return -1;
    countFrom = hostFrame; return len;                                 // the count starts with this block, the engine ends it to the sample
}
void Recorder::audioOut(float* l, float* r, int n, int64_t frame) {
    const double sr = rateNow.load(); const int64_t late = (int64_t)std::llround(clickDelay.load());
    InputSource* clockSource = srcAudio.load();
    if (countFrames.load() > 0 && !(clockSource && clockSource->clock().playing)) {
        const int64_t from = countFrom.load(), len = countFrames.load(); const double beat = beatFrames.load();
        if (clickOn.load() && from >= 0 && from + len >= frame && from + len < frame + n) click(from + len + late, true);   // the metronome goes on with the downbeat
        if (from >= 0 && beat > 1) for (int64_t k = std::max<int64_t>(0, (int64_t)std::ceil((double)(frame - late - from) / beat - 1e-9)); ; k++) {
            const int64_t at = from + (int64_t)std::llround((double)k * beat) + late; if (at >= frame + n || (double)k * beat >= (double)len - 1) break; if (at >= frame) click(at, k % sigNow.load() == 0); }
        wasPlaying = false;
    } else if (InputSource* src0 = srcAudio.load(); src0 && clickOn.load()) {
        const auto c = src0->clock(); const double slope = lastSlope;   // ticks per frame, published by poll()
        if (c.playing && slope > 0) {
            const double from = wasPlaying && std::abs(c.tick - expectTick) < 2 ? expectTick : c.tick, end = c.tick + n * slope, beat = beatFrames.load() /* ticks while playing */;
            if (beat > 0) for (double k = std::ceil((from - 1e-6) / beat) * beat; k < end - 1e-6; k += beat) click(frame + std::max<int64_t>(0, (int64_t)std::llround((k - c.tick) / slope)) + late, std::fmod(k + .5, beat * sigNow.load()) < 1);
            expectTick = end;
        }
        wasPlaying = c.playing;
    } else wasPlaying = false;
    const float level = clickLevel.load(); const int64_t length = (int64_t)(.04 * sr);
    for (auto& v : voices) {
        if (v.at < 0) continue;
        for (int i = 0; i < n; i++) {
            const int64_t t = frame + i - v.at; if (t < 0) continue; if (t >= length) { v.at = -1; break; }
            const float y = level * (float)(std::exp(-(double)t / (.008 * sr)) * std::cos(juce::MathConstants<double>::twoPi * v.freq * (double)t / sr));
            l[i] += y; r[i] += y;
        }
    }
}

/* ---------- disk ---------- */
void Recorder::journalLine(const juce::String& x) { if (!journalFile) return; std::fputs((x + "\n").toRawUTF8(), journalFile); std::fflush(journalFile); }
void Recorder::writeAnchor(const rec::Anchor& a) { anchors.push_back(a); journalLine("A " + juce::String(a.frame, 3) + " " + juce::String(a.tick, 9) + " " + juce::String((int)a.playing)); }
void Recorder::drain() {
    const std::lock_guard<std::mutex> g(lock);
    int a, na, b, nb;
    blockFifo.prepareToRead(blockFifo.getNumReady(), a, na, b, nb);
    for (int k = 0; k < na + nb; k++) {
        const auto& x = blockBuf[(size_t)(k < na ? a + k : b + k - na)]; const rec::Anchor q { x.frame, x.tick, x.playing };
        if (anchors.empty()) { writeAnchor(q); continue; }
        if (hasPending) {                                               // keep only what a straight line cannot tell
            const auto& l = anchors.back(); const double y = l.tick + (pending.frame - l.frame) * (q.tick - l.tick) / std::max(1.0, q.frame - l.frame);
            if (l.playing != pending.playing || pending.playing != q.playing || std::abs(y - pending.tick) > 1e-6 || q.frame - l.frame > take.h.sr) writeAnchor(pending);
        }
        pending = q; hasPending = true;
    }
    blockFifo.finishedRead(na + nb);
    const int w = take.h.channels, ready = w ? audioFifo.getNumReady() / w * w : 0;
    if (ready > 0 && wavFile) {
        audioFifo.prepareToRead(ready, a, na, b, nb); chunk.assign(audioBuf.begin() + a, audioBuf.begin() + a + na); chunk.insert(chunk.end(), audioBuf.begin() + b, audioBuf.begin() + b + nb); audioFifo.finishedRead(na + nb);
        std::fwrite(chunk.data(), 4, chunk.size(), wavFile);
        for (size_t i = 0; i < chunk.size(); i += (size_t)w) {
            for (int c = 0; c < w; c++) { waveAcc.first = std::min(waveAcc.first, chunk[i + (size_t)c]); waveAcc.second = std::max(waveAcc.second, chunk[i + (size_t)c]); }
            if (++waveFill == kWave) { wave.push_back(waveAcc); waveAcc = { 0, 0 }; waveFill = 0; }
        }
        const int64_t before = written; written += ready / w; if (before / (int64_t)take.h.sr != written / (int64_t)take.h.sr) wavHeader(wavFile, take.h.sr, w, written);
        std::fflush(wavFile);
    }
}

/* ---------- message thread ---------- */
void Recorder::poll() {
    attach();
    const bool click_ = s.ui.metronome; clickLevel = opt.click;
    if (src && source() == src) {
        const auto info = src->info(); if (info.sampleRate > 0) rateNow = info.sampleRate;
        if (click_ || active()) {
            clickDelay = mixLatency(); lastSlope = std::max(20.0, (double)s.shown("tempo")) * tk::kPPQ / 60 / rateNow.load();
            if (countFrames.load() == 0) { beatFrames = tk::kPPQ * 4.0 / std::max(1, s.p().sigD); sigNow = std::max(1, s.p().sigN); }
        }
    }
    clickOn = click_;
    if (!active()) return;
    int a, na, b, nb; midiFifo.prepareToRead(midiFifo.getNumReady(), a, na, b, nb);
    for (int k = 0; k < na + nb; k++) {
        const auto x = midiBuf[(size_t)(k < na ? a + k : b + k - na)]; if (h0.load() < 0 || take.h.channel.empty()) continue;
        const double f = sinceStart((double)x.frame) - midiDelay; const int type = x.d[0] & 0xf0;
        if (type == 0x90 && x.d[2] > 0) noteOn(x.d[1], (float)x.d[2] / 127.f, f);
        else if (type == 0x80 || type == 0x90) noteOff(x.d[1], f);
        else if (type == 0xb0 && x.d[1] == 64) { pedal = x.d[2] >= 64; if (!pedal) { std::vector<int> held; for (const auto& [key, v] : down) if (v.sustained) held.push_back(key); for (const int key : held) endNote(key, f); } }
    }
    midiFifo.finishedRead(na + nb);
    if (state_ == State::CountIn) {
        const int64_t from = countFrom.load();
        if (s.playing()) { begin(); if (changedState) changedState(); }
        else if (from >= 0 && heardFrame(now()) > (double)(from + countFrames.load()) + rateNow.load()) stop();   // cancelled by the stop button
        return;
    }
    if (state_ == State::Recording) {
        if (s.playing()) started = true;
        if (!s.playing() && (started || now() - startWall > 1)) { state_ = State::Stopping; stopWall = now(); if (changedState) changedState(); }
        else { keepRunning(); applyLiveNotes(); }
    }
    if (state_ == State::Stopping) {
        drain();
        {
            const std::lock_guard<std::mutex> g(lock); bool played = false;
            auto look = [&](const rec::Anchor& q) { if (q.playing) played = true; else if (played && stopFrame < 0) stopFrame = q.frame; };
            for (const auto& q : anchors) look(q); if (hasPending) look(pending);
        }
        // the sound of the last beats is still on its way in
        if ((stopFrame >= 0 && sinceStart((double)lastFrame.load()) >= stopFrame + take.h.latency + 1) || now() - stopWall > 1 + take.h.latency / take.h.sr) finish();
    }
}
/** pattern mode: what was just played sounds again in the next round */
void Recorder::applyLiveNotes() {
    if (take.h.song || take.h.channel.empty() || take.notes.size() <= liveNotes) return;
    rec::Take t; t.h = take.h; t.end = sinceStart((double)lastFrame.load()); drain();
    { const std::lock_guard<std::mutex> g(lock); t.anchors = anchors; if (hasPending) t.anchors.push_back(pending); }
    t.notes.assign(take.notes.begin() + (std::ptrdiff_t)liveNotes, take.notes.end());
    const auto ps = rec::passes(t); if (ps.empty()) return;
    liveNotes = take.notes.size();
    s.quiet(Notes, [&](tk::Project& p) {
        const int ch = s.channel(take.h.channel); if (ch < 0) return;
        for (auto& pat : p.patterns) if (pat.id == take.h.pattern) {
            pat.notes.resize(p.channels.size()); auto& v = pat.notes[(size_t)ch];
            for (const auto& n : t.notes) {
                size_t k = 0; while (k + 1 < ps.size() && n.on >= ps[k + 1].f0) k++;
                double at = ps[k].tick(std::max(n.on, ps[k].f0)); const double end = n.off >= ps[k].f1 ? ps[k].t1 : ps[k].tick(n.off);
                const double len = take.h.loopB, d = std::max(6.0, end - at); if (take.h.quantize > 0) at = std::round(at / take.h.quantize) * take.h.quantize; if (len > 0 && at >= len - 1e-6) at -= len;
                tk::PNote q {}; q.t = std::max(0.0, at); q.d = d; q.key = n.key; q.vel = n.vel; q.uid = tk::newUid(); q.step = false; v.push_back(q); muted.insert(-q.uid);
            }
            std::stable_sort(v.begin(), v.end(), [](const tk::PNote& x, const tk::PNote& y) { return x.t < y.t; });
        }
    });
}
void Recorder::stop() {
    if (state_ == State::CountIn) {                                     // nothing was recorded yet
        capturing = false; writer.stopThread(2000); countFrames = 0;
        if (guard) { s.quiet(Playlist, [&](tk::Project& q) { std::erase_if(q.clips, [&](const tk::PClip& c) { return c.uid == guard; }); }); guard = 0; }
        if (!s.playing()) { const double at = s.tick(); s.stop(); s.seek(at); }   // takes back the pending start
        { const std::lock_guard<std::mutex> g(lock); if (wavFile) std::fclose(wavFile); wavFile = nullptr; if (journalFile) std::fclose(journalFile); journalFile = nullptr; }
        take.wav.deleteFile(); take.journal.deleteFile(); takeLock.reset(); s.locked = false; s.unrecorded = nullptr; state_ = State::Idle; startTimer(30); if (changedState) changedState(); return;
    }
    if (state_ != State::Recording) return;
    state_ = State::Stopping; stopWall = now(); if (s.playing()) s.stop(); if (changedState) changedState();
}
void Recorder::finish() {
    capturing = false; writer.stopThread(2000); drain();
    if (hasPending) { const std::lock_guard<std::mutex> g(lock); writeAnchor(pending); hasPending = false; }
    const double end = stopFrame >= 0 ? stopFrame : anchors.empty() ? 0 : anchors.back().frame;
    pedal = false; while (!down.empty()) endNote(down.begin()->first, end - midiDelay);
    {
        const std::lock_guard<std::mutex> g(lock);
        if (wavFile) { wavHeader(wavFile, take.h.sr, take.h.channels, written); std::fclose(wavFile); wavFile = nullptr; }
        if (journalFile) { std::fclose(journalFile); journalFile = nullptr; }
    }
    take.anchors = anchors; take.end = end;
    s.ride = nullptr; s.locked = false; s.ridden.clear();
    // back to how it was: the take comes in as one step, and undoing it restores the knobs too
    s.quiet(Params | Playlist | Notes, [this](tk::Project& q) { unrecord(q); }); s.unrecorded = nullptr; guard = 0;
    juce::String made;
    try { made = rec::commit(s, take); } catch (const std::exception& e) { s.toast("Aufnahme nicht übernommen: "_u + str(e.what())); state_ = State::Idle; startTimer(30); if (changedState) changedState(); return; }
    if (made.isEmpty()) { take.wav.deleteFile(); take.journal.deleteFile(); s.toast("Nichts aufgenommen."_u); }
    else { keptFiles.push_back(take.journal); kept.push_back({ utf8(take.journal.getFileNameWithoutExtension()), std::move(takeLock) }); s.toast("Aufgenommen: " + made); }
    takeLock.reset(); state_ = State::Idle; startTimer(30); if (changedState) changedState();
}
void Recorder::changed(uint32_t what) {
    if (active() && s.document() != document) {                         // another project: this take stays on disk
        capturing = false; writer.stopThread(2000); drain();
        { const std::lock_guard<std::mutex> g(lock); if (wavFile) { wavHeader(wavFile, take.h.sr, take.h.channels, written); std::fclose(wavFile); wavFile = nullptr; } if (journalFile) { std::fclose(journalFile); journalFile = nullptr; } }
        s.ride = nullptr; s.locked = false; s.ridden.clear(); s.unrecorded = nullptr; guard = 0; takeLock.reset(); countFrames = 0; state_ = State::Idle; if (changedState) changedState(); return;
    }
    if ((what & ui::State) && !active() && !keptFiles.empty() && !s.dirty() && s.file() != juce::File()) {   // saved: the safety copies can go
        for (const auto& f : keptFiles) { f.deleteFile(); f.withFileExtension("wav").deleteFile(); } keptFiles.clear(); kept.clear();
    }
}
double Recorder::elapsed() const {
    if (state_ != State::Recording && state_ != State::Stopping) return 0;
    return h0.load() < 0 ? 0 : std::max(0.0, sinceStart((double)lastFrame.load()) / rateNow.load());
}
Recorder::Live Recorder::live() const {
    Live out; if (state_ != State::Recording) return out;
    rec::Take t; t.h = take.h; t.end = sinceStart((double)lastFrame.load());
    auto& self = const_cast<Recorder&>(*this); const std::lock_guard<std::mutex> g(self.lock);
    t.anchors = anchors; if (hasPending) t.anchors.push_back(pending);
    t.end = t.anchors.empty() ? 0 : t.anchors.back().frame;
    const auto ps = rec::passes(t); if (ps.empty()) return out;
    const auto& q = ps.back(); out.from = q.t0; out.to = q.t1; out.audio = take.h.channels > 0;
    if (out.audio) {
        const size_t first = (size_t)std::max(0.0, (q.f0 + take.h.latency) / kWave), step = std::max<size_t>(1, (wave.size() - std::min(wave.size(), first)) / 1500);
        for (size_t i = first; i < wave.size(); i += step) {
            std::pair<float, float> m { 0, 0 }; for (size_t k = i; k < std::min(wave.size(), i + step); k++) { m.first = std::min(m.first, wave[k].first); m.second = std::max(m.second, wave[k].second); }
            out.wave.push_back({ q.tick((double)(i * kWave) - take.h.latency), m });
        }
    }
    for (const auto& n : take.notes) if (n.on >= q.f0 - 1) out.notes.push_back({ q.tick(n.on), q.tick(n.off) - q.tick(n.on), (double)n.key });
    for (const auto& [key, n] : down) if (n.on >= q.f0 - 1) out.notes.push_back({ q.tick(n.on), std::max(0.0, q.t1 - q.tick(n.on)), (double)key });
    return out;
}

/* ---------- after a crash ---------- */
std::vector<juce::File> Recorder::recoverable() const {
    std::vector<juce::File> out;
    for (const auto& f : dir.findChildFiles(juce::File::findFiles, false, "*.take")) {
        const auto name = f.getFileNameWithoutExtension();
        if (std::any_of(keptFiles.begin(), keptFiles.end(), [&](const juce::File& k) { return k == f; }) || (active() && f == take.journal)) continue;
        juce::InterProcessLock l("taktwerk-" + name); if (!l.enter(0)) continue; l.exit(); out.push_back(f);
    }
    return out;
}
bool Recorder::read(const juce::File& journal, rec::Take& t) {
    t = {}; t.journal = journal; t.wav = journal.withFileExtension("wav"); bool header = false;
    juce::StringArray lines; journal.readLines(lines);
    for (const auto& line : lines) {
        const auto w = juce::StringArray::fromTokens(line, " ", ""); if (w.isEmpty()) continue;
        auto d = [&](int i) { return w[i].getDoubleValue(); };
        if (w[0] == "H" && w.size() >= 15) { auto& h = t.h; h.sr = d(1); h.channels = w[2].getIntValue(); h.latency = d(3); h.song = d(4) != 0; h.replace = d(5) != 0; h.tempo = d(6); h.bar = d(7); h.loopA = d(8); h.loopB = d(9); h.punchA = d(10); h.punchB = d(11); h.startTick = d(12); h.quantize = d(13); h.insert = w[14].getIntValue(); header = h.sr > 0 && h.tempo > 0 && h.bar > 0 && h.channels >= 0 && h.channels <= 2; }
        else if (w[0] == "C" && w.size() >= 3) { if (w[1] != "-") t.h.channel = utf8(w[1]); if (w[2] != "-") t.h.pattern = utf8(w[2]); }
        else if (w[0] == "A" && w.size() >= 4) t.anchors.push_back({ d(1), d(2), d(3) != 0 });
        else if (w[0] == "N" && w.size() >= 5) t.notes.push_back({ d(1), d(2), (float)d(3), (float)d(4) });
        else if (w[0] == "R" && w.size() >= 5) t.rides.push_back({ utf8(line.fromFirstOccurrenceOf(" " + w[3] + " ", false, false)), d(1), (float)d(2), (float)d(3) });
    }
    if (!t.anchors.empty()) {   // the audio may reach further than the last line about the transport
        t.end = t.anchors.back().frame;
        if (t.h.channels > 0 && t.anchors.back().playing) t.end = std::max(t.end, (double)((t.wav.getSize() - kWavHeader) / (4 * t.h.channels)) - t.h.latency);
    }
    return header;
}
bool Recorder::recover(const juce::File& journal) {
    rec::Take t; if (!read(journal, t)) return false;
    juce::String made; try { made = rec::commit(s, t); } catch (const std::exception& e) { s.toast(str(e.what())); return false; }
    if (made.isEmpty()) return false;
    keptFiles.push_back(journal); s.setSong(true); s.toast("Wiederhergestellt: " + made); return true;
}
void Recorder::discard(const juce::File& journal) { journal.deleteFile(); journal.withFileExtension("wav").deleteFile(); }

/* ====================================================== resampling and "Clip rendern" ====================================================== */
Bounce resampleJob(Session& s, int insert) {
    ui::vst::syncState(s);                                               // plug-ins as they sound now
    Bounce b; auto p = std::make_shared<tk::Project>(*s.settled()); if (insert < 0 || insert >= (int)p->inserts.size()) return b;
    b.insert = insert;
    if (insert > 0) { for (auto& m : p->inserts) m.solo = false; p->inserts[(size_t)insert].solo = true; neutralMaster(*p); }
    b.options.live = s.engine();
    b.name = utf8(insert ? "Resampling " + str(p->inserts[(size_t)insert].name) : juce::String("Resampling Master"));
    b.options.sampleRate = s.engine() ? s.engine()->sampleRate() : 44100; b.options.tail = 0;
    if (!s.ui.song) { const int i = std::max(0, s.curPattern()); b.options.pattern = i; b.options.tail = 2; b.to = p->patLen(p->patterns[(size_t)i]); b.from = p->songLen(); b.options.to = b.to; b.to += b.from; }
    else if (p->loopOn && p->loopB > p->loopA) { b.from = p->loopA; b.to = p->loopB; b.options.from = b.from; b.options.to = b.to; }
    else { b.from = 0; b.to = p->songLen(); b.options.tail = 2; }
    if (b.to > b.from) b.project = std::move(p);
    return b;
}
Bounce clipJob(Session& s, int64_t uid) {
    Bounce b; ui::vst::syncState(s); const auto* c = s.clip(uid); if (!c || c->type != tk::PClip::Audio || !s.p().sample(c->sample)) return b;
    auto p = std::make_shared<tk::Project>(*s.settled()); auto one = *c; one.mute = false; one.insert = 0; one.track = 0; one.group.clear();
    std::erase_if(p->clips, [&](const tk::PClip& x) { return !(x.type == tk::PClip::Auto && x.ref >= 0 && p->autos[(size_t)x.ref].addr.kind == tk::ParamAddr::Tempo); });
    for (auto& t : p->tracks) t.mute = t.solo = false; for (auto& m : p->inserts) m.solo = false; for (auto& x : p->clips) x.track = 1;
    tk::ops::growTracks(*p, 2); p->clips.push_back(one); neutralMaster(*p); p->loopOn = false;
    b.clip = uid; b.from = c->t; b.to = c->t + c->d; b.options.sampleRate = s.engine() ? s.engine()->sampleRate() : 44100; b.options.from = b.from; b.options.to = b.to; b.options.tail = 0;
    b.options.live = s.engine();
    b.name = utf8(str(s.p().sample(c->sample)->name) + " gerendert"); b.project = std::move(p); return b;
}
bool placeBounce(Session& s, const Bounce& b, tk::Audio a) {
    if (a.l.size() < 2 || (b.clip && !s.clip(b.clip))) return false;
    auto sample = std::make_shared<tk::Sample>(); sample->id = tk::ops::freshId("s"); sample->name = b.name; sample->sampleRate = a.sampleRate; const auto n = a.l.size(); const bool mono = a.l == a.r; sample->ch[0] = std::move(a.l); if (!mono) sample->ch[1] = std::move(a.r);
    // the grid: ticks played at every step of the tempo
    const tk::TempoMap map(s.p()); const bool pattern = b.options.pattern >= 0; const double sr = sample->sampleRate, sec0 = pattern ? 0 : map.seconds(b.from), spt = 60 / (s.p().tempo * tk::kPPQ);
    auto tickAt = [&](double i) { return pattern ? i / sr / spt : map.tick(sec0 + i / sr) - b.from; };
    auto sampleAt = [&](double u) { return (pattern ? u * spt : map.seconds(b.from + u) - sec0) * sr; };
    const double length = tickAt((double)n); std::vector<std::pair<double, double>> pts { { 0, 0 } };
    if (!pattern && !map.constant()) for (double u = 6 - std::fmod(b.from, 6.0); u < length - 1; u += 6) pts.push_back({ sampleAt(u), u });
    pts.push_back({ (double)n, length });
    const auto song = rec::grid(pts, sr, b.from, s.p().barTicks(), s.p().sigN);
    s.edit(b.clip ? juce::String("Clip rendern") : juce::String("Resampling"), Playlist | Samples, [&](tk::Project& p) {
        const auto id = tk::ops::addSample(p, sample); tk::ops::setSong(p, id, song);
        if (b.clip) {
            for (auto& c : p.clips) if (c.uid == b.clip) { c.sample = id; c.off = 0; c.gain = 1; c.pitch = 0; c.rate = 1; c.fadeIn = c.fadeOut = 0; c.stretch = c.reverse = false; c.warp = true; c.keepPitch = true; c.env.clear(); }
        } else {
            auto c = newClip(tk::PClip::Audio, newTrack(p, b.from, length, "Resampling"), b.from, length); c.sample = id; c.warp = true; c.insert = b.insert; c.mute = true; p.clips.push_back(c);
        }
    });
    s.setSong(true); s.reportRender(a.warnings);
    s.toast(b.clip ? juce::String("Clip gerendert") : juce::String("Resampling eingefügt (stumm, damit nichts doppelt klingt)"));
    return true;
}
} // namespace ui
