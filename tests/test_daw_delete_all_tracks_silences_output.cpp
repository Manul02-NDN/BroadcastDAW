/*
 * BroadcastDAW Step 2.1E Certification Test — Zero Ghost Audio After Deleting Tracks:
 *   1) Feed live -12.0 dBFS 1 kHz sine into HW In 1+2 with active tracks -> verify signal on HW Out & Main PGM
 *   2) Delete ALL tracks one-by-one via DawUi::remove_strip (the exact user action) down to 0 tracks:
 *      - Run 20 audio blocks -> verify ABSOLUTE SILENCE (max_abs_sample == 0) on HW Out & Main PGM,
 *        active_track_count() == 0, zero OOB on UI draw/layout, and rt_alloc == 0!
 *      - Raw hardware input meter inside AudioMenu still honestly reports -12.0 dBFS at the jack.
 *   3) Click "+ Додати доріжку" (mixer.empty.add_ch / add.ch) from empty 0-track state, assign HW In 1 ->
 *      verify live audio cleanly returns!
 * 100% Sovereign MIT C++20. Zero third-party SDK headers.
 * Copyright (c) 2026 BroadcastDAW / LanVid Contributors. Licensed under the MIT License.
 */
#include "alloc_hook.hpp"
#include "engine/daw_engine.hpp"
#include "ui/daw_ui.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {
class NullCanvas final : public daw::ui::Canvas {
public:
    void set_scale(float) override {}
    void fill(const daw::ui::Rect &, daw::ui::Color) override {}
    void stroke(const daw::ui::Rect &, daw::ui::Color, float) override {}
    void fill_rounded(const daw::ui::Rect &, float, daw::ui::Color) override {}
    void stroke_rounded(const daw::ui::Rect &, float, daw::ui::Color, float) override {}
    void line(float, float, float, float, daw::ui::Color, float) override {}
    void text(const daw::ui::Rect &, const std::string &, daw::ui::Font, daw::ui::Color, daw::ui::Align) override {}
};
} /* namespace */

int main() {
    int failures = 0;

    daw::Engine eng;
    daw::SessionConfig sc{};
    sc.clock = daw::ClockMode::Manual;
    sc.sample_rate = 48000u;
    sc.block = 256u;
    sc.crosslink = false;
    std::string err;
    if (!eng.start(sc, err)) {
        std::fprintf(stderr, "FAIL: Engine::start manual failed: %s\n", err.c_str());
        return 1;
    }

    daw::ui::DawUi ui(eng);
    ui.layout(1600.0f, 940.0f);
    ui.press("mixer.empty.add_ch");
    ui.press("add.ch.quick");

    /* 1. Assign HW In 1+2 to Track 0 and Track 1 + set Solo on Track 0 to also test phantom-Solo cleanup */
    eng.set_input(0u, daw::InKind::Hw, 0u);
    eng.set_input(1u, daw::InKind::Hw, 1u);
    eng.track(0u).input_monitor.store(true);
    eng.track(1u).input_monitor.store(true);
    eng.track(0u).p.solo.store(true);
    eng.flush_routing();

    constexpr uint32_t kN = 256u;
    std::vector<int32_t> in0(kN, 0), in1(kN, 0), out0(kN, 0), out1(kN, 0);
    const int32_t *in_p[2] = { in0.data(), in1.data() };
    int32_t *out_p[2] = { out0.data(), out1.data() };
    const float amp12 = std::pow(10.0f, -12.0f / 20.0f);
    double ph = 0.0;
    const double dphi = 6.283185307179586 * 1000.0 / 48000.0;

    auto feed_blocks = [&](int count) -> int32_t {
        int32_t max_out = 0;
        for (int b = 0; b < count; ++b) {
            for (uint32_t i = 0u; i < kN; ++i) {
                const int32_t s = daw::f_to_s24(amp12 * static_cast<float>(std::sin(ph)));
                in0[i] = s;
                in1[i] = s;
                ph += dphi;
            }
            eng.process(in_p, 2u, out_p, 2u, kN, static_cast<int64_t>(b) * 5333333LL);
            for (uint32_t i = 0u; i < kN; ++i) {
                max_out = std::max(max_out, std::max(std::abs(out0[i]), std::abs(out1[i])));
            }
        }
        return max_out;
    };

    const int32_t before_del_max = feed_blocks(20);
    if (before_del_max < 500000) {
        std::fprintf(stderr, "FAIL: expected live signal before deleting tracks (max=%d)\n", before_del_max);
        ++failures;
    }

    /* 2. Delete ALL visible tracks via real UI 'X' button ("st.0.<idx>.rm") just like a user clicking! */
    for (int guard = 0; guard < 64 && !ui.visible_tracks().empty(); ++guard) {
        const uint32_t idx = ui.visible_tracks().front();
        if (!ui.press("st.0." + std::to_string(idx) + ".rm")) {
            std::fprintf(stderr, "FAIL: could not click st.0.%u.rm\n", idx);
            ++failures;
            break;
        }
    }
    if (!ui.visible_tracks().empty() || eng.active_track_count() != 0u) {
        std::fprintf(stderr, "FAIL: expected 0 tracks after deletion (ui=%zu engine=%u)\n",
                     ui.visible_tracks().size(), eng.active_track_count());
        ++failures;
    }

    /* Render UI in 0-track state to guarantee zero OOB / crash */
    NullCanvas cv;
    ui.tick();
    ui.draw(cv);

    /* Run 20 blocks (skip first 4 blocks for any 5 ms crossfade tail to settle to exact 0) + check rt_alloc == 0 */
    (void)feed_blocks(5);
    const uint64_t a0 = daw::AllocProbe::count().load(std::memory_order_relaxed);
    const int32_t after_del_max = feed_blocks(20);
    const uint64_t rt_allocs = daw::AllocProbe::count().load(std::memory_order_relaxed) - a0;

    if (after_del_max != 0) {
        std::fprintf(stderr, "FAIL: ghost audio remained after deleting all tracks! max_abs=%d (expected 0)\n", after_del_max);
        ++failures;
    }
    if (rt_allocs != 0u) {
        std::fprintf(stderr, "FAIL: rt_allocs=%llu (expected 0)\n", static_cast<unsigned long long>(rt_allocs));
        ++failures;
    }
    /* Raw hardware input diagnostic meter must still see -12.0 dBFS at the physical jack */
    const float raw_db = eng.hw_input_peak_dbfs();
    if (std::fabs(raw_db - (-12.0f)) > 0.35f) {
        std::fprintf(stderr, "FAIL: raw hw input meter should still see -12.0 dBFS (got %.2f)\n", raw_db);
        ++failures;
    }

    /* 3. Add a new track from empty 0-track state via UI, assign HW In 1 -> verify audio cleanly returns! */
    ui.press("menu.add");
    ui.press("add.ch");
    if (ui.visible_tracks().size() != 1u || eng.active_track_count() != 1u) {
        std::fprintf(stderr, "FAIL: add track from 0-track state failed (ui=%zu eng=%u)\n",
                     ui.visible_tracks().size(), eng.active_track_count());
        ++failures;
    } else {
        const uint32_t new_idx = ui.visible_tracks().front();
        eng.set_input(new_idx, daw::InKind::Hw, 0u);
        eng.flush_routing();
        const int32_t restored_max = feed_blocks(20);
        if (restored_max < 500000) {
            std::fprintf(stderr, "FAIL: audio did not return after adding new track (max=%d)\n", restored_max);
            ++failures;
        }
    }

    eng.stop();
    std::printf("DAW_DELETE_ALL_TRACKS_SILENCE before=%d after=%d raw_db=%.2f rt_alloc=%llu failures=%d %s\n",
                before_del_max, after_del_max, raw_db, static_cast<unsigned long long>(rt_allocs),
                failures, failures == 0 ? "PASS" : "FAIL");
    return failures == 0 ? 0 : 1;
}
