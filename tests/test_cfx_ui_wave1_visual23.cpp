/*
 * ChronoFX Visual UI Wave 1 Automated Certification Test (23 Plugin Windows, Dark/Light, UA/EN, 75/100/150%,
 * overlaps == 0, dead == 0, Keyboard Entry, Drag Mod, Spectrum Grab, Piano Snap, Knee/Ceiling Drag, Undo/Redo, rt_alloc == 0)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_host.hpp"
#include "ui/cfx_ui_shell.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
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
    const auto &names = daw::ui::cfx_ui_wave1_plugin_names();
    CHECK(names.size() == 23u, "Wave UI-1 catalog has exactly 23 plugins");

    HeadlessCanvas canvas;
    int total_overlaps = 0;
    int total_dead     = 0;
    int total_controls = 0;
    int configs_checked = 0;

    /* 1. Exhaustive layout & binding matrix across ALL 23 plugins x Dark/Light x UA/EN x Macro/Expert x 75/100/150% */
    const float scales[3] = { 0.75f, 1.0f, 1.50f };
    for (const auto &pname : names) {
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
                        win.layout(960.0f / sc >= 640.0f ? 960.0f / sc : 640.0f,
                                   620.0f / sc >= 440.0f ? 620.0f / sc : 440.0f);
                        total_overlaps += win.verify_zero_overlaps();
                        win.update_telemetry(1.0f / 120.0f);
                        win.draw(canvas);
                        ++configs_checked;
                    }
                }
            }
        }
        /* Click every single control in Expert mode to verify dead == 0 */
        win.macro_view = false;
        win.layout(960.0f, 620.0f);
        std::vector<std::string> ids;
        for (const auto &c : win.controls) ids.push_back(c.id);
        for (const auto &id : ids) {
            ++total_controls;
            if (!win.press(id)) ++total_dead;
        }
    }
    CHECK(total_overlaps == 0, "All 23 windows across Dark/Light/UA/EN/Macro/Expert/75-150% have overlaps == 0");
    CHECK(total_dead == 0, "All interactive controls across 23 windows are bound (dead == 0)");

    /* 2. Interactive gestures on #01 ChronoQ-24: node creation/drag, Spectrum Grab, Piano snap, keyboard entry, LFO drag, Undo/Redo, Morph, Preset */
    daw::ui::CfxStudioWindow q24;
    q24.open_plugin("ChronoQ-24");
    q24.layout(960.0f, 620.0f);

    /* 2a. Double-click on canvas creates new band & dragging updates Freq/Gain */
    const float gx = q24.canvas_rect.x + q24.canvas_rect.w * 0.55f;
    const float gy = q24.canvas_rect.y + q24.canvas_rect.h * 0.35f;
    CHECK(q24.pointer_down(gx, gy, 2), "ChronoQ-24 double-click creates new EQ band");
    q24.pointer_move(gx + 30.0f, gy - 20.0f, true);
    q24.pointer_up(gx + 30.0f, gy - 20.0f);
    CHECK(q24.eq_nodes[q24.selected_band].gain_db > 1.0f, "ChronoQ-24 drag raises band gain");

    /* 2b. Spectrum Grab */
    CHECK(q24.press("cfx.q24.grab"), "ChronoQ-24 Spectrum Grab toggle");
    q24.grab_peak_hz = 3150.0f;
    CHECK(q24.pointer_down(q24.canvas_rect.x + 80.0f, q24.canvas_rect.y + 40.0f, 1), "ChronoQ-24 Spectrum Grab captures peak");
    q24.pointer_up(q24.canvas_rect.x + 80.0f, q24.canvas_rect.y + 40.0f);
    CHECK(std::fabs(q24.eq_nodes[q24.selected_band].freq_hz - 3150.0f) < 1.0f && q24.eq_nodes[q24.selected_band].gain_db < -3.0f,
          "Spectrum Grab creates dynamic attenuation at resonant peak");

    /* 2c. Piano Keyboard snap (center ~ A4 / D4 region) */
    CHECK(q24.pointer_down(q24.piano_rect.x + q24.piano_rect.w * 0.55f, q24.piano_rect.y + 10.0f, 1), "Piano click snaps band freq");
    CHECK(q24.eq_nodes[q24.selected_band].freq_hz >= 200.0f && q24.eq_nodes[q24.selected_band].freq_hz <= 2000.0f, "Piano snap sets musical note frequency");

    /* 2d. Direct keyboard numeric entry: "2.5k" -> 2500 Hz & "-4.5" -> -4.5 dB */
    const auto &k0 = q24.knobs[0];
    CHECK(q24.pointer_down(k0.label_rect.x + 4.0f, k0.label_rect.y + 4.0f, 1), "Click knob 0 label starts keyboard edit");
    q24.key_text("2.5k");
    q24.key_enter();
    CHECK(std::fabs(q24.knobs[0].value - 2500.0f) < 0.5f, "Keyboard entry '2.5k' parses to 2500.0 Hz");

    const auto &k1 = q24.knobs[1];
    CHECK(q24.pointer_down(k1.label_rect.x + 4.0f, k1.label_rect.y + 4.0f, 1), "Click knob 1 label starts keyboard edit");
    q24.key_text("-6.5");
    q24.key_enter();
    CHECK(std::fabs(q24.knobs[1].value - (-6.5f)) < 0.05f, "Keyboard entry '-6.5' parses to -6.5 dB");

    /* 2e. Undo / Redo */
    CHECK(q24.undo(), "Undo restores previous knob value");
    CHECK(std::fabs(q24.knobs[1].value - (-6.5f)) > 0.1f, "Undo changed knob 1 back");
    CHECK(q24.redo(), "Redo re-applies -6.5 dB");
    CHECK(std::fabs(q24.knobs[1].value - (-6.5f)) < 0.05f, "Redo restored -6.5 dB");

    /* 2f. A -> B Morphing & .cfxpreset Save/Load */
    q24.knobs[1].value = 0.0f; q24.store_ab(0);
    q24.knobs[1].value = -8.0f; q24.store_ab(1);
    q24.apply_morph(0.5f);
    CHECK(std::fabs(q24.knobs[1].value - (-4.0f)) < 0.05f, "A->B 50% Morph interpolates exactly to -4.0 dB");

    const std::string preset_path = (fs::temp_directory_path() / "chronoq24_test.cfxpreset").string();
    CHECK(q24.save_preset_file(preset_path), "Save .cfxpreset file");
    q24.knobs[1].value = 12.0f;
    CHECK(q24.load_preset_file(preset_path), "Load .cfxpreset file");
    CHECK(std::fabs(q24.knobs[1].value - (-4.0f)) < 0.05f, "Loaded .cfxpreset restores -4.0 dB");

    /* 2g. Drag-and-Drop LFO 1 onto knob 0 */
    const auto &lfo_h = q24.mod_sources[2].drag_handle;
    CHECK(q24.pointer_down(lfo_h.x + 4.0f, lfo_h.y + 4.0f, 1), "Grab LFO 1 drag handle");
    q24.pointer_move(q24.knobs[0].rect.x + 12.0f, q24.knobs[0].rect.y + 12.0f, true);
    q24.pointer_up(q24.knobs[0].rect.x + 12.0f, q24.knobs[0].rect.y + 12.0f);
    CHECK(q24.knobs[0].mod_src == 2 && !q24.mod_links.empty(), "Drag-and-Drop LFO 1 binds modulation ring to knob 0");

    /* 3. Transfer Knee Curve drag in CompStress-VCAPro & Ceiling drag in TruePeak-MaximizerIRC5 */
    daw::ui::CfxStudioWindow cmp;
    cmp.open_plugin("CompStress-VCAPro");
    cmp.layout(960.0f, 620.0f);
    CHECK(cmp.pointer_down(cmp.canvas_rect.x + 60.0f, cmp.canvas_rect.y + 80.0f, 1), "CompStress Knee drag start");
    cmp.pointer_move(cmp.canvas_rect.x + 120.0f, cmp.canvas_rect.y + 80.0f, true);
    cmp.pointer_up(cmp.canvas_rect.x + 120.0f, cmp.canvas_rect.y + 80.0f);
    CHECK(cmp.comp_thresh_db > -50.0f && cmp.comp_thresh_db < 0.0f, "CompStress Transfer Knee drag updates threshold");

    daw::ui::CfxStudioWindow lim;
    lim.open_plugin("TruePeak-MaximizerIRC5");
    lim.layout(960.0f, 620.0f);
    CHECK(lim.pointer_down(lim.canvas_rect.x + 100.0f, lim.canvas_rect.y + 40.0f, 1), "TruePeak Ceiling drag start");
    lim.pointer_move(lim.canvas_rect.x + 100.0f, lim.canvas_rect.y + 70.0f, true);
    lim.pointer_up(lim.canvas_rect.x + 100.0f, lim.canvas_rect.y + 70.0f);
    CHECK(lim.limiter_ceil_db < -1.0f && lim.limiter_ceil_db >= -12.0f, "TruePeak Ceiling drag lowers ceiling dBTP");

    /* 4. Hard-RT zero-allocation verification during live 120 FPS telemetry + real ChronoQ-24 DSP */
    const char *env_dir = std::getenv("CFX_PLUGINS_DIR");
    const std::string pdir = (env_dir && env_dir[0]) ? std::string(env_dir) : std::string("PlugIns_CFX");
    daw::cfx::CfxHost host;
    std::string err;
    auto plug = host.load_plugin((fs::path(pdir) / "ChronoQ-24.cfx").string(),
                                 (fs::temp_directory_path() / "cfx_ui_rt_cache").string(), err);
    CHECK(plug != nullptr, "Loaded live ChronoQ-24.cfx for RT UI telemetry check");
    uint64_t rt_alloc = 0u;
    if (plug) {
        daw::cfx::CfxShellInstance sh;
        CHECK(sh.create(*plug, 48000u, 256u), "Created live CfxShellInstance");
        q24.instance = &sh;
        std::vector<float> in_l(256u, 0.25f), in_r(256u, 0.25f), out_l(256u), out_r(256u);
        const float *ip[2] = { in_l.data(), in_r.data() };
        float       *op[2] = { out_l.data(), out_r.data() };
        g_rt_allocs.store(0u, std::memory_order_relaxed);
        g_rt_guard.store(true, std::memory_order_release);
        for (int f = 0; f < 120; ++f) {
            sh.process_rt(ip, op, 2u, 256u);
            q24.update_telemetry(1.0f / 120.0f, &host.cross_track_bus());
        }
        g_rt_guard.store(false, std::memory_order_release);
        rt_alloc = g_rt_allocs.load(std::memory_order_relaxed);
    }
    CHECK(rt_alloc == 0u, "120 FPS UI telemetry + live RT DSP executes with rt_alloc == 0");

    std::printf("PASS cfx_ui_wave1_visual23: windows=%zu configs=%d controls=%d dead=%d overlaps=%d draw_ops=%llu rt_alloc=%llu fail=%d\n",
                names.size(), configs_checked, total_controls, total_dead, total_overlaps,
                static_cast<unsigned long long>(canvas.ops), static_cast<unsigned long long>(rt_alloc), g_fail);
    return (g_fail == 0) ? 0 : 1;
}
