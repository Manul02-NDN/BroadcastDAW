#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace daw::audio {

constexpr int kMaxHwChannels = 128;
constexpr int kMaxCrossLinkIoChannels = 64;
constexpr int kMaxMixerInputs = 128;
constexpr int kDefaultMixerInputs = 16;
constexpr int kNumSubgroups = 4;
constexpr int kNumAuxBuses = 4;
constexpr int kNumMixMinusBuses = 2;

enum class InputSourceType : uint8_t {
    None = 0,
    Hardware = 1,
    CrossLinkRx = 2,
    TestGenerator = 3
};

struct InputPatchEntry {
    InputSourceType sourceType = InputSourceType::None;
    int16_t leftChannel = 0;    // 0..127 (HW) or 0..63 (CrossLink RX)
    int16_t rightChannel = -1;  // -1 when mono
    bool stereo = false;
};

enum class OutputBusSource : uint16_t {
    None = 0,
    MasterPgm = 1,
    MonitorCue = 2,
    Subgroup1 = 3,
    Subgroup2 = 4,
    Subgroup3 = 5,
    Subgroup4 = 6,
    Aux1 = 7,
    Aux2 = 8,
    Aux3 = 9,
    Aux4 = 10,
    MixMinus1 = 11,
    MixMinus2 = 12,
    DirectInputBase = 20  // 20 + inputIndex (0..127)
};

inline OutputBusSource makeDirectInputSource(int inputIndex) noexcept {
    return static_cast<OutputBusSource>(static_cast<int>(OutputBusSource::DirectInputBase) + inputIndex);
}

inline bool isDirectInputSource(OutputBusSource src) noexcept {
    const int v = static_cast<int>(src);
    return v >= static_cast<int>(OutputBusSource::DirectInputBase) &&
           v < static_cast<int>(OutputBusSource::DirectInputBase) + kMaxMixerInputs;
}

inline int directInputIndex(OutputBusSource src) noexcept {
    return static_cast<int>(src) - static_cast<int>(OutputBusSource::DirectInputBase);
}

struct OutputRouteEntry {
    OutputBusSource bus = OutputBusSource::None;
    uint8_t leg = 0;  // 0 = Left/Mono, 1 = Right
    bool enabled = true;
};

// Lock-free POD routing snapshot consumed by the RT audio thread.
struct PatchSnapshot {
    std::array<InputPatchEntry, kMaxMixerInputs> mixerInputs{};
    std::array<OutputRouteEntry, kMaxHwChannels> hwOutputs{};
    std::array<OutputRouteEntry, kMaxCrossLinkIoChannels> clTxOutputs{};
    std::array<uint8_t, kMaxHwChannels> hwInputEnabled{};
    std::array<uint8_t, kMaxHwChannels> hwOutputEnabled{};
};

// Unified I/O Patchbay managing Hardware I/O + CrossLink AoIP RX/TX (64x64) + 1-to-Many Output Matrix.
// Uses atomic triple-buffering so UI edits publish cleanly with zero locks on the RT audio thread.
class IoPatchbay {
public:
    IoPatchbay();

    void resetToDefaults();

    // ---- Mixer Input Patching (non-RT) ----
    void setMixerInputPatch(int mixerChannel, const InputPatchEntry& entry);
    InputPatchEntry getMixerInputPatch(int mixerChannel) const;

    // ---- 1-to-Many Output Routing (non-RT) ----
    void setHardwareOutputRoute(int hwOutChannel, const OutputRouteEntry& entry);
    OutputRouteEntry getHardwareOutputRoute(int hwOutChannel) const;

    void setCrossLinkTxRoute(int clTxChannel, const OutputRouteEntry& entry);
    OutputRouteEntry getCrossLinkTxRoute(int clTxChannel) const;

    // Convenience stereo pair routing & batch matrix helpers
    void routeStereoBusToHardware(OutputBusSource bus, int leftHwOut, int rightHwOut);
    void routeStereoBusToCrossLinkTx(OutputBusSource bus, int leftClTx, int rightClTx);
    void autoPatchDiagonalInputs(int startMixerCh, int count, InputSourceType srcType,
                                 int startSrcCh, bool stereoPairs = false);
    void clearMixerInputRange(int startMixerCh, int count);
    void clearHardwareOutputsRange(int startOutCh, int count);
    void clearCrossLinkTxRange(int startOutCh, int count);

    // ---- Hardware Physical Port Enable & Human-Readable Aliases (non-RT) ----
    void setHardwareInputEnabled(int ch, bool enabled);
    bool isHardwareInputEnabled(int ch) const;
    void setHardwareOutputEnabled(int ch, bool enabled);
    bool isHardwareOutputEnabled(int ch) const;

    void setHardwareInputAlias(int ch, const std::string& alias);
    std::string hardwareInputAlias(int ch) const;
    void setHardwareOutputAlias(int ch, const std::string& alias);
    std::string hardwareOutputAlias(int ch) const;

    void setCrossLinkRxAlias(int ch, const std::string& alias);
    std::string crossLinkRxAlias(int ch) const;
    void setCrossLinkTxAlias(int ch, const std::string& alias);
    std::string crossLinkTxAlias(int ch) const;

    // ---- Real-Time Audio Thread Access (100% lock-free) ----
    const PatchSnapshot& acquireSnapshotRT() noexcept;

    // ---- JSON I/O Profile Serialization ----
    nlohmann::json toJson() const;
    bool fromJson(const nlohmann::json& j);
    bool saveProfileToFile(const std::string& path) const;
    bool loadProfileFromFile(const std::string& path);

    static std::string busSourceDisplayName(OutputBusSource src);

private:
    void publishLocked();

    mutable std::mutex editMu_;
    PatchSnapshot staging_{};

    // Triple-buffer slots for lock-free RT consumption (never reallocated)
    std::array<PatchSnapshot, 3> slots_{};
    int writeSlot_ = 1;
    std::atomic<int> readySlot_{0};
    std::atomic<bool> hasNewSnapshot_{false};
    int rtSlot_ = 2;

    std::array<std::string, kMaxHwChannels> hwInAliases_{};
    std::array<std::string, kMaxHwChannels> hwOutAliases_{};
    std::array<std::string, kMaxCrossLinkIoChannels> clRxAliases_{};
    std::array<std::string, kMaxCrossLinkIoChannels> clTxAliases_{};
};

}  // namespace daw::audio
