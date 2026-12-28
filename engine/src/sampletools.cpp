// Port of js/audio/sampletools.js plus key and downbeat detection.
#include "tk/sampletools.h"
#include "tk/dsp.h"
#include <algorithm>
#include <cmath>
#include <array>
#include <numeric>

namespace tk::st {
namespace {
using Channel = std::vector<float>;
constexpr double kPiD = 3.14159265358979323846;
long rnd(double x) { return (long)std::floor(x + .5); }
int channels(const Sample& s) { return s.ch[1].empty() ? 1 : 2; }
std::shared_ptr<Sample> like(const Sample& s, bool sameLength = true) { auto o = std::make_shared<Sample>(); o->id = s.id; o->name = s.name; o->cat = s.cat; o->sampleRate = s.sampleRate; if (sameLength) { o->bpm = s.bpm; o->bars = s.bars; } return o; }
std::shared_ptr<Sample> copyOf(const Sample& s) { auto o = std::make_shared<Sample>(s); o->file.reset(); o->fileType.clear(); return o; }   // edited audio is no longer the imported file
std::pair<long, long> range(const Sample& s, double a, double e) { const long n = s.frames(), x = std::clamp(rnd(a * s.sampleRate), 0L, n); return { x, e < 0 ? n : std::clamp(rnd(e * s.sampleRate), x, n) }; }
std::shared_ptr<Sample> blank(const Sample& s, int nc, long len) { auto o = like(s, false); for (int c = 0; c < nc; c++) o->ch[c].assign((size_t)std::max(1L, len), 0.f); return o; }
Channel monoOf(const Sample& s) { Channel x = s.ch[0]; if (channels(s) > 1) for (size_t i = 0; i < x.size(); i++) x[i] = .5f * (x[i] + s.ch[1][i]); return x; }
std::vector<double> hann(int n) { std::vector<double> w((size_t)n); for (int i = 0; i < n; i++) w[(size_t)i] = .5 - .5 * std::cos(2 * kPiD * i / n); return w; }

void resampleData(const Channel& d, Channel& out, double speed) {   // windowed sinc, 1024 phases
    constexpr int TAPS = 24, PH = 1024;
    const double cut = std::max(1L, rnd(std::min(1.0, .97 / std::max(1.0, speed)) * 64)) / 64.0;
    const int half = (int)std::ceil(TAPS / 2.0 / cut), n = half * 2;
    Channel t((size_t)(PH + 1) * (size_t)n);
    for (int p = 0; p <= PH; p++) {
        float* row = &t[(size_t)p * (size_t)n]; double sum = 0;
        for (int k = 0; k < n; k++) { const double x = k - half + 1 - (double)p / PH, w = std::abs(x) >= half ? 0 : .42 + .5 * std::cos(kPiD * x / half) + .08 * std::cos(2 * kPiD * x / half); const double v = (x == 0 ? 1 : std::sin(kPiD * x * cut) / (kPiD * x * cut)) * w; row[k] = (float)v; sum += v; }
        for (int k = 0; k < n; k++) row[k] = (float)(row[k] / sum);
    }
    const long L = (long)d.size();
    for (size_t i = 0; i < out.size(); i++) {
        const double x = (double)i * speed; const long k = (long)std::floor(x), s = k - half + 1; const float* row = &t[(size_t)rnd((x - (double)k) * PH) * (size_t)n]; float a = 0;
        if (s >= 0 && s + n <= L) for (int j = 0; j < n; j++) a += d[(size_t)(s + j)] * row[j];
        else for (int j = 0; j < n; j++) { const long q = s + j; if (q >= 0 && q < L) a += d[(size_t)q] * row[j]; }
        out[i] = a;
    }
}
SamplePtr fade(const Sample& s, double from, double to, bool in) {
    auto [a, z] = range(s, from, to); const double n = (double)std::max(1L, z - a); auto o = copyOf(s);
    for (int c = 0; c < channels(s); c++) for (long i = a; i < z; i++) { const double x = (double)(i - a) / n, g = std::sin((in ? x : 1 - x) * kPiD / 2); o->ch[c][(size_t)i] *= (float)(g * g); }
    return o;
}

/* log-spectral flux, about 172 frames per second. low = bins under 160 Hz only, mid = 1.2..5 kHz (snare, clap) */
struct Flux { Channel env, low, mid, kick /* like low, but of the plain magnitude: loud drums dominate */; double rate = 0; long hop = 1; };
Flux fluxOf(const Sample& b) {
    constexpr int N = 1024;
    const Channel x = monoOf(b); const long L = (long)x.size(), hop = std::max(64L, rnd(b.sampleRate / 172)), n = std::max(1L, (L + hop - 1) / hop);
    const auto w = hann(N); const Fft fft(N); std::vector<std::complex<float>> z(N);
    float pk = 0; for (float v : x) pk = std::max(pk, std::abs(v)); const float sc = pk > 1e-6f ? 1 / pk : 0;
    Flux f; f.hop = hop; f.rate = b.sampleRate / (double)hop; f.env.assign((size_t)n, 0); f.low.assign((size_t)n, 0); f.mid.assign((size_t)n, 0); f.kick.assign((size_t)n, 0);
    const int lowBins = std::max(3, (int)(160 * N / b.sampleRate) + 1), mid0 = (int)(1200 * N / b.sampleRate), mid1 = std::min(N / 2, (int)(5000 * N / b.sampleRate));
    Channel mag(N / 2, 0.f);
    Channel prev(N / 2, 0.f), cur(N / 2, 0.f);
    for (long k0 = 0; k0 < n; k0++) {
        const long o = k0 * hop - N / 2;
        for (int i = 0; i < N; i++) { const long q = o + i; z[(size_t)i] = q >= 0 && q < L ? (float)(x[(size_t)q] * w[(size_t)i]) * sc : 0.f; }
        fft.forward(z.data()); double s = 0, lo = 0, md = 0;
        for (int k = mid0; k < mid1; k++) { const float m = std::abs(z[(size_t)k]); md += std::max(0.f, m - mag[(size_t)k]); mag[(size_t)k] = m; }
        f.mid[(size_t)k0] = (float)md;
        float kk = 0; for (int k = 1; k < lowBins; k++) { const float m = std::abs(z[(size_t)k]); kk += std::max(0.f, m - mag[(size_t)k]); mag[(size_t)k] = m; } f.kick[(size_t)k0] = kk;
        for (int k = 1; k < N / 2; k++) { const float m = std::log1p(12 * std::sqrt(std::norm(z[(size_t)k]))); cur[(size_t)k] = m; const float d = m - prev[(size_t)k]; if (d > 0) { s += d; if (k < lowBins) lo += d; } }
        f.env[(size_t)k0] = (float)(s / (N / 2)); f.low[(size_t)k0] = (float)(lo / lowBins); std::swap(prev, cur);
    }
    return f;
}
}

float peakLevel(const Sample& b, double s, double e) { auto [a, z] = range(b, s, e); float m = 0; for (int c = 0; c < channels(b); c++) for (long i = a; i < z; i++) m = std::max(m, std::abs(b.ch[c][(size_t)i])); return m; }
SamplePtr gain(const Sample& b, float g, double s, double e) { auto [a, z] = range(b, s, e); auto o = copyOf(b); for (int c = 0; c < channels(b); c++) for (long i = a; i < z; i++) o->ch[c][(size_t)i] *= g; return o; }
SamplePtr normalize(const Sample& b, float target, double s, double e) { const float p = peakLevel(b, s, e); return p > 1e-7f ? gain(b, target / p, s, e) : SamplePtr(copyOf(b)); }
SamplePtr fadeIn(const Sample& b, double s, double e) { return fade(b, s, e, true); }
SamplePtr fadeOut(const Sample& b, double s, double e) { return fade(b, s, e, false); }
SamplePtr trim(const Sample& b, double s, double e) { auto [a, z] = range(b, s, e); auto o = blank(b, channels(b), z - a); for (int c = 0; c < channels(b); c++) std::copy(b.ch[c].begin() + a, b.ch[c].begin() + z, o->ch[c].begin()); return o; }
SamplePtr cutOut(const Sample& b, double s, double e) {
    auto [a, z] = range(b, s, e); const long n = b.frames(), f = std::min({ a, n - z, rnd(b.sampleRate * .002) }); auto o = blank(b, channels(b), n - (z - a));
    for (int c = 0; c < channels(b) && n > z - a; c++) { const auto& d = b.ch[c]; auto& q = o->ch[c]; std::copy(d.begin(), d.begin() + a, q.begin()); std::copy(d.begin() + z, d.end(), q.begin() + a); for (long i = 0; i < f; i++) { const float x = (float)(i + 1) / (float)(f + 1); q[(size_t)(a - f + i)] = d[(size_t)(a - f + i)] * (1 - x) + d[(size_t)(z - f + i)] * x; } }
    return o;
}
SamplePtr insertAt(const Sample& b, const Sample& other, double t) {
    const long a = range(b, t, -1).first; SamplePtr o2 = other.sampleRate == b.sampleRate ? SamplePtr(copyOf(other)) : resample(other, b.sampleRate);
    const int nc = std::max(channels(b), channels(*o2)); const long n = b.frames(), m = o2->frames(); auto o = blank(b, nc, n + m);
    for (int c = 0; c < nc; c++) { const auto& d = b.ch[std::min(c, channels(b) - 1)]; const auto& x = o2->ch[std::min(c, channels(*o2) - 1)]; auto q = o->ch[c].begin(); q = std::copy(d.begin(), d.begin() + a, q); q = std::copy(x.begin(), x.end(), q); std::copy(d.begin() + a, d.end(), q); }
    return o;
}
SamplePtr silence(const Sample& b, double s, double e) { auto [a, z] = range(b, s, e); const long f = rnd(b.sampleRate * .002); auto o = copyOf(b); for (int c = 0; c < channels(b); c++) for (long i = a; i < z; i++) { const long k = std::min(i - a, z - 1 - i); o->ch[c][(size_t)i] *= k < f ? 1 - (float)k / (float)f : 0.f; } return o; }
SamplePtr dcRemove(const Sample& b) { auto o = copyOf(b); for (int c = 0; c < channels(b); c++) { double m = 0; for (float v : o->ch[c]) m += v; m /= std::max(1, b.frames()); for (float& v : o->ch[c]) v -= (float)m; } return o; }
SamplePtr toMono(const Sample& b) { auto o = copyOf(b); o->ch[0] = monoOf(b); o->ch[1].clear(); return o; }
SamplePtr toStereo(const Sample& b) { auto o = copyOf(b); if (o->ch[1].empty()) o->ch[1] = o->ch[0]; return o; }
SamplePtr swapStereo(const Sample& b) { auto o = copyOf(b); if (!o->ch[1].empty()) std::swap(o->ch[0], o->ch[1]); return o; }
SamplePtr resample(const Sample& b, double rate) {
    auto o = copyOf(b); if (rate == b.sampleRate || rate <= 0) return o; o->sampleRate = rate; const long n = std::max(1L, rnd(b.frames() * rate / b.sampleRate));
    for (int c = 0; c < channels(b); c++) { o->ch[c].assign((size_t)n, 0.f); resampleData(b.ch[c], o->ch[c], b.sampleRate / rate); }
    return o;
}
SamplePtr crossfadeLoop(const Sample& b, double s, double e, double fadeSec) {
    auto [a, z] = range(b, s, e); const long f = std::min(rnd(fadeSec * b.sampleRate), (z - a) >> 1); if (f < 2) return copyOf(b);
    auto X = [f](long i) { const float t = (float)i / (float)f * kPi / 2; return std::pair<float, float> { std::cos(t), std::sin(t) }; };
    if (a >= f) { auto o = copyOf(b); for (int c = 0; c < channels(b); c++) { const auto& q = b.ch[c]; for (long i = 0; i < f; i++) { auto [u, n] = X(i); o->ch[c][(size_t)(z - f + i)] = q[(size_t)(z - f + i)] * u + q[(size_t)(a - f + i)] * n; } } return o; }
    auto o = blank(b, channels(b), b.frames() - f);
    for (int c = 0; c < channels(b); c++) { const auto& d = b.ch[c]; auto& q = o->ch[c]; std::copy(d.begin(), d.begin() + (z - f), q.begin()); std::copy(d.begin() + z, d.end(), q.begin() + (z - f)); for (long i = 0; i < f; i++) { auto [u, n] = X(i); q[(size_t)(a + i)] = d[(size_t)(a + i)] * n + d[(size_t)(z - f + i)] * u; } }
    return o;
}
SamplePtr gate(const Sample& b, float thresholdDb, double attack, double release) {
    const double sr = b.sampleRate; const float th = std::pow(10.f, thresholdDb / 20), up = (float)(1 - std::exp(-1 / (attack * sr))), dn = (float)(1 - std::exp(-1 / (release * sr))); const long n = b.frames(), hold = rnd(.02 * sr), la = rnd(attack * 2 * sr);
    Channel g((size_t)n); long h = 0; float v = 0;
    for (long i = 0; i < n + la; i++) { float m = 0; if (i < n) for (int c = 0; c < channels(b); c++) m = std::max(m, std::abs(b.ch[c][(size_t)i])); if (m > th) h = hold; else if (h) h--; v += h ? (1 - v) * up : -v * dn; if (i >= la) g[(size_t)(i - la)] = v; }
    auto o = copyOf(b); for (int c = 0; c < channels(b); c++) for (long i = 0; i < n; i++) o->ch[c][(size_t)i] *= g[(size_t)i]; return o;
}
SamplePtr denoise(const Sample& b, double amount, double noiseStart, double noiseEnd) {
    constexpr int N = 2048, H = N / 4, K = N / 2 + 1; const auto w = hann(N); const Fft fft(N);
    const long L = b.frames(), n = (L + H - 1) / H + 4; const double floor = std::pow(10, -(6 + 30 * amount) / 20), over = 1.5 + 2.5 * amount;
    auto o = copyOf(b);
    for (int c = 0; c < channels(b); c++) {
        const auto& x = b.ch[c]; auto& d = o->ch[c]; std::vector<std::complex<float>> z(N); std::vector<double> en((size_t)n);
        auto load = [&](long f) { const long at0 = (f - 3) * H; for (int i = 0; i < N; i++) { const long q = at0 + i; z[(size_t)i] = q >= 0 && q < L ? (float)(x[(size_t)q] * w[(size_t)i]) : 0.f; } };
        for (long f = 0; f < n; f++) { load(f); double s = 0; for (auto& v : z) s += (double)v.real() * v.real(); en[(size_t)f] = f < 3 || f > n - 4 ? INFINITY : s + 1e-20; }
        std::vector<long> pick;
        if (noiseEnd > noiseStart) for (long f = 0; f < n; f++) if ((f - 3) * H >= noiseStart * b.sampleRate && (f - 3) * H + N <= noiseEnd * b.sampleRate) pick.push_back(f);
        if (pick.empty()) { for (long f = 0; f < n; f++) if (std::isfinite(en[(size_t)f]) && en[(size_t)f] > 1e-12) pick.push_back(f); std::sort(pick.begin(), pick.end(), [&](long p, long q) { return en[(size_t)p] < en[(size_t)q]; }); pick.resize(std::min(pick.size(), (size_t)std::max(2L, rnd(n * .08)))); }
        if (pick.empty()) continue;
        std::vector<double> noise(K, 0), G(K, 1), raw(K);
        for (long f : pick) { load(f); fft.forward(z.data()); for (int k = 0; k < K; k++) noise[(size_t)k] += std::abs(z[(size_t)k]) / (double)pick.size(); }
        std::fill(d.begin(), d.end(), 0.f);
        for (long f = 0; f < n; f++) {
            load(f); fft.forward(z.data());
            for (int k = 0; k < K; k++) { const double m = std::abs(z[(size_t)k]); raw[(size_t)k] = m <= 0 ? floor : std::clamp(1 - std::pow(over * noise[(size_t)k] / m, 2.0), floor, 1.0); }
            for (int k = 0; k < K; k++) { const double s = (raw[(size_t)std::max(0, k - 1)] + raw[(size_t)k] * 2 + raw[(size_t)std::min(K - 1, k + 1)]) / 4; G[(size_t)k] = s > G[(size_t)k] ? s * .8 + G[(size_t)k] * .2 : s * .35 + G[(size_t)k] * .65; }
            for (int k = 0; k < K; k++) { z[(size_t)k] *= (float)G[(size_t)k]; if (k && k < N / 2) z[(size_t)(N - k)] *= (float)G[(size_t)k]; }
            fft.inverse(z.data()); const long at0 = (f - 3) * H; for (int i = 0; i < N; i++) { const long q = at0 + i; if (q >= 0 && q < L) d[(size_t)q] += (float)(z[(size_t)i].real() * w[(size_t)i] / 1.5); }
        }
    }
    return o;
}
std::vector<SamplePtr> sliceAt(const Sample& b, const std::vector<double>& times) {
    const double dur = b.seconds(); std::vector<double> t { 0 }; for (double x : times) if (x > .005 && x < dur - .005) t.push_back(x); t.push_back(dur); std::sort(t.begin(), t.end()); t.erase(std::unique(t.begin(), t.end()), t.end());
    std::vector<SamplePtr> out; for (size_t i = 0; i + 1 < t.size(); i++) { auto p = trim(b, t[i], t[i + 1]); const double d = p->seconds(); out.push_back(fadeOut(*p, d - std::min(.004, d / 4), -1)); } return out;
}

std::vector<double> detectOnsets(const Sample& b, double sens) {
    const Flux fl = fluxOf(b); const auto& env = fl.env; const long n = (long)env.size(), hop = fl.hop, L = b.frames(); const double sr = b.sampleRate; const Channel x = monoOf(b);
    std::vector<double> out; float mx = 0; for (float v : env) mx = std::max(mx, v); if (mx < 1e-5f || L < 2) return out;
    sens = std::clamp(sens, 0.0, 1.0); constexpr long R = 12; const long gapF = rnd(.05 * sr / (double)hop); const double thr = mx * (.32 - .28 * sens), k = 1.9 - .9 * sens;
    std::vector<long> cand; Channel nearby;
    for (long i = 0; i < n; i++) {
        const float v = env[(size_t)i]; if (v < thr || v < (i ? env[(size_t)i - 1] : 0.f) || v < (i + 1 < n ? env[(size_t)i + 1] : 0.f)) continue;
        nearby.assign(env.begin() + std::max(0L, i - R), env.begin() + std::min(n, i + R + 1)); std::sort(nearby.begin(), nearby.end());
        if (v < nearby[nearby.size() / 2] * k + thr * .4) continue;
        if (!cand.empty() && i - cand.back() < gapF) { if (v > env[(size_t)cand.back()]) cand.back() = i; } else cand.push_back(i);
    }
    for (long i : cand) {   // refine to the steepest energy rise near the frame, then step back to a zero crossing
        const long c = i * hop, a = std::max(0L, c - rnd(.024 * sr)), z = std::min(L, c + rnd(.018 * sr)), W = std::max(8L, rnd(.0012 * sr)); long best = c; double bd = -1, e0 = 0;
        for (long p = a; p + W <= z; p += W) { double e = 0; for (long j = 0; j < W; j++) { const long q = p + j; e += .25 * std::abs(x[(size_t)q]) + 2 * std::abs((double)x[(size_t)q] - (q ? x[(size_t)q - 1] : 0.f)); } if (e - e0 > bd && (p > a || a == 0)) { bd = e - e0; best = p; } e0 = e; }
        long q = std::min(best, L - 1); for (long j = 0; j < W * 2 && q > 0; j++, q--) if ((x[(size_t)q] >= 0) != (x[(size_t)q - 1] >= 0)) break;
        const double t = (double)std::max(0L, q) / sr; if (out.empty() || t - out.back() > .03) out.push_back(t);
    }
    return out;
}

/* ---- beat analysis, shared with songinfo.cpp ------------------------------------------------------------------------------
   Novelty: log-compressed spectral flux in four bands from a copy decimated to about 22 kHz, so every file rate behaves alike.
   Tempo: autocorrelation proposes candidates (with half, double, 2/3 ... of each), a network trained on generated songs ranks
   them by their repetition and by the shape of one beat and one bar. The grid is then fitted over the whole song. */
namespace detail {
namespace {
/** mono frames of the decimated copy, read straight from the sample: no second copy of a long file in memory */
struct Mono {
    const Sample& s; int dec; long n;
    Mono(const Sample& b, double target) : s(b), dec(std::max(1, (int)std::lround(b.sampleRate / target))), n(b.frames() / dec) {}
    double rate() const { return s.sampleRate / dec; }
    float operator[](long i) const {
        if (i < 0 || i >= n) return 0;
        const float *l = s.left() + i * dec, *r = s.right() + i * dec; float v = 0; for (int k = 0; k < dec; k++) v += l[k] + r[k]; return v / (float)(2 * dec);
    }
};
void localContrast(Channel& v, int half) {   // subtract the running mean, keep what stands out
    const long n = (long)v.size(); std::vector<double> sum((size_t)n + 1, 0); for (long i = 0; i < n; i++) sum[(size_t)i + 1] = sum[(size_t)i] + v[(size_t)i];
    for (long i = 0; i < n; i++) { const long a = std::max(0L, i - half), z = std::min(n, i + half + 1); v[(size_t)i] = std::max(0.f, v[(size_t)i] - (float)((sum[(size_t)z] - sum[(size_t)a]) / (double)(z - a))); }
}
}
bool novelty(const Sample& b, Novelty& out, double maxSeconds, const std::function<bool(double)>& progress) {
    constexpr int N = 1024, kBands = 36;
    const Mono x(b, 22050); const double sr = x.rate(); const long hop = std::max(32L, rnd(sr / 172.0));
    const long len = maxSeconds > 0 ? std::min(x.n, (long)(maxSeconds * sr)) : x.n, n = std::max(1L, (len + hop - 1) / hop);
    out.rate = sr / (double)hop; for (auto& c : out.band) c.assign((size_t)n, 0.f);
    out.thump.assign((size_t)n, 0.f);
    float peak = 0; for (long i = 0; i < len; i++) peak = std::max(peak, std::abs(x[i])); if (peak < 1e-5f) return true;
    const auto w = hann(N); const Fft fft(N); std::vector<std::complex<float>> z(N);
    int edge[kBands + 1]; for (int i = 0, last = 1; i <= kBands; i++) { const double f = 30 * std::pow(10000.0 / 30, (double)i / kBands); int k = (int)rnd(f * N / sr); k = std::clamp(std::max(k, i ? last + 1 : 1), 1, N / 2 - 1); edge[i] = last = k; }
    float hist[3][kBands] = {}, lin[3][kBands] = {};
    for (long f = 0; f < n; f++) {
        if (progress && (f & 1023) == 0 && !progress((double)f / (double)n)) return false;
        for (int i = 0; i < N; i++) z[(size_t)i] = (float)(x[f * hop - N / 2 + i] * w[(size_t)i]) / peak;
        fft.forward(z.data()); float* cur = hist[f % 3]; const float* prev = hist[(f + 1) % 3];   // two frames back: an attack shows over more than one hop
        for (int q = 0; q < kBands; q++) { float e = 0; for (int k = edge[q]; k < std::max(edge[q] + 1, edge[q + 1]); k++) e += std::abs(z[(size_t)k]); cur[q] = std::log1p(3.f * e); lin[f % 3][q] = e; }
        float thud = 0; for (int q = 0; q < kBands; q++) { const float d = std::max(0.f, lin[f % 3][q] - lin[(f + 1) % 3][q]); thud += edge[q] * sr / N < 150 ? d : .15f * d; } out.thump[(size_t)f] = thud;
        double all = 0, lo = 0, md = 0, hi = 0; int nlo = 0, nmd = 0, nhi = 0;
        for (int q = 0; q < kBands; q++) {
            const float ref = std::max({ prev[std::max(0, q - 1)], prev[q], prev[std::min(kBands - 1, q + 1)] }), d = std::max(0.f, cur[q] - ref);   // neighbours: vibrato is no onset
            const double hz = edge[q] * sr / N; all += d; if (hz < 150) { lo += d; nlo++; } else if (hz < 2500) { md += d; nmd++; } else { hi += d; nhi++; }
        }
        out.band[0][(size_t)f] = (float)(all / kBands); out.band[1][(size_t)f] = (float)(lo / std::max(1, nlo)); out.band[2][(size_t)f] = (float)(md / std::max(1, nmd)); out.band[3][(size_t)f] = (float)(hi / std::max(1, nhi));
    }
    for (auto& c : out.band) localContrast(c, (int)(.2 * out.rate));
    localContrast(out.thump, (int)(.2 * out.rate));
    return true;
}
Channel pulseCurve(const Novelty& v) {   // one curve for placing beats: the drums, low ones first
    Channel out(v.band[0].size(), 0.f); const double wt[5] = { .6, .5, .6, .2, 2.0 };
    for (int c = 0; c < 5; c++) { const Channel& in = c < 4 ? v.band[c] : v.thump; double m = 0; for (float x : in) m += (double)x * x; m = std::sqrt(m / (double)std::max<size_t>(1, out.size())); if (m > 1e-9) for (size_t i = 0; i < out.size(); i++) out[i] += (float)(wt[c] * std::min(8.0, in[i] / m)); }
    return out;
}
/** the best constant grid near `bpm` over the frames [from, to): fold the curve at each period and look for the sharpest phase */
Grid combFit(const Channel& curve, double rate, double bpm, double span, long from, long to) {
    Grid best; from = std::max(0L, from); to = to < 0 ? (long)curve.size() : std::min((long)curve.size(), to); if (bpm <= 0 || to - from < 16) return best;
    const double T0 = 60 / bpm * rate, len = (double)(to - from), dT = std::max(T0 * 1e-6, .7 * T0 / len);   // steps that move the last beat by under a frame
    const int steps = std::max(1, (int)(T0 * span / dT));
    std::vector<double> bin;
    auto fold = [&](double T) {
        const int nb = std::max(8, (int)rnd(T)); bin.assign((size_t)nb, 0); const double k = nb / T;
        for (long i = from; i < to; i++) { const double v = curve[(size_t)i]; if (v <= 0) continue; double p = (double)i / T; p = (p - std::floor(p)) * T * k; const int j = (int)p % nb; const double f = p - std::floor(p); bin[(size_t)j] += v * (1 - f); bin[(size_t)((j + 1) % nb)] += v * f; }
        int top = 0; double s = -1; for (int j = 0; j < nb; j++) { const double v = .25 * bin[(size_t)((j + nb - 1) % nb)] + .5 * bin[(size_t)j] + .25 * bin[(size_t)((j + 1) % nb)]; if (v > s) { s = v; top = j; } }
        const double a = bin[(size_t)((top + nb - 1) % nb)], m = bin[(size_t)top], c = bin[(size_t)((top + 1) % nb)], d = a - 2 * m + c, off = d < -1e-9 ? std::clamp(.5 * (a - c) / d, -.5, .5) : 0;
        const double score = s / (len / T); if (score > best.score) { best.score = score; best.period = T / rate; double ph = (top + off) / k; ph += std::ceil(((double)from - ph) / T) * T; best.first = ph / rate; }
    };
    for (int s = -steps; s <= steps; s++) fold(T0 + s * dT);
    const double mid = best.period * rate; for (int s = -8; s <= 8; s++) fold(mid + s * dT / 8);
    return best;
}
}

namespace {
constexpr int kFeatures = 168, kHidden = 40;
#include "tempoweights.h"
#include "phaseweights.h"
#include "keyweights.h"
constexpr int kKeyInputs = 50;
struct Curves {
    double rate = 0; long n = 0; Channel raw[4], z[4]; double e0[4] = {};
    explicit Curves(const detail::Novelty& v) {
        rate = v.rate; n = std::min((long)v.band[0].size(), (long)(150 * rate));
        for (int c = 0; c < 4; c++) { raw[c].assign(v.band[c].begin(), v.band[c].begin() + n); double m = 0; for (float x : raw[c]) m += x / (double)n; z[c] = raw[c]; for (float& x : z[c]) { x -= (float)m; e0[c] += (double)x * x; } }
    }
    double ac(int c, double lag) const {
        const long i = (long)lag; const float f = (float)(lag - (double)i); if (i < 1 || i + 2 >= n || e0[c] < 1e-9) return 0; const float *e = z[c].data(), *p = e + i; double s = 0; const long m = n - i - 1;
        float acc[8] = {}; long k = 0; for (; k + 8 <= m; k += 8) for (int j = 0; j < 8; j++) acc[j] += e[k + j] * (p[k + j] * (1 - f) + p[k + j + 1] * f);
        for (float a : acc) s += a; for (; k < m; k++) s += e[k] * (p[k] * (1 - f) + p[k + 1] * f);
        return s / e0[c] * (double)n / (double)(n - i) * std::min(1.0, (double)(n - i) / (double)n * 1.6);
    }
    double comb(double bpm) const { const double L = 60 / bpm * rate; return ac(0, L) + .8 * ac(0, 2 * L) + .6 * ac(0, 4 * L) + .5 * ac(1, 2 * L); }
};
struct Candidate { double bpm = 0; float f[kFeatures] = {}; double score = 0; };
void describe(const Curves& cv, Candidate& c, double strongest) {
    const double L = 60 / c.bpm * cv.rate; int k = 0;
    for (int q = 0; q < 4; q++) for (double mul : { .25, 1.0 / 3, .5, 2.0 / 3, .75, 1.0, 4.0 / 3, 1.5, 2.0, 3.0, 4.0, 6.0, 8.0 }) { const double lag = L * mul; c.f[k++] = (float)std::max({ cv.ac(q, lag - 1), cv.ac(q, lag), cv.ac(q, lag + 1) }); }
    // the shape of the material: folded onto one beat (12 steps) and onto four beats (16 steps), starting at the strongest beat
    double fine[4][48] = {}; int cnt[48] = {};
    for (long i = 0; i < cv.n; i++) { double p = (double)i / (4 * L); p -= std::floor(p); const int j = (int)(p * 48 + .5) % 48; cnt[j]++; for (int q = 0; q < 4; q++) fine[q][j] += cv.raw[q][(size_t)i]; }
    for (int q = 0; q < 4; q++) { double mean = 0; for (int j = 0; j < 48; j++) { fine[q][j] /= std::max(1, cnt[j]); mean += fine[q][j] / 48; } for (double& v : fine[q]) v /= std::max(1e-6, mean); }
    int phase = 0; double top = -1; for (int p = 0; p < 12; p++) { double s = 0; for (int b = 0; b < 4; b++) s += fine[0][b * 12 + p] + fine[1][b * 12 + p]; if (s > top) { top = s; phase = p; } }
    int beat = 0; top = -1; for (int b = 0; b < 4; b++) { const double s = fine[1][b * 12 + phase]; if (s > top) { top = s; beat = b; } }
    const int start = beat * 12 + phase;
    for (int q = 0; q < 4; q++) for (int j = 0; j < 12; j++) { double s = 0; for (int b = 0; b < 4; b++) s += fine[q][(start + b * 12 + j) % 48] / 4; c.f[k++] = (float)std::min(3.0, s / 3); }
    for (int q = 0; q < 4; q++) for (int j = 0; j < 16; j++) c.f[k++] = (float)std::min(3.0, fine[q][(start + j * 3) % 48] / 3);
    const float l = (float)std::log2(c.bpm / 120); c.f[k++] = l; c.f[k++] = l * l; c.f[k++] = (float)(cv.comb(c.bpm) / std::max(1e-6, strongest)); c.f[k++] = (float)cv.comb(c.bpm);
}
std::vector<Candidate> candidates(const Curves& cv, double lo, double hi) {
    std::vector<std::pair<double, double>> grid[2];
    for (double t = 60; t <= 200; t += .5) { const double L = 60 / t * cv.rate; grid[0].push_back({ t, cv.ac(0, L) + .8 * cv.ac(0, 2 * L) + .6 * cv.ac(0, 4 * L) + .6 * cv.ac(0, .5 * L) }); grid[1].push_back({ t, cv.ac(1, L) + cv.ac(1, 2 * L) + .8 * cv.ac(1, 4 * L) }); }
    std::vector<double> bases;
    for (int g = 0; g < 2; g++) {
        std::vector<std::pair<double, double>> peaks; for (size_t i = 1; i + 1 < grid[g].size(); i++) if (grid[g][i].second > grid[g][i - 1].second && grid[g][i].second >= grid[g][i + 1].second) peaks.push_back({ grid[g][i].second, grid[g][i].first });
        std::sort(peaks.rbegin(), peaks.rend()); for (size_t i = 0; i < peaks.size() && i < (g ? 2u : 3u); i++) bases.push_back(peaks[i].second);
    }
    std::vector<Candidate> out;
    for (double base : bases) for (double r : { 1.0, .5, 2.0, 2.0 / 3, 1.5, .75, 4.0 / 3 }) {
        double t = base * r; if (t < lo - 1 || t > hi + 1) continue; bool near = false; for (auto& c : out) near |= std::abs(c.bpm / t - 1) < .03; if (near) continue;
        double top = cv.comb(t); for (double d : { .008, .004, .002, .001 }) { const double mid = t; for (double q : { mid * (1 - d), mid * (1 + d) }) { const double v = cv.comb(q); if (v > top) { top = v; t = q; } } }
        Candidate c; c.bpm = t; out.push_back(c);
    }
    double strongest = 0; for (auto& c : out) strongest = std::max(strongest, cv.comb(c.bpm));
    for (auto& c : out) describe(cv, c, strongest);
    return out;
}
void rank(std::vector<Candidate>& list) {
    for (auto& c : list) {
        float x[kFeatures]; for (int i = 0; i < kFeatures; i++) x[i] = (c.f[i] - kMean[i]) / kDev[i];
        double out = 0;
        for (int e = 0; e < kNets; e++) {
            float a[kHidden], h2[kHidden];
            for (int j = 0; j < kHidden; j++) { float v = kB1[e][j]; for (int i = 0; i < kFeatures; i++) v += kW1[e][j][i] * x[i]; a[j] = std::tanh(v); }
            for (int j = 0; j < kHidden; j++) { float v = kB2[e][j]; for (int i = 0; i < kHidden; i++) v += kW2[e][j][i] * a[i]; h2[j] = std::tanh(v); }
            for (int j = 0; j < kHidden; j++) out += kW3[e][j] * h2[j] / kNets;
        }
        c.score = out;
    }
    std::sort(list.begin(), list.end(), [](const Candidate& a, const Candidate& b) { return a.score > b.score; });
}
}

namespace detail {
std::vector<double> tempos(const Novelty& v, double lo, double hi, double seconds, float* sureness) {
    const Curves cv(v); if (cv.e0[0] < 1e-6) return {};
    auto list = candidates(cv, lo, hi); if (list.empty()) return {}; rank(list);
    double strongest = 0; for (auto& c : list) strongest = std::max(strongest, cv.comb(c.bpm)); if (strongest < .1) return {};   // nothing that repeats
    if (seconds < 16 && list[0].bpm >= 150)   // a short loop read that fast is usually a slower beat with busy hats: take the half unless the ranking is sure
        for (size_t i = 1; i < list.size(); i++) if (std::abs(list[i].bpm * 2 / list[0].bpm - 1) < .02 && list[0].score - list[i].score < 5) { std::swap(list[0], list[i]); break; }
    // a bare pulse read at half its rate: what comes between two beats is exactly what comes on them, and nothing else is there
    if (list[0].bpm >= 75 && list[0].bpm <= 90) {
        const double L = 60 / list[0].bpm * v.rate; constexpr int B = 48; bool twin = true, any = false; double fold[5][B] = {}, all[B] = {};
        for (int c = 0; c < 5; c++) { const Channel& e = c < 4 ? v.band[c] : v.thump; for (size_t i = 0; i < e.size(); i++) { double q = (double)i / L; q -= std::floor(q); fold[c][(int)(q * B) % B] += e[i]; } }
        for (int j = 0; j < B; j++) all[j] = fold[0][j];
        const int top = (int)(std::max_element(all, all + B) - all);
        for (int c = 0; c < 5; c++) {
            auto near = [&](int at) { double m = 0; for (int d = -3; d <= 3; d++) m += fold[c][(at + d + 2 * B) % B]; return m; };
            double total = 0; for (int j = 0; j < B; j++) total += fold[c][j]; const double a = near(top), b = near(top + B / 2);
            if (a + b < .25 * total) continue; any = true;
            twin &= std::min(a, b) > .85 * std::max(a, b) && a + b > .8 * total;
        }
        if (any && twin) { Candidate c = list[0]; c.bpm *= 2; list.insert(list.begin(), c); }
    }
    bool kicked = false;
    // one kick per beat says what the beat is: hits of the low end, evenly spaced over the whole song
    {
        const Channel& e = v.thump; const long n = (long)e.size(); std::vector<float> sorted(e); std::sort(sorted.begin(), sorted.end()); float top = 0; if (n > 100) top = sorted[(size_t)(n - 1 - n / 200)];
        std::vector<long> hit; for (long i = 1; i + 1 < n; i++) if (e[(size_t)i] > .5f * top && e[(size_t)i] >= e[(size_t)i - 1] && e[(size_t)i] >= e[(size_t)i + 1]) { if (!hit.empty() && i - hit.back() < (long)(.2 * v.rate)) { if (e[(size_t)i] > e[(size_t)hit.back()]) hit.back() = i; } else hit.push_back(i); }
        if (top > 0 && hit.size() >= 12 && hit.back() - hit.front() > n * 3 / 4) {
            std::vector<long> gap; for (size_t i = 1; i < hit.size(); i++) gap.push_back(hit[i] - hit[i - 1]); std::vector<long> g2(gap); std::nth_element(g2.begin(), g2.begin() + (long)g2.size() / 2, g2.end()); const double med = (double)g2[g2.size() / 2];
            double sum = 0; size_t even = 0; for (long g : gap) if (std::abs((double)g - med) <= std::max(2.0, .025 * med)) { sum += (double)g; even++; }
            if (even * 10 >= gap.size() * 9) {
                const double bpm = 60 * v.rate / (sum / (double)even), r = bpm / list[0].bpm;
                bool take = bpm >= 69.5 && bpm <= 180.5 && std::abs(r - 2) < .06;   // faster: there cannot be two kicks to a beat of this kind
                if (bpm >= 69.5 && bpm <= 180.5 && std::abs(r - .5) < .02) {        // slower: only if nothing like a snare sits between them
                    double on = 0, mid = 0; const Channel& m = v.band[2]; auto peak = [&](long at) { float q = 0; for (long k = std::max(0L, at - 3); k <= std::min(n - 1, at + 3); k++) q = std::max(q, m[(size_t)k]); return q; };
                    for (size_t i = 0; i + 1 < hit.size(); i++) { on += peak(hit[i]); mid += peak((hit[i] + hit[i + 1]) / 2); }
                    take = mid < .7 * on;
                }
                if (take) { Candidate c = list[0]; c.bpm = bpm; list.insert(list.begin(), c); }
                kicked = std::abs(bpm / list[0].bpm - 1) < .02;
            }
        }
    }
    if (sureness) { double top = -1e9; for (auto& c : list) top = std::max(top, c.score); double z = 0, half = 0; for (auto& c : list) { const double e = std::exp(c.score - top); z += e; const double r = c.bpm / list[0].bpm; if (std::abs(r - 2) < .04 || std::abs(r - .5) < .01) half += e; } sureness[0] = (float)(std::exp(list[0].score - top) / z); sureness[1] = (float)(half / z); sureness[2] = kicked; if (kicked) { sureness[0] = std::max(sureness[0], .95f); sureness[1] = 0; } }   // half or double is no question then
    double best = list[0].bpm;
    if (seconds < 40) { double q = 0, qe = .03; for (int beats : { 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64 }) { const double t = beats * 60 / seconds, err = std::abs(t / best - 1); if (err < qe) { qe = err; q = t; } } if (q > 0 && cv.comb(q) > cv.comb(best) * .6) best = q; }
    else {
        // beat matching needs better than .01 BPM: fit a comb over the whole file, where a small tempo error shows
        const Channel p = pulseCurve(v); const Grid g = combFit(p, v.rate, best, .008, 0, -1); if (g.period > 0) best = 60 / g.period;
        if (std::abs(best - std::round(best)) < .03) best = std::round(best);   // produced music is almost always on a whole number
    }
    const double scale = best / list[0].bpm; std::vector<double> out { std::round(best * 1000) / 1000 };
    for (size_t i = 1; i < list.size() && out.size() < 4; i++) out.push_back(std::round(list[i].bpm * 100) / 100);
    for (double r : { .5, 2.0 }) { const double t = list[0].bpm * scale * r; bool have = false; for (double o : out) have |= std::abs(o / t - 1) < .03; if (!have && t >= 40 && t <= 300) out.push_back(std::round(t * 100) / 100); }
    return out;
}
}

std::vector<double> tempoCandidates(const Sample& b, double lo, double hi) {
    const double dur = b.seconds(); if (dur < .8) return {};
    { float lo = 1e9f, hi = -1e9f; for (float q : b.ch[0]) { lo = std::min(lo, q); hi = std::max(hi, q); } if (!(hi - lo > 1e-4f)) return {}; }   // a constant level is silence
    detail::Novelty v; detail::novelty(b, v, -1, {});
    return detail::tempos(v, lo, hi, dur);
}
double matchingTempo(const std::vector<double>& list, double project) {
    if (list.empty() || list[0] <= 0 || project <= 0) return 0;
    double pick = list[0];   // only half and double are other readings of the same beat; 2/3 and the like would not stay in time
    for (double v : list) if ((std::abs(v / list[0] - .5) < .01 || std::abs(v / list[0] - 2) < .04) && std::abs(std::log2(v / project)) < std::abs(std::log2(pick / project))) pick = v;
    return pick;
}
double detectBpm(const Sample& b, double lo, double hi) { const auto c = tempoCandidates(b, lo, hi); return c.empty() ? 0 : c[0]; }

namespace detail {
double attackAt(const Sample& s, double t, double radius, float* strength) {
    const double sr = s.sampleRate; const long n = s.frames(), hop = std::max(1L, rnd(sr * .0005)), a = rnd((t - radius) * sr), count = std::max(8L, rnd(2 * radius * sr) / hop), lead = 8;
    const float *l = s.left(), *r = s.right();
    std::vector<double> h((size_t)(count + lead), 0), e((size_t)(count + lead), 0);
    for (long j = 0; j < count + lead; j++) { const long from = a + (j - lead) * hop; double v = 0; for (long i = from; i < from + hop; i++) if (i > 0 && i < n) { const double x = .5 * (l[i] + r[i]), d = x - .5 * (l[i - 1] + r[i - 1]); v += std::abs(x) * .5 + std::abs(d) * 2; } h[(size_t)j] = v / (double)hop; }
    for (long j = 3; j < count + lead; j++) e[(size_t)j] = .25 * (h[(size_t)j] + h[(size_t)j - 1] + h[(size_t)j - 2] + h[(size_t)j - 3]);   // 2 ms
    long best = -1; double rise = 0, mx = 0; for (long j = lead; j < count + lead; j++) { const double d = e[(size_t)j] - e[(size_t)j - 4]; mx = std::max(mx, e[(size_t)j]); if (d > rise) { rise = d; best = j; } }
    if (strength) *strength = mx > 1e-5 ? (float)(rise / mx) : 0.f;
    if (best < 0) return t;
    long j = best; const double base = e[(size_t)std::max(3L, best - 6)], level = base + .2 * (e[(size_t)best] - base); while (j > 3 && e[(size_t)j] > level) j--;
    return (double)(a + (j - lead + 1) * hop) / sr;
}
namespace {
/** magnitude spectra of a copy decimated to about 11 kHz, the bins under `top` Hz only */
struct Frames { double rate = 0, step = 0; int n = 0, bins = 0; std::vector<Channel> f; };
Frames frames(const Sample& b, int n, int hop, double top) {
    const Mono x(b, 11025); Frames s; s.rate = x.rate(); s.n = n; s.step = hop / s.rate; s.bins = std::min(n / 2, (int)(top * n / s.rate) + 2);
    const auto w = hann(n); const Fft fft(n); std::vector<std::complex<float>> z((size_t)n);
    const long count = std::max(1L, (x.n + hop - 1) / hop), stride = std::max(1L, count / 8000);
    s.step *= (double)stride;
    for (long f = 0; f < count; f += stride) {
        for (int i = 0; i < n; i++) z[(size_t)i] = (float)(x[f * hop - n / 2 + i] * w[(size_t)i]);
        fft.forward(z.data()); Channel m((size_t)s.bins); for (int k = 0; k < s.bins; k++) m[(size_t)k] = std::abs(z[(size_t)k]); s.f.push_back(std::move(m));
    }
    return s;
}
}

std::vector<Beat> beatFeatures(const Sample& b, const Novelty& v, const std::vector<double>& times) {
    std::vector<Beat> out(times.size() > 1 ? times.size() - 1 : 0); if (out.empty()) return out;
    const Frames sp = frames(b, 2048, 512, 5400); const long nf = (long)sp.f.size(); const double hz = sp.rate / sp.n;
    std::vector<int> pc((size_t)sp.bins, -1); for (int k = 1; k < sp.bins; k++) { const double f = k * hz; if (f > 55 && f < 2100) pc[(size_t)k] = (int)std::lround(12 * std::log2(f / 440) + 69 + 1200) % 12; }
    for (size_t i = 0; i < out.size(); i++) {
        Beat& o = out[i]; const long a = std::clamp(rnd(times[i] / sp.step + .5), 0L, nf - 1), z = std::clamp(rnd(times[i + 1] / sp.step - .5), a + 1, nf);
        double lo = 0, md = 0, hi = 0;
        for (long f = a; f < z; f++) { const auto& m = sp.f[(size_t)f];
            for (int k = 1; k < sp.bins; k++) { const double p = (double)m[(size_t)k] * m[(size_t)k], fq = k * hz; (fq < 160 ? lo : fq < 2000 ? md : hi) += p;
                if (f >= a + (z - a) / 3 && pc[(size_t)k] >= 0 && k + 1 < sp.bins && m[(size_t)k] > m[(size_t)k - 1] && m[(size_t)k] >= m[(size_t)k + 1]) { const float w = std::sqrt(m[(size_t)k]); (fq < 260 ? o.bass : o.chroma)[pc[(size_t)k]] += w; } } }
        {   // bass between the kicks: the quietest low end in the back half of the beat
            const double len0 = times[i + 1] - times[i]; const long x = std::clamp(rnd((times[i] + .45 * len0) / sp.step), 0L, nf - 1), y = std::clamp(rnd((times[i] + .85 * len0) / sp.step), x, nf - 1); double q = 1e30;
            for (long f = x; f <= y; f++) { double e = 0; for (int k = 2; k * hz < 160; k++) e += (double)sp.f[(size_t)f][(size_t)k] * sp.f[(size_t)f][(size_t)k]; q = std::min(q, e); }
            o.sub = (float)std::log10(q + 1e-3); }
        const double c = (double)(z - a); o.low = (float)std::log10(lo / c + 1e-3); o.mid = (float)std::log10(md / c + 1e-3); o.high = (float)std::log10(hi / c + 1e-3);
        const double len = times[i + 1] - times[i];
        auto peak = [&](int band, double from, double to) { const Channel& e = v.band[band]; const long x = std::clamp(rnd(from * v.rate), 0L, (long)e.size()), y = std::clamp(rnd(to * v.rate) + 1, x, (long)e.size()); float m = 0; for (long q = x; q < y; q++) m = std::max(m, e[(size_t)q]); return m; };
        o.kick = peak(1, times[i] - .03, times[i] + .04); o.snare = peak(2, times[i] - .03, times[i] + .04); o.hat = peak(3, times[i] - .03, times[i] + .04);
        for (int q = 0; q < 4; q++) { const Channel& e = v.band[1]; (void)e; o.kickIn += peak(1, times[i] + q * len / 4 - .02, times[i] + q * len / 4 + .03) / 4; o.hitIn += peak(0, times[i] + q * len / 4 - .02, times[i] + q * len / 4 + .03) / 4; }
    }
    return out;
}
namespace {
double chromaDist(const std::vector<Beat>& b, long a, long m, long z) {
    double x[24] = {}, y[24] = {};
    for (long i = std::max(0L, a); i < std::min((long)b.size(), z); i++) { double* d = i < m ? x : y; for (int k = 0; k < 12; k++) { d[k] += b[(size_t)i].chroma[k]; d[12 + k] += b[(size_t)i].bass[k]; } }
    double sum = 0; for (int part = 0; part < 2; part++) { double s = 0, p = 0, q = 0; for (int k = part * 12; k < part * 12 + 12; k++) { s += x[k] * y[k]; p += x[k] * x[k]; q += y[k] * y[k]; } if (p > 0 && q > 0) sum += 1 - s / std::sqrt(p * q); }
    return sum;
}
}
/** how different the material is before and after beat i (w beats each): chords, level of the three bands, drums */
double changeAt(const std::vector<Beat>& b, long i, int w) {
    const long n = (long)b.size(); if (i <= 0 || i >= n) return 0;
    double a[5] = {}, z[5] = {}; long na = 0, nz = 0;
    for (long j = std::max(0L, i - w); j < std::min(n, i + w); j++) { const Beat& q = b[(size_t)j]; double* d = j < i ? a : z; (j < i ? na : nz)++; d[0] += q.low; d[1] += q.mid; d[2] += q.high; d[3] += q.kickIn; d[4] += q.hitIn; }
    if (!na || !nz) return 0;
    double s = chromaDist(b, i - w, i, i + w);
    for (int k = 0; k < 3; k++) s += .5 * std::min(2.0, std::abs(a[k] / (double)na - z[k] / (double)nz));
    for (int k = 3; k < 5; k++) { const double x = a[k] / (double)na, y = z[k] / (double)nz; s += std::abs(x - y) / (x + y + .1); }
    return s;
}
std::vector<std::array<float, kBarFeatures>> barFeatures(const std::vector<Beat>& b, int sig) {
    const long n = (long)b.size(); std::vector<std::array<float, kBarFeatures>> out((size_t)sig); for (auto& a : out) a.fill(0);
    if (sig < 2 || n < sig * 2) return out;
    constexpr int V = 11; std::vector<std::array<double, V>> v((size_t)n);
    auto bassDist = [&](long i, int w) { double x[12] = {}, y[12] = {}, s = 0, p = 0, q = 0; for (long j = std::max(0L, i - w); j < std::min(n, i + w); j++) for (int k = 0; k < 12; k++) (j < i ? x : y)[k] += b[(size_t)j].bass[k]; for (int k = 0; k < 12; k++) { s += x[k] * y[k]; p += x[k] * x[k]; q += y[k] * y[k]; } return p > 0 && q > 0 ? 1 - s / std::sqrt(p * q) : 0.0; };
    for (long i = 0; i < n; i++) {
        const Beat& o = b[(size_t)i]; auto& f = v[(size_t)i];
        f = { i ? chromaDist(b, i - 2, i, i + 2) : 0, i >= 4 && i + 4 <= n ? chromaDist(b, i - 4, i, i + 4) : 0, i ? bassDist(i, 2) : 0, i >= 4 && i + 4 <= n ? changeAt(b, i, 4) : 0, i >= 8 && i + 8 <= n ? changeAt(b, i, 8) : 0,
              o.kick, o.snare, o.hat, i ? std::max(0.f, o.low - b[(size_t)i - 1].low) : 0, i ? std::abs(o.sub - b[(size_t)i - 1].sub) : 0, o.hitIn };
    }
    for (int k = 0; k < V; k++) { double m = 0; for (auto& f : v) m += f[(size_t)k] / (double)n; for (auto& f : v) f[(size_t)k] = std::min(6.0, f[(size_t)k] / std::max(m, 1e-6)); }
    std::vector<std::array<double, V>> mean((size_t)sig); std::vector<double> cnt((size_t)sig, 0); for (auto& a : mean) a.fill(0);
    for (long i = 0; i < n; i++) { const int p = (int)(i % sig); cnt[(size_t)p]++; for (int k = 0; k < V; k++) mean[(size_t)p][(size_t)k] += v[(size_t)i][(size_t)k]; }
    for (int p = 0; p < sig; p++) for (int k = 0; k < V; k++) mean[(size_t)p][(size_t)k] /= std::max(1.0, cnt[(size_t)p]);
    for (int p = 0; p < sig; p++) {   // the value on this beat, and on the other three of the bar
        auto& f = out[(size_t)p]; int q = 0;
        for (int k = 0; k < V; k++) f[(size_t)q++] = (float)mean[(size_t)p][(size_t)k];
        for (int k : { 0, 1, 5, 6, 8 }) for (int d = 1; d < 4; d++) f[(size_t)q++] = (float)mean[(size_t)((p + d * sig / 4) % sig)][(size_t)k];
    }
    return out;
}
int barPhase(const std::vector<Beat>& b, int sig, double startPrior) {
    if (sig < 2 || b.size() < (size_t)sig * 2) return 0;
    const auto f = barFeatures(b, sig); int pick = 0; double best = -1e9;
    for (int p = 0; p < sig; p++) { double s = p == 0 ? startPrior : 0; for (int k = 0; k < kBarFeatures; k++) s += kBar[k] * f[(size_t)p][(size_t)k]; if (s > best) { best = s; pick = p; } }
    return pick;
}
/** material that sounds from the very first moment usually starts on the one */
double startPrior(const Sample& b, double first, double period) {
    if (first > .06 || first < -.03) return 0;
    auto rms = [&](double from, double to) { const long a = std::clamp(rnd(from * b.sampleRate), 0L, (long)b.frames()), z = std::clamp(rnd(to * b.sampleRate), a, (long)b.frames()); double s = 0; for (long i = a; i < z; i++) s += (double)b.left()[i] * b.left()[i]; return std::sqrt(s / (double)std::max(1L, z - a)); };
    const double all = rms(0, std::min(b.seconds(), 30.0)); if (rms(0, .06) < .3 * all) return 0;
    return b.seconds() < period * 34 ? 14.0 : 2.5;
}

/* ---- which point between two beats is the beat: kick, snare, bass and chord changes over the whole song ---- */
namespace {
constexpr int kPhaseCurves = 9;
struct Events {   // onset curves, each with its own rate; value at a time = the largest within +-25 ms
    std::array<Channel, kPhaseCurves> c; std::array<double, kPhaseCurves> rate {}, mean {};
    Channel chroma, bass; double step = 0; long frames = 0;    // 12 per frame
    float at(int k, double t) const { const Channel& e = c[(size_t)k]; const long n = (long)e.size(), a = std::clamp((long)std::floor((t - .025) * rate[(size_t)k] + .5), 0L, n), z = std::clamp((long)std::floor((t + .025) * rate[(size_t)k] + .5) + 1, a, n); float m = 0; for (long i = a; i < z; i++) m = std::max(m, e[(size_t)i]); return m; }
};
struct Biquad {   // RBJ low / high pass, run twice for a steeper slope
    double b0, b1, b2, a1, a2, z1[2] = {}, z2[2] = {};
    Biquad(bool high, double f, double sr) { const double w = 2 * kPiD * std::min(f, .45 * sr) / sr, al = std::sin(w) / 1.414, cw = std::cos(w), a0 = 1 + al; b0 = (high ? 1 + cw : 1 - cw) / 2 / a0; b1 = (high ? -(1 + cw) : 1 - cw) / a0; b2 = b0; a1 = -2 * cw / a0; a2 = (1 - al) / a0; }
    double run(double x) { for (int k = 0; k < 2; k++) { const double y = b0 * x + z1[k]; z1[k] = b1 * x - a1 * y + z2[k]; z2[k] = b2 * x - a2 * y; x = y; } return x; }
};
Events eventsOf(const Sample& s, const Novelty& v) {
    Events ev;
    for (int k = 0; k < 4; k++) { ev.c[(size_t)k] = v.band[k]; ev.rate[(size_t)k] = v.rate; }
    ev.c[4] = v.thump; ev.rate[4] = v.rate;
    const Mono x(s, 22050); const double sr = x.rate(); const long hop = std::max(1L, rnd(sr / 200)), n = std::max(1L, x.n / hop); const double er = sr / (double)hop;
    Biquad kickL(false, 110, sr), lowH(true, 45, sr), lowL(false, 250, sr), snH(true, 180, sr), snL(false, 450, sr), noH(true, 2000, sr), noL(false, 6000, sr), hatH(true, 7500, sr);
    std::array<Channel, 5> env; for (auto& e : env) e.assign((size_t)n, 0);
    for (long i = 0; i < n; i++) {
        double e[5] = {};
        for (long j = i * hop; j < (i + 1) * hop; j++) { const double q = x[j]; const double a = kickL.run(q), b = lowL.run(lowH.run(q)), c = snL.run(snH.run(q)), d = noL.run(noH.run(q)), h = hatH.run(q); e[0] += a * a; e[1] += b * b; e[2] += c * c; e[3] += d * d; e[4] += h * h; }
        for (int k = 0; k < 5; k++) env[(size_t)k][(size_t)i] = (float)std::sqrt(e[k] / (double)hop);
    }
    auto smooth = [&](Channel& d, int w) { Channel o(d.size()); double sum = 0; for (long i = 0; i < n; i++) { sum += d[(size_t)i]; if (i >= w) sum -= d[(size_t)(i - w)]; o[(size_t)i] = (float)(sum / w); } d.swap(o); };
    auto rise = [&](const Channel& d, int back) { Channel o((size_t)n, 0.f); for (long i = 0; i < n; i++) o[(size_t)i] = std::max(0.f, d[(size_t)i] - (i >= back ? d[(size_t)(i - back)] : 0.f)); return o; };
    Channel k0 = env[0]; smooth(k0, 4); ev.c[5] = rise(k0, 4);
    Channel body = env[2], noise = env[3]; smooth(body, 3); smooth(noise, 2); const Channel rb = rise(body, 3), rn = rise(noise, 3);
    ev.c[6].assign((size_t)n, 0); for (long i = 0; i < n; i++) ev.c[6][(size_t)i] = std::sqrt(rb[(size_t)i] * rn[(size_t)i]);   // a snare has body and noise at once
    Channel h0 = env[4]; smooth(h0, 2); ev.c[7] = rise(h0, 3);
    Channel lo = env[1]; smooth(lo, 6); ev.c[8].assign((size_t)n, 0);   // a bass note that starts and stays
    { std::vector<double> sum((size_t)n + 1, 0); for (long i = 0; i < n; i++) sum[(size_t)i + 1] = sum[(size_t)i] + lo[(size_t)i]; auto mean = [&](long a, long z) { a = std::clamp(a, 0L, n); z = std::clamp(z, a, n); return z > a ? (sum[(size_t)z] - sum[(size_t)a]) / (double)(z - a) : 0.0; };
      const long p0 = (long)(.02 * er), p1 = (long)(.18 * er), m0 = (long)(.11 * er); for (long i = 0; i < n; i++) ev.c[8][(size_t)i] = (float)std::max(0.0, mean(i + p0, i + p1) - mean(i - m0, i)); }
    for (int k = 5; k < kPhaseCurves; k++) ev.rate[(size_t)k] = er;
    for (int k = 0; k < kPhaseCurves; k++) { double m = 0; for (float q : ev.c[(size_t)k]) m += q; ev.mean[(size_t)k] = std::max(1e-9, m / (double)std::max<size_t>(1, ev.c[(size_t)k].size())); }
    const Frames sp = frames(s, 4096, 512, 2200); ev.step = sp.step; ev.frames = (long)sp.f.size(); ev.chroma.assign((size_t)ev.frames * 12, 0); ev.bass.assign((size_t)ev.frames * 12, 0);
    const double hz = sp.rate / sp.n;
    for (long f = 0; f < ev.frames; f++) { const auto& m = sp.f[(size_t)f]; for (int k = 2; k + 1 < sp.bins; k++) { const double fq = k * hz; if (fq < 45 || fq > 2100 || m[(size_t)k] <= m[(size_t)k - 1] || m[(size_t)k] < m[(size_t)k + 1]) continue; const int pc = (int)std::lround(12 * std::log2(fq / 440) + 69 + 1200) % 12; (fq < 250 ? ev.bass : ev.chroma)[(size_t)(f * 12 + pc)] += std::sqrt(m[(size_t)k]); } }
    return ev;
}
/** how much the notes change from one beat to the next, and how much within a beat, for beats starting at the given times */
void harmony(const Events& ev, const Channel& chroma, const std::vector<double>& t, float* out3) {
    auto sum = [&](double from, double to, float* c) { for (int i = 0; i < 12; i++) c[i] = 0; const long a = std::clamp((long)std::ceil(from / ev.step), 0L, ev.frames), z = std::clamp((long)std::floor(to / ev.step) + 1, a, ev.frames); for (long f = a; f < z; f++) for (int i = 0; i < 12; i++) c[i] += chroma[(size_t)(f * 12 + i)]; };
    auto dist = [](const float* x, const float* y) { double s = 0, p = 0, q = 0; for (int i = 0; i < 12; i++) { s += x[i] * y[i]; p += x[i] * x[i]; q += y[i] * y[i]; } return p > 0 && q > 0 ? 1 - s / std::sqrt(p * q) : 0.0; };
    double change = 0, within = 0, four[4] = {}; long n = 0; float prev[12] = {};
    for (size_t i = 0; i + 1 < t.size(); i++) {
        const double len = t[i + 1] - t[i]; float now[12], a[12], b[12];
        sum(t[i] + .2 * len, t[i] + .85 * len, now); sum(t[i] + .15 * len, t[i] + .45 * len, a); sum(t[i] + .55 * len, t[i] + .85 * len, b);
        if (i) { const double d = dist(prev, now); change += d; four[i % 4] += d; n++; }
        within += dist(a, b); std::copy(now, now + 12, prev);
    }
    const double m = change / (double)std::max(1L, n);
    out3[0] = (float)(m * 4); out3[1] = (float)(within / (double)std::max<size_t>(1, t.size()) * 4); out3[2] = m > 1e-6 ? (float)std::min(4.0, *std::max_element(four, four + 4) / (double)std::max(1L, n) * 4 / m) / 2 : 0.f;
}
}

std::vector<PhaseCand> phaseCandidates(const Sample& s, const Novelty& v, const std::vector<double>& beats) {
    std::vector<PhaseCand> out; const size_t n = beats.size(); if (n < 4) return out;
    const Events ev = eventsOf(s, v); const double dur = s.seconds();
    auto len = [&](size_t i) { return i + 1 < n ? beats[i + 1] - beats[i] : beats[i] - beats[i - 1]; };
    const double T = (beats.back() - beats.front()) / (double)(n - 1);
    // where could the beat be: the peaks of each curve folded onto one beat
    constexpr int B = 96; const Channel pulse = pulseCurve(v);
    auto fold = [&](const Channel& e, double rate) { std::array<double, B> h {}; for (size_t i = 0; i < n; i++) for (int j = 0; j < B; j++) { const long q = rnd((beats[i] + len(i) * j / B) * rate); if (q >= 0 && q < (long)e.size()) h[(size_t)j] += e[(size_t)q]; } std::array<double, B> o {}; for (int j = 0; j < B; j++) o[(size_t)j] = .25 * h[(size_t)((j + B - 1) % B)] + .5 * h[(size_t)j] + .25 * h[(size_t)((j + 1) % B)]; return o; };
    const auto whole = fold(pulse, v.rate); const double wholeTop = std::max(1e-9, *std::max_element(whole.begin(), whole.end()));
    std::vector<double> offs; const double apart = std::max(.04, .035 / T);
    auto add = [&](double o) { o -= std::floor(o); for (double q : offs) { double d = std::abs(o - q); d = std::min(d, 1 - d); if (d < apart) return; } if (offs.size() < 10) offs.push_back(o); };
    auto peaks = [&](const std::array<double, B>& h, int count) { std::vector<std::pair<double, int>> p; for (int j = 0; j < B; j++) if (h[(size_t)j] > h[(size_t)((j + B - 1) % B)] && h[(size_t)j] >= h[(size_t)((j + 1) % B)]) p.push_back({ h[(size_t)j], j }); std::sort(p.rbegin(), p.rend()); for (int i = 0; i < count && i < (int)p.size(); i++) { const int j = p[(size_t)i].second; const double a = h[(size_t)((j + B - 1) % B)], m = h[(size_t)j], c = h[(size_t)((j + 1) % B)], d = a - 2 * m + c; add((j + (d < -1e-12 ? std::clamp(.5 * (a - c) / d, -.5, .5) : 0)) / (double)B); } };
    peaks(whole, 2); const double first = offs.empty() ? 0 : offs[0];
    peaks(fold(ev.c[5], ev.rate[5]), 2); peaks(fold(ev.c[6], ev.rate[6]), 2); add(first + .5); peaks(fold(ev.c[8], ev.rate[8]), 1); peaks(fold(ev.c[4], ev.rate[4]), 2); add(first + .25); add(first + .75);
    const bool loud = startPrior(s, 0, T) > 0; const double zero = -beats.front() / T - std::floor(-beats.front() / T); if (loud) add(zero);
    // describe each
    std::vector<std::array<std::array<float, 3>, kPhaseCurves>> raw(offs.size());
    std::vector<std::vector<double>> times(offs.size());
    for (size_t c = 0; c < offs.size(); c++) {
        for (size_t i = 0; i < n; i++) { const double t = beats[i] + offs[c] * len(i); if (t > -.02 && t < dur - .02) times[c].push_back(t); }
        for (int k = 0; k < kPhaseCurves; k++) {
            double sum = 0, hits = 0, part[2] = {}; long m = 0;
            for (size_t i = 0; i < times[c].size(); i++) { const float q = ev.at(k, times[c][i]); sum += q; part[i & 1] += q; hits += q > 2 * ev.mean[(size_t)k]; m++; }
            m = std::max(1L, m);
            raw[c][(size_t)k] = { (float)(sum / (double)m), (float)(hits / (double)m), (float)(std::abs(part[0] - part[1]) / (part[0] + part[1] + 1e-9)) };
        }
    }
    for (size_t c = 0; c < offs.size(); c++) {
        PhaseCand pc; pc.offset = offs[c]; int q = 0;
        for (int k = 0; k < kPhaseCurves; k++) {
            float top = 1e-9f, topHits = 0; for (auto& r : raw) { top = std::max(top, r[(size_t)k][0]); topHits = std::max(topHits, r[(size_t)k][1]); }
            double opposite = 0; { double a = 0, b = 0; for (size_t i = 0; i < times[c].size(); i += 2) { a += ev.at(k, times[c][i]); b += ev.at(k, times[c][i] + .5 * T); } opposite = a / (a + b + 1e-9); }
            pc.f[(size_t)q++] = raw[c][(size_t)k][0] / top;
            pc.f[(size_t)q++] = (float)std::min(3.0, raw[c][(size_t)k][0] / ev.mean[(size_t)k] / 3);
            pc.f[(size_t)q++] = raw[c][(size_t)k][1];
            pc.f[(size_t)q++] = raw[c][(size_t)k][2];
            pc.f[(size_t)q++] = (float)opposite;
        }
        harmony(ev, ev.chroma, times[c], &pc.f[(size_t)q]); q += 3;
        harmony(ev, ev.bass, times[c], &pc.f[(size_t)q]); q += 3;
        const int j = (int)(offs[c] * B) % B; pc.f[(size_t)q++] = (float)(whole[(size_t)j] / wholeTop);
        double d = std::abs(offs[c] - first); d = std::min(d, 1 - d);
        pc.f[(size_t)q++] = c == 0 ? 1.f : 0.f; pc.f[(size_t)q++] = std::abs(d - .5) < .06 ? 1.f : 0.f;
        double z = std::abs(offs[c] - zero); z = std::min(z, 1 - z); pc.f[(size_t)q++] = loud && z < apart ? 1.f : 0.f;
        out.push_back(pc);
    }
    return out;
}

PhaseChoice choosePhase(const std::vector<PhaseCand>& c) {
    PhaseChoice out; if (c.empty()) return out;
    std::vector<double> sc(c.size(), 0);
    for (size_t i = 0; i < c.size(); i++) {
        float x[kPhaseFeatures]; for (int k = 0; k < kPhaseFeatures; k++) x[k] = (c[i].f[(size_t)k] - kPMean[k]) / kPDev[k];
        for (int e = 0; e < kPhaseNets; e++) {
            float a[kPhaseHidden], h[kPhaseHidden];
            for (int j = 0; j < kPhaseHidden; j++) { float v = kPB1[e][j]; for (int k = 0; k < kPhaseFeatures; k++) v += kPW1[e][j][k] * x[k]; a[j] = std::tanh(v); }
            for (int j = 0; j < kPhaseHidden; j++) { float v = kPB2[e][j]; for (int k = 0; k < kPhaseHidden; k++) v += kPW2[e][j][k] * a[k]; h[j] = std::tanh(v); }
            for (int j = 0; j < kPhaseHidden; j++) sc[i] += kPW3[e][j] * h[j] / kPhaseNets;
        }
    }
    const size_t best = (size_t)(std::max_element(sc.begin(), sc.end()) - sc.begin()); double z = 0; for (double v : sc) z += std::exp(v - sc[best]);
    out.offset = c[best].offset; out.prob = (float)(1 / z);
    for (size_t i = 0; i < c.size(); i++) { double d = std::abs(c[i].offset - out.offset); d = std::min(d, 1 - d); if (d > .12) out.other = std::max(out.other, (float)(std::exp(sc[i] - sc[best]) / z)); }
    return out;
}
double snapTimes(const Sample& s, std::vector<double>& times, double* shift) {
    const double dur = s.seconds(); std::vector<double> dev; const size_t step = std::max<size_t>(1, times.size() / 600);
    size_t asked = 0;
    for (size_t i = 0; i < times.size(); i += step) { const double t = times[i]; if (t < -.01 || t > dur - .02) continue; asked++; float st = 0; const double a = attackAt(s, t, .035, &st); if (st > .25f && std::abs(a - t) < .032) dev.push_back(a - t); }
    if (shift) *shift = 0;
    if (dev.size() < 4) return 0;
    std::sort(dev.begin(), dev.end());
    // the densest cluster, the earlier one of two alike: what comes after the beat (flams, swells, echoes) is later, not earlier
    size_t at = 0, most = 0; for (size_t i = 0, j = 0; i < dev.size(); i++) { while (j < dev.size() && dev[j] - dev[i] < .012) j++; if (j - i > most + most / 8) { most = j - i; at = i; } }
    double sum = 0; for (size_t i = at; i < at + most; i++) sum += dev[i];
    const double off = sum / (double)most; for (double& t : times) t += off; if (shift) *shift = off;
    return (double)most / (double)std::max<size_t>(1, asked);
}

/* ---- key: harmonic peaks of long frames, percussion suppressed, tuning removed; a small linear scorer over the 24 keys ---- */
KeyProfile keyProfile(const Sample& b) {
    KeyProfile out; if (b.frames() < 2) return out;
    const Frames sp = frames(b, 8192, 2048, 2200); const long nf = (long)sp.f.size(); const double hz = sp.rate / sp.n;
    const int k0 = std::max(2, (int)(50 / hz)), k1 = sp.bins - 2;
    struct Peak { float note, w; int frame; }; std::vector<Peak> peaks; std::vector<float> med, frameMax((size_t)nf, 0);
    float loudest = 0; for (long f = 0; f < nf; f++) { for (int k = k0; k <= k1; k++) frameMax[(size_t)f] = std::max(frameMax[(size_t)f], sp.f[(size_t)f][(size_t)k]); loudest = std::max(loudest, frameMax[(size_t)f]); }
    double tx = 0, ty = 0;
    for (long f = 0; f < nf; f++) {
        const auto& m = sp.f[(size_t)f]; const float mx = frameMax[(size_t)f]; if (mx < loudest * .02f || mx < 1e-2f) continue;
        for (int k = k0; k <= k1; k++) {
            float v = m[(size_t)k]; if (v < mx * .05f || v <= m[(size_t)k - 1] || v < m[(size_t)k + 1]) continue;
            float around = 0; int cnt = 0; for (int j = std::max(1, k - 12); j <= std::min(sp.bins - 1, k + 12); j++) { around += m[(size_t)j]; cnt++; } if (v < 2.2f * around / (float)cnt) continue;
            // a note lasts, a drum hit does not: compare with the median over time
            med.clear(); for (long j = std::max(0L, f - 3); j <= std::min(nf - 1, f + 3); j++) med.push_back(std::max({ sp.f[(size_t)j][(size_t)k - 1], sp.f[(size_t)j][(size_t)k], sp.f[(size_t)j][(size_t)k + 1] }));
            std::nth_element(med.begin(), med.begin() + (long)med.size() / 2, med.end()); const float h = med[med.size() / 2], keep = std::min(1.f, h / v); if (keep < .25f) continue;
            const double a = std::log(m[(size_t)k - 1] + 1e-9), c = std::log(m[(size_t)k + 1] + 1e-9), mid = std::log(v + 1e-9), d = a - 2 * mid + c, off = d < -1e-9 ? std::clamp(.5 * (a - c) / d, -.5, .5) : 0;
            const double note = 69 + 12 * std::log2((k + off) * hz / 440); const float w = std::sqrt(v / mx) * keep * keep;
            peaks.push_back({ (float)note, w, (int)f }); const double ph = 2 * kPiD * (note - std::floor(note)); tx += w * std::cos(ph); ty += w * std::sin(ph);
        }
    }
    if (peaks.empty()) return out;
    const double tune = std::atan2(ty, tx) / (2 * kPiD);
    double all = 0, bsum = 0, tsum = 0;
    for (size_t i = 0; i < peaks.size();) {
        const int f = peaks[i].frame; double c[12] = {}, low[12] = {}, sum = 0, ls = 0;
        for (; i < peaks.size() && peaks[i].frame == f; i++) { const double q = peaks[i].note - tune; const long r = rnd(q); const double g = peaks[i].w * std::max(0.0, 1 - 2 * std::abs(q - (double)r)); const int pc = (int)(((r % 12) + 12) % 12);
            if (q < 52) { low[pc] += g; ls += g; } c[pc] += g * (q > 84 ? .5 : 1.0); sum += g * (q > 84 ? .5 : 1.0); }
        if (sum <= 0) continue;
        const double wt = std::sqrt(sum); for (int k = 0; k < 12; k++) { out.chroma[k] += (float)(c[k] / sum * wt); if (ls > 0) out.bass[k] += (float)(low[k] / ls * wt * .7); } all += wt; if (ls > 0) bsum += wt * .7;
        // which triad sounds here
        double tri[24], mean = 0, tn = 0; for (int k = 0; k < 12; k++) mean += c[k] / 12; for (int k = 0; k < 12; k++) tn += (c[k] - mean) * (c[k] - mean); if (tn <= 0) continue;
        double top = -1; for (int t = 0; t < 24; t++) { const int r = t % 12; tri[t] = (c[r] + .8 * c[(r + (t < 12 ? 4 : 3)) % 12] + .9 * c[(r + 7) % 12] - 2.7 * mean + .3 * low[r] * (ls > 0 ? sum / ls : 0)) / std::sqrt(tn * 2.45 * .75); top = std::max(top, tri[t]); }
        double z = 0; for (double& v : tri) { v = std::exp(12 * (v - top)); z += v; }
        for (int t = 0; t < 24; t++) (t < 12 ? out.major[t] : out.minor[t - 12]) += (float)(tri[t] / z * wt); tsum += wt;
    }
    if (all <= 0) return out;
    for (int k = 0; k < 12; k++) { out.chroma[k] /= (float)all; if (bsum > 0) out.bass[k] /= (float)bsum; if (tsum > 0) { out.major[k] /= (float)tsum; out.minor[k] /= (float)tsum; } }
    out.ok = true; return out;
}
}

#include "keysure.h"
namespace detail {
float keySureness(const Key& k) { if (k.root < 0) return 0.f; const double p = std::clamp((double)k.confidence, 1e-4, 1 - 1e-4); return (float)(1 / (1 + std::exp(-(kKeySure[0] + kKeySure[1] * std::log(p / (1 - p)) + kKeySure[2] * p)))); }
}
Key detectKey(const Sample& b) {
    Key out; const detail::KeyProfile p = detail::keyProfile(b); if (!p.ok) return out;
    double mean = 0; for (float x : p.chroma) mean += x / 12; double var = 0; for (float x : p.chroma) var += (x - mean) * (x - mean); if (var < 1e-6) return out;
    // two readings: the profile of the key on what sounds and what the bass plays, and on top of it the trained scorer
    static const double kMaj[12] = { 5.0, 1.8, 3.2, 1.8, 4.3, 3.7, 1.8, 4.6, 1.8, 3.2, 1.6, 2.8 }, kMin[12] = { 5.0, 1.8, 3.2, 4.3, 1.8, 3.4, 1.8, 4.6, 3.3, 1.8, 3.0, 2.4 };
    double cs = 0, bs = 0; for (int i = 0; i < 12; i++) { cs += p.chroma[i]; bs += p.bass[i]; }
    auto profile = [&](int k, double bassWeight) {
        const int root = k % 12; const double* q = k < 12 ? kMaj : kMin; double v[12], vm = 0, qm = 0, s = 0, vn = 0, qn = 0;
        for (int i = 0; i < 12; i++) { v[i] = p.chroma[(root + i) % 12] / cs + bassWeight * p.bass[(root + i) % 12] / std::max(bs, 1e-9); vm += v[i] / 12; qm += q[i] / 12; }
        for (int i = 0; i < 12; i++) { s += (v[i] - vm) * (q[i] - qm); vn += (v[i] - vm) * (v[i] - vm); qn += (q[i] - qm) * (q[i] - qm); }
        return s / std::sqrt(std::max(vn * qn, 1e-12)) + .4 * (k < 12 ? p.major[root] : p.minor[root]);
    };
    // the trained scorer looks at every key through the same eyes: the features turned to its root, the mode, and the plain profile match
    double sc[24], top = -1e9; int pick = 0;
    for (int k = 0; k < 24; k++) {
        const int root = k % 12; float x[kKeyInputs];
        for (int i = 0; i < 12; i++) { const int j = (root + i) % 12; x[i] = p.chroma[j]; x[12 + i] = p.bass[j]; x[24 + i] = p.major[j]; x[36 + i] = p.minor[j]; }
        x[48] = k < 12 ? 0.f : 1.f; x[49] = (float)profile(k, .5);
        for (int i = 0; i < kKeyInputs; i++) x[i] = (x[i] - kKMean[i]) / kKDev[i];
        double v = 0;
        for (int e = 0; e < kKNets; e++) {
            float a[kKHidden], h[kKHidden];
            for (int j = 0; j < kKHidden; j++) { float q = kKB1[e][j]; for (int i = 0; i < kKeyInputs; i++) q += kKW1[e][j][i] * x[i]; a[j] = std::tanh(q); }
            for (int j = 0; j < kKHidden; j++) { float q = kKB2[e][j]; for (int i = 0; i < kKHidden; i++) q += kKW2[e][j][i] * a[i]; h[j] = std::tanh(q); }
            for (int j = 0; j < kKHidden; j++) v += kKW3[e][j] * h[j] / kKNets;
        }
        sc[k] = v; if (v > top) { top = v; pick = k; }
    }
    double z = 0; for (double v : sc) z += std::exp(v - top);
    double conf = 1 / z;
    // the usual mistake is the dominant: where the bass clearly says a fifth below, believe the bass, but not with much confidence
    int low = 0; double bass[24]; for (int k = 0; k < 24; k++) { bass[k] = profile(k, 1.0); if (bass[k] > bass[low]) low = k; }
    if (pick / 12 == low / 12 && (pick - low + 24) % 12 == 7 && bass[low] - bass[pick] > .1) { pick = low; conf *= .5; }
    out.root = pick % 12; out.minor = pick >= 12; out.confidence = (float)std::clamp(conf, 0.0, 1.0); return out;
}
std::string keyName(const Key& k) { static const char* n[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" }; return k.root < 0 ? std::string() : std::string(n[k.root % 12]) + (k.minor ? "-Moll" : "-Dur"); }
std::string camelot(const Key& k) { if (k.root < 0) return {}; const int rel = k.minor ? (k.root + 3) % 12 : k.root; const int num = (rel * 7 + 7) % 12 + 1; return std::to_string(num) + (k.minor ? "A" : "B"); }

double detectDownbeat(const Sample& b, double bpm, int sig) {
    if (bpm <= 0) bpm = detectBpm(b); if (bpm <= 0 || b.frames() < 2) return 0;
    detail::Novelty v; detail::novelty(b, v, -1, {});
    const double dur = b.seconds(), beat = 60 / bpm, bar = beat * sig;
    detail::Grid g = detail::combFit(detail::pulseCurve(v), v.rate, bpm, .002, 0, -1); if (g.period <= 0) return 0;
    double first = g.first - std::floor((g.first + .03) / g.period) * g.period;
    { std::vector<double> t; for (double x = first; x < dur - .02 && t.size() < 4000; x += g.period) t.push_back(x);
      if (t.size() >= 8) { const auto c = detail::choosePhase(detail::phaseCandidates(b, v, t)); first += (c.offset > .5 ? c.offset - 1 : c.offset) * g.period; }
      for (double& x : t) x = first + (&x - t.data()) * g.period;
      double sh = 0; detail::snapTimes(b, t, &sh); first += sh; }
    first -= std::floor((first + .03) / g.period) * g.period;
    std::vector<double> times; for (double t = first; t < dur - .05 && times.size() < 4000; t += g.period) times.push_back(t); times.push_back(std::min(dur, times.empty() ? dur : times.back() + g.period));
    const int p = detail::barPhase(detail::beatFeatures(b, v, times), sig, detail::startPrior(b, first, g.period));
    double d = std::fmod(first + p * beat, bar); if (d < 0) d += bar; if (d > bar - .03) d -= bar; return std::max(0.0, d);
}
} // namespace tk::st
