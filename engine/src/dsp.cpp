#include "tk/dsp.h"
#include <mutex>
namespace tk {
double Svf::magnitude(double f, double sr) const {
    // steady state of the trapezoidal SVF at z = e^{jw}; solved from its state equations
    using C = std::complex<double>; const C z = std::polar(1.0, 2 * 3.141592653589793 * f / sr), one(1, 0);
    // v1 = a1 s1 + a2 (x - s2), v2 = s2 + a2 s1 + a3 (x - s2), s1' = 2 v1 - s1, s2' = 2 v2 - s2
    const C A11 = z + one - 2.0 * a1, A12 = 2.0 * a2, A21 = -2.0 * a2, A22 = z + one - 2.0 * (1.0 - a3), B1 = 2.0 * a2, B2 = 2.0 * a3, D = A11 * A22 - A12 * A21;
    const C s1 = (B1 * A22 - A12 * B2) / D, s2 = (A11 * B2 - A21 * B1) / D, v1 = (double)a1 * s1 + (double)a2 * (one - s2), v2 = s2 + (double)a2 * s1 + (double)a3 * (one - s2);
    return std::abs((double)m0 + (double)m1 * v1 + (double)m2 * v2);
}
Fft::Fft(int size) : n(size), tw((size_t)size / 2), rev((size_t)size) {
    int bits = 0; while ((1 << bits) < n) bits++;
    for (int i = 0; i < n / 2; i++) tw[(size_t)i] = std::polar(1.f, (float)(-2 * 3.141592653589793 * i / n));
    for (int i = 0; i < n; i++) { int r = 0; for (int b = 0; b < bits; b++) if (i & (1 << b)) r |= 1 << (bits - 1 - b); rev[(size_t)i] = r; }
}
void Fft::run(std::complex<float>* x, bool inv) const {
    for (int i = 0; i < n; i++) if (rev[(size_t)i] > i) std::swap(x[i], x[rev[(size_t)i]]);
    for (int len = 2; len <= n; len <<= 1) { const int h = len / 2, st = n / len;
        for (int i = 0; i < n; i += len) for (int k = 0; k < h; k++) { const auto& t = tw[(size_t)(k * st)]; const float wr = t.real(), wi = inv ? -t.imag() : t.imag(); auto &a = x[i + k], &b = x[i + k + h];
            const float br = b.real() * wr - b.imag() * wi, bi = b.real() * wi + b.imag() * wr, ar = a.real(), ai = a.imag(); a = { ar + br, ai + bi }; b = { ar - br, ai - bi }; } }
}
void Fft::forward(std::complex<float>* x) const { run(x, false); }
void Fft::inverse(std::complex<float>* x) const { run(x, true); const float k = 1.f / n; for (int i = 0; i < n; i++) x[i] *= k; }

namespace { struct Halfband { float t[16], mid; Halfband() { double c[31], s = 0; const double P = 3.141592653589793; for (int i = 0; i < 31; i++) { const double x = i - 15, w = .42 - .5 * std::cos(2 * P * (i + 1) / 32) + .08 * std::cos(4 * P * (i + 1) / 32); c[i] = (x == 0 ? .5 : i & 1 ? 0 : std::sin(P * x / 2) / (P * x)) * w; s += c[i]; } for (int i = 0; i < 16; i++) t[i] = (float)(c[2 * i] / s); mid = (float)(c[15] / s); } }; const Halfband kHb; 
inline float dot16(const float* a, const float* b) { float s = 0; for (int i = 0; i < 16; i++) s += a[i] * b[i]; return s; } }
Oversampler::Oversampler() { reset(); }
void Oversampler::reset() { std::fill(u, u + 2 * H, 0.f); std::fill(e, e + 2 * H, 0.f); std::fill(o, o + 2 * H, 0.f); iu = id = 0; }
void Oversampler::up(const float* in, float* out, int n) {
    for (int i = 0; i < n; i++) { u[iu] = u[iu + H] = in[i] * 2; iu = (iu + 1) & (H - 1); const float* w = u + iu; out[2 * i] = dot16(w, kHb.t); out[2 * i + 1] = w[H - 1 - 7] * kHb.mid; }
}
void Oversampler::down(const float* in, float* out, int n) {
    for (int i = 0; i < n; i++) { e[id] = e[id + H] = in[2 * i]; const float odd = o[(id - 8) & (H - 1)]; o[id] = in[2 * i + 1]; id = (id + 1) & (H - 1); out[i] = dot16(e + id, kHb.t) + odd * kHb.mid; }
}

std::shared_ptr<const Wave> Wave::make(const std::function<std::pair<float, float>(int)>& harmonic, bool normalize) {
    auto w = std::make_shared<Wave>(); static const Fft fft(N); std::vector<std::pair<float, float>> h(1025); for (int k = 1; k <= 1024; k++) h[(size_t)k] = harmonic(k);
    float peak = 0; double limit = 1023;
    for (; limit >= 1; limit /= std::exp2(1 / 3.0)) { const int m = (int)limit; if (!w->partials.empty() && w->partials.back() == m) continue;
        std::vector<std::complex<float>> x(N); for (int k = 1; k <= m; k++) { const auto [a, b] = h[(size_t)k]; x[(size_t)k] = { a * .5f, -b * .5f }; x[(size_t)(N - k)] = std::conj(x[(size_t)k]); }
        fft.inverse(x.data()); std::vector<float> t(N + 1); for (int i = 0; i < N; i++) t[(size_t)i] = x[(size_t)i].real() * N; t[N] = t[0]; if (w->lv.empty()) for (float v : t) peak = std::max(peak, std::abs(v)); w->lv.push_back(std::move(t)); w->partials.push_back(m); }
    if (normalize && peak > 0) for (auto& t : w->lv) for (auto& v : t) v /= peak;
    return w;
}
Wave::Tab Wave::tab(float f, double sr) const {
    const float want = (float)(sr * .5) / std::max(1.f, std::abs(f)); size_t i = 0; while (i + 1 < partials.size() && partials[i] > want) i++;
    if (i + 1 >= partials.size() || want >= partials[0]) return { lv[i].data(), lv[i].data(), 0 };
    const float hi = i ? (float)partials[i - 1] : (float)partials[i], lo = (float)partials[i], x = hi > lo ? clampv((want - lo) / (hi - lo), 0.f, 1.f) : 1.f; return { lv[i].data(), lv[i + 1].data(), 1 - x };
}
const Wave& stdWave(int w) {
    static std::shared_ptr<const Wave> t[8]; static std::once_flag f;
    std::call_once(f, [] { const float P = kPi; auto pulse = [P](float d) { return [d, P](int n) { const float s = std::sin(P * n * d), c = std::cos(P * n * d); return std::pair<float, float>{ 2 / (n * P) * s * c, 2 / (n * P) * s * s }; }; };
        t[0] = Wave::make([](int n) { return std::pair<float, float>{ 0.f, n == 1 ? 1.f : 0.f }; });
        t[1] = Wave::make([P](int n) { return std::pair<float, float>{ 0.f, n & 1 ? (n % 4 == 1 ? 1 : -1) * 8 / (P * P * n * n) : 0.f }; });
        t[2] = Wave::make([P](int n) { return std::pair<float, float>{ 0.f, (n & 1 ? 2 : -2) / (P * n) }; });
        t[3] = Wave::make([P](int n) { return std::pair<float, float>{ 0.f, n & 1 ? 4 / (P * n) : 0.f }; });
        t[4] = Wave::make(pulse(.25f)); t[5] = Wave::make(pulse(.1f));
        t[6] = Wave::make([P](int n) { return n == 1 ? std::pair<float, float>{ 0.f, .5f } : n & 1 ? std::pair<float, float>{ 0.f, 0.f } : std::pair<float, float>{ -2 / (P * ((float)n * n - 1)), 0.f }; });
        t[7] = Wave::make([](int n) { const float a = n == 1 ? 1.f : n == 2 ? .7f : n == 3 ? .35f : n == 4 ? .5f : n == 6 ? .2f : n == 8 ? .3f : 0.f; return std::pair<float, float>{ 0.f, a }; }); });
    return *t[clampv(w, 0, 7)];
}
} // namespace tk
