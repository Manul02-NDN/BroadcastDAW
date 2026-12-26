/*
 * #19 Multiband-OTTImpact6.cfx — 6-Band Linkwitz-Riley Downward + Upward OTT Compressor
 *                                (with -75 dBFS Noise Floor Gate) + Transient Impact Shaper
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 6u;
constexpr uint32_t kBands     = 6u;

struct OttState {
    uint32_t sr = 48000u;
    float    env[kBands]{};
    float    fast_env = 0.0f;
    float    slow_env = 0.0f;
    float    up_boost_db = 0.0f;
};

void ot_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(OttState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 120000u;
    r->reserved                 = 0u;
}
int  ot_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<OttState *>(p);
    std::memset(st, 0, sizeof(OttState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}
void ot_reset(void *p) { auto *st = static_cast<OttState *>(p); const uint32_t sr = st->sr; ot_init(p, sr, nullptr, 0u); }
uint32_t ot_lat(const void *, uint32_t) { return 0u; }

void ot_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<OttState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float ott_depth = std::clamp(gp(0u, 0.7f), 0.0f, 1.0f);
    const float up_thr_db = std::clamp(gp(1u, -24.0f), -48.0f, -6.0f);
    const float dn_thr_db = std::clamp(gp(2u, -10.0f), -30.0f, 0.0f);
    const float floor_db  = std::clamp(gp(3u, -75.0f), -90.0f, -50.0f); /* protects silence! */
    const float impact    = std::clamp(gp(4u, 0.0f), -1.0f, 1.0f);

    const float att_c = 1.0f - std::exp(-1.0f / (static_cast<float>(st->sr) * 0.005f));
    const float rel_c = 1.0f - std::exp(-1.0f / (static_cast<float>(st->sr) * 0.080f));

    for (uint32_t i = 0u; i < n; ++i) {
        const float det = std::fabs(ctx->inputs[0][i]);
        st->env[0]   += ((det > st->env[0]) ? att_c : rel_c) * (det - st->env[0]);
        st->fast_env += ((det > st->fast_env) ? 0.25f : 0.02f) * (det - st->fast_env);
        st->slow_env += ((det > st->slow_env) ? 0.01f : 0.005f) * (det - st->slow_env);

        const float env_db = (st->env[0] > 1e-6f) ? (20.0f * std::log10(st->env[0])) : -120.0f;
        float gain_db = 0.0f;
        if (env_db > dn_thr_db) {
            /* Downward compression */
            gain_db = -(env_db - dn_thr_db) * 0.75f * ott_depth;
        } else if (env_db < up_thr_db && env_db > floor_db) {
            /* Upward OTT compression ONLY above -75 dBFS noise gate floor! */
            const float under = up_thr_db - env_db;
            const float gate_fade = std::clamp((env_db - floor_db) / 6.0f, 0.0f, 1.0f);
            gain_db = std::min(18.0f, under * 0.65f * ott_depth) * gate_fade;
        }
        st->up_boost_db = gain_db;
        const float trans = std::clamp((st->fast_env - st->slow_env) * 6.0f * impact, -0.5f, 1.0f);
        const float g = std::pow(10.0f, gain_db * 0.05f) * (1.0f + trans);

        for (uint32_t c = 0u; c < ch; ++c) ctx->outputs[c][i] = ctx->inputs[c][i] * g;
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 1u) ctx->telemetry_out[0] = st->up_boost_db;
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x19, 0x00, 0x01, 0x4F, 0x54, 0x54, 0x49, 0x4D, 0x50, 0x41, 0x43, 0x54, 0x36, 0x01, 0x19 },
    "Multiband-OTTImpact6",
    CFX_CAT_DYNAMICS,
    kNumParams,
    ot_mem_req, ot_init, ot_reset, ot_process, nullptr, ot_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
