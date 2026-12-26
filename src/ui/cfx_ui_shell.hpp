/*
 * ChronoFX Studio Visual UI — CfxStudioWindow + 23 Specialized 60-120 FPS Interactive Plugin Canvases
 * Supports Floating/Overlay (Pin, Compare A/B, Fullscreen, Multi-Window) & Embedded Inspector modes.
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#ifndef CFX_UI_SHELL_HPP
#define CFX_UI_SHELL_HPP

#include "cfx/cfx_host.hpp"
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
    AutoAlignPhase    = 26  /* #45 AutoAlign-MicPhase */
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

    /* Keyboard inline value entry & drag state */
    int         editing_knob = -1;
    std::string edit_buffer;
    int         dragging_knob = -1;
    int         dragging_mod_src = -1;
    int         dragging_eq_node = -1;
    bool        dragging_knee    = false;
    bool        dragging_ceiling = false;
    bool        dragging_morph   = false;
    int         dragging_w2_mode = 0; /* 1=RxFloor, 2=RxSplit, 3=DeClip, 4=Choir, 5=AF_XY, 6=VocPaint, 7=MicA, 8=MicB, 9=GEQ, 10=StepSeq, 11=PhaseWheel */
    int         dragging_w2_idx  = 0;
    float       drag_last_x = 0.0f, drag_last_y = 0.0f;

    CfxUiTelemetry telem{};

    /* Lifecycle & interaction API */
    void open_plugin(const std::string &name, daw::cfx::CfxShellInstance *inst = nullptr);
    void layout(float w, float h);
    void update_telemetry(float dt_sec, const CfxCrossTrackBus *bus = nullptr) noexcept;
    void draw(Canvas &c);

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

/* Returns canonical plugin lists for Visual UI Wave 1 (23) & Wave 2 (14 new -> 37 total) */
const std::vector<std::string> &cfx_ui_wave1_plugin_names();
const std::vector<std::string> &cfx_ui_wave2_plugin_names();
const std::vector<std::string> &cfx_ui_all37_plugin_names();
CfxCanvasClass classify_cfx_plugin(const std::string &name) noexcept;

} /* namespace daw::ui */

#endif /* CFX_UI_SHELL_HPP */
