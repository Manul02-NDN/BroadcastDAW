/*
 * BroadcastDAW v4.8.0 — Cluster State Sync Protocol (BDWS1) & 4 Operating Modes Implementation
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 */
#include "engine/console_cluster.hpp"
#include "core/crypto_primitives.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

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

namespace daw::cluster {

namespace {

constexpr float kPi = 3.14159265358979323846f;

int64_t steady_now_ns() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

#if defined(_WIN32)
struct WsaInit {
    WsaInit() {
        WSADATA d{};
        (void)WSAStartup(MAKEWORD(2, 2), &d);
    }
};
void ensure_wsa() {
    static WsaInit g_wsa;
    (void)g_wsa;
}
#endif

void close_sock(intptr_t &s) noexcept {
    if (s < 0) return;
#if defined(_WIN32)
    closesocket(static_cast<SOCKET>(s));
#else
    ::close(static_cast<int>(s));
#endif
    s = -1;
}

} /* namespace */

const char *operating_mode_name(OperatingMode m) noexcept {
    switch (m) {
    case OperatingMode::Primary:  return "PRIMARY";
    case OperatingMode::Failsafe: return "FAILSAFE";
    case OperatingMode::Remote:   return "REMOTE";
    case OperatingMode::Prep:     return "PREP";
    default:                      return "PRIMARY";
    }
}

ConsoleClusterNode::ConsoleClusterNode() {
    prepare_rt(48000u);
}

ConsoleClusterNode::~ConsoleClusterNode() {
    stop();
}

void ConsoleClusterNode::prepare_rt(uint32_t sample_rate) noexcept {
    sr_ = (sample_rate >= 8000u) ? sample_rate : 48000u;
    tx_ramp_step_ = 1.0f / std::max(1.0f, static_cast<float>(sr_) * 0.005f); /* 5 ms */
    tx_gate_cur_ = active_primary_.load(std::memory_order_acquire) ? 1.0f : 0.0f;
}

bool ConsoleClusterNode::set_operating_mode(OperatingMode mode) {
    /* Hard ON AIR guard: refuse switching active Primary away while ON AIR */
    if (active_primary_.load(std::memory_order_acquire) && on_air_.load(std::memory_order_acquire) &&
        mode != OperatingMode::Primary) {
        return false;
    }
    mode_.store(static_cast<uint8_t>(mode), std::memory_order_release);
    const bool act = (mode == OperatingMode::Primary);
    active_primary_.store(act, std::memory_order_release);
    tx_gate_cur_ = act ? 1.0f : 0.0f;
    return true;
}

void ConsoleClusterNode::sign_packet(BdwsPacket &pkt, const std::string &key) {
    std::memset(pkt.hmac8, 0, sizeof(pkt.hmac8));
    const size_t body_len = sizeof(BdwsPacket) - sizeof(pkt.hmac8);
    const auto mac = chrono::crypto::hmac_sha256(key.data(), key.size(), &pkt, body_len);
    std::memcpy(pkt.hmac8, mac.data(), sizeof(pkt.hmac8));
}

bool ConsoleClusterNode::verify_packet(const BdwsPacket &pkt, const std::string &key) {
    if (pkt.magic != kBdwsMagic) return false;
    const size_t body_len = sizeof(BdwsPacket) - sizeof(pkt.hmac8);
    const auto mac = chrono::crypto::hmac_sha256(key.data(), key.size(), &pkt, body_len);
    return chrono::crypto::ct_memeq(pkt.hmac8, mac.data(), sizeof(pkt.hmac8));
}

bool ConsoleClusterNode::start(const ClusterConfig &cfg) {
    stop();
    cfg_ = cfg;
    cfg_.heartbeat_interval_ms = std::clamp(cfg_.heartbeat_interval_ms, 10u, 500u);
    if (cfg_.failover_miss_count == 0u) cfg_.failover_miss_count = 3u;

#if defined(_WIN32)
    ensure_wsa();
    SOCKET s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return false;
    u_long nb = 1u;
    (void)ioctlsocket(s, FIONBIO, &nb);
    sock_ = static_cast<intptr_t>(s);
#else
    int s = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return false;
    int fl = fcntl(s, F_GETFL, 0);
    (void)fcntl(s, F_SETFL, fl | O_NONBLOCK);
    sock_ = static_cast<intptr_t>(s);
#endif

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(cfg_.bind_port);
    if (cfg_.bind_ip.empty() || cfg_.bind_ip == "0.0.0.0") {
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
    } else {
        (void)inet_pton(AF_INET, cfg_.bind_ip.c_str(), &addr.sin_addr);
    }

#if defined(_WIN32)
    if (::bind(static_cast<SOCKET>(sock_), reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) != 0) {
        close_sock(sock_);
        return false;
    }
    int alen = sizeof(addr);
    if (::getsockname(static_cast<SOCKET>(sock_), reinterpret_cast<sockaddr *>(&addr), &alen) == 0) {
        bound_port_.store(ntohs(addr.sin_port), std::memory_order_release);
    }
#else
    if (::bind(static_cast<int>(sock_), reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) != 0) {
        close_sock(sock_);
        return false;
    }
    socklen_t alen = sizeof(addr);
    if (::getsockname(static_cast<int>(sock_), reinterpret_cast<sockaddr *>(&addr), &alen) == 0) {
        bound_port_.store(ntohs(addr.sin_port), std::memory_order_release);
    }
#endif

    if (cfg_.peer_port != 0u && !cfg_.peer_ip.empty()) {
        add_peer(cfg_.peer_ip, cfg_.peer_port);
    }

    last_peer_hb_ns_.store(steady_now_ns(), std::memory_order_relaxed);
    quit_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);
    net_th_ = std::thread(&ConsoleClusterNode::net_thread_main, this);
    return true;
}

void ConsoleClusterNode::stop() {
    quit_.store(true, std::memory_order_release);
    if (net_th_.joinable()) net_th_.join();
    running_.store(false, std::memory_order_release);
    close_sock(sock_);
}

void ConsoleClusterNode::add_peer(const std::string &ip, uint16_t port) {
    if (ip.empty() || port == 0u) return;
    std::lock_guard<std::mutex> lk(state_m_);
    for (const auto &p : peers_) {
        if (p.ip == ip && p.port == port) return;
    }
    peers_.push_back({ ip, port });
}

bool ConsoleClusterNode::send_packet_to(const BdwsPacket &pkt, const std::string &ip, uint16_t port) {
    if (sock_ < 0 || ip.empty() || port == 0u) return false;
    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(port);
    if (inet_pton(AF_INET, ip.c_str(), &dst.sin_addr) != 1) return false;
#if defined(_WIN32)
    const int r = ::sendto(static_cast<SOCKET>(sock_), reinterpret_cast<const char *>(&pkt),
                           static_cast<int>(sizeof(BdwsPacket)), 0,
                           reinterpret_cast<const sockaddr *>(&dst), sizeof(dst));
#else
    const ssize_t r = ::sendto(static_cast<int>(sock_), &pkt, sizeof(BdwsPacket), 0,
                               reinterpret_cast<const sockaddr *>(&dst), sizeof(dst));
#endif
    return static_cast<intptr_t>(r) == static_cast<intptr_t>(sizeof(BdwsPacket));
}

void ConsoleClusterNode::broadcast_packet(const BdwsPacket &pkt) {
    std::vector<PeerEndpoint> snap;
    {
        std::lock_guard<std::mutex> lk(state_m_);
        snap = peers_;
    }
    for (const auto &p : snap) {
        (void)send_packet_to(pkt, p.ip, p.port);
    }
}

void ConsoleClusterNode::set_on_air(bool on) noexcept {
    on_air_.store(on, std::memory_order_release);
}

void ConsoleClusterNode::apply_param_to_state(uint32_t ch, ParamKind kind, float value,
                                              uint32_t aux, uint64_t rev, bool touched) {
    if (kind == ParamKind::Snapshot) {
        active_snapshot_.store(aux, std::memory_order_relaxed);
        return;
    }
    if (ch >= kMaxClusterChans) return;
    std::lock_guard<std::mutex> lk(state_m_);
    ClusterChannelState &cs = ch_state_[ch];
    if (rev > 0u && rev < cs.param_rev) return;
    if (rev > cs.param_rev) cs.param_rev = rev;
    cs.touched = touched;
    switch (kind) {
    case ParamKind::FaderDb:  cs.fader_db = value; break;
    case ParamKind::Mute:     cs.mute = (value >= 0.5f); break;
    case ParamKind::EqGain0:  cs.eq_gain0_db = value; break;
    case ParamKind::ChainFxN: cs.chain_fx_n = aux; break;
    case ParamKind::Pan:      cs.pan = value; break;
    default: break;
    }
}

void ConsoleClusterNode::publish_param_delta(uint32_t ch, ParamKind kind, float value, uint32_t aux, bool touched) {
    const uint64_t rev = state_rev_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
    apply_param_to_state(ch, kind, value, aux, rev, touched);
    if (!running_.load(std::memory_order_acquire) || !active_primary_.load(std::memory_order_acquire)) return;

    BdwsPacket pkt{};
    pkt.magic          = kBdwsMagic;
    pkt.msg_type       = static_cast<uint8_t>(BdwsMsgType::ParamDelta);
    pkt.param_kind     = static_cast<uint8_t>(kind);
    pkt.channel        = static_cast<uint16_t>(ch);
    pkt.cluster_id     = cfg_.cluster_id;
    pkt.sender_node_id = cfg_.node_id;
    pkt.leader_term_64 = leader_term_.load(std::memory_order_acquire);
    pkt.seq_nonce_64   = tx_seq_.fetch_add(1u, std::memory_order_relaxed) + 1u;
    pkt.state_rev_64   = rev;
    pkt.flags          = (on_air_.load(std::memory_order_acquire) ? kFlagOnAir : 0u) |
                         (touched ? kFlagTouch : 0u) | kFlagActivePrimary;
    pkt.value_f32      = value;
    pkt.aux_u32        = aux;
    sign_packet(pkt, cfg_.cluster_key);
    broadcast_packet(pkt);
}

void ConsoleClusterNode::promote_to_active_primary(bool is_failover, double elapsed_ms) {
    leader_term_.fetch_add(1u, std::memory_order_acq_rel);
    active_primary_.store(true, std::memory_order_release);
    if (is_failover) {
        failover_cnt_.fetch_add(1u, std::memory_order_relaxed);
        last_failover_ms_.store(elapsed_ms, std::memory_order_relaxed);
    }
}

void ConsoleClusterNode::demote_to_failsafe_standby(uint64_t higher_term) {
    leader_term_.store(higher_term, std::memory_order_release);
    if (active_primary_.exchange(false, std::memory_order_acq_rel)) {
        fenced_cnt_.fetch_add(1u, std::memory_order_relaxed);
    }
    mode_.store(static_cast<uint8_t>(OperatingMode::Failsafe), std::memory_order_release);
}

bool ConsoleClusterNode::trigger_manual_takeover() {
    if (operating_mode() != OperatingMode::Failsafe) return false;
    promote_to_active_primary(true, 0.0);
    return true;
}

void ConsoleClusterNode::register_remote_scope(const OperatorScope &scope) {
    std::lock_guard<std::mutex> lk(state_m_);
    remote_scopes_[scope.operator_node_id] = scope;
}

void ConsoleClusterNode::set_local_remote_scope(const OperatorScope &scope) {
    std::lock_guard<std::mutex> lk(state_m_);
    local_remote_scope_ = scope;
}

bool ConsoleClusterNode::send_remote_param(uint32_t ch, ParamKind kind, float value, bool touched) {
    if (operating_mode() != OperatingMode::Remote) return false;
    {
        std::lock_guard<std::mutex> lk(state_m_);
        if (kind != ParamKind::Snapshot && kind != ParamKind::CuePlay &&
            !local_remote_scope_.allows_channel(ch)) {
            rx_rej_scope_.fetch_add(1u, std::memory_order_relaxed);
            return false;
        }
        if ((kind == ParamKind::Snapshot || kind == ParamKind::CuePlay) &&
            !local_remote_scope_.allow_snapshot_cue_trigger) {
            rx_rej_scope_.fetch_add(1u, std::memory_order_relaxed);
            return false;
        }
    }
    BdwsPacket pkt{};
    pkt.magic          = kBdwsMagic;
    pkt.msg_type       = static_cast<uint8_t>(BdwsMsgType::RemoteCmd);
    pkt.param_kind     = static_cast<uint8_t>(kind);
    pkt.channel        = static_cast<uint16_t>(ch);
    pkt.cluster_id     = cfg_.cluster_id;
    pkt.sender_node_id = cfg_.node_id;
    pkt.leader_term_64 = leader_term_.load(std::memory_order_acquire);
    pkt.seq_nonce_64   = tx_seq_.fetch_add(1u, std::memory_order_relaxed) + 1u;
    pkt.state_rev_64   = state_rev_.fetch_add(1u, std::memory_order_relaxed) + 1u;
    pkt.flags          = touched ? kFlagTouch : 0u;
    pkt.value_f32      = value;
    sign_packet(pkt, cfg_.cluster_key);
    broadcast_packet(pkt);
    return true;
}

bool ConsoleClusterNode::push_show_to_primary(uint32_t target_snapshot, float ch0_fader_db, uint32_t timeout_ms) {
    if (operating_mode() != OperatingMode::Prep || !running_.load(std::memory_order_acquire)) return false;
    const uint64_t seq = tx_seq_.fetch_add(1u, std::memory_order_relaxed) + 1u;
    last_ack_seq_.store(0u, std::memory_order_release);
    last_ack_accepted_.store(false, std::memory_order_release);

    BdwsPacket pkt{};
    pkt.magic          = kBdwsMagic;
    pkt.msg_type       = static_cast<uint8_t>(BdwsMsgType::PrepPushShow);
    pkt.param_kind     = static_cast<uint8_t>(ParamKind::FaderDb);
    pkt.channel        = 0u;
    pkt.cluster_id     = cfg_.cluster_id;
    pkt.sender_node_id = cfg_.node_id;
    pkt.leader_term_64 = leader_term_.load(std::memory_order_acquire);
    pkt.seq_nonce_64   = seq;
    pkt.state_rev_64   = state_rev_.fetch_add(1u, std::memory_order_relaxed) + 1u;
    pkt.value_f32      = ch0_fader_db;
    pkt.aux_u32        = target_snapshot;
    sign_packet(pkt, cfg_.cluster_key);
    broadcast_packet(pkt);

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (last_ack_seq_.load(std::memory_order_acquire) == seq) {
            return last_ack_accepted_.load(std::memory_order_acquire);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

bool ConsoleClusterNode::process_incoming_packet(const BdwsPacket &pkt, const std::string &src_ip, uint16_t src_port) {
    if (!verify_packet(pkt, cfg_.cluster_key) || pkt.cluster_id != cfg_.cluster_id) {
        rx_rej_hmac_.fetch_add(1u, std::memory_order_relaxed);
        return false;
    }
    if (pkt.sender_node_id == cfg_.node_id) return false;

    /* Anti-replay window per sender_node_id */
    {
        std::lock_guard<std::mutex> lk(state_m_);
        auto it = last_seq_by_node_.find(pkt.sender_node_id);
        if (it != last_seq_by_node_.end() && pkt.seq_nonce_64 <= it->second) {
            rx_rej_replay_.fetch_add(1u, std::memory_order_relaxed);
            return false;
        }
        last_seq_by_node_[pkt.sender_node_id] = pkt.seq_nonce_64;
    }

    rx_valid_.fetch_add(1u, std::memory_order_relaxed);
    const auto type = static_cast<BdwsMsgType>(pkt.msg_type);
    const uint64_t my_term = leader_term_.load(std::memory_order_acquire);

    if (type == BdwsMsgType::Heartbeat) {
        if (pkt.leader_term_64 < my_term) return false; /* stale leader */

        /* Anti-Split-Brain Fencing: if an old Primary sees a strictly higher term, immediately fence itself! */
        if (pkt.leader_term_64 > my_term) {
            if (active_primary_.load(std::memory_order_acquire)) {
                demote_to_failsafe_standby(pkt.leader_term_64);
            } else {
                leader_term_.store(pkt.leader_term_64, std::memory_order_release);
            }
        }
        last_peer_hb_ns_.store(steady_now_ns(), std::memory_order_relaxed);
        peer_alive_.store(true, std::memory_order_relaxed);

        /* Cluster-wide ON AIR lock propagation from active Primary */
        if ((pkt.flags & kFlagActivePrimary) != 0u && !active_primary_.load(std::memory_order_acquire)) {
            on_air_.store((pkt.flags & kFlagOnAir) != 0u, std::memory_order_release);
            active_snapshot_.store(pkt.aux_u32, std::memory_order_relaxed);
        }
        return true;
    }

    if (type == BdwsMsgType::ParamDelta || type == BdwsMsgType::FullStateSync) {
        if (pkt.leader_term_64 < my_term) return false;
        if (!active_primary_.load(std::memory_order_acquire)) {
            apply_param_to_state(pkt.channel, static_cast<ParamKind>(pkt.param_kind),
                                 pkt.value_f32, pkt.aux_u32, pkt.state_rev_64,
                                 (pkt.flags & kFlagTouch) != 0u);
            state_rev_.store(pkt.state_rev_64, std::memory_order_release);
        }
        return true;
    }

    if (type == BdwsMsgType::RemoteCmd && active_primary_.load(std::memory_order_acquire)) {
        bool allowed = false;
        {
            std::lock_guard<std::mutex> lk(state_m_);
            auto it = remote_scopes_.find(pkt.sender_node_id);
            if (it != remote_scopes_.end()) {
                const auto pk = static_cast<ParamKind>(pkt.param_kind);
                allowed = (pk == ParamKind::Snapshot || pk == ParamKind::CuePlay)
                              ? it->second.allow_snapshot_cue_trigger
                              : it->second.allows_channel(pkt.channel);
            }
        }
        if (!allowed) {
            rx_rej_scope_.fetch_add(1u, std::memory_order_relaxed);
            return false;
        }
        publish_param_delta(pkt.channel, static_cast<ParamKind>(pkt.param_kind),
                            pkt.value_f32, pkt.aux_u32, (pkt.flags & kFlagTouch) != 0u);
        return true;
    }

    if (type == BdwsMsgType::PrepPushShow && active_primary_.load(std::memory_order_acquire)) {
        const bool blocked = on_air_.load(std::memory_order_acquire) || recording_.load(std::memory_order_acquire);
        if (!blocked) {
            publish_param_delta(0u, ParamKind::FaderDb, pkt.value_f32, 0u, false);
            active_snapshot_.store(pkt.aux_u32, std::memory_order_release);
        }
        BdwsPacket ack{};
        ack.magic          = kBdwsMagic;
        ack.msg_type       = static_cast<uint8_t>(BdwsMsgType::Ack);
        ack.cluster_id     = cfg_.cluster_id;
        ack.sender_node_id = cfg_.node_id;
        ack.leader_term_64 = leader_term_.load(std::memory_order_acquire);
        ack.seq_nonce_64   = tx_seq_.fetch_add(1u, std::memory_order_relaxed) + 1u;
        ack.state_rev_64   = pkt.seq_nonce_64; /* echo original request seq */
        ack.flags          = blocked ? 0u : kFlagAckAccepted;
        sign_packet(ack, cfg_.cluster_key);
        (void)send_packet_to(ack, src_ip, src_port);
        return !blocked;
    }

    if (type == BdwsMsgType::Ack) {
        last_ack_accepted_.store((pkt.flags & kFlagAckAccepted) != 0u, std::memory_order_release);
        last_ack_seq_.store(pkt.state_rev_64, std::memory_order_release);
        return true;
    }

    return true;
}

void ConsoleClusterNode::net_thread_main() {
    auto next_hb = std::chrono::steady_clock::now();
    const int64_t failover_ns = static_cast<int64_t>(cfg_.heartbeat_interval_ms) *
                                static_cast<int64_t>(cfg_.failover_miss_count) * 1000000LL;

    while (!quit_.load(std::memory_order_acquire)) {
        /* 1. Drain incoming UDP packets */
        for (int burst = 0; burst < 32; ++burst) {
            BdwsPacket pkt{};
            sockaddr_in src{};
#if defined(_WIN32)
            int slen = sizeof(src);
            const int n = ::recvfrom(static_cast<SOCKET>(sock_), reinterpret_cast<char *>(&pkt),
                                     static_cast<int>(sizeof(BdwsPacket)), 0,
                                     reinterpret_cast<sockaddr *>(&src), &slen);
#else
            socklen_t slen = sizeof(src);
            const ssize_t n = ::recvfrom(static_cast<int>(sock_), &pkt, sizeof(BdwsPacket), 0,
                                         reinterpret_cast<sockaddr *>(&src), &slen);
#endif
            if (static_cast<intptr_t>(n) != static_cast<intptr_t>(sizeof(BdwsPacket))) break;
            char ip_buf[64]{};
            (void)inet_ntop(AF_INET, &src.sin_addr, ip_buf, sizeof(ip_buf));
            (void)process_incoming_packet(pkt, ip_buf, ntohs(src.sin_port));
        }

        const auto now = std::chrono::steady_clock::now();
        const int64_t now_ns = steady_now_ns();

        /* 2. Active Primary sends periodic HEARTBEAT */
        if (active_primary_.load(std::memory_order_acquire) && !hb_tx_paused_.load(std::memory_order_acquire) &&
            now >= next_hb) {
            BdwsPacket hb{};
            hb.magic          = kBdwsMagic;
            hb.msg_type       = static_cast<uint8_t>(BdwsMsgType::Heartbeat);
            hb.cluster_id     = cfg_.cluster_id;
            hb.sender_node_id = cfg_.node_id;
            hb.leader_term_64 = leader_term_.load(std::memory_order_acquire);
            hb.seq_nonce_64   = tx_seq_.fetch_add(1u, std::memory_order_relaxed) + 1u;
            hb.state_rev_64   = state_rev_.load(std::memory_order_acquire);
            hb.flags          = kFlagActivePrimary |
                                (on_air_.load(std::memory_order_acquire) ? kFlagOnAir : 0u) |
                                (recording_.load(std::memory_order_acquire) ? kFlagRecording : 0u);
            hb.aux_u32        = active_snapshot_.load(std::memory_order_relaxed);
            sign_packet(hb, cfg_.cluster_key);
            broadcast_packet(hb);
            next_hb = now + std::chrono::milliseconds(cfg_.heartbeat_interval_ms);
        }

        /* 3. Failsafe Standby watches Primary Heartbeat -> Automatic Failover on timeout */
        if (operating_mode() == OperatingMode::Failsafe && !active_primary_.load(std::memory_order_acquire) &&
            peer_alive_.load(std::memory_order_relaxed)) {
            const int64_t dt_ns = now_ns - last_peer_hb_ns_.load(std::memory_order_relaxed);
            if (dt_ns >= failover_ns) {
                peer_alive_.store(false, std::memory_order_relaxed);
                promote_to_active_primary(true, static_cast<double>(dt_ns) * 1e-6);
                next_hb = now; /* immediately broadcast new leader_term_64 */
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

void ConsoleClusterNode::process_tx_gate_rt(float *pgm_l, float *pgm_r, uint32_t frames) noexcept {
    const float tgt = active_primary_.load(std::memory_order_acquire) ? 1.0f : 0.0f;
    for (uint32_t i = 0u; i < frames; ++i) {
        if (tx_gate_cur_ < tgt) tx_gate_cur_ = std::min(tgt, tx_gate_cur_ + tx_ramp_step_);
        else if (tx_gate_cur_ > tgt) tx_gate_cur_ = std::max(tgt, tx_gate_cur_ - tx_ramp_step_);
        const float g = 0.5f - 0.5f * std::cos(kPi * tx_gate_cur_);
        if (pgm_l != nullptr) pgm_l[i] *= g;
        if (pgm_r != nullptr) pgm_r[i] *= g;
    }
}

ClusterChannelState ConsoleClusterNode::channel_state(uint32_t ch) const {
    if (ch >= kMaxClusterChans) return ClusterChannelState{};
    std::lock_guard<std::mutex> lk(state_m_);
    return ch_state_[ch];
}

void ConsoleClusterNode::set_local_channel_fader(uint32_t ch, float db) {
    if (ch >= kMaxClusterChans) return;
    std::lock_guard<std::mutex> lk(state_m_);
    ch_state_[ch].fader_db = db;
}

ClusterStatus ConsoleClusterNode::status() const {
    ClusterStatus st{};
    st.mode               = operating_mode();
    st.active_primary     = active_primary_.load(std::memory_order_acquire);
    st.running            = running_.load(std::memory_order_acquire);
    st.cluster_on_air     = on_air_.load(std::memory_order_acquire);
    st.peer_alive         = peer_alive_.load(std::memory_order_relaxed);
    st.leader_term        = leader_term_.load(std::memory_order_acquire);
    st.state_rev          = state_rev_.load(std::memory_order_acquire);
    st.active_snapshot    = active_snapshot_.load(std::memory_order_relaxed);
    st.rx_valid_pkts      = rx_valid_.load(std::memory_order_relaxed);
    st.rx_rejected_hmac   = rx_rej_hmac_.load(std::memory_order_relaxed);
    st.rx_rejected_replay = rx_rej_replay_.load(std::memory_order_relaxed);
    st.rx_rejected_scope  = rx_rej_scope_.load(std::memory_order_relaxed);
    st.failover_count     = failover_cnt_.load(std::memory_order_relaxed);
    st.fenced_count       = fenced_cnt_.load(std::memory_order_relaxed);
    st.last_failover_ms   = last_failover_ms_.load(std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lk(state_m_);
        st.remote_ops_count = static_cast<uint32_t>(remote_scopes_.size());
    }
    return st;
}

} /* namespace daw::cluster */
