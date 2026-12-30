/*
 * ChronoFX Studio Rack v1.0 — Standalone 8-Slot Live & Studio Rack Engine + Visual UI
 * 100% Sovereign MIT C++20. Zero third-party SDKs. Hard-RT safe (rt_alloc == 0, 0 mutexes in process_rt).
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#ifndef CHRONOFX_RACK_ENGINE_HPP
#define CHRONOFX_RACK_ENGINE_HPP

#include "cfx/cfx_abi.h"
#include "cfx/cfx_host.hpp"
#include "cfx/cfx_stage_runner.hpp"
#include "cfx/cfx_tandem_net.h"
#include "io/audio_device.hpp"
#include "ui/cfx_ui_shell.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace daw::rack {

constexpr uint32_t kRackNumSlots  = 8u;
constexpr uint32_t kRackNumScenes = 16u;
constexpr uint32_t kRackMaxBlock  = 1024u;

enum class RackTopology : uint8_t {
    Serial     = 0, /* Slot 0 -> 1 -> ... -> 7 */
    ParallelAB = 1, /* Path A (0..3) blended with Path B (4..7) */
    MidSide    = 2  /* Mid (0..3) + Side (4..7) -> L/R matrix */
};

enum class LooperState : uint8_t {
    Stopped   = 0,
    Recording = 1,
    Playing   = 2,
    Overdub   = 3
};

struct RackSlotState {
    std::string plugin_name;
    bool        enabled      = false;
    bool        bypassed     = false;
    bool        solo         = false;
    float       wet_mix      = 1.0f;
    CfxDspPlacement placement = CFX_PLACE_LOCAL_PC;
    double      last_us      = 0.0;

    std::shared_ptr<daw::cfx::CfxLoadedPlugin> loaded;
    std::unique_ptr<daw::cfx::CfxShellInstance> instance;
};

struct RackRigScene {
    std::string  name;
    RackTopology topology           = RackTopology::Serial;
    float        parallel_blend     = 0.5f;  /* 0=A, 1=B */
    float        input_trim_db      = 0.0f;
    float        input_gate_db      = -60.0f;
    bool         safety_guard_on    = true;
    std::array<std::string, kRackNumSlots> slot_plugins{};
    std::array<bool, kRackNumSlots>        slot_bypass{};
    std::array<float, kRackNumSlots>       slot_mix{{ 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f }};
};

/* Preallocated 60-second stereo RAM Riff-Looper (strictly rt_alloc == 0) */
class RamRiffLooper {
public:
    void allocate(uint32_t sample_rate, uint32_t max_seconds = 60u);
    void set_state(LooperState st) noexcept;
    void clear() noexcept;
    LooperState state() const noexcept { return state_.load(std::memory_order_acquire); }
    uint32_t loop_frames() const noexcept { return loop_frames_.load(std::memory_order_acquire); }
    uint32_t playhead() const noexcept { return pos_.load(std::memory_order_acquire); }
    uint32_t capacity_frames() const noexcept { return cap_frames_; }

    /* Strictly RT-safe: 0 allocations, 0 locks */
    void process_rt(float *l, float *r, uint32_t frames) noexcept;

private:
    std::vector<float> buf_l_;
    std::vector<float> buf_r_;
    uint32_t cap_frames_ = 0u;
    std::atomic<uint32_t> loop_frames_{0u};
    std::atomic<uint32_t> pos_{0u};
    std::atomic<LooperState> state_{LooperState::Stopped};
};

/* Lightweight zero-crossing chromatic tuner (strictly rt_alloc == 0) */
struct ChromaticTuner {
    float freq_hz       = 440.0f;
    float cents         = 0.0f;
    int   midi_note     = 69; /* A4 */
    bool  signal_valid  = false;
    float prev_sample   = 0.0f;
    uint32_t samples_since_zc = 0u;
    float smoothed_period = 109.09f;

    void process_rt(const float *mono, uint32_t frames, uint32_t sample_rate) noexcept;
    const char *note_name() const noexcept;
};

/*
 * Complete 8-Slot ChronoFX Studio Rack Engine:
 *   - Uses CfxHost + CfxShellInstance (for .cfx capsules) with automatic fallback to
 *     CfxBuiltinStageRegistry (50/50 built-in MIT kernels) when .cfx directory is absent.
 *   - 0 RT allocations, 0 mutexes inside process_rt().
 *   - 5 ms cosine crossfade on MIDI Program Change scene switching.
 */
class ChronoFxRackEngine {
public:
    ChronoFxRackEngine();
    ~ChronoFxRackEngine();

    bool init(uint32_t sample_rate, uint32_t max_block_frames, const std::string &plugins_dir = "");
    void load_factory_rigs();

    /* Live OS Audio Device host (STA ASIO / WASAPI + Split Duplex Input/Output, rt_alloc == 0 in callback) */
    bool open_audio_device(const std::string &device_name, uint32_t sample_rate, uint32_t block, std::string &err, bool strict_asio = false);
    bool open_split_audio_devices(const daw::io::EndpointConfig &input_ep, const daw::io::EndpointConfig &output_ep,
                                  uint32_t sample_rate, uint32_t block, std::string &err, bool strict_asio = false);
    void stop_audio_device();
    bool open_asio_control_panel();
    bool audio_device_running() const;
    std::string audio_device_describe() const;

    /* Non-RT configuration */
    bool load_slot_plugin(uint32_t slot_idx, const std::string &plugin_name);
    void clear_slot(uint32_t slot_idx);
    bool move_slot(uint32_t from_idx, uint32_t to_idx);
    void set_slot_bypass(uint32_t slot_idx, bool bypass) noexcept;
    void set_slot_solo(uint32_t slot_idx, bool solo) noexcept;
    void set_slot_mix(uint32_t slot_idx, float mix01) noexcept;
    void set_slot_placement(uint32_t slot_idx, CfxDspPlacement p) noexcept;

    void set_topology(RackTopology t) noexcept { topology_.store(t, std::memory_order_release); }
    RackTopology topology() const noexcept { return topology_.load(std::memory_order_acquire); }
    void set_parallel_blend(float b01) noexcept { parallel_blend_.store(b01, std::memory_order_release); }
    float parallel_blend() const noexcept { return parallel_blend_.load(std::memory_order_acquire); }
    void set_input_trim_db(float db) noexcept { input_trim_db_.store(db, std::memory_order_release); }
    void set_input_gate_db(float db) noexcept { input_gate_db_.store(db, std::memory_order_release); }
    void set_safety_guard(bool on) noexcept { safety_guard_.store(on, std::memory_order_release); }
    void set_bpm(float bpm) noexcept { bpm_.store(bpm, std::memory_order_release); }
    float bpm() const noexcept { return bpm_.load(std::memory_order_acquire); }
    void set_metronome(bool on) noexcept { metronome_on_.store(on, std::memory_order_release); }
    bool metronome() const noexcept { return metronome_on_.load(std::memory_order_acquire); }
    void tap_tempo(double now_sec) noexcept;

    /* Scenes (.cfxrig) */
    bool recall_scene(uint32_t scene_idx);
    void store_scene(uint32_t scene_idx, const std::string &name);
    bool save_rig_file(const std::string &path) const;
    bool load_rig_file(const std::string &path);
    uint32_t active_scene() const noexcept { return active_scene_.load(std::memory_order_acquire); }
    const RackRigScene &scene(uint32_t idx) const noexcept { return scenes_[idx < kRackNumScenes ? idx : 0u]; }

    /* RT-safe scene switch trigger (MIDI Program Change 0..15) with 5 ms cosine crossfade */
    void trigger_scene_switch_rt(uint32_t scene_idx) noexcept;

    /* Hard-RT Audio + MIDI block processing (STRICTLY rt_alloc == 0, 0 mutexes!) */
    void process_rt(const float *in_l, const float *in_r,
                    float *out_l, float *out_r,
                    uint32_t frames,
                    const CfxMidiEvent *midi_events = nullptr,
                    uint32_t num_midi = 0u) noexcept;

    RamRiffLooper &looper() noexcept { return looper_; }
    const RamRiffLooper &looper() const noexcept { return looper_; }
    const ChromaticTuner &tuner() const noexcept { return tuner_; }
    const RackSlotState &slot(uint32_t i) const noexcept { return slots_[i < kRackNumSlots ? i : 0u]; }
    RackSlotState &slot(uint32_t i) noexcept { return slots_[i < kRackNumSlots ? i : 0u]; }
    daw::cfx::CfxHost &host() noexcept { return host_; }
    uint32_t sample_rate() const noexcept { return sr_; }
    float last_out_peak_l() const noexcept { return out_peak_l_.load(std::memory_order_relaxed); }
    float last_out_peak_r() const noexcept { return out_peak_r_.load(std::memory_order_relaxed); }

private:
    void apply_slot_chain_rt(uint32_t first, uint32_t count,
                             float *l, float *r, uint32_t frames,
                             const CfxGrooveContext &groove,
                             const CfxMidiEvent *midi, uint32_t nmidi) noexcept;

    uint32_t sr_ = 48000u;
    uint32_t max_blk_ = 512u;
    std::string plugins_dir_;

    daw::cfx::CfxHost host_;
    std::array<RackSlotState, kRackNumSlots> slots_{};
    std::array<RackRigScene, kRackNumScenes> scenes_{};

    /* Preallocated per-scene bypass/mix snapshots for RT-safe instant scene switch */
    std::array<std::array<bool, kRackNumSlots>, kRackNumScenes>  rt_scene_bypass_{};
    std::array<std::array<float, kRackNumSlots>, kRackNumScenes> rt_scene_mix_{};
    std::array<RackTopology, kRackNumScenes>                     rt_scene_topo_{};

    /* Preallocated RT scratch buffers (0 heap allocations in process_rt!) */
    std::array<float, kRackMaxBlock> buf_a_l_{};
    std::array<float, kRackMaxBlock> buf_a_r_{};
    std::array<float, kRackMaxBlock> buf_b_l_{};
    std::array<float, kRackMaxBlock> buf_b_r_{};
    std::array<float, kRackMaxBlock> prev_scene_l_{};
    std::array<float, kRackMaxBlock> prev_scene_r_{};
    std::array<float, kRackMaxBlock> slot_tmp_l_{};
    std::array<float, kRackMaxBlock> slot_tmp_r_{};
    std::array<float, kRackMaxBlock> dev_in_l_{};
    std::array<float, kRackMaxBlock> dev_in_r_{};
    std::array<float, kRackMaxBlock> dev_out_l_{};
    std::array<float, kRackMaxBlock> dev_out_r_{};
    daw::io::AudioDevice             audio_dev_;

    /* 5 ms cosine scene crossfade state */
    uint32_t xfade_total_   = 240u;
    uint32_t xfade_rem_     = 0u;
    float    prev_out_l_    = 0.0f;
    float    prev_out_r_    = 0.0f;

    /* Gate + Metronome state */
    float    gate_env_      = 1.0f;
    double   metro_phase_   = 0.0;
    double   last_tap_sec_  = 0.0;
    uint64_t sample_pos_    = 0u;

    RamRiffLooper  looper_;
    ChromaticTuner tuner_;

    std::atomic<RackTopology> topology_{RackTopology::Serial};
    std::atomic<float>        parallel_blend_{0.5f};
    std::atomic<float>        input_trim_db_{0.0f};
    std::atomic<float>        input_gate_db_{-60.0f};
    std::atomic<bool>         safety_guard_{true};
    std::atomic<float>        bpm_{120.0f};
    std::atomic<bool>         metronome_on_{false};
    std::atomic<uint32_t>     active_scene_{0u};
    std::atomic<float>        out_peak_l_{0.0f};
    std::atomic<float>        out_peak_r_{0.0f};
};

/*
 * ChronoFX Studio Rack Visual UI (LanVid Neutral Grey Dark/Light, UA/EN, Scale 75..150%):
 *   - Top header: Audio/MIDI Device selector, Tuner, Tap-Tempo/Metro, RAM Riff-Looper, Topology, 16 Rig Scenes
 *   - Left sidebar: 8-Slot .cfx Rack (Drag-and-Drop reorder, Bypass/Solo/Mix, us badge, Local/Xeon toggle)
 *   - Main canvas: Full interactive daw::ui::CfxStudioWindow (60-120 FPS) for selected slot + Fullscreen mode
 */
class ChronoFxRackUi {
public:
    explicit ChronoFxRackUi(ChronoFxRackEngine &engine);

    void layout(float w, float h);
    void draw(daw::ui::Canvas &c);
    bool pointer_down(float x, float y, int click_count = 1, bool shift = false);
    void pointer_move(float x, float y, bool dragging, bool shift = false);
    void pointer_up(float x, float y);
    bool press(const std::string &id);

    void select_slot(uint32_t slot_idx);
    uint32_t selected_slot() const noexcept { return selected_slot_; }
    void set_dark_theme(bool d) noexcept { dark_theme_ = d; plugin_win_.dark_theme = d; }
    void set_lang_ua(bool ua) noexcept { lang_ua_ = ua; plugin_win_.lang_ua = ua; }
    void set_ui_scale(float s) noexcept { ui_scale_ = s; plugin_win_.ui_scale = s; }
    void set_fullscreen(bool fs) noexcept { fullscreen_ = fs; plugin_win_.fullscreen = fs; }
    bool dark_theme() const noexcept { return dark_theme_; }
    bool lang_ua() const noexcept { return lang_ua_; }
    float ui_scale() const noexcept { return ui_scale_; }
    bool fullscreen() const noexcept { return fullscreen_; }

    void set_open_file_picker(std::function<std::string(const char *title, const char *filter_lbl, const char *filter_pat, const char *initial_dir)> f) { open_file_picker_ = std::move(f); }
    void set_save_file_picker(std::function<std::string(const char *title, const char *default_name, const char *filter_lbl, const char *filter_pat, const char *default_ext, const char *initial_dir)> f) { save_file_picker_ = std::move(f); }
    void handle_dropped_files(const std::vector<std::string> &utf8_paths);
    static std::string default_presets_dir_utf8();
    static std::string default_rig_path_utf8();

    daw::ui::CfxStudioWindow &plugin_window() noexcept { return plugin_win_; }
    const std::vector<daw::ui::Control> &controls() const noexcept { return controls_; }

    /* Layout & binding self-audit helpers */
    int verify_zero_overlaps() const;
    uint64_t state_fingerprint() const;

private:
    ChronoFxRackEngine &engine_;
    daw::ui::CfxStudioWindow plugin_win_;
    std::vector<daw::ui::Control> controls_;

    float width_ = 1360.0f;
    float height_ = 840.0f;
    uint32_t selected_slot_ = 0u;
    int audio_dev_idx_ = 0; /* 0=WASAPI Exclusive, 1=CrossLink_DAW_Direct, 2=CrossLink_Virtual_System */
    int midi_dev_idx_  = 0; /* 0=OS MIDI + LAN MIDI2 :50215, 1=LAN MIDI2 Only */
    bool dark_theme_   = true;
    bool lang_ua_      = true;
    float ui_scale_    = 1.0f;
    bool fullscreen_   = false;
    uint64_t io_op_epoch_ = 0u;
    std::function<std::string(const char *, const char *, const char *, const char *)> open_file_picker_;
    std::function<std::string(const char *, const char *, const char *, const char *, const char *, const char *)> save_file_picker_;
};

} /* namespace daw::rack */

#endif /* CHRONOFX_RACK_ENGINE_HPP */
