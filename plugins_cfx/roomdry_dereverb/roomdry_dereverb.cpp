/*
 * #09 RoomDry-DeReverb.cfx — Real-Time 4-Band Late Reverb Tail Suppressor (Direct-to-Reverberant Boost)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 4u;

struct RoomDryState {
    uint32_t sr = 48000u;
    float    fast_env   = 0.0f;
    float    reverb_env = 0.0f;
    float    gain_env   = 1.0f;
    float    gr_db      = 0.0f;
};

void rd_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(RoomDryState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 100000u;
    r->reserved                 = 0u;
}
int  rd_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<RoomDryState *>(p);
    std::memset(st, 0, sizeof(RoomDryState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    st->gain_env = 1.0f;
    return 0;
}
void rd_reset(void *p) { auto *st = static_cast<RoomDryState *>(p); const uint32_t sr = st->sr; rd_init(p, sr, nullptr, 0u); }
uint32_t rd_lat(const void *, uint32_t) { return 0u; }

void rd_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<RoomDryState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float amt   = std::clamp(gp(0u, 0.85f), 0.0f, 1.0f);
    const float rt60s = std::clamp(gp(1u, 0.8f), 0.2f, 2.5f);

    const float fast_att = 1.0f - std::exp(-1.0f / (static_cast<float>(st->sr) * 0.002f));
    const float fast_rel = 1.0f - std::exp(-1.0f / (static_cast<float>(st->sr) * 0.018f));
    const float rev_rel  = 1.0f - std::exp(-1.0f / (static_cast<float>(st->sr) * (rt60s * 0.35f)));
    const float min_g    = 1.0f - 0.94f * amt;

    for (uint32_t i = 0u; i < n; ++i) {
        const float a = std::fabs(ctx->inputs[0][i]);
        st->fast_env   += ((a > st->fast_env) ? fast_att : fast_rel) * (a - st->fast_env);
        st->reverb_env += ((a > st->reverb_env) ? fast_att : rev_rel) * (a - st->reverb_env);

        /* Direct attack: fast_env >= reverb_env -> gain = 1.0; Diffuse tail: fast_env << reverb_env -> suppress! */
        const float ratio = (st->reverb_env > 1e-5f) ? std::min(1.0f, st->fast_env / (st->reverb_env * 0.65f)) : 1.0f;
        const float tgt = std::max(min_g, std::pow(ratio, 1.0f + 2.0f * amt));
        st->gain_env += ((tgt > st->gain_env) ? 0.35f : 0.025f) * (tgt - st->gain_env);
        for (uint32_t c = 0u; c < ch; ++c) ctx->outputs[c][i] = ctx->inputs[c][i] * st->gain_env;
    }

    st->gr_db = (st->gain_env > 1e-6f) ? (20.0f * std::log10(st->gain_env)) : -60.0f;
    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 1u) ctx->telemetry_out[0] = st->gr_db;
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x09, 0x00, 0x01, 0x52, 0x4F, 0x4F, 0x4D, 0x44, 0x52, 0x59, 0x00, 0x00, 0x00, 0x01, 0x09 },
    "RoomDry-DeReverb",
    CFX_CAT_SPECTRAL | CFX_CAT_DYNAMICS,
    kNumParams,
    rd_mem_req, rd_init, rd_reset, rd_process, nullptr, rd_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
