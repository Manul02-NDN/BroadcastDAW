/*
 * BroadcastDAW v4.7.0 — Zero-Latency Broadcast Cue Player (64 RAM Slots + Synchronous MIDI Cues)
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 *
 * Strictly Hard-RT safe: 0 heap allocations, 0 disk I/O, 0 mutexes inside process_rt().
 * Audio files (WAV/BWF 16/24/32-bit) are decoded & resampled off-thread into preallocated RAM buffers
 * and published atomically. Triggering Play/Stop emits sample-accurate MIDI Cues into a lock-free SPSC ring.
 */
#ifndef DAW_CUE_PLAYER_HPP
#define DAW_CUE_PLAYER_HPP

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace daw::show {

constexpr uint32_t kCueBanks         = 4u;
constexpr uint32_t kCuesPerBank      = 16u;
constexpr uint32_t kCueSlots         = kCueBanks * kCuesPerBank; /* 64 Cue Slots */
constexpr uint32_t kMidiCueQueueSize = 1024u;                    /* power-of-two lock-free SPSC */

enum class CueTriggerMode : uint8_t {
    OneShot    = 0,
    Loop       = 1,
    HoldToPlay = 2,
    StopOthers = 3
};

enum class CueDestKind : uint8_t {
    Main   = 0, /* 0..7 */
    Sub    = 1, /* 0..15 */
    Aux    = 2, /* 0..15 */
    Matrix = 3, /* 0..7 */
    CuePfl = 4  /* Isolated PFL audition — 0.0 signal in Main PGM! */
};

enum class MidiCueType : uint8_t {
    None          = 0,
    NoteOnOff     = 1,
    ControlChange = 2,
    ProgramChange = 3,
    MscGo         = 4 /* MIDI Show Control GO */
};

struct MidiCueSpec {
    MidiCueType type    = MidiCueType::None;
    uint8_t     channel = 0u;  /* 0..15 */
    uint8_t     data1   = 0u;  /* note / cc / program / msc cue id */
    uint8_t     data2   = 127u;/* velocity / value */
};

struct MidiCueEvent {
    uint32_t    cue_slot = 0u;
    bool        is_stop  = false;
    MidiCueSpec spec{};
    uint8_t     bytes[6]{};
    uint8_t     byte_len = 0u;
};

struct CueSlotConfig {
    std::string    name;
    std::string    source_path;
    uint32_t       color_rgb       = 0x3478F6u;
    float          gain_db         = 0.0f;  /* -60..+12 dB */
    uint32_t       in_frame        = 0u;
    uint32_t       out_frame       = 0u;    /* 0 = end of clip */
    float          fade_in_ms      = 5.0f;
    float          fade_out_ms     = 10.0f;
    CueTriggerMode mode            = CueTriggerMode::OneShot;
    uint8_t        exclusive_group = 0u;    /* 0 = none, 1..15 = stop siblings in group */
    CueDestKind    dest_kind       = CueDestKind::Main;
    uint8_t        dest_index      = 0u;
    MidiCueSpec    midi_on_start{};
    MidiCueSpec    midi_on_stop{};
};

/* Lock-free SPSC queue for RT -> MIDI/LAN MIDI2 bridge output */
class MidiCueQueue {
public:
    bool push_rt(const MidiCueEvent &ev) noexcept;
    bool pop(MidiCueEvent &out) noexcept;
    void clear() noexcept;
    uint32_t size_approx() const noexcept;

private:
    std::array<MidiCueEvent, kMidiCueQueueSize> ring_{};
    std::atomic<uint32_t> head_{0u};
    std::atomic<uint32_t> tail_{0u};
};

struct CueAudioBuffer {
    uint32_t           sample_rate = 48000u;
    uint32_t           frames      = 0u;
    std::vector<float> left;
    std::vector<float> right;
};

struct CueProcessOutputs {
    float *main_l = nullptr;
    float *main_r = nullptr;
    float *pfl_l  = nullptr;
    float *pfl_r  = nullptr;
};

class CuePlayer {
public:
    CuePlayer();

    void prepare(uint32_t sample_rate, uint32_t max_block_frames);
    void reset() noexcept;

    /* Off-RT loading: decodes WAV/BWF (16/24/32-bit) & resamples to session sample_rate */
    bool load_wav_file(uint32_t slot, const std::string &wav_path);
    /* Off-RT direct RAM load (great for tests & synthetic stingers) */
    bool load_ram_buffer(uint32_t slot, const float *l, const float *r, uint32_t frames, uint32_t src_rate);

    void set_slot_config(uint32_t slot, const CueSlotConfig &cfg);
    CueSlotConfig slot_config(uint32_t slot) const;
    bool slot_loaded(uint32_t slot) const noexcept;

    /* Lock-free RT-safe triggers */
    void play_cue(uint32_t slot) noexcept;
    void stop_cue(uint32_t slot) noexcept;
    void stop_all() noexcept;
    bool is_playing(uint32_t slot) const noexcept;

    /*
     * Hard-RT Zero-Allocation audio render + synchronous MIDI Cue emission:
     *   - Slots routed to CuePfl write ONLY to pfl_l/pfl_r (0.0 impact on main_l/main_r!).
     *   - Slots routed to Main/Sub/Aux/Matrix write to main_l/main_r.
     */
    void process_rt(CueProcessOutputs &out, uint32_t frames) noexcept;

    MidiCueQueue &midi_queue() noexcept { return midi_q_; }
    const MidiCueQueue &midi_queue() const noexcept { return midi_q_; }

private:
    struct RtConfig {
        float          gain_lin        = 1.0f;
        uint32_t       in_frame        = 0u;
        uint32_t       out_frame       = 0u;
        uint32_t       fade_in_samples = 240u;
        uint32_t       fade_out_samples= 480u;
        CueTriggerMode mode            = CueTriggerMode::OneShot;
        uint8_t        exclusive_group = 0u;
        CueDestKind    dest_kind       = CueDestKind::Main;
        uint8_t        dest_index      = 0u;
        MidiCueSpec    midi_on_start{};
        MidiCueSpec    midi_on_stop{};
    };

    struct RtVoice {
        bool     active      = false;
        bool     stopping    = false;
        uint32_t pos         = 0u;
        uint32_t fade_in_pos = 0u;
        uint32_t fade_out_pos= 0u;
        uint32_t play_gen_seen = 0u;
        uint32_t stop_gen_seen = 0u;
    };

    void emit_midi_rt(uint32_t slot, bool is_stop, const MidiCueSpec &spec) noexcept;
    static float db_to_lin(float db) noexcept;

    uint32_t sr_ = 48000u;
    uint32_t max_block_ = 512u;

    std::array<CueSlotConfig, kCueSlots>              ui_cfg_{};
    std::array<std::array<RtConfig, 2>, kCueSlots>    rt_cfg_{};
    std::array<std::atomic<uint32_t>, kCueSlots>      rt_cfg_idx_{};

    /* Audio buffers published via atomic pointer swap (owned by pool_ so RT never allocates/frees) */
    std::array<std::unique_ptr<CueAudioBuffer>, kCueSlots> owned_buf_{};
    std::array<std::atomic<const CueAudioBuffer *>, kCueSlots> active_buf_{};

    std::array<std::atomic<uint32_t>, kCueSlots> play_gen_{};
    std::array<std::atomic<uint32_t>, kCueSlots> stop_gen_{};
    std::array<std::atomic<bool>, kCueSlots>     playing_flag_{};
    std::array<RtVoice, kCueSlots>               voices_{};

    MidiCueQueue midi_q_;
};

} /* namespace daw::show */
#endif /* DAW_CUE_PLAYER_HPP */
