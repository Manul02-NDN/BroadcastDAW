#pragma once

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <vector>

namespace daw::dsp {

// Pre-allocated, lock-free, sample-accurate Stereo Delay Line for Plugin Delay Compensation (PDC).
// Zero allocations during processStereoInPlace(); zero-overhead pass-through when delay == 0.
class StereoDelayLine {
public:
    static constexpr int kDefaultMaxDelaySamples = 65536;  // ~1.36 s @ 48 kHz

    StereoDelayLine() = default;

    // Must be called off the RT audio thread.
    void prepare(int maxDelaySamples = kDefaultMaxDelaySamples) {
        const uint32_t needed = static_cast<uint32_t>(std::max(256, maxDelaySamples + 1));
        capacity_ = std::bit_ceil(needed);
        mask_ = capacity_ - 1u;
        maxDelay_ = static_cast<int>(capacity_ - 1u);
        bufL_.assign(capacity_, 0.0f);
        bufR_.assign(capacity_, 0.0f);
        reset();
    }

    void reset() noexcept {
        if (!bufL_.empty()) {
            std::memset(bufL_.data(), 0, bufL_.size() * sizeof(float));
            std::memset(bufR_.data(), 0, bufR_.size() * sizeof(float));
        }
        writeIdx_ = 0;
    }

    void setDelaySamples(int delaySamples) noexcept {
        const int clamped = std::clamp(delaySamples, 0, maxDelay_);
        if (clamped != delaySamples_) {
            if (delaySamples_ == 0 && clamped > 0) {
                reset();
            }
            delaySamples_ = clamped;
        }
    }

    int delaySamples() const noexcept { return delaySamples_; }

    // RT-safe exact sample shift in-place.
    void processStereoInPlace(float* left, float* right, int numSamples) noexcept {
        if (delaySamples_ <= 0 || capacity_ == 0 || numSamples <= 0) return;

        const uint32_t d = static_cast<uint32_t>(delaySamples_);
        uint32_t w = writeIdx_;
        float* bL = bufL_.data();
        float* bR = bufR_.data();

        for (int i = 0; i < numSamples; ++i) {
            const uint32_t r = (w - d) & mask_;
            if (left) {
                const float inL = left[i];
                left[i] = bL[r];
                bL[w] = inL;
            }
            if (right) {
                const float inR = right[i];
                right[i] = bR[r];
                bR[w] = inR;
            }
            w = (w + 1u) & mask_;
        }
        writeIdx_ = w;
    }

private:
    uint32_t capacity_ = 0;
    uint32_t mask_ = 0;
    int maxDelay_ = 0;
    int delaySamples_ = 0;
    uint32_t writeIdx_ = 0;
    std::vector<float> bufL_;
    std::vector<float> bufR_;
};

}  // namespace daw::dsp
