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

constexpr int kBlockB = Convolver::kBlock, kSizes[3] = { 64, 1024, 8192 }, kFrom[4] = { 64, 2048, 16384, 1 << 30 };
constexpr int kFftCost = 8;                                             // one FFT costs about as much as 8 spectrum products

/** transforms work = L + iR and separates the two real spectra into s: [Lre Lim Rre Rim][bins] */
void split(const SplitFft& fft, int N, float* zr, float* zi, float* s) {
    const int bins = N / 2 + 1; fft.forward(zr, zi);
    for (int k = 0; k < bins; k++) {
        const int a = fft.rev[(size_t)k], b = fft.rev[(size_t)((N - k) & (N - 1))];
        s[k] = .5f * (zr[a] + zr[b]); s[bins + k] = .5f * (zi[a] - zi[b]); s[2 * bins + k] = .5f * (zi[a] + zi[b]); s[3 * bins + k] = .5f * (zr[b] - zr[a]);
    }
}
int partitions(int length, int stage) { return std::max(0, std::min(length, kFrom[stage + 1]) - kFrom[stage] + kSizes[stage] - 1) / kSizes[stage]; }
} // namespace

/** input side: the last samples and their spectra, shared by all impulse responses that run on the same signal */
struct Convolver::History {
    struct Stage {
        int B = 0, N = 0, bins = 0, cap = 0, filled = 0, newest = 0; bool transformed = true;
        std::vector<float> X, work[2], in[2];
        float* spectrum(int age) { return X.data() + (size_t)(4 * bins) * (size_t)((newest - age + cap) % cap); }
        void transform() { newest = (newest + 1) % cap; split(fftFor(N), N, work[0].data(), work[1].data(), spectrum(0)); transformed = true; }
    };
    float hist[2][2 * kBlockB] = {}; int fill = 0, stages = 0; Stage s[3];
    explicit History(int length) {
        for (; stages < 3 && length > kFrom[stages]; stages++) {
            Stage& x = s[stages]; x.B = kSizes[stages]; x.N = 2 * x.B; x.bins = x.B + 1; x.cap = partitions(length, stages);
            x.X.assign((size_t)(4 * x.bins) * (size_t)x.cap, 0.f); for (auto& v : x.work) v.assign((size_t)x.N, 0.f); for (auto& v : x.in) v.assign((size_t)x.N, 0.f);
        }
    }
    void reset() {
        fill = 0; for (auto& h : hist) std::fill(h, h + 2 * kBlockB, 0.f);
        for (int i = 0; i < stages; i++) { Stage& x = s[i]; std::fill(x.X.begin(), x.X.end(), 0.f); for (auto& v : x.work) std::fill(v.begin(), v.end(), 0.f); for (auto& v : x.in) std::fill(v.begin(), v.end(), 0.f); x.filled = x.newest = 0; x.transformed = true; }
    }
};

/** impulse response side: spectra of its partitions and the output they are producing */
struct Convolver::Kernel {
    struct Stage {
        int count = 0, done = 0, tasks = 0, playing = 0; bool busy = false, sounding = false;
        std::vector<float> H, Y, work[2], out[2][2];                    // spectra: [partition][Lre Lim Rre Rim][bins]
    };
    float head[2][kBlockB] = {}; int len = 0, stages = 0; Stage s[3]; IrSpec spec;

    Kernel(const float* irL, const float* irR, int length, int maxStages) : len(std::max(0, length)) {
        for (int i = 0; i < std::min(len, kBlockB); i++) { head[0][i] = irL[i]; head[1][i] = irR[i]; }
        for (; stages < maxStages && len > kFrom[stages]; stages++) {
            Stage& x = s[stages]; const int B = kSizes[stages], N = 2 * B, bins = B + 1, from = kFrom[stages]; x.count = partitions(len, stages);
            const size_t spec_ = (size_t)(4 * bins); x.H.assign(spec_ * (size_t)x.count, 0.f); x.Y.assign(spec_, 0.f);
            for (auto& w : x.work) w.assign((size_t)N, 0.f); for (auto& a : x.out) for (auto& v : a) v.assign((size_t)B, 0.f);
            const float k = 1.f / (float)N;                             // the inverse FFT scaling is folded into H
            for (int p = 0; p < x.count; p++) {
                const int a = from + p * B, m = std::min(B, std::min(len, kFrom[stages + 1]) - a);
                for (auto& w : x.work) std::fill(w.begin(), w.end(), 0.f);
                for (int i = 0; i < m; i++) { x.work[0][(size_t)i] = irL[a + i] * k; x.work[1][(size_t)i] = irR[a + i] * k; }
                split(fftFor(N), N, x.work[0].data(), x.work[1].data(), x.H.data() + spec_ * (size_t)p);
            }
        }
    }
    /** every stage has delivered output */
    bool ready() const { for (int i = 0; i < stages; i++) if (!s[i].sounding) return false; return true; }
    /** forgets all output and progress (not the response itself) */
    void reset() {
        for (int i = 0; i < stages; i++) { Stage& x = s[i]; std::fill(x.Y.begin(), x.Y.end(), 0.f); for (auto& a : x.out) for (auto& v : a) std::fill(v.begin(), v.end(), 0.f); x.done = x.tasks = x.playing = 0; x.busy = x.sounding = false; }
    }
    void begin(int i) { Stage& x = s[i]; std::fill(x.Y.begin(), x.Y.end(), 0.f); x.done = kFftCost; x.tasks = 0; x.busy = true; }
    /** spectrum products, then the inverse FFT, until `target` cost units of the block are done */
    void run(int i, History::Stage& in, int target) {
        Stage& x = s[i];
        while (x.tasks <= x.count && x.done < target) {
            if (x.tasks < x.count) {
                const float* h = x.H.data() + (size_t)(4 * in.bins) * (size_t)x.tasks; const float* v = in.spectrum(x.tasks);
                for (int c = 0; c < 2; c++) { const int o = 2 * c * in.bins; mac(x.Y.data() + o, x.Y.data() + o + in.bins, v + o, v + o + in.bins, h + o, h + o + in.bins, in.bins); }
                x.done++;
            } else { inverse(i, in.B, in.N, in.bins); x.done += kFftCost; }
            x.tasks++;
        }
    }
    void inverse(int i, int B, int N, int bins) {
        Stage& x = s[i]; const SplitFft& fft = fftFor(N);
        float *zr = x.work[0].data(), *zi = x.work[1].data(); const float *lr = x.Y.data(), *li = lr + bins, *rr = li + bins, *ri = rr + bins;
        for (int k = 0; k < bins; k++) {
            const int a = fft.rev[(size_t)k], b = fft.rev[(size_t)((N - k) & (N - 1))];
            zr[b] = lr[k] + ri[k]; zi[b] = rr[k] - li[k]; zr[a] = lr[k] - ri[k]; zi[a] = li[k] + rr[k];
        }
        fft.inverse(zr, zi); std::copy(zr + B, zr + N, x.out[0][1 - x.playing].begin()); std::copy(zi + B, zi + N, x.out[1][1 - x.playing].begin());
    }
    int total(int i) const { return s[i].count + 2 * kFftCost; }
    /** output of the next m frames of the running 64-sample block */
    void output(const History& h, float* outL, float* outR, int m) const {
        float y[2][kBlockB] = {};
        for (int c = 0; c < 2; c++) {
            const float* x = h.hist[c] + kBlockB + h.fill;
            for (int t = 0; t < kBlockB; t++) { const float g = head[c][t]; for (int i = 0; i < m; i++) y[c][i] += g * x[i - t]; }
        }
        for (int i = 0; i < std::min(stages, h.stages); i++) for (int c = 0; c < 2; c++) { const float* o = s[i].out[c][s[i].playing].data() + h.s[i].filled + h.fill; for (int k = 0; k < m; k++) y[c][k] += o[k]; }
        std::copy(y[0], y[0] + m, outL); std::copy(y[1], y[1] + m, outR);
    }
};

namespace {
/** stores m frames of input; they must not cross a 64-sample boundary */
void push(Convolver::History& h, const float* inL, const float* inR, int m) {
    std::copy(inL, inL + m, h.hist[0] + kBlockB + h.fill); std::copy(inR, inR + m, h.hist[1] + kBlockB + h.fill);
}
/** advances by m frames; at block boundaries the spectra and the kernels' next outputs are computed */
void advance(Convolver::History& h, Convolver::Kernel* const* k, int nk, int m) {
    h.fill += m; if (h.fill < kBlockB) return;
    h.fill = 0;
    for (int i = 0; i < h.stages; i++) {
        auto& in = h.s[i]; const bool later = i > 0;
        std::copy(h.hist[0] + kBlockB, h.hist[0] + 2 * kBlockB, in.in[0].begin() + in.B + in.filled); std::copy(h.hist[1] + kBlockB, h.hist[1] + 2 * kBlockB, in.in[1].begin() + in.B + in.filled);
        in.filled += kBlockB;
        if (in.filled == in.B) {
            for (int j = 0; j < nk; j++) if (later && i < k[j]->stages && k[j]->s[i].busy) { auto& x = k[j]->s[i]; k[j]->run(i, in, k[j]->total(i)); x.playing = 1 - x.playing; x.sounding = true; }
            if (!in.transformed) in.transform();
            for (int c = 0; c < 2; c++) { std::copy(in.in[c].begin(), in.in[c].end(), in.work[c].begin()); std::copy(in.in[c].begin() + in.B, in.in[c].end(), in.in[c].begin()); }
            in.filled = 0; in.transformed = false;
            if (!later) in.transform();
            for (int j = 0; j < nk; j++) if (i < k[j]->stages) {
                k[j]->begin(i);
                if (!later) { auto& x = k[j]->s[i]; k[j]->run(i, in, k[j]->total(i)); x.playing = 1 - x.playing; x.sounding = true; }
            }
        } else if (later) {
            // the largest stage starts one sub-block later, so that the forward FFTs of both large stages do not coincide
            const int slots = in.B / kBlockB, skip = in.B > 1024 ? 1 : 0, at = in.filled / kBlockB - skip, span = slots - 1 - skip;
            if (at <= 0) continue;
            if (!in.transformed) in.transform();
            for (int j = 0; j < nk; j++) if (i < k[j]->stages && k[j]->s[i].busy) k[j]->run(i, in, (k[j]->total(i) * at + span - 1) / span);
        }
    }
    for (auto& x : h.hist) std::copy(x + kBlockB, x + 2 * kBlockB, x);
}
} // namespace

Convolver::Convolver(const float* irL, const float* irR, int length) : in(std::make_unique<History>(length)), ir(std::make_unique<Kernel>(irL, irR, length, 3)) {}
Convolver::~Convolver() = default;
int Convolver::length() const { return ir->len; }
void Convolver::reset() { in->reset(); ir->reset(); }
void Convolver::process(const float* inL, const float* inR, float* outL, float* outR, int n) {
    Kernel* k = ir.get();
    for (int at = 0; at < n;) {
        const int m = std::min(n - at, kBlockB - in->fill);
        push(*in, inL + at, inR + at, m); k->output(*in, outL + at, outR + at, m); advance(*in, &k, 1, m); at += m;
    }
}

/* ---- background builds ---- */
struct ConvSlot::Core {
    std::mutex m; IrBuilder builder; uint32_t built = 0; int stages = 3, limit = 0;     // guarded by m
    std::atomic<float> spec[6] = {}; std::atomic<uint32_t> serial { 0 };               // written by the audio thread, odd = being written
    std::atomic<Kernel*> ready { nullptr }, trash { nullptr };
    ~Core() { delete ready.load(); delete trash.load(); }
    Kernel* make(const IrSpec& s) {
        std::vector<float> l, r; if (builder) builder(s, l, r); r.resize(l.size());
        auto* k = new Kernel(l.data(), r.data(), std::min((int)l.size(), limit), stages); k->spec = s; return k;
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
constexpr double kPeriod = .4, kSharpFade = .08;                       // seconds between rebuilds; fade for a switch of the kind of response
} // namespace

ConvSlot::ConvSlot() : core(std::make_shared<Core>()) { Builder::get().add(core); }
ConvSlot::~ConvSlot() { clear(); }
void ConvSlot::clear() { for (auto*& k : run) { delete k; k = nullptr; } count = 0; fading = false; fade.stop(); }
void ConvSlot::setBuilder(IrBuilder b) { std::lock_guard g(core->m); core->builder = std::move(b); }
void ConvSlot::prepare(double sr, double maxSeconds) {
    std::lock_guard g(core->m); clear(); delete core->ready.exchange(nullptr); core->built = core->serial.load();
    core->limit = (int)(maxSeconds * sr) + 8192; history = std::make_unique<History>(core->limit); core->stages = history->stages;
    fade.prepare(sr); want = target = {}; clock = allowed = 0; period = (int)(kPeriod * sr);
}
void ConvSlot::buildNow(const IrSpec& s) {
    std::lock_guard g(core->m); clear(); history->reset(); run[0] = core->make(s); count = 1; want = target = s; clock = allowed = 0;
    delete core->ready.exchange(nullptr); core->built = core->serial.load();
}
int ConvSlot::irLength() const { int n = 0; for (int i = 0; i < count; i++) n = std::max(n, run[i]->len); return n; }
void ConvSlot::request(const IrSpec& s) {
    if (offline) { target = s; return; }
    if (s == want || clock < allowed) return;
    want = s; allowed = clock + period;
    const uint32_t n = core->serial.load(); core->serial.store(n + 1); for (int i = 0; i < 6; i++) core->spec[i].store(s.p[i]); core->serial.store(n + 2); Builder::get().poke();
}
void ConvSlot::process(const float* inL, const float* inR, float* outL, float* outR, int n) {
    if (!offline && count < 3 && core->ready.load()) if (Kernel* next = core->ready.exchange(nullptr)) run[count++] = next;
    for (int at = 0; at < n;) {
        // fades start and end on the 64 sample grid only: the same frames for any block split
        if (history->fill == 0) {
            if (fading && !fade.running()) retire();
            if (!fading && count > 1 && run[1]->ready()) {
                bool sharp = false; for (int i = 0; i < 6; i++) sharp |= (switches >> i & 1) && run[0]->spec.p[i] != run[1]->spec.p[i];
                fade.startSeconds(kSwitchWarm, sharp ? kSharpFade : kPeriod); fading = true;
            }
        }
        if (offline && !(target == want) && clock >= allowed && count < 3) {
            // offline: the response joins at exactly this frame
            std::lock_guard g(core->m); run[count++] = core->make(target); want = target;
            delete core->ready.exchange(nullptr); core->built = core->serial.load(); allowed = clock + period;
        }
        int m = std::min(n - at, kBlockB - history->fill);
        if (offline && !(target == want) && clock < allowed) m = (int)std::min<int64_t>(m, allowed - clock);
        push(*history, inL + at, inR + at, m);
        if (!count) { std::fill(outL + at, outL + at + m, 0.f); std::fill(outR + at, outR + at + m, 0.f); }
        else if (!fading) run[0]->output(*history, outL + at, outR + at, m);
        else {
            float a[2][kBlockB], b[2][kBlockB]; run[0]->output(*history, a[0], a[1], m); run[1]->output(*history, b[0], b[1], m);
            fade.mix(a[0], a[1], b[0], b[1], outL + at, outR + at, m);
        }
        advance(*history, run, count, m); at += m; clock += m;
    }
}
/** the old response has been faded out: the next one moves up. Freeing is left to the background thread (offline: done here). */
void ConvSlot::retire() {
    if (offline) delete run[0];
    else { Kernel* none = nullptr; if (!core->trash.compare_exchange_strong(none, run[0])) return; Builder::get().poke(); }
    run[0] = run[1]; run[1] = run[2]; run[2] = nullptr; count--; fading = false;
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
