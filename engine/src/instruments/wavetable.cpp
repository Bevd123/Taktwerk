// Wavetable: nine generated tables of five frames, crossfaded per sample by the position. Port of js/audio/instruments/wavetable.js.
#include "ramp.h"
#include <array>
namespace tk {
namespace {
constexpr int kTables = 9, kFrames = 5, kHarm = 256, kUni = 3;
using Harm = std::pair<float, float>;                      // {cos, sin} amplitude of harmonic n
constexpr double kP = 3.14159265358979323846;

Harm basic(int w, int n) {                                 // harmonic() of voice.js, waves 0..3
    if (w == 0) return { 0.f, n == 1 ? 1.f : 0.f };
    if (w == 1) return { 0.f, n & 1 ? (float)((n % 4 == 1 ? 1 : -1) * 8 / (kP * kP * n * n)) : 0.f };
    if (w == 2) return { 0.f, (float)((n & 1 ? 2 : -2) / (kP * n)) };
    return { 0.f, n & 1 ? (float)(4 / (kP * n)) : 0.f };
}
/** spectrum of a single-cycle function */
template <class F> std::function<Harm(int)> dft(F fn) {
    constexpr int N = 1024; std::array<float, N> x, s; for (int i = 0; i < N; i++) { x[(size_t)i] = (float)fn((double)i / N); s[(size_t)i] = (float)std::sin(6.283185307 * i / N); }
    return [x, s](int n) -> Harm { if (n >= 200) return { 0.f, 0.f }; double a = 0, b = 0; for (int i = 0; i < N; i++) { const int k = i * n % N; b += (double)x[(size_t)i] * s[(size_t)k]; a += (double)x[(size_t)i] * s[(size_t)((k + 256) % N)]; } return { (float)(a * 2 / N), (float)(b * 2 / N) }; };
}
double bump(double n, double c, double w) { const double x = (n - c) / w; return std::exp(-x * x); }

std::function<Harm(int)> frameFn(int t, int i) {
    switch (t) {
        case 0: { static constexpr int A[5] = { 0, 1, 2, 2, 3 }, B[5] = { 1, 2, 2, 3, 3 }; static constexpr float X[5] = { 0, .35f, 0, .55f, 0 };
            return [i](int n) { const auto a = basic(A[i], n), b = basic(B[i], n); return Harm{ a.first + (b.first - a.first) * X[i], a.second + (b.second - a.second) * X[i] }; }; }
        case 1: { static constexpr double D[5] = { .5, .36, .24, .13, .05 };
            return [i](int n) { const double s = std::sin(kP * n * D[i]), c = std::cos(kP * n * D[i]); return Harm{ (float)(2 / (n * kP) * s * c), (float)(2 / (n * kP) * s * s) }; }; }
        case 2: { struct F { double c, w, g; }; static constexpr F S[5][4] = { { { 1, 1.2, .9 }, { 6, 1.6, 1 }, { 9, 1.4, .6 }, { 20, 3, .25 } }, { { 1, 1.2, 1 }, { 4, 1.3, .8 }, { 14, 2, .55 }, { 20, 3, .3 } },
                { { 1, 1.1, 1 }, { 2.3, 1, .6 }, { 18, 2.4, .5 }, { 24, 3, .3 } }, { { 1, 1.2, .8 }, { 4, 1.4, 1 }, { 7, 1.3, .5 }, { 19, 3, .12 } }, { { 1, 1, 1 }, { 2.5, 1.1, .7 }, { 6, 1.2, .15 }, { 18, 2, .06 } } };
            return [i](int n) { double a = 0; for (const auto& f : S[i]) a += f.g * bump(n, f.c, f.w); return Harm{ 0.f, (float)((a + .02 / n) * (n & 1 ? 1 : -1)) }; }; }
        case 3: { static constexpr int C[5] = { 1, 3, 6, 11, 19 };
            return [i](int n) { return Harm{ 0.f, (float)((n == 1 ? .45 : 0) + bump(n, C[i], 1 + i * .5) * .8) }; }; }
        case 4: { struct F { int n; float g; }; static constexpr F S[5][5] = { { { 1, 1 } }, { { 1, 1 }, { 5, .4f }, { 7, .2f } }, { { 1, .8f }, { 4, .3f }, { 9, .45f }, { 14, .2f } },
                { { 1, .7f }, { 7, .3f }, { 13, .4f }, { 21, .3f } }, { { 1, .6f }, { 11, .3f }, { 19, .35f }, { 31, .3f }, { 37, .2f } } };
            return [i](int n) { for (const auto& f : S[i]) if (f.n == n) return Harm{ 0.f, f.g }; return Harm{ 0.f, 0.f }; }; }
        case 5: { static constexpr double R[5] = { 1, 1.45, 2.1, 3.05, 4.4 };
            return dft([r = R[i]](double x) { const double q = std::fmod(x * r, 1.0); return (2 * q - 1) * (1 - x * .25); }); }
        case 6: { static constexpr double B[5] = { 0, .9, 2, 3.4, 5.5 };
            return dft([b = B[i]](double x) { return std::sin(6.2832 * x + b * std::sin(6.2832 * 2 * x)); }); }
        case 7: { static constexpr int Q[5] = { 16, 6, 4, 3, 2 }, M[5] = { 1, 2, 3, 5, 7 };
            return dft([q = Q[i], m = M[i]](double x) { const double s = std::sin(6.2832 * x) * .7 + std::sin(6.2832 * x * m) * .5; return std::floor(s * q + .5) / q; }); }
        default: { static constexpr int C[5] = { 2, 4, 7, 12, 20 };
            return [i](int n) { return Harm{ 0.f, (float)((1 / std::sqrt((double)n)) * (.12 + bump(n, C[i], 2.2) + .6 * bump(n, C[i] * 2.4, 3)) * (n % 3 ? 1 : -1) * (n < 90 ? 1 : 0)) }; }; }
    }
}
using Bank = std::array<std::array<std::shared_ptr<const Wave>, kFrames>, kTables>;
const Bank& tables() {
    static const Bank b = [] { Bank x; for (int t = 0; t < kTables; t++) for (int i = 0; i < kFrames; i++) { const auto f = frameFn(t, i); x[(size_t)t][(size_t)i] = Wave::make([&](int n) { return n <= kHarm ? f(n) : Harm{ 0.f, 0.f }; }); } return x; }();
    return b;
}

class Wavetable final : public SynthBase {
    struct Voice { float ph[kUni], sub; int table, n, oldTable; float mult, co, d, s; Env env; XFade xf; bool moved; };   // env runs 0..1, its amount is live
    std::vector<Voice> o;
    const int iTable = p("table"), iPos = p("pos"), iCo = p("co"), iUni = p("uni"), iDet = p("uniDet"), iSpr = p("uniSpr"), iSub = p("sub"), iEnv = p("pEnv"), iA = p("pA"), iD = p("pD"), iS = p("pS"), iLPos = p("lPos"), iLRate = p("lRate");
    Smooth pos, det, spr, sub, lPos, lRate, amount;
    float posLfo[kChunk] = {}, pos0 = 0, pos1 = 0, sub0 = 0, sub1 = 0, amt0 = 0, amt1 = 0, lfoPh = 0;   // shared position signal of the control chunk
    int cpos = 0;                                                                 // frames of that chunk already rendered
    float fk = 1;
    int wantedTable() const { return clampv((int)par(iTable), 0, kTables - 1); }

    Smooth* smoothFor(int i) { return i == iPos ? &pos : i == iDet ? &det : i == iSpr ? &spr : i == iSub ? &sub : i == iLPos ? &lPos : i == iLRate ? &lRate : i == iEnv ? &amount : nullptr; }
public:
    explicit Wavetable(const ModuleDef& d) : SynthBase(d, .28f, 14), o(voices.size()) { tables(); }
    void prepared() override { for (auto* s : { &pos, &det, &spr, &sub, &lPos, &lRate, &amount }) s->time(.012, sr); lfoPh = 0; cpos = 0; fk = followCoef(sr); }
    void paramChanged(int i) override { if (auto* s = smoothFor(i)) s->set(v[(size_t)i]); }
    void setParam(int i, float x, bool now) override { SynthBase::setParam(i, x, now); if (now) if (auto* s = smoothFor(i)) s->snap(x); }
    void control() override {
        cpos = 0; amt0 = amount.y * 2; pos0 = pos.y * 2 - 1; sub0 = sub.y * .8f; const float g0 = lPos.y;
        for (auto* s : { &pos, &det, &spr, &sub, &lPos, &lRate, &amount }) s->skip(kChunk);
        amt1 = amount.y * 2; pos1 = pos.y * 2 - 1; sub1 = sub.y * .8f;
        const auto t = stdWave(0).tab(1, sr); const float inc = lRate.y / (float)sr, gs = (lPos.y - g0) / (float)kChunk;
        for (int k = 0; k < kChunk; k++) { posLfo[k] = Wave::read(t, lfoPh) * (g0 + gs * (float)k); lfoPh += inc; lfoPh -= (float)(int)lfoPh; }
        for (size_t i = 0; i < voices.size(); i++) {
            if (!voices[i].used) continue; auto& q = o[i];
            if (follow(q.co, par(iCo), fk)) q.mult = std::exp2(q.co / 12);
            if (follow(q.d, par(iD), fk)) q.env.rates(q.d, 2, sr);
            q.moved |= follow(q.s, par(iS), fk); if (q.moved) q.env.sustain(q.s, kChunk);
            if (q.xf.left == 0 && q.table != wantedTable()) { q.oldTable = q.table; q.table = wantedTable(); q.xf.start(sr); }
        }
    }
    void post(float*, float*, int n) override { cpos += n; }
    void startVoice(int i, bool legato) override {
        auto& q = o[(size_t)i]; if (legato) { q.env.resume(q.env.pk); return; }
        q.table = wantedTable(); q.xf = {}; q.moved = false; q.co = par(iCo); q.d = par(iD); q.s = par(iS); q.n = clampv((int)std::lround(par(iUni, 1)), 1, kUni); q.mult = std::exp2(q.co / 12); q.sub = 0; monoOut = q.n == 1;   // a single voice has no panners
        for (int u = 0; u < kUni; u++) q.ph[u] = std::fmod((float)u * .29f, 1.f);   // unison voices start at different phases
        q.env = {}; q.env.start(par(iA), par(iD), par(iS), 2, sr);
    }
    void releaseVoice(int i) override { o[(size_t)i].env.release(); }
    bool renderVoice(int i, const VoiceBlock& b, float* l, float* r) override {
        auto& q = o[(size_t)i]; const int n = b.n; int frame[kChunk]; float frac[kChunk], env[kChunk];
        q.env.fill(env, n);
        const float ps = (pos1 - pos0) / (float)kChunk, as = (amt1 - amt0) / (float)kChunk;
        for (int k = 0; k < n; k++) { const float x = (clampv(pos0 + ps * (float)(cpos + k + 1) + posLfo[cpos + k] + env[k] * (amt0 + as * (float)(cpos + k + 1)), -1.f, 1.f) + 1) * 2; const int a = std::min((int)x, kFrames - 2); frame[k] = a; frac[k] = x - (float)a; }
        const float freq = b.freq * q.mult; const auto& waves = tables()[(size_t)q.table]; const bool fading = q.xf.left > 0; const auto& olds = tables()[(size_t)(fading ? q.oldTable : q.table)];
        float sl[kChunk], sr_[kChunk], mid[kChunk]; std::fill(sl, sl + n, 0.f); std::fill(sr_, sr_ + n, 0.f); std::fill(mid, mid + n, 0.f); int alt = 0;
        for (int u = 0; u < q.n; u++) {
            const float x = q.n > 1 ? (float)u / (float)(q.n - 1) * 2 - 1 : 0.f, f = freq * cents(x * det.y), inc = f / (float)sr;
            Wave::Tab t[kFrames]; for (int w = 0; w < kFrames; w++) t[w] = waves[(size_t)w]->tab(f, sr);
            float* dst = std::abs(x) < 1e-6f ? mid : (alt++ & 1) ? sr_ : sl; float ph = q.ph[u];
            for (int k = 0; k < n; k++) { const float a = Wave::read(t[frame[k]], ph), c = Wave::read(t[frame[k] + 1], ph); dst[k] += a + frac[k] * (c - a); ph += inc; ph -= (float)(int)ph; }
            if (fading) {   // the old table runs out on the same phases
                Wave::Tab was[kFrames]; for (int w = 0; w < kFrames; w++) was[w] = olds[(size_t)w]->tab(f, sr);
                float y = q.ph[u];
                for (int k = 0; k < n; k++) { const float a = Wave::read(t[frame[k]], y), c = Wave::read(t[frame[k] + 1], y), d = Wave::read(was[frame[k]], y), e = Wave::read(was[frame[k] + 1], y); dst[k] += (d + frac[k] * (e - d) - a - frac[k] * (c - a)) * q.xf.old(k); y += inc; y -= (float)(int)y; }
            }
            q.ph[u] = ph;
        }
        if (q.n > 1) { float al, ar; panGains(-spr.y, al, ar); const float g = 1 / std::sqrt((float)q.n); for (int k = 0; k < n; k++) { l[k] = g * (mid[k] + sl[k] * al + sr_[k] * ar); r[k] = g * (mid[k] + sl[k] * ar + sr_[k] * al); } }
        else for (int k = 0; k < n; k++) l[k] = r[k] = mid[k];
        if (sub0 > 0 || sub1 > 0) {
            const float f = freq / 2, inc = f / (float)sr, gs = (sub1 - sub0) / (float)kChunk; const auto t = stdWave(0).tab(f, sr); float ph = q.sub;
            for (int k = 0; k < n; k++) { const float s = Wave::read(t, ph) * (sub0 + gs * (float)(cpos + k + 1)); l[k] += s; r[k] += s; ph += inc; ph -= (float)(int)ph; }
            q.sub = ph;
        }
        q.xf.advance(n);
        return true;
    }
};
}
std::unique_ptr<Instrument> make_wavetable(const ModuleDef& d) { return std::make_unique<Wavetable>(d); }
}
