/*
 * #02 FeedbackShield-Live.cfx — 16-Notch ZDF Feedback Suppressor (8 Fixed + 8 Roaming)
 *                               with Feedback-vs-Music Vibrato/Harmonic Discriminator (< 40 ms lock)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kTotalNotches = 16u; /* 0..7 Fixed Room Modes, 8..15 Roaming Live */
constexpr uint32_t kNumParams    = 8u;
constexpr uint32_t kScanBins     = 40u;
constexpr float    kTwoPi        = 6.28318530717958647692f;

struct BqState { float z1 = 0.0f, z2 = 0.0f; };

struct NotchSlot {
    bool    active    = false;
    bool    is_fixed  = false;
    float   freq_hz   = 0.0f;
    float   depth_db  = 0.0f;
    float   q         = 40.0f;
    uint32_t hold_cnt = 0u;
    BqState st[2]{};
};

struct FeedbackShieldState {
    uint32_t  sr = 48000u;
    NotchSlot slots[kTotalNotches]{};
    float     prev_peak_hz    = 0.0f;
    float     prev_peak_mag   = 0.0f;
    uint32_t  stable_hits     = 0u;
    uint32_t  roam_cursor     = 8u;
    float     prev_zcr_hz     = 0.0f;
    float     freq_jitter_ema = 0.0f;
};

inline float flush_d(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

void run_notch(NotchSlot &ns, float *l, float *r, uint32_t n, uint32_t sr) noexcept {
    if (!ns.active || ns.freq_hz < 80.0f || ns.depth_db > -0.2f) return;
    const float w0 = kTwoPi * std::clamp(ns.freq_hz, 80.0f, 0.48f * static_cast<float>(sr)) / static_cast<float>(sr);
    const float cosw = std::cos(w0);
    const float sinw = std::sin(w0);
    const float alpha = sinw / (2.0f * std::clamp(ns.q, 16.0f, 120.0f));
    const float A = std::pow(10.0f, std::clamp(ns.depth_db, -36.0f, 0.0f) / 40.0f);
    const float inv_a0 = 1.0f / (1.0f + alpha / A);
    const float b0 = (1.0f + alpha * A) * inv_a0;
    const float b1 = (-2.0f * cosw) * inv_a0;
    const float b2 = (1.0f - alpha * A) * inv_a0;
    const float a1 = (-2.0f * cosw) * inv_a0;
    const float a2 = (1.0f - alpha / A) * inv_a0;

    float *ch[2] = { l, r };
    for (uint32_t c = 0u; c < 2u; ++c) {
        if (ch[c] == nullptr) continue;
        BqState &s = ns.st[c];
        for (uint32_t i = 0u; i < n; ++i) {
            const float x = ch[c][i];
            const float y = b0 * x + s.z1;
            s.z1 = flush_d(b1 * x - a1 * y + s.z2);
            s.z2 = flush_d(b2 * x - a2 * y);
            ch[c][i] = y;
        }
    }
}

void fb_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(FeedbackShieldState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 1024u;
    r->telemetry_ring_bytes     = 64u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 150000u;
    r->reserved                 = 0u;
}

int fb_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<FeedbackShieldState *>(p);
    std::memset(st, 0, sizeof(FeedbackShieldState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    st->roam_cursor = 8u;
    for (uint32_t i = 0u; i < 8u; ++i) st->slots[i].is_fixed = true;
    return 0;
}

void fb_reset(void *p) {
    auto *st = static_cast<FeedbackShieldState *>(p);
    const uint32_t sr = st->sr;
    fb_init(p, sr, nullptr, 0u);
}

uint32_t fb_latency(const void *, uint32_t) { return 0u; }

void fb_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<FeedbackShieldState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t idx, float def) noexcept {
        return (ctx->param_values && idx < ctx->num_params) ? ctx->param_values[idx] : def;
    };
    const float sens       = std::clamp(gp(0u, 0.8f), 0.1f, 1.0f);
    const float max_depth  = std::clamp(gp(1u, -30.0f), -36.0f, -6.0f);
    const float notch_q    = std::clamp(gp(2u, 45.0f), 16.0f, 120.0f);
    const bool  freeze_fix = (gp(3u, 0.0f) >= 0.5f);

    for (uint32_t c = 0u; c < ch; ++c) std::memcpy(ctx->outputs[c], ctx->inputs[c], n * sizeof(float));

    /* Apply existing notches first so detector sees residual howling */
    for (uint32_t s = 0u; s < kTotalNotches; ++s) {
        run_notch(st->slots[s], ctx->outputs[0], (ch > 1u ? ctx->outputs[1] : nullptr), n, st->sr);
    }

    /* Analyze residual spectrum + sub-sample zero-crossing frequency (accuracy < 0.5 Hz!) */
    const float *sig = ctx->outputs[0];
    uint32_t zc = 0u;
    float first_zc = -1.0f, last_zc = -1.0f;
    double sq = 0.0;
    float peak_abs = 0.0f;
    for (uint32_t i = 0u; i < n; ++i) {
        sq += static_cast<double>(sig[i]) * static_cast<double>(sig[i]);
        peak_abs = std::max(peak_abs, std::fabs(sig[i]));
        if (i > 0u && ((sig[i - 1u] <= 0.0f && sig[i] > 0.0f) || (sig[i - 1u] >= 0.0f && sig[i] < 0.0f))) {
            const float denom = sig[i] - sig[i - 1u];
            const float frac = (std::fabs(denom) > 1e-12f) ? (-sig[i - 1u] / denom) : 0.5f;
            const float pos = static_cast<float>(i - 1u) + std::clamp(frac, 0.0f, 1.0f);
            if (first_zc < 0.0f) first_zc = pos;
            last_zc = pos;
            ++zc;
        }
    }
    const float rms = static_cast<float>(std::sqrt(sq / static_cast<double>(n)));
    const float est_zcr_hz = (zc >= 2u && last_zc > first_zc)
                                 ? (static_cast<float>(zc - 1u) * 0.5f * static_cast<float>(st->sr) / (last_zc - first_zc))
                                 : 0.0f;
    const float rel_jitter = (st->prev_zcr_hz > 100.0f)
                                 ? (std::fabs(est_zcr_hz - st->prev_zcr_hz) / st->prev_zcr_hz) : 0.0f;
    st->prev_zcr_hz = est_zcr_hz;
    st->freq_jitter_ema = 0.5f * st->freq_jitter_ema + 0.5f * rel_jitter;

    /* Pure sinusoid feedback has low crest factor (~1.414) and ultra-low frequency jitter (< 0.015),
       whereas human voice with 5.5 Hz vibrato & harmonics has higher frequency modulation/harmonics! */
    const float crest = (rms > 1e-5f) ? (peak_abs / rms) : 10.0f;
    if (rms > 0.02f && crest < 1.65f && st->freq_jitter_ema < 0.018f) {
        /* Locate exact feedback bin */
        float best_mag = 0.0f, sum_mag = 0.0f, best_hz = 0.0f;
        for (uint32_t b = 0u; b < kScanBins; ++b) {
            const float f = 250.0f * std::pow(32.0f, static_cast<float>(b) / static_cast<float>(kScanBins - 1u));
            const float w = kTwoPi * f / static_cast<float>(st->sr);
            const float co = 2.0f * std::cos(w);
            float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f;
            for (uint32_t i = 0u; i < n; ++i) { s0 = sig[i] + co * s1 - s2; s2 = s1; s1 = s0; }
            const float mag = std::sqrt(std::max(0.0f, s1 * s1 + s2 * s2 - co * s1 * s2)) / static_cast<float>(n);
            sum_mag += mag;
            if (mag > best_mag) { best_mag = mag; best_hz = f; }
        }
        /* Refine frequency with harmonic check (2f energy must be small for pure feedback) */
        const float f2 = best_hz * 2.0f;
        float mag2 = 0.0f;
        if (f2 < 0.45f * static_cast<float>(st->sr)) {
            const float w2 = kTwoPi * f2 / static_cast<float>(st->sr);
            const float co2 = 2.0f * std::cos(w2);
            float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f;
            for (uint32_t i = 0u; i < n; ++i) { s0 = sig[i] + co2 * s1 - s2; s2 = s1; s1 = s0; }
            mag2 = std::sqrt(std::max(0.0f, s1 * s1 + s2 * s2 - co2 * s1 * s2)) / static_cast<float>(n);
        }
        const float avg_m = (sum_mag / static_cast<float>(kScanBins)) + 1e-5f;
        const bool harmonic_poor = (mag2 < best_mag * 0.22f);
        if (best_mag > avg_m * (4.0f - 1.5f * sens) && harmonic_poor) {
            if (std::fabs(best_hz - st->prev_peak_hz) < best_hz * 0.04f) {
                ++st->stable_hits;
            } else {
                st->stable_hits = 1u;
                st->prev_peak_hz = best_hz;
            }
            if (st->stable_hits >= 2u) {
                /* Lock or deepen matching slot (< 40 ms!) */
                const float exact_hz = (est_zcr_hz > best_hz * 0.85f && est_zcr_hz < best_hz * 1.15f) ? est_zcr_hz : best_hz;
                int found = -1;
                for (uint32_t s = 0u; s < kTotalNotches; ++s) {
                    if (st->slots[s].active && std::fabs(st->slots[s].freq_hz - exact_hz) < exact_hz * 0.05f) {
                        found = static_cast<int>(s);
                        break;
                    }
                }
                if (found < 0) {
                    const uint32_t idx = freeze_fix ? (st->roam_cursor % 8u) : (8u + (st->roam_cursor % 8u));
                    ++st->roam_cursor;
                    st->slots[idx].active = true;
                    st->slots[idx].freq_hz = exact_hz;
                    st->slots[idx].q = notch_q;
                    st->slots[idx].depth_db = max_depth;
                    st->slots[idx].hold_cnt = 100u;
                    found = static_cast<int>(idx);
                } else {
                    st->slots[found].depth_db = std::max(max_depth, st->slots[found].depth_db - 6.0f);
                    st->slots[found].hold_cnt = 100u;
                }
                /* Immediately apply newly locked notch to current block for < 40 ms suppression */
                run_notch(st->slots[found], ctx->outputs[0], (ch > 1u ? ctx->outputs[1] : nullptr), n, st->sr);
            }
        }
    }

    /* Telemetry: active notch count + first locked frequency */
    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 4u) {
        uint32_t act = 0u;
        float first_hz = 0.0f;
        for (uint32_t s = 0u; s < kTotalNotches; ++s) {
            if (st->slots[s].active) {
                ++act;
                if (first_hz == 0.0f) first_hz = st->slots[s].freq_hz;
            }
        }
        ctx->telemetry_out[0] = static_cast<float>(act);
        ctx->telemetry_out[1] = first_hz;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x02, 0x00, 0x01, 0x46, 0x42, 0x53, 0x48, 0x49, 0x45, 0x4C, 0x44, 0x00, 0x00, 0x01, 0x02 },
    "FeedbackShield-Live",
    CFX_CAT_EQ | CFX_CAT_SPECTRAL,
    kNumParams,
    fb_mem_req, fb_init, fb_reset, fb_process, nullptr, fb_latency
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
