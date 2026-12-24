// Analyser: the audio passes unchanged, the last frames are kept for displays. Port of 'scope' in effects/util.js.
#include "tk/api.h"
#include <algorithm>
#include <atomic>
namespace tk {
namespace {
constexpr uint32_t kFrames = 8192;

class Scope final : public Effect {
public:
    explicit Scope(const ModuleDef& d) : Effect(d) {}
    void prepare(double) override { written.store(0, std::memory_order_release); for (auto& c : ring) for (auto& x : c) x.store(0, std::memory_order_relaxed); }
    void process(float* l, float* r, int n, const float*, const float*) override {
        const uint32_t w = written.load(std::memory_order_relaxed);
        for (int i = 0; i < n; i++) { const uint32_t k = (w + (uint32_t)i) % kFrames; ring[0][k].store(l[i], std::memory_order_relaxed); ring[1][k].store(r[i], std::memory_order_relaxed); }
        written.store(w + (uint32_t)n, std::memory_order_release);
    }
    /** newest n <= 8192 frames, oldest first; any thread */
    int readScope(float* l, float* r, int n) const override {
        n = std::clamp(n, 0, (int)kFrames); const uint32_t from = written.load(std::memory_order_acquire) - (uint32_t)n;
        for (int i = 0; i < n; i++) { const uint32_t k = (from + (uint32_t)i) % kFrames; l[i] = ring[0][k].load(std::memory_order_relaxed); r[i] = ring[1][k].load(std::memory_order_relaxed); }
        return n;
    }
    double tail() const override { return 0; }
private:
    std::atomic<float> ring[2][kFrames] {}; std::atomic<uint32_t> written { 0 };
};
} // namespace
std::unique_ptr<Effect> make_fx_scope(const ModuleDef& d) { return std::make_unique<Scope>(d); }
} // namespace tk
