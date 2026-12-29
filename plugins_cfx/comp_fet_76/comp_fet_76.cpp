/*
 * #17 CompFET-76RevSuite.cfx — Ultra-Fast Feedback FET Compressor (20..800 us Attack)
 *                              Rev A (Bluestripe) / Rev E (Blackface) + All-Buttons-In (SLAM)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 8u;

struct CompFetState {
    uint32_t sr = 48000u;
    float    env = 0.0f;
    float    fb_prev = 0.0f;
    float    gr_db = 0.0f;
    float    x1[2]{}, F1_1[2]{};
};

void cf_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(CompFetState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 100000u;
    r->reserved                 = 0u;
}
int  cf_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<CompFetState *>(p);
    std::memset(p, 0, sizeof(CompFetState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}
void cf_reset(void *p) { auto *st = static_cast<CompFetState *>(p); const uint32_t sr = st->sr; cf_init(p, sr, nullptr, 0u); }
uint32_t cf_lat(const void *, uint32_t) { return 0u; }

void cf_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<CompFetState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float in_db    = std::clamp(gp(0u, 0.0f), -24.0f, 36.0f);
    const float out_db   = std::clamp(gp(1u, 0.0f), -24.0f, 24.0f);
    const float att_us   = std::clamp(gp(2u, 100.0f), 20.0f, 800.0f);
    const float rel_ms   = std::clamp(gp(3u, 150.0f), 50.0f, 1100.0f);
    const int   ratio_id = std::clamp(static_cast<int>(std::lround(gp(4u, 0.0f))), 0, 4); /* 0:4,1:8,2:12,3:20,4:ALL-IN */
    const bool  rev_a    = (gp(5u, 0.0f) < 0.5f); /* 0=Rev A Bluestripe, 1=Rev E Blackface */
    const float mix      = std::clamp(gp(6u, 1.0f), 0.0f, 1.0f);

    static constexpr float kRatios[5] = { 4.0f, 8.0f, 12.0f, 20.0f, 24.0f };
    const bool all_buttons = (ratio_id == 4);
    const float ratio = kRatios[ratio_id];
    const float thr_db = all_buttons ? -28.0f : -18.0f;

    const float in_lin  = std::pow(10.0f, in_db * 0.05f);
    const float out_lin = std::pow(10.0f, out_db * 0.05f);
    const float att_c   = 1.0f - std::exp(-1.0f / std::max(1.0f, (att_us * 1e-6f) * static_cast<float>(st->sr)));
    const float rel_c   = 1.0f - std::exp(-1.0f / std::max(1.0f, (rel_ms * 1e-3f) * static_cast<float>(st->sr)));
    const float drv     = (rev_a ? 0.45f : 0.18f) + (all_buttons ? 0.55f : 0.0f);

    for (uint32_t i = 0u; i < n; ++i) {
        /* Feedback topology: detector reads previous compressed output */
        const float det = std::max(std::fabs(st->fb_prev), std::fabs(ctx->inputs[0][i] * in_lin) * 0.5f);
        st->env += ((det > st->env) ? att_c : rel_c) * (det - st->env);
        const float env_db = (st->env > 1e-6f) ? (20.0f * std::log10(st->env)) : -120.0f;
        const float over = std::max(0.0f, env_db - thr_db);
        st->gr_db = -over * (1.0f - 1.0f / ratio);
        const float g = std::pow(10.0f, st->gr_db * 0.05f);

        for (uint32_t c = 0u; c < ch; ++c) {
            const float dry = ctx->inputs[c][i];
            const float driven = dry * in_lin * g;
            if (c == 0u) st->fb_prev = driven;

            /* Class-A FET/Transformer output saturation (ADAA) */
            const float sg = 1.0f + drv * 2.5f;
            const float bias = rev_a ? (0.08f * drv) : 0.0f;
            if (bias > 0.0f && st->x1[c] == 0.0f && st->F1_1[c] == 0.0f) {
                st->x1[c] = bias;
                st->F1_1[c] = std::log(std::cosh(bias));
            }
            const float xd = driven * sg + bias;
            const float ax = std::fabs(xd);
            const float F1 = (ax > 12.0f) ? (ax - 0.69314718f) : std::log(std::cosh(xd));
            const float dx = xd - st->x1[c];
            const float y = (std::fabs(dx) > 1e-4f) ? ((F1 - st->F1_1[c]) / dx) : std::tanh(0.5f * (xd + st->x1[c]));
            st->x1[c] = xd; st->F1_1[c] = F1;
            const float wet = ((y - std::tanh(bias)) / sg) * out_lin;
            ctx->outputs[c][i] = dry * (1.0f - mix) + wet * mix;
        }
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 2u) {
        ctx->telemetry_out[0] = st->gr_db;
        ctx->telemetry_out[1] = all_buttons ? 1.0f : 0.0f;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x17, 0x00, 0x01, 0x43, 0x4F, 0x4D, 0x50, 0x46, 0x45, 0x54, 0x37, 0x36, 0x00, 0x01, 0x17 },
    "CompFET-76RevSuite",
    CFX_CAT_DYNAMICS | CFX_CAT_ANALOG,
    kNumParams,
    cf_mem_req, cf_init, cf_reset, cf_process, nullptr, cf_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
