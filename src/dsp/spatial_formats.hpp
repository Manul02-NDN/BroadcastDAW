/*
 * BroadcastDAW v4.5.0 — Multi-Channel Spatial Formats, Up/Down Bus Conversion, 3D Panner & Cross-Platform Binaural HRTF
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 *
 * Zero third-party libraries, zero Apple ASAF dependencies, 0 RT heap allocations, 0 mutexes.
 * Supported formats:
 *   - Mono (1 ch)
 *   - Stereo (2 ch: L, R)
 *   - LCR (3 ch: L, R, C)
 *   - 5.1 Surround (6 ch: L, R, C, LFE, Ls, Rs)
 *   - 7.1.4 Immersive (12 ch: L, R, C, LFE, Ls, Rs, Lrs, Rrs, Ltf, Rtf, Ltr, Rtr)
 *   - AmbiX FOA (4 ch: W, Y, Z, X — ACN / SN3D)
 */
#ifndef DAW_SPATIAL_FORMATS_HPP
#define DAW_SPATIAL_FORMATS_HPP

#include <array>
#include <cstdint>

namespace daw::dsp {

constexpr uint32_t kMaxSpatialChannels = 12u;

enum class BusFormat : uint8_t {
    Mono         = 0,
    Stereo       = 1,
    LCR          = 2,
    Surround51   = 3,
    Immersive714 = 4,
    AmbiX_FOA    = 5,
    Count        = 6
};

enum class LoudnessTargetPreset : uint8_t {
    EbuR128_Neg23 = 0, /* -23.0 LUFS Broadcast */
    Spatial_Neg20 = 1, /* -20.0 LUFS Immersive / Spatial */
    Podcast_Neg16 = 2, /* -16.0 LUFS Podcast / Mobile */
    Stream_Neg14  = 3  /* -14.0 LUFS Web / YouTube */
};

constexpr uint32_t bus_format_channels(BusFormat f) noexcept {
    switch (f) {
    case BusFormat::Mono:         return 1u;
    case BusFormat::Stereo:       return 2u;
    case BusFormat::LCR:          return 3u;
    case BusFormat::Surround51:   return 6u;
    case BusFormat::Immersive714: return 12u;
    case BusFormat::AmbiX_FOA:    return 4u;
    default:                      return 2u;
    }
}

const char *bus_format_name(BusFormat f) noexcept;
float loudness_target_lufs(LoudnessTargetPreset p) noexcept;

/*
 * Energy-preserving ITU-R BS.775 Up/Down Bus Conversion + ACN/SN3D FOA AmbiX encoder/decoder.
 * Strictly RT-safe: 0 heap allocations, 0 locks.
 */
void convert_bus_format_rt(BusFormat src_fmt, const float *const *src,
                           BusFormat dst_fmt, float *const *dst,
                           uint32_t frames) noexcept;

struct Panner3DParams {
    float azimuth_deg   = 0.0f; /* -180..+180 (0 = front, -90 = left, +90 = right) */
    float elevation_deg = 0.0f; /* -90..+90 (0 = horizon, +90 = zenith) */
    float width         = 1.0f; /* 0..1 */
    float divergence    = 0.0f; /* 0..1 */
    float lfe_send      = 0.0f; /* 0..1 */
};

/*
 * 1D / 2D / 3D Spatial Panner:
 *   Encodes Mono input into any target BusFormat (Stereo, LCR, 5.1, 7.1.4, or ACN/SN3D AmbiX FOA).
 */
void pan_mono_to_format_rt(const float *mono_in, const Panner3DParams &p,
                           BusFormat dst_fmt, float *const *dst,
                           uint32_t frames) noexcept;

/*
 * Cross-platform Binaural Headphone Renderer (Clean-room MIT IIR Head-Shadow + Preallocated ITD Delay).
 * Renders AmbiX FOA (4 ch) or 5.1/7.1.4 into phase-coherent stereo headphones (L, R) with 0 RT allocations.
 */
class BinauralRenderer {
public:
    static constexpr uint32_t kDelayLen = 128u; /* power-of-2, ~2.6 ms @ 48 kHz */

    void prepare(uint32_t sample_rate) noexcept;
    void reset() noexcept;

    void render_ambix_rt(const float *const *ambix4, float *out_l, float *out_r, uint32_t frames) noexcept;
    void render_format_rt(BusFormat src_fmt, const float *const *src, float *out_l, float *out_r, uint32_t frames) noexcept;

private:
    uint32_t sr_ = 48000u;
    uint32_t itd_samples_ = 12u; /* ~0.25 ms interaural time difference for virtual ears */
    uint32_t wpos_ = 0u;
    std::array<float, kDelayLen> dl_l_{};
    std::array<float, kDelayLen> dl_r_{};
    float lp_l_ = 0.0f;
    float lp_r_ = 0.0f;
    float shelf_coeff_ = 0.35f;
};

} /* namespace daw::dsp */
#endif /* DAW_SPATIAL_FORMATS_HPP */
