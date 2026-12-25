#include "dsp/chain_fx.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace daw::dsp {

namespace {
constexpr float kPi    = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr uint32_t kDelayMask = kFxDelayBufLen - 1u;

inline float sanitize_f(float x) noexcept {
    if (!std::isfinite(x) || std::fabs(x) < 1e-24f) return 0.0f;
    return std::clamp(x, -8.0f, 8.0f);
}

inline float one_pole_lp(float x, float &z, float a) noexcept {
    z = sanitize_f(z + a * (x - z));
    return z;
}

inline float soft_tanh(float x) noexcept {
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

inline float allpass_1(float x, float &z, float g) noexcept {
    const float y = -g * x + z;
    z = sanitize_f(x + g * y);
    return y;
}

inline float read_delay_lin(const std::array<float, kFxDelayBufLen> &buf, uint32_t wpos, float delay_smp) noexcept {
    const float d = std::clamp(delay_smp, 1.0f, static_cast<float>(kFxDelayBufLen - 2u));
    const uint32_t di = static_cast<uint32_t>(d);
    const float frac = d - static_cast<float>(di);
    const float a = buf[(wpos - di) & kDelayMask];
    const float b = buf[(wpos - di - 1u) & kDelayMask];
    return a + frac * (b - a);
}
} /* namespace */

const char *chain_fx_name(ChainFxType t) noexcept {
    static constexpr const char *kNames[static_cast<size_t>(ChainFxType::Count)] = {
        /* 1. Voice & Clean */
        "De-EsserSplit", "De-Hum50_60", "VoiceSpectralCleaner", "PlosiveTamer", "SpeechLevelRider", "FeedbackNotchFinder",
        /* 2. Dynamics */
        "DynamicEQ_4Band", "MultibandCompressor_4Band", "TransientDesigner", "AutoDuckerSidechain", "BroadcastBrickwallLimiter",
        /* 3. EQ & Tone */
        "TiltToneEQ", "GraphicEQ_10Band", "BrickwallBandpass", "SubharmonicEnhancer", "AirPresenceExciter",
        /* 4. Saturation */
        "TapeWarmthSaturation", "ConsoleTransformerDrive", "SoftTubeClipper", "BitcrusherLoFi",
        /* 5. Modulation & Stereo */
        "StereoChorus", "StudioFlanger", "AnalogPhaser_6Stage", "OpticalTremoloAutoPan", "MidSideStereoMatrix",
        /* 6. Space & Delays */
        "VocalLushPlateReverb", "ConcertHallReverb", "StudioRoomAmbience", "TapStereoPingPongDelay", "MultiTapRhythmicDelay"
    };
    const size_t idx = static_cast<size_t>(t);
    return idx < static_cast<size_t>(ChainFxType::Count) ? kNames[idx] : "UnknownFX";
}

const char *chain_fx_category(ChainFxType t) noexcept {
    const uint8_t v = static_cast<uint8_t>(t);
    if (v <= 5u)  return "Voice & Clean";
    if (v <= 10u) return "Dynamics";
    if (v <= 15u) return "EQ & Tone";
    if (v <= 19u) return "Saturation";
    if (v <= 24u) return "Modulation & Stereo";
    return "Space & Delays";
}

void FxInstance::prepare(uint32_t sample_rate) noexcept {
    sr = sample_rate > 0u ? sample_rate : 48000u;
    reset();
}

void FxInstance::reset() noexcept {
    env_l = env_r = env2_l = env2_r = 0.0f;
    lfo_ph = sub_ph = 0.0f;
    for (int i = 0; i < 6; ++i) s1_l[i] = s2_l[i] = s1_r[i] = s2_r[i] = 0.0f;
    dpos = 0u;
    dl_l.fill(0.0f);
    dl_r.fill(0.0f);
}

void FxInstance::process_stereo_rt(float *l, float *r, uint32_t frames) noexcept {
    if (!in_use || params.bypass || !l || !r || frames == 0u) return;
    const float wet = std::clamp(params.wet_mix, 0.0f, 1.0f);
    const float dry = 1.0f - wet;
    const float amt = std::clamp(params.amount, 0.0f, 1.0f);
    const float p1  = std::clamp(params.param1, 0.0f, 1.0f);
    const float p2  = std::clamp(params.param2, 0.0f, 1.0f);
    const float fs  = static_cast<float>(sr);

    for (uint32_t f = 0u; f < frames; ++f) {
        const float in_l = sanitize_f(l[f]);
        const float in_r = sanitize_f(r[f]);
        float wl = in_l, wr = in_r;

        switch (params.type) {
        /* ==================== 1. VOICE & CLEAN (6) ==================== */
        case ChainFxType::DeEsserSplit: {
            const float a = std::clamp(kTwoPi * (4500.0f + p1 * 5500.0f) / fs, 0.05f, 0.85f);
            const float lp_l = one_pole_lp(in_l, s1_l[0], a);
            const float lp_r = one_pole_lp(in_r, s1_r[0], a);
            const float hi_l = in_l - lp_l, hi_r = in_r - lp_r;
            env_l = sanitize_f(env_l * 0.992f + std::fabs(hi_l) * 0.008f);
            env_r = sanitize_f(env_r * 0.992f + std::fabs(hi_r) * 0.008f);
            const float thr = 0.05f + (1.0f - amt) * 0.25f;
            const float gl = env_l > thr ? (thr / (env_l + 1e-6f)) : 1.0f;
            const float gr = env_r > thr ? (thr / (env_r + 1e-6f)) : 1.0f;
            wl = lp_l + hi_l * gl;
            wr = lp_r + hi_r * gr;
            break;
        }
        case ChainFxType::DeHum50_60: {
            /* Comb notch at 50 Hz (p1 < 0.5) or 60 Hz (p1 >= 0.5) */
            const float hz = (p1 < 0.5f) ? 50.0f : 60.0f;
            const uint32_t d = std::clamp<uint32_t>(static_cast<uint32_t>(fs / hz + 0.5f), 8u, kFxDelayBufLen - 2u);
            dl_l[dpos] = in_l; dl_r[dpos] = in_r;
            const float prev_l = dl_l[(dpos - d) & kDelayMask];
            const float prev_r = dl_r[(dpos - d) & kDelayMask];
            const float k = 0.35f * amt;
            wl = in_l * (1.0f - k) - prev_l * k;
            wr = in_r * (1.0f - k) - prev_r * k;
            dpos = (dpos + 1u) & kDelayMask;
            break;
        }
        case ChainFxType::VoiceSpectralCleaner: {
            /* 3-band low-latency downward expander noise suppressor */
            const float lo_l = one_pole_lp(in_l, s1_l[0], 0.04f);
            const float lo_r = one_pole_lp(in_r, s1_r[0], 0.04f);
            const float mid_l = one_pole_lp(in_l - lo_l, s1_l[1], 0.32f);
            const float mid_r = one_pole_lp(in_r - lo_r, s1_r[1], 0.32f);
            const float hi_l = in_l - lo_l - mid_l;
            const float hi_r = in_r - lo_r - mid_r;
            env_l = sanitize_f(env_l * 0.995f + std::fabs(in_l) * 0.005f);
            env_r = sanitize_f(env_r * 0.995f + std::fabs(in_r) * 0.005f);
            const float floor_thr = 0.002f + amt * 0.03f;
            const float gl = std::clamp(env_l / (floor_thr + 1e-6f), 0.12f, 1.0f);
            const float gr = std::clamp(env_r / (floor_thr + 1e-6f), 0.12f, 1.0f);
            wl = lo_l * gl + mid_l * std::sqrt(gl) + hi_l * gl;
            wr = lo_r * gr + mid_r * std::sqrt(gr) + hi_r * gr;
            break;
        }
        case ChainFxType::PlosiveTamer: {
            const float sub_l = one_pole_lp(in_l, s1_l[0], 0.018f);
            const float sub_r = one_pole_lp(in_r, s1_r[0], 0.018f);
            env_l = sanitize_f(env_l * 0.985f + std::fabs(sub_l) * 0.015f);
            env_r = sanitize_f(env_r * 0.985f + std::fabs(sub_r) * 0.015f);
            const float att_l = env_l > 0.08f ? std::clamp(0.08f / env_l, 0.15f, 1.0f) : 1.0f;
            const float att_r = env_r > 0.08f ? std::clamp(0.08f / env_r, 0.15f, 1.0f) : 1.0f;
            wl = (in_l - sub_l) + sub_l * (1.0f - amt * (1.0f - att_l));
            wr = (in_r - sub_r) + sub_r * (1.0f - amt * (1.0f - att_r));
            break;
        }
        case ChainFxType::SpeechLevelRider: {
            env_l = sanitize_f(env_l * 0.9992f + (in_l * in_l) * 0.0008f);
            env_r = sanitize_f(env_r * 0.9992f + (in_r * in_r) * 0.0008f);
            const float rms = std::sqrt(0.5f * (env_l + env_r) + 1e-10f);
            const float target = 0.125f; /* -18 dBFS */
            const float g = (rms > 0.003f) ? std::clamp(target / rms, 0.25f, 1.0f + 3.0f * amt) : 1.0f;
            wl = in_l * g; wr = in_r * g;
            break;
        }
        case ChainFxType::FeedbackNotchFinder: {
            const float a = std::clamp(kTwoPi * (300.0f + p1 * 5000.0f) / fs, 0.02f, 0.7f);
            const float bp_l = one_pole_lp(in_l, s1_l[0], a) - one_pole_lp(in_l, s1_l[1], a * 0.65f);
            const float bp_r = one_pole_lp(in_r, s1_r[0], a) - one_pole_lp(in_r, s1_r[1], a * 0.65f);
            wl = in_l - bp_l * (0.85f * amt);
            wr = in_r - bp_r * (0.85f * amt);
            break;
        }

        /* ==================== 2. DYNAMICS (5) ==================== */
        case ChainFxType::DynamicEQ_4Band:
        case ChainFxType::MultibandCompressor_4Band: {
            const float b1_l = one_pole_lp(in_l, s1_l[0], 0.025f);
            const float b2_l = one_pole_lp(in_l - b1_l, s1_l[1], 0.12f);
            const float b3_l = one_pole_lp(in_l - b1_l - b2_l, s1_l[2], 0.45f);
            const float b4_l = in_l - b1_l - b2_l - b3_l;
            const float b1_r = one_pole_lp(in_r, s1_r[0], 0.025f);
            const float b2_r = one_pole_lp(in_r - b1_r, s1_r[1], 0.12f);
            const float b3_r = one_pole_lp(in_r - b1_r - b2_r, s1_r[2], 0.45f);
            const float b4_r = in_r - b1_r - b2_r - b3_r;
            env_l = sanitize_f(env_l * 0.995f + std::fabs(b2_l + b3_l) * 0.005f);
            env_r = sanitize_f(env_r * 0.995f + std::fabs(b2_r + b3_r) * 0.005f);
            const float gl = 1.0f / (1.0f + env_l * 4.0f * amt);
            const float gr = 1.0f / (1.0f + env_r * 4.0f * amt);
            wl = b1_l + (b2_l + b3_l) * gl + b4_l * (0.5f + 0.5f * gl);
            wr = b1_r + (b2_r + b3_r) * gr + b4_r * (0.5f + 0.5f * gr);
            break;
        }
        case ChainFxType::TransientDesigner: {
            env_l  = sanitize_f(env_l  * 0.97f  + std::fabs(in_l) * 0.03f);
            env2_l = sanitize_f(env2_l * 0.997f + std::fabs(in_l) * 0.003f);
            env_r  = sanitize_f(env_r  * 0.97f  + std::fabs(in_r) * 0.03f);
            env2_r = sanitize_f(env2_r * 0.997f + std::fabs(in_r) * 0.003f);
            const float gl = std::clamp(1.0f + (env_l - env2_l) * 4.0f * (amt - 0.5f), 0.25f, 3.0f);
            const float gr = std::clamp(1.0f + (env_r - env2_r) * 4.0f * (amt - 0.5f), 0.25f, 3.0f);
            wl = in_l * gl; wr = in_r * gr;
            break;
        }
        case ChainFxType::AutoDuckerSidechain: {
            const float key = std::max(std::fabs(in_l), std::fabs(in_r));
            env_l = sanitize_f(env_l * 0.996f + key * 0.004f);
            const float duck = env_l > 0.1f ? (1.0f - 0.7f * amt) : 1.0f;
            wl = in_l * duck; wr = in_r * duck;
            break;
        }
        case ChainFxType::BroadcastBrickwallLimiter: {
            const float ceil_lin = 0.5f + 0.45f * (1.0f - amt * 0.5f);
            const float pk = std::max(std::fabs(in_l), std::fabs(in_r));
            env_l = std::max(pk, sanitize_f(env_l * 0.9985f));
            const float g = (env_l > ceil_lin) ? (ceil_lin / (env_l + 1e-6f)) : 1.0f;
            wl = std::clamp(in_l * g, -ceil_lin, ceil_lin);
            wr = std::clamp(in_r * g, -ceil_lin, ceil_lin);
            break;
        }

        /* ==================== 3. EQ & TONE (5) ==================== */
        case ChainFxType::TiltToneEQ: {
            const float lo_l = one_pole_lp(in_l, s1_l[0], 0.12f);
            const float lo_r = one_pole_lp(in_r, s1_r[0], 0.12f);
            const float tilt = (amt - 0.5f) * 1.5f;
            wl = lo_l * (1.0f - tilt) + (in_l - lo_l) * (1.0f + tilt);
            wr = lo_r * (1.0f - tilt) + (in_r - lo_r) * (1.0f + tilt);
            break;
        }
        case ChainFxType::GraphicEQ_10Band: {
            const float lp1 = one_pole_lp(in_l, s1_l[0], 0.06f);
            const float lp2 = one_pole_lp(in_l, s1_l[1], 0.25f);
            const float rp1 = one_pole_lp(in_r, s1_r[0], 0.06f);
            const float rp2 = one_pole_lp(in_r, s1_r[1], 0.25f);
            const float boost = (amt - 0.5f) * 0.8f;
            wl = in_l + (lp2 - lp1) * boost;
            wr = in_r + (rp2 - rp1) * boost;
            break;
        }
        case ChainFxType::BrickwallBandpass: {
            const float hp_l = in_l - one_pole_lp(in_l, s1_l[0], 0.02f + p1 * 0.08f);
            const float hp_r = in_r - one_pole_lp(in_r, s1_r[0], 0.02f + p1 * 0.08f);
            wl = one_pole_lp(hp_l, s1_l[1], 0.15f + p2 * 0.65f);
            wr = one_pole_lp(hp_r, s1_r[1], 0.15f + p2 * 0.65f);
            break;
        }
        case ChainFxType::SubharmonicEnhancer: {
            const float sub_l = one_pole_lp(in_l, s1_l[0], 0.02f);
            const float sub_r = one_pole_lp(in_r, s1_r[0], 0.02f);
            sub_ph += kTwoPi * 55.0f / fs;
            if (sub_ph > kTwoPi) sub_ph -= kTwoPi;
            const float osc = std::sin(sub_ph);
            env_l = sanitize_f(env_l * 0.995f + 0.5f * (std::fabs(sub_l) + std::fabs(sub_r)) * 0.005f);
            wl = in_l + osc * env_l * amt * 0.6f;
            wr = in_r + osc * env_l * amt * 0.6f;
            break;
        }
        case ChainFxType::AirPresenceExciter: {
            const float hi_l = in_l - one_pole_lp(in_l, s1_l[0], 0.45f);
            const float hi_r = in_r - one_pole_lp(in_r, s1_r[0], 0.45f);
            wl = in_l + soft_tanh(hi_l * (1.0f + 4.0f * amt)) * 0.35f * amt;
            wr = in_r + soft_tanh(hi_r * (1.0f + 4.0f * amt)) * 0.35f * amt;
            break;
        }

        /* ==================== 4. SATURATION & CHARACTER (4) ==================== */
        case ChainFxType::TapeWarmthSaturation: {
            const float drv = 1.0f + amt * 3.5f;
            wl = one_pole_lp(soft_tanh(in_l * drv) / drv * 1.15f, s1_l[0], 0.65f);
            wr = one_pole_lp(soft_tanh(in_r * drv) / drv * 1.15f, s1_r[0], 0.65f);
            break;
        }
        case ChainFxType::ConsoleTransformerDrive: {
            const float drv = 1.0f + amt * 2.5f;
            wl = soft_tanh(in_l * drv + 0.05f * in_l * in_l * amt) / drv;
            wr = soft_tanh(in_r * drv + 0.05f * in_r * in_r * amt) / drv;
            break;
        }
        case ChainFxType::SoftTubeClipper: {
            const float drv = 1.0f + amt * 5.0f;
            wl = std::atan(in_l * drv) * (2.0f / kPi);
            wr = std::atan(in_r * drv) * (2.0f / kPi);
            break;
        }
        case ChainFxType::BitcrusherLoFi: {
            const float steps = 4.0f + (1.0f - amt) * 252.0f;
            wl = std::round(in_l * steps) / steps;
            wr = std::round(in_r * steps) / steps;
            break;
        }

        /* ==================== 5. MODULATION & STEREO (5) ==================== */
        case ChainFxType::StereoChorus:
        case ChainFxType::StudioFlanger: {
            const float rate = (params.type == ChainFxType::StereoChorus) ? (0.4f + p1 * 3.0f) : (0.15f + p1 * 1.5f);
            lfo_ph += kTwoPi * rate / fs;
            if (lfo_ph > kTwoPi) lfo_ph -= kTwoPi;
            const float base_d = (params.type == ChainFxType::StereoChorus) ? (fs * 0.014f) : (fs * 0.0025f);
            const float depth  = (params.type == ChainFxType::StereoChorus) ? (fs * 0.004f * amt) : (fs * 0.0018f * amt);
            dl_l[dpos] = in_l; dl_r[dpos] = in_r;
            const float dl_out = read_delay_lin(dl_l, dpos, base_d + depth * std::sin(lfo_ph));
            const float dr_out = read_delay_lin(dl_r, dpos, base_d + depth * std::cos(lfo_ph));
            dpos = (dpos + 1u) & kDelayMask;
            wl = 0.65f * in_l + 0.35f * dl_out;
            wr = 0.65f * in_r + 0.35f * dr_out;
            break;
        }
        case ChainFxType::AnalogPhaser_6Stage: {
            lfo_ph += kTwoPi * (0.2f + p1 * 2.5f) / fs;
            if (lfo_ph > kTwoPi) lfo_ph -= kTwoPi;
            const float g = 0.35f + 0.35f * std::sin(lfo_ph);
            float xl = in_l, xr = in_r;
            for (int st = 0; st < 6; ++st) {
                xl = allpass_1(xl, s1_l[st], g);
                xr = allpass_1(xr, s1_r[st], g);
            }
            wl = in_l * (1.0f - 0.5f * amt) + xl * (0.5f * amt);
            wr = in_r * (1.0f - 0.5f * amt) + xr * (0.5f * amt);
            break;
        }
        case ChainFxType::OpticalTremoloAutoPan: {
            lfo_ph += kTwoPi * (1.0f + p1 * 8.0f) / fs;
            if (lfo_ph > kTwoPi) lfo_ph -= kTwoPi;
            const float ml = 1.0f - amt * 0.5f * (1.0f + std::sin(lfo_ph));
            const float mr = 1.0f - amt * 0.5f * (1.0f - std::sin(lfo_ph));
            wl = in_l * ml; wr = in_r * mr;
            break;
        }
        case ChainFxType::MidSideStereoMatrix: {
            const float mid  = 0.5f * (in_l + in_r);
            const float side = 0.5f * (in_l - in_r);
            const float side_lo = one_pole_lp(side, s1_l[0], 0.025f); /* Mono-Bass below ~180 Hz */
            const float side_hi = (side - side_lo) * (0.5f + 1.5f * amt);
            wl = mid + side_hi;
            wr = mid - side_hi;
            break;
        }

        /* ==================== 6. SPACE & DELAYS (5) ==================== */
        case ChainFxType::VocalLushPlateReverb:
        case ChainFxType::ConcertHallReverb:
        case ChainFxType::StudioRoomAmbience: {
            const uint32_t tap1 = (params.type == ChainFxType::StudioRoomAmbience) ? 547u :
                                  (params.type == ChainFxType::VocalLushPlateReverb ? 1187u : 1933u);
            const uint32_t tap2 = (params.type == ChainFxType::StudioRoomAmbience) ? 733u :
                                  (params.type == ChainFxType::VocalLushPlateReverb ? 1601u : 2579u);
            const float fb = std::clamp(0.30f + 0.50f * amt, 0.1f, 0.82f);
            const float r1 = dl_l[(dpos - tap1) & kDelayMask];
            const float r2 = dl_r[(dpos - tap2) & kDelayMask];
            const float damp_l = one_pole_lp(r1, s1_l[0], 0.45f);
            const float damp_r = one_pole_lp(r2, s1_r[0], 0.45f);
            dl_l[dpos] = sanitize_f(in_l + damp_r * fb);
            dl_r[dpos] = sanitize_f(in_r + damp_l * fb);
            dpos = (dpos + 1u) & kDelayMask;
            wl = damp_l; wr = damp_r;
            break;
        }
        case ChainFxType::TapStereoPingPongDelay:
        case ChainFxType::MultiTapRhythmicDelay: {
            const uint32_t d1 = std::clamp<uint32_t>(static_cast<uint32_t>((0.02f + p1 * 0.055f) * fs), 64u, kFxDelayBufLen - 4u);
            const uint32_t d2 = (params.type == ChainFxType::MultiTapRhythmicDelay) ? ((d1 * 3u) / 4u) : d1;
            const float fb = std::clamp(0.25f + 0.45f * p2, 0.0f, 0.75f);
            const float rl = dl_l[(dpos - d1) & kDelayMask];
            const float rr = dl_r[(dpos - d2) & kDelayMask];
            dl_l[dpos] = sanitize_f(in_l + rr * fb);
            dl_r[dpos] = sanitize_f(in_r + rl * fb);
            dpos = (dpos + 1u) & kDelayMask;
            wl = rl; wr = rr;
            break;
        }
        default: break;
        }

        l[f] = sanitize_f(in_l * dry + wl * wet);
        r[f] = sanitize_f(in_r * dry + wr * wet);
    }
}

/* ============================ FixedFxArena ============================ */

FixedFxArena::FixedFxArena() : pool_(kFxArenaCapacity) {
    prepare(48000u);
}

void FixedFxArena::prepare(uint32_t sample_rate) noexcept {
    sr_ = sample_rate > 0u ? sample_rate : 48000u;
    for (auto &inst : pool_) {
        inst.prepare(sr_);
    }
}

int32_t FixedFxArena::allocate(ChainFxType type) noexcept {
    for (uint32_t i = 0u; i < kFxArenaCapacity; ++i) {
        if (!pool_[i].in_use) {
            pool_[i].in_use = true;
            pool_[i].params = FxParams{};
            pool_[i].params.type = type;
            pool_[i].prepare(sr_);
            used_.fetch_add(1u, std::memory_order_relaxed);
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

void FixedFxArena::release(int32_t slot) noexcept {
    if (slot < 0 || static_cast<uint32_t>(slot) >= kFxArenaCapacity) return;
    auto &inst = pool_[static_cast<uint32_t>(slot)];
    if (inst.in_use) {
        inst.in_use = false;
        inst.reset();
        used_.fetch_sub(1u, std::memory_order_relaxed);
    }
}

FxInstance *FixedFxArena::get(int32_t slot) noexcept {
    if (slot < 0 || static_cast<uint32_t>(slot) >= kFxArenaCapacity) return nullptr;
    return &pool_[static_cast<uint32_t>(slot)];
}

/* ============================ ChainFxRack ============================ */

void ChainFxRack::clear(FixedFxArena &arena) noexcept {
    const uint32_t n = count_.exchange(0u, std::memory_order_acq_rel);
    for (uint32_t i = 0u; i < std::min<uint32_t>(n, kMaxChainFxPerChan); ++i) {
        const int32_t s = slots_[i].exchange(-1, std::memory_order_acq_rel);
        if (s >= 0) arena.release(s);
        slot_bypass_[i].store(false, std::memory_order_relaxed);
    }
}

int32_t ChainFxRack::add_effect(FixedFxArena &arena, ChainFxType type, float wet_mix, float amount) noexcept {
    const uint32_t n = count_.load(std::memory_order_acquire);
    if (n >= kMaxChainFxPerChan) return -1;
    const int32_t s = arena.allocate(type);
    if (s < 0) return -1;
    if (auto *inst = arena.get(s)) {
        inst->params.wet_mix = wet_mix;
        inst->params.amount = amount;
    }
    slots_[n].store(s, std::memory_order_release);
    slot_bypass_[n].store(false, std::memory_order_release);
    count_.store(n + 1u, std::memory_order_release);
    return static_cast<int32_t>(n);
}

bool ChainFxRack::remove_effect(FixedFxArena &arena, uint32_t idx) noexcept {
    const uint32_t n = count_.load(std::memory_order_acquire);
    if (idx >= n) return false;
    const int32_t rem = slots_[idx].load(std::memory_order_acquire);
    for (uint32_t i = idx; i + 1u < n; ++i) {
        slots_[i].store(slots_[i + 1u].load(std::memory_order_acquire), std::memory_order_release);
        slot_bypass_[i].store(slot_bypass_[i + 1u].load(std::memory_order_acquire), std::memory_order_release);
    }
    slots_[n - 1u].store(-1, std::memory_order_release);
    count_.store(n - 1u, std::memory_order_release);
    if (rem >= 0) arena.release(rem);
    return true;
}

void ChainFxRack::set_bypass(uint32_t idx, bool bypass) noexcept {
    if (idx < kMaxChainFxPerChan) slot_bypass_[idx].store(bypass, std::memory_order_relaxed);
}

void ChainFxRack::process_stereo_rt(FixedFxArena &arena, float *l, float *r, uint32_t frames) noexcept {
    if (master_bypass_.load(std::memory_order_relaxed) || !l || !r || frames == 0u) return;
    const uint32_t n = std::min<uint32_t>(count_.load(std::memory_order_acquire), kMaxChainFxPerChan);
    if (n == 0u) return;

    const float mw = std::clamp(master_wet_.load(std::memory_order_relaxed), 0.0f, 1.0f);
    if (mw >= 0.999f) {
        for (uint32_t i = 0u; i < n; ++i) {
            if (slot_bypass_[i].load(std::memory_order_relaxed)) continue;
            if (auto *inst = arena.get(slots_[i].load(std::memory_order_acquire))) {
                inst->process_stereo_rt(l, r, frames);
            }
        }
        return;
    }

    /* Parallel Wet/Dry master mix in stack chunks (0 heap allocations!) */
    constexpr uint32_t kChunk = 256u;
    float dry_l[kChunk], dry_r[kChunk];
    uint32_t done = 0u;
    while (done < frames) {
        const uint32_t c = std::min<uint32_t>(kChunk, frames - done);
        std::memcpy(dry_l, l + done, c * sizeof(float));
        std::memcpy(dry_r, r + done, c * sizeof(float));
        for (uint32_t i = 0u; i < n; ++i) {
            if (slot_bypass_[i].load(std::memory_order_relaxed)) continue;
            if (auto *inst = arena.get(slots_[i].load(std::memory_order_acquire))) {
                inst->process_stereo_rt(l + done, r + done, c);
            }
        }
        const float md = 1.0f - mw;
        for (uint32_t f = 0u; f < c; ++f) {
            l[done + f] = dry_l[f] * md + l[done + f] * mw;
            r[done + f] = dry_r[f] * md + r[done + f] * mw;
        }
        done += c;
    }
}

} /* namespace daw::dsp */
