/*
 * test_daw_crosslink_256ch_bitexact — the whole path on one machine:
 *
 *   DAW A: 256 clips (track_001..256.wav) -> Unity Direct -> CrossLink Out 1..256 -> slot "DAW_BX_A"
 *   crosslink_node TX (--source virtual --shm-name DAW_BX_A) -> ULAC-256 L0 v3 + RAID-6 over UDP loopback
 *   crosslink_node RX (--sink virtual --shm-name DAW_BX_B) -> slot "DAW_BX_B"
 *   DAW B: CrossLink In 1..256 -> tracks 1..256 armed -> 24-bit BWF
 *
 * Both DAWs run the Pure CrossLink Engine Clock in this process. The recording is aligned through the last track
 * (a sample-index ramp) and compared bit by bit with the source: max_err 0, 0 underruns on every stage, 0 heap
 * allocations in either audio thread. crosslink_node comes from CROSSLINK_NODE (CMake passes the path).
 */
#include "alloc_hook.hpp"
#include "disk/wav.hpp"
#include "engine/daw_engine.hpp"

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
/* DAW_TEST_DIR selects the drive the test records to (default: the system temp directory) */
fs::path test_root() {
    const char *d = std::getenv("DAW_TEST_DIR");
    return d != nullptr && *d != 0 ? fs::path(d) : fs::temp_directory_path();
}
constexpr uint32_t kTracks = 256u, kRate = 48000u;
constexpr double kSeconds = 8.0;
int32_t sample_of(uint32_t track, uint64_t i) {
    if (track + 1u == kTracks) return static_cast<int32_t>((i & 0xFFFFFFu) << 8) >> 8;
    uint32_t s = static_cast<uint32_t>(i * 2654435761u) ^ (track * 0x9E3779B9u) ^ 0x5bd1e995u;
    s = s * 1664525u + 1013904223u;
    s = s * 1664525u + 1013904223u;
    return static_cast<int32_t>(s << 8) >> 8;
}
std::string tname(const fs::path &d, uint32_t t) {
    char b[32];
    std::snprintf(b, sizeof(b), "track_%03u.wav", t + 1u);
    return (d / b).string();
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
    const fs::path src = dir / "src", rec = dir / "rec";
    fs::create_directories(src);
    fs::create_directories(rec);
    const uint64_t frames = static_cast<uint64_t>(kSeconds * kRate);
    {
        std::vector<int32_t> buf(frames);
        for (uint32_t t = 0; t < kTracks; ++t) {
            for (uint64_t i = 0; i < frames; ++i) buf[i] = sample_of(t, i);
            disk::WavWriter w;
            if (!w.open(tname(src, t), kRate, 24u) || !w.write(buf.data(), static_cast<uint32_t>(frames)) || !w.close()) { std::printf("cannot write sources\n"); return 1; }
        }
    }
    std::printf("sources: %u tracks x %.1f s, 24-bit\n", kTracks, kSeconds);

    Engine a, b;
    SessionConfig ca;
    ca.clock = ClockMode::PureEngine;
    ca.sample_rate = kRate;
    ca.block = 256u;
    ca.cl_slot = "DAW_BX_A";
    SessionConfig cb = ca;
    cb.cl_slot = "DAW_BX_B";
    cb.rec_dir = rec.string();
    std::string err;
    if (!a.start(ca, err) || !b.start(cb, err)) { std::printf("engine start: %s\n", err.c_str()); return 1; }
    if (a.load_clips(src.string(), err) != static_cast<int>(kTracks)) { std::printf("clips: %s\n", err.c_str()); return 1; }
    a.patch_cl_outputs(kTracks);
    b.patch_cl_inputs(kTracks);
    const auto ma = a.active_cl_mask(), mb = b.active_cl_mask();
    std::printf("Silent-Skip mask A %016llx..%016llx (256 active), B %016llx (no outputs)\n", static_cast<unsigned long long>(ma[3]), static_cast<unsigned long long>(ma[0]),
                static_cast<unsigned long long>(mb[0] | mb[1] | mb[2] | mb[3]));

    const std::string common = " --ch 256 --rate 48000 --quality L0 --fec raid6 --buffer locked --buffer-ms 12 --asrc bypass --log-ms 1000";
    io::NodeLauncher rx, tx;
    const std::string rx_log = (dir / "node_rx.log").string(), tx_log = (dir / "node_tx.log").string();
    if (!rx.start(node, "--mode rx --port 50218 --sink virtual --shm-name DAW_BX_B" + common, err, rx_log) ||
        !tx.start(node, "--mode tx --peer 127.0.0.1:50218 --source virtual --shm-name DAW_BX_A" + common, err, tx_log)) {
        std::printf("node: %s\n", err.c_str());
        return 1;
    }
    /* the stream (A's silence before Play) must be received LIVE L0 at B before the transfer starts */
    const auto tw = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - tw < std::chrono::seconds(10)) {
        if (a.status().cl_engine && b.status().link.engine_state == CL_LINK_LIVE_L0_EXACT) break;
        sleep_ms(10);
    }
    sleep_ms(500);
    std::printf("engines: A %s, B %s after %.2f s\n", link_state_label(a.status().link.engine_state), link_state_label(b.status().link.engine_state),
                std::chrono::duration<double>(std::chrono::steady_clock::now() - tw).count());
    /* start-up counters (link establishment) are reported apart; the transfer itself must add none */
    const EngineStatus pa = a.status(), pb = b.status();
    std::printf("start-up: A tx_overruns %llu, B rx_underruns %llu\n", static_cast<unsigned long long>(pa.cl_tx_overruns), static_cast<unsigned long long>(pb.cl_rx_underruns));
    AllocProbe::count() = 0u;
    b.record();
    /* the recorder opens 256 BWF files before it reports Recording (hundreds of ms on some drives) */
    const auto tr = std::chrono::steady_clock::now();
    for (int i = 0; i < 1000 && b.transport() != TransportState::Recording; ++i) sleep_ms(5);
    std::printf("B recording after %.0f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tr).count());
    sleep_ms(100);
    a.play();
    const auto t0 = std::chrono::steady_clock::now();
    bool saw_exact = false;
    crosslink::LinkTelemetry lb{};
    while (std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(static_cast<int>(kSeconds * 1000.0) + 600)) {
        sleep_ms(100);
        lb = b.status().link;
        saw_exact |= lb.engine_state == CL_LINK_LIVE_L0_EXACT;
    }
    b.stop_transport();
    a.stop_transport();
    for (int i = 0; i < 500 && (a.transport() != TransportState::Stopped || b.transport() != TransportState::Stopped); ++i) sleep_ms(5);
    const EngineStatus sa = a.status(), sb = b.status();
    const crosslink::LinkTelemetry la = sa.link;
    lb = sb.link;
    const uint64_t rt_alloc = AllocProbe::count().load();
    tx.stop();
    rx.stop();
    a.stop();
    b.stop();
    std::printf("DAW A: disk_max %.1f ms blocks %llu disk_underruns %llu late %llu tx_overruns %llu | node TX: %s wire %.2f Mbps underruns %u\n",
                sa.disk_max_ms, static_cast<unsigned long long>(sa.blocks), static_cast<unsigned long long>(sa.disk_underruns), static_cast<unsigned long long>(sa.late_blocks),
                static_cast<unsigned long long>(sa.cl_tx_overruns), link_state_label(la.engine_state), la.wire_mbps, la.underruns);
    std::printf("DAW B: disk_max %.1f ms (headroom %.0f ms) blocks %llu rec_overruns %llu late %llu rx_underruns %llu recorded %llu | node RX: %s fill %.3f ms healed %u plc %u underruns %u gaps %u\n",
                sb.disk_max_ms, sb.rec_headroom_ms, static_cast<unsigned long long>(sb.blocks), static_cast<unsigned long long>(sb.rec_overruns), static_cast<unsigned long long>(sb.late_blocks),
                static_cast<unsigned long long>(sb.cl_rx_underruns), static_cast<unsigned long long>(sb.recorded_frames), link_state_label(lb.engine_state), lb.fill_ms,
                lb.fec_healed, lb.plc_frames, lb.underruns, lb.link_gaps);

    /* compare */
    std::vector<std::unique_ptr<disk::WavReader>> rr(kTracks);
    uint64_t rf = UINT64_MAX;
    for (uint32_t t = 0; t < kTracks; ++t) {
        rr[t] = std::make_unique<disk::WavReader>();
        if (!rr[t]->open(tname(rec, t))) { std::printf("missing %s\n", tname(rec, t).c_str()); return 1; }
        rf = std::min(rf, rr[t]->frames());
    }
    std::vector<int32_t> ramp(static_cast<size_t>(rf)), x(static_cast<size_t>(rf));
    rr[kTracks - 1u]->read(ramp.data(), static_cast<uint32_t>(rf));
    uint64_t r0 = UINT64_MAX;
    for (uint64_t i = 0; i + 1u < rf; ++i)
        if (ramp[i] != 0 && ramp[i + 1u] == ramp[i] + 1) { r0 = i; break; }
    if (r0 == UINT64_MAX) { std::printf("FAIL: no signal recorded\n"); return 1; }
    const int64_t off = static_cast<int64_t>(ramp[r0] & 0xFFFFFF) - static_cast<int64_t>(r0);
    uint64_t r_end = rf;
    while (r_end > r0 && ramp[r_end - 1u] == 0) --r_end;
    if (static_cast<int64_t>(r_end) + off > static_cast<int64_t>(frames)) r_end = static_cast<uint64_t>(static_cast<int64_t>(frames) - off);
    uint64_t errors = 0, compared = 0;
    int64_t max_err = 0;
    for (uint32_t t = 0; t < kTracks; ++t) {
        const uint64_t e0 = errors;
        rr[t]->seek(0u);
        rr[t]->read(x.data(), static_cast<uint32_t>(rf));
        for (uint64_t i = r0; i < r_end; ++i) {
            const int64_t d = std::llabs(static_cast<int64_t>(x[i]) - sample_of(t, static_cast<uint64_t>(static_cast<int64_t>(i) + off)));
            errors += d != 0 ? 1u : 0u;
            max_err = std::max(max_err, d);
            ++compared;
        }
        if (errors != e0 && t < 4u) std::printf("  track %u: %llu errors\n", t + 1u, static_cast<unsigned long long>(errors - e0));
    }
    const double overlap = static_cast<double>(r_end - r0) / kRate;
    std::printf("compare: %u tracks, first source sample %lld, overlap %.3f s, %llu samples, errors %llu, max_err %lld\n", kTracks, static_cast<long long>(off + static_cast<int64_t>(r0)),
                overlap, static_cast<unsigned long long>(compared), static_cast<unsigned long long>(errors), static_cast<long long>(max_err));
    std::printf("audio-thread heap allocations: %llu, L0 BIT-EXACT seen: %s\n", static_cast<unsigned long long>(rt_alloc), saw_exact ? "yes" : "no");
    auto tail = [](const std::string &p, const char *tag) {
        std::FILE *f = std::fopen(p.c_str(), "rb");
        if (f == nullptr) return;
        std::string all;
        char b[4096];
        size_t n;
        while ((n = std::fread(b, 1, sizeof(b), f)) > 0) all.append(b, n);
        std::fclose(f);
        size_t pos = all.size(), lines = 0;
        while (pos > 0 && lines < 4) {
            pos = all.rfind('\n', pos - 1);
            if (pos == std::string::npos) { pos = 0; break; }
            ++lines;
        }
        std::printf("%s:%s\n", tag, all.substr(pos).c_str());
    };
    tail(tx_log, "node TX log");
    tail(rx_log, "node RX log");
    std::error_code ec;
    fs::remove_all(dir, ec);
    const uint64_t tx_ov = sa.cl_tx_overruns - pa.cl_tx_overruns, rx_un = sb.cl_rx_underruns - pb.cl_rx_underruns;
    std::printf("transfer: A tx_overruns +%llu, B rx_underruns +%llu, first source sample %lld\n", static_cast<unsigned long long>(tx_ov), static_cast<unsigned long long>(rx_un),
                static_cast<long long>(off + static_cast<int64_t>(r0)));
    const bool ok = errors == 0u && max_err == 0 && overlap >= kSeconds - 0.01 && sa.disk_underruns == 0u && sb.rec_overruns == 0u && rx_un == 0u && tx_ov == 0u &&
                    lb.underruns == 0u && la.underruns == 0u && lb.plc_frames == 0u && rt_alloc == 0u && saw_exact && sa.late_blocks == 0u && sb.late_blocks == 0u;
    std::printf("test_daw_crosslink_256ch_bitexact: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
