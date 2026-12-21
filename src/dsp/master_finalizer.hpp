/*
 * BroadcastDAW v4.3 — Broadcast Master Finalizer & 4x True-Peak Lookahead Brickwall Limiter:
 *   1. Phase-coherent 4-band Linkwitz-Riley 24 dB/oct (LR4) binary-tree ZDF crossover with all-pass
 *      phase alignment (0.0000 dB magnitude ripple across 20 Hz..20 kHz at unity dynamics) + 4-band
 *      stereo-linked multiband compressor/density processor.
 *   2. Slow LUFS Target Assist leveler (15..30 s integration, +/-6.0 dB range, freeze < -50 LUFS).
 *   3. 4x Oversampled True-Peak Lookahead Brickwall Limiter (1.500 ms lookahead = 72 samples @ 48 kHz /
 *      144 samples @ 96 kHz): two-stage oversampled peak detector + C^1 triangular attack + dual-stage
 *      program-dependent release. Guarantees output <= ceiling_dbtp + 0.05 dB even at +12 dB fs/4 @ 45 deg.
 */
#ifndef DAW_DSP_MASTER_FINALIZER_HPP
#define DAW_DSP_MASTER_FINALIZER_HPP

#include "dsp/loudness_r128.hpp"

#include <array>
#include <atomic>
#include <cstdint>

namespace daw::dsp {

constexpr uint32_t kFinalizerBands = 4u;

struct FinalizerBandParams {
    std::atomic<bool> comp_on{true};
    std::atomic<float> thresh_db{-18.0f};
    std::atomic<float> ratio{2.0f};       /* 1.0 .. 10.0 */
    std::atomic<float> attack_ms{12.0f};  /* 1.0 .. 80.0 ms */
    std::atomic<float> release_ms{140.0f};/* 30.0 .. 600.0 ms */
    std::atomic<float> makeup_db{0.0f};   /* -12.0 .. +12.0 dB */

    FinalizerBandParams() = default;
    FinalizerBandParams(const FinalizerBandParams &) = delete;
    FinalizerBandParams &operator=(const FinalizerBandParams &) = delete;
};

struct MasterFinalizerParams {
    std::atomic<bool> multiband_on{false};
    std::array<std::atomic<float>, 3> xover_hz{ 120.0f, 1200.0f, 6500.0f };
    std::array<FinalizerBandParams, kFinalizerBands> bands;

    std::atomic<bool> lufs_assist_on{false};
    std::atomic<float> target_lufs{-14.0f};

    std::atomic<bool> limiter_on{false};
    std::atomic<float> ceiling_dbtp{-1.0f};       /* -6.0 .. -0.1 dBTP */
    std::atomic<float> limiter_drive_db{0.0f};    /* -12.0 .. +18.0 dB */
    std::atomic<float> limiter_release_ms{120.0f};/* 20.0 .. 500.0 ms */
    std::atomic<uint8_t> preset{static_cast<uint8_t>(LoudnessPreset::Stream)};

    MasterFinalizerParams() { reset(); }
    MasterFinalizerParams(const MasterFinalizerParams &) = delete;
    MasterFinalizerParams &operator=(const MasterFinalizerParams &) = delete;

    void reset();
    void apply_preset(LoudnessPreset p);
};

class MasterFinalizer {
public:
    /* Max lookahead at 96 kHz = 144 samples (1.500 ms); stage-1 ring = 256, stage-2 ring = 32 */
    static constexpr uint32_t kMaxBoxHalf = 64u;
    static constexpr uint32_t kMaxStage1Ring = 256u;
    static constexpr uint32_t kMaxStage2Ring = 32u;

    void prepare(double sample_rate);
    void reset();
    void process_stereo(const MasterFinalizerParams &p, float *l, float *r, uint32_t n);

    uint32_t latency_samples(const MasterFinalizerParams &p) const {
        return p.limiter_on.load(std::memory_order_relaxed) ? lim_latency_ : 0u;
    }

    float band_gr_db(uint32_t b) const { return band_gr_db_[b % kFinalizerBands].load(std::memory_order_relaxed); }
    float assist_gain_db() const { return assist_gain_db_.load(std::memory_order_relaxed); }
    float limiter_gr_db() const { return limiter_gr_db_.load(std::memory_order_relaxed); }

private:
    struct Zdf2 {
        double a1 = 0.0, a2 = 0.0, a3 = 0.0;
        double m0 = 0.0, m1 = 0.0, m2 = 0.0;
        double ic1 = 0.0, ic2 = 0.0;
        void reset_state() { ic1 = 0.0; ic2 = 0.0; }
        inline double tick(double v0) {
            const double v3 = v0 - ic2;
            const double v1 = a1 * ic1 + a2 * v3;
            const double v2 = ic2 + a2 * ic1 + a3 * v3;
            ic1 = 2.0 * v1 - ic1;
            ic2 = 2.0 * v2 - ic2;
            return m0 * v0 + m1 * v1 + m2 * v2;
        }
    };

    struct Lr4TreeChannel {
        Zdf2 lp2a, lp2b, hp2a, hp2b;
        Zdf2 ap_lo, ap_hi;
        Zdf2 lp1a, lp1b, hp1a, hp1b;
        Zdf2 lp3a, lp3b, hp3a, hp3b;
        void reset_state();
        void split(double x, double &b0, double &b1, double &b2, double &b3);
    };

    struct KwBiquad {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
        double z1 = 0.0, z2 = 0.0;
        void reset_state() { z1 = 0.0; z2 = 0.0; }
        inline double tick(double x) {
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
    };

    void update_xover(float f1, float f2, float f3);

    double fs_ = 48000.0;
    uint32_t lim_latency_ = 72u; /* 72 @ 48 kHz, 144 @ 96 kHz (exact 1.500 ms) */
    uint32_t box_half_ = 28u;    /* 28 @ 48 kHz (2*28=56), 64 @ 96 kHz (2*64=128) */
    uint32_t s1_delay_ = 63u;    /* 7 (FIR) + 2*box_half_ */
    uint32_t s2_delay_ = 9u;     /* 7 (FIR) + 2 (lookahead catch) => s1_delay_ + s2_delay_ == lim_latency_ */

    /* 4-Band LR4 crossover + multiband dynamics */
    float cur_f1_ = -1.0f, cur_f2_ = -1.0f, cur_f3_ = -1.0f;
    Lr4TreeChannel xover_l_, xover_r_;
    std::array<float, kFinalizerBands> mb_env_{};

    /* LUFS Target Assist internal K-weighted tracker (18 s integration, freeze < -50 LUFS) */
    KwBiquad as_s1_l_, as_s2_l_, as_s1_r_, as_s2_r_;
    double as_fast_e_ = 0.0;
    double as_slow_e_ = 0.0;
    bool as_seeded_ = false;
    float as_gain_db_ = 0.0f;

    /* 4x True-Peak Lookahead Brickwall Limiter state (0 RT allocations) */
    TruePeakDetector4x lim_tp1_l_, lim_tp1_r_;
    TruePeakDetector4x lim_tp2_l_, lim_tp2_r_;
    std::array<float, kMaxStage1Ring> s1_buf_l_{}, s1_buf_r_{};
    uint32_t s1_wp_ = 0u;
    /* Fixed monotonic deque ring of size 256 for sliding minimum over 2*box_half_ */
    std::array<uint64_t, 256> dq_idx_{};
    std::array<float, 256> dq_val_{};
    uint32_t dq_head_ = 0u, dq_tail_ = 0u;
    uint64_t lim_sample_idx_ = 0u;

    float lim_rel_g_ = 1.0f, lim_rel_mem_ = 1.0f;
    std::array<float, kMaxBoxHalf> box1_{}, box2_{};
    uint32_t bp1_ = 0u, bp2_ = 0u;
    double bs1_ = 28.0, bs2_ = 28.0;

    std::array<float, kMaxStage2Ring> s2_buf_l_{}, s2_buf_r_{};
    uint32_t s2_wp_ = 0u;
    float g2_h0_ = 1.0f, g2_h1_ = 1.0f, g2_h2_ = 1.0f;

    /* Published telemetry */
    std::array<std::atomic<float>, kFinalizerBands> band_gr_db_{};
    std::atomic<float> assist_gain_db_{0.0f};
    std::atomic<float> limiter_gr_db_{0.0f};
};

} /* namespace daw::dsp */
#endif
