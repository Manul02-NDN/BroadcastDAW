/*
 * BroadcastDAW v4.5.0 — 5-Tier Broadcast Console Bus Graph, A/B Input Redundancy,
 *                       Internal Signal Generator, VCA / Flip / Spill & RCU Topology
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 *
 * Hierarchy (zero RT heap allocations, zero mutex locks in RT callback):
 *   - 8  x Main Busses       (each with independent BusFormat, EBU R128 meter & 4x True-Peak Limiter)
 *   - 16 x Sub Busses        (direct / post-fader grouping -> Mains / Matrix)
 *   - 16 x Aux Busses        (Pre-Fader / Post-EQ / Post-Fader + pan)
 *   - 16 x Mix-Minus (N-1)   (exact partition-summed clean return; own voice <= -110 dBFS)
 *   - 8  x Output Matrix     (sums any Main / Sub / Aux / Direct Input with Gain + Phase + Delay)
 *   - 16 x VCA Groups        (Move Faders vs Indicator Only, Allow VCA Mute Override, Flip, Spill)
 */
#ifndef DAW_BUS_GRAPH_HPP
#define DAW_BUS_GRAPH_HPP

#include "dsp/chain_fx.hpp"
#include "dsp/loudness_r128.hpp"
#include "dsp/spatial_formats.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

namespace daw::graph {

constexpr uint32_t kMainBusses     = 8u;
constexpr uint32_t kSubBusses      = 16u;
constexpr uint32_t kAuxBusses      = 16u;
constexpr uint32_t kMixMinusBusses = 16u;
constexpr uint32_t kMatrixBusses   = 8u;
constexpr uint32_t kVcaGroups      = 16u;
constexpr uint32_t kMaxGraphChans  = 256u;
constexpr uint32_t kMaxDelaySamples48k = 48000u; /* 1000 ms @ 48 kHz */

/* ===================== 1. Internal Signal Generator ===================== */

enum class GenWaveform : uint8_t {
    Off        = 0,
    Sine       = 1,
    Ebu1kNeg20 = 2, /* 1 kHz @ -20 dBFS */
    Ebu1kNeg18 = 3, /* 1 kHz @ -18 dBFS */
    WhiteNoise = 4,
    PinkNoise  = 5,
    LogSweep   = 6,
    BlitsId    = 7  /* Multi-channel BLITS identification tones */
};

class InternalSignalGenerator {
public:
    void prepare(uint32_t sample_rate) noexcept;
    void set_waveform(GenWaveform wf) noexcept { wf_.store(static_cast<uint8_t>(wf), std::memory_order_relaxed); }
    void set_freq_hz(float hz) noexcept { freq_hz_.store(hz, std::memory_order_relaxed); }
    void set_level_dbfs(float db) noexcept { level_dbfs_.store(db, std::memory_order_relaxed); }

    /* Returns false when ON AIR lock refuses direct injection into a Main bus */
    bool generate_rt(float *out, uint32_t frames, uint32_t ch_index, bool target_is_main, bool on_air_locked) noexcept;

private:
    uint32_t sr_ = 48000u;
    std::atomic<uint8_t> wf_{static_cast<uint8_t>(GenWaveform::Off)};
    std::atomic<float>   freq_hz_{1000.0f};
    std::atomic<float>   level_dbfs_{-20.0f};
    double   phase_ = 0.0;
    double   sweep_pos_ = 0.0;
    uint32_t rng_ = 0x12345678u;
    float    pink_b_[3]{};
};

/* ===================== 2. A/B Redundant Input + 0..1000 ms Delay ===================== */

struct InputRedundancyConfig {
    bool     use_b               = false;
    bool     auto_failover       = false;
    float    silence_thresh_dbfs = -85.0f;
    float    backup_valid_dbfs   = -60.0f;
    uint32_t failover_hold_ms    = 1000u; /* 200..5000 ms */
    float    trim_db             = 0.0f;  /* -60..+24 dB */
    bool     phase_invert        = false;
    float    delay_ms            = 0.0f;  /* 0..1000 ms */
};

class RedundantInputStage {
public:
    void prepare(uint32_t sample_rate); /* allocates 1000 ms delay buffer ONCE (non-RT) */
    void reset() noexcept;
    void set_config(const InputRedundancyConfig &c) noexcept;

    /* Hard-RT 0-alloc processing with 5 ms equal-power crossfade A<->B and Auto-Failover */
    void process_rt(const float *in_a, const float *in_b, float *out, uint32_t frames) noexcept;

    bool using_b() const noexcept { return using_b_state_.load(std::memory_order_relaxed); }
    bool failover_alert() const noexcept { return failover_alert_.load(std::memory_order_relaxed); }
    void clear_alert() noexcept { failover_alert_.store(false, std::memory_order_relaxed); }

private:
    uint32_t sr_ = 48000u;
    uint32_t xfade_len_ = 240u; /* 5 ms @ 48 kHz */
    uint32_t xfade_pos_ = 0u;
    bool     cur_target_b_ = false;
    uint32_t silence_samples_ = 0u;
    std::atomic<bool> using_b_state_{false};
    std::atomic<bool> failover_alert_{false};

    InputRedundancyConfig cfg_{};
    std::vector<float> delay_buf_;
    uint32_t delay_wpos_ = 0u;
};

/* ===================== 3. 5-Tier Broadcast Bus Graph + VCA / Flip / Spill ===================== */

enum class AuxTapPoint : uint8_t { PreFader = 0, PostEq = 1, PostFader = 2 };
enum class VcaDisplayMode : uint8_t { MoveFaders = 0, IndicatorOnly = 1 };

struct VcaGroupState {
    float          level_db      = 0.0f; /* -120..+12 dB */
    bool           mute          = false;
    VcaDisplayMode display_mode  = VcaDisplayMode::MoveFaders;
    bool           mute_override = false; /* Allow VCA Mute Override */
};

struct MatrixSend {
    bool  on         = false;
    float gain_db    = 0.0f;
    bool  phase_inv  = false;
    float delay_ms   = 0.0f;
};

struct GraphTopology {
    std::array<dsp::BusFormat, kMainBusses> main_formats{};
    std::array<dsp::BusFormat, kSubBusses>  sub_formats{};

    /* Per-channel routing (up to 64 active console channels in Phase 1 graph) */
    static constexpr uint32_t kGraphCh = 256u;
    struct ChanAssign {
        uint8_t  main_mask  = 0x01u; /* bitmask of Mains 0..7 */
        uint16_t sub_mask   = 0u;    /* bitmask of Subs 0..15 */
        uint16_t aux_mask   = 0u;    /* bitmask of Aux 0..15 */
        uint8_t  mix_minus  = 0u;    /* 0 = none, 1..16 = Host/Guest N-1 partition */
        uint16_t vca_mask   = 0u;    /* bitmask of VCA 0..15 */
        bool     vca_mute_override = false;
        float    fader_db   = 0.0f;
        float    pan        = 0.0f;  /* -1..+1 */
        bool     mute       = false;
        AuxTapPoint aux_tap = AuxTapPoint::PostFader;
        std::array<float, kAuxBusses> aux_db{};
    };
    std::array<ChanAssign, kGraphCh> ch{};
    std::array<VcaGroupState, kVcaGroups> vca{};

    /* Matrix 1..8 sources: Mains 0..7 + Subs 0..15 */
    std::array<std::array<MatrixSend, kMainBusses>, kMatrixBusses> mat_from_main{};
    std::array<std::array<MatrixSend, kSubBusses>,  kMatrixBusses> mat_from_sub{};

    /* Processor buffer & Input Buffer Scale settings */
    uint32_t proc_buffer_samples = 0u; /* 0 = Auto, else 32..2048 */
    uint8_t  input_buffer_scale  = 5u; /* 0..8, default 5 */
};

class BroadcastBusGraph {
public:
    BroadcastBusGraph();
    void prepare(uint32_t sample_rate, uint32_t max_block_frames);

    /* ON AIR Lock: blocks structural bus format changes, bus add/remove, and generator-to-Main */
    void set_on_air(bool on) noexcept { on_air_.store(on, std::memory_order_release); }
    bool is_on_air() const noexcept { return on_air_.load(std::memory_order_acquire); }

    bool set_main_format(uint32_t main_idx, dsp::BusFormat fmt);
    bool publish_topology(const GraphTopology &topo);
    const GraphTopology &active_topology() const noexcept { return slots_[active_idx_.load(std::memory_order_acquire)]; }

    /* Fader Flip (Sends on Faders) & VCA/Bus Spill UI state */
    void set_fader_flip(bool on, uint8_t aux_or_mm_idx = 0u) noexcept;
    bool fader_flip_active() const noexcept { return flip_on_.load(std::memory_order_relaxed); }
    void set_spill(bool on, uint8_t vca_or_sub_idx = 0u) noexcept;
    bool spill_active() const noexcept { return spill_on_.load(std::memory_order_relaxed); }

    /* Effective channel gain & mute after VCA summing + Allow VCA Mute Override */
    static float effective_channel_gain_db(const GraphTopology &t, uint32_t ch_idx, bool &is_muted_out) noexcept;

    /*
     * Hard-RT Zero-Allocation block execution:
     *   in_ch[0..num_ch-1] -> mono channel buffers (length = frames)
     *   Computes all 8 Mains (with EBU R128 + 4x True-Peak), 16 Subs, 16 Aux, 16 Mix-Minus (N-1),
     *   and 8 Output Matrices with 0 heap allocations and 0 mutexes.
     */
    void process_block_rt(const float *const *in_ch, uint32_t num_ch, uint32_t frames) noexcept;

    const float *main_out_l(uint32_t m) const noexcept { return (m < kMainBusses) ? main_l_[m].data() : nullptr; }
    const float *main_out_r(uint32_t m) const noexcept { return (m < kMainBusses) ? main_r_[m].data() : nullptr; }
    const float *sub_out_l(uint32_t s) const noexcept  { return (s < kSubBusses)  ? sub_l_[s].data()  : nullptr; }
    const float *aux_out(uint32_t a) const noexcept    { return (a < kAuxBusses)  ? aux_buf_[a].data() : nullptr; }
    const float *mix_minus_l(uint32_t mm) const noexcept { return (mm < kMixMinusBusses) ? mm_l_[mm].data() : nullptr; }
    const float *mix_minus_r(uint32_t mm) const noexcept { return (mm < kMixMinusBusses) ? mm_r_[mm].data() : nullptr; }
    const float *matrix_out_l(uint32_t mx) const noexcept { return (mx < kMatrixBusses) ? mat_l_[mx].data() : nullptr; }
    const float *matrix_out_r(uint32_t mx) const noexcept { return (mx < kMatrixBusses) ? mat_r_[mx].data() : nullptr; }

    float main_lufs_m(uint32_t m) const noexcept { return (m < kMainBusses) ? main_lufs_[m].load(std::memory_order_relaxed) : -70.0f; }
    float main_true_peak_db(uint32_t m) const noexcept { return (m < kMainBusses) ? main_tp_[m].load(std::memory_order_relaxed) : -120.0f; }

private:
    uint32_t sr_ = 48000u;
    uint32_t max_block_ = 512u;
    std::atomic<bool> on_air_{false};
    std::atomic<bool> flip_on_{false};
    std::atomic<uint8_t> flip_bus_{0u};
    std::atomic<bool> spill_on_{false};
    std::atomic<uint8_t> spill_group_{0u};

    /* RCU double-buffered topology */
    std::array<GraphTopology, 2> slots_{};
    std::atomic<uint32_t> active_idx_{0u};

    /* Preallocated bus audio buffers (allocated once in prepare() -> 0 RT allocations) */
    std::array<std::vector<float>, kMainBusses> main_l_, main_r_;
    std::array<std::vector<float>, kSubBusses>  sub_l_, sub_r_;
    std::array<std::vector<float>, kAuxBusses>  aux_buf_;
    std::array<std::vector<float>, kMixMinusBusses> mm_l_, mm_r_;
    std::array<std::vector<float>, kMixMinusBusses + 1u> part_l_, part_r_; /* 0 = unbound, 1..16 = guest k */
    std::array<std::vector<float>, kMatrixBusses> mat_l_, mat_r_;

    /* Independent EBU R128 meter per Main bus */
    std::array<dsp::LoudnessMeterR128, kMainBusses> main_r128_;
    std::array<std::atomic<float>, kMainBusses> main_lufs_{};
    std::array<std::atomic<float>, kMainBusses> main_tp_{};
};

} /* namespace daw::graph */
#endif /* DAW_BUS_GRAPH_HPP */
