/*
 * ChronoFX Studio Visual UI — Tactile Vector Widgets Implementation
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "ui/cfx_widgets.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace daw::ui {

namespace {
constexpr float kPi    = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

constexpr Color c_hex(uint32_t rgb, float a = 1.0f) {
    return {
        static_cast<float>((rgb >> 16) & 0xFFu) / 255.0f,
        static_cast<float>((rgb >> 8) & 0xFFu) / 255.0f,
        static_cast<float>(rgb & 0xFFu) / 255.0f,
        a
    };
}
} /* namespace */

const CfxTheme &cfx_theme(bool dark) noexcept {
    static const CfxTheme kDark{
        true,
        c_hex(0x1F1F1F), c_hex(0x262626), c_hex(0x18181A), c_hex(0x2B2B2E), c_hex(0x434446),
        c_hex(0x343438), c_hex(0xF2F2F7), c_hex(0xA8A8AC), c_hex(0x78787E),
        c_hex(0x6490E2), c_hex(0x68CE67), c_hex(0xE5A043), c_hex(0xF25F5C),
        c_hex(0x5AC8FA), c_hex(0xA46CF5), c_hex(0xFFFFFF, 0.08f)
    };
    static const CfxTheme kLight{
        false,
        c_hex(0xF3F3F6), c_hex(0xFFFFFF), c_hex(0xEFEFF4), c_hex(0xE6E6EC), c_hex(0xFFFFFF),
        c_hex(0xDCDCE2), c_hex(0x1C1C1E), c_hex(0x525258), c_hex(0x84848C),
        c_hex(0x3478F6), c_hex(0x2AA844), c_hex(0xC97D16), c_hex(0xDF3F3B),
        c_hex(0x0EA5E9), c_hex(0x8647E5), c_hex(0x000000, 0.08f)
    };
    return dark ? kDark : kLight;
}

bool parse_cfx_value_text(const std::string &text, CfxUnit unit, float min_v, float max_v, float &out_val) noexcept {
    std::string s;
    for (char ch : text) {
        if (!std::isspace(static_cast<unsigned char>(ch))) {
            s.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
        }
    }
    if (s.empty()) return false;

    /* Musical fraction support: "1/4", "1/8", "1/16" -> beats (1.0, 0.5, 0.25) */
    const size_t slash = s.find('/');
    if (slash != std::string::npos && slash > 0u && slash + 1u < s.size()) {
        const float num = std::strtof(s.substr(0, slash).c_str(), nullptr);
        const float den = std::strtof(s.substr(slash + 1u).c_str(), nullptr);
        if (den > 0.0f && num > 0.0f) {
            const float beats = 4.0f * (num / den);
            out_val = std::clamp(beats, min_v, max_v);
            return true;
        }
    }

    char *endp = nullptr;
    float v = std::strtof(s.c_str(), &endp);
    if (endp == s.c_str()) return false;

    const std::string suf = (endp != nullptr) ? std::string(endp) : std::string();
    if (!suf.empty()) {
        if (suf[0] == 'k') {
            v *= 1000.0f;
        } else if (suf[0] == '%' && max_v <= 1.5f && min_v >= -1.5f) {
            v *= 0.01f;
        } else if (suf == "s" && unit == CfxUnit::Ms) {
            v *= 1000.0f;
        }
    }
    out_val = std::clamp(v, min_v, max_v);
    return true;
}

std::string format_cfx_value(float val, CfxUnit unit) {
    char b[48];
    switch (unit) {
        case CfxUnit::Hz:
            if (val >= 1000.0f) std::snprintf(b, sizeof(b), "%.2fk", static_cast<double>(val * 0.001f));
            else                std::snprintf(b, sizeof(b), "%.0fHz", static_cast<double>(val));
            return b;
        case CfxUnit::dB:
            std::snprintf(b, sizeof(b), "%+.1fdB", static_cast<double>(val));
            return b;
        case CfxUnit::Ms:
            std::snprintf(b, sizeof(b), "%.1fms", static_cast<double>(val));
            return b;
        case CfxUnit::Pct:
            std::snprintf(b, sizeof(b), "%.0f%%", static_cast<double>(std::fabs(val) <= 1.5f ? (val * 100.0f) : val));
            return b;
        case CfxUnit::Ratio:
            std::snprintf(b, sizeof(b), "%.1f:1", static_cast<double>(val));
            return b;
        case CfxUnit::Semi:
            std::snprintf(b, sizeof(b), "%+.1fst", static_cast<double>(val));
            return b;
        case CfxUnit::Ohm:
            std::snprintf(b, sizeof(b), "%.0fΩ", static_cast<double>(val));
            return b;
        default:
            std::snprintf(b, sizeof(b), "%.2f", static_cast<double>(val));
            return b;
    }
}

void draw_cfx_knob(Canvas &c, const CfxTheme &th, const CfxRotaryKnob &k, bool ua, bool editing, const std::string &edit_buf) {
    const float cx = k.rect.x + k.rect.w * 0.5f;
    const float cy = k.rect.y + std::min(k.rect.w, k.rect.h - 26.0f) * 0.5f + 12.0f;
    const float rad = std::max(10.0f, std::min(k.rect.w, k.rect.h - 26.0f) * 0.42f);

    /* Top label */
    const std::string &lbl = (ua && !k.label_ua.empty()) ? k.label_ua : k.label_en;
    c.text({ k.rect.x, k.rect.y, k.rect.w, 12.0f }, lbl, Font::Small, th.text_secondary, Align::Center);

    /* Knob body */
    c.fill_rounded({ cx - rad * 0.78f, cy - rad * 0.78f, rad * 1.56f, rad * 1.56f }, rad * 0.78f, th.bg_inset);
    c.stroke_rounded({ cx - rad * 0.78f, cy - rad * 0.78f, rad * 1.56f, rad * 1.56f }, rad * 0.78f, th.border, 1.0f);

    /* Arc sweep: -225 deg to +45 deg (270 deg total) */
    const float a_start = 0.75f * kPi;
    const float a_span  = 1.50f * kPi;
    const float norm    = std::clamp((k.value - k.min_v) / std::max(1e-6f, k.max_v - k.min_v), 0.0f, 1.0f);
    constexpr int kSegs = 18;
    for (int i = 0; i < kSegs; ++i) {
        const float t0 = static_cast<float>(i) / static_cast<float>(kSegs);
        const float t1 = static_cast<float>(i + 1) / static_cast<float>(kSegs);
        const float ang0 = a_start + t0 * a_span;
        const float ang1 = a_start + t1 * a_span;
        const Color col = (t0 <= norm) ? k.accent : th.border;
        c.line(cx + std::cos(ang0) * rad, cy + std::sin(ang0) * rad,
               cx + std::cos(ang1) * rad, cy + std::sin(ang1) * rad, col, (t0 <= norm) ? 2.4f : 1.4f);
    }

    /* Outer live modulation ring when modulated */
    if (k.mod_src >= 0 && std::fabs(k.mod_depth) > 0.01f) {
        const float m_rad = rad + 3.5f;
        const float m0 = std::clamp(norm, 0.0f, 1.0f);
        const float m1 = std::clamp(norm + k.mod_depth * 0.5f, 0.0f, 1.0f);
        const float lo = std::min(m0, m1), hi = std::max(m0, m1);
        for (int i = 0; i < 8; ++i) {
            const float u0 = lo + (hi - lo) * (static_cast<float>(i) / 8.0f);
            const float u1 = lo + (hi - lo) * (static_cast<float>(i + 1) / 8.0f);
            c.line(cx + std::cos(a_start + u0 * a_span) * m_rad, cy + std::sin(a_start + u0 * a_span) * m_rad,
                   cx + std::cos(a_start + u1 * a_span) * m_rad, cy + std::sin(a_start + u1 * a_span) * m_rad,
                   th.cyan, 2.0f);
        }
    }

    /* Pointer tick */
    const float ang_val = a_start + std::clamp(norm + k.mod_live, 0.0f, 1.0f) * a_span;
    c.line(cx + std::cos(ang_val) * (rad * 0.20f), cy + std::sin(ang_val) * (rad * 0.20f),
           cx + std::cos(ang_val) * (rad * 0.72f), cy + std::sin(ang_val) * (rad * 0.72f),
           th.text_primary, 2.0f);

    /* Bottom clickable numeric value box (inline keyboard entry) */
    const Rect vr = (k.label_rect.w > 1.0f) ? k.label_rect
                                            : Rect{ k.rect.x, k.rect.y + k.rect.h - 14.0f, k.rect.w, 14.0f };
    if (editing) {
        c.fill_rounded(vr, 3.0f, th.bg_pill_active);
        c.stroke_rounded(vr, 3.0f, th.blue, 1.2f);
        c.text(vr, edit_buf + "|", Font::Mono, th.text_primary, Align::Center);
    } else {
        c.text(vr, format_cfx_value(k.value, k.unit), Font::Mono, th.text_primary, Align::Center);
    }
}

void draw_cfx_vu_meter(Canvas &c, const CfxTheme &th, const Rect &r, float val_norm, const std::string &title, Color needle_col) {
    c.fill_rounded(r, 6.0f, th.bg_inset);
    c.stroke_rounded(r, 6.0f, th.border, 1.0f);
    const float cx = r.x + r.w * 0.5f;
    const float cy = r.y + r.h * 0.88f;
    const float rad = std::min(r.w * 0.44f, r.h * 0.68f);
    for (int i = 0; i <= 10; ++i) {
        const float t = static_cast<float>(i) / 10.0f;
        const float ang = -0.80f * kPi + t * (0.60f * kPi);
        const Color col = (t > 0.75f) ? th.red : th.text_muted;
        c.line(cx + std::cos(ang) * (rad * 0.82f), cy + std::sin(ang) * (rad * 0.82f),
               cx + std::cos(ang) * rad, cy + std::sin(ang) * rad, col, 1.2f);
    }
    const float n_ang = -0.80f * kPi + std::clamp(val_norm, 0.0f, 1.0f) * (0.60f * kPi);
    c.line(cx, cy, cx + std::cos(n_ang) * (rad * 0.94f), cy + std::sin(n_ang) * (rad * 0.94f), needle_col, 2.0f);
    c.text({ r.x + 4.0f, r.y + 3.0f, r.w - 8.0f, 12.0f }, title, Font::Small, th.text_secondary, Align::Center);
}

void draw_cfx_level_bar(Canvas &c, const CfxTheme &th, const Rect &r, float rms_l, float rms_r, float peak_l, float peak_r, const std::string &title) {
    c.fill_rounded(r, 5.0f, th.bg_inset);
    c.stroke_rounded(r, 5.0f, th.border, 1.0f);
    c.text({ r.x, r.y + 2.0f, r.w, 12.0f }, title, Font::Small, th.text_secondary, Align::Center);
    const float top = r.y + 16.0f;
    const float h = std::max(10.0f, r.h - 20.0f);
    const float bw = std::max(3.0f, (r.w - 10.0f) * 0.5f);
    auto draw_ch = [&](float x, float rms, float pk) {
        const float lv = std::clamp(rms, 0.0f, 1.0f);
        const float pv = std::clamp(pk, 0.0f, 1.0f);
        const Color col = (pv > 0.92f) ? th.red : ((lv > 0.70f) ? th.amber : th.green);
        c.fill({ x, top + h * (1.0f - lv), bw, h * lv }, col);
        c.line(x, top + h * (1.0f - pv), x + bw, top + h * (1.0f - pv), th.text_primary, 1.5f);
    };
    draw_ch(r.x + 3.0f, rms_l, peak_l);
    draw_ch(r.x + 6.0f + bw, rms_r, peak_r);
}

void draw_cfx_mod_drawer(Canvas &c, const CfxTheme &th, const Rect &r, const CfxModSourceUi sources[4],
                         const std::vector<CfxModLink> &links, const std::vector<CfxRotaryKnob> &knobs,
                         int dragging_src, float drag_x, float drag_y) {
    c.fill_rounded(r, 6.0f, th.bg_panel);
    c.stroke_rounded(r, 6.0f, th.border, 1.0f);

    for (int s = 0; s < 4; ++s) {
        const auto &src = sources[s];
        c.fill_rounded(src.card_rect, 5.0f, th.bg_inset);
        c.stroke_rounded(src.card_rect, 5.0f, th.border, 1.0f);
        c.text({ src.card_rect.x + 6.0f, src.card_rect.y + 3.0f, src.card_rect.w - 28.0f, 12.0f },
               src.name, Font::Bold, (s < 2) ? th.green : th.cyan, Align::Left);

        /* Mini live waveform curve inside mod card */
        const float wy0 = src.card_rect.y + 18.0f;
        const float wh  = std::max(8.0f, src.card_rect.h - 24.0f);
        const float wx0 = src.card_rect.x + 6.0f;
        const float ww  = std::max(10.0f, src.card_rect.w - 12.0f);
        for (int k = 0; k < 16; ++k) {
            const float u0 = static_cast<float>(k) / 16.0f;
            const float u1 = static_cast<float>(k + 1) / 16.0f;
            const float y0 = (s < 2) ? (1.0f - std::exp(-u0 * 4.0f) * (1.0f - u0)) : (0.5f - 0.45f * std::sin(kTwoPi * u0));
            const float y1 = (s < 2) ? (1.0f - std::exp(-u1 * 4.0f) * (1.0f - u1)) : (0.5f - 0.45f * std::sin(kTwoPi * u1));
            c.line(wx0 + u0 * ww, wy0 + y0 * wh, wx0 + u1 * ww, wy0 + y1 * wh, (s < 2) ? th.green : th.cyan, 1.4f);
        }

        /* Drag-and-Drop ⊕ handle */
        c.fill_rounded(src.drag_handle, 4.0f, (dragging_src == s) ? th.cyan : th.bg_pill);
        c.text(src.drag_handle, "+", Font::Bold, th.text_primary, Align::Center);
    }

    /* Visual routing lines for existing mod links */
    for (const auto &lk : links) {
        if (lk.mod_src < 0 || lk.mod_src >= 4) continue;
        for (const auto &k : knobs) {
            if (k.param_idx == lk.param_idx) {
                const auto &hr = sources[lk.mod_src].drag_handle;
                c.line(hr.x + hr.w * 0.5f, hr.y + hr.h * 0.5f,
                       k.rect.x + k.rect.w * 0.5f, k.rect.y + k.rect.h * 0.5f,
                       { th.cyan.r, th.cyan.g, th.cyan.b, 0.45f }, 1.2f);
                break;
            }
        }
    }

    /* Active drag cable */
    if (dragging_src >= 0 && dragging_src < 4) {
        const auto &hr = sources[dragging_src].drag_handle;
        c.line(hr.x + hr.w * 0.5f, hr.y + hr.h * 0.5f, drag_x, drag_y, th.cyan, 2.0f);
    }
}

int count_rect_overlaps(const std::vector<Rect> &rects, float eps) noexcept {
    int overlaps = 0;
    const size_t n = rects.size();
    for (size_t i = 0u; i < n; ++i) {
        const auto &a = rects[i];
        if (a.w <= 0.0f || a.h <= 0.0f) continue;
        for (size_t j = i + 1u; j < n; ++j) {
            const auto &b = rects[j];
            if (b.w <= 0.0f || b.h <= 0.0f) continue;
            const float ox = std::min(a.x + a.w, b.x + b.w) - std::max(a.x, b.x);
            const float oy = std::min(a.y + a.h, b.y + b.h) - std::max(a.y, b.y);
            if (ox > eps && oy > eps) ++overlaps;
        }
    }
    return overlaps;
}

} /* namespace daw::ui */
