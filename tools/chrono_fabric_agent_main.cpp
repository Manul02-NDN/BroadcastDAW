/*
 * chrono_fabric_agent — Lightweight Always-On CFAB2 LAN Device Discovery & On-Demand Trunking Agent
 * Usage:
 *   chrono_fabric_agent [--name HOST] [--server IP] [--duration SEC]
 *   chrono_fabric_agent --loopback-test <XEON_IP> [--pkts 50]
 *
 * 100% Sovereign MIT C++20. Zero third-party libraries.
 */
#include "chrono/chrono_fabric_node.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {
std::atomic<bool> g_stop{false};
void on_sig(int) { g_stop.store(true); }
}

int main(int argc, char **argv) {
    std::string name, server_ip, loopback_ip;
    int duration_s = 0;
    int test_pkts = 40;
    for (int i = 1; i < argc; ++i) {
        auto next = [&]() -> const char * { return (i + 1 < argc) ? argv[++i] : ""; };
        if (std::strcmp(argv[i], "--name") == 0) name = next();
        else if (std::strcmp(argv[i], "--server") == 0) server_ip = next();
        else if (std::strcmp(argv[i], "--duration") == 0) duration_s = std::atoi(next());
        else if (std::strcmp(argv[i], "--loopback-test") == 0) loopback_ip = next();
        else if (std::strcmp(argv[i], "--pkts") == 0) test_pkts = std::max(5, std::atoi(next()));
    }

    if (!loopback_ip.empty()) {
        /* Live LAN CFAB2 Trunk Audio Loopback Test (ManulPC -> Xeon :50219 -> ManulPC) */
        chrono::fabric2::ChronoFabricNode node;
        node.set_crosspoint(0u, true, 0u, 0u, loopback_ip, chrono::fabric2::kCfab2TrunkPort);
#if defined(_WIN32)
        WSADATA wsa{};
        (void)WSAStartup(MAKEWORD(2, 2), &wsa);
        SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s == INVALID_SOCKET) return 1;
        DWORD tv = 500;
        (void)setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&tv), sizeof(tv));
#else
        int s = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (s < 0) return 1;
        struct timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 500000;
#if defined(__APPLE__) && defined(SO_NOSIGPIPE)
        int nosig = 1;
        (void)::setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &nosig, sizeof(nosig));
#endif
        (void)::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif
        struct sockaddr_in dst{};
        dst.sin_family = AF_INET;
        dst.sin_port = htons(chrono::fabric2::kCfab2TrunkPort);
        (void)::inet_pton(AF_INET, loopback_ip.c_str(), &dst.sin_addr);

        float tx_blk[64]{}, rx_blk[128]{};
        alignas(4) uint8_t tx_pkt[512]{}, rx_pkt[512]{};
        double rms_acc = 0.0;
        uint64_t rms_cnt = 0u;
        int rx_ok = 0;
        constexpr double kTwoPi = 6.28318530717958647692;
        for (int p = 0; p < test_pkts; ++p) {
            for (int i = 0; i < 64; ++i) {
                tx_blk[i] = 0.5f * static_cast<float>(std::sin(kTwoPi * 1000.0 * double(p * 64 + i) / 48000.0));
            }
            const size_t n = node.tx_audio_block_rt(0u, tx_blk, 64u, tx_pkt, sizeof(tx_pkt));
            if (n > 0u) {
#if defined(_WIN32)
                (void)sendto(s, reinterpret_cast<const char *>(tx_pkt), int(n), 0,
                             reinterpret_cast<struct sockaddr *>(&dst), sizeof(dst));
                const int r = recvfrom(s, reinterpret_cast<char *>(rx_pkt), int(sizeof(rx_pkt)), 0, nullptr, nullptr);
#else
                (void)::sendto(s, tx_pkt, n, 0, reinterpret_cast<struct sockaddr *>(&dst), sizeof(dst));
                const ssize_t r = ::recvfrom(s, rx_pkt, sizeof(rx_pkt), 0, nullptr, nullptr);
#endif
                if (r > 0) {
                    const uint32_t prod = node.rx_audio_block_rt(rx_pkt, static_cast<size_t>(r), rx_blk, 128u);
                    if (prod > 0u) {
                        ++rx_ok;
                        for (uint32_t k = 0u; k < prod; ++k) { rms_acc += double(rx_blk[k]) * double(rx_blk[k]); ++rms_cnt; }
                    }
                }
            }
        }
#if defined(_WIN32)
        closesocket(s);
#else
        ::close(s);
#endif
        const double rms = rms_cnt > 0u ? std::sqrt(rms_acc / double(rms_cnt)) : 0.0;
        const int drops = test_pkts - rx_ok;
        std::printf("CFAB2_LIVE_TRUNK target=%s tx=%d rx=%d drops=%d rms=%.5f auth_rej=%llu\n",
                    loopback_ip.c_str(), test_pkts, rx_ok, drops, rms,
                    static_cast<unsigned long long>(node.auth_rejected()));
        return (drops == 0 && rms > 0.20) ? 0 : 1;
    }

    std::signal(SIGINT, on_sig);
    std::signal(SIGTERM, on_sig);
    chrono::fabric2::ChronoFabricNode agent;
    agent.start_agent(name, server_ip);
    std::printf("CHRONO_FABRIC_AGENT_START node=%s\n", agent.node_id().c_str());
    std::fflush(stdout);
    const auto t0 = std::chrono::steady_clock::now();
    while (!g_stop.load()) {
        if (duration_s > 0 && std::chrono::steady_clock::now() - t0 >= std::chrono::seconds(duration_s)) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    agent.stop_agent();
    return 0;
}
