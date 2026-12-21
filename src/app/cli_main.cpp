/*
 * broadcastdaw_cli — the BroadcastDAW engine without a window (tests, live runs, servers).
 *
 *   broadcastdaw_cli [--clock pure|device] [--rate 48000|96000] [--block N] [--device NAME] [--shm-name NAME | --no-crosslink]
 *                    [--play DIR_OR_POLY] [--record DIR] [--rec-format poly|mono] [--preroll-sec S] [--mirror-dir DIR]
 *                    [--rec-pgm 0|1] [--rec-clean 0|1] [--bits 24|32] [--io N] [--direction cl-out|cl-in|both]
 *                    [--seconds S] [--start-delay-ms N] [--log-ms N]
 *
 *   --play DIR          loads DIR/track_NNN.wav; tracks 1..N go to CrossLink Out 1..N (Unity Direct, fader 0 dB, DSP off)
 *   --record DIR        CrossLink In 1..N -> tracks 1..N, armed, recorded raw (24/32-bit BWF)
 *   --io N              channels patched 1:1 (default 256)
 *   --seconds S         transport time; the CLI then stops the transport, closes the files and exits
 *   --start-delay-ms N  waits before rolling (lets a CrossLink engine lock first)
 *
 * Prints DAW_STAT lines every --log-ms and one DAW_SUMMARY line at the end.
 */
#include "engine/daw_engine.hpp"

#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

using namespace daw;

namespace {
std::atomic<bool> g_stop{false};
void on_sig(int) { g_stop = true; }
bool eq(const char *a, const char *b) { return std::strcmp(a, b) == 0; }

void stat_line(const char *tag, const Engine &e, uint64_t alloc_rt) {
    const EngineStatus s = e.status();
    std::printf("%s t=%.3f state=%s pos=%llu blocks=%llu pill=\"%s\" wire=%.2f fill=%.3f pll=%+.3f healed=%u plc=%u eng_underruns=%u gaps=%u "
                "disk_underruns=%llu rec_overruns=%llu cl_rx_underruns=%llu cl_tx_overruns=%llu dev_xruns=%llu late=%llu rec_frames=%llu files=%u "
                "disk_max_ms=%.1f chunk_max_ms=%.2f preroll_w=%.2f mirror=%d/%llu dsp=%.1f cpu=%.1f ram=%.1f rt_alloc=%llu rec_path=\"%s\"\n",
                tag, static_cast<double>(s.position) / (s.sample_rate ? s.sample_rate : 1u),
                s.transport == TransportState::Recording ? "REC" : (s.transport == TransportState::Playing ? "PLAY" : "STOP"),
                static_cast<unsigned long long>(s.position), static_cast<unsigned long long>(s.blocks), link_state_label(s.link.engine_state), s.link.wire_mbps,
                s.link.fill_ms, s.link.pll_ppm, s.link.fec_healed, s.link.plc_frames, s.link.underruns, s.link.link_gaps,
                static_cast<unsigned long long>(s.disk_underruns), static_cast<unsigned long long>(s.rec_overruns), static_cast<unsigned long long>(s.cl_rx_underruns),
                static_cast<unsigned long long>(s.cl_tx_overruns), static_cast<unsigned long long>(s.device_xruns), static_cast<unsigned long long>(s.late_blocks),
                static_cast<unsigned long long>(s.recorded_frames), s.recording_files, s.disk_max_ms, s.rec.max_chunk_ms, s.rec.preroll_written_sec,
                s.rec.mirror_on ? (s.rec.mirror_ok ? 1 : -1) : 0, static_cast<unsigned long long>(s.rec.mirror_dropped),
                s.dsp_load_pct, s.cpu_pct, s.ram_mb, static_cast<unsigned long long>(alloc_rt), e.last_recording().c_str());
    std::fflush(stdout);
}
} /* namespace */

int main(int argc, char **argv) {
    SessionConfig c;
    std::string play_dir, rec_dir, direction;
    uint32_t io = 256u;
    double seconds = 10.0;
    int start_delay = 0, log_ms = 1000;
    for (int i = 1; i < argc; ++i) {
        const char *a = argv[i];
        auto next = [&]() -> const char * { return i + 1 < argc ? argv[++i] : ""; };
        if (eq(a, "--clock")) c.clock = eq(next(), "device") ? ClockMode::Hybrid : ClockMode::PureEngine;
        else if (eq(a, "--rate")) c.sample_rate = static_cast<uint32_t>(std::atoi(next()));
        else if (eq(a, "--block")) c.block = static_cast<uint32_t>(std::atoi(next()));
        else if (eq(a, "--device")) c.device = next();
        else if (eq(a, "--shm-name")) c.cl_slot = next();
        else if (eq(a, "--no-crosslink")) c.crosslink = false;
        else if (eq(a, "--play")) play_dir = next();
        else if (eq(a, "--record")) rec_dir = next();
        else if (eq(a, "--rec-format")) { const char *v = next(); c.rec_format = eq(v, "mono") ? RecFormat::MonoPerTrack : RecFormat::PolyWav; }
        else if (eq(a, "--preroll-sec")) c.preroll_sec = std::atof(next());
        else if (eq(a, "--mirror-dir")) c.mirror_dir = next();
        else if (eq(a, "--rec-pgm")) c.rec_pgm = std::atoi(next()) != 0;
        else if (eq(a, "--rec-clean")) c.rec_clean = std::atoi(next()) != 0;
        else if (eq(a, "--bits")) c.rec_bits = static_cast<uint16_t>(std::atoi(next()));
        else if (eq(a, "--io")) io = static_cast<uint32_t>(std::atoi(next()));
        else if (eq(a, "--seconds")) seconds = std::atof(next());
        else if (eq(a, "--start-delay-ms")) start_delay = std::atoi(next());
        else if (eq(a, "--log-ms")) log_ms = std::max(50, std::atoi(next()));
        else if (eq(a, "--direction")) direction = next();
        else { std::fprintf(stderr, "unknown option %s\n", a); return 2; }
    }
    (void)direction;
    std::signal(SIGINT, on_sig);
    std::signal(SIGTERM, on_sig);
    c.rec_dir = rec_dir;
    Engine e;
    std::string err;
    if (!e.start(c, err)) { std::fprintf(stderr, "DAW_ERROR %s\n", err.c_str()); return 1; }
    if (!play_dir.empty()) {
        const int n = e.load_clips(play_dir, err);
        if (n <= 0) { std::fprintf(stderr, "DAW_ERROR clips: %s\n", err.c_str()); return 1; }
        std::printf("DAW_INFO clips=%d %s\n", n, err.c_str());
        e.patch_cl_outputs(io);
    }
    if (!rec_dir.empty()) e.patch_cl_inputs(io);
    const auto m = e.active_cl_mask();
    std::printf("DAW_INFO slot=%s rate=%u block=%u clock=%s mask=%016llx%016llx%016llx%016llx\n", c.cl_slot.c_str(), c.sample_rate, c.block,
                c.clock == ClockMode::Hybrid ? "hybrid" : "pure", static_cast<unsigned long long>(m[3]), static_cast<unsigned long long>(m[2]),
                static_cast<unsigned long long>(m[1]), static_cast<unsigned long long>(m[0]));
    std::fflush(stdout);
    const auto t_delay = std::chrono::steady_clock::now() + std::chrono::milliseconds(start_delay);
    while (std::chrono::steady_clock::now() < t_delay && !g_stop.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    const uint64_t a0 = AllocProbe::count().load();
    if (!rec_dir.empty()) (void)e.record();
    else if (!play_dir.empty()) (void)e.play();
    const auto t0 = std::chrono::steady_clock::now();
    auto t_log = t0;
    while (!g_stop.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        const auto now = std::chrono::steady_clock::now();
        if (now - t_log >= std::chrono::milliseconds(log_ms)) {
            t_log = now;
            stat_line("DAW_STAT", e, AllocProbe::count().load() - a0);
        }
        if (std::chrono::duration<double>(now - t0).count() >= seconds) break;
    }
    e.stop_transport();
    for (int i = 0; i < 400 && e.transport() != TransportState::Stopped; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    stat_line("DAW_SUMMARY", e, AllocProbe::count().load() - a0);
    e.stop();
    return 0;
}
