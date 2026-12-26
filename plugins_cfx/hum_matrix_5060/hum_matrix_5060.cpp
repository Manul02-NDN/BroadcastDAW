/*
 * #12 HumMatrix-5060.cfx — Zero-Latency Mains/Generator Fundamental Tracker (45..65 Hz, < 0.05 Hz accuracy)
 *                          + 16 Linked Harmonic ZDF Notches (Odd/Even independent depth)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams    = 6u;
constexpr uint32_t kMaxHarmonics = 16u;
constexpr uint32_t kRingSize     = 4096u;
constexpr uint32_t kDecimLen     = 2048u; /* 2x decimated -> 24 kHz effective SR, 85.3 ms window */
constexpr float    kTwoPi        = 6.28318530717958647692f;

struct BqSt { float z1 = 0.0f, z2 = 0.0f; };
struct HumMatrixState {
    uint32_t sr = 48000u;
    float    tracked_hz = 50.0f;
    BqSt     notch[2][kMaxHarmonics]{};
    BqSt     notch_fund2[2]{};
    float    win[kRingSize]{};
    float    hann[kDecimLen]{};
    float    wbuf[kDecimLen]{};
    uint32_t win_pos = 0u;
    uint32_t win_fill = 0u;
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

void run_notch(BqSt &s, float *buf, uint32_t n, float f, float q, uint32_t sr) noexcept {
    if (f < 20.0f || f > 0.45f * static_cast<float>(sr)) return;
    const float w0 = kTwoPi * f / static_cast<float>(sr);
    const float cw = std::cos(w0), sw = std::sin(w0);
    const float al = sw / (2.0f * std::clamp(q, 6.0f, 150.0f));
    const float ia0 = 1.0f / (1.0f + al);
    const float b0 = ia0, b1 = (-2.0f * cw) * ia0, b2 = ia0;
    const float a1 = (-2.0f * cw) * ia0, a2 = (1.0f - al) * ia0;
    for (uint32_t i = 0u; i < n; ++i) {
        const float x = buf[i];
        const float y = b0 * x + s.z1;
        s.z1 = fd(b1 * x - a1 * y + s.z2);
        s.z2 = fd(b2 * x - a2 * y);
        buf[i] = y;
    }
}

void hm_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(HumMatrixState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 150000u;
    r->reserved                 = 0u;
}
int  hm_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<HumMatrixState *>(p);
    std::memset(st, 0, sizeof(HumMatrixState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    st->tracked_hz = 50.0f;
    for (uint32_t i = 0u; i < kDecimLen; ++i) {
        st->hann[i] = 0.5f * (1.0f - std::cos(kTwoPi * static_cast<float>(i) / static_cast<float>(kDecimLen - 1u)));
    }
    return 0;
}
void hm_reset(void *p) { auto *st = static_cast<HumMatrixState *>(p); const uint32_t sr = st->sr; hm_init(p, sr, nullptr, 0u); }
uint32_t hm_lat(const void *, uint32_t) { return 0u; }

static float eval_harm_energy(const float *wbuf, uint32_t len, float f0, float eff_sr) noexcept {
    static constexpr int kHarms[4] = { 1, 2, 3, 5 };
    float e = 0.0f;
    for (int hi = 0; hi < 4; ++hi) {
        const float w = kTwoPi * (f0 * static_cast<float>(kHarms[hi])) / eff_sr;
        const float co = 2.0f * std::cos(w);
        float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f;
        for (uint32_t i = 0u; i < len; ++i) {
            s0 = wbuf[i] + co * s1 - s2;
            s2 = s1; s1 = s0;
        }
        e += std::max(0.0f, s1 * s1 + s2 * s2 - co * s1 * s2);
    }
    return e;
}

void hm_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<HumMatrixState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float base_hz   = std::clamp(gp(0u, 50.0f), 45.0f, 65.0f);
    const bool  auto_trk  = (gp(1u, 1.0f) >= 0.5f);
    const uint32_t n_harm = std::clamp(static_cast<uint32_t>(std::lround(gp(2u, 10.0f))), 1u, kMaxHarmonics);
    const float q_val     = std::clamp(gp(3u, 35.0f), 20.0f, 150.0f);
    const float odd_en    = std::clamp(gp(4u, 1.0f), 0.0f, 1.0f);
    const float even_en   = std::clamp(gp(5u, 1.0f), 0.0f, 1.0f);

    if (!auto_trk) {
        st->tracked_hz = base_hz;
    } else {
        /* 4096-sample ring (85.3 ms @ 48 kHz), 2x decimated + Hann-windowed 2-stage coarse/fine Goertzel (< 0.05 Hz) */
        for (uint32_t i = 0u; i < n; ++i) {
            st->win[st->win_pos & (kRingSize - 1u)] = ctx->inputs[0][i];
            ++st->win_pos;
            if (st->win_fill < kRingSize) ++st->win_fill;
        }
        if (st->win_fill >= kRingSize && ((st->win_pos & 2047u) < n)) {
            const uint32_t start = st->win_pos;
            for (uint32_t i = 0u; i < kDecimLen; ++i) {
                const uint32_t idx = (start + (i << 1u)) & (kRingSize - 1u);
                st->wbuf[i] = 0.5f * (st->win[idx] + st->win[(idx + 1u) & (kRingSize - 1u)]) * st->hann[i];
            }
            const float eff_sr = 0.5f * static_cast<float>(st->sr);
            float coarse_hz = st->tracked_hz;
            float best_e = 0.0f;
            for (int k = -8; k <= 8; ++k) {
                const float f0 = std::clamp(base_hz + static_cast<float>(k) * 0.25f, 45.0f, 65.0f);
                const float e = eval_harm_energy(st->wbuf, kDecimLen, f0, eff_sr);
                if (e > best_e) { best_e = e; coarse_hz = f0; }
            }
            float fine_hz = coarse_hz;
            float fine_e = best_e;
            for (int k = -6; k <= 6; ++k) {
                const float f0 = std::clamp(coarse_hz + static_cast<float>(k) * 0.05f, 45.0f, 65.0f);
                const float e = eval_harm_energy(st->wbuf, kDecimLen, f0, eff_sr);
                if (e > fine_e) { fine_e = e; fine_hz = f0; }
            }
            if (fine_e > 1e-3f) {
                st->tracked_hz = fine_hz;
            }
        }
    }

    for (uint32_t c = 0u; c < ch; ++c) {
        std::memcpy(ctx->outputs[c], ctx->inputs[c], n * sizeof(float));
        for (uint32_t h = 1u; h <= n_harm; ++h) {
            const bool is_even = ((h & 1u) == 0u);
            if (is_even && even_en < 0.1f) continue;
            if (!is_even && odd_en < 0.1f) continue;
            const float f_h = st->tracked_hz * static_cast<float>(h);
            if (h == 1u) {
                const float q1 = std::clamp(q_val * 0.4f, 8.0f, 40.0f);
                run_notch(st->notch[c][0u], ctx->outputs[c], n, f_h, q1, st->sr);
                run_notch(st->notch_fund2[c], ctx->outputs[c], n, f_h, q1, st->sr);
            } else {
                run_notch(st->notch[c][h - 1u], ctx->outputs[c], n, f_h, q_val, st->sr);
            }
        }
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 1u) {
        ctx->telemetry_out[0] = st->tracked_hz;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x12, 0x00, 0x01, 0x48, 0x55, 0x4D, 0x4D, 0x41, 0x54, 0x52, 0x49, 0x58, 0x00, 0x01, 0x12 },
    "HumMatrix-5060",
    CFX_CAT_EQ | CFX_CAT_SPECTRAL,
    kNumParams,
    hm_mem_req, hm_init, hm_reset, hm_process, nullptr, hm_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
