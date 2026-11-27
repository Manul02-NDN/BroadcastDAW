#include "plugins/InsertRack.h"

#include <algorithm>
#include <chrono>
#include <cstring>

#include "core/RtAudioSafety.h"

namespace daw::plugins {

// ============================================================================
// PluginSlot
// ============================================================================
PluginSlot::PluginSlot(std::unique_ptr<juce::AudioPluginInstance> instance,
                       juce::PluginDescription description)
    : instance_(std::move(instance)), description_(std::move(description)) {
    if (instance_) {
        reportedLatencySamples_.store(std::max(0, instance_->getLatencySamples()),
                                      std::memory_order_relaxed);
    }
}

PluginSlot::~PluginSlot() {
    if (instance_) {
        instance_->releaseResources();
    }
}

void PluginSlot::prepare(double sampleRate, int maxBlockSize) {
    maxBlockSize_ = std::max(256, maxBlockSize);
    const double sr = sampleRate > 0.0 ? sampleRate : 48000.0;

    if (instance_) {
        // Negotiate Stereo Main Bus + optional Sidechain Bus (Bus 1) if supported
        auto layout = instance_->getBusesLayout();
        if (instance_->getBusCount(true) > 0) {
            layout.getChannelSet(true, 0) = juce::AudioChannelSet::stereo();
        }
        if (instance_->getBusCount(false) > 0) {
            layout.getChannelSet(false, 0) = juce::AudioChannelSet::stereo();
        }
        hasSidechainBus_ = false;
        if (instance_->getBusCount(true) > 1) {
            auto scLayout = layout;
            scLayout.getChannelSet(true, 1) = juce::AudioChannelSet::stereo();
            if (instance_->checkBusesLayoutSupported(scLayout)) {
                layout = scLayout;
                hasSidechainBus_ = true;
            } else {
                scLayout.getChannelSet(true, 1) = juce::AudioChannelSet::mono();
                if (instance_->checkBusesLayoutSupported(scLayout)) {
                    layout = scLayout;
                    hasSidechainBus_ = true;
                }
            }
        }

        if (instance_->checkBusesLayoutSupported(layout)) {
            instance_->setBusesLayout(layout);
        }

        instance_->setRateAndBufferSizeDetails(sr, maxBlockSize_);
        instance_->prepareToPlay(sr, maxBlockSize_);

        mainInputChannels_ = instance_->getMainBusNumInputChannels();
        mainOutputChannels_ = instance_->getMainBusNumOutputChannels();
        totalBusChannels_ = std::max({2, instance_->getTotalNumInputChannels(),
                                      instance_->getTotalNumOutputChannels()});
        reportedLatencySamples_.store(std::max(0, instance_->getLatencySamples()),
                                      std::memory_order_relaxed);
    } else {
        totalBusChannels_ = 2;
        hasSidechainBus_ = false;
    }

    procBuf_.setSize(totalBusChannels_, maxBlockSize_, false, true, false);
    dryBuf_.setSize(2, maxBlockSize_, false, true, false);
    midiBuf_.ensureSize(2048);
}

std::string PluginSlot::getStateBase64() const {
    if (!instance_) return {};
    juce::MemoryBlock mb;
    instance_->getStateInformation(mb);
    return mb.toBase64Encoding().toStdString();
}

bool PluginSlot::setStateBase64(const std::string& b64) {
    if (!instance_ || b64.empty()) return false;
    juce::MemoryBlock mb;
    if (!mb.fromBase64Encoding(b64)) return false;
    instance_->setStateInformation(mb.getData(), static_cast<int>(mb.getSize()));
    reportedLatencySamples_.store(std::max(0, instance_->getLatencySamples()),
                                  std::memory_order_relaxed);
    return true;
}

int PluginSlot::effectiveLatencySamplesRT(double sampleRate, bool lowLatencyMode,
                                          float lowLatencyThresholdMs) noexcept {
    if (!instance_) return 0;

    const int lat = std::max(0, instance_->getLatencySamples());
    reportedLatencySamples_.store(lat, std::memory_order_relaxed);

    if (bypassed_.load(std::memory_order_relaxed) || watchdogBypassed_.load(std::memory_order_relaxed)) {
        lowLatencyBypassed_.store(false, std::memory_order_relaxed);
        return 0;
    }

    if (lowLatencyMode && sampleRate > 0.0) {
        const double latMs = (static_cast<double>(lat) / sampleRate) * 1000.0;
        if (latMs > static_cast<double>(lowLatencyThresholdMs)) {
            lowLatencyBypassed_.store(true, std::memory_order_relaxed);
            return 0;
        }
    }

    lowLatencyBypassed_.store(false, std::memory_order_relaxed);
    return lat;
}

uint32_t PluginSlot::processRT(float* left, float* right, int numSamples,
                               const SidechainBusProvider* scProvider,
                               double sampleRate,
                               bool lowLatencyMode,
                               float lowLatencyThresholdMs,
                               const juce::MidiBuffer* inputMidi) noexcept {
    if (!instance_ || !left || !right || numSamples <= 0) return 0;

    // Refresh live latency and evaluate Live Low-Latency bypass
    (void)effectiveLatencySamplesRT(sampleRate, lowLatencyMode, lowLatencyThresholdMs);

    if (bypassed_.load(std::memory_order_relaxed) ||
        watchdogBypassed_.load(std::memory_order_relaxed) ||
        lowLatencyBypassed_.load(std::memory_order_relaxed)) {
        cpuLoadPercent_.store(0.0f, std::memory_order_relaxed);
        return 0;
    }

    const int n = std::min(numSamples, maxBlockSize_);
    const float mix = wetDryMix_.load(std::memory_order_relaxed);

    // Save dry signal for parallel Wet/Dry mix AND for instant NaN-watchdog fallback
    std::memcpy(dryBuf_.getWritePointer(0), left, static_cast<size_t>(n) * sizeof(float));
    std::memcpy(dryBuf_.getWritePointer(1), right, static_cast<size_t>(n) * sizeof(float));

    // Populate main stereo input (Ch 0..1)
    std::memcpy(procBuf_.getWritePointer(0), left, static_cast<size_t>(n) * sizeof(float));
    if (totalBusChannels_ > 1) {
        std::memcpy(procBuf_.getWritePointer(1), right, static_cast<size_t>(n) * sizeof(float));
    }

    // Populate optional sidechain input bus (Ch 2..3)
    if (hasSidechainBus_ && totalBusChannels_ >= 3) {
        const auto scType = static_cast<SidechainSourceType>(sidechainType_.load(std::memory_order_relaxed));
        const int scIdx = sidechainIndex_.load(std::memory_order_relaxed);
        const float* scL = nullptr;
        const float* scR = nullptr;
        if (scType != SidechainSourceType::None && scProvider && scProvider->lookup) {
            scProvider->lookup(scProvider->context, scType, scIdx, scL, scR);
        }
        if (scL) {
            std::memcpy(procBuf_.getWritePointer(2), scL, static_cast<size_t>(n) * sizeof(float));
        } else {
            std::memset(procBuf_.getWritePointer(2), 0, static_cast<size_t>(n) * sizeof(float));
        }
        if (totalBusChannels_ >= 4) {
            if (scR) {
                std::memcpy(procBuf_.getWritePointer(3), scR, static_cast<size_t>(n) * sizeof(float));
            } else if (scL) {
                std::memcpy(procBuf_.getWritePointer(3), scL, static_cast<size_t>(n) * sizeof(float));
            } else {
                std::memset(procBuf_.getWritePointer(3), 0, static_cast<size_t>(n) * sizeof(float));
            }
        }
    }

    // Create zero-allocation stack sub-view for exact block size `n`
    float* chPtrs[16]{};
    const int viewCh = std::min(totalBusChannels_, 16);
    for (int c = 0; c < viewCh; ++c) chPtrs[c] = procBuf_.getWritePointer(c);
    juce::AudioBuffer<float> blockView(chPtrs, viewCh, n);
    midiBuf_.clear();
    if (inputMidi != nullptr && !inputMidi->isEmpty()) {
        for (const auto metadata : *inputMidi) {
            const int samplePos = std::clamp(metadata.samplePosition, 0, std::max(0, n - 1));
            midiBuf_.addEvent(metadata.data, metadata.numBytes, samplePos);
        }
    }

    const auto t0 = std::chrono::steady_clock::now();
    instance_->processBlock(blockView, midiBuf_);
    const auto t1 = std::chrono::steady_clock::now();

    if (sampleRate > 0.0) {
        const double elapsedSec = std::chrono::duration<double>(t1 - t0).count();
        const double budgetSec = static_cast<double>(n) / sampleRate;
        const float pct = static_cast<float>((elapsedSec / budgetSec) * 100.0);
        const float prev = cpuLoadPercent_.load(std::memory_order_relaxed);
        cpuLoadPercent_.store(prev * 0.85f + pct * 0.15f, std::memory_order_relaxed);
    }

    // Update reported latency in case plugin changed mode dynamically (e.g., Linear Phase switch)
    reportedLatencySamples_.store(std::max(0, instance_->getLatencySamples()),
                                  std::memory_order_relaxed);

    // Broadcast Safety NaN/Inf/Runaway Watchdog
    float* wetL = procBuf_.getWritePointer(0);
    float* wetR = (mainOutputChannels_ >= 2 && totalBusChannels_ >= 2)
                      ? procBuf_.getWritePointer(1)
                      : wetL;

    uint32_t bad = daw::core::sanitizeAudioBuffer(wetL, n);
    if (wetR != wetL) {
        bad += daw::core::sanitizeAudioBuffer(wetR, n);
    }

    if (bad > 0) {
        nanTripCount_.fetch_add(bad, std::memory_order_relaxed);
        ++consecutiveNanBlocks_;
        // Immediately protect broadcast output with clean dry audio on tripped block
        std::memcpy(left, dryBuf_.getReadPointer(0), static_cast<size_t>(n) * sizeof(float));
        std::memcpy(right, dryBuf_.getReadPointer(1), static_cast<size_t>(n) * sizeof(float));
        if (consecutiveNanBlocks_ >= 3) {
            watchdogBypassed_.store(true, std::memory_order_relaxed);
        }
        return bad;
    }

    consecutiveNanBlocks_ = 0;

    if (mix >= 0.999f) {
        std::memcpy(left, wetL, static_cast<size_t>(n) * sizeof(float));
        std::memcpy(right, wetR, static_cast<size_t>(n) * sizeof(float));
    } else if (mix <= 0.001f) {
        std::memcpy(left, dryBuf_.getReadPointer(0), static_cast<size_t>(n) * sizeof(float));
        std::memcpy(right, dryBuf_.getReadPointer(1), static_cast<size_t>(n) * sizeof(float));
    } else {
        const float dryGain = 1.0f - mix;
        const float* dL = dryBuf_.getReadPointer(0);
        const float* dR = dryBuf_.getReadPointer(1);
        for (int i = 0; i < n; ++i) {
            left[i] = dL[i] * dryGain + wetL[i] * mix;
            right[i] = dR[i] * dryGain + wetR[i] * mix;
        }
    }

    return 0;
}

PluginSlotStatus PluginSlot::status() const {
    PluginSlotStatus st{};
    st.occupied = (instance_ != nullptr);
    st.name = description_.name.toStdString();
    st.format = description_.pluginFormatName.toStdString();
    st.vendor = description_.manufacturerName.toStdString();
    st.bypassed = isBypassed();
    st.watchdogBypassed = isWatchdogBypassed();
    st.lowLatencyBypassed = isLowLatencyBypassed();
    st.supportsSidechain = hasSidechainBus_;
    st.wetDryMix = wetDryMix();
    st.sidechainType = sidechainType();
    st.sidechainIndex = sidechainIndex();
    st.latencySamples = reportedLatencySamples();
    st.cpuLoadPercent = cpuLoadPercent();
    st.nanTripCount = nanTripCount();
    return st;
}

// ============================================================================
// InsertRack
// ============================================================================
InsertRack::~InsertRack() {
    clearAll();
    reclaimRetiredSlots(true);
}

void InsertRack::prepare(double sampleRate, int maxBlockSize) {
    std::lock_guard<std::mutex> lk(uiMu_);
    sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
    maxBlockSize_ = std::max(256, maxBlockSize);
    for (auto& s : uiSlots_) {
        if (s) s->prepare(sampleRate_, maxBlockSize_);
    }
    publishPlanLocked();
}

void InsertRack::publishPlanLocked() {
    RackPlan& target = plans_[static_cast<size_t>(nextWritePlan_)];
    target.count = 0;
    target.slots.fill(nullptr);
    for (int i = 0; i < kMaxInsertSlots; ++i) {
        if (uiSlots_[static_cast<size_t>(i)]) {
            target.slots[static_cast<size_t>(target.count++)] = uiSlots_[static_cast<size_t>(i)].get();
        }
    }
    activePlanIdx_.store(nextWritePlan_, std::memory_order_release);
    nextWritePlan_ = (nextWritePlan_ + 1) % kNumPlanBuffers;
}

std::shared_ptr<PluginSlot> InsertRack::setPlugin(int slotIndex,
                                                  std::unique_ptr<juce::AudioPluginInstance> instance,
                                                  const juce::PluginDescription& description) {
    if (slotIndex < 0 || slotIndex >= kMaxInsertSlots || !instance) return nullptr;

    auto newSlot = std::make_shared<PluginSlot>(std::move(instance), description);
    {
        std::lock_guard<std::mutex> lk(uiMu_);
        newSlot->prepare(sampleRate_, maxBlockSize_);

        if (auto old = uiSlots_[static_cast<size_t>(slotIndex)]) {
            retiredSlots_.push_back({std::move(old), rtEpoch_.load(std::memory_order_acquire)});
        }
        uiSlots_[static_cast<size_t>(slotIndex)] = newSlot;
        publishPlanLocked();
    }
    return newSlot;
}

void InsertRack::removePlugin(int slotIndex) {
    if (slotIndex < 0 || slotIndex >= kMaxInsertSlots) return;
    std::lock_guard<std::mutex> lk(uiMu_);
    if (auto old = uiSlots_[static_cast<size_t>(slotIndex)]) {
        uiSlots_[static_cast<size_t>(slotIndex)].reset();
        publishPlanLocked();
        retiredSlots_.push_back({std::move(old), rtEpoch_.load(std::memory_order_acquire)});
    }
}

bool InsertRack::moveSlot(int fromIndex, int toIndex) {
    if (fromIndex < 0 || fromIndex >= kMaxInsertSlots ||
        toIndex < 0 || toIndex >= kMaxInsertSlots || fromIndex == toIndex) {
        return false;
    }
    std::lock_guard<std::mutex> lk(uiMu_);
    std::swap(uiSlots_[static_cast<size_t>(fromIndex)], uiSlots_[static_cast<size_t>(toIndex)]);
    publishPlanLocked();
    return true;
}

void InsertRack::clearAll() {
    std::lock_guard<std::mutex> lk(uiMu_);
    const uint64_t ep = rtEpoch_.load(std::memory_order_acquire);
    for (auto& s : uiSlots_) {
        if (s) {
            retiredSlots_.push_back({std::move(s), ep});
        }
    }
    publishPlanLocked();
}

void InsertRack::reclaimRetiredSlots(bool forceImmediate) {
    std::vector<std::shared_ptr<PluginSlot>> toDestroy;
    {
        std::lock_guard<std::mutex> lk(uiMu_);
        const uint64_t curEpoch = rtEpoch_.load(std::memory_order_acquire);
        auto it = retiredSlots_.begin();
        while (it != retiredSlots_.end()) {
            if (forceImmediate || curEpoch >= it->retireEpoch + 2) {
                toDestroy.push_back(std::move(it->slot));
                it = retiredSlots_.erase(it);
            } else {
                ++it;
            }
        }
    }
    // Destroy outside lock
    toDestroy.clear();
}

std::shared_ptr<PluginSlot> InsertRack::slot(int slotIndex) const {
    if (slotIndex < 0 || slotIndex >= kMaxInsertSlots) return nullptr;
    std::lock_guard<std::mutex> lk(uiMu_);
    return uiSlots_[static_cast<size_t>(slotIndex)];
}

PluginSlotStatus InsertRack::slotStatus(int slotIndex) const {
    if (auto s = slot(slotIndex)) return s->status();
    return {};
}

int InsertRack::activePluginCount() const {
    std::lock_guard<std::mutex> lk(uiMu_);
    int c = 0;
    for (const auto& s : uiSlots_) {
        if (s) ++c;
    }
    return c;
}

int InsertRack::effectiveLatencySamplesRT(double sampleRate, bool lowLatencyMode,
                                          float lowLatencyThresholdMs) noexcept {
    const int idx = activePlanIdx_.load(std::memory_order_acquire);
    const RackPlan& plan = plans_[static_cast<size_t>(idx)];
    int total = 0;
    for (int i = 0; i < plan.count; ++i) {
        if (auto* s = plan.slots[static_cast<size_t>(i)]) {
            total += s->effectiveLatencySamplesRT(sampleRate, lowLatencyMode, lowLatencyThresholdMs);
        }
    }
    return total;
}

uint32_t InsertRack::processRT(float* left, float* right, int numSamples,
                               const SidechainBusProvider* scProvider,
                               double sampleRate,
                               bool lowLatencyMode,
                               float lowLatencyThresholdMs,
                               const juce::MidiBuffer* inputMidi) noexcept {
    const int idx = activePlanIdx_.load(std::memory_order_acquire);
    const RackPlan& plan = plans_[static_cast<size_t>(idx)];
    uint32_t bad = 0;
    for (int i = 0; i < plan.count; ++i) {
        if (auto* s = plan.slots[static_cast<size_t>(i)]) {
            bad += s->processRT(left, right, numSamples, scProvider, sampleRate,
                                lowLatencyMode, lowLatencyThresholdMs, inputMidi);
        }
    }
    rtEpoch_.fetch_add(1, std::memory_order_release);
    return bad;
}

}  // namespace daw::plugins
