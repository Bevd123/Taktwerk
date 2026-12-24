// Offline sample processing for audio clips: reverse, WSOLA stretch, pitch. Port of js/audio/sampletools.js.
#include "tk/stretch.h"
#include "tk/dsp.h"
#include <map>
#include <mutex>
#include <tuple>

namespace tk {
namespace {
using Channel = std::vector<float>;
constexpr double kPiD = 3.14159265358979323846;
long jsRound(double x) { return (long)std::floor(x + .5); }
std::vector<double> hann(int n) { std::vector<double> w((size_t)n); for (int i = 0; i < n; i++) w[(size_t)i] = .5 - .5 * std::cos(2 * kPiD * i / n); return w; }
std::shared_ptr<Sample> like(const Sample& s) { auto o = std::make_shared<Sample>(); o->id = s.id; o->name = s.name; o->cat = s.cat; o->sampleRate = s.sampleRate; o->bpm = s.bpm; o->bars = s.bars; return o; }
int channels(const Sample& s) { return s.ch[1].empty() ? 1 : 2; }

/* windowed sinc resampling, 1024 phases */
void resampleData(const Channel& d, Channel& out, double speed) {
    constexpr int TAPS = 24, PH = 1024;
    const double cut = std::max(1L, jsRound(std::min(1.0, .97 / std::max(1.0, speed)) * 64)) / 64.0;
    const int half = (int)std::ceil(TAPS / 2.0 / cut), n = half * 2;
    Channel t((size_t)(PH + 1) * (size_t)n);
    for (int p = 0; p <= PH; p++) {
        float* row = &t[(size_t)p * (size_t)n]; double sum = 0;
        for (int k = 0; k < n; k++) {
            const double x = k - half + 1 - (double)p / PH, w = std::abs(x) >= half ? 0 : .42 + .5 * std::cos(kPiD * x / half) + .08 * std::cos(2 * kPiD * x / half);
            const double v = (x == 0 ? 1 : std::sin(kPiD * x * cut) / (kPiD * x * cut)) * w; row[k] = (float)v; sum += v;
        }
        for (int k = 0; k < n; k++) row[k] = (float)(row[k] / sum);
    }
    const long L = (long)d.size();
    for (size_t i = 0; i < out.size(); i++) {
        const double x = (double)i * speed; const long k = (long)std::floor(x), s = k - half + 1; const float* row = &t[(size_t)jsRound((x - (double)k) * PH) * (size_t)n]; float a = 0;
        if (s >= 0 && s + n <= L) for (int j = 0; j < n; j++) a += d[(size_t)(s + j)] * row[j];
        else for (int j = 0; j < n; j++) { const long q = s + j; if (q >= 0 && q < L) a += d[(size_t)q] * row[j]; }
        out[i] = a;
    }
}

/* onset times in seconds from the log-spectral flux */
std::vector<double> detectOnsets(const Sample& b, double sens) {
    constexpr int N = 1024;
    const double sr = b.sampleRate; const long L = b.frames(); const int nc = channels(b);
    Channel x((size_t)L, 0.f); for (int c = 0; c < nc; c++) for (long i = 0; i < L; i++) x[(size_t)i] += b.ch[c][(size_t)i] / (float)nc;
    const long hop = std::max(64L, jsRound(sr / 172)), n = std::max(1L, (L + hop - 1) / hop);
    const auto w = hann(N); const Fft fft(N); std::vector<std::complex<float>> z(N);
    double pk = 0; for (float v : x) pk = std::max(pk, (double)std::abs(v)); const double sc = pk > 1e-6 ? 1 / pk : 0;
    Channel env((size_t)n), prev(N / 2, 0.f), cur(N / 2, 0.f);
    for (long f = 0; f < n; f++) {
        const long o = f * hop - N / 2;
        for (int i = 0; i < N; i++) { const long q = o + i; z[(size_t)i] = q >= 0 && q < L ? (float)(x[(size_t)q] * w[(size_t)i] * sc) : 0.f; }
        fft.forward(z.data()); double s = 0;
        for (int k = 1; k < N / 2; k++) { const float m = (float)std::log1p(12 * std::sqrt((double)std::norm(z[(size_t)k]))); cur[(size_t)k] = m; const double d = (double)m - prev[(size_t)k]; if (d > 0) s += d; }
        env[(size_t)f] = (float)(s / (N / 2)); std::swap(prev, cur);
    }
    std::vector<double> out; double mx = 0; for (float v : env) mx = std::max(mx, (double)v); if (mx < 1e-5) return out;
    constexpr long R = 12; const long gapF = jsRound(.05 * sr / (double)hop); const double thr = mx * (.32 - .28 * sens), k = 1.9 - .9 * sens;
    std::vector<long> cand; Channel nearby;
    for (long i = 0; i < n; i++) {
        const float v = env[(size_t)i]; if (v < thr || v < (i ? env[(size_t)i - 1] : 0.f) || v < (i + 1 < n ? env[(size_t)i + 1] : 0.f)) continue;
        nearby.assign(env.begin() + std::max(0L, i - R), env.begin() + std::min(n, i + R + 1)); std::sort(nearby.begin(), nearby.end());
        if (v < nearby[nearby.size() / 2] * k + thr * .4) continue;
        if (!cand.empty() && i - cand.back() < gapF) { if (v > env[(size_t)cand.back()]) cand.back() = i; } else cand.push_back(i);
    }
    for (long i : cand) {   // refine to the steepest energy rise near the frame, then step back to a zero crossing
        const long c = i * hop, a = std::max(0L, c - jsRound(.024 * sr)), z1 = std::min(L, c + jsRound(.018 * sr)), W = std::max(8L, jsRound(.0012 * sr)); long best = c; double bd = -1, e0 = 0;
        for (long p = a; p + W <= z1; p += W) {
            double e = 0; for (long j = 0; j < W; j++) { const long q = p + j; e += .25 * std::abs(x[(size_t)q]) + 2 * std::abs((double)x[(size_t)q] - (q ? x[(size_t)q - 1] : 0.f)); }
            if (e - e0 > bd && (p > a || a == 0)) { bd = e - e0; best = p; } e0 = e;
        }
        long q = std::min(best, L - 1); for (long j = 0; j < W * 2 && q > 0; j++, q--) if ((x[(size_t)q] >= 0) != (x[(size_t)q - 1] >= 0)) break;
        const double t = (double)std::max(0L, q) / sr; if (out.empty() || t - out.back() > .03) out.push_back(t);
    }
    return out;
}

/* WSOLA core. Around onsets the time map runs 1:1 so attacks stay single and sharp. */
std::shared_ptr<Sample> wsola(const Sample& b, double ratio, const std::vector<double>& onsets) {
    const double sr = b.sampleRate; const long N = jsRound(sr * .046) & ~1L, H = N / 2, S = jsRound(sr * .011), L = b.frames(), OL = std::max(1L, jsRound((double)L * ratio)), PAD = N * 2 + S; const int nc = channels(b);
    auto out = like(b); for (int c = 0; c < nc; c++) out->ch[c].assign((size_t)OL, 0.f);
    Channel m((size_t)(L + PAD * 2), 0.f); for (int c = 0; c < nc; c++) for (long i = 0; i < L; i++) m[(size_t)(PAD + i)] += b.ch[c][(size_t)i];
    // piecewise time map: anchors (out, in), fixed regions run at speed 1
    std::vector<std::pair<double, double>> A { { 0, 0 } }, fixed; const double pre = (double)H, post = (double)jsRound(sr * .02), duration = b.seconds();
    for (size_t i = 0; i < onsets.size(); i++) {
        const double o = onsets[i] * sr, oo = o * ratio, next = (i + 1 < onsets.size() ? onsets[i + 1] : duration) * sr, gap = (next - o) * std::min(1.0, ratio);
        const double a = std::min({ pre, o - A.back().second - 1, oo - A.back().first - 1 }), z = std::min(post, gap * .5);
        if (o < 1) { A.push_back({ z, z }); fixed.push_back({ 0, z }); continue; }
        if (a < 8 || z < 8) continue;
        A.push_back({ oo - a, o - a }); A.push_back({ oo + z, o + z }); fixed.push_back({ oo - a, oo + z });
    }
    A.push_back({ (double)OL, (double)L });
    size_t ai = 0, fi = 0;
    auto inverse = [&](double t) { while (ai + 2 < A.size() && t >= A[ai + 1].first) ai++; const auto [o0, i0] = A[ai]; const auto [o1, i1] = A[ai + 1]; return o1 <= o0 ? i1 : i0 + (i1 - i0) * (t - o0) / (o1 - o0); };
    const auto w = hann((int)N); auto lim = [&](long q) { return clampv(q, -H, L + H); }; long prev = 0;
    for (long k = 0;; k++) {
        const long oc = k * H; if (oc - H >= OL) break;
        long p = jsRound(inverse((double)std::min(oc, OL)));
        while (fi < fixed.size() && fixed[fi].second < (double)oc) fi++;
        const bool lock = fi < fixed.size() && (double)oc >= fixed[fi].first;
        if (k && !lock) {   // find the position whose first half best continues the previous frame
            const float* ref = &m[(size_t)(lim(prev + H) + PAD - H)]; long best = p; double bs = -HUGE_VAL;
            auto corr = [&](long q, long st) { double s = 0, en = 1e-9; const float* y = &m[(size_t)(lim(q) + PAD - H)]; for (long j = 0; j < N; j += st) { s += (double)ref[j] * y[j]; en += (double)y[j] * y[j]; } return s / std::sqrt(en); };
            for (long q = p - S; q <= p + S; q += 8) { const double s = corr(q, 8); if (s > bs) { bs = s; best = q; } }
            bs = -HUGE_VAL; const long c0 = best;
            for (long q = c0 - 7; q <= c0 + 7; q += 2) { const double s = corr(q, 5); if (s > bs) { bs = s; best = q; } }
            const long mid = best;
            p = mid; for (long q : { mid - 1, mid + 1 }) { const double s = corr(q, 5); if (s > bs) { bs = s; p = q; } }
        }
        const long o = oc - H, q = p - H, j0 = std::max({ 0L, -o, -q }), j1 = std::min({ N, OL - o, L - q });
        for (int c = 0; c < nc; c++) { const float* s = b.ch[c].data(); float* d = out->ch[c].data(); for (long j = j0; j < j1; j++) d[o + j] += (float)(s[q + j] * w[(size_t)j]); }
        prev = p;
    }
    return out;
}
} // namespace

SamplePtr reversed(const Sample& s) {
    auto o = like(s); for (int c = 0; c < 2; c++) o->ch[c].assign(s.ch[c].rbegin(), s.ch[c].rend());
    return o;
}

SamplePtr stretched(const Sample& b, double ratio, double semitones) {
    const double p = std::pow(2.0, semitones / 12), r = ratio * p;
    std::shared_ptr<Sample> s = std::abs(r - 1) < 1e-4 || !b.frames() ? std::make_shared<Sample>(b) : wsola(b, r, detectOnsets(b, .45));
    if (std::abs(p - 1) < 1e-6 || !b.frames()) return s;
    auto o = like(b); const long len = std::max(1L, jsRound(b.frames() * ratio));
    for (int c = 0; c < channels(b); c++) { o->ch[c].assign((size_t)len, 0.f); resampleData(s->ch[c], o->ch[c], p); }
    return o;
}

SamplePtr clipSample(SamplePtr s, bool reverse, bool stretch, double rate, double semitones) {
    if (!s) return s;
    if (rate == 0) rate = 1;
    const bool st = stretch && (std::abs(rate - 1) > .0005 || semitones != 0);
    if (!st && !reverse) return s;
    // the weak source pointer detects a new sample that reuses the address of a freed one
    using Key = std::tuple<const Sample*, bool, bool, double, double>;
    struct Entry { std::weak_ptr<const Sample> source; SamplePtr result; };
    static std::mutex lock; static std::map<Key, Entry> cache;
    const Key key { s.get(), reverse, st, st ? rate : 1, st ? semitones : 0 };
    const std::lock_guard<std::mutex> guard(lock);
    for (auto i = cache.begin(); i != cache.end();) i = i->second.source.expired() ? cache.erase(i) : std::next(i);
    if (auto i = cache.find(key); i != cache.end()) return i->second.result;
    SamplePtr r = s;
    if (reverse) r = reversed(*r);
    if (st) r = stretched(*r, 1 / rate, semitones);
    cache[key] = { s, r };
    return r;
}
} // namespace tk
