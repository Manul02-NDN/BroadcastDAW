/*
 * #32 EchoMaster30-Groove.cfx — 30-Model Groove Echo Station (Tape / RE-201 Space Echo / BBD / PCM-70 Circular / Oil Can)
 *                               Synced to CfxGrooveContext (BPM + Swing + Feel Rush/Drag +/-30 ms) + ADAA Feedback & Ducker
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 8u;
constexpr uint32_t kBufSize   = 65536u; /* ~1.36 s @ 48 kHz */
constexpr uint32_t kBufMask   = kBufSize - 1u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct EchoMasterState {
    uint32_t sr = 48000u;
    float    buf[2][kBufSize]{};
    uint32_t wpos = 0u;
    float    fb_lp[2]{};
    float    duck_env = 0.0f;
    float    wf_ph = 0.0f;
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

static float read_frac(const float *b, float pos) noexcept {
    float p = pos;
    while (p < 0.0f) p += static_cast<float>(kBufSize);
    while (p >= static_cast<float>(kBufSize)) p -= static_cast<float>(kBufSize);
    const uint32_t i0 = static_cast<uint32_t>(p) & kBufMask;
    const uint32_t i1 = (i0 + 1u) & kBufMask;
    const float f = p - std::floor(p);
    return b[i0] + f * (b[i1] - b[i0]);
}

void em_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(EchoMasterState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 140000u;
    r->reserved                 = 0u;
}

int em_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<EchoMasterState *>(p);
    std::memset(st, 0, sizeof(EchoMasterState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}

void em_reset(void *p) { auto *st = static_cast<EchoMasterState *>(p); const uint32_t sr = st->sr; em_init(p, sr, nullptr, 0u); }
uint32_t em_lat(const void *, uint32_t) { return 0u; }

void em_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<EchoMasterState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const int   model     = std::clamp(static_cast<int>(std::lround(gp(0u, 0.0f))), 0, 29); /* 30 character models */
    const float subdiv    = std::clamp(gp(1u, 0.5f), 0.125f, 2.0f); /* beats (0.5 = 8th note) */
    const float feedback  = std::clamp(gp(2u, 0.45f), 0.0f, 0.92f);
    const float feel_ms   = std::clamp(gp(3u, 0.0f), -30.0f, 30.0f);
    const float sat       = std::clamp(gp(4u, 0.25f), 0.0f, 1.0f);
    const float duck_amt  = std::clamp(gp(5u, 0.0f), 0.0f, 1.0f);
    const float mix       = std::clamp(gp(6u, 0.50f), 0.0f, 1.0f);

    const float fs     = static_cast<float>(st->sr);
    const float bpm    = (ctx->groove != nullptr && ctx->groove->bpm >= 30.0f) ? ctx->groove->bpm : 120.0f;
    const float g_feel = (ctx->groove != nullptr) ? ctx->groove->feel_offset_ms : 0.0f;
    const float sw_pct = (ctx->groove != nullptr) ? ctx->groove->swing_pct : 0.0f;

    const float base_ms  = (60000.0f / bpm) * subdiv;
    const float dly_l_ms = std::clamp(base_ms + feel_ms + g_feel, 10.0f, 1200.0f);
    const float dly_r_ms = std::clamp(dly_l_ms * (1.0f + 0.002f * sw_pct), 10.0f, 1200.0f);
    const float dly_l    = dly_l_ms * 0.001f * fs;
    const float dly_r    = dly_r_ms * 0.001f * fs;

    /* Model voicing: 0..5=Tape, 6..11=RE-201 Multi-head, 12..17=BBD, 18..23=PCM-70 Circular, 24..29=OilCan/LoFi */
    const float lp_fc = (model < 6) ? 6500.0f : ((model < 12) ? 5200.0f : ((model < 18) ? 3800.0f : ((model < 24) ? 14000.0f : 4200.0f)));
    const float lp_c  = 1.0f - std::exp(-kTwoPi * std::min(lp_fc, 0.44f * fs) / fs);
    const bool  ping_pong = (model >= 18 && model < 24);
    const bool  multi_hd  = (model >= 6 && model < 12);
    const float drv = 1.0f + sat * 2.5f;

    for (uint32_t i = 0u; i < n; ++i) {
        const float in_l = ctx->inputs[0][i];
        const float in_r = (ch > 1u) ? ctx->inputs[1][i] : in_l;
        const float am = 0.5f * (std::fabs(in_l) + std::fabs(in_r));
        st->duck_env += ((am > st->duck_env) ? 0.05f : 0.0015f) * (am - st->duck_env);
        const float duck_g = 1.0f / (1.0f + st->duck_env * 25.0f * duck_amt);

        st->wf_ph += 0.7f / fs;
        if (st->wf_ph >= 1.0f) st->wf_ph -= 1.0f;
        const float wf = (model < 18) ? (1.5f * sat * std::sin(kTwoPi * st->wf_ph)) : 0.0f;

        const float base = static_cast<float>(st->wpos);
        float rl = read_frac(st->buf[0], base - dly_l + wf);
        float rr = read_frac(st->buf[1], base - dly_r - wf);
        if (multi_hd) {
            rl = 0.65f * rl + 0.35f * read_frac(st->buf[0], base - dly_l * 0.5f);
            rr = 0.65f * rr + 0.35f * read_frac(st->buf[1], base - dly_r * 0.75f);
        }

        st->fb_lp[0] = fd(st->fb_lp[0] + lp_c * (rl - st->fb_lp[0]));
        st->fb_lp[1] = fd(st->fb_lp[1] + lp_c * (rr - st->fb_lp[1]));

        const float fb_l = std::tanh(st->fb_lp[ping_pong ? 1 : 0] * feedback * drv) / drv;
        const float fb_r = std::tanh(st->fb_lp[ping_pong ? 0 : 1] * feedback * drv) / drv;
        st->buf[0][st->wpos & kBufMask] = fd(in_l + fb_l);
        st->buf[1][st->wpos & kBufMask] = fd(in_r + fb_r);
        ++st->wpos;

        ctx->outputs[0][i] = in_l * (1.0f - mix) + rl * mix * duck_g;
        if (ch > 1u) ctx->outputs[1][i] = in_r * (1.0f - mix) + rr * mix * duck_g;
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 2u) {
        ctx->telemetry_out[0] = dly_l_ms;
        ctx->telemetry_out[1] = static_cast<float>(model);
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x32, 0x00, 0x01, 0x45, 0x43, 0x48, 0x4F, 0x4D, 0x41, 0x53, 0x54, 0x45, 0x52, 0x33, 0x32 },
    "EchoMaster30-Groove",
    CFX_CAT_SPATIAL | CFX_CAT_ANALOG,
    kNumParams,
    em_mem_req, em_init, em_reset, em_process, nullptr, em_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
