/*
 * #16 CompOpto-2ADual.cfx — Physical T4B Electro-Optical Cell Model (Silver / Gray)
 *                           with History-Dependent Dual-Stage Release Memory & HF Emphasis
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 6u;

struct CompOptoState {
    uint32_t sr = 48000u;
    float    fast_env    = 0.0f; /* ~60 ms fast initial T4B decay */
    float    slow_memory = 0.0f; /* history-dependent T4B phosphor memory (0.5 .. 4.5 s tail!) */
    float    hf_z        = 0.0f;
    float    gr_db       = 0.0f;
};

void co_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(CompOptoState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 100000u;
    r->reserved                 = 0u;
}
int  co_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<CompOptoState *>(p);
    std::memset(st, 0, sizeof(CompOptoState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}
void co_reset(void *p) { auto *st = static_cast<CompOptoState *>(p); const uint32_t sr = st->sr; co_init(p, sr, nullptr, 0u); }
uint32_t co_lat(const void *, uint32_t) { return 0u; }

void co_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<CompOptoState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float peak_red = std::clamp(gp(0u, 0.5f), 0.0f, 1.0f);   /* Peak Reduction knob */
    const float gain_db  = std::clamp(gp(1u, 0.0f), -12.0f, 24.0f);
    const bool  limit_m  = (gp(2u, 0.0f) >= 0.5f);                 /* Compress vs Limit */
    const bool  gray_t4b = (gp(3u, 0.0f) >= 0.5f);                 /* 0=Silver (faster), 1=Gray (slower) */
    const float hf_emph  = std::clamp(gp(4u, 0.3f), 0.0f, 1.0f);   /* R37 HF Emphasis */

    const float att_c      = 1.0f - std::exp(-1.0f / (static_cast<float>(st->sr) * (gray_t4b ? 0.014f : 0.008f)));
    const float fast_rel_c = 1.0f - std::exp(-1.0f / (static_cast<float>(st->sr) * (gray_t4b ? 0.080f : 0.055f)));
    const float mem_chg_c  = 1.0f - std::exp(-1.0f / (static_cast<float>(st->sr) * 0.65f)); /* charges over ~2s hold */
    const float mem_rel_c  = 1.0f - std::exp(-1.0f / (static_cast<float>(st->sr) * (gray_t4b ? 3.5f : 2.2f)));

    const float thr_db = -4.0f - peak_red * 36.0f;
    const float ratio  = limit_m ? 12.0f : 3.2f;
    const float makeup = std::pow(10.0f, gain_db * 0.05f);

    for (uint32_t i = 0u; i < n; ++i) {
        const float x0 = ctx->inputs[0][i];
        const float hf = x0 - st->hf_z;
        st->hf_z = 0.85f * st->hf_z + 0.15f * x0;
        const float det = std::fabs(x0 + hf * hf_emph * 1.5f);

        st->fast_env += ((det > st->fast_env) ? att_c : fast_rel_c) * (det - st->fast_env);
        /* T4B phosphor memory charges slowly during sustained compression and decays slowly! */
        st->slow_memory += ((st->fast_env > st->slow_memory) ? mem_chg_c : mem_rel_c) * (st->fast_env - st->slow_memory);

        const float eff_env = std::max(st->fast_env, st->slow_memory * 0.85f);
        const float env_db = (eff_env > 1e-6f) ? (20.0f * std::log10(eff_env)) : -120.0f;
        const float over = std::max(0.0f, env_db - thr_db);
        st->gr_db = -over * (1.0f - 1.0f / ratio);
        const float g = std::pow(10.0f, st->gr_db * 0.05f) * makeup;

        for (uint32_t c = 0u; c < ch; ++c) {
            ctx->outputs[c][i] = ctx->inputs[c][i] * g;
        }
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 2u) {
        ctx->telemetry_out[0] = st->gr_db;
        ctx->telemetry_out[1] = st->slow_memory;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x16, 0x00, 0x01, 0x43, 0x4F, 0x4D, 0x50, 0x4F, 0x50, 0x54, 0x4F, 0x32, 0x41, 0x01, 0x16 },
    "CompOpto-2ADual",
    CFX_CAT_DYNAMICS | CFX_CAT_ANALOG,
    kNumParams,
    co_mem_req, co_init, co_reset, co_process, nullptr, co_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
