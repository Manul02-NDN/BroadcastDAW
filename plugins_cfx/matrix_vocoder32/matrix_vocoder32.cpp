/*
 * #27 MatrixVocoder-TalkBox32.cfx — 32-Band Log ZDF Filterbank Vocoder + Formant Shift + Formant Freeze
 *                                   + Unvoiced Sibilant Inject + 8-Voice PolyBLEP Carrier Synth / Sidechain
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 7u;
constexpr uint32_t kBands     = 32u;
constexpr uint32_t kVoices    = 8u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct SvfBand {
    float g = 0.1f, k = 0.25f, a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
    float m_ic1 = 0.0f, m_ic2 = 0.0f;
    float c_ic1 = 0.0f, c_ic2 = 0.0f;
    float env   = 0.0f;
};

struct VocoderState {
    uint32_t sr = 48000u;
    SvfBand  bands[kBands]{};
    float    v_ph[kVoices]{};
    float    v_hz[kVoices]{};
    float    sib_lp = 0.0f;
    float    frozen_energy = 0.0f;
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

inline float poly_blep(float t, float dt) noexcept {
    if (t < dt) {
        const float x = t / dt;
        return x + x - x * x - 1.0f;
    }
    if (t > 1.0f - dt) {
        const float x = (t - 1.0f) / dt;
        return x * x + x + x + 1.0f;
    }
    return 0.0f;
}

static void init_bands(VocoderState *st) noexcept {
    const float fs = static_cast<float>(st->sr);
    for (uint32_t b = 0u; b < kBands; ++b) {
        const float f = std::min(80.0f * std::pow(150.0f, static_cast<float>(b) / static_cast<float>(kBands - 1u)), 0.42f * fs);
        const float g = std::tan(3.14159265f * f / fs);
        const float k = 1.0f / 6.5f;
        const float a1 = 1.0f / (1.0f + g * (g + k));
        st->bands[b].g  = g;
        st->bands[b].k  = k;
        st->bands[b].a1 = a1;
        st->bands[b].a2 = g * a1;
        st->bands[b].a3 = g * g * a1;
    }
}

void voc_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(VocoderState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 32u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 220000u;
    r->reserved                 = 0u;
}

int voc_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<VocoderState *>(p);
    std::memset(st, 0, sizeof(VocoderState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    init_bands(st);
    /* Default rich C-minor9 chord for built-in 8-voice PolyBLEP carrier */
    static constexpr float kChord[kVoices] = { 130.81f, 196.00f, 261.63f, 311.13f, 392.00f, 466.16f, 587.33f, 622.25f };
    for (uint32_t v = 0u; v < kVoices; ++v) st->v_hz[v] = kChord[v];
    return 0;
}

void voc_reset(void *p) { auto *st = static_cast<VocoderState *>(p); const uint32_t sr = st->sr; voc_init(p, sr, nullptr, 0u); }
uint32_t voc_lat(const void *, uint32_t) { return 0u; }

void voc_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<VocoderState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const int   f_shift   = std::clamp(static_cast<int>(std::lround(gp(0u, 0.0f))), -8, 8);
    const float release   = std::clamp(gp(1u, 0.02f), 0.002f, 0.25f);
    const float sib_inj   = std::clamp(gp(2u, 0.15f), 0.0f, 1.0f);
    const bool  freeze    = (gp(3u, 0.0f) >= 0.5f);
    const bool  use_sc    = (gp(4u, 0.0f) >= 0.5f) && (ctx->sidechain != nullptr) && (ctx->sidechain[0] != nullptr);
    const float mix       = std::clamp(gp(5u, 1.0f), 0.0f, 1.0f);
    const float gain      = std::clamp(gp(6u, 3.0f), 0.5f, 8.0f);

    const float fs      = static_cast<float>(st->sr);
    const float rel_c   = 1.0f - std::exp(-1.0f / (fs * release));
    const float att_c   = 1.0f - std::exp(-1.0f / (fs * 0.003f));

    for (uint32_t i = 0u; i < n; ++i) {
        const float mod_in = ctx->inputs[0][i];

        /* Carrier: external sidechain or built-in 8-voice PolyBLEP Saw chord */
        float car_in = 0.0f;
        if (use_sc) {
            car_in = ctx->sidechain[0][i];
        } else {
            for (uint32_t v = 0u; v < kVoices; ++v) {
                const float dt = st->v_hz[v] / fs;
                st->v_ph[v] += dt;
                if (st->v_ph[v] >= 1.0f) st->v_ph[v] -= 1.0f;
                const float saw = (2.0f * st->v_ph[v] - 1.0f) - poly_blep(st->v_ph[v], dt);
                car_in += saw * 0.125f;
            }
        }

        /* Unvoiced sibilant HPF (> 6 kHz) */
        st->sib_lp += 0.45f * (mod_in - st->sib_lp);
        const float sib = (mod_in - st->sib_lp) * sib_inj;

        float out_s = 0.0f;
        for (uint32_t b = 0u; b < kBands; ++b) {
            auto &bd = st->bands[b];
            /* Modulator bandpass */
            if (!freeze) {
                const float v3 = mod_in - bd.m_ic2;
                const float v1 = bd.a1 * bd.m_ic1 + bd.a2 * v3;
                const float v2 = bd.m_ic2 + bd.a2 * bd.m_ic1 + bd.a3 * v3;
                bd.m_ic1 = fd(2.0f * v1 - bd.m_ic1);
                bd.m_ic2 = fd(2.0f * v2 - bd.m_ic2);
                const float am = std::fabs(v1 * bd.k);
                bd.env += ((am > bd.env) ? att_c : rel_c) * (am - bd.env);
            }
            /* Carrier bandpass */
            const float cv3 = car_in - bd.c_ic2;
            const float cv1 = bd.a1 * bd.c_ic1 + bd.a2 * cv3;
            const float cv2 = bd.c_ic2 + bd.a2 * bd.c_ic1 + bd.a3 * cv3;
            bd.c_ic1 = fd(2.0f * cv1 - bd.c_ic1);
            bd.c_ic2 = fd(2.0f * cv2 - bd.c_ic2);
            const int src_b = std::clamp(static_cast<int>(b) - f_shift, 0, static_cast<int>(kBands - 1u));
            out_s += (cv1 * bd.k) * st->bands[src_b].env;
        }

        const float y = std::tanh((out_s * gain + sib));
        for (uint32_t c = 0u; c < ch; ++c) {
            ctx->outputs[c][i] = ctx->inputs[c][i] * (1.0f - mix) + y * mix;
        }
    }

    if (ctx->telemetry_out != nullptr) {
        const uint32_t nb = std::min(ctx->telemetry_floats, kBands);
        for (uint32_t b = 0u; b < nb; ++b) ctx->telemetry_out[b] = st->bands[b].env;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x27, 0x00, 0x01, 0x56, 0x4F, 0x43, 0x4F, 0x44, 0x45, 0x52, 0x33, 0x32, 0x54, 0x42, 0x27 },
    "MatrixVocoder-TalkBox32",
    CFX_CAT_SPECTRAL | CFX_CAT_ANALOG,
    kNumParams,
    voc_mem_req, voc_init, voc_reset, voc_process, nullptr, voc_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
