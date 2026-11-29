#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "audio/dsp/BroadcastLoudnessMeter.h"
#include "audio/dsp/ChannelAutoAligner.h"
#include "audio/dsp/ChannelDsp.h"
#include "audio/dsp/DelayLine.h"
#include "audio/io/IoPatchbay.h"
#include "core/AtomicMeters.h"
#include "plugins/InsertRack.h"
#include "recorder/MultitrackRecorder.h"

namespace daw::clink {
class CrossLinkMonitorServer;
}
namespace daw::midi {
class MidiControlEngine;
}

namespace daw::audio {

enum class SoloMode : int {
    PFL = 0,  // Pre-Fader Listen (broadcast standard: never interrupts PGM)
    AFL = 1   // After-Fader Listen (routes post-fader & post-pan to Monitor/Cue)
};

struct InputChannelParams {
    std::atomic<float> trimDb{0.0f};
    std::atomic<bool> phaseInvert{false};
    std::atomic<bool> hpfEnabled{false};
    std::atomic<float> hpfFreqHz{80.0f};
    std::atomic<int> alignDelaySamples{0};  // Per-channel time/phase alignment delay (0..4800 smp)
    std::atomic<float> pan{0.0f};
    std::atomic<float> faderDb{0.0f};
    std::atomic<bool> mute{false};
    std::atomic<bool> solo{false};
    std::atomic<bool> routeToMaster{true};
    std::atomic<uint8_t> subgroupMask{0};  // Bitmask for Subgroups 0..3
    std::array<std::atomic<float>, kNumAuxBuses> auxSendDb{};
    std::array<std::atomic<bool>, kNumAuxBuses> auxPreFader{};

    InputChannelParams() {
        for (auto& a : auxSendDb) a.store(-96.0f, std::memory_order_relaxed);
        for (auto& p : auxPreFader) p.store(false, std::memory_order_relaxed);
    }
};

struct BusChannelParams {
    std::atomic<float> faderDb{0.0f};
    std::atomic<float> pan{0.0f};
    std::atomic<bool> mute{false};
    std::atomic<bool> solo{false};
    std::atomic<bool> routeToMaster{true};
};

struct MasterBusParams {
    std::atomic<float> faderDb{0.0f};
    std::atomic<bool> mute{false};
    std::atomic<bool> dim{false};
    std::atomic<bool> safetyLimiterEnabled{true};
};

struct MonitorBusParams {
    std::atomic<float> levelDb{0.0f};
    std::atomic<bool> mute{false};
    std::atomic<bool> dim{false};
    std::atomic<bool> monoSum{false};
    std::atomic<int> soloMode{static_cast<int>(SoloMode::PFL)};
    std::atomic<int> monitorSource{static_cast<int>(OutputBusSource::MasterPgm)};
};

// Lock-free 128-channel atomic bitmask (for Mix-Minus N-1 channel exclusions up to 128 channels)
struct ChannelBitmask128 {
    std::array<std::atomic<uint64_t>, 2> words{};

    ChannelBitmask128() { clear(); }

    void clear() noexcept {
        words[0].store(0, std::memory_order_relaxed);
        words[1].store(0, std::memory_order_relaxed);
    }
    bool isSet(int ch) const noexcept {
        if (ch < 0 || ch >= kMaxMixerInputs) return false;
        const size_t w = static_cast<size_t>(ch >> 6);
        const uint64_t bit = 1ull << (ch & 63);
        return (words[w].load(std::memory_order_relaxed) & bit) != 0;
    }
    void set(int ch, bool enabled) noexcept {
        if (ch < 0 || ch >= kMaxMixerInputs) return;
        const size_t w = static_cast<size_t>(ch >> 6);
        const uint64_t bit = 1ull << (ch & 63);
        if (enabled) {
            words[w].fetch_or(bit, std::memory_order_relaxed);
        } else {
            words[w].fetch_and(~bit, std::memory_order_relaxed);
        }
    }
    uint64_t loadWord(int w) const noexcept {
        return (w == 0 || w == 1) ? words[static_cast<size_t>(w)].load(std::memory_order_relaxed) : 0ull;
    }
    void storeWord(int w, uint64_t val) noexcept {
        if (w == 0 || w == 1) words[static_cast<size_t>(w)].store(val, std::memory_order_relaxed);
    }
};

struct MixMinusBusParams {
    ChannelBitmask128 excludeMask{};  // Bitmask of input channels (0..127) excluded from N-1 feed
    std::atomic<float> faderDb{0.0f};
    std::atomic<bool> mute{false};

    // Legacy 32-bit convenience helper
    void setExcluded(int ch, bool excl) noexcept { excludeMask.set(ch, excl); }
    bool isExcluded(int ch) const noexcept { return excludeMask.isSet(ch); }
};

// Talkback destination bitmask (NEVER routed to Master PGM!)
constexpr uint8_t kTalkbackDestMonitor   = 1u << 0;
constexpr uint8_t kTalkbackDestMixMinus1 = 1u << 1;
constexpr uint8_t kTalkbackDestMixMinus2 = 1u << 2;
constexpr uint8_t kTalkbackDestAux3      = 1u << 3;
constexpr uint8_t kTalkbackDestAux4      = 1u << 4;

struct TalkbackParams {
    std::atomic<bool> active{false};
    std::atomic<int> sourceInputCh{0};  // Input channel index (0..127) tapped pre-fader for Talkback
    std::atomic<float> gainDb{0.0f};
    std::atomic<uint8_t> destMask{static_cast<uint8_t>(kTalkbackDestMonitor | kTalkbackDestMixMinus1 | kTalkbackDestMixMinus2)};
    std::atomic<bool> autoDimMonitor{true};  // Auto-dim Control Room Monitor (-20 dB) when Talkback is engaged
};

// Real-Time Broadcast Mixing Console Engine with full Insert Racks (VST3/AU),
// Sidechain Bus Routing, exact parallel PDC, and Live Low-Latency Mode.
class BroadcastMixerGraph {
public:
    BroadcastMixerGraph();

    // Must be called off the RT audio thread before audio starts.
    void prepare(double sampleRate, int maxBlockSize);

    int activeInputCount() const noexcept { return activeInputCount_.load(std::memory_order_relaxed); }
    void setActiveInputCount(int count) noexcept;

    // Lock-free parameter accessors
    InputChannelParams& inputParams(int ch) noexcept { return inputParams_[static_cast<size_t>(ch)]; }
    const InputChannelParams& inputParams(int ch) const noexcept { return inputParams_[static_cast<size_t>(ch)]; }

    BusChannelParams& subgroupParams(int sg) noexcept { return subgroupParams_[static_cast<size_t>(sg)]; }
    const BusChannelParams& subgroupParams(int sg) const noexcept { return subgroupParams_[static_cast<size_t>(sg)]; }

    BusChannelParams& auxParams(int aux) noexcept { return auxParams_[static_cast<size_t>(aux)]; }
    const BusChannelParams& auxParams(int aux) const noexcept { return auxParams_[static_cast<size_t>(aux)]; }

    MasterBusParams& masterParams() noexcept { return masterParams_; }
    const MasterBusParams& masterParams() const noexcept { return masterParams_; }

    MonitorBusParams& monitorParams() noexcept { return monitorParams_; }
    const MonitorBusParams& monitorParams() const noexcept { return monitorParams_; }

    MixMinusBusParams& mixMinusParams(int mm) noexcept { return mixMinusParams_[static_cast<size_t>(mm)]; }
    const MixMinusBusParams& mixMinusParams(int mm) const noexcept { return mixMinusParams_[static_cast<size_t>(mm)]; }

    TalkbackParams& talkbackParams() noexcept { return talkbackParams_; }
    const TalkbackParams& talkbackParams() const noexcept { return talkbackParams_; }

    // Insert Racks (VST3 / AU plugin hosting on every channel, subgroup, aux, and Master PGM)
    daw::plugins::InsertRack& inputRack(int ch) noexcept { return inputRacks_[static_cast<size_t>(ch)]; }
    const daw::plugins::InsertRack& inputRack(int ch) const noexcept { return inputRacks_[static_cast<size_t>(ch)]; }

    daw::plugins::InsertRack& subgroupRack(int sg) noexcept { return subgroupRacks_[static_cast<size_t>(sg)]; }
    const daw::plugins::InsertRack& subgroupRack(int sg) const noexcept { return subgroupRacks_[static_cast<size_t>(sg)]; }

    daw::plugins::InsertRack& auxRack(int aux) noexcept { return auxRacks_[static_cast<size_t>(aux)]; }
    const daw::plugins::InsertRack& auxRack(int aux) const noexcept { return auxRacks_[static_cast<size_t>(aux)]; }

    daw::plugins::InsertRack& masterRack() noexcept { return masterRack_; }
    const daw::plugins::InsertRack& masterRack() const noexcept { return masterRack_; }

    // Reclaims removed plugins across all racks once the RT audio thread has cycled past them.
    void reclaimRetiredPlugins(bool forceImmediate = false);
    void clearAllPlugins();

    // Attaches optional MultitrackRecorder for lock-free recording taps & Virtual Soundcheck playback.
    void setRecorder(daw::recorder::MultitrackRecorder* recorder) noexcept {
        recorder_.store(recorder, std::memory_order_release);
    }
    daw::recorder::MultitrackRecorder* recorder() const noexcept {
        return recorder_.load(std::memory_order_acquire);
    }

    // Attaches optional MidiControlEngine for lock-free sample-accurate MIDI delivery to plugins.
    void setMidiEngine(daw::midi::MidiControlEngine* midi) noexcept {
        midiEngine_.store(midi, std::memory_order_release);
    }

    // Attaches optional CrossLink Personal Monitor Bus Server for smartphone IEM feeds.
    void setMonitorServer(daw::clink::CrossLinkMonitorServer* monSrv) noexcept {
        monitorServer_.store(monSrv, std::memory_order_release);
    }
    daw::clink::CrossLinkMonitorServer* monitorServer() const noexcept {
        return monitorServer_.load(std::memory_order_acquire);
    }

    // Per-channel MIDI port filter for plugins: -1 = Off, 0 = All Ports (default), 1..16 = Port N.
    void setInputMidiPortFilter(int ch, int portFilter) noexcept {
        if (ch >= 0 && ch < kMaxMixerInputs) {
            inputMidiPortFilters_[static_cast<size_t>(ch)].store(portFilter, std::memory_order_relaxed);
        }
    }
    int inputMidiPortFilter(int ch) const noexcept {
        if (ch < 0 || ch >= kMaxMixerInputs) return -1;
        return inputMidiPortFilters_[static_cast<size_t>(ch)].load(std::memory_order_relaxed);
    }

    // PDC & Live Low-Latency Mode controls
    void setPdcEnabled(bool enabled) noexcept { pdcEnabled_.store(enabled, std::memory_order_relaxed); }
    bool isPdcEnabled() const noexcept { return pdcEnabled_.load(std::memory_order_relaxed); }

    void setLowLatencyMode(bool enabled) noexcept { lowLatencyMode_.store(enabled, std::memory_order_relaxed); }
    bool isLowLatencyMode() const noexcept { return lowLatencyMode_.load(std::memory_order_relaxed); }

    void setLowLatencyThresholdMs(float ms) noexcept {
        lowLatencyThresholdMs_.store(std::clamp(ms, 0.5f, 50.0f), std::memory_order_relaxed);
    }
    float lowLatencyThresholdMs() const noexcept { return lowLatencyThresholdMs_.load(std::memory_order_relaxed); }

    int totalPdcLatencySamples() const noexcept { return totalPdcLatencySamples_.load(std::memory_order_relaxed); }
    double totalPdcLatencyMs() const noexcept {
        return sampleRate_ > 0.0
                   ? (static_cast<double>(totalPdcLatencySamples()) / sampleRate_) * 1000.0
                   : 0.0;
    }

    // Non-RT metadata (channel names)
    void setInputName(int ch, const std::string& name);
    std::string inputName(int ch) const;
    void setSubgroupName(int sg, const std::string& name);
    std::string subgroupName(int sg) const;
    void setAuxName(int aux, const std::string& name);
    std::string auxName(int aux) const;
    void setMixMinusName(int mm, const std::string& name);
    std::string mixMinusName(int mm) const;

    // Metering (UI thread consumes at 60 Hz)
    daw::core::AtomicStereoMeter& inputMeter(int ch) noexcept { return inputMeters_[static_cast<size_t>(ch)]; }
    daw::core::AtomicStereoMeter& subgroupMeter(int sg) noexcept { return subgroupMeters_[static_cast<size_t>(sg)]; }
    daw::core::AtomicStereoMeter& auxMeter(int aux) noexcept { return auxMeters_[static_cast<size_t>(aux)]; }
    daw::core::AtomicStereoMeter& mixMinusMeter(int mm) noexcept { return mixMinusMeters_[static_cast<size_t>(mm)]; }
    daw::core::AtomicStereoMeter& masterMeter() noexcept { return masterMeter_; }
    daw::core::AtomicStereoMeter& monitorMeter() noexcept { return monitorMeter_; }

    daw::dsp::BroadcastLoudnessMeter& masterLoudnessMeter() noexcept { return masterLoudnessMeter_; }
    const daw::dsp::BroadcastLoudnessMeter& masterLoudnessMeter() const noexcept { return masterLoudnessMeter_; }

    // Audio Channel Time & Phase Auto-Synchronization (128 channels, FFT cross-correlation)
    daw::dsp::ChannelAutoAligner& autoAligner() noexcept { return autoAligner_; }
    const daw::dsp::ChannelAutoAligner& autoAligner() const noexcept { return autoAligner_; }
    void applyAutoAlignResults(const std::vector<daw::dsp::ChannelAlignMeasurement>& results,
                               bool applyPolarity = true) noexcept;
    void resetAllAlignmentDelays() noexcept;
    double sampleRate() const noexcept { return sampleRate_; }

    bool isAnySoloActive() const noexcept { return anySoloActive_.load(std::memory_order_relaxed); }
    void clearAllSolos() noexcept;
    void clearAllClips() noexcept;

    // ---- Real-Time Audio Processing (strictly lock-free & allocation-free) ----
    // Returns number of NaN/Inf runaway samples sanitized during this block.
    uint32_t processRT(const float* const* hwInputs, int numHwInputs,
                       const float* const* clRxInputs, int numClRxInputs,
                       const float* testSignal,
                       bool routeTestSignalToMaster,
                       float* const* hwOutputs, int numHwOutputs,
                       float* const* clTxOutputs, int numClTxOutputs,
                       int numSamples,
                       const PatchSnapshot& patch) noexcept;

private:
    struct InputDspState {
        daw::dsp::StereoButterworthHpf hpf;
        daw::dsp::ParamSmoother trimGain;
        daw::dsp::ParamSmoother faderGainL;
        daw::dsp::ParamSmoother faderGainR;
    };

    struct BusDspState {
        daw::dsp::ParamSmoother gainL;
        daw::dsp::ParamSmoother gainR;
    };

    struct StereoScratch {
        std::vector<float> left;
        std::vector<float> right;
        void allocate(int maxFrames) {
            left.assign(static_cast<size_t>(maxFrames), 0.0f);
            right.assign(static_cast<size_t>(maxFrames), 0.0f);
        }
        void clear(int n) noexcept {
            std::fill_n(left.data(), n, 0.0f);
            std::fill_n(right.data(), n, 0.0f);
        }
    };

    const float* resolveBusPointerRT(OutputBusSource src, uint8_t leg) const noexcept;
    static void lookupSidechainRT(void* ctx, daw::plugins::SidechainSourceType type, int index,
                                  const float*& outL, const float*& outR) noexcept;

    double sampleRate_ = 48000.0;
    int maxBlockSize_ = 2048;
    std::atomic<int> activeInputCount_{kDefaultMixerInputs};
    std::atomic<bool> anySoloActive_{false};
    std::atomic<daw::recorder::MultitrackRecorder*> recorder_{nullptr};
    std::atomic<daw::midi::MidiControlEngine*> midiEngine_{nullptr};
    std::atomic<daw::clink::CrossLinkMonitorServer*> monitorServer_{nullptr};
    std::array<std::atomic<int>, kMaxMixerInputs> inputMidiPortFilters_{};
    std::array<juce::MidiBuffer, kMaxMixerInputs> channelMidiBufs_{};

    // PDC & Low-Latency controls
    std::atomic<bool> pdcEnabled_{true};
    std::atomic<bool> lowLatencyMode_{false};
    std::atomic<float> lowLatencyThresholdMs_{4.0f};
    std::atomic<int> totalPdcLatencySamples_{0};

    std::array<InputChannelParams, kMaxMixerInputs> inputParams_{};
    std::array<BusChannelParams, kNumSubgroups> subgroupParams_{};
    std::array<BusChannelParams, kNumAuxBuses> auxParams_{};
    MasterBusParams masterParams_{};
    MonitorBusParams monitorParams_{};
    std::array<MixMinusBusParams, kNumMixMinusBuses> mixMinusParams_{};
    TalkbackParams talkbackParams_{};

    std::array<InputDspState, kMaxMixerInputs> inputDsp_{};
    std::array<BusDspState, kNumSubgroups> subgroupDsp_{};
    std::array<BusDspState, kNumAuxBuses> auxDsp_{};
    std::array<daw::dsp::ParamSmoother, kNumMixMinusBuses> mixMinusGainSmoothers_{};
    daw::dsp::ParamSmoother talkbackGainSmoother_{};
    daw::dsp::ParamSmoother masterGainSmoother_{};
    daw::dsp::ParamSmoother monitorGainSmoother_{};

    // Insert Racks & PDC Delay Lines
    std::array<daw::plugins::InsertRack, kMaxMixerInputs> inputRacks_{};
    std::array<daw::plugins::InsertRack, kNumSubgroups> subgroupRacks_{};
    std::array<daw::plugins::InsertRack, kNumAuxBuses> auxRacks_{};
    daw::plugins::InsertRack masterRack_{};

    std::array<daw::dsp::StereoDelayLine, kMaxMixerInputs> inputPdcDelay_{};
    std::array<daw::dsp::StereoDelayLine, kMaxMixerInputs> inputAlignDelay_{};
    std::array<daw::dsp::StereoDelayLine, kNumSubgroups> subgroupPdcDelay_{};
    std::array<daw::dsp::StereoDelayLine, kNumAuxBuses> auxPdcDelay_{};
    daw::dsp::StereoDelayLine directMasterPdcDelay_{};
    daw::dsp::ChannelAutoAligner autoAligner_{};

    // Pre-allocated RT working buffers
    std::array<StereoScratch, kMaxMixerInputs> sidechainInputBufs_{};
    std::array<StereoScratch, kMaxMixerInputs> directOutBufs_{};
    std::array<StereoScratch, kNumSubgroups> subgroupBufs_{};
    std::array<StereoScratch, kNumAuxBuses> auxBufs_{};
    std::array<StereoScratch, kNumMixMinusBuses> mixMinusBufs_{};
    std::vector<float> talkbackScratch_;
    std::array<const float*, kMaxCrossLinkIoChannels> monitorTapPtrs_{};
    StereoScratch directMasterSumBuf_{};
    StereoScratch masterBuf_{};
    StereoScratch monitorBuf_{};
    StereoScratch soloBusBuf_{};
    StereoScratch chPreFaderBuf_{};

    std::array<daw::core::AtomicStereoMeter, kMaxMixerInputs> inputMeters_{};
    std::array<daw::core::AtomicStereoMeter, kNumSubgroups> subgroupMeters_{};
    std::array<daw::core::AtomicStereoMeter, kNumAuxBuses> auxMeters_{};
    std::array<daw::core::AtomicStereoMeter, kNumMixMinusBuses> mixMinusMeters_{};
    daw::core::AtomicStereoMeter masterMeter_{};
    daw::core::AtomicStereoMeter monitorMeter_{};
    daw::dsp::BroadcastLoudnessMeter masterLoudnessMeter_{};

    mutable std::mutex nameMu_;
    std::array<std::string, kMaxMixerInputs> inputNames_{};
    std::array<std::string, kNumSubgroups> subgroupNames_{};
    std::array<std::string, kNumAuxBuses> auxNames_{};
    std::array<std::string, kNumMixMinusBuses> mixMinusNames_{};
};

}  // namespace daw::audio
