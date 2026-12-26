/*
 * ChronoFX Studio Visual UI — CfxStudioWindow & 23 Interactive 60-120 FPS Canvases Implementation
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "ui/cfx_ui_shell.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace daw::ui {

namespace {
constexpr float kTwoPi = 6.28318530717958647692f;

float freq_to_x(float hz, const Rect &r) noexcept {
    const float f = std::clamp(hz, 20.0f, 20000.0f);
    const float u = std::log10(f / 20.0f) / 3.0f; /* log10(1000) == 3 */
    return r.x + u * r.w;
}

float x_to_freq(float x, const Rect &r) noexcept {
    const float u = std::clamp((x - r.x) / std::max(1.0f, r.w), 0.0f, 1.0f);
    return 20.0f * std::pow(1000.0f, u);
}

float db_to_y(float db, const Rect &r, float lo = -18.0f, float hi = 18.0f) noexcept {
    const float u = std::clamp((db - lo) / std::max(1e-3f, hi - lo), 0.0f, 1.0f);
    return r.y + (1.0f - u) * r.h;
}

float y_to_db(float y, const Rect &r, float lo = -18.0f, float hi = 18.0f) noexcept {
    const float u = 1.0f - std::clamp((y - r.y) / std::max(1.0f, r.h), 0.0f, 1.0f);
    return lo + u * (hi - lo);
}

std::string fmt_f(const char *fmt, float v) {
    char b[48];
    std::snprintf(b, sizeof(b), fmt, static_cast<double>(v));
    return b;
}
} /* namespace */

const std::vector<std::string> &cfx_ui_wave1_plugin_names() {
    static const std::vector<std::string> kWave1 = {
        /* Class A (6) */
        "ChronoQ-24", "FeedbackShield-Live", "PassiveTube-MasteringEQ",
        "Sculptor-ResonanceGuard", "AutoMatch-TonalRadarEQ", "MasterOzone-StabilizerSuite",
        /* Class B (5) */
        "UnisonStrip-British73-SSL", "APIVision-PunchStrip", "TapeMaster-OxideStuder",
        "Decapitate5-CultureTube", "SubHarmonic-BassForge",
        /* Class C (12) */
        "StageGate-DeBleed", "SplitEsser-BreathControl", "CompStress-VCAPro",
        "CompOpto-2ADual", "CompFET-76RevSuite", "VariMu-TubeMaster670",
        "Multiband-OTTImpact6", "BroadcastRider-AGC", "Automix64-DuganPro",
        "Transient-LowEndFocus", "TruePeak-MaximizerIRC5",
        /* Plus #08/#09/#12/#13/#14 -> total 23? Wait: 6 + 5 + 11 = 22! Let's check:
           Class A = 6 (#01,#02,#04,#05,#07,#41)
           Class B = 5 (#03,#06,#34,#35,#36)
           Class C = 11 (#10,#11,#15,#16,#17,#18,#19,#20,#21,#22,#40) -> + #12 HumMatrix-5060 = 23! */
        "HumMatrix-5060"
    };
    return kWave1;
}

const std::vector<std::string> &cfx_ui_wave2_plugin_names() {
    static const std::vector<std::string> kWave2 = {
        /* Class Г (4) */
        "VoicePure-RXLive", "RoomDry-DeReverb", "Plosive-RustleGuard", "DeClip-DeClickRescue",
        /* Class Д (5) */
        "VocalMantra-StageMix", "PitchLive-ZeroTune", "Harmony-MicroShift8",
        "AlterFormant-Throat", "MatrixVocoder-TalkBox32",
        /* Class Е (3) */
        "AmpForge-StageRigCapture", "Dimension-Chorus2290", "RhythmMod-Rack",
        /* Class Ж (2) */
        "R128-CodecTonalAudit", "AutoAlign-MicPhase"
    };
    return kWave2;
}

const std::vector<std::string> &cfx_ui_all37_plugin_names() {
    static const std::vector<std::string> kAll37 = [] {
        std::vector<std::string> v = cfx_ui_wave1_plugin_names();
        const auto &w2 = cfx_ui_wave2_plugin_names();
        v.insert(v.end(), w2.begin(), w2.end());
        return v;
    }();
    return kAll37;
}

CfxCanvasClass classify_cfx_plugin(const std::string &name) noexcept {
    if (name == "ChronoQ-24" || name == "HumMatrix-5060") return CfxCanvasClass::ChronoQ24;
    if (name == "FeedbackShield-Live") return CfxCanvasClass::FeedbackShield;
    if (name == "PassiveTube-MasteringEQ") return CfxCanvasClass::PassiveTubeEQ;
    if (name == "Sculptor-ResonanceGuard" || name == "AutoMatch-TonalRadarEQ" || name == "MasterOzone-StabilizerSuite") {
        return CfxCanvasClass::SculptorTonal;
    }
    if (name == "UnisonStrip-British73-SSL" || name == "APIVision-PunchStrip") return CfxCanvasClass::ConsoleStrip;
    if (name == "TapeMaster-OxideStuder") return CfxCanvasClass::TapeMasterStuder;
    if (name == "Decapitate5-CultureTube") return CfxCanvasClass::Decapitate5;
    if (name == "SubHarmonic-BassForge") return CfxCanvasClass::SubHarmonicBass;
    if (name == "Multiband-OTTImpact6" || name == "Transient-LowEndFocus") return CfxCanvasClass::MultibandOTT;
    if (name == "BroadcastRider-AGC") return CfxCanvasClass::BroadcastRider;
    if (name == "Automix64-DuganPro") return CfxCanvasClass::Automix64Radar;
    if (name == "TruePeak-MaximizerIRC5") return CfxCanvasClass::TruePeakMaximizer;
    /* Wave UI-2 (14 new specialized canvases) */
    if (name == "VoicePure-RXLive")         return CfxCanvasClass::RxSpectrogram;
    if (name == "RoomDry-DeReverb")         return CfxCanvasClass::RoomDry4Band;
    if (name == "Plosive-RustleGuard")      return CfxCanvasClass::PlosiveRustle;
    if (name == "DeClip-DeClickRescue")     return CfxCanvasClass::DeClipScope;
    if (name == "VocalMantra-StageMix")     return CfxCanvasClass::VocalMantraChain;
    if (name == "PitchLive-ZeroTune")       return CfxCanvasClass::ZeroTuneGrid;
    if (name == "Harmony-MicroShift8")      return CfxCanvasClass::ChoirStage8;
    if (name == "AlterFormant-Throat")      return CfxCanvasClass::AlterFormantXY;
    if (name == "MatrixVocoder-TalkBox32")  return CfxCanvasClass::VocoderMatrix32;
    if (name == "AmpForge-StageRigCapture") return CfxCanvasClass::AmpForgeRig;
    if (name == "Dimension-Chorus2290")     return CfxCanvasClass::DimensionChorus;
    if (name == "RhythmMod-Rack")           return CfxCanvasClass::RhythmModLeslie;
    if (name == "R128-CodecTonalAudit")     return CfxCanvasClass::R128CodecAudit;
    if (name == "AutoAlign-MicPhase")       return CfxCanvasClass::AutoAlignPhase;
    return CfxCanvasClass::CompressorCurve;
}

void CfxStudioWindow::open_plugin(const std::string &name, daw::cfx::CfxShellInstance *inst) {
    plugin_name  = name;
    instance     = inst;
    canvas_class = classify_cfx_plugin(name);
    presets      = { "Init Studio", "Broadcast Vocal", "Live Stage FOH", "Warm Mastering", "Punchy Bus" };
    preset_idx   = 0;
    undo_stack.clear();
    redo_stack.clear();
    mod_links.clear();
    editing_knob = -1;
    dragging_knob = -1;
    dragging_mod_src = -1;
    dragging_eq_node = -1;

    /* Initialize 4 default EQ bands for Class A */
    for (auto &nd : eq_nodes) nd = CfxEqNodeUi{};
    eq_nodes[0] = { true, 85.0f,   0.0f, 0.71f, 1, 0, 2, 0, false };
    eq_nodes[1] = { true, 320.0f, -1.5f, 1.40f, 0, 1, 2, 0, false };
    eq_nodes[2] = { true, 2500.0f, 1.8f, 1.20f, 0, 1, 2, 0, false };
    eq_nodes[3] = { true, 9500.0f, 2.0f, 0.80f, 3, 0, 2, 0, false };
    selected_band = 2;

    /* Initialize 4 modulation sources (Env 1/2 + LFO 1/2) */
    mod_sources[0] = { "mod.env1", "Env 1", 0, 0, 0.0f, false, 0.25f, {}, {} };
    mod_sources[1] = { "mod.env2", "Env 2", 1, 0, 0.0f, false, 0.15f, {}, {} };
    mod_sources[2] = { "mod.lfo1", "LFO 1", 2, 0, 1.5f, true,  0.50f, {}, {} };
    mod_sources[3] = { "mod.lfo2", "LFO 2", 3, 1, 0.5f, true,  0.30f, {}, {} };

    /* Build tactile rotary knobs tailored to plugin class */
    knobs.clear();
    const auto &th = cfx_theme(dark_theme);
    auto add_k = [&](const char *id, const char *en, const char *ua, uint32_t pidx,
                     float mn, float mx, float df, CfxUnit u, Color acc) {
        CfxRotaryKnob k{};
        k.id = id; k.label_en = en; k.label_ua = ua; k.param_idx = pidx;
        k.min_v = mn; k.max_v = mx; k.def_v = df; k.value = df;
        k.unit = u; k.accent = acc;
        knobs.push_back(k);
    };

    if (canvas_class == CfxCanvasClass::ChronoQ24 || canvas_class == CfxCanvasClass::FeedbackShield ||
        canvas_class == CfxCanvasClass::PassiveTubeEQ || canvas_class == CfxCanvasClass::SculptorTonal) {
        add_k("k.freq",  "Freq",      "Частота", 0u, 20.0f, 20000.0f, 2500.0f, CfxUnit::Hz, th.blue);
        add_k("k.gain",  "Gain",      "Підсил.", 1u, -18.0f, 18.0f,   0.0f,    CfxUnit::dB, th.green);
        add_k("k.q",     "Q / Slope", "Доброт.", 2u, 0.1f,  24.0f,    1.2f,    CfxUnit::Plain, th.cyan);
        add_k("k.dyn",   "Dyn Range", "Дин.діап",3u, -18.0f, 18.0f,   0.0f,    CfxUnit::dB, th.amber);
        add_k("k.drive", "ADAA Warm", "Насич.",  4u, 0.0f,  1.0f,     0.15f,   CfxUnit::Pct, th.purple);
        add_k("k.mix",   "Mix",       "Мікс",    5u, 0.0f,  1.0f,     1.0f,    CfxUnit::Pct, th.blue);
    } else if (canvas_class == CfxCanvasClass::ConsoleStrip || canvas_class == CfxCanvasClass::TapeMasterStuder ||
               canvas_class == CfxCanvasClass::Decapitate5 || canvas_class == CfxCanvasClass::SubHarmonicBass) {
        add_k("k.pre",   "Drive",     "Драйв",   0u, -6.0f, 24.0f,    6.0f,    CfxUnit::dB, th.amber);
        add_k("k.imp",   "Impedance", "Імпед.",  1u, 300.0f,1200.0f,  1200.0f, CfxUnit::Ohm, th.blue);
        add_k("k.tone",  "Tone/Bias", "Тон/Зм.", 2u, -1.0f, 1.0f,     0.0f,    CfxUnit::Plain, th.cyan);
        add_k("k.thump", "Thump/Sub", "Саб/НЧ",  3u, 20.0f, 200.0f,   60.0f,   CfxUnit::Hz, th.green);
        add_k("k.out",   "Output",    "Вихід",   4u, -18.0f, 12.0f,   0.0f,    CfxUnit::dB, th.blue);
        add_k("k.mix",   "Mix",       "Мікс",    5u, 0.0f,  1.0f,     1.0f,    CfxUnit::Pct, th.purple);
    } else {
        add_k("k.thr",   "Threshold", "Поріг",   0u, -60.0f, 0.0f,   -18.0f,   CfxUnit::dB, th.blue);
        add_k("k.rat",   "Ratio",     "Співв.",  1u, 1.0f,  20.0f,    4.0f,    CfxUnit::Ratio, th.amber);
        add_k("k.att",   "Attack",    "Атака",   2u, 0.1f,  100.0f,   8.0f,    CfxUnit::Ms, th.cyan);
        add_k("k.rel",   "Release",   "Реліз",   3u, 5.0f,  1000.0f,  120.0f,  CfxUnit::Ms, th.green);
        add_k("k.ceil",  "Ceiling",   "Стеля",   4u, -12.0f, 0.0f,   -1.0f,    CfxUnit::dB, th.red);
        add_k("k.mix",   "Mix",       "Мікс",    5u, 0.0f,  1.0f,     1.0f,    CfxUnit::Pct, th.purple);
    }

    /* Seed Wave UI-2 interactive arrays */
    for (int i = 0; i < 32; ++i) voc_mask[i] = 0.75f;
    for (int i = 0; i < 16; ++i) step_seq[i] = (i % 4 == 0) ? 0.95f : ((i % 2 == 0) ? 0.60f : 0.30f);
    for (int i = 0; i < 9; ++i) amp_geq_db[i] = 0.0f;

    /* Seed A/B/C/D snapshots */
    std::vector<float> cur;
    for (const auto &k : knobs) cur.push_back(k.value);
    for (auto &s : ab_snapshots) s = cur;

    /* Seed realistic telemetry so initial frame is alive */
    for (int i = 0; i < 64; ++i) {
        const float u = static_cast<float>(i) / 63.0f;
        telem.rta_pre[i]   = 0.25f + 0.55f * std::exp(-std::pow((u - 0.62f) * 7.0f, 2.0f));
        telem.rta_post[i]  = 0.22f + 0.35f * std::exp(-std::pow((u - 0.62f) * 7.0f, 2.0f));
        telem.mask_heat[i] = 0.70f * std::exp(-std::pow((u - 0.45f) * 9.0f, 2.0f));
    }
    for (int i = 0; i < 96; ++i) {
        telem.wave_history[i] = 0.35f + 0.30f * std::sin(static_cast<float>(i) * 0.22f);
        telem.gr_history[i]   = 0.15f + 0.20f * std::max(0.0f, std::sin(static_cast<float>(i) * 0.18f));
    }
    for (int i = 0; i < 16; ++i) telem.dugan_gains_db[i] = -3.0f - static_cast<float>(i % 4) * 2.5f;
    telem.in_rms[0] = telem.in_rms[1] = 0.55f;
    telem.out_rms[0] = telem.out_rms[1] = 0.52f;
    telem.in_peak[0] = telem.in_peak[1] = 0.72f;
    telem.out_peak[0] = telem.out_peak[1] = 0.68f;

    layout(bounds.w, bounds.h);
}

void CfxStudioWindow::layout(float w, float h) {
    bounds.w = std::max(640.0f, w);
    bounds.h = std::max(440.0f, h);
    controls.clear();

    const auto &th = cfx_theme(dark_theme);
    const float pad = 8.0f;
    const float gap = 4.0f;

    auto add_btn = [&](const std::string &id, const std::string &lbl, Kind kind, Rect r,
                       std::function<void()> act, std::function<bool()> is_act = nullptr, Color acc = {0,0,0,0}) {
        Control c{};
        c.id = id; c.label = lbl; c.kind = kind; c.rect = r;
        c.action = std::move(act); c.active = std::move(is_act); c.accent = acc; c.radius = 5.0f;
        controls.push_back(std::move(c));
    };

    /* ===================== Row 1 Header Bar (y = 8..34) ===================== */
    float x = bounds.x + pad;
    const float y1 = bounds.y + pad;
    const float h1 = 24.0f;
    auto push_r1 = [&](const std::string &id, const std::string &lbl, float bw, Kind k,
                       std::function<void()> act, std::function<bool()> is_act = nullptr, Color acc = {0,0,0,0}) {
        add_btn(id, lbl, k, { x, y1, bw, h1 }, std::move(act), std::move(is_act), acc);
        x += bw + gap;
    };

    push_r1("cfx.hdr.bypass", bypassed ? (lang_ua ? "Вимк" : "Byp") : (lang_ua ? "Актив" : "On"), 46.0f, Kind::Toggle,
            [this] { bypassed = !bypassed; layout(bounds.w, bounds.h); }, [this] { return !bypassed; }, th.green);
    push_r1("cfx.hdr.prev", "<", 22.0f, Kind::Button,
            [this] { if (!presets.empty()) { preset_idx = (preset_idx + static_cast<int>(presets.size()) - 1) % static_cast<int>(presets.size()); } layout(bounds.w, bounds.h); });
    const std::string pname = presets.empty() ? "Init" : presets[static_cast<size_t>(preset_idx) % presets.size()];
    push_r1("cfx.hdr.preset", pname, 118.0f, Kind::Field,
            [this] { if (!presets.empty()) { preset_idx = (preset_idx + 1) % static_cast<int>(presets.size()); } layout(bounds.w, bounds.h); });
    push_r1("cfx.hdr.next", ">", 22.0f, Kind::Button,
            [this] { if (!presets.empty()) { preset_idx = (preset_idx + 1) % static_cast<int>(presets.size()); } layout(bounds.w, bounds.h); });

    /* A | B | C | D + Morph */
    static const char *const kAb[4] = { "A", "B", "C", "D" };
    for (int s = 0; s < 4; ++s) {
        push_r1(std::string("cfx.hdr.ab.") + kAb[s], kAb[s], 22.0f, Kind::Segment,
                [this, s] { recall_ab(s); layout(bounds.w, bounds.h); }, [this, s] { return ab_slot == s; }, th.blue);
    }
    morph_rect = { x, y1, 64.0f, h1 };
    push_r1("cfx.hdr.morph", fmt_f("M %.0f%%", ab_morph * 100.0f), 64.0f, Kind::Chip,
            [this] { apply_morph(ab_morph >= 0.99f ? 0.0f : std::min(1.0f, ab_morph + 0.25f)); layout(bounds.w, bounds.h); });

    /* Undo / Redo */
    push_r1("cfx.hdr.undo", lang_ua ? "Наз" : "Undo", 36.0f, Kind::Button, [this] { undo(); layout(bounds.w, bounds.h); });
    push_r1("cfx.hdr.redo", lang_ua ? "Пов" : "Redo", 36.0f, Kind::Button, [this] { redo(); layout(bounds.w, bounds.h); });

    /* Pin / Compare / Fullscreen */
    push_r1("cfx.hdr.cmp", "A/B", 34.0f, Kind::Toggle,
            [this] { compare_b = !compare_b; recall_ab(compare_b ? 1 : 0); layout(bounds.w, bounds.h); }, [this] { return compare_b; }, th.amber);
    push_r1("cfx.hdr.pin", lang_ua ? "Пін" : "Pin", 34.0f, Kind::Toggle,
            [this] { pinned = !pinned; layout(bounds.w, bounds.h); }, [this] { return pinned; }, th.cyan);
    push_r1("cfx.hdr.full", fullscreen ? "1:1" : "Full", 38.0f, Kind::Toggle,
            [this] { fullscreen = !fullscreen; layout(bounds.w, bounds.h); }, [this] { return fullscreen; }, th.purple);

    /* ===================== Row 2 Studio Strip (y = 38..60) ===================== */
    x = bounds.x + pad;
    const float y2 = y1 + h1 + 5.0f;
    const float h2 = 22.0f;
    auto push_r2 = [&](const std::string &id, const std::string &lbl, float bw, Kind k,
                       std::function<void()> act, std::function<bool()> is_act = nullptr, Color acc = {0,0,0,0}) {
        add_btn(id, lbl, k, { x, y2, bw, h2 }, std::move(act), std::move(is_act), acc);
        x += bw + gap;
    };

    const char *q_lbl = (quality_prof == 0) ? "Stage 0-smp" : ((quality_prof == 1) ? "Natural" : "Mastering HQ");
    push_r2("cfx.hdr.quality", q_lbl, 88.0f, Kind::Segment,
            [this] {
                quality_prof = (quality_prof + 1) % 3;
                if (instance) instance->set_quality_profile(static_cast<CfxQualityProfile>(quality_prof));
                layout(bounds.w, bounds.h);
            }, [this] { return quality_prof == 0; }, th.green);
    push_r2("cfx.hdr.view", macro_view ? (lang_ua ? "Макро" : "Macro") : (lang_ua ? "Експерт" : "Expert"), 58.0f, Kind::Toggle,
            [this] { macro_view = !macro_view; layout(bounds.w, bounds.h); }, [this] { return macro_view; }, th.blue);
    push_r2("cfx.hdr.autogain", "LUFS AG", 58.0f, Kind::Toggle,
            [this] { auto_gain = !auto_gain; if (instance) instance->set_lufs_auto_gain(auto_gain); layout(bounds.w, bounds.h); },
            [this] { return auto_gain; }, th.amber);

    static const char *const kChModes[6] = { "Stereo", "M-S", "L-R", "5.1", "7.1.4", "AmbiX" };
    push_r2("cfx.hdr.chmode", kChModes[ch_mode % 6], 54.0f, Kind::Button,
            [this] { ch_mode = (ch_mode + 1) % 6; layout(bounds.w, bounds.h); });
    push_r2("cfx.hdr.sc", sidechain_ch == 0 ? "SC:Off" : ("SC:Ch" + std::to_string(sidechain_ch)), 58.0f, Kind::Button,
            [this] { sidechain_ch = (sidechain_ch + 1) % 17; layout(bounds.w, bounds.h); });
    push_r2("cfx.hdr.mod", lang_ua ? "Мод" : "Mod", 42.0f, Kind::Toggle,
            [this] { mod_drawer_open = !mod_drawer_open; layout(bounds.w, bounds.h); }, [this] { return mod_drawer_open; }, th.cyan);

    /* Plugin-specific action pills in Row 2 (zero overlap!) */
    if (canvas_class == CfxCanvasClass::ChronoQ24) {
        push_r2("cfx.q24.grab", "SpecGrab", 66.0f, Kind::Toggle,
                [this] { spectrum_grab_active = !spectrum_grab_active; layout(bounds.w, bounds.h); },
                [this] { return spectrum_grab_active; }, th.amber);
        push_r2("cfx.q24.solo", "BandSolo", 64.0f, Kind::Toggle,
                [this] { eq_nodes[selected_band].solo = !eq_nodes[selected_band].solo; layout(bounds.w, bounds.h); },
                [this] { return eq_nodes[selected_band].solo; }, th.cyan);
    } else if (canvas_class == CfxCanvasClass::FeedbackShield) {
        push_r2("cfx.fb.freeze", "FreezeRm", 68.0f, Kind::Toggle,
                [this] { fb_room_frozen = !fb_room_frozen; layout(bounds.w, bounds.h); },
                [this] { return fb_room_frozen; }, th.blue);
    } else if (canvas_class == CfxCanvasClass::ConsoleStrip) {
        push_r2("cfx.con.order", eq_before_dyn ? "EQ->DYN" : "DYN->EQ", 68.0f, Kind::Toggle,
                [this] { eq_before_dyn = !eq_before_dyn; layout(bounds.w, bounds.h); },
                [this] { return !eq_before_dyn; }, th.purple);
    } else if (canvas_class == CfxCanvasClass::Decapitate5) {
        static const char *const kSt[5] = { "A", "E", "N", "T", "P" };
        push_r2("cfx.dec.style", std::string("St:") + kSt[decap_style % 5], 44.0f, Kind::Button,
                [this] { decap_style = (decap_style + 1) % 5; layout(bounds.w, bounds.h); });
        push_r2("cfx.dec.punish", "PUNISH", 58.0f, Kind::Danger,
                [this] { punish_on = !punish_on; layout(bounds.w, bounds.h); }, [this] { return punish_on; }, th.red);
    } else if (canvas_class == CfxCanvasClass::TapeMasterStuder) {
        static const char *const kIps[3] = { "7.5ips", "15ips", "30ips" };
        push_r2("cfx.tape.ips", kIps[tape_ips % 3], 54.0f, Kind::Button,
                [this] { tape_ips = (tape_ips + 1) % 3; layout(bounds.w, bounds.h); });
    } else if (canvas_class == CfxCanvasClass::CompressorCurve) {
        push_r2("cfx.cmp.nuke", "NUKE", 50.0f, Kind::Danger,
                [this] { comp_nuke = !comp_nuke; layout(bounds.w, bounds.h); }, [this] { return comp_nuke; }, th.red);
    } else if (canvas_class == CfxCanvasClass::TruePeakMaximizer) {
        push_r2("cfx.tp.irc", "IRC " + std::to_string((irc_mode % 5) + 1), 54.0f, Kind::Segment,
                [this] { irc_mode = (irc_mode + 1) % 5; layout(bounds.w, bounds.h); }, nullptr, th.purple);
    } else if (canvas_class == CfxCanvasClass::VocalMantraChain) {
        push_r2("cfx.vm.blk", "Blk " + std::to_string(mantra_focus_blk + 1) + "/8", 58.0f, Kind::Segment,
                [this] { mantra_focus_blk = (mantra_focus_blk + 1) % 8; layout(bounds.w, bounds.h); }, nullptr, th.blue);
        push_r2("cfx.vm.byp", mantra_blk_on[mantra_focus_blk] ? "On" : "Off", 38.0f, Kind::Toggle,
                [this] { mantra_blk_on[mantra_focus_blk] = !mantra_blk_on[mantra_focus_blk]; layout(bounds.w, bounds.h); },
                [this] { return mantra_blk_on[mantra_focus_blk]; }, th.green);
    } else if (canvas_class == CfxCanvasClass::AlterFormantXY) {
        static const char *const kAfM[3] = { "Transp", "Quant", "Robot" };
        push_r2("cfx.af.mode", kAfM[af_mode % 3], 54.0f, Kind::Button,
                [this] { af_mode = (af_mode + 1) % 3; layout(bounds.w, bounds.h); });
        push_r2("cfx.af.link", "Link", 44.0f, Kind::Toggle,
                [this] { af_link = !af_link; layout(bounds.w, bounds.h); }, [this] { return af_link; }, th.cyan);
    } else if (canvas_class == CfxCanvasClass::VocoderMatrix32) {
        push_r2("cfx.voc.freeze", "Freeze", 60.0f, Kind::Toggle,
                [this] { voc_freeze = !voc_freeze; layout(bounds.w, bounds.h); }, [this] { return voc_freeze; }, th.cyan);
    } else if (canvas_class == CfxCanvasClass::AmpForgeRig) {
        static const char *const kSc[5] = { "Tuner", "Pedal", "Amp", "3DCab", "9-EQ" };
        push_r2("cfx.amp.scene", kSc[amp_scene % 5], 54.0f, Kind::Segment,
                [this] { amp_scene = (amp_scene + 1) % 5; layout(bounds.w, bounds.h); }, nullptr, th.amber);
        push_r2("cfx.amp.cap", amp_capture_learn ? "Learn!" : "Capt", 52.0f, Kind::Toggle,
                [this] { amp_capture_learn = !amp_capture_learn; layout(bounds.w, bounds.h); }, [this] { return amp_capture_learn; }, th.red);
    } else if (canvas_class == CfxCanvasClass::DimensionChorus) {
        for (int m = 0; m < 4; ++m) {
            push_r2("cfx.dim.m" + std::to_string(m + 1), "M" + std::to_string(m + 1), 24.0f, Kind::Toggle,
                    [this, m] { dim_mode_mask ^= static_cast<uint8_t>(1u << m); layout(bounds.w, bounds.h); },
                    [this, m] { return (dim_mode_mask & (1u << m)) != 0u; }, th.purple);
        }
    } else if (canvas_class == CfxCanvasClass::RhythmModLeslie) {
        static const char *const kLs[3] = { "Slow", "Brake", "Fast" };
        push_r2("cfx.rm.leslie", kLs[leslie_speed % 3], 56.0f, Kind::Segment,
                [this] { leslie_speed = (leslie_speed + 1) % 3; layout(bounds.w, bounds.h); }, [this] { return leslie_speed == 2; }, th.amber);
    } else if (canvas_class == CfxCanvasClass::R128CodecAudit) {
        static const char *const kCm[5] = { "Pass", "AAC128", "Opus64", "Voc32", "Delta" };
        push_r2("cfx.r128.codec", kCm[codec_audit_mode % 5], 60.0f, Kind::Segment,
                [this] {
                    int nxt = (codec_audit_mode + 1) % 5;
                    if (nxt == 4 && on_air_locked) nxt = 0; /* ON AIR protection against Delta on master bus! */
                    codec_audit_mode = nxt;
                    layout(bounds.w, bounds.h);
                }, [this] { return codec_audit_mode == 4; }, th.red);
        push_r2("cfx.r128.air", "AirLk", 46.0f, Kind::Toggle,
                [this] {
                    on_air_locked = !on_air_locked;
                    if (on_air_locked && codec_audit_mode == 4) codec_audit_mode = 0;
                    layout(bounds.w, bounds.h);
                }, [this] { return on_air_locked; }, th.red);
    } else if (canvas_class == CfxCanvasClass::AutoAlignPhase) {
        push_r2("cfx.aa.cal", align_calibrating ? "Calib" : "Align", 54.0f, Kind::Toggle,
                [this] { align_calibrating = !align_calibrating; layout(bounds.w, bounds.h); }, [this] { return align_calibrating; }, th.green);
        push_r2("cfx.aa.pol", "180°", 42.0f, Kind::Toggle,
                [this] { align_pol_invert = !align_pol_invert; layout(bounds.w, bounds.h); }, [this] { return align_pol_invert; }, th.amber);
    }

    /* ===================== Main Body Geometry (Strict Non-Overlapping Zones) ===================== */
    const float body_y = y2 + h2 + 8.0f;
    const float mod_h  = mod_drawer_open ? 62.0f : 0.0f;
    const float knob_h = 78.0f;
    const float piano_h = (canvas_class == CfxCanvasClass::ChronoQ24) ? 26.0f : 0.0f;
    const float bottom_reserve = knob_h + (mod_drawer_open ? (mod_h + 6.0f) : 0.0f) + pad;
    const float meter_w = 34.0f;

    in_meter_rect  = { bounds.x + pad, body_y, meter_w, bounds.h - (body_y - bounds.y) - bottom_reserve };
    out_meter_rect = { bounds.x + bounds.w - pad - meter_w, body_y, meter_w, in_meter_rect.h };

    const float cx = in_meter_rect.x + in_meter_rect.w + 8.0f;
    const float cw = std::max(200.0f, out_meter_rect.x - 8.0f - cx);
    const float ch_tot = std::max(110.0f, in_meter_rect.h);
    canvas_rect = { cx, body_y, cw, ch_tot - piano_h - (piano_h > 0.0f ? 4.0f : 0.0f) };
    piano_rect  = (piano_h > 0.0f) ? Rect{ cx, canvas_rect.y + canvas_rect.h + 4.0f, cw, piano_h } : Rect{};

    /* Tactile Rotary Knob Strip (below canvas, strictly separated) */
    const float ky = body_y + ch_tot + 6.0f;
    const size_t n_vis = macro_view ? std::min<size_t>(3u, knobs.size()) : knobs.size();
    const float kw_slot = (bounds.w - 2.0f * pad - static_cast<float>(std::max<size_t>(1u, n_vis) - 1u) * 8.0f) /
                          static_cast<float>(std::max<size_t>(1u, n_vis));
    for (size_t i = 0u; i < knobs.size(); ++i) {
        if (i < n_vis) {
            const float kx = bounds.x + pad + static_cast<float>(i) * (kw_slot + 8.0f);
            knobs[i].rect = { kx, ky, kw_slot, knob_h };
            knobs[i].label_rect = { kx + 4.0f, ky + knob_h - 16.0f, kw_slot - 8.0f, 15.0f };
        } else {
            knobs[i].rect = {};
            knobs[i].label_rect = {};
        }
    }

    /* Modulation Drawer (bottom strip, strictly below knobs) */
    if (mod_drawer_open) {
        const float my = ky + knob_h + 6.0f;
        mod_drawer_rect = { bounds.x + pad, my, bounds.w - 2.0f * pad, mod_h };
        const float mw = (mod_drawer_rect.w - 30.0f) * 0.25f;
        for (int s = 0; s < 4; ++s) {
            const float sx = mod_drawer_rect.x + 6.0f + static_cast<float>(s) * (mw + 6.0f);
            mod_sources[s].card_rect   = { sx, my + 5.0f, mw, mod_h - 10.0f };
            mod_sources[s].drag_handle = { sx + mw - 20.0f, my + 8.0f, 16.0f, 16.0f };
        }
    } else {
        mod_drawer_rect = {};
    }
}

void CfxStudioWindow::update_telemetry(float dt_sec, const CfxCrossTrackBus *bus) noexcept {
    /* Advance animated tape reels & LFO/Env modulators (0 heap allocations!) */
    const float ips_spd = (tape_ips == 0) ? 1.5f : ((tape_ips == 1) ? 3.0f : 6.0f);
    telem.reel_angle += ips_spd * dt_sec;
    if (telem.reel_angle >= kTwoPi) telem.reel_angle -= kTwoPi;
    const float horn_r = (leslie_speed == 2) ? 6.8f : ((leslie_speed == 1) ? 0.0f : 0.8f);
    const float drum_r = (leslie_speed == 2) ? 5.9f : ((leslie_speed == 1) ? 0.0f : 0.7f);
    leslie_horn_ang += kTwoPi * horn_r * dt_sec; if (leslie_horn_ang >= kTwoPi) leslie_horn_ang -= kTwoPi;
    leslie_drum_ang += kTwoPi * drum_r * dt_sec; if (leslie_drum_ang >= kTwoPi) leslie_drum_ang -= kTwoPi;

    for (int s = 2; s < 4; ++s) {
        mod_sources[s].live_val = 0.5f + 0.5f * std::sin(telem.reel_angle * (s == 2 ? 1.0f : 0.5f));
    }
    for (auto &k : knobs) {
        k.mod_live = 0.0f;
        if (k.mod_src >= 0 && k.mod_src < 4) {
            k.mod_live = mod_sources[k.mod_src].live_val * k.mod_depth * 0.35f;
        }
    }

    if (instance != nullptr) {
        telem.cpu_us = static_cast<float>(instance->last_process_ns()) * 0.001f;
        telem.watchdog_ok = !instance->fault_bypass_latched();
    }
    if (bus != nullptr) {
        for (int i = 0; i < 64; ++i) telem.mask_heat[i] = bus->track_spectrum_64[bus->masking_source_track & 63u][i];
        float sum_p = 0.0f;
        for (int c = 0; c < 16; ++c) sum_p += bus->automix_track_power[0][c];
        if (sum_p > 1e-6f) {
            for (int c = 0; c < 16; ++c) {
                const float g = std::max(bus->automix_track_power[0][c] / sum_p, 1e-4f);
                telem.dugan_gains_db[c] = 10.0f * std::log10(g);
            }
        }
    }
}

void CfxStudioWindow::draw(Canvas &c) {
    const auto &th = cfx_theme(dark_theme);

    /* Window frame */
    c.fill_rounded(bounds, 8.0f, th.bg_window);
    c.stroke_rounded(bounds, 8.0f, th.border, 1.2f);

    /* Draw Header Controls */
    for (const auto &ctrl : controls) {
        const bool act = ctrl.active ? ctrl.active() : false;
        Color bg = act ? ((ctrl.accent.a > 0.0f) ? ctrl.accent : th.blue) : th.bg_pill;
        if (ctrl.kind == Kind::Danger && act) bg = th.red;
        c.fill_rounded(ctrl.rect, ctrl.radius, bg);
        c.stroke_rounded(ctrl.rect, ctrl.radius, th.border, 1.0f);
        const Color fg = act ? Color{ 1.0f, 1.0f, 1.0f, 1.0f } : th.text_primary;
        c.text(ctrl.rect, ctrl.label, Font::Small, fg, Align::Center);
    }

    /* Right-aligned CPU/Watchdog status badge on Row 2 (non-overlapping) */
    const Rect cpu_r{ bounds.x + bounds.w - 118.0f, bounds.y + 37.0f, 110.0f, 22.0f };
    c.text(cpu_r, fmt_f("%.1fus ", telem.cpu_us) + (telem.watchdog_ok ? "OK" : "FAULT"),
           Font::Mono, telem.watchdog_ok ? th.green : th.red, Align::Right);

    /* Side IN / OUT Peak-Hold Meters */
    draw_cfx_level_bar(c, th, in_meter_rect,  telem.in_rms[0],  telem.in_rms[1],  telem.in_peak[0],  telem.in_peak[1],  "IN");
    draw_cfx_level_bar(c, th, out_meter_rect, telem.out_rms[0], telem.out_rms[1], telem.out_peak[0], telem.out_peak[1], "OUT");

    /* ===================== Specialized 60-120 FPS Interactive Canvas ===================== */
    c.fill_rounded(canvas_rect, 6.0f, th.bg_inset);
    c.stroke_rounded(canvas_rect, 6.0f, th.border, 1.0f);

    /* Background Grid */
    for (int g = 1; g < 6; ++g) {
        const float gx = canvas_rect.x + canvas_rect.w * (static_cast<float>(g) / 6.0f);
        c.line(gx, canvas_rect.y, gx, canvas_rect.y + canvas_rect.h, th.grid, 1.0f);
    }
    for (int g = 1; g < 4; ++g) {
        const float gy = canvas_rect.y + canvas_rect.h * (static_cast<float>(g) / 4.0f);
        c.line(canvas_rect.x, gy, canvas_rect.x + canvas_rect.w, gy, th.grid, 1.0f);
    }

    if (canvas_class == CfxCanvasClass::ChronoQ24 || canvas_class == CfxCanvasClass::FeedbackShield ||
        canvas_class == CfxCanvasClass::PassiveTubeEQ || canvas_class == CfxCanvasClass::SculptorTonal) {
        /* Pre/Post RTA + Cross-Track Masking Heatmap */
        for (int i = 0; i < 63; ++i) {
            const float x0 = canvas_rect.x + canvas_rect.w * (static_cast<float>(i) / 63.0f);
            const float x1 = canvas_rect.x + canvas_rect.w * (static_cast<float>(i + 1) / 63.0f);
            const float y0 = canvas_rect.y + canvas_rect.h * (1.0f - telem.rta_pre[i]);
            const float y1 = canvas_rect.y + canvas_rect.h * (1.0f - telem.rta_pre[i + 1]);
            c.line(x0, y0, x1, y1, { th.blue.r, th.blue.g, th.blue.b, 0.55f }, 1.5f);
            if (telem.mask_heat[i] > 0.25f) {
                c.fill({ x0, canvas_rect.y, x1 - x0, canvas_rect.h * telem.mask_heat[i] * 0.35f },
                       { th.amber.r, th.amber.g, th.amber.b, 0.22f });
            }
        }
        /* Interactive EQ Nodes (ChronoQ-24) or 16 Feedback Notches or Target Corridor */
        if (canvas_class == CfxCanvasClass::ChronoQ24) {
            for (int b = 0; b < 24; ++b) {
                if (!eq_nodes[b].enabled) continue;
                const float nx = freq_to_x(eq_nodes[b].freq_hz, canvas_rect);
                const float ny = db_to_y(eq_nodes[b].gain_db, canvas_rect);
                const Color nc = (b == selected_band) ? th.amber : th.cyan;
                c.fill_rounded({ nx - 6.0f, ny - 6.0f, 12.0f, 12.0f }, 6.0f, nc);
            }
            /* Piano Keyboard (A0..C8) */
            if (piano_rect.h > 0.0f) {
                c.fill_rounded(piano_rect, 4.0f, th.bg_panel);
                constexpr int kWhiteKeys = 52;
                const float kw = piano_rect.w / static_cast<float>(kWhiteKeys);
                for (int k = 0; k < kWhiteKeys; ++k) {
                    c.stroke({ piano_rect.x + static_cast<float>(k) * kw, piano_rect.y, kw, piano_rect.h }, th.border, 0.8f);
                }
            }
        } else if (canvas_class == CfxCanvasClass::FeedbackShield) {
            for (int m = 0; m < 16; ++m) {
                const float mx = canvas_rect.x + canvas_rect.w * (0.08f + 0.055f * static_cast<float>(m));
                c.line(mx, canvas_rect.y, mx, canvas_rect.y + canvas_rect.h, (m < 8) ? th.blue : th.amber, 1.6f);
            }
        } else if (canvas_class == CfxCanvasClass::SculptorTonal) {
            /* Green Tonal Balance Corridor */
            c.fill({ canvas_rect.x, canvas_rect.y + canvas_rect.h * 0.32f, canvas_rect.w, canvas_rect.h * 0.30f },
                   { th.green.r, th.green.g, th.green.b, 0.16f });
        }
    } else if (canvas_class == CfxCanvasClass::TapeMasterStuder) {
        /* Dual Spinning Tape Reels + Ballistic VU */
        const float r_rad = std::min(canvas_rect.w * 0.16f, canvas_rect.h * 0.36f);
        const float cy = canvas_rect.y + canvas_rect.h * 0.45f;
        for (int rl = 0; rl < 2; ++rl) {
            const float rx = canvas_rect.x + canvas_rect.w * (rl == 0 ? 0.28f : 0.72f);
            c.stroke_rounded({ rx - r_rad, cy - r_rad, r_rad * 2.0f, r_rad * 2.0f }, r_rad, th.amber, 2.0f);
            for (int sp = 0; sp < 3; ++sp) {
                const float a = telem.reel_angle + static_cast<float>(sp) * (kTwoPi / 3.0f);
                c.line(rx, cy, rx + std::cos(a) * r_rad * 0.85f, cy + std::sin(a) * r_rad * 0.85f, th.text_secondary, 2.0f);
            }
        }
        draw_cfx_vu_meter(c, th, { canvas_rect.x + canvas_rect.w * 0.40f, canvas_rect.y + canvas_rect.h * 0.56f, canvas_rect.w * 0.20f, canvas_rect.h * 0.38f },
                          telem.out_rms[0], "VU", th.amber);
    } else if (canvas_class == CfxCanvasClass::Decapitate5) {
        /* Attitude VU + H2/H3/H4 Harmonic Spectroscope */
        draw_cfx_vu_meter(c, th, { canvas_rect.x + 12.0f, canvas_rect.y + 12.0f, canvas_rect.w * 0.36f, canvas_rect.h - 24.0f },
                          punish_on ? 0.92f : 0.55f, punish_on ? "PUNISH VU" : "ATTITUDE", punish_on ? th.red : th.amber);
        for (int h = 0; h < 4; ++h) {
            const float bx = canvas_rect.x + canvas_rect.w * (0.48f + 0.11f * static_cast<float>(h));
            const float bh = (canvas_rect.h - 36.0f) * telem.harmonic_h[h];
            c.fill_rounded({ bx, canvas_rect.y + canvas_rect.h - 18.0f - bh, 26.0f, bh }, 4.0f, (h & 1) ? th.amber : th.purple);
        }
    } else if (canvas_class == CfxCanvasClass::Automix64Radar) {
        /* 64-Channel Gain-Sharing Radar + Bars */
        for (int ch = 0; ch < 16; ++ch) {
            const float bw = (canvas_rect.w - 32.0f) / 16.0f;
            const float bx = canvas_rect.x + 16.0f + static_cast<float>(ch) * bw;
            const float norm = std::clamp(1.0f + telem.dugan_gains_db[ch] / 24.0f, 0.05f, 1.0f);
            const float bh = (canvas_rect.h - 30.0f) * norm;
            c.fill_rounded({ bx + 2.0f, canvas_rect.y + canvas_rect.h - 12.0f - bh, bw - 4.0f, bh }, 3.0f, th.cyan);
        }
        c.text({ canvas_rect.x + 8.0f, canvas_rect.y + 6.0f, canvas_rect.w - 16.0f, 14.0f },
               "Automix-64 Dugan Radar | Total System Gain = 0.0 dB", Font::Bold, th.green, Align::Left);
    } else if (canvas_class == CfxCanvasClass::TruePeakMaximizer) {
        /* Scrolling Pro-L 2 Waveform + Draggable Ceiling Line + Red ISP GR Trace */
        const float cy = db_to_y(limiter_ceil_db, canvas_rect, -24.0f, 0.0f);
        c.line(canvas_rect.x, cy, canvas_rect.x + canvas_rect.w, cy, th.red, 2.0f);
        for (int i = 0; i < 95; ++i) {
            const float x0 = canvas_rect.x + canvas_rect.w * (static_cast<float>(i) / 95.0f);
            const float x1 = canvas_rect.x + canvas_rect.w * (static_cast<float>(i + 1) / 95.0f);
            const float wy = canvas_rect.y + canvas_rect.h * (1.0f - telem.wave_history[i]);
            c.line(x0, canvas_rect.y + canvas_rect.h, x0, wy, { th.blue.r, th.blue.g, th.blue.b, 0.45f }, 2.0f);
            c.line(x0, cy + telem.gr_history[i] * 40.0f, x1, cy + telem.gr_history[i + 1] * 40.0f, th.red, 1.8f);
        }
        c.text({ canvas_rect.x + 8.0f, canvas_rect.y + 6.0f, canvas_rect.w - 16.0f, 14.0f },
               fmt_f("Ceiling %.1f dBTP | LUFS %.1f", limiter_ceil_db) + fmt_f(" | TP %.1f", telem.true_peak_dbtp),
               Font::Mono, th.text_primary, Align::Left);
    } else if (canvas_class == CfxCanvasClass::RxSpectrogram) {
        const float sp_x = freq_to_x(rx_hf_split_hz, canvas_rect);
        const float nf_y = db_to_y(rx_noise_floor_db, canvas_rect, -80.0f, 0.0f);
        for (int i = 0; i < 64; ++i) {
            const float bx = canvas_rect.x + canvas_rect.w * (static_cast<float>(i) / 64.0f);
            const float bw = canvas_rect.w / 64.0f;
            const float h  = canvas_rect.h * telem.rta_pre[i];
            const Color col = (bx >= sp_x) ? Color{ th.cyan.r, th.cyan.g, th.cyan.b, 0.35f }
                                           : Color{ th.blue.r, th.blue.g, th.blue.b, 0.28f };
            c.fill({ bx, canvas_rect.y + canvas_rect.h - h, bw, h }, col);
        }
        c.line(canvas_rect.x, nf_y, canvas_rect.x + canvas_rect.w, nf_y, th.amber, 2.0f);
        c.line(sp_x, canvas_rect.y, sp_x, canvas_rect.y + canvas_rect.h, th.cyan, 2.0f);
    } else if (canvas_class == CfxCanvasClass::RoomDry4Band) {
        const float bw = (canvas_rect.w - 40.0f) * 0.25f;
        for (int b = 0; b < 4; ++b) {
            const float bx = canvas_rect.x + 8.0f + static_cast<float>(b) * (bw + 8.0f);
            const float tail_h = (canvas_rect.h - 28.0f) * (0.45f + 0.35f * (1.0f - roomdry_cut[b]));
            const float att_h  = (canvas_rect.h - 28.0f) * 0.78f;
            c.fill_rounded({ bx, canvas_rect.y + canvas_rect.h - 10.0f - tail_h, bw, tail_h }, 4.0f, { th.purple.r, th.purple.g, th.purple.b, 0.35f });
            c.fill_rounded({ bx + bw * 0.25f, canvas_rect.y + canvas_rect.h - 10.0f - att_h, bw * 0.5f, att_h }, 3.0f, th.cyan);
        }
    } else if (canvas_class == CfxCanvasClass::PlosiveRustle) {
        const float mid_x = canvas_rect.x + canvas_rect.w * 0.5f;
        c.line(mid_x, canvas_rect.y, mid_x, canvas_rect.y + canvas_rect.h, th.border, 1.5f);
        const float cut_x = canvas_rect.x + (plosive_cut_hz - 20.0f) / 120.0f * (canvas_rect.w * 0.5f);
        c.line(cut_x, canvas_rect.y, cut_x, canvas_rect.y + canvas_rect.h, th.red, 2.0f);
        for (int i = 0; i < 47; ++i) {
            const float x0 = mid_x + (canvas_rect.w * 0.5f) * (static_cast<float>(i) / 47.0f);
            const float x1 = mid_x + (canvas_rect.w * 0.5f) * (static_cast<float>(i + 1) / 47.0f);
            c.line(x0, canvas_rect.y + canvas_rect.h * (1.0f - telem.gr_history[i]),
                   x1, canvas_rect.y + canvas_rect.h * (1.0f - telem.gr_history[i + 1]), th.amber, 1.8f);
        }
    } else if (canvas_class == CfxCanvasClass::DeClipScope) {
        const float ty = canvas_rect.y + canvas_rect.h * (1.0f - declip_thresh * 0.85f);
        c.line(canvas_rect.x, ty, canvas_rect.x + canvas_rect.w, ty, th.red, 2.0f);
        for (int i = 0; i < 95; ++i) {
            const float x0 = canvas_rect.x + canvas_rect.w * (static_cast<float>(i) / 95.0f);
            const float x1 = canvas_rect.x + canvas_rect.w * (static_cast<float>(i + 1) / 95.0f);
            const float w0 = std::sin(static_cast<float>(i) * 0.14f) * 0.95f;
            const float w1 = std::sin(static_cast<float>(i + 1) * 0.14f) * 0.95f;
            const float c0 = std::clamp(w0, -declip_thresh, declip_thresh);
            const float c1 = std::clamp(w1, -declip_thresh, declip_thresh);
            const float mid_y = canvas_rect.y + canvas_rect.h * 0.55f;
            const float amp   = canvas_rect.h * 0.40f;
            c.line(x0, mid_y - c0 * amp, x1, mid_y - c1 * amp, (std::fabs(w0) > declip_thresh) ? th.red : th.blue, 2.0f);
            if (std::fabs(w0) > declip_thresh) c.line(x0, mid_y - w0 * amp, x1, mid_y - w1 * amp, th.green, 2.2f);
        }
    } else if (canvas_class == CfxCanvasClass::VocalMantraChain) {
        static const char *const kBlkNames[8] = { "Gate", "Tune", "Sculpt", "EQ", "Comp", "Sat", "Dbl", "Space" };
        const float cw = (canvas_rect.w - 54.0f) / 8.0f;
        for (int b = 0; b < 8; ++b) {
            const Rect br{ canvas_rect.x + 6.0f + static_cast<float>(b) * (cw + 6.0f), canvas_rect.y + 8.0f, cw, 34.0f };
            const bool sel = (b == mantra_focus_blk);
            c.fill_rounded(br, 5.0f, sel ? th.blue : (mantra_blk_on[b] ? th.bg_panel : th.bg_inset));
            c.stroke_rounded(br, 5.0f, sel ? th.cyan : th.border, 1.2f);
            c.text(br, kBlkNames[b], Font::Small, mantra_blk_on[b] ? th.text_primary : th.text_muted, Align::Center);
        }
    } else if (canvas_class == CfxCanvasClass::ZeroTuneGrid) {
        const float kb_w = 34.0f;
        const float kh = canvas_rect.h / 12.0f;
        static const char *const kNotes[12] = { "B", "A#", "A", "G#", "G", "F#", "F", "E", "D#", "D", "C#", "C" };
        for (int k = 0; k < 12; ++k) {
            const Rect kr{ canvas_rect.x + 2.0f, canvas_rect.y + static_cast<float>(k) * kh, kb_w, kh - 1.0f };
            c.fill_rounded(kr, 2.0f, zt_scale_mask[11 - k] ? th.blue : th.bg_panel);
            c.text(kr, kNotes[k], Font::Small, th.text_primary, Align::Center);
        }
        for (int i = 0; i < 95; ++i) {
            const float x0 = canvas_rect.x + kb_w + 6.0f + (canvas_rect.w - kb_w - 10.0f) * (static_cast<float>(i) / 95.0f);
            const float x1 = canvas_rect.x + kb_w + 6.0f + (canvas_rect.w - kb_w - 10.0f) * (static_cast<float>(i + 1) / 95.0f);
            c.line(x0, canvas_rect.y + canvas_rect.h * 0.48f, x1, canvas_rect.y + canvas_rect.h * 0.48f, th.green, 2.2f);
        }
    } else if (canvas_class == CfxCanvasClass::ChoirStage8) {
        const float cx = canvas_rect.x + canvas_rect.w * 0.5f;
        const float cy = canvas_rect.y + canvas_rect.h - 14.0f;
        const float max_r = std::min(canvas_rect.w * 0.44f, canvas_rect.h - 24.0f);
        c.stroke_rounded({ cx - max_r, cy - max_r, max_r * 2.0f, max_r * 2.0f }, max_r, th.border, 1.0f);
        for (int v = 0; v < 8; ++v) {
            const float ang = -1.5707963f + choir_pan[v] * 1.35f;
            const float rad = max_r * std::clamp(choir_gain[v], 0.2f, 1.0f);
            c.fill_rounded({ cx + std::cos(ang) * rad - 7.0f, cy + std::sin(ang) * rad - 7.0f, 14.0f, 14.0f }, 7.0f, choir_on[v] ? th.cyan : th.bg_pill);
        }
    } else if (canvas_class == CfxCanvasClass::AlterFormantXY) {
        const float tx = canvas_rect.x + canvas_rect.w * ((af_formant_st + 12.0f) / 24.0f);
        const float ty = canvas_rect.y + canvas_rect.h * (1.0f - (af_pitch_st + 12.0f) / 24.0f);
        c.line(canvas_rect.x + canvas_rect.w * 0.5f, canvas_rect.y, canvas_rect.x + canvas_rect.w * 0.5f, canvas_rect.y + canvas_rect.h, th.border, 1.2f);
        c.line(canvas_rect.x, canvas_rect.y + canvas_rect.h * 0.5f, canvas_rect.x + canvas_rect.w, canvas_rect.y + canvas_rect.h * 0.5f, th.border, 1.2f);
        c.fill_rounded({ tx - 8.0f, ty - 8.0f, 16.0f, 16.0f }, 8.0f, th.amber);
    } else if (canvas_class == CfxCanvasClass::VocoderMatrix32) {
        const float bw = (canvas_rect.w - 12.0f) / 32.0f;
        for (int b = 0; b < 32; ++b) {
            const float bx = canvas_rect.x + 6.0f + static_cast<float>(b) * bw;
            const float bh = (canvas_rect.h - 24.0f) * std::clamp(voc_mask[b], 0.05f, 1.0f);
            c.fill_rounded({ bx + 1.0f, canvas_rect.y + canvas_rect.h - 8.0f - bh, std::max(2.0f, bw - 2.0f), bh }, 2.0f, voc_freeze ? th.cyan : th.purple);
        }
    } else if (canvas_class == CfxCanvasClass::AmpForgeRig) {
        if (amp_scene == 3) {
            const float cx = canvas_rect.x + canvas_rect.w * 0.5f;
            const float cy = canvas_rect.y + canvas_rect.h * 0.52f;
            const float r_out = std::min(canvas_rect.w, canvas_rect.h) * 0.40f;
            c.stroke_rounded({ cx - r_out, cy - r_out, r_out * 2.0f, r_out * 2.0f }, r_out, th.border, 2.0f);
            const float ax = canvas_rect.x + canvas_rect.w * amp_mic_a_x;
            const float ay = canvas_rect.y + canvas_rect.h * (0.20f + 0.65f * amp_mic_a_dist);
            const float bx = canvas_rect.x + canvas_rect.w * amp_mic_b_x;
            const float by = canvas_rect.y + canvas_rect.h * (0.20f + 0.65f * amp_mic_b_dist);
            c.fill_rounded({ ax - 9.0f, ay - 9.0f, 18.0f, 18.0f }, 9.0f, th.amber);
            c.fill_rounded({ bx - 9.0f, by - 9.0f, 18.0f, 18.0f }, 9.0f, th.cyan);
        } else if (amp_scene == 4) {
            const float bw = (canvas_rect.w - 36.0f) / 9.0f;
            for (int b = 0; b < 9; ++b) {
                const float bx = canvas_rect.x + 18.0f + static_cast<float>(b) * bw;
                const float ny = db_to_y(amp_geq_db[b], canvas_rect, -12.0f, 12.0f);
                c.line(bx + bw * 0.5f, canvas_rect.y + 10.0f, bx + bw * 0.5f, canvas_rect.y + canvas_rect.h - 10.0f, th.border, 2.0f);
                c.fill_rounded({ bx + bw * 0.5f - 7.0f, ny - 5.0f, 14.0f, 10.0f }, 3.0f, th.blue);
            }
        } else if (amp_scene == 1) {
            const float pw = (canvas_rect.w - 40.0f) * 0.25f;
            for (int p = 0; p < 4; ++p) {
                const Rect pr{ canvas_rect.x + 8.0f + static_cast<float>(p) * (pw + 8.0f), canvas_rect.y + 16.0f, pw, canvas_rect.h - 32.0f };
                c.fill_rounded(pr, 6.0f, amp_pedals[p] ? th.green : th.bg_panel);
            }
        } else {
            c.text({ canvas_rect.x + 12.0f, canvas_rect.y + 12.0f, canvas_rect.w - 24.0f, 18.0f },
                   amp_capture_learn ? "AmpCapture Profiler: LEARNING..." : "ChronoSSM 16-dim Hybrid Amp | Tuner 0.0c",
                   Font::Bold, amp_capture_learn ? th.red : th.amber, Align::Center);
        }
    } else if (canvas_class == CfxCanvasClass::DimensionChorus) {
        const float cx = canvas_rect.x + canvas_rect.w * 0.5f;
        const float cy = canvas_rect.y + canvas_rect.h * 0.5f;
        const float rr = std::min(canvas_rect.w, canvas_rect.h) * 0.40f;
        c.stroke_rounded({ cx - rr, cy - rr, rr * 2.0f, rr * 2.0f }, rr, th.purple, 1.5f);
        c.line(cx - rr, cy, cx + rr, cy, th.cyan, 1.5f);
    } else if (canvas_class == CfxCanvasClass::RhythmModLeslie) {
        const float gw = canvas_rect.w * 0.64f;
        const float bw = (gw - 12.0f) / 16.0f;
        for (int s = 0; s < 16; ++s) {
            const float bx = canvas_rect.x + 6.0f + static_cast<float>(s) * bw;
            const float bh = (canvas_rect.h - 20.0f) * std::clamp(step_seq[s], 0.05f, 1.0f);
            c.fill_rounded({ bx + 1.0f, canvas_rect.y + canvas_rect.h - 8.0f - bh, std::max(2.0f, bw - 2.0f), bh }, 2.0f, th.blue);
        }
        const float lx = canvas_rect.x + gw + (canvas_rect.w - gw) * 0.5f;
        const float hy = canvas_rect.y + canvas_rect.h * 0.30f;
        const float dy = canvas_rect.y + canvas_rect.h * 0.72f;
        const float lr = std::min((canvas_rect.w - gw) * 0.34f, canvas_rect.h * 0.18f);
        c.stroke_rounded({ lx - lr, hy - lr, lr * 2.0f, lr * 2.0f }, lr, th.amber, 1.6f);
        c.line(lx, hy, lx + std::cos(leslie_horn_ang) * lr, hy + std::sin(leslie_horn_ang) * lr, th.amber, 2.2f);
        c.stroke_rounded({ lx - lr, dy - lr, lr * 2.0f, lr * 2.0f }, lr, th.cyan, 1.6f);
        c.line(lx, dy, lx + std::cos(leslie_drum_ang) * lr, dy + std::sin(leslie_drum_ang) * lr, th.cyan, 2.2f);
    } else if (canvas_class == CfxCanvasClass::R128CodecAudit) {
        for (int i = 0; i < 95; ++i) {
            const float x0 = canvas_rect.x + canvas_rect.w * 0.65f * (static_cast<float>(i) / 95.0f);
            const float x1 = canvas_rect.x + canvas_rect.w * 0.65f * (static_cast<float>(i + 1) / 95.0f);
            c.line(x0, canvas_rect.y + canvas_rect.h * (1.0f - telem.wave_history[i]),
                   x1, canvas_rect.y + canvas_rect.h * (1.0f - telem.wave_history[i + 1]), th.green, 1.6f);
        }
        const float gx = canvas_rect.x + canvas_rect.w * 0.82f;
        const float gy = canvas_rect.y + canvas_rect.h * 0.52f;
        const float gr = std::min(canvas_rect.w * 0.14f, canvas_rect.h * 0.36f);
        c.stroke_rounded({ gx - gr, gy - gr, gr * 2.0f, gr * 2.0f }, gr, th.cyan, 1.4f);
    } else if (canvas_class == CfxCanvasClass::AutoAlignPhase) {
        const float wx = canvas_rect.x + canvas_rect.w * 0.20f;
        const float wy = canvas_rect.y + canvas_rect.h * 0.55f;
        const float wr = std::min(canvas_rect.w * 0.15f, canvas_rect.h * 0.36f);
        c.stroke_rounded({ wx - wr, wy - wr, wr * 2.0f, wr * 2.0f }, wr, th.cyan, 1.8f);
        const float ang = align_phase_deg * (kTwoPi / 360.0f);
        c.line(wx, wy, wx + std::cos(ang) * wr, wy + std::sin(ang) * wr, th.amber, 2.4f);
    } else {
        /* Class C Transfer Knee Curve (Left) + Scrolling Waveform & GR Trace (Right) */
        const Rect left_r{ canvas_rect.x + 8.0f, canvas_rect.y + 8.0f, canvas_rect.w * 0.34f, canvas_rect.h - 16.0f };
        const Rect right_r{ left_r.x + left_r.w + 10.0f, canvas_rect.y + 8.0f, canvas_rect.w - left_r.w - 26.0f, canvas_rect.h - 16.0f };
        c.stroke_rounded(left_r, 4.0f, th.border, 1.0f);
        const float kx = left_r.x + left_r.w * std::clamp((comp_thresh_db + 60.0f) / 60.0f, 0.1f, 0.95f);
        const float ky = left_r.y + left_r.h * (1.0f - std::clamp((comp_thresh_db + 60.0f) / 60.0f, 0.1f, 0.95f));
        c.line(left_r.x, left_r.y + left_r.h, kx, ky, th.green, 2.0f);
        const float end_y = ky - (left_r.x + left_r.w - kx) / std::max(1.0f, comp_ratio);
        c.line(kx, ky, left_r.x + left_r.w, std::max(left_r.y, end_y), th.amber, 2.2f);
        c.fill_rounded({ kx - 5.0f, ky - 5.0f, 10.0f, 10.0f }, 5.0f, th.cyan);

        for (int i = 0; i < 95; ++i) {
            const float x0 = right_r.x + right_r.w * (static_cast<float>(i) / 95.0f);
            const float x1 = right_r.x + right_r.w * (static_cast<float>(i + 1) / 95.0f);
            c.line(x0, right_r.y + right_r.h * (1.0f - telem.wave_history[i]),
                   x1, right_r.y + right_r.h * (1.0f - telem.wave_history[i + 1]), th.blue, 1.4f);
            c.line(x0, right_r.y + telem.gr_history[i] * right_r.h * 0.6f,
                   x1, right_r.y + telem.gr_history[i + 1] * right_r.h * 0.6f, th.red, 1.8f);
        }
    }

    /* Draw Tactile Rotary Knobs */
    for (size_t i = 0u; i < knobs.size(); ++i) {
        if (knobs[i].rect.w <= 0.0f) continue;
        draw_cfx_knob(c, th, knobs[i], lang_ua, editing_knob == static_cast<int>(i), edit_buffer);
    }

    /* Draw Modulation Drawer */
    if (mod_drawer_open && mod_drawer_rect.h > 0.0f) {
        draw_cfx_mod_drawer(c, th, mod_drawer_rect, mod_sources, mod_links, knobs, dragging_mod_src, drag_last_x, drag_last_y);
    }
}

bool CfxStudioWindow::pointer_down(float x, float y, int click_count, bool shift) {
    (void)shift;
    drag_last_x = x; drag_last_y = y;

    /* 1. Header Controls */
    for (const auto &ctrl : controls) {
        if (ctrl.rect.contains(x, y)) {
            if (ctrl.id == "cfx.hdr.morph") dragging_morph = true;
            if (ctrl.action) ctrl.action();
            return true;
        }
    }

    /* 2. Modulation Drawer ⊕ Drag Handles */
    if (mod_drawer_open) {
        for (int s = 0; s < 4; ++s) {
            if (mod_sources[s].drag_handle.contains(x, y)) {
                dragging_mod_src = s;
                return true;
            }
        }
    }

    /* 3. Tactile Knobs (click numeric label -> inline edit, double-click -> reset, drag -> value) */
    for (size_t i = 0u; i < knobs.size(); ++i) {
        auto &k = knobs[i];
        if (k.label_rect.w > 0.0f && k.label_rect.contains(x, y)) {
            editing_knob = static_cast<int>(i);
            edit_buffer.clear();
            return true;
        }
        if (k.rect.w > 0.0f && k.rect.contains(x, y)) {
            editing_knob = -1;
            if (click_count >= 2) {
                push_undo();
                k.value = k.def_v;
                if (instance) instance->set_param(k.param_idx, k.value);
            } else {
                push_undo();
                dragging_knob = static_cast<int>(i);
            }
            return true;
        }
    }

    /* 4. Piano Keyboard (ChronoQ-24 note snap) */
    if (piano_rect.h > 0.0f && piano_rect.contains(x, y)) {
        const float u = std::clamp((x - piano_rect.x) / std::max(1.0f, piano_rect.w), 0.0f, 1.0f);
        const int midi = 21 + static_cast<int>(std::lround(u * 87.0f)); /* A0..C8 */
        const float hz = 440.0f * std::pow(2.0f, static_cast<float>(midi - 69) / 12.0f);
        push_undo();
        eq_nodes[selected_band].enabled = true;
        eq_nodes[selected_band].freq_hz = hz;
        if (!knobs.empty()) knobs[0].value = hz;
        return true;
    }

    /* 5. Specialized Interactive Canvas Gestures */
    if (canvas_rect.contains(x, y)) {
        if (canvas_class == CfxCanvasClass::ChronoQ24) {
            /* Hit-test existing EQ nodes */
            for (int b = 0; b < 24; ++b) {
                if (!eq_nodes[b].enabled) continue;
                const float nx = freq_to_x(eq_nodes[b].freq_hz, canvas_rect);
                const float ny = db_to_y(eq_nodes[b].gain_db, canvas_rect);
                if (std::fabs(x - nx) <= 12.0f && std::fabs(y - ny) <= 12.0f) {
                    push_undo();
                    selected_band = b;
                    dragging_eq_node = b;
                    return true;
                }
            }
            /* Spectrum Grab or Double-Click creates a new band automatically */
            if (spectrum_grab_active || click_count >= 2) {
                push_undo();
                int slot = 0;
                for (int b = 0; b < 24; ++b) { if (!eq_nodes[b].enabled) { slot = b; break; } }
                const float f = spectrum_grab_active ? grab_peak_hz : x_to_freq(x, canvas_rect);
                const float g = spectrum_grab_active ? -4.5f : y_to_db(y, canvas_rect);
                const int ftype = (f < 80.0f) ? 1 : ((f > 10000.0f) ? 3 : 0);
                eq_nodes[slot] = { true, f, g, 2.0f, ftype, spectrum_grab_active ? 1 : 0, 2, 0, false };
                selected_band = slot;
                dragging_eq_node = slot;
                if (!knobs.empty()) knobs[0].value = f;
                if (knobs.size() > 1u) knobs[1].value = g;
                return true;
            }
        } else if (canvas_class == CfxCanvasClass::TruePeakMaximizer) {
            push_undo();
            dragging_ceiling = true;
            limiter_ceil_db = std::clamp(y_to_db(y, canvas_rect, -24.0f, 0.0f), -12.0f, 0.0f);
            if (knobs.size() > 4u) knobs[4].value = limiter_ceil_db;
            return true;
        } else if (canvas_class == CfxCanvasClass::CompressorCurve) {
            push_undo();
            dragging_knee = true;
            const float u = std::clamp((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w * 0.34f), 0.0f, 1.0f);
            comp_thresh_db = -60.0f + u * 60.0f;
            if (!knobs.empty()) knobs[0].value = comp_thresh_db;
            return true;
        } else if (canvas_class == CfxCanvasClass::RxSpectrogram) {
            push_undo();
            const float sp_x = freq_to_x(rx_hf_split_hz, canvas_rect);
            if (std::fabs(x - sp_x) <= 16.0f) {
                dragging_w2_mode = 2;
                rx_hf_split_hz = std::clamp(x_to_freq(x, canvas_rect), 3200.0f, 6000.0f);
            } else {
                dragging_w2_mode = 1;
                rx_noise_floor_db = std::clamp(y_to_db(y, canvas_rect, -80.0f, 0.0f), -80.0f, -10.0f);
            }
            return true;
        } else if (canvas_class == CfxCanvasClass::DeClipScope) {
            push_undo();
            dragging_w2_mode = 3;
            declip_thresh = std::clamp((1.0f - (y - canvas_rect.y) / std::max(1.0f, canvas_rect.h)) / 0.85f, 0.2f, 0.98f);
            return true;
        } else if (canvas_class == CfxCanvasClass::VocalMantraChain) {
            const float cw = (canvas_rect.w - 54.0f) / 8.0f;
            mantra_focus_blk = std::clamp(static_cast<int>((x - (canvas_rect.x + 6.0f)) / std::max(1.0f, cw + 6.0f)), 0, 7);
            layout(bounds.w, bounds.h);
            return true;
        } else if (canvas_class == CfxCanvasClass::ZeroTuneGrid) {
            if (x <= canvas_rect.x + 38.0f) {
                const int k = std::clamp(static_cast<int>((y - canvas_rect.y) / std::max(1.0f, canvas_rect.h / 12.0f)), 0, 11);
                zt_scale_mask[11 - k] = !zt_scale_mask[11 - k];
                return true;
            }
        } else if (canvas_class == CfxCanvasClass::ChoirStage8) {
            push_undo();
            const float cx = canvas_rect.x + canvas_rect.w * 0.5f;
            const float cy = canvas_rect.y + canvas_rect.h - 14.0f;
            const float max_r = std::min(canvas_rect.w * 0.44f, canvas_rect.h - 24.0f);
            int best_v = 3;
            float best_d = 1e9f;
            for (int v = 0; v < 8; ++v) {
                const float ang = -1.5707963f + choir_pan[v] * 1.35f;
                const float rad = max_r * std::clamp(choir_gain[v], 0.2f, 1.0f);
                const float dx = x - (cx + std::cos(ang) * rad);
                const float dy = y - (cy + std::sin(ang) * rad);
                const float d  = dx * dx + dy * dy;
                if (d < best_d) { best_d = d; best_v = v; }
            }
            choir_on[best_v] = true;
            dragging_w2_mode = 4;
            dragging_w2_idx  = best_v;
            return true;
        } else if (canvas_class == CfxCanvasClass::AlterFormantXY) {
            push_undo();
            dragging_w2_mode = 5;
            af_formant_st = std::clamp(((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w)) * 24.0f - 12.0f, -12.0f, 12.0f);
            af_pitch_st   = af_link ? af_formant_st : std::clamp((1.0f - (y - canvas_rect.y) / std::max(1.0f, canvas_rect.h)) * 24.0f - 12.0f, -12.0f, 12.0f);
            return true;
        } else if (canvas_class == CfxCanvasClass::VocoderMatrix32) {
            push_undo();
            dragging_w2_mode = 6;
            const int b = std::clamp(static_cast<int>((x - (canvas_rect.x + 6.0f)) / std::max(1.0f, (canvas_rect.w - 12.0f) / 32.0f)), 0, 31);
            voc_mask[b] = std::clamp(1.0f - (y - canvas_rect.y) / std::max(1.0f, canvas_rect.h), 0.05f, 1.0f);
            return true;
        } else if (canvas_class == CfxCanvasClass::AmpForgeRig) {
            push_undo();
            if (amp_scene == 3) {
                const float ax = canvas_rect.x + canvas_rect.w * amp_mic_a_x;
                const float bx = canvas_rect.x + canvas_rect.w * amp_mic_b_x;
                dragging_w2_mode = (std::fabs(x - ax) <= std::fabs(x - bx)) ? 7 : 8;
                if (dragging_w2_mode == 7) {
                    amp_mic_a_x    = std::clamp((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w), 0.05f, 0.95f);
                    amp_mic_a_dist = std::clamp((y - canvas_rect.y) / std::max(1.0f, canvas_rect.h), 0.0f, 1.0f);
                } else {
                    amp_mic_b_x    = std::clamp((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w), 0.05f, 0.95f);
                    amp_mic_b_dist = std::clamp((y - canvas_rect.y) / std::max(1.0f, canvas_rect.h), 0.0f, 1.0f);
                }
            } else if (amp_scene == 4) {
                dragging_w2_mode = 9;
                const int b = std::clamp(static_cast<int>((x - (canvas_rect.x + 18.0f)) / std::max(1.0f, (canvas_rect.w - 36.0f) / 9.0f)), 0, 8);
                dragging_w2_idx = b;
                amp_geq_db[b] = std::clamp(y_to_db(y, canvas_rect, -12.0f, 12.0f), -12.0f, 12.0f);
            } else if (amp_scene == 1) {
                const int p = std::clamp(static_cast<int>((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w * 0.25f)), 0, 3);
                amp_pedals[p] = !amp_pedals[p];
            }
            return true;
        } else if (canvas_class == CfxCanvasClass::RhythmModLeslie) {
            const float gw = canvas_rect.w * 0.64f;
            if (x < canvas_rect.x + gw) {
                push_undo();
                dragging_w2_mode = 10;
                const int s = std::clamp(static_cast<int>((x - (canvas_rect.x + 6.0f)) / std::max(1.0f, (gw - 12.0f) / 16.0f)), 0, 15);
                step_seq[s] = std::clamp(1.0f - (y - canvas_rect.y) / std::max(1.0f, canvas_rect.h), 0.05f, 1.0f);
                return true;
            }
        } else if (canvas_class == CfxCanvasClass::AutoAlignPhase) {
            push_undo();
            dragging_w2_mode = 11;
            const float wx = canvas_rect.x + canvas_rect.w * 0.20f;
            const float wy = canvas_rect.y + canvas_rect.h * 0.55f;
            float deg = std::atan2(y - wy, x - wx) * (360.0f / kTwoPi);
            if (deg < 0.0f) deg += 360.0f;
            align_phase_deg = deg;
            return true;
        }
    }
    return false;
}

void CfxStudioWindow::pointer_move(float x, float y, bool dragging, bool shift) {
    const float dy = drag_last_y - y;
    drag_last_x = x; drag_last_y = y;
    if (!dragging) return;

    if (dragging_knob >= 0 && dragging_knob < static_cast<int>(knobs.size())) {
        auto &k = knobs[static_cast<size_t>(dragging_knob)];
        const float sens = shift ? 0.0005f : 0.005f; /* Shift = 10x fine */
        k.value = std::clamp(k.value + dy * sens * (k.max_v - k.min_v), k.min_v, k.max_v);
        if (instance) instance->set_param(k.param_idx, k.value);
    } else if (dragging_eq_node >= 0 && dragging_eq_node < 24) {
        eq_nodes[dragging_eq_node].freq_hz = x_to_freq(x, canvas_rect);
        eq_nodes[dragging_eq_node].gain_db = y_to_db(y, canvas_rect);
        if (!knobs.empty()) knobs[0].value = eq_nodes[dragging_eq_node].freq_hz;
        if (knobs.size() > 1u) knobs[1].value = eq_nodes[dragging_eq_node].gain_db;
    } else if (dragging_knee) {
        const float u = std::clamp((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w * 0.34f), 0.0f, 1.0f);
        comp_thresh_db = std::clamp(-60.0f + u * 60.0f, -60.0f, 0.0f);
        if (!knobs.empty()) knobs[0].value = comp_thresh_db;
    } else if (dragging_ceiling) {
        limiter_ceil_db = std::clamp(y_to_db(y, canvas_rect, -24.0f, 0.0f), -12.0f, 0.0f);
        if (knobs.size() > 4u) knobs[4].value = limiter_ceil_db;
    } else if (dragging_morph) {
        const float t = std::clamp((x - morph_rect.x) / std::max(1.0f, morph_rect.w), 0.0f, 1.0f);
        apply_morph(t);
    } else if (dragging_w2_mode == 1) {
        rx_noise_floor_db = std::clamp(y_to_db(y, canvas_rect, -80.0f, 0.0f), -80.0f, -10.0f);
    } else if (dragging_w2_mode == 2) {
        rx_hf_split_hz = std::clamp(x_to_freq(x, canvas_rect), 3200.0f, 6000.0f);
    } else if (dragging_w2_mode == 3) {
        declip_thresh = std::clamp((1.0f - (y - canvas_rect.y) / std::max(1.0f, canvas_rect.h)) / 0.85f, 0.2f, 0.98f);
    } else if (dragging_w2_mode == 4 && dragging_w2_idx >= 0 && dragging_w2_idx < 8) {
        const float cx = canvas_rect.x + canvas_rect.w * 0.5f;
        const float cy = canvas_rect.y + canvas_rect.h - 14.0f;
        const float max_r = std::min(canvas_rect.w * 0.44f, canvas_rect.h - 24.0f);
        choir_pan[dragging_w2_idx]  = std::clamp((x - cx) / std::max(1.0f, max_r), -1.0f, 1.0f);
        choir_gain[dragging_w2_idx] = std::clamp(std::hypot(x - cx, y - cy) / std::max(1.0f, max_r), 0.2f, 1.0f);
    } else if (dragging_w2_mode == 5) {
        af_formant_st = std::clamp(((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w)) * 24.0f - 12.0f, -12.0f, 12.0f);
        af_pitch_st   = af_link ? af_formant_st : std::clamp((1.0f - (y - canvas_rect.y) / std::max(1.0f, canvas_rect.h)) * 24.0f - 12.0f, -12.0f, 12.0f);
    } else if (dragging_w2_mode == 6) {
        const int b = std::clamp(static_cast<int>((x - (canvas_rect.x + 6.0f)) / std::max(1.0f, (canvas_rect.w - 12.0f) / 32.0f)), 0, 31);
        voc_mask[b] = std::clamp(1.0f - (y - canvas_rect.y) / std::max(1.0f, canvas_rect.h), 0.05f, 1.0f);
    } else if (dragging_w2_mode == 7) {
        amp_mic_a_x    = std::clamp((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w), 0.05f, 0.95f);
        amp_mic_a_dist = std::clamp((y - canvas_rect.y) / std::max(1.0f, canvas_rect.h), 0.0f, 1.0f);
    } else if (dragging_w2_mode == 8) {
        amp_mic_b_x    = std::clamp((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w), 0.05f, 0.95f);
        amp_mic_b_dist = std::clamp((y - canvas_rect.y) / std::max(1.0f, canvas_rect.h), 0.0f, 1.0f);
    } else if (dragging_w2_mode == 9 && dragging_w2_idx >= 0 && dragging_w2_idx < 9) {
        amp_geq_db[dragging_w2_idx] = std::clamp(y_to_db(y, canvas_rect, -12.0f, 12.0f), -12.0f, 12.0f);
    } else if (dragging_w2_mode == 10) {
        const float gw = canvas_rect.w * 0.64f;
        const int s = std::clamp(static_cast<int>((x - (canvas_rect.x + 6.0f)) / std::max(1.0f, (gw - 12.0f) / 16.0f)), 0, 15);
        step_seq[s] = std::clamp(1.0f - (y - canvas_rect.y) / std::max(1.0f, canvas_rect.h), 0.05f, 1.0f);
    } else if (dragging_w2_mode == 11) {
        const float wx = canvas_rect.x + canvas_rect.w * 0.20f;
        const float wy = canvas_rect.y + canvas_rect.h * 0.55f;
        float deg = std::atan2(y - wy, x - wx) * (360.0f / kTwoPi);
        if (deg < 0.0f) deg += 360.0f;
        align_phase_deg = deg;
    }
}

void CfxStudioWindow::pointer_up(float x, float y) {
    /* Complete Modulation Drag-and-Drop onto target knob! */
    if (dragging_mod_src >= 0 && dragging_mod_src < 4) {
        for (auto &k : knobs) {
            if (k.rect.w > 0.0f && k.rect.contains(x, y)) {
                k.mod_src   = dragging_mod_src;
                k.mod_depth = 0.45f;
                mod_links.push_back({ dragging_mod_src, k.param_idx, 0.45f });
                break;
            }
        }
    }
    dragging_knob    = -1;
    dragging_mod_src = -1;
    dragging_eq_node = -1;
    dragging_knee    = false;
    dragging_ceiling = false;
    dragging_morph   = false;
    dragging_w2_mode = 0;
}

void CfxStudioWindow::scroll(float x, float y, float dy, bool shift) {
    if (canvas_class == CfxCanvasClass::ChronoQ24 && canvas_rect.contains(x, y)) {
        eq_nodes[selected_band].q = std::clamp(eq_nodes[selected_band].q * (dy > 0.0f ? 1.15f : 0.87f), 0.1f, 24.0f);
        if (knobs.size() > 2u) knobs[2].value = eq_nodes[selected_band].q;
        return;
    }
    for (auto &k : knobs) {
        if (k.rect.w > 0.0f && k.rect.contains(x, y)) {
            const float step = (shift ? 0.005f : 0.05f) * (k.max_v - k.min_v);
            k.value = std::clamp(k.value + (dy > 0.0f ? step : -step), k.min_v, k.max_v);
            if (instance) instance->set_param(k.param_idx, k.value);
            return;
        }
    }
}

void CfxStudioWindow::key_text(const std::string &utf8) {
    if (editing_knob >= 0) edit_buffer += utf8;
}

void CfxStudioWindow::key_backspace() {
    if (editing_knob >= 0 && !edit_buffer.empty()) edit_buffer.pop_back();
}

void CfxStudioWindow::key_enter() {
    if (editing_knob >= 0 && editing_knob < static_cast<int>(knobs.size())) {
        auto &k = knobs[static_cast<size_t>(editing_knob)];
        float parsed = k.value;
        if (parse_cfx_value_text(edit_buffer, k.unit, k.min_v, k.max_v, parsed)) {
            push_undo();
            k.value = parsed;
            if (instance) instance->set_param(k.param_idx, k.value);
        }
    }
    editing_knob = -1;
    edit_buffer.clear();
}

void CfxStudioWindow::key_escape() {
    editing_knob = -1;
    edit_buffer.clear();
}

bool CfxStudioWindow::press(const std::string &id) {
    for (const auto &c : controls) {
        if (c.id == id && c.action) { c.action(); return true; }
    }
    return false;
}

void CfxStudioWindow::push_undo() {
    std::vector<float> snap;
    snap.reserve(knobs.size());
    for (const auto &k : knobs) snap.push_back(k.value);
    if (undo_stack.size() >= 64u) undo_stack.erase(undo_stack.begin());
    undo_stack.push_back(std::move(snap));
    redo_stack.clear();
}

bool CfxStudioWindow::undo() {
    if (undo_stack.empty()) return false;
    std::vector<float> cur;
    for (const auto &k : knobs) cur.push_back(k.value);
    redo_stack.push_back(std::move(cur));
    const auto prev = undo_stack.back();
    undo_stack.pop_back();
    for (size_t i = 0u; i < std::min(knobs.size(), prev.size()); ++i) {
        knobs[i].value = prev[i];
        if (instance) instance->set_param(knobs[i].param_idx, knobs[i].value);
    }
    return true;
}

bool CfxStudioWindow::redo() {
    if (redo_stack.empty()) return false;
    std::vector<float> cur;
    for (const auto &k : knobs) cur.push_back(k.value);
    undo_stack.push_back(std::move(cur));
    const auto nxt = redo_stack.back();
    redo_stack.pop_back();
    for (size_t i = 0u; i < std::min(knobs.size(), nxt.size()); ++i) {
        knobs[i].value = nxt[i];
        if (instance) instance->set_param(knobs[i].param_idx, knobs[i].value);
    }
    return true;
}

void CfxStudioWindow::store_ab(int slot) {
    if (slot < 0 || slot >= 4) return;
    ab_snapshots[static_cast<size_t>(slot)].clear();
    for (const auto &k : knobs) ab_snapshots[static_cast<size_t>(slot)].push_back(k.value);
}

void CfxStudioWindow::recall_ab(int slot) {
    if (slot < 0 || slot >= 4) return;
    ab_slot = slot;
    const auto &sn = ab_snapshots[static_cast<size_t>(slot)];
    for (size_t i = 0u; i < std::min(knobs.size(), sn.size()); ++i) {
        knobs[i].value = sn[i];
        if (instance) instance->set_param(knobs[i].param_idx, knobs[i].value);
    }
}

void CfxStudioWindow::apply_morph(float t01) {
    ab_morph = std::clamp(t01, 0.0f, 1.0f);
    const auto &sa = ab_snapshots[0];
    const auto &sb = ab_snapshots[1];
    const size_t n = std::min({ knobs.size(), sa.size(), sb.size() });
    for (size_t i = 0u; i < n; ++i) {
        knobs[i].value = sa[i] + (sb[i] - sa[i]) * ab_morph;
        if (instance) instance->set_param(knobs[i].param_idx, knobs[i].value);
    }
}

bool CfxStudioWindow::save_preset_file(const std::string &path) const {
    std::ofstream out(path, std::ios::trunc);
    if (!out) return false;
    out << "CFXPRESET1\nplugin=" << plugin_name << "\nquality=" << quality_prof << "\n";
    for (size_t i = 0u; i < knobs.size(); ++i) {
        out << "p" << i << "=" << knobs[i].value << "\n";
    }
    return true;
}

bool CfxStudioWindow::load_preset_file(const std::string &path) {
    std::ifstream in(path);
    if (!in) return false;
    std::string line;
    if (!std::getline(in, line) || line != "CFXPRESET1") return false;
    push_undo();
    while (std::getline(in, line)) {
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq);
        const std::string val = line.substr(eq + 1u);
        if (key == "quality") {
            quality_prof = std::clamp(std::atoi(val.c_str()), 0, 2);
        } else if (key.size() >= 2u && key[0] == 'p') {
            const size_t idx = static_cast<size_t>(std::atoi(key.c_str() + 1));
            if (idx < knobs.size()) {
                knobs[idx].value = std::clamp(std::strtof(val.c_str(), nullptr), knobs[idx].min_v, knobs[idx].max_v);
                if (instance) instance->set_param(knobs[idx].param_idx, knobs[idx].value);
            }
        }
    }
    return true;
}

std::vector<Rect> CfxStudioWindow::audit_rects() const {
    std::vector<Rect> rects;
    rects.reserve(controls.size() + knobs.size() + 6u);
    for (const auto &ctrl : controls) rects.push_back(ctrl.rect);
    for (const auto &k : knobs) { if (k.rect.w > 0.0f) rects.push_back(k.rect); }
    rects.push_back(canvas_rect);
    if (piano_rect.h > 0.0f) rects.push_back(piano_rect);
    rects.push_back(in_meter_rect);
    rects.push_back(out_meter_rect);
    if (mod_drawer_open && mod_drawer_rect.h > 0.0f) rects.push_back(mod_drawer_rect);
    return rects;
}

int CfxStudioWindow::verify_zero_overlaps() const {
    return count_rect_overlaps(audit_rects(), 0.5f);
}

} /* namespace daw::ui */
