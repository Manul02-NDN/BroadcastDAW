/*
 * ChronoStageTandemClient — Native BroadcastDAW v4.4 Stagebox Tandem Engine (CSPL2 256-ch + HMAC-SHA256-64).
 *
 * Runs on a dedicated non-RT network control thread; communicates with the RT audio mixer strictly through
 * lock-free atomics and a 64-byte aligned SeqLock POD snapshot (0 heap allocations & 0 locks on the RT path).
 *
 * Features:
 *   - Automatic ChronoOS discovery via CLNK v2 UDP :50300 beacons (mode == 2 STAGEBOX_SERVER) or manual IP:Port.
 *   - Cryptographic verification of 1360-byte CSPL2 256-channel manifests (:50211) with HMAC-SHA256-64 + 64-nonce
 *     anti-replay window (rejecting forged, unsigned, or replayed packets).
 *   - 256-channel track name sync, stage preamp / +48V / Pad / Phase / TAP_POST_CLEAN / Clip / Hot-Spare B telemetry.
 *   - 256-channel Auto Gain Tracking (-Delta Preamp dB relative to Lock Reference Gains) fed to RT micro-ramps.
 *   - Signed HMAC-SHA256-64 outbound control commands: TAP_POST_CLEAN toggle & Engineer Tie-Line Talkback (STAGE TB).
 */
#ifndef DAW_CHRONO_STAGE_TANDEM_HPP
#define DAW_CHRONO_STAGE_TANDEM_HPP

#include "chrono/chrono_tandem.h"
#include "core/daw_core.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace daw::io {

struct StageTandemSnapshot {
    bool     enabled            = false;
    bool     online             = false;
    bool     hmac_required      = true;
    bool     auto_gain_tracking = true;
    bool     ref_locked         = false;
    bool     studio_tb_active   = false;
    bool     stage_tb_incoming  = false;
    bool     stage_cue_dim      = false;
    bool     stage_on_air       = false;
    uint8_t  active_scene_id    = 0u;
    uint16_t stagebox_port      = CHRONO_PORT_MANIFEST;
    uint16_t active_channels    = 256u;
    uint32_t sample_rate        = 48000u;
    uint64_t split_rev_64       = 0u;
    uint64_t rx_manifests       = 0u;
    uint64_t auth_rejected      = 0u;
    uint64_t tx_commands        = 0u;
    char     stagebox_ip[40]{};
    char     stagebox_name[32]{};
    uint64_t phantom_48v[4]{};
    uint64_t pad_on[4]{};
    uint64_t phase_inv[4]{};
    uint64_t tap_post_clean[4]{};
    uint64_t stage_muted[4]{};
    uint64_t hot_spare_b[4]{};
    uint64_t clip_alert[4]{};
    int16_t  analog_gain_db_x10[kMaxTracks]{};
    int16_t  ref_gain_db_x10[kMaxTracks]{};
    int16_t  comp_trim_db_x10[kMaxTracks]{};
    char     ch_names[kMaxTracks][16]{};

    bool has_48v(uint32_t ch) const noexcept { return ch < 256u && ((phantom_48v[ch >> 6u] >> (ch & 63u)) & 1ull) != 0ull; }
    bool has_pad(uint32_t ch) const noexcept { return ch < 256u && ((pad_on[ch >> 6u] >> (ch & 63u)) & 1ull) != 0ull; }
    bool has_phase(uint32_t ch) const noexcept { return ch < 256u && ((phase_inv[ch >> 6u] >> (ch & 63u)) & 1ull) != 0ull; }
    bool is_tap_post_clean(uint32_t ch) const noexcept { return ch < 256u && ((tap_post_clean[ch >> 6u] >> (ch & 63u)) & 1ull) != 0ull; }
    bool is_stage_muted(uint32_t ch) const noexcept { return ch < 256u && ((stage_muted[ch >> 6u] >> (ch & 63u)) & 1ull) != 0ull; }
    bool is_hot_spare_b(uint32_t ch) const noexcept { return ch < 256u && ((hot_spare_b[ch >> 6u] >> (ch & 63u)) & 1ull) != 0ull; }
    bool is_clipped(uint32_t ch) const noexcept { return ch < 256u && ((clip_alert[ch >> 6u] >> (ch & 63u)) & 1ull) != 0ull; }
};

class ChronoStageTandemClient {
public:
    ChronoStageTandemClient();
    ~ChronoStageTandemClient();
    ChronoStageTandemClient(const ChronoStageTandemClient &) = delete;
    ChronoStageTandemClient &operator=(const ChronoStageTandemClient &) = delete;

    bool start(const std::string &stagebox_ip = std::string(),
               uint16_t manifest_port = CHRONO_PORT_MANIFEST,
               uint16_t discovery_port = CHRONO_PORT_CLNK_DISC);
    void stop();
    bool running() const noexcept { return running_.load(std::memory_order_acquire); }

    void set_stagebox_target(const std::string &ip, uint16_t manifest_port = CHRONO_PORT_MANIFEST);
    void set_tandem_key(const uint8_t key32[CHRONO_TANDEM_KEY_BYTES]);
    bool set_tandem_key_hex(const std::string &hex64);
    void set_hmac_required(bool req) noexcept;
    bool hmac_required() const noexcept { return hmac_required_.load(std::memory_order_relaxed); }

    /* 256-Channel Preamp Auto Gain Tracking */
    void set_auto_gain_tracking(bool on) noexcept;
    bool auto_gain_tracking() const noexcept { return auto_gain_tracking_.load(std::memory_order_relaxed); }
    void lock_reference_gains() noexcept;
    uint32_t ref_lock_gen() const noexcept { return ref_lock_gen_.load(std::memory_order_relaxed); }

    /* RT-safe O(1) atomic read for audio thread (0 locks, 0 allocs!) */
    float rt_comp_db(uint32_t ch) const noexcept {
        return ch < kMaxTracks ? rt_comp_db_[ch].load(std::memory_order_relaxed) : 0.0f;
    }
    bool rt_stage_tb_incoming() const noexcept {
        return rt_stage_tb_in_.load(std::memory_order_relaxed);
    }

    /* Signed CSPL2 HMAC-SHA256-64 Outbound Control Commands (:50211) */
    bool send_set_tap_post_clean(uint16_t ch, bool post_clean);
    bool send_set_talkback(bool active);
    bool send_ping_subscribe();

    /* Lock-free SeqLock snapshot for UI & Status */
    StageTandemSnapshot snapshot() const noexcept;
    uint16_t local_bound_port() const noexcept { return local_port_.load(std::memory_order_acquire); }

private:
    void worker_loop(uint16_t disc_port);
    void recompute_rt_compensation() noexcept;
    void publish_snapshot_locked() noexcept;
    bool send_control_packet(uint8_t cmd_op, uint16_t channel, int16_t param_i16, uint32_t param_u32);

    std::atomic<bool>     running_{false};
    std::atomic<bool>     quit_{false};
    std::atomic<bool>     hmac_required_{true};
    std::atomic<bool>     auto_gain_tracking_{true};
    std::atomic<bool>     ref_locked_{false};
    std::atomic<bool>     studio_tb_active_{false};
    std::atomic<bool>     rt_stage_tb_in_{false};
    std::atomic<uint32_t> ref_lock_gen_{0u};
    std::atomic<uint16_t> local_port_{0u};
    std::atomic<uint64_t> nonce_gen_{1u};

    /* RT compensation targets (-Delta dB) read lock-free by Engine::rt_block() */
    alignas(64) std::array<std::atomic<float>, kMaxTracks> rt_comp_db_{};

    /* SeqLock snapshot for O(1) wait-free UI reads */
    alignas(64) mutable std::atomic<uint32_t> snap_seq_{0u};
    StageTandemSnapshot                       snap_buf_{};

    mutable std::mutex                 ctrl_m_;
    uint8_t                            key32_[CHRONO_TANDEM_KEY_BYTES]{};
    uint32_t                           target_ip_be_ = 0u;
    uint16_t                           target_port_  = CHRONO_PORT_MANIFEST;
    char                               target_ip_str_[40]{};
    char                               stagebox_name_[32]{};
    int64_t                            last_rx_ns_   = 0;
    int16_t                            rx_srv_comp_db_x10_[kMaxTracks]{};
    StageTandemSnapshot                state_{};
    chrono::tandem::AntiReplayWindow64 replay_{};

#if defined(_WIN32)
    uintptr_t sock_cspl_ = ~static_cast<uintptr_t>(0);
    uintptr_t sock_disc_ = ~static_cast<uintptr_t>(0);
#else
    int sock_cspl_ = -1;
    int sock_disc_ = -1;
#endif
    std::thread th_;
};

} /* namespace daw::io */
#endif
