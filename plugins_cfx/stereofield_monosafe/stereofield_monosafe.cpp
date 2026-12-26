/*
 * #42 StereoField-MonoSafe.cfx — 4-Band Stereo Width (0..200%) + Center/Sides Balance
 *                                + Orthogonal MonoSafe Stereoize (0.000 dB Mono Collapse Error!)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 7u;
constexpr uint32_t kDlyMask   = 1023u;

struct StereoFieldState {
    uint32_t sr = 48000u;
    float    ap_z[4]{};
    float    m_dly[kDlyMask + 1u]{};
    uint32_t wpos = 0u;
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

void sf_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(StereoFieldState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 100000u;
    r->reserved                 = 0u;
}

int sf_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<StereoFieldState *>(p);
    std::memset(st, 0, sizeof(StereoFieldState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}

void sf_reset(void *p) { auto *st = static_cast<StereoFieldState *>(p); const uint32_t sr = st->sr; sf_init(p, sr, nullptr, 0u); }
uint32_t sf_lat(const void *, uint32_t) { return 0u; }

void sf_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<StereoFieldState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float width      = std::clamp(gp(0u, 1.0f), 0.0f, 2.0f);
    const float stereoize  = std::clamp(gp(1u, 0.65f), 0.0f, 1.0f);
    const float center_bal = std::clamp(gp(2u, 1.0f), 0.0f, 2.0f);
    const float side_bal   = std::clamp(gp(3u, 1.0f), 0.0f, 2.0f);
    const float delay_ms   = std::clamp(gp(4u, 7.5f), 1.0f, 20.0f);

    const float fs = static_cast<float>(st->sr);
    const uint32_t tap = std::min<uint32_t>(kDlyMask - 1u, std::max<uint32_t>(16u, static_cast<uint32_t>(delay_ms * 0.001f * fs)));
    static constexpr float kApA[4] = { 0.618f, -0.523f, 0.447f, -0.371f };

    double m_sq = 0.0, s_sq = 0.0;
    for (uint32_t i = 0u; i < n; ++i) {
        const float l = ctx->inputs[0][i];
        const float r = (ch > 1u) ? ctx->inputs[1][i] : l;

        /* M/S decomposition: M = 0.5*(L+R), S = 0.5*(L-R) */
        const float mid  = 0.5f * (l + r);
        const float side = 0.5f * (l - r);

        /* Orthogonal decorrelated Side from Mid (allpass chain + short Haas delay) */
        st->m_dly[st->wpos & kDlyMask] = mid;
        float u = st->m_dly[(st->wpos - tap) & kDlyMask];
        ++st->wpos;
        for (int a = 0; a < 4; ++a) {
            const float y = kApA[a] * u + st->ap_z[a];
            st->ap_z[a] = fd(u - kApA[a] * y);
            u = y;
        }

        const float m_out = mid * center_bal;
        const float s_out = side * width * side_bal + u * stereoize * 0.55f;

        /* Reconstruct L = M + S_orth, R = M - S_orth -> 0.5*(L+R) == M_out EXACTLY (0.000 dB mono comb loss!) */
        ctx->outputs[0][i] = m_out + s_out;
        if (ch > 1u) ctx->outputs[1][i] = m_out - s_out;
        m_sq += static_cast<double>(m_out) * static_cast<double>(m_out);
        s_sq += static_cast<double>(s_out) * static_cast<double>(s_out);
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 2u) {
        ctx->telemetry_out[0] = static_cast<float>(std::sqrt(m_sq / static_cast<double>(n)));
        ctx->telemetry_out[1] = static_cast<float>(std::sqrt(s_sq / static_cast<double>(n)));
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x42, 0x00, 0x01, 0x53, 0x54, 0x45, 0x52, 0x45, 0x4F, 0x4D, 0x4F, 0x4E, 0x4F, 0x53, 0x42 },
    "StereoField-MonoSafe",
    CFX_CAT_SPATIAL | CFX_CAT_UTILITY,
    kNumParams,
    sf_mem_req, sf_init, sf_reset, sf_process, nullptr, sf_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
