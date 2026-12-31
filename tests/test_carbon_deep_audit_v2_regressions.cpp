/*
 * BroadcastDAW — Carbon Deep Live Video Audit V2 Regression Certification Suite
 * Covers BUG_01, BUG_02, BUG_03, BUG_05, BUG_06, BUG_07, BUG_08, and BUG_14a/15:
 *   1. BUG_01: Drag & Drop WAV loads real PCM into NleTimelineEngine + lock-free Engine::process() RT playback (rt_alloc == 0).
 *   2. BUG_02: Offline Bounce ("nle.bounce") renders non-silent WAV from NLE clips without silent fallback overwrite.
 *   3. BUG_03 & BUG_05: Spacebar transport toggle works when !has_text_focus(), blocked during track rename, and advances position without ON AIR.
 *   4. BUG_06: Interactive 8-Band EQ graph node dragging updates frequency & gain smoothly.
 *   5. BUG_07: CatalogUnit == CfxUnit alignment across ChronoFX (.cfx) visual windows (Hz != dB, Pct != Ratio).
 *   6. BUG_08: Narrow < 980 px topbar & 4-column horizontal Master Dock zero-overlap verification (950x640 @ 100% and 980x660 @ 110%).
 *   7. BUG_14a/15: ChronoFxRackUi minimum width >= 1120x640 and immediate pointer_down label refresh.
 * Copyright (c) 2026 BroadcastDAW / LanVid Contributors. Licensed under the MIT License.
 */
#include "alloc_hook.hpp"
#include "disk/wav.hpp"
#include "engine/offline_bounce.hpp"
#include "../tools/chronofx_rack_engine.hpp"
#include "ui/cfx_ui_shell.hpp"
#include "ui/daw_ui.hpp"
#include <lanvid/fs_utf8.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace daw;
using namespace daw::ui;

bool rects_overlap(const daw::ui::Rect &a, const daw::ui::Rect &b) noexcept {
    constexpr float kEps = 1.0f;
    return (a.x + kEps < b.x + b.w) && (b.x + kEps < a.x + a.w) &&
           (a.y + kEps < b.y + b.h) && (b.y + kEps < a.y + a.h);
}

bool write_test_stereo_wav_16bit(const std::string &utf8_path, uint32_t sr, uint32_t frames) {
    std::ofstream f = lanvid::fs::open_ofstream_utf8(utf8_path, std::ios::binary | std::ios::trunc);
    if (!f.is_open()) return false;
    const uint32_t data_bytes = frames * 2u * 2u;
    const uint32_t riff_size  = 36u + data_bytes;
    auto w16 = [&](uint16_t v) { f.write(reinterpret_cast<const char *>(&v), 2); };
    auto w32 = [&](uint32_t v) { f.write(reinterpret_cast<const char *>(&v), 4); };

    f.write("RIFF", 4); w32(riff_size); f.write("WAVE", 4);
    f.write("fmt ", 4); w32(16u); w16(1u); w16(2u);
    w32(sr); w32(sr * 4u); w16(4u); w16(16u);
    f.write("data", 4); w32(data_bytes);

    for (uint32_t i = 0u; i < frames; ++i) {
        const float s = 0.55f * std::sin(2.0f * 3.1415926535f * 440.0f * static_cast<float>(i) / static_cast<float>(sr));
        const int16_t pcm = static_cast<int16_t>(std::clamp(s * 32767.0f, -32767.0f, 32767.0f));
        f.write(reinterpret_cast<const char *>(&pcm), 2);
        f.write(reinterpret_cast<const char *>(&pcm), 2);
    }
    return f.good();
}

int count_non_overlay_overlaps(const std::vector<Control> &ctrls) {
    int ov = 0;
    for (size_t i = 0; i < ctrls.size(); ++i) {
        if (ctrls[i].overlay || ctrls[i].rect.w <= 1.0f || ctrls[i].rect.h <= 1.0f) continue;
        for (size_t j = i + 1; j < ctrls.size(); ++j) {
            if (ctrls[j].overlay || ctrls[j].rect.w <= 1.0f || ctrls[j].rect.h <= 1.0f) continue;
            if (rects_overlap(ctrls[i].rect, ctrls[j].rect)) {
                std::fprintf(stderr, "OVERLAP: %s (%.1f,%.1f,%.1f,%.1f) vs %s (%.1f,%.1f,%.1f,%.1f)\n",
                             ctrls[i].id.c_str(), ctrls[i].rect.x, ctrls[i].rect.y, ctrls[i].rect.w, ctrls[i].rect.h,
                             ctrls[j].id.c_str(), ctrls[j].rect.x, ctrls[j].rect.y, ctrls[j].rect.w, ctrls[j].rect.h);
                ++ov;
            }
        }
    }
    return ov;
}

} /* namespace */

int main() {
    namespace fs = std::filesystem;
    int failures = 0;
    std::error_code ec;

    const fs::path tmp_dir = fs::temp_directory_path(ec) / lanvid::fs::utf8_to_path("Карбон_Регресія_DAW_ЇЄҐ");
    fs::remove_all(tmp_dir, ec);
    fs::create_directories(tmp_dir, ec);

    const std::string src_wav = lanvid::fs::path_to_utf8(tmp_dir / lanvid::fs::utf8_to_path(" Вхідний_Акорд_Їєґ.wav"));
    const std::string out_wav = lanvid::fs::path_to_utf8(tmp_dir / lanvid::fs::utf8_to_path("Зведення_PGM_Їєґ.wav"));
    if (!write_test_stereo_wav_16bit(src_wav, 48000u, 24000u)) {
        std::fprintf(stderr, "FAIL: write_test_stereo_wav_16bit\n");
        fs::remove_all(tmp_dir, ec);
        return 1;
    }

    {
        Engine e;
        SessionConfig cfg{};
        cfg.clock       = ClockMode::Manual;
        cfg.sample_rate = 48000u;
        cfg.block       = 256u;
        cfg.crosslink   = false;
        std::string err;
        if (!e.start(cfg, err)) {
            std::fprintf(stderr, "FAIL: Engine::start: %s\n", err.c_str());
            fs::remove_all(tmp_dir, ec);
            return 2;
        }

        DawUi ui(e);
        ui.layout(1480.0f, 920.0f);

        /* ====================================================================
         * 1. BUG_01: Drag & Drop WAV loads real PCM into NleTimelineEngine
         * ================================================================== */
        ui.handle_dropped_files({ src_wav });
        const auto &clips = ui.nle_timeline().audio_clips();
        if (clips.size() != 1u || !clips[0].pcm_l || clips[0].pcm_l->size() != 24000u) {
            std::fprintf(stderr, "FAIL BUG_01: NLE clip PCM not loaded (clips=%zu)\n", clips.size());
            ++failures;
        }

        /* ====================================================================
         * 2. BUG_05 & BUG_03: Spacebar transport guard + playback without ON AIR
         * ================================================================== */
        ui.begin_rename_track(0u);
        if (!ui.has_text_focus() || ui.toggle_transport_space()) {
            std::fprintf(stderr, "FAIL BUG_05: Spacebar must NOT toggle transport while renaming track!\n");
            ++failures;
        }
        ui.key_escape();
        if (ui.has_text_focus() || !ui.toggle_transport_space()) {
            std::fprintf(stderr, "FAIL BUG_05: Spacebar did not start transport when text focus cleared!\n");
            ++failures;
        }
        if (e.on_air()) {
            std::fprintf(stderr, "FAIL BUG_03: Playback started ON AIR unexpectedly\n");
            ++failures;
        }
        for (int w = 0; w < 80 && e.status().transport != TransportState::Playing; ++w) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        std::vector<int32_t> in0(256u, 0), in1(256u, 0), out0(256u, 0), out1(256u, 0);
        const int32_t *ins[2] = { in0.data(), in1.data() };
        int32_t *outs[2]      = { out0.data(), out1.data() };

        int32_t max_abs_out = 0;
        daw::AllocProbe::count().store(0u, std::memory_order_relaxed);
        for (int b = 0; b < 24; ++b) {
            e.process(ins, 2u, outs, 2u, 256u, static_cast<int64_t>(b) * 5333333ll);
            for (uint32_t i = 0u; i < 256u; ++i) {
                max_abs_out = std::max(max_abs_out, std::abs(out0[i]));
                max_abs_out = std::max(max_abs_out, std::abs(out1[i]));
            }
        }
        const uint64_t rt_allocs = daw::AllocProbe::count().load(std::memory_order_relaxed);

        if (rt_allocs != 0u) {
            std::fprintf(stderr, "FAIL BUG_01: rt_alloc=%llu during NLE RT playback!\n",
                         static_cast<unsigned long long>(rt_allocs));
            ++failures;
        }
        if (max_abs_out < (1 << 20)) {
            std::fprintf(stderr, "FAIL BUG_01: NLE RT playback output silent (max_abs_out=%d)\n", max_abs_out);
            ++failures;
        }
        ui.tick();
        if (e.status().position == 0u) {
            std::fprintf(stderr, "FAIL BUG_03: Engine transport position did not advance without ON AIR!\n");
            ++failures;
        }
        (void)ui.toggle_transport_space(); /* Stop playback cleanly */

        /* ====================================================================
         * 3. BUG_02: Offline Bounce (Ctrl+E / action_file_export_bounce) writes non-silent WAV
         * ================================================================== */
        ui.set_save_file_picker([&](const char *, const char *, const char *, const char *, const char *, const char *) {
            return out_wav;
        });
        if (!ui.key_shortcut('E', true, false)) {
            std::fprintf(stderr, "FAIL BUG_02: key_shortcut(Ctrl+E) returned false\n");
            ++failures;
        }
        std::vector<float> bl, br;
        uint32_t bsr = 0u;
        uint64_t btr = 0u;
        if (!daw::nle::OfflineBounceEngine::read_bwf_stereo(out_wav, bl, br, bsr, btr) || bl.empty()) {
            std::fprintf(stderr, "FAIL BUG_02: bounced WAV unreadable or empty\n");
            ++failures;
        } else {
            float bpeak = 0.0f;
            for (float v : bl) bpeak = std::max(bpeak, std::fabs(v));
            if (bpeak < 0.05f) {
                std::fprintf(stderr, "FAIL BUG_02: bounced WAV is silent (peak=%.6f)!\n", bpeak);
                ++failures;
            }
        }

        /* ====================================================================
         * 4. BUG_06: Interactive 8-Band EQ graph node dragging in View::Dsp
         * ================================================================== */
        ui.open_view(View::Dsp);
        ui.layout(1480.0f, 920.0f);
        float initial_gains[8]{};
        for (uint32_t bi = 0u; bi < 8u; ++bi) {
            initial_gains[bi] = e.track(0u).p.eq8.bands[bi].gain_db.load(std::memory_order_relaxed);
        }
        bool moved_eq = false;
        for (float probe_x = 240.0f; probe_x <= 720.0f && !moved_eq; probe_x += 30.0f) {
            for (float probe_y = 210.0f; probe_y <= 310.0f && !moved_eq; probe_y += 25.0f) {
                ui.pointer_down(probe_x, probe_y, 1, false);
                ui.pointer_move(probe_x + 40.0f, probe_y - 65.0f, true, false);
                ui.pointer_up(probe_x + 40.0f, probe_y - 65.0f);
                for (uint32_t bi = 0u; bi < 8u; ++bi) {
                    const float g = e.track(0u).p.eq8.bands[bi].gain_db.load(std::memory_order_relaxed);
                    if (std::fabs(g - initial_gains[bi]) > 1.5f) {
                        moved_eq = true;
                        break;
                    }
                }
            }
        }
        if (!moved_eq) {
            std::fprintf(stderr, "FAIL BUG_06: 8-Band EQ interactive graph node drag did not update band gain!\n");
            ++failures;
        }

        /* ====================================================================
         * 5. BUG_07: CatalogUnit == CfxUnit alignment across .cfx visual knobs
         * ================================================================== */
        ui.open_cfx_window("ChronoQ-24", nullptr);
        CfxStudioWindow *qwin = ui.active_cfx_window();
        if (!qwin || qwin->knobs.empty()) {
            std::fprintf(stderr, "FAIL BUG_07: ChronoQ-24 window knobs empty\n");
            ++failures;
        } else {
            bool saw_hz = false, saw_db = false;
            for (const auto &kn : qwin->knobs) {
                if (kn.unit == CfxUnit::Hz) saw_hz = true;
                if (kn.unit == CfxUnit::dB) saw_db = true;
            }
            if (!saw_hz || !saw_db) {
                std::fprintf(stderr, "FAIL BUG_07: ChronoQ-24 knob units shifted (saw_hz=%d saw_db=%d)\n",
                             saw_hz ? 1 : 0, saw_db ? 1 : 0);
                ++failures;
            }
        }
        ui.close_all_cfx_windows();

        /* ====================================================================
         * 6. BUG_08: Narrow < 980 px Topbar & Horizontal 4-Col Master Dock (0 overlaps)
         * ================================================================== */
        ui.open_view(View::Mixer);
        ui.layout(950.0f, 640.0f);
        const int ov_950 = count_non_overlay_overlaps(ui.controls());
        ui.key_shortcut('+', true, false); /* 105% */
        ui.key_shortcut('+', true, false); /* 110% */
        ui.layout(980.0f, 660.0f);
        const int ov_scaled = count_non_overlay_overlaps(ui.controls());
        if (ov_950 != 0 || ov_scaled != 0) {
            std::fprintf(stderr, "FAIL BUG_08: narrow layout overlaps (950=%d, 980@110%%=%d)\n", ov_950, ov_scaled);
            ++failures;
        }
    }

    /* ========================================================================
     * 7. BUG_14a / BUG_15: ChronoFxRackUi minimum width >= 1120x640 & click refresh
     * ====================================================================== */
    {
        daw::rack::ChronoFxRackEngine rack_eng;
        if (!rack_eng.init(48000u, 256u, "")) {
            std::fprintf(stderr, "FAIL BUG_14a: rack_eng.init\n");
            ++failures;
        } else {
            daw::rack::ChronoFxRackUi rack_ui(rack_eng);
            rack_ui.layout(640.0f, 460.0f); /* Extreme squeeze attempt */
            if (rack_ui.verify_zero_overlaps() != 0) {
                std::fprintf(stderr, "FAIL BUG_14a: ChronoFxRackUi overlaps on squeeze!\n");
                ++failures;
            }
            /* Find rack.topology button and click via pointer_down -> label must immediately update from Serial to Par A/B! */
            daw::ui::Rect topo_rect{};
            for (const auto &c : rack_ui.controls()) {
                if (c.id == "rack.topology") { topo_rect = c.rect; break; }
            }
            rack_ui.pointer_down(topo_rect.x + 10.0f, topo_rect.y + 10.0f, 1, false);
            std::string new_lbl;
            for (const auto &c : rack_ui.controls()) {
                if (c.id == "rack.topology") { new_lbl = c.label; break; }
            }
            if (new_lbl != "Par A/B") {
                std::fprintf(stderr, "FAIL BUG_15: pointer_down did not immediately refresh topology label (got '%s')\n",
                             new_lbl.c_str());
                ++failures;
            }
        }
    }

    /* Clean temporary WAV artifacts immediately per Global Rule 1 */
    fs::remove_all(tmp_dir, ec);

    std::printf("CARBON_DEEP_AUDIT_V2_REGRESSIONS failures=%d PASS=%d\n", failures, failures == 0 ? 1 : 0);
    return failures == 0 ? 0 : 1;
}
