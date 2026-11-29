#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <crosslink/crosslink_sdk.h>

#include "core/PlanarSpscRingBuffer.h"
#include "crosslink/CrossLinkTypes.h"

namespace daw::clink {

// Native CrossLink AoIP Engine bridging CrossLinkSDK (v1.0.0) to the DAW's Real-Time audio thread
// strictly via lock-free planar SPSC ring buffers and a dedicated CrossLink I/O pump thread.
//
// Thread-safety contract:
//  - readRxAudioRT() and writeTxAudioRT() are 100% lock-free, allocation-free, syscall-free.
//  - All cl_sender_* / cl_receiver_* calls run exclusively on the CrossLink I/O or control threads.
class CrossLinkEngine {
public:
    CrossLinkEngine();
    ~CrossLinkEngine();

    CrossLinkEngine(const CrossLinkEngine&) = delete;
    CrossLinkEngine& operator=(const CrossLinkEngine&) = delete;

    // SDK introspection
    static std::string sdkVersion();
    static std::string simdInfo();
    static bool checkAbi();

    // Prepares internal SPSC ring buffers (call off the RT audio thread, before audio starts).
    void prepare(double dawSampleRate, uint32_t dawBlockFrames);

    // Lifecycle controls (non-RT / UI / control thread)
    bool startRx(const CrossLinkLinkConfig& cfg, std::string* outError = nullptr);
    void stopRx();
    bool startTx(const CrossLinkLinkConfig& cfg, std::string* outError = nullptr);
    void stopTx();
    void stopAll();

    bool isRxRunning() const noexcept { return rxRunning_.load(std::memory_order_acquire); }
    bool isTxRunning() const noexcept { return txRunning_.load(std::memory_order_acquire); }

    CrossLinkLinkConfig config() const;

    // Live runtime adjustments (non-RT)
    bool setLatencyMs(uint32_t latencyMs);
    bool setAdaptiveJitter(bool enabled);
    bool setAudioCodec(int32_t codecProfile);
    bool setAudioBitrateKbps(int32_t kbpsPerCh);
    bool setWifiRedundancy(bool enabled, uint32_t staggerUs = 1500);
    bool setNetworkInterfaces(const std::string& primaryIp, const std::string& secondaryIp);

    // ---- CrossLink MIDI 2.0 over IP (16 ports, MidiDejitterQueue, epoch panic protection) ----
    using MidiRxCallback = std::function<void(const CL_MidiEvent&)>;
    void setMidiRxCallback(MidiRxCallback cb);
    bool sendMidi(uint8_t status, uint8_t data1, uint8_t data2, uint8_t port = 0, uint64_t mediaTsUs = 0);
    bool setMidiOnlyMode(bool enabled);
    bool isMidiOnlyMode() const noexcept { return midiOnlyMode_.load(std::memory_order_relaxed); }

    // ---- CrossLink Bidirectional ControlSync (3x redundant studio state & scene sync) ----
    using ControlSyncCallback = std::function<void(const CL_ControlSyncState&)>;
    void setControlSyncCallback(ControlSyncCallback cb);
    bool sendControlSync(const CL_ControlSyncState& state);

    // ---- Real-Time Audio Thread Interface (strictly lock-free & allocation-free) ----
    // Fractional Clock-Drift Auto-Sync (ASRC): smoothly compensates quartz drift between
    // CoreAudio Hardware Clock and CrossLink AoIP network clock with zero clicks/dropouts.
    void setDriftAutoSyncEnabled(bool enabled) noexcept {
        driftAutoSyncEnabled_.store(enabled, std::memory_order_relaxed);
    }
    bool isDriftAutoSyncEnabled() const noexcept {
        return driftAutoSyncEnabled_.load(std::memory_order_relaxed);
    }
    double driftSyncRatio() const noexcept { return rxDriftRatio_.load(std::memory_order_relaxed); }

    // Reads up to `numChannels` (<= 64) planar float32 frames from the CrossLink RX ring.
    // Always writes `numFrames` per channel (zero-fills when RX is stopped or underruns).
    void readRxAudioRT(float* const* dstPlanes, uint32_t numChannels, uint32_t numFrames) noexcept;

    // Pure RT-safe drift-compensating ring consumer (also exposed for direct deterministic testing).
    void readRingWithDriftSyncRT(daw::core::PlanarSpscRingBuffer& ring,
                                 float* const* dstPlanes,
                                 uint32_t numChannels,
                                 uint32_t numFrames,
                                 uint32_t targetFillFrames) noexcept;

    // Writes up to `numChannels` (<= 64) planar float32 frames into the CrossLink TX ring.
    void writeTxAudioRT(const float* const* srcPlanes, uint32_t numChannels, uint32_t numFrames) noexcept;

    // Telemetry & Discovery (non-RT)
    CrossLinkLinkStats stats() const;
    CL_AudioChannelStats channelStats(uint16_t channelIndex) const;

    static std::vector<CrossLinkDiscoveredNode> discoverNodes(int timeoutMs = 400,
                                                              uint16_t discoveryPort = 5021);
    static std::vector<CrossLinkNetInterface> listNetworkInterfaces(bool includeDisconnected = false);

private:
    void ensureIoThreadStarted();
    void stopIoThreadIfIdle();
    void ioThreadLoop();
    static void rxMidiTrampoline(const CL_MidiEvent* ev, void* userData);
    static void controlSyncTrampoline(const CL_ControlSyncState* st, void* userData);

    mutable std::mutex ctrlMu_;
    CrossLinkLinkConfig cfg_{};

    ClReceiverHandle* rxHandle_ = nullptr;
    ClSenderHandle* txHandle_ = nullptr;

    mutable std::mutex midiCbMu_;
    MidiRxCallback midiRxCb_;
    ControlSyncCallback controlSyncCb_;
    std::atomic<bool> midiOnlyMode_{false};

    std::atomic<bool> rxRunning_{false};
    std::atomic<bool> txRunning_{false};
    std::atomic<uint32_t> activeRxChannels_{16};
    std::atomic<uint32_t> activeTxChannels_{16};
    std::atomic<uint32_t> rxTargetFrames_{512};
    std::atomic<uint32_t> txChunkFrames_{120};
    std::atomic<uint32_t> dawBlockFrames_{128};
    std::atomic<double> dawSampleRate_{48000.0};

    // Lock-free SPSC bridges (always pre-allocated for 64 channels)
    daw::core::PlanarSpscRingBuffer rxRing_;
    daw::core::PlanarSpscRingBuffer txRing_;

    // Pre-allocated RT ASRC Drift Auto-Sync state (zero heap allocations during readRxAudioRT)
    static constexpr uint32_t kAsrScratchFrames = 4128;
    std::atomic<bool> driftAutoSyncEnabled_{true};
    std::atomic<double> rxDriftRatio_{1.0};
    double rxFracPhase_ = 0.0;
    double rxDriftIntegral_ = 0.0;
    std::array<float, kMaxCrossLinkChannels> rxPrevSample_{};
    std::array<std::vector<float>, kMaxCrossLinkChannels> rxAsrScratch_{};
    std::array<float*, kMaxCrossLinkChannels> rxAsrPtrs_{};

    std::thread ioThread_;
    std::atomic<bool> ioStop_{false};
    std::atomic<bool> ioActive_{false};
};

}  // namespace daw::clink
