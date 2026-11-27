#include "crosslink/CrossLinkMonitorServer.h"

#include <algorithm>
#include <array>
#include <chrono>

#if defined(__APPLE__)
#include <pthread.h>
#endif

namespace daw::clink {

CrossLinkMonitorServer::CrossLinkMonitorServer() {
    ring_.prepare(kMaxMonitorChannels, 8192);
}

CrossLinkMonitorServer::~CrossLinkMonitorServer() {
    stop();
}

bool CrossLinkMonitorServer::start(const MonitorServerConfig& cfg, std::string* outError) {
    stop();

    std::lock_guard<std::mutex> lk(ctrlMu_);
    cfg_ = cfg;
    cfg_.sampleRate = (cfg.sampleRate == 96000) ? 96000 : 48000;
    cfg_.numChannels = std::clamp<uint32_t>(cfg.numChannels, 2u, kMaxMonitorChannels);
    ring_.reset();

    ClMonitorServerHandle* srv = cl_monitor_server_create(cfg_.sampleRate);
    if (!srv) {
        if (outError) *outError = "Failed to create CrossLink monitor server handle";
        return false;
    }

    cl_monitor_server_set_wifi_redundancy(srv, cfg_.wifiRedundancy ? 1 : 0, cfg_.wifiStaggerUs);
    cl_monitor_server_set_multichannel_flow(srv, cfg_.multichannelFlow ? 1 : 0, cfg_.flowChannels);

    const int rc = cl_monitor_server_start(srv, cfg_.bindPort);
    if (rc != CL_OK) {
        if (outError) *outError = std::string("cl_monitor_server_start failed: ") + cl_error_string(rc);
        cl_monitor_server_destroy(srv);
        return false;
    }

    srvHandle_ = srv;
    activeChannels_.store(cfg_.numChannels, std::memory_order_release);
    pumpStop_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);
    pumpThread_ = std::thread([this]() { pumpLoop(); });
    return true;
}

void CrossLinkMonitorServer::stop() {
    ClMonitorServerHandle* dead = nullptr;
    {
        std::lock_guard<std::mutex> lk(ctrlMu_);
        running_.store(false, std::memory_order_release);
        pumpStop_.store(true, std::memory_order_release);
        if (pumpThread_.joinable()) pumpThread_.join();
        dead = srvHandle_;
        srvHandle_ = nullptr;
        ring_.reset();
    }
    if (dead) {
        cl_monitor_server_stop(dead);
        cl_monitor_server_destroy(dead);
    }
}

uint16_t CrossLinkMonitorServer::boundPort() const {
    std::lock_guard<std::mutex> lk(ctrlMu_);
    return srvHandle_ ? cl_monitor_server_port(srvHandle_) : 0;
}

MonitorServerConfig CrossLinkMonitorServer::config() const {
    std::lock_guard<std::mutex> lk(ctrlMu_);
    return cfg_;
}

void CrossLinkMonitorServer::setChannelName(int ch, const std::string& name) {
    std::lock_guard<std::mutex> lk(ctrlMu_);
    if (srvHandle_ && ch >= 0 && ch < static_cast<int>(kMaxMonitorChannels)) {
        cl_monitor_server_set_channel_name(srvHandle_, ch, name.c_str());
    }
}

void CrossLinkMonitorServer::setClientMute(int slot, bool muted) {
    std::lock_guard<std::mutex> lk(ctrlMu_);
    if (srvHandle_ && slot >= 0 && slot < 8) {
        cl_monitor_server_set_client_mute(srvHandle_, slot, muted ? 1 : 0);
    }
}

void CrossLinkMonitorServer::setWifiRedundancy(bool enabled, uint32_t staggerUs) {
    std::lock_guard<std::mutex> lk(ctrlMu_);
    cfg_.wifiRedundancy = enabled;
    cfg_.wifiStaggerUs = staggerUs ? staggerUs : 1500u;
    if (srvHandle_) {
        cl_monitor_server_set_wifi_redundancy(srvHandle_, enabled ? 1 : 0, cfg_.wifiStaggerUs);
    }
}

void CrossLinkMonitorServer::setMultichannelFlow(bool enabled, uint8_t flowChannels) {
    std::lock_guard<std::mutex> lk(ctrlMu_);
    cfg_.multichannelFlow = enabled;
    cfg_.flowChannels = flowChannels;
    if (srvHandle_) {
        cl_monitor_server_set_multichannel_flow(srvHandle_, enabled ? 1 : 0, flowChannels);
    }
}

std::vector<MonitorClientSnapshot> CrossLinkMonitorServer::connectedClients() const {
    std::lock_guard<std::mutex> lk(ctrlMu_);
    std::vector<MonitorClientSnapshot> out;
    if (!srvHandle_) return out;

    CL_MonitorClientInfo raw[8]{};
    const int n = cl_monitor_server_get_clients(srvHandle_, raw, 8);
    for (int i = 0; i < n; ++i) {
        MonitorClientSnapshot s;
        s.slot = raw[i].slot;
        s.clientId = raw[i].client_id;
        s.name = raw[i].name;
        s.address = raw[i].address;
        s.bitrateKbps = raw[i].bitrate_kbps;
        s.latencyMs = raw[i].latency_ms;
        s.muted = (raw[i].muted != 0);
        s.connected = (raw[i].connected != 0);
        s.packetsTx = raw[i].packets_tx;
        out.push_back(std::move(s));
    }
    return out;
}

void CrossLinkMonitorServer::pushMixerAudioRT(const float* const* planarChannels,
                                              uint32_t numChannels,
                                              uint32_t numFrames) noexcept {
    if (!running_.load(std::memory_order_acquire) || !planarChannels || numChannels == 0 || numFrames == 0) {
        return;
    }
    const uint32_t ch = std::min(numChannels, activeChannels_.load(std::memory_order_relaxed));
    ring_.writePlanar(planarChannels, ch, numFrames);
}

void CrossLinkMonitorServer::pumpLoop() {
#if defined(__APPLE__)
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
    constexpr uint32_t kChunk = 120;  // 2.5 ms @ 48 kHz
    std::vector<float> flat(kMaxMonitorChannels * kChunk, 0.0f);
    std::array<float*, kMaxMonitorChannels> mutPtrs{};
    std::array<const float*, kMaxMonitorChannels> constPtrs{};

    while (!pumpStop_.load(std::memory_order_acquire)) {
        const uint32_t ch = std::clamp<uint32_t>(activeChannels_.load(std::memory_order_relaxed), 2u, kMaxMonitorChannels);
        bool didWork = false;
        int burst = 0;

        while (ring_.availableToRead() >= kChunk && burst < 8 && !pumpStop_.load(std::memory_order_acquire)) {
            for (uint32_t c = 0; c < ch; ++c) {
                mutPtrs[c] = flat.data() + static_cast<size_t>(c) * kChunk;
                constPtrs[c] = mutPtrs[c];
            }
            const uint32_t got = ring_.readPlanar(mutPtrs.data(), ch, kChunk);
            if (got == kChunk && srvHandle_) {
                cl_monitor_server_push_audio_planar(srvHandle_, constPtrs.data(), static_cast<int>(ch), kChunk);
                didWork = true;
            }
            ++burst;
        }

        if (!didWork) {
            std::this_thread::sleep_for(std::chrono::microseconds(1000));
        }
    }
}

}  // namespace daw::clink
