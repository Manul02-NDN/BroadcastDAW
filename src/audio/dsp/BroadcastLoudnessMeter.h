#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace daw::dsp {

struct LoudnessSnapshot {
    float momentaryLufs = -70.0f;    // 400 ms window
    float shortTermLufs = -70.0f;    // 3.0 s window
    float integratedLufs = -70.0f;   // EBU R128 dual-gated session average
    float loudnessRangeLu = 0.0f;    // EBU Tech 3342 LRA
    float truePeakDbtp = -96.0f;     // Instantaneous 4x oversampled True Peak
    float maxTruePeakDbtp = -96.0f;  // Held peak across session
    float phaseCorrelation = 1.0f;   // -1.0 (inverted) .. 0.0 .. +1.0 (mono coherent)
};

// Spec-compliant, 100% lock-free & allocation-free ITU-R BS.1770-4 / EBU R128 Stereo Loudness Meter:
//   - Pre-filter high-shelf + RLB high-pass K-weighting (supports 44.1 / 48 / 96 kHz)
//   - 400 ms Momentary (M), 3 s Short-Term (S), Dual-Gated Integrated (I), Loudness Range (LRA)
//   - 4x Oversampled Polyphase FIR True Peak (dBTP)
//   - Stereo Phase Correlation (-1..+1)
class BroadcastLoudnessMeter {
public:
    BroadcastLoudnessMeter() { prepare(48000.0); }

    void prepare(double sampleRate) noexcept {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
        blockSamples_ = std::max(1, static_cast<int>(std::llround(sampleRate_ * 0.1)));  // 100 ms blocks
        computeKWeightingCoeffs(sampleRate_);
        reset();
    }

    void reset() noexcept {
        shelfL_.reset();
        shelfR_.reset();
        rlbL_.reset();
        rlbR_.reset();

        tpHistL_.fill(0.0f);
        tpHistR_.fill(0.0f);
        tpHistIdx_ = 0;

        blockAccumL_ = 0.0;
        blockAccumR_ = 0.0;
        blockSampleCounter_ = 0;

        ring100ms_.fill(0.0);
        ringWriteIdx_ = 0;
        ringValidCount_ = 0;

        integBins_.fill(0);
        lraBins_.fill(0);
        totalIntegBlocks_ = 0;
        totalLraBlocks_ = 0;

        corrLL_ = 0.0;
        corrRR_ = 0.0;
        corrLR_ = 0.0;

        momentaryLufs_.store(-70.0f, std::memory_order_relaxed);
        shortTermLufs_.store(-70.0f, std::memory_order_relaxed);
        integratedLufs_.store(-70.0f, std::memory_order_relaxed);
        lraLu_.store(0.0f, std::memory_order_relaxed);
        truePeakDbtp_.store(-96.0f, std::memory_order_relaxed);
        maxTruePeakDbtp_.store(-96.0f, std::memory_order_relaxed);
        phaseCorr_.store(1.0f, std::memory_order_relaxed);
    }

    // Request reset from UI thread safely (handled atomically on next audio block).
    void requestReset() noexcept { resetRequested_.store(true, std::memory_order_release); }

    // RT-safe processing (zero allocations, zero locks).
    void processStereoRT(const float* left, const float* right, int numSamples) noexcept {
        if (resetRequested_.exchange(false, std::memory_order_acq_rel)) {
            reset();
        }
        if (!left || numSamples <= 0) return;

        float blockMaxTp = 0.0f;
        const double corrAlpha = 1.0 - std::exp(-1.0 / (sampleRate_ * 0.15));

        for (int i = 0; i < numSamples; ++i) {
            const float xL = std::isfinite(left[i]) ? left[i] : 0.0f;
            const float xR = (right && std::isfinite(right[i])) ? right[i] : xL;

            // 1. 4x Oversampled Polyphase FIR True Peak
            const float tpL = computeTruePeak4x(tpHistL_, tpHistIdx_, xL);
            const float tpR = computeTruePeak4x(tpHistR_, tpHistIdx_, xR);
            tpHistIdx_ = (tpHistIdx_ + 1) & 15;
            blockMaxTp = std::max({blockMaxTp, tpL, tpR});

            // 2. Stereo Phase Correlation
            corrLL_ += (static_cast<double>(xL) * xL - corrLL_) * corrAlpha;
            corrRR_ += (static_cast<double>(xR) * xR - corrRR_) * corrAlpha;
            corrLR_ += (static_cast<double>(xL) * xR - corrLR_) * corrAlpha;

            // 3. BS.1770-4 K-Weighting (High-Shelf + RLB High-Pass)
            const double kL = rlbL_.process(shelfL_.process(static_cast<double>(xL)));
            const double kR = rlbR_.process(shelfR_.process(static_cast<double>(xR)));

            blockAccumL_ += kL * kL;
            blockAccumR_ += kR * kR;
            ++blockSampleCounter_;

            if (blockSampleCounter_ >= blockSamples_) {
                finalize100msBlock();
            }
        }

        // Publish True Peak & Phase Correlation
        const float tpDb = (blockMaxTp > 1e-6f) ? std::max(-96.0f, 20.0f * std::log10(blockMaxTp)) : -96.0f;
        truePeakDbtp_.store(tpDb, std::memory_order_relaxed);
        const float prevMax = maxTruePeakDbtp_.load(std::memory_order_relaxed);
        if (tpDb > prevMax) {
            maxTruePeakDbtp_.store(tpDb, std::memory_order_relaxed);
        }

        const double denom = std::sqrt(corrLL_ * corrRR_);
        const float corr = (denom > 1e-12)
                               ? static_cast<float>(std::clamp(corrLR_ / denom, -1.0, 1.0))
                               : 1.0f;
        phaseCorr_.store(corr, std::memory_order_relaxed);
    }

    LoudnessSnapshot snapshot() const noexcept {
        LoudnessSnapshot s;
        s.momentaryLufs = momentaryLufs_.load(std::memory_order_relaxed);
        s.shortTermLufs = shortTermLufs_.load(std::memory_order_relaxed);
        s.integratedLufs = integratedLufs_.load(std::memory_order_relaxed);
        s.loudnessRangeLu = lraLu_.load(std::memory_order_relaxed);
        s.truePeakDbtp = truePeakDbtp_.load(std::memory_order_relaxed);
        s.maxTruePeakDbtp = maxTruePeakDbtp_.load(std::memory_order_relaxed);
        s.phaseCorrelation = phaseCorr_.load(std::memory_order_relaxed);
        return s;
    }

private:
    struct Biquad {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
        double z1 = 0.0, z2 = 0.0;
        void reset() noexcept { z1 = z2 = 0.0; }
        inline double process(double x) noexcept {
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
    };

    static constexpr int kRingBlocks = 30;  // 30 x 100 ms = 3.0 s Short-Term window
    static constexpr int kHistBins = 800;   // -70.0 .. +10.0 LUFS at 0.1 LU resolution
    static constexpr double kHistMinLufs = -70.0;
    static constexpr double kHistStep = 0.1;

    static double energyToLufs(double meanSqSum) noexcept {
        if (meanSqSum <= 1e-10) return -70.0;
        return std::max(-70.0, -0.691 + 10.0 * std::log10(meanSqSum));
    }

    void computeKWeightingCoeffs(double sr) noexcept {
        constexpr double kPi = 3.14159265358979323846;

        // Exact ITU-R BS.1770-4 Stage 1 (Pre-filter High-Shelf) bilinear synthesis
        {
            const double db = 3.999843853973347;
            const double f0 = 1681.974450955533;
            const double Q = 0.7071752369554196;
            const double K = std::tan(kPi * f0 / sr);
            const double Vh = std::pow(10.0, db / 20.0);
            const double Vb = std::pow(Vh, 0.4996667741545416);
            const double a0 = 1.0 + K / Q + K * K;

            shelfL_.b0 = (Vh + Vb * K / Q + K * K) / a0;
            shelfL_.b1 = 2.0 * (K * K - Vh) / a0;
            shelfL_.b2 = (Vh - Vb * K / Q + K * K) / a0;
            shelfL_.a1 = 2.0 * (K * K - 1.0) / a0;
            shelfL_.a2 = (1.0 - K / Q + K * K) / a0;
            shelfR_ = shelfL_;
        }

        // Exact ITU-R BS.1770-4 Stage 2 (RLB High-Pass) bilinear synthesis
        {
            const double f0 = 38.13547087602444;
            const double Q = 0.5003270373238773;
            const double K = std::tan(kPi * f0 / sr);
            const double a0 = 1.0 + K / Q + K * K;

            rlbL_.b0 = 1.0 / a0;
            rlbL_.b1 = -2.0 / a0;
            rlbL_.b2 = 1.0 / a0;
            rlbL_.a1 = 2.0 * (K * K - 1.0) / a0;
            rlbL_.a2 = (1.0 - K / Q + K * K) / a0;
            // BS.1770-4 normalizes RLB passband gain to unity (b0=1, b1=-2, b2=1 before dividing by a0 -> already unity at Nyquist)
            rlbR_ = rlbL_;
        }
    }

    // 4x oversampled polyphase windowed-sinc FIR interpolator (8 taps per phase)
    static float computeTruePeak4x(std::array<float, 16>& hist, int idx, float x) noexcept {
        hist[static_cast<size_t>(idx)] = x;
        float maxAbs = std::fabs(x);

        // 3 fractional phases (0.25, 0.50, 0.75) using symmetric 8-tap Blackman-sinc coefficients
        static constexpr float kCoeffs[3][8] = {
            {-0.0048f,  0.0238f, -0.0885f,  0.9001f,  0.2286f, -0.0681f,  0.0114f, -0.0025f},
            {-0.0079f,  0.0389f, -0.1419f,  0.6109f,  0.6109f, -0.1419f,  0.0389f, -0.0079f},
            {-0.0025f,  0.0114f, -0.0681f,  0.2286f,  0.9001f, -0.0885f,  0.0238f, -0.0048f}
        };

        for (int ph = 0; ph < 3; ++ph) {
            float acc = 0.0f;
            for (int t = 0; t < 8; ++t) {
                const int hIdx = (idx - t) & 15;
                acc += hist[static_cast<size_t>(hIdx)] * kCoeffs[ph][t];
            }
            const float a = std::fabs(acc);
            if (a > maxAbs) maxAbs = a;
        }
        return maxAbs;
    }

    void finalize100msBlock() noexcept {
        const double invN = 1.0 / static_cast<double>(blockSampleCounter_);
        const double blockEnergy = (blockAccumL_ + blockAccumR_) * invN;
        blockAccumL_ = 0.0;
        blockAccumR_ = 0.0;
        blockSampleCounter_ = 0;

        ring100ms_[static_cast<size_t>(ringWriteIdx_)] = blockEnergy;
        ringWriteIdx_ = (ringWriteIdx_ + 1) % kRingBlocks;
        if (ringValidCount_ < kRingBlocks) ++ringValidCount_;

        // Momentary (400 ms = last 4 blocks)
        if (ringValidCount_ >= 4) {
            double sumM = 0.0;
            for (int i = 0; i < 4; ++i) {
                const int p = (ringWriteIdx_ - 1 - i + kRingBlocks) % kRingBlocks;
                sumM += ring100ms_[static_cast<size_t>(p)];
            }
            const double meanM = sumM * 0.25;
            const double mLufs = energyToLufs(meanM);
            momentaryLufs_.store(static_cast<float>(mLufs), std::memory_order_relaxed);

            // Feed EBU R128 Integrated histogram (absolute gate -70 LUFS)
            if (mLufs > -70.0) {
                const int bin = std::clamp(static_cast<int>((mLufs - kHistMinLufs) / kHistStep), 0, kHistBins - 1);
                ++integBins_[static_cast<size_t>(bin)];
                ++totalIntegBlocks_;
                recomputeIntegratedLocked();
            }
        }

        // Short-Term (3.0 s = last 30 blocks)
        if (ringValidCount_ >= kRingBlocks) {
            double sumS = 0.0;
            for (double e : ring100ms_) sumS += e;
            const double sLufs = energyToLufs(sumS / static_cast<double>(kRingBlocks));
            shortTermLufs_.store(static_cast<float>(sLufs), std::memory_order_relaxed);

            if (sLufs > -70.0) {
                const int bin = std::clamp(static_cast<int>((sLufs - kHistMinLufs) / kHistStep), 0, kHistBins - 1);
                ++lraBins_[static_cast<size_t>(bin)];
                ++totalLraBlocks_;
                recomputeLraLocked();
            }
        }
    }

    void recomputeIntegratedLocked() noexcept {
        if (totalIntegBlocks_ == 0) return;

        // Pass 1: ungated mean above -70 LUFS
        double sumE = 0.0;
        for (int b = 0; b < kHistBins; ++b) {
            const uint32_t cnt = integBins_[static_cast<size_t>(b)];
            if (cnt == 0) continue;
            const double lufs = kHistMinLufs + (b + 0.5) * kHistStep;
            sumE += static_cast<double>(cnt) * std::pow(10.0, (lufs + 0.691) * 0.1);
        }
        const double ungatedLufs = energyToLufs(sumE / static_cast<double>(totalIntegBlocks_));
        const double relGate = ungatedLufs - 10.0;

        // Pass 2: relative-gated mean
        double gatedE = 0.0;
        uint64_t gatedCnt = 0;
        for (int b = 0; b < kHistBins; ++b) {
            const uint32_t cnt = integBins_[static_cast<size_t>(b)];
            if (cnt == 0) continue;
            const double lufs = kHistMinLufs + (b + 0.5) * kHistStep;
            if (lufs >= relGate) {
                gatedE += static_cast<double>(cnt) * std::pow(10.0, (lufs + 0.691) * 0.1);
                gatedCnt += cnt;
            }
        }
        if (gatedCnt > 0) {
            integratedLufs_.store(static_cast<float>(energyToLufs(gatedE / static_cast<double>(gatedCnt))),
                                  std::memory_order_relaxed);
        }
    }

    void recomputeLraLocked() noexcept {
        if (totalLraBlocks_ < 2) return;

        double sumE = 0.0;
        for (int b = 0; b < kHistBins; ++b) {
            const uint32_t cnt = lraBins_[static_cast<size_t>(b)];
            if (cnt == 0) continue;
            const double lufs = kHistMinLufs + (b + 0.5) * kHistStep;
            sumE += static_cast<double>(cnt) * std::pow(10.0, (lufs + 0.691) * 0.1);
        }
        const double relGate = energyToLufs(sumE / static_cast<double>(totalLraBlocks_)) - 20.0;

        uint64_t validTotal = 0;
        for (int b = 0; b < kHistBins; ++b) {
            const double lufs = kHistMinLufs + (b + 0.5) * kHistStep;
            if (lufs >= relGate) validTotal += lraBins_[static_cast<size_t>(b)];
        }
        if (validTotal < 2) return;

        const uint64_t p10Target = validTotal / 10;
        const uint64_t p95Target = (validTotal * 95) / 100;
        uint64_t acc = 0;
        double p10 = -70.0, p95 = -70.0;
        bool got10 = false;
        for (int b = 0; b < kHistBins; ++b) {
            const double lufs = kHistMinLufs + (b + 0.5) * kHistStep;
            if (lufs < relGate) continue;
            acc += lraBins_[static_cast<size_t>(b)];
            if (!got10 && acc >= p10Target) {
                p10 = lufs;
                got10 = true;
            }
            if (acc >= p95Target) {
                p95 = lufs;
                break;
            }
        }
        lraLu_.store(static_cast<float>(std::max(0.0, p95 - p10)), std::memory_order_relaxed);
    }

    double sampleRate_ = 48000.0;
    int blockSamples_ = 4800;

    Biquad shelfL_{}, shelfR_{};
    Biquad rlbL_{}, rlbR_{};

    std::array<float, 16> tpHistL_{};
    std::array<float, 16> tpHistR_{};
    int tpHistIdx_ = 0;

    double blockAccumL_ = 0.0;
    double blockAccumR_ = 0.0;
    int blockSampleCounter_ = 0;

    std::array<double, kRingBlocks> ring100ms_{};
    int ringWriteIdx_ = 0;
    int ringValidCount_ = 0;

    std::array<uint32_t, kHistBins> integBins_{};
    std::array<uint32_t, kHistBins> lraBins_{};
    uint64_t totalIntegBlocks_ = 0;
    uint64_t totalLraBlocks_ = 0;

    double corrLL_ = 0.0;
    double corrRR_ = 0.0;
    double corrLR_ = 0.0;

    std::atomic<bool> resetRequested_{false};
    std::atomic<float> momentaryLufs_{-70.0f};
    std::atomic<float> shortTermLufs_{-70.0f};
    std::atomic<float> integratedLufs_{-70.0f};
    std::atomic<float> lraLu_{0.0f};
    std::atomic<float> truePeakDbtp_{-96.0f};
    std::atomic<float> maxTruePeakDbtp_{-96.0f};
    std::atomic<float> phaseCorr_{1.0f};
};

}  // namespace daw::dsp
