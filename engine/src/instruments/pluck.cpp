// Pluck: Karplus-Strong strings computed live per voice, then resampled like the cached buffers of js/audio/instruments/pluck.js.
#include "ramp.h"
#include <array>
namespace tk {
namespace {
struct StringParams { float bright, damp, decay, pick, width; };
/** one channel of string() in the JS: sample i of the buffer, produced on demand */
struct KsChannel {
    float* ring = nullptr; int len = 2, pos = 0; uint32_t i = 0; double s = 0, g = 0, k = 0, x1 = 0, ax = 0, ay = 0;
    float raw() {
        if (i++ < (uint32_t)len) { const float out = ring[pos]; if (++pos == len) pos = 0; return out; }   // the excitation itself
        const double x = ring[pos], y = g * ((1 - s) * x + s * x1); x1 = x; ay = k * y + ax - k * ay; ax = y;
        const float out = (float)ay; ring[pos] = out; if (++pos == len) pos = 0; return out;
    }
    void start(double sr, double f, int c, const StringParams& q, float* scratch) {
        const double T = std::max(.08, q.decay * std::exp2((60 - 12 * std::log2(f / 440) - 69) / 30));
        const double N = sr / (f * std::exp2((c ? 1 : -1) * q.width * 2.5 / 1200));
        s = std::min(.5, q.damp * .5); g = std::pow(10, -3 / (f * T));
        len = std::max(2, (int)std::floor(N - s - .4)); const double fr = N - s - len; k = (1 - fr) / (1 + fr);
        pos = 0; i = 0; x1 = ax = ay = 0;
        Rng rng(q.width > .02f ? 11 + c * 7 : 11); float* ex = scratch; const double co = std::pow((double)q.bright, 1.6) * .96 + .04;
        double lp = 0, m = 0; for (int j = 0; j < len; j++) { lp += co * (rng.next() * 2 - 1 - lp); ex[j] = (float)lp; }
        double lp2 = lp; for (int j = 0; j < len; j++) { lp2 += co * (ex[j] - lp2); ex[j] = (float)lp2; m += lp2 / len; }
        const int d = std::max(1, (int)std::floor((double)q.pick * len + .5)); double e = 0;
        for (int j = 0; j < len; j++) { ring[j] = (float)(ex[j] - m - .85 * (ex[(j - d + len) % len] - m)); e += (double)ring[j] * ring[j]; }
        e = .3 / std::sqrt(e > 0 ? e / len : 1); for (int j = 0; j < len; j++) ring[j] = (float)(ring[j] * e);
    }
};
/** a stereo string buffer of n samples, read with linear interpolation at a variable rate */
struct KsString {
    KsChannel ch[2]; uint32_t n = 0, next = 0; float fadeIn = 1, fadeOut = 1, a[2] = {}, b[2] = {}, frac = 0;
    void pull() {
        a[0] = b[0]; a[1] = b[1];
        if (next >= n) { b[0] = b[1] = 0; next++; return; }
        const float g = std::min(1.f, (float)next * fadeIn) * std::min(1.f, (float)(n - 1 - next) * fadeOut);
        b[0] = ch[0].raw() * g; b[1] = ch[1].raw() * g; next++;
    }
    void start(double sr, int key, const StringParams& q, float* scratch) {
        const double f = 440 * std::exp2((key - 69) / 12.), T = std::max(.08, q.decay * std::exp2((60 - 12 * std::log2(f / 440) - 69) / 30));
        n = (uint32_t)std::llround(sr * std::min(5., T * 1.05));
        fadeIn = 1 / (float)std::llround(sr * .0006); fadeOut = 1 / (float)std::min<long long>(n, std::llround(sr * .05));
        for (int c = 0; c < 2; c++) ch[c].start(sr, f, c, q, scratch);
        next = 0; frac = 0; pull(); pull();
    }
    bool ended() const { return next > n + 2; }
    void add(float* l, float* r, int count, float rate, float gain) {
        for (int k = 0; k < count && !ended(); k++) {
            l[k] += gain * (a[0] + frac * (b[0] - a[0])); r[k] += gain * (a[1] + frac * (b[1] - a[1]));
            frac += rate; while (frac >= 1) { frac -= 1; pull(); }
        }
    }
};
class Pluck final : public SynthBase {
    struct V { KsString str[2]; float f0, rate, dblRate, dblGain, noiseEnv, noiseK; uint32_t noise; Svf lp, bp; };
    std::vector<V> o; std::vector<float> rings, scratch, noiseBuf;
    const int iBright = p("bright"), iDamp = p("damp"), iDecay = p("decay"), iPick = p("pick"), iWidth = p("width"), iBody = p("body"), iSize = p("size"), iNoise = p("noise"),
              iDbl = p("dbl"), iDblI = p("dblI"), iTune = p("tune"), iTone = p("tone"), iR = p("r");
    static constexpr float kBody[4][3] = { { 105, 2.2f, 7 }, { 215, 2.6f, 6 }, { 430, 2, 4 }, { 2600, 1.4f, -3 } };
    Glide body, size, tone; std::array<Svf, 4> peaks; Svf lp; float setBody = -1, setSize = -1, setTone = -1;
    Glide* glideFor(int i) { return i == iBody ? &body : i == iSize ? &size : i == iTone ? &tone : nullptr; }
public:
    explicit Pluck(const ModuleDef& d) : SynthBase(d, .3f, 20), o(voices.size()) { stdWave(0); }
    void prepared() override {
        for (auto* s : { &body, &size, &tone }) s->time(.015, sr);
        for (auto& f : peaks) f.reset(); lp.reset(); setBody = setSize = setTone = -1;
        const size_t cap = (size_t)(sr / 16) + 16;                       // longest period: key 12 (16.35 Hz)
        rings.assign(cap * 4 * voices.size(), 0.f); scratch.assign(cap, 0.f);
        for (size_t i = 0; i < o.size(); i++) { o[i] = {}; for (int s = 0; s < 2; s++) for (int c = 0; c < 2; c++) o[i].str[s].ch[c].ring = &rings[(i * 4 + (size_t)(s * 2 + c)) * cap]; }
        noiseBuf.resize((size_t)(2 * sr)); Rng g(77); for (auto& x : noiseBuf) x = g.bi();
    }
    void setParam(int i, float x, bool now) override { SynthBase::setParam(i, x, now); if (auto* s = glideFor(i)) s->set(x, now); }
    void control() override {
        body.step(); size.step(); tone.step();
        if (body.to != setBody || size.to != setSize) { setBody = body.to; setSize = size.to; for (int k = 0; k < 4; k++) peaks[(size_t)k].set(Svf::Peak, kBody[k][0] / setSize, kBody[k][1], setBody * kBody[k][2], sr); }
        if (tone.to != setTone) { setTone = tone.to; lp.set(Svf::LP, setTone, -3, 0, sr); }
    }
    void startVoice(int i, bool legato) override {
        if (legato) return; auto& q = o[(size_t)i]; auto& x = voices[(size_t)i];
        x.amp.start(.0015, .01, 1, par(iR), sr);
        const StringParams sp { par(iBright), par(iDamp), par(iDecay), par(iPick), par(iWidth) };
        const float key = x.key + par(iTune); const int kr = clampv((int)std::floor(key + .5f), 12, 112);
        q.f0 = std::exp2(x.lfTo);                                        // nominal pitch: only later bends change the playback speed
        q.rate = std::exp2((key - (float)kr) / 12);
        q.str[0].start(sr, kr, sp, scratch.data());
        q.dblGain = par(iDbl) * .8f;
        if (q.dblGain > 0) { const int iv = clampv((int)par(iDblI), 0, 2); static constexpr int kSemi[3] = { 0, 12, 7 }; static constexpr float kCent[3] = { 11, 4, 2 };
            q.dblRate = cents(kCent[iv]); q.str[1].start(sr, std::min(112, kr + kSemi[iv]), sp, scratch.data()); }
        q.lp.reset(); q.lp.set(Svf::LP, std::min(19000.f, 900 * std::exp2(x.vel * 5)), -3, 0, sr);   // softer notes are darker
        q.noiseEnv = par(iNoise) * .9f; q.noiseK = (float)std::exp(-1 / (.006 * sr));
        q.bp.reset(); q.bp.set(Svf::BP, std::min(6000.f, 1400 + q.f0 * 2), .7f, 0, sr);
        q.noise = (uint32_t)std::llround(std::fmod((double)counter * .37, 1.7) * sr);
    }
    bool renderVoice(int i, const VoiceBlock& b, float* l, float* r) override {
        auto& q = o[(size_t)i]; std::fill(l, l + b.n, 0.f); std::fill(r, r + b.n, 0.f);
        const float rate = std::min(64.f, q.rate * b.freq / q.f0);
        q.str[0].add(l, r, b.n, rate, 1);
        if (q.dblGain > 0) q.str[1].add(l, r, b.n, rate * q.dblRate, q.dblGain);
        q.lp.process(l, r, b.n);
        if (q.noiseEnv > 1e-5f) for (int k = 0; k < b.n; k++) { const float s = q.noiseEnv * q.bp.tick(noiseBuf[q.noise++ % noiseBuf.size()]); q.noiseEnv *= q.noiseK; l[k] += s; r[k] += s; }
        return !q.str[0].ended();
    }
    void post(float* l, float* r, int n) override {
        for (auto& f : peaks) flush(f, l, r, n);
        flush(lp, l, r, n);
    }
    static void flush(Svf& f, float* l, float* r, int n) { f.process(l, r, n); for (auto* c : { f.c1, f.c2 }) for (int k = 0; k < 2; k++) if (std::abs(c[k]) < 1e-20f) c[k] = 0; }
};
}
std::unique_ptr<Instrument> make_pluck(const ModuleDef& d) { return std::make_unique<Pluck>(d); }
}
