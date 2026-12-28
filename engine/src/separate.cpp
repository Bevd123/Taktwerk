// Classical separation, no model. A cascade: drums are taken from the mix, bass from what is left, voice from what is left then, rest is the remainder.
// Every stage applies a soft mask (0..1) to its input, so no part gets energy the mix does not have and no isolated bins appear.
// Drums: median filtering (harmonic/percussive) plus a gate for kick bodies. Bass: pitch tracked fundamental and octave. Voice: REPET-SIM in the middle.
#include "tk/separate.h"
#include "tk/dsp.h"
#include <atomic>
#include <exception>
#include <chrono>
#include <thread>
#include <mutex>

namespace tk::st {
namespace {
using V = std::vector<float>;
using C = std::complex<float>;

// Set on mixes of the demo songs (see the SI-SDR numbers in tests/test_separate.cpp)
constexpr double kHarmSec = 1.6, kPercHz = 100;     // median filters: a long one along time keeps notes out of the drums
constexpr float kPercBeta = 2;                      // above 1: a bin must be clearly percussive
constexpr double kLowHz = 300, kHitSec = .18;       // kick bodies
constexpr float kHitFloor = 1.2f;
constexpr int kNeighbours = 20;                      // voice: how many similar moments make up the repeating background
constexpr double kVoiceLo = 150, kVoiceHi = 8000, kApart = .5, kCompareHi = 6500;
constexpr double kF0Lo = 30, kF0Hi = 160, kBassMax = 250, kCombWidth = 1.2;   // bass note; width in bins

struct Spec {
    int n, hop, F, T, chans; double sr;
    std::vector<C> x[2]; V mag;                                                                  // frame major
    double hz(int f) const { return f * sr / n; }
};
V window(int n) { V w((size_t)n); for (int i = 0; i < n; i++) w[(size_t)i] = std::sqrt(.5f - .5f * std::cos(k2Pi * (float)i / (float)n)); return w; }
Spec analyse(const std::vector<V>& in, int n, int hop, double sr) {
    const int len = (int)in[0].size(); Spec s{ n, hop, n / 2 + 1, (len + n / 2) / hop + 1, (int)in.size(), sr, {}, {} };
    const Fft fft(n); const V w = window(n); std::vector<C> b((size_t)n); s.mag.assign((size_t)s.T * s.F, 0.f);
    for (int c = 0; c < s.chans; c++) { s.x[c].resize(s.mag.size());
        for (int t = 0; t < s.T; t++) {
            for (int i = 0; i < n; i++) { const int j = t * hop - n / 2 + i; b[(size_t)i] = j >= 0 && j < len ? in[(size_t)c][(size_t)j] * w[(size_t)i] : 0.f; }
            fft.forward(b.data()); const size_t o = (size_t)t * s.F;
            for (int f = 0; f < s.F; f++) { s.x[c][o + f] = b[(size_t)f]; s.mag[o + f] += std::norm(b[(size_t)f]); }
        }
    }
    for (float& m : s.mag) m = std::sqrt(m / (float)s.chans);
    return s;
}
std::vector<V> synthesise(const Spec& s, const V& mask, int len) {
    std::vector<V> out((size_t)s.chans, V((size_t)len, 0.f)); V norm((size_t)len, 0.f);
    const Fft fft(s.n); const V w = window(s.n); std::vector<C> b((size_t)s.n);
    for (int t = 0; t < s.T; t++) {
        const int at = t * s.hop - s.n / 2, i0 = std::max(0, -at), i1 = std::min(s.n, len - at); const size_t o = (size_t)t * s.F;
        for (int c = 0; c < s.chans; c++) {
            for (int f = 0; f < s.F; f++) b[(size_t)f] = s.x[c][o + f] * mask[o + f];
            for (int f = s.F; f < s.n; f++) b[(size_t)f] = std::conj(b[(size_t)(s.n - f)]);
            fft.inverse(b.data());
            for (int i = i0; i < i1; i++) out[(size_t)c][(size_t)(at + i)] += b[(size_t)i].real() * w[(size_t)i];
        }
        for (int i = i0; i < i1; i++) norm[(size_t)(at + i)] += w[(size_t)i] * w[(size_t)i];
    }
    for (auto& ch : out) for (int i = 0; i < len; i++) ch[(size_t)i] /= norm[(size_t)i] + 1e-9f;
    return out;
}
/** running median along time (step = F) or along frequency (step = 1) */
void median(const float* in, float* out, int count, int step, int half, V& win) {
    const int len = 2 * half + 1; win.resize((size_t)len);
    auto at = [&](int i) { i = std::abs(i); if (i >= count) i = std::max(0, 2 * count - 2 - i); return in[(size_t)i * step]; };
    for (int k = 0; k < len; k++) win[(size_t)k] = at(k - half);
    std::sort(win.begin(), win.end());
    for (int i = 0;;) {
        out[(size_t)i * step] = win[(size_t)half];
        if (++i == count) break;
        const float gone = at(i - 1 - half), come = at(i + half);                                 // keep the window sorted
        int k = (int)(std::lower_bound(win.begin(), win.end(), gone) - win.begin());
        while (k + 1 < len && win[(size_t)k + 1] < come) { win[(size_t)k] = win[(size_t)k + 1]; k++; }
        while (k > 0 && win[(size_t)k - 1] > come) { win[(size_t)k] = win[(size_t)k - 1]; k--; }
        win[(size_t)k] = come;
    }
}
/** near 1 where a bin is short in time and broad in frequency */
V percussive(const Spec& s) {
    V H(s.mag.size()), P(s.mag.size()), win;
    const int ht = std::max(1, (int)(kHarmSec * s.sr / s.hop / 2)), hf = std::max(1, (int)(kPercHz * s.n / s.sr / 2));
    for (int f = 0; f < s.F; f++) median(&s.mag[(size_t)f], &H[(size_t)f], s.T, s.F, ht, win);
    for (int t = 0; t < s.T; t++) median(&s.mag[(size_t)t * s.F], &P[(size_t)t * s.F], s.F, 1, hf, win);
    for (size_t i = 0; i < P.size(); i++) P[i] = P[i] / (P[i] + kPercBeta * H[i] + 1e-20f);
    return P;
}
/** frames where energy rises sharply, low frequencies counted three times */
std::vector<int> onsets(const Spec& s) {
    V o((size_t)s.T, 0.f), L(s.mag.size());
    for (size_t i = 0; i < L.size(); i++) L[i] = std::log1p(30 * s.mag[i]);
    const int low = (int)(150.0 * s.n / s.sr) + 1;
    for (int t = 1; t < s.T; t++) for (int f = 1; f < s.F; f++) { const float d = L[(size_t)t * s.F + f] - L[(size_t)(t - 1) * s.F + f]; if (d > 0) o[(size_t)t] += f < low ? 3 * d : d; }
    std::vector<int> r; const int w = std::max(1, (int)(.05 * s.sr / s.hop)), W = (int)(.5 * s.sr / s.hop);
    for (int t = 1; t < s.T; t++) {
        bool peak = true; for (int u = std::max(0, t - w); u < std::min(s.T, t + w + 1); u++) peak &= o[(size_t)u] <= o[(size_t)t];
        double mean = 0; const int a = std::max(0, t - W), b = std::min(s.T, t + W); for (int u = a; u < b; u++) mean += o[(size_t)u];
        if (peak && o[(size_t)t] > 1.3 * mean / (b - a) + 5 && (r.empty() || t - r.back() > w)) r.push_back(t);
    }
    return r;
}
/** Kick bodies are tonal and low, so the median filters miss them: after an onset, what rises above the level before it and is gone soon after is drum. 0..1 */
V lowHits(const Spec& s) {
    const int F = std::min(s.F, (int)(kLowHz * s.n / s.sr) + 1), L = std::max(1, (int)(kHitSec * s.sr / s.hop)), pre = s.n / s.hop / 2 + 1;
    V hit(s.mag.size(), 0.f);
    for (int on : onsets(s)) for (int f = 0; f < F; f++) {
        const float before = s.mag[(size_t)std::max(0, on - pre) * s.F + f], after = s.mag[(size_t)std::min(s.T - 1, on + L) * s.F + f], floor = std::max(before, kHitFloor * after);
        for (int t = std::max(0, on - 1); t < std::min(s.T, on + L); t++) { const float m = s.mag[(size_t)t * s.F + f]; float& h = hit[(size_t)t * s.F + f]; if (m > floor) h = std::max(h, 1 - floor * floor / (m * m)); }
    }
    return hit;
}
/** follows the bass note and keeps its fundamental and octave. The rest of its overtones cannot be told from chords and stays in rest */
V bassNote(const Spec& s) {
    V mask(s.mag.size(), 0.f), f0((size_t)s.T, 0.f), pitches, c0, w0;
    for (double hz = kF0Lo; hz < kF0Hi; hz *= 1.0145) pitches.push_back((float)hz);              // quarter semitones
    const double bins = s.n / s.sr;
    auto level = [&](int t, double x) { const int i = (int)x; const float* m = &s.mag[(size_t)t * s.F]; return m[i] + (float)(x - i) * (m[i + 1] - m[i]); };
    for (int t = 0; t < s.T; t++) { float top = 0; for (float hz : pitches) { const float a = level(t, hz * bins) + .8f * level(t, 2 * hz * bins); if (a > top) { top = a; f0[(size_t)t] = hz; } } }
    for (int t = 0; t < s.T; t++) {
        float v[5]; for (int k = 0; k < 5; k++) v[k] = f0[(size_t)clampv(t + k - 2, 0, s.T - 1)];    // no single frame jumps
        std::nth_element(v, v + 2, v + 5);
        for (double hz = v[2]; v[2] > 0 && hz < kBassMax; hz += v[2]) { const double c = hz * bins;
            for (int f = std::max(1, (int)c - 3); f <= std::min(s.F - 1, (int)c + 4); f++) { const float d = (float)((f - c) / kCombWidth); float& m = mask[(size_t)t * s.F + f]; m = std::max(m, std::exp(-d * d)); } }
    }
    return mask;
}
/** Singing does not repeat the way the accompaniment does, and it usually sits in the middle. The median over the most similar moments is the
 *  accompaniment (REPET-SIM); what stands out above it, and only as far as left and right agree, is taken as voice */
V voiceMask(const Spec& s, const std::atomic<bool>& stop) {
    const int F = s.F, D = std::min(F, (int)(kCompareHi * s.n / s.sr) + 1), gap = (int)(kApart * s.sr / s.hop);
    V unit((size_t)s.T * D), mask(s.mag.size(), 0.f);
    for (int t = 0; t < s.T; t++) { const float* m = &s.mag[(size_t)t * F]; double e = 1e-12; for (int f = 0; f < D; f++) e += (double)m[f] * m[f];
        const float g = (float)(1 / std::sqrt(e)); for (int f = 0; f < D; f++) unit[(size_t)t * D + f] = m[f] * g; }
    std::vector<std::pair<float, int>> sim((size_t)s.T); std::vector<int> pick; V w;
    for (int t = 0; t < s.T && !stop; t++) {
        const float* u = &unit[(size_t)t * D];
        for (int v = 0; v < s.T; v++) { const float* q = &unit[(size_t)v * D]; float lane[8] = {}; int f = 0;   // lanes: lets the compiler vectorise
            for (; f + 8 <= D; f += 8) for (int k = 0; k < 8; k++) lane[k] += u[f + k] * q[f + k];
            float d = 0; for (; f < D; f++) d += u[f] * q[f]; for (float x : lane) d += x; sim[(size_t)v] = { -d, v }; }
        const int top = std::min(s.T, kNeighbours * (2 * gap + 1));                              // enough even if all of them cluster
        std::partial_sort(sim.begin(), sim.begin() + top, sim.end());
        pick.assign(1, t);
        for (int i = 0; i < top && (int)pick.size() <= kNeighbours; i++) { const int v = sim[(size_t)i].second; bool apart = true; for (int p : pick) apart &= std::abs(p - v) >= gap; if (apart) pick.push_back(v); }
        if (pick.size() < 4) continue;                                                          // too short to know what repeats
        w.resize(pick.size());
        for (int f = 0; f < F; f++) {
            if (s.hz(f) <= kVoiceLo || s.hz(f) >= kVoiceHi) continue;
            for (size_t k = 0; k < pick.size(); k++) w[k] = s.mag[(size_t)pick[k] * F + f];
            std::nth_element(w.begin(), w.begin() + (long)(w.size() / 2), w.end());
            const size_t o = (size_t)t * F + f; const float back = std::min(w[w.size() / 2], s.mag[o]), front = s.mag[o] - back;
            float centre = 1;
            if (s.chans == 2) { const C a = s.x[0][o], b = s.x[1][o]; const float c = std::max(0.f, 2 * (a * std::conj(b)).real() / (std::norm(a) + std::norm(b) + 1e-20f)); centre = c * c * c * c; }
            mask[o] = centre * front * front / (front * front + back * back + 1e-20f);
        }
    }
    return mask;
}
/** drums, bass and voice of one chunk; in has 1 or 2 channels */
struct Stems { std::vector<V> drums, bass, voice; };
Stems chunk(std::vector<V> in, double sr, const std::atomic<bool>& stop) {
    const int len = (int)in[0].size(), n = sr < 50000 ? 2048 : sr < 100000 ? 4096 : 8192;
    Stems out;
    {   const Spec s = analyse(in, n, n / 4, sr); if (stop) return {};
        V mask = percussive(s); if (stop) return {};
        const V hit = lowHits(s);
        for (size_t i = 0; i < mask.size(); i++) mask[i] = std::max(mask[i], hit[i]);
        out.drums = synthesise(s, mask, len);
    }
    for (size_t c = 0; c < in.size(); c++) for (int i = 0; i < len; i++) in[c][(size_t)i] -= out.drums[c][(size_t)i];
    {   const Spec s = analyse(in, n * 4, n / 2, sr); if (stop) return {};                        // long window: low notes need the resolution
        out.bass = synthesise(s, bassNote(s), len);
    }
    for (size_t c = 0; c < in.size(); c++) for (int i = 0; i < len; i++) in[c][(size_t)i] -= out.bass[c][(size_t)i];
    {   const Spec s = analyse(in, n * 2, n / 2, sr); if (stop) return {};
        const V mask = voiceMask(s, stop); if (stop) return {};
        out.voice = synthesise(s, mask, len);
    }
    return out;
}
} // namespace

Parts separate(const Sample& in, std::function<bool(double)> progress) {
    const int N = in.frames(), chans = in.ch[1].empty() ? 1 : 2; const double sr = in.sampleRate;
    const char* names[4] = { "Drums", "Bass", "Gesang", "Rest" };
    std::shared_ptr<Sample> part[4];
    for (int p = 0; p < 4; p++) { auto s = std::make_shared<Sample>(); s->id = in.id + "#" + names[p]; s->name = in.name + " - " + names[p]; s->cat = in.cat; s->sampleRate = sr; s->bpm = in.bpm; s->bars = in.bars;
        for (int c = 0; c < chans; c++) s->ch[c].assign((size_t)N, 0.f); part[p] = std::move(s); }
    // chunks of fixed length, so the result does not depend on the number of threads. Neighbours crossfade over `fade`, `context` is analysed but not used
    const int core = (int)(20 * sr), fade = (int)sr, context = (int)(3 * sr), count = N ? std::max(1, (N + core / 2) / core) : 0;
    std::atomic<int> next{ 0 }, done{ 0 }; std::atomic<bool> stop{ false }; std::exception_ptr error; std::mutex lock;
    auto work = [&] {
        try {
            for (int k; !stop && (k = next++) < count;) {
                const int a = k * core, b = k + 1 == count ? N : a + core;                        // this chunk's share
                const int from = std::max(0, a - fade / 2 - context), to = std::min(N, b + fade / 2 + context);
                std::vector<V> x((size_t)chans); for (int c = 0; c < chans; c++) x[(size_t)c].assign(in.ch[c].begin() + from, in.ch[c].begin() + to);
                for (auto& ch : x) for (float& v : ch) if (!std::isfinite(v)) v = 0;
                const Stems s = chunk(std::move(x), sr, stop); if (stop) return;
                const std::lock_guard<std::mutex> g(lock);
                for (int i = std::max(0, a - fade / 2); i < std::min(N, b + fade / 2); i++) {
                    float w = 1; if (k > 0) w = std::min(w, (float)(i - (a - fade / 2)) / (float)fade); if (k + 1 < count) w = std::min(w, (float)(b + fade / 2 - i) / (float)fade);
                    for (int c = 0; c < chans; c++) { part[0]->ch[c][(size_t)i] += w * s.drums[(size_t)c][(size_t)(i - from)]; part[1]->ch[c][(size_t)i] += w * s.bass[(size_t)c][(size_t)(i - from)]; part[2]->ch[c][(size_t)i] += w * s.voice[(size_t)c][(size_t)(i - from)]; }
                }
                done++;
            }
        } catch (...) { const std::lock_guard<std::mutex> g(lock); error = std::current_exception(); stop = true; }
    };
    std::vector<std::thread> threads;
    struct Join { std::vector<std::thread>& t; std::atomic<bool>& stop; ~Join() { stop = true; for (auto& x : t) x.join(); } };
    bool cancelled = false;
    {   const Join join{ threads, stop };
        const int workers = std::min(count, std::max(1, std::min(4, (int)std::thread::hardware_concurrency())));
        for (int i = 0; i < workers; i++) threads.emplace_back(work);
        while (done < count && !stop) {                                                          // progress is called on the caller's thread only
            if (progress && !progress((double)done / std::max(1, count))) { cancelled = true; break; }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }
    if (error) std::rethrow_exception(error);
    if (cancelled || (progress && !progress(1))) return {};
    for (int c = 0; c < chans; c++) for (int i = 0; i < N; i++) {
        const float x = std::isfinite(in.ch[c][(size_t)i]) ? in.ch[c][(size_t)i] : 0.f;
        part[3]->ch[c][(size_t)i] = x - part[0]->ch[c][(size_t)i] - part[1]->ch[c][(size_t)i] - part[2]->ch[c][(size_t)i];
    }
    return { part[0], part[1], part[2], part[3] };
}
} // namespace tk::st
