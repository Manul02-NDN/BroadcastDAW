/*
 * #07 AutoMatch-TonalRadarEQ.cfx — Reference Spectrum AutoMatch EQ + 4-Zone Tonal Balance Radar
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams  = 5u;
constexpr uint32_t kMatchBands = 8u;
constexpr float    kTwoPi      = 6.28318530717958647692f;
constexpr float    kBandHz[kMatchBands] = { 63.0f, 160.0f, 400.0f, 1000.0f, 2500.0f, 5000.0f, 10000.0f, 16000.0f };

struct BqSt { float z1 = 0.0f, z2 = 0.0f; };
struct AutoMatchState {
    uint32_t sr = 48000u;
    float    ref_db[kMatchBands]{};
    float    src_db[kMatchBands]{};
    float    corr_db[kMatchBands]{};
    bool     has_ref = false;
    BqSt     eq[2][kMatchBands]{};
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

void measure_8_bands(const float *sig, uint32_t n, uint32_t sr, float out_db[kMatchBands]) noexcept {
    for (uint32_t b = 0u; b < kMatchBands; ++b) {
        const float w = kTwoPi * std::min(kBandHz[b], 0.46f * sr) / static_cast<float>(sr);
        const float co = 2.0f * std::cos(w);
        float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f;
        for (uint32_t i = 0u; i < n; ++i) { s0 = sig[i] + co * s1 - s2; s2 = s1; s1 = s0; }
        const float mag = 2.0f * std::sqrt(std::max(0.0f, s1 * s1 + s2 * s2 - co * s1 * s2)) / static_cast<float>(n);
        out_db[b] = (mag > 1e-6f) ? (20.0f * std::log10(mag)) : -120.0f;
    }
}

void run_bell(BqSt &s, float *buf, uint32_t n, float f, float db, uint32_t sr) noexcept {
    if (std::fabs(db) < 0.1f) return;
    const float w0 = kTwoPi * std::clamp(f, 30.0f, 0.46f * sr) / static_cast<float>(sr);
    const float cw = std::cos(w0), sw = std::sin(w0);
    const float A = std::pow(10.0f, std::clamp(db, -18.0f, 18.0f) / 40.0f);
    const float al = sw / (2.0f * 1.1f);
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

void am_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(AutoMatchState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 150000u;
    r->reserved                 = 0u;
}
int  am_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<AutoMatchState *>(p);
    std::memset(st, 0, sizeof(AutoMatchState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}
void am_reset(void *p) { auto *st = static_cast<AutoMatchState *>(p); const uint32_t sr = st->sr; am_init(p, sr, nullptr, 0u); }
uint32_t am_lat(const void *, uint32_t) { return 0u; }

void am_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<AutoMatchState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const bool  learn_ref = (gp(0u, 0.0f) >= 0.5f);
    const bool  learn_src = (gp(1u, 0.0f) >= 0.5f);
    const float amount    = std::clamp(gp(2u, 1.0f), 0.0f, 1.0f);

    for (uint32_t c = 0u; c < ch; ++c) std::memcpy(ctx->outputs[c], ctx->inputs[c], n * sizeof(float));

    float cur_db[kMatchBands]{};
    measure_8_bands(ctx->inputs[0], n, st->sr, cur_db);

    if (learn_ref) {
        for (uint32_t b = 0u; b < kMatchBands; ++b) st->ref_db[b] = cur_db[b];
        st->has_ref = true;
    } else if (learn_src && st->has_ref) {
        for (uint32_t b = 0u; b < kMatchBands; ++b) {
            st->src_db[b] = cur_db[b];
            /* Only apply correction on bands with real spectral energy (> -45 dBFS) */
            st->corr_db[b] = (st->ref_db[b] > -45.0f && st->src_db[b] > -45.0f)
                                 ? std::clamp(st->ref_db[b] - st->src_db[b], -18.0f, 18.0f)
                                 : 0.0f;
        }
    }

    if (st->has_ref && !learn_ref && amount > 1e-3f) {
        for (uint32_t c = 0u; c < ch; ++c) {
            for (uint32_t b = 0u; b < kMatchBands; ++b) {
                run_bell(st->eq[c][b], ctx->outputs[c], n, kBandHz[b], st->corr_db[b] * amount, st->sr);
            }
        }
    }

    /* Telemetry: 4-zone Tonal Balance Radar (Low, LowMid, HiMid, High) */
    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 4u) {
        ctx->telemetry_out[0] = 0.5f * (cur_db[0] + cur_db[1]);
        ctx->telemetry_out[1] = 0.5f * (cur_db[2] + cur_db[3]);
        ctx->telemetry_out[2] = 0.5f * (cur_db[4] + cur_db[5]);
        ctx->telemetry_out[3] = 0.5f * (cur_db[6] + cur_db[7]);
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x07, 0x00, 0x01, 0x41, 0x55, 0x54, 0x4F, 0x4D, 0x41, 0x54, 0x43, 0x48, 0x00, 0x01, 0x07 },
    "AutoMatch-TonalRadarEQ",
    CFX_CAT_EQ | CFX_CAT_SPECTRAL,
    kNumParams,
    am_mem_req, am_init, am_reset, am_process, nullptr, am_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
