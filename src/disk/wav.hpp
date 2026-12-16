/*
 * WAV / Broadcast Wave (EBU Tech 3285 "bext") / RF64 (EBU Tech 3306) mono files for multitrack record and playback.
 * Samples are 24-bit values in int32 (the engine's and CrossLink's format):
 *   - write: PCM 24-bit (3 bytes) or PCM 32-bit (value << 8, lossless); in-place RF64 promotion past ~4 GiB
 *   - read:  PCM 16 / 24 / 32-bit, IEEE float 32-bit, WAVE_FORMAT_EXTENSIBLE, RIFF or RF64; channel 0 of
 *            multichannel files. 32-bit PCM is read as value >> 8 (exact for files written here).
 * Own code, C stdio only. Not real-time: used by the disk thread.
 */
#ifndef DAW_WAV_HPP
#define DAW_WAV_HPP

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace daw::disk {

struct BextInfo {
    std::string description;
    std::string originator = "BroadcastDAW";
    uint64_t time_reference = 0u; /* samples since midnight (or session start) */
};

class WavWriter {
public:
    ~WavWriter() { close(); }
    bool open(const std::string &path, uint32_t sample_rate, uint16_t bits /* 24 | 32 */, const BextInfo &bext = {});
    bool write(const int32_t *s24, uint32_t n);
    bool close();
    bool is_open() const { return f_ != nullptr; }
    uint64_t frames() const { return frames_; }
    bool rf64() const { return rf64_; }
    void set_rf64_threshold(uint64_t bytes) { rf64_threshold_ = bytes; } /* tests */

private:
    bool patch_sizes();
    std::FILE *f_ = nullptr;
    uint16_t bytes_ = 3u;
    uint64_t frames_ = 0u, data_bytes_ = 0u, data_size_pos_ = 0u, data_start_ = 0u;
    uint64_t rf64_threshold_ = 0xFFFF0000ull;
    bool rf64_ = false;
    std::vector<uint8_t> enc_;
};

class WavReader {
public:
    ~WavReader() { close(); }
    bool open(const std::string &path);
    void close();
    bool is_open() const { return f_ != nullptr; }
    uint32_t sample_rate() const { return rate_; }
    uint16_t bits() const { return bits_; }
    uint16_t channels() const { return ch_; }
    bool is_float() const { return float_; }
    bool rf64() const { return rf64_; }
    uint64_t frames() const { return frames_; }
    uint64_t remaining() const { return pos_ < frames_ ? frames_ - pos_ : 0u; }
    bool seek(uint64_t frame);
    /* reads up to n frames of channel 0 as 24-bit-in-int32; returns frames read (0 at the end) */
    uint32_t read(int32_t *dst, uint32_t n);

private:
    std::FILE *f_ = nullptr;
    uint32_t rate_ = 0u;
    uint16_t bits_ = 0u, ch_ = 0u, align_ = 0u;
    bool float_ = false, rf64_ = false;
    uint64_t data_start_ = 0u, frames_ = 0u, pos_ = 0u;
    std::vector<uint8_t> raw_;
};

} /* namespace daw::disk */
#endif
