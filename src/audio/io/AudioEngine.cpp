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
        const auto inNames = device->getInputChannelNames();
        const auto outNames = device->getOutputChannelNames();
        detectedHwInputs_.store(std::min(kMaxHwChannels, inNames.size()), std::memory_order_relaxed);
        detectedHwOutputs_.store(std::min(kMaxHwChannels, outNames.size()), std::memory_order_relaxed);
        for (int i = 0; i < std::min(kMaxHwChannels, inNames.size()); ++i) {
            patchbay_.setHardwareInputAlias(i, inNames[i].toStdString());
        }
        for (int i = 0; i < std::min(kMaxHwChannels, outNames.size()); ++i) {
            patchbay_.setHardwareOutputAlias(i, outNames[i].toStdString());
        }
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

    // 1. Pull CrossLink RX channels lock-free from SPSC bridge (with Drift Auto-Sync ASRC)
    crossLink_.readRxAudioRT(clRxPtrs_.data(), kMaxCrossLinkIoChannels, static_cast<uint32_t>(n));

    // Update live port peak meters for Device Matrix (fast peak decay, zero allocs)
    auto updatePeaks = [n](const float* const* bufs, int count, auto& atomArr, int maxCh) noexcept {
        const int lim = std::min(count, maxCh);
        for (int ch = 0; ch < lim; ++ch) {
            float pk = 0.0f;
            if (bufs && bufs[ch]) {
                const float* p = bufs[ch];
                for (int i = 0; i < n; i += 4) {
                    const float a = std::fabs(p[i]);
                    if (a > pk) pk = a;
                }
            }
            const float prev = atomArr[static_cast<size_t>(ch)].load(std::memory_order_relaxed);
            atomArr[static_cast<size_t>(ch)].store(std::max(pk, prev * 0.85f), std::memory_order_relaxed);
        }
        for (int ch = lim; ch < maxCh; ++ch) {
            const float prev = atomArr[static_cast<size_t>(ch)].load(std::memory_order_relaxed);
            if (prev > 1e-5f) atomArr[static_cast<size_t>(ch)].store(prev * 0.85f, std::memory_order_relaxed);
        }
    };
    updatePeaks(hwInputs, numHwInputs, hwInPeaks_, kMaxHwChannels);
    updatePeaks(clRxPtrs_.data(), kMaxCrossLinkIoChannels, clRxPeaks_, kMaxCrossLinkIoChannels);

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

    // 4. Push CrossLink TX channels lock-free to SPSC bridge & update output peaks
    crossLink_.writeTxAudioRT(clTxPtrs_.data(), kMaxCrossLinkIoChannels, static_cast<uint32_t>(n));
    updatePeaks(hwOutputs, numHwOutputs, hwOutPeaks_, kMaxHwChannels);
    updatePeaks(clTxPtrs_.data(), kMaxCrossLinkIoChannels, clTxPeaks_, kMaxCrossLinkIoChannels);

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

float AudioEngine::hwInputPeak(int ch) const noexcept {
    if (ch < 0 || ch >= kMaxHwChannels) return 0.0f;
    return hwInPeaks_[static_cast<size_t>(ch)].load(std::memory_order_relaxed);
}

float AudioEngine::hwOutputPeak(int ch) const noexcept {
    if (ch < 0 || ch >= kMaxHwChannels) return 0.0f;
    return hwOutPeaks_[static_cast<size_t>(ch)].load(std::memory_order_relaxed);
}

float AudioEngine::clRxPeak(int ch) const noexcept {
    if (ch < 0 || ch >= kMaxCrossLinkIoChannels) return 0.0f;
    return clRxPeaks_[static_cast<size_t>(ch)].load(std::memory_order_relaxed);
}

float AudioEngine::clTxPeak(int ch) const noexcept {
    if (ch < 0 || ch >= kMaxCrossLinkIoChannels) return 0.0f;
    return clTxPeaks_[static_cast<size_t>(ch)].load(std::memory_order_relaxed);
}

AudioDeviceDetail AudioEngine::getActiveDeviceDetail() const {
    std::lock_guard<std::mutex> lk(engineMu_);
    AudioDeviceDetail d{};
    const auto snap = telemetry_.snapshot();
    d.sampleRate = snap.sampleRate;
    d.bufferSize = snap.bufferSize;
    d.inputLatencyMs = snap.inputLatencyMs;
    d.outputLatencyMs = snap.outputLatencyMs;
    d.isActive = snap.running;

    if (aoipOnlyMode_.load(std::memory_order_acquire)) {
        d.name = "CrossLink AoIP Virtual Clock";
        d.isInput = true;
        d.isOutput = true;
        d.numInputChannels = crossLink_.config().numRxChannels;
        d.numOutputChannels = crossLink_.config().numTxChannels;
        return d;
    }

    if (auto* dev = deviceManager_.getCurrentAudioDevice()) {
        const auto setup = deviceManager_.getAudioDeviceSetup();
        d.name = setup.inputDeviceName.toStdString() + " / " + setup.outputDeviceName.toStdString();
        const auto inNames = dev->getInputChannelNames();
        const auto outNames = dev->getOutputChannelNames();
        d.numInputChannels = inNames.size();
        d.numOutputChannels = outNames.size();
        d.isInput = d.numInputChannels > 0;
        d.isOutput = d.numOutputChannels > 0;
        for (const auto& nm : inNames) d.inputChannelNames.push_back(nm.toStdString());
        for (const auto& nm : outNames) d.outputChannelNames.push_back(nm.toStdString());
    }
    return d;
}

std::vector<AudioDeviceDetail> AudioEngine::getDetailedDeviceList() const {
    std::lock_guard<std::mutex> lk(engineMu_);
    std::vector<AudioDeviceDetail> list;
    const auto curIn = deviceManager_.getAudioDeviceSetup().inputDeviceName.toStdString();
    const auto curOut = deviceManager_.getAudioDeviceSetup().outputDeviceName.toStdString();
    const bool aoip = aoipOnlyMode_.load(std::memory_order_acquire);

    if (auto* type = deviceManager_.getCurrentDeviceTypeObject()) {
        type->scanForDevices();
        const auto inDevs = type->getDeviceNames(true);
        const auto outDevs = type->getDeviceNames(false);

        auto findOrAdd = [&](const std::string& name) -> AudioDeviceDetail& {
            for (auto& item : list) {
                if (item.name == name) return item;
            }
            AudioDeviceDetail d{};
            d.name = name;
            list.push_back(std::move(d));
            return list.back();
        };

        for (const auto& nm : inDevs) {
            auto& d = findOrAdd(nm.toStdString());
            d.isInput = true;
            if (!aoip && d.name == curIn) d.isActive = true;
        }
        for (const auto& nm : outDevs) {
            auto& d = findOrAdd(nm.toStdString());
            d.isOutput = true;
            if (!aoip && d.name == curOut) d.isActive = true;
        }

        if (auto* activeDev = deviceManager_.getCurrentAudioDevice()) {
            const int inCnt = activeDev->getInputChannelNames().size();
            const int outCnt = activeDev->getOutputChannelNames().size();
            const double sr = activeDev->getCurrentSampleRate();
            const int bs = activeDev->getCurrentBufferSizeSamples();
            for (auto& d : list) {
                if (d.name == curIn) {
                    d.numInputChannels = inCnt;
                    d.sampleRate = sr;
                    d.bufferSize = bs;
                }
                if (d.name == curOut) {
                    d.numOutputChannels = outCnt;
                    d.sampleRate = sr;
                    d.bufferSize = bs;
                }
            }
        }
    }

    // Always append CrossLink AoIP virtual device entry for clarity
    AudioDeviceDetail clDev{};
    const auto clCfg = crossLink_.config();
    clDev.name = "CrossLink AoIP Network (" + clCfg.nodeName + ")";
    clDev.isInput = true;
    clDev.isOutput = true;
    clDev.isActive = crossLink_.isRxRunning() || crossLink_.isTxRunning() || aoip;
    clDev.numInputChannels = clCfg.numRxChannels;
    clDev.numOutputChannels = clCfg.numTxChannels;
    clDev.sampleRate = static_cast<double>(clCfg.sampleRate);
    clDev.bufferSize = 120;
    list.push_back(std::move(clDev));
    return list;
}

IoSyncReport AudioEngine::syncIoWithDevices(bool autoExpandMixerChannels,
                                            bool autoPatchInputs,
                                            bool syncNames,
                                            bool syncSampleRate) {
    IoSyncReport rep{};
    const auto inNames = getHardwareInputChannelNames();
    const auto outNames = getHardwareOutputChannelNames();
    const bool aoipOnly = aoipOnlyMode_.load(std::memory_order_acquire);

    const int hwIn = aoipOnly ? 0 : std::min(kMaxHwChannels, static_cast<int>(inNames.size()));
    const int hwOut = aoipOnly ? 0 : std::min(kMaxHwChannels, static_cast<int>(outNames.size()));
    const auto clCfg = crossLink_.config();
    const int clRx = crossLink_.isRxRunning() ? std::clamp(clCfg.numRxChannels, 0, kMaxCrossLinkIoChannels)
                                              : (aoipOnly ? std::clamp(clCfg.numRxChannels, 0, kMaxCrossLinkIoChannels) : 0);
    const int clTx = crossLink_.isTxRunning() ? std::clamp(clCfg.numTxChannels, 0, kMaxCrossLinkIoChannels)
                                              : (aoipOnly ? std::clamp(clCfg.numTxChannels, 0, kMaxCrossLinkIoChannels) : 0);

    rep.hwInputsDetected = hwIn;
    rep.hwOutputsDetected = hwOut;
    rep.clRxChannels = clRx;
    rep.clTxChannels = clTx;

    const auto tel = telemetry_.snapshot();
    double targetSr = tel.sampleRate > 0.0 ? tel.sampleRate : 48000.0;
    if (syncSampleRate && crossLink_.isRxRunning() && (clCfg.sampleRate == 48000 || clCfg.sampleRate == 96000)) {
        if (std::abs(targetSr - static_cast<double>(clCfg.sampleRate)) > 1.0) {
            if (setSampleRate(static_cast<double>(clCfg.sampleRate))) {
                targetSr = static_cast<double>(clCfg.sampleRate);
            }
        }
    }
    rep.syncedSampleRate = targetSr;

    // Sync hardware port aliases from CoreAudio
    if (syncNames) {
        for (int i = 0; i < hwIn; ++i) {
            patchbay_.setHardwareInputAlias(i, inNames[static_cast<size_t>(i)]);
        }
        for (int i = 0; i < hwOut; ++i) {
            patchbay_.setHardwareOutputAlias(i, outNames[static_cast<size_t>(i)]);
        }
    }

    const int totalNeeded = std::clamp(hwIn + clRx, kDefaultMixerInputs, kMaxMixerInputs);
    // Snap upward to neat console bank multiples (16, 32, 48, 64, 96, 128)
    int snapped = kDefaultMixerInputs;
    for (int preset : {16, 32, 48, 64, 96, 128}) {
        if (totalNeeded <= preset) {
            snapped = preset;
            break;
        }
    }
    if (autoExpandMixerChannels) {
        mixer_.setActiveInputCount(std::max(mixer_.activeInputCount(), snapped));
    }
    rep.mixerChannelsSet = mixer_.activeInputCount();

    if (autoPatchInputs) {
        int dstCh = 0;
        for (int i = 0; i < hwIn && dstCh < kMaxMixerInputs; ++i, ++dstCh) {
            InputPatchEntry e{};
            e.sourceType = InputSourceType::Hardware;
            e.leftChannel = static_cast<int16_t>(i);
            e.stereo = false;
            patchbay_.setMixerInputPatch(dstCh, e);
            if (syncNames && !inNames[static_cast<size_t>(i)].empty()) {
                mixer_.setInputName(dstCh, inNames[static_cast<size_t>(i)]);
                recorder_.setTrackName(daw::recorder::kRecTrackInputBase + dstCh, inNames[static_cast<size_t>(i)]);
                if (dstCh < kMaxCrossLinkIoChannels) {
                    monitorServer_.setChannelName(dstCh, inNames[static_cast<size_t>(i)]);
                }
            }
        }
        for (int i = 0; i < clRx && dstCh < kMaxMixerInputs; ++i, ++dstCh) {
            InputPatchEntry e{};
            e.sourceType = InputSourceType::CrossLinkRx;
            e.leftChannel = static_cast<int16_t>(i);
            e.stereo = false;
            patchbay_.setMixerInputPatch(dstCh, e);
            if (syncNames) {
                const auto alias = patchbay_.crossLinkRxAlias(i);
                const std::string nm = alias.empty() ? ("CL RX " + std::to_string(i + 1)) : alias;
                mixer_.setInputName(dstCh, nm);
                recorder_.setTrackName(daw::recorder::kRecTrackInputBase + dstCh, nm);
                if (dstCh < kMaxCrossLinkIoChannels) {
                    monitorServer_.setChannelName(dstCh, nm);
                }
            }
        }
    }

    rep.summary = "Synced " + std::to_string(hwIn) + " HW In + " + std::to_string(clRx) +
                  " CL RX -> " + std::to_string(rep.mixerChannelsSet) + " Mixer Ch @ " +
                  std::to_string(static_cast<int>(rep.syncedSampleRate)) + " Hz";
    return rep;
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
