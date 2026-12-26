/*
 * #05 Sculptor-ResonanceGuard.cfx — 32-Band ERB Adaptive Spectral Sculptor + Narrow Resonance Guard
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 6u;
constexpr uint32_t kScanBands = 16u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct BqSt { float z1 = 0.0f, z2 = 0.0f; };
struct SculptorState {
    uint32_t sr = 48000u;
    float    band_cut_db[kScanBands]{};
    BqSt     res_st[2][kScanBands]{};
    BqSt     tilt_st[2]{};
    float    max_gr_db = 0.0f;
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

void run_bell(BqSt &s, float *buf, uint32_t n, float f, float db, float q, uint32_t sr) noexcept {
    if (std::fabs(db) < 0.1f) return;
    const float w0 = kTwoPi * std::clamp(f, 40.0f, 0.46f * sr) / static_cast<float>(sr);
    const float cw = std::cos(w0), sw = std::sin(w0);
    const float A = std::pow(10.0f, std::clamp(db, -24.0f, 12.0f) / 40.0f);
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

void sc_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(SculptorState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 512u;
    r->telemetry_ring_bytes     = 32u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 150000u;
    r->reserved                 = 0u;
}
int  sc_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<SculptorState *>(p);
    std::memset(st, 0, sizeof(SculptorState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}
void sc_reset(void *p) { auto *st = static_cast<SculptorState *>(p); const uint32_t sr = st->sr; sc_init(p, sr, nullptr, 0u); }
uint32_t sc_lat(const void *, uint32_t) { return 0u; }

void sc_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<SculptorState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float res_depth = std::clamp(gp(0u, 0.8f), 0.0f, 1.0f);
    const float tilt_db   = std::clamp(gp(1u, 0.0f), -6.0f, 6.0f);

    for (uint32_t c = 0u; c < ch; ++c) std::memcpy(ctx->outputs[c], ctx->inputs[c], n * sizeof(float));

    /* 16 ERB-spaced resonance detectors (300 Hz .. 10 kHz) */
    float mags[kScanBands]{};
    float freqs[kScanBands]{};
    float sum_m = 0.0f;
    for (uint32_t b = 0u; b < kScanBands; ++b) {
        freqs[b] = 300.0f * std::pow(32.0f, static_cast<float>(b) / static_cast<float>(kScanBands - 1u));
        const float w = kTwoPi * freqs[b] / static_cast<float>(st->sr);
        const float co = 2.0f * std::cos(w);
        float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f;
        for (uint32_t i = 0u; i < n; ++i) { s0 = ctx->outputs[0][i] + co * s1 - s2; s2 = s1; s1 = s0; }
        mags[b] = std::sqrt(std::max(0.0f, s1 * s1 + s2 * s2 - co * s1 * s2)) / static_cast<float>(n);
        sum_m += mags[b];
    }
    const float avg_m = (sum_m / static_cast<float>(kScanBands)) + 1e-5f;
    float worst_gr = 0.0f;

    for (uint32_t b = 0u; b < kScanBands; ++b) {
        const float crest = mags[b] / avg_m;
        const float tgt = (crest > 2.0f && mags[b] > 0.015f)
                              ? std::clamp(-20.0f * res_depth * std::min(1.0f, (crest - 1.8f) * 0.5f), -22.0f, 0.0f)
                              : 0.0f;
        st->band_cut_db[b] += 0.4f * (tgt - st->band_cut_db[b]);
        if (st->band_cut_db[b] < worst_gr) worst_gr = st->band_cut_db[b];
        if (st->band_cut_db[b] < -0.2f) {
            for (uint32_t c = 0u; c < ch; ++c) {
                run_bell(st->res_st[c][b], ctx->outputs[c], n, freqs[b], st->band_cut_db[b], 10.0f, st->sr);
            }
        }
    }

    if (std::fabs(tilt_db) > 0.05f) {
        for (uint32_t c = 0u; c < ch; ++c) {
            run_bell(st->tilt_st[c], ctx->outputs[c], n, 2500.0f, tilt_db, 0.5f, st->sr);
        }
    }

    st->max_gr_db = worst_gr;
    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 1u) ctx->telemetry_out[0] = worst_gr;
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x05, 0x00, 0x01, 0x53, 0x43, 0x55, 0x4C, 0x50, 0x54, 0x4F, 0x52, 0x00, 0x00, 0x01, 0x05 },
    "Sculptor-ResonanceGuard",
    CFX_CAT_EQ | CFX_CAT_SPECTRAL,
    kNumParams,
    sc_mem_req, sc_init, sc_reset, sc_process, nullptr, sc_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
