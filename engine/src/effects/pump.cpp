// Pump: a drawn curve, looped in sync with the song, shapes volume and a low-pass.
#include "tk/dynamics.h"
#include "json.hpp"

namespace tk {
namespace {
struct Point { double x, y, c; };

// same curve as shapeAt() of the web version: c bends a segment towards slow (-) or fast (+)
double shapeAt(const std::vector<Point>& p, double x) {
    if (p.empty()) return 1;
    if (x <= p[0].x) return p[0].y;
    for (size_t i = 1; i < p.size(); i++) if (x <= p[i].x) {
        const Point &a = p[i - 1], &b = p[i];
        const double d = b.x - a.x; if (d < 1e-6) return b.y;
        const double u = (x - a.x) / d, s = std::abs(a.c) < .01 ? u : a.c > 0 ? 1 - std::pow(1 - u, 1 + a.c * 5) : std::pow(u, 1 - a.c * 5);
        return a.y + (b.y - a.y) * s;
    }
    return p.back().y;
}

class Pump : public Effect {
public:
    explicit Pump(const ModuleDef& d) : Effect(d), iDiv(p("div")), iAmt(p("amt")), iFilt(p("filt")), iOff(p("off")), iSmooth(p("smooth")), iOut(p("out")), table(kN + 1, 1.f) {
        setData(d.data, builtinSamples());
        prepare(44100);
    }
    void setData(std::string_view json, const SampleBank&) override {
        const auto j = nlohmann::json::parse(json.begin(), json.end(), nullptr, false);
        if (!j.is_object() || !j.contains("points") || !j["points"].is_array()) return;
        std::vector<Point> pts;
        for (const auto& q : j["points"]) {
            const auto num = [&q](const char* k) { const auto i = q.find(k); return i != q.end() && i->is_number() ? i->get<double>() : 0.0; };
            if (q.is_object()) pts.push_back({ num("x"), num("y"), num("c") });
        }
        for (int i = 0; i < kN; i++) table[(size_t)i] = (float)clampv(shapeAt(pts, (double)i / kN), 0.0, 1.0);
        table[kN] = table[0];                                        // the loop interpolates back to its start
    }
    void prepare(double sampleRate) override {
        sr = sampleRate; count = 0; div = divWanted(); playing = false; song = 0; blend = 1;
        for (auto* g : { &amt, &filt, &out }) g->time(sr);
        freq.time(sr, kCtl); ctl.reset(); lp.reset(); offset = v[(size_t)iOff]; phase = wrap(offset); apply(true); tempo();
    }
    void setParam(int i, float x, bool immediate) override {
        v[(size_t)i] = x;
        if (i == iOff) { phase = wrap(phase + x - offset); oldPhase = wrap(oldPhase + x - offset); offset = x; }
        if (i == iDiv && immediate) { div = divWanted(); blend = 1; tempo(); }
        apply(immediate);
    }
    void setTempo(double b) override { bpm = b > 0 ? b : bpm; tempo(); }
    void transport(bool rolling, double tick) override { playing = rolling; if (rolling) { song = tick / kPPQ; phase = wrap(song / beats() + offset); blend = 1; } }
    double tail() const override { return .1; }
    float gainReduction() const override { return gr.load(std::memory_order_relaxed); }

    void process(float* l, float* r, int n, const float*, const float*) override {
        sanitise(l, n); sanitise(r, n); float low = 1;
        for (int i = 0; i < n; i++) {
            if (divWanted() != div && blend >= 1) redivide();
            float raw = curve(phase);
            if (blend < 1) { const float old = curve(oldPhase); raw = old + blend * (raw - old); oldPhase = wrap(oldPhase + oldInc); blend = std::min(1.f, blend + (float)(1 / (.03 * sr))); }
            if (playing) song += bpm / 60 / sr;
            const float env = ctl.tick(raw);
            phase += inc; if (phase >= 1) phase -= std::floor(phase);
            if (count == 0) control(env);
            count = (count + 1) & (kCtl - 1);
            const float a = amt.next(), duck = 1 - a + a * env, g = duck * out.next(); low = std::min(low, duck);
            l[i] = lp.tick(l[i], 0) * g; r[i] = lp.tick(r[i], 1) * g;
        }
        gr.store(low < 1 ? toDb(low) : 0.f, std::memory_order_relaxed);
    }
private:
    static constexpr int kN = 4096, kCtl = 4;
    static double wrap(double x) { return x - std::floor(x); }
    double beats() const {                                           // note lengths of the web version, in quarters
        static constexpr double B[16] = { 16, 8, 4, 3, 2, 1.5, 4.0 / 3, 1, .75, 2.0 / 3, .5, .375, 1.0 / 3, .25, 1.0 / 6, .125 };
        return B[div];
    }
    int divWanted() const { return clampv((int)std::lround(v[(size_t)iDiv]), 0, 15); }
    float curve(double ph) const { const float x = (float)ph * kN; const int k = std::min((int)x, kN - 1); return table[(size_t)k] + (x - (float)k) * (table[(size_t)k + 1] - table[(size_t)k]); }
    /** a live change of the note value: back onto the beat of the song at once, blended over 30 ms; a further change waits */
    void redivide() {
        oldPhase = phase; oldInc = inc; div = divWanted(); tempo();
        if (playing) { phase = wrap(song / beats() + offset); blend = 0; }
    }
    void tempo() { inc = bpm / 60 / beats() / sr; }
    void apply(bool immediate) {
        amt.set(v[(size_t)iAmt], immediate); filt.set(v[(size_t)iFilt], immediate); out.set(dbGain(v[(size_t)iOut]), immediate);
        freq.set(clampv(.4f / v[(size_t)iSmooth], 8.f, 400.f), immediate);
        if (immediate) { ctl.set(Svf::LP, freq.y, -6, 0, sr); cutoff = -1; }
    }
    // control rate: smoothing filter and the cutoff, which follows the curve by up to 7 octaves
    void control(float env) {
        if (freq.moving()) ctl.set(Svf::LP, freq.next(), -6, 0, sr);
        const float oct = 7 * filt.y * (env - 1);
        const float f = clampv(20000 * fastExp2(oct), 8.f, (float)sr * .49f);
        if (f != cutoff) {
            cutoff = f;
            constexpr float k = 1.41253754f;                             // Q = -3 dB
            const float g = std::tan(kPi * f / (float)sr);
            lp.a1 = 1 / (1 + g * (g + k)); lp.a2 = g * lp.a1; lp.a3 = g * lp.a2; lp.m0 = 0; lp.m1 = 0; lp.m2 = 1;
        }
        flushTiny(ctl); flushTiny(lp);
    }
    const int iDiv, iAmt, iFilt, iOff, iSmooth, iOut;
    std::vector<float> table; Svf ctl, lp; DynGlide amt, filt, out, freq;
    double sr = 44100, bpm = 120, phase = 0, inc = 0; double song = 0 /* quarters since the song start */, oldPhase = 0, oldInc = 0; float offset = 0, cutoff = -1, blend = 1; int count = 0, div = 0; bool playing = false; std::atomic<float> gr { 0 };
};
}
std::unique_ptr<Effect> make_fx_pump(const ModuleDef& d) { return std::make_unique<Pump>(d); }
} // namespace tk
