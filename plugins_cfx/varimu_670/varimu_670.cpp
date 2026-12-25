/*
 * #18 VariMu-TubeMaster670.cfx — Remote-Cutoff Vari-Mu Tube Bus & Surround Compressor (up to 7.1.4)
 *                                with L/R, Lat/Vert (Mid/Side) & Surround Channel Link (Center/LFE weights)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 8u;

struct VariMuState {
    uint32_t sr = 48000u;
    float    env[CFX_MAX_CHANNELS]{};
    float    gr_db = 0.0f;
};

void vm_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(VariMuState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 120000u;
    r->reserved                 = 0u;
}
int  vm_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<VariMuState *>(p);
    std::memset(st, 0, sizeof(VariMuState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}
void vm_reset(void *p) { auto *st = static_cast<VariMuState *>(p); const uint32_t sr = st->sr; vm_init(p, sr, nullptr, 0u); }
uint32_t vm_lat(const void *, uint32_t) { return 0u; }

void vm_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<VariMuState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, static_cast<uint32_t>(CFX_MAX_CHANNELS));
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float ac_thr   = std::clamp(gp(0u, 0.5f), 0.0f, 1.0f);   /* AC Threshold */
    const float dc_bias  = std::clamp(gp(1u, 0.4f), 0.0f, 1.0f);   /* DC Vari-Mu knee */
    const int   tc_idx   = std::clamp(static_cast<int>(std::lround(gp(2u, 1.0f))), 0, 5); /* 6 classic time constants */
    const bool  lat_vert = (gp(3u, 0.0f) >= 0.5f);                 /* Lat/Vert (Mid/Side) mode */
    const float ch_link  = std::clamp(gp(4u, 1.0f), 0.0f, 1.0f);   /* Surround/Stereo Channel Link */
    const float c_weight = std::clamp(gp(5u, 1.0f), 0.0f, 1.0f);   /* Center detector weight (5.1/7.1.4) */
    const float lfe_w    = std::clamp(gp(6u, 0.25f), 0.0f, 1.0f);  /* LFE detector weight */
    const float makeup   = std::pow(10.0f, std::clamp(gp(7u, 0.0f), -12.0f, 18.0f) * 0.05f);

    static constexpr float kAttMs[6] = { 0.2f, 0.2f, 0.4f, 0.8f, 0.4f, 0.2f };
    static constexpr float kRelMs[6] = { 300.0f, 800.0f, 2000.0f, 5000.0f, 1200.0f, 2500.0f };
    const float att_c = 1.0f - std::exp(-1.0f / std::max(1.0f, kAttMs[tc_idx] * 0.001f * static_cast<float>(st->sr)));
    const float rel_c = 1.0f - std::exp(-1.0f / std::max(1.0f, kRelMs[tc_idx] * 0.001f * static_cast<float>(st->sr)));
    const float drive_scale = 1.0f + ac_thr * 8.0f;

    for (uint32_t i = 0u; i < n; ++i) {
        float work[CFX_MAX_CHANNELS]{};
        for (uint32_t c = 0u; c < ch; ++c) work[c] = ctx->inputs[c][i];
        if (lat_vert && ch >= 2u) {
            const float m = 0.70710678f * (work[0] + work[1]);
            const float s = 0.70710678f * (work[0] - work[1]);
            work[0] = m; work[1] = s;
        }

        float linked_det = 0.0f;
        for (uint32_t c = 0u; c < ch; ++c) {
            float w = 1.0f;
            if (ch >= 6u && c == 2u) w = c_weight; /* Center */
            if (ch >= 6u && c == 3u) w = lfe_w;    /* LFE */
            linked_det = std::max(linked_det, std::fabs(work[c]) * w);
        }

        float max_gr = 0.0f;
        for (uint32_t c = 0u; c < ch; ++c) {
            const float det = std::fabs(work[c]) * (1.0f - ch_link) + linked_det * ch_link;
            st->env[c] += ((det > st->env[c]) ? att_c : rel_c) * (det - st->env[c]);
            /* Smooth progressive Vari-Mu remote-cutoff curve: 1.2:1 at low levels -> 20:1 on loud peaks */
            const float x = st->env[c] * drive_scale;
            const float gr_lin = 1.0f / (1.0f + std::pow(x, 1.35f + 0.65f * dc_bias));
            const float gr_db = (gr_lin > 1e-6f) ? (20.0f * std::log10(gr_lin)) : -60.0f;
            if (gr_db < max_gr) max_gr = gr_db;
            work[c] *= gr_lin * makeup;
        }
        st->gr_db = max_gr;

        if (lat_vert && ch >= 2u) {
            const float l = 0.70710678f * (work[0] + work[1]);
            const float r = 0.70710678f * (work[0] - work[1]);
            work[0] = l; work[1] = r;
        }
        for (uint32_t c = 0u; c < ch; ++c) ctx->outputs[c][i] = work[c];
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 1u) {
        ctx->telemetry_out[0] = st->gr_db;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x18, 0x00, 0x01, 0x56, 0x41, 0x52, 0x49, 0x4D, 0x55, 0x36, 0x37, 0x30, 0x00, 0x01, 0x18 },
    "VariMu-TubeMaster670",
    CFX_CAT_DYNAMICS | CFX_CAT_ANALOG | CFX_CAT_SPATIAL,
    kNumParams,
    vm_mem_req, vm_init, vm_reset, vm_process, nullptr, vm_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
