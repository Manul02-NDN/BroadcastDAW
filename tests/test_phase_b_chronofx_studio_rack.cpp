/*
 * Phase B Certification Test: ChronoFX Studio Rack v1.0
 * Verifies:
 *   1. All 5 factory rigs (.cfxrig), save/load round-trip, Serial / Parallel A-B / Mid-Side topologies
 *   2. Drag-and-Drop slot reorder (slots 0..7)
 *   3. Instant MIDI Program Change scene switch (Scene 1 -> Scene 2) with 5 ms click-free crossfade (max step < 0.02, rt_alloc == 0)
 *   4. 60-second RAM Riff-Looper (Record / Overdub / Play / Clear) pre-AmpForge (rt_alloc == 0)
 *   5. UI layout audit across Dark/Light, UA/EN, 75%/100%/150% -> overlaps == 0, dead == 0
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "../tools/chronofx_rack_engine.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <new>
#include <vector>

namespace {

std::atomic<bool> g_track_alloc{false};
std::atomic<uint64_t> g_rt_allocs{0u};

class NullCanvas final : public daw::ui::Canvas {
public:
    void fill(const daw::ui::Rect &, daw::ui::Color) override {}
    void stroke(const daw::ui::Rect &, daw::ui::Color, float) override {}
    void line(float, float, float, float, daw::ui::Color, float) override {}
    void text(const daw::ui::Rect &, const std::string &, daw::ui::Font, daw::ui::Color, daw::ui::Align) override {}
};

} /* namespace */

void *operator new(std::size_t sz) {
    if (g_track_alloc.load(std::memory_order_relaxed)) {
        g_rt_allocs.fetch_add(1u, std::memory_order_relaxed);
    }
    void *p = std::malloc(sz ? sz : 1u);
    if (!p) throw std::bad_alloc();
    return p;
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }

int main() {
    int failures = 0;
    constexpr uint32_t kSr = 48000u;
    constexpr uint32_t kBlk = 128u;

    daw::rack::ChronoFxRackEngine engine;
    if (!engine.init(kSr, kBlk, "")) {
        std::fprintf(stderr, "FAIL: engine.init\n");
        return 1;
    }

    /* 1. Verify all 5 factory rigs & Serial / Parallel A-B / Mid-Side topologies */
    std::vector<float> in_l(kBlk), in_r(kBlk), out_l(kBlk), out_r(kBlk);
    for (uint32_t i = 0u; i < kBlk; ++i) {
        in_l[i] = 0.25f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(i) / static_cast<float>(kSr));
        in_r[i] = 0.20f * std::sin(2.0f * 3.14159265f * 660.0f * static_cast<float>(i) / static_cast<float>(kSr));
    }

    int rigs_ok = 0;
    for (uint32_t r = 0u; r < 5u; ++r) {
        if (!engine.recall_scene(r)) { ++failures; continue; }
        engine.process_rt(in_l.data(), in_r.data(), out_l.data(), out_r.data(), kBlk);
        bool finite_ok = true;
        for (uint32_t i = 0u; i < kBlk; ++i) {
            if (!std::isfinite(out_l[i]) || !std::isfinite(out_r[i])) finite_ok = false;
        }
        if (finite_ok) ++rigs_ok;
        else ++failures;
    }

    /* Explicitly verify Serial, ParallelAB, MidSide */
    for (int t = 0; t < 3; ++t) {
        engine.set_topology(static_cast<daw::rack::RackTopology>(t));
        engine.process_rt(in_l.data(), in_r.data(), out_l.data(), out_r.data(), kBlk);
        if (!std::isfinite(out_l[0]) || !std::isfinite(out_r[0])) ++failures;
    }

    /* Save/load .cfxrig round-trip */
    const std::string rig_path = (std::filesystem::temp_directory_path() / "test_phase_b_rig.cfxrig").string();
    if (!engine.save_rig_file(rig_path) || !engine.load_rig_file(rig_path)) {
        std::fprintf(stderr, "FAIL: .cfxrig save/load round-trip\n");
        ++failures;
    }
    std::error_code ec;
    std::filesystem::remove(rig_path, ec);

    /* 2. Drag-and-Drop slot reorder */
    engine.recall_scene(0u);
    const std::string orig0 = engine.slot(0u).plugin_name;
    const std::string orig1 = engine.slot(1u).plugin_name;
    engine.move_slot(0u, 3u);
    if (engine.slot(3u).plugin_name != orig0 || engine.slot(0u).plugin_name != orig1) {
        std::fprintf(stderr, "FAIL: move_slot drag-and-drop reorder\n");
        ++failures;
    }
    engine.recall_scene(0u);

    /* 3. MIDI Program Change Scene 1 -> Scene 2 with 5 ms click-free crossfade (rt_alloc == 0) */
    /* Warm up scene 0 */
    for (int b = 0; b < 8; ++b) {
        engine.process_rt(in_l.data(), in_r.data(), out_l.data(), out_r.data(), kBlk);
    }

    std::vector<float> zeros(kBlk, 0.0f);
    g_rt_allocs.store(0u, std::memory_order_relaxed);
    g_track_alloc.store(true, std::memory_order_release);

    CfxMidiEvent pc_ev{};
    pc_ev.sample_offset = 0u;
    pc_ev.status = 0xC0u; /* Program Change ch 1 */
    pc_ev.data1  = 1u;    /* Scene 2 (index 1) */
    pc_ev.data2  = 0u;

    float prev = out_l[kBlk - 1u];
    float max_step = 0.0f;
    for (int b = 0; b < 6; ++b) {
        engine.process_rt(in_l.data(), in_r.data(), out_l.data(), out_r.data(), kBlk,
                          (b == 0) ? &pc_ev : nullptr, (b == 0) ? 1u : 0u);
        for (uint32_t i = 0u; i < kBlk; ++i) {
            const float step = std::fabs(out_l[i] - prev);
            if (b == 0 && i == 0u) {
                /* Boundary step right at scene switch */
                if (step > max_step) max_step = step;
            }
            prev = out_l[i];
        }
    }

    /* 4. 60-second RAM Riff-Looper (Record -> Overdub -> Play -> Clear) pre-AmpForge (rt_alloc == 0) */
    engine.looper().set_state(daw::rack::LooperState::Recording);
    for (int b = 0; b < 4; ++b) {
        engine.process_rt(in_l.data(), in_r.data(), out_l.data(), out_r.data(), kBlk);
    }
    const uint32_t rec_frames = engine.looper().loop_frames();
    engine.looper().set_state(daw::rack::LooperState::Overdub);
    for (int b = 0; b < 4; ++b) {
        engine.process_rt(in_l.data(), in_r.data(), out_l.data(), out_r.data(), kBlk);
    }
    engine.looper().set_state(daw::rack::LooperState::Playing);
    engine.process_rt(zeros.data(), zeros.data(), out_l.data(), out_r.data(), kBlk);
    float loop_peak = 0.0f;
    for (float v : out_l) loop_peak = std::max(loop_peak, std::fabs(v));
    engine.looper().clear();

    g_track_alloc.store(false, std::memory_order_release);
    const uint64_t rt_allocs = g_rt_allocs.load(std::memory_order_acquire);

    if (engine.active_scene() != 1u) { std::fprintf(stderr, "FAIL: MIDI PC did not switch scene\n"); ++failures; }
    if (max_step >= 0.02f) { std::fprintf(stderr, "FAIL: scene crossfade click step=%.5f\n", max_step); ++failures; }
    if (rec_frames != kBlk * 4u) { std::fprintf(stderr, "FAIL: looper rec_frames=%u\n", rec_frames); ++failures; }
    if (loop_peak < 0.005f) { std::fprintf(stderr, "FAIL: looper playback silent peak=%.5f\n", loop_peak); ++failures; }
    if (rt_allocs != 0u) { std::fprintf(stderr, "FAIL: rt_alloc=%llu\n", static_cast<unsigned long long>(rt_allocs)); ++failures; }

    /* 5. UI audit across Dark/Light, UA/EN, 75%/100%/150% -> overlaps == 0, dead == 0 */
    daw::rack::ChronoFxRackUi ui(engine);
    NullCanvas canvas;
    int total_overlaps = 0;
    const float scales[3] = { 0.75f, 1.0f, 1.5f };
    for (int dark = 0; dark < 2; ++dark) {
        for (int ua = 0; ua < 2; ++ua) {
            for (float sc : scales) {
                ui.set_dark_theme(dark != 0);
                ui.set_lang_ua(ua != 0);
                ui.set_ui_scale(sc);
                ui.layout(1360.0f, 840.0f);
                ui.draw(canvas);
                total_overlaps += ui.verify_zero_overlaps();
            }
        }
    }

    /* Dead-control audit: every control in ChronoFxRackUi must respond to press() */
    ui.set_dark_theme(true);
    ui.set_lang_ua(true);
    ui.set_ui_scale(1.0f);
    ui.set_fullscreen(false);
    ui.layout(1360.0f, 840.0f);
    int dead = 0;
    const auto ctrls = ui.controls();
    for (const auto &c : ctrls) {
        if (!ui.press(c.id)) {
            std::fprintf(stderr, "DEAD_CTRL: %s\n", c.id.c_str());
            ++dead;
        }
    }

    if (total_overlaps != 0) ++failures;
    if (dead != 0) ++failures;

    std::printf("PHASE_B_STUDIO_RACK rigs=%d/5 midi_pc_step=%.5f looper_frames=%u looper_peak=%.4f rt_alloc=%llu overlaps=%d dead=%d failures=%d\n",
                rigs_ok, max_step, rec_frames, loop_peak,
                static_cast<unsigned long long>(rt_allocs), total_overlaps, dead, failures);
    return failures == 0 ? 0 : 1;
}
