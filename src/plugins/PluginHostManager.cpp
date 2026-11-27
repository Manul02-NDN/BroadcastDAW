#include "plugins/PluginHostManager.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <unordered_map>

#include <juce_core/juce_core.h>
#include <nlohmann/json.hpp>

namespace daw::plugins {

namespace {

constexpr const char* kJsonBegin = "__DAW_SCAN_JSON_BEGIN__";
constexpr const char* kJsonEnd   = "__DAW_SCAN_JSON_END__";

std::string defaultCachePath() {
    auto dir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                   .getChildFile("Application Support")
                   .getChildFile("BroadcastDAW");
    dir.createDirectory();
    return dir.getChildFile("plugins_cache.json").getFullPathName().toStdString();
}

}  // namespace

PluginHostManager::PluginHostManager() {
    juce::addDefaultFormatsToManager(formatManager_);
    cachePath_ = defaultCachePath();
    loadCache();
}

PluginHostManager::~PluginHostManager() {
    cancelScan();
}

void PluginHostManager::setCacheFilePath(const std::string& path) {
    std::lock_guard<std::mutex> lk(mu_);
    cachePath_ = path;
}

std::string PluginHostManager::cacheFilePath() const {
    std::lock_guard<std::mutex> lk(mu_);
    return cachePath_;
}

void PluginHostManager::setScannerExecutablePath(const std::string& path) {
    std::lock_guard<std::mutex> lk(mu_);
    customScannerPath_ = path;
}

std::string PluginHostManager::findScannerExecutable() const {
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (!customScannerPath_.empty() && juce::File(customScannerPath_).existsAsFile()) {
            return customScannerPath_;
        }
    }

    const auto exeFile = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    const auto exeDir = exeFile.getParentDirectory();

    const std::vector<juce::File> candidates = {
        exeDir.getChildFile("daw-plugin-scanner"),
        exeDir.getParentDirectory().getChildFile("MacOS").getChildFile("daw-plugin-scanner"),
        exeDir.getParentDirectory().getParentDirectory().getParentDirectory().getChildFile("daw-plugin-scanner"),
        exeDir.getParentDirectory().getParentDirectory().getParentDirectory().getParentDirectory().getChildFile("daw-plugin-scanner"),
        juce::File::getCurrentWorkingDirectory().getChildFile("daw-plugin-scanner"),
        juce::File::getCurrentWorkingDirectory().getChildFile("build").getChildFile("daw-plugin-scanner")
    };

    for (const auto& f : candidates) {
        if (f.existsAsFile()) return f.getFullPathName().toStdString();
    }
    return {};
}

void PluginHostManager::addCustomSearchDir(const std::string& dir) {
    if (dir.empty()) return;
    std::lock_guard<std::mutex> lk(mu_);
    if (std::find(customDirs_.begin(), customDirs_.end(), dir) == customDirs_.end()) {
        customDirs_.push_back(dir);
    }
}

std::vector<std::string> PluginHostManager::customSearchDirs() const {
    std::lock_guard<std::mutex> lk(mu_);
    return customDirs_;
}

std::string PluginHostManager::makePluginKey(const juce::PluginDescription& desc) {
    return desc.pluginFormatName.toStdString() + "|" + desc.fileOrIdentifier.toStdString() + "|" +
           std::to_string(desc.uniqueId);
}

bool PluginHostManager::runScannerProcess(const juce::StringArray& args,
                                          std::string& outJsonPayload,
                                          std::string* outErr,
                                          int timeoutMs) const {
    const std::string scannerExe = findScannerExecutable();
    if (scannerExe.empty()) {
        if (outErr) *outErr = "daw-plugin-scanner helper binary not found";
        return false;
    }

    juce::StringArray cmd;
    cmd.add(scannerExe);
    cmd.addArray(args);

    juce::ChildProcess proc;
    if (!proc.start(cmd, juce::ChildProcess::wantStdOut)) {
        if (outErr) *outErr = "Failed to spawn daw-plugin-scanner";
        return false;
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    std::string captured;
    char buf[4096];

    while (proc.isRunning()) {
        const int n = proc.readProcessOutput(buf, sizeof(buf));
        if (n > 0) {
            captured.append(buf, static_cast<size_t>(n));
        } else {
            if (std::chrono::steady_clock::now() > deadline) {
                proc.kill();
                if (outErr) *outErr = "Plugin scan timed out (" + std::to_string(timeoutMs) + " ms)";
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }

    // Drain any trailing output
    for (;;) {
        const int n = proc.readProcessOutput(buf, sizeof(buf));
        if (n <= 0) break;
        captured.append(buf, static_cast<size_t>(n));
    }

    const uint32_t exitCode = proc.getExitCode();
    if (exitCode != 0) {
        if (outErr) *outErr = "Plugin crashed or exited with code " + std::to_string(exitCode);
        return false;
    }

    const auto beginPos = captured.find(kJsonBegin);
    const auto endPos = captured.find(kJsonEnd);
    if (beginPos == std::string::npos || endPos == std::string::npos || endPos <= beginPos) {
        if (outErr) *outErr = "Scanner returned malformed output";
        return false;
    }

    const size_t start = beginPos + std::strlen(kJsonBegin);
    outJsonPayload = captured.substr(start, endPos - start);
    return true;
}

bool PluginHostManager::parseDescriptionsFromJson(const std::string& jsonStr,
                                                  std::vector<juce::PluginDescription>& outDescs) {
    try {
        const auto arr = nlohmann::json::parse(jsonStr);
        if (!arr.is_array()) return false;
        for (const auto& item : arr) {
            juce::PluginDescription d;
            bool loadedXml = false;
            if (item.contains("xml") && item["xml"].is_string()) {
                if (auto xml = juce::parseXML(item["xml"].get<std::string>())) {
                    loadedXml = d.loadFromXml(*xml);
                }
            }
            if (!loadedXml) {
                d.name = item.value("name", "");
                d.descriptiveName = item.value("descriptiveName", "");
                d.pluginFormatName = item.value("pluginFormatName", "");
                d.category = item.value("category", "");
                d.manufacturerName = item.value("manufacturerName", "");
                d.version = item.value("version", "");
                d.fileOrIdentifier = item.value("fileOrIdentifier", "");
                d.uniqueId = item.value("uniqueId", 0);
                d.deprecatedUid = item.value("deprecatedUid", 0);
                d.isInstrument = item.value("isInstrument", false);
                d.numInputChannels = item.value("numInputChannels", 2);
                d.numOutputChannels = item.value("numOutputChannels", 2);
                d.hasSharedContainer = item.value("hasSharedContainer", false);
                d.lastFileModTime = juce::Time(item.value("lastFileModTimeMs", int64_t(0)));
            }
            if (d.name.isNotEmpty() && d.pluginFormatName.isNotEmpty()) {
                outDescs.push_back(std::move(d));
            }
        }
        return true;
    } catch (...) {
        return false;
    }
}

bool PluginHostManager::scanSingleOutOfProcess(const std::string& formatName,
                                               const std::string& fileOrIdentifier,
                                               std::vector<juce::PluginDescription>& outDescs,
                                               std::string* outFailureReason,
                                               int timeoutMs) const {
    juce::StringArray args;
    args.add("--scan-one");
    args.add(formatName);
    args.add(fileOrIdentifier);

    std::string payload;
    if (!runScannerProcess(args, payload, outFailureReason, timeoutMs)) {
        return false;
    }
    if (!parseDescriptionsFromJson(payload, outDescs)) {
        if (outFailureReason) *outFailureReason = "Failed to parse scanner JSON";
        return false;
    }
    return true;
}

bool PluginHostManager::startAsyncScan(bool forceFullRescan, ProgressCallback onProgress) {
    if (scanning_.exchange(true)) return false;
    if (scanThread_.joinable()) scanThread_.join();
    cancelRequested_.store(false, std::memory_order_release);

    scanThread_ = std::thread([this, forceFullRescan, onProgress = std::move(onProgress)]() {
        struct Candidate {
            std::string format;
            std::string id;
            int64_t modTimeMs = 0;
        };

        auto publishProgress = [&](const ScanProgress& p) {
            {
                std::lock_guard<std::mutex> lk(mu_);
                progress_ = p;
            }
            if (onProgress) onProgress(p);
        };

        ScanProgress prog{};
        prog.scanning = true;
        prog.currentItem = "Enumerating VST3 / AU plugin bundles...";
        publishProgress(prog);

        // 1. Discover candidates out-of-process
        juce::StringArray listArgs;
        listArgs.add("--list-candidates");
        for (const auto& dir : customSearchDirs()) {
            listArgs.add("--extra-dir");
            listArgs.add(dir);
        }

        std::string listPayload;
        std::string listErr;
        std::vector<Candidate> candidates;
        if (runScannerProcess(listArgs, listPayload, &listErr, 30000)) {
            try {
                const auto arr = nlohmann::json::parse(listPayload);
                if (arr.is_array()) {
                    for (const auto& it : arr) {
                        Candidate c;
                        c.format = it.value("format", "");
                        c.id = it.value("fileOrIdentifier", "");
                        c.modTimeMs = it.value("modTimeMs", int64_t(0));
                        if (!c.format.empty() && !c.id.empty()) candidates.push_back(std::move(c));
                    }
                }
            } catch (...) {
            }
        }

        // Build incremental lookup from existing cache
        std::unordered_map<std::string, std::vector<juce::PluginDescription>> cachedByFile;
        std::set<std::string> blacklistedKeys;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (!forceFullRescan) {
                for (const auto& d : knownPlugins_) {
                    const std::string k = d.pluginFormatName.toStdString() + "|" + d.fileOrIdentifier.toStdString();
                    cachedByFile[k].push_back(d);
                }
                for (const auto& b : blacklist_) {
                    blacklistedKeys.insert(b.format + "|" + b.fileOrIdentifier);
                }
            } else {
                blacklist_.clear();
            }
        }

        std::vector<juce::PluginDescription> updatedPlugins;
        std::vector<BlacklistedPlugin> updatedBlacklist;
        if (!forceFullRescan) {
            std::lock_guard<std::mutex> lk(mu_);
            updatedBlacklist = blacklist_;
        }

        prog.total = static_cast<int>(candidates.size());

        for (size_t i = 0; i < candidates.size(); ++i) {
            if (cancelRequested_.load(std::memory_order_acquire)) break;

            const auto& cand = candidates[i];
            const std::string key = cand.format + "|" + cand.id;
            prog.completed = static_cast<int>(i);
            prog.currentItem = cand.id;
            publishProgress(prog);

            if (!forceFullRescan && blacklistedKeys.count(key) > 0) {
                prog.blacklistedCount = static_cast<int>(updatedBlacklist.size());
                continue;
            }

            // Incremental hit check
            if (!forceFullRescan) {
                auto it = cachedByFile.find(key);
                if (it != cachedByFile.end() && !it->second.empty()) {
                    const int64_t cachedMod = it->second.front().lastFileModTime.toMilliseconds();
                    if (cand.modTimeMs == 0 || cachedMod == cand.modTimeMs) {
                        for (const auto& d : it->second) updatedPlugins.push_back(d);
                        prog.foundCount = static_cast<int>(updatedPlugins.size());
                        continue;
                    }
                }
            }

            // Isolated subprocess validation
            std::vector<juce::PluginDescription> scanned;
            std::string failReason;
            if (scanSingleOutOfProcess(cand.format, cand.id, scanned, &failReason, 12000)) {
                for (auto& d : scanned) updatedPlugins.push_back(std::move(d));
                prog.foundCount = static_cast<int>(updatedPlugins.size());
            } else {
                updatedBlacklist.push_back({cand.format, cand.id, failReason});
                prog.blacklistedCount = static_cast<int>(updatedBlacklist.size());
            }
        }

        std::sort(updatedPlugins.begin(), updatedPlugins.end(),
                  [](const juce::PluginDescription& a, const juce::PluginDescription& b) {
                      return a.name.compareIgnoreCase(b.name) < 0;
                  });

        if (!cancelRequested_.load(std::memory_order_acquire)) {
            {
                std::lock_guard<std::mutex> lk(mu_);
                knownPlugins_ = std::move(updatedPlugins);
                blacklist_ = std::move(updatedBlacklist);
            }
            saveCache();
        }

        prog.scanning = false;
        prog.completed = prog.total;
        prog.currentItem = cancelRequested_.load(std::memory_order_acquire) ? "Scan cancelled." : "Scan complete.";
        publishProgress(prog);
        scanning_.store(false, std::memory_order_release);
    });

    return true;
}

void PluginHostManager::cancelScan() {
    cancelRequested_.store(true, std::memory_order_release);
    if (scanThread_.joinable()) {
        scanThread_.join();
    }
    scanning_.store(false, std::memory_order_release);
}

ScanProgress PluginHostManager::progress() const {
    std::lock_guard<std::mutex> lk(mu_);
    return progress_;
}

std::vector<juce::PluginDescription> PluginHostManager::knownPlugins() const {
    std::lock_guard<std::mutex> lk(mu_);
    return knownPlugins_;
}

std::vector<BlacklistedPlugin> PluginHostManager::blacklist() const {
    std::lock_guard<std::mutex> lk(mu_);
    return blacklist_;
}

void PluginHostManager::clearBlacklist() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        blacklist_.clear();
    }
    saveCache();
}

void PluginHostManager::setFavorite(const std::string& pluginKey, bool favorite) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (favorite) favorites_.insert(pluginKey);
        else favorites_.erase(pluginKey);
    }
    saveCache();
}

bool PluginHostManager::isFavorite(const std::string& pluginKey) const {
    std::lock_guard<std::mutex> lk(mu_);
    return favorites_.count(pluginKey) > 0;
}

std::unique_ptr<juce::AudioPluginInstance> PluginHostManager::createPluginInstance(
    const juce::PluginDescription& desc,
    double sampleRate,
    int blockSize,
    std::string* outError) {
    juce::String errMsg;
    auto inst = formatManager_.createPluginInstance(
        desc,
        sampleRate > 0.0 ? sampleRate : 48000.0,
        std::max(64, blockSize),
        errMsg);
    if (!inst && outError) {
        *outError = errMsg.toStdString();
    }
    return inst;
}

bool PluginHostManager::saveCache() const {
    nlohmann::json root;
    root["version"] = 1;
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto& pArr = root["plugins"];
        pArr = nlohmann::json::array();
        for (const auto& d : knownPlugins_) {
            nlohmann::json item;
            item["name"] = d.name.toStdString();
            item["pluginFormatName"] = d.pluginFormatName.toStdString();
            item["manufacturerName"] = d.manufacturerName.toStdString();
            item["category"] = d.category.toStdString();
            item["fileOrIdentifier"] = d.fileOrIdentifier.toStdString();
            item["uniqueId"] = d.uniqueId;
            if (auto xml = d.createXml()) {
                item["xml"] = xml->toString(juce::XmlElement::TextFormat().singleLine()).toStdString();
            }
            pArr.push_back(std::move(item));
        }

        auto& bArr = root["blacklist"];
        bArr = nlohmann::json::array();
        for (const auto& b : blacklist_) {
            bArr.push_back({{"format", b.format}, {"fileOrIdentifier", b.fileOrIdentifier}, {"reason", b.reason}});
        }

        root["favorites"] = std::vector<std::string>(favorites_.begin(), favorites_.end());
        root["customDirs"] = customDirs_;
    }

    const std::string path = cacheFilePath();
    if (path.empty()) return false;
    juce::File(path).getParentDirectory().createDirectory();
    std::ofstream ofs(path);
    if (!ofs.is_open()) return false;
    ofs << root.dump(2);
    return ofs.good();
}

bool PluginHostManager::loadCache() {
    const std::string path = cacheFilePath();
    if (path.empty()) return false;
    std::ifstream ifs(path);
    if (!ifs.is_open()) return false;

    try {
        nlohmann::json root;
        ifs >> root;
        if (!root.is_object()) return false;

        std::vector<juce::PluginDescription> loadedPlugins;
        if (root.contains("plugins") && root["plugins"].is_array()) {
            parseDescriptionsFromJson(root["plugins"].dump(), loadedPlugins);
        }

        std::vector<BlacklistedPlugin> loadedBlacklist;
        if (root.contains("blacklist") && root["blacklist"].is_array()) {
            for (const auto& b : root["blacklist"]) {
                loadedBlacklist.push_back({
                    b.value("format", ""),
                    b.value("fileOrIdentifier", ""),
                    b.value("reason", "")
                });
            }
        }

        std::set<std::string> loadedFavs;
        if (root.contains("favorites") && root["favorites"].is_array()) {
            for (const auto& f : root["favorites"]) {
                if (f.is_string()) loadedFavs.insert(f.get<std::string>());
            }
        }

        std::vector<std::string> loadedDirs;
        if (root.contains("customDirs") && root["customDirs"].is_array()) {
            for (const auto& d : root["customDirs"]) {
                if (d.is_string()) loadedDirs.push_back(d.get<std::string>());
            }
        }

        std::lock_guard<std::mutex> lk(mu_);
        knownPlugins_ = std::move(loadedPlugins);
        blacklist_ = std::move(loadedBlacklist);
        favorites_ = std::move(loadedFavs);
        customDirs_ = std::move(loadedDirs);
        return true;
    } catch (...) {
        return false;
    }
}

}  // namespace daw::plugins
