/*
 * ChronoFabricDaemon — Cross-Platform Quiet Background Daemon & Autostart Manifest Helpers
 * 100% Sovereign MIT C++20 Header-Only Implementation (0 third-party libraries, 0 private IPs/paths).
 *
 * Supported autostart mechanisms:
 *   - Windows: HKCU\Software\Microsoft\Windows\CurrentVersion\Run\ChronoFabricAgent
 *   - macOS:   ~/Library/LaunchAgents/com.lanvid.chronofabric.plist
 *   - Linux:   ~/.config/systemd/user/chrono-fabric-agent.service
 *
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#ifndef CHRONO_FABRIC_DAEMON_HPP
#define CHRONO_FABRIC_DAEMON_HPP

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <climits>
#include <mach-o/dyld.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#include <climits>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace chrono::fabric2::daemon {

constexpr const char *kWinRunSubkey    = "Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr const char *kWinRunValueName = "ChronoFabricAgent";
constexpr const char *kMacPlistLabel   = "com.lanvid.chronofabric";
constexpr const char *kMacPlistRelPath = "Library/LaunchAgents/com.lanvid.chronofabric.plist";
constexpr const char *kLinuxUnitRelPath = ".config/systemd/user/chrono-fabric-agent.service";

namespace detail {

inline std::string xml_escape(const std::string &s) {
    std::string out;
    out.reserve(s.size() + 16u);
    for (char c : s) {
        switch (c) {
            case '&':  out += "&amp;";  break;
            case '<':  out += "&lt;";   break;
            case '>':  out += "&gt;";   break;
            case '"':  out += "&quot;"; break;
            case '\'': out += "&apos;"; break;
            default:
                if (static_cast<unsigned char>(c) >= 0x20u) out.push_back(c);
                break;
        }
    }
    return out;
}

inline std::string quote_arg_double(const std::string &s) {
    std::string out;
    out.reserve(s.size() + 4u);
    out.push_back('"');
    for (char c : s) {
        if (c == '"' || c == '\\') out.push_back('\\');
        if (static_cast<unsigned char>(c) >= 0x20u) out.push_back(c);
    }
    out.push_back('"');
    return out;
}

inline std::string quote_win_arg(const std::string &s) {
    std::string out;
    out.reserve(s.size() + 4u);
    out.push_back('"');
    for (char c : s) {
        if (c != '"' && static_cast<unsigned char>(c) >= 0x20u) out.push_back(c);
    }
    out.push_back('"');
    return out;
}

#if defined(_WIN32)
inline std::wstring utf8_to_wide(const std::string &s) {
    if (s.empty()) return {};
    const int need = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (need <= 1) return {};
    std::wstring w(static_cast<size_t>(need - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), need);
    return w;
}

inline std::string wide_to_utf8(const std::wstring &w) {
    if (w.empty()) return {};
    const int need = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (need <= 1) return {};
    std::string s(static_cast<size_t>(need - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, s.data(), need, nullptr, nullptr);
    return s;
}
#else
inline bool ensure_dir_recursive(const std::string &dir) {
    if (dir.empty()) return false;
    std::string cur;
    cur.reserve(dir.size());
    for (size_t i = 0u; i < dir.size(); ++i) {
        cur.push_back(dir[i]);
        if (dir[i] == '/' && cur.size() > 1u) {
            (void)::mkdir(cur.c_str(), 0755);
        }
    }
    (void)::mkdir(cur.c_str(), 0755);
    struct stat st{};
    return (::stat(dir.c_str(), &st) == 0 && S_ISDIR(st.st_mode));
}
#endif

} /* namespace detail */

inline std::string build_webui_url(const std::string &server_ip, uint16_t http_port = 8080u) {
    const std::string host = server_ip.empty() ? "localhost" : server_ip;
    const uint16_t port = (http_port == 0u) ? 8080u : http_port;
    std::ostringstream ss;
    ss << "http://" << host << ":" << port << "/";
    return ss.str();
}

inline std::string build_windows_run_command(const std::string &exe_path,
                                             const std::string &server_spec = "",
                                             const std::string &node_name = "") {
    std::ostringstream ss;
    ss << detail::quote_win_arg(exe_path) << " --daemon";
    if (!server_spec.empty()) {
        ss << " --server " << detail::quote_win_arg(server_spec);
    }
    if (!node_name.empty()) {
        ss << " --name " << detail::quote_win_arg(node_name);
    }
    return ss.str();
}

inline std::string generate_macos_launch_agent_plist(const std::string &exe_path,
                                                     const std::string &server_spec = "",
                                                     const std::string &node_name = "") {
    std::ostringstream ss;
    ss << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
       << "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
          "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
       << "<plist version=\"1.0\">\n"
       << "<dict>\n"
       << "    <key>Label</key>\n"
       << "    <string>" << kMacPlistLabel << "</string>\n"
       << "    <key>ProgramArguments</key>\n"
       << "    <array>\n"
       << "        <string>" << detail::xml_escape(exe_path) << "</string>\n"
       << "        <string>--daemon</string>\n";
    if (!server_spec.empty()) {
        ss << "        <string>--server</string>\n"
           << "        <string>" << detail::xml_escape(server_spec) << "</string>\n";
    }
    if (!node_name.empty()) {
        ss << "        <string>--name</string>\n"
           << "        <string>" << detail::xml_escape(node_name) << "</string>\n";
    }
    ss << "    </array>\n"
       << "    <key>RunAtLoad</key>\n"
       << "    <true/>\n"
       << "    <key>KeepAlive</key>\n"
       << "    <true/>\n"
       << "    <key>ProcessType</key>\n"
       << "    <string>Background</string>\n"
       << "    <key>LimitLoadToSessionType</key>\n"
       << "    <string>Aqua</string>\n"
       << "    <key>StandardOutPath</key>\n"
       << "    <string>/tmp/com.lanvid.chronofabric.out.log</string>\n"
       << "    <key>StandardErrorPath</key>\n"
       << "    <string>/tmp/com.lanvid.chronofabric.err.log</string>\n"
       << "</dict>\n"
       << "</plist>\n";
    return ss.str();
}

inline std::string generate_linux_systemd_service(const std::string &exe_path,
                                                  const std::string &server_spec = "",
                                                  const std::string &node_name = "") {
    std::ostringstream exec_ss;
    exec_ss << detail::quote_arg_double(exe_path) << " --daemon";
    if (!server_spec.empty()) {
        exec_ss << " --server " << detail::quote_arg_double(server_spec);
    }
    if (!node_name.empty()) {
        exec_ss << " --name " << detail::quote_arg_double(node_name);
    }
    std::ostringstream ss;
    ss << "[Unit]\n"
       << "Description=ChronoFabric CFAB2 LAN Audio Device Agent\n"
       << "After=network-online.target sound.target\n"
       << "Wants=network-online.target\n"
       << "\n"
       << "[Service]\n"
       << "Type=simple\n"
       << "ExecStart=" << exec_ss.str() << "\n"
       << "Restart=always\n"
       << "RestartSec=2\n"
       << "NoNewPrivileges=true\n"
       << "\n"
       << "[Install]\n"
       << "WantedBy=default.target\n";
    return ss.str();
}

inline std::string current_executable_path() {
#if defined(_WIN32)
    std::wstring buf(1024u, L'\0');
    const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (len > 0u && len < buf.size()) {
        buf.resize(len);
        return detail::wide_to_utf8(buf);
    }
    return "chrono_fabric_agent.exe";
#elif defined(__APPLE__)
    uint32_t sz = 0u;
    (void)_NSGetExecutablePath(nullptr, &sz);
    if (sz > 0u) {
        std::string raw(sz, '\0');
        if (_NSGetExecutablePath(raw.data(), &sz) == 0) {
            char resolved[PATH_MAX]{};
            if (::realpath(raw.c_str(), resolved) != nullptr) return std::string(resolved);
            return std::string(raw.c_str());
        }
    }
    return "chrono_fabric_agent";
#else
    char buf[PATH_MAX]{};
    const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1u);
    if (n > 0) {
        buf[n] = '\0';
        return std::string(buf);
    }
    return "chrono_fabric_agent";
#endif
}

inline bool is_autostart_installed() {
#if defined(_WIN32)
    HKEY hkey = nullptr;
    const LSTATUS st = RegOpenKeyExW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
        0, KEY_QUERY_VALUE, &hkey);
    if (st != ERROR_SUCCESS || !hkey) return false;
    DWORD type = 0u;
    DWORD cb = 0u;
    const LSTATUS q = RegQueryValueExW(hkey, L"ChronoFabricAgent", nullptr, &type, nullptr, &cb);
    RegCloseKey(hkey);
    return (q == ERROR_SUCCESS && type == REG_SZ && cb > sizeof(wchar_t));
#elif defined(__APPLE__)
    const char *home = std::getenv("HOME");
    if (!home || home[0] == '\0') return false;
    const std::string p = std::string(home) + "/" + kMacPlistRelPath;
    struct stat st{};
    return (::stat(p.c_str(), &st) == 0);
#else
    const char *xdg = std::getenv("XDG_CONFIG_HOME");
    const char *home = std::getenv("HOME");
    std::string p;
    if (xdg && xdg[0] != '\0') p = std::string(xdg) + "/systemd/user/chrono-fabric-agent.service";
    else if (home && home[0] != '\0') p = std::string(home) + "/" + kLinuxUnitRelPath;
    else return false;
    struct stat st{};
    return (::stat(p.c_str(), &st) == 0);
#endif
}

inline bool install_autostart(const std::string &exe_path,
                              const std::string &server_spec = "",
                              const std::string &node_name = "") {
    const std::string exe = exe_path.empty() ? current_executable_path() : exe_path;
#if defined(_WIN32)
    const std::string cmd_utf8 = build_windows_run_command(exe, server_spec, node_name);
    const std::wstring cmd_w = detail::utf8_to_wide(cmd_utf8);
    if (cmd_w.empty()) return false;
    HKEY hkey = nullptr;
    const LSTATUS st = RegCreateKeyExW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
        0, nullptr, REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, nullptr, &hkey, nullptr);
    if (st != ERROR_SUCCESS || !hkey) return false;
    const DWORD bytes = static_cast<DWORD>((cmd_w.size() + 1u) * sizeof(wchar_t));
    const LSTATUS ws = RegSetValueExW(
        hkey, L"ChronoFabricAgent", 0, REG_SZ,
        reinterpret_cast<const BYTE *>(cmd_w.c_str()), bytes);
    RegCloseKey(hkey);
    return (ws == ERROR_SUCCESS);
#elif defined(__APPLE__)
    const char *home = std::getenv("HOME");
    if (!home || home[0] == '\0') return false;
    const std::string dir = std::string(home) + "/Library/LaunchAgents";
    if (!detail::ensure_dir_recursive(dir)) return false;
    const std::string path = dir + "/com.lanvid.chronofabric.plist";
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f << generate_macos_launch_agent_plist(exe, server_spec, node_name);
    return f.good();
#else
    const char *xdg = std::getenv("XDG_CONFIG_HOME");
    const char *home = std::getenv("HOME");
    std::string dir;
    if (xdg && xdg[0] != '\0') dir = std::string(xdg) + "/systemd/user";
    else if (home && home[0] != '\0') dir = std::string(home) + "/.config/systemd/user";
    else return false;
    if (!detail::ensure_dir_recursive(dir)) return false;
    const std::string path = dir + "/chrono-fabric-agent.service";
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f << generate_linux_systemd_service(exe, server_spec, node_name);
    return f.good();
#endif
}

inline bool uninstall_autostart() {
#if defined(_WIN32)
    HKEY hkey = nullptr;
    const LSTATUS st = RegOpenKeyExW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
        0, KEY_SET_VALUE, &hkey);
    if (st == ERROR_FILE_NOT_FOUND) return true;
    if (st != ERROR_SUCCESS || !hkey) return false;
    const LSTATUS ds = RegDeleteValueW(hkey, L"ChronoFabricAgent");
    RegCloseKey(hkey);
    return (ds == ERROR_SUCCESS || ds == ERROR_FILE_NOT_FOUND);
#elif defined(__APPLE__)
    const char *home = std::getenv("HOME");
    if (!home || home[0] == '\0') return false;
    const std::string path = std::string(home) + "/" + kMacPlistRelPath;
    if (std::remove(path.c_str()) == 0) return true;
    struct stat st{};
    return (::stat(path.c_str(), &st) != 0);
#else
    const char *xdg = std::getenv("XDG_CONFIG_HOME");
    const char *home = std::getenv("HOME");
    std::string path;
    if (xdg && xdg[0] != '\0') path = std::string(xdg) + "/systemd/user/chrono-fabric-agent.service";
    else if (home && home[0] != '\0') path = std::string(home) + "/" + kLinuxUnitRelPath;
    else return false;
    if (std::remove(path.c_str()) == 0) return true;
    struct stat st{};
    return (::stat(path.c_str(), &st) != 0);
#endif
}

} /* namespace chrono::fabric2::daemon */
#endif /* CHRONO_FABRIC_DAEMON_HPP */
