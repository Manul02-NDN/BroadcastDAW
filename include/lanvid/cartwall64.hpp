/*
 * LanVid Broadcast Cartwall-64 & Smooth Mixer Scene Morphing
 * Copyright (c) 2026 LanVid Project Contributors
 * SPDX-License-Identifier: MIT
 *
 * 100% sovereign MIT C++20 header-only hard real-time broadcast Cartwall & Scene Morpher:
 *   - Preallocated RAM bank of 64 stereo pads (rt_alloc == 0, zero disk I/O on RT thread)
 *   - Instant trigger in < 1 audio block (sample 0 of next RT block)
 *   - Color-coded pads, 4 playback modes: OneShot, Loop, Hold, Stinger50 (#50)
 *   - Automatic Smart Ducking (-12 dB smooth attack/release) on main/music bus while active
 *   - Smooth Mixer Scene Morphing (0.05..10.0 s Linear / Cosine interpolation across faders & pan, rt_alloc == 0)
 */
#ifndef LANVID_CARTWALL64_HPP
#define LANVID_CARTWALL64_HPP

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace lanvid::audio {

constexpr uint32_t kCartwallPads       = 64u;
constexpr uint32_t kCartwallStingerIdx = 49u; /* 1-based Pad #50 */
constexpr uint32_t kMorphMaxScenes     = 16u;
constexpr uint32_t kMorphMaxChannels   = 256u;
constexpr float    kMorphMinSec        = 0.05f;
constexpr float    kMorphMaxSec        = 10.0f;

enum class PadMode : uint8_t {
    OneShot   = 0,
    Loop      = 1,
    Hold      = 2,
    Stinger50 = 3
};

enum class MorphCurve : uint8_t {
    Linear = 0,
    Cosine = 1
};

struct CartPadMeta {
    uint32_t color_rgba  = 0x3B82F6FFu;
    PadMode  mode        = PadMode::OneShot;
    float    gain_lin    = 1.0f;
    uint32_t length      = 0u;    /* valid preloaded frames <= cap_frames_ */
    bool     loaded      = false;
    bool     duck_bus    = true;
    char     label[32]{};
};

class Cartwall64 {
public:
    Cartwall64() = default;

    /* Non-RT initialization: preallocates the contiguous RAM pool for all 64 stereo pads */
    void init(uint32_t sample_rate = 48000u, uint32_t max_frames_per_pad = 4096u) {
        sample_rate_ = (sample_rate >= 8000u) ? sample_rate : 48000u;
        cap_frames_  = (max_frames_per_pad >= 64u) ? max_frames_per_pad : 4096u;
        const size_t total_floats = static_cast<size_t>(kCartwallPads) * static_cast<size_t>(cap_frames_) * 2u;
        pool_.assign(total_floats, 0.0f);
        for (uint32_t i = 0u; i < kCartwallPads; ++i) {
            meta_[i] = CartPadMeta{};
            rt_[i]   = PadRtState{};
            cmd_[i].store(kCmdNone, std::memory_order_relaxed);
            playing_mask_[i].store(false, std::memory_order_relaxed);
        }
        duck_gain_ = 1.0f;
        active_count_.store(0u, std::memory_order_relaxed);
        stinger_active_.store(false, std::memory_order_relaxed);
        duck_gain_db_.store(0.0f, std::memory_order_relaxed);
        duck_active_.store(false, std::memory_order_relaxed);
        initialized_ = true;
    }

    bool initialized() const noexcept { return initialized_; }
    uint32_t capacity_frames_per_pad() const noexcept { return cap_frames_; }
    uint32_t sample_rate() const noexcept { return sample_rate_; }

    /* Preload stereo PCM into preallocated RAM bank (zero RT allocation; safe before trigger) */
    bool preload_pad(uint32_t pad_idx,
                     const float *pcm_l,
                     const float *pcm_r,
                     uint32_t frames,
                     PadMode mode = PadMode::OneShot,
                     uint32_t color_rgba = 0x3B82F6FFu,
                     const char *label = nullptr,
                     float gain_db = 0.0f,
                     bool duck_bus = true) noexcept {
        if (!initialized_ || pad_idx >= kCartwallPads || !pcm_l || frames == 0u) return false;
        const uint32_t n = (frames > cap_frames_) ? cap_frames_ : frames;
        float *dst_l = pad_buf_l(pad_idx);
        float *dst_r = pad_buf_r(pad_idx);
        std::memcpy(dst_l, pcm_l, static_cast<size_t>(n) * sizeof(float));
        if (pcm_r) {
            std::memcpy(dst_r, pcm_r, static_cast<size_t>(n) * sizeof(float));
        } else {
            std::memcpy(dst_r, pcm_l, static_cast<size_t>(n) * sizeof(float));
        }
        CartPadMeta &m = meta_[pad_idx];
        m.mode       = mode;
        m.color_rgba = color_rgba;
        m.gain_lin   = std::pow(10.0f, gain_db / 20.0f);
        m.length     = n;
        m.loaded     = true;
        m.duck_bus   = (mode == PadMode::Stinger50) ? true : duck_bus;
        std::memset(m.label, 0, sizeof(m.label));
        if (label) {
            size_t len = std::strlen(label);
            if (len >= sizeof(m.label)) len = sizeof(m.label) - 1u;
            std::memcpy(m.label, label, len);
        }
        return true;
    }

    /* Convenience: generate a clean stereo broadcast chime/tone directly into preallocated RAM */
    bool preload_tone_pad(uint32_t pad_idx,
                          float freq_hz,
                          float amp,
                          uint32_t frames,
                          PadMode mode = PadMode::OneShot,
                          uint32_t color_rgba = 0x22C55EFFu,
                          const char *label = nullptr,
                          bool duck_bus = true) noexcept {
        if (!initialized_ || pad_idx >= kCartwallPads || frames == 0u) return false;
        const uint32_t n = (frames > cap_frames_) ? cap_frames_ : frames;
        float *dst_l = pad_buf_l(pad_idx);
        float *dst_r = pad_buf_r(pad_idx);
        constexpr float kTwoPi = 6.28318530717958647692f;
        const float sr = static_cast<float>(sample_rate_);
        for (uint32_t i = 0u; i < n; ++i) {
            const float ph = kTwoPi * freq_hz * static_cast<float>(i) / sr;
            const float s  = amp * std::sin(ph);
            dst_l[i] = s;
            dst_r[i] = s;
        }
        CartPadMeta &m = meta_[pad_idx];
        m.mode       = mode;
        m.color_rgba = color_rgba;
        m.gain_lin   = 1.0f;
        m.length     = n;
        m.loaded     = true;
        m.duck_bus   = (mode == PadMode::Stinger50) ? true : duck_bus;
        std::memset(m.label, 0, sizeof(m.label));
        if (label) {
            size_t len = std::strlen(label);
            if (len >= sizeof(m.label)) len = sizeof(m.label) - 1u;
            std::memcpy(m.label, label, len);
        }
        return true;
    }

    /* Lock-free RT-safe commands (picked up on sample 0 of the very next process_block => < 1 audio block) */
    void trigger_pad(uint32_t pad_idx) noexcept {
        if (pad_idx >= kCartwallPads || !meta_[pad_idx].loaded) return;
        cmd_[pad_idx].store(kCmdTrigger, std::memory_order_release);
        pending_cmds_.store(true, std::memory_order_release);
    }

    void release_pad(uint32_t pad_idx) noexcept {
        if (pad_idx >= kCartwallPads) return;
        cmd_[pad_idx].store(kCmdRelease, std::memory_order_release);
        pending_cmds_.store(true, std::memory_order_release);
    }

    void stop_pad(uint32_t pad_idx) noexcept {
        if (pad_idx >= kCartwallPads) return;
        cmd_[pad_idx].store(kCmdStop, std::memory_order_release);
        pending_cmds_.store(true, std::memory_order_release);
    }

    void stop_all() noexcept {
        for (uint32_t i = 0u; i < kCartwallPads; ++i) {
            cmd_[i].store(kCmdStop, std::memory_order_release);
        }
        pending_cmds_.store(true, std::memory_order_release);
    }

    /* Smart Ducking parameters (lock-free atomics) */
    void set_smart_ducking(bool enabled, float depth_db = -12.0f, float attack_ms = 10.0f, float release_ms = 150.0f) noexcept {
        duck_enabled_.store(enabled, std::memory_order_relaxed);
        duck_depth_db_.store(std::clamp(depth_db, -48.0f, 0.0f), std::memory_order_relaxed);
        duck_attack_ms_.store(std::clamp(attack_ms, 0.5f, 500.0f), std::memory_order_relaxed);
        duck_release_ms_.store(std::clamp(release_ms, 5.0f, 3000.0f), std::memory_order_relaxed);
    }

    bool smart_ducking_enabled() const noexcept { return duck_enabled_.load(std::memory_order_relaxed); }
    float duck_depth_db() const noexcept { return duck_depth_db_.load(std::memory_order_relaxed); }

    /* Telemetry accessors (lock-free) */
    bool     is_pad_playing(uint32_t pad_idx) const noexcept { return pad_idx < kCartwallPads && playing_mask_[pad_idx].load(std::memory_order_relaxed); }
    uint32_t active_pad_count() const noexcept { return active_count_.load(std::memory_order_relaxed); }
    bool     stinger_active() const noexcept { return stinger_active_.load(std::memory_order_relaxed); }
    bool     is_ducking() const noexcept { return duck_active_.load(std::memory_order_relaxed); }
    float    current_duck_gain_db() const noexcept { return duck_gain_db_.load(std::memory_order_relaxed); }
    const CartPadMeta &pad_meta(uint32_t pad_idx) const noexcept { return meta_[pad_idx % kCartwallPads]; }

    /*
     * Hard Real-Time block processor (rt_alloc == 0, zero disk I/O, zero locks).
     * Applies smooth Smart Ducking to bus_l/bus_r and sums active Cartwall pads onto bus_l/bus_r.
     * Returns false without touching bus_l/bus_r when idle (preserving bit-exact 0.0 dB unity path!).
     */
    bool process_block(float *bus_l, float *bus_r, uint32_t frames, uint32_t sample_rate) noexcept {
        if (!initialized_ || !bus_l || !bus_r || frames == 0u) return false;
        const bool had_cmds = pending_cmds_.exchange(false, std::memory_order_acq_rel);
        if (!had_cmds && rt_active_count_ == 0u && duck_gain_ >= 0.99999f) {
            return false; /* Bit-exact unity bypass */
        }

        if (had_cmds) apply_pending_commands(sample_rate);

        if (rt_active_count_ == 0u && duck_gain_ >= 0.99999f) {
            duck_gain_ = 1.0f;
            duck_active_.store(false, std::memory_order_relaxed);
            duck_gain_db_.store(0.0f, std::memory_order_relaxed);
            return false;
        }

        const bool duck_en = duck_enabled_.load(std::memory_order_relaxed);
        const float target_lin = std::pow(10.0f, duck_depth_db_.load(std::memory_order_relaxed) / 20.0f);
        const float sr = static_cast<float>((sample_rate >= 8000u) ? sample_rate : sample_rate_);
        const float atk_coeff = 1.0f - std::exp(-1.0f / (std::max(0.5f, duck_attack_ms_.load(std::memory_order_relaxed)) * 0.001f * sr));
        const float rel_coeff = 1.0f - std::exp(-1.0f / (std::max(5.0f, duck_release_ms_.load(std::memory_order_relaxed)) * 0.001f * sr));

        for (uint32_t i = 0u; i < frames; ++i) {
            float cl = 0.0f;
            float cr = 0.0f;
            bool need_duck = false;
            bool stinger_now = false;
            uint32_t live = 0u;

            for (uint32_t p = 0u; p < kCartwallPads; ++p) {
                PadRtState &st = rt_[p];
                if (!st.playing) continue;
                const CartPadMeta &m = meta_[p];
                if (!m.loaded || m.length == 0u) {
                    st.playing = false;
                    playing_mask_[p].store(false, std::memory_order_relaxed);
                    continue;
                }

                float env = m.gain_lin;
                if (st.fading_out) {
                    if (st.fade_rem == 0u) {
                        st.playing = false;
                        st.fading_out = false;
                        playing_mask_[p].store(false, std::memory_order_relaxed);
                        continue;
                    }
                    env *= static_cast<float>(st.fade_rem) / static_cast<float>(st.fade_total);
                    --st.fade_rem;
                }

                const float *src_l = pad_buf_l(p);
                const float *src_r = pad_buf_r(p);
                cl += src_l[st.pos] * env;
                cr += src_r[st.pos] * env;

                ++live;
                if (m.mode == PadMode::Stinger50) {
                    stinger_now = true;
                    need_duck = true;
                } else if (duck_en && m.duck_bus) {
                    need_duck = true;
                }

                ++st.pos;
                if (st.pos >= m.length) {
                    if (m.mode == PadMode::Loop || (m.mode == PadMode::Hold && !st.fading_out)) {
                        st.pos = 0u;
                    } else {
                        st.playing = false;
                        st.fading_out = false;
                        playing_mask_[p].store(false, std::memory_order_relaxed);
                    }
                }
            }

            rt_active_count_ = live;
            const float want_duck = need_duck ? target_lin : 1.0f;
            const float coeff = (want_duck < duck_gain_) ? atk_coeff : rel_coeff;
            duck_gain_ += (want_duck - duck_gain_) * coeff;
            if (!need_duck && duck_gain_ > 0.9999f) duck_gain_ = 1.0f;

            bus_l[i] = bus_l[i] * duck_gain_ + cl;
            bus_r[i] = bus_r[i] * duck_gain_ + cr;
            stinger_active_.store(stinger_now, std::memory_order_relaxed);
        }

        active_count_.store(rt_active_count_, std::memory_order_relaxed);
        const bool is_d = (duck_gain_ < 0.999f);
        duck_active_.store(is_d, std::memory_order_relaxed);
        duck_gain_db_.store(is_d ? (20.0f * std::log10(std::max(1e-6f, duck_gain_))) : 0.0f, std::memory_order_relaxed);
        return true;
    }

private:
    static constexpr uint8_t kCmdNone    = 0u;
    static constexpr uint8_t kCmdTrigger = 1u;
    static constexpr uint8_t kCmdRelease = 2u;
    static constexpr uint8_t kCmdStop    = 3u;

    struct PadRtState {
        bool     playing    = false;
        bool     fading_out = false;
        uint32_t pos        = 0u;
        uint32_t fade_rem   = 0u;
        uint32_t fade_total = 96u;
    };

    float *pad_buf_l(uint32_t pad_idx) noexcept {
        return pool_.data() + (static_cast<size_t>(pad_idx) * 2u) * static_cast<size_t>(cap_frames_);
    }
    float *pad_buf_r(uint32_t pad_idx) noexcept {
        return pool_.data() + (static_cast<size_t>(pad_idx) * 2u + 1u) * static_cast<size_t>(cap_frames_);
    }

    void apply_pending_commands(uint32_t sample_rate) noexcept {
        const uint32_t fade_len = std::max(16u, (sample_rate * 2u) / 1000u); /* 2 ms de-click */
        uint32_t live = 0u;
        for (uint32_t p = 0u; p < kCartwallPads; ++p) {
            const uint8_t c = cmd_[p].exchange(kCmdNone, std::memory_order_acq_rel);
            PadRtState &st = rt_[p];
            if (c == kCmdTrigger && meta_[p].loaded && meta_[p].length > 0u) {
                st.playing    = true;
                st.fading_out = false;
                st.pos        = 0u;
                st.fade_total = fade_len;
                st.fade_rem   = fade_len;
                playing_mask_[p].store(true, std::memory_order_relaxed);
            } else if (c == kCmdRelease) {
                if (st.playing && meta_[p].mode == PadMode::Hold) {
                    st.fading_out = true;
                    st.fade_total = fade_len;
                    st.fade_rem   = fade_len;
                }
            } else if (c == kCmdStop) {
                st.playing    = false;
                st.fading_out = false;
                st.pos        = 0u;
                playing_mask_[p].store(false, std::memory_order_relaxed);
            }
            if (st.playing) ++live;
        }
        rt_active_count_ = live;
    }

    bool               initialized_ = false;
    uint32_t           sample_rate_ = 48000u;
    uint32_t           cap_frames_  = 0u;
    std::vector<float> pool_;

    std::array<CartPadMeta, kCartwallPads>           meta_{};
    std::array<PadRtState, kCartwallPads>            rt_{};
    std::array<std::atomic<uint8_t>, kCartwallPads>  cmd_{};
    std::array<std::atomic<bool>, kCartwallPads>     playing_mask_{};
    std::atomic<bool>                                pending_cmds_{false};

    uint32_t rt_active_count_ = 0u;
    float    duck_gain_       = 1.0f;

    std::atomic<bool>     duck_enabled_{true};
    std::atomic<float>    duck_depth_db_{-12.0f};
    std::atomic<float>    duck_attack_ms_{10.0f};
    std::atomic<float>    duck_release_ms_{150.0f};
    std::atomic<uint32_t> active_count_{0u};
    std::atomic<bool>     stinger_active_{false};
    std::atomic<bool>     duck_active_{false};
    std::atomic<float>    duck_gain_db_{0.0f};
};

/*
 * Smooth Mixer Scene Morphing (0.05..10.0 s Linear / Cosine interpolation across faders & pan)
 * Strict zero-allocation (rt_alloc == 0) on RT thread.
 */
struct MixerScene {
    std::array<float, kMorphMaxChannels> fader_db{};
    std::array<float, kMorphMaxChannels> pan{};
    uint32_t                             num_channels = 0u;
    bool                                 valid        = false;
};

class SceneMorpher {
public:
    SceneMorpher() noexcept = default;

    bool store_scene(uint32_t scene_idx,
                     const float *fader_db,
                     const float *pan,
                     uint32_t num_ch) noexcept {
        if (scene_idx >= kMorphMaxScenes || !fader_db || !pan || num_ch == 0u) return false;
        const uint32_t n = (num_ch > kMorphMaxChannels) ? kMorphMaxChannels : num_ch;
        MixerScene &sc = scenes_[scene_idx];
        std::memcpy(sc.fader_db.data(), fader_db, static_cast<size_t>(n) * sizeof(float));
        std::memcpy(sc.pan.data(), pan, static_cast<size_t>(n) * sizeof(float));
        sc.num_channels = n;
        sc.valid = true;
        return true;
    }

    const MixerScene &scene(uint32_t scene_idx) const noexcept {
        return scenes_[scene_idx % kMorphMaxScenes];
    }

    bool start_morph(uint32_t target_scene_idx,
                     float duration_sec,
                     MorphCurve curve,
                     const float *cur_fader_db,
                     const float *cur_pan,
                     uint32_t num_ch) noexcept {
        if (target_scene_idx >= kMorphMaxScenes || !scenes_[target_scene_idx].valid || !cur_fader_db || !cur_pan) {
            return false;
        }
        const uint32_t n = std::min(std::min(num_ch, scenes_[target_scene_idx].num_channels), kMorphMaxChannels);
        if (n == 0u) return false;

        std::memcpy(start_fader_.data(), cur_fader_db, static_cast<size_t>(n) * sizeof(float));
        std::memcpy(start_pan_.data(), cur_pan, static_cast<size_t>(n) * sizeof(float));
        target_idx_   = target_scene_idx;
        active_ch_    = n;
        duration_sec_ = std::clamp(duration_sec, kMorphMinSec, kMorphMaxSec);
        curve_        = curve;
        elapsed_sec_  = 0.0f;
        progress_.store(0.0f, std::memory_order_relaxed);
        active_.store(true, std::memory_order_release);
        return true;
    }

    void cancel() noexcept {
        active_.store(false, std::memory_order_release);
    }

    bool     is_active() const noexcept { return active_.load(std::memory_order_acquire); }
    float    progress() const noexcept { return progress_.load(std::memory_order_relaxed); }
    float    duration_sec() const noexcept { return duration_sec_; }
    uint32_t target_scene() const noexcept { return target_idx_; }

    /* Advance morph by one audio block (rt_alloc == 0). Returns true while morph applied. */
    bool advance_block(uint32_t frames,
                       uint32_t sample_rate,
                       float *out_fader_db,
                       float *out_pan,
                       uint32_t num_ch) noexcept {
        if (!active_.load(std::memory_order_acquire) || !out_fader_db || !out_pan) return false;
        const float sr = static_cast<float>((sample_rate >= 8000u) ? sample_rate : 48000u);
        elapsed_sec_ += static_cast<float>(frames) / sr;
        float t = (duration_sec_ > 0.0f) ? (elapsed_sec_ / duration_sec_) : 1.0f;
        if (t >= 1.0f) t = 1.0f;

        float w = t;
        if (curve_ == MorphCurve::Cosine) {
            constexpr float kPi = 3.14159265358979323846f;
            w = 0.5f * (1.0f - std::cos(kPi * t));
        }

        const MixerScene &dst = scenes_[target_idx_];
        const uint32_t n = std::min(num_ch, active_ch_);
        for (uint32_t c = 0u; c < n; ++c) {
            out_fader_db[c] = start_fader_[c] + (dst.fader_db[c] - start_fader_[c]) * w;
            out_pan[c]      = start_pan_[c]   + (dst.pan[c]      - start_pan_[c])   * w;
        }

        progress_.store(t, std::memory_order_relaxed);
        if (t >= 1.0f) {
            active_.store(false, std::memory_order_release);
        }
        return true;
    }

private:
    std::array<MixerScene, kMorphMaxScenes> scenes_{};
    std::array<float, kMorphMaxChannels>    start_fader_{};
    std::array<float, kMorphMaxChannels>    start_pan_{};
    uint32_t   target_idx_   = 0u;
    uint32_t   active_ch_    = 0u;
    float      duration_sec_ = 1.0f;
    float      elapsed_sec_  = 0.0f;
    MorphCurve curve_        = MorphCurve::Cosine;
    std::atomic<bool>  active_{false};
    std::atomic<float> progress_{0.0f};
};

} /* namespace lanvid::audio */
#endif /* LANVID_CARTWALL64_HPP */
