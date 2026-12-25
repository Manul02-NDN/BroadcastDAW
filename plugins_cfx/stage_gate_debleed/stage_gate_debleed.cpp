/*
 * #10 StageGate-DeBleed.cfx — Zero-Latency Stage Vocal Gate with Formant-Transient De-Bleed Detector
 *                             (rejects cymbal/snare bleed while opening cleanly on human vocal formants)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 6u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct BqSt { float z1 = 0.0f, z2 = 0.0f; };
struct StageGateState {
    uint32_t sr = 48000u;
    BqSt     formant_bp{}; /* 1200 Hz Q=0.8 (covers 250 Hz .. 3.8 kHz vocal formants) */
    BqSt     bleed_hp{};   /* 5500 Hz HPF (cymbal / hi-hat / snare wire bleed) */
    float    gate_gain = 0.0f;
    uint32_t hold_rem  = 0u;
    bool     is_open   = false;
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

void sg_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(StageGateState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 100000u;
    r->reserved                 = 0u;
}
int  sg_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<StageGateState *>(p);
    std::memset(st, 0, sizeof(StageGateState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}
void sg_reset(void *p) { auto *st = static_cast<StageGateState *>(p); const uint32_t sr = st->sr; sg_init(p, sr, nullptr, 0u); }
uint32_t sg_lat(const void *, uint32_t) { return 0u; }

void sg_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<StageGateState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float thr_db     = std::clamp(gp(0u, -36.0f), -70.0f, 0.0f);
    const float range_db   = std::clamp(gp(1u, -65.0f), -90.0f, 0.0f);
    const float debleed    = std::clamp(gp(2u, 0.85f), 0.0f, 1.0f);
    const float hold_ms    = std::clamp(gp(3u, 60.0f), 0.0f, 500.0f);

    /* Bandpass @ 1200 Hz (vocal formants) & HPF @ 5500 Hz (cymbal/snare bleed) */
    const float wf = kTwoPi * 1200.0f / static_cast<float>(st->sr);
    const float cwf = std::cos(wf), alf = std::sin(wf) / 1.4f;
    const float iaf = 1.0f / (1.0f + alf);
    const float fb0 = alf * iaf, fb2 = -alf * iaf, fa1 = (-2.0f * cwf) * iaf, fa2 = (1.0f - alf) * iaf;

    const float wh = kTwoPi * 5500.0f / static_cast<float>(st->sr);
    const float cwh = std::cos(wh), alh = std::sin(wh) / 1.414f;
    const float iah = 1.0f / (1.0f + alh);
    const float hb0 = (1.0f + cwh) * 0.5f * iah, hb1 = -(1.0f + cwh) * iah, hb2 = hb0;
    const float ha1 = (-2.0f * cwh) * iah, ha2 = (1.0f - alh) * iah;

    double e_formant = 0.0, e_hf = 0.0, e_tot = 0.0;
    float peak = 0.0f;
    for (uint32_t i = 0u; i < n; ++i) {
        const float x = ctx->inputs[0][i];
        e_tot += static_cast<double>(x) * static_cast<double>(x);
        peak = std::max(peak, std::fabs(x));

        const float yf = fb0 * x + st->formant_bp.z1;
        st->formant_bp.z1 = fd(-fa1 * yf + st->formant_bp.z2);
        st->formant_bp.z2 = fd(fb2 * x - fa2 * yf);
        e_formant += static_cast<double>(yf) * static_cast<double>(yf);

        const float yh = hb0 * x + st->bleed_hp.z1;
        st->bleed_hp.z1 = fd(hb1 * x - ha1 * yh + st->bleed_hp.z2);
        st->bleed_hp.z2 = fd(hb2 * x - ha2 * yh);
        e_hf += static_cast<double>(yh) * static_cast<double>(yh);
    }

    const float rms_f   = static_cast<float>(std::sqrt(e_formant / static_cast<double>(n)));
    const float rms_hf  = static_cast<float>(std::sqrt(e_hf / static_cast<double>(n)));
    const float rms_tot = static_cast<float>(std::sqrt(e_tot / static_cast<double>(n)));
    const float crest   = (rms_tot > 1e-5f) ? (peak / rms_tot) : 1.0f;
    const float thr_lin = std::pow(10.0f, thr_db * 0.05f);

    /* Vocal formant ratio must dominate HF cymbal bleed & extreme snare transient crest */
    const bool is_bleed = (debleed > 0.1f) && ((rms_hf > rms_f * (1.25f - 0.5f * debleed)) || (crest > 5.5f && rms_f < rms_tot * 0.35f));
    const bool trigger  = (rms_f >= thr_lin) && !is_bleed;

    if (trigger) {
        st->is_open = true;
        st->hold_rem = static_cast<uint32_t>(hold_ms * 0.001f * static_cast<float>(st->sr));
    } else if (st->hold_rem > n) {
        st->hold_rem -= n;
    } else {
        st->hold_rem = 0u;
        st->is_open = false;
    }

    const float floor_lin = std::pow(10.0f, range_db * 0.05f);
    const float tgt = st->is_open ? 1.0f : floor_lin;
    const float step = st->is_open ? (1.0f / std::max(1.0f, static_cast<float>(st->sr) * 0.002f))
                                   : (1.0f / std::max(1.0f, static_cast<float>(st->sr) * 0.040f));

    for (uint32_t i = 0u; i < n; ++i) {
        if (st->gate_gain < tgt) st->gate_gain = std::min(tgt, st->gate_gain + step);
        else if (st->gate_gain > tgt) st->gate_gain = std::max(tgt, st->gate_gain - step);
        for (uint32_t c = 0u; c < ch; ++c) {
            ctx->outputs[c][i] = ctx->inputs[c][i] * st->gate_gain;
        }
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 2u) {
        ctx->telemetry_out[0] = (st->gate_gain > 1e-6f) ? (20.0f * std::log10(st->gate_gain)) : -120.0f;
        ctx->telemetry_out[1] = st->is_open ? 1.0f : 0.0f;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x10, 0x00, 0x01, 0x53, 0x54, 0x41, 0x47, 0x45, 0x47, 0x41, 0x54, 0x45, 0x00, 0x01, 0x10 },
    "StageGate-DeBleed",
    CFX_CAT_DYNAMICS | CFX_CAT_SPECTRAL,
    kNumParams,
    sg_mem_req, sg_init, sg_reset, sg_process, nullptr, sg_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
