#pragma once

#include <string>

#include <nlohmann/json.hpp>

#include "audio/io/AudioEngine.h"
#include "project/SceneManager.h"

namespace daw::project {

// Full BroadcastDAW Project Session persistence (.bdaw.json):
// Saves & restores Mixer state, Mix-Minus (N-1), Talkback, PDC/Low-Latency, Insert Racks
// (including VST3/AU PluginDescription XML + Base64 plugin state chunks), I/O Patchbay,
// CrossLink AoIP & Monitor Server configs, Multitrack Recorder track arm/tap settings,
// MIDI Control mappings/protocol, and Broadcast Scenes + Recall Safe.
class ProjectSession {
public:
    static nlohmann::json serialize(const daw::audio::AudioEngine& engine,
                                    const SceneManager& scenes);

    static bool deserialize(const nlohmann::json& root,
                            daw::audio::AudioEngine& engine,
                            SceneManager& scenes,
                            std::string* outError = nullptr);

    static bool saveToFile(const std::string& filePath,
                           const daw::audio::AudioEngine& engine,
                           const SceneManager& scenes,
                           std::string* outError = nullptr);

    static bool loadFromFile(const std::string& filePath,
                             daw::audio::AudioEngine& engine,
                             SceneManager& scenes,
                             std::string* outError = nullptr);

    static std::string autosaveFilePath();
};

}  // namespace daw::project
