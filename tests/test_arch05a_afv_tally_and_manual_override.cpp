/*
 * ARCH-05A Test: BroadcastDAW Audio-Follows-Video (AFV) via LanVidTallyArb_v1
 *                Smooth Open/Close + Instant Manual Override + rt_alloc == 0.
 * Copyright (c) 2026 BroadcastDAW / LanVid Contributors. Licensed under the MIT License.
 */
#include "alloc_hook.hpp"
#include "engine/daw_engine.hpp"
#include "lanvid/afv_tally_controller.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

int main() {
    constexpr uint32_t kSr = 48000u;
    constexpr uint32_t kBlock = 48u; /* 1 ms */

    /* 1. Prepare in-memory LanVidTallyArb_v1 v3 SHM */
    LvTallyArbShm shm{};
    shm.magic = LV_TALLY_ARB_MAGIC;
    shm.version = LV_TALLY_ARB_VERSION;
    shm.struct_size = static_cast<uint32_t>(sizeof(LvTallyArbShm));
    lv_tally_atomic_store_u64_rel(&shm.seq, 2ULL);

    /* 2. Prepare BroadcastDAW Engine in offline/test-driven mode */
    daw::Engine eng;
    daw::SessionConfig cfg{};
    cfg.clock = daw::ClockMode::Manual;
    cfg.sample_rate = kSr;
    cfg.block = kBlock;
    cfg.crosslink = false;
    cfg.av_shm = false;
    std::string err;
    if (!eng.start(cfg, err)) {
        std::fprintf(stderr, "FAIL: Engine::start failed: %s\n", err.c_str());
        return 1;
    }

    /* Route Track 0 and Track 1 from HW input 0 to PGM so Silent-Skip processes them */
    eng.edit([](daw::RoutingPlan &p) {
        p.ch[0].in_kind = static_cast<uint8_t>(daw::InKind::Hw);
        p.ch[0].in_ch = 0u;
        p.ch[0].pgm = true;
        p.ch[1].in_kind = static_cast<uint8_t>(daw::InKind::Hw);
        p.ch[1].in_ch = 0u;
        p.ch[1].pgm = true;
        p.bus[daw::kBusPgm].dest = daw::Dest{ static_cast<uint8_t>(daw::DestKind::Hw), 0u };
    });

    /* Configure Track 0 -> Camera Slot 1, Track 1 -> Camera Slot 2, both AFV enabled (-24 dB floor) */
    eng.set_afv_tally_master_enabled(true);
    lanvid::audio::AfvGroupConfig g0{};
    g0.afv_enabled = true;
    g0.camera_slot = 1u;
    g0.off_floor_db = -24.0f;
    g0.attack_ms = 20.0f;
    g0.release_ms = 100.0f;
    eng.set_afv_tally_group(0u, g0);

    lanvid::audio::AfvGroupConfig g1 = g0;
    g1.camera_slot = 2u;
    eng.set_afv_tally_group(1u, g1);

    /* Preallocate dummy HW buffers for Engine::process */
    std::vector<int32_t> in0(kBlock, 1000000);
    std::vector<int32_t> out0(kBlock, 0);
    const int32_t *hw_in[1] = { in0.data() };
    int32_t *hw_out[1] = { out0.data() };

    /* Warm up engine */
    uint64_t now_ns = 20000000000ULL;
    eng.process(hw_in, 1u, hw_out, 1u, kBlock, static_cast<int64_t>(now_ns));

    /* Reset RT allocation probe (Engine::process marks the RT audio thread) */
    daw::AllocProbe::count().store(0u, std::memory_order_relaxed);

    /* 3. Phase A: Camera Slot 1 = STANDBY, Camera Slot 2 = PROGRAM */
    uint8_t tallies[LV_TALLY_MAX_STREAMS]{};
    tallies[1] = static_cast<uint8_t>(LV_TALLY_STANDBY);
    tallies[2] = static_cast<uint8_t>(LV_TALLY_PROGRAM);
    lv_tally_arb_write_controller(&shm, LV_TALLY_CTRL_OBS, 1ULL, now_ns, 1001u, tallies);

    float g0_mid_close = 1.0f;
    for (int blk = 0; blk < 600; ++blk) {
        now_ns += 1000000ULL;
        lv_tally_arb_write_controller(&shm, LV_TALLY_CTRL_OBS, static_cast<uint64_t>(blk + 2), now_ns, 1001u, tallies);
        eng.poll_tally_arb_afv_from(&shm, now_ns);
        eng.process(hw_in, 1u, hw_out, 1u, kBlock, static_cast<int64_t>(now_ns));
        if (blk == 99) {
            g0_mid_close = eng.afv_tally().group_gain(0u);
        }
    }
    const float g0_closed = eng.afv_tally().group_gain(0u);
    const float g1_open   = eng.afv_tally().group_gain(1u);

    /* 4. Phase B: Camera Slot 1 enters PROGRAM -> smoothly opens to 0 dB (1.0f) */
    tallies[1] = static_cast<uint8_t>(LV_TALLY_PROGRAM);
    tallies[2] = static_cast<uint8_t>(LV_TALLY_PREVIEW);
    for (int blk = 0; blk < 150; ++blk) {
        now_ns += 1000000ULL;
        lv_tally_arb_write_controller(&shm, LV_TALLY_CTRL_OBS, static_cast<uint64_t>(700 + blk), now_ns, 1001u, tallies);
        eng.poll_tally_arb_afv_from(&shm, now_ns);
        eng.process(hw_in, 1u, hw_out, 1u, kBlock, static_cast<int64_t>(now_ns));
    }
    const float g0_reopened = eng.afv_tally().group_gain(0u);
    const float g1_closing  = eng.afv_tally().group_gain(1u);

    /* 5. Phase C: Camera Slot 1 leaves PROGRAM -> starts closing, then ENGINEER MOVES FADER MANUALLY! */
    tallies[1] = static_cast<uint8_t>(LV_TALLY_STANDBY);
    for (int blk = 0; blk < 200; ++blk) {
        now_ns += 1000000ULL;
        lv_tally_arb_write_controller(&shm, LV_TALLY_CTRL_OBS, static_cast<uint64_t>(900 + blk), now_ns, 1001u, tallies);
        eng.poll_tally_arb_afv_from(&shm, now_ns);
        eng.process(hw_in, 1u, hw_out, 1u, kBlock, static_cast<int64_t>(now_ns));
    }
    const float g0_before_override = eng.afv_tally().group_gain(0u);

    /* Instant Manual Override */
    eng.notify_manual_fader_move(0u);
    now_ns += 1000000ULL;
    eng.poll_tally_arb_afv_from(&shm, now_ns);
    eng.process(hw_in, 1u, hw_out, 1u, kBlock, static_cast<int64_t>(now_ns));

    const bool ov_flag = eng.is_afv_manual_override(0u);
    const float g0_after_override = eng.afv_tally().group_gain(0u);
    const bool g1_still_afv = eng.afv_tally().is_afv_active_for_group(1u);

    /* 6. Verify fail-safe open on stale SHM (> 1.5 s) for group 1 */
    const uint64_t stale_ns = now_ns + 2500000000ULL;
    for (int blk = 0; blk < 150; ++blk) {
        eng.poll_tally_arb_afv_from(&shm, stale_ns + static_cast<uint64_t>(blk) * 1000000ULL);
        eng.process(hw_in, 1u, hw_out, 1u, kBlock, static_cast<int64_t>(stale_ns + static_cast<uint64_t>(blk) * 1000000ULL));
    }
    const float g1_failsafe = eng.afv_tally().group_gain(1u);

    const uint64_t rt_allocs = daw::AllocProbe::count().load(std::memory_order_relaxed);
    eng.stop();

    const float closed_db = 20.0f * std::log10(std::max(1e-6f, g0_closed));
    std::printf("[ARCH-05A BroadcastDAW AFV] g0_mid_close=%.4f g0_closed=%.4f (%.2f dB) g1_open=%.4f "
                "g0_reopen=%.4f g1_closing=%.4f g0_pre_ov=%.4f ov=%d g0_post_ov=%.4f g1_afv=%d "
                "g1_failsafe=%.4f rt_alloc=%llu\n",
                g0_mid_close, g0_closed, closed_db, g1_open, g0_reopened, g1_closing,
                g0_before_override, ov_flag ? 1 : 0, g0_after_override, g1_still_afv ? 1 : 0,
                g1_failsafe, static_cast<unsigned long long>(rt_allocs));

    if (!(g0_mid_close < 0.85f && g0_mid_close > 0.15f)) {
        std::fprintf(stderr, "FAIL: AFV close ramp not smooth (mid=%.4f)\n", g0_mid_close);
        return 1;
    }
    if (std::fabs(closed_db - (-24.0f)) > 0.5f) {
        std::fprintf(stderr, "FAIL: AFV off-PGM floor mismatch (got %.2f dB, expected -24.0 dB)\n", closed_db);
        return 1;
    }
    if (std::fabs(g1_open - 1.0f) > 1e-4f) {
        std::fprintf(stderr, "FAIL: PGM group 1 was not open at 0 dB (got %.4f)\n", g1_open);
        return 1;
    }
    if (g0_reopened < 0.99f) {
        std::fprintf(stderr, "FAIL: group 0 did not reopen to 0 dB on PGM (got %.4f)\n", g0_reopened);
        return 1;
    }
    if (!(g1_closing < 0.5f)) {
        std::fprintf(stderr, "FAIL: group 1 did not attenuate when leaving PGM (got %.4f)\n", g1_closing);
        return 1;
    }
    if (!(g0_before_override < 0.35f)) {
        std::fprintf(stderr, "FAIL: group 0 did not attenuate before manual override (got %.4f)\n", g0_before_override);
        return 1;
    }
    if (!ov_flag || std::fabs(g0_after_override - 1.0f) > 1e-6f) {
        std::fprintf(stderr, "FAIL: manual override did not disengage AFV instantaneously (ov=%d, g=%.4f)\n",
                     ov_flag ? 1 : 0, g0_after_override);
        return 1;
    }
    if (!g1_still_afv) {
        std::fprintf(stderr, "FAIL: manual override on group 0 affected group 1\n");
        return 1;
    }
    if (g1_failsafe < 0.99f) {
        std::fprintf(stderr, "FAIL: stale SHM did not fail-safe open group 1 (got %.4f)\n", g1_failsafe);
        return 1;
    }
    if (rt_allocs != 0u) {
        std::fprintf(stderr, "FAIL: RT heap allocations detected (%llu != 0)\n",
                     static_cast<unsigned long long>(rt_allocs));
        return 1;
    }

    std::printf("PASS: test_arch05a_afv_tally_and_manual_override\n");
    return 0;
}
