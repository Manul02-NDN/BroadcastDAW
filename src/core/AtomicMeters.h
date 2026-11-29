#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace daw::core {

inline float linearToDb(float linear, float floorDb = -96.0f) noexcept {
    if (!std::isfinite(linear) || linear <= 1e-6f) return floorDb;
    return std::max(floorDb, 20.0f * std::log10(linear));
}

inline float dbToLinear(float db, float muteFloorDb = -90.0f) noexcept {
    if (!std::isfinite(db) || db <= muteFloorDb) return 0.0f;
    return std::pow(10.0f, db / 20.0f);
}

// Lock-free stereo peak + RMS + clip meter updated by the RT audio thread and read at 60 Hz by UI.
class AtomicStereoMeter {
public:
    struct Snapshot {
        float peakL = 0.0f;
        float peakR = 0.0f;
        float rmsL = 0.0f;
        float rmsR = 0.0f;
        bool clipped = false;
    };

    void pushBlock(const float* left, const float* right, int numSamples) noexcept {
        if (numSamples <= 0) return;

        float pkL = 0.0f;
        float pkR = 0.0f;
        double sumSqL = 0.0;
        double sumSqR = 0.0;

        if (left != nullptr) {
            for (int i = 0; i < numSamples; ++i) {
                const float v = std::fabs(left[i]);
                if (v > pkL) pkL = v;
                sumSqL += static_cast<double>(v) * static_cast<double>(v);
            }
        }
        if (right != nullptr) {
            for (int i = 0; i < numSamples; ++i) {
                const float v = std::fabs(right[i]);
                if (v > pkR) pkR = v;
                sumSqR += static_cast<double>(v) * static_cast<double>(v);
            }
        } else {
            pkR = pkL;
            sumSqR = sumSqL;
        }

        const float rmsL = static_cast<float>(std::sqrt(sumSqL / static_cast<double>(numSamples)));
        const float rmsR = static_cast<float>(std::sqrt(sumSqR / static_cast<double>(numSamples)));

        atomicMax(peakL_, pkL);
        atomicMax(peakR_, pkR);
        rmsL_.store(rmsL, std::memory_order_relaxed);
        rmsR_.store(rmsR, std::memory_order_relaxed);
        if (pkL >= 0.999f || pkR >= 0.999f) {
            clipped_.store(true, std::memory_order_relaxed);
        }
    }

    // UI thread consumes peak since last frame (with peak-decay handled smoothly in UI).
    Snapshot consume() noexcept {
        Snapshot s;
        s.peakL = peakL_.exchange(0.0f, std::memory_order_relaxed);
        s.peakR = peakR_.exchange(0.0f, std::memory_order_relaxed);
        s.rmsL = rmsL_.load(std::memory_order_relaxed);
        s.rmsR = rmsR_.load(std::memory_order_relaxed);
        s.clipped = clipped_.load(std::memory_order_relaxed);
        return s;
    }

    // Non-destructive read for secondary displays (e.g., I/O Patchbay matrix signal LEDs).
    Snapshot peek() const noexcept {
        Snapshot s;
        s.peakL = peakL_.load(std::memory_order_relaxed);
        s.peakR = peakR_.load(std::memory_order_relaxed);
        s.rmsL = rmsL_.load(std::memory_order_relaxed);
        s.rmsR = rmsR_.load(std::memory_order_relaxed);
        s.clipped = clipped_.load(std::memory_order_relaxed);
        return s;
    }

    void clearClip() noexcept { clipped_.store(false, std::memory_order_relaxed); }

    void reset() noexcept {
        peakL_.store(0.0f, std::memory_order_relaxed);
        peakR_.store(0.0f, std::memory_order_relaxed);
        rmsL_.store(0.0f, std::memory_order_relaxed);
        rmsR_.store(0.0f, std::memory_order_relaxed);
        clipped_.store(false, std::memory_order_relaxed);
    }

private:
    static void atomicMax(std::atomic<float>& target, float val) noexcept {
        float cur = target.load(std::memory_order_relaxed);
        while (val > cur && !target.compare_exchange_weak(cur, val, std::memory_order_relaxed)) {
        }
    }

    std::atomic<float> peakL_{0.0f};
    std::atomic<float> peakR_{0.0f};
    std::atomic<float> rmsL_{0.0f};
    std::atomic<float> rmsR_{0.0f};
    std::atomic<bool> clipped_{false};
};

}  // namespace daw::core
