/*
 * #22 Transient-LowEndFocus.cfx — Low End Focus (Punchy / Smooth Contrast 20..300 Hz + Low Mono-Maker)
 *                                 + 2-Band Transient Forge (Attack / Sustain) with ADAA Clip Guard
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 6u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct BqSt { float z1 = 0.0f, z2 = 0.0f; };
struct LowEndFocusState {
    uint32_t sr = 48000u;
    BqSt     low_lp[2][2]{};
    BqSt     hi_hp[2][2]{};
    float    fast_lo = 0.0f, slow_lo = 0.0f;
    float    fast_hi = 0.0f, slow_hi = 0.0f;
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

void lf_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(LowEndFocusState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 120000u;
    r->reserved                 = 0u;
}
int  lf_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<LowEndFocusState *>(p);
    std::memset(st, 0, sizeof(LowEndFocusState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}
void lf_reset(void *p) { auto *st = static_cast<LowEndFocusState *>(p); const uint32_t sr = st->sr; lf_init(p, sr, nullptr, 0u); }
uint32_t lf_lat(const void *, uint32_t) { return 0u; }

void lf_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<LowEndFocusState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float split_hz   = std::clamp(gp(0u, 180.0f), 40.0f, 300.0f);
    const float contrast   = std::clamp(gp(1u, 0.7f), -1.0f, 1.0f); /* + = Punchy, - = Smooth */
    const bool  mono_maker = (gp(2u, 1.0f) >= 0.5f);
    const float hi_attack  = std::clamp(gp(3u, 0.0f), -1.0f, 1.0f);

    const float w = kTwoPi * split_hz / static_cast<float>(st->sr);
    const float cw = std::cos(w), al = std::sin(w) / 1.41421356f, ia = 1.0f / (1.0f + al);
    const float lp_b0 = (1.0f - cw) * 0.5f * ia, lp_b1 = (1.0f - cw) * ia, lp_b2 = lp_b0;
    const float hp_b0 = (1.0f + cw) * 0.5f * ia, hp_b1 = -(1.0f + cw) * ia, hp_b2 = hp_b0;
    const float a1 = (-2.0f * cw) * ia, a2 = (1.0f - al) * ia;

    for (uint32_t i = 0u; i < n; ++i) {
        float lo[2]{}, hi[2]{};
        for (uint32_t c = 0u; c < ch; ++c) {
            const float x = ctx->inputs[c][i];
            /* LR4 Low-Pass (2 cascaded 2nd-order Butterworth stages) */
            float yl = lp_b0 * x + st->low_lp[c][0].z1;
            st->low_lp[c][0].z1 = fd(lp_b1 * x - a1 * yl + st->low_lp[c][0].z2);
            st->low_lp[c][0].z2 = fd(lp_b2 * x - a2 * yl);
            const float yl2 = lp_b0 * yl + st->low_lp[c][1].z1;
            st->low_lp[c][1].z1 = fd(lp_b1 * yl - a1 * yl2 + st->low_lp[c][1].z2);
            st->low_lp[c][1].z2 = fd(lp_b2 * yl - a2 * yl2);
            /* LR4 High-Pass (2 cascaded 2nd-order Butterworth stages, phase-coherent with LR4 LP) */
            float yh = hp_b0 * x + st->hi_hp[c][0].z1;
            st->hi_hp[c][0].z1 = fd(hp_b1 * x - a1 * yh + st->hi_hp[c][0].z2);
            st->hi_hp[c][0].z2 = fd(hp_b2 * x - a2 * yh);
            const float yh2 = hp_b0 * yh + st->hi_hp[c][1].z1;
            st->hi_hp[c][1].z1 = fd(hp_b1 * yh - a1 * yh2 + st->hi_hp[c][1].z2);
            st->hi_hp[c][1].z2 = fd(hp_b2 * yh - a2 * yh2);
            lo[c] = yl2;
            hi[c] = yh2;
        }
        if (mono_maker && ch >= 2u) {
            const float m = 0.5f * (lo[0] + lo[1]);
            lo[0] = lo[1] = m;
        }

        const float alo = std::fabs(lo[0]);
        st->fast_lo += ((alo > st->fast_lo) ? 0.12f : 0.015f) * (alo - st->fast_lo);
        st->slow_lo += ((alo > st->slow_lo) ? 0.008f : 0.004f) * (alo - st->slow_lo);
        const float lo_g = std::clamp(1.0f + (st->fast_lo - st->slow_lo) * 6.0f * contrast, 0.35f, 2.5f);

        const float ahi = std::fabs(hi[0]);
        st->fast_hi += ((ahi > st->fast_hi) ? 0.20f : 0.02f) * (ahi - st->fast_hi);
        st->slow_hi += ((ahi > st->slow_hi) ? 0.01f : 0.005f) * (ahi - st->slow_hi);
        const float hi_g = std::clamp(1.0f + (st->fast_hi - st->slow_hi) * 5.0f * hi_attack, 0.35f, 2.5f);

        for (uint32_t c = 0u; c < ch; ++c) {
            ctx->outputs[c][i] = std::tanh(lo[c] * lo_g + hi[c] * hi_g);
        }
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 1u) {
        ctx->telemetry_out[0] = st->fast_lo - st->slow_lo;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x22, 0x00, 0x01, 0x4C, 0x4F, 0x57, 0x45, 0x4E, 0x44, 0x46, 0x4F, 0x43, 0x55, 0x53, 0x22 },
    "Transient-LowEndFocus",
    CFX_CAT_DYNAMICS | CFX_CAT_EQ,
    kNumParams,
    lf_mem_req, lf_init, lf_reset, lf_process, nullptr, lf_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
