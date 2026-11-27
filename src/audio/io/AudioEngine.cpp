#include "audio/io/AudioEngine.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#if defined(__APPLE__)
#include <pthread.h>
#endif

#include "core/RtAudioSafety.h"

namespace daw::audio {

AudioEngine::AudioEngine()
    : midi_(mixer_, recorder_, crossLink_) {
    for (int i = 0; i < kMaxMixerInputs; ++i) {
        recorder_.setTrackName(daw::recorder::kRecTrackInputBase + i, mixer_.inputName(i));
    }
    for (int g = 0; g < kNumSubgroups; ++g) {
        recorder_.setTrackName(daw::recorder::kRecTrackSubgroupBase + g, mixer_.subgroupName(g));
    }
    for (int a = 0; a < kNumAuxBuses; ++a) {
        recorder_.setTrackName(daw::recorder::kRecTrackAuxBase + a, mixer_.auxName(a));
    }
    recorder_.setTrackName(daw::recorder::kRecTrackMasterIndex, "Master_PGM");
    mixer_.setRecorder(&recorder_);
    mixer_.setMidiEngine(&midi_);
    mixer_.setMonitorServer(&monitorServer_);
    midi_.initialize(true);
    prepareScratchBuffers(48000.0, 2048);
}

AudioEngine::~AudioEngine() {
    shutdown();
}

void AudioEngine::prepareScratchBuffers(double sampleRate, int blockSize) {
    scratchMaxFrames_ = std::max(2048, blockSize * 2);
    for (int ch = 0; ch < kMaxCrossLinkIoChannels; ++ch) {
        clRxScratch_[static_cast<size_t>(ch)].assign(static_cast<size_t>(scratchMaxFrames_), 0.0f);
        clTxScratch_[static_cast<size_t>(ch)].assign(static_cast<size_t>(scratchMaxFrames_), 0.0f);
        clRxPtrs_[static_cast<size_t>(ch)] = clRxScratch_[static_cast<size_t>(ch)].data();
        clTxPtrs_[static_cast<size_t>(ch)] = clTxScratch_[static_cast<size_t>(ch)].data();
    }
    testSignalScratch_.assign(static_cast<size_t>(scratchMaxFrames_), 0.0f);

    mixer_.prepare(sampleRate, scratchMaxFrames_);
    signalGen_.prepare(sampleRate);
    crossLink_.prepare(sampleRate, static_cast<uint32_t>(std::max(32, blockSize)));
}

bool AudioEngine::initializeHardware(double preferredSampleRate, int preferredBufferSize) {
    std::lock_guard<std::mutex> lk(engineMu_);
    stopVirtualClockThread();
    aoipOnlyMode_.store(false, std::memory_order_release);

    const juce::String err = deviceManager_.initialise(kMaxHwChannels, kMaxHwChannels, nullptr, true);
    if (err.isNotEmpty() || deviceManager_.getCurrentAudioDevice() == nullptr) {
        // Fallback gracefully to AoIP-Only virtual clock so the DAW still runs smoothly on headless setups.
        aoipOnlyMode_.store(true, std::memory_order_release);
        startVirtualClockThread(preferredSampleRate, preferredBufferSize);
        return false;
    }

    auto setup = deviceManager_.getAudioDeviceSetup();
    if (auto* dev = deviceManager_.getCurrentAudioDevice()) {
        const auto rates = dev->getAvailableSampleRates();
        if (rates.contains(preferredSampleRate)) {
            setup.sampleRate = preferredSampleRate;
        }
        const auto sizes = dev->getAvailableBufferSizes();
        if (sizes.contains(preferredBufferSize)) {
            setup.bufferSize = preferredBufferSize;
        }
        setup.useDefaultInputChannels = true;
        setup.useDefaultOutputChannels = true;
        deviceManager_.setAudioDeviceSetup(setup, true);
    }

    deviceManager_.addAudioCallback(this);
    return true;
}

void AudioEngine::shutdown() {
    std::lock_guard<std::mutex> lk(engineMu_);
    midi_.shutdown();
    recorder_.stopRecording();
    recorder_.unloadVirtualSoundcheck();
    pluginHost_.cancelScan();
    monitorServer_.stop();
    crossLink_.stopAll();
    stopVirtualClockThread();
    deviceManager_.removeAudioCallback(this);
    deviceManager_.closeAudioDevice();
    mixer_.clearAllPlugins();
    telemetry_.setRunning(false);
}

bool AudioEngine::setAoipOnlyMode(bool enabled, double sampleRate, int bufferSize) {
    std::lock_guard<std::mutex> lk(engineMu_);
    if (enabled) {
        deviceManager_.removeAudioCallback(this);
        deviceManager_.closeAudioDevice();
        aoipOnlyMode_.store(true, std::memory_order_release);
        startVirtualClockThread(sampleRate, bufferSize);
        return true;
    }

    stopVirtualClockThread();
    aoipOnlyMode_.store(false, std::memory_order_release);
    const juce::String err = deviceManager_.initialise(kMaxHwChannels, kMaxHwChannels, nullptr, true);
    if (err.isNotEmpty() || deviceManager_.getCurrentAudioDevice() == nullptr) {
        aoipOnlyMode_.store(true, std::memory_order_release);
        startVirtualClockThread(sampleRate, bufferSize);
        return false;
    }
    deviceManager_.addAudioCallback(this);
    return true;
}

void AudioEngine::startVirtualClockThread(double sampleRate, int bufferSize) {
    stopVirtualClockThread();
    virtualSampleRate_ = (sampleRate == 96000.0) ? 96000.0 : 48000.0;
    virtualBufferSize_ = std::clamp(bufferSize, 32, 1024);

    prepareScratchBuffers(virtualSampleRate_, virtualBufferSize_);
    const double blockMs = (static_cast<double>(virtualBufferSize_) / virtualSampleRate_) * 1000.0;
    telemetry_.setStreamParams(virtualSampleRate_, virtualBufferSize_, blockMs, blockMs, true);
    telemetry_.setRunning(true);

    virtualClockStop_.store(false, std::memory_order_release);
    virtualClockThread_ = std::thread([this]() {
#if defined(__APPLE__)
        pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
        const auto period = std::chrono::microseconds(
            static_cast<int64_t>(std::llround((static_cast<double>(virtualBufferSize_) * 1e6) / virtualSampleRate_)));
        auto nextWake = std::chrono::steady_clock::now() + period;

        while (!virtualClockStop_.load(std::memory_order_acquire)) {
            runAudioBlockRT(nullptr, 0, nullptr, 0, virtualBufferSize_);
            std::this_thread::sleep_until(nextWake);
            nextWake += period;
            const auto now = std::chrono::steady_clock::now();
            if (nextWake + period * 4 < now) {
                nextWake = now + period;
            }
        }
    });
}

void AudioEngine::stopVirtualClockThread() {
    virtualClockStop_.store(true, std::memory_order_release);
    if (virtualClockThread_.joinable()) {
        virtualClockThread_.join();
    }
}

void AudioEngine::audioDeviceAboutToStart(juce::AudioIODevice* device) {
    const double sr = device ? device->getCurrentSampleRate() : 48000.0;
    const int bs = device ? device->getCurrentBufferSizeSamples() : 128;
    prepareScratchBuffers(sr, bs);

    double inLatMs = 0.0;
    double outLatMs = 0.0;
    if (device && sr > 0.0) {
        inLatMs = (static_cast<double>(device->getInputLatencyInSamples() + bs) / sr) * 1000.0;
        outLatMs = (static_cast<double>(device->getOutputLatencyInSamples() + bs) / sr) * 1000.0;
    }
    telemetry_.setStreamParams(sr, bs, inLatMs, outLatMs, false);
    telemetry_.setRunning(true);
}

void AudioEngine::audioDeviceStopped() {
    if (!aoipOnlyMode_.load(std::memory_order_acquire)) {
        telemetry_.setRunning(false);
    }
}

void AudioEngine::audioDeviceIOCallbackWithContext(const float* const* inputChannelData,
                                                   int numInputChannels,
                                                   float* const* outputChannelData,
                                                   int numOutputChannels,
                                                   int numSamples,
                                                   const juce::AudioIODeviceCallbackContext&) {
    runAudioBlockRT(inputChannelData, numInputChannels, outputChannelData, numOutputChannels, numSamples);
}

void AudioEngine::runAudioBlockRT(const float* const* hwInputs, int numHwInputs,
                                  float* const* hwOutputs, int numHwOutputs,
                                  int numSamples) noexcept {
    if (numSamples <= 0) return;

    daw::core::ScopedDenormalGuard denormalGuard;
    daw::core::ScopedRtThreadMarker rtMarker;
    const auto t0 = std::chrono::steady_clock::now();

    const int n = std::min(numSamples, scratchMaxFrames_);
    const auto& patch = patchbay_.acquireSnapshotRT();

    // 1. Pull CrossLink RX channels lock-free from SPSC bridge
    crossLink_.readRxAudioRT(clRxPtrs_.data(), kMaxCrossLinkIoChannels, static_cast<uint32_t>(n));

    // 2. Generate broadcast calibration signal if active
    signalGen_.generate(testSignalScratch_.data(), n);

    // 3. Process Broadcast Mixer Graph & route to Hardware Outs + CrossLink TX Scratch
    const uint32_t badSamples = mixer_.processRT(
        hwInputs, numHwInputs,
        clRxPtrs_.data(), kMaxCrossLinkIoChannels,
        testSignalScratch_.data(),
        signalGen_.routeToMaster(),
        hwOutputs, numHwOutputs,
        clTxPtrs_.data(), kMaxCrossLinkIoChannels,
        n, patch);

    // 4. Push CrossLink TX channels lock-free to SPSC bridge
    crossLink_.writeTxAudioRT(clTxPtrs_.data(), kMaxCrossLinkIoChannels, static_cast<uint32_t>(n));

    // Zero any extra samples if hardware ever delivers > scratchMaxFrames_
    if (numSamples > n && hwOutputs != nullptr) {
        for (int ch = 0; ch < numHwOutputs; ++ch) {
            if (hwOutputs[ch]) {
                std::memset(hwOutputs[ch] + n, 0, static_cast<size_t>(numSamples - n) * sizeof(float));
            }
        }
    }

    const auto t1 = std::chrono::steady_clock::now();
    const double elapsedSec = std::chrono::duration<double>(t1 - t0).count();
    const auto snap = telemetry_.snapshot();
    const double budgetSec = snap.sampleRate > 0.0 ? (static_cast<double>(numSamples) / snap.sampleRate) : 0.0;
    telemetry_.setPdcLatencySamples(mixer_.totalPdcLatencySamples());
    telemetry_.recordCallback(elapsedSec, budgetSec, badSamples);
}

std::vector<std::string> AudioEngine::getAvailableInputDeviceNames() const {
    std::lock_guard<std::mutex> lk(engineMu_);
    std::vector<std::string> out;
    if (auto* type = deviceManager_.getCurrentDeviceTypeObject()) {
        type->scanForDevices();
        for (const auto& name : type->getDeviceNames(true)) {
            out.push_back(name.toStdString());
        }
    }
    return out;
}

std::vector<std::string> AudioEngine::getAvailableOutputDeviceNames() const {
    std::lock_guard<std::mutex> lk(engineMu_);
    std::vector<std::string> out;
    if (auto* type = deviceManager_.getCurrentDeviceTypeObject()) {
        type->scanForDevices();
        for (const auto& name : type->getDeviceNames(false)) {
            out.push_back(name.toStdString());
        }
    }
    return out;
}

std::string AudioEngine::getCurrentInputDeviceName() const {
    std::lock_guard<std::mutex> lk(engineMu_);
    if (aoipOnlyMode_.load(std::memory_order_acquire)) return "CrossLink AoIP Only";
    return deviceManager_.getAudioDeviceSetup().inputDeviceName.toStdString();
}

std::string AudioEngine::getCurrentOutputDeviceName() const {
    std::lock_guard<std::mutex> lk(engineMu_);
    if (aoipOnlyMode_.load(std::memory_order_acquire)) return "CrossLink AoIP Only";
    return deviceManager_.getAudioDeviceSetup().outputDeviceName.toStdString();
}

std::vector<double> AudioEngine::getAvailableSampleRates() const {
    std::lock_guard<std::mutex> lk(engineMu_);
    std::vector<double> out;
    if (aoipOnlyMode_.load(std::memory_order_acquire)) {
        return {48000.0, 96000.0};
    }
    if (auto* dev = deviceManager_.getCurrentAudioDevice()) {
        for (double sr : dev->getAvailableSampleRates()) out.push_back(sr);
    }
    if (out.empty()) out = {44100.0, 48000.0, 96000.0};
    return out;
}

std::vector<int> AudioEngine::getAvailableBufferSizes() const {
    std::lock_guard<std::mutex> lk(engineMu_);
    std::vector<int> out;
    if (aoipOnlyMode_.load(std::memory_order_acquire)) {
        return {32, 64, 128, 256, 512};
    }
    if (auto* dev = deviceManager_.getCurrentAudioDevice()) {
        for (int bs : dev->getAvailableBufferSizes()) out.push_back(bs);
    }
    if (out.empty()) out = {32, 64, 128, 256, 512, 1024};
    return out;
}

std::vector<std::string> AudioEngine::getHardwareInputChannelNames() const {
    std::lock_guard<std::mutex> lk(engineMu_);
    std::vector<std::string> out;
    if (auto* dev = deviceManager_.getCurrentAudioDevice()) {
        for (const auto& name : dev->getInputChannelNames()) out.push_back(name.toStdString());
    }
    return out;
}

std::vector<std::string> AudioEngine::getHardwareOutputChannelNames() const {
    std::lock_guard<std::mutex> lk(engineMu_);
    std::vector<std::string> out;
    if (auto* dev = deviceManager_.getCurrentAudioDevice()) {
        for (const auto& name : dev->getOutputChannelNames()) out.push_back(name.toStdString());
    }
    return out;
}

bool AudioEngine::setInputDevice(const std::string& deviceName, std::string* outError) {
    std::lock_guard<std::mutex> lk(engineMu_);
    if (aoipOnlyMode_.load(std::memory_order_acquire)) return false;
    auto setup = deviceManager_.getAudioDeviceSetup();
    setup.inputDeviceName = deviceName;
    setup.useDefaultInputChannels = true;
    const auto err = deviceManager_.setAudioDeviceSetup(setup, true);
    if (err.isNotEmpty()) {
        if (outError) *outError = err.toStdString();
        return false;
    }
    return true;
}

bool AudioEngine::setOutputDevice(const std::string& deviceName, std::string* outError) {
    std::lock_guard<std::mutex> lk(engineMu_);
    if (aoipOnlyMode_.load(std::memory_order_acquire)) return false;
    auto setup = deviceManager_.getAudioDeviceSetup();
    setup.outputDeviceName = deviceName;
    setup.useDefaultOutputChannels = true;
    const auto err = deviceManager_.setAudioDeviceSetup(setup, true);
    if (err.isNotEmpty()) {
        if (outError) *outError = err.toStdString();
        return false;
    }
    return true;
}

bool AudioEngine::setSampleRate(double sampleRate, std::string* outError) {
    std::lock_guard<std::mutex> lk(engineMu_);
    if (aoipOnlyMode_.load(std::memory_order_acquire)) {
        startVirtualClockThread(sampleRate, virtualBufferSize_);
        return true;
    }
    auto setup = deviceManager_.getAudioDeviceSetup();
    setup.sampleRate = sampleRate;
    const auto err = deviceManager_.setAudioDeviceSetup(setup, true);
    if (err.isNotEmpty()) {
        if (outError) *outError = err.toStdString();
        return false;
    }
    return true;
}

bool AudioEngine::setBufferSize(int bufferSize, std::string* outError) {
    std::lock_guard<std::mutex> lk(engineMu_);
    if (aoipOnlyMode_.load(std::memory_order_acquire)) {
        startVirtualClockThread(virtualSampleRate_, bufferSize);
        return true;
    }
    auto setup = deviceManager_.getAudioDeviceSetup();
    setup.bufferSize = bufferSize;
    const auto err = deviceManager_.setAudioDeviceSetup(setup, true);
    if (err.isNotEmpty()) {
        if (outError) *outError = err.toStdString();
        return false;
    }
    return true;
}

}  // namespace daw::audio
