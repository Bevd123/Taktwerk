// Stereo tool: mid/side width, mono bass (Linkwitz-Riley split), rotation and Haas delay.
#include "tk/dynamics.h"

namespace tk {
namespace {
class Stereo : public Effect {
public:
    explicit Stereo(const ModuleDef& d) : Effect(d), iWidth(p("width")), iBass(p("bass")), iHaas(p("haas")), iRot(p("rot")), iMid(p("mid")), iSide(p("side")) { prepare(44100); }
    void prepare(double sampleRate) override {
        sr = sampleRate; ph = 0;
        for (auto* g : { &same, &cross, &co, &si }) g->time(sr);
        bass.time(sr, kCtl);
        for (auto* g : { &dl, &dr }) g->time(sr, 1, .03);
        for (auto* d : { &lineL, &lineR }) d->prepare((int)(.05 * sr));
        for (auto* s : { &lo1, &lo2, &hi1, &hi2 }) s->reset();
        apply(true);
    }
    void setParam(int i, float x, bool immediate) override { v[(size_t)i] = x; apply(immediate); }
    double tail() const override { return .2; }

    void process(float* l, float* r, int n, const float*, const float*) override {
        sanitise(l, n); sanitise(r, n);
        for (int i = 0; i < n; i++) {
            if (ph == 0) control();
            ph = (ph + 1) & (kCtl - 1);
            const float mono = .5f * (lo2.tick(lo1.tick(l[i], 0), 0) + lo2.tick(lo1.tick(r[i], 1), 1));
            const float hl = hi2.tick(hi1.tick(l[i], 0), 0), hr = hi2.tick(hi1.tick(r[i], 1), 1);
            const float a = same.next(), b = cross.next(), c = co.next(), s = si.next();
            const float ml = a * hl + b * hr + mono, mr = b * hl + a * hr + mono;
            lineL.push(c * ml - s * mr); lineR.push(s * ml + c * mr);
            l[i] = lineL.lin(dl.next()); r[i] = lineR.lin(dr.next());
        }
    }
private:
    static constexpr int kCtl = 16;
    void split(float f) {
        constexpr float q = -3.0103f;
        lo1.set(Svf::LP, f, q, 0, sr); hi1.set(Svf::HP, f, q, 0, sr); lo2 = withState(lo1, lo2); hi2 = withState(hi1, hi2);
    }
    static Svf withState(Svf coefficients, const Svf& state) { for (int c = 0; c < 2; c++) { coefficients.c1[c] = state.c1[c]; coefficients.c2[c] = state.c2[c]; } return coefficients; }
    void control() {
        if (bass.moving()) split(bass.next());
        for (auto* s : { &lo1, &lo2, &hi1, &hi2 }) flushTiny(*s);
    }
    void apply(bool immediate) {
        const float m = dbGain(v[(size_t)iMid]) / 2, s = dbGain(v[(size_t)iSide]) * v[(size_t)iWidth] / 2;
        same.set(m + s, immediate); cross.set(m - s, immediate);
        const float a = v[(size_t)iRot] * kPi / 180; co.set(std::cos(a), immediate); si.set(std::sin(a), immediate);
        const float haas = clampv(v[(size_t)iHaas], -30.f, 30.f) * (float)sr / 1000;
        dl.set(std::max(0.f, -haas), immediate); dr.set(std::max(0.f, haas), immediate);
        bass.set(v[(size_t)iBass] < 21 ? 10.f : v[(size_t)iBass], immediate);      // "off" still splits, at 10 Hz
        if (immediate) split(bass.y);
    }
    const int iWidth, iBass, iHaas, iRot, iMid, iSide;
    double sr = 44100; int ph = 0; Svf lo1, lo2, hi1, hi2; Delay lineL, lineR; DynGlide same, cross, co, si, bass, dl, dr;
};
}
std::unique_ptr<Effect> make_fx_stereo(const ModuleDef& d) { return std::make_unique<Stereo>(d); }
} // namespace tk
