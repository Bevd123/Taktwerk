// Granular: a 6 s grain cloud of a sample, looped and played like an oscillator. Port of js/audio/instruments/granular.js.
// The web version renders the cloud into a buffer. Here each voice computes just the cloud samples it needs from the same
// grain list; only the loudness normalisation needs the whole cloud once. That is always spread over several blocks;
// until it is done the last measured loudness is used (an estimate from the sample if there is none yet).
#include "ramp.h"
#include "json.hpp"
namespace tk {
namespace {
constexpr double kLen = 6, kMaxSize = .5, kMaxRate = 32;
constexpr int kMaxGrains = 6000, kEvery = 7, kSpan = (int)kMaxRate * SynthBase::kChunk + 4;
struct Grain { int start; double x, step; float gl, gr; };
struct Cloud {
    std::vector<Grain> grains; std::vector<float> window; int count = 0, len = 0; float gain = 0, goal = 0; bool valid = false;   // goal = measured gain
};
/** tanh, accurate to 1e-4 and vectorisable */
inline float softClip(float x) {
    x = clampv(x, -4.97f, 4.97f); const float s = x * x;
    return x * (135135 + s * (17325 + s * (378 + s))) / (135135 + s * (62370 + s * (3150 + s * 28)));
}

class Granular final : public SynthBase {
    struct Voice { double pos; float scale, tune; };
    std::vector<Voice> o; SamplePtr smp; std::string sampleId;
    const int iPos = p("pos"), iSpray = p("spray"), iSize = p("size"), iDens = p("dens"), iScan = p("scan"), iJit = p("pitchJ"), iShim = p("shim"), iRev = p("revP"), iSpread = p("spread"), iTune = p("tune");
    Cloud clouds[2]; int cur = 0, total = 0;               // total = cloud length in frames
    // rebuild of the other cloud: wait (parameter still moving) -> grain by grain loudness -> crossfade
    float lastGain = 0; double meanSquare = 0;           // last measured gain; mean square of the sample
    int target = 0;                                        // cloud being measured
    std::vector<float> accL, accR; bool dirty = true, building = false; int wait = 0, next = 0, fade = 0, fadeLen = 1;
    int cpos = 0;                                          // frames of the control chunk already rendered
    float fk = 1;
    static float scaleOf(float tune) { return std::exp2(tune / 12) / keyFreq(60); }

    bool isCloudParam(int i) const { return i == iPos || i == iSpray || i == iSize || i == iDens || i == iScan || i == iJit || i == iShim || i == iRev || i == iSpread; }
    void layout(Cloud& c) {
        const double size = par(iSize), dens = par(iDens), pos = par(iPos), spray = par(iSpray), scan = par(iScan), jit = par(iJit), shim = par(iShim), rev = par(iRev), spread = par(iSpread);
        const int n = clampv((int)std::floor(kLen / (size / 1000) * dens + .5), 8, kMaxGrains), len = clampv((int)std::floor(sr * size / 1000 + .5), 64, (int)c.window.size());
        const double M = smp->frames() - 2, k = smp->sampleRate / sr; Rng rnd(4711);
        for (int i = 0; i < n; i++) {
            const double t = (i + (rnd.next() - .5) * .8) / n, tw = std::fmod(std::fmod(t, 1.0) + 1, 1.0), tri = 1 - std::abs(2 * tw - 1);
            const double at = clampv(pos + (rnd.next() - .5) * spray + tri * scan * (1 - pos), 0.0, 1.0);
            const double semi = (rnd.next() - .5) * 2 * jit, up = rnd.next() < shim ? 12 : 0, dir = rnd.next() < rev ? -1 : 1;
            const double pan = (rnd.next() - .5) * 2 * spread, amp = .6 + .4 * rnd.next(), rate = std::exp2((semi + up) / 12) * dir, step = rate * k, span = std::abs(step) * len;
            c.grains[(size_t)i] = { std::min((int)std::floor(tw * total), total - 1), at * std::max(0.0, M - span) + (rate < 0 ? std::min(span, M) : 0), step,
                                    (float)(amp * std::sqrt((1 - pan) / 2)), (float)(amp * std::sqrt((1 + pan) / 2)) };
        }
        c.count = n; c.len = len; c.valid = false;
        std::sort(c.grains.begin(), c.grains.begin() + n, [](const Grain& a, const Grain& b) { return a.start < b.start; });
        // Hann window by rotating a phasor: this runs on the audio thread, up to 96000 frames
        const double step = 2 * 3.141592653589793 / len, cr = std::cos(step), ci = std::sin(step); double re = 1, im = 0;
        for (int i = 0; i < len; i++) { c.window[(size_t)i] = (float)(.5 - .5 * re); const double t = re * cr - im * ci; im = re * ci + im * cr; re = t; }
    }
    /** adds the frames i0, i0 + di, ... below i1 of one grain to l/r[0], [1], ... */
    void addGrain(const Cloud& c, const Grain& g, int i0, int i1, int di, float* l, float* r) const {
        const float* s0 = smp->left(); const float* s1 = smp->right(); const double M = smp->frames() - 2;
        for (int i = i0, k = 0; i < i1; i += di, k++) {
            const double x = g.x + g.step * i; if (x < 0 || x >= M) continue;
            const int q = (int)x; const float f = (float)(x - q), w = c.window[(size_t)i];
            l[k] += (s0[q] + (s0[q + 1] - s0[q]) * f) * w * g.gl; r[k] += (s1[q] + (s1[q + 1] - s1[q]) * f) * w * g.gr;
        }
    }
    /** cloud frames q0 .. q0 + n - 1 (wrapping at the loop end) */
    void synthesise(const Cloud& c, int q0, int n, float* l, float* r) const {
        std::fill(l, l + n, 0.f); std::fill(r, r + n, 0.f);
        const auto first = c.grains.begin(), last = first + c.count;
        for (int shift = -total; shift <= total; shift += total) {
            auto it = std::upper_bound(first, last, q0 - shift - c.len, [](int v_, const Grain& g) { return v_ < g.start; });
            for (; it != last && it->start + shift < q0 + n; ++it) {
                const int s = it->start + shift, a = std::max(q0, s), b = std::min(q0 + n, s + c.len);
                if (a < b) addGrain(c, *it, a - s, b - s, 1, l + (a - q0), r + (a - q0));
            }
        }
        for (int k = 0; k < n; k++) { l[k] = softClip(l[k] * c.gain); r[k] = softClip(r[k] * c.gain); }
    }
    /** new grain list for cloud m, usable at once; its loudness is measured over the following blocks */
    void startBuild(int m) {
        Cloud& c = clouds[m]; layout(c);
        double power = 0; for (int i = 0; i < c.count; i++) power += (double)c.grains[(size_t)i].gl * c.grains[(size_t)i].gl + (double)c.grains[(size_t)i].gr * c.grains[(size_t)i].gr;
        power *= .375 * c.len * meanSquare / total;        // .375 = mean square of the window
        c.gain = c.goal = lastGain > 0 ? lastGain : (float)std::min(60.0, .24 / std::sqrt(power / 2 + 1e-9));
        std::fill(accL.begin(), accL.end(), 0.f); std::fill(accR.begin(), accR.end(), 0.f);
        target = m; dirty = false; building = true; next = 0;
    }
    /** works on about `budget` grain frames; true when the loudness is measured */
    bool buildStep(int budget) {
        Cloud& c = clouds[target]; const int slots = (total + kEvery - 1) / kEvery; float tl[64], tr[64];
        for (; next < c.count && budget > 0; next++) {
            const Grain& g = c.grains[(size_t)next];
            // only every 7th frame of the loop counts for the loudness
            for (int part = 0; part < 2; part++) {
                const int from = part ? total - g.start : 0, to = part ? c.len : std::min(c.len, total - g.start), origin = part ? g.start - total : g.start;
                if (from >= to) continue;
                int slot = (origin + from + kEvery - 1) / kEvery;
                for (int i = slot * kEvery - origin; i < to && slot < slots; i += 64 * kEvery, slot += 64) {
                    const int m = std::min({ 64, (to - i + kEvery - 1) / kEvery, slots - slot });
                    std::fill(tl, tl + m, 0.f); std::fill(tr, tr + m, 0.f); addGrain(c, g, i, i + m * kEvery - kEvery + 1, kEvery, tl, tr);
                    for (int k = 0; k < m; k++) { accL[(size_t)(slot + k)] += tl[k]; accR[(size_t)(slot + k)] += tr[k]; }
                }
            }
            budget -= c.len / kEvery + 1;
        }
        if (next < c.count) return false;
        double e = 0; for (int k = 0; k < slots; k++) e += (double)accL[(size_t)k] * accL[(size_t)k] + (double)accR[(size_t)k] * accR[(size_t)k];
        c.goal = lastGain = (float)std::min(60.0, .24 / std::sqrt(e / ((double)total / kEvery) / 2 + 1e-9)); building = false; return true;
    }
    bool sounding() const { for (const auto& x : voices) if (x.used) return true; return false; }
    void invalidate() { clouds[0].valid = clouds[1].valid = false; dirty = true; building = false; wait = 0; fade = 0; lastGain = 0; }
public:
    explicit Granular(const ModuleDef& d) : SynthBase(d, .3f, 16), o(voices.size()) {}
    void prepared() override {
        total = (int)std::floor(sr * kLen + .5); fadeLen = (int)(.08 * sr);
        for (auto& c : clouds) { c.grains.resize(kMaxGrains); c.window.resize((size_t)(kMaxSize * sr) + 2); }
        accL.resize((size_t)(total / kEvery) + 2); accR.resize(accL.size()); cpos = 0; fk = followCoef(sr); invalidate();
    }
    void setData(std::string_view json, const SampleBank& bank) override {
        const auto j = nlohmann::json::parse(json.begin(), json.end(), nullptr, false);
        sampleId = j.is_object() && j.contains("sample") && j["sample"].is_string() ? j["sample"].get<std::string>() : std::string();
        smp = bank.get(sampleId); if (smp && smp->frames() < 3) smp = nullptr;
        meanSquare = 0;
        if (smp) { for (int i = 0; i < smp->frames(); i++) meanSquare += .5 * ((double)smp->left()[i] * smp->left()[i] + (double)smp->right()[i] * smp->right()[i]); meanSquare /= smp->frames(); }
        invalidate();
    }
    void setParam(int i, float x, bool now) override {
        const bool changed = v[(size_t)i] != x; SynthBase::setParam(i, x, now);
        // throttled, not debounced: while a parameter keeps moving, one rebuild and crossfade follows the other
        if (changed && isCloudParam(i)) { if (now) wait = 0; else if (!dirty) wait = (int)(.02 * sr); dirty = true; }
    }
    void settle() override {
        if (!smp || (!dirty && !building && clouds[cur].valid)) return;
        startBuild(cur); buildStep(INT32_MAX); Cloud& c = clouds[cur]; c.gain = c.goal; c.valid = true; fade = 0; wait = 0;
    }
    // a new note never waits for the measurement: without sounding voices it takes the new grains straight away
    void noteOn(const Note& n) override {
        if (smp && (!clouds[cur].valid || (dirty && !sounding()))) { startBuild(cur); clouds[cur].valid = true; fade = 0; }
        SynthBase::noteOn(n);
    }
    // keeps render() coming until the measurement is finished
    bool active() const override { return SynthBase::active() || (smp && (dirty || building)); }
    void control() override {
        fade = std::max(0, fade - kChunk);
        for (size_t i = 0; i < voices.size(); i++) if (voices[i].used && follow(o[i].tune, par(iTune), fk)) o[i].scale = scaleOf(o[i].tune);
        Cloud& now = clouds[cur]; now.gain += (now.goal - now.gain) * .2f;
        cpos = 0;
        if (!smp || fade > 0) return;
        if (building) {
            if (buildStep(kChunk * 400) && target != cur) {
                Cloud& ready = clouds[target]; ready.gain = ready.goal; ready.valid = true;
                fade = clouds[cur].valid && sounding() ? fadeLen : 0; cur = target;
            }
        } else if (dirty) { if (wait > 0) wait -= kChunk; else startBuild(cur ^ 1); }
    }
    void post(float*, float*, int n) override { cpos += n; }
    void startVoice(int i, bool legato) override {
        if (legato) return;
        o[(size_t)i] = { std::fmod((double)counter * 1.37, kLen) * sr, scaleOf(par(iTune)), par(iTune) };
    }
    bool renderVoice(int i, const VoiceBlock& b, float* l, float* r) override {
        auto& q = o[(size_t)i]; const Cloud& c = clouds[cur];
        if (!smp || !c.valid) return false;
        const double rate = std::min((double)(b.freq * q.scale), kMaxRate);
        const int q0 = (int)q.pos, span = (int)(q.pos + rate * (b.n - 1)) - q0 + 2;
        float cl[kSpan], cr[kSpan];
        auto play = [&](const Cloud& from, float* outL, float* outR) {
            synthesise(from, q0, span, cl, cr); double x = q.pos - q0;
            for (int k = 0; k < b.n; k++, x += rate) { const int a = (int)x; const float f = (float)(x - a); outL[k] = cl[a] + (cl[a + 1] - cl[a]) * f; outR[k] = cr[a] + (cr[a + 1] - cr[a]) * f; }
        };
        play(c, l, r);
        if (fade > 0) {
            float oldL[kChunk], oldR[kChunk]; play(clouds[cur ^ 1], oldL, oldR);
            for (int k = 0; k < b.n; k++) { const float old = std::max(0.f, (float)(fade - cpos - k) / (float)fadeLen); l[k] += (oldL[k] - l[k]) * old; r[k] += (oldR[k] - r[k]) * old; }
        }
        q.pos += rate * b.n; while (q.pos >= total) q.pos -= total;
        return true;
    }
};
}
std::unique_ptr<Instrument> make_granular(const ModuleDef& d) { return std::make_unique<Granular>(d); }
}
