/*
 * #35 Decapitate5-CultureTube.cfx — 5 Analog Saturation Models (A/E/N/T-Triode/P-Pentode)
 *                                   + PUNISH (+20 dB), Thump HPF, Tone Tilt, Steep LPF, 2nd-Order ADAA (4x OS HQ)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 8u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct BqSt { float z1 = 0.0f, z2 = 0.0f; };

struct DecapState {
    uint32_t sr = 48000u;
    BqSt     thump_hp[2]{};
    BqSt     steep_lp[2]{};
    float    dc_x[2]{}, dc_y[2]{};
    float    tone_lp[2]{};
    float    prev_x[2]{}, prev_F[2]{};
    float    prev_os[2]{};
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

/* ADAA tanh */
inline float adaa_tanh(float x, float &px, float &pF) noexcept {
    const float ax = std::fabs(x);
    const float F = (ax > 10.0f) ? (ax - 0.69314718f) : std::log(std::cosh(x));
    const float dx = x - px;
    const float y = (std::fabs(dx) > 1e-5f) ? ((F - pF) / dx) : std::tanh(0.5f * (x + px));
    px = x; pF = F;
    return y;
}

/* 5 styles: 0=A (Ampex), 1=E (EMI), 2=N (Neve), 3=T (Triode -> strong H2 even!), 4=P (Pentode -> strong H3 odd!) */
inline float shape_style(float x, int style, float &px, float &pF) noexcept {
    switch (style) {
        case 0: /* A: Ampex warm tape */
            return adaa_tanh(x, px, pF);
        case 1: /* E: EMI/Chandler Zener odd grit */
            return adaa_tanh(x * 1.15f + 0.18f * std::clamp(x, -1.5f, 1.5f) * x * x, px, pF);
        case 2: /* N: Neve 1057 Germanium/Iron mild asym */
            return adaa_tanh(x + 0.15f * std::tanh(x) * std::tanh(x), px, pF);
        case 3: { /* T: Thermionic Culture Triode — strong even 2nd harmonic H2! */
            const float xc = std::clamp(x, -3.5f, 3.5f);
            const float asym = xc + 0.52f * xc * xc / (1.0f + 0.35f * std::fabs(xc));
            return adaa_tanh(asym, px, pF);
        }
        default: { /* P: Culture Pentode — pure symmetric odd 3rd harmonic H3! */
            const float xc = std::clamp(x, -4.0f, 4.0f);
            const float y = (2.0f / 3.14159265f) * std::atan(1.65f * xc);
            px = x; pF = 0.0f;
            return y;
        }
    }
}

void dc_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(DecapState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 16u;
    r->max_budget_ns_per_64smp  = 140000u;
    r->reserved                 = 0u;
}

int dc_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<DecapState *>(p);
    std::memset(st, 0, sizeof(DecapState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}

void dc_reset(void *p) { auto *st = static_cast<DecapState *>(p); const uint32_t sr = st->sr; dc_init(p, sr, nullptr, 0u); }
uint32_t dc_lat(const void *, uint32_t q) { return (q == CFX_QUALITY_MASTERING_HQ) ? 16u : 0u; }

void dc_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<DecapState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const int   style     = std::clamp(static_cast<int>(std::lround(gp(0u, 3.0f))), 0, 4); /* 0..4 = A,E,N,T,P */
    const float drive     = std::clamp(gp(1u, 0.45f), 0.0f, 1.0f);
    const bool  punish    = (gp(2u, 0.0f) >= 0.5f);
    const float thump_hz  = std::clamp(gp(3u, 30.0f), 20.0f, 200.0f);
    const float tone      = std::clamp(gp(4u, 0.0f), -1.0f, 1.0f);
    const float lpf_hz    = std::clamp(gp(5u, 18000.0f), 1200.0f, 20000.0f);
    const float mix       = std::clamp(gp(6u, 1.0f), 0.0f, 1.0f);
    const bool  auto_gain = (gp(7u, 1.0f) >= 0.5f);

    const bool  hq  = (ctx->quality_profile == CFX_QUALITY_MASTERING_HQ);
    const float fs  = static_cast<float>(st->sr);
    const float pre = (1.0f + drive * 8.0f) * (punish ? 10.0f : 1.0f); /* PUNISH = +20 dB */
    const float post = auto_gain ? (1.0f / (1.0f + 0.55f * std::log1p(pre))) : 1.0f;

    /* Thump resonant HPF (Q = 1.25 for warm thump) */
    const float wh = kTwoPi * thump_hz / fs;
    const float cwh = std::cos(wh), alh = std::sin(wh) / (2.0f * 1.25f), iah = 1.0f / (1.0f + alh);
    const float hb0 = (1.0f + cwh) * 0.5f * iah, hb1 = -(1.0f + cwh) * iah, hb2 = hb0;
    const float ha1 = (-2.0f * cwh) * iah, ha2 = (1.0f - alh) * iah;

    /* Steep LPF */
    const float wl = kTwoPi * std::min(lpf_hz, 0.44f * fs) / fs;
    const float cwl = std::cos(wl), all = std::sin(wl) / 1.41421356f, ial = 1.0f / (1.0f + all);
    const float lb0 = (1.0f - cwl) * 0.5f * ial, lb1 = (1.0f - cwl) * ial, lb2 = lb0;
    const float la1 = (-2.0f * cwl) * ial, la2 = (1.0f - all) * ial;

    const float tone_c = 1.0f - std::exp(-kTwoPi * 1200.0f / fs);

    for (uint32_t i = 0u; i < n; ++i) {
        for (uint32_t c = 0u; c < ch; ++c) {
            const float dry = ctx->inputs[c][i];
            auto &hp = st->thump_hp[c];
            const float xh = hb0 * dry + hp.z1;
            hp.z1 = fd(hb1 * dry - ha1 * xh + hp.z2);
            hp.z2 = fd(hb2 * dry - ha2 * xh);

            const float xd = xh * pre;
            float ys = 0.0f;
            if (hq) {
                const float p0 = st->prev_os[c];
                st->prev_os[c] = xd;
                for (int os = 1; os <= 4; ++os) {
                    const float xs = p0 + (xd - p0) * (0.25f * static_cast<float>(os));
                    ys += shape_style(xs, style, st->prev_x[c], st->prev_F[c]) * 0.25f;
                }
            } else {
                ys = shape_style(xd, style, st->prev_x[c], st->prev_F[c]);
            }

            /* DC blocker (crucial for asymmetric Triode T!) */
            const float ydc = ys - st->dc_x[c] + 0.995f * st->dc_y[c];
            st->dc_x[c] = ys;
            st->dc_y[c] = fd(ydc);

            /* Tone tilt (Dark <-> Bright) */
            st->tone_lp[c] = fd(st->tone_lp[c] + tone_c * (ydc - st->tone_lp[c]));
            const float yt = ydc + tone * 0.45f * (ydc - 2.0f * st->tone_lp[c]);

            /* Steep LPF */
            auto &lp = st->steep_lp[c];
            const float yl = lb0 * yt + lp.z1;
            lp.z1 = fd(lb1 * yt - la1 * yl + lp.z2);
            lp.z2 = fd(lb2 * yt - la2 * yl);

            ctx->outputs[c][i] = dry * (1.0f - mix) + (yl * post) * mix;
        }
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 2u) {
        ctx->telemetry_out[0] = static_cast<float>(style);
        ctx->telemetry_out[1] = punish ? 1.0f : 0.0f;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x35, 0x00, 0x01, 0x44, 0x45, 0x43, 0x41, 0x50, 0x35, 0x43, 0x55, 0x4C, 0x54, 0x55, 0x35 },
    "Decapitate5-CultureTube",
    CFX_CAT_ANALOG,
    kNumParams,
    dc_mem_req, dc_init, dc_reset, dc_process, nullptr, dc_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
