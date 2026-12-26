/*
 * BroadcastDAW v4.3 UI — Authentic LanVid Studio Design System (C++20, 0 third-party dependencies).
 * Exact Dark / Light Studio palettes from studio_theme.cpp, 54px 5-tab Top Bar with UI Scale (- 100% +),
 * Multi-Pane Console Grid with draggable splitters & top-only header Drag & Drop, unified strip anatomy across
 * Channels / Bus / DCA / VCA / Aux / FX Returns / N-1, separate VCA (visual offset + cyan ghost) vs DCA,
 * Mute Groups (MG 1..4), Panel Customizer, and Popup Modals with Fullscreen expansion.
 */
#include "ui/daw_ui.hpp"
#include "engine/daw_patch_matrix.hpp"
#include "ui/daw_matrix_view.hpp"
#include "ui/cfx_ui_shell.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace daw::ui {

namespace {

constexpr Color hex(uint32_t rgb, float a = 1.0f) {
    return {
        static_cast<float>((rgb >> 16) & 0xFFu) / 255.0f,
        static_cast<float>((rgb >> 8) & 0xFFu) / 255.0f,
        static_cast<float>(rgb & 0xFFu) / 255.0f,
        a
    };
}

struct Palette {
    bool is_dark;
    Color bg_canvas, bg_topbar, bg_card, bg_card_hover, bg_inset;
    Color bg_pill_track, bg_pill_active, border, border_subtle;
    Color text_primary, text_secondary, text_muted;
    Color blue, blue_bg, blue_text;
    Color green, green_bg, green_text;
    Color purple, purple_bg;
    Color cyan, cyan_bg;
    Color amber, amber_bg;
    Color pink, pink_bg;
    Color red, red_bg;
    Color btn_primary_bg, btn_primary_text;
    Color btn_sec_bg, btn_sec_hover;
    Color logo_bg, logo_fg;
    Color chart_grid, scrim;
};

const Palette &palette(bool dark) {
    static const Palette kDark{
        true,
        hex(0x1F1F1F), hex(0x1F1F1F), hex(0x262626), hex(0x2D2D30), hex(0x18181A),
        hex(0x2B2B2E), hex(0x434446), hex(0x343438), hex(0x2D2D31),
        hex(0xF2F2F7), hex(0xA8A8AC), hex(0x78787E),
        hex(0x6490E2), hex(0x27344A), hex(0x88B2FF),
        hex(0x68CE67), hex(0x1F3524), hex(0x68CE67),
        hex(0xA46CF5), hex(0x2E2242),
        hex(0x5AC8FA), hex(0x1B3340),
        hex(0xE5A043), hex(0x3D2E1B),
        hex(0xEC4899), hex(0x3E1E30),
        hex(0xF25F5C), hex(0x3D2223),
        hex(0xECECEC), hex(0x18181A),
        hex(0x2B2B2E), hex(0x36363A),
        hex(0xF2F2F7), hex(0x1C1C1E),
        hex(0xFFFFFF, 0.06f), hex(0x141416, 0.78f)
    };
    static const Palette kLight{
        false,
        hex(0xF3F3F6), hex(0xFAFAFC), hex(0xFFFFFF), hex(0xF7F7FA), hex(0xEFEFF4),
        hex(0xE6E6EC), hex(0xFFFFFF), hex(0xDCDCE2), hex(0xE8E8EE),
        hex(0x1C1C1E), hex(0x525258), hex(0x84848C),
        hex(0x3478F6), hex(0xE5EFFD), hex(0x2362D6),
        hex(0x2AA844), hex(0xE2F6E7), hex(0x1F8A36),
        hex(0x8647E5), hex(0xF1E8FD),
        hex(0x0EA5E9), hex(0xE0F4FE),
        hex(0xC97D16), hex(0xFDF0DC),
        hex(0xDB2777), hex(0xFCE7F3),
        hex(0xDF3F3B), hex(0xFDE6E6),
        hex(0x1C1C1E), hex(0xFFFFFF),
        hex(0xEFEFF4), hex(0xE3E3EA),
        hex(0x1C1C1E), hex(0xFFFFFF),
        hex(0x000000, 0.07f), hex(0x141416, 0.56f)
    };
    return dark ? kDark : kLight;
}

constexpr float kTopBarH = 54.0f;
constexpr float kSubBarH = 38.0f;
constexpr double kPreroll[] = { 0.0, 2.0, 5.0, 10.0, 15.0, 30.0, 60.0 };

const char *kDefaultChNames[20] = {
    "Ведучий 1", "Ведучий 2", "Гість 1", "Гість 2", "Гість 3", "Гість 4",
    "Вокал Lead", "Бек-вокал 1", "Клавіші L", "Клавіші R",
    "Гітара Ел.", "Гітара Ак.", "Бас-гітара", "Бочка (Kick)", "Малий (Snare)", "Хай-хет",
    "Оверхед L", "Оверхед R", "Зал L", "Зал R"
};
const char *kStemNames[kStems] = { "Голоси", "Гурт", "Ударні", "Зал", "Стем 5", "Стем 6", "Стем 7", "Стем 8" };
const char *kFxShort[4] = { "Plate", "Hall", "Room", "Delay" };

std::string f1(const char *fmt, double v) {
    char b[64];
    std::snprintf(b, sizeof(b), fmt, v);
    return b;
}
std::string hms(double s) {
    const long t = static_cast<long>(std::max(0.0, s));
    char b[32];
    std::snprintf(b, sizeof(b), "%02ld:%02ld:%02ld", t / 3600L, (t / 60L) % 60L, t % 60L);
    return b;
}
std::string dbfs_str(float lin) {
    if (lin >= 0.999f) return "CLIP";
    if (lin < 1e-6f) return "-∞";
    return f1("%.1f", 20.0 * std::log10(static_cast<double>(lin)));
}
float db_to_fader_norm(float db) {
    if (db <= -60.0f) return 0.0f;
    if (db >= 12.0f) return 1.0f;
    return (db + 60.0f) / 72.0f;
}
float fader_norm_to_db(float norm) {
    const float n = std::clamp(norm, 0.0f, 1.0f);
    return std::round((-60.0f + n * 72.0f) * 2.0f) * 0.5f; /* 0.5 dB steps */
}
float lin_to_meter_norm(float lin) {
    if (lin < 1e-6f) return 0.0f;
    const float db = 20.0f * std::log10(lin);
    return std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f);
}
std::string base_name(const std::string &p) {
    const size_t k = p.find_last_of("/\\");
    return k == std::string::npos ? p : p.substr(k + 1u);
}

} /* namespace */

DawUi::DawUi(Engine &e) : e_(e) {
    session_.clock = ClockMode::PureEngine;
    session_.sample_rate = 48000u;
    session_.block = 256u;
    session_.cl_slot = "CrossLink_DAW_Direct";
    session_.rec_bits = 24u;
    session_.rec_format = RecFormat::PolyWav;
    session_.preroll_sec = 15.0;
    devices_ = io::AudioDevice::list();
    open_studio_ = [this](std::string &er) { return e_.open_studio(er); };

    ch_base_fader_.fill(0.0f);
    ch_vca_group_.fill(-1);
    ch_mg_group_.fill(-1);
    ch_user_mute_.fill(false);
    vca_db_.fill(0.0f);
    vca_mute_.fill(false);
    vca_solo_.fill(false);
    mg_active_.fill(false);

    init_default_strips();
    st_ = e_.status();
    plan_ = e_.plan_copy();
    build();
}

void DawUi::init_default_strips() {
    strips_.clear();
    for (uint32_t i = 0; i < active_ch_count_; ++i) {
        ch_base_fader_[i] = (i < 6u) ? 0.0f : (i < 14u ? -3.0f : -6.0f);
        ch_vca_group_[i] = (i < 6u) ? 0 : (i < 14u ? 1 : -1);
        ch_mg_group_[i] = (i < 2u) ? 0 : (i < 6u ? 2 : (i < 18u ? 1 : 3));
        e_.track(i).p.fader_db.store(ch_base_fader_[i], std::memory_order_relaxed);
        e_.track(i).arm.store(i < 16u, std::memory_order_relaxed);
        e_.track(i).dca.store(static_cast<uint16_t>(i < 8u ? 1u : (i < 16u ? 2u : 0u)), std::memory_order_relaxed);
        e_.track(i).aux_db[0].store(-6.0f, std::memory_order_relaxed);
        e_.track(i).aux_db[12].store(-8.0f, std::memory_order_relaxed);
        strips_.push_back({ StripType::Channel, i, 0u, true });
    }
    e_.edit([this](RoutingPlan &p) {
        for (uint32_t i = 0; i < active_ch_count_; ++i) {
            p.ch[i].pgm = true;
            p.ch[i].clean = (i >= 6u);
            p.ch[i].stem = static_cast<uint8_t>(i < 6u ? 1u : (i < 13u ? 2u : (i < 18u ? 3u : 4u)));
            p.ch[i].aux_on = static_cast<uint16_t>((1u << (i < 2u ? 0u : (i < 6u ? 1u : 2u))) | (1u << 12u));
        }
    });
    for (uint32_t i = 0; i < active_stem_count_; ++i) strips_.push_back({ StripType::Stem, i, 1u, true });
    for (uint32_t i = 0; i < active_dca_count_; ++i) strips_.push_back({ StripType::Dca, i, 1u, true });
    for (uint32_t i = 0; i < active_vca_count_; ++i) strips_.push_back({ StripType::Vca, i, 1u, true });
    for (uint32_t i = 0; i < active_aux_count_; ++i) strips_.push_back({ StripType::Aux, i, 2u, true });
    for (uint32_t i = 0; i < active_ret_count_; ++i) strips_.push_back({ StripType::Return, i, 2u, true });
    for (uint32_t i = 0; i < active_mm_count_; ++i) strips_.push_back({ StripType::MixMinus, i, 2u, true });
}

void DawUi::layout(float w, float h) {
    phys_w_ = std::max(640.0f, w);
    phys_h_ = std::max(480.0f, h);
    w_ = phys_w_ / ui_scale_;
    h_ = phys_h_ / ui_scale_;
    build();
}

void DawUi::set_scale(float s) {
    const float clamped = std::round(std::clamp(s, 0.75f, 1.40f) * 20.0f) * 0.05f;
    if (std::fabs(clamped - ui_scale_) < 1e-4f) return;
    ui_scale_ = clamped;
    w_ = phys_w_ / ui_scale_;
    h_ = phys_h_ / ui_scale_;
    ++view_epoch_;
    build();
}

void DawUi::set_view(View v) {
    if (view_ != v) {
        view_ = v;
        ++view_epoch_;
    }
    popover_ = PopoverKind::None;
    modal_ = ModalKind::None;
    cfx_windows_.erase(
        std::remove_if(cfx_windows_.begin(), cfx_windows_.end(),
                       [](const std::unique_ptr<CfxStudioWindow> &w) { return !w || !w->pinned; }),
        cfx_windows_.end());
    build();
}

void DawUi::say(const std::string &s) {
    toast_ = s;
    toast_ticks_ = 240;
}

void DawUi::restart() {
    if (e_.on_air()) {
        say("Заблоковано в ON AIR");
        return;
    }
    const bool was = e_.running();
    if (was) e_.stop();
    std::string er;
    if (was && !e_.start(session_, er)) say(er);
    st_ = e_.status();
    build();
}

float DawUi::channel_vca_offset(uint32_t t) const {
    if (t >= kMaxTracks) return 0.0f;
    const int8_t v = ch_vca_group_[t];
    if (v < 0 || v >= static_cast<int8_t>(kMaxVcas)) return 0.0f;
    return vca_db_[static_cast<size_t>(v)];
}

void DawUi::set_channel_effective_fader(uint32_t t, float eff_db) {
    if (t >= kMaxTracks) return;
    const float clamped = std::clamp(eff_db, -60.0f, 12.0f);
    const float off = channel_vca_offset(t);
    ch_base_fader_[t] = std::clamp(clamped - off, -60.0f, 12.0f);
    e_.track(t).p.fader_db.store(clamped, std::memory_order_relaxed);
    e_.touch();
}

void DawUi::set_vca_level(uint32_t vca, float db) {
    if (vca >= kMaxVcas) return;
    vca_db_[vca] = std::clamp(db, -60.0f, 12.0f);
    for (uint32_t t = 0; t < kMaxTracks; ++t) {
        if (ch_vca_group_[t] == static_cast<int8_t>(vca)) {
            const float eff = std::clamp(ch_base_fader_[t] + vca_db_[vca], -60.0f, 12.0f);
            e_.track(t).p.fader_db.store(eff, std::memory_order_relaxed);
        }
    }
    e_.touch();
    ++view_epoch_;
}

void DawUi::toggle_mute_group(uint32_t mg) {
    if (mg >= kMuteGroups) return;
    mg_active_[mg] = !mg_active_[mg];
    for (uint32_t t = 0; t < kMaxTracks; ++t) {
        if (ch_mg_group_[t] == static_cast<int8_t>(mg)) {
            const bool m = ch_user_mute_[t] || mg_active_[mg];
            e_.track(t).p.mute.store(m, std::memory_order_relaxed);
        }
    }
    if (mg == 3u) {
        for (uint32_t fx = 0; fx < kFx; ++fx)
            e_.bus(kBusFx0 + fx).mute.store(mg_active_[mg], std::memory_order_relaxed);
    }
    e_.touch();
    ++view_epoch_;
}

void DawUi::jump_to_strip(StripType type, uint32_t index) {
    show_types_[static_cast<size_t>(type)] = true;
    flash_type_ = type;
    flash_index_ = index;
    flash_ticks_ = 90;
    /* Scroll the owning pane so the target strip is visible */
    const uint8_t active_panes = (grid_layout_ == GridLayout::One) ? 1u
                               : (grid_layout_ == GridLayout::TwoCol || grid_layout_ == GridLayout::TwoRow) ? 2u
                               : (grid_layout_ == GridLayout::OnePlus2) ? 3u : 4u;
    for (const auto &it : strips_) {
        if (it.visible && it.type == type && it.index == index) {
            const uint8_t p = (active_panes == 1u) ? 0u : std::min<uint8_t>(it.pane, static_cast<uint8_t>(active_panes - 1u));
            const auto idxs = pane_strip_indices(p);
            const float sw = strip_px_width() + 6.0f;
            for (size_t k = 0; k < idxs.size(); ++k) {
                if (strips_[idxs[k]].type == type && strips_[idxs[k]].index == index) {
                    pane_scroll_[p] = std::max(0.0f, static_cast<float>(k) * sw - 40.0f);
                    break;
                }
            }
            break;
        }
    }
    ++view_epoch_;
    build();
}

void DawUi::add_new_strip(StripType type) {
    if (ui_locked_) { say("UI заблоковано"); return; }
    show_types_[static_cast<size_t>(type)] = true;
    auto find_free = [&](uint32_t limit, uint8_t def_pane) {
        for (uint32_t idx = 0; idx < limit; ++idx) {
            bool exists = false;
            for (auto &it : strips_) {
                if (it.type == type && it.index == idx) {
                    exists = true;
                    if (!it.visible) { it.visible = true; it.pane = def_pane; return true; }
                    break;
                }
            }
            if (!exists) {
                strips_.push_back({ type, idx, def_pane, true });
                return true;
            }
        }
        return false;
    };
    bool added = false;
    switch (type) {
    case StripType::Channel:  added = find_free(kMaxTracks, 0u); break;
    case StripType::Stem:     added = find_free(kStems, 1u); break;
    case StripType::Dca:      added = find_free(kDca, 1u); break;
    case StripType::Vca:      added = find_free(kMaxVcas, 1u); break;
    case StripType::Aux:      added = find_free(kAux, 2u); break;
    case StripType::Return:   added = find_free(kFx, 2u); break;
    case StripType::MixMinus: added = find_free(kMixMinus, 2u); break;
    }
    popover_ = PopoverKind::None;
    if (added) { ++view_epoch_; build(); }
    else say("Досягнуто максимум смуг цього типу");
}

void DawUi::remove_strip(StripType type, uint32_t index) {
    if (e_.on_air()) { say("Видалення заборонено в ON AIR"); return; }
    if (ui_locked_) { say("UI заблоковано"); return; }
    for (auto &it : strips_) {
        if (it.type == type && it.index == index && it.visible) {
            it.visible = false;
            ++view_epoch_;
            build();
            return;
        }
    }
}

void DawUi::tick() {
    e_.flush_routing();
    st_ = e_.status();
    plan_ = e_.plan_copy();
    for (uint32_t t = 0; t < kMaxTracks; ++t) {
        const float lv = e_.track(t).meter.take_peak();
        meters_[t] = std::max(lv, meters_[t] * 0.86f);
        peaks_[t] = std::max(lv, peaks_[t] * 0.985f);
    }
    for (uint32_t b = 0; b < kBusCount; ++b) {
        const float l = e_.bus(b).ml.take_peak();
        const float r = e_.bus(b).mr.take_peak();
        bus_m_[b][0] = std::max(l, bus_m_[b][0] * 0.86f);
        bus_m_[b][1] = std::max(r, bus_m_[b][1] * 0.86f);
        bus_pk_[b][0] = std::max(l, bus_pk_[b][0] * 0.985f);
        bus_pk_[b][1] = std::max(r, bus_pk_[b][1] * 0.985f);
    }
    master_m_[0] = std::max(e_.master_l.take_peak(), master_m_[0] * 0.86f);
    master_m_[1] = std::max(e_.master_r.take_peak(), master_m_[1] * 0.86f);
    if (toast_ticks_ > 0 && --toast_ticks_ == 0) toast_.clear();
    if (flash_ticks_ > 0) --flash_ticks_;
    build();
}

bool DawUi::request_close() {
    if (e_.on_air()) {
        ++close_refusals_;
        say("Вихід заблоковано: активний ON AIR");
        return false;
    }
    return true;
}

std::string DawUi::pill_text() const {
    if (!st_.cl_open) return "OFFLINE";
    if (!st_.cl_engine) return "NO ENGINE";
    switch (st_.link.engine_state) {
    case CL_LINK_LIVE:          return "LIVE";
    case CL_LINK_LIVE_L0_EXACT: return "LIVE L0 BIT-EXACT";
    case CL_LINK_FEC_HEALING:   return "HEALING";
    case CL_LINK_GAP:           return "LINK_GAP";
    default:                    return "WAITING";
    }
}

std::vector<uint32_t> DawUi::visible_tracks() const {
    std::vector<uint32_t> out;
    for (const auto &it : strips_)
        if (it.visible && it.type == StripType::Channel) out.push_back(it.index);
    return out;
}

uint32_t DawUi::current_glue_bus() const {
    if (dsp_bus_idx_ == 0u) return kBusPgm;
    if (dsp_bus_idx_ == 1u) return kBusClean;
    return kBusStem0 + ((dsp_bus_idx_ - 2u) % kStems);
}

bool DawUi::strip_type_shown(StripType t) const {
    return show_types_[static_cast<size_t>(t)];
}

float DawUi::strip_px_width() const {
    switch (strip_width_) {
    case StripWidth::Compact: return 92.0f;
    case StripWidth::Wide:    return 134.0f;
    default:                  return 112.0f;
    }
}

Color DawUi::strip_type_color(StripType t) const {
    const Palette &P = palette(dark_theme_);
    switch (t) {
    case StripType::Channel:  return P.blue;
    case StripType::Stem:     return P.green;
    case StripType::Dca:      return P.purple;
    case StripType::Vca:      return P.cyan;
    case StripType::Aux:      return P.amber;
    case StripType::Return:   return P.pink;
    case StripType::MixMinus: return P.blue;
    }
    return P.blue;
}

std::string DawUi::strip_title(const StripItem &it) const {
    switch (it.type) {
    case StripType::Channel:
        if (it.index < kMaxTracks && st_.tandem.ch_names[it.index][0] != '\0')
            return std::string(st_.tandem.ch_names[it.index]);
        return (it.index < 20u) ? std::string(kDefaultChNames[it.index]) : ("Канал " + std::to_string(it.index + 1u));
    case StripType::Stem:
        return std::string("Bus · ") + kStemNames[it.index % kStems];
    case StripType::Dca:
        return "DCA " + std::to_string(it.index + 1u);
    case StripType::Vca:
        return "VCA " + std::to_string(it.index + 1u);
    case StripType::Aux:
        return "Aux " + std::to_string(it.index + 1u) + " · IEM";
    case StripType::Return:
        return "Ret " + std::to_string(it.index + 1u) + " · " + kFxShort[it.index % 4u];
    case StripType::MixMinus:
        return "N-1 Гість " + std::to_string(it.index + 1u);
    }
    return "";
}

std::vector<size_t> DawUi::pane_strip_indices(uint8_t pane) const {
    const uint8_t active_panes = (grid_layout_ == GridLayout::One) ? 1u
                               : (grid_layout_ == GridLayout::TwoCol || grid_layout_ == GridLayout::TwoRow) ? 2u
                               : (grid_layout_ == GridLayout::OnePlus2) ? 3u : 4u;
    std::vector<size_t> out;
    for (size_t i = 0; i < strips_.size(); ++i) {
        const auto &it = strips_[i];
        if (!it.visible || !strip_type_shown(it.type)) continue;
        const uint8_t target = (active_panes == 1u) ? 0u : std::min<uint8_t>(it.pane, static_cast<uint8_t>(active_panes - 1u));
        if (target == pane) out.push_back(i);
    }
    return out;
}

void DawUi::compute_pane_rects(const Rect &g, std::vector<Rect> &panes, std::vector<SplitterZone> &splitters) const {
    panes.clear();
    splitters.clear();
    constexpr float kGap = 8.0f;
    const float cs = std::clamp(col_split_, 0.22f, 0.78f);
    const float rs = std::clamp(row_split_, 0.22f, 0.78f);
    switch (grid_layout_) {
    case GridLayout::One:
        panes.push_back(g);
        break;
    case GridLayout::TwoCol: {
        const float lw = std::floor((g.w - kGap) * cs);
        const float rw = g.w - kGap - lw;
        panes.push_back({ g.x, g.y, lw, g.h });
        panes.push_back({ g.x + lw + kGap, g.y, rw, g.h });
        splitters.push_back({ { g.x + lw, g.y, kGap, g.h }, true });
        break;
    }
    case GridLayout::TwoRow: {
        const float th = std::floor((g.h - kGap) * rs);
        const float bh = g.h - kGap - th;
        panes.push_back({ g.x, g.y, g.w, th });
        panes.push_back({ g.x, g.y + th + kGap, g.w, bh });
        splitters.push_back({ { g.x, g.y + th, g.w, kGap }, false });
        break;
    }
    case GridLayout::OnePlus2: {
        const float lw = std::floor((g.w - kGap) * cs);
        const float rw = g.w - kGap - lw;
        const float th = std::floor((g.h - kGap) * rs);
        const float bh = g.h - kGap - th;
        panes.push_back({ g.x, g.y, lw, g.h });
        panes.push_back({ g.x + lw + kGap, g.y, rw, th });
        panes.push_back({ g.x + lw + kGap, g.y + th + kGap, rw, bh });
        splitters.push_back({ { g.x + lw, g.y, kGap, g.h }, true });
        splitters.push_back({ { g.x + lw + kGap, g.y + th, rw, kGap }, false });
        break;
    }
    case GridLayout::TwoByTwo: {
        const float lw = std::floor((g.w - kGap) * cs);
        const float rw = g.w - kGap - lw;
        const float th = std::floor((g.h - kGap) * rs);
        const float bh = g.h - kGap - th;
        panes.push_back({ g.x, g.y, lw, th });
        panes.push_back({ g.x + lw + kGap, g.y, rw, th });
        panes.push_back({ g.x, g.y + th + kGap, lw, bh });
        panes.push_back({ g.x + lw + kGap, g.y + th + kGap, rw, bh });
        splitters.push_back({ { g.x + lw, g.y, kGap, g.h }, true });
        splitters.push_back({ { g.x, g.y + th, g.w, kGap }, false });
        break;
    }
    }
}

void DawUi::add(const std::string &id, const std::string &label, Kind k, Rect r, std::function<void()> act,
                std::function<bool()> active, Color accent, float radius, bool overlay, Rect clip) {
    controls_.push_back({ id, label, k, r, std::move(act), std::move(active), accent, radius, overlay, clip });
}

/* ============================================================================
 * BUILD: TOP BAR, 5 TABS, MODULAR MIXER, POPOVERS & POPUP MODALS
 * ============================================================================ */

void DawUi::build() {
    controls_.clear();
    fader_zones_.clear();
    drag_zones_.clear();
    pane_rects_.clear();
    splitters_.clear();

    build_topbar();

    const Rect body{ 12.0f, kTopBarH + 8.0f, w_ - 24.0f, h_ - kTopBarH - 18.0f };
    switch (view_) {
    case View::Mixer:     build_mixer_view(); break;
    case View::Dsp:       build_dsp_view(body, false); break;
    case View::Automix:   build_automix_view(body, false); break;
    case View::Mastering: build_mastering_view(body, false); break;
    case View::System:    build_system_view(body, false); break;
    case View::Arrange:   build_arrange_view(body); break;
    case View::MobileIem: build_mobile_iem_view(body); break;
    case View::Matrix:    build_matrix_view(body); break;
    }

    if (popover_ != PopoverKind::None) build_popover();
    if (modal_ != ModalKind::None) build_modal();
}

void DawUi::build_topbar() {
    const Palette &P = palette(dark_theme_);
    const bool compact = (w_ <= 1280.0f);

    /* Center 8-tab segmented capsule */
    struct NavItem { const char *id; const char *lbl; View v; float w; };
    const NavItem navs[8] = {
        { "nav.mixer",   "Мікшер",          View::Mixer,     compact ? 52.0f : 64.0f },
        { "nav.dsp",     "Обробка",         View::Dsp,       compact ? 56.0f : 68.0f },
        { "nav.automix", "Автомікс",        View::Automix,   compact ? 64.0f : 78.0f },
        { "nav.master",  "Мастер",          View::Mastering, compact ? 54.0f : 68.0f },
        { "nav.system",  "Запис",           View::System,    compact ? 50.0f : 62.0f },
        { "nav.arrange", "Монтаж",          View::Arrange,   compact ? 56.0f : 68.0f },
        { "nav.iem",     "IEM",             View::MobileIem, compact ? 42.0f : 52.0f },
        { "nav.matrix",  "Матриця",         View::Matrix,    compact ? 60.0f : 74.0f },
    };
    float nav_tot = 6.0f;
    for (const auto &ni : navs) nav_tot += ni.w + 2.0f;
    float nx = std::max(188.0f, (w_ - nav_tot) * 0.5f - (compact ? 74.0f : 118.0f));
    for (const auto &ni : navs) {
        const View tv = ni.v;
        add(ni.id, ni.lbl, Kind::Segment, { nx + 3.0f, 13.0f, ni.w, 28.0f },
            [this, tv] { set_view(tv); },
            [this, tv] { return view_ == tv; }, { 0, 0, 0, 0 }, 7.5f);
        nx += ni.w + 2.0f;
    }
    const float nav_end = nx + 6.0f;

    /* Right controls: ••• | Theme | Scale (- 100% +) | ON AIR | LIVE/VSC | STAGE TB | DISK REC TIME | CUE */
    float rx = w_ - 16.0f;

    rx -= 30.0f;
    add("menu.overflow", "•••", Kind::Button, { rx, 12.0f, 30.0f, 30.0f },
        [this] { popover_ = (popover_ == PopoverKind::Overflow ? PopoverKind::None : PopoverKind::Overflow); ++view_epoch_; build(); },
        [this] { return popover_ == PopoverKind::Overflow; }, { 0, 0, 0, 0 }, 8.0f);
    rx -= 6.0f;

    rx -= 34.0f;
    add("theme.toggle", dark_theme_ ? "☾" : "☀", Kind::Button, { rx, 12.0f, 34.0f, 30.0f },
        [this] { dark_theme_ = !dark_theme_; ++view_epoch_; build(); },
        [this] { return !dark_theme_; }, { 0, 0, 0, 0 }, 8.0f);
    rx -= 6.0f;

    /* Scale capsule: - 100% + */
    const float sc_w = 88.0f;
    rx -= sc_w;
    add("scale.minus", "−", Kind::Button, { rx, 12.0f, 22.0f, 30.0f },
        [this] { set_scale(ui_scale_ - 0.05f); }, nullptr, { 0, 0, 0, 0 }, 7.0f);
    add("scale.reset", f1("%.0f%%", ui_scale_ * 100.0), Kind::Button, { rx + 22.0f, 12.0f, 44.0f, 30.0f },
        [this] { set_scale(1.0f); }, nullptr, { 0, 0, 0, 0 }, 4.0f);
    add("scale.plus", "+", Kind::Button, { rx + 66.0f, 12.0f, 22.0f, 30.0f },
        [this] { set_scale(ui_scale_ + 0.05f); }, nullptr, { 0, 0, 0, 0 }, 7.0f);
    rx -= 8.0f;

    /* ON AIR */
    const float oa_w = st_.on_air ? 124.0f : 76.0f;
    rx -= oa_w;
    add("onair", st_.on_air ? ("● ON AIR " + hms(st_.on_air_sec)) : "● ON AIR", Kind::Danger,
        { rx, 12.0f, oa_w, 30.0f },
        [this] {
            e_.set_on_air(!e_.on_air());
            say(e_.on_air() ? "ON AIR АКТИВНИЙ: руйнівні дії заблоковано" : "ON AIR вимкнено");
            st_ = e_.status();
            build();
        },
        [this] { return st_.on_air; }, P.red, 8.0f);
    rx -= 6.0f;

    /* LIVE / VSC */
    rx -= 54.0f;
    add("vsc.toggle", st_.vsc_channels > 0u ? "VSC" : "LIVE", Kind::Toggle, { rx, 12.0f, 54.0f, 30.0f },
        [this] {
            const bool want = (e_.vsc_count() == 0u);
            if (!e_.set_vsc_all(want)) say("VSC заблоковано в ON AIR");
            else { st_ = e_.status(); plan_ = e_.plan_copy(); build(); }
        },
        [this] { return st_.vsc_channels > 0u; }, P.blue, 8.0f);
    rx -= 6.0f;

    /* Engineer Tie-Line Talkback (STAGE TB, Ch 255/256) */
    const float tb_w = compact ? 66.0f : 78.0f;
    if (rx - tb_w > nav_end + 4.0f) {
        rx -= tb_w;
        const bool tb_in = st_.tandem.stage_tb_incoming;
        add("hud.stagetb", tb_in ? "● STG IN" : "STAGE TB", Kind::Toggle, { rx, 12.0f, tb_w, 30.0f },
            [this] {
                e_.set_stage_talkback(!e_.stage_talkback());
                st_ = e_.status();
                build();
            },
            [this] { return e_.stage_talkback() || st_.tandem.stage_tb_incoming; }, tb_in ? P.amber : P.cyan, 8.0f);
        rx -= 6.0f;
    }

    /* Live DISK REC TIME / DISK_LOW_SAFE_STOP Broadcast HUD Pill */
    const float dk_w = compact ? 92.0f : 114.0f;
    if (rx - dk_w > nav_end + 4.0f) {
        rx -= dk_w;
        std::string dlbl;
        if (st_.rec.disk_low_safe_stop) {
            dlbl = "SAFE STOP";
        } else if (st_.rec.disk_rem_sec > 0.0) {
            const long mins = static_cast<long>(st_.rec.disk_rem_sec / 60.0);
            dlbl = mins >= 600L ? ("DISK " + std::to_string(mins / 60L) + "h+")
                                : ("REC " + hms(st_.rec.disk_rem_sec));
        } else {
            dlbl = "DISK --:--";
        }
        const Color dcol = st_.rec.disk_low_safe_stop ? P.red : (st_.rec.disk_warn == 2u ? P.red : (st_.rec.disk_warn == 1u ? P.amber : P.green));
        add("hud.disk", dlbl, st_.rec.disk_low_safe_stop ? Kind::Danger : Kind::Chip, { rx, 12.0f, dk_w, 30.0f },
            [this] {
                e_.clear_disk_safe_stop_alert();
                e_.refresh_disk_space();
                ++hud_disk_clicks_;
                st_ = e_.status();
                build();
            },
            [this] { return st_.rec.active || st_.rec.disk_low_safe_stop; }, dcol, 8.0f);
        rx -= 6.0f;
    }

    /* CUE pill (always clickable when active) */
    if (st_.cue_active && rx - 72.0f > nav_end) {
        rx -= 72.0f;
        add("cue.clear", "● CUE", Kind::Toggle, { rx, 12.0f, 72.0f, 30.0f },
            [this] { e_.clear_cue(); st_ = e_.status(); build(); },
            [this] { return st_.cue_active; }, P.amber, 8.0f);
        rx -= 6.0f;
    }

    /* Phase A: Server Transport Lock (CTRP1 :50216) HUD Toggle */
    const float ctrp_w = compact ? 64.0f : 78.0f;
    if (rx - ctrp_w > nav_end + 4.0f) {
        rx -= ctrp_w;
        add("hud.ctrp.lock", ctrp_transport_lock_ ? "CTRP1 ON" : "CTRP1", Kind::Toggle, { rx, 12.0f, ctrp_w, 30.0f },
            [this] {
                ctrp_transport_lock_ = !ctrp_transport_lock_;
                ++view_epoch_;
                say(ctrp_transport_lock_ ? "CTRP1 (:50216) Server Transport Lock ON" : "CTRP1 Server Transport Lock OFF");
                build();
            },
            [this] { return ctrp_transport_lock_; }, P.purple, 8.0f);
    }
}

void DawUi::build_mixer_view() {
    const float sub_y = kTopBarH + 6.0f;
    build_mixer_subbar(sub_y);

    const float stage_y = sub_y + kSubBarH + 8.0f;
    const bool any_bottom_dock = panel_dock_dsp_ || panel_dock_r128_ || panel_dock_fx_ || panel_dock_rec_;
    const float bottom_h = any_bottom_dock ? 112.0f : 0.0f;
    const bool stack_master = (w_ <= 960.0f);
    const float master_w = (panel_master_dock_ && !stack_master) ? 236.0f : 0.0f;
    const float master_bot_h = (panel_master_dock_ && stack_master) ? 180.0f : 0.0f;

    const float grid_h = std::max(260.0f, h_ - stage_y - 12.0f - bottom_h - master_bot_h - (any_bottom_dock ? 8.0f : 0.0f));
    const float grid_w = w_ - 24.0f - (master_w > 0.0f ? master_w + 10.0f : 0.0f);
    const Rect grid_r{ 12.0f, stage_y, grid_w, grid_h };
    mixer_stage_rect_ = grid_r;

    compute_pane_rects(grid_r, pane_rects_, splitters_);

    const float sw = strip_px_width();
    for (size_t p = 0; p < pane_rects_.size(); ++p) {
        const Rect &pr = pane_rects_[p];
        const auto idxs = pane_strip_indices(static_cast<uint8_t>(p));
        const float content_w = static_cast<float>(idxs.size()) * (sw + 6.0f) + 12.0f;
        const float max_scroll = std::max(0.0f, content_w - pr.w);
        pane_scroll_[p] = std::clamp(pane_scroll_[p], 0.0f, max_scroll);

        const float header_h = 22.0f;
        const Rect clip_r{ pr.x + 4.0f, pr.y + header_h, pr.w - 8.0f, pr.h - header_h - 4.0f };
        for (size_t k = 0; k < idxs.size(); ++k) {
            const float sx = pr.x + 6.0f + static_cast<float>(k) * (sw + 6.0f) - pane_scroll_[p];
            if (sx + sw < clip_r.x - 4.0f || sx > clip_r.x + clip_r.w + 4.0f) continue; /* 60 FPS viewport culling */
            const Rect sr{ sx, clip_r.y + 2.0f, sw, clip_r.h - 4.0f };
            build_strip_controls(strips_[idxs[k]], sr, clip_r);
        }
    }

    if (panel_master_dock_) {
        const Rect mr = stack_master
            ? Rect{ 12.0f, stage_y + grid_h + 8.0f, w_ - 24.0f, master_bot_h - 6.0f }
            : Rect{ 12.0f + grid_w + 10.0f, stage_y, master_w, grid_h };
        build_master_dock(mr);
    }

    if (any_bottom_dock) {
        const Rect br{ 12.0f, h_ - bottom_h - 10.0f, w_ - 24.0f, bottom_h };
        build_bottom_docks(br);
    }
}

void DawUi::build_mixer_subbar(float y) {
    const Palette &P = palette(dark_theme_);
    auto count_type = [&](StripType t) {
        uint32_t n = 0;
        for (const auto &it : strips_) if (it.visible && it.type == t) ++n;
        return n;
    };

    float x = 12.0f;
    struct FilterSpec { const char *id; const char *lbl; StripType t; Color col; };
    const FilterSpec filters[7] = {
        { "filter.ch",   "Канали",     StripType::Channel,  P.blue },
        { "filter.stem", "Bus",        StripType::Stem,     P.green },
        { "filter.dca",  "DCA",        StripType::Dca,      P.purple },
        { "filter.vca",  "VCA",        StripType::Vca,      P.cyan },
        { "filter.aux",  "Aux",        StripType::Aux,      P.amber },
        { "filter.ret",  "FX Ret",     StripType::Return,   P.pink },
        { "filter.mm",   "N-1",        StripType::MixMinus, P.blue },
    };
    for (const auto &f : filters) {
        const std::string lbl = std::string(f.lbl) + " " + std::to_string(count_type(f.t));
        const float bw = (f.t == StripType::Channel) ? 74.0f : (f.t == StripType::Return ? 68.0f : 56.0f);
        const StripType st = f.t;
        add(f.id, lbl, Kind::Chip, { x, y + 4.0f, bw, 28.0f },
            [this, st] { show_types_[static_cast<size_t>(st)] = !show_types_[static_cast<size_t>(st)]; ++view_epoch_; build(); },
            [this, st] { return show_types_[static_cast<size_t>(st)]; }, f.col, 8.0f);
        x += bw + 4.0f;
    }

    if (!ui_locked_) {
        add("menu.add", "+ Додати", Kind::Primary, { x + 4.0f, y + 4.0f, 76.0f, 28.0f },
            [this] { popover_ = (popover_ == PopoverKind::AddStrip ? PopoverKind::None : PopoverKind::AddStrip); ++view_epoch_; build(); },
            [this] { return popover_ == PopoverKind::AddStrip; }, { 0, 0, 0, 0 }, 8.0f);
        x += 84.0f;
    }

    /* v4.5.0 Phase 1 Console Quick Controls: Flip | Spill | Format | ChainFX | Gen | Suite Update */
    if (!ui_locked_ && w_ >= 1280.0f) {
        add("p1.flip", "Flip", Kind::Toggle, { x, y + 4.0f, 44.0f, 28.0f },
            [this] {
                p1_flip_ = !p1_flip_;
                e_.bus_graph().set_fader_flip(p1_flip_, 0u);
                ++view_epoch_;
                say(p1_flip_ ? "Fader Flip: Sends on Faders ON" : "Fader Flip OFF");
                build();
            },
            [this] { return p1_flip_; }, P.amber, 7.0f);
        x += 48.0f;
        add("p1.spill", "Spill", Kind::Toggle, { x, y + 4.0f, 46.0f, 28.0f },
            [this] {
                p1_spill_ = !p1_spill_;
                e_.bus_graph().set_spill(p1_spill_, 0u);
                ++view_epoch_;
                say(p1_spill_ ? "VCA/Bus Spill ON" : "VCA/Bus Spill OFF");
                build();
            },
            [this] { return p1_spill_; }, P.cyan, 7.0f);
        x += 50.0f;
        const std::string fmt_lbl = dsp::bus_format_name(static_cast<dsp::BusFormat>(p1_fmt_idx_));
        add("p1.fmt", fmt_lbl, Kind::Button, { x, y + 4.0f, 88.0f, 28.0f },
            [this] {
                if (e_.on_air()) { say("ON AIR: зміна формату шин заблокована"); ++view_epoch_; return; }
                p1_fmt_idx_ = static_cast<uint8_t>((p1_fmt_idx_ + 1u) % static_cast<uint8_t>(dsp::BusFormat::Count));
                (void)e_.bus_graph().set_main_format(0u, static_cast<dsp::BusFormat>(p1_fmt_idx_));
                ++view_epoch_;
                say(std::string("Main 1 Format: ") + dsp::bus_format_name(static_cast<dsp::BusFormat>(p1_fmt_idx_)));
                build();
            },
            nullptr, P.blue, 7.0f);
        x += 92.0f;
        add("p1.chainfx", "ChainFX " + std::to_string(e_.chain_fx(sel_).count()), Kind::Button, { x, y + 4.0f, 76.0f, 28.0f },
            [this] {
                const auto ft = static_cast<dsp::ChainFxType>(p1_fx_idx_);
                p1_fx_idx_ = static_cast<uint8_t>((p1_fx_idx_ + 1u) % static_cast<uint8_t>(dsp::ChainFxType::Count));
                if (e_.chain_fx(sel_).count() >= dsp::kMaxChainFxPerChan) e_.chain_fx(sel_).clear(e_.fx_arena());
                (void)e_.chain_fx(sel_).add_effect(e_.fx_arena(), ft, 0.5f, 0.5f);
                ++view_epoch_;
                say(std::string("ChainFX +") + dsp::chain_fx_name(ft));
                build();
            },
            [this] { return e_.chain_fx(sel_).count() > 0u; }, P.purple, 7.0f);
        x += 80.0f;
        add("p1.gen", "Gen", Kind::Toggle, { x, y + 4.0f, 42.0f, 28.0f },
            [this] {
                if (e_.on_air() && !p1_gen_on_) { say("ON AIR: генератор у Main PGM заблоковано"); ++view_epoch_; return; }
                p1_gen_on_ = !p1_gen_on_;
                e_.signal_gen().set_waveform(p1_gen_on_ ? graph::GenWaveform::Ebu1kNeg20 : graph::GenWaveform::Off);
                ++view_epoch_;
                say(p1_gen_on_ ? "Generator 1 kHz -20 dBFS ON" : "Generator OFF");
                build();
            },
            [this] { return p1_gen_on_; }, P.amber, 7.0f);
        x += 46.0f;
        add("upd.check", "Upd", Kind::Button, { x, y + 4.0f, 44.0f, 28.0f },
            [this] {
                ++p1_upd_clicks_;
                ++view_epoch_;
                const bool quiet = e_.on_air() || st_.transport == TransportState::Recording || st_.transport == TransportState::Playing;
                if (quiet) say("Quiet Show Mode: оновлення призупинено під час ефіру/запису");
                else say("Suite v" + suite_upd_.status().current_version + " (Ed25519 Auto-Update ready)");
            },
            nullptr, P.green, 7.0f);
        x += 48.0f;
    }

    /* Right side of subbar: Rec | Panels | Lock | Grid | MG 1..4 */
    float rx = w_ - 12.0f;

    const bool is_rec = (st_.transport == TransportState::Recording);
    const std::string rec_lbl = std::string(is_rec ? "■ Стоп (" : "● Запис (") + std::to_string(st_.armed) + ")";
    rx -= 92.0f;
    add("rec.quick", rec_lbl, is_rec ? Kind::Danger : Kind::Button, { rx, y + 4.0f, 92.0f, 28.0f },
        [this] {
            if (e_.transport() == TransportState::Recording) e_.stop_transport();
            else {
                if (!e_.running()) { std::string er; (void)e_.start(session_, er); }
                if (!e_.record()) say("Помилка старту запису");
            }
            st_ = e_.status();
            build();
        },
        [this] { return st_.transport == TransportState::Recording; }, P.red, 8.0f);
    rx -= 6.0f;

    rx -= 70.0f;
    add("menu.panels", "Панелі", Kind::Button, { rx, y + 4.0f, 70.0f, 28.0f },
        [this] { popover_ = (popover_ == PopoverKind::Customizer ? PopoverKind::None : PopoverKind::Customizer); ++view_epoch_; build(); },
        [this] { return popover_ == PopoverKind::Customizer; }, { 0, 0, 0, 0 }, 8.0f);
    rx -= 6.0f;

    rx -= 86.0f;
    add("ui.lock", ui_locked_ ? "🔒 Заблоков." : "🔓 Замок UI", Kind::Toggle, { rx, y + 4.0f, 86.0f, 28.0f },
        [this] { ui_locked_ = !ui_locked_; popover_ = PopoverKind::None; ++view_epoch_; build(); },
        [this] { return ui_locked_; }, P.amber, 8.0f);
    rx -= 8.0f;

    if (!ui_locked_) {
        const char *glbl[5] = { "1", "1|1", "1+2", "2×2", "В/Н" };
        const float gw = 34.0f;
        rx -= gw * 5.0f + 4.0f;
        for (int g = 0; g < 5; ++g) {
            const GridLayout gl = static_cast<GridLayout>(g);
            add("grid." + std::to_string(g), glbl[g], Kind::Segment, { rx + g * gw, y + 4.0f, gw - 1.0f, 28.0f },
                [this, gl] { grid_layout_ = gl; ++view_epoch_; build(); },
                [this, gl] { return grid_layout_ == gl; }, { 0, 0, 0, 0 }, 6.0f);
        }
        rx -= 8.0f;
    }

    /* MG 1..4 */
    if (rx - x > 175.0f) {
        const float mgw = 40.0f;
        rx -= mgw * 4.0f + 6.0f;
        for (uint32_t m = 0; m < kMuteGroups; ++m) {
            add("mg." + std::to_string(m), "MG" + std::to_string(m + 1u), Kind::Toggle,
                { rx + m * (mgw + 2.0f), y + 4.0f, mgw, 28.0f },
                [this, m] { toggle_mute_group(m); build(); },
                [this, m] { return mg_active_[m]; }, P.red, 7.0f);
        }
    }
}

void DawUi::build_strip_controls(const StripItem &it, const Rect &sr, const Rect &clip_r) {
    const Palette &P = palette(dark_theme_);
    const std::string pfx = "st." + std::to_string(static_cast<int>(it.type)) + "." + std::to_string(it.index) + ".";
    const float ix = sr.x + 6.0f;
    const float iw = sr.w - 12.0f;
    auto in_view = [&](const Rect &r) { return r.x + r.w > clip_r.x && r.x < clip_r.x + clip_r.w; };
    if (!in_view(sr)) return;

    const size_t ctrl_start = controls_.size();
    float y = sr.y + 4.0f;

    /* 1. Top Drag Header (ONLY drag zone for strip drag & drop!) */
    const Rect hdr_r{ sr.x, sr.y, sr.w, 34.0f };
    drag_zones_.push_back({ hdr_r, it.type, it.index, it.pane });
    if (!ui_locked_) {
        add(pfx + "rm", "×", Kind::Button, { sr.x + sr.w - 20.0f, y, 16.0f, 16.0f },
            [this, t = it.type, idx = it.index] { remove_strip(t, idx); }, nullptr, { 0, 0, 0, 0 }, 4.0f);
    }
    add(pfx + "sel", strip_title(it), Kind::Slot, { ix, y + 14.0f, iw, 17.0f },
        [this, it] {
            if (it.type == StripType::Channel) { sel_ = it.index; dsp_bus_mode_ = false; }
            else if (it.type == StripType::Stem) { dsp_bus_mode_ = true; dsp_bus_idx_ = 2u + (it.index % kStems); }
            ++view_epoch_;
            build();
        },
        [this, it] { return (it.type == StripType::Channel && sel_ == it.index); }, { 0, 0, 0, 0 }, 4.0f);
    y += 34.0f;

    /* 2. 3-state REC button (100% width) */
    if (strip_show_arm_) {
        const bool is_ch = (it.type == StripType::Channel);
        const bool armed = is_ch ? e_.track(it.index).arm.load() : (it.type == StripType::Stem);
        const bool rec_now = armed && (st_.transport == TransportState::Recording);
        const std::string rlbl = rec_now ? "● ЗАПИС" : (armed ? "● ГОТОВИЙ" : "REC");
        add(pfx + "arm", rlbl, rec_now ? Kind::Danger : Kind::Toggle, { ix, y, iw, 20.0f },
            [this, it] {
                if (it.type == StripType::Channel) {
                    const bool cur = e_.track(it.index).arm.load();
                    e_.track(it.index).arm.store(!cur);
                    e_.touch();
                    st_ = e_.status();
                } else {
                    say("Запис стемів вмикається у Запис і Мережа");
                }
                build();
            },
            [this, it] { return it.type == StripType::Channel ? e_.track(it.index).arm.load() : false; }, P.red, 5.0f);
        y += 24.0f;
    }

    /* 3. Optional Trim */
    if (strip_show_trim_ && it.type == StripType::Channel) {
        const float hw = (iw - 2.0f) * 0.5f;
        add(pfx + "trim.m", "Tr−", Kind::Button, { ix, y, hw, 18.0f },
            [this, idx = it.index] { auto &tr = e_.track(idx).p.trim_db; tr.store(std::max(-60.0f, tr.load() - 2.0f)); e_.touch(); },
            nullptr, { 0, 0, 0, 0 }, 4.0f);
        add(pfx + "trim.p", "Tr+", Kind::Button, { ix + hw + 2.0f, y, hw, 18.0f },
            [this, idx = it.index] { auto &tr = e_.track(idx).p.trim_db; tr.store(std::min(36.0f, tr.load() + 2.0f)); e_.touch(); },
            nullptr, { 0, 0, 0, 0 }, 4.0f);
        y += 22.0f;
    }

    /* 4. ШИНИ ТА ГРУПИ (PGM / CLN, clickable Bus, DCA / VCA, MG) */
    if (strip_show_routing_) {
        y += 12.0f; /* category label space */
        const float hw = (iw - 3.0f) * 0.5f;
        add(pfx + "pgm", "PGM", Kind::Toggle, { ix, y, hw, 19.0f },
            [this, it] {
                if (it.type == StripType::Channel) { e_.set_pgm(it.index, !plan_.ch[it.index].pgm); }
                else if (it.type == StripType::Stem) { const auto &b = plan_.bus[kBusStem0 + it.index]; e_.set_stem_assign(it.index, !b.to_pgm, b.to_clean); }
                else if (it.type == StripType::Return) { const auto &b = plan_.bus[kBusFx0 + it.index]; e_.set_fx_assign(it.index, !b.to_pgm, b.to_clean); }
                plan_ = e_.plan_copy(); build();
            },
            [this, it] {
                if (it.type == StripType::Channel) return plan_.ch[it.index].pgm;
                if (it.type == StripType::Stem) return plan_.bus[kBusStem0 + it.index].to_pgm;
                if (it.type == StripType::Return) return plan_.bus[kBusFx0 + it.index].to_pgm;
                return false;
            }, P.blue, 5.0f);
        add(pfx + "cln", "CLN", Kind::Toggle, { ix + hw + 3.0f, y, hw, 19.0f },
            [this, it] {
                if (it.type == StripType::Channel) { e_.set_clean(it.index, !plan_.ch[it.index].clean); }
                else if (it.type == StripType::Stem) { const auto &b = plan_.bus[kBusStem0 + it.index]; e_.set_stem_assign(it.index, b.to_pgm, !b.to_clean); }
                else if (it.type == StripType::Return) { const auto &b = plan_.bus[kBusFx0 + it.index]; e_.set_fx_assign(it.index, b.to_pgm, !b.to_clean); }
                plan_ = e_.plan_copy(); build();
            },
            [this, it] {
                if (it.type == StripType::Channel) return plan_.ch[it.index].clean;
                if (it.type == StripType::Stem) return plan_.bus[kBusStem0 + it.index].to_clean;
                if (it.type == StripType::Return) return plan_.bus[kBusFx0 + it.index].to_clean;
                return false;
            }, P.green, 5.0f);
        y += 22.0f;

        if (it.type == StripType::Channel) {
            const uint8_t stem = plan_.ch[it.index].stem;
            const std::string blbl = (stem > 0u) ? (std::string("Bus: ") + kStemNames[(stem - 1u) % kStems] + " ↗") : "Bus: —";
            add(pfx + "bus", blbl, Kind::Slot, { ix, y, iw, 18.0f },
                [this, idx = it.index] {
                    const uint8_t s = plan_.ch[idx].stem;
                    if (s > 0u) jump_to_strip(StripType::Stem, s - 1u);
                    else { e_.set_stem(idx, 1u); plan_ = e_.plan_copy(); build(); }
                },
                [this, idx = it.index] { return plan_.ch[idx].stem > 0u; }, P.green, 5.0f);
            y += 20.0f;

            const uint16_t dca_mask = e_.track(it.index).dca.load();
            int dca_id = -1;
            for (uint32_t d = 0; d < kDca; ++d) if (dca_mask & (1u << d)) { dca_id = static_cast<int>(d); break; }
            const int8_t vca_id = ch_vca_group_[it.index];
            add(pfx + "dca", dca_id >= 0 ? ("DCA " + std::to_string(dca_id + 1)) : "DCA —", Kind::Slot, { ix, y, hw, 18.0f },
                [this, idx = it.index, dca_id] {
                    if (dca_id >= 0) jump_to_strip(StripType::Dca, static_cast<uint32_t>(dca_id));
                    else { e_.track(idx).dca.store(1u); e_.touch(); build(); }
                },
                [dca_id] { return dca_id >= 0; }, P.purple, 5.0f);
            add(pfx + "vca", vca_id >= 0 ? ("VCA " + std::to_string(vca_id + 1)) : "VCA —", Kind::Slot, { ix + hw + 3.0f, y, hw, 18.0f },
                [this, idx = it.index, vca_id] {
                    if (vca_id >= 0) jump_to_strip(StripType::Vca, static_cast<uint32_t>(vca_id));
                    else { ch_vca_group_[idx] = 0; set_vca_level(0u, vca_db_[0]); build(); }
                },
                [vca_id] { return vca_id >= 0; }, P.cyan, 5.0f);
            y += 20.0f;

            const int8_t mg = ch_mg_group_[it.index];
            add(pfx + "mg", mg >= 0 ? ("MG " + std::to_string(mg + 1)) : "MG —", Kind::Slot, { ix, y, iw, 18.0f },
                [this, idx = it.index, mg] {
                    if (mg >= 0) toggle_mute_group(static_cast<uint32_t>(mg));
                    else { ch_mg_group_[idx] = 0; ++view_epoch_; }
                    build();
                },
                [this, mg] { return mg >= 0 && mg_active_[static_cast<size_t>(mg)]; }, P.red, 5.0f);
            y += 21.0f;
        }
    }

    /* 5. СЕНДИ / РЕТЕРНИ */
    if (strip_show_sends_ && it.type == StripType::Channel) {
        y += 12.0f;
        const uint16_t amask = plan_.ch[it.index].aux_on;
        const uint32_t first_aux = (amask & 1u) ? 0u : ((amask & 2u) ? 1u : 2u);
        const float adb = e_.track(it.index).aux_db[first_aux].load();
        add(pfx + "aux", "Aux " + std::to_string(first_aux + 1u) + f1(" %.0f", adb), Kind::Slot, { ix, y, iw, 18.0f },
            [this, first_aux] { jump_to_strip(StripType::Aux, first_aux); },
            [amask, first_aux] { return (amask & (1u << first_aux)) != 0u; }, P.amber, 5.0f);
        y += 20.0f;
        const float rdb = e_.track(it.index).aux_db[12].load();
        add(pfx + "ret", "R1 Plate" + f1(" %.0f", rdb), Kind::Slot, { ix, y, iw, 18.0f },
            [this] { jump_to_strip(StripType::Return, 0u); },
            [amask] { return (amask & (1u << 12u)) != 0u; }, P.pink, 5.0f);
        y += 21.0f;
    }

    /* 6. ПЛАГІНИ */
    if (strip_show_plugins_) {
        y += 12.0f;
        const bool is_ch = (it.type == StripType::Channel);
        const bool eq_on = is_ch ? e_.track(it.index).p.eq_on.load() : true;
        const bool cln_on = is_ch ? (e_.track(it.index).p.gate_on.load() || e_.track(it.index).p.clean.denoise_on.load()) : false;
        const bool cmp_on = is_ch ? e_.track(it.index).p.comp_on.load()
                          : (it.type == StripType::Stem ? e_.bus(kBusStem0 + it.index).comp.on.load() : false);

        auto add_plug_row = [&](const char *pid, const char *lbl, bool on, std::function<void()> on_bypass, ModalKind mk) {
            add(pfx + pid + ".b", "●", Kind::Slot, { ix, y, 18.0f, 18.0f }, std::move(on_bypass), [on] { return on; }, P.blue, 5.0f);
            add(pfx + pid, lbl, Kind::Slot, { ix + 19.0f, y, iw - 19.0f, 18.0f },
                [this, it, mk] {
                    if (it.type == StripType::Channel) { sel_ = it.index; dsp_bus_mode_ = false; }
                    else if (it.type == StripType::Stem) { dsp_bus_mode_ = true; dsp_bus_idx_ = 2u + (it.index % kStems); }
                    modal_ = mk;
                    popover_ = PopoverKind::None;
                    ++view_epoch_;
                    build();
                },
                [on] { return on; }, P.blue, 5.0f);
            y += 20.0f;
        };

        add_plug_row("peq", "8-Band EQ", eq_on,
            [this, it] {
                if (it.type == StripType::Channel) { auto &f = e_.track(it.index).p.eq_on; f.store(!f.load()); e_.touch(); }
                build();
            }, ModalKind::Dsp);
        if (is_ch) {
            add_plug_row("pcln", "Clean/Gate", cln_on,
                [this, idx = it.index] { auto &f = e_.track(idx).p.gate_on; f.store(!f.load()); e_.touch(); build(); },
                ModalKind::Clean);
        }
        add_plug_row("pcmp", it.type == StripType::Return ? "Spatial FX" : (it.type == StripType::Stem ? "Bus Glue" : "Opto Comp"),
            cmp_on,
            [this, it] {
                if (it.type == StripType::Channel) { auto &f = e_.track(it.index).p.comp_on; f.store(!f.load()); e_.touch(); }
                else if (it.type == StripType::Stem) { auto &f = e_.bus(kBusStem0 + it.index).comp.on; f.store(!f.load()); e_.touch(); }
                else if (it.type == StripType::Return) { auto &f = e_.fx_params(it.index).on; f.store(!f.load()); e_.touch(); }
                build();
            }, it.type == StripType::Return ? ModalKind::Automix : ModalKind::Comp);
        if (strip_show_gr_) y += 8.0f; /* GR bar */
    }

    /* 7. Bottom M / S / PFL-AFL reserved height = 66px; remaining vertical space is the Fader + Meter bay */
    const float bot_y = sr.y + sr.h - 62.0f;
    const float fader_h = std::max(54.0f, bot_y - y - 6.0f);
    const Rect fader_r{ ix + 18.0f, y + 2.0f, iw - 36.0f, fader_h };
    fader_zones_.push_back({ fader_r, it.type, it.index, false, 0u });

    /* 8. Bottom buttons: [M] [S] (50/50) + [PFL / AFL] (100%) */
    const float hw = (iw - 3.0f) * 0.5f;
    const float ms_y = sr.y + sr.h - 44.0f;
    add(pfx + "m", "M", Kind::Toggle, { ix, ms_y, hw, 20.0f },
        [this, it] {
            if (it.type == StripType::Channel) {
                ch_user_mute_[it.index] = !ch_user_mute_[it.index];
                const int8_t mg = ch_mg_group_[it.index];
                const bool m = ch_user_mute_[it.index] || (mg >= 0 && mg_active_[static_cast<size_t>(mg)]);
                e_.track(it.index).p.mute.store(m);
            } else if (it.type == StripType::Dca) {
                auto &m = e_.dca(it.index).mute; m.store(!m.load());
            } else if (it.type == StripType::Vca) {
                vca_mute_[it.index] = !vca_mute_[it.index];
            } else {
                const uint32_t b = (it.type == StripType::Stem) ? (kBusStem0 + it.index)
                                 : (it.type == StripType::Aux) ? (kBusAux0 + it.index)
                                 : (it.type == StripType::Return) ? (kBusFx0 + it.index) : (kBusMm0 + it.index);
                auto &m = e_.bus(b).mute; m.store(!m.load());
            }
            e_.touch();
            build();
        },
        [this, it] {
            if (it.type == StripType::Channel) return e_.track(it.index).p.mute.load();
            if (it.type == StripType::Dca) return e_.dca(it.index).mute.load();
            if (it.type == StripType::Vca) return vca_mute_[it.index];
            const uint32_t b = (it.type == StripType::Stem) ? (kBusStem0 + it.index)
                             : (it.type == StripType::Aux) ? (kBusAux0 + it.index)
                             : (it.type == StripType::Return) ? (kBusFx0 + it.index) : (kBusMm0 + it.index);
            return e_.bus(b).mute.load();
        }, P.red, 5.0f);

    add(pfx + "s", "S", Kind::Toggle, { ix + hw + 3.0f, ms_y, hw, 20.0f },
        [this, it] {
            if (it.type == StripType::Channel) { auto &s = e_.track(it.index).p.solo; s.store(!s.load()); e_.touch(); }
            else if (it.type == StripType::Vca) { vca_solo_[it.index] = !vca_solo_[it.index]; ++view_epoch_; }
            else {
                const uint32_t b = (it.type == StripType::Stem) ? (kBusStem0 + it.index)
                                 : (it.type == StripType::Aux) ? (kBusAux0 + it.index)
                                 : (it.type == StripType::Return) ? (kBusFx0 + it.index) : (kBusMm0 + it.index);
                auto &a = e_.bus(b).afl; a.store(!a.load()); e_.touch();
            }
            st_ = e_.status(); build();
        },
        [this, it] {
            if (it.type == StripType::Channel) return e_.track(it.index).p.solo.load();
            if (it.type == StripType::Vca) return vca_solo_[it.index];
            return false;
        }, P.amber, 5.0f);

    const bool is_ch = (it.type == StripType::Channel);
    add(pfx + "pfl", is_ch ? "PFL" : "AFL", Kind::Toggle, { ix, sr.y + sr.h - 22.0f, iw, 19.0f },
        [this, it] {
            if (it.type == StripType::Channel) { auto &p = e_.track(it.index).pfl; p.store(!p.load()); }
            else if (it.type != StripType::Dca && it.type != StripType::Vca) {
                const uint32_t b = (it.type == StripType::Stem) ? (kBusStem0 + it.index)
                                 : (it.type == StripType::Aux) ? (kBusAux0 + it.index)
                                 : (it.type == StripType::Return) ? (kBusFx0 + it.index) : (kBusMm0 + it.index);
                auto &a = e_.bus(b).afl; a.store(!a.load());
            } else {
                ++view_epoch_;
            }
            e_.touch(); st_ = e_.status(); build();
        },
        [this, it] {
            if (it.type == StripType::Channel) return e_.track(it.index).pfl.load();
            if (it.type == StripType::Dca || it.type == StripType::Vca) return false;
            const uint32_t b = (it.type == StripType::Stem) ? (kBusStem0 + it.index)
                             : (it.type == StripType::Aux) ? (kBusAux0 + it.index)
                             : (it.type == StripType::Return) ? (kBusFx0 + it.index) : (kBusMm0 + it.index);
            return e_.bus(b).afl.load();
        }, P.blue, 5.0f);

    /* Clip all controls belonging to this scrollable strip to its pane viewport */
    for (size_t ci = ctrl_start; ci < controls_.size(); ++ci) controls_[ci].clip = clip_r;
}

void DawUi::build_master_dock(const Rect &r) {
    const Palette &P = palette(dark_theme_);
    add("dock.open_master", f1("%.1f LUFS ↗", st_.pgm_loudness.short_term_lufs), Kind::Slot,
        { r.x + r.w - 94.0f, r.y + 8.0f, 84.0f, 22.0f },
        [this] { modal_ = ModalKind::Master; popover_ = PopoverKind::None; ++view_epoch_; build(); },
        nullptr, P.blue, 6.0f);

    const float col_w = (r.w - 24.0f) / 3.0f;
    const uint32_t mbuses[3] = { kBusPgm, kBusClean, kBusCue };
    const char *mids[3] = { "pgm", "clean", "cue" };
    const float f_top = r.y + 56.0f;
    const float f_bot = r.y + r.h - 358.0f;
    for (int i = 0; i < 3; ++i) {
        const float cx = r.x + 8.0f + i * (col_w + 4.0f);
        if (f_bot - f_top > 36.0f) {
            fader_zones_.push_back({ { cx + 6.0f, f_top, col_w - 26.0f, f_bot - f_top }, StripType::Stem, 0u, true, mbuses[i] });
        }
        const float by = r.y + r.h - 52.0f;
        if (i < 2) {
            add(std::string("mdock.afl.") + mids[i], "AFL", Kind::Toggle, { cx, by, col_w, 20.0f },
                [this, b = mbuses[i]] { auto &a = e_.bus(b).afl; a.store(!a.load()); e_.touch(); st_ = e_.status(); build(); },
                [this, b = mbuses[i]] { return e_.bus(b).afl.load(); }, P.blue, 5.0f);
            add(std::string("mdock.m.") + mids[i], "M", Kind::Toggle, { cx, by + 24.0f, col_w, 20.0f },
                [this, i, b = mbuses[i]] {
                    if (i == 0 && e_.on_air()) { say("Mute PGM заборонено в ON AIR"); return; }
                    if (i == 0) { e_.master_mute.store(!e_.master_mute.load()); }
                    else { auto &m = e_.bus(b).mute; m.store(!m.load()); }
                    e_.touch(); build();
                },
                [this, i, b = mbuses[i]] { return i == 0 ? e_.master_mute.load() : e_.bus(b).mute.load(); }, P.red, 5.0f);
        } else {
            add("mdock.cue.mono", "Mono", Kind::Toggle, { cx, by, col_w, 20.0f },
                [this] { e_.cue_mono.store(!e_.cue_mono.load()); e_.touch(); build(); },
                [this] { return e_.cue_mono.load(); }, P.amber, 5.0f);
            add("mdock.cue.dim", "Dim −20", Kind::Toggle, { cx, by + 24.0f, col_w, 20.0f },
                [this] { e_.cue_dim.store(!e_.cue_dim.load()); e_.touch(); build(); },
                [this] { return e_.cue_dim.load(); }, P.amber, 5.0f);
        }
    }

    /* v4.6.0 Phase 2 Broadcast Monitoring: Solo Mode, CR Dim/Binaural, Studio Auto-Cut, TB 1..4, Talk Direct, AFV */
    const float p2x = r.x + 8.0f;
    const float p2w = r.w - 16.0f;
    const float w3 = (p2w - 8.0f) / 3.0f;
    const float r1y = r.y + r.h - 134.0f;
    const char *kSoloLbl[6] = { "PFL", "AFL", "A+P", "SIP", "Hyb", "Bst" };
    add("p2.solo.mode", std::string("Solo:") + kSoloLbl[p2_solo_mode_ % 6u], Kind::Button, { p2x, r1y, w3, 22.0f },
        [this] {
            p2_solo_mode_ = static_cast<uint8_t>((p2_solo_mode_ + 1u) % 6u);
            e_.solo_monitor().set_solo_mode(static_cast<monitor::SoloMode>(p2_solo_mode_));
            ++view_epoch_;
            build();
        },
        nullptr, P.blue, 5.0f);
    add("p2.solo.clear", "Clr Solo", Kind::Button, { p2x + w3 + 4.0f, r1y, w3, 22.0f },
        [this] {
            e_.solo_monitor().clear_all_solo();
            e_.clear_cue();
            ++p2_solo_clears_;
            ++view_epoch_;
            build();
        },
        nullptr, P.amber, 5.0f);
    add("p2.afv.master", "AFV", Kind::Toggle, { p2x + 2.0f * (w3 + 4.0f), r1y, w3, 22.0f },
        [this] {
            p2_afv_master_ = !p2_afv_master_;
            e_.afv().set_master_enable(p2_afv_master_);
            ++view_epoch_;
            say(p2_afv_master_ ? "AFV (Audio Follows Video) ON" : "AFV OFF");
            build();
        },
        [this] { return p2_afv_master_; }, P.green, 5.0f);

    const float r2y = r.y + r.h - 108.0f;
    add("p2.cr.dim", "CR Dim", Kind::Toggle, { p2x, r2y, w3, 22.0f },
        [this] {
            p2_cr_dim_ = !p2_cr_dim_;
            auto cfg = e_.solo_monitor().cr_config();
            cfg.dim_on = p2_cr_dim_;
            e_.solo_monitor().set_cr_config(cfg);
            ++view_epoch_;
            build();
        },
        [this] { return p2_cr_dim_; }, P.amber, 5.0f);
    add("p2.cr.bin", "Binaural", Kind::Toggle, { p2x + w3 + 4.0f, r2y, w3, 22.0f },
        [this] {
            p2_cr_bin_ = !p2_cr_bin_;
            auto cfg = e_.solo_monitor().cr_config();
            cfg.binaural_hrtf = p2_cr_bin_;
            e_.solo_monitor().set_cr_config(cfg);
            ++view_epoch_;
            build();
        },
        [this] { return p2_cr_bin_; }, P.cyan, 5.0f);
    add("p2.stu.cut", "StuCut", Kind::Toggle, { p2x + 2.0f * (w3 + 4.0f), r2y, w3, 22.0f },
        [this] {
            p2_stu_cut_ = !p2_stu_cut_;
            auto cfg = e_.solo_monitor().studio_config();
            cfg.auto_cut_on_mic = p2_stu_cut_;
            e_.solo_monitor().set_studio_config(cfg);
            ++view_epoch_;
            build();
        },
        [this] { return p2_stu_cut_; }, P.red, 5.0f);

    const float r3y = r.y + r.h - 82.0f;
    const float w5 = (p2w - 12.0f) / 5.0f;
    for (uint32_t g = 0u; g < 4u; ++g) {
        add("p2.tb." + std::to_string(g + 1u), "TB" + std::to_string(g + 1u), Kind::Toggle,
            { p2x + static_cast<float>(g) * (w5 + 3.0f), r3y, w5, 22.0f },
            [this, g] {
                p2_tb_on_[g] = !p2_tb_on_[g];
                e_.talkback().set_group_pressed(g, p2_tb_on_[g]);
                ++view_epoch_;
                build();
            },
            [this, g] { return p2_tb_on_[g]; }, P.purple, 5.0f);
    }
    add("p2.tb.direct", "TDir", Kind::Toggle, { p2x + 4.0f * (w5 + 3.0f), r3y, w5, 22.0f },
        [this] {
            p2_tb_direct_ = !p2_tb_direct_;
            e_.talkback().set_talk_direct(p2_tb_direct_, 1u, 1u);
            ++view_epoch_;
            build();
        },
        [this] { return p2_tb_direct_; }, P.pink, 5.0f);

    /* v4.7.0 Phase 3 Show/Template, ISO/VSC Loc1, Cue Player, Snapshots [Prev|Recall|Next] & GPI Action */
    const float r4y = r.y + r.h - 188.0f;
    add("p3.show.tmpl", "Show/Tmpl", Kind::Button, { p2x, r4y, w3, 22.0f },
        [this] {
            p3_tmpl_idx_ = static_cast<uint8_t>((p3_tmpl_idx_ + 1u) % static_cast<uint8_t>(show::FactoryTemplate::Count));
            std::string er;
            const auto tmpl = static_cast<show::FactoryTemplate>(p3_tmpl_idx_);
            if (!show::ShowPackageManager::apply_factory_template(tmpl, e_.show_context(), e_.on_air(),
                                                                  e_.transport() == TransportState::Recording, er)) {
                say(er);
            } else {
                say(std::string("Template: ") + show::factory_template_name(tmpl));
            }
            ++view_epoch_;
            build();
        },
        nullptr, P.blue, 5.0f);
    add("p3.vsc.loc1", "VSC/Loc1", Kind::Toggle, { p2x + w3 + 4.0f, r4y, w3, 22.0f },
        [this] {
            if (!e_.iso_recorder().set_vsc_global(!p3_vsc_on_)) {
                say("ON AIR: VSC заблоковано");
            } else {
                p3_vsc_on_ = !p3_vsc_on_;
                e_.iso_recorder().set_locator(0u, st_.position, "Loc 1");
            }
            ++view_epoch_;
            build();
        },
        [this] { return p3_vsc_on_; }, P.amber, 5.0f);
    add("p3.cue.pad1", "Cue 1", Kind::Button, { p2x + 2.0f * (w3 + 4.0f), r4y, w3, 22.0f },
        [this] {
            e_.cue_player().play_cue(0u);
            ++p3_cue_triggers_;
            ++view_epoch_;
            build();
        },
        [this] { return e_.cue_player().is_playing(0u); }, P.green, 5.0f);

    const float r5y = r.y + r.h - 162.0f;
    const float w4 = (p2w - 9.0f) / 4.0f;
    add("p3.snap.prev", "◀", Kind::Button, { p2x, r5y, w4, 22.0f },
        [this] { (void)e_.snapshots().recall_prev(); ++p3_snap_clicks_; ++view_epoch_; build(); },
        nullptr, P.cyan, 5.0f);
    add("p3.snap.recall", "Snap", Kind::Button, { p2x + w4 + 3.0f, r5y, w4, 22.0f },
        [this] {
            if (e_.snapshots().used_count() == 0u) (void)e_.snapshots().store_snapshot(0u, "Scene 1", 250.0f);
            (void)e_.snapshots().recall_snapshot(e_.snapshots().active_index());
            ++p3_snap_clicks_;
            ++view_epoch_;
            build();
        },
        nullptr, P.cyan, 5.0f);
    add("p3.snap.next", "▶", Kind::Button, { p2x + 2.0f * (w4 + 3.0f), r5y, w4, 22.0f },
        [this] { (void)e_.snapshots().recall_next(); ++p3_snap_clicks_; ++view_epoch_; build(); },
        nullptr, P.cyan, 5.0f);
    add("p3.gpi.act1", "GPI 1", Kind::Button, { p2x + 3.0f * (w4 + 3.0f), r5y, w4, 22.0f },
        [this] {
            (void)e_.actions().trigger_gpi(0u, [](const show::ActionStep &) {});
            ++p3_gpi_clicks_;
            ++view_epoch_;
            build();
        },
        nullptr, P.purple, 5.0f);

    /* v4.8.0 Phase 4 Operating Modes (Primary/Failsafe/Remote/Prep), TAKEOVER & Push Show */
    const float r6y = r.y + r.h - 214.0f;
    const auto cur_mode = static_cast<cluster::OperatingMode>(p4_mode_idx_ % 4u);
    add("p4.mode", cluster::operating_mode_name(cur_mode), Kind::Button, { p2x, r6y, w3, 22.0f },
        [this] {
            if (e_.on_air() && e_.cluster().is_active_primary()) {
                say("ON AIR: перемикання режиму Primary заблоковано");
                ++view_epoch_;
                return;
            }
            p4_mode_idx_ = static_cast<uint8_t>((p4_mode_idx_ + 1u) % 4u);
            const auto next_m = static_cast<cluster::OperatingMode>(p4_mode_idx_);
            (void)e_.cluster().set_operating_mode(next_m);
            ++view_epoch_;
            say(std::string("Mode: ") + cluster::operating_mode_name(next_m));
            build();
        },
        nullptr, P.blue, 5.0f);
    add("p4.takeover", "TAKEOVER", Kind::Danger, { p2x + w3 + 4.0f, r6y, w3, 22.0f },
        [this] {
            ++p4_takeover_clicks_;
            if (e_.cluster().trigger_manual_takeover()) say("FAILSAFE ACTIVE PRIMARY (Takeover)");
            else say("Takeover доступний лише в режимі Failsafe");
            ++view_epoch_;
            build();
        },
        nullptr, P.red, 5.0f);
    add("p4.push_show", "Push Show", Kind::Button, { p2x + 2.0f * (w3 + 4.0f), r6y, w3, 22.0f },
        [this] {
            ++p4_push_clicks_;
            if (e_.on_air()) say("ON AIR: Push Show заблоковано");
            else say("Prep Push Show ready");
            ++view_epoch_;
            build();
        },
        nullptr, P.green, 5.0f);

    /* v5.0.0 Phase 5 Modular Panes (Index / Meter Bridge / Inspector) + Meter Tap/Clear + Surface Hub */
    const float r7y = r.y + r.h - 266.0f;
    add("p5.index.toggle", "Index", Kind::Toggle, { p2x, r7y, w3, 22.0f },
        [this] { p5_index_open_ = !p5_index_open_; ++view_epoch_; build(); },
        [this] { return p5_index_open_; }, P.cyan, 5.0f);
    add("p5.bridge.toggle", "Bridge", Kind::Toggle, { p2x + w3 + 4.0f, r7y, w3, 22.0f },
        [this] { p5_bridge_open_ = !p5_bridge_open_; ++view_epoch_; build(); },
        [this] { return p5_bridge_open_; }, P.green, 5.0f);
    add("p5.insp.toggle", "Inspector", Kind::Toggle, { p2x + 2.0f * (w3 + 4.0f), r7y, w3, 22.0f },
        [this] { p5_inspector_open_ = !p5_inspector_open_; ++view_epoch_; build(); },
        [this] { return p5_inspector_open_; }, P.blue, 5.0f);

    const float r8y = r.y + r.h - 240.0f;
    add("p5.bridge.tap", p5_bridge_pre_ ? "Mtr:Pre" : "Mtr:Post", Kind::Toggle, { p2x, r8y, w3, 22.0f },
        [this] {
            p5_bridge_pre_ = !p5_bridge_pre_;
            auto cfg = e_.meter_bridge().config();
            cfg.tap_mode = p5_bridge_pre_ ? dsp::MeterTapMode::PreFader : dsp::MeterTapMode::PostFader;
            e_.meter_bridge().set_config(cfg);
            ++view_epoch_;
            build();
        },
        [this] { return p5_bridge_pre_; }, P.amber, 5.0f);
    add("p5.bridge.clr", "Clr Clip", Kind::Button, { p2x + w3 + 4.0f, r8y, w3, 22.0f },
        [this] {
            e_.meter_bridge().clear_all_clips_and_peaks();
            ++p5_clip_clears_;
            ++view_epoch_;
            build();
        },
        nullptr, P.red, 5.0f);
    add("p5.surf.dual", "MCU/OSC", Kind::Button, { p2x + 2.0f * (w3 + 4.0f), r8y, w3, 22.0f },
        [this] {
            ++p5_surf_clicks_;
            control::SurfaceNavContext nav = e_.surface_hub().surface_nav(control::SurfaceKind::Desktop);
            nav.selected_channel = sel_;
            e_.surface_hub().set_surface_nav(control::SurfaceKind::Desktop, nav);
            ++view_epoch_;
            say("SurfaceHub Dual Operation (MCU / OSC / Tablet) ready");
            build();
        },
        nullptr, P.purple, 5.0f);

    /* v5.1.0 ChronoFX v1.1 Shell & Flagship #01 ChronoQ-24 Quick Controls */
    const float r9y = r.y + r.h - 318.0f;
    const char *kAbLbl[4] = { "CFX:A", "CFX:B", "CFX:C", "CFX:D" };
    const char *kQualLbl[3] = { "0-smp", "NatPh", "LinHQ" };
    add("cfx.shell.ab", kAbLbl[cfx_ab_slot_ % 4u], Kind::Button, { p2x, r9y, w3, 22.0f },
        [this] { cfx_ab_slot_ = static_cast<uint8_t>((cfx_ab_slot_ + 1u) % 4u); ++view_epoch_; build(); },
        nullptr, P.cyan, 5.0f);
    add("cfx.shell.macro", cfx_macro_view_ ? "Macro" : "Expert", Kind::Toggle, { p2x + w3 + 4.0f, r9y, w3, 22.0f },
        [this] { cfx_macro_view_ = !cfx_macro_view_; ++view_epoch_; build(); },
        [this] { return cfx_macro_view_; }, P.blue, 5.0f);
    add("cfx.shell.qual", kQualLbl[cfx_quality_ % 3u], Kind::Button, { p2x + 2.0f * (w3 + 4.0f), r9y, w3, 22.0f },
        [this] { cfx_quality_ = static_cast<uint8_t>((cfx_quality_ + 1u) % 3u); ++view_epoch_; build(); },
        nullptr, P.amber, 5.0f);

    const float r10y = r.y + r.h - 292.0f;
    const float w2 = (p2w - 4.0f) * 0.5f;
    add("cfx.q24.fb_catch", "FB Catch", Kind::Button, { p2x, r10y, w2, 22.0f },
        [this] { ++cfx_fb_catch_clicks_; ++view_epoch_; say("ChronoQ-24 Feedback Catch armed"); build(); },
        nullptr, P.red, 5.0f);
    add("cfx.q24.mask", "Mask Radar", Kind::Toggle, { p2x + w2 + 4.0f, r10y, w2, 22.0f },
        [this] { cfx_mask_radar_ = !cfx_mask_radar_; ++view_epoch_; build(); },
        [this] { return cfx_mask_radar_; }, P.green, 5.0f);

    /* v5.6.0 ChronoFX Complete 50/50 Catalog Browser + IRC 1..5 Maximizer Profile */
    const float r11y = r.y + r.h - 344.0f;
    static const char *const kCfxShort[50] = {
        "Q-24", "FBShld", "73-SSL", "Pultec", "Sculpt", "API-V", "AutoMt", "VoiceRX",
        "RmDry", "DeBld", "Esser", "Hum50", "Plosv", "DeClip", "Stress", "Opto2A",
        "FET76", "VariMu", "OTT-6", "Rider", "Dugan64", "LowEnd", "Mantra", "ZeroTn",
        "Harm8", "Formnt", "Voc32", "VintSp", "CapChm", "ConvIR", "Shimmr", "Echo30",
        "Crystl", "Studer", "Decap5", "SubBs", "AmpSSM", "Dim320", "RhyMod", "IRC5",
        "Stab16", "StMono", "AmbiX", "R128Au", "Align", "Drums", "Sampl", "Keys3",
        "Synth", "Sting"
    };
    add("cfx.browser.plug", std::string("CFX:") + kCfxShort[cfx_catalog_idx_ % 50u], Kind::Button, { p2x, r11y, w3, 22.0f },
        [this] { cfx_catalog_idx_ = static_cast<uint8_t>((cfx_catalog_idx_ + 1u) % 50u); ++view_epoch_; build(); },
        nullptr, P.blue, 5.0f);
    add("cfx.browser.open", cfx_windows_.empty() ? "UI ↗" : "UI ×", Kind::Toggle, { p2x + w3 + 4.0f, r11y, w3, 22.0f },
        [this] {
            if (cfx_windows_.empty()) {
                const auto &all50 = cfx_ui_all50_plugin_names();
                open_cfx_window(all50[cfx_catalog_idx_ % all50.size()], nullptr);
            } else {
                close_all_cfx_windows();
            }
            build();
        },
        [this] { return !cfx_windows_.empty(); }, P.cyan, 5.0f);
    add("cfx.irc.mode", "IRC " + std::to_string((cfx_irc_mode_ % 5u) + 1u), Kind::Button, { p2x + 2.0f * (w3 + 4.0f), r11y, w3, 22.0f },
        [this] { cfx_irc_mode_ = static_cast<uint8_t>((cfx_irc_mode_ + 1u) % 5u); ++view_epoch_; build(); },
        nullptr, P.purple, 5.0f);
}

void DawUi::build_bottom_docks(const Rect &r) {
    const Palette &P = palette(dark_theme_);
    int n = (panel_dock_dsp_ ? 1 : 0) + (panel_dock_r128_ ? 1 : 0) + (panel_dock_fx_ ? 1 : 0) + (panel_dock_rec_ ? 1 : 0);
    if (n <= 0) return;
    const float cw = (r.w - static_cast<float>(n - 1) * 8.0f) / static_cast<float>(n);
    float x = r.x;
    if (panel_dock_dsp_) {
        add("bdock.dsp.open", "Відкрити DSP ↗", Kind::Slot, { x + cw - 110.0f, r.y + 8.0f, 100.0f, 22.0f },
            [this] { modal_ = ModalKind::Dsp; ++view_epoch_; build(); }, nullptr, P.blue, 6.0f);
        add("bdock.dsp.eq", "EQ", Kind::Toggle, { x + 10.0f, r.y + 42.0f, 52.0f, 24.0f },
            [this] { auto &f = e_.track(sel_).p.eq_on; f.store(!f.load()); e_.touch(); build(); },
            [this] { return e_.track(sel_).p.eq_on.load(); }, P.blue, 6.0f);
        add("bdock.dsp.comp", "Comp", Kind::Toggle, { x + 68.0f, r.y + 42.0f, 58.0f, 24.0f },
            [this] { auto &f = e_.track(sel_).p.comp_on; f.store(!f.load()); e_.touch(); build(); },
            [this] { return e_.track(sel_).p.comp_on.load(); }, P.amber, 6.0f);
        add("bdock.dsp.clean", "Denoise", Kind::Toggle, { x + 132.0f, r.y + 42.0f, 70.0f, 24.0f },
            [this] { auto &f = e_.track(sel_).p.clean.denoise_on; f.store(!f.load()); e_.touch(); build(); },
            [this] { return e_.track(sel_).p.clean.denoise_on.load(); }, P.green, 6.0f);
        x += cw + 8.0f;
    }
    if (panel_dock_r128_) {
        add("bdock.r128.open", "R128 ↗", Kind::Slot, { x + cw - 72.0f, r.y + 8.0f, 62.0f, 22.0f },
            [this] { modal_ = ModalKind::Master; ++view_epoch_; build(); }, nullptr, P.blue, 6.0f);
        add("bdock.r128.rst", "Reset I", Kind::Button, { x + 10.0f, r.y + 76.0f, 64.0f, 24.0f },
            [this] { e_.reset_all_loudness(); build(); }, nullptr, { 0, 0, 0, 0 }, 6.0f);
        x += cw + 8.0f;
    }
    if (panel_dock_fx_) {
        add("bdock.fx.open", "Автомікс і FX ↗", Kind::Slot, { x + cw - 118.0f, r.y + 8.0f, 108.0f, 22.0f },
            [this] { modal_ = ModalKind::Automix; ++view_epoch_; build(); }, nullptr, P.pink, 6.0f);
        for (uint32_t fx = 0; fx < kFx; ++fx) {
            add("bdock.fx." + std::to_string(fx), kFxShort[fx], Kind::Toggle,
                { x + 10.0f + fx * 62.0f, r.y + 42.0f, 58.0f, 24.0f },
                [this, fx] { auto &f = e_.fx_params(fx).on; f.store(!f.load()); e_.touch(); build(); },
                [this, fx] { return e_.fx_params(fx).on.load(); }, P.pink, 6.0f);
        }
        x += cw + 8.0f;
    }
    if (panel_dock_rec_) {
        add("bdock.rec.open", "Мережа ↗", Kind::Slot, { x + cw - 82.0f, r.y + 8.0f, 72.0f, 22.0f },
            [this] { modal_ = ModalKind::System; ++view_epoch_; build(); }, nullptr, P.green, 6.0f);
    }
}

/* ============================================================================
 * TAB 2: ОБРОБКА (FULL-SCREEN OR MODAL DSP INSPECTOR)
 * ============================================================================ */

void DawUi::build_dsp_view(const Rect &r, bool modal_mode) {
    const Palette &P = palette(dark_theme_);
    const bool ov = modal_mode;
    const float y0 = r.y + (modal_mode ? 46.0f : 8.0f);

    /* Top selector bar: Channel vs Bus Glue + Presets + Copy/Paste */
    add("dsp.mode.ch", "Канал " + std::to_string(sel_ + 1u), Kind::Segment, { r.x + 12.0f, y0, 104.0f, 28.0f },
        [this] { dsp_bus_mode_ = false; ++view_epoch_; build(); },
        [this] { return !dsp_bus_mode_; }, { 0, 0, 0, 0 }, 7.0f, ov);
    add("dsp.mode.bus", "Bus Glue", Kind::Segment, { r.x + 118.0f, y0, 92.0f, 28.0f },
        [this] { dsp_bus_mode_ = true; ++view_epoch_; build(); },
        [this] { return dsp_bus_mode_; }, { 0, 0, 0, 0 }, 7.0f, ov);
    add("dsp.ch.prev", "◀", Kind::Button, { r.x + 218.0f, y0, 28.0f, 28.0f },
        [this] { sel_ = (sel_ + active_ch_count_ - 1u) % active_ch_count_; ++view_epoch_; build(); }, nullptr, { 0, 0, 0, 0 }, 7.0f, ov);
    add("dsp.ch.next", "▶", Kind::Button, { r.x + 248.0f, y0, 28.0f, 28.0f },
        [this] { sel_ = (sel_ + 1u) % active_ch_count_; ++view_epoch_; build(); }, nullptr, { 0, 0, 0, 0 }, 7.0f, ov);

    const char *pnames[6] = { "Host", "Guest", "Crowd", "Music", "News", "Flat" };
    float px = r.x + 290.0f;
    for (uint32_t pi = 0; pi < 6u; ++pi) {
        if (px + 54.0f > r.x + r.w - 140.0f) break;
        add("dsp.preset." + std::to_string(pi), pnames[pi], Kind::Button, { px, y0, 52.0f, 28.0f },
            [this, pi] { e_.track(sel_).p.apply_preset(static_cast<dsp::ChannelPreset>(pi)); e_.touch(); build(); },
            nullptr, { 0, 0, 0, 0 }, 7.0f, ov);
        px += 56.0f;
    }
    add("dsp.copy", "Copy", Kind::Button, { r.x + r.w - 132.0f, y0, 56.0f, 28.0f },
        [this] { dsp_clip_ = e_.track(sel_).p.snapshot(); ++dsp_clip_gen_; say("DSP скопійовано"); build(); },
        nullptr, { 0, 0, 0, 0 }, 7.0f, ov);
    add("dsp.paste", "Paste", Kind::Button, { r.x + r.w - 70.0f, y0, 58.0f, 28.0f },
        [this] {
            if (dsp_clip_gen_ > 0u) { e_.track(sel_).p.apply_snapshot(dsp_clip_); e_.touch(); say("DSP вставлено"); build(); }
        }, nullptr, { 0, 0, 0, 0 }, 7.0f, ov);

    /* EQ Graph Area */
    const float eq_y = y0 + 38.0f;
    const float eq_h = modal_mode ? 150.0f : 210.0f;
    eq_graph_rect_ = { r.x + 12.0f, eq_y, r.w - 24.0f, eq_h };

    /* 8-Band Selector + Band Controls */
    const float by = eq_y + eq_h + 10.0f;
    const float bw = std::min(74.0f, (r.w - 24.0f - 240.0f) / 8.0f);
    for (uint32_t b = 0; b < dsp::kEqBands; ++b) {
        add("dsp.band." + std::to_string(b), "B" + std::to_string(b + 1u), Kind::Segment,
            { r.x + 12.0f + b * (bw + 3.0f), by, bw, 26.0f },
            [this, b] { eq_band_ = b; ++view_epoch_; build(); },
            [this, b] { return eq_band_ == b; }, P.blue, 6.0f, ov);
    }
    float bx = r.x + 12.0f + 8.0f * (bw + 3.0f) + 8.0f;
    add("dsp.eq.on", "EQ On", Kind::Toggle, { bx, by, 58.0f, 26.0f },
        [this] { auto &f = e_.track(sel_).p.eq_on; f.store(!f.load()); e_.touch(); build(); },
        [this] { return e_.track(sel_).p.eq_on.load(); }, P.blue, 6.0f, ov);
    add("dsp.eq.gminus", "G−", Kind::Button, { bx + 62.0f, by, 34.0f, 26.0f },
        [this] { auto &g = e_.track(sel_).p.eq8.bands[eq_band_].gain_db; g.store(std::max(-24.0f, g.load() - 1.5f)); e_.touch(); build(); },
        nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("dsp.eq.gplus", "G+", Kind::Button, { bx + 98.0f, by, 34.0f, 26.0f },
        [this] { auto &g = e_.track(sel_).p.eq8.bands[eq_band_].gain_db; g.store(std::min(24.0f, g.load() + 1.5f)); e_.touch(); build(); },
        nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("dsp.eq.dyn", "Dyn", Kind::Toggle, { bx + 136.0f, by, 44.0f, 26.0f },
        [this] { auto &d = e_.track(sel_).p.eq8.bands[eq_band_].dyn_on; d.store(!d.load()); e_.touch(); build(); },
        [this] { return e_.track(sel_).p.eq8.bands[eq_band_].dyn_on.load(); }, P.amber, 6.0f, ov);
    if (bx + 260.0f < r.x + r.w) {
        add("dsp.eq.killfb", "Auto-Notch", Kind::Danger, { bx + 184.0f, by, 78.0f, 26.0f },
            [this] { auto &v = e_.track(sel_).p.eq8.auto_notch; v.store(!v.load()); e_.touch(); build(); },
            [this] { return e_.track(sel_).p.eq8.auto_notch.load(); }, P.red, 6.0f, ov);
    }

    /* 3 Bottom Cards: Input/Hot-Spare | Speech Clean | VCA/Opto Dynamics */
    const float cy = by + 36.0f;
    const float ch = std::max(140.0f, r.y + r.h - cy - 12.0f);
    const float cw = (r.w - 40.0f) / 3.0f;

    /* Card 1: Input & Hot-Spare */
    float x1 = r.x + 12.0f;
    add("dsp.trim.minus", "Trim −", Kind::Button, { x1 + 10.0f, cy + 36.0f, 64.0f, 26.0f },
        [this] { auto &v = e_.track(sel_).p.trim_db; v.store(std::max(-60.0f, v.load() - 2.0f)); e_.touch(); build(); }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("dsp.trim.plus", "Trim +", Kind::Button, { x1 + 78.0f, cy + 36.0f, 64.0f, 26.0f },
        [this] { auto &v = e_.track(sel_).p.trim_db; v.store(std::min(36.0f, v.load() + 2.0f)); e_.touch(); build(); }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("dsp.pol", "Ø Phase", Kind::Toggle, { x1 + 148.0f, cy + 36.0f, 68.0f, 26.0f },
        [this] { auto &v = e_.track(sel_).p.phase; v.store(!v.load()); e_.touch(); build(); },
        [this] { return e_.track(sel_).p.phase.load(); }, P.amber, 6.0f, ov);
    add("dsp.align.plus", "Delay +1ms", Kind::Button, { x1 + 10.0f, cy + 72.0f, 92.0f, 26.0f },
        [this] { auto &v = e_.track(sel_).p.align_delay_ms; v.store(std::min(500.0f, v.load() + 1.0f)); e_.touch(); build(); }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("dsp.align.zero", "0 ms", Kind::Button, { x1 + 108.0f, cy + 72.0f, 52.0f, 26.0f },
        [this] { e_.track(sel_).p.align_delay_ms.store(0.0f); e_.touch(); build(); }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("dsp.failover", "Hot-Spare Auto", Kind::Toggle, { x1 + 10.0f, cy + 106.0f, 128.0f, 26.0f },
        [this] {
            const auto cur = static_cast<FailoverMode>(plan_.ch[sel_].failover_mode);
            e_.set_failover_mode(sel_, cur == FailoverMode::Auto ? FailoverMode::Off : FailoverMode::Auto);
            plan_ = e_.plan_copy(); build();
        },
        [this] { return plan_.ch[sel_].failover_mode == static_cast<uint8_t>(FailoverMode::Auto); }, P.green, 6.0f, ov);

    /* Card 2: Speech Clean */
    float x2 = x1 + cw + 8.0f;
    add("dsp.dehum", "De-Hum 50Hz", Kind::Toggle, { x2 + 10.0f, cy + 36.0f, 102.0f, 26.0f },
        [this] { auto &v = e_.track(sel_).p.clean.dehum_on; v.store(!v.load()); e_.touch(); build(); },
        [this] { return e_.track(sel_).p.clean.dehum_on.load(); }, P.green, 6.0f, ov);
    add("dsp.denoise", "Denoiser", Kind::Toggle, { x2 + 118.0f, cy + 36.0f, 88.0f, 26.0f },
        [this] { auto &v = e_.track(sel_).p.clean.denoise_on; v.store(!v.load()); e_.touch(); build(); },
        [this] { return e_.track(sel_).p.clean.denoise_on.load(); }, P.green, 6.0f, ov);
    add("dsp.gate", "De-Bleed Gate", Kind::Toggle, { x2 + 10.0f, cy + 72.0f, 108.0f, 26.0f },
        [this] { auto &v = e_.track(sel_).p.gate_on; v.store(!v.load()); e_.touch(); build(); },
        [this] { return e_.track(sel_).p.gate_on.load(); }, P.amber, 6.0f, ov);
    add("dsp.deess", "De-Esser", Kind::Toggle, { x2 + 124.0f, cy + 72.0f, 82.0f, 26.0f },
        [this] { auto &v = e_.track(sel_).p.clean.deess_on; v.store(!v.load()); e_.touch(); build(); },
        [this] { return e_.track(sel_).p.clean.deess_on.load(); }, P.blue, 6.0f, ov);
    add("dsp.learn", "Learn Noise", Kind::Button, { x2 + 10.0f, cy + 106.0f, 102.0f, 26.0f },
        [this] { e_.track(sel_).p.clean.denoise_learn_gen.fetch_add(1u); e_.touch(); say("Шум приміщення оновлено"); build(); },
        nullptr, { 0, 0, 0, 0 }, 6.0f, ov);

    /* Card 3: VCA/Opto Dynamics & Speech Rider */
    float x3 = x2 + cw + 8.0f;
    add("dsp.comp.on", "Comp On", Kind::Toggle, { x3 + 10.0f, cy + 36.0f, 82.0f, 26.0f },
        [this] { auto &v = e_.track(sel_).p.comp_on; v.store(!v.load()); e_.touch(); build(); },
        [this] { return e_.track(sel_).p.comp_on.load(); }, P.amber, 6.0f, ov);
    add("dsp.comp.mode", e_.track(sel_).p.comp_mode.load() == 1u ? "Smooth Opto" : "Fast VCA", Kind::Button,
        { x3 + 98.0f, cy + 36.0f, 104.0f, 26.0f },
        [this] { auto &m = e_.track(sel_).p.comp_mode; m.store(m.load() == 0u ? 1u : 0u); e_.touch(); build(); },
        nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("dsp.comp.tminus", "Thr −", Kind::Button, { x3 + 10.0f, cy + 72.0f, 58.0f, 26.0f },
        [this] { auto &v = e_.track(sel_).p.comp_thresh_db; v.store(std::max(-50.0f, v.load() - 2.0f)); e_.touch(); build(); }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("dsp.comp.tplus", "Thr +", Kind::Button, { x3 + 72.0f, cy + 72.0f, 58.0f, 26.0f },
        [this] { auto &v = e_.track(sel_).p.comp_thresh_db; v.store(std::min(0.0f, v.load() + 2.0f)); e_.touch(); build(); }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("dsp.rider", "Speech Rider", Kind::Toggle, { x3 + 10.0f, cy + 106.0f, 114.0f, 26.0f },
        [this] { auto &v = e_.track(sel_).p.rider.on; v.store(!v.load()); e_.touch(); build(); },
        [this] { return e_.track(sel_).p.rider.on.load(); }, P.cyan, 6.0f, ov);
    (void)ch;
}

/* ============================================================================
 * TAB 3: АВТОМІКС І FX
 * ============================================================================ */

void DawUi::build_automix_view(const Rect &r, bool modal_mode) {
    const Palette &P = palette(dark_theme_);
    const bool ov = modal_mode;
    const float y0 = r.y + (modal_mode ? 46.0f : 8.0f);

    /* Top Row: Automixer Groups A..D + Smart Ducking 1..4 */
    const float lw = (r.w - 32.0f) * 0.5f;
    for (uint32_t g = 0; g < dsp::kAutomixGroups; ++g) {
        const char nm[2] = { static_cast<char>('A' + g), 0 };
        add("amx.grp." + std::to_string(g), std::string("AMX ") + nm, Kind::Segment,
            { r.x + 22.0f + g * 76.0f, y0 + 36.0f, 70.0f, 26.0f },
            [this, g] { amx_group_ = g; ++view_epoch_; build(); },
            [this, g] { return amx_group_ == g; }, P.blue, 6.0f, ov);
    }
    add("amx.on", "Automix On", Kind::Toggle, { r.x + 22.0f, y0 + 72.0f, 108.0f, 26.0f },
        [this] { auto &v = e_.automix_group(amx_group_).on; v.store(!v.load()); e_.touch(); build(); },
        [this] { return e_.automix_group(amx_group_).on.load(); }, P.green, 6.0f, ov);
    add("amx.assign_sel", "Призначити Канал " + std::to_string(sel_ + 1u), Kind::Button,
        { r.x + 136.0f, y0 + 72.0f, 162.0f, 26.0f },
        [this] {
            auto &g = e_.track(sel_).p.amx_group;
            const uint8_t want = static_cast<uint8_t>(amx_group_ + 1u);
            g.store(g.load() == want ? 0u : want);
            e_.touch(); build();
        },
        [this] { return e_.track(sel_).p.amx_group.load() == static_cast<uint8_t>(amx_group_ + 1u); }, P.blue, 6.0f, ov);

    /* Smart Ducking 1..4 */
    const float dx = r.x + 20.0f + lw + 8.0f;
    for (uint32_t d = 0; d < dsp::kDuckBuses; ++d) {
        const float dy = y0 + 36.0f + d * 32.0f;
        add("duck.on." + std::to_string(d), "DUCK " + std::to_string(d + 1u), Kind::Toggle,
            { dx + 10.0f, dy, 84.0f, 24.0f },
            [this, d] { auto &v = e_.duck_bus(d).on; v.store(!v.load()); e_.touch(); build(); },
            [this, d] { return e_.duck_bus(d).on.load(); }, P.amber, 6.0f, ov);
        add("duck.rng.m." + std::to_string(d), "−3dB", Kind::Button, { dx + 100.0f, dy, 48.0f, 24.0f },
            [this, d] { auto &v = e_.duck_bus(d).depth_db; v.store(std::max(-30.0f, v.load() - 3.0f)); e_.touch(); build(); },
            nullptr, { 0, 0, 0, 0 }, 5.0f, ov);
        add("duck.rng.p." + std::to_string(d), "+3dB", Kind::Button, { dx + 152.0f, dy, 48.0f, 24.0f },
            [this, d] { auto &v = e_.duck_bus(d).depth_db; v.store(std::min(0.0f, v.load() + 3.0f)); e_.touch(); build(); },
            nullptr, { 0, 0, 0, 0 }, 5.0f, ov);
    }

    /* Bottom Rack: 4 x Stereo Spatial FX Buses */
    const float fxy = y0 + 186.0f;
    const float fxw = (r.w - 48.0f) / 4.0f;
    for (uint32_t fx = 0; fx < kFx; ++fx) {
        const float fx_x = r.x + 12.0f + fx * (fxw + 8.0f);
        add("fx.on." + std::to_string(fx), "FX " + std::to_string(fx + 1u) + " · " + kFxShort[fx], Kind::Toggle,
            { fx_x + 10.0f, fxy + 10.0f, fxw - 20.0f, 26.0f },
            [this, fx] { auto &v = e_.fx_params(fx).on; v.store(!v.load()); e_.touch(); build(); },
            [this, fx] { return e_.fx_params(fx).on.load(); }, P.pink, 7.0f, ov);
        add("fx.duck." + std::to_string(fx), "Tail Ducking", Kind::Toggle,
            { fx_x + 10.0f, fxy + 46.0f, fxw - 20.0f, 24.0f },
            [this, fx] { auto &v = e_.fx_params(fx).duck_on; v.store(!v.load()); e_.touch(); build(); },
            [this, fx] { return e_.fx_params(fx).duck_on.load(); }, P.amber, 6.0f, ov);
        add("fx.dec.m." + std::to_string(fx), "RT60 −", Kind::Button, { fx_x + 10.0f, fxy + 80.0f, (fxw - 24.0f) * 0.5f, 24.0f },
            [this, fx] { auto &v = e_.fx_params(fx).decay_rt60_s; v.store(std::max(0.3f, v.load() - 0.3f)); e_.touch(); build(); },
            nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
        add("fx.dec.p." + std::to_string(fx), "RT60 +", Kind::Button, { fx_x + 14.0f + (fxw - 24.0f) * 0.5f, fxy + 80.0f, (fxw - 24.0f) * 0.5f, 24.0f },
            [this, fx] { auto &v = e_.fx_params(fx).decay_rt60_s; v.store(std::min(6.0f, v.load() + 0.3f)); e_.touch(); build(); },
            nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    }
}

/* ============================================================================
 * TAB 4: МАСТЕР ТА ЕФІР (EBU R128, 4-BAND LR4, 4x TP LIMITER, CHRONOANCHOR)
 * ============================================================================ */

void DawUi::build_mastering_view(const Rect &r, bool modal_mode) {
    const Palette &P = palette(dark_theme_);
    const bool ov = modal_mode;
    const float y0 = r.y + (modal_mode ? 46.0f : 8.0f);

    /* Feed selector + Platform presets + Reset I + Cue Mono/Dim */
    add("mast.feed.pgm", "PGM Master", Kind::Segment, { r.x + 12.0f, y0, 102.0f, 28.0f },
        [this] { mast_clean_mode_ = false; ++view_epoch_; build(); }, [this] { return !mast_clean_mode_; }, P.blue, 7.0f, ov);
    add("mast.feed.clean", "Clean Feed", Kind::Segment, { r.x + 116.0f, y0, 98.0f, 28.0f },
        [this] { mast_clean_mode_ = true; ++view_epoch_; build(); }, [this] { return mast_clean_mode_; }, P.green, 7.0f, ov);

    const char *plbl[4] = { "Stream -14", "EBU TV -23", "ATSC -24", "Podcast -16" };
    float px = r.x + 228.0f;
    for (uint32_t pi = 0; pi < 4u; ++pi) {
        add("mast.preset." + std::to_string(pi), plbl[pi], Kind::Button, { px, y0, 88.0f, 28.0f },
            [this, pi] { e_.finalizer_params(mast_clean_mode_).apply_preset(static_cast<dsp::LoudnessPreset>(pi)); e_.touch(); build(); },
            [this, pi] { return e_.finalizer_params(mast_clean_mode_).preset.load() == pi; }, P.blue, 7.0f, ov);
        px += 92.0f;
    }
    add("mast.reset_i", "Reset I", Kind::Button, { r.x + r.w - 234.0f, y0, 68.0f, 28.0f },
        [this] { e_.reset_loudness_integrated(mast_clean_mode_); build(); }, nullptr, { 0, 0, 0, 0 }, 7.0f, ov);
    add("mast.cue.mono", "Cue Mono", Kind::Toggle, { r.x + r.w - 160.0f, y0, 74.0f, 28.0f },
        [this] { e_.cue_mono.store(!e_.cue_mono.load()); e_.touch(); build(); }, [this] { return e_.cue_mono.load(); }, P.amber, 7.0f, ov);
    add("mast.cue.dim", "Dim −20", Kind::Toggle, { r.x + r.w - 82.0f, y0, 70.0f, 28.0f },
        [this] { e_.cue_dim.store(!e_.cue_dim.load()); e_.touch(); build(); }, [this] { return e_.cue_dim.load(); }, P.amber, 7.0f, ov);

    /* Right column: 4-Band LR4 Finalizer + 4x True-Peak Limiter + ChronoAnchor A/V */
    const float lw = (r.w - 32.0f) * 0.48f;
    const float fx0 = r.x + 12.0f + lw + 8.0f;
    const float fy = y0 + 38.0f;

    add("mast.mb.on", "4-Band LR4", Kind::Toggle, { fx0 + 12.0f, fy + 36.0f, 96.0f, 26.0f },
        [this] { auto &v = e_.finalizer_params(mast_clean_mode_).multiband_on; v.store(!v.load()); e_.touch(); build(); },
        [this] { return e_.finalizer_params(mast_clean_mode_).multiband_on.load(); }, P.blue, 6.0f, ov);
    add("mast.assist.on", "LUFS Assist", Kind::Toggle, { fx0 + 114.0f, fy + 36.0f, 98.0f, 26.0f },
        [this] { auto &v = e_.finalizer_params(mast_clean_mode_).lufs_assist_on; v.store(!v.load()); e_.touch(); build(); },
        [this] { return e_.finalizer_params(mast_clean_mode_).lufs_assist_on.load(); }, P.green, 6.0f, ov);
    add("mast.lim.on", "4× True-Peak Lim", Kind::Toggle, { fx0 + 218.0f, fy + 36.0f, 128.0f, 26.0f },
        [this] { auto &v = e_.finalizer_params(mast_clean_mode_).limiter_on; v.store(!v.load()); e_.touch(); build(); },
        [this] { return e_.finalizer_params(mast_clean_mode_).limiter_on.load(); }, P.red, 6.0f, ov);

    add("mast.drv.m", "Drive −", Kind::Button, { fx0 + 12.0f, fy + 74.0f, 68.0f, 26.0f },
        [this] { auto &v = e_.finalizer_params(mast_clean_mode_).limiter_drive_db; v.store(std::max(0.0f, v.load() - 1.0f)); e_.touch(); build(); }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("mast.drv.p", "Drive +", Kind::Button, { fx0 + 86.0f, fy + 74.0f, 68.0f, 26.0f },
        [this] { auto &v = e_.finalizer_params(mast_clean_mode_).limiter_drive_db; v.store(std::min(12.0f, v.load() + 1.0f)); e_.touch(); build(); }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("mast.ceil.m", "Ceil −", Kind::Button, { fx0 + 162.0f, fy + 74.0f, 62.0f, 26.0f },
        [this] { auto &v = e_.finalizer_params(mast_clean_mode_).ceiling_dbtp; v.store(std::max(-6.0f, v.load() - 0.5f)); e_.touch(); build(); }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("mast.ceil.p", "Ceil +", Kind::Button, { fx0 + 228.0f, fy + 74.0f, 62.0f, 26.0f },
        [this] { auto &v = e_.finalizer_params(mast_clean_mode_).ceiling_dbtp; v.store(std::min(-0.1f, v.load() + 0.5f)); e_.touch(); build(); }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);

    /* ChronoAnchor A/V Lip-Sync Card */
    const float avy = fy + 132.0f;
    add("mast.av.dly.minus", "A/V −5ms", Kind::Button, { fx0 + 12.0f, avy + 38.0f, 78.0f, 26.0f },
        [this] { e_.av_auto_sync.store(false); e_.av_delay_ms.store(std::max(0.0f, e_.av_delay_ms.load() - 5.0f)); e_.touch(); st_ = e_.status(); build(); }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("mast.av.dly.plus", "A/V +5ms", Kind::Button, { fx0 + 96.0f, avy + 38.0f, 78.0f, 26.0f },
        [this] { e_.av_auto_sync.store(false); e_.av_delay_ms.store(std::min(1000.0f, e_.av_delay_ms.load() + 5.0f)); e_.touch(); st_ = e_.status(); build(); }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("mast.av.zero", "0 ms", Kind::Button, { fx0 + 180.0f, avy + 38.0f, 52.0f, 26.0f },
        [this] { e_.av_auto_sync.store(false); e_.av_delay_ms.store(0.0f); e_.touch(); st_ = e_.status(); build(); }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("mast.av.auto", "Auto Lip-Sync (SHM)", Kind::Toggle, { fx0 + 238.0f, avy + 38.0f, 148.0f, 26.0f },
        [this] { e_.av_auto_sync.store(!e_.av_auto_sync.load()); e_.touch(); st_ = e_.status(); build(); },
        [this] { return e_.av_auto_sync.load(); }, P.green, 6.0f, ov);
}

/* ============================================================================
 * TAB 5: ЗАПИС І МЕРЕЖА (RF64 POLY-WAV, PRE-ROLL, MIRROR, CROSSLINK, SHM)
 * ============================================================================ */

void DawUi::build_system_view(const Rect &r, bool modal_mode) {
    const Palette &P = palette(dark_theme_);
    const bool ov = modal_mode;
    const float y0 = r.y + (modal_mode ? 46.0f : 8.0f);
    const float cw = (r.w - 32.0f) * 0.5f;
    const float x1 = r.x + 12.0f;
    const float x2 = x1 + cw + 8.0f;

    /* Left Card: RF64 Black-Box Recorder & Transport */
    add("engine.power", st_.running ? "● Engine ON" : "Engine OFF", Kind::Toggle, { x1 + 12.0f, y0 + 36.0f, 110.0f, 28.0f },
        [this] {
            std::string er;
            if (e_.running()) { if (!e_.power_off(er)) say(er); }
            else { if (!e_.start(session_, er)) say(er); }
            st_ = e_.status(); build();
        }, [this] { return st_.running; }, P.green, 7.0f, ov);
    add("transport.play", "▶ Play", Kind::Toggle, { x1 + 128.0f, y0 + 36.0f, 74.0f, 28.0f },
        [this] { if (!e_.play()) say("Запустіть Engine"); st_ = e_.status(); build(); },
        [this] { return st_.transport == TransportState::Playing; }, P.green, 7.0f, ov);
    add("transport.rec", "● REC", Kind::Danger, { x1 + 208.0f, y0 + 36.0f, 74.0f, 28.0f },
        [this] { if (!e_.record()) say("Помилка запису"); st_ = e_.status(); build(); },
        [this] { return st_.transport == TransportState::Recording; }, P.red, 7.0f, ov);
    add("transport.stop", "■ Stop", Kind::Button, { x1 + 288.0f, y0 + 36.0f, 70.0f, 28.0f },
        [this] { e_.stop_transport(); st_ = e_.status(); build(); }, nullptr, { 0, 0, 0, 0 }, 7.0f, ov);

    add("rec.poly", "RF64 Poly-WAV", Kind::Segment, { x1 + 12.0f, y0 + 76.0f, 118.0f, 26.0f },
        [this] { session_.rec_format = RecFormat::PolyWav; e_.set_rec_format(RecFormat::PolyWav); build(); },
        [this] { return session_.rec_format == RecFormat::PolyWav; }, P.blue, 6.0f, ov);
    add("rec.mono", "Mono WAV", Kind::Segment, { x1 + 134.0f, y0 + 76.0f, 90.0f, 26.0f },
        [this] { session_.rec_format = RecFormat::MonoPerTrack; e_.set_rec_format(RecFormat::MonoPerTrack); build(); },
        [this] { return session_.rec_format == RecFormat::MonoPerTrack; }, P.blue, 6.0f, ov);
    add("rec.24", "24-bit", Kind::Segment, { x1 + 234.0f, y0 + 76.0f, 60.0f, 26.0f },
        [this] { session_.rec_bits = 24u; e_.set_rec_bits(24u); build(); }, [this] { return session_.rec_bits == 24u; }, P.blue, 6.0f, ov);
    add("rec.32", "32-bit", Kind::Segment, { x1 + 296.0f, y0 + 76.0f, 60.0f, 26.0f },
        [this] { session_.rec_bits = 32u; e_.set_rec_bits(32u); build(); }, [this] { return session_.rec_bits == 32u; }, P.blue, 6.0f, ov);

    add("preroll.minus", "Pre −", Kind::Button, { x1 + 12.0f, y0 + 114.0f, 60.0f, 26.0f },
        [this] {
            for (int i = 6; i > 0; --i) if (session_.preroll_sec >= kPreroll[i] - 0.1) { session_.preroll_sec = kPreroll[i - 1]; break; }
            e_.set_preroll_sec(session_.preroll_sec); build();
        }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("preroll.plus", "Pre +", Kind::Button, { x1 + 76.0f, y0 + 114.0f, 60.0f, 26.0f },
        [this] {
            for (int i = 0; i < 6; ++i) if (session_.preroll_sec <= kPreroll[i] + 0.1) { session_.preroll_sec = kPreroll[i + 1]; break; }
            e_.set_preroll_sec(session_.preroll_sec); build();
        }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("files.recdir", "Папка запису…", Kind::Button, { x1 + 146.0f, y0 + 114.0f, 114.0f, 26.0f },
        [this] {
            if (!pick_folder_) return;
            const std::string p = pick_folder_("Папка запису RF64");
            if (!p.empty()) { session_.rec_dir = p; e_.set_record_dir(p); build(); }
        }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("files.mirror", "PolyMirror…", Kind::Button, { x1 + 266.0f, y0 + 114.0f, 94.0f, 26.0f },
        [this] {
            if (!pick_folder_) return;
            const std::string p = pick_folder_("Папка дзеркала (mirror)");
            if (!p.empty()) { session_.mirror_dir = p; e_.set_mirror_dir(p); build(); }
        }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);

    add("files.import", "Імпорт кліпів…", Kind::Button, { x1 + 12.0f, y0 + 152.0f, 112.0f, 26.0f },
        [this] {
            if (!pick_folder_) return;
            const std::string p = pick_folder_("Папка з track_001.wav");
            if (!p.empty()) { std::string er; (void)e_.load_clips(p, er); st_ = e_.status(); build(); }
        }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("files.loadrec", "Останній запис", Kind::Button, { x1 + 130.0f, y0 + 152.0f, 116.0f, 26.0f },
        [this] {
            const std::string p = e_.last_recording();
            if (!p.empty()) { std::string er; (void)e_.load_clips(p, er); st_ = e_.status(); build(); }
        }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("files.clear", "Очистити", Kind::Button, { x1 + 252.0f, y0 + 152.0f, 84.0f, 26.0f },
        [this] { e_.clear_clips(); st_ = e_.status(); build(); }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);

    /* Right Card: CrossLink_DAW_Direct, Clock & Patching */
    add("clock.pure", "Pure Clock", Kind::Segment, { x2 + 12.0f, y0 + 36.0f, 92.0f, 26.0f },
        [this] { session_.clock = ClockMode::PureEngine; restart(); }, [this] { return session_.clock == ClockMode::PureEngine; }, P.blue, 6.0f, ov);
    add("clock.hybrid", "Device Clock", Kind::Segment, { x2 + 106.0f, y0 + 36.0f, 98.0f, 26.0f },
        [this] { session_.clock = ClockMode::Hybrid; restart(); }, [this] { return session_.clock == ClockMode::Hybrid; }, P.blue, 6.0f, ov);
    add("rate.48", "48 kHz", Kind::Segment, { x2 + 214.0f, y0 + 36.0f, 64.0f, 26.0f },
        [this] { session_.sample_rate = 48000u; restart(); }, [this] { return session_.sample_rate == 48000u; }, P.blue, 6.0f, ov);
    add("rate.96", "96 kHz", Kind::Segment, { x2 + 280.0f, y0 + 36.0f, 64.0f, 26.0f },
        [this] { session_.sample_rate = 96000u; restart(); }, [this] { return session_.sample_rate == 96000u; }, P.blue, 6.0f, ov);

    add("cl.mode.TX", "TX", Kind::Segment, { x2 + 12.0f, y0 + 76.0f, 44.0f, 26.0f },
        [this] { node_mode_ = 0; ++view_epoch_; build(); }, [this] { return node_mode_ == 0; }, P.blue, 6.0f, ov);
    add("cl.mode.RX", "RX", Kind::Segment, { x2 + 58.0f, y0 + 76.0f, 44.0f, 26.0f },
        [this] { node_mode_ = 1; ++view_epoch_; build(); }, [this] { return node_mode_ == 1; }, P.blue, 6.0f, ov);
    add("cl.mode.DUP", "DUP", Kind::Segment, { x2 + 104.0f, y0 + 76.0f, 48.0f, 26.0f },
        [this] { node_mode_ = 2; ++view_epoch_; build(); }, [this] { return node_mode_ == 2; }, P.blue, 6.0f, ov);
    add("cl.peer", peer_text_.empty() ? "Peer IP:Port…" : peer_text_, Kind::Field, { x2 + 158.0f, y0 + 76.0f, 134.0f, 26.0f },
        [this] { focus_ = "cl.peer"; ++view_epoch_; build(); }, [this] { return focus_ == "cl.peer"; }, P.blue, 6.0f, ov);
    add("cl.node", e_.node_running() ? "Stop Link" : "Start Link", Kind::Primary, { x2 + 298.0f, y0 + 76.0f, 84.0f, 26.0f },
        [this] {
            if (e_.node_running()) e_.stop_node();
            else { std::string er; if (!e_.start_node(node_mode_ == 1 ? "" : peer_text_, node_mode_ == 2, er)) say(er); }
            st_ = e_.status(); build();
        }, [this] { return e_.node_running(); }, P.green, 6.0f, ov);

    add("patch.in.8", "Patch In 8", Kind::Button, { x2 + 12.0f, y0 + 114.0f, 82.0f, 26.0f },
        [this] { if (!e_.patch_cl_inputs(8u)) say("Заблоковано в ON AIR"); plan_ = e_.plan_copy(); build(); }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("patch.in.256", "Patch In 256", Kind::Button, { x2 + 100.0f, y0 + 114.0f, 94.0f, 26.0f },
        [this] { if (!e_.patch_cl_inputs(256u)) say("Заблоковано в ON AIR"); plan_ = e_.plan_copy(); build(); }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("patch.reset", "Reset Patch", Kind::Button, { x2 + 200.0f, y0 + 114.0f, 86.0f, 26.0f },
        [this] { if (!e_.reset_tracks()) say("Заблоковано в ON AIR"); plan_ = e_.plan_copy(); build(); }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("cl.studio", "CrossLink Studio ↗", Kind::Button, { x2 + 292.0f, y0 + 114.0f, 128.0f, 26.0f },
        [this] { std::string er; if (open_studio_ && open_studio_(er)) ++studio_opens_; else if (!er.empty()) say(er); },
        nullptr, { 0, 0, 0, 0 }, 6.0f, ov);

    /* ChronoOS v1.4 Stagebox Tandem (CSPL2 256-ch HMAC + Preamp Auto-Comp + STAGE TB) */
    add("tandem.ip", tandem_ip_text_.empty() ? "Stagebox IP (Auto)…" : tandem_ip_text_, Kind::Field,
        { x2 + 12.0f, y0 + 230.0f, 134.0f, 26.0f },
        [this] { focus_ = "tandem.ip"; ++view_epoch_; build(); }, [this] { return focus_ == "tandem.ip"; }, P.cyan, 6.0f, ov);
    add("tandem.enable", e_.tandem_running() ? "● Tandem ON" : "Stage Tandem", Kind::Toggle,
        { x2 + 152.0f, y0 + 230.0f, 108.0f, 26.0f },
        [this] {
            if (e_.tandem_running()) e_.stop_tandem();
            else if (!e_.start_tandem(tandem_ip_text_)) say("Помилка сокета Stagebox Tandem");
            st_ = e_.status(); build();
        }, [this] { return e_.tandem_running(); }, P.green, 6.0f, ov);
    add("tandem.autocomp", "Auto Gain Comp", Kind::Toggle,
        { x2 + 266.0f, y0 + 230.0f, 120.0f, 26.0f },
        [this] { e_.set_tandem_auto_gain(!e_.tandem_auto_gain()); st_ = e_.status(); build(); },
        [this] { return e_.tandem_auto_gain(); }, P.cyan, 6.0f, ov);

    add("tandem.lockref", "Lock Ref Gains", Kind::Button,
        { x2 + 12.0f, y0 + 262.0f, 118.0f, 26.0f },
        [this] { e_.lock_tandem_reference_gains(); say("Зафіксовано референсні гейни 256 преампів"); st_ = e_.status(); build(); },
        nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("tandem.tap", e_.stage_tap_post_clean(sel_) ? "Tap: POST-CLEAN" : "Tap: PRE-DSP", Kind::Toggle,
        { x2 + 136.0f, y0 + 262.0f, 134.0f, 26.0f },
        [this] {
            (void)e_.set_stage_tap_post_clean(sel_, !e_.stage_tap_post_clean(sel_));
            st_ = e_.status(); build();
        }, [this] { return e_.stage_tap_post_clean(sel_); }, P.amber, 6.0f, ov);
    add("tandem.tb", "STAGE TB", Kind::Toggle,
        { x2 + 276.0f, y0 + 262.0f, 110.0f, 26.0f },
        [this] { e_.set_stage_talkback(!e_.stage_talkback()); st_ = e_.status(); build(); },
        [this] { return e_.stage_talkback(); }, P.cyan, 6.0f, ov);
}

/* ============================================================================
 * POPOVERS & POPUP MODALS (WITH ⤢ НА ВЕСЬ ЕКРАН)
 * ============================================================================ */

void DawUi::build_popover() {
    const Palette &P = palette(dark_theme_);
    if (popover_ == PopoverKind::Overflow) {
        popover_rect_ = { w_ - 256.0f, kTopBarH + 4.0f, 240.0f, 232.0f };
        float y = popover_rect_.y + 26.0f;
        const struct { const char *id; const char *lbl; ModalKind mk; } items[4] = {
            { "pm.dsp",     "Обробка каналу (EQ / DSP)",     ModalKind::Dsp },
            { "pm.automix", "Автомікс і Spatial FX",         ModalKind::Automix },
            { "pm.master",  "Мастер R128 та A/V Sync",       ModalKind::Master },
            { "pm.system",  "Налаштування запису й CrossLink", ModalKind::System },
        };
        for (const auto &it : items) {
            add(it.id, it.lbl, Kind::Slot, { popover_rect_.x + 8.0f, y, 224.0f, 28.0f },
                [this, mk = it.mk] { popover_ = PopoverKind::None; modal_ = mk; ++view_epoch_; build(); },
                nullptr, { 0, 0, 0, 0 }, 6.0f, true);
            y += 30.0f;
        }
        y += 8.0f;
        add("pm.cust", "Налаштувати панелі…", Kind::Slot, { popover_rect_.x + 8.0f, y, 224.0f, 28.0f },
            [this] { popover_ = PopoverKind::Customizer; ++view_epoch_; build(); }, nullptr, { 0, 0, 0, 0 }, 6.0f, true);
        y += 30.0f;
        add("pm.scale100", "Скинути масштаб (100%)", Kind::Slot, { popover_rect_.x + 8.0f, y, 224.0f, 28.0f },
            [this] { popover_ = PopoverKind::None; set_scale(1.0f); }, nullptr, { 0, 0, 0, 0 }, 6.0f, true);
    } else if (popover_ == PopoverKind::AddStrip) {
        popover_rect_ = { 430.0f, kTopBarH + kSubBarH + 6.0f, 236.0f, 232.0f };
        float y = popover_rect_.y + 26.0f;
        const struct { const char *id; const char *lbl; StripType t; } items[7] = {
            { "add.ch",   "+ Новий аудіоканал",        StripType::Channel },
            { "add.stem", "+ Нова бас-шина (Bus/Stem)",StripType::Stem },
            { "add.dca",  "+ Нова DCA група",          StripType::Dca },
            { "add.vca",  "+ Нова VCA група",          StripType::Vca },
            { "add.aux",  "+ Новий Aux / IEM посил",   StripType::Aux },
            { "add.ret",  "+ Новий FX Send Return",    StripType::Return },
            { "add.mm",   "+ Нова шина Mix-Minus N-1", StripType::MixMinus },
        };
        for (const auto &it : items) {
            add(it.id, it.lbl, Kind::Slot, { popover_rect_.x + 8.0f, y, 220.0f, 26.0f },
                [this, t = it.t] { add_new_strip(t); }, nullptr, strip_type_color(it.t), 6.0f, true);
            y += 28.0f;
        }
    } else if (popover_ == PopoverKind::Customizer) {
        popover_rect_ = { std::max(12.0f, w_ - 310.0f), kTopBarH + kSubBarH + 6.0f, 294.0f, 392.0f };
        const float px = popover_rect_.x + 10.0f;
        const float pw = popover_rect_.w - 20.0f;
        float y = popover_rect_.y + 26.0f;
        const char *plbl[3] = { "Мінімум", "Студія", "Усі панелі" };
        for (uint8_t pr = 0; pr < 3u; ++pr) {
            add("cust.pre." + std::to_string(pr), plbl[pr], Kind::Segment,
                { px + pr * (pw / 3.0f), y, pw / 3.0f - 2.0f, 24.0f },
                [this, pr] {
                    layout_preset_ = pr;
                    panel_master_dock_ = true;
                    panel_dock_dsp_ = (pr == 2u);
                    panel_dock_r128_ = (pr == 2u);
                    panel_dock_fx_ = (pr == 2u);
                    panel_dock_rec_ = (pr == 2u);
                    strip_show_trim_ = (pr == 2u);
                    strip_show_routing_ = (pr >= 1u);
                    strip_show_sends_ = (pr >= 1u);
                    strip_show_plugins_ = (pr >= 1u);
                    strip_show_gr_ = (pr >= 1u);
                    strip_show_arm_ = true;
                    ++view_epoch_; build();
                }, [this, pr] { return layout_preset_ == pr; }, P.blue, 6.0f, true);
        }
        y += 34.0f;
        auto add_chk = [&](const char *id, const char *lbl, bool &flag) {
            add(id, (flag ? "☑ " : "☐ ") + std::string(lbl), Kind::Slot, { px, y, pw, 22.0f },
                [this, &flag] { flag = !flag; ++view_epoch_; build(); }, [&flag] { return flag; }, P.blue, 5.0f, true);
            y += 24.0f;
        };
        add_chk("cust.p.master", "Майстер-секція (PGM / Clean / Cue)", panel_master_dock_);
        add_chk("cust.p.dsp",    "Док: Швидкий DSP каналу",            panel_dock_dsp_);
        add_chk("cust.p.r128",   "Док: Міні-панель гучності R128",     panel_dock_r128_);
        add_chk("cust.p.fx",     "Док: Автомікс та Spatial FX",        panel_dock_fx_);
        add_chk("cust.p.rec",    "Док: Рядок запису RF64 та мережі",   panel_dock_rec_);
        y += 6.0f;
        add_chk("cust.s.trim",   "Смуга: Регулятор Trim",              strip_show_trim_);
        add_chk("cust.s.route",  "Смуга: Шини PGM / CLN / Групи",      strip_show_routing_);
        add_chk("cust.s.sends",  "Смуга: Сенди та Returns",            strip_show_sends_);
        add_chk("cust.s.plug",   "Смуга: Слоти плагінів",              strip_show_plugins_);
        add_chk("cust.s.arm",    "Смуга: Кнопка запису (REC)",         strip_show_arm_);
        y += 6.0f;
        const char *wlbl[3] = { "Вузькі", "Стандарт", "Широкі" };
        for (int wi = 0; wi < 3; ++wi) {
            const StripWidth sw = static_cast<StripWidth>(wi);
            add("cust.w." + std::to_string(wi), wlbl[wi], Kind::Segment,
                { px + wi * (pw / 3.0f), y, pw / 3.0f - 2.0f, 24.0f },
                [this, sw] { strip_width_ = sw; ++view_epoch_; build(); },
                [this, sw] { return strip_width_ == sw; }, P.blue, 6.0f, true);
        }
    }
}

void DawUi::build_mobile_iem_view(const Rect &body) {
    const Palette &P = palette(dark_theme_);
    auto &srv = e_.iem_server();

    /* Refresh scannable MIT QR code for selected musician bus */
    const auto &sel_pr = srv.peer(iem_selected_bus_);
    char hex[33]{};
    for (int i = 0; i < 16; ++i) std::snprintf(hex + i * 2, 3, "%02x", sel_pr.key[i]);
    iem_qr_uri_ = "chronoiem://127.0.0.1:50220?ctrl=50221&bus=" +
                  std::to_string(iem_selected_bus_ + 1u) + "&key=" + hex +
                  (iem_turbo_mode_ ? "&profile=turbo5" : "&profile=stage8");
    iem_qr_matrix_ = chrono::iem::QrEncoder::encode_utf8(iem_qr_uri_);

    const float pad = 8.0f;
    const float bar_h = 32.0f;
    float bx = body.x + pad;
    const float by = body.y + pad;

    add("iem.profile", iem_turbo_mode_ ? "Turbo 0.5 ms (<5 ms)" : "Stage 1.0 ms", Kind::Toggle,
        { bx, by, 148.0f, bar_h },
        [this] { iem_turbo_mode_ = !iem_turbo_mode_; e_.iem_server().set_twin_tail_enabled(iem_turbo_mode_); ++view_epoch_; build(); },
        [this] { return iem_turbo_mode_; }, P.blue, 7.0f);
    bx += 156.0f;

    add("iem.talk.all", "TALKBACK TO IEM (-12 dB)", Kind::Danger,
        { bx, by, 186.0f, bar_h },
        [this] {
            iem_talk_all_ = !iem_talk_all_;
            e_.iem_server().set_talkback(iem_talk_all_ ? 0xFFFFu : iem_talk_mask_, iem_talk_all_ || (iem_talk_mask_ != 0u));
            ++view_epoch_; build();
        },
        [this] { return iem_talk_all_; }, P.red, 7.0f);
    bx += 194.0f;

    add("iem.chirp", "Chirp Latency Probe", Kind::Button,
        { bx, by, 148.0f, bar_h },
        [this] { ++iem_chirp_clicks_; say("Chirp Latency Probe armed (1..12 kHz)"); },
        nullptr, { 0, 0, 0, 0 }, 7.0f);

    /* Right QR Pairing & Personal DSP Inspector */
    const float insp_w = 264.0f;
    const float insp_x = body.x + body.w - insp_w - pad;
    const float grid_y = by + bar_h + 10.0f;
    const float grid_h = body.h - (bar_h + pad * 2.0f + 10.0f);

    iem_qr_rect_ = { insp_x + 22.0f, grid_y + 10.0f, 220.0f, 220.0f };
    add("iem.insp.moreme", "+3 dB More Me (Bus " + std::to_string(iem_selected_bus_ + 1u) + ")", Kind::Button,
        { insp_x + 10.0f, grid_y + 242.0f, insp_w - 20.0f, 30.0f },
        [this] {
            Cmon2MoreMePayload mm{};
            mm.my_channel_id = iem_selected_bus_;
            mm.more_me_db = 3.0f;
            mm.band_backing_db = -6.0f;
            e_.iem_server().set_more_me(iem_selected_bus_, mm);
            say("Applied +3 dB More Me to IEM Bus " + std::to_string(iem_selected_bus_ + 1u));
        }, nullptr, P.blue, 7.0f);

    add("iem.insp.guard", "Hearing Guard -1 dBFS", Kind::Toggle,
        { insp_x + 10.0f, grid_y + 280.0f, insp_w - 20.0f, 30.0f },
        [this] {
            auto cfg = e_.iem_server().bus_dsp(iem_selected_bus_).cfg;
            cfg.limiter_ceiling_db = (cfg.limiter_ceiling_db < -3.0f) ? -1.0f : -6.0f;
            e_.iem_server().set_personal_dsp(iem_selected_bus_, cfg);
            ++view_epoch_; build();
        },
        [this] { return e_.iem_server().bus_dsp(iem_selected_bus_).cfg.limiter_ceiling_db >= -3.0f; },
        P.green, 7.0f);

    /* Left 4x4 Grid of 16 Musician Wi-Fi IEM Cards */
    const float grid_w = insp_x - (body.x + pad) - pad;
    const float cw = std::floor((grid_w - 24.0f) / 4.0f);
    const float ch = std::floor((grid_h - 24.0f) / 4.0f);
    for (uint32_t b = 0u; b < CMON2_MAX_BUSES; ++b) {
        const uint32_t col = b & 3u, row = b >> 2;
        const float cx = body.x + pad + static_cast<float>(col) * (cw + 8.0f);
        const float cy = grid_y + static_cast<float>(row) * (ch + 8.0f);
        const auto &pr = srv.peer(static_cast<uint8_t>(b));
        const std::string lbl = "IEM " + std::to_string(b + 1u) +
                                (pr.bluetooth_warn ? " [BT WARN]" : " [MMAP-EX 4.0ms]");
        add("iem.bus." + std::to_string(b) + ".sel", lbl, Kind::Button,
            { cx, cy, cw, std::max(28.0f, ch - 32.0f) },
            [this, b] { iem_selected_bus_ = static_cast<uint8_t>(b); ++view_epoch_; build(); },
            [this, b] { return iem_selected_bus_ == b; },
            pr.bluetooth_warn ? P.red : P.blue, 7.0f);
        add("iem.bus." + std::to_string(b) + ".talk", "TALK", Kind::Toggle,
            { cx, cy + std::max(30.0f, ch - 28.0f), cw, 26.0f },
            [this, b] {
                iem_talk_mask_ ^= static_cast<uint16_t>(1u << b);
                e_.iem_server().set_talkback(iem_talk_all_ ? 0xFFFFu : iem_talk_mask_,
                                             iem_talk_all_ || (iem_talk_mask_ != 0u));
                ++view_epoch_; build();
            },
            [this, b] { return iem_talk_all_ || ((iem_talk_mask_ & (1u << b)) != 0u); },
            P.red, 6.0f);
    }
}

void DawUi::draw_mobile_iem_view(Canvas &c, const Rect &r) {
    (void)r;
    if (iem_qr_matrix_.size <= 0 || iem_qr_rect_.w <= 0.0f) return;
    c.fill_rounded(iem_qr_rect_, 8.0f, { 1.0f, 1.0f, 1.0f, 1.0f });
    const float quiet = 8.0f;
    const float mod_px = (iem_qr_rect_.w - quiet * 2.0f) / static_cast<float>(iem_qr_matrix_.size);
    for (int y = 0; y < iem_qr_matrix_.size; ++y) {
        for (int x = 0; x < iem_qr_matrix_.size; ++x) {
            if (iem_qr_matrix_.at(x, y)) {
                c.fill({ iem_qr_rect_.x + quiet + x * mod_px, iem_qr_rect_.y + quiet + y * mod_px, mod_px, mod_px },
                       { 0.0f, 0.0f, 0.0f, 1.0f });
            }
        }
    }
}

void DawUi::build_modal() {
    const float mw = (w_ <= 640.0f) ? (w_ - 16.0f) : std::min(960.0f, w_ - 80.0f);
    const float mh = std::min(560.0f, h_ - 90.0f);
    modal_rect_ = { (w_ - mw) * 0.5f, (h_ - mh) * 0.5f, mw, mh };

    /* Mandatory header buttons: ⤢ На весь екран + ✕ */
    add("modal.fullscreen", "⤢ На весь екран", Kind::Primary,
        { modal_rect_.x + modal_rect_.w - 178.0f, modal_rect_.y + 10.0f, 134.0f, 26.0f },
        [this] {
            View target = View::Dsp;
            if (modal_ == ModalKind::Automix) target = View::Automix;
            else if (modal_ == ModalKind::Master) target = View::Mastering;
            else if (modal_ == ModalKind::System) target = View::System;
            set_view(target);
        }, nullptr, { 0, 0, 0, 0 }, 7.0f, true);
    add("modal.close", "✕", Kind::Button,
        { modal_rect_.x + modal_rect_.w - 38.0f, modal_rect_.y + 10.0f, 28.0f, 26.0f },
        [this] { modal_ = ModalKind::None; ++view_epoch_; build(); }, nullptr, { 0, 0, 0, 0 }, 7.0f, true);

    if (modal_ == ModalKind::Dsp || modal_ == ModalKind::Clean || modal_ == ModalKind::Comp)
        build_dsp_view(modal_rect_, true);
    else if (modal_ == ModalKind::Automix)
        build_automix_view(modal_rect_, true);
    else if (modal_ == ModalKind::Master)
        build_mastering_view(modal_rect_, true);
    else if (modal_ == ModalKind::System)
        build_system_view(modal_rect_, true);
}

/* ============================================================================
 * DRAW: VECTOR-SCALED LANVID STUDIO RENDERING
 * ============================================================================ */

void DawUi::draw(Canvas &c) {
    const Palette &P = palette(dark_theme_);
    c.set_scale(ui_scale_);
    c.fill({ 0, 0, w_, h_ }, P.bg_canvas);

    draw_topbar(c);

    const Rect body{ 12.0f, kTopBarH + 8.0f, w_ - 24.0f, h_ - kTopBarH - 18.0f };
    switch (view_) {
    case View::Mixer:     draw_mixer_view(c); break;
    case View::Dsp:       draw_dsp_view(c, body, false); break;
    case View::Automix:   draw_automix_view(c, body, false); break;
    case View::Mastering: draw_mastering_view(c, body, false); break;
    case View::System:    draw_system_view(c, body, false); break;
    case View::Arrange:   break;
    case View::MobileIem: draw_mobile_iem_view(c, body); break;
    case View::Matrix:
        if (matrix_view_) {
            matrix_view_->set_dark_theme(dark_theme_);
            matrix_view_->set_ui_scale(ui_scale_);
            matrix_view_->draw(c);
        }
        break;
    }

    /* Draw non-overlay controls */
    for (const auto &k : controls_) {
        if (!k.overlay) draw_control(c, k);
    }

    /* Draw active popover, popup modal, or floating ChronoFX Studio windows on top */
    if (popover_ != PopoverKind::None) draw_popover(c);
    if (modal_ != ModalKind::None) draw_modal(c);
    for (auto &w : cfx_windows_) {
        if (w) w->draw(c);
    }

    /* Toast notification */
    if (!toast_.empty()) {
        const Rect tr{ w_ * 0.5f - 210.0f, h_ - 44.0f, 420.0f, 32.0f };
        c.fill_rounded(tr, 10.0f, P.bg_card);
        c.stroke_rounded(tr, 10.0f, P.amber, 1.2f);
        c.text(tr, toast_, Font::Bold, P.text_primary, Align::Center);
    }
}

void DawUi::draw_topbar(Canvas &c) {
    const Palette &P = palette(dark_theme_);
    c.fill({ 0, 0, w_, kTopBarH }, P.bg_topbar);
    c.line(0, kTopBarH, w_, kTopBarH, P.border_subtle, 1.0f);

    /* Left: Circular monochrome LanVid emblem + BroadcastDAW + v4.3 badge */
    const Rect emb{ 16.0f, 15.0f, 24.0f, 24.0f };
    c.fill_rounded(emb, 12.0f, P.logo_bg);
    const float bars[5] = { 5.0f, 11.0f, 7.0f, 12.0f, 4.0f };
    for (int i = 0; i < 5; ++i) {
        const float bx = emb.x + 5.0f + i * 3.5f;
        const float bh = bars[i];
        c.line(bx, emb.y + 12.0f - bh * 0.5f, bx, emb.y + 12.0f + bh * 0.5f, P.logo_fg, 1.8f);
    }
    c.text({ 48.0f, 14.0f, 108.0f, 26.0f }, "BroadcastDAW", Font::Bold, P.text_primary);
    const Rect vtag{ 150.0f, 18.0f, 34.0f, 18.0f };
    c.fill_rounded(vtag, 6.0f, P.bg_pill_track);
    c.text(vtag, "v6.0", Font::Small, P.text_secondary, Align::Center);

    /* Center segmented capsule track behind nav.* controls */
    float min_x = 1e9f, max_x = 0.0f;
    for (const auto &k : controls_) {
        if (k.id.rfind("nav.", 0) == 0) {
            min_x = std::min(min_x, k.rect.x);
            max_x = std::max(max_x, k.rect.x + k.rect.w);
        }
    }
    if (max_x > min_x) {
        const Rect track{ min_x - 3.0f, 10.0f, (max_x - min_x) + 6.0f, 34.0f };
        c.fill_rounded(track, 10.0f, P.bg_pill_track);
        c.stroke_rounded(track, 10.0f, P.border, 1.0f);
    }
}

void DawUi::draw_mixer_view(Canvas &c) {
    const Palette &P = palette(dark_theme_);
    /* Subbar background */
    c.fill({ 0, kTopBarH + 1.0f, w_, kSubBarH + 6.0f }, P.bg_canvas);
    c.line(0, kTopBarH + kSubBarH + 7.0f, w_, kTopBarH + kSubBarH + 7.0f, P.border_subtle, 1.0f);

    /* Multi-pane grid containers */
    const float sw = strip_px_width();
    for (size_t p = 0; p < pane_rects_.size(); ++p) {
        const Rect &pr = pane_rects_[p];
        const bool is_drop = (drag_kind_ == DragKind::Strip && drag_hover_pane_ == static_cast<int8_t>(p));
        c.fill_rounded(pr, 12.0f, P.bg_inset);
        c.stroke_rounded(pr, 12.0f, is_drop ? P.blue : P.border, is_drop ? 2.0f : 1.0f);

        /* Pane header */
        const auto idxs = pane_strip_indices(static_cast<uint8_t>(p));
        c.text({ pr.x + 10.0f, pr.y + 3.0f, pr.w - 20.0f, 16.0f },
               "Вікно " + std::to_string(p + 1u) + " · " + std::to_string(idxs.size()) + " смуг",
               Font::Small, P.text_muted);

        const Rect clip_r{ pr.x + 4.0f, pr.y + 22.0f, pr.w - 8.0f, pr.h - 26.0f };
        c.push_clip(clip_r);
        for (size_t k = 0; k < idxs.size(); ++k) {
            const float sx = pr.x + 6.0f + static_cast<float>(k) * (sw + 6.0f) - pane_scroll_[p];
            if (sx + sw < clip_r.x - 4.0f || sx > clip_r.x + clip_r.w + 4.0f) continue;
            draw_strip(c, strips_[idxs[k]], { sx, clip_r.y + 2.0f, sw, clip_r.h - 4.0f });
        }
        c.pop_clip();
    }

    /* Draggable grid splitters */
    if (!ui_locked_) {
        for (const auto &sp : splitters_) {
            const bool hov = sp.rect.contains(hover_x_, hover_y_);
            const Color col = hov ? P.blue : P.border;
            if (sp.vertical) {
                const float mx = sp.rect.x + sp.rect.w * 0.5f;
                c.line(mx, sp.rect.y + 14.0f, mx, sp.rect.y + sp.rect.h - 14.0f, col, hov ? 3.0f : 1.5f);
            } else {
                const float my = sp.rect.y + sp.rect.h * 0.5f;
                c.line(sp.rect.x + 14.0f, my, sp.rect.x + sp.rect.w - 14.0f, my, col, hov ? 3.0f : 1.5f);
            }
        }
    }

    if (panel_master_dock_) {
        const bool stack_master = (w_ <= 960.0f);
        const Rect mr = stack_master
            ? Rect{ 12.0f, mixer_stage_rect_.y + mixer_stage_rect_.h + 8.0f, w_ - 24.0f, 174.0f }
            : Rect{ mixer_stage_rect_.x + mixer_stage_rect_.w + 10.0f, mixer_stage_rect_.y, 236.0f, mixer_stage_rect_.h };
        draw_master_dock(c, mr);
    }

    const bool any_bottom_dock = panel_dock_dsp_ || panel_dock_r128_ || panel_dock_fx_ || panel_dock_rec_;
    if (any_bottom_dock) {
        draw_bottom_docks(c, { 12.0f, h_ - 122.0f, w_ - 24.0f, 112.0f });
    }
}

void DawUi::draw_strip(Canvas &c, const StripItem &it, const Rect &sr) {
    const Palette &P = palette(dark_theme_);
    const bool is_sel = (it.type == StripType::Channel && sel_ == it.index);
    const bool is_flash = (flash_ticks_ > 0 && flash_type_ == it.type && flash_index_ == it.index);
    const Color tcol = strip_type_color(it.type);

    c.fill_rounded(sr, 10.0f, P.bg_card);
    c.stroke_rounded(sr, 10.0f, is_flash ? tcol : (is_sel ? P.blue : P.border), (is_flash || is_sel) ? 1.8f : 1.0f);

    /* 2.5px top type accent bar */
    c.fill_rounded({ sr.x + 6.0f, sr.y + 1.0f, sr.w - 12.0f, 2.5f }, 1.2f, tcol);

    /* Top drag header (+ Stagebox Tandem Preamp / +48V / CLN badge when online) */
    std::string idx_s = (ui_locked_ ? "" : "⠿ ") + f1("%02.0f", static_cast<double>(it.index + 1u));
    if (it.type == StripType::Channel && st_.tandem.online && it.index < kMaxTracks) {
        idx_s += f1(" %+.1f", static_cast<double>(st_.tandem.analog_gain_db_x10[it.index]) * 0.1);
        if (st_.tandem.has_48v(it.index)) idx_s += " 48V";
        if (st_.tandem.is_tap_post_clean(it.index)) idx_s += " CLN";
    }
    c.text({ sr.x + 6.0f, sr.y + 4.0f, sr.w - 26.0f, 14.0f }, idx_s, Font::Mono,
           (it.type == StripType::Channel && st_.tandem.is_clipped(it.index)) ? P.red : P.text_muted);
    c.text({ sr.x + 6.0f, sr.y + 18.0f, sr.w - 12.0f, 16.0f }, strip_title(it), Font::Bold, P.text_primary);
    c.line(sr.x + 6.0f, sr.y + 35.0f, sr.x + sr.w - 6.0f, sr.y + 35.0f, P.border_subtle, 1.0f);

    /* Category dividers & labels aligned with build_strip_controls */
    float y = sr.y + 38.0f;
    if (strip_show_arm_) y += 24.0f;
    if (strip_show_trim_ && it.type == StripType::Channel) y += 22.0f;
    if (strip_show_routing_) {
        c.text({ sr.x + 6.0f, y, sr.w - 12.0f, 11.0f }, "ШИНИ ТА ГРУПИ", Font::Small, P.text_muted);
        y += 12.0f + 22.0f + (it.type == StripType::Channel ? 61.0f : 0.0f);
    }
    if (strip_show_sends_ && it.type == StripType::Channel) {
        c.line(sr.x + 6.0f, y - 1.0f, sr.x + sr.w - 6.0f, y - 1.0f, P.border_subtle, 1.0f);
        c.text({ sr.x + 6.0f, y, sr.w - 12.0f, 11.0f }, "СЕНДИ / РЕТЕРНИ", Font::Small, P.text_muted);
        y += 12.0f + 41.0f;
    }
    if (strip_show_plugins_) {
        c.line(sr.x + 6.0f, y - 1.0f, sr.x + sr.w - 6.0f, y - 1.0f, P.border_subtle, 1.0f);
        c.text({ sr.x + 6.0f, y, sr.w - 12.0f, 11.0f }, "ПЛАГІНИ", Font::Small, P.text_muted);
        y += 12.0f + (it.type == StripType::Channel ? 60.0f : 40.0f);
        if (strip_show_gr_) {
            const float gr = (it.type == StripType::Channel) ? std::clamp(-e_.track(it.index).gr_db.load() / 18.0f, 0.0f, 1.0f) : 0.0f;
            const Rect grr{ sr.x + 6.0f, y, sr.w - 12.0f, 4.0f };
            c.fill_rounded(grr, 2.0f, P.bg_inset);
            if (gr > 0.01f) c.fill_rounded({ grr.x, grr.y, grr.w * gr, grr.h }, 2.0f, P.amber);
            y += 8.0f;
        }
    }

    /* Fader bay: dB scale | custom fader track + cap + VCA ghost | 60 FPS peak-hold meter */
    const float bot_y = sr.y + sr.h - 62.0f;
    const float fh = std::max(54.0f, bot_y - y - 6.0f);
    const Rect fbay{ sr.x + 6.0f, y + 2.0f, sr.w - 12.0f, fh };

    /* Scale ticks */
    c.text({ fbay.x, fbay.y, 24.0f, 11.0f }, "+12", Font::Small, P.text_muted);
    const float y0db = fbay.y + fh * (1.0f - db_to_fader_norm(0.0f));
    c.text({ fbay.x, y0db - 5.0f, 24.0f, 11.0f }, "0", Font::Small, P.text_secondary);
    c.text({ fbay.x, fbay.y + fh - 11.0f, 24.0f, 11.0f }, "-∞", Font::Small, P.text_muted);

    /* Fader value & meter level */
    float fdb = 0.0f, mlin = 0.0f, pklin = 0.0f;
    float vca_off = 0.0f;
    if (it.type == StripType::Channel) {
        fdb = e_.track(it.index).p.fader_db.load();
        vca_off = channel_vca_offset(it.index);
        mlin = meters_[it.index];
        pklin = peaks_[it.index];
    } else if (it.type == StripType::Dca) {
        fdb = e_.dca(it.index).level_db.load();
    } else if (it.type == StripType::Vca) {
        fdb = vca_db_[it.index];
    } else {
        const uint32_t b = (it.type == StripType::Stem) ? (kBusStem0 + it.index)
                         : (it.type == StripType::Aux) ? (kBusAux0 + it.index)
                         : (it.type == StripType::Return) ? (kBusFx0 + it.index) : (kBusMm0 + it.index);
        fdb = e_.bus(b).level_db.load();
        mlin = std::max(bus_m_[b][0], bus_m_[b][1]);
        pklin = std::max(bus_pk_[b][0], bus_pk_[b][1]);
    }

    const float tx = fbay.x + fbay.w * 0.5f - 2.0f;
    c.fill_rounded({ tx, fbay.y + 6.0f, 4.0f, fh - 12.0f }, 2.0f, P.bg_inset);
    c.line(tx - 6.0f, y0db, tx + 10.0f, y0db, P.border, 1.0f);

    /* VCA cyan ghost marker at channel's base fader position (§4.4) */
    if (it.type == StripType::Channel && std::fabs(vca_off) > 0.05f) {
        const float gy = fbay.y + 8.0f + (fh - 16.0f) * (1.0f - db_to_fader_norm(ch_base_fader_[it.index]));
        c.fill_rounded({ tx - 9.0f, gy - 2.0f, 22.0f, 4.0f }, 2.0f, P.cyan);
    }

    /* Fader cap */
    const float ky = fbay.y + 8.0f + (fh - 16.0f) * (1.0f - db_to_fader_norm(fdb));
    const Rect cap{ tx - 11.0f, ky - 7.0f, 26.0f, 14.0f };
    c.fill_rounded(cap, 4.0f, it.type == StripType::Vca ? P.cyan : P.btn_primary_bg);
    c.stroke_rounded(cap, 4.0f, P.border, 1.0f);
    c.line(cap.x + 4.0f, ky, cap.x + cap.w - 4.0f, ky, P.btn_primary_text, 1.5f);

    /* 60 FPS Meter with peak-hold */
    draw_meter_bar(c, { fbay.x + fbay.w - 11.0f, fbay.y + 4.0f, 9.0f, fh - 8.0f }, mlin, pklin, true);

    /* Bottom readout: Fader dB (cyan if VCA-offset) | Peak dBFS */
    const float ry = sr.y + sr.h - 60.0f;
    const Color db_col = (it.type == StripType::Channel && std::fabs(vca_off) > 0.05f) ? P.cyan : P.text_primary;
    c.text({ sr.x + 6.0f, ry, (sr.w - 12.0f) * 0.55f, 14.0f }, f1("%.1f", fdb), Font::Mono, db_col);
    c.text({ sr.x + 6.0f + (sr.w - 12.0f) * 0.55f, ry, (sr.w - 12.0f) * 0.45f, 14.0f },
           dbfs_str(pklin), Font::Mono, pklin >= 0.999f ? P.red : P.text_secondary, Align::Right);
}

void DawUi::draw_meter_bar(Canvas &c, const Rect &r, float lin, float peak_lin, bool vertical) {
    const Palette &P = palette(dark_theme_);
    c.fill_rounded(r, 3.0f, P.bg_inset);
    const float n = lin_to_meter_norm(lin);
    if (vertical && n > 0.005f) {
        const float mh = r.h * n;
        const float y = r.y + r.h - mh;
        const Color mc = (n > 0.94f) ? P.red : (n > 0.78f ? P.amber : P.green);
        c.fill_rounded({ r.x + 1.0f, y, r.w - 2.0f, mh }, 2.0f, mc);
    }
    const float pn = lin_to_meter_norm(peak_lin);
    if (vertical && pn > 0.02f) {
        const float py = r.y + r.h * (1.0f - pn);
        c.fill({ r.x + 1.0f, py, r.w - 2.0f, 2.0f }, pn > 0.94f ? P.red : P.text_primary);
    }
}

void DawUi::draw_master_dock(Canvas &c, const Rect &r) {
    const Palette &P = palette(dark_theme_);
    c.fill_rounded(r, 12.0f, P.bg_card);
    c.stroke_rounded(r, 12.0f, P.border, 1.0f);
    c.text({ r.x + 10.0f, r.y + 9.0f, r.w - 108.0f, 20.0f }, "Майстер та Ефір", Font::Bold, P.text_primary);
    c.line(r.x + 8.0f, r.y + 34.0f, r.x + r.w - 8.0f, r.y + 34.0f, P.border_subtle, 1.0f);

    const float col_w = (r.w - 24.0f) / 3.0f;
    const char *names[3] = { "PGM", "CLEAN", "CUE" };
    const Color cols[3] = { P.blue, P.green, P.amber };
    const uint32_t mbuses[3] = { kBusPgm, kBusClean, kBusCue };
    const float f_top = r.y + 56.0f;
    const float f_bot = r.y + r.h - 74.0f;

    for (int i = 0; i < 3; ++i) {
        const float cx = r.x + 8.0f + i * (col_w + 4.0f);
        const Rect badge{ cx, r.y + 38.0f, col_w, 16.0f };
        c.fill_rounded(badge, 5.0f, i == 0 ? P.blue_bg : (i == 1 ? P.green_bg : P.amber_bg));
        c.text(badge, names[i], Font::Small, cols[i], Align::Center);

        const float fdb = (i == 0) ? e_.master_db.load() : e_.bus(mbuses[i]).level_db.load();
        if (f_bot - f_top > 36.0f) {
            const float fh = f_bot - f_top;
            const float tx = cx + (col_w - 22.0f) * 0.5f;
            c.fill_rounded({ tx, f_top + 4.0f, 4.0f, fh - 8.0f }, 2.0f, P.bg_inset);
            const float ky = f_top + 8.0f + (fh - 16.0f) * (1.0f - db_to_fader_norm(fdb));
            c.fill_rounded({ tx - 10.0f, ky - 6.0f, 24.0f, 12.0f }, 4.0f, P.btn_primary_bg);
            const float ml = (i == 0) ? master_m_[0] : bus_m_[mbuses[i]][0];
            const float mr = (i == 0) ? master_m_[1] : bus_m_[mbuses[i]][1];
            draw_meter_bar(c, { cx + col_w - 15.0f, f_top + 4.0f, 6.0f, fh - 8.0f }, ml, ml, true);
            draw_meter_bar(c, { cx + col_w - 7.0f, f_top + 4.0f, 6.0f, fh - 8.0f }, mr, mr, true);
        }
        c.text({ cx, r.y + r.h - 70.0f, col_w, 14.0f }, f1("%.1f dB", fdb), Font::Mono, P.text_secondary, Align::Center);
    }
}

void DawUi::draw_bottom_docks(Canvas &c, const Rect &r) {
    const Palette &P = palette(dark_theme_);
    int n = (panel_dock_dsp_ ? 1 : 0) + (panel_dock_r128_ ? 1 : 0) + (panel_dock_fx_ ? 1 : 0) + (panel_dock_rec_ ? 1 : 0);
    if (n <= 0) return;
    const float cw = (r.w - static_cast<float>(n - 1) * 8.0f) / static_cast<float>(n);
    float x = r.x;
    auto card = [&](const char *title) {
        c.fill_rounded({ x, r.y, cw, r.h }, 12.0f, P.bg_card);
        c.stroke_rounded({ x, r.y, cw, r.h }, 12.0f, P.border, 1.0f);
        c.text({ x + 10.0f, r.y + 10.0f, cw - 120.0f, 18.0f }, title, Font::Bold, P.text_primary);
    };
    if (panel_dock_dsp_) {
        card("Швидкий DSP");
        c.text({ x + 10.0f, r.y + 76.0f, cw - 20.0f, 20.0f },
               "Канал " + std::to_string(sel_ + 1u) + f1(" · Trim %+.1f dB", e_.track(sel_).p.trim_db.load()),
               Font::Mono, P.text_secondary);
        x += cw + 8.0f;
    }
    if (panel_dock_r128_) {
        card("Міні-R128 (PGM)");
        c.text({ x + 10.0f, r.y + 38.0f, cw - 20.0f, 24.0f },
               f1("S %+.1f  I %+.1f LUFS", st_.pgm_loudness.short_term_lufs) + f1("  TP %+.1f", st_.pgm_loudness.true_peak_dbtp),
               Font::Mono, P.text_primary);
        x += cw + 8.0f;
    }
    if (panel_dock_fx_) {
        card("Автомікс і Spatial FX");
        c.text({ x + 10.0f, r.y + 76.0f, cw - 20.0f, 20.0f },
               "AMX A-D · 4× Stereo FDN + Tail Ducking", Font::Small, P.text_secondary);
        x += cw + 8.0f;
    }
    if (panel_dock_rec_) {
        card("Запис RF64 та Мережа");
        c.text({ x + 10.0f, r.y + 40.0f, cw - 20.0f, 20.0f },
               "Link: " + pill_text() + " · SHM: " + (st_.av_shm_open ? "OK" : "OFF"), Font::Mono, P.green);
        c.text({ x + 10.0f, r.y + 66.0f, cw - 20.0f, 20.0f },
               f1("Pre-Roll %.0fs · Overruns ", session_.preroll_sec) + std::to_string(st_.rec_overruns), Font::Mono, P.text_secondary);
    }
}

void DawUi::draw_dsp_view(Canvas &c, const Rect &r, bool modal_mode) {
    const Palette &P = palette(dark_theme_);
    if (!modal_mode) {
        c.fill_rounded(r, 12.0f, P.bg_card);
        c.stroke_rounded(r, 12.0f, P.border, 1.0f);
    }
    /* EQ Plot Box */
    c.fill_rounded(eq_graph_rect_, 10.0f, P.bg_inset);
    c.stroke_rounded(eq_graph_rect_, 10.0f, P.border, 1.0f);

    /* Frequency & dB grid */
    for (int g = -2; g <= 2; ++g) {
        const float gy = eq_graph_rect_.y + eq_graph_rect_.h * (0.5f - static_cast<float>(g) * 0.2f);
        c.line(eq_graph_rect_.x + 8.0f, gy, eq_graph_rect_.x + eq_graph_rect_.w - 8.0f, gy, P.chart_grid, 1.0f);
    }
    const auto &eqp = e_.track(sel_).p.eq8;
    const float mid_y = eq_graph_rect_.y + eq_graph_rect_.h * 0.5f;
    float px = eq_graph_rect_.x + 12.0f, py = mid_y;
    for (int i = 0; i <= 64; ++i) {
        const float u = static_cast<float>(i) / 64.0f;
        const float f_hz = 20.0f * std::pow(1000.0f, u);
        float sum_db = 0.0f;
        for (uint32_t b = 0; b < dsp::kEqBands; ++b) {
            const float bf = std::max(20.0f, eqp.bands[b].freq_hz.load());
            const float bg = eqp.bands[b].gain_db.load();
            const float d = std::log2(f_hz / bf);
            sum_db += bg * std::exp(-d * d * 2.2f);
        }
        const float x = eq_graph_rect_.x + 12.0f + u * (eq_graph_rect_.w - 24.0f);
        const float y = std::clamp(mid_y - sum_db * (eq_graph_rect_.h * 0.022f), eq_graph_rect_.y + 8.0f, eq_graph_rect_.y + eq_graph_rect_.h - 8.0f);
        if (i > 0) c.line(px, py, x, y, P.blue, 2.2f);
        px = x; py = y;
    }
    /* Band nodes */
    for (uint32_t b = 0; b < dsp::kEqBands; ++b) {
        const float bf = std::clamp(eqp.bands[b].freq_hz.load(), 20.0f, 20000.0f);
        const float u = std::log10(bf / 20.0f) / 3.0f;
        const float x = eq_graph_rect_.x + 12.0f + u * (eq_graph_rect_.w - 24.0f);
        const float y = std::clamp(mid_y - eqp.bands[b].gain_db.load() * (eq_graph_rect_.h * 0.022f),
                                   eq_graph_rect_.y + 10.0f, eq_graph_rect_.y + eq_graph_rect_.h - 10.0f);
        c.fill_rounded({ x - 5.0f, y - 5.0f, 10.0f, 10.0f }, 5.0f, b == eq_band_ ? P.amber : P.blue);
    }

    /* 3 Bottom Cards */
    const float cy = eq_graph_rect_.y + eq_graph_rect_.h + 46.0f;
    const float ch = std::max(140.0f, r.y + r.h - cy - 12.0f);
    const float cw = (r.w - 40.0f) / 3.0f;
    const char *titles[3] = { "Вхід, Фаза та Hot-Spare A/B", "Чистка мови (< 2.0 ms)", "Динаміка VCA/Opto та Rider" };
    for (int i = 0; i < 3; ++i) {
        const Rect cr{ r.x + 12.0f + i * (cw + 8.0f), cy, cw, ch };
        c.fill_rounded(cr, 10.0f, P.bg_inset);
        c.stroke_rounded(cr, 10.0f, P.border, 1.0f);
        c.text({ cr.x + 10.0f, cr.y + 8.0f, cr.w - 20.0f, 18.0f }, titles[i], Font::Bold, P.text_primary);
    }
    const auto &sp = e_.track(sel_).p;
    c.text({ r.x + 22.0f, cy + 138.0f, cw - 20.0f, 16.0f },
           f1("Trim %+.1f dB · ", sp.trim_db.load()) + f1("Delay %.1f ms", sp.align_delay_ms.load()), Font::Mono, P.text_secondary);
    c.text({ r.x + 30.0f + cw * 2.0f, cy + 138.0f, cw - 20.0f, 16.0f },
           f1("Thr %.1f dB · ", sp.comp_thresh_db.load()) + f1("GR %.1f dB", e_.track(sel_).gr_db.load()), Font::Mono, P.amber);
}

void DawUi::draw_automix_view(Canvas &c, const Rect &r, bool modal_mode) {
    const Palette &P = palette(dark_theme_);
    if (!modal_mode) {
        c.fill_rounded(r, 12.0f, P.bg_card);
        c.stroke_rounded(r, 12.0f, P.border, 1.0f);
    }
    const float y0 = r.y + (modal_mode ? 46.0f : 8.0f);
    const float lw = (r.w - 32.0f) * 0.5f;

    const Rect amx_r{ r.x + 12.0f, y0, lw, 174.0f };
    c.fill_rounded(amx_r, 10.0f, P.bg_inset);
    c.stroke_rounded(amx_r, 10.0f, P.border, 1.0f);
    c.text({ amx_r.x + 12.0f, amx_r.y + 10.0f, amx_r.w - 24.0f, 18.0f }, "64-канальний Gain-Sharing Automixer (AMX A–D)", Font::Bold, P.text_primary);
    c.text({ amx_r.x + 12.0f, amx_r.y + 112.0f, amx_r.w - 24.0f, 18.0f },
           f1("Активна група: %c · Стала сумарна потужність (0 dB drift)", static_cast<double>('A' + amx_group_)), Font::Mono, P.text_secondary);

    const Rect dck_r{ r.x + 20.0f + lw, y0, lw, 174.0f };
    c.fill_rounded(dck_r, 10.0f, P.bg_inset);
    c.stroke_rounded(dck_r, 10.0f, P.border, 1.0f);
    c.text({ dck_r.x + 12.0f, dck_r.y + 10.0f, dck_r.w - 24.0f, 18.0f }, "Матриця Smart Ducking (DUCK 1–4)", Font::Bold, P.text_primary);
    for (uint32_t d = 0; d < dsp::kDuckBuses; ++d) {
        const float dy = y0 + 38.0f + d * 32.0f;
        c.text({ dck_r.x + 216.0f, dy, dck_r.w - 224.0f, 20.0f },
               f1("Depth %.0f dB · ", e_.duck_bus(d).depth_db.load()) + f1("GR %.1f dB", e_.ducker().bus_gr_db(d)),
               Font::Mono, P.amber);
    }

    const float fxy = y0 + 186.0f;
    const float fxh = std::max(140.0f, r.y + r.h - fxy - 12.0f);
    const float fxw = (r.w - 48.0f) / 4.0f;
    for (uint32_t fx = 0; fx < kFx; ++fx) {
        const Rect fr{ r.x + 12.0f + fx * (fxw + 8.0f), fxy, fxw, fxh };
        c.fill_rounded(fr, 10.0f, P.bg_inset);
        c.stroke_rounded(fr, 10.0f, P.border, 1.0f);
        c.text({ fr.x + 10.0f, fr.y + 114.0f, fr.w - 20.0f, 18.0f },
               f1("RT60 %.1f s · ", e_.fx_params(fx).decay_rt60_s.load()) + f1("Duck %.1f dB", e_.fx_dsp(fx).tail_duck_gr_db()),
               Font::Mono, P.text_secondary);
    }
}

void DawUi::draw_mastering_view(Canvas &c, const Rect &r, bool modal_mode) {
    const Palette &P = palette(dark_theme_);
    if (!modal_mode) {
        c.fill_rounded(r, 12.0f, P.bg_card);
        c.stroke_rounded(r, 12.0f, P.border, 1.0f);
    }
    const float y0 = r.y + (modal_mode ? 46.0f : 8.0f);
    const float fy = y0 + 38.0f;
    const float fh = std::max(260.0f, r.y + r.h - fy - 12.0f);
    const float lw = (r.w - 32.0f) * 0.48f;
    const float rw = r.w - 32.0f - lw;

    /* Left Card: EBU R128 + 5-min History + Correlometer */
    const Rect lcard{ r.x + 12.0f, fy, lw, fh };
    c.fill_rounded(lcard, 10.0f, P.bg_inset);
    c.stroke_rounded(lcard, 10.0f, P.border, 1.0f);
    c.text({ lcard.x + 12.0f, lcard.y + 10.0f, lcard.w - 24.0f, 18.0f },
           mast_clean_mode_ ? "ITU-R BS.1770-4 / EBU R128 — Clean Feed" : "ITU-R BS.1770-4 / EBU R128 — PGM Master",
           Font::Bold, P.text_primary);

    const auto &snap = mast_clean_mode_ ? st_.clean_loudness : st_.pgm_loudness;
    const auto &fp = e_.finalizer_params(mast_clean_mode_);
    c.text({ lcard.x + 14.0f, lcard.y + 38.0f, lcard.w - 28.0f, 24.0f },
           f1("M %+.1f   ", snap.momentary_lufs) + f1("S %+.1f   ", snap.short_term_lufs) + f1("I %+.1f LUFS", snap.integrated_lufs),
           Font::Mono, P.text_primary);
    c.text({ lcard.x + 14.0f, lcard.y + 64.0f, lcard.w - 28.0f, 20.0f },
           f1("LRA %.1f LU · ", snap.lra_lu) + f1("TP %+.2f dBTP · ", snap.true_peak_dbtp) +
           f1("Max %+.2f dBTP", snap.max_true_peak_dbtp),
           Font::Mono, snap.max_true_peak_dbtp > fp.ceiling_dbtp.load() + 0.05f ? P.red : P.green);

    /* 5-min Loudness History Graph */
    const Rect gr{ lcard.x + 12.0f, lcard.y + 94.0f, lcard.w - 24.0f, std::max(72.0f, fh - 140.0f) };
    c.fill_rounded(gr, 8.0f, P.bg_card);
    c.stroke_rounded(gr, 8.0f, P.border_subtle, 1.0f);
    float hist[300]{};
    const uint32_t hn = e_.loudness_meter(mast_clean_mode_).copy_history(hist, 300u);
    const float tgt_y = gr.y + gr.h * std::clamp((-fp.target_lufs.load()) / 42.0f, 0.1f, 0.9f);
    c.line(gr.x + 4.0f, tgt_y, gr.x + gr.w - 4.0f, tgt_y, P.green, 1.2f);
    if (hn > 1u) {
        for (uint32_t i = 1u; i < hn; ++i) {
            const float x0 = gr.x + 4.0f + (gr.w - 8.0f) * static_cast<float>(i - 1u) / static_cast<float>(hn - 1u);
            const float x1 = gr.x + 4.0f + (gr.w - 8.0f) * static_cast<float>(i) / static_cast<float>(hn - 1u);
            const float y0p = gr.y + gr.h * std::clamp((-hist[i - 1u]) / 42.0f, 0.05f, 0.95f);
            const float y1p = gr.y + gr.h * std::clamp((-hist[i]) / 42.0f, 0.05f, 0.95f);
            c.line(x0, y0p, x1, y1p, P.blue, 1.8f);
        }
    }

    /* Phase correlometer (-1..+1) */
    const Rect corr_r{ lcard.x + 12.0f, lcard.y + fh - 32.0f, lcard.w - 24.0f, 18.0f };
    c.fill_rounded(corr_r, 6.0f, P.bg_card);
    const float cn = std::clamp((snap.corr_lr + 1.0f) * 0.5f, 0.0f, 1.0f);
    c.fill_rounded({ corr_r.x + corr_r.w * cn - 4.0f, corr_r.y + 2.0f, 8.0f, 14.0f }, 4.0f, snap.corr_lr < 0.0f ? P.red : P.green);
    c.text(corr_r, f1("Фазова кореляція: %+.2f", snap.corr_lr), Font::Mono, P.text_secondary, Align::Center);

    /* Right Top Card: 4-Band LR4 + 4x True-Peak Limiter */
    const Rect rtop{ r.x + 20.0f + lw, fy, rw, 122.0f };
    c.fill_rounded(rtop, 10.0f, P.bg_inset);
    c.stroke_rounded(rtop, 10.0f, P.border, 1.0f);
    c.text({ rtop.x + 12.0f, rtop.y + 10.0f, rtop.w - 24.0f, 18.0f },
           "4-смуговий LR4 Фіналізатор + 4× True-Peak Limiter (1.5 ms)", Font::Bold, P.text_primary);
    c.text({ rtop.x + 300.0f, rtop.y + 78.0f, rtop.w - 310.0f, 18.0f },
           f1("Ceil %.1f dBTP · ", fp.ceiling_dbtp.load()) + f1("GR %.1f dB", mast_clean_mode_ ? st_.clean_limiter_gr_db : st_.pgm_limiter_gr_db),
           Font::Mono, P.amber);

    /* Right Bottom Card: ChronoAnchor A/V Lip-Sync */
    const Rect rbot{ r.x + 20.0f + lw, fy + 132.0f, rw, std::max(120.0f, fh - 132.0f) };
    c.fill_rounded(rbot, 10.0f, P.bg_inset);
    c.stroke_rounded(rbot, 10.0f, P.border, 1.0f);
    c.text({ rbot.x + 12.0f, rbot.y + 10.0f, rbot.w - 24.0f, 18.0f },
           "ChronoAnchor A/V Master Lip-Sync Delay & SHM Bridge", Font::Bold, P.text_primary);
    c.text({ rbot.x + 12.0f, rbot.y + 74.0f, rbot.w - 24.0f, 18.0f },
           f1("A/V Delay: %.1f ms · ", st_.av_delay_ms) + f1("Total Audio: %.2f ms · ", st_.total_audio_latency_ms) +
           f1("Video: %.2f ms · ", st_.video_latency_ms) + f1("Δ %+.2f ms", st_.av_offset_ms),
           Font::Mono, std::fabs(st_.av_offset_ms) <= 1.0 ? P.green : P.amber);
    c.text({ rbot.x + 12.0f, rbot.y + 98.0f, rbot.w - 24.0f, 18.0f },
           "SHM: " + (st_.av_shm_open ? st_.av_shm_slot : "closed") + " · Cue Bus та Aux/IEM мають 0.00 ms A/V затримки",
           Font::Small, P.text_muted);
}

void DawUi::draw_system_view(Canvas &c, const Rect &r, bool modal_mode) {
    const Palette &P = palette(dark_theme_);
    if (!modal_mode) {
        c.fill_rounded(r, 12.0f, P.bg_card);
        c.stroke_rounded(r, 12.0f, P.border, 1.0f);
    }
    const float y0 = r.y + (modal_mode ? 46.0f : 8.0f);
    const float cw = (r.w - 32.0f) * 0.5f;
    const float ch = std::max(260.0f, r.y + r.h - y0 - 12.0f);
    const Rect c1{ r.x + 12.0f, y0, cw, ch };
    const Rect c2{ r.x + 20.0f + cw, y0, cw, ch };

    c.fill_rounded(c1, 10.0f, P.bg_inset);
    c.stroke_rounded(c1, 10.0f, P.border, 1.0f);
    c.text({ c1.x + 12.0f, c1.y + 10.0f, c1.w - 24.0f, 18.0f }, "Чорна скринька RF64 Poly-WAV, Pre-Roll та PolyMirror", Font::Bold, P.text_primary);
    c.text({ c1.x + 12.0f, c1.y + 194.0f, c1.w - 24.0f, 18.0f },
           f1("Pre-Roll: %.0f s · ", session_.preroll_sec) + "Rec Dir: " + (session_.rec_dir.empty() ? "(default)" : base_name(session_.rec_dir)),
           Font::Mono, P.text_secondary);
    c.text({ c1.x + 12.0f, c1.y + 218.0f, c1.w - 24.0f, 18.0f },
           f1("Speed: %.1f MB/s · ", st_.rec.mb_s) + f1("Max Chunk: %.2f ms · ", st_.rec.max_chunk_ms) +
           "Overruns: " + std::to_string(st_.rec_overruns), Font::Mono, st_.rec_overruns == 0u ? P.green : P.red);
    c.text({ c1.x + 12.0f, c1.y + 242.0f, c1.w - 24.0f, 18.0f },
           f1("DISK Free: %.2f GiB · ", static_cast<double>(st_.rec.disk_free_bytes) / (1024.0 * 1024.0 * 1024.0)) +
           "DISK REC TIME: " + hms(st_.rec.disk_rem_sec) +
           (st_.rec.disk_low_safe_stop ? " · [DISK_LOW_SAFE_STOP]" : " · Guard 512 MiB OK"),
           Font::Mono, st_.rec.disk_low_safe_stop ? P.red : P.green);

    c.fill_rounded(c2, 10.0f, P.bg_inset);
    c.stroke_rounded(c2, 10.0f, P.border, 1.0f);
    c.text({ c2.x + 12.0f, c2.y + 10.0f, c2.w - 24.0f, 18.0f }, "Мережа CrossLink_DAW_Direct та ChronoAnchor SHM", Font::Bold, P.text_primary);
    c.text({ c2.x + 12.0f, c2.y + 152.0f, c2.w - 24.0f, 20.0f },
           "Link Status: " + pill_text() + f1(" · Wire %.2f Mbps · ", st_.link.wire_mbps) + f1("DSP %.1f%%", st_.dsp_load_pct),
           Font::Mono, P.green);
    c.text({ c2.x + 12.0f, c2.y + 176.0f, c2.w - 24.0f, 18.0f },
           "CrossLink SHM: " + session_.cl_slot + " · ChronoAV SHM: " + (st_.av_shm_open ? st_.av_shm_slot : "closed"),
           Font::Mono, P.text_secondary);
    c.line(c2.x + 12.0f, c2.y + 202.0f, c2.x + c2.w - 12.0f, c2.y + 202.0f, P.border_subtle, 1.0f);
    c.text({ c2.x + 12.0f, c2.y + 206.0f, c2.w - 24.0f, 18.0f },
           "ChronoOS Stagebox Tandem (CSPL2 256-ch HMAC-SHA256-64)", Font::Bold, P.text_primary);
    c.text({ c2.x + 12.0f, c2.y + 294.0f, c2.w - 24.0f, 18.0f },
           std::string("Stagebox: ") + (st_.tandem.online ? (std::string("ONLINE ") + st_.tandem.stagebox_ip) : (st_.tandem.enabled ? "DISCOVERING (:50300)" : "OFF")) +
           " · Ch" + std::to_string(sel_ + 1u) +
           f1(" Pre %+.1f dB", static_cast<double>(st_.tandem.analog_gain_db_x10[sel_]) * 0.1) +
           f1(" · Comp %+.1f dB", static_cast<double>(st_.tandem.comp_trim_db_x10[sel_]) * 0.1) +
           " · HMAC Rej " + std::to_string(st_.tandem.auth_rejected),
           Font::Mono, st_.tandem.online ? P.green : P.text_secondary);
}

void DawUi::draw_popover(Canvas &c) {
    const Palette &P = palette(dark_theme_);
    c.fill_rounded(popover_rect_, 12.0f, P.bg_card);
    c.stroke_rounded(popover_rect_, 12.0f, P.border, 1.2f);
    const char *title = (popover_ == PopoverKind::Overflow) ? "ШВИДКІ ВІКНА ТА МЕНЮ"
                      : (popover_ == PopoverKind::AddStrip) ? "ДОДАТИ НА КОНСОЛЬ"
                      : "КОНСТРУКТОР ПАНЕЛЕЙ";
    c.text({ popover_rect_.x + 10.0f, popover_rect_.y + 6.0f, popover_rect_.w - 20.0f, 16.0f }, title, Font::Small, P.text_muted);
    for (const auto &k : controls_) {
        if (k.overlay && popover_rect_.contains(k.rect.x + 2.0f, k.rect.y + 2.0f)) draw_control(c, k);
    }
}

void DawUi::draw_modal(Canvas &c) {
    const Palette &P = palette(dark_theme_);
    /* Dimmed scrim */
    c.fill({ 0, 0, w_, h_ }, P.scrim);
    /* 14px rounded popup card */
    c.fill_rounded(modal_rect_, 14.0f, P.bg_card);
    c.stroke_rounded(modal_rect_, 14.0f, P.border, 1.5f);
    c.line(modal_rect_.x + 12.0f, modal_rect_.y + 42.0f, modal_rect_.x + modal_rect_.w - 12.0f, modal_rect_.y + 42.0f, P.border_subtle, 1.0f);

    const char *mtitle = "Обробка каналу (EQ / DSP)";
    if (modal_ == ModalKind::Clean) mtitle = "Чистка мови (Clean / Gate / De-Esser)";
    else if (modal_ == ModalKind::Comp) mtitle = "Динаміка (VCA / Opto Comp & Bus Glue)";
    else if (modal_ == ModalKind::Automix) mtitle = "Автомікс і Spatial FX";
    else if (modal_ == ModalKind::Master) mtitle = "Мастер R128, Фіналізатор та A/V Sync";
    else if (modal_ == ModalKind::System) mtitle = "Запис RF64 та Мережа CrossLink";
    c.text({ modal_rect_.x + 16.0f, modal_rect_.y + 12.0f, modal_rect_.w - 210.0f, 22.0f }, mtitle, Font::Bold, P.text_primary);

    if (modal_ == ModalKind::Dsp || modal_ == ModalKind::Clean || modal_ == ModalKind::Comp)
        draw_dsp_view(c, modal_rect_, true);
    else if (modal_ == ModalKind::Automix)
        draw_automix_view(c, modal_rect_, true);
    else if (modal_ == ModalKind::Master)
        draw_mastering_view(c, modal_rect_, true);
    else if (modal_ == ModalKind::System)
        draw_system_view(c, modal_rect_, true);

    for (const auto &k : controls_) {
        if (k.overlay) draw_control(c, k);
    }
}

void DawUi::draw_control(Canvas &c, const Control &k) {
    const Palette &P = palette(dark_theme_);
    const bool act = k.active ? k.active() : false;
    const bool hov = k.rect.contains(hover_x_, hover_y_);
    const bool has_acc = (k.accent.a > 0.01f);

    Color bg = P.btn_sec_bg;
    Color bd = P.border;
    Color fg = P.text_primary;

    switch (k.kind) {
    case Kind::Primary:
        bg = P.btn_primary_bg;
        fg = P.btn_primary_text;
        bd = bg;
        break;
    case Kind::Segment:
        bg = act ? P.blue_bg : (hov ? P.bg_card_hover : Color{ 0, 0, 0, 0 });
        fg = act ? (dark_theme_ ? hex(0xFFFFFF) : P.blue_text) : (hov ? P.text_primary : P.text_secondary);
        bd = act ? P.blue : (hov ? P.border : Color{ 0, 0, 0, 0 });
        break;
    case Kind::Danger:
        bg = act ? P.red : (hov ? P.red_bg : P.btn_sec_bg);
        bd = act ? P.red : (hov ? P.red : P.border);
        fg = act ? hex(0xFFFFFF) : P.red;
        break;
    case Kind::Toggle:
    case Kind::Chip:
        if (act) {
            bg = has_acc ? Color{ k.accent.r, k.accent.g, k.accent.b, dark_theme_ ? 0.34f : 0.22f } : P.blue_bg;
            bd = has_acc ? k.accent : P.blue;
            fg = dark_theme_ ? hex(0xFFFFFF) : (has_acc ? k.accent : P.blue_text);
        } else {
            bg = hov ? P.btn_sec_hover : P.btn_sec_bg;
            bd = hov ? P.text_muted : P.border;
            fg = hov ? P.text_primary : P.text_secondary;
        }
        break;
    case Kind::Slot:
        bg = act ? (has_acc ? Color{ k.accent.r, k.accent.g, k.accent.b, dark_theme_ ? 0.28f : 0.16f } : P.blue_bg)
                 : (hov ? P.bg_card_hover : P.bg_inset);
        bd = act ? (has_acc ? k.accent : P.blue) : (hov ? P.text_muted : P.border_subtle);
        fg = act ? (dark_theme_ ? hex(0xFFFFFF) : (has_acc ? k.accent : P.text_primary)) : (hov ? P.text_primary : P.text_secondary);
        break;
    case Kind::Field:
        bg = P.bg_inset;
        bd = act ? P.blue : (hov ? P.text_muted : P.border);
        fg = P.text_primary;
        break;
    case Kind::Button:
        bg = hov ? P.btn_sec_hover : P.btn_sec_bg;
        bd = hov ? P.text_muted : P.border;
        fg = P.text_primary;
        break;
    }

    const bool has_clip = (k.clip.w > 0.0f && k.clip.h > 0.0f);
    if (has_clip) c.push_clip(k.clip);
    if (bg.a > 0.0f) c.fill_rounded(k.rect, k.radius, bg);
    if (bd.a > 0.0f) c.stroke_rounded(k.rect, k.radius, bd, act ? 1.5f : 1.0f);
    if ((k.kind == Kind::Toggle || k.kind == Kind::Chip) && act && k.rect.w >= 46.0f) {
        const Color led = has_acc ? k.accent : P.blue;
        c.fill_rounded({ k.rect.x + 5.0f, k.rect.y + k.rect.h * 0.5f - 2.5f, 5.0f, 5.0f }, 2.5f, led);
    }
    if (k.kind == Kind::Segment && act && k.rect.w >= 28.0f) {
        c.fill({ k.rect.x + 4.0f, k.rect.y + k.rect.h - 2.5f, k.rect.w - 8.0f, 2.0f }, P.blue);
    }
    if (!k.label.empty()) {
        const Font f = (k.rect.h <= 20.0f) ? Font::Small : ((k.kind == Kind::Primary || act) ? Font::Bold : Font::Normal);
        const Align al = (k.kind == Kind::Slot && k.rect.w > 95.0f) ? Align::Left : Align::Center;
        Rect tr = k.rect;
        if ((k.kind == Kind::Toggle || k.kind == Kind::Chip) && act && k.rect.w >= 46.0f) { tr.x += 7.0f; tr.w -= 7.0f; }
        c.text(tr, k.label, f, fg, al);
    }
    if (has_clip) c.pop_clip();
}

/* ============================================================================
 * INPUT HANDLING: CLICK, DOUBLE-CLICK, FADER/SPLITTER/TOP-ONLY DRAG, SCROLL
 * ============================================================================ */

bool DawUi::click(float x, float y) {
    return pointer_down(x, y, 1);
}

bool DawUi::pointer_down(float x, float y, int click_count) {
    const float lx = x / ui_scale_;
    const float ly = y / ui_scale_;
    hover_x_ = lx;
    hover_y_ = ly;

    /* 0. Floating ChronoFX Studio Plugin Windows (top-most hit-tested inside bounds) */
    for (int wi = static_cast<int>(cfx_windows_.size()) - 1; wi >= 0; --wi) {
        auto *cw = cfx_windows_[static_cast<size_t>(wi)].get();
        if (cw && cw->bounds.contains(lx, ly)) {
            if (wi != static_cast<int>(cfx_windows_.size()) - 1) {
                auto moved = std::move(cfx_windows_[static_cast<size_t>(wi)]);
                cfx_windows_.erase(cfx_windows_.begin() + wi);
                cfx_windows_.push_back(std::move(moved));
                cw = cfx_windows_.back().get();
            }
            if (cw->pointer_down(lx, ly, click_count, false)) {
                ++view_epoch_;
                return true;
            }
            return true;
        }
    }

    /* 0b. Live Channel Matrix Pro canvas interaction */
    if (view_ == View::Matrix && modal_ == ModalKind::None && matrix_view_) {
        if (matrix_view_->pointer_down(lx, ly, click_count, false, false)) {
            ++view_epoch_;
            build();
            return true;
        }
    }

    /* 1. Overlay controls (modal / popover) hit-tested first */
    if (modal_ != ModalKind::None) {
        for (int i = static_cast<int>(controls_.size()) - 1; i >= 0; --i) {
            if (controls_[static_cast<size_t>(i)].overlay && controls_[static_cast<size_t>(i)].rect.contains(lx, ly)) {
                auto act = controls_[static_cast<size_t>(i)].action;
                if (act) act();
                return true;
            }
        }
        if (!modal_rect_.contains(lx, ly)) {
            modal_ = ModalKind::None;
            ++view_epoch_;
            build();
            return true;
        }
        return false;
    }

    if (popover_ != PopoverKind::None) {
        for (int i = static_cast<int>(controls_.size()) - 1; i >= 0; --i) {
            if (controls_[static_cast<size_t>(i)].overlay && controls_[static_cast<size_t>(i)].rect.contains(lx, ly)) {
                auto act = controls_[static_cast<size_t>(i)].action;
                if (act) act();
                return true;
            }
        }
        if (!popover_rect_.contains(lx, ly)) {
            popover_ = PopoverKind::None;
            ++view_epoch_;
            build();
            /* fall through so user can click topbar buttons seamlessly */
        } else {
            return false;
        }
    }

    /* 2. Standard controls */
    for (int i = static_cast<int>(controls_.size()) - 1; i >= 0; --i) {
        const auto &ctrl = controls_[static_cast<size_t>(i)];
        if (!ctrl.overlay && ctrl.rect.contains(lx, ly)) {
            if (ctrl.clip.w > 0.0f && !ctrl.clip.contains(lx, ly)) continue;
            if (click_count >= 2 && ctrl.id.rfind(".sel") != std::string::npos) {
                modal_ = ModalKind::Dsp;
                ++view_epoch_;
                build();
                return true;
            }
            auto act = ctrl.action;
            if (act) act();
            return true;
        }
    }

    /* 3. Fader zones (drag or double-click -> 0.0 dB) */
    for (const auto &fz : fader_zones_) {
        if (fz.track_rect.contains(lx, ly)) {
            const float norm = 1.0f - std::clamp((ly - fz.track_rect.y) / std::max(1.0f, fz.track_rect.h), 0.0f, 1.0f);
            const float db = (click_count >= 2) ? 0.0f : fader_norm_to_db(norm);
            if (fz.is_master) {
                if (fz.master_bus == kBusPgm) e_.master_db.store(db);
                else e_.bus(fz.master_bus).level_db.store(db);
                e_.touch();
            } else if (fz.type == StripType::Channel) {
                set_channel_effective_fader(fz.index, db);
            } else if (fz.type == StripType::Vca) {
                set_vca_level(fz.index, db);
            } else if (fz.type == StripType::Dca) {
                e_.dca(fz.index).level_db.store(db);
                e_.touch();
            } else {
                const uint32_t b = (fz.type == StripType::Stem) ? (kBusStem0 + fz.index)
                                 : (fz.type == StripType::Aux) ? (kBusAux0 + fz.index)
                                 : (fz.type == StripType::Return) ? (kBusFx0 + fz.index) : (kBusMm0 + fz.index);
                e_.bus(b).level_db.store(db);
                e_.touch();
            }
            if (click_count < 2) {
                drag_kind_ = DragKind::Fader;
                drag_fader_ = fz;
            }
            build();
            return true;
        }
    }

    /* 4. Grid Splitters (disabled when ui_locked_; double-click resets) */
    if (!ui_locked_) {
        for (const auto &sp : splitters_) {
            if (sp.rect.contains(lx, ly)) {
                if (click_count >= 2) {
                    if (sp.vertical) col_split_ = 0.58f;
                    else row_split_ = 0.52f;
                    ++view_epoch_;
                    build();
                } else {
                    drag_kind_ = DragKind::Splitter;
                    drag_split_vertical_ = sp.vertical;
                }
                return true;
            }
        }
        /* 5. Top-Only Strip Drag Header (.ch-drag-header) */
        for (const auto &dz : drag_zones_) {
            if (dz.rect.contains(lx, ly)) {
                if (click_count >= 2 && dz.type == StripType::Channel) {
                    sel_ = dz.index;
                    modal_ = ModalKind::Dsp;
                    ++view_epoch_;
                    build();
                    return true;
                }
                drag_kind_ = DragKind::Strip;
                drag_strip_type_ = dz.type;
                drag_strip_idx_ = dz.index;
                drag_strip_src_pane_ = dz.pane;
                drag_hover_pane_ = static_cast<int8_t>(dz.pane);
                return true;
            }
        }
    }

    focus_.clear();
    return false;
}

void DawUi::pointer_move(float x, float y, bool dragging) {
    const float lx = x / ui_scale_;
    const float ly = y / ui_scale_;
    hover_x_ = lx;
    hover_y_ = ly;
    if (!cfx_windows_.empty() && cfx_windows_.back()) {
        auto *cw = cfx_windows_.back().get();
        if (dragging && (cw->dragging_knob >= 0 || cw->dragging_eq_node >= 0 || cw->dragging_mod_src >= 0 ||
                         cw->dragging_knee || cw->dragging_ceiling || cw->dragging_morph || cw->dragging_w2_mode != 0)) {
            cw->pointer_move(lx, ly, true, false);
            return;
        }
    }
    if (!dragging || drag_kind_ == DragKind::None) return;

    if (drag_kind_ == DragKind::Fader) {
        const float norm = 1.0f - std::clamp((ly - drag_fader_.track_rect.y) / std::max(1.0f, drag_fader_.track_rect.h), 0.0f, 1.0f);
        const float db = fader_norm_to_db(norm);
        if (drag_fader_.is_master) {
            if (drag_fader_.master_bus == kBusPgm) e_.master_db.store(db);
            else e_.bus(drag_fader_.master_bus).level_db.store(db);
            e_.touch();
        } else if (drag_fader_.type == StripType::Channel) {
            set_channel_effective_fader(drag_fader_.index, db);
        } else if (drag_fader_.type == StripType::Vca) {
            set_vca_level(drag_fader_.index, db);
        } else if (drag_fader_.type == StripType::Dca) {
            e_.dca(drag_fader_.index).level_db.store(db);
            e_.touch();
        } else {
            const uint32_t b = (drag_fader_.type == StripType::Stem) ? (kBusStem0 + drag_fader_.index)
                             : (drag_fader_.type == StripType::Aux) ? (kBusAux0 + drag_fader_.index)
                             : (drag_fader_.type == StripType::Return) ? (kBusFx0 + drag_fader_.index) : (kBusMm0 + drag_fader_.index);
            e_.bus(b).level_db.store(db);
            e_.touch();
        }
    } else if (drag_kind_ == DragKind::Splitter) {
        if (drag_split_vertical_ && mixer_stage_rect_.w > 100.0f) {
            col_split_ = std::clamp((lx - mixer_stage_rect_.x) / mixer_stage_rect_.w, 0.22f, 0.78f);
            build();
        } else if (!drag_split_vertical_ && mixer_stage_rect_.h > 100.0f) {
            row_split_ = std::clamp((ly - mixer_stage_rect_.y) / mixer_stage_rect_.h, 0.22f, 0.78f);
            build();
        }
    } else if (drag_kind_ == DragKind::Strip) {
        drag_hover_pane_ = -1;
        for (size_t p = 0; p < pane_rects_.size(); ++p) {
            if (pane_rects_[p].contains(lx, ly)) { drag_hover_pane_ = static_cast<int8_t>(p); break; }
        }
    }
}

void DawUi::pointer_up(float x, float y) {
    if (view_ == View::Matrix && matrix_view_) matrix_view_->pointer_up(x / ui_scale_, y / ui_scale_);
    if (!cfx_windows_.empty() && cfx_windows_.back()) {
        cfx_windows_.back()->pointer_up(x / ui_scale_, y / ui_scale_);
    }
    if (drag_kind_ == DragKind::Strip && drag_hover_pane_ >= 0 && drag_hover_pane_ != static_cast<int8_t>(drag_strip_src_pane_)) {
        for (auto &it : strips_) {
            if (it.type == drag_strip_type_ && it.index == drag_strip_idx_) {
                it.pane = static_cast<uint8_t>(drag_hover_pane_);
                ++view_epoch_;
                break;
            }
        }
        build();
    }
    drag_kind_ = DragKind::None;
    drag_hover_pane_ = -1;
}

void DawUi::scroll(float x, float y, float dx, float dy) {
    const float lx = x / ui_scale_;
    const float ly = y / ui_scale_;
    if (!cfx_windows_.empty() && cfx_windows_.back() && cfx_windows_.back()->bounds.contains(lx, ly)) {
        cfx_windows_.back()->scroll(lx, ly, dy, false);
        return;
    }
    if (view_ == View::Matrix && modal_ == ModalKind::None && matrix_view_) {
        matrix_view_->wheel(lx, ly, dy, false, false);
        return;
    }
    if (view_ != View::Mixer || modal_ != ModalKind::None) return;
    const float delta = (std::fabs(dx) > std::fabs(dy)) ? -dx : -dy;
    for (size_t p = 0; p < pane_rects_.size(); ++p) {
        if (pane_rects_[p].contains(lx, ly)) {
            pane_scroll_[p] = std::max(0.0f, pane_scroll_[p] + delta);
            build();
            return;
        }
    }
}

bool DawUi::key_shortcut(char ch, bool cmd_or_ctrl) {
    if (!cmd_or_ctrl) return false;
    if (ch == '0') { set_scale(1.0f); return true; }
    if (ch == '+' || ch == '=') { set_scale(ui_scale_ + 0.05f); return true; }
    if (ch == '-' || ch == '_') { set_scale(ui_scale_ - 0.05f); return true; }
    return false;
}

void DawUi::key_text(const std::string &utf8) {
    if (!cfx_windows_.empty() && cfx_windows_.back() && cfx_windows_.back()->editing_knob >= 0) {
        cfx_windows_.back()->key_text(utf8);
        return;
    }
    if (focus_ == "cl.peer") { peer_text_ += utf8; ++view_epoch_; build(); }
    else if (focus_ == "tandem.ip") { tandem_ip_text_ += utf8; ++view_epoch_; build(); }
}
void DawUi::key_backspace() {
    if (!cfx_windows_.empty() && cfx_windows_.back() && cfx_windows_.back()->editing_knob >= 0) {
        cfx_windows_.back()->key_backspace();
        return;
    }
    if (focus_ == "cl.peer" && !peer_text_.empty()) { peer_text_.pop_back(); ++view_epoch_; build(); }
    else if (focus_ == "tandem.ip" && !tandem_ip_text_.empty()) { tandem_ip_text_.pop_back(); ++view_epoch_; build(); }
}
void DawUi::key_enter() {
    if (!cfx_windows_.empty() && cfx_windows_.back() && cfx_windows_.back()->editing_knob >= 0) {
        cfx_windows_.back()->key_enter();
        return;
    }
    if (focus_ == "tandem.ip") { e_.tandem_client().set_stagebox_target(tandem_ip_text_); }
    if (!focus_.empty()) { focus_.clear(); ++view_epoch_; build(); }
}
void DawUi::key_escape() {
    if (!cfx_windows_.empty()) {
        if (cfx_windows_.back() && cfx_windows_.back()->editing_knob >= 0) {
            cfx_windows_.back()->key_escape();
        } else {
            cfx_windows_.pop_back();
            ++view_epoch_;
            build();
        }
        return;
    }
    if (modal_ != ModalKind::None) { modal_ = ModalKind::None; ++view_epoch_; build(); }
    else if (popover_ != PopoverKind::None) { popover_ = PopoverKind::None; ++view_epoch_; build(); }
    else if (!focus_.empty()) { focus_.clear(); ++view_epoch_; build(); }
}

DawUi::~DawUi() = default;

void DawUi::open_cfx_window(const std::string &plugin_name, daw::cfx::CfxShellInstance *inst) {
    /* Focus existing window if already open */
    for (size_t i = 0u; i < cfx_windows_.size(); ++i) {
        if (cfx_windows_[i] && cfx_windows_[i]->plugin_name == plugin_name) {
            auto moved = std::move(cfx_windows_[i]);
            cfx_windows_.erase(cfx_windows_.begin() + static_cast<ptrdiff_t>(i));
            cfx_windows_.push_back(std::move(moved));
            ++view_epoch_;
            return;
        }
    }
    auto win = std::make_unique<CfxStudioWindow>();
    const float off = static_cast<float>(cfx_windows_.size() % 4u) * 24.0f;
    const float ww  = std::max(640.0f, std::min(760.0f, w_ - 340.0f));
    const float wh  = std::max(440.0f, std::min(520.0f, h_ - 110.0f));
    win->bounds     = { 24.0f + off, 72.0f + off, ww, wh };
    win->dark_theme = dark_theme_;
    win->ui_scale   = ui_scale_;
    win->open_plugin(plugin_name, inst);
    cfx_windows_.push_back(std::move(win));
    ++view_epoch_;
    say("ChronoFX Studio: " + plugin_name);
}

void DawUi::close_all_cfx_windows() {
    if (!cfx_windows_.empty()) {
        cfx_windows_.clear();
        ++view_epoch_;
    }
}

CfxStudioWindow *DawUi::active_cfx_window() {
    return cfx_windows_.empty() ? nullptr : cfx_windows_.back().get();
}

bool DawUi::press(const std::string &id) {
    for (const auto &k : controls_) {
        if (k.id == id) {
            Rect r = k.rect;
            if (k.clip.w > 0.0f && k.clip.h > 0.0f) {
                const float x0 = std::max(r.x, k.clip.x);
                const float y0 = std::max(r.y, k.clip.y);
                const float x1 = std::min(r.x + r.w, k.clip.x + k.clip.w);
                const float y1 = std::min(r.y + r.h, k.clip.y + k.clip.h);
                if (x1 <= x0 || y1 <= y0) return false;
                r = { x0, y0, x1 - x0, y1 - y0 };
            }
            return pointer_down((r.x + r.w * 0.5f) * ui_scale_, (r.y + r.h * 0.5f) * ui_scale_, 1);
        }
    }
    return false;
}

/* ============================================================================
 * FAST BINARY FINGERPRINT (ZERO LOCALE LOCKS)
 * ============================================================================ */

std::string DawUi::fingerprint(bool with_epochs) const {
    std::string out;
    out.reserve(4096);
    auto put_u32 = [&](uint32_t v) { out.append(reinterpret_cast<const char *>(&v), sizeof(v)); };
    auto put_i32 = [&](int32_t v) { out.append(reinterpret_cast<const char *>(&v), sizeof(v)); };
    auto put_u64 = [&](uint64_t v) { out.append(reinterpret_cast<const char *>(&v), sizeof(v)); };
    auto put_f32 = [&](float v) { out.append(reinterpret_cast<const char *>(&v), sizeof(v)); };
    auto put_b   = [&](bool v) { const uint8_t b = v ? 1u : 0u; out.push_back(static_cast<char>(b)); };
    auto put_str = [&](const std::string &s) { put_u32(static_cast<uint32_t>(s.size())); out.append(s); };

    const EngineStatus s = e_.status();
    const RoutingPlan pl = e_.plan_copy();

    put_u32(static_cast<uint32_t>(view_));
    put_b(dark_theme_);
    put_f32(ui_scale_);
    put_b(ui_locked_);
    put_u32(static_cast<uint32_t>(grid_layout_));
    put_u32(static_cast<uint32_t>(modal_));
    put_u32(static_cast<uint32_t>(popover_));
    put_u32(sel_);
    put_u32(eq_band_);
    put_u32(amx_group_);
    put_b(dsp_bus_mode_);
    put_u32(dsp_bus_idx_);
    put_b(mast_clean_mode_);
    put_u64(dsp_clip_gen_);
    put_u32(studio_opens_);
    put_u32(close_refusals_);
    put_i32(node_mode_);
    put_u32(hud_disk_clicks_);
    put_b(p1_flip_);
    put_b(p1_spill_);
    put_u32(p1_fmt_idx_);
    put_u32(p1_fx_idx_);
    put_b(p1_gen_on_);
    put_u32(p1_upd_clicks_);
    put_str(focus_);
    put_str(peer_text_);
    put_str(tandem_ip_text_);
    put_b(e_.tandem_running());
    put_b(e_.tandem_auto_gain());
    put_u32(e_.tandem_ref_lock_gen());
    put_b(e_.stage_talkback());
    put_b(e_.stage_tap_post_clean(sel_));
    put_b(s.rec.disk_low_safe_stop);
    put_b(panel_master_dock_);
    put_b(panel_dock_dsp_);
    put_b(panel_dock_r128_);
    put_b(panel_dock_fx_);
    put_b(panel_dock_rec_);
    put_b(strip_show_trim_);
    put_b(strip_show_routing_);
    put_b(strip_show_sends_);
    put_b(strip_show_plugins_);
    put_b(strip_show_gr_);
    put_b(strip_show_arm_);
    put_u32(static_cast<uint32_t>(strip_width_));
    put_u32(layout_preset_);
    for (bool b : show_types_) put_b(b);
    for (bool b : mg_active_) put_b(b);
    for (float v : vca_db_) put_f32(v);
    for (bool b : vca_mute_) put_b(b);
    for (bool b : vca_solo_) put_b(b);
    put_u32(static_cast<uint32_t>(strips_.size()));
    for (const auto &it : strips_) {
        put_u32(static_cast<uint32_t>(it.type));
        put_u32(it.index);
        put_u32(it.pane);
        put_b(it.visible);
    }

    put_b(s.running);
    put_u32(static_cast<uint32_t>(s.transport));
    put_b(s.on_air);
    put_b(s.cue_active);
    put_u32(s.vsc_channels);
    put_u32(s.clips);
    put_u32(s.armed);
    put_u32(static_cast<uint32_t>(session_.clock));
    put_u32(session_.sample_rate);
    put_u32(session_.block);
    put_u32(session_.rec_bits);
    put_u32(static_cast<uint32_t>(session_.rec_format));
    put_f32(static_cast<float>(session_.preroll_sec));
    put_str(session_.rec_dir);
    put_str(session_.mirror_dir);
    put_b(e_.node_running());
    put_f32(e_.master_db.load());
    put_b(e_.master_mute.load());
    put_b(e_.cue_mono.load());
    put_b(e_.cue_dim.load());
    put_f32(e_.av_delay_ms.load());
    put_b(e_.av_auto_sync.load());
    put_u32(e_.loudness_reset_gen(false));
    put_u32(e_.loudness_reset_gen(true));

    for (uint32_t t = 0; t < 32u; ++t) {
        const auto &tr = e_.track(t);
        put_f32(tr.p.fader_db.load());
        put_f32(tr.p.trim_db.load());
        put_f32(tr.p.align_delay_ms.load());
        put_b(tr.p.phase.load());
        put_b(tr.p.mute.load());
        put_b(ch_user_mute_[t]);
        put_b(tr.p.solo.load());
        put_b(tr.arm.load());
        put_b(tr.pfl.load());
        put_u32(tr.dca.load());
        put_b(tr.p.eq_on.load());
        put_b(tr.p.gate_on.load());
        put_b(tr.p.comp_on.load());
        put_u32(tr.p.comp_mode.load());
        put_f32(tr.p.comp_thresh_db.load());
        put_b(tr.p.rider.on.load());
        put_u32(tr.p.amx_group.load());
        put_b(tr.p.clean.dehum_on.load());
        put_b(tr.p.clean.denoise_on.load());
        put_b(tr.p.clean.deess_on.load());
        put_u32(tr.p.clean.denoise_learn_gen.load());
        put_b(tr.p.eq8.auto_notch.load());
        put_f32(tr.p.eq8.bands[eq_band_].gain_db.load());
        put_b(tr.p.eq8.bands[eq_band_].dyn_on.load());
        put_b(pl.ch[t].pgm);
        put_b(pl.ch[t].clean);
        put_u32(pl.ch[t].stem);
        put_u32(pl.ch[t].failover_mode);
        put_u32(pl.ch[t].in_kind);
    }
    for (uint32_t b = 0; b < kBusCount; ++b) {
        put_f32(e_.bus(b).level_db.load());
        put_b(e_.bus(b).mute.load());
        put_b(e_.bus(b).afl.load());
        put_b(e_.bus(b).comp.on.load());
        put_b(pl.bus[b].to_pgm);
        put_b(pl.bus[b].to_clean);
    }
    for (uint32_t d = 0; d < kDca; ++d) {
        put_f32(e_.dca(d).level_db.load());
        put_b(e_.dca(d).mute.load());
    }
    for (uint32_t g = 0; g < dsp::kAutomixGroups; ++g) put_b(e_.automix_group(g).on.load());
    for (uint32_t d = 0; d < dsp::kDuckBuses; ++d) {
        put_b(e_.duck_bus(d).on.load());
        put_f32(e_.duck_bus(d).depth_db.load());
    }
    for (uint32_t fx = 0; fx < kFx; ++fx) {
        put_b(e_.fx_params(fx).on.load());
        put_b(e_.fx_params(fx).duck_on.load());
        put_f32(e_.fx_params(fx).decay_rt60_s.load());
    }
    for (bool cf : { false, true }) {
        const auto &fp = e_.finalizer_params(cf);
        put_u32(fp.preset.load());
        put_b(fp.multiband_on.load());
        put_b(fp.lufs_assist_on.load());
        put_b(fp.limiter_on.load());
        put_f32(fp.limiter_drive_db.load());
        put_f32(fp.ceiling_dbtp.load());
    }
    put_u32(p2_solo_mode_);
    put_u32(p2_solo_clears_);
    put_b(p2_cr_dim_);
    put_b(p2_cr_bin_);
    put_b(p2_stu_cut_);
    for (uint32_t g = 0u; g < 4u; ++g) put_b(p2_tb_on_[g]);
    put_b(p2_tb_direct_);
    put_b(p2_afv_master_);
    put_u32(p3_tmpl_idx_);
    put_b(p3_vsc_on_);
    put_u32(p3_cue_triggers_);
    put_u32(p3_snap_clicks_);
    put_u32(p3_gpi_clicks_);
    put_u32(p4_mode_idx_);
    put_u32(p4_takeover_clicks_);
    put_u32(p4_push_clicks_);
    put_b(p5_index_open_);
    put_b(p5_bridge_open_);
    put_b(p5_inspector_open_);
    put_b(p5_bridge_pre_);
    put_u32(p5_clip_clears_);
    put_u32(p5_surf_clicks_);
    put_u32(cfx_ab_slot_);
    put_b(cfx_macro_view_);
    put_u32(cfx_quality_);
    put_u32(cfx_fb_catch_clicks_);
    put_b(cfx_mask_radar_);
    put_u32(cfx_catalog_idx_);
    put_u32(cfx_irc_mode_);
    put_u32(static_cast<uint32_t>(cfx_windows_.size()));
    put_b(ctrp_transport_lock_);
    put_u32(nle_tool_idx_);
    put_b(nle_ripple_);
    put_b(nle_snap_);
    put_u32(nle_auto_mode_);
    put_b(nle_auto_lanes_);
    put_b(nle_rider_print_);
    put_b(nle_bounce_open_);
    put_u32(nle_bounce_preset_);
    put_u32(nle_bounce_bits_);
    put_u32(nle_action_clicks_);
    if (matrix_view_) put_u64(matrix_view_->state_fingerprint());
    if (with_epochs) {
        put_u64(view_epoch_);
        put_u64(e_.control_epoch());
    }
    return out;
}

void DawUi::build_arrange_view(const Rect &body) {
    const Palette &P = palette(dark_theme_);
    float x = body.x + 8.0f;
    const float y = body.y + 8.0f;
    const float bh = 28.0f;

    auto add_tool = [&](const char *id, const std::string &lbl, float bw, std::function<void()> act, std::function<bool()> on, Color acc = { 0, 0, 0, 0 }) {
        add(id, lbl, Kind::Button, { x, y, bw, bh }, std::move(act), std::move(on), acc, 6.0f);
        x += bw + 6.0f;
    };

    add_tool("nle.tool.select", "Select", 64.0f, [this] { nle_tool_idx_ = 0u; ++nle_action_clicks_; ++view_epoch_; build(); }, [this] { return nle_tool_idx_ == 0u; }, P.blue);
    add_tool("nle.tool.split",  "Split",  58.0f, [this] { nle_tool_idx_ = 1u; ++nle_action_clicks_; ++view_epoch_; build(); }, [this] { return nle_tool_idx_ == 1u; }, P.amber);
    add_tool("nle.tool.slip",   "Slip",   54.0f, [this] { nle_tool_idx_ = 2u; ++nle_action_clicks_; ++view_epoch_; build(); }, [this] { return nle_tool_idx_ == 2u; }, P.cyan);
    add_tool("nle.ripple",      "Ripple", 62.0f, [this] { nle_ripple_ = !nle_ripple_; ++view_epoch_; build(); }, [this] { return nle_ripple_; }, P.purple);
    add_tool("nle.snap",        "Snap",   56.0f, [this] { nle_snap_ = !nle_snap_; ++view_epoch_; build(); }, [this] { return nle_snap_; }, P.green);
    add_tool("nle.spot.bwf",    "Spot BWF", 78.0f, [this] { ++nle_action_clicks_; say("BWF TimeReference spot ready"); ++view_epoch_; build(); }, nullptr);

    const char *auto_names[5] = { "Off", "Read", "Touch", "Latch", "Write" };
    add_tool("nle.auto.mode", std::string("Auto: ") + auto_names[nle_auto_mode_ % 5u], 94.0f,
             [this] { nle_auto_mode_ = (nle_auto_mode_ + 1u) % 5u; ++view_epoch_; build(); },
             [this] { return nle_auto_mode_ != 0u; }, P.amber);
    add_tool("nle.auto.lanes", "Lanes", 60.0f,
             [this] { nle_auto_lanes_ = !nle_auto_lanes_; ++view_epoch_; build(); },
             [this] { return nle_auto_lanes_; }, P.cyan);
    add_tool("nle.rider.print", "Print Rider", 92.0f,
             [this] { nle_rider_print_ = !nle_rider_print_; ++view_epoch_; build(); },
             [this] { return nle_rider_print_; }, P.green);
    add_tool("nle.bounce.open", "Bounce & Stems", 118.0f,
             [this] { nle_bounce_open_ = !nle_bounce_open_; ++view_epoch_; build(); },
             [this] { return nle_bounce_open_; }, P.blue);

    /* Secondary row: Offline Bounce & Stems controls */
    const float y2 = y + bh + 10.0f;
    float x2 = body.x + 8.0f;
    const char *norm_lbls[4] = { "R128 -23 LUFS", "Stream -14 LUFS", "Podcast -16 LUFS", "ATSC -24 LKFS" };
    const char *bit_lbls[3]  = { "16-bit TPDF", "24-bit BWF", "32-bit Float" };
    add("nle.bounce.preset", norm_lbls[nle_bounce_preset_ % 4u], Kind::Button, { x2, y2, 132.0f, bh },
        [this] { nle_bounce_preset_ = (nle_bounce_preset_ + 1u) % 4u; ++view_epoch_; build(); }, nullptr, P.blue, 6.0f);
    x2 += 138.0f;
    add("nle.bounce.bits", bit_lbls[nle_bounce_bits_ % 3u], Kind::Button, { x2, y2, 108.0f, bh },
        [this] { nle_bounce_bits_ = (nle_bounce_bits_ + 1u) % 3u; ++view_epoch_; build(); }, nullptr, P.cyan, 6.0f);
    x2 += 114.0f;
    add("nle.bounce.run", "Export Main + M&E + Stems", Kind::Primary, { x2, y2, 192.0f, bh },
        [this] {
            if (e_.on_air()) { say("Bounce заблоковано: активний ON AIR"); }
            else { ++nle_action_clicks_; say("Fast Offline Bounce & Stems готовий"); }
            ++view_epoch_; build();
        }, nullptr, P.green, 6.0f);
}

void DawUi::build_matrix_view(const Rect &body) {
    if (!patch_matrix_) patch_matrix_ = std::make_unique<daw::matrix::DawPatchMatrix>();
    if (!matrix_view_)  matrix_view_  = std::make_unique<DawMatrixView>(*patch_matrix_);
    patch_matrix_->set_on_air(e_.on_air());
    matrix_view_->set_dark_theme(dark_theme_);
    matrix_view_->set_ui_scale(ui_scale_);
    matrix_view_->layout(body);
    for (const auto &mc : matrix_view_->controls()) {
        const std::string cid = mc.id;
        add(cid, mc.label, mc.kind, mc.rect,
            [this, cid] {
                if (matrix_view_) matrix_view_->press(cid);
                ++view_epoch_;
                build();
            },
            mc.active, { 0, 0, 0, 0 }, 6.0f);
    }
}

} /* namespace daw::ui */
