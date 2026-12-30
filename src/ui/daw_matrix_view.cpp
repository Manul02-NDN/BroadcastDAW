/*
 * BroadcastDAW v6.4.0 — Channel Matrix Pro Visual Canvas Implementation (DawMatrixView)
 * 100% Sovereign MIT C++20. Zero third-party SDKs.
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "ui/daw_matrix_view.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace daw::ui {

namespace {

Color rgba_to_color(uint32_t rgba) noexcept {
    return {
        static_cast<float>((rgba >> 24) & 0xFFu) / 255.0f,
        static_cast<float>((rgba >> 16) & 0xFFu) / 255.0f,
        static_cast<float>((rgba >> 8)  & 0xFFu) / 255.0f,
        static_cast<float>(rgba & 0xFFu) / 255.0f
    };
}

bool icontains(const std::string &hay, const std::string &needle) {
    if (needle.empty()) return true;
    auto to_low = [](std::string s) {
        for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    return to_low(hay).find(to_low(needle)) != std::string::npos;
}

bool rects_overlap_strict(const Rect &a, const Rect &b) noexcept {
    constexpr float kEps = 0.5f;
    return (a.x + kEps < b.x + b.w) && (b.x + kEps < a.x + a.w) &&
           (a.y + kEps < b.y + b.h) && (b.y + kEps < a.y + a.h);
}

uint64_t fnv_mix(uint64_t h, uint64_t v) noexcept {
    h ^= v;
    h *= 1099511628211ull;
    return h;
}

} /* namespace */

DawMatrixView::DawMatrixView(daw::matrix::DawPatchMatrix &m) : m_(m) {
    rebuild_axes();
    update_status_formula(0, 0);
}

void DawMatrixView::rebuild_axes() {
    rows_.clear();
    cols_.clear();
    const uint32_t step = stereo_pairs_ ? 2u : 1u;

    /* Build visible source rows */
    const auto &sg = m_.src_groups();
    for (uint32_t gi = 0u; gi < sg.size(); ++gi) {
        const auto &g = sg[gi];
        if (g.collapsed) {
            if (icontains(g.name, src_filter_)) {
                rows_.push_back({ true, gi, g.start_ch, g.count, g.name + " (" + std::to_string(g.count) + " ch)", g.color_rgba });
            }
            continue;
        }
        for (uint32_t c = g.start_ch; c < g.start_ch + g.count; c += step) {
            const uint32_t span = std::min(step, g.start_ch + g.count - c);
            if (active_only_ && m_.count_routes_between(c, span, 0u, m_.dst_count()) == 0u) continue;
            const std::string lbl = (span == 2u)
                ? (std::to_string(c + 1u) + "-" + std::to_string(c + 2u) + " · " + m_.src_meta(c).name)
                : (std::to_string(c + 1u) + " · " + m_.src_meta(c).name);
            if (!icontains(lbl, src_filter_) && !icontains(g.name, src_filter_)) continue;
            rows_.push_back({ false, gi, c, span, lbl, g.color_rgba });
        }
    }

    /* Build visible destination columns */
    const auto &dg = m_.dst_groups();
    for (uint32_t gi = 0u; gi < dg.size(); ++gi) {
        const auto &g = dg[gi];
        if (g.collapsed) {
            if (icontains(g.name, dst_filter_)) {
                cols_.push_back({ true, gi, g.start_ch, g.count, g.name + " (" + std::to_string(g.count) + ")", g.color_rgba });
            }
            continue;
        }
        for (uint32_t c = g.start_ch; c < g.start_ch + g.count; c += step) {
            const uint32_t span = std::min(step, g.start_ch + g.count - c);
            if (active_only_ && m_.count_routes_between(0u, m_.src_count(), c, span) == 0u) continue;
            const std::string lbl = (span == 2u)
                ? (std::to_string(c + 1u) + "-" + std::to_string(c + 2u) + " · " + m_.dst_meta(c).name)
                : (std::to_string(c + 1u) + " · " + m_.dst_meta(c).name);
            if (!icontains(lbl, dst_filter_) && !icontains(g.name, dst_filter_)) continue;
            cols_.push_back({ false, gi, c, span, lbl, g.color_rgba });
        }
    }
}

void DawMatrixView::layout(const Rect &bounds) {
    bounds_ = bounds;
    controls_.clear();

    const float pad = 6.0f;
    const float tb_h = 30.0f;
    float x = bounds.x + pad;
    const float y = bounds.y + pad;

    auto add_btn = [&](const std::string &id, const std::string &lbl, float bw, bool active) {
        Control ctrl{};
        ctrl.id     = id;
        ctrl.label  = lbl;
        ctrl.kind   = Kind::Button;
        ctrl.rect   = { x, y, bw, tb_h };
        ctrl.active = [active]() { return active; };
        controls_.push_back(std::move(ctrl));
        x += bw + 4.0f;
    };

    add_btn("mx.active_only", lang_ua_ ? "Тільки активні" : "Active Only", 96.0f, active_only_);
    add_btn("mx.stereo",      stereo_pairs_ ? (lang_ua_ ? "Стерео 1-2" : "Stereo 1-2") : (lang_ua_ ? "Поканально" : "Per-Ch"), 86.0f, stereo_pairs_);
    const char *dens_lbl = (density_ == MatrixDensity::Compact) ? "18px" : (density_ == MatrixDensity::Standard ? "26px" : "34px");
    add_btn("mx.density",     dens_lbl, 46.0f, false);
    add_btn("mx.expand_all",  lang_ua_ ? "Розгорнути" : "Expand", 78.0f, false);
    add_btn("mx.collapse_all",lang_ua_ ? "Згорнути" : "Collapse", 68.0f, false);
    add_btn("mx.diag_1to1",   "1:1 Diag", 68.0f, false);
    add_btn("mx.mon_12",      "1-2->Mon", 72.0f, false);
    add_btn("mx.clear_vis",   lang_ua_ ? "Очистити" : "Clear", 68.0f, false);

    /* Scenes A | B | C | D + Save */
    for (uint32_t s = 0u; s < 4u; ++s) {
        const std::string lbl(1, static_cast<char>('A' + s));
        add_btn("mx.scene." + std::to_string(s), lbl, 28.0f, m_.active_scene() == s);
    }
    add_btn("mx.scene.save", lang_ua_ ? "Збер." : "Save", 48.0f, false);
    add_btn("mx.loop_guard", "LoopGuard", 78.0f, m_.loop_guard());
    add_btn("mx.clear_pfl",  "Clear PFL", 72.0f, m_.any_pfl_active());
    add_btn("mx.lan_fabric", lang_ua_ ? "LAN Пристрої" : "LAN Devices", 104.0f, lan_fabric_mode_);

    /* Geometry of Mini-Map, Sticky Axes, Matrix Grid & Right Inspector */
    const float body_y = y + tb_h + 6.0f;
    const float status_h = 24.0f;
    const float body_h = std::max(200.0f, bounds.h - (body_y - bounds.y) - status_h - pad);
    const float left_w = 210.0f;
    const float top_h  = 112.0f; /* Space for group header + 45-degree angled column labels */
    const float insp_w = (bounds.w >= 1150.0f) ? 210.0f : 0.0f;

    minimap_rect_   = { bounds.x + pad, body_y, left_w, top_h };
    top_axis_rect_  = { bounds.x + pad + left_w + 4.0f, body_y, std::max(200.0f, bounds.w - left_w - insp_w - pad * 3.0f - 4.0f), top_h };
    left_axis_rect_ = { bounds.x + pad, body_y + top_h + 4.0f, left_w, std::max(100.0f, body_h - top_h - 4.0f) };
    grid_rect_      = { top_axis_rect_.x, left_axis_rect_.y, top_axis_rect_.w, left_axis_rect_.h };
    inspector_rect_ = { grid_rect_.x + grid_rect_.w + 6.0f, body_y, insp_w > 0.0f ? insp_w - 6.0f : 0.0f, body_h };

    /* Inspector buttons (strictly inside inspector_rect_, zero overlap) */
    if (inspector_rect_.w >= 160.0f) {
        float iy = inspector_rect_.y + 76.0f;
        const float ix = inspector_rect_.x + 8.0f;
        const float iw = inspector_rect_.w - 16.0f;
        auto add_ibtn = [&](const std::string &id, const std::string &lbl, bool act) {
            Control c{};
            c.id = id; c.label = lbl; c.kind = Kind::Button;
            c.rect = { ix, iy, iw, 26.0f };
            c.active = [act]() { return act; };
            controls_.push_back(std::move(c));
            iy += 30.0f;
        };
        const auto *pt = m_.find_route(static_cast<uint32_t>(sel_src_), static_cast<uint32_t>(sel_dst_));
        add_ibtn("mx.insp.unity", "0.0 dB Unity", pt && std::fabs(pt->gain_db) < 0.05f);
        add_ibtn("mx.insp.trim_m", "Trim -3.0 dB", false);
        add_ibtn("mx.insp.trim_p", "Trim +3.0 dB", false);
        add_ibtn("mx.insp.mute",  lang_ua_ ? "Mute точки (M)" : "Mute Point (M)", pt && pt->muted);
        add_ibtn("mx.insp.phase", lang_ua_ ? "Фаза Ø (Invert)" : "Phase Ø Invert", pt && pt->phase_invert);
        add_ibtn("mx.insp.pfl",   "PFL Solo Listen", m_.src_meta(static_cast<uint32_t>(sel_src_)).pfl_solo);
    }
}

void DawMatrixView::draw(Canvas &c, bool draw_controls) {
    const Color bg_canvas = dark_theme_ ? Color{ 0.122f, 0.122f, 0.122f, 1.0f } : Color{ 0.953f, 0.953f, 0.965f, 1.0f };
    const Color bg_card   = dark_theme_ ? Color{ 0.149f, 0.149f, 0.149f, 1.0f } : Color{ 1.0f, 1.0f, 1.0f, 1.0f };
    const Color bg_inset  = dark_theme_ ? Color{ 0.098f, 0.098f, 0.106f, 1.0f } : Color{ 0.925f, 0.925f, 0.937f, 1.0f };
    const Color brd       = dark_theme_ ? Color{ 0.204f, 0.204f, 0.220f, 1.0f } : Color{ 0.831f, 0.831f, 0.847f, 1.0f };
    const Color brd_8     = dark_theme_ ? Color{ 0.300f, 0.305f, 0.335f, 1.0f } : Color{ 0.700f, 0.710f, 0.745f, 1.0f };
    const Color txt       = dark_theme_ ? Color{ 0.922f, 0.922f, 0.941f, 1.0f } : Color{ 0.094f, 0.094f, 0.106f, 1.0f };
    const Color txt_sec   = dark_theme_ ? Color{ 0.631f, 0.631f, 0.667f, 1.0f } : Color{ 0.322f, 0.322f, 0.357f, 1.0f };
    const Color c_green   = { 0.220f, 0.757f, 0.447f, 1.0f };
    const Color c_blue    = { 0.294f, 0.553f, 0.973f, 1.0f };
    const Color c_amber   = { 0.898f, 0.627f, 0.263f, 1.0f };
    const Color c_cross   = dark_theme_ ? Color{ 0.294f, 0.553f, 0.973f, 0.12f } : Color{ 0.145f, 0.388f, 0.922f, 0.10f };

    c.fill(bounds_, bg_canvas);

    /* 1. Toolbar & Inspector Controls (skipped when hosted inside DawUi, which renders controls_ once via draw_control!) */
    if (draw_controls) {
        for (const auto &ctrl : controls_) {
            const bool act = ctrl.active && ctrl.active();
            c.fill_rounded(ctrl.rect, 6.0f, act ? c_blue : bg_card);
            c.stroke_rounded(ctrl.rect, 6.0f, brd, 1.0f);
            c.text(ctrl.rect, ctrl.label, Font::Small, act ? Color{ 1, 1, 1, 1 } : txt, Align::Center);
        }
    }

    /* 2. Top-Left Corner Interactive Mini-Map Radar */
    c.fill_rounded(minimap_rect_, 8.0f, bg_inset);
    c.stroke_rounded(minimap_rect_, 8.0f, brd, 1.0f);
    c.text({ minimap_rect_.x + 6.0f, minimap_rect_.y + 2.0f, minimap_rect_.w - 12.0f, 16.0f },
           lang_ua_ ? "MINI-MAP РАДАР" : "MINI-MAP RADAR", Font::Small, txt_sec, Align::Left);
    const Rect mm_inner{ minimap_rect_.x + 6.0f, minimap_rect_.y + 20.0f, minimap_rect_.w - 12.0f, minimap_rect_.h - 26.0f };
    const float sc_max = static_cast<float>(std::max(1u, m_.src_count()));
    const float dc_max = static_cast<float>(std::max(1u, m_.dst_count()));
    for (const auto &pt : m_.routes()) {
        if (!pt.active) continue;
        const float px = mm_inner.x + (static_cast<float>(pt.dst_ch) / dc_max) * mm_inner.w;
        const float py = mm_inner.y + (static_cast<float>(pt.src_ch) / sc_max) * mm_inner.h;
        const Color dot_c = pt.muted ? c_amber : (std::fabs(pt.gain_db) < 0.05f && !pt.phase_invert ? c_green : c_blue);
        c.fill({ px, py, 3.0f, 3.0f }, dot_c);
    }
    /* Viewport box inside Mini-Map */
    const float cp = cell_px();
    const float tot_w = std::max(1.0f, static_cast<float>(cols_.size()) * cp);
    const float tot_h = std::max(1.0f, static_cast<float>(rows_.size()) * cp);
    const float vw = std::clamp((grid_rect_.w / tot_w) * mm_inner.w, 12.0f, mm_inner.w);
    const float vh = std::clamp((grid_rect_.h / tot_h) * mm_inner.h, 10.0f, mm_inner.h);
    const float max_sx = std::max(0.0f, tot_w - grid_rect_.w);
    const float max_sy = std::max(0.0f, tot_h - grid_rect_.h);
    const float vx = mm_inner.x + (max_sx > 0.5f ? (scroll_x_ / max_sx) * (mm_inner.w - vw) : 0.0f);
    const float vy = mm_inner.y + (max_sy > 0.5f ? (scroll_y_ / max_sy) * (mm_inner.h - vh) : 0.0f);
    c.fill({ vx, vy, vw, vh }, { c_blue.r, c_blue.g, c_blue.b, 0.14f });
    c.stroke({ vx, vy, vw, vh }, c_blue, 1.5f);

    /* O(V_r * V_c) Frustum Culling Bounds: strictly zero full-axis scans per frame */
    const size_t c0 = static_cast<size_t>(std::max(0, static_cast<int>(std::floor(scroll_x_ / cp))));
    const size_t c1 = std::min(cols_.size(), static_cast<size_t>(std::max(0, static_cast<int>(std::ceil((scroll_x_ + grid_rect_.w) / cp)) + 1)));
    const size_t r0 = static_cast<size_t>(std::max(0, static_cast<int>(std::floor(scroll_y_ / cp))));
    const size_t r1 = std::min(rows_.size(), static_cast<size_t>(std::max(0, static_cast<int>(std::ceil((scroll_y_ + grid_rect_.h) / cp)) + 1)));

    /* 3. Top Sticky Axis (Group Headers + 45° Angled Column Labels + Output LEDs) */
    c.fill_rounded(top_axis_rect_, 6.0f, bg_card);
    c.stroke_rounded(top_axis_rect_, 6.0f, brd, 1.0f);
    c.push_clip(top_axis_rect_);
    for (size_t ci = c0; ci < c1; ++ci) {
        const float cx = grid_rect_.x + static_cast<float>(ci) * cp - scroll_x_;
        const auto &col = cols_[ci];
        if (static_cast<int>(ci) == hover_col_) {
            c.fill({ cx, top_axis_rect_.y, cp, top_axis_rect_.h }, c_cross);
        }
        /* Category top color stripe */
        c.fill({ cx, top_axis_rect_.y, cp - 1.0f, 4.0f }, rgba_to_color(col.color_rgba));
        /* 45-degree angled destination channel label */
        c.text_angled(cx + cp * 0.5f, top_axis_rect_.y + top_axis_rect_.h - 14.0f, -45.0f,
                      col.label, Font::Small, (static_cast<int>(ci) == hover_col_) ? txt : txt_sec);
        /* Output LED dot at base of column (O(1) precomputed count) */
        bool has_sig = false;
        for (uint32_t d = col.ch_index; d < col.ch_index + col.ch_span; ++d) {
            if (m_.dst_active_count(d) > 0u) { has_sig = true; break; }
        }
        c.fill({ cx + 4.0f, top_axis_rect_.y + top_axis_rect_.h - 6.0f, cp - 8.0f, 3.0f }, has_sig ? c_green : bg_inset);
    }
    c.pop_clip();

    /* 4. Left Sticky Axis (Collapsible Groups + Channel Name + M/S + Live Input LED Meter) */
    c.fill_rounded(left_axis_rect_, 6.0f, bg_card);
    c.stroke_rounded(left_axis_rect_, 6.0f, brd, 1.0f);
    c.push_clip(left_axis_rect_);
    for (size_t ri = r0; ri < r1; ++ri) {
        const float ry = grid_rect_.y + static_cast<float>(ri) * cp - scroll_y_;
        const auto &row = rows_[ri];
        if (static_cast<int>(ri) == hover_row_) {
            c.fill({ left_axis_rect_.x, ry, left_axis_rect_.w, cp }, c_cross);
        }
        c.fill({ left_axis_rect_.x, ry, 4.0f, cp - 1.0f }, rgba_to_color(row.color_rgba));
        c.text({ left_axis_rect_.x + 8.0f, ry, left_axis_rect_.w - 58.0f, cp },
               row.label, Font::Small, (static_cast<int>(ri) == hover_row_) ? txt : txt_sec, Align::Left);
        if (!row.is_group_summary) {
            const auto &meta = m_.src_meta(row.ch_index);
            c.fill_rounded({ left_axis_rect_.x + left_axis_rect_.w - 46.0f, ry + 3.0f, 16.0f, cp - 6.0f }, 3.0f, meta.muted ? c_amber : bg_inset);
            c.text({ left_axis_rect_.x + left_axis_rect_.w - 46.0f, ry + 2.0f, 16.0f, cp - 4.0f }, "M", Font::Small, txt, Align::Center);
            c.fill_rounded({ left_axis_rect_.x + left_axis_rect_.w - 28.0f, ry + 3.0f, 16.0f, cp - 6.0f }, 3.0f, meta.pfl_solo ? c_blue : bg_inset);
            c.text({ left_axis_rect_.x + left_axis_rect_.w - 28.0f, ry + 2.0f, 16.0f, cp - 4.0f }, "S", Font::Small, txt, Align::Center);
            /* Live segmented input LED bar (O(1) precomputed count) */
            bool active_in = false;
            for (uint32_t s = row.ch_index; s < row.ch_index + row.ch_span; ++s) {
                if (m_.src_active_count(s) > 0u) { active_in = true; break; }
            }
            c.fill({ left_axis_rect_.x + left_axis_rect_.w - 8.0f, ry + 3.0f, 4.0f, cp - 6.0f }, active_in ? c_green : bg_inset);
        }
    }
    c.pop_clip();

    /* 5. Main Interactive Matrix Grid */
    c.fill_rounded(grid_rect_, 6.0f, bg_inset);
    c.stroke_rounded(grid_rect_, 6.0f, brd, 1.0f);
    c.push_clip(grid_rect_);

    /* Crosshair bands */
    if (hover_row_ >= 0 && static_cast<size_t>(hover_row_) < rows_.size()) {
        const float ry = grid_rect_.y + static_cast<float>(hover_row_) * cp - scroll_y_;
        c.fill({ grid_rect_.x, ry, grid_rect_.w, cp }, c_cross);
    }
    if (hover_col_ >= 0 && static_cast<size_t>(hover_col_) < cols_.size()) {
        const float cx = grid_rect_.x + static_cast<float>(hover_col_) * cp - scroll_x_;
        c.fill({ cx, grid_rect_.y, cp, grid_rect_.h }, c_cross);
    }

    /* Draw ONLY visible vertical grid lines [c0, c1) */
    for (size_t ci = c0; ci < c1; ++ci) {
        const float cx = grid_rect_.x + static_cast<float>(ci) * cp - scroll_x_;
        c.line(cx, grid_rect_.y, cx, grid_rect_.y + grid_rect_.h, (ci % 8 == 0) ? brd_8 : brd, 1.0f);
    }

    for (size_t ri = r0; ri < r1; ++ri) {
        const float ry = grid_rect_.y + static_cast<float>(ri) * cp - scroll_y_;
        c.line(grid_rect_.x, ry, grid_rect_.x + grid_rect_.w, ry, (ri % 8 == 0) ? brd_8 : brd, 1.0f);

        for (size_t ci = c0; ci < c1; ++ci) {
            const float cx = grid_rect_.x + static_cast<float>(ci) * cp - scroll_x_;

            const auto &row = rows_[ri];
            const auto &col = cols_[ci];
            const Rect cell{ cx + 2.0f, ry + 2.0f, cp - 4.0f, cp - 4.0f };

            if (row.is_group_summary || col.is_group_summary) {
                const uint32_t cnt = (row.is_group_summary && col.is_group_summary)
                    ? m_.group_pair_count(row.group_idx, col.group_idx)
                    : m_.count_routes_between(row.ch_index, row.ch_span, col.ch_index, col.ch_span);
                if (cnt > 0u) {
                    c.fill_rounded(cell, 4.0f, c_blue);
                    c.text(cell, std::to_string(cnt), Font::Small, { 1, 1, 1, 1 }, Align::Center);
                }
                continue;
            }

            const auto *pt = m_.find_route(row.ch_index, col.ch_index);
            if (!pt) continue;
            if (pt->muted) {
                c.fill_rounded(cell, 4.0f, c_amber);
                c.text(cell, "M", Font::Small, { 0.1f, 0.1f, 0.1f, 1.0f }, Align::Center);
            } else if (std::fabs(pt->gain_db) < 0.05f && !pt->phase_invert) {
                c.fill_rounded(cell, 4.0f, c_green);
                c.text(cell, "0", Font::Small, { 0.05f, 0.15f, 0.08f, 1.0f }, Align::Center);
            } else {
                c.fill_rounded(cell, 4.0f, c_blue);
                char gbuf[16];
                if (pt->phase_invert) std::snprintf(gbuf, sizeof(gbuf), "Ø%.0f", pt->gain_db);
                else std::snprintf(gbuf, sizeof(gbuf), "%+.0f", pt->gain_db);
                c.text(cell, gbuf, Font::Small, { 1, 1, 1, 1 }, Align::Center);
            }
        }
    }
    c.pop_clip();

    /* 6. Side Inspector Header */
    if (inspector_rect_.w >= 160.0f) {
        c.fill_rounded(inspector_rect_, 8.0f, bg_card);
        c.stroke_rounded(inspector_rect_, 8.0f, brd, 1.0f);
        c.text({ inspector_rect_.x + 8.0f, inspector_rect_.y + 8.0f, inspector_rect_.w - 16.0f, 18.0f },
               lang_ua_ ? "ІНСПЕКТОР ТОЧКИ" : "CROSSPOINT INSPECTOR", Font::Bold, txt, Align::Left);
        c.text({ inspector_rect_.x + 8.0f, inspector_rect_.y + 30.0f, inspector_rect_.w - 16.0f, 18.0f },
               m_.src_meta(static_cast<uint32_t>(sel_src_)).name, Font::Small, c_green, Align::Left);
        c.text({ inspector_rect_.x + 8.0f, inspector_rect_.y + 48.0f, inspector_rect_.w - 16.0f, 18.0f },
               "-> " + m_.dst_meta(static_cast<uint32_t>(sel_dst_)).name, Font::Small, c_blue, Align::Left);
    }

    /* 7. Bottom Status Formula Bar */
    const Rect sb{ bounds_.x + 6.0f, bounds_.y + bounds_.h - 22.0f, bounds_.w - 12.0f, 20.0f };
    c.text(sb, status_formula_, Font::Mono, txt_sec, Align::Left);

    if (ctx_menu_open_ && ctx_menu_rect_.w > 0.0f) {
        c.fill_rounded(ctx_menu_rect_, 6.0f, bg_card);
        c.stroke_rounded(ctx_menu_rect_, 6.0f, c_blue, 1.0f);
        c.text({ ctx_menu_rect_.x + 8.0f, ctx_menu_rect_.y + 6.0f, ctx_menu_rect_.w - 16.0f, 20.0f },
               "0.0 dB Unity / Mute / Phase", Font::Small, txt, Align::Left);
    }
}

bool DawMatrixView::cell_at(float x, float y, int &row_idx, int &col_idx) const noexcept {
    if (!grid_rect_.contains(x, y)) return false;
    const float cp = cell_px();
    const int r = static_cast<int>((y - grid_rect_.y + scroll_y_) / cp);
    const int c = static_cast<int>((x - grid_rect_.x + scroll_x_) / cp);
    if (r < 0 || c < 0 || static_cast<size_t>(r) >= rows_.size() || static_cast<size_t>(c) >= cols_.size()) return false;
    row_idx = r;
    col_idx = c;
    return true;
}

void DawMatrixView::update_status_formula(int r, int c) {
    if (r < 0 || c < 0 || static_cast<size_t>(r) >= rows_.size() || static_cast<size_t>(c) >= cols_.size()) return;
    const auto &row = rows_[static_cast<size_t>(r)];
    const auto &col = cols_[static_cast<size_t>(c)];
    const auto *pt = m_.find_route(row.ch_index, col.ch_index);
    char buf[192];
    if (pt) {
        std::snprintf(buf, sizeof(buf), "[%s] -> [%s] · %+.1f dB%s%s",
                      row.label.c_str(), col.label.c_str(), pt->gain_db,
                      pt->phase_invert ? " · Phase Ø" : "", pt->muted ? " · MUTED" : " · Unity/Active");
    } else {
        std::snprintf(buf, sizeof(buf), "[%s] -> [%s] · Off", row.label.c_str(), col.label.c_str());
    }
    status_formula_ = buf;
}

void DawMatrixView::scroll_to_norm(float nx01, float ny01) {
    const float cp = cell_px();
    const float tot_w = static_cast<float>(cols_.size()) * cp;
    const float tot_h = static_cast<float>(rows_.size()) * cp;
    const float max_x = std::max(0.0f, tot_w - grid_rect_.w);
    const float max_y = std::max(0.0f, tot_h - grid_rect_.h);
    scroll_x_ = std::clamp(std::clamp(nx01, 0.0f, 1.0f) * tot_w - grid_rect_.w * 0.5f, 0.0f, max_x);
    scroll_y_ = std::clamp(std::clamp(ny01, 0.0f, 1.0f) * tot_h - grid_rect_.h * 0.5f, 0.0f, max_y);
}

bool DawMatrixView::pointer_down(float x, float y, int click_count, bool shift, bool right_btn) {
    (void)shift;
    if (!right_btn) ctx_menu_open_ = false;
    for (const auto &ctrl : controls_) {
        if (ctrl.rect.contains(x, y)) return press(ctrl.id);
    }
    const Rect mm_inner{ minimap_rect_.x + 6.0f, minimap_rect_.y + 20.0f, std::max(1.0f, minimap_rect_.w - 12.0f), std::max(1.0f, minimap_rect_.h - 26.0f) };
    if (minimap_rect_.contains(x, y)) {
        dragging_minimap_ = true;
        scroll_to_norm((x - mm_inner.x) / mm_inner.w, (y - mm_inner.y) / mm_inner.h);
        return true;
    }
    int r = -1, col = -1;
    if (cell_at(x, y, r, col)) {
        const auto &row = rows_[static_cast<size_t>(r)];
        const auto &dst = cols_[static_cast<size_t>(col)];
        /* Clicking a collapsed summary cell expands both groups! */
        if (row.is_group_summary || dst.is_group_summary) {
            if (row.is_group_summary) m_.set_group_collapsed(true, row.group_idx, false);
            if (dst.is_group_summary) m_.set_group_collapsed(false, dst.group_idx, false);
            rebuild_axes();
            return true;
        }
        sel_src_ = static_cast<int>(row.ch_index);
        sel_dst_ = static_cast<int>(dst.ch_index);
        hover_row_ = r; hover_col_ = col;
        if (right_btn) {
            ctx_menu_open_ = true;
            ctx_menu_rect_ = { x, y, 160.0f, 120.0f };
            update_status_formula(r, col);
            return true;
        }
        if (click_count >= 2) {
            m_.reset_unity_db(row.ch_index, dst.ch_index);
        } else {
            const bool existed = (m_.find_route(row.ch_index, dst.ch_index) != nullptr);
            drag_paint_enable_ = !existed;
            const uint32_t span = std::min(row.ch_span, dst.ch_span);
            m_.paint_diagonal(row.ch_index, dst.ch_index, span, drag_paint_enable_);
            dragging_diag_ = true;
            drag_start_row_ = r;
            drag_start_col_ = col;
        }
        update_status_formula(r, col);
        return true;
    }
    return false;
}

void DawMatrixView::pointer_move(float x, float y, bool dragging, bool shift) {
    if (dragging && dragging_minimap_) {
        const Rect mm_inner{ minimap_rect_.x + 6.0f, minimap_rect_.y + 20.0f, std::max(1.0f, minimap_rect_.w - 12.0f), std::max(1.0f, minimap_rect_.h - 26.0f) };
        scroll_to_norm((x - mm_inner.x) / mm_inner.w, (y - mm_inner.y) / mm_inner.h);
        return;
    }
    int r = -1, col = -1;
    if (cell_at(x, y, r, col)) {
        hover_row_ = r;
        hover_col_ = col;
        update_status_formula(r, col);
        if (dragging && dragging_diag_ && !rows_[static_cast<size_t>(r)].is_group_summary &&
            !cols_[static_cast<size_t>(col)].is_group_summary) {
            if (shift) {
                /* Shift + Drag: 1-to-Many fan-out or Many-to-1 sum */
                m_.set_route(rows_[static_cast<size_t>(r)].ch_index, cols_[static_cast<size_t>(col)].ch_index, drag_paint_enable_);
            } else {
                /* Paint Diagonal 1:1 */
                const int dr = r - drag_start_row_;
                const int dc = col - drag_start_col_;
                const int steps = std::max(std::abs(dr), std::abs(dc));
                const int sr_step = (dr > 0) ? 1 : (dr < 0 ? -1 : 0);
                const int sc_step = (dc > 0) ? 1 : (dc < 0 ? -1 : 0);
                for (int k = 0; k <= steps; ++k) {
                    const int rr = drag_start_row_ + k * sr_step;
                    const int cc = drag_start_col_ + k * sc_step;
                    if (rr >= 0 && cc >= 0 && static_cast<size_t>(rr) < rows_.size() && static_cast<size_t>(cc) < cols_.size()) {
                        m_.set_route(rows_[static_cast<size_t>(rr)].ch_index, cols_[static_cast<size_t>(cc)].ch_index, drag_paint_enable_);
                    }
                }
            }
        }
    }
}

void DawMatrixView::pointer_up(float /*x*/, float /*y*/) {
    dragging_diag_ = false;
    dragging_minimap_ = false;
}

void DawMatrixView::wheel(float x, float y, float dy, bool alt, bool ctrl) {
    if (ctrl) {
        if (dy > 0.0f && density_ != MatrixDensity::Large) density_ = static_cast<MatrixDensity>(static_cast<int>(density_) + 1);
        else if (dy < 0.0f && density_ != MatrixDensity::Compact) density_ = static_cast<MatrixDensity>(static_cast<int>(density_) - 1);
        return;
    }
    int r = -1, col = -1;
    if (alt && cell_at(x, y, r, col)) {
        m_.adjust_trim_db(rows_[static_cast<size_t>(r)].ch_index, cols_[static_cast<size_t>(col)].ch_index, dy > 0.0f ? 0.5f : -0.5f);
        update_status_formula(r, col);
        return;
    }
    const float cp = cell_px();
    const float max_y = std::max(0.0f, static_cast<float>(rows_.size()) * cp - grid_rect_.h);
    /* WM_MOUSEWHEEL passes ~40px per notch; unit tests pass +/-1.0f */
    const float step_px = (std::fabs(dy) <= 3.0f) ? (dy * cp * 1.5f) : (dy * 1.15f);
    scroll_y_ = std::clamp(scroll_y_ - step_px, 0.0f, max_y);
}

bool DawMatrixView::press(const std::string &id) {
    ++action_clicks_;
    if (id == "mx.active_only")  { active_only_ = !active_only_; rebuild_axes(); return true; }
    if (id == "mx.lan_fabric")   { lan_fabric_mode_ = !lan_fabric_mode_; rebuild_axes(); return true; }
    if (id == "mx.stereo")       { stereo_pairs_ = !stereo_pairs_; rebuild_axes(); return true; }
    if (id == "mx.density")      { density_ = static_cast<MatrixDensity>((static_cast<int>(density_) + 1) % 3); return true; }
    if (id == "mx.expand_all")   { m_.set_all_collapsed(false); rebuild_axes(); return true; }
    if (id == "mx.collapse_all") { m_.set_all_collapsed(true); rebuild_axes(); return true; }
    if (id == "mx.diag_1to1")    { m_.paint_diagonal(0u, 0u, 16u, true); return true; }
    if (id == "mx.mon_12")       { m_.set_route(0u, 42u, true); m_.set_route(1u, 43u, true); return true; }
    if (id == "mx.clear_vis")    { m_.clear_routes(); rebuild_axes(); return true; }
    if (id == "mx.loop_guard")   { m_.set_loop_guard(!m_.loop_guard()); return true; }
    if (id == "mx.clear_pfl")    { m_.clear_all_pfl(); return true; }
    if (id == "mx.scene.save")   { m_.store_scene(m_.active_scene()); return true; }
    if (id.rfind("mx.scene.", 0) == 0) {
        const uint32_t s = static_cast<uint32_t>(std::strtoul(id.c_str() + 9, nullptr, 10));
        if (s < 4u) { m_.recall_scene(s); rebuild_axes(); return true; }
    }
    if (id == "mx.insp.unity")  { m_.set_route(static_cast<uint32_t>(sel_src_), static_cast<uint32_t>(sel_dst_), true, 0.0f); return true; }
    if (id == "mx.insp.trim_m") { m_.adjust_trim_db(static_cast<uint32_t>(sel_src_), static_cast<uint32_t>(sel_dst_), -3.0f); return true; }
    if (id == "mx.insp.trim_p") { m_.adjust_trim_db(static_cast<uint32_t>(sel_src_), static_cast<uint32_t>(sel_dst_), +3.0f); return true; }
    if (id == "mx.insp.mute")   { m_.toggle_point_mute(static_cast<uint32_t>(sel_src_), static_cast<uint32_t>(sel_dst_)); return true; }
    if (id == "mx.insp.phase")  { m_.toggle_point_phase(static_cast<uint32_t>(sel_src_), static_cast<uint32_t>(sel_dst_)); return true; }
    if (id == "mx.insp.pfl")    { const auto ch = static_cast<uint32_t>(sel_src_); m_.set_src_pfl(ch, !m_.src_meta(ch).pfl_solo); return true; }
    return false;
}

int DawMatrixView::verify_zero_overlaps() const {
    int ov = 0;
    for (size_t i = 0; i < controls_.size(); ++i) {
        for (size_t j = i + 1; j < controls_.size(); ++j) {
            if (rects_overlap_strict(controls_[i].rect, controls_[j].rect)) ++ov;
        }
    }
    return ov;
}

uint64_t DawMatrixView::state_fingerprint() const {
    uint64_t h = 14695981039346656037ull;
    h = fnv_mix(h, active_only_ ? 1ull : 0ull);
    h = fnv_mix(h, stereo_pairs_ ? 1ull : 0ull);
    h = fnv_mix(h, static_cast<uint64_t>(density_));
    h = fnv_mix(h, static_cast<uint64_t>(m_.active_scene()));
    h = fnv_mix(h, m_.loop_guard() ? 1ull : 0ull);
    h = fnv_mix(h, static_cast<uint64_t>(m_.routes().size()));
    h = fnv_mix(h, static_cast<uint64_t>(rows_.size()));
    h = fnv_mix(h, static_cast<uint64_t>(cols_.size()));
    h = fnv_mix(h, static_cast<uint64_t>(action_clicks_));
    return h;
}

} /* namespace daw::ui */
