// Shared dynamics core: port of the 'tk-dyn' worklet (js/audio/worklet-processors.js) and the small helpers of the dynamics effects.
#pragma once
#include <atomic>
#include <bit>
#include <initializer_list>
#include <utility>
#include "tk/api.h"
#include "tk/dsp.h"

namespace tk {
/** log2 for positive normal floats; error below 3e-7 (under 0.00001 dB) */
inline float fastLog2(float x) {
    const uint32_t u = std::bit_cast<uint32_t>(x); const int32_t e = (int32_t)(u - 0x3f3504f3u) >> 23;
    const float m = std::bit_cast<float>(u - ((uint32_t)e << 23)), z = (m - 1) / (m + 1), q = z * z;
    return (float)e + z * (2.88539008f + q * (.96179669f + q * (.57707802f + q * .41219858f)));
}
/** 2^x, relative error below 3e-7 */
inline float fastExp2(float x) {
    x = clampv(x, -126.f, 126.f); const float i = std::floor(x + .5f), f = x - i;
    const float p = 1 + f * (.69314718f + f * (.24022651f + f * (.05550411f + f * (.00961813f + f * (.00133336f + f * .00015403f)))));
    return p * std::bit_cast<float>((uint32_t)((int)i + 127) << 23);
}
inline float fastDb(float g) { return g > 1e-6f ? 6.02059991f * fastLog2(g) : -120.f; }
inline float fastGain(float db) { return fastExp2(db * .16609640f); }
/** decaying states are zeroed before they become denormal */
inline void flushTiny(float& x) { if (std::abs(x) < 1e-20f) x = 0; }
inline void flushTiny(Svf& f) { for (int c = 0; c < 2; c++) { flushTiny(f.c1[c]); flushTiny(f.c2[c]); } }

/** NaN, Inf and runaway samples become 0 before they can stick in a filter; anything else passes bit identical */
inline void sanitise(float* x, int n) { for (int i = 0; i < n; i++) x[i] = std::abs(x[i]) < 1e6f ? x[i] : 0.f; }

/** Smooth that lands exactly on its target (float one-poles stall just short of it) */
struct DynGlide {
    float y = 0, t = 0, k = 1;
    /** step = frames between two next() calls; tau .012 is the parameter smoothing of the web version */
    void time(double sr, int step = 1, double tau = .012) { k = (float)(1 - std::exp(-step / (tau * sr))); }
    void set(float v, bool immediate) { t = v; if (immediate) y = v; }
    bool moving() const { return y != t; }
    float next() { const float d = t - y; if (std::abs(d) <= 1e-5f + 1e-4f * std::abs(t)) return y = t; return y += k * d; }
};

/** The detector runs on blocks of Q samples counted from prepare() (not from the host block), the gain is ramped over the
 *  following block: causal, so any host block split gives the same result (the worklet ramps over the block it measured, 4 frames earlier).
 *  The transient shaper works on single samples like the original. */
class DynCore {
public:
    enum Mode { Compressor, Gate, Ducker, UpDown, Transient };
    enum Field { Thr, Ratio, Knee, Amt, Thr2, Ratio2, Makeup, Mix, Spd, Hp, Atk, Rel, Hold, Usc, kFields };   // up to Hp: smoothed

    explicit DynCore(Mode m = Compressor) : mode(m), Q(m == Transient ? 1 : 4) {
        const float def[kFields] = { -20, 4, 6, 0, -60, 1, 0, 1, 1, 10, .01f, .1f, 0, 0 };
        for (int i = 0; i < kFields; i++) { val[i].set(def[i], true); }
    }
    void prepare(double sampleRate) {
        sr = sampleRate;
        for (auto& g : val) { g.time(sr, Q); g.y = g.t; }
        kPk = co(.012); kRms = co(.008); kF = co(.0006); kGain = (float)std::exp(-1 / (.0012 * sr));
        for (int i = 0; i < kFields; i++) derive((Field)i);
        std::fill(h, h + 4, 0.f); r = r1 = lv = holdLeft = 0; open = false; f = sa = ss = 1e-4f; peak = sq = dg = 0; ph = 0; fresh = true; dirty = false;
    }
    void set(Field id, float v, bool immediate) {
        const bool jump = immediate || id > Hp;
        val[id].set(v, jump);
        if (jump) derive(id); else dirty = true;
    }
    float reduction() const { return std::max(0.f, r); }          // dB, positive
    /** in place on l/rr; sl/sr = sidechain or nullptr (silence) */
    void process(float* l, float* rr, int n, const float* sl, const float* sr_) {
        if (fresh) { g = gainNow(); gEnd = g; fresh = false; }
        const bool ext = val[Usc].y > .5f;
        const float* a = ext ? sl : l; const float* b = ext ? (sr_ ? sr_ : sl) : rr;
        if (!a) a = b = silence;
        if (Q == 1) {
            for (int i = 0; i < n; i++) { detect(a + i, b + i, 1); update(); g = gEnd; l[i] *= g; rr[i] *= g; }
            return;
        }
        for (int i = 0; i < n;) {
            const int m = std::min(n - i, Q - ph);
            detect(a + i, b + i, m);                                   // before the output overwrites the input
            for (int j = 0; j < m; j++) { const float q = g + dg * (float)(ph + j + 1); l[i + j] *= q; rr[i + j] *= q; }
            i += m; ph += m;
            if (ph == Q) { ph = 0; g = gEnd; update(); dg = (gEnd - g) / (float)Q; }
        }
    }
private:
    static constexpr float silence[kMaxBlock] = {};
    float co(double t) const { return t <= 0 ? 0.f : (float)std::exp(-Q / (t * sr)); }
    void derive(Field id) {
        const float v = val[id].y;
        switch (id) {
            case Ratio: slope = 1 - 1 / std::max(v, 1.f); break;
            case Ratio2: slope2 = 1 - 1 / std::max(v, 1.f); break;
            case Makeup: mk = dbGain(v); break;
            case Hp: hpk = (float)(1 - std::exp(-6.2832 * v / sr)); break;
            case Atk: ka = co(v); break;
            case Rel: kr = co(v); break;
            case Hold: holdN = (float)(v * sr / Q); break;
            case Spd: { const double s = std::max(v, .01f); kFr = co(.035 / s); kSa = co(.022 / s); kSs = co(.35 / s); break; }
            default: break;
        }
    }
    float gainNow() const { const float mx = val[Mix].y; return fastGain(-r) * mk * mx + 1 - mx; }
    // two one-pole high-passes per channel, then block peak and energy of the louder channel
    void detect(const float* a, const float* b, int n) {
        for (int i = 0; i < n; i++) {
            float x = a[i], y = b[i];
            h[0] += hpk * (x - h[0]); h[1] += hpk * (y - h[1]); x -= h[0]; y -= h[1];
            h[2] += hpk * (x - h[2]); h[3] += hpk * (y - h[3]); x -= h[2]; y -= h[3];
            const float m = std::max(std::abs(x), std::abs(y)); peak = std::max(peak, m); sq += m * m;
        }
    }
    // one detector step: level -> gain reduction r (dB) -> gain at the end of the next ramp
    void update() {
        if (dirty) {
            dirty = false;
            for (int i = 0; i <= Hp; i++) if (val[i].moving()) { val[i].next(); derive((Field)i); dirty = true; }
        }
        const float x = peak, thr = val[Thr].y, amt = val[Amt].y; float t = 0;
        switch (mode) {
            case Compressor: {
                const float o = fastDb(x) - thr, k = val[Knee].y;
                t = o <= -k / 2 ? 0 : o >= k / 2 ? slope * o : slope * (o + k / 2) * (o + k / 2) / (2 * k);
                r1 = std::max(t, kr * r1 + (1 - kr) * t); r = ka * r + (1 - ka) * r1; break;
            }
            case Gate: {
                lv = x > lv ? x : lv * kPk; const float d = fastDb(lv);
                if (d > thr) { open = true; holdLeft = holdN; } else if (d < thr - 4) { if (holdLeft > 0) holdLeft--; else open = false; }
                t = open ? 0 : amt; r = t + (r - t) * (t < r ? ka : kr); break;
            }
            case Ducker: {
                lv = x > lv ? x : lv * kPk; const float u = clampv((fastDb(lv) - thr) / 6 + .5f, 0.f, 1.f); t = amt * u * u * (3 - 2 * u);
                if (t >= r) { holdLeft = holdN; r = t + (r - t) * ka; } else if (holdLeft > 0) holdLeft--; else r = t + (r - t) * kr;
                break;
            }
            case UpDown: {
                lv = kRms * lv + (1 - kRms) * sq / (float)Q; const float d = fastDb(std::sqrt(lv) * 1.414f), thr2 = val[Thr2].y;
                t = d > thr ? slope * (d - thr) : d < thr2 ? -std::min(24.f, slope2 * (thr2 - d)) * clampv((d + 84) / 24, 0.f, 1.f) : 0.f;
                t *= amt; r = t + (r - t) * (t > r ? ka : kr); break;
            }
            case Transient: {
                f = x > f ? x + (f - x) * kF : f * kFr;
                sa = f > sa ? f + (sa - f) * kSa : f; ss = f > ss ? f : f + (ss - f) * kSs;
                const float fd = fastDb(f + 1e-4f);
                t = -(amt * std::min(18.f, fd - fastDb(sa + 1e-4f)) * 1.1f + val[Ratio2].y * std::min(24.f, fastDb(ss + 1e-4f) - fd) * .7f);
                t = clampv(t, -18.f, 30.f); r = t + (r - t) * kGain; break;
            }
        }
        peak = sq = 0;
        gEnd = gainNow();
        if (!(std::abs(gEnd) < 1e6f)) gEnd = 1;
        if (!(std::abs(r) < 1e6f) || !(std::abs(lv) < 1e12f) || !(std::abs(h[0] + h[1] + h[2] + h[3]) < 1e12f)) { r = r1 = lv = 0; f = sa = ss = 1e-4f; std::fill(h, h + 4, 0.f); }   // non-finite input
        for (float& s : h) flushTiny(s);
        flushTiny(r); flushTiny(r1); flushTiny(lv); flushTiny(f); flushTiny(sa); flushTiny(ss);
    }

    Mode mode; int Q, ph = 0; double sr = 44100; DynGlide val[kFields];
    float h[4] = {}, peak = 0, sq = 0, r = 0, r1 = 0, lv = 0, holdLeft = 0, f = 1e-4f, sa = 1e-4f, ss = 1e-4f, g = 1, gEnd = 1, dg = 0;
    float slope = 0, slope2 = 0, mk = 1, hpk = 0, ka = 0, kr = 0, holdN = 0, kPk = 0, kRms = 0, kF = 0, kFr = 0, kSa = 0, kSs = 0, kGain = 0;
    bool open = false, fresh = true, dirty = false;
};

/** an effect that is one DynCore: the module only lists which parameter drives which field */
class DynEffect : public Effect {
public:
    DynEffect(const ModuleDef& d, DynCore::Mode m, std::initializer_list<std::pair<const char*, DynCore::Field>> wiring) : Effect(d), core(m), field(d.params.size(), DynCore::kFields) {
        for (auto& [id, f] : wiring) if (const int i = p(id); i >= 0) field[(size_t)i] = f;
        apply();
    }
    void prepare(double sampleRate) override { core.prepare(sampleRate); }
    void setParam(int i, float x, bool immediate) override { v[(size_t)i] = x; send(i, immediate); }
    void process(float* l, float* r, int n, const float* sl, const float* sr) override { sanitise(l, n); sanitise(r, n); core.process(l, r, n, sl, sr); gr.store(-core.reduction(), std::memory_order_relaxed); }
    float gainReduction() const override { return gr.load(std::memory_order_relaxed); }
protected:
    DynCore core;
    void apply() { for (int i = 0; i < (int)v.size(); i++) send(i, true); }
private:
    std::vector<DynCore::Field> field; std::atomic<float> gr { 0 };
    void send(int i, bool immediate) {
        const auto f = field[(size_t)i];
        if (f != DynCore::kFields) core.set(f, f == DynCore::Usc ? (v[(size_t)i] > .5f ? 1.f : 0.f) : v[(size_t)i], immediate);
    }
};
} // namespace tk
