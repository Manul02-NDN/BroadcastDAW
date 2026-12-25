/*
 * BroadcastDAW v5.0.0 — External Control Surface Hub:
 *   1) MCU (Mackie Control Universal + up to 3x MCU XT = 32 motorized faders, 14-bit Pitch Bend,
 *      Fader Touch lock, V-Pots, 2x56 SysEx LCD Scribble Strips, Banking, Fader Flip & VCA Spill)
 *   2) Bidirectional OSC over UDP (pure MIT parser/serializer + /bdaw/subscribe telemetry)
 *   3) Embedded Tablet Web Remote HTTP/JSON server (0 external CDNs, LanVid Studio Neutral Grey)
 *   4) Dual / Multi-Surface Operation (independent navigation focus per surface: Desktop/MCU/OSC/Tablet)
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 *
 * Strictly non-RT network/MIDI thread + lock-free parameter state (0 RT heap allocations).
 */
#ifndef DAW_SURFACE_HUB_HPP
#define DAW_SURFACE_HUB_HPP

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace daw::control {

constexpr uint32_t kSurfaceMaxChans  = 256u;
constexpr uint32_t kMcuMaxUnits      = 4u; /* Main MCU + 3x MCU XT = 32 motorized faders */
constexpr uint32_t kMcuFadersPerUnit = 8u;
constexpr uint32_t kMcuTotalFaders   = kMcuMaxUnits * kMcuFadersPerUnit;

enum class SurfaceKind : uint8_t {
    Desktop = 0,
    Mcu     = 1,
    Osc     = 2,
    Tablet  = 3
};

/* Independent per-surface navigation context (Dual / Multi-Surface Operation!) */
struct SurfaceNavContext {
    uint32_t selected_channel = 0u;
    uint32_t bank_offset      = 0u;
    bool     flip_active      = false;
    uint8_t  flip_target_aux  = 0u;
    bool     spill_active     = false;
    uint8_t  spill_vca_id     = 0u;
};

struct SurfaceChannelParam {
    std::atomic<float>   fader_db{0.0f};
    std::atomic<bool>    mute{false};
    std::atomic<bool>    solo{false};
    std::atomic<float>   pan{0.0f};
    std::atomic<float>   trim_db{0.0f};
    std::atomic<bool>    ab_use_b{false};
    std::atomic<float>   aux0_db{-12.0f};
    std::atomic<bool>    fader_touched{false};
};

struct SurfaceHubConfig {
    uint16_t    osc_udp_port    = 0u; /* 0 = ephemeral for tests, or e.g. 9000 */
    uint16_t    tablet_http_port= 0u; /* 0 = ephemeral for tests, or e.g. 8095 */
    std::string bind_ip         = "127.0.0.1";
    std::string tablet_pin;           /* optional PIN / Bearer token */
};

class SurfaceHub {
public:
    SurfaceHub();
    ~SurfaceHub();

    SurfaceHub(const SurfaceHub &) = delete;
    SurfaceHub &operator=(const SurfaceHub &) = delete;

    bool start(const SurfaceHubConfig &cfg);
    void stop();
    bool running() const noexcept { return running_.load(std::memory_order_acquire); }
    uint16_t osc_bound_port() const noexcept { return osc_port_.load(std::memory_order_acquire); }
    uint16_t tablet_bound_port() const noexcept { return http_port_.load(std::memory_order_acquire); }

    /* Dual Operation: independent navigation contexts */
    void set_surface_nav(SurfaceKind kind, const SurfaceNavContext &nav);
    SurfaceNavContext surface_nav(SurfaceKind kind) const;

    /* Lock-free channel parameter access (RT-safe) */
    SurfaceChannelParam &channel(uint32_t ch) noexcept { return ch_[ch % kSurfaceMaxChans]; }
    const SurfaceChannelParam &channel(uint32_t ch) const noexcept { return ch_[ch % kSurfaceMaxChans]; }

    /* ---- 1. MCU Protocol (Mackie Control Universal) ---- */
    /* Process incoming 3-byte MIDI message from MCU / MCU XT unit (unit 0..3) */
    bool process_mcu_midi_in(uint32_t unit, uint8_t b0, uint8_t b1, uint8_t b2);

    /* Generate 2x56 SysEx LCD Scribble Strip packet for MCU unit */
    std::vector<uint8_t> build_mcu_scribble_sysex(uint32_t unit, const std::array<std::string, 8> &names) const;

    /* Build outgoing 14-bit Pitch Bend motor feedback (returns false if fader_touched == true!) */
    bool build_mcu_fader_feedback(uint32_t unit, uint32_t strip0_7, uint8_t out_midi[3]) const;

    /* ---- 2. Pure MIT OSC Parser / Serializer ---- */
    static std::vector<uint8_t> encode_osc_float(const std::string &addr, float val);
    static std::vector<uint8_t> encode_osc_int(const std::string &addr, int32_t val);
    static bool decode_osc_message(const uint8_t *data, size_t len,
                                   std::string &addr_out, float &fval_out, int32_t &ival_out, bool &is_int_out);

    bool handle_osc_packet(const uint8_t *data, size_t len, const std::string &src_ip, uint16_t src_port);

    /* ---- 3. Embedded Tablet Web Remote HTML / JSON ---- */
    std::string render_tablet_html() const;
    std::string handle_tablet_http_request(const std::string &req);

    /* Telemetry counters */
    uint64_t mcu_rx_count() const noexcept { return mcu_rx_.load(std::memory_order_relaxed); }
    uint64_t osc_rx_count() const noexcept { return osc_rx_.load(std::memory_order_relaxed); }
    uint64_t tablet_rx_count() const noexcept { return tablet_rx_.load(std::memory_order_relaxed); }
    uint32_t last_snapshot_recalled() const noexcept { return last_snap_.load(std::memory_order_relaxed); }
    uint32_t last_cue_triggered() const noexcept { return last_cue_.load(std::memory_order_relaxed); }

private:
    void net_loop();

    SurfaceHubConfig cfg_{};
    std::atomic<bool> running_{false};
    std::atomic<bool> quit_{false};
    std::atomic<uint16_t> osc_port_{0u};
    std::atomic<uint16_t> http_port_{0u};

    intptr_t osc_sock_  = -1;
    intptr_t http_sock_ = -1;
    std::thread net_th_;

    std::vector<SurfaceChannelParam> ch_;
    mutable std::mutex nav_m_;
    std::array<SurfaceNavContext, 4> nav_{};

    std::atomic<uint64_t> mcu_rx_{0u};
    std::atomic<uint64_t> osc_rx_{0u};
    std::atomic<uint64_t> tablet_rx_{0u};
    std::atomic<uint32_t> last_snap_{0u};
    std::atomic<uint32_t> last_cue_{0u};
};

} /* namespace daw::control */
#endif /* DAW_SURFACE_HUB_HPP */
