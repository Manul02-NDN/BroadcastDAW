#include "project/ProjectSession.h"

#include <algorithm>
#include <fstream>

#include <juce_core/juce_core.h>

namespace daw::project {

namespace {

nlohmann::json serializeRack(const daw::plugins::InsertRack& rack) {
    nlohmann::json arr = nlohmann::json::array();
    for (int i = 0; i < daw::plugins::kMaxInsertSlots; ++i) {
        auto slot = rack.slot(i);
        if (!slot) continue;
        std::string descXml;
        if (auto xml = slot->description().createXml()) {
            descXml = xml->toString().toStdString();
        }
        arr.push_back({
            {"slot", i},
            {"descriptionXml", descXml},
            {"bypassed", slot->isBypassed()},
            {"wetDry", slot->wetDryMix()},
            {"sidechainType", static_cast<int>(slot->sidechainType())},
            {"sidechainIndex", slot->sidechainIndex()},
            {"stateB64", slot->getStateBase64()},
        });
    }
    return arr;
}

void deserializeRack(const nlohmann::json& arr,
                     daw::plugins::InsertRack& rack,
                     daw::audio::AudioEngine& engine) {
    rack.clearAll();
    if (!arr.is_array()) return;

    const auto tel = engine.telemetry().snapshot();
    const double sr = tel.sampleRate > 0.0 ? tel.sampleRate : 48000.0;
    const int bs = tel.bufferSize > 0 ? tel.bufferSize : 128;

    for (const auto& item : arr) {
        if (!item.is_object()) continue;
        const int slotIdx = item.value("slot", -1);
        const std::string xmlStr = item.value("descriptionXml", std::string{});
        if (slotIdx < 0 || slotIdx >= daw::plugins::kMaxInsertSlots || xmlStr.empty()) continue;

        auto xml = juce::XmlDocument::parse(juce::String(xmlStr));
        if (!xml) continue;
        juce::PluginDescription desc;
        if (!desc.loadFromXml(*xml)) continue;

        std::string err;
        auto inst = engine.pluginHost().createPluginInstance(desc, sr, bs, &err);
        if (!inst) continue;

        auto slot = rack.setPlugin(slotIdx, std::move(inst), desc);
        if (!slot) continue;
        slot->setBypassed(item.value("bypassed", false));
        slot->setWetDryMix(item.value("wetDry", 1.0f));
        slot->setSidechainSource(
            static_cast<daw::plugins::SidechainSourceType>(item.value("sidechainType", 0)),
            item.value("sidechainIndex", 0));
        const std::string b64 = item.value("stateB64", std::string{});
        if (!b64.empty()) {
            slot->setStateBase64(b64);
        }
    }
}

}  // namespace

std::string ProjectSession::autosaveFilePath() {
    auto dir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                   .getChildFile("BroadcastDAW");
    dir.createDirectory();
    return dir.getChildFile("autosave.bdaw.json").getFullPathName().toStdString();
}

nlohmann::json ProjectSession::serialize(const daw::audio::AudioEngine& engine,
                                         const SceneManager& scenes) {
    nlohmann::json root;
    root["schema"] = "BroadcastDAW.ProjectSession";
    root["version"] = 1;

    // 1. Mixer Graph
    const auto& mixer = engine.mixer();
    nlohmann::json mj;
    mj["activeInputCount"] = mixer.activeInputCount();
    mj["pdcEnabled"] = mixer.isPdcEnabled();
    mj["lowLatencyMode"] = mixer.isLowLatencyMode();
    mj["lowLatencyThresholdMs"] = mixer.lowLatencyThresholdMs();

    nlohmann::json inputsArr = nlohmann::json::array();
    for (int ch = 0; ch < daw::audio::kMaxMixerInputs; ++ch) {
        const auto& p = mixer.inputParams(ch);
        std::array<float, daw::audio::kNumAuxBuses> auxDb{};
        std::array<bool, daw::audio::kNumAuxBuses> auxPre{};
        for (int a = 0; a < daw::audio::kNumAuxBuses; ++a) {
            auxDb[static_cast<size_t>(a)] = p.auxSendDb[static_cast<size_t>(a)].load(std::memory_order_relaxed);
            auxPre[static_cast<size_t>(a)] = p.auxPreFader[static_cast<size_t>(a)].load(std::memory_order_relaxed);
        }
        inputsArr.push_back({
            {"name", mixer.inputName(ch)},
            {"trimDb", p.trimDb.load(std::memory_order_relaxed)},
            {"phaseInvert", p.phaseInvert.load(std::memory_order_relaxed)},
            {"hpfEnabled", p.hpfEnabled.load(std::memory_order_relaxed)},
            {"hpfFreqHz", p.hpfFreqHz.load(std::memory_order_relaxed)},
            {"alignDelaySamples", p.alignDelaySamples.load(std::memory_order_relaxed)},
            {"pan", p.pan.load(std::memory_order_relaxed)},
            {"faderDb", p.faderDb.load(std::memory_order_relaxed)},
            {"mute", p.mute.load(std::memory_order_relaxed)},
            {"routeToMaster", p.routeToMaster.load(std::memory_order_relaxed)},
            {"subgroupMask", p.subgroupMask.load(std::memory_order_relaxed)},
            {"auxSendDb", auxDb},
            {"auxPreFader", auxPre},
            {"midiPortFilter", mixer.inputMidiPortFilter(ch)},
            {"rack", serializeRack(mixer.inputRack(ch))},
        });
    }
    mj["inputs"] = inputsArr;

    nlohmann::json sgArr = nlohmann::json::array();
    for (int sg = 0; sg < daw::audio::kNumSubgroups; ++sg) {
        const auto& p = mixer.subgroupParams(sg);
        sgArr.push_back({
            {"name", mixer.subgroupName(sg)},
            {"faderDb", p.faderDb.load(std::memory_order_relaxed)},
            {"pan", p.pan.load(std::memory_order_relaxed)},
            {"mute", p.mute.load(std::memory_order_relaxed)},
            {"routeToMaster", p.routeToMaster.load(std::memory_order_relaxed)},
            {"rack", serializeRack(mixer.subgroupRack(sg))},
        });
    }
    mj["subgroups"] = sgArr;

    nlohmann::json auxArr = nlohmann::json::array();
    for (int a = 0; a < daw::audio::kNumAuxBuses; ++a) {
        const auto& p = mixer.auxParams(a);
        auxArr.push_back({
            {"name", mixer.auxName(a)},
            {"faderDb", p.faderDb.load(std::memory_order_relaxed)},
            {"pan", p.pan.load(std::memory_order_relaxed)},
            {"mute", p.mute.load(std::memory_order_relaxed)},
            {"routeToMaster", p.routeToMaster.load(std::memory_order_relaxed)},
            {"rack", serializeRack(mixer.auxRack(a))},
        });
    }
    mj["auxes"] = auxArr;

    nlohmann::json mmArr = nlohmann::json::array();
    for (int mm = 0; mm < daw::audio::kNumMixMinusBuses; ++mm) {
        const auto& p = mixer.mixMinusParams(mm);
        mmArr.push_back({
            {"name", mixer.mixMinusName(mm)},
            {"excludeMaskLo", p.excludeMask.loadWord(0)},
            {"excludeMaskHi", p.excludeMask.loadWord(1)},
            {"faderDb", p.faderDb.load(std::memory_order_relaxed)},
            {"mute", p.mute.load(std::memory_order_relaxed)},
        });
    }
    mj["mixMinus"] = mmArr;

    const auto& tb = mixer.talkbackParams();
    mj["talkback"] = {
        {"sourceInputCh", tb.sourceInputCh.load(std::memory_order_relaxed)},
        {"gainDb", tb.gainDb.load(std::memory_order_relaxed)},
        {"destMask", tb.destMask.load(std::memory_order_relaxed)},
        {"autoDimMonitor", tb.autoDimMonitor.load(std::memory_order_relaxed)},
    };

    const auto& mp = mixer.masterParams();
    mj["master"] = {
        {"faderDb", mp.faderDb.load(std::memory_order_relaxed)},
        {"mute", mp.mute.load(std::memory_order_relaxed)},
        {"dim", mp.dim.load(std::memory_order_relaxed)},
        {"safetyLimiterEnabled", mp.safetyLimiterEnabled.load(std::memory_order_relaxed)},
        {"rack", serializeRack(mixer.masterRack())},
    };

    const auto& mon = mixer.monitorParams();
    mj["monitor"] = {
        {"levelDb", mon.levelDb.load(std::memory_order_relaxed)},
        {"mute", mon.mute.load(std::memory_order_relaxed)},
        {"dim", mon.dim.load(std::memory_order_relaxed)},
        {"monoSum", mon.monoSum.load(std::memory_order_relaxed)},
        {"soloMode", mon.soloMode.load(std::memory_order_relaxed)},
        {"monitorSource", mon.monitorSource.load(std::memory_order_relaxed)},
    };
    root["mixer"] = mj;

    // 2. Unified I/O Patchbay
    root["patchbay"] = engine.patchbay().toJson();

    // 3. CrossLink AoIP & Monitor Server Settings
    const auto cl = engine.crossLink().config();
    root["crossLink"] = {
        {"nodeName", cl.nodeName},
        {"bindIp", cl.bindIp},
        {"secondaryBindIp", cl.secondaryBindIp},
        {"destIp", cl.destIp},
        {"rxPort", cl.rxPort},
        {"txDestPort", cl.txDestPort},
        {"discoveryPort", cl.discoveryPort},
        {"sampleRate", cl.sampleRate},
        {"numRxChannels", cl.numRxChannels},
        {"numTxChannels", cl.numTxChannels},
        {"latencyMs", cl.latencyMs},
        {"adaptiveJitter", cl.adaptiveJitter},
        {"enableDiscovery", cl.enableDiscovery},
        {"audioCodec", cl.audioCodec},
        {"audioBitrateKbps", cl.audioBitrateKbps},
        {"wifiRedundancy", cl.wifiRedundancy},
        {"wifiStaggerUs", cl.wifiStaggerUs},
        {"midiOnlyMode", engine.crossLink().isMidiOnlyMode()},
        {"driftAutoSyncEnabled", engine.crossLink().isDriftAutoSyncEnabled()},
    };
    root["autoSyncIoEnabled"] = engine.isAutoSyncIoEnabled();

    const auto ms = engine.monitorServer().config();
    root["monitorServer"] = {
        {"bindPort", ms.bindPort},
        {"sampleRate", ms.sampleRate},
        {"numChannels", ms.numChannels},
        {"wifiRedundancy", ms.wifiRedundancy},
        {"wifiStaggerUs", ms.wifiStaggerUs},
        {"multichannelFlow", ms.multichannelFlow},
        {"flowChannels", ms.flowChannels},
    };

    // 4. Multitrack Recorder track arm/tap configuration
    const auto& rec = engine.recorder();
    nlohmann::json recTracks = nlohmann::json::array();
    for (int t = 0; t < daw::recorder::kMaxRecordTracks; ++t) {
        recTracks.push_back({
            {"armed", rec.isTrackArmed(t)},
            {"tap", static_cast<int>(rec.trackTapPoint(t))},
            {"stereo", rec.isTrackStereo(t)},
            {"name", rec.trackName(t)},
        });
    }
    nlohmann::json vsInputs = nlohmann::json::array();
    for (int ch = 0; ch < daw::audio::kMaxMixerInputs; ++ch) {
        vsInputs.push_back(rec.isInputVirtualSoundcheckEnabled(ch));
    }
    root["recorder"] = {
        {"tracks", recTracks},
        {"vsLooping", rec.isVirtualSoundcheckLooping()},
        {"vsInputEnabled", vsInputs},
    };

    // 5. MIDI & Control Surface
    const auto& midi = engine.midi();
    root["midi"] = {
        {"protocol", static_cast<int>(midi.protocol())},
        {"bankOffset", midi.bankOffset()},
        {"feedbackEnabled", midi.isFeedbackEnabled()},
        {"crossLinkMidiBridgeEnabled", midi.isCrossLinkMidiBridgeEnabled()},
        {"forwardLocalToCrossLink", midi.isForwardLocalMidiToCrossLink()},
        {"mappings", midi.mappingsToJson()},
    };

    // 6. Broadcast Scenes & Recall Safe
    root["scenes"] = scenes.toJson();

    return root;
}

bool ProjectSession::deserialize(const nlohmann::json& root,
                                 daw::audio::AudioEngine& engine,
                                 SceneManager& scenes,
                                 std::string* outError) {
    if (!root.is_object() || root.value("schema", std::string{}) != "BroadcastDAW.ProjectSession") {
        if (outError) *outError = "Not a valid BroadcastDAW project file.";
        return false;
    }

    auto& mixer = engine.mixer();
    if (root.contains("mixer") && root["mixer"].is_object()) {
        const auto& mj = root["mixer"];
        mixer.setActiveInputCount(mj.value("activeInputCount", daw::audio::kDefaultMixerInputs));
        mixer.setPdcEnabled(mj.value("pdcEnabled", true));
        mixer.setLowLatencyMode(mj.value("lowLatencyMode", false));
        mixer.setLowLatencyThresholdMs(mj.value("lowLatencyThresholdMs", 4.0f));

        if (mj.contains("inputs") && mj["inputs"].is_array()) {
            const int cnt = std::min(daw::audio::kMaxMixerInputs, static_cast<int>(mj["inputs"].size()));
            for (int ch = 0; ch < cnt; ++ch) {
                const auto& item = mj["inputs"][static_cast<size_t>(ch)];
                if (!item.is_object()) continue;
                if (item.contains("name")) {
                    const auto nm = item["name"].get<std::string>();
                    mixer.setInputName(ch, nm);
                    engine.recorder().setTrackName(daw::recorder::kRecTrackInputBase + ch, nm);
                    engine.monitorServer().setChannelName(ch, nm);
                }
                auto& p = mixer.inputParams(ch);
                p.trimDb.store(item.value("trimDb", 0.0f), std::memory_order_relaxed);
                p.phaseInvert.store(item.value("phaseInvert", false), std::memory_order_relaxed);
                p.hpfEnabled.store(item.value("hpfEnabled", false), std::memory_order_relaxed);
                p.hpfFreqHz.store(item.value("hpfFreqHz", 80.0f), std::memory_order_relaxed);
                p.alignDelaySamples.store(item.value("alignDelaySamples", 0), std::memory_order_relaxed);
                p.pan.store(item.value("pan", 0.0f), std::memory_order_relaxed);
                p.faderDb.store(item.value("faderDb", 0.0f), std::memory_order_relaxed);
                p.mute.store(item.value("mute", false), std::memory_order_relaxed);
                p.routeToMaster.store(item.value("routeToMaster", true), std::memory_order_relaxed);
                p.subgroupMask.store(item.value("subgroupMask", static_cast<uint8_t>(0)), std::memory_order_relaxed);
                if (item.contains("auxSendDb") && item["auxSendDb"].is_array()) {
                    const size_t ac = std::min(p.auxSendDb.size(), item["auxSendDb"].size());
                    for (size_t a = 0; a < ac; ++a) {
                        p.auxSendDb[a].store(item["auxSendDb"][a].get<float>(), std::memory_order_relaxed);
                    }
                }
                if (item.contains("auxPreFader") && item["auxPreFader"].is_array()) {
                    const size_t ac = std::min(p.auxPreFader.size(), item["auxPreFader"].size());
                    for (size_t a = 0; a < ac; ++a) {
                        p.auxPreFader[a].store(item["auxPreFader"][a].get<bool>(), std::memory_order_relaxed);
                    }
                }
                mixer.setInputMidiPortFilter(ch, item.value("midiPortFilter", 0));
                if (item.contains("rack")) {
                    deserializeRack(item["rack"], mixer.inputRack(ch), engine);
                }
            }
        }

        if (mj.contains("subgroups") && mj["subgroups"].is_array()) {
            const int cnt = std::min(daw::audio::kNumSubgroups, static_cast<int>(mj["subgroups"].size()));
            for (int sg = 0; sg < cnt; ++sg) {
                const auto& item = mj["subgroups"][static_cast<size_t>(sg)];
                if (!item.is_object()) continue;
                if (item.contains("name")) {
                    const auto nm = item["name"].get<std::string>();
                    mixer.setSubgroupName(sg, nm);
                    engine.recorder().setTrackName(daw::recorder::kRecTrackSubgroupBase + sg, nm);
                }
                auto& p = mixer.subgroupParams(sg);
                p.faderDb.store(item.value("faderDb", 0.0f), std::memory_order_relaxed);
                p.pan.store(item.value("pan", 0.0f), std::memory_order_relaxed);
                p.mute.store(item.value("mute", false), std::memory_order_relaxed);
                p.routeToMaster.store(item.value("routeToMaster", true), std::memory_order_relaxed);
                if (item.contains("rack")) {
                    deserializeRack(item["rack"], mixer.subgroupRack(sg), engine);
                }
            }
        }

        if (mj.contains("auxes") && mj["auxes"].is_array()) {
            const int cnt = std::min(daw::audio::kNumAuxBuses, static_cast<int>(mj["auxes"].size()));
            for (int a = 0; a < cnt; ++a) {
                const auto& item = mj["auxes"][static_cast<size_t>(a)];
                if (!item.is_object()) continue;
                if (item.contains("name")) {
                    const auto nm = item["name"].get<std::string>();
                    mixer.setAuxName(a, nm);
                    engine.recorder().setTrackName(daw::recorder::kRecTrackAuxBase + a, nm);
                }
                auto& p = mixer.auxParams(a);
                p.faderDb.store(item.value("faderDb", 0.0f), std::memory_order_relaxed);
                p.pan.store(item.value("pan", 0.0f), std::memory_order_relaxed);
                p.mute.store(item.value("mute", false), std::memory_order_relaxed);
                p.routeToMaster.store(item.value("routeToMaster", true), std::memory_order_relaxed);
                if (item.contains("rack")) {
                    deserializeRack(item["rack"], mixer.auxRack(a), engine);
                }
            }
        }

        if (mj.contains("mixMinus") && mj["mixMinus"].is_array()) {
            const int cnt = std::min(daw::audio::kNumMixMinusBuses, static_cast<int>(mj["mixMinus"].size()));
            for (int mm = 0; mm < cnt; ++mm) {
                const auto& item = mj["mixMinus"][static_cast<size_t>(mm)];
                if (!item.is_object()) continue;
                if (item.contains("name")) mixer.setMixMinusName(mm, item["name"].get<std::string>());
                auto& p = mixer.mixMinusParams(mm);
                p.excludeMask.storeWord(0, item.value("excludeMaskLo",
                                                      static_cast<uint64_t>(item.value("excludeInputMask", 0u))));
                p.excludeMask.storeWord(1, item.value("excludeMaskHi", 0ull));
                p.faderDb.store(item.value("faderDb", 0.0f), std::memory_order_relaxed);
                p.mute.store(item.value("mute", false), std::memory_order_relaxed);
            }
        }

        if (mj.contains("talkback") && mj["talkback"].is_object()) {
            const auto& tbj = mj["talkback"];
            auto& tb = mixer.talkbackParams();
            tb.active.store(false, std::memory_order_relaxed);  // Always safe-off on project load!
            tb.sourceInputCh.store(tbj.value("sourceInputCh", 0), std::memory_order_relaxed);
            tb.gainDb.store(tbj.value("gainDb", 0.0f), std::memory_order_relaxed);
            tb.destMask.store(tbj.value("destMask", static_cast<uint8_t>(0x07)), std::memory_order_relaxed);
            tb.autoDimMonitor.store(tbj.value("autoDimMonitor", true), std::memory_order_relaxed);
        }

        if (mj.contains("master") && mj["master"].is_object()) {
            const auto& mpj = mj["master"];
            auto& mp = mixer.masterParams();
            mp.faderDb.store(mpj.value("faderDb", 0.0f), std::memory_order_relaxed);
            mp.mute.store(mpj.value("mute", false), std::memory_order_relaxed);
            mp.dim.store(mpj.value("dim", false), std::memory_order_relaxed);
            mp.safetyLimiterEnabled.store(mpj.value("safetyLimiterEnabled", true), std::memory_order_relaxed);
            if (mpj.contains("rack")) {
                deserializeRack(mpj["rack"], mixer.masterRack(), engine);
            }
        }

        if (mj.contains("monitor") && mj["monitor"].is_object()) {
            const auto& monj = mj["monitor"];
            auto& mon = mixer.monitorParams();
            mon.levelDb.store(monj.value("levelDb", 0.0f), std::memory_order_relaxed);
            mon.mute.store(monj.value("mute", false), std::memory_order_relaxed);
            mon.dim.store(monj.value("dim", false), std::memory_order_relaxed);
            mon.monoSum.store(monj.value("monoSum", false), std::memory_order_relaxed);
            mon.soloMode.store(monj.value("soloMode", 0), std::memory_order_relaxed);
            mon.monitorSource.store(monj.value("monitorSource", static_cast<int>(daw::audio::OutputBusSource::MasterPgm)),
                                    std::memory_order_relaxed);
        }
    }

    if (root.contains("patchbay")) {
        engine.patchbay().fromJson(root["patchbay"]);
    }

    if (root.contains("crossLink") && root["crossLink"].is_object()) {
        const auto& clj = root["crossLink"];
        engine.crossLink().setMidiOnlyMode(clj.value("midiOnlyMode", false));
        engine.crossLink().setDriftAutoSyncEnabled(clj.value("driftAutoSyncEnabled", true));
        engine.crossLink().setLatencyMs(clj.value("latencyMs", 10u));
        engine.crossLink().setAdaptiveJitter(clj.value("adaptiveJitter", true));
        engine.crossLink().setAudioCodec(clj.value("audioCodec", 0));
        engine.crossLink().setAudioBitrateKbps(clj.value("audioBitrateKbps", 0));
        engine.crossLink().setWifiRedundancy(clj.value("wifiRedundancy", false),
                                             clj.value("wifiStaggerUs", 1500u));
    }
    if (root.contains("autoSyncIoEnabled")) {
        engine.setAutoSyncIoEnabled(root.value("autoSyncIoEnabled", true));
    }

    if (root.contains("recorder") && root["recorder"].is_object()) {
        const auto& rj = root["recorder"];
        auto& rec = engine.recorder();
        if (rj.contains("tracks") && rj["tracks"].is_array()) {
            const int cnt = std::min(daw::recorder::kMaxRecordTracks, static_cast<int>(rj["tracks"].size()));
            for (int t = 0; t < cnt; ++t) {
                const auto& item = rj["tracks"][static_cast<size_t>(t)];
                if (!item.is_object()) continue;
                rec.setTrackArmed(t, item.value("armed", false));
                rec.setTrackTapPoint(t, static_cast<daw::recorder::RecordTapPoint>(item.value("tap", 0)));
                rec.setTrackStereo(t, item.value("stereo", t >= daw::recorder::kRecTrackSubgroupBase));
                if (item.contains("name")) rec.setTrackName(t, item["name"].get<std::string>());
            }
        }
        rec.setVirtualSoundcheckLooping(rj.value("vsLooping", true));
        if (rj.contains("vsInputEnabled") && rj["vsInputEnabled"].is_array()) {
            const int cnt = std::min(daw::audio::kMaxMixerInputs, static_cast<int>(rj["vsInputEnabled"].size()));
            for (int ch = 0; ch < cnt; ++ch) {
                rec.setInputVirtualSoundcheckEnabled(ch, rj["vsInputEnabled"][static_cast<size_t>(ch)].get<bool>());
            }
        }
    }

    if (root.contains("midi") && root["midi"].is_object()) {
        const auto& mdj = root["midi"];
        auto& midi = engine.midi();
        midi.setProtocol(static_cast<daw::midi::ControlSurfaceProtocol>(mdj.value("protocol", 1)));
        midi.setBankOffset(mdj.value("bankOffset", 0));
        midi.setFeedbackEnabled(mdj.value("feedbackEnabled", true));
        midi.setCrossLinkMidiBridgeEnabled(mdj.value("crossLinkMidiBridgeEnabled", true));
        midi.setForwardLocalMidiToCrossLink(mdj.value("forwardLocalToCrossLink", false));
        if (mdj.contains("mappings")) {
            midi.mappingsFromJson(mdj["mappings"]);
        }
    }

    if (root.contains("scenes")) {
        scenes.fromJson(root["scenes"]);
    }

    return true;
}

bool ProjectSession::saveToFile(const std::string& filePath,
                                const daw::audio::AudioEngine& engine,
                                const SceneManager& scenes,
                                std::string* outError) {
    try {
        std::ofstream ofs(filePath, std::ios::binary | std::ios::trunc);
        if (!ofs) {
            if (outError) *outError = "Cannot open project file for writing: " + filePath;
            return false;
        }
        ofs << serialize(engine, scenes).dump(2);
        return ofs.good();
    } catch (const std::exception& e) {
        if (outError) *outError = e.what();
        return false;
    }
}

bool ProjectSession::loadFromFile(const std::string& filePath,
                                  daw::audio::AudioEngine& engine,
                                  SceneManager& scenes,
                                  std::string* outError) {
    try {
        std::ifstream ifs(filePath, std::ios::binary);
        if (!ifs) {
            if (outError) *outError = "Cannot open project file for reading: " + filePath;
            return false;
        }
        nlohmann::json root;
        ifs >> root;
        return deserialize(root, engine, scenes, outError);
    } catch (const std::exception& e) {
        if (outError) *outError = e.what();
        return false;
    }
}

}  // namespace daw::project
