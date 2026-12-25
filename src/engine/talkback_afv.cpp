/*
 * BroadcastDAW v4.6.0 — 4-Group Talkback Matrix & Native AFV (Audio Follows Video) Implementation
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 */
#include "engine/talkback_afv.hpp"

#include <algorithm>
#include <cmath>

namespace daw::monitor {

namespace {
constexpr float kPi = 3.14159265358979323846f;
} /* namespace */

/* ===================== 1. TalkbackMatrix ===================== */

TalkbackMatrix::TalkbackMatrix() {
    prepare(48000u, 512u);
}

void TalkbackMatrix::prepare(uint32_t sample_rate, uint32_t max_block_frames) {
    sr_ = (sample_rate >= 8000u) ? sample_rate : 48000u;
    max_block_ = (max_block_frames >= 16u) ? max_block_frames : 512u;
    ramp_step_ = 1.0f / std::max(1.0f, static_cast<float>(sr_) * 0.005f);

    /* 100 Hz 2nd-order Butterworth HPF */
    const double fc = 100.0;
    const double w0 = 2.0 * static_cast<double>(kPi) * fc / static_cast<double>(sr_);
    const double c = std::cos(w0);
    const double s = std::sin(w0);
    const double alpha = s / std::sqrt(2.0);
    const double a0 = 1.0 + alpha;
    b0_ = static_cast<float>(((1.0 + c) * 0.5) / a0);
    b1_ = static_cast<float>((-(1.0 + c)) / a0);
    b2_ = static_cast<float>(((1.0 + c) * 0.5) / a0);
    a1_ = static_cast<float>((-2.0 * c) / a0);
    a2_ = static_cast<float>((1.0 - alpha) / a0);

    mic_proc_.assign(max_block_, 0.0f);
    reset();
}

void TalkbackMatrix::reset() noexcept {
    z1_ = 0.0f;
    z2_ = 0.0f;
    lvl_env_ = 0.0f;
    extend_rem_samples_ = 0u;
    ext_aux_mask_ = 0u;
    ext_mm_mask_ = 0u;
    ext_studio_ = false;
    ext_matrix_mask_ = 0u;
    ext_chrono_stage_ = false;
    aux_env_.fill(0.0f);
    mm_env_.fill(0.0f);
    mat_env_.fill(0.0f);
    stu_env_ = 0.0f;
    stage_env_ = 0.0f;
    pgm_env_ = 0.0f;
    for (uint32_t g = 0u; g < kTalkbackGroups; ++g) {
        grp_active_[g].store(false, std::memory_order_relaxed);
        grp_prev_btn_[g] = false;
    }
    td_active_.store(false, std::memory_order_relaxed);
    any_active_.store(false, std::memory_order_relaxed);
    cr_auto_dim_req_.store(false, std::memory_order_relaxed);
    pgm_blocked_.store(false, std::memory_order_relaxed);
    extend_holding_.store(false, std::memory_order_relaxed);
}

void TalkbackMatrix::set_group_config(uint32_t grp, const TalkbackGroupConfig &cfg) noexcept {
    if (grp < kTalkbackGroups) grp_cfg_[grp] = cfg;
}

TalkbackGroupConfig TalkbackMatrix::group_config(uint32_t grp) const noexcept {
    return (grp < kTalkbackGroups) ? grp_cfg_[grp] : TalkbackGroupConfig{};
}

void TalkbackMatrix::set_group_pressed(uint32_t grp, bool pressed) noexcept {
    if (grp >= kTalkbackGroups) return;
    if (grp_cfg_[grp].button_mode == TalkbackButtonMode::Momentary) {
        grp_active_[grp].store(pressed, std::memory_order_release);
    } else {
        /* Latch mode: toggle on rising edge */
        if (pressed && !grp_prev_btn_[grp]) {
            const bool cur = grp_active_[grp].load(std::memory_order_acquire);
            grp_active_[grp].store(!cur, std::memory_order_release);
        }
    }
    grp_prev_btn_[grp] = pressed;
}

bool TalkbackMatrix::group_active(uint32_t grp) const noexcept {
    return (grp < kTalkbackGroups) ? grp_active_[grp].load(std::memory_order_acquire) : false;
}

void TalkbackMatrix::set_talk_direct(bool active, uint16_t aux_mask, uint16_t mm_mask) noexcept {
    td_aux_mask_.store(aux_mask, std::memory_order_relaxed);
    td_mm_mask_.store(mm_mask, std::memory_order_relaxed);
    td_active_.store(active, std::memory_order_release);
}

void TalkbackMatrix::set_ducking_db(float db) noexcept {
    ducking_db_.store(std::clamp(db, -60.0f, 0.0f), std::memory_order_relaxed);
}

void TalkbackMatrix::set_extend_hold_sec(float sec) noexcept {
    extend_hold_sec_.store(std::clamp(sec, 0.0f, 5.0f), std::memory_order_relaxed);
}

void TalkbackMatrix::set_mic_gain_db(float db) noexcept {
    mic_gain_db_.store(std::clamp(db, -24.0f, 36.0f), std::memory_order_relaxed);
}

float TalkbackMatrix::db_to_lin(float db) noexcept {
    if (db <= -119.5f) return 0.0f;
    return std::pow(10.0f, db * 0.05f);
}

void TalkbackMatrix::process_mic_chain_rt(const float *in, float *dst, uint32_t n) noexcept {
    const float pre_gain = db_to_lin(mic_gain_db_.load(std::memory_order_relaxed));
    const float att_c = 1.0f - std::exp(-1.0f / (static_cast<float>(sr_) * 0.002f)); /* 2 ms attack */
    const float rel_c = 1.0f - std::exp(-1.0f / (static_cast<float>(sr_) * 0.080f)); /* 80 ms release */
    constexpr float kLimitThresh = 0.70794578f; /* -3 dBFS voice limiter */

    for (uint32_t i = 0u; i < n; ++i) {
        const float x = (in != nullptr) ? (in[i] * pre_gain) : 0.0f;
        /* Direct Form II transposed 100 Hz HPF */
        const float y = b0_ * x + z1_;
        z1_ = b1_ * x - a1_ * y + z2_;
        z2_ = b2_ * x - a2_ * y;

        /* Fast voice leveler / brickwall limiter */
        const float a = std::fabs(y);
        lvl_env_ += (a > lvl_env_ ? att_c : rel_c) * (a - lvl_env_);
        float g = 1.0f;
        if (lvl_env_ > kLimitThresh) {
            g = kLimitThresh / lvl_env_;
        }
        dst[i] = std::clamp(y * g, -0.95f, 0.95f);
    }
}

void TalkbackMatrix::process_rt(const float *tb_mic_in, TalkbackOutputs &out, uint32_t frames) noexcept {
    const uint32_t n = std::min(frames, max_block_);
    process_mic_chain_rt(tb_mic_in, mic_proc_.data(), n);

    const bool on_air = on_air_.load(std::memory_order_acquire);
    uint16_t aux_m = 0u;
    uint16_t mm_m = 0u;
    uint8_t  mat_m = 0u;
    bool to_studio = false;
    bool to_stage = false;
    bool to_pgm = false;
    bool pgm_blocked = false;
    bool live_active = false;

    for (uint32_t g = 0u; g < kTalkbackGroups; ++g) {
        if (!grp_active_[g].load(std::memory_order_acquire)) continue;
        live_active = true;
        const auto &c = grp_cfg_[g];
        aux_m |= c.aux_mask;
        mm_m  |= c.mm_mask;
        mat_m |= c.matrix_mask;
        if (c.to_studio) to_studio = true;
        if (c.to_chrono_stage) to_stage = true;
        if (c.to_main1_pgm) {
            if (on_air) pgm_blocked = true;
            else to_pgm = true;
        }
    }

    if (td_active_.load(std::memory_order_acquire)) {
        live_active = true;
        aux_m |= td_aux_mask_.load(std::memory_order_relaxed);
        mm_m  |= td_mm_mask_.load(std::memory_order_relaxed);
    }

    /* Extend on Talkback: keep ducking & cue path alive for hold duration after PTT release */
    const float hold_sec = extend_hold_sec_.load(std::memory_order_relaxed);
    bool holding = false;
    if (live_active) {
        ext_aux_mask_     = aux_m;
        ext_mm_mask_      = mm_m;
        ext_studio_       = to_studio;
        ext_matrix_mask_  = mat_m;
        ext_chrono_stage_ = to_stage;
        extend_rem_samples_ = (hold_sec > 0.0f) ? static_cast<uint32_t>(hold_sec * static_cast<float>(sr_)) : 0u;
    } else if (extend_rem_samples_ > 0u) {
        holding = true;
        aux_m |= ext_aux_mask_;
        mm_m  |= ext_mm_mask_;
        to_studio = to_studio || ext_studio_;
        mat_m |= ext_matrix_mask_;
        to_stage = to_stage || ext_chrono_stage_;
        extend_rem_samples_ = (extend_rem_samples_ > n) ? (extend_rem_samples_ - n) : 0u;
    }

    const bool any = live_active || holding;
    any_active_.store(any, std::memory_order_relaxed);
    extend_holding_.store(holding, std::memory_order_relaxed);
    pgm_blocked_.store(pgm_blocked, std::memory_order_relaxed);
    cr_auto_dim_req_.store(any && cr_auto_dim_en_.load(std::memory_order_acquire), std::memory_order_relaxed);

    const float duck_lin = db_to_lin(ducking_db_.load(std::memory_order_relaxed));
    const float tb_voice_scale = live_active ? 1.0f : 0.0f;

    auto step_env = [this](float cur, float tgt) noexcept {
        if (cur < tgt) return std::min(tgt, cur + ramp_step_);
        if (cur > tgt) return std::max(tgt, cur - ramp_step_);
        return cur;
    };

    /* Inject & duck Aux 1..16 */
    for (uint32_t a = 0u; a < kTbAuxCount; ++a) {
        const float tgt = ((aux_m & (1u << a)) != 0u) ? 1.0f : 0.0f;
        float e = aux_env_[a];
        if (e > 0.0f || tgt > 0.0f) {
            float *buf = out.aux_bus[a];
            for (uint32_t i = 0u; i < n; ++i) {
                e = step_env(e, tgt);
                if (buf != nullptr) {
                    const float duck = 1.0f - e * (1.0f - duck_lin);
                    buf[i] = buf[i] * duck + mic_proc_[i] * e * tb_voice_scale;
                }
            }
            aux_env_[a] = e;
        }
    }

    /* Inject & duck Mix-Minus 1..16 */
    for (uint32_t m = 0u; m < kTbMmCount; ++m) {
        const float tgt = ((mm_m & (1u << m)) != 0u) ? 1.0f : 0.0f;
        float e = mm_env_[m];
        if (e > 0.0f || tgt > 0.0f) {
            float *bl = out.mm_l[m];
            float *br = out.mm_r[m];
            for (uint32_t i = 0u; i < n; ++i) {
                e = step_env(e, tgt);
                const float duck = 1.0f - e * (1.0f - duck_lin);
                const float v = mic_proc_[i] * e * tb_voice_scale;
                if (bl != nullptr) bl[i] = bl[i] * duck + v;
                if (br != nullptr) br[i] = br[i] * duck + v;
            }
            mm_env_[m] = e;
        }
    }

    /* Inject & duck Matrix 1..8 */
    for (uint32_t mx = 0u; mx < kTbMatrixCount; ++mx) {
        const float tgt = ((mat_m & (1u << mx)) != 0u) ? 1.0f : 0.0f;
        float e = mat_env_[mx];
        if (e > 0.0f || tgt > 0.0f) {
            float *bl = out.matrix_l[mx];
            float *br = out.matrix_r[mx];
            for (uint32_t i = 0u; i < n; ++i) {
                e = step_env(e, tgt);
                const float duck = 1.0f - e * (1.0f - duck_lin);
                const float v = mic_proc_[i] * e * tb_voice_scale;
                if (bl != nullptr) bl[i] = bl[i] * duck + v;
                if (br != nullptr) br[i] = br[i] * duck + v;
            }
            mat_env_[mx] = e;
        }
    }

    /* Studio Monitor */
    {
        const float tgt = to_studio ? 1.0f : 0.0f;
        if (stu_env_ > 0.0f || tgt > 0.0f) {
            for (uint32_t i = 0u; i < n; ++i) {
                stu_env_ = step_env(stu_env_, tgt);
                const float duck = 1.0f - stu_env_ * (1.0f - duck_lin);
                const float v = mic_proc_[i] * stu_env_ * tb_voice_scale;
                if (out.studio_l != nullptr) out.studio_l[i] = out.studio_l[i] * duck + v;
                if (out.studio_r != nullptr) out.studio_r[i] = out.studio_r[i] * duck + v;
            }
        }
    }

    /* ChronoOS Stagebox Tie-Line Talkback (Ch 255-256) */
    {
        const float tgt = to_stage ? 1.0f : 0.0f;
        if (stage_env_ > 0.0f || tgt > 0.0f) {
            for (uint32_t i = 0u; i < n; ++i) {
                stage_env_ = step_env(stage_env_, tgt);
                const float v = mic_proc_[i] * stage_env_ * tb_voice_scale;
                if (out.chrono_stage_l != nullptr) out.chrono_stage_l[i] += v;
                if (out.chrono_stage_r != nullptr) out.chrono_stage_r[i] += v;
            }
        }
    }

    /* Main 1 (PGM): STRICTLY BLOCKED while ON AIR! */
    if (!on_air) {
        const float tgt = to_pgm ? 1.0f : 0.0f;
        if (pgm_env_ > 0.0f || tgt > 0.0f) {
            for (uint32_t i = 0u; i < n; ++i) {
                pgm_env_ = step_env(pgm_env_, tgt);
                const float v = mic_proc_[i] * pgm_env_ * tb_voice_scale;
                if (out.main1_pgm_l != nullptr) out.main1_pgm_l[i] += v;
                if (out.main1_pgm_r != nullptr) out.main1_pgm_r[i] += v;
            }
        }
    } else {
        pgm_env_ = 0.0f;
    }
}

/* ===================== 2. AfvEngine ===================== */

AfvEngine::AfvEngine() {
    ch_gain_cur_.fill(1.0f);
    ch_hold_rem_.fill(0u);
    for (auto &h : ch_pvw_hint_) h.store(false, std::memory_order_relaxed);
}

void AfvEngine::prepare(uint32_t sample_rate) noexcept {
    sr_ = (sample_rate >= 8000u) ? sample_rate : 48000u;
    reset();
}

void AfvEngine::reset() noexcept {
    ch_gain_cur_.fill(1.0f);
    ch_hold_rem_.fill(0u);
    fallback_open_.store(false, std::memory_order_relaxed);
    last_pgm_mask_.store(0u, std::memory_order_relaxed);
    last_pvw_mask_.store(0u, std::memory_order_relaxed);
    for (auto &h : ch_pvw_hint_) h.store(false, std::memory_order_relaxed);
}

void AfvEngine::set_channel_config(uint32_t ch, const AfvChannelConfig &cfg) noexcept {
    if (ch >= kAfvMaxChannels) return;
    AfvChannelConfig c = cfg;
    c.attack_ms    = std::clamp(c.attack_ms, 5.0f, 2000.0f);
    c.hold_ms      = std::clamp(c.hold_ms, 0.0f, 5000.0f);
    c.release_ms   = std::clamp(c.release_ms, 10.0f, 3000.0f);
    c.off_atten_db = std::clamp(c.off_atten_db, -120.0f, 0.0f);
    c.pvw_prewarm_db = std::clamp(c.pvw_prewarm_db, -60.0f, 0.0f);
    cfg_[ch] = c;
}

AfvChannelConfig AfvEngine::channel_config(uint32_t ch) const noexcept {
    return (ch < kAfvMaxChannels) ? cfg_[ch] : AfvChannelConfig{};
}

float AfvEngine::db_to_lin(float db) noexcept {
    if (db <= -119.5f) return 0.0f;
    return std::pow(10.0f, db * 0.05f);
}

void AfvEngine::process_block_rt(const av::ChronoAvShmBlock *shm, int64_t now_ns,
                                 uint32_t frames, uint32_t num_ch,
                                 float *const *audio_ch,
                                 float *gain_out) noexcept {
    const uint32_t ch_cnt = std::min(num_ch, kAfvMaxChannels);
    const bool enabled = master_enable_.load(std::memory_order_acquire);

    uint64_t pgm_mask = 0u;
    uint64_t pvw_mask = 0u;
    int64_t  hb_ns = 0;
    uint32_t scene_id = 0u;
    bool tally_valid = false;

    if (enabled && shm != nullptr) {
        tally_valid = av::chrono_av_read_afv_tally(shm, pgm_mask, pvw_mask, scene_id, hb_ns);
        if (tally_valid && hb_ns > 0 && now_ns > hb_ns && (now_ns - hb_ns) > kAfvTimeoutNs) {
            tally_valid = false; /* > 2.0 s timeout -> Fallback Open */
        }
    }

    const bool fallback = enabled && !tally_valid;
    fallback_open_.store(fallback, std::memory_order_relaxed);
    last_pgm_mask_.store(pgm_mask, std::memory_order_relaxed);
    last_pvw_mask_.store(pvw_mask, std::memory_order_relaxed);

    for (uint32_t c = 0u; c < ch_cnt; ++c) {
        const AfvChannelConfig &cfg = cfg_[c];
        float target = 1.0f;
        bool pvw_hint = false;

        if (!enabled || !cfg.enabled || cfg.camera_mask == 0u || fallback) {
            target = 1.0f;
            ch_hold_rem_[c] = 0u;
        } else {
            const bool on_pgm = (pgm_mask & cfg.camera_mask) != 0u;
            const bool on_pvw = (pvw_mask & cfg.camera_mask) != 0u;

            if (on_pgm) {
                target = 1.0f;
                ch_hold_rem_[c] = static_cast<uint32_t>((cfg.hold_ms * 0.001f) * static_cast<float>(sr_));
            } else if (ch_hold_rem_[c] > 0u) {
                target = 1.0f;
                ch_hold_rem_[c] = (ch_hold_rem_[c] > frames) ? (ch_hold_rem_[c] - frames) : 0u;
            } else if (on_pvw && cfg.pvw_prewarm) {
                target = std::max(db_to_lin(cfg.off_atten_db), db_to_lin(cfg.pvw_prewarm_db));
                pvw_hint = true;
            } else {
                target = db_to_lin(cfg.off_atten_db);
            }
        }

        ch_pvw_hint_[c].store(pvw_hint, std::memory_order_relaxed);

        const float att_step = 1.0f / std::max(1.0f, (cfg.attack_ms * 0.001f) * static_cast<float>(sr_));
        const float rel_step = 1.0f / std::max(1.0f, (cfg.release_ms * 0.001f) * static_cast<float>(sr_));
        float g = ch_gain_cur_[c];
        float *buf = (audio_ch != nullptr) ? audio_ch[c] : nullptr;

        for (uint32_t i = 0u; i < frames; ++i) {
            if (g < target) g = std::min(target, g + att_step);
            else if (g > target) g = std::max(target, g - rel_step);
            if (buf != nullptr) buf[i] *= g;
        }
        ch_gain_cur_[c] = g;
        if (gain_out != nullptr) gain_out[c] = g;
    }
}

} /* namespace daw::monitor */
