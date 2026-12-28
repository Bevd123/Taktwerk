#include "tk/cliptime.h"
#include <algorithm>
#include <cmath>
namespace tk {
static size_t seg(const std::vector<PWarp>& m, double x, double PWarp::*k) { size_t i = 0; while (i + 2 < m.size() && x >= m[i + 1].*k) i++; return i; }
double beatAt(const PSong& s, double sec) { if (s.marks.size() < 2) return (sec - s.first) * s.bpm / 60; const auto i = seg(s.marks, sec, &PWarp::sec); const auto &a = s.marks[i], &b = s.marks[i + 1]; return a.beat + (sec - a.sec) * (b.beat - a.beat) / std::max(1e-9, b.sec - a.sec); }
double secAt(const PSong& s, double beat) { if (s.marks.size() < 2) return s.first + beat * 60 / std::max(1e-9, s.bpm); const auto i = seg(s.marks, beat, &PWarp::beat); const auto &a = s.marks[i], &b = s.marks[i + 1]; return a.sec + (beat - a.beat) * (b.sec - a.sec) / std::max(1e-9, b.beat - a.beat); }
double songBpm(const PSong& s, double beat) { if (s.marks.size() < 2) return s.bpm; const auto i = seg(s.marks, beat, &PWarp::beat); const auto &a = s.marks[i], &b = s.marks[i + 1]; return 60 * (b.beat - a.beat) / std::max(1e-9, b.sec - a.sec); }
std::span<const ParamDef> clipParams() {
    static const std::vector<ParamDef> v = [] {
        std::vector<ParamDef> o; auto add = [&](const char* id, const char* name, const char* unit, float lo, float hi, float def) { ParamDef d; d.id = id; d.name = name; d.unit = unit; d.min = lo; d.max = hi; d.def = def; o.push_back(d); };
        add("gain", "Lautst\xc3\xa4rke", "dB", -60, 12, 0); add("pitch", "Tonh\xc3\xb6he", "st", -24, 24, 0); add("speed", "Tempo", "x", 0, 2, 1); add("pan", "Panorama", "", -1, 1, 0);
        add("eqL", "Bass", "dB", -40, 12, 0); add("eqM", "Mitten", "dB", -40, 12, 0); add("eqH", "H\xc3\xb6hen", "dB", -40, 12, 0); add("filter", "Filter", "", -1, 1, 0); add("reso", "Resonanz", "%", 0, 100, 10); return o;
    }(); return v;
}
const ParamDef* clipParam(std::string_view id) { for (auto& d : clipParams()) if (d.id == id) return &d; return nullptr; }
const PEnv* clipEnv(const PClip& c, std::string_view p) { for (auto& e : c.env) if (e.param == p && !e.pts.empty()) return &e; return nullptr; }
static float curve(const std::vector<PAutoPoint>& pts, double tick) {        // PAuto::value() without copying the points
    auto cl = [](double x) { return (float)std::clamp(x, 0.0, 1.0); };
    if (pts.empty()) return .5f;
    const auto it = std::upper_bound(pts.begin(), pts.end(), tick, [](double t, const PAutoPoint& p) { return t < p.t; });
    if (it == pts.begin()) return cl(pts.front().v);
    if (it == pts.end()) return cl(pts.back().v);
    const PAutoPoint &a = *(it - 1), &b = *it;
    double x = (tick - a.t) / (b.t - a.t);
    if (a.hold) return cl(x >= 1 ? b.v : a.v);
    x = std::clamp(x, 0.0, 1.0);
    if (a.c != 0) {
        const double e = std::log(.5 - .49 * std::min(1.0, std::abs((double)a.c))) / std::log(.5);
        x = a.c > 0 ? 1 - std::pow(1 - x, e) : std::pow(x, e);
    }
    if (a.smooth) x = x * x * (3 - 2 * x);
    return cl((double)a.v + ((double)b.v - (double)a.v) * x);
}
float envValue(const PEnv& e, double t) { return curve(e.pts, t); }
float envReal(const PClip& c, std::string_view p, double t) { const auto* d = clipParam(p); if (!d) return 0; const auto* e = clipEnv(c, p); return e ? d->denorm(envValue(*e, t)) : d->def; }

/* ---- tempo map: the sequencer's rules (quanta of 6 ticks, the last tempo clip in file order wins, the value stays after a clip) ---- */
TempoMap::TempoMap(const Project& p) {
    s.push_back({ 0, 0, p.tempo });
    bool solo = false; for (const auto& t : p.tracks) solo |= t.solo;
    std::vector<const PClip*> clips; double end = 0;
    for (const auto& c : p.clips) {
        const bool heard = c.track < 0 || c.track >= (int)p.tracks.size() || (solo ? p.tracks[(size_t)c.track].solo : !p.tracks[(size_t)c.track].mute);
        if (c.type != PClip::Auto || c.mute || !heard || c.ref < 0 || c.ref >= (int)p.autos.size() || p.autos[(size_t)c.ref].addr.kind != ParamAddr::Tempo) continue;
        clips.push_back(&c); end = std::max(end, c.t + c.d);
    }
    for (double x = 0; x < std::min(end, 1e7); x += 6) {
        double bpm = s.back().bpm;
        for (const PClip* c : clips) if (c->t < x + 6 && c->t + c->d > x) bpm = std::round((20 + (double)curve(p.autos[(size_t)c->ref].pts, x - c->t + c->off) * 280) * 100) / 100;
        if (bpm == s.back().bpm) continue;
        if (x == s.back().tick) s.back().bpm = bpm;
        else s.push_back({ x, s.back().sec + (x - s.back().tick) * 60 / (s.back().bpm * kPPQ), bpm });
    }
}
double TempoMap::seconds(double t) const {
    const auto it = std::upper_bound(s.begin() + 1, s.end(), t, [](double x, const Seg& g) { return x < g.tick; }) - 1;
    return it->sec + (t - it->tick) * 60 / (it->bpm * kPPQ);
}
double TempoMap::tick(double sec) const {
    const auto it = std::upper_bound(s.begin() + 1, s.end(), sec, [](double x, const Seg& g) { return x < g.sec; }) - 1;
    return it->tick + (sec - it->sec) * it->bpm * kPPQ / 60;
}
double TempoMap::bpm(double t) const { return (std::upper_bound(s.begin() + 1, s.end(), t, [](double x, const Seg& g) { return x < g.tick; }) - 1)->bpm; }

/* ---- clips ---- */
static constexpr double kStepTicks = 6;
static double speedAt(const PEnv& e, double t) { return clipParams()[2].denorm(curve(e.pts, t)); }
/** integral of the speed curve over [a, b], which must not contain a curve point: three point Gauss, so that a cut clip integrates like the whole one */
static double area(const PEnv& e, double a, double b) {
    const double m = (a + b) / 2, h = (b - a) / 2, d = h * .7745966692414834;
    return h / 9 * (5 * speedAt(e, m - d) + 8 * speedAt(e, m) + 5 * speedAt(e, m + d));
}
/** the next place where the integral is split: the step grid and every curve point */
static double nextNode(const PEnv& e, double t, double origin) {     // origin: song tick of the clip start, the grid is the song's
    double n = (std::floor((origin + t) / kStepTicks + 1e-9) + 1) * kStepTicks - origin;
    const auto it = std::upper_bound(e.pts.begin(), e.pts.end(), t + 1e-9, [](double x, const PAutoPoint& p) { return x < p.t; });
    if (it != e.pts.end()) n = std::min(n, it->t);
    return n;
}
ClipTime::ClipTime(const Project& p, const PClip& clip, const TempoMap& m) : c(&clip), map(&m), speed(clipEnv(clip, "speed")) {
    const auto i = p.songs.find(clip.sample);
    if (clip.warp && i != p.songs.end() && i->second.bpm > 0) { song = &i->second; beat0 = beatAt(*song, 0); }
    if (song && clip.reverse) if (const SamplePtr file = p.sample(clip.sample)) { mirror = file->seconds(); mirrorBeat = beatAt(*song, mirror); }
    spt = 60 / (m.bpm(clip.t) * kPPQ);
    rate = clip.rate > 0 ? clip.rate : 1;
    if (!song && !clip.stretch) rate *= std::exp2(clip.pitch / 12.0);
    if (!speed) return;
    const double end = std::min(clip.d + 2 * kStepTicks, 1.2e6);
    node.push_back(0); sum.push_back(0); secs.push_back(0);
    for (double t = 0; t < end;) {
        const double n = nextNode(*speed, t, clip.t), a = area(*speed, t, n);
        sum.push_back(sum.back() + a); secs.push_back(secs.back() + a * 60 / (m.bpm(clip.t + (t + n) / 2) * kPPQ)); node.push_back(n); t = n;
    }
}
double ClipTime::integral(const std::vector<double>& table, double t, bool seconds) const {
    const size_t k = (size_t)(std::upper_bound(node.begin(), node.end(), t) - node.begin()) - 1;
    double x = node[k], o = table[k];
    while (x < t) {                                                    // more than one step only past the end of the table
        const double n = std::min(t, nextNode(*speed, x, c->t)); o += area(*speed, x, n) * (seconds ? 60 / (map->bpm(c->t + (x + n) / 2) * kPPQ) : 1); x = n;
    }
    return o;
}
double ClipTime::progress(double t) const { return !speed || t <= 0 ? t : integral(sum, t, false); }
double ClipTime::source(double t) const {
    // reversed: the same grid read from the end. off counts beats from the start of the reversed file, whole beats stay whole
    if (song && mirror > 0) return mirror - secAt(*song, mirrorBeat - (c->off + progress(t) * rate) / kPPQ);
    if (song) return secAt(*song, beat0 + (c->off + progress(t) * rate) / kPPQ);
    // unwarped: speed is integrated over time, so that a cut clip reads the same as the whole one under any tempo
    const double sec = map->constant() ? progress(t) * spt : !speed || t <= 0 ? map->seconds(c->t + t) - map->seconds(c->t) : integral(secs, t, true);
    return (c->off * spt + sec) * rate;
}
double clipProgress(const PClip& c, double t) {
    const PEnv* e = clipEnv(c, "speed"); if (!e || t <= 0) return t;
    double o = 0; const double end = std::min(t, 1.2e6); for (double x = 0; x < end;) { const double n = std::min(end, nextNode(*e, x, c.t)); o += area(*e, x, n); x = n; }
    return o;
}
double songSeconds(const Project& p, double a, double b) { const TempoMap m(p); return b > a ? m.seconds(b) - m.seconds(a) : 0; }
double tempoAt(const Project& p, double t) { return TempoMap(p).bpm(t); }
double clipSource(const Project& p, const PClip& c, double t) { const TempoMap m(p); return ClipTime(p, c, m).source(t); }
}
