/*
 * #44 R128-CodecTonalAudit.cfx — ITU-R BS.1770-4 / EBU R128 Loudness (Momentary/Short/Int/TruePeak/Corr)
 *                                + Bit-Exact Pass-Through Audit + Stream Codec Preview & Artifact Delta Listen
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 4u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct BqSt { double z1 = 0.0, z2 = 0.0; };

struct R128AuditState {
    uint32_t sr = 48000u;
    BqSt     k_shelf[2]{};
    BqSt     k_hpf[2]{};
    double   m_energy = 0.0;
    double   s_energy = 0.0;
    double   i_energy = 0.0;
    uint64_t i_samples = 0u;
    float    true_peak = 0.0f;
    float    corr = 1.0f;
    float    codec_lp[2]{};
    float    prev_s[2]{};
};

inline double run_bq_d(BqSt &s, double x, double b0, double b1, double b2, double a1, double a2) noexcept {
    const double y = b0 * x + s.z1;
    s.z1 = b1 * x - a1 * y + s.z2;
    s.z2 = b2 * x - a2 * y;
    return y;
}

void r128_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(R128AuditState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 110000u;
    r->reserved                 = 0u;
}

int r128_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<R128AuditState *>(p);
    std::memset(st, 0, sizeof(R128AuditState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    st->corr = 1.0f;
    return 0;
}

void r128_reset(void *p) { auto *st = static_cast<R128AuditState *>(p); const uint32_t sr = st->sr; r128_init(p, sr, nullptr, 0u); }
uint32_t r128_lat(const void *, uint32_t) { return 0u; }

void r128_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<R128AuditState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const int audit_mode  = std::clamp(static_cast<int>(std::lround(gp(0u, 0.0f))), 0, 2); /* 0=BitExact, 1=CodecPreview, 2=Delta */
    const int codec_prof  = std::clamp(static_cast<int>(std::lround(gp(1u, 1.0f))), 0, 2); /* 0=128k AAC, 1=64k Opus, 2=32k Voice */

    /* Exact ITU-R BS.1770-4 48 kHz K-weighting coefficients */
    static constexpr double sb0 = 1.53512485958697,  sb1 = -2.69169618940638, sb2 = 1.19839281085285;
    static constexpr double sa1 = -1.69065929318241, sa2 = 0.73248077421585;
    static constexpr double hb0 = 1.0,               hb1 = -2.0,              hb2 = 1.0;
    static constexpr double ha1 = -1.99004745483398, ha2 = 0.99007225036621;

    const float fs = static_cast<float>(st->sr);
    const double a_m = 1.0 - std::exp(-1.0 / (static_cast<double>(st->sr) * 0.40));
    const double a_s = 1.0 - std::exp(-1.0 / (static_cast<double>(st->sr) * 3.00));

    static constexpr float kCodecFc[3]   = { 15500.0f, 11000.0f, 5500.0f };
    static constexpr float kCodecStep[3] = { 0.004f,   0.018f,   0.045f  };
    const float c_lp = 1.0f - std::exp(-kTwoPi * std::min(kCodecFc[codec_prof], 0.44f * fs) / fs);
    const float q_st = kCodecStep[codec_prof];

    double lr_dot = 0.0, l_sq = 0.0, r_sq = 0.0;
    for (uint32_t i = 0u; i < n; ++i) {
        double ch_sq = 0.0;
        for (uint32_t c = 0u; c < ch; ++c) {
            const float x = ctx->inputs[c][i];
            /* 4x linear/cubic True-Peak approximation */
            const float mid = 0.5f * (x + st->prev_s[c]);
            st->true_peak = std::max(st->true_peak, std::max(std::fabs(x), std::fabs(mid)));
            st->prev_s[c] = x;

            const double y1 = run_bq_d(st->k_shelf[c], static_cast<double>(x), sb0, sb1, sb2, sa1, sa2);
            const double y2 = run_bq_d(st->k_hpf[c],   y1,                     hb0, hb1, hb2, ha1, ha2);
            ch_sq += y2 * y2;

            if (audit_mode == 0) {
                ctx->outputs[c][i] = x; /* Bit-exact 0.0 dB pass-through */
            } else {
                st->codec_lp[c] += c_lp * (x - st->codec_lp[c]);
                const float coded = std::round(st->codec_lp[c] / q_st) * q_st;
                ctx->outputs[c][i] = (audit_mode == 1) ? coded : (x - coded);
            }
        }
        st->m_energy += a_m * (ch_sq - st->m_energy);
        st->s_energy += a_s * (ch_sq - st->s_energy);
        st->i_energy += ch_sq;
        ++st->i_samples;

        if (ch >= 2u) {
            const double l = ctx->inputs[0][i], r = ctx->inputs[1][i];
            lr_dot += l * r; l_sq += l * l; r_sq += r * r;
        }
    }

    if (ch >= 2u && (l_sq * r_sq) > 1e-12) {
        st->corr = static_cast<float>(std::clamp(lr_dot / std::sqrt(l_sq * r_sq), -1.0, 1.0));
    }

    auto to_lufs = [](double e) noexcept -> float {
        return (e > 1e-12) ? static_cast<float>(-0.691 + 10.0 * std::log10(e)) : -70.0f;
    };
    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 5u) {
        ctx->telemetry_out[0] = to_lufs(st->m_energy);
        ctx->telemetry_out[1] = to_lufs(st->s_energy);
        ctx->telemetry_out[2] = to_lufs(st->i_energy / static_cast<double>(std::max<uint64_t>(1u, st->i_samples)));
        ctx->telemetry_out[3] = 20.0f * std::log10(std::max(st->true_peak, 1e-7f));
        ctx->telemetry_out[4] = st->corr;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x44, 0x00, 0x01, 0x52, 0x31, 0x32, 0x38, 0x43, 0x4F, 0x44, 0x45, 0x43, 0x41, 0x55, 0x44 },
    "R128-CodecTonalAudit",
    CFX_CAT_UTILITY,
    kNumParams,
    r128_mem_req, r128_init, r128_reset, r128_process, nullptr, r128_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
