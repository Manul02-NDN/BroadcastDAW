/*
 * #38 Dimension-Chorus2290.cfx — Dimension SDD-320 (Modes 1..4, Anti-Phase Mono-Safe BBD)
 *                                + Dynamic Chorus 2290 (Attack-Ducked Depth) + 6-Voice BBD Ensemble
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 6u;
constexpr uint32_t kBufSize   = 4096u;
constexpr uint32_t kBufMask   = kBufSize - 1u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct DimChorusState {
    uint32_t sr = 48000u;
    float    buf[2][kBufSize]{};
    uint32_t wpos = 0u;
    float    lfo_ph = 0.0f;
    float    ens_ph[6]{};
    float    dyn_env = 0.0f;
};

static float read_frac(const float *b, float pos) noexcept {
    float p = pos;
    while (p < 0.0f) p += static_cast<float>(kBufSize);
    while (p >= static_cast<float>(kBufSize)) p -= static_cast<float>(kBufSize);
    const uint32_t i0 = static_cast<uint32_t>(p) & kBufMask;
    const uint32_t i1 = (i0 + 1u) & kBufMask;
    const float f = p - std::floor(p);
    return b[i0] + f * (b[i1] - b[i0]);
}

inline float tri_lfo(float ph) noexcept {
    const float x = ph - std::floor(ph);
    return (x < 0.5f) ? (4.0f * x - 1.0f) : (3.0f - 4.0f * x);
}

void dc2_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(DimChorusState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 130000u;
    r->reserved                 = 0u;
}

int dc2_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<DimChorusState *>(p);
    std::memset(st, 0, sizeof(DimChorusState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    for (int v = 0; v < 6; ++v) st->ens_ph[v] = static_cast<float>(v) / 6.0f;
    return 0;
}

void dc2_reset(void *p) { auto *st = static_cast<DimChorusState *>(p); const uint32_t sr = st->sr; dc2_init(p, sr, nullptr, 0u); }
uint32_t dc2_lat(const void *, uint32_t) { return 0u; }

void dc2_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<DimChorusState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const int   topo     = std::clamp(static_cast<int>(std::lround(gp(0u, 0.0f))), 0, 2); /* 0=Dim320, 1=2290, 2=Ensemble6 */
    const int   dim_mode = std::clamp(static_cast<int>(std::lround(gp(1u, 3.0f))), 1, 4); /* SDD-320 Mode 1..4 */
    const float rate_hz  = std::clamp(gp(2u, 0.55f), 0.1f, 6.0f);
    const float depth    = std::clamp(gp(3u, 0.65f), 0.0f, 1.0f);
    const float duck_amt = std::clamp(gp(4u, 0.40f), 0.0f, 1.0f);
    const float mix      = std::clamp(gp(5u, 0.60f), 0.0f, 1.0f);

    const float fs = static_cast<float>(st->sr);
    const float dim_rate = 0.25f + 0.12f * static_cast<float>(dim_mode);
    const float eff_rate = (topo == 0) ? dim_rate : rate_hz;

    for (uint32_t i = 0u; i < n; ++i) {
        const float in_l = ctx->inputs[0][i];
        const float in_r = (ch > 1u) ? ctx->inputs[1][i] : in_l;
        const float mono = 0.5f * (in_l + in_r);
        st->buf[0][st->wpos & kBufMask] = in_l;
        st->buf[1][st->wpos & kBufMask] = in_r;

        st->lfo_ph += eff_rate / fs;
        if (st->lfo_ph >= 1.0f) st->lfo_ph -= 1.0f;

        const float am = std::fabs(mono);
        st->dyn_env += ((am > st->dyn_env) ? 0.06f : 0.0015f) * (am - st->dyn_env);
        const float dyn_scale = (topo == 1) ? (1.0f / (1.0f + st->dyn_env * 12.0f * duck_amt)) : 1.0f;

        const float base = static_cast<float>(st->wpos);
        float side_wet = 0.0f;
        if (topo == 0) {
            /* Dimension SDD-320: dual anti-phase BBD lines injected strictly as +/- Side -> 0.0 dB mono loss! */
            const float tri = tri_lfo(st->lfo_ph);
            const float d_ms = 5.5f + 1.5f * static_cast<float>(dim_mode);
            const float mod  = (1.4f + 0.6f * static_cast<float>(dim_mode)) * depth * tri;
            const float tap1 = read_frac(st->buf[0], base - (d_ms + mod) * 0.001f * fs);
            const float tap2 = read_frac(st->buf[1], base - (d_ms - mod) * 0.001f * fs);
            side_wet = 0.5f * (tap1 + tap2) * mix * 0.70f;
        } else if (topo == 1) {
            /* Dynamic Chorus 2290: ducked stereo chorus (anti-phase wet -> mono-safe) */
            const float s = std::sin(kTwoPi * st->lfo_ph);
            const float d1 = (8.0f + 3.5f * depth * dyn_scale * s) * 0.001f * fs;
            const float d2 = (12.0f - 3.5f * depth * dyn_scale * s) * 0.001f * fs;
            side_wet = 0.5f * (read_frac(st->buf[0], base - d1) + read_frac(st->buf[1], base - d2)) * mix * 0.65f;
        } else {
            /* 6-Voice BBD Ensemble */
            float acc = 0.0f;
            for (int v = 0; v < 6; ++v) {
                st->ens_ph[v] += (eff_rate * (0.7f + 0.15f * static_cast<float>(v))) / fs;
                if (st->ens_ph[v] >= 1.0f) st->ens_ph[v] -= 1.0f;
                const float dv = (6.0f + 2.0f * static_cast<float>(v) + 2.5f * depth * std::sin(kTwoPi * st->ens_ph[v])) * 0.001f * fs;
                acc += read_frac(st->buf[v & 1], base - dv) * ((v & 1) ? -0.25f : 0.25f);
            }
            side_wet = acc * mix;
        }

        ctx->outputs[0][i] = in_l + side_wet;
        if (ch > 1u) ctx->outputs[1][i] = in_r - side_wet;
        ++st->wpos;
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 1u) {
        ctx->telemetry_out[0] = st->lfo_ph;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x38, 0x00, 0x01, 0x44, 0x49, 0x4D, 0x43, 0x48, 0x4F, 0x52, 0x32, 0x32, 0x39, 0x30, 0x38 },
    "Dimension-Chorus2290",
    CFX_CAT_SPATIAL | CFX_CAT_ANALOG,
    kNumParams,
    dc2_mem_req, dc2_init, dc2_reset, dc2_process, nullptr, dc2_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
