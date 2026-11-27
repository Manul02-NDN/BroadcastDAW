#pragma once

#include <atomic>
#include <cstdint>

namespace daw::core {

struct AudioTelemetrySnapshot {
    double sampleRate = 48000.0;
    int bufferSize = 128;
    double inputLatencyMs = 0.0;
    double outputLatencyMs = 0.0;
    double roundTripLatencyMs = 0.0;
    int pdcLatencySamples = 0;
    double pdcLatencyMs = 0.0;
    double cpuLoadPercent = 0.0;
    double peakCpuLoadPercent = 0.0;
    uint64_t xruns = 0;
    uint64_t nanSanitizedCount = 0;
    uint64_t callbackCount = 0;
    bool aoipOnlyMode = false;
    bool running = false;
};

class AtomicAudioTelemetry {
public:
    void setStreamParams(double sr, int bufSize, double inLatMs, double outLatMs, bool aoipOnly) noexcept {
        sampleRate_.store(sr, std::memory_order_relaxed);
        bufferSize_.store(bufSize, std::memory_order_relaxed);
        inputLatencyMs_.store(inLatMs, std::memory_order_relaxed);
        outputLatencyMs_.store(outLatMs, std::memory_order_relaxed);
        aoipOnly_.store(aoipOnly, std::memory_order_relaxed);
    }

    void setRunning(bool running) noexcept { running_.store(running, std::memory_order_relaxed); }

    void setPdcLatencySamples(int samples) noexcept {
        pdcLatencySamples_.store(samples > 0 ? samples : 0, std::memory_order_relaxed);
    }

    void recordCallback(double elapsedSeconds, double budgetSeconds, uint32_t badSamples) noexcept {
        callbackCount_.fetch_add(1, std::memory_order_relaxed);
        if (badSamples > 0) {
            nanSanitized_.fetch_add(badSamples, std::memory_order_relaxed);
        }
        if (budgetSeconds > 0.0) {
            const double pct = (elapsedSeconds / budgetSeconds) * 100.0;
            const double prev = cpuLoadPct_.load(std::memory_order_relaxed);
            cpuLoadPct_.store(prev * 0.85 + pct * 0.15, std::memory_order_relaxed);

            double curPeak = peakCpuPct_.load(std::memory_order_relaxed);
            while (pct > curPeak && !peakCpuPct_.compare_exchange_weak(curPeak, pct, std::memory_order_relaxed)) {
            }
            if (elapsedSeconds > budgetSeconds) {
                xruns_.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }

    void resetCounters() noexcept {
        xruns_.store(0, std::memory_order_relaxed);
        nanSanitized_.store(0, std::memory_order_relaxed);
        peakCpuPct_.store(0.0, std::memory_order_relaxed);
    }

    AudioTelemetrySnapshot snapshot() const noexcept {
        AudioTelemetrySnapshot s;
        s.sampleRate = sampleRate_.load(std::memory_order_relaxed);
        s.bufferSize = bufferSize_.load(std::memory_order_relaxed);
        s.inputLatencyMs = inputLatencyMs_.load(std::memory_order_relaxed);
        s.outputLatencyMs = outputLatencyMs_.load(std::memory_order_relaxed);
        s.roundTripLatencyMs = s.inputLatencyMs + s.outputLatencyMs;
        s.pdcLatencySamples = pdcLatencySamples_.load(std::memory_order_relaxed);
        s.pdcLatencyMs = s.sampleRate > 0.0 ? (static_cast<double>(s.pdcLatencySamples) / s.sampleRate) * 1000.0 : 0.0;
        s.cpuLoadPercent = cpuLoadPct_.load(std::memory_order_relaxed);
        s.peakCpuLoadPercent = peakCpuPct_.load(std::memory_order_relaxed);
        s.xruns = xruns_.load(std::memory_order_relaxed);
        s.nanSanitizedCount = nanSanitized_.load(std::memory_order_relaxed);
        s.callbackCount = callbackCount_.load(std::memory_order_relaxed);
        s.aoipOnlyMode = aoipOnly_.load(std::memory_order_relaxed);
        s.running = running_.load(std::memory_order_relaxed);
        return s;
    }

private:
    std::atomic<double> sampleRate_{48000.0};
    std::atomic<int> bufferSize_{128};
    std::atomic<double> inputLatencyMs_{0.0};
    std::atomic<double> outputLatencyMs_{0.0};
    std::atomic<int> pdcLatencySamples_{0};
    std::atomic<double> cpuLoadPct_{0.0};
    std::atomic<double> peakCpuPct_{0.0};
    std::atomic<uint64_t> xruns_{0};
    std::atomic<uint64_t> nanSanitized_{0};
    std::atomic<uint64_t> callbackCount_{0};
    std::atomic<bool> aoipOnly_{false};
    std::atomic<bool> running_{false};
};

}  // namespace daw::core
