// Realtime stretcher: phase vocoder (4096/512 at 44.1/48 kHz, identity phase locking) for the sustained sound, plain resampled source spliced over the attacks.
// Above 64 kHz the analysis runs at half (quarter) the output rate and the synthesis returns to the full rate by taking two (four) shifted inverses,
// so window length, resolution and load are those of 44.1/48 kHz.
// Both read the source at the position of the output time, so there is no latency. A frame is computed in small steps before it is needed.
#include "tk/rtstretch.h"
#include "tk/dsp.h"

namespace tk {
namespace {
constexpr int N = 4096, H = 512, kBins = N / 2 + 1, kRing = 8192, kMask = kRing - 1;   // N, H: internal frames (output rate / D)
constexpr int kMaxD = 4;
constexpr int kStartFrames = 8, kStartGap = 128;            // the first frames after a (re)start are computed eight times as fast
constexpr int kDirect = 1024, kJoin = 512;                              // a start plays the source directly, then fades into the vocoder
constexpr int kLead = 5 * H, kTick = 64, kBlock = 128;                  // frame start to frame centre; onset detector block (source frames)
constexpr int kTaps = 24, kPhases = 256, kCuts = 33;
constexpr float kNorm = 1.f / 3.f;                                      // sum of hann^2 over the eight overlapping frames is 3
constexpr double kPiD = 3.14159265358979323846;

/** radix-2 FFT on split arrays without reordering: forward ends in bit-reversed order, the unscaled inverse starts from it (tk::Fft is ten times slower) */
struct SplitFft {
    std::vector<float> wr, wi; std::vector<int> rev;                    // twiddles of the stage with half size h start at h
    SplitFft() : wr(N), wi(N), rev(N) {
        for (int h = 1; h < N; h <<= 1) for (int k = 0; k < h; k++) { const double a = -kPiD * k / h; wr[(size_t)(h + k)] = (float)std::cos(a); wi[(size_t)(h + k)] = (float)std::sin(a); }
        for (int i = 1; i < N; i++) rev[(size_t)i] = (rev[(size_t)(i >> 1)] >> 1) | (i & 1 ? N >> 1 : 0);
    }
    static void fwd(float* __restrict ar, float* __restrict ai, float* __restrict br, float* __restrict bi, const float* __restrict cr, const float* __restrict ci, int h) {
        for (int k = 0; k < h; k++) { const float dr = ar[k] - br[k], di = ai[k] - bi[k]; ar[k] += br[k]; ai[k] += bi[k]; br[k] = dr * cr[k] - di * ci[k]; bi[k] = dr * ci[k] + di * cr[k]; }
    }
    static void inv(float* __restrict ar, float* __restrict ai, float* __restrict br, float* __restrict bi, const float* __restrict cr, const float* __restrict ci, int h) {
        for (int k = 0; k < h; k++) { const float tr = br[k] * cr[k] + bi[k] * ci[k], ti = bi[k] * cr[k] - br[k] * ci[k]; br[k] = ar[k] - tr; bi[k] = ai[k] - ti; ar[k] += tr; ai[k] += ti; }
    }
    // the last two stages need no multiplications and do not vectorise as loops: one four point kernel
    void forward(float* __restrict re, float* __restrict im) const {
        for (int h = N / 2; h >= 8; h >>= 1) for (int i = 0; i < N; i += 2 * h) fwd(re + i, im + i, re + i + h, im + i + h, wr.data() + h, wi.data() + h, h);
        for (int i = 0; i < N; i += 8) fwd(re + i, im + i, re + i + 4, im + i + 4, wr.data() + 4, wi.data() + 4, 4);   // a fixed count vectorises
        for (int i = 0; i < N; i += 4) {
            float* r = re + i; float* m = im + i;
            const float ar = r[0] + r[2], ai = m[0] + m[2], br = r[1] + r[3], bi = m[1] + m[3], cr = r[0] - r[2], ci = m[0] - m[2], dr = m[1] - m[3], di = r[3] - r[1];
            r[0] = ar + br; m[0] = ai + bi; r[1] = ar - br; m[1] = ai - bi; r[2] = cr + dr; m[2] = ci + di; r[3] = cr - dr; m[3] = ci - di;
        }
    }
    void inverse(float* __restrict re, float* __restrict im) const {
        for (int i = 0; i < N; i += 4) {
            float* r = re + i; float* m = im + i;
            const float ar = r[0] + r[1], ai = m[0] + m[1], br = r[0] - r[1], bi = m[0] - m[1], cr = r[2] + r[3], ci = m[2] + m[3], dr = m[3] - m[2], di = r[2] - r[3];
            r[0] = ar + cr; m[0] = ai + ci; r[2] = ar - cr; m[2] = ai - ci; r[1] = br + dr; m[1] = bi + di; r[3] = br - dr; m[3] = bi - di;
        }
        for (int i = 0; i < N; i += 8) inv(re + i, im + i, re + i + 4, im + i + 4, wr.data() + 4, wi.data() + 4, 4);
        for (int h = 8; h < N; h <<= 1) for (int i = 0; i < N; i += 2 * h) inv(re + i, im + i, re + i + h, im + i + h, wr.data() + h, wi.data() + h, h);
    }
};

/** tables shared by all voices */
struct Tables {
    SplitFft fft; std::vector<float> win, sinc; double cut[kCuts];
    Tables() : win(N), sinc((size_t)kCuts * (kPhases + 1) * kTaps) {
        for (int i = 0; i < N; i++) win[(size_t)i] = (float)(.5 - .5 * std::cos(2 * kPiD * i / N));
        for (int c = 0; c < kCuts; c++) {
            cut[c] = c ? .94 * std::exp2(-c / 8.0) : 1.0;
            for (int p = 0; p <= kPhases; p++) {
                float* row = &sinc[(size_t)((c * (kPhases + 1) + p) * kTaps)]; double v[kTaps], sum = 0;
                for (int k = 0; k < kTaps; k++) {
                    const double x = k - kTaps / 2 + 1 - (double)p / kPhases, half = kTaps / 2.0, w = std::abs(x) >= half ? 0 : .42 + .5 * std::cos(kPiD * x / half) + .08 * std::cos(2 * kPiD * x / half);
                    v[k] = (x == 0 ? 1 : std::sin(kPiD * x * cut[c]) / (kPiD * x * cut[c])) * w; sum += v[k];
                }
                for (int k = 0; k < kTaps; k++) row[k] = (float)(v[k] / sum);
            }
        }
    }
};
const Tables& tables() { static const Tables t; return t; }

struct Splice { bool on = false, full = false; double T = 0, line = 0; int64_t a = 0, b = 0, end = 0; int fadeIn = 1; Svf hp; };
}

struct RtStretch::Impl {
    double sr = 44100, ratio = 1;                                       // output rate; source frames per output frame at speed 1
    int D = 1, block = kBlock; float rise = 2e-4f;                      // output frames per internal frame; onset detector block and floor at the source rate
    std::vector<float> winOut, twr, twi, zr, zi; int mask = kMask;
    const Sample* s = nullptr; const float* src[2] = {}; int len = 0;
    double p = 0, dp = 1, ps = 1, cutSt = 1; int tail = 0, cut = 0;                                       // source position, its step and the pitch step per output frame
    int64_t n = 0, n0 = 0, frameAt = 0;                                 // output frames since reset; vocoder start; start of the frame being computed
    bool fresh = true, pv = false; float plain = 0, mix = 0;            // plain = share of the straight resampling (speed == pitch)
    double line = 0;                                                    // source position of the direct sound after a start
    int m = -1, step = 0; double fc = 0, fps = 1; int resetFrom = kBins; bool havePrev = false;
    std::vector<float> grid[2]; double gridStep = 0; int64_t gridLo = 0, gridHi = 0, gridAt = 0;
    std::vector<float> raw[2], re[2], im[2], yr[2], yi[2], pw, ring[2]; std::vector<int> peaks;
    static constexpr int kSplices = 4; Splice sp[kSplices]; int newest = 0; double lastOnset = -1e18;
    // onset detector: pure functions of the source, cached
    static constexpr int kCache = 1024; int eTag[kCache], rTag[kCache], qTag[kCache]; float q[kCache], e[kCache]; bool up[kCache];
    float gate = 1, gateStep = 0;                                       // holds the vocoder under the source's own envelope

    void forget() { for (int& t : eTag) t = -1000000; for (int& t : rTag) t = -1000000; for (int& t : qTag) t = -1000000; }

    // ---- reading the source ----
    static int cutFor(double st) { return st <= 1.0001 ? 0 : (std::min)((int)std::ceil(8 * std::log2(st) - 1e-9), kCuts - 1); }
    int cutOf(double st) { if (st != cutSt) { cutSt = st; cut = cutFor(st); } return cut; }      // for the per sample reads
    void read(double x, int cut, float& l, float& r) const {
        const double fl = std::floor(x); if (!(fl > -kTaps && fl < len + kTaps)) { l = r = 0; return; }
        if (cut == 0 && x == fl && fl >= 0 && fl < len) { l = src[0][(int)fl]; r = src[1][(int)fl]; return; }
        const int k = (int)fl; const double ph = (x - fl) * kPhases; const int q = (int)ph; const float f = (float)(ph - q);
        const float* a = &tables().sinc[(size_t)((cut * (kPhases + 1) + q) * kTaps)]; const float* b = a + kTaps; const int from = k - kTaps / 2 + 1;
        float sl = 0, sq = 0;
        if (from >= 0 && from + kTaps <= len) {                        // eight lanes, so it vectorises without fast-math
            float x0[8] = {}, x1[8] = {}; const float* s0 = src[0] + from; const float* s1 = src[1] + from;
            for (int j = 0; j < kTaps; j += 8) for (int q = 0; q < 8; q++) { const float c = a[j + q] + f * (b[j + q] - a[j + q]); x0[q] += c * s0[j + q]; x1[q] += c * s1[j + q]; }
            for (int q = 0; q < 8; q++) { sl += x0[q]; sq += x1[q]; }
        } else for (int j = 0; j < kTaps; j++) { const int i = from + j; if (i < 0 || i >= len) continue; const float c = a[j] + f * (b[j] - a[j]); sl += c * src[0][i]; sq += c * src[1][i]; }
        l = sl; r = sq;
    }
    /** count unwindowed frames of the source from position first on, st source frames apart */
    void gather(float* a, float* b, double first, int count, double st) const {
        if (std::abs(st - 1) < 1e-9) {
            const double from = std::floor(first + .5);
            if (!(from > -count && from < len)) { std::fill(a, a + count, 0.f); std::fill(b, b + count, 0.f); return; }
            const int o = (int)from, i0 = (std::max)(0, -o), i1 = (std::max)(i0, (std::min)(count, len - o));
            std::fill(a, a + i0, 0.f); std::fill(b, b + i0, 0.f); std::fill(a + i1, a + count, 0.f); std::fill(b + i1, b + count, 0.f);
            std::copy(src[0] + o + i0, src[0] + o + i1, a + i0); std::copy(src[1] + o + i0, src[1] + o + i1, b + i0);
        } else {
            const int cut = cutFor(st);
            for (int i = 0; i < count; i++) read(first + i * st, cut, a[i], b[i]);
        }
    }
    /** the same for a resampled frame that starts on the grid k * st: frames overlap, so only what is new gets resampled */
    void gridGather(float* a, float* b, int64_t k, int count, double st) {
        if (st != gridStep || k < gridLo - kRing || k > gridHi + kRing) { gridStep = st; gridLo = gridHi = k; }
        const int cut = cutFor(st);
        auto fill = [&](int64_t from, int64_t to) { for (int64_t j = from; j < to; j++) read((double)j * st, cut, grid[0][(size_t)(j & kMask)], grid[1][(size_t)(j & kMask)]); };
        if (k + count > gridHi) { fill(gridHi, k + count); gridHi = k + count; gridLo = (std::max<int64_t>)(gridLo, gridHi - kRing); }
        if (k < gridLo) { fill(k, gridLo); gridLo = k; gridHi = (std::min<int64_t>)(gridHi, gridLo + kRing); }
        for (int i = 0; i < count; i++) { const size_t at = (size_t)((k + i) & kMask); a[i] = grid[0][at]; b[i] = grid[1][at]; }
    }
    /** count frames of the current analysis, from offset frames after the start of the previous one */
    void analyse(float* a, float* b, int offset, int count) {
        const double st = fps * D;
        if (std::abs(st - 1) < 1e-9) gather(a, b, fc - (N / 2 + H) + offset, count, st);
        else gridGather(a, b, gridAt - H + offset, count, st);
    }

    // ---- onsets ----
    float energy(int b) {
        const int slot = b & (kCache - 1); if (eTag[slot] == b) return e[slot];
        float sum = 0; const int from = b * block;
        for (int i = (std::max)(1, from); i < (std::min)(len, from + block); i++) { const float d = src[0][i] + src[1][i] - src[0][i - 1] - src[1][i - 1]; sum += d * d; }
        eTag[slot] = b; return e[slot] = sum;
    }
    float power(int b) {
        const int slot = b & (kCache - 1); if (qTag[slot] == b) return q[slot];
        float sum = 0; const int from = b * block;
        for (int i = (std::max)(0, from); i < (std::min)(len, from + block); i++) sum += src[0][i] * src[0][i] + src[1][i] * src[1][i];
        qTag[slot] = b; return q[slot] = sum / (float)block;
    }
    /** The vocoder spreads a hit over its window, into pauses the source does not fill. Every few ms: where the vocoder is more than 3 dB above the
     *  loudest the source gets within 15 ms of this place, turn it down to that. Sustained material never gets there. */
    void steerGate() {
        const int count = kTick * 2 * D;                                // no new frame starts to sound inside such a stretch
        float want = 1;
        if (follows()) {
            const double reach = .015 * ratio * sr; const int b0 = (int)clampv((p - reach) / block, -2.0, (double)(len / block + 2)), b1 = (int)clampv((p + count * dp + reach) / block, -2.0, (double)(len / block + 2));
            float ref = 0; for (int b = (std::max)(0, b0); b <= b1; b++) ref = (std::max)(ref, power(b));
            float out = 0; for (int i = 0; i < count; i++) { const size_t at = (size_t)((n + i) & mask); out += ring[0][at] * ring[0][at] + ring[1][at] * ring[1][at]; }
            out /= (float)count; ref = 2 * ref + 1e-12f;
            if (out > ref) want = std::sqrt(ref / out);
        }
        gateStep = (want - gate) / (float)(count / 2);                  // reached after half the stretch
    }
    bool rises(int b) {
        if (b < 1 || b * block >= len) return false;
        const int slot = b & (kCache - 1); if (rTag[slot] != b) { rTag[slot] = b; up[slot] = judge(b); }
        return up[slot];
    }
    bool judge(int b) {
        const float v = energy(b); if (v <= rise) return false;
        float ref = 0; const int k = (std::min)(12, b); for (int j = 1; j <= k; j++) ref += energy(b - j);
        return v > 3 * ref / (float)k;
    }
    bool isOnset(int b) { if (!rises(b)) return false; for (int j = 1; j < 16; j++) if (rises(b - j)) return false; return true; }
    /** first onset position in (from, to], or -1 */
    double findOnset(double from, double to) {
        if (!(to > from) || to < 0 || from >= len) return -1;
        const int b0 = (int)(std::max)(0.0, from / block - 1), b1 = (int)(std::min)((double)(len / block), to / block + 2);
        for (int b = b0; b <= b1; b++) {
            if (!isOnset(b)) continue;
            int top = b; for (int j = 1; j <= 8; j++) if (energy(b + j) > energy(top)) top = b + j;
            tail = energy(top) > 2 * energy(b) ? (top - b) * block : 0;  // a soft rise may lead into the real hit: it stays direct as well
            const int a = (b - 1) * block, z = (std::min)(len, a + 3 * block); float mx = 0;
            auto diff = [&](int i) { return i < 1 ? 0.f : std::abs(src[0][i] + src[1][i] - src[0][i - 1] - src[1][i - 1]); };
            for (int i = (std::max)(0, a); i < z; i++) mx = (std::max)(mx, diff(i));
            int at = (std::max)(0, a); while (at < z - 1 && !(diff(at) > .25f * mx)) at++;
            if (at > from && at <= to) return at;
        }
        return -1;
    }
    /** a hit out of (near) silence: there any smear before it is audible */
    bool isolated(double onset) const {
        const double r = ratio * sr; const int o = (int)onset;
        auto mean = [&](int a, int b) { a = (std::max)(a, 0); b = (std::min)(b, len); double sum = 0; for (int i = a; i < b; i++) sum += (double)src[0][i] * src[0][i] + (double)src[1][i] * src[1][i]; return b > a ? sum / (b - a) : 0.0; };
        return mean(o, o + (int)(.02 * r)) > 8 * mean(o - (int)(.04 * r), o - (int)(.003 * r)) + 1e-7;
    }
    bool follows() const { return dp > .3 * ps; }                       // moving forward fast enough for an attack to be an attack

    // ---- vocoder ----
    int steps() const { return 6 + 2 * D; }
    int64_t frameStart(int frame) const { const int k = frame + 1; return n0 + D * (k < kStartFrames ? k * kStartGap : (frame - 5) * H); }
    int frameSpacing(int frame) const { return D * (frame + 1 < kStartFrames ? kStartGap : H) / steps(); }
    void startPv() {
        pv = true; gate = 1; gateStep = 0; n0 = n; line = p; m = -1; step = 0; havePrev = false; frameAt = frameStart(-1);
        for (auto& c : ring) std::fill(c.begin(), c.end(), 0.f);
    }
    void stepFrame() {
        const Tables& t = tables();
        switch (step) {
            case 0: {
                const int64_t centre = n0 + (int64_t)m * H * D; const double ahead = (double)(centre - n);
                fps = ps; resetFrom = kBins;
                if (m <= 2) { fc = line + ahead * ps; resetFrom = 0; }  // on the direct sound, so the fade into the vocoder is coherent
                else {
                    fc = p + ahead * dp;
                    if (follows()) {
                        const double o = findOnset(fc - H * D * dp, fc);
                        if (o >= 0) { resetFrom = isolated(o) ? 0 : (int)(200 * N * D / sr); fc = o + (fc - o) * ps / dp; }
                    }
                }
                if (!havePrev) resetFrom = 0;
                double st = fps * D;                                    // source frames per internal frame
                // While the pitch glides, the frames keep their step until it is 1.5 cents off, so that the resampled cache stays valid;
                // the new step lies 1.4 cents ahead in the direction of the glide, which halves the number of refills.
                if (std::abs(st - 1) >= 1e-9) {
                    const double off = st - gridStep;
                    if (std::abs(off) < 8.6e-4 * gridStep) st = gridStep; else if (std::abs(off) < 3e-3 * gridStep) st *= off > 0 ? 1.0008 : 1 / 1.0008;
                    fps = st / D;
                }
                if (std::abs(st - 1) >= 1e-9) { gridAt = (int64_t)std::floor(fc / st - N / 2 + .5); fc = (double)(gridAt + N / 2) * st; }
                analyse(raw[0].data(), raw[1].data(), H, N / 2); break;
            }
            case 1: analyse(raw[0].data() + N / 2, raw[1].data() + N / 2, H + N / 2, N / 2); break;
            case 2: {                                                   // the frame one hop earlier, for the true frequency of every bin
                analyse(re[1].data(), im[1].data(), 0, H);
                std::copy(raw[0].begin(), raw[0].end() - H, re[1].begin() + H); std::copy(raw[1].begin(), raw[1].end() - H, im[1].begin() + H);
                const float* w = t.win.data();
                for (int i = 0; i < N; i++) { re[0][(size_t)i] = raw[0][(size_t)i] * w[i]; im[0][(size_t)i] = raw[1][(size_t)i] * w[i]; re[1][(size_t)i] *= w[i]; im[1][(size_t)i] *= w[i]; }
                break;
            }
            case 3: t.fft.forward(re[0].data(), im[0].data()); break;
            case 4: t.fft.forward(re[1].data(), im[1].data()); break;
            case 5: rotate(); break;
            default: {
                const int phase = (step - 6) / 2;
                if (!(step & 1)) {                                      // inverse of the spectrum, shifted by phase / D of an internal frame
                    if (D == 1) { t.fft.inverse(zr.data(), zi.data()); break; }
                    const float* cr = twr.data() + (size_t)phase * N; const float* ci = twi.data() + (size_t)phase * N;
                    for (int i = 0; i < N; i++) { re[0][(size_t)i] = zr[(size_t)i] * cr[i] - zi[(size_t)i] * ci[i]; im[0][(size_t)i] = zr[(size_t)i] * ci[i] + zi[(size_t)i] * cr[i]; }
                    t.fft.inverse(re[0].data(), im[0].data()); break;
                }
                const float* l = D == 1 ? zr.data() : re[0].data(); const float* r = D == 1 ? zi.data() : im[0].data();
                const int64_t first = n0 + (int64_t)(m * H - N / 2) * D + phase; const float g = kNorm / N;
                for (int i = (int)(std::max<int64_t>)(0, (n - first + D - 1) / D); i < N; i++) {
                    const size_t at = (size_t)((first + (int64_t)i * D) & mask); const float w = winOut[(size_t)(i * D + phase)] * g; ring[0][at] += l[i] * w; ring[1][at] += r[i] * w;
                }
            }
        }
        if (++step == steps()) { step = 0; m++; frameAt = frameStart(m); }
    }
    /** splits both spectra into left and right, turns every peak region by one common phase and packs the result for the inverse */
    void rotate() {
        const int* rv = tables().fft.rev.data();
        auto split = [&](int f, int k, float& lr, float& li, float& rr, float& ri) {
            const int a = rv[k], b = rv[(N - k) & (N - 1)]; const float ar = re[f][(size_t)a], ai = im[f][(size_t)a], br = re[f][(size_t)b], bi = im[f][(size_t)b];
            lr = .5f * (ar + br); li = .5f * (ai - bi); rr = .5f * (ai + bi); ri = .5f * (br - ar);
        };
        float *lr = yr[0].data() + kBins, *li = yi[0].data() + kBins, *rr = yr[1].data() + kBins, *ri = yi[1].data() + kBins;   // second half: the new analysis
        for (int k = 0; k < kBins; k++) { split(0, k, lr[k], li[k], rr[k], ri[k]); pw[(size_t)k] = lr[k] * lr[k] + li[k] * li[k] + rr[k] * rr[k] + ri[k] * ri[k]; }
        int np = 0;
        const int close = std::abs(dp) > 1.35 * ps ? 40 : 0;            // running fast, two low notes a few bins apart need a peak each
        for (int k = 2; k < kBins - 2; k++) { const float v = pw[(size_t)k]; if (v > pw[(size_t)k - 1] && v >= pw[(size_t)k + 1] && (k < close || (v > pw[(size_t)k - 2] && v >= pw[(size_t)k + 2]))) peaks[(size_t)np++] = k; }
        // rotations first: they need the previous output at the peaks, which the loop after it overwrites
        float* cr = pw.data() + kBins; float* ci = cr + kBins;
        for (int j = 0; j < np; j++) {
            const int k = peaks[(size_t)j]; float a, b, c, d; split(1, k, a, b, c, d);
            const bool left = lr[k] * lr[k] + li[k] * li[k] >= rr[k] * rr[k] + ri[k] * ri[k];
            const float xr = left ? a : c, xi = left ? b : d, or_ = yr[left ? 0 : 1][(size_t)k], oi = yi[left ? 0 : 1][(size_t)k];
            const float tr = or_ * xr + oi * xi, ti = oi * xr - or_ * xi, mag = std::sqrt(tr * tr + ti * ti);
            const bool ok = mag > 1e-12f; cr[j] = ok ? tr / mag : 1.f; ci[j] = ok ? ti / mag : 0.f;
        }
        int k = 0;
        for (int j = 0; j <= np; j++) {
            const int end = j + 1 < np ? (peaks[(size_t)j] + peaks[(size_t)j + 1]) / 2 + 1 : kBins;
            const float a = j < np ? cr[j] : 1.f, b = j < np ? ci[j] : 0.f;
            for (; k < end; k++) {
                const float u = k < resetFrom ? a : 1.f, v = k < resetFrom ? b : 0.f;
                yr[0][(size_t)k] = lr[k] * u - li[k] * v; yi[0][(size_t)k] = lr[k] * v + li[k] * u; yr[1][(size_t)k] = rr[k] * u - ri[k] * v; yi[1][(size_t)k] = rr[k] * v + ri[k] * u;
            }
        }
        for (int h = 1; h < N / 2; h++) {                               // Z = L + iR, conjugate symmetry for the upper half
            const size_t lo = (size_t)rv[h], hi = (size_t)rv[N - h], u = (size_t)h;
            zr[lo] = yr[0][u] - yi[1][u]; zi[lo] = yi[0][u] + yr[1][u]; zr[hi] = yr[0][u] + yi[1][u]; zi[hi] = yr[1][u] - yi[0][u];
        }
        const float top = D > 1 ? 0.f : 1.f;                            // the topmost bin has no defined shifted version
        zr[0] = yr[0][0]; zi[0] = yr[1][0]; zr[(size_t)rv[N / 2]] = top * yr[0][N / 2]; zi[(size_t)rv[N / 2]] = top * yr[1][N / 2];
        havePrev = true;
    }

    // ---- attacks ----
    void lookForOnset() {
        if (dp <= 0) lastOnset = -1e18;                                 // running backwards: the attacks come again
        if (!follows()) return;
        const double pre = .04 * sr, from = (std::max)(lastOnset, p - 1), to = p + (pre + kTick) * dp;
        const double o = findOnset(from, to); if (o < 0) return;
        const double shorten = (std::min)(1.0, ps / dp);                 // running fast, a long direct stretch would drift off
        const bool full = isolated(o); const double T = (double)n + (o - p) / dp, lead = full ? (pre - .02 * sr * clampv((std::log2(dp / ps) - .35) * 4, 0.0, 1.0)) * shorten : .003 * sr + 128 * D;
        if (T - lead > (double)n + kTick) return;                       // still too early
        lastOnset = o;
        const int free = (newest + 1) % kSplices; if (sp[free].on && n < sp[free].end) return;   // never cut one that still sounds
        newest = free; Splice& q = sp[newest]; q.on = true; q.full = full; q.T = T;
        q.a = (std::max)(n, (int64_t)std::floor(T - lead)); q.fadeIn = (full ? 256 : 128) * D;
        const double far = clampv((std::abs(std::log2(dp / ps)) - .35) * 4, 0.0, 1.0);   // far from normal speed a shorter direct stretch drifts less
        q.b = (int64_t)(T + (full ? .025 - .005 * far : .015) * sr * shorten + tail / dp); q.end = q.b + (int64_t)((full ? .02 : .015) * sr);
        q.line = o + ((double)q.a - T) * ps; if (std::abs(ps - 1) < 1e-9) q.line = std::floor(q.line + .5); q.hp.reset(); q.hp.set(Svf::HP, 200, -3.01f, 0, sr);
    }
    void splice(Splice& q, float& l, float& r) {
        if (!q.on || n < q.a) return;
        if (n >= q.end) { q.on = false; return; }
        float g = 1; if (n < q.a + q.fadeIn) g = (float)(n - q.a) / (float)q.fadeIn; else if (n > q.b) g = (float)(q.end - n) / (float)(q.end - q.b);
        g = g * g * (3 - 2 * g);                                        // no corner where the fade begins or ends: the two sounds may be far apart in phase
        float a, b; read(q.line, cutOf(ps), a, b); q.line += ps;
        a -= l; b -= r;
        if (!q.full) { a = q.hp.tick(a, 0); b = q.hp.tick(b, 1); }     // busy material: the lows stay continuous in the vocoder
        l += g * a; r += g * b;
    }

    void run(float* outL, float* outR, int count, bool wantPlain) {
        for (int i = 0; i < count; i++) {
            if (fresh) { fresh = false; if (wantPlain) plain = mix = 1; else startPv(); }
            if (!wantPlain && !pv) { startPv(); plain = mix = 0; }            // the direct sound of a start is exactly what played before
            if (pv) {
                while (n >= frameAt + (int64_t)step * frameSpacing(m)) stepFrame();
                if (n % kTick == 0) lookForOnset();
                const int64_t since = (n - n0) % (kTick * 2 * D); if (since == 0) steerGate(); else if (since == kTick * D) gateStep = 0;
            }
            float l = 0, r = 0;
            if (pv) {
                const size_t at = (size_t)(n & mask); gate += gateStep; l = ring[0][at] * gate; r = ring[1][at] * gate; ring[0][at] = ring[1][at] = 0;
                const int64_t since = n - n0;
                if (since < (kDirect + kJoin) * D) {
                    float a, b; read(line, cutOf(ps), a, b); line += ps;
                    const float w = since < kDirect * D ? 1.f : .5f + .5f * std::cos(kPi * (float)(since - kDirect * D) / (float)(kJoin * D));
                    l += w * (a - l); r += w * (b - r);
                }
                for (int k = 1; k <= kSplices; k++) splice(sp[(newest + k) % kSplices], l, r);   // oldest first
            }
            if (wantPlain) plain = (std::min)(1.f, plain + 1.f / (float)(kJoin * D)); else plain = (std::max)(0.f, plain - 1.f / (float)(kJoin * D));
            mix += (plain - mix) / 64.f;                               // rounds the corners of the fade when the state flips quickly
            if (!pv) mix = 1;
            if (mix > 0) { float a, b; read(p, cutOf(std::abs(dp)), a, b); l += mix * (a - l); r += mix * (b - r); }
            if (pv && mix > .9999f) { pv = false; for (Splice& q : sp) q.on = false; }
            outL[i] = l; outR[i] = r; p += dp; n++;
        }
    }
};

RtStretch::RtStretch() : i(std::make_unique<Impl>()) { i->forget(); }
RtStretch::~RtStretch() = default; RtStretch::RtStretch(RtStretch&&) noexcept = default; RtStretch& RtStretch::operator=(RtStretch&&) noexcept = default;

void RtStretch::prepare(double sampleRate) {
    tables(); Impl& s = *i; s.sr = sampleRate > 0 ? sampleRate : 44100;
    s.D = s.sr < 64000 ? 1 : s.sr < 128000 ? 2 : kMaxD; s.mask = kRing * s.D - 1;
    s.winOut.resize((size_t)(N * s.D)); for (int j = 0; j < N * s.D; j++) s.winOut[(size_t)j] = (float)(.5 - .5 * std::cos(2 * kPiD * j / (N * s.D)));
    s.twr.assign((size_t)(N * s.D), 0.f); s.twi.assign((size_t)(N * s.D), 0.f); s.zr.assign(N, 0.f); s.zi.assign(N, 0.f);
    const std::vector<int>& rv = tables().fft.rev;
    for (int ph = 0; ph < s.D; ph++) for (int q = 0; q < N; q++) {      // by signed frequency, stored in the fft's order
        const double a = 2 * kPiD * (q < N / 2 ? q : q - N) * ph / (double)(N * s.D); const size_t at = (size_t)(ph * N + rv[(size_t)q]);
        s.twr[at] = (float)std::cos(a); s.twi[at] = (float)std::sin(a);
    }
    for (int c = 0; c < 2; c++) { s.raw[c].assign(N, 0.f); s.grid[c].assign(kRing, 0.f); s.re[c].assign(N, 0.f); s.im[c].assign(N, 0.f); s.yr[c].assign(2 * kBins, 0.f); s.yi[c].assign(2 * kBins, 0.f); s.ring[c].assign((size_t)(kRing * s.D), 0.f); }
    s.pw.assign(3 * kBins, 0.f); s.peaks.assign(kBins, 0);
    reset(nullptr, 0);
}

void RtStretch::reset(const Sample* sample, double sourceSec) {
    Impl& s = *i; s.s = sample && sample->frames() > 0 ? sample : nullptr;
    s.len = s.s ? s.s->frames() : 0; s.src[0] = s.s ? s.s->left() : nullptr; s.src[1] = s.s ? s.s->right() : nullptr;
    s.ratio = s.s ? s.s->sampleRate / s.sr : 1;
    const double rate = s.s ? s.s->sampleRate : s.sr;
    s.block = kBlock * (rate < 64000 ? 1 : rate < 128000 ? 2 : 4); s.rise = (float)(2e-4 * 44100 / rate);
    s.p = (std::isfinite(sourceSec) ? sourceSec : 0) * (s.s ? s.s->sampleRate : s.sr);
    s.n = 0; s.fresh = true; s.pv = false; s.plain = s.mix = 0; s.lastOnset = -1e18; s.gridStep = 0; for (Splice& q : s.sp) q.on = false; s.forget();
}

void RtStretch::process(float* l, float* r, int n, double speed, double pitch) {
    Impl& s = *i;
    if (!std::isfinite(speed)) speed = 0;
    if (!std::isfinite(pitch)) pitch = 1;
    speed = clampv(speed, -32.0, 32.0);
    const bool plain = std::abs(speed - pitch) < 1e-9;
    s.dp = speed * s.ratio; s.ps = clampv(std::abs(pitch), 1.0 / 16, 16.0) * s.ratio;
    if (!s.s || s.ring[0].empty()) { std::fill(l, l + n, 0.f); std::fill(r, r + n, 0.f); s.p += s.dp * n; s.n += n; s.fresh = true; return; }
    s.run(l, r, n, plain);
}

double RtStretch::position() const { return i->p / (i->s ? i->s->sampleRate : i->sr); }
}
