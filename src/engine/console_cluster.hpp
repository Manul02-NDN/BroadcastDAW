/*
 * BroadcastDAW v4.8.0 — Cluster State Synchronization Protocol (BDWS1 + HMAC-SHA256-64)
 *                       & 4 Operating Modes: Primary, Failsafe (1+1 Hot-Standby + Anti-Split-Brain),
 *                       Remote (Multi-Operator Scope + Isolated Solo) & Prep (Offline + Push Show)
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 *
 * Strictly Hard-RT safe: all UDP networking runs on a dedicated non-RT background thread;
 * the RT audio callback only reads lock-free atomics and applies a 5 ms click-free cosine TX gate (rt_alloc == 0).
 */
#ifndef DAW_CONSOLE_CLUSTER_HPP
#define DAW_CONSOLE_CLUSTER_HPP

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace daw::cluster {

constexpr uint32_t kBdwsMagic        = 0x31574442u; /* "BDW1" */
constexpr uint32_t kMaxClusterChans  = 256u;
constexpr uint32_t kMaxRemoteOps     = 8u;

enum class OperatingMode : uint8_t {
    Primary  = 0, /* Active broadcast processor */
    Failsafe = 1, /* 1+1 Hot-Standby (Shadow Muted until Failover/Takeover) */
    Remote   = 2, /* Multi-operator remote control with Scope & Isolated local Solo */
    Prep     = 3  /* Offline show preparation + guarded Push/Merge to Primary */
};

const char *operating_mode_name(OperatingMode m) noexcept;

enum class BdwsMsgType : uint8_t {
    Heartbeat     = 1,
    ParamDelta    = 2,
    FullStateSync = 3,
    RemoteCmd     = 4,
    PrepPushShow  = 5,
    Ack           = 6
};

enum BdwsFlags : uint32_t {
    kFlagOnAir         = 1u << 0,
    kFlagRecording     = 1u << 1,
    kFlagActivePrimary = 1u << 2,
    kFlagTouch         = 1u << 3,
    kFlagAckAccepted   = 1u << 4
};

enum class ParamKind : uint8_t {
    FaderDb   = 0,
    Mute      = 1,
    EqGain0   = 2,
    ChainFxN  = 3,
    Pan       = 4,
    Snapshot  = 5,
    CuePlay   = 6
};

struct OperatorScope {
    uint32_t                operator_node_id = 0u;
    std::array<uint64_t, 4> assigned_channel_mask{}; /* 256-bit channel mask */
    uint16_t                assigned_sub_mask = 0u;
    uint16_t                assigned_vca_mask = 0u;
    bool                    allow_snapshot_cue_trigger = false;

    bool allows_channel(uint32_t ch) const noexcept {
        if (ch >= 256u) return false;
        return (assigned_channel_mask[ch / 64u] & (1ull << (ch % 64u))) != 0u;
    }
};

struct ClusterConfig {
    uint32_t    cluster_id            = 1u;
    uint32_t    node_id               = 1u;
    std::string bind_ip               = "127.0.0.1";
    uint16_t    bind_port             = 0u;   /* 0 = OS ephemeral port or explicit port */
    std::string peer_ip               = "127.0.0.1";
    uint16_t    peer_port             = 0u;
    std::string cluster_key           = "chrono-bdws1-default-key";
    uint32_t    heartbeat_interval_ms = 50u;  /* 10..500 ms */
    uint32_t    failover_miss_count   = 3u;   /* default 3 x 50 ms = 150 ms */
};

struct ClusterChannelState {
    float    fader_db    = 0.0f;
    bool     mute        = false;
    float    eq_gain0_db = 0.0f;
    uint32_t chain_fx_n  = 0u;
    float    pan         = 0.0f;
    uint64_t param_rev   = 0u;
    bool     touched     = false;
};

#pragma pack(push, 1)
struct BdwsPacket {
    uint32_t magic;
    uint8_t  msg_type;
    uint8_t  param_kind;
    uint16_t channel;
    uint32_t cluster_id;
    uint32_t sender_node_id;
    uint64_t leader_term_64;
    uint64_t seq_nonce_64;
    uint64_t state_rev_64;
    uint32_t flags;
    float    value_f32;
    uint32_t aux_u32;
    uint8_t  hmac8[8];
};
#pragma pack(pop)

struct ClusterStatus {
    OperatingMode mode              = OperatingMode::Primary;
    bool          active_primary    = true;
    bool          running           = false;
    bool          cluster_on_air    = false;
    bool          peer_alive        = false;
    uint64_t      leader_term       = 1u;
    uint64_t      state_rev         = 0u;
    uint32_t      active_snapshot   = 0u;
    uint32_t      remote_ops_count  = 0u;
    uint64_t      rx_valid_pkts     = 0u;
    uint64_t      rx_rejected_hmac  = 0u;
    uint64_t      rx_rejected_replay= 0u;
    uint64_t      rx_rejected_scope = 0u;
    uint64_t      failover_count    = 0u;
    uint64_t      fenced_count      = 0u;
    double        last_failover_ms  = 0.0;
};

class ConsoleClusterNode {
public:
    ConsoleClusterNode();
    ~ConsoleClusterNode();

    ConsoleClusterNode(const ConsoleClusterNode &) = delete;
    ConsoleClusterNode &operator=(const ConsoleClusterNode &) = delete;

    void prepare_rt(uint32_t sample_rate) noexcept;

    /* Operating Mode management (blocked while active Primary & ON AIR == true) */
    bool set_operating_mode(OperatingMode mode);
    OperatingMode operating_mode() const noexcept { return static_cast<OperatingMode>(mode_.load(std::memory_order_acquire)); }
    bool is_active_primary() const noexcept { return active_primary_.load(std::memory_order_acquire); }

    /* Start / stop non-RT UDP sync engine */
    bool start(const ClusterConfig &cfg);
    void stop();
    bool running() const noexcept { return running_.load(std::memory_order_acquire); }
    uint16_t bound_port() const noexcept { return bound_port_.load(std::memory_order_acquire); }

    /* Add/update peer destination (supports multiple peers: Failsafe + Remote ops) */
    void add_peer(const std::string &ip, uint16_t port);
    void set_heartbeat_tx_paused(bool paused) noexcept { hb_tx_paused_.store(paused, std::memory_order_release); }

    /* Cluster ON AIR & Recording state */
    void set_on_air(bool on) noexcept;
    bool cluster_on_air() const noexcept { return on_air_.load(std::memory_order_acquire); }
    void set_recording(bool rec) noexcept { recording_.store(rec, std::memory_order_release); }

    /* Primary -> Failsafe/Remote parameter delta broadcast */
    void publish_param_delta(uint32_t ch, ParamKind kind, float value, uint32_t aux = 0u, bool touched = false);

    /* Failsafe: Manual Takeover (increments leader_term_64++ & opens 5 ms TX fade) */
    bool trigger_manual_takeover();

    /* Remote Operator Scope registration (on Primary) & command sending (on Remote) */
    void register_remote_scope(const OperatorScope &scope);
    void set_local_remote_scope(const OperatorScope &scope);
    bool send_remote_param(uint32_t ch, ParamKind kind, float value, bool touched = false);

    /* Prep Mode: Push / Merge prepared show to Primary (HARD-BLOCKED if Primary is ON AIR or Recording!) */
    bool push_show_to_primary(uint32_t target_snapshot, float ch0_fader_db, uint32_t timeout_ms = 500u);

    /* Packet signing & verification (public for unit/security tests) */
    static void sign_packet(BdwsPacket &pkt, const std::string &key);
    static bool verify_packet(const BdwsPacket &pkt, const std::string &key);

    /* Test helper: inject raw UDP packet directly into RX path */
    bool process_incoming_packet(const BdwsPacket &pkt, const std::string &src_ip, uint16_t src_port);

    /*
     * Hard-RT Zero-Allocation TX Output Gate (5 ms raised-cosine fade):
     *   - Primary (active): gate = 1.0 (full broadcast output).
     *   - Failsafe Standby / Remote / Prep: gate = 0.0 (Shadow Muted, 0.0 impact on Main PGM!).
     *   - On Failover / Takeover: smoothly ramps 0.0 -> 1.0 over 5 ms (0 clicks, rt_alloc == 0).
     *   - On Anti-Split-Brain Fencing: smoothly ramps 1.0 -> 0.0 over 5 ms.
     */
    void process_tx_gate_rt(float *pgm_l, float *pgm_r, uint32_t frames) noexcept;
    float current_tx_gate_gain() const noexcept { return tx_gate_cur_; }

    /* Synchronized channel state access */
    ClusterChannelState channel_state(uint32_t ch) const;
    void set_local_channel_fader(uint32_t ch, float db);
    ClusterStatus status() const;

private:
    void net_thread_main();
    bool send_packet_to(const BdwsPacket &pkt, const std::string &ip, uint16_t port);
    void broadcast_packet(const BdwsPacket &pkt);
    void apply_param_to_state(uint32_t ch, ParamKind kind, float value, uint32_t aux, uint64_t rev, bool touched);
    void promote_to_active_primary(bool is_failover, double elapsed_ms);
    void demote_to_failsafe_standby(uint64_t higher_term);

    struct PeerEndpoint {
        std::string ip;
        uint16_t    port = 0u;
    };

    ClusterConfig cfg_{};
    std::atomic<uint8_t>  mode_{static_cast<uint8_t>(OperatingMode::Primary)};
    std::atomic<bool>     active_primary_{true};
    std::atomic<bool>     running_{false};
    std::atomic<bool>     quit_{false};
    std::atomic<bool>     hb_tx_paused_{false};
    std::atomic<bool>     on_air_{false};
    std::atomic<bool>     recording_{false};
    std::atomic<uint16_t> bound_port_{0u};

    std::atomic<uint64_t> leader_term_{1u};
    std::atomic<uint64_t> state_rev_{0u};
    std::atomic<uint64_t> tx_seq_{0u};
    std::atomic<uint32_t> active_snapshot_{0u};
    std::atomic<int64_t>  last_peer_hb_ns_{0};
    std::atomic<bool>     peer_alive_{false};

    std::atomic<uint64_t> rx_valid_{0u};
    std::atomic<uint64_t> rx_rej_hmac_{0u};
    std::atomic<uint64_t> rx_rej_replay_{0u};
    std::atomic<uint64_t> rx_rej_scope_{0u};
    std::atomic<uint64_t> failover_cnt_{0u};
    std::atomic<uint64_t> fenced_cnt_{0u};
    std::atomic<double>   last_failover_ms_{0.0};

    /* Prep Push Ack synchronization */
    std::atomic<uint64_t> last_ack_seq_{0u};
    std::atomic<bool>     last_ack_accepted_{false};

    /* RT 5 ms TX output gate state */
    uint32_t sr_ = 48000u;
    float    tx_ramp_step_ = 1.0f / 240.0f;
    float    tx_gate_cur_  = 1.0f;

    /* Socket handle */
    intptr_t sock_ = -1;
    std::thread net_th_;

    mutable std::mutex state_m_;
    std::vector<PeerEndpoint> peers_;
    std::array<ClusterChannelState, kMaxClusterChans> ch_state_{};
    std::unordered_map<uint32_t, uint64_t> last_seq_by_node_;
    std::unordered_map<uint32_t, OperatorScope> remote_scopes_;
    OperatorScope local_remote_scope_{};
};

} /* namespace daw::cluster */
#endif /* DAW_CONSOLE_CLUSTER_HPP */
