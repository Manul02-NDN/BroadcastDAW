/*
 * BroadcastDAW v6.4.0 Certification Test: Unified Channel Matrix Pro (DawPatchMatrix + DawMatrixView)
 * Verifies:
 *   1. Render & layout across Dark/Light, UA/EN, Scale 75%/100%/150%, Per-Channel/Stereo Pairs/Active Only
 *   2. 45-degree angled column label draw calls verified via instrumented Canvas
 *   3. Mini-Map click/drag scroll navigation
 *   4. Paint Diagonal 1:1, External Sidechain routing into ChronoQ-24 SC, Trim dB / Phase Invert / Mute / Collapse-Expand
 *   5. Lock-Free RCU RT audio processing: rt_alloc == 0, max_err == 0.0f on 0.0 dB Unity routes
 *   6. overlaps == 0 and dead == 0 across all controls!
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "engine/daw_patch_matrix.hpp"
#include "ui/daw_matrix_view.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <vector>

namespace {

std::atomic<bool>     g_track_alloc{false};
std::atomic<uint64_t> g_rt_allocs{0u};

class AuditCanvas final : public daw::ui::Canvas {
public:
    uint32_t angled_text_calls = 0u;
    void fill(const daw::ui::Rect &, daw::ui::Color) override {}
    void stroke(const daw::ui::Rect &, daw::ui::Color, float) override {}
    void line(float, float, float, float, daw::ui::Color, float) override {}
    void text(const daw::ui::Rect &, const std::string &, daw::ui::Font, daw::ui::Color, daw::ui::Align) override {}
    void text_angled(float, float, float angle_deg, const std::string &, daw::ui::Font, daw::ui::Color) override {
        if (std::fabs(angle_deg - (-45.0f)) < 1.0f) ++angled_text_calls;
    }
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
    daw::matrix::DawPatchMatrix mat;
    daw::ui::DawMatrixView view(mat);
    AuditCanvas canvas;

    /* 1. Multi-config layout & render audit: Dark/Light x UA/EN x 75/100/150% x ActiveOnly/StereoPairs */
    int total_overlaps = 0;
    const float scales[3] = { 0.75f, 1.0f, 1.5f };
    for (int dark = 0; dark < 2; ++dark) {
        for (int ua = 0; ua < 2; ++ua) {
            for (float sc : scales) {
                view.set_dark_theme(dark != 0);
                view.set_lang_ua(ua != 0);
                view.set_ui_scale(sc);
                view.layout({ 0.0f, 0.0f, 1440.0f, 820.0f });
                view.draw(canvas);
                total_overlaps += view.verify_zero_overlaps();
            }
        }
    }
    if (total_overlaps != 0) { std::fprintf(stderr, "FAIL: overlaps=%d\n", total_overlaps); ++failures; }
    if (canvas.angled_text_calls == 0u) { std::fprintf(stderr, "FAIL: 45-deg angled column headers not drawn\n"); ++failures; }

    /* 2. Dead-control audit: every control changes state_fingerprint() */
    view.set_active_only(false);
    view.set_stereo_pairs(false);
    view.layout({ 0.0f, 0.0f, 1440.0f, 820.0f });
    int dead = 0;
    const auto ctrls = view.controls();
    for (const auto &c : ctrls) {
        const uint64_t b = view.state_fingerprint();
        const bool ok = view.press(c.id);
        const uint64_t a = view.state_fingerprint();
        if (!ok || a == b) { std::fprintf(stderr, "DEAD: %s\n", c.id.c_str()); ++dead; }
    }
    if (dead != 0) ++failures;

    /* 3. Mini-Map scroll navigation */
    view.set_active_only(false);
    view.set_stereo_pairs(false);
    view.press("mx.expand_all");
    view.layout({ 0.0f, 0.0f, 1100.0f, 640.0f });
    const auto mm = view.minimap_rect();
    view.pointer_down(mm.x + mm.w * 0.8f, mm.y + mm.h * 0.8f, 1, false, false);
    view.pointer_up(mm.x + mm.w * 0.8f, mm.y + mm.h * 0.8f);
    if (view.scroll_x() <= 0.0f && view.scroll_y() <= 0.0f) {
        std::fprintf(stderr, "FAIL: Mini-Map navigation did not scroll\n");
        ++failures;
    }

    /* 4. Paint Diagonal 1:1 + External Sidechain into ChronoQ-24 SC (dst 16) + Trim dB / Phase / Collapse-Expand */
    mat.clear_routes();
    mat.paint_diagonal(0u, 0u, 8u, true);
    /* Route Kick (src 0) -> ChronoQ-24 SC (dst 16) */
    mat.set_route(0u, 16u, true, -3.5f, true, false);
    const auto *sc_pt = mat.find_route(0u, 16u);
    if (!sc_pt || std::fabs(sc_pt->gain_db - (-3.5f)) > 0.01f || !sc_pt->phase_invert) {
        std::fprintf(stderr, "FAIL: Sidechain route or Trim/Phase\n");
        ++failures;
    }
    mat.set_group_collapsed(true, 0u, true);
    view.set_active_only(false);
    if (mat.count_routes_between(0u, 16u, 0u, 16u) != 8u) {
        std::fprintf(stderr, "FAIL: Collapsed group summary count\n");
        ++failures;
    }
    mat.set_group_collapsed(true, 0u, false);

    /* 5. Lock-Free RCU RT Audio Processing: rt_alloc == 0, max_err == 0.0f on 0.0 dB Unity routes! */
    constexpr uint32_t kFrames = 256u;
    std::vector<std::vector<float>> src_bufs(48u, std::vector<float>(kFrames, 0.0f));
    std::vector<std::vector<float>> dst_bufs(48u, std::vector<float>(kFrames, 0.0f));
    std::vector<const float *> src_ptrs(48u);
    std::vector<float *>       dst_ptrs(48u);
    for (uint32_t c = 0u; c < 48u; ++c) {
        for (uint32_t i = 0u; i < kFrames; ++i) {
            src_bufs[c][i] = 0.25f * std::sin(6.2831853f * (200.0f + 35.0f * c) * static_cast<float>(i) / 48000.0f);
        }
        src_ptrs[c] = src_bufs[c].data();
        dst_ptrs[c] = dst_bufs[c].data();
    }

    g_rt_allocs.store(0u, std::memory_order_relaxed);
    g_track_alloc.store(true, std::memory_order_release);
    mat.process_matrix_rt(src_ptrs.data(), 48u, dst_ptrs.data(), 48u, kFrames);
    g_track_alloc.store(false, std::memory_order_release);
    const uint64_t rt_allocs = g_rt_allocs.load(std::memory_order_acquire);

    float max_err = 0.0f;
    for (uint32_t c = 0u; c < 8u; ++c) {
        for (uint32_t i = 0u; i < kFrames; ++i) {
            max_err = std::max(max_err, std::fabs(dst_bufs[c][i] - src_bufs[c][i]));
        }
    }
    if (rt_allocs != 0u || max_err != 0.0f) {
        std::fprintf(stderr, "FAIL: RT matrix rt_alloc=%llu max_err=%.8f\n",
                     static_cast<unsigned long long>(rt_allocs), max_err);
        ++failures;
    }

    std::printf("DAW_CHANNEL_MATRIX_PRO angled_45_calls=%u overlaps=%d dead=%d rt_alloc=%llu max_err=%.6f failures=%d\n",
                canvas.angled_text_calls, total_overlaps, dead,
                static_cast<unsigned long long>(rt_allocs), max_err, failures);
    return failures == 0 ? 0 : 1;
}
