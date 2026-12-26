/*
 * #06 APIVision-PunchStrip.cfx — American 2520 Op-Amp (Unison-CSPL2 + ADAA)
 *                                + 550L Proportional-Q 4-Band EQ + 225L Comp (Old FB / New FF + Thrust)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 10u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct BqSt { float z1 = 0.0f, z2 = 0.0f; };
struct ApiVisionState {
    uint32_t sr = 48000u;
    float    x1[2]{}, F1_1[2]{};
    BqSt     eq[2][4]{};
    float    comp_env = 0.0f, fb_prev = 0.0f, thrust_z = 0.0f, gr_db = 0.0f;
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

/* Authentic 550L Proportional-Q: Q narrows monotonically as |gain_db| increases! */
float proportional_q(float gain_db) noexcept {
    return 0.55f + 0.22f * std::fabs(gain_db); /* +3 dB -> Q=1.21, +12 dB -> Q=3.19 */
}

void run_bell(BqSt &s, float *buf, uint32_t n, float f, float db, float q, uint32_t sr) noexcept {
    if (std::fabs(db) < 0.05f) return;
    const float w0 = kTwoPi * std::clamp(f, 30.0f, 0.45f * sr) / static_cast<float>(sr);
    const float cw = std::cos(w0), sw = std::sin(w0);
    const float A = std::pow(10.0f, std::clamp(db, -15.0f, 15.0f) / 40.0f);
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

void av_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(ApiVisionState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 120000u;
    r->reserved                 = 0u;
}
int  av_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<ApiVisionState *>(p);
    std::memset(st, 0, sizeof(ApiVisionState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}
void av_reset(void *p) { auto *st = static_cast<ApiVisionState *>(p); const uint32_t sr = st->sr; av_init(p, sr, nullptr, 0u); }
uint32_t av_lat(const void *, uint32_t) { return 0u; }

void av_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<ApiVisionState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float pre_db  = std::clamp(gp(0u, 0.0f), -12.0f, 30.0f);
    const float drv2520 = std::clamp(gp(1u, 0.25f), 0.0f, 1.0f);
    const float eq_db[4] = { gp(2u, 0.0f), gp(3u, 0.0f), gp(4u, 0.0f), gp(5u, 0.0f) };
    const float comp_thr = std::clamp(gp(6u, -12.0f), -48.0f, 0.0f);
    const float ratio    = std::clamp(gp(7u, 4.0f), 1.0f, 20.0f);
    const bool  old_fb   = (gp(8u, 0.0f) >= 0.5f); /* Old Feed-Back vs New Feed-Forward */
    const bool  thrust   = (gp(9u, 1.0f) >= 0.5f); /* Thrust HF-tilt SC filter */

    if (ctx->unison != nullptr) {
        ctx->unison->impedance_ohm     = 1500.0f;
        ctx->unison->transformer_drive = drv2520;
        ctx->unison->preamp_gain_db    = pre_db;
        ctx->unison->auto_gain_comp_db = -pre_db;
    }

    const float pre_lin  = std::pow(10.0f, pre_db * 0.05f);
    const float comp_lin = std::pow(10.0f, -pre_db * 0.05f);
    const float g2520 = 1.0f + drv2520 * 2.2f;

    for (uint32_t c = 0u; c < ch; ++c) {
        for (uint32_t i = 0u; i < n; ++i) {
            const float xd = ctx->inputs[c][i] * pre_lin * g2520;
            const float ax = std::fabs(xd);
            const float F1 = (ax > 12.0f) ? (ax - 0.69314718f) : std::log(std::cosh(xd));
            const float dx = xd - st->x1[c];
            const float y = (std::fabs(dx) > 1e-4f) ? ((F1 - st->F1_1[c]) / dx) : std::tanh(0.5f * (xd + st->x1[c]));
            st->x1[c] = xd; st->F1_1[c] = F1;
            ctx->outputs[c][i] = (y / g2520) * comp_lin;
        }
    }

    /* 550L 4-Band Proportional-Q EQ */
    static constexpr float kF[4] = { 100.0f, 800.0f, 3000.0f, 10000.0f };
    for (uint32_t c = 0u; c < ch; ++c) {
        for (uint32_t b = 0u; b < 4u; ++b) {
            run_bell(st->eq[c][b], ctx->outputs[c], n, kF[b], eq_db[b], proportional_q(eq_db[b]), st->sr);
        }
    }

    /* 225L Compressor (Old FB / New FF + Thrust SC) */
    const float att_c = 1.0f - std::exp(-1.0f / (static_cast<float>(st->sr) * 0.004f));
    const float rel_c = 1.0f - std::exp(-1.0f / (static_cast<float>(st->sr) * 0.100f));
    for (uint32_t i = 0u; i < n; ++i) {
        float det_in = old_fb ? st->fb_prev : ctx->outputs[0][i];
        if (thrust) {
            const float hp = det_in - st->thrust_z;
            st->thrust_z = 0.92f * st->thrust_z + 0.08f * det_in;
            det_in = 0.35f * det_in + 0.65f * hp;
        }
        const float det = std::fabs(det_in);
        st->comp_env += ((det > st->comp_env) ? att_c : rel_c) * (det - st->comp_env);
        const float env_db = (st->comp_env > 1e-6f) ? (20.0f * std::log10(st->comp_env)) : -120.0f;
        const float over = std::max(0.0f, env_db - comp_thr);
        st->gr_db = -over * (1.0f - 1.0f / ratio);
        const float g = std::pow(10.0f, st->gr_db * 0.05f);
        for (uint32_t c = 0u; c < ch; ++c) ctx->outputs[c][i] *= g;
        st->fb_prev = ctx->outputs[0][i];
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 3u) {
        ctx->telemetry_out[0] = st->gr_db;
        ctx->telemetry_out[1] = proportional_q(eq_db[1]);
        ctx->telemetry_out[2] = -pre_db;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x06, 0x00, 0x01, 0x41, 0x50, 0x49, 0x56, 0x49, 0x53, 0x49, 0x4F, 0x4E, 0x00, 0x01, 0x06 },
    "APIVision-PunchStrip",
    CFX_CAT_EQ | CFX_CAT_DYNAMICS | CFX_CAT_ANALOG,
    kNumParams,
    av_mem_req, av_init, av_reset, av_process, nullptr, av_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
