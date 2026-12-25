/*
 * BroadcastDAW v4.7.0 — Selective ISO Recorder (RF64 + BWF bext Time-of-Day Timecode),
 *                       16 Named Locators (Auto Locator 1 to Rec Start) & 1-Click Virtual Soundcheck (VSC)
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 */
#ifndef DAW_ISO_RECORDER_HPP
#define DAW_ISO_RECORDER_HPP

#include "disk/poly_wav.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace daw::show {

constexpr uint32_t kMaxLocators = 16u;

/* Channel map tags for RF64 trkm chunk (1..256 = ISO inputs, 0x8100+ = Mains/Subs/Matrix) */
constexpr uint16_t kIsoMapMainBase   = 0x8100u; /* +0..15 (8 stereo Mains) */
constexpr uint16_t kIsoMapSubBase    = 0x8200u; /* +0..31 (16 stereo Subs) */
constexpr uint16_t kIsoMapMatrixBase = 0x8300u; /* +0..15 (8 stereo Matrices) */

struct IsoRecordSelection {
    bool                    all_inputs_256 = false;
    std::array<uint64_t, 4> iso_chan_mask{};  /* 256-bit mask of armed ISO channels */
    uint8_t                 main_mask    = 0u;/* Mains 1..8 (stereo pairs) */
    uint16_t                sub_mask     = 0u;/* Subs 1..16 (stereo pairs) */
    uint8_t                 matrix_mask  = 0u;/* Matrix 1..8 (stereo pairs) */
    bool                    set_locator1_to_rec_start = true;
};

struct LocatorMarker {
    std::string name;
    uint64_t    sample_pos = 0u;
    bool        valid      = false;
};

struct BwfTimecodeInfo {
    uint64_t    time_reference_samples = 0u; /* samples since local midnight (Time-of-Day) */
    std::string origination_date;            /* YYYY-MM-DD */
    std::string origination_time;            /* HH:MM:SS */
    std::string originator = "BroadcastDAW v4.7";
};

class IsoRecorderVsc {
public:
    IsoRecorderVsc();

    /* Compute current Time-of-Day BWF bext metadata from system clock */
    static BwfTimecodeInfo current_bwf_timecode(uint32_t sample_rate);

    void set_on_air(bool on) noexcept { on_air_.store(on, std::memory_order_release); }
    bool is_on_air() const noexcept { return on_air_.load(std::memory_order_acquire); }

    void set_selection(const IsoRecordSelection &sel) { sel_ = sel; }
    const IsoRecordSelection &selection() const { return sel_; }

    /* Build exact trkm channel map from IsoRecordSelection */
    std::vector<uint16_t> build_track_map() const;

    /* Start selective ISO RF64 recording with BWF bext Time-of-Day Timecode & auto Locator 1 */
    bool start_recording(const std::string &path, uint32_t sample_rate, uint16_t bits,
                         uint64_t session_pos_samples, BwfTimecodeInfo *out_tc = nullptr);
    bool write_interleaved(const int32_t *interleaved, uint32_t frames);
    bool stop_recording();
    bool is_recording() const noexcept { return writer_.is_open(); }
    const std::string &last_recording_path() const { return last_path_; }

    /* Locators 1..16 */
    void set_locator(uint32_t idx, uint64_t sample_pos, const std::string &name);
    LocatorMarker locator(uint32_t idx) const;

    /* 1-Click Virtual Soundcheck (HARD-BLOCKED while on_air == true!) */
    bool open_vsc_file(const std::string &path);
    bool set_vsc_global(bool enable) noexcept;
    bool set_vsc_channel(uint32_t ch, bool enable) noexcept;
    bool vsc_global_active() const noexcept { return vsc_global_.load(std::memory_order_acquire); }
    bool vsc_channel_active(uint32_t ch) const noexcept;
    uint32_t read_vsc_block(int32_t *const *dst, uint32_t frames);
    bool seek_vsc(uint64_t frame) { return vsc_reader_.seek(frame); }
    void close_vsc() { vsc_reader_.close(); vsc_global_.store(false, std::memory_order_release); }

    const disk::PolyWavReader &vsc_reader() const { return vsc_reader_; }

private:
    std::atomic<bool> on_air_{false};
    IsoRecordSelection sel_{};
    disk::PolyWavWriter writer_;
    disk::PolyWavReader vsc_reader_;
    std::string last_path_;

    std::array<LocatorMarker, kMaxLocators> locators_{};
    std::atomic<bool> vsc_global_{false};
    std::array<std::atomic<bool>, 256> vsc_ch_{};
};

} /* namespace daw::show */
#endif /* DAW_ISO_RECORDER_HPP */
