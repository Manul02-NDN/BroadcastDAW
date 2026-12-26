/*
 * BroadcastDAW v6.2.0 — Fast Offline Bounce & Multi-Stem Exporter (OfflineBounceEngine)
 * Single-pass Main PGM + Clean M&E + Sub Stems, Full Offline PDC Alignment (0-smp offset),
 * Two-Pass ITU-R BS.1770-4 LUFS + 4x True-Peak Normalization (+/-0.10 LU),
 * 16-bit TPDF / 24-bit PCM / 32-bit IEEE Float WAV/BWF (bext + iXML) & RF64,
 * 44.1/48/88.2/96 kHz resampling, and strict ON AIR Lock Guard.
 * 100% Sovereign MIT C++20. Zero third-party SDKs.
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#ifndef DAW_ENGINE_OFFLINE_BOUNCE_HPP
#define DAW_ENGINE_OFFLINE_BOUNCE_HPP

#include "dsp/loudness_r128.hpp"
#include "engine/automation_lanes.hpp"
#include "engine/nle_timeline.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace daw::nle {

enum class BounceBitDepth : uint8_t {
    Pcm16Tpdf = 0,
    Pcm24     = 1,
    Float32   = 2
};

enum class BounceNormPreset : uint8_t {
    Off          = 0,
    EbuR128      = 1, /* -23.0 LUFS / -1.0 dBTP */
    AtscA85      = 2, /* -24.0 LUFS / -2.0 dBTP */
    Podcast      = 3, /* -16.0 LUFS / -1.0 dBTP */
    Stream       = 4, /* -14.0 LUFS / -1.0 dBTP */
    Custom       = 5
};

struct BounceStemSpec {
    std::string           name;
    std::vector<uint32_t> track_indices;
    uint32_t              pdc_latency_samples = 0u; /* e.g., 64 smp for TruePeak-MaximizerIRC5 HQ */
    /* Optional per-stem offline DSP callback (in_l, in_r, out_l, out_r, frames) */
    std::function<void(const float *, const float *, float *, float *, uint32_t)> dsp_cb;
};

struct BounceConfig {
    std::string      output_dir;
    std::string      base_name         = "Show_Export";
    uint64_t         start_smp         = 0u;
    uint64_t         end_smp           = 0u; /* 0 = entire timeline */
    uint32_t         out_sample_rate   = 48000u; /* 44100 / 48000 / 88200 / 96000 */
    BounceBitDepth   bit_depth         = BounceBitDepth::Pcm24;
    BounceNormPreset norm_preset       = BounceNormPreset::Stream;
    float            custom_lufs       = -14.0f;
    float            custom_dbtp       = -1.0f;
    bool             export_main_pgm   = true;
    bool             export_clean_me   = true;
    uint32_t         commentator_track = UINT32_MAX; /* excluded from Clean M&E */
    uint32_t         master_pdc_samples = 0u;
    std::vector<BounceStemSpec> stems;
    std::function<void(const float *, const float *, float *, float *, uint32_t)> master_dsp_cb;
};

struct BounceReport {
    bool        ok                     = false;
    std::string error;
    double      speed_x_realtime       = 0.0;
    float       integrated_lufs        = -120.0f;
    float       lra_lu                 = 0.0f;
    float       max_true_peak_dbtp     = -120.0f;
    uint32_t    pdc_compensated_samples= 0u;
    std::vector<std::string> output_files;
};

class OfflineBounceEngine {
public:
    BounceReport run_bounce(const NleTimelineEngine &timeline,
                            const AutomationEngine *automation,
                            const BounceConfig &cfg,
                            bool on_air_active);

    void cancel() noexcept { cancel_.store(true, std::memory_order_release); }
    float progress() const noexcept { return progress_.load(std::memory_order_relaxed); }

    /* Standalone stereo WAV/BWF (bext + iXML) writer supporting 16-bit TPDF, 24-bit PCM, 32-bit Float */
    static bool write_bwf_stereo(const std::string &path,
                                 const float *l, const float *r, size_t frames,
                                 uint32_t sample_rate, BounceBitDepth depth,
                                 uint64_t time_reference, const std::string &description);

    /* Standalone stereo WAV/BWF float reader (for verification & stem analysis) */
    static bool read_bwf_stereo(const std::string &path,
                                std::vector<float> &l, std::vector<float> &r,
                                uint32_t &sample_rate, uint64_t &time_reference);

private:
    std::atomic<bool>  cancel_{false};
    std::atomic<float> progress_{0.0f};
};

} /* namespace daw::nle */

#endif /* DAW_ENGINE_OFFLINE_BOUNCE_HPP */
