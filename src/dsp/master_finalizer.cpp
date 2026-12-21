#include "dsp/master_finalizer.hpp"

#include "core/daw_core.hpp"

#include <algorithm>
#include <cmath>

namespace daw::dsp {

namespace {
constexpr double kPi = 3.14159265358979323846264338327950288;
constexpr double kSqrt2 = 1.41421356237309504880168872420969808;

void design_zdf_butter2(double fc, double fs, int mode, double &a1, double &a2, double &a3, double &m0, double &m1, double &m2) {
    const double f_clamped = std::clamp(fc, 15.0, 0.46 * fs);
    const double g = std::tan(kPi * f_clamped / fs);
    a1 = 1.0 / (1.0 + g * (g + kSqrt2));
    a2 = g * a1;
    a3 = g * a2;
    if (mode == 0) { /* LP2 */
        m0 = 0.0; m1 = 0.0; m2 = 1.0;
    } else if (mode == 1) { /* HP2 */
        m0 = 1.0; m1 = -kSqrt2; m2 = -1.0;
    } else { /* AP2 matching LP4 + HP4 == (s^2 - sqrt(2)*s + 1) / (s^2 + sqrt(2)*s + 1) */
        m0 = 1.0; m1 = -2.0 * kSqrt2; m2 = 0.0;
    }
}
} /* namespace */

void MasterFinalizerParams::reset() {
    multiband_on = false;
    xover_hz[0] = 120.0f;
    xover_hz[1] = 1200.0f;
    xover_hz[2] = 6500.0f;
    static constexpr float kDefThresh[4] = { -18.0f, -18.0f, -18.0f, -20.0f };
    static constexpr float kDefRatio[4]  = { 2.0f,   2.0f,   2.0f,   2.5f   };
    static constexpr float kDefAtt[4]    = { 20.0f,  12.0f,  8.0f,   5.0f   };
    static constexpr float kDefRel[4]    = { 180.0f, 140.0f, 110.0f, 90.0f  };
    for (uint32_t b = 0u; b < kFinalizerBands; ++b) {
        bands[b].comp_on = true;
        bands[b].thresh_db = kDefThresh[b];
        bands[b].ratio = kDefRatio[b];
        bands[b].attack_ms = kDefAtt[b];
        bands[b].release_ms = kDefRel[b];
        bands[b].makeup_db = 0.0f;
    }
    lufs_assist_on = false;
    target_lufs = -14.0f;
    limiter_on = false;
    ceiling_dbtp = -1.0f;
    limiter_drive_db = 0.0f;
    limiter_release_ms = 120.0f;
    preset = static_cast<uint8_t>(LoudnessPreset::Stream);
}

void MasterFinalizerParams::apply_preset(LoudnessPreset p) {
    float tgt = -14.0f, ceil_tp = -1.0f;
    loudness_preset_targets(p, tgt, ceil_tp);
    preset = static_cast<uint8_t>(p);
    target_lufs = tgt;
    ceiling_dbtp = ceil_tp;
}

void MasterFinalizer::Lr4TreeChannel::reset_state() {
    lp2a.reset_state(); lp2b.reset_state(); hp2a.reset_state(); hp2b.reset_state();
    ap_lo.reset_state(); ap_hi.reset_state();
    lp1a.reset_state(); lp1b.reset_state(); hp1a.reset_state(); hp1b.reset_state();
    lp3a.reset_state(); lp3b.reset_state(); hp3a.reset_state(); hp3b.reset_state();
}

void MasterFinalizer::Lr4TreeChannel::split(double x, double &b0, double &b1, double &b2, double &b3) {
    const double lo = lp2b.tick(lp2a.tick(x));
    const double hi = hp2b.tick(hp2a.tick(x));
    const double lo_ap = ap_lo.tick(lo);
    const double hi_ap = ap_hi.tick(hi);
    b0 = lp1b.tick(lp1a.tick(lo_ap));
    b1 = hp1b.tick(hp1a.tick(lo_ap));
    b2 = lp3b.tick(lp3a.tick(hi_ap));
    b3 = hp3b.tick(hp3a.tick(hi_ap));
}

void MasterFinalizer::update_xover(float f1, float f2, float f3) {
    const double c1 = std::clamp(static_cast<double>(f1), 25.0, 800.0);
    const double c2 = std::clamp(static_cast<double>(f2), c1 + 40.0, 6000.0);
    const double c3 = std::clamp(static_cast<double>(f3), c2 + 100.0, 0.45 * fs_);
    cur_f1_ = f1; cur_f2_ = f2; cur_f3_ = f3;

    auto set_pair = [&](Zdf2 &fa, Zdf2 &fb, double fc, int mode) {
        design_zdf_butter2(fc, fs_, mode, fa.a1, fa.a2, fa.a3, fa.m0, fa.m1, fa.m2);
        fb.a1 = fa.a1; fb.a2 = fa.a2; fb.a3 = fa.a3;
        fb.m0 = fa.m0; fb.m1 = fa.m1; fb.m2 = fa.m2;
    };
    auto set_one = [&](Zdf2 &fa, double fc, int mode) {
        design_zdf_butter2(fc, fs_, mode, fa.a1, fa.a2, fa.a3, fa.m0, fa.m1, fa.m2);
    };
    for (Lr4TreeChannel *ch : { &xover_l_, &xover_r_ }) {
        set_pair(ch->lp2a, ch->lp2b, c2, 0);
        set_pair(ch->hp2a, ch->hp2b, c2, 1);
        set_one(ch->ap_lo, c3, 2);
        set_one(ch->ap_hi, c1, 2);
        set_pair(ch->lp1a, ch->lp1b, c1, 0);
        set_pair(ch->hp1a, ch->hp1b, c1, 1);
        set_pair(ch->lp3a, ch->lp3b, c3, 0);
        set_pair(ch->hp3a, ch->hp3b, c3, 1);
    }
}

void MasterFinalizer::prepare(double sample_rate) {
    fs_ = sample_rate > 1000.0 ? sample_rate : 48000.0;
    if (fs_ >= 88200.0) {
        /* 144 samples @ 96 kHz = exact 1.500 ms: 7 (FIR1) + 2*64 (C^1 attack) + 7 (FIR2) + 2 = 144 */
        lim_latency_ = 144u;
        box_half_ = 64u;
    } else {
        /* 72 samples @ 48 kHz = exact 1.500 ms: 7 (FIR1) + 2*28 (C^1 attack) + 7 (FIR2) + 2 = 72 */
        lim_latency_ = 72u;
        box_half_ = 28u;
    }
    s1_delay_ = PolyphaseTpTable::kCenterTap + 2u * box_half_;
    s2_delay_ = PolyphaseTpTable::kCenterTap + 2u;

    /* Internal K-weighting biquads for LUFS Target Assist */
    constexpr double kF0_1 = 1681.974450955533, kG_1 = 3.999843853973347, kQ_1 = 0.7071752369554196;
    const double K1 = std::tan(kPi * kF0_1 / fs_);
    const double Vh = std::pow(10.0, kG_1 / 20.0);
    const double Vb = std::pow(Vh, 0.4996667741545416);
    const double a0_1 = 1.0 + K1 / kQ_1 + K1 * K1;
    KwBiquad s1{};
    s1.b0 = (Vh + Vb * K1 / kQ_1 + K1 * K1) / a0_1;
    s1.b1 = 2.0 * (K1 * K1 - Vh) / a0_1;
    s1.b2 = (Vh - Vb * K1 / kQ_1 + K1 * K1) / a0_1;
    s1.a1 = 2.0 * (K1 * K1 - 1.0) / a0_1;
    s1.a2 = (1.0 - K1 / kQ_1 + K1 * K1) / a0_1;

    constexpr double kF0_2 = 38.13547087602444, kQ_2 = 0.5003270373238773;
    const double K2 = std::tan(kPi * kF0_2 / fs_);
    const double a0_2 = 1.0 + K2 / kQ_2 + K2 * K2;
    const double K2_48 = std::tan(kPi * kF0_2 / 48000.0);
    const double hf_itu = 1.0 + K2_48 / kQ_2 + K2_48 * K2_48;
    KwBiquad s2{};
    s2.b0 = hf_itu / a0_2; s2.b1 = -2.0 * hf_itu / a0_2; s2.b2 = hf_itu / a0_2;
    s2.a1 = 2.0 * (K2 * K2 - 1.0) / a0_2; s2.a2 = (1.0 - K2 / kQ_2 + K2 * K2) / a0_2;

    as_s1_l_ = s1; as_s1_r_ = s1;
    as_s2_l_ = s2; as_s2_r_ = s2;

    cur_f1_ = -1.0f;
    update_xover(120.0f, 1200.0f, 6500.0f);
    reset();
}

void MasterFinalizer::reset() {
    xover_l_.reset_state();
    xover_r_.reset_state();
    mb_env_.fill(0.0f);

    as_s1_l_.reset_state(); as_s2_l_.reset_state();
    as_s1_r_.reset_state(); as_s2_r_.reset_state();
    as_fast_e_ = 0.0;
    as_slow_e_ = 0.0;
    as_seeded_ = false;
    as_gain_db_ = 0.0f;

    lim_tp1_l_.reset(); lim_tp1_r_.reset();
    lim_tp2_l_.reset(); lim_tp2_r_.reset();
    s1_buf_l_.fill(0.0f); s1_buf_r_.fill(0.0f);
    s1_wp_ = 0u;
    dq_head_ = 0u; dq_tail_ = 0u;
    lim_sample_idx_ = 0u;
    lim_rel_g_ = 1.0f; lim_rel_mem_ = 1.0f;
    box1_.fill(1.0f); box2_.fill(1.0f);
    bp1_ = 0u; bp2_ = 0u;
    bs1_ = static_cast<double>(box_half_);
    bs2_ = static_cast<double>(box_half_);
    s2_buf_l_.fill(0.0f); s2_buf_r_.fill(0.0f);
    s2_wp_ = 0u;
    g2_h0_ = 1.0f; g2_h1_ = 1.0f; g2_h2_ = 1.0f;

    for (auto &g : band_gr_db_) g.store(0.0f, std::memory_order_relaxed);
    assist_gain_db_.store(0.0f, std::memory_order_relaxed);
    limiter_gr_db_.store(0.0f, std::memory_order_relaxed);
}

void MasterFinalizer::process_stereo(const MasterFinalizerParams &p, float *l, float *r, uint32_t n) {
    const bool mb_on = p.multiband_on.load(std::memory_order_relaxed);
    const bool as_on = p.lufs_assist_on.load(std::memory_order_relaxed);
    const bool lim_on = p.limiter_on.load(std::memory_order_relaxed);

    if (!mb_on) {
        for (auto &g : band_gr_db_) g.store(0.0f, std::memory_order_relaxed);
    }
    if (!as_on) {
        as_gain_db_ = 0.0f;
        assist_gain_db_.store(0.0f, std::memory_order_relaxed);
    }
    if (!lim_on) {
        limiter_gr_db_.store(0.0f, std::memory_order_relaxed);
    }
    if (n == 0u || (!mb_on && !as_on && !lim_on)) return;

    /* ---------------- Stage 1: 4-Band Phase-Coherent LR4 Multiband Finalizer ---------------- */
    if (mb_on) {
        const float f1 = p.xover_hz[0].load(std::memory_order_relaxed);
        const float f2 = p.xover_hz[1].load(std::memory_order_relaxed);
        const float f3 = p.xover_hz[2].load(std::memory_order_relaxed);
        if (std::fabs(f1 - cur_f1_) > 0.05f || std::fabs(f2 - cur_f2_) > 0.05f || std::fabs(f3 - cur_f3_) > 0.05f)
            update_xover(f1, f2, f3);

        struct BandCfg {
            bool active;
            float thresh_db, slope, att_a, rel_a, makeup_lin;
            float worst_gr_db;
        } bc[kFinalizerBands]{};

        for (uint32_t b = 0u; b < kFinalizerBands; ++b) {
            const FinalizerBandParams &bp = p.bands[b];
            const float ratio = std::clamp(bp.ratio.load(std::memory_order_relaxed), 1.0f, 20.0f);
            const float mk_db = std::clamp(bp.makeup_db.load(std::memory_order_relaxed), -12.0f, 12.0f);
            bc[b].active = bp.comp_on.load(std::memory_order_relaxed) && (ratio > 1.001f);
            bc[b].thresh_db = bp.thresh_db.load(std::memory_order_relaxed);
            bc[b].slope = bc[b].active ? (1.0f - 1.0f / ratio) : 0.0f;
            bc[b].att_a = static_cast<float>(1.0 - std::exp(-1.0 / std::max(1.0, fs_ * std::clamp(bp.attack_ms.load(std::memory_order_relaxed), 0.5f, 100.0f) * 0.001)));
            bc[b].rel_a = static_cast<float>(1.0 - std::exp(-1.0 / std::max(1.0, fs_ * std::clamp(bp.release_ms.load(std::memory_order_relaxed), 10.0f, 800.0f) * 0.001)));
            bc[b].makeup_lin = (std::fabs(mk_db) < 1e-5f) ? 1.0f : db_to_gain(mk_db);
            bc[b].worst_gr_db = 0.0f;
        }

        for (uint32_t i = 0u; i < n; ++i) {
            double bl[4], br[4];
            xover_l_.split(static_cast<double>(l[i]), bl[0], bl[1], bl[2], bl[3]);
            xover_r_.split(static_cast<double>(r[i]), br[0], br[1], br[2], br[3]);

            double sum_l = 0.0, sum_r = 0.0;
            for (uint32_t b = 0u; b < kFinalizerBands; ++b) {
                double g_band = static_cast<double>(bc[b].makeup_lin);
                if (bc[b].active) {
                    const float pk = static_cast<float>(std::max(std::fabs(bl[b]), std::fabs(br[b])));
                    const float a = pk > mb_env_[b] ? bc[b].att_a : bc[b].rel_a;
                    mb_env_[b] += a * (pk - mb_env_[b]);
                    const float env_db = gain_to_db(std::max(mb_env_[b], 1e-7f));
                    const float over = env_db - bc[b].thresh_db;
                    float gr_db = 0.0f;
                    constexpr float kKnee = 4.0f;
                    if (over > -0.5f * kKnee) {
                        if (over < 0.5f * kKnee) {
                            const float u = over + 0.5f * kKnee;
                            gr_db = -bc[b].slope * (u * u) / (2.0f * kKnee);
                        } else {
                            gr_db = -bc[b].slope * over;
                        }
                    }
                    if (gr_db < bc[b].worst_gr_db) bc[b].worst_gr_db = gr_db;
                    if (gr_db < -1e-4f) g_band *= static_cast<double>(db_to_gain(gr_db));
                }
                sum_l += bl[b] * g_band;
                sum_r += br[b] * g_band;
            }
            l[i] = static_cast<float>(sum_l);
            r[i] = static_cast<float>(sum_r);
        }
        for (uint32_t b = 0u; b < kFinalizerBands; ++b)
            band_gr_db_[b].store(bc[b].worst_gr_db, std::memory_order_relaxed);
    }

    /* ---------------- Stage 2: LUFS Target Assist (18 s integration, +/-6 dB, freeze < -50 LUFS) ---------------- */
    if (as_on) {
        const float target_lufs = std::clamp(p.target_lufs.load(std::memory_order_relaxed), -36.0f, -6.0f);
        const double a_fast = 1.0 - std::exp(-1.0 / std::max(1.0, fs_ * 0.400));
        const double a_slow = 1.0 - std::exp(-1.0 / std::max(1.0, fs_ * 16.0));
        const float max_step_db = static_cast<float>(2.4 / fs_); /* smooth broadcast leveler slew */

        for (uint32_t i = 0u; i < n; ++i) {
            const double yl = as_s2_l_.tick(as_s1_l_.tick(static_cast<double>(l[i])));
            const double yr = as_s2_r_.tick(as_s1_r_.tick(static_cast<double>(r[i])));
            const double e = yl * yl + yr * yr;
            as_fast_e_ = (1.0 - a_fast) * as_fast_e_ + a_fast * e;
            const double fast_lufs = -0.691 + 10.0 * std::log10(std::max(as_fast_e_, 1e-14));
            if (fast_lufs > -50.0) {
                if (!as_seeded_) { as_slow_e_ = std::max(e, 1e-8); as_seeded_ = true; }
                else as_slow_e_ = (1.0 - a_slow) * as_slow_e_ + a_slow * e;
                const float cur_lufs = static_cast<float>(-0.691 + 10.0 * std::log10(std::max(as_slow_e_, 1e-14)));
                const float want_db = std::clamp(target_lufs - cur_lufs, -6.0f, 6.0f);
                const float diff = want_db - as_gain_db_;
                as_gain_db_ += std::clamp(diff, -max_step_db, max_step_db);
            }
            const float g = db_to_gain(as_gain_db_);
            l[i] *= g;
            r[i] *= g;
        }
        assist_gain_db_.store(as_gain_db_, std::memory_order_relaxed);
    }

    /* ---------------- Stage 3: 4x True-Peak Lookahead Brickwall Limiter (1.500 ms = 72/144 samples) ---------------- */
    if (lim_on) {
        const float drive_db = std::clamp(p.limiter_drive_db.load(std::memory_order_relaxed), -12.0f, 18.0f);
        const float drive_lin = (std::fabs(drive_db) < 1e-5f) ? 1.0f : db_to_gain(drive_db);
        const float ceil_db = std::clamp(p.ceiling_dbtp.load(std::memory_order_relaxed), -12.0f, -0.05f);
        const float ceil_s1 = db_to_gain(ceil_db - 0.035f);
        const float ceil_s2 = db_to_gain(ceil_db - 0.010f);
        const double rel_ms = std::clamp(static_cast<double>(p.limiter_release_ms.load(std::memory_order_relaxed)), 15.0, 600.0);
        const float rel_fast = static_cast<float>(std::exp(-1.0 / (fs_ * rel_ms * 0.00035)));
        const float rel_slow = static_cast<float>(std::exp(-1.0 / (fs_ * rel_ms * 0.00220)));

        const uint32_t win1 = 2u * box_half_;
        const double inv_bh = 1.0 / static_cast<double>(box_half_);
        float min_total_g = 1.0f;

        for (uint32_t i = 0u; i < n; ++i) {
            const float xl = l[i] * drive_lin;
            const float xr = r[i] * drive_lin;

            /* Stage 3A: 4x oversampled True-Peak around x[n - 7] + O(1) monotonic-deque lookahead minimum */
            const float tp1 = std::max(lim_tp1_l_.process_sample(xl), lim_tp1_r_.process_sample(xr));
            const float g_req = (tp1 > ceil_s1) ? (ceil_s1 / tp1) : 1.0f;
            const uint64_t sidx = lim_sample_idx_++;

            while (dq_head_ != dq_tail_) {
                const uint32_t back = (dq_tail_ - 1u) & 255u;
                if (dq_val_[back] >= g_req) dq_tail_ = back;
                else break;
            }
            dq_idx_[dq_tail_] = sidx;
            dq_val_[dq_tail_] = g_req;
            dq_tail_ = (dq_tail_ + 1u) & 255u;
            while (dq_head_ != dq_tail_ && dq_idx_[dq_head_] + win1 <= sidx)
                dq_head_ = (dq_head_ + 1u) & 255u;
            const float g_min = dq_val_[dq_head_];

            /* Dual-stage program-dependent release + C^1 raised-triangle 2-pass boxcar smooth attack */
            if (g_min < lim_rel_mem_) lim_rel_mem_ = g_min;
            else lim_rel_mem_ = rel_slow * lim_rel_mem_ + (1.0f - rel_slow) * g_min;

            if (g_min < lim_rel_g_) {
                lim_rel_g_ = g_min;
            } else {
                const float blend = (1.0f - lim_rel_mem_);
                const float rel_c = rel_fast + (rel_slow - rel_fast) * std::clamp(blend * 1.5f, 0.0f, 1.0f);
                lim_rel_g_ = rel_c * lim_rel_g_ + (1.0f - rel_c) * g_min;
            }

            bs1_ += static_cast<double>(lim_rel_g_ - box1_[bp1_]);
            box1_[bp1_] = lim_rel_g_;
            bp1_ = (bp1_ + 1u == box_half_) ? 0u : (bp1_ + 1u);
            const float g_a = static_cast<float>(std::clamp(bs1_ * inv_bh, 0.0, 1.0));

            bs2_ += static_cast<double>(g_a - box2_[bp2_]);
            box2_[bp2_] = g_a;
            bp2_ = (bp2_ + 1u == box_half_) ? 0u : (bp2_ + 1u);
            const float g_s1 = static_cast<float>(std::clamp(bs2_ * inv_bh, 0.0, 1.0));

            s1_buf_l_[s1_wp_] = xl;
            s1_buf_r_[s1_wp_] = xr;
            const uint32_t rp1 = (s1_wp_ + kMaxStage1Ring - s1_delay_) & (kMaxStage1Ring - 1u);
            const float m_l = s1_buf_l_[rp1] * g_s1;
            const float m_r = s1_buf_r_[rp1] * g_s1;
            s1_wp_ = (s1_wp_ + 1u) & (kMaxStage1Ring - 1u);

            /* Stage 3B: 9-sample fine 4x True-Peak brickwall catcher (eliminates modulation-sideband Gibbs overshoot) */
            const float tp2 = std::max(lim_tp2_l_.process_sample(m_l), lim_tp2_r_.process_sample(m_r));
            const float g2_req = (tp2 > ceil_s2) ? (ceil_s2 / tp2) : 1.0f;
            g2_h2_ = g2_h1_;
            g2_h1_ = g2_h0_;
            g2_h0_ = g2_req;
            const float g_s2 = std::min({ g2_h0_, g2_h1_, g2_h2_ });

            s2_buf_l_[s2_wp_] = m_l;
            s2_buf_r_[s2_wp_] = m_r;
            const uint32_t rp2 = (s2_wp_ + kMaxStage2Ring - s2_delay_) & (kMaxStage2Ring - 1u);
            l[i] = s2_buf_l_[rp2] * g_s2;
            r[i] = s2_buf_r_[rp2] * g_s2;
            s2_wp_ = (s2_wp_ + 1u) & (kMaxStage2Ring - 1u);

            const float tot_g = g_s1 * g_s2;
            if (tot_g < min_total_g) min_total_g = tot_g;
        }
        limiter_gr_db_.store(min_total_g < 0.9999f ? gain_to_db(min_total_g) : 0.0f, std::memory_order_relaxed);
    }
}

} /* namespace daw::dsp */
