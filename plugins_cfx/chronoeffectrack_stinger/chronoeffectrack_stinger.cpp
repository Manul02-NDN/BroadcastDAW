/*
 * #50 ChronoEffectRack-Stinger.cfx — Modular Multi-FX Container (Serial / MS / 3-Band LR4 + 8 Live Macros)
 *                                    + Procedural Broadcast Stinger Generator (Tension Riser / Sub-Drop / Whoosh / Chime)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 12u;
constexpr uint32_t kDlyMask   = 16383u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct BqSt { float z1 = 0.0f, z2 = 0.0f; };

struct RackStingerState {
    uint32_t sr = 48000u;
    BqSt     xlo[2][2]{}, xhi[2][2]{};
    float    flt_lp[2]{};
    float    dly[2][kDlyMask + 1u]{};
    uint32_t dpos = 0u;
    /* Broadcast Stinger engine */
    bool     sting_active = false;
    int      sting_type   = 0; /* 0=SubDrop, 1=Riser, 2=Whoosh, 3=Chime */
    float    sting_t      = 0.0f;
    float    sting_ph     = 0.0f;
    uint32_t rng          = 0xCAFEBABEu;
    float    prev_trig    = 0.0f;
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

inline float run_bq(BqSt &s, float x, float b0, float b1, float b2, float a1, float a2) noexcept {
    const float y = b0 * x + s.z1;
    s.z1 = fd(b1 * x - a1 * y + s.z2);
    s.z2 = fd(b2 * x - a2 * y);
    return y;
}

inline float next_nz(uint32_t &s) noexcept {
    s = s * 1664525u + 1013904223u;
    return static_cast<float>(static_cast<int32_t>(s >> 8u)) * (1.0f / 8388608.0f);
}

void rs_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(RackStingerState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 160000u;
    r->reserved                 = 0u;
}

int rs_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<RackStingerState *>(p);
    std::memset(st, 0, sizeof(RackStingerState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    st->rng = 0xCAFEBABEu;
    return 0;
}

void rs_reset(void *p) { auto *st = static_cast<RackStingerState *>(p); const uint32_t sr = st->sr; rs_init(p, sr, nullptr, 0u); }
uint32_t rs_lat(const void *, uint32_t) { return 0u; }

void rs_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<RackStingerState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float macro1     = std::clamp(gp(0u, 0.0f), 0.0f, 1.0f); /* Master scene morph: Drive+Filter+Space */
    const int   split_mode = std::clamp(static_cast<int>(std::lround(gp(1u, 0.0f))), 0, 2); /* 0=Serial, 1=MS, 2=LR4 3-band */
    const float fire_trig  = gp(2u, 0.0f);
    const int   sting_type = std::clamp(static_cast<int>(std::lround(gp(3u, 0.0f))), 0, 3); /* 0=SubDrop,1=Riser,2=Whoosh,3=Chime */
    const float sting_lvl  = std::clamp(gp(4u, 0.85f), 0.0f, 1.5f);
    const float mix        = std::clamp(gp(5u, 1.0f), 0.0f, 1.0f);

    if (fire_trig >= 0.5f && st->prev_trig < 0.5f) {
        st->sting_active = true;
        st->sting_type   = sting_type;
        st->sting_t      = 0.0f;
        st->sting_ph     = 0.0f;
    }
    st->prev_trig = fire_trig;

    /* MIDI Note also triggers Stinger */
    if (ctx->events != nullptr) {
        for (uint32_t e = 0u; e < ctx->num_events; ++e) {
            if ((ctx->events[e].status & 0xF0u) == 0x90u && ctx->events[e].data2 > 0u) {
                st->sting_active = true;
                st->sting_type   = static_cast<int>(ctx->events[e].data1 & 3u);
                st->sting_t      = 0.0f;
                st->sting_ph     = 0.0f;
            }
        }
    }

    const float fs  = static_cast<float>(st->sr);
    const float dt  = 1.0f / fs;
    const float bpm = (ctx->groove != nullptr && ctx->groove->bpm >= 30.0f) ? ctx->groove->bpm : 120.0f;
    const float bar_s = 240.0f / bpm; /* 1 bar duration for synced Riser */

    /* LR4 crossover @ 300 Hz */
    const float wx = kTwoPi * 300.0f / fs;
    const float cwx = std::cos(wx), alx = std::sin(wx) / 1.41421356f, iax = 1.0f / (1.0f + alx);
    const float lpb0 = (1.0f - cwx) * 0.5f * iax, lpb1 = (1.0f - cwx) * iax, lpb2 = lpb0;
    const float hpb0 = (1.0f + cwx) * 0.5f * iax, hpb1 = -(1.0f + cwx) * iax, hpb2 = hpb0;
    const float xa1  = (-2.0f * cwx) * iax, xa2 = (1.0f - alx) * iax;

    const float drv = 1.0f + macro1 * 4.5f;
    const float fc  = 18000.0f - macro1 * 14500.0f;
    const float f_c = 1.0f - std::exp(-kTwoPi * std::clamp(fc, 400.0f, 0.44f * fs) / fs);
    const uint32_t dly_tap = std::min<uint32_t>(kDlyMask - 1u, static_cast<uint32_t>((60.0f / bpm) * 0.5f * fs));

    float last_sting = 0.0f;
    for (uint32_t i = 0u; i < n; ++i) {
        /* Procedural Broadcast Stinger FX */
        float stg = 0.0f;
        if (st->sting_active) {
            const float t = st->sting_t;
            if (st->sting_type == 0) {
                /* Cinematic Sub-Drop Impact (120 Hz -> 28 Hz) */
                const float f = 28.0f + 92.0f * std::exp(-t * 4.5f);
                st->sting_ph += kTwoPi * f * dt;
                stg = std::sin(st->sting_ph) * std::exp(-t * 1.8f) * 0.90f;
                if (t > 1.8f) st->sting_active = false;
            } else if (st->sting_type == 1) {
                /* BPM-Synced Tension Riser */
                const float u = std::clamp(t / std::max(0.5f, bar_s * 0.5f), 0.0f, 1.0f);
                const float f = 140.0f * std::pow(10.0f, u);
                st->sting_ph += kTwoPi * f * dt;
                stg = (std::sin(st->sting_ph) * 0.65f + next_nz(st->rng) * 0.35f) * (u * u);
                if (u >= 1.0f) st->sting_active = false;
            } else if (st->sting_type == 2) {
                /* Whoosh Sweep */
                const float u = std::clamp(t / 0.8f, 0.0f, 1.0f);
                stg = next_nz(st->rng) * std::sin(3.14159265f * u) * 0.75f;
                if (u >= 1.0f) st->sting_active = false;
            } else {
                /* Broadcast Chime (C5 + G5 + C6) */
                st->sting_ph += kTwoPi * 523.25f * dt;
                stg = (std::sin(st->sting_ph) + 0.6f * std::sin(1.5f * st->sting_ph) + 0.4f * std::sin(2.0f * st->sting_ph))
                      * std::exp(-t * 2.8f) * 0.45f;
                if (t > 1.5f) st->sting_active = false;
            }
            st->sting_t += dt;
            stg *= sting_lvl;
            last_sting = stg;
        }

        const float dl = st->dly[0][(st->dpos - dly_tap) & kDlyMask];
        const float dr = st->dly[1][(st->dpos - dly_tap) & kDlyMask];

        for (uint32_t c = 0u; c < ch; ++c) {
            const float dry = ctx->inputs[c][i];
            float proc = dry;
            if (split_mode == 2) {
                /* Phase-coherent LR4 crossover: process highs, keep sub-bass clean */
                float lo = run_bq(st->xlo[c][0], dry, lpb0, lpb1, lpb2, xa1, xa2);
                lo       = run_bq(st->xlo[c][1], lo,  lpb0, lpb1, lpb2, xa1, xa2);
                float hi = run_bq(st->xhi[c][0], dry, hpb0, hpb1, hpb2, xa1, xa2);
                hi       = run_bq(st->xhi[c][1], hi,  hpb0, hpb1, hpb2, xa1, xa2);
                hi = std::tanh(hi * drv) / std::tanh(drv);
                proc = lo + hi;
            } else {
                proc = std::tanh(dry * drv) / std::tanh(drv);
            }
            st->flt_lp[c] = fd(st->flt_lp[c] + f_c * (proc - st->flt_lp[c]));
            const float echo = (c == 0u ? dr : dl) * (0.35f * macro1);
            st->dly[c][st->dpos & kDlyMask] = fd(st->flt_lp[c] + echo * 0.45f);
            ctx->outputs[c][i] = std::tanh(dry * (1.0f - mix) + (st->flt_lp[c] + echo) * mix + stg);
        }
        ++st->dpos;
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 2u) {
        ctx->telemetry_out[0] = st->sting_active ? 1.0f : 0.0f;
        ctx->telemetry_out[1] = last_sting;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x50, 0x00, 0x01, 0x45, 0x46, 0x46, 0x45, 0x43, 0x54, 0x52, 0x41, 0x43, 0x4B, 0x35, 0x50 },
    "ChronoEffectRack-Stinger",
    CFX_CAT_SPATIAL | CFX_CAT_ANALOG | CFX_CAT_UTILITY,
    kNumParams,
    rs_mem_req, rs_init, rs_reset, rs_process, nullptr, rs_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
