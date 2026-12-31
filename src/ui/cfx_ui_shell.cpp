/*
 * ChronoFX Studio Visual UI — CfxStudioWindow & 23 Interactive 60-120 FPS Canvases Implementation
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "ui/cfx_ui_shell.hpp"
#include "cfx/cfx_param_catalog.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <lanvid/fs_utf8.hpp>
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

const std::vector<std::string> &cfx_ui_wave3_plugin_names() {
    static const std::vector<std::string> kWave3 = {
        /* Class З (6) */
        "VintageSpace-70s80sNow", "CapitolChambers-TrueRoom", "ConvIR-ZeroLat3D",
        "SuperCloud-ShimmerWarp", "EchoMaster30-Groove", "CrystalGrain-PitchEcho",
        /* Class И (2) */
        "StereoField-MonoSafe", "SpatialSphere-AmbiX3D",
        /* Class І (5) */
        "ChronoDrums-Studio32", "ChronoSampler-ECC", "ChronoKeys-GrandEPB3",
        "PolyWave-VASynth", "ChronoEffectRack-Stinger"
    };
    return kWave3;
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

const std::vector<std::string> &cfx_ui_all50_plugin_names() {
    static const std::vector<std::string> kAll50 = [] {
        std::vector<std::string> v = cfx_ui_all37_plugin_names();
        const auto &w3 = cfx_ui_wave3_plugin_names();
        v.insert(v.end(), w3.begin(), w3.end());
        return v;
    }();
    return kAll50;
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
    /* Wave UI-3 (13 final specialized canvases -> 50 / 50 complete) */
    if (name == "VintageSpace-70s80sNow")   return CfxCanvasClass::VintageSpace3D;
    if (name == "CapitolChambers-TrueRoom") return CfxCanvasClass::CapitolBlueprint;
    if (name == "ConvIR-ZeroLat3D")         return CfxCanvasClass::ConvIrEditor;
    if (name == "SuperCloud-ShimmerWarp")   return CfxCanvasClass::SuperCloudHalo;
    if (name == "EchoMaster30-Groove")      return CfxCanvasClass::EchoTimeline30;
    if (name == "CrystalGrain-PitchEcho")   return CfxCanvasClass::CrystalGrainCanvas;
    if (name == "StereoField-MonoSafe")     return CfxCanvasClass::StereoFan4Band;
    if (name == "SpatialSphere-AmbiX3D")    return CfxCanvasClass::SpatialDomeAmbiX;
    if (name == "ChronoDrums-Studio32")     return CfxCanvasClass::DrumMatrix16;
    if (name == "ChronoSampler-ECC")        return CfxCanvasClass::SamplerSfzEditor;
    if (name == "ChronoKeys-GrandEPB3")     return CfxCanvasClass::KeysGrandEpB3;
    if (name == "PolyWave-VASynth")         return CfxCanvasClass::PolyWaveSynth3D;
    if (name == "ChronoEffectRack-Stinger") return CfxCanvasClass::EffectRackStinger;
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

    /* Build tactile rotary knobs directly from canonical 50-plugin DSP catalog */
    knobs.clear();
    const auto &th = cfx_theme(dark_theme);
    const Color kKnobAccents[6] = { th.blue, th.green, th.cyan, th.amber, th.purple, th.red };
    if (const auto *ci = daw::cfx::cfx_catalog_info(name)) {
        const size_t max_k = std::min<size_t>(ci->params.size(), 6u);
        for (size_t i = 0u; i < max_k; ++i) {
            const auto &ps = ci->params[i];
            CfxRotaryKnob k{};
            k.id = ps.id;
            k.label_en = ps.label_en;
            k.label_ua = ps.label_ua;
            k.param_idx = ps.param_idx;
            k.min_v = ps.min_v;
            k.max_v = ps.max_v;
            k.def_v = ps.def_v;
            k.value = ps.def_v;
            switch (ps.unit) {
                case daw::cfx::CatalogUnit::Hz:    k.unit = CfxUnit::Hz;    break;
                case daw::cfx::CatalogUnit::dB:    k.unit = CfxUnit::dB;    break;
                case daw::cfx::CatalogUnit::Ms:    k.unit = CfxUnit::Ms;    break;
                case daw::cfx::CatalogUnit::Pct:   k.unit = CfxUnit::Pct;   break;
                case daw::cfx::CatalogUnit::Ratio: k.unit = CfxUnit::Ratio; break;
                case daw::cfx::CatalogUnit::Semi:  k.unit = CfxUnit::Semi;  break;
                case daw::cfx::CatalogUnit::Ohm:   k.unit = CfxUnit::Ohm;   break;
                case daw::cfx::CatalogUnit::Plain:
                default:                           k.unit = CfxUnit::Plain; break;
            }
            k.accent = kKnobAccents[i % 6u];
            if (instance != nullptr && k.param_idx < instance->num_params()) {
                k.value = std::clamp(instance->get_param(k.param_idx), k.min_v, k.max_v);
            }
            knobs.push_back(k);
        }
    }
    if (knobs.empty()) {
        CfxRotaryKnob k{};
        k.id = "k.p0"; k.label_en = "Amount"; k.label_ua = "Рівень"; k.param_idx = 0u;
        k.min_v = 0.0f; k.max_v = 1.0f; k.def_v = 0.5f; k.value = 0.5f;
        k.unit = CfxUnit::Pct; k.accent = th.blue;
        knobs.push_back(k);
    }

    /* Seed Wave UI-2 & Wave UI-3 interactive arrays */
    for (int i = 0; i < 32; ++i) voc_mask[i] = 0.75f;
    for (int i = 0; i < 16; ++i) step_seq[i] = (i % 4 == 0) ? 0.95f : ((i % 2 == 0) ? 0.60f : 0.30f);
    for (int i = 0; i < 9; ++i) amp_geq_db[i] = 0.0f;
    pending_midi_count = 0u;
    drum_last_pad = -1;
    drum_hh_choked = false;
    rack_last_stinger = -1;
    rack_fire_state = 0.0f;

    /* Seed audible defaults on bound live instrument instances so on-screen clicks sound immediately */
    if (instance != nullptr) {
        if (canvas_class == CfxCanvasClass::DrumMatrix16) {
            instance->set_param(0u, drum_bus_mix[0]); /* direct */
            instance->set_param(1u, drum_bus_mix[1]); /* oh */
            instance->set_param(2u, drum_bus_mix[2]); /* room */
            instance->set_param(3u, drum_bus_mix[3]); /* punch */
        } else if (canvas_class == CfxCanvasClass::SamplerSfzEditor) {
            instance->set_param(0u, 12000.0f); /* cutoff_hz */
            instance->set_param(1u, 0.20f);    /* res */
            instance->set_param(2u, 0.008f);   /* att_s */
            instance->set_param(3u, 0.15f);    /* rel_s */
            instance->set_param(4u, 2.0f);     /* pb_range */
        } else if (canvas_class == CfxCanvasClass::KeysGrandEpB3) {
            instance->set_param(0u, static_cast<float>(keys_engine));
            instance->set_param(1u, 0.65f);
            instance->set_param(2u, 0.25f);
            for (uint32_t d = 0u; d < 6u; ++d) instance->set_param(3u + d, keys_drawbars[d]);
        } else if (canvas_class == CfxCanvasClass::PolyWaveSynth3D) {
            instance->set_param(0u, pw_wt_morph);
            instance->set_param(1u, 8.0f);
            instance->set_param(2u, 0.25f);
            instance->set_param(3u, 120.0f + pw_cutoff_norm * 12000.0f);
            instance->set_param(4u, pw_res_norm * 0.90f);
            instance->set_param(5u, 0.005f);
            instance->set_param(6u, 0.18f);
            instance->set_param(7u, pw_arp_on ? 1.0f : 0.0f);
        } else if (canvas_class == CfxCanvasClass::EffectRackStinger) {
            instance->set_param(0u, rack_macros[0]);
            instance->set_param(1u, static_cast<float>(rack_routing));
            instance->set_param(2u, 0.0f);
            instance->set_param(3u, 0.0f);
            instance->set_param(4u, 1.0f);
            instance->set_param(5u, 1.0f);
        }
    }

    /* Seed A/B/C/D snapshots */
    std::vector<float> cur;
    for (const auto &k : knobs) cur.push_back(k.value);
    for (auto &s : ab_snapshots) s = cur;

    /* Seed honest silence telemetry until live RT audio arrives */
    telem = CfxUiTelemetry{};
    telem.cpu_us = 0.0f;
    telem.watchdog_ok = true;
    close_requested = false;
    dragging_window = false;

    layout(bounds.w, bounds.h);
}

void CfxStudioWindow::sync_eq_node_to_instance(int band) noexcept {
    if (instance == nullptr || canvas_class != CfxCanvasClass::ChronoQ24) return;
    if (band < 0 || band >= 24) return;
    const uint32_t base = 8u + static_cast<uint32_t>(band) * 9u;
    if (base + 7u >= instance->num_params()) return;
    const auto &nd = eq_nodes[static_cast<size_t>(band)];
    instance->set_param_rt(base + 0u, nd.enabled ? 1.0f : 0.0f);
    instance->set_param_rt(base + 1u, static_cast<float>(nd.type));
    instance->set_param_rt(base + 2u, nd.freq_hz);
    instance->set_param_rt(base + 3u, nd.gain_db);
    instance->set_param_rt(base + 4u, nd.q);
    instance->set_param_rt(base + 5u, static_cast<float>(nd.slope));
    instance->set_param_rt(base + 6u, static_cast<float>(nd.dyn));
    instance->set_param_rt(base + 7u, static_cast<float>(nd.ch_mode));
}

void CfxStudioWindow::apply_preset_index(int idx) {
    if (presets.empty()) return;
    preset_idx = ((idx % static_cast<int>(presets.size())) + static_cast<int>(presets.size())) % static_cast<int>(presets.size());
    push_undo();
    static const float kOffsets[5] = { 0.0f, 0.22f, -0.18f, 0.35f, -0.30f };
    const float off = kOffsets[static_cast<size_t>(preset_idx) % 5u];
    for (size_t i = 0u; i < knobs.size(); ++i) {
        auto &k = knobs[i];
        const float span = k.max_v - k.min_v;
        const float sign = ((i & 1u) == 0u) ? 1.0f : -0.75f;
        k.value = (preset_idx == 0) ? k.def_v : std::clamp(k.def_v + off * sign * span * 0.5f, k.min_v, k.max_v);
        if (instance != nullptr && k.param_idx < instance->num_params()) {
            instance->set_param(k.param_idx, k.value);
        }
    }
    if (canvas_class == CfxCanvasClass::ChronoQ24 && preset_idx > 0) {
        eq_nodes[2].enabled = true;
        eq_nodes[2].gain_db = std::clamp(off * 12.0f, -12.0f, 12.0f);
        sync_eq_node_to_instance(2);
    }
}

void CfxStudioWindow::sync_telemetry_from_rt(float in_l, float in_r, float out_l, float out_r,
                                             float gr_db, uint64_t cpu_ns, const float *rta16) noexcept {
    telem.in_peak[0]  = std::clamp(in_l,  0.0f, 1.0f);
    telem.in_peak[1]  = std::clamp(in_r,  0.0f, 1.0f);
    telem.in_rms[0]   = telem.in_rms[0]  * 0.72f + telem.in_peak[0]  * 0.28f;
    telem.in_rms[1]   = telem.in_rms[1]  * 0.72f + telem.in_peak[1]  * 0.28f;
    telem.out_peak[0] = std::clamp(out_l, 0.0f, 1.0f);
    telem.out_peak[1] = std::clamp(out_r, 0.0f, 1.0f);
    telem.out_rms[0]  = telem.out_rms[0] * 0.72f + telem.out_peak[0] * 0.28f;
    telem.out_rms[1]  = telem.out_rms[1] * 0.72f + telem.out_peak[1] * 0.28f;
    telem.cpu_us      = static_cast<float>(cpu_ns) * 0.001f;
    if (instance != nullptr) telem.watchdog_ok = !instance->fault_bypass_latched();

    const float wv = std::clamp(std::max(out_l, out_r), 0.0f, 1.0f);
    const float gr_n = std::clamp(-gr_db / 24.0f, 0.0f, 1.0f);
    for (int i = 0; i < 95; ++i) {
        telem.wave_history[i] = telem.wave_history[i + 1];
        telem.gr_history[i]   = telem.gr_history[i + 1];
    }
    telem.wave_history[95] = wv;
    telem.gr_history[95]   = gr_n;
    if (rta16 != nullptr) {
        for (int b = 0; b < 64; ++b) {
            const float v = std::clamp(rta16[b / 4], 0.0f, 1.0f);
            telem.rta_pre[b]  = telem.rta_pre[b]  * 0.65f + std::clamp(in_l * 1.4f, 0.0f, 1.0f) * 0.35f;
            telem.rta_post[b] = telem.rta_post[b] * 0.65f + v * 0.35f;
        }
    }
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
            [this] {
                bypassed = !bypassed;
                if (on_bypass_changed) on_bypass_changed(bypassed);
                layout(bounds.w, bounds.h);
            }, [this] { return !bypassed; }, th.green);
    push_r1("cfx.hdr.prev", "<", 22.0f, Kind::Button,
            [this] { apply_preset_index(preset_idx - 1); layout(bounds.w, bounds.h); });
    const std::string pname = presets.empty() ? "Init" : presets[static_cast<size_t>(preset_idx) % presets.size()];
    push_r1("cfx.hdr.preset", pname, 72.0f, Kind::Field,
            [this] { apply_preset_index(preset_idx + 1); layout(bounds.w, bounds.h); });
    push_r1("cfx.hdr.next", ">", 22.0f, Kind::Button,
            [this] { apply_preset_index(preset_idx + 1); layout(bounds.w, bounds.h); });

    /* A | B | C | D + Morph */
    static const char *const kAb[4] = { "A", "B", "C", "D" };
    for (int s = 0; s < 4; ++s) {
        push_r1(std::string("cfx.hdr.ab.") + kAb[s], kAb[s], 22.0f, Kind::Segment,
                [this, s] { recall_ab(s); layout(bounds.w, bounds.h); }, [this, s] { return ab_slot == s; }, th.blue);
    }
    morph_rect = { x, y1, 54.0f, h1 };
    push_r1("cfx.hdr.morph", fmt_f("M %.0f%%", ab_morph * 100.0f), 54.0f, Kind::Chip,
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

    /* Phase A: 3-Way DSP Placement Selector (Local PC / Stage Server 0-smp / Split-Tandem) + [×] Close */
    const char *pl_lbl = (placement_mode == CFX_PLACE_LOCAL_PC) ? "Local PC"
                       : ((placement_mode == CFX_PLACE_STAGE_SERVER_0SMP) ? "Stage 0" : "Split-HQ");
    const float close_w = 22.0f;
    const float avail_pl = bounds.x + bounds.w - pad - close_w - gap - x;
    const float pl_w = std::min(82.0f, std::max(38.0f, avail_pl));
    push_r1("cfx.hdr.placement", pl_lbl, pl_w, Kind::Segment,
            [this] {
                set_placement_mode(static_cast<CfxDspPlacement>((placement_mode + 1) % 3));
                layout(bounds.w, bounds.h);
            }, [this] { return placement_mode != CFX_PLACE_LOCAL_PC; },
            placement_mode == CFX_PLACE_SPLIT_TANDEM ? th.purple : th.cyan);
    add_btn("cfx.hdr.close", "×", Kind::Danger,
            { bounds.x + bounds.w - pad - close_w, y1, close_w, h1 },
            [this] { close_requested = true; }, nullptr, th.red);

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
    } else if (canvas_class == CfxCanvasClass::VintageSpace3D) {
        static const char *const kEra[3] = { "1970s", "1980s", "NOW3D" };
        push_r2("cfx.vs.era", kEra[vs_era % 3], 56.0f, Kind::Segment,
                [this] { vs_era = (vs_era + 1) % 3; if (instance) instance->set_param(0u, static_cast<float>(vs_era)); layout(bounds.w, bounds.h); },
                [this] { return vs_era == 2; }, th.purple);
        push_r2("cfx.vs.duck", "Duck", 46.0f, Kind::Toggle,
                [this] { vs_ducker_on = !vs_ducker_on; layout(bounds.w, bounds.h); }, [this] { return vs_ducker_on; }, th.cyan);
    } else if (canvas_class == CfxCanvasClass::CapitolBlueprint) {
        push_r2("cfx.cap.ch", "Chmb " + std::to_string((cap_chamber_idx % 4) + 1), 58.0f, Kind::Segment,
                [this] { cap_chamber_idx = (cap_chamber_idx + 1) % 4; if (instance) instance->set_param(0u, static_cast<float>(cap_chamber_idx)); layout(bounds.w, bounds.h); },
                nullptr, th.amber);
        push_r2("cfx.cap.mono", "Mono", 46.0f, Kind::Toggle,
                [this] { cap_mono_compat = !cap_mono_compat; layout(bounds.w, bounds.h); }, [this] { return cap_mono_compat; }, th.green);
    } else if (canvas_class == CfxCanvasClass::ConvIrEditor) {
        static const char *const kRom[8] = { "Arena", "Hall", "Cathd", "Studio", "Plate", "Room", "Stage", "Chmb" };
        push_r2("cfx.ir.rom", kRom[ir_rom_idx % 8], 60.0f, Kind::Segment,
                [this] { ir_rom_idx = (ir_rom_idx + 1) % 8; if (instance) instance->set_param(0u, static_cast<float>(ir_rom_idx)); layout(bounds.w, bounds.h); },
                nullptr, th.blue);
        push_r2("cfx.ir.zlat", "0-smp", 46.0f, Kind::Chip,
                [this] { ir_predelay_ms = 0.0f; layout(bounds.w, bounds.h); }, [this] { return ir_predelay_ms <= 0.1f; }, th.green);
    } else if (canvas_class == CfxCanvasClass::SuperCloudHalo) {
        push_r2("cfx.sc.freeze", "FREEZE", 60.0f, Kind::Toggle,
                [this] { cloud_freeze = !cloud_freeze; if (instance) instance->set_param(3u, cloud_freeze ? 1.0f : 0.0f); layout(bounds.w, bounds.h); },
                [this] { return cloud_freeze; }, th.cyan);
        static const char *const kSh[3] = { "+1Oct", "+5th", "-1Oct" };
        push_r2("cfx.sc.shim", kSh[cloud_shim_mode % 3], 46.0f, Kind::Segment,
                [this] { cloud_shim_mode = (cloud_shim_mode + 1) % 3; layout(bounds.w, bounds.h); }, nullptr, th.purple);
    } else if (canvas_class == CfxCanvasClass::EchoTimeline30) {
        push_r2("cfx.ec.style", "St:" + std::to_string((echo_style_idx % 30) + 1), 56.0f, Kind::Segment,
                [this] { echo_style_idx = (echo_style_idx + 1) % 30; if (instance) instance->set_param(0u, static_cast<float>(echo_style_idx)); layout(bounds.w, bounds.h); },
                nullptr, th.amber);
        push_r2("cfx.ec.sync", "Sync", 46.0f, Kind::Toggle,
                [this] { echo_sync = !echo_sync; layout(bounds.w, bounds.h); }, [this] { return echo_sync; }, th.blue);
    } else if (canvas_class == CfxCanvasClass::CrystalGrainCanvas) {
        push_r2("cfx.cg.dir", grain_reverse ? "< Rev" : "Fwd >", 56.0f, Kind::Toggle,
                [this] { grain_reverse = !grain_reverse; layout(bounds.w, bounds.h); }, [this] { return grain_reverse; }, th.purple);
        push_r2("cfx.cg.rec", "Recyc", 48.0f, Kind::Toggle,
                [this] { grain_recycle = !grain_recycle; layout(bounds.w, bounds.h); }, [this] { return grain_recycle; }, th.cyan);
    } else if (canvas_class == CfxCanvasClass::StereoFan4Band) {
        push_r2("cfx.sf.mono", "Mono0", 56.0f, Kind::Chip,
                [this] { stereo_width[0] = 0.0f; layout(bounds.w, bounds.h); }, [this] { return stereo_width[0] <= 0.01f; }, th.green);
        push_r2("cfx.sf.solo", "S-Mid", 48.0f, Kind::Toggle,
                [this] { stereo_solo_side = !stereo_solo_side; layout(bounds.w, bounds.h); }, [this] { return stereo_solo_side; }, th.amber);
    } else if (canvas_class == CfxCanvasClass::SpatialDomeAmbiX) {
        static const char *const kFmt[3] = { "7.1.4", "AmbiX", "Binau" };
        push_r2("cfx.sp.fmt", kFmt[spatial_fmt % 3], 56.0f, Kind::Segment,
                [this] { spatial_fmt = (spatial_fmt + 1) % 3; layout(bounds.w, bounds.h); }, nullptr, th.cyan);
        push_r2("cfx.sp.rst", "Cntr", 46.0f, Kind::Button,
                [this] { spatial_azim_deg = 0.0f; spatial_elev_deg = 0.0f; spatial_dist = 0.5f; layout(bounds.w, bounds.h); });
    } else if (canvas_class == CfxCanvasClass::DrumMatrix16) {
        static const char *const kKit[3] = { "Studio", "Rock", "Live" };
        push_r2("cfx.dr.kit", kKit[drum_kit_idx % 3], 56.0f, Kind::Segment,
                [this] { drum_kit_idx = (drum_kit_idx + 1) % 3; layout(bounds.w, bounds.h); }, nullptr, th.amber);
        push_r2("cfx.dr.chk", "Choke", 48.0f, Kind::Toggle,
                [this] { drum_hh_choked = true; emit_midi_note(42u, 110u, true); layout(bounds.w, bounds.h); },
                [this] { return drum_hh_choked; }, th.red);
    } else if (canvas_class == CfxCanvasClass::SamplerSfzEditor) {
        static const char *const kArt[4] = { "String", "Brass", "Choir", "Pluck" };
        push_r2("cfx.sm.art", kArt[sampler_art_idx % 4], 56.0f, Kind::Segment,
                [this] {
                    sampler_art_idx = (sampler_art_idx + 1) % 4;
                    emit_midi_note(static_cast<uint8_t>(12 + sampler_art_idx), 100u, true); /* C0..D#0 Keyswitch */
                    layout(bounds.w, bounds.h);
                }, nullptr, th.blue);
        push_r2("cfx.sm.sus", "CC64", 46.0f, Kind::Toggle,
                [this] {
                    sampler_sustain = !sampler_sustain;
                    emit_midi_cc(64u, sampler_sustain ? 127u : 0u);
                    layout(bounds.w, bounds.h);
                }, [this] { return sampler_sustain; }, th.green);
    } else if (canvas_class == CfxCanvasClass::KeysGrandEpB3) {
        static const char *const kEng[3] = { "Grand", "TineEP", "B3Org" };
        push_r2("cfx.ky.eng", kEng[keys_engine % 3], 56.0f, Kind::Segment,
                [this] {
                    keys_engine = (keys_engine + 1) % 3;
                    if (instance) instance->set_param(0u, static_cast<float>(keys_engine));
                    layout(bounds.w, bounds.h);
                }, nullptr, th.amber);
        push_r2("cfx.ky.sus", "Sust", 46.0f, Kind::Toggle,
                [this] {
                    keys_sustain = !keys_sustain;
                    emit_midi_cc(64u, keys_sustain ? 127u : 0u);
                    layout(bounds.w, bounds.h);
                }, [this] { return keys_sustain; }, th.green);
    } else if (canvas_class == CfxCanvasClass::PolyWaveSynth3D) {
        push_r2("cfx.pw.arp", "Arp16", 54.0f, Kind::Toggle,
                [this] { pw_arp_on = !pw_arp_on; layout(bounds.w, bounds.h); }, [this] { return pw_arp_on; }, th.purple);
        push_r2("cfx.pw.flt", pw_svf_mode ? "SVF" : "24dB", 48.0f, Kind::Toggle,
                [this] { pw_svf_mode = !pw_svf_mode; layout(bounds.w, bounds.h); }, [this] { return pw_svf_mode; }, th.cyan);
    } else if (canvas_class == CfxCanvasClass::EffectRackStinger) {
        static const char *const kRt[3] = { "Serial", "M-S", "3Band" };
        push_r2("cfx.rk.rt", kRt[rack_routing % 3], 54.0f, Kind::Segment,
                [this] {
                    rack_routing = (rack_routing + 1) % 3;
                    if (instance) instance->set_param(1u, static_cast<float>(rack_routing));
                    layout(bounds.w, bounds.h);
                }, nullptr, th.blue);
        push_r2("cfx.rk.fire", "STING!", 50.0f, Kind::Danger,
                [this] {
                    rack_last_stinger = (rack_last_stinger + 1) % 4;
                    rack_fire_state = 1.0f;
                    if (instance) {
                        instance->set_param(3u, static_cast<float>(rack_last_stinger));
                        instance->set_param(4u, 1.0f);
                        instance->set_param(2u, 1.0f);
                    }
                    emit_midi_note(static_cast<uint8_t>(60 + rack_last_stinger), 120u, true);
                    layout(bounds.w, bounds.h);
                }, [this] { return rack_last_stinger >= 0; }, th.red);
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
    c.push_clip(bounds);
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
    } else if (canvas_class == CfxCanvasClass::VintageSpace3D) {
        /* 3D RT60(f) Waterfall Decay Surface + Era Badge + Vocal Ducker Trace */
        const Color era_c = (vs_era == 0) ? th.amber : ((vs_era == 1) ? th.cyan : th.purple);
        for (int row = 0; row < 6; ++row) {
            const float ry = canvas_rect.y + 18.0f + static_cast<float>(row) * ((canvas_rect.h - 32.0f) / 6.0f);
            const float att = 1.0f - static_cast<float>(row) * 0.14f;
            for (int seg = 0; seg < 3; ++seg) {
                const float x0 = canvas_rect.x + 12.0f + static_cast<float>(seg) * ((canvas_rect.w - 24.0f) / 3.0f);
                const float x1 = x0 + (canvas_rect.w - 24.0f) / 3.0f;
                const float h0 = 18.0f * vs_damp[seg] * att;
                const float h1 = 18.0f * vs_damp[std::min(2, seg + 1)] * att;
                c.line(x0, ry - h0, x1, ry - h1, era_c, 2.0f);
            }
        }
        if (vs_ducker_on) {
            c.line(canvas_rect.x + 10.0f, canvas_rect.y + 14.0f, canvas_rect.x + canvas_rect.w - 10.0f, canvas_rect.y + 20.0f, th.green, 1.5f);
        }
        c.text({ canvas_rect.x + 8.0f, canvas_rect.y + 4.0f, canvas_rect.w - 16.0f, 14.0f },
               fmt_f("RT60 %.1fs | Damp L/M/H", vs_decay_s), Font::Mono, th.text_primary, Align::Left);
    } else if (canvas_class == CfxCanvasClass::CapitolBlueprint) {
        /* Top-Down Trapezoidal Chamber Blueprint + Draggable Stereo Mic Pair + Early Reflection Rays */
        const float x0 = canvas_rect.x + 18.0f, x1 = canvas_rect.x + canvas_rect.w - 18.0f;
        const float y0 = canvas_rect.y + 14.0f, y1 = canvas_rect.y + canvas_rect.h - 14.0f;
        c.line(x0, y0 + 10.0f, x1, y0, th.border, 2.0f);
        c.line(x1, y0, x1 - 12.0f, y1, th.border, 2.0f);
        c.line(x1 - 12.0f, y1, x0, y1 - 8.0f, th.border, 2.0f);
        c.line(x0, y1 - 8.0f, x0, y0 + 10.0f, th.border, 2.0f);
        const float spk_x = x0 + 20.0f, spk_y = (y0 + y1) * 0.5f;
        c.fill_rounded({ spk_x - 8.0f, spk_y - 12.0f, 16.0f, 24.0f }, 3.0f, th.amber);
        const float mx = x0 + 36.0f + (x1 - x0 - 60.0f) * cap_mic_dist;
        const float msep = 12.0f + cap_mic_angle * 26.0f;
        c.line(spk_x, spk_y, mx, spk_y - msep, { th.cyan.r, th.cyan.g, th.cyan.b, 0.5f }, 1.2f);
        c.line(spk_x, spk_y, mx, spk_y + msep, { th.cyan.r, th.cyan.g, th.cyan.b, 0.5f }, 1.2f);
        c.fill_rounded({ mx - 6.0f, spk_y - msep - 6.0f, 12.0f, 12.0f }, 6.0f, th.cyan);
        c.fill_rounded({ mx - 6.0f, spk_y + msep - 6.0f, 12.0f, 12.0f }, 6.0f, th.cyan);
    } else if (canvas_class == CfxCanvasClass::ConvIrEditor) {
        /* True-Stereo IR Waveform & Decay Envelope + 0-smp Direct FIR Head */
        const float mid_y = canvas_rect.y + canvas_rect.h * 0.55f;
        const float pre_x = canvas_rect.x + 10.0f + std::clamp(ir_predelay_ms / 200.0f, 0.0f, 0.35f) * canvas_rect.w;
        c.line(pre_x, canvas_rect.y + 8.0f, pre_x, canvas_rect.y + canvas_rect.h - 8.0f, th.amber, 2.0f);
        for (int i = 0; i < 64; ++i) {
            const float u = static_cast<float>(i) / 63.0f;
            const float bx = pre_x + u * (canvas_rect.x + canvas_rect.w - 10.0f - pre_x);
            const float env = std::exp(-u * (4.0f / std::max(0.5f, ir_stretch_pct * 0.01f)));
            const float amp = (canvas_rect.h * 0.38f) * env;
            c.line(bx, mid_y - amp, bx, mid_y + amp, th.blue, 2.0f);
        }
        c.text({ canvas_rect.x + 8.0f, canvas_rect.y + 4.0f, canvas_rect.w - 16.0f, 14.0f },
               fmt_f("0-smp Direct FIR Head | Stretch %.0f%%", ir_stretch_pct), Font::Mono, th.green, Align::Left);
    } else if (canvas_class == CfxCanvasClass::SuperCloudHalo) {
        /* Radial Warp Cloud & Shimmer Halo + Infinite Pad Freeze */
        const float cx = canvas_rect.x + canvas_rect.w * 0.5f;
        const float cy = canvas_rect.y + canvas_rect.h * 0.52f;
        const float max_r = std::min(canvas_rect.w, canvas_rect.h) * 0.42f;
        for (int r = 1; r <= 4; ++r) {
            const float rr = max_r * (0.25f * static_cast<float>(r)) * (0.75f + 0.25f * cloud_warp);
            c.stroke_rounded({ cx - rr, cy - rr, rr * 2.0f, rr * 2.0f }, rr, cloud_freeze ? th.cyan : th.purple, 1.8f);
        }
        c.fill_rounded({ cx - 10.0f, cy - 10.0f, 20.0f, 20.0f }, 10.0f, cloud_freeze ? th.cyan : th.amber);
    } else if (canvas_class == CfxCanvasClass::EchoTimeline30) {
        /* Multi-Tap Groove Echo Timeline (L/R bars shifting with Swing % & Feel Rush/Drag) */
        const float feel_off = (echo_feel_ms / 30.0f) * 14.0f;
        for (int t = 0; t < 8; ++t) {
            const float swing_off = (t & 1) ? (echo_swing_pct * 0.25f) : 0.0f;
            const float tx = canvas_rect.x + 16.0f + static_cast<float>(t) * ((canvas_rect.w - 40.0f) / 8.0f) + swing_off + feel_off;
            const float th_bar = (canvas_rect.h - 28.0f) * std::pow(0.84f, static_cast<float>(t));
            c.fill_rounded({ tx, canvas_rect.y + canvas_rect.h - 10.0f - th_bar, 10.0f, th_bar }, 3.0f, (t & 1) ? th.cyan : th.amber);
        }
    } else if (canvas_class == CfxCanvasClass::CrystalGrainCanvas) {
        /* Reverse Grain & Pitch Splice Canvas (Hann windows + Forward/Reverse arrows) */
        const float g_w = std::clamp(grain_size_ms / 400.0f, 0.12f, 0.45f) * canvas_rect.w;
        for (int g = 0; g < 4; ++g) {
            const float gx = canvas_rect.x + 12.0f + static_cast<float>(g) * (canvas_rect.w * 0.22f);
            const float gh = canvas_rect.h * (0.35f + 0.12f * static_cast<float>(g));
            c.stroke_rounded({ gx, canvas_rect.y + canvas_rect.h - 10.0f - gh, g_w, gh }, 8.0f, grain_reverse ? th.purple : th.cyan, 1.8f);
        }
        c.text({ canvas_rect.x + 8.0f, canvas_rect.y + 4.0f, canvas_rect.w - 16.0f, 14.0f },
               fmt_f("Grain %.0fms | Pitch %+.0fst", grain_size_ms) + (grain_reverse ? " <REV" : " FWD>"),
               Font::Mono, th.text_primary, Align::Left);
    } else if (canvas_class == CfxCanvasClass::StereoFan4Band) {
        /* 4-Band Polar Stereo Fan + Center/Sides + MonoSafe Sum Error 0.00 dB */
        const float cx = canvas_rect.x + canvas_rect.w * 0.5f;
        const float cy = canvas_rect.y + canvas_rect.h - 16.0f;
        const float max_r = std::min(canvas_rect.w * 0.44f, canvas_rect.h - 26.0f);
        const Color cols[4] = { th.green, th.blue, th.cyan, th.purple };
        for (int b = 0; b < 4; ++b) {
            const float r = max_r * (0.32f + 0.22f * static_cast<float>(b));
            const float half_ang = std::clamp(stereo_width[b], 0.0f, 2.0f) * 0.65f;
            const float lx = cx + std::cos(-1.5707963f - half_ang) * r;
            const float ly = cy + std::sin(-1.5707963f - half_ang) * r;
            const float rx = cx + std::cos(-1.5707963f + half_ang) * r;
            const float ry = cy + std::sin(-1.5707963f + half_ang) * r;
            c.line(cx, cy, lx, ly, cols[b], 2.0f);
            c.line(cx, cy, rx, ry, cols[b], 2.0f);
            c.line(lx, ly, rx, ry, cols[b], 2.4f);
        }
        c.text({ canvas_rect.x + 8.0f, canvas_rect.y + 4.0f, canvas_rect.w - 16.0f, 14.0f },
               "MonoSafe Sum Error: 0.00 dB", Font::Bold, th.green, Align::Right);
    } else if (canvas_class == CfxCanvasClass::SpatialDomeAmbiX) {
        /* 3D Immersive Sphere & AmbiX Radar (Azimuth/Elevation/Distance + W,Y,Z,X vectors) */
        const float cx = canvas_rect.x + canvas_rect.w * 0.5f;
        const float cy = canvas_rect.y + canvas_rect.h * 0.52f;
        const float rr = std::min(canvas_rect.w, canvas_rect.h) * 0.42f;
        c.stroke_rounded({ cx - rr, cy - rr, rr * 2.0f, rr * 2.0f }, rr, th.border, 1.5f);
        c.line(cx - rr, cy, cx + rr, cy, th.grid, 1.0f);
        c.line(cx, cy - rr, cx, cy + rr, th.grid, 1.0f);
        const float az_rad = spatial_azim_deg * (kTwoPi / 360.0f);
        const float el_scale = std::cos(spatial_elev_deg * (kTwoPi / 360.0f));
        const float sx = cx + std::sin(az_rad) * rr * spatial_dist * el_scale;
        const float sy = cy - std::cos(az_rad) * rr * spatial_dist * el_scale;
        c.line(cx, cy, sx, sy, th.cyan, 2.0f);
        c.fill_rounded({ sx - 8.0f, sy - 8.0f, 16.0f, 16.0f }, 8.0f, th.amber);
        c.text({ canvas_rect.x + 8.0f, canvas_rect.y + 4.0f, canvas_rect.w - 16.0f, 14.0f },
               fmt_f("Az %+.0f  El %+.0f | AmbiX W/Y/Z/X", spatial_azim_deg), Font::Mono, th.cyan, Align::Left);
    } else if (canvas_class == CfxCanvasClass::DrumMatrix16) {
        /* 16-Pad Velocity-Sensitive Drum Matrix (Left 72%) + Room Bus Mixer (Right 28%) */
        const float mw = canvas_rect.w * 0.72f;
        const float pw = (mw - 20.0f) * 0.25f;
        const float ph = (canvas_rect.h - 20.0f) * 0.25f;
        static const char *const kPads[16] = {
            "Kick", "Snare", "Rim", "Clap", "ClHH", "PdHH", "OpHH", "TomL",
            "TomM", "TomH", "Crsh1", "Crsh2", "Ride", "Bell", "Perc1", "Perc2"
        };
        for (int p = 0; p < 16; ++p) {
            const int r = p / 4, col = p % 4;
            const Rect pr{ canvas_rect.x + 6.0f + static_cast<float>(col) * (pw + 3.0f),
                           canvas_rect.y + 6.0f + static_cast<float>(r) * (ph + 3.0f), pw, ph };
            const bool hit = (p == drum_last_pad);
            c.fill_rounded(pr, 4.0f, hit ? th.amber : th.bg_panel);
            c.stroke_rounded(pr, 4.0f, (p == 4 || p == 6) ? th.cyan : th.border, 1.0f);
            c.text(pr, kPads[p], Font::Small, hit ? Color{ 1, 1, 1, 1 } : th.text_primary, Align::Center);
        }
        /* Right Room Bus Mixer (Direct / OH / Room / Bus Punch) */
        const float rx = canvas_rect.x + mw + 6.0f;
        const float fw = (canvas_rect.w - mw - 18.0f) * 0.25f;
        for (int f = 0; f < 4; ++f) {
            const float fx = rx + static_cast<float>(f) * (fw + 2.0f);
            const float fh = (canvas_rect.h - 20.0f) * std::clamp(drum_bus_mix[f], 0.05f, 1.0f);
            c.fill_rounded({ fx, canvas_rect.y + canvas_rect.h - 10.0f - fh, fw, fh }, 3.0f, th.blue);
        }
    } else if (canvas_class == CfxCanvasClass::SamplerSfzEditor) {
        /* Top 62%: Sample Waveform + Loop Start/End Markers; Bottom 38%: Keyswitches C0..D#0 + Playable Keys */
        const float wf_h = canvas_rect.h * 0.60f;
        const float ls_x = canvas_rect.x + canvas_rect.w * sampler_loop_s;
        const float le_x = canvas_rect.x + canvas_rect.w * sampler_loop_e;
        c.fill({ ls_x, canvas_rect.y + 4.0f, std::max(4.0f, le_x - ls_x), wf_h - 8.0f }, { th.cyan.r, th.cyan.g, th.cyan.b, 0.18f });
        c.line(ls_x, canvas_rect.y + 4.0f, ls_x, canvas_rect.y + wf_h, th.green, 2.0f);
        c.line(le_x, canvas_rect.y + 4.0f, le_x, canvas_rect.y + wf_h, th.amber, 2.0f);
        /* Bottom playable keyboard + 4 Keyswitches */
        const float ky = canvas_rect.y + wf_h + 6.0f;
        const float kh = canvas_rect.h - wf_h - 10.0f;
        const float kw = (canvas_rect.w - 12.0f) / 16.0f;
        for (int k = 0; k < 16; ++k) {
            const Rect kr{ canvas_rect.x + 6.0f + static_cast<float>(k) * kw, ky, kw - 1.5f, kh };
            const bool is_ks = (k < 4);
            const Color kc = is_ks ? ((k == sampler_art_idx) ? th.amber : th.purple) : th.bg_panel;
            c.fill_rounded(kr, 2.0f, kc);
            c.stroke_rounded(kr, 2.0f, th.border, 0.8f);
        }
    } else if (canvas_class == CfxCanvasClass::KeysGrandEpB3) {
        /* Top 62%: Deck View (9 Draggable B3 Drawbars / Grand Soundboard / Tine EP) + Bottom 38%: Playable Keyboard */
        const float top_h = canvas_rect.h * 0.60f;
        if (keys_engine == 2) {
            /* 9 Hammond B3 Sliding Drawbars 0..8 */
            const float dw = (canvas_rect.w - 24.0f) / 9.0f;
            for (int d = 0; d < 9; ++d) {
                const float dx = canvas_rect.x + 12.0f + static_cast<float>(d) * dw;
                const float dh = (top_h - 12.0f) * std::clamp(keys_drawbars[d], 0.08f, 1.0f);
                const Color dc = (d < 2) ? th.amber : ((d == 2 || d == 3 || d == 5 || d == 8) ? th.text_primary : th.text_secondary);
                c.fill_rounded({ dx + 3.0f, canvas_rect.y + 6.0f, dw - 6.0f, dh }, 3.0f, dc);
            }
        } else {
            c.text({ canvas_rect.x + 10.0f, canvas_rect.y + 10.0f, canvas_rect.w - 20.0f, 18.0f },
                   (keys_engine == 0) ? "Concert Grand — Sympathetic String Resonance"
                                      : "Tine & Reed EP — ADAA Bark + Stereo Tremolo",
                   Font::Bold, th.amber, Align::Center);
        }
        /* Playable Keyboard (24 visible keys C3..B4 mapped across 88-key range) */
        const float ky = canvas_rect.y + top_h + 6.0f;
        const float kh = canvas_rect.h - top_h - 10.0f;
        const float kw = (canvas_rect.w - 12.0f) / 24.0f;
        for (int k = 0; k < 24; ++k) {
            const Rect kr{ canvas_rect.x + 6.0f + static_cast<float>(k) * kw, ky, kw - 1.0f, kh };
            const bool active_k = (48 + k == keys_last_note);
            c.fill_rounded(kr, 2.0f, active_k ? th.cyan : th.bg_panel);
            c.stroke_rounded(kr, 2.0f, th.border, 0.8f);
        }
    } else if (canvas_class == CfxCanvasClass::PolyWaveSynth3D) {
        /* Top 62%: Left = 3D Wavetable Stack, Mid = Cutoff x Res ZDF Pad, Right = ADSR; Bottom 38%: Keyboard */
        const float top_h = canvas_rect.h * 0.60f;
        const float third = (canvas_rect.w - 24.0f) / 3.0f;
        /* 3D Wavetable Stack */
        for (int w = 0; w < 4; ++w) {
            const float wy = canvas_rect.y + 12.0f + static_cast<float>(w) * ((top_h - 20.0f) / 4.0f);
            c.line(canvas_rect.x + 8.0f, wy, canvas_rect.x + third, wy - 6.0f * pw_wt_morph, th.purple, 1.8f);
        }
        /* ZDF Filter Cutoff x Res Draggable Point */
        const float fx = canvas_rect.x + third + 12.0f + third * pw_cutoff_norm;
        const float fy = canvas_rect.y + 8.0f + (top_h - 16.0f) * (1.0f - pw_res_norm);
        c.fill_rounded({ fx - 6.0f, fy - 6.0f, 12.0f, 12.0f }, 6.0f, th.cyan);
        /* ADSR Curve */
        const float ax0 = canvas_rect.x + 2.0f * third + 16.0f;
        const float ax1 = ax0 + third * pw_adsr[0] * 0.4f;
        const float ax2 = ax1 + third * pw_adsr[1] * 0.4f;
        const float ax3 = ax0 + third - 8.0f;
        c.line(ax0, canvas_rect.y + top_h - 6.0f, ax1, canvas_rect.y + 10.0f, th.green, 2.0f);
        c.line(ax1, canvas_rect.y + 10.0f, ax2, canvas_rect.y + top_h * (1.0f - pw_adsr[2]), th.green, 2.0f);
        c.line(ax2, canvas_rect.y + top_h * (1.0f - pw_adsr[2]), ax3, canvas_rect.y + top_h - 6.0f, th.green, 2.0f);
        /* Bottom playable keyboard */
        const float ky = canvas_rect.y + top_h + 6.0f;
        const float kh = canvas_rect.h - top_h - 10.0f;
        const float kw = (canvas_rect.w - 12.0f) / 16.0f;
        for (int k = 0; k < 16; ++k) {
            const Rect kr{ canvas_rect.x + 6.0f + static_cast<float>(k) * kw, ky, kw - 1.5f, kh };
            c.fill_rounded(kr, 2.0f, th.bg_panel);
            c.stroke_rounded(kr, 2.0f, th.border, 0.8f);
        }
    } else if (canvas_class == CfxCanvasClass::EffectRackStinger) {
        /* Top 50%: 8 Live Macro Bars; Bottom 50%: 4 Broadcast Stinger Launchpad Pads */
        const float top_h = canvas_rect.h * 0.48f;
        const float mw = (canvas_rect.w - 20.0f) / 8.0f;
        for (int m = 0; m < 8; ++m) {
            const float mx = canvas_rect.x + 10.0f + static_cast<float>(m) * mw;
            const float mh = (top_h - 12.0f) * std::clamp(rack_macros[m], 0.05f, 1.0f);
            c.fill_rounded({ mx + 2.0f, canvas_rect.y + top_h - 4.0f - mh, mw - 4.0f, mh }, 3.0f, th.cyan);
        }
        static const char *const kStings[4] = { "Sub-Drop", "Tension Riser", "Whoosh", "Broadcast Chime" };
        const float sy = canvas_rect.y + top_h + 8.0f;
        const float sh = canvas_rect.h - top_h - 14.0f;
        const float sw = (canvas_rect.w - 24.0f) * 0.25f;
        for (int s = 0; s < 4; ++s) {
            const Rect sr{ canvas_rect.x + 6.0f + static_cast<float>(s) * (sw + 4.0f), sy, sw, sh };
            const bool fired = (s == rack_last_stinger);
            c.fill_rounded(sr, 6.0f, fired ? th.red : th.bg_panel);
            c.stroke_rounded(sr, 6.0f, fired ? th.amber : th.border, 1.2f);
            c.text(sr, kStings[s], Font::Small, fired ? Color{ 1, 1, 1, 1 } : th.text_primary, Align::Center);
        }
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
    c.pop_clip();
}

bool CfxStudioWindow::pointer_down(float x, float y, int click_count, bool shift) {
    (void)shift;
    drag_last_x = x; drag_last_y = y;

    /* 1. Header Controls + Title-Bar Window Drag */
    for (const auto &ctrl : controls) {
        if (ctrl.rect.contains(x, y)) {
            if (ctrl.id == "cfx.hdr.morph") dragging_morph = true;
            if (ctrl.action) ctrl.action();
            return true;
        }
    }
    if (y >= bounds.y && y <= bounds.y + 36.0f && bounds.contains(x, y)) {
        dragging_window = true;
        return true;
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
        } else if (canvas_class == CfxCanvasClass::VintageSpace3D) {
            push_undo();
            dragging_w2_mode = 20;
            const int seg = std::clamp(static_cast<int>((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w / 3.0f)), 0, 2);
            dragging_w2_idx = seg;
            vs_damp[seg] = std::clamp(1.0f - (y - canvas_rect.y) / std::max(1.0f, canvas_rect.h), 0.05f, 1.0f);
            vs_decay_s = 0.2f + 11.8f * std::clamp((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w), 0.0f, 1.0f);
            return true;
        } else if (canvas_class == CfxCanvasClass::CapitolBlueprint) {
            push_undo();
            dragging_w2_mode = 21;
            cap_mic_dist  = std::clamp((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w), 0.05f, 0.95f);
            cap_mic_angle = std::clamp(std::fabs((y - (canvas_rect.y + canvas_rect.h * 0.5f)) / std::max(1.0f, canvas_rect.h * 0.5f)), 0.0f, 1.0f);
            return true;
        } else if (canvas_class == CfxCanvasClass::ConvIrEditor) {
            push_undo();
            dragging_w2_mode = 22;
            ir_stretch_pct = std::clamp(50.0f + 150.0f * ((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w)), 50.0f, 200.0f);
            ir_tilt = std::clamp(1.0f - 2.0f * ((y - canvas_rect.y) / std::max(1.0f, canvas_rect.h)), -1.0f, 1.0f);
            return true;
        } else if (canvas_class == CfxCanvasClass::SuperCloudHalo) {
            push_undo();
            dragging_w2_mode = 23;
            cloud_warp = std::clamp((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w), 0.0f, 1.0f);
            return true;
        } else if (canvas_class == CfxCanvasClass::EchoTimeline30) {
            push_undo();
            dragging_w2_mode = 24;
            echo_swing_pct = std::clamp(((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w)) * 66.0f, 0.0f, 66.0f);
            echo_feel_ms   = std::clamp((0.5f - (y - canvas_rect.y) / std::max(1.0f, canvas_rect.h)) * 60.0f, -30.0f, 30.0f);
            return true;
        } else if (canvas_class == CfxCanvasClass::CrystalGrainCanvas) {
            push_undo();
            dragging_w2_mode = 25;
            grain_size_ms  = std::clamp(10.0f + 390.0f * ((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w)), 10.0f, 400.0f);
            grain_pitch_st = std::clamp((1.0f - (y - canvas_rect.y) / std::max(1.0f, canvas_rect.h)) * 48.0f - 24.0f, -24.0f, 24.0f);
            return true;
        } else if (canvas_class == CfxCanvasClass::StereoFan4Band) {
            push_undo();
            dragging_w2_mode = 26;
            const int b = std::clamp(static_cast<int>((1.0f - (y - canvas_rect.y) / std::max(1.0f, canvas_rect.h)) * 4.0f), 0, 3);
            dragging_w2_idx = b;
            stereo_width[b] = std::clamp(std::fabs((x - (canvas_rect.x + canvas_rect.w * 0.5f)) / std::max(1.0f, canvas_rect.w * 0.45f)) * 2.0f, 0.0f, 2.0f);
            return true;
        } else if (canvas_class == CfxCanvasClass::SpatialDomeAmbiX) {
            push_undo();
            dragging_w2_mode = 27;
            const float cx = canvas_rect.x + canvas_rect.w * 0.5f;
            const float cy = canvas_rect.y + canvas_rect.h * 0.52f;
            const float rr = std::max(1.0f, std::min(canvas_rect.w, canvas_rect.h) * 0.42f);
            spatial_azim_deg = std::atan2(x - cx, cy - y) * (360.0f / kTwoPi);
            spatial_elev_deg = std::clamp((1.0f - std::hypot(x - cx, y - cy) / rr) * 90.0f, -90.0f, 90.0f);
            return true;
        } else if (canvas_class == CfxCanvasClass::DrumMatrix16) {
            const float mw = canvas_rect.w * 0.72f;
            if (x < canvas_rect.x + mw) {
                const int col = std::clamp(static_cast<int>((x - canvas_rect.x) / std::max(1.0f, mw * 0.25f)), 0, 3);
                const int row = std::clamp(static_cast<int>((y - canvas_rect.y) / std::max(1.0f, canvas_rect.h * 0.25f)), 0, 3);
                const int pad = row * 4 + col;
                static const uint8_t kPadNotes[16] = { 36u, 38u, 37u, 39u, 42u, 44u, 46u, 41u, 45u, 48u, 49u, 57u, 51u, 53u, 43u, 50u };
                const float pad_h = std::max(1.0f, canvas_rect.h * 0.25f);
                const float local_y = std::clamp((y - (canvas_rect.y + static_cast<float>(row) * pad_h)) / pad_h, 0.0f, 1.0f);
                const float vel01 = std::clamp(1.0f - local_y, 0.15f, 1.0f);
                const uint8_t vel7 = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(vel01 * 127.0f)), 16, 127));
                drum_last_pad = pad;
                drum_last_vel = vel01;
                drum_rr[pad]  = static_cast<uint8_t>((drum_rr[pad] + 1u) & 3u);
                if (pad == 4 || pad == 5) drum_hh_choked = true;
                else if (pad == 6) drum_hh_choked = false;
                emit_midi_note(kPadNotes[pad], vel7, true);
                return true;
            } else {
                push_undo();
                dragging_w2_mode = 28;
                const int f = std::clamp(static_cast<int>((x - (canvas_rect.x + mw)) / std::max(1.0f, (canvas_rect.w - mw) * 0.25f)), 0, 3);
                dragging_w2_idx = f;
                drum_bus_mix[f] = std::clamp(1.0f - (y - canvas_rect.y) / std::max(1.0f, canvas_rect.h), 0.0f, 1.0f);
                return true;
            }
        } else if (canvas_class == CfxCanvasClass::SamplerSfzEditor) {
            const float wf_h = canvas_rect.h * 0.60f;
            if (y < canvas_rect.y + wf_h) {
                push_undo();
                dragging_w2_mode = 29;
                const float u = std::clamp((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w), 0.05f, 0.95f);
                if (std::fabs(u - sampler_loop_s) <= std::fabs(u - sampler_loop_e)) {
                    sampler_loop_s = std::min(u, sampler_loop_e - 0.05f);
                } else {
                    sampler_loop_e = std::max(u, sampler_loop_s + 0.05f);
                }
                return true;
            } else {
                const int k = std::clamp(static_cast<int>((x - (canvas_rect.x + 6.0f)) / std::max(1.0f, (canvas_rect.w - 12.0f) / 16.0f)), 0, 15);
                if (k < 4) {
                    sampler_art_idx = k;
                    emit_midi_note(static_cast<uint8_t>(12 + k), 100u, true); /* Keyswitch C0..D#0 */
                } else {
                    emit_midi_note(static_cast<uint8_t>(56 + k), 110u, true); /* Playable note */
                }
                return true;
            }
        } else if (canvas_class == CfxCanvasClass::KeysGrandEpB3) {
            const float top_h = canvas_rect.h * 0.60f;
            if (y < canvas_rect.y + top_h && keys_engine == 2) {
                push_undo();
                dragging_w2_mode = 30;
                const int d = std::clamp(static_cast<int>((x - (canvas_rect.x + 12.0f)) / std::max(1.0f, (canvas_rect.w - 24.0f) / 9.0f)), 0, 8);
                dragging_w2_idx = d;
                keys_drawbars[d] = std::clamp((y - canvas_rect.y) / std::max(1.0f, top_h), 0.0f, 1.0f);
                if (instance && d < 6) instance->set_param(static_cast<uint32_t>(3 + d), keys_drawbars[d]);
                return true;
            } else if (y >= canvas_rect.y + top_h) {
                const int k = std::clamp(static_cast<int>((x - (canvas_rect.x + 6.0f)) / std::max(1.0f, (canvas_rect.w - 12.0f) / 24.0f)), 0, 23);
                keys_last_note = 48 + k;
                const float vel01 = std::clamp((y - (canvas_rect.y + top_h)) / std::max(1.0f, canvas_rect.h - top_h), 0.25f, 1.0f);
                emit_midi_note(static_cast<uint8_t>(keys_last_note), static_cast<uint8_t>(vel01 * 127.0f), true);
                return true;
            }
        } else if (canvas_class == CfxCanvasClass::PolyWaveSynth3D) {
            const float top_h = canvas_rect.h * 0.60f;
            if (y < canvas_rect.y + top_h) {
                push_undo();
                const float u = std::clamp((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w), 0.0f, 1.0f);
                const float v = std::clamp(1.0f - (y - canvas_rect.y) / std::max(1.0f, top_h), 0.0f, 1.0f);
                if (u < 0.33f) {
                    dragging_w2_mode = 31;
                    pw_wt_morph = std::clamp(u * 3.0f, 0.0f, 1.0f);
                    if (instance) instance->set_param(0u, pw_wt_morph);
                } else if (u < 0.66f) {
                    dragging_w2_mode = 32;
                    pw_cutoff_norm = std::clamp((u - 0.33f) * 3.0f, 0.0f, 1.0f);
                    pw_res_norm    = v;
                    if (instance) { instance->set_param(3u, 120.0f + pw_cutoff_norm * 12000.0f); instance->set_param(4u, pw_res_norm * 0.90f); }
                } else {
                    dragging_w2_mode = 33;
                    pw_adsr[2] = v;
                }
                return true;
            } else {
                const int k = std::clamp(static_cast<int>((x - (canvas_rect.x + 6.0f)) / std::max(1.0f, (canvas_rect.w - 12.0f) / 16.0f)), 0, 15);
                emit_midi_note(static_cast<uint8_t>(52 + k), 112u, true);
                return true;
            }
        } else if (canvas_class == CfxCanvasClass::EffectRackStinger) {
            const float top_h = canvas_rect.h * 0.48f;
            if (y < canvas_rect.y + top_h) {
                push_undo();
                dragging_w2_mode = 34;
                const int m = std::clamp(static_cast<int>((x - (canvas_rect.x + 10.0f)) / std::max(1.0f, (canvas_rect.w - 20.0f) / 8.0f)), 0, 7);
                dragging_w2_idx = m;
                rack_macros[m] = std::clamp(1.0f - (y - canvas_rect.y) / std::max(1.0f, top_h), 0.0f, 1.0f);
                if (instance && m == 0) instance->set_param(0u, rack_macros[0]);
                return true;
            } else {
                const int s = std::clamp(static_cast<int>((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w * 0.25f)), 0, 3);
                rack_last_stinger = s;
                rack_fire_state   = 1.0f;
                if (instance) {
                    instance->set_param(3u, static_cast<float>(s));
                    instance->set_param(4u, 1.0f);
                    instance->set_param(2u, 1.0f);
                }
                emit_midi_note(static_cast<uint8_t>(60 + s), 120u, true);
                return true;
            }
        }
    }
    return false;
}

void CfxStudioWindow::pointer_move(float x, float y, bool dragging, bool shift) {
    const float dx = x - drag_last_x;
    const float dy = drag_last_y - y;
    drag_last_x = x; drag_last_y = y;
    if (!dragging) return;

    if (dragging_window) {
        bounds.x = std::max(0.0f, bounds.x + dx);
        bounds.y = std::max(0.0f, bounds.y - dy);
        layout(bounds.w, bounds.h);
        return;
    }
    if (dragging_knob >= 0 && dragging_knob < static_cast<int>(knobs.size())) {
        auto &k = knobs[static_cast<size_t>(dragging_knob)];
        const float sens = shift ? 0.0005f : 0.005f; /* Shift = 10x fine */
        k.value = std::clamp(k.value + dy * sens * (k.max_v - k.min_v), k.min_v, k.max_v);
        if (instance) instance->set_param(k.param_idx, k.value);
    } else if (dragging_eq_node >= 0 && dragging_eq_node < 24) {
        eq_nodes[dragging_eq_node].freq_hz = x_to_freq(x, canvas_rect);
        eq_nodes[dragging_eq_node].gain_db = y_to_db(y, canvas_rect);
        sync_eq_node_to_instance(dragging_eq_node);
    } else if (dragging_knee) {
        const float u = std::clamp((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w * 0.34f), 0.0f, 1.0f);
        comp_thresh_db = std::clamp(-60.0f + u * 60.0f, -60.0f, 0.0f);
        if (!knobs.empty()) {
            knobs[0].value = std::clamp(knobs[0].min_v + u * (knobs[0].max_v - knobs[0].min_v), knobs[0].min_v, knobs[0].max_v);
            if (instance) instance->set_param(knobs[0].param_idx, knobs[0].value);
        }
    } else if (dragging_ceiling) {
        limiter_ceil_db = std::clamp(y_to_db(y, canvas_rect, -24.0f, 0.0f), -12.0f, -0.1f);
        if (knobs.size() > 1u) {
            knobs[1].value = std::clamp(limiter_ceil_db, knobs[1].min_v, knobs[1].max_v);
            if (instance) instance->set_param(knobs[1].param_idx, knobs[1].value);
        }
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
    } else if (dragging_w2_mode == 20 && dragging_w2_idx >= 0 && dragging_w2_idx < 3) {
        vs_damp[dragging_w2_idx] = std::clamp(1.0f - (y - canvas_rect.y) / std::max(1.0f, canvas_rect.h), 0.05f, 1.0f);
        vs_decay_s = 0.2f + 11.8f * std::clamp((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w), 0.0f, 1.0f);
    } else if (dragging_w2_mode == 21) {
        cap_mic_dist  = std::clamp((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w), 0.05f, 0.95f);
        cap_mic_angle = std::clamp(std::fabs((y - (canvas_rect.y + canvas_rect.h * 0.5f)) / std::max(1.0f, canvas_rect.h * 0.5f)), 0.0f, 1.0f);
    } else if (dragging_w2_mode == 22) {
        ir_stretch_pct = std::clamp(50.0f + 150.0f * ((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w)), 50.0f, 200.0f);
    } else if (dragging_w2_mode == 23) {
        cloud_warp = std::clamp((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w), 0.0f, 1.0f);
    } else if (dragging_w2_mode == 24) {
        echo_swing_pct = std::clamp(((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w)) * 66.0f, 0.0f, 66.0f);
        echo_feel_ms   = std::clamp((0.5f - (y - canvas_rect.y) / std::max(1.0f, canvas_rect.h)) * 60.0f, -30.0f, 30.0f);
    } else if (dragging_w2_mode == 25) {
        grain_size_ms  = std::clamp(10.0f + 390.0f * ((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w)), 10.0f, 400.0f);
        grain_pitch_st = std::clamp((1.0f - (y - canvas_rect.y) / std::max(1.0f, canvas_rect.h)) * 48.0f - 24.0f, -24.0f, 24.0f);
    } else if (dragging_w2_mode == 26 && dragging_w2_idx >= 0 && dragging_w2_idx < 4) {
        stereo_width[dragging_w2_idx] = std::clamp(std::fabs((x - (canvas_rect.x + canvas_rect.w * 0.5f)) / std::max(1.0f, canvas_rect.w * 0.45f)) * 2.0f, 0.0f, 2.0f);
    } else if (dragging_w2_mode == 27) {
        const float cx = canvas_rect.x + canvas_rect.w * 0.5f;
        const float cy = canvas_rect.y + canvas_rect.h * 0.52f;
        const float rr = std::max(1.0f, std::min(canvas_rect.w, canvas_rect.h) * 0.42f);
        spatial_azim_deg = std::atan2(x - cx, cy - y) * (360.0f / kTwoPi);
        spatial_elev_deg = std::clamp((1.0f - std::hypot(x - cx, y - cy) / rr) * 90.0f, -90.0f, 90.0f);
    } else if (dragging_w2_mode == 28 && dragging_w2_idx >= 0 && dragging_w2_idx < 4) {
        drum_bus_mix[dragging_w2_idx] = std::clamp(1.0f - (y - canvas_rect.y) / std::max(1.0f, canvas_rect.h), 0.0f, 1.0f);
    } else if (dragging_w2_mode == 30 && dragging_w2_idx >= 0 && dragging_w2_idx < 9) {
        const float top_h = std::max(1.0f, canvas_rect.h * 0.60f);
        keys_drawbars[dragging_w2_idx] = std::clamp((y - canvas_rect.y) / top_h, 0.0f, 1.0f);
        if (instance && dragging_w2_idx < 6) instance->set_param(static_cast<uint32_t>(3 + dragging_w2_idx), keys_drawbars[dragging_w2_idx]);
    } else if (dragging_w2_mode == 31) {
        pw_wt_morph = std::clamp(((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w)) * 3.0f, 0.0f, 1.0f);
        if (instance) instance->set_param(0u, pw_wt_morph);
    } else if (dragging_w2_mode == 32) {
        const float top_h = std::max(1.0f, canvas_rect.h * 0.60f);
        pw_cutoff_norm = std::clamp(((x - canvas_rect.x) / std::max(1.0f, canvas_rect.w) - 0.33f) * 3.0f, 0.0f, 1.0f);
        pw_res_norm    = std::clamp(1.0f - (y - canvas_rect.y) / top_h, 0.0f, 1.0f);
        if (instance) { instance->set_param(3u, 120.0f + pw_cutoff_norm * 12000.0f); instance->set_param(4u, pw_res_norm * 0.90f); }
    } else if (dragging_w2_mode == 34 && dragging_w2_idx >= 0 && dragging_w2_idx < 8) {
        const float top_h = std::max(1.0f, canvas_rect.h * 0.48f);
        rack_macros[dragging_w2_idx] = std::clamp(1.0f - (y - canvas_rect.y) / top_h, 0.0f, 1.0f);
        if (instance && dragging_w2_idx == 0) instance->set_param(0u, rack_macros[0]);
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
    dragging_window  = false;
    dragging_w2_mode = 0;
}

void CfxStudioWindow::scroll(float x, float y, float dy, bool shift) {
    if (canvas_class == CfxCanvasClass::ChronoQ24 && canvas_rect.contains(x, y)) {
        eq_nodes[selected_band].q = std::clamp(eq_nodes[selected_band].q * (dy > 0.0f ? 1.15f : 0.87f), 0.1f, 24.0f);
        sync_eq_node_to_instance(selected_band);
        return;
    }
    if (canvas_class == CfxCanvasClass::SpatialDomeAmbiX && canvas_rect.contains(x, y)) {
        spatial_dist = std::clamp(spatial_dist + (dy > 0.0f ? 0.08f : -0.08f), 0.1f, 1.0f);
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

void CfxStudioWindow::emit_midi_note(uint8_t note, uint8_t vel7, bool note_on) noexcept {
    CfxMidiEvent ev{};
    ev.sample_offset = 0u;
    ev.status        = note_on ? 0x90u : 0x80u;
    ev.data1         = note & 0x7Fu;
    ev.data2         = vel7 & 0x7Fu;
    if (on_midi_event) on_midi_event(ev);
    if (pending_midi_count < 16u) pending_midi[pending_midi_count++] = ev;
}

void CfxStudioWindow::emit_midi_cc(uint8_t cc, uint8_t val7) noexcept {
    CfxMidiEvent ev{};
    ev.sample_offset = 0u;
    ev.status        = 0xB0u;
    ev.data1         = cc & 0x7Fu;
    ev.data2         = val7 & 0x7Fu;
    if (on_midi_event) on_midi_event(ev);
    if (pending_midi_count < 16u) pending_midi[pending_midi_count++] = ev;
}

uint32_t CfxStudioWindow::consume_pending_midi(CfxMidiEvent *dst, uint32_t cap) noexcept {
    const uint32_t n = std::min(pending_midi_count, cap);
    for (uint32_t i = 0u; i < n; ++i) dst[i] = pending_midi[i];
    if (n < pending_midi_count) {
        const uint32_t rem = pending_midi_count - n;
        for (uint32_t i = 0u; i < rem; ++i) pending_midi[i] = pending_midi[n + i];
        pending_midi_count = rem;
    } else {
        pending_midi_count = 0u;
    }
    return n;
}

bool CfxStudioWindow::process_bound_instance_block(const float *const *in_p, float *const *out_p,
                                                   uint32_t ch, uint32_t frames) noexcept {
    if (instance == nullptr) return false;
    CfxMidiEvent evs[16]{};
    const uint32_t n_ev = consume_pending_midi(evs, 16u);
    instance->process_rt(in_p, out_p, ch, frames, 0u, nullptr, nullptr, nullptr, nullptr,
                         n_ev > 0u ? evs : nullptr, n_ev);
    return true;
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
    std::ofstream out = lanvid::fs::open_ofstream_utf8(path, std::ios::trunc);
    if (!out) return false;
    out << "CFXPRESET1\nplugin=" << plugin_name << "\nquality=" << quality_prof << "\n";
    for (size_t i = 0u; i < knobs.size(); ++i) {
        out << "p" << i << "=" << knobs[i].value << "\n";
    }
    return true;
}

void CfxStudioWindow::set_placement_mode(CfxDspPlacement m) noexcept {
    placement_mode = static_cast<int>(m);
    if (m == CFX_PLACE_STAGE_SERVER_0SMP) {
        quality_prof = CFX_QUALITY_STAGE_TRACKING_0SMP;
        distributed_pdc_samples = 0u;
    } else if (m == CFX_PLACE_SPLIT_TANDEM) {
        quality_prof = CFX_QUALITY_MASTERING_HQ;
        distributed_pdc_samples = instance ? instance->current_latency_samples() : 64u;
    } else {
        distributed_pdc_samples = instance ? instance->current_latency_samples() : 0u;
    }
    if (instance) instance->set_quality_profile(static_cast<CfxQualityProfile>(quality_prof));
}

void CfxStudioWindow::apply_remote_telemetry(const ::cfx::tandem::CfxtTelemetryPayload &tp) noexcept {
    remote_stage_connected = true;
    telem.cpu_us = static_cast<float>(tp.cpu_ns) * 0.001f;
    telem.watchdog_ok = (tp.watchdog_ok != 0u);
    const float gr_norm = std::clamp(static_cast<float>(tp.gr_db_x10) * 0.005f, 0.0f, 1.0f);
    for (int i = 0; i < 95; ++i) telem.gr_history[i] = telem.gr_history[i + 1];
    telem.gr_history[95] = gr_norm;
    for (int b = 0; b < 32; ++b) {
        const float v = std::clamp((static_cast<float>(tp.rta_db[b]) + 120.0f) / 120.0f, 0.0f, 1.0f);
        telem.rta_post[b * 2]     = v;
        telem.rta_post[b * 2 + 1] = v;
    }
    const float rms_n = std::clamp((static_cast<float>(tp.out_rms_db_x10) * 0.1f + 60.0f) / 60.0f, 0.0f, 1.0f);
    telem.out_rms[0] = telem.out_rms[1] = rms_n;
}

bool CfxStudioWindow::load_preset_file(const std::string &path) {
    std::ifstream in = lanvid::fs::open_ifstream_utf8(path);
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
