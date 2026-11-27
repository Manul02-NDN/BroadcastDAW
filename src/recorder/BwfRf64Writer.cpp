#include "recorder/BwfRf64Writer.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#if defined(__APPLE__) || defined(__linux__)
#include <unistd.h>
#endif

namespace daw::recorder {

namespace {

inline void writeU16LE(uint8_t* p, uint16_t v) noexcept {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

inline void writeU32LE(uint8_t* p, uint32_t v) noexcept {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

inline void writeU64LE(uint8_t* p, uint64_t v) noexcept {
    writeU32LE(p, static_cast<uint32_t>(v & 0xFFFFFFFFull));
    writeU32LE(p + 4, static_cast<uint32_t>((v >> 32) & 0xFFFFFFFFull));
}

inline uint16_t readU16LE(const uint8_t* p) noexcept {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t readU32LE(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline uint64_t readU64LE(const uint8_t* p) noexcept {
    return static_cast<uint64_t>(readU32LE(p)) |
           (static_cast<uint64_t>(readU32LE(p + 4)) << 32);
}

inline bool seek64(FILE* f, uint64_t offset) noexcept {
#if defined(_WIN32)
    return _fseeki64(f, static_cast<int64_t>(offset), SEEK_SET) == 0;
#else
    return fseeko(f, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
}

inline uint64_t tell64(FILE* f) noexcept {
#if defined(_WIN32)
    const int64_t pos = _ftelli64(f);
    return pos >= 0 ? static_cast<uint64_t>(pos) : 0;
#else
    const off_t pos = ftello(f);
    return pos >= 0 ? static_cast<uint64_t>(pos) : 0;
#endif
}

inline void encodeSamplePcm24(uint8_t* dst, float sample) noexcept {
    const float clamped = std::clamp(std::isfinite(sample) ? sample : 0.0f, -1.0f, 1.0f);
    int32_t val = static_cast<int32_t>(std::lrint(static_cast<double>(clamped) * 8388607.0));
    val = std::clamp(val, -8388608, 8388607);
    dst[0] = static_cast<uint8_t>(val & 0xFF);
    dst[1] = static_cast<uint8_t>((val >> 8) & 0xFF);
    dst[2] = static_cast<uint8_t>((val >> 16) & 0xFF);
}

inline void encodeSampleFloat32(uint8_t* dst, float sample) noexcept {
    const float safe = std::isfinite(sample) ? sample : 0.0f;
    std::memcpy(dst, &safe, sizeof(float));
}

}  // namespace

// ============================================================================
// BwfRf64Writer
// ============================================================================
BwfRf64Writer::~BwfRf64Writer() {
    if (file_) {
        close();
    }
}

bool BwfRf64Writer::open(const std::string& filePath,
                         uint32_t sampleRate,
                         uint16_t numChannels,
                         RecordBitDepth bitDepth,
                         const BwfMetadata& meta) {
    if (file_) close();
    if (filePath.empty() || sampleRate == 0 || numChannels < 1 || numChannels > 2) return false;

    file_ = std::fopen(filePath.c_str(), "wb");
    if (!file_) return false;

    filePath_ = filePath;
    sampleRate_ = sampleRate;
    numChannels_ = numChannels;
    bitDepth_ = bitDepth;
    bytesPerSample_ = (bitDepth_ == RecordBitDepth::Float32) ? 4 : 3;
    promotedToRf64_ = false;
    framesWritten_ = 0;
    dataBytesWritten_ = 0;

    // 1. RIFF Header (12 bytes) — offset 0
    uint8_t riffHdr[12]{};
    std::memcpy(riffHdr, "RIFF", 4);
    writeU32LE(riffHdr + 4, 0);
    std::memcpy(riffHdr + 8, "WAVE", 4);
    if (std::fwrite(riffHdr, 1, sizeof(riffHdr), file_) != sizeof(riffHdr)) {
        close();
        return false;
    }

    // 2. Reserved 36-byte JUNK placeholder (offset 12..47) -> promoted in-place to EBU RF64 "ds64" if >= 4 GB
    uint8_t junkChunk[36]{};
    std::memcpy(junkChunk, "JUNK", 4);
    writeU32LE(junkChunk + 4, 28);
    if (std::fwrite(junkChunk, 1, sizeof(junkChunk), file_) != sizeof(junkChunk)) {
        close();
        return false;
    }

    // 3. BWF "bext" chunk (EBU Tech 3285 v1, 602-byte payload)
    constexpr uint32_t kBextBodySize = 602;
    uint8_t bextHdr[8]{};
    std::memcpy(bextHdr, "bext", 4);
    writeU32LE(bextHdr + 4, kBextBodySize);
    std::vector<uint8_t> bextBody(kBextBodySize, 0);

    auto copyFixedStr = [&](size_t off, size_t maxLen, const std::string& s) {
        const size_t n = std::min(maxLen, s.size());
        if (n > 0) std::memcpy(bextBody.data() + off, s.data(), n);
    };
    copyFixedStr(0, 256, meta.description);
    copyFixedStr(256, 32, meta.originator.empty() ? "BroadcastDAW" : meta.originator);
    copyFixedStr(288, 32, "BroadcastDAW_BWF");
    copyFixedStr(320, 10, meta.originationDate);
    copyFixedStr(330, 8, meta.originationTime);
    writeU32LE(bextBody.data() + 338, static_cast<uint32_t>(meta.timeReferenceSamples & 0xFFFFFFFFull));
    writeU32LE(bextBody.data() + 342, static_cast<uint32_t>((meta.timeReferenceSamples >> 32) & 0xFFFFFFFFull));
    writeU16LE(bextBody.data() + 346, 1);  // BWF Version 1

    if (std::fwrite(bextHdr, 1, sizeof(bextHdr), file_) != sizeof(bextHdr) ||
        std::fwrite(bextBody.data(), 1, bextBody.size(), file_) != bextBody.size()) {
        close();
        return false;
    }

    // 4. "fmt " chunk (16-byte payload)
    uint8_t fmtChunk[24]{};
    const uint16_t formatTag = (bitDepth_ == RecordBitDepth::Float32) ? 3u : 1u;
    const uint16_t blockAlign = static_cast<uint16_t>(numChannels_ * bytesPerSample_);
    const uint32_t byteRate = sampleRate_ * static_cast<uint32_t>(blockAlign);
    std::memcpy(fmtChunk, "fmt ", 4);
    writeU32LE(fmtChunk + 4, 16);
    writeU16LE(fmtChunk + 8, formatTag);
    writeU16LE(fmtChunk + 10, numChannels_);
    writeU32LE(fmtChunk + 12, sampleRate_);
    writeU32LE(fmtChunk + 16, byteRate);
    writeU16LE(fmtChunk + 20, blockAlign);
    writeU16LE(fmtChunk + 22, static_cast<uint16_t>(bytesPerSample_ * 8));
    if (std::fwrite(fmtChunk, 1, sizeof(fmtChunk), file_) != sizeof(fmtChunk)) {
        close();
        return false;
    }

    // 5. "data" chunk header
    uint8_t dataHdr[8]{};
    std::memcpy(dataHdr, "data", 4);
    writeU32LE(dataHdr + 4, 0);
    dataChunkSizeOffset_ = tell64(file_) + 4;
    if (std::fwrite(dataHdr, 1, sizeof(dataHdr), file_) != sizeof(dataHdr)) {
        close();
        return false;
    }
    dataPayloadStartOffset_ = tell64(file_);

    // Write valid initial header so even a 0-sample crash yields a well-formed WAV
    flushHeader(false);
    return true;
}

bool BwfRf64Writer::writePlanar(const float* left, const float* right, uint32_t numFrames) {
    if (!file_ || numFrames == 0) return false;

    const size_t blockAlign = static_cast<size_t>(numChannels_) * bytesPerSample_;
    const size_t bytesNeeded = static_cast<size_t>(numFrames) * blockAlign;
    if (encodeScratch_.size() < bytesNeeded) {
        encodeScratch_.resize(bytesNeeded);
    }

    uint8_t* out = encodeScratch_.data();
    if (bitDepth_ == RecordBitDepth::Float32) {
        if (numChannels_ == 1) {
            for (uint32_t i = 0; i < numFrames; ++i) {
                encodeSampleFloat32(out + i * 4, left ? left[i] : 0.0f);
            }
        } else {
            for (uint32_t i = 0; i < numFrames; ++i) {
                encodeSampleFloat32(out + i * 8, left ? left[i] : 0.0f);
                encodeSampleFloat32(out + i * 8 + 4, right ? right[i] : (left ? left[i] : 0.0f));
            }
        }
    } else {
        if (numChannels_ == 1) {
            for (uint32_t i = 0; i < numFrames; ++i) {
                encodeSamplePcm24(out + i * 3, left ? left[i] : 0.0f);
            }
        } else {
            for (uint32_t i = 0; i < numFrames; ++i) {
                encodeSamplePcm24(out + i * 6, left ? left[i] : 0.0f);
                encodeSamplePcm24(out + i * 6 + 3, right ? right[i] : (left ? left[i] : 0.0f));
            }
        }
    }

    if (std::fwrite(out, 1, bytesNeeded, file_) != bytesNeeded) {
        return false;
    }

    framesWritten_ += numFrames;
    dataBytesWritten_ += bytesNeeded;
    return true;
}

bool BwfRf64Writer::patchHeaderInPlace(uint64_t totalFileBytes) {
    if (!file_) return false;
    const uint64_t riffPayload64 = totalFileBytes >= 8 ? (totalFileBytes - 8) : 0;
    const bool needsRf64 = promotedToRf64_ || (totalFileBytes >= rf64ThresholdBytes_) ||
                           (dataBytesWritten_ >= rf64ThresholdBytes_);

    if (needsRf64) {
        promotedToRf64_ = true;
        // Overwrite RIFF -> RF64 with 0xFFFFFFFF 32-bit size sentinel
        uint8_t rf64Hdr[8]{};
        std::memcpy(rf64Hdr, "RF64", 4);
        writeU32LE(rf64Hdr + 4, 0xFFFFFFFFu);
        if (!seek64(file_, 0) || std::fwrite(rf64Hdr, 1, sizeof(rf64Hdr), file_) != sizeof(rf64Hdr)) {
            return false;
        }

        // Overwrite JUNK placeholder (offset 12..47) with EBU Tech 3306 "ds64" chunk
        uint8_t ds64[36]{};
        std::memcpy(ds64, "ds64", 4);
        writeU32LE(ds64 + 4, 28);
        writeU64LE(ds64 + 8, riffPayload64);
        writeU64LE(ds64 + 16, dataBytesWritten_);
        writeU64LE(ds64 + 24, framesWritten_);
        writeU32LE(ds64 + 32, 0);  // tableLength = 0
        if (!seek64(file_, 12) || std::fwrite(ds64, 1, sizeof(ds64), file_) != sizeof(ds64)) {
            return false;
        }

        // Per EBU Tech 3306: write 0xFFFFFFFF when data >= 4 GiB, or exact 32-bit size when < 4 GiB
        // (keeps strict parsers like JUCE WavAudioFormat happy on small RF64 files while ds64 carries 64-bit truth).
        const uint32_t dataSz32 = (dataBytesWritten_ >= 0xFFFFFFFFull)
                                      ? 0xFFFFFFFFu
                                      : static_cast<uint32_t>(dataBytesWritten_);
        uint8_t dszBuf[4]{};
        writeU32LE(dszBuf, dataSz32);
        if (!seek64(file_, dataChunkSizeOffset_) || std::fwrite(dszBuf, 1, 4, file_) != 4) {
            return false;
        }
    } else {
        uint8_t sz32[4]{};
        writeU32LE(sz32, static_cast<uint32_t>(riffPayload64));
        if (!seek64(file_, 4) || std::fwrite(sz32, 1, 4, file_) != 4) {
            return false;
        }
        writeU32LE(sz32, static_cast<uint32_t>(dataBytesWritten_));
        if (!seek64(file_, dataChunkSizeOffset_) || std::fwrite(sz32, 1, 4, file_) != 4) {
            return false;
        }
    }

    return true;
}

bool BwfRf64Writer::flushHeader(bool fsyncDisk) {
    if (!file_) return false;
    const uint64_t endPos = dataPayloadStartOffset_ + dataBytesWritten_;
    if (!patchHeaderInPlace(endPos)) return false;
    if (!seek64(file_, endPos)) return false;
    std::fflush(file_);
#if defined(__APPLE__) || defined(__linux__)
    if (fsyncDisk) {
        ::fsync(fileno(file_));
    }
#else
    (void)fsyncDisk;
#endif
    return true;
}

bool BwfRf64Writer::close(const std::vector<CueMarker>& markers) {
    if (!file_) return true;

    // Ensure word-aligned end of data chunk per WAV spec
    if ((dataBytesWritten_ & 1ull) != 0) {
        const uint8_t pad = 0;
        std::fwrite(&pad, 1, 1, file_);
    }

    // Append standard WAV "cue " and "LIST/adtl/labl" chunks if markers were dropped
    if (!markers.empty()) {
        const uint32_t count = static_cast<uint32_t>(markers.size());
        const uint32_t cueBodySize = 4u + count * 24u;
        uint8_t cueHdr[12]{};
        std::memcpy(cueHdr, "cue ", 4);
        writeU32LE(cueHdr + 4, cueBodySize);
        writeU32LE(cueHdr + 8, count);
        std::fwrite(cueHdr, 1, sizeof(cueHdr), file_);

        for (uint32_t i = 0; i < count; ++i) {
            uint8_t pt[24]{};
            const uint32_t pos32 = static_cast<uint32_t>(
                std::min<uint64_t>(markers[i].samplePosition, 0xFFFFFFFFull));
            writeU32LE(pt + 0, i + 1);
            writeU32LE(pt + 4, pos32);
            std::memcpy(pt + 8, "data", 4);
            writeU32LE(pt + 12, 0);
            writeU32LE(pt + 16, 0);
            writeU32LE(pt + 20, pos32);
            std::fwrite(pt, 1, sizeof(pt), file_);
        }

        // Build LIST/adtl/labl payload
        std::vector<uint8_t> adtl;
        adtl.insert(adtl.end(), {'a', 'd', 't', 'l'});
        for (uint32_t i = 0; i < count; ++i) {
            const std::string& lbl = markers[i].label;
            const uint32_t strWithNull = static_cast<uint32_t>(lbl.size() + 1);
            const uint32_t lablSize = 4u + strWithNull;
            uint8_t lh[12]{};
            std::memcpy(lh, "labl", 4);
            writeU32LE(lh + 4, lablSize);
            writeU32LE(lh + 8, i + 1);
            adtl.insert(adtl.end(), lh, lh + 12);
            adtl.insert(adtl.end(), lbl.begin(), lbl.end());
            adtl.push_back(0);
            if ((lablSize & 1u) != 0) adtl.push_back(0);
        }

        uint8_t listHdr[8]{};
        std::memcpy(listHdr, "LIST", 4);
        writeU32LE(listHdr + 4, static_cast<uint32_t>(adtl.size()));
        std::fwrite(listHdr, 1, sizeof(listHdr), file_);
        std::fwrite(adtl.data(), 1, adtl.size(), file_);
    }

    const uint64_t finalEnd = tell64(file_);
    patchHeaderInPlace(finalEnd);
    std::fflush(file_);
    std::fclose(file_);
    file_ = nullptr;
    return true;
}

// ============================================================================
// BwfRf64Reader
// ============================================================================
BwfRf64Reader::~BwfRf64Reader() {
    close();
}

void BwfRf64Reader::close() {
    if (file_) {
        std::fclose(file_);
        file_ = nullptr;
    }
    totalFrames_ = 0;
    currentFrame_ = 0;
}

bool BwfRf64Reader::open(const std::string& filePath) {
    close();
    file_ = std::fopen(filePath.c_str(), "rb");
    if (!file_) return false;

    uint8_t hdr[12]{};
    if (std::fread(hdr, 1, 12, file_) != 12) {
        close();
        return false;
    }

    if (std::memcmp(hdr + 8, "WAVE", 4) != 0) {
        close();
        return false;
    }

    isRf64_ = (std::memcmp(hdr, "RF64", 4) == 0);
    if (!isRf64_ && std::memcmp(hdr, "RIFF", 4) != 0) {
        close();
        return false;
    }

    uint64_t ds64DataSize = 0;
    bool haveFmt = false;
    bool haveData = false;

    while (!haveData) {
        uint8_t chHdr[8]{};
        if (std::fread(chHdr, 1, 8, file_) != 8) break;
        const uint32_t chunkSize32 = readU32LE(chHdr + 4);
        const uint64_t bodyStart = tell64(file_);

        if (std::memcmp(chHdr, "ds64", 4) == 0 && chunkSize32 >= 28) {
            uint8_t ds[28]{};
            if (std::fread(ds, 1, 28, file_) == 28) {
                ds64DataSize = readU64LE(ds + 8);
            }
        } else if (std::memcmp(chHdr, "fmt ", 4) == 0 && chunkSize32 >= 16) {
            uint8_t fmt[16]{};
            if (std::fread(fmt, 1, 16, file_) == 16) {
                audioFormat_ = readU16LE(fmt + 0);
                numChannels_ = readU16LE(fmt + 2);
                sampleRate_ = readU32LE(fmt + 4);
                blockAlign_ = readU16LE(fmt + 12);
                bitsPerSample_ = readU16LE(fmt + 14);
                haveFmt = (numChannels_ >= 1 && numChannels_ <= 2 && blockAlign_ > 0 &&
                           ((audioFormat_ == 1 && (bitsPerSample_ == 16 || bitsPerSample_ == 24)) ||
                            (audioFormat_ == 3 && bitsPerSample_ == 32)));
            }
        } else if (std::memcmp(chHdr, "data", 4) == 0) {
            dataStartOffset_ = bodyStart;
            dataSizeBytes_ = (isRf64_ && ds64DataSize > 0) ? ds64DataSize : uint64_t(chunkSize32);
            haveData = true;
            break;
        }

        const uint64_t nextChunk = bodyStart + uint64_t(chunkSize32) + (chunkSize32 & 1u);
        if (!seek64(file_, nextChunk)) break;
    }

    if (!haveFmt || !haveData || blockAlign_ == 0) {
        close();
        return false;
    }

    totalFrames_ = dataSizeBytes_ / blockAlign_;
    currentFrame_ = 0;
    return seekToFrame(0);
}

bool BwfRf64Reader::seekToFrame(uint64_t frameIndex) {
    if (!file_) return false;
    const uint64_t clamped = std::min(frameIndex, totalFrames_);
    const uint64_t byteOff = dataStartOffset_ + clamped * blockAlign_;
    if (!seek64(file_, byteOff)) return false;
    currentFrame_ = clamped;
    return true;
}

uint32_t BwfRf64Reader::readPlanar(float* outLeft, float* outRight, uint32_t numFrames) {
    if (!file_ || numFrames == 0 || currentFrame_ >= totalFrames_) return 0;

    const uint64_t remaining = totalFrames_ - currentFrame_;
    const uint32_t toRead = static_cast<uint32_t>(std::min<uint64_t>(numFrames, remaining));
    const size_t bytesNeeded = static_cast<size_t>(toRead) * blockAlign_;
    if (decodeScratch_.size() < bytesNeeded) {
        decodeScratch_.resize(bytesNeeded);
    }

    const size_t bytesRead = std::fread(decodeScratch_.data(), 1, bytesNeeded, file_);
    const uint32_t framesRead = static_cast<uint32_t>(bytesRead / blockAlign_);
    if (framesRead == 0) return 0;

    const uint8_t* src = decodeScratch_.data();
    const uint16_t bps = static_cast<uint16_t>(bitsPerSample_ / 8);

    auto decodeSample = [&](const uint8_t* p) -> float {
        if (audioFormat_ == 3 && bitsPerSample_ == 32) {
            float v = 0.0f;
            std::memcpy(&v, p, sizeof(float));
            return std::isfinite(v) ? v : 0.0f;
        }
        if (audioFormat_ == 1 && bitsPerSample_ == 24) {
            int32_t v = static_cast<int32_t>(p[0]) |
                        (static_cast<int32_t>(p[1]) << 8) |
                        (static_cast<int32_t>(static_cast<int8_t>(p[2])) << 16);
            return static_cast<float>(v) * (1.0f / 8388608.0f);
        }
        if (audioFormat_ == 1 && bitsPerSample_ == 16) {
            int16_t v = static_cast<int16_t>(readU16LE(p));
            return static_cast<float>(v) * (1.0f / 32768.0f);
        }
        return 0.0f;
    };

    for (uint32_t i = 0; i < framesRead; ++i) {
        const uint8_t* framePtr = src + static_cast<size_t>(i) * blockAlign_;
        const float l = decodeSample(framePtr);
        const float r = (numChannels_ >= 2) ? decodeSample(framePtr + bps) : l;
        if (outLeft) outLeft[i] = l;
        if (outRight) outRight[i] = r;
    }

    currentFrame_ += framesRead;
    return framesRead;
}

}  // namespace daw::recorder
