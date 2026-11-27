#pragma once

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <juce_audio_devices/juce_audio_devices.h>

#include "audio/io/IoPatchbay.h"
#include "audio/io/SignalGenerator.h"
#include "audio/mixer/BroadcastMixerGraph.h"
#include "core/Telemetry.h"
#include "crosslink/CrossLinkEngine.h"
#include "crosslink/CrossLinkMonitorServer.h"
#include "midi/MidiControlEngine.h"
#include "plugins/PluginHostManager.h"
#include "recorder/MultitrackRecorder.h"

namespace daw::audio {

struct AudioDeviceOption {
    std::string name;
    int maxInputChannels = 0;
    int maxOutputChannels = 0;
};

// Top-level Real-Time Audio Engine uniting:
//   - Local Hardware Audio (JUCE CoreAudio / ASIO / WASAPI)
//   - AoIP-Only / Virtual Clock Mode (pure CrossLink network operation without soundcard)
//   - Native CrossLink 64ch AoIP Engine (via lock-free SPSC bridge)
//   - Unified I/O Patchbay (1-to-Many Matrix + I/O Profiles)
//   - BroadcastMixerGraph (Input / Subgroup / Aux / Master PGM / Monitor Cue)
class AudioEngine final : public juce::AudioIODeviceCallback {
public:
    AudioEngine();
    ~AudioEngine() override;

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    // Initializes default hardware audio device (falls back gracefully to AoIP-Only virtual clock).
    bool initializeHardware(double preferredSampleRate = 48000.0, int preferredBufferSize = 128);
    void shutdown();

    // Switch between CoreAudio Hardware and AoIP-Only Virtual Clock Mode.
    bool setAoipOnlyMode(bool enabled, double sampleRate = 48000.0, int bufferSize = 128);
    bool isAoipOnlyMode() const noexcept { return aoipOnlyMode_.load(std::memory_order_acquire); }

    // Hardware Device Configuration (non-RT)
    std::vector<std::string> getAvailableInputDeviceNames() const;
    std::vector<std::string> getAvailableOutputDeviceNames() const;
    std::string getCurrentInputDeviceName() const;
    std::string getCurrentOutputDeviceName() const;
    std::vector<double> getAvailableSampleRates() const;
    std::vector<int> getAvailableBufferSizes() const;
    std::vector<std::string> getHardwareInputChannelNames() const;
    std::vector<std::string> getHardwareOutputChannelNames() const;

    bool setInputDevice(const std::string& deviceName, std::string* outError = nullptr);
    bool setOutputDevice(const std::string& deviceName, std::string* outError = nullptr);
    bool setSampleRate(double sampleRate, std::string* outError = nullptr);
    bool setBufferSize(int bufferSize, std::string* outError = nullptr);

    // Subsystem accessors
    juce::AudioDeviceManager& deviceManager() noexcept { return deviceManager_; }
    daw::clink::CrossLinkEngine& crossLink() noexcept { return crossLink_; }
    const daw::clink::CrossLinkEngine& crossLink() const noexcept { return crossLink_; }
    daw::clink::CrossLinkMonitorServer& monitorServer() noexcept { return monitorServer_; }
    const daw::clink::CrossLinkMonitorServer& monitorServer() const noexcept { return monitorServer_; }
    IoPatchbay& patchbay() noexcept { return patchbay_; }
    const IoPatchbay& patchbay() const noexcept { return patchbay_; }
    BroadcastMixerGraph& mixer() noexcept { return mixer_; }
    const BroadcastMixerGraph& mixer() const noexcept { return mixer_; }
    SignalGenerator& signalGenerator() noexcept { return signalGen_; }
    daw::core::AtomicAudioTelemetry& telemetry() noexcept { return telemetry_; }
    const daw::core::AtomicAudioTelemetry& telemetry() const noexcept { return telemetry_; }
    daw::plugins::PluginHostManager& pluginHost() noexcept { return pluginHost_; }
    daw::recorder::MultitrackRecorder& recorder() noexcept { return recorder_; }
    const daw::recorder::MultitrackRecorder& recorder() const noexcept { return recorder_; }
    daw::midi::MidiControlEngine& midi() noexcept { return midi_; }
    const daw::midi::MidiControlEngine& midi() const noexcept { return midi_; }

    // juce::AudioIODeviceCallback
    void audioDeviceIOCallbackWithContext(const float* const* inputChannelData,
                                          int numInputChannels,
                                          float* const* outputChannelData,
                                          int numOutputChannels,
                                          int numSamples,
                                          const juce::AudioIODeviceCallbackContext& context) override;
    void audioDeviceAboutToStart(juce::AudioIODevice* device) override;
    void audioDeviceStopped() override;

private:
    void prepareScratchBuffers(double sampleRate, int blockSize);
    void runAudioBlockRT(const float* const* hwInputs, int numHwInputs,
                         float* const* hwOutputs, int numHwOutputs,
                         int numSamples) noexcept;
    void startVirtualClockThread(double sampleRate, int bufferSize);
    void stopVirtualClockThread();

    mutable std::mutex engineMu_;
    juce::AudioDeviceManager deviceManager_;
    daw::clink::CrossLinkEngine crossLink_;
    daw::clink::CrossLinkMonitorServer monitorServer_;
    IoPatchbay patchbay_;
    BroadcastMixerGraph mixer_;
    SignalGenerator signalGen_;
    daw::core::AtomicAudioTelemetry telemetry_;
    daw::plugins::PluginHostManager pluginHost_;
    daw::recorder::MultitrackRecorder recorder_;
    daw::midi::MidiControlEngine midi_;

    // Pre-allocated RT scratch buffers for CrossLink 64x64 and test generator
    int scratchMaxFrames_ = 2048;
    std::array<std::vector<float>, kMaxCrossLinkIoChannels> clRxScratch_{};
    std::array<std::vector<float>, kMaxCrossLinkIoChannels> clTxScratch_{};
    std::array<float*, kMaxCrossLinkIoChannels> clRxPtrs_{};
    std::array<float*, kMaxCrossLinkIoChannels> clTxPtrs_{};
    std::vector<float> testSignalScratch_;

    // Virtual Clock Thread (AoIP-Only mode)
    std::atomic<bool> aoipOnlyMode_{false};
    std::atomic<bool> virtualClockStop_{false};
    std::thread virtualClockThread_;
    double virtualSampleRate_ = 48000.0;
    int virtualBufferSize_ = 128;
};

}  // namespace daw::audio
