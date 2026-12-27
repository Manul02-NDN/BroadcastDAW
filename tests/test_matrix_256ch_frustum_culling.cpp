/*
 * test_matrix_256ch_frustum_culling — BroadcastDAW ARCH-02B 256-Channel & Frustum Culling Certification
 *
 * Verifies:
 *   1. 256-channel expansion constants across matrix & console subsystems (uint16_t 256 != 0).
 *   2. 4 expanded 256-channel devices on both axes (1024 x 1024 = 1,048,576 cells) with 512+ active routes.
 *   3. Bit-exact 0.0 dB unity routing on high channels 64..255 (max_err == 0.0f) with rt_alloc == 0.
 *   4. CFB2 FLAG_TILE_PCM24 (0x0002u) 8-ch x 48-frame tile packet == 1188 bytes, roundtrip + Silent-Skip + rt_alloc == 0.
 *   5. UI overlaps == 0 and dead == 0 across DawMatrixView controls.
 *   6. 200-frame 1080p render benchmark at 1024 x 1024 expanded grid: avg frame time < 2.0 ms/frame.
 *
 * 100% Sovereign MIT C++20. Zero third-party SDKs.
 */
#include "chrono/chrono_fabric_node.hpp"
#include "engine/bus_graph.hpp"
#include "engine/console_cluster.hpp"
#include "engine/daw_patch_matrix.hpp"
#include "engine/snapshots_actions.hpp"
#include "engine/solo_monitor.hpp"
#include "engine/talkback_afv.hpp"
#include "ui/daw_matrix_view.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <string>
#include <vector>

namespace {

std::atomic<bool>     g_rt_guard{false};
std::atomic<uint64_t> g_rt_allocs{0u};

} /* namespace */

void *operator new(std::size_t sz) {
    if (g_rt_guard.load(std::memory_order_relaxed)) {
        g_rt_allocs.fetch_add(1u, std::memory_order_relaxed);
    }
    void *p = std::malloc(sz ? sz : 1u);
    if (!p) throw std::bad_alloc();
    return p;
}

void operator delete(void *p) noexcept {
    std::free(p);
}

void operator delete(void *p, std::size_t) noexcept {
    std::free(p);
}

namespace {

class BenchCanvas final : public daw::ui::Canvas {
public:
    uint64_t draw_calls = 0u;
    void fill(const daw::ui::Rect &, daw::ui::Color) override { ++draw_calls; }
    void stroke(const daw::ui::Rect &, daw::ui::Color, float) override { ++draw_calls; }
    void line(float, float, float, float, daw::ui::Color, float) override { ++draw_calls; }
    void text(const daw::ui::Rect &, const std::string &, daw::ui::Font, daw::ui::Color, daw::ui::Align) override { ++draw_calls; }
    void fill_rounded(const daw::ui::Rect &, float, daw::ui::Color) override { ++draw_calls; }
    void stroke_rounded(const daw::ui::Rect &, float, daw::ui::Color, float) override { ++draw_calls; }
    void text_angled(float, float, float, const std::string &, daw::ui::Font, daw::ui::Color) override { ++draw_calls; }
};

int g_failures = 0;

void check(bool cond, const char *msg) {
    if (!cond) {
        std::printf("FAIL: %s\n", msg);
        ++g_failures;
    }
}

} /* namespace */

int main() {
    using namespace daw::matrix;
    using namespace daw::ui;
    using namespace chrono::fabric2;

    /* 1. Static 256-ch engine & uint16_t channel-count sanity */
    const uint16_t ch256 = 256u;
    check(ch256 == 256u && ch256 != 0u, "uint16_t 256 != 0");
    check(kDawMatrixMaxCh == 256u, "kDawMatrixMaxCh == 256");
    check(daw::monitor::kMaxSoloChannels == 256u, "kMaxSoloChannels == 256");
    check(daw::graph::GraphTopology::kGraphCh == 256u, "kGraphCh == 256");
    check(daw::cluster::kMaxClusterChans == 256u, "kMaxClusterChans == 256");
    check(daw::show::kSnapChannels == 256u, "kSnapChannels == 256");
    check(daw::monitor::kAfvMaxChannels == 256u, "kAfvMaxChannels == 256");

    /* 2. Configure 4 expanded 256-channel devices on BOTH axes (1024 x 1024 = 1,048,576 cells) */
    DawPatchMatrix matrix;
    std::vector<MatrixGroup> src_groups, dst_groups;
    std::vector<MatrixChannelMeta> src_meta(1024u), dst_meta(1024u);
    const uint32_t colors[4] = { 0x38C172FFu, 0x4B8DF8FFu, 0xA371F7FFu, 0xE5A043FFu };
    for (uint32_t g = 0u; g < 4u; ++g) {
        src_groups.push_back({ "256ch Src Dev " + std::to_string(g + 1u), g * 256u, 256u, colors[g], false });
        dst_groups.push_back({ "256ch Dst Dev " + std::to_string(g + 1u), g * 256u, 256u, colors[g], false });
        for (uint32_t c = 0u; c < 256u; ++c) {
            src_meta[g * 256u + c].name = "D" + std::to_string(g + 1u) + " In " + std::to_string(c + 1u);
            dst_meta[g * 256u + c].name = "D" + std::to_string(g + 1u) + " Out " + std::to_string(c + 1u);
        }
    }
    matrix.configure_groups(std::move(src_groups), std::move(dst_groups), std::move(src_meta), std::move(dst_meta));
    matrix.set_loop_guard(false);

    /* Add 512 active routes across channels 0..255 and 256..511 */
    for (uint32_t c = 0u; c < 512u; ++c) {
        check(matrix.set_route(c, c, true, 0.0f), "set_route 0..511");
    }
    check(matrix.routes().size() == 512u, "512 active routes populated");

    /* 3. Bit-exact 0.0 dB unity routing on high channels 64..255 with rt_alloc == 0 */
    constexpr uint32_t kCh = 256u;
    constexpr uint32_t kFrames = 48u;
    std::vector<std::vector<float>> src_bufs(kCh, std::vector<float>(kFrames, 0.0f));
    std::vector<std::vector<float>> dst_bufs(kCh, std::vector<float>(kFrames, 0.0f));
    std::vector<const float *> src_ptrs(kCh, nullptr);
    std::vector<float *> dst_ptrs(kCh, nullptr);
    for (uint32_t c = 0u; c < kCh; ++c) {
        for (uint32_t f = 0u; f < kFrames; ++f) {
            src_bufs[c][f] = std::sin(0.05f * static_cast<float>(c + 1u) * static_cast<float>(f + 1u)) * 0.5f;
        }
        src_ptrs[c] = src_bufs[c].data();
        dst_ptrs[c] = dst_bufs[c].data();
    }

    g_rt_allocs.store(0u, std::memory_order_relaxed);
    g_rt_guard.store(true, std::memory_order_release);
    matrix.process_matrix_rt(src_ptrs.data(), kCh, dst_ptrs.data(), kCh, kFrames);
    g_rt_guard.store(false, std::memory_order_release);
    const uint64_t matrix_rt_alloc = g_rt_allocs.load(std::memory_order_relaxed);

    float max_err = 0.0f;
    for (uint32_t c = 64u; c < 256u; ++c) {
        for (uint32_t f = 0u; f < kFrames; ++f) {
            const float err = std::fabs(dst_bufs[c][f] - src_bufs[c][f]);
            if (err > max_err) max_err = err;
        }
    }
    check(max_err == 0.0f, "bit-exact unity max_err == 0 on ch 64..255");
    check(matrix_rt_alloc == 0u, "matrix process_matrix_rt rt_alloc == 0");

    /* 4. CFB2 FLAG_TILE_PCM24 (0x0002u) 8-ch x 48-frame tile packet == 1188 bytes + roundtrip + Silent-Skip */
    ChronoFabricNode cfab;
    uint32_t silent_pkts = 0u;
    g_rt_allocs.store(0u, std::memory_order_relaxed);
    g_rt_guard.store(true, std::memory_order_release);
    silent_pkts = cfab.tx_audio_block_rt(src_ptrs.data(), kCh, static_cast<uint16_t>(kFrames),
                                         [](const uint8_t *, size_t, uint32_t, uint16_t) {});
    g_rt_guard.store(false, std::memory_order_release);
    check(silent_pkts == 0u, "CFAB2 Silent-Skip emits 0 pkts when no crosspoints active");

    for (size_t i = 0u; i < 8u; ++i) {
        cfab.set_crosspoint(i, true, static_cast<uint16_t>(248u + i), static_cast<uint16_t>(248u + i), "127.0.0.1", 50219u);
    }
    uint8_t captured_pkt[2048]{};
    size_t captured_len = 0u;
    uint32_t tile_pkts = 0u;
    g_rt_allocs.store(0u, std::memory_order_relaxed);
    g_rt_guard.store(true, std::memory_order_release);
    tile_pkts = cfab.tx_audio_block_rt(src_ptrs.data(), kCh, static_cast<uint16_t>(kFrames),
                                       [&](const uint8_t *pkt, size_t len, uint32_t, uint16_t) {
                                           if (len <= sizeof(captured_pkt)) {
                                               std::memcpy(captured_pkt, pkt, len);
                                               captured_len = len;
                                           }
                                       });
    float rx_tile[8][kFrames]{};
    float *rx_tile_ptrs[8]{};
    for (int c = 0; c < 8; ++c) rx_tile_ptrs[c] = rx_tile[c];
    uint8_t rx_dst_chs[8]{};
    uint16_t rx_frames = 0u;
    const uint8_t rx_tc = cfab.rx_audio_tile_rt(captured_pkt, captured_len, rx_tile_ptrs, kFrames, rx_dst_chs, rx_frames);
    g_rt_guard.store(false, std::memory_order_release);
    const uint64_t cfab_rt_alloc = g_rt_allocs.load(std::memory_order_relaxed);

    check(tile_pkts == 1u, "8 routes to same peer batched into 1 FLAG_TILE_PCM24 packet");
    check(captured_len == 1188u, "CFB2 8-ch x 48-frame PCM24 packet == 1188 bytes");
    check(rx_tc == 8u && rx_frames == kFrames, "CFB2 tile decoded 8 ch x 48 frames");
    check(cfab_rt_alloc == 0u, "CFB2 tile TX+RX rt_alloc == 0");
    float max_pcm24_err = 0.0f;
    for (uint8_t c = 0u; c < 8u; ++c) {
        check(rx_dst_chs[c] == static_cast<uint8_t>(248u + c), "CFB2 tile dst_ch 248..255 preserved");
        for (uint32_t f = 0u; f < kFrames; ++f) {
            const float e = std::fabs(rx_tile[c][f] - src_bufs[248u + c][f]);
            if (e > max_pcm24_err) max_pcm24_err = e;
        }
    }
    check(max_pcm24_err < 1e-6f, "CFB2 24-bit PCM roundtrip error < 1e-6");

    /* 5. DawMatrixView 1080p layout, overlaps == 0, dead == 0, and 200-frame 1024x1024 frustum culling benchmark */
    DawMatrixView view(matrix);
    view.refresh_axes();
    view.layout({ 0.0f, 0.0f, 1920.0f, 1080.0f });
    check(view.visible_rows().size() == 1024u && view.visible_cols().size() == 1024u,
          "1024 x 1024 expanded axis rows/cols");

    const int overlaps = view.verify_zero_overlaps();
    check(overlaps == 0, "DawMatrixView overlaps == 0");

    /* Check dead == 0 on DawMatrixView controls (restore routes afterwards for benchmark) */
    int dead = 0;
    const auto ctrls_copy = view.controls();
    for (const auto &ctrl : ctrls_copy) {
        const uint64_t fp0 = view.state_fingerprint();
        (void)view.press(ctrl.id);
        const uint64_t fp1 = view.state_fingerprint();
        if (fp0 == fp1) {
            std::printf("DEAD control: %s\n", ctrl.id.c_str());
            ++dead;
        }
    }
    check(dead == 0, "DawMatrixView dead == 0");

    /* Restore expanded 1024x1024 state with 512 routes for the 200-frame 1080p render benchmark */
    matrix.set_all_collapsed(false);
    view.set_active_only(false);
    view.set_stereo_pairs(false);
    view.set_density(MatrixDensity::Standard);
    matrix.clear_routes();
    for (uint32_t c = 0u; c < 512u; ++c) matrix.set_route(c, c, true, 0.0f);
    view.refresh_axes();
    view.layout({ 0.0f, 0.0f, 1920.0f, 1080.0f });

    BenchCanvas canvas;
    constexpr int kBenchFrames = 200;
    const auto t0 = std::chrono::steady_clock::now();
    for (int f = 0; f < kBenchFrames; ++f) {
        view.scroll_to_norm(static_cast<float>(f % 50) / 50.0f, static_cast<float>((f * 3) % 50) / 50.0f);
        view.draw(canvas);
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double total_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    const double avg_ms = total_ms / static_cast<double>(kBenchFrames);
    check(avg_ms < 2.0, "1024x1024 frustum culling avg frame time < 2.0 ms/frame");

    const uint64_t total_rt_alloc = matrix_rt_alloc + cfab_rt_alloc;
    std::printf("MATRIX_256CH_FRUSTUM_CERT grid=1024x1024 cells=1048576 routes=512 avg_ms_per_frame=%.4f "
                "max_err=%.6f rt_alloc=%llu overlaps=%d dead=%d cfb2_pkt_bytes=%zu pcm24_err=%.2e draw_calls=%llu\n",
                avg_ms, static_cast<double>(max_err), static_cast<unsigned long long>(total_rt_alloc),
                overlaps, dead, captured_len, static_cast<double>(max_pcm24_err),
                static_cast<unsigned long long>(canvas.draw_calls));
    std::printf("%s test_matrix_256ch_frustum_culling failures=%d\n",
                g_failures == 0 ? "PASS" : "FAIL", g_failures);
    return g_failures == 0 ? 0 : 1;
}
