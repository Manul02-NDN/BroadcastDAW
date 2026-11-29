#include "audio/dsp/ChannelAutoAligner.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstring>

#include <juce_dsp/juce_dsp.h>

namespace daw::dsp {

namespace {

float computeRmsDb(const float* x, int n) noexcept {
    double sumSq = 0.0;
    for (int i = 0; i < n; ++i) {
        const double v = static_cast<double>(x[i]);
        sumSq += v * v;
    }
    const double rms = std::sqrt(sumSq / static_cast<double>(std::max(1, n)));
    return rms > 1e-6 ? static_cast<float>(20.0 * std::log10(rms)) : -96.0f;
}

// Exact normalized Pearson correlation over the overlapping slice at a specific integer lag.
// lag > 0 means `ch` arrives later than `ref`: ch[n + lag] aligns with ref[n].
double exactOverlapCorrelation(const float* ref, const float* ch, int n, int lag) noexcept {
    const int startRef = std::max(0, -lag);
    const int endRef = std::min(n, n - lag);
    if (endRef - startRef < 64) return 0.0;

    double dot = 0.0;
    double eRef = 0.0;
    double eCh = 0.0;
    for (int i = startRef; i < endRef; ++i) {
        const double r = static_cast<double>(ref[i]);
        const double c = static_cast<double>(ch[i + lag]);
        dot += r * c;
        eRef += r * r;
        eCh += c * c;
    }
    const double denom = std::sqrt(eRef * eCh);
    return denom > 1e-12 ? (dot / denom) : 0.0;
}

}  // namespace

ChannelAutoAligner::ChannelAutoAligner() {
    prepare(48000.0);
}

void ChannelAutoAligner::prepare(double sampleRate) {
    cancelCapture();
    sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
    for (auto& b : captureBufs_) {
        b.assign(static_cast<size_t>(kCaptureFrames), 0.0f);
    }
    captureMask_.fill(0);
}

bool ChannelAutoAligner::beginCapture(int refChannel,
                                      const std::vector<int>& targetChannels,
                                      int maxLagSamples) {
    if (refChannel < 0 || refChannel >= daw::audio::kMaxMixerInputs) return false;
    if (state_.load(std::memory_order_acquire) == static_cast<int>(CaptureState::Capturing)) {
        return false;
    }

    // Disarm first so RT thread never touches buffers while we configure masks.
    state_.store(static_cast<int>(CaptureState::Idle), std::memory_order_release);
    captureMask_.fill(0);
    captureMask_[static_cast<size_t>(refChannel)] = 1;

    std::vector<int> cleanTargets;
    cleanTargets.reserve(targetChannels.size());
    for (int ch : targetChannels) {
        if (ch >= 0 && ch < daw::audio::kMaxMixerInputs && ch != refChannel) {
            if (captureMask_[static_cast<size_t>(ch)] == 0) {
                captureMask_[static_cast<size_t>(ch)] = 1;
                cleanTargets.push_back(ch);
            }
        }
    }

    {
        std::lock_guard<std::mutex> lk(resultMu_);
        activeTargets_ = std::move(cleanTargets);
    }

    refChannel_.store(refChannel, std::memory_order_relaxed);
    maxLagSamples_.store(std::clamp(maxLagSamples, 64, kMaxAlignDelaySamples), std::memory_order_relaxed);
    capturedFrames_.store(0, std::memory_order_relaxed);
    state_.store(static_cast<int>(CaptureState::Capturing), std::memory_order_release);
    return true;
}

void ChannelAutoAligner::cancelCapture() noexcept {
    state_.store(static_cast<int>(CaptureState::Idle), std::memory_order_release);
    capturedFrames_.store(0, std::memory_order_relaxed);
}

void ChannelAutoAligner::captureBlockRT(int channel, const float* left, const float* right,
                                        bool undoPhaseInvert, int numSamples) noexcept {
    if (state_.load(std::memory_order_acquire) != static_cast<int>(CaptureState::Capturing)) return;
    if (channel < 0 || channel >= daw::audio::kMaxMixerInputs || !left || numSamples <= 0) return;
    if (captureMask_[static_cast<size_t>(channel)] == 0) return;

    const int writePos = capturedFrames_.load(std::memory_order_relaxed);
    if (writePos >= kCaptureFrames) return;

    const int take = std::min(numSamples, kCaptureFrames - writePos);
    float* dst = captureBufs_[static_cast<size_t>(channel)].data() + writePos;
    const float sign = undoPhaseInvert ? -1.0f : 1.0f;

    if (right && right != left) {
        for (int i = 0; i < take; ++i) {
            dst[i] = 0.5f * (left[i] + right[i]) * sign;
        }
    } else {
        for (int i = 0; i < take; ++i) {
            dst[i] = left[i] * sign;
        }
    }
}

void ChannelAutoAligner::advanceCaptureRT(int numSamples) noexcept {
    if (state_.load(std::memory_order_acquire) != static_cast<int>(CaptureState::Capturing) || numSamples <= 0) {
        return;
    }
    const int next = capturedFrames_.load(std::memory_order_relaxed) + numSamples;
    if (next >= kCaptureFrames) {
        capturedFrames_.store(kCaptureFrames, std::memory_order_relaxed);
        state_.store(static_cast<int>(CaptureState::Ready), std::memory_order_release);
    } else {
        capturedFrames_.store(next, std::memory_order_relaxed);
    }
}

bool ChannelAutoAligner::analyze(bool autoCorrectPolarity,
                                 std::vector<ChannelAlignMeasurement>& outResults,
                                 std::string* outSummary) {
    outResults.clear();
    if (state_.load(std::memory_order_acquire) != static_cast<int>(CaptureState::Ready)) {
        if (outSummary) *outSummary = "Capture not ready.";
        return false;
    }

    const int refCh = refChannel_.load(std::memory_order_relaxed);
    const int maxLag = maxLagSamples_.load(std::memory_order_relaxed);
    std::vector<int> targets;
    {
        std::lock_guard<std::mutex> lk(resultMu_);
        targets = activeTargets_;
    }

    const float* refData = captureBufs_[static_cast<size_t>(refCh)].data();
    const float refRmsDb = computeRmsDb(refData, kCaptureFrames);
    if (refRmsDb < -60.0f) {
        state_.store(static_cast<int>(CaptureState::Idle), std::memory_order_release);
        if (outSummary) {
            *outSummary = "Reference Ch " + std::to_string(refCh + 1) +
                          " signal too quiet (" + std::to_string(static_cast<int>(refRmsDb)) + " dBFS).";
        }
        return false;
    }

    constexpr int kFftSize = 1 << kFftOrder;  // 16384
    juce::dsp::FFT fft(kFftOrder);

    std::vector<std::complex<float>> fftIn(kFftSize);
    std::vector<std::complex<float>> refSpec(kFftSize);
    std::vector<std::complex<float>> chSpec(kFftSize);
    std::vector<std::complex<float>> crossSpec(kFftSize);
    std::vector<std::complex<float>> corrTime(kFftSize);

    // Compute zero-padded FFT of Reference channel (mean-removed to avoid DC bias)
    double refMean = 0.0;
    for (int i = 0; i < kCaptureFrames; ++i) refMean += refData[i];
    refMean /= static_cast<double>(kCaptureFrames);

    for (int i = 0; i < kCaptureFrames; ++i) {
        fftIn[static_cast<size_t>(i)] = {static_cast<float>(refData[i] - refMean), 0.0f};
    }
    for (int i = kCaptureFrames; i < kFftSize; ++i) {
        fftIn[static_cast<size_t>(i)] = {0.0f, 0.0f};
    }
    fft.perform(fftIn.data(), refSpec.data(), false);

    // Build measurement entry for Reference channel first
    ChannelAlignMeasurement refMeas;
    refMeas.channel = refCh;
    refMeas.analyzed = true;
    refMeas.synced = true;
    refMeas.measuredLagSamples = 0;
    refMeas.measuredLagMs = 0.0;
    refMeas.correlation = 1.0f;
    refMeas.rmsDb = refRmsDb;
    refMeas.status = "Reference";
    outResults.push_back(refMeas);

    int maxGroupLag = 0;
    int syncedCount = 0;

    for (int ch : targets) {
        ChannelAlignMeasurement m;
        m.channel = ch;
        m.analyzed = true;

        const float* chData = captureBufs_[static_cast<size_t>(ch)].data();
        m.rmsDb = computeRmsDb(chData, kCaptureFrames);
        if (m.rmsDb < -60.0f) {
            m.status = "Low Signal";
            outResults.push_back(m);
            continue;
        }

        double chMean = 0.0;
        for (int i = 0; i < kCaptureFrames; ++i) chMean += chData[i];
        chMean /= static_cast<double>(kCaptureFrames);

        for (int i = 0; i < kCaptureFrames; ++i) {
            fftIn[static_cast<size_t>(i)] = {static_cast<float>(chData[i] - chMean), 0.0f};
        }
        for (int i = kCaptureFrames; i < kFftSize; ++i) {
            fftIn[static_cast<size_t>(i)] = {0.0f, 0.0f};
        }
        fft.perform(fftIn.data(), chSpec.data(), false);

        // Cross-spectrum X * conj(Ref): peak at +k means ch arrives later than ref by k samples
        for (int k = 0; k < kFftSize; ++k) {
            crossSpec[static_cast<size_t>(k)] = chSpec[static_cast<size_t>(k)] * std::conj(refSpec[static_cast<size_t>(k)]);
        }
        fft.perform(crossSpec.data(), corrTime.data(), true);

        int bestLag = 0;
        double bestAbsVal = -1.0;

        // Search positive lags [0 .. +maxLag]
        for (int lag = 0; lag <= maxLag; ++lag) {
            const double v = std::abs(static_cast<double>(corrTime[static_cast<size_t>(lag)].real()));
            if (v > bestAbsVal) {
                bestAbsVal = v;
                bestLag = lag;
            }
        }
        // Search negative lags [-maxLag .. -1] stored at [kFftSize - maxLag .. kFftSize - 1]
        for (int lag = 1; lag <= maxLag; ++lag) {
            const double v = std::abs(static_cast<double>(corrTime[static_cast<size_t>(kFftSize - lag)].real()));
            if (v > bestAbsVal) {
                bestAbsVal = v;
                bestLag = -lag;
            }
        }

        // Refine exact normalized Pearson correlation around peak lag (+/- 2 samples)
        double bestExactCorr = 0.0;
        int refinedLag = bestLag;
        for (int d = std::max(-maxLag, bestLag - 2); d <= std::min(maxLag, bestLag + 2); ++d) {
            const double r = exactOverlapCorrelation(refData, chData, kCaptureFrames, d);
            if (std::abs(r) > std::abs(bestExactCorr)) {
                bestExactCorr = r;
                refinedLag = d;
            }
        }

        m.measuredLagSamples = refinedLag;
        m.measuredLagMs = (static_cast<double>(refinedLag) / sampleRate_) * 1000.0;
        m.correlation = static_cast<float>(std::clamp(std::abs(bestExactCorr), 0.0, 1.0));
        m.polarityInverted = autoCorrectPolarity && (bestExactCorr < -0.35);

        if (m.correlation >= 0.35f) {
            m.synced = true;
            m.status = m.polarityInverted ? "Synced (Phase Ø)" : "Synced";
            if (refinedLag > maxGroupLag) maxGroupLag = refinedLag;
            ++syncedCount;
        } else {
            m.synced = false;
            m.status = "Low Corr";
        }

        outResults.push_back(m);
    }

    // Solve causal non-negative compensation delays so all synced channels + reference align together!
    for (auto& m : outResults) {
        if (m.synced) {
            const int delaySmp = std::clamp(maxGroupLag - m.measuredLagSamples, 0, kMaxAlignDelaySamples);
            m.appliedDelaySamples = delaySmp;
            m.appliedDelayMs = (static_cast<double>(delaySmp) / sampleRate_) * 1000.0;
        }
    }

    {
        std::lock_guard<std::mutex> lk(resultMu_);
        lastResults_ = outResults;
    }

    state_.store(static_cast<int>(CaptureState::Idle), std::memory_order_release);

    if (outSummary) {
        *outSummary = "Aligned " + std::to_string(syncedCount) + "/" + std::to_string(targets.size()) +
                      " channel(s) to Ref Ch " + std::to_string(refCh + 1) +
                      " (group offset " + std::to_string(maxGroupLag) + " smp).";
    }
    return true;
}

std::vector<ChannelAlignMeasurement> ChannelAutoAligner::lastResults() const {
    std::lock_guard<std::mutex> lk(resultMu_);
    return lastResults_;
}

}  // namespace daw::dsp
