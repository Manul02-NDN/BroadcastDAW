/*
 * BroadcastDAW v6.2.0 — Sample-Accurate Automation Lanes & BroadcastRider Print Implementation
 * 100% Sovereign MIT C++20. Lock-Free RCU RT evaluation (rt_alloc == 0, 0 mutexes).
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "engine/automation_lanes.hpp"

#include <algorithm>
#include <cmath>

namespace daw::nle {

float AutomationLane::evaluate_rt(uint64_t sample_pos, float default_val) const noexcept {
    if (nodes.empty()) return default_val;
    if (sample_pos <= nodes.front().sample_pos) return nodes.front().value;
    if (sample_pos >= nodes.back().sample_pos)  return nodes.back().value;

    /* Binary search for surrounding nodes [lo, lo + 1] */
    size_t lo = 0, hi = nodes.size() - 1;
    while (lo + 1 < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (nodes[mid].sample_pos <= sample_pos) lo = mid;
        else hi = mid;
    }
    const auto &a = nodes[lo];
    const auto &b = nodes[lo + 1];
    if (b.sample_pos <= a.sample_pos) return b.value;

    float t = static_cast<float>(sample_pos - a.sample_pos) / static_cast<float>(b.sample_pos - a.sample_pos);
    if (std::fabs(a.tension) > 1e-4f) {
        const float exp_p = std::pow(2.0f, -a.tension * 2.0f);
        t = std::pow(std::clamp(t, 0.0f, 1.0f), exp_p);
    }
    return a.value + (b.value - a.value) * t;
}

AutomationEngine::AutomationEngine(uint32_t sample_rate)
    : sr_(sample_rate >= 8000u ? sample_rate : 48000u) {
    track_modes_.fill(AutoMode::Read);
}

void AutomationEngine::set_track_mode(uint32_t track_idx, AutoMode mode) noexcept {
    if (track_idx < track_modes_.size()) track_modes_[track_idx] = mode;
}

AutoMode AutomationEngine::track_mode(uint32_t track_idx) const noexcept {
    return track_idx < track_modes_.size() ? track_modes_[track_idx] : AutoMode::Off;
}

uint32_t AutomationEngine::create_lane(uint32_t track_idx, AutoTargetKind target,
                                       uint32_t slot_index, uint32_t param_id,
                                       const std::string &label) {
    AutomationLane ln{};
    ln.id          = next_lane_id_++;
    ln.track_index = track_idx;
    ln.target      = target;
    ln.slot_index  = slot_index;
    ln.param_id    = param_id;
    ln.label       = label;
    lanes_.push_back(std::move(ln));
    publish_rt_snapshot();
    return lanes_.back().id;
}

AutomationLane *AutomationEngine::find_lane_mut(uint32_t lane_id) noexcept {
    for (auto &ln : lanes_) {
        if (ln.id == lane_id) return &ln;
    }
    return nullptr;
}

const AutomationLane *AutomationEngine::lane(uint32_t lane_id) const noexcept {
    for (const auto &ln : lanes_) {
        if (ln.id == lane_id) return &ln;
    }
    return nullptr;
}

void AutomationEngine::add_or_update_node(uint32_t lane_id, uint64_t sample_pos, float value, float tension) {
    auto *ln = find_lane_mut(lane_id);
    if (!ln) return;
    for (auto &n : ln->nodes) {
        if (n.sample_pos == sample_pos) {
            n.value   = value;
            n.tension = std::clamp(tension, -1.0f, 1.0f);
            publish_rt_snapshot();
            return;
        }
    }
    ln->nodes.push_back(AutoNode{ sample_pos, value, std::clamp(tension, -1.0f, 1.0f) });
    std::sort(ln->nodes.begin(), ln->nodes.end(),
              [](const AutoNode &a, const AutoNode &b) { return a.sample_pos < b.sample_pos; });
    publish_rt_snapshot();
}

void AutomationEngine::clear_lane(uint32_t lane_id) {
    auto *ln = find_lane_mut(lane_id);
    if (!ln) return;
    ln->nodes.clear();
    publish_rt_snapshot();
}

void AutomationEngine::begin_touch(uint32_t lane_id, uint64_t sample_pos, float val) {
    auto *ln = find_lane_mut(lane_id);
    if (!ln) return;
    const AutoMode m = track_mode(ln->track_index);
    if (m != AutoMode::Touch && m != AutoMode::Latch && m != AutoMode::Write) return;
    touch_active_ = true;
    touch_lane_   = lane_id;
    touch_last_v_ = val;
    add_or_update_node(lane_id, sample_pos, val);
}

void AutomationEngine::update_touch(uint32_t lane_id, uint64_t sample_pos, float val) {
    if (!touch_active_ || touch_lane_ != lane_id) return;
    touch_last_v_ = val;
    add_or_update_node(lane_id, sample_pos, val);
}

void AutomationEngine::end_touch(uint32_t lane_id, uint64_t sample_pos) {
    if (!touch_active_ || touch_lane_ != lane_id) return;
    touch_active_ = false;
    auto *ln = find_lane_mut(lane_id);
    if (!ln) return;
    const AutoMode m = track_mode(ln->track_index);
    if (m == AutoMode::Touch) {
        /* Smooth Auto-Glide back to underlying curve value after auto_glide_ms_ */
        const uint64_t glide_smp = static_cast<uint64_t>(std::llround(auto_glide_ms_ * 0.001 * static_cast<double>(sr_)));
        const uint64_t return_pos = sample_pos + std::max<uint64_t>(1u, glide_smp);
        const float target_v = ln->evaluate_rt(return_pos + 1u, 0.0f);
        add_or_update_node(lane_id, sample_pos, touch_last_v_);
        add_or_update_node(lane_id, return_pos, target_v);
    }
}

void AutomationEngine::set_rider_record_armed(uint32_t lane_id, bool armed) {
    if (auto *ln = find_lane_mut(lane_id)) ln->armed_rider = armed;
}

void AutomationEngine::record_rider_sample(uint32_t lane_id, uint64_t sample_pos, float rider_fader_db) {
    auto *ln = find_lane_mut(lane_id);
    if (!ln || !ln->armed_rider) return;
    ln->nodes.push_back(AutoNode{ sample_pos, rider_fader_db, 0.0f });
}

void AutomationEngine::rdp_recurse(const std::vector<AutoNode> &pts, size_t first, size_t last,
                                   float eps, std::vector<uint8_t> &keep) {
    if (last <= first + 1) return;
    const double x0 = static_cast<double>(pts[first].sample_pos);
    const double y0 = static_cast<double>(pts[first].value);
    const double x1 = static_cast<double>(pts[last].sample_pos);
    const double y1 = static_cast<double>(pts[last].value);
    const double dx = std::max(1.0, x1 - x0);

    double max_err = -1.0;
    size_t idx = first;
    for (size_t i = first + 1; i < last; ++i) {
        const double t = (static_cast<double>(pts[i].sample_pos) - x0) / dx;
        const double interp = y0 + (y1 - y0) * t;
        const double err = std::fabs(static_cast<double>(pts[i].value) - interp);
        if (err > max_err) { max_err = err; idx = i; }
    }
    if (max_err > static_cast<double>(eps)) {
        keep[idx] = 1u;
        rdp_recurse(pts, first, idx, eps, keep);
        rdp_recurse(pts, idx, last, eps, keep);
    }
}

size_t AutomationEngine::simplify_douglas_peucker(uint32_t lane_id, float epsilon_val) {
    auto *ln = find_lane_mut(lane_id);
    if (!ln || ln->nodes.size() <= 2) return ln ? ln->nodes.size() : 0u;
    std::sort(ln->nodes.begin(), ln->nodes.end(),
              [](const AutoNode &a, const AutoNode &b) { return a.sample_pos < b.sample_pos; });
    std::vector<uint8_t> keep(ln->nodes.size(), 0u);
    keep.front() = 1u;
    keep.back()  = 1u;
    rdp_recurse(ln->nodes, 0u, ln->nodes.size() - 1u, std::max(1e-4f, epsilon_val), keep);

    std::vector<AutoNode> thinned;
    thinned.reserve(ln->nodes.size());
    for (size_t i = 0; i < ln->nodes.size(); ++i) {
        if (keep[i]) thinned.push_back(ln->nodes[i]);
    }
    ln->nodes = std::move(thinned);
    publish_rt_snapshot();
    return ln->nodes.size();
}

void AutomationEngine::publish_rt_snapshot() {
    const uint32_t cur  = active_rt_slot_.load(std::memory_order_acquire);
    const uint32_t next = cur ^ 1u;
    rt_slots_[next] = lanes_;
    active_rt_slot_.store(next, std::memory_order_release);
}

float AutomationEngine::evaluate_lane_rt(uint32_t lane_id, uint64_t sample_pos, float default_val) const noexcept {
    const uint32_t slot = active_rt_slot_.load(std::memory_order_acquire);
    for (const auto &ln : rt_slots_[slot]) {
        if (ln.id == lane_id) {
            if (track_mode(ln.track_index) == AutoMode::Off) return default_val;
            return ln.evaluate_rt(sample_pos, default_val);
        }
    }
    return default_val;
}

} /* namespace daw::nle */
