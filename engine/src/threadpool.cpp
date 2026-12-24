// Fork/join pool for audio threads: workers spin briefly, then sleep on an atomic. run() never locks or allocates.
#include "tk/engine.h"
#include <thread>
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#elif defined(__linux__)
#include <pthread.h>
#endif
#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif

namespace tk {
namespace detail {
/** flush-to-zero and denormals-are-zero for the calling thread; returns the previous mode */
uint64_t enableFtz() {
#if defined(__x86_64__) || defined(_M_X64)
    const unsigned old = _mm_getcsr(); _mm_setcsr(old | 0x8040u); return old;
#elif defined(__aarch64__)
    uint64_t old; asm volatile("mrs %0, fpcr" : "=r"(old)); asm volatile("msr fpcr, %0" : : "r"(old | (1ull << 24))); return old;
#else
    return 0;
#endif
}
void restoreFp(uint64_t mode) {
#if defined(__x86_64__) || defined(_M_X64)
    _mm_setcsr((unsigned)mode);
#elif defined(__aarch64__)
    asm volatile("msr fpcr, %0" : : "r"(mode));
#else
    (void)mode;
#endif
}
}
namespace {
inline void relax() {
#if defined(__x86_64__) || defined(_M_X64)
    _mm_pause();
#elif defined(__aarch64__)
    asm volatile("yield");
#endif
}
constexpr int kSpin = 2000;      // some tens of microseconds, then sleep

/** priority of the calling thread if it is realtime (FIFO or RR), else 0. Asked once per thread */
int realtimePriority() {
#if defined(__linux__)
    thread_local const int prio = [] { int policy = 0; sched_param p {}; return pthread_getschedparam(pthread_self(), &policy, &p) == 0 && (policy == SCHED_FIFO || policy == SCHED_RR) ? p.sched_priority : 0; }();
    return prio;
#else
    return 0;
#endif
}
/** Linux: workers are realtime only if their caller is. FIFO workers under a normal caller spin, run into the
 *  kernel's realtime throttle and are then stopped for 50 ms while holding a job. */
void follow(int priority) {
#if defined(__linux__)
    sched_param p {}; p.sched_priority = priority; pthread_setschedparam(pthread_self(), SCHED_FIFO, &p);      // failure is fine
#else
    (void)priority;
#endif
}
}

struct ThreadPool::Impl {
    // state = generation (32) | job count (16) | next job (16). A successful CAS proves that fn/ctx belong to that generation.
    alignas(64) std::atomic<uint64_t> state { 0 };
    alignas(64) std::atomic<int> pending { 0 };
    std::atomic<int> priority { 0 };
    std::atomic<bool> quit { false };
    void (*fn)(void*, int) = nullptr; void* ctx = nullptr; int spin = kSpin;
    struct alignas(64) Worker { std::atomic<uint32_t> signal { 0 }; std::thread thread; };   // woken one by one: only as many as there is work for
    std::unique_ptr<Worker[]> worker; int count = 0;

    void work() {
        uint64_t s = state.load(std::memory_order_acquire);
        for (;;) {
            const uint32_t jobs = (uint32_t)(s >> 16) & 0xffffu, next = (uint32_t)s & 0xffffu;
            if (next >= jobs) return;
            if (!state.compare_exchange_weak(s, s + 1, std::memory_order_acq_rel, std::memory_order_acquire)) continue;
            fn(ctx, (int)next);
            pending.fetch_sub(1, std::memory_order_release);
            s = state.load(std::memory_order_acquire);
        }
    }
    void loop(Worker& w) {
        detail::enableFtz();
#if defined(_WIN32)
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
#endif
        uint32_t seen = 0; int raised = 0;
        while (!quit.load(std::memory_order_acquire)) {
            uint32_t now = w.signal.load(std::memory_order_acquire);
            for (int k = 0; now == seen && k < spin; k++) { relax(); now = w.signal.load(std::memory_order_acquire); }
            if (now == seen) { w.signal.wait(seen, std::memory_order_acquire); continue; }
            seen = now;
            if (const int p = priority.load(std::memory_order_relaxed); p != raised) { raised = p; if (p) follow(p); }
            work();
        }
    }
    void wake(int k) { worker[(size_t)k].signal.fetch_add(1, std::memory_order_release); worker[(size_t)k].signal.notify_one(); }
};

ThreadPool::ThreadPool(int workers) : i(std::make_unique<Impl>()) {
    i->count = std::max(0, workers); i->worker = std::make_unique<Impl::Worker[]>((size_t)i->count);
    if (i->count >= (int)std::thread::hardware_concurrency()) i->spin = 0;        // more threads than cores: spinning only steals time
    for (int k = 0; k < i->count; k++) i->worker[(size_t)k].thread = std::thread([p = i.get(), k] { p->loop(p->worker[(size_t)k]); });
}
ThreadPool::~ThreadPool() {
    i->quit.store(true, std::memory_order_release);
    for (int k = 0; k < i->count; k++) i->wake(k);
    for (int k = 0; k < i->count; k++) i->worker[(size_t)k].thread.join();
}
int ThreadPool::workers() const { return i->count; }
void ThreadPool::run(int jobs, void (*fn)(void*, int), void* ctx, int helpers) {
    helpers = std::min({ helpers, i->count, jobs - 1 });
    if (helpers <= 0 || jobs > 0xffff) { for (int k = 0; k < jobs; k++) fn(ctx, k); return; }
    i->fn = fn; i->ctx = ctx; i->pending.store(jobs, std::memory_order_relaxed);
    i->priority.store(realtimePriority(), std::memory_order_relaxed);
    const uint32_t gen = (uint32_t)(i->state.load(std::memory_order_relaxed) >> 32) + 1;
    i->state.store((uint64_t)gen << 32 | (uint64_t)jobs << 16, std::memory_order_release);
    for (int k = 0; k < helpers; k++) i->wake(k);
    i->work();
    // yield after a while: a preempted worker needs this core to finish
    for (int k = 0; i->pending.load(std::memory_order_acquire) > 0; k++) { if (k < i->spin) relax(); else std::this_thread::yield(); }
}
} // namespace tk
