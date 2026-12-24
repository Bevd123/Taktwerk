// Port of js/audio/sampletools.js plus key and downbeat detection.
#include "tk/sampletools.h"
#include "tk/dsp.h"
#include <algorithm>
#include <cmath>
#include <numeric>

namespace tk::st {
namespace {
using Channel = std::vector<float>;
constexpr double kPiD = 3.14159265358979323846;
long rnd(double x) { return (long)std::floor(x + .5); }
int channels(const Sample& s) { return s.ch[1].empty() ? 1 : 2; }
std::shared_ptr<Sample> like(const Sample& s, bool sameLength = true) { auto o = std::make_shared<Sample>(); o->id = s.id; o->name = s.name; o->cat = s.cat; o->sampleRate = s.sampleRate; if (sameLength) { o->bpm = s.bpm; o->bars = s.bars; } return o; }
std::shared_ptr<Sample> copyOf(const Sample& s) { return std::make_shared<Sample>(s); }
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
float at(const Channel& e, double i) { if (i < 0) i = 0; const long k = (long)i; if (k + 1 >= (long)e.size()) return 0; const float f = (float)(i - (double)k); return e[(size_t)k] * (1 - f) + e[(size_t)k + 1] * f; }

/* magnitude spectra of a decimated copy, for pitch content. */
struct Spectra { double rate = 0; int n = 4096, hop = 2048; std::vector<Channel> frames; double step = 0; /* seconds between two stored frames */ };
Spectra spectra(const Sample& b) {
    Spectra s; const Channel x = monoOf(b); const int dec = std::max(1, (int)std::lround(b.sampleRate / 11025)); s.rate = b.sampleRate / dec;
    Channel y((size_t)((long)x.size() / dec)); if (dec > 1) resampleData(x, y, dec); else y = x;
    const auto w = hann(s.n); const Fft fft(s.n); std::vector<std::complex<float>> z((size_t)s.n);
    const long L = (long)y.size(), count = std::max(1L, (L - s.n) / s.hop + 1), step = std::max(1L, count / 1500);   // long songs: 1500 frames spread evenly are plenty
    s.step = (double)(step * s.hop) / s.rate;
    for (long f = 0; f < count; f += step) {
        for (int i = 0; i < s.n; i++) { const long q = f * s.hop + i; z[(size_t)i] = q < L ? (float)(y[(size_t)q] * w[(size_t)i]) : 0.f; }
        fft.forward(z.data()); Channel m((size_t)s.n / 2); for (int k = 0; k < s.n / 2; k++) m[(size_t)k] = std::abs(z[(size_t)k]); s.frames.push_back(std::move(m));
    }
    return s;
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

namespace {
/* Tempo: autocorrelation proposes a handful of candidates (with half, double, 2/3 ... of each), a small network trained on
   generated songs ranks them. The order of the list is the order of likelihood. */
constexpr int kFeatures = 42, kHidden = 24;
#include "tempoweights.h"
struct Curves {
    double rate = 0; long n = 0; Channel raw[4], z[4]; double e0[4] = {};
    explicit Curves(const Sample& b) {
        Flux fl = fluxOf(b); rate = fl.rate; const long most = (long)(150 * rate);   // two and a half minutes say what the tempo is
        raw[0] = std::move(fl.env); raw[1] = std::move(fl.low); raw[2] = std::move(fl.mid); raw[3] = std::move(fl.kick); n = std::min(most, (long)raw[0].size());
        for (int c = 0; c < 4; c++) { raw[c].resize((size_t)n); double m = 0; for (float v : raw[c]) m += v / (double)n; z[c] = raw[c]; for (float& v : z[c]) { v -= (float)m; e0[c] += (double)v * v; } }
    }
    double ac(int c, double lag) const {
        const long i = (long)lag; const float f = (float)(lag - (double)i); if (i < 1 || i + 2 >= n || e0[c] < 1e-9) return 0; const float *e = z[c].data(), *p = e + i; double s = 0; const long m = n - i - 1;
        for (long k = 0; k < m; k++) s += e[k] * (p[k] * (1 - f) + p[k + 1] * f);
        return s / e0[c] * (double)n / (double)(n - i) * std::min(1.0, (double)(n - i) / (double)n * 1.6);
    }
    double comb(double bpm) const { const double L = 60 / bpm * rate; return ac(0, L) + .8 * ac(0, 2 * L) + .6 * ac(0, 4 * L) + .5 * ac(2, 2 * L); }
};
struct Candidate { double bpm = 0; float f[kFeatures] = {}; double score = 0; };
std::vector<Candidate> candidates(const Curves& cv, double lo, double hi) {
    std::vector<std::pair<double, double>> grid; for (double t = 60; t <= 200; t += .5) { const double L = 60 / t * cv.rate; grid.push_back({ t, cv.ac(0, L) + .8 * cv.ac(0, 2 * L) + .6 * cv.ac(0, 4 * L) + .6 * cv.ac(0, .5 * L) }); }
    std::vector<std::pair<double, double>> peaks; for (size_t i = 1; i + 1 < grid.size(); i++) if (grid[i].second > grid[i - 1].second && grid[i].second >= grid[i + 1].second) peaks.push_back({ grid[i].second, grid[i].first });
    std::sort(peaks.rbegin(), peaks.rend()); if (peaks.size() > 3) peaks.resize(3);
    std::vector<Candidate> out;
    for (auto [sc, base] : peaks) for (double r : { 1.0, .5, 2.0, 2.0 / 3, 1.5, .75, 4.0 / 3 }) {
        double t = base * r; if (t < lo - 1 || t > hi + 1) continue; bool near = false; for (auto& c : out) near |= std::abs(c.bpm / t - 1) < .03; if (near) continue;
        double top = cv.comb(t); for (double d : { .008, .004, .002, .001 }) { const double mid = t; for (double q : { mid * (1 - d), mid * (1 + d) }) { const double v = cv.comb(q); if (v > top) { top = v; t = q; } } }
        Candidate c; c.bpm = t; out.push_back(c);
    }
    for (auto& c : out) {
        const double L = 60 / c.bpm * cv.rate; int k = 0;
        for (int q = 0; q < 4; q++) {
            for (double mul : { .25, .5, 2.0 / 3, 1.0, 1.5, 2.0, 3.0, 4.0 }) { const double lag = L * mul; c.f[k++] = (float)std::max({ cv.ac(q, lag - 1), cv.ac(q, lag), cv.ac(q, lag + 1) }); }
            // the curve folded onto one beat: how much stands out, and how strong the opposite side is
            double bin[24] = {}; int cnt[24] = {}; for (long i = 0; i < cv.n; i++) { const int j = (int)(std::fmod((double)i, L) / L * 24) % 24; bin[j] += cv.raw[q][(size_t)i]; cnt[j]++; }
            double mean = 0; int top = 0; for (int j = 0; j < 24; j++) { bin[j] /= std::max(1, cnt[j]); mean += bin[j] / 24; if (bin[j] > bin[top]) top = j; }
            c.f[k++] = (float)(bin[top] / std::max(1e-9, mean) / 6); c.f[k++] = (float)(std::max({ bin[(top + 11) % 24], bin[(top + 12) % 24], bin[(top + 13) % 24] }) / std::max(1e-9, bin[top]));
        }
        const float l = (float)std::log2(c.bpm / 120); c.f[k++] = l; c.f[k++] = l * l;
    }
    return out;
}
void rank(std::vector<Candidate>& list) {
    for (auto& c : list) {
        double out = 0; for (int j = 0; j < kHidden; j++) { double h = kBias[j]; for (int i = 0; i < kFeatures; i++) h += kIn[j][i] * (c.f[i] - kMean[i]) / kDev[i]; out += kOut[j] * std::tanh(h); }
        c.score = out;
    }
    std::sort(list.begin(), list.end(), [](const Candidate& a, const Candidate& b) { return a.score > b.score; });
}
}

std::vector<double> tempoCandidates(const Sample& b, double lo, double hi) {
    const double dur = b.seconds(); if (dur < .8) return {};
    const Curves cv(b); if (cv.e0[0] < 1e-6) return {};
    auto list = candidates(cv, lo, hi); if (list.empty()) return {}; rank(list);
    double strongest = 0; for (auto& c : list) strongest = std::max(strongest, cv.comb(c.bpm)); if (strongest < .1) return {};   // nothing that repeats
    double best = list[0].bpm;
    if (dur < 40) { double q = 0, qe = .03; for (int beats : { 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64 }) { const double t = beats * 60 / dur, err = std::abs(t / best - 1); if (err < qe) { qe = err; q = t; } } if (q > 0 && cv.comb(q) > cv.comb(best) * .6) best = q; }
    else {
        // beat matching needs better than .1 BPM: compare the song with itself many bars apart, where a small tempo error shows
        for (int beats : { 16, 64 }) {
            if (beats * 60 / best * cv.rate > (double)cv.n * .7) break;
            const double span = beats == 16 ? .008 : .002; double top = -1e9, pick = best;
            for (int k = -16; k <= 16; k++) { const double t = best * (1 + span * k / 16), s = cv.ac(0, beats * 60 / t * cv.rate); if (s > top) { top = s; pick = t; } }
            best = pick;
        }
        if (std::abs(best - std::round(best)) < .12) best = std::round(best);   // produced music is almost always on a whole number
    }
    const double scale = best / list[0].bpm; std::vector<double> out { std::round(best * 100) / 100 };
    for (size_t i = 1; i < list.size() && out.size() < 4; i++) out.push_back(std::round(list[i].bpm * 100) / 100);
    for (double r : { .5, 2.0 }) { const double t = list[0].bpm * scale * r; bool have = false; for (double o : out) have |= std::abs(o / t - 1) < .03; if (!have && t >= 40 && t <= 300) out.push_back(std::round(t * 100) / 100); }
    return out;
}
double matchingTempo(const std::vector<double>& list, double project) {
    if (list.empty() || list[0] <= 0 || project <= 0) return 0;
    double pick = list[0];   // only half and double are other readings of the same beat; 2/3 and the like would not stay in time
    for (double v : list) if ((std::abs(v / list[0] - .5) < .01 || std::abs(v / list[0] - 2) < .04) && std::abs(std::log2(v / project)) < std::abs(std::log2(pick / project))) pick = v;
    return pick;
}
double detectBpm(const Sample& b, double lo, double hi) { const auto c = tempoCandidates(b, lo, hi); return c.empty() ? 0 : c[0]; }

Key detectKey(const Sample& b) {
    Key out; if (b.frames() < 2) return out;
    const Spectra sp = spectra(b); struct Peak { double note; float w; int frame; };
    std::vector<Peak> peaks; const double bin = sp.rate / sp.n; const int k0 = std::max(2, (int)(52 / bin)), k1 = std::min(sp.n / 2 - 2, (int)(2100 / bin));
    double tx = 0, ty = 0;
    for (size_t f = 0; f < sp.frames.size(); f++) {
        const auto& m = sp.frames[f]; float mx = 0; for (int k = k0; k <= k1; k++) mx = std::max(mx, m[(size_t)k]); if (mx < 1e-2f) continue;
        for (int k = k0; k <= k1; k++) {
            const float v = m[(size_t)k]; if (v < mx * .08f || v <= m[(size_t)k - 1] || v < m[(size_t)k + 1]) continue;
            // noise and drums give peaks that do not stand out from their surroundings
            float around = 0; int cnt = 0; for (int j = std::max(1, k - 8); j <= std::min(sp.n / 2 - 1, k + 8); j++) { around += m[(size_t)j]; cnt++; } if (v < 2.5f * around / (float)cnt) continue;
            const double a = std::log(m[(size_t)k - 1] + 1e-9), c = std::log(m[(size_t)k + 1] + 1e-9), mid = std::log(v + 1e-9), d = a - 2 * mid + c, off = d < -1e-9 ? .5 * (a - c) / d : 0;
            const double note = 69 + 12 * std::log2((k + off) * bin / 440); const float w = std::sqrt(v / mx);
            peaks.push_back({ note, w, (int)f }); const double ph = 2 * kPiD * (note - std::floor(note)); tx += w * std::cos(ph); ty += w * std::sin(ph);
        }
    }
    if (peaks.empty()) return out;
    const double tune = std::atan2(ty, tx) / (2 * kPiD);   // how far the recording is off concert pitch, in semitones
    double chroma[12] = {}, bass[12] = {};
    for (const auto& p : peaks) { const double q = p.note - tune; const long r = rnd(q); const double g = std::max(0.0, 1 - 2 * std::abs(q - (double)r)); const int pc = (int)(((r % 12) + 12) % 12); chroma[pc] += p.w * g; if (q < 52) bass[pc] += p.w * g; }
    double cs = 0, bsum = 0; for (int i = 0; i < 12; i++) { cs += chroma[i]; bsum += bass[i]; } if (cs <= 0) return out;
    // key profiles (Temperley style with a little weight for the leading tone in minor); the bass line usually stays on the tonic
    static const double kMaj[12] = { 5.0, 1.8, 3.2, 1.8, 4.3, 3.7, 1.8, 4.6, 1.8, 3.2, 1.6, 2.8 }, kMin[12] = { 5.0, 1.8, 3.2, 4.3, 1.8, 3.4, 1.8, 4.6, 3.3, 1.8, 3.0, 2.4 };
    double v[12]; for (int i = 0; i < 12; i++) v[i] = chroma[i] / cs + (bsum > 0 ? .5 * bass[i] / bsum : 0);
    double mean = 0; for (double x : v) mean += x / 12; double vn = 0; for (double x : v) vn += (x - mean) * (x - mean); if (vn < 1e-9) return out;
    double best = -2, second = -2;
    for (int mi = 0; mi < 2; mi++) for (int root = 0; root < 12; root++) {
        const double* prof = mi ? kMin : kMaj; double pm = 0; for (int i = 0; i < 12; i++) pm += prof[i] / 12; double s = 0, pn = 0; for (int i = 0; i < 12; i++) { const double x = prof[i] - pm; s += x * (v[(root + i) % 12] - mean); pn += x * x; }
        const double r = s / std::sqrt(pn * vn); if (r > best) { second = best; best = r; out.root = root; out.minor = mi; } else second = std::max(second, r);
    }
    out.confidence = (float)std::clamp((best - .35) / .45 * (.5 + std::min(.5, (best - second) * 5)), 0.0, 1.0); return out;
}
std::string keyName(const Key& k) { static const char* n[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" }; return k.root < 0 ? std::string() : std::string(n[k.root % 12]) + (k.minor ? "-Moll" : "-Dur"); }
std::string camelot(const Key& k) { if (k.root < 0) return {}; const int rel = k.minor ? (k.root + 3) % 12 : k.root; const int num = (rel * 7 + 7) % 12 + 1; return std::to_string(num) + (k.minor ? "A" : "B"); }

double detectDownbeat(const Sample& b, double bpm, int sig) {
    if (bpm <= 0) bpm = detectBpm(b); if (bpm <= 0 || b.frames() < 2) return 0;
    const Flux fl = fluxOf(b); const double beat = 60 / bpm, bar = beat * sig, dur = b.seconds();
    // 1. where are the beats: the comb that collects the most onset strength (low drums count extra)
    auto mean = [](const Channel& v) { double m = 0; for (float x : v) m += x; return std::max(1e-9, m / std::max<size_t>(1, v.size())); };
    const double mk = mean(fl.kick), mm = mean(fl.mid), me = mean(fl.env);
    auto strength = [&](double t) { const double i = t * fl.rate; double v = 0; for (double d : { -1.0, 0.0, 1.0, 2.0 }) v = std::max(v, at(fl.kick, i + d) / mk + at(fl.mid, i + d) / mm + .5 * at(fl.env, i + d) / me); return v; };
    const Channel x = monoOf(b); auto energy = [&](double from, double to) { const long a = std::clamp(rnd(from * b.sampleRate), 0L, (long)x.size()), z = std::clamp(rnd(to * b.sampleRate), a, (long)x.size()); double s = 0; for (long i = a; i < z; i++) s += (double)x[(size_t)i] * x[(size_t)i]; return std::log1p(100 * std::sqrt(s / (double)std::max(1L, z - a))); };
    const bool loud = energy(0, .05) > .4 * energy(0, dur);   // material that sounds from the very first moment usually starts on the one
    double phase = 0, top = -1; const int steps = std::max(8, (int)(beat / .004));
    for (int k = 0; k < steps; k++) { const double p = beat * k / steps; double s = 0; int c = 0; for (double t = p; t < dur - .02; t += beat) { s += strength(t); c++; } if (c && s / c > top) { top = s / c; phase = p; } }
    { double s0 = 0; int c = 0; for (double t = 0; t < dur - .02; t += beat) { s0 += strength(t); c++; } if (loud && c && s0 / c > .85 * top) phase = 0; }
    // sample accurate: the typical distance of the detected attacks to that grid
    std::vector<double> dev; for (double o : detectOnsets(b, .5)) { double d = std::fmod(o - phase, beat); if (d < 0) d += beat; if (d > beat / 2) d -= beat; if (std::abs(d) < .045) dev.push_back(d); }
    if (!dev.empty()) { std::nth_element(dev.begin(), dev.begin() + (long)dev.size() / 2, dev.end()); phase += dev[dev.size() / 2]; }
    while (phase < -.012) phase += beat; while (phase >= beat - .012) phase -= beat;
    // 2. which beat is the "one": the kick, a new chord and new parts come on bar lines
    const Spectra sp = spectra(b); const double frameSec = sp.step;
    const long total = (long)sp.frames.size();
    auto chroma = [&](double from, double to, double* c) { for (int i = 0; i < 12; i++) c[i] = 0; const long a = std::clamp((long)std::ceil(from / frameSec - .25), 0L, total), z = std::clamp((long)std::floor((to - sp.n / sp.rate) / frameSec + .75), 0L, total); for (long f = a; f < std::max(z, std::min(a + 1, total)); f++) for (int k = 8; k < sp.n / 4; k++) { const float v = sp.frames[(size_t)f][(size_t)k]; if (v > sp.frames[(size_t)f][(size_t)k - 1] && v >= sp.frames[(size_t)f][(size_t)k + 1]) c[(int)std::lround(12 * std::log2(k * sp.rate / sp.n / 440) + 69 + 1200) % 12] += std::sqrt(v); } };
    auto dist = [](const double* x, const double* y) { double s = 0, p = 0, q = 0; for (int i = 0; i < 12; i++) { s += x[i] * y[i]; p += x[i] * x[i]; q += y[i] * y[i]; } return p > 0 && q > 0 ? 1 - s / std::sqrt(p * q) : 0.0; };
    std::vector<double> low((size_t)sig), har((size_t)sig), jump((size_t)sig), cnt((size_t)sig);
    for (long i = 0;; i++) {
        const double t = phase + (double)i * beat; if (t >= dur - beat * .5) break; const size_t k = (size_t)(i % sig); const double fr = t * fl.rate;
        double l = 0; for (double d : { -1.0, 0.0, 1.0, 2.0 }) l = std::max(l, (double)at(fl.low, fr + d)); low[k] += l; cnt[k]++;
        if (t > beat * .9) { double c0[12], c1[12]; chroma(t - beat, t, c0); chroma(t, t + beat, c1); har[k] += dist(c0, c1); jump[k] += std::abs(energy(t, t + bar) - energy(t - bar, t)); }
    }
    auto normalise = [&](std::vector<double>& v) { double mx = 0; for (size_t k = 0; k < v.size(); k++) { v[k] /= std::max(1.0, cnt[k]); mx = std::max(mx, v[k]); } double mn = mx; for (double q : v) mn = std::min(mn, q); for (double& q : v) q = mx > 1e-9 ? (q - mn) / std::max(mx - mn, mx * .15) : 0; };
    normalise(low); normalise(har); normalise(jump);
    const double prior = loud && (phase < .03) ? (dur < bar * 8.5 ? 4.0 : 1.5) : 0;
    int pick = 0; double bs = -1; for (int k = 0; k < sig; k++) { const double s = low[(size_t)k] + 1.4 * har[(size_t)k] + .8 * jump[(size_t)k] + (k == 0 ? prior : 0); if (s > bs) { bs = s; pick = k; } }
    double d = phase + pick * beat; d = std::fmod(d, bar); if (d < 0) d += bar; if (d > bar - .025) d -= bar; return std::max(0.0, d);
}
} // namespace tk::st
