/*
 * #04 PassiveTube-MasteringEQ.cfx — Coupled LC Pultec Low Boost+Atten + Inductor HF + Triode Output (ADAA)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 9u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct BqSt { float z1 = 0.0f, z2 = 0.0f; };
struct PassiveTubeState {
    uint32_t sr = 48000u;
    BqSt lo_boost[2]{}, lo_atten[2]{}, hi_boost[2]{}, hi_atten[2]{};
    float x1[2]{}, F1_1[2]{};
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

void run_bq(BqSt &s, float *buf, uint32_t n, int type, float f, float db, float q, uint32_t sr) noexcept {
    if (std::fabs(db) < 0.05f) return;
    const float w0 = kTwoPi * std::clamp(f, 18.0f, 0.46f * sr) / static_cast<float>(sr);
    const float cw = std::cos(w0), sw = std::sin(w0);
    const float A = std::pow(10.0f, std::clamp(db, -20.0f, 20.0f) / 40.0f);
    const float al = sw / (2.0f * std::clamp(q, 0.25f, 6.0f));
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a0 = 1.0f, a1 = 0.0f, a2 = 0.0f;
    if (type == 0) { /* Bell */
        b0 = 1.0f + al * A; b1 = -2.0f * cw; b2 = 1.0f - al * A;
        a0 = 1.0f + al / A; a1 = -2.0f * cw; a2 = 1.0f - al / A;
    } else if (type == 1) { /* Low Shelf */
        const float sq = 2.0f * std::sqrt(A) * al;
        b0 = A * ((A + 1.0f) - (A - 1.0f) * cw + sq);
        b1 = 2.0f * A * ((A - 1.0f) - (A + 1.0f) * cw);
        b2 = A * ((A + 1.0f) - (A - 1.0f) * cw - sq);
        a0 = (A + 1.0f) + (A - 1.0f) * cw + sq;
        a1 = -2.0f * ((A - 1.0f) + (A + 1.0f) * cw);
        a2 = (A + 1.0f) + (A - 1.0f) * cw - sq;
    } else { /* High Shelf */
        const float sq = 2.0f * std::sqrt(A) * al;
        b0 = A * ((A + 1.0f) + (A - 1.0f) * cw + sq);
        b1 = -2.0f * A * ((A - 1.0f) + (A + 1.0f) * cw);
        b2 = A * ((A + 1.0f) + (A - 1.0f) * cw - sq);
        a0 = (A + 1.0f) - (A - 1.0f) * cw + sq;
        a1 = 2.0f * ((A - 1.0f) - (A + 1.0f) * cw);
        a2 = (A + 1.0f) - (A - 1.0f) * cw - sq;
    }
    const float ia0 = 1.0f / std::max(1e-8f, a0);
    b0 *= ia0; b1 *= ia0; b2 *= ia0; a1 *= ia0; a2 *= ia0;
    for (uint32_t i = 0u; i < n; ++i) {
        const float x = buf[i];
        const float y = b0 * x + s.z1;
        s.z1 = fd(b1 * x - a1 * y + s.z2);
        s.z2 = fd(b2 * x - a2 * y);
        buf[i] = y;
    }
}

void pt_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(PassiveTubeState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 512u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 120000u;
    r->reserved                 = 0u;
}
int  pt_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<PassiveTubeState *>(p);
    std::memset(p, 0, sizeof(PassiveTubeState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}
void pt_reset(void *p) { auto *st = static_cast<PassiveTubeState *>(p); const uint32_t sr = st->sr; pt_init(p, sr, nullptr, 0u); }
uint32_t pt_lat(const void *, uint32_t) { return 0u; }

void pt_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<PassiveTubeState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float lo_freq  = std::clamp(gp(0u, 60.0f), 20.0f, 100.0f);
    const float lo_boost = std::clamp(gp(1u, 0.0f), 0.0f, 14.0f);
    const float lo_atten = std::clamp(gp(2u, 0.0f), 0.0f, 14.0f);
    const float hi_freq  = std::clamp(gp(3u, 8000.0f), 3000.0f, 16000.0f);
    const float hi_boost = std::clamp(gp(4u, 0.0f), 0.0f, 14.0f);
    const float hi_bw    = std::clamp(gp(5u, 1.0f), 0.35f, 3.0f);
    const float hi_afreq = std::clamp(gp(6u, 10000.0f), 5000.0f, 20000.0f);
    const float hi_atten = std::clamp(gp(7u, 0.0f), 0.0f, 14.0f);
    const float tube_drv = std::clamp(gp(8u, 0.2f), 0.0f, 1.0f);

    for (uint32_t c = 0u; c < ch; ++c) {
        std::memcpy(ctx->outputs[c], ctx->inputs[c], n * sizeof(float));
        /* Coupled Pultec LC trick: Low Boost shelf extends above f_lo so f_lo gets full lift,
           while Low Atten carves a clean mud dip around ~2.7 * f_lo (e.g. +7 dB @ 55 Hz, dip @ 155 Hz!) */
        run_bq(st->lo_boost[c], ctx->outputs[c], n, 1 /* LowShelf */, lo_freq * 1.50f, lo_boost, 0.70f, st->sr);
        run_bq(st->lo_atten[c], ctx->outputs[c], n, 0 /* Bell dip */, lo_freq * 2.65f, -lo_atten * 1.15f, 1.55f, st->sr);
        run_bq(st->hi_boost[c], ctx->outputs[c], n, 0 /* Bell */, hi_freq, hi_boost, hi_bw, st->sr);
        run_bq(st->hi_atten[c], ctx->outputs[c], n, 2 /* HighShelf */, hi_afreq, -hi_atten, 0.7f, st->sr);

        /* Triode + Transformer output stage (ADAA) */
        if (tube_drv > 1e-4f) {
            const float g = 1.0f + tube_drv * 2.0f;
            const float bias = 0.08f * tube_drv;
            if (st->x1[c] == 0.0f && st->F1_1[c] == 0.0f) {
                st->x1[c] = bias;
                st->F1_1[c] = std::log(std::cosh(bias));
            }
            for (uint32_t i = 0u; i < n; ++i) {
                const float xd = ctx->outputs[c][i] * g + bias;
                const float ax = std::fabs(xd);
                const float F1 = (ax > 12.0f) ? (ax - 0.69314718f) : std::log(std::cosh(xd));
                const float dx = xd - st->x1[c];
                const float y = (std::fabs(dx) > 1e-4f) ? ((F1 - st->F1_1[c]) / dx) : std::tanh(0.5f * (xd + st->x1[c]));
                st->x1[c] = xd; st->F1_1[c] = F1;
                ctx->outputs[c][i] = (y - std::tanh(bias)) / g;
            }
        }
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x04, 0x00, 0x01, 0x50, 0x55, 0x4C, 0x54, 0x45, 0x43, 0x45, 0x51, 0x00, 0x00, 0x01, 0x04 },
    "PassiveTube-MasteringEQ",
    CFX_CAT_EQ | CFX_CAT_ANALOG,
    kNumParams,
    pt_mem_req, pt_init, pt_reset, pt_process, nullptr, pt_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
