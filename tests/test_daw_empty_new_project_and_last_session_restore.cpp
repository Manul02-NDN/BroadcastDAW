/*
 * BroadcastDAW Step 2.1H Certification Test — Empty New Project & Full Last-Session Persistence:
 *   Scenario 1: Clean first launch & File -> New Project: 0 tracks, 0 clips, 0 plugins, 0 sends, 0 matrix routes,
 *               + Додати доріжку available in Mixer, Arrange, and DSP, 0 text dups & 0 crashes across all 8 views.
 *   Scenario 2: Rich session (3 Cyrillic tracks, IN/OUT/MON, faders/pan, 2 .cfx capsules with custom params + bypass,
 *               Aux 2 send -4.5 dB Pre, NLE clip, active view, window geometry) -> save_last_session ->
 *               destroy Engine+DawUi -> construct fresh Engine+DawUi -> restore_last_session -> verify 1-to-1 match!
 *   Scenario 3: File -> New Project (0 tracks) -> save_last_session -> restart -> verify 0 tracks preserved!
 * Copyright (c) 2026 BroadcastDAW / LanVid Contributors. Licensed under the MIT License.
 */
#include "ui/cfx_ui_shell.hpp"
#include "ui/daw_ui.hpp"
#include <lanvid/fs_utf8.hpp>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace {

using namespace daw;
using namespace daw::ui;

struct TextDraw { daw::ui::Rect r; std::string s; };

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
                const daw::ui::Rect &a = draws[i].r, &b = draws[j].r;
                const float ox = std::min(a.x + a.w, b.x + b.w) - std::max(a.x, b.x);
                const float oy = std::min(a.y + a.h, b.y + b.h) - std::max(a.y, b.y);
                if (ox > 4.0f && oy > 4.0f) ++dups;
            }
        }
        return dups;
    }
};

} /* namespace */

int main() {
    namespace fs = std::filesystem;
    const std::string sess_dir = lanvid::fs::path_to_utf8(fs::temp_directory_path()) + "/Тест_Сесії_DAW_21H";
    std::error_code ec;
    fs::remove_all(lanvid::fs::utf8_to_path(sess_dir), ec);

    /* ==================== SCENARIO 1: TRUE EMPTY NEW PROJECT (0 TRACKS, 8 TABS SAFE) ==================== */
    {
        Engine e;
        SessionConfig cfg{};
        cfg.clock = ClockMode::Manual;
        cfg.sample_rate = 48000u;
        cfg.block = 256u;
        cfg.crosslink = false;
        std::string err;
        if (!e.start(cfg, err)) { std::fprintf(stderr, "FAIL: start 1: %s\n", err.c_str()); return 1; }

        DawUi ui(e);
        ui.layout(1600.0f, 940.0f);
        ui.enable_session_persistence(sess_dir);

        if (ui.visible_tracks().size() != 0u || e.active_track_count() != 0u) {
            std::fprintf(stderr, "FAIL S1: expected 0 tracks on fresh start, got vis=%zu active=%u\n",
                         ui.visible_tracks().size(), e.active_track_count());
            return 2;
        }
        if (!ui.nle_timeline().audio_clips().empty() || !ui.patch_matrix().routes().empty()) {
            std::fprintf(stderr, "FAIL S1: expected 0 NLE clips and 0 matrix routes on fresh start\n");
            return 3;
        }
        if (ui.project_name() != "Без назви" || !ui.project_path().empty()) {
            std::fprintf(stderr, "FAIL S1: unexpected project name/path\n");
            return 4;
        }

        /* Verify all 8 views render safely with 0 tracks and 0 text duplication */
        const View views[8] = {
            View::Mixer, View::Dsp, View::Automix, View::Mastering,
            View::System, View::Arrange, View::MobileIem, View::Matrix
        };
        for (View v : views) {
            ui.open_view(v);
            TextAuditCanvas canvas;
            ui.draw(canvas);
            if (canvas.count_exact_dups() != 0) {
                std::fprintf(stderr, "FAIL S1: text dups on view %u at 0 tracks (%d)\n",
                             static_cast<unsigned>(v), canvas.count_exact_dups());
                return 5;
            }
        }

        /* Verify + Додати доріжку works in Mixer, Arrange, and DSP */
        ui.open_view(View::Mixer);
        if (!ui.press("mixer.empty.add_ch") || ui.visible_tracks().size() != 1u) {
            std::fprintf(stderr, "FAIL S1: mixer.empty.add_ch failed\n");
            return 6;
        }
        ui.open_view(View::Arrange);
        if (!ui.press("nle.add_ch") || ui.visible_tracks().size() != 2u) {
            std::fprintf(stderr, "FAIL S1: nle.add_ch failed\n");
            return 7;
        }
        ui.new_project_reset();
        if (ui.visible_tracks().size() != 0u || e.active_track_count() != 0u) {
            std::fprintf(stderr, "FAIL S1: new_project_reset did not clear to 0 tracks\n");
            return 8;
        }
        ui.open_view(View::Dsp);
        if (!ui.press("dsp.empty.add_ch") || ui.visible_tracks().size() != 1u) {
            std::fprintf(stderr, "FAIL S1: dsp.empty.add_ch failed\n");
            return 9;
        }

        /* ==================== SCENARIO 2: BUILD RICH SESSION & SAVE ON CLOSE ==================== */
        ui.open_view(View::Mixer);
        ui.press("add.ch.quick");
        ui.press("add.ch.quick");
        if (ui.visible_tracks().size() != 3u) {
            std::fprintf(stderr, "FAIL S2: expected 3 tracks, got %zu\n", ui.visible_tracks().size());
            return 10;
        }
        ui.set_track_name(0u, "Мікрофон Ведучого");
        ui.set_track_name(1u, "Гітара");
        ui.set_track_name(2u, "Клавіші");

        e.set_input(0u, InKind::Hw, 0u);
        e.set_input(1u, InKind::Hw, 1u);
        e.track(0u).input_monitor.store(true, std::memory_order_relaxed);
        e.track(0u).arm.store(true, std::memory_order_relaxed);
        e.track(0u).p.fader_db.store(-3.5f, std::memory_order_relaxed);
        e.track(1u).p.fader_db.store(-6.0f, std::memory_order_relaxed);
        e.master_db.store(-1.5f, std::memory_order_relaxed);
        e.cue_dim.store(true, std::memory_order_relaxed);
        e.flush_routing();

        if (!ui.add_track_fx_cfx(0u, "ChronoQ-24") || !ui.add_track_fx_cfx(0u, "CompOpto-2ADual")) {
            std::fprintf(stderr, "FAIL S2: failed adding .cfx capsules\n");
            return 11;
        }
        /* Tweak live .cfx parameters & toggle bypass on slot 1 */
        if (auto sl0 = e.get_track_cfx(0u, 0u)) sl0->inst->set_param(11u, 4.5f); /* Band 1 Gain = +4.5 dB */
        if (auto sl1 = e.get_track_cfx(0u, 1u)) sl1->inst->set_param(0u, 0.77f); /* Peak Red = 0.77 */
        ui.toggle_track_fx_bypass(0u, 1u);

        /* Add Aux 2 send (-4.5 dB, Pre) */
        ui.add_track_send(0u, SendTargetKind::Aux, 1u, -4.5f, true);

        /* Add NLE clip */
        daw::nle::AudioClip cl{};
        cl.id = 1u;
        cl.track_index = 0u;
        cl.name = "Джингл_Ефір.wav";
        cl.source_path = "C:/Temp/Джингл_Ефір.wav";
        cl.timeline_start_smp = 48000u;
        cl.length_smp = 96000u;
        ui.nle_timeline().add_audio_clip(cl);

        ui.open_view(View::Arrange);
        DawUi::WindowGeometry g{ 120, 80, 1440, 860, false, true };
        ui.set_window_geometry(g);

        if (!ui.save_last_session(err)) {
            std::fprintf(stderr, "FAIL S2: save_last_session failed: %s\n", err.c_str());
            return 12;
        }
        e.stop();
    }

    /* ==================== SIMULATE APP RESTART: RESTORE SCENARIO 2 1-TO-1 ==================== */
    {
        Engine e2;
        SessionConfig cfg{};
        cfg.clock = ClockMode::Manual;
        cfg.sample_rate = 48000u;
        cfg.block = 256u;
        cfg.crosslink = false;
        std::string err;
        if (!e2.start(cfg, err)) { std::fprintf(stderr, "FAIL: start 2: %s\n", err.c_str()); return 13; }

        DawUi ui2(e2);
        ui2.layout(1600.0f, 940.0f);
        ui2.enable_session_persistence(sess_dir);
        if (!ui2.restore_last_session(err)) {
            std::fprintf(stderr, "FAIL S2: restore_last_session failed: %s\n", err.c_str());
            return 14;
        }

        if (ui2.visible_tracks().size() != 3u || e2.active_track_count() != 3u) {
            std::fprintf(stderr, "FAIL S2: expected 3 restored tracks, got %zu\n", ui2.visible_tracks().size());
            return 15;
        }
        if (ui2.track_name(0u) != "Мікрофон Ведучого" || ui2.track_name(1u) != "Гітара" || ui2.track_name(2u) != "Клавіші") {
            std::fprintf(stderr, "FAIL S2: Cyrillic track names mismatch ('%s', '%s', '%s')\n",
                         ui2.track_name(0u).c_str(), ui2.track_name(1u).c_str(), ui2.track_name(2u).c_str());
            return 16;
        }
        if (std::fabs(e2.track(0u).p.fader_db.load() - (-3.5f)) > 0.05f ||
            std::fabs(e2.master_db.load() - (-1.5f)) > 0.05f || !e2.cue_dim.load()) {
            std::fprintf(stderr, "FAIL S2: fader/master/dim restore mismatch\n");
            return 17;
        }
        const auto pl2 = e2.plan_copy();
        if (pl2.ch[0].in_kind != static_cast<uint8_t>(InKind::Hw) || !e2.track(0u).arm.load()) {
            std::fprintf(stderr, "FAIL S2: IN/ARM restore mismatch\n");
            return 18;
        }
        if (ui2.track_fx_count(0u) != 2u || e2.track_cfx_count(0u) != 2u) {
            std::fprintf(stderr, "FAIL S2: .cfx count restore mismatch (%zu)\n", ui2.track_fx_count(0u));
            return 19;
        }
        auto sl0 = e2.get_track_cfx(0u, 0u);
        auto sl1 = e2.get_track_cfx(0u, 1u);
        if (!sl0 || !sl1 || std::fabs(sl0->inst->get_param(11u) - 4.5f) > 0.01f ||
            std::fabs(sl1->inst->get_param(0u) - 0.77f) > 0.01f || !sl1->bypassed.load()) {
            std::fprintf(stderr, "FAIL S2: .cfx params/bypass restore mismatch\n");
            return 20;
        }
        if (ui2.track_send_count(0u) != 1u || ui2.track_send_slots(0u)[0].bus_idx != 1u ||
            !ui2.track_send_slots(0u)[0].pre_fader || std::fabs(ui2.track_send_slots(0u)[0].level_db - (-4.5f)) > 0.05f) {
            std::fprintf(stderr, "FAIL S2: Send Aux 2 restore mismatch\n");
            return 21;
        }
        if (ui2.nle_timeline().audio_clips().size() != 1u || ui2.view() != View::Arrange ||
            !ui2.window_geometry().valid || ui2.window_geometry().w != 1440) {
            std::fprintf(stderr, "FAIL S2: NLE clip / View / WindowGeometry restore mismatch\n");
            return 22;
        }

        /* ==================== SCENARIO 3: EMPTY NEW PROJECT PERSISTS ACROSS RESTART ==================== */
        ui2.new_project_reset();
        if (!ui2.save_last_session(err)) {
            std::fprintf(stderr, "FAIL S3: save empty session failed: %s\n", err.c_str());
            return 23;
        }
        e2.stop();
    }

    {
        Engine e3;
        SessionConfig cfg{};
        cfg.clock = ClockMode::Manual;
        cfg.sample_rate = 48000u;
        cfg.block = 256u;
        cfg.crosslink = false;
        std::string err;
        if (!e3.start(cfg, err)) { std::fprintf(stderr, "FAIL: start 3: %s\n", err.c_str()); return 24; }

        DawUi ui3(e3);
        ui3.layout(1600.0f, 940.0f);
        ui3.enable_session_persistence(sess_dir);
        if (!ui3.restore_last_session(err)) {
            std::fprintf(stderr, "FAIL S3: restore empty session failed: %s\n", err.c_str());
            return 25;
        }
        if (ui3.visible_tracks().size() != 0u || e3.active_track_count() != 0u ||
            !ui3.nle_timeline().audio_clips().empty()) {
            std::fprintf(stderr, "FAIL S3: empty project was NOT preserved after restart (vis=%zu)\n",
                         ui3.visible_tracks().size());
            return 26;
        }
        e3.stop();
    }

    fs::remove_all(lanvid::fs::utf8_to_path(sess_dir), ec);
    std::printf("PASS: test_daw_empty_new_project_and_last_session_restore (S1: 0-track clean start + 8 views, S2: full 3-track Cyrillic + .cfx params + sends + NLE + view + window restore, S3: 0-track persistence)\n");
    return 0;
}
