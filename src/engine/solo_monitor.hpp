/*
 * BroadcastDAW v4.6.0 — 6-Mode Broadcast Solo Engine (with Backstop PFL & ON AIR SIP Lock),
 *                       Control Room Monitor (Mono..7.1.4 + Binaural HRTF) & Studio Monitor (Auto-Cut)
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 *
 * Strictly Hard-RT safe: 0 heap allocations in process_rt(), 0 mutexes, 5 ms raised-cosine transitions,
 * and 0 alteration of Main 1..8 / Matrix / Recording signals (CR & Studio are pure read-only taps).
 */
#ifndef DAW_SOLO_MONITOR_HPP
#define DAW_SOLO_MONITOR_HPP

#include "dsp/spatial_formats.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

namespace daw::monitor {

constexpr uint32_t kMaxSoloChannels = 256u;
constexpr uint32_t kMaxSpeakers     = 12u; /* up to 7.1.4 */

/* ===================== 1. 6-Mode Broadcast Solo & Backstop PFL ===================== */

enum class SoloMode : uint8_t {
    PFL         = 0, /* Pre-Fader Listen -> dedicated Solo/Cue bus */
    AFL         = 1, /* After-Fader Listen (post-fader, post-pan) -> Solo/Cue bus */
    AflPfl      = 2, /* Dual Broadcast Mode: independent PFL & AFL buttons per channel */
    SIP         = 3, /* Solo-In-Place (HARD-BLOCKED -> safe AFL when ON AIR == true) */
    HybridPFL   = 4, /* Fader > -45 dB & unmuted -> AFL; closed/muted -> PFL */
    BackstopPFL = 5  /* Bottom -inf overtravel detent -> instant PFL; releases > -70 dB */
};

struct ChannelSoloInput {
    const float *pre_fader  = nullptr; /* mono pre-fader tap */
    const float *post_l     = nullptr; /* stereo post-fader, post-pan L */
    const float *post_r     = nullptr; /* stereo post-fader, post-pan R */
    float        fader_db   = 0.0f;    /* -120.0 (-inf) .. +12.0 dB */
    bool         muted      = false;
    bool         in_studio_mic = false; /* triggers Studio Monitor Auto-Cut when open */
    bool         solo_safe  = false;   /* immune to SIP muting (e.g. FX returns) */
    bool         backstop_detent = false; /* fader pushed into bottom overtravel detent */
};

struct SoloChannelState {
    std::atomic<bool> pfl{false};
    std::atomic<bool> afl{false};
    std::atomic<bool> backstop_active{false};
};

/* ===================== 2. Control Room & Studio Monitor Config ===================== */

enum class MonitorSourceKind : uint8_t {
    Main     = 0, /* 0..7  */
    Matrix   = 1, /* 0..7  */
    Sub      = 2, /* 0..15 */
    Aux      = 3, /* 0..15 */
    MixMinus = 4, /* 0..15 */
    External = 5  /* 0 */
};

struct ControlRoomConfig {
    MonitorSourceKind source_kind   = MonitorSourceKind::Main;
    uint8_t           source_index  = 0u;
    dsp::BusFormat    output_format = dsp::BusFormat::Stereo;
    bool              binaural_hrtf = false; /* renders multi-ch -> Binaural Headphones */
    float             level_db      = 0.0f;  /* -120..+12 dB */
    float             dim_db        = 15.0f; /* 0..50 dB attenuation when dimmed */
    bool              dim_on        = false;
    bool              mute          = false;
    bool              mono_folddown = false;
    bool              lr_diff_check = false; /* L - R phase/difference check */
    uint16_t          speaker_solo_mask = 0u; /* bit i = solo speaker i (0 = none) */
    uint16_t          speaker_cut_mask  = 0u; /* bit i = cut/mute speaker i */
};

struct StudioMonitorConfig {
    MonitorSourceKind source_kind      = MonitorSourceKind::Main;
    uint8_t           source_index     = 0u;
    float             level_db         = 0.0f;
    float             dim_db           = 15.0f;
    bool              dim_on           = false;
    bool              mute             = false;
    bool              auto_cut_on_mic  = true; /* Auto-Cut when any In-Studio Mic opens */
    bool              auto_cut_full_mute = true; /* true = -inf mute, false = dim by dim_db */
};

/* ===================== 3. Unified Solo + CR + Studio Monitor Engine ===================== */

class SoloMonitorEngine {
public:
    SoloMonitorEngine();

    /* Allocates internal scratch & output buffers ONCE (non-RT). */
    void prepare(uint32_t sample_rate, uint32_t max_block_frames);
    void reset() noexcept;

    /* Solo controls (lock-free, UI-safe) */
    void set_on_air(bool on) noexcept { on_air_.store(on, std::memory_order_release); }
    bool is_on_air() const noexcept { return on_air_.load(std::memory_order_acquire); }

    void set_solo_mode(SoloMode m) noexcept { solo_mode_.store(static_cast<uint8_t>(m), std::memory_order_release); }
    SoloMode solo_mode() const noexcept { return static_cast<SoloMode>(solo_mode_.load(std::memory_order_acquire)); }

    /* Effective mode after ON AIR SIP guard (SIP -> AFL when on_air == true) */
    SoloMode effective_solo_mode() const noexcept;
    bool sip_blocked_by_on_air() const noexcept {
        return solo_mode() == SoloMode::SIP && is_on_air();
    }

    void set_solo_contrast_db(float db) noexcept; /* 0.0 .. -100.0 dB */
    float solo_contrast_db() const noexcept { return solo_contrast_db_.load(std::memory_order_relaxed); }

    void set_pfl_inject(bool on) noexcept { pfl_inject_.store(on, std::memory_order_release); }
    bool pfl_inject() const noexcept { return pfl_inject_.load(std::memory_order_acquire); }

    void set_channel_pfl(uint32_t ch, bool on) noexcept;
    void set_channel_afl(uint32_t ch, bool on) noexcept;
    bool channel_pfl(uint32_t ch) const noexcept;
    bool channel_afl(uint32_t ch) const noexcept;
    bool channel_backstop_active(uint32_t ch) const noexcept;
    void clear_all_solo() noexcept;

    /* Control Room & Studio Monitor configuration (atomic double-buffered RCU) */
    void set_cr_config(const ControlRoomConfig &cfg) noexcept;
    ControlRoomConfig cr_config() const noexcept { return cr_slots_[cr_idx_.load(std::memory_order_acquire)]; }

    void set_studio_config(const StudioMonitorConfig &cfg) noexcept;
    StudioMonitorConfig studio_config() const noexcept { return stu_slots_[stu_idx_.load(std::memory_order_acquire)]; }

    /* External CR Auto-Dim request (e.g. from Talkback engine) */
    void set_external_cr_dim(bool on) noexcept { ext_cr_dim_.store(on, std::memory_order_release); }
    bool external_cr_dim() const noexcept { return ext_cr_dim_.load(std::memory_order_acquire); }

    /*
     * Hard-RT Zero-Allocation processing:
     *   - channels[0..num_ch-1]: channel taps and fader/mute/backstop/studio-mic states.
     *   - cr_src_fmt / cr_src_ch[0..ch_count-1]: selected Control Room monitor source (read-only!).
     *   - studio_src_l / studio_src_r: selected Studio Monitor stereo source (read-only!).
     *   - sip_keep_mask_out (optional, size >= num_ch): per-channel SIP gate (1.0 = audible, 0.0 = muted).
     *     Guaranteed ALL 1.0 when on_air == true or when effective mode != SIP!
     */
    void process_rt(const ChannelSoloInput *channels, uint32_t num_ch,
                    dsp::BusFormat cr_src_fmt, const float *const *cr_src_ch,
                    const float *studio_src_l, const float *studio_src_r,
                    uint32_t frames,
                    float *sip_keep_mask_out = nullptr) noexcept;

    /* Dedicated Solo outputs (0 ms A/V delay) */
    const float *solo_out_l() const noexcept { return solo_l_.data(); }
    const float *solo_out_r() const noexcept { return solo_r_.data(); }

    /* Control Room outputs (up to 12 channels for 7.1.4; L/R in [0],[1] for Stereo/Binaural) */
    const float *cr_out(uint32_t ch) const noexcept { return (ch < kMaxSpeakers) ? cr_out_[ch].data() : nullptr; }

    /* Studio Monitor stereo outputs */
    const float *studio_out_l() const noexcept { return stu_l_.data(); }
    const float *studio_out_r() const noexcept { return stu_r_.data(); }

    /* Telemetry */
    bool any_solo_active() const noexcept { return any_solo_.load(std::memory_order_relaxed); }
    bool studio_auto_cut_active() const noexcept { return studio_cut_active_.load(std::memory_order_relaxed); }

private:
    static float db_to_lin(float db) noexcept;
    static float cosine_step(float cur, float target, float step) noexcept;

    uint32_t sr_ = 48000u;
    uint32_t max_block_ = 512u;
    float    ramp_step_ = 1.0f / 240.0f; /* 5 ms cosine transition */

    std::atomic<bool>    on_air_{false};
    std::atomic<uint8_t> solo_mode_{static_cast<uint8_t>(SoloMode::PFL)};
    std::atomic<float>   solo_contrast_db_{-100.0f};
    std::atomic<bool>    pfl_inject_{true};
    std::atomic<bool>    ext_cr_dim_{false};
    std::atomic<bool>    any_solo_{false};
    std::atomic<bool>    studio_cut_active_{false};

    std::array<SoloChannelState, kMaxSoloChannels> ch_state_{};
    std::array<float, kMaxSoloChannels> ch_pfl_env_{};
    std::array<float, kMaxSoloChannels> ch_afl_env_{};
    std::array<float, kMaxSoloChannels> ch_sip_env_{};

    std::array<ControlRoomConfig, 2>   cr_slots_{};
    std::atomic<uint32_t>              cr_idx_{0u};
    std::array<StudioMonitorConfig, 2> stu_slots_{};
    std::atomic<uint32_t>              stu_idx_{0u};

    /* Smoothers for click-free 5 ms transitions */
    float cr_gain_cur_   = 1.0f;
    float cr_solo_mix_   = 0.0f;
    float stu_gain_cur_  = 1.0f;

    /* Preallocated output & scratch buffers */
    std::vector<float> solo_l_, solo_r_;
    std::array<std::vector<float>, kMaxSpeakers> cr_src_conv_;
    std::array<std::vector<float>, kMaxSpeakers> cr_out_;
    std::vector<float> stu_l_, stu_r_;

    dsp::BinauralRenderer binaural_;
};

} /* namespace daw::monitor */
#endif /* DAW_SOLO_MONITOR_HPP */
