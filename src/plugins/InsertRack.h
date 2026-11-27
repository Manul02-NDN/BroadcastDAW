#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_processors/juce_audio_processors.h>

namespace daw::plugins {

constexpr int kMaxInsertSlots = 8;

enum class SidechainSourceType : int {
    None = 0,
    InputChannel = 1,
    Subgroup = 2,
    AuxBus = 3
};

struct SidechainBusProvider {
    // Provides read-only stereo pointers for a sidechain source bus during RT processing.
    using LookupFn = void (*)(void* ctx, SidechainSourceType type, int index,
                              const float*& outL, const float*& outR) noexcept;
    void* context = nullptr;
    LookupFn lookup = nullptr;
};

struct PluginSlotStatus {
    bool occupied = false;
    std::string name;
    std::string format;
    std::string vendor;
    bool bypassed = false;
    bool watchdogBypassed = false;
    bool lowLatencyBypassed = false;
    bool supportsSidechain = false;
    float wetDryMix = 1.0f;
    SidechainSourceType sidechainType = SidechainSourceType::None;
    int sidechainIndex = 0;
    int latencySamples = 0;
    float cpuLoadPercent = 0.0f;
    uint64_t nanTripCount = 0;
};

// Single hosted VST3/AU plugin slot with pre-allocated scratch buffers, host Wet/Dry mix,
// sidechain routing, CPU profiling, NaN/Inf Watchdog, and Live Low-Latency auto-bypass.
class PluginSlot {
public:
    PluginSlot(std::unique_ptr<juce::AudioPluginInstance> instance,
               juce::PluginDescription description);
    ~PluginSlot();

    PluginSlot(const PluginSlot&) = delete;
    PluginSlot& operator=(const PluginSlot&) = delete;

    // Must be called off the RT audio thread before publishing into InsertRack.
    void prepare(double sampleRate, int maxBlockSize);

    juce::AudioPluginInstance* instance() noexcept { return instance_.get(); }
    const juce::PluginDescription& description() const noexcept { return description_; }
    bool supportsSidechain() const noexcept { return hasSidechainBus_; }

    // Atomic live controls
    void setBypassed(bool b) noexcept { bypassed_.store(b, std::memory_order_relaxed); }
    bool isBypassed() const noexcept { return bypassed_.load(std::memory_order_relaxed); }

    void setWetDryMix(float mix) noexcept {
        wetDryMix_.store(std::clamp(mix, 0.0f, 1.0f), std::memory_order_relaxed);
    }
    float wetDryMix() const noexcept { return wetDryMix_.load(std::memory_order_relaxed); }

    void setSidechainSource(SidechainSourceType type, int index) noexcept {
        sidechainType_.store(static_cast<int>(type), std::memory_order_relaxed);
        sidechainIndex_.store(std::max(0, index), std::memory_order_relaxed);
    }
    SidechainSourceType sidechainType() const noexcept {
        return static_cast<SidechainSourceType>(sidechainType_.load(std::memory_order_relaxed));
    }
    int sidechainIndex() const noexcept { return sidechainIndex_.load(std::memory_order_relaxed); }

    void resetWatchdog() noexcept {
        watchdogBypassed_.store(false, std::memory_order_relaxed);
        consecutiveNanBlocks_ = 0;
    }
    bool isWatchdogBypassed() const noexcept { return watchdogBypassed_.load(std::memory_order_relaxed); }
    bool isLowLatencyBypassed() const noexcept { return lowLatencyBypassed_.load(std::memory_order_relaxed); }
    int reportedLatencySamples() const noexcept { return reportedLatencySamples_.load(std::memory_order_relaxed); }
    float cpuLoadPercent() const noexcept { return cpuLoadPercent_.load(std::memory_order_relaxed); }
    uint64_t nanTripCount() const noexcept { return nanTripCount_.load(std::memory_order_relaxed); }

    // State persistence (non-RT)
    std::string getStateBase64() const;
    bool setStateBase64(const std::string& b64);

    // Evaluates whether this slot is currently active in Live Low-Latency mode and returns its latency.
    int effectiveLatencySamplesRT(double sampleRate, bool lowLatencyMode, float lowLatencyThresholdMs) noexcept;

    // RT-safe processing (strictly lock-free on host side; protects broadcast output from NaN/Inf).
    // Returns number of bad/NaN samples sanitized.
    uint32_t processRT(float* left, float* right, int numSamples,
                       const SidechainBusProvider* scProvider,
                       double sampleRate,
                       bool lowLatencyMode,
                       float lowLatencyThresholdMs,
                       const juce::MidiBuffer* inputMidi = nullptr) noexcept;

    PluginSlotStatus status() const;

private:
    std::unique_ptr<juce::AudioPluginInstance> instance_;
    juce::PluginDescription description_;

    bool hasSidechainBus_ = false;
    int totalBusChannels_ = 2;
    int mainInputChannels_ = 2;
    int mainOutputChannels_ = 2;
    int maxBlockSize_ = 2048;

    // Pre-allocated RT scratch buffers (zero heap allocations during processRT)
    juce::AudioBuffer<float> procBuf_;
    juce::AudioBuffer<float> dryBuf_;
    juce::MidiBuffer midiBuf_;

    std::atomic<bool> bypassed_{false};
    std::atomic<bool> watchdogBypassed_{false};
    std::atomic<bool> lowLatencyBypassed_{false};
    std::atomic<float> wetDryMix_{1.0f};
    std::atomic<int> sidechainType_{static_cast<int>(SidechainSourceType::None)};
    std::atomic<int> sidechainIndex_{0};
    std::atomic<int> reportedLatencySamples_{0};
    std::atomic<float> cpuLoadPercent_{0.0f};
    std::atomic<uint64_t> nanTripCount_{0};
    int consecutiveNanBlocks_ = 0;
};

// Wait-free 8-slot Insert Rack attached to each Mixer Input Channel, Subgroup, Aux Bus, and Master PGM.
// Uses atomic plan swapping + epoch-based deferred slot retirement so the RT audio thread NEVER locks
// and NEVER destroys plugin instances.
class InsertRack {
public:
    InsertRack() = default;
    ~InsertRack();

    InsertRack(const InsertRack&) = delete;
    InsertRack& operator=(const InsertRack&) = delete;

    // Must be called when audio stream parameters change (non-RT).
    void prepare(double sampleRate, int maxBlockSize);

    // Slot mutations (non-RT / UI thread)
    std::shared_ptr<PluginSlot> setPlugin(int slotIndex,
                                          std::unique_ptr<juce::AudioPluginInstance> instance,
                                          const juce::PluginDescription& description);
    void removePlugin(int slotIndex);
    bool moveSlot(int fromIndex, int toIndex);
    void clearAll();

    // Reclaims removed PluginSlots once the RT thread has moved past their retirement epoch.
    // Call periodically from the UI timer (or immediately when audio engine is stopped).
    void reclaimRetiredSlots(bool forceImmediate = false);

    // Non-RT slot access
    std::shared_ptr<PluginSlot> slot(int slotIndex) const;
    PluginSlotStatus slotStatus(int slotIndex) const;
    int activePluginCount() const;

    // ---- Real-Time Audio Thread Interface (strictly wait-free & allocation-free) ----
    int effectiveLatencySamplesRT(double sampleRate, bool lowLatencyMode, float lowLatencyThresholdMs) noexcept;

    uint32_t processRT(float* left, float* right, int numSamples,
                       const SidechainBusProvider* scProvider,
                       double sampleRate,
                       bool lowLatencyMode,
                       float lowLatencyThresholdMs,
                       const juce::MidiBuffer* inputMidi = nullptr) noexcept;

private:
    struct RackPlan {
        std::array<PluginSlot*, kMaxInsertSlots> slots{};
        int count = 0;
    };

    struct RetiredSlot {
        std::shared_ptr<PluginSlot> slot;
        uint64_t retireEpoch = 0;
    };

    void publishPlanLocked();

    mutable std::mutex uiMu_;
    double sampleRate_ = 48000.0;
    int maxBlockSize_ = 2048;

    std::array<std::shared_ptr<PluginSlot>, kMaxInsertSlots> uiSlots_{};
    std::vector<RetiredSlot> retiredSlots_;

    static constexpr int kNumPlanBuffers = 4;
    std::array<RackPlan, kNumPlanBuffers> plans_{};
    int nextWritePlan_ = 1;
    std::atomic<int> activePlanIdx_{0};
    std::atomic<uint64_t> rtEpoch_{0};
};

}  // namespace daw::plugins
