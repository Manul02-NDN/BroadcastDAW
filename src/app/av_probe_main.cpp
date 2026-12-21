/*
 * daw_av_probe — CLI video-bridge probe and verifier for BroadcastDAW_ChronoAV_v1.
 *
 *   daw_av_probe [--shm NAME] [--set-video-ms MS] [--duration-ms MS] [--log-ms MS] [--record-poly OUT.wav]
 *
 * Connects to BroadcastDAW_ChronoAV_v1 (waiting up to --wait-ms for the producer), optionally publishes
 * video_pipeline_latency_ns for Auto Lip-Sync, logs live EBU R128 LUFS / True-Peak / A/V lip-sync offset,
 * and optionally captures the 20-channel SHM audio stream (PGM L/R, Clean L/R, 8 Stereo Stems) to Poly-WAV.
 */
#include "core/daw_core.hpp"
#include "daw/daw_av_shm.h"
#include "disk/poly_wav.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

using namespace daw;

namespace {
bool eq(const char *a, const char *b) { return std::strcmp(a, b) == 0; }
} /* namespace */

int main(int argc, char **argv) {
    std::string shm_name = av::kChronoAvDefaultSlot;
    std::string rec_poly;
    double set_video_ms = -1.0;
    int duration_ms = 1000, log_ms = 250, wait_ms = 4000;

    for (int i = 1; i < argc; ++i) {
        const char *a = argv[i];
        auto next = [&]() -> const char * { return i + 1 < argc ? argv[++i] : ""; };
        if (eq(a, "--shm")) shm_name = next();
        else if (eq(a, "--set-video-ms")) set_video_ms = std::atof(next());
        else if (eq(a, "--duration-ms")) duration_ms = std::max(0, std::atoi(next()));
        else if (eq(a, "--log-ms")) log_ms = std::max(20, std::atoi(next()));
        else if (eq(a, "--wait-ms")) wait_ms = std::max(0, std::atoi(next()));
        else if (eq(a, "--record-poly")) rec_poly = next();
        else { std::fprintf(stderr, "daw_av_probe: unknown option %s\n", a); return 2; }
    }

    av::ChronoAvShmMapping shm;
    const auto t_wait_end = std::chrono::steady_clock::now() + std::chrono::milliseconds(wait_ms);
    while (!shm.open_slot(shm_name.c_str(), false)) {
        if (std::chrono::steady_clock::now() >= t_wait_end) {
            std::fprintf(stderr, "AV_PROBE_ERROR cannot open SHM slot %s\n", shm_name.c_str());
            return 1;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    av::ChronoAvShmBlock *blk = shm.block();
    if (set_video_ms >= 0.0) {
        const int64_t v_ns = static_cast<int64_t>(std::llround(set_video_ms * 1000000.0));
        blk->video_pipeline_latency_ns.store(v_ns, std::memory_order_release);
        blk->video_heartbeat_ns.store(mono_ns(), std::memory_order_release);
        blk->video_stream_id.store(1u, std::memory_order_relaxed);
    }

    disk::PolyWavWriter pw;
    bool rec_open = false;
    uint64_t read_pos = blk->write_pos.load(std::memory_order_acquire);
    uint64_t frames_captured = 0u, ring_drops = 0u;
    std::vector<int32_t> inter_s24(512u * av::kChronoAvChannels);

    if (!rec_poly.empty()) {
        disk::PolyFormat fmt;
        fmt.sample_rate = blk->sample_rate.load(std::memory_order_acquire);
        if (fmt.sample_rate == 0u) fmt.sample_rate = 48000u;
        fmt.bits = 24u;
        fmt.map.resize(av::kChronoAvChannels);
        for (uint32_t c = 0u; c < av::kChronoAvChannels; ++c) fmt.map[c] = static_cast<uint16_t>(c + 1u);
        fmt.bext.description = "ChronoAnchor 20-ch SHM Capture";
        if (!pw.open(rec_poly, fmt)) {
            std::fprintf(stderr, "AV_PROBE_ERROR cannot open output WAV %s\n", rec_poly.c_str());
            return 1;
        }
        rec_open = true;
    }

    auto drain_audio = [&]() {
        const uint64_t wp = blk->write_pos.load(std::memory_order_acquire);
        if (wp > read_pos + av::kChronoAvRingFrames) {
            ring_drops += (wp - av::kChronoAvRingFrames) - read_pos;
            read_pos = wp - av::kChronoAvRingFrames;
        }
        while (read_pos < wp) {
            const uint32_t chunk = static_cast<uint32_t>(std::min<uint64_t>(512u, wp - read_pos));
            if (rec_open) {
                for (uint32_t f = 0u; f < chunk; ++f) {
                    const float *src = blk->pcm[(read_pos + f) & (av::kChronoAvRingFrames - 1u)];
                    int32_t *dst = inter_s24.data() + static_cast<size_t>(f) * av::kChronoAvChannels;
                    for (uint32_t c = 0u; c < av::kChronoAvChannels; ++c) dst[c] = f_to_s24(src[c]);
                }
                (void)pw.write_frames(inter_s24.data(), chunk);
            } else {
                volatile float sink = 0.0f;
                for (uint32_t f = 0u; f < chunk; ++f) {
                    const float *src = blk->pcm[(read_pos + f) & (av::kChronoAvRingFrames - 1u)];
                    sink += src[0] + src[1];
                }
                (void)sink;
            }
            read_pos += chunk;
            frames_captured += chunk;
        }
    };

    auto print_telem = [&](const char *tag) {
        av::ChronoAvTelemetry t{};
        (void)av::chrono_av_read_telem(blk, t);
        const int64_t vid_ns = blk->video_pipeline_latency_ns.load(std::memory_order_acquire);
        const double vid_ms = static_cast<double>(vid_ns) * 1e-6;
        const double aud_ms = static_cast<double>(t.total_audio_latency_ns) * 1e-6;
        const double av_dly_ms = static_cast<double>(t.av_delay_ns) * 1e-6;
        const double delta_ms = (vid_ns > 0) ? (aud_ms - vid_ms) : 0.0;
        std::printf("%s slot=%s seq=%llu rate=%u on_air=%u auto_sync=%u av_delay_samps=%u av_delay_ms=%.3f "
                    "total_aud_ms=%.3f video_ms=%.3f av_delta_ms=%+.3f "
                    "pgm_M=%.2f pgm_S=%.2f pgm_I=%.2f pgm_LRA=%.2f pgm_TP=%.2f pgm_maxTP=%.2f pgm_corr=%+.2f pgm_limGR=%.2f "
                    "clean_I=%.2f clean_TP=%.2f captured=%llu drops=%llu\n",
                    tag, shm_name.c_str(), static_cast<unsigned long long>(t.sample_seq_64), t.sample_rate,
                    t.on_air, t.auto_lip_sync, t.av_delay_samples, av_dly_ms, aud_ms, vid_ms, delta_ms,
                    t.pgm_lufs_m, t.pgm_lufs_s, t.pgm_lufs_i, t.pgm_lra_lu, t.pgm_true_peak_dbtp, t.pgm_max_true_peak_dbtp,
                    t.pgm_corr, t.pgm_limiter_gr_db, t.clean_lufs_i, t.clean_true_peak_dbtp,
                    static_cast<unsigned long long>(frames_captured), static_cast<unsigned long long>(ring_drops));
        std::fflush(stdout);
    };

    const auto t0 = std::chrono::steady_clock::now();
    auto t_log = t0;
    for (;;) {
        if (set_video_ms >= 0.0) blk->video_heartbeat_ns.store(mono_ns(), std::memory_order_release);
        drain_audio();
        const auto now = std::chrono::steady_clock::now();
        const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - t0).count();
        if (duration_ms == 0 || elapsed_ms >= duration_ms) break;
        if (now - t_log >= std::chrono::milliseconds(log_ms)) {
            t_log = now;
            print_telem("AV_PROBE_STAT");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    drain_audio();
    if (rec_open) (void)pw.close();
    print_telem("AV_PROBE_SUMMARY");
    return 0;
}
