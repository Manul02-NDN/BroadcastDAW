/*
 * #21 Automix64-DuganPro.cfx — Zero-Latency 64-Channel Gain-Sharing Automixer over CfxCrossTrackBus
 *                              (Constant Unity Noise-Sum Law: sum(g_k^2) == 1.0, Chairman Override)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 4u;

struct AutomixState {
    uint32_t sr = 48000u;
    float    power_ema = 0.0f;
    float    gain_cur  = 1.0f;
    float    gain_db   = 0.0f;
};

void ax_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(AutomixState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 100000u;
    r->reserved                 = 0u;
}
int  ax_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<AutomixState *>(p);
    std::memset(st, 0, sizeof(AutomixState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    st->gain_cur = 1.0f;
    return 0;
}
void ax_reset(void *p) { auto *st = static_cast<AutomixState *>(p); const uint32_t sr = st->sr; ax_init(p, sr, nullptr, 0u); }
uint32_t ax_lat(const void *, uint32_t) { return 0u; }

void ax_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<AutomixState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const uint32_t grp      = std::clamp(static_cast<uint32_t>(std::lround(gp(0u, 0.0f))), 0u, 3u);
    const float    weight   = std::clamp(gp(1u, 1.0f), 0.1f, 4.0f);
    const bool     chairman = (gp(2u, 0.0f) >= 0.5f);

    double sq = 0.0;
    for (uint32_t i = 0u; i < n; ++i) sq += static_cast<double>(ctx->inputs[0][i]) * static_cast<double>(ctx->inputs[0][i]);
    const float blk_pow = static_cast<float>(sq / static_cast<double>(n));
    st->power_ema = 0.5f * st->power_ema + 0.5f * (blk_pow * weight);

    float tgt_g = 1.0f;
    if (ctx->cross_track_bus != nullptr) {
        const uint32_t tid = ctx->track_index % CFX_MAX_BUS_TRACKS;
        constexpr float kFloor = 1e-7f;
        const float my_p = st->power_ema + kFloor;
        ctx->cross_track_bus->automix_track_power[grp][tid] = my_p;
        if (chairman && blk_pow > 1e-4f) {
            ctx->cross_track_bus->automix_chairman_active[grp] = 1.0f;
        }

        float sum_p = 0.0f;
        for (uint32_t t = 0u; t < CFX_MAX_BUS_TRACKS; ++t) {
            sum_p += ctx->cross_track_bus->automix_track_power[grp][t];
        }
        /* Constant Unity Noise-Power Law: g_k = sqrt(P_k / sum(P_i)) -> sum(g_k^2) == 1.0 (0.0 dB)! */
        tgt_g = (sum_p > 1e-12f) ? std::sqrt(std::clamp(my_p / sum_p, 0.0f, 1.0f)) : 1.0f;
        if (!chairman && ctx->cross_track_bus->automix_chairman_active[grp] > 0.5f) {
            tgt_g *= 0.25f; /* Chairman Override ducks panel by -12 dB */
        }
    }

    for (uint32_t i = 0u; i < n; ++i) {
        st->gain_cur += 0.08f * (tgt_g - st->gain_cur);
        for (uint32_t c = 0u; c < ch; ++c) ctx->outputs[c][i] = ctx->inputs[c][i] * st->gain_cur;
    }

    st->gain_db = (st->gain_cur > 1e-6f) ? (20.0f * std::log10(st->gain_cur)) : -120.0f;
    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 2u) {
        ctx->telemetry_out[0] = st->gain_db;
        ctx->telemetry_out[1] = st->gain_cur;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x21, 0x00, 0x01, 0x41, 0x55, 0x54, 0x4F, 0x4D, 0x49, 0x58, 0x36, 0x34, 0x00, 0x01, 0x21 },
    "Automix64-DuganPro",
    CFX_CAT_DYNAMICS | CFX_CAT_UTILITY,
    kNumParams,
    ax_mem_req, ax_init, ax_reset, ax_process, nullptr, ax_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
