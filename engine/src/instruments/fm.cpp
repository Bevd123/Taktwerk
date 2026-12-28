// FM: six operators, eleven algorithms, per-operator ADSR, feedback wave on operator 6. Port of js/audio/instruments/fm.js.
// As in the node graph the modulators add Hz to the carrier frequency (linear FM, not phase modulation).
#include "ramp.h"
#include <array>
#include <string>
namespace tk {
namespace {
constexpr int kOps = 6;
struct Alg { uint8_t mod[kOps]; uint8_t car; };   // mod[i]: bit mask of the operators that operator i feeds
constexpr uint8_t B(int i) { return (uint8_t)(1 << (i - 1)); }
constexpr Alg kAlg[11] = {
    { { 0, B(1), 0, B(3), 0, B(5) }, B(1) | B(3) | B(5) }, { { 0, B(1), 0, B(3), B(4), B(5) }, B(1) | B(3) },
    { { 0, B(1), B(2), 0, B(4), B(5) }, B(1) | B(4) }, { { 0, B(1), B(2), B(3), B(4), B(5) }, B(1) },
    { { 0, B(1), B(1), 0, B(4), B(4) }, B(1) | B(4) }, { { 0, B(1), B(1), B(1), B(1), B(1) }, B(1) },
    { { 0, B(1), B(2), B(3), 0, B(5) }, B(1) | B(5) }, { { 0, 0, 0, 0, 0, B(1) | B(2) | B(3) | B(4) | B(5) }, 31 },
    { { 0, 0, B(1) | B(2), 0, 0, B(4) | B(5) }, B(1) | B(2) | B(4) | B(5) }, { { 0, 0, 0, 0, 0, B(5) }, 31 },
    { { 0, 0, 0, 0, 0, 0 }, 63 },
};
/** DX style self-feedback as a fixed spectrum: x = sin(wt + b x) = sum 2/(n b) J_n(n b) sin(n wt) */
const Wave& fbWave(int q) {
    static const auto t = [] {
        std::array<std::shared_ptr<const Wave>, 12> w;
        for (int k = 1; k <= 12; k++) {
            const double b = k / 12.0 * .98;
            w[(size_t)k - 1] = Wave::make([b](int n) {
                double s = 0; if (n <= 48) for (int i = 0; i < 64; i++) { const double a = (i + .5) * 3.141592653589793 / 64; s += std::cos(n * a - n * b * std::sin(a)); }
                return std::pair<float, float>{ 0.f, n <= 48 ? (float)(2 / (n * b) * s / 64) : 0.f };
            }, false);
        }
        return w;
    }();
    return *t[(size_t)clampv(q, 1, 12) - 1];
}
float beta(float l) { return 11 * std::pow(std::max(0.f, l), 2.4f); }

class Fm final : public SynthBase {
    struct Op { float ph = 0, ratio = 1, devRatio = 1, det = 1, car = 0, dev = 0, decay = 1, d = 1, rl = .1f, tabRatio = 1, tabDet = 1; Env eg; };   // decay: how much of the way to sustain is left
    struct Voice { Op op[kOps]; int alg = 0, act = 0, fb = 0, oldFb = 0; XFade xf; int64_t age = 0; float velDev = 0, keyDev = 1; int64_t natural = 0; bool sustains = true, released = false; };   // natural: frames until a note without sustain ends
    std::vector<Voice> o;
    const int iAlg = p("alg"), iFb = p("fb"), iIndex = p("index"), iVel = p("vMod");
    int iR[kOps], iT[kOps], iL[kOps], iA[kOps], iD[kOps], iS[kOps], iRl[kOps];
public:
    explicit Fm(const ModuleDef& d) : SynthBase(d, .3f, 16), o(voices.size()) {
        for (int k = 0; k < kOps; k++) { const auto n = std::to_string(k + 1); iR[k] = p("r" + n); iT[k] = p("t" + n); iL[k] = p("l" + n); iA[k] = p("a" + n); iD[k] = p("d" + n); iS[k] = p("s" + n); iRl[k] = p("rl" + n); }
        monoOut = true;
        fbWave(1); stdWave(0);   // build the shared tables off the audio thread
    }
    /** operators that are audible: a carrier or (indirectly) feeding one */
    int activeOps(const Alg& a) const {
        int act = 0;   // modulators always have higher numbers than their carriers, so one ascending pass is enough
        for (int i = 0; i < kOps; i++) if (par(iL[i]) > .001f && ((a.car >> i & 1) || (a.mod[i] & act))) act |= 1 << i;
        return act;
    }
    bool ownEnvelope(float& longest) override {
        const Alg& a = kAlg[clampv((int)par(iAlg), 0, 10)]; const int c = activeOps(a) & a.car; longest = .01f;
        for (int i = 0; i < kOps; i++) if (c >> i & 1) longest = std::max(longest, par(iRl[i]));
        return true;
    }
    void prepared() override { for (auto& x : o) x = {}; }
    void startVoice(int i, bool legato) override {
        auto& q = o[(size_t)i]; const auto& x = voices[(size_t)i];
        if (legato) { for (auto& op : q.op) op.eg.resume(1); q.released = false; return; }
        q = {}; q.alg = clampv((int)par(iAlg), 0, 10); const Alg& a = kAlg[q.alg]; q.act = activeOps(a); q.fb = (int)std::lround(par(iFb) * 12);
        q.velDev = (x.vel - .8f) * 1.6f; q.keyDev = std::exp2(-std::max(0.f, x.key - 72) / 30); const float devScale = (1 + q.velDev * par(iVel)) * q.keyDev;
        float nat = 0; const float norm = carNorm(a);
        for (int k = 0; k < kOps; k++) if (q.act >> k & 1) {
            auto& op = startOp(q, k); const float lv = par(iL[k]);
            op.car = lv * lv * norm; op.dev = beta(lv) * devScale * par(iIndex);
            if (a.car >> k & 1) nat = std::max(nat, par(iA[k]) + op.d * 2.2f);
        }
        q.natural = (int64_t)(std::max(nat, .01f) * sr); q.sustains = sustainsNow(q, a);
    }
    static bool sustainsNow(const Voice& q, const Alg& a) { for (int k = 0; k < kOps; k++) if (((q.act & a.car) >> k & 1) && q.op[k].eg.s > .0004f) return true; return false; }
    Op& startOp(Voice& q, int k) {
        auto& op = q.op[k]; op.ratio = op.devRatio = op.tabRatio = std::max(.001f, par(iR[k])); op.det = op.tabDet = cents(par(iT[k])); op.d = par(iD[k]); op.rl = par(iRl[k]);
        op.eg.start(par(iA[k]), op.d, par(iS[k]), op.rl, sr); return op;
    }
    /** envelope times, feedback and operators switched on while the note sounds */
    void control() override {
        for (size_t i = 0; i < voices.size(); i++) {
            if (!voices[i].used) continue; auto& q = o[i]; const Alg& a = kAlg[q.alg];
            for (int added = activeOps(a) & ~q.act, k = 0; added; k++, added >>= 1) if (added & 1) {
                auto& op = startOp(q, k); op.ph = 0; op.car = op.dev = 0; q.act |= 1 << k;   // level glides up from 0
                // the envelope is where it would be had the operator sounded from the start
                const int attack = op.eg.left;
                if (q.age >= attack) { const float s = op.eg.s; op.decay = std::pow(op.eg.kd, (float)(q.age - attack)); op.eg.y = s + (1 - s) * op.decay; op.eg.st = Env::Hold; }
                else for (int64_t t = 0; t < q.age; t++) op.eg.next();
                if (q.released) op.eg.release();
            }
            for (int k = 0; k < kOps; k++) if (q.act >> k & 1) {
                auto& op = q.op[k]; const float d = par(iD[k]), rl = par(iRl[k]); if (d == op.d && rl == op.rl) continue;
                if (!q.released && (a.car >> k & 1)) q.natural = (int64_t)((double)q.natural * d / std::max(1e-4f, op.d));
                op.d = d; op.rl = rl; op.eg.rates(d, rl, sr);
            }
            for (auto& op : q.op) { op.tabRatio = op.ratio; op.tabDet = op.det; }   // wave table choice and note end are decided once per chunk
            if (!q.released) q.sustains = sustainsNow(q, a);
            const int fb = (int)std::lround(par(iFb) * 12); if (q.xf.left == 0 && fb != q.fb) { q.oldFb = q.fb; q.fb = fb; q.xf.start(sr); }
        }
    }
    static float carNorm(const Alg& a) { int n = 0; for (int k = 0; k < kOps; k++) n += a.car >> k & 1; return 1 / std::sqrt((float)n); }
    void releaseVoice(int i) override {
        auto& q = o[(size_t)i]; for (auto& op : q.op) op.eg.release();
        q.released = true; q.natural = std::max<int64_t>(q.natural, (int64_t)(.012 * sr));
    }
    bool renderVoice(int i, const VoiceBlock& b, float* l, float* r) override {
        auto& q = o[(size_t)i]; const int n = b.n;
        std::fill(l, l + n, 0.f);
        const float bend = b.bend, f = b.freq / bend;   // the modulation depth follows glide only
        float fm[kOps][kChunk] = {}; const Alg& a = kAlg[q.alg]; const float norm = carNorm(a), index = par(iIndex), devScale = (1 + q.velDev * par(iVel)) * q.keyDev;
        // parameter smoothing per sample, so that block splits do not matter
        const float sm = 1 - std::exp(-1 / (.012f * (float)sr)), smR = 1 - std::exp(-1 / (.01f * (float)sr)), toPh = 1 / (float)sr, ny = .5f * (float)sr;
        for (int k = kOps - 1; k >= 0; k--) {
            if (!(q.act >> k & 1)) continue;
            auto& op = q.op[k]; const int to = a.mod[k] & q.act; const bool car = a.car >> k & 1;
            const float lv = par(iL[k]), carTo = lv * lv * norm, devTo = beta(lv) * devScale * index, ratioTo = std::max(.001f, par(iR[k]));
            const float detTo = cents(par(iT[k])), susTo = par(iS[k]), devF = op.devRatio * f;
            float s[kChunk], ph[kChunk], acc = op.ph;
            for (int j = 0; j < n; j++) { ph[j] = acc; op.ratio += (ratioTo - op.ratio) * smR; op.det += (detTo - op.det) * sm; acc += clampv((op.ratio * f + fm[k][j]) * (op.det * bend), -ny, ny) * toPh; acc -= std::floor(acc); if (acc >= 1) acc = 0; }
            op.ph = acc;
            const Wave::Tab tab = k == 5 && q.fb > 0 ? fbWave(q.fb).tab((op.tabRatio * f) * (op.tabDet * bend), sr) : stdWave(0).tab(100, sr);
            for (int j = 0; j < n; j++) s[j] = Wave::read(tab, ph[j]);
            if (k == 5 && q.xf.left > 0) { const Wave::Tab was = q.oldFb > 0 ? fbWave(q.oldFb).tab((op.tabRatio * f) * (op.tabDet * bend), sr) : stdWave(0).tab(100, sr); for (int j = 0; j < n; j++) s[j] += (Wave::read(was, ph[j]) - s[j]) * q.xf.old(j); }
            Env& eg = op.eg; if (std::abs(susTo - eg.s) < 1e-6f) eg.s = susTo;
            for (int j = 0; j < n; j++) {   // a moved sustain level takes effect at once, not only as fast as the decay
                const float ds = (susTo - eg.s) * sm; eg.s += ds;
                if (eg.st == Env::Hold) { op.decay *= eg.kd; eg.y = std::max(0.0, eg.y + ds * (1 - op.decay)); }
                s[j] *= eg.next();
            }
            if (op.decay < 1e-8f) op.decay = 0;
            if (op.eg.st == Env::Hold && op.eg.s == 0 && op.eg.y < 1e-8f) op.eg.y = 0;   // no denormals
            if (car) for (int j = 0; j < n; j++) { op.car += (carTo - op.car) * sm; l[j] += s[j] * op.car; }
            if (to) {   // deviation = index * modulator frequency
                for (int j = 0; j < n; j++) { op.dev += (devTo - op.dev) * sm; s[j] *= op.dev * devF; }
                for (int t = 0; t < k; t++) if (to >> t & 1) for (int j = 0; j < n; j++) fm[t][j] += s[j];
            }
        }
        bool alive = q.act != 0;
        if (!q.sustains) { if (q.natural < n) { std::fill(l + std::max<int64_t>(0, q.natural), l + n, 0.f); alive = false; } q.natural -= n; }   // hard stop as in the web version
        std::copy(l, l + n, r); q.xf.advance(n); q.age += n;
        return alive;
    }
};
}
std::unique_ptr<Instrument> make_fm(const ModuleDef& d) { return std::make_unique<Fm>(d); }
}
