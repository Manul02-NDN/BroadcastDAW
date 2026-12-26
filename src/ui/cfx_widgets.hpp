/*
 * ChronoFX Studio Visual UI — Tactile Vector Widgets (Knobs, VU/Peak Meters, Mod Drawer, Unit Parser)
 * LanVid Studio Neutral Grey Design System (Dark/Light, UA/EN, 75%..150% Scale, 0 third-party deps)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#ifndef CFX_WIDGETS_HPP
#define CFX_WIDGETS_HPP

#include "ui/daw_ui.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace daw::ui {

struct CfxTheme {
    bool  dark = true;
    Color bg_window{};
    Color bg_panel{};
    Color bg_inset{};
    Color bg_pill{};
    Color bg_pill_active{};
    Color border{};
    Color text_primary{};
    Color text_secondary{};
    Color text_muted{};
    Color blue{};
    Color green{};
    Color amber{};
    Color red{};
    Color cyan{};
    Color purple{};
    Color grid{};
};

const CfxTheme &cfx_theme(bool dark) noexcept;

enum class CfxUnit : uint8_t {
    Plain = 0,
    Hz    = 1,
    dB    = 2,
    Ms    = 3,
    Pct   = 4,
    Ratio = 5,
    Semi  = 6,
    Ohm   = 7
};

/* Parse user keyboard text ("2.5k" -> 2500, "-4.5 dB" -> -4.5, "1/8" -> 0.5, "50%" -> 0.5) */
bool parse_cfx_value_text(const std::string &text, CfxUnit unit, float min_v, float max_v, float &out_val) noexcept;
std::string format_cfx_value(float val, CfxUnit unit);

struct CfxRotaryKnob {
    std::string id;
    std::string label_en;
    std::string label_ua;
    uint32_t    param_idx = 0u;
    float       min_v     = 0.0f;
    float       max_v     = 1.0f;
    float       def_v     = 0.5f;
    float       value     = 0.5f;
    CfxUnit     unit      = CfxUnit::Plain;
    Rect        rect{};
    Rect        label_rect{}; /* clickable numeric field for inline keyboard entry */
    Color       accent{ 0.39f, 0.56f, 0.89f, 1.0f };
    /* Live modulation visualization */
    float       mod_depth = 0.0f; /* -1..+1 */
    float       mod_live  = 0.0f; /* current modulated offset */
    int         mod_src   = -1;   /* 0=Env1, 1=Env2, 2=LFO1, 3=LFO2, -1=none */
};

struct CfxModLink {
    int      mod_src   = 0; /* 0=Env1, 1=Env2, 2=LFO1, 3=LFO2 */
    uint32_t param_idx = 0u;
    float    depth     = 0.35f;
};

struct CfxModSourceUi {
    std::string id;
    std::string name;
    int         src_idx   = 0; /* 0..3 */
    int         lfo_shape = 0; /* 0=Sine, 1=Tri, 2=Saw, 3=S&H */
    float       rate_hz   = 1.5f;
    bool        bpm_sync  = true;
    float       live_val  = 0.0f;
    Rect        card_rect{};
    Rect        drag_handle{}; /* ⊕ Drag-and-Drop handle */
};

/* Vector drawing helpers (pure daw::ui::Canvas — renders on Direct2D, CoreGraphics & headless tests) */
void draw_cfx_knob(Canvas &c, const CfxTheme &th, const CfxRotaryKnob &k, bool ua, bool editing, const std::string &edit_buf);
void draw_cfx_vu_meter(Canvas &c, const CfxTheme &th, const Rect &r, float val_norm, const std::string &title, Color needle_col);
void draw_cfx_level_bar(Canvas &c, const CfxTheme &th, const Rect &r, float rms_l, float rms_r, float peak_l, float peak_r, const std::string &title);
void draw_cfx_mod_drawer(Canvas &c, const CfxTheme &th, const Rect &r, const CfxModSourceUi sources[4],
                         const std::vector<CfxModLink> &links, const std::vector<CfxRotaryKnob> &knobs,
                         int dragging_src, float drag_x, float drag_y);

/* Strict geometric non-overlap auditor (returns number of intersecting pairs > eps) */
int count_rect_overlaps(const std::vector<Rect> &rects, float eps = 0.5f) noexcept;

} /* namespace daw::ui */

#endif /* CFX_WIDGETS_HPP */
