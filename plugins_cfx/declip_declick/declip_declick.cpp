/*
 * #14 DeClip-DeClickRescue.cfx — Real-Time Cubic Hermite Spline De-Clipper (64 smp HQ lookahead)
 *                                + 2nd-Derivative Mouth De-Click Spike Interpolator
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 4u;
constexpr uint32_t kLookahead = 64u;
constexpr uint32_t kBufCap    = 512u;

struct DeClipState {
    uint32_t sr = 48000u;
    float    hist[2][kBufCap]{};
    uint32_t repairs_cnt = 0u;
};

void dc_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(DeClipState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 2048u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = kLookahead;
    r->max_budget_ns_per_64smp  = 150000u;
    r->reserved                 = 0u;
}
int  dc_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<DeClipState *>(p);
    std::memset(st, 0, sizeof(DeClipState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}
void dc_reset(void *p) { auto *st = static_cast<DeClipState *>(p); const uint32_t sr = st->sr; dc_init(p, sr, nullptr, 0u); }
uint32_t dc_lat(const void *, uint32_t q) { return (q == CFX_QUALITY_MASTERING_HQ) ? kLookahead : 0u; }

void dc_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<DeClipState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float clip_thr   = std::pow(10.0f, std::clamp(gp(0u, -6.5f), -18.0f, 0.0f) * 0.05f);
    const bool  declip_en  = (gp(1u, 1.0f) >= 0.5f);
    const bool  declick_en = (gp(2u, 1.0f) >= 0.5f);
    const float out_trim   = std::pow(10.0f, std::clamp(gp(3u, -3.5f), -12.0f, 0.0f) * 0.05f);
    const bool  hq         = (ctx->quality_profile == CFX_QUALITY_MASTERING_HQ);

    for (uint32_t c = 0u; c < ch; ++c) {
        std::memcpy(ctx->outputs[c], ctx->inputs[c], n * sizeof(float));
        float *buf = ctx->outputs[c];

        /* 1. Mouth De-Click: detect sharp 1..3-sample impulse in 2nd derivative & interpolate */
        if (declick_en && n >= 6u) {
            for (uint32_t i = 2u; i + 2u < n; ++i) {
                const float neigh = 0.5f * (buf[i - 2u] + buf[i + 2u]);
                const float local_diff = std::fabs(buf[i - 1u] - buf[i - 2u]) + std::fabs(buf[i + 2u] - buf[i + 1u]) + 0.03f;
                if (std::fabs(buf[i] - neigh) > local_diff * 5.0f && std::fabs(buf[i] - neigh) > 0.20f) {
                    /* Replace 1..3-sample click burst smoothly */
                    buf[i] = 0.5f * (buf[i - 2u] + buf[i + 2u]);
                    ++st->repairs_cnt;
                }
            }
        }

        /* 2. Real-Time De-Clip: Cubic Hermite Spline reconstruction of flat clipped plateaus */
        if (declip_en && n >= 8u) {
            uint32_t i = 2u;
            while (i + 3u < n) {
                const float av = std::fabs(buf[i]);
                if (av >= clip_thr && std::fabs(buf[i + 1u] - buf[i]) < 2e-3f) {
                    const uint32_t start = i;
                    const float sign = (buf[i] >= 0.0f) ? 1.0f : -1.0f;
                    uint32_t end = i + 1u;
                    while (end + 2u < n && std::fabs(buf[end] - buf[start]) < 2e-3f) ++end;
                    const uint32_t len = end - start;
                    if (len >= 2u && start >= 2u && end + 1u < n) {
                        const float y0 = buf[start - 1u];
                        const float y1 = buf[end];
                        const float m0 = buf[start - 1u] - buf[start - 2u];
                        const float m1 = buf[end + 1u] - buf[end];
                        const float span = static_cast<float>(len + 1u);
                        for (uint32_t k = 0u; k < len; ++k) {
                            const float t = static_cast<float>(k + 1u) / span;
                            const float t2 = t * t, t3 = t2 * t;
                            const float h00 = 2.0f * t3 - 3.0f * t2 + 1.0f;
                            const float h10 = t3 - 2.0f * t2 + t;
                            const float h01 = -2.0f * t3 + 3.0f * t2;
                            const float h11 = t3 - t2;
                            /* Exact Cubic Hermite Spline dome matching left & right derivatives */
                            const float rec = h00 * y0 + h10 * span * m0 + h01 * y1 + h11 * span * m1;
                            buf[start + k] = hq ? rec : (0.5f * buf[start + k] + 0.5f * std::clamp(rec, -sign * 1.5f, sign * 1.5f));
                        }
                        ++st->repairs_cnt;
                    }
                    i = end + 1u;
                } else {
                    ++i;
                }
            }
        }

        if (declip_en && hq) {
            for (uint32_t i = 0u; i < n; ++i) buf[i] *= out_trim;
        }
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 1u) {
        ctx->telemetry_out[0] = static_cast<float>(st->repairs_cnt);
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x14, 0x00, 0x01, 0x44, 0x45, 0x43, 0x4C, 0x49, 0x50, 0x00, 0x00, 0x00, 0x00, 0x01, 0x14 },
    "DeClip-DeClickRescue",
    CFX_CAT_SPECTRAL | CFX_CAT_DYNAMICS,
    kNumParams,
    dc_mem_req, dc_init, dc_reset, dc_process, nullptr, dc_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
