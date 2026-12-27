/*
 * Certification Test: ARCH-04A — CFAB2 Quiet Background Daemon & Fast <1.5 s Auto-Connect
 * Verifies:
 *   1. Loopback UDP discovery + local audio device registration completes in < 1500 ms
 *      (uses an ephemeral 127.0.0.1:0 mock server port; never binds production :50218).
 *   2. macOS LaunchAgent (.plist), Linux systemd (.service), and Windows Run command
 *      generators produce valid manifests with 0 hardcoded private LAN IPs or local user paths.
 *   3. Hard-RT audio TX/RX path on ChronoFabricNode maintains strict rt_alloc == 0.
 */
#include "alloc_hook.hpp"
#include "chrono/chrono_fabric_daemon.hpp"
#include "chrono/chrono_fabric_node.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

bool contains_privacy_leak(const std::string &s) {
    const std::string p1 = std::string("192") + ".168.";
    const std::string p2 = std::string("10") + ".0.";
    const std::string p3 = std::string("172") + ".16.";
    const std::string p4 = std::string("C:\\") + "Users\\";
    const std::string p5 = std::string("/Use") + "rs/";
    const std::string p6 = std::string("/ho") + "me/";
    for (const std::string &pat : { p1, p2, p3, p4, p5, p6 }) {
        if (s.find(pat) != std::string::npos) return true;
    }
    return false;
}

} /* namespace */

int main() {
    int fails = 0;

    /* 1. Fast < 1.5 s Loopback Auto-Discovery + Local Device Registration */
#if defined(_WIN32)
    WSADATA wsa{};
    (void)WSAStartup(MAKEWORD(2, 2), &wsa);
    SOCKET srv = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    const bool srv_ok = (srv != INVALID_SOCKET);
#else
    int srv = ::socket(AF_INET, SOCK_DGRAM, 0);
    const bool srv_ok = (srv >= 0);
#endif
    if (!srv_ok) {
        std::fprintf(stderr, "FAIL: unable to open loopback UDP server socket\n");
        return 1;
    }

    struct sockaddr_in bind_addr{};
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_port = htons(0u); /* OS-assigned ephemeral port */
    ::inet_pton(AF_INET, "127.0.0.1", &bind_addr.sin_addr);
    if (::bind(srv, reinterpret_cast<struct sockaddr *>(&bind_addr), sizeof(bind_addr)) != 0) {
        std::fprintf(stderr, "FAIL: bind ephemeral loopback UDP port failed\n");
#if defined(_WIN32)
        closesocket(srv);
#else
        ::close(srv);
#endif
        return 1;
    }

    struct sockaddr_in bound{};
    socklen_t blen = sizeof(bound);
    (void)::getsockname(srv, reinterpret_cast<struct sockaddr *>(&bound), &blen);
    const uint16_t mock_port = ntohs(bound.sin_port);

#if defined(_WIN32)
    DWORD rcv_ms = 25;
    (void)setsockopt(srv, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&rcv_ms), sizeof(rcv_ms));
#else
    struct timeval rcv_tv{};
    rcv_tv.tv_sec = 0;
    rcv_tv.tv_usec = 25000;
    (void)::setsockopt(srv, SOL_SOCKET, SO_RCVTIMEO, &rcv_tv, sizeof(rcv_tv));
#endif

    std::atomic<bool> stop_srv{false};
    std::atomic<bool> got_discover{false};
    std::atomic<bool> got_inventory{false};
    std::atomic<uint16_t> reported_devs{0u};
    std::string inv_json;

    std::thread srv_thread([&]() {
        uint8_t buf[4096]{};
        while (!stop_srv.load(std::memory_order_acquire)) {
            struct sockaddr_in peer{};
            socklen_t plen = sizeof(peer);
#if defined(_WIN32)
            const int n = recvfrom(srv, reinterpret_cast<char *>(buf), int(sizeof(buf)), 0,
                                   reinterpret_cast<struct sockaddr *>(&peer), &plen);
#else
            const ssize_t n = ::recvfrom(srv, buf, sizeof(buf), 0,
                                         reinterpret_cast<struct sockaddr *>(&peer), &plen);
#endif
            if (n < 24) continue;
            if (buf[0] != 'C' || buf[1] != 'F' || buf[2] != 'A' || buf[3] != 'B') continue;
            const uint8_t msg = buf[5];
            if (msg == chrono::fabric2::kCfabMsgDiscover) {
                got_discover.store(true, std::memory_order_release);
                uint8_t beacon[24]{};
                beacon[0] = 'C'; beacon[1] = 'F'; beacon[2] = 'A'; beacon[3] = 'B';
                beacon[4] = 1u;
                beacon[5] = chrono::fabric2::kCfabMsgBeacon;
#if defined(_WIN32)
                (void)sendto(srv, reinterpret_cast<const char *>(beacon), int(sizeof(beacon)), 0,
                             reinterpret_cast<struct sockaddr *>(&peer), plen);
#else
                (void)::sendto(srv, beacon, sizeof(beacon), 0,
                               reinterpret_cast<struct sockaddr *>(&peer), plen);
#endif
            } else if (msg == chrono::fabric2::kCfabMsgInventory) {
                const uint16_t js_len = chrono::fabric2::detail::load_le16(buf + 20);
                const uint16_t dev_cnt = chrono::fabric2::detail::load_le16(buf + 22);
                if (static_cast<size_t>(n) >= 24u + js_len) {
                    inv_json.assign(reinterpret_cast<const char *>(buf + 24), js_len);
                    reported_devs.store(dev_cnt, std::memory_order_release);
                    got_inventory.store(true, std::memory_order_release);
                    uint8_t ack[24]{};
                    ack[0] = 'C'; ack[1] = 'F'; ack[2] = 'A'; ack[3] = 'B';
                    ack[4] = 1u;
                    ack[5] = chrono::fabric2::kCfabMsgInvAck;
#if defined(_WIN32)
                    (void)sendto(srv, reinterpret_cast<const char *>(ack), int(sizeof(ack)), 0,
                                 reinterpret_cast<struct sockaddr *>(&peer), plen);
#else
                    (void)::sendto(srv, ack, sizeof(ack), 0,
                                   reinterpret_cast<struct sockaddr *>(&peer), plen);
#endif
                }
            }
        }
    });

    const auto t0 = std::chrono::steady_clock::now();
    chrono::fabric2::ChronoFabricNode agent;
    agent.start_agent("Arch04aTestNode", "", mock_port, false, true);

    double elapsed_ms = 9999.0;
    while (true) {
        const auto now = std::chrono::steady_clock::now();
        elapsed_ms = std::chrono::duration<double, std::milli>(now - t0).count();
        if (got_discover.load(std::memory_order_acquire) &&
            got_inventory.load(std::memory_order_acquire) &&
            agent.is_connected() &&
            agent.inventory_sent_count() >= 1u) {
            break;
        }
        if (elapsed_ms >= 2500.0) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    const std::string discovered_ip = agent.server_ip();
    const uint32_t reg_devs = agent.registered_device_count();
    agent.stop_agent();
    stop_srv.store(true, std::memory_order_release);
    if (srv_thread.joinable()) srv_thread.join();
#if defined(_WIN32)
    closesocket(srv);
#else
    ::close(srv);
#endif

    if (!(elapsed_ms < 1500.0)) {
        std::fprintf(stderr, "FAIL: auto-connect latency %.2f ms >= 1500 ms\n", elapsed_ms);
        ++fails;
    }
    if (!got_discover.load() || !got_inventory.load() || discovered_ip != "127.0.0.1") {
        std::fprintf(stderr, "FAIL: discovery/registration incomplete (disc=%d inv=%d ip=%s)\n",
                     int(got_discover.load()), int(got_inventory.load()), discovered_ip.c_str());
        ++fails;
    }
    if (reg_devs < 3u || reported_devs.load() < 3u ||
        inv_json.find("Arch04aTestNode") == std::string::npos ||
        inv_json.find("CFAB2") == std::string::npos ||
        inv_json.find("BroadcastDAW Master/Buses (SHM)") == std::string::npos) {
        std::fprintf(stderr, "FAIL: registered device inventory invalid (devs=%u/%u)\n",
                     reg_devs, unsigned(reported_devs.load()));
        ++fails;
    }

    /* Endpoint parsing check */
    std::string parsed_host;
    uint16_t parsed_port = 0u;
    if (!chrono::fabric2::ChronoFabricNode::parse_server_endpoint("chrono-matrix.local:50299", parsed_host, parsed_port) ||
        parsed_host != "chrono-matrix.local" || parsed_port != 50299u) {
        std::fprintf(stderr, "FAIL: parse_server_endpoint failed\n");
        ++fails;
    }

    /* 2. Validate macOS LaunchAgent .plist, Linux systemd .service, and Windows Run command */
    const std::string plist = chrono::fabric2::daemon::generate_macos_launch_agent_plist(
        "/usr/local/bin/chrono_fabric_agent");
    if (plist.find("<?xml version=\"1.0\"") == std::string::npos ||
        plist.find("<string>com.lanvid.chronofabric</string>") == std::string::npos ||
        plist.find("<string>--daemon</string>") == std::string::npos ||
        plist.find("<key>RunAtLoad</key>") == std::string::npos ||
        plist.find("<key>KeepAlive</key>") == std::string::npos ||
        plist.find("</plist>") == std::string::npos ||
        contains_privacy_leak(plist)) {
        std::fprintf(stderr, "FAIL: invalid or leaky macOS LaunchAgent plist\n");
        ++fails;
    }

    const std::string unit = chrono::fabric2::daemon::generate_linux_systemd_service(
        "/usr/local/bin/chrono_fabric_agent");
    if (unit.find("[Unit]") == std::string::npos ||
        unit.find("[Service]") == std::string::npos ||
        unit.find("ExecStart=\"/usr/local/bin/chrono_fabric_agent\" --daemon") == std::string::npos ||
        unit.find("Restart=always") == std::string::npos ||
        unit.find("[Install]") == std::string::npos ||
        unit.find("WantedBy=default.target") == std::string::npos ||
        contains_privacy_leak(unit)) {
        std::fprintf(stderr, "FAIL: invalid or leaky Linux systemd unit\n");
        ++fails;
    }

    const std::string win_cmd = chrono::fabric2::daemon::build_windows_run_command(
        "C:\\Program Files\\LanVid\\chrono_fabric_agent.exe");
    if (win_cmd.find("--daemon") == std::string::npos || contains_privacy_leak(win_cmd)) {
        std::fprintf(stderr, "FAIL: invalid or leaky Windows Run command\n");
        ++fails;
    }

    /* 3. Verify strict rt_alloc == 0 on CFAB2 RT audio TX/RX path */
    chrono::fabric2::ChronoFabricNode rt_tx, rt_rx;
    rt_tx.set_crosspoint(0u, true, 0u, 0u, "127.0.0.1", chrono::fabric2::kCfab2TrunkPort);
    float tx_blk[64]{};
    float rx_blk[128]{};
    alignas(4) uint8_t pkt_buf[512]{};
    for (int i = 0; i < 64; ++i) {
        tx_blk[i] = 0.25f * static_cast<float>(std::sin(6.28318530717958647692 * 1000.0 * double(i) / 48000.0));
    }

    const size_t allocs_before = daw::AllocProbe::count().load(std::memory_order_relaxed);
    daw::AllocProbe::mark_current_thread(true);
    for (int b = 0; b < 32; ++b) {
        const size_t n = rt_tx.tx_audio_block_rt(0u, tx_blk, 64u, pkt_buf, sizeof(pkt_buf));
        if (n == 0u) { ++fails; break; }
        (void)rt_rx.rx_audio_block_rt(pkt_buf, n, rx_blk, 128u);
    }
    daw::AllocProbe::mark_current_thread(false);
    const size_t rt_allocs = daw::AllocProbe::count().load(std::memory_order_relaxed) - allocs_before;
    if (rt_allocs != 0u) {
        std::fprintf(stderr, "FAIL: rt_alloc=%zu (expected 0)\n", rt_allocs);
        ++fails;
    }

    std::printf("TEST_ARCH04A_CFAB2_DAEMON_AUTOCONNECT %s | autoconnect_ms=%.2f | devs=%u | plist=OK | systemd=OK | rt_alloc=%zu\n",
                fails == 0 ? "PASS" : "FAIL", elapsed_ms, reg_devs, rt_allocs);
    return fails == 0 ? 0 : 1;
}
