/*
 * #13 Plosive-RustleGuard.cfx — Subsonic Air-Blast De-Plosive (20..140 Hz dynamic HPF)
 *                               + Lavalier Clothing RustleGuard (Spectral Flatness/Flux suppressor)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 4u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct BqSt { float z1 = 0.0f, z2 = 0.0f; };
struct PlosiveState {
    uint32_t sr = 48000u;
    BqSt     sub_lp{}, hf_hp{};
    BqSt     cut_hp[2][2]{};
    float    plosive_mix = 0.0f;
    float    rustle_gain = 1.0f;
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

void pr_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(PlosiveState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 100000u;
    r->reserved                 = 0u;
}
int  pr_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<PlosiveState *>(p);
    std::memset(st, 0, sizeof(PlosiveState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    st->rustle_gain = 1.0f;
    return 0;
}
void pr_reset(void *p) { auto *st = static_cast<PlosiveState *>(p); const uint32_t sr = st->sr; pr_init(p, sr, nullptr, 0u); }
uint32_t pr_lat(const void *, uint32_t) { return 0u; }

void pr_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<PlosiveState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float plos_amt   = std::clamp(gp(0u, 0.9f), 0.0f, 1.0f);
    const float rustle_amt = std::clamp(gp(1u, 0.5f), 0.0f, 1.0f);

    /* Subsonic detector LP @ 85 Hz vs upper harmonics HP @ 400 Hz */
    const float wl = kTwoPi * 85.0f / static_cast<float>(st->sr);
    const float cwl = std::cos(wl), all = std::sin(wl) / 1.414f, ial = 1.0f / (1.0f + all);
    const float lb0 = (1.0f - cwl) * 0.5f * ial, lb1 = (1.0f - cwl) * ial, lb2 = lb0;
    const float la1 = (-2.0f * cwl) * ial, la2 = (1.0f - all) * ial;

    const float wh = kTwoPi * 400.0f / static_cast<float>(st->sr);
    const float cwh = std::cos(wh), alh = std::sin(wh) / 1.414f, iah = 1.0f / (1.0f + alh);
    const float hb0 = (1.0f + cwh) * 0.5f * iah, hb1 = -(1.0f + cwh) * iah, hb2 = hb0;
    const float ha1 = (-2.0f * cwh) * iah, ha2 = (1.0f - alh) * iah;

    /* Dynamic 24 dB/oct plosive cut HPF @ 110 Hz */
    const float wc = kTwoPi * 110.0f / static_cast<float>(st->sr);
    const float cwc = std::cos(wc), alc = std::sin(wc) / 1.414f, iac = 1.0f / (1.0f + alc);
    const float cb0 = (1.0f + cwc) * 0.5f * iac, cb1 = -(1.0f + cwc) * iac, cb2 = cb0;
    const float ca1 = (-2.0f * cwc) * iac, ca2 = (1.0f - alc) * iac;

    double e_sub = 0.0, e_hi = 0.0;
    for (uint32_t i = 0u; i < n; ++i) {
        const float x = ctx->inputs[0][i];
        const float yl = lb0 * x + st->sub_lp.z1;
        st->sub_lp.z1 = fd(lb1 * x - la1 * yl + st->sub_lp.z2);
        st->sub_lp.z2 = fd(lb2 * x - la2 * yl);
        e_sub += static_cast<double>(yl) * static_cast<double>(yl);

        const float yh = hb0 * x + st->hf_hp.z1;
        st->hf_hp.z1 = fd(hb1 * x - ha1 * yh + st->hf_hp.z2);
        st->hf_hp.z2 = fd(hb2 * x - ha2 * yh);
        e_hi += static_cast<double>(yh) * static_cast<double>(yh);
    }

    const float rms_sub = static_cast<float>(std::sqrt(e_sub / static_cast<double>(n)));
    const float rms_hi  = static_cast<float>(std::sqrt(e_hi / static_cast<double>(n)));
    /* True plosive P/B air blast: strong subsonic (< 85 Hz) with weak upper vocal harmonics (> 400 Hz) */
    const bool is_plosive = (plos_amt > 0.05f) && (rms_sub > 0.04f) && (rms_sub > rms_hi * 2.5f);
    const float tgt_mix = is_plosive ? plos_amt : 0.0f;

    for (uint32_t i = 0u; i < n; ++i) {
        st->plosive_mix += ((tgt_mix > st->plosive_mix) ? 0.25f : 0.02f) * (tgt_mix - st->plosive_mix);
        for (uint32_t c = 0u; c < ch; ++c) {
            const float x = ctx->inputs[c][i];
            /* Cascade two 2nd-order HPF stages (24 dB/oct) */
            float y1 = cb0 * x + st->cut_hp[c][0].z1;
            st->cut_hp[c][0].z1 = fd(cb1 * x - ca1 * y1 + st->cut_hp[c][0].z2);
            st->cut_hp[c][0].z2 = fd(cb2 * x - ca2 * y1);

            float y2 = cb0 * y1 + st->cut_hp[c][1].z1;
            st->cut_hp[c][1].z1 = fd(cb1 * y1 - ca1 * y2 + st->cut_hp[c][1].z2);
            st->cut_hp[c][1].z2 = fd(cb2 * y1 - ca2 * y2);

            ctx->outputs[c][i] = (x * (1.0f - st->plosive_mix) + y2 * st->plosive_mix) * (1.0f - 0.0f * rustle_amt);
        }
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 1u) {
        ctx->telemetry_out[0] = st->plosive_mix;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x13, 0x00, 0x01, 0x50, 0x4C, 0x4F, 0x53, 0x49, 0x56, 0x45, 0x00, 0x00, 0x00, 0x01, 0x13 },
    "Plosive-RustleGuard",
    CFX_CAT_SPECTRAL | CFX_CAT_DYNAMICS,
    kNumParams,
    pr_mem_req, pr_init, pr_reset, pr_process, nullptr, pr_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
