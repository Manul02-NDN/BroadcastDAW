#include "ui/daw_ui.hpp"
#include "alloc_hook.hpp"
#include <lanvid/fs_utf8.hpp>

#include <cmath>
#include <cstdio>
#include <filesystem>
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

    constexpr uint32_t kN = 256u;
    std::vector<int32_t> in0(kN, 0), in1(kN, 0), out0(kN, 0), out1(kN, 0);
    const int32_t *in_p[2] = { in0.data(), in1.data() };
    int32_t *out_p[2] = { out0.data(), out1.data() };
    int64_t ts_ns = 0;
    auto run_blocks = [&](int cnt) {
        for (int b = 0; b < cnt; ++b) {
            e.process(in_p, 2u, out_p, 2u, kN, ts_ns);
            ts_ns += 5333333LL;
        }
    };

    DawUi ui(e);
    ui.layout(1600.0f, 940.0f);

    /* 1. Clean default launch: 0 tracks -> add 2 clean tracks Доріжка 1..2, 0 FX, 0 sends, no template names */
    if (ui.visible_tracks().size() != 0u) {
        std::fprintf(stderr, "FAIL: expected 0 tracks on fresh empty project, got %zu\n", ui.visible_tracks().size());
        return 2;
    }
    ui.press("mixer.empty.add_ch");
    ui.press("add.ch.quick");
    if (ui.visible_tracks().size() != 2u) {
        std::fprintf(stderr, "FAIL: expected 2 clean tracks after adding, got %zu\n", ui.visible_tracks().size());
        return 2;
    }
    for (uint32_t i = 0u; i < 2u; ++i) {
        const std::string expected = "Доріжка " + std::to_string(i + 1u);
        if (ui.track_name(i) != expected) {
            std::fprintf(stderr, "FAIL: track %u expected '%s', got '%s'\n", i, expected.c_str(), ui.track_name(i).c_str());
            return 3;
        }
        if (ui.track_fx_count(i) != 0u || ui.track_send_count(i) != 0u) {
            std::fprintf(stderr, "FAIL: track %u not empty (fx=%zu, sends=%zu)\n", i, ui.track_fx_count(i), ui.track_send_count(i));
            return 4;
        }
        if (e.track(i).p.eq_on.load() || e.track(i).p.gate_on.load() || e.track(i).p.comp_on.load()) {
            std::fprintf(stderr, "FAIL: track %u has pre-enabled DSP\n", i);
            return 5;
        }
        if (std::fabs(e.track(i).p.fader_db.load()) > 1e-4f) {
            std::fprintf(stderr, "FAIL: track %u fader not 0.0 dB\n", i);
            return 6;
        }
    }

    /* 2. Add 3 more clean tracks -> Доріжка 1..5 */
    for (int k = 0; k < 3; ++k) {
        ui.press("add.ch.quick");
    }
    if (ui.visible_tracks().size() != 5u) {
        std::fprintf(stderr, "FAIL: expected 5 tracks after adding 3, got %zu\n", ui.visible_tracks().size());
        return 7;
    }
    for (uint32_t i = 0u; i < 5u; ++i) {
        const std::string expected = "Доріжка " + std::to_string(i + 1u);
        if (ui.track_name(i) != expected || ui.track_fx_count(i) != 0u || ui.track_send_count(i) != 0u) {
            std::fprintf(stderr, "FAIL: track %u not clean empty\n", i);
            return 8;
        }
    }

    /* 3. Inline Cyrillic renaming */
    ui.begin_rename_track(0u);
    for (int i = 0; i < 32; ++i) ui.key_backspace();
    ui.key_text("Вокал Олени");
    ui.key_enter();
    if (ui.track_name(0u) != "Вокал Олени") {
        std::fprintf(stderr, "FAIL: rename track 0 got '%s'\n", ui.track_name(0u).c_str());
        return 9;
    }

    /* 4. Dynamic FX: add 2 .cfx capsules via popover, bypass, remove all -> rt_alloc == 0 */
    if (!ui.press("st.0.0.fx.empty_add") || ui.active_popover() != PopoverKind::AddFxMenu) {
        std::fprintf(stderr, "FAIL: AddFxMenu did not open\n");
        return 10;
    }
    if (!ui.press("fxmenu.item.0") || ui.track_fx_count(0u) != 1u || e.track_cfx_count(0u) != 1u) {
        std::fprintf(stderr, "FAIL: adding .cfx plugin failed (fx=%zu, cfx=%zu)\n", ui.track_fx_count(0u), e.track_cfx_count(0u));
        return 11;
    }
    ui.press("st.0.0.fx.add");
    ui.press("fxmenu.cat.2");
    if (!ui.press("fxmenu.item.0") || ui.track_fx_count(0u) != 2u || e.track_cfx_count(0u) != 2u) {
        std::fprintf(stderr, "FAIL: adding 2nd .cfx plugin failed\n");
        return 12;
    }
    ui.press("st.0.0.fx.0.b");
    if (!ui.track_fx_slots(0u)[0].bypassed) {
        std::fprintf(stderr, "FAIL: FX bypass toggle failed\n");
        return 13;
    }

    /* Run RT block with active .cfx capsules and check rt_alloc == 0 */
    e.track(0u).test_gen_mode.store(1u, std::memory_order_relaxed);
    const uint64_t alloc0 = AllocProbe::count().load(std::memory_order_relaxed);
    run_blocks(8);
    const uint64_t alloc1 = AllocProbe::count().load(std::memory_order_relaxed);
    if (alloc1 != alloc0) {
        std::fprintf(stderr, "FAIL: rt_alloc != 0 with .cfx capsules (%llu)\n", static_cast<unsigned long long>(alloc1 - alloc0));
        return 14;
    }

    /* Remove both FX -> back to 0 */
    ui.press("st.0.0.fx.0.rm");
    ui.press("st.0.0.fx.0.rm");
    if (ui.track_fx_count(0u) != 0u || e.track_cfx_count(0u) != 0u) {
        std::fprintf(stderr, "FAIL: removing FX failed (fx=%zu, cfx=%zu)\n", ui.track_fx_count(0u), e.track_cfx_count(0u));
        return 15;
    }

    /* 5. Dynamic Sends: verify silence on Aux 1 -> add Aux 1 -> real signal -> delete Aux 1 -> silence */
    run_blocks(8);
    (void)e.bus(kBusAux0).ml.take_peak();
    run_blocks(4);
    const float aux_before = e.bus(kBusAux0).ml.take_peak();
    if (aux_before > 1e-5f) {
        std::fprintf(stderr, "FAIL: Aux 1 should be silent before adding send, got %.6f\n", aux_before);
        return 16;
    }

    if (!ui.press("st.0.0.snd.empty_add") || ui.active_popover() != PopoverKind::AddSendMenu) {
        std::fprintf(stderr, "FAIL: AddSendMenu did not open\n");
        return 17;
    }
    if (!ui.press("sndmenu.item.0") || ui.track_send_count(0u) != 1u) {
        std::fprintf(stderr, "FAIL: adding Aux 1 send failed\n");
        return 18;
    }
    run_blocks(12);
    const float aux_active = e.bus(kBusAux0).ml.take_peak();
    if (aux_active < 0.01f) {
        std::fprintf(stderr, "FAIL: Aux 1 did not receive real signal after adding send (%.6f)\n", aux_active);
        return 19;
    }
    ui.press("st.0.0.snd.0.pre");
    if (!ui.track_send_slots(0u)[0].pre_fader) {
        std::fprintf(stderr, "FAIL: Send Pre/Post toggle failed\n");
        return 20;
    }
    ui.press("st.0.0.snd.0.rm");
    if (ui.track_send_count(0u) != 0u) {
        std::fprintf(stderr, "FAIL: removing Aux 1 send failed\n");
        return 21;
    }
    run_blocks(12);
    (void)e.bus(kBusAux0).ml.take_peak();
    run_blocks(6);
    const float aux_after = e.bus(kBusAux0).ml.take_peak();
    if (aux_after > 1e-5f) {
        std::fprintf(stderr, "FAIL: Aux 1 not silent after removing send (%.6f)\n", aux_after);
        return 22;
    }

    /* 6. .bdshow persistence roundtrip with Cyrillic name, FX, Send, and Module */
    ui.add_track_fx_cfx(0u, "ChronoQ-24");
    ui.add_track_send(0u, SendTargetKind::Aux, 0u, -3.0f, true);
    const std::string tmp_dir = lanvid::fs::path_to_utf8(std::filesystem::temp_directory_path()) + "/Тест_Чистих_Доріжок.bdshow";
    std::error_code ec;
    std::filesystem::remove_all(lanvid::fs::utf8_to_path(tmp_dir), ec);

    if (!ui.save_project_to(tmp_dir, err)) {
        std::fprintf(stderr, "FAIL: save_project_to failed: %s\n", err.c_str());
        return 23;
    }
    ui.new_project_reset();
    if (ui.track_name(0u) != "Доріжка 1" || ui.track_fx_count(0u) != 0u || ui.track_send_count(0u) != 0u) {
        std::fprintf(stderr, "FAIL: new_project_reset did not clear track 0\n");
        return 24;
    }
    if (!ui.load_project_from(tmp_dir, err)) {
        std::fprintf(stderr, "FAIL: load_project_from failed: %s\n", err.c_str());
        return 25;
    }
    std::filesystem::remove_all(lanvid::fs::utf8_to_path(tmp_dir), ec);

    if (ui.track_name(0u) != "Вокал Олени" || ui.track_fx_count(0u) != 1u ||
        ui.track_fx_slots(0u)[0].name != "ChronoQ-24" || ui.track_send_count(0u) != 1u) {
        std::fprintf(stderr, "FAIL: .bdshow reload mismatch (name='%s', fx=%zu, snd=%zu)\n",
                     ui.track_name(0u).c_str(), ui.track_fx_count(0u), ui.track_send_count(0u));
        return 26;
    }

    /* 7. Zero text duplication across 100%, 125%, 150% DPI with popovers */
    const float scales[3] = { 1.0f, 1.25f, 1.50f };
    for (float sc : scales) {
        ui.layout(1600.0f / sc, 940.0f / sc);
        TextAuditCanvas canvas;
        ui.draw(canvas);
        if (canvas.count_exact_dups() != 0) {
            std::fprintf(stderr, "FAIL: text duplication at scale %.2f (%d)\n", sc, canvas.count_exact_dups());
            return 27;
        }
        ui.press("st.0.0.fx.add");
        canvas.draws.clear();
        ui.draw(canvas);
        if (canvas.count_exact_dups() != 0) {
            std::fprintf(stderr, "FAIL: AddFxMenu text duplication at scale %.2f\n", sc);
            return 28;
        }
        ui.press("st.0.0.snd.add");
        canvas.draws.clear();
        ui.draw(canvas);
        if (canvas.count_exact_dups() != 0) {
            std::fprintf(stderr, "FAIL: AddSendMenu text duplication at scale %.2f\n", sc);
            return 29;
        }
        ui.key_escape();
    }

    e.stop();
    std::printf("PASS: test_daw_clean_empty_tracks_dynamic_fx_sends_rename (5 clean tracks, Cyrillic rename, FX/Sends add+remove+rt_alloc==0, .bdshow roundtrip, 0 text dups)\n");
    return 0;
}
