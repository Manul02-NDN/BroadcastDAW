#include "recorder/MultitrackRecorder.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>

#include <nlohmann/json.hpp>

namespace daw::recorder {

namespace fs = std::filesystem;

MultitrackRecorder::MultitrackRecorder() {
    for (int i = 0; i < kMaxRecordTracks; ++i) {
        const size_t idx = static_cast<size_t>(i);
        trackArmed_[idx].store(false, std::memory_order_relaxed);
        trackActiveInSession_[idx].store(false, std::memory_order_relaxed);
        if (i < daw::audio::kMaxMixerInputs) {
            trackTap_[idx].store(static_cast<int>(RecordTapPoint::PreFx), std::memory_order_relaxed);
            trackStereo_[idx].store(false, std::memory_order_relaxed);
            trackNames_[idx] = "Ch_" + std::to_string(i + 1);
            vsInputEnabled_[idx].store(true, std::memory_order_relaxed);
            vsTrackLoaded_[idx].store(false, std::memory_order_relaxed);
            vsRings_[idx].prepare(2, kRingCapacityFrames);
        } else if (i < kRecTrackAuxBase) {
            trackTap_[idx].store(static_cast<int>(RecordTapPoint::PostFader), std::memory_order_relaxed);
            trackStereo_[idx].store(true, std::memory_order_relaxed);
            trackNames_[idx] = "Subgroup_" + std::to_string(i - kRecTrackSubgroupBase + 1);
        } else if (i < kRecTrackMasterIndex) {
            trackTap_[idx].store(static_cast<int>(RecordTapPoint::PostFader), std::memory_order_relaxed);
            trackStereo_[idx].store(true, std::memory_order_relaxed);
            trackNames_[idx] = "Aux_" + std::to_string(i - kRecTrackAuxBase + 1);
        } else {
            trackTap_[idx].store(static_cast<int>(RecordTapPoint::PostFader), std::memory_order_relaxed);
            trackStereo_[idx].store(true, std::memory_order_relaxed);
            trackNames_[idx] = "Master_PGM";
            trackArmed_[idx].store(true, std::memory_order_relaxed);  // Master PGM armed by default
        }
        recRings_[idx].prepare(2, kRingCapacityFrames);
    }
}

MultitrackRecorder::~MultitrackRecorder() {
    stopRecording();
    unloadVirtualSoundcheck();
}

void MultitrackRecorder::setTrackArmed(int trackIndex, bool armed) noexcept {
    if (trackIndex >= 0 && trackIndex < kMaxRecordTracks) {
        trackArmed_[static_cast<size_t>(trackIndex)].store(armed, std::memory_order_relaxed);
    }
}

bool MultitrackRecorder::isTrackArmed(int trackIndex) const noexcept {
    if (trackIndex < 0 || trackIndex >= kMaxRecordTracks) return false;
    return trackArmed_[static_cast<size_t>(trackIndex)].load(std::memory_order_relaxed);
}

void MultitrackRecorder::armAllInputs(int activeInputCount, bool armed) noexcept {
    const int n = std::clamp(activeInputCount, 0, daw::audio::kMaxMixerInputs);
    for (int i = 0; i < n; ++i) {
        trackArmed_[static_cast<size_t>(i)].store(armed, std::memory_order_relaxed);
    }
}

void MultitrackRecorder::setTrackTapPoint(int trackIndex, RecordTapPoint tap) noexcept {
    if (trackIndex >= 0 && trackIndex < kMaxRecordTracks) {
        trackTap_[static_cast<size_t>(trackIndex)].store(static_cast<int>(tap), std::memory_order_relaxed);
    }
}

RecordTapPoint MultitrackRecorder::trackTapPoint(int trackIndex) const noexcept {
    if (trackIndex < 0 || trackIndex >= kMaxRecordTracks) return RecordTapPoint::PreFx;
    return static_cast<RecordTapPoint>(trackTap_[static_cast<size_t>(trackIndex)].load(std::memory_order_relaxed));
}

void MultitrackRecorder::setTrackStereo(int trackIndex, bool stereo) noexcept {
    if (trackIndex >= 0 && trackIndex < kMaxRecordTracks) {
        trackStereo_[static_cast<size_t>(trackIndex)].store(stereo, std::memory_order_relaxed);
    }
}

bool MultitrackRecorder::isTrackStereo(int trackIndex) const noexcept {
    if (trackIndex < 0 || trackIndex >= kMaxRecordTracks) return false;
    return trackStereo_[static_cast<size_t>(trackIndex)].load(std::memory_order_relaxed);
}

void MultitrackRecorder::setTrackName(int trackIndex, const std::string& name) {
    if (trackIndex < 0 || trackIndex >= kMaxRecordTracks) return;
    std::lock_guard<std::mutex> lk(metaMu_);
    trackNames_[static_cast<size_t>(trackIndex)] = name;
}

std::string MultitrackRecorder::trackName(int trackIndex) const {
    if (trackIndex < 0 || trackIndex >= kMaxRecordTracks) return {};
    std::lock_guard<std::mutex> lk(metaMu_);
    return trackNames_[static_cast<size_t>(trackIndex)];
}

std::string MultitrackRecorder::currentIsoTimestamp(std::string* outDate, std::string* outTime) {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tmBuf{};
#if defined(_WIN32)
    localtime_s(&tmBuf, &tt);
#else
    localtime_r(&tt, &tmBuf);
#endif
    char dateBuf[16]{};
    char timeBuf[16]{};
    std::snprintf(dateBuf, sizeof(dateBuf), "%04d-%02d-%02d",
                  tmBuf.tm_year + 1900, tmBuf.tm_mon + 1, tmBuf.tm_mday);
    std::snprintf(timeBuf, sizeof(timeBuf), "%02d:%02d:%02d",
                  tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec);
    if (outDate) *outDate = dateBuf;
    if (outTime) *outTime = timeBuf;
    return std::string(dateBuf) + "T" + timeBuf;
}

std::string MultitrackRecorder::sanitizeFilename(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (char c : raw) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '-';
        out.push_back(ok ? c : '_');
    }
    return out.empty() ? "Track" : out;
}

bool MultitrackRecorder::startRecording(const RecordingSessionConfig& cfg, std::string* outError) {
    std::lock_guard<std::mutex> lk(recCtrlMu_);
    if (recordingActive_.load(std::memory_order_acquire)) {
        if (outError) *outError = "Recording is already active";
        return false;
    }

    int armedCount = 0;
    for (int i = 0; i < kMaxRecordTracks; ++i) {
        if (trackArmed_[static_cast<size_t>(i)].load(std::memory_order_relaxed)) ++armedCount;
    }
    if (armedCount == 0) {
        if (outError) *outError = "No tracks armed for recording";
        return false;
    }

    std::string dateStr, timeStr;
    currentIsoTimestamp(&dateStr, &timeStr);
    std::string safeTime = timeStr;
    std::replace(safeTime.begin(), safeTime.end(), ':', '-');

    const fs::path base = cfg.baseDirectory.empty()
                              ? (fs::temp_directory_path() / "BroadcastDAW_Recordings")
                              : fs::path(cfg.baseDirectory);
    const std::string folderName = dateStr + "_" + safeTime + "_" + sanitizeFilename(cfg.sessionName);
    const fs::path sessionDir = base / folderName;
    const fs::path audioDir = sessionDir / "Audio";

    std::error_code ec;
    fs::create_directories(audioDir, ec);
    if (ec) {
        if (outError) *outError = "Failed to create session directory: " + ec.message();
        return false;
    }

    activeConfig_ = cfg;
    activeConfig_.sampleRate = cfg.sampleRate > 0 ? cfg.sampleRate : 48000;
    currentSessionDir_ = sessionDir.string();
    activeSessionFiles_.clear();
    recordedFrames_.store(0, std::memory_order_relaxed);
    diskWriteErrors_.store(0, std::memory_order_relaxed);
    headerFlushes_.store(0, std::memory_order_relaxed);
    maxRingUsagePct_.store(0.0, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> mlk(metaMu_);
        markers_.clear();
    }

    // Open BWF/RF64 writer for every armed track
    for (int i = 0; i < kMaxRecordTracks; ++i) {
        const size_t idx = static_cast<size_t>(i);
        trackActiveInSession_[idx].store(false, std::memory_order_relaxed);
        recRings_[idx].reset();

        if (!trackArmed_[idx].load(std::memory_order_relaxed)) continue;

        const std::string tName = sanitizeFilename(trackName(i));
        char prefix[16];
        std::snprintf(prefix, sizeof(prefix), "%03d_", i + 1);
        const std::string relName = std::string("Audio/") + prefix + tName + ".wav";
        const fs::path fullPath = sessionDir / relName;

        const uint16_t numCh = trackStereo_[idx].load(std::memory_order_relaxed) ? 2u : 1u;
        BwfMetadata meta;
        meta.description = cfg.sessionName + " - " + trackName(i);
        meta.originator = "BroadcastDAW";
        meta.originationDate = dateStr;
        meta.originationTime = timeStr;
        meta.timeReferenceSamples = 0;

        writers_[idx].setRf64ThresholdBytes(cfg.rf64ThresholdBytes);
        if (!writers_[idx].open(fullPath.string(), activeConfig_.sampleRate, numCh, cfg.bitDepth, meta)) {
            // Rollback opened writers cleanly
            for (int j = 0; j < i; ++j) {
                if (writers_[static_cast<size_t>(j)].isOpen()) writers_[static_cast<size_t>(j)].close();
                trackActiveInSession_[static_cast<size_t>(j)].store(false, std::memory_order_relaxed);
            }
            if (outError) *outError = "Failed to open WAV file: " + fullPath.string();
            return false;
        }

        trackActiveInSession_[idx].store(true, std::memory_order_release);
        activeSessionFiles_.emplace_back(i, relName);
    }

    // Write initial manifest immediately for crash recovery
    writeSessionManifest(currentSessionDir_, activeConfig_, activeSessionFiles_, {});

    writerStop_.store(false, std::memory_order_release);
    recordingActive_.store(true, std::memory_order_release);
    writerThread_ = std::thread([this]() { diskWriterLoop(); });
    return true;
}

void MultitrackRecorder::stopRecording() {
    std::lock_guard<std::mutex> lk(recCtrlMu_);
    if (!recordingActive_.load(std::memory_order_acquire) && !writerThread_.joinable()) {
        return;
    }

    // First stop RT producer from pushing new frames
    recordingActive_.store(false, std::memory_order_release);
    // Signal writer thread to drain remaining frames and exit
    writerStop_.store(true, std::memory_order_release);
    if (writerThread_.joinable()) {
        writerThread_.join();
    }

    std::vector<CueMarker> finalMarkers;
    {
        std::lock_guard<std::mutex> mlk(metaMu_);
        finalMarkers = markers_;
    }

    for (int i = 0; i < kMaxRecordTracks; ++i) {
        const size_t idx = static_cast<size_t>(i);
        if (writers_[idx].isOpen()) {
            writers_[idx].close(finalMarkers);
        }
        trackActiveInSession_[idx].store(false, std::memory_order_release);
    }

    if (!currentSessionDir_.empty()) {
        writeSessionManifest(currentSessionDir_, activeConfig_, activeSessionFiles_, finalMarkers);

        // Export markers.csv for post-production DAWs (Reaper / Resolve / Premiere)
        if (!finalMarkers.empty()) {
            std::ofstream csv(fs::path(currentSessionDir_) / "markers.csv");
            if (csv.is_open()) {
                csv << "Index,Sample,TimeSeconds,WallClock,Label\n";
                for (size_t i = 0; i < finalMarkers.size(); ++i) {
                    const double sec = activeConfig_.sampleRate > 0
                                           ? static_cast<double>(finalMarkers[i].samplePosition) /
                                                 static_cast<double>(activeConfig_.sampleRate)
                                           : 0.0;
                    csv << (i + 1) << "," << finalMarkers[i].samplePosition << ","
                        << sec << "," << finalMarkers[i].wallClockIso << ",\""
                        << finalMarkers[i].label << "\"\n";
                }
            }
        }
        lastRecordedSessionDir_ = currentSessionDir_;
    }
}

void MultitrackRecorder::dropMarker(const std::string& label) {
    if (!recordingActive_.load(std::memory_order_acquire)) return;
    CueMarker m;
    m.samplePosition = recordedFrames_.load(std::memory_order_relaxed);
    m.wallClockIso = currentIsoTimestamp();
    std::lock_guard<std::mutex> lk(metaMu_);
    m.label = label.empty() ? ("Marker " + std::to_string(markers_.size() + 1)) : label;
    markers_.push_back(std::move(m));
}

std::vector<CueMarker> MultitrackRecorder::markers() const {
    std::lock_guard<std::mutex> lk(metaMu_);
    return markers_;
}

void MultitrackRecorder::pushTrackAudioRT(int trackIndex, RecordTapPoint tap,
                                          const float* left, const float* right,
                                          int numSamples) noexcept {
    if (!recordingActive_.load(std::memory_order_acquire) || numSamples <= 0) return;
    if (trackIndex < 0 || trackIndex >= kMaxRecordTracks) return;

    const size_t idx = static_cast<size_t>(trackIndex);
    if (!trackActiveInSession_[idx].load(std::memory_order_acquire)) return;
    if (trackTap_[idx].load(std::memory_order_relaxed) != static_cast<int>(tap)) return;

    const float* planes[2] = {left, right ? right : left};
    recRings_[idx].writePlanar(planes, 2, static_cast<uint32_t>(numSamples));
}

void MultitrackRecorder::advanceRecordedFramesRT(int numSamples) noexcept {
    if (recordingActive_.load(std::memory_order_acquire) && numSamples > 0) {
        recordedFrames_.fetch_add(static_cast<uint64_t>(numSamples), std::memory_order_relaxed);
    }
}

void MultitrackRecorder::diskWriterLoop() {
    constexpr uint32_t kChunk = 4096;
    std::vector<float> bufL(kChunk, 0.0f);
    std::vector<float> bufR(kChunk, 0.0f);
    float* dstPlanes[2] = {bufL.data(), bufR.data()};

    const auto flushPeriod = std::chrono::milliseconds(std::max<uint32_t>(200, activeConfig_.headerFlushIntervalMs));
    auto nextFlush = std::chrono::steady_clock::now() + flushPeriod;

    auto drainAll = [&](bool finalDrain) -> bool {
        bool didWork = false;
        double peakUsage = 0.0;
        for (int i = 0; i < kMaxRecordTracks; ++i) {
            const size_t idx = static_cast<size_t>(i);
            if (!writers_[idx].isOpen()) continue;

            uint32_t avail = recRings_[idx].availableToRead();
            const double usage = (static_cast<double>(avail) / static_cast<double>(kRingCapacityFrames)) * 100.0;
            if (usage > peakUsage) peakUsage = usage;

            while (avail >= (finalDrain ? 1u : 1024u)) {
                const uint32_t toRead = std::min(avail, kChunk);
                const uint32_t got = recRings_[idx].readPlanar(dstPlanes, 2, toRead);
                if (got > 0) {
                    if (!writers_[idx].writePlanar(bufL.data(), bufR.data(), got)) {
                        diskWriteErrors_.fetch_add(1, std::memory_order_relaxed);
                    }
                    didWork = true;
                } else {
                    break;
                }
                avail = recRings_[idx].availableToRead();
            }
        }
        maxRingUsagePct_.store(peakUsage, std::memory_order_relaxed);
        return didWork;
    };

    while (!writerStop_.load(std::memory_order_acquire)) {
        const bool worked = drainAll(false);

        const auto now = std::chrono::steady_clock::now();
        if (now >= nextFlush) {
            for (int i = 0; i < kMaxRecordTracks; ++i) {
                const size_t idx = static_cast<size_t>(i);
                if (writers_[idx].isOpen()) {
                    writers_[idx].flushHeader(false);
                }
            }
            headerFlushes_.fetch_add(1, std::memory_order_relaxed);
            nextFlush = now + flushPeriod;
        }

        if (!worked) {
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
    }

    // Final complete drain of all remaining samples before closing
    drainAll(true);
}

bool MultitrackRecorder::writeSessionManifest(
    const std::string& sessionDir,
    const RecordingSessionConfig& cfg,
    const std::vector<std::pair<int, std::string>>& trackFiles,
    const std::vector<CueMarker>& recordedMarkers) const {
    nlohmann::json j;
    j["version"] = 1;
    j["sessionName"] = cfg.sessionName;
    j["sampleRate"] = cfg.sampleRate;
    j["bitDepth"] = static_cast<int>(cfg.bitDepth);
    j["totalFrames"] = recordedFrames_.load(std::memory_order_relaxed);

    auto& tArr = j["tracks"];
    tArr = nlohmann::json::array();
    for (const auto& [trackIdx, relPath] : trackFiles) {
        tArr.push_back({
            {"trackIndex", trackIdx},
            {"name", trackName(trackIdx)},
            {"stereo", isTrackStereo(trackIdx)},
            {"tapPoint", static_cast<int>(trackTapPoint(trackIdx))},
            {"file", relPath}
        });
    }

    auto& mArr = j["markers"];
    mArr = nlohmann::json::array();
    for (const auto& m : recordedMarkers) {
        mArr.push_back({
            {"samplePosition", m.samplePosition},
            {"label", m.label},
            {"wallClock", m.wallClockIso}
        });
    }

    std::ofstream ofs(fs::path(sessionDir) / "session_manifest.json");
    if (!ofs.is_open()) return false;
    ofs << j.dump(2);
    return ofs.good();
}

// ============================================================================
// Virtual Soundcheck (Multitrack Playback through Live Mixer)
// ============================================================================
bool MultitrackRecorder::loadVirtualSoundcheckSession(const std::string& sessionDir, std::string* outError) {
    unloadVirtualSoundcheck();

    std::lock_guard<std::mutex> lk(vsCtrlMu_);
    const fs::path dir(sessionDir);
    if (!fs::exists(dir) || !fs::is_directory(dir)) {
        if (outError) *outError = "Session directory not found: " + sessionDir;
        return false;
    }

    int loadedCount = 0;
    uint64_t maxFrames = 0;
    uint32_t detectedSr = 48000;
    vsMarkers_.clear();

    const fs::path manifestPath = dir / "session_manifest.json";
    if (fs::exists(manifestPath)) {
        try {
            std::ifstream ifs(manifestPath);
            nlohmann::json j;
            ifs >> j;
            detectedSr = j.value("sampleRate", 48000u);

            if (j.contains("tracks") && j["tracks"].is_array()) {
                for (const auto& t : j["tracks"]) {
                    const int idx = t.value("trackIndex", -1);
                    const std::string rel = t.value("file", "");
                    if (idx < 0 || idx >= daw::audio::kMaxMixerInputs || rel.empty()) continue;

                    const fs::path wavPath = dir / rel;
                    if (vsReaders_[static_cast<size_t>(idx)].open(wavPath.string())) {
                        vsRings_[static_cast<size_t>(idx)].reset();
                        vsTrackLoaded_[static_cast<size_t>(idx)].store(true, std::memory_order_release);
                        maxFrames = std::max(maxFrames, vsReaders_[static_cast<size_t>(idx)].totalFrames());
                        detectedSr = vsReaders_[static_cast<size_t>(idx)].sampleRate();
                        ++loadedCount;
                    }
                }
            }

            if (j.contains("markers") && j["markers"].is_array()) {
                for (const auto& m : j["markers"]) {
                    vsMarkers_.push_back({
                        m.value("samplePosition", uint64_t(0)),
                        m.value("label", ""),
                        m.value("wallClock", "")
                    });
                }
            }
        } catch (...) {
            if (outError) *outError = "Failed to parse session_manifest.json";
            return false;
        }
    } else {
        // Fallback: load sorted .wav files sequentially onto Input Channels 0..31
        std::vector<fs::path> wavs;
        const fs::path searchDir = fs::exists(dir / "Audio") ? (dir / "Audio") : dir;
        for (const auto& entry : fs::directory_iterator(searchDir)) {
            if (entry.is_regular_file() && entry.path().extension() == ".wav") {
                wavs.push_back(entry.path());
            }
        }
        std::sort(wavs.begin(), wavs.end());
        for (size_t i = 0; i < std::min<size_t>(wavs.size(), daw::audio::kMaxMixerInputs); ++i) {
            if (vsReaders_[i].open(wavs[i].string())) {
                vsRings_[i].reset();
                vsTrackLoaded_[i].store(true, std::memory_order_release);
                maxFrames = std::max(maxFrames, vsReaders_[i].totalFrames());
                detectedSr = vsReaders_[i].sampleRate();
                ++loadedCount;
            }
        }
    }

    if (loadedCount == 0) {
        if (outError) *outError = "No playable WAV tracks found in session directory";
        return false;
    }

    vsSessionDir_ = sessionDir;
    vsLoadedTrackCount_.store(loadedCount, std::memory_order_relaxed);
    vsTotalFrames_.store(maxFrames, std::memory_order_relaxed);
    vsSampleRate_.store(detectedSr, std::memory_order_relaxed);
    vsPlayheadFrames_.store(0, std::memory_order_relaxed);
    vsSeekTarget_.store(0, std::memory_order_relaxed);
    vsSeekRequested_.store(true, std::memory_order_release);
    vsPlaying_.store(false, std::memory_order_release);

    vsStopThread_.store(false, std::memory_order_release);
    vsReaderThread_ = std::thread([this]() { playbackReaderLoop(); });
    return true;
}

void MultitrackRecorder::unloadVirtualSoundcheck() {
    std::lock_guard<std::mutex> lk(vsCtrlMu_);
    vsPlaying_.store(false, std::memory_order_release);
    vsEnabled_.store(false, std::memory_order_release);
    vsStopThread_.store(true, std::memory_order_release);
    if (vsReaderThread_.joinable()) {
        vsReaderThread_.join();
    }
    for (int i = 0; i < daw::audio::kMaxMixerInputs; ++i) {
        const size_t idx = static_cast<size_t>(i);
        vsTrackLoaded_[idx].store(false, std::memory_order_release);
        vsReaders_[idx].close();
        vsRings_[idx].reset();
    }
    vsLoadedTrackCount_.store(0, std::memory_order_relaxed);
    vsTotalFrames_.store(0, std::memory_order_relaxed);
    vsPlayheadFrames_.store(0, std::memory_order_relaxed);
    vsSessionDir_.clear();
}

void MultitrackRecorder::setVirtualSoundcheckEnabled(bool enabled) noexcept {
    vsEnabled_.store(enabled, std::memory_order_release);
}

void MultitrackRecorder::setInputVirtualSoundcheckEnabled(int inputChannel, bool enabled) noexcept {
    if (inputChannel >= 0 && inputChannel < daw::audio::kMaxMixerInputs) {
        vsInputEnabled_[static_cast<size_t>(inputChannel)].store(enabled, std::memory_order_relaxed);
    }
}

bool MultitrackRecorder::isInputVirtualSoundcheckEnabled(int inputChannel) const noexcept {
    if (inputChannel < 0 || inputChannel >= daw::audio::kMaxMixerInputs) return false;
    return vsInputEnabled_[static_cast<size_t>(inputChannel)].load(std::memory_order_relaxed);
}

void MultitrackRecorder::playVirtualSoundcheck() noexcept {
    if (vsLoadedTrackCount_.load(std::memory_order_relaxed) > 0) {
        vsPlaying_.store(true, std::memory_order_release);
    }
}

void MultitrackRecorder::pauseVirtualSoundcheck() noexcept {
    vsPlaying_.store(false, std::memory_order_release);
}

void MultitrackRecorder::stopVirtualSoundcheck() {
    vsPlaying_.store(false, std::memory_order_release);
    seekVirtualSoundcheck(0);
}

void MultitrackRecorder::seekVirtualSoundcheck(uint64_t framePosition) {
    const uint64_t total = vsTotalFrames_.load(std::memory_order_relaxed);
    const uint64_t clamped = total > 0 ? std::min(framePosition, total - 1) : 0;
    vsSeekTarget_.store(clamped, std::memory_order_relaxed);
    vsPlayheadFrames_.store(clamped, std::memory_order_relaxed);
    vsSeekRequested_.store(true, std::memory_order_release);
}

bool MultitrackRecorder::jumpToNextMarker() {
    std::lock_guard<std::mutex> lk(vsCtrlMu_);
    const uint64_t pos = vsPlayheadFrames_.load(std::memory_order_relaxed);
    for (const auto& m : vsMarkers_) {
        if (m.samplePosition > pos + 4800) {
            seekVirtualSoundcheck(m.samplePosition);
            return true;
        }
    }
    return false;
}

bool MultitrackRecorder::jumpToPreviousMarker() {
    std::lock_guard<std::mutex> lk(vsCtrlMu_);
    const uint64_t pos = vsPlayheadFrames_.load(std::memory_order_relaxed);
    for (auto it = vsMarkers_.rbegin(); it != vsMarkers_.rend(); ++it) {
        if (it->samplePosition + 24000 < pos) {
            seekVirtualSoundcheck(it->samplePosition);
            return true;
        }
    }
    seekVirtualSoundcheck(0);
    return true;
}

void MultitrackRecorder::playbackReaderLoop() {
    constexpr uint32_t kChunk = 2048;
    constexpr uint32_t kLowWater = kRingCapacityFrames / 2;
    std::vector<float> bufL(kChunk, 0.0f);
    std::vector<float> bufR(kChunk, 0.0f);
    const float* srcPlanes[2] = {bufL.data(), bufR.data()};

    while (!vsStopThread_.load(std::memory_order_acquire)) {
        if (vsSeekRequested_.exchange(false, std::memory_order_acq_rel)) {
            vsSeeking_.store(true, std::memory_order_release);
            // Wait briefly if RT thread is currently mid-readPlanar (a few microseconds at most)
            while (vsRtInRead_.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
            const uint64_t target = vsSeekTarget_.load(std::memory_order_relaxed);
            for (int i = 0; i < daw::audio::kMaxMixerInputs; ++i) {
                const size_t idx = static_cast<size_t>(i);
                if (!vsTrackLoaded_[idx].load(std::memory_order_relaxed)) continue;
                vsRings_[idx].reset();
                vsReaders_[idx].seekToFrame(target);
                const uint32_t prefill = vsReaders_[idx].readPlanar(bufL.data(), bufR.data(), kChunk);
                if (prefill > 0) {
                    vsRings_[idx].writePlanar(srcPlanes, 2, prefill);
                }
            }
            vsSeeking_.store(false, std::memory_order_release);
        }

        bool didWork = false;
        const bool loop = vsLooping_.load(std::memory_order_relaxed);

        for (int i = 0; i < daw::audio::kMaxMixerInputs; ++i) {
            const size_t idx = static_cast<size_t>(i);
            if (!vsTrackLoaded_[idx].load(std::memory_order_relaxed)) continue;

            if (vsRings_[idx].availableToRead() < kLowWater && vsRings_[idx].availableToWrite() >= kChunk) {
                uint32_t got = vsReaders_[idx].readPlanar(bufL.data(), bufR.data(), kChunk);
                if (got < kChunk && loop && vsReaders_[idx].totalFrames() > 0) {
                    vsReaders_[idx].seekToFrame(0);
                    const uint32_t rem = kChunk - got;
                    const uint32_t got2 = vsReaders_[idx].readPlanar(bufL.data() + got, bufR.data() + got, rem);
                    got += got2;
                }
                if (got > 0) {
                    vsRings_[idx].writePlanar(srcPlanes, 2, got);
                    didWork = true;
                }
            }
        }

        if (!didWork) {
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
    }
}

bool MultitrackRecorder::readVirtualSoundcheckRT(int inputCh, float* outL, float* outR, int numSamples) noexcept {
    if (!vsEnabled_.load(std::memory_order_acquire)) return false;
    if (inputCh < 0 || inputCh >= daw::audio::kMaxMixerInputs) return false;
    const size_t idx = static_cast<size_t>(inputCh);
    if (!vsInputEnabled_[idx].load(std::memory_order_relaxed)) return false;
    if (!vsTrackLoaded_[idx].load(std::memory_order_acquire)) return false;

    if (!vsPlaying_.load(std::memory_order_acquire) || vsSeeking_.load(std::memory_order_acquire)) {
        if (outL) std::memset(outL, 0, static_cast<size_t>(numSamples) * sizeof(float));
        if (outR) std::memset(outR, 0, static_cast<size_t>(numSamples) * sizeof(float));
        return true;
    }

    vsRtInRead_.store(true, std::memory_order_release);
    if (!vsSeeking_.load(std::memory_order_acquire)) {
        float* dstPlanes[2] = {outL, outR};
        vsRings_[idx].readPlanar(dstPlanes, 2, static_cast<uint32_t>(numSamples));
    } else {
        if (outL) std::memset(outL, 0, static_cast<size_t>(numSamples) * sizeof(float));
        if (outR) std::memset(outR, 0, static_cast<size_t>(numSamples) * sizeof(float));
    }
    vsRtInRead_.store(false, std::memory_order_release);
    return true;
}

void MultitrackRecorder::advanceVirtualSoundcheckRT(int numSamples) noexcept {
    if (!vsEnabled_.load(std::memory_order_acquire) || !vsPlaying_.load(std::memory_order_acquire) || numSamples <= 0) {
        return;
    }
    const uint64_t total = vsTotalFrames_.load(std::memory_order_relaxed);
    if (total == 0) return;

    uint64_t nextPos = vsPlayheadFrames_.load(std::memory_order_relaxed) + static_cast<uint64_t>(numSamples);
    if (nextPos >= total) {
        if (vsLooping_.load(std::memory_order_relaxed)) {
            nextPos %= total;
        } else {
            nextPos = total;
            vsPlaying_.store(false, std::memory_order_release);
        }
    }
    vsPlayheadFrames_.store(nextPos, std::memory_order_relaxed);
}

RecorderTelemetry MultitrackRecorder::recorderTelemetry() const {
    RecorderTelemetry t{};
    t.recording = recordingActive_.load(std::memory_order_acquire);
    t.recordedFrames = recordedFrames_.load(std::memory_order_relaxed);
    t.maxRingUsagePercent = maxRingUsagePct_.load(std::memory_order_relaxed);
    t.diskWriteErrors = diskWriteErrors_.load(std::memory_order_relaxed);
    t.headerFlushes = headerFlushes_.load(std::memory_order_relaxed);

    uint64_t bytesPerSec = 0;
    uint32_t sr = 48000;
    uint16_t bps = 4;
    {
        std::lock_guard<std::mutex> lk(recCtrlMu_);
        sr = activeConfig_.sampleRate > 0 ? activeConfig_.sampleRate : 48000;
        bps = (activeConfig_.bitDepth == RecordBitDepth::Float32) ? 4 : 3;
        t.currentSessionDir = currentSessionDir_;
    }
    t.elapsedSeconds = sr > 0 ? static_cast<double>(t.recordedFrames) / static_cast<double>(sr) : 0.0;

    for (int i = 0; i < kMaxRecordTracks; ++i) {
        const size_t idx = static_cast<size_t>(i);
        if (trackArmed_[idx].load(std::memory_order_relaxed)) {
            ++t.armedTrackCount;
            const uint32_t ch = trackStereo_[idx].load(std::memory_order_relaxed) ? 2u : 1u;
            bytesPerSec += uint64_t(sr) * ch * bps;
        }
        t.ringOverruns += recRings_[idx].overruns();
    }

    std::error_code ec;
    const fs::path spaceCheckPath = t.currentSessionDir.empty() ? fs::temp_directory_path() : fs::path(t.currentSessionDir);
    const auto sp = fs::space(spaceCheckPath, ec);
    if (!ec) {
        t.freeDiskSpaceGb = static_cast<double>(sp.available) / (1024.0 * 1024.0 * 1024.0);
        if (bytesPerSec > 0) {
            t.estimatedRemainingMinutes = (static_cast<double>(sp.available) / static_cast<double>(bytesPerSec)) / 60.0;
        }
    }
    return t;
}

VirtualSoundcheckStatus MultitrackRecorder::virtualSoundcheckStatus() const {
    VirtualSoundcheckStatus s{};
    s.enabled = vsEnabled_.load(std::memory_order_acquire);
    s.playing = vsPlaying_.load(std::memory_order_acquire);
    s.looping = vsLooping_.load(std::memory_order_relaxed);
    s.loadedTracks = vsLoadedTrackCount_.load(std::memory_order_relaxed);
    s.positionFrames = vsPlayheadFrames_.load(std::memory_order_relaxed);
    s.totalFrames = vsTotalFrames_.load(std::memory_order_relaxed);
    s.sampleRate = vsSampleRate_.load(std::memory_order_relaxed);
    for (int i = 0; i < daw::audio::kMaxMixerInputs; ++i) {
        s.playbackUnderruns += vsRings_[static_cast<size_t>(i)].underruns();
    }
    std::lock_guard<std::mutex> lk(vsCtrlMu_);
    s.loadedSessionDir = vsSessionDir_;
    return s;
}

std::string MultitrackRecorder::lastRecordedSessionDir() const {
    std::lock_guard<std::mutex> lk(recCtrlMu_);
    return lastRecordedSessionDir_;
}

}  // namespace daw::recorder
