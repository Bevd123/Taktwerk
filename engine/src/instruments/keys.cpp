// Keys: modelled piano, electric pianos, clavinet and harpsichord. Port of js/audio/instruments/keys.js.
// The web version renders a buffer per key zone and plays it resampled. Here each voice computes exactly that buffer on the fly
// (into a small ring that it reads resampled), so nothing has to be cached or allocated on the audio thread.
#include "ramp.h"
#include <array>
#include <memory>
namespace tk {
namespace {
constexpr int kModels = 7, kZones = 29, kMaxP = 56, kLane = 8, kGen = 64;
constexpr double PI = 3.141592653589793;
struct Partial { double r, a, t60, sl, sf; };
/** partial k of model m at key: ratio, amplitude, T60 fast, share of slow stage, slow factor */
bool partial(int m, int k, int key, Partial& p) {
    const double o = (key - 60) / 12.0, T = 7 * std::pow(2, -o * .75), B = 2.6e-4 * std::pow(2, o * 1.1) * (m == 1 ? 2 : 1), inh = k * std::sqrt(1 + B * k * k), up = std::max(0.0, o);
    switch (m) {
        case 0: p = { inh, std::pow(k, -1.05 - .3 * up) * (.12 + std::abs(std::sin(PI * k / 7.6))) * (k == 1 && o < -1 ? .6 : 1), T * .75 / (1 + .16 * k), .28, 2.6 }; return true;
        case 1: p = { inh, std::pow(k, -.92 - .25 * up) * (.15 + std::abs(std::sin(PI * k / 6.3))) * (k % 3 == 2 ? 1.25 : 1), T * .5 / (1 + .15 * k), .2, 2.4 }; return true;
        case 2: p = { inh, std::pow(k, -2.3) * (k == 1 ? 1 : 1.2), T * .5 / (1 + .3 * k), .3, 2.2 }; return true;
        case 3: {
            const Partial t[6] = { { 1, 1, T * .8, .4, 1.8 }, { 2, .3, T * .4, .1, 2 }, { 3, .1, T * .25, 0, 1 }, { 4, .06, T * .18, 0, 1 }, { 6.27, .2, .5, 0, 1 }, { 17.55, .1, .12, 0, 1 } };
            if (k > 6) return false; p = t[k - 1]; return true;
        }
        case 4: p = { k * (1 + 2e-5 * k * k), std::pow(k, -1.15) * (k & 1 ? 1 : .6), T * .38 / (1 + .12 * k), .15, 2 }; return k <= 14;
        case 5: p = { inh, std::pow(k, -.62) * std::abs(std::sin(PI * k * .09)) * (.4 + std::abs(std::cos(PI * k * .21))), T * .32 / (1 + .09 * k), .1, 2 }; return true;
        default: p = { k * (1 + 4e-5 * k * k), std::pow(k, -.55) * std::abs(std::sin(PI * k * .13)), T * .42 / (1 + .07 * k), .15, 2 }; return true;
    }
}
int zoneKey(float key) { return clampv((int)std::floor(key / 3 + .5f) * 3, 21, 105); }

/** generator of one zone buffer, sample by sample; rotation is stored as cos-1 to keep float precision at low pitches */
struct Tone {
    float x[kMaxP], y[kMaxP], dc[kMaxP], s[kMaxP], e1[kMaxP], e2[kMaxP], m1[kMaxP], m2[kMaxP], cl[kMaxP], sn[kMaxP];
    int end[kMaxP]; int count = 0, n = 0, pos = 0, hitN = 0, fi = 1, fo = 1; Rng rnd { 1u }; float g = 1;
    double lp = 0, hp = 0, co = 0, hit = 0, hk = 0, he = 1;
    void start(double sr, int m, int key) {
        static constexpr double LEN[kModels] = { 7, 4.5, 4, 6, 3.5, 2.4, 3.2 }, HIT[kModels] = { .5, .6, .5, .1, .12, .35, .4 }, HD[kModels] = { .007, .006, .014, .003, .003, .0025, .002 }, HF[kModels] = { 900, 1300, 320, 2500, 1800, 3000, 5200 }, FI[kModels] = { .0012, .001, .004, .0012, .001, .0005, .0004 };
        static constexpr int MAXK[kModels] = { 44, 40, 10, 6, 14, 48, 52 };
        const double f = 440 * std::pow(2, (key - 69) / 12.0), len = std::min(6.5, LEN[m] * std::pow(2, -(key - 60) / 24.0));
        n = (int)std::lround(sr * len); pos = 0; rnd = Rng((uint32_t)(key * 13 + m)); count = 0;
        const int K = std::min(MAXK[m], (int)std::floor(std::min(sr * .45, 15000.0) / f));
        for (int k = 1; k <= K; k++) {
            Partial p; if (!partial(m, k, key, p) || p.r * f > sr * .46 || p.a < 1e-4) continue;
            const double w = 2 * PI * f * p.r / sr, h = std::sin(w / 2), dphi = (rnd.next() - .5) * 1.4 * std::min(1.0, k / 3.0), ph = m < 2 ? rnd.next() * 6.28 : 0; const int c = count++;
            dc[c] = (float)(-2 * h * h); s[c] = (float)std::sin(w); x[c] = (float)std::sin(ph); y[c] = (float)std::cos(ph); cl[c] = (float)std::cos(dphi); sn[c] = (float)std::sin(dphi);
            e1[c] = (float)(p.a * (1 - p.sl)); e2[c] = (float)(p.a * p.sl); m1[c] = (float)std::exp(-6.9 / (p.t60 * sr)); m2[c] = (float)std::exp(-6.9 / (p.t60 * p.sf * sr));
            end[c] = std::min(n, (int)std::lround(sr * p.t60 * (p.sl > 0 ? std::min(p.sf, 1.6) : 1.1)));
        }
        for (int c = count; c % kLane; c++) { x[c] = y[c] = dc[c] = s[c] = e1[c] = e2[c] = m1[c] = m2[c] = cl[c] = sn[c] = 0; end[c] = 0; }
        hit = HIT[m] * 3; hk = std::exp(-1 / (sr * HD[m])); he = 1; co = 1 - std::exp(-2 * PI * HF[m] / sr); lp = hp = 0; hitN = (int)std::ceil(std::min((double)n, sr * .12));
        fi = (int)std::lround(sr * FI[m]); fo = (int)std::lround(sr * .15);
    }
    /** raw mix (no gain, no fades) of the next m <= kGen frames */
    void raw(float* L, float* R, int m) {
        float aL[kGen * kLane] = {}, aR[kGen * kLane] = {};
        for (int at = 0; at < m;) {
            int stop = pos + (m - at), used = 0;
            for (int c = 0; c < count; c++) { if (end[c] > pos) { stop = std::min(stop, end[c]); used = c + 1; } else e1[c] = e2[c] = 0; }
            const int len = stop - pos;
            for (int g0 = 0; g0 < used; g0 += kLane) {
                float X[kLane], Y[kLane], A[kLane], C[kLane];
                for (int j = 0; j < kLane; j++) { X[j] = x[g0 + j]; Y[j] = y[g0 + j]; A[j] = e1[g0 + j]; C[j] = e2[g0 + j]; }
                for (int i = at; i < at + len; i++) {
                    float* pl = aL + i * kLane; float* pr = aR + i * kLane;
                    for (int j = 0; j < kLane; j++) {
                        const float e = A[j] + C[j], q = X[j] * e; pl[j] += q; pr[j] += q * cl[g0 + j] + Y[j] * e * sn[g0 + j];
                        const float z = X[j] + (X[j] * dc[g0 + j] + Y[j] * s[g0 + j]); Y[j] += Y[j] * dc[g0 + j] - X[j] * s[g0 + j]; X[j] = z; A[j] *= m1[g0 + j]; C[j] *= m2[g0 + j];
                    }
                }
                for (int j = 0; j < kLane; j++) { x[g0 + j] = X[j]; y[g0 + j] = Y[j]; e1[g0 + j] = A[j]; e2[g0 + j] = C[j]; }
            }
            at += len; pos = stop;
        }
        for (int i = 0; i < m; i++) { float a = 0, b = 0; for (int j = 0; j < kLane; j++) { a += aL[i * kLane + j]; b += aR[i * kLane + j]; } L[i] = a; R[i] = b; }
        for (int i = 0, k = pos - m; i < m && k < hitN; i++, k++) {   // hammer and key noise
            lp += co * (rnd.next() * 2 - 1 - lp); hp += .02 * (lp - hp); const float q = (float)((lp - hp) * hit * he); he *= hk; L[i] += q; R[i] += q * .85f;
        }
    }
    /** finished buffer samples (normalised and faded) */
    void next(float* L, float* R, int m) {
        const int first = pos; raw(L, R, m);
        if (first >= fi && first + m <= n - fo) { for (int i = 0; i < m; i++) { L[i] *= g; R[i] *= g; } return; }
        for (int i = 0; i < m; i++) { const int k = first + i; const float e = k >= n ? 0.f : g * (k < fi ? (float)k / fi : 1.f) * (k > n - fo ? (float)(n - k) / fo : 1.f); L[i] *= e; R[i] *= e; }
    }
};

class Keys final : public SynthBase {
    struct Voice { Tone t; Env env; Svf lp; double rp = 0, rp2 = 0; float f0 = 440, r = 1, vf = 1, honky = 0, rMul = 1, cut = 0; int64_t bufLeft = 0, envLeft = 0; bool released = false, moved = false; float tune = 0, tune0 = 0, tuneMul = 1, decay = 0, velT = 0, second = 0; };
    std::vector<Voice> o; std::vector<float> ring; int ringN = 0;   // per voice ringN frames left, then right
    const int iModel = p("model"), iTone = p("tone"), iVelT = p("velT"), iHard = p("hard"), iDecay = p("decay"), iWidth = p("width"), iR = p("r"), iTune = p("tune"), iHonky = p("honky"), iApan = p("apan");
    std::array<float, kModels * kZones> gain {}; double gainSr = 0;
    Smooth tone, apan; float pm[4] = { 1, 0, 0, 1 }, pd[4] = {}; int pk = 0;   // auto-pan matrix at the chunk start, step per frame, frames done
    Smooth width; float w0 = 1, wd = 0;   // stereo width at the chunk start and step per frame
    float fk = 1; static constexpr int64_t kEndless = INT64_MAX / 2;
    float widthTarget() const { const float w = par(iWidth); return w < .99f ? w : 1.f; }
public:
    explicit Keys(const ModuleDef& d) : SynthBase(d, .3f, 28), o(voices.size()) {}
    void prepared() override {
        fk = followCoef(sr);
        tone.time(.012, sr / kChunk); apan.time(.015, sr / kChunk); for (auto& x : o) x = {}; pm[0] = pm[3] = 1; pm[1] = pm[2] = 0; std::fill(pd, pd + 4, 0.f); pk = 0;
        width.time(.012, sr / kChunk); width.snap(widthTarget()); w0 = width.y; wd = 0;
        // the detuned second reader of "honky" falls behind by up to 1.3 % of the longest buffer (6.5 s)
        ringN = 1 << 14; while (ringN < .12 * sr + 4096) ringN <<= 1; ring.assign(voices.size() * 2 * (size_t)ringN, 0.f);
        if (gainSr == sr) return; gainSr = sr;
        // the web version normalises each buffer to its peak; the peak always falls into the attack
        auto t = std::make_unique<Tone>(); float L[kGen], R[kGen];
        for (int m = 0; m < kModels; m++) for (int z = 0; z < kZones; z++) {
            t->start(sr, m, 21 + 3 * z); float top = 1e-6f;
            for (int at = 0, len = std::min(t->n, (int)(.2 * sr)); at < len; at += kGen) { t->raw(L, R, kGen); for (int i = 0; i < kGen; i++) top = std::max({ top, std::abs(L[i]), std::abs(R[i]) }); }
            gain[(size_t)(m * kZones + z)] = .8f / top;
        }
    }
    void setParam(int i, float x, bool now) override {
        SynthBase::setParam(i, x, now);
        if (i == iTone) now ? tone.snap(x) : tone.set(x); else if (i == iApan) now ? apan.snap(x) : apan.set(x);
        else if (i == iWidth) { if (now) { width.snap(widthTarget()); w0 = width.y; wd = 0; } else width.set(widthTarget()); }
        else if (i == iR) for (auto& q : o) q.env.kr = relCoef(x * q.rMul);
    }
    float relCoef(float r) const { return (float)std::exp(-1 / (std::max((double)r, .004) / 5 * sr)); }   // as Env::start
    bool ownEnvelope(float& longest) override { longest = std::max(.01f, par(iR) * 2); return true; }
    void startVoice(int i, bool legato) override {
        auto& q = o[(size_t)i]; const auto& x = voices[(size_t)i];
        if (legato) { q.env.resume(1); q.released = false; return; }
        const float key = x.key + par(iTune), dc = par(iDecay), hard = 1 - par(iHard); const int m = clampv((int)par(iModel), 0, kModels - 1), z = zoneKey(key);
        q = {}; q.t.start(sr, m, z); q.t.g = gain[(size_t)(m * kZones + (z - 21) / 3)];
        q.f0 = std::exp2(x.lfTo); q.r = std::exp2((key - z) / 12); q.vf = std::exp2((x.vel - .8f) * 6 * par(iVelT)); q.honky = par(iHonky); q.tune = q.tune0 = par(iTune); q.decay = dc; q.velT = par(iVelT); q.second = q.honky > 0 ? 1.f : 0.f; q.rMul = key > 88 ? 2.f : 1.f; q.rp2 = .0004 * sr;
        const float a = .001f + hard * hard * .05f, d = dc > .98f ? .01f : std::max(.12f, 6 * std::exp2(-(key - 60) / 30) * dc * dc), s = dc > .98f ? 1.f : 0.f;
        q.env.start(std::max(a, .0015f), d, s, par(iR) * q.rMul, sr);
        q.bufLeft = (int64_t)(std::max(q.t.n / sr / q.r, .01) * sr); q.envLeft = s == 0 ? (int64_t)(std::max((double)(a + d * 2.2f), .01) * sr) : kEndless;   // the note ends with whichever runs out first
        q.cut = -1; q.lp.reset();
    }
    void releaseVoice(int i) override { auto& q = o[(size_t)i]; q.env.release(); q.released = true; const auto least = (int64_t)(.012 * sr); q.bufLeft = std::max(q.bufLeft, least); q.envLeft = std::max(q.envLeft, least); }
    /** tune, decay, touch and the detuned second string also act on sounding notes */
    void follows(Voice& q, float vel) {
        const float before = q.tuneMul;
        if (follow(q.tune, par(iTune), fk)) {
            q.tuneMul = std::exp2((q.tune - q.tune0) / 12);
            q.bufLeft = q.released ? q.bufLeft : (int64_t)((q.t.n - q.rp) / (q.r * q.tuneMul));
            if (q.released) q.bufLeft = (int64_t)((double)q.bufLeft * before / q.tuneMul);
        }
        const float was = q.decay;
        if (follow(q.decay, par(iDecay), fk)) {
            const float key = (float)(69 + 12 * std::log2(q.f0 / 440)) + q.tune0, dc = q.decay;
            const float d = dc > .98f ? .01f : std::max(.12f, 6 * std::exp2(-(key - 60) / 30) * dc * dc);
            q.env.rates(d, par(iR) * q.rMul, sr); q.moved = true;
            if (dc > .98f) q.envLeft = kEndless;
            else if (was > .98f || q.envLeft >= kEndless) q.envLeft = (int64_t)(d * 2.2f * sr);
            else if (!q.released) q.envLeft = (int64_t)((double)q.envLeft * ((double)dc * dc) / std::max(1e-6, (double)was * was));
        }
        if (q.moved && !q.released) q.env.sustain(q.decay > .98f ? 1.f : 0.f, kChunk);
        if (follow(q.velT, par(iVelT), fk)) { q.vf = std::exp2((vel - .8f) * 6 * q.velT); q.cut = -1; }
        const float h = par(iHonky);
        if (q.second == 0 && h > 0) q.rp2 = q.rp;
        follow(q.second, h > 0 ? 1.f : 0.f, fk); follow(q.honky, h, fk);
    }
    bool renderVoice(int i, const VoiceBlock& b, float* l, float* r) override {
        auto& q = o[(size_t)i]; const int n = b.n;
        float* bl = &ring[(size_t)i * 2 * (size_t)ringN]; float* br = bl + ringN; const int mask = ringN - 1;
                const double rate = std::min(64.f, q.r * q.tuneMul * b.freq / q.f0);   // glide and pitch bend both change the playback rate
        const bool two = q.second > 0; const double r1 = two ? rate * cents(-q.honky * 9) : rate, r2 = rate * cents(q.honky * 14);
        const double far = std::max(q.rp + r1 * n, two ? q.rp2 + r2 * n : 0) + 2;
        while (q.t.pos < q.t.n && q.t.pos < far) {
            float gl[kGen], gr[kGen]; const int at = q.t.pos, m = std::min(kGen, q.t.n - at); q.t.next(gl, gr, m);
            for (int k = 0; k < m; k++) { bl[(at + k) & mask] = gl[k]; br[(at + k) & mask] = gr[k]; }
        }
        auto read = [&](double& rp, double step, float g, bool add) {
            for (int k = 0; k < n; k++) {
                float a = 0, c = 0; const int j = (int)rp;
                if (j < q.t.n) { const float fr = (float)(rp - j); const int j0 = j & mask, j1 = (j + 1) & mask; const bool last = j + 1 >= q.t.n; a = bl[j0] + fr * ((last ? 0 : bl[j1]) - bl[j0]); c = br[j0] + fr * ((last ? 0 : br[j1]) - br[j0]); }
                l[k] = add ? l[k] + g * a : g * a; r[k] = add ? r[k] + g * c : g * c; rp += step;
            }
        };
        if (!two) read(q.rp, r1, 1.f, false);
        else if (q.second == 1) { read(q.rp, r1, .75f, false); read(q.rp2, r2, .65f, true); }   // the settled mix, with the same rounding as ever
        else { read(q.rp, r1, 1 - .25f * q.second, false); read(q.rp2, r2, .65f * q.second, true); }
        if (w0 < 1 || wd != 0) for (int k = 0; k < n; k++) { const float w = w0 + wd * (float)(pk + k + 1), m = (l[k] + r[k]) * .5f * (1 - w); l[k] = l[k] * w + m; r[k] = r[k] * w + m; }
        if (tone.y != q.cut) { q.cut = tone.y; q.lp.set(Svf::LP, std::min(20000.f, (500 * std::exp2(q.cut * 5.2f) + q.f0 * (.5f + q.cut)) * q.vf), -2.5f, 0, sr); }
        q.lp.process(l, r, n);
        const int stop = (int)std::clamp<int64_t>(std::min(q.bufLeft, q.envLeft), 0, n); q.bufLeft -= n; q.envLeft -= n; bool alive = stop == n;
        for (int k = 0; k < n; k++) {
            const float e = q.env.next(); if (q.released && e < 5.5e-4f) alive = false;   // e^-7.5: where the web version stops the source
            const float g = k < stop && !(q.released && e < 5.5e-4f) ? e : 0.f; l[k] *= g; r[k] *= g;
        }
        if (q.env.st == Env::Hold && q.env.y < 1e-8f) q.env.y = 0;
        return alive;
    }
    void control() override {   // auto-pan: ramp over the coming chunk
        for (size_t i = 0; i < voices.size(); i++) if (voices[i].used) follows(o[i], voices[i].vel);
        tone.skip(1); apan.skip(1);
        w0 += wd * pk; width.skip(1); if (std::abs(width.t - width.y) < 1e-5f) width.y = width.t;
        if (pk == 0) w0 = width.y; wd = (width.y - w0) / kChunk;
        for (int j = 0; j < 4; j++) pm[j] += pd[j] * pk;
        const float pan = clampv(lfoVal * apan.y, -1.f, 1.f), a = (pan <= 0 ? pan + 1 : pan) * kPi / 2, c = std::cos(a), s = std::sin(a);
        const float to[4] = { pan <= 0 ? 1 : c, pan <= 0 ? c : 0, pan <= 0 ? 0 : s, pan <= 0 ? s : 1 };
        for (int j = 0; j < 4; j++) pd[j] = (to[j] - pm[j]) / kChunk;
        pk = 0;
    }
    void post(float* l, float* r, int n) override {
        for (int k = 0; k < n; k++) { const float x = l[k], y = r[k], t = (float)++pk; l[k] = x * (pm[0] + pd[0] * t) + y * (pm[1] + pd[1] * t); r[k] = x * (pm[2] + pd[2] * t) + y * (pm[3] + pd[3] * t); }
    }
};
}
std::unique_ptr<Instrument> make_keys(const ModuleDef& d) { return std::make_unique<Keys>(d); }
}
