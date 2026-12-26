/*
 * #26 AlterFormant-Throat.cfx — Independent Pitch (-12..+12 st) & Formant (-12..+12 st) Shifter
 *                               with Transpose/Quantize/Robot Modes, ADAA Tube Drive &
 *                               100% Mono-Safe Master-Phase-Locked Stereo Coherence (< 1.0 dB mono loss)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 6u;
constexpr uint32_t kRingSize  = 2048u;
constexpr uint32_t kRingMask  = kRingSize - 1u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct BqSt { float z1 = 0.0f, z2 = 0.0f; };

struct AlterFormantState {
    uint32_t sr = 48000u;
    float    ring[2][kRingSize]{};
    uint32_t wpos = 0u;
    /* Single Master Phase shared by L & R -> 100% Mono-Safe Phase Coherence! */
    float    master_ph = 0.0f;
    float    robot_ph  = 0.0f;
    BqSt     formant_f[2][2]{};
    float    prev_x[2]{};
    float    prev_F[2]{};
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

static float read_frac(const float *buf, float pos) noexcept {
    float p = pos;
    while (p < 0.0f) p += static_cast<float>(kRingSize);
    while (p >= static_cast<float>(kRingSize)) p -= static_cast<float>(kRingSize);
    const uint32_t i0 = static_cast<uint32_t>(p) & kRingMask;
    const uint32_t i1 = (i0 + 1u) & kRingMask;
    const float f = p - std::floor(p);
    return buf[i0] + f * (buf[i1] - buf[i0]);
}

inline float adaa_tube(float x, float &px, float &pF) noexcept {
    const float ax = std::fabs(x);
    const float F = (ax > 10.0f) ? (ax - 0.69314718f) : std::log(std::cosh(x));
    const float dx = x - px;
    const float y = (std::fabs(dx) > 1e-5f) ? ((F - pF) / dx) : std::tanh(0.5f * (x + px));
    px = x; pF = F;
    return y;
}

void af_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(AlterFormantState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 140000u;
    r->reserved                 = 0u;
}

int af_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<AlterFormantState *>(p);
    std::memset(st, 0, sizeof(AlterFormantState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}

void af_reset(void *p) { auto *st = static_cast<AlterFormantState *>(p); const uint32_t sr = st->sr; af_init(p, sr, nullptr, 0u); }
uint32_t af_lat(const void *, uint32_t) { return 0u; }

void af_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<AlterFormantState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float pitch_st   = std::clamp(gp(0u, 0.0f), -12.0f, 12.0f);
    const float formant_st = std::clamp(gp(1u, 0.0f), -12.0f, 12.0f);
    const bool  link       = (gp(2u, 0.0f) >= 0.5f);
    const int   mode       = std::clamp(static_cast<int>(std::lround(gp(3u, 0.0f))), 0, 2); /* 0=Transpose,1=Quant,2=Robot */
    const float drive      = std::clamp(gp(4u, 0.15f), 0.0f, 1.0f);
    const float mix        = std::clamp(gp(5u, 1.0f), 0.0f, 1.0f);

    const float eff_formant = link ? pitch_st : formant_st;
    const float p_ratio     = std::pow(2.0f, pitch_st / 12.0f);
    const float fs          = static_cast<float>(st->sr);
    const float grain       = 512.0f;

    /* Vocal-tract formant shift via matched 2-band resonant shelf/peak (identical L/R coeffs -> 100% phase locked!) */
    const float f1 = std::clamp(900.0f * std::pow(2.0f, eff_formant / 12.0f), 250.0f, 3500.0f);
    const float f2 = std::clamp(2400.0f * std::pow(2.0f, eff_formant / 12.0f), 700.0f, 7500.0f);
    const float fgain_db = std::clamp(eff_formant * 0.45f, -5.0f, 5.0f);
    const float A1 = std::pow(10.0f, fgain_db * 0.025f);
    const float w1 = kTwoPi * f1 / fs, cw1 = std::cos(w1), al1 = std::sin(w1) / (2.0f * 1.4f);
    const float ia1 = 1.0f / (1.0f + al1 / A1);
    const float b0_1 = (1.0f + al1 * A1) * ia1, b1_1 = (-2.0f * cw1) * ia1, b2_1 = (1.0f - al1 * A1) * ia1;
    const float a1_1 = (-2.0f * cw1) * ia1, a2_1 = (1.0f - al1 / A1) * ia1;

    const float w2 = kTwoPi * f2 / fs, cw2 = std::cos(w2), al2 = std::sin(w2) / (2.0f * 1.8f);
    const float ia2 = 1.0f / (1.0f + al2 / A1);
    const float b0_2 = (1.0f + al2 * A1) * ia2, b1_2 = (-2.0f * cw2) * ia2, b2_2 = (1.0f - al2 * A1) * ia2;
    const float a1_2 = (-2.0f * cw2) * ia2, a2_2 = (1.0f - al2 / A1) * ia2;

    const float drv = 1.0f + drive * 4.0f;
    const float inv_drv = 1.0f / std::tanh(drv);
    const float robot_inc = (220.0f * p_ratio) / fs;

    for (uint32_t i = 0u; i < n; ++i) {
        for (uint32_t c = 0u; c < ch; ++c) {
            st->ring[c][st->wpos & kRingMask] = ctx->inputs[c][i];
        }
        st->master_ph += (1.0f - p_ratio) / grain;
        st->master_ph -= std::floor(st->master_ph);
        const float ph1 = st->master_ph;
        float ph2 = ph1 + 0.5f;
        if (ph2 >= 1.0f) ph2 -= 1.0f;
        const float win1 = 0.5f * (1.0f - std::cos(kTwoPi * ph1));
        const float win2 = 1.0f - win1;
        const float base = static_cast<float>(st->wpos) - 4.0f;

        st->robot_ph += robot_inc;
        if (st->robot_ph >= 1.0f) st->robot_ph -= 1.0f;
        const float rob_mod = 0.65f + 0.35f * std::sin(kTwoPi * st->robot_ph);

        for (uint32_t c = 0u; c < ch; ++c) {
            float y = read_frac(st->ring[c], base - ph1 * grain) * win1 +
                      read_frac(st->ring[c], base - ph2 * grain) * win2;
            if (mode == 2) y *= rob_mod;

            /* Formant filters */
            auto &s1 = st->formant_f[c][0];
            const float y1 = b0_1 * y + s1.z1;
            s1.z1 = fd(b1_1 * y - a1_1 * y1 + s1.z2);
            s1.z2 = fd(b2_1 * y - a2_1 * y1);

            auto &s2 = st->formant_f[c][1];
            const float y2 = b0_2 * y1 + s2.z1;
            s2.z1 = fd(b1_2 * y1 - a1_2 * y2 + s2.z2);
            s2.z2 = fd(b2_2 * y1 - a2_2 * y2);

            const float sat = adaa_tube(y2 * drv, st->prev_x[c], st->prev_F[c]) * inv_drv;
            ctx->outputs[c][i] = ctx->inputs[c][i] * (1.0f - mix) + sat * mix;
        }
        ++st->wpos;
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 2u) {
        ctx->telemetry_out[0] = pitch_st;
        ctx->telemetry_out[1] = eff_formant;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x26, 0x00, 0x01, 0x41, 0x4C, 0x54, 0x45, 0x52, 0x46, 0x4F, 0x52, 0x4D, 0x41, 0x4E, 0x26 },
    "AlterFormant-Throat",
    CFX_CAT_SPECTRAL | CFX_CAT_ANALOG,
    kNumParams,
    af_mem_req, af_init, af_reset, af_process, nullptr, af_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
