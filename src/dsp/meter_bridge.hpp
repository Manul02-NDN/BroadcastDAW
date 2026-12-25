/*
 * BroadcastDAW v5.0.0 — Scalable Broadcast Meter Bridge (RMS + Peak Hold + Configurable Decay +
 *                       Input Clip Threshold + Pre/Post-Fader + Ambisonics Power Meters)
 *                       & Index Visibility Directory (Console vs Meter Bridge)
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 *
 * Strictly Hard-RT safe: 0 heap allocations in process_*_rt(), 0 mutexes.
 */
#ifndef DAW_METER_BRIDGE_HPP
#define DAW_METER_BRIDGE_HPP

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace daw::dsp {

constexpr uint32_t kMeterBridgeMaxChans = 256u;

enum class MeterLayoutMode : uint8_t { OneRow = 0, TwoRow = 1 };
enum class MeterWidthMode  : uint8_t { Narrow = 0, Wide   = 1 };
enum class PeakHoldMode    : uint8_t { Off = 0, Hold1s = 1, Hold3s = 2, Hold5s = 3, Infinite = 4 };
enum class MeterTapMode    : uint8_t { PostFader = 0, PreFader = 1 };

struct MeterBridgeConfig {
    MeterLayoutMode layout_mode       = MeterLayoutMode::OneRow;
    MeterWidthMode  width_mode        = MeterWidthMode::Narrow;
    PeakHoldMode    peak_hold         = PeakHoldMode::Hold3s;
    MeterTapMode    tap_mode          = MeterTapMode::PostFader;
    float           decay_time_ms     = 400.0f;  /* 100..2000 ms (for 20 dB drop) */
    float           clip_threshold_db = -2.0f;   /* -12.0..0.0 dBFS, default -2.0 dBFS */
};

/* Alias for readability */
constexpr MeterWidthMode kMeterNarrow = MeterWidthMode::Narrow;
constexpr MeterWidthMode kMeterWide   = MeterWidthMode::Wide;

struct ChannelMeterSnapshot {
    float rms_db       = -120.0f;
    float peak_db      = -120.0f;
    float peak_hold_db = -120.0f;
    bool  clip_latched = false;
};

struct AmbisonicsPowerSnapshot {
    float total_power_db = -120.0f; /* 10*log10(W^2 + (X^2+Y^2+Z^2)/3) */
    float azimuth_deg    = 0.0f;    /* dominant acoustic energy azimuth (-180..+180) */
    float elevation_deg  = 0.0f;    /* dominant acoustic energy elevation (-90..+90) */
    float diffuseness    = 0.0f;    /* 0 = directional point source, 1 = diffuse field */
};

struct IndexStripEntry {
    uint32_t    id               = 0u;
    std::string name;
    uint8_t     category         = 0u; /* 0=Input, 1=Main, 2=Sub, 3=Aux, 4=MM, 5=Matrix, 6=VCA */
    uint32_t    color_rgb        = 0x6490E2u;
    uint8_t     bus_format       = 1u;
    uint32_t    display_order    = 0u;
    bool        show_on_console  = true;
    bool        show_on_bridge   = true;
};

class MeterBridgeEngine {
public:
    MeterBridgeEngine();

    void prepare(uint32_t sample_rate) noexcept;
    void reset() noexcept;

    void set_config(const MeterBridgeConfig &cfg) noexcept;
    MeterBridgeConfig config() const noexcept { return cfg_slots_[cfg_idx_.load(std::memory_order_acquire)]; }

    void clear_all_clips_and_peaks() noexcept;

    /*
     * Hard-RT Zero-Allocation channel meter update:
     *   - Automatically selects pre_fader or post_fader buffer according to tap_mode.
     *   - Computes RMS, Peak, ballistic Decay (100..2000 ms), Peak Hold, and Clip latch (>= clip_threshold_db).
     */
    void process_channel_rt(uint32_t ch, const float *pre_fader, const float *post_fader, uint32_t frames) noexcept;

    /*
     * Hard-RT Zero-Allocation Ambisonics FOA (ACN: W, Y, Z, X) Power & Energy Vector Meter.
     */
    void process_ambix_rt(const float *w, const float *y, const float *z, const float *x, uint32_t frames) noexcept;

    ChannelMeterSnapshot channel_snapshot(uint32_t ch) const noexcept;
    AmbisonicsPowerSnapshot ambix_snapshot() const noexcept;

    /* Index directory (off-RT UI filtering & independent Console vs Meter Bridge visibility) */
    std::vector<IndexStripEntry> &index_entries() { return index_; }
    const std::vector<IndexStripEntry> &index_entries() const { return index_; }
    std::vector<uint32_t> filter_index(const std::string &query, int category_filter, bool for_bridge) const;

private:
    static float lin_to_db(float lin) noexcept;
    static float hold_seconds(PeakHoldMode m) noexcept;

    struct RtMeterState {
        float    rms_env       = 0.0f;
        float    peak_env      = 0.0f;
        float    peak_hold     = 0.0f;
        uint32_t hold_rem_samp = 0u;
        bool     clip_latched  = false;
    };

    uint32_t sr_ = 48000u;
    std::array<MeterBridgeConfig, 2> cfg_slots_{};
    std::atomic<uint32_t>            cfg_idx_{0u};
    std::atomic<uint32_t>            clear_gen_{0u};
    uint32_t                         clear_seen_ = 0u;

    std::vector<RtMeterState>         rt_state_;
    std::vector<ChannelMeterSnapshot> snap_;

    AmbisonicsPowerSnapshot ambix_snap_{};
    std::vector<IndexStripEntry> index_;
};

} /* namespace daw::dsp */
#endif /* DAW_METER_BRIDGE_HPP */
