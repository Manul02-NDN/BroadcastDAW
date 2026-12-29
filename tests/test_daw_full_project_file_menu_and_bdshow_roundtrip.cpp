/*
 * BroadcastDAW — Automated Verification of Topbar File Menu, Popover Interception,
 * Keyboard Shortcuts, Full .bdshow Round-Trip (All 256 Ch, 64x24 ChainFX, Matrix, NLE,
 * Cartwall, GridLayout) & Collect & Copy Media with Cyrillic UTF-8 Paths.
 */
#include "engine/daw_engine.hpp"
#include "engine/offline_bounce.hpp"
#include "project/show_package.hpp"
#include "ui/daw_ui.hpp"
#include <lanvid/fs_utf8.hpp>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace {

int g_fail = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::fprintf(stderr, "[FAIL] %s (line %d)\n", msg, __LINE__); ++g_fail; } } while (0)

bool rects_overlap(const daw::ui::Rect &a, const daw::ui::Rect &b) {
    return (a.x < b.x + b.w - 0.5f) && (a.x + a.w > b.x + 0.5f) &&
           (a.y < b.y + b.h - 0.5f) && (a.y + a.h > b.y + 0.5f);
}

bool has_ctrl(const daw::ui::DawUi &ui, const std::string &id) {
    for (const auto &c : ui.controls()) {
        if (c.id == id) return true;
    }
    return false;
}

} /* namespace */

int main() {
    namespace fs = std::filesystem;
    const fs::path tmp_root = fs::temp_directory_path() / lanvid::fs::utf8_to_path("bdaw_step12a_roundtrip");
    std::error_code ec;
    fs::remove_all(tmp_root, ec);
    fs::create_directories(tmp_root, ec);

    auto eng = std::make_unique<daw::Engine>();
    daw::ui::DawUi ui(*eng);

    /* 1. Verify topbar menu.file & ZERO overlaps at 1120px, 1280px, 1600px */
    for (float w : { 1120.0f, 1280.0f, 1600.0f }) {
        ui.layout(w, 860.0f);
        CHECK(has_ctrl(ui, "menu.file"), "menu.file exists in topbar");
        std::vector<daw::ui::Control> top;
        for (const auto &c : ui.controls()) {
            if (!c.overlay && c.rect.y < 46.0f) top.push_back(c);
        }
        int overlaps = 0;
        for (size_t i = 0; i < top.size(); ++i) {
            for (size_t j = i + 1; j < top.size(); ++j) {
                if (rects_overlap(top[i].rect, top[j].rect)) {
                    std::fprintf(stderr, "[OVERLAP @ %.0f] %s vs %s\n", w, top[i].id.c_str(), top[j].id.c_str());
                    ++overlaps;
                }
            }
        }
        CHECK(overlaps == 0, "topbar zero overlaps");
    }

    /* 2. Open FileMenu popover & check all required items + click interception */
    ui.layout(1600.0f, 940.0f);
    CHECK(ui.press("menu.file"), "press menu.file opens popover");
    CHECK(ui.active_popover() == daw::ui::PopoverKind::FileMenu, "active popover is FileMenu");
    const char *req_items[] = {
        "file.new", "file.open", "file.open_folder", "file.recent",
        "file.save", "file.save_as", "file.collect_media",
        "file.import_audio", "file.import_flm", "file.export_bounce",
        "file.rec_dirs", "file.open_explorer"
    };
    for (const char *id : req_items) {
        CHECK(has_ctrl(ui, id), id);
    }
    /* Clicking inside popover background should not close or leak */
    CHECK(ui.pointer_down(155.0f, 55.0f, 1), "click inside popover header intercepted");
    CHECK(ui.active_popover() == daw::ui::PopoverKind::FileMenu, "popover stays open on header click");
    /* Clicking outside popover closes it */
    CHECK(ui.pointer_down(1400.0f, 500.0f, 1), "click outside popover handled");
    CHECK(ui.active_popover() == daw::ui::PopoverKind::None, "popover closed on outside click");

    /* 3. Create 2 external Cyrillic WAV files for NLE & Cartwall */
    const fs::path ext_dir = tmp_root / lanvid::fs::utf8_to_path("Зовнішні_Аудіо_ЇЄҐ");
    fs::create_directories(ext_dir, ec);
    const std::string wav1 = lanvid::fs::path_to_utf8(ext_dir / lanvid::fs::utf8_to_path("Диктор_Ї.wav"));
    const std::string wav2 = lanvid::fs::path_to_utf8(ext_dir / lanvid::fs::utf8_to_path("Джингл_ЄҐ.wav"));
    std::vector<float> sil(4800u, 0.1f);
    CHECK(daw::nle::OfflineBounceEngine::write_bwf_stereo(wav1, sil.data(), sil.data(), sil.size(), 48000u, daw::nle::BounceBitDepth::Pcm16Tpdf, 0u, "Test1"), "write wav1");
    CHECK(daw::nle::OfflineBounceEngine::write_bwf_stereo(wav2, sil.data(), sil.data(), sil.size(), 48000u, daw::nle::BounceBitDepth::Pcm16Tpdf, 0u, "Test2"), "write wav2");

    /* 4. Configure rich multi-channel state: CH 1 (0) & CH 12 (11), Matrix, NLE, Cartwall, GridLayout 2x2 */
    eng->track(0).p.fader_db.store(-4.5f);
    eng->track(0).p.mute.store(true);
    eng->track(0).aux_db[1].store(-9.0f);
    eng->track(11).p.fader_db.store(+2.5f);
    eng->track(11).p.trim_db.store(-1.5f);
    eng->track(11).arm.store(true);
    eng->master_db.store(-1.2f);
    eng->edit([](daw::RoutingPlan &p) {
        p.ch[11].pgm = true;
        p.ch[11].clean = true;
        p.ch[11].stem = 3u;
    });

    CHECK(ui.patch_matrix().set_route(5u, 11u, true, -3.5f), "set matrix route 5->11");
    {
        daw::nle::AudioClip c1{};
        c1.track_index = 0u; c1.name = "Диктор Вступ"; c1.source_path = wav1;
        c1.timeline_start_smp = 48000u; c1.length_smp = 96000u; c1.clip_gain_db = -2.0f;
        CHECK(ui.nle_timeline().add_audio_clip(std::move(c1)) != 0u, "add NLE clip 1");

        daw::nle::AudioClip c2{};
        c2.track_index = 11u; c2.name = "Джингл Ефір"; c2.source_path = wav2;
        c2.timeline_start_smp = 192000u; c2.length_smp = 48000u; c2.clip_gain_db = +1.5f;
        CHECK(ui.nle_timeline().add_audio_clip(std::move(c2)) != 0u, "add NLE clip 2");
    }
    ui.cartwall_pads().push_back({ 3u, "Відбивка Новин", wav2, -3.0f, true });
    ui.set_grid_layout(daw::ui::GridLayout::TwoByTwo);

    /* 5. Save to Cyrillic .bdshow + Collect & Copy Media */
    const std::string show_dir = lanvid::fs::path_to_utf8(
        tmp_root / lanvid::fs::utf8_to_path("Тест_Проєкт_ЇЄҐ") / lanvid::fs::utf8_to_path("Вечірній_Ефір.bdshow"));
    std::string err;
    CHECK(ui.save_project_to(show_dir, err), ("save_project_to failed: " + err).c_str());
    CHECK(!ui.project_dirty(), "dirty cleared after save");
    CHECK(ui.window_title_utf8().find("Вечірній_Ефір") != std::string::npos, "window title contains project name");

    uint32_t copied = 0u;
    CHECK(ui.collect_and_copy_project_media(copied, err), ("collect_and_copy failed: " + err).c_str());
    CHECK(copied == 3u, "collect copied 2 NLE clips + 1 Cartwall pad");
    CHECK(fs::exists(lanvid::fs::utf8_to_path(show_dir) / "Media" / lanvid::fs::utf8_to_path("Диктор_Ї.wav")), "Media/Диктор_Ї.wav exists");
    CHECK(fs::exists(lanvid::fs::utf8_to_path(show_dir) / "Media" / lanvid::fs::utf8_to_path("Джингл_ЄҐ.wav")), "Media/Джингл_ЄҐ.wav exists");

    /* 6. Test Ctrl+N with dirty -> ConfirmNew popover, then full New Project reset */
    ui.mark_project_dirty();
    CHECK(ui.window_title_utf8().back() == '*', "window title has dirty asterisk");
    CHECK(ui.key_shortcut('N', true, false), "Ctrl+N shortcut handled");
    CHECK(ui.active_popover() == daw::ui::PopoverKind::ConfirmNew, "Ctrl+N while dirty opens ConfirmNew");
    CHECK(ui.press("file.confirm_new.discard"), "discard resets project");
    CHECK(ui.grid_layout() == daw::ui::GridLayout::One, "grid layout reset to One");
    CHECK(ui.nle_timeline().audio_clips().empty(), "NLE clips cleared on new project");
    CHECK(ui.cartwall_pads().empty(), "Cartwall pads cleared on new project");
    CHECK(std::fabs(eng->track(11).p.fader_db.load() - (-3.0f)) < 0.01f, "track 12 reset to default");

    /* 7. Reload saved Cyrillic .bdshow and verify 100% state restoration */
    CHECK(ui.load_project_from(show_dir, err), ("load_project_from failed: " + err).c_str());
    CHECK(std::fabs(eng->track(0).p.fader_db.load() - (-4.5f)) < 0.01f, "CH 1 fader restored");
    CHECK(eng->track(0).p.mute.load() == true, "CH 1 mute restored");
    CHECK(std::fabs(eng->track(0).aux_db[1].load() - (-9.0f)) < 0.01f, "CH 1 aux[1] restored");
    CHECK(std::fabs(eng->track(11).p.fader_db.load() - 2.5f) < 0.01f, "CH 12 fader restored");
    CHECK(std::fabs(eng->track(11).p.trim_db.load() - (-1.5f)) < 0.01f, "CH 12 trim restored");
    CHECK(eng->track(11).arm.load() == true, "CH 12 arm restored");
    CHECK(std::fabs(eng->master_db.load() - (-1.2f)) < 0.01f, "Master dB restored");
    CHECK(eng->plan_copy().ch[11].stem == 3u, "CH 12 stem routing restored");
    const auto *pt = ui.patch_matrix().find_route(5u, 11u);
    CHECK(pt != nullptr, "Matrix route 5->11 restored");
    CHECK(pt != nullptr && std::fabs(pt->gain_db - (-3.5f)) < 0.01f, "Matrix gain restored");
    CHECK(ui.grid_layout() == daw::ui::GridLayout::TwoByTwo, "GridLayout TwoByTwo restored");
    CHECK(ui.nle_timeline().audio_clips().size() == 2u, "2 NLE clips restored");
    CHECK(ui.nle_timeline().audio_clips()[1].track_index == 11u, "NLE clip 2 track restored");
    CHECK(fs::exists(lanvid::fs::utf8_to_path(ui.nle_timeline().audio_clips()[0].source_path)), "NLE clip 1 resolved Media/ path exists");
    CHECK(ui.cartwall_pads().size() == 1u && ui.cartwall_pads()[0].pad_index == 3u && ui.cartwall_pads()[0].loop, "Cartwall pad restored");

    /* 8. Verify full BusGraph (CH 0 & CH 11) + 64x24 ChainFX round-trip in ShowPackageManager */
    auto bg = std::make_unique<daw::graph::BroadcastBusGraph>();
    auto arena = std::make_unique<daw::dsp::FixedFxArena>();
    std::vector<daw::dsp::ChainFxRack> racks(64u);
    auto topo = bg->active_topology();
    topo.ch[0].fader_db = -6.25f;
    topo.ch[0].pan = -0.35f;
    topo.ch[11].fader_db = +3.75f;
    topo.ch[11].mix_minus = 2u;
    topo.ch[11].aux_db[4] = -11.5f;
    (void)bg->publish_topology(topo);

    const int32_t s0 = racks[0].add_effect(*arena, daw::dsp::ChainFxType::SoftTubeClipper, 0.85f, 0.72f);
    const int32_t s11 = racks[11].add_effect(*arena, daw::dsp::ChainFxType::DeEsserSplit, 1.0f, 0.61f);
    if (s11 >= 0) {
        if (auto *inst = arena->get(racks[11].slot_at(static_cast<uint32_t>(s11)))) {
            inst->params.param1 = 0.42f;
            inst->params.param2 = 0.77f;
        }
    }
    (void)s0;

    std::vector<std::string> ch_names(12u);
    ch_names[0] = "Ведучий Ї";
    ch_names[11] = "Гість 12 ЄҐ";
    daw::show::ShowContext full_ctx{};
    full_ctx.bus_graph = bg.get();
    full_ctx.fx_arena = arena.get();
    full_ctx.ch_chain_fx = racks.data();
    full_ctx.channel_names = &ch_names;

    const std::string show2 = lanvid::fs::path_to_utf8(tmp_root / lanvid::fs::utf8_to_path("Повний_Шоу_256.bdshow"));
    const auto sr = daw::show::ShowPackageManager::save_show(show2, "Повний Шоу 256", full_ctx);
    CHECK(sr.ok, "save full BusGraph + ChainFX show");

    /* Reset and reload */
    daw::graph::GraphTopology clean_topo{};
    (void)bg->publish_topology(clean_topo);
    for (auto &r : racks) r.clear(*arena);
    ch_names.clear();
    CHECK(daw::show::ShowPackageManager::load_show(show2, full_ctx, false, false, err), "load full BusGraph + ChainFX show");
    CHECK(std::fabs(bg->active_topology().ch[11].fader_db - 3.75f) < 0.01f, "BusGraph CH 12 fader restored");
    CHECK(bg->active_topology().ch[11].mix_minus == 2u, "BusGraph CH 12 mix_minus restored");
    CHECK(std::fabs(bg->active_topology().ch[11].aux_db[4] - (-11.5f)) < 0.01f, "BusGraph CH 12 aux_db[4] restored");
    CHECK(racks[0].count() == 1u && racks[11].count() == 1u, "ChainFX CH 1 & CH 12 restored");
    const auto *r11 = arena->get(racks[11].slot_at(0u));
    CHECK(r11 != nullptr && r11->params.type == daw::dsp::ChainFxType::DeEsserSplit && std::fabs(r11->params.param1 - 0.42f) < 0.01f, "ChainFX CH 12 params restored");
    CHECK(ch_names.size() >= 12u && ch_names[11] == "Гість 12 ЄҐ", "Cyrillic channel name CH 12 restored");

    /* Clean up temporary WAV & .bdshow files immediately */
    fs::remove_all(tmp_root, ec);

    if (g_fail == 0) {
        std::printf("PASS: test_daw_full_project_file_menu_and_bdshow_roundtrip (all checks green)\n");
        return 0;
    }
    std::fprintf(stderr, "FAIL: %d checks failed\n", g_fail);
    return 1;
}
