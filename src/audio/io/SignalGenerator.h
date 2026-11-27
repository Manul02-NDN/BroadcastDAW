#pragma once

#include <atomic>
#include <cmath>
#include <cstdint>

#include "core/AtomicMeters.h"

namespace daw::audio {

enum class TestSignalType : int {
    Off = 0,
    Sine1kHz = 1,
    Sine440Hz = 2,
    PinkNoise = 3,
    WhiteNoise = 4
};

// RT-safe broadcast calibration generator (-20 dBFS / -18 dBFS reference sine, pink/white noise).
class SignalGenerator {
public:
    void prepare(double sampleRate) noexcept {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
        phase_ = 0.0;
    }

    void setType(TestSignalType t) noexcept { type_.store(static_cast<int>(t), std::memory_order_relaxed); }
    TestSignalType type() const noexcept { return static_cast<TestSignalType>(type_.load(std::memory_order_relaxed)); }

    void setLevelDb(float db) noexcept {
        levelDb_.store(std::clamp(db, -60.0f, 0.0f), std::memory_order_relaxed);
    }
    float levelDb() const noexcept { return levelDb_.load(std::memory_order_relaxed); }

    void setRouteToMaster(bool enabled) noexcept { routeToMaster_.store(enabled, std::memory_order_relaxed); }
    bool routeToMaster() const noexcept { return routeToMaster_.load(std::memory_order_relaxed); }

    // Generates mono test signal into `dst` (overwriting).
    void generate(float* dst, int numSamples) noexcept {
        if (!dst || numSamples <= 0) return;
        const auto t = type();
        if (t == TestSignalType::Off) {
            for (int i = 0; i < numSamples; ++i) dst[i] = 0.0f;
            return;
        }

        const float gain = daw::core::dbToLinear(levelDb());
        constexpr double kTwoPi = 6.28318530717958647692;

        if (t == TestSignalType::Sine1kHz || t == TestSignalType::Sine440Hz) {
            const double freq = (t == TestSignalType::Sine1kHz) ? 1000.0 : 440.0;
            const double inc = kTwoPi * freq / sampleRate_;
            for (int i = 0; i < numSamples; ++i) {
                dst[i] = static_cast<float>(std::sin(phase_)) * gain;
                phase_ += inc;
                if (phase_ >= kTwoPi) phase_ -= kTwoPi;
            }
            return;
        }

        if (t == TestSignalType::WhiteNoise) {
            for (int i = 0; i < numSamples; ++i) {
                dst[i] = nextWhite() * gain;
            }
            return;
        }

        // Paul Kellet's refined pink noise approximation
        for (int i = 0; i < numSamples; ++i) {
            const float white = nextWhite();
            b0_ = 0.99886f * b0_ + white * 0.0555179f;
            b1_ = 0.99332f * b1_ + white * 0.0750759f;
            b2_ = 0.96900f * b2_ + white * 0.1538520f;
            b3_ = 0.86650f * b3_ + white * 0.3104856f;
            b4_ = 0.55000f * b4_ + white * 0.5329522f;
            b5_ = -0.7616f * b5_ - white * 0.0168980f;
            const float pink = (b0_ + b1_ + b2_ + b3_ + b4_ + b5_ + b6_ + white * 0.5362f) * 0.11f;
            b6_ = white * 0.115926f;
            dst[i] = pink * gain;
        }
    }

private:
    float nextWhite() noexcept {
        // Fast deterministic xorshift32 PRNG (RT-safe)
        uint32_t x = rngState_;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        rngState_ = x;
        return static_cast<float>(static_cast<int32_t>(x)) * (1.0f / 2147483648.0f);
    }

    double sampleRate_ = 48000.0;
    double phase_ = 0.0;
    uint32_t rngState_ = 0x12345678u;
    float b0_ = 0.0f, b1_ = 0.0f, b2_ = 0.0f, b3_ = 0.0f, b4_ = 0.0f, b5_ = 0.0f, b6_ = 0.0f;

    std::atomic<int> type_{static_cast<int>(TestSignalType::Off)};
    std::atomic<float> levelDb_{-20.0f};
    std::atomic<bool> routeToMaster_{false};
};

}  // namespace daw::audio
