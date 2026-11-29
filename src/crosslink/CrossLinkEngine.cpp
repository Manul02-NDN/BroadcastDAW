#include "crosslink/CrossLinkEngine.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>

#if defined(__APPLE__)
#include <pthread.h>
#endif

namespace daw::clink {

CrossLinkEngine::CrossLinkEngine() {
    cl_init();
    prepare(48000.0, 128);
}

CrossLinkEngine::~CrossLinkEngine() {
    stopAll();
    cl_shutdown();
}

std::string CrossLinkEngine::sdkVersion() {
    const char* v = cl_get_version_string();
    return v ? std::string(v) : "unknown";
}

std::string CrossLinkEngine::simdInfo() {
    const char* s = cl_get_cpu_simd_info();
    return s ? std::string(s) : "scalar";
}

bool CrossLinkEngine::checkAbi() {
    return cl_check_abi_compatibility(CL_SDK_VERSION_MAJOR, CL_SDK_VERSION_MINOR) != 0;
}

void CrossLinkEngine::prepare(double dawSampleRate, uint32_t dawBlockFrames) {
    std::lock_guard<std::mutex> lk(ctrlMu_);
    const bool wasRx = rxRunning_.load(std::memory_order_acquire);
    const bool wasTx = txRunning_.load(std::memory_order_acquire);

    // Pause IO thread safely only if resizing rings while stopped; if already prepared with enough
    // capacity, avoid reallocating while active.
    dawSampleRate_.store(dawSampleRate > 0.0 ? dawSampleRate : 48000.0, std::memory_order_relaxed);
    const uint32_t blk = std::clamp<uint32_t>(dawBlockFrames, 32u, 2048u);
    dawBlockFrames_.store(blk, std::memory_order_relaxed);

    // Keep target RX headroom tight (~3 hardware blocks, min 256 frames) so AudioSyncMatrix
    // pulls smoothly at DAW clock rate without adding unnecessary latency.
    const uint32_t target = std::clamp<uint32_t>(blk * 3u, 256u, 4096u);
    rxTargetFrames_.store(target, std::memory_order_relaxed);

    // 2.5 ms chunk @ 48 kHz = 120 frames, @ 96 kHz = 240 frames (matches Opus CELT / CrossLink framing).
    const uint32_t chunk = (dawSampleRate >= 88200.0) ? 240u : 120u;
    txChunkFrames_.store(chunk, std::memory_order_relaxed);

    if (!wasRx && !wasTx && rxRing_.capacity() < 16384u) {
        rxRing_.prepare(kMaxCrossLinkChannels, 16384u);
        txRing_.prepare(kMaxCrossLinkChannels, 16384u);
    }

    if (rxAsrScratch_[0].size() < kAsrScratchFrames) {
        for (uint32_t ch = 0; ch < kMaxCrossLinkChannels; ++ch) {
            rxAsrScratch_[ch].assign(kAsrScratchFrames, 0.0f);
            rxAsrPtrs_[ch] = rxAsrScratch_[ch].data();
        }
    }
    rxFracPhase_ = 0.0;
    rxDriftIntegral_ = 0.0;
    rxPrevSample_.fill(0.0f);
    rxDriftRatio_.store(1.0, std::memory_order_relaxed);
}

CrossLinkLinkConfig CrossLinkEngine::config() const {
    std::lock_guard<std::mutex> lk(ctrlMu_);
    return cfg_;
}

bool CrossLinkEngine::startRx(const CrossLinkLinkConfig& cfg, std::string* outError) {
    stopRx();

    std::lock_guard<std::mutex> lk(ctrlMu_);
    cfg_.nodeName = cfg.nodeName;
    cfg_.bindIp = cfg.bindIp;
    cfg_.rxPort = cfg.rxPort;
    cfg_.discoveryPort = cfg.discoveryPort;
    cfg_.sampleRate = (cfg.sampleRate == 96000) ? 96000 : 48000;
    cfg_.numRxChannels = std::clamp<int32_t>(cfg.numRxChannels, 1, static_cast<int32_t>(kMaxCrossLinkChannels));
    cfg_.latencyMs = std::clamp<uint32_t>(cfg.latencyMs, CL_AUDIO_LATENCY_MIN_MS, CL_AUDIO_LATENCY_MAX_MS);
    cfg_.adaptiveJitter = cfg.adaptiveJitter;
    cfg_.enableDiscovery = cfg.enableDiscovery;

    rxRing_.reset();

    ClReceiverHandle* h = cl_receiver_create();
    if (!h) {
        if (outError) *outError = "Failed to allocate CrossLink receiver handle";
        return false;
    }

    CL_AudioBusConfig bus{};
    cl_audio_bus_config_default(&bus);
    bus.sample_rate = cfg_.sampleRate;
    bus.latency_ms = cfg_.latencyMs;
    bus.num_channels = cfg_.numRxChannels;
    bus.block_frames = txChunkFrames_.load(std::memory_order_relaxed);
    cl_receiver_configure_audio_bus(h, &bus);

    CL_ReceiverConfig rcfg{};
    cl_receiver_config_default(&rcfg);
    std::snprintf(rcfg.bind_ip, sizeof(rcfg.bind_ip), "%s",
                  cfg_.bindIp.empty() ? "0.0.0.0" : cfg_.bindIp.c_str());
    rcfg.bind_port = cfg_.rxPort;
    rcfg.discovery_port = cfg_.discoveryPort;
    rcfg.sample_rate = cfg_.sampleRate;
    rcfg.latency_ms = cfg_.latencyMs;
    rcfg.num_channels = cfg_.numRxChannels;
    rcfg.block_frames = bus.block_frames;
    rcfg.adaptive_jitter = cfg_.adaptiveJitter ? 1 : 0;
    rcfg.enable_discovery = cfg_.enableDiscovery ? 1 : 0;
    std::snprintf(rcfg.device_name, sizeof(rcfg.device_name), "%s",
                  cfg_.nodeName.empty() ? "BroadcastDAW" : cfg_.nodeName.c_str());

    const int rc = cl_receiver_start(h, &rcfg);
    if (rc != CL_OK) {
        if (outError) *outError = std::string("cl_receiver_start failed: ") + cl_error_string(rc);
        cl_receiver_destroy(h);
        return false;
    }

    cl_receiver_set_midi_callback(h, &CrossLinkEngine::rxMidiTrampoline, this);
    cl_receiver_set_control_sync_callback(h, &CrossLinkEngine::controlSyncTrampoline, this);
    if (midiOnlyMode_.load(std::memory_order_relaxed)) {
        cl_receiver_set_midi_only(h, 1);
    }

    rxHandle_ = h;
    activeRxChannels_.store(static_cast<uint32_t>(cfg_.numRxChannels), std::memory_order_release);
    rxRunning_.store(true, std::memory_order_release);
    ensureIoThreadStarted();
    return true;
}

void CrossLinkEngine::stopRx() {
    ClReceiverHandle* dead = nullptr;
    {
        std::lock_guard<std::mutex> lk(ctrlMu_);
        rxRunning_.store(false, std::memory_order_release);
    }
    stopIoThreadIfIdle();
    {
        std::lock_guard<std::mutex> lk(ctrlMu_);
        // If TX is still running, pause IO thread briefly to safely release rxHandle_.
        const bool restartIo = ioActive_.load(std::memory_order_acquire);
        if (restartIo) {
            ioStop_.store(true, std::memory_order_release);
            if (ioThread_.joinable()) ioThread_.join();
            ioActive_.store(false, std::memory_order_release);
        }
        dead = rxHandle_;
        rxHandle_ = nullptr;
        rxRing_.reset();
        if (restartIo && txRunning_.load(std::memory_order_acquire)) {
            ensureIoThreadStarted();
        }
    }
    if (dead) {
        cl_receiver_set_midi_callback(dead, nullptr, nullptr);
        cl_receiver_set_control_sync_callback(dead, nullptr, nullptr);
        cl_receiver_stop(dead);
        cl_receiver_destroy(dead);
    }
}

bool CrossLinkEngine::startTx(const CrossLinkLinkConfig& cfg, std::string* outError) {
    stopTx();

    std::lock_guard<std::mutex> lk(ctrlMu_);
    cfg_.destIp = cfg.destIp.empty() ? "127.0.0.1" : cfg.destIp;
    cfg_.txDestPort = cfg.txDestPort ? cfg.txDestPort : 5004;
    cfg_.bindIp = cfg.bindIp;
    cfg_.secondaryBindIp = cfg.secondaryBindIp;
    cfg_.sampleRate = (cfg.sampleRate == 96000) ? 96000 : 48000;
    cfg_.numTxChannels = std::clamp<int32_t>(cfg.numTxChannels, 1, static_cast<int32_t>(kMaxCrossLinkChannels));
    cfg_.latencyMs = std::clamp<uint32_t>(cfg.latencyMs, CL_AUDIO_LATENCY_MIN_MS, CL_AUDIO_LATENCY_MAX_MS);
    cfg_.audioCodec = std::clamp<int32_t>(cfg.audioCodec, 0, 8);
    cfg_.audioBitrateKbps = cfg.audioBitrateKbps;
    cfg_.wifiRedundancy = cfg.wifiRedundancy;
    cfg_.wifiStaggerUs = cfg.wifiStaggerUs ? cfg.wifiStaggerUs : 1500u;

    txRing_.reset();

    ClSenderHandle* h = cl_sender_create();
    if (!h) {
        if (outError) *outError = "Failed to allocate CrossLink sender handle";
        return false;
    }

    CL_AudioBusConfig bus{};
    cl_audio_bus_config_default(&bus);
    bus.sample_rate = cfg_.sampleRate;
    bus.latency_ms = cfg_.latencyMs;
    bus.num_channels = cfg_.numTxChannels;
    cl_sender_configure_audio_bus(h, &bus);

    CL_SenderConfig scfg{};
    cl_sender_config_default(&scfg);
    std::snprintf(scfg.dest_ip, sizeof(scfg.dest_ip), "%s", cfg_.destIp.c_str());
    scfg.dest_port = cfg_.txDestPort;
    scfg.bind_port = 0;
    if (!cfg_.bindIp.empty() && cfg_.bindIp != "0.0.0.0") {
        std::snprintf(scfg.bind_ip, sizeof(scfg.bind_ip), "%s", cfg_.bindIp.c_str());
    }
    if (!cfg_.secondaryBindIp.empty()) {
        std::snprintf(scfg.secondary_bind_ip, sizeof(scfg.secondary_bind_ip), "%s",
                      cfg_.secondaryBindIp.c_str());
    }
    scfg.sample_rate = cfg_.sampleRate;
    scfg.latency_ms = cfg_.latencyMs;
    scfg.audio_codec = cfg_.audioCodec;
    scfg.audio_bitrate_kbps = cfg_.audioBitrateKbps;

    const int rc = cl_sender_start(h, &scfg);
    if (rc != CL_OK) {
        if (outError) *outError = std::string("cl_sender_start failed: ") + cl_error_string(rc);
        cl_sender_destroy(h);
        return false;
    }

    if (cfg_.wifiRedundancy) {
        cl_sender_set_wifi_redundancy(h, 1, cfg_.wifiStaggerUs);
    }
    if (midiOnlyMode_.load(std::memory_order_relaxed)) {
        cl_sender_set_midi_only(h, 1);
    }
    cl_sender_set_control_sync_callback(h, &CrossLinkEngine::controlSyncTrampoline, this);

    txHandle_ = h;
    activeTxChannels_.store(static_cast<uint32_t>(cfg_.numTxChannels), std::memory_order_release);
    txRunning_.store(true, std::memory_order_release);
    ensureIoThreadStarted();
    return true;
}

void CrossLinkEngine::stopTx() {
    ClSenderHandle* dead = nullptr;
    {
        std::lock_guard<std::mutex> lk(ctrlMu_);
        txRunning_.store(false, std::memory_order_release);
    }
    stopIoThreadIfIdle();
    {
        std::lock_guard<std::mutex> lk(ctrlMu_);
        const bool restartIo = ioActive_.load(std::memory_order_acquire);
        if (restartIo) {
            ioStop_.store(true, std::memory_order_release);
            if (ioThread_.joinable()) ioThread_.join();
            ioActive_.store(false, std::memory_order_release);
        }
        dead = txHandle_;
        txHandle_ = nullptr;
        txRing_.reset();
        if (restartIo && rxRunning_.load(std::memory_order_acquire)) {
            ensureIoThreadStarted();
        }
    }
    if (dead) {
        cl_sender_stop(dead);
        cl_sender_destroy(dead);
    }
}

void CrossLinkEngine::stopAll() {
    ClReceiverHandle* deadRx = nullptr;
    ClSenderHandle* deadTx = nullptr;
    {
        std::lock_guard<std::mutex> lk(ctrlMu_);
        rxRunning_.store(false, std::memory_order_release);
        txRunning_.store(false, std::memory_order_release);
        ioStop_.store(true, std::memory_order_release);
        if (ioThread_.joinable()) ioThread_.join();
        ioActive_.store(false, std::memory_order_release);
        deadRx = rxHandle_;
        deadTx = txHandle_;
        rxHandle_ = nullptr;
        txHandle_ = nullptr;
        rxRing_.reset();
        txRing_.reset();
    }
    if (deadRx) {
        cl_receiver_set_midi_callback(deadRx, nullptr, nullptr);
        cl_receiver_set_control_sync_callback(deadRx, nullptr, nullptr);
        cl_receiver_stop(deadRx);
        cl_receiver_destroy(deadRx);
    }
    if (deadTx) {
        cl_sender_set_control_sync_callback(deadTx, nullptr, nullptr);
        cl_sender_stop(deadTx);
        cl_sender_destroy(deadTx);
    }
}

bool CrossLinkEngine::setLatencyMs(uint32_t latencyMs) {
    std::lock_guard<std::mutex> lk(ctrlMu_);
    latencyMs = std::clamp<uint32_t>(latencyMs, CL_AUDIO_LATENCY_MIN_MS, CL_AUDIO_LATENCY_MAX_MS);
    cfg_.latencyMs = latencyMs;
    bool ok = true;
    if (rxHandle_) ok = (cl_receiver_set_audio_latency_ms(rxHandle_, latencyMs) == CL_OK) && ok;
    if (txHandle_) ok = (cl_sender_set_audio_latency_ms(txHandle_, latencyMs) == CL_OK) && ok;
    return ok;
}

bool CrossLinkEngine::setAdaptiveJitter(bool enabled) {
    std::lock_guard<std::mutex> lk(ctrlMu_);
    cfg_.adaptiveJitter = enabled;
    if (rxHandle_) {
        return cl_receiver_set_adaptive_jitter(rxHandle_, enabled ? 1 : 0) == CL_OK;
    }
    return true;
}

bool CrossLinkEngine::setAudioCodec(int32_t codecProfile) {
    std::lock_guard<std::mutex> lk(ctrlMu_);
    cfg_.audioCodec = std::clamp<int32_t>(codecProfile, 0, 8);
    cfg_.audioBitrateKbps = 0;
    if (txHandle_) {
        return cl_sender_set_audio_codec(txHandle_, cfg_.audioCodec) == CL_OK;
    }
    return true;
}

bool CrossLinkEngine::setAudioBitrateKbps(int32_t kbpsPerCh) {
    std::lock_guard<std::mutex> lk(ctrlMu_);
    cfg_.audioBitrateKbps = kbpsPerCh;
    if (txHandle_) {
        return cl_sender_set_audio_bitrate(txHandle_, kbpsPerCh) == CL_OK;
    }
    return true;
}

bool CrossLinkEngine::setWifiRedundancy(bool enabled, uint32_t staggerUs) {
    std::lock_guard<std::mutex> lk(ctrlMu_);
    cfg_.wifiRedundancy = enabled;
    cfg_.wifiStaggerUs = staggerUs ? staggerUs : 1500u;
    if (txHandle_) {
        return cl_sender_set_wifi_redundancy(txHandle_, enabled ? 1 : 0, cfg_.wifiStaggerUs) == CL_OK;
    }
    return true;
}

bool CrossLinkEngine::setNetworkInterfaces(const std::string& primaryIp, const std::string& secondaryIp) {
    std::lock_guard<std::mutex> lk(ctrlMu_);
    cfg_.bindIp = primaryIp;
    cfg_.secondaryBindIp = secondaryIp;
    if (txHandle_) {
        return cl_sender_set_network_interfaces(txHandle_, primaryIp.c_str(), secondaryIp.c_str()) == CL_OK;
    }
    return true;
}

void CrossLinkEngine::setMidiRxCallback(MidiRxCallback cb) {
    std::lock_guard<std::mutex> lk(midiCbMu_);
    midiRxCb_ = std::move(cb);
}

void CrossLinkEngine::rxMidiTrampoline(const CL_MidiEvent* ev, void* userData) {
    if (!ev || !userData) return;
    auto* self = static_cast<CrossLinkEngine*>(userData);
    MidiRxCallback cb;
    {
        std::lock_guard<std::mutex> lk(self->midiCbMu_);
        cb = self->midiRxCb_;
    }
    if (cb) cb(*ev);
}

bool CrossLinkEngine::sendMidi(uint8_t status, uint8_t data1, uint8_t data2, uint8_t port, uint64_t mediaTsUs) {
    std::lock_guard<std::mutex> lk(ctrlMu_);
    if (!txHandle_ || !txRunning_.load(std::memory_order_acquire)) return false;
    return cl_sender_push_midi(txHandle_, status, data1, data2, port, mediaTsUs) == CL_OK;
}

bool CrossLinkEngine::setMidiOnlyMode(bool enabled) {
    midiOnlyMode_.store(enabled, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lk(ctrlMu_);
    bool ok = true;
    if (rxHandle_) ok = (cl_receiver_set_midi_only(rxHandle_, enabled ? 1 : 0) == CL_OK) && ok;
    if (txHandle_) ok = (cl_sender_set_midi_only(txHandle_, enabled ? 1 : 0) == CL_OK) && ok;
    return ok;
}

void CrossLinkEngine::setControlSyncCallback(ControlSyncCallback cb) {
    std::lock_guard<std::mutex> lk(midiCbMu_);
    controlSyncCb_ = std::move(cb);
}

void CrossLinkEngine::controlSyncTrampoline(const CL_ControlSyncState* st, void* userData) {
    if (!st || !userData) return;
    auto* self = static_cast<CrossLinkEngine*>(userData);
    ControlSyncCallback cb;
    {
        std::lock_guard<std::mutex> lk(self->midiCbMu_);
        cb = self->controlSyncCb_;
    }
    if (cb) cb(*st);
}

bool CrossLinkEngine::sendControlSync(const CL_ControlSyncState& state) {
    std::lock_guard<std::mutex> lk(ctrlMu_);
    bool sent = false;
    if (txHandle_ && txRunning_.load(std::memory_order_acquire)) {
        sent = (cl_sender_send_control_sync(txHandle_, &state) == CL_OK) || sent;
    }
    if (rxHandle_ && rxRunning_.load(std::memory_order_acquire)) {
        sent = (cl_receiver_send_control_sync(rxHandle_, &state) == CL_OK) || sent;
    }
    return sent;
}

void CrossLinkEngine::readRingWithDriftSyncRT(daw::core::PlanarSpscRingBuffer& ring,
                                              float* const* dstPlanes,
                                              uint32_t numChannels,
                                              uint32_t numFrames,
                                              uint32_t targetFillFrames) noexcept {
    if (!dstPlanes || numChannels == 0 || numFrames == 0) return;

    const uint32_t target = std::max<uint32_t>(128u, targetFillFrames);
    const uint32_t maxKeep = target * 4u;
    ring.trimToMaxFill(maxKeep);

    const uint32_t avail = ring.availableToRead();
    const uint32_t activeCh = std::min(numChannels, kMaxCrossLinkChannels);

    // If Drift Auto-Sync is disabled or ring is still warming up / starved, do direct copy.
    if (!driftAutoSyncEnabled_.load(std::memory_order_relaxed) || avail < numFrames + 4u) {
        rxDriftRatio_.store(1.0, std::memory_order_relaxed);
        ring.readPlanar(dstPlanes, numChannels, numFrames);
        if (avail >= numFrames) {
            for (uint32_t ch = 0; ch < activeCh; ++ch) {
                if (dstPlanes[ch]) rxPrevSample_[ch] = dstPlanes[ch][numFrames - 1];
            }
        }
        return;
    }

    // Smooth PI controller driving fractional read speed ratio in [0.998, 1.002] (+/- 2000 ppm)
    const double err = static_cast<double>(avail) - static_cast<double>(target);
    rxDriftIntegral_ = std::clamp(rxDriftIntegral_ + err * 2.0e-7, -0.0018, 0.0018);
    const double ratio = std::clamp(1.0 + err * 3.0e-6 + rxDriftIntegral_, 0.998, 1.002);
    rxDriftRatio_.store(ratio, std::memory_order_relaxed);

    // Bit-exact fast path when perfectly locked
    if (std::abs(ratio - 1.0) < 1e-7 && rxFracPhase_ < 1e-7) {
        ring.readPlanar(dstPlanes, numChannels, numFrames);
        for (uint32_t ch = 0; ch < activeCh; ++ch) {
            if (dstPlanes[ch]) rxPrevSample_[ch] = dstPlanes[ch][numFrames - 1];
        }
        return;
    }

    const double totalAdvance = rxFracPhase_ + static_cast<double>(numFrames) * ratio;
    const uint32_t rawConsume = static_cast<uint32_t>(std::floor(totalAdvance));
    const uint32_t consume = std::min({rawConsume, avail, kAsrScratchFrames});
    if (consume == 0) {
        ring.readPlanar(dstPlanes, numChannels, numFrames);
        return;
    }

    ring.readPlanar(rxAsrPtrs_.data(), activeCh, consume);

    for (uint32_t ch = 0; ch < activeCh; ++ch) {
        float* dst = dstPlanes[ch];
        if (!dst) continue;
        const float* src = rxAsrPtrs_[ch];
        const float prev0 = rxPrevSample_[ch];

        double pos = rxFracPhase_;
        for (uint32_t i = 0; i < numFrames; ++i) {
            const int idx = static_cast<int>(std::floor(pos));
            const float frac = static_cast<float>(pos - static_cast<double>(idx));
            const float s0 = (idx <= 0) ? prev0 : src[std::min<uint32_t>(static_cast<uint32_t>(idx - 1), consume - 1)];
            const float s1 = src[std::min<uint32_t>(static_cast<uint32_t>(std::max(0, idx)), consume - 1)];
            dst[i] = s0 + frac * (s1 - s0);
            pos += ratio;
        }
        rxPrevSample_[ch] = src[consume - 1];
    }

    for (uint32_t ch = activeCh; ch < numChannels; ++ch) {
        if (dstPlanes[ch]) std::memset(dstPlanes[ch], 0, numFrames * sizeof(float));
    }

    rxFracPhase_ = std::max(0.0, totalAdvance - static_cast<double>(consume));
    if (rxFracPhase_ >= 1.0) rxFracPhase_ = std::fmod(rxFracPhase_, 1.0);
}

void CrossLinkEngine::readRxAudioRT(float* const* dstPlanes, uint32_t numChannels, uint32_t numFrames) noexcept {
    if (!dstPlanes || numChannels == 0 || numFrames == 0) return;

    if (!rxRunning_.load(std::memory_order_acquire)) {
        for (uint32_t ch = 0; ch < numChannels; ++ch) {
            if (dstPlanes[ch]) std::memset(dstPlanes[ch], 0, numFrames * sizeof(float));
        }
        return;
    }

    readRingWithDriftSyncRT(rxRing_, dstPlanes, numChannels, numFrames,
                            rxTargetFrames_.load(std::memory_order_relaxed));
}

void CrossLinkEngine::writeTxAudioRT(const float* const* srcPlanes, uint32_t numChannels, uint32_t numFrames) noexcept {
    if (!txRunning_.load(std::memory_order_acquire) || !srcPlanes || numChannels == 0 || numFrames == 0) {
        return;
    }
    const uint32_t txCh = std::min(numChannels, activeTxChannels_.load(std::memory_order_relaxed));
    txRing_.writePlanar(srcPlanes, txCh, numFrames);
}

void CrossLinkEngine::ensureIoThreadStarted() {
    if (ioActive_.load(std::memory_order_acquire)) return;
    ioStop_.store(false, std::memory_order_release);
    ioActive_.store(true, std::memory_order_release);
    ioThread_ = std::thread([this]() { ioThreadLoop(); });
}

void CrossLinkEngine::stopIoThreadIfIdle() {
    std::lock_guard<std::mutex> lk(ctrlMu_);
    if (!rxRunning_.load(std::memory_order_acquire) && !txRunning_.load(std::memory_order_acquire)) {
        ioStop_.store(true, std::memory_order_release);
        if (ioThread_.joinable()) ioThread_.join();
        ioActive_.store(false, std::memory_order_release);
    }
}

void CrossLinkEngine::ioThreadLoop() {
#if defined(__APPLE__)
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif

    constexpr uint32_t kMaxChunk = 512;
    // Contiguous planar buffer for cl_receiver_pop_audio_multichannel (out + c * frames)
    std::vector<float> rxContiguous(kMaxCrossLinkChannels * kMaxChunk, 0.0f);
    std::array<const float*, kMaxCrossLinkChannels> rxPtrs{};

    // Planar buffers + pointer array for cl_sender_push_audio_multichannel (const void* const* planes)
    std::vector<float> txContiguous(kMaxCrossLinkChannels * kMaxChunk, 0.0f);
    std::array<float*, kMaxCrossLinkChannels> txMutPtrs{};
    std::array<const float*, kMaxCrossLinkChannels> txConstPtrs{};

    while (!ioStop_.load(std::memory_order_acquire)) {
        bool didWork = false;
        const uint32_t chunk = std::clamp<uint32_t>(txChunkFrames_.load(std::memory_order_relaxed), 64u, kMaxChunk);

        // 1) Pump RX: pull from CrossLink AudioSyncMatrix up to target headroom in rxRing_.
        // Pulling on demand matches DAW device sample rate so CrossLink's Hermite micro-resampler tracks drift.
        if (rxRunning_.load(std::memory_order_acquire) && rxHandle_) {
            const uint32_t rxCh = std::clamp<uint32_t>(activeRxChannels_.load(std::memory_order_relaxed), 1u, kMaxCrossLinkChannels);
            const uint32_t target = rxTargetFrames_.load(std::memory_order_relaxed);
            uint32_t fill = rxRing_.availableToRead();

            int burstGuard = 0;
            while (fill + chunk <= target && burstGuard < 4 && rxRunning_.load(std::memory_order_acquire)) {
                const int got = cl_receiver_pop_audio_multichannel(
                    rxHandle_, rxContiguous.data(), static_cast<uint16_t>(rxCh), chunk, CL_AUDIO_LAYOUT_PLANAR);
                if (got > 0) {
                    const uint32_t frames = static_cast<uint32_t>(got);
                    for (uint32_t c = 0; c < rxCh; ++c) {
                        rxPtrs[c] = rxContiguous.data() + static_cast<size_t>(c) * frames;
                    }
                    rxRing_.writePlanar(rxPtrs.data(), rxCh, frames);
                    fill = rxRing_.availableToRead();
                    didWork = true;
                } else {
                    break;
                }
                ++burstGuard;
            }
        }

        // 2) Pump TX: drain txRing_ in steady chunks and push planar directly into CrossLink Sender.
        if (txRunning_.load(std::memory_order_acquire) && txHandle_) {
            const uint32_t txCh = std::clamp<uint32_t>(activeTxChannels_.load(std::memory_order_relaxed), 1u, kMaxCrossLinkChannels);
            int burstGuard = 0;
            while (txRing_.availableToRead() >= chunk && burstGuard < 8 && txRunning_.load(std::memory_order_acquire)) {
                for (uint32_t c = 0; c < txCh; ++c) {
                    txMutPtrs[c] = txContiguous.data() + static_cast<size_t>(c) * chunk;
                    txConstPtrs[c] = txMutPtrs[c];
                }
                const uint32_t readFrames = txRing_.readPlanar(txMutPtrs.data(), txCh, chunk);
                if (readFrames == chunk) {
                    cl_sender_push_audio_multichannel(
                        txHandle_,
                        static_cast<const void*>(txConstPtrs.data()),
                        static_cast<uint16_t>(txCh),
                        chunk,
                        CL_AUDIO_FORMAT_F32,
                        CL_AUDIO_LAYOUT_PLANAR,
                        CL_MEDIA_TS_AUTO);
                    didWork = true;
                } else {
                    break;
                }
                ++burstGuard;
            }
        }

        if (!didWork) {
            std::this_thread::sleep_for(std::chrono::microseconds(600));
        }
    }
}

CrossLinkLinkStats CrossLinkEngine::stats() const {
    CrossLinkLinkStats out{};
    std::lock_guard<std::mutex> lk(ctrlMu_);

    out.rxRunning = rxRunning_.load(std::memory_order_acquire);
    out.txRunning = txRunning_.load(std::memory_order_acquire);
    out.rxRingFillFrames = rxRing_.availableToRead();
    out.txRingFillFrames = txRing_.availableToRead();
    out.rxBridgeUnderruns = rxRing_.underruns();
    out.rxBridgeOverruns = rxRing_.overruns();
    out.txBridgeUnderruns = txRing_.underruns();
    out.txBridgeOverruns = txRing_.overruns();
    out.driftAutoSyncEnabled = driftAutoSyncEnabled_.load(std::memory_order_relaxed);
    out.driftSyncRatio = rxDriftRatio_.load(std::memory_order_relaxed);
    out.driftSyncPpm = (out.driftSyncRatio - 1.0) * 1.0e6;

    if (rxHandle_) {
        out.rxBoundPort = cl_receiver_get_local_port(rxHandle_);
        CL_StreamStats rs{};
        if (cl_receiver_get_stream_stats(rxHandle_, &rs) == CL_OK) {
            out.clockSynced = (rs.clock_synced != 0);
            out.rttUs = rs.rtt_us;
            out.clockSkewPpm = rs.clock_skew_ppm;
            out.effectiveLatencyMs = rs.effective_latency_ms;
            out.effectiveTargetMs = rs.effective_target_ms;
            out.adaptiveJitter = (rs.adaptive_jitter != 0);
            out.rxKbps = rs.audio_kbps;
            out.rxPackets = rs.audio_packets;
        }
        const uint16_t nCh = static_cast<uint16_t>(std::clamp(cfg_.numRxChannels, 1, 64));
        for (uint16_t c = 0; c < nCh; ++c) {
            CL_AudioChannelStats cs{};
            if (cl_receiver_get_channel_stats(rxHandle_, c, &cs) == CL_OK) {
                out.rxLostPackets += cs.packets_lost;
                out.rxFecRecovered += cs.fec_recovered;
                out.rxNackRecovered += cs.nack_recovered;
            }
        }
        cl_receiver_get_stream_epoch_info(rxHandle_, &out.streamEpochResets, &out.activeMidiNotes, &out.midiRxEvents);
        cl_receiver_get_midi_dejitter_stats(rxHandle_, &out.midiDejitter);
    }

    if (txHandle_) {
        out.txBoundPort = cl_sender_get_local_port(txHandle_);
        CL_StreamStats ts{};
        if (cl_sender_get_stream_stats(txHandle_, &ts) == CL_OK) {
            out.txKbps = ts.audio_kbps;
            out.txPackets = ts.audio_packets;
            out.txFecPackets = ts.fec_packets;
            out.txRetransmits = ts.retransmits;
            out.midiTxEvents = ts.midi_events;
        }
        cl_sender_get_failover_stats(txHandle_, &out.failoverPackets, &out.secondaryBytes);
    }
    out.midiOnlyMode = midiOnlyMode_.load(std::memory_order_relaxed);

    return out;
}

CL_AudioChannelStats CrossLinkEngine::channelStats(uint16_t channelIndex) const {
    CL_AudioChannelStats cs{};
    cs.level_dbfs = -120.0f;
    std::lock_guard<std::mutex> lk(ctrlMu_);
    if (rxHandle_ && channelIndex < kMaxCrossLinkChannels) {
        cl_receiver_get_channel_stats(rxHandle_, channelIndex, &cs);
    }
    return cs;
}

std::vector<CrossLinkDiscoveredNode> CrossLinkEngine::discoverNodes(int timeoutMs, uint16_t discoveryPort) {
    CL_AudioNode raw[64]{};
    const int n = cl_discovery_scan_audio_nodes(timeoutMs, discoveryPort, raw, 64);
    std::vector<CrossLinkDiscoveredNode> out;
    if (n <= 0) return out;

    out.reserve(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        CrossLinkDiscoveredNode node;
        node.ip = raw[i].ip;
        node.name = raw[i].name;
        node.hostname = raw[i].hostname;
        node.audioDriver = raw[i].audio_driver;
        node.os = raw[i].os;
        node.rxPort = raw[i].rx_port;
        node.txPort = raw[i].tx_port;
        node.channels = raw[i].channels;
        node.duplex = (raw[i].duplex != 0);
        node.driverConnected = (raw[i].driver_connected != 0);
        node.rttMs = raw[i].rtt_ms;
        out.push_back(std::move(node));
    }
    return out;
}

std::vector<CrossLinkNetInterface> CrossLinkEngine::listNetworkInterfaces(bool includeDisconnected) {
    ClNetInterfaceInfo raw[64]{};
    const int total = cl_net_list_interfaces_ex(raw, 64, includeDisconnected ? 1 : 0, 0);
    const int n = std::clamp(total, 0, 64);
    std::vector<CrossLinkNetInterface> out;
    out.reserve(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        CrossLinkNetInterface info;
        info.id = raw[i].id;
        info.systemName = raw[i].system_name;
        info.friendlyName = raw[i].friendly_name;
        info.ipv4Address = raw[i].ipv4_address;
        info.subnetMask = raw[i].subnet_mask;
        info.macAddress = raw[i].mac_address;
        info.type = raw[i].type;
        info.isUp = (raw[i].is_up != 0);
        info.linkSpeedMbps = raw[i].link_speed_mbps;
        out.push_back(std::move(info));
    }
    return out;
}

}  // namespace daw::clink
