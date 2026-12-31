/*
 * BroadcastDAW Step 2.1G Certification Test — Live E2E Verification of ALL 50 ChronoFX (.cfx) Plugins
 * Strictly via top-level DawUi input methods (press, pointer_down, pointer_move, pointer_up, scroll)
 * + real Engine::process() RT audio blocks.
 * Copyright (c) 2026 BroadcastDAW / LanVid Contributors. Licensed under the MIT License.
 */
#include "alloc_hook.hpp"
#include "ui/cfx_ui_shell.hpp"
#include "ui/daw_ui.hpp"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace {

using namespace daw;
using namespace daw::ui;

struct TextDraw {
    daw::ui::Rect r;
    std::string s;
};

class TextAuditCanvas final : public Canvas {
public:
    std::vector<TextDraw> draws;
    void fill(const daw::ui::Rect &, Color) override {}
    void stroke(const daw::ui::Rect &, Color, float) override {}
    void line(float, float, float, float, Color, float) override {}
    void text(const daw::ui::Rect &r, const std::string &s, Font, Color, Align) override {
        if (!s.empty() && r.w > 1.0f && r.h > 1.0f) draws.push_back({ r, s });
    }
    int count_exact_dups() const {
        int dups = 0;
        for (size_t i = 0; i < draws.size(); ++i) {
            for (size_t j = i + 1; j < draws.size(); ++j) {
                if (draws[i].s != draws[j].s) continue;
                const daw::ui::Rect &a = draws[i].r;
                const daw::ui::Rect &b = draws[j].r;
                const float ox = std::min(a.x + a.w, b.x + b.w) - std::max(a.x, b.x);
                const float oy = std::min(a.y + a.h, b.y + b.h) - std::max(a.y, b.y);
                if (ox > 4.0f && oy > 4.0f) ++dups;
            }
        }
        return dups;
    }
};

bool is_instrument_plugin(const std::string &name) {
    return name == "ChronoDrums-Studio32" ||
           name == "ChronoSampler-ECC" ||
           name == "ChronoKeys-GrandEPB3" ||
           name == "PolyWave-VASynth" ||
           name == "ChronoEffectRack-Stinger";
}

} /* namespace */

int main() {
    Engine e;
    SessionConfig cfg{};
    cfg.clock = ClockMode::Manual;
    cfg.sample_rate = 48000u;
    cfg.block = 256u;
    cfg.crosslink = false;
    std::string err;
    if (!e.start(cfg, err)) {
        std::fprintf(stderr, "FAIL: engine start: %s\n", err.c_str());
        return 1;
    }

    DawUi ui(e);
    ui.layout(1600.0f, 940.0f);
    ui.press("mixer.empty.add_ch"); /* Create clean Доріжка 1 */

    /* 1. Verify AddFxMenu has EXACTLY 50 .cfx plugins and ZERO ChainFX tabs */
    const auto all50 = ui.filtered_cfx_menu_names();
    if (all50.size() != 50u) {
        std::fprintf(stderr, "FAIL: expected 50 .cfx plugins in menu, got %zu\n", all50.size());
        return 2;
    }
    if (!ui.press("st.0.0.fx.empty_add") || ui.active_popover() != PopoverKind::AddFxMenu) {
        std::fprintf(stderr, "FAIL: AddFxMenu did not open\n");
        return 3;
    }
    if (ui.press("fxmenu.tab.chain")) {
        std::fprintf(stderr, "FAIL: old ChainFX tab still present in AddFxMenu!\n");
        return 4;
    }
    ui.key_escape();

    constexpr uint32_t kN = 256u;
    std::vector<int32_t> in0(kN, 0), in1(kN, 0), out0(kN, 0), out1(kN, 0);
    const int32_t *in_p[2] = { in0.data(), in1.data() };
    int32_t *out_p[2] = { out0.data(), out1.data() };
    double ph = 0.0;
    const double dphi = 6.283185307179586 * 440.0 / 48000.0;
    int64_t ts_ns = 0;

    auto run_audio = [&](int blocks, bool feed_sine) -> float {
        float peak = 0.0f;
        for (int b = 0; b < blocks; ++b) {
            for (uint32_t i = 0u; i < kN; ++i) {
                const float s = feed_sine ? (0.35f * static_cast<float>(std::sin(ph))) : 0.0f;
                in0[i] = f_to_s24(s);
                in1[i] = f_to_s24(s);
                ph += dphi;
            }
            e.process(in_p, 2u, out_p, 2u, kN, ts_ns);
            ts_ns += 5333333LL;
            for (uint32_t i = 0u; i < kN; ++i) {
                const float y0 = s24_to_f(out0[i]);
                const float y1 = s24_to_f(out1[i]);
                if (!std::isfinite(y0) || !std::isfinite(y1)) return -1.0f;
                peak = std::max(peak, std::max(std::fabs(y0), std::fabs(y1)));
            }
        }
        return peak;
    };

    /* Route HW In 1 -> Track 0 (PGM) */
    e.set_input(0u, InKind::Hw, 0u);
    e.track(0u).input_monitor.store(true, std::memory_order_relaxed);
    e.flush_routing();

    /* 2. Exhaustive E2E verification of ALL 50 .cfx plugins (#01..#50) */
    int passed_plugins = 0;
    for (size_t idx = 0u; idx < all50.size(); ++idx) {
        const std::string &pname = all50[idx];
        const bool is_inst = is_instrument_plugin(pname);

        /* 2a. Add plugin strictly via AddFxMenu popover */
        if (!ui.press("st.0.0.fx.empty_add") || ui.active_popover() != PopoverKind::AddFxMenu) {
            std::fprintf(stderr, "FAIL [%s]: cannot open AddFxMenu\n", pname.c_str());
            return 10;
        }
        size_t click_row = idx;
        if (idx >= 8u) {
            const size_t sc_steps = idx - 7u;
            for (size_t s = 0u; s < sc_steps; ++s) ui.press("fxmenu.dn");
            click_row = 7u;
        }
        const std::string item_id = "fxmenu.item." + std::to_string(click_row);
        if (!ui.press(item_id) || ui.track_fx_count(0u) != 1u || e.track_cfx_count(0u) != 1u) {
            std::fprintf(stderr, "FAIL [%s]: adding via %s failed\n", pname.c_str(), item_id.c_str());
            return 11;
        }
        if (ui.track_fx_slots(0u)[0].name != pname) {
            std::fprintf(stderr, "FAIL [%s]: menu added wrong plugin '%s'\n", pname.c_str(), ui.track_fx_slots(0u)[0].name.c_str());
            return 12;
        }

        /* 2b. Open floating CfxStudioWindow via strip slot button */
        if (!ui.press("st.0.0.fx.0") || ui.active_cfx_window() == nullptr) {
            std::fprintf(stderr, "FAIL [%s]: clicking st.0.0.fx.0 did not open window\n", pname.c_str());
            return 13;
        }
        CfxStudioWindow *w = ui.active_cfx_window();
        if (w->instance == nullptr || w->plugin_name != pname || w->knobs.empty()) {
            std::fprintf(stderr, "FAIL [%s]: window not bound to live CfxShellInstance\n", pname.c_str());
            return 14;
        }

        /* 2c. Live audio processing + rt_alloc == 0 + 0 NaN/Inf + live telemetry */
        if (is_inst) {
            /* Click on-screen pad / playable keyboard note via DawUi::pointer_down -> SPSC MIDI -> audio! */
            const float cx = w->canvas_rect.x + w->canvas_rect.w * 0.50f;
            const float cy = w->canvas_rect.y + w->canvas_rect.h * 0.72f;
            ui.pointer_down(cx, cy, 1, false);
            ui.pointer_up(cx, cy);
        }

        const uint64_t a0 = AllocProbe::count().load(std::memory_order_relaxed);
        const float peak_active = run_audio(12, !is_inst);
        const uint64_t a1 = AllocProbe::count().load(std::memory_order_relaxed);
        if (a1 != a0) {
            std::fprintf(stderr, "FAIL [%s]: rt_alloc == %llu (must be 0)\n", pname.c_str(), static_cast<unsigned long long>(a1 - a0));
            return 15;
        }
        if (peak_active < 0.0f) {
            std::fprintf(stderr, "FAIL [%s]: NaN/Inf detected in output!\n", pname.c_str());
            return 16;
        }
        if (peak_active < 1e-4f) {
            std::fprintf(stderr, "FAIL [%s]: silent output (peak=%.6f) with default settings!\n", pname.c_str(), peak_active);
            return 17;
        }

        ui.tick();
        if (!is_inst && w->telem.out_peak[0] < 1e-4f) {
            std::fprintf(stderr, "FAIL [%s]: live telemetry out_peak is zero (%.6f)\n", pname.c_str(), w->telem.out_peak[0]);
            return 18;
        }

        /* 2d. Real mouse drag on Knob 0 + wheel + preset click through DawUi (0 click-through!) */
        const float fader_before = e.track(0u).p.fader_db.load();
        const uint32_t sel_before = ui.selected();
        const auto &k0 = w->knobs[0];
        const float val_before = k0.value;
        const float kx = k0.rect.x + k0.rect.w * 0.5f;
        const float ky = k0.rect.y + k0.rect.h * 0.5f;
        ui.pointer_down(kx, ky, 1, false);
        ui.pointer_move(kx, ky - 40.0f, true, false);
        ui.pointer_up(kx, ky - 40.0f);
        if (std::fabs(w->knobs[0].value - val_before) < 1e-5f) {
            /* Knob might already be at max_v -> drag down */
            ui.pointer_down(kx, ky, 1, false);
            ui.pointer_move(kx, ky + 40.0f, true, false);
            ui.pointer_up(kx, ky + 40.0f);
        }
        const float val_after_drag = w->knobs[0].value;
        const float dsp_param = w->instance->get_param(w->knobs[0].param_idx);
        if (std::fabs(val_after_drag - val_before) < 1e-5f || std::fabs(dsp_param - val_after_drag) > 1e-3f) {
            std::fprintf(stderr, "FAIL [%s]: knob 0 drag did not sync to DSP (before=%.4f after=%.4f dsp=%.4f)\n",
                         pname.c_str(), val_before, val_after_drag, dsp_param);
            return 19;
        }
        if (std::fabs(e.track(0u).p.fader_db.load() - fader_before) > 1e-4f || ui.selected() != sel_before) {
            std::fprintf(stderr, "FAIL [%s]: click-through detected onto mixer!\n", pname.c_str());
            return 20;
        }

        /* Wheel on Knob 0 */
        const float val_pre_wheel = w->knobs[0].value;
        ui.scroll(kx, ky, 0.0f, (val_pre_wheel < (w->knobs[0].max_v - 1e-4f)) ? 1.0f : -1.0f, false);
        if (std::fabs(w->knobs[0].value - val_pre_wheel) < 1e-5f) {
            std::fprintf(stderr, "FAIL [%s]: mousewheel on knob 0 did not change value\n", pname.c_str());
            return 21;
        }

        /* 2e. Bypass toggle via header button */
        for (const auto &ctrl : w->controls) {
            if (ctrl.id == "cfx.hdr.bypass") {
                ui.pointer_down(ctrl.rect.x + ctrl.rect.w * 0.5f, ctrl.rect.y + ctrl.rect.h * 0.5f, 1, false);
                ui.pointer_up(ctrl.rect.x + ctrl.rect.w * 0.5f, ctrl.rect.y + ctrl.rect.h * 0.5f);
                break;
            }
        }
        if (!w->bypassed || !ui.track_fx_slots(0u)[0].bypassed) {
            std::fprintf(stderr, "FAIL [%s]: header bypass button did not sync to track slot\n", pname.c_str());
            return 22;
        }

        /* 2f. Text & overlap audit on open plugin window (sampled at 100%, 125%, 150% DPI) */
        if (idx == 0u || idx == 15u || idx == 30u || idx == 45u || idx == 49u) {
            const float scales[3] = { 1.0f, 1.25f, 1.50f };
            for (float sc : scales) {
                ui.layout(1600.0f / sc, 940.0f / sc);
                TextAuditCanvas canvas;
                ui.draw(canvas);
                if (canvas.count_exact_dups() != 0) {
                    std::fprintf(stderr, "FAIL [%s]: text duplication at scale %.2f\n", pname.c_str(), sc);
                    return 23;
                }
            }
            ui.layout(1600.0f, 940.0f);
        }

        /* 2g. Close window via [×] header button through DawUi::pointer_down */
        daw::ui::Rect close_r{};
        for (const auto &ctrl : w->controls) {
            if (ctrl.id == "cfx.hdr.close") { close_r = ctrl.rect; break; }
        }
        if (close_r.w <= 0.0f) {
            std::fprintf(stderr, "FAIL [%s]: missing cfx.hdr.close button\n", pname.c_str());
            return 24;
        }
        ui.pointer_down(close_r.x + close_r.w * 0.5f, close_r.y + close_r.h * 0.5f, 1, false);
        ui.pointer_up(close_r.x + close_r.w * 0.5f, close_r.y + close_r.h * 0.5f);
        if (ui.open_cfx_window_count() != 0u) {
            std::fprintf(stderr, "FAIL [%s]: clicking [x] did not close window\n", pname.c_str());
            return 25;
        }

        /* 2h. Delete plugin from track via [×] on strip */
        if (!ui.press("st.0.0.fx.0.rm") || ui.track_fx_count(0u) != 0u || e.track_cfx_count(0u) != 0u) {
            std::fprintf(stderr, "FAIL [%s]: removing plugin from track failed\n", pname.c_str());
            return 26;
        }
        ++passed_plugins;
    }

    e.stop();
    std::printf("PASS: test_daw_all_50_cfx_plugins_live_e2e (%d/50 .cfx capsules live DSP + UI drag/wheel/bypass/close/MIDI + rt_alloc==0 + 0 NaN + 0 click-through)\n",
                passed_plugins);
    return 0;
}
