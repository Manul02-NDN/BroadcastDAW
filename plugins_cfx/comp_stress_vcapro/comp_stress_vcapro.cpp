/*
 * #15 CompStress-VCAPro.cfx — 8-Style VCA Compressor (1.5:1..NUKE) + Dist 2/3 ADAA + SC Filter + Parallel Mix
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 10u;

struct CompStressState {
    uint32_t sr = 48000u;
    float    env = 0.0f;
    float    gr_db = 0.0f;
    float    sc_hp_z = 0.0f;
    float    x1[2]{}, F1_1[2]{};
};

inline float adaa_dist(float &x1, float &F1_1, float x, int mode, float amt) noexcept {
    if (mode <= 0 || amt <= 1e-4f) return x;
    /* Dist 2 = even tube harmonics (asymmetric bias); Dist 3 = odd tape/transformer saturation */
    const float g = 1.0f + amt * (mode == 1 ? 2.5f : 4.0f);
    const float bias = (mode == 1) ? (0.18f * amt) : 0.0f;
    if (bias > 0.0f && x1 == 0.0f && F1_1 == 0.0f) {
        x1 = bias;
        F1_1 = std::log(std::cosh(bias));
    }
    const float xd = x * g + bias;
    const float ax = std::fabs(xd);
    const float F1 = (ax > 12.0f) ? (ax - 0.69314718f) : std::log(std::cosh(xd));
    const float dx = xd - x1;
    const float y = (std::fabs(dx) > 1e-4f) ? ((F1 - F1_1) / dx) : std::tanh(0.5f * (xd + x1));
    x1 = xd; F1_1 = F1;
    return (y - std::tanh(bias)) / g;
}

void cs_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(CompStressState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 100000u;
    r->reserved                 = 0u;
}
int  cs_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<CompStressState *>(p);
    std::memset(p, 0, sizeof(CompStressState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}
void cs_reset(void *p) { auto *st = static_cast<CompStressState *>(p); const uint32_t sr = st->sr; cs_init(p, sr, nullptr, 0u); }
uint32_t cs_lat(const void *, uint32_t) { return 0u; }

void cs_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<CompStressState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float thr_db   = std::clamp(gp(0u, -16.0f), -60.0f, 0.0f);
    const float ratio    = std::clamp(gp(1u, 4.0f), 1.5f, 100.0f); /* >= 50 = NUKE brickwall */
    const float att_ms   = std::clamp(gp(2u, 5.0f), 0.1f, 100.0f);
    const float rel_ms   = std::clamp(gp(3u, 100.0f), 10.0f, 2000.0f);
    const int   style    = std::clamp(static_cast<int>(std::lround(gp(4u, 0.0f))), 0, 7);
    const int   dist_m   = std::clamp(static_cast<int>(std::lround(gp(5u, 0.0f))), 0, 2); /* 0=Off, 1=Dist2, 2=Dist3 */
    const float dist_amt = std::clamp(gp(6u, 0.4f), 0.0f, 1.0f);
    const float makeup   = std::pow(10.0f, std::clamp(gp(7u, 0.0f), -12.0f, 24.0f) * 0.05f);
    const float mix      = std::clamp(gp(8u, 1.0f), 0.0f, 1.0f);
    const bool  sc_hpf   = (gp(9u, 0.0f) >= 0.5f);

    const bool nuke = (ratio >= 50.0f);
    const float style_knee = (style == 2 || style == 4) ? 6.0f : (nuke ? 0.5f : 2.0f);
    const float att_c = 1.0f - std::exp(-1.0f / std::max(1.0f, (att_ms * 0.001f) * static_cast<float>(st->sr)));
    const float rel_c = 1.0f - std::exp(-1.0f / std::max(1.0f, (rel_ms * 0.001f) * static_cast<float>(st->sr)));

    for (uint32_t i = 0u; i < n; ++i) {
        float det = (ch >= 2u) ? std::max(std::fabs(ctx->inputs[0][i]), std::fabs(ctx->inputs[1][i]))
                               : std::fabs(ctx->inputs[0][i]);
        if (sc_hpf) {
            const float hp = det - st->sc_hp_z;
            st->sc_hp_z = 0.985f * st->sc_hp_z + 0.015f * det;
            det = std::fabs(hp);
        }
        st->env += ((det > st->env) ? att_c : rel_c) * (det - st->env);
        const float env_db = (st->env > 1e-6f) ? (20.0f * std::log10(st->env)) : -120.0f;

        float gr_db = 0.0f;
        const float over = env_db - thr_db;
        if (over > -style_knee * 0.5f) {
            const float eff_over = (over < style_knee * 0.5f)
                                       ? ((over + style_knee * 0.5f) * (over + style_knee * 0.5f) / (2.0f * style_knee))
                                       : over;
            gr_db = nuke ? (-eff_over * 0.99f) : (-eff_over * (1.0f - 1.0f / ratio));
        }
        st->gr_db = gr_db;
        const float g = std::pow(10.0f, gr_db * 0.05f) * makeup;

        for (uint32_t c = 0u; c < ch; ++c) {
            const float dry = ctx->inputs[c][i];
            float wet = dry * g;
            wet = adaa_dist(st->x1[c], st->F1_1[c], wet, dist_m, dist_amt);
            ctx->outputs[c][i] = dry * (1.0f - mix) + wet * mix;
        }
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 1u) {
        ctx->telemetry_out[0] = st->gr_db;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x15, 0x00, 0x01, 0x43, 0x4F, 0x4D, 0x50, 0x53, 0x54, 0x52, 0x45, 0x53, 0x53, 0x01, 0x15 },
    "CompStress-VCAPro",
    CFX_CAT_DYNAMICS | CFX_CAT_ANALOG,
    kNumParams,
    cs_mem_req, cs_init, cs_reset, cs_process, nullptr, cs_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
