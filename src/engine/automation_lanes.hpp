/*
 * BroadcastDAW v6.2.0 — Sample-Accurate Automation Lanes & BroadcastRider Print Engine
 * Supports Off / Read / Touch / Latch / Write / Trim modes, arbitrary mixer & 50/50 .cfx params,
 * Lock-Free RCU RT evaluation (rt_alloc == 0), and Ramer-Douglas-Peucker curve thinning.
 * 100% Sovereign MIT C++20. Zero third-party SDKs.
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#ifndef DAW_ENGINE_AUTOMATION_LANES_HPP
#define DAW_ENGINE_AUTOMATION_LANES_HPP

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace daw::nle {

enum class AutoMode : uint8_t {
    Off   = 0,
    Read  = 1,
    Touch = 2,
    Latch = 3,
    Write = 4,
    Trim  = 5
};

enum class AutoTargetKind : uint8_t {
    TrackFaderDb  = 0,
    TrackMute     = 1,
    TrackPan      = 2,
    TrackAuxSend  = 3,
    CfxPluginParam= 4
};

struct AutoNode {
    uint64_t sample_pos = 0u;
    float    value      = 0.0f;
    float    tension    = 0.0f; /* -1..+1 curvature */
};

struct AutomationLane {
    uint32_t       id          = 0u;
    uint32_t       track_index = 0u;
    AutoTargetKind target      = AutoTargetKind::TrackFaderDb;
    uint32_t       slot_index  = 0u; /* for CfxPluginParam or AuxSend */
    uint32_t       param_id    = 0u; /* for CfxPluginParam */
    std::string    label;
    bool           armed_rider = false; /* Record BroadcastRider to Lane */
    std::vector<AutoNode> nodes;

    /* Strictly RT-safe evaluation (O(log N) binary search, rt_alloc == 0) */
    float evaluate_rt(uint64_t sample_pos, float default_val = 0.0f) const noexcept;
};

class AutomationEngine {
public:
    explicit AutomationEngine(uint32_t sample_rate = 48000u);

    void set_track_mode(uint32_t track_idx, AutoMode mode) noexcept;
    AutoMode track_mode(uint32_t track_idx) const noexcept;
    void set_auto_glide_ms(float ms) noexcept { auto_glide_ms_ = (ms >= 5.0f && ms <= 2000.0f) ? ms : 80.0f; }
    float auto_glide_ms() const noexcept { return auto_glide_ms_; }

    /* Non-RT Lane & Node Editing */
    uint32_t create_lane(uint32_t track_idx, AutoTargetKind target,
                         uint32_t slot_index = 0u, uint32_t param_id = 0u,
                         const std::string &label = "");
    void add_or_update_node(uint32_t lane_id, uint64_t sample_pos, float value, float tension = 0.0f);
    void clear_lane(uint32_t lane_id);

    /* Touch / Latch / Write interaction (non-RT control/transport thread) */
    void begin_touch(uint32_t lane_id, uint64_t sample_pos, float val);
    void update_touch(uint32_t lane_id, uint64_t sample_pos, float val);
    void end_touch(uint32_t lane_id, uint64_t sample_pos);

    /* Print BroadcastRider-AGC.cfx telemetry directly into editable automation curve */
    void set_rider_record_armed(uint32_t lane_id, bool armed);
    void record_rider_sample(uint32_t lane_id, uint64_t sample_pos, float rider_fader_db);
    /* Ramer-Douglas-Peucker thinning on transport stop to keep curves clean & mouse-editable */
    size_t simplify_douglas_peucker(uint32_t lane_id, float epsilon_val = 0.15f);

    /* Lock-Free RCU publish for RT audio thread */
    void publish_rt_snapshot();

    /* Hard-RT Zero-Allocation evaluation (rt_alloc == 0, 0 mutexes) */
    float evaluate_lane_rt(uint32_t lane_id, uint64_t sample_pos, float default_val = 0.0f) const noexcept;

    const AutomationLane *lane(uint32_t lane_id) const noexcept;
    const std::vector<AutomationLane> &lanes() const noexcept { return lanes_; }

private:
    AutomationLane *find_lane_mut(uint32_t lane_id) noexcept;
    static void rdp_recurse(const std::vector<AutoNode> &pts, size_t first, size_t last,
                            float eps, std::vector<uint8_t> &keep);

    uint32_t sr_ = 48000u;
    float    auto_glide_ms_ = 80.0f;
    uint32_t next_lane_id_  = 1u;
    std::array<AutoMode, 256u> track_modes_{};

    std::vector<AutomationLane> lanes_;
    std::vector<AutomationLane> rt_slots_[2]{};
    std::atomic<uint32_t> active_rt_slot_{0u};

    /* Touch state per active gesture */
    bool     touch_active_ = false;
    uint32_t touch_lane_   = 0u;
    float    touch_last_v_ = 0.0f;
};

} /* namespace daw::nle */

#endif /* DAW_ENGINE_AUTOMATION_LANES_HPP */
