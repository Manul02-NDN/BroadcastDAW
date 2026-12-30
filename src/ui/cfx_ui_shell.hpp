/*
 * ChronoFX Studio Visual UI — CfxStudioWindow + 23 Specialized 60-120 FPS Interactive Plugin Canvases
 * Supports Floating/Overlay (Pin, Compare A/B, Fullscreen, Multi-Window) & Embedded Inspector modes.
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#ifndef CFX_UI_SHELL_HPP
#define CFX_UI_SHELL_HPP

#include "cfx/cfx_host.hpp"
#include "cfx/cfx_tandem_net.h"
#include "ui/cfx_widgets.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace daw::ui {

enum class CfxCanvasClass : uint8_t {
    /* Class A: Interactive Spectrum & EQ */
    ChronoQ24         = 0,  /* #01 */
    FeedbackShield    = 1,  /* #02 */
    PassiveTubeEQ     = 2,  /* #04 */
    SculptorTonal     = 3,  /* #05, #07, #41 */
    /* Class B: Console Unison & Analog Saturation */
    ConsoleStrip      = 4,  /* #03, #06 */
    TapeMasterStuder  = 5,  /* #34 */
    Decapitate5       = 6,  /* #35 */
    SubHarmonicBass   = 7,  /* #36 */
    /* Class C: Dynamics, Automix64 & TruePeak */
    CompressorCurve   = 8,  /* #10, #11, #15, #16, #17, #18 */
    MultibandOTT      = 9,  /* #19, #22 */
    BroadcastRider    = 10, /* #20 */
    Automix64Radar    = 11, /* #21 */
    TruePeakMaximizer = 12, /* #40 */
    /* Class Г: RX Restoration Spectrogram & Waveform Surgery */
    RxSpectrogram     = 13, /* #08 VoicePure-RXLive */
    RoomDry4Band      = 14, /* #09 RoomDry-DeReverb */
    PlosiveRustle     = 15, /* #13 Plosive-RustleGuard */
    DeClipScope       = 16, /* #14 DeClip-DeClickRescue */
    /* Class Д: VocalMantra, ZeroTune, Choir Stage, 2D X-Y Pad, 32-Band Vocoder */
    VocalMantraChain  = 17, /* #23 VocalMantra-StageMix */
    ZeroTuneGrid      = 18, /* #24 PitchLive-ZeroTune */
    ChoirStage8       = 19, /* #25 Harmony-MicroShift8 */
    AlterFormantXY    = 20, /* #26 AlterFormant-Throat */
    VocoderMatrix32   = 21, /* #27 MatrixVocoder-TalkBox32 */
    /* Class Е: 3D Guitar Rig AmpForge & Rhythm Modulation */
    AmpForgeRig       = 22, /* #37 AmpForge-StageRigCapture */
    DimensionChorus   = 23, /* #38 Dimension-Chorus2290 */
    RhythmModLeslie   = 24, /* #39 RhythmMod-Rack */
    /* Class Ж: Codec Audit & Sub-Sample Phase Scope */
    R128CodecAudit    = 25, /* #44 R128-CodecTonalAudit */
    AutoAlignPhase    = 26, /* #45 AutoAlign-MicPhase */
    /* Class З: Psychacoustic Spaces, Chamber Blueprint & Granular Delays (Wave UI-3) */
    VintageSpace3D    = 27, /* #28 VintageSpace-70s80sNow */
    CapitolBlueprint  = 28, /* #29 CapitolChambers-TrueRoom */
    ConvIrEditor      = 29, /* #30 ConvIR-ZeroLat3D */
    SuperCloudHalo    = 30, /* #31 SuperCloud-ShimmerWarp */
    EchoTimeline30    = 31, /* #32 EchoMaster30-Groove */
    CrystalGrainCanvas= 32, /* #33 CrystalGrain-PitchEcho */
    /* Class И: Polar Stereo Fan & 3D AmbiX Dome (Wave UI-3) */
    StereoFan4Band    = 33, /* #42 StereoField-MonoSafe */
    SpatialDomeAmbiX  = 34, /* #43 SpatialSphere-AmbiX3D */
    /* Class І: On-Screen Playable Virtual Instruments & Modular Macro Rack (Wave UI-3) */
    DrumMatrix16      = 35, /* #46 ChronoDrums-Studio32 */
    SamplerSfzEditor  = 36, /* #47 ChronoSampler-ECC */
    KeysGrandEpB3     = 37, /* #48 ChronoKeys-GrandEPB3 */
    PolyWaveSynth3D   = 38, /* #49 PolyWave-VASynth */
    EffectRackStinger = 39  /* #50 ChronoEffectRack-Stinger */
};

struct CfxEqNodeUi {
    bool  enabled = false;
    float freq_hz = 1000.0f;
    float gain_db = 0.0f;
    float q       = 1.2f;
    int   type    = 0; /* 0=Bell, 1=LowCut, 2=LowShelf, 3=HighShelf, 4=HighCut, 5=Notch */
    int   dyn     = 0; /* 0=Static, 1=Dynamic, 2=Spectral */
    int   slope   = 2; /* 12/24/48/96 dB/oct */
    int   ch_mode = 0; /* 0=Stereo, 1=Mid, 2=Side */
    bool  solo    = false;
};

struct CfxUiTelemetry {
    float rta_pre[64]{};
    float rta_post[64]{};
    float mask_heat[64]{};
    float gr_history[96]{};
    float wave_history[96]{};
    float in_rms[2]{};
    float out_rms[2]{};
    float in_peak[2]{};
    float out_peak[2]{};
    float lufs_int   = -23.0f;
    float lufs_short = -23.0f;
    float true_peak_dbtp = -1.2f;
    float cpu_us     = 4.2f;
    bool  watchdog_ok = true;
    float dugan_gains_db[16]{};
    float harmonic_h[4]{ 0.8f, 0.25f, 0.15f, 0.08f };
    float reel_angle = 0.0f;
};

struct CfxStudioWindow {
    std::string plugin_name;
    CfxCanvasClass canvas_class = CfxCanvasClass::ChronoQ24;
    daw::cfx::CfxShellInstance *instance = nullptr; /* optional bound live RT instance */
    uint32_t bound_track = 0u;
    size_t   bound_slot  = 0u;
    bool     close_requested = false;
    std::function<void(const CfxMidiEvent &)> on_midi_event;
    std::function<void(bool)>                 on_bypass_changed;

    /* Window geometry & appearance */
    Rect  bounds{ 0, 0, 960.0f, 620.0f };
    bool  floating   = true;
    bool  pinned     = false;
    bool  fullscreen = false;
    bool  dark_theme = true;
    bool  lang_ua    = true;
    float ui_scale   = 1.0f; /* 0.75 .. 1.50 */
    bool  macro_view = false;
    bool  bypassed   = false;
    bool  auto_gain  = false;
    bool  compare_b  = false;
    bool  mod_drawer_open = true;

    /* Header state */
    int   preset_idx   = 0;
    std::vector<std::string> presets;
    int   ab_slot      = 0; /* 0=A, 1=B, 2=C, 3=D */
    float ab_morph     = 0.0f;
    int   quality_prof = 0; /* 0=Stage 0-smp, 1=Natural, 2=Mastering HQ */
    int   placement_mode = CFX_PLACE_LOCAL_PC; /* 0=Local PC, 1=Stage Server 0-smp, 2=Split-Tandem */
    bool  remote_stage_connected = false;
    uint32_t distributed_pdc_samples = 0u;
    int   ch_mode      = 0; /* 0=Stereo, 1=M-S, 2=L-R, 3=5.1, 4=7.1.4, 5=AmbiX */
    int   sidechain_ch = 0; /* 0=None, 1..16 named mixer channels */
    bool  eq_before_dyn = true; /* Draggable EQ <-> DYN order for Console Strips */

    /* Interactive elements */
    std::vector<Control>       controls;
    std::vector<CfxRotaryKnob> knobs;
    std::vector<CfxModLink>    mod_links;
    CfxModSourceUi             mod_sources[4]{};

    /* Undo / Redo (64-step parameter history) */
    std::array<std::vector<float>, 4> ab_snapshots{};
    std::vector<std::vector<float>>   undo_stack;
    std::vector<std::vector<float>>   redo_stack;

    /* Plugin-specific interactive canvas state */
    Rect  canvas_rect{};
    Rect  piano_rect{};
    Rect  morph_rect{};
    Rect  in_meter_rect{};
    Rect  out_meter_rect{};
    Rect  mod_drawer_rect{};

    /* Class A: ChronoQ-24 nodes + Spectrum Grab */
    std::array<CfxEqNodeUi, 24> eq_nodes{};
    int   selected_band = 0;
    bool  spectrum_grab_active = false;
    float grab_peak_hz = 2500.0f;
    bool  fb_room_frozen = false;

    /* Class B: Analog / Decapitate / Tape */
    int   decap_style = 3; /* 0=A, 1=E, 2=N, 3=T, 4=P */
    bool  punish_on   = false;
    int   tape_ips    = 1; /* 0=7.5, 1=15, 2=30 */
    int   tape_formula = 1; /* 0=250, 1=456, 2=900, 3=GP9 */

    /* Class C: Dynamics Knee / TruePeak Ceiling / Multiband Xover */
    float comp_thresh_db = -18.0f;
    float comp_ratio     = 4.0f;
    float comp_knee_db   = 6.0f;
    bool  comp_nuke      = false;
    float limiter_ceil_db = -1.0f;
    int   irc_mode       = 3; /* IRC I..V (0..4) */
    float xover_hz[3]{ 140.0f, 1200.0f, 6500.0f };

    /* Class Г: RX Spectrogram, RoomDry, Plosive/Rustle, DeClip */
    float rx_noise_floor_db = -42.0f;
    float rx_hf_split_hz    = 4200.0f;
    float roomdry_cut[4]{ 0.5f, 0.5f, 0.5f, 0.5f };
    float plosive_cut_hz    = 85.0f;
    float declip_thresh     = 0.72f;
    int   declip_repaired   = 14;

    /* Class Д: VocalMantra 8-block, ZeroTune Scale, Choir 8-Voice, AlterFormant XY, Vocoder 32 */
    int   mantra_focus_blk  = 0; /* 0..7 */
    bool  mantra_blk_on[8]{ true, true, true, true, true, true, true, true };
    bool  zt_scale_mask[12]{ true, false, true, false, true, true, false, true, false, true, false, true };
    float choir_pan[8]{ -0.8f, -0.55f, -0.35f, 0.0f, 0.35f, 0.55f, 0.8f, 0.2f };
    float choir_gain[8]{ 0.6f, 0.7f, 0.8f, 1.0f, 0.8f, 0.7f, 0.6f, 0.5f };
    bool  choir_on[8]{ false, false, false, true, true, true, false, false };
    float af_formant_st     = 0.0f; /* -12..+12 */
    float af_pitch_st       = 0.0f; /* -12..+12 */
    bool  af_link           = false;
    int   af_mode           = 0;    /* 0=Transpose, 1=Quantize, 2=Robot */
    float voc_mask[32]{};
    bool  voc_freeze        = false;

    /* Class Е: AmpForge 5-Scene 3D Dual-Cab + Capture, Dimension 1..4, RhythmMod 16-Step + Leslie */
    int   amp_scene         = 3; /* 0=Tuner, 1=Pedals, 2=AmpHead, 3=DualCab, 4=GEQ */
    bool  amp_pedals[4]{ true, true, false, false };
    bool  amp_capture_learn = false;
    float amp_mic_a_x       = 0.35f, amp_mic_a_dist = 0.25f; /* Mic A: Dyn 57 */
    float amp_mic_b_x       = 0.68f, amp_mic_b_dist = 0.45f; /* Mic B: Ribbon 121 */
    float amp_geq_db[9]{};
    uint8_t dim_mode_mask   = 0x09u; /* Modes 1+4 */
    int   dim_topo          = 0;     /* 0=SDD320, 1=2290, 2=Ensemble */
    float step_seq[16]{};
    int   leslie_speed      = 0;     /* 0=Slow, 1=Brake, 2=Fast */
    float leslie_horn_ang   = 0.0f, leslie_drum_ang = 0.0f;

    /* Class Ж: R128 Codec Audit + AutoAlign 360 Phase Wheel */
    int   codec_audit_mode  = 0;     /* 0=Pass, 1=AAC128, 2=Opus64, 3=Voice32, 4=Delta */
    bool  on_air_locked     = false; /* blocks Delta listen on master bus when ON AIR */
    float align_phase_deg   = 0.0f;  /* 0..360 deg All-Pass Phase Wheel */
    bool  align_calibrating = false;
    bool  align_pol_invert  = false;
    float align_delay_smp   = 137.4f;

    /* Class З: Psychacoustic Spaces, Chamber Blueprint & Granular Delays (Wave UI-3) */
    int   vs_era            = 2;     /* 0=1970s Dark, 1=1980s Crisp, 2=NOW 3D */
    bool  vs_ducker_on      = true;
    float vs_decay_s        = 2.4f;  /* 0.2..12.0 s */
    float vs_damp[3]{ 0.70f, 0.55f, 0.35f }; /* Low, Mid, High damping */
    int   cap_chamber_idx   = 0;     /* 0..3 Chambers 1..4 */
    bool  cap_mono_compat   = false;
    float cap_mic_dist      = 0.45f; /* 0.05=Near .. 0.95=Far */
    float cap_mic_angle     = 0.50f; /* 0.0..1.0 stereo spread */
    int   ir_rom_idx        = 0;     /* 0..7 ROM_ARENA spaces */
    float ir_predelay_ms    = 18.0f;
    float ir_stretch_pct    = 100.0f;/* 50..200% */
    float ir_tilt           = 0.0f;  /* -1..+1 Low/High decay tilt */
    float cloud_warp        = 0.45f; /* 0..1 */
    int   cloud_shim_mode   = 0;     /* 0=+1 Oct, 1=+5th, 2=-1 Oct */
    bool  cloud_freeze      = false;
    int   echo_style_idx    = 0;     /* 0..29 (30 echo styles) */
    bool  echo_sync         = true;
    float echo_swing_pct    = 15.0f; /* 0..66% */
    float echo_feel_ms      = 0.0f;  /* -30..+30 ms Rush/Drag */
    float grain_size_ms     = 85.0f; /* 10..400 ms */
    float grain_pitch_st    = 12.0f; /* -24..+24 st */
    bool  grain_reverse     = true;
    bool  grain_recycle     = true;

    /* Class И: Polar Stereo Fan & 3D AmbiX Dome (Wave UI-3) */
    float stereo_width[4]{ 0.35f, 1.00f, 1.20f, 1.35f }; /* 0..2.0 (0..200%) */
    float stereo_cs_bal     = 0.50f; /* Center <-> Sides */
    bool  stereo_solo_side  = false;
    int   spatial_fmt       = 1;     /* 0=7.1.4, 1=AmbiX, 2=Binaural */
    float spatial_azim_deg  = 0.0f;  /* -180..+180 deg */
    float spatial_elev_deg  = 15.0f; /* -90..+90 deg */
    float spatial_dist      = 0.60f; /* 0.1..1.0 */
    float binaural_yaw      = 0.0f;

    /* Class І: On-Screen Playable Instruments & Modular Macro Rack (Wave UI-3) */
    int   drum_kit_idx      = 0;     /* 0=Studio, 1=Rock, 2=Live */
    int   drum_last_pad     = -1;
    float drum_last_vel     = 0.0f;
    uint8_t drum_rr[16]{};
    bool  drum_hh_choked    = false;
    float drum_bus_mix[4]{ 0.90f, 0.65f, 0.45f, 0.50f }; /* Direct, OH, Room, Punch */
    int   sampler_art_idx   = 0;     /* 0=Strings, 1=Brass, 2=Choir, 3=Pluck (C0..D#0) */
    float sampler_start     = 0.05f;
    float sampler_loop_s    = 0.25f;
    float sampler_loop_e    = 0.75f;
    float sampler_xfade     = 0.12f;
    bool  sampler_sustain   = false;
    int   keys_engine       = 0;     /* 0=Concert Grand, 1=Tine EP, 2=Hammond B3 */
    float keys_drawbars[9]{ 0.85f, 0.60f, 1.00f, 0.75f, 0.35f, 0.25f, 0.15f, 0.10f, 0.20f };
    bool  keys_sustain      = false;
    bool  keys_leslie_fast  = false;
    int   keys_last_note    = 60;
    float pw_wt_morph       = 0.50f; /* 0..1 */
    float pw_cutoff_norm    = 0.65f; /* 0..1 */
    float pw_res_norm       = 0.25f; /* 0..1 */
    float pw_adsr[4]{ 0.05f, 0.25f, 0.70f, 0.30f };
    bool  pw_arp_on         = false;
    bool  pw_svf_mode       = false;
    float pw_pitch_bend     = 0.0f;  /* -1..+1 */
    float pw_mod_wheel      = 0.20f; /* 0..1 */
    int   rack_routing      = 0;     /* 0=Serial, 1=Parallel MS, 2=3-Band LR4 */
    float rack_macros[8]{ 0.5f, 0.25f, 0.4f, 0.6f, 0.2f, 0.3f, 0.5f, 0.8f };
    int   rack_last_stinger = -1;    /* 0=SubDrop, 1=Riser, 2=Whoosh, 3=Chime */
    float rack_fire_state   = 0.0f;

    /* Lock-free zero-allocation MIDI event buffer for on-screen playable instruments (#46..#50) */
    CfxMidiEvent pending_midi[16]{};
    uint32_t     pending_midi_count = 0u;

    /* Keyboard inline value entry & drag state */
    int         editing_knob = -1;
    std::string edit_buffer;
    int         dragging_knob = -1;
    int         dragging_mod_src = -1;
    int         dragging_eq_node = -1;
    bool        dragging_knee    = false;
    bool        dragging_ceiling = false;
    bool        dragging_morph   = false;
    bool        dragging_window  = false;
    int         dragging_w2_mode = 0; /* 1..11 Wave2; 20..39 Wave3 */
    int         dragging_w2_idx  = 0;
    float       drag_last_x = 0.0f, drag_last_y = 0.0f;

    CfxUiTelemetry telem{};

    /* Lifecycle & interaction API */
    void open_plugin(const std::string &name, daw::cfx::CfxShellInstance *inst = nullptr);
    void layout(float w, float h);
    void update_telemetry(float dt_sec, const CfxCrossTrackBus *bus = nullptr) noexcept;
    void sync_telemetry_from_rt(float in_l, float in_r, float out_l, float out_r,
                                float gr_db, uint64_t cpu_ns, const float *rta16) noexcept;
    void apply_preset_index(int idx);
    void sync_eq_node_to_instance(int band) noexcept;
    bool is_dragging() const noexcept {
        return dragging_knob >= 0 || dragging_eq_node >= 0 || dragging_mod_src >= 0 ||
               dragging_knee || dragging_ceiling || dragging_morph || dragging_window || dragging_w2_mode != 0;
    }
    void apply_remote_telemetry(const ::cfx::tandem::CfxtTelemetryPayload &tp) noexcept;
    void set_placement_mode(CfxDspPlacement m) noexcept;
    void draw(Canvas &c);

    /* Zero-allocation on-screen MIDI helpers for #46..#50 */
    void emit_midi_note(uint8_t note, uint8_t vel7, bool note_on = true) noexcept;
    void emit_midi_cc(uint8_t cc, uint8_t val7) noexcept;
    uint32_t consume_pending_midi(CfxMidiEvent *dst, uint32_t cap) noexcept;
    bool process_bound_instance_block(const float *const *in_p, float *const *out_p,
                                      uint32_t ch, uint32_t frames) noexcept;

    bool pointer_down(float x, float y, int click_count = 1, bool shift = false);
    void pointer_move(float x, float y, bool dragging, bool shift = false);
    void pointer_up(float x, float y);
    void scroll(float x, float y, float dy, bool shift = false);
    void key_text(const std::string &utf8);
    void key_backspace();
    void key_enter();
    void key_escape();
    bool press(const std::string &id);

    /* Preset serialization (.cfxpreset), A/B/C/D Morph, Undo/Redo */
    bool save_preset_file(const std::string &path) const;
    bool load_preset_file(const std::string &path);
    void push_undo();
    bool undo();
    bool redo();
    void store_ab(int slot);
    void recall_ab(int slot);
    void apply_morph(float t01);

    /* Layout audit helper: returns all interactive control & knob rects for overlap verification */
    std::vector<Rect> audit_rects() const;
    int               verify_zero_overlaps() const;
};

/* Returns canonical plugin lists for Visual UI Wave 1 (23), Wave 2 (14), Wave 3 (13) -> All 50 */
const std::vector<std::string> &cfx_ui_wave1_plugin_names();
const std::vector<std::string> &cfx_ui_wave2_plugin_names();
const std::vector<std::string> &cfx_ui_wave3_plugin_names();
const std::vector<std::string> &cfx_ui_all37_plugin_names();
const std::vector<std::string> &cfx_ui_all50_plugin_names();
CfxCanvasClass classify_cfx_plugin(const std::string &name) noexcept;

} /* namespace daw::ui */

#endif /* CFX_UI_SHELL_HPP */
