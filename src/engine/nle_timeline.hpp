/*
 * BroadcastDAW v6.2.0 — Non-Linear Multitrack Clip Timeline Engine (NleTimelineEngine)
 * Non-destructive AudioClip & MidiClip, Equal-Power Crossfade, Spot-to-BWF Timecode,
 * Mipmap Peak Cache (.bdpeaks), Ripple Edit, Snap-to-Grid, 64-Level Undo/Redo,
 * ON AIR Edit Lock Guard, and Lock-Free RCU Double-Buffered RT Playback (rt_alloc == 0).
 * 100% Sovereign MIT C++20. Zero third-party SDKs.
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#ifndef DAW_ENGINE_NLE_TIMELINE_HPP
#define DAW_ENGINE_NLE_TIMELINE_HPP

#include "cfx/cfx_abi.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace daw::nle {

constexpr uint32_t kNleMaxTracks    = 64u;
constexpr uint32_t kNleMaxUndo      = 64u;
constexpr uint32_t kNleMaxLocators  = 16u;

enum class FadeCurve : uint8_t {
    Linear          = 0,
    EqualPowerCosine= 1,
    SCurve          = 2
};

enum class RippleMode : uint8_t {
    Off         = 0,
    SingleTrack = 1,
    AllTracks   = 2
};

enum class SnapMode : uint8_t {
    Off        = 0,
    BarsBeats  = 1,
    Timecode25 = 2,
    Locators   = 3
};

struct AudioClip {
    uint64_t    id                = 0u;
    uint32_t    track_index       = 0u;
    std::string name;
    std::string source_path;
    uint64_t    timeline_start_smp= 0u;
    uint64_t    length_smp        = 0u;
    uint64_t    source_offset_smp = 0u; /* Slip offset into source PCM */
    float       clip_gain_db      = 0.0f; /* -60..+24 dB */
    bool        mute              = false;
    bool        phase_invert      = false;
    uint32_t    color_rgba        = 0x2F81F7FFu;
    uint64_t    fade_in_smp       = 0u;
    uint64_t    fade_out_smp      = 0u;
    FadeCurve   fade_in_curve     = FadeCurve::EqualPowerCosine;
    FadeCurve   fade_out_curve    = FadeCurve::EqualPowerCosine;

    /* Immutable shared PCM buffers for zero-allocation RT reading */
    std::shared_ptr<const std::vector<float>> pcm_l;
    std::shared_ptr<const std::vector<float>> pcm_r;
};

struct MidiClip {
    uint64_t    id                = 0u;
    uint32_t    track_index       = 0u;
    std::string name;
    uint64_t    timeline_start_smp= 0u;
    uint64_t    length_smp        = 0u;
    uint64_t    source_offset_smp = 0u;
    bool        mute              = false;
    uint32_t    color_rgba        = 0xA371F7FFu;
    std::vector<CfxMidiEvent> events;
};

/* Multi-resolution Mipmap Peak Cache (.bdpeaks) for 60-120 FPS waveform rendering */
struct PeakBin {
    float min_v = 0.0f;
    float max_v = 0.0f;
    float rms_v = 0.0f;
};

struct MipmapPeakCache {
    uint32_t sample_rate = 48000u;
    std::vector<PeakBin> level_64;   /* 64 samples / bin */
    std::vector<PeakBin> level_512;  /* 512 samples / bin */
    std::vector<PeakBin> level_4096; /* 4096 samples / bin */

    void build_from_mono(const float *pcm, size_t frames, uint32_t sr);
    bool save_bdpeaks(const std::string &path) const;
    bool load_bdpeaks(const std::string &path);
};

class NleTimelineEngine {
public:
    explicit NleTimelineEngine(uint32_t sample_rate = 48000u);

    void set_sample_rate(uint32_t sr) noexcept { sr_ = sr >= 8000u ? sr : 48000u; }
    uint32_t sample_rate() const noexcept { return sr_; }
    void set_bpm(float bpm) noexcept { bpm_ = bpm > 20.0f ? bpm : 120.0f; }
    float bpm() const noexcept { return bpm_; }
    void set_on_air(bool on) noexcept { on_air_.store(on, std::memory_order_release); }
    bool on_air() const noexcept { return on_air_.load(std::memory_order_acquire); }
    void set_locator(uint32_t idx0_15, uint64_t smp) noexcept { if (idx0_15 < kNleMaxLocators) locators_[idx0_15] = smp; }
    uint64_t locator(uint32_t idx0_15) const noexcept { return idx0_15 < kNleMaxLocators ? locators_[idx0_15] : 0u; }

    /* Non-RT Editing API (all guarded by ON AIR Edit Lock & recorded in 64-level Undo stack) */
    uint64_t add_audio_clip(AudioClip clip);
    uint64_t add_midi_clip(MidiClip clip);
    uint64_t spot_to_bwf_timecode(uint32_t track_index, const std::string &wav_path);
    bool     split_at(uint32_t track_index, uint64_t split_smp);
    bool     trim_start(uint64_t clip_id, int64_t delta_smp);
    bool     trim_end(uint64_t clip_id, int64_t delta_smp);
    bool     move_clip(uint64_t clip_id, uint64_t new_start_smp);
    bool     slip_clip(uint64_t clip_id, int64_t delta_offset_smp);
    uint64_t duplicate_clip(uint64_t clip_id);
    bool     delete_clip(uint64_t clip_id, RippleMode ripple = RippleMode::Off);
    uint64_t snap_to_grid(uint64_t smp, SnapMode mode) const noexcept;

    bool undo();
    bool redo();
    size_t undo_depth() const noexcept { return undo_stack_.size(); }
    size_t redo_depth() const noexcept { return redo_stack_.size(); }

    const std::vector<AudioClip> &audio_clips() const noexcept { return audio_clips_; }
    std::vector<AudioClip>       &audio_clips_mut() noexcept { return audio_clips_; }
    const std::vector<MidiClip>  &midi_clips() const noexcept { return midi_clips_; }
    void clear_all() {
        audio_clips_.clear();
        midi_clips_.clear();
        undo_stack_.clear();
        redo_stack_.clear();
        publish_rt_snapshot();
    }
    uint64_t timeline_end_smp() const noexcept;

    /* Lock-Free RCU publish of immutable clip list for RT audio thread */
    void publish_rt_snapshot();

    /* Hard-RT Zero-Allocation track renderer (rt_alloc == 0, 0 mutexes, automatic equal-power crossfades!) */
    void render_track_rt(uint32_t track_index, uint64_t playhead_smp,
                         float *out_l, float *out_r, uint32_t frames) const noexcept;

    /* Serialize / deserialize clips into show_manifest.json (.bdshow) */
    std::string serialize_clips_json() const;
    bool        deserialize_clips_json(const std::string &json);

private:
    struct Snapshot {
        std::vector<AudioClip> audio;
        std::vector<MidiClip>  midi;
    };

    void push_undo();
    static float eval_fade(uint64_t pos, uint64_t len, FadeCurve curve, bool fade_in) noexcept;

    uint32_t sr_ = 48000u;
    float    bpm_ = 120.0f;
    uint64_t next_id_ = 1u;
    std::atomic<bool> on_air_{false};
    std::array<uint64_t, kNleMaxLocators> locators_{};

    std::vector<AudioClip> audio_clips_;
    std::vector<MidiClip>  midi_clips_;
    std::vector<Snapshot>  undo_stack_;
    std::vector<Snapshot>  redo_stack_;

    /* Double-buffered Lock-Free RCU RT snapshot (slots 0 & 1) */
    Snapshot rt_slots_[2]{};
    std::atomic<uint32_t> active_rt_slot_{0u};
};

} /* namespace daw::nle */

#endif /* DAW_ENGINE_NLE_TIMELINE_HPP */
