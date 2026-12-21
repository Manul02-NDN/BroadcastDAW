/*
 * test_daw_crosslink_256ch_bitexact — full 256-channel BroadcastDAW 4.1 <-> CrossLink v1.0.2-ulac chain:
 *
 *   DAW A: 256 clips (track_001..256.wav) -> Unity Direct -> CrossLink Out 1..256 -> slot "DAW_BX_A"
 *   crosslink_node TX (--source virtual --shm-name DAW_BX_A --tx-blackout 3200:300) -> ULAC-256 L0 v3 + RAID-6 over UDP
 *   crosslink_node RX (--sink virtual --shm-name DAW_BX_B --timeline-lock 1) -> slot "DAW_BX_B"
 *   DAW B: CrossLink In 1..256 -> tracks 1..256 armed -> 24-bit RF64 Poly-WAV black-box recording
 *
 * Verifies:
 *   1. Poly-WAV RF64 recording of all 256 channels with 0 rec_overruns, 0 transfer underruns, 0 RT heap allocations;
 *   2. Deliberate 300 ms TX blackout (LINK_GAP) recovers to LIVE L0 BIT-EXACT;
 *   3. Sample-index ramp on track 256 proves timeline_shift_samples == 0 across the LINK_GAP, and all 256 tracks are
 *      100% bit-exact (max_err == 0) before and after the gap window.
 */
#include "alloc_hook.hpp"
#include "disk/poly_wav.hpp"
#include "disk/wav.hpp"
#include "engine/daw_engine.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace daw;
namespace fs = std::filesystem;

namespace {
fs::path test_root() {
    const char *d = std::getenv("DAW_TEST_DIR");
    return d != nullptr && *d != 0 ? fs::path(d) : fs::temp_directory_path();
}
constexpr uint32_t kTracks = 256u, kRate = 48000u;
constexpr double kSeconds = 8.0;

int32_t sample_of(uint32_t track, uint64_t i) {
    /* Non-zero ramp offset +1 so source sample 0 is distinct from digital zero silence */
    if (track + 1u == kTracks) return static_cast<int32_t>(((i + 1u) & 0x7FFFFFu)) - 0x400000;
    uint32_t s = static_cast<uint32_t>(i * 2654435761u) ^ (track * 0x9E3779B9u) ^ 0x5bd1e995u;
    s = s * 1664525u + 1013904223u;
    s = s * 1664525u + 1013904223u;
    return static_cast<int32_t>(s << 8) >> 8;
}
void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
} /* namespace */

int main() {
    const char *node = std::getenv("CROSSLINK_NODE");
    if (node == nullptr || !fs::exists(node)) {
        std::printf("CROSSLINK_NODE is not set to a crosslink_node binary\n");
        return 1;
    }
    const fs::path dir = test_root() / ("daw_bx_" + std::to_string(static_cast<long long>(mono_ns() % 1000000007LL)));
    const fs::path src_poly = dir / "src_256ch.wav", rec = dir / "rec";
    fs::create_directories(rec);
    const uint64_t frames = static_cast<uint64_t>(kSeconds * kRate);
    {
        disk::PolyFormat fmt;
        fmt.sample_rate = kRate;
        fmt.bits = 24u;
        fmt.map.resize(kTracks);
        for (uint32_t t = 0; t < kTracks; ++t) fmt.map[t] = static_cast<uint16_t>(t + 1u);
        fmt.bext.description = "256-ch Poly-WAV bit-exact reference";
        disk::PolyWavWriter pw;
        if (!pw.open(src_poly.string(), fmt)) {
            std::printf("cannot open Poly-WAV source\n");
            return 1;
        }
        constexpr uint32_t kGenChunk = 1024u;
        std::vector<int32_t> inter(static_cast<size_t>(kGenChunk) * kTracks);
        for (uint64_t p = 0; p < frames; p += kGenChunk) {
            const uint32_t k = static_cast<uint32_t>(std::min<uint64_t>(kGenChunk, frames - p));
            for (uint32_t f = 0; f < k; ++f)
                for (uint32_t t = 0; t < kTracks; ++t)
                    inter[static_cast<size_t>(f) * kTracks + t] = sample_of(t, p + f);
            if (!pw.write_frames(inter.data(), k)) {
                std::printf("cannot write Poly-WAV source\n");
                return 1;
            }
        }
        if (!pw.close()) {
            std::printf("cannot finalize Poly-WAV source\n");
            return 1;
        }
    }
    std::printf("sources: %u tracks x %.1f s, 24-bit Poly-WAV\n", kTracks, kSeconds);

    Engine a, b;
    SessionConfig ca;
    ca.clock = ClockMode::PureEngine;
    ca.sample_rate = kRate;
    ca.block = 256u;
    ca.cl_slot = "DAW_BX_A";
    ca.preroll_sec = 0.0;
    SessionConfig cb = ca;
    cb.cl_slot = "DAW_BX_B";
    cb.rec_dir = rec.string();
    cb.rec_format = RecFormat::PolyWav;
    cb.preroll_sec = 0.0;
    std::string err;
    if (!a.start(ca, err) || !b.start(cb, err)) { std::printf("engine start: %s\n", err.c_str()); return 1; }
    if (a.load_clips(src_poly.string(), err) != static_cast<int>(kTracks)) { std::printf("clips: %s\n", err.c_str()); return 1; }
    a.patch_cl_outputs(kTracks);
    b.patch_cl_inputs(kTracks);

    const std::string common = " --ch 256 --rate 48000 --quality L0 --fec raid6 --buffer locked --buffer-ms 12 --asrc bypass --timeline-lock 1 --log-ms 1000";
    io::NodeLauncher rx, tx;
    const std::string rx_log = (dir / "node_rx.log").string(), tx_log = (dir / "node_tx.log").string();
    if (!rx.start(node, "--mode rx --port 50218 --sink virtual --shm-name DAW_BX_B" + common, err, rx_log) ||
        !tx.start(node, "--mode tx --peer 127.0.0.1:50218 --source virtual --shm-name DAW_BX_A --tx-blackout 4200:300" + common, err, tx_log)) {
        std::printf("node: %s\n", err.c_str());
        return 1;
    }

    const auto tw = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - tw < std::chrono::seconds(10)) {
        if (a.status().cl_engine && b.status().link.engine_state == CL_LINK_LIVE_L0_EXACT) break;
        sleep_ms(10);
    }
    sleep_ms(400);
    std::printf("engines: A %s, B %s after %.2f s\n", link_state_label(a.status().link.engine_state), link_state_label(b.status().link.engine_state),
                std::chrono::duration<double>(std::chrono::steady_clock::now() - tw).count());
    const EngineStatus pa = a.status(), pb = b.status();
    AllocProbe::count() = 0u;
    b.record();
    const auto tr = std::chrono::steady_clock::now();
    for (int i = 0; i < 1000 && b.transport() != TransportState::Recording; ++i) sleep_ms(5);
    std::printf("B Poly-WAV recording after %.1f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tr).count());
    sleep_ms(100);
    a.play();
    const auto t0 = std::chrono::steady_clock::now();
    bool saw_exact = false, saw_gap = false, saw_exact_after_gap = false;
    crosslink::LinkTelemetry lb{};
    while (std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(static_cast<int>(kSeconds * 1000.0) + 600)) {
        sleep_ms(40);
        lb = b.status().link;
        if (lb.engine_state == CL_LINK_LIVE_L0_EXACT) {
            saw_exact = true;
            if (saw_gap) saw_exact_after_gap = true;
        }
        if (lb.engine_state == CL_LINK_GAP || lb.link_gaps > 0u) saw_gap = true;
    }
    b.stop_transport();
    a.stop_transport();
    for (int i = 0; i < 500 && (a.transport() != TransportState::Stopped || b.transport() != TransportState::Stopped); ++i) sleep_ms(5);
    const EngineStatus sa = a.status(), sb = b.status();
    const crosslink::LinkTelemetry la = sa.link;
    lb = sb.link;
    const uint64_t rt_alloc = AllocProbe::count().load();
    const std::string poly_path = b.last_recording();
    tx.stop();
    rx.stop();
    a.stop();
    b.stop();

    std::printf("DAW A: disk_max %.1f ms blocks %llu disk_underruns %llu late %llu tx_overruns %llu | node TX: %s wire %.2f Mbps\n",
                sa.disk_max_ms, static_cast<unsigned long long>(sa.blocks), static_cast<unsigned long long>(sa.disk_underruns),
                static_cast<unsigned long long>(sa.late_blocks), static_cast<unsigned long long>(sa.cl_tx_overruns),
                link_state_label(la.engine_state), la.wire_mbps);
    std::printf("DAW B: poly_chunk_max %.2f ms disk_max %.1f ms blocks %llu rec_overruns %llu late %llu rx_underruns %llu recorded %llu | node RX: %s fill %.3f ms gaps %u\n",
                sb.rec.max_chunk_ms, sb.disk_max_ms, static_cast<unsigned long long>(sb.blocks), static_cast<unsigned long long>(sb.rec_overruns),
                static_cast<unsigned long long>(sb.late_blocks), static_cast<unsigned long long>(sb.cl_rx_underruns),
                static_cast<unsigned long long>(sb.recorded_frames), link_state_label(lb.engine_state), lb.fill_ms, lb.link_gaps);

    /* Open recorded 256-ch Poly-WAV and verify bit-exact pre-gap + post-gap + timeline_shift_samples == 0 */
    disk::PolyWavReader pr;
    if (poly_path.empty() || !pr.open(poly_path) || pr.channels() != kTracks) {
        std::printf("FAIL: cannot open recorded Poly-WAV '%s' (ch=%u)\n", poly_path.c_str(), pr.channels());
        return 1;
    }
    const uint64_t rf = pr.frames();
    constexpr uint32_t kChunk = 4096u;
    std::vector<std::vector<int32_t>> chbuf(kTracks, std::vector<int32_t>(kChunk));
    std::vector<int32_t *> ptrs(kTracks);
    for (uint32_t c = 0; c < kTracks; ++c) ptrs[c] = chbuf[c].data();

    /* Pass 1: inspect ramp channel (track 256) to locate pre-gap span, single blackout span, and post-gap span */
    std::vector<int32_t> ramp(static_cast<size_t>(rf));
    {
        std::vector<int32_t *> ronly(kTracks, nullptr);
        ronly[kTracks - 1u] = ramp.data();
        uint64_t got = 0;
        while (got < rf) {
            ronly[kTracks - 1u] = ramp.data() + got;
            const uint32_t k = pr.read(ronly.data(), static_cast<uint32_t>(std::min<uint64_t>(kChunk, rf - got)));
            if (k == 0u) break;
            got += k;
        }
    }
    uint64_t r0 = UINT64_MAX;
    for (uint64_t i = 0; i + 4u < rf; ++i)
        if (ramp[i] != 0 && ramp[i + 1u] == ramp[i] + 1 && ramp[i + 2u] == ramp[i] + 2) { r0 = i; break; }
    if (r0 == UINT64_MAX) { std::printf("FAIL: no ramp signal in Poly-WAV\n"); return 1; }
    const uint64_t s0 = (static_cast<uint64_t>(ramp[r0] + 0x400000) - 1u) & 0x7FFFFFu;
    const int64_t off_pre = static_cast<int64_t>(s0) - static_cast<int64_t>(r0); /* source = rec_idx + off_pre */

    uint64_t r_end = rf;
    while (r_end > r0 && ramp[r_end - 1u] == 0) --r_end;
    if (static_cast<int64_t>(r_end) + off_pre > static_cast<int64_t>(frames))
        r_end = static_cast<uint64_t>(static_cast<int64_t>(frames) - off_pre);

    /* Find first deviation from pre-gap ramp (start of 300 ms blackout) and last deviation (end of PLC/fade-in) */
    uint64_t gap_first = UINT64_MAX, gap_last = 0u;
    for (uint64_t i = r0; i < r_end; ++i) {
        const uint64_t s_exp = static_cast<uint64_t>(static_cast<int64_t>(i) + off_pre);
        if (ramp[i] != sample_of(kTracks - 1u, s_exp)) {
            if (gap_first == UINT64_MAX) gap_first = i;
            gap_last = i;
        }
    }
    /* Compute actual post-gap timeline shift from the last 1.5 s of the overlap */
    int64_t timeline_shift = 999999;
    if (r_end > r0 + kRate) {
        const uint64_t tail_i = r_end - kRate / 2u;
        const uint64_t s_tail = (static_cast<uint64_t>(ramp[tail_i] + 0x400000) - 1u) & 0x7FFFFFu;
        const int64_t off_post = static_cast<int64_t>(s_tail) - static_cast<int64_t>(tail_i);
        timeline_shift = off_pre - off_post;
    }
    const double gap_span_ms = (gap_first != UINT64_MAX) ? (1000.0 * static_cast<double>(gap_last - gap_first + 1u) / kRate) : 0.0;

    /* Pass 2: verify all 256 tracks bit-for-bit across every sample outside [gap_first, gap_last] */
    pr.seek(0u);
    uint64_t compared = 0u, errors_outside = 0u;
    int64_t max_err_outside = 0;
    uint64_t pos = 0u;
    while (pos < r_end) {
        const uint32_t k = pr.read(ptrs.data(), static_cast<uint32_t>(std::min<uint64_t>(kChunk, r_end - pos)));
        if (k == 0u) break;
        for (uint32_t i = 0; i < k; ++i) {
            const uint64_t idx = pos + i;
            if (idx < r0) continue;
            if (gap_first != UINT64_MAX && idx >= gap_first && idx <= gap_last) continue;
            const uint64_t src_i = static_cast<uint64_t>(static_cast<int64_t>(idx) + off_pre);
            for (uint32_t t = 0; t < kTracks; ++t) {
                const int64_t d = std::llabs(static_cast<int64_t>(chbuf[t][i]) - sample_of(t, src_i));
                if (d != 0) ++errors_outside;
                if (d > max_err_outside) max_err_outside = d;
                ++compared;
            }
        }
        pos += k;
    }

    const double overlap = static_cast<double>(r_end - r0) / kRate;
    const uint64_t tx_ov = sa.cl_tx_overruns - pa.cl_tx_overruns, rx_un = sb.cl_rx_underruns - pb.cl_rx_underruns;
    std::printf("compare Poly-WAV: %u tracks, overlap %.3f s, gap_span %.2f ms, timeline_shift_samples=%lld, compared %llu samples, errors_outside %llu, max_err %lld\n",
                kTracks, overlap, gap_span_ms, static_cast<long long>(timeline_shift),
                static_cast<unsigned long long>(compared), static_cast<unsigned long long>(errors_outside), static_cast<long long>(max_err_outside));
    std::printf("transfer: A tx_overruns +%llu, B rx_underruns +%llu, rt_alloc %llu, saw_gap=%d, saw_exact_after_gap=%d\n",
                static_cast<unsigned long long>(tx_ov), static_cast<unsigned long long>(rx_un),
                static_cast<unsigned long long>(rt_alloc), saw_gap ? 1 : 0, saw_exact_after_gap ? 1 : 0);

    std::error_code ec;
    fs::remove_all(dir, ec);
    const bool ok = errors_outside == 0u && max_err_outside == 0 && timeline_shift == 0 &&
                    gap_first != UINT64_MAX && gap_span_ms <= 420.0 && overlap >= kSeconds - 0.5 &&
                    sa.disk_underruns == 0u && sb.rec_overruns == 0u && rx_un == 0u && tx_ov == 0u &&
                    lb.underruns == 0u && la.underruns == 0u && rt_alloc == 0u && saw_exact && saw_gap && saw_exact_after_gap;
    std::printf("test_daw_crosslink_256ch_bitexact: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
