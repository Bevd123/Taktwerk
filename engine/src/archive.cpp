// The compact project file (".taktwerk"). Little endian, version 1:
//   "TKWARC\r\n", u32 version, u32 0, then chunks of { char type[4], u64 bytes, u32 crc, payload }.
//   PROJ: the project JSON without audio (crc over it).
//   SAMP: u32 metaBytes, meta (crc over it), then one { u32 bytes, u32 crc, data } per kBlock frames.
//   FILE: like SAMP, but the meta also holds a short excerpt of the decoded audio and the payload is the imported file.
//   PROJ: again, so that one damaged place cannot lose the project.
//   END : u32 number of SAMP and FILE chunks. Unknown chunk types are skipped.
// Loading salvages: whatever is damaged becomes silence and is reported; only the loss of both PROJ chunks is fatal.
// A block stores 16/24 bit material as integers (stereo decorrelation, fixed or LPC prediction, Rice coding) and
// anything else as floats, coded byte plane by byte plane where that pays and raw otherwise; all restore every bit. Blocks are independent, so threads can share them.
#include "json.hpp"
#include "safefile.h"
#include "tk/archive.h"
#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <unordered_map>

namespace tk {
namespace {
namespace fs = std::filesystem;
constexpr char kMagic[] = "TKWARC\r\n";
constexpr uint32_t kVersion = 1;
constexpr int kBlock = 4096, kPart = 256, kOrder = 12, kJob = 16 /* blocks a thread takes at once */;
constexpr uint64_t kMaxValues = 1ull << 30;     // samples x channels of one file (4 GB as floats)
constexpr int kExcerpt = 8192, kMaxShift = 4096;   // what corrects the delay of another decoder
constexpr size_t kDecoders = 4;                    // songs decoded at once: bounds the memory
enum Kind : uint8_t { Floats = 0, Planes = 1 };     // 16 and 24 are integer blocks of that depth
enum Pred : uint8_t { Constant = 64, Verbatim = 65, Lpc = 32 };

[[noreturn]] void damaged(const char* what) { throw std::runtime_error(std::string("Die Projektdatei ist beschädigt: ") + what + "."); }
struct Cancelled : std::runtime_error { Cancelled() : std::runtime_error("Abgebrochen.") {} };
/** one wrong byte in the signature is damage, not another kind of file */
bool looksLike(const void* head) { int same = 0; for (int i = 0; i < 8; i++) same += ((const char*)head)[i] == kMagic[i]; return same >= 7; }

uint32_t crc32(const uint8_t* p, size_t n) {
    static const auto table = [] {
        std::vector<uint32_t> t(8 * 256);
        for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1; t[i] = c; }
        for (uint32_t i = 0; i < 256; i++) for (int s = 1; s < 8; s++) t[(size_t)s * 256 + i] = t[t[(size_t)(s - 1) * 256 + i] & 255] ^ (t[(size_t)(s - 1) * 256 + i] >> 8);
        return t;
    }();
    const uint32_t* t = table.data();
    uint32_t c = 0xffffffffu;
    for (; n >= 8; p += 8, n -= 8) {
        uint32_t a, b; std::memcpy(&a, p, 4); std::memcpy(&b, p + 4, 4); a ^= c;
        c = t[7 * 256 + (a & 255)] ^ t[6 * 256 + (a >> 8 & 255)] ^ t[5 * 256 + (a >> 16 & 255)] ^ t[4 * 256 + (a >> 24)]
          ^ t[3 * 256 + (b & 255)] ^ t[2 * 256 + (b >> 8 & 255)] ^ t[256 + (b >> 16 & 255)] ^ t[b >> 24];
    }
    for (; n; p++, n--) c = t[(c ^ *p) & 255] ^ (c >> 8);
    return ~c;
}

/** runs job(0..jobs-1) on several threads, the caller among them; only the caller reports progress */
template <class F> void parallel(size_t jobs, F&& job, const std::function<bool(double)>& progress, double from, double to, size_t most = 8) {
    std::atomic<size_t> next { 0 }; std::atomic<bool> stop { false }; std::exception_ptr error; std::mutex lock;
    auto work = [&](bool caller) {
        try {
            for (size_t i; !stop && (i = next++) < jobs;) {
                job(i);
                if (caller && progress && !progress(from + (to - from) * (double)std::min(next.load(), jobs) / (double)jobs)) throw Cancelled();
            }
        } catch (...) { const std::lock_guard g(lock); if (!error) error = std::current_exception(); stop = true; }
    };
    std::vector<std::thread> threads;
    const size_t n = std::min({ jobs, most, (size_t)std::clamp(std::thread::hardware_concurrency(), 1u, 8u) });
    try { for (size_t i = 1; i < n; i++) threads.emplace_back(work, false); } catch (const std::system_error&) {}   // fewer threads do the same work
    work(true);
    for (auto& t : threads) t.join();
    if (error) std::rethrow_exception(error);
}

// ---- bytes ----
struct Out {
    std::vector<uint8_t> b;
    template <class T> void put(T v) { const size_t o = b.size(); b.resize(o + sizeof v); std::memcpy(b.data() + o, &v, sizeof v); }
    void str(const std::string& s) { const size_t n = std::min<size_t>(s.size(), 65535); put((uint16_t)n); b.insert(b.end(), s.begin(), s.begin() + (ptrdiff_t)n); }
};
struct In {
    const uint8_t* p; const uint8_t* end;
    const uint8_t* take(size_t n) { if ((size_t)(end - p) < n) damaged("ein Abschnitt ist zu kurz"); const auto* r = p; p += n; return r; }
    template <class T> T get() { T v; std::memcpy(&v, take(sizeof v), sizeof v); return v; }
    std::string str() { const size_t n = get<uint16_t>(); const auto* s = take(n); return std::string((const char*)s, n); }
};

// ---- bits, most significant first ----
struct BitWriter {
    uint8_t* p; uint64_t acc = 0; int n = 0;
    void put(uint32_t v, int bits) {            // bits <= 32, v < 2^bits
        acc = (acc << bits) | v; n += bits;
        if (n >= 32) { n -= 32; const uint32_t w = (uint32_t)(acc >> n); p[0] = (uint8_t)(w >> 24); p[1] = (uint8_t)(w >> 16); p[2] = (uint8_t)(w >> 8); p[3] = (uint8_t)w; p += 4; }
    }
    void rice(uint32_t u, int k) {
        uint32_t q = u >> k;
        if (q + 1 + (uint32_t)k <= 32) { put((1u << k) | (u & ((1u << k) - 1)), (int)q + 1 + k); return; }
        for (; q >= 32; q -= 32) put(0, 32);
        put(1, (int)q + 1); put(u & ((1u << k) - 1), k);
    }
    void flush() { while (n > 0) { const int m = std::min(n, 8); n -= m; *p++ = (uint8_t)((acc >> n) << (8 - m)); } }
};
struct BitReader {
    const uint8_t* p; const uint8_t* end; uint64_t acc = 0; int n = 0;   // the next bit is the top bit of acc
    void fill() {
        if (end - p >= 8) {                     // whole word at once; compilers turn the shifts into one load
            uint64_t w = 0; for (int i = 0; i < 8; i++) w = w << 8 | p[i];
            const int take = (63 - n) >> 3;
            if (take > 0) { acc |= (w >> (64 - 8 * take)) << (64 - n - 8 * take); p += take; n += 8 * take; }
            return;
        }
        while (n <= 56 && p < end) { acc |= (uint64_t)*p++ << (56 - n); n += 8; }
    }
    uint32_t get(int bits) {                    // 0..32
        if (!bits) return 0;
        if (n < bits) { fill(); if (n < bits) damaged("Audiodaten brechen ab"); }
        const uint32_t v = (uint32_t)(acc >> (64 - bits)); acc <<= bits; n -= bits; return v;
    }
    uint32_t rice(int k) {
        uint32_t q = 0;
        fill();
        while (acc == 0) { q += (uint32_t)n; n = 0; fill(); if (!n || q > (1u << 24)) damaged("Audiodaten sind ungültig"); }
        const int z = std::countl_zero(acc);
        q += (uint32_t)z; acc <<= z; acc <<= 1; n -= z + 1;
        return (q << k) | get(k);
    }
};

// ---- prediction ----
void fixedResidual(const int32_t* x, int n, int order, int32_t* r) {
    switch (order) {
        case 1: for (int i = 1; i < n; i++) r[i] = x[i] - x[i - 1]; break;
        case 2: for (int i = 2; i < n; i++) r[i] = x[i] - 2 * x[i - 1] + x[i - 2]; break;
        case 3: for (int i = 3; i < n; i++) r[i] = x[i] - 3 * x[i - 1] + 3 * x[i - 2] - x[i - 3]; break;
        case 4: for (int i = 4; i < n; i++) r[i] = x[i] - 4 * x[i - 1] + 6 * x[i - 2] - 4 * x[i - 3] + x[i - 4]; break;
        default: std::copy(x, x + n, r); break;
    }
}
struct LpcFilter { int shift = 0; int16_t c[kOrder] = {}; };
inline int64_t predict(const LpcFilter& f, const int32_t* x) { int64_t s = 0; for (int k = 0; k < kOrder; k++) s += (int64_t)f.c[k] * x[-1 - k]; return s >> f.shift; }

/** windowed autocorrelation and Levinson-Durbin; false if the block is not worth it */
bool designLpc(const int32_t* x, int n, LpcFilter& f) {
    static const auto window = [] { std::vector<float> w(kBlock); for (int i = 0; i < kBlock; i++) { const double t = std::min(1.0, std::min(i, kBlock - 1 - i) / (kBlock * .25)); w[(size_t)i] = (float)(.5 - .5 * std::cos(3.14159265358979 * t)); } return w; }();
    if (n != kBlock) return false;
    float w[kBlock + kOrder] = {};
    float* y = w + kOrder;
    for (int i = 0; i < n; i++) y[i] = (float)x[i] * window[(size_t)i];
    double r[kOrder + 1];
    for (int lag = 0; lag <= kOrder; lag++) {
        double s[8] = {};
        for (int i = 0; i < n; i += 8) for (int j = 0; j < 8; j++) s[j] += (double)(y[i + j] * y[i + j - lag]);
        r[lag] = s[0] + s[1] + s[2] + s[3] + s[4] + s[5] + s[6] + s[7];
    }
    if (r[0] <= 0) return false;
    double a[kOrder] = {}, err = r[0] * (1 + 1e-9);
    for (int i = 0; i < kOrder; i++) {
        double k = r[i + 1];
        for (int j = 0; j < i; j++) k -= a[j] * r[i - j];
        k /= err;
        if (!(std::abs(k) < 1)) break;
        double prev[kOrder]; std::copy(a, a + i, prev);
        a[i] = k;
        for (int j = 0; j < i; j++) a[j] = prev[j] - k * prev[i - 1 - j];
        err *= 1 - k * k;
        if (err <= 0) break;
    }
    double top = 0; for (const double v : a) top = std::max(top, std::abs(v));
    if (!(top > 0) || top > 1000) return false;
    int e; std::frexp(top, &e);                 // top < 2^e
    f.shift = std::clamp(14 - e, 0, 15);
    double carry = 0;
    for (int i = 0; i < kOrder; i++) { carry += a[i] * (double)(1 << f.shift); const long q = std::clamp(std::lround(carry), -32767L, 32767L); f.c[i] = (int16_t)q; carry -= (double)q; }
    return true;
}

uint32_t zig(int32_t v) { return ((uint32_t)v << 1) ^ (uint32_t)(v >> 31); }
int32_t unzig(uint32_t u) { return (int32_t)(u >> 1) ^ -(int32_t)(u & 1); }

void encodeChannel(const int32_t* in, int n, Out& out, bool lpc = true) {
    int32_t x[kBlock], res[kBlock];
    uint32_t all = 0; bool same = true;
    for (int i = 0; i < n; i++) { all |= (uint32_t)in[i]; same &= in[i] == in[0]; }
    if (same) { out.put((uint8_t)Constant); out.put(in[0]); return; }
    const int wasted = std::countr_zero(all);
    for (int i = 0; i < n; i++) x[i] = in[i] >> wasted;
    // best fixed order by the sum of its residual
    uint64_t sum[5] = {};
    for (int i = 4; i < n; i++) {
        const int32_t d0 = x[i], d1 = d0 - x[i - 1], d2 = d1 - (x[i - 1] - x[i - 2]), d3 = d2 - (x[i - 1] - 2 * x[i - 2] + x[i - 3]), d4 = d3 - (x[i - 1] - 3 * x[i - 2] + 3 * x[i - 3] - x[i - 4]);
        sum[0] += (uint32_t)std::abs(d0); sum[1] += (uint32_t)std::abs(d1); sum[2] += (uint32_t)std::abs(d2); sum[3] += (uint32_t)std::abs(d3); sum[4] += (uint32_t)std::abs(d4);
    }
    int order = n > 4 ? (int)(std::min_element(sum, sum + 5) - sum) : 0;
    uint8_t pred = (uint8_t)order;
    LpcFilter f;
    if (lpc && designLpc(x, n, f)) {
        // column by column, so that the compiler can use vector multiplies
        int64_t acc[kBlock] = {};
        for (int k = 0; k < kOrder; k++) { const int64_t c = f.c[k]; const int32_t* h = x + kOrder - 1 - k; for (int i = 0; i < n - kOrder; i++) acc[i] += c * h[i]; }
        uint64_t total = 0, out_of_range = 0;
        for (int i = kOrder; i < n; i++) { const int64_t e = x[i] - (acc[i - kOrder] >> f.shift); const auto a = (uint64_t)(e < 0 ? -e : e); out_of_range |= a >> 30; res[i] = (int32_t)e; total += a; }
        if (!out_of_range && total < sum[order]) { order = kOrder; pred = Lpc; }
    }
    if (pred != Lpc) fixedResidual(x, n, order, res);
    const size_t start = out.b.size();
    out.put(pred); out.put((uint8_t)wasted);
    if (pred == Lpc) { out.put((uint8_t)f.shift); for (const int16_t c : f.c) out.put(c); }
    for (int i = 0; i < order; i++) out.put(x[i]);
    uint8_t bits[kBlock * 5 + 256];             // with k from the mean a code averages below k + 3 bits
    BitWriter w { bits };
    for (int a = order; a < n;) {
        const int b = std::min(n, (a / kPart + 1) * kPart), m = b - a;
        uint64_t total = 0; uint32_t top = 0;
        for (int i = a; i < b; i++) { const uint32_t u = zig(res[i]); total += u; top |= u; }
        int k = 0; while (k < 28 && ((uint64_t)m << (k + 1)) <= total) k++;
        const int width = 32 - std::countl_zero(top);
        if (top == 0 || width <= k) { w.put(31, 5); w.put((uint32_t)width, 5); for (int i = a; i < b; i++) if (width) w.put(zig(res[i]), width); }   // silence and flat noise
        else { w.put((uint32_t)k, 5); for (int i = a; i < b; i++) w.rice(zig(res[i]), k); }
        a = b;
    }
    w.flush();
    const auto used = (uint32_t)(w.p - bits);
    if (out.b.size() - start + 4 + used >= 1 + (size_t)n * 4) {   // noise at full scale: keep it as it is
        out.b.resize(start); out.put((uint8_t)Verbatim);
        for (int i = 0; i < n; i++) out.put(in[i]);
        return;
    }
    out.put(used); out.b.insert(out.b.end(), bits, bits + used);
}

void decodeChannel(In& in, int n, int32_t* x) {
    const auto pred = in.get<uint8_t>();
    if (pred == Constant) { const auto v = in.get<int32_t>(); std::fill(x, x + n, v); return; }
    if (pred == Verbatim) { std::memcpy(x, in.take((size_t)n * 4), (size_t)n * 4); return; }
    const int wasted = in.get<uint8_t>();
    if (wasted > 31 || (pred > 4 && pred != Lpc)) damaged("unbekannte Audiokodierung");
    LpcFilter f;
    if (pred == Lpc) { f.shift = in.get<uint8_t>(); if (f.shift > 15) damaged("unbekannte Audiokodierung"); for (auto& c : f.c) c = in.get<int16_t>(); }
    const int order = pred == Lpc ? kOrder : pred;
    if (order > n) damaged("Audiodaten sind ungültig");
    for (int i = 0; i < order; i++) x[i] = in.get<int32_t>();
    const size_t used = in.get<uint32_t>();
    const uint8_t* data = in.take(used);
    BitReader r { data, data + used };
    for (int a = order; a < n;) {
        const int b = std::min(n, (a / kPart + 1) * kPart), k = (int)r.get(5);
        if (k == 31) { const int width = (int)r.get(5); for (int i = a; i < b; i++) x[i] = unzig(r.get(width)); }
        else if (k > 28) damaged("Audiodaten sind ungültig");
        else for (int i = a; i < b; i++) x[i] = unzig(r.rice(k));
        a = b;
    }
    // unsigned sums: nonsense input may wrap, but stays defined
    auto add = [&](int i, int64_t p) { x[i] = (int32_t)((uint32_t)x[i] + (uint32_t)(uint64_t)p); };
    switch (pred) {
        case 1: for (int i = 1; i < n; i++) add(i, x[i - 1]); break;
        case 2: for (int i = 2; i < n; i++) add(i, 2ll * x[i - 1] - x[i - 2]); break;
        case 3: for (int i = 3; i < n; i++) add(i, 3ll * x[i - 1] - 3ll * x[i - 2] + x[i - 3]); break;
        case 4: for (int i = 4; i < n; i++) add(i, 4ll * x[i - 1] - 6ll * x[i - 2] + 4ll * x[i - 3] - x[i - 4]); break;
        case Lpc: for (int i = kOrder; i < n; i++) add(i, predict(f, x + i)); break;
        default: break;
    }
    if (wasted) for (int i = 0; i < n; i++) x[i] = (int32_t)((uint32_t)x[i] << wasted);
}

/** the integers behind the floats, if every one of them comes back bit for bit */
bool toInt(const float* s, int n, float scale, int32_t* x) {
    const float back = 1 / scale;
    uint32_t wrong = 0;
    for (int i = 0; i < n; i++) {
        const float v = s[i] >= -1.f && s[i] <= 1.f ? s[i] : 0.f;     // NaN and overs fail the comparison below
        x[i] = (int32_t)(v * scale);
        wrong |= std::bit_cast<uint32_t>((float)x[i] * back) ^ std::bit_cast<uint32_t>(s[i]);
    }
    return !wrong;
}

/** floats as four byte planes, sign moved to the bottom so that the top plane is the exponent: smooth, and often compressible */
void encodePlanes(const float* const* src, int channels, int n, Out& body) {
    int32_t v[kBlock];
    for (int c = 0; c < channels; c++) for (int plane = 0; plane < 4; plane++) {
        for (int i = 0; i < n; i++) v[i] = (int32_t)(std::rotl(std::bit_cast<uint32_t>(src[c][i]), 1) >> (8 * plane) & 255);
        uint64_t steps = 0; for (int i = 1; i < n; i++) steps += (uint32_t)std::abs(v[i] - v[i - 1]);
        const size_t start = body.b.size();
        if (steps < (uint64_t)n * 48) {                     // noise (about 85 per step) is not worth trying
            body.put((uint8_t)1); encodeChannel(v, n, body, false);   // LPC gains little on byte planes
            if (body.b.size() - start < (size_t)n) continue;
            body.b.resize(start);
        }
        body.put((uint8_t)0); for (int i = 0; i < n; i++) body.put((uint8_t)v[i]);
    }
}
void decodePlanes(In& in, int channels, int n, float* const* dst) {
    int32_t v[kBlock]; uint32_t u[kBlock];
    for (int c = 0; c < channels; c++) {
        std::fill(u, u + n, 0u);
        for (int plane = 0; plane < 4; plane++) {
            const auto mode = in.get<uint8_t>();
            if (mode > 1) damaged("unbekannte Audiokodierung");
            if (mode) decodeChannel(in, n, v);
            else { const auto* b = in.take((size_t)n); for (int i = 0; i < n; i++) v[i] = b[i]; }
            for (int i = 0; i < n; i++) u[i] |= (uint32_t)(v[i] & 255) << (8 * plane);
        }
        for (int i = 0; i < n; i++) dst[c][i] = std::bit_cast<float>(std::rotr(u[i], 1));
    }
}

void encodeBlock(const float* const* src, int channels, int n, Out& out) {
    int32_t l[kBlock], r[kBlock];
    int kind = 0;
    for (const int bits : { 16, 24 }) {
        const float scale = (float)(1 << (bits - 1));
        if (toInt(src[0], n, scale, l) && (channels < 2 || toInt(src[1], n, scale, r))) { kind = bits; break; }
    }
    Out body;
    body.put((uint8_t)kind);
    if (!kind) {
        Out planes; planes.put((uint8_t)Planes); encodePlanes(src, channels, n, planes);
        if (planes.b.size() * 100 < (size_t)n * 4 * (size_t)channels * 85) body = std::move(planes);   // only for a saving worth the time it costs on loading
        else for (int c = 0; c < channels; c++) { const size_t o = body.b.size(); body.b.resize(o + (size_t)n * 4); std::memcpy(body.b.data() + o, src[c], (size_t)n * 4); }
    }
    else if (channels < 2) encodeChannel(l, n, body);
    else {
        // left/right, left/side, side/right or mid/side, whichever predicts best
        int32_t m[kBlock], s[kBlock];
        for (int i = 0; i < n; i++) { m[i] = (l[i] + r[i]) >> 1; s[i] = l[i] - r[i]; }
        auto cost = [n](const int32_t* x) { uint64_t c = 0; for (int i = 2; i < n; i++) c += (uint32_t)std::abs(x[i] - 2 * x[i - 1] + x[i - 2]); return c; };
        const uint64_t cl = cost(l), cr = cost(r), cm = cost(m), cs = cost(s), c[4] = { cl + cr, cl + cs, cs + cr, cm + cs };
        const int mode = (int)(std::min_element(c, c + 4) - c);
        body.put((uint8_t)mode);
        encodeChannel(mode == 2 ? s : mode == 3 ? m : l, n, body);
        encodeChannel(mode == 1 || mode == 3 ? s : r, n, body);
    }
    out.put((uint32_t)body.b.size()); out.put(crc32(body.b.data(), body.b.size()));
    out.b.insert(out.b.end(), body.b.begin(), body.b.end());
}

void decodeBlock(const uint8_t* data, size_t size, uint32_t crc, int channels, int n, float* const* dst) {
    if (crc32(data, size) != crc) damaged("Prüfsumme eines Audioblocks falsch");
    In in { data, data + size };
    const int kind = in.get<uint8_t>();
    if (kind == Floats) { for (int c = 0; c < channels; c++) std::memcpy(dst[c], in.take((size_t)n * 4), (size_t)n * 4); return; }
    if (kind == Planes) return decodePlanes(in, channels, n, dst);
    if (kind != 16 && kind != 24) damaged("unbekannte Audiokodierung");
    const float back = 1.f / (float)(1 << (kind - 1));
    int32_t a[kBlock], b[kBlock];
    if (channels < 2) { decodeChannel(in, n, a); for (int i = 0; i < n; i++) dst[0][i] = (float)a[i] * back; return; }
    const int mode = in.get<uint8_t>();
    if (mode > 3) damaged("unbekannte Audiokodierung");
    decodeChannel(in, n, a); decodeChannel(in, n, b);
    auto U = [](int32_t v) { return (uint32_t)v; };
    if (mode == 1) for (int i = 0; i < n; i++) b[i] = (int32_t)(U(a[i]) - U(b[i]));
    else if (mode == 2) for (int i = 0; i < n; i++) a[i] = (int32_t)(U(a[i]) + U(b[i]));
    else if (mode == 3) for (int i = 0; i < n; i++) { const uint32_t m = (U(a[i]) << 1) | (U(b[i]) & 1), s = U(b[i]); a[i] = (int32_t)(m + s) >> 1; b[i] = (int32_t)(m - s) >> 1; }
    for (int i = 0; i < n; i++) { dst[0][i] = (float)a[i] * back; dst[1][i] = (float)b[i] * back; }
}

// ---- what makes two samples the same audio ----
uint64_t mix(uint64_t h, uint64_t v) { return std::rotl(h ^ (v * 0x9e3779b185ebca87ull), 27) * 0xc2b2ae3d27d4eb4full; }
uint64_t hashFloats(const float* p, size_t n) {
    uint64_t h[4] = { 1, 2, 3, 4 };
    size_t i = 0;
    for (; i + 8 <= n; i += 8) { uint64_t v[4]; std::memcpy(v, p + i, 32); for (int k = 0; k < 4; k++) h[k] = mix(h[k], v[k]); }
    for (; i < n; i++) h[0] = mix(h[0], std::bit_cast<uint32_t>(p[i]));
    return mix(mix(mix(mix(n, h[0]), h[1]), h[2]), h[3]);
}
/** remembered per sample object (they never change), so that saving again does not read all audio again */
uint64_t contentHash(const SamplePtr& s) {
    static std::mutex lock;
    static std::unordered_map<const Sample*, std::pair<std::weak_ptr<const Sample>, uint64_t>> known;
    { const std::lock_guard g(lock); if (const auto i = known.find(s.get()); i != known.end() && i->second.first.lock() == s) return i->second.second; }
    constexpr size_t piece = 1 << 18;
    const size_t n = (size_t)s->frames(), pieces = (n + piece - 1) / piece, channels = s->ch[1].empty() ? 1 : 2;
    std::vector<uint64_t> part(pieces * channels);
    parallel(part.size(), [&](size_t i) { const size_t c = i / pieces, a = (i % pieces) * piece; part[i] = hashFloats(s->ch[c].data() + a, std::min(piece, n - a)); }, {}, 0, 0);
    uint64_t h = mix(n, channels);
    for (const uint64_t v : part) h = mix(h, v);
    const std::lock_guard g(lock);
    std::erase_if(known, [](const auto& e) { return e.second.first.expired(); });
    known[s.get()] = { s, h };
    return h;
}

struct Meta { std::string id, name, cat; double rate = 44100; float bpm = 0, bars = 0; int channels = 1; uint64_t frames = 0, hash = 0; };
Meta readMeta(In& in) {
    Meta m; m.id = in.str(); m.name = in.str(); m.cat = in.str(); m.rate = in.get<double>(); m.bpm = in.get<float>(); m.bars = in.get<float>();
    m.channels = in.get<uint8_t>(); m.frames = in.get<uint64_t>(); m.hash = in.get<uint64_t>();
    if (m.channels < 1 || m.channels > 2 || !(m.rate >= 100 && m.rate <= 1e7) || m.frames > 0x7fffffff) damaged("ungültige Angaben zu einem Sample");
    return m;
}

// ---- the file ----
struct Chunk { char type[4]; uint64_t at, size; uint32_t crc; };
struct File {
    std::ifstream f; uint64_t size = 0;
    void read(uint64_t at, void* to, size_t n) {
        f.clear(); f.seekg((std::streamoff)at);
        if (!f.read((char*)to, (std::streamsize)n)) damaged("die Datei ist abgeschnitten");
    }
    static bool knownTag(const void* t) { return !std::memcmp(t, "PROJ", 4) || !std::memcmp(t, "SAMP", 4) || !std::memcmp(t, "FILE", 4) || !std::memcmp(t, "END ", 4); }
    Chunk header(uint64_t at) {
        uint8_t h[16]; read(at, h, 16);
        Chunk c {}; std::memcpy(c.type, h, 4); std::memcpy(&c.size, h + 4, 8); std::memcpy(&c.crc, h + 12, 4); c.at = at + 16;
        return c;
    }
    bool tagAt(uint64_t at) { char t[4]; if (size - at < 16) return false; read(at, t, 4); return knownTag(t); }
    /** a chunk really starts here: its checksum agrees */
    bool genuine(uint64_t at) {
        try {
            const Chunk c = header(at);
            if (!std::memcmp(c.type, "SAMP", 4) || !std::memcmp(c.type, "FILE", 4)) { Chunk whole = c; whole.size = size - c.at; uint64_t skip; head(whole, skip); return true; }
            if (c.size > size - c.at || (!std::memcmp(c.type, "END ", 4) && c.size != 4)) return false;
            std::vector<uint8_t> b((size_t)c.size); read(c.at, b.data(), b.size()); return crc32(b.data(), b.size()) == c.crc;
        } catch (const std::runtime_error&) { return false; }
    }
    /** next genuine chunk at or after `from`, else the file size */
    uint64_t scan(uint64_t from) {
        std::vector<char> b;
        for (uint64_t at = from; at + 16 <= size; at += 1 << 20) {
            b.resize((size_t)std::min<uint64_t>((1 << 20) + 3, size - at)); read(at, b.data(), b.size());
            for (size_t i = 0; i + 4 <= b.size() && i < (1u << 20); i++) if (knownTag(&b[i]) && at + i + 16 <= size && genuine(at + i)) return at + i;
        }
        return size;
    }
    /** header and chunk table. Damaged lengths are bridged by looking for the next chunk; nothing is allocated from an unchecked length */
    std::vector<Chunk> open(const fs::path& path) {
        f.open(path, std::ios::binary);
        std::error_code ec; size = fs::file_size(path, ec);
        if (!f || ec) throw std::runtime_error("Datei kann nicht gelesen werden.");
        uint8_t first[16];
        if (size < 16) damaged("die Datei ist abgeschnitten");
        read(0, first, 16);
        if (!looksLike(first)) throw std::runtime_error("Die Datei ist kein Taktwerk-Projekt.");
        uint32_t version; std::memcpy(&version, first + 8, 4);
        if (version > kVersion) throw std::runtime_error("Die Projektdatei stammt von einer neueren Version von Taktwerk.");
        std::vector<Chunk> out;
        int searches = 0;
        for (uint64_t at = 16; size - at >= 16 && out.size() < 100000;) {
            Chunk c = header(at);
            const bool fits = c.size <= size - c.at;
            uint64_t next = fits ? c.at + c.size : size;
            if (!fits || (next != size && !tagAt(next))) {
                if (++searches > 1000) break;
                const uint64_t found = scan(knownTag(c.type) ? c.at : at + 1);
                if (!fits || found < next) { next = found; c.size = next > c.at ? std::min(c.size, next - c.at) : 0; }
            }
            out.push_back(c);
            if (!std::memcmp(c.type, "END ", 4)) break;
            at = next;
        }
        return out;
    }
    /** verified head of a SAMP or FILE chunk; `payload` is where the rest starts, relative to the chunk */
    std::vector<uint8_t> head(const Chunk& c, uint64_t& payload) {
        uint32_t n = 0;
        if (c.size >= 4) read(c.at, &n, 4);
        if (c.size < 4 || n > 300000 || n > c.size - 4) damaged("ein Sample-Abschnitt ist ungültig");
        std::vector<uint8_t> b(n);
        read(c.at + 4, b.data(), n);
        if (crc32(b.data(), n) != c.crc) damaged("Prüfsumme eines Sample-Kopfs falsch");
        payload = 4 + n;
        return b;
    }
    Meta meta(const Chunk& c, uint64_t& payload) { const auto b = head(c, payload); In in { b.data(), b.data() + b.size() }; return readMeta(in); }
};
struct Block { const uint8_t* data; size_t size; uint32_t crc; };
/** splits the audio part of a chunk; fails unless all blocks for `frames` are really there */
std::vector<Block> blocksOf(const std::vector<uint8_t>& b, uint64_t frames) {
    const size_t n = (size_t)((frames + kBlock - 1) / kBlock);
    if (n > b.size() / 9) damaged("Audiodaten fehlen");
    std::vector<Block> out(n);
    In in { b.data(), b.data() + b.size() };
    for (auto& k : out) { k.size = in.get<uint32_t>(); k.crc = in.get<uint32_t>(); k.data = in.take(k.size); }
    if (in.p != in.end) damaged("ein Sample-Abschnitt ist ungültig");
    return out;
}

/** audio of samples that are already in the file at `path`, by content hash */
struct Previous {
    File file; std::unordered_map<uint64_t, std::pair<Meta, Chunk>> samples; std::unordered_map<uint64_t, uint64_t> skip;
    explicit Previous(const fs::path& path) {
        try {
            for (const auto& c : file.open(path)) if (!std::memcmp(c.type, "SAMP", 4)) { uint64_t blocks; const Meta m = file.meta(c, blocks); samples.emplace(m.hash, std::make_pair(m, c)); skip[m.hash] = blocks; }
        } catch (const std::exception&) { samples.clear(); }   // no file yet, or not a readable archive
    }
    /** false if there is nothing intact to copy */
    bool copy(uint64_t hash, const Meta& want, std::vector<uint8_t>& out) {
        const auto i = samples.find(hash);
        if (i == samples.end() || i->second.first.frames != want.frames || i->second.first.channels != want.channels) return false;
        try {
            const Chunk& c = i->second.second; const uint64_t from = skip[hash];
            out.resize((size_t)(c.size - from));
            file.read(c.at + from, out.data(), out.size());
            const auto blocks = blocksOf(out, want.frames);
            std::atomic<bool> good { true };
            parallel((blocks.size() + kJob - 1) / kJob, [&](size_t j) { for (size_t k = j * kJob; k < std::min(blocks.size(), (j + 1) * kJob); k++) if (crc32(blocks[k].data, blocks[k].size) != blocks[k].crc) good = false; }, {}, 0, 0);
            return good;
        } catch (const std::runtime_error&) { return false; }
    }
};

std::vector<uint8_t> pack(const Sample& s, const std::function<bool(double)>& progress, double from, double to) {
    const size_t frames = (size_t)s.frames(), blocks = (frames + kBlock - 1) / kBlock;
    const int channels = s.ch[1].empty() ? 1 : 2;
    if (channels == 2 && s.ch[1].size() != frames) throw std::runtime_error("Kann nicht speichern: Sample mit ungleich langen Kanälen.");
    std::vector<Out> part((blocks + kJob - 1) / kJob);
    parallel(part.size(), [&](size_t j) {
        for (size_t k = j * kJob; k < std::min(blocks, (j + 1) * kJob); k++) {
            const size_t a = k * kBlock;
            const float* src[2] = { s.ch[0].data() + a, channels == 2 ? s.ch[1].data() + a : nullptr };
            encodeBlock(src, channels, (int)std::min<size_t>(kBlock, frames - a), part[j]);
        }
    }, progress, from, to);
    size_t total = 0; for (const auto& p : part) total += p.b.size();
    std::vector<uint8_t> out; out.reserve(total);
    for (auto& p : part) { out.insert(out.end(), p.b.begin(), p.b.end()); p.b = {}; }
    return out;
}

void writeChunk(SafeFile& f, const char* type, uint64_t size, uint32_t crc) {
    f.write(type, 4); f.write(&size, 8); f.write(&crc, 4);
}
/** chunk with a checked head (u32 length, head) followed by the payload */
void writeSample(SafeFile& f, const char* type, const Out& head, const std::vector<uint8_t>& payload) {
    const auto n = (uint32_t)head.b.size();
    writeChunk(f, type, 4 + (uint64_t)n + payload.size(), crc32(head.b.data(), n));
    f.write(&n, 4); f.write(head.b.data(), n); f.write(payload.data(), payload.size());
}

// ---- imported files ----
std::mutex decoderLock;
AudioDecoder decoder;

struct Excerpt { uint64_t at = 0; float peak = 0; std::vector<int16_t> pcm; };
float monoAt(const std::vector<float>& l, const std::vector<float>& r, long i) {
    if (i < 0 || i >= (long)l.size()) return 0;
    return r.size() == l.size() ? (l[(size_t)i] + r[(size_t)i]) * .5f : l[(size_t)i];
}
/** a stretch around the middle with as much movement as possible: an unambiguous place to line up */
Excerpt excerptOf(const Sample& s) {
    Excerpt e;
    const long n = s.frames(), len = std::min<long>(n, kExcerpt);
    double best = -1;
    for (const double where : { .5, .4, .6, .3, .7, .2, .8 }) {
        const long at = std::clamp((long)((double)n * where) - len / 2, 0L, n - len);
        double moved = 0; for (long i = at + 1; i < at + len; i++) { const double d = monoAt(s.ch[0], s.ch[1], i) - monoAt(s.ch[0], s.ch[1], i - 1); if (std::isfinite(d)) moved += d * d; }
        if (moved > best * 1.5) { best = moved; e.at = (uint64_t)at; }
    }
    for (long i = 0; i < len; i++) { const float x = std::abs(monoAt(s.ch[0], s.ch[1], (long)e.at + i)); if (x <= 100) e.peak = std::max(e.peak, x); }
    for (long i = 0; i < len; i++) { const float x = e.peak > 0 ? monoAt(s.ch[0], s.ch[1], (long)e.at + i) / e.peak : 0; e.pcm.push_back((int16_t)std::lround(x >= -1 && x <= 1 ? x * 32767 : 0)); }
    return e;
}
/** how many frames later than at import the audio now appears; 0 if the excerpt cannot be found */
long shiftOf(const Audio& a, const Excerpt& e) {
    if (e.pcm.empty() || e.peak <= 0) return 0;
    std::vector<float> want; for (const int16_t v : e.pcm) want.push_back((float)v * e.peak / 32767.f);
    const long len = (long)want.size(), from = (long)e.at - kMaxShift;
    std::vector<float> have((size_t)(len + 2 * kMaxShift));
    for (size_t i = 0; i < have.size(); i++) have[i] = monoAt(a.l, a.r, from + (long)i);
    double energy = 0; for (const float v : want) energy += (double)v * v;
    double best = energy * .25; long shift = 0;          // worse than this is not the same audio
    for (long k = 0; k <= 2 * kMaxShift; k++) {
        const long lag = k & 1 ? (k + 1) / 2 : -k / 2;    // small shifts first, so that they win ties
        const float* h = have.data() + kMaxShift + lag;
        double sum = 0;
        for (long i = 0; i < len && sum < best; i += 64) { float s = 0; for (long j = i; j < std::min(len, i + 64); j++) s += (h[j] - want[(size_t)j]) * (h[j] - want[(size_t)j]); sum += s; }
        if (sum < best) { best = sum; shift = lag; }
    }
    return shift;
}

struct Original { std::weak_ptr<const Sample> sample; uint64_t hash; Excerpt excerpt; };
std::mutex originalsLock;
std::unordered_map<const Sample*, Original> originals;      // silent stand-ins -> what the file said about them

std::string quoted(const std::string& name) { return "\xe2\x80\x9e" + name + "\xe2\x80\x9c"; }
std::shared_ptr<Sample> silence(const Meta& m, uint64_t& values) {
    auto s = std::make_shared<Sample>(); s->id = m.id; s->name = m.name; s->cat = m.cat; s->sampleRate = m.rate; s->bpm = m.bpm; s->bars = m.bars;
    // what a hostile file claims is bounded; so is everything real projects contain
    if (m.frames * (uint64_t)m.channels <= (kMaxValues / 2) - std::min(values, kMaxValues / 2)) { values += m.frames * (uint64_t)m.channels; for (int c = 0; c < m.channels; c++) s->ch[c].assign((size_t)m.frames, 0.f); }
    return s;
}
/** the blocks of a SAMP chunk that are still intact, in their places; after a damaged length it looks for the next one */
std::vector<Block> salvageBlocks(const std::vector<uint8_t>& b, size_t n) {
    std::vector<Block> out(n, Block { nullptr, 0, 0 });
    constexpr size_t most = kBlock * 2 * 9 + 64;
    auto at = [&](size_t o, Block& k) {
        if (o + 8 > b.size()) return false;
        uint32_t len; std::memcpy(&len, &b[o], 4); std::memcpy(&k.crc, &b[o + 4], 4);
        if (len < 2 || len > most || len > b.size() - o - 8) return false;
        k.data = b.data() + o + 8; k.size = len; return true;
    };
    int searches = 0;
    for (size_t o = 0, i = 0; i < n && o < b.size(); i++) {
        Block k {}, after {};
        const bool here = at(o, k);
        if (here) out[i] = k;
        const size_t next = here ? o + 8 + k.size : b.size();
        if (here && (next == b.size() || at(next, after) || crc32(k.data, k.size) == k.crc)) { o = next; continue; }
        if (++searches > 64) break;
        size_t q = o + 1;
        while (q < b.size() && !(at(q, after) && crc32(after.data, after.size) == after.crc)) q++;
        if (q >= b.size()) break;
        // if the blocks from here reach the end exactly, their number says where they belong
        size_t count = 0, e = q; Block t {}; while (at(e, t)) { e += 8 + t.size; count++; }
        if (e == b.size() && count < n - i) i = n - count - 1;
        o = q;
    }
    return out;
}
struct Imported { Meta m; std::string type; Excerpt excerpt; uint64_t at = 0, size = 0; uint32_t crc = 0; };
SamplePtr decodeImported(const Imported& j, std::shared_ptr<const std::vector<uint8_t>> bytes, const AudioDecoder& decode) {
    const std::string song = "Der Song \xe2\x80\x9e" + j.m.name + "\xe2\x80\x9c kann nicht geladen werden: ";
    Audio a;
    try { a = decode(*bytes, j.type); }
    catch (const std::bad_alloc&) { throw; }
    catch (const std::exception& e) { throw std::runtime_error(song + e.what()); }
    const auto frames = (size_t)j.m.frames;
    if (a.l.empty() && frames) throw std::runtime_error(song + "die gespeicherte Audiodatei (" + j.type + ") lässt sich nicht dekodieren.");
    const size_t got = a.l.size(), slack = 65536 + frames / 100;
    if (got > frames + slack || got + slack < frames) throw std::runtime_error(song + "die dekodierte Länge passt nicht zum Projekt.");
    auto s = std::make_shared<Sample>();
    s->id = j.m.id; s->name = j.m.name; s->cat = j.m.cat; s->sampleRate = j.m.rate; s->bpm = j.m.bpm; s->bars = j.m.bars; s->fileType = j.type; s->file = std::move(bytes);
    const bool stereo = j.m.channels == 2;
    const std::vector<float>& right = a.r.size() == got ? a.r : a.l;
    bool same = got == frames && (!stereo || a.r.size() == got);
    if (same) {
        s->ch[0] = a.l; if (stereo) s->ch[1] = right;
        same = contentHash(s) == j.m.hash;
    }
    if (!same) {
        // another decoder (version): keep the audio where the beat grid expects it
        const bool resampled = a.sampleRate > 0 && std::abs(a.sampleRate - j.m.rate) > .5;
        if (resampled) s->sampleRate = a.sampleRate;
        const long shift = resampled ? 0 : shiftOf(a, j.excerpt);
        const size_t n = resampled ? got : frames;
        for (int c = 0; c < j.m.channels; c++) {
            const auto& from = c ? right : a.l;
            std::vector<float> to(n, 0.f);
            const long first = std::max(0L, -shift), end = std::min((long)n, (long)got - shift);
            if (end > first) std::copy(from.begin() + (first + shift), from.begin() + (end + shift), to.begin() + first);
            s->ch[c] = std::move(to);
        }
    }
    return s;
}
} // namespace

void setAudioDecoder(AudioDecoder d) { const std::lock_guard g(decoderLock); decoder = std::move(d); }

bool isArchive(const std::string& path) {
    std::ifstream f(utf8Path(path), std::ios::binary);
    char head[8];
    return f.read(head, 8) && looksLike(head);
}

void saveArchive(const Project& p, const std::string& path, std::function<bool(double)> progress) {
    const std::string json = p.save(false);
    uint64_t all = 1, done = 0, values = 0; uint32_t count = 0;
    for (const auto& [id, s] : p.samples) { all += (uint64_t)s->frames(); values += (uint64_t)s->frames() * (s->ch[1].empty() ? 1 : 2); }
    if (values > kMaxValues) throw std::runtime_error("Kann nicht speichern: zu viel Audio für eine Datei (mehr als etwa drei Stunden Stereo).");
    auto old = std::make_unique<Previous>(utf8Path(path));
    SafeFile f(path);
    const uint32_t zero = 0;
    f.write(kMagic, 8); f.write(&kVersion, 4); f.write(&zero, 4);
    auto project = [&] { writeChunk(f, "PROJ", json.size(), crc32((const uint8_t*)json.data(), json.size())); f.write(json.data(), json.size()); };
    project();
    for (const auto& [id, s] : p.samples) {
        Meta m { id, s->name, s->cat, s->sampleRate, s->bpm, s->bars, s->ch[1].empty() ? 1 : 2, (uint64_t)s->frames(), contentHash(s) };
        const double from = (double)done / (double)all; done += m.frames;
        const bool imported = s->file && !s->file->empty();
        Excerpt e;
        bool stand = false;                 // a song that could not be decoded: repeat what was known about it
        if (imported) {
            const std::lock_guard g(originalsLock);
            if (const auto i = originals.find(s.get()); i != originals.end() && i->second.sample.lock() == s) { m.hash = i->second.hash; e = i->second.excerpt; stand = true; }
        }
        Out head; head.str(m.id); head.str(m.name); head.str(m.cat); head.put(m.rate); head.put(m.bpm); head.put(m.bars); head.put((uint8_t)m.channels); head.put(m.frames); head.put(m.hash);
        std::vector<uint8_t> audio;
        if (imported) {
            if (!stand) e = excerptOf(*s);
            head.str(s->fileType); head.put(e.at); head.put(e.peak); head.put((uint32_t)e.pcm.size()); for (const int16_t v : e.pcm) head.put(v); head.put(crc32(s->file->data(), s->file->size()));
            writeSample(f, "FILE", head, *s->file);
        } else {
            if (!old->copy(m.hash, m, audio)) audio = pack(*s, progress, from, (double)done / (double)all);
            writeSample(f, "SAMP", head, audio);
        }
        count++;
        if (progress && !progress((double)done / (double)all)) throw Cancelled();
    }
    project();
    writeChunk(f, "END ", 4, crc32((const uint8_t*)&count, 4));
    f.write(&count, 4);
    old.reset();                            // Windows cannot replace an open file
    f.commit();
    if (progress) progress(1);
}

ProjectPtr loadArchive(const std::string& path, std::function<bool(double)> progress, LoadReport* report) {
    if (report) report->lost.clear();
    try {
        File file;
        const auto chunks = file.open(utf8Path(path));
        std::vector<std::string> lost;
        // the project first: it names every sample and its size
        std::shared_ptr<Project> p;
        nlohmann::json listed;
        std::string why = "die Projektdaten fehlen";
        bool ended = false; uint32_t promised = 0, count = 0;
        for (const auto& c : chunks) {
            if (!std::memcmp(c.type, "END ", 4) && c.size == 4) {
                file.read(c.at, &promised, 4);
                ended = crc32((const uint8_t*)&promised, 4) == c.crc;
            }
            if (p || std::memcmp(c.type, "PROJ", 4)) continue;
            std::string json((size_t)c.size, '\0');
            file.read(c.at, json.data(), json.size());
            if (crc32((const uint8_t*)json.data(), json.size()) != c.crc) { why = "Prüfsumme der Projektdaten falsch"; continue; }
            p = std::make_shared<Project>(*Project::load(json));
            const auto j = nlohmann::json::parse(json, nullptr, false);
            if (j.is_object() && j.contains("samples") && j["samples"].is_object()) listed = j["samples"];
        }
        if (!p) damaged(why.c_str());
        auto listedMeta = [&](const std::string& id) {
            Meta m; m.id = id; m.name = id;
            const auto i = listed.find(id);
            if (i == listed.end() || !i->is_object()) return m;
            auto num = [&](const char* k, double def) { const auto v = i->find(k); const double x = v != i->end() && v->is_number() ? v->get<double>() : def; return std::isfinite(x) ? x : def; };
            auto str = [&](const char* k, const std::string& def) { const auto v = i->find(k); return v != i->end() && v->is_string() ? v->get<std::string>() : def; };
            m.name = str("name", id); m.cat = str("cat", ""); m.bpm = (float)num("bpm", 0); m.bars = (float)num("bars", 0);
            m.rate = std::clamp(num("sr", 44100), 100.0, 1e7); m.channels = num("ch", 1) >= 2 ? 2 : 1;
            m.frames = (uint64_t)std::clamp(std::round(num("dur", 0) * m.rate), 0.0, 2e9);
            return m;
        };
        std::map<std::string, SamplePtr> samples;
        uint64_t values = 0;
        std::vector<Imported> imported;
        for (const auto& c : chunks) {
            const bool packed = !std::memcmp(c.type, "SAMP", 4), original = !std::memcmp(c.type, "FILE", 4);
            if (!packed && !original) continue;
            try {
                uint64_t skip; const auto head = file.head(c, skip);
                In in { head.data(), head.data() + head.size() };
                const Meta m = readMeta(in);
                if (original) {
                    Imported j; j.m = m; j.type = in.str(); j.excerpt.at = in.get<uint64_t>(); j.excerpt.peak = in.get<float>();
                    const auto n = in.get<uint32_t>();
                    if (n > (uint32_t)kExcerpt || j.excerpt.at > j.m.frames || !(j.excerpt.peak >= 0 && j.excerpt.peak <= 100)) damaged("ungültige Angaben zu einem Sample");
                    for (uint32_t i = 0; i < n; i++) j.excerpt.pcm.push_back(in.get<int16_t>());
                    j.crc = in.get<uint32_t>(); j.at = c.at + skip; j.size = c.size - skip;
                    imported.push_back(std::move(j));
                    count++;
                    continue;
                }
                std::vector<uint8_t> b((size_t)(c.size - skip));
                file.read(c.at + skip, b.data(), b.size());
                const uint64_t wanted = (m.frames + kBlock - 1) / kBlock;
                // memory only for audio that the chunk or the project really speaks of
                if (wanted > b.size() / 9 && m.frames > listedMeta(m.id).frames + kBlock) damaged("Audiodaten fehlen");
                if (values + m.frames * (uint64_t)m.channels > kMaxValues) damaged("zu viel Audio für eine Datei");
                const auto blocks = salvageBlocks(b, (size_t)wanted);
                auto s = silence(m, values);
                if ((uint64_t)s->frames() != m.frames) damaged("zu viel Audio für eine Datei");
                std::atomic<size_t> bad { 0 };
                parallel((blocks.size() + kJob - 1) / kJob, [&](size_t j) {
                    for (size_t k = j * kJob; k < std::min(blocks.size(), (j + 1) * kJob); k++) {
                        const size_t a = k * kBlock, n = (size_t)std::min<uint64_t>(kBlock, m.frames - a);
                        float* dst[2] = { s->ch[0].data() + a, m.channels == 2 ? s->ch[1].data() + a : nullptr };
                        try { if (!blocks[k].data) damaged("Audiodaten fehlen"); decodeBlock(blocks[k].data, blocks[k].size, blocks[k].crc, m.channels, (int)n, dst); }
                        catch (const std::runtime_error&) { bad++; for (int ch = 0; ch < m.channels; ch++) std::fill(dst[ch], dst[ch] + n, 0.f); }
                    }
                }, progress, (double)c.at / (double)file.size, (double)(c.at + c.size) / (double)file.size);
                if (bad) lost.push_back(quoted(m.name) + ": " + std::to_string(bad.load()) + " von " + std::to_string(blocks.size()) + " Audioblöcken " + (bad.load() == 1 ? "ist" : "sind") + " beschädigt und jetzt stumm.");
                samples[m.id] = std::move(s);
                count++;
            } catch (const Cancelled&) { throw; }
            catch (const std::runtime_error&) {}      // reported below as a missing sample
        }
        if (!imported.empty()) {
            AudioDecoder decode;
            { const std::lock_guard g(decoderLock); decode = decoder; }
            std::vector<std::shared_ptr<const std::vector<uint8_t>>> bytes(imported.size());
            std::vector<SamplePtr> out(imported.size());
            std::vector<std::string> failed(imported.size());
            std::vector<char> spoiled(imported.size(), 0);
            std::mutex reading;
            parallel(imported.size(), [&](size_t i) {
                const Imported& j = imported[i];
                auto b = std::make_shared<std::vector<uint8_t>>((size_t)j.size);
                { const std::lock_guard g(reading); file.read(j.at, b->data(), b->size()); }
                spoiled[i] = crc32(b->data(), b->size()) != j.crc;
                bytes[i] = b;
                try {
                    if (!decode) throw std::runtime_error("Der Song " + quoted(j.m.name) + " kann nicht geladen werden: kein Decoder für " + j.type + "-Dateien.");
                    out[i] = decodeImported(j, b, decode);                // decoders cope with many a damaged file
                } catch (const std::runtime_error& e) { failed[i] = e.what(); }
            }, progress, 0, 1, kDecoders);
            for (size_t i = 0; i < imported.size(); i++) {
                const Imported& j = imported[i];
                if (!out[i]) {
                    auto s = silence(j.m, values);
                    s->fileType = j.type; s->file = bytes[i];
                    const std::lock_guard g(originalsLock);
                    std::erase_if(originals, [](const auto& o) { return o.second.sample.expired(); });
                    originals[s.get()] = { s, j.m.hash, j.excerpt };
                    lost.push_back(failed[i] + " Er bleibt stumm; die Originaldatei wird weiter mitgespeichert.");
                    out[i] = s;
                } else if (spoiled[i]) lost.push_back("Die gespeicherte Datei von " + quoted(j.m.name) + " ist beschädigt; der Song kann Fehler enthalten.");
                samples[j.m.id] = out[i];
            }
        }
        for (const auto& [id, unused] : listed.items()) {
            if (samples.count(id)) continue;
            const Meta m = listedMeta(id);
            samples[id] = silence(m, values);
            lost.push_back(quoted(m.name) + " fehlt in der Datei und ist jetzt stumm.");
        }
        if (lost.empty() && (!ended || promised != count)) lost.push_back("Die Projektdatei ist unvollständig.");
        for (auto& [id, s] : samples) p->samples[id] = std::move(s);
        if (report) report->lost = std::move(lost);
        if (progress) progress(1);
        return p;
    } catch (const std::bad_alloc&) {
        throw std::runtime_error("Nicht genug Arbeitsspeicher, um das Projekt zu öffnen.");
    }
}
} // namespace tk
