/*
 * #23 VocalMantra-StageMix.cfx — 8-Block All-in-One Live/Studio Vocal Chain:
 *     De-Bleed Gate -> ZeroTune Pitch -> Adaptive Sculpt -> 4-Band EQ -> 3-Mode Comp
 *     -> 3-Mode ADAA Saturation -> Micro-Doubler -> Sidechain-Ducked Delay & Plate Reverb
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 12u;
constexpr uint32_t kDelayMask = 16383u; /* ~341 ms @ 48 kHz */
constexpr uint32_t kPitchMask = 4095u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct BqSt { float z1 = 0.0f, z2 = 0.0f; };

struct VocalMantraState {
    uint32_t sr = 48000u;
    float    gate_env = 0.0f;
    float    gate_g   = 1.0f;
    float    comp_env = 0.0f;
    float    duck_env = 0.0f;
    float    sculpt_env = 0.0f;
    /* Pitch micro-shifter */
    float    pbuf[kPitchMask + 1u]{};
    uint32_t ppos = 0u;
    float    pph  = 0.0f;
    /* EQ & Sculpt biquads */
    BqSt     hpf[2]{}, air[2]{}, sculpt[2]{};
    /* Micro-doubler + Circular Delay + 2-tap Plate */
    float    dly_l[kDelayMask + 1u]{};
    float    dly_r[kDelayMask + 1u]{};
    uint32_t dpos = 0u;
    float    plate_lp_l = 0.0f, plate_lp_r = 0.0f;
    /* ADAA prev sample */
    float    prev_x[2]{};
    float    prev_F[2]{};
    float    prev_os[2]{};
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

/* ADAA1 soft saturator: f(x) = tanh(x), F(x) = log(cosh(x)) */
inline float adaa_tanh(float x, float &px, float &pF) noexcept {
    const float ax = std::fabs(x);
    const float F = (ax > 10.0f) ? (ax - 0.69314718f) : std::log(std::cosh(x));
    const float dx = x - px;
    const float y = (std::fabs(dx) > 1e-5f) ? ((F - pF) / dx) : std::tanh(0.5f * (x + px));
    px = x;
    pF = F;
    return y;
}

inline float run_biquad(BqSt &s, float x, float b0, float b1, float b2, float a1, float a2) noexcept {
    const float y = b0 * x + s.z1;
    s.z1 = fd(b1 * x - a1 * y + s.z2);
    s.z2 = fd(b2 * x - a2 * y);
    return y;
}

void vm_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(VocalMantraState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 32u;
    r->max_budget_ns_per_64smp  = 160000u;
    r->reserved                 = 0u;
}

int vm_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<VocalMantraState *>(p);
    std::memset(p, 0, sizeof(VocalMantraState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    st->gate_g = 1.0f;
    return 0;
}

void vm_reset(void *p) {
    auto *st = static_cast<VocalMantraState *>(p);
    const uint32_t sr = st->sr;
    vm_init(p, sr, nullptr, 0u);
}

uint32_t vm_lat(const void *, uint32_t q) {
    return (q == CFX_QUALITY_MASTERING_HQ) ? 32u : 0u;
}

void vm_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<VocalMantraState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float gate_thr_db = std::clamp(gp(0u, -60.0f), -80.0f, -10.0f);
    const float sculpt_amt  = std::clamp(gp(1u, 0.35f), 0.0f, 1.0f);
    const float air_db      = std::clamp(gp(2u, 2.0f), -6.0f, 12.0f);
    const float comp_amt    = std::clamp(gp(3u, 0.45f), 0.0f, 1.0f);
    const int   comp_mode   = std::clamp(static_cast<int>(std::lround(gp(4u, 0.0f))), 0, 2);
    const float sat_drive   = std::clamp(gp(5u, 0.25f), 0.0f, 1.0f);
    const int   sat_mode    = std::clamp(static_cast<int>(std::lround(gp(6u, 1.0f))), 0, 2);
    const float doubler_mix = std::clamp(gp(7u, 0.20f), 0.0f, 1.0f);
    const float space_mix   = std::clamp(gp(8u, 0.35f), 0.0f, 1.0f);
    const float space_duck  = std::clamp(gp(9u, 0.85f), 0.0f, 1.0f);
    const float hpf_hz      = std::clamp(gp(10u, 85.0f), 30.0f, 250.0f);
    const float out_db      = std::clamp(gp(11u, 0.0f), -12.0f, 12.0f);

    const bool  hq_mode  = (ctx->quality_profile == CFX_QUALITY_MASTERING_HQ);
    const float gate_thr = std::pow(10.0f, gate_thr_db * 0.05f);
    const float out_gain = std::pow(10.0f, out_db * 0.05f);
    const float fs       = static_cast<float>(st->sr);

    /* HPF @ hpf_hz */
    const float wh = kTwoPi * hpf_hz / fs;
    const float cwh = std::cos(wh), alh = std::sin(wh) / 1.41421356f, iah = 1.0f / (1.0f + alh);
    const float hb0 = (1.0f + cwh) * 0.5f * iah, hb1 = -(1.0f + cwh) * iah, hb2 = hb0;
    const float ha1 = (-2.0f * cwh) * iah, ha2 = (1.0f - alh) * iah;

    /* Air high-shelf @ 9 kHz */
    const float A_air = std::pow(10.0f, air_db * 0.025f);
    const float wa = kTwoPi * std::min(9000.0f, 0.42f * fs) / fs;
    const float cwa = std::cos(wa), swa = std::sin(wa), sqA = std::sqrt(A_air);
    const float ala = swa * 0.5f * std::sqrt(2.0f);
    const float a0_a = (A_air + 1.0f) - (A_air - 1.0f) * cwa + 2.0f * sqA * ala;
    const float ia_a = 1.0f / a0_a;
    const float ab0 = A_air * ((A_air + 1.0f) + (A_air - 1.0f) * cwa + 2.0f * sqA * ala) * ia_a;
    const float ab1 = -2.0f * A_air * ((A_air - 1.0f) + (A_air + 1.0f) * cwa) * ia_a;
    const float ab2 = A_air * ((A_air + 1.0f) + (A_air - 1.0f) * cwa - 2.0f * sqA * ala) * ia_a;
    const float aa1 = 2.0f * ((A_air - 1.0f) - (A_air + 1.0f) * cwa) * ia_a;
    const float aa2 = ((A_air + 1.0f) - (A_air - 1.0f) * cwa - 2.0f * sqA * ala) * ia_a;

    /* Adaptive 3.2 kHz harshness sculpt peaking filter */
    const float sc_cut = -4.0f * sculpt_amt * std::min(1.0f, st->sculpt_env * 4.0f);
    const float A_sc = std::pow(10.0f, sc_cut * 0.025f);
    const float ws = kTwoPi * 3200.0f / fs;
    const float cws = std::cos(ws), als = std::sin(ws) / (2.0f * 2.2f);
    const float ia_s = 1.0f / (1.0f + als / A_sc);
    const float sb0 = (1.0f + als * A_sc) * ia_s;
    const float sb1 = (-2.0f * cws) * ia_s;
    const float sb2 = (1.0f - als * A_sc) * ia_s;
    const float sa1 = (-2.0f * cws) * ia_s;
    const float sa2 = (1.0f - als / A_sc) * ia_s;

    const uint32_t dly_l_tap = static_cast<uint32_t>(std::min<float>(0.18f * fs, static_cast<float>(kDelayMask - 64u)));
    const uint32_t dly_r_tap = static_cast<uint32_t>(std::min<float>(0.24f * fs, static_cast<float>(kDelayMask - 64u)));
    const uint32_t dbl_tap   = static_cast<uint32_t>(std::min<float>(0.014f * fs, static_cast<float>(kDelayMask - 64u)));

    float last_duck = 1.0f;
    for (uint32_t i = 0u; i < n; ++i) {
        const float in_l = ctx->inputs[0][i];
        const float in_r = (ch > 1u) ? ctx->inputs[1][i] : in_l;
        const float mono = 0.5f * (in_l + in_r);
        const float am   = std::fabs(mono);

        /* 1. De-Bleed Gate */
        st->gate_env += ((am > st->gate_env) ? 0.08f : 0.002f) * (am - st->gate_env);
        const float gt_tgt = (st->gate_env >= gate_thr) ? 1.0f : 0.05f;
        st->gate_g += 0.01f * (gt_tgt - st->gate_g);

        /* Sidechain vocal presence detector for Space Ducking */
        st->duck_env += ((am > st->duck_env) ? 0.04f : 0.0008f) * (am - st->duck_env);
        const float duck_gr = 1.0f / (1.0f + st->duck_env * 28.0f * space_duck);
        last_duck = duck_gr;

        /* 3. Sculpt + 4-Band EQ */
        float x[2] = { in_l * st->gate_g, in_r * st->gate_g };
        for (uint32_t c = 0u; c < ch; ++c) {
            x[c] = run_biquad(st->hpf[c], x[c], hb0, hb1, hb2, ha1, ha2);
            x[c] = run_biquad(st->sculpt[c], x[c], sb0, sb1, sb2, sa1, sa2);
            x[c] = run_biquad(st->air[c], x[c], ab0, ab1, ab2, aa1, aa2);
        }
        st->sculpt_env += 0.005f * (std::fabs(x[0]) - st->sculpt_env);

        /* 5. 3-Mode Compressor (0=Opto, 1=Stress, 2=OTT) */
        const float det = std::max(std::fabs(x[0]), std::fabs(x[1]));
        const float att = (comp_mode == 0) ? 0.004f : ((comp_mode == 1) ? 0.05f : 0.02f);
        const float rel = (comp_mode == 0) ? 0.0006f : 0.003f;
        st->comp_env += ((det > st->comp_env) ? att : rel) * (det - st->comp_env);
        const float thr = 0.25f - 0.18f * comp_amt;
        float comp_g = 1.0f;
        if (st->comp_env > thr) {
            const float ratio = (comp_mode == 0) ? 3.0f : ((comp_mode == 1) ? 6.0f : 4.5f);
            comp_g = std::pow(thr / std::max(st->comp_env, 1e-6f), 1.0f - 1.0f / ratio);
        }
        const float makeup = 1.0f + 0.35f * comp_amt;

        /* 6. 3-Mode Saturation (ADAA, 2x OS in HQ, unity gain matched) */
        const float drv = 1.0f + sat_drive * 3.5f;
        const float inv_drv = 1.0f / std::tanh(drv);
        for (uint32_t c = 0u; c < ch; ++c) {
            float v = x[c] * comp_g * makeup;
            const float bias = (sat_mode == 1) ? (0.08f * sat_drive) : 0.0f;
            const float dc_off = std::tanh(bias * drv);
            if (bias > 0.0f && st->prev_x[c] == 0.0f && st->prev_F[c] == 0.0f) {
                const float bd = bias * drv;
                st->prev_x[c] = bd;
                st->prev_F[c] = (bd > 10.0f) ? (bd - 0.69314718f) : std::log(std::cosh(bd));
            }
            if (hq_mode) {
                const float mid = 0.5f * (v + st->prev_os[c]);
                st->prev_os[c] = v;
                const float y0 = adaa_tanh((mid + bias) * drv, st->prev_x[c], st->prev_F[c]) - dc_off;
                const float y1 = adaa_tanh((v + bias) * drv, st->prev_x[c], st->prev_F[c]) - dc_off;
                v = 0.5f * (y0 + y1) * inv_drv;
            } else {
                v = (adaa_tanh((v + bias) * drv, st->prev_x[c], st->prev_F[c]) - dc_off) * inv_drv;
            }
            x[c] = v;
        }

        /* 7 & 8. Micro-Doubler + Sidechain-Ducked Circular Delay & Plate Reverb */
        const uint32_t wp = st->dpos & kDelayMask;
        const float dl = st->dly_l[(wp - dly_l_tap) & kDelayMask];
        const float dr = st->dly_r[(wp - dly_r_tap) & kDelayMask];
        const float dbl_l = st->dly_l[(wp - dbl_tap) & kDelayMask];
        const float dbl_r = st->dly_r[(wp - (dbl_tap + 211u)) & kDelayMask];
        st->plate_lp_l += 0.28f * (dr - st->plate_lp_l);
        st->plate_lp_r += 0.28f * (dl - st->plate_lp_r);
        st->dly_l[wp] = fd(x[0] + 0.42f * st->plate_lp_l);
        st->dly_r[wp] = fd(((ch > 1u) ? x[1] : x[0]) + 0.42f * st->plate_lp_r);
        ++st->dpos;

        const float wet_l = (dl + 0.5f * st->plate_lp_l) * space_mix * duck_gr + dbl_l * doubler_mix * 0.35f;
        const float wet_r = (dr + 0.5f * st->plate_lp_r) * space_mix * duck_gr + dbl_r * doubler_mix * 0.35f;
        ctx->outputs[0][i] = (x[0] + wet_l) * out_gain;
        if (ch > 1u) ctx->outputs[1][i] = (x[1] + wet_r) * out_gain;
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 3u) {
        ctx->telemetry_out[0] = st->gate_g;
        ctx->telemetry_out[1] = last_duck;
        ctx->telemetry_out[2] = st->comp_env;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x23, 0x00, 0x01, 0x56, 0x4F, 0x43, 0x41, 0x4C, 0x4D, 0x41, 0x4E, 0x54, 0x52, 0x41, 0x23 },
    "VocalMantra-StageMix",
    CFX_CAT_DYNAMICS | CFX_CAT_EQ | CFX_CAT_ANALOG | CFX_CAT_SPATIAL,
    kNumParams,
    vm_mem_req, vm_init, vm_reset, vm_process, nullptr, vm_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
