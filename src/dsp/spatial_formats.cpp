#include "dsp/spatial_formats.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace daw::dsp {

namespace {
constexpr float kInvSqrt2 = 0.7071067811865475244f;
constexpr float kPi       = 3.14159265358979323846f;
constexpr float kDeg2Rad  = kPi / 180.0f;

inline float flush_dn(float x) noexcept {
    return (std::fabs(x) < 1e-24f) ? 0.0f : x;
}
} /* namespace */

const char *bus_format_name(BusFormat f) noexcept {
    switch (f) {
    case BusFormat::Mono:         return "1.0 Mono";
    case BusFormat::Stereo:       return "2.0 Stereo";
    case BusFormat::LCR:          return "3.0 LCR";
    case BusFormat::Surround51:   return "5.1 Surround";
    case BusFormat::Immersive714: return "7.1.4 Immersive";
    case BusFormat::AmbiX_FOA:    return "AmbiX FOA (4ch)";
    default:                      return "2.0 Stereo";
    }
}

float loudness_target_lufs(LoudnessTargetPreset p) noexcept {
    switch (p) {
    case LoudnessTargetPreset::EbuR128_Neg23: return -23.0f;
    case LoudnessTargetPreset::Spatial_Neg20: return -20.0f;
    case LoudnessTargetPreset::Podcast_Neg16: return -16.0f;
    case LoudnessTargetPreset::Stream_Neg14:  return -14.0f;
    default:                                  return -23.0f;
    }
}

void convert_bus_format_rt(BusFormat src_fmt, const float *const *src,
                           BusFormat dst_fmt, float *const *dst,
                           uint32_t frames) noexcept {
    if (!src || !dst || frames == 0u) return;
    const uint32_t sc = bus_format_channels(src_fmt);
    const uint32_t dc = bus_format_channels(dst_fmt);

    if (src_fmt == dst_fmt) {
        for (uint32_t c = 0u; c < dc; ++c) {
            if (dst[c] && src[c]) std::memcpy(dst[c], src[c], frames * sizeof(float));
        }
        return;
    }

    for (uint32_t c = 0u; c < dc; ++c) {
        if (dst[c]) std::memset(dst[c], 0, frames * sizeof(float));
    }

    /* Fast path: intermediate Stereo L/R or direct ITU-R BS.775 + AmbiX SN3D matrices */
    for (uint32_t f = 0u; f < frames; ++f) {
        /* 1. Fold source into canonical Stereo (L, R) + optional Center/Surround/Height energy */
        float l = 0.0f, r = 0.0f, c_sig = 0.0f, lfe = 0.0f, ls = 0.0f, rs = 0.0f;
        float w = 0.0f, y = 0.0f, z = 0.0f, x = 0.0f;

        if (src_fmt == BusFormat::Mono) {
            const float m = src[0] ? src[0][f] : 0.0f;
            l = m * kInvSqrt2;
            r = m * kInvSqrt2;
            c_sig = m;
            w = m; x = m;
        } else if (src_fmt == BusFormat::Stereo) {
            l = src[0] ? src[0][f] : 0.0f;
            r = (sc > 1u && src[1]) ? src[1][f] : l;
            c_sig = (l + r) * 0.5f;
            w = (l + r) * kInvSqrt2;
            y = (l - r) * kInvSqrt2;
            x = (l + r) * 0.5f;
        } else if (src_fmt == BusFormat::LCR) {
            l     = src[0] ? src[0][f] : 0.0f;
            r     = src[1] ? src[1][f] : 0.0f;
            c_sig = src[2] ? src[2][f] : 0.0f;
            l += c_sig * kInvSqrt2;
            r += c_sig * kInvSqrt2;
            w = (l + r) * kInvSqrt2;
            y = (l - r) * kInvSqrt2;
            x = c_sig;
        } else if (src_fmt == BusFormat::Surround51) {
            const float sL  = src[0] ? src[0][f] : 0.0f;
            const float sR  = src[1] ? src[1][f] : 0.0f;
            const float sC  = src[2] ? src[2][f] : 0.0f;
            lfe             = src[3] ? src[3][f] : 0.0f;
            ls              = src[4] ? src[4][f] : 0.0f;
            rs              = src[5] ? src[5][f] : 0.0f;
            c_sig = sC;
            /* ITU-R BS.775 energy-preserving 5.1 -> 2.0 fold */
            l = sL + sC * kInvSqrt2 + ls * kInvSqrt2;
            r = sR + sC * kInvSqrt2 + rs * kInvSqrt2;
            w = (sL + sR + sC + ls + rs) * 0.4472136f;
            y = (sL - sR + ls - rs) * 0.5f;
            x = (sL + sR + sC - ls - rs) * 0.4472136f;
        } else if (src_fmt == BusFormat::Immersive714) {
            const float sL   = src[0]  ? src[0][f]  : 0.0f;
            const float sR   = src[1]  ? src[1][f]  : 0.0f;
            const float sC   = src[2]  ? src[2][f]  : 0.0f;
            lfe              = src[3]  ? src[3][f]  : 0.0f;
            const float sLs  = src[4]  ? src[4][f]  : 0.0f;
            const float sRs  = src[5]  ? src[5][f]  : 0.0f;
            const float sLrs = src[6]  ? src[6][f]  : 0.0f;
            const float sRrs = src[7]  ? src[7][f]  : 0.0f;
            const float sLtf = src[8]  ? src[8][f]  : 0.0f;
            const float sRtf = src[9]  ? src[9][f]  : 0.0f;
            const float sLtr = src[10] ? src[10][f] : 0.0f;
            const float sRtr = src[11] ? src[11][f] : 0.0f;
            c_sig = sC;
            ls = (sLs + sLrs * kInvSqrt2 + sLtr * 0.5f);
            rs = (sRs + sRrs * kInvSqrt2 + sRtr * 0.5f);
            l  = sL + sC * kInvSqrt2 + (sLs + sLrs + sLtf + sLtr) * 0.5f;
            r  = sR + sC * kInvSqrt2 + (sRs + sRrs + sRtf + sRtr) * 0.5f;
            w  = (l + r) * kInvSqrt2;
            y  = (l - r) * kInvSqrt2;
            z  = (sLtf + sRtf + sLtr + sRtr) * 0.5f;
            x  = (sL + sR + sC + sLtf + sRtf - sLrs - sRrs - sLtr - sRtr) * 0.35f;
        } else if (src_fmt == BusFormat::AmbiX_FOA) {
            w = src[0] ? src[0][f] : 0.0f;
            y = src[1] ? src[1][f] : 0.0f;
            z = src[2] ? src[2][f] : 0.0f;
            x = src[3] ? src[3][f] : 0.0f;
            /* Virtual cardioid stereo pair at +/-45 deg */
            l = (w + 0.5f * x + 0.5f * y) * kInvSqrt2;
            r = (w + 0.5f * x - 0.5f * y) * kInvSqrt2;
            c_sig = (w + x) * 0.5f;
            ls = (w - 0.5f * x + 0.5f * y) * kInvSqrt2;
            rs = (w - 0.5f * x - 0.5f * y) * kInvSqrt2;
        }

        /* 2. Project into destination format */
        if (dst_fmt == BusFormat::Mono) {
            if (dst[0]) dst[0][f] = (l + r) * kInvSqrt2;
        } else if (dst_fmt == BusFormat::Stereo) {
            if (dst[0]) dst[0][f] = l;
            if (dst[1]) dst[1][f] = r;
        } else if (dst_fmt == BusFormat::LCR) {
            if (dst[0]) dst[0][f] = l * kInvSqrt2;
            if (dst[1]) dst[1][f] = r * kInvSqrt2;
            if (dst[2]) dst[2][f] = c_sig;
        } else if (dst_fmt == BusFormat::Surround51) {
            if (src_fmt == BusFormat::Mono) {
                if (dst[2]) dst[2][f] = c_sig; /* Center channel for mono dialogue */
            } else {
                if (dst[0]) dst[0][f] = l;
                if (dst[1]) dst[1][f] = r;
                if (dst[2]) dst[2][f] = (src_fmt == BusFormat::Stereo) ? 0.0f : c_sig;
                if (dst[3]) dst[3][f] = lfe;
                if (dst[4]) dst[4][f] = ls;
                if (dst[5]) dst[5][f] = rs;
            }
        } else if (dst_fmt == BusFormat::Immersive714) {
            if (src_fmt == BusFormat::Surround51) {
                for (uint32_t c = 0u; c < 6u; ++c) if (dst[c] && src[c]) dst[c][f] = src[c][f];
            } else if (src_fmt == BusFormat::Mono) {
                if (dst[2]) dst[2][f] = c_sig;
            } else {
                if (dst[0]) dst[0][f] = l;
                if (dst[1]) dst[1][f] = r;
                if (dst[2]) dst[2][f] = (src_fmt == BusFormat::Stereo) ? 0.0f : c_sig;
                if (dst[3]) dst[3][f] = lfe;
                if (dst[4]) dst[4][f] = ls;
                if (dst[5]) dst[5][f] = rs;
                if (dst[8]) dst[8][f] = std::max(0.0f, z) * kInvSqrt2;
                if (dst[9]) dst[9][f] = std::max(0.0f, z) * kInvSqrt2;
            }
        } else if (dst_fmt == BusFormat::AmbiX_FOA) {
            if (dst[0]) dst[0][f] = w;
            if (dst[1]) dst[1][f] = y;
            if (dst[2]) dst[2][f] = z;
            if (dst[3]) dst[3][f] = x;
        }
    }
}

void pan_mono_to_format_rt(const float *mono_in, const Panner3DParams &p,
                           BusFormat dst_fmt, float *const *dst,
                           uint32_t frames) noexcept {
    if (!mono_in || !dst || frames == 0u) return;
    const float az = p.azimuth_deg * kDeg2Rad;
    const float el = p.elevation_deg * kDeg2Rad;
    const float cos_el = std::cos(el);
    const float sin_el = std::sin(el);

    if (dst_fmt == BusFormat::Mono) {
        if (dst[0]) std::memcpy(dst[0], mono_in, frames * sizeof(float));
        return;
    }

    if (dst_fmt == BusFormat::AmbiX_FOA) {
        /* Exact ACN / SN3D 1st-Order Ambisonics encoding:
         *   W = 1.0, Y = -sin(az)*cos(el) (left = +Y), Z = sin(el), X = cos(az)*cos(el) */
        const float gW = 1.0f;
        const float gY = -std::sin(az) * cos_el;
        const float gZ =  sin_el;
        const float gX =  std::cos(az) * cos_el;
        for (uint32_t f = 0u; f < frames; ++f) {
            const float s = mono_in[f];
            if (dst[0]) dst[0][f] = s * gW;
            if (dst[1]) dst[1][f] = s * gY;
            if (dst[2]) dst[2][f] = s * gZ;
            if (dst[3]) dst[3][f] = s * gX;
        }
        return;
    }

    /* Constant-power panning for Stereo / LCR / 5.1 / 7.1.4 */
    const float pan_norm = std::clamp(p.azimuth_deg / 90.0f, -1.0f, 1.0f);
    const float ang = (pan_norm + 1.0f) * 0.25f * kPi;
    const float gL = std::cos(ang);
    const float gR = std::sin(ang);

    if (dst_fmt == BusFormat::Stereo) {
        for (uint32_t f = 0u; f < frames; ++f) {
            if (dst[0]) dst[0][f] = mono_in[f] * gL;
            if (dst[1]) dst[1][f] = mono_in[f] * gR;
        }
        return;
    }

    const uint32_t dc = bus_format_channels(dst_fmt);
    for (uint32_t c = 0u; c < dc; ++c) if (dst[c]) std::memset(dst[c], 0, frames * sizeof(float));

    const float front = std::clamp(0.5f * (1.0f + std::cos(az)), 0.0f, 1.0f);
    const float rear  = 1.0f - front;
    const float height = std::clamp(sin_el, 0.0f, 1.0f);
    const float bed    = std::sqrt(std::max(0.0f, 1.0f - height * height));

    for (uint32_t f = 0u; f < frames; ++f) {
        const float s = mono_in[f];
        if (dst_fmt == BusFormat::LCR) {
            const float c_w = (1.0f - std::fabs(pan_norm)) * (1.0f - p.divergence);
            if (dst[0]) dst[0][f] = s * gL * (1.0f - 0.5f * c_w);
            if (dst[1]) dst[1][f] = s * gR * (1.0f - 0.5f * c_w);
            if (dst[2]) dst[2][f] = s * c_w;
        } else if (dst_fmt == BusFormat::Surround51) {
            if (dst[0]) dst[0][f] = s * gL * std::sqrt(front);
            if (dst[1]) dst[1][f] = s * gR * std::sqrt(front);
            if (dst[2]) dst[2][f] = s * (1.0f - std::fabs(pan_norm)) * 0.5f * std::sqrt(front);
            if (dst[3]) dst[3][f] = s * p.lfe_send;
            if (dst[4]) dst[4][f] = s * gL * std::sqrt(rear);
            if (dst[5]) dst[5][f] = s * gR * std::sqrt(rear);
        } else if (dst_fmt == BusFormat::Immersive714) {
            if (dst[0]) dst[0][f]  = s * gL * std::sqrt(front) * bed;
            if (dst[1]) dst[1][f]  = s * gR * std::sqrt(front) * bed;
            if (dst[3]) dst[3][f]  = s * p.lfe_send;
            if (dst[4]) dst[4][f]  = s * gL * std::sqrt(rear) * bed;
            if (dst[5]) dst[5][f]  = s * gR * std::sqrt(rear) * bed;
            if (dst[8]) dst[8][f]  = s * gL * std::sqrt(front) * height;
            if (dst[9]) dst[9][f]  = s * gR * std::sqrt(front) * height;
            if (dst[10]) dst[10][f] = s * gL * std::sqrt(rear) * height;
            if (dst[11]) dst[11][f] = s * gR * std::sqrt(rear) * height;
        }
    }
}

void BinauralRenderer::prepare(uint32_t sample_rate) noexcept {
    sr_ = sample_rate > 0u ? sample_rate : 48000u;
    itd_samples_ = std::clamp<uint32_t>(static_cast<uint32_t>(sr_ * 0.00025f), 4u, 48u);
    shelf_coeff_ = std::exp(-2.0f * kPi * 2200.0f / static_cast<float>(sr_));
    reset();
}

void BinauralRenderer::reset() noexcept {
    dl_l_.fill(0.0f);
    dl_r_.fill(0.0f);
    wpos_ = 0u;
    lp_l_ = lp_r_ = 0.0f;
}

void BinauralRenderer::render_ambix_rt(const float *const *ambix4, float *out_l, float *out_r, uint32_t frames) noexcept {
    if (!ambix4 || !out_l || !out_r || frames == 0u) return;
    constexpr uint32_t kMask = kDelayLen - 1u;
    for (uint32_t f = 0u; f < frames; ++f) {
        const float w = ambix4[0] ? ambix4[0][f] : 0.0f;
        const float y = ambix4[1] ? ambix4[1][f] : 0.0f;
        const float z = ambix4[2] ? ambix4[2][f] : 0.0f;
        const float x = ambix4[3] ? ambix4[3][f] : 0.0f;

        /* Virtual binaural ear decode (Left = +Y, Right = -Y) + elevation pinna tint */
        const float ear_l = 0.7071f * w + 0.35f * x + 0.55f * y + 0.12f * z;
        const float ear_r = 0.7071f * w + 0.35f * x - 0.55f * y + 0.12f * z;

        /* Contralateral head-shadow lowpass + ITD delay line */
        dl_l_[wpos_] = ear_l;
        dl_r_[wpos_] = ear_r;
        const uint32_t rpos = (wpos_ - itd_samples_) & kMask;
        wpos_ = (wpos_ + 1u) & kMask;

        lp_l_ = flush_dn(shelf_coeff_ * lp_l_ + (1.0f - shelf_coeff_) * dl_r_[rpos]);
        lp_r_ = flush_dn(shelf_coeff_ * lp_r_ + (1.0f - shelf_coeff_) * dl_l_[rpos]);

        out_l[f] = 0.85f * ear_l + 0.15f * lp_l_;
        out_r[f] = 0.85f * ear_r + 0.15f * lp_r_;
    }
}

void BinauralRenderer::render_format_rt(BusFormat src_fmt, const float *const *src,
                                        float *out_l, float *out_r, uint32_t frames) noexcept {
    if (!src || !out_l || !out_r || frames == 0u) return;
    if (src_fmt == BusFormat::AmbiX_FOA) {
        render_ambix_rt(src, out_l, out_r, frames);
        return;
    }
    /* Chunked stack conversion (0 heap allocations) -> AmbiX FOA -> Binaural */
    constexpr uint32_t kChunk = 256u;
    float aw[kChunk], ay[kChunk], az[kChunk], ax[kChunk];
    float *ap[4] = { aw, ay, az, ax };
    uint32_t done = 0u;
    while (done < frames) {
        const uint32_t n = std::min<uint32_t>(kChunk, frames - done);
        const float *sp[kMaxSpatialChannels]{};
        const uint32_t sc = bus_format_channels(src_fmt);
        for (uint32_t c = 0u; c < sc; ++c) sp[c] = src[c] ? (src[c] + done) : nullptr;
        convert_bus_format_rt(src_fmt, sp, BusFormat::AmbiX_FOA, ap, n);
        render_ambix_rt(ap, out_l + done, out_r + done, n);
        done += n;
    }
}

} /* namespace daw::dsp */
