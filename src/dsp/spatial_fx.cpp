#include "dsp/spatial_fx.hpp"

#include "core/daw_core.hpp"

#include <algorithm>
#include <cmath>

namespace daw::dsp {

namespace {
constexpr float kTwoPiF = 6.2831853071795864769f;
constexpr float kInvSqrt8 = 0.3535533905932737622f;

uint32_t next_pow2(uint32_t v) {
    uint32_t p = 1u;
    while (p < v) p <<= 1u;
    return p;
}
} /* namespace */

const char *fx_type_name(FxType t) {
    switch (t) {
    case FxType::VocalPlate:   return "Vocal Lush Plate";
    case FxType::ConcertHall:  return "Concert Hall";
    case FxType::AmbienceRoom: return "Ambience Room";
    case FxType::TapDelay:     return "Tap-Tempo Delay";
    default:                   return "Vocal Lush Plate";
    }
}

const char *delay_subdiv_name(DelaySubdiv s) {
    switch (s) {
    case DelaySubdiv::Quarter:      return "1/4";
    case DelaySubdiv::Eighth:       return "1/8";
    case DelaySubdiv::DottedEighth: return "1/8D";
    case DelaySubdiv::Sixteenth:    return "1/16";
    default:                        return "1/8";
    }
}

void SpatialFxParams::reset(uint32_t slot_idx) {
    const uint32_t s = slot_idx % kSpatialFxBuses;
    on = false;
    type = static_cast<uint8_t>(s);
    src_aux = static_cast<uint8_t>(12u + s); /* Aux 13..16 by default */
    if (s == 0u) { /* Vocal Lush Plate */
        predelay_ms = 22.0f; decay_rt60_s = 1.9f; size = 0.78f; diffusion = 0.76f;
        hf_damp = 0.34f; lf_damp = 0.20f; low_cut_hz = 130.0f; high_cut_hz = 11000.0f;
    } else if (s == 1u) { /* Concert Hall */
        predelay_ms = 32.0f; decay_rt60_s = 2.6f; size = 1.05f; diffusion = 0.72f;
        hf_damp = 0.45f; lf_damp = 0.14f; low_cut_hz = 85.0f; high_cut_hz = 9000.0f;
    } else if (s == 2u) { /* Ambience Room */
        predelay_ms = 6.0f; decay_rt60_s = 0.55f; size = 0.45f; diffusion = 0.65f;
        hf_damp = 0.48f; lf_damp = 0.22f; low_cut_hz = 120.0f; high_cut_hz = 8500.0f;
    } else { /* Broadcast Tap-Tempo Delay */
        predelay_ms = 0.0f; decay_rt60_s = 1.4f; size = 0.75f; diffusion = 0.70f;
        hf_damp = 0.42f; lf_damp = 0.18f; low_cut_hz = 160.0f; high_cut_hz = 6500.0f;
    }
    bpm = 120.0f;
    subdiv = static_cast<uint8_t>(DelaySubdiv::DottedEighth);
    ping_pong = true;
    feedback = 0.36f;
    duck_on = true;
    duck_src = 0u;
    duck_thresh_db = -28.0f;
    duck_depth_db = -8.0f;
    duck_release_ms = 220.0f;
    to_stem = 0u;
    to_aux_mask = 0u;
    to_aux_db = -6.0f;
}

void SpatialFxProcessor::prepare(double sample_rate) {
    fs_ = sample_rate > 1000.0 ? sample_rate : 48000.0;
    const double scale = fs_ / 48000.0;

    const uint32_t pre_cap = next_pow2(static_cast<uint32_t>(std::ceil(0.180 * fs_)) + 64u);
    pre_mask_ = pre_cap - 1u;
    pre_buf_.assign(pre_cap, 0.0f);

    static constexpr uint32_t kApRef48[kNumAp] = { 149u, 211u, 307u, 431u };
    for (uint32_t i = 0u; i < kNumAp; ++i) {
        ap_len_[i] = std::max<uint32_t>(16u, static_cast<uint32_t>(std::llround(kApRef48[i] * scale)));
        ap_buf_[i].assign(ap_len_[i], 0.0f);
    }

    static constexpr uint32_t kFdnRef48[kFdnLines] = { 1327u, 1559u, 1823u, 2111u, 2417u, 2749u, 3109u, 3517u };
    static constexpr float kLfoHz[kFdnLines] = { 0.37f, 0.43f, 0.51f, 0.59f, 0.67f, 0.73f, 0.83f, 0.91f };
    for (uint32_t i = 0u; i < kFdnLines; ++i) {
        fdn_base_len_[i] = static_cast<float>(kFdnRef48[i] * scale);
        lfo_inc_[i] = static_cast<float>((2.0 * 3.14159265358979323846 * kLfoHz[i]) / fs_);
    }
    const uint32_t fdn_cap = next_pow2(static_cast<uint32_t>(std::ceil(3517.0 * 1.6 * scale)) + 128u);
    fdn_mask_ = fdn_cap - 1u;
    for (uint32_t i = 0u; i < kFdnLines; ++i) fdn_buf_[i].assign(fdn_cap, 0.0f);

    /* Up to 2.2 s tap delay (supports 40 BPM quarter note = 1.500 s) */
    const uint32_t dly_cap = next_pow2(static_cast<uint32_t>(std::ceil(2.20 * fs_)) + 64u);
    dly_mask_ = dly_cap - 1u;
    dly_l_.assign(dly_cap, 0.0f);
    dly_r_.assign(dly_cap, 0.0f);
    dly_xf_len_ = std::max<uint32_t>(64u, static_cast<uint32_t>(std::llround(0.010 * fs_))); /* 10 ms tap crossfade */

    reset();
}

void SpatialFxProcessor::reset() {
    in_hp_x1_ = 0.0f; in_hp_y1_ = 0.0f;
    in_lp_z_ = 0.0f;
    std::fill(pre_buf_.begin(), pre_buf_.end(), 0.0f);
    pre_wp_ = 0u;
    for (uint32_t i = 0u; i < kNumAp; ++i) {
        std::fill(ap_buf_[i].begin(), ap_buf_[i].end(), 0.0f);
        ap_pos_[i] = 0u;
    }
    for (uint32_t i = 0u; i < kFdnLines; ++i) {
        std::fill(fdn_buf_[i].begin(), fdn_buf_[i].end(), 0.0f);
        fdn_hf_[i].reset();
        fdn_lf_[i].reset();
        fdn_dc_[i].reset();
        lfo_phase_[i] = static_cast<float>(i) * 0.78539816f;
    }
    fdn_wp_ = 0u;
    std::fill(dly_l_.begin(), dly_l_.end(), 0.0f);
    std::fill(dly_r_.begin(), dly_r_.end(), 0.0f);
    dly_wp_ = 0u;
    cur_dly_samps_ = static_cast<uint32_t>(std::llround(0.25 * fs_));
    prev_dly_samps_ = cur_dly_samps_;
    dly_xf_left_ = 0u;
    dly_lp_l_.reset(); dly_lp_r_.reset();
    dly_hp_l_.reset(); dly_hp_r_.reset();
    duck_env_ = 0.0f;
    duck_gain_ = 1.0f;
    tail_gr_db_.store(0.0f, std::memory_order_relaxed);
}

void SpatialFxProcessor::process(const SpatialFxParams &p, const float *in, float *out_l, float *out_r, uint32_t n, float ext_duck_gr_db) {
    if (!p.on.load(std::memory_order_relaxed) || n == 0u) {
        if (n > 0u) {
            std::fill(out_l, out_l + n, 0.0f);
            std::fill(out_r, out_r + n, 0.0f);
        }
        tail_gr_db_.store(0.0f, std::memory_order_relaxed);
        return;
    }

    const uint8_t ftype_u = p.type.load(std::memory_order_relaxed);
    if (ftype_u != last_type_) {
        reset();
        last_type_ = ftype_u;
    }
    const auto ftype = static_cast<FxType>(ftype_u);

    /* Input band-limiting (Low Cut + High Cut) */
    const float lc_hz = std::clamp(p.low_cut_hz.load(std::memory_order_relaxed), 20.0f, 1000.0f);
    const float hc_hz = std::clamp(p.high_cut_hz.load(std::memory_order_relaxed), 1200.0f, 20000.0f);
    const float hp_r = static_cast<float>(std::exp(-2.0 * 3.14159265358979323846 * lc_hz / fs_));
    const float lp_damp = static_cast<float>(std::exp(-2.0 * 3.14159265358979323846 * hc_hz / fs_));
    const float dc_r = static_cast<float>(std::exp(-2.0 * 3.14159265358979323846 * 12.0 / fs_));

    /* Tail Auto-Ducking setup */
    const bool duck_on = p.duck_on.load(std::memory_order_relaxed);
    const uint8_t duck_src = p.duck_src.load(std::memory_order_relaxed);
    const float duck_thr = p.duck_thresh_db.load(std::memory_order_relaxed);
    const float duck_depth = std::clamp(p.duck_depth_db.load(std::memory_order_relaxed), -24.0f, 0.0f);
    const float duck_att_a = static_cast<float>(1.0 - std::exp(-1.0 / std::max(1.0, fs_ * 0.004)));
    const float duck_rel_a = static_cast<float>(1.0 - std::exp(-1.0 / std::max(1.0, fs_ * std::clamp(p.duck_release_ms.load(std::memory_order_relaxed), 25.0f, 1500.0f) * 0.001)));

    if (ftype == FxType::TapDelay) {
        const float bpm = std::clamp(p.bpm.load(std::memory_order_relaxed), 40.0f, 240.0f);
        const auto sub = static_cast<DelaySubdiv>(p.subdiv.load(std::memory_order_relaxed));
        float beats = 0.5f;
        if (sub == DelaySubdiv::Quarter) beats = 1.0f;
        else if (sub == DelaySubdiv::Eighth) beats = 0.5f;
        else if (sub == DelaySubdiv::DottedEighth) beats = 0.75f;
        else if (sub == DelaySubdiv::Sixteenth) beats = 0.25f;

        const double sec = (60.0 / static_cast<double>(bpm)) * static_cast<double>(beats);
        const uint32_t want_samps = std::clamp<uint32_t>(
            static_cast<uint32_t>(std::llround(sec * fs_)), 16u, dly_mask_ - 16u);
        if (want_samps != cur_dly_samps_ && dly_xf_left_ == 0u) {
            prev_dly_samps_ = cur_dly_samps_;
            cur_dly_samps_ = want_samps;
            dly_xf_left_ = dly_xf_len_;
        }
        const float fb = std::clamp(p.feedback.load(std::memory_order_relaxed), 0.0f, 0.89f);
        const bool pp = p.ping_pong.load(std::memory_order_relaxed);
        const float fb_damp = std::clamp(p.hf_damp.load(std::memory_order_relaxed), 0.05f, 0.92f);

        for (uint32_t i = 0u; i < n; ++i) {
            const float x_raw = in[i];
            const float x_hp = x_raw - in_hp_x1_ + hp_r * in_hp_y1_;
            in_hp_x1_ = x_raw; in_hp_y1_ = x_hp;
            in_lp_z_ = (1.0f - lp_damp) * x_hp + lp_damp * in_lp_z_;
            const float x = in_lp_z_;

            const uint32_t rp_cur = (dly_wp_ + dly_mask_ + 1u - cur_dly_samps_) & dly_mask_;
            float yl = dly_l_[rp_cur], yr = dly_r_[rp_cur];
            if (dly_xf_left_ > 0u) {
                const uint32_t rp_old = (dly_wp_ + dly_mask_ + 1u - prev_dly_samps_) & dly_mask_;
                const float w_new = 1.0f - static_cast<float>(dly_xf_left_) / static_cast<float>(dly_xf_len_);
                yl = dly_l_[rp_old] * (1.0f - w_new) + yl * w_new;
                yr = dly_r_[rp_old] * (1.0f - w_new) + yr * w_new;
                --dly_xf_left_;
            }

            const float fbl = dly_hp_l_.tick(dly_lp_l_.tick(yl, fb_damp), hp_r);
            const float fbr = dly_hp_r_.tick(dly_lp_r_.tick(yr, fb_damp), hp_r);
            auto soft_clip = [](float v) {
                return std::clamp(v, -1.5f, 1.5f) - (std::clamp(v, -1.5f, 1.5f) * std::clamp(v, -1.5f, 1.5f) * std::clamp(v, -1.5f, 1.5f)) * 0.148148f;
            };
            if (pp) {
                dly_l_[dly_wp_] = soft_clip(x + fbr * fb);
                dly_r_[dly_wp_] = soft_clip(fbl * fb);
            } else {
                dly_l_[dly_wp_] = soft_clip(x + fbl * fb);
                dly_r_[dly_wp_] = soft_clip(x + fbr * fb);
            }
            dly_wp_ = (dly_wp_ + 1u) & dly_mask_;
            out_l[i] = yl;
            out_r[i] = yr;
        }
    } else {
        /* 8x8 Fast Walsh-Hadamard FDN Reverb: VocalPlate, ConcertHall, AmbienceRoom */
        const float size_mul = std::clamp(p.size.load(std::memory_order_relaxed), 0.25f, 1.45f) *
                               (ftype == FxType::AmbienceRoom ? 0.52f : (ftype == FxType::ConcertHall ? 1.12f : 0.85f));
        const float rt60 = std::clamp(p.decay_rt60_s.load(std::memory_order_relaxed), 0.20f, 8.0f);
        const float diff_g = std::clamp(p.diffusion.load(std::memory_order_relaxed), 0.0f, 0.82f);
        const float hf_d = std::clamp(p.hf_damp.load(std::memory_order_relaxed), 0.02f, 0.94f);
        const float lf_d = std::clamp(p.lf_damp.load(std::memory_order_relaxed), 0.0f, 0.85f);
        const float mod_depth = (ftype == FxType::VocalPlate ? 7.5f : (ftype == FxType::ConcertHall ? 5.0f : 2.0f)) * static_cast<float>(fs_ / 48000.0);
        const uint32_t pre_samps = std::clamp<uint32_t>(
            static_cast<uint32_t>(std::llround(std::clamp(p.predelay_ms.load(std::memory_order_relaxed), 0.0f, 140.0f) * 0.001 * fs_)),
            0u, pre_mask_ - 32u);

        float line_len[kFdnLines], line_g[kFdnLines];
        for (uint32_t k = 0u; k < kFdnLines; ++k) {
            line_len[k] = std::clamp(fdn_base_len_[k] * size_mul, 32.0f, static_cast<float>(fdn_mask_ - 32u));
            line_g[k] = std::pow(10.0f, -3.0f * line_len[k] / (static_cast<float>(fs_) * rt60));
        }

        /* 12-tap stereo Early Reflection offsets (in ms, scaled by fs & size) for ConcertHall / AmbienceRoom */
        static constexpr float kErMs[kErTaps]   = { 4.3f, 7.1f, 11.3f, 14.9f, 19.7f, 23.9f, 29.3f, 34.7f, 41.9f, 47.3f, 53.1f, 59.9f };
        static constexpr float kErGain[kErTaps] = { 0.42f, -0.38f, 0.34f, 0.31f, -0.28f, 0.25f, -0.22f, 0.19f, 0.17f, -0.15f, 0.13f, -0.11f };
        const bool use_er = (ftype == FxType::ConcertHall || ftype == FxType::AmbienceRoom);
        const float er_mix = (ftype == FxType::AmbienceRoom) ? 0.55f : (use_er ? 0.32f : 0.0f);
        const float tail_mix = (ftype == FxType::AmbienceRoom) ? 0.65f : 0.90f;
        uint32_t er_samps[kErTaps]{};
        if (use_er) {
            const float er_scale = (ftype == FxType::AmbienceRoom ? 0.38f : 0.92f) * std::clamp(size_mul, 0.35f, 1.4f);
            for (uint32_t e = 0u; e < kErTaps; ++e) {
                er_samps[e] = std::clamp<uint32_t>(
                    pre_samps + static_cast<uint32_t>(std::llround(kErMs[e] * er_scale * 0.001 * fs_)),
                    1u, pre_mask_ - 4u);
            }
        }

        static constexpr float kApSign[kNumAp] = { 1.0f, -1.0f, 1.0f, -1.0f };
        const float lf_cut_c = static_cast<float>(1.0 - std::exp(-2.0 * 3.14159265358979323846 * 220.0 / fs_));

        for (uint32_t i = 0u; i < n; ++i) {
            const float x_raw = in[i];
            const float x_hp = x_raw - in_hp_x1_ + hp_r * in_hp_y1_;
            in_hp_x1_ = x_raw; in_hp_y1_ = x_hp;
            in_lp_z_ = (1.0f - lp_damp) * x_hp + lp_damp * in_lp_z_;
            const float x_filt = in_lp_z_;

            pre_buf_[pre_wp_] = x_filt;
            const float x_pre = pre_buf_[(pre_wp_ + pre_mask_ + 1u - pre_samps) & pre_mask_];

            float er_l = 0.0f, er_r = 0.0f;
            if (use_er) {
                for (uint32_t e = 0u; e < kErTaps; e += 2u) {
                    er_l += kErGain[e]      * pre_buf_[(pre_wp_ + pre_mask_ + 1u - er_samps[e]) & pre_mask_];
                    er_r += kErGain[e + 1u] * pre_buf_[(pre_wp_ + pre_mask_ + 1u - er_samps[e + 1u]) & pre_mask_];
                }
            }
            pre_wp_ = (pre_wp_ + 1u) & pre_mask_;

            /* 4-stage input Schroeder all-pass diffusion */
            float d = x_pre;
            for (uint32_t a = 0u; a < kNumAp; ++a) {
                float *ab = ap_buf_[a].data();
                const uint32_t pos = ap_pos_[a];
                const float g = diff_g * kApSign[a];
                const float z = ab[pos];
                const float v = d - g * z;
                ab[pos] = v;
                d = z + g * v;
                ap_pos_[a] = (pos + 1u == ap_len_[a]) ? 0u : (pos + 1u);
            }

            /* Read 8 modulated FDN delay lines (fractional linear interpolation) */
            float u[kFdnLines];
            for (uint32_t k = 0u; k < kFdnLines; ++k) {
                float ph = lfo_phase_[k] + lfo_inc_[k];
                if (ph >= kTwoPiF) ph -= kTwoPiF;
                lfo_phase_[k] = ph;
                const float d_samp = std::clamp(line_len[k] + mod_depth * std::sin(ph), 8.0f, static_cast<float>(fdn_mask_ - 8u));
                const uint32_t d_int = static_cast<uint32_t>(d_samp);
                const float frac = d_samp - static_cast<float>(d_int);
                const float *fb = fdn_buf_[k].data();
                const uint32_t i0 = (fdn_wp_ + fdn_mask_ + 1u - d_int) & fdn_mask_;
                const uint32_t i1 = (i0 + fdn_mask_) & fdn_mask_;
                u[k] = fb[i0] + frac * (fb[i1] - fb[i0]);
            }

            /* Orthogonal 8x8 Fast Walsh-Hadamard mixing matrix (1 / sqrt(8) unitary) */
            const float a0 = u[0] + u[1], a1 = u[0] - u[1];
            const float a2 = u[2] + u[3], a3 = u[2] - u[3];
            const float a4 = u[4] + u[5], a5 = u[4] - u[5];
            const float a6 = u[6] + u[7], a7 = u[6] - u[7];

            const float b0 = a0 + a2, b2 = a0 - a2;
            const float b1 = a1 + a3, b3 = a1 - a3;
            const float b4 = a4 + a6, b6 = a4 - a6;
            const float b5 = a5 + a7, b7 = a5 - a7;

            const float c[8] = {
                (b0 + b4) * kInvSqrt8, (b1 + b5) * kInvSqrt8, (b2 + b6) * kInvSqrt8, (b3 + b7) * kInvSqrt8,
                (b0 - b4) * kInvSqrt8, (b1 - b5) * kInvSqrt8, (b2 - b6) * kInvSqrt8, (b3 - b7) * kInvSqrt8
            };

            /* Write damped + RT60-scaled + DC-blocked feedback back into FDN delay lines */
            const float in_inj = d * 0.35f;
            for (uint32_t k = 0u; k < kFdnLines; ++k) {
                const float sign_inj = ((k & 1u) == 0u) ? in_inj : -in_inj;
                float v = c[k] * line_g[k];
                v = fdn_hf_[k].tick(v, hf_d);
                /* LF damping: subtract fraction of <220 Hz low-shelf component so bass decays cleanly */
                const float low_part = fdn_lf_[k].tick(v, 1.0f - lf_cut_c);
                v -= lf_d * 0.45f * low_part;
                v = fdn_dc_[k].tick(v + sign_inj, dc_r);
                fdn_buf_[k][fdn_wp_] = v;
            }
            fdn_wp_ = (fdn_wp_ + 1u) & fdn_mask_;

            const float wet_l = (u[0] - u[2] + u[4] - u[6]) * 0.50f;
            const float wet_r = (u[1] - u[3] + u[5] - u[7]) * 0.50f;
            out_l[i] = er_l * er_mix + wet_l * tail_mix;
            out_r[i] = er_r * er_mix + wet_r * tail_mix;
        }
    }

    /* Apply built-in FX Tail Auto-Ducking */
    float worst_duck_db = 0.0f;
    if (duck_on && duck_depth < -0.05f) {
        if (duck_src >= 1u && duck_src <= 4u) {
            /* Driven by external console DUCK 1..4 bus attenuation scaled to FX duck_depth */
            const float target_db = std::clamp(ext_duck_gr_db, duck_depth, 0.0f);
            const float target_g = db_to_gain(target_db);
            for (uint32_t i = 0u; i < n; ++i) {
                const float a = target_g < duck_gain_ ? duck_att_a : duck_rel_a;
                duck_gain_ += a * (target_g - duck_gain_);
                out_l[i] *= duck_gain_;
                out_r[i] *= duck_gain_;
            }
            worst_duck_db = duck_gain_ < 0.9995f ? gain_to_db(duck_gain_) : 0.0f;
        } else {
            /* Driven by Self Dry Input envelope */
            for (uint32_t i = 0u; i < n; ++i) {
                const float av = std::fabs(in[i]);
                const float a_env = av > duck_env_ ? duck_att_a : duck_rel_a;
                duck_env_ += a_env * (av - duck_env_);
                const float env_db = gain_to_db(std::max(duck_env_, 1e-7f));
                float gr_db = 0.0f;
                if (env_db > duck_thr) {
                    const float over = std::min(1.0f, (env_db - duck_thr) / 14.0f);
                    gr_db = duck_depth * over;
                }
                const float target_g = (gr_db < -1e-4f) ? db_to_gain(gr_db) : 1.0f;
                const float a_g = target_g < duck_gain_ ? duck_att_a : duck_rel_a;
                duck_gain_ += a_g * (target_g - duck_gain_);
                out_l[i] *= duck_gain_;
                out_r[i] *= duck_gain_;
                if (gr_db < worst_duck_db) worst_duck_db = gr_db;
            }
        }
    } else {
        duck_gain_ = 1.0f;
    }
    tail_gr_db_.store(worst_duck_db, std::memory_order_relaxed);
}

} /* namespace daw::dsp */
