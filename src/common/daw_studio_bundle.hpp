#pragma once
/*
 * BroadcastDAW Sovereign 1-Click Studio Diagnostics Bundle Collector (`studio_bundle.lvdiag`)
 * Pure C++20 Winsock/POSIX TCP/HTTP socket implementation (ZERO video/GPU library linkage).
 * Queries local Flight Recorder + discovered ChronoOS :8080 `/api/v1/system/diagnostics/export`
 * + optional `:5029` LVSP 0x5F peers into a single privacy-sanitized `LVDIAG_STUDIO_BUNDLE_V1` JSON archive.
 */

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
#else
#  include <arpa/inet.h>
#  include <fcntl.h>
#  include <netinet/in.h>
#  include <sys/select.h>
#  include <sys/socket.h>
#  include <unistd.h>
#endif

#include "lanvid/lv_diag_flight_recorder.h"

namespace daw::diag {

struct StudioPeer {
    std::string role;
    std::string label;
    std::string host;
    uint16_t    port = 0u;
    bool        is_http = false;
};

struct StudioBundleOutcome {
    bool        ok = false;
    std::string output_path;
    size_t      nodes_collected = 0u;
};

namespace detail {

#if defined(_WIN32)
using SockT = SOCKET;
inline constexpr SockT kBadSock = INVALID_SOCKET;
inline void close_sock(SockT s) noexcept { ::closesocket(s); }
#else
using SockT = int;
inline constexpr SockT kBadSock = -1;
inline void close_sock(SockT s) noexcept { (void)::close(s); }
#endif

inline std::string sanitize_text(const std::string& raw) {
    if (raw.empty()) return {};
    std::vector<char> buf(raw.size() * 2u + 64u, '\0');
    lv_diag_sanitize_text(raw.c_str(), buf.data(), buf.size());
    return std::string(buf.data());
}

inline std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8u);
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (c < 0x20u) {
                    char hex[8];
                    std::snprintf(hex, sizeof(hex), "\\u%04x", unsigned(c));
                    out += hex;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

inline SockT connect_tcp_short(const std::string& host, uint16_t port, int timeout_ms) noexcept {
    if (host.empty() || port == 0u) return kBadSock;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (::inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1) return kBadSock;

#if defined(_WIN32)
    SockT s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == kBadSock) return kBadSock;
    u_long nb = 1;
    (void)::ioctlsocket(s, FIONBIO, &nb);
    (void)::connect(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
    fd_set wfds;
    FD_ZERO(&wfds);
    FD_SET(s, &wfds);
    timeval tv{};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    if (::select(0, nullptr, &wfds, nullptr, &tv) <= 0) {
        close_sock(s);
        return kBadSock;
    }
    int so_err = 0;
    int so_len = sizeof(so_err);
    if (::getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&so_err), &so_len) != 0 || so_err != 0) {
        close_sock(s);
        return kBadSock;
    }
    nb = 0;
    (void)::ioctlsocket(s, FIONBIO, &nb);
    const DWORD to = static_cast<DWORD>(timeout_ms);
    (void)::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&to), sizeof(to));
    (void)::setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&to), sizeof(to));
    return s;
#else
    SockT s = ::socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return kBadSock;
    const int fl = ::fcntl(s, F_GETFL, 0);
    (void)::fcntl(s, F_SETFL, fl | O_NONBLOCK);
    (void)::connect(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
    fd_set wfds;
    FD_ZERO(&wfds);
    FD_SET(s, &wfds);
    timeval tv{};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    if (::select(s + 1, nullptr, &wfds, nullptr, &tv) <= 0) {
        close_sock(s);
        return kBadSock;
    }
    int so_err = 0;
    socklen_t so_len = sizeof(so_err);
    if (::getsockopt(s, SOL_SOCKET, SO_ERROR, &so_err, &so_len) != 0 || so_err != 0) {
        close_sock(s);
        return kBadSock;
    }
    (void)::fcntl(s, F_SETFL, fl);
    timeval rtv{};
    rtv.tv_sec = timeout_ms / 1000;
    rtv.tv_usec = (timeout_ms % 1000) * 1000;
    (void)::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &rtv, sizeof(rtv));
    (void)::setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &rtv, sizeof(rtv));
    return s;
#endif
}

inline bool http_get_export(const std::string& host, uint16_t port, int timeout_ms, std::string& out_body) {
    out_body.clear();
    SockT s = connect_tcp_short(host, port, timeout_ms);
    if (s == kBadSock) return false;
    std::string req = "GET /api/v1/system/diagnostics/export HTTP/1.1\r\nHost: ";
    req += host;
    req += "\r\nConnection: close\r\n\r\n";
    const int sent = static_cast<int>(::send(s, req.data(), static_cast<int>(req.size()), 0));
    std::string resp;
    if (sent > 0) {
        char buf[4096];
        while (resp.size() < 2u * 1024u * 1024u) {
            const int n = static_cast<int>(::recv(s, buf, sizeof(buf), 0));
            if (n <= 0) break;
            resp.append(buf, static_cast<size_t>(n));
        }
    }
    close_sock(s);
    const size_t sep = resp.find("\r\n\r\n");
    if (sep == std::string::npos) return false;
    const size_t eol = resp.find("\r\n");
    if (eol == std::string::npos || resp.substr(0, eol).find("200") == std::string::npos) return false;
    out_body = resp.substr(sep + 4u);
    return !out_body.empty();
}

inline bool lvsp_0x5f_pull(const std::string& host, uint16_t port, int timeout_ms, std::string& out_json) {
    out_json.clear();
    SockT s = connect_tcp_short(host, port, timeout_ms);
    if (s == kBadSock) return false;
    // LVSP TCP frame: magic "LVSP" (LE 0x5053564C), op=0x5F, ver=1, payload_len=0
    const uint8_t req[8] = { 0x4Cu, 0x56u, 0x53u, 0x50u, 0x5Fu, 0x01u, 0x00u, 0x00u };
    if (::send(s, reinterpret_cast<const char*>(req), 8, 0) != 8) {
        close_sock(s);
        return false;
    }
    uint8_t hdr[8]{};
    size_t got = 0u;
    while (got < 8u) {
        const int n = static_cast<int>(::recv(s, reinterpret_cast<char*>(hdr + got), int(8u - got), 0));
        if (n <= 0) { close_sock(s); return false; }
        got += static_cast<size_t>(n);
    }
    const uint32_t magic = uint32_t(hdr[0]) | (uint32_t(hdr[1]) << 8u) |
                           (uint32_t(hdr[2]) << 16u) | (uint32_t(hdr[3]) << 24u);
    const uint16_t plen = uint16_t(hdr[6]) | (uint16_t(hdr[7]) << 8u);
    if (magic != 0x5053564Cu || hdr[4] != 0x5Fu || hdr[5] != 0x01u || plen == 0u) {
        close_sock(s);
        return false;
    }
    std::string body(plen, '\0');
    size_t body_got = 0u;
    while (body_got < plen) {
        const int n = static_cast<int>(::recv(s, body.data() + body_got, int(plen - body_got), 0));
        if (n <= 0) break;
        body_got += static_cast<size_t>(n);
    }
    close_sock(s);
    if (body_got != plen) return false;
    out_json = std::move(body);
    return true;
}

inline std::string strip_port(const std::string& host_or_hp) {
    const size_t colon = host_or_hp.find(':');
    return (colon == std::string::npos) ? host_or_hp : host_or_hp.substr(0, colon);
}

}  // namespace detail

inline StudioBundleOutcome collect_studio_bundle(const std::string& output_path,
                                                 const std::vector<StudioPeer>& peers,
                                                 int peer_timeout_ms = 250) {
    StudioBundleOutcome res{};
    res.output_path = output_path;

    struct NodeSnap {
        std::string role;
        std::string label;
        std::string transport;
        std::string payload;
    };
    std::vector<NodeSnap> nodes;

    // 1. Local BroadcastDAW Flight Recorder snapshot
    {
        std::error_code ec;
        const std::filesystem::path tmp =
            std::filesystem::path(output_path).parent_path() / "_daw_lvdiag_tmp.lvdiag";
        if (lv_diag_export_report(tmp.string().c_str(), "{\"app\":\"BroadcastDAW\"}") != 0) {
            std::ifstream ifs(tmp, std::ios::binary);
            std::ostringstream ss;
            if (ifs) ss << ifs.rdbuf();
            (void)std::filesystem::remove(tmp, ec);
            if (!ss.str().empty()) {
                nodes.push_back({ "broadcast_daw", "BroadcastDAW", "local", ss.str() });
            }
        }
    }

    // 2. Query discovered CFAB / ChronoOS :8080 & optional :5029 peers (zero blocking on empty peers)
    for (const auto& p : peers) {
        const std::string ip = detail::strip_port(p.host);
        if (ip.empty() || p.port == 0u) continue;
        std::string body;
        if (p.is_http) {
            if (detail::http_get_export(ip, p.port, peer_timeout_ms, body)) {
                nodes.push_back({ p.role, p.label, "http_8080", std::move(body) });
            }
        } else {
            if (detail::lvsp_0x5f_pull(ip, p.port, peer_timeout_ms, body)) {
                nodes.push_back({ p.role, p.label, "lvsp_0x5f", std::move(body) });
            }
        }
    }

    // 3. Assemble privacy-sanitized LVDIAG_STUDIO_BUNDLE_V1 JSON archive
    std::ostringstream oss;
    oss << "{\n";
    oss << "  \"format\": \"LVDIAG_STUDIO_BUNDLE_V1\",\n";
    oss << "  \"collector\": \"BroadcastDAW\",\n";
    oss << "  \"node_count\": " << nodes.size() << ",\n";
    oss << "  \"nodes\": [\n";
    for (size_t i = 0; i < nodes.size(); ++i) {
        const auto& n = nodes[i];
        const std::string clean = detail::sanitize_text(n.payload);
        const bool is_obj = (!clean.empty() && clean.front() == '{');
        oss << "    {\n";
        oss << "      \"role\": \"" << detail::json_escape(detail::sanitize_text(n.role)) << "\",\n";
        oss << "      \"label\": \"" << detail::json_escape(detail::sanitize_text(n.label)) << "\",\n";
        oss << "      \"transport\": \"" << detail::json_escape(n.transport) << "\",\n";
        if (is_obj) {
            oss << "      \"snapshot\": " << clean << "\n";
        } else {
            oss << "      \"snapshot_text\": \"" << detail::json_escape(clean) << "\"\n";
        }
        oss << "    }" << ((i + 1u < nodes.size()) ? "," : "") << "\n";
    }
    oss << "  ]\n";
    oss << "}\n";

    const std::string final_clean = detail::sanitize_text(oss.str());
    std::ofstream ofs(output_path, std::ios::binary | std::ios::trunc);
    if (!ofs) return res;
    ofs.write(final_clean.data(), static_cast<std::streamsize>(final_clean.size()));
    ofs.close();

    res.ok = true;
    res.nodes_collected = nodes.size();
    return res;
}

}  // namespace daw::diag
