#include "engine/bus_graph.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace daw::graph {

namespace {
constexpr float kPi    = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

inline float db_to_lin(float db) noexcept {
    if (db <= -119.5f) return 0.0f;
    return std::pow(10.0f, db * 0.05f);
}
} /* namespace */

/* ===================== 1. InternalSignalGenerator ===================== */

void InternalSignalGenerator::prepare(uint32_t sample_rate) noexcept {
    sr_ = sample_rate > 0u ? sample_rate : 48000u;
    phase_ = 0.0;
    sweep_pos_ = 0.0;
    pink_b_[0] = pink_b_[1] = pink_b_[2] = 0.0f;
}

bool InternalSignalGenerator::generate_rt(float *out, uint32_t frames, uint32_t ch_index,
                                          bool target_is_main, bool on_air_locked) noexcept {
    if (!out || frames == 0u) return false;
    /* ON AIR Safety Lock: refuse raw calibration tone injection into any Main bus! */
    if (target_is_main && on_air_locked) {
        std::memset(out, 0, frames * sizeof(float));
        return false;
    }
    const auto wf = static_cast<GenWaveform>(wf_.load(std::memory_order_relaxed));
    if (wf == GenWaveform::Off) {
        std::memset(out, 0, frames * sizeof(float));
        return true;
    }
    float db = level_dbfs_.load(std::memory_order_relaxed);
    float hz = std::clamp(freq_hz_.load(std::memory_order_relaxed), 20.0f, 20000.0f);
    if (wf == GenWaveform::Ebu1kNeg20) { hz = 1000.0f; db = -20.0f; }
    else if (wf == GenWaveform::Ebu1kNeg18) { hz = 1000.0f; db = -18.0f; }
    else if (wf == GenWaveform::BlitsId) {
        /* Distinct frequency per channel (880 Hz + ch*110 Hz) for multi-channel BLITS ID */
        hz = 880.0f + static_cast<float>(ch_index % 12u) * 110.0f;
        db = -20.0f;
    }
    const float amp = db_to_lin(db);
    const double fs = static_cast<double>(sr_);

    for (uint32_t f = 0u; f < frames; ++f) {
        float s = 0.0f;
        if (wf == GenWaveform::WhiteNoise || wf == GenWaveform::PinkNoise) {
            rng_ = rng_ * 1664525u + 1013904223u;
            const float white = static_cast<float>(static_cast<int32_t>(rng_)) * (1.0f / 2147483648.0f);
            if (wf == GenWaveform::WhiteNoise) {
                s = white;
            } else {
                pink_b_[0] = 0.99765f * pink_b_[0] + white * 0.0990460f;
                pink_b_[1] = 0.96300f * pink_b_[1] + white * 0.2965164f;
                pink_b_[2] = 0.57000f * pink_b_[2] + white * 1.0526913f;
                s = (pink_b_[0] + pink_b_[1] + pink_b_[2] + white * 0.1848f) * 0.25f;
            }
        } else {
            double f_inst = hz;
            if (wf == GenWaveform::LogSweep) {
                sweep_pos_ += 1.0 / (fs * 5.0); /* 5-second log sweep 20 Hz -> 20 kHz */
                if (sweep_pos_ >= 1.0) sweep_pos_ -= 1.0;
                f_inst = 20.0 * std::pow(1000.0, sweep_pos_);
            }
            s = static_cast<float>(std::sin(phase_));
            phase_ += static_cast<double>(kTwoPi) * f_inst / fs;
            if (phase_ > static_cast<double>(kTwoPi)) phase_ -= static_cast<double>(kTwoPi);
        }
        out[f] = s * amp;
    }
    return true;
}

/* ===================== 2. RedundantInputStage ===================== */

void RedundantInputStage::prepare(uint32_t sample_rate) {
    sr_ = sample_rate > 0u ? sample_rate : 48000u;
    xfade_len_ = std::max<uint32_t>(16u, (sr_ * 5u) / 1000u); /* exact 5 ms equal-power crossfade */
    delay_buf_.assign(sr_ + 16u, 0.0f); /* 1000 ms preallocated delay line */
    reset();
}

void RedundantInputStage::reset() noexcept {
    xfade_pos_ = 0u;
    cur_target_b_ = cfg_.use_b;
    silence_samples_ = 0u;
    using_b_state_.store(cur_target_b_, std::memory_order_relaxed);
    failover_alert_.store(false, std::memory_order_relaxed);
    std::fill(delay_buf_.begin(), delay_buf_.end(), 0.0f);
    delay_wpos_ = 0u;
}

void RedundantInputStage::set_config(const InputRedundancyConfig &c) noexcept {
    cfg_ = c;
}

void RedundantInputStage::process_rt(const float *in_a, const float *in_b, float *out, uint32_t frames) noexcept {
    if (!out || frames == 0u) return;
    const float trim_lin = db_to_lin(std::clamp(cfg_.trim_db, -60.0f, 24.0f)) * (cfg_.phase_invert ? -1.0f : 1.0f);
    const float sil_lin  = db_to_lin(cfg_.silence_thresh_dbfs);
    const float bak_lin  = db_to_lin(cfg_.backup_valid_dbfs);
    const uint32_t hold_smp = std::clamp<uint32_t>((cfg_.failover_hold_ms * sr_) / 1000u, sr_ / 5u, sr_ * 5u);
    const uint32_t d_len = static_cast<uint32_t>(delay_buf_.size());
    const uint32_t d_smp = (d_len > 2u) ? std::min<uint32_t>(static_cast<uint32_t>(std::clamp(cfg_.delay_ms, 0.0f, 1000.0f) * static_cast<float>(sr_) * 0.001f), d_len - 2u) : 0u;

    bool want_b = cfg_.use_b || using_b_state_.load(std::memory_order_relaxed);
    if (!cfg_.auto_failover) want_b = cfg_.use_b;

    for (uint32_t f = 0u; f < frames; ++f) {
        const float sa = in_a ? in_a[f] : 0.0f;
        const float sb = in_b ? in_b[f] : 0.0f;

        if (cfg_.auto_failover && !want_b) {
            if (std::fabs(sa) < sil_lin) {
                ++silence_samples_;
                if (silence_samples_ >= hold_smp && std::fabs(sb) > bak_lin) {
                    want_b = true;
                    failover_alert_.store(true, std::memory_order_relaxed);
                }
            } else {
                silence_samples_ = 0u;
            }
        }

        if (want_b != cur_target_b_) {
            cur_target_b_ = want_b;
            using_b_state_.store(cur_target_b_, std::memory_order_relaxed);
        }

        /* Smooth 5 ms equal-power crossfade position (0 = 100% A, xfade_len_ = 100% B) */
        if (cur_target_b_ && xfade_pos_ < xfade_len_) ++xfade_pos_;
        else if (!cur_target_b_ && xfade_pos_ > 0u) --xfade_pos_;

        const float t = static_cast<float>(xfade_pos_) / static_cast<float>(xfade_len_);
        const float gA = std::cos(t * (0.5f * kPi));
        const float gB = std::sin(t * (0.5f * kPi));
        const float mixed = (sa * gA + sb * gB) * trim_lin;

        if (d_len > 2u && d_smp > 0u) {
            delay_buf_[delay_wpos_] = mixed;
            const uint32_t rpos = (delay_wpos_ + d_len - d_smp) % d_len;
            delay_wpos_ = (delay_wpos_ + 1u) % d_len;
            out[f] = delay_buf_[rpos];
        } else {
            out[f] = mixed;
        }
    }
}

/* ===================== 3. BroadcastBusGraph ===================== */

BroadcastBusGraph::BroadcastBusGraph() {
    GraphTopology def{};
    for (auto &f : def.main_formats) f = dsp::BusFormat::Stereo;
    for (auto &f : def.sub_formats)  f = dsp::BusFormat::Stereo;
    slots_[0] = def;
    slots_[1] = def;
    prepare(48000u, 512u);
}

void BroadcastBusGraph::prepare(uint32_t sample_rate, uint32_t max_block_frames) {
    sr_ = sample_rate > 0u ? sample_rate : 48000u;
    max_block_ = std::max<uint32_t>(max_block_frames, 512u);
    for (uint32_t m = 0u; m < kMainBusses; ++m) {
        main_l_[m].assign(max_block_, 0.0f);
        main_r_[m].assign(max_block_, 0.0f);
        main_r128_[m].prepare(static_cast<double>(sr_));
        main_lufs_[m].store(-70.0f, std::memory_order_relaxed);
        main_tp_[m].store(-120.0f, std::memory_order_relaxed);
    }
    for (uint32_t s = 0u; s < kSubBusses; ++s) {
        sub_l_[s].assign(max_block_, 0.0f);
        sub_r_[s].assign(max_block_, 0.0f);
    }
    for (uint32_t a = 0u; a < kAuxBusses; ++a) aux_buf_[a].assign(max_block_, 0.0f);
    for (uint32_t mm = 0u; mm < kMixMinusBusses; ++mm) {
        mm_l_[mm].assign(max_block_, 0.0f);
        mm_r_[mm].assign(max_block_, 0.0f);
    }
    for (uint32_t p = 0u; p <= kMixMinusBusses; ++p) {
        part_l_[p].assign(max_block_, 0.0f);
        part_r_[p].assign(max_block_, 0.0f);
    }
    for (uint32_t mx = 0u; mx < kMatrixBusses; ++mx) {
        mat_l_[mx].assign(max_block_, 0.0f);
        mat_r_[mx].assign(max_block_, 0.0f);
    }
}

bool BroadcastBusGraph::set_main_format(uint32_t main_idx, dsp::BusFormat fmt) {
    if (main_idx >= kMainBusses) return false;
    if (on_air_.load(std::memory_order_acquire)) return false; /* ON AIR Structural Lock! */
    GraphTopology next = active_topology();
    next.main_formats[main_idx] = fmt;
    return publish_topology(next);
}

bool BroadcastBusGraph::publish_topology(const GraphTopology &topo) {
    const uint32_t cur = active_idx_.load(std::memory_order_acquire);
    if (on_air_.load(std::memory_order_acquire)) {
        /* Refuse structural bus format changes while ON AIR */
        if (topo.main_formats != slots_[cur].main_formats || topo.sub_formats != slots_[cur].sub_formats) {
            return false;
        }
    }
    const uint32_t nxt = 1u - cur;
    slots_[nxt] = topo;
    active_idx_.store(nxt, std::memory_order_release);
    return true;
}

void BroadcastBusGraph::set_fader_flip(bool on, uint8_t aux_or_mm_idx) noexcept {
    flip_bus_.store(aux_or_mm_idx, std::memory_order_relaxed);
    flip_on_.store(on, std::memory_order_relaxed);
}

void BroadcastBusGraph::set_spill(bool on, uint8_t vca_or_sub_idx) noexcept {
    spill_group_.store(vca_or_sub_idx, std::memory_order_relaxed);
    spill_on_.store(on, std::memory_order_relaxed);
}

float BroadcastBusGraph::effective_channel_gain_db(const GraphTopology &t, uint32_t ch_idx, bool &is_muted_out) noexcept {
    if (ch_idx >= GraphTopology::kGraphCh) { is_muted_out = true; return -120.0f; }
    const auto &c = t.ch[ch_idx];
    float db = c.fader_db;
    bool vca_muted = false;
    for (uint32_t v = 0u; v < kVcaGroups; ++v) {
        if ((c.vca_mask & (1u << v)) != 0u) {
            db += t.vca[v].level_db;
            if (t.vca[v].mute && !t.vca[v].mute_override && !c.vca_mute_override) {
                vca_muted = true;
            }
        }
    }
    is_muted_out = c.mute || vca_muted;
    return std::clamp(db, -120.0f, 24.0f);
}

void BroadcastBusGraph::process_block_rt(const float *const *in_ch, uint32_t num_ch, uint32_t frames) noexcept {
    if (frames == 0u || frames > max_block_) return;
    const auto &t = slots_[active_idx_.load(std::memory_order_acquire)];

    /* 1. Zero all bus & partition accumulators */
    for (uint32_t m = 0u; m < kMainBusses; ++m) {
        std::memset(main_l_[m].data(), 0, frames * sizeof(float));
        std::memset(main_r_[m].data(), 0, frames * sizeof(float));
    }
    for (uint32_t s = 0u; s < kSubBusses; ++s) {
        std::memset(sub_l_[s].data(), 0, frames * sizeof(float));
        std::memset(sub_r_[s].data(), 0, frames * sizeof(float));
    }
    for (uint32_t a = 0u; a < kAuxBusses; ++a) std::memset(aux_buf_[a].data(), 0, frames * sizeof(float));
    for (uint32_t p = 0u; p <= kMixMinusBusses; ++p) {
        std::memset(part_l_[p].data(), 0, frames * sizeof(float));
        std::memset(part_r_[p].data(), 0, frames * sizeof(float));
    }
    for (uint32_t mx = 0u; mx < kMatrixBusses; ++mx) {
        std::memset(mat_l_[mx].data(), 0, frames * sizeof(float));
        std::memset(mat_r_[mx].data(), 0, frames * sizeof(float));
    }

    /* 2. Sum channels into Mains, Subs, Aux, and exact N-1 Mix-Minus Partitions */
    const uint32_t nch = std::min<uint32_t>(num_ch, GraphTopology::kGraphCh);
    for (uint32_t i = 0u; i < nch; ++i) {
        const float *src = (in_ch && in_ch[i]) ? in_ch[i] : nullptr;
        if (!src) continue;
        const auto &c = t.ch[i];
        bool muted = false;
        const float eff_db = effective_channel_gain_db(t, i, muted);
        const float g_fader = muted ? 0.0f : db_to_lin(eff_db);
        const float ang = (std::clamp(c.pan, -1.0f, 1.0f) + 1.0f) * 0.25f * kPi;
        const float gL = g_fader * std::cos(ang);
        const float gR = g_fader * std::sin(ang);

        /* Pre/Post Aux Sends */
        if (c.aux_mask != 0u) {
            for (uint32_t a = 0u; a < kAuxBusses; ++a) {
                if ((c.aux_mask & (1u << a)) == 0u) continue;
                const float g_aux = db_to_lin(c.aux_db[a]) * ((c.aux_tap == AuxTapPoint::PreFader) ? 1.0f : g_fader);
                float *dst = aux_buf_[a].data();
                for (uint32_t f = 0u; f < frames; ++f) dst[f] += src[f] * g_aux;
            }
        }

        if (muted || g_fader == 0.0f) continue;

        /* Mains 0..7 */
        if (c.main_mask != 0u) {
            for (uint32_t m = 0u; m < kMainBusses; ++m) {
                if ((c.main_mask & (1u << m)) == 0u) continue;
                float *dl = main_l_[m].data(), *dr = main_r_[m].data();
                for (uint32_t f = 0u; f < frames; ++f) {
                    dl[f] += src[f] * gL;
                    dr[f] += src[f] * gR;
                }
            }
        }

        /* Exact N-1 Partition Accumulation (Main 1 PGM):
         *   part 0 = unbound channels; part 1..16 = host/guest k.
         *   Mix-Minus k sums all partitions != k -> exact 0.0 (-inf dB <= -110 dBFS) of guest k! */
        if ((c.main_mask & 0x01u) != 0u) {
            const uint32_t pid = (c.mix_minus <= kMixMinusBusses) ? c.mix_minus : 0u;
            float *pl = part_l_[pid].data(), *pr = part_r_[pid].data();
            for (uint32_t f = 0u; f < frames; ++f) {
                pl[f] += src[f] * gL;
                pr[f] += src[f] * gR;
            }
        }

        /* Subs 0..15 */
        if (c.sub_mask != 0u) {
            for (uint32_t s = 0u; s < kSubBusses; ++s) {
                if ((c.sub_mask & (1u << s)) == 0u) continue;
                float *dl = sub_l_[s].data(), *dr = sub_r_[s].data();
                for (uint32_t f = 0u; f < frames; ++f) {
                    dl[f] += src[f] * gL;
                    dr[f] += src[f] * gR;
                }
            }
        }
    }

    /* 3. Build all 16 Mix-Minus (N-1) Busses from partitions (excluding partition mm+1) */
    for (uint32_t mm = 0u; mm < kMixMinusBusses; ++mm) {
        float *ml = mm_l_[mm].data(), *mr = mm_r_[mm].data();
        std::memset(ml, 0, frames * sizeof(float));
        std::memset(mr, 0, frames * sizeof(float));
        const uint32_t skip = mm + 1u;
        for (uint32_t p = 0u; p <= kMixMinusBusses; ++p) {
            if (p == skip) continue;
            const float *pl = part_l_[p].data(), *pr = part_r_[p].data();
            for (uint32_t f = 0u; f < frames; ++f) {
                ml[f] += pl[f];
                mr[f] += pr[f];
            }
        }
    }

    /* 4. Build 8 Output Matrices (from Mains + Subs) */
    for (uint32_t mx = 0u; mx < kMatrixBusses; ++mx) {
        float *dl = mat_l_[mx].data(), *dr = mat_r_[mx].data();
        for (uint32_t m = 0u; m < kMainBusses; ++m) {
            const auto &ms = t.mat_from_main[mx][m];
            if (!ms.on) continue;
            const float g = db_to_lin(ms.gain_db) * (ms.phase_inv ? -1.0f : 1.0f);
            const float *sl = main_l_[m].data(), *sr = main_r_[m].data();
            for (uint32_t f = 0u; f < frames; ++f) { dl[f] += sl[f] * g; dr[f] += sr[f] * g; }
        }
        for (uint32_t s = 0u; s < kSubBusses; ++s) {
            const auto &ms = t.mat_from_sub[mx][s];
            if (!ms.on) continue;
            const float g = db_to_lin(ms.gain_db) * (ms.phase_inv ? -1.0f : 1.0f);
            const float *sl = sub_l_[s].data(), *sr = sub_r_[s].data();
            for (uint32_t f = 0u; f < frames; ++f) { dl[f] += sl[f] * g; dr[f] += sr[f] * g; }
        }
    }

    /* 5. Independent EBU R128 + True-Peak metering on all 8 Main Busses */
    for (uint32_t m = 0u; m < kMainBusses; ++m) {
        main_r128_[m].process_stereo(main_l_[m].data(), main_r_[m].data(), frames, 0u);
        const auto st = main_r128_[m].snapshot();
        main_lufs_[m].store(st.momentary_lufs, std::memory_order_relaxed);
        main_tp_[m].store(st.true_peak_dbtp, std::memory_order_relaxed);
    }
}

} /* namespace daw::graph */
