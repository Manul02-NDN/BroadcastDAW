/*
 * #34 TapeMaster-OxideStuder.cfx — Discrete Jiles-Atherton Magnetic Hysteresis + ADAA (4x OS HQ)
 *                                  4 Formulas (250/456/900/GP9), 7.5/15/30 IPS Head Bump & HF Compression, Wow/Flutter
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 7u;
constexpr uint32_t kWfMask    = 1023u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct BqSt { float z1 = 0.0f, z2 = 0.0f; };

struct TapeMasterState {
    uint32_t sr = 48000u;
    BqSt     bump[2]{};
    float    hf_lp[2]{};
    float    mag_m[2]{};
    float    prev_x[2]{};
    float    prev_F[2]{};
    float    prev_os[2]{};
    float    env[2]{};
    float    wf_buf[2][kWfMask + 1u]{};
    uint32_t wf_pos = 0u;
    float    wow_ph = 0.0f, flut_ph = 0.0f;
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

inline float adaa_sat(float x, float &px, float &pF) noexcept {
    const float ax = std::fabs(x);
    const float F = (ax > 10.0f) ? (ax - 0.69314718f) : std::log(std::cosh(x));
    const float dx = x - px;
    const float y = (std::fabs(dx) > 1e-5f) ? ((F - pF) / dx) : std::tanh(0.5f * (x + px));
    px = x; pF = F;
    return y;
}

void tm_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(TapeMasterState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 16u;
    r->max_budget_ns_per_64smp  = 150000u;
    r->reserved                 = 0u;
}

int tm_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<TapeMasterState *>(p);
    std::memset(st, 0, sizeof(TapeMasterState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}

void tm_reset(void *p) { auto *st = static_cast<TapeMasterState *>(p); const uint32_t sr = st->sr; tm_init(p, sr, nullptr, 0u); }
uint32_t tm_lat(const void *, uint32_t q) { return (q == CFX_QUALITY_MASTERING_HQ) ? 16u : 0u; }

void tm_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<TapeMasterState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const int   ips_idx   = std::clamp(static_cast<int>(std::lround(gp(0u, 1.0f))), 0, 2); /* 0=7.5, 1=15, 2=30 */
    const int   formula   = std::clamp(static_cast<int>(std::lround(gp(1u, 1.0f))), 0, 3); /* 250/456/900/GP9 */
    const float drive_db  = std::clamp(gp(2u, 3.0f), -6.0f, 18.0f);
    const float bias      = std::clamp(gp(3u, 0.5f), 0.0f, 1.0f);
    const float wf_amt    = std::clamp(gp(4u, 0.0f), 0.0f, 1.0f);
    const float bump_amt  = std::clamp(gp(5u, 1.0f), 0.0f, 1.5f);
    const float out_db    = std::clamp(gp(6u, 0.0f), -12.0f, 12.0f);

    const bool  hq        = (ctx->quality_profile == CFX_QUALITY_MASTERING_HQ);
    const float fs        = static_cast<float>(st->sr);
    const float drv       = std::pow(10.0f, drive_db * 0.05f) * (1.15f - 0.1f * static_cast<float>(formula));
    const float out_g     = std::pow(10.0f, out_db * 0.05f);

    /* Head Bump peaking filter: 7.5 ips -> 42 Hz, 15 ips -> 60 Hz, 30 ips -> 85 Hz */
    static constexpr float kBumpHz[3] = { 42.0f, 60.0f, 85.0f };
    const float bump_db = (3.2f - 0.4f * static_cast<float>(ips_idx)) * bump_amt;
    const float Ab = std::pow(10.0f, bump_db * 0.025f);
    const float wb = kTwoPi * kBumpHz[ips_idx] / fs;
    const float cwb = std::cos(wb), alb = std::sin(wb) / (2.0f * 1.35f);
    const float iab = 1.0f / (1.0f + alb / Ab);
    const float b0 = (1.0f + alb * Ab) * iab, b1 = (-2.0f * cwb) * iab, b2 = (1.0f - alb * Ab) * iab;
    const float a1 = (-2.0f * cwb) * iab,     a2 = (1.0f - alb / Ab) * iab;

    /* Base HF self-bias rolloff frequency (lower at 7.5 ips & hot drive -> soft HF compression!) */
    static constexpr float kHfBase[3] = { 9500.0f, 14500.0f, 19500.0f };
    const float hyst_k = 0.08f + 0.06f * bias;

    for (uint32_t i = 0u; i < n; ++i) {
        st->wow_ph  += 0.55f / fs; if (st->wow_ph >= 1.0f) st->wow_ph -= 1.0f;
        st->flut_ph += 6.20f / fs; if (st->flut_ph >= 1.0f) st->flut_ph -= 1.0f;
        const float mod_dly = 8.0f + wf_amt * (5.0f * std::sin(kTwoPi * st->wow_ph) + 1.5f * std::sin(kTwoPi * st->flut_ph));

        for (uint32_t c = 0u; c < ch; ++c) {
            float x = ctx->inputs[c][i];
            /* Optional Wow & Flutter fractional delay */
            st->wf_buf[c][st->wf_pos & kWfMask] = x;
            if (wf_amt > 1e-4f) {
                const float rp = static_cast<float>(st->wf_pos) - mod_dly;
                const uint32_t i0 = static_cast<uint32_t>(static_cast<int>(std::floor(rp)) & static_cast<int>(kWfMask));
                const uint32_t i1 = (i0 + 1u) & kWfMask;
                const float fr = rp - std::floor(rp);
                x = st->wf_buf[c][i0] + fr * (st->wf_buf[c][i1] - st->wf_buf[c][i0]);
            }

            /* Head Bump */
            auto &bp = st->bump[c];
            const float yb = b0 * x + bp.z1;
            bp.z1 = fd(b1 * x - a1 * yb + bp.z2);
            bp.z2 = fd(b2 * x - a2 * yb);

            /* Level-dependent HF self-bias compression */
            const float ax = std::fabs(yb * drv);
            st->env[c] += ((ax > st->env[c]) ? 0.04f : 0.002f) * (ax - st->env[c]);
            const float hf_fc = std::clamp(kHfBase[ips_idx] / (1.0f + 1.8f * st->env[c]), 2200.0f, 0.45f * fs);
            const float lp_a  = 1.0f - std::exp(-kTwoPi * hf_fc / fs);
            st->hf_lp[c] = fd(st->hf_lp[c] + lp_a * (yb - st->hf_lp[c]));

            /* Discrete Jiles-Atherton hysteresis + ADAA (4x OS in HQ) */
            const float hin = st->hf_lp[c] * drv;
            float y = 0.0f;
            if (hq) {
                const float p0 = st->prev_os[c];
                st->prev_os[c] = hin;
                for (int os = 1; os <= 4; ++os) {
                    const float hs = p0 + (hin - p0) * (0.25f * static_cast<float>(os));
                    const float m_anh = adaa_sat(hs + hyst_k * st->mag_m[c], st->prev_x[c], st->prev_F[c]);
                    st->mag_m[c] = fd(st->mag_m[c] + 0.55f * (m_anh - st->mag_m[c]));
                    y += st->mag_m[c] * 0.25f;
                }
            } else {
                const float m_anh = adaa_sat(hin + hyst_k * st->mag_m[c], st->prev_x[c], st->prev_F[c]);
                st->mag_m[c] = fd(st->mag_m[c] + 0.72f * (m_anh - st->mag_m[c]));
                y = st->mag_m[c];
            }
            ctx->outputs[c][i] = y * out_g;
        }
        ++st->wf_pos;
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 2u) {
        ctx->telemetry_out[0] = st->env[0];
        ctx->telemetry_out[1] = kBumpHz[ips_idx];
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x34, 0x00, 0x01, 0x54, 0x41, 0x50, 0x45, 0x53, 0x54, 0x55, 0x44, 0x45, 0x52, 0x01, 0x34 },
    "TapeMaster-OxideStuder",
    CFX_CAT_ANALOG,
    kNumParams,
    tm_mem_req, tm_init, tm_reset, tm_process, nullptr, tm_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
