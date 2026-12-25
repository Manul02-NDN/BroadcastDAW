/*
 * #11 SplitEsser-BreathControl.cfx — Dual-Band Relative-Threshold De-Esser (S/Z + Sh/Ch)
 *                                    + Unvoiced Breath Detector & Level Controller
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 8u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct BqSt { float z1 = 0.0f, z2 = 0.0f; };
struct SplitEsserState {
    uint32_t sr = 48000u;
    BqSt     body_lp{}, sz_bp{}, sh_bp{};
    BqSt     sz_cut[2]{}, sh_cut[2]{};
    float    sz_gr_db = 0.0f, sh_gr_db = 0.0f, breath_gain = 1.0f;
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

void apply_bell(BqSt &s, float *buf, uint32_t n, float freq, float db, float q, uint32_t sr) noexcept {
    if (std::fabs(db) < 0.1f) return;
    const float w0 = kTwoPi * std::clamp(freq, 500.0f, 0.45f * sr) / static_cast<float>(sr);
    const float cw = std::cos(w0), sw = std::sin(w0);
    const float A = std::pow(10.0f, std::clamp(db, -24.0f, 0.0f) / 40.0f);
    const float al = sw / (2.0f * q);
    const float ia0 = 1.0f / (1.0f + al / A);
    const float b0 = (1.0f + al * A) * ia0, b1 = (-2.0f * cw) * ia0, b2 = (1.0f - al * A) * ia0;
    const float a1 = (-2.0f * cw) * ia0, a2 = (1.0f - al / A) * ia0;
    for (uint32_t i = 0u; i < n; ++i) {
        const float x = buf[i];
        const float y = b0 * x + s.z1;
        s.z1 = fd(b1 * x - a1 * y + s.z2);
        s.z2 = fd(b2 * x - a2 * y);
        buf[i] = y;
    }
}

void se_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(SplitEsserState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 120000u;
    r->reserved                 = 0u;
}
int  se_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<SplitEsserState *>(p);
    std::memset(st, 0, sizeof(SplitEsserState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    st->breath_gain = 1.0f;
    return 0;
}
void se_reset(void *p) { auto *st = static_cast<SplitEsserState *>(p); const uint32_t sr = st->sr; se_init(p, sr, nullptr, 0u); }
uint32_t se_lat(const void *, uint32_t) { return 0u; }

void se_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<SplitEsserState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float sz_freq     = std::clamp(gp(0u, 7000.0f), 4500.0f, 10000.0f);
    const float sh_freq     = std::clamp(gp(1u, 3500.0f), 2200.0f, 4800.0f);
    const float rel_sens    = std::clamp(gp(2u, 0.7f), 0.0f, 1.0f);
    const float max_gr_db   = std::clamp(gp(3u, -15.0f), -24.0f, 0.0f);
    const float breath_db   = std::clamp(gp(4u, -18.0f), -36.0f, 0.0f);
    const bool  breath_en   = (gp(5u, 1.0f) >= 0.5f);

    /* Measure vocal body (< 1800 Hz), S/Z band, Sh/Ch band & ZCR (unvoiced breath detector) */
    const float wb = kTwoPi * 1500.0f / static_cast<float>(st->sr);
    const float cwb = std::cos(wb), alb = std::sin(wb) / 1.414f, iab = 1.0f / (1.0f + alb);
    const float lb0 = (1.0f - cwb) * 0.5f * iab, lb1 = (1.0f - cwb) * iab, lb2 = lb0;
    const float la1 = (-2.0f * cwb) * iab, la2 = (1.0f - alb) * iab;

    const float ws = kTwoPi * sz_freq / static_cast<float>(st->sr);
    const float cws = std::cos(ws), als = std::sin(ws) / 2.5f, ias = 1.0f / (1.0f + als);
    const float sb0 = als * ias, sb2 = -als * ias, sa1 = (-2.0f * cws) * ias, sa2 = (1.0f - als) * ias;

    const float wh = kTwoPi * sh_freq / static_cast<float>(st->sr);
    const float cwh = std::cos(wh), alh = std::sin(wh) / 2.5f, iah = 1.0f / (1.0f + alh);
    const float hb0 = alh * iah, hb2 = -alh * iah, ha1 = (-2.0f * cwh) * iah, ha2 = (1.0f - alh) * iah;

    double e_body = 0.0, e_sz = 0.0, e_sh = 0.0, e_tot = 0.0;
    uint32_t zc = 0u;
    for (uint32_t i = 0u; i < n; ++i) {
        const float x = ctx->inputs[0][i];
        e_tot += static_cast<double>(x) * static_cast<double>(x);
        if (i > 0u && ((ctx->inputs[0][i - 1u] <= 0.0f && x > 0.0f) || (ctx->inputs[0][i - 1u] >= 0.0f && x < 0.0f))) ++zc;

        const float yb = lb0 * x + st->body_lp.z1;
        st->body_lp.z1 = fd(lb1 * x - la1 * yb + st->body_lp.z2);
        st->body_lp.z2 = fd(lb2 * x - la2 * yb);
        e_body += static_cast<double>(yb) * static_cast<double>(yb);

        const float ys = sb0 * x + st->sz_bp.z1;
        st->sz_bp.z1 = fd(-sa1 * ys + st->sz_bp.z2);
        st->sz_bp.z2 = fd(sb2 * x - sa2 * ys);
        e_sz += static_cast<double>(ys) * static_cast<double>(ys);

        const float yh = hb0 * x + st->sh_bp.z1;
        st->sh_bp.z1 = fd(-ha1 * yh + st->sh_bp.z2);
        st->sh_bp.z2 = fd(hb2 * x - ha2 * yh);
        e_sh += static_cast<double>(yh) * static_cast<double>(yh);
    }

    const float rms_tot  = static_cast<float>(std::sqrt(e_tot / static_cast<double>(n)));
    const float rms_body = static_cast<float>(std::sqrt(e_body / static_cast<double>(n))) + 1e-6f;
    const float rms_sz   = static_cast<float>(std::sqrt(e_sz / static_cast<double>(n)));
    const float rms_sh   = static_cast<float>(std::sqrt(e_sh / static_cast<double>(n)));

    /* Relative-to-vocal-level sibilance detection (level-invariant from -30 dBFS to 0 dBFS!) */
    const float sz_ratio = rms_sz / (rms_body + rms_tot * 0.15f);
    const float sh_ratio = rms_sh / (rms_body + rms_tot * 0.15f);
    const float thr_ratio = 0.85f - 0.55f * rel_sens;

    const float tgt_sz = (rms_tot > 1e-4f && sz_ratio > thr_ratio)
                             ? std::clamp(max_gr_db * std::min(1.0f, (sz_ratio - thr_ratio) * 2.5f), max_gr_db, 0.0f) : 0.0f;
    const float tgt_sh = (rms_tot > 1e-4f && sh_ratio > thr_ratio)
                             ? std::clamp(max_gr_db * std::min(1.0f, (sh_ratio - thr_ratio) * 2.5f), max_gr_db, 0.0f) : 0.0f;
    st->sz_gr_db += 0.45f * (tgt_sz - st->sz_gr_db);
    st->sh_gr_db += 0.45f * (tgt_sh - st->sh_gr_db);

    /* Unvoiced Breath detector: mid-low RMS noise with high ZCR (> 1800 Hz) and weak pitched body */
    const float zcr_hz = (static_cast<float>(zc) * 0.5f) * static_cast<float>(st->sr) / static_cast<float>(n);
    const bool is_breath = breath_en && (rms_tot > 1e-4f) && (zcr_hz > 1800.0f) &&
                           (rms_body < rms_tot * 0.55f) && (sz_ratio < 2.2f);
    const float tgt_bg = is_breath ? std::pow(10.0f, breath_db * 0.05f) : 1.0f;

    for (uint32_t c = 0u; c < ch; ++c) {
        std::memcpy(ctx->outputs[c], ctx->inputs[c], n * sizeof(float));
        apply_bell(st->sz_cut[c], ctx->outputs[c], n, sz_freq, st->sz_gr_db, 2.2f, st->sr);
        apply_bell(st->sh_cut[c], ctx->outputs[c], n, sh_freq, st->sh_gr_db, 2.2f, st->sr);
    }
    for (uint32_t i = 0u; i < n; ++i) {
        st->breath_gain += 0.015f * (tgt_bg - st->breath_gain);
        for (uint32_t c = 0u; c < ch; ++c) ctx->outputs[c][i] *= st->breath_gain;
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 3u) {
        ctx->telemetry_out[0] = st->sz_gr_db;
        ctx->telemetry_out[1] = st->sh_gr_db;
        ctx->telemetry_out[2] = (st->breath_gain > 1e-6f) ? (20.0f * std::log10(st->breath_gain)) : -120.0f;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x11, 0x00, 0x01, 0x53, 0x50, 0x4C, 0x49, 0x54, 0x45, 0x53, 0x53, 0x45, 0x52, 0x01, 0x11 },
    "SplitEsser-BreathControl",
    CFX_CAT_DYNAMICS | CFX_CAT_SPECTRAL,
    kNumParams,
    se_mem_req, se_init, se_reset, se_process, nullptr, se_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
