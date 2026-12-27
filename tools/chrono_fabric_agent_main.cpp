/*
 * chrono_fabric_agent — Lightweight Always-On CFAB2 LAN Device Discovery & On-Demand Trunking Agent
 * Usage:
 *   chrono_fabric_agent [--daemon] [--name HOST] [--server HOST[:PORT]] [--http-port PORT] [--duration SEC]
 *   chrono_fabric_agent --install-autostart [--name HOST] [--server HOST[:PORT]]
 *   chrono_fabric_agent --uninstall-autostart
 *   chrono_fabric_agent --loopback-test <TARGET_IP> [--pkts 50]
 *
 * 100% Sovereign MIT C++20. Zero third-party libraries.
 */
#include "chrono/chrono_fabric_daemon.hpp"
#include "chrono/chrono_fabric_node.hpp"

#include <algorithm>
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

#if defined(_WIN32)
#include <shellapi.h>
#endif

namespace {

std::atomic<bool> g_stop{false};
void on_sig(int) { g_stop.store(true); }

void print_usage() {
    std::printf(
        "chrono_fabric_agent (CFAB2 LAN Audio Device Agent)\n"
        "Usage:\n"
        "  chrono_fabric_agent [--daemon] [--name HOST] [--server HOST[:PORT]] [--http-port PORT] [--duration SEC]\n"
        "  chrono_fabric_agent --install-autostart [--name HOST] [--server HOST[:PORT]]\n"
        "  chrono_fabric_agent --uninstall-autostart\n"
        "  chrono_fabric_agent --loopback-test <TARGET_IP> [--pkts 50]\n");
}

#if defined(_WIN32)
constexpr UINT kWmTrayIcon       = WM_APP + 1u;
constexpr UINT kTrayIconId       = 1u;
constexpr UINT_PTR kStatusTimer  = 101u;
constexpr UINT kCmdStatus        = 1001u;
constexpr UINT kCmdAutostart     = 1002u;
constexpr UINT kCmdOpenWebUi     = 1003u;
constexpr UINT kCmdQuit          = 1004u;

struct WinTrayContext {
    chrono::fabric2::ChronoFabricNode *agent = nullptr;
    NOTIFYICONDATAW nid{};
    bool icon_added = false;
    std::string server_spec;
    std::string node_name;
    int duration_s = 0;
    std::chrono::steady_clock::time_point start_time{};
};

std::wstring build_status_wide(const chrono::fabric2::ChronoFabricNode &agent) {
    const bool conn = agent.is_connected();
    const std::string sip = agent.server_ip();
    const uint32_t devs = agent.registered_device_count();
    char buf[160]{};
    if (conn && !sip.empty()) {
        std::snprintf(buf, sizeof(buf), "Connected to ChronoOS (%s, %u devs)", sip.c_str(), devs);
    } else if (!sip.empty()) {
        std::snprintf(buf, sizeof(buf), "Connecting to ChronoOS (%s)...", sip.c_str());
    } else {
        std::snprintf(buf, sizeof(buf), "Discovering ChronoOS on LAN (%u devs)...", devs);
    }
    return chrono::fabric2::daemon::detail::utf8_to_wide(buf);
}

void update_tray_tooltip(WinTrayContext &ctx) {
    if (!ctx.icon_added || !ctx.agent) return;
    const std::wstring status = L"ChronoFabric Agent - " + build_status_wide(*ctx.agent);
    std::memset(ctx.nid.szTip, 0, sizeof(ctx.nid.szTip));
    const size_t max_chars = (sizeof(ctx.nid.szTip) / sizeof(ctx.nid.szTip[0])) - 1u;
    const size_t n = std::min<size_t>(status.size(), max_chars);
    if (n > 0u) std::memcpy(ctx.nid.szTip, status.data(), n * sizeof(wchar_t));
    ctx.nid.uFlags = NIF_TIP;
    (void)Shell_NotifyIconW(NIM_MODIFY, &ctx.nid);
}

void show_tray_menu(HWND hwnd, WinTrayContext &ctx) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    const std::wstring status_text = L"Status: " + (ctx.agent ? build_status_wide(*ctx.agent) : L"Idle");
    AppendMenuW(menu, MF_STRING | MF_GRAYED, kCmdStatus, status_text.c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0u, nullptr);

    const bool auto_on = chrono::fabric2::daemon::is_autostart_installed();
    AppendMenuW(menu, MF_STRING | (auto_on ? MF_CHECKED : MF_UNCHECKED), kCmdAutostart, L"Autostart with Windows");
    AppendMenuW(menu, MF_STRING, kCmdOpenWebUi, L"Open Matrix WebUI");
    AppendMenuW(menu, MF_SEPARATOR, 0u, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdQuit, L"Quit");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    const UINT cmd = static_cast<UINT>(TrackPopupMenu(
        menu, TPM_RIGHTBUTTON | TPM_NONOTIFY | TPM_RETURNCMD,
        pt.x, pt.y, 0, hwnd, nullptr));
    DestroyMenu(menu);

    if (cmd == kCmdAutostart) {
        if (auto_on) {
            (void)chrono::fabric2::daemon::uninstall_autostart();
        } else {
            (void)chrono::fabric2::daemon::install_autostart(
                chrono::fabric2::daemon::current_executable_path(),
                ctx.server_spec, ctx.node_name);
        }
    } else if (cmd == kCmdOpenWebUi) {
        const std::string sip = ctx.agent ? ctx.agent->server_ip() : std::string();
        const uint16_t hport = ctx.agent ? ctx.agent->http_port() : chrono::fabric2::kCfab2HttpPort;
        const std::string url = chrono::fabric2::daemon::build_webui_url(sip, hport);
        const std::wstring url_w = chrono::fabric2::daemon::detail::utf8_to_wide(url);
        if (!url_w.empty()) {
            (void)ShellExecuteW(nullptr, L"open", url_w.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
    } else if (cmd == kCmdQuit) {
        g_stop.store(true);
        PostQuitMessage(0);
    }
}

LRESULT CALLBACK tray_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto *ctx = reinterpret_cast<WinTrayContext *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        const auto *cs = reinterpret_cast<const CREATESTRUCTW *>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    if (msg == kWmTrayIcon && ctx) {
        if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU || lp == WM_LBUTTONUP) {
            show_tray_menu(hwnd, *ctx);
        }
        return 0;
    }
    if (msg == WM_TIMER && wp == kStatusTimer && ctx) {
        update_tray_tooltip(*ctx);
        if (g_stop.load() ||
            (ctx->duration_s > 0 &&
             std::chrono::steady_clock::now() - ctx->start_time >= std::chrono::seconds(ctx->duration_s))) {
            PostQuitMessage(0);
        }
        return 0;
    }
    if (msg == WM_CLOSE || msg == WM_DESTROY) {
        g_stop.store(true);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int run_windows_tray_daemon(chrono::fabric2::ChronoFabricNode &agent,
                            const std::string &server_spec,
                            const std::string &node_name,
                            int duration_s) {
    HWND con = GetConsoleWindow();
    if (con != nullptr) {
        ShowWindow(con, SW_HIDE);
    }
    (void)FreeConsole();

    HINSTANCE hinst = GetModuleHandleW(nullptr);
    static constexpr wchar_t kClassName[] = L"ChronoFabricAgentTrayWnd";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = tray_wnd_proc;
    wc.hInstance = hinst;
    wc.lpszClassName = kClassName;
    if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return 1;
    }

    WinTrayContext ctx{};
    ctx.agent = &agent;
    ctx.server_spec = server_spec;
    ctx.node_name = node_name;
    ctx.duration_s = duration_s;
    ctx.start_time = std::chrono::steady_clock::now();

    HWND hwnd = CreateWindowExW(
        0, kClassName, L"ChronoFabric Agent", 0,
        0, 0, 0, 0, nullptr, nullptr, hinst, &ctx);
    if (!hwnd) return 1;

    ctx.nid.cbSize = sizeof(ctx.nid);
    ctx.nid.hWnd = hwnd;
    ctx.nid.uID = kTrayIconId;
    ctx.nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    ctx.nid.uCallbackMessage = kWmTrayIcon;
    ctx.nid.hIcon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512)); /* IDI_APPLICATION */
    static constexpr wchar_t kInitTip[] = L"ChronoFabric Agent (CFAB2)";
    std::memcpy(ctx.nid.szTip, kInitTip, sizeof(kInitTip));
    ctx.icon_added = (Shell_NotifyIconW(NIM_ADD, &ctx.nid) == TRUE);

    SetTimer(hwnd, kStatusTimer, 500u, nullptr);

    MSG m{};
    while (GetMessageW(&m, nullptr, 0u, 0u) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }

    KillTimer(hwnd, kStatusTimer);
    if (ctx.icon_added) {
        (void)Shell_NotifyIconW(NIM_DELETE, &ctx.nid);
        ctx.icon_added = false;
    }
    DestroyWindow(hwnd);
    return 0;
}
#endif /* _WIN32 */

} /* namespace */

int main(int argc, char **argv) {
    std::string name, server_spec, loopback_ip;
    int duration_s = 0;
    int test_pkts = 40;
    uint16_t http_port = chrono::fabric2::kCfab2HttpPort;
    bool daemon_mode = false;
    bool do_install_autostart = false;
    bool do_uninstall_autostart = false;

    for (int i = 1; i < argc; ++i) {
        auto next = [&]() -> const char * { return (i + 1 < argc) ? argv[++i] : ""; };
        if (std::strcmp(argv[i], "--name") == 0) name = next();
        else if (std::strcmp(argv[i], "--server") == 0) server_spec = next();
        else if (std::strcmp(argv[i], "--http-port") == 0) {
            const int p = std::atoi(next());
            if (p > 0 && p <= 65535) http_port = static_cast<uint16_t>(p);
        } else if (std::strcmp(argv[i], "--duration") == 0) duration_s = std::atoi(next());
        else if (std::strcmp(argv[i], "--loopback-test") == 0) loopback_ip = next();
        else if (std::strcmp(argv[i], "--pkts") == 0) test_pkts = std::max(5, std::atoi(next()));
        else if (std::strcmp(argv[i], "--daemon") == 0) daemon_mode = true;
        else if (std::strcmp(argv[i], "--install-autostart") == 0) do_install_autostart = true;
        else if (std::strcmp(argv[i], "--uninstall-autostart") == 0) do_uninstall_autostart = true;
        else if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            print_usage();
            return 0;
        }
    }

    if (do_install_autostart) {
        const std::string exe = chrono::fabric2::daemon::current_executable_path();
        const bool ok = chrono::fabric2::daemon::install_autostart(exe, server_spec, name);
        std::printf("CHRONO_FABRIC_AUTOSTART_INSTALL %s exe=%s\n", ok ? "OK" : "FAIL", exe.c_str());
        return ok ? 0 : 1;
    }
    if (do_uninstall_autostart) {
        const bool ok = chrono::fabric2::daemon::uninstall_autostart();
        std::printf("CHRONO_FABRIC_AUTOSTART_UNINSTALL %s\n", ok ? "OK" : "FAIL");
        return ok ? 0 : 1;
    }

    if (!loopback_ip.empty()) {
        /* Live LAN CFAB2 Trunk Audio Loopback Test (Host -> Target :50219 -> Host) */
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
    agent.set_http_port(http_port);
    agent.start_agent(name, server_spec);

#if defined(_WIN32)
    if (daemon_mode) {
        const int rc = run_windows_tray_daemon(agent, server_spec, name, duration_s);
        agent.stop_agent();
        return rc;
    }
#endif

    if (!daemon_mode) {
        std::printf("CHRONO_FABRIC_AGENT_START node=%s\n", agent.node_id().c_str());
        std::fflush(stdout);
    }
    const auto t0 = std::chrono::steady_clock::now();
    while (!g_stop.load()) {
        if (duration_s > 0 && std::chrono::steady_clock::now() - t0 >= std::chrono::seconds(duration_s)) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    agent.stop_agent();
    return 0;
}
