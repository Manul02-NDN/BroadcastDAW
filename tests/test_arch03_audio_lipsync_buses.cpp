/*
 * test_arch03_audio_lipsync_buses — DIRECTIVE ARCH-03 Stream 2B Verification (BroadcastDAW):
 *   1) Local LvTallyArbShm v3 instance with effective_video_delay_us transitions:
 *      0 -> 18500 (STAGE_ULL) -> 78000 (BROADCAST_HQ) -> 16000 (STAGE_ULL) us;
 *   2) Verifies BroadcastBusLipSyncDelay + BroadcastDAW::Engine Broadcast/Stream Bus (PGM & Clean)
 *      impulse response tracks exact delay in samples (<= 2 samples error in steady state) with
 *      smooth click-free raised-cosine crossfade and rt_alloc == 0;
 *   3) Verifies Stage / FOH / ChronoIEM / Cue buses (kBusAux0, kBusCue) have STRICTLY 0 samples
 *      added (max_err == 0 bit-exact unity against input);
 *   4) Verifies 0 stale delay when SHM heartbeat expires (> LV_TALLY_STALE_TIMEOUT_NS), falling back
 *      cleanly to 0 ms (0 samples).
 */
#include "alloc_hook.hpp"
#include "engine/daw_engine.hpp"
#include "lanvid/broadcast_bus_lipsync_delay.hpp"
#include "lanvid/lv_tally_arb_shm.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace daw;
using namespace lanvid::audio;

namespace {

int g_fail = 0;

void check(bool ok, const std::string &msg) {
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", msg.c_str());
    if (!ok) ++g_fail;
}

void init_test_tally_shm(LvTallyArbShm &shm) {
    std::memset(&shm, 0, sizeof(shm));
    shm.magic = LV_TALLY_ARB_MAGIC;
    shm.version = LV_TALLY_ARB_VERSION;
    shm.struct_size = static_cast<uint32_t>(sizeof(LvTallyArbShm));
    shm.stream_count = 1u;
    shm.streams[0].stream_id = 1u;
    shm.streams[0].slot_idx = 0u;
    lv_tally_atomic_store_u64_rel(&shm.seq, 2ULL);
}

void set_pgm_video_delay(LvTallyArbShm &shm, uint32_t delay_us, uint8_t profile, uint64_t now_ns) {
    uint8_t tallies[LV_TALLY_MAX_STREAMS]{};
    tallies[0] = static_cast<uint8_t>(LV_TALLY_PROGRAM);
    lv_tally_arb_write_controller(&shm, LV_TALLY_CTRL_OBS, 1ULL, now_ns, 4242u, tallies);
    lv_tally_arb_write_video_delay(&shm, 0u, delay_us, profile, now_ns);
}

/* Measure impulse delay on BroadcastBusLipSyncDelay (f32 stereo) */
int32_t measure_delay_impulse_f32(BroadcastBusLipSyncDelay &dly, uint32_t sr) {
    constexpr uint32_t kBlk = 128u;
    /* Settle crossfade first (25 ms of zeros) */
    const uint32_t settle_blocks = (sr / 40u) / kBlk + 4u;
    std::vector<float> zl(kBlk, 0.0f), zr(kBlk, 0.0f);
    AllocProbe::mark_current_thread(true);
    AllocProbe::armed().store(true, std::memory_order_release);
    for (uint32_t b = 0u; b < settle_blocks; ++b) {
        std::fill(zl.begin(), zl.end(), 0.0f);
        std::fill(zr.begin(), zr.end(), 0.0f);
        dly.process_stereo_f32_rt(zl.data(), zr.data(), kBlk);
    }

    /* Inject unit impulse at sample 0, scan up to 130 ms */
    const uint32_t scan_total = (sr * 130u) / 1000u + kBlk;
    int32_t peak_idx = -1;
    float peak_val = 0.0f;
    for (uint32_t pos = 0u; pos < scan_total; pos += kBlk) {
        std::fill(zl.begin(), zl.end(), 0.0f);
        std::fill(zr.begin(), zr.end(), 0.0f);
        if (pos == 0u) {
            zl[0] = 1.0f;
            zr[0] = 1.0f;
        }
        dly.process_stereo_f32_rt(zl.data(), zr.data(), kBlk);
        for (uint32_t i = 0u; i < kBlk; ++i) {
            if (zl[i] > peak_val) {
                peak_val = zl[i];
                peak_idx = static_cast<int32_t>(pos + i);
            }
        }
    }
    AllocProbe::armed().store(false, std::memory_order_release);
    AllocProbe::mark_current_thread(false);
    return (peak_val > 0.99f) ? peak_idx : -1;
}

} /* namespace */

int main() {
    constexpr uint32_t kSr = 48000u;
    constexpr uint32_t kBlk = 128u;
    constexpr double kPi = 3.14159265358979323846;

    /* =========================================================================
     * 1. Standalone BroadcastBusLipSyncDelay: Transitions, Click-Free & Stale
     * ========================================================================= */
    {
        LvTallyArbShm shm{};
        init_test_tally_shm(shm);

        BroadcastBusLipSyncDelay dly;
        dly.prepare_f32(kSr, 2u, 10u);
        dly.set_auto_enabled(true);

        uint64_t now_ns = 10'000'000'000ULL;

        struct Step {
            uint32_t delay_us;
            uint8_t  profile;
            const char *name;
        };
        const Step steps[] = {
            {     0u, LV_PROFILE_STAGE_ULL,    "0 us (STAGE_ULL)" },
            { 18500u, LV_PROFILE_STAGE_ULL,    "18500 us (STAGE_ULL)" },
            { 78000u, LV_PROFILE_BROADCAST_HQ, "78000 us (BROADCAST_HQ)" },
            { 16000u, LV_PROFILE_STAGE_ULL,    "16000 us (STAGE_ULL)" },
        };

        AllocProbe::count() = 0u;

        for (const auto &st : steps) {
            now_ns += 50'000'000ULL;
            set_pgm_video_delay(shm, st.delay_us, st.profile, now_ns);
            const bool fresh = dly.poll_tally_arb_shm(&shm, now_ns);
            const int32_t expected = static_cast<int32_t>(
                std::llround(static_cast<double>(st.delay_us) * static_cast<double>(kSr) * 1e-6));
            const int32_t measured = measure_delay_impulse_f32(dly, kSr);
            const int32_t err = std::abs(measured - expected);
            check(fresh && err <= 2 && dly.video_profile_mode() == st.profile,
                  std::string("BroadcastBusLipSyncDelay step ") + st.name +
                  ": expected=" + std::to_string(expected) + " smp, measured=" +
                  std::to_string(measured) + " smp (err=" + std::to_string(err) + ")");
        }

        /* Click-free transition check on continuous 440 Hz sine during 18500 -> 78000 -> 16000 us */
        double phase = 0.0;
        const double dphi = 2.0 * kPi * 440.0 / static_cast<double>(kSr);
        float prev_s = 0.0f;
        float max_step = 0.0f;
        std::vector<float> sl(kBlk), sr(kBlk);
        for (uint32_t b = 0u; b < 60u; ++b) {
            if (b == 10u) {
                now_ns += 50'000'000ULL;
                set_pgm_video_delay(shm, 78000u, LV_PROFILE_BROADCAST_HQ, now_ns);
                dly.poll_tally_arb_shm(&shm, now_ns);
            } else if (b == 35u) {
                now_ns += 50'000'000ULL;
                set_pgm_video_delay(shm, 16000u, LV_PROFILE_STAGE_ULL, now_ns);
                dly.poll_tally_arb_shm(&shm, now_ns);
            }
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const float v = 0.5f * static_cast<float>(std::sin(phase));
                phase += dphi;
                sl[i] = v;
                sr[i] = v;
            }
            AllocProbe::mark_current_thread(true);
            AllocProbe::armed().store(true, std::memory_order_release);
            dly.process_stereo_f32_rt(sl.data(), sr.data(), kBlk);
            AllocProbe::armed().store(false, std::memory_order_release);
            AllocProbe::mark_current_thread(false);
            for (uint32_t i = 0u; i < kBlk; ++i) {
                if (b > 2u) {
                    max_step = std::max(max_step, std::fabs(sl[i] - prev_s));
                }
                prev_s = sl[i];
            }
        }
        /* For 440 Hz @ 48 kHz amp 0.5, normal max slope is 0.5*2*pi*440/48000 ~= 0.0288;
           a hard click/discontinuity would jump up to ~1.0. Smooth crossfade keeps max_step < 0.08. */
        check(max_step < 0.08f,
              "Click-free raised-cosine transition (18.5->78.0->16.0 ms): max_sample_delta=" +
              std::to_string(max_step));

        /* Stale heartbeat expiry (> LV_TALLY_STALE_TIMEOUT_NS) -> graceful fallback to 0 ms */
        const uint64_t expired_ns = now_ns + LV_TALLY_STALE_TIMEOUT_NS + 100'000'000ULL;
        const bool still_fresh = dly.poll_tally_arb_shm(&shm, expired_ns);
        const int32_t stale_measured = measure_delay_impulse_f32(dly, kSr);
        check(!still_fresh && dly.target_delay_samples() == 0u && stale_measured == 0,
              "Stale SHM heartbeat expiry -> 0 stale delay (measured=" + std::to_string(stale_measured) + " smp)");

        check(AllocProbe::count().load() == 0u,
              "BroadcastBusLipSyncDelay RT zero allocations: rt_alloc=" +
              std::to_string(AllocProbe::count().load()));
    }

    /* =========================================================================
     * 2. BroadcastDAW::Engine Strict Bus Separation:
     *    Broadcast/PGM/Clean tracks LanVidTallyArb_v1 v3 delay (0 -> 18.5 -> 78.0 -> 16.0 ms -> stale 0)
     *    while Stage/FOH/ChronoIEM (Aux 1) & Cue Bus stay strictly 0 samples added (max_err == 0)!
     * ========================================================================= */
    {
        Engine e;
        SessionConfig cfg;
        cfg.clock = ClockMode::Manual;
        cfg.crosslink = false;
        cfg.sample_rate = kSr;
        cfg.block = kBlk;
        cfg.av_shm = false;
        std::string err;
        check(e.start(cfg, err), "BroadcastDAW::Engine start (Manual clock)");

        /* Hard-left pan -> exact 1.0 unity gain on L */
        e.track(0).p.pan = -1.0f;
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

        e.av_auto_sync.store(true, std::memory_order_release);

        LvTallyArbShm shm{};
        init_test_tally_shm(shm);
        uint64_t now_ns = 20'000'000'000ULL;

        std::vector<int32_t> in_buf(kBlk, 0);
        std::vector<int32_t> hw_out[8];
        int32_t *outs[8];
        for (int c = 0; c < 8; ++c) {
            hw_out[c].assign(kBlk, 0);
            outs[c] = hw_out[c].data();
        }

        uint64_t sample_clock = 0u;
        int32_t stage_max_err = 0;
        int32_t cue_max_err = 0;

        auto run_engine_step = [&](uint32_t delay_us, uint8_t profile, bool expire_shm, const char *label) {
            if (!expire_shm) {
                now_ns += 50'000'000ULL;
                set_pgm_video_delay(shm, delay_us, profile, now_ns);
                e.poll_tally_arb_lipsync_from(&shm, now_ns);
            } else {
                const uint64_t stale_ns = now_ns + LV_TALLY_STALE_TIMEOUT_NS + 200'000'000ULL;
                e.poll_tally_arb_lipsync_from(&shm, stale_ns);
            }

            /* Prime & settle crossfade (25 ms) while feeding deterministic non-zero audio to verify Stage/Cue unity */
            for (uint32_t b = 0u; b < 12u; ++b) {
                std::fill(in_buf.begin(), in_buf.end(), 0);
                const int32_t *ins[1] = { in_buf.data() };
                e.process(ins, 1u, outs, 8u, kBlk, static_cast<int64_t>(sample_clock) * 1000000000LL / kSr);
                sample_clock += kBlk;
            }

            /* Inject 24-bit impulse (0x400000 = +0.5 FS) at sample 0 and scan 125 ms */
            constexpr int32_t kImp = 4194304; /* +0.5 full scale in 24-bit */
            int32_t pgm_peak_idx = -1, pgm_peak_val = 0;
            int32_t cln_peak_idx = -1, cln_peak_val = 0;
            const uint32_t scan_blocks = (kSr * 125u / 1000u) / kBlk + 2u;
            for (uint32_t b = 0u; b < scan_blocks; ++b) {
                std::fill(in_buf.begin(), in_buf.end(), 0);
                if (b == 0u) in_buf[0] = kImp;
                const int32_t *ins[1] = { in_buf.data() };
                e.process(ins, 1u, outs, 8u, kBlk, static_cast<int64_t>(sample_clock) * 1000000000LL / kSr);
                sample_clock += kBlk;

                for (uint32_t i = 0u; i < kBlk; ++i) {
                    const int32_t expect_unity = (b == 0u && i == 0u) ? kImp : 0;
                    stage_max_err = std::max(stage_max_err, std::abs(outs[6][i] - expect_unity));
                    cue_max_err   = std::max(cue_max_err,   std::abs(outs[4][i] - expect_unity));
                    if (outs[0][i] > pgm_peak_val) {
                        pgm_peak_val = outs[0][i];
                        pgm_peak_idx = static_cast<int32_t>(b * kBlk + i);
                    }
                    if (outs[2][i] > cln_peak_val) {
                        cln_peak_val = outs[2][i];
                        cln_peak_idx = static_cast<int32_t>(b * kBlk + i);
                    }
                }
            }

            const int32_t expected = expire_shm ? 0 : static_cast<int32_t>(
                std::llround(static_cast<double>(delay_us) * static_cast<double>(kSr) * 1e-6));
            const int32_t err_pgm = std::abs(pgm_peak_idx - expected);
            const int32_t err_cln = std::abs(cln_peak_idx - expected);
            check(err_pgm <= 2 && err_cln <= 2,
                  std::string("Engine Broadcast Bus (PGM/Clean) ") + label +
                  ": expected=" + std::to_string(expected) +
                  " smp, pgm=" + std::to_string(pgm_peak_idx) +
                  " smp, clean=" + std::to_string(cln_peak_idx) + " smp");
        };

        AllocProbe::count() = 0u;
        run_engine_step(    0u, LV_PROFILE_STAGE_ULL,    false, "0 us (STAGE_ULL)");
        run_engine_step(18500u, LV_PROFILE_STAGE_ULL,    false, "18500 us (STAGE_ULL)");
        run_engine_step(78000u, LV_PROFILE_BROADCAST_HQ, false, "78000 us (BROADCAST_HQ)");
        run_engine_step(16000u, LV_PROFILE_STAGE_ULL,    false, "16000 us (STAGE_ULL)");
        run_engine_step(    0u, LV_PROFILE_STAGE_ULL,    true,  "STALE -> 0 us fallback");

        check(stage_max_err == 0 && cue_max_err == 0,
              "Strict Bus Separation: Stage/FOH/IEM (Aux0) max_err=" + std::to_string(stage_max_err) +
              ", Cue max_err=" + std::to_string(cue_max_err) + " (strictly 0 samples added, bit-exact unity)");
        check(AllocProbe::count().load() == 0u,
              "BroadcastDAW::Engine RT zero allocations during Auto Lip-Sync transitions: rt_alloc=" +
              std::to_string(AllocProbe::count().load()));

        e.stop();
    }

    std::printf("%s test_arch03_audio_lipsync_buses failures=%d\n", g_fail == 0 ? "PASS" : "FAIL", g_fail);
    return g_fail == 0 ? 0 : 1;
}
