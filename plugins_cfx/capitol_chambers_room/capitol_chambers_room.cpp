/*
 * #29 CapitolChambers-TrueRoom.cfx — Trapezoidal Concrete Echo Chambers (2/4/6/7 + Live Wood Room)
 *                                    24-Ray Early Reflections + Mic Distance (Near<->Far) + Wall/Mic Voicing
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 7u;
constexpr uint32_t kErMask    = 8191u;
constexpr uint32_t kFdnN      = 8u;
constexpr uint32_t kFdnMask   = 4095u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct CapitolState {
    uint32_t sr = 48000u;
    float    er_buf[kErMask + 1u]{};
    uint32_t er_pos = 0u;
    float    fdn[kFdnN][kFdnMask + 1u]{};
    uint32_t fpos[kFdnN]{};
    float    lp[kFdnN]{};
    float    mic_lp[2]{};
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

void cap_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(CapitolState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 150000u;
    r->reserved                 = 0u;
}

int cap_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<CapitolState *>(p);
    std::memset(st, 0, sizeof(CapitolState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}

void cap_reset(void *p) { auto *st = static_cast<CapitolState *>(p); const uint32_t sr = st->sr; cap_init(p, sr, nullptr, 0u); }
uint32_t cap_lat(const void *, uint32_t) { return 0u; }

void cap_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<CapitolState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const int   chamber   = std::clamp(static_cast<int>(std::lround(gp(0u, 0.0f))), 0, 4); /* Ch 2,4,6,7, Wood */
    const float mic_dist  = std::clamp(gp(1u, 0.5f), 0.0f, 1.0f); /* 0=Near, 1=Far */
    const int   wall_mat  = std::clamp(static_cast<int>(std::lround(gp(2u, 0.0f))), 0, 2); /* Concrete/Tile/Wood */
    const int   mic_type  = std::clamp(static_cast<int>(std::lround(gp(3u, 0.0f))), 0, 1); /* Ribbon/Condenser */
    const float decay     = std::clamp(gp(4u, 1.8f), 0.3f, 8.0f);
    const float mix       = std::clamp(gp(5u, 0.5f), 0.0f, 1.0f);

    static constexpr float kErMs[24] = {
        3.2f, 5.1f, 7.4f, 9.8f, 12.3f, 14.9f, 17.6f, 20.4f,
        23.5f, 26.8f, 30.1f, 33.7f, 37.2f, 41.0f, 44.8f, 48.9f,
        53.1f, 57.5f, 62.0f, 66.8f, 71.7f, 76.9f, 82.3f, 88.0f
    };
    static constexpr uint32_t kFdnLen[kFdnN] = { 863u, 1087u, 1301u, 1559u, 1811u, 2089u, 2381u, 2699u };

    const float fs = static_cast<float>(st->sr);
    const float ch_scale = 0.85f + 0.12f * static_cast<float>(chamber);
    const float dist_offset_ms = 2.0f + 16.0f * mic_dist; /* Near=2 ms, Far=18 ms first reflection */
    const float wall_fc = (wall_mat == 1) ? 13500.0f : ((wall_mat == 0) ? 9000.0f : 5800.0f);
    const float mic_fc  = (mic_type == 0) ? 7500.0f : 16500.0f;
    const float lp_c    = 1.0f - std::exp(-kTwoPi * std::min(wall_fc, 0.44f * fs) / fs);
    const float ml_c    = 1.0f - std::exp(-kTwoPi * std::min(mic_fc, 0.44f * fs) / fs);
    const float fb_g    = std::clamp(std::pow(10.0f, -3.0f * (1700.0f / fs) / decay), 0.25f, 0.95f);

    uint32_t er_taps[24]{};
    for (int r = 0; r < 24; ++r) {
        er_taps[r] = std::min<uint32_t>(kErMask - 1u, static_cast<uint32_t>((dist_offset_ms + kErMs[r] * ch_scale) * 0.001f * fs));
    }
    const float direct_w  = 1.0f - 0.55f * mic_dist;
    const float diffuse_w = 0.35f + 0.85f * mic_dist;

    for (uint32_t i = 0u; i < n; ++i) {
        const float in_l = ctx->inputs[0][i];
        const float in_r = (ch > 1u) ? ctx->inputs[1][i] : in_l;
        const float mono = 0.5f * (in_l + in_r);

        st->er_buf[st->er_pos & kErMask] = mono;
        float erl = 0.0f, err = 0.0f;
        for (int r = 0; r < 24; ++r) {
            const float g = (1.0f / (1.0f + 0.14f * static_cast<float>(r))) * ((r & 2) ? -0.18f : 0.18f);
            const float s = st->er_buf[(st->er_pos - er_taps[r]) & kErMask] * g;
            if ((r & 1) == 0) erl += s;
            else              err += s;
        }
        ++st->er_pos;

        float rd[kFdnN]{};
        float sum = 0.0f;
        for (uint32_t k = 0u; k < kFdnN; ++k) {
            const float raw = st->fdn[k][(st->fpos[k] - kFdnLen[k]) & kFdnMask];
            st->lp[k] = fd(st->lp[k] + lp_c * (raw - st->lp[k]));
            rd[k] = st->lp[k] * fb_g;
            sum += rd[k];
        }
        const float hs = 0.25f * sum;
        float tl = 0.0f, tr = 0.0f;
        for (uint32_t k = 0u; k < kFdnN; ++k) {
            const float inj = ((k & 1u) == 0u ? erl : err) * 0.5f;
            st->fdn[k][st->fpos[k] & kFdnMask] = fd((rd[k] - hs) + inj);
            ++st->fpos[k];
            if ((k & 1u) == 0u) tl += rd[k];
            else                tr += rd[k];
        }

        float wl = erl * 0.7f + tl * 0.35f * diffuse_w;
        float wr = err * 0.7f + tr * 0.35f * diffuse_w;
        st->mic_lp[0] = fd(st->mic_lp[0] + ml_c * (wl - st->mic_lp[0]));
        st->mic_lp[1] = fd(st->mic_lp[1] + ml_c * (wr - st->mic_lp[1]));

        ctx->outputs[0][i] = in_l * (1.0f - mix) * direct_w + st->mic_lp[0] * mix;
        if (ch > 1u) ctx->outputs[1][i] = in_r * (1.0f - mix) * direct_w + st->mic_lp[1] * mix;
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 2u) {
        ctx->telemetry_out[0] = dist_offset_ms + kErMs[0] * ch_scale;
        ctx->telemetry_out[1] = diffuse_w;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x29, 0x00, 0x01, 0x43, 0x41, 0x50, 0x49, 0x54, 0x4F, 0x4C, 0x43, 0x48, 0x4D, 0x42, 0x29 },
    "CapitolChambers-TrueRoom",
    CFX_CAT_SPATIAL,
    kNumParams,
    cap_mem_req, cap_init, cap_reset, cap_process, nullptr, cap_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
