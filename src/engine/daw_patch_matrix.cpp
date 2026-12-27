/*
 * BroadcastDAW v6.4.0 — DawPatchMatrix Implementation (Lock-Free RCU, rt_alloc == 0, max_err == 0 at 0.0 dB)
 * 100% Sovereign MIT C++20. Zero third-party SDKs.
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "engine/daw_patch_matrix.hpp"
#include "lanvid/lv_diag_flight_recorder.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace daw::matrix {

namespace {

inline float db_to_lin(float db) noexcept {
    return std::pow(10.0f, db * 0.05f);
}

} /* namespace */

DawPatchMatrix::DawPatchMatrix() {
    reset_defaults();
}

void DawPatchMatrix::reset_defaults() {
    src_groups_.clear();
    dst_groups_.clear();
    src_ch_.clear();
    dst_ch_.clear();
    routes_.clear();

    /* Sources (Rows Y — 48 studio channels across 4 groups) */
    src_groups_.push_back({ "CrossLink Direct In", 0u,  16u, 0x38C172FFu, false });
    src_groups_.push_back({ "Local Audio I/O In",  16u,  8u, 0x4B8DF8FFu, false });
    src_groups_.push_back({ "ChronoFX Synth & Cue",24u,  8u, 0xA371F7FFu, false });
    src_groups_.push_back({ "Internal Buses Post", 32u, 16u, 0xE5A043FFu, false });

    src_ch_.resize(48u);
    for (uint32_t i = 0u; i < 16u; ++i) src_ch_[i].name = "CL Direct " + std::to_string(i + 1u);
    for (uint32_t i = 0u; i < 8u; ++i)  src_ch_[16u + i].name = "Local In " + std::to_string(i + 1u);
    const char *inst_names[8] = {
        "ChronoDrums L", "ChronoDrums R", "ChronoSampler L", "ChronoSampler R",
        "ChronoKeys L",  "ChronoKeys R",  "Cue Player L",    "Cue Player R"
    };
    for (uint32_t i = 0u; i < 8u; ++i)  src_ch_[24u + i].name = inst_names[i];
    for (uint32_t i = 0u; i < 4u; ++i)  src_ch_[32u + i].name = "Main PGM " + std::to_string(i + 1u);
    for (uint32_t i = 0u; i < 4u; ++i)  src_ch_[36u + i].name = "Subgroup " + std::to_string(i + 1u);
    for (uint32_t i = 0u; i < 4u; ++i)  src_ch_[40u + i].name = "Aux Bus " + std::to_string(i + 1u);
    for (uint32_t i = 0u; i < 4u; ++i)  src_ch_[44u + i].name = "Mix-Minus " + std::to_string(i + 1u);

    /* Destinations (Cols X — 48 studio channels across 4 groups) */
    dst_groups_.push_back({ "Mixer Channels In",     0u,  16u, 0x4B8DF8FFu, false });
    dst_groups_.push_back({ "ChronoFX Sidechains",  16u,   8u, 0xE85A5AFFu, false });
    dst_groups_.push_back({ "Buses / Aux / Matrix", 24u,  12u, 0xE5A043FFu, false });
    dst_groups_.push_back({ "Out / OBS Tap / ISO",  36u,  12u, 0x38C172FFu, false });

    dst_ch_.resize(48u);
    for (uint32_t i = 0u; i < 16u; ++i) dst_ch_[i].name = "Ch " + std::to_string(i + 1u) + " In A";
    const char *sc_names[8] = {
        "ChronoQ-24 SC", "CompStress SC", "SplitEsser SC", "StageGate SC",
        "VintageSpace Duck", "Vocoder32 Mod", "AutoAlign Ref", "Automix64 Key"
    };
    for (uint32_t i = 0u; i < 8u; ++i)  dst_ch_[16u + i].name = sc_names[i];
    for (uint32_t i = 0u; i < 4u; ++i)  dst_ch_[24u + i].name = "Sub " + std::to_string(i + 1u) + " In";
    for (uint32_t i = 0u; i < 4u; ++i)  dst_ch_[28u + i].name = "Aux " + std::to_string(i + 1u) + " In";
    for (uint32_t i = 0u; i < 4u; ++i)  dst_ch_[32u + i].name = "Matrix " + std::to_string(i + 1u) + " In";
    for (uint32_t i = 0u; i < 4u; ++i)  dst_ch_[36u + i].name = "CL Direct Out " + std::to_string(i + 1u);
    dst_ch_[40u].name = "OBS Tap L"; dst_ch_[41u].name = "OBS Tap R";
    dst_ch_[42u].name = "Control Room L"; dst_ch_[43u].name = "Control Room R";
    for (uint32_t i = 0u; i < 4u; ++i)  dst_ch_[44u + i].name = "ISO Rec " + std::to_string(i + 1u);

    /* Default 1:1 patch: CrossLink Direct In 1..16 -> Mixer Channels In 1..16, Main PGM L/R -> OBS Tap & Control Room */
    paint_diagonal(0u, 0u, 16u, true);
    set_route(32u, 40u, true, 0.0f);
    set_route(33u, 41u, true, 0.0f);
    set_route(32u, 42u, true, 0.0f);
    set_route(33u, 43u, true, 0.0f);

    for (uint32_t s = 0u; s < 4u; ++s) scenes_[s] = routes_;
    rebuild_route_index();
    publish_rt_snapshot();
}

void DawPatchMatrix::configure_groups(std::vector<MatrixGroup> src_groups,
                                      std::vector<MatrixGroup> dst_groups,
                                      std::vector<MatrixChannelMeta> src_ch,
                                      std::vector<MatrixChannelMeta> dst_ch) {
    src_groups_ = std::move(src_groups);
    dst_groups_ = std::move(dst_groups);
    src_ch_     = std::move(src_ch);
    dst_ch_     = std::move(dst_ch);
    routes_.clear();
    for (uint32_t s = 0u; s < 4u; ++s) scenes_[s].clear();
    rebuild_route_index();
    publish_rt_snapshot();
}

void DawPatchMatrix::rebuild_route_index() {
    src_active_cnt_.assign(src_ch_.size(), 0u);
    dst_active_cnt_.assign(dst_ch_.size(), 0u);
    src_to_group_.assign(src_ch_.size(), -1);
    dst_to_group_.assign(dst_ch_.size(), -1);
    for (size_t gi = 0u; gi < src_groups_.size(); ++gi) {
        const auto &g = src_groups_[gi];
        const size_t end = std::min<size_t>(src_ch_.size(), static_cast<size_t>(g.start_ch) + g.count);
        for (size_t c = g.start_ch; c < end; ++c) src_to_group_[c] = static_cast<int32_t>(gi);
    }
    for (size_t gi = 0u; gi < dst_groups_.size(); ++gi) {
        const auto &g = dst_groups_[gi];
        const size_t end = std::min<size_t>(dst_ch_.size(), static_cast<size_t>(g.start_ch) + g.count);
        for (size_t c = g.start_ch; c < end; ++c) dst_to_group_[c] = static_cast<int32_t>(gi);
    }
    const size_t ng_s = src_groups_.size();
    const size_t ng_d = dst_groups_.size();
    group_pair_cnt_.assign(ng_s * ng_d, 0u);

    uint32_t cap = 64u;
    const size_t need = routes_.size() * 2u + 16u;
    while (cap < need && cap < (1u << 24)) cap <<= 1u;
    route_hash_.assign(cap, RouteHashSlot{});
    route_hash_mask_ = cap - 1u;

    for (size_t i = 0u; i < routes_.size(); ++i) {
        const auto &r = routes_[i];
        if (!r.active) continue;
        if (r.src_ch < src_active_cnt_.size()) ++src_active_cnt_[r.src_ch];
        if (r.dst_ch < dst_active_cnt_.size()) ++dst_active_cnt_[r.dst_ch];
        if (r.src_ch < src_to_group_.size() && r.dst_ch < dst_to_group_.size()) {
            const int32_t gs = src_to_group_[r.src_ch];
            const int32_t gd = dst_to_group_[r.dst_ch];
            if (gs >= 0 && gd >= 0 && ng_d > 0u) {
                ++group_pair_cnt_[static_cast<size_t>(gs) * ng_d + static_cast<size_t>(gd)];
            }
        }
        const uint64_t key = (static_cast<uint64_t>(r.src_ch) << 32) | static_cast<uint64_t>(r.dst_ch);
        uint32_t slot = static_cast<uint32_t>((key * 11400714819323198485ull) >> 32) & route_hash_mask_;
        while (route_hash_[slot].idx_plus1 != 0u) {
            if (route_hash_[slot].key == key) break;
            slot = (slot + 1u) & route_hash_mask_;
        }
        route_hash_[slot].key = key;
        route_hash_[slot].idx_plus1 = static_cast<uint32_t>(i + 1u);
    }
    ++revision_;
}

void DawPatchMatrix::rename_src(uint32_t ch, const std::string &name) {
    if (ch < src_ch_.size() && !name.empty()) src_ch_[ch].name = name;
}

void DawPatchMatrix::rename_dst(uint32_t ch, const std::string &name) {
    if (ch < dst_ch_.size() && !name.empty()) dst_ch_[ch].name = name;
}

void DawPatchMatrix::set_src_mute(uint32_t ch, bool m) {
    if (ch < src_ch_.size()) { src_ch_[ch].muted = m; publish_rt_snapshot(); }
}

void DawPatchMatrix::set_src_pfl(uint32_t ch, bool s) {
    if (ch < src_ch_.size()) src_ch_[ch].pfl_solo = s;
}

void DawPatchMatrix::clear_all_pfl() {
    for (auto &c : src_ch_) c.pfl_solo = false;
}

bool DawPatchMatrix::any_pfl_active() const noexcept {
    for (const auto &c : src_ch_) if (c.pfl_solo) return true;
    return false;
}

void DawPatchMatrix::set_group_collapsed(bool is_src, uint32_t group_idx, bool collapsed) {
    auto &vec = is_src ? src_groups_ : dst_groups_;
    if (group_idx < vec.size()) vec[group_idx].collapsed = collapsed;
}

void DawPatchMatrix::set_all_collapsed(bool collapsed) {
    for (auto &g : src_groups_) g.collapsed = collapsed;
    for (auto &g : dst_groups_) g.collapsed = collapsed;
}

bool DawPatchMatrix::would_create_loop(uint32_t src_ch, uint32_t dst_ch) const noexcept {
    if (!loop_guard_) return false;
    /* Block feeding Internal Bus Post-Fader (32..47) directly back into Buses/Aux/Matrix (24..35) of same bus index */
    if (src_ch >= 36u && src_ch < 48u && dst_ch >= 24u && dst_ch < 36u) {
        if ((src_ch - 36u) == (dst_ch - 24u)) return true;
    }
    return false;
}

const PatchPoint *DawPatchMatrix::find_route(uint32_t src_ch, uint32_t dst_ch) const noexcept {
    if (route_hash_.empty()) return nullptr;
    const uint64_t key = (static_cast<uint64_t>(src_ch) << 32) | static_cast<uint64_t>(dst_ch);
    uint32_t slot = static_cast<uint32_t>((key * 11400714819323198485ull) >> 32) & route_hash_mask_;
    for (;;) {
        const auto &e = route_hash_[slot];
        if (e.idx_plus1 == 0u) return nullptr;
        if (e.key == key) {
            const size_t idx = static_cast<size_t>(e.idx_plus1 - 1u);
            if (idx < routes_.size() && routes_[idx].active) return &routes_[idx];
            return nullptr;
        }
        slot = (slot + 1u) & route_hash_mask_;
    }
}

uint32_t DawPatchMatrix::count_routes_between(uint32_t src0, uint32_t src_n, uint32_t dst0, uint32_t dst_n) const noexcept {
    if (src_n == 0u || dst_n == 0u) return 0u;
    if (dst0 == 0u && dst_n >= dst_ch_.size()) {
        uint32_t sum = 0u;
        const size_t end = std::min<size_t>(src_active_cnt_.size(), static_cast<size_t>(src0) + src_n);
        for (size_t s = src0; s < end; ++s) sum += src_active_cnt_[s];
        return sum;
    }
    if (src0 == 0u && src_n >= src_ch_.size()) {
        uint32_t sum = 0u;
        const size_t end = std::min<size_t>(dst_active_cnt_.size(), static_cast<size_t>(dst0) + dst_n);
        for (size_t d = dst0; d < end; ++d) sum += dst_active_cnt_[d];
        return sum;
    }
    if (src_n == 1u && dst_n == 1u) {
        return find_route(src0, dst0) != nullptr ? 1u : 0u;
    }
    uint32_t cnt = 0u;
    for (const auto &r : routes_) {
        if (r.active && r.src_ch >= src0 && r.src_ch < src0 + src_n &&
            r.dst_ch >= dst0 && r.dst_ch < dst0 + dst_n) {
            ++cnt;
        }
    }
    return cnt;
}

bool DawPatchMatrix::set_route(uint32_t src_ch, uint32_t dst_ch, bool enable, float gain_db,
                               bool phase_invert, bool muted) {
    if (src_ch >= src_ch_.size() || dst_ch >= dst_ch_.size()) return false;
    if (on_air() && (dst_ch == 40u || dst_ch == 41u)) return false; /* Protect live OBS/Main broadcast tap */
    if (enable && would_create_loop(src_ch, dst_ch)) {
        LV_DIAG_RECORD(0u, LV_DIAG_DOM_MATRIX, LV_DIAG_EVT_LOOP_GUARD, src_ch, dst_ch);
        LV_DIAG_COUNTER_INC(LV_DIAG_CTR_LOOP_GUARD_TRIPS);
        return false;
    }

    if (const auto *existing = find_route(src_ch, dst_ch)) {
        const size_t idx = static_cast<size_t>(existing - routes_.data());
        if (!enable) {
            routes_.erase(routes_.begin() + static_cast<std::ptrdiff_t>(idx));
        } else {
            routes_[idx].gain_db      = std::clamp(gain_db, -60.0f, 12.0f);
            routes_[idx].phase_invert = phase_invert;
            routes_[idx].muted        = muted;
            routes_[idx].active       = true;
        }
        rebuild_route_index();
        publish_rt_snapshot();
        return true;
    }
    if (enable) {
        routes_.push_back(PatchPoint{ src_ch, dst_ch, std::clamp(gain_db, -60.0f, 12.0f), muted, phase_invert, true });
        rebuild_route_index();
        publish_rt_snapshot();
    }
    return true;
}

bool DawPatchMatrix::toggle_route(uint32_t src_ch, uint32_t dst_ch) {
    const bool exists = (find_route(src_ch, dst_ch) != nullptr);
    return set_route(src_ch, dst_ch, !exists, 0.0f, false, false);
}

bool DawPatchMatrix::adjust_trim_db(uint32_t src_ch, uint32_t dst_ch, float delta_db) {
    for (auto &r : routes_) {
        if (r.active && r.src_ch == src_ch && r.dst_ch == dst_ch) {
            r.gain_db = std::clamp(r.gain_db + delta_db, -60.0f, 12.0f);
            publish_rt_snapshot();
            return true;
        }
    }
    return false;
}

bool DawPatchMatrix::reset_unity_db(uint32_t src_ch, uint32_t dst_ch) {
    for (auto &r : routes_) {
        if (r.active && r.src_ch == src_ch && r.dst_ch == dst_ch) {
            r.gain_db = 0.0f;
            publish_rt_snapshot();
            return true;
        }
    }
    return false;
}

bool DawPatchMatrix::toggle_point_mute(uint32_t src_ch, uint32_t dst_ch) {
    for (auto &r : routes_) {
        if (r.active && r.src_ch == src_ch && r.dst_ch == dst_ch) {
            r.muted = !r.muted;
            publish_rt_snapshot();
            return true;
        }
    }
    return false;
}

bool DawPatchMatrix::toggle_point_phase(uint32_t src_ch, uint32_t dst_ch) {
    for (auto &r : routes_) {
        if (r.active && r.src_ch == src_ch && r.dst_ch == dst_ch) {
            r.phase_invert = !r.phase_invert;
            publish_rt_snapshot();
            return true;
        }
    }
    return false;
}

void DawPatchMatrix::paint_diagonal(uint32_t src0, uint32_t dst0, uint32_t count, bool enable) {
    for (uint32_t k = 0u; k < count; ++k) {
        if (src0 + k < src_ch_.size() && dst0 + k < dst_ch_.size()) {
            set_route(src0 + k, dst0 + k, enable, 0.0f, false, false);
        }
    }
}

void DawPatchMatrix::clear_routes() {
    if (on_air()) return;
    routes_.clear();
    rebuild_route_index();
    publish_rt_snapshot();
}

void DawPatchMatrix::store_scene(uint32_t slot0_3) {
    if (slot0_3 < 4u) {
        scenes_[slot0_3] = routes_;
        active_scene_ = slot0_3;
    }
}

bool DawPatchMatrix::recall_scene(uint32_t slot0_3) {
    if (slot0_3 >= 4u || on_air()) return false;
    routes_ = scenes_[slot0_3];
    active_scene_ = slot0_3;
    rebuild_route_index();
    publish_rt_snapshot();
    return true;
}

void DawPatchMatrix::publish_rt_snapshot() {
    const uint32_t cur  = active_rt_slot_.load(std::memory_order_acquire);
    const uint32_t next = cur ^ 1u;
    auto &dst = rt_slots_[next];
    dst.clear();
    dst.reserve(routes_.size());
    for (const auto &r : routes_) {
        if (!r.active || r.muted) continue;
        if (r.src_ch < src_ch_.size() && src_ch_[r.src_ch].muted) continue;
        const bool is_unity = (std::fabs(r.gain_db) < 1e-5f) && !r.phase_invert;
        const float glin = is_unity ? 1.0f : (db_to_lin(r.gain_db) * (r.phase_invert ? -1.0f : 1.0f));
        dst.push_back(RtRoute{ r.src_ch, r.dst_ch, glin, is_unity });
    }
    active_rt_slot_.store(next, std::memory_order_release);
    LV_DIAG_COUNTER_INC(LV_DIAG_CTR_MATRIX_SWAPS);
}

void DawPatchMatrix::process_matrix_rt(const float *const *src_ptrs, uint32_t num_src,
                                       float *const *dst_ptrs, uint32_t num_dst,
                                       uint32_t frames) const noexcept {
    if (!src_ptrs || !dst_ptrs || frames == 0u) return;
    for (uint32_t d = 0u; d < num_dst; ++d) {
        if (dst_ptrs[d]) std::memset(dst_ptrs[d], 0, frames * sizeof(float));
    }

    const uint32_t slot = active_rt_slot_.load(std::memory_order_acquire);
    const auto &tbl = rt_slots_[slot];
    for (size_t k = 0; k < tbl.size(); ++k) {
        const auto &rt = tbl[k];
        if (rt.src_ch >= num_src || rt.dst_ch >= num_dst) continue;
        const float *s = src_ptrs[rt.src_ch];
        float       *d = dst_ptrs[rt.dst_ch];
        if (!s || !d) continue;
        if (rt.is_unity) {
            /* Bit-Exact 0.0 dB Unity path: max_err == 0.0f! */
            for (uint32_t i = 0u; i < frames; ++i) d[i] += s[i];
        } else {
            const float g = rt.gain_lin;
            for (uint32_t i = 0u; i < frames; ++i) d[i] += s[i] * g;
        }
    }
}

std::string DawPatchMatrix::serialize_json() const {
    std::ostringstream oss;
    oss << "{\"matrix_routes\":[";
    for (size_t i = 0; i < routes_.size(); ++i) {
        const auto &r = routes_[i];
        if (i > 0) oss << ",";
        oss << "{\"s\":" << r.src_ch << ",\"d\":" << r.dst_ch
            << ",\"g\":" << r.gain_db << ",\"m\":" << (r.muted ? 1 : 0)
            << ",\"p\":" << (r.phase_invert ? 1 : 0) << "}";
    }
    oss << "]}";
    return oss.str();
}

bool DawPatchMatrix::deserialize_json(const std::string &json) {
    if (json.find("\"matrix_routes\":[") == std::string::npos) return false;
    routes_.clear();
    size_t pos = json.find("\"matrix_routes\":[");
    while ((pos = json.find("{\"s\":", pos)) != std::string::npos) {
        PatchPoint pt{};
        pt.active = true;
        pt.src_ch = static_cast<uint32_t>(std::strtoul(json.c_str() + pos + 5, nullptr, 10));
        const size_t pd = json.find("\"d\":", pos);
        const size_t pg = json.find("\"g\":", pos);
        const size_t pm = json.find("\"m\":", pos);
        const size_t pp = json.find("\"p\":", pos);
        if (pd != std::string::npos) pt.dst_ch       = static_cast<uint32_t>(std::strtoul(json.c_str() + pd + 4, nullptr, 10));
        if (pg != std::string::npos) pt.gain_db      = std::strtof(json.c_str() + pg + 4, nullptr);
        if (pm != std::string::npos) pt.muted        = (std::atoi(json.c_str() + pm + 4) != 0);
        if (pp != std::string::npos) pt.phase_invert = (std::atoi(json.c_str() + pp + 4) != 0);
        if (pt.src_ch < src_ch_.size() && pt.dst_ch < dst_ch_.size()) routes_.push_back(pt);
        pos += 5;
    }
    rebuild_route_index();
    publish_rt_snapshot();
    return true;
}

} /* namespace daw::matrix */
