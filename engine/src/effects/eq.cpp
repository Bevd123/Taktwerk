// Parametric EQ, seven bands. Port of 'eq' in effects/eq.js.
#include "tk/crossfade.h"
#include "tk/fxlfo.h"
#include "tk/api.h"
namespace tk {
namespace {
constexpr int kBands = 7, kCtl = 8;       // short enough that fast Q sweeps stay smooth
enum { Off, Bell, LowShelf, HighShelf, LowCut12, LowCut24, HighCut12, HighCut24, Notch, Band };
constexpr bool twoStages(int type) { return type == LowCut24 || type == HighCut24; }
constexpr Svf::Type kType[10] = { Svf::Peak, Svf::Peak, Svf::LowShelf, Svf::HighShelf, Svf::HP, Svf::HP, Svf::LP, Svf::LP, Svf::Notch, Svf::BP };

/** control-rate glide; snaps when close so that coefficients stop being recomputed */
bool glide(Smooth& s) { if (s.y == s.t) return false; s.next(); if (std::abs(s.t - s.y) <= 1e-4f * (std::abs(s.t) + .1f)) s.y = s.t; return true; }
void flush(Svf& f) { for (int c = 0; c < 2; c++) { if (std::abs(f.c1[c]) < 1e-18f) f.c1[c] = 0; if (std::abs(f.c2[c]) < 1e-18f) f.c2[c] = 0; } }

struct EqBand { int type = Off, want = Off, was = Off; bool dirty = true; Smooth f, g, q1, q2; Svf a, b, oa, ob; CrossFade fade; int ip[4] = {}; };

/** NaN, infinity and runaway samples become silence, so that they cannot poison the filter states */
void sanitise(float* x, int n) { for (int i = 0; i < n; i++) x[i] = std::abs(x[i]) < 1e6f ? x[i] : 0.f; }

class Eq final : public Effect {
public:
    explicit Eq(const ModuleDef& d) : Effect(d), iOut(p("out")) {
        for (int b = 0; b < kBands; b++) for (int k = 0; k < 4; k++) { const char id[4] = { 'b', (char)('1' + b), "tfgq"[k], 0 }; bands[b].ip[k] = p(id); }
    }
    void prepare(double s) override {
        sr = s; phase = 0;
        for (auto& x : bands) { x.a.reset(); x.b.reset(); x.fade.prepare(s); for (auto* q : { &x.f, &x.g, &x.q1, &x.q2 }) q->time(.012, s / kCtl); x.type = x.want = (int)v[(size_t)x.ip[0]]; retarget(x, true); }
        out.time(.012, s); out.snap(dbGain(v[(size_t)iOut]));
    }
    void setParam(int i, float x, bool now) override {
        v[(size_t)i] = x; if (i == iOut) { DryWet::put(out, dbGain(x), now); return; }
        for (auto& b : bands) {
            if (i == b.ip[0]) {
                b.want = clampv((int)std::lround(x), 0, 9);
                if (now) { b.type = b.want; b.fade.stop(); retarget(b, true); }
                return;
            }
            if (i == b.ip[1] || i == b.ip[2] || i == b.ip[3]) { retarget(b, now); return; }
        }
    }
    void process(float* l, float* r, int n, const float*, const float*) override {
        sanitise(l, n); sanitise(r, n);
        for (int at = 0; at < n;) {
            if (!phase) control();
            const int m = std::min(n - at, kCtl - phase);
            for (auto& b : bands) {
                if (!b.fade.running()) { if (!idle(b)) run(b.type, b.a, b.b, l + at, r + at, m); continue; }
                float ol[kCtl], orr[kCtl]; std::copy(l + at, l + at + m, ol); std::copy(r + at, r + at + m, orr);
                if (b.was != Off) run(b.was, b.oa, b.ob, ol, orr, m);
                if (!idle(b)) run(b.type, b.a, b.b, l + at, r + at, m);
                b.fade.mix(ol, orr, l + at, r + at, l + at, r + at, m);
            }
            for (int k = at; k < at + m; k++) { const float g = ramp(out); l[k] *= g; r[k] *= g; }
            at += m; phase = (phase + m) % kCtl;
        }
    }
    /** ring time of the active bands down to -60 dB, about 2.2 Q / f per pole pair, longer for boosted signals */
    double tail() const override {
        double t = 0, boost = std::max(0.f, v[(size_t)iOut]);
        for (const auto& b : bands) {
            const int type = clampv((int)std::lround(v[(size_t)b.ip[0]]), 0, 9);
            const double g = v[(size_t)b.ip[2]], q = v[(size_t)b.ip[3]], A = std::pow(10, g / 40); double f = v[(size_t)b.ip[1]];
            const auto ring = [&](double pq) { return 2.2 * std::max(pq, .5 / pq) / std::max(8.0, f); };
            if (type == Off || (type <= HighShelf && std::abs(g) < .01)) continue;       // bells and shelves at 0 dB are transparent
            if (type == Bell) t += ring(q * A);
            else if (type == LowShelf || type == HighShelf) { f *= type == LowShelf ? 1 / std::sqrt(A) : std::sqrt(A); t += ring(.707); }
            else if (type == LowCut24 || type == HighCut24) t += ring(.541) + ring(q * 1.848);
            else t += ring(q);
            if (type <= HighShelf) boost += std::max(0.0, g); else boost += std::max(0.0, 20 * std::log10(q));
        }
        return std::max(.5, .05 + t * (1 + std::min(boost, 90.0) / 60));
    }
private:
    /** an 'off' band is a bell at 0 dB, skipped once its gain has arrived there */
    static bool idle(const EqBand& b) { return b.type == Off && b.g.y == 0 && b.g.t == 0; }
    /** targets from the parameters for the band's active type; cut Q is in dB like the WebAudio node */
    void retarget(EqBand& b, bool now) {
        const float f = v[(size_t)b.ip[1]], g = v[(size_t)b.ip[2]], q = v[(size_t)b.ip[3]];
        const bool cut = b.type >= LowCut12 && b.type <= HighCut24, two = b.type == LowCut24 || b.type == HighCut24;
        DryWet::put(b.f, f, now); DryWet::put(b.g, b.type >= Bell && b.type <= HighShelf ? g : 0.f, now);
        DryWet::put(b.q1, cut ? toDb(two ? .541f : q) : q, now); DryWet::put(b.q2, two ? toDb(q * 1.848f) : .7f, now); b.dirty = true;
    }
    static void run(int type, Svf& a, Svf& b, float* l, float* r, int n) { a.process(l, r, n); if (twoStages(type)) b.process(l, r, n); }
    /** the new type starts from the state of the old filter, so that it is settled at once; a further change waits for this one */
    void swap(EqBand& b) {
        b.was = b.type; b.oa = b.a; b.ob = b.b; b.type = b.want; retarget(b, true);
        if (!twoStages(b.was)) b.b = b.a;
        b.fade.start();
    }
    void control() {
        for (auto& b : bands) if (b.want != b.type && !b.fade.running()) swap(b);
        for (auto& b : bands) {
            bool moved = b.dirty; for (auto* q : { &b.f, &b.g, &b.q1, &b.q2 }) moved |= glide(*q);
            flush(b.a); flush(b.b); flush(b.oa); flush(b.ob);
            if (!moved) continue;
            b.dirty = false;
            if (idle(b)) { b.a.reset(); b.b.reset(); continue; }
            b.a.set(kType[b.type], b.f.y, b.q1.y, b.g.y, sr); if (b.type == LowCut24 || b.type == HighCut24) b.b.set(kType[b.type], b.f.y, b.q2.y, 0, sr);
        }
    }
    const int iOut; EqBand bands[kBands]; Smooth out; double sr = 44100; int phase = 0;
};
} // namespace
std::unique_ptr<Effect> make_fx_eq(const ModuleDef& d) { return std::make_unique<Eq>(d); }
} // namespace tk
