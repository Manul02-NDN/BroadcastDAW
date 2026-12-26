/*
 * #25 Harmony-MicroShift8.cfx — 8-Voice Diatonic/MIDI Vocal Harmony Engine
 *                               + Classic H3000/AMS DMX Stereo MicroShift Doubler
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 8u;
constexpr uint32_t kMaxVoices = 8u;
constexpr uint32_t kRingSize  = 4096u;
constexpr uint32_t kRingMask  = kRingSize - 1u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct HarmonyState {
    uint32_t sr = 48000u;
    float    ring[kRingSize]{};
    uint32_t wpos = 0u;
    float    vph[kMaxVoices]{};
    float    ms_ph_l = 0.0f;
    float    ms_ph_r = 0.37f;
};

static float read_frac(const float *buf, float pos) noexcept {
    float p = pos;
    while (p < 0.0f) p += static_cast<float>(kRingSize);
    while (p >= static_cast<float>(kRingSize)) p -= static_cast<float>(kRingSize);
    const uint32_t i0 = static_cast<uint32_t>(p) & kRingMask;
    const uint32_t i1 = (i0 + 1u) & kRingMask;
    const float f = p - std::floor(p);
    return buf[i0] + f * (buf[i1] - buf[i0]);
}

void hm8_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(HarmonyState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 180000u;
    r->reserved                 = 0u;
}

int hm8_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<HarmonyState *>(p);
    std::memset(st, 0, sizeof(HarmonyState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    st->ms_ph_r = 0.37f;
    return 0;
}

void hm8_reset(void *p) { auto *st = static_cast<HarmonyState *>(p); const uint32_t sr = st->sr; hm8_init(p, sr, nullptr, 0u); }
uint32_t hm8_lat(const void *, uint32_t) { return 0u; }

void hm8_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<HarmonyState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const uint32_t voice_mask = static_cast<uint32_t>(std::lround(std::clamp(gp(0u, 48.0f), 0.0f, 255.0f))); /* bits 4,5 = +3rd,+5th */
    const float    harm_mix   = std::clamp(gp(1u, 0.55f), 0.0f, 1.0f);
    const float    mshift_mix = std::clamp(gp(2u, 0.35f), 0.0f, 1.0f);
    const float    humanize   = std::clamp(gp(3u, 0.30f), 0.0f, 1.0f);
    const int      minor_mode = (gp(4u, 0.0f) >= 0.5f) ? 1 : 0;

    /* 8 intervals: -1Oct, -5th, -3rd, Unison, +3rd, +5th, +6th, +1Oct */
    const float semis[kMaxVoices] = {
        -12.0f, -7.0f, minor_mode ? -3.0f : -4.0f, 0.0f,
        minor_mode ? 3.0f : 4.0f, 7.0f, 9.0f, 12.0f
    };
    static constexpr float kPanL[kMaxVoices] = { 0.85f, 0.25f, 0.90f, 0.50f, 0.15f, 0.88f, 0.20f, 0.78f };
    static constexpr float kDlyMs[kMaxVoices] = { 7.0f, 11.0f, 14.0f, 6.0f, 9.0f, 16.0f, 19.0f, 12.0f };

    float ratios[kMaxVoices]{};
    float dly_smp[kMaxVoices]{};
    const float fs = static_cast<float>(st->sr);
    uint32_t active_voices = 0u;
    for (uint32_t v = 0u; v < kMaxVoices; ++v) {
        if ((voice_mask & (1u << v)) != 0u) ++active_voices;
        ratios[v]  = std::pow(2.0f, semis[v] / 12.0f);
        dly_smp[v] = kDlyMs[v] * 0.001f * fs * (0.2f + 0.8f * humanize);
    }
    const float v_norm = (active_voices > 0u) ? (1.0f / std::sqrt(static_cast<float>(active_voices))) : 0.0f;
    const float grain  = 2048.0f;
    const float ms_r_l = std::pow(2.0f, +9.0f / 1200.0f);
    const float ms_r_r = std::pow(2.0f, -9.0f / 1200.0f);

    for (uint32_t i = 0u; i < n; ++i) {
        const float dry_l = ctx->inputs[0][i];
        const float dry_r = (ch > 1u) ? ctx->inputs[1][i] : dry_l;
        const float mono  = 0.5f * (dry_l + dry_r);
        st->ring[st->wpos & kRingMask] = mono;
        const float base = static_cast<float>(st->wpos) - 4.0f;

        float hl = 0.0f, hr = 0.0f;
        for (uint32_t v = 0u; v < kMaxVoices; ++v) {
            if ((voice_mask & (1u << v)) == 0u) continue;
            st->vph[v] += (1.0f - ratios[v]) / grain;
            st->vph[v] -= std::floor(st->vph[v]);
            const float ph1 = st->vph[v];
            float ph2 = ph1 + 0.5f;
            if (ph2 >= 1.0f) ph2 -= 1.0f;
            const float w1 = 0.5f * (1.0f - std::cos(kTwoPi * ph1));
            const float w2 = 1.0f - w1;
            const float vs = read_frac(st->ring, base - dly_smp[v] - ph1 * grain) * w1 +
                             read_frac(st->ring, base - dly_smp[v] - ph2 * grain) * w2;
            hl += vs * kPanL[v];
            hr += vs * (1.0f - kPanL[v]);
        }

        /* Classic H3000 MicroShift (+/- 9 cents + 11 ms / 17 ms offset) */
        st->ms_ph_l += (1.0f - ms_r_l) / grain; st->ms_ph_l -= std::floor(st->ms_ph_l);
        st->ms_ph_r += (1.0f - ms_r_r) / grain; st->ms_ph_r -= std::floor(st->ms_ph_r);
        const float wl1 = 0.5f * (1.0f - std::cos(kTwoPi * st->ms_ph_l));
        const float wr1 = 0.5f * (1.0f - std::cos(kTwoPi * st->ms_ph_r));
        float ml2 = st->ms_ph_l + 0.5f; if (ml2 >= 1.0f) ml2 -= 1.0f;
        float mr2 = st->ms_ph_r + 0.5f; if (mr2 >= 1.0f) mr2 -= 1.0f;
        const float msl = read_frac(st->ring, base - 0.011f * fs - st->ms_ph_l * grain) * wl1 +
                          read_frac(st->ring, base - 0.011f * fs - ml2 * grain) * (1.0f - wl1);
        const float msr = read_frac(st->ring, base - 0.017f * fs - st->ms_ph_r * grain) * wr1 +
                          read_frac(st->ring, base - 0.017f * fs - mr2 * grain) * (1.0f - wr1);

        ctx->outputs[0][i] = dry_l + hl * v_norm * harm_mix + msl * mshift_mix * 0.45f;
        if (ch > 1u) {
            ctx->outputs[1][i] = dry_r + hr * v_norm * harm_mix + msr * mshift_mix * 0.45f;
        }
        ++st->wpos;
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 1u) {
        ctx->telemetry_out[0] = static_cast<float>(active_voices);
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x25, 0x00, 0x01, 0x48, 0x41, 0x52, 0x4D, 0x4F, 0x4E, 0x59, 0x4D, 0x53, 0x38, 0x01, 0x25 },
    "Harmony-MicroShift8",
    CFX_CAT_SPECTRAL | CFX_CAT_SPATIAL,
    kNumParams,
    hm8_mem_req, hm8_init, hm8_reset, hm8_process, nullptr, hm8_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
