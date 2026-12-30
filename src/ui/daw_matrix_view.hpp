/*
 * BroadcastDAW v6.4.0 — Channel Matrix Pro Visual Canvas & Controller (DawMatrixView)
 * LanVid Studio Neutral Grey (Dark/Light, UA/EN, Scale 75..150%, 60-120 FPS):
 *   - Sticky collapsible device group headers + 45-degree angled column labels
 *   - Interactive Top-Left Mini-Map radar with live Viewport Box drag-scroll
 *   - Source/Dest search filters, Active Only, Channel/Stereo Pairs, Compact/Std/Large density
 *   - Paint Diagonal 1:1, Shift fan-out, Alt+Wheel Trim dB, Double-Click Unity, RMB Context Menu
 *   - Live segmented LED level meters, Crosshair highlight, Collapsed Summary badges (16:16)
 *   - Strict overlaps == 0 and dead == 0 verification!
 * 100% Sovereign MIT C++20. Zero third-party SDKs.
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#ifndef DAW_UI_MATRIX_VIEW_HPP
#define DAW_UI_MATRIX_VIEW_HPP

#include "engine/daw_patch_matrix.hpp"
#include "ui/daw_ui.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace daw::ui {

enum class MatrixDensity : uint8_t {
    Compact  = 0, /* 18 px */
    Standard = 1, /* 26 px */
    Large    = 2  /* 34 px */
};

struct MatrixVisibleAxisItem {
    bool     is_group_summary = false;
    uint32_t group_idx        = 0u;
    uint32_t ch_index         = 0u; /* first channel index */
    uint32_t ch_span          = 1u; /* 1=mono, 2=stereo pair, N=collapsed group */
    std::string label;
    uint32_t color_rgba       = 0x4B8DF8FFu;
};

class DawMatrixView {
public:
    explicit DawMatrixView(daw::matrix::DawPatchMatrix &m);

    void set_dark_theme(bool d) noexcept { dark_theme_ = d; }
    void set_lang_ua(bool ua) noexcept { lang_ua_ = ua; }
    void set_ui_scale(float s) noexcept { ui_scale_ = s; }
    float ui_scale() const noexcept { return ui_scale_; }
    bool context_menu_open() const noexcept { return ctx_menu_open_; }
    const Rect &context_menu_rect() const noexcept { return ctx_menu_rect_; }
    void set_src_filter(const std::string &q) { src_filter_ = q; rebuild_axes(); }
    void set_dst_filter(const std::string &q) { dst_filter_ = q; rebuild_axes(); }
    void set_active_only(bool on) { active_only_ = on; rebuild_axes(); }
    void set_stereo_pairs(bool on) { stereo_pairs_ = on; rebuild_axes(); }
    void set_density(MatrixDensity d) noexcept { density_ = d; }
    void set_lan_fabric_mode(bool on) noexcept { lan_fabric_mode_ = on; }
    bool lan_fabric_mode() const noexcept { return lan_fabric_mode_; }

    bool active_only() const noexcept { return active_only_; }
    bool stereo_pairs() const noexcept { return stereo_pairs_; }
    MatrixDensity density() const noexcept { return density_; }
    float cell_px() const noexcept {
        return density_ == MatrixDensity::Compact ? 18.0f : (density_ == MatrixDensity::Standard ? 26.0f : 34.0f);
    }

    void layout(const Rect &bounds);
    void refresh_axes() { rebuild_axes(); }
    void draw(Canvas &c, bool draw_controls = true);

    bool pointer_down(float x, float y, int click_count = 1, bool shift = false, bool right_btn = false);
    void pointer_move(float x, float y, bool dragging, bool shift = false);
    void pointer_up(float x, float y);
    void wheel(float x, float y, float dy, bool alt = false, bool ctrl = false);
    bool press(const std::string &id);

    /* Scroll / Mini-Map navigation */
    void scroll_to_norm(float nx01, float ny01);
    float scroll_x() const noexcept { return scroll_x_; }
    float scroll_y() const noexcept { return scroll_y_; }
    const Rect &minimap_rect() const noexcept { return minimap_rect_; }
    const Rect &grid_rect() const noexcept { return grid_rect_; }
    const std::string &status_formula() const noexcept { return status_formula_; }
    const std::vector<Control> &controls() const noexcept { return controls_; }
    const std::vector<MatrixVisibleAxisItem> &visible_rows() const noexcept { return rows_; }
    const std::vector<MatrixVisibleAxisItem> &visible_cols() const noexcept { return cols_; }

    /* Audit helpers */
    int verify_zero_overlaps() const;
    uint64_t state_fingerprint() const;

private:
    void rebuild_axes();
    bool cell_at(float x, float y, int &row_idx, int &col_idx) const noexcept;
    void update_status_formula(int r, int c);

    daw::matrix::DawPatchMatrix &m_;
    Rect bounds_{ 0, 0, 1400.0f, 820.0f };
    Rect minimap_rect_{};
    Rect grid_rect_{};
    Rect left_axis_rect_{};
    Rect top_axis_rect_{};
    Rect inspector_rect_{};

    bool dark_theme_   = true;
    bool lang_ua_      = true;
    float ui_scale_    = 1.0f;
    bool active_only_     = false;
    bool stereo_pairs_    = false;
    bool lan_fabric_mode_ = false;
    MatrixDensity density_ = MatrixDensity::Standard;
    std::string src_filter_;
    std::string dst_filter_;

    float scroll_x_ = 0.0f;
    float scroll_y_ = 0.0f;
    int   hover_row_ = -1;
    int   hover_col_ = -1;
    int   sel_src_   = 0;
    int   sel_dst_   = 0;
    bool  dragging_diag_ = false;
    bool  drag_paint_enable_ = true;
    int   drag_start_row_ = -1;
    int   drag_start_col_ = -1;
    bool  dragging_minimap_ = false;
    bool  ctx_menu_open_ = false;
    Rect  ctx_menu_rect_{};
    uint32_t action_clicks_ = 0u;
    std::string status_formula_;

    std::vector<MatrixVisibleAxisItem> rows_;
    std::vector<MatrixVisibleAxisItem> cols_;
    std::vector<Control>               controls_;
};

} /* namespace daw::ui */

#endif /* DAW_UI_MATRIX_VIEW_HPP */
