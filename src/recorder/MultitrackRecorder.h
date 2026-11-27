#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "audio/io/IoPatchbay.h"
#include "core/PlanarSpscRingBuffer.h"
#include "recorder/BwfRf64Writer.h"

namespace daw::recorder {

// Track slot indexing across all recordable mixer buses:
//   [0..31]  Input Channels 0..31
//   [32..35] Subgroups 0..3
//   [36..39] Aux Buses 0..3
//   [40]     Master Broadcast PGM
constexpr int kRecTrackInputBase    = 0;
constexpr int kRecTrackSubgroupBase = daw::audio::kMaxMixerInputs;                           // 32
constexpr int kRecTrackAuxBase      = kRecTrackSubgroupBase + daw::audio::kNumSubgroups;     // 36
constexpr int kRecTrackMasterIndex  = kRecTrackAuxBase + daw::audio::kNumAuxBuses;           // 40
constexpr int kMaxRecordTracks      = kRecTrackMasterIndex + 1;                              // 41

enum class RecordTapPoint : int {
    PreFx = 0,          // Raw input after Trim/Phase/HPF, before VST3/AU Insert Rack
    PostFxPreFader = 1, // After Insert Rack & Input PDC, independent of live fader rides
    PostFader = 2       // Exact post-fader/post-pan stem as mixed
};

struct RecordingSessionConfig {
    std::string baseDirectory;
    std::string sessionName = "BroadcastSession";
    uint32_t sampleRate = 48000;
    RecordBitDepth bitDepth = RecordBitDepth::Float32;
    uint32_t headerFlushIntervalMs = 5000;  // Crash-safe periodic WAV/RF64 header flush
    uint64_t rf64ThresholdBytes = BwfRf64Writer::kDefaultRf64ThresholdBytes;
};

struct RecorderTelemetry {
    bool recording = false;
    int armedTrackCount = 0;
    uint64_t recordedFrames = 0;
    double elapsedSeconds = 0.0;
    double maxRingUsagePercent = 0.0;
    uint64_t ringOverruns = 0;
    uint64_t diskWriteErrors = 0;
    uint64_t headerFlushes = 0;
    double freeDiskSpaceGb = 0.0;
    double estimatedRemainingMinutes = 0.0;
    std::string currentSessionDir;
};

struct VirtualSoundcheckStatus {
    bool enabled = false;
    bool playing = false;
    bool looping = true;
    int loadedTracks = 0;
    uint64_t positionFrames = 0;
    uint64_t totalFrames = 0;
    uint32_t sampleRate = 48000;
    uint64_t playbackUnderruns = 0;
    std::string loadedSessionDir;
};

// High-reliability Lock-Free Multitrack Recorder (WAV / BWF / RF64) + Virtual Soundcheck Engine.
//
// RT-Safety Contract:
//  - pushTrackAudioRT(), advanceRecordedFramesRT(), and readVirtualSoundcheckRT() are 100% lock-free,
//    allocation-free, and syscall-free.
//  - All file I/O, WAV/RF64 header patching, and disk playback buffering occur on dedicated worker threads.
class MultitrackRecorder {
public:
    MultitrackRecorder();
    ~MultitrackRecorder();

    MultitrackRecorder(const MultitrackRecorder&) = delete;
    MultitrackRecorder& operator=(const MultitrackRecorder&) = delete;

    // ---- Per-Track Arm & Tap Configuration (Lock-Free) ----
    void setTrackArmed(int trackIndex, bool armed) noexcept;
    bool isTrackArmed(int trackIndex) const noexcept;
    void armAllInputs(int activeInputCount, bool armed) noexcept;

    void setTrackTapPoint(int trackIndex, RecordTapPoint tap) noexcept;
    RecordTapPoint trackTapPoint(int trackIndex) const noexcept;

    void setTrackStereo(int trackIndex, bool stereo) noexcept;
    bool isTrackStereo(int trackIndex) const noexcept;

    void setTrackName(int trackIndex, const std::string& name);
    std::string trackName(int trackIndex) const;

    // ---- Recording Session Lifecycle (Non-RT) ----
    bool startRecording(const RecordingSessionConfig& cfg, std::string* outError = nullptr);
    void stopRecording();
    bool isRecording() const noexcept { return recordingActive_.load(std::memory_order_acquire); }

    // Live Cue Markers (can be called anytime while recording; embedded into BWF + markers.csv)
    void dropMarker(const std::string& label);
    std::vector<CueMarker> markers() const;

    // ---- Virtual Soundcheck (Multitrack Playback through Live Mixer) ----
    bool loadVirtualSoundcheckSession(const std::string& sessionDir, std::string* outError = nullptr);
    void unloadVirtualSoundcheck();

    void setVirtualSoundcheckEnabled(bool enabled) noexcept;
    bool isVirtualSoundcheckEnabled() const noexcept { return vsEnabled_.load(std::memory_order_acquire); }

    // Per-input channel override: allows keeping e.g. Host Mic LIVE while band channels play from disk!
    void setInputVirtualSoundcheckEnabled(int inputChannel, bool enabled) noexcept;
    bool isInputVirtualSoundcheckEnabled(int inputChannel) const noexcept;

    void playVirtualSoundcheck() noexcept;
    void pauseVirtualSoundcheck() noexcept;
    void stopVirtualSoundcheck();
    void seekVirtualSoundcheck(uint64_t framePosition);
    void setVirtualSoundcheckLooping(bool loop) noexcept { vsLooping_.store(loop, std::memory_order_relaxed); }
    bool isVirtualSoundcheckLooping() const noexcept { return vsLooping_.load(std::memory_order_relaxed); }
    bool jumpToNextMarker();
    bool jumpToPreviousMarker();

    // ---- Real-Time Audio Thread Interface (100% Lock-Free & Allocation-Free) ----
    bool isRecordingRT() const noexcept { return recordingActive_.load(std::memory_order_acquire); }

    void pushTrackAudioRT(int trackIndex, RecordTapPoint tap,
                          const float* left, const float* right, int numSamples) noexcept;
    void advanceRecordedFramesRT(int numSamples) noexcept;

    // Returns true if input channel `inputCh` received Virtual Soundcheck audio into `outL`/`outR`.
    bool readVirtualSoundcheckRT(int inputCh, float* outL, float* outR, int numSamples) noexcept;
    void advanceVirtualSoundcheckRT(int numSamples) noexcept;

    // ---- Telemetry ----
    RecorderTelemetry recorderTelemetry() const;
    VirtualSoundcheckStatus virtualSoundcheckStatus() const;
    std::string lastRecordedSessionDir() const;

private:
    void diskWriterLoop();
    void playbackReaderLoop();
    bool writeSessionManifest(const std::string& sessionDir,
                              const RecordingSessionConfig& cfg,
                              const std::vector<std::pair<int, std::string>>& trackFiles,
                              const std::vector<CueMarker>& recordedMarkers) const;
    static std::string currentIsoTimestamp(std::string* outDate = nullptr, std::string* outTime = nullptr);
    static std::string sanitizeFilename(const std::string& raw);

    static constexpr uint32_t kRingCapacityFrames = 32768;  // ~682 ms @ 48 kHz

    // Recording state
    mutable std::mutex recCtrlMu_;
    std::atomic<bool> recordingActive_{false};
    std::atomic<bool> writerStop_{false};
    std::thread writerThread_;

    RecordingSessionConfig activeConfig_{};
    std::string currentSessionDir_;
    std::string lastRecordedSessionDir_;
    std::atomic<uint64_t> recordedFrames_{0};
    std::atomic<uint64_t> diskWriteErrors_{0};
    std::atomic<uint64_t> headerFlushes_{0};
    std::atomic<double> maxRingUsagePct_{0.0};

    std::array<std::atomic<bool>, kMaxRecordTracks> trackArmed_{};
    std::array<std::atomic<int>, kMaxRecordTracks> trackTap_{};
    std::array<std::atomic<bool>, kMaxRecordTracks> trackStereo_{};
    std::array<std::atomic<bool>, kMaxRecordTracks> trackActiveInSession_{};
    std::array<daw::core::PlanarSpscRingBuffer, kMaxRecordTracks> recRings_{};
    std::array<BwfRf64Writer, kMaxRecordTracks> writers_{};
    std::vector<std::pair<int, std::string>> activeSessionFiles_;

    mutable std::mutex metaMu_;
    std::array<std::string, kMaxRecordTracks> trackNames_{};
    std::vector<CueMarker> markers_;

    // Virtual Soundcheck Playback state
    mutable std::mutex vsCtrlMu_;
    std::atomic<bool> vsEnabled_{false};
    std::atomic<bool> vsPlaying_{false};
    std::atomic<bool> vsLooping_{true};
    std::atomic<bool> vsStopThread_{false};
    std::atomic<bool> vsSeekRequested_{false};
    std::atomic<bool> vsSeeking_{false};
    std::atomic<bool> vsRtInRead_{false};
    std::atomic<uint64_t> vsSeekTarget_{0};
    std::atomic<uint64_t> vsPlayheadFrames_{0};
    std::atomic<uint64_t> vsTotalFrames_{0};
    std::atomic<uint32_t> vsSampleRate_{48000};
    std::atomic<int> vsLoadedTrackCount_{0};
    std::thread vsReaderThread_;
    std::string vsSessionDir_;
    std::vector<CueMarker> vsMarkers_;

    std::array<std::atomic<bool>, daw::audio::kMaxMixerInputs> vsInputEnabled_{};
    std::array<std::atomic<bool>, daw::audio::kMaxMixerInputs> vsTrackLoaded_{};
    std::array<daw::core::PlanarSpscRingBuffer, daw::audio::kMaxMixerInputs> vsRings_{};
    std::array<BwfRf64Reader, daw::audio::kMaxMixerInputs> vsReaders_{};
};

}  // namespace daw::recorder
