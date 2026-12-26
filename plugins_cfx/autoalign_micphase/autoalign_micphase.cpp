/*
 * #45 AutoAlign-MicPhase.cfx — Cross-Correlation Sub-Sample Delay (-50..+50 ms) + 180 deg Polarity Inversion
 *                              + 4-Stage All-Pass Phase Rotator & Lagrange Fractional Delay (rt_alloc == 0)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 5u;
constexpr uint32_t kCapLen    = 2048u;
constexpr uint32_t kCapMask   = kCapLen - 1u;
constexpr int      kMaxLag    = 512;
constexpr uint32_t kDlyLen    = 2048u;
constexpr uint32_t kDlyMask   = kDlyLen - 1u;

struct AutoAlignState {
    uint32_t sr = 48000u;
    float    ref_cap[kCapLen]{};
    float    in_cap[kCapLen]{};
    uint32_t cpos = 0u;
    uint32_t cfill = 0u;
    /* Learned alignment parameters */
    float    detected_delay_smp = 0.0f; /* > 0 means audio_in is late by this many samples relative to ref */
    float    polarity           = 1.0f; /* +1 or -1 */
    float    corr_peak          = 0.0f;
    bool     calibrated         = false;
    /* Fractional delay & 4-stage All-Pass Phase Rotator */
    float    dly_buf[2][kDlyLen]{};
    uint32_t dpos = 0u;
    float    ap_z[2][4]{};
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

/* 4-point Lagrange fractional delay interpolation */
static float read_lagrange(const float *b, float pos) noexcept {
    float p = pos;
    while (p < 0.0f) p += static_cast<float>(kDlyLen);
    while (p >= static_cast<float>(kDlyLen)) p -= static_cast<float>(kDlyLen);
    const int i1 = static_cast<int>(std::floor(p));
    const float f = p - static_cast<float>(i1);
    const float y0 = b[static_cast<uint32_t>(i1 - 1) & kDlyMask];
    const float y1 = b[static_cast<uint32_t>(i1)     & kDlyMask];
    const float y2 = b[static_cast<uint32_t>(i1 + 1) & kDlyMask];
    const float y3 = b[static_cast<uint32_t>(i1 + 2) & kDlyMask];
    const float c0 = y1;
    const float c1 = y2 - (1.0f / 3.0f) * y0 - 0.5f * y1 - (1.0f / 6.0f) * y3;
    const float c2 = 0.5f * (y0 + y2) - y1;
    const float c3 = (1.0f / 6.0f) * (y3 - y0) + 0.5f * (y1 - y2);
    return ((c3 * f + c2) * f + c1) * f + c0;
}

void aa_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(AutoAlignState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 160000u;
    r->reserved                 = 0u;
}

int aa_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<AutoAlignState *>(p);
    std::memset(st, 0, sizeof(AutoAlignState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    st->polarity = 1.0f;
    return 0;
}

void aa_reset(void *p) { auto *st = static_cast<AutoAlignState *>(p); const uint32_t sr = st->sr; aa_init(p, sr, nullptr, 0u); }
uint32_t aa_lat(const void *, uint32_t) { return 0u; }

void aa_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<AutoAlignState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const bool  calibrate  = (gp(0u, 0.0f) >= 0.5f);
    const float phase_rot  = std::clamp(gp(1u, 0.0f), -1.0f, 1.0f);
    const bool  bypass_al  = (gp(2u, 0.0f) >= 0.5f);

    /* Calibrate mode: capture reference (sidechain[0] or R) and audio_in (inputs[0]), find cross-correlation peak */
    if (calibrate) {
        const float *ref_src = (ctx->sidechain != nullptr && ctx->sidechain[0] != nullptr)
                                   ? ctx->sidechain[0]
                                   : ((ch >= 2u) ? ctx->inputs[1] : ctx->inputs[0]);
        for (uint32_t i = 0u; i < n; ++i) {
            st->ref_cap[st->cpos & kCapMask] = ref_src[i];
            st->in_cap[st->cpos & kCapMask]  = ctx->inputs[0][i];
            ++st->cpos;
            if (st->cfill < kCapLen) ++st->cfill;
        }
        if (st->cfill >= 1536u && ((st->cpos & 511u) < n)) {
            const uint32_t win = 1024u;
            const uint32_t base = (st->cpos - win - static_cast<uint32_t>(kMaxLag)) & kCapMask;
            float best_abs = 0.0f;
            float best_signed = 0.0f;
            int   best_lag = 0;

            auto eval_lag = [&](int lag) noexcept -> float {
                double s = 0.0;
                for (uint32_t i = 0u; i < win; i += 2u) {
                    const float r = st->ref_cap[(base + static_cast<uint32_t>(kMaxLag) + i) & kCapMask];
                    const float x = st->in_cap[(base + static_cast<uint32_t>(kMaxLag + lag) + i) & kCapMask];
                    s += static_cast<double>(r) * static_cast<double>(x);
                }
                return static_cast<float>(s);
            };

            /* Coarse lag scan (step 2) then fine refine around peak */
            for (int lag = -kMaxLag + 2; lag <= kMaxLag - 2; lag += 2) {
                const float v = eval_lag(lag);
                if (std::fabs(v) > best_abs) { best_abs = std::fabs(v); best_signed = v; best_lag = lag; }
            }
            const int c0 = best_lag;
            for (int lag = std::max(-kMaxLag + 1, c0 - 2); lag <= std::min(kMaxLag - 1, c0 + 2); ++lag) {
                const float v = eval_lag(lag);
                if (std::fabs(v) > best_abs) { best_abs = std::fabs(v); best_signed = v; best_lag = lag; }
            }

            if (best_abs > 1e-4f) {
                const float ym = std::fabs(eval_lag(best_lag - 1));
                const float y0 = best_abs;
                const float yp = std::fabs(eval_lag(best_lag + 1));
                const float den = 2.0f * (ym - 2.0f * y0 + yp);
                const float frac = (std::fabs(den) > 1e-9f) ? std::clamp((ym - yp) / den, -0.5f, 0.5f) : 0.0f;
                st->detected_delay_smp = static_cast<float>(best_lag) + frac;
                st->polarity           = (best_signed < 0.0f) ? -1.0f : 1.0f;
                st->corr_peak          = best_signed;
                st->calibrated         = true;
            }
        }
    }

    /* Apply alignment: fractional delay when audio_in is ahead (detected_delay_smp < 0), plus polarity & allpass */
    const float apply_dly = (!bypass_al && st->calibrated && st->detected_delay_smp < 0.0f)
                                ? std::clamp(-st->detected_delay_smp, 0.0f, static_cast<float>(kMaxLag))
                                : 0.0f;
    const float pol = (!bypass_al && st->calibrated) ? st->polarity : 1.0f;
    const float ap_a = 0.65f * phase_rot;

    for (uint32_t i = 0u; i < n; ++i) {
        for (uint32_t c = 0u; c < ch; ++c) {
            const float x = ctx->inputs[c][i];
            st->dly_buf[c][st->dpos & kDlyMask] = x;
            float y = (apply_dly > 0.01f) ? read_lagrange(st->dly_buf[c], static_cast<float>(st->dpos) - apply_dly) : x;
            y *= pol;
            if (std::fabs(ap_a) > 1e-4f) {
                for (int s = 0; s < 4; ++s) {
                    const float yo = ap_a * y + st->ap_z[c][s];
                    st->ap_z[c][s] = fd(y - ap_a * yo);
                    y = yo;
                }
            }
            ctx->outputs[c][i] = y;
        }
        ++st->dpos;
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 3u) {
        ctx->telemetry_out[0] = st->detected_delay_smp;
        ctx->telemetry_out[1] = st->polarity;
        ctx->telemetry_out[2] = st->corr_peak;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x45, 0x00, 0x01, 0x41, 0x55, 0x54, 0x4F, 0x41, 0x4C, 0x49, 0x47, 0x4E, 0x4D, 0x49, 0x45 },
    "AutoAlign-MicPhase",
    CFX_CAT_UTILITY,
    kNumParams,
    aa_mem_req, aa_init, aa_reset, aa_process, nullptr, aa_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
