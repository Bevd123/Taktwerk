// Brick-wall limiter with 5 ms lookahead (port of 'tk-limiter'): sliding minimum + box average, so the ceiling is exact.
#include "tk/dynamics.h"

namespace tk {
namespace {
class Limiter : public Effect {
public:
    explicit Limiter(const ModuleDef& d) : Effect(d), iGain(p("gain")), iCeil(p("ceil")), iRel(p("rel")) { prepare(44100); }
    void prepare(double sampleRate) override {
        sr = sampleRate; N = std::max(8, (int)std::lround(.005 * sr));
        bl.assign((size_t)N, 0.f); br = bl; bc.assign((size_t)N, 1.f); avg.assign((size_t)N, 1.f); qv.assign((size_t)N + 2, 0.0); qt.assign((size_t)N + 2, 0);
        sum = N; pos = 0; qh = qn = 0; t = 0; env = 1;
        gain.time(sr); ceil.time(sr); apply(true);
    }
    void setParam(int i, float x, bool immediate) override { v[(size_t)i] = x; apply(immediate); }
    int latency() const override { return N; }
    double tail() const override { return .05; }
    float gainReduction() const override { return gr.load(std::memory_order_relaxed); }

    void process(float* l, float* r, int n, const float*, const float*) override {
        const int M = N + 2; float low = 1;
        for (int s = 0; s < n; s++) {
            const float g = gain.next(), c = ceil.next();
            float inL = l[s] * g, inR = r[s] * g;
            if (!(std::abs(inL) < 1e6f)) inL = 0;
            if (!(std::abs(inR) < 1e6f)) inR = 0;
            const float x = std::max(std::abs(inL), std::abs(inR));
            env += (1 - env) * relK;
            if (x > c) env = std::min(env, (double)(c / x));
            // monotonic queue = minimum over the last N+1 values
            while (qn && qv[(size_t)wrap(qh + qn - 1, M)] >= env) qn--;
            const int e = wrap(qh + qn, M); qv[(size_t)e] = env; qt[(size_t)e] = t; qn++;
            while (qt[(size_t)qh] < t - N) { qh = wrap(qh + 1, M); qn--; }
            t++;
            const float m = (float)qv[(size_t)qh];
            sum += (double)m - avg[(size_t)pos]; avg[(size_t)pos] = m;
            const float a = (float)std::min(1.0, sum / N); low = std::min(low, a);
            const float yl = bl[(size_t)pos] * a, yr = br[(size_t)pos] * a, yc = bc[(size_t)pos];
            bl[(size_t)pos] = inL; br[(size_t)pos] = inR; bc[(size_t)pos] = c;
            l[s] = clampv(yl, -yc, yc); r[s] = clampv(yr, -yc, yc);   // the ceiling the sample was limited against
            if (++pos >= N) { pos = 0; sum = 0; for (float q : avg) sum += q; }   // no drift in the running sum
        }
        gr.store(low < 1 ? toDb(low) : 0.f, std::memory_order_relaxed);
    }
private:
    static int wrap(int i, int m) { return i >= m ? i - m : i; }
    void apply(bool immediate) {
        gain.set(dbGain(v[(size_t)iGain]), immediate); ceil.set(dbGain(v[(size_t)iCeil]), immediate);
        relK = 1 - std::exp(-1 / (std::max(v[(size_t)iRel], .001f) * sr));
    }
    const int iGain, iCeil, iRel;
    double sr = 44100, sum = 0, env = 1, relK = 0; int N = 8, pos = 0, qh = 0, qn = 0; int64_t t = 0;
    std::vector<float> bl, br, bc, avg; std::vector<double> qv; std::vector<int64_t> qt; DynGlide gain, ceil; std::atomic<float> gr { 0 };
};
}
std::unique_ptr<Effect> make_fx_limiter(const ModuleDef& d) { return std::make_unique<Limiter>(d); }
} // namespace tk
