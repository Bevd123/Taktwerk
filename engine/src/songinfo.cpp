// Beat grid, bar and phrase start, sections and key of a whole song. Novelty, tempo ranking and key come from sampletools.cpp.
#include "tk/songinfo.h"
#include "tk/cliptime.h"
#include "tk/sampletools.h"
#include <algorithm>
#include <cmath>
#include <numeric>

namespace tk::st {
using namespace detail;
namespace {
using Curve = std::vector<float>;
struct Obs { double t = 0, w = 0; };    // where beat i was heard, and how sure that is

double medianOf(std::vector<double> v) { if (v.empty()) return 0; std::nth_element(v.begin(), v.begin() + (long)v.size() / 2, v.end()); return v[v.size() / 2]; }

/** the attack near every predicted beat; weight 0 where nothing clear is there */
std::vector<Obs> attacks(const Sample& s, const std::vector<double>& pred) {
    std::vector<Obs> out(pred.size());
    for (size_t i = 0; i < pred.size(); i++) {
        if (pred[i] < -.01 || pred[i] > s.seconds() - .02) continue;
        float st = 0; const double t = detail::attackAt(s, pred[i], .035, &st);
        if (st > .15f && std::abs(t - pred[i]) < .033) out[i] = { t, (double)st * st };
    }
    return out;
}
/** straight line t = first + period * i through the observations, far ones (offbeat hats, fills) ignored */
bool robustLine(const std::vector<Obs>& o, double& first, double& period) {
    for (double limit : { .03, .02, .012, .008, .008 }) {
        std::vector<double> dev; for (size_t i = 0; i < o.size(); i++) if (o[i].w > 0) { const double d = o[i].t - (first + period * (double)i); if (std::abs(d) < .033) dev.push_back(d); }
        if (dev.size() < 8) return false; const double med = medianOf(dev);
        double W = 0, X = 0, Y = 0, XX = 0, XY = 0;
        for (size_t i = 0; i < o.size(); i++) if (o[i].w > 0) { const double r = o[i].t - (first + period * (double)i) - med; if (std::abs(r) >= limit) continue; const double q = 1 - (r / limit) * (r / limit), w = o[i].w * q * q, x = (double)i; W += w; X += w * x; Y += w * o[i].t; XX += w * x * x; XY += w * x * o[i].t; }
        const double det = W * XX - X * X; if (W <= 0 || det <= 1e-9 * W * W) return false;
        period = (W * XY - X * Y) / det; first = (Y - period * X) / W;
    }
    return true;
}
/** share of the clear stretches of 16 beats whose own strongest phase is the grid's (within 25 ms); what gridSure is told */
double stretchesAgree(const Curve& p, double rate, const std::vector<double>& times) {
    if (times.size() < 16) return .5;
    const double T = (times.back() - times.front()) / (double)(times.size() - 1); const int reach = (int)(std::min(.45 * T, .2) * rate); int good = 0, all = 0;
    for (size_t a = 0; a + 8 < times.size(); a += 8) {
        std::vector<double> s((size_t)(2 * reach + 1), 0);
        for (size_t i = a; i < std::min(times.size(), a + 16); i++) { const long c = (long)std::floor(times[i] * rate + .5); for (int q = -reach; q <= reach; q++) if (c + q >= 0 && c + q < (long)p.size()) s[(size_t)(q + reach)] += p[(size_t)(c + q)]; }
        double top = 0, mean = 0; int at = 0; for (int q = 0; q <= 2 * reach; q++) { mean += s[(size_t)q] / (2 * reach + 1); if (s[(size_t)q] > top) { top = s[(size_t)q]; at = q; } }
        if (top < 8 || top < 2.5 * mean) continue;
        double near = 0; for (int q = std::max(0, reach - 4); q <= std::min(2 * reach, reach + 4); q++) near = std::max(near, s[(size_t)q]);
        all++; good += std::abs(at - reach) <= 4 || near > .85 * top;
    }
    return all ? (double)good / all : .5;
}
/** share of the beats that carry an onset, and how much lies between them (the busiest quarter position against the beat) */
void occupancy(const Curve& p, double rate, const std::vector<double>& times, float& covered, float& between) {
    double m = 0; for (float v : p) m += v; m = std::max(1e-9, m / (double)std::max<size_t>(1, p.size()));
    double sum[4] = {}; long hit = 0, n = 0;
    for (size_t i = 0; i + 1 < times.size(); i++) for (int q = 0; q < 4; q++) {
        const long c = (long)std::floor((times[i] + (times[i + 1] - times[i]) * q / 4) * rate + .5); if (c < 3 || c + 3 >= (long)p.size()) continue;
        float top = 0; for (long k = c - 3; k <= c + 3; k++) top = std::max(top, p[(size_t)k]);
        sum[q] += top; if (q == 0) { n++; hit += top > 2 * m; }
    }
    covered = n ? (float)hit / (float)n : 0.f; between = (float)std::min(2.0, std::max({ sum[1], sum[2], sum[3] }) / std::max(1e-9, sum[0]));
}
/** how well a grid is borne out: onset strength right at its beats, on the beats it was not fitted to */
double borne(const Curve& p, double rate, const std::vector<double>& times, int parity) {
    double m = 0; for (float v : p) m += v; m = std::max(1e-9, m / (double)std::max<size_t>(1, p.size()));
    double sum = 0; long n = 0;
    for (size_t i = 0; i < times.size(); i++) { if ((int)(i / 4) % 2 != parity) continue; const long c = (long)std::floor(times[i] * rate + .5); if (c < 0 || c >= (long)p.size()) continue; float top = 0; for (long q = std::max(0L, c - 2); q <= std::min((long)p.size() - 1, c + 2); q++) top = std::max(top, p[(size_t)q]); sum += std::min(5.0, top / m); n++; }
    return sum / (double)std::max(1L, n);
}
std::vector<double> timesOf(const std::vector<std::pair<long, double>>& knots) {
    std::vector<double> t; for (size_t k = 0; k + 1 < knots.size(); k++) for (long i = knots[k].first; i < knots[k + 1].first; i++) t.push_back(knots[k].second + (knots[k + 1].second - knots[k].second) * (double)(i - knots[k].first) / (double)(knots[k + 1].first - knots[k].first));
    if (!knots.empty()) t.push_back(knots.back().second); return t;
}
std::vector<Obs> only(std::vector<Obs> o, int parity) { for (size_t i = 0; i < o.size(); i++) if ((int)(i / 4) % 2 != parity) o[i].w = 0; return o; }
std::vector<double> lineTimes(double first, double period, double dur) {
    first -= std::floor((first + .03) / period) * period; std::vector<double> t; for (long i = 0;; i++) { const double x = first + (double)i * period; if (x > dur - .02) break; t.push_back(x); } return t;
}

/** how long a beat is, moment by moment: autocorrelation of 12 s windows near the overall tempo, joined by dynamic programming. In frames */
std::vector<double> localPeriods(const Curve& p, double rate, double T0) {
    const long n = (long)p.size(), win = (long)(12 * rate), hop = (long)(2 * rate), count = std::max(1L, (n - win) / hop + 1);
    constexpr int S = 121; std::vector<double> lag(S); for (int k = 0; k < S; k++) lag[k] = T0 * std::pow(2.0, (k - 60) / 300.0);   // +-15 %
    std::vector<double> score((size_t)(count * S), 0), acc(S, 0), next(S); std::vector<int> from((size_t)(count * S), 0);
    for (long w = 0; w < count; w++) {
        const long a = w * hop, z = std::min(n, a + win); double mx = 1e-9;
        for (int k = 0; k < S; k++) { double v = 0; for (int m : { 1, 2, 4 }) { const double L = lag[k] * m; const long i = (long)L; const double f = L - (double)i; double s = 0; long c = 0; for (long t = a; t + i + 1 < z; t++, c++) s += p[(size_t)t] * (p[(size_t)(t + i)] * (1 - f) + p[(size_t)(t + i + 1)] * f); if (c) v += s / (double)c; } score[(size_t)(w * S + k)] = v; mx = std::max(mx, v); }
        for (int k = 0; k < S; k++) score[(size_t)(w * S + k)] /= mx;
        for (int k = 0; k < S; k++) { double best = -1e18; int at = k; for (int j = 0; j < S; j++) { const double v = acc[j] - .02 * (k - j) * (k - j); if (v > best) { best = v; at = j; } } next[k] = best + score[(size_t)(w * S + k)]; from[(size_t)(w * S + k)] = at; }
        acc = next;
    }
    int k = (int)(std::max_element(acc.begin(), acc.end()) - acc.begin()); std::vector<double> path((size_t)count);
    for (long w = count - 1; w >= 0; w--) { path[(size_t)w] = lag[k]; k = from[(size_t)(w * S + k)]; }
    std::vector<double> out((size_t)n); for (long i = 0; i < n; i++) { const double x = std::clamp((double)(i - win / 2) / (double)hop, 0.0, (double)(count - 1)); const long w = (long)x; const double f = x - (double)w; out[(size_t)i] = path[(size_t)w] * (1 - f) + path[(size_t)std::min(count - 1, w + 1)] * f; }
    return out;
}
/** beat frames by dynamic programming (Ellis): strong onsets, one local period apart */
std::vector<long> trackBeats(const Curve& p, const std::vector<double>& period) {
    const long n = (long)p.size(); std::vector<double> sm((size_t)n, 0), c((size_t)n, 0); std::vector<long> back((size_t)n, -1);
    for (long i = 0; i < n; i++) { double v = 0; for (long d = -3; d <= 3; d++) if (i + d >= 0 && i + d < n) v += p[(size_t)(i + d)] * std::exp(-.5 * d * d / 2.0); sm[(size_t)i] = v; }
    double m = 0; for (double v : sm) m += v * v; m = std::sqrt(m / (double)std::max(1L, n)); if (m > 0) for (double& v : sm) v /= m;
    for (long t = 0; t < n; t++) {
        const double L = period[(size_t)t]; double best = 0; long at = -1;
        for (long q = std::max(0L, t - (long)(1.6 * L)); q <= t - (long)(.65 * L); q++) { const double r = std::log((double)(t - q) / L), v = c[(size_t)q] - 120 * r * r; if (at < 0 || v > best) { best = v; at = q; } }
        c[(size_t)t] = sm[(size_t)t] + (at >= 0 ? std::max(0.0, best) : 0); back[(size_t)t] = at >= 0 && best > 0 ? at : -1;
    }
    long end = n - 1; for (long t = std::max(0L, n - (long)period.back() * 2); t < n; t++) if (c[(size_t)t] > c[(size_t)end]) end = t;
    std::vector<long> out; for (long t = end; t >= 0; t = back[(size_t)t]) out.push_back(t);
    std::reverse(out.begin(), out.end()); return out;
}

/** continuous piecewise straight fit of beat time over beat number: a knot is added where the fit is worst until every
 *  stretch of 8 beats lies within 8 ms. Returns knot beat numbers and their times */
std::vector<std::pair<long, double>> fitKnots(const std::vector<Obs>& o, const std::vector<double>& rough) {
    const long n = (long)o.size(); std::vector<long> knots { 0, n - 1 }; std::vector<double> val; std::vector<double> rob((size_t)n, 1);
    auto solve = [&] {
        const size_t K = knots.size(); std::vector<double> d(K, 0), u(K, 0), b(K, 0); size_t k = 0;
        for (long i = 0; i < n; i++) {
            while (k + 2 < K && i > knots[k + 1]) k++;
            const double f = (double)(i - knots[k]) / (double)std::max(1L, knots[k + 1] - knots[k]), g = 1 - f;
            auto put = [&](double t, double w) { d[k] += w * g * g; d[k + 1] += w * f * f; u[k] += w * g * f; b[k] += w * g * t; b[k + 1] += w * f * t; };
            if (o[(size_t)i].w > 0) put(o[(size_t)i].t, o[(size_t)i].w * rob[(size_t)i]);
            put(rough[(size_t)i], 1e-4);                                                  // holds the knots where nothing is heard
        }
        for (size_t i = 1; i < K; i++) { const double m = u[i - 1] / d[i - 1]; d[i] -= m * u[i - 1]; b[i] -= m * b[i - 1]; }
        val.assign(K, 0); val[K - 1] = b[K - 1] / d[K - 1]; for (size_t i = K - 1; i-- > 0;) val[i] = (b[i] - u[i] * val[i + 1]) / d[i];
    };
    for (;;) {
        std::vector<double> res((size_t)n, 0);
        auto residuals = [&] { size_t k = 0; for (long i = 0; i < n; i++) { while (k + 2 < knots.size() && i > knots[k + 1]) k++; const double f = (double)(i - knots[k]) / (double)std::max(1L, knots[k + 1] - knots[k]); res[(size_t)i] = o[(size_t)i].w > 0 ? o[(size_t)i].t - (val[k] * (1 - f) + val[k + 1] * f) : 0; } };
        for (int pass = 0; pass < 2; pass++) { solve(); residuals(); for (long i = 0; i < n; i++) { const double r = res[(size_t)i] / .02; rob[(size_t)i] = std::abs(r) < 1 ? (1 - r * r) * (1 - r * r) + .02 : .02; } }
        double worst = .008; long at = -1;
        for (long i = 4; i < n - 4; i++) {
            std::vector<double> d; for (long j = i - 4; j < i + 4; j++) if (o[(size_t)j].w > 0 && std::abs(res[(size_t)j]) < .05) d.push_back(res[(size_t)j]);
            if (d.size() < 4) continue; const double m = std::abs(medianOf(d)); if (m <= worst) continue;
            bool near = false; for (long k : knots) near |= std::abs(k - i) < 8; if (!near) { worst = m; at = i; }
        }
        if (at < 0 || (long)knots.size() > n / 8 + 2) break;
        knots.insert(std::upper_bound(knots.begin(), knots.end(), at), at);
    }
    // a knot found by the worst error is rarely right on the bend: slide each one to where the whole fit is best
    auto cost = [&] { solve(); size_t k = 0; double sum = 0; for (long i = 0; i < n; i++) { while (k + 2 < knots.size() && i > knots[k + 1]) k++; if (o[(size_t)i].w <= 0) continue; const double f = (double)(i - knots[k]) / (double)std::max(1L, knots[k + 1] - knots[k]), r = o[(size_t)i].t - (val[k] * (1 - f) + val[k + 1] * f); sum += o[(size_t)i].w * std::min(r * r, .02 * .02); } return sum; };
    std::fill(rob.begin(), rob.end(), 1.0);
    for (int pass = 0; pass < 2; pass++) for (size_t k = 1; k + 1 < knots.size(); k++) {
        const long was = knots[k]; long best = was; double low = cost();
        for (long d = -6; d <= 6; d++) { const long q = was + d; if (d == 0 || q - knots[k - 1] < 4 || knots[k + 1] - q < 4) continue; knots[k] = q; const double c = cost(); if (c < low) { low = c; best = q; } }
        knots[k] = best;
    }
    { std::vector<double> res((size_t)n, 0); solve(); size_t k = 0; for (long i = 0; i < n; i++) { while (k + 2 < knots.size() && i > knots[k + 1]) k++; const double f = (double)(i - knots[k]) / (double)std::max(1L, knots[k + 1] - knots[k]), r = (o[(size_t)i].w > 0 ? o[(size_t)i].t - (val[k] * (1 - f) + val[k + 1] * f) : 0) / .02; rob[(size_t)i] = std::abs(r) < 1 ? (1 - r * r) * (1 - r * r) + .02 : .02; } solve(); }
    for (;;) {   // drop knots where the line goes straight on anyway
        size_t drop = 0; double least = .0025;
        for (size_t k = 1; k + 1 < knots.size(); k++) { const double f = (double)(knots[k] - knots[k - 1]) / (double)(knots[k + 1] - knots[k - 1]), d = std::abs(val[k - 1] * (1 - f) + val[k + 1] * f - val[k]); if (d < least) { least = d; drop = k; } }
        if (!drop) break; knots.erase(knots.begin() + (long)drop); solve();
    }
    std::vector<std::pair<long, double>> out; for (size_t i = 0; i < knots.size(); i++) out.push_back({ knots[i], val[i] }); return out;
}

/* ---- phrase and sections, on bars ---- */
struct Bar { double low = 0, mid = 0, high = 0, sub = 0, kick = 0, hit = 0, chroma[12] = {}; bool drums = false, bass = false; };
std::vector<Bar> barsOf(const std::vector<detail::Beat>& b, long first, int sig) {
    std::vector<Bar> out;
    for (long i = first; i + sig <= (long)b.size(); i += sig) {
        Bar o; for (int k = 0; k < sig; k++) { const auto& q = b[(size_t)(i + k)]; o.low += q.low / sig; o.sub += q.sub / sig; o.mid += q.mid / sig; o.high += q.high / sig; o.kick += std::max(q.kick, q.kickIn) / sig; o.hit += q.hitIn / sig; for (int c = 0; c < 12; c++) o.chroma[c] += q.chroma[c] + q.bass[c]; }
        double s = 0; for (double v : o.chroma) s += v * v; if (s > 0) for (double& v : o.chroma) v /= std::sqrt(s);
        out.push_back(o);
    }
    auto high = [&](auto get) { std::vector<double> v; for (auto& q : out) v.push_back(get(q)); if (v.empty()) return 0.0; std::sort(v.begin(), v.end()); return v[v.size() * 4 / 5]; };
    const double k = high([](const Bar& q) { return q.kick; }), h = high([](const Bar& q) { return q.hit; }), l = high([](const Bar& q) { return q.sub; });
    for (auto& q : out) { q.drums = q.kick > .3 * k && q.hit > .4 * h && h > 0; q.bass = q.sub > l - 1.0; }
    return out;
}
struct Mean { Bar m; double drums = 0, bass = 0; };
Mean meanOf(const std::vector<Bar>& b, long a, long z) {
    Mean o; a = std::max(0L, a); z = std::min((long)b.size(), z); const double n = (double)std::max(1L, z - a);
    for (long i = a; i < z; i++) { const Bar& q = b[(size_t)i]; o.m.low += q.low / n; o.m.sub += q.sub / n; o.m.mid += q.mid / n; o.m.high += q.high / n; o.m.kick += q.kick / n; o.m.hit += q.hit / n; for (int c = 0; c < 12; c++) o.m.chroma[c] += q.chroma[c] / n; o.drums += q.drums / n; o.bass += q.bass / n; }
    return o;
}
double differ(const Mean& a, const Mean& b) {
    double x = 0, p = 0, q = 0; for (int c = 0; c < 12; c++) { x += a.m.chroma[c] * b.m.chroma[c]; p += a.m.chroma[c] * a.m.chroma[c]; q += b.m.chroma[c] * b.m.chroma[c]; }
    double s = p > 0 && q > 0 ? 2 * (1 - x / std::sqrt(p * q)) : 0;
    for (double d : { a.m.low - b.m.low, a.m.mid - b.m.mid, a.m.high - b.m.high }) s += .6 * std::min(2.0, std::abs(d));
    for (auto [u, v] : { std::pair { a.m.kick, b.m.kick }, std::pair { a.m.hit, b.m.hit } }) s += .7 * std::abs(u - v) / (u + v + .1);
    return s + .8 * std::abs(a.drums - b.drums) + .8 * std::abs(a.bass - b.bass);
}
/** bar (0..7) on which the 8 bar phrases start */
int phrasePhase(const std::vector<Bar>& b) {
    double s[8] = {}; const long n = (long)b.size();
    for (long i = 1; i < n; i++) { const double d = differ(meanOf(b, i - 2, i), meanOf(b, i, i + 2)); s[i % 8] += d > .5 ? d * d : 0; }
    s[0] = s[0] * 1.3 + .5;                                                                // most songs simply start with a phrase
    const int best = (int)(std::max_element(s, s + 8) - s); return s[best] > 1.5 * s[0] ? best : 0;   // only on clear evidence
}
std::vector<PSection> sectionsOf(const std::vector<Bar>& b, int sig) {   // bar 0 of b is beat 0 of the song
    std::vector<PSection> out; const long n = (long)b.size(); if (n < 4) return out;
    std::vector<double> nov((size_t)n, 0);
    for (long i = 2; i <= n - 2; i++) {
        double v = .5 * (differ(meanOf(b, i - 4, i), meanOf(b, i, i + 4)) + differ(meanOf(b, i - 2, i), meanOf(b, i, i + 2)));
        const bool flip = (b[(size_t)i].drums != b[(size_t)i - 1].drums && b[(size_t)i].drums == b[(size_t)i + 1].drums && b[(size_t)i - 1].drums == b[(size_t)i - 2].drums)
                       || (b[(size_t)i].bass != b[(size_t)i - 1].bass && b[(size_t)i].bass == b[(size_t)i + 1].bass && b[(size_t)i - 1].bass == b[(size_t)i - 2].bass);
        if (flip) v += 1.0;
        nov[(size_t)i] = v * (i % 8 == 0 ? 1.4 : i % 4 == 0 ? 1.15 : i % 2 == 0 ? .9 : .7);
    }
    std::vector<long> order((size_t)n); std::iota(order.begin(), order.end(), 0L); std::stable_sort(order.begin(), order.end(), [&](long x, long y) { return nov[(size_t)x] > nov[(size_t)y]; });
    std::vector<long> cut { 0, n };
    for (long i : order) { if (nov[(size_t)i] < 1.25) break; bool near = false; for (long c : cut) near |= std::abs(c - i) < 4; if (!near) cut.push_back(i); }
    std::sort(cut.begin(), cut.end());
    const size_t S = cut.size() - 1; std::vector<Mean> m; std::vector<double> loud; double top = -1e9;
    for (size_t i = 0; i < S; i++) { m.push_back(meanOf(b, cut[i], cut[i + 1])); loud.push_back((m[i].m.low + m[i].m.mid + m[i].m.high) / 3); top = std::max(top, loud[i]); }
    auto full = [&](size_t i) { return m[i].drums > .6 && m[i].bass > .6 && loud[i] > top - .45; };
    std::vector<std::string> name(S);
    for (size_t i = 0; i < S; i++) {
        const bool soft = !full(i);
        if (i == 0 && soft && S > 1) name[i] = "Intro";
        else if (i + 1 == S && soft && S > 1) name[i] = "Outro";
        else if (i > 0 && m[i].drums < .4) name[i] = "Break";
        else if (i > 0 && m[i].bass < .4 && loud[i] < top - .2) name[i] = "Break";
    }
    for (size_t i = 0; i + 1 < S; i++) if (full(i + 1) && !full(i) && (name[i].empty() || name[i] == "Break")) {   // getting busier right before the full part
        const long a = cut[i], z = cut[i + 1], h = (a + z) / 2; if (z - a < 4) continue;
        const Mean x = meanOf(b, a, h), y = meanOf(b, h, z);
        if (y.m.hit > x.m.hit * 1.25 + .02 || y.m.high > x.m.high + .25) name[i] = "Aufbau";
    }
    for (size_t i = 1; i < S; i++) if (name[i].empty() && full(i) && (name[i - 1] == "Break" || name[i - 1] == "Aufbau")) name[i] = "Drop";
    std::vector<size_t> parts;   // what is left are parts, lettered by similarity
    for (size_t i = 0; i < S; i++) if (name[i].empty()) {
        size_t like = parts.size(); double best = 1.1; for (size_t k = 0; k < parts.size(); k++) { const double d = differ(m[parts[k]], m[i]); if (d < best) { best = d; like = k; } }
        if (like == parts.size() && parts.size() < 6) parts.push_back(i);
        name[i] = std::string("Teil ") + (char)('A' + std::min<size_t>(like, parts.size() - 1));
    }
    for (size_t i = 0; i < S; i++) out.push_back({ (double)(cut[i] * sig), name[i] });
    return out;
}

#include "sureweights.h"
float sureOf(const std::vector<float>& e) {   // a very small network, fitted on songs none of the others learned from
    double out = kSureB2;
    for (int j = 0; j < kSureHidden; j++) { double v = kSureB1[j]; for (int i = 0; i < kSureInputs && i < (int)e.size(); i++) v += kSureW1[j][i] * (e[(size_t)i] - kSureMean[i]) / kSureDev[i]; out += kSureW2[j] * std::tanh(v); }
    return (float)(1 / (1 + std::exp(-out)));
}
bool silent(const Sample& s) { float lo = 1e9f, hi = -1e9f; for (float v : s.ch[0]) { lo = std::min(lo, v); hi = std::max(hi, v); } if (!s.ch[1].empty()) for (float v : s.ch[1]) { lo = std::min(lo, v); hi = std::max(hi, v); } return !(hi - lo > 1e-4f); }
}

PSong analyseSong(const Sample& s, std::function<bool(double)> progress) { return detail::analyse(s, progress, nullptr); }
namespace detail {
PSong analyse(const Sample& s, const std::function<bool(double)>& progress, std::vector<float>* evidence) {
    PSong out; const double dur = s.seconds(); if (dur < .8) return out;
    auto go = [&](double p) { return !progress || progress(p); };
    if (!go(0) || silent(s)) return {};
    Novelty v;
    if (!novelty(s, v, -1, [&](double p) { return go(.3 * p); })) return {};
    float sureness[3] = {};
    const auto cands = tempos(v, 70, 180, dur, sureness);
    if (!go(.45)) return {};
    { const Key k = detectKey(s); out.root = k.root; out.minor = k.minor; out.keySure = keySureness(k); }
    if (!go(.6)) return {};
    if (cands.empty()) { go(1); return out; }
    const double bpm = cands[0]; const Curve p = pulseCurve(v);

    // the constant grid first: fitted to the novelty over ever longer stretches, then to the attacks themselves
    Grid g { 60 / bpm, 0, 0 };
    { double b = bpm; const long n = (long)p.size(); double span = .006;
      for (long len = 8000;; len *= 4) { const Grid q = combFit(p, v.rate, b, span, 0, std::min(n, len)); if (q.period > 0) { g = q; b = 60 / q.period; } span = .0015; if (len >= n) break; } }
    if (dur < 40) { const double fit = std::round(dur / g.period); if (fit > 0 && std::abs(dur / g.period - fit) < .04 && std::abs(std::remainder(g.first, g.period)) < .03) g.period = dur / fit; }   // a loop: whole beats from time 0
    double first = g.first, period = g.period;
    { auto t = lineTimes(first, period, dur); double sh = 0; snapTimes(s, t, &sh); first += sh; }
    {
        double f = first, q = period; const auto t = lineTimes(first, period, dur);
        first -= std::floor((first + .03) / period) * period; f = first;
        if (robustLine(attacks(s, t), f, q) && std::abs(q / period - 1) < .001) { first = f; period = q; }
    }
    if (!go(.65)) return {};

    // does the song follow one grid? A second reading that may bend has to prove it on beats it was not fitted to
    std::vector<std::pair<long, double>> knots; double better = 0;
    const auto straight = lineTimes(first, period, dur);
    if (straight.size() >= 24) {
        const auto local = localPeriods(p, v.rate, period * v.rate);
        if (!go(.68)) return {};
        const auto frames = trackBeats(p, local);
        if (frames.size() >= 24) {
            std::vector<double> t; for (long f : frames) t.push_back((double)f / v.rate);
            const double a = std::max(.05, (t[8] - t[0]) / 8), z = std::max(.05, (t.back() - t[t.size() - 9]) / 8);
            while (t.front() - a > -.03) t.insert(t.begin(), t.front() - a);
            while (t.back() + z < dur - .02) t.push_back(t.back() + z);
            for (int round = 0; round < 3; round++) { knots = fitKnots(attacks(s, t), t); t = timesOf(knots); if (!go(.7 + .02 * round)) return {}; }
            const auto bent = attacks(s, t), flat = attacks(s, straight);
            double sb = 0, sf = 0;
            for (int half = 0; half < 2; half++) {
                sb += borne(p, v.rate, timesOf(fitKnots(only(bent, half), t)), 1 - half) / 2;
                double f = first, q = period; if (!robustLine(only(flat, half), f, q) || std::abs(q / period - 1) > .001) { f = first; q = period; }
                std::vector<double> line; for (size_t i = 0; i < straight.size(); i++) line.push_back(f + (double)i * q);
                sf += borne(p, v.rate, line, 1 - half) / 2;
            }
            better = sf > 0 ? sb / sf - 1 : 0;
            // against the straight line through the steady part: a tempo change stays, a passage that leaves and comes back to the very
            // same line (a break with soft attacks, fills) is none
            const auto bt = timesOf(knots); std::vector<double> off; for (size_t i = 0; i < bt.size(); i++) off.push_back(std::remainder(bt[i] - first - period * std::round((bt[i] - first) / period), period));
            const double mid = medianOf(off); size_t far = 0; for (double& d : off) { d = std::abs(d - mid); far += d > .012; }
            const size_t edge = std::min<size_t>(8, off.size() / 4);
            auto ends = [&](size_t a) { return medianOf(std::vector<double>(off.begin() + (long)a, off.begin() + (long)(a + edge))); };
            double away = 0; for (double d : off) away = std::max(away, d);
            // the distance to the nearest line beat forgets whole beats: compare the number of beats as well
            const bool sameCount = std::abs((bt.back() - bt.front()) / period - (double)(bt.size() - 1)) < .25;
            const bool returns = sameCount && edge >= 2 && ends(0) < .008 && ends(off.size() - edge) < .008 && far * 4 < off.size();
            if (better < kBendGain || away < .012 || returns) knots.clear();
        }
    }
    bool constant = knots.empty();
    std::vector<double> times = constant ? straight : timesOf(knots);
    if (!go(.78)) return {};

    // which point between two of these beats is the beat
    PhaseChoice phase;
    if (times.size() >= 8) {
        phase = choosePhase(phaseCandidates(s, v, times));
        const double off = phase.offset > .5 ? phase.offset - 1 : phase.offset;
        auto len = [&](size_t i) { return i + 1 < times.size() ? times[i + 1] - times[i] : times[i] - times[i - 1]; };
        if (constant) first += off * period;
        else for (auto& [i, at] : knots) at += off * len((size_t)std::clamp(i - knots[0].first, 0L, (long)times.size() - 1));
    }
    if (!go(.82)) return {};
    double agree = 0;
    {
        times = constant ? lineTimes(first, period, dur) : timesOf(knots);
        double sh = 0; agree = snapTimes(s, times, &sh);
        if (constant) { first += sh; first -= std::floor((first + .03) / period) * period; double f = first, q = period; const auto t = lineTimes(first, period, dur); if (robustLine(attacks(s, t), f, q) && std::abs(q / period - 1) < .001 && std::abs(f - first) < .012) { first = f; period = q; } times = lineTimes(first, period, dur); }
        else for (auto& k : knots) k.second += sh;
    }
    if (times.size() < 2) { out.bpm = bpm; return out; }
    const double step = (times.back() - times.front()) / (double)(times.size() - 1);
    if (!go(.85)) return {};

    // bar lines, phrases, sections
    std::vector<double> edges = times; edges.push_back(std::min(dur, times.back() + step));
    const auto feat = detail::beatFeatures(s, v, edges);
    const int sig = out.beatsPerBar, bar = detail::barPhase(feat, sig, detail::startPrior(s, times[0], step));
    const auto fromBar = barsOf(feat, bar, sig);
    const int phrase = fromBar.size() >= 24 ? phrasePhase(fromBar) : 0;
    const long zero = bar + (long)phrase * sig;
    auto bars = barsOf(feat, zero, sig); std::vector<PSection> sec = sectionsOf(bars, sig);
    if (phrase && !sec.empty()) {                                                          // what lies before the first phrase
        const auto lead = barsOf(feat, bar, sig); const Mean x = meanOf(lead, 0, phrase), y = meanOf(lead, phrase, phrase + 8);
        if (differ(x, y) > 1.25) sec.insert(sec.begin(), { (double)(-phrase * sig), "Intro" }); else sec[0].beat = -phrase * sig;
    }
    out.sections = std::move(sec);
    if (!go(.95)) return {};
    {
        const auto grid = constant ? lineTimes(first, period, dur) : timesOf(knots);
        const bool fromStart = constant && startPrior(s, 0, period) > 0 && std::abs(std::remainder(first, period)) < .02;   // sounds from time 0, a beat is there
        const float odds = (float)std::clamp(std::log((phase.prob + 1e-4) / (1.0001 - phase.prob)) / 8, -1.0, 1.0);
        float covered = 0, between = 1; occupancy(p, v.rate, grid, covered, between);
        const std::vector<float> e { phase.prob, phase.prob - phase.other, odds, sureness[0], sureness[1], (float)agree, constant ? 1.f : 0.f, (float)std::clamp(better, -.5, .5), (float)std::min(1.0, dur / 120), fromStart ? 1.f : 0.f, (float)stretchesAgree(p, v.rate, grid), (float)((60 / period - 120) / 60), covered, between };
        if (evidence) *evidence = e;
        out.gridSure = sureOf(e);
        // one onset on every beat and nothing in between: there is no other place for the beat, whatever the rest says (the bar stays open)
        if (constant && covered > .9f && between < .15f && agree > .9) out.gridSure = std::max(out.gridSure, .92f);
        // a kick on every beat of this very tempo, and the drums agree where it sits
        if (constant && sureness[2] > 0 && phase.prob > .9f && covered > .9f && agree > .9) out.gridSure = std::max(out.gridSure, .9f);
    }
    if (constant) { out.bpm = 60 / period; if (std::abs(out.bpm - std::round(out.bpm)) < .006) out.bpm = std::round(out.bpm); out.first = first + (double)zero * period; }
    else {
        for (auto& [i, t] : knots) out.marks.push_back({ t, (double)(i - zero) });
        out.first = secAt(out, 0); out.bpm = 60 / step;
        if (out.marks.size() == 2) { out.bpm = 60 * (double)(knots[1].first - knots[0].first) / (knots[1].second - knots[0].second); out.marks.clear(); }
    }
    go(1); return out;
}
}
PSong regrid(PSong s, double bpm, double first) {
    if (s.bpm > 0 && bpm > 0) {   // sections stay at their place in the audio, on the new bar lines
        std::vector<PSection> moved;
        for (const auto& q : s.sections) { const double beat = std::round((secAt(s, q.beat) - first) * bpm / 60 / s.beatsPerBar) * s.beatsPerBar; if (!moved.empty() && beat <= moved.back().beat) continue; moved.push_back({ beat, q.name }); }
        s.sections = std::move(moved);
    }
    s.bpm = bpm; s.first = first; s.marks.clear(); s.gridSure = 1; return s;
}
PSong shiftBeats(PSong s, int n) { s.gridSure = 1; if (s.marks.size() < 2) { if (s.bpm > 0) s.first += n * 60 / s.bpm; } else { for (auto& m : s.marks) m.beat -= n; s.first = secAt(s, 0); } return s; }
}
