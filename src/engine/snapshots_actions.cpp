/*
 * BroadcastDAW v4.7.0 — 128-Scene Snapshots (Morphing + Recall Safe) & Customizable Actions / GPI/O Implementation
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 */
#include "engine/snapshots_actions.hpp"
#include "core/crypto_primitives.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace daw::show {

/* ===================== 1. SnapshotManager ===================== */

SnapshotManager::SnapshotManager() : bank_(kMaxSnapshots) {
    for (auto &s : recall_safe_) s.store(false, std::memory_order_relaxed);
    prepare(48000u);
}

void SnapshotManager::prepare(uint32_t sample_rate) noexcept {
    sr_ = (sample_rate >= 8000u) ? sample_rate : 48000u;
    reset();
}

void SnapshotManager::reset() noexcept {
    morph_active_.store(false, std::memory_order_relaxed);
    morph_total_samples_ = 0u;
    morph_pos_samples_ = 0u;
}

void SnapshotManager::set_channel_recall_safe(uint32_t ch, bool safe) noexcept {
    if (ch < kSnapChannels) recall_safe_[ch].store(safe, std::memory_order_release);
}

bool SnapshotManager::channel_recall_safe(uint32_t ch) const noexcept {
    return (ch < kSnapChannels) ? recall_safe_[ch].load(std::memory_order_acquire) : false;
}

bool SnapshotManager::store_snapshot(uint32_t idx, const std::string &name, float default_glide_ms) {
    if (idx >= kMaxSnapshots) return false;
    ConsoleSnapshot &dst = bank_[idx];
    dst = live_;
    dst.used = true;
    dst.name = name.empty() ? ("Snapshot " + std::to_string(idx + 1u)) : name;
    dst.glide_ms = std::clamp(default_glide_ms, 0.0f, 5000.0f);
    active_idx_.store(idx, std::memory_order_relaxed);
    return true;
}

bool SnapshotManager::rename_snapshot(uint32_t idx, const std::string &name) {
    if (idx >= kMaxSnapshots || !bank_[idx].used) return false;
    bank_[idx].name = name;
    return true;
}

const ConsoleSnapshot &SnapshotManager::snapshot(uint32_t idx) const {
    static const ConsoleSnapshot kEmpty{};
    return (idx < kMaxSnapshots) ? bank_[idx] : kEmpty;
}

uint32_t SnapshotManager::used_count() const noexcept {
    uint32_t n = 0u;
    for (const auto &s : bank_) if (s.used) ++n;
    return n;
}

float SnapshotManager::db_to_lin(float db) noexcept {
    if (db <= -119.5f) return 0.0f;
    return std::pow(10.0f, db * 0.05f);
}

void SnapshotManager::apply_instant(const ConsoleSnapshot &src, uint32_t scope) noexcept {
    for (uint32_t c = 0u; c < kSnapChannels; ++c) {
        if (recall_safe_[c].load(std::memory_order_acquire)) continue;
        ChannelSnapState &d = live_.ch[c];
        const ChannelSnapState &s = src.ch[c];
        if ((scope & kScopeInput) != 0u)     { d.trim_db = s.trim_db; }
        if ((scope & kScopeEq) != 0u)        { d.eq_gain_db = s.eq_gain_db; d.eq_freq_hz = s.eq_freq_hz; }
        if ((scope & kScopeDynamics) != 0u)  { d.comp_on = s.comp_on; d.comp_thr = s.comp_thr; }
        if ((scope & kScopeChainFx) != 0u)   { d.fx_count = s.fx_count; }
        if ((scope & kScopeFaderMute) != 0u) { d.fader_db = s.fader_db; d.mute = s.mute; }
        if ((scope & kScopePanFormat) != 0u) { d.pan = s.pan; d.bus_fmt = s.bus_fmt; }
        if ((scope & kScopeSends) != 0u)     { d.aux_db = s.aux_db; }
        if ((scope & kScopeRouting) != 0u)   { d.main_mask = s.main_mask; }
        if ((scope & kScopeAfv) != 0u)       { d.afv_on = s.afv_on; d.afv_cam_mask = s.afv_cam_mask; }
    }
}

bool SnapshotManager::recall_snapshot(uint32_t idx, float override_glide_ms) {
    if (idx >= kMaxSnapshots || !bank_[idx].used) return false;
    const uint32_t scope = scope_mask_.load(std::memory_order_acquire);
    const float glide_ms = (override_glide_ms >= 0.0f) ? std::clamp(override_glide_ms, 0.0f, 5000.0f)
                                                       : bank_[idx].glide_ms;
    active_idx_.store(idx, std::memory_order_relaxed);

    if (glide_ms <= 0.01f) {
        morph_active_.store(false, std::memory_order_release);
        apply_instant(bank_[idx], scope);
        return true;
    }

    morph_from_ = live_;
    morph_to_   = bank_[idx];
    morph_scope_ = scope;
    morph_total_samples_ = std::max(1u, static_cast<uint32_t>((glide_ms * 0.001f) * static_cast<float>(sr_)));
    morph_pos_samples_   = 0u;

    /* Apply discrete non-interpolated parameters immediately on non-safe channels */
    for (uint32_t c = 0u; c < kSnapChannels; ++c) {
        if (recall_safe_[c].load(std::memory_order_acquire)) continue;
        ChannelSnapState &d = live_.ch[c];
        const ChannelSnapState &s = morph_to_.ch[c];
        if ((scope & kScopeDynamics) != 0u)  { d.comp_on = s.comp_on; d.comp_thr = s.comp_thr; }
        if ((scope & kScopeChainFx) != 0u)   { d.fx_count = s.fx_count; }
        if ((scope & kScopeFaderMute) != 0u) { d.mute = s.mute; }
        if ((scope & kScopePanFormat) != 0u) { d.bus_fmt = s.bus_fmt; }
        if ((scope & kScopeRouting) != 0u)   { d.main_mask = s.main_mask; }
        if ((scope & kScopeAfv) != 0u)       { d.afv_on = s.afv_on; d.afv_cam_mask = s.afv_cam_mask; }
    }

    morph_active_.store(true, std::memory_order_release);
    return true;
}

bool SnapshotManager::recall_prev() {
    const uint32_t cur = active_idx_.load(std::memory_order_relaxed);
    for (uint32_t step = 1u; step <= kMaxSnapshots; ++step) {
        const uint32_t idx = (cur + kMaxSnapshots - step) % kMaxSnapshots;
        if (bank_[idx].used) return recall_snapshot(idx);
    }
    return false;
}

bool SnapshotManager::recall_next() {
    const uint32_t cur = active_idx_.load(std::memory_order_relaxed);
    for (uint32_t step = 1u; step <= kMaxSnapshots; ++step) {
        const uint32_t idx = (cur + step) % kMaxSnapshots;
        if (bank_[idx].used) return recall_snapshot(idx);
    }
    return false;
}

void SnapshotManager::process_morph_rt(uint32_t frames, uint32_t trace_ch, float *out_fader_lin_curve) noexcept {
    if (!morph_active_.load(std::memory_order_acquire)) {
        if (out_fader_lin_curve != nullptr && trace_ch < kSnapChannels) {
            const float g = db_to_lin(live_.ch[trace_ch].fader_db);
            for (uint32_t i = 0u; i < frames; ++i) out_fader_lin_curve[i] = g;
        }
        return;
    }

    const uint32_t total = std::max(1u, morph_total_samples_);
    const uint32_t scope = morph_scope_;

    /* Sample-accurate linear gain curve trace for requested channel */
    if (out_fader_lin_curve != nullptr && trace_ch < kSnapChannels) {
        const bool safe = recall_safe_[trace_ch].load(std::memory_order_acquire);
        const bool do_fader = !safe && ((scope & kScopeFaderMute) != 0u);
        const float f0 = morph_from_.ch[trace_ch].fader_db;
        const float f1 = morph_to_.ch[trace_ch].fader_db;
        for (uint32_t i = 0u; i < frames; ++i) {
            const uint32_t p = std::min(total, morph_pos_samples_ + i + 1u);
            const float alpha = static_cast<float>(p) / static_cast<float>(total);
            const float db = do_fader ? (f0 + (f1 - f0) * alpha) : live_.ch[trace_ch].fader_db;
            out_fader_lin_curve[i] = db_to_lin(db);
        }
    }

    morph_pos_samples_ = std::min(total, morph_pos_samples_ + frames);
    const float alpha = static_cast<float>(morph_pos_samples_) / static_cast<float>(total);

    for (uint32_t c = 0u; c < kSnapChannels; ++c) {
        if (recall_safe_[c].load(std::memory_order_acquire)) continue;
        ChannelSnapState &d = live_.ch[c];
        const ChannelSnapState &a = morph_from_.ch[c];
        const ChannelSnapState &b = morph_to_.ch[c];

        if ((scope & kScopeInput) != 0u) {
            d.trim_db = a.trim_db + (b.trim_db - a.trim_db) * alpha;
        }
        if ((scope & kScopeFaderMute) != 0u) {
            d.fader_db = a.fader_db + (b.fader_db - a.fader_db) * alpha;
        }
        if ((scope & kScopePanFormat) != 0u) {
            d.pan = a.pan + (b.pan - a.pan) * alpha;
        }
        if ((scope & kScopeSends) != 0u) {
            for (uint32_t k = 0u; k < kSnapAuxSends; ++k) {
                d.aux_db[k] = a.aux_db[k] + (b.aux_db[k] - a.aux_db[k]) * alpha;
            }
        }
        if ((scope & kScopeEq) != 0u) {
            for (uint32_t e = 0u; e < kSnapEqBands; ++e) {
                d.eq_gain_db[e] = a.eq_gain_db[e] + (b.eq_gain_db[e] - a.eq_gain_db[e]) * alpha;
                d.eq_freq_hz[e] = a.eq_freq_hz[e] + (b.eq_freq_hz[e] - a.eq_freq_hz[e]) * alpha;
            }
        }
    }

    if (morph_pos_samples_ >= total) {
        morph_active_.store(false, std::memory_order_release);
    }
}

/* ===================== 2. ActionGpioEngine ===================== */

ActionGpioEngine::ActionGpioEngine() {
    for (uint32_t i = 0u; i < kMaxActionMacros; ++i) {
        macros_[i].name = "Action " + std::to_string(i + 1u);
    }
}

void ActionGpioEngine::set_macro(uint32_t slot, const ActionMacro &m) {
    if (slot >= kMaxActionMacros) return;
    macros_[slot] = m;
    if (macros_[slot].step_count > kMaxStepsPerMacro) {
        macros_[slot].step_count = static_cast<uint8_t>(kMaxStepsPerMacro);
    }
}

ActionMacro ActionGpioEngine::macro(uint32_t slot) const {
    return (slot < kMaxActionMacros) ? macros_[slot] : ActionMacro{};
}

uint32_t ActionGpioEngine::execute_macro(uint32_t slot, const ExecCallback &cb) {
    if (slot >= kMaxActionMacros || !cb) return 0u;
    const ActionMacro &m = macros_[slot];
    uint32_t ran = 0u;
    for (uint8_t i = 0u; i < m.step_count && i < kMaxStepsPerMacro; ++i) {
        if (m.steps[i].kind != ActionCmdKind::None) {
            cb(m.steps[i]);
            ++ran;
        }
    }
    return ran;
}

uint32_t ActionGpioEngine::trigger_gpi(uint32_t gpi_pin, const ExecCallback &cb) {
    if (gpi_pin >= kGpioPins || !cb) return 0u;
    uint32_t total_steps = 0u;
    for (uint32_t s = 0u; s < kMaxActionMacros; ++s) {
        if (macros_[s].gpi_pin == static_cast<int8_t>(gpi_pin)) {
            total_steps += execute_macro(s, cb);
        }
    }
    return total_steps;
}

void ActionGpioEngine::sign_gpi_packet(GpiUdpPacket &pkt, const std::string &secret) {
    std::memset(pkt.hmac8, 0, sizeof(pkt.hmac8));
    if (secret.empty()) return;
    const auto mac = chrono::crypto::hmac_sha256(secret.data(), secret.size(), &pkt, 16u);
    std::memcpy(pkt.hmac8, mac.data(), 8u);
}

bool ActionGpioEngine::verify_gpi_packet(const GpiUdpPacket &pkt, const std::string &secret) {
    if (pkt.magic != 0x49504743u || pkt.pin >= kGpioPins) return false;
    if (secret.empty()) return true;
    const auto mac = chrono::crypto::hmac_sha256(secret.data(), secret.size(), &pkt, 16u);
    return chrono::crypto::ct_memeq(pkt.hmac8, mac.data(), 8u);
}

void ActionGpioEngine::update_gpo_rt(bool studio_mic_live, bool on_air, bool recording, bool any_solo) noexcept {
    uint32_t m = gpo_mask_.load(std::memory_order_relaxed) & ~0x0Fu;
    if (studio_mic_live) m |= (1u << 0u); /* GPO 1: Mic-Live Tally */
    if (on_air)          m |= (1u << 1u); /* GPO 2: ON AIR Tally */
    if (recording)       m |= (1u << 2u); /* GPO 3: REC Tally */
    if (any_solo)        m |= (1u << 3u); /* GPO 4: SOLO Tally */
    gpo_mask_.store(m, std::memory_order_release);
}

void ActionGpioEngine::set_gpo_pin(uint32_t pin, bool high) noexcept {
    if (pin >= kGpioPins) return;
    uint32_t cur = gpo_mask_.load(std::memory_order_acquire);
    for (;;) {
        const uint32_t next = high ? (cur | (1u << pin)) : (cur & ~(1u << pin));
        if (gpo_mask_.compare_exchange_weak(cur, next, std::memory_order_acq_rel)) break;
    }
}

bool ActionGpioEngine::gpo_pin(uint32_t pin) const noexcept {
    if (pin >= kGpioPins) return false;
    return (gpo_mask_.load(std::memory_order_acquire) & (1u << pin)) != 0u;
}

} /* namespace daw::show */
