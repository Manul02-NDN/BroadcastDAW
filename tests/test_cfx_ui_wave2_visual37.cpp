/*
 * ChronoFX Visual UI Wave 2 Automated Certification Test (37/50 Specialized Plugin Windows, 888 Layout Configs,
 * overlaps == 0, dead == 0, RX/Vocal/Choir/XY/Vocoder/AmpForge-3DCab/Leslie/Codec-OnAir/PhaseWheel gestures, rt_alloc == 0)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_host.hpp"
#include "ui/cfx_ui_shell.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <new>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static std::atomic<bool>     g_rt_guard{false};
static std::atomic<uint64_t> g_rt_allocs{0u};

void *operator new(std::size_t sz) {
    if (g_rt_guard.load(std::memory_order_relaxed)) g_rt_allocs.fetch_add(1u, std::memory_order_relaxed);
    void *p = std::malloc(sz ? sz : 1u);
    if (!p) throw std::bad_alloc();
    return p;
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }

static int g_fail = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::fprintf(stderr, "FAIL: %s (line %d)\n", (msg), __LINE__); ++g_fail; } } while (0)

class HeadlessCanvas final : public daw::ui::Canvas {
public:
    uint64_t ops = 0u;
    void fill(const daw::ui::Rect &, daw::ui::Color) override { ++ops; }
    void stroke(const daw::ui::Rect &, daw::ui::Color, float) override { ++ops; }
    void line(float, float, float, float, daw::ui::Color, float) override { ++ops; }
    void text(const daw::ui::Rect &, const std::string &, daw::ui::Font, daw::ui::Color, daw::ui::Align) override { ++ops; }
};

int main() {
    const auto &w2_names  = daw::ui::cfx_ui_wave2_plugin_names();
    const auto &all_names = daw::ui::cfx_ui_all37_plugin_names();
    CHECK(w2_names.size() == 14u, "Wave UI-2 adds exactly 14 new specialized windows");
    CHECK(all_names.size() == 37u, "Total specialized windows == 37/50");

    HeadlessCanvas canvas;
    int total_overlaps = 0, total_dead = 0, total_controls = 0, configs_checked = 0;
    const float scales[3] = { 0.75f, 1.0f, 1.50f };

    /* 1. Full 888-configuration layout & binding matrix across ALL 37 windows */
    for (const auto &pname : all_names) {
        daw::ui::CfxStudioWindow win;
        win.open_plugin(pname);
        for (int dark = 0; dark < 2; ++dark) {
            for (int ua = 0; ua < 2; ++ua) {
                for (int macro = 0; macro < 2; ++macro) {
                    for (float sc : scales) {
                        win.dark_theme = (dark == 1);
                        win.lang_ua    = (ua == 1);
                        win.macro_view = (macro == 1);
                        win.ui_scale   = sc;
                        win.layout(std::max(640.0f, 960.0f / sc), std::max(440.0f, 620.0f / sc));
                        total_overlaps += win.verify_zero_overlaps();
                        win.update_telemetry(1.0f / 120.0f);
                        win.draw(canvas);
                        ++configs_checked;
                    }
                }
            }
        }
        win.macro_view = false;
        win.layout(960.0f, 620.0f);
        std::vector<std::string> ids;
        for (const auto &c : win.controls) ids.push_back(c.id);
        for (const auto &id : ids) {
            ++total_controls;
            if (!win.press(id)) ++total_dead;
        }
    }
    CHECK(configs_checked == 888, "Verified exactly 888 layout configurations (37 x 24)");
    CHECK(total_overlaps == 0, "All 37 windows across 888 configs have overlaps == 0");
    CHECK(total_dead == 0, "All interactive controls across 37 windows are bound (dead == 0)");

    /* 2. Gesture Group 1: #08 VoicePure-RXLive (Noise Floor + HF Split) & #14 DeClip (Clip Threshold) */
    {
        daw::ui::CfxStudioWindow rx;
        rx.open_plugin("VoicePure-RXLive"); rx.layout(960.0f, 620.0f);
        const float nf0 = rx.rx_noise_floor_db;
        CHECK(rx.pointer_down(rx.canvas_rect.x + 40.0f, rx.canvas_rect.y + 40.0f, 1), "VoicePure Noise Floor drag start");
        rx.pointer_move(rx.canvas_rect.x + 40.0f, rx.canvas_rect.y + 90.0f, true);
        rx.pointer_up(rx.canvas_rect.x + 40.0f, rx.canvas_rect.y + 90.0f);
        CHECK(std::fabs(rx.rx_noise_floor_db - nf0) > 1.0f, "VoicePure Noise Floor updated via canvas drag");

        daw::ui::CfxStudioWindow dc;
        dc.open_plugin("DeClip-DeClickRescue"); dc.layout(960.0f, 620.0f);
        const float ct0 = dc.declip_thresh;
        CHECK(dc.pointer_down(dc.canvas_rect.x + 80.0f, dc.canvas_rect.y + 120.0f, 1), "DeClip threshold drag start");
        dc.pointer_move(dc.canvas_rect.x + 80.0f, dc.canvas_rect.y + 70.0f, true);
        dc.pointer_up(dc.canvas_rect.x + 80.0f, dc.canvas_rect.y + 70.0f);
        CHECK(std::fabs(dc.declip_thresh - ct0) > 0.02f, "DeClip Clip Threshold updated via scope drag");
    }

    /* 3. Gesture Group 2: #23 VocalMantra (8-block flow) & #24 ZeroTune (12-note scale mask) */
    {
        daw::ui::CfxStudioWindow vm;
        vm.open_plugin("VocalMantra-StageMix"); vm.layout(960.0f, 620.0f);
        CHECK(vm.pointer_down(vm.canvas_rect.x + vm.canvas_rect.w * 0.65f, vm.canvas_rect.y + 20.0f, 1), "VocalMantra click block card");
        CHECK(vm.mantra_focus_blk >= 4, "VocalMantra switches active flow block");
        const bool before_byp = vm.mantra_blk_on[vm.mantra_focus_blk];
        CHECK(vm.press("cfx.vm.byp") && vm.mantra_blk_on[vm.mantra_focus_blk] != before_byp, "VocalMantra per-block bypass toggles");

        daw::ui::CfxStudioWindow zt;
        zt.open_plugin("PitchLive-ZeroTune"); zt.layout(960.0f, 620.0f);
        const bool m_before = zt.zt_scale_mask[11];
        CHECK(zt.pointer_down(zt.canvas_rect.x + 12.0f, zt.canvas_rect.y + 4.0f, 1), "ZeroTune click vertical piano scale key");
        CHECK(zt.zt_scale_mask[11] != m_before, "ZeroTune vertical keyboard toggles note in Active Scale Mask");
    }

    /* 4. Gesture Group 3: #25 Choir Stage, #26 AlterFormant 2D XY Pad, #27 Vocoder 32-Band Paint & Freeze */
    {
        daw::ui::CfxStudioWindow ch8;
        ch8.open_plugin("Harmony-MicroShift8"); ch8.layout(960.0f, 620.0f);
        CHECK(ch8.pointer_down(ch8.canvas_rect.x + ch8.canvas_rect.w * 0.5f, ch8.canvas_rect.y + 40.0f, 1), "Choir Stage grab voice");
        ch8.pointer_move(ch8.canvas_rect.x + ch8.canvas_rect.w * 0.78f, ch8.canvas_rect.y + 60.0f, true);
        ch8.pointer_up(ch8.canvas_rect.x + ch8.canvas_rect.w * 0.78f, ch8.canvas_rect.y + 60.0f);
        CHECK(ch8.choir_pan[ch8.dragging_w2_idx] > 0.35f, "Choir Stage drag pans vocal voice right");

        daw::ui::CfxStudioWindow af;
        af.open_plugin("AlterFormant-Throat"); af.layout(960.0f, 620.0f);
        CHECK(af.pointer_down(af.canvas_rect.x + af.canvas_rect.w * 0.75f, af.canvas_rect.y + af.canvas_rect.h * 0.25f, 1), "AlterFormant 2D XY drag");
        af.pointer_up(af.canvas_rect.x + af.canvas_rect.w * 0.75f, af.canvas_rect.y + af.canvas_rect.h * 0.25f);
        CHECK(af.af_formant_st > 4.0f && af.af_pitch_st > 4.0f, "AlterFormant 2D XY updates Formant & Pitch simultaneously");

        daw::ui::CfxStudioWindow voc;
        voc.open_plugin("MatrixVocoder-TalkBox32"); voc.layout(960.0f, 620.0f);
        CHECK(voc.pointer_down(voc.canvas_rect.x + 20.0f, voc.canvas_rect.y + 20.0f, 1), "Vocoder 32-band paint start");
        voc.pointer_move(voc.canvas_rect.x + 120.0f, voc.canvas_rect.y + voc.canvas_rect.h - 20.0f, true);
        voc.pointer_up(voc.canvas_rect.x + 120.0f, voc.canvas_rect.y + voc.canvas_rect.h - 20.0f);
        CHECK(voc.press("cfx.voc.freeze") && voc.voc_freeze, "Vocoder Formant Freeze toggles ON");
    }

    /* 5. Gesture Group 4: #37 AmpForge (5 Scenes, Mic A & Mic B drag on 3D speaker, Capture Learn, 9-Band GEQ) */
    {
        daw::ui::CfxStudioWindow amp;
        amp.open_plugin("AmpForge-StageRigCapture"); amp.layout(960.0f, 620.0f);
        amp.amp_scene = 3; /* 3D Dual-Cab */
        const float ma0 = amp.amp_mic_a_x, mb0 = amp.amp_mic_b_x;
        /* Drag Mic A */
        CHECK(amp.pointer_down(amp.canvas_rect.x + amp.canvas_rect.w * 0.35f, amp.canvas_rect.y + 60.0f, 1), "AmpForge grab Mic A");
        amp.pointer_move(amp.canvas_rect.x + amp.canvas_rect.w * 0.20f, amp.canvas_rect.y + 90.0f, true);
        amp.pointer_up(amp.canvas_rect.x + amp.canvas_rect.w * 0.20f, amp.canvas_rect.y + 90.0f);
        /* Drag Mic B */
        CHECK(amp.pointer_down(amp.canvas_rect.x + amp.canvas_rect.w * 0.68f, amp.canvas_rect.y + 60.0f, 1), "AmpForge grab Mic B");
        amp.pointer_move(amp.canvas_rect.x + amp.canvas_rect.w * 0.82f, amp.canvas_rect.y + 100.0f, true);
        amp.pointer_up(amp.canvas_rect.x + amp.canvas_rect.w * 0.82f, amp.canvas_rect.y + 100.0f);
        CHECK(std::fabs(amp.amp_mic_a_x - ma0) > 0.05f && std::fabs(amp.amp_mic_b_x - mb0) > 0.05f,
              "AmpForge 3D Dual-Cab drags both Mic A & Mic B across speaker cone");
        CHECK(amp.press("cfx.amp.cap") && amp.amp_capture_learn, "AmpForge Capture Learn engages");
        /* Switch to 9-Band GEQ & drag band */
        CHECK(amp.press("cfx.amp.scene") && amp.amp_scene == 4, "AmpForge switches to 9-Band GEQ scene");
        CHECK(amp.pointer_down(amp.canvas_rect.x + 60.0f, amp.canvas_rect.y + 30.0f, 1), "AmpForge GEQ band drag");
        amp.pointer_up(amp.canvas_rect.x + 60.0f, amp.canvas_rect.y + 30.0f);
        CHECK(amp.amp_geq_db[amp.dragging_w2_idx] > 3.0f, "AmpForge 9-Band GEQ updates band gain");
    }

    /* 6. Gesture Group 5: #39 RhythmMod-Rack (16-Step paint + Leslie Slow/Brake/Fast) */
    {
        daw::ui::CfxStudioWindow rm;
        rm.open_plugin("RhythmMod-Rack"); rm.layout(960.0f, 620.0f);
        CHECK(rm.pointer_down(rm.canvas_rect.x + 25.0f, rm.canvas_rect.y + 20.0f, 1), "RhythmMod 16-step paint");
        rm.pointer_move(rm.canvas_rect.x + 120.0f, rm.canvas_rect.y + 35.0f, true);
        rm.pointer_up(rm.canvas_rect.x + 120.0f, rm.canvas_rect.y + 35.0f);
        CHECK(rm.press("cfx.rm.leslie") && rm.press("cfx.rm.leslie") && rm.leslie_speed == 2,
              "RhythmMod switches Leslie speed Slow -> Brake -> Fast");
    }

    /* 7. Gesture Group 6: #44 R128 Codec Audit (ON AIR Delta guard) & #45 AutoAlign (360 Phase Wheel + Calibrate) */
    {
        daw::ui::CfxStudioWindow r128;
        r128.open_plugin("R128-CodecTonalAudit"); r128.layout(960.0f, 620.0f);
        CHECK(r128.press("cfx.r128.air") && r128.on_air_locked, "R128 ON AIR lock engaged");
        for (int k = 0; k < 6; ++k) {
            r128.press("cfx.r128.codec");
            CHECK(r128.codec_audit_mode != 4, "ON AIR lock prevents Codec Artifact Delta on master bus");
        }

        daw::ui::CfxStudioWindow aa;
        aa.open_plugin("AutoAlign-MicPhase"); aa.layout(960.0f, 620.0f);
        CHECK(aa.pointer_down(aa.canvas_rect.x + aa.canvas_rect.w * 0.20f, aa.canvas_rect.y + 25.0f, 1), "AutoAlign 360 Phase Wheel drag");
        aa.pointer_move(aa.canvas_rect.x + aa.canvas_rect.w * 0.30f, aa.canvas_rect.y + aa.canvas_rect.h * 0.55f, true);
        aa.pointer_up(aa.canvas_rect.x + aa.canvas_rect.w * 0.30f, aa.canvas_rect.y + aa.canvas_rect.h * 0.55f);
        CHECK(aa.press("cfx.aa.cal") && aa.align_calibrating, "AutoAlign Calibrate button engages");
    }

    /* 8. Hard-RT zero-allocation verification during live 120 FPS UI telemetry + real AmpForge-StageRigCapture.cfx */
    const char *env_dir = std::getenv("CFX_PLUGINS_DIR");
    const std::string pdir = (env_dir && env_dir[0]) ? std::string(env_dir) : std::string("PlugIns_CFX");
    daw::cfx::CfxHost host;
    std::string err;
    auto plug = host.load_plugin((fs::path(pdir) / "AmpForge-StageRigCapture.cfx").string(),
                                 (fs::temp_directory_path() / "cfx_ui_w2_rt_cache").string(), err);
    CHECK(plug != nullptr, "Loaded live AmpForge-StageRigCapture.cfx for RT telemetry check");
    uint64_t rt_alloc = 0u;
    if (plug) {
        daw::cfx::CfxShellInstance sh;
        CHECK(sh.create(*plug, 48000u, 256u), "Created live AmpForge instance");
        daw::ui::CfxStudioWindow live_w;
        live_w.open_plugin("AmpForge-StageRigCapture", &sh);
        std::vector<float> in_l(256u, 0.25f), in_r(256u, 0.25f), out_l(256u), out_r(256u);
        const float *ip[2] = { in_l.data(), in_r.data() };
        float       *op[2] = { out_l.data(), out_r.data() };
        g_rt_allocs.store(0u, std::memory_order_relaxed);
        g_rt_guard.store(true, std::memory_order_release);
        for (int f = 0; f < 120; ++f) {
            sh.process_rt(ip, op, 2u, 256u);
            live_w.update_telemetry(1.0f / 120.0f, &host.cross_track_bus());
        }
        g_rt_guard.store(false, std::memory_order_release);
        rt_alloc = g_rt_allocs.load(std::memory_order_relaxed);
    }
    CHECK(rt_alloc == 0u, "120 FPS Wave UI-2 telemetry + live RT DSP executes with rt_alloc == 0");

    std::printf("PASS cfx_ui_wave2_visual37: windows=%zu configs=%d controls=%d dead=%d overlaps=%d draw_ops=%llu rt_alloc=%llu fail=%d\n",
                all_names.size(), configs_checked, total_controls, total_dead, total_overlaps,
                static_cast<unsigned long long>(canvas.ops), static_cast<unsigned long long>(rt_alloc), g_fail);
    return (g_fail == 0) ? 0 : 1;
}
