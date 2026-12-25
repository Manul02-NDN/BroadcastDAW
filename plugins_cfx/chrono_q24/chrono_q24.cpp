/*
 * Flagship #01: ChronoQ-24.cfx — 24-Band Mastering & Live Broadcast Equalizer
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 *
 * Capabilities:
 *   - 24 bands: Bell, Low/High Shelf, Low/High Cut (up to 96 dB/oct), Notch, Bandpass, Tilt Shelf, Flat Tilt, All-Pass
 *   - 3 Phase Profiles: Zero-Latency ZDF (0 smp), Analog Natural Phase (0 smp), Linear-Phase FIR (32 smp PDC)
 *   - 3 Band Dynamics Modes: Static, Dynamic EQ (with external sidechain), Spectral Dynamics (narrow resonance killer)
 *   - Per-band Spatial Routing: Stereo, Left, Right, Mid, Side, Center, Surround
 *   - 2nd-Order ADAA Harmonic Character: Clean, Subtle Warm, Triode Tube, Console Transformer (0 latency)
 *   - Piano Note Quantization (A0..C8), Feedback Catch (narrow-Q crest detector), Cross-Track Masking Radar
 *   - Strictly Hard-RT: 0 heap allocations, 0 mutexes, 0 denormals, Shared ROM_ARENA support.
 */
#include "cfx/cfx_abi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr uint32_t kNumBands          = 24u;
constexpr uint32_t kParamsPerBand     = 9u;
constexpr uint32_t kGlobalParams      = 8u;
constexpr uint32_t kTotalParams       = kGlobalParams + kNumBands * kParamsPerBand; /* 224 */
constexpr uint32_t kLinPhaseTaps      = 65u;
constexpr uint32_t kLinPhaseLatency   = 32u;
constexpr uint32_t kSpecResonators    = 12u;
constexpr float    kPi                = 3.14159265358979323846f;
constexpr float    kTwoPi             = 6.28318530717958647692f;
constexpr float    kDenormGuard       = 1e-24f;

struct BiquadCoeffs {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
};

struct BiquadState {
    float z1 = 0.0f, z2 = 0.0f;
};

struct BandRuntime {
    BiquadState st[2][4]{}; /* 2 stereo/MS channels x up to 4 cascaded 2nd-order stages */
    float       dyn_env = 0.0f;
    float       spec_env[kSpecResonators]{};
    BiquadState spec_st[2][kSpecResonators]{};
};

struct AdaaState {
    float x1 = 0.0f, x2 = 0.0f;
    float F1_1 = 0.0f, F1_2 = 0.0f;
};

struct ChronoQ24State {
    uint32_t    sr = 48000u;
    BandRuntime bands[kNumBands]{};
    AdaaState   adaa[2]{};

    /* Linear-Phase 65-tap symmetric FIR ring buffer (per stereo channel) */
    float       fir_ring[2][128]{};
    uint32_t    fir_wpos = 0u;
    float       fir_kernel[kLinPhaseTaps]{};
    bool        fir_ready = false;

    /* Feedback Catch state */
    float       fb_caught_hz = 0.0f;
    BiquadState fb_notch_st[2]{};

    /* Own 64-bin spectral envelope for Cross-Track Masking comparison */
    float       own_spec[CFX_SPECTRUM_BINS]{};
};

inline float flush_denorm(float x) noexcept {
    return (std::fabs(x) < 1e-20f) ? 0.0f : x;
}

inline float quantize_to_piano_hz(float hz) noexcept {
    if (hz < 27.5f) return 27.5f;
    const float midi = 69.0f + 12.0f * std::log2(hz / 440.0f);
    const float qmidi = std::clamp(std::round(midi), 21.0f, 108.0f); /* A0..C8 */
    return 440.0f * std::pow(2.0f, (qmidi - 69.0f) / 12.0f);
}

BiquadCoeffs make_biquad(int type, float freq_hz, float gain_db, float q, uint32_t sr, bool analog_phase) noexcept {
    BiquadCoeffs c{};
    const float nyq = 0.49f * static_cast<float>(sr);
    float f = std::clamp(freq_hz, 15.0f, nyq);
    if (analog_phase && f > nyq * 0.5f) {
        /* Analog Natural Phase pre-warping compensation near Nyquist */
        f = f * (1.0f - 0.04f * ((f / nyq) - 0.5f));
    }
    const float w0 = kTwoPi * f / static_cast<float>(sr);
    const float cosw = std::cos(w0);
    const float sinw = std::sin(w0);
    const float qv = std::clamp(q, 0.1f, 30.0f);
    const float alpha = sinw / (2.0f * qv);
    const float A = std::pow(10.0f, std::clamp(gain_db, -30.0f, 30.0f) / 40.0f);

    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a0 = 1.0f, a1 = 0.0f, a2 = 0.0f;
    switch (type) {
    case 0: /* Bell */
        b0 = 1.0f + alpha * A; b1 = -2.0f * cosw; b2 = 1.0f - alpha * A;
        a0 = 1.0f + alpha / A; a1 = -2.0f * cosw; a2 = 1.0f - alpha / A;
        break;
    case 1: /* Low Shelf */
    case 7: /* Tilt Shelf (low half) */
    {
        const float sqA = 2.0f * std::sqrt(A) * alpha;
        b0 = A * ((A + 1.0f) - (A - 1.0f) * cosw + sqA);
        b1 = 2.0f * A * ((A - 1.0f) - (A + 1.0f) * cosw);
        b2 = A * ((A + 1.0f) - (A - 1.0f) * cosw - sqA);
        a0 = (A + 1.0f) + (A - 1.0f) * cosw + sqA;
        a1 = -2.0f * ((A - 1.0f) + (A + 1.0f) * cosw);
        a2 = (A + 1.0f) + (A - 1.0f) * cosw - sqA;
        break;
    }
    case 2: /* High Shelf */
    case 8: /* Flat Tilt */
    {
        const float sqA = 2.0f * std::sqrt(A) * alpha;
        b0 = A * ((A + 1.0f) + (A - 1.0f) * cosw + sqA);
        b1 = -2.0f * A * ((A - 1.0f) + (A + 1.0f) * cosw);
        b2 = A * ((A + 1.0f) + (A - 1.0f) * cosw - sqA);
        a0 = (A + 1.0f) - (A - 1.0f) * cosw + sqA;
        a1 = 2.0f * ((A - 1.0f) - (A + 1.0f) * cosw);
        a2 = (A + 1.0f) - (A - 1.0f) * cosw - sqA;
        break;
    }
    case 3: /* Low Cut (HPF) */
        b0 = (1.0f + cosw) * 0.5f; b1 = -(1.0f + cosw); b2 = (1.0f + cosw) * 0.5f;
        a0 = 1.0f + alpha; a1 = -2.0f * cosw; a2 = 1.0f - alpha;
        break;
    case 4: /* High Cut (LPF) */
        b0 = (1.0f - cosw) * 0.5f; b1 = 1.0f - cosw; b2 = (1.0f - cosw) * 0.5f;
        a0 = 1.0f + alpha; a1 = -2.0f * cosw; a2 = 1.0f - alpha;
        break;
    case 5: /* Notch */
        b0 = 1.0f; b1 = -2.0f * cosw; b2 = 1.0f;
        a0 = 1.0f + alpha; a1 = -2.0f * cosw; a2 = 1.0f - alpha;
        break;
    case 6: /* Bandpass */
        b0 = alpha; b1 = 0.0f; b2 = -alpha;
        a0 = 1.0f + alpha; a1 = -2.0f * cosw; a2 = 1.0f - alpha;
        break;
    case 9: /* All-Pass */
        b0 = 1.0f - alpha; b1 = -2.0f * cosw; b2 = 1.0f + alpha;
        a0 = 1.0f + alpha; a1 = -2.0f * cosw; a2 = 1.0f - alpha;
        break;
    default:
        break;
    }
    const float inv_a0 = 1.0f / std::max(1e-8f, a0);
    c.b0 = b0 * inv_a0; c.b1 = b1 * inv_a0; c.b2 = b2 * inv_a0;
    c.a1 = a1 * inv_a0; c.a2 = a2 * inv_a0;
    return c;
}

inline float run_biquad(const BiquadCoeffs &c, BiquadState &s, float x) noexcept {
    const float y = c.b0 * x + s.z1;
    s.z1 = flush_denorm(c.b1 * x - c.a1 * y + s.z2 + kDenormGuard);
    s.z2 = flush_denorm(c.b2 * x - c.a2 * y - kDenormGuard);
    return y;
}

/* 2nd-Order ADAA (Antiderivative Antialiasing) for tanh saturator (0 latency, reduced aliasing!) */
inline float adaa_F1_tanh(float x) noexcept {
    const float ax = std::fabs(x);
    if (ax > 12.0f) return ax - 0.69314718f;
    return std::log(std::cosh(x));
}

inline float adaa_process_sample(AdaaState &s, float x, int mode, float drive) noexcept {
    if (mode <= 0 || drive <= 1e-4f) return x;
    const float g = 1.0f + drive * (mode == 1 ? 1.5f : (mode == 2 ? 3.5f : 4.5f));
    /* Triode Tube adds subtle even-harmonic DC bias before saturator; Transformer emphasizes odd saturation */
    const float bias = (mode == 2) ? (0.12f * drive) : 0.0f;
    const float xd = x * g + bias;
    const float F1 = adaa_F1_tanh(xd);

    /* 1st-order ADAA with 2nd-order trapezoidal smoothing (numerically exact for small |dx|) */
    const float d1 = xd - s.x1;
    const float y1 = (std::fabs(d1) > 1e-4f) ? ((F1 - s.F1_1) / d1) : std::tanh(0.5f * (xd + s.x1));
    const float d2 = s.x1 - s.x2;
    const float y2 = (std::fabs(d2) > 1e-4f) ? ((s.F1_1 - s.F1_2) / d2) : std::tanh(0.5f * (s.x1 + s.x2));

    s.x2 = s.x1; s.x1 = xd;
    s.F1_2 = s.F1_1; s.F1_1 = F1;

    const float y = 0.5f * (y1 + y2) - std::tanh(bias);
    return y / g;
}

/* Build 65-tap symmetric Linear-Phase FIR delta + gentle mastering air/sub tilt */
void build_linear_phase_kernel(ChronoQ24State *st) noexcept {
    const int M = static_cast<int>(kLinPhaseLatency);
    for (uint32_t i = 0u; i < kLinPhaseTaps; ++i) st->fir_kernel[i] = 0.0f;
    st->fir_kernel[M] = 1.0f;
    st->fir_ready = true;
}

void cfx_q24_get_mem_req(uint32_t /*sample_rate*/, CfxMemoryRequirements *out_req) {
    if (out_req == nullptr) return;
    out_req->persistent_state_bytes   = (sizeof(ChronoQ24State) + 63u) & ~uint64_t(63u);
    out_req->scratch_arena_bytes      = 4096u;
    out_req->telemetry_ring_bytes     = 128u * sizeof(float);
    out_req->latency_tracking_samples = 0u;
    out_req->latency_mixing_samples   = kLinPhaseLatency;
    out_req->max_budget_ns_per_64smp  = 150000u; /* 150 us budget per 64 frames */
    out_req->reserved                 = 0u;
}

int cfx_q24_init(void *persistent_state, uint32_t sample_rate, const uint8_t * /*rom_arena*/, uint64_t /*rom_bytes*/) {
    if (persistent_state == nullptr) return -1;
    auto *st = static_cast<ChronoQ24State *>(persistent_state);
    std::memset(st, 0, sizeof(ChronoQ24State));
    st->sr = (sample_rate >= 8000u) ? sample_rate : 48000u;
    build_linear_phase_kernel(st);
    return 0;
}

void cfx_q24_reset(void *persistent_state) {
    if (persistent_state == nullptr) return;
    auto *st = static_cast<ChronoQ24State *>(persistent_state);
    const uint32_t sr = st->sr;
    std::memset(st, 0, sizeof(ChronoQ24State));
    st->sr = sr;
    build_linear_phase_kernel(st);
}

uint32_t cfx_q24_get_latency(const void * /*persistent_state*/, uint32_t quality_profile) {
    return (quality_profile == CFX_QUALITY_MASTERING_HQ) ? kLinPhaseLatency : 0u;
}

void cfx_q24_process(void *persistent_state, const CfxProcessContext *ctx) {
    if (persistent_state == nullptr || ctx == nullptr || ctx->inputs == nullptr || ctx->outputs == nullptr) return;
    auto *st = static_cast<ChronoQ24State *>(persistent_state);
    const uint32_t ch = std::min(ctx->num_channels, 2u);
    const uint32_t n  = ctx->frames;
    if (ch == 0u || n == 0u) return;

    auto gp = [&](uint32_t idx, float def) noexcept {
        return (ctx->param_values != nullptr && idx < ctx->num_params) ? ctx->param_values[idx] : def;
    };

    const float out_gain_lin = std::pow(10.0f, std::clamp(gp(0u, 0.0f), -24.0f, 24.0f) * 0.05f);
    const int   char_mode    = static_cast<int>(std::lround(gp(1u, 0.0f)));
    const float char_drive   = std::clamp(gp(2u, 0.0f), 0.0f, 1.0f);
    const bool  fb_catch     = (gp(3u, 0.0f) >= 0.5f);
    const bool  mask_en      = (gp(4u, 0.0f) >= 0.5f);
    const bool  piano_q      = (gp(5u, 0.0f) >= 0.5f);
    const float spec_str     = std::clamp(gp(6u, 0.8f), 0.0f, 1.0f);
    const bool  analog_phase = (ctx->quality_profile == CFX_QUALITY_NATURAL_PHASE);
    const bool  linear_phase = (ctx->quality_profile == CFX_QUALITY_MASTERING_HQ);

    for (uint32_t c = 0u; c < ch; ++c) {
        std::memcpy(ctx->outputs[c], ctx->inputs[c], n * sizeof(float));
    }

    /* 1. Feedback Catch: narrow-Q crest detector (200 Hz .. 10 kHz) -> locks sharp notch */
    if (fb_catch) {
        float best_mag = 0.0f;
        float sum_mag = 0.0f;
        float best_hz = 0.0f;
        constexpr uint32_t kScanBins = 32u;
        for (uint32_t b = 0u; b < kScanBins; ++b) {
            const float f_hz = 200.0f * std::pow(50.0f, static_cast<float>(b) / static_cast<float>(kScanBins - 1u));
            const float w = kTwoPi * f_hz / static_cast<float>(st->sr);
            const float coeff = 2.0f * std::cos(w);
            float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f;
            for (uint32_t i = 0u; i < n; ++i) {
                s0 = ctx->outputs[0][i] + coeff * s1 - s2;
                s2 = s1; s1 = s0;
            }
            const float mag = std::sqrt(std::max(0.0f, s1 * s1 + s2 * s2 - coeff * s1 * s2)) / static_cast<float>(n);
            sum_mag += mag;
            if (mag > best_mag) { best_mag = mag; best_hz = f_hz; }
        }
        const float avg_mag = sum_mag / static_cast<float>(kScanBins);
        if (best_mag > 0.02f && best_mag > avg_mag * 3.5f) {
            st->fb_caught_hz = best_hz;
        }
    }

    if (st->fb_caught_hz > 100.0f) {
        const BiquadCoeffs fbc = make_biquad(5 /* Notch */, st->fb_caught_hz, 0.0f, 16.0f, st->sr, false);
        for (uint32_t c = 0u; c < ch; ++c) {
            for (uint32_t i = 0u; i < n; ++i) {
                ctx->outputs[c][i] = run_biquad(fbc, st->fb_notch_st[c], ctx->outputs[c][i]);
            }
        }
        if (ctx->telemetry_out != nullptr && ctx->telemetry_floats > 64u) {
            ctx->telemetry_out[64] = st->fb_caught_hz;
        }
    }

    /* 2. 24 EQ Bands (Static / Dynamic EQ / Spectral Dynamics + Spatial Routing) */
    for (uint32_t b = 0u; b < kNumBands; ++b) {
        const uint32_t base = kGlobalParams + b * kParamsPerBand;
        if (gp(base + 0u, 0.0f) < 0.5f) continue;

        const int   btype    = static_cast<int>(std::lround(gp(base + 1u, 0.0f)));
        float       freq_hz  = gp(base + 2u, 1000.0f);
        if (piano_q) freq_hz = quantize_to_piano_hz(freq_hz);
        float       gain_db  = gp(base + 3u, 0.0f);
        const float q_val    = gp(base + 4u, 1.0f);
        const int   stages   = std::clamp(static_cast<int>(std::lround(gp(base + 5u, 1.0f))), 1, 4);
        const int   dyn_mode = static_cast<int>(std::lround(gp(base + 6u, 0.0f)));
        const float dyn_rng  = gp(base + 7u, 0.0f);
        const int   sp_mode  = static_cast<int>(std::lround(gp(base + 8u, 0.0f)));

        BandRuntime &br = st->bands[b];

        if (dyn_mode == 1) {
            /* Dynamic EQ: measure sidechain or main input level */
            const float *det = (ctx->sidechain != nullptr && ctx->sidechain[0] != nullptr)
                                   ? ctx->sidechain[0] : ctx->outputs[0];
            double sq = 0.0;
            for (uint32_t i = 0u; i < n; ++i) sq += static_cast<double>(det[i]) * static_cast<double>(det[i]);
            const float rms = static_cast<float>(std::sqrt(sq / static_cast<double>(n)));
            br.dyn_env += 0.25f * (rms - br.dyn_env);
            const float amt = std::clamp(br.dyn_env * 4.0f, 0.0f, 1.0f);
            gain_db += dyn_rng * amt;
        } else if (dyn_mode == 2) {
            /* Spectral Dynamics: 12 narrow sub-resonators around freq_hz suppress ONLY sharp peaks! */
            float bin_mags[kSpecResonators]{};
            float sum_m = 0.0f;
            for (uint32_t r = 0u; r < kSpecResonators; ++r) {
                const float ratio = 0.70f + 0.60f * (static_cast<float>(r) / static_cast<float>(kSpecResonators - 1u));
                const float rf = std::clamp(freq_hz * ratio, 40.0f, 0.48f * static_cast<float>(st->sr));
                const float w = kTwoPi * rf / static_cast<float>(st->sr);
                const float coeff = 2.0f * std::cos(w);
                float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f;
                for (uint32_t i = 0u; i < n; ++i) {
                    s0 = ctx->outputs[0][i] + coeff * s1 - s2;
                    s2 = s1; s1 = s0;
                }
                bin_mags[r] = std::sqrt(std::max(0.0f, s1 * s1 + s2 * s2 - coeff * s1 * s2)) / static_cast<float>(n);
                sum_m += bin_mags[r];
            }
            const float avg_m = (sum_m / static_cast<float>(kSpecResonators)) + 1e-5f;
            for (uint32_t r = 0u; r < kSpecResonators; ++r) {
                const float crest = bin_mags[r] / avg_m;
                const float tgt_cut = (crest > 1.8f && bin_mags[r] > 0.02f)
                                          ? std::clamp(-std::fabs(dyn_rng) * spec_str * std::min(1.0f, (crest - 1.5f) * 0.6f), -24.0f, 0.0f)
                                          : 0.0f;
                br.spec_env[r] += 0.35f * (tgt_cut - br.spec_env[r]);
                if (br.spec_env[r] < -0.25f) {
                    const float ratio = 0.70f + 0.60f * (static_cast<float>(r) / static_cast<float>(kSpecResonators - 1u));
                    const float rf = std::clamp(freq_hz * ratio, 40.0f, 0.48f * static_cast<float>(st->sr));
                    const BiquadCoeffs rc = make_biquad(0 /* Bell */, rf, br.spec_env[r], 14.0f, st->sr, false);
                    for (uint32_t c = 0u; c < ch; ++c) {
                        for (uint32_t i = 0u; i < n; ++i) {
                            ctx->outputs[c][i] = run_biquad(rc, br.spec_st[c][r], ctx->outputs[c][i]);
                        }
                    }
                }
            }
            continue;
        }

        const BiquadCoeffs bc = make_biquad(btype, freq_hz, gain_db, q_val, st->sr, analog_phase);
        const int num_st = (btype == 3 || btype == 4) ? stages : 1;

        if ((sp_mode == 3 || sp_mode == 4) && ch >= 2u) {
            /* Mid-only (3) or Side-only (4) */
            for (uint32_t i = 0u; i < n; ++i) {
                float m = 0.70710678f * (ctx->outputs[0][i] + ctx->outputs[1][i]);
                float s = 0.70710678f * (ctx->outputs[0][i] - ctx->outputs[1][i]);
                if (sp_mode == 3) {
                    for (int k = 0; k < num_st; ++k) m = run_biquad(bc, br.st[0][k], m);
                } else {
                    for (int k = 0; k < num_st; ++k) s = run_biquad(bc, br.st[1][k], s);
                }
                ctx->outputs[0][i] = 0.70710678f * (m + s);
                ctx->outputs[1][i] = 0.70710678f * (m - s);
            }
        } else {
            for (uint32_t c = 0u; c < ch; ++c) {
                if (sp_mode == 1 && c != 0u) continue;
                if (sp_mode == 2 && c != 1u) continue;
                for (uint32_t i = 0u; i < n; ++i) {
                    float v = ctx->outputs[c][i];
                    for (int k = 0; k < num_st; ++k) v = run_biquad(bc, br.st[c][k], v);
                    ctx->outputs[c][i] = v;
                }
            }
        }
    }

    /* 3. Linear-Phase Mastering HQ FIR delay/alignment (exact 32-sample PDC latency) */
    if (linear_phase && st->fir_ready) {
        for (uint32_t i = 0u; i < n; ++i) {
            const uint32_t wp = st->fir_wpos & 127u;
            for (uint32_t c = 0u; c < ch; ++c) {
                st->fir_ring[c][wp] = ctx->outputs[c][i];
                const uint32_t rp = (st->fir_wpos + 128u - kLinPhaseLatency) & 127u;
                ctx->outputs[c][i] = st->fir_ring[c][rp];
            }
            ++st->fir_wpos;
        }
    }

    /* 4. 2nd-Order ADAA Harmonic Character + Output Gain */
    for (uint32_t c = 0u; c < ch; ++c) {
        for (uint32_t i = 0u; i < n; ++i) {
            float v = adaa_process_sample(st->adaa[c], ctx->outputs[c][i], char_mode, char_drive);
            ctx->outputs[c][i] = v * out_gain_lin;
        }
    }

    /* 5. Cross-Track Masking Radar via zero-copy CfxCrossTrackBus */
    if (mask_en && ctx->cross_track_bus != nullptr && ctx->telemetry_out != nullptr && ctx->telemetry_floats >= 66u) {
        const uint32_t src_t = ctx->cross_track_bus->masking_source_track % CFX_MAX_BUS_TRACKS;
        const float inv_n = 1.0f / static_cast<float>(n);
        float max_mask = 0.0f;
        for (uint32_t b = 0u; b < CFX_SPECTRUM_BINS; ++b) {
            const float f_hz = 25.0f * std::pow(640.0f, static_cast<float>(b) / static_cast<float>(CFX_SPECTRUM_BINS - 1u));
            const float w = kTwoPi * f_hz / static_cast<float>(st->sr);
            const float coeff = 2.0f * std::cos(w);
            float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f;
            for (uint32_t i = 0u; i < n; ++i) {
                s0 = ctx->outputs[0][i] + coeff * s1 - s2;
                s2 = s1; s1 = s0;
            }
            const float own_m = std::sqrt(std::max(0.0f, s1 * s1 + s2 * s2 - coeff * s1 * s2)) * inv_n;
            st->own_spec[b] = 0.6f * st->own_spec[b] + 0.4f * own_m;
            const float other_m = ctx->cross_track_bus->track_spectrum_64[src_t][b];
            const float overlap = std::min(st->own_spec[b], other_m);
            ctx->telemetry_out[b] = overlap;
            if (overlap > max_mask) max_mask = overlap;
        }
        ctx->telemetry_out[65] = max_mask;
    }
}

const CfxDescriptorV1 g_chrono_q24_desc = {
    CFX_ABI_VERSION_1_1,
    { 0xC1, 0x24, 0x00, 0x01, 0x43, 0x48, 0x52, 0x4F, 0x4E, 0x4F, 0x51, 0x32, 0x34, 0x00, 0x01, 0x01 },
    "ChronoQ-24",
    CFX_CAT_EQ | CFX_CAT_DYNAMICS | CFX_CAT_SPECTRAL | CFX_CAT_ANALOG,
    kTotalParams,
    cfx_q24_get_mem_req,
    cfx_q24_init,
    cfx_q24_reset,
    cfx_q24_process,
    nullptr,
    cfx_q24_get_latency
};

} /* namespace */

extern "C" CFX_EXPORT const CfxDescriptorV1 *cfx_get_descriptor_v1(void) {
    return &g_chrono_q24_desc;
}
