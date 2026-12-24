#include "tk/convolver.h"
#include <atomic>
#include <mutex>
#include <thread>

namespace tk {
namespace {
/** radix-2 FFT on split arrays, without bit reversal: forward ends in bit-reversed order, inverse (unscaled) starts from it */
struct SplitFft {
    int n; std::vector<float> wr, wi; std::vector<int> rev;           // twiddles of the stage with half size h start at h
    explicit SplitFft(int size) : n(size), wr((size_t)size), wi((size_t)size), rev((size_t)size) {
        for (int h = 1; h < n; h <<= 1) for (int k = 0; k < h; k++) { const double a = -3.141592653589793 * k / h; wr[(size_t)(h + k)] = (float)std::cos(a); wi[(size_t)(h + k)] = (float)std::sin(a); }
        for (int i = 1; i < n; i++) rev[(size_t)i] = (rev[(size_t)(i >> 1)] >> 1) | (i & 1 ? n >> 1 : 0);
    }
    static void fwd(float* __restrict ar, float* __restrict ai, float* __restrict br, float* __restrict bi, const float* __restrict cr, const float* __restrict ci, int h) {
        for (int k = 0; k < h; k++) { const float dr = ar[k] - br[k], di = ai[k] - bi[k]; ar[k] += br[k]; ai[k] += bi[k]; br[k] = dr * cr[k] - di * ci[k]; bi[k] = dr * ci[k] + di * cr[k]; }
    }
    static void inv(float* __restrict ar, float* __restrict ai, float* __restrict br, float* __restrict bi, const float* __restrict cr, const float* __restrict ci, int h) {
        for (int k = 0; k < h; k++) { const float tr = br[k] * cr[k] + bi[k] * ci[k], ti = bi[k] * cr[k] - br[k] * ci[k]; br[k] = ar[k] - tr; bi[k] = ai[k] - ti; ar[k] += tr; ai[k] += ti; }
    }
    void forward(float* re, float* im) const { for (int h = n / 2; h >= 1; h >>= 1) for (int i = 0; i < n; i += 2 * h) fwd(re + i, im + i, re + i + h, im + i + h, wr.data() + h, wi.data() + h, h); }
    void inverse(float* re, float* im) const { for (int h = 1; h < n; h <<= 1) for (int i = 0; i < n; i += 2 * h) inv(re + i, im + i, re + i + h, im + i + h, wr.data() + h, wi.data() + h, h); }
};

const SplitFft& fftFor(int n) { static const SplitFft a(128), b(2048), c(16384); return n == 128 ? a : n == 2048 ? b : c; }

void mac(float* __restrict yr, float* __restrict yi, const float* __restrict xr, const float* __restrict xi, const float* __restrict hr, const float* __restrict hi, int n) {
    for (int i = 0; i < n; i++) { yr[i] += xr[i] * hr[i] - xi[i] * hi[i]; yi[i] += xr[i] * hi[i] + xi[i] * hr[i]; }
}
} // namespace

/** partitions [offset, offset + count * B) of the IR; offset is B (computed at once) or 2 B (computed during the next block) */
struct Convolver::Stage {
    const int B, N, bins, count; const bool later; const SplitFft& fft;
    std::vector<float> H, X, Y, work[2], in[2], out[2][2];             // spectra: [partition][Lre Lim Rre Rim][bins]
    int filled = 0, newest = 0, playing = 0, done = 0, tasks = 0;
    static constexpr int kFftCost = 8;                                  // one FFT costs about as much as 8 spectrum products

    Stage(const float* irL, const float* irR, int length, int block, bool spread) : B(block), N(2 * block), bins(block + 1), count((length + block - 1) / block), later(spread), fft(fftFor(2 * block)) {
        const size_t spec = (size_t)(4 * bins); H.assign(spec * (size_t)count, 0); X = H; Y.assign(spec, 0);
        for (auto& w : work) w.assign((size_t)N, 0); for (auto& v : in) v.assign((size_t)N, 0); for (auto& a : out) for (auto& v : a) v.assign((size_t)B, 0);
        const float k = 1.f / (float)N;                                 // the inverse FFT scaling is folded into H
        for (int p = 0; p < count; p++) {
            const int a = p * B, m = std::min(B, length - a);
            for (auto& w : work) std::fill(w.begin(), w.end(), 0.f);
            for (int i = 0; i < m; i++) { work[0][(size_t)i] = irL[a + i] * k; work[1][(size_t)i] = irR[a + i] * k; }
            split(H.data() + spec * (size_t)p);
        }
        reset();
    }
    void reset() { std::fill(X.begin(), X.end(), 0.f); std::fill(Y.begin(), Y.end(), 0.f); for (auto& v : work) std::fill(v.begin(), v.end(), 0.f); for (auto& v : in) std::fill(v.begin(), v.end(), 0.f); for (auto& a : out) for (auto& v : a) std::fill(v.begin(), v.end(), 0.f); filled = newest = playing = done = tasks = 0; }
    /** transforms work = L + iR and separates the two real spectra */
    void split(float* s) {
        float *zr = work[0].data(), *zi = work[1].data(); fft.forward(zr, zi);
        for (int k = 0; k < bins; k++) {
            const int a = fft.rev[(size_t)k], b = fft.rev[(size_t)((N - k) & (N - 1))];
            s[k] = .5f * (zr[a] + zr[b]); s[bins + k] = .5f * (zi[a] - zi[b]); s[2 * bins + k] = .5f * (zi[a] + zi[b]); s[3 * bins + k] = .5f * (zr[b] - zr[a]);
        }
    }
    void forwardTask() { newest = (newest + 1) % count; split(X.data() + (size_t)(4 * bins) * (size_t)newest); std::fill(Y.begin(), Y.end(), 0.f); }
    void macTask(int p) {
        const size_t spec = (size_t)(4 * bins); const float* h = H.data() + spec * (size_t)p; const float* x = X.data() + spec * (size_t)((newest - p + count) % count);
        for (int c = 0; c < 2; c++) { const int o = 2 * c * bins; mac(Y.data() + o, Y.data() + o + bins, x + o, x + o + bins, h + o, h + o + bins, bins); }
    }
    void inverseTask() {
        float *zr = work[0].data(), *zi = work[1].data(); const float *lr = Y.data(), *li = lr + bins, *rr = li + bins, *ri = rr + bins;
        for (int k = 0; k < bins; k++) {
            const int a = fft.rev[(size_t)k], b = fft.rev[(size_t)((N - k) & (N - 1))];
            zr[b] = lr[k] + ri[k]; zi[b] = rr[k] - li[k]; zr[a] = lr[k] - ri[k]; zi[a] = li[k] + rr[k];
        }
        fft.inverse(zr, zi); std::copy(zr + B, zr + N, out[0][1 - playing].begin()); std::copy(zi + B, zi + N, out[1][1 - playing].begin());
    }
    /** run queued work until `target` cost units are done */
    void run(int target) {
        while (tasks <= count + 1 && done < target) {
            if (tasks == 0) { forwardTask(); done += kFftCost; } else if (tasks <= count) { macTask(tasks - 1); done++; } else { inverseTask(); done += kFftCost; }
            tasks++;
        }
    }
    /** called after every kBlock input frames */
    void tick(const float* l, const float* r) {
        const int total = count + 2 * kFftCost, slots = B / Convolver::kBlock;
        std::copy(l, l + Convolver::kBlock, in[0].begin() + B + filled); std::copy(r, r + Convolver::kBlock, in[1].begin() + B + filled); filled += Convolver::kBlock;
        if (filled == B) {
            if (later) { if (tasks) { run(total); playing = 1 - playing; } }
            for (int c = 0; c < 2; c++) { std::copy(in[c].begin(), in[c].end(), work[c].begin()); std::copy(in[c].begin() + B, in[c].end(), in[c].begin()); }
            filled = 0; done = tasks = 0;
            if (!later) { run(total); playing = 1 - playing; }
        } else if (later && tasks <= count + 1) {
            // the largest stage starts one sub-block later, so that the forward FFTs of both large stages do not coincide
            const int skip = B > 1024 ? 1 : 0, at = filled / Convolver::kBlock - skip, span = slots - 1 - skip;
            run((total * at + span - 1) / span);
        }
    }
};

Convolver::Convolver(const float* irL, const float* irR, int length) : len(std::max(0, length)) {
    for (int i = 0; i < std::min(len, kBlock); i++) { head[0][i] = irL[i]; head[1][i] = irR[i]; }
    static constexpr int B[3] = { 64, 1024, 8192 }, from[4] = { 64, 2048, 16384, 1 << 30 };
    for (int s = 0; s < 3 && len > from[s]; s++) stages.push_back(std::make_unique<Stage>(irL + from[s], irR + from[s], std::min(len, from[s + 1]) - from[s], B[s], s > 0));
}
Convolver::~Convolver() = default;
void Convolver::reset() { fill = 0; for (auto& h : hist) std::fill(h, h + 2 * kBlock, 0.f); for (auto& s : stages) s->reset(); }

void Convolver::process(const float* inL, const float* inR, float* outL, float* outR, int n) {
    for (int k = 0; k < n;) {
        const int m = std::min(n - k, kBlock - fill);
        std::copy(inL + k, inL + k + m, hist[0] + kBlock + fill); std::copy(inR + k, inR + k + m, hist[1] + kBlock + fill);
        float y[2][kBlock] = {};
        for (int c = 0; c < 2; c++) {
            const float* x = hist[c] + kBlock + fill;
            for (int t = 0; t < kBlock; t++) { const float h = head[c][t]; for (int i = 0; i < m; i++) y[c][i] += h * x[i - t]; }
        }
        for (auto& s : stages) for (int c = 0; c < 2; c++) { const float* o = s->out[c][s->playing].data() + s->filled + fill; for (int i = 0; i < m; i++) y[c][i] += o[i]; }
        std::copy(y[0], y[0] + m, outL + k); std::copy(y[1], y[1] + m, outR + k);
        fill += m; k += m;
        if (fill == kBlock) {
            for (auto& s : stages) s->tick(hist[0] + kBlock, hist[1] + kBlock);
            for (auto& h : hist) std::copy(h + kBlock, h + 2 * kBlock, h);
            fill = 0;
        }
    }
}

/* ---- background builds ---- */
struct ConvSlot::Core {
    std::mutex m; IrBuilder builder; uint32_t built = 0;                               // guarded by m
    std::atomic<float> spec[6] = {}; std::atomic<uint32_t> serial { 0 };               // written by the audio thread, odd = being written
    std::atomic<Convolver*> ready { nullptr }, trash { nullptr };
    ~Core() { delete ready.load(); delete trash.load(); }
    Convolver* make(const IrSpec& s) {
        std::vector<float> l, r; if (builder) builder(s, l, r); r.resize(l.size());
        return new Convolver(l.data(), r.data(), (int)l.size());
    }
    void serve() {
        delete trash.exchange(nullptr);
        const uint32_t s = serial.load(); if (s & 1) return;
        std::lock_guard g(m); if (s == built) return;
        IrSpec q; for (int i = 0; i < 6; i++) q.p[i] = spec[i].load();
        if (serial.load() != s) return;                                 // changed while reading: the next poke brings the newer one
        delete ready.exchange(make(q)); built = s;
    }
};

namespace {
class Builder {
public:
    static Builder& get() { static Builder b; return b; }
    void add(std::weak_ptr<ConvSlot::Core> c) { std::lock_guard g(m); std::erase_if(cores, [](auto& w) { return w.expired(); }); cores.push_back(std::move(c)); }
    void poke() { signal.fetch_add(1); signal.notify_one(); }            // futex wake, no lock
private:
    Builder() : thread([this] { run(); }) {}
    ~Builder() { quit = true; poke(); thread.join(); }
    void run() {
        for (;;) {
            const uint32_t seen = signal.load();                           // before testing quit: a poke in between ends the wait
            if (quit) break;
            std::vector<std::shared_ptr<ConvSlot::Core>> live;
            { std::lock_guard g(m); for (auto& w : cores) if (auto c = w.lock()) live.push_back(std::move(c)); }
            for (auto& c : live) { try { c->serve(); } catch (...) {} }    // out of memory: keep the old response
            live.clear();
            signal.wait(seen);
        }
    }
    std::mutex m; std::vector<std::weak_ptr<ConvSlot::Core>> cores; std::atomic<uint32_t> signal { 0 }; std::atomic<bool> quit { false }; std::thread thread;
};
} // namespace

ConvSlot::ConvSlot() : core(std::make_shared<Core>()) { Builder::get().add(core); }
ConvSlot::~ConvSlot() { delete cur; delete old; }
void ConvSlot::setBuilder(IrBuilder b) { std::lock_guard g(core->m); core->builder = std::move(b); }
void ConvSlot::prepare(double sr) {
    std::lock_guard g(core->m); delete cur; delete old; cur = old = nullptr; delete core->ready.exchange(nullptr); core->built = core->serial.load();
    fadeLen = std::max(1, (int)(.08 * sr)); warmMax = (int)(.35 * sr); warm = pos = fadeEnd = 0; want = target = {}; clock = allowed = 0; gap = (int)(.25 * sr);
}
void ConvSlot::buildNow(const IrSpec& s) {
    std::lock_guard g(core->m); delete old; old = nullptr; delete cur; cur = core->make(s); want = target = s; pos = fadeEnd = 0;
    delete core->ready.exchange(nullptr); core->built = core->serial.load();
}
void ConvSlot::start(Convolver* next) {
    old = cur; cur = next; pos = 0; warm = std::min(next->length(), warmMax); fadeEnd = old ? warm + fadeLen : 0;
}
void ConvSlot::request(const IrSpec& s) {
    if (offline) { target = s; return; }
    if (s == want) return;
    want = s; const uint32_t n = core->serial.load(); core->serial.store(n + 1); for (int i = 0; i < 6; i++) core->spec[i].store(s.p[i]); core->serial.store(n + 2); Builder::get().poke();
}
void ConvSlot::process(const float* inL, const float* inR, float* outL, float* outR, int n) {
    if (!offline && !old && core->ready.load()) if (Convolver* next = core->ready.exchange(nullptr)) start(next);
    for (int k = 0; k < n;) {
        if (pending() && clock >= allowed) {
            // offline: swap at exactly this frame; the previous change is complete by then
            std::lock_guard g(core->m); delete old; old = nullptr; start(core->make(target)); want = target;
            delete core->ready.exchange(nullptr); core->built = core->serial.load(); allowed = clock + std::max(gap, fadeEnd);
        }
        const int m = pending() ? (int)std::min<int64_t>(n - k, allowed - clock) : n - k;
        mixDown(inL + k, inR + k, outL + k, outR + k, m); k += m; clock += m;
    }
}
void ConvSlot::mixDown(const float* inL, const float* inR, float* outL, float* outR, int n) {
    float a[2][128];
    const bool changing = old && pos < fadeEnd;
    if (changing) old->process(inL, inR, a[0], a[1], n);
    if (cur) cur->process(inL, inR, outL, outR, n); else { std::fill(outL, outL + n, 0.f); std::fill(outR, outR + n, 0.f); }
    // the new response first runs muted until its history is filled, then takes over with equal gain
    if (changing) for (int i = 0; i < n; i++) {
        const float g = clampv((float)(pos - warm) / (float)fadeLen, 0.f, 1.f);
        if (g < 1) { outL[i] = a[0][i] + g * (outL[i] - a[0][i]); outR[i] = a[1][i] + g * (outR[i] - a[1][i]); }   // past the fade: exactly the new one
        if (pos < fadeEnd) pos++;
    }
    // offline keeps the old one until the next swap: nothing is handed to the background thread
    if (old && !offline && pos >= fadeEnd) { Convolver* none = nullptr; if (core->trash.compare_exchange_strong(none, old)) { old = nullptr; Builder::get().poke(); } }
}

/* ---- sample rate of impulse responses ---- */
void resampleIr(std::vector<float>& h, double from, double to) {
    if (h.empty() || from == to) return;
    constexpr int kPhases = 512; const double step = from / to, cut = std::min(1.0, to / from); const int half = (int)std::ceil(16 / cut), taps = 2 * half;
    std::vector<float> table((size_t)((kPhases + 1) * taps));
    for (int p = 0; p <= kPhases; p++) for (int k = 0; k < taps; k++) {
        const double t = (double)p / kPhases + half - 1 - k, x = 3.141592653589793 * cut * t, w = .42 + .5 * std::cos(3.141592653589793 * t / half) + .08 * std::cos(6.283185307179586 * t / half);
        table[(size_t)(p * taps + k)] = (float)((std::abs(x) < 1e-9 ? 1 : std::sin(x) / x) * cut * w * step);   // step keeps the frequency response, not the peak value
    }
    const int len = (int)h.size(); std::vector<float> out((size_t)std::ceil(len / step));
    for (size_t m = 0; m < out.size(); m++) {
        const double at = (double)m * step; const int i = (int)at; const double ph = (at - i) * kPhases; const int p = (int)ph; const float f = (float)(ph - p);
        const float* a = table.data() + (size_t)(p * taps); const float* b = a + taps; float y = 0;
        for (int k = std::max(0, half - 1 - i), end = std::min(taps, len - i + half - 1); k < end; k++) y += h[(size_t)(i - half + 1 + k)] * (a[k] + f * (b[k] - a[k]));
        out[m] = y;
    }
    h = std::move(out);
}

/* ---- front end ---- */
void ConvFront::prepare(double sampleRate) {
    sr = sampleRate; for (auto& d : dl) d.prepare((int)(.3 * sr) + 2); hp.reset(); lp.reset(); pre.time(.04, sr); lc.time(.012, sr / kGrid); hc.time(.012, sr / kGrid);
    pre.y = pre.t; lc.snap(lc.t); hc.snap(hc.t); count = 0; dirty = true;
}
void ConvFront::process(const float* inL, const float* inR, float* outL, float* outR, int n) {
    const float most = (float)(.3 * sr);
    for (int i = 0; i < n; i++) {
        dl[0].push(inL[i]); dl[1].push(inR[i]);
        const float d = clampv((float)pre.next(), 0.f, most); outL[i] = dl[0].lin(d); outR[i] = dl[1].lin(d);
    }
    for (int k = 0; k < n;) {
        if (count == 0) {
            if (dirty) {
                lc.skip(1); hc.skip(1); if (std::abs(lc.t - lc.y) < 1e-4f * lc.t && std::abs(hc.t - hc.y) < 1e-4f * hc.t) { lc.y = lc.t; hc.y = hc.t; dirty = false; }
                hp.set(Svf::HP, lc.y, -3, 0, sr); lp.set(Svf::LP, hc.y, -3, 0, sr);
            }
            count = kGrid;
        }
        const int m = std::min(count, n - k); hp.process(outL + k, outR + k, m); lp.process(outL + k, outR + k, m); count -= m; k += m;
    }
}
} // namespace tk
