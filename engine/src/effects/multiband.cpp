// Three bands (Linkwitz-Riley 24 dB, low band phase matched by an all-pass), each compressed up and down (OTT).
#include "tk/dynamics.h"

namespace tk {
namespace {
class Multiband : public Effect {
public:
    explicit Multiband(const ModuleDef& d) : Effect(d), iDepth(p("depth")), iTime(p("time")), iUp(p("up")), iDown(p("down")), iThr(p("thr")), iX1(p("x1")), iX2(p("x2")),
        iG { p("g1"), p("g2"), p("g3") }, iIn(p("in")), iOut(p("out")) {
        for (auto& c : band) c = DynCore(DynCore::UpDown);
        apply(true);
    }
    void prepare(double sampleRate) override {
        sr = sampleRate; ph = 0;
        for (auto* g : { &x1, &x2 }) g->time(sr, kCtl);
        for (auto* g : { &gin, &gout }) g->time(sr);
        for (auto* s : { &lo1a, &lo1b, &hi1a, &hi1b, &lo2a, &lo2b, &hi2a, &hi2b, &ap }) s->reset();
        apply(true);
        for (auto& c : band) c.prepare(sr);
    }
    void setParam(int i, float x, bool immediate) override { v[(size_t)i] = x; apply(immediate); }
    double tail() const override { return 1.0; }
    float gainReduction() const override { return gr.load(std::memory_order_relaxed); }

    void process(float* l, float* r, int n, const float*, const float*) override {
        float loL[kMaxBlock], loR[kMaxBlock], midL[kMaxBlock], midR[kMaxBlock], hiL[kMaxBlock], hiR[kMaxBlock];
        sanitise(l, n); sanitise(r, n);
        for (int i = 0; i < n;) {
            if (ph == 0) crossover(false);
            const int m = std::min(n - i, kCtl - ph);
            for (int k = i; k < i + m; k++) {
                const float g = gin.next(), a = l[k] * g, b = r[k] * g;
                loL[k] = ap.tick(lo1b.tick(lo1a.tick(a, 0), 0), 0); loR[k] = ap.tick(lo1b.tick(lo1a.tick(b, 1), 1), 1);
                const float uL = hi1b.tick(hi1a.tick(a, 0), 0), uR = hi1b.tick(hi1a.tick(b, 1), 1);
                midL[k] = lo2b.tick(lo2a.tick(uL, 0), 0); midR[k] = lo2b.tick(lo2a.tick(uR, 1), 1);
                hiL[k] = hi2b.tick(hi2a.tick(uL, 0), 0); hiR[k] = hi2b.tick(hi2a.tick(uR, 1), 1);
            }
            i += m; ph = (ph + m) % kCtl;
            if (ph == 0) for (auto* s : { &lo1a, &lo1b, &hi1a, &hi1b, &lo2a, &lo2b, &hi2a, &hi2b, &ap }) flushTiny(*s);
        }
        band[0].process(loL, loR, n, nullptr, nullptr); band[1].process(midL, midR, n, nullptr, nullptr); band[2].process(hiL, hiR, n, nullptr, nullptr);
        gr.store(-std::max({ band[0].reduction(), band[1].reduction(), band[2].reduction() }), std::memory_order_relaxed);   // the band reduced most
        for (int i = 0; i < n; i++) { const float g = gout.next(); l[i] = (loL[i] + midL[i] + hiL[i]) * g; r[i] = (loR[i] + midR[i] + hiR[i]) * g; }
    }
private:
    static constexpr int kCtl = 16;
    void apply(bool immediate) {
        const auto at = [this](int i) { return v[(size_t)i]; };
        const float depth = at(iDepth), up = at(iUp), down = at(iDown), thr = at(iThr), time = at(iTime), lift = -thr * depth * down * .3f;
        constexpr float tm[3][2] = { { .028f, .28f }, { .014f, .16f }, { .006f, .1f } };
        for (int b = 0; b < 3; b++) {
            auto& c = band[b];
            c.set(DynCore::Atk, tm[b][0] * time, true); c.set(DynCore::Rel, tm[b][1] * time, true);
            c.set(DynCore::Amt, depth, immediate); c.set(DynCore::Ratio, 1 + down * down * 19, immediate); c.set(DynCore::Ratio2, 1 + up * 3, immediate);
            c.set(DynCore::Thr, thr, immediate); c.set(DynCore::Thr2, thr - 10, immediate); c.set(DynCore::Makeup, at(iG[b]) + lift, immediate);
        }
        gin.set(dbGain(at(iIn)), immediate); gout.set(dbGain(at(iOut)), immediate);
        x1.set(at(iX1), immediate); x2.set(at(iX2), immediate);
        if (immediate) crossover(true);
    }
    void crossover(bool force) {
        constexpr float q = -3.0103f;                               // Butterworth in WebAudio's dB convention
        if (force || x1.moving()) {
            const float f = x1.next();
            lo1a.set(Svf::LP, f, q, 0, sr); hi1a.set(Svf::HP, f, q, 0, sr);
            copyCoefficients(lo1b, lo1a); copyCoefficients(hi1b, hi1a);
        }
        if (force || x2.moving()) {
            const float f = x2.next();
            lo2a.set(Svf::LP, f, q, 0, sr); hi2a.set(Svf::HP, f, q, 0, sr);
            copyCoefficients(lo2b, lo2a); copyCoefficients(hi2b, hi2a);
            ap.set(Svf::Notch, f, .70710678f, 0, sr); ap.m1 *= 2;      // x - 2k·bp = all-pass
        }
    }
    static void copyCoefficients(Svf& to, const Svf& from) { to.a1 = from.a1; to.a2 = from.a2; to.a3 = from.a3; to.m0 = from.m0; to.m1 = from.m1; to.m2 = from.m2; }

    const int iDepth, iTime, iUp, iDown, iThr, iX1, iX2, iG[3], iIn, iOut;
    DynCore band[3]; std::atomic<float> gr { 0 }; DynGlide x1, x2, gin, gout; double sr = 44100; int ph = 0;
    Svf lo1a, lo1b, hi1a, hi1b, lo2a, lo2b, hi2a, hi2b, ap;
};
}
std::unique_ptr<Effect> make_fx_multiband(const ModuleDef& d) { return std::make_unique<Multiband>(d); }
} // namespace tk
