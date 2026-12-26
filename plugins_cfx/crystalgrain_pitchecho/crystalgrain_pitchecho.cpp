/*
 * #33 CrystalGrain-PitchEcho.cfx — Granular Reverse-Splicer & Pitch-Shifted Interval Echo (-24..+24 st)
 *                                  Hann-Windowed Dual Grains (10..500 ms) + Recycle Feedback
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 6u;
constexpr uint32_t kBufSize   = 32768u;
constexpr uint32_t kBufMask   = kBufSize - 1u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct CrystalGrainState {
    uint32_t sr = 48000u;
    float    buf[2][kBufSize]{};
    uint32_t wpos = 0u;
    float    gph = 0.0f;
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

static float read_frac(const float *b, float pos) noexcept {
    float p = pos;
    while (p < 0.0f) p += static_cast<float>(kBufSize);
    while (p >= static_cast<float>(kBufSize)) p -= static_cast<float>(kBufSize);
    const uint32_t i0 = static_cast<uint32_t>(p) & kBufMask;
    const uint32_t i1 = (i0 + 1u) & kBufMask;
    const float f = p - std::floor(p);
    return b[i0] + f * (b[i1] - b[i0]);
}

void cg_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(CrystalGrainState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 140000u;
    r->reserved                 = 0u;
}

int cg_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<CrystalGrainState *>(p);
    std::memset(st, 0, sizeof(CrystalGrainState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}

void cg_reset(void *p) { auto *st = static_cast<CrystalGrainState *>(p); const uint32_t sr = st->sr; cg_init(p, sr, nullptr, 0u); }
uint32_t cg_lat(const void *, uint32_t) { return 0u; }

void cg_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<CrystalGrainState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float pitch_st = std::clamp(gp(0u, 12.0f), -24.0f, 24.0f);
    const float splice_ms = std::clamp(gp(1u, 60.0f), 10.0f, 450.0f);
    const bool  reverse  = (gp(2u, 1.0f) >= 0.5f);
    const float recycle  = std::clamp(gp(3u, 0.35f), 0.0f, 0.85f);
    const float mix      = std::clamp(gp(4u, 0.65f), 0.0f, 1.0f);

    const float fs    = static_cast<float>(st->sr);
    const float ratio = std::pow(2.0f, pitch_st / 12.0f);
    const float grain = std::clamp(splice_ms * 0.001f * fs, 256.0f, 12000.0f);
    /* Forward: pos = base - ph*grain with d(pos)/dt = +ratio; Reverse: d(pos)/dt = -ratio */
    const float ph_inc = reverse ? ((1.0f + ratio) / grain) : ((1.0f - ratio) / grain);

    for (uint32_t i = 0u; i < n; ++i) {
        st->gph += ph_inc;
        st->gph -= std::floor(st->gph);
        const float ph1 = st->gph;
        float ph2 = ph1 + 0.5f;
        if (ph2 >= 1.0f) ph2 -= 1.0f;
        const float w1 = 0.5f * (1.0f - std::cos(kTwoPi * ph1));
        const float w2 = 1.0f - w1;
        const float base = static_cast<float>(st->wpos) - 8.0f;

        for (uint32_t c = 0u; c < ch; ++c) {
            const float dry = ctx->inputs[c][i];
            const float gr = read_frac(st->buf[c], base - ph1 * grain) * w1 +
                             read_frac(st->buf[c], base - ph2 * grain) * w2;
            st->buf[c][st->wpos & kBufMask] = fd(dry + std::tanh(gr * recycle));
            ctx->outputs[c][i] = dry * (1.0f - mix) + gr * mix;
        }
        ++st->wpos;
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 2u) {
        ctx->telemetry_out[0] = pitch_st;
        ctx->telemetry_out[1] = reverse ? 1.0f : 0.0f;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x33, 0x00, 0x01, 0x43, 0x52, 0x59, 0x53, 0x54, 0x41, 0x4C, 0x47, 0x52, 0x4E, 0x33, 0x33 },
    "CrystalGrain-PitchEcho",
    CFX_CAT_SPATIAL | CFX_CAT_SPECTRAL,
    kNumParams,
    cg_mem_req, cg_init, cg_reset, cg_process, nullptr, cg_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
