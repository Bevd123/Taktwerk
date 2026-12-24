#include "NoteTools.h"
#include <cmath>
#include <map>
#include <regex>
#include "Theory.h"

namespace ui::nt {
using tk::PNote;
static constexpr double STEP = tk::kStep, PPQ = tk::kPPQ;
static double jsRound(double x) { return std::floor(x + .5); }                       // Math.round
static double round3(double x) { return jsRound(x * 1000) / 1000; }
static float vel(double v) { return (float)std::clamp(round3(v), .02, 1.0); }
static float key(int k) { return (float)std::clamp(k, 0, 127); }
static int ik(const PNote& n) { return (int)std::lround(n.key); }

double Rng::operator()() {
    a += 0x6D2B79F5u;
    uint32_t t = (a ^ (a >> 15)) * (1u | a);
    t = (t + (t ^ (t >> 7)) * (61u | t)) ^ t;
    return (double)(t ^ (t >> 14)) / 4294967296.0;
}
bool before(const PNote& a, const PNote& b) { return a.t < b.t || (a.t == b.t && a.key < b.key); }
void sortByTime(Notes& n) { std::stable_sort(n.begin(), n.end(), before); }

bool isStepNote(const PNote& n) { return n.step || (ik(n) == 60 && std::fmod(n.t, STEP) == 0 && n.d <= STEP && !n.slide); }
bool isStepList(const Notes& n) { return std::all_of(n.begin(), n.end(), isStepNote); }
int stepIndex(const PNote& n) { return (int)std::floor(n.t / STEP); }
PNote stepNote(int i, float v) { PNote n {}; n.t = i * STEP; n.d = STEP; n.key = 60; n.vel = v; n.step = true; n.uid = tk::newUid(); return n; }
Notes everySteps(int every, int count, int offset) { Notes a; if (every < 1) return a; for (int i = offset; i < count; i += every) a.push_back(stepNote(i)); return a; }
Notes rotate(const Notes& in, double by, double len) {
    Notes a = in; if (len > 0) for (auto& n : a) if (n.t < len) n.t = std::fmod(std::fmod(n.t + by, len) + len, len);
    sortByTime(a); return a;
}
Notes randomSteps(int count, unsigned seed, double density) {
    Rng r(seed); Notes a;
    for (int i = 0; i < count; i++) { const double w = i % 4 == 0 ? 1.5 : i % 2 == 0 ? 1.1 : .7, x = r(), v = r(); if (x < density * w) a.push_back(stepNote(i, (float)(jsRound((.55 + v * .4) * 100) / 100))); }
    return a;
}

Notes copyNotes(const Notes& in, double dt, int dk) { Notes a = in; for (auto& n : a) { n.uid = tk::newUid(); n.t += dt; n.key += (float)dk; } return a; }
Extent extent(const Notes& notes) {
    if (notes.empty()) return {};
    Extent e { 1e18, 0, 127, 0 }; for (auto& n : notes) { e.a = std::min(e.a, n.t); e.b = std::max(e.b, n.t + n.d); e.lo = std::min(e.lo, ik(n)); e.hi = std::max(e.hi, ik(n)); } return e;
}
double blockSpan(const Notes& notes, double bar) {
    const auto e = extent(notes); const double l = e.b - e.a;
    for (double s : { 6, 12, 24, 48, 96, 192 }) if (l <= s && s < bar) return s;
    return std::max(1.0, std::ceil((l - .5) / bar)) * bar;
}
std::vector<Notes> chordGroups(const Notes& in, double tol) {
    Notes s = in; sortByTime(s); std::vector<Notes> out; double start = 0;
    for (auto& n : s) { if (out.empty() || n.t - start > tol) { out.push_back({}); start = n.t; } out.back().push_back(n); }
    for (auto& g : out) std::stable_sort(g.begin(), g.end(), [](const PNote& a, const PNote& b) { return a.key < b.key; });
    return out;
}
// the start of a chord group is its earliest note, not its lowest
static double groupStart(const Notes& g) { double t = g.front().t; for (auto& n : g) t = std::min(t, n.t); return t; }

Notes quantize(const Notes& in, double grid, double strength, bool start, bool end, double sw) {
    Notes a = in; if (grid <= 0) return a;
    auto q = [&](double x) { const double i = jsRound(x / grid); return i * grid + (std::fmod(i, 2.0) != 0 ? sw * grid / 2 : 0); };
    for (auto& n : a) {
        const double e = n.t + n.d;
        if (start) n.t = jsRound(n.t + (q(n.t) - n.t) * strength);
        if (end) { const double l = std::max(grid, q(e) - n.t), nd = e - n.t; n.d = std::max(1.0, jsRound(nd + (l - nd) * strength)); }
        n.t = std::max(0.0, n.t); if (start || end) n.step = false;
    }
    return a;
}
Notes swing(const Notes& in, double amount, double grid) {
    Notes a = in; if (grid <= 0) return a;
    for (auto& n : a) { const double i = jsRound(n.t / grid); if (std::fmod(i, 2.0) != 0) { n.t = jsRound(i * grid + (n.t - i * grid) + amount * grid * .6); n.step = false; } }
    return a;
}
Notes claw(const Notes& in, double period, double amount) {
    Notes a = in; const double p = std::pow(2, -amount * 1.6);
    auto f = [&](double t) { const double b = std::floor(t / period) * period, x = (t - b) / period; return b + std::pow(x, p) * period; };
    for (auto& n : a) { const double s = jsRound(f(n.t)), e = f(n.t + n.d); n.t = s; n.d = std::max(1.0, jsRound(e - s)); n.step = false; }
    return a;
}
Notes randomize(const Notes& in, const RandomOpts& o) {
    Rng r(o.seed); auto s = [&] { return r() * 2 - 1; }; Notes out = in;
    for (auto& n : out) {
        const double a = s(), b = s(), c = s(), d = s(), e = s(), f = s();
        if (o.time != 0) n.t = std::max(0.0, jsRound(n.t + a * o.time));
        if (o.len != 0) n.d = std::max(1.0, jsRound(n.d + b * o.len));
        if (o.vel != 0) n.vel = vel(n.vel + c * o.vel);
        if (o.pan != 0) n.pan = (float)std::clamp(round3(n.pan + d * o.pan), -1.0, 1.0);
        if (o.fine != 0) n.fine = (float)std::clamp(jsRound(n.fine + e * o.fine), -100.0, 100.0);
        if (o.keys != 0) { n.key = key(ik(n) + (int)jsRound(f * o.keys)); if (o.scale) n.key = (float)theory::snapKey(ik(n), o.root, *o.scale); }
        if (o.time != 0 || o.len != 0 || o.keys != 0) n.step = false;
    }
    return out;
}

Notes arpeggiate(const Notes& in, const ArpOpts& o) {
    Notes out; Rng r(o.seed); const double rate = std::max(1.0, o.rate);
    for (auto& g : chordGroups(in)) {
        Notes keys; for (int oc = 0; oc < o.oct; oc++) for (auto n : g) if (ik(n) + oc * 12 <= 127) { n.key += (float)(oc * 12); keys.push_back(n); }
        if (keys.empty()) continue;
        Notes seq = keys, rev(keys.rbegin(), keys.rend());
        auto pingpong = [](const Notes& a) { Notes s = a; for (int i = (int)a.size() - 2; i > 0; i--) s.push_back(a[(size_t)i]); return s; };
        if (o.mode == 1) seq = rev;
        if (o.mode == 2) seq = pingpong(keys);
        if (o.mode == 3) seq = pingpong(rev);
        if (o.mode == 4) { seq.clear(); int a = 0, b = (int)keys.size() - 1; while (a <= b) { seq.push_back(keys[(size_t)a++]); if (a <= b) seq.push_back(keys[(size_t)b--]); } }
        const double gt = groupStart(g); double end = 0; for (auto& n : g) end = std::max(end, n.t + n.d); const double len = end - gt;
        int i = 0;
        for (double t = 0; t < len - 1 && out.size() < 50000; i++, t += rate) {
            const int at = i / std::max(1, o.repeat);
            Notes pick = o.mode == 6 ? keys : Notes { o.mode == 5 ? keys[(size_t)(r() * (double)keys.size())] : seq[(size_t)at % seq.size()] };
            for (auto p : pick) { p.uid = tk::newUid(); p.t = gt + t; p.d = std::max(1.0, jsRound(std::min(rate, len - t) * o.gate)); p.vel = (float)std::clamp((double)p.vel * (o.accent != 0 && i % 4 ? 1 - o.accent * .6 : 1), .02, 1.0); p.step = false; out.push_back(p); }
        }
    }
    return out;
}
Notes strum(const Notes& in, double amount, int dir, double tension, double v, bool keepEnd) {
    Notes out; int gi = 0;
    for (auto& g : chordGroups(in)) {
        const bool down = dir == 1 || (dir == 2 && gi % 2 == 1); gi++; const int L = (int)g.size(); Notes q = g; if (down) std::reverse(q.begin(), q.end());
        for (int i = 0; i < L; i++) {
            PNote m = q[(size_t)i]; if (L < 2) { out.push_back(m); continue; }
            const double x = std::pow((double)i / (L - 1), std::pow(2, -tension * 2)), o = jsRound(x * amount);
            m.step = false; m.t += o; if (keepEnd) m.d = std::max(1.0, m.d - o); m.vel = vel(m.vel * (1 - v * x)); out.push_back(m);
        }
    }
    return out;
}
Notes flam(const Notes& in, double time, int count, double v) {
    Notes out;
    for (auto& n : in) {
        for (int i = count; i > 0; i--) { const double t = n.t - i * time; if (t >= 0) { PNote m = n; m.uid = tk::newUid(); m.t = t; m.d = std::max(1.0, std::min(n.d, time)); m.vel = (float)std::clamp(n.vel * std::pow(v, i), .02, 1.0); m.step = false; out.push_back(m); } }
        out.push_back(n);
    }
    return out;
}
Notes chop(const Notes& in, double rate, double gate, double fall, bool absolute) {
    Notes out; rate = std::max(1.0, rate);
    for (auto& n : in) {
        if (n.d <= rate && gate >= 1) { out.push_back(n); continue; }
        double t = n.t; int i = 0; const double e = n.t + n.d;
        while (t < e && out.size() < 50000) {
            const double next = absolute ? (std::floor(t / rate) + 1) * rate : t + rate, l = std::min(next, e) - t, x = (t - n.t) / n.d;
            PNote m = n; if (i++) m.uid = tk::newUid(); m.t = t; m.d = std::max(1.0, jsRound(l * gate)); m.vel = vel(n.vel * (fall >= 0 ? 1 - fall * x : 1 + fall * (1 - x))); m.step = false; out.push_back(m); t = next;
        }
    }
    return out;
}
Notes glue(const Notes& in, double gap) {
    Notes s = in; std::stable_sort(s.begin(), s.end(), [](const PNote& a, const PNote& b) { return a.t < b.t; });
    std::map<int, size_t> last; Notes out;
    for (auto& n : s) {
        const auto p = last.find(ik(n));
        if (p != last.end() && n.t <= out[p->second].t + out[p->second].d + gap) { PNote& q = out[p->second]; q.d = std::max(q.t + q.d, n.t + n.d) - q.t; q.step = false; }
        else { last[ik(n)] = out.size(); out.push_back(n); }
    }
    return out;
}
Notes legato(const Notes& in, int mode, double gap, double mult, double end) {
    if (mode == 1) { Notes a = in; for (auto& n : a) { n.d = std::max(1.0, jsRound(n.d * mult)); n.step = false; } return a; }
    const auto G = chordGroups(in); const double last = std::max(end, extent(in).b); Notes out;
    for (size_t i = 0; i < G.size(); i++) for (auto n : G[i]) { const double e = i + 1 < G.size() ? groupStart(G[i + 1]) : last; n.d = std::max(1.0, jsRound(e - gap - n.t)); n.step = false; out.push_back(n); }
    return out;
}
Notes slice(const Notes& in, const std::function<std::optional<double>(const PNote&)>& at) {
    Notes out;
    for (auto& n : in) {
        const auto t = at(n);
        if (!t || *t <= n.t || *t >= n.t + n.d) { out.push_back(n); continue; }
        PNote a = n, b = n; a.d = *t - n.t; b.uid = tk::newUid(); b.t = *t; b.d = n.t + n.d - *t; a.step = b.step = false; out.push_back(a); out.push_back(b);
    }
    return out;
}

Notes flipH(const Notes& in) { const auto e = extent(in); Notes a = in; for (auto& n : a) { n.t = std::max(0.0, e.a + e.b - n.t - n.d); n.step = false; } return a; }
Notes flipV(const Notes& in, int root, const std::vector<int>* scale) {
    const auto e = extent(in); Notes a = in; for (auto& n : a) { n.key = key(e.lo + e.hi - ik(n)); if (scale) n.key = (float)theory::snapKey(ik(n), root, *scale); n.step = false; } return a;
}
Notes transpose(const Notes& in, int by, int oct, int root, const std::vector<int>* scale) {
    Notes a = in; for (auto& n : a) { int k = scale ? theory::moveDegrees(ik(n), by, root, *scale) : ik(n) + by; k += oct * 12; if (k != ik(n)) n.step = false; n.key = key(k); } return a;
}
Notes invertChords(const Notes& in, int by) {
    Notes out;
    for (auto c : chordGroups(in)) {
        for (int i = 0; i < std::abs(by) && c.size() > 1; i++) {
            std::stable_sort(c.begin(), c.end(), [](const PNote& a, const PNote& b) { return a.key < b.key; });
            PNote& n = by > 0 ? c.front() : c.back();
            auto clash = [&] { for (auto& m : c) if (&m != &n && m.key == n.key) return true; return false; };
            if (by > 0) do n.key += 12; while (n.key < 116 && clash()); else do n.key -= 12; while (n.key > 11 && clash());
        }
        for (auto n : c) { n.key = key(ik(n)); n.step = false; out.push_back(n); }
    }
    return out;
}
Notes limitRange(const Notes& in, int lo, int hi) {
    if (lo > hi) std::swap(lo, hi);
    Notes a = in; for (auto& n : a) { int k = ik(n); const int k0 = k; while (k < lo && k + 12 <= hi) k += 12; while (k > hi && k - 12 >= lo) k -= 12; k = std::clamp(k, lo, hi); n.key = (float)k; if (k != k0) n.step = false; } return a;
}
Notes toScale(const Notes& in, int root, const std::vector<int>& scale) {
    Notes a = in; for (auto& n : a) { const int k = theory::snapKey(ik(n), root, scale); if (k != ik(n)) { n.key = (float)k; n.step = false; } } return a;
}

double lfoAt(int shape, double x) {
    x -= std::floor(x);
    return shape == 0 ? std::sin(x * 2 * 3.14159265358979323846) : shape == 1 ? 1 - 4 * std::abs(std::fmod(x + .75, 1.0) - .5) : shape == 2 ? 2 * x - 1 : shape == 3 ? 1 - 2 * x : x < .5 ? 1 : -1;
}
Notes lfo(const Notes& in, Prop prop, int shape, double period, double depth, double phase, std::optional<double> center) {
    const double lo = prop == Prop::Vel ? .02 : prop == Prop::Pan ? -1 : -100, hi = prop == Prop::Fine ? 100 : 1, k = prop == Prop::Vel ? .5 : prop == Prop::Pan ? 1 : 100;
    Notes a = in;
    for (auto& n : a) {
        float& f = prop == Prop::Vel ? n.vel : prop == Prop::Pan ? n.pan : n.fine;
        const double v = std::clamp(center.value_or(f) + lfoAt(shape, n.t / period + phase) * depth * k, lo, hi);
        f = (float)(prop == Prop::Fine ? jsRound(v) : round3(v));
    }
    return a;
}

/* ---------- generators ---------- */
const char* const kProgressions[8] = { "I – VI – IV – V", "I – V – VI – IV", "VI – IV – I – V", "I – IV – V – IV", "II – V – I – VI", "I – VII – VI – V", "I – III – IV – VI", "I (bleibt)" };
const char* const kBassStyles[6] = { "Grundtöne", "Achtel", "Offbeat", "Synkopen", "Oktaven", "Acid" };
const char* const kChordRhythms[5] = { "Gehalten", "Halbe", "Viertel", "Offbeat", "Synkopen" };
const char* const kDrumStyles[6] = { "House", "Hip-Hop", "Trap", "Drum & Bass", "Rock", "Reggaeton" };
const char* const kDrumRoles[6] = { "Kick", "Snare", "Clap", "Hi-Hat", "Open Hat", "Percussion" };
const char* const kArpShapes[7] = { "Auf", "Ab", "Auf/Ab", "Ab/Auf", "Zusammen/Auseinander", "Zufall", "Akkord" };
const char* const kLfoShapes[5] = { "Sinus", "Dreieck", "Sägezahn auf", "Sägezahn ab", "Rechteck" };

static PNote gen(double t, double d, int k, double v) { PNote n {}; n.t = jsRound(t); n.d = std::max(1.0, jsRound(d)); n.key = key(k); n.vel = vel(v); n.uid = tk::newUid(); return n; }
static int progAt(int prog, int b) {
    static const std::vector<int> P[8] = { { 0, 5, 3, 4 }, { 0, 4, 5, 3 }, { 5, 3, 0, 4 }, { 0, 3, 4, 3 }, { 1, 4, 0, 5 }, { 0, 6, 5, 4 }, { 0, 2, 3, 5 }, { 0 } };
    const auto& d = P[std::clamp(prog, 0, 7)]; return d[(size_t)b % d.size()];
}
Notes genMelody(const GenOpts& o) {
    Rng r(o.seed); Notes out; const int cells = (int)jsRound(o.bar / o.grid), n = (int)o.scale.size(); if (n == 0 || cells < 1) return out;
    auto rhythm = [&] { std::vector<int> a; for (int i = 0; i < cells; i++) { const double t = i * o.grid, w = std::fmod(t, PPQ) == 0 ? .95 : std::fmod(t, PPQ / 2) == 0 ? .75 : .45; if (r() < w * (.25 + o.density * .95)) a.push_back(i); } if (a.empty()) a.push_back(0); return a; };
    std::vector<int> motif[2], contour[2]; motif[0] = rhythm(); motif[1] = rhythm();
    for (int m = 0; m < 2; m++) { int p = (int)(r() * 3) * 2; for (size_t i = 0; i < motif[m].size(); i++) { contour[m].push_back(p); const int s = r() < o.leaps ? 2 + (int)(r() * 3) : 1; p += r() < .5 ? s : -s; if (p > o.range) p -= 2 * s; if (p < -2) p += 2 * s; } }
    for (int b = 0; b < o.bars; b++) {
        const int m = b % 4 == 3 || b % 2 == 1 ? 1 : 0, ch = progAt(o.prog, b); const auto& rh = motif[m]; const bool last = b == o.bars - 1;
        for (size_t i = 0; i < rh.size(); i++) {
            const double t = rh[i] * o.grid, next = i + 1 < rh.size() ? rh[i + 1] * o.grid : o.bar; int deg = contour[m][i];
            if (b > 1 && r() < .2) deg += r() < .5 ? 1 : -1;
            if (std::fmod(t, PPQ) == 0) { const int tones[5] = { 0, 2, 4, n, -n + 4 }; int best = 0; bool first = true; for (int x : tones) { const int y = ch + x - (ch > 3 ? n : 0); if (first || std::abs(y - deg) < std::abs(best - deg)) best = y; first = false; } deg = best; }
            if (last && i == rh.size() - 1) deg = 0;
            const double len = std::min(next - t, PPQ * 2);
            const double v = .62 + (std::fmod(t, PPQ) == 0 ? .2 : 0) + r() * .14;
            out.push_back(gen(b * o.bar + t, len * o.gate, theory::degreeKey(deg, o.root, o.scale, o.oct), v));
        }
    }
    return out;
}
Notes genBass(const GenOpts& o) {
    Rng r(o.seed); Notes out; const double beats = o.bar / PPQ; const int N = (int)jsRound(o.bar / STEP); if (o.scale.empty()) return out;
    std::vector<int> sync; for (int s : { 0, 3, 6, 10, 11, 14 }) if (r() < .85) sync.push_back(s);
    if (std::find(sync.begin(), sync.end(), 0) == sync.end()) sync.insert(sync.begin(), 0);
    struct Cell { bool on; int o, dg; bool a, s; }; std::vector<Cell> acid;
    for (int i = 0; i < N; i++) { Cell c; c.on = r() < .72; c.o = r() < .2 ? 1 : 0; if (r() < .25) { const int q[3] = { 2, 4, 6 }; c.dg = q[(int)(r() * 3)]; } else c.dg = 0; c.a = r() < .3; c.s = r() < .18; acid.push_back(c); }
    for (int b = 0; b < o.bars; b++) {
        const int ch = progAt(o.prog, b), deg = ch > 3 ? ch - (int)o.scale.size() : ch;
        auto k = [&](int x, int oc = 0) { return theory::degreeKey(deg + x, o.root, o.scale, o.oct + oc); };
        auto put = [&](int s, double l, int kk, double v) { if (s < N) { const double w = v + r() * .06; out.push_back(gen(b * o.bar + s * STEP, l * STEP * o.gate, kk, w)); } };
        if (o.style == 0) put(0, N, k(0), .82);
        else if (o.style == 1) for (int s = 0; s < N; s += 2) put(s, 2, k(s == N - 2 && r() < o.variation * 2 ? 4 : 0), s % 4 ? .7 : .84);
        else if (o.style == 2) for (int q = 0; q < beats; q++) put(q * 4 + 2, 2, k(0, q == beats - 1 && r() < o.variation ? 1 : 0), .84);
        else if (o.style == 3) for (size_t i = 0; i < sync.size(); i++) { const int s = sync[i]; int x = 0; if (i > 1 && r() < o.variation) { const int q[3] = { 2, 4, -1 }; x = q[(int)(r() * 3)]; } put(s, std::min((i + 1 < sync.size() ? sync[i + 1] : N) - s, 3), k(x), s % 4 ? .72 : .86); }
        else if (o.style == 4) for (int s = 0; s < N; s += 2) put(s, 2, k(0, (s / 2) % 2), s % 4 ? .7 : .85);
        else for (int s = 0; s < (int)acid.size(); s++) { const auto& c = acid[(size_t)s]; if (c.on) { const int x = r() < o.variation * .3 ? 4 : c.dg; put(s, c.s ? 1.6 : 1, k(x, c.o), c.a ? .97 : .66); } }
    }
    return out;
}
Notes genChords(const GenOpts& o) {
    Rng r(o.seed); Notes out; const double N = o.bar / STEP; if (o.scale.empty()) return out; std::vector<int> prev;
    static const std::vector<std::pair<int, int>> HITS[5] = { { { 0, -1 } }, { { 0, 8 }, { 8, 8 } }, { { 0, 4 }, { 4, 4 }, { 8, 4 }, { 12, 4 } }, { { 2, 2 }, { 6, 2 }, { 10, 2 }, { 14, 2 } }, { { 0, 3 }, { 3, 3 }, { 6, 4 }, { 11, 5 } } };
    const int rh = std::clamp(o.rhythm, 0, 4);
    for (int b = 0; b < o.bars; b++) {
        const int deg = progAt(o.prog, b); std::vector<int> keys; for (int i = 0; i < o.voices; i++) keys.push_back(theory::degreeKey(deg + i * 2, o.root, o.scale, o.oct));
        if (o.smooth && !prev.empty()) {
            auto sum = [](const std::vector<int>& a) { int s = 0; for (int x : a) s += x; return s; };
            std::vector<int> best = keys; int bd = 1 << 30;
            for (int s : { -12, 0 }) { std::vector<int> c = keys; for (int& x : c) x += s; for (int i = 0; i < o.voices; i++) { const int d = std::abs(sum(c) - sum(prev)); if (d < bd) { bd = d; best = c; } const int f = c.front(); c.erase(c.begin()); c.push_back(f + 12); } }
            keys = best;
        }
        prev = keys;
        for (auto [s, l0] : HITS[rh]) {
            if (s >= N) continue;
            const double l = l0 < 0 ? N : l0, e = std::min(l, N - s), len = e * STEP * (rh ? .9 : 1);
            for (int k : keys) { const double v = .68 + r() * .08; out.push_back(gen(b * o.bar + s * STEP, len, k, v)); }
            if (o.bass) out.push_back(gen(b * o.bar + s * STEP, len, theory::degreeKey(deg, o.root, o.scale, o.oct - 2), .78));
        }
    }
    return out;
}
// one character per 16th: 0 never … 9 always
static const char* const DRUMS[6][6] = {
    { "9000900090009002", "0000100000001001", "0000900000009000", "3070307030703071", "0090009000900090", "0020013000200103" },
    { "9000020190300010", "0000900100009002", "0000500000005000", "9060906290609064", "0000001000000030", "0002000300200010" },
    { "9000001300900200", "0000000090000001", "0000000090000000", "9394939493949396", "0000001000100020", "0001002000030010" },
    { "9000000000900100", "0000900201009003", "0000100000001000", "9091909190919092", "0000002000000020", "0020010200200102" },
    { "9000001190900010", "0000900000009001", "0000000000000000", "9090909090909090", "0000000000000030", "0000000000100011" },
    { "9000900090009000", "0009009000090090", "0001005000010050", "9090909090909090", "0020000000200000", "0010020000100203" } };
Notes genDrums(const GenOpts& o) {
    Rng r(o.seed * 31 + (uint32_t)o.role * 7 + 1); const char* pat = DRUMS[std::clamp(o.style, 0, 5)][std::clamp(o.role, 0, 5)]; const int N = (int)jsRound(o.bar / STEP); Notes out;
    double loop[16]; for (double& x : loop) x = r();
    for (int b = 0; b < o.bars; b++) for (int i = 0; i < N; i++) {
        const int p = pat[i % 16] - '0'; const double x = b % 2 ? r() * .4 + loop[i % 16] * .6 : loop[i % 16], v = r(), f = r();
        bool on = p == 9 || (p > 0 && x < p / 9.0 * (.45 + o.density * 1.3));
        if (o.fill && o.bars > 1 && b == o.bars - 1 && i >= N - 4 && (o.role == 1 || o.role == 5) && f < o.density) on = true;
        if (on) out.push_back(stepNote(b * N + i, (float)(jsRound(std::clamp((p == 9 && i % 4 == 0 ? .88 : p >= 6 ? .74 : .55) + (v - .5) * o.human * .5, .1, 1.0) * 100) / 100)));
    }
    return out;
}
int drumRole(const std::string& name) {
    std::string s = name; for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    auto has = [&](const char* re) { return std::regex_search(s, std::regex(re)); };
    return has("open|offen|\\boh\\b") ? 4 : has("kick|bass ?drum|\\bbd\\b") ? 0 : has("snare|\\bsd\\b|\\brim") ? 1 : has("clap") ? 2 : has("hat|\\bhh\\b|\\bch\\b") ? 3 : has("perc|tom|conga|bongo|shaker|cowbell|clave") ? 5 : -1;
}

/* ---------- text ---------- */
const char* noteClass(int k) { static const char* const n[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" }; return n[((k % 12) + 12) % 12]; }
std::string noteName(int k) { return noteClass(k) + std::to_string(k / 12); }
static std::string two(int v) { return (v < 10 ? "0" : "") + std::to_string(v); }
std::string fmtPos(double tick, double bar) { const double t = jsRound(tick); return std::to_string((long long)std::floor(t / bar) + 1) + ":" + two((int)std::floor(std::fmod(t, bar) / STEP) + 1) + ":" + two((int)std::fmod(t, STEP)); }
std::string fmtLen(double d) { const long long t = (long long)jsRound(d); return std::to_string(t / (long long)STEP) + ":" + two((int)(t % (long long)STEP)); }
static std::optional<std::vector<double>> numbers(const std::string& s, const char* sep) {
    std::vector<double> a; size_t i = 0; const size_t e = s.find_last_not_of(" \t"); if (e == std::string::npos) return {};
    std::string x = s.substr(s.find_first_not_of(" \t"), e + 1 - s.find_first_not_of(" \t"));
    while (true) {
        const size_t j = x.find_first_of(sep, i); const std::string part = x.substr(i, j == std::string::npos ? j : j - i);
        if (part.empty()) a.push_back(0); else { char* end = nullptr; const double v = std::strtod(part.c_str(), &end); if (*end || !std::isfinite(v)) return {}; a.push_back(v); }
        if (j == std::string::npos) return a;
        i = x.find_first_not_of(sep, j); if (i == std::string::npos) return a;
    }
}
std::optional<double> parsePos(const std::string& s, double bar) {
    const auto a = numbers(s, ":. \t"); if (!a) return {};
    auto at = [&](size_t i, double def) { return i < a->size() && (*a)[i] != 0 ? (*a)[i] : def; };
    return std::max(0.0, (at(0, 1) - 1) * bar + (at(1, 1) - 1) * STEP + at(2, 0));
}
std::optional<double> parseLen(const std::string& s) {
    std::string x = s; const auto c = x.find(','); if (c != std::string::npos) x[c] = '.';
    const auto a = numbers(x, ":"); if (!a) return {};
    return std::max(1.0, jsRound((*a)[0] * STEP + (a->size() > 1 ? (*a)[1] : 0)));
}
std::optional<int> parseKey(const std::string& in) {
    const auto a = in.find_first_not_of(" \t"), b = in.find_last_not_of(" \t"); if (a == std::string::npos) return {};
    const std::string s = in.substr(a, b - a + 1);
    static const std::regex digits("^\\d{1,6}$"), name("^([a-hA-H])(#|b|♯|♭)?(\\d{1,3})$");
    if (std::regex_match(s, digits)) return std::clamp(std::stoi(s), 0, 127);
    std::smatch m; if (!std::regex_match(s, m, name)) return {};
    static const std::map<char, int> base { { 'c', 0 }, { 'd', 2 }, { 'e', 4 }, { 'f', 5 }, { 'g', 7 }, { 'a', 9 }, { 'h', 11 }, { 'b', 11 } };
    const std::string acc = m[2].str();
    const int k = base.at((char)std::tolower((unsigned char)m[1].str()[0])) + (acc == "#" || acc == "♯" ? 1 : acc.empty() ? 0 : -1) + 12 * std::stoi(m[3].str());
    return k >= 0 && k <= 127 ? std::optional<int>(k) : std::nullopt;
}
std::optional<double> localTick(const tk::Project& p, bool song, int pattern, double len, double t) {
    if (pattern < 0 || len <= 0) return {};
    if (!song) return t;
    for (auto& c : p.clips) if (c.type == tk::PClip::Pattern && c.ref == pattern && !c.mute && t >= c.t && t < c.t + c.d) return std::fmod(std::fmod(t - c.t + c.off, len) + len, len);
    return {};
}
} // namespace ui::nt
