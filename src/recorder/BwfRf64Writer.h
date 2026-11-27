#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace daw::recorder {

enum class RecordBitDepth : int {
    Pcm24 = 24,
    Float32 = 32
};

struct CueMarker {
    uint64_t samplePosition = 0;
    std::string label;
    std::string wallClockIso;
};

struct BwfMetadata {
    std::string description;
    std::string originator = "BroadcastDAW";
    std::string originationDate;  // YYYY-MM-DD
    std::string originationTime;  // HH:MM:SS
    uint64_t timeReferenceSamples = 0;
};

// Streaming Broadcast Wave (BWF) writer with seamless, zero-copy in-place EBU Tech 3306 RF64
// promotion when exceeding 4 GB, crash-safe periodic header flushing, and embedded Cue Markers.
//
// Layout on open:
//   [0..11]   "RIFF" <size32> "WAVE"   (promoted in-place to "RF64" 0xFFFFFFFF "WAVE" >= threshold)
//   [12..47]  "JUNK" (28-byte body)    (promoted in-place to "ds64" chunk >= threshold)
//   [48..]    "bext" Broadcast Wave Extension (602-byte body)
//             "fmt " PCM 24-bit (tag=1) or IEEE Float 32-bit (tag=3)
//             "data" <size32> <raw audio frames...>
//   [on close] Optional "cue " + "LIST"/"adtl"/"labl" chunks for live Cue Markers.
class BwfRf64Writer {
public:
    static constexpr uint64_t kDefaultRf64ThresholdBytes = 0xFFFF0000ull;  // ~4 GiB safety margin

    BwfRf64Writer() = default;
    ~BwfRf64Writer();

    BwfRf64Writer(const BwfRf64Writer&) = delete;
    BwfRf64Writer& operator=(const BwfRf64Writer&) = delete;

    // Allows unit tests to verify RF64 promotion cleanly at small sizes (e.g., 64 KB).
    void setRf64ThresholdBytes(uint64_t bytes) noexcept { rf64ThresholdBytes_ = bytes; }

    bool open(const std::string& filePath,
              uint32_t sampleRate,
              uint16_t numChannels,
              RecordBitDepth bitDepth,
              const BwfMetadata& meta = {});

    // Writes planar float32 samples (`left`, optional `right` when numChannels == 2).
    bool writePlanar(const float* left, const float* right, uint32_t numFrames);

    // Crash-safe header sync: updates RIFF/RF64 + ds64 + data chunk sizes in place and flushes OS buffers.
    bool flushHeader(bool fsyncDisk = false);

    // Appends optional Cue Markers, updates final header, and closes the file.
    bool close(const std::vector<CueMarker>& markers = {});

    bool isOpen() const noexcept { return file_ != nullptr; }
    bool isRf64Promoted() const noexcept { return promotedToRf64_; }
    uint64_t framesWritten() const noexcept { return framesWritten_; }
    uint64_t dataBytesWritten() const noexcept { return dataBytesWritten_; }
    const std::string& filePath() const noexcept { return filePath_; }

private:
    bool patchHeaderInPlace(uint64_t totalFileBytes);

    FILE* file_ = nullptr;
    std::string filePath_;
    uint32_t sampleRate_ = 48000;
    uint16_t numChannels_ = 2;
    RecordBitDepth bitDepth_ = RecordBitDepth::Float32;
    uint16_t bytesPerSample_ = 4;

    uint64_t rf64ThresholdBytes_ = kDefaultRf64ThresholdBytes;
    bool promotedToRf64_ = false;
    uint64_t dataChunkSizeOffset_ = 0;
    uint64_t dataPayloadStartOffset_ = 0;
    uint64_t framesWritten_ = 0;
    uint64_t dataBytesWritten_ = 0;

    std::vector<uint8_t> encodeScratch_;
};

// Lightweight streaming WAV / BWF / RF64 reader supporting 16/24-bit PCM and 32-bit IEEE Float
// (Mono or Stereo) for Virtual Soundcheck multitrack playback.
class BwfRf64Reader {
public:
    BwfRf64Reader() = default;
    ~BwfRf64Reader();

    BwfRf64Reader(const BwfRf64Reader&) = delete;
    BwfRf64Reader& operator=(const BwfRf64Reader&) = delete;

    bool open(const std::string& filePath);
    void close();

    bool isOpen() const noexcept { return file_ != nullptr; }
    bool isRf64() const noexcept { return isRf64_; }
    uint32_t sampleRate() const noexcept { return sampleRate_; }
    uint16_t numChannels() const noexcept { return numChannels_; }
    uint16_t bitsPerSample() const noexcept { return bitsPerSample_; }
    bool isFloat() const noexcept { return audioFormat_ == 3; }
    uint64_t totalFrames() const noexcept { return totalFrames_; }
    uint64_t currentFrame() const noexcept { return currentFrame_; }

    bool seekToFrame(uint64_t frameIndex);

    // Reads up to `numFrames` into planar `outLeft` / `outRight` (if mono, duplicates into `outRight`).
    // Returns actual frames read (0 on EOF).
    uint32_t readPlanar(float* outLeft, float* outRight, uint32_t numFrames);

private:
    FILE* file_ = nullptr;
    bool isRf64_ = false;
    uint16_t audioFormat_ = 1;  // 1=PCM, 3=IEEE Float
    uint16_t numChannels_ = 0;
    uint32_t sampleRate_ = 48000;
    uint16_t bitsPerSample_ = 24;
    uint16_t blockAlign_ = 0;

    uint64_t dataStartOffset_ = 0;
    uint64_t dataSizeBytes_ = 0;
    uint64_t totalFrames_ = 0;
    uint64_t currentFrame_ = 0;

    std::vector<uint8_t> decodeScratch_;
};

}  // namespace daw::recorder
