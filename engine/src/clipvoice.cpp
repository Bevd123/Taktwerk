#include "clipvoice.h"
#include <algorithm>
#include "tk/stretch.h"

namespace tk {
namespace {
enum { kGain, kPitch, kSpeed, kPan, kEqL, kEqM, kEqH, kFilter, kReso };
constexpr double kStop = .03, kCross = .02, kEdit = .02;
constexpr int kGrace = 64;            // frames a joined voice waits for its successor
constexpr double kTinyFade = .01;     // ticks
constexpr int kTaps = 8, kPhases = 256;
/** windowed sinc, 8 taps; exact at integer positions, so speed 1 is transparent */
struct Sinc {
    float c[kPhases + 1][kTaps];
    Sinc() {
        for (int p = 0; p <= kPhases; p++) {
            double sum = 0, w[kTaps];
            for (int k = 0; k < kTaps; k++) {
                const double x = k - 3 - (double)p / kPhases, u = x / (kTaps / 2);
                const double sinc = std::abs(x) < 1e-9 ? 1 : std::sin(kPi * x) / (kPi * x);
                w[k] = std::abs(u) >= 1 ? 0 : sinc * (.42 + .5 * std::cos(kPi * u) + .08 * std::cos(2 * kPi * u)); sum += w[k];
            }
            for (int k = 0; k < kTaps; k++) c[p][k] = (float)(w[k] / sum);
        }
    }
};
const Sinc& sincTable() { static const Sinc t; return t; }
/** faster than the file: 24 taps with the cutoff lowered with the speed, in eighths of an octave, so that nothing folds back */
struct Band {
    static constexpr int T = 24, C = 33;
    std::vector<float> c;
    Band() : c((size_t)C * (kPhases + 1) * T) {
        for (int q = 0; q < C; q++) for (int p = 0; p <= kPhases; p++) {
            const double cut = .9 * std::exp2(-q / 8.0); double sum = 0, w[T];
            for (int k = 0; k < T; k++) {
                const double x = k - (T / 2 - 1) - (double)p / kPhases, u = x / (T / 2), y = kPi * cut * x;
                w[k] = std::abs(u) >= 1 ? 0 : (std::abs(y) < 1e-9 ? 1 : std::sin(y) / y) * (.42 + .5 * std::cos(kPi * u) + .08 * std::cos(2 * kPi * u)); sum += w[k];
            }
            for (int k = 0; k < T; k++) row(q, p)[k] = (float)(w[k] / sum);
        }
    }
    float* row(int q, int p) { return &c[(size_t)((q * (kPhases + 1) + p) * T)]; }
    const float* row(int q, int p) const { return &c[(size_t)((q * (kPhases + 1) + p) * T)]; }
};
const Band& bandTable() { static const Band t; return t; }
float shapeFade(double x, bool power) { x = clampv(x, 0.0, 1.0); return (float)(power && x < 1 ? std::sin(x * (double)kPi / 2) : x); }
}

void SongClock::set(int64_t frame, double tick, double spt) {
    while (n && a[(size_t)n - 1].frame >= frame) n--;
    if (n == (int)a.size()) { std::copy(a.begin() + 1, a.end(), a.begin()); n--; }
    // events arrive rounded to frames; where the change follows from the one before, keep the exact fraction
    double origin = (double)frame;
    if (n) { const At& p = a[(size_t)n - 1]; const double want = p.origin + (tick - p.tick) * p.spt * sr; if (std::abs(want - origin) <= 1) origin = want; }
    a[(size_t)n++] = { frame, origin, tick, spt };
}
const SongClock::At& SongClock::at(int64_t frame) const {
    static const At start { 0, 0, 0, 60 / (130.0 * kPPQ) };
    for (int i = n; i-- > 0;) if (a[(size_t)i].frame <= frame) return a[(size_t)i];
    return n ? a[0] : start;
}

void StretchPool::prepare(double sampleRate, int spares) {
    for (int k = 0; k < std::min(spares, 16); k++) if (!slot[(size_t)k].load()) { auto x = std::make_unique<RtStretch>(); x->prepare(sampleRate); slot[(size_t)k] = x.release(); }
}
std::unique_ptr<RtStretch> StretchPool::take() {
    for (auto& x : slot) if (RtStretch* p = x.exchange(nullptr)) return std::unique_ptr<RtStretch>(p);
    return nullptr;
}
void StretchPool::give(std::unique_ptr<RtStretch>& p) {
    for (auto& x : slot) { RtStretch* none = nullptr; if (x.compare_exchange_strong(none, p.get())) { (void)p.release(); return; } }
}
void ClipPlayer::claim(int w) {
    const int other = w ^ 1; if (!stretching || st[w]) return;
    if (!v[other].on && st[other]) { st[w].swap(st[other]); return; }
    if (pool) st[w] = pool->take();
    if (!st[w] && st[other]) { v[other].on = false; st[w].swap(st[other]); }       // none left: the fading voice has to go
}

SamplePtr ClipPlayer::bufferFor(const Project& P, const PClip& c) {
    SamplePtr s = P.sample(c.sample); if (!s) return s;
    const double rate = c.rate > 0 ? c.rate : 1; const auto song = P.songs.find(c.sample); const bool warped = c.warp && song != P.songs.end() && song->second.bpm > 0;
    const bool st = !warped && c.stretch && (std::abs(rate - 1) > .0005 || c.pitch != 0);
    return st || c.reverse ? clipSample(s, c.reverse, !warped && c.stretch, rate, c.pitch) : s;
}

ClipPlayer::ClipPlayer(ProjectPtr p, std::shared_ptr<const TempoMap> m, int index, SamplePtr buffer, double sampleRate, const ClipPlayer* was)
    : project(std::move(p)), map(std::move(m)), s(std::move(buffer)), sr(sampleRate) {
    clip = &project->clips[(size_t)index]; const PClip& c = *clip;
    insert = c.insert; time = ClipTime(*project, c, *map);
    for (int k = 0; k < (int)clipParams().size() && k < 9; k++) env[k] = clipEnv(c, clipParams()[(size_t)k].id);
    const double rate = c.rate > 0 ? c.rate : 1, vari = std::exp2(c.pitch / 12.0); const bool warped = time.warped();
    plainSpeed = c.stretch ? 1 : rate * vari;
    base = !warped && c.stretch ? 1 / rate : 1;
    natural = warped ? 1 : plainSpeed;
    rampIn = c.fadeIn > kTinyFade ? c.fadeIn : 0; rampOut = c.fadeOut > kTinyFade ? c.fadeOut : 0;
    smooth = warped || env[kSpeed] || env[kPitch];
    shaped = warped; for (const PEnv* e : env) shaped |= e != nullptr;
    stretching = env[kPitch] || (c.keepPitch && (warped || env[kSpeed])) || (warped && c.pitch != 0);
    sincTable(); bandTable(); (void)was;
}
bool ClipPlayer::continues(const ClipPlayer& b) const {
    const PClip& x = *clip; const PClip& y = *b.clip;
    if (std::abs(x.t + x.d - y.t) > 1e-6 || x.track != y.track || x.sample != y.sample || insert != b.insert || x.gain != y.gain || x.pitch != y.pitch || x.rate != y.rate
        || x.stretch != y.stretch || x.reverse != y.reverse || x.warp != y.warp || x.keepPitch != y.keepPitch || x.fadeShape != y.fadeShape || rampOut != 0 || b.rampIn != 0 || s != b.s) return false;
    if ((env[kSpeed] != nullptr) != (b.env[kSpeed] != nullptr) || (env[kPitch] != nullptr) != (b.env[kPitch] != nullptr)) return false;
    if ((env[kEqL] || env[kEqM] || env[kEqH]) != (b.env[kEqL] || b.env[kEqM] || b.env[kEqH])) return false;
    if (std::abs(time.source(x.d) - b.time.source(0)) > 1e-4) return false;
    for (int k = 0; k < 9; k++) { const ParamDef& d = clipParams()[(size_t)k]; if (std::abs(value(k, x.d) - b.value(k, 0)) > (d.max - d.min) * 1e-4f) return false; }
    return true;
}
void ClipPlayer::link(std::vector<ClipPlayer>& all, const std::vector<const ClipPlayer*>& was, StretchPool& spares) {
    std::vector<int> order; for (int i = 0; i < (int)all.size(); i++) if (!all[(size_t)i].isGhost) order.push_back(i);
    auto key = [&](int i) { const PClip& c = *all[(size_t)i].clip; return std::make_pair(c.track, c.t); };
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return key(a) < key(b); });
    for (int i : order) {
        ClipPlayer& a = all[(size_t)i]; const std::pair<int, double> at { a.clip->track, a.clip->t + a.clip->d - 1e-6 };
        for (auto j = std::lower_bound(order.begin(), order.end(), at, [&](int b, const std::pair<int, double>& v) { return key(b) < v; }); j != order.end() && key(*j).first == at.first && key(*j).second <= at.second + 2e-6; ++j) {
            ClipPlayer& b = all[(size_t)*j];
            if (*j != i && b.prev < 0 && a.continues(b)) { a.next = &b; b.prev = i; break; }
        }
    }
    // one voice walks through a chain, so all of it needs the same kind of voice
    for (int i : order) if (all[(size_t)i].prev < 0) {
        bool shaped = false, stretching = false, smooth = false; int n = 0;
        for (const ClipPlayer* p = &all[(size_t)i]; p && n <= (int)all.size(); p = p->next, n++) { shaped |= p->shaped; stretching |= p->stretching; smooth |= p->smooth; }
        n = 0;
        for (ClipPlayer* p = &all[(size_t)i]; p && n <= (int)all.size(); p = const_cast<ClipPlayer*>(p->next), n++) { p->shaped = shaped; p->stretching = stretching; p->smooth = smooth; }
    }
    // stretchers are costly: the ones of the running player are taken over in adopt()
    int count = 0; for (auto& x : all) count += x.stretching;
    for (size_t i = 0; i < all.size(); i++) {
        all[i].pool = &spares;
        if (all[i].stretching && !(was[i] && was[i]->stretching)) { all[i].st[0] = std::make_unique<RtStretch>(); all[i].st[0]->prepare(all[i].sr); }
    }
    if (count) spares.prepare(all[0].sr, count);
}
ClipPlayer ClipPlayer::ghost(const ClipPlayer& was) {
    ClipPlayer g; g.s = was.s; g.map = was.map; g.sr = was.sr; g.insert = was.insert; g.isGhost = true; return g;
}
bool ClipPlayer::sameBuffer(const PClip& c) const { return clip && clip->stretch == c.stretch && clip->reverse == c.reverse && clip->warp == c.warp; }

/* ---------- starting and stopping ---------- */
void ClipPlayer::retime(Voice& x, double tick) {
    const PClip& c = *clip; const double t = (double)x.k / sr, start = map->seconds(c.t), at = map->seconds(tick) - start, end = map->seconds(c.t + c.d) - start;
    const double spt = 60 / (map->bpm(c.t) * kPPQ);
    x.power = c.fadeShape == 1; x.into = at - t; x.left = t + std::max(0.0, end - at); x.len = end; x.fi = rampIn * spt; x.fo = rampOut * (map->constant() ? spt : 60 / (map->bpm(c.t + c.d) * kPPQ));
}
double ClipPlayer::level(const Voice& x, double t) const {
    const double at = x.into + t;
    auto shape = [&](double y) { y = clampv(y, 0.0, 1.0); return x.power && y < 1 ? std::sin(y * (double)kPi / 2) : y; };
    double g = 1;
    if (x.fi > 0) g = shape(at / x.fi);
    if (x.fo > 0) g = std::min(g, shape((x.len - at) / x.fo));
    if (x.into > 0 || x.fi > 0) g *= std::min(1.0, t / .003);      // declick a start inside the clip
    if (x.fo <= 0 && !next) g *= clampv((x.left - t) / .004, 0.0, 1.0);
    return g;
}
void ClipPlayer::begin(Voice& x, double tick, bool join) {
    const PClip& c = *clip; const double local = std::max(0.0, tick - c.t);
    claim((int)(&x - v));
    Voice fresh; x = fresh; x.on = true; x.shaped = true; x.src = s.get(); x.stretching = stretching && st[&x - v] != nullptr;
    x.power = c.fadeShape == 1; x.declick = !join && (local > 1e-6 || rampIn > 0); x.smooth = smooth; x.sec = position(local);
    if (join) x.join = x.joinLen = (int)(kCross * sr);
    x.speed = natural; x.now = evaluate(local, natural);
    for (int k = 0; k < 8; k++) { static constexpr float f[8] = { 250, 250, 250, 250, 2500, 2500, 2500, 2500 }; x.eq[k].set(k % 4 < 2 ? Svf::LP : Svf::HP, f[k], -3.0103f, 0, sr); }
    if (x.stretching) st[&x - v]->reset(x.src, x.sec);
}
/** the voice that played the previous piece goes on as this clip's voice, with everything it holds */
void ClipPlayer::takeOver(ClipPlayer& from, double clipTick) {
    Voice& a = from.v[from.cur]; const int slot = cur ^ 1;
    cur = slot; v[slot] = a; a.on = false; if (from.st[from.cur]) st[slot].swap(from.st[from.cur]);
    Voice& x = v[slot];
    if (x.shaped) return;                                                // the next segment plays a little faster or slower until it is there
    retime(x, clipTick);
    // the position goes on as it is; a difference beyond the usual rounding to frames is made up over a moment, not as a jump
    const double spt = 60 / (map->bpm(clip->t) * kPPQ), want = (clip->off * spt + map->seconds(clipTick) - map->seconds(clip->t)) * plainSpeed * s->sampleRate;
    const double off = want - (x.pos + (double)x.k * x.inc);
    if (std::abs(off) > 1.5 * x.inc) { x.ease = off; x.easeStep = off / (.15 * sr); }
}
void ClipPlayer::start(double clipTick, int64_t frame, double secPerTick, const SongClock& clock, ClipPlayer* from) {
    stop();
    const PClip& c = *clip;
    if (from && std::abs(clipTick - c.t) < .01) {
        const Voice& a = from->v[from->cur];
        if (a.on && !a.stopping && a.shaped == shaped && a.stretching == stretching) { takeOver(*from, clipTick); return; }
    }
    if (shaped) { if (clipTick >= c.t + c.d) return; cur ^= 1; begin(v[cur], clipTick, false); return; }
    double into, left;
    if (map->constant()) { into = (clipTick - c.t) * secPerTick; left = (c.t + c.d - clipTick) * secPerTick; }
    // with tempo automation the first frame is not exactly on the tick: take the place of the frame itself
    else { const double now = clipTick > c.t + 1e-3 || std::abs(clock.tick(frame) - clipTick) < .01 ? clock.tick(frame) : clipTick; into = map->seconds(now) - map->seconds(c.t); left = map->seconds(c.t + c.d) - map->seconds(now); }
    const double spt = map->constant() ? secPerTick : 60 / (map->bpm(c.t) * kPPQ), off = (c.off * spt + into) * plainSpeed;
    if (off < -2 / s->sampleRate || off >= s->seconds() || left <= 0) return;
    cur ^= 1; Voice& x = v[cur]; Voice fresh; x = fresh; x.on = true; x.src = s.get();
    x.pos = off * s->sampleRate; x.inc = plainSpeed * s->sampleRate / sr; x.into = into; x.left = left; x.len = c.d * secPerTick; x.fi = rampIn * secPerTick; x.fo = rampOut * secPerTick; x.power = c.fadeShape == 1;
    if (!map->constant()) retime(x, map->tick(map->seconds(c.t) + into));
}
void ClipPlayer::fadeOut(Voice& x, bool cross) {
    if (!x.on || x.stopping) return;
    x.stopping = true; x.cross = cross; x.stopLeft = (int)((cross ? kCross : kStop) * sr);
}
void ClipPlayer::stop() { fadeOut(v[cur], false); }

/** the running voice cannot reach the new position smoothly: a second voice starts there and they cross fade */
void ClipPlayer::relock(int64_t frame, const SongClock& clock) {
    fadeOut(v[cur], true); cur ^= 1;
    const double tick = clock.tick(frame);
    if (tick >= clip->t + clip->d) { v[cur].on = false; return; }
    begin(v[cur], tick, true);
}
/** the running voice cannot get to where the clip is now by playing on */
bool ClipPlayer::jumped(const Voice& x, double tick) const {
    if (isGhost || !x.on || x.stopping) return false;
    if (!x.shaped) return shaped;                                       // the first curve was drawn while it plays
    if (x.src != s.get() || x.stretching != (stretching && st[&x - v] != nullptr)) return true;
    return tick < clip->t + clip->d && std::abs(position(tick - clip->t) - x.sec) > (x.stretching ? .04 : .005);
}

/* ---------- curves ---------- */
float ClipPlayer::value(int k, double local) const { const ParamDef& d = clipParams()[(size_t)k]; return env[k] ? d.denorm(envValue(*env[k], local)) : d.def; }
ClipPlayer::Par ClipPlayer::evaluate(double local, double speed) const {
    const PClip& c = *clip; Par p;
    local = clampv(local, 0.0, c.d);
    float fade = rampIn > 0 ? shapeFade(local / rampIn, c.fadeShape == 1) : 1;
    if (rampOut > 0) fade = std::min(fade, shapeFade((c.d - local) / rampOut, c.fadeShape == 1));
    auto db = [&](int k) { const float x = value(k, local); return x <= clipParams()[(size_t)k].min + .01f ? 0.f : dbGain(x); };
    p.gain = fade * (env[kGain] ? db(kGain) : 1.f);
    if (env[kSpeed]) p.gain *= (float)clampv(speed / (.05 * std::max(1e-6, natural)), 0.0, 1.0);       // a standing record is silent
    if (env[kPan]) { const float x = value(kPan, local), a = (x <= 0 ? x + 1 : x) * kPi / 2; if (x < 0) { p.lr = std::cos(a); p.rr = std::sin(a); } else if (x > 0) { p.ll = std::cos(a); p.rl = std::sin(a); } }
    if (env[kEqL] || env[kEqM] || env[kEqH]) { p.eqWet = 1; if (env[kEqL]) p.eqL = db(kEqL); if (env[kEqM]) p.eqM = db(kEqM); if (env[kEqH]) p.eqH = db(kEqH); }
    if (env[kFilter]) p.filter = value(kFilter, local);
    p.reso = value(kReso, local);
    return p;
}

/* ---------- one grid segment of a shaped voice ---------- */
void ClipPlayer::makeAudio(int which, float* l, float* r, int n) {
    Voice& x = v[which];
    if (x.stretching) { st[which]->process(l, r, n, x.speed, x.pitch); x.sec = st[which]->position(); return; }
    const Sinc& t = sincTable(); const Sample& src = *x.src; const float* a = src.left(); const float* b = src.right(); const int frames = src.frames(); const double step = x.speed / sr;
    const double ratio = x.speed * src.sampleRate / sr;                 // source frames per output frame
    if (x.smooth && ratio > 1.001) {
        const Band& band = bandTable(); const int q = std::min(Band::C - 1, (int)std::ceil(8 * std::log2(ratio) - 1e-9));
        for (int i = 0; i < n; i++, x.sec += step) {
            const double at = x.sec * src.sampleRate, whole = std::floor(at); float yl = 0, yr = 0;
            if (whole >= -Band::T && whole < frames + Band::T) {
                const int f = (int)whole, from = f - (Band::T / 2 - 1); const double ph = (at - whole) * kPhases; const int p = std::min((int)ph, kPhases - 1); const float mix = (float)(ph - p);
                const float* c0 = band.row(q, p); const float* c1 = band.row(q, p + 1);
                for (int k = std::max(0, -from); k < std::min(Band::T, frames - from); k++) { const float w = c0[k] + mix * (c1[k] - c0[k]); yl += a[from + k] * w; yr += b[from + k] * w; }
            }
            l[i] = yl - yl == 0 ? yl : 0.f; r[i] = yr - yr == 0 ? yr : 0.f;
        }
        return;
    }
    for (int i = 0; i < n; i++, x.sec += step) {
        const double at = x.sec * src.sampleRate; const double whole = std::floor(at); float yl = 0, yr = 0;
        if (!x.smooth) {                                                // level curves only: the sound of the plain clip
            const int f = (int)whole; const float q = (float)(at - whole);
            if (f >= 0 && f < frames) { const float l1 = f + 1 < frames ? a[f + 1] : 0.f, r1 = f + 1 < frames ? b[f + 1] : 0.f; yl = a[f] + q * (l1 - a[f]); yr = b[f] + q * (r1 - b[f]); }
        } else if (whole >= -4 && whole < frames + 4) {
            const int f = (int)whole; const double ph = (at - whole) * kPhases; const int p = std::min((int)ph, kPhases - 1); const float mix = (float)(ph - p);
            for (int k = 0; k < kTaps; k++) { const int q = f - 3 + k; if (q < 0 || q >= frames) continue; const float w = t.c[p][k] + mix * (t.c[p + 1][k] - t.c[p][k]); yl += a[q] * w; yr += b[q] * w; }
        }
        l[i] = yl - yl == 0 ? yl : 0.f; r[i] = yr - yr == 0 ? yr : 0.f;
    }
}
void ClipPlayer::segment(int which, int64_t frame, const SongClock& clock) {
    Voice& x = v[which]; x.used = x.have = 0;
    const SongClock::At& now = clock.at(frame); const double tick = clock.tick(frame);
    const double sec = map->seconds(tick);
    int n = kGrid - (int)(std::llround(sec * sr) & (kGrid - 1));
    double endIn = 1e18; Par to = x.now;
    if (!x.stopping) {
        const PClip& c = *clip; endIn = std::ceil((c.t + c.d - tick) * now.spt * sr - 1e-6);
        if (next) { if (endIn <= -kGrace) fadeOut(x, false); endIn = 1e18; }         // the successor takes the voice over at the joint
        else if (endIn <= 0) { x.on = false; return; }
    }
    if (!x.stopping) {
        const PClip& c = *clip;
        n = (int)std::min<double>(n, endIn);
        // a grid point beyond a joint is read from the piece that holds it
        const double dt = n / sr, local = tick - c.t, ahead = local + dt / now.spt;
        const ClipPlayer& there = next && ahead >= c.d ? *next : *this; const double on = &there == this ? ahead : ahead - c.d;
        // the speed comes from one mapping only: a tiny offset between the pieces must not end up in it as a jump
        const double p0 = position(local), p1 = position(ahead);
        const double err = p0 - x.sec;
        const double nominal = (p1 - p0) / dt;
        // rounding errors at once; a real offset (after an edit) by playing slightly faster or slower, never by a jump
        const double nudge = std::abs(err) <= 1e-7 ? err / dt : clampv(err / .15, -.06 * std::max(.25, nominal), .06 * std::max(.25, nominal));
        x.speed = std::max(0.0, nominal + nudge);
        const double semi = env[kPitch] ? value(kPitch, clampv(local, 0.0, c.d)) : 0, warpSemi = time.warped() ? c.pitch : 0;
        const bool keeps = c.keepPitch && (time.warped() || env[kSpeed]);
        x.pitch = (keeps ? natural : x.speed) * std::exp2((semi + warpSemi) / 12);
        // the stretcher resamples plainly when speed equals pitch: do not let rounding noise switch it back and forth
        if (x.stretching && std::abs(x.speed - x.pitch) < 2e-4 * x.pitch) x.speed = x.pitch;
        to = there.evaluate(on, nominal);
        if (x.blend > 0) {
            x.blend = std::max(0.f, x.blend - (float)(dt / kEdit));
            auto mix = [&](float Par::*m) { to.*m += (x.was.*m - to.*m) * x.blend; };
            for (auto m : { &Par::gain, &Par::ll, &Par::lr, &Par::rl, &Par::rr, &Par::eqL, &Par::eqM, &Par::eqH, &Par::eqWet, &Par::filter, &Par::reso }) mix(m);
        }
    }
    makeAudio(which, x.l, x.r, n);
    const Par from = x.now; x.now = to;
    const float step = 1.f / (float)n;
    auto ramp = [&](float a, float b, float k) { return a + (b - a) * k; };
    if (from.eqWet > 0 || to.eqWet > 0) for (int i = 0; i < n; i++) {
        const float k = (float)(i + 1) * step, wet = ramp(from.eqWet, to.eqWet, k), gl = ramp(from.eqL, to.eqL, k), gm = ramp(from.eqM, to.eqM, k), gh = ramp(from.eqH, to.eqH, k);
        float* ch[2] = { x.l + i, x.r + i };
        for (int q = 0; q < 2; q++) {
            const float in = *ch[q], low = x.eq[1].tick(x.eq[0].tick(in, q), q), rest = x.eq[3].tick(x.eq[2].tick(in, q), q), mid = x.eq[5].tick(x.eq[4].tick(rest, q), q), high = x.eq[7].tick(x.eq[6].tick(rest, q), q);
            *ch[q] = in + (low * gl + mid * gm + high * gh - in) * wet;
        }
    }
    if (from.filter != 0 || to.filter != 0) {
        const float f = to.filter != 0 ? to.filter : from.filter * .001f; const bool low = f < 0;
        const float cut = low ? 20000.f * std::pow(60.f / 20000.f, -f) : 20.f * std::pow(8000.f / 20.f, f);
        x.filter[0].set(low ? Svf::LP : Svf::HP, cut, -3 + to.reso * .21f, 0, sr); x.filter[1].set(low ? Svf::LP : Svf::HP, cut, -3.0103f, 0, sr);
        for (int i = 0; i < n; i++) {
            const float wet = std::min(1.f, std::abs(ramp(from.filter, to.filter, (float)(i + 1) * step)) * 25);
            float* ch[2] = { x.l + i, x.r + i };
            for (int q = 0; q < 2; q++) { const float in = *ch[q], y = x.filter[1].tick(x.filter[0].tick(in, q), q); *ch[q] = in + (y - in) * wet; }
        }
    } else { x.filter[0].reset(); x.filter[1].reset(); }
    const double edge = .003 * sr, tail = .004 * sr;
    for (int i = 0; i < n; i++, x.played++) {
        const float k = (float)(i + 1) * step;
        float g = ramp(from.gain, to.gain, k);
        if (x.declick) g *= (float)std::min(1.0, (double)x.played / edge);
        if (!x.stopping && !next && rampOut <= 0) g *= (float)std::min(1.0, (endIn - i) / tail);
        const float a = x.l[i], b = x.r[i];
        x.l[i] = (a * ramp(from.ll, to.ll, k) + b * ramp(from.lr, to.lr, k)) * g;
        x.r[i] = (b * ramp(from.rr, to.rr, k) + a * ramp(from.rl, to.rl, k)) * g;
    }
    x.have = n;
}

/* ---------- audio ---------- */
void ClipPlayer::plain(Voice& x, float* L, float* R, int m, const float* gains) {
    const float* a = x.src->left(); const float* b = x.src->right(); const int frames = x.src->frames();
    const float decay = (float)std::exp(-1 / (.004 * sr));
    for (int k = 0; k < m; k++) {
        if (x.ease != 0) { const double d = std::abs(x.ease) <= std::abs(x.easeStep) ? x.ease : x.easeStep; x.pos += d; x.ease -= d; }
        const double t = (double)x.k / sr, p = x.pos + (double)x.k * x.inc; const int i = (int)p;
        if (i >= frames) { x.on = false; break; }
        if (t >= x.left) { if (!next) { x.on = false; break; } if (t >= x.left + kGrace / sr) fadeOut(x, false); }
        double g = level(x, t);
        if (x.lift != 0) { g += x.lift; x.lift = std::abs(x.lift) <= std::abs(x.liftStep) ? 0 : x.lift - x.liftStep; }
        if (x.join > 0) { g *= 1 - (double)x.join / x.joinLen; x.join--; }
        if (x.stopping) {
            if (--x.stopLeft < 0) { x.on = false; break; }
            if (x.cross) g *= x.stopLeft / (kCross * sr); else { x.stop *= decay; g *= x.stop; }
        }
        const float f = (float)(p - i), q = (float)g * gains[k];
        const float l1 = i + 1 < frames ? a[i + 1] : 0.f, r1 = i + 1 < frames ? b[i + 1] : 0.f;
        const float y = (a[i] + f * (l1 - a[i])) * q, z = (b[i] + f * (r1 - b[i])) * q; L[k] += y - y == 0 ? y : 0.f; R[k] += z - z == 0 ? z : 0.f;
        x.k++;
    }
}
void ClipPlayer::render(float* L, float* R, int m, int64_t frame, const SongClock& clock) {
    float gains[kMaxBlock]; for (int k = 0; k < m; k++) gains[k] = gain.next();
    const float decay = (float)std::exp(-1 / (.004 * sr));
    for (int k = 0; k < m;) {
        // both voices advance together, each in pieces that end where its segment ends
        const Voice& lead = v[cur];
        if (lead.on && (!lead.shaped || lead.used == lead.have) && jumped(lead, clock.tick(frame + k))) relock(frame + k, clock);
        int n = m - k;
        for (int w = 0; w < 2; w++) {
            Voice& x = v[w]; if (!x.on || !x.shaped) continue;
            if (x.used == x.have) segment(w, frame + k, clock);
            if (x.on) n = std::min(n, x.have - x.used);
        }
        for (Voice& x : v) {
            if (!x.on) continue;
            if (!x.shaped) { plain(x, L + k, R + k, n, gains + k); continue; }
            for (int i = 0; i < n; i++, x.used++) {
                float g = 1;
                if (x.stopping) { if (--x.stopLeft < 0) { x.on = false; break; } g = x.cross ? (float)(x.stopLeft / (kCross * sr)) : (x.stop *= decay); }
                if (x.join > 0) { g *= 1 - (float)x.join / (float)x.joinLen; x.join--; }
                L[k + i] += x.l[x.used] * g * gains[k + i]; R[k + i] += x.r[x.used] * g * gains[k + i];
            }
        }
        k += n;
    }
    if (pool && st[0] && st[1] && !v[cur ^ 1].on) pool->give(st[cur ^ 1]);
}

/* ---------- edits while playing ---------- */
void ClipPlayer::adopt(ClipPlayer& old, int64_t frame, const SongClock& clock, bool timingChanged) {
    const float want = gain.t; gain = old.gain; gain.set(isGhost ? old.gain.t : want);
    for (int k = 0; k < 2; k++) { v[k] = old.v[k]; if (old.st[k]) st[k].swap(old.st[k]); }
    cur = old.cur;
    held[0] = old.s; held[1] = old.held[0];                              // fading voices go on reading the old audio
    for (auto& x : v) if (x.on && x.src != s.get() && x.src != held[0].get() && x.src != held[1].get()) x.on = false;
    if (isGhost) { for (auto& x : v) fadeOut(x, false); return; }
    // only a change of what the curves do is eased in: an unrelated edit leaves the sound bit for bit (bookkeeping curves are not looked at)
    bool changed = !old.clip || old.clip->d != clip->d || old.clip->t != clip->t || old.clip->fadeIn != clip->fadeIn || old.clip->fadeOut != clip->fadeOut || old.clip->fadeShape != clip->fadeShape;
    for (int k = 0; k < 9; k++) changed |= (env[k] != nullptr) != (old.env[k] != nullptr) || (env[k] && old.env[k] && !(*env[k] == *old.env[k]));
    const double tick = clock.tick(frame);
    const bool own = old.clip && (old.clip->d != clip->d || old.clip->fadeIn != clip->fadeIn || old.clip->fadeOut != clip->fadeOut || old.clip->fadeShape != clip->fadeShape);
    for (auto& x : v) if (x.on && !x.stopping) {
        if (own && tick >= clip->t + clip->d) { fadeOut(x, false); continue; }            // shortened to before the playhead
        if (x.shaped) { if (changed) { x.was = x.now; x.blend = 1; } }
        else if (timingChanged || own) {
            const double t = (double)x.k / sr, before = old.level(x, t) + x.lift;
            retime(x, tick);
            x.lift = before - level(x, t); x.liftStep = x.lift / (.02 * sr);
        }
    }
}
}
