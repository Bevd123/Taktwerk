#include "logic/ClipTools.h"
#include <algorithm>
#include <cmath>
#include "tk/dsp.h"
#include "tk/remix.h"

namespace ui::ct {
using tk::PClip; using tk::Project; using tk::PAutoPoint;
static double wrap(double v, double len) { const double r = std::fmod(v, len); return r < 0 ? r + len : r; }
const PClip* find(const Project& p, int64_t u) { for (auto& c : p.clips) if (c.uid == u) return &c; return nullptr; }
PClip* find(Project& p, int64_t u) { for (auto& c : p.clips) if (c.uid == u) return &c; return nullptr; }
double secToTicks(double s, double tempo) { return s * tempo / 60 * tk::kPPQ; }
double clipSpeed(const PClip& c) { return std::max(.05, (c.rate != 0 ? (double)c.rate : 1.0) * (c.stretch ? 1.0 : std::pow(2.0, c.pitch / 12.0))); }
double audioTicks(const Project& p, double sec, const PClip& c) { return secToTicks(sec, p.tempo) / clipSpeed(c); }
double contentLen(const Project& p, const PClip& c) {
    if (c.type == PClip::Pattern) return c.ref >= 0 && c.ref < (int)p.patterns.size() ? p.patLen(p.patterns[(size_t)c.ref]) : p.barTicks();
    if (c.type == PClip::Auto) { const double l = c.ref >= 0 && c.ref < (int)p.autos.size() ? p.autos[(size_t)c.ref].len : 0; return l > 0 ? l : p.barTicks(); }
    const auto s = p.sample(c.sample); const double sec = s && s->frames() ? s->seconds() : 1;
    if (warps(p, c)) { const auto& g = *songOf(p, c); return std::max(1.0, (tk::beatAt(g, sec) - tk::beatAt(g, 0)) * tk::kPPQ / std::max(.01, (double)c.rate)); }
    return std::max(1.0, audioTicks(p, sec, c));
}
const tk::PSong* songOf(const Project& p, const PClip& c) { const auto i = p.songs.find(c.sample); return c.type == PClip::Audio && i != p.songs.end() && i->second.bpm > 0 ? &i->second : nullptr; }
bool warps(const Project& p, const PClip& c) { return c.warp && songOf(p, c); }
double maxLength(const Project& p, const PClip& c) { return warps(p, c) ? contentLen(p, c) - c.off / std::max(.01, (double)c.rate) : contentLen(p, c) - c.off; }

bool setWarp(Project& p, PClip& c, bool on) {
    const auto* g = songOf(p, c); if (!g || c.warp == on) return g != nullptr;
    const tk::TempoMap m(p); const tk::ClipTime now(p, c, m); const double from = now.source(0), to = now.source(c.d);
    if (on) {
        const double first = tk::beatAt(*g, 0), b0 = tk::beatAt(*g, from), b1 = tk::beatAt(*g, to);
        c.warp = true; c.rate = 1; c.off = (b0 - first) * tk::kPPQ; c.d = std::max(6.0, std::round((b1 - b0) * tk::kPPQ));
        const double bpb = std::max(1, g->beatsPerBar), line = c.t + (std::ceil(b0 / bpb - 1e-6) * bpb - b0) * tk::kPPQ, bar = p.barTicks(); double shift = std::round(line / bar) * bar - line; if (c.t + shift < 0) shift += bar;
        c.t += shift;
    } else {
        c.warp = false; c.rate = 1; const double s = clipSpeed(c), spt = 60 / (m.bpm(c.t) * tk::kPPQ); c.off = from / (spt * s); c.d = std::max(6.0, std::round((to - from) / (spt * s)));
    }
    clampFades(c); return true;
}
void setRate(const Project& p, PClip& c, double r) {
    if (!warps(p, c)) return setAudio(p, c, AudioProp::Rate, r);
    r = std::clamp(r, .25, 4.0); const double old = c.rate > 0 ? c.rate : 1; c.rate = (float)r; c.d = std::max(1.0, std::round(std::min(c.d * old / r, maxLength(p, c)))); clampFades(c);
}
double envelopeAt(const PClip& c, double t) {
    double g = 1; if (tk::clipEnv(c, "gain")) { const double db = tk::envReal(c, "gain", t); g = db <= -59.9 ? 0 : std::pow(10.0, db / 20); }
    if (c.fadeIn > 0 && t < c.fadeIn) g *= fadeGain(c.fadeShape, t / c.fadeIn);
    if (c.fadeOut > 0 && t > c.d - c.fadeOut) g *= fadeGain(c.fadeShape, (c.d - t) / c.fadeOut);
    return g;
}
PClip makeClip(const Project& p, PClip::Type type, int ref, const std::string& sample, int track, double t, double d) {
    PClip c {}; c.type = type; c.ref = type == PClip::Audio ? -1 : ref; if (type == PClip::Audio) c.sample = sample; c.track = track; c.t = std::max(0.0, std::round(t)); c.gain = 1; c.rate = 1; c.uid = tk::newUid();
    c.d = d > 0 ? d : std::max(1.0, std::round(contentLen(p, c))); return c;
}
void ensureTracks(Project& p, int n) { tk::ops::growTracks(p, std::min(kMaxTracks, std::max(kMinTracks, n))); }
PClip& addClip(Project& p, PClip c) { ensureTracks(p, c.track + 1); p.clips.push_back(std::move(c)); return p.clips.back(); }
bool overlaps(const Project& p, int track, double t, double d) { for (auto& c : p.clips) if (c.track == track && c.t < t + d && c.t + c.d > t) return true; return false; }

void clampFades(PClip& c) { c.fadeIn = std::clamp(c.fadeIn, 0.0, c.d); c.fadeOut = std::clamp(c.fadeOut, 0.0, c.d - c.fadeIn); }
void resizeLeft(const Project& p, PClip& c, double t, double min) {
    const double end = c.t + c.d; double nt = std::max(0.0, std::min(std::round(t), end - min));
    const double k = warps(p, c) ? std::max(.01, (double)c.rate) : 1;                  // warped offsets count source beats
    if (c.type != PClip::Pattern) nt = std::max(nt, std::ceil(c.t - c.off / k));
    double off = c.off + (nt - c.t) * k; if (c.type == PClip::Pattern) off = wrap(off, contentLen(p, c));
    for (auto& e : c.env) if (!tk::isRecord(e)) for (auto& q : e.pts) q.t -= nt - c.t;
    c.off = off; c.t = nt; c.d = end - nt; if (c.type == PClip::Audio) clampFades(c);
}
void resizeRight(Project& p, PClip& c, double end, double min) {
    double d = std::max(min, std::round(end - c.t));
    if (c.type == PClip::Audio && p.sample(c.sample)) d = std::min(d, std::max(min, std::round(maxLength(p, c))));
    c.d = d; if (c.type == PClip::Audio) clampFades(c);
    if (c.type == PClip::Auto && c.ref >= 0) { auto& a = p.autos[(size_t)c.ref]; a.len = std::max(a.len, c.off + d); }
}
void stretchEdge(const PClip& o, PClip& c, bool left, double dt) {
    const double rate = o.rate != 0 ? o.rate : 1, nd = std::max(12.0, left ? o.d - dt : o.d + dt), k = std::clamp(o.d / nd, .1 / rate, 8 / rate);
    if (left) c.t = std::max(0.0, o.t + o.d - std::round(o.d / k));
    c.rate = (float)((o.stretch ? rate : clipSpeed(o)) * k); c.stretch = true; c.d = std::round(o.d / k); c.off = std::round(o.off / k);
    c.fadeIn = std::round(o.fadeIn / k); c.fadeOut = std::round(o.fadeOut / k); clampFades(c);
    if (o.warp) { c.off = o.off; c.rate = (float)(rate * k); c.stretch = o.stretch; }
    c.env = o.env; for (auto& e : c.env) if (!tk::isRecord(e)) for (auto& q : e.pts) q.t = std::round(q.t / k);
}
void slip(const Project& p, PClip& c, double dt, double off0) {
    if (warps(p, c)) { const double total = contentLen(p, c) * c.rate; c.off = std::clamp(std::round(off0 - dt * c.rate), 0.0, std::max(0.0, total - c.d * c.rate)); return; }
    const double len = contentLen(p, c), o = std::round(off0 - dt);
    c.off = c.type == PClip::Pattern ? wrap(o, len) : std::max(0.0, std::min(o, std::max(0.0, std::round(len - std::min(c.d, len)))));
}
int64_t splitClip(Project& p, int64_t uid, double t, int64_t id) {
    auto* c = find(p, uid); t = std::round(t); if (!c || t <= c->t || t >= c->t + c->d) return 0;
    PClip r = *c; r.uid = id ? id : tk::newUid(); r.t = t; r.d = c->t + c->d - t; r.off = c->off + (warps(p, *c) ? tk::clipProgress(*c, t - c->t) * c->rate : t - c->t); if (c->type == PClip::Pattern) r.off = std::fmod(r.off, contentLen(p, *c));
    std::erase_if(r.env, [](const tk::PEnv& e) { return tk::isRecord(e); }); for (auto& e : r.env) for (auto& q : e.pts) q.t -= t - c->t;
    c->d = t - c->t; if (c->type == PClip::Audio) { c->fadeOut = 0; r.fadeIn = 0; clampFades(*c); clampFades(r); }
    const int64_t u = r.uid; p.clips.push_back(std::move(r)); return u;
}
std::vector<int64_t> splitAt(Project& p, const Ids& ids, double t) {
    std::vector<int64_t> out;
    for (auto u : ids) {   // audio clips are cut by tk::remix, which keeps curves and groups right
        const auto* c = find(p, u); if (!c || t <= c->t || t >= c->t + c->d) continue;
        if (c->type == PClip::Audio) { const auto made = tk::remix::cut(p, u, { t }); out.insert(out.end(), made.begin(), made.end()); }
        else if (auto r = splitClip(p, u, t)) out.push_back(r);
    }
    return out;
}

Moved moveClips(Project& p, const std::map<int64_t, Pos>& orig, double dt, int dTrack) {
    if (orig.empty()) return { 0, 0 };
    double mt = 1e18; int a = kMaxTracks, b = 0; for (auto& [u, o] : orig) { mt = std::min(mt, o.t); a = std::min(a, o.track); b = std::max(b, o.track); }
    dt = std::max(-mt, std::round(dt)); dTrack = std::max(-a, std::min(kMaxTracks - 1 - b, dTrack)); ensureTracks(p, b + dTrack + 1);
    for (auto& c : p.clips) if (auto i = orig.find(c.uid); i != orig.end()) { c.t = i->second.t + dt; c.track = i->second.track + dTrack; }
    return { dt, dTrack };
}
std::vector<int64_t> cloneClips(Project& p, const std::vector<PClip>& src, double dt, int dTrack, const std::vector<int64_t>* uids) {
    std::vector<int64_t> out; size_t i = 0; auto copies = src; tk::ops::regroup(copies);   // copies form their own groups, without transition records
    for (const auto& s : copies) { PClip c = s; c.uid = uids && i < uids->size() ? (*uids)[i] : tk::newUid(); i++; c.t = std::max(0.0, s.t + dt); c.track = std::clamp(s.track + dTrack, 0, kMaxTracks - 1); out.push_back(c.uid); addClip(p, std::move(c)); }
    return out;
}
Bounds bounds(const std::vector<PClip>& l) {
    Bounds b; for (auto& c : l) { if (!b.any) b = { c.t, c.t + c.d, c.track, c.track, true }; else b = { std::min(b.a, c.t), std::max(b.b, c.t + c.d), std::min(b.t0, c.track), std::max(b.t1, c.track), true }; } return b;
}
std::vector<PClip> pick(const Project& p, const Ids& ids) { std::vector<PClip> out; for (auto& c : p.clips) if (ids.count(c.uid)) out.push_back(c); return out; }
Bounds bounds(const Project& p, const Ids& ids) { return bounds(pick(p, ids)); }
std::vector<int64_t> duplicateAfter(Project& p, const Ids& ids, double grid) {
    const auto src = pick(p, ids); const auto b = bounds(src); if (!b.any) return {};
    const double g = grid > 0 ? grid : 1, len = std::max(g, std::ceil((b.b - b.a) / g) * g); return cloneClips(p, src, len, 0);
}
void removeClips(Project& p, const Ids& ids) { const std::vector<int64_t> l(ids.begin(), ids.end()); tk::ops::removeClips(p, l); }
void quantizeClips(Project& p, const Ids& ids, double g) { if (g > 0) for (auto& c : p.clips) if (ids.count(c.uid)) { c.t = std::round(c.t / g) * g; if (c.type != PClip::Audio) c.d = std::max(g, std::round(c.d / g) * g); else clampFades(c); } }
static bool sameSource(const PClip& a, const PClip& b) { return a.type == b.type && (a.type == PClip::Audio ? a.sample == b.sample : a.ref == b.ref); }
Ids similar(const Project& p, int64_t uid) { Ids out; if (const auto* c = find(p, uid)) for (auto& x : p.clips) if (sameSource(x, *c)) out.insert(x.uid); return out; }
std::string nextName(const std::vector<std::string>& used, const std::string& name) {
    std::string base = name; if (const auto h = base.rfind(" #"); h != std::string::npos && h + 2 < base.size() && base.find_first_not_of("0123456789", h + 2) == std::string::npos) base.resize(h);
    for (int i = 2;; i++) { auto n = base + " #" + std::to_string(i); if (std::find(used.begin(), used.end(), n) == used.end()) return n; }
}
int makeUnique(Project& p, const Ids& ids) {
    std::set<int> patterns, autos; for (auto& c : p.clips) if (ids.count(c.uid)) { if (c.type == PClip::Pattern) patterns.insert(c.ref); else if (c.type == PClip::Auto) autos.insert(c.ref); }
    int made = 0;
    // from the back, so that inserting a pattern does not move the ones still to copy
    for (auto it = patterns.rbegin(); it != patterns.rend(); ++it) {
        std::vector<std::string> names; for (auto& q : p.patterns) names.push_back(q.name);
        const std::string name = nextName(names, p.patterns[(size_t)*it].name); const int n = tk::ops::clonePattern(p, *it); p.patterns[(size_t)n].name = name;
        for (auto& c : p.clips) if (ids.count(c.uid) && c.type == PClip::Pattern && c.ref == *it) c.ref = n;
        made++;
    }
    for (int i : autos) {
        std::vector<std::string> names; for (auto& q : p.autos) names.push_back(q.name);
        auto a = p.autos[(size_t)i]; a.id = tk::ops::freshId("a"); a.name = nextName(names, a.name); p.autos.push_back(std::move(a));
        for (auto& c : p.clips) if (ids.count(c.uid) && c.type == PClip::Auto && c.ref == i) c.ref = (int)p.autos.size() - 1;
        made++;
    }
    return made;
}

std::vector<SongNote> clipNotes(const Project& p, const PClip& c) {
    std::vector<SongNote> out; if (c.type != PClip::Pattern || c.ref < 0 || c.ref >= (int)p.patterns.size()) return out;
    const auto& q = p.patterns[(size_t)c.ref]; const double len = p.patLen(q); if (len <= 0) return out;
    for (size_t ch = 0; ch < q.notes.size(); ch++) for (const auto& n : q.notes[ch]) {
        if (n.t >= len) continue;
        for (double k = std::floor(c.off / len); k * len + n.t < c.off + c.d; k++) { const double r = k * len + n.t - c.off; if (r >= 0) out.push_back({ (int)ch, n, c.t + r, std::min(n.d, c.d - r) }); }
    }
    return out;
}
int64_t patternFromClips(Project& p, const Ids& ids, const std::string& name) {
    std::vector<PClip> cs; for (auto& c : pick(p, ids)) if (c.type == PClip::Pattern) cs.push_back(c);
    const auto b = bounds(cs); if (!b.any) return 0;
    const double bar = p.barTicks(), t0 = std::floor(b.a / bar) * bar, len = std::round(std::max((double)tk::kStep, b.b - t0));
    const std::string colour = p.patterns[(size_t)cs[0].ref].color;
    const int np = tk::ops::addPattern(p, name); p.patterns[(size_t)np].len = len; if (!colour.empty()) p.patterns[(size_t)np].color = colour;
    for (auto& c : cs) if (!c.mute) for (const auto& x : clipNotes(p, c)) { auto n = x.note; n.uid = tk::newUid(); n.t = x.t - t0; n.d = x.d; p.patterns[(size_t)np].notes[(size_t)x.channel].push_back(n); }
    for (auto& l : p.patterns[(size_t)np].notes) std::stable_sort(l.begin(), l.end(), [](const tk::PNote& a, const tk::PNote& q) { return a.t < q.t; });
    Ids gone; for (auto& c : cs) gone.insert(c.uid); removeClips(p, gone);
    return addClip(p, makeClip(p, PClip::Pattern, np, {}, b.t0, t0, len)).uid;
}

static void renumber(Project& p) {
    for (size_t i = 0; i < p.tracks.size(); i++) { auto& n = p.tracks[i].name; if (n.rfind("Spur ", 0) == 0 && n.size() > 5 && n.find_first_not_of("0123456789", 5) == std::string::npos) n = "Spur " + std::to_string(i + 1); }
}
static tk::PTrack newTrack(const Project& p) { tk::PTrack t; t.id = tk::ops::freshId("t"); t.name = "Spur " + std::to_string(p.tracks.size() + 1); t.color = "#6d666b"; return t; }
void insertTrack(Project& p, int i) {
    if ((int)p.tracks.size() >= kMaxTracks || i < 0 || i > (int)p.tracks.size()) return;
    for (auto& c : p.clips) if (c.track >= i) c.track++;
    p.tracks.insert(p.tracks.begin() + i, newTrack(p)); renumber(p);
}
void deleteTrack(Project& p, int i) {
    if (i < 0 || i >= (int)p.tracks.size()) return;
    std::erase_if(p.clips, [&](const PClip& c) { return c.track == i; }); for (auto& c : p.clips) if (c.track > i) c.track--;
    const size_t n = p.tracks.size(); p.tracks.erase(p.tracks.begin() + i); tk::ops::growTracks(p, (int)n); renumber(p);
}
void moveTrack(Project& p, int i, int j) {
    const int n = (int)p.tracks.size(); j = std::clamp(j, 0, n - 1); if (i == j || i < 0 || i >= n) return;
    auto t = p.tracks[(size_t)i]; p.tracks.erase(p.tracks.begin() + i); p.tracks.insert(p.tracks.begin() + j, std::move(t));
    for (auto& c : p.clips) { if (c.track == i) c.track = j; else if (i < j && c.track > i && c.track <= j) c.track--; else if (i > j && c.track >= j && c.track < i) c.track++; }
    renumber(p);
}
static void cutAll(Project& p, double t) { std::vector<int64_t> ids; for (auto& c : p.clips) if (c.t < t && c.t + c.d > t) ids.push_back(c.uid); for (auto u : ids) splitClip(p, u, t); }
void insertTime(Project& p, double t, double d) { cutAll(p, t); for (auto& c : p.clips) if (c.t >= t) c.t += d; for (auto& m : p.markers) if (m.t >= t) m.t += d; }
void deleteTime(Project& p, double a, double b) {
    if (b <= a) return; cutAll(p, a); cutAll(p, b);
    std::erase_if(p.clips, [&](const PClip& c) { return c.t >= a && c.t < b; }); for (auto& c : p.clips) if (c.t >= b) c.t -= b - a;
    std::erase_if(p.markers, [&](const tk::PMarker& m) { return m.t >= a && m.t < b; }); for (auto& m : p.markers) if (m.t >= b) m.t -= b - a;
}

std::vector<Overlap> overlapsOf(const Project& p) {
    std::vector<const PClip*> l; for (auto& c : p.clips) if (c.type == PClip::Audio) l.push_back(&c);
    std::sort(l.begin(), l.end(), [](const PClip* a, const PClip* b) { return a->track != b->track ? a->track < b->track : a->t != b->t ? a->t < b->t : a->uid < b->uid; });
    std::vector<Overlap> out;
    for (size_t i = 0; i < l.size(); i++) for (size_t k = i + 1; k < l.size() && l[k]->track == l[i]->track && l[k]->t < l[i]->t + l[i]->d; k++) {
        const PClip &a = *l[i], &b = *l[k]; if (b.t + b.d <= a.t + a.d || b.t <= a.t) continue;   // nested clips have no edge to fade
        const double ov = a.t + a.d - b.t; out.push_back({ a.uid, b.uid, b.t, a.t + a.d, std::abs(a.fadeOut - ov) < 1 && std::abs(b.fadeIn - ov) < 1 });
    }
    return out;
}
int crossfade(Project& p, const Ids& ids) {
    int n = 0;
    for (const auto& o : overlapsOf(p)) if (ids.count(o.a) || ids.count(o.b)) {
        auto *a = find(p, o.a), *b = find(p, o.b); const double len = o.to - o.from;
        a->fadeShape = b->fadeShape = fadeShapeFor(*a, *b); a->fadeOut = std::min(len, a->d); a->fadeIn = std::min(a->fadeIn, a->d - a->fadeOut); b->fadeIn = std::min(len, b->d); b->fadeOut = std::min(b->fadeOut, b->d - b->fadeIn); n++;
    }
    return n;
}

int fadeShapeFor(const PClip& a, const PClip& b) { return a.sample == b.sample ? 0 : 1; }
double fadeGain(int shape, double x) { x = std::clamp(x, 0.0, 1.0); return shape == 1 ? std::sin(x * 1.5707963267948966) : x; }

Pair transitionPair(const Project& p, int64_t clip, const Ids& selection) {
    auto ordered = [&](const PClip* x, const PClip* y) -> Pair {
        if (!x || !y || x->type != PClip::Audio || y->type != PClip::Audio) return {}; if (y->t < x->t) std::swap(x, y);
        return y->t > x->t && y->t < x->t + x->d && y->t + y->d > x->t + x->d ? Pair { x->uid, y->uid } : Pair {};
    };
    if (selection.size() == 2 && selection.count(clip)) { const auto r = ordered(find(p, *selection.begin()), find(p, *selection.rbegin())); if (r.a) return r; }
    for (const auto& o : overlapsOf(p)) if (o.a == clip || o.b == clip) return { o.a, o.b };
    return {};
}

static bool freeInsert(const Project& p, int i) {
    const auto& m = p.inserts[(size_t)i]; if (m.mute || m.solo || m.eqL != 0 || m.eqM != 0 || m.eqH != 0 || m.pan != 0 || m.width != 1 || std::abs(m.vol - .8f) > 1e-4f) return false;
    for (const auto& f : m.fx) if (!f.type.empty()) return false;
    for (const auto& c : p.channels) if (c.insert == i) return false;
    for (const auto& c : p.clips) if (c.type == PClip::Audio && c.insert == i) return false;
    for (const auto& o : p.inserts) if (o.sends.count(i)) return false;
    for (const auto& a : p.autos) if (a.target.rfind("mx/" + std::to_string(i) + "/", 0) == 0) return false;
    return true;
}
/** moves the clip to a free insert that sounds like the one it was on */
static void ownInsert(Project& p, int64_t uid) {
    int to = 1; while (to < (int)p.inserts.size() && !freeInsert(p, to)) to++; if (to >= (int)p.inserts.size()) to = tk::ops::addInsert(p);
    auto* c = find(p, uid); const int from = c->insert; const auto s = p.sample(c->sample); auto& m = p.inserts[(size_t)to];
    if (from > 0) { m = p.inserts[(size_t)from]; for (auto& f : m.fx) if (!f.type.empty()) f.id = tk::ops::freshId("f"); }
    if (s && !s->name.empty()) m.name = s->name;
    c->insert = to;
}
/** whether anything besides the two clips of the transition is heard through insert i while it runs */
static bool sharedInsert(const Project& p, int i, Pair pair, double from, double to) {
    for (const auto& c : p.channels) if (c.insert == i) return true;
    for (const auto& c : p.clips) if (c.type == PClip::Audio && c.insert == i && c.uid != pair.a && c.uid != pair.b && !c.mute && c.t < to && c.t + c.d > from) return true;
    for (const auto& o : p.inserts) if (o.sends.count(i)) return true;
    return false;
}
/** inverse of the fader law */
static float volFor(double gain) { float lo = 0, hi = 1; for (int i = 0; i < 30; i++) { const float m = (lo + hi) / 2; (tk::volToGain(m) < gain ? lo : hi) = m; } return lo; }

std::vector<int64_t> transition(Project& p, Pair pair, Transition kind) {
    auto *a = find(p, pair.a), *b = find(p, pair.b); if (!a || !b) return {};
    const double from = b->t, len = a->t + a->d - b->t; if (len <= 0) return {};
    const bool faders = kind == Transition::Volume; const int shape = fadeShapeFor(*a, *b), below = std::max(a->track, b->track) + 1;
    a->fadeShape = b->fadeShape = shape; a->fadeOut = faders ? 0 : std::min(len, a->d); a->fadeIn = std::min(a->fadeIn, a->d - a->fadeOut); b->fadeIn = faders ? 0 : std::min(len, b->d); b->fadeOut = std::min(b->fadeOut, b->d - b->fadeIn);
    if (kind == Transition::Fade) return {};
    // the automation must reach one song only: never the master, never an insert that carries anything else
    auto needsOwn = [&](int i) { return i <= 0 || i >= (int)p.inserts.size() || sharedInsert(p, i, pair, from, from + len); };
    const bool moveA = needsOwn(a->insert), moveB = needsOwn(b->insert) || b->insert == a->insert;
    if (moveA) ownInsert(p, pair.a);
    if (moveB) ownInsert(p, pair.b);
    const int ia = find(p, pair.a)->insert, ib = find(p, pair.b)->insert;
    std::vector<int64_t> made;
    auto add = [&](const std::string& path, Points pts) {
        const int i = tk::ops::addAuto(p, path, len); if (i < 0) return; p.autos[(size_t)i].pts = std::move(pts); p.autos[(size_t)i].fine = false;   // transition curves stay on the 6 tick grid
        const int track = tk::ops::freeTrack(p, from, len, below); made.push_back(addClip(p, makeClip(p, PClip::Auto, i, {}, track, from, len)).uid);
    };
    auto value = [&](const std::string& path) { const auto r = p.resolve(path); return r.def.norm(tk::ops::value(p, r)); };
    const std::string A = "mx/" + std::to_string(ia) + "/", B = "mx/" + std::to_string(ib) + "/";
    // every curve of the outgoing song ends with a step back to where it was
    auto pt = [](double t, float v, bool hold = false) { return PAutoPoint { std::round(t), v, 0, hold, false }; };
    if (kind == Transition::BassSwap) {
        const double w = std::min(p.barTicks(), len / 4), m0 = len / 2 - w / 2, m1 = len / 2 + w / 2; const auto eq = p.resolve(A + "eqL").def; const float low = eq.norm(eq.min), va = value(A + "eqL"), vb = value(B + "eqL");
        add(A + "eqL", { pt(0, va), pt(m0, va), pt(m1, low, true), pt(len, va) });
        add(B + "eqL", { pt(0, low), pt(m0, low), pt(m1, vb), pt(len, vb) });
    } else if (kind == Transition::Filter) {
        auto& fx = p.inserts[(size_t)ia].fx; const auto d = tk::Defs::get().effects.find("filter"); if (d == tk::Defs::get().effects.end()) return made;
        size_t slot = 0; while (slot < fx.size() && !fx[slot].type.empty()) slot++; if (slot == fx.size()) return made;
        auto f = tk::ops::newFx("filter"); auto set = [&](const char* id, float v) { if (const int i = d->second.index(id); i >= 0) f.params[(size_t)i] = v; }; set("type", 1); set("cut", 20); set("res", .2f);
        const std::string path = A + "fx/" + f.id + "/cut"; fx[slot] = std::move(f); const auto cut = p.resolve(path).def;
        add(path, { pt(0, cut.norm(20)), pt(len, cut.norm(2500), true), pt(len, cut.norm(20)) });
    } else {
        for (int side = 0; side < 2; side++) {
            const std::string path = (side ? B : A) + "vol"; const float v0 = value(path); const double g0 = tk::volToGain(v0); Points pts;
            for (int i = 0; i <= 8; i++) pts.push_back(pt(len * i / 8, volFor(g0 * fadeGain(shape, side ? i / 8.0 : 1 - i / 8.0))));
            if (!side) { pts.back().hold = true; pts.push_back(pt(len, v0)); } else pts.back().v = v0;
            add(path, std::move(pts));
        }
    }
    return made;
}

void setAudio(const Project& p, PClip& c, AudioProp k, double v) {
    if (k == AudioProp::FadeShape) { c.fadeShape = v > .5 ? 1 : 0; return; }
    if (k == AudioProp::Gain) { c.gain = (float)std::clamp(v, 0.0, 4.0); return; }
    if (k == AudioProp::Insert) { c.insert = std::clamp((int)std::lround(v), 0, std::max(0, (int)p.inserts.size() - 1)); return; }
    if (k == AudioProp::FadeIn) { c.fadeIn = std::clamp(std::round(v), 0.0, c.d - c.fadeOut); return; }
    if (k == AudioProp::FadeOut) { c.fadeOut = std::clamp(std::round(v), 0.0, c.d - c.fadeIn); return; }
    if (k == AudioProp::Reverse) { c.reverse = v > .5; return; }
    if (warps(p, c) && (k == AudioProp::Pitch || k == AudioProp::Stretch)) { if (k == AudioProp::Pitch) c.pitch = (float)std::clamp(v, -24.0, 24.0); else c.stretch = v > .5; return; }
    if (warps(p, c) && k == AudioProp::Rate) return setRate(p, c, v);
    const bool full = std::abs(c.d - (contentLen(p, c) - c.off)) < 2; const double s0 = clipSpeed(c);
    if (k == AudioProp::Pitch) c.pitch = (float)std::clamp(v, -24.0, 24.0); else if (k == AudioProp::Rate) c.rate = (float)std::clamp(v, .25, 4.0); else c.stretch = v > .5;
    const double q = s0 / clipSpeed(c); if (std::abs(q - 1) < 1e-9) return;
    c.off = std::round(c.off * q); const double max = contentLen(p, c) - c.off; if (full || c.d > max) c.d = std::max(1.0, std::round(max)); clampFades(c);
}
void fitTempo(const Project& p, PClip& c, double bpm) {
    if (bpm <= 0) return; const double s0 = clipSpeed(c); c.stretch = true; c.rate = (float)(p.tempo / bpm); c.off = std::round(c.off * s0 / c.rate);
    double d = contentLen(p, c) - c.off; const double beat = std::round(d / tk::kPPQ) * tk::kPPQ; if (beat > 0 && std::abs(d - beat) < 12) d = beat;
    c.d = std::max(6.0, std::round(d)); clampFades(c);
}
double guessBpm(double sec) {
    if (sec < .8) return 0;
    for (int beats = 2; beats <= 2048; beats *= 2) { const double b = beats * 60 / sec; if (b >= 80 && b < 160) return std::round(b * 100) / 100; }
    return 0;
}

static double cl(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
double segValue(const PAutoPoint& a, const PAutoPoint& b, double x) {
    if (a.hold) return x >= 1 ? b.v : a.v;
    x = cl(x); if (a.c != 0) { const double e = std::log(.5 - .49 * std::min(1.0, std::abs((double)a.c))) / std::log(.5); x = a.c > 0 ? 1 - std::pow(1 - x, e) : std::pow(x, e); }
    if (a.smooth) x = x * x * (3 - 2 * x);
    return a.v + (b.v - a.v) * x;
}
float curvatureFor(const PAutoPoint& a, const PAutoPoint& b, double v) { const double d = b.v - a.v; return std::abs(d) < 1e-4 ? 0.f : (float)std::clamp(((v - a.v) / d - .5) / .49, -1.0, 1.0); }
static int pointIndex(const Points& p, double t) { int lo = 0, hi = (int)p.size(); while (lo < hi) { const int m = (lo + hi) / 2; if (p[(size_t)m].t <= t) lo = m + 1; else hi = m; } return lo - 1; }
double curveValue(const Points& p, double t) {
    if (p.empty()) return .5; const int i = pointIndex(p, t); if (i < 0) return cl(p.front().v); if (i >= (int)p.size() - 1) return cl(p.back().v);
    const auto &a = p[(size_t)i], &b = p[(size_t)i + 1]; return cl(segValue(a, b, (t - a.t) / (b.t - a.t)));
}
const std::vector<Shape>& shapes() {
    static const std::vector<Shape> s { { "sine", "Sinus" }, { "tri", "Dreieck" }, { "saw", "Sägezahn auf" }, { "rsaw", "Sägezahn ab" }, { "square", "Rechteck" }, { "random", "Zufall (Stufen)" }, { "randline", "Zufall (Linie)" }, { "pump", "Sidechain-Pumpen" } }; return s;
}
static PAutoPoint pt(double t, double v, float c = 0, bool hold = false, bool smooth = false) { return { std::round(t), (float)cl(v), c, hold, smooth }; }
static void sortPoints(Points& p) { std::stable_sort(p.begin(), p.end(), [](const PAutoPoint& a, const PAutoPoint& b) { return a.t < b.t; }); }
Points genShape(const std::string& kind, double len, double period, const ShapeOpts& o) {
    auto V = [&](double x) { return o.min + (o.max - o.min) * x; };
    const double ph = std::fmod(std::fmod(o.phase, 1.0) + 1, 1.0); period = std::max(6.0, period); uint32_t s = o.seed;
    auto rnd = [&] { s = s * 1664525u + 1013904223u; return s / 4294967296.0; };
    Points out;
    for (int k = -1; k * period < len + period; k++) {
        auto put = [&](double x, double v, float c = 0, bool hold = false, bool smooth = false) { out.push_back(pt((k + x - ph) * period, V(v), c, hold, smooth)); };
        if (kind == "sine") { put(0, 1, 0, false, true); put(.5, 0, 0, false, true); }
        else if (kind == "tri") { put(0, 0); put(.5, 1); }
        else if (kind == "saw") { put(0, 0); put(1, 1, 0, true); }
        else if (kind == "rsaw") { put(0, 1); put(1, 0, 0, true); }
        else if (kind == "square") { put(0, 1, 0, true); put(o.duty, 0, 0, true); }
        else if (kind == "random") put(0, rnd(), 0, true);
        else if (kind == "randline") put(0, rnd());
        else { put(0, 0, .35f); put(.85, 1, 0, true); }
    }
    sortPoints(out);
    const double v0 = curveValue(out, 0), vE = curveValue(out, len - 1e-6); const int i0 = pointIndex(out, 0);
    Points in; for (auto& p : out) if (p.t >= 0 && p.t < len) in.push_back(p);
    if (in.empty() || in.front().t > 0) { auto q = pt(0, v0); q.hold = out[(size_t)std::max(0, i0)].hold; in.insert(in.begin(), q); }
    in.push_back(pt(len, vE)); return in;
}
void applyShape(tk::PAuto& a, double off, double len, const Points& shape) {
    Points n; for (auto& p : a.pts) if (p.t < off) n.push_back(p);
    for (auto p : shape) { p.t += off; n.push_back(p); }
    for (auto& p : a.pts) if (p.t > off + len) n.push_back(p);
    sortPoints(n); a.pts = std::move(n); a.len = std::max(a.len, off + len);
}
Points flipV(Points p) { for (auto& q : p) q.v = 1 - q.v; return p; }
Points flipH(const Points& p, double len) {
    Points out;
    for (int i = (int)p.size() - 1; i >= 0; i--) {
        const auto& s = p[(size_t)i]; const PAutoPoint* pr = i > 0 ? &p[(size_t)i - 1] : nullptr; PAutoPoint q { len - s.t, s.v, pr ? -pr->c : 0.f, false, false };
        if (pr && pr->hold) { if (i < (int)p.size() - 1 && s.v != pr->v) out.push_back({ q.t, s.v, 0, false, false }); q.v = pr->v; q.hold = true; }   // a step needs both levels at its edge
        if (pr && pr->smooth) q.smooth = true;
        out.push_back(q);
    }
    return out;
}
Points scaleV(Points p, double lo, double hi) { for (auto& q : p) q.v = (float)cl(lo + (hi - lo) * q.v); return p; }
Points scaleT(Points p, double f) { for (auto& q : p) q.t = std::round(q.t * f); return p; }
Points thin(const Points& p, double eps) {
    if (p.size() < 3) return p; std::set<size_t> keep { 0, p.size() - 1 }; std::vector<std::pair<size_t, size_t>> st { { 0, p.size() - 1 } };
    while (!st.empty()) {
        const auto [a, b] = st.back(); st.pop_back(); double m = 0; size_t mi = 0;
        for (size_t i = a + 1; i < b; i++) { const auto& q = p[i]; const double d = q.hold || q.smooth || q.c != 0 ? 1 : std::abs(q.v - (p[b].t == p[a].t ? p[a].v : p[a].v + (p[b].v - p[a].v) * (q.t - p[a].t) / (p[b].t - p[a].t))); if (d > m) { m = d; mi = i; } }
        if (mi > 0 && m > eps) { keep.insert(mi); st.push_back({ a, mi }); st.push_back({ mi, b }); }
    }
    Points out; for (auto i : keep) out.push_back(p[i]); return out;
}
} // namespace ui::ct
