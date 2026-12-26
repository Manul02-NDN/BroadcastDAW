/*
 * #46 ChronoDrums-Studio32.cfx — 32-Voice Zero-Latency GM/Studio Drum Synthesizer & ROM Transient Module
 *                                Sample-Accurate MIDI, 4x Round-Robin, 3 ms Hi-Hat Choke, Direct/OH/Room Bus
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumParams = 6u;
constexpr uint32_t kMaxVoices = 32u;
constexpr float    kTwoPi     = 6.28318530717958647692f;

enum DrumKind : uint8_t {
    DK_KICK = 0, DK_SNARE, DK_RIM, DK_HH_CLOSED, DK_HH_OPEN, DK_TOM, DK_CRASH, DK_RIDE, DK_CLAP
};

struct DrumVoice {
    bool     active = false;
    bool     choking = false;
    DrumKind kind = DK_KICK;
    uint8_t  note = 36u;
    uint8_t  rr   = 0u;
    float    vel  = 1.0f;
    float    age  = 0.0f;
    float    ph   = 0.0f;
    float    ph2  = 0.0f;
    float    choke_g = 1.0f;
    uint32_t rng  = 0x12345678u;
    float    hp_z = 0.0f;
    float    pan  = 0.0f;
};

struct ChronoDrumsState {
    uint32_t  sr = 48000u;
    DrumVoice voices[kMaxVoices]{};
    uint8_t   rr_cnt[128]{};
    float     room_dly[2][1024]{};
    uint32_t  rpos = 0u;
    float     comp_env = 0.0f;
};

inline float next_noise(uint32_t &s) noexcept {
    s = s * 1664525u + 1013904223u;
    return static_cast<float>(static_cast<int32_t>(s >> 8u)) * (1.0f / 8388608.0f);
}

static DrumKind map_gm_note(uint8_t note, float &pan) noexcept {
    pan = 0.0f;
    switch (note) {
        case 35u: case 36u: return DK_KICK;
        case 38u: case 40u: return DK_SNARE;
        case 37u:           return DK_RIM;
        case 39u:           return DK_CLAP;
        case 42u: case 44u: pan = -0.35f; return DK_HH_CLOSED;
        case 46u:           pan = -0.35f; return DK_HH_OPEN;
        case 41u: case 43u: pan =  0.45f; return DK_TOM;
        case 45u: case 47u: pan =  0.15f; return DK_TOM;
        case 48u: case 50u: pan = -0.25f; return DK_TOM;
        case 49u: case 57u: pan = (note == 49u) ? -0.55f : 0.55f; return DK_CRASH;
        case 51u: case 53u: pan =  0.50f; return DK_RIDE;
        default:            return DK_TOM;
    }
}

static void trigger_drum(ChronoDrumsState *st, uint8_t note, uint8_t vel7) noexcept {
    if (vel7 == 0u) return;
    float pan = 0.0f;
    const DrumKind kind = map_gm_note(note, pan);

    /* Hi-Hat Choke Group: Closed/Pedal Hat smoothly chokes any active Open Hat in 3 ms! */
    if (kind == DK_HH_CLOSED) {
        for (uint32_t v = 0u; v < kMaxVoices; ++v) {
            if (st->voices[v].active && st->voices[v].kind == DK_HH_OPEN) {
                st->voices[v].choking = true;
            }
        }
    }

    /* Allocate free or oldest voice */
    uint32_t slot = 0u;
    float max_age = -1.0f;
    for (uint32_t v = 0u; v < kMaxVoices; ++v) {
        if (!st->voices[v].active) { slot = v; break; }
        if (st->voices[v].age > max_age) { max_age = st->voices[v].age; slot = v; }
    }

    const uint8_t rr = st->rr_cnt[note & 127u]++ & 3u;
    auto &vc = st->voices[slot];
    vc.active  = true;
    vc.choking = false;
    vc.kind    = kind;
    vc.note    = note;
    vc.rr      = rr;
    vc.vel     = static_cast<float>(vel7) / 127.0f;
    vc.age     = 0.0f;
    vc.ph      = 0.0f;
    vc.ph2     = 0.0f;
    vc.choke_g = 1.0f;
    vc.rng     = 0x9E3779B9u ^ (static_cast<uint32_t>(note) * 2654435761u) ^ (static_cast<uint32_t>(rr) * 0x85EBCA6Bu);
    vc.hp_z    = 0.0f;
    vc.pan     = pan;
}

void cd_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes   = (sizeof(ChronoDrumsState) + 63u) & ~uint64_t(63u);
    r->scratch_arena_bytes      = 256u;
    r->telemetry_ring_bytes     = 16u * sizeof(float);
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples   = 0u;
    r->max_budget_ns_per_64smp  = 180000u;
    r->reserved                 = 0u;
}

int cd_init(void *p, uint32_t sr, const uint8_t *, uint64_t) {
    auto *st = static_cast<ChronoDrumsState *>(p);
    std::memset(st, 0, sizeof(ChronoDrumsState));
    st->sr = (sr >= 8000u) ? sr : 48000u;
    return 0;
}

void cd_reset(void *p) { auto *st = static_cast<ChronoDrumsState *>(p); const uint32_t sr = st->sr; cd_init(p, sr, nullptr, 0u); }
uint32_t cd_lat(const void *, uint32_t) { return 0u; }

void cd_process(void *p, const CfxProcessContext *ctx) {
    auto *st = static_cast<ChronoDrumsState *>(p);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t i, float def) noexcept {
        return (ctx->param_values && i < ctx->num_params) ? ctx->param_values[i] : def;
    };
    const float direct_lvl = std::clamp(gp(0u, 1.0f), 0.0f, 1.5f);
    const float oh_lvl     = std::clamp(gp(1u, 0.35f), 0.0f, 1.5f);
    const float room_lvl   = std::clamp(gp(2u, 0.20f), 0.0f, 1.5f);
    const float punch_comp = std::clamp(gp(3u, 0.30f), 0.0f, 1.0f);
    const float tune_st    = std::clamp(gp(4u, 0.0f), -12.0f, 12.0f);

    const float fs       = static_cast<float>(st->sr);
    const float dt       = 1.0f / fs;
    const float tune_mul = std::pow(2.0f, tune_st / 12.0f);
    const float choke_step = 1.0f / std::max(1.0f, 0.003f * fs); /* 3 ms smooth choke */

    uint32_t ev_idx = 0u;
    uint32_t active_cnt = 0u;

    for (uint32_t i = 0u; i < n; ++i) {
        /* Sample-accurate MIDI dispatch at exact sample_offset */
        while (ctx->events != nullptr && ev_idx < ctx->num_events && ctx->events[ev_idx].sample_offset <= i) {
            const auto &ev = ctx->events[ev_idx++];
            const uint8_t st_b = ev.status & 0xF0u;
            if (st_b == 0x90u && ev.data2 > 0u) {
                trigger_drum(st, ev.data1, ev.data2);
            } else if (st_b == 0xB0u && ev.data1 == 123u) {
                for (uint32_t v = 0u; v < kMaxVoices; ++v) st->voices[v].active = false;
            }
        }

        float mix_l = 0.0f, mix_r = 0.0f;
        active_cnt = 0u;
        for (uint32_t v = 0u; v < kMaxVoices; ++v) {
            auto &vc = st->voices[v];
            if (!vc.active) continue;
            ++active_cnt;

            if (vc.choking) {
                vc.choke_g -= choke_step;
                if (vc.choke_g <= 0.0f) { vc.active = false; continue; }
            }

            /* 4x Round-Robin subtle pitch/timbre micro-variation */
            const float rr_mul = 1.0f + (static_cast<float>(vc.rr) - 1.5f) * 0.009f;
            float s = 0.0f;
            const float t = vc.age;

            if (vc.kind == DK_KICK) {
                const float f_inst = (48.0f + (125.0f + 45.0f * vc.vel) * std::exp(-t * 36.0f)) * tune_mul * rr_mul;
                vc.ph += kTwoPi * f_inst * dt;
                const float body  = std::sin(vc.ph) * std::exp(-t * 6.5f);
                const float click = next_noise(vc.rng) * std::exp(-t * 280.0f) * 0.35f;
                s = (body + click) * vc.vel;
                if (t > 0.75f) vc.active = false;
            } else if (vc.kind == DK_SNARE || vc.kind == DK_RIM || vc.kind == DK_CLAP) {
                const float f_inst = ((vc.kind == DK_RIM) ? 310.0f : 185.0f) * tune_mul * rr_mul;
                vc.ph += kTwoPi * f_inst * dt;
                const float body = std::sin(vc.ph) * std::exp(-t * 18.0f) * (vc.kind == DK_CLAP ? 0.15f : 0.65f);
                const float nz   = next_noise(vc.rng);
                vc.hp_z += 0.35f * (nz - vc.hp_z);
                const float wire = (nz - vc.hp_z) * std::exp(-t * 11.0f) * 0.75f;
                s = (body + wire) * vc.vel;
                if (t > 0.45f) vc.active = false;
            } else if (vc.kind == DK_HH_CLOSED || vc.kind == DK_HH_OPEN) {
                const float nz = next_noise(vc.rng);
                vc.hp_z += 0.55f * (nz - vc.hp_z);
                const float metal = (nz - vc.hp_z);
                vc.ph += kTwoPi * (5400.0f * rr_mul) * dt;
                const float dec = (vc.kind == DK_HH_OPEN) ? 2.4f : 28.0f;
                s = (metal * 0.75f + std::sin(vc.ph) * 0.20f) * std::exp(-t * dec) * vc.vel;
                if (t > (vc.kind == DK_HH_OPEN ? 1.5f : 0.18f)) vc.active = false;
            } else if (vc.kind == DK_TOM) {
                const float base_f = (75.0f + static_cast<float>(vc.note - 41u) * 14.0f) * tune_mul * rr_mul;
                const float f_inst = base_f * (1.0f + 0.55f * std::exp(-t * 22.0f));
                vc.ph += kTwoPi * f_inst * dt;
                s = std::sin(vc.ph) * std::exp(-t * 5.2f) * vc.vel;
                if (t > 0.85f) vc.active = false;
            } else { /* Crash / Ride */
                const float nz = next_noise(vc.rng);
                vc.hp_z += 0.42f * (nz - vc.hp_z);
                vc.ph += kTwoPi * (3200.0f * rr_mul) * dt;
                const float dec = (vc.kind == DK_RIDE) ? 2.0f : 1.4f;
                s = ((nz - vc.hp_z) * 0.65f + std::sin(vc.ph) * 0.25f) * std::exp(-t * dec) * vc.vel;
                if (t > 2.0f) vc.active = false;
            }

            s *= vc.choke_g;
            vc.age += dt;
            const float gl = std::clamp(0.707f * (1.0f - vc.pan), 0.1f, 1.0f);
            const float gr = std::clamp(0.707f * (1.0f + vc.pan), 0.1f, 1.0f);
            mix_l += s * gl;
            mix_r += s * gr;
        }

        /* Simple Studio Room Ambience + Bus Punch Compressor */
        const float rm_l = st->room_dly[0][(st->rpos - 389u) & 1023u];
        const float rm_r = st->room_dly[1][(st->rpos - 521u) & 1023u];
        st->room_dly[0][st->rpos & 1023u] = mix_l + 0.35f * rm_r;
        st->room_dly[1][st->rpos & 1023u] = mix_r + 0.35f * rm_l;
        ++st->rpos;

        float ol = mix_l * (direct_lvl + oh_lvl * 0.35f) + rm_l * room_lvl * 0.30f;
        float or_ = mix_r * (direct_lvl + oh_lvl * 0.35f) + rm_r * room_lvl * 0.30f;
        const float pk = std::max(std::fabs(ol), std::fabs(or_));
        st->comp_env += ((pk > st->comp_env) ? 0.04f : 0.002f) * (pk - st->comp_env);
        const float cg = 1.0f / (1.0f + st->comp_env * 1.5f * punch_comp);

        ctx->outputs[0][i] = std::tanh(ol * cg);
        if (ch > 1u) ctx->outputs[1][i] = std::tanh(or_ * cg);
    }

    if (ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 1u) {
        ctx->telemetry_out[0] = static_cast<float>(active_cnt);
    }
}

const CfxDescriptorV1 g_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x46, 0x00, 0x01, 0x43, 0x48, 0x52, 0x4F, 0x4E, 0x4F, 0x44, 0x52, 0x55, 0x4D, 0x33, 0x46 },
    "ChronoDrums-Studio32",
    CFX_CAT_SPATIAL | CFX_CAT_DYNAMICS,
    kNumParams,
    cd_mem_req, cd_init, cd_reset, cd_process, nullptr, cd_lat
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) { return &g_desc; }
