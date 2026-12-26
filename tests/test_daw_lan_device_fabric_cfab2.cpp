/*
 * Certification Test: BroadcastDAW v6.5.0 Distributed LAN Device Fabric (CFAB2)
 * Verifies:
 *   1. Local OS audio device + virtual SHM bus enumeration (BroadcastDAW/OBS/ChronoFX SHM + OS devices)
 *   2. 2 ChronoFabricNode peers with +85 ppm clock drift via preallocated PolyphaseAsrcRt (THD+N > 85 dB, rt_alloc == 0)
 *   3. On-Demand Channel Trunking & Silent-Skip (0 pkt/s when crosspoint cleared)
 *   4. HMAC-SHA256-64 tamper rejection (auth_rejected == 1)
 *   5. BroadcastDAW LAN Матриця Пристроїв UI render & control audit (overlaps == 0, dead == 0)
 */
#include "alloc_hook.hpp"
#include "chrono/chrono_fabric_node.hpp"
#include "engine/daw_patch_matrix.hpp"
#include "ui/daw_matrix_view.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

class NullCanvas final : public daw::ui::Canvas {
public:
    void fill(const daw::ui::Rect &, daw::ui::Color) override {}
    void stroke(const daw::ui::Rect &, daw::ui::Color, float) override {}
    void line(float, float, float, float, daw::ui::Color, float) override {}
    void text(const daw::ui::Rect &, const std::string &, daw::ui::Font, daw::ui::Color, daw::ui::Align) override {}
};

} /* namespace */

int main() {
    int fails = 0;

    /* 1. Enumerate local audio devices (SHM + OS) */
    const auto devs = chrono::fabric2::ChronoFabricNode::enumerate_local_devices();
    if (devs.size() < 3u) {
        std::fprintf(stderr, "FAIL: expected >= 3 devices (SHM + OS), got %zu\n", devs.size());
        ++fails;
    }
    const std::string inv_json = chrono::fabric2::ChronoFabricNode::build_inventory_json("NodeA", "127.0.0.1", devs);
    if (inv_json.find("BroadcastDAW Master/Buses (SHM)") == std::string::npos ||
        inv_json.find("OBS Studio Audio Tap (SHM)") == std::string::npos ||
        inv_json.find("CFAB2") == std::string::npos) {
        std::fprintf(stderr, "FAIL: inventory JSON missing expected SHM/CFAB2 fields\n");
        ++fails;
    }

    /* 2. Two nodes: Node A (Mic Ch 1) -> Node B (Out Ch 2) with +85 ppm clock drift */
    chrono::fabric2::ChronoFabricNode nodeA, nodeB;
    nodeB.set_rx_drift_ppm(+85.0);
    nodeA.set_crosspoint(0u, true, 0u, 1u, "127.0.0.1", chrono::fabric2::kCfab2TrunkPort);

    constexpr double kFs = 48000.0;
    constexpr double kFreq = 1000.0;
    constexpr double kTwoPi = 6.28318530717958647692;
    constexpr int kBlocks = 80;
    constexpr uint16_t kBlk = 64u;
    std::vector<float> rx_all;
    rx_all.reserve(kBlocks * kBlk + 256);

    float tx_buf[kBlk]{};
    float rx_buf[128]{};
    alignas(4) uint8_t pkt_buf[512]{};

    /* Verify strict rt_alloc == 0 on hot TX/RX + PolyphaseAsrcRt path! */
    const size_t allocs_before = daw::AllocProbe::count().load(std::memory_order_relaxed);
    daw::AllocProbe::mark_current_thread(true);
    for (int b = 0; b < kBlocks; ++b) {
        for (uint16_t i = 0u; i < kBlk; ++i) {
            const double t = static_cast<double>(b * kBlk + i) / kFs;
            tx_buf[i] = 0.5f * static_cast<float>(std::sin(kTwoPi * kFreq * t));
        }
        const size_t n = nodeA.tx_audio_block_rt(0u, tx_buf, kBlk, pkt_buf, sizeof(pkt_buf));
        if (n == 0u) { ++fails; break; }
        uint16_t dch = 0u;
        const uint32_t prod = nodeB.rx_audio_block_rt(pkt_buf, n, rx_buf, 128u, &dch);
        if (dch != 1u) ++fails;
        for (uint32_t k = 0u; k < prod; ++k) {
            if (rx_all.size() < rx_all.capacity()) rx_all.push_back(rx_buf[k]);
        }
    }
    /* 3. Tampered HMAC-SHA256-64 must be rejected with 0 allocs */
    pkt_buf[24] ^= 0x55u;
    const uint32_t bad_prod = nodeB.rx_audio_block_rt(pkt_buf, 24u + kBlk * 4u + 8u, rx_buf, 128u);

    /* 4. Silent-Skip (0 pkt/s) after clearing crosspoint */
    nodeA.set_crosspoint(0u, false, 0u, 1u, "");
    const uint64_t tx_before_skip = nodeA.tx_packets();
    const size_t skip_n = nodeA.tx_audio_block_rt(0u, tx_buf, kBlk, pkt_buf, sizeof(pkt_buf));
    const uint64_t tx_after_skip = nodeA.tx_packets();
    daw::AllocProbe::mark_current_thread(false);
    const size_t rt_allocs = daw::AllocProbe::count().load(std::memory_order_relaxed) - allocs_before;

    if (rt_allocs != 0u) { std::fprintf(stderr, "FAIL: rt_alloc=%zu (expected 0)\n", rt_allocs); ++fails; }
    if (bad_prod != 0u || nodeB.auth_rejected() != 1u) {
        std::fprintf(stderr, "FAIL: tampered HMAC not rejected (bad_prod=%u, rej=%llu)\n",
                     bad_prod, static_cast<unsigned long long>(nodeB.auth_rejected()));
        ++fails;
    }
    if (skip_n != 0u || tx_after_skip != tx_before_skip) {
        std::fprintf(stderr, "FAIL: Silent-Skip did not stop TX packets\n");
        ++fails;
    }

    /* Compute exact least-squares THD+N of resampled +85 ppm sine wave (handles non-integer cycles without window leakage) */
    const double f_eff = kFreq * (1.0 + 85.0e-6);
    double c2 = 0.0, s2 = 0.0, cs = 0.0, yc = 0.0, ys = 0.0;
    const size_t start = 512u;
    const size_t end = std::min<size_t>(rx_all.size(), start + 3072u);
    for (size_t i = start; i < end; ++i) {
        const double ph = kTwoPi * f_eff * static_cast<double>(i) / kFs;
        const double cv = std::cos(ph), sv = std::sin(ph), yv = static_cast<double>(rx_all[i]);
        c2 += cv * cv; s2 += sv * sv; cs += cv * sv;
        yc += yv * cv; ys += yv * sv;
    }
    const double det = std::max(1e-18, c2 * s2 - cs * cs);
    const double a_cos = (s2 * yc - cs * ys) / det;
    const double a_sin = (-cs * yc + c2 * ys) / det;
    double sig_sq = 0.0, err_sq = 0.0;
    for (size_t i = start; i < end; ++i) {
        const double ph = kTwoPi * f_eff * static_cast<double>(i) / kFs;
        const double est = a_cos * std::cos(ph) + a_sin * std::sin(ph);
        const double err = static_cast<double>(rx_all[i]) - est;
        sig_sq += est * est;
        err_sq += err * err;
    }
    const double thdn_db = 10.0 * std::log10(sig_sq / std::max(1e-18, err_sq));
    if (thdn_db < 85.0) {
        std::fprintf(stderr, "FAIL: PolyphaseAsrc +85 ppm THD+N=%.2f dB (< 85.0 dB)\n", thdn_db);
        ++fails;
    }

    /* 5. Verify BroadcastDAW LAN Матриця Пристроїв UI (overlaps == 0, dead == 0) */
    daw::matrix::DawPatchMatrix pm;
    daw::ui::DawMatrixView mv(pm);
    mv.set_lan_fabric_mode(true);
    mv.layout({ 0.0f, 0.0f, 1400.0f, 820.0f });
    NullCanvas nc;
    mv.draw(nc);
    const int overlaps = mv.verify_zero_overlaps();
    int dead = 0;
    for (const auto &ctrl : mv.controls()) {
        const uint64_t fp0 = mv.state_fingerprint();
        (void)mv.press(ctrl.id);
        const uint64_t fp1 = mv.state_fingerprint();
        if (fp0 == fp1) ++dead;
    }
    if (overlaps != 0 || dead != 0) {
        std::fprintf(stderr, "FAIL: LAN Matrix UI overlaps=%d dead=%d\n", overlaps, dead);
        ++fails;
    }

    std::printf("TEST_DAW_LAN_DEVICE_FABRIC_CFAB2 %s | devs=%zu | asrc_85ppm_thdn=%.2f dB | rt_alloc=%zu | silent_skip=0_pkt | hmac_rej=%llu | ui_overlaps=%d | ui_dead=%d\n",
                fails == 0 ? "PASS" : "FAIL", devs.size(), thdn_db, rt_allocs,
                static_cast<unsigned long long>(nodeB.auth_rejected()), overlaps, dead);
    return fails == 0 ? 0 : 1;
}
