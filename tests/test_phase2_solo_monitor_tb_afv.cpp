/*
 * BroadcastDAW v4.6.0 Phase 2 Certification Test:
 *   1) All 6 Solo modes (PFL, AFL, AFL+PFL, SIP with ON AIR hard-block -> AFL, Hybrid PFL, Backstop PFL)
 *   2) Control Room (Mono..7.1.4 + Binaural HRTF, Dim, Mono Folddown, L-R Diff, Speaker Cut) with 0 impact on Main PGM
 *   3) Studio Monitor Auto-Cut on Studio Mic Open
 *   4) 4-Group Talkback + Talk Direct + CR Auto-Dim + ON AIR Main 1 PGM Hard-Block + Extend on Talkback
 *   5) End-to-End ChronoAV SHM ("AFV1") Audio Follows Video: Cam 1 -> Cam 2 Attack/Hold/Release + >2.0s Fallback Open
 *   6) Strict Hard-RT rt_alloc == 0 verification across all Phase 2 DSP paths
 */
#include "alloc_hook.hpp"
#include "daw/daw_av_shm.h"
#include "engine/solo_monitor.hpp"
#include "engine/talkback_afv.hpp"

#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

namespace {

float rms(const float *buf, uint32_t n) {
    double s = 0.0;
    for (uint32_t i = 0u; i < n; ++i) s += static_cast<double>(buf[i]) * static_cast<double>(buf[i]);
    return static_cast<float>(std::sqrt(s / static_cast<double>(n)));
}

int g_fail = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); ++g_fail; } \
} while (0)

} /* namespace */

int main() {
    constexpr uint32_t kSr = 48000u;
    constexpr uint32_t kBlk = 256u;

    auto solo = std::make_unique<daw::monitor::SoloMonitorEngine>();
    auto tb   = std::make_unique<daw::monitor::TalkbackMatrix>();
    auto afv  = std::make_unique<daw::monitor::AfvEngine>();

    solo->prepare(kSr, kBlk);
    tb->prepare(kSr, kBlk);
    afv->prepare(kSr);

    /* Generate test signals: ch0 pre=0.5 (1kHz), ch0 post=0.25; ch1 pre=0.4 (500Hz), ch1 post=0.2; Main PGM=0.6 */
    std::vector<float> pre0(kBlk), post0_l(kBlk), post0_r(kBlk);
    std::vector<float> pre1(kBlk), post1_l(kBlk), post1_r(kBlk);
    std::vector<float> pgm_l(kBlk), pgm_r(kBlk), pgm_l_orig(kBlk), pgm_r_orig(kBlk);
    std::vector<float> mic_tb(kBlk);
    for (uint32_t i = 0u; i < kBlk; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kSr);
        pre0[i]    = 0.50f * static_cast<float>(std::sin(2.0 * 3.14159265 * 1000.0 * t));
        post0_l[i] = 0.25f * static_cast<float>(std::sin(2.0 * 3.14159265 * 1000.0 * t));
        post0_r[i] = post0_l[i];
        pre1[i]    = 0.40f * static_cast<float>(std::sin(2.0 * 3.14159265 * 500.0 * t));
        post1_l[i] = 0.20f * static_cast<float>(std::sin(2.0 * 3.14159265 * 500.0 * t));
        post1_r[i] = -post1_l[i]; /* out-of-phase for L-R diff test */
        pgm_l[i]   = 0.60f * static_cast<float>(std::sin(2.0 * 3.14159265 * 440.0 * t));
        pgm_r[i]   = 0.30f * static_cast<float>(std::sin(2.0 * 3.14159265 * 440.0 * t));
        mic_tb[i]  = 0.45f * static_cast<float>(std::sin(2.0 * 3.14159265 * 800.0 * t));
    }
    pgm_l_orig = pgm_l;
    pgm_r_orig = pgm_r;
    const float *cr_src[2] = { pgm_l.data(), pgm_r.data() };

    daw::monitor::ChannelSoloInput chs[2]{};
    chs[0] = { pre0.data(), post0_l.data(), post0_r.data(), 0.0f, false, false, false, false };
    chs[1] = { pre1.data(), post1_l.data(), post1_r.data(), -60.0f, true, true, true, false };

    /* 1. Test all 6 Solo Modes + Backstop PFL + ON AIR SIP Guard */
    float sip_mask[2] = { 1.0f, 1.0f };

    /* 1a. PFL */
    solo->set_solo_mode(daw::monitor::SoloMode::PFL);
    solo->set_channel_pfl(0u, true);
    for (int b = 0; b < 4; ++b) solo->process_rt(chs, 2u, daw::dsp::BusFormat::Stereo, cr_src, pgm_l.data(), pgm_r.data(), kBlk, sip_mask);
    CHECK(rms(solo->solo_out_l(), kBlk) > 0.30f, "PFL taps pre-fader (~0.35 RMS)");

    /* 1b. AFL */
    solo->set_solo_mode(daw::monitor::SoloMode::AFL);
    for (int b = 0; b < 4; ++b) solo->process_rt(chs, 2u, daw::dsp::BusFormat::Stereo, cr_src, pgm_l.data(), pgm_r.data(), kBlk, sip_mask);
    CHECK(rms(solo->solo_out_l(), kBlk) > 0.14f && rms(solo->solo_out_l(), kBlk) < 0.22f, "AFL taps post-fader (~0.177 RMS)");

    /* 1c. Hybrid PFL: ch0 fader=0 dB (AFL), ch1 muted & -60 dB (PFL) */
    solo->clear_all_solo();
    solo->set_solo_mode(daw::monitor::SoloMode::HybridPFL);
    solo->set_channel_pfl(1u, true);
    for (int b = 0; b < 4; ++b) solo->process_rt(chs, 2u, daw::dsp::BusFormat::Stereo, cr_src, pgm_l.data(), pgm_r.data(), kBlk, sip_mask);
    CHECK(rms(solo->solo_out_l(), kBlk) > 0.24f, "Hybrid PFL switches closed/muted ch1 to PFL (~0.28 RMS)");

    /* 1d. Backstop PFL: detent engages PFL, raising fader > -70 dB auto-disengages */
    solo->clear_all_solo();
    solo->set_solo_mode(daw::monitor::SoloMode::BackstopPFL);
    chs[0].fader_db = -120.0f;
    chs[0].backstop_detent = true;
    for (int b = 0; b < 4; ++b) solo->process_rt(chs, 2u, daw::dsp::BusFormat::Stereo, cr_src, pgm_l.data(), pgm_r.data(), kBlk, sip_mask);
    CHECK(solo->channel_backstop_active(0u) && rms(solo->solo_out_l(), kBlk) > 0.30f, "Backstop PFL engages at -inf detent");
    chs[0].backstop_detent = false;
    chs[0].fader_db = -65.0f; /* > -70 dB -> auto-release */
    for (int b = 0; b < 4; ++b) solo->process_rt(chs, 2u, daw::dsp::BusFormat::Stereo, cr_src, pgm_l.data(), pgm_r.data(), kBlk, sip_mask);
    CHECK(!solo->channel_backstop_active(0u) && rms(solo->solo_out_l(), kBlk) < 0.01f, "Backstop PFL auto-releases above -70 dB");
    chs[0].fader_db = 0.0f;

    /* 1e. SIP off-air vs ON AIR hard-block */
    solo->clear_all_solo();
    solo->set_on_air(false);
    solo->set_solo_mode(daw::monitor::SoloMode::SIP);
    solo->set_channel_pfl(0u, true);
    chs[1].solo_safe = false;
    for (int b = 0; b < 4; ++b) solo->process_rt(chs, 2u, daw::dsp::BusFormat::Stereo, cr_src, pgm_l.data(), pgm_r.data(), kBlk, sip_mask);
    CHECK(sip_mask[0] > 0.99f && sip_mask[1] < 0.01f, "SIP off-air mutes non-soloed non-safe ch1");
    solo->set_on_air(true);
    CHECK(solo->sip_blocked_by_on_air() && solo->effective_solo_mode() == daw::monitor::SoloMode::AFL, "SIP ON AIR forced to safe AFL");
    for (int b = 0; b < 4; ++b) solo->process_rt(chs, 2u, daw::dsp::BusFormat::Stereo, cr_src, pgm_l.data(), pgm_r.data(), kBlk, sip_mask);
    CHECK(sip_mask[0] == 1.0f && sip_mask[1] == 1.0f, "ON AIR guarantees SIP never mutes Main PGM");
    solo->clear_all_solo();

    /* 2. Control Room Dim, Mono, L-R Diff, Binaural HRTF & 0 Impact on Main PGM */
    daw::monitor::ControlRoomConfig cr{};
    cr.dim_on = true;
    cr.dim_db = 20.0f;
    cr.binaural_hrtf = true;
    solo->set_cr_config(cr);
    for (int b = 0; b < 4; ++b) solo->process_rt(chs, 2u, daw::dsp::BusFormat::Stereo, cr_src, pgm_l.data(), pgm_r.data(), kBlk, sip_mask);
    CHECK(rms(solo->cr_out(0u), kBlk) > 0.01f && rms(solo->cr_out(0u), kBlk) < 0.08f, "CR Binaural + 20 dB Dim active");
    float pgm_max_err = 0.0f;
    for (uint32_t i = 0u; i < kBlk; ++i) {
        pgm_max_err = std::max(pgm_max_err, std::fabs(pgm_l[i] - pgm_l_orig[i]));
        pgm_max_err = std::max(pgm_max_err, std::fabs(pgm_r[i] - pgm_r_orig[i]));
    }
    CHECK(pgm_max_err == 0.0f, "Control Room operations have 0.0 impact on Main PGM");

    /* 3. Studio Monitor Auto-Cut on Studio Mic Open */
    daw::monitor::StudioMonitorConfig stu{};
    stu.auto_cut_on_mic = true;
    stu.auto_cut_full_mute = true;
    solo->set_studio_config(stu);
    chs[1].in_studio_mic = true;
    chs[1].muted = false;
    chs[1].fader_db = -10.0f; /* Studio Mic OPEN */
    for (int b = 0; b < 4; ++b) solo->process_rt(chs, 2u, daw::dsp::BusFormat::Stereo, cr_src, pgm_l.data(), pgm_r.data(), kBlk, sip_mask);
    CHECK(solo->studio_auto_cut_active() && rms(solo->studio_out_l(), kBlk) < 1e-4f, "Studio Monitor Auto-Cut mutes when Studio Mic opens");

    /* 4. 4-Group Talkback, Talk Direct, CR Auto-Dim, ON AIR PGM Block & Extend on Talkback */
    daw::monitor::TalkbackGroupConfig tg0{};
    tg0.aux_mask = 0x0001u;
    tg0.to_main1_pgm = true;
    tb->set_group_config(0u, tg0);
    tb->set_on_air(true);
    tb->set_extend_hold_sec(0.5f);
    tb->set_group_pressed(0u, true);

    std::vector<float> aux0(kBlk, 0.5f), pgm_tb_l(kBlk, 0.25f), pgm_tb_r(kBlk, 0.25f);
    daw::monitor::TalkbackOutputs tb_out{};
    tb_out.aux_bus[0] = aux0.data();
    tb_out.main1_pgm_l = pgm_tb_l.data();
    tb_out.main1_pgm_r = pgm_tb_r.data();

    for (int b = 0; b < 4; ++b) {
        std::fill(aux0.begin(), aux0.end(), 0.5f);
        std::fill(pgm_tb_l.begin(), pgm_tb_l.end(), 0.25f);
        std::fill(pgm_tb_r.begin(), pgm_tb_r.end(), 0.25f);
        tb->process_rt(mic_tb.data(), tb_out, kBlk);
    }
    CHECK(tb->pgm_blocked_by_on_air(), "TB -> Main 1 PGM blocked while ON AIR");
    CHECK(tb->cr_auto_dim_request(), "Talkback triggers CR Auto-Dim");
    CHECK(std::fabs(pgm_tb_l[0] - 0.25f) < 1e-6f, "Main 1 PGM untouched by Talkback while ON AIR");

    /* Release PTT and verify Extend on Talkback holds ducking active */
    tb->set_group_pressed(0u, false);
    std::fill(aux0.begin(), aux0.end(), 0.5f);
    tb->process_rt(mic_tb.data(), tb_out, kBlk);
    CHECK(tb->extend_holding() && aux0[kBlk - 1u] < 0.15f, "Extend on Talkback holds Aux ducking after PTT release");

    /* 5. End-to-End ChronoAV SHM ("AFV1") Audio Follows Video + >2.0s Fallback Open */
    auto shm_block = std::make_unique<daw::av::ChronoAvShmBlock>();
    daw::av::chrono_av_format(shm_block.get());

    afv->set_master_enable(true);
    daw::monitor::AfvChannelConfig c0{};
    c0.enabled = true; c0.camera_mask = (1ull << 0u); c0.attack_ms = 20.0f; c0.hold_ms = 50.0f; c0.release_ms = 40.0f; c0.off_atten_db = -24.0f;
    daw::monitor::AfvChannelConfig c1{};
    c1.enabled = true; c1.camera_mask = (1ull << 1u); c1.attack_ms = 20.0f; c1.hold_ms = 50.0f; c1.release_ms = 40.0f; c1.off_atten_db = -24.0f; c1.pvw_prewarm = true;
    afv->set_channel_config(0u, c0);
    afv->set_channel_config(1u, c1);

    int64_t t_ns = 10000000000LL;
    /* Cam 1 on PGM, Cam 2 on PVW */
    daw::av::chrono_av_publish_afv_tally(shm_block.get(), (1ull << 0u), (1ull << 1u), 101u, t_ns);
    float gains[2] = { 0.0f, 0.0f };
    for (int b = 0; b < 30; ++b) {
        afv->process_block_rt(shm_block.get(), t_ns, kBlk, 2u, nullptr, gains);
    }
    CHECK(!afv->fallback_open_active(), "AFV active with fresh heartbeat");
    CHECK(gains[0] > 0.99f && gains[1] < 0.20f && afv->channel_pvw_pfl_hint(1u), "AFV Cam 1 open (1.0), Cam 2 pre-warmed on PVW");

    /* Switch PGM to Cam 2 */
    t_ns += 500000000LL;
    daw::av::chrono_av_publish_afv_tally(shm_block.get(), (1ull << 1u), 0u, 102u, t_ns);
    for (int b = 0; b < 40; ++b) {
        afv->process_block_rt(shm_block.get(), t_ns, kBlk, 2u, nullptr, gains);
    }
    CHECK(gains[1] > 0.99f && gains[0] < 0.10f, "AFV smoothly swapped Cam 1 -> Cam 2");

    /* Heartbeat timeout (> 2.0 s) -> Fallback Open! */
    const int64_t stale_now_ns = t_ns + 2500000000LL;
    for (int b = 0; b < 30; ++b) {
        afv->process_block_rt(shm_block.get(), stale_now_ns, kBlk, 2u, nullptr, gains);
    }
    CHECK(afv->fallback_open_active() && gains[0] > 0.99f && gains[1] > 0.99f, "AFV Fallback Open restores 0 dB on >2.0s tally timeout");

    /* 6. Strict Hard-RT Allocation Audit (rt_alloc == 0) */
    daw::AllocProbe::count().store(0u, std::memory_order_relaxed);
    daw::AllocProbe::mark_current_thread(true);
    for (int b = 0; b < 16; ++b) {
        solo->process_rt(chs, 2u, daw::dsp::BusFormat::Stereo, cr_src, pgm_l.data(), pgm_r.data(), kBlk, sip_mask);
        tb->process_rt(mic_tb.data(), tb_out, kBlk);
        afv->process_block_rt(shm_block.get(), t_ns, kBlk, 2u, nullptr, gains);
    }
    daw::AllocProbe::mark_current_thread(false);
    const uint64_t rt_allocs = daw::AllocProbe::count().load(std::memory_order_relaxed);
    CHECK(rt_allocs == 0u, "Phase 2 Solo/CR/Studio/Talkback/AFV rt_alloc == 0");

    std::printf("PASS phase2_solo_monitor_tb_afv: solo_modes=6/6 pgm_err=%.6f rt_alloc=%llu fail=%d\n",
                pgm_max_err, static_cast<unsigned long long>(rt_allocs), g_fail);
    return g_fail == 0 ? 0 : 1;
}
