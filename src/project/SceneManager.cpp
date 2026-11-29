#include "project/SceneManager.h"

#include <algorithm>
#include <cmath>

#include "plugins/PluginHostManager.h"

namespace daw::project {

namespace {

nlohmann::json pluginSlotsToJson(const std::vector<SavedPluginSlotState>& slots) {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& s : slots) {
        arr.push_back({
            {"slot", s.slotIndex},
            {"pluginKey", s.pluginKey},
            {"bypassed", s.bypassed},
            {"wetDry", s.wetDryMix},
            {"stateB64", s.stateBase64},
        });
    }
    return arr;
}

std::vector<SavedPluginSlotState> pluginSlotsFromJson(const nlohmann::json& arr) {
    std::vector<SavedPluginSlotState> out;
    if (!arr.is_array()) return out;
    for (const auto& item : arr) {
        if (!item.is_object()) continue;
        SavedPluginSlotState s;
        s.slotIndex = item.value("slot", 0);
        s.pluginKey = item.value("pluginKey", std::string{});
        s.bypassed = item.value("bypassed", false);
        s.wetDryMix = item.value("wetDry", 1.0f);
        s.stateBase64 = item.value("stateB64", std::string{});
        out.push_back(std::move(s));
    }
    return out;
}

}  // namespace

std::vector<SavedPluginSlotState> SceneManager::captureRack(const daw::plugins::InsertRack& rack) {
    std::vector<SavedPluginSlotState> out;
    for (int i = 0; i < daw::plugins::kMaxInsertSlots; ++i) {
        auto slot = rack.slot(i);
        if (!slot) continue;
        SavedPluginSlotState st;
        st.slotIndex = i;
        st.pluginKey = daw::plugins::PluginHostManager::makePluginKey(slot->description());
        st.bypassed = slot->isBypassed();
        st.wetDryMix = slot->wetDryMix();
        st.stateBase64 = slot->getStateBase64();
        out.push_back(std::move(st));
    }
    return out;
}

void SceneManager::recallRack(const std::vector<SavedPluginSlotState>& saved, daw::plugins::InsertRack& rack) {
    for (const auto& st : saved) {
        auto slot = rack.slot(st.slotIndex);
        if (!slot) continue;
        const auto curKey = daw::plugins::PluginHostManager::makePluginKey(slot->description());
        if (!st.pluginKey.empty() && curKey != st.pluginKey) continue;
        slot->setBypassed(st.bypassed);
        slot->setWetDryMix(st.wetDryMix);
        if (!st.stateBase64.empty()) {
            slot->setStateBase64(st.stateBase64);
        }
    }
}

BroadcastScene SceneManager::snapshotMixer(const std::string& name, int presetId,
                                           const daw::audio::BroadcastMixerGraph& mixer) {
    BroadcastScene sc;
    sc.name = name;
    sc.presetId = presetId;

    for (int ch = 0; ch < daw::audio::kMaxMixerInputs; ++ch) {
        const auto& p = mixer.inputParams(ch);
        auto& dst = sc.inputs[static_cast<size_t>(ch)];
        dst.trimDb = p.trimDb.load(std::memory_order_relaxed);
        dst.phaseInvert = p.phaseInvert.load(std::memory_order_relaxed);
        dst.hpfEnabled = p.hpfEnabled.load(std::memory_order_relaxed);
        dst.hpfFreqHz = p.hpfFreqHz.load(std::memory_order_relaxed);
        dst.alignDelaySamples = p.alignDelaySamples.load(std::memory_order_relaxed);
        dst.pan = p.pan.load(std::memory_order_relaxed);
        dst.faderDb = p.faderDb.load(std::memory_order_relaxed);
        dst.mute = p.mute.load(std::memory_order_relaxed);
        dst.routeToMaster = p.routeToMaster.load(std::memory_order_relaxed);
        dst.subgroupMask = p.subgroupMask.load(std::memory_order_relaxed);
        for (int a = 0; a < daw::audio::kNumAuxBuses; ++a) {
            dst.auxSendDb[static_cast<size_t>(a)] = p.auxSendDb[static_cast<size_t>(a)].load(std::memory_order_relaxed);
            dst.auxPreFader[static_cast<size_t>(a)] = p.auxPreFader[static_cast<size_t>(a)].load(std::memory_order_relaxed);
        }
        dst.pluginSlots = captureRack(mixer.inputRack(ch));
    }

    for (int sg = 0; sg < daw::audio::kNumSubgroups; ++sg) {
        const auto& p = mixer.subgroupParams(sg);
        auto& dst = sc.subgroups[static_cast<size_t>(sg)];
        dst.faderDb = p.faderDb.load(std::memory_order_relaxed);
        dst.pan = p.pan.load(std::memory_order_relaxed);
        dst.mute = p.mute.load(std::memory_order_relaxed);
        dst.routeToMaster = p.routeToMaster.load(std::memory_order_relaxed);
        dst.pluginSlots = captureRack(mixer.subgroupRack(sg));
    }

    for (int a = 0; a < daw::audio::kNumAuxBuses; ++a) {
        const auto& p = mixer.auxParams(a);
        auto& dst = sc.auxes[static_cast<size_t>(a)];
        dst.faderDb = p.faderDb.load(std::memory_order_relaxed);
        dst.pan = p.pan.load(std::memory_order_relaxed);
        dst.mute = p.mute.load(std::memory_order_relaxed);
        dst.routeToMaster = p.routeToMaster.load(std::memory_order_relaxed);
        dst.pluginSlots = captureRack(mixer.auxRack(a));
    }

    for (int mm = 0; mm < daw::audio::kNumMixMinusBuses; ++mm) {
        const auto& p = mixer.mixMinusParams(mm);
        auto& dst = sc.mixMinus[static_cast<size_t>(mm)];
        dst.excludeMaskLo = p.excludeMask.loadWord(0);
        dst.excludeMaskHi = p.excludeMask.loadWord(1);
        dst.faderDb = p.faderDb.load(std::memory_order_relaxed);
        dst.mute = p.mute.load(std::memory_order_relaxed);
    }

    const auto& mp = mixer.masterParams();
    sc.masterFaderDb = mp.faderDb.load(std::memory_order_relaxed);
    sc.masterMute = mp.mute.load(std::memory_order_relaxed);
    sc.masterDim = mp.dim.load(std::memory_order_relaxed);
    sc.masterLimiter = mp.safetyLimiterEnabled.load(std::memory_order_relaxed);
    sc.masterPlugins = captureRack(mixer.masterRack());
    return sc;
}

int SceneManager::captureScene(const std::string& name, const daw::audio::BroadcastMixerGraph& mixer) {
    std::lock_guard<std::mutex> lk(mu_);
    const int idx = static_cast<int>(scenes_.size());
    const std::string label = name.empty() ? ("Scene " + std::to_string(idx + 1)) : name;
    scenes_.push_back(snapshotMixer(label, idx, mixer));
    activeSceneIndex_ = idx;
    return idx;
}

bool SceneManager::overwriteScene(int index, const daw::audio::BroadcastMixerGraph& mixer) {
    std::lock_guard<std::mutex> lk(mu_);
    if (index < 0 || index >= static_cast<int>(scenes_.size())) return false;
    const auto oldName = scenes_[static_cast<size_t>(index)].name;
    scenes_[static_cast<size_t>(index)] = snapshotMixer(oldName, index, mixer);
    activeSceneIndex_ = index;
    return true;
}

bool SceneManager::recallScene(int index,
                               daw::audio::BroadcastMixerGraph& mixer,
                               daw::clink::CrossLinkEngine* crossLink) {
    BroadcastScene sc;
    SceneRecallSafe safe;
    uint64_t rev = 0;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (index < 0 || index >= static_cast<int>(scenes_.size())) return false;
        sc = scenes_[static_cast<size_t>(index)];
        safe = recallSafe_;
        activeSceneIndex_ = index;
        rev = ++controlSyncRevision_;
    }

    for (int ch = 0; ch < daw::audio::kMaxMixerInputs; ++ch) {
        if (safe.inputSafe[static_cast<size_t>(ch)]) continue;
        const auto& src = sc.inputs[static_cast<size_t>(ch)];
        auto& p = mixer.inputParams(ch);
        p.trimDb.store(src.trimDb, std::memory_order_relaxed);
        p.phaseInvert.store(src.phaseInvert, std::memory_order_relaxed);
        p.hpfEnabled.store(src.hpfEnabled, std::memory_order_relaxed);
        p.hpfFreqHz.store(src.hpfFreqHz, std::memory_order_relaxed);
        p.alignDelaySamples.store(src.alignDelaySamples, std::memory_order_relaxed);
        p.pan.store(src.pan, std::memory_order_relaxed);
        p.faderDb.store(src.faderDb, std::memory_order_relaxed);
        p.mute.store(src.mute, std::memory_order_relaxed);
        for (int a = 0; a < daw::audio::kNumAuxBuses; ++a) {
            p.auxSendDb[static_cast<size_t>(a)].store(src.auxSendDb[static_cast<size_t>(a)],
                                                      std::memory_order_relaxed);
            if (!safe.routingSafe) {
                p.auxPreFader[static_cast<size_t>(a)].store(src.auxPreFader[static_cast<size_t>(a)],
                                                            std::memory_order_relaxed);
            }
        }
        if (!safe.routingSafe) {
            p.routeToMaster.store(src.routeToMaster, std::memory_order_relaxed);
            p.subgroupMask.store(src.subgroupMask, std::memory_order_relaxed);
        }
        if (!safe.pluginsSafe) {
            recallRack(src.pluginSlots, mixer.inputRack(ch));
        }
    }

    for (int sg = 0; sg < daw::audio::kNumSubgroups; ++sg) {
        const auto& src = sc.subgroups[static_cast<size_t>(sg)];
        auto& p = mixer.subgroupParams(sg);
        p.faderDb.store(src.faderDb, std::memory_order_relaxed);
        p.pan.store(src.pan, std::memory_order_relaxed);
        p.mute.store(src.mute, std::memory_order_relaxed);
        if (!safe.routingSafe) {
            p.routeToMaster.store(src.routeToMaster, std::memory_order_relaxed);
        }
        if (!safe.pluginsSafe) {
            recallRack(src.pluginSlots, mixer.subgroupRack(sg));
        }
    }

    for (int a = 0; a < daw::audio::kNumAuxBuses; ++a) {
        const auto& src = sc.auxes[static_cast<size_t>(a)];
        auto& p = mixer.auxParams(a);
        p.faderDb.store(src.faderDb, std::memory_order_relaxed);
        p.pan.store(src.pan, std::memory_order_relaxed);
        p.mute.store(src.mute, std::memory_order_relaxed);
        if (!safe.routingSafe) {
            p.routeToMaster.store(src.routeToMaster, std::memory_order_relaxed);
        }
        if (!safe.pluginsSafe) {
            recallRack(src.pluginSlots, mixer.auxRack(a));
        }
    }

    for (int mm = 0; mm < daw::audio::kNumMixMinusBuses; ++mm) {
        const auto& src = sc.mixMinus[static_cast<size_t>(mm)];
        auto& p = mixer.mixMinusParams(mm);
        if (!safe.routingSafe) {
            p.excludeMask.storeWord(0, src.excludeMaskLo);
            p.excludeMask.storeWord(1, src.excludeMaskHi);
        }
        p.faderDb.store(src.faderDb, std::memory_order_relaxed);
        p.mute.store(src.mute, std::memory_order_relaxed);
    }

    if (!safe.masterSafe) {
        auto& mp = mixer.masterParams();
        mp.faderDb.store(sc.masterFaderDb, std::memory_order_relaxed);
        mp.mute.store(sc.masterMute, std::memory_order_relaxed);
        mp.dim.store(sc.masterDim, std::memory_order_relaxed);
        mp.safetyLimiterEnabled.store(sc.masterLimiter, std::memory_order_relaxed);
        if (!safe.pluginsSafe) {
            recallRack(sc.masterPlugins, mixer.masterRack());
        }
    }

    if (crossLink != nullptr && (crossLink->isTxRunning() || crossLink->isRxRunning())) {
        const auto clCfg = crossLink->config();
        CL_ControlSyncState cs{};
        cs.revision = rev;
        cs.origin_id = 0x42444157u;  // "BDAW"
        cs.audio_channels = static_cast<uint16_t>(clCfg.numTxChannels);
        cs.audio_bitrate_kbps = static_cast<uint16_t>(clCfg.audioBitrateKbps);
        cs.target_buffer_ms = static_cast<uint16_t>(clCfg.latencyMs);
        cs.latency_mode = clCfg.adaptiveJitter ? 1 : 0;
        cs.midi_only = crossLink->isMidiOnlyMode() ? 1 : 0;
        cs.active_preset_id = static_cast<int8_t>(std::clamp(index, 0, 127));
        cs.master_gain_cb = static_cast<int16_t>(
            std::lround(mixer.masterParams().faderDb.load(std::memory_order_relaxed) * 10.0f));
        cs.audio_codec = static_cast<uint8_t>(clCfg.audioCodec);
        crossLink->sendControlSync(cs);
    }

    return true;
}

bool SceneManager::removeScene(int index) {
    std::lock_guard<std::mutex> lk(mu_);
    if (index < 0 || index >= static_cast<int>(scenes_.size())) return false;
    scenes_.erase(scenes_.begin() + index);
    if (activeSceneIndex_ == index) {
        activeSceneIndex_ = -1;
    } else if (activeSceneIndex_ > index) {
        --activeSceneIndex_;
    }
    return true;
}

void SceneManager::clear() {
    std::lock_guard<std::mutex> lk(mu_);
    scenes_.clear();
    activeSceneIndex_ = -1;
}

int SceneManager::sceneCount() const {
    std::lock_guard<std::mutex> lk(mu_);
    return static_cast<int>(scenes_.size());
}

int SceneManager::activeSceneIndex() const {
    std::lock_guard<std::mutex> lk(mu_);
    return activeSceneIndex_;
}

std::string SceneManager::sceneName(int index) const {
    std::lock_guard<std::mutex> lk(mu_);
    if (index < 0 || index >= static_cast<int>(scenes_.size())) return {};
    return scenes_[static_cast<size_t>(index)].name;
}

std::vector<BroadcastScene> SceneManager::scenes() const {
    std::lock_guard<std::mutex> lk(mu_);
    return scenes_;
}

void SceneManager::setRecallSafe(const SceneRecallSafe& safe) {
    std::lock_guard<std::mutex> lk(mu_);
    recallSafe_ = safe;
}

SceneRecallSafe SceneManager::recallSafe() const {
    std::lock_guard<std::mutex> lk(mu_);
    return recallSafe_;
}

nlohmann::json SceneManager::toJson() const {
    std::lock_guard<std::mutex> lk(mu_);
    nlohmann::json root;
    root["activeSceneIndex"] = activeSceneIndex_;

    nlohmann::json safeJ;
    safeJ["masterSafe"] = recallSafe_.masterSafe;
    safeJ["pluginsSafe"] = recallSafe_.pluginsSafe;
    safeJ["routingSafe"] = recallSafe_.routingSafe;
    safeJ["inputSafe"] = nlohmann::json::array();
    for (bool b : recallSafe_.inputSafe) safeJ["inputSafe"].push_back(b);
    root["recallSafe"] = safeJ;

    nlohmann::json scenesArr = nlohmann::json::array();
    for (const auto& sc : scenes_) {
        nlohmann::json sj;
        sj["name"] = sc.name;
        sj["presetId"] = sc.presetId;
        sj["master"] = {
            {"faderDb", sc.masterFaderDb},
            {"mute", sc.masterMute},
            {"dim", sc.masterDim},
            {"limiter", sc.masterLimiter},
            {"plugins", pluginSlotsToJson(sc.masterPlugins)},
        };

        nlohmann::json ins = nlohmann::json::array();
        for (const auto& ch : sc.inputs) {
            ins.push_back({
                {"trimDb", ch.trimDb},
                {"phaseInvert", ch.phaseInvert},
                {"hpfEnabled", ch.hpfEnabled},
                {"hpfFreqHz", ch.hpfFreqHz},
                {"alignDelaySamples", ch.alignDelaySamples},
                {"pan", ch.pan},
                {"faderDb", ch.faderDb},
                {"mute", ch.mute},
                {"routeToMaster", ch.routeToMaster},
                {"subgroupMask", ch.subgroupMask},
                {"auxSendDb", ch.auxSendDb},
                {"auxPreFader", ch.auxPreFader},
                {"plugins", pluginSlotsToJson(ch.pluginSlots)},
            });
        }
        sj["inputs"] = ins;

        nlohmann::json sgs = nlohmann::json::array();
        for (const auto& g : sc.subgroups) {
            sgs.push_back({
                {"faderDb", g.faderDb},
                {"pan", g.pan},
                {"mute", g.mute},
                {"routeToMaster", g.routeToMaster},
                {"plugins", pluginSlotsToJson(g.pluginSlots)},
            });
        }
        sj["subgroups"] = sgs;

        nlohmann::json auxs = nlohmann::json::array();
        for (const auto& a : sc.auxes) {
            auxs.push_back({
                {"faderDb", a.faderDb},
                {"pan", a.pan},
                {"mute", a.mute},
                {"routeToMaster", a.routeToMaster},
                {"plugins", pluginSlotsToJson(a.pluginSlots)},
            });
        }
        sj["auxes"] = auxs;

        nlohmann::json mms = nlohmann::json::array();
        for (const auto& m : sc.mixMinus) {
            mms.push_back({
                {"excludeMaskLo", m.excludeMaskLo},
                {"excludeMaskHi", m.excludeMaskHi},
                {"faderDb", m.faderDb},
                {"mute", m.mute},
            });
        }
        sj["mixMinus"] = mms;

        scenesArr.push_back(std::move(sj));
    }
    root["scenes"] = scenesArr;
    return root;
}

bool SceneManager::fromJson(const nlohmann::json& j) {
    if (!j.is_object()) return false;
    std::lock_guard<std::mutex> lk(mu_);
    scenes_.clear();
    activeSceneIndex_ = j.value("activeSceneIndex", -1);

    if (j.contains("recallSafe") && j["recallSafe"].is_object()) {
        const auto& sj = j["recallSafe"];
        recallSafe_.masterSafe = sj.value("masterSafe", false);
        recallSafe_.pluginsSafe = sj.value("pluginsSafe", false);
        recallSafe_.routingSafe = sj.value("routingSafe", false);
        recallSafe_.inputSafe.fill(false);
        if (sj.contains("inputSafe") && sj["inputSafe"].is_array()) {
            const size_t cnt = std::min(recallSafe_.inputSafe.size(), sj["inputSafe"].size());
            for (size_t i = 0; i < cnt; ++i) {
                recallSafe_.inputSafe[i] = sj["inputSafe"][i].get<bool>();
            }
        }
    }

    if (j.contains("scenes") && j["scenes"].is_array()) {
        for (const auto& sj : j["scenes"]) {
            if (!sj.is_object()) continue;
            BroadcastScene sc;
            sc.name = sj.value("name", std::string{"Scene"});
            sc.presetId = sj.value("presetId", static_cast<int>(scenes_.size()));
            if (sj.contains("master") && sj["master"].is_object()) {
                const auto& m = sj["master"];
                sc.masterFaderDb = m.value("faderDb", 0.0f);
                sc.masterMute = m.value("mute", false);
                sc.masterDim = m.value("dim", false);
                sc.masterLimiter = m.value("limiter", true);
                if (m.contains("plugins")) sc.masterPlugins = pluginSlotsFromJson(m["plugins"]);
            }
            if (sj.contains("inputs") && sj["inputs"].is_array()) {
                const size_t cnt = std::min(sc.inputs.size(), sj["inputs"].size());
                for (size_t i = 0; i < cnt; ++i) {
                    const auto& item = sj["inputs"][i];
                    auto& dst = sc.inputs[i];
                    dst.trimDb = item.value("trimDb", 0.0f);
                    dst.phaseInvert = item.value("phaseInvert", false);
                    dst.hpfEnabled = item.value("hpfEnabled", false);
                    dst.hpfFreqHz = item.value("hpfFreqHz", 80.0f);
                    dst.alignDelaySamples = item.value("alignDelaySamples", 0);
                    dst.pan = item.value("pan", 0.0f);
                    dst.faderDb = item.value("faderDb", 0.0f);
                    dst.mute = item.value("mute", false);
                    dst.routeToMaster = item.value("routeToMaster", true);
                    dst.subgroupMask = item.value("subgroupMask", static_cast<uint8_t>(0));
                    if (item.contains("auxSendDb") && item["auxSendDb"].is_array()) {
                        const size_t ac = std::min(dst.auxSendDb.size(), item["auxSendDb"].size());
                        for (size_t a = 0; a < ac; ++a) dst.auxSendDb[a] = item["auxSendDb"][a].get<float>();
                    }
                    if (item.contains("auxPreFader") && item["auxPreFader"].is_array()) {
                        const size_t ac = std::min(dst.auxPreFader.size(), item["auxPreFader"].size());
                        for (size_t a = 0; a < ac; ++a) dst.auxPreFader[a] = item["auxPreFader"][a].get<bool>();
                    }
                    if (item.contains("plugins")) dst.pluginSlots = pluginSlotsFromJson(item["plugins"]);
                }
            }
            if (sj.contains("subgroups") && sj["subgroups"].is_array()) {
                const size_t cnt = std::min(sc.subgroups.size(), sj["subgroups"].size());
                for (size_t i = 0; i < cnt; ++i) {
                    const auto& item = sj["subgroups"][i];
                    auto& dst = sc.subgroups[i];
                    dst.faderDb = item.value("faderDb", 0.0f);
                    dst.pan = item.value("pan", 0.0f);
                    dst.mute = item.value("mute", false);
                    dst.routeToMaster = item.value("routeToMaster", true);
                    if (item.contains("plugins")) dst.pluginSlots = pluginSlotsFromJson(item["plugins"]);
                }
            }
            if (sj.contains("auxes") && sj["auxes"].is_array()) {
                const size_t cnt = std::min(sc.auxes.size(), sj["auxes"].size());
                for (size_t i = 0; i < cnt; ++i) {
                    const auto& item = sj["auxes"][i];
                    auto& dst = sc.auxes[i];
                    dst.faderDb = item.value("faderDb", 0.0f);
                    dst.pan = item.value("pan", 0.0f);
                    dst.mute = item.value("mute", false);
                    dst.routeToMaster = item.value("routeToMaster", true);
                    if (item.contains("plugins")) dst.pluginSlots = pluginSlotsFromJson(item["plugins"]);
                }
            }
            if (sj.contains("mixMinus") && sj["mixMinus"].is_array()) {
                const size_t cnt = std::min(sc.mixMinus.size(), sj["mixMinus"].size());
                for (size_t i = 0; i < cnt; ++i) {
                    const auto& item = sj["mixMinus"][i];
                    auto& dst = sc.mixMinus[i];
                    dst.excludeMaskLo = item.value("excludeMaskLo",
                                                   static_cast<uint64_t>(item.value("excludeInputMask", 0u)));
                    dst.excludeMaskHi = item.value("excludeMaskHi", 0ull);
                    dst.faderDb = item.value("faderDb", 0.0f);
                    dst.mute = item.value("mute", false);
                }
            }
            scenes_.push_back(std::move(sc));
        }
    }
    if (activeSceneIndex_ >= static_cast<int>(scenes_.size())) {
        activeSceneIndex_ = -1;
    }
    return true;
}

}  // namespace daw::project
