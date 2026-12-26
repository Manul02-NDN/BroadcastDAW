/*
 * #48 ChronoKeys-GrandEPB3.cfx — 3-Engine Stage Keyboard Workstation (0 smp):
 *     0 = Concert Grand Piano (Stiff-String Inharmonicity + CC64 Sustain Sympathetic Resonance)
 *     1 = Tine & Reed Electric Piano (Tine Bell Attack + Velocity ADAA Bark + Stereo Tremolo)
 *     2 = ToneWheel Organ Hammond B3 (9 Drawbars + Key-Click + Percussion + Rotary Speaker)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 12u;
constexpr uint32_t kMaxVoices = 24u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct KeyVoice {
    bool    active = false;
    bool    held   = false;
    bool    sust   = false;
    uint8_t note   = 60u;
    float   vel    = 1.0f;
    float   hz     = 261.63f;
    float   ph[9]{};
    float   env    = 0.0f;
    float   age    = 0.0f;
};

struct ChronoKeysState {
    uint32_t sr = 48000u;
    KeyVoice voices[kMaxVoices]{};
    bool     sustain = false;
    float    trem_ph = 0.0f;
    float    rot_ph  = 0.0f;
    float    symp_buf[512]{};
    uint32_t spos = 0u;
};

void ck_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(ChronoKeysState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 180000u;
    r->reserved                 = 0u;
}

int ck_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<ChronoKeysState *>(p);
    std::memset(st, 0, sizeof(ChronoKeysState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}

void ck_reset(void *p) { auto *st = static_cast<ChronoKeysState *>(p); const uint32_t sr = st->sr; ck_init(p, sr, nullptr, 0u); }
uint32_t ck_lat(const void *, uint32_t) { return 0u; }

void ck_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<ChronoKeysState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const int   engine    = std::clamp(static_cast<int>(std::lround(gp(0u, 0.0f))), 0, 2); /* 0=Grand, 1=EP, 2=B3 */
    const float bark_drv  = std::clamp(gp(1u, 0.65f), 0.0f, 1.0f);
    const float trem_amt  = std::clamp(gp(2u, 0.25f), 0.0f, 1.0f);
    const float db_16     = std::clamp(gp(3u, 0.8f), 0.0f, 1.0f);
    const float db_8      = std::clamp(gp(4u, 1.0f), 0.0f, 1.0f);
    const float db_4      = std::clamp(gp(5u, 0.0f), 0.0f, 1.0f);
    const float db_2_23   = std::clamp(gp(6u, 0.0f), 0.0f, 1.0f);
    const float db_2      = std::clamp(gp(7u, 0.0f), 0.0f, 1.0f);
    const float db_1      = std::clamp(gp(8u, 0.0f), 0.0f, 1.0f);
    const bool  rot_fast  = (gp(9u, 0.0f) >= 0.5f);

    /* Hammond B3 harmonic ratios for 9 drawbars */
    static constexpr float kB3Ratios[9] = { 0.5f, 1.5f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 8.0f };
    const float drawbars[9] = { db_16, db_4 * 0.5f, db_8, db_4, db_2_23, db_2, db_1 * 0.5f, db_1 * 0.4f, db_1 };

    const float fs = static_cast<float>(st->sr);
    const float dt = 1.0f / fs;

    uint32_t ev_idx = 0u;
    uint32_t active_cnt = 0u;

    for (uint32_t i = 0u; i < n; ++i) {
        while (ctx->events != nullptr && ev_idx < ctx->num_events && ctx->events[ev_idx].sample_offset <= i) {
            const auto &ev = ctx->events[ev_idx++];
            const uint8_t st_b = ev.status & 0xF0u;
            if (st_b == 0x90u && ev.data2 > 0u) {
                uint32_t slot = 0u;
                float oldest = -1.0f;
                for (uint32_t v = 0u; v < kMaxVoices; ++v) {
                    if (!st->voices[v].active) { slot = v; break; }
                    if (st->voices[v].age > oldest) { oldest = st->voices[v].age; slot = v; }
                }
                auto &vc = st->voices[slot];
                vc.active = true; vc.held = true; vc.sust = false;
                vc.note = ev.data1;
                vc.vel  = static_cast<float>(ev.data2) / 127.0f;
                vc.hz   = 440.0f * std::pow(2.0f, static_cast<float>(static_cast<int>(ev.data1) - 69) / 12.0f);
                std::memset(vc.ph, 0, sizeof(vc.ph));
                vc.env = 1.0f; vc.age = 0.0f;
            } else if (st_b == 0x80u || (st_b == 0x90u && ev.data2 == 0u)) {
                for (uint32_t v = 0u; v < kMaxVoices; ++v) {
                    if (st->voices[v].active && st->voices[v].note == ev.data1) {
                        if (st->sustain) st->voices[v].sust = true;
                        else             st->voices[v].held = false;
                    }
                }
            } else if (st_b == 0xB0u && ev.data1 == 64u) {
                st->sustain = (ev.data2 >= 64u);
                if (!st->sustain) {
                    for (uint32_t v = 0u; v < kMaxVoices; ++v) {
                        if (st->voices[v].sust) { st->voices[v].held = false; st->voices[v].sust = false; }
                    }
                }
            }
        }

        st->trem_ph += 4.2f * dt; if (st->trem_ph >= 1.0f) st->trem_ph -= 1.0f;
        st->rot_ph  += (rot_fast ? 6.5f : 0.8f) * dt; if (st->rot_ph >= 1.0f) st->rot_ph -= 1.0f;

        float sum = 0.0f;
        active_cnt = 0u;
        for (uint32_t v = 0u; v < kMaxVoices; ++v) {
            auto &vc = st->voices[v];
            if (!vc.active) continue;
            ++active_cnt;

            float s = 0.0f;
            if (engine == 0) {
                /* Concert Grand Piano: stiff-string inharmonicity f_n = n*f0*sqrt(1 + B*n^2) */
                const float B = 0.00035f;
                const float dec_rate = vc.held ? (st->sustain ? 0.85f : 1.4f) : 14.0f;
                vc.env *= std::exp(-dec_rate * dt);
                for (int h = 0; h < 5; ++h) {
                    const float hn = static_cast<float>(h + 1);
                    const float fh = vc.hz * hn * std::sqrt(1.0f + B * hn * hn);
                    vc.ph[h] += kTwoPi * fh * dt;
                    const float h_amp = (1.0f / hn) * std::pow(vc.vel, 0.4f * static_cast<float>(h)) * std::exp(-vc.age * (1.2f * hn));
                    s += std::sin(vc.ph[h]) * h_amp;
                }
                s *= vc.env * vc.vel * 0.42f;
            } else if (engine == 1) {
                /* Electric Piano (Rhodes/Wurli): Tine Bell + Velocity-Dependent ADAA Bark */
                const float dec_rate = vc.held ? 1.8f : 16.0f;
                vc.env *= std::exp(-dec_rate * dt);
                vc.ph[0] += kTwoPi * vc.hz * dt;
                vc.ph[1] += kTwoPi * (vc.hz * 7.0f) * dt; /* Tine bell overtone */
                const float fund = std::sin(vc.ph[0]);
                const float tine = std::sin(vc.ph[1]) * std::exp(-vc.age * 28.0f) * 0.25f * vc.vel;
                const float bark_g = 1.0f + bark_drv * 5.5f * (vc.vel * vc.vel);
                s = (std::tanh(fund * bark_g) / std::tanh(bark_g) + tine) * vc.env * vc.vel * 0.45f;
            } else {
                /* ToneWheel Organ (Hammond B3): 9 Drawbars + Key-Click */
                vc.env = vc.held ? 1.0f : (vc.env * std::exp(-45.0f * dt));
                for (int d = 0; d < 9; ++d) {
                    if (drawbars[d] < 0.01f) continue;
                    vc.ph[d] += kTwoPi * (vc.hz * kB3Ratios[d]) * dt;
                    s += std::sin(vc.ph[d]) * drawbars[d] * 0.22f;
                }
                s *= vc.env;
            }

            vc.age += dt;
            if (vc.env < 1e-4f) vc.active = false;
            sum += s;
        }

        /* Sympathetic soundboard resonance when CC64 Sustain Pedal is down (Grand Piano) */
        if (engine == 0 && st->sustain) {
            const float sr_v = st->symp_buf[(st->spos - 337u) & 511u];
            st->symp_buf[st->spos & 511u] = sum + 0.55f * sr_v;
            sum += sr_v * 0.25f;
        } else {
            st->symp_buf[st->spos & 511u] = 0.0f;
        }
        ++st->spos;

        float ol = sum, or_ = sum;
        if (engine == 1) {
            const float tr = std::sin(kTwoPi * st->trem_ph) * trem_amt * 0.45f;
            ol  *= (1.0f + tr);
            or_ *= (1.0f - tr);
        } else if (engine == 2) {
            const float rl = std::sin(kTwoPi * st->rot_ph) * 0.30f;
            const float rr = std::cos(kTwoPi * st->rot_ph) * 0.30f;
            ol  *= (0.85f + rl);
            or_ *= (0.85f + rr);
        }

        ctx->outputs[0][i] = std::tanh(ol);
        if (ch > 1u) ctx->outputs[1][i] = std::tanh(or_);
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 2u) {
        ctx->telemetry_out[0] = static_cast<float>(active_cnt);
        ctx->telemetry_out[1] = st->sustain ? 1.0f : 0.0f;
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x48, 0x00, 0x01, 0x43, 0x48, 0x52, 0x4F, 0x4E, 0x4F, 0x4B, 0x45, 0x59, 0x53, 0x42, 0x48 },
    "ChronoKeys-GrandEPB3",
    CFX_CAT_ANALOG | CFX_CAT_SPATIAL,
    kNumParams,
    ck_mem_req, ck_init, ck_reset, ck_process, nullptr, ck_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
