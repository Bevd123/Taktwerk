// Reverb: synthesised impulse responses (reverbIR) convolved after predelay and filters. Port of 'reverb' in js/audio/effects/space.js.
#include "tk/api.h"
#include "tk/convolver.h"

namespace tk {
namespace {
void reverbIr(const IrSpec& q, double sr, std::vector<float>& left, std::vector<float>& right) {
    const int mode = clampv((int)std::lround(q.p[0]), 0, 7); const double size = q.p[1], decay = std::max(.05, (double)q.p[2]), damp = std::max(200.0, (double)q.p[3]), early = q.p[4];
    const double tail = mode == 6 ? std::min(3.0, .25 + decay * .5) : mode == 7 ? .12 + std::min(.8, decay * .25) : std::min(14.0, decay * 1.05 + .05);
    static constexpr double kBuild[8] = { .012, .05, .002, .12, .004, .001, 0, .002 };
    const int n = (int)std::ceil(tail * sr); const double build = kBuild[mode] * (.4 + size * 1.4), dK = mode == 3 ? 1.5 : mode == 2 ? .7 : 1;
    for (int c = 0; c < 2; c++) {
        auto& d = c ? right : left; d.assign((size_t)n, 0.f); Rng r((uint32_t)(1234 + c * 977 + mode * 31)); double l1 = 0, l2 = 0, hp = 0;
        if (mode == 5) {                                                // spring: dispersive chirps
            const double T = .034 + size * .03;
            for (int e = 1; e * T < tail; e++) {
                const double a = std::pow(.001, e * T / decay) * (e & 1 ? 1 : -1), dur = std::min(tail - e * T, .02 + e * .006); const int s0 = (int)std::floor((e * T + c * .0011 * e) * sr), L = (int)std::floor(dur * sr);
                double ph = r.next() * 6;
                for (int i = 0; i < L && s0 + i < n; i++) {
                    const double x = (double)i / L; ph += 6.283185307179586 * (std::min(damp, 5200.0) * std::pow(1 - x, 2.2) + 90) / sr;
                    d[(size_t)(s0 + i)] += (float)(std::sin(ph) * a * std::sin(3.141592653589793 * std::min(1.0, x * 6) / 2) * (1 - x) + (r.next() - .5) * a * .12);
                }
            }
        } else for (int i = 0; i < n; i++) {
            const double t = i / sr, x = t / tail;
            const double env = mode == 6 ? std::pow(x, 2.2) * std::min(1.0, (1 - x) * tail / .012) : mode == 7 ? std::min(1.0, t / .004) * (1 - x * .35) * std::min(1.0, (1 - x) * tail / .02) : (1 - std::exp(-t / (build + 1e-4))) * std::exp(-6.9078 * t / decay);
            const double f = mode == 6 ? damp : mode == 7 ? damp * .8 : std::max(250.0, damp * std::exp(-t / decay * 2.2 * dK)), k = 1 - std::exp(-6.2832 * f / sr);
            const double w = r.next() * 2 - 1; l1 += k * (w - l1); l2 += k * (l1 - l2); hp += .004 * (l2 - hp); d[(size_t)i] = (float)((l2 - hp) * env / std::sqrt(k * .5));
        }
        if (mode < 5) {                                                 // early reflections
            const int taps = mode == 2 ? 5 : 11; Rng ref((uint32_t)(77 + c * 13 + mode));
            const double span = (mode == 4 ? .02 : .012 + size * .075) * (mode == 3 ? 1.7 : 1), E = early * (mode == 4 ? 1.6 : 1) * 3.2; double rms = 0;
            const int m = std::min(n, (int)std::floor(.05 * sr)); for (int i = 0; i < m; i++) rms += (double)d[(size_t)i] * d[(size_t)i]; rms = std::sqrt(rms);
            const int sm = std::max(1, (int)std::floor(sr / damp * .5 + .5));
            for (int i = 0; i < taps; i++) {
                const double t = span * std::pow((i + .6 + ref.next() * .7) / taps, 1.25) + .002, a = E * rms * .3 * (ref.next() > .5 ? 1 : -1) * std::pow(.86, i); const int s = (int)std::floor(t * sr);
                for (int j = 0; j < sm * 2; j++) if (s + j < n) d[(size_t)(s + j)] += (float)(a * (1 - std::abs(j - sm) / (double)sm) / std::sqrt((double)sm));
            }
        }
    }
    double e = 0; for (auto* c : { &left, &right }) for (float x : *c) e += (double)x * x;
    const double g = 1 / std::sqrt(std::max(1e-9, e / 2)); for (auto* c : { &left, &right }) for (float& x : *c) x = (float)(x * g);
}

class Reverb final : public Effect {
    const int iMode = p("mode"), iDecay = p("decay"), iSize = p("size"), iPre = p("pre"), iDamp = p("damp"), iEarly = p("early"), iLc = p("lc"), iHc = p("hc"), iWidth = p("width"), iDry = p("dry"), iWet = p("wet"), iFreeze = p("freeze");
    ConvSlot conv; InputHold hold; ConvFront front; DryWet mix; Glide side; double sr = 44100; bool started = false, settled = false;
    IrSpec spec() const { return { { v[(size_t)iMode], v[(size_t)iSize], v[(size_t)iDecay], v[(size_t)iDamp], v[(size_t)iEarly] } }; }
    void apply(int i, bool now) {
        const float x = v[(size_t)i];
        if (i == iPre) front.setPre(x, now); else if (i == iLc) front.setLowCut(x, now); else if (i == iHc) front.setHighCut(x, now);
        else if (i == iWidth) side.set((1 + x) / 2, now); else if (i == iDry) mix.setDry(x, now); else if (i == iWet) mix.setWet(x, now); else if (i == iFreeze) hold.set(x, now);
    }
public:
    using Effect::Effect;
    void prepare(double rate) override {
        sr = rate; front.prepare(sr); mix.prepare(sr); side.time(.012, sr); for (int i = 0; i < (int)v.size(); i++) apply(i, true);
        conv.setBuilder([rate](const IrSpec& q, std::vector<float>& l, std::vector<float>& r) { reverbIr(q, 44100, l, r);      // synthesised at the reference rate: same sound at every rate
            resampleIr(l, 44100, rate); resampleIr(r, 44100, rate); });
        conv.prepare(sr, 14.2); conv.setSwitches(1u << 0); hold.prepare(sr); hold.set(v[(size_t)iFreeze], true); conv.buildNow(spec()); started = settled = false;
    }
    void setParam(int i, float x, bool now) override { v[(size_t)i] = x; apply(i, now || !started); }
    void settle() override { if (!conv.matches(spec())) conv.buildNow(spec()); settled = true; }
    void setOffline(bool b) override { conv.setOffline(b); }
    void process(float* l, float* r, int n, const float*, const float*) override {
        const NoDenormals nd; scrub(l, r, n);
        // without settle() the parameters loaded before the first block are built here
        if (!started && !settled && !conv.matches(spec())) conv.buildNow(spec()); else conv.request(spec());
        started = true;
        float wl[kMaxBlock], wr[kMaxBlock]; front.process(l, r, wl, wr, n); hold.process(wl, wr, n); conv.process(wl, wr, wl, wr, n);
        for (int i = 0; i < n; i++) { const float a = (float)side.next(), b = 1 - a, x = wl[i], y = wr[i]; wl[i] = a * x + b * y; wr[i] = b * x + a * y; }
        mix.process(l, r, wl, wr, n);
    }
    double tail() const override { return hold.held() ? 1e9 : conv.irLength() / sr + v[(size_t)iPre] + .05; }
};
}
std::unique_ptr<Effect> make_fx_reverb(const ModuleDef& d) { return std::make_unique<Reverb>(d); }
}
