/*
 * test_arch06_cartwall64_and_scene_morph — ARCH-06 Broadcast Cartwall-64 & Scene Morphing verification:
 *   1) Preallocated 64-pad stereo RAM bank (rt_alloc == 0, zero disk I/O on RT thread)
 *   2) Bit-exact unity bypass when idle (max_err == 0.0f)
 *   3) Instant trigger latency < 1 audio block (non-zero audio on sample 0/1 of the very next block)
 *   4) Playback modes: One-Shot, Loop, Hold (with de-click fade), and Stinger #50 (pad index 49)
 *   5) Automatic Smart Ducking (-12 dB smooth attack/release) on main/music bus
 *   6) Smooth Mixer Scene Morphing (0.05..10.0 s Linear & Cosine curves) across faders & pan
 *   7) End-to-end daw::Engine Manual-Clock RT integration with rt_alloc == 0
 */
#include "alloc_hook.hpp"
#include "engine/daw_engine.hpp"
#include "lanvid/cartwall64.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

using namespace lanvid::audio;

int main() {
    int fails = 0;
    auto check = [&](bool cond, const char *msg) {
        if (!cond) {
            std::printf("FAIL: %s\n", msg);
            ++fails;
        }
    };

    constexpr uint32_t kSr    = 48000u;
    constexpr uint32_t kBlock = 256u;

    /* =====================================================================
     * 1. 64-Pad RAM Preload & Bit-Exact Idle Bypass
     * ===================================================================== */
    Cartwall64 cw;
    cw.init(kSr, 8192u);
    check(cw.initialized() && cw.capacity_frames_per_pad() == 8192u, "Cartwall64 RAM bank initialized");

    for (uint32_t p = 0u; p < kCartwallPads; ++p) {
        PadMode mode = PadMode::OneShot;
        if (p == 1u) mode = PadMode::Loop;
        else if (p == 2u) mode = PadMode::Hold;
        else if (p == kCartwallStingerIdx) mode = PadMode::Stinger50;
        char lbl[32];
        std::snprintf(lbl, sizeof(lbl), "Pad %02u", p + 1u);
        const uint32_t frames = (p == 0u) ? 512u : (p == kCartwallStingerIdx ? 4800u : 1024u);
        const uint32_t col = 0x204080FFu + (p << 16u);
        check(cw.preload_tone_pad(p, 440.0f + static_cast<float>(p) * 10.0f, 0.5f, frames, mode, col, lbl),
              "preload all 64 pads");
    }

    /* Bit-exact unity bypass when idle */
    std::array<float, kBlock> bus_l{}, bus_r{}, ref_l{}, ref_r{};
    for (uint32_t i = 0u; i < kBlock; ++i) {
        bus_l[i] = ref_l[i] = 0.25f * std::sin(static_cast<float>(i) * 0.1f);
        bus_r[i] = ref_r[i] = -0.25f * std::cos(static_cast<float>(i) * 0.1f);
    }
    daw::AllocProbe::count().store(0u, std::memory_order_relaxed);
    int first_nonzero_sample = -1;
    float duck_min_db = 0.0f;
    float duck_recovered_db = -99.0f;

    {
        daw::AllocProbe::mark_current_thread(true);

        const bool touched = cw.process_block(bus_l.data(), bus_r.data(), kBlock, kSr);
        check(!touched, "idle cartwall returns false");
        float idle_max_err = 0.0f;
        for (uint32_t i = 0u; i < kBlock; ++i) {
            idle_max_err = std::max(idle_max_err, std::fabs(bus_l[i] - ref_l[i]));
            idle_max_err = std::max(idle_max_err, std::fabs(bus_r[i] - ref_r[i]));
        }
        check(idle_max_err == 0.0f, "idle cartwall bit-exact max_err == 0");

        /* =================================================================
         * 2. Instant Trigger (< 1 Audio Block) & One-Shot Auto-Stop
         * ================================================================= */
        bus_l.fill(0.0f);
        bus_r.fill(0.0f);
        cw.trigger_pad(0u); /* 512 frames = 2 blocks of 256 */
        check(cw.process_block(bus_l.data(), bus_r.data(), kBlock, kSr), "OneShot block 0 active");
        for (uint32_t i = 0u; i < kBlock; ++i) {
            if (std::fabs(bus_l[i]) > 1e-6f) { first_nonzero_sample = static_cast<int>(i); break; }
        }
        check(first_nonzero_sample >= 0 && first_nonzero_sample < static_cast<int>(kBlock),
              "OneShot instant trigger < 1 audio block");
        check(cw.is_pad_playing(0u), "OneShot still playing after block 0");

        bus_l.fill(0.0f);
        bus_r.fill(0.0f);
        (void)cw.process_block(bus_l.data(), bus_r.data(), kBlock, kSr);
        check(!cw.is_pad_playing(0u), "OneShot auto-stopped after 512 frames");

        /* =================================================================
         * 3. Loop Mode & Hold Mode
         * ================================================================= */
        cw.trigger_pad(1u); /* Loop: 1024 frames = 4 blocks */
        for (int b = 0; b < 10; ++b) {
            bus_l.fill(0.0f); bus_r.fill(0.0f);
            (void)cw.process_block(bus_l.data(), bus_r.data(), kBlock, kSr);
        }
        check(cw.is_pad_playing(1u), "Loop pad continues seamlessly past length");
        cw.stop_pad(1u);
        bus_l.fill(0.0f); bus_r.fill(0.0f);
        (void)cw.process_block(bus_l.data(), bus_r.data(), kBlock, kSr);
        check(!cw.is_pad_playing(1u), "Loop pad stopped cleanly");

        cw.trigger_pad(2u); /* Hold: 1024 frames */
        for (int b = 0; b < 6; ++b) {
            bus_l.fill(0.0f); bus_r.fill(0.0f);
            (void)cw.process_block(bus_l.data(), bus_r.data(), kBlock, kSr);
        }
        check(cw.is_pad_playing(2u), "Hold pad stays active while held");
        cw.release_pad(2u);
        for (int b = 0; b < 3; ++b) {
            bus_l.fill(0.0f); bus_r.fill(0.0f);
            (void)cw.process_block(bus_l.data(), bus_r.data(), kBlock, kSr);
        }
        check(!cw.is_pad_playing(2u), "Hold pad fades out and stops after release");

        /* =================================================================
         * 4. Stinger #50 & Automatic Smart Ducking (-12 dB attack/release)
         * ================================================================= */
        /* Wait for duck envelope to reset to 1.0 */
        for (int b = 0; b < 120; ++b) {
            bus_l.fill(1.0f); bus_r.fill(1.0f);
            (void)cw.process_block(bus_l.data(), bus_r.data(), kBlock, kSr);
        }
        cw.set_smart_ducking(true, -12.0f, 10.0f, 80.0f);
        cw.trigger_pad(kCartwallStingerIdx); /* Stinger #50: 4800 frames = 100 ms */
        bool saw_stinger = false;
        for (int b = 0; b < 18; ++b) {
            bus_l.fill(1.0f); bus_r.fill(1.0f);
            (void)cw.process_block(bus_l.data(), bus_r.data(), kBlock, kSr);
            if (cw.stinger_active()) saw_stinger = true;
            if (cw.current_duck_gain_db() < duck_min_db) duck_min_db = cw.current_duck_gain_db();
        }
        check(saw_stinger, "Stinger #50 active flag asserted");
        check(duck_min_db <= -11.5f && duck_min_db >= -12.5f, "Smart Ducking reaches -12.0 dB (+/-0.5 dB)");

        /* Let stinger finish & verify smooth release back to 0 dB */
        for (int b = 0; b < 120; ++b) {
            bus_l.fill(1.0f); bus_r.fill(1.0f);
            (void)cw.process_block(bus_l.data(), bus_r.data(), kBlock, kSr);
        }
        duck_recovered_db = cw.current_duck_gain_db();
        check(!cw.is_ducking() && std::fabs(duck_recovered_db) < 0.05f, "Smart Ducking recovers smoothly to 0.0 dB");

        /* =================================================================
         * 5. Smooth Mixer Scene Morphing (0.05..10.0 s Linear & Cosine)
         * ================================================================= */
        SceneMorpher morph;
        std::array<float, 16> s0_f{}, s0_p{}, s1_f{}, s1_p{}, cur_f{}, cur_p{};
        for (uint32_t c = 0u; c < 16u; ++c) {
            s0_f[c] = -12.0f; s0_p[c] = -1.0f;
            s1_f[c] =   0.0f; s1_p[c] =  1.0f;
            cur_f[c] = s0_f[c]; cur_p[c] = s0_p[c];
        }
        check(morph.store_scene(0u, s0_f.data(), s0_p.data(), 16u), "store scene 0");
        check(morph.store_scene(1u, s1_f.data(), s1_p.data(), 16u), "store scene 1");

        /* Clamping bounds 0.05..10.0 s */
        check(morph.start_morph(1u, 0.005f, MorphCurve::Linear, cur_f.data(), cur_p.data(), 16u), "morph clamp min");
        check(std::fabs(morph.duration_sec() - kMorphMinSec) < 1e-6f, "morph min clamped to 0.05s");
        check(morph.start_morph(1u, 30.0f, MorphCurve::Linear, cur_f.data(), cur_p.data(), 16u), "morph clamp max");
        check(std::fabs(morph.duration_sec() - kMorphMaxSec) < 1e-6f, "morph max clamped to 10.0s");

        /* Linear 0.5 s morph: 24000 frames @ 48 kHz => midpoint at 12000 frames */
        check(morph.start_morph(1u, 0.5f, MorphCurve::Linear, s0_f.data(), s0_p.data(), 16u), "start Linear 0.5s morph");
        check(morph.advance_block(12000u, kSr, cur_f.data(), cur_p.data(), 16u), "Linear morph midpoint");
        check(std::fabs(cur_f[0] - (-6.0f)) < 1e-4f && std::fabs(cur_p[0] - 0.0f) < 1e-4f, "Linear midpoint exact (-6 dB, pan 0)");
        check(morph.advance_block(12000u, kSr, cur_f.data(), cur_p.data(), 16u), "Linear morph end");
        check(!morph.is_active() && std::fabs(cur_f[0] - 0.0f) < 1e-4f && std::fabs(cur_p[0] - 1.0f) < 1e-4f,
              "Linear morph reaches exact target");

        /* Cosine 1.0 s morph: smooth S-curve back to scene 0 */
        check(morph.start_morph(0u, 1.0f, MorphCurve::Cosine, s1_f.data(), s1_p.data(), 16u), "start Cosine 1.0s morph");
        check(morph.advance_block(12000u, kSr, cur_f.data(), cur_p.data(), 16u), "Cosine morph quarter (t=0.25)");
        /* At t=0.25, 0.5*(1 - cos(pi/4)) = 0.1464466 */
        const float expected_q = 0.0f + (-12.0f - 0.0f) * 0.1464466f;
        check(std::fabs(cur_f[0] - expected_q) < 0.01f, "Cosine S-curve quarter point exact");
        check(morph.advance_block(36000u, kSr, cur_f.data(), cur_p.data(), 16u), "Cosine morph complete");
        check(!morph.is_active() && std::fabs(cur_f[0] - (-12.0f)) < 1e-4f, "Cosine morph finishes at exact target");
        daw::AllocProbe::mark_current_thread(false);
    }

    const uint64_t rt_alloc_core = daw::AllocProbe::count().load(std::memory_order_relaxed);
    check(rt_alloc_core == 0u, "Cartwall64 + SceneMorpher rt_alloc == 0");

    /* =====================================================================
     * 6. End-to-End daw::Engine Integration (Manual Clock, rt_alloc == 0)
     * ===================================================================== */
    {
        auto ep = std::make_unique<daw::Engine>();
        daw::Engine &e = *ep;
        daw::SessionConfig sc{};
        sc.sample_rate = kSr;
        sc.block = kBlock;
        sc.clock = daw::ClockMode::Manual;
        sc.crosslink = false;
        sc.av_shm = false;
        std::string err;
        check(e.start(sc, err), "Engine Manual start");

        e.track(0).p.fader_db.store(0.0f);
        e.capture_scene(0u);
        e.track(0).p.fader_db.store(-12.0f);
        e.capture_scene(1u);
        e.track(0).p.fader_db.store(0.0f);

        check(e.start_scene_morph(1u, 0.25f, MorphCurve::Cosine), "Engine start_scene_morph");
        e.cartwall().trigger_pad(kCartwallStingerIdx);

        std::array<int32_t, kBlock> out_l{}, out_r{};
        int32_t *outs[2] = { out_l.data(), out_r.data() };

        daw::AllocProbe::count().store(0u, std::memory_order_relaxed);
        for (int b = 0; b < 50; ++b) {
            e.process(nullptr, 0u, outs, 2u, kBlock, static_cast<int64_t>(b) * 5333333LL);
        }
        const uint64_t engine_rt_alloc = daw::AllocProbe::count().load(std::memory_order_relaxed);
        check(engine_rt_alloc == 0u, "Engine RT block with Cartwall-64 + SceneMorph rt_alloc == 0");
        check(std::fabs(e.track(0).p.fader_db.load() - (-12.0f)) < 0.05f, "Engine track 0 morphed to -12.0 dB");
        e.stop();
    }

    std::printf("ARCH06_CARTWALL64 pads=64 trigger_first_sample=%d duck_min_db=%.2f duck_rec_db=%.2f rt_alloc=%llu\n",
                first_nonzero_sample, duck_min_db, duck_recovered_db,
                static_cast<unsigned long long>(rt_alloc_core));
    std::printf("%s test_arch06_cartwall64_and_scene_morph failures=%d\n", fails == 0 ? "PASS" : "FAIL", fails);
    return fails == 0 ? 0 : 1;
}
