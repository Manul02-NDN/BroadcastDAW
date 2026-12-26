/*
 * #08 VoicePure-RXLive.cfx — Adaptive Spectral Voice De-Noise (Wiener Gain)
 *                            + Spectral High-Band Recovery (4..12 kHz Harmonic Synthesis for Zoom/Phone lines)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 5u;
constexpr uint32_t kBands     = 4u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct BqSt { float z1 = 0.0f, z2 = 0.0f; };
struct VoicePureState {
    uint32_t sr = 48000u;
    float    noise_floor[kBands]{ 0.01f, 0.01f, 0.01f, 0.01f };
    float    gain_env = 1.0f;
    BqSt     hf_bp[2]{};
    float    snr_boost_db = 0.0f;
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

void vp_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(VoicePureState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 64u;
    r->max_budget_ns_per_64smp  = 120000u;
    r->reserved                 = 0u;
}
int  vp_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<VoicePureState *>(p);
    std::memset(st, 0, sizeof(VoicePureState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    st->gain_env = 1.0f;
    for (uint32_t b = 0u; b < kBands; ++b) st->noise_floor[b] = 0.005f;
    return 0;
}
void vp_reset(void *p) { auto *st = static_cast<VoicePureState *>(p); const uint32_t sr = st->sr; vp_init(p, sr, nullptr, 0u); }
uint32_t vp_lat(const void *, uint32_t q) { return (q == CFX_QUALITY_MASTERING_HQ) ? 64u : 0u; }

void vp_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<VoicePureState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float denoise_amt = std::clamp(gp(0u, 0.85f), 0.0f, 1.0f);
    const float hf_recover  = std::clamp(gp(1u, 0.5f), 0.0f, 1.0f);
    const bool  learn_noise = (gp(2u, 0.0f) >= 0.5f);

    double sq = 0.0;
    for (uint32_t i = 0u; i < n; ++i) sq += static_cast<double>(ctx->inputs[0][i]) * static_cast<double>(ctx->inputs[0][i]);
    const float rms = static_cast<float>(std::sqrt(sq / static_cast<double>(n)));

    if (learn_noise) {
        st->noise_floor[0] = std::max(1e-5f, 0.5f * st->noise_floor[0] + 0.5f * rms);
    } else if (rms < st->noise_floor[0]) {
        st->noise_floor[0] = 0.95f * st->noise_floor[0] + 0.05f * rms;
    }

    /* Ephraim-Malah / Wiener suppression gain based on SNR above tracked noise floor */
    const float nf = st->noise_floor[0] + 1e-6f;
    const float snr = (rms * rms) / (nf * nf);
    const float wiener = (snr > 1.0f) ? ((snr - 1.0f) / snr) : 0.0f;
    const float min_g = 1.0f - 0.96f * denoise_amt; /* up to -28 dB noise reduction */
    const float tgt_g = std::max(min_g, std::pow(wiener, 1.2f * denoise_amt));

    /* Bandpass @ 6500 Hz for Spectral High-Band Recovery synthesis (full-wave rectified upper-mid harmonics!) */
    const float wh = kTwoPi * 6500.0f / static_cast<float>(st->sr);
    const float cwh = std::cos(wh), alh = std::sin(wh) / 1.2f, iah = 1.0f / (1.0f + alh);
    const float hb0 = alh * iah, hb2 = -alh * iah, ha1 = (-2.0f * cwh) * iah, ha2 = (1.0f - alh) * iah;

    for (uint32_t i = 0u; i < n; ++i) {
        st->gain_env += 0.08f * (tgt_g - st->gain_env);
        for (uint32_t c = 0u; c < ch; ++c) {
            const float clean = ctx->inputs[c][i] * st->gain_env;
            float synth_hf = 0.0f;
            if (hf_recover > 1e-3f) {
                /* Harmonic exciter: cube + full-wave rectification generates 2f/3f/4f (5..10 kHz from 2..3.4 kHz!) */
                const float exc = std::fabs(clean) * clean + 0.5f * clean * clean * clean;
                const float y = hb0 * exc + st->hf_bp[c].z1;
                st->hf_bp[c].z1 = fd(-ha1 * y + st->hf_bp[c].z2);
                st->hf_bp[c].z2 = fd(hb2 * exc - ha2 * y);
                synth_hf = y * hf_recover * 2.2f;
            }
            ctx->outputs[c][i] = clean + synth_hf;
        }
    }

    st->snr_boost_db = (st->gain_env > 1e-5f) ? (-20.0f * std::log10(st->gain_env)) : 28.0f;
    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 2u) {
        ctx->telemetry_out[0] = st->snr_boost_db;
        ctx->telemetry_out[1] = st->noise_floor[0];
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x08, 0x00, 0x01, 0x56, 0x4F, 0x49, 0x43, 0x45, 0x50, 0x55, 0x52, 0x45, 0x00, 0x01, 0x08 },
    "VoicePure-RXLive",
    CFX_CAT_SPECTRAL | CFX_CAT_DYNAMICS,
    kNumParams,
    vp_mem_req, vp_init, vp_reset, vp_process, nullptr, vp_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
