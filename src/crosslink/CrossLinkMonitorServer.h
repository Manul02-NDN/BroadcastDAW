#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <crosslink/crosslink_sdk.h>

#include "core/PlanarSpscRingBuffer.h"

namespace daw::clink {

struct MonitorServerConfig {
    uint16_t bindPort = 5020;
    uint32_t sampleRate = 48000;
    uint32_t numChannels = 16;  // Up to 64 mixer channels exposed to smartphone IEM clients
    bool wifiRedundancy = false;
    uint32_t wifiStaggerUs = 1500;
    bool multichannelFlow = true;
    uint8_t flowChannels = 2;
};

struct MonitorClientSnapshot {
    int slot = -1;
    uint32_t clientId = 0;
    std::string name;
    std::string address;
    uint16_t bitrateKbps = 256;
    uint16_t latencyMs = 20;
    bool muted = false;
    bool connected = false;
    uint64_t packetsTx = 0;
};

// RT-Safe Native CrossLink Personal Monitor Bus Server Bridge (up to 8 smartphone IEM clients).
// Isolates cl_monitor_server_push_audio_planar() (which locks an internal mutex + encodes Opus/UDP)
// behind a lock-free PlanarSpscRingBuffer + dedicated pump thread.
class CrossLinkMonitorServer {
public:
    CrossLinkMonitorServer();
    ~CrossLinkMonitorServer();

    CrossLinkMonitorServer(const CrossLinkMonitorServer&) = delete;
    CrossLinkMonitorServer& operator=(const CrossLinkMonitorServer&) = delete;

    bool start(const MonitorServerConfig& cfg, std::string* outError = nullptr);
    void stop();
    bool isRunning() const noexcept { return running_.load(std::memory_order_acquire); }
    uint16_t boundPort() const;
    MonitorServerConfig config() const;

    void setChannelName(int ch, const std::string& name);
    void setClientMute(int slot, bool muted);
    void setWifiRedundancy(bool enabled, uint32_t staggerUs = 1500);
    void setMultichannelFlow(bool enabled, uint8_t flowChannels = 2);
    std::vector<MonitorClientSnapshot> connectedClients() const;

    // ---- Real-Time Audio Thread Interface (100% Lock-Free & Allocation-Free) ----
    void pushMixerAudioRT(const float* const* planarChannels, uint32_t numChannels, uint32_t numFrames) noexcept;

    uint64_t bridgeOverruns() const noexcept { return ring_.overruns(); }

private:
    void pumpLoop();

    static constexpr uint32_t kMaxMonitorChannels = CL_AUDIO_MAX_CHANNELS;

    mutable std::mutex ctrlMu_;
    MonitorServerConfig cfg_{};
    ClMonitorServerHandle* srvHandle_ = nullptr;
    std::atomic<bool> running_{false};
    std::atomic<uint32_t> activeChannels_{16};

    daw::core::PlanarSpscRingBuffer ring_;
    std::thread pumpThread_;
    std::atomic<bool> pumpStop_{false};
};

}  // namespace daw::clink
