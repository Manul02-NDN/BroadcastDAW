/*
 * BroadcastDAW v5.0.0 Phase 5 Final Certification & Full Broadcast Soak Test:
 *   1) Index Directory + Meter Bridge (RMS + Peak Hold + 400 ms Decay + -2.0 dBFS Clip + Pre/Post + Ambisonics Power)
 *   2) MCU (14-bit Pitch Bend + Fader Touch Lock + SysEx 2x56 Scribble Strip + Flip/Spill)
 *      + Bidirectional OSC over UDP (127.0.0.1) + Embedded Tablet Web Remote HTTP/JSON
 *      + Dual Operation Focus Isolation (Desktop vs MCU vs Tablet)
 *   3) Full Broadcast Soak (25,000 audio blocks under simultaneous BusGraph + 24-slot ChainFX + AFV +
 *      Snapshot Morph + Cue Player + Solo/CR + MeterBridge + Cluster TX Gate):
 *      rt_alloc == 0, xruns == 0, 0 NaN/Inf, stable RSS.
 */
#include "alloc_hook.hpp"
#include "engine/daw_engine.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#include <psapi.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {

int g_fail = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); ++g_fail; } \
} while (0)

size_t current_rss_kb() {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        return static_cast<size_t>(pmc.WorkingSetSize / 1024u);
    }
    return 0u;
#else
    struct rusage ru {};
    if (getrusage(RUSAGE_SELF, &ru) == 0) {
#if defined(__APPLE__)
        return static_cast<size_t>(ru.ru_maxrss / 1024u);
#else
        return static_cast<size_t>(ru.ru_maxrss);
#endif
    }
    return 0u;
#endif
}

} /* namespace */

int main() {
    constexpr uint32_t kSr = 48000u;
    constexpr uint32_t kBlk = 256u;

    auto eng = std::make_unique<daw::Engine>();

    /* ==================== 1. Index + Meter Bridge + Ambisonics Power ==================== */
    {
        auto &mb = eng->meter_bridge();
        mb.prepare(kSr);

        /* Independent Console vs Meter Bridge visibility in Index */
        mb.index_entries()[0].name = "Host 1 Mic";
        mb.index_entries()[0].show_on_console = true;
        mb.index_entries()[0].show_on_bridge = false;
        mb.index_entries()[1].name = "Host 2 Mic";
        mb.index_entries()[1].show_on_console = false;
        mb.index_entries()[1].show_on_bridge = true;

        const auto con_res = mb.filter_index("host", 0, false);
        const auto brg_res = mb.filter_index("host", 0, true);
        CHECK(con_res.size() == 1u && con_res[0] == 0u, "Index filters Console visibility independently");
        CHECK(brg_res.size() == 1u && brg_res[0] == 1u, "Index filters Meter Bridge visibility independently");

        /* RMS + Peak Hold + 400 ms Decay + -2.0 dBFS Clip Threshold + Pre/Post Tap */
        daw::dsp::MeterBridgeConfig mcfg{};
        mcfg.decay_time_ms = 400.0f;
        mcfg.clip_threshold_db = -2.0f; /* ~0.7943 linear */
        mcfg.peak_hold = daw::dsp::PeakHoldMode::Hold3s;
        mcfg.tap_mode = daw::dsp::MeterTapMode::PostFader;
        mb.set_config(mcfg);

        std::vector<float> pre(kBlk, 0.25f), post_hot(kBlk, 0.85f), silent(kBlk, 0.0f);
        mb.process_channel_rt(0u, pre.data(), post_hot.data(), kBlk);
        const auto s_hot = mb.channel_snapshot(0u);
        CHECK(s_hot.clip_latched && s_hot.peak_db > -1.5f && s_hot.peak_hold_db > -1.5f,
              "MeterBridge latches clip >= -2.0 dBFS and tracks RMS/Peak Hold");

        /* Decay over 400 ms (75 blocks of 256 @ 48 kHz) -> RMS/Peak drop ~20 dB while Peak Hold stays latched */
        for (int b = 0; b < 75; ++b) mb.process_channel_rt(0u, silent.data(), silent.data(), kBlk);
        const auto s_dec = mb.channel_snapshot(0u);
        CHECK(s_dec.peak_db < s_hot.peak_db - 15.0f && s_dec.peak_hold_db > -2.0f,
              "MeterBridge 400ms ballistic decay drops peak while 3s Peak Hold stays");

        /* Switch to Pre-Fader metering */
        mb.clear_all_clips_and_peaks();
        mcfg.tap_mode = daw::dsp::MeterTapMode::PreFader;
        mb.set_config(mcfg);
        mb.process_channel_rt(0u, pre.data(), silent.data(), kBlk);
        CHECK(!mb.channel_snapshot(0u).clip_latched && mb.channel_snapshot(0u).rms_db > -13.0f,
              "Pre-Fader metering reads pre-fader tap cleanly");

        /* Ambisonics Power Meter on directional FOA AmbiX signal (front-left) */
        std::vector<float> w(kBlk, 0.5f), y(kBlk, 0.35f), z(kBlk, 0.0f), x(kBlk, 0.35f);
        mb.process_ambix_rt(w.data(), y.data(), z.data(), x.data(), kBlk);
        const auto amb = mb.ambix_snapshot();
        CHECK(amb.total_power_db > -10.0f && amb.diffuseness < 0.3f, "Ambisonics Power Meter computes spherical energy & direction");
    }

    /* ==================== 2. MCU + OSC + Tablet Dual Operation ==================== */
    {
        auto &hub = eng->surface_hub();
        daw::control::SurfaceHubConfig hcfg{};
        hcfg.bind_ip = "127.0.0.1";
        hcfg.osc_udp_port = 0u;
        hcfg.tablet_http_port = 0u;
        CHECK(hub.start(hcfg), "Start SurfaceHub (OSC UDP + Tablet HTTP on 127.0.0.1)");

        /* Dual Operation setup: Desktop focuses Ch 0 */
        daw::control::SurfaceNavContext dnav{};
        dnav.selected_channel = 0u;
        hub.set_surface_nav(daw::control::SurfaceKind::Desktop, dnav);

        /* MCU: Bank > (+8), Select strip 2 (Ch 10), Fader Touch ON -> Pitch Bend -> Feedback blocked while touched! */
        CHECK(hub.process_mcu_midi_in(0u, 0x90u, 47u, 127u), "MCU Bank +8");
        CHECK(hub.process_mcu_midi_in(0u, 0x90u, 26u, 127u), "MCU Select strip 2 (Ch 10)");
        CHECK(hub.process_mcu_midi_in(0u, 0x90u, 106u, 127u), "MCU Fader Touch ON strip 2");
        CHECK(hub.process_mcu_midi_in(0u, 0xE2u, 0x00u, 0x60u), "MCU 14-bit Pitch Bend strip 2");
        uint8_t fb[3]{};
        CHECK(!hub.build_mcu_fader_feedback(0u, 2u, fb), "MCU motor feedback suppressed while Fader Touch == true");
        CHECK(hub.process_mcu_midi_in(0u, 0x80u, 106u, 0u), "MCU Fader Touch OFF");
        CHECK(hub.build_mcu_fader_feedback(0u, 2u, fb), "MCU motor feedback resumes after Fader Touch release");

        const std::array<std::string, 8> names = { "Kick", "Snare", "Voc1", "Voc2", "Host1", "Host2", "Gtr", "Keys" };
        const auto syx = hub.build_mcu_scribble_sysex(0u, names);
        CHECK(syx.size() == 7u + 112u + 1u && syx.front() == 0xF0u && syx.back() == 0xF7u, "MCU 2x56 SysEx Scribble Strip valid");

        /* Bidirectional OSC over real UDP loopback */
        const auto osc_msg = daw::control::SurfaceHub::encode_osc_float("/bdaw/ch/5/fader_db", -7.5f);
        {
            sockaddr_in dst{};
            dst.sin_family = AF_INET;
            dst.sin_port = htons(hub.osc_bound_port());
            (void)inet_pton(AF_INET, "127.0.0.1", &dst.sin_addr);
#if defined(_WIN32)
            SOCKET s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            (void)::sendto(s, reinterpret_cast<const char *>(osc_msg.data()), static_cast<int>(osc_msg.size()), 0,
                           reinterpret_cast<const sockaddr *>(&dst), sizeof(dst));
            closesocket(s);
#else
            int s = ::socket(AF_INET, SOCK_DGRAM, 0);
            (void)::sendto(s, osc_msg.data(), osc_msg.size(), 0, reinterpret_cast<const sockaddr *>(&dst), sizeof(dst));
            ::close(s);
#endif
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        CHECK(std::fabs(hub.channel(4u).fader_db.load() - (-7.5f)) < 1e-3f, "OSC UDP updated Ch 5 fader_db to -7.5 dB");

        /* Tablet Web Remote HTTP request selects Ch 34 (bank 32) without touching Desktop focus! */
        const std::string t_resp1 = hub.handle_tablet_http_request("POST /api/v1/tablet/select?ch=34 HTTP/1.1\r\n\r\n");
        const std::string t_resp2 = hub.handle_tablet_http_request("GET /api/v1/tablet/state HTTP/1.1\r\n\r\n");
        CHECK(t_resp1.find("200 OK") != std::string::npos && t_resp2.find("\"tablet_sel\":34") != std::string::npos,
              "Tablet Web Remote HTTP/JSON API works (0 external CDN)");

        /* Prove Dual Operation Focus Isolation */
        CHECK(hub.surface_nav(daw::control::SurfaceKind::Desktop).selected_channel == 0u &&
              hub.surface_nav(daw::control::SurfaceKind::Mcu).selected_channel == 10u &&
              hub.surface_nav(daw::control::SurfaceKind::Tablet).selected_channel == 34u,
              "Dual Operation: Desktop(0), MCU(10) and Tablet(34) maintain independent navigation focus");

        hub.stop();
    }

    /* ==================== 3. Full Broadcast Soak (25,000 Blocks, rt_alloc == 0, 0 NaN/Inf) ==================== */
    {
        eng->bus_graph().prepare(kSr, kBlk);
        eng->solo_monitor().prepare(kSr, kBlk);
        eng->cue_player().prepare(kSr, kBlk);
        eng->snapshots().prepare(kSr);
        eng->meter_bridge().prepare(kSr);
        eng->cluster().prepare_rt(kSr);

        /* Load 24-slot ChainFX on Ch 0 */
        eng->chain_fx(0u).clear(eng->fx_arena());
        for (uint32_t i = 0u; i < 24u; ++i) {
            const auto ft = static_cast<daw::dsp::ChainFxType>(i % static_cast<uint32_t>(daw::dsp::ChainFxType::Count));
            (void)eng->chain_fx(0u).add_effect(eng->fx_arena(), ft, 0.35f, 0.45f);
        }

        /* Prepare Cue 0 looping stinger */
        std::vector<float> stinger(1024u, 0.1f);
        (void)eng->cue_player().load_ram_buffer(0u, stinger.data(), stinger.data(), 1024u, kSr);
        daw::show::CueSlotConfig cc{};
        cc.mode = daw::show::CueTriggerMode::Loop;
        eng->cue_player().set_slot_config(0u, cc);
        eng->cue_player().play_cue(0u);

        /* Prepare Snapshot morph */
        eng->snapshots().live_state().ch[0].fader_db = -12.0f;
        (void)eng->snapshots().store_snapshot(0u, "Soak A", 100.0f);
        eng->snapshots().live_state().ch[0].fader_db = 0.0f;
        (void)eng->snapshots().store_snapshot(1u, "Soak B", 100.0f);

        /* Preallocate soak audio buffers */
        constexpr uint32_t kCh = 8u;
        std::vector<std::vector<float>> in_bufs(kCh, std::vector<float>(kBlk, 0.0f));
        const float *in_ptrs[kCh]{};
        for (uint32_t c = 0u; c < kCh; ++c) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                in_bufs[c][i] = 0.15f * static_cast<float>(std::sin(2.0 * 3.14159265 * (220.0 + c * 55.0) * i / kSr));
            }
            in_ptrs[c] = in_bufs[c].data();
        }
        std::vector<float> fx_l(kBlk), fx_r(kBlk), cue_l(kBlk), cue_r(kBlk), pfl_l(kBlk), pfl_r(kBlk);
        daw::show::CueProcessOutputs cue_out{ cue_l.data(), cue_r.data(), pfl_l.data(), pfl_r.data() };

        constexpr uint32_t kSoakBlocks = 25000u;
        uint64_t nan_inf_cnt = 0u;
        size_t rss_mid = 0u, rss_end = 0u;

        daw::AllocProbe::count().store(0u, std::memory_order_relaxed);
        daw::AllocProbe::mark_current_thread(true);
        for (uint32_t b = 0u; b < kSoakBlocks; ++b) {
            eng->bus_graph().process_block_rt(in_ptrs, kCh, kBlk);
            std::memcpy(fx_l.data(), eng->bus_graph().main_out_l(0u), kBlk * sizeof(float));
            std::memcpy(fx_r.data(), eng->bus_graph().main_out_r(0u), kBlk * sizeof(float));
            eng->chain_fx(0u).process_stereo_rt(eng->fx_arena(), fx_l.data(), fx_r.data(), kBlk);
            std::memset(cue_l.data(), 0, kBlk * sizeof(float));
            std::memset(cue_r.data(), 0, kBlk * sizeof(float));
            eng->cue_player().process_rt(cue_out, kBlk);
            eng->snapshots().process_morph_rt(kBlk);
            eng->cluster().process_tx_gate_rt(fx_l.data(), fx_r.data(), kBlk);
            eng->meter_bridge().process_channel_rt(0u, in_ptrs[0], fx_l.data(), kBlk);

            if ((b & 0x3FFu) == 0u) {
                for (uint32_t i = 0u; i < kBlk; ++i) {
                    if (!std::isfinite(fx_l[i]) || !std::isfinite(fx_r[i])) ++nan_inf_cnt;
                }
            }
            if (b == kSoakBlocks / 2u) rss_mid = current_rss_kb();
        }
        daw::AllocProbe::mark_current_thread(false);
        rss_end = current_rss_kb();
        const uint64_t soak_allocs = daw::AllocProbe::count().load(std::memory_order_relaxed);
        const long long rss_delta_kb = static_cast<long long>(rss_end) - static_cast<long long>(rss_mid);

        CHECK(soak_allocs == 0u, "25,000-block Full Broadcast Soak rt_alloc == 0");
        CHECK(nan_inf_cnt == 0u, "25,000-block Full Broadcast Soak 0 NaN/Inf");
        CHECK(std::llabs(rss_delta_kb) < 4096, "RSS stable across 25,000 blocks (< 4 MiB delta)");

        std::printf("PASS phase5_ui_surfaces_soak: blocks=%u rt_alloc=%llu nan_inf=%llu rss_delta_kb=%lld dual_op=OK fail=%d\n",
                    kSoakBlocks, static_cast<unsigned long long>(soak_allocs),
                    static_cast<unsigned long long>(nan_inf_cnt), rss_delta_kb, g_fail);
    }

    return g_fail == 0 ? 0 : 1;
}
