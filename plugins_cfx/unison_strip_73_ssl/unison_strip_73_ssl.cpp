/*
 * #03 UnisonStrip-British73-SSL.cfx — Unison-CSPL2 Marinair Transformer Preamp (2nd-Order ADAA)
 *                                     + 73 Inductor / 4000E Console EQ + Gate + Punch VCA Comp
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 14u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct BqSt { float z1 = 0.0f, z2 = 0.0f; };

struct UnisonStripState {
    uint32_t sr = 48000u;
    float    adaa_x1[2]{}, adaa_F1[2]{};
    BqSt     eq_lo[2]{}, eq_mid[2]{}, eq_hi[2]{};
    float    gate_env = 0.0f, gate_gain = 1.0f;
    float    comp_env = 0.0f, comp_gr_db = 0.0f;
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

inline float adaa_marinair(float &x1, float &F1_1, float x, float drive, float imp_ohm) noexcept {
    /* 300 Ohm low-Z loads transformer harder with warmer low-mid weight than 1200 Ohm */
    const float z_scale = (imp_ohm < 600.0f) ? 1.35f : 1.0f;
    const float g = 1.0f + drive * 2.5f * z_scale;
    const float bias = 0.06f * drive;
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
    return (y - std::tanh(0.06f * drive)) / g;
}

void apply_bell(BqSt &s, float *buf, uint32_t n, float freq, float db, float q, uint32_t sr) noexcept {
    if (std::fabs(db) < 0.05f) return;
    const float w0 = kTwoPi * std::clamp(freq, 25.0f, 0.45f * sr) / static_cast<float>(sr);
    const float cw = std::cos(w0), sw = std::sin(w0);
    const float A = std::pow(10.0f, std::clamp(db, -18.0f, 18.0f) / 40.0f);
    const float al = sw / (2.0f * std::clamp(q, 0.3f, 8.0f));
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

void us_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(UnisonStripState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 512u;
    r->telemetry_ring_bytes     = 32u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 120000u;
    r->reserved                 = 0u;
}
int  us_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<UnisonStripState *>(p);
    std::memset(p, 0, sizeof(UnisonStripState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    st->gate_gain = 1.0f;
    return 0;
}
void us_reset(void *p) { auto *st = static_cast<UnisonStripState *>(p); const uint32_t sr = st->sr; us_init(p, sr, nullptr, 0u); }
uint32_t us_lat(const void *, uint32_t) { return 0u; }

void us_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<UnisonStripState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float pre_db     = std::clamp(gp(0u, 0.0f), -12.0f, 36.0f);
    const float drive      = std::clamp(gp(1u, 0.25f), 0.0f, 1.0f);
    const float imp_ohm    = (gp(2u, 0.0f) >= 0.5f) ? 300.0f : 1200.0f;
    const bool  ssl_mode   = (gp(3u, 0.0f) >= 0.5f); /* 0=73 Inductor, 1=4000E Console */
    const float lo_db      = gp(4u, 0.0f);
    const float mid_db     = gp(5u, 0.0f);
    const float hi_db      = gp(6u, 0.0f);
    const float gate_thr   = gp(7u, -80.0f);
    const float comp_thr   = gp(8u, -12.0f);
    const float comp_ratio = std::clamp(gp(9u, 4.0f), 1.0f, 20.0f);
    const bool  dyn_first  = (gp(10u, 0.0f) >= 0.5f);

    /* Unison-CSPL2 bidirectional preamp gain auto-compensation */
    float comp_trim_db = -pre_db;
    if (ctx->unison != nullptr) {
        ctx->unison->impedance_ohm     = imp_ohm;
        ctx->unison->transformer_drive = drive;
        ctx->unison->preamp_gain_db    = pre_db;
        ctx->unison->auto_gain_comp_db = comp_trim_db;
    }
    const float pre_lin  = std::pow(10.0f, pre_db * 0.05f);
    const float trim_lin = std::pow(10.0f, comp_trim_db * 0.05f);

    for (uint32_t c = 0u; c < ch; ++c) {
        for (uint32_t i = 0u; i < n; ++i) {
            const float driven = ctx->inputs[c][i] * pre_lin;
            ctx->outputs[c][i] = adaa_marinair(st->adaa_x1[c], st->adaa_F1[c], driven, drive, imp_ohm) * trim_lin;
        }
    }

    auto run_eq = [&]() {
        /* 73 Inductor = broad musical Q; 4000E = tighter proportional Q */
        const float q_mid = ssl_mode ? (1.2f + 0.12f * std::fabs(mid_db)) : 0.7f;
        for (uint32_t c = 0u; c < ch; ++c) {
            apply_bell(st->eq_lo[c],  ctx->outputs[c], n, 110.0f,  lo_db,  0.7f, st->sr);
            apply_bell(st->eq_mid[c], ctx->outputs[c], n, 1600.0f, mid_db, q_mid, st->sr);
            apply_bell(st->eq_hi[c],  ctx->outputs[c], n, 10000.0f, hi_db, 0.7f, st->sr);
        }
    };

    auto run_dyn = [&]() {
        const float g_thr_lin = std::pow(10.0f, gate_thr * 0.05f);
        const float c_thr_db  = comp_thr;
        const float att_c = 1.0f - std::exp(-1.0f / (static_cast<float>(st->sr) * 0.003f));
        const float rel_c = 1.0f - std::exp(-1.0f / (static_cast<float>(st->sr) * 0.120f));
        for (uint32_t i = 0u; i < n; ++i) {
            const float det = std::fabs(ctx->outputs[0][i]);
            st->gate_env += ((det > st->gate_env) ? 0.1f : 0.002f) * (det - st->gate_env);
            const float gtgt = (st->gate_env >= g_thr_lin) ? 1.0f : 0.0f;
            st->gate_gain += 0.02f * (gtgt - st->gate_gain);

            st->comp_env += ((det > st->comp_env) ? att_c : rel_c) * (det - st->comp_env);
            const float env_db = (st->comp_env > 1e-6f) ? (20.0f * std::log10(st->comp_env)) : -120.0f;
            const float over = std::max(0.0f, env_db - c_thr_db);
            st->comp_gr_db = -over * (1.0f - 1.0f / comp_ratio);
            const float cg = std::pow(10.0f, st->comp_gr_db * 0.05f) * st->gate_gain;
            for (uint32_t c = 0u; c < ch; ++c) ctx->outputs[c][i] *= cg;
        }
    };

    if (dyn_first) { run_dyn(); run_eq(); }
    else           { run_eq(); run_dyn(); }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 2u) {
        ctx->telemetry_out[0] = st->comp_gr_db;
        ctx->telemetry_out[1] = comp_trim_db;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x03, 0x00, 0x01, 0x55, 0x4E, 0x49, 0x53, 0x4F, 0x4E, 0x37, 0x33, 0x53, 0x53, 0x4C, 0x03 },
    "UnisonStrip-British73-SSL",
    CFX_CAT_EQ | CFX_CAT_DYNAMICS | CFX_CAT_ANALOG,
    kNumParams,
    us_mem_req, us_init, us_reset, us_process, nullptr, us_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
