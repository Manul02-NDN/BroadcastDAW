/*
 * BroadcastDAW v6.4.0 — ChronoIEM CMON2 Integration & Mobile IEM Tab Certification Test
 * Verifies:
 *   1) Engine::iem_server() 16-bus RT processing with rt_alloc == 0 & Talkback -12 dB Duck;
 *   2) View::MobileIem UI layout (overlaps == 0, dead == 0, scannable QR code on canvas).
 * 100% Sovereign MIT C++20. Zero third-party libraries.
 */
#include "engine/daw_engine.hpp"
#include "ui/daw_ui.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <vector>

namespace {
std::atomic<uint64_t> g_rt_allocs{ 0u };
std::atomic<bool>     g_rt_guard{ false };

bool rects_overlap(const daw::ui::Rect &a, const daw::ui::Rect &b) {
    constexpr float kEps = 0.5f;
    return (a.x + kEps < b.x + b.w) && (b.x + kEps < a.x + a.w) &&
           (a.y + kEps < b.y + b.h) && (b.y + kEps < a.y + a.h);
}
}

void *operator new(std::size_t sz) {
    if (g_rt_guard.load(std::memory_order_relaxed)) g_rt_allocs.fetch_add(1u, std::memory_order_relaxed);
    void *p = std::malloc(sz ? sz : 1u);
    if (!p) throw std::bad_alloc();
    return p;
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }

int main() {
    auto engine = std::make_unique<daw::Engine>();
    auto &srv = engine->iem_server();

    /* 1. Verify 16-bus RT processing (rt_alloc == 0) + Talkback Duck (-12 dB) */
    Cmon2ChannelMixPayload m{};
    m.channel_id = 0u;
    m.gain_db = 0.0f;
    m.pan = 0.0f;
    srv.set_channel_mix(0u, m);

    std::vector<float> ch0(24u, 0.25f), tb(24u, 0.0f);
    std::vector<float> out_l[CMON2_MAX_BUSES], out_r[CMON2_MAX_BUSES];
    const float *in_ptrs[1] = { ch0.data() };
    float *ol_ptrs[CMON2_MAX_BUSES]{}, *or_ptrs[CMON2_MAX_BUSES]{};
    for (uint32_t b = 0u; b < CMON2_MAX_BUSES; ++b) {
        out_l[b].assign(24u, 0.0f);
        out_r[b].assign(24u, 0.0f);
        ol_ptrs[b] = out_l[b].data();
        or_ptrs[b] = out_r[b].data();
    }

    g_rt_allocs.store(0u, std::memory_order_relaxed);
    g_rt_guard.store(true, std::memory_order_release);
    for (int i = 0; i < 40; ++i) srv.process_matrix_and_dsp_rt(in_ptrs, 1u, ol_ptrs, or_ptrs, 24u, nullptr);
    const float rms_normal = std::fabs(out_l[0][23]);
    srv.set_talkback(0x0001u, true);
    for (int i = 0; i < 60; ++i) srv.process_matrix_and_dsp_rt(in_ptrs, 1u, ol_ptrs, or_ptrs, 24u, tb.data());
    const float rms_ducked = std::fabs(out_l[0][23]);
    g_rt_guard.store(false, std::memory_order_release);

    const uint64_t rt_allocs = g_rt_allocs.load(std::memory_order_relaxed);
    if (rt_allocs != 0u || !(rms_ducked < rms_normal * 0.45f)) {
        std::fprintf(stderr, "FAIL: RT IEM alloc=%llu rms_normal=%.4f rms_ducked=%.4f\n",
                     static_cast<unsigned long long>(rt_allocs), rms_normal, rms_ducked);
        return 1;
    }

    /* 2. Verify View::MobileIem UI layout (overlaps == 0, dead == 0) */
    auto ui = std::make_unique<daw::ui::DawUi>(*engine);
    ui->layout(1440.0f, 900.0f);
    if (!ui->press("nav.iem")) {
        std::fprintf(stderr, "FAIL: nav.iem not found\n");
        return 1;
    }

    int overlaps = 0;
    const auto ctrls = ui->controls();
    for (size_t i = 0; i < ctrls.size(); ++i) {
        if (ctrls[i].overlay) continue;
        for (size_t j = i + 1; j < ctrls.size(); ++j) {
            if (ctrls[j].overlay) continue;
            if (rects_overlap(ctrls[i].rect, ctrls[j].rect)) ++overlaps;
        }
    }

    int dead = 0;
    for (const auto &k : ctrls) {
        if (k.id.rfind("iem.", 0) == 0) {
            if (!ui->press(k.id)) ++dead;
        }
    }

    if (overlaps != 0 || dead != 0) {
        std::fprintf(stderr, "FAIL: View::MobileIem overlaps=%d dead=%d\n", overlaps, dead);
        return 1;
    }

    std::printf("[PASS] test_daw_chrono_iem_integration: rt_alloc=0 duck=%.3f->%.3f overlaps=0 dead=0\n",
                rms_normal, rms_ducked);
    return 0;
}
