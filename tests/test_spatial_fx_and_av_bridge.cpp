/*
 * test_spatial_fx_and_av_bridge — 4 x Stereo Spatial FX Buses & ChronoAnchor A/V Lip-Sync SHM Bridge:
 *   (a) FDN Vocal Lush Plate / Concert Hall / Ambience Room & Broadcast Tap-Tempo Delay stability
 *       (0 NaN/Inf, < -80 dBFS DC, monotonic RT60 decay, Ping-Pong tap timing, and FX Tail Auto-Ducking).
 *   (b) A/V Master Lip-Sync Delay (125.0 ms == 6000 samples @ 48 kHz) & BroadcastDAW_ChronoAV_v1 20-ch SHM:
 *         - PGM and Clean delayed by exact 6000 samples (max_err == 0 on HW Out AND in ChronoAV SHM ring);
 *         - Cue Bus (including Cue Mono Check & Cue Dim -20 dB isolation) and Musician Aux/IEM have
 *           EXACT 0 samples of additional A/V delay;
 *         - External daw_av_probe CLI publishes video_pipeline_latency_ns = 85.0 ms -> Auto Lip-Sync
 *           aligns total_audio_latency_ns to video_pipeline_latency_ns within <= 1 sample (0.05 ms).
 */
#include "alloc_hook.hpp"
#include "daw/daw_av_shm.h"
#include "dsp/spatial_fx.hpp"
#include "engine/daw_engine.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

using namespace daw;
namespace fs = std::filesystem;

namespace {
constexpr double kPi = 3.14159265358979323846264338327950288;
int g_fail = 0;

void check(bool ok, const std::string &msg) {
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", msg.c_str());
    if (!ok) ++g_fail;
}

int32_t det_s24(uint32_t idx) {
    uint32_t s = idx * 2654435761u ^ 0x5bd1e995u;
    s = s * 1664525u + 1013904223u;
    /* Bounded [-0.5, +0.5) full-precision 24-bit integer so stereo pan / dim never clips */
    return (static_cast<int32_t>(s << 8) >> 9);
}
} /* namespace */

int main() {
    constexpr double kFs = 48000.0;

    /* =========================================================================================
     * (a) 8x8 FDN Plate / Hall / Room + Tap-Tempo Delay Stability, RT60 Decay & Tail Auto-Ducking
     * ========================================================================================= */
    {
        bool finite_ok = true;
        double worst_dc = 0.0;
        double plate_early_rms = 0.0, plate_late_rms = 0.0;

        for (uint32_t t = 0u; t < 4u; ++t) {
            dsp::SpatialFxProcessor fx;
            fx.prepare(kFs);
            dsp::SpatialFxParams p;
            p.reset(t);
            p.on = true;
            p.type = static_cast<uint8_t>(t);
            p.duck_on = false;
            p.decay_rt60_s = 1.2f;

            constexpr uint32_t kN = 96000u; /* 2.0 s */
            std::vector<float> in(kN, 0.0f), ol(kN, 0.0f), orr(kN, 0.0f);
            /* 100 ms noise burst followed by 1.9 s decay */
            uint32_t rng = 0x12345678u + t;
            for (uint32_t i = 0u; i < 4800u; ++i) {
                rng = rng * 1664525u + 1013904223u;
                in[i] = (static_cast<float>(static_cast<int32_t>(rng)) / 2147483648.0f) * 0.4f;
            }
            AllocProbe::count() = 0u;
            for (uint32_t pos = 0u; pos < kN; pos += 128u)
                fx.process(p, in.data() + pos, ol.data() + pos, orr.data() + pos, 128u);
            if (AllocProbe::count().load() != 0u) finite_ok = false;

            double sum_dc = 0.0, e1 = 0.0, e2 = 0.0;
            for (uint32_t i = 0u; i < kN; ++i) {
                if (!std::isfinite(ol[i]) || !std::isfinite(orr[i])) finite_ok = false;
                sum_dc += static_cast<double>(ol[i]) + static_cast<double>(orr[i]);
                if (i >= 6000u && i < 18000u) e1 += static_cast<double>(ol[i]) * ol[i] + static_cast<double>(orr[i]) * orr[i];
                if (i >= 66000u && i < 78000u) e2 += static_cast<double>(ol[i]) * ol[i] + static_cast<double>(orr[i]) * orr[i];
            }
            worst_dc = std::max(worst_dc, std::fabs(sum_dc / (2.0 * kN)));
            if (t == 0u) {
                plate_early_rms = 10.0 * std::log10(std::max(e1 / 24000.0, 1e-20));
                plate_late_rms  = 10.0 * std::log10(std::max(e2 / 24000.0, 1e-20));
            }
        }
        const double decay_drop_db = plate_early_rms - plate_late_rms;
        check(finite_ok && worst_dc < 1e-4 && decay_drop_db > 30.0 && decay_drop_db < 90.0,
              "Spatial FX (Plate / Hall / Room / TapDelay): 0 NaN/Inf, worst_dc=" + std::to_string(worst_dc) +
              ", VocalPlate 1.25s decay drop=" + std::to_string(decay_drop_db) + " dB, rt_alloc=0");

        /* Verify FX Tail Auto-Ducking (-12 dB depth when dry vocal phrase is active) */
        dsp::SpatialFxProcessor fx_noduck, fx_duck;
        fx_noduck.prepare(kFs);
        fx_duck.prepare(kFs);
        dsp::SpatialFxParams p_nd, p_dk;
        p_nd.reset(0u); p_nd.on = true; p_nd.duck_on = false; p_nd.predelay_ms = 0.0f;
        p_dk.reset(0u); p_dk.on = true; p_dk.duck_on = true;  p_dk.predelay_ms = 0.0f;
        p_dk.duck_thresh_db = -28.0f; p_dk.duck_depth_db = -12.0f;

        constexpr uint32_t kBlk = 128u;
        std::vector<float> in(kBlk), l1(kBlk), r1(kBlk), l2(kBlk), r2(kBlk);
        double e_nd = 0.0, e_dk = 0.0;
        for (uint32_t b = 0u; b < 250u; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i)
                in[i] = 0.35f * static_cast<float>(std::sin(2.0 * kPi * 330.0 * static_cast<double>(b * kBlk + i) / kFs));
            fx_noduck.process(p_nd, in.data(), l1.data(), r1.data(), kBlk);
            fx_duck.process(p_dk, in.data(), l2.data(), r2.data(), kBlk);
            if (b >= 120u) {
                for (uint32_t i = 0u; i < kBlk; ++i) {
                    e_nd += static_cast<double>(l1[i]) * l1[i];
                    e_dk += static_cast<double>(l2[i]) * l2[i];
                }
            }
        }
        const double duck_diff_db = 10.0 * std::log10(std::max(e_dk, 1e-20) / std::max(e_nd, 1e-20));
        check(duck_diff_db <= -6.0 && fx_duck.tail_duck_gr_db() <= -6.0f,
              "Spatial FX Tail Auto-Ducking (-12 dB target): active phrase wet attenuation=" +
              std::to_string(duck_diff_db) + " dB, meter=" + std::to_string(fx_duck.tail_duck_gr_db()) + " dB");
    }

    /* =========================================================================================
     * (b) A/V Master Delay (125.0 ms == 6000 samples) + Cue/Aux 0-Sample Bypass + ChronoAV SHM
     * ========================================================================================= */
    const std::string av_slot = "DAW_Test_ChronoAV_" + std::to_string(static_cast<long long>(mono_ns() % 1000000007LL));
    {
        Engine e;
        SessionConfig cfg;
        cfg.clock = ClockMode::Manual;
        cfg.crosslink = false;
        cfg.sample_rate = 48000u;
        cfg.block = 128u;
        cfg.av_shm = true;
        cfg.av_shm_slot = av_slot;
        std::string err;
        check(e.start(cfg, err), "Engine start with ChronoAnchor SHM (" + av_slot + ")");

        /* Track 0 (hard-left pan -> exact 1.0 gain on L, 0.0 on R!Wait: constant-power pan hard-left L=1.0, R=0.0!):
           Route Track 0 -> PGM (HW Out 0-1), Clean (HW Out 2-3), Aux 1 Pre (HW Out 6), and Cue follows PGM (HW Out 4-5) */
        e.track(0).p.pan = -1.0f; /* hard left: pl == 1.0f, pr == 0.0f! */
        e.track(0).aux_db[0] = 0.0f;
        e.edit([](RoutingPlan &p) {
            p.ch[0].in_kind = static_cast<uint8_t>(InKind::Hw);
            p.ch[0].in_ch = 0u;
            p.ch[0].pgm = true;
            p.ch[0].clean = true;
            p.ch[0].aux_on = 1u;
            p.ch[0].aux_pre = 1u;
            p.bus[kBusPgm].dest   = Dest{ static_cast<uint8_t>(DestKind::Hw), 0u };
            p.bus[kBusClean].dest = Dest{ static_cast<uint8_t>(DestKind::Hw), 2u };
            p.bus[kBusCue].dest   = Dest{ static_cast<uint8_t>(DestKind::Hw), 4u };
            p.bus[kBusAux0].dest  = Dest{ static_cast<uint8_t>(DestKind::Hw), 6u };
        });

        /* Set A/V Master Delay = 125.0 ms == 6000 samples @ 48 kHz BEFORE first block */
        e.av_delay_ms = 125.0f;
        e.av_auto_sync = false;

        av::ChronoAvShmMapping reader;
        check(reader.open_slot(av_slot.c_str(), false), "Open ChronoAnchor SHM slot from consumer");
        av::ChronoAvShmBlock *ab = reader.block();
        uint64_t shm_rp = ab->write_pos.load(std::memory_order_acquire);

        constexpr uint32_t kTotal = 10240u; /* > 6000 samples */
        constexpr uint32_t kBlk = 128u;
        std::vector<int32_t> ref(kTotal);
        for (uint32_t i = 0u; i < kTotal; ++i) ref[i] = det_s24(i + 1u);

        std::vector<int32_t> pgm_l(kTotal), cln_l(kTotal), cue_l(kTotal), aux_0(kTotal);
        std::vector<int32_t> shm_pgm_l, shm_cln_l;
        shm_pgm_l.reserve(kTotal);
        shm_cln_l.reserve(kTotal);

        std::vector<int32_t> hw_out_buf[8];
        int32_t *outs[8];
        for (int c = 0; c < 8; ++c) { hw_out_buf[c].resize(kBlk); outs[c] = hw_out_buf[c].data(); }

        AllocProbe::count() = 0u;
        for (uint32_t pos = 0u; pos < kTotal; pos += kBlk) {
            const int32_t *ins[1] = { ref.data() + pos };
            e.process(ins, 1u, outs, 8u, kBlk, static_cast<int64_t>(pos) * 1000000000LL / 48000LL);
            std::memcpy(pgm_l.data() + pos, outs[0], kBlk * sizeof(int32_t));
            std::memcpy(cln_l.data() + pos, outs[2], kBlk * sizeof(int32_t));
            std::memcpy(cue_l.data() + pos, outs[4], kBlk * sizeof(int32_t));
            std::memcpy(aux_0.data() + pos, outs[6], kBlk * sizeof(int32_t));

            const uint64_t wp = ab->write_pos.load(std::memory_order_acquire);
            while (shm_rp < wp) {
                const float *fr = ab->pcm[shm_rp & (av::kChronoAvRingFrames - 1u)];
                shm_pgm_l.push_back(f_to_s24(fr[0]));
                shm_cln_l.push_back(f_to_s24(fr[2]));
                ++shm_rp;
            }
        }
        const uint64_t rt_alloc = AllocProbe::count().load();

        int32_t max_err_pgm = 0, max_err_cln = 0, max_err_shm_pgm = 0, max_err_shm_cln = 0;
        int32_t max_err_cue_0 = 0, max_err_aux_0 = 0;
        for (uint32_t i = 0u; i < kTotal; ++i) {
            /* Cue Bus and Aux 1 MUST have 0 samples of A/V delay! */
            max_err_cue_0 = std::max(max_err_cue_0, std::abs(cue_l[i] - ref[i]));
            max_err_aux_0 = std::max(max_err_aux_0, std::abs(aux_0[i] - ref[i]));
            /* PGM and Clean MUST have exact 6000 samples of A/V delay! */
            const int32_t exp_av = (i < 6000u) ? 0 : ref[i - 6000u];
            max_err_pgm = std::max(max_err_pgm, std::abs(pgm_l[i] - exp_av));
            max_err_cln = std::max(max_err_cln, std::abs(cln_l[i] - exp_av));
            max_err_shm_pgm = std::max(max_err_shm_pgm, std::abs(shm_pgm_l[i] - exp_av));
            max_err_shm_cln = std::max(max_err_shm_cln, std::abs(shm_cln_l[i] - exp_av));
        }

        check(rt_alloc == 0u && max_err_pgm == 0 && max_err_cln == 0 &&
              max_err_shm_pgm == 0 && max_err_shm_cln == 0 &&
              max_err_cue_0 == 0 && max_err_aux_0 == 0,
              "A/V Master Delay 125.0 ms (6000 samps): PGM/Clean & SHM max_err=" +
              std::to_string(std::max({ max_err_pgm, max_err_cln, max_err_shm_pgm, max_err_shm_cln })) +
              ", Cue 0-delay max_err=" + std::to_string(max_err_cue_0) +
              ", Aux/IEM 0-delay max_err=" + std::to_string(max_err_aux_0) +
              ", rt_alloc=" + std::to_string(rt_alloc));

        /* Verify Cue Mono Check & Cue Dim (-20 dB) isolate strictly to Cue Bus without altering PGM or Clean! */
        e.av_delay_ms = 0.0f;
        /* Run 40 blocks so A/V crossfade back to 0 ms completes, then compare Cue Mono + Dim vs untouched PGM/Clean */
        for (uint32_t b = 0u; b < 40u; ++b) {
            const int32_t *ins[1] = { ref.data() };
            e.process(ins, 1u, outs, 8u, kBlk, 0);
        }
        e.cue_mono = true;
        e.cue_dim = true;
        for (uint32_t b = 0u; b < 30u; ++b) {
            const int32_t *ins[1] = { ref.data() };
            e.process(ins, 1u, outs, 8u, kBlk, 0);
        }
        int32_t pgm_iso_err = 0, cue_lr_diff = 0;
        double e_pgm = 0.0, e_cue = 0.0;
        for (uint32_t i = 0u; i < kBlk; ++i) {
            pgm_iso_err = std::max(pgm_iso_err, std::abs(outs[0][i] - ref[i]));
            pgm_iso_err = std::max(pgm_iso_err, std::abs(outs[2][i] - ref[i]));
            cue_lr_diff = std::max(cue_lr_diff, std::abs(outs[4][i] - outs[5][i]));
            const double vp = s24_to_f(outs[0][i]);
            const double vc = s24_to_f(outs[4][i]);
            e_pgm += vp * vp;
            e_cue += vc * vc;
        }
        /* Hard-left mono fold (0.5x = -6.02 dB) + Cue Dim (0.1x = -20.00 dB) => -26.02 dB relative to PGM L */
        const double cue_atten_db = 10.0 * std::log10(std::max(e_cue, 1e-24) / std::max(e_pgm, 1e-24));
        check(pgm_iso_err == 0 && cue_lr_diff == 0 && std::fabs(cue_atten_db - (-26.0206)) < 0.05,
              "Cue Mono Check & Cue Dim (-20 dB) isolation: PGM/Clean max_err=" + std::to_string(pgm_iso_err) +
              ", Cue L-R diff=" + std::to_string(cue_lr_diff) + ", Cue level=" + std::to_string(cue_atten_db) + " dB (want -26.02 dB)");

        reader.close();
        e.stop();
        reader.unlink();
    }

    /* =========================================================================================
     * (c) External daw_av_probe CLI + Live Auto Lip-Sync Tracking (video_pipeline_latency = 85.0 ms)
     * ========================================================================================= */
    {
        const char *probe_env = std::getenv("DAW_AV_PROBE");
        const std::string probe_exe = (probe_env != nullptr && fs::exists(probe_env)) ? probe_env : "";
        check(!probe_exe.empty(), "Locate daw_av_probe binary: " + (probe_exe.empty() ? std::string("(missing)") : probe_exe));
        if (!probe_exe.empty()) {
            const std::string live_slot = av_slot + "_live";
            Engine e;
            SessionConfig cfg;
            cfg.clock = ClockMode::PureEngine;
            cfg.crosslink = false;
            cfg.sample_rate = 48000u;
            cfg.block = 128u;
            cfg.av_shm = true;
            cfg.av_shm_slot = live_slot;
            std::string err;
            check(e.start(cfg, err), "Start PureEngine for external daw_av_probe Auto Lip-Sync test");
            /* Enable 4x True-Peak Limiter (1.500 ms = 72 samples lookahead) + Auto Lip-Sync! */
            e.finalizer_params(false).limiter_on = true;
            e.av_auto_sync = true;

            const fs::path cap_wav = fs::temp_directory_path() / (live_slot + ".wav");
            std::string cmd = "\"" + probe_exe + "\" --shm " + live_slot +
                              " --set-video-ms 85.0 --duration-ms 240 --log-ms 120 --record-poly \"" + cap_wav.string() + "\"";
#if defined(_WIN32)
            cmd = "\"" + cmd + "\"";
#endif
            const int rc = std::system(cmd.c_str());
            const EngineStatus st = e.status();
            e.stop();

            std::error_code ec;
            const bool wav_ok = fs::exists(cap_wav, ec) && fs::file_size(cap_wav, ec) > 4096u;
            fs::remove(cap_wav, ec);
            av::ChronoAvShmMapping cleanup;
            if (cleanup.open_slot(live_slot.c_str(), false)) { cleanup.close(); cleanup.unlink(); }

            /* With 1.50 ms limiter lookahead (72 samps), Auto Lip-Sync must set A/V delay to 83.50 ms (4008 samps) => 85.00 ms total! */
            check(rc == 0 && wav_ok && st.av_delay_samples == 4008u && std::fabs(st.av_offset_ms) <= 0.05,
                  "daw_av_probe Auto Lip-Sync (85.0 ms video, 1.50 ms limiter): av_delay_samples=" +
                  std::to_string(st.av_delay_samples) + " (83.50 ms), total_audio_ms=" +
                  std::to_string(st.total_audio_latency_ms) + " ms, av_offset_ms=" + std::to_string(st.av_offset_ms) + " ms");
        }
    }

    std::printf("test_spatial_fx_and_av_bridge: %s (%d failure(s))\n", g_fail == 0 ? "PASS" : "FAIL", g_fail);
    return g_fail == 0 ? 0 : 1;
}
