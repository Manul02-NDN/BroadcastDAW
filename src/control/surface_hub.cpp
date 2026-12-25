/*
 * BroadcastDAW v5.0.0 — External Control Surface Hub Implementation (MCU + OSC + Tablet Web Remote)
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 */
#include "control/surface_hub.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sstream>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace daw::control {

namespace {

#if defined(_WIN32)
struct WsaGuard {
    WsaGuard() { WSADATA d{}; (void)WSAStartup(MAKEWORD(2, 2), &d); }
};
void init_wsa() { static WsaGuard g; (void)g; }
#endif

void close_fd(intptr_t &s) noexcept {
    if (s < 0) return;
#if defined(_WIN32)
    closesocket(static_cast<SOCKET>(s));
#else
    ::close(static_cast<int>(s));
#endif
    s = -1;
}

void set_nonblock(intptr_t s) noexcept {
#if defined(_WIN32)
    u_long nb = 1u;
    (void)ioctlsocket(static_cast<SOCKET>(s), FIONBIO, &nb);
#else
    int fl = fcntl(static_cast<int>(s), F_GETFL, 0);
    (void)fcntl(static_cast<int>(s), F_SETFL, fl | O_NONBLOCK);
#endif
}

float pitch14_to_db(uint16_t v14) noexcept {
    const float norm = static_cast<float>(v14) / 16383.0f;
    if (norm <= 0.001f) return -120.0f;
    return -60.0f + norm * 72.0f; /* -60..+12 dB */
}

uint16_t db_to_pitch14(float db) noexcept {
    if (db <= -60.0f) return 0u;
    const float norm = std::clamp((db + 60.0f) / 72.0f, 0.0f, 1.0f);
    return static_cast<uint16_t>(std::lround(norm * 16383.0f));
}

void push_osc_string(std::vector<uint8_t> &buf, const std::string &s) {
    for (char c : s) buf.push_back(static_cast<uint8_t>(c));
    buf.push_back(0u);
    while ((buf.size() & 3u) != 0u) buf.push_back(0u);
}

void push_be32(std::vector<uint8_t> &buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
}

uint32_t read_be32(const uint8_t *p) noexcept {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

} /* namespace */

SurfaceHub::SurfaceHub() : ch_(kSurfaceMaxChans) {}

SurfaceHub::~SurfaceHub() { stop(); }

bool SurfaceHub::start(const SurfaceHubConfig &cfg) {
    stop();
    cfg_ = cfg;
#if defined(_WIN32)
    init_wsa();
#endif

    /* 1. OSC UDP socket */
    {
#if defined(_WIN32)
        SOCKET s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s == INVALID_SOCKET) return false;
        osc_sock_ = static_cast<intptr_t>(s);
#else
        int s = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (s < 0) return false;
        osc_sock_ = static_cast<intptr_t>(s);
#endif
        set_nonblock(osc_sock_);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(cfg_.osc_udp_port);
        (void)inet_pton(AF_INET, cfg_.bind_ip.c_str(), &a.sin_addr);
#if defined(_WIN32)
        if (::bind(static_cast<SOCKET>(osc_sock_), reinterpret_cast<const sockaddr *>(&a), sizeof(a)) != 0) {
            stop(); return false;
        }
        int al = sizeof(a);
        (void)::getsockname(static_cast<SOCKET>(osc_sock_), reinterpret_cast<sockaddr *>(&a), &al);
#else
        if (::bind(static_cast<int>(osc_sock_), reinterpret_cast<const sockaddr *>(&a), sizeof(a)) != 0) {
            stop(); return false;
        }
        socklen_t al = sizeof(a);
        (void)::getsockname(static_cast<int>(osc_sock_), reinterpret_cast<sockaddr *>(&a), &al);
#endif
        osc_port_.store(ntohs(a.sin_port), std::memory_order_release);
    }

    /* 2. Tablet Web Remote HTTP TCP socket */
    {
#if defined(_WIN32)
        SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == INVALID_SOCKET) { stop(); return false; }
        http_sock_ = static_cast<intptr_t>(s);
#else
        int s = ::socket(AF_INET, SOCK_STREAM, 0);
        if (s < 0) { stop(); return false; }
        int one = 1;
        (void)setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        http_sock_ = static_cast<intptr_t>(s);
#endif
        set_nonblock(http_sock_);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(cfg_.tablet_http_port);
        (void)inet_pton(AF_INET, cfg_.bind_ip.c_str(), &a.sin_addr);
#if defined(_WIN32)
        if (::bind(static_cast<SOCKET>(http_sock_), reinterpret_cast<const sockaddr *>(&a), sizeof(a)) != 0 ||
            ::listen(static_cast<SOCKET>(http_sock_), 8) != 0) {
            stop(); return false;
        }
        int al = sizeof(a);
        (void)::getsockname(static_cast<SOCKET>(http_sock_), reinterpret_cast<sockaddr *>(&a), &al);
#else
        if (::bind(static_cast<int>(http_sock_), reinterpret_cast<const sockaddr *>(&a), sizeof(a)) != 0 ||
            ::listen(static_cast<int>(http_sock_), 8) != 0) {
            stop(); return false;
        }
        socklen_t al = sizeof(a);
        (void)::getsockname(static_cast<int>(http_sock_), reinterpret_cast<sockaddr *>(&a), &al);
#endif
        http_port_.store(ntohs(a.sin_port), std::memory_order_release);
    }

    quit_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);
    net_th_ = std::thread(&SurfaceHub::net_loop, this);
    return true;
}

void SurfaceHub::stop() {
    quit_.store(true, std::memory_order_release);
    if (net_th_.joinable()) net_th_.join();
    running_.store(false, std::memory_order_release);
    close_fd(osc_sock_);
    close_fd(http_sock_);
}

void SurfaceHub::set_surface_nav(SurfaceKind kind, const SurfaceNavContext &nav) {
    std::lock_guard<std::mutex> lk(nav_m_);
    nav_[static_cast<size_t>(kind) % 4u] = nav;
}

SurfaceNavContext SurfaceHub::surface_nav(SurfaceKind kind) const {
    std::lock_guard<std::mutex> lk(nav_m_);
    return nav_[static_cast<size_t>(kind) % 4u];
}

/* ===================== 1. MCU Protocol ===================== */

bool SurfaceHub::process_mcu_midi_in(uint32_t unit, uint8_t b0, uint8_t b1, uint8_t b2) {
    if (unit >= kMcuMaxUnits) return false;
    const uint8_t status = b0 & 0xF0u;
    const uint8_t ch_nib = b0 & 0x0Fu;
    mcu_rx_.fetch_add(1u, std::memory_order_relaxed);

    SurfaceNavContext nav = surface_nav(SurfaceKind::Mcu);

    /* 14-bit Pitch Bend -> Motorized Fader (strips 0..7) */
    if (status == 0xE0u && ch_nib < 8u) {
        const uint32_t c = (nav.bank_offset + unit * 8u + ch_nib) % kSurfaceMaxChans;
        const uint16_t v14 = static_cast<uint16_t>((b1 & 0x7Fu) | ((b2 & 0x7Fu) << 7));
        const float db = pitch14_to_db(v14);
        if (nav.flip_active) ch_[c].aux0_db.store(db, std::memory_order_release);
        else ch_[c].fader_db.store(db, std::memory_order_release);
        return true;
    }

    /* CC 0x10..0x17 -> V-Pots (relative pan/trim) */
    if (status == 0xB0u && b1 >= 0x10u && b1 <= 0x17u) {
        const uint32_t c = (nav.bank_offset + unit * 8u + (b1 - 0x10u)) % kSurfaceMaxChans;
        const bool ccw = (b2 & 0x40u) != 0u;
        const int delta = static_cast<int>(b2 & 0x3Fu) * (ccw ? -1 : 1);
        const float cur = ch_[c].pan.load(std::memory_order_relaxed);
        ch_[c].pan.store(std::clamp(cur + static_cast<float>(delta) * 0.05f, -1.0f, 1.0f), std::memory_order_release);
        return true;
    }

    /* Note On/Off -> Touch (104..111), Mute (16..23), Solo (8..15), Select (24..31), Bank (46/47), Flip (50), Spill (51) */
    if (status == 0x90u || status == 0x80u) {
        const bool down = (status == 0x90u && b2 > 0u);
        if (b1 >= 104u && b1 <= 111u) {
            const uint32_t c = (nav.bank_offset + unit * 8u + (b1 - 104u)) % kSurfaceMaxChans;
            ch_[c].fader_touched.store(down, std::memory_order_release);
            return true;
        }
        if (!down) return true;
        if (b1 >= 16u && b1 <= 23u) {
            const uint32_t c = (nav.bank_offset + unit * 8u + (b1 - 16u)) % kSurfaceMaxChans;
            ch_[c].mute.store(!ch_[c].mute.load(std::memory_order_relaxed), std::memory_order_release);
            return true;
        }
        if (b1 >= 8u && b1 <= 15u) {
            const uint32_t c = (nav.bank_offset + unit * 8u + (b1 - 8u)) % kSurfaceMaxChans;
            ch_[c].solo.store(!ch_[c].solo.load(std::memory_order_relaxed), std::memory_order_release);
            return true;
        }
        if (b1 >= 24u && b1 <= 31u) {
            nav.selected_channel = (nav.bank_offset + unit * 8u + (b1 - 24u)) % kSurfaceMaxChans;
            set_surface_nav(SurfaceKind::Mcu, nav);
            return true;
        }
        if (b1 == 46u) { nav.bank_offset = (nav.bank_offset >= 8u) ? (nav.bank_offset - 8u) : 0u; set_surface_nav(SurfaceKind::Mcu, nav); return true; }
        if (b1 == 47u) { nav.bank_offset = std::min(kSurfaceMaxChans - 8u, nav.bank_offset + 8u); set_surface_nav(SurfaceKind::Mcu, nav); return true; }
        if (b1 == 50u) { nav.flip_active = !nav.flip_active; set_surface_nav(SurfaceKind::Mcu, nav); return true; }
        if (b1 == 51u) { nav.spill_active = !nav.spill_active; set_surface_nav(SurfaceKind::Mcu, nav); return true; }
    }
    return false;
}

std::vector<uint8_t> SurfaceHub::build_mcu_scribble_sysex(uint32_t unit, const std::array<std::string, 8> &names) const {
    std::vector<uint8_t> syx = { 0xF0u, 0x00u, 0x00u, 0x66u, static_cast<uint8_t>(unit == 0u ? 0x14u : 0x15u), 0x12u, 0x00u };
    /* Row 0: 8 x 7-char channel names = 56 chars */
    for (uint32_t i = 0u; i < 8u; ++i) {
        for (uint32_t k = 0u; k < 7u; ++k) {
            const char c = (k < names[i].size()) ? names[i][k] : ' ';
            syx.push_back(static_cast<uint8_t>(c));
        }
    }
    /* Row 1: 8 x 7-char dB readouts = 56 chars */
    const SurfaceNavContext nav = surface_nav(SurfaceKind::Mcu);
    for (uint32_t i = 0u; i < 8u; ++i) {
        const uint32_t c = (nav.bank_offset + unit * 8u + i) % kSurfaceMaxChans;
        char b[16]{};
        std::snprintf(b, sizeof(b), "%+5.1fdB", static_cast<double>(ch_[c].fader_db.load(std::memory_order_relaxed)));
        for (uint32_t k = 0u; k < 7u; ++k) syx.push_back(static_cast<uint8_t>(b[k] != '\0' ? b[k] : ' '));
    }
    syx.push_back(0xF7u);
    return syx;
}

bool SurfaceHub::build_mcu_fader_feedback(uint32_t unit, uint32_t strip0_7, uint8_t out_midi[3]) const {
    if (unit >= kMcuMaxUnits || strip0_7 >= 8u || out_midi == nullptr) return false;
    const SurfaceNavContext nav = surface_nav(SurfaceKind::Mcu);
    const uint32_t c = (nav.bank_offset + unit * 8u + strip0_7) % kSurfaceMaxChans;
    /* Fader Touch lock: never fight the engineer's finger! */
    if (ch_[c].fader_touched.load(std::memory_order_acquire)) return false;
    const float db = nav.flip_active ? ch_[c].aux0_db.load(std::memory_order_relaxed)
                                     : ch_[c].fader_db.load(std::memory_order_relaxed);
    const uint16_t v14 = db_to_pitch14(db);
    out_midi[0] = static_cast<uint8_t>(0xE0u | strip0_7);
    out_midi[1] = static_cast<uint8_t>(v14 & 0x7Fu);
    out_midi[2] = static_cast<uint8_t>((v14 >> 7) & 0x7Fu);
    return true;
}

/* ===================== 2. Pure MIT OSC Codec ===================== */

std::vector<uint8_t> SurfaceHub::encode_osc_float(const std::string &addr, float val) {
    std::vector<uint8_t> buf;
    push_osc_string(buf, addr);
    push_osc_string(buf, ",f");
    uint32_t bits = 0u;
    std::memcpy(&bits, &val, 4u);
    push_be32(buf, bits);
    return buf;
}

std::vector<uint8_t> SurfaceHub::encode_osc_int(const std::string &addr, int32_t val) {
    std::vector<uint8_t> buf;
    push_osc_string(buf, addr);
    push_osc_string(buf, ",i");
    push_be32(buf, static_cast<uint32_t>(val));
    return buf;
}

bool SurfaceHub::decode_osc_message(const uint8_t *data, size_t len,
                                    std::string &addr_out, float &fval_out, int32_t &ival_out, bool &is_int_out) {
    if (data == nullptr || len < 8u || data[0] != '/') return false;
    size_t pos = 0u;
    while (pos < len && data[pos] != 0u) ++pos;
    if (pos >= len) return false;
    addr_out.assign(reinterpret_cast<const char *>(data), pos);
    pos = (pos + 4u) & ~size_t(3u);
    if (pos >= len || data[pos] != ',') return false;

    const char tag = (pos + 1u < len) ? static_cast<char>(data[pos + 1u]) : '\0';
    while (pos < len && data[pos] != 0u) ++pos;
    pos = (pos + 4u) & ~size_t(3u);
    if (pos + 4u > len) return false;

    const uint32_t raw = read_be32(data + pos);
    if (tag == 'f') {
        std::memcpy(&fval_out, &raw, 4u);
        ival_out = static_cast<int32_t>(fval_out);
        is_int_out = false;
        return true;
    }
    if (tag == 'i') {
        ival_out = static_cast<int32_t>(raw);
        fval_out = static_cast<float>(ival_out);
        is_int_out = true;
        return true;
    }
    return false;
}

bool SurfaceHub::handle_osc_packet(const uint8_t *data, size_t len, const std::string & /*src_ip*/, uint16_t /*src_port*/) {
    std::string addr;
    float fv = 0.0f;
    int32_t iv = 0;
    bool is_int = false;
    if (!decode_osc_message(data, len, addr, fv, iv, is_int)) return false;

    osc_rx_.fetch_add(1u, std::memory_order_relaxed);
    if (addr.rfind("/bdaw/ch/", 0) == 0) {
        const size_t slash = addr.find('/', 9u);
        if (slash != std::string::npos) {
            const uint32_t ch1 = static_cast<uint32_t>(std::strtoul(addr.substr(9u, slash - 9u).c_str(), nullptr, 10));
            if (ch1 >= 1u && ch1 <= kSurfaceMaxChans) {
                const uint32_t idx = ch1 - 1u;
                const std::string prop = addr.substr(slash + 1u);
                if (prop == "fader_db") ch_[idx].fader_db.store(std::clamp(fv, -120.0f, 12.0f), std::memory_order_release);
                else if (prop == "mute") ch_[idx].mute.store(fv >= 0.5f, std::memory_order_release);
                else if (prop == "solo") ch_[idx].solo.store(fv >= 0.5f, std::memory_order_release);
                else if (prop == "pan")  ch_[idx].pan.store(std::clamp(fv, -1.0f, 1.0f), std::memory_order_release);
                else if (prop == "trim_db") ch_[idx].trim_db.store(std::clamp(fv, -60.0f, 36.0f), std::memory_order_release);
                else if (prop == "ab_input") ch_[idx].ab_use_b.store(fv >= 0.5f, std::memory_order_release);
                return true;
            }
        }
    } else if (addr == "/bdaw/snapshot/recall") {
        last_snap_.store(static_cast<uint32_t>(std::max(0, iv)), std::memory_order_release);
        return true;
    } else if (addr.rfind("/bdaw/cue/", 0) == 0) {
        const uint32_t cue1 = static_cast<uint32_t>(std::strtoul(addr.substr(10u).c_str(), nullptr, 10));
        if (cue1 >= 1u && cue1 <= 64u) last_cue_.store(cue1, std::memory_order_release);
        return true;
    }
    return true;
}

/* ===================== 3. Tablet Web Remote (0 External CDNs) ===================== */

std::string SurfaceHub::render_tablet_html() const {
    return "<!doctype html><html><head><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'>"
           "<title>BroadcastDAW v5.0 Tablet Remote</title>"
           "<style>body{margin:0;background:#1F1F1F;color:#F2F2F7;font-family:system-ui,sans-serif;padding:16px}"
           ".card{background:#262626;border:1px solid #343438;border-radius:10px;padding:12px;margin-bottom:12px}</style>"
           "</head><body><div class='card'><h3>BroadcastDAW v5.0 — Tablet Web Remote (Neutral Grey)</h3>"
           "<p>Dual Operation Active • Zero External CDN • Multitouch Faders / EQ / Cue / Snapshots</p></div></body></html>";
}

std::string SurfaceHub::handle_tablet_http_request(const std::string &req) {
    tablet_rx_.fetch_add(1u, std::memory_order_relaxed);
    if (req.find("GET /api/v1/tablet/state") != std::string::npos) {
        const SurfaceNavContext nav = surface_nav(SurfaceKind::Tablet);
        char body[256]{};
        std::snprintf(body, sizeof(body),
                      "{\"ok\":true,\"version\":\"5.0.0\",\"tablet_sel\":%u,\"tablet_bank\":%u,\"ch0_fader_db\":%.2f}",
                      nav.selected_channel, nav.bank_offset,
                      static_cast<double>(ch_[0].fader_db.load(std::memory_order_relaxed)));
        return std::string("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n") + body;
    }
    if (req.find("POST /api/v1/tablet/select?") != std::string::npos) {
        const size_t p = req.find("ch=");
        if (p != std::string::npos) {
            const uint32_t ch = static_cast<uint32_t>(std::strtoul(req.c_str() + p + 3u, nullptr, 10)) % kSurfaceMaxChans;
            SurfaceNavContext nav = surface_nav(SurfaceKind::Tablet);
            nav.selected_channel = ch;
            nav.bank_offset = (ch / 16u) * 16u;
            set_surface_nav(SurfaceKind::Tablet, nav);
        }
        return "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n{\"ok\":true}";
    }
    const std::string html = render_tablet_html();
    return "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nConnection: close\r\n\r\n" + html;
}

void SurfaceHub::net_loop() {
    while (!quit_.load(std::memory_order_acquire)) {
        /* 1. Poll OSC UDP */
        if (osc_sock_ >= 0) {
            uint8_t buf[512]{};
            sockaddr_in src{};
#if defined(_WIN32)
            int sl = sizeof(src);
            const int n = ::recvfrom(static_cast<SOCKET>(osc_sock_), reinterpret_cast<char *>(buf),
                                     static_cast<int>(sizeof(buf)), 0, reinterpret_cast<sockaddr *>(&src), &sl);
#else
            socklen_t sl = sizeof(src);
            const ssize_t n = ::recvfrom(static_cast<int>(osc_sock_), buf, sizeof(buf), 0,
                                         reinterpret_cast<sockaddr *>(&src), &sl);
#endif
            if (n > 0) {
                char ip[64]{};
                (void)inet_ntop(AF_INET, &src.sin_addr, ip, sizeof(ip));
                (void)handle_osc_packet(buf, static_cast<size_t>(n), ip, ntohs(src.sin_port));
            }
        }

        /* 2. Poll Tablet HTTP TCP */
        if (http_sock_ >= 0) {
            sockaddr_in cli{};
#if defined(_WIN32)
            int cl = sizeof(cli);
            SOCKET cs = ::accept(static_cast<SOCKET>(http_sock_), reinterpret_cast<sockaddr *>(&cli), &cl);
            if (cs != INVALID_SOCKET) {
                char rbuf[1024]{};
                const int rn = ::recv(cs, rbuf, static_cast<int>(sizeof(rbuf) - 1), 0);
                if (rn > 0) {
                    const std::string resp = handle_tablet_http_request(std::string(rbuf, static_cast<size_t>(rn)));
                    (void)::send(cs, resp.data(), static_cast<int>(resp.size()), 0);
                }
                closesocket(cs);
            }
#else
            socklen_t cl = sizeof(cli);
            int cs = ::accept(static_cast<int>(http_sock_), reinterpret_cast<sockaddr *>(&cli), &cl);
            if (cs >= 0) {
                char rbuf[1024]{};
                const ssize_t rn = ::recv(cs, rbuf, sizeof(rbuf) - 1, 0);
                if (rn > 0) {
                    const std::string resp = handle_tablet_http_request(std::string(rbuf, static_cast<size_t>(rn)));
                    (void)::send(cs, resp.data(), resp.size(), 0);
                }
                ::close(cs);
            }
#endif
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

} /* namespace daw::control */
