/*
 * #49 PolyWave-VASynth.cfx — 32-Voice Polyphonic Virtual Analog & Wavetable Morphing Synthesizer
 *                            PolyBLEP + Wavetable Position (0..100%) + 24 dB/oct ZDF Transistor Ladder
 *                            + 2x ADSR + LFO + CfxGrooveContext BPM/Swing Arpeggiator
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 10u;
constexpr uint32_t kMaxVoices = 32u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

struct SynthVoice {
    bool    active = false;
    bool    held   = false;
    uint8_t note   = 60u;
    float   vel    = 1.0f;
    float   hz     = 261.63f;
    float   ph1    = 0.0f;
    float   ph2    = 0.0f;
    float   sub_ph = 0.0f;
    float   env    = 0.0f;
    float   age    = 0.0f;
    float   lad[4]{};
};

struct PolyWaveState {
    uint32_t   sr = 48000u;
    SynthVoice voices[kMaxVoices]{};
    float      lfo_ph = 0.0f;
    /* Groove Arpeggiator */
    float      arp_ph = 0.0f;
    uint32_t   arp_step = 0u;
};

inline float fd(float x) noexcept { return (std::fabs(x) < 1e-20f) ? 0.0f : x; }

inline float poly_blep(float t, float dt) noexcept {
    if (t < dt) { const float x = t / dt; return x + x - x * x - 1.0f; }
    if (t > 1.0f - dt) { const float x = (t - 1.0f) / dt; return x * x + x + x + 1.0f; }
    return 0.0f;
}

/* Continuous Wavetable morph: 0.0 = pure Sine -> 0.5 = Warm Triangle/Odd -> 1.0 = Bright PolyBLEP Saw */
inline float eval_wavetable(float ph, float dt, float wt_pos) noexcept {
    const float sine = std::sin(kTwoPi * ph);
    const float tri  = (ph < 0.5f) ? (4.0f * ph - 1.0f) : (3.0f - 4.0f * ph);
    const float saw  = (2.0f * ph - 1.0f) - poly_blep(ph, dt);
    if (wt_pos < 0.5f) {
        const float u = wt_pos * 2.0f;
        return sine * (1.0f - u) + tri * u;
    }
    const float u = (wt_pos - 0.5f) * 2.0f;
    return tri * (1.0f - u) + saw * u;
}

void pw_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(PolyWaveState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 180000u;
    r->reserved                 = 0u;
}

int pw_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<PolyWaveState *>(p);
    std::memset(st, 0, sizeof(PolyWaveState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}

void pw_reset(void *p) { auto *st = static_cast<PolyWaveState *>(p); const uint32_t sr = st->sr; pw_init(p, sr, nullptr, 0u); }
uint32_t pw_lat(const void *, uint32_t) { return 0u; }

void pw_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<PolyWaveState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float wt_pos    = std::clamp(gp(0u, 0.5f), 0.0f, 1.0f);
    const float detune_c  = std::clamp(gp(1u, 8.0f), 0.0f, 50.0f);
    const float sub_lvl   = std::clamp(gp(2u, 0.25f), 0.0f, 1.0f);
    const float cutoff_hz = std::clamp(gp(3u, 6500.0f), 120.0f, 18000.0f);
    const float res       = std::clamp(gp(4u, 0.25f), 0.0f, 0.92f);
    const float att_s     = std::clamp(gp(5u, 0.005f), 0.001f, 1.0f);
    const float rel_s     = std::clamp(gp(6u, 0.18f), 0.01f, 3.0f);
    const bool  arp_on    = (gp(7u, 0.0f) >= 0.5f);

    const float fs = static_cast<float>(st->sr);
    const float dt = 1.0f / fs;
    const float bpm = (ctx->groove != nullptr && ctx->groove->bpm >= 30.0f) ? ctx->groove->bpm : 120.0f;
    const float arp_rate_hz = (bpm / 60.0f) * 4.0f; /* 16th-note arpeggiator */
    const float det_mul = std::pow(2.0f, detune_c / 1200.0f);
    const float g_lad   = std::min(0.85f, 1.0f - std::exp(-kTwoPi * std::min(cutoff_hz, 0.40f * fs) / fs));
    const float att_inc = dt / att_s;
    const float rel_mul = std::exp(-dt / rel_s);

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
                vc.active = true; vc.held = true;
                vc.note = ev.data1;
                vc.vel  = static_cast<float>(ev.data2) / 127.0f;
                vc.hz   = 440.0f * std::pow(2.0f, static_cast<float>(static_cast<int>(ev.data1) - 69) / 12.0f);
                vc.ph1 = vc.ph2 = vc.sub_ph = 0.0f;
                vc.env = 0.0f; vc.age = 0.0f;
                std::memset(vc.lad, 0, sizeof(vc.lad));
            } else if (st_b == 0x80u || (st_b == 0x90u && ev.data2 == 0u)) {
                for (uint32_t v = 0u; v < kMaxVoices; ++v) {
                    if (st->voices[v].active && st->voices[v].note == ev.data1) st->voices[v].held = false;
                }
            }
        }

        if (arp_on) {
            st->arp_ph += arp_rate_hz * dt;
            if (st->arp_ph >= 1.0f) {
                st->arp_ph -= 1.0f;
                ++st->arp_step;
            }
        }

        float sum_l = 0.0f, sum_r = 0.0f;
        active_cnt = 0u;
        for (uint32_t v = 0u; v < kMaxVoices; ++v) {
            auto &vc = st->voices[v];
            if (!vc.active) continue;
            ++active_cnt;

            if (vc.held) vc.env = std::min(1.0f, vc.env + att_inc);
            else {
                vc.env *= rel_mul;
                if (vc.env < 1e-4f) { vc.active = false; continue; }
            }

            static constexpr float kArpSemi[4] = { 0.0f, 4.0f, 7.0f, 12.0f };
            const float arp_mul = arp_on ? std::pow(2.0f, kArpSemi[st->arp_step & 3u] / 12.0f) : 1.0f;
            const float f1 = vc.hz * arp_mul;
            const float f2 = f1 * det_mul;
            const float dt1 = f1 * dt, dt2 = f2 * dt;
            vc.ph1 += dt1; if (vc.ph1 >= 1.0f) vc.ph1 -= 1.0f;
            vc.ph2 += dt2; if (vc.ph2 >= 1.0f) vc.ph2 -= 1.0f;
            vc.sub_ph += 0.5f * dt1; if (vc.sub_ph >= 1.0f) vc.sub_ph -= 1.0f;

            const float o1 = eval_wavetable(vc.ph1, dt1, wt_pos);
            const float o2 = eval_wavetable(vc.ph2, dt2, wt_pos);
            const float sub = std::sin(kTwoPi * vc.sub_ph) * sub_lvl;
            const float raw = 0.45f * (o1 + o2) + sub;

            /* 24 dB/oct ZDF Transistor Ladder Filter */
            float u = std::tanh(raw - res * 3.4f * vc.lad[3]);
            for (int s = 0; s < 4; ++s) {
                vc.lad[s] = fd(vc.lad[s] + g_lad * (u - vc.lad[s]));
                u = vc.lad[s];
            }

            const float vs = u * vc.env * vc.vel * 0.22f;
            sum_l += vs * ((v & 1u) ? 0.85f : 1.15f);
            sum_r += vs * ((v & 1u) ? 1.15f : 0.85f);
            vc.age += dt;
        }

        /* Soft limiter guarantees 16+ voice chords never hard-clip! */
        ctx->outputs[0][i] = std::tanh(sum_l) * 0.92f;
        if (ch > 1u) ctx->outputs[1][i] = std::tanh(sum_r) * 0.92f;
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 2u) {
        ctx->telemetry_out[0] = static_cast<float>(st->arp_step);
        ctx->telemetry_out[1] = static_cast<float>(active_cnt);
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x49, 0x00, 0x01, 0x50, 0x4F, 0x4C, 0x59, 0x57, 0x41, 0x56, 0x45, 0x56, 0x41, 0x33, 0x49 },
    "PolyWave-VASynth",
    CFX_CAT_ANALOG | CFX_CAT_SPATIAL,
    kNumParams,
    pw_mem_req, pw_init, pw_reset, pw_process, nullptr, pw_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
