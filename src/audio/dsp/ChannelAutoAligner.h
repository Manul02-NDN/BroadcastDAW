#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "audio/io/IoPatchbay.h"

namespace daw::dsp {

struct ChannelAlignMeasurement {
    int channel = 0;
    bool analyzed = false;
    bool synced = false;
    int measuredLagSamples = 0;   // >0: channel arrives later than reference; <0: arrives earlier
    double measuredLagMs = 0.0;
    int appliedDelaySamples = 0;  // Non-negative causal delay applied to align the whole group
    double appliedDelayMs = 0.0;
    bool polarityInverted = false;
    float correlation = 0.0f;     // Absolute Pearson correlation [0..1] at peak lag
    float rmsDb = -96.0f;
    std::string status;
};

// RT-Safe Multi-Channel Audio Time & Phase Auto-Synchronizer (supports up to 128 simultaneous channels).
//
// How it works:
//   1. Non-RT thread calls beginCapture(refCh, targets, maxLagSamples).
//   2. RT audio thread lock-free copies 8192 samples (~170 ms @ 48 kHz) per participating channel
//      into pre-allocated buffers (ZERO allocations, ZERO locks, ZERO syscalls).
//   3. Non-RT thread calls analyze(): computes exact linear cross-correlation via 16384-pt FFT
//      to detect per-channel sub-millisecond arrival offset (samples) and polarity inversion,
//      then solves causal non-negative compensation delays so all channels align sample-accurately.
class ChannelAutoAligner {
public:
    static constexpr int kCaptureFrames = 8192;         // ~170.6 ms @ 48 kHz
    static constexpr int kFftOrder = 14;                // 16384-pt zero-padded linear FFT correlation
    static constexpr int kMaxAlignDelaySamples = 4800;  // 100 ms @ 48 kHz

    enum class CaptureState : int {
        Idle = 0,
        Capturing = 1,
        Ready = 2
    };

    ChannelAutoAligner();

    // Must be called off the RT audio thread.
    void prepare(double sampleRate);

    // Starts a lock-free multi-channel capture window on the RT audio thread.
    bool beginCapture(int refChannel,
                      const std::vector<int>& targetChannels,
                      int maxLagSamples = 2400);
    void cancelCapture() noexcept;

    CaptureState state() const noexcept {
        return static_cast<CaptureState>(state_.load(std::memory_order_acquire));
    }
    bool isCapturingRT() const noexcept {
        return state_.load(std::memory_order_acquire) == static_cast<int>(CaptureState::Capturing);
    }
    float captureProgress() const noexcept {
        return std::min(1.0f, static_cast<float>(capturedFrames_.load(std::memory_order_relaxed)) /
                                  static_cast<float>(kCaptureFrames));
    }

    // ---- Real-Time Audio Thread Interface (100% Lock-Free & Allocation-Free) ----
    void captureBlockRT(int channel, const float* left, const float* right,
                        bool undoPhaseInvert, int numSamples) noexcept;
    void advanceCaptureRT(int numSamples) noexcept;

    // ---- Non-RT FFT Cross-Correlation & Causal Delay Solver ----
    bool analyze(bool autoCorrectPolarity,
                 std::vector<ChannelAlignMeasurement>& outResults,
                 std::string* outSummary = nullptr);

    std::vector<ChannelAlignMeasurement> lastResults() const;
    int lastReferenceChannel() const noexcept { return refChannel_.load(std::memory_order_relaxed); }

    void setContinuousEnabled(bool enabled) noexcept {
        continuousEnabled_.store(enabled, std::memory_order_relaxed);
    }
    bool isContinuousEnabled() const noexcept {
        return continuousEnabled_.load(std::memory_order_relaxed);
    }

private:
    double sampleRate_ = 48000.0;
    std::atomic<int> state_{static_cast<int>(CaptureState::Idle)};
    std::atomic<int> capturedFrames_{0};
    std::atomic<int> refChannel_{0};
    std::atomic<int> maxLagSamples_{2400};
    std::atomic<bool> continuousEnabled_{false};

    // Pre-allocated RT capture storage: 128 channels x 8192 floats = 4.0 MB
    std::array<uint8_t, daw::audio::kMaxMixerInputs> captureMask_{};
    std::array<std::vector<float>, daw::audio::kMaxMixerInputs> captureBufs_{};

    mutable std::mutex resultMu_;
    std::vector<int> activeTargets_;
    std::vector<ChannelAlignMeasurement> lastResults_;
};

}  // namespace daw::dsp
