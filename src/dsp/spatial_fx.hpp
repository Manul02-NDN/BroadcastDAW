/*
 * BroadcastDAW v4.3 — Studio Spatial Processor (4 x Stereo Spatial FX Buses with Tail Auto-Ducking):
 *   - Vocal Lush Plate: 4 input all-pass diffusers + modulated 8x8 Fast Walsh-Hadamard FDN
 *     (Pre-Delay 0..120 ms, Decay RT60 0.3..6.0 s, LF/HF Damping, Low/High Cut).
 *   - Concert Hall & Ambience Room: 12-tap stereo early-reflection cluster + decorrelated 8x8 FDN tail.
 *   - Broadcast Tap-Tempo Delay: BPM (40..240) + subdivision (1/4, 1/8, 1/8D, 1/16), Stereo / Ping-Pong,
 *     click-free dual-tap crossfade on tempo change, band-limited feedback loop.
 *   - Built-in FX Tail Auto-Ducking (0..-18 dB) keyed from dry FX input or Console DUCK 1..4 buses.
 *
 * Pre-allocated fixed delay buffers in prepare(sample_rate): 0 heap allocations in process().
 */
#ifndef DAW_DSP_SPATIAL_FX_HPP
#define DAW_DSP_SPATIAL_FX_HPP

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

namespace daw::dsp {

constexpr uint32_t kSpatialFxBuses = 4u;

enum class FxType : uint8_t {
    VocalPlate   = 0,
    ConcertHall  = 1,
    AmbienceRoom = 2,
    TapDelay     = 3
};

enum class DelaySubdiv : uint8_t {
    Quarter      = 0, /* 1/4  (1.00 beat) */
    Eighth       = 1, /* 1/8  (0.50 beat) */
    DottedEighth = 2, /* 1/8D (0.75 beat) */
    Sixteenth    = 3  /* 1/16 (0.25 beat) */
};

const char *fx_type_name(FxType t);
const char *delay_subdiv_name(DelaySubdiv s);

struct SpatialFxParams {
    std::atomic<bool> on{false};
    std::atomic<uint8_t> type{static_cast<uint8_t>(FxType::VocalPlate)};
    std::atomic<uint8_t> src_aux{12u};        /* 0..15 -> Aux 1..16 feeding this FX bus */

    /* Reverb / FDN controls */
    std::atomic<float> predelay_ms{18.0f};    /* 0.0 .. 120.0 ms */
    std::atomic<float> decay_rt60_s{1.8f};    /* 0.3 .. 6.0 s */
    std::atomic<float> size{0.75f};           /* 0.25 .. 1.40 */
    std::atomic<float> diffusion{0.72f};      /* 0.0 .. 0.88 */
    std::atomic<float> hf_damp{0.38f};        /* 0.0 .. 0.92 */
    std::atomic<float> lf_damp{0.18f};        /* 0.0 .. 0.85 */
    std::atomic<float> low_cut_hz{110.0f};    /* 20.0 .. 600.0 Hz */
    std::atomic<float> high_cut_hz{10000.0f}; /* 1500.0 .. 20000.0 Hz */

    /* Tap-Tempo Delay controls */
    std::atomic<float> bpm{120.0f};           /* 40.0 .. 240.0 BPM */
    std::atomic<uint8_t> subdiv{static_cast<uint8_t>(DelaySubdiv::Eighth)};
    std::atomic<bool> ping_pong{true};        /* true = Ping-Pong, false = Stereo */
    std::atomic<float> feedback{0.38f};       /* 0.0 .. 0.88 */

    /* Built-in FX Tail Auto-Ducking */
    std::atomic<bool> duck_on{true};
    std::atomic<uint8_t> duck_src{0u};        /* 0 = Self Dry Input, 1..4 = Console DUCK 1..4 */
    std::atomic<float> duck_thresh_db{-28.0f};/* -60.0 .. -6.0 dBFS */
    std::atomic<float> duck_depth_db{-8.0f};  /* -18.0 .. 0.0 dB */
    std::atomic<float> duck_release_ms{220.0f};/* 40.0 .. 1000.0 ms */

    /* Return routing extensions (in addition to BusRoute to_pgm / to_clean / dest) */
    std::atomic<uint8_t> to_stem{0u};         /* 0 = none, 1..8 = Stem 1..8 */
    std::atomic<uint16_t> to_aux_mask{0u};    /* Aux / IEM 1..16 return send mask */
    std::atomic<float> to_aux_db{-6.0f};      /* Aux / IEM return send level (-40..+6 dB) */

    SpatialFxParams() { reset(0u); }
    SpatialFxParams(const SpatialFxParams &) = delete;
    SpatialFxParams &operator=(const SpatialFxParams &) = delete;

    void reset(uint32_t slot_idx);
};

class SpatialFxProcessor {
public:
    static constexpr uint32_t kNumAp = 4u;
    static constexpr uint32_t kFdnLines = 8u;
    static constexpr uint32_t kErTaps = 12u;

    void prepare(double sample_rate);
    void reset();

    /* Processes mono send in[0..n) into wet stereo out_l[0..n), out_r[0..n).
       ext_duck_gr_db (<= 0) is supplied when p.duck_src in 1..4 selects a console DUCK 1..4 bus. */
    void process(const SpatialFxParams &p, const float *in, float *out_l, float *out_r, uint32_t n, float ext_duck_gr_db = 0.0f);

    float tail_duck_gr_db() const { return tail_gr_db_.load(std::memory_order_relaxed); }

private:
    struct OnePoleLP {
        float z = 0.0f;
        void reset() { z = 0.0f; }
        inline float tick(float x, float damp) {
            z = (1.0f - damp) * x + damp * z;
            return z;
        }
    };
    struct DcBlocker {
        float x1 = 0.0f, y1 = 0.0f;
        void reset() { x1 = 0.0f; y1 = 0.0f; }
        inline float tick(float x, float r) {
            const float y = x - x1 + r * y1;
            x1 = x;
            y1 = y;
            return y;
        }
    };

    double fs_ = 48000.0;
    uint8_t last_type_ = 255u;

    /* Input ZDF 1-pole Low-Cut / High-Cut */
    float in_hp_x1_ = 0.0f, in_hp_y1_ = 0.0f;
    float in_lp_z_ = 0.0f;

    /* Pre-delay & Early-Reflection shared line (power-of-two size >= 160 ms @ 96k = 16384) */
    uint32_t pre_mask_ = 16383u;
    uint32_t pre_wp_ = 0u;
    std::vector<float> pre_buf_;

    /* 4 input Schroeder all-pass diffusers */
    std::array<uint32_t, kNumAp> ap_len_{};
    std::array<uint32_t, kNumAp> ap_pos_{};
    std::array<std::vector<float>, kNumAp> ap_buf_;

    /* 8x8 Hadamard FDN lines (power-of-two mask per line, >= 16384 @ 96k) */
    uint32_t fdn_mask_ = 16383u;
    uint32_t fdn_wp_ = 0u;
    std::array<float, kFdnLines> fdn_base_len_{};
    std::array<std::vector<float>, kFdnLines> fdn_buf_;
    std::array<OnePoleLP, kFdnLines> fdn_hf_{};
    std::array<OnePoleLP, kFdnLines> fdn_lf_{};
    std::array<DcBlocker, kFdnLines> fdn_dc_{};
    std::array<float, kFdnLines> lfo_phase_{};
    std::array<float, kFdnLines> lfo_inc_{};

    /* Broadcast Tap-Tempo Delay stereo lines (power-of-two >= 2.0 s @ 96k = 262144) */
    uint32_t dly_mask_ = 262143u;
    uint32_t dly_wp_ = 0u;
    std::vector<float> dly_l_, dly_r_;
    uint32_t cur_dly_samps_ = 24000u, prev_dly_samps_ = 24000u, dly_xf_left_ = 0u, dly_xf_len_ = 256u;
    OnePoleLP dly_lp_l_, dly_lp_r_;
    DcBlocker dly_hp_l_, dly_hp_r_;

    /* Tail Auto-Ducking envelope */
    float duck_env_ = 0.0f;
    float duck_gain_ = 1.0f;
    std::atomic<float> tail_gr_db_{0.0f};
};

} /* namespace daw::dsp */
#endif
