#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <juce_audio_devices/juce_audio_devices.h>
#include <nlohmann/json.hpp>

#include "core/LockFreeSpscQueue.h"
#include "crosslink/CrossLinkEngine.h"
#include "midi/MidiTypes.h"

namespace daw::audio {
class BroadcastMixerGraph;
}
namespace daw::recorder {
class MultitrackRecorder;
}

namespace daw::midi {

// Unified Broadcast MIDI & Control Surface Engine:
//   - CoreMIDI hardware multi-port I/O + hot-plug refresh
//   - macOS Virtual MIDI Ports ("BroadcastDAW Virtual In/Out")
//   - Native CrossLink MIDI 2.0 over IP bridge (16 ports, dejitter, epoch panic safety)
//   - Universal MIDI Learn (Mixer + Hosted VST3/AU Plugin Parameters + Transport)
//   - Built-in Mackie Control Universal (MCU) & HUI control surface protocols
//   - Bi-Directional Feedback (LEDs + 14-bit Motorized Faders)
//   - MIDI Clock BPM detection & MMC transport control
//   - Lock-Free sample-accurate MIDI delivery to hosted plugins on the RT audio thread
class MidiControlEngine final : private juce::MidiInputCallback {
public:
    MidiControlEngine(daw::audio::BroadcastMixerGraph& mixer,
                      daw::recorder::MultitrackRecorder& recorder,
                      daw::clink::CrossLinkEngine& crossLink);
    ~MidiControlEngine() override;

    MidiControlEngine(const MidiControlEngine&) = delete;
    MidiControlEngine& operator=(const MidiControlEngine&) = delete;

    // Lifecycle & Virtual Ports
    void initialize(bool createVirtualPorts = true);
    void shutdown();

    // Hardware CoreMIDI Devices
    std::vector<MidiDeviceEntry> availableInputDevices() const;
    std::vector<MidiDeviceEntry> availableOutputDevices() const;
    bool setInputDeviceEnabled(const std::string& identifier, bool enabled);
    bool setOutputDeviceEnabled(const std::string& identifier, bool enabled);

    bool isVirtualInputActive() const noexcept { return virtualIn_ != nullptr; }
    bool isVirtualOutputActive() const noexcept { return virtualOut_ != nullptr; }

    // CrossLink MIDI 2.0 over IP Bridge
    void setCrossLinkMidiBridgeEnabled(bool enabled) noexcept {
        crossLinkMidiEnabled_.store(enabled, std::memory_order_relaxed);
    }
    bool isCrossLinkMidiBridgeEnabled() const noexcept {
        return crossLinkMidiEnabled_.load(std::memory_order_relaxed);
    }
    void setForwardLocalMidiToCrossLink(bool enabled) noexcept {
        forwardLocalToCrossLink_.store(enabled, std::memory_order_relaxed);
    }
    bool isForwardLocalMidiToCrossLink() const noexcept {
        return forwardLocalToCrossLink_.load(std::memory_order_relaxed);
    }

    // Control Surface Protocols (MCU / HUI) & Feedback
    void setProtocol(ControlSurfaceProtocol p) noexcept {
        protocol_.store(static_cast<int>(p), std::memory_order_relaxed);
        invalidateFeedbackCache();
    }
    ControlSurfaceProtocol protocol() const noexcept {
        return static_cast<ControlSurfaceProtocol>(protocol_.load(std::memory_order_relaxed));
    }

    void setBankOffset(int offset) noexcept;
    int bankOffset() const noexcept { return bankOffset_.load(std::memory_order_relaxed); }

    void setFeedbackEnabled(bool enabled) noexcept {
        feedbackEnabled_.store(enabled, std::memory_order_relaxed);
        if (enabled) invalidateFeedbackCache();
    }
    bool isFeedbackEnabled() const noexcept { return feedbackEnabled_.load(std::memory_order_relaxed); }

    // Periodic feedback pump (call at ~30 Hz from UI timer or tests; sends diffs only)
    void sendFeedbackTick();
    void invalidateFeedbackCache();

    // Optional hook for testing feedback without physical MIDI hardware
    using OutgoingMidiTap = std::function<void(uint8_t status, uint8_t d1, uint8_t d2)>;
    void setOutgoingMidiTap(OutgoingMidiTap tap);

    // Universal MIDI Learn
    void armMidiLearn(const MidiTarget& target);
    void cancelMidiLearn();
    bool isMidiLearning() const noexcept { return learnArmed_.load(std::memory_order_acquire); }
    MidiTarget pendingLearnTarget() const;

    // Mapping Management & JSON Profiles
    void addMapping(const MidiMappingEntry& entry);
    void removeMapping(size_t index);
    void clearMappings();
    std::vector<MidiMappingEntry> mappings() const;

    nlohmann::json mappingsToJson() const;
    bool mappingsFromJson(const nlohmann::json& j);
    bool saveMappingsToFile(const std::string& path) const;
    bool loadMappingsFromFile(const std::string& path);

    // Direct Injection (for unit tests, virtual triggers, and CrossLink RX trampoline)
    void processIncomingMidiMessage(const juce::MidiMessage& msg,
                                    MidiSourceOrigin origin,
                                    uint8_t port,
                                    int32_t sampleOffset,
                                    const std::string& sourceName);

    // Real-Time Audio Thread Interface (100% lock-free & allocation-free!)
    // Drains queued MIDI events into per-channel pre-allocated juce::MidiBuffers.
    void drainPluginMidiRT(juce::MidiBuffer* channelMidiBuffers,
                           const std::atomic<int>* channelMidiPortFilters,
                           int numInputChannels,
                           int numSamples) noexcept;

    // MIDI Clock & Activity Telemetry
    double detectedClockBpm() const noexcept { return detectedBpm_.load(std::memory_order_relaxed); }
    bool isMidiClockActive() const noexcept;
    uint64_t totalRxEvents() const noexcept { return totalRxEvents_.load(std::memory_order_relaxed); }
    uint64_t totalTxEvents() const noexcept { return totalTxEvents_.load(std::memory_order_relaxed); }
    std::vector<MidiActivityLogEntry> recentActivity() const;

    // Optional Transport callbacks (e.g. start/stop recording with active UI config)
    std::function<void()> onTransportRecordToggle;

private:
    void handleIncomingMidiMessage(juce::MidiInput* source, const juce::MidiMessage& message) override;
    void handleCrossLinkMidiEvent(const CL_MidiEvent& ev);

    void handleMidiClockAndMmc(const juce::MidiMessage& msg);
    bool tryCompleteMidiLearn(const juce::MidiMessage& msg);
    void dispatchCustomMappings(const juce::MidiMessage& msg);
    void dispatchMcuMessage(const juce::MidiMessage& msg);
    void dispatchHuiMessage(const juce::MidiMessage& msg);

    void applyTargetNormalized(const MidiTarget& target, float norm, bool isToggleEdge, bool isPressed);
    float readTargetNormalized(const MidiTarget& target) const;

    void sendRawMidiOut(uint8_t status, uint8_t d1, uint8_t d2, uint8_t clPort = 0);
    void pushActivityLog(bool outgoing, MidiSourceOrigin origin, const std::string& portName,
                         uint8_t status, uint8_t d1, uint8_t d2);

    daw::audio::BroadcastMixerGraph& mixer_;
    daw::recorder::MultitrackRecorder& recorder_;
    daw::clink::CrossLinkEngine& crossLink_;

    mutable std::mutex devMu_;
    std::map<std::string, std::unique_ptr<juce::MidiInput>> openInputs_;
    std::map<std::string, std::unique_ptr<juce::MidiOutput>> openOutputs_;
    std::unique_ptr<juce::MidiInput> virtualIn_;
    std::unique_ptr<juce::MidiOutput> virtualOut_;

    std::atomic<bool> crossLinkMidiEnabled_{true};
    std::atomic<bool> forwardLocalToCrossLink_{false};
    std::atomic<int> protocol_{static_cast<int>(ControlSurfaceProtocol::MackieControlMCU)};
    std::atomic<int> bankOffset_{0};
    std::atomic<bool> feedbackEnabled_{true};

    // MIDI Learn state
    std::atomic<bool> learnArmed_{false};
    mutable std::mutex mapMu_;
    MidiTarget learnTarget_{};
    std::vector<MidiMappingEntry> mappings_;
    std::array<std::array<uint8_t, 32>, 16> cc14MsbCache_{};  // 16 ch x CC 0..31 MSB cache

    // HUI zone state
    int huiSelectedZone_ = -1;
    std::array<uint8_t, 8> huiFaderMsb_{};

    // Feedback diff cache (throttles outgoing motorized fader & LED messages)
    mutable std::mutex fbMu_;
    std::array<int, 9> lastMcuFader14_{};
    std::array<int, 8> lastMcuMuteLed_{};
    std::array<int, 8> lastMcuSoloLed_{};
    std::array<int, 8> lastMcuRecLed_{};
    int lastMcuRecTransportLed_ = -1;
    std::vector<int> lastCustomFeedbackVals_;
    OutgoingMidiTap outgoingTap_;

    // Lock-free SPSC queue for sample-accurate MIDI delivery to hosted plugins on RT thread
    daw::core::LockFreeSpscQueue<RoutedMidiEvent> pluginMidiQueue_{4096};

    // MIDI Clock 24 PPQN BPM tracking
    std::atomic<uint64_t> lastClockTickUs_{0};
    std::atomic<double> detectedBpm_{0.0};
    std::atomic<uint64_t> totalRxEvents_{0};
    std::atomic<uint64_t> totalTxEvents_{0};

    mutable std::mutex logMu_;
    std::deque<MidiActivityLogEntry> activityLog_;
};

}  // namespace daw::midi
