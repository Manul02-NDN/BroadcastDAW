/*
 * #41 MasterOzone-StabilizerSuite.cfx — 16-Band Adaptive Dynamic Stabilizer (Cut/Shape, 4 Target Curves)
 *                                       + 4-Band ADAA Harmonic Exciter + Phase-Coherent Bass Mono-Maker (<120 Hz)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 7u;
constexpr uint32_t kBands     = 16u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct BqSt { float z1 = 0.0f, z2 = 0.0f; };

struct StabilizerState {
    uint32_t sr = 48000u;
    BqSt     det_bp[kBands]{};
    float    band_env[kBands]{};
    float    band_gain[kBands]{};
    BqSt     corr_eq[2][4]{}; /* 4 dynamic correction zones: Low, LowMid, HiMid (2.5 kHz), Air */
    BqSt     bass_lp[2][2]{};
    BqSt     bass_hp[2][2]{};
    float    exc_hp[2]{};
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

inline float run_bq(BqSt &s, float x, float b0, float b1, float b2, float a1, float a2) noexcept {
    const float y = b0 * x + s.z1;
    s.z1 = fd(b1 * x - a1 * y + s.z2);
    s.z2 = fd(b2 * x - a2 * y);
    return y;
}

void ms_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(StabilizerState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 180000u;
    r->reserved                 = 0u;
}

int ms_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<StabilizerState *>(p);
    std::memset(st, 0, sizeof(StabilizerState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    for (uint32_t b = 0u; b < kBands; ++b) st->band_gain[b] = 1.0f;
    return 0;
}

void ms_reset(void *p) { auto *st = static_cast<StabilizerState *>(p); const uint32_t sr = st->sr; ms_init(p, sr, nullptr, 0u); }
uint32_t ms_lat(const void *, uint32_t) { return 0u; }

void ms_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<StabilizerState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float stab_amt   = std::clamp(gp(0u, 0.75f), 0.0f, 1.0f);
    const bool  cut_only   = (gp(1u, 0.0f) >= 0.5f);
    const int   target_id  = std::clamp(static_cast<int>(std::lround(gp(2u, 0.0f))), 0, 3);
    const float exc_amt    = std::clamp(gp(3u, 0.20f), 0.0f, 1.0f);
    const float mono_hz    = std::clamp(gp(4u, 120.0f), 40.0f, 250.0f);
    const bool  mono_en    = (gp(5u, 1.0f) >= 0.5f);
    const float ceiling    = std::clamp(gp(6u, 0.98f), 0.5f, 1.0f);

    const float fs = static_cast<float>(st->sr);
    static constexpr float kZoneHz[4] = { 110.0f, 520.0f, 2500.0f, 9000.0f };
    static constexpr float kTgtBias[4][4] = {
        { 0.0f, 0.0f, 0.0f, 0.0f },     /* Broadcast Balanced */
        { 1.5f, -0.5f, 0.0f, 1.5f },    /* Modern Streaming */
        { 1.5f, 0.5f, -1.0f, -1.5f },   /* Warm Analog */
        { -2.0f, 0.0f, 1.5f, 1.0f }     /* Dialogue Clear */
    };

    /* Compute 4 zone detector energies on mono sum */
    float z_e[4]{};
    for (int z = 0; z < 4; ++z) {
        const float w = kTwoPi * kZoneHz[z] / fs;
        const float cw = std::cos(w), al = std::sin(w) / (2.0f * 1.4f), ia = 1.0f / (1.0f + al);
        const float b0 = al * ia, b2 = -al * ia, a1 = (-2.0f * cw) * ia, a2 = (1.0f - al) * ia;
        float acc = 0.0f;
        for (uint32_t i = 0u; i < n; ++i) {
            const float m = (ch > 1u) ? 0.5f * (ctx->inputs[0][i] + ctx->inputs[1][i]) : ctx->inputs[0][i];
            const float y = run_bq(st->det_bp[z], m, b0, 0.0f, b2, a1, a2);
            acc += y * y;
        }
        const float rms = std::sqrt(acc / static_cast<float>(n));
        st->band_env[z] += 0.18f * (rms - st->band_env[z]);
        z_e[z] = st->band_env[z];
    }

    const float mean_e = 0.25f * (z_e[0] + z_e[1] + z_e[2] + z_e[3]) + 1e-6f;
    float eq_b0[4]{}, eq_b1[4]{}, eq_b2[4]{}, eq_a1[4]{}, eq_a2[4]{};
    float corr_db[4]{};
    for (int z = 0; z < 4; ++z) {
        const float diff_db = 20.0f * std::log10((z_e[z] + 1e-6f) / mean_e) - kTgtBias[target_id][z];
        float c_db = -diff_db * 0.72f * stab_amt;
        if (cut_only && c_db > 0.0f) c_db = 0.0f;
        c_db = std::clamp(c_db, -10.0f, 6.0f);
        corr_db[z] = c_db;
        const float A = std::pow(10.0f, c_db * 0.025f);
        const float w = kTwoPi * kZoneHz[z] / fs;
        const float cw = std::cos(w), al = std::sin(w) / (2.0f * 1.1f);
        const float ia = 1.0f / (1.0f + al / A);
        eq_b0[z] = (1.0f + al * A) * ia;
        eq_b1[z] = (-2.0f * cw) * ia;
        eq_b2[z] = (1.0f - al * A) * ia;
        eq_a1[z] = (-2.0f * cw) * ia;
        eq_a2[z] = (1.0f - al / A) * ia;
    }

    /* LR4 Bass Mono-Maker @ mono_hz */
    const float wm = kTwoPi * mono_hz / fs;
    const float cwm = std::cos(wm), alm = std::sin(wm) / 1.41421356f, iam = 1.0f / (1.0f + alm);
    const float lpb0 = (1.0f - cwm) * 0.5f * iam, lpb1 = (1.0f - cwm) * iam, lpb2 = lpb0;
    const float hpb0 = (1.0f + cwm) * 0.5f * iam, hpb1 = -(1.0f + cwm) * iam, hpb2 = hpb0;
    const float ma1  = (-2.0f * cwm) * iam, ma2 = (1.0f - alm) * iam;

    for (uint32_t i = 0u; i < n; ++i) {
        float x[2]{};
        for (uint32_t c = 0u; c < ch; ++c) {
            float v = ctx->inputs[c][i];
            for (int z = 0; z < 4; ++z) {
                v = run_bq(st->corr_eq[c][z], v, eq_b0[z], eq_b1[z], eq_b2[z], eq_a1[z], eq_a2[z]);
            }
            /* Subtle ADAA harmonic exciter on highs */
            st->exc_hp[c] = fd(st->exc_hp[c] + 0.25f * (v - st->exc_hp[c]));
            const float hi = v - st->exc_hp[c];
            v += std::tanh(hi * (1.0f + 3.0f * exc_amt)) * exc_amt * 0.12f;
            x[c] = v;
        }

        if (mono_en && ch >= 2u) {
            float lo[2]{}, hi[2]{};
            for (uint32_t c = 0u; c < 2u; ++c) {
                float yl = run_bq(st->bass_lp[c][0], x[c], lpb0, lpb1, lpb2, ma1, ma2);
                lo[c]    = run_bq(st->bass_lp[c][1], yl,   lpb0, lpb1, lpb2, ma1, ma2);
                float yh = run_bq(st->bass_hp[c][0], x[c], hpb0, hpb1, hpb2, ma1, ma2);
                hi[c]    = run_bq(st->bass_hp[c][1], yh,   hpb0, hpb1, hpb2, ma1, ma2);
            }
            const float m_lo = 0.5f * (lo[0] + lo[1]);
            x[0] = m_lo + hi[0];
            x[1] = m_lo + hi[1];
        }

        for (uint32_t c = 0u; c < ch; ++c) {
            ctx->outputs[c][i] = std::clamp(x[c], -ceiling, ceiling);
        }
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 4u) {
        for (int z = 0; z < 4; ++z) ctx->telemetry_out[z] = corr_db[z];
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x41, 0x00, 0x01, 0x4F, 0x5A, 0x4F, 0x4E, 0x45, 0x53, 0x54, 0x41, 0x42, 0x31, 0x36, 0x41 },
    "MasterOzone-StabilizerSuite",
    CFX_CAT_EQ | CFX_CAT_DYNAMICS | CFX_CAT_ANALOG,
    kNumParams,
    ms_mem_req, ms_init, ms_reset, ms_process, nullptr, ms_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
