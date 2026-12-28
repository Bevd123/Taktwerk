// Every trick is built from one primitive: slice() takes a part of a clip so that it sounds as it did inside the clip.
#include "tk/remix.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <set>
#include "tk/dsp.h"
#include "tk/ops.h"
namespace tk::remix {
namespace {
using V = std::vector<int64_t>;
using Pts = std::vector<PAutoPoint>;
constexpr double kEps = 1e-4;          // ticks
constexpr double kDeclick = .003;      // seconds
constexpr int kMaxPieces = 4096;

PClip* find(Project& p, int64_t u) { for (auto& c : p.clips) if (c.uid == u) return &c; return nullptr; }
double end(const PClip& c) { return c.t + c.d; }

/** what time mapping needs from a project; asking the full one would copy and compile every clip each time */
Project timeBase(const Project& p) {
    Project t; t.tempo = p.tempo; t.sigN = p.sigN; t.sigD = p.sigD; t.autos = p.autos; t.tracks = p.tracks; t.songs = p.songs;
    for (const auto& c : p.clips) if (c.type == PClip::Auto) t.clips.push_back(c);
    return t;
}

/* ---- curves ---- */
// "tx:" entries are notes of the transition tools, not curves: they stay, unchanged, on the one clip that keeps the uid
void dropRecords(PClip& c) { std::erase_if(c.env, isRecord); }
struct Curve {
    PAuto a;
    explicit Curve(const Pts& pts) { a.pts = pts; a.len = pts.empty() ? 0 : pts.back().t; }
    double operator()(double t) const { return a.value(t); }
};
void addPoint(Pts& o, const PAutoPoint& q) {                                              // a repeated point is replaced by the later one, which carries the shape
    if (!o.empty() && std::abs(o.back().t - q.t) < 1e-9 && std::abs(o.back().v - q.v) < 1e-7f) { const double t = o.back().t; o.back() = q; o.back().t = t; }
    else o.push_back(q);
}
/** straight lines through f on [a, b], both ends included */
template <class F, class E> void polyline(std::vector<std::pair<double, double>>& o, F&& f, E&& miss, double a, double b, double fa, double fb, int depth) {
    bool fine = depth >= 14 || b - a < .05;
    if (!fine && depth >= 2) { fine = true; for (double x : { .25, .5, .75 }) fine = fine && !miss(f(a + (b - a) * x), fa + (fb - fa) * x); }
    if (fine) { o.push_back({ b, fb }); return; }
    const double m = .5 * (a + b), fm = f(m);
    polyline(o, f, miss, a, m, fa, fm, depth + 1); polyline(o, f, miss, m, b, fm, fb, depth + 1);
}
/** speed is integrated into the song position, so here the straight lines must have the same area as the curve, not only nearly the same values:
 *  inner points are moved by a twelfth of their second difference, and the spacing halves until the areas agree */
std::vector<std::pair<double, double>> integralLine(const Curve& f, double a, double b) {
    double area = 0; const int fine = (int)std::min(200000.0, std::ceil((b - a) * 16)) + 1; const double w = (b - a) / fine;
    for (int i = 0; i < fine; i++) { const double m = a + (i + .5) * w, d = w * .3872983346207417; area += w / 18 * (5 * f(m - d) + 8 * f(m) + 5 * f(m + d)); }
    std::vector<std::pair<double, double>> l;
    for (int n = (int)std::min(20000.0, std::ceil((b - a) / 2)) + 1;; n *= 2) {
        const double h = (b - a) / n; std::vector<double> v((size_t)n + 1);
        for (int i = 0; i <= n; i++) v[(size_t)i] = f(i == n ? b : a + i * h);
        l.clear(); double sum = 0;
        for (int i = 0; i <= n; i++) {
            const double y = i == 0 || i == n ? v[(size_t)i] : (double)(float)clampv(v[(size_t)i] - (v[(size_t)i - 1] - 2 * v[(size_t)i] + v[(size_t)i + 1]) / 12, 0.0, 1.0);
            l.push_back({ i == n ? b : a + i * h, y }); sum += (i == 0 || i == n ? .5 : 1) * y * h;
        }
        if (std::abs(sum - area) < 5e-7 || n > 20000) return l;
    }
}
/** the part [a, b] of a curve, moved to 0: same values and shape, a cut curved segment becomes straight lines */
Pts sliceCurve(const Pts& pts, double a, double b, bool speed) {
    Pts o; if (pts.empty()) return o;
    const Curve val(pts); const double len = b - a;
    if (a < pts.front().t || a >= pts.back().t) addPoint(o, { 0, pts.front().t > a ? pts.front().v : pts.back().v, 0, false, false });
    for (size_t i = 0; i + 1 < pts.size(); i++) {
        const PAutoPoint &p = pts[i], &q = pts[i + 1];
        if (!(q.t > p.t) || q.t <= a || p.t >= b) continue;
        const double x0 = std::max(a, p.t), x1 = std::min(b, q.t); const bool whole = x0 == p.t && x1 == q.t;
        const bool inRange = p.v >= 0 && p.v <= 1 && q.v >= 0 && q.v <= 1;
        if (whole) { addPoint(o, { x0 - a, p.v, p.c, p.hold, p.smooth }); addPoint(o, { x1 - a, q.v, q.c, q.hold, q.smooth }); }
        else if (p.hold) { const float v = (float)val(x0); addPoint(o, { x0 - a, v, 0, true, false }); addPoint(o, { x1 - a, x1 == q.t ? q.v : v, 0, false, false }); }
        else if (p.c == 0 && !p.smooth && inRange) { addPoint(o, { x0 - a, (float)val(x0), 0, false, false }); addPoint(o, { x1 - a, x1 == q.t ? q.v : (float)val(x1), 0, false, false }); }
        else {
            const double top = x1 == q.t ? std::nextafter(x1, x0) : x1;                    // the value towards a jump, not after it
            std::vector<std::pair<double, double>> l; const double v0 = val(x0);
            l.push_back({ x0, v0 });
            if (speed) l = integralLine(val, x0, top);
            else polyline(l, val, [](double u, double w) { return std::abs(u - w) > 1e-5; }, x0, top, v0, val(top), 0);
            for (auto& [x, v] : l) addPoint(o, { (x == top ? x1 : x) - a, (float)v, 0, false, false });
        }
    }
    if (o.empty()) addPoint(o, { 0, (float)val(a), 0, false, false });
    if (o.back().t < len - 1e-9) addPoint(o, { len, o.back().v, 0, false, false });
    return o;
}
/** a curve on [0, len] played backwards */
Pts mirror(const Pts& pts, double len) {
    Pts o; if (pts.size() < 2) return pts;
    for (size_t i = pts.size() - 1; i-- > 0;) {
        const PAutoPoint &p = pts[i], &q = pts[i + 1];
        const PAutoPoint first { len - q.t, p.hold ? p.v : q.v, -p.c, p.hold, p.smooth }, last { len - p.t, p.v, 0, false, false };
        if (q.t > p.t) { addPoint(o, first); addPoint(o, last); }
    }
    return o;
}

/* ---- fades ---- */
double fadeGain(const PClip& c, double t) {
    auto shaped = [&](double x) { x = clampv(x, 0.0, 1.0); return c.fadeShape == 1 && x < 1 ? std::sin(x * (double)kPi / 2) : x; };
    double g = 1;
    if (c.fadeIn > 0) g = shaped(t / c.fadeIn);
    if (c.fadeOut > 0) g = std::min(g, shaped((c.d - t) / c.fadeOut));
    return g;
}
/** gain curve for [a, b] of clip c that contains its own curve and the fades */
Pts bakedGain(const PClip& c, double a, double b) {
    const ParamDef& d = *clipParam("gain"); const PEnv* e = clipEnv(c, "gain"); const Curve own(e ? e->pts : Pts());
    auto norm = [&](double t) {
        const double db = (e ? (double)d.denorm((float)own(t)) : (double)d.def) + 20 * std::log10(std::max(1e-6, fadeGain(c, t)));
        return (double)d.norm((float)clampv(db, (double)d.min, (double)d.max));
    };
    auto amp = [&](double n) { return std::pow(10.0, (d.min + n * (d.max - d.min)) / 20); };
    std::vector<double> br { a, b, c.fadeIn, c.d - c.fadeOut };
    if (c.fadeIn + c.fadeOut > c.d && c.fadeIn > 0) br.push_back(c.d * c.fadeIn / (c.fadeIn + c.fadeOut));       // where the two fades cross
    if (e) for (auto& q : e->pts) br.push_back(q.t);
    std::sort(br.begin(), br.end());
    Pts o; double x = a;
    for (double y : br) {
        if (y <= x + 1e-6 || y > b) continue;
        const double in = x + 1e-7, out = y - 1e-7, f0 = norm(in), f1 = norm(out);
        std::vector<std::pair<double, double>> l { { in, f0 } };
        polyline(l, norm, [&](double u, double w) { return std::abs(amp(u) - amp(w)) > 3e-5; }, in, out, f0, f1, 0);
        for (auto& [t, v] : l) addPoint(o, { (t == in ? x : t == out ? y : t) - a, (float)v, 0, false, false });
        x = y;
    }
    return o;
}

/* ---- the primitive ---- */
/** off so that the clip starts at `target` seconds of the source */
double offFor(const Project& tb, PClip c, double target, double guess) {
    auto at = [&](double off) { c.off = off; return clipSource(tb, c, 0); };
    double x0 = guess, x1 = guess + 4 * kPPQ, f0 = at(x0) - target, f1 = at(x1) - target;
    for (int i = 0; i < 24 && std::abs(f0) > 1e-9 && std::abs(f1 - f0) > 1e-12; i++) {        // exact in one step unless warp markers bend the grid
        const double x = x0 - f0 * (x1 - x0) / (f1 - f0); x1 = x0; f1 = f0; x0 = x; f0 = at(x) - target;
    }
    return std::abs(f0) <= std::abs(f1) ? x0 : x1;
}
/** [a, b] (ticks from the clip start) of a clip, placed where it was; keeps the uid */
PClip slice(const Project& tb, const PClip& c, double a, double b) {
    if (a <= 0 && b >= c.d) return c;
    a = std::max(0.0, a); b = std::min(c.d, b);
    PClip o = c; o.t = c.t + a; o.d = b - a;
    if (c.type != PClip::Audio) { o.off = c.off + a; return o; }
    if (a > 0) {
        const auto s = tb.songs.find(c.sample);
        const TempoMap map(tb); const double done = ClipTime(tb, c, map).progress(a);       // the engine's own integral of the speed curve
        if (c.warp && s != tb.songs.end() && s->second.bpm > 0) o.off = c.off + done * c.rate;
        else if (map.constant()) o.off = c.off + done;                                    // exact: the engine compares the two sides of a joint
        else o.off = offFor(tb, o, clipSource(tb, c, a), c.off + a);
    }
    for (auto& e : o.env) if (!isRecord(e)) e.pts = sliceCurve(e.pts, a, b, e.param == "speed");
    // fades stay fades if each one lies completely inside or outside the part
    const double fi = c.fadeIn > 0 ? c.fadeIn : 0, fo = c.fadeOut > 0 ? c.fadeOut : 0;
    const bool inOk = fi == 0 || a >= fi - kEps || (a == 0 && b >= fi - kEps), outOk = fo == 0 || b <= c.d - fo + kEps || (b == c.d && a <= c.d - fo + kEps);
    if (inOk && outOk) { o.fadeIn = a == 0 ? c.fadeIn : 0; o.fadeOut = b == c.d ? c.fadeOut : 0; return o; }
    o.fadeIn = o.fadeOut = 0;
    ops::setEnv(o, "gain", bakedGain(c, a, b));
    return o;
}
/** the same sound at another time (tempo automation may be different there) */
void moveTo(const Project& tb, PClip& c, double t) {
    if (std::abs(t - c.t) < 1e-9) return;
    if (c.type != PClip::Audio || c.warp) { c.t = t; return; }
    const double src = clipSource(tb, c, 0); c.t = t; c.off = offFor(tb, c, src, c.off);
}

/* ---- joints ---- */
/** seconds of the sample as it lies in the file, whatever direction the clip plays */
double heard(const Project& p, const Project& tb, const PClip& c, double t) {
    const double v = clipSource(tb, c, t); if (!c.reverse) return v;
    const auto s = p.sample(c.sample); if (!s) return v;
    PClip q = c; q.env.clear(); q.off = 0;
    return clipSource(tb, q, 0) > s->seconds() * .5 ? v : s->seconds() - v;               // cliptime may count in the file or in the turned copy
}
bool continues(const Project& p, const Project& tb, const PClip& a, const PClip& b) {
    if (a.sample != b.sample || a.reverse != b.reverse || a.warp != b.warp || a.stretch != b.stretch || a.keepPitch != b.keepPitch || a.rate != b.rate || a.pitch != b.pitch || a.gain != b.gain || a.insert != b.insert || a.mute != b.mute) return false;
    if (fadeGain(a, a.d) < 1 || fadeGain(b, 0) < 1) return false;
    for (const auto& d : clipParams()) if (std::abs(envReal(a, d.id, a.d) - envReal(b, d.id, 0)) > (d.max - d.min) * 1e-4f) return false;
    return std::abs(clipSource(tb, a, a.d) - clipSource(tb, b, 0)) < 2e-5 && std::abs(heard(p, tb, a, a.d) - heard(p, tb, b, 0)) < 2e-5;
}
double declickTicks(const Project& tb, double at) { return kDeclick * tempoAt(tb, std::max(0.0, at)) * kPPQ / 60; }
struct Edges { std::set<int64_t> head, tail; };                                           // clip edges an edit has made or moved
/** every such edge either runs on seamlessly or gets a short fade, together with the edge that touches it */
void finishJoints(Project& p, const Project& tb, const Edges& e) {
    auto neighbour = [&](const PClip& c, bool before) -> PClip* {
        for (auto& o : p.clips) if (o.uid != c.uid && o.type == PClip::Audio && o.track == c.track && std::abs(before ? end(o) - c.t : o.t - end(c)) < kEps) return &o;
        return nullptr;
    };
    auto fade = [&](PClip& c, bool in) { double& f = in ? c.fadeIn : c.fadeOut; f = std::max(f, std::min(declickTicks(tb, in ? c.t : end(c)), c.d / 2)); };
    std::vector<std::pair<PClip*, PClip*>> seamless;                                     // the engine plays these on; no fades
    auto joint = [&](PClip* a, PClip* b) {
        if (a && b && continues(p, tb, *a, *b)) { seamless.push_back({ a, b }); return; }
        if (a) fade(*a, false);
        if (b) fade(*b, true);
    };
    for (auto u : e.head) if (PClip* c = find(p, u); c && c->type == PClip::Audio) joint(neighbour(*c, true), c);
    for (auto u : e.tail) if (PClip* c = find(p, u); c && c->type == PClip::Audio) if (PClip* n = neighbour(*c, false); !n || !e.head.count(n->uid)) joint(c, n);
    std::sort(seamless.begin(), seamless.end(), [](const auto& x, const auto& y) { return x.second->t < y.second->t; });
    for (auto& [a, b] : seamless) b->t = end(*a);                                         // to the last bit, in time order
}

/* ---- rearranging the clips of a group ---- */
bool hits(const PClip& a, const PClip& b) { return a.track == b.track && a.t < end(b) - kEps && b.t < end(a) - kEps; }
/** collects the new clips of every member, then puts them in place of the old ones */
struct Edit {
    Project& p; Project tb; V ids; std::map<int64_t, std::vector<PClip>> out; Edges edges;
    Edit(Project& pr, int64_t clip) : p(pr), tb(timeBase(pr)) { if (find(pr, clip)) ids = members(pr, clip); }
    /** adds a part; the first part of a member keeps its uid */
    PClip& add(int64_t owner, PClip c) { auto& l = out[owner]; c.uid = l.empty() ? owner : newUid(); if (!l.empty()) dropRecords(c); l.push_back(std::move(c)); return l.back(); }
    void mark(const PClip& c, bool head, bool tail) { if (head) edges.head.insert(c.uid); if (tail) edges.tail.insert(c.uid); }
    void commit() {
        std::vector<PClip> n; n.reserve(p.clips.size());
        for (auto& c : p.clips) { auto i = out.find(c.uid); if (i == out.end()) n.push_back(std::move(c)); else for (auto& q : i->second) n.push_back(std::move(q)); }
        p.clips = std::move(n); finishJoints(p, tb, edges);
    }
};
/** true if a new clip lies on a clip that is not part of the edit (and did not already before) */
bool collides(const Edit& e, const std::vector<PClip>& others) {
    for (const auto& [owner, l] : e.out) {
        const PClip* was = nullptr; for (const auto& c : e.p.clips) if (c.uid == owner) was = &c;
        for (const auto& q : l) for (const auto& o : others) if (hits(q, o) && !(was && hits(*was, o))) return true;
    }
    return false;
}
/** members cut into head, range and tail. body(clip, x0, x1) adds the new content for its part of the range */
template <class F> void eachInRange(Edit& e, double from, double to, double tailShift, F&& body) {
    for (const auto id : e.ids) {
        const PClip c = *find(e.p, id);
        if (end(c) <= from + kEps) continue;                                              // ends before the range
        if (c.t >= to - kEps) { if (tailShift != 0) { PClip q = c; moveTo(e.tb, q, c.t + tailShift); e.add(id, std::move(q)); } continue; }
        const double x0 = std::max(from, c.t), x1 = std::min(to, end(c)), least = kMinTicks - kEps;   // shorter leftovers are dropped
        e.out[id];                                                                        // the member is replaced even if nothing is left
        if (x0 - c.t >= least) e.mark(e.add(id, slice(e.tb, c, 0, x0 - c.t)), false, true);
        if (x1 - x0 >= least) body(c, x0, x1);
        if (end(c) - x1 >= least) { PClip q = slice(e.tb, c, x1 - c.t, c.d); moveTo(e.tb, q, x1 + tailShift); e.mark(e.add(id, std::move(q)), true, false); }
    }
}
/** the part of member c inside [a, b], moved by `shift` ticks. false if it has nothing there */
bool place(Edit& e, const PClip& c, double a, double b, double shift, V& made) {
    a = std::max(a, c.t); b = std::min(b, end(c));
    if (b - a < kMinTicks - kEps) return false;
    PClip q = slice(e.tb, c, a - c.t, b - c.t); moveTo(e.tb, q, a + shift);
    PClip& n = e.add(c.uid, std::move(q)); e.mark(n, true, true); made.push_back(n.uid);
    return true;
}
bool validRange(double from, double to) { return std::isfinite(from) && std::isfinite(to) && to - from >= kMinTicks; }
std::vector<PClip> otherClips(const Edit& e) { std::vector<PClip> o; for (const auto& c : e.p.clips) if (std::find(e.ids.begin(), e.ids.end(), c.uid) == e.ids.end()) o.push_back(c); return o; }

std::string freshGroup() { return ops::freshId("g"); }
/** first track from `from` on where [t, t + d] is free and which is muted and soloed like `like` */
int trackFor(const Project& p, double t, double d, int from, int like) {
    const bool m = like < (int)p.tracks.size() && p.tracks[(size_t)like].mute, s = like < (int)p.tracks.size() && p.tracks[(size_t)like].solo;
    for (int i = from;; i++) {
        i = ops::freeTrack(p, t, d, i);
        if (i >= (int)p.tracks.size()) return i;
        const auto& k = p.tracks[(size_t)i];
        if (k.mute == m && k.solo == s) return i;
        if (std::none_of(p.clips.begin(), p.clips.end(), [&](const PClip& c) { return c.track == i; })) return i;
    }
}
void claimTrack(Project& p, int track, int like) {                                       // an empty track takes over mute and solo
    ops::growTracks(p, track + 1);
    if (like < (int)p.tracks.size() && std::none_of(p.clips.begin(), p.clips.end(), [&](const PClip& c) { return c.track == track; })) { p.tracks[(size_t)track].mute = p.tracks[(size_t)like].mute; p.tracks[(size_t)track].solo = p.tracks[(size_t)like].solo; }
}
int freeInsert(Project& p) {
    for (int i = 1; i < (int)p.inserts.size(); i++) {
        const auto& m = p.inserts[(size_t)i];
        if (m.name != "Insert " + std::to_string(i) || m.mute || m.solo || m.vol != .8f || m.pan != 0 || m.width != 1 || m.eqL != 0 || m.eqM != 0 || m.eqH != 0 || m.xside != 0 || !(m.sends == std::map<int, float> { { 0, .8f } })) continue;
        bool used = std::any_of(m.fx.begin(), m.fx.end(), [](const PFx& f) { return !f.type.empty(); });
        for (const auto& c : p.channels) used |= c.insert == i;
        for (const auto& c : p.clips) used |= c.type == PClip::Audio && c.insert == i;
        for (const auto& o : p.inserts) used |= o.sends.count(i) > 0;
        for (const auto& a : p.autos) used |= a.target.rfind("mx/" + std::to_string(i) + "/", 0) == 0;
        if (!used) return i;
    }
    return ops::addInsert(p);
}
}

std::vector<int64_t> members(const Project& p, int64_t u) {
    std::string g; for (auto& c : p.clips) if (c.uid == u) g = c.group;
    V o; for (auto& c : p.clips) if (c.uid == u || (!g.empty() && c.group == g)) o.push_back(c.uid);
    return o;
}
void group(Project& p, const V& ids) {
    V all; for (auto u : ids) for (auto m : members(p, u)) if (std::find(all.begin(), all.end(), m) == all.end()) all.push_back(m);
    if (all.size() < 2) return;
    const auto g = freshGroup(); for (auto u : all) find(p, u)->group = g;
}
void ungroup(Project& p, int64_t clip) { for (auto u : members(p, clip)) find(p, u)->group.clear(); }

std::vector<int64_t> cut(Project& p, int64_t clip, const std::vector<double>& ticks) {
    Edit e(p, clip); V made; std::vector<double> at;
    for (double t : ticks) if (std::isfinite(t)) at.push_back(t);
    std::sort(at.begin(), at.end());
    for (const auto id : e.ids) {
        const PClip c = *find(p, id); std::vector<double> x { 0 };
        for (double t : at) if (t - c.t - x.back() >= kMinTicks - kEps && end(c) - t >= kMinTicks - kEps && (int)x.size() < kMaxPieces) x.push_back(t - c.t);
        if (x.size() < 2) continue;
        x.push_back(c.d);
        for (size_t i = 0; i + 1 < x.size(); i++) {
            const PClip& n = e.add(id, slice(e.tb, c, x[i], x[i + 1]));
            e.mark(n, i > 0, i + 2 < x.size()); if (i) made.push_back(n.uid);
        }
    }
    if (!made.empty()) e.commit();
    return made;
}
std::vector<int64_t> cutGrid(Project& p, int64_t clip, double step) {
    const PClip* c = find(p, clip); if (!c || !(step >= kMinTicks)) return {};
    double a = c->t, b = end(*c); for (auto u : members(p, clip)) { const PClip& m = *find(p, u); a = std::min(a, m.t); b = std::max(b, end(m)); }
    std::vector<double> at; for (double k = std::floor(a / step) + 1; k * step < b && (int)at.size() < kMaxPieces; k++) at.push_back(k * step);
    return cut(p, clip, at);
}

std::vector<int64_t> stutter(Project& p, int64_t clip, double from, double to, double step) {
    if (!validRange(from, to) || !(step >= kMinTicks) || (to - from) / step > kMaxPieces) return {};
    Edit e(p, clip); V made;
    eachInRange(e, from, to, 0, [&](const PClip& c, double, double) {
        for (int k = 0; from + k * step < to - kMinTicks + kEps; k++) place(e, c, from, from + std::min(step, to - from - k * step), k * step, made);
    });
    if (made.empty() || collides(e, otherClips(e))) return {};
    e.commit(); return made;
}
std::vector<int64_t> reverseRange(Project& p, int64_t clip, double from, double to) {
    if (!validRange(from, to)) return {};
    Edit e(p, clip); V made;
    for (auto u : e.ids) if (const PClip& c = *find(p, u); c.type != PClip::Audio || !p.sample(c.sample)) return {};        // only sound can be turned round
    eachInRange(e, from, to, 0, [&](const PClip& c, double x0, double x1) {
        const PClip f = slice(e.tb, c, x0 - c.t, x1 - c.t); PClip r = f;
        r.reverse = !f.reverse;
        for (auto& v : r.env) if (v.param == "speed") v.pts = mirror(v.pts, f.d);
        const double target = heard(p, e.tb, f, f.d); const auto s = p.sample(c.sample);
        PClip q = r; q.env.clear(); q.off = 0;
        const bool turned = !(clipSource(e.tb, q, 0) > s->seconds() * .5);
        r.t = from + to - x1;                                                             // mirrored inside the range
        r.off = offFor(e.tb, r, r.reverse && turned ? s->seconds() - target : target, r.off);
        PClip& n = e.add(c.uid, std::move(r)); e.mark(n, true, true); made.push_back(n.uid);
    });
    if (made.empty() || collides(e, otherClips(e))) return {};
    e.commit(); return made;
}
std::vector<int64_t> shuffle(Project& p, int64_t clip, double from, double to, double step, unsigned seed) {
    if (!validRange(from, to) || !(step >= kMinTicks) || (to - from) / step > kMaxPieces) return {};
    const int n = (int)std::floor((to - from) / step + 1e-9); if (n < 3) return {};
    // own shuffle: the standard one gives other orders on other compilers
    std::mt19937 rng(seed); std::vector<int> perm((size_t)n);
    for (int tries = 0;; tries++) {
        for (int i = 0; i < n; i++) perm[(size_t)i] = i;
        for (int i = n - 1; i > 1; i--) std::swap(perm[(size_t)i], perm[1 + (size_t)(rng() % (unsigned)i)]);       // slot 0 stays
        bool ok = true; int moved = 0; for (int i = 0; i < n; i++) { if (i && perm[(size_t)i] == perm[(size_t)i - 1] + 1) ok = false; moved += perm[(size_t)i] != i; }
        if (ok && moved) break;
        if (tries > 10000) return {};
    }
    Edit e(p, clip); V made;
    eachInRange(e, from, to, 0, [&](const PClip& c, double, double) {
        for (int j = 0; j < n; j++) { const int i = perm[(size_t)j]; place(e, c, from + i * step, from + (i + 1) * step, (j - i) * step, made); }
        if (to - (from + n * step) >= kMinTicks) place(e, c, from + n * step, to, 0, made);
    });
    if (made.empty() || collides(e, otherClips(e))) return {};
    e.commit(); return made;
}
std::vector<int64_t> repeat(Project& p, int64_t clip, double from, double to, int times) {
    if (!validRange(from, to) || times < 2 || times > 1024) return {};
    const double len = to - from, add = (times - 1) * len;
    Edit e(p, clip); V made;
    eachInRange(e, from, to, add, [&](const PClip& c, double, double) {
        for (int k = 0; k < times; k++) place(e, c, from, to, k * len, made);
    });
    if (made.empty()) return {};
    auto others = otherClips(e);
    std::set<int> push;                                                                   // tracks where a later clip is in the way
    for (const auto& [owner, l] : e.out) for (const auto& q : l) for (const auto& o : others) if (o.t >= to - kEps && hits(q, o)) push.insert(o.track);
    for (auto& o : others) if (push.count(o.track) && o.t >= to - kEps) moveTo(e.tb, o, o.t + add);
    if (collides(e, others)) return {};
    for (const auto& o : others) if (PClip* c = find(p, o.uid)) *c = o;
    e.commit(); return made;
}
std::vector<int64_t> removeRange(Project& p, int64_t clip, double from, double to, bool closeGap) {
    if (!validRange(from, to)) return {};
    Edit e(p, clip); V made;
    eachInRange(e, from, to, closeGap ? from - to : 0, [](const PClip&, double, double) {});
    if (e.out.empty() || (closeGap && collides(e, otherClips(e)))) return {};
    for (const auto& [owner, l] : e.out) for (const auto& q : l) if (e.edges.head.count(q.uid)) made.push_back(q.uid);
    e.commit(); return made;
}

std::vector<int64_t> toParts(Project& p, int64_t clip, const st::Parts& parts) {
    PClip* found = find(p, clip); if (!found || found->type != PClip::Audio) return {};
    const PClip c = *found;
    struct Part { SamplePtr s; const char* name; const char* color; };
    std::vector<Part> list;
    for (const Part& q : { Part { parts.drums, "Drums", ops::kPalette[0] }, Part { parts.bass, "Bass", ops::kPalette[5] }, Part { parts.voice, "Gesang", ops::kPalette[2] }, Part { parts.rest, "Rest", ops::kPalette[7] } }) {
        if (!q.s) continue;
        float peak = 0; for (const auto& ch : q.s->ch) for (float v : ch) peak = std::max(peak, std::abs(v));
        if (peak > 1e-5f) list.push_back(q);
    }
    if (list.empty()) return {};
    const auto orig = p.sample(c.sample); const std::string title = orig && !orig->name.empty() ? orig->name : c.sample;
    const auto song = p.songs.find(c.sample); const bool hasSong = song != p.songs.end(); const PSong keep = hasSong ? song->second : PSong();
    const std::string g = c.group.empty() ? freshGroup() : c.group;
    p.clips.erase(p.clips.begin() + (found - p.clips.data()));
    V made; int from = c.track;
    for (const auto& q : list) {
        auto named = std::make_shared<Sample>(*q.s); named->name = title + " \xc2\xb7 " + q.name; named->id = ops::freshId("s");
        PClip n = c; n.uid = newUid(); dropRecords(n); n.sample = ops::addSample(p, named); n.group = g; n.color = q.color;
        if (hasSong) p.songs[n.sample] = keep;
        n.track = trackFor(p, c.t, c.d, from, c.track); from = n.track + 1;
        const bool empty = std::none_of(p.clips.begin(), p.clips.end(), [&](const PClip& o) { return o.track == n.track; });
        claimTrack(p, n.track, c.track);
        if (empty && p.tracks[(size_t)n.track].name == "Spur " + std::to_string(n.track + 1)) { p.tracks[(size_t)n.track].name = q.name; p.tracks[(size_t)n.track].color = q.color; }
        n.insert = freeInsert(p);
        PInsert& m = p.inserts[(size_t)n.insert]; m.name = q.name; m.color = q.color; m.sends.clear(); m.sends[c.insert >= 0 && c.insert < (int)p.inserts.size() ? c.insert : 0] = .8f;      // .8 = unity
        made.push_back(n.uid); p.clips.push_back(std::move(n));
    }
    return made;
}

void keepOnly(Project& p, int64_t clip) { const PClip* c = find(p, clip); if (!c) return; const int tr = c->track; for (auto u : members(p, clip)) { PClip& m = *find(p, u); m.mute = m.track != tr; } }
void unmuteGroup(Project& p, int64_t clip) { for (auto u : members(p, clip)) find(p, u)->mute = false; }

bool moveGroup(Project& p, int64_t clip, double ticks, int tracks) {
    Edit e(p, clip); if (e.ids.empty() || !std::isfinite(ticks)) return false;
    int bottom = 0;
    for (auto u : e.ids) {
        PClip c = *find(p, u); if (c.t + ticks < -kEps || c.track + tracks < 0 || c.track + tracks >= 10000) return false;
        moveTo(e.tb, c, std::max(0.0, c.t + ticks)); c.track += tracks; bottom = std::max(bottom, c.track); e.add(u, std::move(c));
    }
    if (collides(e, otherClips(e))) return false;
    ops::growTracks(p, bottom + 1);
    for (auto& [u, l] : e.out) *find(p, u) = l[0];
    return true;
}
std::vector<int64_t> duplicateGroup(Project& p, int64_t clip, double at) {
    if (!find(p, clip) || !(at >= 0)) return {};
    const auto ids = members(p, clip); const Project tb = timeBase(p);
    double first = 1e300; int top = 1 << 30, bottom = 0; for (auto u : ids) { const PClip& c = *find(p, u); first = std::min(first, c.t); top = std::min(top, c.track); bottom = std::max(bottom, c.track); }
    std::vector<PClip> copy; for (auto u : ids) { PClip c = *find(p, u); c.uid = newUid(); moveTo(tb, c, c.t - first + at); copy.push_back(std::move(c)); }
    int shift = 0;
    auto blocked = [&] { for (const auto& c : copy) for (const auto& o : p.clips) if (c.track + shift == o.track && c.t < end(o) - kEps && o.t < end(c) - kEps) return true; return false; };
    if (blocked()) for (shift = bottom - top + 1; blocked(); shift++) {}
    ops::regroup(copy);
    V made; for (auto& c : copy) { const int was = c.track; claimTrack(p, was + shift, was); c.track = was + shift; made.push_back(c.uid); p.clips.push_back(std::move(c)); }
    return made;
}

std::vector<int64_t> toSlicer(Project& p, int64_t clip, double step) {
    const PClip* found = find(p, clip); if (!found || found->type != PClip::Audio || found->reverse || !(step >= kStep / 4.0)) return {};
    const PClip c = *found; const auto s = p.sample(c.sample); if (!s || s->frames() < 2) return {};
    const Project tb = timeBase(p); const int n = (int)std::min(64.0, std::ceil(c.d / step - 1e-9));
    std::string slices; for (int i = 0; i <= n; i++) { char b[32]; const double x = clampv(clipSource(tb, c, std::min(c.d, i * step)) / s->seconds(), 0.0, 1.0); std::snprintf(b, sizeof b, "%.10g", x); for (char* q = b; *q; q++) if (*q == ',') *q = '.'; slices += (i ? "," : "") + std::string(b); }
    std::string id = c.sample; if (!p.samples.count(id) && !builtinSamples().get(id)) id = ops::addSample(p, s);
    const int ch = ops::addChannel(p, "slicer"); if (ch < 0) return {};
    // the slicer plays at .3 of the sample (about -10 dB): full velocity and channel volume, the rest on an insert of its own
    const int ins = freeInsert(p); PInsert& m = p.inserts[(size_t)ins]; m.name = "Slices"; m.sends.clear(); m.sends[c.insert >= 0 && c.insert < ins ? c.insert : 0] = .8f;
    const double have = .3 * std::pow(1 / .8, 1.4) * std::pow(1 / .8, 2.5); m.vol = (float)clampv(.8 * std::pow(std::max(0.0, (double)c.gain) / have, .4), 0.0, 1.0);
    PChannel& k = p.channels[(size_t)ch]; k.name = (s->name.empty() ? std::string("Song") : s->name) + " Slices"; k.insert = ins; k.vol = 1; k.data = "{\"sample\":\"" + id + "\",\"slices\":[" + slices + "]}";
    const ModuleDef& def = Defs::get().instruments.at("slicer"); auto set = [&](const char* name, float v) { if (const int i = def.index(name); i >= 0) k.params[(size_t)i] = v; };
    const double played = (clipSource(tb, c, std::min(c.d, step)) - clipSource(tb, c, 0)) / std::max(1e-9, songSeconds(tb, c.t, c.t + std::min(c.d, step)));       // source seconds per second
    set("fit", 0); set("one", 0); set("tune", (float)(12 * std::log2(std::max(.01, played))));
    const int pat = ops::addPattern(p, k.name); PPattern& q = p.patterns[(size_t)pat]; q.len = c.d;
    for (int i = 0; i < n; i++) q.notes[(size_t)ch].push_back({ i * step, std::min(step, c.d - i * step), (float)(60 + i), 1.f, 0, 0, false, false, false, newUid() });
    PClip o {}; o.type = PClip::Pattern; o.track = c.track; o.ref = pat; o.t = c.t; o.d = c.d; o.off = 0; o.gain = 1; o.rate = 1; o.uid = newUid();
    *find(p, clip) = o;
    return { o.uid };
}
}
