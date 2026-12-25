/*
 * BroadcastDAW v4.6.0 — 6-Mode Broadcast Solo, Control Room & Studio Monitor Implementation
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 */
#include "engine/solo_monitor.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace daw::monitor {

namespace {
constexpr float kPi = 3.14159265358979323846f;
constexpr float kHybridThresholdDb = -45.0f;
constexpr float kBackstopReleaseDb = -70.0f;
constexpr float kStudioMicOpenDb   = -60.0f;
} /* namespace */

SoloMonitorEngine::SoloMonitorEngine() {
    ch_sip_env_.fill(1.0f);
    prepare(48000u, 512u);
}

void SoloMonitorEngine::prepare(uint32_t sample_rate, uint32_t max_block_frames) {
    sr_ = (sample_rate >= 8000u) ? sample_rate : 48000u;
    max_block_ = (max_block_frames >= 16u) ? max_block_frames : 512u;
    const float ramp_samples = std::max(1.0f, static_cast<float>(sr_) * 0.005f); /* 5 ms */
    ramp_step_ = 1.0f / ramp_samples;

    solo_l_.assign(max_block_, 0.0f);
    solo_r_.assign(max_block_, 0.0f);
    for (uint32_t i = 0u; i < kMaxSpeakers; ++i) {
        cr_src_conv_[i].assign(max_block_, 0.0f);
        cr_out_[i].assign(max_block_, 0.0f);
    }
    stu_l_.assign(max_block_, 0.0f);
    stu_r_.assign(max_block_, 0.0f);

    binaural_.prepare(sr_);
    reset();
}

void SoloMonitorEngine::reset() noexcept {
    ch_pfl_env_.fill(0.0f);
    ch_afl_env_.fill(0.0f);
    ch_sip_env_.fill(1.0f);
    cr_gain_cur_ = 1.0f;
    cr_solo_mix_ = 0.0f;
    stu_gain_cur_ = 1.0f;
    any_solo_.store(false, std::memory_order_relaxed);
    studio_cut_active_.store(false, std::memory_order_relaxed);
    binaural_.reset();
}

SoloMode SoloMonitorEngine::effective_solo_mode() const noexcept {
    const SoloMode m = solo_mode();
    if (m == SoloMode::SIP && is_on_air()) {
        return SoloMode::AFL; /* Hard ON AIR guard: never mute Main PGM */
    }
    return m;
}

void SoloMonitorEngine::set_solo_contrast_db(float db) noexcept {
    solo_contrast_db_.store(std::clamp(db, -100.0f, 0.0f), std::memory_order_relaxed);
}

void SoloMonitorEngine::set_channel_pfl(uint32_t ch, bool on) noexcept {
    if (ch < kMaxSoloChannels) ch_state_[ch].pfl.store(on, std::memory_order_release);
}

void SoloMonitorEngine::set_channel_afl(uint32_t ch, bool on) noexcept {
    if (ch < kMaxSoloChannels) ch_state_[ch].afl.store(on, std::memory_order_release);
}

bool SoloMonitorEngine::channel_pfl(uint32_t ch) const noexcept {
    return (ch < kMaxSoloChannels) ? ch_state_[ch].pfl.load(std::memory_order_acquire) : false;
}

bool SoloMonitorEngine::channel_afl(uint32_t ch) const noexcept {
    return (ch < kMaxSoloChannels) ? ch_state_[ch].afl.load(std::memory_order_acquire) : false;
}

bool SoloMonitorEngine::channel_backstop_active(uint32_t ch) const noexcept {
    return (ch < kMaxSoloChannels) ? ch_state_[ch].backstop_active.load(std::memory_order_acquire) : false;
}

void SoloMonitorEngine::clear_all_solo() noexcept {
    for (auto &s : ch_state_) {
        s.pfl.store(false, std::memory_order_release);
        s.afl.store(false, std::memory_order_release);
        s.backstop_active.store(false, std::memory_order_release);
    }
}

void SoloMonitorEngine::set_cr_config(const ControlRoomConfig &cfg) noexcept {
    const uint32_t next = 1u - cr_idx_.load(std::memory_order_acquire);
    cr_slots_[next] = cfg;
    cr_slots_[next].dim_db = std::clamp(cfg.dim_db, 0.0f, 50.0f);
    cr_slots_[next].level_db = std::clamp(cfg.level_db, -120.0f, 12.0f);
    cr_idx_.store(next, std::memory_order_release);
}

void SoloMonitorEngine::set_studio_config(const StudioMonitorConfig &cfg) noexcept {
    const uint32_t next = 1u - stu_idx_.load(std::memory_order_acquire);
    stu_slots_[next] = cfg;
    stu_slots_[next].dim_db = std::clamp(cfg.dim_db, 0.0f, 50.0f);
    stu_slots_[next].level_db = std::clamp(cfg.level_db, -120.0f, 12.0f);
    stu_idx_.store(next, std::memory_order_release);
}

float SoloMonitorEngine::db_to_lin(float db) noexcept {
    if (db <= -119.5f) return 0.0f;
    return std::pow(10.0f, db * 0.05f);
}

float SoloMonitorEngine::cosine_step(float cur, float target, float step) noexcept {
    if (cur < target) return std::min(target, cur + step);
    if (cur > target) return std::max(target, cur - step);
    return cur;
}

void SoloMonitorEngine::process_rt(const ChannelSoloInput *channels, uint32_t num_ch,
                                   dsp::BusFormat cr_src_fmt, const float *const *cr_src_ch,
                                   const float *studio_src_l, const float *studio_src_r,
                                   uint32_t frames,
                                   float *sip_keep_mask_out) noexcept {
    const uint32_t n = std::min(frames, max_block_);
    const uint32_t ch_cnt = (channels != nullptr) ? std::min(num_ch, kMaxSoloChannels) : 0u;

    std::memset(solo_l_.data(), 0, n * sizeof(float));
    std::memset(solo_r_.data(), 0, n * sizeof(float));

    const SoloMode eff_mode = effective_solo_mode();
    bool any_solo = false;
    bool any_sip_solo = false;
    bool studio_mic_open = false;

    /* Pass 1: evaluate per-channel solo & studio-mic state */
    std::array<bool, kMaxSoloChannels> want_pfl{};
    std::array<bool, kMaxSoloChannels> want_afl{};
    std::array<bool, kMaxSoloChannels> is_sip_soloed{};

    for (uint32_t c = 0u; c < ch_cnt; ++c) {
        const ChannelSoloInput &in = channels[c];
        if (in.in_studio_mic && !in.muted && in.fader_db > kStudioMicOpenDb) {
            studio_mic_open = true;
        }

        const bool btn_pfl = ch_state_[c].pfl.load(std::memory_order_acquire);
        const bool btn_afl = ch_state_[c].afl.load(std::memory_order_acquire);
        const bool btn_any = btn_pfl || btn_afl;

        /* Backstop PFL state machine: engages at bottom detent, releases once fader > -70 dB */
        bool bs = ch_state_[c].backstop_active.load(std::memory_order_acquire);
        if (eff_mode == SoloMode::BackstopPFL) {
            if (in.backstop_detent) {
                bs = true;
            } else if (bs && in.fader_db > kBackstopReleaseDb) {
                bs = false;
            }
            ch_state_[c].backstop_active.store(bs, std::memory_order_release);
        } else if (bs) {
            bs = false;
            ch_state_[c].backstop_active.store(false, std::memory_order_release);
        }

        switch (eff_mode) {
        case SoloMode::PFL:
            want_pfl[c] = btn_any;
            break;
        case SoloMode::AFL:
            want_afl[c] = btn_any;
            break;
        case SoloMode::AflPfl:
            want_pfl[c] = btn_pfl;
            want_afl[c] = btn_afl;
            break;
        case SoloMode::SIP:
            is_sip_soloed[c] = btn_any;
            if (btn_any) any_sip_solo = true;
            break;
        case SoloMode::HybridPFL:
            if (btn_any) {
                if (!in.muted && in.fader_db > kHybridThresholdDb) {
                    want_afl[c] = true;
                } else {
                    want_pfl[c] = true;
                }
            }
            break;
        case SoloMode::BackstopPFL:
            want_pfl[c] = bs || btn_pfl;
            want_afl[c] = btn_afl;
            break;
        }

        if (want_pfl[c] || want_afl[c]) any_solo = true;
    }

    any_solo_.store(any_solo || any_sip_solo, std::memory_order_relaxed);
    studio_cut_active_.store(studio_mic_open, std::memory_order_relaxed);

    /* Pass 2: sum Dedicated Solo Bus (0 ms A/V delay) & compute SIP keep-mask with 5 ms cosine ramps */
    for (uint32_t c = 0u; c < ch_cnt; ++c) {
        const ChannelSoloInput &in = channels[c];
        const float tgt_pfl = want_pfl[c] ? 1.0f : 0.0f;
        const float tgt_afl = want_afl[c] ? 1.0f : 0.0f;
        const float tgt_sip = (!any_sip_solo || is_sip_soloed[c] || in.solo_safe) ? 1.0f : 0.0f;

        float ep = ch_pfl_env_[c];
        float ea = ch_afl_env_[c];
        float es = ch_sip_env_[c];

        if (ep > 0.0f || tgt_pfl > 0.0f) {
            for (uint32_t i = 0u; i < n; ++i) {
                ep = cosine_step(ep, tgt_pfl, ramp_step_);
                const float g = 0.5f - 0.5f * std::cos(kPi * ep);
                const float s = (in.pre_fader != nullptr) ? in.pre_fader[i] : 0.0f;
                solo_l_[i] += s * g;
                solo_r_[i] += s * g;
            }
            ch_pfl_env_[c] = ep;
        }

        if (ea > 0.0f || tgt_afl > 0.0f) {
            for (uint32_t i = 0u; i < n; ++i) {
                ea = cosine_step(ea, tgt_afl, ramp_step_);
                const float g = 0.5f - 0.5f * std::cos(kPi * ea);
                const float sl = (in.post_l != nullptr) ? in.post_l[i] : 0.0f;
                const float sr = (in.post_r != nullptr) ? in.post_r[i] : sl;
                solo_l_[i] += sl * g;
                solo_r_[i] += sr * g;
            }
            ch_afl_env_[c] = ea;
        }

        if (sip_keep_mask_out != nullptr) {
            es = cosine_step(es, tgt_sip, std::min(1.0f, ramp_step_ * static_cast<float>(n)));
            ch_sip_env_[c] = es;
            sip_keep_mask_out[c] = (eff_mode == SoloMode::SIP) ? (0.5f - 0.5f * std::cos(kPi * es)) : 1.0f;
        }
    }

    /* Pass 3: Control Room Monitor (pure read-only tap — never touches Main/Matrix/Recording!) */
    const ControlRoomConfig cr = cr_slots_[cr_idx_.load(std::memory_order_acquire)];
    const uint32_t out_ch = cr.binaural_hrtf ? 2u : dsp::bus_format_channels(cr.output_format);
    for (uint32_t c = 0u; c < kMaxSpeakers; ++c) {
        std::memset(cr_out_[c].data(), 0, n * sizeof(float));
    }

    if (cr_src_ch != nullptr) {
        if (cr.binaural_hrtf) {
            binaural_.render_format_rt(cr_src_fmt, cr_src_ch, cr_out_[0].data(), cr_out_[1].data(), n);
        } else {
            float *dst_ptrs[kMaxSpeakers]{};
            for (uint32_t c = 0u; c < out_ch; ++c) dst_ptrs[c] = cr_out_[c].data();
            dsp::convert_bus_format_rt(cr_src_fmt, cr_src_ch, cr.output_format, dst_ptrs, n);
        }
    }

    /* Mono folddown & L-R Diff check on stereo pair */
    if (out_ch >= 2u) {
        if (cr.lr_diff_check) {
            for (uint32_t i = 0u; i < n; ++i) {
                const float d = 0.5f * (cr_out_[0][i] - cr_out_[1][i]);
                cr_out_[0][i] = d;
                cr_out_[1][i] = d;
            }
        } else if (cr.mono_folddown) {
            for (uint32_t i = 0u; i < n; ++i) {
                const float m = 0.5f * (cr_out_[0][i] + cr_out_[1][i]);
                cr_out_[0][i] = m;
                cr_out_[1][i] = m;
            }
        }
    }

    /* Apply Solo Contrast + PFL Inject + CR Level + Dim (internal or Talkback Auto-Dim) + Mute */
    const bool dim_active = cr.dim_on || ext_cr_dim_.load(std::memory_order_acquire);
    float cr_tgt_gain = cr.mute ? 0.0f : db_to_lin(cr.level_db - (dim_active ? cr.dim_db : 0.0f));
    const bool inject_solo = any_solo && pfl_inject_.load(std::memory_order_acquire);
    const float contrast_lin = db_to_lin(solo_contrast_db_.load(std::memory_order_relaxed));
    const float solo_mix_tgt = inject_solo ? 1.0f : 0.0f;

    for (uint32_t i = 0u; i < n; ++i) {
        cr_gain_cur_ = cosine_step(cr_gain_cur_, cr_tgt_gain, ramp_step_);
        cr_solo_mix_ = cosine_step(cr_solo_mix_, solo_mix_tgt, ramp_step_);
        const float sm = 0.5f - 0.5f * std::cos(kPi * cr_solo_mix_);
        const float pgm_scale = (1.0f - sm) + sm * contrast_lin;

        for (uint32_t c = 0u; c < out_ch; ++c) {
            float v = cr_out_[c][i] * pgm_scale;
            if (c == 0u) v += solo_l_[i] * sm;
            else if (c == 1u) v += solo_r_[i] * sm;
            cr_out_[c][i] = v * cr_gain_cur_;
        }
    }

    /* Per-speaker Solo / Cut matrix */
    const uint16_t spk_solo = cr.speaker_solo_mask;
    const uint16_t spk_cut  = cr.speaker_cut_mask;
    if (spk_solo != 0u || spk_cut != 0u) {
        for (uint32_t c = 0u; c < out_ch; ++c) {
            const uint16_t bit = static_cast<uint16_t>(1u << c);
            const bool muted = ((spk_cut & bit) != 0u) || (spk_solo != 0u && (spk_solo & bit) == 0u);
            if (muted) std::memset(cr_out_[c].data(), 0, n * sizeof(float));
        }
    }

    /* Pass 4: Studio Monitor with Auto-Cut on Studio Mic Open */
    const StudioMonitorConfig stu = stu_slots_[stu_idx_.load(std::memory_order_acquire)];
    float stu_tgt = 0.0f;
    if (!stu.mute) {
        if (stu.auto_cut_on_mic && studio_mic_open) {
            stu_tgt = stu.auto_cut_full_mute ? 0.0f : db_to_lin(stu.level_db - stu.dim_db);
        } else {
            stu_tgt = db_to_lin(stu.level_db - (stu.dim_on ? stu.dim_db : 0.0f));
        }
    }

    for (uint32_t i = 0u; i < n; ++i) {
        stu_gain_cur_ = cosine_step(stu_gain_cur_, stu_tgt, ramp_step_);
        const float sl = (studio_src_l != nullptr) ? studio_src_l[i] : 0.0f;
        const float sr = (studio_src_r != nullptr) ? studio_src_r[i] : sl;
        stu_l_[i] = sl * stu_gain_cur_;
        stu_r_[i] = sr * stu_gain_cur_;
    }
}

} /* namespace daw::monitor */
