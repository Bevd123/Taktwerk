// Organ: nine drawbars in one wave per voice, percussion, key click and a rotary speaker. Port of js/audio/instruments/organ.js.
#include "tk/synth.h"
#include <array>
#include <string>
namespace tk {
namespace {
constexpr int kBars = 9, kN = 2048;
constexpr int kHarm[kBars] = { 1, 3, 2, 4, 6, 8, 10, 12, 16 };
constexpr int kOrder[kBars] = { 0, 2, 1, 3, 4, 5, 6, 7, 8 };   // drawbars by ascending harmonic

class Organ final : public SynthBase {
    struct Voice { float ph = 0, percPh = 0, perc = 0, percK = 0, click = 0; int mult = 0; double noise = 0; Svf bp; };
    std::vector<Voice> o;
    const int iDb = p("db1"), iPerc = p("perc"), iPercV = p("percV"), iPercD = p("percD"), iClick = p("click"), iLes = p("les"), iLesA = p("lesA"), iTone = p("tone");
    std::vector<float> tab, sine, noise; float amp[kBars] = {};   // tab[k]: sum of the k+1 lowest harmonics, for culling above Nyquist
    Smooth tone, hz, dry, wet, depth; Svf lp; Delay dl[2]; float rx = 1, ry = 0, wc = 1, ws = 0; bool dirty = true;
public:
    explicit Organ(const ModuleDef& d) : SynthBase(d, .3f, 28), o(voices.size()), tab(kBars * (kN + 1)), sine(kN + 1) {
        for (int i = 0; i <= kN; i++) sine[(size_t)i] = (float)std::sin(2 * 3.141592653589793 * i / kN);
    }
    static float barGain(float b) { return b > 0 ? std::pow(10.f, (b - 8) * 3 / 20) * .2f : 0.f; }
    void build() {
        const float* prev = nullptr;
        for (int k = 0; k < kBars; k++) {
            float* t = &tab[(size_t)k * (kN + 1)]; const int b = kOrder[k]; const float a = amp[b];
            for (int i = 0; i <= kN; i++) t[i] = (prev ? prev[i] : 0.f) + a * sine[(size_t)((i * kHarm[b]) & (kN - 1))];
            prev = t;
        }
    }
    void prepared() override {
        const float s = (float)sr; noise.resize((size_t)(2 * s)); Rng rnd(77); for (auto& x : noise) x = (float)(rnd.next() * 2 - 1);
        for (auto& x : o) x = {};
        tone.time(.015, sr / kChunk); hz.time(.6, sr / kChunk); dry.time(.02, sr); wet.time(.02, sr); depth.time(.015, sr);
        for (auto& d : dl) d.prepare((int)(.02 * sr)); lp.reset(); rx = 1; ry = 0; hz.snap(.8f); dirty = true;
    }
    void setParam(int i, float x, bool now) override {
        SynthBase::setParam(i, x, now);
        const int les = (int)par(iLes);
        if (i == iTone) now ? tone.snap(x) : tone.set(x);
        else if (i == iLesA) now ? depth.snap(x) : depth.set(x);
        else if (i == iLes) {
            const float f = les == 2 ? 6.7f : .8f;
            if (now) { hz.snap(f); dry.snap(les ? 0 : 1); wet.snap(les ? 1 : 0); } else { if (les) hz.set(f); dry.set(les ? 0 : 1); wet.set(les ? 1 : 0); }
        } else if (i >= iDb && i < iDb + kBars && now) { amp[i - iDb] = barGain(x); dirty = true; }
        if (now && i == iTone) lp.set(Svf::LP, x, -3, 0, sr);
    }
    void startVoice(int i, bool legato) override {
        if (legato) return;
        if (dirty) { build(); dirty = false; }
        auto& q = o[(size_t)i]; q = {};
        const int pc = (int)par(iPerc); if (pc) { q.mult = pc == 1 ? 2 : 3; q.perc = par(iPercV) * .55f; q.percK = std::exp(-1 / (std::max(1e-4f, par(iPercD) / 4) * (float)sr)); }
        q.click = par(iClick) * .9f; q.noise = std::fmod(counter * .37, 1.7) * sr; q.bp.set(Svf::BP, 2600, .8f, 0, sr);
    }
    bool renderVoice(int i, const VoiceBlock& b, float* l, float* r) override {
        auto& q = o[(size_t)i]; const float dt = 1 / (float)sr, f = b.freq * .5f;
        int top = 0; for (int k = 1; k < kBars; k++) if (kHarm[kOrder[k]] * f < .5f * (float)sr) top = k;
        const float* t = &tab[(size_t)top * (kN + 1)]; const float inc = f * dt; float ph = q.ph;
        for (int k = 0; k < b.n; k++) { l[k] = Wave::read(t, ph); ph += inc; ph -= (float)(int)ph; }
        q.ph = ph;
        if (q.perc > 1e-6f) {
            const float pi = std::min(b.freq * q.mult, .5f * (float)sr) * dt; float x = q.percPh, e = q.perc;
            for (int k = 0; k < b.n; k++) { l[k] += Wave::read(sine.data(), x) * e; e *= q.percK; x += pi; x -= (float)(int)x; }
            q.percPh = x; q.perc = e;
        }
        if (q.click > 1e-6f) {
            const float k0 = std::exp(-1 / (.0035f * (float)sr));
            for (int k = 0; k < b.n; k++) {
                const size_t at = (size_t)q.noise, nx = at + 1 < noise.size() ? at + 1 : 0; const float fr = (float)(q.noise - (double)at);
                l[k] += q.bp.tick(noise[at] + fr * (noise[nx] - noise[at])) * q.click; q.click *= k0; if ((q.noise += 1) >= (double)noise.size()) q.noise -= (double)noise.size();
            }
        }
        std::copy(l, l + b.n, r);
        return true;
    }
    void control() override {
        bool moved = dirty;
        for (int k = 0; k < kBars; k++) { const float to = barGain(par(iDb + k)), d = to - amp[k]; if (d != 0) { amp[k] = std::abs(d) < 1e-5f ? to : amp[k] + d * (1 - std::exp(-kChunk / (.012f * (float)sr))); moved = true; } }
        if (moved) { build(); dirty = false; }
        const float t0 = tone.y; tone.skip(1); if (std::abs(tone.y - t0) > .01f) lp.set(Svf::LP, tone.y, -3, 0, sr);
        hz.skip(1); const float w = k2Pi * hz.y / (float)sr; wc = std::cos(w); ws = std::sin(w);
        const float m = 1 / std::sqrt(rx * rx + ry * ry); rx *= m; ry *= m;
        for (auto* q : { &dry, &wet, &depth }) if (q->still()) q->y = q->t;
    }
    /** rotary speaker: Doppler delay plus opposite amplitude modulation per side */
    void post(float* l, float* r, int n) override {
        // a tiny offset keeps the filter, the delays and the base's oversampler out of denormals when silent
        for (int k = 0; k < n; k++) { l[k] = lp.tick(l[k] + 1e-18f, 0); r[k] = lp.tick(r[k] + 1e-18f, 1); }
        bool stereo = false; for (const auto& x : voices) stereo |= x.used && x.pan != 0;   // the web panner treats mono and stereo input differently
        float gl[2], gr[2]; panGains(-.75f, gl[0], gr[0]); panGains(.75f, gl[1], gr[1]);
        float al[kChunk], ar[kChunk];
        for (int k = 0; k < n; k++) {
            dl[0].push(l[k]); dl[1].push(r[k]); const float d = depth.next(), rot = ry; al[k] = ar[k] = 0;
            { const float nx = rx * wc - ry * ws; ry = ry * wc + rx * ws; rx = nx; }
            const float dg = dry.next(), wg = wet.next();
            for (int q = 0; q < 2; q++) {
                const float side = q ? 1.f : -1.f, del = (.004f + side * d * .00055f * rot) * (float)sr, a = .8f + side * d * .32f * rot;
                const float xl = dl[0].lin(del) * a, xr = dl[1].lin(del) * a;
                if (!stereo) { al[k] += xl * gl[q]; ar[k] += xl * gr[q]; }
                else if (q == 0) { al[k] += xl + xr * std::cos(.25f * kPi / 2); ar[k] += xr * std::sin(.25f * kPi / 2); }
                else { al[k] += xl * std::cos(.75f * kPi / 2); ar[k] += xr + xl * std::sin(.75f * kPi / 2); }
            }
            l[k] = l[k] * dg + al[k] * wg; r[k] = r[k] * dg + ar[k] * wg;
        }
    }
};
}
std::unique_ptr<Instrument> make_organ(const ModuleDef& d) { return std::make_unique<Organ>(d); }
}
