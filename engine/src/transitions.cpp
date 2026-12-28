// The DJ brain: key and tempo fit, beat sync, tempo ramps and the eight ways from one song into the next.
// Everything written is ordinary: clips, clip curves, fades and one tempo automation clip.
//
// Running a transition again must take the earlier one back without touching what the user did meanwhile. The model has
// no field for that, so every changed clip carries a record as a curve named "tx:<key>:<role>" (no such parameter, so
// the player ignores it) whose points spell the data, one byte per point: names are limited to 64 characters. Role a/b keeps old and new values and is undone field by field, only where
// the clip still has the new value; role u is a clip that only had to follow (another piece of a song, a clip whose
// length had to be kept in seconds); role x marks a clip the transition made. The tempo automation has the id "tx-<key>".
#include "tk/transitions.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <functional>
#include <tuple>
#include <type_traits>
#include "tk/ops.h"
namespace tk::mix {
namespace {
constexpr double kBeat = kPPQ, kNorm = 280, kLow = 20;       // tempo automation maps 0..1 to 20..300 BPM
constexpr double kEps = 1e-6, kKill = -40;

// ---------------------------------------------------------------- text and numbers, independent of the locale
std::string num(double v) { char b[40]; return { b, std::to_chars(b, b + sizeof b, v).ptr }; }
double val(std::string_view s) { double v = 0; std::from_chars(s.data(), s.data() + s.size(), v); return v; }
std::vector<std::string_view> split(std::string_view s, char c) {
    std::vector<std::string_view> o;
    for (size_t i = 0;;) { const size_t j = s.find(c, i); o.push_back(s.substr(i, j == s.npos ? s.npos : j - i)); if (j == s.npos) return o; i = j + 1; }
}
std::string rounded(double v) { const double r = std::round(v * 10) / 10; std::string s = num(r); if (const auto p = s.find('.'); p != s.npos) s[p] = ','; return s; }

// ---------------------------------------------------------------- clips
int find(const Project& p, int64_t uid) { for (size_t i = 0; i < p.clips.size(); i++) if (p.clips[i].uid == uid) return (int)i; return -1; }
/** the clip and, for stems, everything of its group that sounds with it, directly or through another part. The one that
 *  starts first leads (then the longest, then the upper track), whichever of them was named: its geometry counts for all */
std::vector<int64_t> members(const Project& p, int64_t uid) {
    const int i = find(p, uid); if (i < 0) return {};
    std::vector<const PClip*> o { &p.clips[(size_t)i] };
    const std::string& group = o.front()->group;
    for (size_t k = 0; !group.empty() && k < o.size(); k++) for (const auto& x : p.clips)
        if (x.type == PClip::Audio && x.group == group && x.t < o[k]->t + o[k]->d - .01 && x.t + x.d > o[k]->t + .01 && std::find(o.begin(), o.end(), &x) == o.end()) o.push_back(&x);
    std::sort(o.begin(), o.end(), [](const PClip* x, const PClip* y) { return std::tuple(x->t, -x->d, x->track, x->uid) < std::tuple(y->t, -y->d, y->track, y->uid); });
    std::vector<int64_t> ids; for (const auto* c : o) ids.push_back(c->uid);
    return ids;
}
/** `ids` and every piece of the same songs that sits seamlessly before or after them on their track (a song cut up) */
std::vector<int64_t> pieces(const Project& p, std::vector<int64_t> ids) {
    for (size_t k = 0; k < ids.size(); k++) {
        const PClip& c = p.clips[(size_t)find(p, ids[k])];
        for (const auto& x : p.clips) if (x.type == PClip::Audio && x.sample == c.sample && x.track == c.track && (std::abs(x.t - c.t - c.d) < .5 || std::abs(c.t - x.t - x.d) < .5) && std::find(ids.begin(), ids.end(), x.uid) == ids.end()) ids.push_back(x.uid);
    }
    return ids;
}
PClip& clip(Project& p, int64_t uid) { return p.clips[(size_t)find(p, uid)]; }
/** the beat grid of a clip's song. The parts of a group are sample aligned, so one grid serves all: the best one there is */
const PSong* gridOf(const Project& p, int64_t uid) {
    const PSong* found = nullptr;
    for (const auto id : members(p, uid)) {
        const auto s = p.songs.find(p.clips[(size_t)find(p, id)].sample);
        if (s != p.songs.end() && s->second.bpm > 0 && (!found || (found->sections.empty() && !s->second.sections.empty()))) found = &s->second;
    }
    return found;
}
double fileSeconds(const Project& p, const PClip& c) { const auto s = p.sample(c.sample); return s ? s->seconds() : 1e9; }
/** non-warp clips without time stretch play pitched ones faster, like a tape */
double tape(const PClip& c) { return c.stretch ? 1 : std::exp2(c.pitch / 12.0); }
double secPerTick(const TempoMap& m, double t) { return 60 / (m.bpm(t) * kPPQ); }
/** where the song stops being heard: a reverb tail or silence at the end is no place to mix. Looks at a few spots for
 *  the usual level, then only at the tail, so it stays cheap */
double audibleSeconds(const Sample& s) {
    const int n = s.frames(), w = std::max(1, (int)(s.sampleRate / 10));
    auto level = [&](int from) { double e = 0; int k = 0; for (int i = std::max(0, from); i < std::min(n, from + w); i += 4, k++) e += (double)s.left()[i] * s.left()[i] + (double)s.right()[i] * s.right()[i]; return std::sqrt(e / std::max(1, 2 * k)); };
    std::vector<double> v; for (int i = 0; i < 31; i++) v.push_back(level((int)((n - w) * (i + .5) / 31)));
    std::sort(v.begin(), v.end());
    const double quiet = std::max(1e-4, v[v.size() / 2] * .25);                  // 12 dB under the usual level
    for (int from = n - w; from > 0; from -= w) if (level(from) > quiet) return (from + w) / s.sampleRate;
    return s.seconds();
}
/** source position in seconds `x` ticks into the clip */
double sourceAt(const Project& p, const TempoMap& m, const PClip& c, double x) { return ClipTime(p, c, m).source(x); }
/** source beats the clip covers */
struct Span { double b0, b1; };
Span span(const Project& p, const TempoMap& m, const PClip& c, const PSong& s) {
    const double end = beatAt(s, fileSeconds(p, c));
    if (c.warp) { const double b0 = beatAt(s, 0) + c.off / kPPQ; return { b0, std::min(end, b0 + clipProgress(c, c.d) * c.rate / kPPQ) }; }
    return { beatAt(s, sourceAt(p, m, c, 0)), std::min(end, beatAt(s, sourceAt(p, m, c, c.d))) };
}
/** the playback multiplier of the beats that keeps the speed closest to the original at this project tempo */
double rateFor(double songTempo, double projectTempo) {
    double best = 1, d = 1e9;
    for (const double r : { 1.0, .5, 2.0 }) { const double x = std::abs(std::log(projectTempo * r / songTempo)); if (x < d - 1e-9) { d = x; best = r; } }
    return best;
}
/** clip starts `shift` ticks later in its own content and runs `scale` times as long: curves stay on the music */
void moveCurves(PClip& c, double scale, double shift) {
    if (scale == 1 && shift == 0) return;
    for (auto& e : c.env) if (e.param.rfind("tx:", 0) != 0) for (auto& q : e.pts) q.t = q.t * scale - shift;
}
/** warp on, the given rate, same source content */
/** returns the factor by which its length in ticks changed */
double warpClip(Project& p, const TempoMap* m, int64_t uid, const PSong& grid, double rate) {
    PClip& c = clip(p, uid);
    const PSong& s = p.songs[c.sample] = grid;
    double scale = 1;
    if (c.warp) { scale = c.rate / rate; c.d *= scale; c.rate = (float)rate; }
    else {
        const Span r = span(p, *m, c, s);
        const double d = std::max(1.0, (r.b1 - r.b0) * kBeat / rate);
        scale = c.d > 0 ? d / c.d : 1;
        c.off = (r.b0 - beatAt(s, 0)) * kBeat; c.d = d; c.warp = true; c.stretch = false; c.rate = (float)rate;
    }
    c.fadeIn *= scale; c.fadeOut *= scale; moveCurves(c, scale, 0);
    return scale;
}

// ---------------------------------------------------------------- records
struct Curve { std::string param; bool had = false; double x0 = 0, x1 = 0; std::vector<PAutoPoint> pts; };
struct TempoClip { std::string id; double t, d, off, nt, nd, noff; int track; bool removed; };
struct Record {
    std::string key; char role = 'x'; double length = 0, scale = 1, shift = 0;
    std::vector<std::pair<std::string, std::pair<double, double>>> fields;
    std::vector<Curve> curves; std::vector<TempoClip> tempoClips; double tempo0 = 0, tempo1 = 0;
    std::vector<std::string> songs; int tracks = 0;          // beat grids given to samples, tracks there were before
    double handed = 1;                                       // length factor inherited from a removed transition
    std::string pack() const {
        std::string s = "l=" + num(length) + ";m=" + num(scale) + "," + num(shift);
        for (const auto& [n, v] : fields) s += ";f=" + n + "," + num(v.first) + "," + num(v.second);
        for (const auto& c : curves) {
            s += ";e=" + c.param + "|" + (c.had ? "1" : "0") + "|" + num(c.x0) + "|" + num(c.x1) + "|";
            for (const auto& q : c.pts) s += num(q.t) + "," + num(q.v) + "," + num(q.c) + "," + (q.hold ? "1" : "0") + "," + (q.smooth ? "1" : "0") + "/";
        }
        if (tempo1 > 0) s += ";b=" + num(tempo0) + "," + num(tempo1);
        for (const auto& c : tempoClips) s += ";c=" + c.id + "," + num(c.t) + "," + num(c.d) + "," + num(c.off) + "," + num(c.nt) + "," + num(c.nd) + "," + num(c.noff) + "," + num(c.track) + "," + (c.removed ? "1" : "0");
        for (const auto& id : songs) s += ";s=" + id;
        if (tracks) s += ";k=" + num(tracks);
        if (handed != 1) s += ";h=" + num(handed);
        return s + ";.";
    }
    PEnv env() const {
        PEnv e { "tx:" + key + ":" + role, {} };
        for (const char ch : pack()) e.pts.push_back({ (double)e.pts.size(), (float)(uint8_t)ch / 255.f, 0, true, false });
        return e;
    }
    static bool unpack(const PEnv& e, Record& r) {
        const std::string_view name = e.param;
        if (name.substr(0, 3) != "tx:" || name.size() < 6 || name[name.size() - 2] != ':') return false;
        r = {}; r.key = name.substr(3, name.size() - 5); r.role = name.back();
        std::string s; for (const auto& q : e.pts) s += (char)std::lround(q.v * 255);
        if (s.size() < 2 || s.substr(s.size() - 2) != ";.") return false;        // cut apart by an edit
        for (const auto item : split(s, ';')) {
            if (item.size() < 2) continue;
            const auto v = split(item.substr(2), ',');
            if (item[0] == 's') r.songs.push_back(std::string(item.substr(2)));
            else if (item[0] == 'k') r.tracks = (int)val(v[0]);
            else if (item[0] == 'h') r.handed = val(v[0]);
            else if (item[0] == 'l') r.length = val(v[0]);
            else if (item[0] == 'm' && v.size() == 2) { r.scale = val(v[0]); r.shift = val(v[1]); }
            else if (item[0] == 'f' && v.size() == 3) r.fields.push_back({ std::string(v[0]), { val(v[1]), val(v[2]) } });
            else if (item[0] == 'b' && v.size() == 2) { r.tempo0 = val(v[0]); r.tempo1 = val(v[1]); }
            else if (item[0] == 'c' && v.size() == 9) r.tempoClips.push_back({ std::string(v[0]), val(v[1]), val(v[2]), val(v[3]), val(v[4]), val(v[5]), val(v[6]), (int)val(v[7]), val(v[8]) != 0 });
            else if (item[0] == 'e') {
                const auto f = split(item.substr(2), '|'); if (f.size() != 5) continue;
                Curve c { std::string(f[0]), val(f[1]) != 0, val(f[2]), val(f[3]), {} };
                for (const auto q : split(f[4], '/')) { const auto n = split(q, ','); if (n.size() == 5) c.pts.push_back({ val(n[0]), (float)val(n[1]), (float)val(n[2]), val(n[3]) != 0, val(n[4]) != 0 }); }
                r.curves.push_back(std::move(c));
            }
        }
        return true;
    }
};
std::vector<Record> records(const PClip& c) { std::vector<Record> o; Record r; for (const auto& e : c.env) if (Record::unpack(e, r)) o.push_back(r); return o; }
void attach(PClip& c, const Record& r) { c.env.push_back(r.env()); }

/** other transitions' records on a clip whose start moved: their places in it move by `by` ticks, their lengths too */
void rebase(PClip& c, double by, const std::string& except) {
    if (by == 0) return;
    Record r;
    for (auto& e : c.env) {
        if (!Record::unpack(e, r) || r.key == except) continue;
        for (auto& q : r.curves) { q.x0 += by; q.x1 += by; for (auto& a : q.pts) a.t += by; }
        for (auto& [n, v] : r.fields) if (n == "d") { v.first += by; v.second += by; }
        e = r.env();
    }
}

#define TK_FIELDS(X) X(mute) X(t) X(d) X(off) X(fadeIn) X(fadeOut) X(fadeShape) X(warp) X(rate) X(pitch) X(stretch) X(keepPitch) X(track)
void diff(Record& r, const PClip& was, const PClip& now) {
#define X(f) if (was.f != now.f) r.fields.push_back({ #f, { (double)was.f, (double)now.f } });
    TK_FIELDS(X)
#undef X
}
void revert(PClip& c, const Record& r, bool shared) {
    // the incoming clip was cut at its start: give that back to its length, whatever happened at its end since
    const double scale = shared ? 1 : r.scale;
    auto back = [&](const std::string& name, auto& x) { for (const auto& [n, v] : r.fields) if (n == name && std::abs((double)x - v.second) <= 1e-4 * (1 + std::abs(v.second))) x = static_cast<std::remove_reference_t<decltype(x)>>(v.first); };
    if (r.role == 'b') {
        c.d = (c.d + r.shift) / scale;
        for (const auto& [n, v] : r.fields) if (n == "d" && std::abs(c.d - v.first) < 1e-6 * (1 + c.d)) c.d = v.first;     // no creeping
        if (shared) c.off -= r.shift * (c.warp ? c.rate : 1);          // it stays warped: undo the trim in its own units
    }
    for (const auto& [n, v] : r.fields) {
        // the warp state belongs to every transition of the clip: keep it while another one remains
        if (shared && (n == "warp" || n == "rate" || n == "stretch" || n == "off" || (r.role != 'b' && n == "t"))) continue;
        if (r.role == 'b' && n == "d") continue;
#define X(f) if (n == #f && std::abs((double)c.f - v.second) <= 1e-4 * (1 + std::abs(v.second))) c.f = static_cast<decltype(c.f)>(shared && (n == "d" || n == "fadeIn" || n == "fadeOut") ? v.first * r.scale : v.first);
        TK_FIELDS(X)
#undef X
    }
    if (!shared) { back("d0", c.d); back("off0", c.off); }        // warped by a transition that went first
}
/** the clip stays warped because another transition needs it: that one inherits the way back */
void handOver(PClip& c, const Record& gone) {
    auto rs = records(c); if (rs.empty()) return;
    Record& heir = rs.front(); const std::string name = "tx:" + heir.key + ":" + heir.role;
    auto has = [&](const std::string& n) { return std::any_of(heir.fields.begin(), heir.fields.end(), [&](const auto& f) { return f.first == n; }); };
    bool warp = false; std::pair<double, double> d { c.d, c.d }, off { 0, 0 }; bool hasD = false, hasOff = false;
    for (const auto& [n, v] : gone.fields) {
        if (n == "warp") warp = true;
        // warped by the removed one: the full warped length; a follower that was only fitted: exactly what it was set to
        if (n == "d") { d = { v.first, gone.role == 'u' && gone.scale == 1 ? v.second : v.first * gone.scale }; hasD = true; }
        if (n == "off") { off = { v.first, gone.role == 'u' && gone.scale == 1 ? v.second : c.off }; hasOff = true; }
        if ((n == "warp" || n == "rate" || n == "stretch" || n == "d0" || n == "off0" || (n == "t" && gone.role != 'b')) && !has(n)) heir.fields.push_back({ n, v });
    }
    warp = warp || gone.role == 'u';
    if (warp && hasD) heir.fields.push_back({ "d0", d });
    if (warp && hasOff) heir.fields.push_back({ "off0", off });
    heir.handed *= gone.scale * gone.handed;
    heir.songs.insert(heir.songs.end(), gone.songs.begin(), gone.songs.end());
    for (auto& e : c.env) if (e.param == name) e = heir.env();
}

/** takes back everything the transition `key` made */
void undo(Project& p, const std::string& key) {
    std::vector<int64_t> gone;
    std::vector<TempoClip> tempoClips; double tempo0 = 0, tempo1 = 0; std::vector<std::string> songs; int tracks = 0;
    for (auto& c : p.clips) {
        if (c.type != PClip::Audio) continue;
        const auto all = records(c);
        const auto it = std::find_if(all.begin(), all.end(), [&](const Record& r) { return r.key == key; });
        if (it == all.end()) continue;
        const Record r = *it;
        std::erase_if(c.env, [&](const PEnv& e) { return e.param == "tx:" + key + ":" + r.role; });
        if (r.role == 'x') { gone.push_back(c.uid); continue; }
        for (const auto& q : r.curves) {
            auto e = std::find_if(c.env.begin(), c.env.end(), [&](const PEnv& x) { return x.param == q.param; });
            if (e == c.env.end()) { if (!q.had) continue; c.env.push_back({ q.param, {} }); e = c.env.end() - 1; }
            std::erase_if(e->pts, [&](const PAutoPoint& a) { return a.t >= q.x0 - 1e-3 && a.t <= q.x1 + 1e-3; });
            e->pts.insert(e->pts.end(), q.pts.begin(), q.pts.end());
            std::stable_sort(e->pts.begin(), e->pts.end(), [](const PAutoPoint& a, const PAutoPoint& b) { return a.t < b.t; });
            if (e->pts.empty()) c.env.erase(e);
        }
        const bool shared = !records(c).empty();
        const double scale = shared ? 1 : r.scale * r.handed;
        if (scale != 1 || r.shift != 0) for (auto& e : c.env) if (e.param.rfind("tx:", 0) != 0) for (auto& a : e.pts) a.t = std::round((a.t + r.shift) / scale * 1e7) / 1e7;
        revert(c, r, shared);
        if (shared && r.role == 'b') rebase(c, r.shift, key);
        if (shared) handOver(c, r);
        songs.insert(songs.end(), r.songs.begin(), r.songs.end()); if (r.tracks) tracks = r.tracks;
        if (r.tempo1 > 0) { tempo0 = r.tempo0; tempo1 = r.tempo1; }
        tempoClips.insert(tempoClips.end(), r.tempoClips.begin(), r.tempoClips.end());
    }
    std::erase_if(p.clips, [&](const PClip& c) { return std::find(gone.begin(), gone.end(), c.uid) != gone.end(); });
    for (int i = (int)p.autos.size(); i-- > 0;) if (p.autos[(size_t)i].id == "tx-" + key) ops::removeAuto(p, i);
    for (const auto& q : tempoClips) {
        const auto a = std::find_if(p.autos.begin(), p.autos.end(), [&](const PAuto& x) { return x.id == q.id; });
        if (a == p.autos.end()) continue;
        const int ref = (int)(a - p.autos.begin());
        if (q.removed) { PClip c {}; c.type = PClip::Auto; c.track = q.track; c.ref = ref; c.t = q.t; c.d = q.d; c.off = q.off; c.gain = 1; c.rate = 1; c.uid = newUid(); ops::growTracks(p, q.track + 1); p.clips.push_back(std::move(c)); }
        else for (auto& c : p.clips) if (c.type == PClip::Auto && c.ref == ref && std::abs(c.t - q.nt) < 1e-3 && std::abs(c.d - q.nd) < 1e-3) { c.t = q.t; c.d = q.d; c.off = q.off; break; }
    }
    if (tempo1 > 0 && std::abs(p.tempo - tempo1) < 1e-6) p.tempo = tempo0;
    for (const auto& id : songs) if (std::none_of(p.clips.begin(), p.clips.end(), [&](const PClip& c) { return c.type == PClip::Audio && c.sample == id && c.warp; })) p.songs.erase(id);
    // tracks the transition had to add go again, as far as they are empty and untouched
    while (tracks && (int)p.tracks.size() > tracks && p.tracks.back() == PTrack { false, false } && std::none_of(p.clips.begin(), p.clips.end(), [&](const PClip& c) { return c.track >= (int)p.tracks.size() - 1; })) p.tracks.pop_back();
}

// ---------------------------------------------------------------- tempo
bool isTempo(const Project& p, const PClip& c) { return c.type == PClip::Auto && c.ref >= 0 && c.ref < (int)p.autos.size() && p.autos[(size_t)c.ref].addr.kind == ParamAddr::Tempo; }
bool tempoBefore(const Project& p, double t) { return std::any_of(p.clips.begin(), p.clips.end(), [&](const PClip& c) { return !c.mute && isTempo(p, c) && c.t < t; }); }

int64_t ramp(Project& p, double from, double to, double a, double b, const std::string& id, Record* log) {
    from = std::max(0.0, from); to = std::max(from + 6, to);
    a = std::clamp(a, kLow, kLow + kNorm); b = std::clamp(b, kLow, kLow + kNorm);
    const double end = to + kBeat / 4;
    if (!tempoBefore(p, from) && std::abs(p.tempo - a) > 1e-9) { if (log) { log->tempo0 = p.tempo; log->tempo1 = a; } p.tempo = a; }
    // make room: what reaches into the range is cut back, what lies inside goes
    std::vector<PClip> rest; std::vector<PClip> added;
    for (auto& c : p.clips) {
        if (!isTempo(p, c) || c.t >= end || c.t + c.d <= from) { rest.push_back(c); continue; }
        const std::string& of = p.autos[(size_t)c.ref].id;
        if (c.t < from) {
            if (c.t + c.d > end) { PClip tail = c; tail.uid = newUid(); tail.off += end - c.t; tail.d = c.t + c.d - end; tail.t = end; added.push_back(std::move(tail)); }
            if (log) log->tempoClips.push_back({ of, c.t, c.d, c.off, c.t, from - c.t, c.off, c.track, false });
            PClip x = c; x.d = from - c.t; rest.push_back(std::move(x));
        } else if (c.t + c.d > end) {
            PClip x = c; x.off += end - c.t; x.d = c.t + c.d - end; x.t = end;
            if (log) log->tempoClips.push_back({ of, c.t, c.d, c.off, x.t, x.d, x.off, c.track, false });
            rest.push_back(std::move(x));
        } else if (log) log->tempoClips.push_back({ of, c.t, c.d, c.off, 0, 0, 0, c.track, true });
    }
    rest.insert(rest.end(), added.begin(), added.end()); p.clips = std::move(rest);
    PAuto au; au.id = id; au.target = "tempo"; au.addr = p.resolve("tempo"); au.len = end - from; au.color = ops::kPalette[3];
    au.name = "Tempo " + rounded(a) + " \xe2\x86\x92 " + rounded(b);
    const float va = (float)((a - kLow) / kNorm), vb = (float)((b - kLow) / kNorm);
    au.pts = { { 0, va, 0, false, true }, { to - from, vb, 0, false, false } };
    p.autos.push_back(std::move(au));
    PClip c {}; c.type = PClip::Auto; c.ref = (int)p.autos.size() - 1; c.t = from; c.d = end - from; c.gain = 1; c.rate = 1; c.uid = newUid();
    c.track = ops::freeTrack(p, c.t, c.d); ops::growTracks(p, c.track + 1);
    p.clips.push_back(c);
    return c.uid;
}

// ---------------------------------------------------------------- curves
struct Pt { double x, v; bool smooth = false; };
/** finite, sorted and inside the clip: whatever the arithmetic before it did, nothing else is ever written */
std::vector<PAutoPoint> tidied(const PEnv& e, double end) {
    std::vector<PAutoPoint> o;
    for (const auto& q : e.pts) if (std::isfinite(q.t) && std::isfinite(q.v)) o.push_back(q);
    std::stable_sort(o.begin(), o.end(), [](const PAutoPoint& a, const PAutoPoint& b) { return a.t < b.t; });
    for (auto& q : o) q.v = std::clamp(q.v, 0.f, 1.f);
    if (o.empty() || (o.front().t >= 0 && o.back().t <= end)) return o;
    const PEnv whole { e.param, o };
    std::vector<PAutoPoint> in;
    if (o.front().t < 0) in.push_back({ 0, envValue(whole, 0), 0, false, false });
    for (const auto& q : o) if (q.t >= 0 && q.t <= end) in.push_back(q);
    if (o.back().t > end) in.push_back({ end, envValue(whole, end), 0, false, false });
    return in;
}
/** writes a curve over [first, last point] into the clip. What the user drew there is kept and the new curve put on top (dB and offsets add) */
void curve(PClip& c, const char* param, std::vector<Pt> pts, Record* log) {
    const ParamDef& d = *clipParam(param);
    PEnv mine { param, {} };
    for (const auto& q : pts) if (std::isfinite(q.x) && !std::isnan(q.v)) mine.pts.push_back({ q.x, d.norm((float)std::clamp(q.v, (double)d.min, (double)d.max)), 0, false, q.smooth });
    mine.pts = tidied(mine, c.d);
    if (mine.pts.empty()) return;
    const double x0 = mine.pts.front().t, x1 = mine.pts.back().t;
    auto e = std::find_if(c.env.begin(), c.env.end(), [&](const PEnv& x) { return x.param == param; });
    const bool had = e != c.env.end() && !e->pts.empty();
    if (e == c.env.end()) { c.env.push_back({ param, {} }); e = c.env.end() - 1; }
    Curve log_ { param, had, x0, x1, {} };
    std::vector<PAutoPoint> out = mine.pts;
    if (had) {
        const PEnv old = *e;
        for (const auto& q : old.pts) if (q.t >= x0 - 1e-3 && q.t <= x1 + 1e-3) log_.pts.push_back(q);
        std::vector<double> xs;
        for (const auto& q : mine.pts) xs.push_back(q.t);
        for (const auto& q : log_.pts) xs.push_back(std::clamp(q.t, x0, x1));
        for (double x = x0 + kBeat / 2; x < x1; x += kBeat / 2) xs.push_back(x);
        std::sort(xs.begin(), xs.end()); xs.erase(std::unique(xs.begin(), xs.end(), [](double a, double b) { return b - a < 1e-3; }), xs.end());
        out.clear();
        for (const double x : xs) {
            const double n = d.denorm(envValue(mine, x)), o = d.denorm(envValue(old, x));
            double v = std::string_view(param) == "reso" ? n : n <= kKill + .01 && std::string_view(param).substr(0, 2) == "eq" ? n : o + n - d.def;
            out.push_back({ x, d.norm((float)std::clamp(v, (double)d.min, (double)d.max)), 0, false, false });
        }
        for (const auto& q : old.pts) if (q.t < x0 - 1e-3 || q.t > x1 + 1e-3) out.push_back(q);
        std::stable_sort(out.begin(), out.end(), [](const PAutoPoint& a, const PAutoPoint& b) { return a.t < b.t; });
    }
    e->pts = std::move(out);
    if (log) log->curves.push_back(std::move(log_));
}

// ---------------------------------------------------------------- where to leave and enter a song
bool named(const std::string& s, std::initializer_list<const char*> any) {
    std::string l; for (const char ch : s) l += ch >= 'A' && ch <= 'Z' ? (char)(ch + 32) : ch;
    return std::any_of(any.begin(), any.end(), [&](const char* a) { return l.find(a) != l.npos; });
}
const PSection* sectionAt(const PSong& s, double beat) { for (const auto& q : s.sections) if (std::abs(q.beat - beat) < .5) return &q; return nullptr; }
double phrase(const PSong& s, double beat) {
    double from = 0; for (const auto& q : s.sections) if (q.beat <= beat + .5) from = q.beat;
    auto on = [&](double n) { const double m = std::fmod(beat - from + 8 * n, n); return m < .5 || n - m < .5; };
    return on(32) ? .3 : on(16) ? .2 : on(8) ? .1 : 0;
}
/** score of leaving a song with an overlap [o, o + len] when its usable beats are [lo, hi] */
double outScore(const PSong& s, double o, double len, double lo, double hi) {
    double v = phrase(s, o);
    if (const auto* q = sectionAt(s, o)) v += named(q->name, { "outro", "ende" }) ? 1.0 : named(q->name, { "break" }) ? .5 : .4;
    if (sectionAt(s, o + len)) v += .2;
    return v - 1.5 * std::max(0.0, hi - (o + len)) / std::max(1.0, hi - lo);       // every beat left out is a loss
}
double inScore(const PSong& s, double at, double len, double lo, double hi) {
    double v = phrase(s, at);
    if (const auto* q = sectionAt(s, at)) v += named(q->name, { "intro" }) ? .6 : .2;
    if (len > 0) if (const auto* q = sectionAt(s, at + len)) v += named(q->name, { "drop", "chorus", "refrain", "hook" }) ? 1.0 : .4;
    return v - 2.0 * std::max(0.0, at - lo) / std::max(1.0, hi - lo);
}
/** bar lines `step` beats apart in [lo, hi], best first */
std::vector<double> ranked(double step, double lo, double hi, const std::function<double(double)>& score) {
    std::vector<std::pair<double, double>> v;
    for (double b = std::ceil((lo - .05) / step) * step; b <= hi + .05 && v.size() < 4096; b += step) v.push_back({ score(b), b });
    std::stable_sort(v.begin(), v.end(), [](const auto& x, const auto& y) { return x.first > y.first; });
    std::vector<double> o; for (const auto& q : v) o.push_back(q.second); return o;
}
double songEnd(const PSong& s) { double e = 0; if (!s.marks.empty()) e = s.marks.back().beat; if (!s.sections.empty()) e = std::max(e, s.sections.back().beat + 32); return e; }

// ---------------------------------------------------------------- the filter curve's values for a cutoff (see clipvoice)
constexpr double kSweep0 = 60, kSweep1 = 8000;
double highpass(double hz) { return std::log(hz / 20) / std::log(400.0); }
double lowpass(double hz) { return -std::log(20000 / hz) / std::log(20000.0 / 60); }

// ---------------------------------------------------------------- keys
/** number on the Camelot wheel: C major = 8B, a fifth up is one more, the relative minor has the same number (A) */
int camelot(int root, bool minor) { return (((root + (minor ? 3 : 0)) % 12 * 7) + 7) % 12 + 1; }
/** how well a song in key (n2, m2) goes over one in (n1, m1): 0 = clashes */
double keyFit(int n1, bool m1, int n2, bool m2) {
    const int d = ((n2 - n1) % 12 + 12) % 12;
    if (m1 == m2) return d == 0 ? 1 : d == 1 || d == 11 ? .85 : d == 2 ? .65 : 0;
    return d == 0 ? .8 : 0;
}
std::string keyName(int n, bool minor) { return num(n) + (minor ? "A" : "B"); }

/** tempoA / tempoB as they are heard, keys shifted by the clips' own transposition */
Match fit(const PSong& a, const PSong& b, double pitchA, double pitchB) {
    Match m; std::string t;
    double tempo = .3, key = .5;
    if (a.bpm > 0 && b.bpm > 0) {
        m.beatRate = rateFor(b.bpm, a.bpm); m.tempoFactor = a.bpm * m.beatRate / b.bpm; m.stretch = m.tempoFactor - 1;
        tempo = std::max(0.0, 1 - std::abs(std::log2(m.tempoFactor)) * 5);
        t = rounded(a.bpm) + " auf " + rounded(b.bpm) + " BPM";
        if (m.beatRate == .5) t += " (halbes Tempo)"; else if (m.beatRate == 2) t += " (doppeltes Tempo)";
    } else { t = "Kein Taktraster, ohne Tempoabgleich"; tempo = 0; }
    if (a.root >= 0 && b.root >= 0) {
        auto shifted = [](int root, double st) { return ((root + (int)std::lround(st)) % 12 + 12) % 12; };
        const int na = camelot(shifted(a.root, pitchA), a.minor), rb = shifted(b.root, pitchB), nb = camelot(rb, b.minor);
        key = keyFit(na, a.minor, nb, b.minor);
        if (key > 0) t += ", Tonarten passen (" + keyName(na, a.minor) + ", " + keyName(nb, b.minor) + ")";
        else {
            for (int k = 1; k <= 6 && !m.semitones; k++) {
                const double up = keyFit(na, a.minor, camelot((rb + k) % 12, b.minor), b.minor), down = keyFit(na, a.minor, camelot((rb + 12 - k) % 12, b.minor), b.minor);
                if (up > 0 || down > 0) { m.semitones = up >= down ? k : -k; key = std::max(up, down) * (1 - .1 * k); }
            }
            t += ", Tonarten reiben (" + keyName(na, a.minor) + ", " + keyName(nb, b.minor) + "): " + (m.semitones > 0 ? "+" : "") + num(m.semitones) + " Halbton" + (std::abs(m.semitones) > 1 ? "\xc3\xb6ne" : "") + " hilft";
        }
    } else t += ", Tonart unbekannt";
    m.score = (float)(.6 * tempo + .4 * key); m.text = std::move(t);
    return m;
}

/** warps the parts of one song alike: what played together before still does. Returns each length factor */
std::vector<double> warpGroup(Project& p, const std::vector<int64_t>& ids, const PSong& grid, double rate) {
    const TempoMap m(p);
    for (const auto id : ids) p.songs[clip(p, id).sample] = grid;
    // the earliest one holds its place (what comes before a later one would have no room otherwise)
    PClip first = clip(p, ids.front());
    for (const auto id : ids) if (clip(p, id).t < first.t - .01) first = clip(p, id);
    const double b0 = span(p, m, first, grid).b0;
    std::vector<double> scale;
    for (const auto id : ids) {
        const PClip was = clip(p, id);
        const bool moves = was.t != first.t && !(first.warp && first.rate == (float)rate);
        // the source beat the first part would play where this one starts
        const double with = !moves ? 0 : first.warp ? b0 + (was.t - first.t) * first.rate / kPPQ : beatAt(grid, sourceAt(p, m, first, 0) + (m.seconds(was.t) - m.seconds(first.t)) * first.rate * tape(first));
        scale.push_back(warpClip(p, &m, id, grid, rate));
        if (moves) clip(p, id).t = std::max(0.0, first.t + (with - b0) * kBeat / rate);
    }
    return scale;
}
std::vector<std::string> withoutGrid(const Project& p, const std::vector<int64_t>& ids) {
    std::vector<std::string> o;
    for (const auto id : ids) { const auto& s = p.clips[(size_t)find(p, id)].sample; if (!p.songs.count(s) && std::find(o.begin(), o.end(), s) == o.end()) o.push_back(s); }
    return o;
}

bool syncClip(Project& p, int64_t uid) {
    const PSong* g = gridOf(p, uid); if (!g) return false;
    const PSong grid = *g;
    const auto all = pieces(p, members(p, uid));
    uid = all.front();
    for (const auto id : all) if (clip(p, id).type != PClip::Audio || clip(p, id).reverse) return false;
    const PClip was = clip(p, uid);
    const double rate = was.warp ? was.rate : rateFor(grid.bpm, tempoAt(p, was.t));
    warpGroup(p, all, grid, rate);
    PClip& c = clip(p, uid);
    // source beat 0 (a bar line) must fall on a project bar line: move by at most half a bar
    const double bar = p.barTicks(), b0 = beatAt(p.songs[c.sample], 0) + c.off / kPPQ;
    double shift = std::fmod(-(c.t - b0 * kBeat / c.rate), bar);
    if (shift > bar / 2) shift -= bar; else if (shift < -bar / 2) shift += bar;
    for (const auto id : all) if (clip(p, id).t + shift < -.01) { shift += bar; break; }
    if (std::abs(shift) > 1e-7) for (const auto id : all) clip(p, id).t = std::max(0.0, clip(p, id).t + shift);
    return true;
}

/** a copy of a part of clip `uid` from `at` ticks into it, `d` long */
PClip piece(const TempoMap& m, const PClip& of, double at, double d) {
    PClip c = of; c.uid = newUid(); c.d = d; c.fadeIn = c.fadeOut = 0;
    std::erase_if(c.env, [](const PEnv& e) { return e.param.rfind("tx:", 0) == 0; });
    const double prog = clipProgress(of, at);
    c.off = of.off + prog;
    if (!of.warp) c.off = of.off + (m.seconds(of.t + prog) - m.seconds(of.t)) / secPerTick(m, of.t);
    moveCurves(c, 1, at);
    return c;
}
/** puts a clip on its wished track if nothing else sounds there meanwhile, else on the next free one below */
void settle(Project& p, PClip& c) {
    auto busy = [&](int tr) { return std::any_of(p.clips.begin(), p.clips.end(), [&](const PClip& x) { return x.uid != c.uid && x.track == tr && x.t < c.t + c.d - 1e-3 && x.t + x.d > c.t + 1e-3; }); };
    while (busy(c.track)) c.track++;
    ops::growTracks(p, c.track + 1);
}
/** What follows song b in a set (later pieces of it, the songs it hands over to, their transitions and everything
 *  behind them) moves along when b's end moves, so that the later transitions stay as they are */
struct Ripple {
    int64_t b = 0; double end = 0, point = 0; std::vector<int64_t> ids; std::vector<PClip> held; std::string sample;
    static double endOf(const Project& p, int64_t id) { double e = 0; for (const auto q : members(p, id)) { const PClip& c = p.clips[(size_t)find(p, q)]; if (!c.mute) e = std::max(e, c.t + c.d); } return e; }
    Ripple(const Project& p, int64_t a, int64_t id, const std::vector<std::string>& redone) : b(id) {
        const auto own = members(p, b), other = members(p, a);
        end = point = endOf(p, b); sample = p.clips[(size_t)find(p, b)].sample;
        auto in = [](const std::vector<int64_t>& v, int64_t x) { return std::find(v.begin(), v.end(), x) != v.end(); };
        auto again = [&](const std::string& k) { return std::find(redone.begin(), redone.end(), k) != redone.end(); };
        auto take = [&](const PClip& c) { if (!in(ids, c.uid) && !in(own, c.uid) && !in(other, c.uid)) { ids.push_back(c.uid); point = std::min(point, c.t); } };
        std::vector<int64_t> queue = own; std::vector<std::string> keys;
        for (size_t i = 0; i < queue.size(); i++) {
            const PClip& c = p.clips[(size_t)find(p, queue[i])];
            for (const auto& x : p.clips) if (x.type == PClip::Audio && x.sample == c.sample && x.t >= c.t + c.d - .5 && !in(queue, x.uid) && !in(other, x.uid)) { take(x); queue.push_back(x.uid); }
            for (const auto& r : records(c)) {
                if (r.role != 'a' || again(r.key) || std::find(keys.begin(), keys.end(), r.key) != keys.end()) continue;
                keys.push_back(r.key);
                for (const auto& x : p.clips) if (x.type == PClip::Audio) for (const auto& q : records(x)) if (q.key == r.key && (q.role == 'b' || q.role == 'x') && !in(own, x.uid) && !in(other, x.uid)) { take(x); queue.push_back(x.uid); }
                for (const auto& x : p.clips) if (x.type == PClip::Auto && x.ref >= 0 && x.ref < (int)p.autos.size() && p.autos[(size_t)x.ref].id == "tx-" + r.key) take(x);
            }
        }
        if (ids.empty()) return;
        for (const auto& x : p.clips) {
            if (x.t < end - .5) continue;
            const auto rs = records(x);
            const bool redoneHelper = std::any_of(rs.begin(), rs.end(), [&](const Record& r) { return r.role == 'x' && again(r.key); })
                || (x.type == PClip::Auto && x.ref >= 0 && x.ref < (int)p.autos.size() && std::any_of(redone.begin(), redone.end(), [&](const std::string& k) { return p.autos[(size_t)x.ref].id == "tx-" + k; }));
            if (!redoneHelper) take(x);
        }
    }
    void detach(Project& p) {
        for (auto& c : p.clips) if (std::find(ids.begin(), ids.end(), c.uid) != ids.end()) held.push_back(c);
        std::erase_if(p.clips, [&](const PClip& c) { return std::find(ids.begin(), ids.end(), c.uid) != ids.end(); });
    }
    /** `key`: pieces of b that now have to be warped like it are recorded under it (empty: leave them as they are) */
    void attach(Project& p, const std::string& key) {
        if (ids.empty()) return;
        const double newEnd = endOf(p, b), delta = std::abs(newEnd - end) < 1e-6 ? 0 : newEnd - end;
        const PClip lead = p.clips[(size_t)find(p, b)];
        for (auto& c : p.markers) if (c.t >= point - .5) c.t = std::max(0.0, c.t + delta);
        for (auto& c : held) {
            const PClip was = c;
            if (delta != 0) {
                c.t = std::max(0.0, c.t + delta);
                Record r;
                for (auto& e : c.env) if (Record::unpack(e, r)) {
                    for (auto& [n, v] : r.fields) if (n == "t") { v.first += delta; v.second += delta; }
                    for (auto& q : r.tempoClips) { q.t += delta; q.nt += delta; }
                    e = r.env();
                }
            }
            p.clips.push_back(c);
            if (!key.empty() && c.type == PClip::Audio && c.sample == sample && lead.warp && !c.warp) if (const PSong* g = gridOf(p, b)) {
                const PSong grid = *g; const TempoMap m(p); const double after = c.t - newEnd;
                Record r; r.key = key; r.role = 'u'; r.scale = warpClip(p, &m, c.uid, grid, lead.rate);
                PClip& x = clip(p, c.uid); x.t = newEnd + after * r.scale; diff(r, was, x); attach_(x, r);
            }
        }
        for (const auto& c : held) { PClip& x = clip(p, c.uid); int tr = x.track; auto busy = [&] { return std::any_of(p.clips.begin(), p.clips.end(), [&](const PClip& o) { return o.uid != x.uid && o.track == tr && o.t < x.t + x.d - .01 && o.t + o.d > x.t + .01; }); }; while (busy()) tr++; x.track = tr; ops::growTracks(p, tr + 1); }
    }
    static void attach_(PClip& c, const Record& r) { c.env.push_back(r.env()); }
};
} // namespace

Match match(const PSong& a, const PSong& b) { return fit(a, b, 0, 0); }
bool beatSync(Project& p, int64_t id) { return find(p, id) >= 0 && syncClip(p, id); }
void tempoRamp(Project& p, double from, double to, double bpmA, double bpmB) { ramp(p, from, to, bpmA, bpmB, ops::freshId("a"), nullptr); }

const char* kindName(Spec::Kind k) { static const char* const n[] = { "\xc3\x9c" "berblenden", "Bass-Tausch", "Filterfahrt", "Echo-Ausklang", "Bremse", "Backspin", "Loop-Roll", "Schnitt" }; return k >= 0 && k < Spec::count ? n[k] : ""; }
const char* kindHint(Spec::Kind k) {
    static const char* const n[] = {
        "Der eine Song wird leiser, w\xc3\xa4hrend der andere bei gleicher Gesamtlautst\xc3\xa4rke einsetzt.",
        "\xc3\x9c" "berblenden, bei dem in der Mitte auf der Eins der Bass den Song wechselt.",
        "Der alte Song verschwindet im Hochpass, der neue \xc3\xb6""ffnet sich aus dem Tiefpass.",
        "Der letzte Schlag hallt leiser werdend nach, der neue Song startet auf der Eins.",
        "Der alte Song bremst wie ein Plattenteller, dann setzt der neue ein.",
        "Der alte Song wird r\xc3\xbc" "ckw\xc3\xa4rts weggezogen, dann setzt der neue ein.",
        "Der letzte Takt wird in immer k\xc3\xbcrzeren St\xc3\xbc" "cken wiederholt, dann setzt der neue Song ein.",
        "Harter Wechsel genau auf der Eins." };
    return k >= 0 && k < Spec::count ? n[k] : "";
}

std::vector<double> outPoints(const PSong& s, double len) {
    const double hi = songEnd(s); if (s.bpm <= 0 || hi <= len) return {};
    return ranked(std::max(1, s.beatsPerBar), 0, hi - len, [&](double b) { return outScore(s, b, len, 0, hi); });
}
std::vector<double> inPoints(const PSong& s, double len) {
    const double hi = songEnd(s); if (s.bpm <= 0) return {};
    if (hi <= len) return { 0 };
    return ranked(std::max(1, s.beatsPerBar), 0, hi - len, [&](double b) { return inScore(s, b, len, 0, hi); });
}

namespace {
std::vector<std::string> pairKeys(const Project& p, int64_t a, int64_t b) {
    std::vector<std::string> o;
    for (const auto x : members(p, a)) for (const auto y : members(p, b))
        for (const auto& ra : records(p.clips[(size_t)find(p, x)])) for (const auto& rb : records(p.clips[(size_t)find(p, y)])) if (ra.key == rb.key && ra.role == 'a' && rb.role == 'b' && std::find(o.begin(), o.end(), ra.key) == o.end()) o.push_back(ra.key);
    return o;
}
}

bool untransition(Project& p, int64_t a, int64_t b) {
    if (find(p, a) < 0 || find(p, b) < 0) return false;
    a = members(p, a).front(); b = members(p, b).front();
    auto keys = pairKeys(p, a, b);
    if (keys.empty()) { keys = pairKeys(p, b, a); std::swap(a, b); }
    if (keys.empty()) return false;
    Ripple rest(p, a, b, keys);
    for (const auto& k : keys) undo(p, k);
    if (find(p, b) < 0) return true;
    rest.b = members(p, b).front(); rest.detach(p); rest.attach(p, {});
    return true;
}

std::vector<int64_t> transition(Project& p, int64_t a, int64_t b, const Spec& spec) {
    auto audio = [&](int64_t id) { const int i = find(p, id); return i >= 0 && p.clips[(size_t)i].type == PClip::Audio; };
    if (a == b || !audio(a) || !audio(b)) return {};
    if (const auto& g = clip(p, a).group; !g.empty() && g == clip(p, b).group) return {};

    // whichever stem was named, the leading one stands for its song
    a = members(p, a).front(); b = members(p, b).front();

    // take back what an earlier run did with this way out of a or this way into b
    std::vector<std::string> old = pairKeys(p, a, b); std::string pair; double keptLength = 0;
    if (old.empty()) old = pairKeys(p, b, a);
    if (!old.empty()) { pair = old.front(); for (const auto id : members(p, a)) for (const auto& r : records(clip(p, id))) if (r.key == pair) keptLength = r.length; }
    for (const auto id : members(p, a)) for (const auto& r : records(clip(p, id))) if (r.role == 'a') old.push_back(r.key);
    for (const auto id : members(p, b)) for (const auto& r : records(clip(p, id))) if (r.role == 'b') old.push_back(r.key);
    Ripple rest(p, a, b, old);
    for (const auto& k : old) undo(p, k);
    if (!audio(a) || !audio(b)) return {};
    a = members(p, a).front(); b = members(p, b).front();
    rest.b = b; rest.detach(p);

    const Spec::Kind kind = spec.kind;
    const bool overlaps = kind == Spec::Blend || kind == Spec::BassSwap || kind == Spec::Filter;
    const double amount = std::clamp((double)spec.amount, 0.0, 1.0), bar = p.barTicks(), beat = kBeat;
    const std::string key = pair.empty() ? ops::freshId("x") : pair;
    const auto as = members(p, a), bs = members(p, b);
    auto asAll = pieces(p, as); const auto bsAll = bs;
    std::erase_if(asAll, [&](int64_t id) { return std::find(bs.begin(), bs.end(), id) != bs.end(); });
    std::vector<PClip> wasA, wasB; for (const auto id : asAll) wasA.push_back(clip(p, id)); for (const auto id : bsAll) wasB.push_back(clip(p, id));
    const int tracksBefore = (int)p.tracks.size(); const std::vector<PClip> original = p.clips;
    Record head; head.key = key; head.role = 'a';

    const PSong *ga = gridOf(p, a), *gb = gridOf(p, b);
    PSong sa, sb; if (ga) sa = *ga; if (gb) sb = *gb;
    const bool gridA = ga && !clip(p, a).reverse, gridB = gb && !clip(p, b).reverse, sync = spec.sync && gridA && gridB;
    const PClip a0 = clip(p, a), b0 = clip(p, b);

    // wished overlap
    double L = spec.length > 0 ? spec.length : keptLength;
    if (L <= 0) { const double o = a0.t + a0.d - b0.t; L = b0.t > a0.t && o >= bar / 2 && o <= 32 * bar && o < .75 * (std::min)(a0.d, b0.d) ? (std::max)(1.0, std::round(o / bar)) * bar : 8 * bar; }
    const double wished = L;

    // tempo of the deck before and after
    const TempoMap before(p);                                // one tempo map for all questions until the ramp is written
    double ra = 1, rb = 1, bpm0 = before.bpm(a0.t + a0.d), bpm1 = bpm0;
    std::vector<double> scaleA(asAll.size(), 1), scaleB(bs.size(), 1), shiftB(bs.size(), 0);
    if (sync) {
        ra = a0.warp ? a0.rate : 1;
        double deck = sa.bpm / ra;
        // anything else that plays at the project tempo before the change holds it where it is
        const bool others = std::any_of(p.clips.begin(), p.clips.end(), [&](const PClip& c) {
            return c.t < a0.t + a0.d - .01 && (c.type == PClip::Pattern || (c.type == PClip::Audio && !c.warp && std::find(asAll.begin(), asAll.end(), c.uid) == asAll.end() && std::find(bs.begin(), bs.end(), c.uid) == bs.end()));
        });
        if (tempoBefore(p, a0.t + a0.d) || others) { deck = before.bpm((std::max)(0.0, a0.t + a0.d - wished)); ra = a0.warp ? a0.rate : rateFor(sa.bpm, deck); }
        head.songs = withoutGrid(p, asAll); for (const auto& id : withoutGrid(p, bs)) head.songs.push_back(id);
        scaleA = warpGroup(p, asAll, sa, ra);
        syncClip(p, a);                                   // a's bar lines onto the project's
        rb = rateFor(sb.bpm, deck);
        scaleB = warpGroup(p, bs, sb, rb);
        bpm0 = deck; bpm1 = spec.ramp ? sb.bpm / rb : deck;
    }

    // where a is left and b entered: what the user dragged is taken as it is, only clamped to what is there
    const PClip ac = clip(p, a), bc = clip(p, b);
    const bool userExit = spec.exit > -1e8 && gridA, userEntry = spec.entry > -1e8 && gridB;
    const Span bs0 = gridB ? span(p, before, bc, sb) : Span { 0, 0 };
    const double entry = userEntry ? std::clamp(spec.entry, bs0.b0, (std::max)(bs0.b0, bs0.b1 - rb)) : 0;
    const double lenB = userEntry && sync ? (bs0.b1 - entry) * beat / rb : bc.d, aEnd = ac.t + ac.d;
    if (!userExit && !userEntry) {
        if (L > ac.d / 2) L = (std::max)(1.0, std::floor(ac.d / 2 / bar)) * bar;
        if (L > lenB / 2) L = (std::max)(1.0, std::floor(lenB / 2 / bar)) * bar;
    }
    L = (std::min)({ L, ac.d, (std::max)(1.0, lenB) });
    double E = aEnd, S = 0;
    if (userExit) {
        const double x = ac.warp ? (spec.exit - span(p, before, ac, sa).b0) * beat / ac.rate : (secAt(sa, spec.exit) - sourceAt(p, before, ac, 0)) / (secPerTick(before, ac.t) * ac.rate * tape(ac));
        const double least = (std::min)(beat, ac.d);
        const double at = ac.t + std::clamp(x, overlaps ? 0.0 : least, overlaps ? ac.d - least : ac.d);
        if (overlaps) { S = at; E = (std::min)(aEnd, S + L); } else { E = at; S = (std::max)(ac.t, E - L); }
    } else {
        if (sync) {
            Span r = span(p, before, ac, sa);
            double heard = 0;
            for (const auto id : as) if (const auto smp = p.sample(clip(p, id).sample)) heard = (std::max)(heard, audibleSeconds(*smp));
            if (heard > 0) r.b1 = (std::max)(r.b0, (std::min)(r.b1, beatAt(sa, heard) + .5));
            const double step = sa.beatsPerBar * (std::max)(1.0, std::round(ra)), la = L * ra / beat;
            // cuts and effects end at E; only overlapping kinds choose by where the overlap starts
            const double used = overlaps ? la : 0;
            // a keeps its end; only a better phrase point within a bar of it may take its place
            const auto c = ranked(step, (std::max)(r.b0 + la - used, r.b1 - used - step), r.b1 - used, [&](double o) { return outScore(sa, o, used, r.b0, r.b1); });
            if (!c.empty()) E = ac.t + (c.front() + used - r.b0) * beat / ra;
            E = std::floor(E / bar + .01) * bar;
        } else {
            const double line = std::floor(E / bar + .01) * bar;
            if (line - L >= ac.t - kEps) E = line;
        }
        E = (std::min)(E, aEnd);
        S = (std::max)(ac.t, E - L);
    }
    L = E - S;
    head.length = wished;

    // how the effect kinds divide the end of a: `cut` is where its ordinary playing stops
    double cut = E, fx = 0;
    if (kind == Spec::Brake) fx = spec.length > 0 ? spec.length : (amount < .34 ? 2 : amount < .75 ? 4 : 8) * beat;
    if (kind == Spec::BackSpin) fx = spec.length > 0 ? spec.length : (amount < .34 ? 1 : amount < .75 ? 2 : 4) * beat;
    if (kind == Spec::LoopRoll) fx = 2 * bar;
    fx = (std::min)(fx, (E - ac.t) * (kind == Spec::LoopRoll ? .66 : .5));
    cut = E - fx;

    // b enters
    const double start = overlaps ? S : E;
    double bIn = 0, pickup = 0;
    if (gridB) {
        const Span r = bs0;
        const double step = sb.beatsPerBar * (std::max)(1.0, std::round(rb)), lb = overlaps ? L * rb / beat : 0;
        const auto c = ranked(step, r.b0, (std::max)(r.b0, r.b1 - (std::max)(lb, step)), [&](double o) { return inScore(sb, o, lb, r.b0, r.b1); });
        bIn = userEntry ? entry : c.empty() ? r.b0 : c.front();
        if (!userEntry && !overlaps && r.b0 < bIn && bIn - r.b0 < sb.beatsPerBar) pickup = bIn - r.b0;
    }
    const PClip lead0 = clip(p, b);
    const double lead = (std::min)(pickup * beat / rb, start), newFrom = bIn - lead * rb / beat;
    double fix = 0, skip = 0;                             // ticks cut off the front of the leading part
    if (sync && (userEntry || userExit)) {                // only as far as it takes to put beats on beats
        fix = std::remainder(-(start - lead + (std::round(bIn) - newFrom) * beat / rb), beat);
        if (std::abs(fix) < 1e-7) fix = 0; else if (start - lead + fix < 0) fix += beat;
    }
    if (!sync && gridB) {
        skip = lead0.warp ? (bIn - bs0.b0) * beat / lead0.rate                       // no stretching asked for: still enter on a bar line
                          : (secAt(sb, bIn) - sourceAt(p, before, lead0, 0)) / (secPerTick(before, start) * lead0.rate * tape(lead0));
        if (!(skip < lead0.d - 1)) skip = 0;
    }
    for (size_t i = 0; i < bs.size(); i++) {
        PClip& c = clip(p, bs[i]);
        if (sync) {
            const double from = beatAt(sb, 0) + c.off / kPPQ, trim = (std::max)(0.0, newFrom - from);
            shiftB[i] = (std::min)(trim * beat / rb, c.d - 1);
            c.off += trim * beat; c.d -= shiftB[i];
            c.t = start - lead + fix + (std::max)(0.0, from - newFrom) * beat / rb;
        } else {
            const double later = c.t - lead0.t;
            shiftB[i] = std::clamp(skip - later, (std::min)(0.0, skip), (std::max)(0.0, c.d - 1));
            c.off += shiftB[i] * (c.warp ? c.rate : 1); c.d -= shiftB[i];
            c.t = start + (std::max)(0.0, later - skip);
        }
        moveCurves(c, 1, shiftB[i]); rebase(c, -shiftB[i], key);
        c.fadeIn = 0;
    }
    // the overlap cannot be longer than what is left of b
    if (overlaps) {
        const PClip& c = clip(p, b);
        E = (std::max)(S + 1, (std::min)(E, c.t + c.d)); L = E - S; cut = E;
    }

    // the outgoing clips end at `cut`
    for (const auto id : as) { PClip& c = clip(p, id); if (c.t >= cut - .01) c.mute = true; else c.d = (std::max)(1.0, (std::min)(c.d, cut - c.t)); c.fadeOut = 0; }
    const double echoStep = (std::max)(1.0, (std::min)(beat, cut - clip(p, a).t));
    // the swap of BassSwap: a bar line near the middle, inside what both songs have
    const double swapRoom = (std::min)(beat / 8, L / 8);
    double swap = std::round((S + L / 2) / bar) * bar; if (!(swap > S + swapRoom && swap < E - swapRoom)) swap = S + L / 2;

    // tempo: glide over the overlap, or switch exactly where the new song starts
    std::vector<int64_t> made;
    if (sync && spec.ramp && (std::abs(bpm1 - bpm0) > 1e-3 || std::abs(p.tempo - bpm0) > 1e-3))
        made.push_back(ramp(p, overlaps ? S : E - 6, E, bpm0, bpm1, "tx-" + key, &head));
    else if (sync && !tempoBefore(p, S) && std::abs(p.tempo - bpm0) > 1e-9) { head.tempo0 = p.tempo; head.tempo1 = bpm0; p.tempo = bpm0; }

    const TempoMap after(p);
    // other clips that play at the project tempo keep their length in seconds
    std::vector<std::pair<int64_t, PClip>> kept;
    for (auto& c : p.clips) {
        if (c.type != PClip::Audio || c.warp || std::find(asAll.begin(), asAll.end(), c.uid) != asAll.end() || std::find(bs.begin(), bs.end(), c.uid) != bs.end()) continue;
        const double heard = before.seconds(c.t + c.d) - before.seconds(c.t), d = after.tick(after.seconds(c.t) + heard) - c.t;
        if (!(d > 0) || std::abs(d - c.d) < 1e-6 * c.d) continue;
        const PClip was = c; const double k = d / c.d;
        c.off *= after.bpm(c.t) / before.bpm(c.t); c.d = d; c.fadeIn *= k; c.fadeOut *= k;
        kept.push_back({ c.uid, was });
    }
    const double ms5 = .005 * after.bpm(E) * kPPQ / 60;
    std::vector<Record> recA(asAll.size(), head), recB(bs.size());
    for (size_t i = 1; i < recA.size(); i++) { recA[i].tempoClips.clear(); recA[i].tempo0 = recA[i].tempo1 = 0; recA[i].songs.clear(); }
    for (size_t i = 0; i < asAll.size(); i++) if (std::find(as.begin(), as.end(), asAll[i]) == as.end()) recA[i].role = 'u';
    recA[0].tracks = tracksBefore;
    for (auto& r : recB) { r.key = key; r.role = 'b'; r.length = wished; }
    std::vector<PClip> extra;

    for (const auto id : as) {
        PClip& c = clip(p, id); Record& r = recA[(size_t)(std::find(asAll.begin(), asAll.end(), id) - asAll.begin())];
        const double x0 = S - c.t, x1 = E - c.t;
        const PClip source = c;
        if (c.mute) continue;                             // starts after the song was left
        const bool there = c.t + c.d >= cut - .5;         // still sounding where the effect begins
        auto part = [&](double at, double d, double t) { PClip x = piece(after, source, at, d); x.t = t; return x; };
        switch (kind) {
        case Spec::Blend: c.fadeOut = std::clamp(c.t + c.d - S, 0.0, c.d); c.fadeShape = 1; break;
        case Spec::BassSwap: {
            c.fadeOut = std::clamp(c.t + c.d - S, 0.0, c.d); c.fadeShape = 1;
            const double m = swap - c.t, w = swapRoom;
            // the clip fades with cos, the bass is lifted back so that exactly one full bass plays
            std::vector<Pt> v;
            for (int k = 0; k <= 4; k++) { const double x = x0 + (std::max)(0.0, m - w - x0) * k / 4; v.push_back({ x, -20 * std::log10((std::max)(1e-3, std::cos((x - x0) / L * 1.5707963267948966))) }); }
            v.push_back({ m, kKill }); v.push_back({ x1, kKill });
            curve(c, "eqL", v, &r);
            break;
        }
        case Spec::Filter: {
            // the incoming low-pass and the outgoing high-pass sit on the same frequency and rise together from 60 Hz
            // to 8 kHz: what one song loses the other one brings, so the level stays and no long fade is needed
            const double w = L / 16;
            c.fadeOut = std::clamp(c.t + c.d - (E - w), 0.0, c.d); c.fadeShape = 1;
            curve(c, "filter", { { x0, 0 }, { x0 + w, highpass(kSweep0) }, { x1 - w, highpass(kSweep1) }, { x1, 1 } }, &r);
            curve(c, "reso", { { x0, 8 + 10 * amount }, { x1, 8 + 10 * amount } }, &r);
            break;
        }
        case Spec::EchoOut: {
            c.fadeOut = (std::min)(ms5, c.d);
            if (!there) break;
            const double step = echoStep, len = spec.length > 0 ? spec.length : 2 * bar, fb = .5 + .35 * amount;
            const int n = std::clamp((int)std::floor(len / step + .01), 1, 32);
            for (int k = 0; k < n; k++) {
                PClip x = part((std::max)(0.0, cut - step - c.t), step, E + k * step);
                x.gain = (float)(c.gain * std::pow(fb, k + 1)); x.fadeIn = x.fadeOut = ms5;
                curve(x, "filter", { { 0, .45 * (k + 1) / n }, { step, .45 * (k + 1) / n } }, nullptr);
                extra.push_back(std::move(x));
            }
            break;
        }
        case Spec::Brake: {
            if (!there) break;
            PClip x = part(c.d, fx, cut);
            x.keepPitch = false; x.fadeIn = (std::min)(ms5, fx); x.fadeOut = fx / 8; c.fadeOut = (std::min)(ms5, c.d);
            curve(x, "speed", { { 0, 1 }, { fx * .5, .65 }, { fx * .8, .3 }, { fx, 0 } }, nullptr);
            extra.push_back(std::move(x));
            break;
        }
        case Spec::BackSpin: {
            if (!there) break;
            const double sec = (std::min)(sourceAt(p, after, c, c.d), fileSeconds(p, c));
            PClip x = piece(after, c, c.d, fx);
            x.t = cut; x.warp = false; x.stretch = false; x.reverse = !c.reverse; x.rate = 1; x.keepPitch = false; x.fadeIn = ms5; x.fadeOut = fx / 2;
            std::erase_if(x.env, [](const PEnv& e) { return e.param == "speed"; });
            x.off = (std::max)(0.0, fileSeconds(p, c) - sec) / (secPerTick(after, cut) * std::exp2(x.pitch / 12.0));
            curve(x, "speed", { { 0, 1 }, { fx * .15, 2 }, { fx * .6, 1.3 }, { fx, .2 } }, nullptr);
            extra.push_back(std::move(x));
            break;
        }
        case Spec::LoopRoll: {
            if (!there) break;
            const double unit = fx / 2, from = (std::max)(0.0, cut - unit - c.t);    // unit: one bar, smaller for tiny clips
            const double lens[] = { .5, .5, .25, .25, .125, .125, .125, .125 };
            double at = cut;
            for (int k = 0; k < 8; k++) {
                const double len = lens[k] * unit, f = (.2 + .6 * amount) * (k + 1) / 8;
                PClip x = part(from, len, at); x.fadeIn = x.fadeOut = ms5;
                curve(x, "filter", { { 0, f }, { len, f } }, nullptr);
                extra.push_back(std::move(x)); at += len;
            }
            break;
        }
        default: c.fadeOut = (std::min)(ms5, c.d); c.fadeShape = 0; break;
        }
    }

    const Match m = gridA && gridB ? fit(sa, sb, a0.pitch, b0.pitch) : Match {};
    for (size_t i = 0; i < bs.size(); i++) {
        PClip& c = clip(p, bs[i]); Record& r = recB[i];
        const double x0 = start - c.t, len = L;                          // x0: where the transition starts, seen from this part
        switch (kind) {
        case Spec::Blend: c.fadeIn = std::clamp(x0 + len, (std::min)(ms5, c.d), c.d); c.fadeShape = 1; break;
        case Spec::BassSwap: {
            c.fadeIn = std::clamp(x0 + len, (std::min)(ms5, c.d), c.d); c.fadeShape = 1;
            const double mid = swap - c.t, w = swapRoom;
            std::vector<Pt> v { { x0, kKill }, { mid, kKill } };
            for (int k = 0; k <= 4; k++) { const double x = mid + w + (std::max)(0.0, x0 + len - mid - w) * k / 4; v.push_back({ x, -20 * std::log10((std::max)(1e-3, std::sin((x - x0) / len * 1.5707963267948966))) }); }
            curve(c, "eqL", v, &r);
            break;
        }
        case Spec::Filter: {
            const double w = len / 16;
            c.fadeIn = std::clamp(x0 + w, (std::min)(ms5, c.d), c.d); c.fadeShape = 1;
            curve(c, "filter", { { x0, lowpass(kSweep0) }, { x0 + w, lowpass(kSweep0) }, { x0 + len - w, lowpass(kSweep1) }, { x0 + len, 0 } }, &r);
            curve(c, "reso", { { x0, 8 + 10 * amount }, { x0 + len, 8 + 10 * amount } }, &r);
            break;
        }
        default: c.fadeIn = (std::min)(ms5, c.d); c.fadeShape = 0; break;
        }
        if (spec.matchKey && m.semitones && (overlaps || kind == Spec::EchoOut)) {
            const double hold = overlaps ? len : 2 * bar, back = (std::min)(hold + 4 * bar, (std::max)(hold + 1, lead0.d));
            curve(c, "pitch", { { x0, (double)m.semitones }, { x0 + hold, (double)m.semitones, true }, { x0 + back, 0 } }, &r);
        }
    }

    // tracks: two songs that sound together never share one, so nothing crossfades twice
    for (const auto id : bs) settle(p, clip(p, id));
    for (auto& x : extra) { Record r; r.key = key; attach(x, r); settle(p, x); made.push_back(x.uid); p.clips.push_back(x); }
    for (size_t i = 0; i < asAll.size(); i++) {
        PClip& c = clip(p, asAll[i]); diff(recA[i], wasA[i], c); recA[i].scale = scaleA[i];
        attach(c, recA[i]); made.push_back(c.uid);
    }
    for (size_t i = 0; i < bs.size(); i++) {
        PClip& c = clip(p, bs[i]); diff(recB[i], wasB[i], c); recB[i].scale = scaleB[i]; recB[i].shift = shiftB[i];
        attach(c, recB[i]); made.push_back(c.uid);
    }
    for (const auto& [id, was] : kept) { PClip& c = clip(p, id); Record r; r.key = key; r.role = 'u'; diff(r, was, c); attach(c, r); made.push_back(id); }
    rest.attach(p, key);
    return made;
}
} // namespace tk::mix
