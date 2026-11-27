#include <iostream>
#include <string>
#include <vector>

#include <juce_audio_processors_headless/juce_audio_processors_headless.h>
#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>
#include <nlohmann/json.hpp>

namespace {

constexpr const char* kJsonBegin = "__DAW_SCAN_JSON_BEGIN__";
constexpr const char* kJsonEnd   = "__DAW_SCAN_JSON_END__";

void emitJson(const nlohmann::json& j) {
    std::cout << "\n" << kJsonBegin << "\n" << j.dump() << "\n" << kJsonEnd << "\n" << std::flush;
}

nlohmann::json serializePluginDescription(const juce::PluginDescription& d) {
    nlohmann::json j;
    j["name"] = d.name.toStdString();
    j["descriptiveName"] = d.descriptiveName.toStdString();
    j["pluginFormatName"] = d.pluginFormatName.toStdString();
    j["category"] = d.category.toStdString();
    j["manufacturerName"] = d.manufacturerName.toStdString();
    j["version"] = d.version.toStdString();
    j["fileOrIdentifier"] = d.fileOrIdentifier.toStdString();
    j["uniqueId"] = d.uniqueId;
    j["deprecatedUid"] = d.deprecatedUid;
    j["isInstrument"] = d.isInstrument;
    j["numInputChannels"] = d.numInputChannels;
    j["numOutputChannels"] = d.numOutputChannels;
    j["hasSharedContainer"] = d.hasSharedContainer;
    j["lastFileModTimeMs"] = d.lastFileModTime.toMilliseconds();
    if (auto xml = d.createXml()) {
        j["xml"] = xml->toString(juce::XmlElement::TextFormat().singleLine()).toStdString();
    }
    return j;
}

}  // namespace

// Isolated Out-of-Process Plugin Scanner Helper (`daw-plugin-scanner`).
// Runs third-party VST3 / AU enumeration & factory validation in a disposable subprocess
// so buggy or unlicensed plugins can never crash the main BroadcastDAW process.
int main(int argc, char* argv[]) {
    juce::ScopedJuceInitialiser_GUI juceInit;

    juce::AudioPluginFormatManager formatManager;
    juce::addHeadlessDefaultFormatsToManager(formatManager);

    if (argc < 2) {
        std::cerr << "Usage:\n"
                  << "  daw-plugin-scanner --list-candidates [--extra-dir <path>]\n"
                  << "  daw-plugin-scanner --scan-one <FormatName> <FileOrIdentifier>\n";
        return 2;
    }

    const std::string mode = argv[1];

    if (mode == "--list-candidates") {
        std::vector<std::string> extraDirs;
        for (int i = 2; i < argc; ++i) {
            if (std::string(argv[i]) == "--extra-dir" && i + 1 < argc) {
                extraDirs.emplace_back(argv[++i]);
            }
        }

        nlohmann::json out = nlohmann::json::array();
        for (auto* format : formatManager.getFormats()) {
            if (!format) continue;
            juce::FileSearchPath searchPath = format->getDefaultLocationsToSearch();
            for (const auto& dir : extraDirs) {
                searchPath.add(juce::File(dir));
            }
            const juce::StringArray found = format->searchPathsForPlugins(searchPath, true, false);
            for (const auto& id : found) {
                nlohmann::json item;
                item["format"] = format->getName().toStdString();
                item["fileOrIdentifier"] = id.toStdString();
                juce::File f(id);
                item["modTimeMs"] = f.exists() ? f.getLastModificationTime().toMilliseconds() : 0;
                out.push_back(std::move(item));
            }
        }
        emitJson(out);
        return 0;
    }

    if (mode == "--scan-one" && argc >= 4) {
        const juce::String formatName(argv[2]);
        const juce::String fileOrId(argv[3]);

        juce::AudioPluginFormat* targetFormat = nullptr;
        for (auto* f : formatManager.getFormats()) {
            if (f && f->getName() == formatName) {
                targetFormat = f;
                break;
            }
        }
        if (!targetFormat) {
            std::cerr << "Unknown plugin format: " << argv[2] << "\n";
            return 3;
        }

        juce::OwnedArray<juce::PluginDescription> results;
        targetFormat->findAllTypesForFile(results, fileOrId);

        nlohmann::json out = nlohmann::json::array();
        for (const auto* desc : results) {
            if (desc) out.push_back(serializePluginDescription(*desc));
        }
        emitJson(out);
        return 0;
    }

    std::cerr << "Invalid arguments.\n";
    return 2;
}
