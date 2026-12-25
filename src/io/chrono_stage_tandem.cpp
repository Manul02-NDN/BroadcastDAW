#include "io/chrono_stage_tandem.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace daw::io {

namespace {

#if defined(_WIN32)
using SockType = SOCKET;
constexpr SockType kBadSock = INVALID_SOCKET;
void ensure_wsa() noexcept {
    static const bool kInit = []() {
        WSADATA w{};
        return WSAStartup(MAKEWORD(2, 2), &w) == 0;
    }();
    (void)kInit;
}
void close_sock(SockType &s) noexcept {
    if (s != kBadSock) { closesocket(s); s = kBadSock; }
}
void set_nonblock(SockType s) noexcept {
    u_long nb = 1u;
    (void)ioctlsocket(s, FIONBIO, &nb);
}
#else
using SockType = int;
constexpr SockType kBadSock = -1;
void ensure_wsa() noexcept {}
void close_sock(SockType &s) noexcept {
    if (s >= 0) { ::close(s); s = -1; }
}
void set_nonblock(SockType s) noexcept {
    const int fl = ::fcntl(s, F_GETFL, 0);
    if (fl >= 0) (void)::fcntl(s, F_SETFL, fl | O_NONBLOCK);
}
#endif

int hex_nibble(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool parse_hex32(const std::string &hex, uint8_t out[32]) noexcept {
    if (hex.size() < 64u) return false;
    for (size_t i = 0; i < 32u; ++i) {
        const int hi = hex_nibble(hex[i * 2u]);
        const int lo = hex_nibble(hex[i * 2u + 1u]);
        if (hi < 0 || lo < 0) return false;
        out[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return true;
}

bool parse_ip_port(const std::string &spec, uint16_t def_port, uint32_t &ip_be, uint16_t &port_out, char ip_str[40]) noexcept {
    if (spec.empty()) return false;
    std::string host = spec;
    uint16_t port = def_port;
    const size_t colon = spec.find(':');
    if (colon != std::string::npos) {
        host = spec.substr(0, colon);
        const int p = std::atoi(spec.c_str() + colon + 1u);
        if (p > 0 && p <= 65535) port = static_cast<uint16_t>(p);
    }
    in_addr ina{};
    if (::inet_pton(AF_INET, host.c_str(), &ina) != 1) return false;
    ip_be = ina.s_addr;
    port_out = port;
    std::snprintf(ip_str, 40, "%.*s", 39, host.c_str());
    return true;
}

} /* namespace */

ChronoStageTandemClient::ChronoStageTandemClient() {
    ensure_wsa();
    for (auto &v : rt_comp_db_) v.store(0.0f, std::memory_order_relaxed);
    /* Deterministic default bootstrap key matching ChronoOS fallback seed when no custom key is configured */
    const char *dom = "CHRONO_TANDEM_CSPL2_KEY|";
    const char *seed = "CHRONO_TANDEM_DEFAULT_BOOTSTRAP_SEED_V140";
    chrono::tandem::detail::Sha256Mini h;
    h.update(reinterpret_cast<const uint8_t *>(dom), std::strlen(dom));
    h.update(reinterpret_cast<const uint8_t *>(seed), std::strlen(seed));
    h.finish(key32_);
    if (const char *env_hex = std::getenv("CHRONO_TANDEM_KEY_HEX")) {
        (void)parse_hex32(env_hex, key32_);
    }
    nonce_gen_.store(static_cast<uint64_t>(mono_ns() / 1000LL) | 1ull, std::memory_order_relaxed);
}

ChronoStageTandemClient::~ChronoStageTandemClient() {
    stop();
}

void ChronoStageTandemClient::set_tandem_key(const uint8_t key32[CHRONO_TANDEM_KEY_BYTES]) {
    std::lock_guard<std::mutex> g(ctrl_m_);
    std::memcpy(key32_, key32, CHRONO_TANDEM_KEY_BYTES);
    replay_.reset();
}

bool ChronoStageTandemClient::set_tandem_key_hex(const std::string &hex64) {
    uint8_t tmp[32]{};
    if (!parse_hex32(hex64, tmp)) return false;
    set_tandem_key(tmp);
    return true;
}

void ChronoStageTandemClient::set_hmac_required(bool req) noexcept {
    hmac_required_.store(req, std::memory_order_release);
    std::lock_guard<std::mutex> g(ctrl_m_);
    state_.hmac_required = req;
    publish_snapshot_locked();
}

void ChronoStageTandemClient::set_stagebox_target(const std::string &ip, uint16_t manifest_port) {
    {
        std::lock_guard<std::mutex> g(ctrl_m_);
        uint32_t ip_be = 0u;
        uint16_t pt = manifest_port;
        char s[40]{};
        if (parse_ip_port(ip, manifest_port, ip_be, pt, s)) {
            target_ip_be_ = ip_be;
            target_port_  = pt;
            std::memcpy(target_ip_str_, s, sizeof(target_ip_str_));
            std::memcpy(state_.stagebox_ip, s, sizeof(state_.stagebox_ip));
            state_.stagebox_port = pt;
        } else if (ip.empty()) {
            target_ip_be_ = 0u;
            target_ip_str_[0] = '\0';
            state_.stagebox_ip[0] = '\0';
        }
        replay_.reset();
        publish_snapshot_locked();
    }
    if (running()) (void)send_ping_subscribe();
}

void ChronoStageTandemClient::set_auto_gain_tracking(bool on) noexcept {
    auto_gain_tracking_.store(on, std::memory_order_release);
    std::lock_guard<std::mutex> g(ctrl_m_);
    state_.auto_gain_tracking = on;
    recompute_rt_compensation();
    publish_snapshot_locked();
}

void ChronoStageTandemClient::lock_reference_gains() noexcept {
    ref_locked_.store(true, std::memory_order_release);
    ref_lock_gen_.fetch_add(1u, std::memory_order_relaxed);
    std::lock_guard<std::mutex> g(ctrl_m_);
    state_.ref_locked = true;
    for (uint32_t c = 0; c < kMaxTracks; ++c) {
        state_.ref_gain_db_x10[c] = state_.analog_gain_db_x10[c];
    }
    recompute_rt_compensation();
    publish_snapshot_locked();
}

void ChronoStageTandemClient::recompute_rt_compensation() noexcept {
    const bool track = auto_gain_tracking_.load(std::memory_order_relaxed);
    const bool locked = ref_locked_.load(std::memory_order_relaxed);
    for (uint32_t c = 0; c < kMaxTracks; ++c) {
        int16_t comp_x10 = 0;
        if (track && state_.online) {
            if (locked) {
                comp_x10 = static_cast<int16_t>(-(state_.analog_gain_db_x10[c] - state_.ref_gain_db_x10[c]));
            } else {
                comp_x10 = rx_srv_comp_db_x10_[c];
            }
        }
        comp_x10 = std::clamp<int16_t>(comp_x10, -600, 360);
        state_.comp_trim_db_x10[c] = comp_x10;
        rt_comp_db_[c].store(static_cast<float>(comp_x10) * 0.1f, std::memory_order_relaxed);
    }
}

void ChronoStageTandemClient::publish_snapshot_locked() noexcept {
    const uint32_t s0 = snap_seq_.load(std::memory_order_relaxed);
    snap_seq_.store(s0 + 1u, std::memory_order_release);
    snap_buf_ = state_;
    snap_seq_.store(s0 + 2u, std::memory_order_release);
}

StageTandemSnapshot ChronoStageTandemClient::snapshot() const noexcept {
    StageTandemSnapshot out{};
    for (int tries = 0; tries < 8; ++tries) {
        const uint32_t s0 = snap_seq_.load(std::memory_order_acquire);
        if ((s0 & 1u) != 0u) continue;
        out = snap_buf_;
        const uint32_t s1 = snap_seq_.load(std::memory_order_acquire);
        if (s0 == s1) return out;
    }
    return out;
}

bool ChronoStageTandemClient::start(const std::string &stagebox_ip, uint16_t manifest_port, uint16_t discovery_port) {
    stop();
    ensure_wsa();

    SockType sc = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sc == kBadSock) return false;
    int one = 1;
    (void)::setsockopt(sc, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&one), sizeof(one));
    set_nonblock(sc);

    sockaddr_in b{};
    b.sin_family      = AF_INET;
    b.sin_addr.s_addr = htonl(INADDR_ANY);
    b.sin_port        = htons(0);
    if (::bind(sc, reinterpret_cast<const sockaddr *>(&b), sizeof(b)) != 0) {
        close_sock(sc);
        return false;
    }
    sockaddr_in bound{};
#if defined(_WIN32)
    int blen = sizeof(bound);
#else
    socklen_t blen = sizeof(bound);
#endif
    if (::getsockname(sc, reinterpret_cast<sockaddr *>(&bound), &blen) == 0) {
        local_port_.store(ntohs(bound.sin_port), std::memory_order_release);
    }

    SockType sd = kBadSock;
    if (discovery_port > 0u) {
        sd = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (sd != kBadSock) {
            (void)::setsockopt(sd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&one), sizeof(one));
            (void)::setsockopt(sd, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char *>(&one), sizeof(one));
            set_nonblock(sd);
            sockaddr_in db{};
            db.sin_family      = AF_INET;
            db.sin_addr.s_addr = htonl(INADDR_ANY);
            db.sin_port        = htons(discovery_port);
            if (::bind(sd, reinterpret_cast<const sockaddr *>(&db), sizeof(db)) != 0) {
                close_sock(sd);
            }
        }
    }

    {
        std::lock_guard<std::mutex> g(ctrl_m_);
#if defined(_WIN32)
        sock_cspl_ = static_cast<uintptr_t>(sc);
        sock_disc_ = static_cast<uintptr_t>(sd);
#else
        sock_cspl_ = sc;
        sock_disc_ = sd;
#endif
        state_                    = StageTandemSnapshot{};
        state_.enabled            = true;
        state_.hmac_required      = hmac_required_.load(std::memory_order_relaxed);
        state_.auto_gain_tracking = auto_gain_tracking_.load(std::memory_order_relaxed);
        state_.ref_locked         = ref_locked_.load(std::memory_order_relaxed);
        state_.studio_tb_active   = studio_tb_active_.load(std::memory_order_relaxed);
        state_.stagebox_port      = manifest_port;
        target_port_              = manifest_port;
        target_ip_be_             = 0u;
        target_ip_str_[0]         = '\0';
        if (!stagebox_ip.empty()) {
            (void)parse_ip_port(stagebox_ip, manifest_port, target_ip_be_, target_port_, target_ip_str_);
            std::memcpy(state_.stagebox_ip, target_ip_str_, sizeof(state_.stagebox_ip));
            state_.stagebox_port = target_port_;
        }
        replay_.reset();
        last_rx_ns_ = 0;
        publish_snapshot_locked();
    }

    quit_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);
    th_ = std::thread([this, discovery_port]() { worker_loop(discovery_port); });
    (void)send_ping_subscribe();
    return true;
}

void ChronoStageTandemClient::stop() {
    quit_.store(true, std::memory_order_release);
    if (th_.joinable()) th_.join();
    running_.store(false, std::memory_order_release);
    local_port_.store(0u, std::memory_order_release);
    rt_stage_tb_in_.store(false, std::memory_order_relaxed);
    for (auto &v : rt_comp_db_) v.store(0.0f, std::memory_order_relaxed);

    std::lock_guard<std::mutex> g(ctrl_m_);
#if defined(_WIN32)
    SockType sc = static_cast<SockType>(sock_cspl_);
    SockType sd = static_cast<SockType>(sock_disc_);
    close_sock(sc);
    close_sock(sd);
    sock_cspl_ = ~static_cast<uintptr_t>(0);
    sock_disc_ = ~static_cast<uintptr_t>(0);
#else
    close_sock(sock_cspl_);
    close_sock(sock_disc_);
#endif
    state_.enabled = false;
    state_.online  = false;
    publish_snapshot_locked();
}

bool ChronoStageTandemClient::send_control_packet(uint8_t cmd_op, uint16_t channel, int16_t param_i16, uint32_t param_u32) {
    std::lock_guard<std::mutex> g(ctrl_m_);
#if defined(_WIN32)
    const SockType sc = static_cast<SockType>(sock_cspl_);
#else
    const SockType sc = sock_cspl_;
#endif
    if (sc == kBadSock || target_ip_be_ == 0u) return false;

    chrono::tandem::Cspl2ControlPacket pkt{};
    pkt.cmd_op    = cmd_op;
    pkt.seq_nonce = nonce_gen_.fetch_add(1u, std::memory_order_relaxed);
    pkt.channel   = channel;
    pkt.param_i16 = param_i16;
    pkt.param_u32 = param_u32;
    chrono::tandem::sign_cspl2_control(pkt, key32_);

    sockaddr_in dst{};
    dst.sin_family      = AF_INET;
    dst.sin_addr.s_addr = target_ip_be_;
    dst.sin_port        = htons(target_port_);
    const int sent = ::sendto(sc, reinterpret_cast<const char *>(&pkt), static_cast<int>(sizeof(pkt)), 0,
                              reinterpret_cast<const sockaddr *>(&dst), sizeof(dst));
    if (sent == static_cast<int>(sizeof(pkt))) {
        ++state_.tx_commands;
        publish_snapshot_locked();
        return true;
    }
    return false;
}

bool ChronoStageTandemClient::send_ping_subscribe() {
    return send_control_packet(CHRONO_CSPL2_CMD_PING_SUB, 0u, 0, 0u);
}

bool ChronoStageTandemClient::send_set_tap_post_clean(uint16_t ch, bool post_clean) {
    if (ch >= kMaxTracks) return false;
    const bool ok = send_control_packet(CHRONO_CSPL2_CMD_SET_TAP, ch, 0, post_clean ? 1u : 0u);
    {
        std::lock_guard<std::mutex> g(ctrl_m_);
        const uint64_t bit = 1ull << (ch & 63u);
        if (post_clean) state_.tap_post_clean[ch >> 6u] |= bit;
        else            state_.tap_post_clean[ch >> 6u] &= ~bit;
        publish_snapshot_locked();
    }
    return ok;
}

bool ChronoStageTandemClient::send_set_talkback(bool active) {
    studio_tb_active_.store(active, std::memory_order_release);
    {
        std::lock_guard<std::mutex> g(ctrl_m_);
        state_.studio_tb_active = active;
        publish_snapshot_locked();
    }
    /* channel=1 => Studio -> Stage Tie-Line PTT */
    return send_control_packet(CHRONO_CSPL2_CMD_SET_TIELINE, 1u, 0, active ? 1u : 0u);
}

void ChronoStageTandemClient::worker_loop(uint16_t disc_port) {
    int64_t last_sub_ns  = 0;
    int64_t last_disc_ns = 0;
    uint8_t buf[2048];

    while (!quit_.load(std::memory_order_acquire)) {
        const int64_t now = mono_ns();
        bool any_rx = false;

        /* 1. Poll CLNK v2 discovery (:50300) when stagebox IP is not locked yet */
        {
            std::lock_guard<std::mutex> g(ctrl_m_);
#if defined(_WIN32)
            const SockType sd = static_cast<SockType>(sock_disc_);
#else
            const SockType sd = sock_disc_;
#endif
            if (sd != kBadSock) {
                for (int k = 0; k < 8; ++k) {
                    sockaddr_in src{};
#if defined(_WIN32)
                    int slen = sizeof(src);
#else
                    socklen_t slen = sizeof(src);
#endif
                    const int nr = ::recvfrom(sd, reinterpret_cast<char *>(buf), sizeof(buf), 0,
                                              reinterpret_cast<sockaddr *>(&src), &slen);
                    if (nr <= 0) break;
                    any_rx = true;
                    chrono::tandem::clnk::Beacon b{};
                    if (chrono::tandem::clnk::read_beacon(buf, static_cast<size_t>(nr), b) && b.mode == 2u && b.channels >= 64u) {
                        std::snprintf(stagebox_name_, sizeof(stagebox_name_), "%.*s", 31, b.name);
                        std::memcpy(state_.stagebox_name, stagebox_name_, sizeof(state_.stagebox_name));
                        if (target_ip_be_ == 0u) {
                            target_ip_be_ = src.sin_addr.s_addr;
                            ::inet_ntop(AF_INET, &src.sin_addr, target_ip_str_, sizeof(target_ip_str_));
                            std::memcpy(state_.stagebox_ip, target_ip_str_, sizeof(state_.stagebox_ip));
                            last_sub_ns = 0; /* Trigger immediate CSPL2 subscription */
                        }
                        publish_snapshot_locked();
                    }
                }
                if (target_ip_be_ == 0u && disc_port > 0u && (now - last_disc_ns) >= 1000000000LL) {
                    last_disc_ns = now;
                    chrono::tandem::clnk::Beacon probe{};
                    std::snprintf(probe.name, sizeof(probe.name), "BroadcastDAW-v4.4");
                    probe.port     = CHRONO_PORT_SPLIT_TX_A;
                    probe.mode     = 1u;
                    probe.channels = 256u;
                    probe.node_id  = 0x42444157u;
                    uint8_t pkt[47];
                    chrono::tandem::clnk::write_beacon(probe, pkt);
                    sockaddr_in bcast{};
                    bcast.sin_family      = AF_INET;
                    bcast.sin_addr.s_addr = htonl(INADDR_BROADCAST);
                    bcast.sin_port        = htons(disc_port);
                    (void)::sendto(sd, reinterpret_cast<const char *>(pkt), sizeof(pkt), 0,
                                   reinterpret_cast<const sockaddr *>(&bcast), sizeof(bcast));
                }
            }
        }

        /* 2. Periodic signed CSPL2 subscription keepalive every 450 ms */
        if ((now - last_sub_ns) >= 450000000LL) {
            last_sub_ns = now;
            (void)send_ping_subscribe();
        }

        /* 3. Drain incoming 1360-byte CSPL2 256-ch manifests on :50211 / ephemeral socket */
        {
            std::lock_guard<std::mutex> g(ctrl_m_);
#if defined(_WIN32)
            const SockType sc = static_cast<SockType>(sock_cspl_);
#else
            const SockType sc = sock_cspl_;
#endif
            if (sc != kBadSock) {
                for (int k = 0; k < 32; ++k) {
                    sockaddr_in src{};
#if defined(_WIN32)
                    int slen = sizeof(src);
#else
                    socklen_t slen = sizeof(src);
#endif
                    const int nr = ::recvfrom(sc, reinterpret_cast<char *>(buf), sizeof(buf), 0,
                                              reinterpret_cast<sockaddr *>(&src), &slen);
                    if (nr <= 0) break;
                    any_rx = true;
                    chrono::tandem::Cspl2ManifestPacket mp{};
                    const bool req = hmac_required_.load(std::memory_order_acquire);
                    if (!chrono::tandem::verify_cspl2_manifest(buf, static_cast<size_t>(nr), key32_, req, &replay_, mp)) {
                        ++state_.auth_rejected;
                        publish_snapshot_locked();
                        continue;
                    }

                    last_rx_ns_            = now;
                    state_.online          = true;
                    state_.rx_manifests   += 1u;
                    state_.active_scene_id = mp.active_scene_id;
                    state_.split_rev_64    = mp.split_rev_64;
                    state_.active_channels = mp.active_channels;
                    state_.sample_rate     = mp.sample_rate;
                    state_.stage_tb_incoming = (mp.flags & CHRONO_CSPL2_FLAG_STAGE_PTT) != 0u;
                    state_.stage_cue_dim     = (mp.flags & CHRONO_CSPL2_FLAG_CUE_DIM) != 0u;
                    state_.stage_on_air      = (mp.flags & CHRONO_CSPL2_FLAG_ON_AIR) != 0u;
                    rt_stage_tb_in_.store(state_.stage_tb_incoming, std::memory_order_relaxed);

                    if (state_.stagebox_ip[0] == '\0') {
                        target_ip_be_ = src.sin_addr.s_addr;
                        target_port_  = ntohs(src.sin_port);
                        ::inet_ntop(AF_INET, &src.sin_addr, target_ip_str_, sizeof(target_ip_str_));
                        std::memcpy(state_.stagebox_ip, target_ip_str_, sizeof(state_.stagebox_ip));
                        state_.stagebox_port = target_port_;
                    }

                    std::memcpy(state_.phantom_48v,    mp.phantom_48v,    sizeof(state_.phantom_48v));
                    std::memcpy(state_.pad_on,         mp.pad_on,         sizeof(state_.pad_on));
                    std::memcpy(state_.phase_inv,      mp.phase_inv,      sizeof(state_.phase_inv));
                    std::memcpy(state_.tap_post_clean, mp.tap_post_clean, sizeof(state_.tap_post_clean));
                    std::memcpy(state_.stage_muted,    mp.stage_muted,    sizeof(state_.stage_muted));
                    std::memcpy(state_.hot_spare_b,    mp.hot_spare_b,    sizeof(state_.hot_spare_b));
                    std::memcpy(state_.clip_alert,     mp.clip_alert,     sizeof(state_.clip_alert));
                    std::memcpy(state_.analog_gain_db_x10, mp.analog_gain_db_x10, sizeof(state_.analog_gain_db_x10));
                    std::memcpy(rx_srv_comp_db_x10_, mp.studio_trim_comp_db_x10, sizeof(rx_srv_comp_db_x10_));

                    const uint32_t ncnt = std::min<uint32_t>(mp.name_chunk_count, 2u);
                    for (uint32_t j = 0; j < ncnt; ++j) {
                        const uint32_t ch_idx = (static_cast<uint32_t>(mp.name_chunk_base) + j) & 255u;
                        if (mp.ch_names[j][0] != '\0') {
                            std::memcpy(state_.ch_names[ch_idx], mp.ch_names[j], 15u);
                            state_.ch_names[ch_idx][15] = '\0';
                        }
                    }

                    recompute_rt_compensation();
                    publish_snapshot_locked();
                }
            }

            if (state_.online && last_rx_ns_ > 0 && (now - last_rx_ns_) > 2500000000LL) {
                state_.online = false;
                rt_stage_tb_in_.store(false, std::memory_order_relaxed);
                recompute_rt_compensation();
                publish_snapshot_locked();
            }
        }

        if (!any_rx) {
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
    }
}

} /* namespace daw::io */
