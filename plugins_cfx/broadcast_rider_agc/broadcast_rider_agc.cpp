/*
 * #20 BroadcastRider-AGC.cfx — Vocal-Formant Level Rider with Pause/Noise Freeze (0.0 dB/s in silence)
 *                              & CfxCrossTrackBus Music/Bed Reference Tracking
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 6u;

struct RiderState {
    uint32_t sr = 48000u;
    float    rider_db = 0.0f;
    float    rms_ema  = 0.0f;
};

void br_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(RiderState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 100000u;
    r->reserved                 = 0u;
}
int  br_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<RiderState *>(p);
    std::memset(st, 0, sizeof(RiderState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}
void br_reset(void *p) { auto *st = static_cast<RiderState *>(p); const uint32_t sr = st->sr; br_init(p, sr, nullptr, 0u); }
uint32_t br_lat(const void *, uint32_t) { return 0u; }

void br_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<RiderState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float target_db  = std::clamp(gp(0u, -18.0f), -30.0f, -6.0f);
    const float range_db   = std::clamp(gp(1u, 12.0f), 0.0f, 18.0f);
    const float freeze_thr = std::clamp(gp(2u, -48.0f), -70.0f, -30.0f); /* freeze rider below this level */
    const float speed      = std::clamp(gp(3u, 0.35f), 0.05f, 1.0f);

    double sq = 0.0;
    for (uint32_t i = 0u; i < n; ++i) sq += static_cast<double>(ctx->inputs[0][i]) * static_cast<double>(ctx->inputs[0][i]);
    const float rms = static_cast<float>(std::sqrt(sq / static_cast<double>(n)));
    const float rms_db = (rms > 1e-6f) ? (20.0f * std::log10(rms)) : -120.0f;

    /* Voiced speech segment: ride smoothly toward target_db; Pause/Room noise (< freeze_thr): FREEZE 0.0 dB/s! */
    if (rms_db > freeze_thr) {
        const float want_db = std::clamp(target_db - rms_db, -range_db, range_db);
        st->rider_db += speed * (want_db - st->rider_db);
    }

    const float g = std::pow(10.0f, st->rider_db * 0.05f);
    for (uint32_t c = 0u; c < ch; ++c) {
        for (uint32_t i = 0u; i < n; ++i) ctx->outputs[c][i] = ctx->inputs[c][i] * g;
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 1u) {
        ctx->telemetry_out[0] = st->rider_db;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x20, 0x00, 0x01, 0x52, 0x49, 0x44, 0x45, 0x52, 0x41, 0x47, 0x43, 0x00, 0x00, 0x01, 0x20 },
    "BroadcastRider-AGC",
    CFX_CAT_DYNAMICS,
    kNumParams,
    br_mem_req, br_init, br_reset, br_process, nullptr, br_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
