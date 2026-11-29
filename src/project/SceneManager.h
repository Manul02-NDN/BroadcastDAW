#pragma once

#include <array>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "audio/io/IoPatchbay.h"
#include "audio/mixer/BroadcastMixerGraph.h"
#include "crosslink/CrossLinkEngine.h"

namespace daw::project {

struct SceneRecallSafe {
    std::array<bool, daw::audio::kMaxMixerInputs> inputSafe{};
    bool masterSafe = false;
    bool pluginsSafe = false;
    bool routingSafe = false;  // Protects subgroupMask, routeToMaster, auxPreFader, Mix-Minus exclude masks
};

struct SavedPluginSlotState {
    int slotIndex = 0;
    std::string pluginKey;
    bool bypassed = false;
    float wetDryMix = 1.0f;
    std::string stateBase64;
};

struct SavedInputChannelState {
    float trimDb = 0.0f;
    bool phaseInvert = false;
    bool hpfEnabled = false;
    float hpfFreqHz = 80.0f;
    int alignDelaySamples = 0;
    float pan = 0.0f;
    float faderDb = 0.0f;
    bool mute = false;
    bool routeToMaster = true;
    uint8_t subgroupMask = 0;
    std::array<float, daw::audio::kNumAuxBuses> auxSendDb{{-96.0f, -96.0f, -96.0f, -96.0f}};
    std::array<bool, daw::audio::kNumAuxBuses> auxPreFader{{false, false, false, false}};
    std::vector<SavedPluginSlotState> pluginSlots;
};

struct SavedBusState {
    float faderDb = 0.0f;
    float pan = 0.0f;
    bool mute = false;
    bool routeToMaster = true;
    std::vector<SavedPluginSlotState> pluginSlots;
};

struct SavedMixMinusState {
    uint64_t excludeMaskLo = 0;
    uint64_t excludeMaskHi = 0;
    float faderDb = 0.0f;
    bool mute = false;
};

struct BroadcastScene {
    std::string name;
    int presetId = 0;
    std::array<SavedInputChannelState, daw::audio::kMaxMixerInputs> inputs{};
    std::array<SavedBusState, daw::audio::kNumSubgroups> subgroups{};
    std::array<SavedBusState, daw::audio::kNumAuxBuses> auxes{};
    std::array<SavedMixMinusState, daw::audio::kNumMixMinusBuses> mixMinus{};
    float masterFaderDb = 0.0f;
    bool masterMute = false;
    bool masterDim = false;
    bool masterLimiter = true;
    std::vector<SavedPluginSlotState> masterPlugins;
};

// Broadcast Scene / Snapshot Manager with per-channel, Master, Plugins, and Routing Recall Safe,
// plus automatic CrossLink ControlSync state propagation across studio nodes.
class SceneManager {
public:
    int captureScene(const std::string& name, const daw::audio::BroadcastMixerGraph& mixer);
    bool overwriteScene(int index, const daw::audio::BroadcastMixerGraph& mixer);
    bool recallScene(int index,
                     daw::audio::BroadcastMixerGraph& mixer,
                     daw::clink::CrossLinkEngine* crossLink = nullptr);
    bool removeScene(int index);
    void clear();

    int sceneCount() const;
    int activeSceneIndex() const;
    std::string sceneName(int index) const;
    std::vector<BroadcastScene> scenes() const;

    void setRecallSafe(const SceneRecallSafe& safe);
    SceneRecallSafe recallSafe() const;

    nlohmann::json toJson() const;
    bool fromJson(const nlohmann::json& j);

private:
    static std::vector<SavedPluginSlotState> captureRack(const daw::plugins::InsertRack& rack);
    static void recallRack(const std::vector<SavedPluginSlotState>& saved, daw::plugins::InsertRack& rack);
    static BroadcastScene snapshotMixer(const std::string& name, int presetId,
                                        const daw::audio::BroadcastMixerGraph& mixer);

    mutable std::mutex mu_;
    std::vector<BroadcastScene> scenes_;
    SceneRecallSafe recallSafe_{};
    int activeSceneIndex_ = -1;
    uint64_t controlSyncRevision_ = 1;
};

}  // namespace daw::project
