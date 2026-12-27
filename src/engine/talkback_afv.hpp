/*
 * BroadcastDAW v4.6.0 — 4-Group Broadcast Talkback Matrix (Talk Direct + Extend on Talkback + ON AIR PGM Guard)
 *                       & Native AFV (Audio Follows Video) Engine over ChronoAV SHM ("AFV1")
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 *
 * Strictly Hard-RT safe: 0 heap allocations in process_rt(), 0 mutexes.
 */
#ifndef DAW_TALKBACK_AFV_HPP
#define DAW_TALKBACK_AFV_HPP

#include "daw/daw_av_shm.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

namespace daw::monitor {

constexpr uint32_t kTalkbackGroups = 4u;
constexpr uint32_t kTbAuxCount     = 16u;
constexpr uint32_t kTbMmCount      = 16u;
constexpr uint32_t kTbMatrixCount  = 8u;
constexpr uint32_t kAfvMaxChannels = 256u;
constexpr int64_t  kAfvTimeoutNs   = 2000000000LL; /* 2.0 s Tally timeout -> Fallback Open */

/* ===================== 1. 4-Group Talkback, Talk Direct & Extend on Talkback ===================== */

enum class TalkbackButtonMode : uint8_t { Momentary = 0, Latch = 1 };
enum class TalkbackCommsType  : uint8_t { Cue = 0, Conference = 1 };

struct TalkbackGroupConfig {
    TalkbackButtonMode button_mode     = TalkbackButtonMode::Momentary;
    TalkbackCommsType  comms_type      = TalkbackCommsType::Cue;
    uint16_t           aux_mask        = 0u; /* Aux 1..16 */
    uint16_t           mm_mask         = 0u; /* Mix-Minus 1..16 */
    uint8_t            matrix_mask     = 0u; /* Matrix 1..8 */
    bool               to_studio       = false;
    bool               to_chrono_stage = false; /* ChronoOS Stage TB (:50211 / Ch 255-256) */
    bool               to_main1_pgm    = false; /* HARD-BLOCKED when on_air == true */
};

struct TalkbackOutputs {
    float *aux_bus[kTbAuxCount]{};       /* in-place duck + TB inject */
    float *mm_l[kTbMmCount]{};           /* in-place duck + TB inject */
    float *mm_r[kTbMmCount]{};
    float *studio_l = nullptr;
    float *studio_r = nullptr;
    float *matrix_l[kTbMatrixCount]{};
    float *matrix_r[kTbMatrixCount]{};
    float *chrono_stage_l = nullptr;     /* Ch 255 */
    float *chrono_stage_r = nullptr;     /* Ch 256 */
    float *main1_pgm_l = nullptr;        /* ONLY touched when on_air == false! */
    float *main1_pgm_r = nullptr;
};

class TalkbackMatrix {
public:
    TalkbackMatrix();

    void prepare(uint32_t sample_rate, uint32_t max_block_frames);
    void reset() noexcept;

    void set_on_air(bool on) noexcept { on_air_.store(on, std::memory_order_release); }
    bool is_on_air() const noexcept { return on_air_.load(std::memory_order_acquire); }

    void set_group_config(uint32_t grp, const TalkbackGroupConfig &cfg) noexcept;
    TalkbackGroupConfig group_config(uint32_t grp) const noexcept;

    /* Button trigger: Momentary sets directly; Latch toggles on rising edge */
    void set_group_pressed(uint32_t grp, bool pressed) noexcept;
    bool group_active(uint32_t grp) const noexcept;

    /* Talk Direct: instant talk to selected channel's Aux / Mix-Minus */
    void set_talk_direct(bool active, uint16_t aux_mask, uint16_t mm_mask) noexcept;
    bool talk_direct_active() const noexcept { return td_active_.load(std::memory_order_acquire); }

    /* Global Talkback behavior */
    void set_cr_auto_dim_enabled(bool on) noexcept { cr_auto_dim_en_.store(on, std::memory_order_release); }
    void set_ducking_db(float db) noexcept;          /* default -15.0 dB */
    void set_extend_hold_sec(float sec) noexcept;    /* 0.5 .. 5.0 s (0 = disabled) */
    void set_mic_gain_db(float db) noexcept;

    /*
     * Hard-RT Zero-Allocation processing:
     *   - tb_mic_in: mono Talkback Mic buffer (HPF 100 Hz + fast voice leveler/limiter applied).
     *   - out: in-place target buses (ducks program by ducking_db and injects processed TB voice).
     *   - Guarantees Main 1 PGM is NEVER modified when on_air == true!
     */
    void process_rt(const float *tb_mic_in, TalkbackOutputs &out, uint32_t frames) noexcept;

    /* Status for Control Room Auto-Dim & UI telemetry */
    bool any_talkback_active() const noexcept { return any_active_.load(std::memory_order_relaxed); }
    bool cr_auto_dim_request() const noexcept { return cr_auto_dim_req_.load(std::memory_order_relaxed); }
    bool pgm_blocked_by_on_air() const noexcept { return pgm_blocked_.load(std::memory_order_relaxed); }
    bool extend_holding() const noexcept { return extend_holding_.load(std::memory_order_relaxed); }

private:
    static float db_to_lin(float db) noexcept;
    void process_mic_chain_rt(const float *in, float *dst, uint32_t n) noexcept;

    uint32_t sr_ = 48000u;
    uint32_t max_block_ = 512u;
    float    ramp_step_ = 1.0f / 240.0f;

    /* 100 Hz 2nd-order Butterworth HPF coefficients & state */
    float b0_ = 1.0f, b1_ = 0.0f, b2_ = 0.0f, a1_ = 0.0f, a2_ = 0.0f;
    float z1_ = 0.0f, z2_ = 0.0f;
    float lvl_env_ = 0.0f; /* fast voice leveler envelope */

    std::atomic<bool>  on_air_{false};
    std::atomic<bool>  cr_auto_dim_en_{true};
    std::atomic<float> ducking_db_{-15.0f};
    std::atomic<float> extend_hold_sec_{0.0f};
    std::atomic<float> mic_gain_db_{0.0f};

    std::array<TalkbackGroupConfig, kTalkbackGroups> grp_cfg_{};
    std::array<std::atomic<bool>, kTalkbackGroups>   grp_active_{};
    std::array<bool, kTalkbackGroups>                grp_prev_btn_{};

    std::atomic<bool>     td_active_{false};
    std::atomic<uint16_t> td_aux_mask_{0u};
    std::atomic<uint16_t> td_mm_mask_{0u};

    /* Extend on Talkback hold timer (in samples) & last active masks */
    uint32_t extend_rem_samples_ = 0u;
    uint16_t ext_aux_mask_       = 0u;
    uint16_t ext_mm_mask_        = 0u;
    bool     ext_studio_         = false;
    uint8_t  ext_matrix_mask_    = 0u;
    bool     ext_chrono_stage_   = false;

    /* Smoothed ducking & inject envelopes */
    std::array<float, kTbAuxCount>    aux_env_{};
    std::array<float, kTbMmCount>     mm_env_{};
    std::array<float, kTbMatrixCount> mat_env_{};
    float stu_env_   = 0.0f;
    float stage_env_ = 0.0f;
    float pgm_env_   = 0.0f;

    std::atomic<bool> any_active_{false};
    std::atomic<bool> cr_auto_dim_req_{false};
    std::atomic<bool> pgm_blocked_{false};
    std::atomic<bool> extend_holding_{false};

    std::vector<float> mic_proc_;
};

/* ===================== 2. Native AFV (Audio Follows Video) Engine ===================== */

struct AfvChannelConfig {
    bool     enabled       = false;
    uint64_t camera_mask   = 0u;     /* bitmask of OBS/LanVid cameras 0..63 */
    float    attack_ms     = 35.0f;  /* 5..2000 ms */
    float    hold_ms       = 250.0f; /* 0..5000 ms */
    float    release_ms    = 120.0f; /* 10..3000 ms */
    float    off_atten_db  = -18.0f; /* 0..-90 dB (or -120 dB = full mute) */
    bool     pvw_prewarm   = false;  /* Preview pre-warm (-24 dB + PFL hint) */
    float    pvw_prewarm_db = -24.0f;
};

class AfvEngine {
public:
    AfvEngine();

    void prepare(uint32_t sample_rate) noexcept;
    void reset() noexcept;

    void set_master_enable(bool on) noexcept { master_enable_.store(on, std::memory_order_release); }
    bool master_enable() const noexcept { return master_enable_.load(std::memory_order_acquire); }

    void set_channel_config(uint32_t ch, const AfvChannelConfig &cfg) noexcept;
    AfvChannelConfig channel_config(uint32_t ch) const noexcept;

    /*
     * Hard-RT Zero-Allocation AFV update from ChronoAV SHM block ("AFV1"):
     *   - Reads afv_pgm_tally_mask, afv_pvw_tally_mask, afv_heartbeat_ns lock-free.
     *   - If (now_ns - afv_heartbeat_ns > 2.0 s) or SHM invalid -> Fallback Open (gain = 1.0)!
     *   - Computes per-channel linear AFV gain into gain_out[0..num_ch-1] and optional in-place audio scaling.
     */
    void process_block_rt(const av::ChronoAvShmBlock *shm, int64_t now_ns,
                          uint32_t frames, uint32_t num_ch,
                          float *const *audio_ch = nullptr,
                          float *gain_out = nullptr) noexcept;

    /* Telemetry */
    bool     fallback_open_active() const noexcept { return fallback_open_.load(std::memory_order_relaxed); }
    uint64_t last_pgm_mask() const noexcept { return last_pgm_mask_.load(std::memory_order_relaxed); }
    uint64_t last_pvw_mask() const noexcept { return last_pvw_mask_.load(std::memory_order_relaxed); }
    float    channel_gain(uint32_t ch) const noexcept { return (ch < kAfvMaxChannels) ? ch_gain_cur_[ch] : 1.0f; }
    bool     channel_pvw_pfl_hint(uint32_t ch) const noexcept {
        return (ch < kAfvMaxChannels) ? ch_pvw_hint_[ch].load(std::memory_order_relaxed) : false;
    }

private:
    static float db_to_lin(float db) noexcept;

    uint32_t sr_ = 48000u;
    std::atomic<bool> master_enable_{false};
    std::atomic<bool> fallback_open_{false};
    std::atomic<uint64_t> last_pgm_mask_{0u};
    std::atomic<uint64_t> last_pvw_mask_{0u};

    std::array<AfvChannelConfig, kAfvMaxChannels> cfg_{};
    std::array<float, kAfvMaxChannels>            ch_gain_cur_{};
    std::array<uint32_t, kAfvMaxChannels>         ch_hold_rem_{};
    std::array<std::atomic<bool>, kAfvMaxChannels> ch_pvw_hint_{};
};

} /* namespace daw::monitor */
#endif /* DAW_TALKBACK_AFV_HPP */
