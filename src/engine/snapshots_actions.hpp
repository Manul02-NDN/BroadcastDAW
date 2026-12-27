/*
 * BroadcastDAW v4.7.0 — 128-Scene Snapshots (0..5.0s Morphing + Partial Recall Scope + Recall Safe)
 *                       & 64-Slot Customizable Actions Macro Engine with GPI/O Tally (32 In / 32 Out)
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 *
 * Strictly Hard-RT safe: 0 heap allocations in RT morphing / GPO update, 0 mutexes.
 */
#ifndef DAW_SNAPSHOTS_ACTIONS_HPP
#define DAW_SNAPSHOTS_ACTIONS_HPP

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace daw::show {

constexpr uint32_t kMaxSnapshots       = 128u;
constexpr uint32_t kSnapChannels       = 256u;
constexpr uint32_t kSnapEqBands        = 6u;
constexpr uint32_t kSnapAuxSends       = 16u;
constexpr uint32_t kMaxActionMacros    = 64u;
constexpr uint32_t kMaxStepsPerMacro   = 8u;
constexpr uint32_t kGpioPins           = 32u;

/* ===================== 1. 2D Recall Scope & Console Snapshot State ===================== */

enum RecallScopeBits : uint32_t {
    kScopeInput     = 1u << 0,
    kScopeEq        = 1u << 1,
    kScopeDynamics  = 1u << 2,
    kScopeChainFx   = 1u << 3,
    kScopeFaderMute = 1u << 4,
    kScopePanFormat = 1u << 5,
    kScopeSends     = 1u << 6,
    kScopeRouting   = 1u << 7,
    kScopeAfv       = 1u << 8,
    kScopeAll       = 0x1FFu
};

struct ChannelSnapState {
    float    trim_db   = 0.0f;
    float    fader_db  = 0.0f;
    bool     mute      = false;
    float    pan       = 0.0f;
    uint8_t  bus_fmt   = 1u; /* Stereo */
    bool     comp_on   = false;
    float    comp_thr  = -18.0f;
    uint8_t  fx_count  = 0u;
    uint8_t  main_mask = 1u;
    bool     afv_on    = false;
    uint64_t afv_cam_mask = 0u;
    std::array<float, kSnapEqBands>  eq_gain_db{};
    std::array<float, kSnapEqBands>  eq_freq_hz{ 80.0f, 200.0f, 600.0f, 1800.0f, 5000.0f, 12000.0f };
    std::array<float, kSnapAuxSends> aux_db{};
};

struct ConsoleSnapshot {
    bool        used     = false;
    std::string name;
    float       glide_ms = 0.0f; /* 0..5000 ms default morph time */
    std::array<ChannelSnapState, kSnapChannels> ch{};
};

class SnapshotManager {
public:
    SnapshotManager();

    void prepare(uint32_t sample_rate) noexcept;
    void reset() noexcept;

    /* Live console state reference (modified smoothly by RT morpher) */
    ConsoleSnapshot &live_state() noexcept { return live_; }
    const ConsoleSnapshot &live_state() const noexcept { return live_; }

    /* Recall Scope & per-channel Recall Safe */
    void set_recall_scope(uint32_t mask) noexcept { scope_mask_.store(mask, std::memory_order_release); }
    uint32_t recall_scope() const noexcept { return scope_mask_.load(std::memory_order_acquire); }

    void set_channel_recall_safe(uint32_t ch, bool safe) noexcept;
    bool channel_recall_safe(uint32_t ch) const noexcept;

    /* Store / Update / Rename / Recall (Prev / Next / Selected) */
    bool store_snapshot(uint32_t idx, const std::string &name, float default_glide_ms = 0.0f);
    bool rename_snapshot(uint32_t idx, const std::string &name);
    bool recall_snapshot(uint32_t idx, float override_glide_ms = -1.0f);
    bool recall_prev();
    bool recall_next();

    uint32_t active_index() const noexcept { return active_idx_.load(std::memory_order_relaxed); }
    bool     morph_active() const noexcept { return morph_active_.load(std::memory_order_relaxed); }
    const ConsoleSnapshot &snapshot(uint32_t idx) const;
    uint32_t used_count() const noexcept;

    /*
     * Hard-RT Zero-Allocation morphing step:
     *   - Advances morph by `frames` samples.
     *   - Linearly interpolates faders (dB), pan, Aux sends, and 6-band EQ in real time.
     *   - Channels with recall_safe == true or excluded by RecallScopeMask are NEVER modified (0.0 error).
     *   - Optional `out_ch0_fader_curve` (length >= frames) records sample-by-sample linear gain for ch `trace_ch`.
     */
    void process_morph_rt(uint32_t frames, uint32_t trace_ch = 0u, float *out_fader_lin_curve = nullptr) noexcept;

private:
    static float db_to_lin(float db) noexcept;
    void apply_instant(const ConsoleSnapshot &src, uint32_t scope) noexcept;

    uint32_t sr_ = 48000u;
    std::vector<ConsoleSnapshot> bank_; /* 128 heap-allocated scenes */
    ConsoleSnapshot live_{};
    ConsoleSnapshot morph_from_{};
    ConsoleSnapshot morph_to_{};
    uint32_t        morph_scope_ = kScopeAll;
    uint32_t        morph_total_samples_ = 0u;
    uint32_t        morph_pos_samples_   = 0u;

    std::atomic<uint32_t> scope_mask_{kScopeAll};
    std::atomic<uint32_t> active_idx_{0u};
    std::atomic<bool>     morph_active_{false};
    std::array<std::atomic<bool>, kSnapChannels> recall_safe_{};
};

/* ===================== 2. 64-Slot Customizable Actions & GPI/O (32 In / 32 Out) ===================== */

enum class ActionCmdKind : uint8_t {
    None           = 0,
    RecallSnapshot = 1, /* target = snap_idx, value = glide_ms */
    PlayCue        = 2, /* target = cue_slot */
    StopCue        = 3, /* target = cue_slot */
    SetChanMute    = 4, /* target = ch, value = 1.0(mute)/0.0(unmute) */
    SetChanFader   = 5, /* target = ch, value = dB */
    SetTalkback    = 6, /* target = tb_grp 0..3, value = 1.0/0.0 */
    SendMidiCc     = 7, /* target = (ch<<8)|cc, value = val 0..127 */
    SetAfvMaster   = 8  /* value = 1.0/0.0 */
};

struct ActionStep {
    ActionCmdKind kind   = ActionCmdKind::None;
    uint32_t      target = 0u;
    float         value  = 0.0f;
};

struct ActionMacro {
    std::string name;
    int8_t      gpi_pin    = -1; /* -1 = none, 0..31 = GPI Trigger 1..32 */
    uint8_t     step_count = 0u;
    std::array<ActionStep, kMaxStepsPerMacro> steps{};
};

/* Compact UDP GPI Trigger packet ("CGPI" + pin + seq + optional 8-byte HMAC-SHA256 tag) */
struct GpiUdpPacket {
    uint32_t magic      = 0x49504743u; /* "CGPI" */
    uint32_t pin        = 0u;          /* 0..31 */
    uint64_t seq        = 0u;
    uint8_t  hmac8[8]{};
};

class ActionGpioEngine {
public:
    using ExecCallback = std::function<void(const ActionStep &)>;

    ActionGpioEngine();

    void set_macro(uint32_t slot, const ActionMacro &m);
    ActionMacro macro(uint32_t slot) const;

    /* Execute macro directly or via GPI pin (0..31) */
    uint32_t execute_macro(uint32_t slot, const ExecCallback &cb);
    uint32_t trigger_gpi(uint32_t gpi_pin, const ExecCallback &cb);

    /* Optional HMAC-SHA256 verification for local UDP GPI packets */
    static void sign_gpi_packet(GpiUdpPacket &pkt, const std::string &secret);
    static bool verify_gpi_packet(const GpiUdpPacket &pkt, const std::string &secret);

    /* Hard-RT GPO Tally Out 1..32 update (0 allocations, 0 locks) */
    void update_gpo_rt(bool studio_mic_live, bool on_air, bool recording, bool any_solo) noexcept;
    void set_gpo_pin(uint32_t pin, bool high) noexcept;
    bool gpo_pin(uint32_t pin) const noexcept;
    uint32_t gpo_mask() const noexcept { return gpo_mask_.load(std::memory_order_acquire); }

private:
    std::array<ActionMacro, kMaxActionMacros> macros_{};
    std::atomic<uint32_t> gpo_mask_{0u};
};

} /* namespace daw::show */
#endif /* DAW_SNAPSHOTS_ACTIONS_HPP */
