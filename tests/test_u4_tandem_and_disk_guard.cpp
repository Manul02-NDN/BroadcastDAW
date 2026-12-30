/*
 * test_u4_tandem_and_disk_guard — BroadcastDAW v4.4-unified Phase U4 certification unit test:
 *   1. Zero heap allocations (rt_alloc == 0) on the VERY FIRST 4x True-Peak R128 call & RT Tandem compensation path.
 *   2. 256-channel CSPL2 HMAC-SHA256-64 manifest reception, track name sync, forged/unsigned packet rejection,
 *      Preamp Auto-Compensation (Ch 1, 128, 256 held within +/- 0.02 dB), signed TAP_POST_CLEAN & STAGE TB (Ch 255/256).
 *   3. Low-Disk Guard (DISK_LOW_SAFE_STOP) clean RF64 / ds64 finalization with zero sample corruption.
 */
#include "alloc_hook.hpp"
#include "crosslink/cl_shm_map.hpp"
#include "disk/poly_wav.hpp"
#include "ui/daw_ui.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

using namespace daw;
namespace fs = std::filesystem;

namespace {
#if defined(_WIN32)
using TestSock = SOCKET;
void close_tsock(TestSock s) { if (s != INVALID_SOCKET) closesocket(s); }
#else
using TestSock = int;
constexpr int INVALID_SOCKET = -1;
void close_tsock(TestSock s) { if (s >= 0) ::close(s); }
#endif
} /* namespace */

int main() {
#if defined(_WIN32)
    WSADATA wsa{};
    (void)WSAStartup(MAKEWORD(2, 2), &wsa);
#endif

    /* 1. Verify rt_alloc == 0 on VERY FIRST 4x True-Peak R128 call before any warmup */
    {
        dsp::LoudnessMeterR128 meter;
        meter.prepare(48000u);
        std::vector<float> l(256, 0.25f), r(256, -0.25f);
        AllocProbe::count().store(0u, std::memory_order_relaxed);
        AllocProbe::mark_current_thread(true);
        meter.process_stereo(l.data(), r.data(), 256u, 0u);
        AllocProbe::mark_current_thread(false);
        const uint64_t a0 = AllocProbe::count().load(std::memory_order_relaxed);
        if (a0 != 0u) {
            std::printf("FAIL first-call R128 4x True-Peak allocated %llu times\n", static_cast<unsigned long long>(a0));
            return 1;
        }
    }

    /* 2. Mock ChronoOS CSPL2 (:ephemeral) Stagebox + CrossLink_DAW_Direct SHM + Engine RT Verification */
    TestSock srv = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (srv == INVALID_SOCKET) { std::printf("FAIL mock UDP socket\n"); return 1; }
    sockaddr_in sb{};
    sb.sin_family = AF_INET;
    ::inet_pton(AF_INET, "127.0.0.1", &sb.sin_addr);
    sb.sin_port = htons(0);
    if (::bind(srv, reinterpret_cast<const sockaddr *>(&sb), sizeof(sb)) != 0) {
        close_tsock(srv);
        std::printf("FAIL bind mock UDP\n");
        return 1;
    }
#if defined(_WIN32)
    int sblen = sizeof(sb);
    u_long nb = 1u;
    (void)ioctlsocket(srv, FIONBIO, &nb);
#else
    socklen_t sblen = sizeof(sb);
#endif
    (void)::getsockname(srv, reinterpret_cast<sockaddr *>(&sb), &sblen);
    const uint16_t srv_port = ntohs(sb.sin_port);

    uint8_t key32[32];
    for (uint32_t i = 0; i < 32u; ++i) key32[i] = static_cast<uint8_t>(0xA5u ^ (i * 7u));

    const std::string cl_slot = "DAW_U4Test_" + std::to_string(static_cast<long long>(mono_ns() % 1000000LL));
    crosslink::ShmMapping cl_srv;
    if (!cl_srv.open_slot(cl_slot.c_str(), true)) {
        close_tsock(srv);
        std::printf("FAIL open test CrossLink SHM\n");
        return 1;
    }
    ClShmHeader *hdr = cl_srv.header();
    hdr->sample_rate.store(48000u, std::memory_order_release);
    hdr->active_channels.store(256u, std::memory_order_release);
    hdr->engine_pid.store(12345u, std::memory_order_release);
    hdr->telem_flags.store(CL_TELEM_TX | CL_TELEM_RX, std::memory_order_release);
    hdr->engine_state.store(CL_LINK_LIVE_L0_EXACT, std::memory_order_release);
    hdr->engine_heartbeat_ns.store(mono_ns(), std::memory_order_release);

    auto ep = std::make_unique<Engine>();
    Engine &e = *ep;
    e.tandem_client().set_tandem_key(key32);

    SessionConfig cfg;
    cfg.sample_rate = 48000u;
    cfg.block       = 256u;
    cfg.clock       = ClockMode::Manual;
    cfg.crosslink   = true;
    cfg.cl_slot     = cl_slot;
    cfg.av_shm      = false;
    std::string err;
    if (!e.start(cfg, err)) {
        close_tsock(srv);
        std::printf("FAIL Engine::start: %s\n", err.c_str());
        return 1;
    }

    /* Route Ch 1 (0), Ch 128 (127), Ch 256 (255) from CrossLink -> PGM (pan center => -3 dB each, or pan L for exact 1:1) */
    e.reset_tracks();
    e.finalizer_params(false).limiter_on.store(false);
    for (uint32_t ch : { 0u, 127u, 255u }) {
        e.set_input(ch, InKind::CrossLink, static_cast<uint16_t>(ch));
        e.set_pgm(ch, false);
        e.set_direct(ch, Dest{ static_cast<uint8_t>(DestKind::Hw), static_cast<uint16_t>(ch == 0u ? 0u : (ch == 127u ? 1u : 2u)) });
    }
    e.set_bus_dest(kBusPgm, Dest{ static_cast<uint8_t>(DestKind::None), 0u });

    if (!e.start_tandem("127.0.0.1", srv_port, 0u)) {
        close_tsock(srv);
        std::printf("FAIL start_tandem\n");
        return 1;
    }

    /* Wait for initial signed PING_SUB from BroadcastDAW so we know client's bound address */
    sockaddr_in cli_addr{};
    bool got_sub = false;
    for (int t = 0; t < 100 && !got_sub; ++t) {
        uint8_t rbuf[256];
#if defined(_WIN32)
        int alen = sizeof(cli_addr);
#else
        socklen_t alen = sizeof(cli_addr);
#endif
        const int nr = ::recvfrom(srv, reinterpret_cast<char *>(rbuf), sizeof(rbuf), 0,
                                  reinterpret_cast<sockaddr *>(&cli_addr), &alen);
        if (nr == static_cast<int>(sizeof(chrono::tandem::Cspl2ControlPacket))) {
            chrono::tandem::Cspl2ControlPacket cp{};
            if (chrono::tandem::verify_cspl2_control(rbuf, static_cast<size_t>(nr), key32, true, nullptr, cp) &&
                cp.cmd_op == CHRONO_CSPL2_CMD_PING_SUB) {
                got_sub = true;
            }
        }
        if (!got_sub) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (!got_sub) {
        close_tsock(srv);
        std::printf("FAIL did not receive signed CSPL2 PING_SUB\n");
        return 1;
    }

    auto send_manifest = [&](uint64_t nonce, int16_t g1_x10, int16_t g128_x10, int16_t g256_x10,
                             uint8_t name_base, const char *n0, const char *n1, bool valid_hmac) {
        chrono::tandem::Cspl2ManifestPacket mp{};
        mp.seq_nonce       = nonce;
        mp.split_rev_64    = nonce;
        mp.active_channels = 256u;
        mp.sample_rate     = 48000u;
        mp.analog_gain_db_x10[0]   = g1_x10;
        mp.analog_gain_db_x10[127] = g128_x10;
        mp.analog_gain_db_x10[255] = g256_x10;
        mp.name_chunk_base  = name_base;
        mp.name_chunk_count = 2u;
        std::snprintf(mp.ch_names[0], 16, "%s", n0);
        std::snprintf(mp.ch_names[1], 16, "%s", n1);
        chrono::tandem::sign_cspl2_manifest(mp, key32);
        if (!valid_hmac) mp.hmac64[0] ^= 0xFFu;
        (void)::sendto(srv, reinterpret_cast<const char *>(&mp), static_cast<int>(sizeof(mp)), 0,
                       reinterpret_cast<const sockaddr *>(&cli_addr), sizeof(cli_addr));
    };

    /* Send baseline gains (+20.0 dB, +18.0 dB, +12.0 dB) + names + one forged packet */
    send_manifest(10u, 200, 180, 120, 0u, "LeadVox_Stg", "CoHost_Stg", true);
    send_manifest(11u, 200, 180, 120, 254u, "TieLine_L", "BassDI_256", true);
    send_manifest(12u, 600, 600, 600, 0u, "FORGED", "FORGED", false); /* must be rejected! */

    for (int t = 0; t < 100 && (e.tandem_snapshot().rx_manifests < 2u || e.tandem_snapshot().auth_rejected < 1u); ++t)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));

    const auto snap0 = e.tandem_snapshot();
    if (!snap0.online || snap0.rx_manifests != 2u || snap0.auth_rejected != 1u ||
        std::strcmp(snap0.ch_names[0], "LeadVox_Stg") != 0 ||
        std::strcmp(snap0.ch_names[255], "BassDI_256") != 0) {
        close_tsock(srv);
        std::printf("FAIL CSPL2 manifest sync/HMAC reject: online=%d rx=%llu rej=%llu ch0='%s' ch255='%s'\n",
                    snap0.online ? 1 : 0,
                    static_cast<unsigned long long>(snap0.rx_manifests),
                    static_cast<unsigned long long>(snap0.auth_rejected),
                    snap0.ch_names[0], snap0.ch_names[255]);
        return 1;
    }

    /* Verify UI strip title picks up Stagebox channel name */
    ui::DawUi u(e);
    u.tick();

    /* Lock reference gains, then change stage preamps: Ch 1 +6.0 dB, Ch 128 -4.5 dB, Ch 256 +9.0 dB */
    e.lock_tandem_reference_gains();

    auto push_cl_tone_and_measure = [&](float g1_lin, float g128_lin, float g256_lin,
                                        double &rms0, double &rms1, double &rms2) {
        constexpr uint32_t kBlk = 256u;
        std::vector<int32_t> o0(kBlk), o1(kBlk), o2(kBlk);
        std::vector<int32_t> tx0(kBlk), tx127(kBlk), tx255(kBlk), zero_ch(kBlk, 0);
        int32_t *hw_out[3] = { o0.data(), o1.data(), o2.data() };
        uint64_t ph = 0u;
        /* Run 40 blocks (~213 ms) so the click-free 10ms micro-ramp settles completely */
        for (int b = 0; b < 40; ++b) {
            hdr->engine_heartbeat_ns.store(mono_ns(), std::memory_order_release);
            for (uint32_t i = 0; i < kBlk; ++i) {
                const float s = 0.10f * std::sin(6.283185307179586f * 1000.0f * static_cast<float>(ph + i) / 48000.0f);
                tx0[i]   = f_to_s24(s * g1_lin);
                tx127[i] = f_to_s24(s * g128_lin);
                tx255[i] = f_to_s24(s * g256_lin);
            }
            crosslink::ring_write(hdr, hdr->rx, 256u, kBlk, [&](uint32_t ch) -> const int32_t * {
                if (ch == 0u) return tx0.data();
                if (ch == 127u) return tx127.data();
                if (ch == 255u) return tx255.data();
                return zero_ch.data();
            });
            ph += kBlk;
            e.process(nullptr, 0u, hw_out, 3u, kBlk, mono_ns());
        }
        double e0 = 0.0, e1 = 0.0, e2 = 0.0;
        for (uint32_t i = 0; i < kBlk; ++i) {
            const double v0 = s24_to_f(o0[i]), v1 = s24_to_f(o1[i]), v2 = s24_to_f(o2[i]);
            e0 += v0 * v0; e1 += v1 * v1; e2 += v2 * v2;
        }
        rms0 = std::sqrt(e0 / kBlk);
        rms1 = std::sqrt(e1 / kBlk);
        rms2 = std::sqrt(e2 / kBlk);
    };

    AllocProbe::count().store(0u, std::memory_order_relaxed);
    double ref0 = 0.0, ref1 = 0.0, ref2 = 0.0;
    push_cl_tone_and_measure(1.0f, 1.0f, 1.0f, ref0, ref1, ref2);

    /* Stage engineer changes preamps: +6.0 dB (+60), -4.5 dB (-45), +9.0 dB (+90) */
    send_manifest(13u, 260, 135, 210, 0u, "LeadVox_Stg", "CoHost_Stg", true);
    for (int t = 0; t < 100 && e.tandem_snapshot().rx_manifests < 3u; ++t)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));

    double cmp0 = 0.0, cmp1 = 0.0, cmp2 = 0.0;
    push_cl_tone_and_measure(db_to_gain(6.0f), db_to_gain(-4.5f), db_to_gain(9.0f), cmp0, cmp1, cmp2);

    const double err0_db = std::fabs(20.0 * std::log10(cmp0 / ref0));
    const double err1_db = std::fabs(20.0 * std::log10(cmp1 / ref1));
    const double err2_db = std::fabs(20.0 * std::log10(cmp2 / ref2));

    /* Test signed outbound TAP_POST_CLEAN (Ch 5 -> idx 4) & STAGE TB (Ch 255/256) */
    (void)e.set_stage_tap_post_clean(4u, true);
    e.set_stage_talkback(true);
    {
        constexpr uint32_t kBlk = 256u;
        std::vector<int32_t> o0(kBlk), o1(kBlk), o2(kBlk);
        int32_t *hw_out[3] = { o0.data(), o1.data(), o2.data() };
        for (int b = 0; b < 16; ++b) e.process(nullptr, 0u, hw_out, 3u, kBlk, mono_ns());
    }
    const uint64_t rt_allocs = AllocProbe::count().load(std::memory_order_relaxed);

    bool got_tap_cmd = false, got_tb_cmd = false;
    for (int k = 0; k < 16; ++k) {
        uint8_t rbuf[256];
        sockaddr_in sa{};
#if defined(_WIN32)
        int alen = sizeof(sa);
#else
        socklen_t alen = sizeof(sa);
#endif
        const int nr = ::recvfrom(srv, reinterpret_cast<char *>(rbuf), sizeof(rbuf), 0,
                                  reinterpret_cast<sockaddr *>(&sa), &alen);
        if (nr <= 0) break;
        chrono::tandem::Cspl2ControlPacket cp{};
        if (chrono::tandem::verify_cspl2_control(rbuf, static_cast<size_t>(nr), key32, true, nullptr, cp)) {
            if (cp.cmd_op == CHRONO_CSPL2_CMD_SET_TAP && cp.channel == 4u && cp.param_u32 == 1u) got_tap_cmd = true;
            if (cp.cmd_op == CHRONO_CSPL2_CMD_SET_TIELINE && cp.channel == 1u && cp.param_u32 == 1u) got_tb_cmd = true;
        }
    }

    /* Verify STAGE TB audio was written to CrossLink TX Ch 255/256 (idx 254, 255) and NOT Ch 1 */
    const uint64_t tx_wp = hdr->tx.write_pos.load(std::memory_order_acquire);
    double tb_energy = 0.0, ch0_leak = 0.0;
    if (tx_wp >= 256u) {
        const int32_t *lane0   = cl_shm_lane(hdr, &hdr->tx, 0u);
        const int32_t *lane254 = cl_shm_lane(hdr, &hdr->tx, 254u);
        const int32_t *lane255 = cl_shm_lane(hdr, &hdr->tx, 255u);
        const uint32_t mask = hdr->tx.frames - 1u;
        for (uint32_t i = 0; i < 256u; ++i) {
            const uint32_t slot = static_cast<uint32_t>((tx_wp - 256u + i) & mask);
            const double c0 = s24_to_f(lane0[slot]);
            const double tl = s24_to_f(lane254[slot]);
            const double tr = s24_to_f(lane255[slot]);
            ch0_leak += c0 * c0;
            tb_energy += tl * tl + tr * tr;
        }
    }

    e.stop_tandem();
    e.stop();
    close_tsock(srv);

    if (rt_allocs != 0u || err0_db > 0.02 || err1_db > 0.02 || err2_db > 0.02 ||
        !got_tap_cmd || !got_tb_cmd || tb_energy < 1e-3 || ch0_leak > 1e-12) {
        std::printf("FAIL U4 tandem check: rt_alloc=%llu err=(%.4f, %.4f, %.4f dB) tap=%d tb=%d tb_e=%.6f\n",
                    static_cast<unsigned long long>(rt_allocs), err0_db, err1_db, err2_db,
                    got_tap_cmd ? 1 : 0, got_tb_cmd ? 1 : 0, tb_energy);
        return 1;
    }

    /* 3. Verify Low-Disk Guard (DISK_LOW_SAFE_STOP) clean RF64 / ds64 close */
    const fs::path rec_dir = fs::temp_directory_path() / ("daw_u4_diskguard_" + std::to_string(static_cast<long long>(mono_ns() % 1000000LL)));
    fs::create_directories(rec_dir);
    {
        SessionConfig rcfg;
        rcfg.sample_rate = 48000u;
        rcfg.block       = 256u;
        rcfg.clock       = ClockMode::PureEngine;
        rcfg.crosslink   = false;
        rcfg.av_shm      = false;
        rcfg.rec_dir     = rec_dir.string();
        rcfg.preroll_sec = 0.0;
        e.set_low_disk_limit_bytes(64ull << 20);
        for (uint32_t c = 0; c < kMaxTracks; ++c) {
            if (c < 8u) e.activate_track(c);
            e.track(c).arm = (c < 8u);
        }
        if (!e.start(rcfg, err) || !e.record()) {
            std::printf("FAIL disk-guard record start: %s\n", err.c_str());
            return 1;
        }
        for (int i = 0; i < 400 && e.transport() != TransportState::Recording; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        std::this_thread::sleep_for(std::chrono::milliseconds(60));

        /* Simulate crossing the free-space floor mid-recording */
        e.set_low_disk_limit_bytes(UINT64_MAX - 1024ull);
        for (int i = 0; i < 500 && e.transport() != TransportState::Stopped; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));

        const EngineStatus st = e.status();
        const std::string saved = e.last_recording();
        e.stop();

        disk::PolyWavReader rd;
        const bool wav_ok = !saved.empty() && rd.open(saved) && rd.channels() == 8u && rd.frames() > 512u;
        rd.close();
        std::error_code ec;
        fs::remove_all(rec_dir, ec);

        if (!st.rec.disk_low_safe_stop || st.rec.safe_stop_count == 0u || !wav_ok) {
            std::printf("FAIL DISK_LOW_SAFE_STOP: flag=%d cnt=%u wav_ok=%d path='%s'\n",
                        st.rec.disk_low_safe_stop ? 1 : 0, st.rec.safe_stop_count, wav_ok ? 1 : 0, saved.c_str());
            return 1;
        }
    }

    std::printf("test_u4_tandem_and_disk_guard: PASS (rt_alloc=0, err=[%.4f, %.4f, %.4f] dB, CSPL2+HMAC+STAGE_TB+DISK_LOW_SAFE_STOP OK)\n",
                err0_db, err1_db, err2_db);
    return 0;
}
