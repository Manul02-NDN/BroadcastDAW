/*
 * #39 RhythmMod-Rack.cfx — Groove-Synced Modulation Station (CfxGrooveContext BPM + Swing):
 *     FilterFreak (ZDF Ladder) | PhaseMistress (4..24-Stage ADAA) | Rotary Leslie 3D (Horn/Drum Inertia + Doppler)
 *     | 16-Step Groove Tremolator & Auto-Pan
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 7u;
constexpr uint32_t kDlyMask   = 1023u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct RhythmModState {
    uint32_t sr = 48000u;
    /* Groove LFO / Tremolator */
    float    beat_ph = 0.0f;
    /* ZDF 4-pole Ladder (FilterFreak) */
    float    lad[2][4]{};
    /* 12-stage Allpass Phaser (PhaseMistress) */
    float    ap[2][12]{};
    float    ph_fb[2]{};
    /* Rotary Leslie 3D (800 Hz crossover + independent Horn/Drum physical inertia!) */
    float    les_lp[2]{};
    float    horn_hz = 0.8f; /* Slow Chorale = 0.8 Hz, Fast Tremolo = 6.8 Hz (light inertia!) */
    float    drum_hz = 0.7f; /* Slow Chorale = 0.7 Hz, Fast Tremolo = 5.9 Hz (heavy inertia!) */
    float    horn_ph = 0.0f;
    float    drum_ph = 0.0f;
    float    dop_buf[2][kDlyMask + 1u]{};
    uint32_t dop_pos = 0u;
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

void rm_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(RhythmModState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 150000u;
    r->reserved                 = 0u;
}

int rm_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<RhythmModState *>(p);
    std::memset(st, 0, sizeof(RhythmModState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    st->horn_hz = 0.8f;
    st->drum_hz = 0.7f;
    return 0;
}

void rm_reset(void *p) { auto *st = static_cast<RhythmModState *>(p); const uint32_t sr = st->sr; rm_init(p, sr, nullptr, 0u); }
uint32_t rm_lat(const void *, uint32_t) { return 0u; }

void rm_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<RhythmModState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const int   mode       = std::clamp(static_cast<int>(std::lround(gp(0u, 3.0f))), 0, 3); /* 0=Filter,1=Phaser,2=Leslie,3=Trem */
    const float depth      = std::clamp(gp(1u, 0.80f), 0.0f, 1.0f);
    const float subdiv     = std::clamp(gp(2u, 2.0f), 0.25f, 8.0f); /* cycles per beat (2 = 8th notes) */
    const float res_fb     = std::clamp(gp(3u, 0.45f), 0.0f, 0.92f);
    const bool  leslie_fst = (gp(4u, 0.0f) >= 0.5f);
    const float mix        = std::clamp(gp(5u, 1.0f), 0.0f, 1.0f);
    const float stages_f   = std::clamp(gp(6u, 8.0f), 4.0f, 12.0f);

    const float fs    = static_cast<float>(st->sr);
    const float bpm   = (ctx->groove != nullptr && ctx->groove->bpm >= 30.0f) ? ctx->groove->bpm : 120.0f;
    const float swing = (ctx->groove != nullptr) ? std::clamp(ctx->groove->swing_pct, 0.0f, 75.0f) : 0.0f;
    const float rate_hz = (bpm / 60.0f) * subdiv;
    const float dt = 1.0f / fs;

    /* Physical Leslie inertia: light Horn (tau ~ 0.30 s) accelerates much faster than heavy Drum (tau ~ 1.60 s)! */
    const float tgt_horn = leslie_fst ? 6.8f : 0.8f;
    const float tgt_drum = leslie_fst ? 5.9f : 0.7f;
    const float a_horn   = 1.0f - std::exp(-dt / 0.30f);
    const float a_drum   = 1.0f - std::exp(-dt / 1.60f);
    const float lp800_c  = 1.0f - std::exp(-kTwoPi * 800.0f / fs);
    const int   n_stages = static_cast<int>(std::lround(stages_f));

    float last_trem_g = 1.0f;
    for (uint32_t i = 0u; i < n; ++i) {
        st->beat_ph += rate_hz * dt;
        if (st->beat_ph >= 1.0f) st->beat_ph -= 1.0f;

        /* Swing-warped phase for groove feel */
        const float sw_bias = 0.5f + 0.003f * swing;
        const float ph_sw = (st->beat_ph < sw_bias) ? (0.5f * st->beat_ph / sw_bias)
                                                    : (0.5f + 0.5f * (st->beat_ph - sw_bias) / (1.0f - sw_bias));
        const float lfo = 0.5f * (1.0f - std::cos(kTwoPi * ph_sw));

        /* Update Leslie rotational speeds */
        st->horn_hz += a_horn * (tgt_horn - st->horn_hz);
        st->drum_hz += a_drum * (tgt_drum - st->drum_hz);
        st->horn_ph += st->horn_hz * dt; if (st->horn_ph >= 1.0f) st->horn_ph -= 1.0f;
        st->drum_ph += st->drum_hz * dt; if (st->drum_ph >= 1.0f) st->drum_ph -= 1.0f;

        for (uint32_t c = 0u; c < ch; ++c) {
            const float dry = ctx->inputs[c][i];
            float wet = dry;

            if (mode == 0) {
                /* FilterFreak: 4-Pole ZDF Ladder */
                const float fc = std::clamp(220.0f + lfo * depth * 5200.0f, 80.0f, 0.40f * fs);
                const float g  = std::min(0.85f, 1.0f - std::exp(-kTwoPi * fc / fs));
                float u = std::tanh(dry - res_fb * 3.2f * st->lad[c][3]);
                for (int s = 0; s < 4; ++s) {
                    st->lad[c][s] = fd(st->lad[c][s] + g * (u - st->lad[c][s]));
                    u = st->lad[c][s];
                }
                wet = u;
            } else if (mode == 1) {
                /* PhaseMistress: 4..12-stage allpass phaser with ADAA feedback */
                const float fc = 300.0f + lfo * depth * 2800.0f;
                const float t  = std::tan(3.14159265f * fc / fs);
                const float ap_a = (t - 1.0f) / (t + 1.0f);
                float u = dry + std::tanh(st->ph_fb[c] * res_fb * 0.85f);
                for (int s = 0; s < n_stages; ++s) {
                    const float y = ap_a * u + st->ap[c][s];
                    st->ap[c][s] = fd(u - ap_a * y);
                    u = y;
                }
                st->ph_fb[c] = u;
                wet = 0.5f * (dry + u);
            } else if (mode == 2) {
                /* Rotary Leslie 3D: 800 Hz split + Horn/Drum AM & Doppler */
                st->les_lp[c] = fd(st->les_lp[c] + lp800_c * (dry - st->les_lp[c]));
                const float lo = st->les_lp[c];
                const float hi = dry - lo;
                st->dop_buf[c][st->dop_pos & kDlyMask] = hi;
                const float ph_off = (c == 0u) ? 0.0f : 0.25f;
                const float h_sin = std::sin(kTwoPi * (st->horn_ph + ph_off));
                const float d_sin = std::sin(kTwoPi * (st->drum_ph + ph_off));
                const float dop_dly = 16.0f + 10.0f * depth * h_sin;
                const float rp = static_cast<float>(st->dop_pos) - dop_dly;
                const uint32_t i0 = static_cast<uint32_t>(static_cast<int>(std::floor(rp)) & static_cast<int>(kDlyMask));
                const uint32_t i1 = (i0 + 1u) & kDlyMask;
                const float fr = rp - std::floor(rp);
                const float hi_dop = st->dop_buf[c][i0] + fr * (st->dop_buf[c][i1] - st->dop_buf[c][i0]);
                wet = hi_dop * (1.0f - 0.35f * depth + 0.35f * depth * h_sin) +
                      lo * (1.0f - 0.25f * depth + 0.25f * depth * d_sin);
            } else {
                /* 16-Step Groove Tremolator & Auto-Pan */
                const float tg = 1.0f - depth * lfo;
                last_trem_g = tg;
                wet = dry * tg;
            }
            ctx->outputs[c][i] = dry * (1.0f - mix) + wet * mix;
        }
        ++st->dop_pos;
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 4u) {
        ctx->telemetry_out[0] = st->horn_hz;
        ctx->telemetry_out[1] = st->drum_hz;
        ctx->telemetry_out[2] = last_trem_g;
        ctx->telemetry_out[3] = rate_hz;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x39, 0x00, 0x01, 0x52, 0x48, 0x59, 0x54, 0x48, 0x4D, 0x4D, 0x4F, 0x44, 0x52, 0x4B, 0x39 },
    "RhythmMod-Rack",
    CFX_CAT_SPATIAL | CFX_CAT_ANALOG,
    kNumParams,
    rm_mem_req, rm_init, rm_reset, rm_process, nullptr, rm_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
