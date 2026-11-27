#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>

namespace daw::plugins {

struct BlacklistedPlugin {
    std::string format;
    std::string fileOrIdentifier;
    std::string reason;
};

struct ScanProgress {
    bool scanning = false;
    int completed = 0;
    int total = 0;
    int foundCount = 0;
    int blacklistedCount = 0;
    std::string currentItem;
};

// Manages third-party VST3 & AudioUnit plugin discovery (via isolated out-of-process
// `daw-plugin-scanner`), persistent plugin database + blacklist cache, favorites,
// and live plugin instantiation.
class PluginHostManager {
public:
    PluginHostManager();
    ~PluginHostManager();

    PluginHostManager(const PluginHostManager&) = delete;
    PluginHostManager& operator=(const PluginHostManager&) = delete;

    // Cache file path (defaults to ~/Library/Application Support/BroadcastDAW/plugins_cache.json)
    void setCacheFilePath(const std::string& path);
    std::string cacheFilePath() const;
    bool loadCache();
    bool saveCache() const;

    // Scanner binary resolution (automatically locates `daw-plugin-scanner` next to executable)
    void setScannerExecutablePath(const std::string& path);
    std::string findScannerExecutable() const;

    // Custom scan directories
    void addCustomSearchDir(const std::string& dir);
    std::vector<std::string> customSearchDirs() const;

    // Async out-of-process scan (incremental unless forceFullRescan == true)
    using ProgressCallback = std::function<void(const ScanProgress&)>;
    bool startAsyncScan(bool forceFullRescan = false, ProgressCallback onProgress = nullptr);
    void cancelScan();
    bool isScanning() const noexcept { return scanning_.load(std::memory_order_acquire); }
    ScanProgress progress() const;

    // Synchronous single-candidate out-of-process scan (useful for tests and manual re-verify)
    bool scanSingleOutOfProcess(const std::string& formatName,
                                const std::string& fileOrIdentifier,
                                std::vector<juce::PluginDescription>& outDescs,
                                std::string* outFailureReason = nullptr,
                                int timeoutMs = 12000) const;

    // Catalog queries
    std::vector<juce::PluginDescription> knownPlugins() const;
    std::vector<BlacklistedPlugin> blacklist() const;
    void clearBlacklist();

    void setFavorite(const std::string& pluginKey, bool favorite);
    bool isFavorite(const std::string& pluginKey) const;
    static std::string makePluginKey(const juce::PluginDescription& desc);

    // Instantiation (call on Message/UI thread!)
    std::unique_ptr<juce::AudioPluginInstance> createPluginInstance(
        const juce::PluginDescription& desc,
        double sampleRate,
        int blockSize,
        std::string* outError = nullptr);

private:
    bool runScannerProcess(const juce::StringArray& args,
                           std::string& outJsonPayload,
                           std::string* outErr,
                           int timeoutMs) const;

    static bool parseDescriptionsFromJson(const std::string& jsonStr,
                                          std::vector<juce::PluginDescription>& outDescs);

    juce::AudioPluginFormatManager formatManager_;

    mutable std::mutex mu_;
    std::string cachePath_;
    std::string customScannerPath_;
    std::vector<std::string> customDirs_;
    std::vector<juce::PluginDescription> knownPlugins_;
    std::vector<BlacklistedPlugin> blacklist_;
    std::set<std::string> favorites_;
    ScanProgress progress_{};

    std::atomic<bool> scanning_{false};
    std::atomic<bool> cancelRequested_{false};
    std::thread scanThread_;
};

}  // namespace daw::plugins
