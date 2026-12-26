/*
 * #36 SubHarmonic-BassForge.cfx — Zero-Latency Phase-Coherent Subharmonic Generator (-1 Oct & -2 Oct)
 *                                 with Punch/Sustain Envelope, 24 Hz 4th-Order ZDF Infrasonic Guard & Drive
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

struct SubHarmState {
    uint32_t sr = 48000u;
    BqSt     det_bp{};
    BqSt     sub1_lp[2]{};
    BqSt     sub2_lp{};
    BqSt     guard_hp[2][2]{};
    float    prev_det = 0.0f;
    int      div1 = 1;
    int      div2 = 1;
    int      zc_cnt = 0;
    float    env_fast = 0.0f, env_slow = 0.0f;
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

inline float run_bq(BqSt &s, float x, float b0, float b1, float b2, float a1, float a2) noexcept {
    const float y = b0 * x + s.z1;
    s.z1 = fd(b1 * x - a1 * y + s.z2);
    s.z2 = fd(b2 * x - a2 * y);
    return y;
}

void sh_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(SubHarmState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 120000u;
    r->reserved                 = 0u;
}

int sh_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<SubHarmState *>(p);
    std::memset(st, 0, sizeof(SubHarmState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    st->div1 = 1;
    st->div2 = 1;
    return 0;
}

void sh_reset(void *p) { auto *st = static_cast<SubHarmState *>(p); const uint32_t sr = st->sr; sh_init(p, sr, nullptr, 0u); }
uint32_t sh_lat(const void *, uint32_t) { return 0u; }

void sh_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<SubHarmState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float sub1_amt   = std::clamp(gp(0u, 0.70f), 0.0f, 1.5f);
    const float sub2_amt   = std::clamp(gp(1u, 0.20f), 0.0f, 1.5f);
    const float det_hz     = std::clamp(gp(2u, 90.0f), 45.0f, 140.0f);
    const float punch      = std::clamp(gp(3u, 0.5f), 0.0f, 1.0f);
    const float guard_hz   = std::clamp(gp(4u, 24.0f), 18.0f, 40.0f);
    const float drive      = std::clamp(gp(5u, 0.15f), 0.0f, 1.0f);

    const float fs = static_cast<float>(st->sr);

    /* Detector bandpass around det_hz */
    const float wd = kTwoPi * det_hz / fs;
    const float cwd = std::cos(wd), ald = std::sin(wd) / (2.0f * 1.1f), iad = 1.0f / (1.0f + ald);
    const float db0 = ald * iad, db1 = 0.0f, db2 = -ald * iad;
    const float da1 = (-2.0f * cwd) * iad, da2 = (1.0f - ald) * iad;

    /* Smooth LPF for -1 Oct sine shaping (~0.7 * det_hz) */
    const float w1 = kTwoPi * (0.72f * det_hz) / fs;
    const float cw1 = std::cos(w1), al1 = std::sin(w1) / 1.41421356f, ia1 = 1.0f / (1.0f + al1);
    const float l1b0 = (1.0f - cw1) * 0.5f * ia1, l1b1 = (1.0f - cw1) * ia1, l1b2 = l1b0;
    const float l1a1 = (-2.0f * cw1) * ia1, l1a2 = (1.0f - al1) * ia1;

    /* Smooth LPF for -2 Oct */
    const float w2 = kTwoPi * (0.38f * det_hz) / fs;
    const float cw2 = std::cos(w2), al2 = std::sin(w2) / 1.41421356f, ia2 = 1.0f / (1.0f + al2);
    const float l2b0 = (1.0f - cw2) * 0.5f * ia2, l2b1 = (1.0f - cw2) * ia2, l2b2 = l2b0;
    const float l2a1 = (-2.0f * cw2) * ia2, l2a2 = (1.0f - al2) * ia2;

    /* 4th-Order 24 Hz Infrasonic Guard HPF */
    const float wg = kTwoPi * guard_hz / fs;
    const float cwg = std::cos(wg), alg = std::sin(wg) / 1.41421356f, iag = 1.0f / (1.0f + alg);
    const float gb0 = (1.0f + cwg) * 0.5f * iag, gb1 = -(1.0f + cwg) * iag, gb2 = gb0;
    const float ga1 = (-2.0f * cwg) * iag, ga2 = (1.0f - alg) * iag;

    const float drv = 1.0f + drive * 2.5f;
    const float inv_drv = 1.0f / std::tanh(drv);

    for (uint32_t i = 0u; i < n; ++i) {
        const float mono = (ch > 1u) ? 0.5f * (ctx->inputs[0][i] + ctx->inputs[1][i]) : ctx->inputs[0][i];
        const float det  = run_bq(st->det_bp, mono, db0, db1, db2, da1, da2);

        /* Positive-going zero-crossing frequency divider (-1 Oct & -2 Oct) */
        if (st->prev_det <= 0.0f && det > 0.0f) {
            st->div1 = -st->div1;
            if ((++st->zc_cnt & 1) == 0) st->div2 = -st->div2;
        }
        st->prev_det = det;

        const float ad = std::fabs(det);
        st->env_fast += ((ad > st->env_fast) ? 0.05f : 0.004f) * (ad - st->env_fast);
        st->env_slow += ((ad > st->env_slow) ? 0.01f : 0.0015f) * (ad - st->env_slow);
        const float dyn_env = st->env_slow * (1.0f - punch) + st->env_fast * punch;

        /* Filter square divider into clean phase-locked sine subharmonics */
        float s1 = run_bq(st->sub1_lp[0], static_cast<float>(st->div1) * dyn_env * 1.4f, l1b0, l1b1, l1b2, l1a1, l1a2);
        s1       = run_bq(st->sub1_lp[1], s1, l1b0, l1b1, l1b2, l1a1, l1a2);
        const float s2 = run_bq(st->sub2_lp, static_cast<float>(st->div2) * dyn_env * 1.2f, l2b0, l2b1, l2b2, l2a1, l2a2);
        const float sub = s1 * sub1_amt + s2 * sub2_amt;

        for (uint32_t c = 0u; c < ch; ++c) {
            float y = ctx->inputs[c][i] + sub;
            y = run_bq(st->guard_hp[c][0], y, gb0, gb1, gb2, ga1, ga2);
            y = run_bq(st->guard_hp[c][1], y, gb0, gb1, gb2, ga1, ga2);
            ctx->outputs[c][i] = std::tanh(y * drv) * inv_drv;
        }
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 1u) {
        ctx->telemetry_out[0] = st->env_fast;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x36, 0x00, 0x01, 0x53, 0x55, 0x42, 0x48, 0x41, 0x52, 0x4D, 0x42, 0x41, 0x53, 0x53, 0x36 },
    "SubHarmonic-BassForge",
    CFX_CAT_ANALOG | CFX_CAT_EQ,
    kNumParams,
    sh_mem_req, sh_init, sh_reset, sh_process, nullptr, sh_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
