// 3x Osc: three oscillators with FM/AM/ring routing and unison. Port of js/audio/instruments/triosc.js.
#include "ramp.h"
namespace tk {
namespace {
constexpr int kNoiseWave = 8, kUni = 5;
class Triosc final : public SynthBase {
    // routing, waves and unison count are fixed per note, like the node graph of the web version
    struct Voice {
        float ph[3][kUni], modPh; int w[3], n, mod; float mult[3]; double noise; Wave::Tab fmTab[3][kUni];
        // coarse tune and start phase also act on a sounding note: phase offsets move as a short pitch nudge
        float co[3], at[3][kUni], modAt, step[3][kUni], modStep; int oldW[3]; XFade xf[3]; Wave::Tab oldTab[3][kUni]; float base[3]; bool nudging[3];
    };
    float fk = 1;
    static float quantised(float base, int u, int n) { const float ph = n > 1 ? std::fmod(base + (float)u * .29f, 1.f) : base; return (float)((int)std::lround(ph * 24) % 24) / 24; }
    /** per-frame phase increment that carries `at` to `to` the short way round */
    float nudge(float& at, float to) const {
        float d = to - at; d -= std::floor(d + .5f); if (d == 0) return 0;
        const float m = std::abs(d) < 1e-4f ? d : d * fk; at += m; at -= std::floor(at); return m / (float)kChunk;
    }
    void follows(Voice& q) {
        for (int s = 0; s < 3; s++) {
            if (follow(q.co[s], par(iCo[s]), fk)) q.mult[s] = std::exp2(q.co[s] / 12);
            const float base = par(iPh[s]); if (base != q.base[s] || q.nudging[s]) { q.base[s] = base; q.nudging[s] = false; for (int u = 0; u < q.n; u++) { q.step[s][u] = nudge(q.at[s][u], quantised(base, u, q.n)); q.nudging[s] |= q.step[s][u] != 0; } }
            const int w = clampv((int)par(iW[s]), 0, kNoiseWave);
            // noise is a single voice and pans differently, so a switch from or to it under unison waits for the next note
            if (q.xf[s].left == 0 && w != q.w[s] && (q.n == 1 || (w != kNoiseWave && q.w[s] != kNoiseWave))) { q.oldW[s] = q.w[s]; q.w[s] = w; q.xf[s].start(sr); std::copy(q.fmTab[s], q.fmTab[s] + kUni, q.oldTab[s]); for (auto& t : q.fmTab[s]) t = {}; }
        }
        if (q.mod) q.modStep = nudge(q.modAt, quantised(par(iPh[2]), 0, 1));
    }
    std::vector<Voice> o; std::vector<float> noiseTab;
    const int iW[3] = { p("w1"), p("w2"), p("w3") }, iCo[3] = { p("co1"), p("co2"), p("co3") }, iFi[3] = { p("fi1"), p("fi2"), p("fi3") }, iVol[3] = { p("vol1"), p("vol2"), p("vol3") },
              iPan[3] = { p("pan1"), p("pan2"), p("pan3") }, iPh[3] = { p("ph1"), p("ph2"), p("ph3") };
    const int iMod = p("mod"), iAmt = p("modAmt"), iUni = p("uni"), iDet = p("uniDet"), iSpr = p("uniSpr");
    Smooth det, spr, amt, fine[3], vol[3], pan[3];
    float amt0 = 0, amt1 = 0;                              // modulation depth at the start and end of the control chunk
    float vol0[3] = {}, vol1[3] = {};                      // oscillator gains at the start and end of the control chunk
    int cpos = 0;                                          // frames of the control chunk already rendered

    template <class F> void smoothers(F f) { f(det, iDet); f(spr, iSpr); f(amt, iAmt); for (int i = 0; i < 3; i++) { f(fine[i], iFi[i]); f(vol[i], iVol[i]); f(pan[i], iPan[i]); } }
    static float gainOf(float x) { return x * x * 1.1f; }

    // one oscillator; fm = audio-rate frequency offset in units of the voice frequency
    void osc(Voice& q, int slot, int u, float& phase, float freq, float ratio, float tune, const float* fm, float depth, float* out, int n, float dph) {
        if (q.w[slot] == kNoiseWave) {                     // unpitched 2 s noise loop
            const int len = (int)noiseTab.size() - 1; int i = (int)q.noise; const float fr = (float)(q.noise - i);
            for (int k = 0; k < n; k++) { out[k] = noiseTab[(size_t)i] + fr * (noiseTab[(size_t)i + 1] - noiseTab[(size_t)i]); if (++i >= len) i = 0; }
            return;
        }
        const Wave& w = stdWave(q.w[slot]); const float base = freq * tune / (float)sr; float x = phase;
        if (!fm) {
            const auto t = w.tab(freq * ratio * tune, sr); const float inc = base * ratio + dph;
            if (dph == 0) for (int k = 0; k < n; k++) { out[k] = Wave::read(t, x); x += inc; x -= std::floor(x); }
            else for (int k = 0; k < n; k++) { out[k] = Wave::read(t, x); x += inc; x -= std::floor(x); if (x >= 1) x = 0; }   // a backward nudge can round up to 1
        } else {                                           // the browser picks the band limit by the instantaneous frequency
            Wave::Tab& t = q.fmTab[slot][u];
            for (int k = 0; k < n; k++) {
                if (!t.a || ((cpos + k) & 3) == 0) t = w.tab(freq * tune * (ratio + depth * fm[k]), sr);
                out[k] = Wave::read(t, x); x += base * (ratio + depth * fm[k]); x += dph; x -= std::floor(x); if (x >= 1) x = 0;
            }
        }
        phase = x;
    }
    // unison bank of oscillator s: adds the panned stereo sum to l/r and the plain sum of all voices to raw; returns false if the result is mono
    bool bankFaded(Voice& q, int s, float freq, const float* fm, float depth, float* l, float* r, float* raw, int n) {
        if (q.xf[s].left == 0) return bank(q, s, freq, fm, depth, l, r, raw, n);
        float ph[kUni]; std::copy(q.ph[s], q.ph[s] + kUni, ph); const int w = q.w[s];
        float ol[kChunk] = {}, orr[kChunk] = {}, oraw[kChunk] = {}, nl[kChunk] = {}, nr[kChunk] = {}, nraw[kChunk] = {};
        q.w[s] = q.oldW[s]; std::swap_ranges(q.fmTab[s], q.fmTab[s] + kUni, q.oldTab[s]); bank(q, s, freq, fm, depth, ol, orr, oraw, n);
        float after[kUni]; std::copy(q.ph[s], q.ph[s] + kUni, after);
        q.w[s] = w; std::copy(ph, ph + kUni, q.ph[s]); std::swap_ranges(q.fmTab[s], q.fmTab[s] + kUni, q.oldTab[s]);
        const bool st = bank(q, s, freq, fm, depth, nl, nr, nraw, n);
        if (w == kNoiseWave) std::copy(after, after + kUni, q.ph[s]);   // noise has no phase: the old wave keeps its own
        for (int k = 0; k < n; k++) { const float a = q.xf[s].old(k); l[k] += nl[k] + (ol[k] - nl[k]) * a; r[k] += nr[k] + (orr[k] - nr[k]) * a; if (raw) raw[k] += nraw[k] + (oraw[k] - nraw[k]) * a; }
        return st;
    }
    bool bank(Voice& q, int s, float freq, const float* fm, float depth, float* l, float* r, float* raw, int n) {
        const int count = q.w[s] == kNoiseWave ? 1 : q.n; float buf[kChunk], sl[kChunk], sr_[kChunk], mid[kChunk];
        std::fill(sl, sl + n, 0.f); std::fill(sr_, sr_ + n, 0.f); std::fill(mid, mid + n, 0.f); int alt = 0;
        for (int u = 0; u < count; u++) {
            const float x = count > 1 ? (float)u / (float)(count - 1) * 2 - 1 : 0.f, c = fine[s].y + x * det.y;
            osc(q, s, u, q.ph[s][u], freq, q.mult[s], cents(c), fm, depth, buf, n, q.step[s][u]);
            float* dst = std::abs(x) < 1e-6f ? mid : (alt++ & 1) ? sr_ : sl;
            for (int k = 0; k < n; k++) dst[k] += buf[k];
            if (raw) for (int k = 0; k < n; k++) raw[k] += buf[k];
        }
        if (count == 1) { for (int k = 0; k < n; k++) { l[k] += mid[k]; r[k] += mid[k]; } return false; }
        float al, ar; panGains(-spr.y, al, ar); const float g = 1 / std::sqrt((float)count);
        for (int k = 0; k < n; k++) { l[k] += g * (mid[k] + sl[k] * al + sr_[k] * ar); r[k] += g * (mid[k] + sl[k] * ar + sr_[k] * al); }
        return true;
    }
    float volume(int s, int k) const { return vol0[s] + (vol1[s] - vol0[s]) * (float)(cpos + k + 1) / (float)kChunk; }
    // oscillator s through its volume and panner into the voice
    void output(int s, bool stereo, float* l, float* r, float* outL, float* outR, int n) {
        for (int k = 0; k < n; k++) { const float g = volume(s, k); l[k] *= g; r[k] *= g; }
        if (stereo) panStereo(l, r, n, pan[s].y);
        else { float gl, gr; panGains(pan[s].y, gl, gr); for (int k = 0; k < n; k++) { l[k] *= gl; r[k] *= gr; } }
        for (int k = 0; k < n; k++) { outL[k] += l[k]; outR[k] += r[k]; }
    }
public:
    explicit Triosc(const ModuleDef& d) : SynthBase(d, .22f, 20), o(voices.size()) {}
    void prepared() override {
        smoothers([&](Smooth& s, int) { s.time(.012, sr); }); cpos = 0; fk = followCoef(sr);
        Rng rnd(77); noiseTab.resize((size_t)(2 * sr) + 1); for (size_t i = 0; i + 1 < noiseTab.size(); i++) noiseTab[i] = rnd.bi(); noiseTab.back() = noiseTab[0];
    }
    void paramChanged(int i) override { smoothers([&](Smooth& s, int id) { if (id == i) s.set(v[(size_t)i]); }); }
    void setParam(int i, float x, bool now) override { SynthBase::setParam(i, x, now); if (now) smoothers([&](Smooth& s, int id) { if (id == i) s.snap(x); }); }
    void control() override {
        cpos = 0; amt0 = amt.y; for (int i = 0; i < 3; i++) vol0[i] = gainOf(vol[i].y);
        for (size_t i = 0; i < voices.size(); i++) if (voices[i].used) follows(o[i]);
        smoothers([&](Smooth& s, int) { s.skip(kChunk); }); amt1 = amt.y; for (int i = 0; i < 3; i++) vol1[i] = gainOf(vol[i].y);
    }
    void post(float*, float*, int n) override { cpos += n; }
    void startVoice(int i, bool legato) override {
        if (legato) return; auto& q = o[(size_t)i];
        q.n = clampv((int)std::lround(par(iUni, 1)), 1, kUni); q.mod = (int)par(iMod); q.noise = std::fmod((double)counter * .37, 1.7) * sr;
        monoOut = q.mod >= 4 && q.n == 1;                  // AM carriers bypass the panners
        for (auto& slot : q.fmTab) for (auto& t : slot) t = {};
        for (int s = 0; s < 3; s++) {
            q.w[s] = clampv((int)par(iW[s]), 0, kNoiseWave); q.co[s] = par(iCo[s]); q.mult[s] = std::exp2(q.co[s] / 12); q.xf[s] = {};
            const float base = par(iPh[s]); q.base[s] = base; q.nudging[s] = false;
            // start phases come in 24 steps, like the cached PeriodicWaves
            for (int u = 0; u < kUni; u++) { q.ph[s][u] = q.at[s][u] = quantised(base, u, q.n); q.step[s][u] = 0; }
        }
        q.modPh = q.modAt = quantised(par(iPh[2]), 0, 1); q.modStep = 0;
    }
    bool renderVoice(int i, const VoiceBlock& b, float* l, float* r) override {
        auto& q = o[(size_t)i]; raw(q, b, l, r);
        for (int s = 0; s < 3; s++) q.xf[s].advance(b.n);
        q.noise += b.n; const double len = (double)noiseTab.size() - 1; if (q.noise >= len) q.noise -= len;
        return true;
    }
private:
    void raw(Voice& q, const VoiceBlock& b, float* l, float* r) {
        const int n = b.n, mod = q.mod;
        float tl[kChunk], tr[kChunk], mod3[kChunk], sum2[kChunk];
        auto clear = [&] { std::fill(tl, tl + n, 0.f); std::fill(tr, tr + n, 0.f); };
        auto used = [&](int s) { return vol0[s] > 0 || vol1[s] > 0; };
        std::fill(l, l + n, 0.f); std::fill(r, r + n, 0.f);
        if (mod) osc(q, 2, 0, q.modPh, b.freq, q.mult[2], cents(fine[2].y), nullptr, 0, mod3, n, q.modStep);
        if (mod >= 4) {                                    // AM / ring modulation by oscillator 3
            float al[kChunk], ar[kChunk]; std::fill(al, al + n, 0.f); std::fill(ar, ar + n, 0.f);
            for (int s = 0; s < (mod == 5 ? 2 : 1); s++) {
                clear(); bankFaded(q, s, b.freq, nullptr, 0, tl, tr, nullptr, n);
                for (int k = 0; k < n; k++) { const float g = volume(s, k); al[k] += tl[k] * g; ar[k] += tr[k] * g; }
            }
            for (int k = 0; k < n; k++) {
                const float a = amt0 + (amt1 - amt0) * (float)(cpos + k + 1) / (float)kChunk, g = mod == 5 ? mod3[k] : 1 - a / 2 + a / 2 * mod3[k]; l[k] = al[k] * g; r[k] = ar[k] * g; }
            if (mod == 4 && used(1)) { clear(); const bool st = bankFaded(q, 1, b.freq, nullptr, 0, tl, tr, nullptr, n); output(1, st, tl, tr, l, r, n); }
            return;
        }
        auto depthOf = [&](float k, int from) { return k * k * 7 * q.mult[from]; };
        std::fill(sum2, sum2 + n, 0.f);
        if (used(1) || mod == 2 || mod == 3) {             // oscillator 2 first: it may modulate oscillator 1
            clear(); const float* fm = mod == 2 || mod == 3 ? mod3 : nullptr; const float d = mod == 2 ? depthOf(amt1 * .8f, 2) : depthOf(amt1, 2);
            const bool st = bankFaded(q, 1, b.freq, fm, d, tl, tr, sum2, n); if (used(1)) output(1, st, tl, tr, l, r, n);
        }
        if (used(0) || mod == 1 || mod == 2 || mod == 3) {
            clear(); const float* fm = nullptr; float d = 0;
            if (mod == 1 || mod == 3) { fm = mod3; d = depthOf(amt1, 2); }
            else if (mod == 2 && q.w[1] != kNoiseWave) { fm = sum2; d = depthOf(amt1, 1); }
            const bool st = bankFaded(q, 0, b.freq, fm, d, tl, tr, nullptr, n); if (used(0)) output(0, st, tl, tr, l, r, n);
        }
        if (used(2)) { clear(); const bool st = bankFaded(q, 2, b.freq, nullptr, 0, tl, tr, nullptr, n); output(2, st, tl, tr, l, r, n); }
    }
};
}
std::unique_ptr<Instrument> make_triosc(const ModuleDef& d) { return std::make_unique<Triosc>(d); }
}
