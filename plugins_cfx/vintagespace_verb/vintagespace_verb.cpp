/*
 * #28 VintageSpace-70s80sNow.cfx — Unitary 16x16 Householder FDN Algorithmic Reverb (0 smp latency)
 *                                  3 Converter Eras (1970s Dark/Mod, 1980s Digital, NOW 3D) + Vocal Sidechain Ducker
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 8u;
constexpr uint32_t kFdnLines  = 16u;
constexpr uint32_t kLineLen   = 4096u;
constexpr uint32_t kLineMask  = kLineLen - 1u;
constexpr uint32_t kPreMask   = 4095u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct VintageSpaceState {
    uint32_t sr = 48000u;
    float    lines[kFdnLines][kLineLen]{};
    uint32_t pos[kFdnLines]{};
    float    damp_lp[kFdnLines]{};
    float    pre_buf[2][kPreMask + 1u]{};
    uint32_t pre_pos = 0u;
    float    lfo_ph = 0.0f;
    float    duck_env = 0.0f;
    float    era_lp[2]{};
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

void vs_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(VintageSpaceState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 180000u;
    r->reserved                 = 0u;
}

int vs_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<VintageSpaceState *>(p);
    std::memset(st, 0, sizeof(VintageSpaceState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}

void vs_reset(void *p) { auto *st = static_cast<VintageSpaceState *>(p); const uint32_t sr = st->sr; vs_init(p, sr, nullptr, 0u); }
uint32_t vs_lat(const void *, uint32_t) { return 0u; }

void vs_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<VintageSpaceState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const int   era       = std::clamp(static_cast<int>(std::lround(gp(0u, 2.0f))), 0, 2); /* 0=1970s, 1=1980s, 2=NOW */
    const float decay_s   = std::clamp(gp(1u, 2.2f), 0.2f, 12.0f);
    const float pre_ms    = std::clamp(gp(2u, 15.0f), 0.0f, 80.0f);
    const float damp_hz   = std::clamp(gp(3u, 8000.0f), 1000.0f, 18000.0f);
    const float duck_amt  = std::clamp(gp(4u, 0.0f), 0.0f, 1.0f);
    const float mix       = std::clamp(gp(5u, 0.35f), 0.0f, 1.0f);
    const float mod_depth = std::clamp(gp(6u, 0.35f), 0.0f, 1.0f);

    /* Mutually prime delay lengths for lush modal density */
    static constexpr uint32_t kPrimes[kFdnLines] = {
        701u, 811u, 919u, 1031u, 1151u, 1277u, 1409u, 1543u,
        1693u, 1847u, 2003u, 2179u, 2357u, 2543u, 2741u, 2953u
    };

    const float fs = static_cast<float>(st->sr);
    const uint32_t pre_smp = std::min<uint32_t>(kPreMask - 1u, static_cast<uint32_t>(pre_ms * 0.001f * fs));
    const float era_fc = (era == 0) ? 3800.0f : ((era == 1) ? 11500.0f : 19500.0f);
    const float eff_fc = std::min(era_fc, damp_hz);
    const float lp_c   = 1.0f - std::exp(-kTwoPi * std::min(eff_fc, 0.44f * fs) / fs);
    const float out_c  = 1.0f - std::exp(-kTwoPi * std::min(era_fc, 0.44f * fs) / fs);
    const float fb_g   = std::clamp(std::pow(10.0f, -3.0f * (1600.0f / fs) / decay_s), 0.25f, 0.965f);

    float last_duck = 1.0f;
    for (uint32_t i = 0u; i < n; ++i) {
        const float in_l = ctx->inputs[0][i];
        const float in_r = (ch > 1u) ? ctx->inputs[1][i] : in_l;
        const float mono = 0.5f * (in_l + in_r);

        /* Vocal Sidechain Ducker */
        const float am = std::fabs(mono);
        st->duck_env += ((am > st->duck_env) ? 0.05f : 0.0012f) * (am - st->duck_env);
        const float duck_g = 1.0f / (1.0f + st->duck_env * 30.0f * duck_amt);
        last_duck = duck_g;

        /* Pre-delay */
        st->pre_buf[0][st->pre_pos & kPreMask] = in_l;
        st->pre_buf[1][st->pre_pos & kPreMask] = in_r;
        const float pl = st->pre_buf[0][(st->pre_pos - pre_smp) & kPreMask];
        const float pr = st->pre_buf[1][(st->pre_pos - pre_smp) & kPreMask];
        ++st->pre_pos;

        st->lfo_ph += ((era == 0) ? 0.95f : 0.45f) / fs;
        if (st->lfo_ph >= 1.0f) st->lfo_ph -= 1.0f;
        const int mod_off = static_cast<int>(std::lround(std::sin(kTwoPi * st->lfo_ph) * mod_depth * ((era == 0) ? 6.0f : 2.0f)));

        /* Read 16 FDN lines & compute unitary Householder reflection (y = x - (2/N)*sum(x)) */
        float rd[kFdnLines]{};
        float sum = 0.0f;
        for (uint32_t k = 0u; k < kFdnLines; ++k) {
            const uint32_t len = static_cast<uint32_t>(std::max<int>(64, static_cast<int>(kPrimes[k]) + ((k & 1u) ? mod_off : -mod_off)));
            const float raw = st->lines[k][(st->pos[k] - len) & kLineMask];
            st->damp_lp[k] = fd(st->damp_lp[k] + lp_c * (raw - st->damp_lp[k]));
            rd[k] = st->damp_lp[k] * fb_g;
            sum += rd[k];
        }
        const float h_scale = (2.0f / static_cast<float>(kFdnLines)) * sum;

        float wl = 0.0f, wr = 0.0f;
        for (uint32_t k = 0u; k < kFdnLines; ++k) {
            const float inj = ((k & 1u) == 0u ? pl : pr) * 0.25f;
            float nxt = (rd[k] - h_scale) + inj;
            if (era == 0) nxt = std::tanh(nxt * 1.15f); /* 1970s warm converter saturation */
            st->lines[k][st->pos[k] & kLineMask] = fd(nxt);
            ++st->pos[k];
            if ((k & 1u) == 0u) wl += rd[k];
            else                wr += rd[k];
        }
        wl *= 0.35f; wr *= 0.35f;
        if (era < 2) {
            st->era_lp[0] = fd(st->era_lp[0] + out_c * (wl - st->era_lp[0]));
            st->era_lp[1] = fd(st->era_lp[1] + out_c * (wr - st->era_lp[1]));
            wl = st->era_lp[0]; wr = st->era_lp[1];
        }

        ctx->outputs[0][i] = in_l * (1.0f - mix) + wl * mix * duck_g;
        if (ch > 1u) ctx->outputs[1][i] = in_r * (1.0f - mix) + wr * mix * duck_g;
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 2u) {
        ctx->telemetry_out[0] = last_duck;
        ctx->telemetry_out[1] = static_cast<float>(era);
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x28, 0x00, 0x01, 0x56, 0x49, 0x4E, 0x54, 0x53, 0x50, 0x41, 0x43, 0x45, 0x37, 0x30, 0x28 },
    "VintageSpace-70s80sNow",
    CFX_CAT_SPATIAL | CFX_CAT_ANALOG,
    kNumParams,
    vs_mem_req, vs_init, vs_reset, vs_process, nullptr, vs_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
