/*
 * #31 SuperCloud-ShimmerWarp.cfx — Giant Warp Cloud Reverb + In-Loop Phase-Coherent Pitch Shimmer (+1 Oct/+5th/-1 Oct)
 *                                  + Seamless Infinite Pad Freeze (Zero Level Drift)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 7u;
constexpr uint32_t kLines     = 8u;
constexpr uint32_t kLineLen   = 4096u;
constexpr uint32_t kLineMask  = kLineLen - 1u;
constexpr uint32_t kShimLen   = 4096u;
constexpr uint32_t kShimMask  = kShimLen - 1u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct SuperCloudState {
    uint32_t sr = 48000u;
    float    lines[kLines][kLineLen]{};
    uint32_t pos[kLines]{};
    float    lp[kLines]{};
    /* In-loop Hann dual-grain pitch shifter */
    float    sbuf[2][kShimLen]{};
    uint32_t spos = 0u;
    float    sph  = 0.0f;
    float    freeze_rms = 0.0f;
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

static float read_frac(const float *buf, float pos) noexcept {
    float p = pos;
    while (p < 0.0f) p += static_cast<float>(kShimLen);
    while (p >= static_cast<float>(kShimLen)) p -= static_cast<float>(kShimLen);
    const uint32_t i0 = static_cast<uint32_t>(p) & kShimMask;
    const uint32_t i1 = (i0 + 1u) & kShimMask;
    const float f = p - std::floor(p);
    return buf[i0] + f * (buf[i1] - buf[i0]);
}

void sc_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(SuperCloudState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 180000u;
    r->reserved                 = 0u;
}

int sc_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<SuperCloudState *>(p);
    std::memset(st, 0, sizeof(SuperCloudState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}

void sc_reset(void *p) { auto *st = static_cast<SuperCloudState *>(p); const uint32_t sr = st->sr; sc_init(p, sr, nullptr, 0u); }
uint32_t sc_lat(const void *, uint32_t) { return 0u; }

void sc_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<SuperCloudState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float warp      = std::clamp(gp(0u, 0.70f), 0.0f, 1.0f);
    const float feedback  = std::clamp(gp(1u, 0.78f), 0.0f, 0.96f);
    const float shimmer   = std::clamp(gp(2u, 0.65f), 0.0f, 1.0f);
    const float shift_st  = std::clamp(gp(3u, 12.0f), -12.0f, 12.0f); /* +12 = +1 Oct, +7 = +5th, -12 = -1 Oct */
    const bool  freeze    = (gp(4u, 0.0f) >= 0.5f);
    const float mix       = std::clamp(gp(5u, 0.60f), 0.0f, 1.0f);

    static constexpr uint32_t kBaseLen[kLines] = { 733u, 997u, 1289u, 1607u, 1949u, 2311u, 2693u, 3109u };
    const float ratio = std::pow(2.0f, shift_st / 12.0f);
    const float grain = 1536.0f;
    const float fb_g  = freeze ? 1.0f : feedback; /* Lossless unitary Householder in Infinite Freeze! */
    const float lp_c  = freeze ? 1.0f : (1.0f - 0.55f * (1.0f - warp));

    /* Capture target RMS when Freeze engages for zero-drift infinite pad */
    if (!freeze) {
        float acc = 0.0f;
        for (uint32_t k = 0u; k < kLines; ++k) acc += std::fabs(st->lines[k][(st->pos[k] - kBaseLen[k]) & kLineMask]);
        st->freeze_rms += 0.15f * (acc * 0.125f - st->freeze_rms);
    }

    for (uint32_t i = 0u; i < n; ++i) {
        const float in_l = ctx->inputs[0][i];
        const float in_r = (ch > 1u) ? ctx->inputs[1][i] : in_l;

        /* Pitch shifter on input + cloud feedback */
        st->sph += (1.0f - ratio) / grain;
        st->sph -= std::floor(st->sph);
        const float ph1 = st->sph;
        float ph2 = ph1 + 0.5f;
        if (ph2 >= 1.0f) ph2 -= 1.0f;
        const float w1 = 0.5f * (1.0f - std::cos(kTwoPi * ph1));
        const float w2 = 1.0f - w1;
        const float base = static_cast<float>(st->spos) - 4.0f;
        const float sh_l = read_frac(st->sbuf[0], base - ph1 * grain) * w1 + read_frac(st->sbuf[0], base - ph2 * grain) * w2;
        const float sh_r = read_frac(st->sbuf[1], base - ph1 * grain) * w1 + read_frac(st->sbuf[1], base - ph2 * grain) * w2;

        float rd[kLines]{};
        float sum = 0.0f;
        float cur_mag = 0.0f;
        for (uint32_t k = 0u; k < kLines; ++k) {
            const float raw = st->lines[k][(st->pos[k] - kBaseLen[k]) & kLineMask];
            if (freeze) {
                rd[k] = raw;
                cur_mag += std::fabs(raw);
            } else {
                st->lp[k] = fd(st->lp[k] + lp_c * (raw - st->lp[k]));
                rd[k] = st->lp[k] * fb_g;
            }
            sum += rd[k];
        }
        const float hs = 0.25f * sum;
        const float frz_stab = (freeze && st->freeze_rms > 1e-4f)
                                   ? std::clamp(st->freeze_rms / (cur_mag * 0.125f + 1e-4f), 0.75f, 1.35f)
                                   : 1.0f;

        float wl = 0.0f, wr = 0.0f;
        for (uint32_t k = 0u; k < kLines; ++k) {
            const float inj = freeze ? 0.0f : (((k & 1u) == 0u) ? (in_l * (1.0f - shimmer) + sh_l * shimmer)
                                                                : (in_r * (1.0f - shimmer) + sh_r * shimmer)) * 0.35f;
            float nxt = (rd[k] - hs) + inj;
            if (!freeze) nxt = std::tanh(nxt);
            st->lines[k][st->pos[k] & kLineMask] = fd(nxt);
            ++st->pos[k];
            if ((k & 1u) == 0u) wl += rd[k];
            else                wr += rd[k];
        }
        wl *= 0.40f * frz_stab;
        wr *= 0.40f * frz_stab;

        st->sbuf[0][st->spos & kShimMask] = freeze ? 0.0f : (in_l + wl * 0.35f);
        st->sbuf[1][st->spos & kShimMask] = freeze ? 0.0f : (in_r + wr * 0.35f);
        ++st->spos;

        const float out_l = freeze ? wl : (in_l * (1.0f - mix) + (wl + sh_l * shimmer * 0.75f) * mix);
        const float out_r = freeze ? wr : (in_r * (1.0f - mix) + (wr + sh_r * shimmer * 0.75f) * mix);
        ctx->outputs[0][i] = out_l;
        if (ch > 1u) ctx->outputs[1][i] = out_r;
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 2u) {
        ctx->telemetry_out[0] = freeze ? 1.0f : 0.0f;
        ctx->telemetry_out[1] = shift_st;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x31, 0x00, 0x01, 0x53, 0x55, 0x50, 0x45, 0x52, 0x43, 0x4C, 0x4F, 0x55, 0x44, 0x31, 0x31 },
    "SuperCloud-ShimmerWarp",
    CFX_CAT_SPATIAL | CFX_CAT_SPECTRAL,
    kNumParams,
    sc_mem_req, sc_init, sc_reset, sc_process, nullptr, sc_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
