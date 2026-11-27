#pragma once

#include <algorithm>
#include <cmath>

namespace daw::dsp {

// Click-free one-pole parameter smoother (~5 ms time constant).
class ParamSmoother {
public:
    void prepare(double sampleRate, float smoothTimeMs = 5.0f) noexcept {
        const double sr = sampleRate > 0.0 ? sampleRate : 48000.0;
        const double tauSamples = std::max(1.0, sr * (static_cast<double>(smoothTimeMs) * 0.001));
        alpha_ = static_cast<float>(1.0 - std::exp(-1.0 / tauSamples));
    }

    void snap(float value) noexcept {
        current_ = value;
        target_ = value;
    }

    void setTarget(float target) noexcept { target_ = target; }

    inline float next() noexcept {
        current_ += (target_ - current_) * alpha_;
        return current_;
    }

    float current() const noexcept { return current_; }

private:
    float current_ = 0.0f;
    float target_ = 0.0f;
    float alpha_ = 0.01f;
};

// Lightweight stereo 2nd-order Butterworth High-Pass Filter (Direct Form II Transposed).
class StereoButterworthHpf {
public:
    void prepare(double sampleRate) noexcept {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
        reset();
        updateCoefficients(lastFreqHz_);
    }

    void reset() noexcept {
        z1L_ = z2L_ = z1R_ = z2R_ = 0.0f;
    }

    void setCutoffHz(float freqHz) noexcept {
        const float clamped = std::clamp(freqHz, 20.0f, 350.0f);
        if (std::fabs(clamped - lastFreqHz_) > 0.25f) {
            updateCoefficients(clamped);
        }
    }

    void processStereo(float* left, float* right, int numSamples) noexcept {
        for (int i = 0; i < numSamples; ++i) {
            const float xL = left[i];
            const float yL = b0_ * xL + z1L_;
            z1L_ = b1_ * xL - a1_ * yL + z2L_;
            z2L_ = b2_ * xL - a2_ * yL;
            left[i] = yL;

            if (right) {
                const float xR = right[i];
                const float yR = b0_ * xR + z1R_;
                z1R_ = b1_ * xR - a1_ * yR + z2R_;
                z2R_ = b2_ * xR - a2_ * yR;
                right[i] = yR;
            }
        }
    }

private:
    void updateCoefficients(float freqHz) noexcept {
        lastFreqHz_ = freqHz;
        constexpr double kPi = 3.14159265358979323846;
        const double w0 = 2.0 * kPi * static_cast<double>(freqHz) / sampleRate_;
        const double cosW0 = std::cos(w0);
        const double sinW0 = std::sin(w0);
        constexpr double q = 0.7071067811865476;  // Butterworth Q
        const double alpha = sinW0 / (2.0 * q);
        const double a0 = 1.0 + alpha;

        b0_ = static_cast<float>(((1.0 + cosW0) * 0.5) / a0);
        b1_ = static_cast<float>((-(1.0 + cosW0)) / a0);
        b2_ = static_cast<float>(((1.0 + cosW0) * 0.5) / a0);
        a1_ = static_cast<float>((-2.0 * cosW0) / a0);
        a2_ = static_cast<float>((1.0 - alpha) / a0);
    }

    double sampleRate_ = 48000.0;
    float lastFreqHz_ = 80.0f;
    float b0_ = 1.0f, b1_ = 0.0f, b2_ = 0.0f, a1_ = 0.0f, a2_ = 0.0f;
    float z1L_ = 0.0f, z2L_ = 0.0f, z1R_ = 0.0f, z2R_ = 0.0f;
};

// Constant-power (-3 dB center) stereo pan law.
inline void computePanGains(float pan, float& gainL, float& gainR) noexcept {
    const float p = std::clamp(pan, -1.0f, 1.0f);
    constexpr float kHalfPi = 1.5707963267948966f;
    const float angle = (p + 1.0f) * 0.5f * kHalfPi;
    gainL = std::cos(angle);
    gainR = std::sin(angle);
}

}  // namespace daw::dsp
