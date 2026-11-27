#pragma once

#include <atomic>
#include <cmath>
#include <cstdint>

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#include <xmmintrin.h>
#endif

namespace daw::core {

// Disables subnormal / denormal floating-point stalls on the current RT audio thread.
class ScopedDenormalGuard {
public:
    ScopedDenormalGuard() noexcept {
#if defined(__aarch64__) || defined(_M_ARM64)
        uint64_t fpcr = 0;
        asm volatile("mrs %0, fpcr" : "=r"(fpcr));
        savedFpcr_ = fpcr;
        // Bit 24 = FZ (Flush-to-Zero) on AArch64
        fpcr |= (1ull << 24);
        asm volatile("msr fpcr, %0" : : "r"(fpcr));
#elif defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
        savedMxcsr_ = _mm_getcsr();
        // FTZ (bit 15) + DAZ (bit 6)
        _mm_setcsr(savedMxcsr_ | 0x8040u);
#endif
    }

    ~ScopedDenormalGuard() noexcept {
#if defined(__aarch64__) || defined(_M_ARM64)
        asm volatile("msr fpcr, %0" : : "r"(savedFpcr_));
#elif defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
        _mm_setcsr(savedMxcsr_);
#endif
    }

    ScopedDenormalGuard(const ScopedDenormalGuard&) = delete;
    ScopedDenormalGuard& operator=(const ScopedDenormalGuard&) = delete;

private:
#if defined(__aarch64__) || defined(_M_ARM64)
    uint64_t savedFpcr_ = 0;
#elif defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
    unsigned int savedMxcsr_ = 0;
#endif
};

// Replaces NaN, Inf, and extreme runaway values (> +-64.0 linear, ~+36 dBFS) with 0.0f
// to protect broadcast outputs and speakers from unstable third-party plugins.
inline uint32_t sanitizeAudioBuffer(float* samples, int numSamples, float maxAbs = 64.0f) noexcept {
    if (!samples || numSamples <= 0) return 0;
    uint32_t badCount = 0;
    for (int i = 0; i < numSamples; ++i) {
        const float v = samples[i];
        if (!std::isfinite(v) || std::fabs(v) > maxAbs) {
            samples[i] = 0.0f;
            ++badCount;
        }
    }
    return badCount;
}

// Broadcast safety soft-ceiling brickwall guard (-0.5 dBFS default = ~0.94406f).
inline void applySafetyCeiling(float* samples, int numSamples, float ceilingLinear = 0.94406088f) noexcept {
    if (!samples || numSamples <= 0) return;
    const float kneeStart = ceilingLinear * 0.88f;
    const float headroom = ceilingLinear - kneeStart;
    for (int i = 0; i < numSamples; ++i) {
        float v = samples[i];
        if (!std::isfinite(v)) {
            samples[i] = 0.0f;
            continue;
        }
        const float a = std::fabs(v);
        if (a > kneeStart) {
            const float excess = (a - kneeStart) / headroom;
            const float shaped = kneeStart + headroom * std::tanh(excess);
            samples[i] = (v >= 0.0f) ? shaped : -shaped;
        }
    }
}

// Thread-local RT allocation tracking (instrumented in test builds via DAW_ENABLE_RT_ALLOC_TRAP).
struct RtAllocTracker {
    static inline thread_local bool inRtThread = false;
    static inline std::atomic<uint64_t> violations{0};

    static void recordViolation() noexcept {
        if (inRtThread) {
            violations.fetch_add(1, std::memory_order_relaxed);
        }
    }

    static uint64_t count() noexcept { return violations.load(std::memory_order_relaxed); }
    static void reset() noexcept { violations.store(0, std::memory_order_relaxed); }
};

class ScopedRtThreadMarker {
public:
    ScopedRtThreadMarker() noexcept : prev_(RtAllocTracker::inRtThread) {
        RtAllocTracker::inRtThread = true;
    }
    ~ScopedRtThreadMarker() noexcept {
        RtAllocTracker::inRtThread = prev_;
    }

private:
    bool prev_ = false;
};

}  // namespace daw::core
