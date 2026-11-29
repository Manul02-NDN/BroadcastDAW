#include "audio/io/IoPatchbay.h"

#include <algorithm>
#include <fstream>
#include <utility>

namespace daw::audio {

IoPatchbay::IoPatchbay() {
    resetToDefaults();
}

void IoPatchbay::resetToDefaults() {
    std::lock_guard<std::mutex> lk(editMu_);

    staging_ = PatchSnapshot{};
    staging_.hwInputEnabled.fill(1);
    staging_.hwOutputEnabled.fill(1);

    for (int i = 0; i < kMaxHwChannels; ++i) {
        hwInAliases_[static_cast<size_t>(i)] = "HW In " + std::to_string(i + 1);
        hwOutAliases_[static_cast<size_t>(i)] = "HW Out " + std::to_string(i + 1);
    }
    for (int i = 0; i < kMaxCrossLinkIoChannels; ++i) {
        clRxAliases_[static_cast<size_t>(i)] = "CL RX " + std::to_string(i + 1);
        clTxAliases_[static_cast<size_t>(i)] = "CL TX " + std::to_string(i + 1);
    }

    // Default mixer input mapping:
    //  Ch 1..8  -> Hardware In 1..8 (Mono)
    //  Ch 9..16 -> CrossLink RX 1..8 (Mono) — ready for immediate AoIP mixing!
    for (int ch = 0; ch < kMaxMixerInputs; ++ch) {
        InputPatchEntry entry{};
        if (ch < 8) {
            entry.sourceType = InputSourceType::Hardware;
            entry.leftChannel = static_cast<int16_t>(ch);
            entry.rightChannel = -1;
            entry.stereo = false;
        } else if (ch < 16) {
            entry.sourceType = InputSourceType::CrossLinkRx;
            entry.leftChannel = static_cast<int16_t>(ch - 8);
            entry.rightChannel = -1;
            entry.stereo = false;
        } else {
            entry.sourceType = InputSourceType::None;
            entry.leftChannel = 0;
            entry.rightChannel = -1;
            entry.stereo = false;
        }
        staging_.mixerInputs[static_cast<size_t>(ch)] = entry;
    }

    // Default 1-to-Many output matrix:
    //  HW Out 1-2   <- Master Broadcast PGM (L/R)
    //  HW Out 3-4   <- Monitor / Cue Bus (L/R)
    //  CL TX 1-2    <- Master Broadcast PGM (L/R)
    //  CL TX 3-4    <- Monitor / Cue Bus (L/R)
    //  CL TX 5-6    <- Subgroup 1 (L/R)
    //  CL TX 7-8    <- Subgroup 2 (L/R)
    staging_.hwOutputs[0] = {OutputBusSource::MasterPgm, 0, true};
    staging_.hwOutputs[1] = {OutputBusSource::MasterPgm, 1, true};
    staging_.hwOutputs[2] = {OutputBusSource::MonitorCue, 0, true};
    staging_.hwOutputs[3] = {OutputBusSource::MonitorCue, 1, true};

    staging_.clTxOutputs[0] = {OutputBusSource::MasterPgm, 0, true};
    staging_.clTxOutputs[1] = {OutputBusSource::MasterPgm, 1, true};
    staging_.clTxOutputs[2] = {OutputBusSource::MonitorCue, 0, true};
    staging_.clTxOutputs[3] = {OutputBusSource::MonitorCue, 1, true};
    staging_.clTxOutputs[4] = {OutputBusSource::Subgroup1, 0, true};
    staging_.clTxOutputs[5] = {OutputBusSource::Subgroup1, 1, true};
    staging_.clTxOutputs[6] = {OutputBusSource::Subgroup2, 0, true};
    staging_.clTxOutputs[7] = {OutputBusSource::Subgroup2, 1, true};

    // Initialize all 3 triple-buffer slots synchronously
    slots_[0] = staging_;
    slots_[1] = staging_;
    slots_[2] = staging_;
    writeSlot_ = 1;
    readySlot_.store(0, std::memory_order_release);
    rtSlot_ = 2;
    hasNewSnapshot_.store(true, std::memory_order_release);
}

void IoPatchbay::publishLocked() {
    slots_[static_cast<size_t>(writeSlot_)] = staging_;
    writeSlot_ = readySlot_.exchange(writeSlot_, std::memory_order_acq_rel);
    hasNewSnapshot_.store(true, std::memory_order_release);
}

const PatchSnapshot& IoPatchbay::acquireSnapshotRT() noexcept {
    if (hasNewSnapshot_.exchange(false, std::memory_order_acquire)) {
        rtSlot_ = readySlot_.exchange(rtSlot_, std::memory_order_acq_rel);
    }
    return slots_[static_cast<size_t>(rtSlot_)];
}

void IoPatchbay::setMixerInputPatch(int mixerChannel, const InputPatchEntry& entry) {
    if (mixerChannel < 0 || mixerChannel >= kMaxMixerInputs) return;
    std::lock_guard<std::mutex> lk(editMu_);
    const int16_t maxSrcCh = (entry.sourceType == InputSourceType::CrossLinkRx)
                                 ? static_cast<int16_t>(kMaxCrossLinkIoChannels - 1)
                                 : static_cast<int16_t>(kMaxHwChannels - 1);
    InputPatchEntry clamped = entry;
    clamped.leftChannel = std::clamp<int16_t>(clamped.leftChannel, 0, maxSrcCh);
    if (clamped.stereo) {
        clamped.rightChannel = std::clamp<int16_t>(clamped.rightChannel, 0, maxSrcCh);
    } else {
        clamped.rightChannel = -1;
    }
    staging_.mixerInputs[static_cast<size_t>(mixerChannel)] = clamped;
    publishLocked();
}

InputPatchEntry IoPatchbay::getMixerInputPatch(int mixerChannel) const {
    if (mixerChannel < 0 || mixerChannel >= kMaxMixerInputs) return {};
    std::lock_guard<std::mutex> lk(editMu_);
    return staging_.mixerInputs[static_cast<size_t>(mixerChannel)];
}

void IoPatchbay::setHardwareOutputRoute(int hwOutChannel, const OutputRouteEntry& entry) {
    if (hwOutChannel < 0 || hwOutChannel >= kMaxHwChannels) return;
    std::lock_guard<std::mutex> lk(editMu_);
    staging_.hwOutputs[static_cast<size_t>(hwOutChannel)] = entry;
    publishLocked();
}

OutputRouteEntry IoPatchbay::getHardwareOutputRoute(int hwOutChannel) const {
    if (hwOutChannel < 0 || hwOutChannel >= kMaxHwChannels) return {};
    std::lock_guard<std::mutex> lk(editMu_);
    return staging_.hwOutputs[static_cast<size_t>(hwOutChannel)];
}

void IoPatchbay::setCrossLinkTxRoute(int clTxChannel, const OutputRouteEntry& entry) {
    if (clTxChannel < 0 || clTxChannel >= kMaxCrossLinkIoChannels) return;
    std::lock_guard<std::mutex> lk(editMu_);
    staging_.clTxOutputs[static_cast<size_t>(clTxChannel)] = entry;
    publishLocked();
}

OutputRouteEntry IoPatchbay::getCrossLinkTxRoute(int clTxChannel) const {
    if (clTxChannel < 0 || clTxChannel >= kMaxCrossLinkIoChannels) return {};
    std::lock_guard<std::mutex> lk(editMu_);
    return staging_.clTxOutputs[static_cast<size_t>(clTxChannel)];
}

void IoPatchbay::routeStereoBusToHardware(OutputBusSource bus, int leftHwOut, int rightHwOut) {
    std::lock_guard<std::mutex> lk(editMu_);
    if (leftHwOut >= 0 && leftHwOut < kMaxHwChannels) {
        staging_.hwOutputs[static_cast<size_t>(leftHwOut)] = {bus, 0, true};
    }
    if (rightHwOut >= 0 && rightHwOut < kMaxHwChannels) {
        staging_.hwOutputs[static_cast<size_t>(rightHwOut)] = {bus, 1, true};
    }
    publishLocked();
}

void IoPatchbay::routeStereoBusToCrossLinkTx(OutputBusSource bus, int leftClTx, int rightClTx) {
    std::lock_guard<std::mutex> lk(editMu_);
    if (leftClTx >= 0 && leftClTx < kMaxCrossLinkIoChannels) {
        staging_.clTxOutputs[static_cast<size_t>(leftClTx)] = {bus, 0, true};
    }
    if (rightClTx >= 0 && rightClTx < kMaxCrossLinkIoChannels) {
        staging_.clTxOutputs[static_cast<size_t>(rightClTx)] = {bus, 1, true};
    }
    publishLocked();
}

void IoPatchbay::autoPatchDiagonalInputs(int startMixerCh, int count, InputSourceType srcType,
                                         int startSrcCh, bool stereoPairs) {
    if (count <= 0) return;
    std::lock_guard<std::mutex> lk(editMu_);
    const int maxSrc = (srcType == InputSourceType::CrossLinkRx) ? kMaxCrossLinkIoChannels : kMaxHwChannels;
    for (int i = 0; i < count; ++i) {
        const int dstCh = startMixerCh + i;
        if (dstCh < 0 || dstCh >= kMaxMixerInputs) break;
        const int srcL = startSrcCh + (stereoPairs ? (i * 2) : i);
        if (srcL < 0 || srcL >= maxSrc) {
            staging_.mixerInputs[static_cast<size_t>(dstCh)] = InputPatchEntry{};
            continue;
        }
        InputPatchEntry e{};
        e.sourceType = srcType;
        e.leftChannel = static_cast<int16_t>(srcL);
        if (stereoPairs && srcL + 1 < maxSrc) {
            e.stereo = true;
            e.rightChannel = static_cast<int16_t>(srcL + 1);
        } else {
            e.stereo = false;
            e.rightChannel = -1;
        }
        staging_.mixerInputs[static_cast<size_t>(dstCh)] = e;
    }
    publishLocked();
}

void IoPatchbay::clearMixerInputRange(int startMixerCh, int count) {
    if (count <= 0) return;
    std::lock_guard<std::mutex> lk(editMu_);
    for (int i = 0; i < count; ++i) {
        const int ch = startMixerCh + i;
        if (ch >= 0 && ch < kMaxMixerInputs) {
            staging_.mixerInputs[static_cast<size_t>(ch)] = InputPatchEntry{};
        }
    }
    publishLocked();
}

void IoPatchbay::clearHardwareOutputsRange(int startOutCh, int count) {
    if (count <= 0) return;
    std::lock_guard<std::mutex> lk(editMu_);
    for (int i = 0; i < count; ++i) {
        const int ch = startOutCh + i;
        if (ch >= 0 && ch < kMaxHwChannels) {
            staging_.hwOutputs[static_cast<size_t>(ch)] = OutputRouteEntry{};
        }
    }
    publishLocked();
}

void IoPatchbay::clearCrossLinkTxRange(int startOutCh, int count) {
    if (count <= 0) return;
    std::lock_guard<std::mutex> lk(editMu_);
    for (int i = 0; i < count; ++i) {
        const int ch = startOutCh + i;
        if (ch >= 0 && ch < kMaxCrossLinkIoChannels) {
            staging_.clTxOutputs[static_cast<size_t>(ch)] = OutputRouteEntry{};
        }
    }
    publishLocked();
}

void IoPatchbay::setHardwareInputEnabled(int ch, bool enabled) {
    if (ch < 0 || ch >= kMaxHwChannels) return;
    std::lock_guard<std::mutex> lk(editMu_);
    staging_.hwInputEnabled[static_cast<size_t>(ch)] = enabled ? 1 : 0;
    publishLocked();
}

bool IoPatchbay::isHardwareInputEnabled(int ch) const {
    if (ch < 0 || ch >= kMaxHwChannels) return false;
    std::lock_guard<std::mutex> lk(editMu_);
    return staging_.hwInputEnabled[static_cast<size_t>(ch)] != 0;
}

void IoPatchbay::setHardwareOutputEnabled(int ch, bool enabled) {
    if (ch < 0 || ch >= kMaxHwChannels) return;
    std::lock_guard<std::mutex> lk(editMu_);
    staging_.hwOutputEnabled[static_cast<size_t>(ch)] = enabled ? 1 : 0;
    publishLocked();
}

bool IoPatchbay::isHardwareOutputEnabled(int ch) const {
    if (ch < 0 || ch >= kMaxHwChannels) return false;
    std::lock_guard<std::mutex> lk(editMu_);
    return staging_.hwOutputEnabled[static_cast<size_t>(ch)] != 0;
}

void IoPatchbay::setHardwareInputAlias(int ch, const std::string& alias) {
    if (ch < 0 || ch >= kMaxHwChannels) return;
    std::lock_guard<std::mutex> lk(editMu_);
    hwInAliases_[static_cast<size_t>(ch)] = alias;
}

std::string IoPatchbay::hardwareInputAlias(int ch) const {
    if (ch < 0 || ch >= kMaxHwChannels) return {};
    std::lock_guard<std::mutex> lk(editMu_);
    return hwInAliases_[static_cast<size_t>(ch)];
}

void IoPatchbay::setHardwareOutputAlias(int ch, const std::string& alias) {
    if (ch < 0 || ch >= kMaxHwChannels) return;
    std::lock_guard<std::mutex> lk(editMu_);
    hwOutAliases_[static_cast<size_t>(ch)] = alias;
}

std::string IoPatchbay::hardwareOutputAlias(int ch) const {
    if (ch < 0 || ch >= kMaxHwChannels) return {};
    std::lock_guard<std::mutex> lk(editMu_);
    return hwOutAliases_[static_cast<size_t>(ch)];
}

void IoPatchbay::setCrossLinkRxAlias(int ch, const std::string& alias) {
    if (ch < 0 || ch >= kMaxCrossLinkIoChannels) return;
    std::lock_guard<std::mutex> lk(editMu_);
    clRxAliases_[static_cast<size_t>(ch)] = alias;
}

std::string IoPatchbay::crossLinkRxAlias(int ch) const {
    if (ch < 0 || ch >= kMaxCrossLinkIoChannels) return {};
    std::lock_guard<std::mutex> lk(editMu_);
    return clRxAliases_[static_cast<size_t>(ch)];
}

void IoPatchbay::setCrossLinkTxAlias(int ch, const std::string& alias) {
    if (ch < 0 || ch >= kMaxCrossLinkIoChannels) return;
    std::lock_guard<std::mutex> lk(editMu_);
    clTxAliases_[static_cast<size_t>(ch)] = alias;
}

std::string IoPatchbay::crossLinkTxAlias(int ch) const {
    if (ch < 0 || ch >= kMaxCrossLinkIoChannels) return {};
    std::lock_guard<std::mutex> lk(editMu_);
    return clTxAliases_[static_cast<size_t>(ch)];
}

nlohmann::json IoPatchbay::toJson() const {
    std::lock_guard<std::mutex> lk(editMu_);
    nlohmann::json j;
    j["version"] = 1;

    auto& inArr = j["mixerInputs"];
    inArr = nlohmann::json::array();
    for (int i = 0; i < kMaxMixerInputs; ++i) {
        const auto& e = staging_.mixerInputs[static_cast<size_t>(i)];
        inArr.push_back({
            {"sourceType", static_cast<int>(e.sourceType)},
            {"leftChannel", e.leftChannel},
            {"rightChannel", e.rightChannel},
            {"stereo", e.stereo}
        });
    }

    auto& hwOutArr = j["hwOutputs"];
    hwOutArr = nlohmann::json::array();
    for (int i = 0; i < kMaxHwChannels; ++i) {
        const auto& e = staging_.hwOutputs[static_cast<size_t>(i)];
        hwOutArr.push_back({
            {"bus", static_cast<int>(e.bus)},
            {"leg", e.leg},
            {"enabled", e.enabled}
        });
    }

    auto& clTxArr = j["clTxOutputs"];
    clTxArr = nlohmann::json::array();
    for (int i = 0; i < kMaxCrossLinkIoChannels; ++i) {
        const auto& e = staging_.clTxOutputs[static_cast<size_t>(i)];
        clTxArr.push_back({
            {"bus", static_cast<int>(e.bus)},
            {"leg", e.leg},
            {"enabled", e.enabled}
        });
    }

    j["hwInputEnabled"] = std::vector<uint8_t>(staging_.hwInputEnabled.begin(), staging_.hwInputEnabled.end());
    j["hwOutputEnabled"] = std::vector<uint8_t>(staging_.hwOutputEnabled.begin(), staging_.hwOutputEnabled.end());
    j["hwInAliases"] = std::vector<std::string>(hwInAliases_.begin(), hwInAliases_.end());
    j["hwOutAliases"] = std::vector<std::string>(hwOutAliases_.begin(), hwOutAliases_.end());
    j["clRxAliases"] = std::vector<std::string>(clRxAliases_.begin(), clRxAliases_.end());
    j["clTxAliases"] = std::vector<std::string>(clTxAliases_.begin(), clTxAliases_.end());
    return j;
}

bool IoPatchbay::fromJson(const nlohmann::json& j) {
    if (!j.is_object()) return false;
    std::lock_guard<std::mutex> lk(editMu_);

    if (j.contains("mixerInputs") && j["mixerInputs"].is_array()) {
        const auto& arr = j["mixerInputs"];
        const size_t n = std::min<size_t>(arr.size(), kMaxMixerInputs);
        for (size_t i = 0; i < n; ++i) {
            InputPatchEntry e{};
            e.sourceType = static_cast<InputSourceType>(arr[i].value("sourceType", 0));
            e.leftChannel = static_cast<int16_t>(std::clamp(arr[i].value("leftChannel", 0), 0, kMaxHwChannels - 1));
            e.stereo = arr[i].value("stereo", false);
            e.rightChannel = e.stereo
                                 ? static_cast<int16_t>(std::clamp(arr[i].value("rightChannel", 1), 0, kMaxHwChannels - 1))
                                 : -1;
            staging_.mixerInputs[i] = e;
        }
    }

    if (j.contains("hwOutputs") && j["hwOutputs"].is_array()) {
        const auto& arr = j["hwOutputs"];
        const size_t n = std::min<size_t>(arr.size(), kMaxHwChannels);
        for (size_t i = 0; i < n; ++i) {
            OutputRouteEntry e{};
            e.bus = static_cast<OutputBusSource>(arr[i].value("bus", 0));
            e.leg = static_cast<uint8_t>(arr[i].value("leg", 0) & 1);
            e.enabled = arr[i].value("enabled", true);
            staging_.hwOutputs[i] = e;
        }
    }

    if (j.contains("clTxOutputs") && j["clTxOutputs"].is_array()) {
        const auto& arr = j["clTxOutputs"];
        const size_t n = std::min<size_t>(arr.size(), kMaxCrossLinkIoChannels);
        for (size_t i = 0; i < n; ++i) {
            OutputRouteEntry e{};
            e.bus = static_cast<OutputBusSource>(arr[i].value("bus", 0));
            e.leg = static_cast<uint8_t>(arr[i].value("leg", 0) & 1);
            e.enabled = arr[i].value("enabled", true);
            staging_.clTxOutputs[i] = e;
        }
    }

    if (j.contains("hwInputEnabled") && j["hwInputEnabled"].is_array()) {
        const auto& arr = j["hwInputEnabled"];
        for (size_t i = 0; i < std::min<size_t>(arr.size(), kMaxHwChannels); ++i) {
            staging_.hwInputEnabled[i] = arr[i].get<int>() ? 1 : 0;
        }
    }
    if (j.contains("hwOutputEnabled") && j["hwOutputEnabled"].is_array()) {
        const auto& arr = j["hwOutputEnabled"];
        for (size_t i = 0; i < std::min<size_t>(arr.size(), kMaxHwChannels); ++i) {
            staging_.hwOutputEnabled[i] = arr[i].get<int>() ? 1 : 0;
        }
    }

    auto loadAliases = [&](const char* key, auto& target) {
        if (j.contains(key) && j[key].is_array()) {
            const auto& arr = j[key];
            for (size_t i = 0; i < std::min<size_t>(arr.size(), target.size()); ++i) {
                if (arr[i].is_string()) target[i] = arr[i].get<std::string>();
            }
        }
    };
    loadAliases("hwInAliases", hwInAliases_);
    loadAliases("hwOutAliases", hwOutAliases_);
    loadAliases("clRxAliases", clRxAliases_);
    loadAliases("clTxAliases", clTxAliases_);

    publishLocked();
    return true;
}

bool IoPatchbay::saveProfileToFile(const std::string& path) const {
    std::ofstream ofs(path);
    if (!ofs.is_open()) return false;
    ofs << toJson().dump(2);
    return ofs.good();
}

bool IoPatchbay::loadProfileFromFile(const std::string& path) {
    std::ifstream ifs(path);
    if (!ifs.is_open()) return false;
    try {
        nlohmann::json j;
        ifs >> j;
        return fromJson(j);
    } catch (...) {
        return false;
    }
}

std::string IoPatchbay::busSourceDisplayName(OutputBusSource src) {
    switch (src) {
        case OutputBusSource::None:       return "Off";
        case OutputBusSource::MasterPgm:  return "Master PGM";
        case OutputBusSource::MonitorCue: return "Monitor / Cue";
        case OutputBusSource::Subgroup1:  return "Subgroup 1";
        case OutputBusSource::Subgroup2:  return "Subgroup 2";
        case OutputBusSource::Subgroup3:  return "Subgroup 3";
        case OutputBusSource::Subgroup4:  return "Subgroup 4";
        case OutputBusSource::Aux1:       return "Aux 1";
        case OutputBusSource::Aux2:       return "Aux 2";
        case OutputBusSource::Aux3:       return "Aux 3";
        case OutputBusSource::Aux4:       return "Aux 4";
        case OutputBusSource::MixMinus1:  return "Mix-Minus 1 (N-1)";
        case OutputBusSource::MixMinus2:  return "Mix-Minus 2 (N-1)";
        default:
            if (isDirectInputSource(src)) {
                return "Direct Ch " + std::to_string(directInputIndex(src) + 1);
            }
            return "Unknown";
    }
}

}  // namespace daw::audio
