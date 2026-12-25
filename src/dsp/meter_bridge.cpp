/*
 * BroadcastDAW v5.0.0 — Scalable Broadcast Meter Bridge & Index Directory Implementation
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 */
#include "dsp/meter_bridge.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace daw::dsp {

namespace {
constexpr float kRadToDeg = 57.29577951308232f;
} /* namespace */

MeterBridgeEngine::MeterBridgeEngine()
    : rt_state_(kMeterBridgeMaxChans), snap_(kMeterBridgeMaxChans) {
    MeterBridgeConfig def{};
    def.width_mode = MeterWidthMode::Narrow;
    cfg_slots_[0] = def;
    cfg_slots_[1] = def;

    index_.reserve(64u);
    for (uint32_t i = 0u; i < 64u; ++i) {
        IndexStripEntry e{};
        e.id = i;
        e.name = "Ch " + std::to_string(i + 1u);
        e.category = 0u;
        e.display_order = i;
        e.show_on_console = true;
        e.show_on_bridge = true;
        index_.push_back(e);
    }
    prepare(48000u);
}

void MeterBridgeEngine::prepare(uint32_t sample_rate) noexcept {
    sr_ = (sample_rate >= 8000u) ? sample_rate : 48000u;
    reset();
}

void MeterBridgeEngine::reset() noexcept {
    for (uint32_t i = 0u; i < kMeterBridgeMaxChans; ++i) {
        rt_state_[i] = RtMeterState{};
        snap_[i] = ChannelMeterSnapshot{};
    }
    ambix_snap_ = AmbisonicsPowerSnapshot{};
}

void MeterBridgeEngine::set_config(const MeterBridgeConfig &cfg) noexcept {
    const uint32_t next = 1u - cfg_idx_.load(std::memory_order_acquire);
    MeterBridgeConfig c = cfg;
    c.decay_time_ms     = std::clamp(c.decay_time_ms, 100.0f, 2000.0f);
    c.clip_threshold_db = std::clamp(c.clip_threshold_db, -12.0f, 0.0f);
    cfg_slots_[next] = c;
    cfg_idx_.store(next, std::memory_order_release);
}

void MeterBridgeEngine::clear_all_clips_and_peaks() noexcept {
    clear_gen_.fetch_add(1u, std::memory_order_release);
}

float MeterBridgeEngine::lin_to_db(float lin) noexcept {
    if (lin <= 1e-6f) return -120.0f;
    return 20.0f * std::log10(lin);
}

float MeterBridgeEngine::hold_seconds(PeakHoldMode m) noexcept {
    switch (m) {
    case PeakHoldMode::Off:      return 0.0f;
    case PeakHoldMode::Hold1s:   return 1.0f;
    case PeakHoldMode::Hold3s:   return 3.0f;
    case PeakHoldMode::Hold5s:   return 5.0f;
    case PeakHoldMode::Infinite: return 1e9f;
    default:                     return 3.0f;
    }
}

void MeterBridgeEngine::process_channel_rt(uint32_t ch, const float *pre_fader, const float *post_fader,
                                           uint32_t frames) noexcept {
    if (ch >= kMeterBridgeMaxChans || frames == 0u) return;

    const uint32_t cg = clear_gen_.load(std::memory_order_acquire);
    if (cg != clear_seen_) {
        clear_seen_ = cg;
        for (uint32_t i = 0u; i < kMeterBridgeMaxChans; ++i) {
            rt_state_[i].peak_hold = 0.0f;
            rt_state_[i].hold_rem_samp = 0u;
            rt_state_[i].clip_latched = false;
            snap_[i].peak_hold_db = -120.0f;
            snap_[i].clip_latched = false;
        }
    }

    const MeterBridgeConfig &cfg = cfg_slots_[cfg_idx_.load(std::memory_order_acquire)];
    const float *src = (cfg.tap_mode == MeterTapMode::PreFader)
                           ? (pre_fader != nullptr ? pre_fader : post_fader)
                           : (post_fader != nullptr ? post_fader : pre_fader);
    if (src == nullptr) return;

    double sum_sq = 0.0;
    float blk_peak = 0.0f;
    for (uint32_t i = 0u; i < frames; ++i) {
        const float v = src[i];
        const float a = std::fabs(v);
        sum_sq += static_cast<double>(v) * static_cast<double>(v);
        if (a > blk_peak) blk_peak = a;
    }
    const float blk_rms = static_cast<float>(std::sqrt(sum_sq / static_cast<double>(frames)));

    /* Ballistic decay coefficient: decays by 20 dB (factor 0.1) in cfg.decay_time_ms */
    const float dt_sec = static_cast<float>(frames) / static_cast<float>(sr_);
    const float tau_sec = std::max(0.05f, cfg.decay_time_ms * 0.001f);
    const float decay_mul = std::exp(-2.3025851f * (dt_sec / tau_sec)); /* ln(10) = 2.3025851 */

    RtMeterState &st = rt_state_[ch];
    st.rms_env  = (blk_rms >= st.rms_env)   ? blk_rms  : (st.rms_env * decay_mul);
    st.peak_env = (blk_peak >= st.peak_env) ? blk_peak : (st.peak_env * decay_mul);

    /* Peak Hold */
    if (cfg.peak_hold == PeakHoldMode::Off) {
        st.peak_hold = st.peak_env;
        st.hold_rem_samp = 0u;
    } else if (blk_peak >= st.peak_hold) {
        st.peak_hold = blk_peak;
        st.hold_rem_samp = (cfg.peak_hold == PeakHoldMode::Infinite)
                               ? 0xFFFFFFFFu
                               : static_cast<uint32_t>(hold_seconds(cfg.peak_hold) * static_cast<float>(sr_));
    } else if (cfg.peak_hold != PeakHoldMode::Infinite) {
        if (st.hold_rem_samp > frames) {
            st.hold_rem_samp -= frames;
        } else {
            st.hold_rem_samp = 0u;
            st.peak_hold *= decay_mul;
        }
    }

    const float clip_lin = std::pow(10.0f, cfg.clip_threshold_db * 0.05f);
    if (blk_peak >= clip_lin) {
        st.clip_latched = true;
    }

    snap_[ch].rms_db       = lin_to_db(st.rms_env);
    snap_[ch].peak_db      = lin_to_db(st.peak_env);
    snap_[ch].peak_hold_db = lin_to_db(st.peak_hold);
    snap_[ch].clip_latched = st.clip_latched;
}

void MeterBridgeEngine::process_ambix_rt(const float *w, const float *y, const float *z, const float *x,
                                         uint32_t frames) noexcept {
    if (w == nullptr || y == nullptr || z == nullptr || x == nullptr || frames == 0u) return;

    double e_w = 0.0, e_xyz = 0.0;
    double ix = 0.0, iy = 0.0, iz = 0.0;
    for (uint32_t i = 0u; i < frames; ++i) {
        const double wv = static_cast<double>(w[i]);
        const double yv = static_cast<double>(y[i]);
        const double zv = static_cast<double>(z[i]);
        const double xv = static_cast<double>(x[i]);
        e_w   += wv * wv;
        e_xyz += (xv * xv + yv * yv + zv * zv) / 3.0;
        /* Acoustic intensity vector I = W * [X, Y, Z] */
        ix += wv * xv;
        iy += wv * yv;
        iz += wv * zv;
    }

    const double inv_n = 1.0 / static_cast<double>(frames);
    const double total_p = (e_w + e_xyz) * inv_n;
    const double i_norm = std::sqrt(ix * ix + iy * iy + iz * iz) * inv_n;
    const double horiz = std::sqrt(ix * ix + iy * iy);

    ambix_snap_.total_power_db = (total_p > 1e-12) ? static_cast<float>(10.0 * std::log10(total_p)) : -120.0f;
    ambix_snap_.azimuth_deg    = (horiz > 1e-12) ? static_cast<float>(std::atan2(-iy, ix) * static_cast<double>(kRadToDeg)) : 0.0f;
    ambix_snap_.elevation_deg  = (horiz > 1e-12 || std::fabs(iz) > 1e-12)
                                     ? static_cast<float>(std::atan2(iz, horiz) * static_cast<double>(kRadToDeg))
                                     : 0.0f;
    const double ratio = (total_p > 1e-12) ? std::min(1.0, (2.0 * i_norm) / total_p) : 0.0;
    ambix_snap_.diffuseness = static_cast<float>(std::clamp(1.0 - ratio, 0.0, 1.0));
}

ChannelMeterSnapshot MeterBridgeEngine::channel_snapshot(uint32_t ch) const noexcept {
    return (ch < kMeterBridgeMaxChans) ? snap_[ch] : ChannelMeterSnapshot{};
}

AmbisonicsPowerSnapshot MeterBridgeEngine::ambix_snapshot() const noexcept {
    return ambix_snap_;
}

std::vector<uint32_t> MeterBridgeEngine::filter_index(const std::string &query, int category_filter,
                                                      bool for_bridge) const {
    std::string qlow;
    qlow.reserve(query.size());
    for (char c : query) qlow.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));

    std::vector<uint32_t> out;
    for (const auto &e : index_) {
        if (category_filter >= 0 && static_cast<int>(e.category) != category_filter) continue;
        if (for_bridge ? !e.show_on_bridge : !e.show_on_console) continue;
        if (!qlow.empty()) {
            std::string nlow;
            nlow.reserve(e.name.size());
            for (char c : e.name) nlow.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
            if (nlow.find(qlow) == std::string::npos) continue;
        }
        out.push_back(e.id);
    }
    return out;
}

} /* namespace daw::dsp */
