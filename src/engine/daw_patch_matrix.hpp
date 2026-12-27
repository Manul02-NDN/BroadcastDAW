/*
 * BroadcastDAW v6.4.0 — Lock-Free RCU Channel Patch Matrix Engine (DawPatchMatrix)
 * Supports CrossLink Direct In/Out, Local Audio I/O, ChronoFX Instruments & External Sidechains,
 * Internal Buses, Bit-Exact 0.0 dB Unity (max_err == 0), Trim dB, Phase Invert, Mute, PFL Solo,
 * Loop Guard, Quick Scenes A/B/C/D, ON AIR Edit Lock Guard, and .bdshow JSON persistence.
 * 100% Sovereign MIT C++20. Strictly rt_alloc == 0 & 0 mutexes in process_matrix_rt().
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#ifndef DAW_ENGINE_PATCH_MATRIX_HPP
#define DAW_ENGINE_PATCH_MATRIX_HPP

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace daw::matrix {

constexpr uint32_t kDawMatrixMaxCh = 256u;

struct MatrixGroup {
    std::string name;
    uint32_t    start_ch   = 0u;
    uint32_t    count      = 0u;
    uint32_t    color_rgba = 0x4B8DF8FFu;
    bool        collapsed  = false;
};

struct MatrixChannelMeta {
    std::string name;
    bool        muted   = false;
    bool        pfl_solo= false;
    float       peak_db = -90.0f;
};

struct PatchPoint {
    uint32_t src_ch       = 0u;
    uint32_t dst_ch       = 0u;
    float    gain_db      = 0.0f; /* 0.0f = Bit-Exact Unity (max_err == 0) */
    bool     muted        = false;
    bool     phase_invert = false;
    bool     active       = false;
};

class DawPatchMatrix {
public:
    DawPatchMatrix();

    void reset_defaults();
    void configure_groups(std::vector<MatrixGroup> src_groups,
                          std::vector<MatrixGroup> dst_groups,
                          std::vector<MatrixChannelMeta> src_ch,
                          std::vector<MatrixChannelMeta> dst_ch);
    uint64_t revision() const noexcept { return revision_; }
    void set_on_air(bool on) noexcept { on_air_.store(on, std::memory_order_release); }
    bool on_air() const noexcept { return on_air_.load(std::memory_order_acquire); }
    void set_loop_guard(bool on) noexcept { loop_guard_ = on; }
    bool loop_guard() const noexcept { return loop_guard_; }

    /* Groups & Channel Metadata */
    std::vector<MatrixGroup> &src_groups() noexcept { return src_groups_; }
    const std::vector<MatrixGroup> &src_groups() const noexcept { return src_groups_; }
    std::vector<MatrixGroup> &dst_groups() noexcept { return dst_groups_; }
    const std::vector<MatrixGroup> &dst_groups() const noexcept { return dst_groups_; }
    uint32_t src_count() const noexcept { return static_cast<uint32_t>(src_ch_.size()); }
    uint32_t dst_count() const noexcept { return static_cast<uint32_t>(dst_ch_.size()); }
    MatrixChannelMeta &src_meta(uint32_t i) noexcept { return src_ch_[i < src_ch_.size() ? i : 0u]; }
    const MatrixChannelMeta &src_meta(uint32_t i) const noexcept { return src_ch_[i < src_ch_.size() ? i : 0u]; }
    MatrixChannelMeta &dst_meta(uint32_t i) noexcept { return dst_ch_[i < dst_ch_.size() ? i : 0u]; }
    const MatrixChannelMeta &dst_meta(uint32_t i) const noexcept { return dst_ch_[i < dst_ch_.size() ? i : 0u]; }

    void rename_src(uint32_t ch, const std::string &name);
    void rename_dst(uint32_t ch, const std::string &name);
    void set_src_mute(uint32_t ch, bool m);
    void set_src_pfl(uint32_t ch, bool s);
    void clear_all_pfl();
    bool any_pfl_active() const noexcept;
    void set_group_collapsed(bool is_src, uint32_t group_idx, bool collapsed);
    void set_all_collapsed(bool collapsed);

    /* Crosspoint Editing (guarded by ON AIR lock & Loop Guard) */
    bool set_route(uint32_t src_ch, uint32_t dst_ch, bool enable, float gain_db = 0.0f,
                   bool phase_invert = false, bool muted = false);
    bool toggle_route(uint32_t src_ch, uint32_t dst_ch);
    bool adjust_trim_db(uint32_t src_ch, uint32_t dst_ch, float delta_db);
    bool reset_unity_db(uint32_t src_ch, uint32_t dst_ch);
    bool toggle_point_mute(uint32_t src_ch, uint32_t dst_ch);
    bool toggle_point_phase(uint32_t src_ch, uint32_t dst_ch);
    void paint_diagonal(uint32_t src0, uint32_t dst0, uint32_t count, bool enable);
    void clear_routes();

    const PatchPoint *find_route(uint32_t src_ch, uint32_t dst_ch) const noexcept;
    uint32_t count_routes_between(uint32_t src0, uint32_t src_n, uint32_t dst0, uint32_t dst_n) const noexcept;
    uint32_t src_active_count(uint32_t src_ch) const noexcept {
        return src_ch < src_active_cnt_.size() ? src_active_cnt_[src_ch] : 0u;
    }
    uint32_t dst_active_count(uint32_t dst_ch) const noexcept {
        return dst_ch < dst_active_cnt_.size() ? dst_active_cnt_[dst_ch] : 0u;
    }
    uint32_t group_pair_count(uint32_t src_group, uint32_t dst_group) const noexcept {
        const size_t ng_d = dst_groups_.size();
        const size_t idx = static_cast<size_t>(src_group) * ng_d + static_cast<size_t>(dst_group);
        return (ng_d > 0u && idx < group_pair_cnt_.size()) ? group_pair_cnt_[idx] : 0u;
    }
    const std::vector<PatchPoint> &routes() const noexcept { return routes_; }

    /* Quick Scenes A/B/C/D */
    void store_scene(uint32_t slot0_3);
    bool recall_scene(uint32_t slot0_3);
    uint32_t active_scene() const noexcept { return active_scene_; }

    /* Lock-Free RCU publish for RT audio thread */
    void publish_rt_snapshot();

    /* Hard-RT Zero-Allocation Audio Matrix Mixer (rt_alloc == 0, 0 mutexes, max_err == 0 at 0.0 dB Unity!) */
    void process_matrix_rt(const float *const *src_ptrs, uint32_t num_src,
                           float *const *dst_ptrs, uint32_t num_dst,
                           uint32_t frames) const noexcept;

    /* Persistence in .bdshow JSON */
    std::string serialize_json() const;
    bool        deserialize_json(const std::string &json);

private:
    bool would_create_loop(uint32_t src_ch, uint32_t dst_ch) const noexcept;
    void rebuild_route_index();

    std::atomic<bool> on_air_{false};
    bool     loop_guard_   = true;
    uint32_t active_scene_ = 0u;
    uint64_t revision_     = 0u;

    std::vector<MatrixGroup>       src_groups_;
    std::vector<MatrixGroup>       dst_groups_;
    std::vector<MatrixChannelMeta> src_ch_;
    std::vector<MatrixChannelMeta> dst_ch_;
    std::vector<PatchPoint>        routes_;
    std::array<std::vector<PatchPoint>, 4u> scenes_{};

    /* O(1) flat open-addressed route lookup & precomputed axis/group counts */
    struct RouteHashSlot {
        uint64_t key = 0ull;
        uint32_t idx_plus1 = 0u;
    };
    std::vector<RouteHashSlot> route_hash_;
    uint32_t                   route_hash_mask_ = 0u;
    std::vector<uint32_t>      src_active_cnt_;
    std::vector<uint32_t>      dst_active_cnt_;
    std::vector<uint32_t>      group_pair_cnt_;
    std::vector<int32_t>       src_to_group_;
    std::vector<int32_t>       dst_to_group_;

    /* Lock-Free RCU double-buffered RT route table */
    struct RtRoute {
        uint32_t src_ch;
        uint32_t dst_ch;
        float    gain_lin;
        bool     is_unity;
    };
    std::vector<RtRoute>  rt_slots_[2]{};
    std::atomic<uint32_t> active_rt_slot_{0u};
};

} /* namespace daw::matrix */

#endif /* DAW_ENGINE_PATCH_MATRIX_HPP */
