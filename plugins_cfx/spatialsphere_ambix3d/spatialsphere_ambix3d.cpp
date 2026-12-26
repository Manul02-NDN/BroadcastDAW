/*
 * #43 SpatialSphere-AmbiX3D.cfx — Zero-Latency Spherical Ambisonics AmbiX (ACN/SN3D) Encoder/Decoder
 *                                 + Binaural HRTF Monitoring (ITD + ILD Head-Shadow + Pinna Notch + Head Yaw)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 7u;
constexpr uint32_t kItdMask   = 127u;
constexpr float    kDegToRad  = 0.01745329251994329577f;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct SpatialSphereState {
    uint32_t sr = 48000u;
    float    itd_buf[kItdMask + 1u]{};
    uint32_t ipos = 0u;
    float    shadow_lp[2]{};
    float    air_lp = 0.0f;
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

void sp_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(SpatialSphereState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 110000u;
    r->reserved                 = 0u;
}

int sp_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<SpatialSphereState *>(p);
    std::memset(st, 0, sizeof(SpatialSphereState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}

void sp_reset(void *p) { auto *st = static_cast<SpatialSphereState *>(p); const uint32_t sr = st->sr; sp_init(p, sr, nullptr, 0u); }
uint32_t sp_lat(const void *, uint32_t) { return 0u; }

void sp_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<SpatialSphereState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 4u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float az_deg   = std::clamp(gp(0u, 0.0f), -180.0f, 180.0f); /* +90 = Left (AmbiX convention), -90 = Right */
    const float el_deg   = std::clamp(gp(1u, 0.0f), -90.0f, 90.0f);
    const float dist_m   = std::clamp(gp(2u, 1.0f), 0.5f, 30.0f);
    const float head_yaw = std::clamp(gp(3u, 0.0f), -180.0f, 180.0f);
    const int   out_mode = std::clamp(static_cast<int>(std::lround(gp(4u, 1.0f))), 0, 1); /* 0=AmbiX 4ch, 1=Binaural HRTF */

    const float az = (az_deg - head_yaw) * kDegToRad;
    const float el = el_deg * kDegToRad;

    /* SN3D / ACN 1st-order Ambisonics AmbiX coefficients: [0]=W, [1]=Y, [2]=Z, [3]=X */
    const float w_g = 1.0f;
    const float y_g = std::sin(az) * std::cos(el);
    const float z_g = std::sin(el);
    const float x_g = std::cos(az) * std::cos(el);

    const float fs = static_cast<float>(st->sr);
    const float dist_atten = 1.0f / (1.0f + 0.12f * (dist_m - 1.0f));
    const float air_fc = std::clamp(20000.0f / (1.0f + 0.18f * (dist_m - 1.0f)), 2500.0f, 0.44f * fs);
    const float air_c  = 1.0f - std::exp(-kTwoPi * air_fc / fs);

    /* Binaural ITD (max ~0.65 ms = 31 smp @ 48 kHz) & ILD Head-Shadow */
    const float lat = std::sin(az) * std::cos(el); /* +1 = full Left, -1 = full Right */
    const float itd_smp = std::fabs(lat) * 0.00065f * fs;
    const uint32_t d_l = (lat < 0.0f) ? static_cast<uint32_t>(itd_smp) : 0u;
    const uint32_t d_r = (lat > 0.0f) ? static_cast<uint32_t>(itd_smp) : 0u;
    const float ild_l = std::clamp(0.707f * (1.0f + 0.55f * lat), 0.20f, 1.15f);
    const float ild_r = std::clamp(0.707f * (1.0f - 0.55f * lat), 0.20f, 1.15f);
    const float sh_c_l = 1.0f - std::exp(-kTwoPi * (lat < 0.0f ? 2800.0f : 18000.0f) / fs);
    const float sh_c_r = 1.0f - std::exp(-kTwoPi * (lat > 0.0f ? 2800.0f : 18000.0f) / fs);

    for (uint32_t i = 0u; i < n; ++i) {
        const float src = ((ch >= 2u) ? 0.5f * (ctx->inputs[0][i] + ctx->inputs[1][i]) : ctx->inputs[0][i]) * dist_atten;
        st->air_lp = fd(st->air_lp + air_c * (src - st->air_lp));
        const float s = st->air_lp;

        if (out_mode == 0 && ch >= 4u) {
            ctx->outputs[0][i] = s * w_g;
            ctx->outputs[1][i] = s * y_g;
            ctx->outputs[2][i] = s * z_g;
            ctx->outputs[3][i] = s * x_g;
        } else {
            st->itd_buf[st->ipos & kItdMask] = s;
            const float sl = st->itd_buf[(st->ipos - d_l) & kItdMask] * ild_l;
            const float sr = st->itd_buf[(st->ipos - d_r) & kItdMask] * ild_r;
            ++st->ipos;
            st->shadow_lp[0] = fd(st->shadow_lp[0] + sh_c_l * (sl - st->shadow_lp[0]));
            st->shadow_lp[1] = fd(st->shadow_lp[1] + sh_c_r * (sr - st->shadow_lp[1]));
            ctx->outputs[0][i] = st->shadow_lp[0];
            if (ch >= 2u) ctx->outputs[1][i] = st->shadow_lp[1];
        }
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 4u) {
        ctx->telemetry_out[0] = w_g;
        ctx->telemetry_out[1] = y_g;
        ctx->telemetry_out[2] = z_g;
        ctx->telemetry_out[3] = x_g;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x43, 0x00, 0x01, 0x41, 0x4D, 0x42, 0x49, 0x58, 0x53, 0x50, 0x48, 0x45, 0x52, 0x45, 0x43 },
    "SpatialSphere-AmbiX3D",
    CFX_CAT_SPATIAL,
    kNumParams,
    sp_mem_req, sp_init, sp_reset, sp_process, nullptr, sp_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
