/*
 * BroadcastDAW v4.3 UI — Authentic LanVid Studio Design System (C++20, 0 third-party dependencies).
 * Exact Dark / Light Studio palettes from studio_theme.cpp, 54px 5-tab Top Bar with UI Scale (- 100% +),
 * Multi-Pane Console Grid with draggable splitters & top-only header Drag & Drop, unified strip anatomy across
 * Channels / Bus / DCA / VCA / Aux / FX Returns / N-1, separate VCA (visual offset + cyan ghost) vs DCA,
 * Mute Groups (MG 1..4), Panel Customizer, and Popup Modals with Fullscreen expansion.
 */
#include "ui/daw_ui.hpp"
#include "project/show_package.hpp"
#include "project/fairlight_importer.hpp"
#include "engine/offline_bounce.hpp"
#include <lanvid/fs_utf8.hpp>
#include "engine/daw_patch_matrix.hpp"
#include "ui/daw_matrix_view.hpp"
#include "ui/cfx_ui_shell.hpp"
#include "cfx/cfx_param_catalog.hpp"
#include "lanvid/lv_diag_flight_recorder.h"
#include "common/daw_studio_bundle.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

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
        hex(0x141416), hex(0x19191C), hex(0x1E1E22), hex(0x27272C), hex(0x121215),
        hex(0x222226), hex(0x36363C), hex(0x2B2B31), hex(0x232328),
        hex(0xF2F2F7), hex(0xA4A4AC), hex(0x6E6E78),
        hex(0x5288F2), hex(0x1D2B42), hex(0x88B2FF),
        hex(0x4CD964), hex(0x182E1E), hex(0x64E27A),
        hex(0x9E6CF5), hex(0x2A203E),
        hex(0x4DC4F5), hex(0x162C38),
        hex(0xE89F38), hex(0x362815),
        hex(0xEC4899), hex(0x381B2C),
        hex(0xEF4F52), hex(0x381E20),
        hex(0xF2F2F5), hex(0x141416),
        hex(0x232328), hex(0x2F2F36),
        hex(0xF2F2F7), hex(0x18181A),
        hex(0xFFFFFF, 0.05f), hex(0x101012, 0.80f)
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

constexpr float kTopBarH = 46.0f;
constexpr float kSubBarH = 34.0f;
constexpr double kPreroll[] = { 0.0, 2.0, 5.0, 10.0, 15.0, 30.0, 60.0 };

const char *kStemNames[kStems] = { "Голоси", "Гурт", "Ударні", "Зал", "Стем 5", "Стем 6", "Стем 7", "Стем 8" };
const char *kFxShort[4] = { "Plate", "Hall", "Room", "Delay" };

std::string send_slot_label(const TrackSendSlot &s) {
    const uint32_t n = s.bus_idx + 1u;
    switch (s.kind) {
    case SendTargetKind::Aux:      return "Aux " + std::to_string(n);
    case SendTargetKind::MixMinus: return "N-1 " + std::to_string(n);
    case SendTargetKind::Stem:     return "Sub " + std::to_string(n);
    case SendTargetKind::Iem:      return "IEM " + std::to_string(n);
    }
    return "Aux " + std::to_string(n);
}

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
    devices_ = io::AudioDevice::list_all_os_devices();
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
    load_recent_projects();
    st_ = e_.status();
    plan_ = e_.plan_copy();
    build();
}

void DawUi::init_default_strips() {
    strips_.clear();
    for (uint32_t i = 0u; i < kMaxTracks; ++i) {
        ch_names_[i] = "Доріжка " + std::to_string(i + 1u);
        track_fx_[i].clear();
        track_sends_[i].clear();
        ch_mod_eq_[i] = false;
        ch_mod_dyn_[i] = false;
        ch_mod_trim_[i] = false;
        ch_base_fader_[i] = 0.0f;
        ch_stereo_[i] = false;
        ch_pan_[i] = 0.0f;
        ch_vca_group_[i] = -1;
        ch_mg_group_[i] = -1;
        ch_user_mute_[i] = false;
        auto &tr = e_.track(i);
        tr.p.fader_db.store(0.0f, std::memory_order_relaxed);
        tr.p.trim_db.store(0.0f, std::memory_order_relaxed);
        tr.p.pan.store(0.0f, std::memory_order_relaxed);
        tr.p.mute.store(false, std::memory_order_relaxed);
        tr.p.solo.store(false, std::memory_order_relaxed);
        tr.p.eq_on.store(false, std::memory_order_relaxed);
        tr.p.gate_on.store(false, std::memory_order_relaxed);
        tr.p.comp_on.store(false, std::memory_order_relaxed);
        tr.p.clean.denoise_on.store(false, std::memory_order_relaxed);
        tr.p.clean.dehum_on.store(false, std::memory_order_relaxed);
        tr.arm.store(false, std::memory_order_relaxed);
        tr.dca.store(0u, std::memory_order_relaxed);
        for (uint32_t a = 0u; a < kAux; ++a) tr.aux_db[a].store(-60.0f, std::memory_order_relaxed);
        e_.chain_fx(i).clear(e_.fx_arena());
        e_.clear_track_cfx(i);
        const bool is_active = (i < active_ch_count_);
        tr.exists.store(is_active, std::memory_order_release);
        if (is_active) strips_.push_back({ StripType::Channel, i, 0u, true });
    }
    e_.edit([this](RoutingPlan &p) {
        for (uint32_t i = 0u; i < kMaxTracks; ++i) {
            p.ch[i] = ChanRoute{};
            p.ch[i].pgm = (i < active_ch_count_);
            p.ch[i].clean = false;
            p.ch[i].stem = 0u;
            p.ch[i].aux_on = 0u;
            p.ch[i].aux_pre = 0u;
            p.ch[i].nm1 = 0u;
            p.ch[i].in_kind = static_cast<uint8_t>(InKind::None);
        }
    });
    e_.flush_routing();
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
    toast_max_ticks_ = 240;
}

void DawUi::enable_audio_pref_persistence() {
    persist_audio_pref_ = true;
    SessionConfig saved = session_;
    if (Engine::load_audio_device_pref(saved)) {
        session_.clock        = saved.clock;
        session_.device       = saved.device;
        session_.use_split_io = saved.use_split_io;
        session_.input_ep     = saved.input_ep;
        session_.output_ep    = saved.output_ep;
        session_.sample_rate  = saved.sample_rate;
        session_.block        = saved.block;
        session_.crosslink    = (session_.clock == ClockMode::PureEngine ||
                                 session_.input_ep.kind == io::EndpointKind::CrossLink ||
                                 session_.output_ep.kind == io::EndpointKind::CrossLink);
        for (size_t i = 0; i < devices_.size(); ++i) {
            const std::string key = (devices_[i].driver_type == "ASIO") ? ("ASIO:" + devices_[i].name) : devices_[i].name;
            if (!session_.device.empty() && key == session_.device) {
                selected_audio_dev_idx_ = i;
                break;
            }
        }
        build();
    }
}

void DawUi::refresh_audio_endpoints() {
    devices_        = io::AudioDevice::list_all_os_devices();
    input_devices_  = io::AudioDevice::list_input_endpoints();
    output_devices_ = io::AudioDevice::list_output_endpoints();
    if (aud_in_scroll_ >= input_devices_.size()) aud_in_scroll_ = 0u;
    if (aud_out_scroll_ >= output_devices_.size()) aud_out_scroll_ = 0u;
    cached_cl_air_ch_ = detect_crosslink_air_channels(nullptr);
}

void DawUi::apply_split_audio_endpoints() {
    session_.use_split_io = true;
    const bool in_cl  = (session_.input_ep.kind == io::EndpointKind::CrossLink);
    const bool out_cl = (session_.output_ep.kind == io::EndpointKind::CrossLink);
    const bool in_dis = (session_.input_ep.kind == io::EndpointKind::Disabled);
    const bool out_dis = (session_.output_ep.kind == io::EndpointKind::Disabled);
    if ((in_cl || in_dis) && (out_cl || out_dis)) {
        session_.clock = ClockMode::PureEngine;
        session_.crosslink = (in_cl || out_cl);
        session_.device.clear();
    } else {
        session_.clock = ClockMode::AudioDevice;
        session_.crosslink = (in_cl || out_cl);
        session_.device = (session_.output_ep.kind == io::EndpointKind::Asio)
            ? ("ASIO:" + session_.output_ep.id)
            : session_.output_ep.id;
    }
    if (out_cl) {
        e_.set_bus_dest(kBusPgm, Dest{ static_cast<uint8_t>(DestKind::CrossLink), master_cl_pair_ch_ });
        e_.flush_routing();
    } else if (e_.plan_copy().bus[kBusPgm].dest.kind == static_cast<uint8_t>(DestKind::CrossLink)) {
        e_.set_bus_dest(kBusPgm, Dest{ static_cast<uint8_t>(DestKind::Hw), 0u });
        e_.flush_routing();
    }
    if (persist_audio_pref_) {
        (void)Engine::save_audio_device_pref(session_);
    }
    if (e_.config().clock != ClockMode::Manual) {
        if (e_.running()) {
            restart();
        } else {
            std::string er;
            if (!e_.start(session_, er)) say(er);
        }
    }
    /* Auto-patch CH-01 to active HW input with MON ON if CH-01 had no HW input yet */
    if (!in_dis && !in_cl) {
        const auto pl = e_.plan_copy();
        if (pl.ch[0].in_kind != static_cast<uint8_t>(InKind::Hw)) {
            e_.set_input(0u, InKind::Hw, 0u);
            const bool stereo_in = (e_.device_inputs() >= 2u || session_.input_ep.kind == io::EndpointKind::WasapiLoopback);
            e_.set_input_matrix(0u, stereo_in ? InputMatrix::StereoLR : InputMatrix::Mono);
            e_.track(0u).input_monitor.store(true, std::memory_order_relaxed);
        }
    }
    cached_cl_air_ch_ = detect_crosslink_air_channels(nullptr);
    st_ = e_.status();
    plan_ = e_.plan_copy();
}

void DawUi::set_master_crosslink_pair_ch(uint16_t even_ch) {
    master_cl_pair_ch_ = static_cast<uint16_t>(std::min<uint32_t>(even_ch & ~1u, kMaxIo - 2u));
    e_.set_bus_dest(kBusPgm, Dest{ static_cast<uint8_t>(DestKind::CrossLink), master_cl_pair_ch_ });
    e_.flush_routing();
    plan_ = e_.plan_copy();
    project_dirty_ = true;
    ++view_epoch_;
    build();
}

uint32_t DawUi::detect_crosslink_air_channels(std::array<std::string, kMaxTracks> *out_names) const {
    if (out_names != nullptr) {
        for (uint32_t i = 0u; i < kMaxTracks; ++i) {
            if (st_.tandem.ch_names[i][0] != '\0') (*out_names)[i] = st_.tandem.ch_names[i];
            else (*out_names)[i] = "Кан " + std::to_string(i + 1u);
        }
    }

    const int64_t now = mono_ns();
    uint32_t detected = 0u;
    const std::string slot = session_.cl_slot.empty() ? std::string(CL_SHM_DAW_DIRECT) : session_.cl_slot;

    crosslink::ShmMapping shm;
    if (shm.open_slot(slot.c_str(), false)) {
        const ClShmHeader *h = shm.header();
        if (h != nullptr && crosslink::engine_alive(*h, now)) {
            const uint32_t es  = h->engine_state.load(std::memory_order_acquire);
            const uint32_t act = h->active_channels.load(std::memory_order_acquire);
            uint32_t mask_max  = 0u;
            for (uint32_t w = 0u; w < 4u; ++w) {
                const uint64_t m = h->channel_mask[w].load(std::memory_order_relaxed);
                if (m != 0ULL) {
                    for (uint32_t b = 0u; b < 64u; ++b) {
                        if (((m >> b) & 1ULL) != 0ULL) mask_max = w * 64u + b + 1u;
                    }
                }
            }
            if (es >= CL_LINK_CALIBRATING && es <= CL_LINK_GAP && act >= 1u && act <= kMaxTracks) {
                detected = act;
            } else if (mask_max >= 1u && mask_max <= kMaxTracks) {
                detected = mask_max;
            } else if (act >= 1u && act < kMaxTracks) {
                detected = act;
            }
        }
    }

    crosslink::TapMapping tap;
    if (tap.open_slot(CL_SHM_BROADCAST_TAP, false)) {
        const ClBroadcastTapBlock *tb = tap.block();
        if (tb != nullptr && crosslink::tap_host_alive(*tb, now)) {
            if (detected == 0u) {
                uint32_t tap_mask_max = 0u;
                for (uint32_t w = 0u; w < 4u; ++w) {
                    const uint64_t m = tb->active_ch_mask[w].load(std::memory_order_relaxed);
                    if (m != 0ULL) {
                        for (uint32_t b = 0u; b < 64u; ++b) {
                            if (((m >> b) & 1ULL) != 0ULL) tap_mask_max = w * 64u + b + 1u;
                        }
                    }
                }
                const uint32_t tap_act = tb->active_channels.load(std::memory_order_acquire);
                if (tap_mask_max >= 1u && tap_mask_max <= kMaxTracks) detected = tap_mask_max;
                else if (tap_act >= 1u && tap_act <= kMaxTracks) detected = tap_act;
            }
            if (out_names != nullptr) {
                for (uint32_t i = 0u; i < kMaxTracks; ++i) {
                    char buf[17]{};
                    std::memcpy(buf, tb->ch_names[i], 16u);
                    buf[16] = '\0';
                    if (buf[0] != '\0' && std::strncmp(buf, "CL In ", 6u) != 0) {
                        (*out_names)[i] = buf;
                    }
                }
            }
        }
    }
    return detected;
}

uint32_t DawUi::import_tracks_from_crosslink_air() {
    popover_ = PopoverKind::None;
    ++cl_auto_tracks_clicks_;
    if (e_.on_air()) {
        ++view_epoch_;
        say("Додавання доріжок заблоковано в ON AIR");
        build();
        return 0u;
    }
    if (ui_locked_) {
        ++view_epoch_;
        say("Макет заблоковано");
        build();
        return 0u;
    }

    const bool manual_clock = (e_.config().clock == ClockMode::Manual);
    const bool already_pure_cl = e_.running() && (session_.clock == ClockMode::PureEngine) && session_.crosslink;
    if (!manual_clock &&
        (session_.clock != ClockMode::PureEngine || !session_.crosslink ||
         session_.output_ep.kind != io::EndpointKind::CrossLink ||
         session_.input_ep.kind != io::EndpointKind::CrossLink)) {
        session_.use_split_io = true;
        session_.input_ep     = { io::EndpointKind::CrossLink, "" };
        session_.output_ep    = { io::EndpointKind::CrossLink, "" };
        session_.clock        = ClockMode::PureEngine;
        session_.crosslink    = true;
        session_.device.clear();
        if (persist_audio_pref_) {
            (void)Engine::save_audio_device_pref(session_);
        }
        if (!already_pure_cl) {
            if (e_.running()) {
                restart();
            } else {
                std::string er;
                (void)e_.start(session_, er);
            }
        }
    } else if (!manual_clock && !e_.running()) {
        session_.crosslink = true;
        std::string er;
        (void)e_.start(session_, er);
    }

    std::array<std::string, kMaxTracks> names{};
    const uint32_t detected = detect_crosslink_air_channels(&names);
    cached_cl_air_ch_ = detected;
    const uint32_t n = (detected >= 1u && detected <= kMaxTracks) ? detected : 8u;
    const float init_db = (n <= 8u) ? -6.0f : ((n <= 16u) ? -8.0f : ((n <= 32u) ? -10.0f : -12.0f));

    show_types_[static_cast<size_t>(StripType::Channel)] = true;

    /* Deactivate any extra channel strips >= n while preserving existing bus strips */
    for (auto &it : strips_) {
        if (it.type == StripType::Channel && it.index >= n) {
            it.visible = false;
            e_.deactivate_track(it.index);
            meters_[it.index] = 0.0f;
            peaks_[it.index]  = 0.0f;
        }
    }

    for (uint32_t t = 0u; t < n; ++t) {
        bool found = false;
        for (auto &it : strips_) {
            if (it.type == StripType::Channel && it.index == t) {
                it.visible = true;
                found = true;
                break;
            }
        }
        if (!found) {
            strips_.push_back({ StripType::Channel, t, 0u, true });
        }
        e_.activate_track(t);
        track_fx_[t].clear();
        track_sends_[t].clear();
        ch_mod_eq_[t]    = false;
        ch_mod_dyn_[t]   = false;
        ch_mod_trim_[t]  = false;
        ch_names_[t]     = names[t];
        ch_stereo_[t]    = false;
        float pan = 0.0f;
        if (names[t].size() >= 2u && names[t].compare(names[t].size() - 2u, 2u, " L") == 0) pan = -0.55f;
        else if (names[t].size() >= 2u && names[t].compare(names[t].size() - 2u, 2u, " R") == 0) pan = 0.55f;
        ch_pan_[t]       = pan;
        ch_vca_group_[t] = -1;
        ch_mg_group_[t]  = -1;
        ch_user_mute_[t] = false;
        ch_base_fader_[t]= init_db;
        auto &tr = e_.track(t);
        tr.p.fader_db.store(init_db, std::memory_order_relaxed);
        tr.p.pan.store(pan, std::memory_order_relaxed);
        tr.p.mute.store(false, std::memory_order_relaxed);
        tr.p.solo.store(false, std::memory_order_relaxed);
        tr.input_monitor.store(true, std::memory_order_relaxed);
        tr.test_gen_mode.store(0u, std::memory_order_relaxed);
    }

    const uint16_t m_ch = master_cl_pair_ch_;
    e_.edit([n, m_ch](RoutingPlan &p) {
        for (uint32_t t = 0u; t < kMaxTracks; ++t) {
            if (t < n) {
                p.ch[t]           = ChanRoute{};
                p.ch[t].in_kind   = static_cast<uint8_t>(InKind::CrossLink);
                p.ch[t].in_ch     = static_cast<uint16_t>(t);
                p.ch[t].in_matrix = static_cast<uint8_t>(InputMatrix::Mono);
                p.ch[t].pgm       = true;
                p.ch[t].clean     = false;
                p.ch[t].stem      = 0u;
                p.ch[t].direct    = Dest{ static_cast<uint8_t>(DestKind::None), 0u };
            } else {
                p.ch[t]           = ChanRoute{};
                p.ch[t].in_kind   = static_cast<uint8_t>(InKind::None);
                p.ch[t].pgm       = false;
            }
        }
        p.bus[kBusPgm].dest = Dest{ static_cast<uint8_t>(DestKind::CrossLink), m_ch };
    });
    e_.flush_routing();

    active_ch_count_ = n;
    if (sel_ >= n) sel_ = 0u;
    project_dirty_ = true;
    st_ = e_.status();
    plan_ = e_.plan_copy();
    ++view_epoch_;
    say("Додано " + std::to_string(n) + " доріжок з ефіру CrossLink -> Main Bus 1 (CL " +
        std::to_string(m_ch + 1u) + "–" + std::to_string(m_ch + 2u) + ")");
    build();
    return n;
}

bool DawUi::start_live_audio_on_launch() {
    if (e_.running()) return true;
    refresh_audio_endpoints();
    SessionConfig saved{};
    const bool has_saved = persist_audio_pref_ && Engine::load_audio_device_pref(saved);
    if (!has_saved) {
        /* Default on first live launch: open real Windows default WASAPI Shared Duplex (never Demo mode!) */
        session_.clock        = ClockMode::AudioDevice;
        session_.use_split_io = true;
        session_.input_ep     = { io::EndpointKind::WasapiCapture, "" };
        session_.output_ep    = { io::EndpointKind::WasapiRender, "" };
        session_.device.clear();
        session_.sample_rate  = 48000u;
        session_.block        = 256u;
        session_.crosslink    = false;
        for (size_t i = 0; i < devices_.size(); ++i) {
            if (devices_[i].driver_type == "WASAPI") {
                selected_audio_dev_idx_ = i;
                break;
            }
        }
    } else {
        session_.crosslink = (session_.clock == ClockMode::PureEngine ||
                              session_.input_ep.kind == io::EndpointKind::CrossLink ||
                              session_.output_ep.kind == io::EndpointKind::CrossLink);
        if (session_.output_ep.kind == io::EndpointKind::CrossLink) {
            e_.set_bus_dest(kBusPgm, Dest{ static_cast<uint8_t>(DestKind::CrossLink), master_cl_pair_ch_ });
            e_.flush_routing();
        }
    }
    std::string er;
    if (e_.start(session_, er)) {
        const auto pl = e_.plan_copy();
        if (session_.clock == ClockMode::AudioDevice &&
            pl.ch[0].in_kind == static_cast<uint8_t>(InKind::None) &&
            pl.ch[1].in_kind == static_cast<uint8_t>(InKind::None)) {
            const uint32_t n_in = std::max<uint32_t>(2u, std::min<uint32_t>(e_.device_inputs(), 8u));
            (void)e_.patch_hw_inputs(n_in);
        }
        st_ = e_.status();
        plan_ = e_.plan_copy();
        build();
        return true;
    }
    say("Аудіо вимкнено / Пристрій зайнятий: " + er);
    st_ = e_.status();
    build();
    return false;
}

void DawUi::restart() {
    if (e_.on_air()) {
        say("Заблоковано в ON AIR");
        return;
    }
    const bool was = e_.running();
    if (was) e_.stop();
    std::string er;
    if (was && !e_.start(session_, er)) {
        say(er);
        if (session_.clock == ClockMode::AudioDevice) {
            session_.clock = ClockMode::PureEngine;
            std::string fb_er;
            (void)e_.start(session_, fb_er);
        }
    }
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
    e_.notify_manual_fader_move(t);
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
            const float sw = strip_px_width() + 10.0f;
            for (size_t k = 0; k < idxs.size(); ++k) {
                if (strips_[idxs[k]].type == type && strips_[idxs[k]].index == index) {
                    pane_scroll_[p] = std::max(0.0f, static_cast<float>(k) * sw - 40.0f);
                    pane_scroll_target_[p] = pane_scroll_[p];
                    break;
                }
            }
            break;
        }
    }
    ++view_epoch_;
    build();
}

void DawUi::add_new_channel(bool stereo) {
    if (ui_locked_) { say("UI заблоковано"); return; }
    show_types_[static_cast<size_t>(StripType::Channel)] = true;
    uint32_t chosen = kMaxTracks;
    for (uint32_t idx = 0; idx < kMaxTracks; ++idx) {
        bool exists = false;
        for (auto &it : strips_) {
            if (it.type == StripType::Channel && it.index == idx) {
                exists = true;
                if (!it.visible) { it.visible = true; it.pane = 0u; chosen = idx; break; }
                break;
            }
        }
        if (chosen < kMaxTracks) break;
        if (!exists) {
            strips_.push_back({ StripType::Channel, idx, 0u, true });
            chosen = idx;
            break;
        }
    }
    popover_ = PopoverKind::None;
    if (chosen < kMaxTracks) {
        e_.activate_track(chosen);
        ch_names_[chosen] = "Доріжка " + std::to_string(chosen + 1u);
        track_fx_[chosen].clear();
        track_sends_[chosen].clear();
        ch_mod_eq_[chosen] = false;
        ch_mod_dyn_[chosen] = false;
        ch_mod_trim_[chosen] = false;
        ch_base_fader_[chosen] = 0.0f;
        ch_user_mute_[chosen] = false;
        ch_stereo_[chosen] = stereo;
        ch_pan_[chosen] = 0.0f;
        ch_vca_group_[chosen] = -1;
        ch_mg_group_[chosen] = -1;
        if (chosen + 1u > active_ch_count_) active_ch_count_ = chosen + 1u;
        sel_ = chosen;
        project_dirty_ = true;
        plan_ = e_.plan_copy();
        sync_track_name_across_views(chosen);
        ++view_epoch_;
        say(stereo ? ("Додано чисту Стерео доріжку: " + ch_names_[chosen]) : ("Додано чисту Моно доріжку: " + ch_names_[chosen]));
        build();
    } else {
        say("Досягнуто максимум каналів");
    }
}

std::string DawUi::track_name(uint32_t idx) const {
    if (idx < kMaxTracks && !ch_names_[idx].empty()) return ch_names_[idx];
    return "Доріжка " + std::to_string(idx + 1u);
}

void DawUi::sync_track_name_across_views(uint32_t idx) {
    if (idx >= kMaxTracks) return;
    if (patch_matrix_) {
        /* Keep matrix view refreshed on next build */
    }
    if (nle_timeline_) {
        /* Timeline reads track_name() dynamically when rendering */
    }
}

void DawUi::set_track_name(uint32_t idx, const std::string &utf8_name) {
    if (idx >= kMaxTracks) return;
    std::string trimmed = utf8_name;
    while (!trimmed.empty() && (trimmed.front() == ' ' || trimmed.front() == '\t')) trimmed.erase(trimmed.begin());
    while (!trimmed.empty() && (trimmed.back() == ' ' || trimmed.back() == '\t')) trimmed.pop_back();
    ch_names_[idx] = trimmed.empty() ? ("Доріжка " + std::to_string(idx + 1u)) : trimmed;
    project_dirty_ = true;
    sync_track_name_across_views(idx);
    ++view_epoch_;
    build();
}

void DawUi::begin_rename_track(uint32_t idx) {
    if (idx >= kMaxTracks) return;
    sel_ = idx;
    rename_track_idx_ = static_cast<int32_t>(idx);
    rename_buf_ = track_name(idx);
    focus_ = "rename.ch";
    popover_ = PopoverKind::None;
    ++view_epoch_;
    say("Введіть назву доріжки (Enter — зберегти, Esc — скасувати)");
    build();
}

std::vector<std::string> DawUi::filtered_cfx_menu_names() const {
    const auto &all50 = cfx_ui_all50_plugin_names();
    if (fx_menu_cat_ == 0u) return all50;
    std::vector<std::string> out;
    out.reserve(all50.size());
    for (const auto &nm : all50) {
        if (daw::cfx::cfx_plugin_category_id(nm) == fx_menu_cat_) out.push_back(nm);
    }
    return out;
}

bool DawUi::add_track_fx_cfx(uint32_t idx, const std::string &cfx_name) {
    if (idx >= kMaxTracks || cfx_name.empty()) return false;
    if (track_fx_[idx].size() >= 16u) {
        say("Досягнуто ліміт 16 плагінів .cfx на доріжці");
        return false;
    }
    std::string err;
    auto rt_slot = e_.add_track_cfx(idx, cfx_name, err);
    if (!rt_slot) {
        say("Помилка завантаження " + cfx_name + ": " + err);
        return false;
    }
    TrackFxSlot sl{};
    sl.name = cfx_name;
    sl.bypassed = false;
    sl.rt_slot = std::move(rt_slot);
    track_fx_[idx].push_back(std::move(sl));
    project_dirty_ = true;
    ++view_epoch_;
    say("Додано плагін " + cfx_name + " на " + track_name(idx));
    build();
    return true;
}

bool DawUi::remove_track_fx(uint32_t idx, size_t slot_idx) {
    if (idx >= kMaxTracks || slot_idx >= track_fx_[idx].size()) return false;
    const std::string removed = track_fx_[idx][slot_idx].name;
    /* Close any floating window bound to this slot (or shift bound_slot indices above it) */
    cfx_windows_.erase(
        std::remove_if(cfx_windows_.begin(), cfx_windows_.end(),
                       [idx, slot_idx](const std::unique_ptr<CfxStudioWindow> &w) {
                           return w && w->bound_track == idx && w->bound_slot == slot_idx;
                       }),
        cfx_windows_.end());
    for (auto &w : cfx_windows_) {
        if (w && w->bound_track == idx && w->bound_slot > slot_idx) --w->bound_slot;
    }
    track_fx_[idx].erase(track_fx_[idx].begin() + static_cast<ptrdiff_t>(slot_idx));
    e_.remove_track_cfx(idx, slot_idx);
    project_dirty_ = true;
    ++view_epoch_;
    say("Вилучено плагін " + removed);
    build();
    return true;
}

bool DawUi::toggle_track_fx_bypass(uint32_t idx, size_t slot_idx) {
    if (idx >= kMaxTracks || slot_idx >= track_fx_[idx].size()) return false;
    auto &sl = track_fx_[idx][slot_idx];
    sl.bypassed = !sl.bypassed;
    e_.set_track_cfx_bypass(idx, slot_idx, sl.bypassed);
    for (auto &w : cfx_windows_) {
        if (w && w->bound_track == idx && w->bound_slot == slot_idx) {
            w->bypassed = sl.bypassed;
            w->layout(w->bounds.w, w->bounds.h);
        }
    }
    project_dirty_ = true;
    ++view_epoch_;
    build();
    return true;
}

bool DawUi::add_track_send(uint32_t idx, SendTargetKind kind, uint32_t bus_idx, float db, bool pre) {
    if (idx >= kMaxTracks) return false;
    for (const auto &s : track_sends_[idx]) {
        if (s.kind == kind && s.bus_idx == bus_idx) {
            say("Посил " + send_slot_label(s) + " вже додано");
            return false;
        }
    }
    TrackSendSlot sl{};
    sl.kind = kind;
    sl.bus_idx = bus_idx;
    sl.pre_fader = pre;
    sl.level_db = std::clamp(db, -60.0f, 12.0f);
    track_sends_[idx].push_back(sl);

    if (kind == SendTargetKind::Aux || kind == SendTargetKind::Iem) {
        const uint32_t a = bus_idx % kAux;
        e_.track(idx).aux_db[a].store(sl.level_db, std::memory_order_relaxed);
        e_.set_aux(idx, a, true, pre);
    } else if (kind == SendTargetKind::MixMinus) {
        e_.set_nm1(idx, static_cast<uint8_t>((bus_idx % kMixMinus) + 1u));
    } else if (kind == SendTargetKind::Stem) {
        e_.set_stem(idx, static_cast<uint8_t>((bus_idx % kStems) + 1u));
    }
    e_.flush_routing();
    plan_ = e_.plan_copy();
    project_dirty_ = true;
    ++view_epoch_;
    say("Додано посил " + send_slot_label(sl) + " на " + track_name(idx));
    build();
    return true;
}

bool DawUi::remove_track_send(uint32_t idx, size_t slot_idx) {
    if (idx >= kMaxTracks || slot_idx >= track_sends_[idx].size()) return false;
    const TrackSendSlot old = track_sends_[idx][slot_idx];
    track_sends_[idx].erase(track_sends_[idx].begin() + static_cast<ptrdiff_t>(slot_idx));

    if (old.kind == SendTargetKind::Aux || old.kind == SendTargetKind::Iem) {
        const uint32_t a = old.bus_idx % kAux;
        bool still_used = false;
        for (const auto &s : track_sends_[idx]) {
            if ((s.kind == SendTargetKind::Aux || s.kind == SendTargetKind::Iem) && (s.bus_idx % kAux) == a) {
                still_used = true; break;
            }
        }
        if (!still_used) {
            e_.track(idx).aux_db[a].store(-60.0f, std::memory_order_relaxed);
            e_.set_aux(idx, a, false, false);
        }
    } else if (old.kind == SendTargetKind::MixMinus) {
        uint8_t next_nm1 = 0u;
        for (const auto &s : track_sends_[idx]) {
            if (s.kind == SendTargetKind::MixMinus) { next_nm1 = static_cast<uint8_t>((s.bus_idx % kMixMinus) + 1u); break; }
        }
        e_.set_nm1(idx, next_nm1);
    } else if (old.kind == SendTargetKind::Stem) {
        uint8_t next_stem = 0u;
        for (const auto &s : track_sends_[idx]) {
            if (s.kind == SendTargetKind::Stem) { next_stem = static_cast<uint8_t>((s.bus_idx % kStems) + 1u); break; }
        }
        e_.set_stem(idx, next_stem);
    }
    e_.flush_routing();
    plan_ = e_.plan_copy();
    project_dirty_ = true;
    ++view_epoch_;
    say("Вилучено посил " + send_slot_label(old));
    build();
    return true;
}

void DawUi::adjust_track_send_db(uint32_t idx, size_t slot_idx, float delta_db) {
    if (idx >= kMaxTracks || slot_idx >= track_sends_[idx].size()) return;
    auto &sl = track_sends_[idx][slot_idx];
    sl.level_db = std::clamp(sl.level_db + delta_db, -60.0f, 12.0f);
    if (sl.kind == SendTargetKind::Aux || sl.kind == SendTargetKind::Iem) {
        e_.track(idx).aux_db[sl.bus_idx % kAux].store(sl.level_db, std::memory_order_relaxed);
    }
    e_.touch();
    project_dirty_ = true;
    ++view_epoch_;
    build();
}

void DawUi::toggle_track_send_pre(uint32_t idx, size_t slot_idx) {
    if (idx >= kMaxTracks || slot_idx >= track_sends_[idx].size()) return;
    auto &sl = track_sends_[idx][slot_idx];
    sl.pre_fader = !sl.pre_fader;
    if (sl.kind == SendTargetKind::Aux || sl.kind == SendTargetKind::Iem) {
        e_.set_aux(idx, sl.bus_idx % kAux, true, sl.pre_fader);
        e_.flush_routing();
        plan_ = e_.plan_copy();
    }
    project_dirty_ = true;
    ++view_epoch_;
    build();
}

void DawUi::reset_track_to_empty(uint32_t idx) {
    if (idx >= kMaxTracks) return;
    track_fx_[idx].clear();
    track_sends_[idx].clear();
    ch_mod_eq_[idx] = false;
    ch_mod_dyn_[idx] = false;
    ch_mod_trim_[idx] = false;
    ch_base_fader_[idx] = 0.0f;
    ch_pan_[idx] = 0.0f;
    ch_user_mute_[idx] = false;
    ch_vca_group_[idx] = -1;
    ch_mg_group_[idx] = -1;
    ch_names_[idx] = "Доріжка " + std::to_string(idx + 1u);
    e_.activate_track(idx);
    plan_ = e_.plan_copy();
    project_dirty_ = true;
    ++view_epoch_;
    say("Канал скинуто до чистого стану: " + ch_names_[idx]);
    build();
}

void DawUi::add_new_strip(StripType type) {
    if (type == StripType::Channel) { add_new_channel(false); return; }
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
            if (type == StripType::Channel && index < kMaxTracks) {
                e_.deactivate_track(index);
                meters_[index] = 0.0f;
                peaks_[index] = 0.0f;
                const auto vis = visible_tracks();
                if (vis.empty()) {
                    sel_ = 0u;
                    master_m_[0] = master_m_[1] = 0.0f;
                    for (uint32_t b = 0; b < kBusCount; ++b) {
                        bus_m_[b][0] = bus_m_[b][1] = 0.0f;
                        bus_pk_[b][0] = bus_pk_[b][1] = 0.0f;
                    }
                } else if (sel_ == index) {
                    sel_ = vis.front();
                }
            }
            plan_ = e_.plan_copy();
            ++view_epoch_;
            build();
            return;
        }
    }
}

void DawUi::tick() {
    lv_diag_ui_heartbeat();
    e_.flush_routing();
    e_.poll_tally_arb_lipsync();
    e_.poll_tally_arb_afv();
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
    pulse_phase_ += 0.08f;
    if (pulse_phase_ > 6.283185f) pulse_phase_ -= 6.283185f;

    /* Smooth 60 FPS hover, active-state, sliding-tab-pill, overlay & inertial scroll animations */
    for (auto it = anim_hover_.begin(); it != anim_hover_.end(); ) {
        const float tgt = (it->first == hover_id_) ? 1.0f : 0.0f;
        it->second += (tgt - it->second) * 0.26f;
        if (tgt == 0.0f && it->second < 0.01f) it = anim_hover_.erase(it);
        else ++it;
    }
    if (!hover_id_.empty() && anim_hover_.find(hover_id_) == anim_hover_.end()) {
        anim_hover_[hover_id_] = 0.26f;
    }
    for (const auto &k : controls_) {
        const float tgt = (k.active && k.active()) ? 1.0f : 0.0f;
        auto it = anim_active_.find(k.id);
        if (it == anim_active_.end()) {
            if (tgt > 0.5f) anim_active_[k.id] = 1.0f;
        } else {
            it->second += (tgt - it->second) * 0.24f;
            if (tgt == 0.0f && it->second < 0.01f) anim_active_.erase(it);
        }
        if (k.id.rfind("nav.", 0) == 0 && tgt > 0.5f) {
            if (tab_pill_w_ < 1.0f) { tab_pill_x_ = k.rect.x; tab_pill_w_ = k.rect.w; }
            else {
                tab_pill_x_ += (k.rect.x - tab_pill_x_) * 0.28f;
                tab_pill_w_ += (k.rect.w - tab_pill_w_) * 0.28f;
            }
        }
    }
    const bool ov_open = (popover_ != PopoverKind::None || modal_ != ModalKind::None);
    overlay_anim_ += ((ov_open ? 1.0f : 0.0f) - overlay_anim_) * 0.28f;
    for (size_t p = 0; p < 4u; ++p) {
        const float diff = pane_scroll_target_[p] - pane_scroll_[p];
        if (std::fabs(diff) > 0.35f) pane_scroll_[p] += diff * 0.30f;
        else pane_scroll_[p] = pane_scroll_target_[p];
    }

    for (auto &rp : ripples_) rp.life -= 0.06f;
    ripples_.erase(std::remove_if(ripples_.begin(), ripples_.end(),
                                  [](const UiRipple &r) { return r.life <= 0.0f; }),
                   ripples_.end());

    /* Sync 60 FPS live RT telemetry into all open ChronoFX Studio plugin windows */
    e_.reclaim_retired_cfx_chains();
    for (auto &w : cfx_windows_) {
        if (!w) continue;
        if (auto sl = e_.get_track_cfx(w->bound_track, w->bound_slot)) {
            float rta16[16]{};
            for (int b = 0; b < 16; ++b) rta16[b] = sl->rta_bins[static_cast<size_t>(b)].load(std::memory_order_relaxed);
            w->sync_telemetry_from_rt(
                sl->in_peak_l.load(std::memory_order_relaxed),
                sl->in_peak_r.load(std::memory_order_relaxed),
                sl->out_peak_l.load(std::memory_order_relaxed),
                sl->out_peak_r.load(std::memory_order_relaxed),
                sl->gr_db.load(std::memory_order_relaxed),
                sl->cpu_ns.load(std::memory_order_relaxed),
                rta16);
        }
        w->update_telemetry(1.0f / 60.0f, &e_.cfx_host().cross_track_bus());
    }
    /* Periodic 0.5s CrossLink SHM live channel-count & CSPL2 track-name probe (0 RT overhead, 0 syscalls in build()) */
    if ((cl_probe_tick_div_++ % 30u) == 0u) {
        std::array<std::string, kMaxTracks> live_names{};
        const bool want_names = (session_.clock == ClockMode::PureEngine && session_.crosslink);
        const uint32_t det = detect_crosslink_air_channels(want_names ? &live_names : nullptr);
        cached_cl_air_ch_ = det;
        if (want_names && det > 0u) {
            for (uint32_t t = 0u; t < std::min<uint32_t>(active_ch_count_, det); ++t) {
                if (plan_.ch[t].in_kind == static_cast<uint8_t>(InKind::CrossLink)) {
                    const std::string gen_nm = "Кан " + std::to_string(t + 1u);
                    if ((ch_names_[t].empty() || ch_names_[t] == gen_nm) &&
                        !live_names[t].empty() && live_names[t] != gen_nm) {
                        ch_names_[t] = live_names[t];
                    }
                }
            }
        }
    }
    /* Debounced 3-second background auto-save of last_session (UI thread only, 0 RT overhead) */
    if (session_persistence_enabled_) {
        if (view_epoch_ != last_autosave_epoch_) {
            last_autosave_epoch_ = view_epoch_;
            session_autosave_countdown_ = 180;
        } else if (session_autosave_countdown_ > 0 && --session_autosave_countdown_ == 0) {
            std::string serr;
            (void)save_last_session(serr);
        }
    }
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
    case StripWidth::Compact: return 154.0f;
    case StripWidth::Wide:    return 212.0f;
    default:                  return 186.0f;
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
        if (is_renaming_track(it.index)) return rename_buf_ + "|";
        if (it.index < kMaxTracks && st_.tandem.ch_names[it.index][0] != '\0')
            return std::string(st_.tandem.ch_names[it.index]);
        return track_name(it.index);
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
    pan_zones_.clear();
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
    const bool ultra_compact = (w_ < 880.0f);
    const bool roomy = (w_ >= 1380.0f);

    /* Visible File / Project menu button next to CrossLink [DAW] badge */
    const float file_x = ultra_compact ? 44.0f : 150.0f;
    const float file_w = ultra_compact ? 56.0f : 60.0f;
    add("menu.file", "Файл ▾", Kind::Button, { file_x, 9.0f, file_w, 28.0f },
        [this] {
            popover_ = (popover_ == PopoverKind::FileMenu || popover_ == PopoverKind::RecentProjects || popover_ == PopoverKind::ConfirmNew)
                ? PopoverKind::None : PopoverKind::FileMenu;
            ++view_epoch_;
            build();
        },
        [this] { return popover_ == PopoverKind::FileMenu || popover_ == PopoverKind::RecentProjects || popover_ == PopoverKind::ConfirmNew; },
        P.blue, 7.0f);

    /* Center segmented capsule: Пульт | Монтаж | Канал і FX | Автомікс | Мастер | Запис | IEM | Матриця */
    struct NavItem { const char *id; const char *lbl; View v; float w; };
    const NavItem navs[8] = {
        { "nav.mixer",   "Пульт",      View::Mixer,     ultra_compact ? 38.0f : (compact ? 44.0f : 48.0f) },
        { "nav.arrange", "Монтаж",     View::Arrange,   ultra_compact ? 44.0f : (compact ? 48.0f : 54.0f) },
        { "nav.dsp",     "Канал і FX", View::Dsp,       ultra_compact ? 54.0f : (compact ? 60.0f : 66.0f) },
        { "nav.automix", "Автомікс",   View::Automix,   ultra_compact ? 48.0f : (compact ? 52.0f : 58.0f) },
        { "nav.master",  "Мастер",     View::Mastering, ultra_compact ? 44.0f : (compact ? 48.0f : 52.0f) },
        { "nav.system",  "Запис",      View::System,    ultra_compact ? 40.0f : (compact ? 44.0f : 48.0f) },
        { "nav.iem",     "IEM",        View::MobileIem, ultra_compact ? 30.0f : (compact ? 34.0f : 36.0f) },
        { "nav.matrix",  "Матриця",    View::Matrix,    ultra_compact ? 46.0f : (compact ? 52.0f : 56.0f) },
    };
    float nx = ultra_compact ? 106.0f : 216.0f;
    for (const auto &ni : navs) {
        const View tv = ni.v;
        add(ni.id, ni.lbl, Kind::Segment, { nx + 3.0f, 10.0f, ni.w, 26.0f },
            [this, tv] { set_view(tv); },
            [this, tv] { return view_ == tv; }, { 0, 0, 0, 0 }, 7.0f);
        nx += ni.w + 2.0f;
    }
    const float nav_end = nx + 6.0f;
    topbar_nav_end_x_ = nav_end;

    float rx = w_ - 10.0f;

    rx -= 26.0f;
    add("menu.overflow", "", Kind::Button, { rx, 9.0f, 26.0f, 28.0f },
        [this] { popover_ = (popover_ == PopoverKind::Overflow ? PopoverKind::None : PopoverKind::Overflow); ++view_epoch_; build(); },
        [this] { return popover_ == PopoverKind::Overflow; }, { 0, 0, 0, 0 }, 7.0f);
    controls_.back().icon = Icon::Dots;
    rx -= 4.0f;

    rx -= 26.0f;
    add("theme.toggle", "", Kind::Button, { rx, 9.0f, 26.0f, 28.0f },
        [this] { dark_theme_ = !dark_theme_; ++view_epoch_; build(); },
        [this] { return !dark_theme_; }, { 0, 0, 0, 0 }, 7.0f);
    controls_.back().icon = dark_theme_ ? Icon::Moon : Icon::Sun;
    rx -= 4.0f;

    /* Scale capsule: - 100% + (always available whenever topbar width permits so user can always zoom back out!) */
    const float sc_w = 76.0f;
    if (rx - sc_w - (st_.on_air ? 114.0f : 56.0f) > nav_end + 4.0f) {
        rx -= sc_w;
        add("scale.minus", "−", Kind::Button, { rx, 9.0f, 18.0f, 28.0f },
            [this] { set_scale(ui_scale_ - 0.05f); }, nullptr, { 0, 0, 0, 0 }, 6.0f);
        add("scale.reset", f1("%.0f%%", ui_scale_ * 100.0), Kind::Button, { rx + 18.0f, 9.0f, 40.0f, 28.0f },
            [this] { set_scale(1.0f); }, nullptr, { 0, 0, 0, 0 }, 4.0f);
        add("scale.plus", "+", Kind::Button, { rx + 58.0f, 9.0f, 18.0f, 28.0f },
            [this] { set_scale(ui_scale_ + 0.05f); }, nullptr, { 0, 0, 0, 0 }, 6.0f);
        rx -= 4.0f;
    }

    /* Ефір / ON AIR */
    const float oa_w = st_.on_air ? 108.0f : 52.0f;
    if (rx - oa_w > nav_end + 2.0f) {
        rx -= oa_w;
        add("onair", st_.on_air ? ("● ЕФІР " + hms(st_.on_air_sec)) : "Ефір", st_.on_air ? Kind::Danger : Kind::Button,
            { rx, 9.0f, oa_w, 28.0f },
            [this] {
                e_.set_on_air(!e_.on_air());
                say(e_.on_air() ? "ON AIR АКТИВНИЙ: руйнівні дії заблоковано" : "ON AIR вимкнено");
                st_ = e_.status();
                build();
            },
            [this] { return st_.on_air; }, P.red, 7.0f);
        rx -= 4.0f;
    }

    auto add_util_pills = [&]() {
        const float lk_w = compact ? 72.0f : 82.0f;
        if (rx - lk_w > nav_end + 4.0f) {
            rx -= lk_w;
            add("ui.lock", ui_locked_ ? "Блоковано" : "Блок. макет", Kind::Toggle, { rx, 9.0f, lk_w, 28.0f },
                [this] {
                    ui_locked_ = !ui_locked_;
                    popover_ = PopoverKind::None;
                    ++view_epoch_;
                    say(ui_locked_ ? "Макет заблоковано (перетягування вимкнено)" : "Макет розблоковано");
                    build();
                },
                [this] { return ui_locked_; }, P.amber, 7.0f);
            controls_.back().icon = ui_locked_ ? Icon::Lock : Icon::Unlock;
            rx -= 4.0f;
        }

        const float det_w = compact ? 58.0f : 64.0f;
        if (rx - det_w > nav_end + 4.0f) {
            rx -= det_w;
            add("win.detach", "Вікно", Kind::Button, { rx, 9.0f, det_w, 28.0f },
                [this] {
                    ++detach_clicks_;
                    ++view_epoch_;
                    if (detach_handler_) detach_handler_(view_);
                    say("Відкрито окреме вікно для іншого монітора");
                    build();
                },
                nullptr, P.blue, 7.0f);
            controls_.back().icon = Icon::Detach;
            rx -= 4.0f;
        }

        const float vsc_w = 48.0f;
        if (rx - vsc_w > nav_end + 4.0f) {
            rx -= vsc_w;
            add("vsc.toggle", st_.vsc_channels > 0u ? "● VSC" : "VSC", Kind::Chip, { rx, 9.0f, vsc_w, 28.0f },
                [this] {
                    const bool want = (e_.vsc_count() == 0u);
                    if (!e_.set_vsc_all(want)) say("VSC заблоковано в ON AIR");
                    else { st_ = e_.status(); plan_ = e_.plan_copy(); build(); }
                },
                [this] { return st_.vsc_channels > 0u; }, st_.vsc_channels > 0u ? P.blue : P.border, 7.0f);
            rx -= 4.0f;
        }
    };

    if (roomy) add_util_pills();

    /* Clickable Live Audio Interface Selector Pill + Master CrossLink Pair + 1-Click Auto CrossLink Tracks */
    auto utf8_trunc = [](const std::string &s, size_t max_cp) -> std::string {
        size_t cp = 0u, i = 0u;
        while (i < s.size() && cp < max_cp) {
            const unsigned char c = static_cast<unsigned char>(s[i]);
            i += (c < 0x80u) ? 1u : ((c & 0xE0u) == 0xC0u ? 2u : ((c & 0xF0u) == 0xE0u ? 3u : 4u));
            ++cp;
        }
        return (i < s.size()) ? (s.substr(0u, i) + "…") : s;
    };
    auto short_ep = [&](const io::EndpointConfig &ep, bool is_in) -> std::string {
        switch (ep.kind) {
        case io::EndpointKind::Disabled: return "Вимк.";
        case io::EndpointKind::CrossLink: return "CrossLink";
        case io::EndpointKind::WasapiLoopback:
            return ep.id.empty() ? "Loopback" : ("Loopback: " + utf8_trunc(ep.id, 8u));
        case io::EndpointKind::Asio:
            return "ASIO " + utf8_trunc(ep.id.empty() ? "Driver" : ep.id, 8u);
        case io::EndpointKind::WasapiCapture:
        case io::EndpointKind::WasapiRender: {
            std::string n = ep.id;
            if (n.empty()) n = is_in ? e_.device_input_describe() : e_.device_output_describe();
            if (n.rfind("Loopback: ", 0) == 0) n = "Loopback";
            if (n.empty() || n == "немає пристрою") n = "WASAPI";
            return utf8_trunc(n, 8u);
        }
        }
        return "WASAPI";
    };

    const float aud_w = compact ? 148.0f : 172.0f;
    if (rx - aud_w > nav_end + 4.0f) {
        rx -= aud_w;
        std::string albl;
        if (!st_.running) {
            albl = "○ Аудіо вимкнено ▾";
        } else if (session_.clock == ClockMode::PureEngine) {
            albl = "● CrossLink (256×256) ▾";
        } else if (e_.audio_device_is_asio() && !e_.audio_device_is_split_duplex()) {
            const std::string dn = session_.use_split_io ? session_.output_ep.id
                                 : (session_.device.rfind("ASIO:", 0) == 0 ? session_.device.substr(5) : session_.device);
            albl = "● ASIO: " + utf8_trunc(dn.empty() ? "Driver" : dn, 11u) + " ▾";
        } else if (session_.use_split_io) {
            albl = "● Вх: " + short_ep(session_.input_ep, true) + " · Вих: " + short_ep(session_.output_ep, false) + " ▾";
        } else if (e_.audio_device_is_loopback() || session_.device.rfind("WASAPI_LOOPBACK", 0) == 0) {
            albl = "● Loopback (Звук ПК) ▾";
        } else {
            std::string dn = session_.device;
            if (dn.empty()) dn = e_.device_output_describe();
            if (dn.empty() || dn == "немає пристрою") dn = "Системний";
            albl = "● WASAPI: " + utf8_trunc(dn, 11u) + " ▾";
        }
        add("audio.menu", albl, Kind::Chip, { rx, 9.0f, aud_w, 28.0f },
            [this] {
                if (popover_ != PopoverKind::AudioMenu) {
                    refresh_audio_endpoints();
                    popover_ = PopoverKind::AudioMenu;
                } else {
                    popover_ = PopoverKind::None;
                }
                ++view_epoch_;
                build();
            },
            [this] { return popover_ == PopoverKind::AudioMenu || st_.running; },
            st_.running ? ((session_.clock == ClockMode::PureEngine || e_.audio_device_is_asio()) ? P.cyan : P.green) : P.amber, 7.0f);
        rx -= 4.0f;
    }

    /* Selector: Майстер-вихід: Канали CrossLink [ 1–2 ▾ ] (right next to audio device in topbar!) */
    const auto &pgm_dest = plan_.bus[kBusPgm].dest;
    const bool pgm_is_cl = (pgm_dest.kind == static_cast<uint8_t>(DestKind::CrossLink));
    const uint16_t pgm_ch = pgm_dest.ch;
    const std::string pair_txt = std::to_string(pgm_ch + 1u) + "–" + std::to_string(pgm_ch + 2u);
    const float mout_w = compact ? 128.0f : 162.0f;
    if (rx - mout_w > nav_end + 4.0f) {
        rx -= mout_w;
        const std::string mlbl = (pgm_is_cl ? "Майстер: CL " : "Майстер: HW ") + pair_txt + " ▾";
        const float anchor_x = rx;
        add("topbar.master_out", mlbl, Kind::Chip, { rx, 9.0f, mout_w, 28.0f },
            [this, anchor_x] {
                if (popover_ == PopoverKind::MasterOutMenu) {
                    popover_ = PopoverKind::None;
                } else {
                    popover_ = PopoverKind::MasterOutMenu;
                    master_out_anchor_x_ = anchor_x;
                    const size_t pair_idx = std::min<size_t>(master_cl_pair_ch_ / 2u, 127u);
                    master_out_scroll_ = (pair_idx > 3u) ? std::min<size_t>(pair_idx - 3u, 120u) : 0u;
                }
                ++view_epoch_;
                build();
            },
            [this, pgm_is_cl] { return popover_ == PopoverKind::MasterOutMenu || pgm_is_cl; },
            pgm_is_cl ? P.cyan : P.green, 7.0f);
        rx -= 4.0f;
    }

    /* 1-Click Button: + Доріжки з ефіру CrossLink (авто N каналів) */
    const float cl_trk_w = compact ? 132.0f : 178.0f;
    if (rx - cl_trk_w > nav_end + 4.0f) {
        rx -= cl_trk_w;
        const std::string cnt_sfx = (cached_cl_air_ch_ > 0u)
            ? (" (" + std::to_string(cached_cl_air_ch_) + ")")
            : std::string(" (авто)");
        const std::string ctlbl = compact
            ? ("+ Доріжки CL" + cnt_sfx)
            : ("+ Доріжки з ефіру CL" + cnt_sfx);
        add("topbar.cl_tracks", ctlbl, Kind::Primary, { rx, 9.0f, cl_trk_w, 28.0f },
            [this] { (void)import_tracks_from_crosslink_air(); },
            nullptr, P.blue, 7.0f);
        rx -= 4.0f;
    }

    if (!roomy) add_util_pills();

    /* CUE pill (when active) */
    if (st_.cue_active && rx - 58.0f > nav_end) {
        rx -= 58.0f;
        add("cue.clear", "● CUE", Kind::Toggle, { rx, 9.0f, 58.0f, 28.0f },
            [this] { e_.clear_cue(); st_ = e_.status(); build(); },
            [this] { return st_.cue_active; }, P.amber, 7.0f);
        rx -= 4.0f;
    }
    topbar_right_start_x_ = rx;
}

float DawUi::strip_upper_height(const StripItem &it, bool compact_v) const {
    const float row_step = compact_v ? 18.0f : 27.0f;
    const float sec_hdr_h = compact_v ? 15.0f : 22.0f;
    const bool is_ch = (it.type == StripType::Channel);
    const bool show_eq_curve = is_ch && !compact_v && (ch_mod_eq_[it.index] || e_.track(it.index).p.eq_on.load());
    const bool show_trim = is_ch && (strip_show_trim_ || ch_mod_trim_[it.index]);
    const size_t fx_rows = is_ch ? std::clamp<size_t>(track_fx_[it.index].size(), 1u, 4u) : 2u;
    const size_t snd_rows = is_ch ? std::clamp<size_t>(track_sends_[it.index].size(), 1u, 4u) : 0u;

    if (compact_v) {
        float h = is_ch ? 58.0f : 42.0f;
        if (show_trim) h += 19.0f;
        if (strip_show_plugins_) h += sec_hdr_h + static_cast<float>(fx_rows) * row_step + 2.0f;
        if (strip_show_sends_ && is_ch) h += sec_hdr_h + static_cast<float>(snd_rows) * row_step + 2.0f;
        if (strip_show_routing_) {
            if (is_ch) h += (sec_hdr_h + 19.0f) + (sec_hdr_h + 20.0f);
            else h += sec_hdr_h + 20.0f;
        }
        if (is_ch) h += 18.0f;
        return h;
    }
    float h = 72.0f; /* spacious header: accent + #01/ST + bold title + IN/MON */
    if (show_eq_curve) h += 44.0f; /* Mini EQ Curve preview + 10px gap */
    if (show_trim) h += 30.0f;
    if (strip_show_plugins_) h += sec_hdr_h + static_cast<float>(fx_rows) * row_step + 6.0f;
    if (strip_show_sends_ && is_ch) h += sec_hdr_h + static_cast<float>(snd_rows) * row_step + 6.0f;
    if (strip_show_routing_) {
        if (is_ch) h += (sec_hdr_h + 31.0f) + (sec_hdr_h + 33.0f); /* ГРУПИ + ВИХІД */
        else h += sec_hdr_h + 33.0f; /* ВИХІД */
    }
    if (is_ch) h += 36.0f; /* Clean spacious Pan / Stereo Balance bay */
    return h;
}

float DawUi::pane_synced_fader_top(const std::vector<size_t> &idxs, float strip_y, bool compact_v) const {
    float max_h = compact_v ? 42.0f : 64.0f;
    for (size_t idx : idxs) {
        if (idx < strips_.size()) max_h = std::max(max_h, strip_upper_height(strips_[idx], compact_v));
    }
    return strip_y + max_h;
}

void DawUi::build_mixer_view() {
    const Palette &P = palette(dark_theme_);
    const float sub_y = kTopBarH + 4.0f;
    build_mixer_subbar(sub_y);

    float cur_y = sub_y + kSubBarH + 6.0f;

    /* Horizontal Meter Bridge (32/64) with draggable bottom splitter */
    bridge_split_rect_ = { 0, 0, 0, 0 };
    if (p5_bridge_open_ && h_ >= 640.0f) {
        const float mb_h = std::clamp(bridge_h_, 58.0f, 136.0f);
        meter_bridge_rect_ = { 12.0f, cur_y, w_ - 24.0f, mb_h };
        float bx = meter_bridge_rect_.x + meter_bridge_rect_.w - 8.0f;
        bx -= 66.0f;
        add("p5.bridge.clr", "Скинути", Kind::Button, { bx, cur_y + 4.0f, 66.0f, 20.0f },
            [this] { e_.meter_bridge().clear_all_clips_and_peaks(); ++p5_clip_clears_; ++view_epoch_; build(); },
            nullptr, P.red, 5.0f);
        bx -= 4.0f;
        bx -= 104.0f;
        add("p2.cr.bin", "3D Ambisonics", Kind::Toggle, { bx, cur_y + 4.0f, 104.0f, 20.0f },
            [this] {
                p2_cr_bin_ = !p2_cr_bin_;
                auto cfg = e_.solo_monitor().cr_config();
                cfg.binaural_hrtf = p2_cr_bin_;
                e_.solo_monitor().set_cr_config(cfg);
                ++view_epoch_; build();
            },
            [this] { return p2_cr_bin_; }, P.purple, 5.0f);
        bx -= 4.0f;
        bx -= 94.0f;
        add("p5.bridge.tap", p5_bridge_pre_ ? "До фейдера" : "Після фейдера", Kind::Toggle, { bx, cur_y + 4.0f, 94.0f, 20.0f },
            [this] {
                p5_bridge_pre_ = !p5_bridge_pre_;
                auto cfg = e_.meter_bridge().config();
                cfg.tap_mode = p5_bridge_pre_ ? dsp::MeterTapMode::PreFader : dsp::MeterTapMode::PostFader;
                e_.meter_bridge().set_config(cfg);
                ++view_epoch_; build();
            },
            [this] { return p5_bridge_pre_; }, P.amber, 5.0f);
        bridge_split_rect_ = { 12.0f, cur_y + mb_h, w_ - 24.0f, 8.0f };
        cur_y += mb_h + 8.0f;
    } else {
        meter_bridge_rect_ = { 0, 0, 0, 0 };
    }

    const float stage_y = cur_y;
    const bool any_bottom_dock = panel_dock_dsp_ || panel_dock_r128_ || panel_dock_fx_ || panel_dock_rec_;
    const float bottom_h = any_bottom_dock ? 112.0f : 0.0f;
    const bool stack_master = (w_ <= 980.0f);
    const float master_w = (panel_master_dock_ && !stack_master) ? std::clamp(master_w_, 248.0f, 420.0f) : 0.0f;
    const float master_bot_h = (panel_master_dock_ && stack_master) ? 180.0f : 0.0f;

    const float total_h = std::max(260.0f, h_ - stage_y - 10.0f - bottom_h - master_bot_h - (any_bottom_dock ? 8.0f : 0.0f));
    const float total_w = w_ - 24.0f - (master_w > 0.0f ? master_w + 10.0f : 0.0f);
    master_split_rect_ = (master_w > 0.0f) ? Rect{ 12.0f + total_w, stage_y, 10.0f, total_h } : Rect{ 0, 0, 0, 0 };

    /* Mixer Panel Header Bar (Spacious 40px height, 6px gaps) */
    const float mh_h = 40.0f;
    mixer_header_rect_ = { 12.0f, stage_y, total_w, mh_h };
    {
        float x = mixer_header_rect_.x + 178.0f;
        const float y = mixer_header_rect_.y + 7.0f;
        if (!ui_locked_) {
            add("add.ch.quick", "+ Моно", Kind::Button, { x, y, 60.0f, 26.0f },
                [this] { add_new_channel(false); }, nullptr, P.text_secondary, 6.0f);
            x += 66.0f;
            add("add.ch.st.quick", "+ Стерео", Kind::Button, { x, y, 72.0f, 26.0f },
                [this] { add_new_channel(true); }, nullptr, P.cyan, 6.0f);
            x += 78.0f;
            add("menu.add", "+ Доріжка", Kind::Primary, { x, y, 80.0f, 26.0f },
                [this] { popover_ = (popover_ == PopoverKind::AddStrip ? PopoverKind::None : PopoverKind::AddStrip); ++view_epoch_; build(); },
                [this] { return popover_ == PopoverKind::AddStrip; }, { 0, 0, 0, 0 }, 6.0f);
            x += 90.0f;
        }
        struct FilterSpec { const char *id; const char *lbl; StripType t; Color col; float w; };
        const FilterSpec filters[7] = {
            { "filter.ch",   "Канали", StripType::Channel,  P.blue,   62.0f },
            { "filter.stem", "Групи",  StripType::Stem,     P.green,  56.0f },
            { "filter.dca",  "DCA",    StripType::Dca,      P.purple, 42.0f },
            { "filter.vca",  "VCA",    StripType::Vca,      P.cyan,   42.0f },
            { "filter.aux",  "Aux",    StripType::Aux,      P.amber,  40.0f },
            { "filter.ret",  "FX",     StripType::Return,   P.pink,   36.0f },
            { "filter.mm",   "N-1",    StripType::MixMinus, P.blue,   38.0f },
        };
        for (const auto &f : filters) {
            if (x + f.w > mixer_header_rect_.x + mixer_header_rect_.w - 188.0f) break;
            const StripType st = f.t;
            add(f.id, f.lbl, Kind::Chip, { x, y, f.w, 26.0f },
                [this, st] { show_types_[static_cast<size_t>(st)] = !show_types_[static_cast<size_t>(st)]; ++view_epoch_; build(); },
                [this, st] { return show_types_[static_cast<size_t>(st)]; }, f.col, 6.0f);
            x += f.w + 5.0f;
        }
        float rx = mixer_header_rect_.x + mixer_header_rect_.w - 8.0f;
        const float mgw = 38.0f;
        if (rx - (mgw * 4.0f + 18.0f) > x + 76.0f) {
            rx -= mgw * 4.0f + 12.0f;
            for (uint32_t m = 0; m < kMuteGroups; ++m) {
                add("mg." + std::to_string(m), "Гр." + std::to_string(m + 1u), Kind::Toggle,
                    { rx + m * (mgw + 4.0f), y, mgw, 26.0f },
                    [this, m] { toggle_mute_group(m); build(); },
                    [this, m] { return mg_active_[m]; }, P.red, 5.0f);
            }
            rx -= 8.0f;
        }
        if (!ui_locked_ && rx - 86.0f > x) {
            rx -= 40.0f;
            add("p1.spill", "Spill", Kind::Toggle, { rx, y, 40.0f, 26.0f },
                [this] { p1_spill_ = !p1_spill_; e_.bus_graph().set_spill(p1_spill_, 0u); ++view_epoch_; build(); },
                [this] { return p1_spill_; }, P.cyan, 5.0f);
            rx -= 45.0f;
            add("p1.flip", "Flip", Kind::Toggle, { rx, y, 40.0f, 26.0f },
                [this] { p1_flip_ = !p1_flip_; e_.bus_graph().set_fader_flip(p1_flip_, 0u); ++view_epoch_; build(); },
                [this] { return p1_flip_; }, P.amber, 5.0f);
        }
    }

    const Rect grid_r{ 12.0f, stage_y + mh_h + 6.0f, total_w, total_h - mh_h - 6.0f };
    mixer_stage_rect_ = grid_r;

    compute_pane_rects(grid_r, pane_rects_, splitters_);

    const float sw = strip_px_width();
    for (size_t p = 0; p < pane_rects_.size(); ++p) {
        const Rect &pr = pane_rects_[p];
        const auto idxs = pane_strip_indices(static_cast<uint8_t>(p));
        const float content_w = static_cast<float>(idxs.size()) * (sw + 10.0f) + 16.0f;
        const float max_scroll = std::max(0.0f, content_w - pr.w);
        pane_scroll_target_[p] = std::clamp(pane_scroll_target_[p], 0.0f, max_scroll);
        pane_scroll_[p] = std::clamp(pane_scroll_[p], 0.0f, max_scroll);

        const float sb_h = (max_scroll > 2.0f) ? 12.0f : 0.0f;
        pane_scrollbar_rects_[p] = (max_scroll > 2.0f) ? Rect{ pr.x + 10.0f, pr.y + pr.h - 11.0f, pr.w - 20.0f, 8.0f } : Rect{ 0, 0, 0, 0 };
        const float header_h = (pane_rects_.size() > 1u) ? 22.0f : 6.0f;
        const Rect clip_r{ pr.x + 6.0f, pr.y + header_h, pr.w - 12.0f, pr.h - header_h - 6.0f - sb_h };
        const float fader_top_y = pane_synced_fader_top(idxs, clip_r.y + 2.0f, (clip_r.h - 4.0f) < 540.0f);
        for (size_t k = 0; k < idxs.size(); ++k) {
            const float sx = pr.x + 8.0f + static_cast<float>(k) * (sw + 10.0f) - pane_scroll_[p];
            if (sx + sw < clip_r.x - 4.0f || sx > clip_r.x + clip_r.w + 4.0f) continue; /* 60 FPS viewport culling */
            const Rect sr{ sx, clip_r.y + 2.0f, sw, clip_r.h - 4.0f };
            build_strip_controls(strips_[idxs[k]], sr, clip_r, fader_top_y);
        }
        if (p == 0u && idxs.empty() && visible_tracks().empty()) {
            const float bw_cl = 236.0f, bw = 156.0f, bw2 = 150.0f, gap = 10.0f, bh = 34.0f;
            const std::string cl_cnt_s = (cached_cl_air_ch_ > 0u)
                ? ("+ Доріжки з ефіру CrossLink (" + std::to_string(cached_cl_air_ch_) + " кан.)")
                : std::string("+ Доріжки з ефіру CrossLink (авто)");
            if (pr.w >= bw_cl + bw + bw2 + gap * 2.0f + 24.0f) {
                const float sx = pr.x + (pr.w - (bw_cl + bw + bw2 + gap * 2.0f)) * 0.5f;
                const float sy = pr.y + (pr.h - bh) * 0.5f;
                add("mixer.empty.cl_tracks", cl_cnt_s, Kind::Primary,
                    { sx, sy, bw_cl, bh },
                    [this] { (void)import_tracks_from_crosslink_air(); },
                    nullptr, P.cyan, 8.0f);
                add("mixer.empty.add_ch", "+ Додати доріжку", Kind::Button,
                    { sx + bw_cl + gap, sy, bw, bh },
                    [this] { add_new_channel(false); },
                    nullptr, P.blue, 8.0f);
                add("mixer.empty.add_bus", "+ Додати шину ▾", Kind::Button,
                    { sx + bw_cl + gap + bw + gap, sy, bw2, bh },
                    [this] { popover_ = PopoverKind::AddStrip; ++view_epoch_; build(); },
                    nullptr, P.green, 8.0f);
            } else {
                const float sx = pr.x + (pr.w - (bw + gap + bw2)) * 0.5f;
                const float sy = pr.y + (pr.h - bh) * 0.5f;
                add("mixer.empty.add_ch", "+ Додати доріжку", Kind::Primary,
                    { sx, sy - 22.0f, bw, bh },
                    [this] { add_new_channel(false); },
                    nullptr, P.blue, 8.0f);
                add("mixer.empty.add_bus", "+ Додати шину ▾", Kind::Button,
                    { sx + bw + gap, sy - 22.0f, bw2, bh },
                    [this] { popover_ = PopoverKind::AddStrip; ++view_epoch_; build(); },
                    nullptr, P.green, 8.0f);
                add("mixer.empty.cl_tracks", cl_cnt_s, Kind::Primary,
                    { pr.x + (pr.w - bw_cl) * 0.5f, sy + 20.0f, bw_cl, bh },
                    [this] { (void)import_tracks_from_crosslink_air(); },
                    nullptr, P.cyan, 8.0f);
            }
        }
    }

    if (panel_master_dock_) {
        const Rect mr = stack_master
            ? Rect{ 12.0f, stage_y + total_h + 8.0f, w_ - 24.0f, master_bot_h - 6.0f }
            : Rect{ 12.0f + total_w + 10.0f, stage_y, master_w, total_h };
        build_master_dock(mr);
    }

    if (any_bottom_dock) {
        const Rect br{ 12.0f, h_ - bottom_h - 10.0f, w_ - 24.0f, bottom_h };
        build_bottom_docks(br);
    }
}

void DawUi::build_mixer_subbar(float y) {
    /* Transport & Status Strip directly below Topbar — matching web prototype 1:1 */
    const Palette &P = palette(dark_theme_);
    float x = 12.0f;

    const bool is_play = (st_.transport == TransportState::Playing);
    add("transport.play.quick", is_play ? "■ Стоп" : "▶ Старт", Kind::Toggle, { x, y + 4.0f, 60.0f, 26.0f },
        [this] {
            if (e_.transport() == TransportState::Playing) e_.stop_transport();
            else {
                if (!e_.running()) { std::string er; (void)e_.start(session_, er); }
                (void)e_.play();
            }
            st_ = e_.status(); ++view_epoch_; build();
        },
        [this] { return st_.transport == TransportState::Playing; }, P.green, 6.0f);
    x += 64.0f;

    const bool is_rec = (st_.transport == TransportState::Recording);
    add("rec.quick", is_rec ? "■ REC" : "● REC", is_rec ? Kind::Danger : Kind::Button, { x, y + 4.0f, 56.0f, 26.0f },
        [this] {
            if (e_.transport() == TransportState::Recording) e_.stop_transport();
            else {
                if (!e_.running()) { std::string er; (void)e_.start(session_, er); }
                if (!e_.record()) say("Помилка старту запису");
            }
            st_ = e_.status();
            build();
        },
        [this] { return st_.transport == TransportState::Recording; }, P.red, 6.0f);
    x += 62.0f;

    /* Armed badge + Timecode + Scene label are drawn cleanly in draw_mixer_view; reserve x = 440px */
    float rx = w_ - 12.0f;

    rx -= 62.0f;
    add("menu.panels", "Панелі", Kind::Button, { rx, y + 4.0f, 62.0f, 26.0f },
        [this] { popover_ = (popover_ == PopoverKind::Customizer ? PopoverKind::None : PopoverKind::Customizer); ++view_epoch_; build(); },
        [this] { return popover_ == PopoverKind::Customizer; }, { 0, 0, 0, 0 }, 6.0f);
    rx -= 6.0f;

    if (!ui_locked_) {
        const char *glbl[5] = { "Fairlight", "REAPER", "1+2", "2×2", "В/Н" };
        const float gw[5]   = { 58.0f, 54.0f, 34.0f, 34.0f, 34.0f };
        float tot_gw = 0.0f;
        for (float v : gw) tot_gw += v + 2.0f;
        if (rx - tot_gw > 282.0f) {
            rx -= tot_gw;
            float gx = rx;
            for (int g = 0; g < 5; ++g) {
                const GridLayout gl = static_cast<GridLayout>(g);
                add("grid." + std::to_string(g), glbl[g], Kind::Segment, { gx, y + 4.0f, gw[g], 26.0f },
                    [this, gl] { grid_layout_ = gl; ++view_epoch_; build(); },
                    [this, gl] { return grid_layout_ == gl; }, { 0, 0, 0, 0 }, 6.0f);
                gx += gw[g] + 2.0f;
            }
            rx -= 6.0f;
        }
    }

    /* Green PGM LUFS pill (honest -inf LUFS in silence — zero fake -14.1 LUFS!) */
    const float lufs_w = 152.0f;
    if (rx - lufs_w > 460.0f) {
        rx -= lufs_w;
        const std::string lufs_lbl = (st_.pgm_loudness.short_term_lufs < -90.0f)
            ? "PGM -inf LUFS"
            : (f1("PGM %.1f LUFS · ", st_.pgm_loudness.short_term_lufs) + f1("%.1f", st_.pgm_loudness.true_peak_dbtp));
        add("dock.open_master", lufs_lbl, Kind::Chip, { rx, y + 4.0f, lufs_w, 26.0f },
            [this] { modal_ = ModalKind::Master; popover_ = PopoverKind::None; ++view_epoch_; build(); },
            [] { return true; }, P.green, 7.0f);
        rx -= 6.0f;
    }

    /* Quick Pinned ChronoFX Plugin Chips (ChronoQ-24, VoicePure-RXLive, OptoLA-Smooth) */
    if (rx > 720.0f) {
        const struct { const char *id; const char *lbl; Color col; float w; ModalKind mk; } pins[3] = {
            { "pin.opto",  "OptoLA-Smooth",    P.pink,  104.0f, ModalKind::Comp },
            { "pin.voice", "VoicePure-RXLive", P.blue,  114.0f, ModalKind::Clean },
            { "pin.q24",   "ChronoQ-24",       P.green, 88.0f,  ModalKind::Dsp },
        };
        for (const auto &pn : pins) {
            if (rx - pn.w < 460.0f) break;
            rx -= pn.w;
            const ModalKind mk = pn.mk;
            add(pn.id, pn.lbl, Kind::Slot, { rx, y + 4.0f, pn.w, 26.0f },
                [this, mk] { modal_ = (modal_ == mk ? ModalKind::None : mk); popover_ = PopoverKind::None; ++view_epoch_; build(); },
                [this, mk] { return modal_ == mk; }, pn.col, 6.0f);
            rx -= 5.0f;
        }
    }
}

void DawUi::build_strip_controls(const StripItem &it, const Rect &sr, const Rect &clip_r, float fader_top_y) {
    const Palette &P = palette(dark_theme_);
    const std::string pfx = "st." + std::to_string(static_cast<int>(it.type)) + "." + std::to_string(it.index) + ".";
    const float ix = sr.x + 10.0f;
    const float iw = sr.w - 20.0f;
    auto in_view = [&](const Rect &r) { return r.x + r.w > clip_r.x && r.x < clip_r.x + clip_r.w; };
    if (!in_view(sr)) return;

    const size_t ctrl_start = controls_.size();
    const bool compact_v = (sr.h < 540.0f);
    const float row_h = compact_v ? 16.0f : 23.0f;
    const float row_step = compact_v ? 18.0f : 27.0f;
    const float sec_hdr_h = compact_v ? 15.0f : 22.0f;
    const float plus_h = compact_v ? 13.0f : 17.0f;
    const float plus_y_off = compact_v ? 1.0f : 2.0f;
    float y = sr.y + (compact_v ? 4.0f : 8.0f);

    /* 1. Spacious Top Drag Header (70px; 56px in compact 2-row split for Channel so IN ▾ + MON stay clickable) */
    const Rect hdr_r{ sr.x, sr.y, sr.w, compact_v ? (it.type == StripType::Channel ? 56.0f : 40.0f) : 70.0f };
    drag_zones_.push_back({ hdr_r, it.type, it.index, it.pane });
    if (it.type == StripType::Channel) {
        const bool is_st = ch_stereo_[it.index];
        const float bx = ui_locked_ ? (sr.x + sr.w - 58.0f) : (sr.x + sr.w - 80.0f);
        add(pfx + "chfmt", is_st ? "ST" : "M", Kind::Slot, { bx, y, 48.0f, compact_v ? 16.0f : 19.0f },
            [this, idx = it.index] {
                ch_stereo_[idx] = !ch_stereo_[idx];
                ++view_epoch_;
                say(ch_stereo_[idx] ? "Формат доріжки: Стерео (ST)" : "Формат доріжки: Моно (M)");
                build();
            },
            [this, idx = it.index] { return ch_stereo_[idx]; }, is_st ? P.cyan : P.text_secondary, 5.0f);
        controls_.back().icon = is_st ? Icon::Stereo : Icon::Mono;
    }
    if (!ui_locked_) {
        add(pfx + "rm", "", Kind::Button, { sr.x + sr.w - 28.0f, y, 18.0f, compact_v ? 16.0f : 19.0f },
            [this, t = it.type, idx = it.index] { remove_strip(t, idx); }, nullptr, { 0, 0, 0, 0 }, 5.0f);
        controls_.back().icon = Icon::Close;
    }
    add(pfx + "sel", strip_title(it), Kind::Slot, { ix, y + (compact_v ? 18.0f : 22.0f), iw, compact_v ? 17.0f : 20.0f },
        [this, it] {
            if (it.type == StripType::Channel) { sel_ = it.index; dsp_bus_mode_ = false; }
            else if (it.type == StripType::Stem) { dsp_bus_mode_ = true; dsp_bus_idx_ = 2u + (it.index % kStems); }
            ++view_epoch_;
            build();
        },
        [this, it] { return (it.type == StripType::Channel && sel_ == it.index); }, { 0, 0, 0, 0 }, 5.0f);
    y = sr.y + (compact_v ? (it.type == StripType::Channel ? 58.0f : 42.0f) : 72.0f);

    /* 1b. Row 3: Real Per-Track Input Selector (IN ▾) + MON toggle (active in both normal & compact_v layouts!) */
    if (it.type == StripType::Channel) {
        const auto &cr = plan_.ch[it.index];
        const uint8_t tg = e_.track(it.index).test_gen_mode.load();
        std::string in_lbl;
        if (tg == 1u) in_lbl = "1kHz ▾";
        else if (tg == 2u) in_lbl = "Pink ▾";
        else if (cr.in_kind == static_cast<uint8_t>(InKind::Hw)) {
            if (e_.audio_device_is_loopback()) in_lbl = "Loopback ▾";
            else if (cr.in_matrix == static_cast<uint8_t>(InputMatrix::StereoLR))
                in_lbl = "HW " + std::to_string(cr.in_ch + 1u) + "+" + std::to_string(cr.in_ch + 2u) + " ▾";
            else in_lbl = "HW " + std::to_string(cr.in_ch + 1u) + " ▾";
        } else if (cr.in_kind == static_cast<uint8_t>(InKind::CrossLink)) {
            in_lbl = "CL " + std::to_string(cr.in_ch + 1u) + " ▾";
        } else {
            in_lbl = "IN: — ▾";
        }
        const float mon_w = 34.0f;
        const float in_w  = std::max(44.0f, iw - mon_w - 4.0f);
        const float in_y  = sr.y + (compact_v ? 40.0f : 52.0f);
        const float in_h  = compact_v ? 16.0f : 17.0f;
        add(pfx + "in", in_lbl, Kind::Slot, { ix, in_y, in_w, in_h },
            [this, idx = it.index] {
                const bool same = (popover_ == PopoverKind::TrackInMenu && io_menu_track_ == idx);
                io_menu_track_ = idx;
                popover_ = same ? PopoverKind::None : PopoverKind::TrackInMenu;
                ++view_epoch_;
                build();
            },
            [this, idx = it.index] {
                return plan_.ch[idx].in_kind != static_cast<uint8_t>(InKind::None) ||
                       e_.track(idx).test_gen_mode.load() != 0u;
            }, P.cyan, 4.0f);
        add(pfx + "mon", "MON", Kind::Toggle, { ix + in_w + 4.0f, in_y, mon_w, in_h },
            [this, idx = it.index] {
                auto &m = e_.track(idx).input_monitor;
                m.store(!m.load());
                e_.touch();
                ++view_epoch_;
                build();
            },
            [this, idx = it.index] { return e_.track(idx).input_monitor.load(); }, P.amber, 4.0f);
    }

    /* 2. Mini EQ Curve bay (shown only when EQ module is added or EQ is active) */
    const bool show_eq_curve = (!compact_v && it.type == StripType::Channel &&
                                (ch_mod_eq_[it.index] || e_.track(it.index).p.eq_on.load()));
    if (show_eq_curve) y += 44.0f;

    /* 3. Optional Trim */
    if ((strip_show_trim_ || (it.type == StripType::Channel && ch_mod_trim_[it.index])) && it.type == StripType::Channel) {
        const float hw = (iw - 6.0f) * 0.5f;
        const float th = compact_v ? 16.0f : 22.0f;
        add(pfx + "trim.m", "Tr−", Kind::Button, { ix, y, hw, th },
            [this, idx = it.index] { auto &tr = e_.track(idx).p.trim_db; tr.store(std::max(-60.0f, tr.load() - 2.0f)); e_.touch(); },
            nullptr, { 0, 0, 0, 0 }, 5.0f);
        add(pfx + "trim.p", "Tr+", Kind::Button, { ix + hw + 6.0f, y, hw, th },
            [this, idx = it.index] { auto &tr = e_.track(idx).p.trim_db; tr.store(std::min(36.0f, tr.load() + 2.0f)); e_.touch(); },
            nullptr, { 0, 0, 0, 0 }, 5.0f);
        y += compact_v ? 19.0f : 30.0f;
    }

    /* 4. DYNAMIC FX SLOTS + CLICKABLE [+] / [+ Плагін ▾] + [●] Bypass + [×] Delete */
    if (strip_show_plugins_) {
        const bool is_ch = (it.type == StripType::Channel);
        if (is_ch) {
            add(pfx + "mod", "⚙", Kind::Button, { sr.x + sr.w - 50.0f, y + plus_y_off, 18.0f, plus_h },
                [this, idx = it.index] {
                    const bool same = (popover_ == PopoverKind::TrackModMenu && mod_menu_track_ == idx);
                    mod_menu_track_ = idx;
                    popover_ = same ? PopoverKind::None : PopoverKind::TrackModMenu;
                    ++view_epoch_;
                    build();
                }, nullptr, P.cyan, 5.0f);
        }
        add(pfx + "fx.add", "", Kind::Button, { sr.x + sr.w - 28.0f, y + plus_y_off, 18.0f, plus_h },
            [this, it, is_ch] {
                if (is_ch) {
                    const bool same = (popover_ == PopoverKind::AddFxMenu && fx_menu_track_ == it.index);
                    fx_menu_track_ = it.index;
                    fx_menu_scroll_ = 0u;
                    popover_ = same ? PopoverKind::None : PopoverKind::AddFxMenu;
                    ++view_epoch_;
                    build();
                } else {
                    if (it.type == StripType::Stem) { dsp_bus_mode_ = true; dsp_bus_idx_ = 2u + (it.index % kStems); }
                    modal_ = ModalKind::Dsp;
                    popover_ = PopoverKind::None;
                    ++view_epoch_;
                    build();
                }
            }, nullptr, P.blue, 5.0f);
        controls_.back().icon = Icon::Plus;
        y += sec_hdr_h;

        if (is_ch) {
            const auto &fxs = track_fx_[it.index];
            if (fxs.empty()) {
                add(pfx + "fx.empty_add", "+ Плагін ▾", Kind::Slot, { ix, y, iw, row_h },
                    [this, idx = it.index] {
                        fx_menu_track_ = idx;
                        fx_menu_scroll_ = 0u;
                        popover_ = PopoverKind::AddFxMenu;
                        ++view_epoch_;
                        build();
                    }, nullptr, P.blue, 5.0f);
                y += row_step;
            } else {
                const size_t vis = std::min<size_t>(fxs.size(), 4u);
                for (size_t fi = 0u; fi < vis; ++fi) {
                    const auto &sl = fxs[fi];
                    const bool on = !sl.bypassed;
                    const Color col = P.green;
                    const std::string fpfx = pfx + "fx." + std::to_string(fi);
                    const float rm_w = 20.0f;
                    const float byp_w = 20.0f;
                    const float name_w = std::max(40.0f, iw - byp_w - rm_w - 6.0f);
                    add(fpfx + ".b", "●", Kind::Slot, { ix, y, byp_w, row_h },
                        [this, idx = it.index, fi] { toggle_track_fx_bypass(idx, fi); },
                        [on] { return on; }, col, 5.0f);
                    add(fpfx, sl.name, Kind::Slot, { ix + byp_w + 3.0f, y, name_w, row_h },
                        [this, idx = it.index, fi] {
                            sel_ = idx;
                            dsp_bus_mode_ = false;
                            popover_ = PopoverKind::None;
                            open_track_cfx_window(idx, fi);
                        }, [on] { return on; }, col, 5.0f);
                    add(fpfx + ".rm", "×", Kind::Button, { ix + iw - rm_w, y, rm_w, row_h },
                        [this, idx = it.index, fi] { remove_track_fx(idx, fi); },
                        nullptr, P.red, 5.0f);
                    y += row_step;
                }
            }
        } else if (it.type == StripType::Stem || it.type == StripType::Return) {
            const bool cmp_on = (it.type == StripType::Stem ? e_.bus(kBusStem0 + it.index).comp.on.load()
                               : e_.fx_params(it.index).on.load());
            auto add_bus_plug = [&](const char *pid, const char *lbl, bool on, Color col, std::function<void()> on_byp, ModalKind mk) {
                add(pfx + pid + ".b", "●", Kind::Slot, { ix, y, 20.0f, row_h }, std::move(on_byp), [on] { return on; }, col, 5.0f);
                add(pfx + pid, lbl, Kind::Slot, { ix + 24.0f, y, iw - 24.0f, row_h },
                    [this, it, mk] {
                        if (it.type == StripType::Stem) { dsp_bus_mode_ = true; dsp_bus_idx_ = 2u + (it.index % kStems); }
                        modal_ = mk; popover_ = PopoverKind::None; ++view_epoch_; build();
                    }, [on] { return on; }, col, 5.0f);
                y += row_step;
            };
            add_bus_plug("peq", "ChronoQ-24", true, P.green,
                [this, it] {
                    if (it.type == StripType::Stem) {
                        auto &f = e_.bus(kBusStem0 + it.index).duck_on;
                        f.store(!f.load());
                        e_.touch();
                    } else if (it.type == StripType::Return) {
                        auto &f = e_.fx_params(it.index).duck_on;
                        f.store(!f.load());
                        e_.touch();
                    }
                    ++view_epoch_;
                    build();
                }, ModalKind::Dsp);
            add_bus_plug("pcmp", it.type == StripType::Return ? "ChronoSpace-FDN" : "ChronoGlue-Bus",
                cmp_on, P.blue,
                [this, it] {
                    if (it.type == StripType::Stem) { auto &f = e_.bus(kBusStem0 + it.index).comp.on; f.store(!f.load()); e_.touch(); }
                    else if (it.type == StripType::Return) { auto &f = e_.fx_params(it.index).on; f.store(!f.load()); e_.touch(); }
                    build();
                }, it.type == StripType::Return ? ModalKind::Automix : ModalKind::Comp);
        }
        y += compact_v ? 2.0f : 6.0f;
    }

    /* 5. DYNAMIC ПОСИЛИ + CLICKABLE [+] / [+ Посил ▾] + [Pre/Post] + [×] Delete */
    const bool ultra_compact = (sr.h < 270.0f);
    if (!ultra_compact && strip_show_sends_ && it.type == StripType::Channel) {
        add(pfx + "snd.add", "", Kind::Button, { sr.x + sr.w - 28.0f, y + plus_y_off, 18.0f, plus_h },
            [this, idx = it.index] {
                const bool same = (popover_ == PopoverKind::AddSendMenu && send_menu_track_ == idx);
                send_menu_track_ = idx;
                send_menu_scroll_ = 0u;
                popover_ = same ? PopoverKind::None : PopoverKind::AddSendMenu;
                ++view_epoch_;
                build();
            }, nullptr, P.amber, 5.0f);
        controls_.back().icon = Icon::Plus;
        y += sec_hdr_h;

        const auto &sends = track_sends_[it.index];
        if (sends.empty()) {
            add(pfx + "snd.empty_add", "+ Посил ▾", Kind::Slot, { ix, y, iw, row_h },
                [this, idx = it.index] {
                    send_menu_track_ = idx;
                    send_menu_scroll_ = 0u;
                    popover_ = PopoverKind::AddSendMenu;
                    ++view_epoch_;
                    build();
                }, nullptr, P.amber, 5.0f);
            y += row_step;
        } else {
            const size_t vis = std::min<size_t>(sends.size(), 4u);
            for (size_t si = 0u; si < vis; ++si) {
                const auto &sl = sends[si];
                const std::string spfx = pfx + "snd." + std::to_string(si);
                const float rm_w = 20.0f;
                const float pre_w = 28.0f;
                const float lbl_w = std::max(44.0f, iw - pre_w - rm_w - 6.0f);
                const std::string lbl = send_slot_label(sl) + f1(" %.0fdB", sl.level_db);
                const Color scol = (sl.kind == SendTargetKind::Aux || sl.kind == SendTargetKind::Iem) ? P.amber
                                 : (sl.kind == SendTargetKind::MixMinus ? P.blue : P.green);
                add(spfx, lbl, Kind::Slot, { ix, y, lbl_w, row_h },
                    [this, idx = it.index, si] { adjust_track_send_db(idx, si, (track_sends_[idx][si].level_db >= 0.0f) ? -6.0f : 3.0f); },
                    [] { return true; }, scol, 5.0f);
                add(spfx + ".pre", sl.pre_fader ? "Pre" : "Pst", Kind::Slot, { ix + lbl_w + 3.0f, y, pre_w, row_h },
                    [this, idx = it.index, si] { toggle_track_send_pre(idx, si); },
                    [pre = sl.pre_fader] { return pre; }, P.cyan, 5.0f);
                add(spfx + ".rm", "×", Kind::Button, { ix + iw - rm_w, y, rm_w, row_h },
                    [this, idx = it.index, si] { remove_track_send(idx, si); },
                    nullptr, P.red, 5.0f);
                y += row_step;
            }
        }
        y += compact_v ? 2.0f : 6.0f;
    }

    /* 6. ГРУПИ & ВИХІД + REAL CLICKABLE [+] BUTTONS (23px chips, generous gaps) */
    if (!ultra_compact && strip_show_routing_) {
        if (it.type == StripType::Channel) {
            add(pfx + "grp.add", "", Kind::Button, { sr.x + sr.w - 28.0f, y + plus_y_off, 18.0f, plus_h },
                [this, idx = it.index] {
                    const uint16_t cur = e_.track(idx).dca.load();
                    const uint16_t next = (cur == 0u) ? 1u : ((cur == 1u) ? 2u : 0u);
                    e_.track(idx).dca.store(next);
                    e_.touch();
                    ++view_epoch_;
                    say(next > 0u ? ("Канал #" + std::to_string(idx + 1u) + " додано в DCA " + std::to_string(next))
                                  : ("Канал #" + std::to_string(idx + 1u) + " вилучено з DCA"));
                    build();
                }, nullptr, P.purple, 5.0f);
            controls_.back().icon = Icon::Plus;
            y += sec_hdr_h;
            const uint16_t dca_mask = e_.track(it.index).dca.load();
            int dca_id = -1;
            for (uint32_t d = 0; d < kDca; ++d) if (dca_mask & (1u << d)) { dca_id = static_cast<int>(d); break; }
            const int8_t vca_id = ch_vca_group_[it.index];
            const int8_t mg = ch_mg_group_[it.index];
            const float cw3 = (iw - 10.0f) / 3.0f;
            add(pfx + "dca", dca_id >= 0 ? ("DCA " + std::to_string(dca_id + 1)) : "DCA", Kind::Slot, { ix, y, cw3, row_h },
                [this, idx = it.index, dca_id] {
                    if (dca_id >= 0) jump_to_strip(StripType::Dca, static_cast<uint32_t>(dca_id));
                    else { e_.track(idx).dca.store(1u); e_.touch(); build(); }
                },
                [dca_id] { return dca_id >= 0; }, P.cyan, 5.0f);
            add(pfx + "vca", vca_id >= 0 ? ("VCA " + std::to_string(vca_id + 1)) : "VCA", Kind::Slot, { ix + cw3 + 5.0f, y, cw3, row_h },
                [this, idx = it.index, vca_id] {
                    if (vca_id >= 0) jump_to_strip(StripType::Vca, static_cast<uint32_t>(vca_id));
                    else { ch_vca_group_[idx] = 0; set_vca_level(0u, vca_db_[0]); build(); }
                },
                [vca_id] { return vca_id >= 0; }, P.purple, 5.0f);
            add(pfx + "mg", mg >= 0 ? ("Гр." + std::to_string(mg + 1)) : "Гр.—", Kind::Slot, { ix + (cw3 + 5.0f) * 2.0f, y, cw3, row_h },
                [this, idx = it.index, mg] {
                    if (mg >= 0) toggle_mute_group(static_cast<uint32_t>(mg));
                    else { ch_mg_group_[idx] = 0; ++view_epoch_; }
                    build();
                },
                [this, mg] { return mg >= 0 && mg_active_[static_cast<size_t>(mg)]; }, P.red, 5.0f);
            y += compact_v ? 19.0f : 31.0f;
        }

        /* ВИХІД + REAL CLICKABLE [+] BUTTON */
        if (it.type == StripType::Channel) {
            add(pfx + "out.add", "", Kind::Button, { sr.x + sr.w - 28.0f, y + plus_y_off, 18.0f, plus_h },
                [this, idx = it.index] {
                    const uint8_t next_s = static_cast<uint8_t>((plan_.ch[idx].stem + 1u) % 5u);
                    e_.set_stem(idx, next_s);
                    plan_ = e_.plan_copy();
                    ++view_epoch_;
                    say(next_s > 0u ? (std::string("Вихід → ") + kStemNames[(next_s - 1u) % kStems]) : "Вихід → Main PGM");
                    build();
                }, nullptr, P.blue, 5.0f);
            controls_.back().icon = Icon::Plus;
        }
        y += sec_hdr_h;
        if (it.type == StripType::Channel) {
            const auto &cr = plan_.ch[it.index];
            std::string blbl = "PGM ▾";
            if (cr.direct.kind == static_cast<uint8_t>(DestKind::Hw)) {
                blbl = "HW " + std::to_string(cr.direct.ch + 1u) + " ▾";
            } else if (cr.direct.kind == static_cast<uint8_t>(DestKind::CrossLink)) {
                blbl = "CL " + std::to_string(cr.direct.ch + 1u) + " ▾";
            } else if (cr.stem > 0u) {
                blbl = std::string(kStemNames[(cr.stem - 1u) % kStems]) + " ▾";
            } else if (cr.clean && !cr.pgm) {
                blbl = "Clean ▾";
            }
            const float bw_main = iw * 0.63f;
            add(pfx + "bus", blbl, Kind::Slot, { ix, y, bw_main, row_h },
                [this, idx = it.index] {
                    const bool same = (popover_ == PopoverKind::TrackOutMenu && io_menu_track_ == idx);
                    io_menu_track_ = idx;
                    popover_ = same ? PopoverKind::None : PopoverKind::TrackOutMenu;
                    ++view_epoch_;
                    build();
                },
                [this, idx = it.index] {
                    return plan_.ch[idx].stem > 0u || plan_.ch[idx].direct.kind != static_cast<uint8_t>(DestKind::None);
                }, P.blue, 5.0f);
            add(pfx + "cln", "M&E", Kind::Toggle, { ix + bw_main + 6.0f, y, iw - bw_main - 6.0f, row_h },
                [this, idx = it.index] { e_.set_clean(idx, !plan_.ch[idx].clean); plan_ = e_.plan_copy(); build(); },
                [this, idx = it.index] { return plan_.ch[idx].clean; }, P.green, 5.0f);
            y += compact_v ? 20.0f : 33.0f;
        } else if (it.type == StripType::Stem || it.type == StripType::Return) {
            const float hw = (iw - 6.0f) * 0.5f;
            add(pfx + "pgm", "PGM", Kind::Toggle, { ix, y, hw, row_h },
                [this, it] {
                    if (it.type == StripType::Stem) { const auto &b = plan_.bus[kBusStem0 + it.index]; e_.set_stem_assign(it.index, !b.to_pgm, b.to_clean); }
                    else if (it.type == StripType::Return) { const auto &b = plan_.bus[kBusFx0 + it.index]; e_.set_fx_assign(it.index, !b.to_pgm, b.to_clean); }
                    plan_ = e_.plan_copy(); build();
                },
                [this, it] {
                    if (it.type == StripType::Stem) return plan_.bus[kBusStem0 + it.index].to_pgm;
                    if (it.type == StripType::Return) return plan_.bus[kBusFx0 + it.index].to_pgm;
                    return false;
                }, P.blue, 5.0f);
            add(pfx + "cln", "M&E", Kind::Toggle, { ix + hw + 6.0f, y, hw, row_h },
                [this, it] {
                    if (it.type == StripType::Stem) { const auto &b = plan_.bus[kBusStem0 + it.index]; e_.set_stem_assign(it.index, b.to_pgm, !b.to_clean); }
                    else if (it.type == StripType::Return) { const auto &b = plan_.bus[kBusFx0 + it.index]; e_.set_fx_assign(it.index, b.to_pgm, !b.to_clean); }
                    plan_ = e_.plan_copy(); build();
                },
                [this, it] {
                    if (it.type == StripType::Stem) return plan_.bus[kBusStem0 + it.index].to_clean;
                    if (it.type == StripType::Return) return plan_.bus[kBusFx0 + it.index].to_clean;
                    return false;
                }, P.green, 5.0f);
            y += compact_v ? 20.0f : 33.0f;
        }
    }

    /* 7. Clean Bipolar Pan / Stereo Balance Fader zone */
    const float sync_y = std::max(y, fader_top_y);
    if (it.type == StripType::Channel) {
        pan_zones_.push_back({ { ix, sync_y - (compact_v ? 17.0f : 32.0f), iw, compact_v ? 15.0f : 26.0f }, it.index });
    }

    /* 8. Synchronized Equal-Length Fader + Meter bay */
    const float bot_y = sr.y + sr.h - (compact_v ? 40.0f : 56.0f);
    const float fader_h = std::max(compact_v ? 34.0f : 54.0f, bot_y - sync_y - (compact_v ? 2.0f : 4.0f));
    const Rect fader_r{ ix + 24.0f, sync_y + 2.0f, iw - 28.0f, fader_h };
    fader_zones_.push_back({ fader_r, it.type, it.index, false, 0u });

    /* 9. Clean Bottom Row: [Vector Headphones] [M] [Pure Visual Record (Channel only)] */
    const bool has_arm = (strip_show_arm_ && it.type == StripType::Channel);
    const float ms_y = sr.y + sr.h - (compact_v ? 24.0f : 32.0f);
    const float ms_h = compact_v ? 20.0f : 25.0f;
    const float btn_w = has_arm ? ((iw - 12.0f) / 3.0f) : ((iw - 6.0f) * 0.5f);
    add(pfx + "s", "", Kind::Toggle, { ix, ms_y, btn_w, ms_h },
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
        }, P.amber, 6.0f);
    controls_.back().icon = Icon::Headphones;

    add(pfx + "m", "M", Kind::Toggle, { ix + btn_w + 6.0f, ms_y, btn_w, ms_h },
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
        }, P.red, 6.0f);

    if (has_arm) {
        const bool is_ch_arm = (it.type == StripType::Channel);
        const bool armed = is_ch_arm ? e_.track(it.index).arm.load() : (it.type == StripType::Stem);
        const bool rec_now = armed && (st_.transport == TransportState::Recording);
        /* Pure visual Record Arm button (zero text) */
        add(pfx + "arm", "", rec_now ? Kind::Danger : Kind::Toggle, { ix + (btn_w + 6.0f) * 2.0f, ms_y, btn_w, ms_h },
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
    }

    /* Clip all controls belonging to this scrollable strip to its pane viewport */
    for (size_t ci = ctrl_start; ci < controls_.size(); ++ci) controls_[ci].clip = clip_r;
}

void DawUi::build_master_dock(const Rect &r) {
    /* Clean Master & Monitor Panel matching web prototype 1:1:
     * Vertical sidebar mode (r.h >= 340): Top 2 stereo fader bays | Bottom 3 stacked cards.
     * Horizontal stacked mode (r.h < 340, narrow window <= 980 px): 4 clean side-by-side columns
     *   [MAIN PGM + CLEAN M&E] | [Моніторна] | [Інтерком 2x2] | [OBS Tally AFV] — ZERO overlap! */
    const Palette &P = palette(dark_theme_);
    const float pad = 10.0f;
    const float inner_w = r.w - pad * 2.0f;
    const bool horiz = (r.h < 340.0f && r.w >= 500.0f);

    /* Master HW/CrossLink OUT selector right in Master Dock header (zero overlap with title) */
    const auto &pgm_dest = plan_.bus[kBusPgm].dest;
    const bool pgm_cl = (pgm_dest.kind == static_cast<uint8_t>(DestKind::CrossLink));
    const std::string mout_lbl = pgm_cl
        ? ("CL " + std::to_string(pgm_dest.ch + 1u) + "–" + std::to_string(pgm_dest.ch + 2u) + " ▾")
        : ("HW " + std::to_string(pgm_dest.ch + 1u) + "–" + std::to_string(pgm_dest.ch + 2u) + " ▾");
    add("mdock.hw_out", mout_lbl, Kind::Slot, { r.x + r.w - pad - 102.0f, r.y + 6.0f, 102.0f, 20.0f },
        [this] {
            if (popover_ == PopoverKind::MasterOutMenu) {
                popover_ = PopoverKind::None;
            } else {
                popover_ = PopoverKind::MasterOutMenu;
                master_out_anchor_x_ = -1.0f;
                const size_t pair_idx = std::min<size_t>(master_cl_pair_ch_ / 2u, 127u);
                master_out_scroll_ = (pair_idx > 3u) ? std::min<size_t>(pair_idx - 3u, 120u) : 0u;
            }
            ++view_epoch_;
            build();
        },
        [this, pgm_cl] { return popover_ == PopoverKind::MasterOutMenu || pgm_cl; }, P.cyan, 5.0f);

    const uint32_t mbuses[2] = { kBusPgm, kBusClean };
    const char *mids[2] = { "pgm", "clean" };

    if (horiz) {
        const float gap = 8.0f;
        const float usable = std::max(420.0f, inner_w - gap * 3.0f);
        const float w_faders = std::floor(usable * 0.34f);
        const float w_card   = std::floor((usable - w_faders) / 3.0f);
        const float col_w    = (w_faders - 6.0f) * 0.5f;
        const float f_top    = r.y + 52.0f;
        const float f_bot    = std::max(f_top + 48.0f, r.y + r.h - 26.0f);

        for (int i = 0; i < 2; ++i) {
            const float cx = r.x + pad + i * (col_w + 6.0f);
            fader_zones_.push_back({ { cx + 22.0f, f_top, std::max(24.0f, col_w - 26.0f), f_bot - f_top }, StripType::Stem, 0u, true, mbuses[i] });
            add(std::string("mdock.m.") + mids[i], "M", Kind::Toggle, { cx + col_w - 26.0f, f_bot + 3.0f, 22.0f, 17.0f },
                [this, i, b = mbuses[i]] {
                    if (i == 0 && e_.on_air()) { say("Mute PGM заборонено в ON AIR"); return; }
                    if (i == 0) { e_.master_mute.store(!e_.master_mute.load()); }
                    else { auto &m = e_.bus(b).mute; m.store(!m.load()); }
                    e_.touch(); build();
                },
                [this, i, b = mbuses[i]] { return i == 0 ? e_.master_mute.load() : e_.bus(b).mute.load(); }, P.red, 4.0f);
        }

        /* Col 2: Моніторна */
        const float c1_x = r.x + pad + w_faders + gap;
        const float hdr_y = r.y + 38.0f;
        add("p2.stu.cut", "Auto-Cut", Kind::Toggle, { c1_x + w_card - 58.0f, hdr_y, 58.0f, 18.0f },
            [this] {
                p2_stu_cut_ = !p2_stu_cut_;
                auto cfg = e_.solo_monitor().studio_config();
                cfg.auto_cut_on_mic = p2_stu_cut_;
                e_.solo_monitor().set_studio_config(cfg);
                ++view_epoch_; build();
            },
            [this] { return p2_stu_cut_; }, P.amber, 5.0f);
        const float hw = (w_card - 4.0f) * 0.5f;
        const float r1_y = r.y + 64.0f;
        const float r2_y = r.y + 96.0f;
        add("p2.cr.bin.m", "3D HRTF", Kind::Toggle, { c1_x, r1_y, hw, 26.0f },
            [this] {
                p2_cr_bin_ = !p2_cr_bin_;
                auto cfg = e_.solo_monitor().cr_config();
                cfg.binaural_hrtf = p2_cr_bin_;
                e_.solo_monitor().set_cr_config(cfg);
                ++view_epoch_; build();
            },
            [this] { return p2_cr_bin_; }, P.blue, 6.0f);
        add("p2.cr.dim", "Dim", Kind::Toggle, { c1_x + hw + 4.0f, r1_y, hw, 26.0f },
            [this] {
                p2_cr_dim_ = !p2_cr_dim_;
                auto cfg = e_.solo_monitor().cr_config();
                cfg.dim_on = p2_cr_dim_;
                e_.solo_monitor().set_cr_config(cfg);
                ++view_epoch_; build();
            },
            [this] { return p2_cr_dim_; }, P.amber, 6.0f);
        add("mdock.cue.mono", "Mono", Kind::Toggle, { c1_x, r2_y, hw, 26.0f },
            [this] { e_.cue_mono.store(!e_.cue_mono.load()); e_.touch(); build(); },
            [this] { return e_.cue_mono.load(); }, P.amber, 6.0f);
        add("p2.solo.clear", "Solo ×", Kind::Button, { c1_x + hw + 4.0f, r2_y, hw, 26.0f },
            [this] { e_.solo_monitor().clear_all_solo(); e_.clear_cue(); ++p2_solo_clears_; ++view_epoch_; build(); },
            nullptr, P.amber, 6.0f);

        /* Col 3: Інтерком 2x2 */
        const float c2_x = c1_x + w_card + gap;
        add("p2.tb.direct", "Напряму", Kind::Toggle, { c2_x + w_card - 58.0f, hdr_y, 58.0f, 18.0f },
            [this] { p2_tb_direct_ = !p2_tb_direct_; e_.talkback().set_talk_direct(p2_tb_direct_, 1u, 1u); ++view_epoch_; build(); },
            [this] { return p2_tb_direct_; }, P.cyan, 5.0f);
        const char *tb_lbls[4] = { "Ведучі", "Гості N-1", "Студія", "Сцена" };
        for (uint32_t g = 0u; g < 4u; ++g) {
            const float tx = c2_x + (g % 2u) * (hw + 4.0f);
            const float ty = (g < 2u) ? r1_y : r2_y;
            add("p2.tb." + std::to_string(g + 1u), tb_lbls[g], Kind::Toggle, { tx, ty, hw, 26.0f },
                [this, g] { p2_tb_on_[g] = !p2_tb_on_[g]; e_.talkback().set_group_pressed(g, p2_tb_on_[g]); ++view_epoch_; build(); },
                [this, g] { return p2_tb_on_[g]; }, P.purple, 6.0f);
        }

        /* Col 4: OBS Tally AFV (3 clean stacked rows) */
        const float c3_x = c2_x + w_card + gap;
        add("p2.afv.master", p2_afv_master_ ? "ON" : "AFV", Kind::Toggle, { c3_x + w_card - 44.0f, hdr_y, 44.0f, 18.0f },
            [this] { p2_afv_master_ = !p2_afv_master_; e_.afv().set_master_enable(p2_afv_master_); ++view_epoch_; build(); },
            [this] { return p2_afv_master_; }, P.blue, 9.0f);
        const Color cam_cols[3] = { P.red, P.amber, P.blue };
        for (uint8_t ci = 0u; ci < 3u; ++ci) {
            add("afv.cam." + std::to_string(ci), "CAM " + std::to_string(ci + 1u), Kind::Toggle,
                { c3_x, r.y + 62.0f + ci * 28.0f, w_card, 24.0f },
                [this, ci] { afv_cam_ = (afv_cam_ == ci) ? static_cast<uint8_t>((ci + 1u) % 3u) : ci; ++view_epoch_; build(); },
                [this, ci] { return afv_cam_ == ci; }, cam_cols[ci], 6.0f);
        }
        return;
    }

    const float cards_h = 228.0f;
    const float f_top = r.y + 56.0f;
    const float f_bot = std::max(f_top + 80.0f, r.y + r.h - cards_h - 32.0f);
    const float col_w = (inner_w - 8.0f) * 0.5f;

    for (int i = 0; i < 2; ++i) {
        const float cx = r.x + pad + i * (col_w + 8.0f);
        fader_zones_.push_back({ { cx + 24.0f, f_top, col_w - 30.0f, f_bot - f_top }, StripType::Stem, 0u, true, mbuses[i] });
        add(std::string("mdock.m.") + mids[i], "M", Kind::Toggle, { cx + col_w - 28.0f, f_bot + 4.0f, 24.0f, 18.0f },
            [this, i, b = mbuses[i]] {
                if (i == 0 && e_.on_air()) { say("Mute PGM заборонено в ON AIR"); return; }
                if (i == 0) { e_.master_mute.store(!e_.master_mute.load()); }
                else { auto &m = e_.bus(b).mute; m.store(!m.load()); }
                e_.touch(); build();
            },
            [this, i, b = mbuses[i]] { return i == 0 ? e_.master_mute.load() : e_.bus(b).mute.load(); }, P.red, 4.0f);
    }

    /* Card 1: Моніторна · Ефір (PGM) + Auto-Cut */
    const float c1_y = r.y + r.h - cards_h;
    add("p2.stu.cut", "Auto-Cut", Kind::Toggle, { r.x + r.w - pad - 62.0f, c1_y + 4.0f, 62.0f, 18.0f },
        [this] {
            p2_stu_cut_ = !p2_stu_cut_;
            auto cfg = e_.solo_monitor().studio_config();
            cfg.auto_cut_on_mic = p2_stu_cut_;
            e_.solo_monitor().set_studio_config(cfg);
            ++view_epoch_; build();
        },
        [this] { return p2_stu_cut_; }, P.amber, 5.0f);
    const float mon_y = c1_y + 26.0f;
    const float w_hrtf = inner_w * 0.42f;
    const float w_sm   = (inner_w - w_hrtf - 12.0f) / 3.0f;
    add("p2.cr.bin.m", "3D HRTF", Kind::Toggle, { r.x + pad, mon_y, w_hrtf, 24.0f },
        [this] {
            p2_cr_bin_ = !p2_cr_bin_;
            auto cfg = e_.solo_monitor().cr_config();
            cfg.binaural_hrtf = p2_cr_bin_;
            e_.solo_monitor().set_cr_config(cfg);
            ++view_epoch_; build();
        },
        [this] { return p2_cr_bin_; }, P.blue, 6.0f);
    add("p2.cr.dim", "Dim", Kind::Toggle, { r.x + pad + w_hrtf + 4.0f, mon_y, w_sm, 24.0f },
        [this] {
            p2_cr_dim_ = !p2_cr_dim_;
            auto cfg = e_.solo_monitor().cr_config();
            cfg.dim_on = p2_cr_dim_;
            e_.solo_monitor().set_cr_config(cfg);
            ++view_epoch_; build();
        },
        [this] { return p2_cr_dim_; }, P.amber, 6.0f);
    add("mdock.cue.mono", "Mono", Kind::Toggle, { r.x + pad + w_hrtf + w_sm + 8.0f, mon_y, w_sm, 24.0f },
        [this] { e_.cue_mono.store(!e_.cue_mono.load()); e_.touch(); build(); },
        [this] { return e_.cue_mono.load(); }, P.amber, 6.0f);
    add("p2.solo.clear", "Solo ×", Kind::Button, { r.x + pad + w_hrtf + (w_sm + 4.0f) * 2.0f + 4.0f, mon_y, w_sm, 24.0f },
        [this] { e_.solo_monitor().clear_all_solo(); e_.clear_cue(); ++p2_solo_clears_; ++view_epoch_; build(); },
        nullptr, P.amber, 6.0f);

    /* Card 2: Інтерком (2x2: Ведучі, Гості N-1, Студія, Сцена) */
    const float c2_y = c1_y + 62.0f;
    add("p2.tb.direct", "Напряму", Kind::Toggle, { r.x + r.w - pad - 60.0f, c2_y + 4.0f, 60.0f, 18.0f },
        [this] { p2_tb_direct_ = !p2_tb_direct_; e_.talkback().set_talk_direct(p2_tb_direct_, 1u, 1u); ++view_epoch_; build(); },
        [this] { return p2_tb_direct_; }, P.cyan, 5.0f);
    const char *tb_lbls[4] = { "Ведучі", "Гості N-1", "Студія", "Сцена" };
    const float tb_w = (inner_w - 6.0f) * 0.5f;
    for (uint32_t g = 0u; g < 4u; ++g) {
        const float tx = r.x + pad + (g % 2u) * (tb_w + 6.0f);
        const float ty = c2_y + 26.0f + (g / 2u) * 28.0f;
        add("p2.tb." + std::to_string(g + 1u), tb_lbls[g], Kind::Toggle, { tx, ty, tb_w, 24.0f },
            [this, g] { p2_tb_on_[g] = !p2_tb_on_[g]; e_.talkback().set_group_pressed(g, p2_tb_on_[g]); ++view_epoch_; build(); },
            [this, g] { return p2_tb_on_[g]; }, P.purple, 6.0f);
    }

    /* Card 3: OBS Tally AFV (CAM 1 | CAM 2 | CAM 3) */
    const float c3_y = c2_y + 92.0f;
    add("p2.afv.master", p2_afv_master_ ? "ON" : "AFV", Kind::Toggle, { r.x + r.w - pad - 44.0f, c3_y + 4.0f, 44.0f, 18.0f },
        [this] { p2_afv_master_ = !p2_afv_master_; e_.afv().set_master_enable(p2_afv_master_); ++view_epoch_; build(); },
        [this] { return p2_afv_master_; }, P.blue, 9.0f);
    const float cam_w = (inner_w - 8.0f) / 3.0f;
    const Color cam_cols[3] = { P.red, P.amber, P.blue };
    for (uint8_t ci = 0u; ci < 3u; ++ci) {
        add("afv.cam." + std::to_string(ci), "CAM " + std::to_string(ci + 1u), Kind::Toggle,
            { r.x + pad + ci * (cam_w + 4.0f), c3_y + 28.0f, cam_w, 24.0f },
            [this, ci] { afv_cam_ = (afv_cam_ == ci) ? static_cast<uint8_t>((ci + 1u) % 3u) : ci; ++view_epoch_; build(); },
            [this, ci] { return afv_cam_ == ci; }, cam_cols[ci], 6.0f);
    }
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

    if (!dsp_bus_mode_ && visible_tracks().empty()) {
        eq_graph_rect_ = { r.x + 12.0f, y0 + 38.0f, r.w - 24.0f, 120.0f };
        const float bw = 188.0f, bh = 34.0f;
        add("dsp.empty.add_ch", "+ Додати доріжку", Kind::Primary,
            { r.x + (r.w - bw) * 0.5f, r.y + r.h * 0.5f, bw, bh },
            [this] { add_new_channel(false); }, nullptr, P.blue, 8.0f, ov);
        return;
    }

    /* Top selector bar: Channel vs Bus Glue + Rename + Presets + Copy/Paste */
    add("dsp.mode.ch", track_name(sel_), Kind::Segment, { r.x + 12.0f, y0, 118.0f, 28.0f },
        [this] { dsp_bus_mode_ = false; ++view_epoch_; build(); },
        [this] { return !dsp_bus_mode_; }, { 0, 0, 0, 0 }, 7.0f, ov);
    add("dsp.mode.bus", "Bus Glue", Kind::Segment, { r.x + 132.0f, y0, 82.0f, 28.0f },
        [this] { dsp_bus_mode_ = true; ++view_epoch_; build(); },
        [this] { return dsp_bus_mode_; }, { 0, 0, 0, 0 }, 7.0f, ov);
    add("dsp.ch.prev", "◀", Kind::Button, { r.x + 218.0f, y0, 28.0f, 28.0f },
        [this] {
            const auto vis = visible_tracks();
            if (!vis.empty()) {
                auto it = std::find(vis.begin(), vis.end(), sel_);
                sel_ = (it == vis.end() || it == vis.begin()) ? vis.back() : *std::prev(it);
                ++view_epoch_; build();
            }
        }, nullptr, { 0, 0, 0, 0 }, 7.0f, ov);
    add("dsp.ch.next", "▶", Kind::Button, { r.x + 248.0f, y0, 28.0f, 28.0f },
        [this] {
            const auto vis = visible_tracks();
            if (!vis.empty()) {
                auto it = std::find(vis.begin(), vis.end(), sel_);
                sel_ = (it == vis.end() || std::next(it) == vis.end()) ? vis.front() : *std::next(it);
                ++view_epoch_; build();
            }
        }, nullptr, { 0, 0, 0, 0 }, 7.0f, ov);
    add("dsp.rename", "✎ Назва", Kind::Button, { r.x + 280.0f, y0, 68.0f, 28.0f },
        [this] { begin_rename_track(sel_); }, [this] { return is_renaming_track(sel_); }, P.blue, 7.0f, ov);

    const char *pnames[6] = { "Host", "Guest", "Crowd", "Music", "News", "Flat" };
    float px = r.x + 356.0f;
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
    add("mast.av.auto", "Авто A/V Lip-Sync", Kind::Toggle, { fx0 + 238.0f, avy + 38.0f, 148.0f, 26.0f },
        [this] { e_.av_auto_sync.store(!e_.av_auto_sync.load()); e_.poll_tally_arb_lipsync(); e_.touch(); st_ = e_.status(); build(); },
        [this] { return e_.av_auto_sync.load(); }, P.green, 6.0f, ov);
    add("mast.afv.auto", "AFV Автомікш", Kind::Toggle, { fx0 + 12.0f, avy + 68.0f, 148.0f, 26.0f },
        [this] { e_.set_afv_tally_master_enabled(!e_.afv_tally_master_enabled()); e_.poll_tally_arb_afv(); st_ = e_.status(); build(); },
        [this] { return e_.afv_tally_master_enabled(); }, P.amber, 6.0f, ov);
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
            if (open_file_picker_) {
                const std::string init_dir = session_.rec_dir.empty()
                    ? lanvid::fs::user_documents_dir("BroadcastDAW/Shows")
                    : session_.rec_dir;
                const std::string p = open_file_picker_(
                    "Імпорт аудіо / проєкту (.wav, .bdshow, .flm)",
                    "Audio & Show (*.wav;*.bwf;*.json;*.flm;*.cfxpreset)",
                    "*.wav;*.bwf;*.json;*.flm;*.cfxpreset",
                    init_dir.c_str());
                if (!p.empty()) { handle_dropped_files({ p }); return; }
            }
            if (!pick_folder_) return;
            const std::string p = pick_folder_("Папка з track_001.wav або .bdshow");
            if (!p.empty()) { handle_dropped_files({ p }); }
        }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("files.loadrec", "Останній запис", Kind::Button, { x1 + 130.0f, y0 + 152.0f, 116.0f, 26.0f },
        [this] {
            const std::string p = e_.last_recording();
            if (!p.empty()) { std::string er; (void)e_.load_clips(p, er); st_ = e_.status(); build(); }
        }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("files.clear", "Очистити", Kind::Button, { x1 + 252.0f, y0 + 152.0f, 84.0f, 26.0f },
        [this] { e_.clear_clips(); st_ = e_.status(); build(); }, nullptr, { 0, 0, 0, 0 }, 6.0f, ov);

    /* ARCH-06: Broadcast Cartwall-64, Smart Ducking (-12 dB), Scene Morph & Tactile Surfaces (UA / EN) */
    add("cart.pad.0", tr("Пад 1: One-Shot", "Pad 1: One-Shot"), Kind::Button, { x1 + 12.0f, y0 + 298.0f, 118.0f, 26.0f },
        [this] { e_.cartwall().trigger_pad(0u); ++cart_triggers_; ++view_epoch_; build(); },
        [this] { return e_.cartwall().is_pad_playing(0u); }, P.green, 6.0f, ov);
    add("cart.pad.1", tr("Пад 2: Loop", "Pad 2: Loop"), Kind::Button, { x1 + 136.0f, y0 + 298.0f, 96.0f, 26.0f },
        [this] { e_.cartwall().trigger_pad(1u); ++cart_triggers_; ++view_epoch_; build(); },
        [this] { return e_.cartwall().is_pad_playing(1u); }, P.blue, 6.0f, ov);
    add("cart.pad.49", tr("Stinger #50", "Stinger #50"), Kind::Danger, { x1 + 238.0f, y0 + 298.0f, 96.0f, 26.0f },
        [this] { e_.cartwall().trigger_pad(lanvid::audio::kCartwallStingerIdx); ++cart_triggers_; ++view_epoch_; build(); },
        [this] { return e_.cartwall().stinger_active(); }, P.red, 6.0f, ov);
    add("cart.stop", tr("Стоп Пади", "Stop Pads"), Kind::Button, { x1 + 340.0f, y0 + 298.0f, 84.0f, 26.0f },
        [this] { e_.cartwall().stop_all(); ++cart_triggers_; ++view_epoch_; build(); },
        nullptr, { 0, 0, 0, 0 }, 6.0f, ov);

    add("cart.duck", tr("Duck -12 dB", "Duck -12 dB"), Kind::Toggle, { x1 + 12.0f, y0 + 330.0f, 102.0f, 26.0f },
        [this] { e_.cartwall().set_smart_ducking(!e_.cartwall().smart_ducking_enabled(), -12.0f); ++view_epoch_; build(); },
        [this] { return e_.cartwall().smart_ducking_enabled(); }, P.amber, 6.0f, ov);
    add("scene.morph.0", tr("Сцена 1 (1.5s)", "Scene 1 (1.5s)"), Kind::Button, { x1 + 120.0f, y0 + 330.0f, 106.0f, 26.0f },
        [this] { (void)e_.start_scene_morph(0u, 1.5f); ++scene_morph_clicks_; ++view_epoch_; build(); },
        [this] { return e_.scene_morpher().is_active() && e_.scene_morpher().target_scene() == 0u; }, P.cyan, 6.0f, ov);
    add("scene.morph.1", tr("Сцена 2 (1.5s)", "Scene 2 (1.5s)"), Kind::Button, { x1 + 232.0f, y0 + 330.0f, 106.0f, 26.0f },
        [this] { (void)e_.start_scene_morph(1u, 1.5f); ++scene_morph_clicks_; ++view_epoch_; build(); },
        [this] { return e_.scene_morpher().is_active() && e_.scene_morpher().target_scene() == 1u; }, P.cyan, 6.0f, ov);
    add("ui.lang", lang_en_ ? "Мова: EN" : "Мова: UA", Kind::Toggle, { x1 + 344.0f, y0 + 330.0f, 80.0f, 26.0f },
        [this] { lang_en_ = !lang_en_; ++view_epoch_; build(); },
        [this] { return lang_en_; }, P.blue, 6.0f, ov);

    add("surf.mcu", tr("MCU MIDI", "MCU MIDI"), Kind::Toggle, { x1 + 12.0f, y0 + 362.0f, 118.0f, 26.0f },
        [this] { surf_mcu_on_ = !surf_mcu_on_; ++view_epoch_; build(); },
        [this] { return surf_mcu_on_; }, P.green, 6.0f, ov);
    add("surf.osc", tr("OSC :9000", "OSC :9000"), Kind::Toggle, { x1 + 136.0f, y0 + 362.0f, 118.0f, 26.0f },
        [this] { surf_osc_on_ = !surf_osc_on_; ++view_epoch_; build(); },
        [this] { return surf_osc_on_; }, P.green, 6.0f, ov);
    add("surf.hid", tr("HID Панель", "HID Panel"), Kind::Toggle, { x1 + 260.0f, y0 + 362.0f, 118.0f, 26.0f },
        [this] { surf_hid_on_ = !surf_hid_on_; ++view_epoch_; build(); },
        [this] { return surf_hid_on_; }, P.green, 6.0f, ov);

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

    /* Sovereign Flight Recorder Diagnostics (Policy Toggle + .lvdiag Export) */
    const bool diag_on = (lv_diag_is_enabled_fast() != 0);
    add("diag.policy", diag_on ? "Діагностика: ON" : "Діагностика: OFF", Kind::Toggle,
        { x2 + 12.0f, y0 + 318.0f, 134.0f, 26.0f },
        [this] {
            const int next = (lv_diag_is_enabled_fast() != 0) ? 0 : 1;
            (void)lv_diag_set_policy_enabled(next);
            ++view_epoch_;
            say(next ? "Діагностика (Flight Recorder): ON" : "Діагностика (Flight Recorder): OFF");
            build();
        },
        [] { return lv_diag_is_enabled_fast() != 0; }, P.green, 6.0f, ov);
    add("diag.export", "Експортувати діагностику (.lvdiag)", Kind::Button,
        { x2 + 152.0f, y0 + 318.0f, 234.0f, 26.0f },
        [this] {
            ++diag_export_clicks_;
            ++view_epoch_;
            const std::string base_dir = e_.config().rec_dir.empty()
                ? lanvid::fs::user_documents_dir("BroadcastDAW/Recordings")
                : e_.config().rec_dir;
            const std::string out_path = base_dir + "/BroadcastDAW_diagnostics.lvdiag";
            const int ok = lv_diag_export_report(out_path.c_str(), "{\"app\":\"BroadcastDAW\"}");
            say(ok ? "Діагностику збережено (.lvdiag)" : "Помилка експорту діагностики");
            build();
        },
        nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("diag.studio_bundle", "Зібрати діагностику студії (studio_bundle.lvdiag)", Kind::Button,
        { x2 + 12.0f, y0 + 350.0f, 374.0f, 26.0f },
        [this] {
            ++diag_bundle_clicks_;
            ++view_epoch_;
            const std::string base_dir = e_.config().rec_dir.empty()
                ? lanvid::fs::user_documents_dir("BroadcastDAW/Recordings")
                : e_.config().rec_dir;
            const std::string out_path = base_dir + "/studio_bundle.lvdiag";
            std::vector<daw::diag::StudioPeer> peers;
            if (!tandem_ip_text_.empty()) {
                peers.push_back({ "chronoos_stagebox", "ChronoOS Stagebox", tandem_ip_text_, 8080u, true });
            }
            if (!peer_text_.empty()) {
                peers.push_back({ "cfab_peer", "CrossLink Peer", peer_text_, 8080u, true });
                peers.push_back({ "lvsp_peer", "LVSP Peer", peer_text_, 5029u, false });
            }
            const auto res = daw::diag::collect_studio_bundle(out_path, peers, 80);
            say(res.ok ? "studio_bundle.lvdiag збережено" : "Помилка збору studio_bundle.lvdiag");
            build();
        },
        nullptr, { 0, 0, 0, 0 }, 6.0f, ov);

    /* Step 2.1C: Independent Input & Output Audio Interface Selectors + Buffer + ASIO Control Panel */
    auto ep_short_lbl = [](const io::EndpointConfig &ep, const std::string &fallback) -> std::string {
        std::string s;
        switch (ep.kind) {
        case io::EndpointKind::Disabled: s = "Вимкнено"; break;
        case io::EndpointKind::CrossLink: s = "CrossLink (256×256)"; break;
        case io::EndpointKind::WasapiLoopback: s = ep.id.empty() ? "Loopback (ПК)" : ("LB: " + ep.id); break;
        case io::EndpointKind::Asio: s = "ASIO: " + (ep.id.empty() ? "Driver" : ep.id); break;
        case io::EndpointKind::WasapiCapture:
        case io::EndpointKind::WasapiRender: s = ep.id.empty() ? fallback : ep.id; break;
        }
        auto utf8_trunc = [](const std::string &in, size_t max_cp) -> std::string {
            size_t cp = 0u;
            size_t i = 0u;
            while (i < in.size()) {
                const unsigned char b = static_cast<unsigned char>(in[i]);
                size_t clen = 1u;
                if ((b & 0xE0u) == 0xC0u) clen = 2u;
                else if ((b & 0xF0u) == 0xE0u) clen = 3u;
                else if ((b & 0xF8u) == 0xF0u) clen = 4u;
                if (i + clen > in.size()) break;
                if (cp >= max_cp) return in.substr(0u, i) + "…";
                i += clen;
                ++cp;
            }
            return in;
        };
        return utf8_trunc(s, 12u);
    };
    const std::string in_btn_lbl  = "Вхід: "  + ep_short_lbl(session_.input_ep,  "Системний") + " ▾";
    const std::string out_btn_lbl = "Вихід: " + ep_short_lbl(session_.output_ep, "Системний") + " ▾";
    add("audio.in_dev", in_btn_lbl, Kind::Button, { x2 + 12.0f, y0 + 382.0f, 114.0f, 26.0f },
        [this] {
            refresh_audio_endpoints();
            popover_ = (popover_ == PopoverKind::AudioMenu) ? PopoverKind::None : PopoverKind::AudioMenu;
            ++view_epoch_;
            build();
        },
        [this] { return popover_ == PopoverKind::AudioMenu || session_.clock == ClockMode::AudioDevice; }, P.cyan, 6.0f, ov);
    add("audio.out_dev", out_btn_lbl, Kind::Button, { x2 + 130.0f, y0 + 382.0f, 114.0f, 26.0f },
        [this] {
            refresh_audio_endpoints();
            popover_ = (popover_ == PopoverKind::AudioMenu) ? PopoverKind::None : PopoverKind::AudioMenu;
            ++view_epoch_;
            build();
        },
        [this] { return popover_ == PopoverKind::AudioMenu || session_.clock == ClockMode::AudioDevice; }, P.green, 6.0f, ov);
    add("audio.buf", std::to_string(session_.block) + " smp", Kind::Button, { x2 + 248.0f, y0 + 382.0f, 62.0f, 26.0f },
        [this] {
            if (session_.block <= 64u) session_.block = 128u;
            else if (session_.block <= 128u) session_.block = 256u;
            else if (session_.block <= 256u) session_.block = 512u;
            else session_.block = 64u;
            if (persist_audio_pref_) {
                (void)Engine::save_audio_device_pref(session_);
            }
            if (e_.config().clock != ClockMode::Manual) {
                restart();
            }
            ++view_epoch_;
            build();
        },
        nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
    add("audio.panel", e_.audio_device_is_asio() ? "Панель ASIO" : "Оновити", Kind::Button, { x2 + 314.0f, y0 + 382.0f, 72.0f, 26.0f },
        [this] {
            ++audio_panel_clicks_;
            if (e_.audio_device_is_asio()) {
                if (!e_.open_asio_control_panel()) say("ASIO панель недоступна");
            } else {
                refresh_audio_endpoints();
                say("Список ASIO/WASAPI пристроїв оновлено");
            }
            ++view_epoch_;
            build();
        },
        nullptr, { 0, 0, 0, 0 }, 6.0f, ov);
}

/* ============================================================================
 * POPOVERS & POPUP MODALS (WITH ⤢ НА ВЕСЬ ЕКРАН)
 * ============================================================================ */

void DawUi::build_popover() {
    const Palette &P = palette(dark_theme_);
    if (popover_ == PopoverKind::TrackInMenu) {
        const uint32_t ti = std::min<uint32_t>(io_menu_track_, kMaxTracks - 1u);
        const float pop_w = 296.0f;
        const float pop_h = 278.0f;
        popover_rect_ = { std::clamp(w_ * 0.25f, 16.0f, std::max(16.0f, w_ - pop_w - 16.0f)), kTopBarH + kSubBarH + 24.0f, pop_w, pop_h };
        const float px = popover_rect_.x + 8.0f;
        const float pw = popover_rect_.w - 16.0f;
        float y = popover_rect_.y + 26.0f;
        auto add_in = [&](const char *id, const std::string &lbl, std::function<void()> act, bool on, Color acc = { 0, 0, 0, 0 }) {
            add(id, (on ? "✓ " : "  ") + lbl, Kind::Slot, { px, y, pw, 25.0f }, std::move(act), [on] { return on; }, acc, 5.0f, true);
            y += 27.0f;
        };
        const auto &cr = plan_.ch[ti];
        const uint8_t tg = e_.track(ti).test_gen_mode.load();
        const auto in_names = e_.device_input_names();
        auto ch_nm = [&](uint16_t c) { return (c < in_names.size() && !in_names[c].empty()) ? in_names[c] : ("HW In " + std::to_string(c + 1u)); };
        add_in("tin.none", "Вимкнено (Немає входу)", [this, ti] {
            e_.track(ti).test_gen_mode.store(0u);
            e_.set_input(ti, InKind::None, 0u);
            popover_ = PopoverKind::None; plan_ = e_.plan_copy(); ++view_epoch_; build();
        }, cr.in_kind == static_cast<uint8_t>(InKind::None) && tg == 0u);
        add_in("tin.hw1", ch_nm(0u) + " (Моно)", [this, ti] {
            e_.track(ti).test_gen_mode.store(0u);
            e_.set_input(ti, InKind::Hw, 0u);
            e_.set_input_matrix(ti, InputMatrix::Mono);
            popover_ = PopoverKind::None; plan_ = e_.plan_copy(); ++view_epoch_; build();
        }, cr.in_kind == static_cast<uint8_t>(InKind::Hw) && cr.in_ch == 0u && cr.in_matrix == static_cast<uint8_t>(InputMatrix::Mono), P.green);
        add_in("tin.hw2", ch_nm(1u) + " (Моно)", [this, ti] {
            e_.track(ti).test_gen_mode.store(0u);
            e_.set_input(ti, InKind::Hw, 1u);
            e_.set_input_matrix(ti, InputMatrix::Mono);
            popover_ = PopoverKind::None; plan_ = e_.plan_copy(); ++view_epoch_; build();
        }, cr.in_kind == static_cast<uint8_t>(InKind::Hw) && cr.in_ch == 1u && cr.in_matrix == static_cast<uint8_t>(InputMatrix::Mono), P.green);
        add_in("tin.hw12", "HW In 1+2 (Стерео)", [this, ti] {
            e_.track(ti).test_gen_mode.store(0u);
            e_.set_input(ti, InKind::Hw, 0u);
            e_.set_input_matrix(ti, InputMatrix::StereoLR);
            popover_ = PopoverKind::None; plan_ = e_.plan_copy(); ++view_epoch_; build();
        }, cr.in_kind == static_cast<uint8_t>(InKind::Hw) && cr.in_ch == 0u && cr.in_matrix == static_cast<uint8_t>(InputMatrix::StereoLR), P.cyan);
        add_in("tin.hw34", "HW In 3+4 (Стерео)", [this, ti] {
            e_.track(ti).test_gen_mode.store(0u);
            e_.set_input(ti, InKind::Hw, 2u);
            e_.set_input_matrix(ti, InputMatrix::StereoLR);
            popover_ = PopoverKind::None; plan_ = e_.plan_copy(); ++view_epoch_; build();
        }, cr.in_kind == static_cast<uint8_t>(InKind::Hw) && cr.in_ch == 2u, P.cyan);
        add_in("tin.loopback", "Loopback (Звук ПК)", [this, ti] {
            e_.track(ti).test_gen_mode.store(0u);
            session_.input_ep = { io::EndpointKind::WasapiLoopback, "" };
            if (!session_.use_split_io) {
                session_.output_ep = { io::EndpointKind::WasapiRender, session_.device };
            }
            apply_split_audio_endpoints();
            e_.set_input(ti, InKind::Hw, 0u);
            e_.set_input_matrix(ti, InputMatrix::StereoLR);
            popover_ = PopoverKind::None;
            plan_ = e_.plan_copy(); ++view_epoch_;
            say(e_.audio_device_is_loopback_same_as_output()
                ? "Loopback (Звук ПК) активний (анти-петля ON: вихід на той самий пристрій приглушено)"
                : "Loopback (Звук ПК) активний (вихід на інший пристрій працює без приглушення)");
            build();
        }, e_.audio_device_is_loopback(), P.amber);
        add_in("tin.cl", "CrossLink In #" + std::to_string(ti + 1u), [this, ti] {
            e_.track(ti).test_gen_mode.store(0u);
            e_.set_input(ti, InKind::CrossLink, static_cast<uint16_t>(ti));
            popover_ = PopoverKind::None; plan_ = e_.plan_copy(); ++view_epoch_; build();
        }, cr.in_kind == static_cast<uint8_t>(InKind::CrossLink), P.blue);
        add_in("tin.gen1k", "Тест: Синус 1 кГц (-18 dBFS)", [this, ti] {
            if (e_.on_air()) { say("Генератор заблоковано в ON AIR"); return; }
            e_.track(ti).test_gen_mode.store(1u);
            popover_ = PopoverKind::None; ++view_epoch_; build();
        }, tg == 1u, P.purple);
        add_in("tin.genpink", "Тест: Рожевий шум (-20 dBFS)", [this, ti] {
            if (e_.on_air()) { say("Генератор заблоковано в ON AIR"); return; }
            e_.track(ti).test_gen_mode.store(2u);
            popover_ = PopoverKind::None; ++view_epoch_; build();
        }, tg == 2u, P.purple);
    } else if (popover_ == PopoverKind::TrackOutMenu) {
        const uint32_t ti = std::min<uint32_t>(io_menu_track_, kMaxTracks - 1u);
        const float pop_w = 264.0f;
        const float pop_h = 250.0f;
        popover_rect_ = { std::clamp(w_ * 0.30f, 16.0f, std::max(16.0f, w_ - pop_w - 16.0f)), kTopBarH + kSubBarH + 40.0f, pop_w, pop_h };
        const float px = popover_rect_.x + 8.0f;
        const float pw = popover_rect_.w - 16.0f;
        float y = popover_rect_.y + 26.0f;
        auto add_out = [&](const char *id, const std::string &lbl, std::function<void()> act, bool on, Color acc = { 0, 0, 0, 0 }) {
            add(id, (on ? "✓ " : "  ") + lbl, Kind::Slot, { px, y, pw, 25.0f }, std::move(act), [on] { return on; }, acc, 5.0f, true);
            y += 27.0f;
        };
        const auto &cr = plan_.ch[ti];
        const bool was_clean = cr.clean;
        add_out("tout.pgm", "Main 1 (PGM)", [this, ti] {
            e_.set_stem(ti, 0u); e_.set_pgm(ti, true); e_.set_direct(ti, Dest{ static_cast<uint8_t>(DestKind::None), 0u });
            popover_ = PopoverKind::None; plan_ = e_.plan_copy(); ++view_epoch_; build();
        }, cr.pgm && cr.stem == 0u && cr.direct.kind == static_cast<uint8_t>(DestKind::None), P.blue);
        add_out("tout.clean", "Main 2 (Clean Feed / M&E)", [this, ti, was_clean] {
            e_.set_clean(ti, !was_clean);
            popover_ = PopoverKind::None; plan_ = e_.plan_copy(); ++view_epoch_; build();
        }, cr.clean, P.green);
        for (uint8_t s = 1u; s <= 4u; ++s) {
            add_out(("tout.sub." + std::to_string(s)).c_str(), std::string("Підгрупа Sub ") + std::to_string(s) + " (" + kStemNames[s - 1u] + ")", [this, ti, s] {
                e_.set_stem(ti, s); e_.set_direct(ti, Dest{ static_cast<uint8_t>(DestKind::None), 0u });
                popover_ = PopoverKind::None; plan_ = e_.plan_copy(); ++view_epoch_; build();
            }, cr.stem == s, P.cyan);
        }
        const auto out_names = e_.device_output_names();
        auto out_pair = [&](uint16_t c, const char *fb) -> std::string {
            if (c + 1u < out_names.size() && !out_names[c].empty())
                return out_names[c] + " / " + out_names[c + 1u];
            return fb;
        };
        add_out("tout.hw12", "Прямий: " + out_pair(0u, "HW Out 1+2"), [this, ti] {
            e_.set_direct(ti, Dest{ static_cast<uint8_t>(DestKind::Hw), 0u });
            popover_ = PopoverKind::None; plan_ = e_.plan_copy(); ++view_epoch_; build();
        }, cr.direct.kind == static_cast<uint8_t>(DestKind::Hw) && cr.direct.ch == 0u, P.amber);
        add_out("tout.cl1", "Прямий CrossLink Out 1", [this, ti] {
            e_.set_direct(ti, Dest{ static_cast<uint8_t>(DestKind::CrossLink), static_cast<uint16_t>(ti) });
            popover_ = PopoverKind::None; plan_ = e_.plan_copy(); ++view_epoch_; build();
        }, cr.direct.kind == static_cast<uint8_t>(DestKind::CrossLink), P.purple);
    } else if (popover_ == PopoverKind::MasterOutMenu) {
        constexpr size_t kVisPairs = 8u;
        constexpr size_t kTotalPairs = kMaxIo / 2u; /* 128 stereo pairs: 1–2 .. 255–256 */
        constexpr size_t kMaxScroll = kTotalPairs - kVisPairs;
        if (master_out_scroll_ > kMaxScroll) master_out_scroll_ = kMaxScroll;
        const float pop_w = 294.0f;
        const float pop_h = 382.0f;
        const float pop_x = (master_out_anchor_x_ >= 0.0f)
            ? std::clamp(master_out_anchor_x_, 16.0f, std::max(16.0f, w_ - pop_w - 16.0f))
            : std::max(16.0f, w_ - pop_w - 20.0f);
        const float pop_y = (master_out_anchor_x_ >= 0.0f) ? (kTopBarH + 4.0f) : (kTopBarH + kSubBarH + 34.0f);
        popover_rect_ = { pop_x, pop_y, pop_w, pop_h };
        const float px = popover_rect_.x + 8.0f;
        const float pw = popover_rect_.w - 16.0f;
        float y = popover_rect_.y + 26.0f;
        const auto &md = plan_.bus[kBusPgm].dest;
        auto add_mo = [&](const char *id, const std::string &lbl, DestKind dk, uint16_t ch, Color acc) {
            const bool on = (md.kind == static_cast<uint8_t>(dk) && md.ch == ch);
            add(id, (on ? "✓ " : "  ") + lbl, Kind::Slot, { px, y, pw, 24.0f }, [this, dk, ch, lbl] {
                if (dk == DestKind::CrossLink) master_cl_pair_ch_ = ch;
                e_.set_bus_dest(kBusPgm, Dest{ static_cast<uint8_t>(dk), ch });
                e_.flush_routing();
                popover_ = PopoverKind::None;
                plan_ = e_.plan_copy();
                project_dirty_ = true;
                ++view_epoch_;
                say("Майстер-вихід: " + lbl);
                build();
            }, [on] { return on; }, acc, 5.0f, true);
            y += 26.0f;
        };
        const auto out_names = e_.device_output_names();
        auto mout_lbl = [&](uint16_t c, const char *fb) -> std::string {
            if (c + 1u < out_names.size() && !out_names[c].empty())
                return out_names[c] + " + " + out_names[c + 1u];
            return fb;
        };
        add_mo("mout.hw12", mout_lbl(0u, "HW Out 1–2 (Main L/R)"), DestKind::Hw, 0u, P.green);
        add_mo("mout.hw34", mout_lbl(2u, "HW Out 3–4"),            DestKind::Hw, 2u, P.cyan);
        add_mo("mout.hw56", mout_lbl(4u, "HW Out 5–6"),            DestKind::Hw, 4u, P.cyan);

        y += 20.0f; /* Section label drawn in draw_popover() */
        add("mout.cl.up", "▲ Вгору", Kind::Button, { px, y, (pw - 6.0f) * 0.5f, 22.0f },
            [this] { if (master_out_scroll_ > 0u) { --master_out_scroll_; ++view_epoch_; build(); } },
            nullptr, { 0, 0, 0, 0 }, 4.0f, true);
        add("mout.cl.dn", "▼ Вниз (1–256)", Kind::Button, { px + (pw + 6.0f) * 0.5f, y, (pw - 6.0f) * 0.5f, 22.0f },
            [this] { if (master_out_scroll_ < kMaxScroll) { ++master_out_scroll_; ++view_epoch_; build(); } },
            nullptr, { 0, 0, 0, 0 }, 4.0f, true);
        y += 26.0f;

        const float row_w = pw - 8.0f; /* 8px reserved for scrollbar */
        for (size_t i = 0u; i < kVisPairs; ++i) {
            const size_t pair_idx = master_out_scroll_ + i;
            const uint16_t ch = static_cast<uint16_t>(pair_idx * 2u);
            const bool on = (md.kind == static_cast<uint8_t>(DestKind::CrossLink) && md.ch == ch);
            const std::string pair_lbl = "Канали CrossLink " + std::to_string(ch + 1u) + "–" + std::to_string(ch + 2u);
            add("mout.cl." + std::to_string(i), (on ? "✓ " : "  ") + pair_lbl, Kind::Slot,
                { px, y, row_w, 24.0f },
                [this, ch, pair_lbl] {
                    master_cl_pair_ch_ = ch;
                    e_.set_bus_dest(kBusPgm, Dest{ static_cast<uint8_t>(DestKind::CrossLink), ch });
                    e_.flush_routing();
                    popover_ = PopoverKind::None;
                    plan_ = e_.plan_copy();
                    project_dirty_ = true;
                    ++view_epoch_;
                    say("Майстер-вихід: " + pair_lbl);
                    build();
                },
                [on] { return on; }, P.cyan, 5.0f, true);
            y += 26.0f;
        }
        add("mout.close", "Закрити", Kind::Button, { px, y + 2.0f, pw, 22.0f },
            [this] { popover_ = PopoverKind::None; ++view_epoch_; build(); }, nullptr, { 0, 0, 0, 0 }, 5.0f, true);
    } else if (popover_ == PopoverKind::AudioMenu) {
        if (input_devices_.empty() || output_devices_.empty()) refresh_audio_endpoints();
        constexpr size_t kVisibleRows = 8u;
        const size_t in_total  = input_devices_.size();
        const size_t out_total = output_devices_.size();
        const size_t in_max_sc  = (in_total > kVisibleRows)  ? (in_total - kVisibleRows)  : 0u;
        const size_t out_max_sc = (out_total > kVisibleRows) ? (out_total - kVisibleRows) : 0u;
        if (aud_in_scroll_ > in_max_sc)   aud_in_scroll_  = in_max_sc;
        if (aud_out_scroll_ > out_max_sc) aud_out_scroll_ = out_max_sc;
        const size_t in_n  = std::min<size_t>(in_total - aud_in_scroll_, kVisibleRows);
        const size_t out_n = std::min<size_t>(out_total - aud_out_scroll_, kVisibleRows);
        const size_t rows  = std::max<size_t>(std::max<size_t>(in_n, out_n), 1u);
        const float pop_w  = std::min<float>(620.0f, std::max<float>(380.0f, w_ - 24.0f));
        const float pop_h  = 46.0f + static_cast<float>(rows) * 26.0f + 104.0f;
        const float pop_x  = std::clamp(topbar_right_start_x_ - 160.0f, 12.0f, std::max(12.0f, w_ - pop_w - 12.0f));
        popover_rect_      = { pop_x, kTopBarH + 4.0f, pop_w, pop_h };
        const float px     = popover_rect_.x + 8.0f;
        const float pw     = popover_rect_.w - 16.0f;
        const float col_w  = (pw - 12.0f) * 0.5f;
        const float list_y = popover_rect_.y + 44.0f;

        /* Compact ▲ / ▼ scroll buttons for each column */
        add("aud.in.up", "▲", Kind::Button, { px + col_w - 44.0f, popover_rect_.y + 22.0f, 20.0f, 18.0f },
            [this] { if (aud_in_scroll_ > 0u) { --aud_in_scroll_; ++view_epoch_; build(); } },
            nullptr, { 0, 0, 0, 0 }, 4.0f, true);
        add("aud.in.dn", "▼", Kind::Button, { px + col_w - 22.0f, popover_rect_.y + 22.0f, 20.0f, 18.0f },
            [this, in_max_sc] { if (aud_in_scroll_ < in_max_sc) { ++aud_in_scroll_; ++view_epoch_; build(); } },
            nullptr, { 0, 0, 0, 0 }, 4.0f, true);
        add("aud.out.up", "▲", Kind::Button, { px + col_w + 12.0f + col_w - 44.0f, popover_rect_.y + 22.0f, 20.0f, 18.0f },
            [this] { if (aud_out_scroll_ > 0u) { --aud_out_scroll_; ++view_epoch_; build(); } },
            nullptr, { 0, 0, 0, 0 }, 4.0f, true);
        add("aud.out.dn", "▼", Kind::Button, { px + col_w + 12.0f + col_w - 22.0f, popover_rect_.y + 22.0f, 20.0f, 18.0f },
            [this, out_max_sc] { if (aud_out_scroll_ < out_max_sc) { ++aud_out_scroll_; ++view_epoch_; build(); } },
            nullptr, { 0, 0, 0, 0 }, 4.0f, true);

        auto fmt_item = [](const io::DeviceInfo &di, bool sel) -> std::string {
            std::string tag;
            if (di.endpoint_kind == io::EndpointKind::Asio) tag = "ASIO: ";
            std::string s = (sel ? "✓ " : (di.unplugged ? "○ " : "  ")) + tag + di.name;
            /* Safe UTF-8 truncation by codepoints */
            size_t cp = 0u, pos = 0u;
            while (pos < s.size() && cp < 34u) {
                const unsigned char ch = static_cast<unsigned char>(s[pos]);
                pos += (ch < 0x80u) ? 1u : ((ch & 0xE0u) == 0xC0u ? 2u : ((ch & 0xF0u) == 0xE0u ? 3u : 4u));
                ++cp;
            }
            if (pos < s.size()) s = s.substr(0u, pos) + "…";
            return s;
        };

        const float item_w = col_w - 8.0f; /* leave 8px for scrollbar */
        for (size_t i = 0; i < in_n; ++i) {
            const size_t real_i = aud_in_scroll_ + i;
            const auto &di = input_devices_[real_i];
            const bool is_sel = !di.unplugged &&
                (session_.input_ep.kind == di.endpoint_kind &&
                 (session_.input_ep.id == di.endpoint_id || (session_.input_ep.id.empty() && di.is_default)));
            const Color acc = di.unplugged ? P.text_muted
                            : ((di.endpoint_kind == io::EndpointKind::Asio || di.endpoint_kind == io::EndpointKind::CrossLink) ? P.cyan
                            : (di.endpoint_kind == io::EndpointKind::WasapiLoopback ? P.amber : P.green));
            add("aud.in." + std::to_string(i), fmt_item(di, is_sel), Kind::Slot,
                { px, list_y + static_cast<float>(i) * 26.0f, item_w, 24.0f },
                [this, di] {
                    if (di.unplugged) {
                        say("Порт не підключено у Windows (вставте штекер у роз'єм карти)");
                        return;
                    }
                    if (di.endpoint_kind == io::EndpointKind::CrossLink) {
                        session_.input_ep  = { io::EndpointKind::CrossLink, "" };
                        session_.output_ep = { io::EndpointKind::CrossLink, "" };
                        popover_ = PopoverKind::None;
                        apply_split_audio_endpoints();
                        say("Аудіопристрій: CrossLink (256×256) · Майстер CL " +
                            std::to_string(master_cl_pair_ch_ + 1u) + "–" + std::to_string(master_cl_pair_ch_ + 2u));
                    } else {
                        session_.input_ep = { di.endpoint_kind, di.endpoint_id };
                        apply_split_audio_endpoints();
                        say("Вхідний інтерфейс: " + di.name);
                    }
                    ++view_epoch_;
                    build();
                },
                [is_sel] { return is_sel; }, acc, 5.0f, true);
        }
        for (size_t i = 0; i < out_n; ++i) {
            const size_t real_i = aud_out_scroll_ + i;
            const auto &di = output_devices_[real_i];
            const bool is_sel = !di.unplugged &&
                (session_.output_ep.kind == di.endpoint_kind &&
                 (session_.output_ep.id == di.endpoint_id || (session_.output_ep.id.empty() && di.is_default)));
            const Color acc = di.unplugged ? P.text_muted
                            : ((di.endpoint_kind == io::EndpointKind::Asio || di.endpoint_kind == io::EndpointKind::CrossLink) ? P.cyan : P.green);
            add("aud.out." + std::to_string(i), fmt_item(di, is_sel), Kind::Slot,
                { px + col_w + 12.0f, list_y + static_cast<float>(i) * 26.0f, item_w, 24.0f },
                [this, di] {
                    if (di.unplugged) {
                        say("Порт не підключено у Windows (вставте штекер у роз'єм карти)");
                        return;
                    }
                    if (di.endpoint_kind == io::EndpointKind::CrossLink) {
                        session_.input_ep  = { io::EndpointKind::CrossLink, "" };
                        session_.output_ep = { io::EndpointKind::CrossLink, "" };
                        popover_ = PopoverKind::None;
                        apply_split_audio_endpoints();
                        say("Аудіопристрій: CrossLink (256×256) · Майстер CL " +
                            std::to_string(master_cl_pair_ch_ + 1u) + "–" + std::to_string(master_cl_pair_ch_ + 2u));
                    } else {
                        session_.output_ep = { di.endpoint_kind, di.endpoint_id };
                        apply_split_audio_endpoints();
                        say("Вихідний інтерфейс: " + di.name);
                    }
                    ++view_epoch_;
                    build();
                },
                [is_sel] { return is_sel; }, acc, 5.0f, true);
        }

        /* Leave 32px row below lists for live raw hardware input signal meter drawn in draw_popover() */
        float y = list_y + static_cast<float>(rows) * 26.0f + 36.0f;
        const uint32_t bufs[5] = { 64u, 128u, 256u, 512u, 1024u };
        const float bw = (pw - 16.0f) / 5.0f;
        for (int bi = 0; bi < 5; ++bi) {
            const uint32_t bsz = bufs[bi];
            add("aud.buf." + std::to_string(bsz), std::to_string(bsz) + " smp", Kind::Segment,
                { px + static_cast<float>(bi) * (bw + 4.0f), y, bw, 24.0f },
                [this, bsz] {
                    session_.block = bsz;
                    if (persist_audio_pref_) (void)Engine::save_audio_device_pref(session_);
                    if (e_.config().clock != ClockMode::Manual) restart();
                    ++view_epoch_;
                    build();
                },
                [this, bsz] { return session_.block == bsz; }, P.blue, 5.0f, true);
        }
        y += 30.0f;
        add("aud.panel", "Панель ASIO", Kind::Button, { px, y, pw * 0.5f - 4.0f, 26.0f },
            [this] {
                ++audio_panel_clicks_;
                if (!e_.open_asio_control_panel()) say("ASIO не активний (оберіть ASIO драйвер)");
                popover_ = PopoverKind::None;
                ++view_epoch_;
                build();
            }, nullptr, P.cyan, 6.0f, true);
        add("aud.refresh", "↻ Оновити пристрої", Kind::Button, { px + pw * 0.5f + 4.0f, y, pw * 0.5f - 4.0f, 26.0f },
            [this] {
                refresh_audio_endpoints();
                ++view_epoch_;
                build();
            }, nullptr, { 0, 0, 0, 0 }, 6.0f, true);
    } else if (popover_ == PopoverKind::Overflow) {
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
        popover_rect_ = { 430.0f, kTopBarH + kSubBarH + 6.0f, 248.0f, 260.0f };
        float y = popover_rect_.y + 26.0f;
        add("add.ch", "+ Новий Моно канал (M)", Kind::Slot, { popover_rect_.x + 8.0f, y, 232.0f, 26.0f },
            [this] { add_new_channel(false); }, nullptr, P.blue, 6.0f, true);
        y += 28.0f;
        add("add.ch.st", "+ Новий Стерео канал (ST)", Kind::Slot, { popover_rect_.x + 8.0f, y, 232.0f, 26.0f },
            [this] { add_new_channel(true); }, nullptr, P.cyan, 6.0f, true);
        y += 28.0f;
        const struct { const char *id; const char *lbl; StripType t; } items[6] = {
            { "add.stem", "+ Нова бас-шина (Bus/Stem)",StripType::Stem },
            { "add.dca",  "+ Нова DCA група",          StripType::Dca },
            { "add.vca",  "+ Нова VCA група",          StripType::Vca },
            { "add.aux",  "+ Новий Aux / IEM посил",   StripType::Aux },
            { "add.ret",  "+ Новий FX Send Return",    StripType::Return },
            { "add.mm",   "+ Нова шина Mix-Minus N-1", StripType::MixMinus },
        };
        for (const auto &it : items) {
            add(it.id, it.lbl, Kind::Slot, { popover_rect_.x + 8.0f, y, 232.0f, 26.0f },
                [this, t = it.t] { add_new_strip(t); }, nullptr, strip_type_color(it.t), 6.0f, true);
            y += 28.0f;
        }
    } else if (popover_ == PopoverKind::FileMenu) {
        popover_rect_ = { 152.0f, kTopBarH + 4.0f, 316.0f, 384.0f };
        const float px = popover_rect_.x + 8.0f;
        const float pw = popover_rect_.w - 16.0f;
        float y = popover_rect_.y + 26.0f;
        auto add_fm = [&](const char *id, const std::string &lbl, std::function<void()> act, Color acc = { 0, 0, 0, 0 }) {
            add(id, lbl, Kind::Slot, { px, y, pw, 26.0f }, std::move(act), nullptr, acc, 6.0f, true);
            y += 28.0f;
        };
        add_fm("file.new",          "Новий проєкт (Ctrl+N)",                      [this] { action_file_new(); }, P.blue);
        add_fm("file.open",         "Відкрити проєкт… (Ctrl+O)",                  [this] { action_file_open(); });
        add_fm("file.open_folder",  "Відкрити папку .bdshow…",                    [this] { action_file_open_folder(); });
        add_fm("file.recent",       "Останні проєкти (" + std::to_string(recent_projects_.size()) + ") ▸",
               [this] { popover_ = PopoverKind::RecentProjects; ++view_epoch_; build(); });
        y += 6.0f;
        add_fm("file.save",         "Зберегти проєкт (Ctrl+S)",                   [this] { action_file_save(false); }, P.green);
        add_fm("file.save_as",      "Зберегти проєкт як… (Ctrl+Shift+S)",         [this] { action_file_save(true); });
        add_fm("file.collect_media","Зібрати та упакувати медіа (Collect)…",      [this] { action_file_collect_media(); }, P.cyan);
        y += 6.0f;
        add_fm("file.import_audio", "Імпорт аудіофайлів (.wav, .bwf)… (Ctrl+I)",  [this] { action_file_import_audio(); });
        add_fm("file.import_flm",   "Імпорт проєкту Fairlight (.flm)…",           [this] { action_file_import_flm(); });
        add_fm("file.export_bounce","Експорт аудіо / Offline Bounce… (Ctrl+E)",   [this] { action_file_export_bounce(); });
        y += 6.0f;
        add_fm("file.rec_dirs",     "Папки запису (Primary / Mirror)…",           [this] { popover_ = PopoverKind::None; set_view(View::System); });
        add_fm("file.open_explorer","Відкрити папку проєктів у Провіднику",       [this] {
            popover_ = PopoverKind::None;
            const std::string dir = lanvid::fs::user_documents_dir("BroadcastDAW");
            if (open_explorer_) open_explorer_(dir);
            say("Папка проєктів: " + dir);
            ++view_epoch_; build();
        });
    } else if (popover_ == PopoverKind::RecentProjects) {
        const size_t n = std::min<size_t>(recent_projects_.size(), 8u);
        const float h = 92.0f + static_cast<float>(std::max<size_t>(1u, n)) * 28.0f;
        popover_rect_ = { 152.0f, kTopBarH + 4.0f, 340.0f, h };
        const float px = popover_rect_.x + 8.0f;
        const float pw = popover_rect_.w - 16.0f;
        float y = popover_rect_.y + 26.0f;
        if (n == 0u) {
            add("file.recent.empty", "(Немає останніх проєктів)", Kind::Slot, { px, y, pw, 26.0f },
                [this] { popover_ = PopoverKind::FileMenu; ++view_epoch_; build(); }, nullptr, { 0, 0, 0, 0 }, 6.0f, true);
            y += 28.0f;
        } else {
            for (size_t i = 0u; i < n; ++i) {
                const std::string path = recent_projects_[i];
                const std::string lbl = lanvid::fs::path_to_utf8(lanvid::fs::utf8_to_path(path).filename());
                add("file.recent." + std::to_string(i), lbl.empty() ? path : lbl, Kind::Slot, { px, y, pw, 26.0f },
                    [this, path] {
                        popover_ = PopoverKind::None;
                        std::string err;
                        if (load_project_from(path, err)) say("Відкрито проєкт: " + project_name_);
                        else say("Помилка відкриття: " + err);
                        build();
                    }, nullptr, P.blue, 6.0f, true);
                y += 28.0f;
            }
        }
        y += 4.0f;
        add("file.recent.clear", "Очистити список останніх", Kind::Slot, { px, y, pw, 24.0f },
            [this] { recent_projects_.clear(); save_recent_projects(); popover_ = PopoverKind::FileMenu; ++view_epoch_; build(); },
            nullptr, P.amber, 6.0f, true);
        y += 28.0f;
        add("file.recent.back", "← Назад у меню Файл", Kind::Slot, { px, y, pw, 24.0f },
            [this] { popover_ = PopoverKind::FileMenu; ++view_epoch_; build(); }, nullptr, { 0, 0, 0, 0 }, 6.0f, true);
    } else if (popover_ == PopoverKind::ConfirmNew) {
        popover_rect_ = { 152.0f, kTopBarH + 4.0f, 316.0f, 128.0f };
        const float px = popover_rect_.x + 8.0f;
        const float pw = popover_rect_.w - 16.0f;
        float y = popover_rect_.y + 28.0f;
        add("file.confirm_new.save", "Зберегти перед очищенням", Kind::Primary, { px, y, pw, 28.0f },
            [this] {
                popover_ = PopoverKind::None;
                action_file_save(false);
                if (!project_dirty_) new_project_reset();
            }, nullptr, P.green, 6.0f, true);
        y += 32.0f;
        add("file.confirm_new.discard", "Не зберігати (очистити проєкт)", Kind::Danger, { px, y, pw, 28.0f },
            [this] { popover_ = PopoverKind::None; new_project_reset(); }, nullptr, P.red, 6.0f, true);
        y += 32.0f;
        add("file.confirm_new.cancel", "Скасувати", Kind::Button, { px, y, pw, 26.0f },
            [this] { popover_ = PopoverKind::None; ++view_epoch_; build(); }, nullptr, { 0, 0, 0, 0 }, 6.0f, true);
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
    } else if (popover_ == PopoverKind::AddFxMenu) {
        constexpr size_t kVis = 8u;
        const std::vector<std::string> list = filtered_cfx_menu_names();
        const size_t total = list.size();
        const size_t max_sc = (total > kVis) ? (total - kVis) : 0u;
        if (fx_menu_scroll_ > max_sc) fx_menu_scroll_ = max_sc;
        const size_t rows = std::min<size_t>(kVis, total);
        const float ph = 114.0f + static_cast<float>(std::max<size_t>(rows, 1u)) * 26.0f;
        popover_rect_ = { std::clamp(w_ * 0.5f - 185.0f, 12.0f, std::max(12.0f, w_ - 382.0f)),
                          kTopBarH + kSubBarH + 8.0f, 370.0f, ph };
        const float px = popover_rect_.x + 8.0f;
        const float pw = popover_rect_.w - 16.0f;
        float y = popover_rect_.y + 26.0f;

        /* Category filter pills for the 50 ChronoFX (.cfx) studio capsules (0 ChainFX!) */
        static const char *const kCatLbl[7] = { "Усі (50)", "EQ", "Аналог", "Динам.", "Вокал", "Прост.", "Інстр." };
        const float cw = (pw - 18.0f) / 7.0f;
        for (uint8_t ci = 0u; ci < 7u; ++ci) {
            add("fxmenu.cat." + std::to_string(ci), kCatLbl[ci], Kind::Segment,
                { px + static_cast<float>(ci) * (cw + 3.0f), y, cw, 22.0f },
                [this, ci] { fx_menu_cat_ = ci; fx_menu_scroll_ = 0u; ++view_epoch_; build(); },
                [this, ci] { return fx_menu_cat_ == ci; }, P.green, 4.0f, true);
        }
        y += 26.0f;
        add("fxmenu.up", "▲ Вгору", Kind::Button, { px, y, (pw - 6.0f) * 0.5f, 22.0f },
            [this] { if (fx_menu_scroll_ > 0u) { --fx_menu_scroll_; ++view_epoch_; build(); } },
            nullptr, { 0, 0, 0, 0 }, 4.0f, true);
        add("fxmenu.dn", "▼ Вниз (" + std::to_string(total) + ")", Kind::Button, { px + (pw + 6.0f) * 0.5f, y, (pw - 6.0f) * 0.5f, 22.0f },
            [this, max_sc] { if (fx_menu_scroll_ < max_sc) { ++fx_menu_scroll_; ++view_epoch_; build(); } },
            nullptr, { 0, 0, 0, 0 }, 4.0f, true);
        y += 28.0f;
        for (size_t i = 0u; i < rows; ++i) {
            const std::string nm = list[fx_menu_scroll_ + i];
            const std::string lbl = nm + " · " + daw::cfx::cfx_plugin_category_ua(nm);
            add("fxmenu.item." + std::to_string(i), lbl, Kind::Slot, { px, y, pw, 24.0f },
                [this, nm] {
                    popover_ = PopoverKind::None;
                    add_track_fx_cfx(fx_menu_track_, nm);
                }, nullptr, P.green, 5.0f, true);
            y += 26.0f;
        }
        add("fxmenu.close", "Закрити", Kind::Button, { px, y + 2.0f, pw, 22.0f },
            [this] { popover_ = PopoverKind::None; ++view_epoch_; build(); }, nullptr, { 0, 0, 0, 0 }, 5.0f, true);
    } else if (popover_ == PopoverKind::AddSendMenu) {
        constexpr size_t kVis = 8u;
        constexpr size_t kTotalSends = kAux + kMixMinus + kStems + kAux; /* 16 + 8 + 8 + 16 = 48 */
        constexpr size_t max_sc = kTotalSends - kVis;
        if (send_menu_scroll_ > max_sc) send_menu_scroll_ = max_sc;
        const float ph = 86.0f + static_cast<float>(kVis) * 26.0f;
        popover_rect_ = { std::clamp(w_ * 0.5f - 150.0f, 12.0f, std::max(12.0f, w_ - 312.0f)),
                          kTopBarH + kSubBarH + 8.0f, 300.0f, ph };
        const float px = popover_rect_.x + 8.0f;
        const float pw = popover_rect_.w - 16.0f;
        float y = popover_rect_.y + 26.0f;
        add("sndmenu.up", "▲ Вгору", Kind::Button, { px, y, (pw - 6.0f) * 0.5f, 24.0f },
            [this] { if (send_menu_scroll_ > 0u) { --send_menu_scroll_; ++view_epoch_; build(); } },
            nullptr, { 0, 0, 0, 0 }, 5.0f, true);
        add("sndmenu.dn", "▼ Вниз", Kind::Button, { px + (pw + 6.0f) * 0.5f, y, (pw - 6.0f) * 0.5f, 24.0f },
            [this] { if (send_menu_scroll_ < max_sc) { ++send_menu_scroll_; ++view_epoch_; build(); } },
            nullptr, { 0, 0, 0, 0 }, 5.0f, true);
        y += 30.0f;
        for (size_t i = 0u; i < kVis; ++i) {
            const size_t g = send_menu_scroll_ + i;
            SendTargetKind sk = SendTargetKind::Aux;
            uint32_t bidx = 0u;
            std::string lbl;
            Color scol = P.amber;
            if (g < kAux) {
                sk = SendTargetKind::Aux; bidx = static_cast<uint32_t>(g);
                lbl = "Aux " + std::to_string(bidx + 1u);
                scol = P.amber;
            } else if (g < kAux + kMixMinus) {
                sk = SendTargetKind::MixMinus; bidx = static_cast<uint32_t>(g - kAux);
                lbl = "Mix-Minus " + std::to_string(bidx + 1u);
                scol = P.blue;
            } else if (g < kAux + kMixMinus + kStems) {
                sk = SendTargetKind::Stem; bidx = static_cast<uint32_t>(g - kAux - kMixMinus);
                lbl = "Sub / Стем " + std::to_string(bidx + 1u);
                scol = P.green;
            } else {
                sk = SendTargetKind::Iem; bidx = static_cast<uint32_t>(g - kAux - kMixMinus - kStems);
                lbl = "IEM " + std::to_string(bidx + 1u);
                scol = P.purple;
            }
            add("sndmenu.item." + std::to_string(i), lbl, Kind::Slot, { px, y, pw, 24.0f },
                [this, sk, bidx] {
                    popover_ = PopoverKind::None;
                    add_track_send(send_menu_track_, sk, bidx, -6.0f, false);
                }, nullptr, scol, 5.0f, true);
            y += 26.0f;
        }
        add("sndmenu.close", "Закрити", Kind::Button, { px, y + 2.0f, pw, 22.0f },
            [this] { popover_ = PopoverKind::None; ++view_epoch_; build(); }, nullptr, { 0, 0, 0, 0 }, 5.0f, true);
    } else if (popover_ == PopoverKind::TrackModMenu) {
        const uint32_t t = mod_menu_track_ % kMaxTracks;
        popover_rect_ = { std::clamp(w_ * 0.5f - 135.0f, 12.0f, std::max(12.0f, w_ - 282.0f)),
                          kTopBarH + kSubBarH + 8.0f, 270.0f, 174.0f };
        const float px = popover_rect_.x + 8.0f;
        const float pw = popover_rect_.w - 16.0f;
        float y = popover_rect_.y + 26.0f;
        add("modmenu.eq", (ch_mod_eq_[t] ? "☑ " : "☐ ") + std::string("Модуль EQ (Крива + 8-смуг)"), Kind::Slot,
            { px, y, pw, 26.0f },
            [this, t] {
                ch_mod_eq_[t] = !ch_mod_eq_[t];
                e_.track(t).p.eq_on.store(ch_mod_eq_[t], std::memory_order_relaxed);
                e_.touch(); project_dirty_ = true; ++view_epoch_; build();
            }, [this, t] { return ch_mod_eq_[t]; }, P.blue, 5.0f, true);
        y += 28.0f;
        add("modmenu.dyn", (ch_mod_dyn_[t] ? "☑ " : "☐ ") + std::string("Модуль Динаміки (Gate/Comp)"), Kind::Slot,
            { px, y, pw, 26.0f },
            [this, t] {
                ch_mod_dyn_[t] = !ch_mod_dyn_[t];
                e_.track(t).p.comp_on.store(ch_mod_dyn_[t], std::memory_order_relaxed);
                e_.touch(); project_dirty_ = true; ++view_epoch_; build();
            }, [this, t] { return ch_mod_dyn_[t]; }, P.green, 5.0f, true);
        y += 28.0f;
        add("modmenu.trim", (ch_mod_trim_[t] ? "☑ " : "☐ ") + std::string("Модуль Trim / HPF"), Kind::Slot,
            { px, y, pw, 26.0f },
            [this, t] {
                ch_mod_trim_[t] = !ch_mod_trim_[t];
                project_dirty_ = true; ++view_epoch_; build();
            }, [this, t] { return ch_mod_trim_[t]; }, P.cyan, 5.0f, true);
        y += 28.0f;
        add("modmenu.rename", "✎ Перейменувати доріжку…", Kind::Slot, { px, y, pw, 26.0f },
            [this, t] { begin_rename_track(t); }, nullptr, P.blue, 5.0f, true);
        y += 28.0f;
        add("modmenu.reset", "↺ Скинути канал до чистого", Kind::Danger, { px, y, pw, 26.0f },
            [this, t] { popover_ = PopoverKind::None; reset_track_to_empty(t); }, nullptr, P.red, 5.0f, true);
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
    case View::Arrange:   draw_arrange_view(c, body); break;
    case View::MobileIem: draw_mobile_iem_view(c, body); break;
    case View::Matrix:
        if (matrix_view_) {
            matrix_view_->set_dark_theme(dark_theme_);
            matrix_view_->set_ui_scale(ui_scale_);
            matrix_view_->draw(c, false); /* controls_ are rendered once by DawUi::draw_control below! */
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

    /* Tactile click ripple rings */
    for (const auto &rp : ripples_) {
        const float t = 1.0f - std::clamp(rp.life, 0.0f, 1.0f);
        const float rad = 5.0f + t * 20.0f;
        const Color rc{ rp.col.r, rp.col.g, rp.col.b, std::clamp(rp.life * 0.65f, 0.0f, 0.65f) };
        c.stroke_circle(rp.x, rp.y, rad, rc, 1.6f);
    }

    /* Live Drag-and-Drop Ghost Card & Glowing Vertical Insertion Bar for Strip Reordering */
    if (drag_kind_ == DragKind::Strip && drag_active_) {
        if (drag_hover_pane_ >= 0 && static_cast<size_t>(drag_hover_pane_) < pane_rects_.size() && drag_insert_slot_ >= 0) {
            const Rect &tpr = pane_rects_[static_cast<size_t>(drag_hover_pane_)];
            const float ix_line = std::clamp(drag_insert_x_, tpr.x + 6.0f, tpr.x + tpr.w - 6.0f);
            const float iy0 = tpr.y + 8.0f;
            const float iy1 = tpr.y + tpr.h - 14.0f;
            c.fill_rounded({ ix_line - 3.5f, iy0, 7.0f, iy1 - iy0 }, 3.5f, { P.blue.r, P.blue.g, P.blue.b, 0.25f });
            c.fill_rounded({ ix_line - 1.5f, iy0, 3.0f, iy1 - iy0 }, 1.5f, P.blue);
            c.fill_circle(ix_line, iy0, 5.0f, P.blue);
            c.fill_circle(ix_line, iy1, 5.0f, P.blue);
        }
        const StripItem dummy{ drag_strip_type_, drag_strip_idx_, drag_strip_src_pane_, true };
        const Rect ghost{ hover_x_ - 86.0f, hover_y_ - 26.0f, 172.0f, 56.0f };
        c.fill_shadow(ghost, 10.0f, 14.0f, 6.0f, 0.58f);
        c.fill_gradient_v(ghost, 10.0f, { P.bg_card.r + 0.06f, P.bg_card.g + 0.07f, P.bg_card.b + 0.10f, 0.96f },
                          { P.bg_card.r + 0.02f, P.bg_card.g + 0.02f, P.bg_card.b + 0.04f, 0.96f });
        c.stroke_rounded(ghost, 10.0f, P.blue, 1.8f);
        c.draw_icon(Icon::Grip, { ghost.x + 10.0f, ghost.y + 9.0f, 14.0f, 16.0f }, P.blue);
        c.text({ ghost.x + 28.0f, ghost.y + 8.0f, ghost.w - 36.0f, 18.0f }, strip_title(dummy), Font::Bold, P.text_primary);
        std::string hint = "Перетягніть у потрібну позицію…";
        if (drag_hover_pane_ >= 0 && drag_hover_pane_ != static_cast<int8_t>(drag_strip_src_pane_)) {
            hint = "Перенести у Вікно " + std::to_string(drag_hover_pane_ + 1);
        } else if (drag_hover_pane_ >= 0 && drag_insert_slot_ >= 0) {
            const auto idxs = pane_strip_indices(static_cast<uint8_t>(drag_hover_pane_));
            if (static_cast<size_t>(drag_insert_slot_) < idxs.size()) {
                hint = "Перед: " + strip_title(strips_[idxs[static_cast<size_t>(drag_insert_slot_)]]);
            } else {
                hint = "Перемістити в кінець";
            }
        }
        c.text({ ghost.x + 10.0f, ghost.y + 30.0f, ghost.w - 20.0f, 16.0f }, hint, Font::Small, P.blue_text);
    }

    /* Live Floating Value Tooltip Pill while dragging Fader or Pan */
    if (drag_kind_ == DragKind::Fader || drag_kind_ == DragKind::Pan) {
        std::string tip;
        if (drag_kind_ == DragKind::Pan) {
            const float pv = ch_pan_[drag_pan_.track];
            const int pct = static_cast<int>(std::round(std::fabs(pv) * 100.0f));
            tip = (pct < 2) ? "Center (0)" : (std::to_string(pct) + (pv < 0.0f ? "L" : "R"));
        } else {
            float db = 0.0f;
            if (drag_fader_.is_master) db = (drag_fader_.master_bus == kBusPgm) ? e_.master_db.load() : e_.bus(drag_fader_.master_bus).level_db.load();
            else if (drag_fader_.type == StripType::Channel) db = e_.track(drag_fader_.index).p.fader_db.load();
            else if (drag_fader_.type == StripType::Vca) db = vca_db_[drag_fader_.index];
            else if (drag_fader_.type == StripType::Dca) db = e_.dca(drag_fader_.index).level_db.load();
            tip = f1("%+.1f дБ", db);
        }
        const Rect tp{ std::clamp(hover_x_ + 16.0f, 12.0f, w_ - 96.0f), std::clamp(hover_y_ - 14.0f, 12.0f, h_ - 34.0f), 82.0f, 24.0f };
        c.fill_shadow(tp, 6.0f, 8.0f, 3.0f, 0.50f);
        c.fill_rounded(tp, 6.0f, P.bg_card);
        c.stroke_rounded(tp, 6.0f, P.blue, 1.2f);
        c.text(tp, tip, Font::Mono, P.text_primary, Align::Center);
    }

    /* Slide-in bottom-right toast notification card with accent & countdown bar */
    if (!toast_.empty() && toast_ticks_ > 0) {
        const float tw = std::min(380.0f, w_ - 32.0f);
        const float th = 36.0f;
        const float tx = w_ - tw - 16.0f;
        const float ty = h_ - th - 14.0f;
        const Rect tr{ tx, ty, tw, th };
        c.fill_rounded(tr, 8.0f, P.bg_card);
        c.stroke_rounded(tr, 8.0f, P.border, 1.2f);
        c.fill_rounded({ tx, ty + 3.0f, 3.5f, th - 6.0f }, 1.5f, P.blue);
        c.text({ tx + 12.0f, ty + 2.0f, tw - 22.0f, th - 8.0f }, toast_, Font::Normal, P.text_primary, Align::Left);
        const float frac = std::clamp(static_cast<float>(toast_ticks_) / static_cast<float>(std::max(1, toast_max_ticks_)), 0.0f, 1.0f);
        c.fill({ tx + 4.0f, ty + th - 3.0f, (tw - 8.0f) * frac, 2.0f }, P.blue);
    }
}

void DawUi::draw_topbar(Canvas &c) {
    const Palette &P = palette(dark_theme_);
    c.fill({ 0, 0, w_, kTopBarH }, P.bg_topbar);
    c.line(0, kTopBarH, w_, kTopBarH, P.border_subtle, 1.0f);

    /* Left: Circular monochrome CrossLink emblem + CrossLink + [DAW] badge (matching web prototype) */
    const Rect emb{ 12.0f, 11.0f, 24.0f, 24.0f };
    c.fill_rounded(emb, 12.0f, P.logo_bg);
    const float bars[5] = { 5.0f, 11.0f, 7.0f, 12.0f, 4.0f };
    for (int i = 0; i < 5; ++i) {
        const float bx = emb.x + 5.0f + i * 3.5f;
        const float bh = bars[i];
        c.line(bx, emb.y + 12.0f - bh * 0.5f, bx, emb.y + 12.0f + bh * 0.5f, P.logo_fg, 1.8f);
    }
    if (w_ >= 880.0f) {
        c.text({ 42.0f, 10.0f, 68.0f, 26.0f }, "CrossLink", Font::Bold, P.text_primary);
        const Rect vtag{ 113.0f, 14.0f, 34.0f, 18.0f };
        c.fill_rounded(vtag, 5.0f, P.bg_pill_track);
        c.stroke_rounded(vtag, 5.0f, P.border, 0.8f);
        c.text(vtag, "DAW", Font::Small, P.text_secondary, Align::Center);
    }

    /* Center segmented capsule track behind nav.* controls */
    float min_x = 1e9f, max_x = 0.0f;
    for (const auto &k : controls_) {
        if (k.id.rfind("nav.", 0) == 0) {
            min_x = std::min(min_x, k.rect.x);
            max_x = std::max(max_x, k.rect.x + k.rect.w);
        }
    }
    if (max_x > min_x) {
        const Rect track{ min_x - 3.0f, 8.0f, (max_x - min_x) + 6.0f, 30.0f };
        c.fill_rounded(track, 9.0f, P.bg_pill_track);
        c.stroke_rounded(track, 9.0f, { 1.0f, 1.0f, 1.0f, dark_theme_ ? 0.06f : 0.08f }, 1.0f);
        /* Smooth 60 FPS sliding active tab pill */
        if (tab_pill_w_ > 10.0f) {
            const Rect pill{ tab_pill_x_, 10.0f, tab_pill_w_, 26.0f };
            c.fill_gradient_v(pill, 7.0f, { P.blue.r, P.blue.g, P.blue.b, dark_theme_ ? 0.28f : 0.18f },
                              { P.blue.r, P.blue.g, P.blue.b, dark_theme_ ? 0.18f : 0.12f });
            c.stroke_rounded(pill, 7.0f, { P.blue.r, P.blue.g, P.blue.b, 0.45f }, 1.0f);
        }
    }

    /* Project status badge (<Name>.bdshow[*]) in available gap between nav and right controls */
    const float gap_x = topbar_nav_end_x_ + 4.0f;
    const float gap_w = topbar_right_start_x_ - gap_x - 6.0f;
    if (gap_w >= 110.0f) {
        const float pill_w = std::min(gap_w, 220.0f);
        const Rect pr{ gap_x, 10.0f, pill_w, 26.0f };
        c.fill_rounded(pr, 7.0f, P.bg_pill_track);
        c.stroke_rounded(pr, 7.0f, project_dirty_ ? P.amber : P.border, 0.9f);
        const std::string badge = project_name_ + ".bdshow" + (project_dirty_ ? "*" : "");
        c.text({ pr.x + 8.0f, pr.y, pr.w - 16.0f, pr.h }, badge, Font::Small,
               project_dirty_ ? P.amber : P.text_secondary, Align::Center);
    }
}

void DawUi::draw_mixer_view(Canvas &c) {
    const Palette &P = palette(dark_theme_);

    /* 1. Transport & Status Strip directly below Topbar */
    const float sub_y = kTopBarH + 1.0f;
    c.fill({ 0, sub_y, w_, kSubBarH + 5.0f }, P.bg_topbar);
    c.line(0, sub_y + kSubBarH + 5.0f, w_, sub_y + kSubBarH + 5.0f, P.border_subtle, 1.0f);

    /* Armed counter pill + Timecode + Scene label */
    const Rect arm_pill{ 134.0f, sub_y + 7.0f, 48.0f, 22.0f };
    c.fill_rounded(arm_pill, 11.0f, P.red_bg);
    c.stroke_rounded(arm_pill, 11.0f, P.red, 1.0f);
    c.text(arm_pill, "● " + std::to_string(st_.armed) + "/" + std::to_string(active_ch_count_), Font::Small, P.red, Align::Center);

    const double tc_sec = st_.on_air ? st_.on_air_sec
        : (static_cast<double>(st_.position) / static_cast<double>(std::max<uint32_t>(1u, st_.sample_rate > 0u ? st_.sample_rate : 48000u)));
    char tc_buf[24];
    const int tc_tot = static_cast<int>(tc_sec);
    const int tc_ff  = static_cast<int>((tc_sec - std::floor(tc_sec)) * 25.0) % 25;
    std::snprintf(tc_buf, sizeof(tc_buf), "%02d:%02d:%02d:%02d", tc_tot / 3600, (tc_tot / 60) % 60, tc_tot % 60, std::max(0, tc_ff));
    c.text({ 190.0f, sub_y + 7.0f, 84.0f, 22.0f }, tc_buf, Font::Mono, P.text_primary);

    /* Scene label — clipped/hidden cleanly so it NEVER overlaps right-side transport controls */
    float rx_min = w_ - 12.0f;
    for (const auto &k : controls_) {
        if (k.rect.y >= sub_y && k.rect.y <= sub_y + kSubBarH && k.rect.x > 270.0f) {
            rx_min = std::min(rx_min, k.rect.x);
        }
    }
    if (rx_min >= 338.0f) {
        c.text({ 280.0f, sub_y + 8.0f, 52.0f, 20.0f }, "124 BPM", Font::Small, P.text_muted);
    }
    const float scene_avail = rx_min - 334.0f - 8.0f;
    if (scene_avail >= 96.0f) {
        const Rect scene_r{ 334.0f, sub_y + 7.0f, std::min(180.0f, scene_avail), 22.0f };
        c.fill_rounded(scene_r, 6.0f, P.bg_inset);
        c.stroke_rounded(scene_r, 6.0f, P.border_subtle, 0.8f);
        const std::string cue_lbl = (project_name_.empty() || project_name_ == "Без назви")
            ? "Без міток" : project_name_;
        c.text(scene_r, cue_lbl, Font::Small, P.text_secondary, Align::Center);
    }

    /* 2. Horizontal Meter Bridge (32/64) — gradient card + vector grip + resizable bottom splitter */
    if (meter_bridge_rect_.w > 100.0f && meter_bridge_rect_.h > 40.0f) {
        const Rect &mb = meter_bridge_rect_;
        c.fill_shadow(mb, 10.0f, 6.0f, 2.0f, 0.35f);
        c.fill_gradient_v(mb, 10.0f, { P.bg_card.r + 0.02f, P.bg_card.g + 0.02f, P.bg_card.b + 0.025f, 1.0f }, P.bg_card);
        c.stroke_rounded(mb, 10.0f, P.border, 1.0f);
        c.draw_icon(Icon::Grip, { mb.x + 6.0f, mb.y + 5.0f, 14.0f, 18.0f }, P.text_muted);
        c.text({ mb.x + 22.0f, mb.y + 5.0f, 220.0f, 18.0f }, "Міст рівнів (32/64)", Font::Bold, P.text_primary);

        const int bars = 32;
        const float bx0 = mb.x + 10.0f;
        const float bw_tot = mb.w - 20.0f;
        const float gap = 3.0f;
        const float bw = (bw_tot - gap * static_cast<float>(bars - 1)) / static_cast<float>(bars);
        const float by = mb.y + 27.0f;
        const float bh = mb.h - 33.0f;
        for (int i = 0; i < bars; ++i) {
            const float x = bx0 + static_cast<float>(i) * (bw + gap);
            const Rect br{ x, by, bw, bh };
            c.fill_rounded(br, 2.5f, P.bg_inset);
            c.stroke_rounded(br, 2.5f, P.border_subtle, 0.6f);

            const float lv = (i < static_cast<int>(kMaxTracks)) ? lin_to_meter_norm(meters_[i]) : 0.0f;
            const float fh = bh * lv;
            if (fh >= 1.0f) {
                const Color top_c = (lv > 0.82f) ? P.red : (lv > 0.68f ? P.amber : P.green);
                const Color bot_c = (lv > 0.82f) ? P.amber : P.green;
                c.fill_gradient_v({ x + 1.0f, by + bh - fh, bw - 2.0f, fh }, 2.0f, top_c, bot_c);
            }
            if (bw >= 18.0f) {
                c.text({ x, by + bh - 12.0f, bw, 11.0f }, std::to_string(i + 1), Font::Small, { 0.08f, 0.08f, 0.10f, 0.9f }, Align::Center);
            }
        }
        if (!ui_locked_ && bridge_split_rect_.w > 20.0f) {
            const bool hov = bridge_split_rect_.contains(hover_x_, hover_y_) || drag_kind_ == DragKind::BridgeSplit;
            const float mx = bridge_split_rect_.x + bridge_split_rect_.w * 0.5f;
            const float my = bridge_split_rect_.y + bridge_split_rect_.h * 0.5f;
            c.fill_rounded({ mx - 28.0f, my - 1.5f, 56.0f, 3.0f }, 1.5f, hov ? P.blue : P.border);
        }
    }

    /* 3. Mixer Header Panel Bar (Пульт мікшера (Доріжки)) */
    if (mixer_header_rect_.w > 100.0f) {
        c.fill_gradient_v(mixer_header_rect_, 8.0f, { P.bg_card.r + 0.02f, P.bg_card.g + 0.02f, P.bg_card.b + 0.025f, 1.0f }, P.bg_card);
        c.stroke_rounded(mixer_header_rect_, 8.0f, P.border, 1.0f);
        c.draw_icon(Icon::Grip, { mixer_header_rect_.x + 6.0f, mixer_header_rect_.y + 7.0f, 14.0f, 20.0f }, P.text_muted);
        c.text({ mixer_header_rect_.x + 22.0f, mixer_header_rect_.y + 7.0f, 152.0f, 20.0f },
               "Пульт мікшера", Font::Bold, P.text_primary);
    }

    /* 4. Multi-pane grid containers + custom sleek horizontal scrollbars */
    const float sw = strip_px_width();
    for (size_t p = 0; p < pane_rects_.size(); ++p) {
        const Rect &pr = pane_rects_[p];
        const bool is_drop = (drag_kind_ == DragKind::Strip && drag_active_ && drag_hover_pane_ == static_cast<int8_t>(p));
        c.fill_rounded(pr, 10.0f, P.bg_inset);
        c.stroke_rounded(pr, 10.0f, is_drop ? P.blue : P.border, is_drop ? 2.0f : 1.0f);
        if (is_drop) c.fill_rounded(pr, 10.0f, { P.blue.r, P.blue.g, P.blue.b, 0.05f });

        const auto idxs = pane_strip_indices(static_cast<uint8_t>(p));
        const float content_w = static_cast<float>(idxs.size()) * (sw + 10.0f) + 16.0f;
        const float max_scroll = std::max(0.0f, content_w - pr.w);
        const float sb_h = (max_scroll > 2.0f) ? 12.0f : 0.0f;
        const float header_h = (pane_rects_.size() > 1u) ? 22.0f : 6.0f;
        if (pane_rects_.size() > 1u) {
            c.text({ pr.x + 10.0f, pr.y + 3.0f, pr.w - 20.0f, 16.0f },
                   "Вікно " + std::to_string(p + 1u) + " · " + std::to_string(idxs.size()) + " смуг",
                   Font::Small, P.text_muted);
        }

        const Rect clip_r{ pr.x + 6.0f, pr.y + header_h, pr.w - 12.0f, pr.h - header_h - 6.0f - sb_h };
        const float fader_top_y = pane_synced_fader_top(idxs, clip_r.y + 2.0f, (clip_r.h - 4.0f) < 540.0f);
        c.push_clip(clip_r);
        for (size_t k = 0; k < idxs.size(); ++k) {
            const float sx = pr.x + 8.0f + static_cast<float>(k) * (sw + 10.0f) - pane_scroll_[p];
            if (sx + sw < clip_r.x - 4.0f || sx > clip_r.x + clip_r.w + 4.0f) continue;
            const Rect sr{ sx, clip_r.y + 2.0f, sw, clip_r.h - 4.0f };
            draw_strip(c, strips_[idxs[k]], sr, fader_top_y);
            if (drag_kind_ == DragKind::Strip && drag_active_ &&
                strips_[idxs[k]].type == drag_strip_type_ && strips_[idxs[k]].index == drag_strip_idx_) {
                c.fill_rounded(sr, 9.0f, { 0.05f, 0.06f, 0.08f, 0.45f });
                c.stroke_rounded(sr, 9.0f, { P.blue.r, P.blue.g, P.blue.b, 0.65f }, 1.5f);
            }
        }
        c.pop_clip();

        /* Sleek custom horizontal scrollbar */
        if (max_scroll > 2.0f && pane_scrollbar_rects_[p].w > 20.0f) {
            const Rect &sbr = pane_scrollbar_rects_[p];
            const bool sb_hov = sbr.contains(hover_x_, hover_y_) || (drag_kind_ == DragKind::Scrollbar && drag_scroll_pane_ == p);
            c.fill_rounded({ sbr.x, sbr.y + 2.0f, sbr.w, 4.0f }, 2.0f, { 1.0f, 1.0f, 1.0f, 0.06f });
            const float thumb_w = std::max(32.0f, sbr.w * std::clamp(pr.w / content_w, 0.08f, 1.0f));
            const float thumb_x = sbr.x + (pane_scroll_[p] / max_scroll) * (sbr.w - thumb_w);
            c.fill_rounded({ thumb_x, sbr.y + 1.0f, thumb_w, sb_hov ? 6.0f : 4.5f }, 3.0f,
                           sb_hov ? P.blue : Color{ 0.55f, 0.55f, 0.62f, 0.55f });
        }
    }

    /* Draggable vertical splitter between Mixer and Master */
    if (!ui_locked_ && master_split_rect_.w > 0.0f) {
        const bool hov = master_split_rect_.contains(hover_x_, hover_y_) || drag_kind_ == DragKind::MasterSplit;
        const float mx = master_split_rect_.x + master_split_rect_.w * 0.5f;
        const float my = master_split_rect_.y + master_split_rect_.h * 0.5f;
        c.fill_rounded({ mx - 1.5f, my - 28.0f, 3.0f, 56.0f }, 1.5f, hov ? P.blue : P.border);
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
        const bool stack_master = (w_ <= 980.0f);
        const float total_h = (mixer_stage_rect_.y + mixer_stage_rect_.h) - mixer_header_rect_.y;
        const float mw = std::clamp(master_w_, 248.0f, 420.0f);
        const Rect mr = stack_master
            ? Rect{ 12.0f, mixer_stage_rect_.y + mixer_stage_rect_.h + 8.0f, w_ - 24.0f, 174.0f }
            : Rect{ mixer_header_rect_.x + mixer_header_rect_.w + 10.0f, mixer_header_rect_.y, mw, total_h };
        draw_master_dock(c, mr);
    }

    const bool any_bottom_dock = panel_dock_dsp_ || panel_dock_r128_ || panel_dock_fx_ || panel_dock_rec_;
    if (any_bottom_dock) {
        draw_bottom_docks(c, { 12.0f, h_ - 122.0f, w_ - 24.0f, 112.0f });
    }
}

void DawUi::draw_strip(Canvas &c, const StripItem &it, const Rect &sr, float fader_top_y) {
    const Palette &P = palette(dark_theme_);
    const bool is_sel = (it.type == StripType::Channel && sel_ == it.index);
    const bool is_flash = (flash_ticks_ > 0 && flash_type_ == it.type && flash_index_ == it.index);
    static const Color kChAccents[7] = {
        hex(0x5288F2), hex(0x4DC4F5), hex(0xE89F38), hex(0xA46CF5), hex(0x4CD964), hex(0x4DC4F5), hex(0xE89F38)
    };
    const Color tcol = (it.type == StripType::Channel) ? kChAccents[it.index % 7u] : strip_type_color(it.type);

    if (is_sel) c.fill_shadow(sr, 9.0f, 7.0f, 2.0f, 0.45f);
    c.fill_gradient_v(sr, 9.0f, { P.bg_card.r + 0.022f, P.bg_card.g + 0.022f, P.bg_card.b + 0.028f, 1.0f }, P.bg_card);
    c.stroke_rounded(sr, 9.0f, is_flash ? tcol : (is_sel ? P.blue : P.border), (is_flash || is_sel) ? 1.8f : 1.0f);

    /* 3px top accent bar */
    c.fill_rounded({ sr.x + 8.0f, sr.y + 1.0f, sr.w - 16.0f, 3.0f }, 1.5f, tcol);

    const bool compact_v = (sr.h < 540.0f);
    /* Row 1: Vector Grip + #01 (Row 2 title is rendered cleanly by the st.*.sel control) */
    if (!ui_locked_) c.draw_icon(Icon::Grip, { sr.x + 6.0f, sr.y + (compact_v ? 5.0f : 9.0f), 12.0f, 14.0f }, P.text_muted);
    const std::string idx_s = "#" + f1("%02.0f", static_cast<double>(it.index + 1u));
    c.text({ sr.x + (ui_locked_ ? 10.0f : 20.0f), sr.y + (compact_v ? 5.0f : 9.0f), sr.w - 86.0f, 15.0f }, idx_s, Font::Mono, P.text_muted);

    /* Row 3 is rendered by real clickable IN ▾ + MON controls in build_strip_controls() (zero duplicate text!) */

    float y = sr.y + (compact_v ? (it.type == StripType::Channel ? 58.0f : 42.0f) : 72.0f);

    /* Mini EQ Curve preview (only when EQ module is enabled or EQ is active) */
    const bool show_eq_curve = (!compact_v && it.type == StripType::Channel &&
                                (ch_mod_eq_[it.index] || e_.track(it.index).p.eq_on.load()));
    if (show_eq_curve) {
        const Rect eqr{ sr.x + 10.0f, y, sr.w - 20.0f, 34.0f };
        c.fill_rounded(eqr, 6.0f, P.bg_inset);
        c.stroke_rounded(eqr, 6.0f, { 1.0f, 1.0f, 1.0f, dark_theme_ ? 0.05f : 0.08f }, 0.8f);
        const float mid = eqr.y + eqr.h * 0.56f;
        c.line(eqr.x + 5.0f, mid, eqr.x + eqr.w - 5.0f, mid, P.border_subtle, 0.7f);
        const bool eq_on = e_.track(it.index).p.eq_on.load();
        float px = eqr.x + 5.0f, py = mid;
        for (int s = 0; s <= 18; ++s) {
            const float u = static_cast<float>(s) / 18.0f;
            const float x = eqr.x + 5.0f + u * (eqr.w - 10.0f);
            float gain_db = 0.0f;
            if (eq_on) {
                const auto &eqp = e_.track(it.index).p.eq8.bands;
                for (uint32_t b = 0; b < dsp::kEqBands; ++b) {
                    if (!eqp[b].on.load()) continue;
                    const float g = eqp[b].gain_db.load();
                    if (std::fabs(g) < 0.05f) continue;
                    const float f = std::clamp(eqp[b].freq_hz.load(), 20.0f, 20000.0f);
                    const float bu = std::log10(f / 20.0f) / 3.0f;
                    const float d = (u - bu) * 5.0f;
                    gain_db += g / (1.0f + d * d);
                }
            }
            const float cy = std::clamp(mid - gain_db * 0.9f, eqr.y + 4.0f, eqr.y + eqr.h - 4.0f);
            if (s > 0) c.line(px, py, x, cy, eq_on ? P.blue : P.border, 1.6f);
            px = x; py = cy;
        }
        y += 44.0f;
    }

    if ((strip_show_trim_ || (it.type == StripType::Channel && ch_mod_trim_[it.index])) && it.type == StripType::Channel) y += (compact_v ? 19.0f : 30.0f);

    /* Section labels aligned 1:1 with build_strip_controls (spacious rhythm) */
    const float sec_hdr_h = compact_v ? 15.0f : 22.0f;
    const float row_step = compact_v ? 18.0f : 27.0f;
    const float lbl_y_off = compact_v ? 1.0f : 3.0f;
    if (strip_show_plugins_ && (it.type == StripType::Channel || it.type == StripType::Stem || it.type == StripType::Return)) {
        const size_t fx_cnt = (it.type == StripType::Channel) ? track_fx_[it.index].size() : 2u;
        const size_t fx_rows = (it.type == StripType::Channel) ? std::clamp<size_t>(fx_cnt, 1u, 4u) : 2u;
        c.text({ sr.x + 10.0f, y + lbl_y_off, sr.w - 64.0f, 14.0f }, "FX (" + std::to_string(fx_cnt) + ")", Font::Small, P.text_muted);
        y += sec_hdr_h + static_cast<float>(fx_rows) * row_step + (compact_v ? 2.0f : 6.0f);
    }
    const bool ultra_compact = (sr.h < 270.0f);
    if (!ultra_compact && strip_show_sends_ && it.type == StripType::Channel) {
        const size_t snd_cnt = track_sends_[it.index].size();
        const size_t snd_rows = std::clamp<size_t>(snd_cnt, 1u, 4u);
        c.text({ sr.x + 10.0f, y + lbl_y_off, sr.w - 44.0f, 14.0f }, "ПОСИЛИ (" + std::to_string(snd_cnt) + ")", Font::Small, P.text_muted);
        y += sec_hdr_h + static_cast<float>(snd_rows) * row_step + (compact_v ? 2.0f : 6.0f);
    }
    if (!ultra_compact && strip_show_routing_) {
        if (it.type == StripType::Channel) {
            c.text({ sr.x + 10.0f, y + lbl_y_off, sr.w - 44.0f, 14.0f }, "ГРУПИ", Font::Small, P.text_muted);
            y += sec_hdr_h + (compact_v ? 19.0f : 31.0f);
        }
        c.text({ sr.x + 10.0f, y + lbl_y_off, sr.w - 44.0f, 14.0f }, "ВИХІД", Font::Small, P.text_muted);
        y += sec_hdr_h + (compact_v ? 20.0f : 33.0f);
    }

    const float sync_y = std::max(y, fader_top_y);

    /* Clean Spacious Bipolar Pan / Stereo Balance Fader */
    if (it.type == StripType::Channel) {
        const float px = sr.x + 10.0f;
        const float pw = sr.w - 20.0f;
        const float py = sync_y - (compact_v ? 16.0f : 32.0f);
        const bool is_st = ch_stereo_[it.index];
        const float pan = std::clamp(ch_pan_[it.index], -1.0f, 1.0f);
        const int pct = static_cast<int>(std::round(std::fabs(pan) * 100.0f));
        std::string plbl = (pct < 2) ? (is_st ? "ST·C" : "C")
                                     : ((is_st ? "ST·" : "") + std::to_string(pct) + (pan < 0.0f ? "L" : "R"));
        if (!compact_v) {
            c.text({ px, py, 16.0f, 13.0f }, "L", Font::Small, P.text_muted, Align::Left);
            c.text({ px + 16.0f, py, pw - 32.0f, 13.0f }, plbl, Font::Small, is_st ? P.cyan : P.text_secondary, Align::Center);
            c.text({ px + pw - 16.0f, py, 16.0f, 13.0f }, "R", Font::Small, P.text_muted, Align::Right);
        }

        const Rect track{ px, py + (compact_v ? 5.0f : 16.0f), pw, compact_v ? 5.0f : 6.0f };
        c.fill_rounded(track, 3.0f, P.bg_inset);
        c.stroke_rounded(track, 3.0f, P.border_subtle, 0.8f);
        const float cx = track.x + track.w * 0.5f;
        const float kx = track.x + (pan * 0.5f + 0.5f) * track.w;
        const Color fill_col = is_st ? P.cyan : P.blue;
        if (std::fabs(kx - cx) > 1.0f) {
            c.fill_rounded({ std::min(cx, kx), track.y + 1.0f, std::fabs(kx - cx), track.h - 2.0f }, 2.0f, fill_col);
        }
        c.line(cx, track.y - 1.5f, cx, track.y + track.h + 1.5f, P.border, 1.0f);
        c.fill_rounded({ std::clamp(kx - 3.0f, track.x, track.x + track.w - 6.0f), track.y - 2.5f, 6.0f, compact_v ? 10.0f : 11.0f }, 2.5f, P.btn_primary_bg);
    }

    /* Synchronized Equal-Length Fader + Meter Bay */
    const float bot_y = sr.y + sr.h - (compact_v ? 40.0f : 56.0f);
    const float fh = std::max(compact_v ? 34.0f : 54.0f, bot_y - sync_y - (compact_v ? 2.0f : 4.0f));
    const Rect fbay{ sr.x + 10.0f, sync_y + 2.0f, sr.w - 20.0f, fh };

    /* Scale ticks (+6, 0, -12, -24, -48) — hidden when compact fader bay is too short to avoid overlap */
    const float y0db = fbay.y + fh * (1.0f - db_to_fader_norm(0.0f));
    if (fh >= 96.0f) {
        c.text({ fbay.x, fbay.y + 2.0f, 24.0f, 11.0f }, "+6", Font::Small, P.text_muted);
        c.text({ fbay.x, y0db - 5.0f, 24.0f, 11.0f }, "0", Font::Small, P.text_secondary);
        c.text({ fbay.x, fbay.y + fh * 0.52f, 24.0f, 11.0f }, "-12", Font::Small, P.text_muted);
        c.text({ fbay.x, fbay.y + fh * 0.74f, 24.0f, 11.0f }, "-24", Font::Small, P.text_muted);
        c.text({ fbay.x, fbay.y + fh - 12.0f, 24.0f, 11.0f }, "-48", Font::Small, P.text_muted);
    } else if (fh >= 54.0f) {
        c.text({ fbay.x, y0db - 5.0f, 24.0f, 11.0f }, "0", Font::Small, P.text_secondary);
    }

    /* Fader value & meter level */
    float fdb = 0.0f, mlin = 0.0f, pklin = 0.0f, vca_off = 0.0f;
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

    /* 60 FPS Meter (left of fader track, matching web prototype: 1 wide bar for Mono, 2 L|R bars for Stereo) */
    const bool stereo_meter = (it.type != StripType::Channel) || ch_stereo_[it.index];
    const float mx = fbay.x + 28.0f;
    if (stereo_meter) {
        float ml = mlin, mr = mlin * 0.92f, pkl = pklin, pkr = pklin * 0.94f;
        if (it.type == StripType::Channel) {
            const float p = std::clamp(ch_pan_[it.index], -1.0f, 1.0f);
            ml = mlin * std::clamp(1.0f - std::max(0.0f, p) * 0.6f, 0.2f, 1.0f);
            mr = mlin * std::clamp(1.0f - std::max(0.0f, -p) * 0.6f, 0.2f, 1.0f);
        } else if (it.type != StripType::Dca && it.type != StripType::Vca) {
            const uint32_t b = (it.type == StripType::Stem) ? (kBusStem0 + it.index)
                             : (it.type == StripType::Aux) ? (kBusAux0 + it.index)
                             : (it.type == StripType::Return) ? (kBusFx0 + it.index) : (kBusMm0 + it.index);
            ml = bus_m_[b][0]; mr = bus_m_[b][1];
            pkl = bus_pk_[b][0]; pkr = bus_pk_[b][1];
        }
        draw_meter_bar(c, { mx, fbay.y + 4.0f, 5.5f, fh - 8.0f }, ml, pkl, true);
        draw_meter_bar(c, { mx + 6.5f, fbay.y + 4.0f, 5.5f, fh - 8.0f }, mr, pkr, true);
    } else {
        draw_meter_bar(c, { mx + 1.0f, fbay.y + 4.0f, 10.0f, fh - 8.0f }, mlin, pklin, true);
    }

    /* Fader track & crisp white cap */
    const float tx = fbay.x + fbay.w * 0.64f;
    c.fill_rounded({ tx - 2.0f, fbay.y + 4.0f, 4.0f, fh - 8.0f }, 2.0f, P.bg_inset);
    c.line(tx - 8.0f, y0db, tx + 8.0f, y0db, P.border, 1.0f);

    if (it.type == StripType::Channel && std::fabs(vca_off) > 0.05f) {
        const float gy = fbay.y + 8.0f + (fh - 16.0f) * (1.0f - db_to_fader_norm(ch_base_fader_[it.index]));
        c.fill_rounded({ tx - 10.0f, gy - 2.0f, 20.0f, 4.0f }, 2.0f, P.cyan);
    }

    const float ky = fbay.y + 8.0f + (fh - 16.0f) * (1.0f - db_to_fader_norm(fdb));
    const Rect cap{ tx - 13.0f, ky - 6.0f, 26.0f, 12.0f };
    c.fill_shadow(cap, 3.5f, 4.0f, 2.0f, 0.55f);
    if (it.type == StripType::Vca) {
        c.fill_gradient_v(cap, 3.5f, P.cyan, { P.cyan.r * 0.72f, P.cyan.g * 0.72f, P.cyan.b * 0.78f, 1.0f });
    } else {
        c.fill_gradient_v(cap, 3.5f, { 0.98f, 0.98f, 1.0f, 1.0f }, { 0.74f, 0.75f, 0.78f, 1.0f });
    }
    c.stroke_rounded(cap, 3.5f, { 0.15f, 0.15f, 0.18f, 0.85f }, 0.8f);
    c.line(cap.x + 4.0f, ky, cap.x + cap.w - 4.0f, ky, { 0.18f, 0.18f, 0.22f, 0.9f }, 1.5f);

    /* Centered dB readout directly above [🎧] [M] [🔴] */
    const float ry = sr.y + sr.h - (compact_v ? 38.0f : 52.0f);
    const Color db_col = (it.type == StripType::Channel && std::fabs(vca_off) > 0.05f) ? P.cyan : P.text_secondary;
    c.text({ sr.x + 8.0f, ry, sr.w - 16.0f, compact_v ? 13.0f : 16.0f }, f1("%.1f дБ", fdb), Font::Mono, db_col, Align::Center);
}

void DawUi::draw_meter_bar(Canvas &c, const Rect &r, float lin, float peak_lin, bool vertical) {
    const Palette &P = palette(dark_theme_);
    c.fill_rounded(r, 3.0f, P.bg_inset);
    const float n = lin_to_meter_norm(lin);
    const float pn = lin_to_meter_norm(peak_lin);
    if (vertical) {
        if (n > 0.005f) {
            const float mh = r.h * n;
            const float y = r.y + r.h - mh;
            const Color top_c = (n > 0.92f) ? P.red : (n > 0.74f ? P.amber : P.green);
            const Color bot_c = { P.green.r * 0.72f, P.green.g * 0.85f, P.green.b * 0.72f, 1.0f };
            c.fill_gradient_v({ r.x + 1.0f, y, r.w - 2.0f, mh }, 2.0f, top_c, bot_c);
        }
        if (pn > 0.02f) {
            const float py = r.y + r.h * (1.0f - pn);
            c.fill({ r.x + 1.0f, py, r.w - 2.0f, 2.0f }, pn > 0.94f ? P.red : P.text_primary);
        }
    } else {
        if (n > 0.005f) {
            const float mw = std::max(2.0f, (r.w - 2.0f) * n);
            const Color col = (n > 0.92f) ? P.red : (n > 0.74f ? P.amber : P.green);
            c.fill_rounded({ r.x + 1.0f, r.y + 1.0f, mw, std::max(2.0f, r.h - 2.0f) }, 2.0f, col);
        }
        if (pn > 0.02f) {
            const float px = r.x + 1.0f + (r.w - 4.0f) * pn;
            c.fill({ px, r.y + 1.0f, 2.0f, std::max(2.0f, r.h - 2.0f) }, pn > 0.94f ? P.red : P.text_primary);
        }
    }
}

void DawUi::draw_master_dock(Canvas &c, const Rect &r) {
    /* Clean Master & Monitor Panel with gradient & vector grip */
    const Palette &P = palette(dark_theme_);
    c.fill_shadow(r, 10.0f, 6.0f, 2.0f, 0.35f);
    c.fill_gradient_v(r, 10.0f, { P.bg_card.r + 0.02f, P.bg_card.g + 0.02f, P.bg_card.b + 0.025f, 1.0f }, P.bg_card);
    c.stroke_rounded(r, 10.0f, P.border, 1.0f);
    c.draw_icon(Icon::Grip, { r.x + 6.0f, r.y + 8.0f, 14.0f, 18.0f }, P.text_muted);
    c.text({ r.x + 22.0f, r.y + 8.0f, std::max(40.0f, r.w - 130.0f), 18.0f }, "Майстер і Моніторна", Font::Bold, P.text_primary);
    c.line(r.x + 8.0f, r.y + 32.0f, r.x + r.w - 8.0f, r.y + 32.0f, P.border_subtle, 1.0f);

    const float pad = 10.0f;
    const float inner_w = r.w - pad * 2.0f;
    const bool horiz = (r.h < 340.0f && r.w >= 500.0f);
    const uint32_t mbuses[2] = { kBusPgm, kBusClean };

    if (horiz) {
        const float gap = 8.0f;
        const float usable = std::max(420.0f, inner_w - gap * 3.0f);
        const float w_faders = std::floor(usable * 0.34f);
        const float w_card   = std::floor((usable - w_faders) / 3.0f);
        const float col_w    = (w_faders - 6.0f) * 0.5f;
        const float f_top    = r.y + 52.0f;
        const float f_bot    = std::max(f_top + 48.0f, r.y + r.h - 26.0f);
        const char *short_names[2] = { "MAIN PGM", "CLEAN M&E" };

        for (int i = 0; i < 2; ++i) {
            const float cx = r.x + pad + i * (col_w + 6.0f);
            const Rect card{ cx, r.y + 36.0f, col_w, (f_bot - r.y - 36.0f) + 22.0f };
            c.fill_rounded(card, 8.0f, P.bg_inset);
            c.stroke_rounded(card, 8.0f, P.border_subtle, 1.0f);
            c.text({ cx + 3.0f, r.y + 38.0f, col_w - 6.0f, 13.0f }, short_names[i], Font::Small, P.text_secondary, Align::Center);

            const float fdb = (i == 0) ? e_.master_db.load() : e_.bus(mbuses[i]).level_db.load();
            const float fh = f_bot - f_top;
            if (fh > 32.0f) {
                c.text({ cx + 4.0f, f_top + 1.0f, 20.0f, 11.0f }, "+6", Font::Small, P.text_muted);
                const float y0 = f_top + fh * (1.0f - db_to_fader_norm(0.0f));
                c.text({ cx + 4.0f, y0 - 5.0f, 20.0f, 11.0f }, "0", Font::Small, P.text_secondary);
                c.text({ cx + 4.0f, f_top + fh - 12.0f, 22.0f, 11.0f }, "-48", Font::Small, P.text_muted);

                const float ml = (i == 0) ? master_m_[0] : bus_m_[mbuses[i]][0];
                const float mr = (i == 0) ? master_m_[1] : bus_m_[mbuses[i]][1];
                const float pl_pk = bus_pk_[mbuses[i]][0];
                const float pr_pk = bus_pk_[mbuses[i]][1];
                draw_meter_bar(c, { cx + 28.0f, f_top + 3.0f, 5.0f, fh - 6.0f }, ml, pl_pk, true);
                draw_meter_bar(c, { cx + 35.0f, f_top + 3.0f, 5.0f, fh - 6.0f }, mr, pr_pk, true);

                const float tx = cx + col_w * 0.68f;
                c.fill_rounded({ tx - 2.0f, f_top + 3.0f, 4.0f, fh - 6.0f }, 2.0f, P.bg_card);
                const float ky = f_top + 7.0f + (fh - 14.0f) * (1.0f - db_to_fader_norm(fdb));
                c.fill_rounded({ tx - 10.0f, ky - 4.5f, 20.0f, 9.0f }, 3.0f, P.btn_primary_bg);
            }
            c.text({ cx + 5.0f, f_bot + 3.0f, std::max(24.0f, col_w - 32.0f), 15.0f }, f1("%.1f дБ", fdb), Font::Mono, P.text_secondary, Align::Left);
        }

        const float c1_x = r.x + pad + w_faders + gap;
        const float c2_x = c1_x + w_card + gap;
        const float c3_x = c2_x + w_card + gap;
        c.line(c1_x - 4.0f, r.y + 38.0f, c1_x - 4.0f, r.y + r.h - 8.0f, P.border_subtle, 1.0f);
        c.line(c2_x - 4.0f, r.y + 38.0f, c2_x - 4.0f, r.y + r.h - 8.0f, P.border_subtle, 1.0f);
        c.line(c3_x - 4.0f, r.y + 38.0f, c3_x - 4.0f, r.y + r.h - 8.0f, P.border_subtle, 1.0f);

        c.text({ c1_x, r.y + 39.0f, std::max(30.0f, w_card - 62.0f), 16.0f }, "Моніторна", Font::Bold, P.text_primary);
        c.text({ c2_x, r.y + 39.0f, std::max(30.0f, w_card - 62.0f), 16.0f }, "Інтерком", Font::Bold, P.text_primary);
        c.text({ c3_x, r.y + 39.0f, std::max(30.0f, w_card - 48.0f), 16.0f }, "OBS Tally", Font::Bold, P.text_primary);
        return;
    }

    const float cards_h = 228.0f;
    const float f_top = r.y + 56.0f;
    const float f_bot = std::max(f_top + 80.0f, r.y + r.h - cards_h - 32.0f);
    const float col_w = (inner_w - 8.0f) * 0.5f;

    const char *names[2] = { "MAIN PGM (Стерео)", "CLEAN M&E" };

    for (int i = 0; i < 2; ++i) {
        const float cx = r.x + pad + i * (col_w + 8.0f);
        const Rect card{ cx, r.y + 38.0f, col_w, (f_bot - r.y - 38.0f) + 24.0f };
        c.fill_rounded(card, 8.0f, P.bg_inset);
        c.stroke_rounded(card, 8.0f, P.border_subtle, 1.0f);
        c.text({ cx + 4.0f, r.y + 41.0f, col_w - 8.0f, 14.0f }, names[i], Font::Small, P.text_secondary, Align::Center);

        const float fdb = (i == 0) ? e_.master_db.load() : e_.bus(mbuses[i]).level_db.load();
        const float fh = f_bot - f_top;
        if (fh > 36.0f) {
            c.text({ cx + 6.0f, f_top + 2.0f, 22.0f, 11.0f }, "+6", Font::Small, P.text_muted);
            const float y0 = f_top + fh * (1.0f - db_to_fader_norm(0.0f));
            c.text({ cx + 6.0f, y0 - 5.0f, 22.0f, 11.0f }, "0", Font::Small, P.text_secondary);
            c.text({ cx + 6.0f, f_top + fh * 0.52f, 22.0f, 11.0f }, "-12", Font::Small, P.text_muted);
            c.text({ cx + 6.0f, f_top + fh * 0.75f, 22.0f, 11.0f }, "-24", Font::Small, P.text_muted);
            c.text({ cx + 6.0f, f_top + fh - 12.0f, 22.0f, 11.0f }, "-48", Font::Small, P.text_muted);

            const float ml = (i == 0) ? master_m_[0] : bus_m_[mbuses[i]][0];
            const float mr = (i == 0) ? master_m_[1] : bus_m_[mbuses[i]][1];
            const float pl_pk = bus_pk_[mbuses[i]][0];
            const float pr_pk = bus_pk_[mbuses[i]][1];
            draw_meter_bar(c, { cx + 32.0f, f_top + 4.0f, 6.0f, fh - 8.0f }, ml, pl_pk, true);
            draw_meter_bar(c, { cx + 40.0f, f_top + 4.0f, 6.0f, fh - 8.0f }, mr, pr_pk, true);

            const float tx = cx + col_w * 0.66f;
            c.fill_rounded({ tx - 2.0f, f_top + 4.0f, 4.0f, fh - 8.0f }, 2.0f, P.bg_card);
            const float ky = f_top + 8.0f + (fh - 16.0f) * (1.0f - db_to_fader_norm(fdb));
            c.fill_rounded({ tx - 12.0f, ky - 5.0f, 24.0f, 10.0f }, 3.0f, P.btn_primary_bg);
        }
        c.text({ cx + 6.0f, f_bot + 5.0f, col_w - 36.0f, 15.0f }, f1("%.1f дБ", fdb), Font::Mono, P.text_secondary, Align::Left);
    }

    /* Bottom 3 Clean Cards: Моніторна, Інтерком, OBS Tally AFV */
    const float c1_y = r.y + r.h - cards_h;
    c.line(r.x + 8.0f, c1_y - 4.0f, r.x + r.w - 8.0f, c1_y - 4.0f, P.border_subtle, 1.0f);
    c.text({ r.x + pad, c1_y + 4.0f, inner_w - 66.0f, 16.0f }, "Моніторна · Ефір (PGM)", Font::Bold, P.text_primary);

    const float c2_y = c1_y + 62.0f;
    c.line(r.x + 8.0f, c2_y - 4.0f, r.x + r.w - 8.0f, c2_y - 4.0f, P.border_subtle, 1.0f);
    c.text({ r.x + pad, c2_y + 4.0f, inner_w - 66.0f, 16.0f }, "Інтерком", Font::Bold, P.text_primary);

    const float c3_y = c2_y + 92.0f;
    c.line(r.x + 8.0f, c3_y - 4.0f, r.x + r.w - 8.0f, c3_y - 4.0f, P.border_subtle, 1.0f);
    c.text({ r.x + pad, c3_y + 4.0f, inner_w - 50.0f, 16.0f }, "OBS Tally AFV", Font::Bold, P.text_primary);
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
    if (!dsp_bus_mode_ && visible_tracks().empty()) {
        c.text({ r.x + 12.0f, r.y + r.h * 0.5f - 36.0f, r.w - 24.0f, 24.0f },
               "Немає активних доріжок — додайте доріжку для налаштування EQ та FX",
               Font::Bold, P.text_secondary, Align::Center);
        return;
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

    /* Right Bottom Card: ChronoAnchor A/V Lip-Sync & AFV Auto-Mix */
    const Rect rbot{ r.x + 20.0f + lw, fy + 132.0f, rw, std::max(148.0f, fh - 132.0f) };
    c.fill_rounded(rbot, 10.0f, P.bg_inset);
    c.stroke_rounded(rbot, 10.0f, P.border, 1.0f);
    c.text({ rbot.x + 12.0f, rbot.y + 10.0f, rbot.w - 24.0f, 18.0f },
           "ChronoAnchor A/V Master Lip-Sync Delay & AFV Auto-Mix", Font::Bold, P.text_primary);
    c.text({ rbot.x + 168.0f, rbot.y + 72.0f, rbot.w - 180.0f, 18.0f },
           std::string("AFV: ") + (st_.afv_tally.master_enabled ? "ON (TallyArb)" : "OFF") +
           (st_.afv_tally.manual_override_mask != 0u ? " · Manual Override" : ""),
           Font::Small, st_.afv_tally.master_enabled ? P.amber : P.text_muted);
    c.text({ rbot.x + 12.0f, rbot.y + 100.0f, rbot.w - 24.0f, 18.0f },
           f1("Broadcast Bus: %.1f ms · ", st_.av_delay_ms) + f1("Stage/IEM: %.1f ms · ", st_.av_stage_iem_delay_ms) +
           f1("Video: %.2f ms · ", st_.video_latency_ms) + f1("Δ %+.2f ms", st_.av_offset_ms),
           Font::Mono, std::fabs(st_.av_offset_ms) <= 1.0 ? P.green : P.amber);
    const std::string prof_lbl = st_.av_tally_shm_fresh
        ? (st_.av_video_profile_mode == LV_PROFILE_BROADCAST_HQ ? "Broadcast HQ" : "Stage ULL")
        : "SHM Idle";
    c.text({ rbot.x + 12.0f, rbot.y + 122.0f, rbot.w - 24.0f, 18.0f },
           "TallyArb: " + prof_lbl + " · ChronoAV: " + (st_.av_shm_open ? st_.av_shm_slot : "closed") +
           " · Stage/FOH/IEM = 0.0 ms",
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
    c.line(c1.x + 12.0f, c1.y + 268.0f, c1.x + c1.w - 12.0f, c1.y + 268.0f, P.border_subtle, 1.0f);
    c.text({ c1.x + 12.0f, c1.y + 274.0f, c1.w - 24.0f, 18.0f },
           tr("Cartwall-64, Сцени (Morph) та Контролери (MCU / OSC / HID)",
              "Cartwall-64, Scene Morphing & Control Surfaces (MCU / OSC / HID)"),
           Font::Bold, P.text_primary);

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
    c.text({ c2.x + 12.0f, c2.y + 414.0f, c2.w - 24.0f, 18.0f },
           "Audio I/O: " + st_.device, Font::Mono, P.text_secondary);
    const float sys_hw_lin = e_.hw_input_peak_lin();
    const float sys_hw_db  = e_.hw_input_peak_dbfs();
    c.text({ c2.x + 12.0f, c2.y + 436.0f, 128.0f, 16.0f }, "Сигнал входу карти:", Font::Small, P.text_muted);
    draw_meter_bar(c, { c2.x + 142.0f, c2.y + 438.0f, std::max(60.0f, c2.w - 242.0f), 12.0f }, sys_hw_lin, sys_hw_lin, false);
    c.text({ c2.x + c2.w - 96.0f, c2.y + 436.0f, 84.0f, 16.0f },
           sys_hw_db <= -90.0f ? "-∞ дБ" : f1("%.1f дБ", sys_hw_db),
           Font::Mono, sys_hw_lin > 1e-4f ? P.green : P.text_muted, Align::Right);
}

void DawUi::draw_popover(Canvas &c) {
    const Palette &P = palette(dark_theme_);
    c.fill_rounded(popover_rect_, 12.0f, P.bg_card);
    c.stroke_rounded(popover_rect_, 12.0f, P.border, 1.2f);
    const std::string title = (popover_ == PopoverKind::Overflow) ? std::string("ШВИДКІ ВІКНА ТА МЕНЮ")
                            : (popover_ == PopoverKind::AddStrip) ? std::string("ДОДАТИ НА КОНСОЛЬ")
                            : (popover_ == PopoverKind::FileMenu) ? std::string("ФАЙЛ ТА ПРОЄКТ")
                            : (popover_ == PopoverKind::RecentProjects) ? std::string("ОСТАННІ ПРОЄКТИ")
                            : (popover_ == PopoverKind::ConfirmNew) ? std::string("НЕЗБЕРЕЖЕНІ ЗМІНИ")
                            : (popover_ == PopoverKind::AudioMenu) ? std::string("АУДІОІНТЕРФЕЙС (ASIO / WASAPI)")
                            : (popover_ == PopoverKind::TrackInMenu) ? ("ВХІД ДОРІЖКИ #" + std::to_string(io_menu_track_ + 1u))
                            : (popover_ == PopoverKind::TrackOutMenu) ? ("ВИХІД ДОРІЖКИ #" + std::to_string(io_menu_track_ + 1u))
                            : (popover_ == PopoverKind::MasterOutMenu) ? std::string("МАЙСТЕР-ВИХІД (MAIN BUS 1)")
                            : (popover_ == PopoverKind::AddFxMenu) ? ("ДОДАТИ ПЛАГІН · " + track_name(fx_menu_track_))
                            : (popover_ == PopoverKind::AddSendMenu) ? ("ДОДАТИ ПОСИЛ · " + track_name(send_menu_track_))
                            : (popover_ == PopoverKind::TrackModMenu) ? ("МОДУЛІ ДОРІЖКИ · " + track_name(mod_menu_track_))
                            : std::string("КОНСТРУКТОР ПАНЕЛЕЙ");
    c.text({ popover_rect_.x + 10.0f, popover_rect_.y + 6.0f, popover_rect_.w - 20.0f, 16.0f }, title, Font::Small, P.text_muted);
    if (popover_ == PopoverKind::AudioMenu) {
        const float px = popover_rect_.x + 8.0f;
        const float pw = popover_rect_.w - 16.0f;
        const float col_w = (pw - 12.0f) * 0.5f;
        const size_t in_tot = input_devices_.size();
        const size_t out_tot = output_devices_.size();
        const size_t in_vis = std::min<size_t>(in_tot > aud_in_scroll_ ? in_tot - aud_in_scroll_ : 0u, 8u);
        const size_t out_vis = std::min<size_t>(out_tot > aud_out_scroll_ ? out_tot - aud_out_scroll_ : 0u, 8u);
        const std::string in_hdr = "ВХІД (" + std::to_string(in_tot ? aud_in_scroll_ + 1u : 0u) + ".." +
                                   std::to_string(aud_in_scroll_ + in_vis) + " із " + std::to_string(in_tot) + ")";
        const std::string out_hdr = "ВИХІД (" + std::to_string(out_tot ? aud_out_scroll_ + 1u : 0u) + ".." +
                                    std::to_string(aud_out_scroll_ + out_vis) + " із " + std::to_string(out_tot) + ")";
        c.text({ px + 2.0f, popover_rect_.y + 23.0f, col_w - 50.0f, 16.0f }, in_hdr, Font::Small, P.cyan);
        c.text({ px + col_w + 14.0f, popover_rect_.y + 23.0f, col_w - 50.0f, 16.0f }, out_hdr, Font::Small, P.green);

        /* Visual scrollbars for both columns */
        const size_t rows = std::max<size_t>(std::max<size_t>(in_vis, out_vis), 1u);
        const float list_y = popover_rect_.y + 44.0f;
        const float list_h = static_cast<float>(rows) * 26.0f - 2.0f;
        auto draw_sb = [&](float sbx, size_t total, size_t vis, size_t off, Color acc) {
            c.fill_rounded({ sbx, list_y, 5.0f, list_h }, 2.5f, P.bg_inset);
            if (total > vis && total > 0u) {
                const float th = std::max(18.0f, list_h * (static_cast<float>(vis) / static_cast<float>(total)));
                const float ty = list_y + (list_h - th) * (static_cast<float>(off) / static_cast<float>(total - vis));
                c.fill_rounded({ sbx, ty, 5.0f, th }, 2.5f, acc);
            }
        };
        draw_sb(px + col_w - 6.0f, in_tot, in_vis, aud_in_scroll_, P.cyan);
        draw_sb(px + pw - 6.0f, out_tot, out_vis, aud_out_scroll_, P.green);

        /* Live raw hardware input signal meter directly inside AudioMenu */
        const float my = list_y + static_cast<float>(rows) * 26.0f + 6.0f;
        const float hw_lin = e_.hw_input_peak_lin();
        const float hw_db  = e_.hw_input_peak_dbfs();
        const uint64_t cbs = e_.audio_device_callbacks();
        c.text({ px + 2.0f, my + 2.0f, 134.0f, 18.0f }, "Сигнал входу карти:", Font::Small, P.text_secondary);
        draw_meter_bar(c, { px + 138.0f, my + 4.0f, std::max(60.0f, pw - 294.0f), 14.0f }, hw_lin, hw_lin, false);
        const std::string db_str = (hw_db <= -90.0f)
            ? ("Тиша · бл." + std::to_string(cbs))
            : (f1("%.1f дБ · бл.", hw_db) + std::to_string(cbs));
        c.text({ px + pw - 152.0f, my + 2.0f, 150.0f, 18.0f }, db_str, Font::Mono, hw_lin > 1e-4f ? P.green : P.text_muted, Align::Right);
    } else if (popover_ == PopoverKind::MasterOutMenu) {
        const float px = popover_rect_.x + 8.0f;
        const float pw = popover_rect_.w - 16.0f;
        const float hdr_y = popover_rect_.y + 106.0f;
        c.line(px, hdr_y, px + pw, hdr_y, P.border_subtle, 1.0f);
        const size_t p0 = master_out_scroll_ * 2u + 1u;
        const size_t p1 = std::min<size_t>((master_out_scroll_ + 8u) * 2u, 256u);
        c.text({ px + 2.0f, hdr_y + 4.0f, pw - 4.0f, 15.0f },
               "КАНАЛИ CROSSLINK (" + std::to_string(p0) + "–" + std::to_string(p1) + " із 256)",
               Font::Small, P.cyan);
        const float list_y = popover_rect_.y + 150.0f;
        const float list_h = 8.0f * 26.0f - 2.0f;
        const float sbx = px + pw - 6.0f;
        c.fill_rounded({ sbx, list_y, 5.0f, list_h }, 2.5f, P.bg_inset);
        const float th = std::max(18.0f, list_h * (8.0f / 128.0f));
        const float ty = list_y + (list_h - th) * (static_cast<float>(master_out_scroll_) / 120.0f);
        c.fill_rounded({ sbx, ty, 5.0f, th }, 2.5f, P.cyan);
    }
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
    const bool is_nav = (k.id.rfind("nav.", 0) == 0);
    const bool is_sel_title = (k.id.size() > 4u && k.id.compare(k.id.size() - 4u, 4u, ".sel") == 0);

    float ht = hov ? 1.0f : 0.0f;
    if (auto it_h = anim_hover_.find(k.id); it_h != anim_hover_.end()) ht = it_h->second;
    float at = act ? 1.0f : 0.0f;
    if (auto it_a = anim_active_.find(k.id); it_a != anim_active_.end()) at = it_a->second;

    const Color quiet_bd{ 1.0f, 1.0f, 1.0f, dark_theme_ ? (0.06f + ht * 0.14f) : (0.10f + ht * 0.14f) };
    const Color acc = has_acc ? k.accent : P.blue;
    Color bg{ 1.0f, 1.0f, 1.0f, dark_theme_ ? (0.04f + ht * 0.06f) : (0.04f + ht * 0.05f) };
    Color bd = quiet_bd;
    Color fg = P.text_primary;

    switch (k.kind) {
    case Kind::Primary:
        bg = P.btn_primary_bg;
        fg = P.btn_primary_text;
        bd = { 0, 0, 0, 0 };
        break;
    case Kind::Segment:
        if (is_nav) {
            /* Sliding pill is drawn in draw_topbar; nav item itself stays ultra-clean */
            bg = (ht > 0.01f && !act) ? Color{ 1.0f, 1.0f, 1.0f, dark_theme_ ? (ht * 0.06f) : (ht * 0.05f) } : Color{ 0, 0, 0, 0 };
            bd = { 0, 0, 0, 0 };
            fg = act ? (dark_theme_ ? hex(0xFFFFFF) : P.blue_text) : (ht > 0.3f ? P.text_primary : P.text_secondary);
        } else {
            bg = (at > 0.01f) ? Color{ P.blue.r, P.blue.g, P.blue.b, (dark_theme_ ? 0.24f : 0.16f) * at }
                              : Color{ 1.0f, 1.0f, 1.0f, dark_theme_ ? (ht * 0.06f) : (ht * 0.05f) };
            bd = (at > 0.01f) ? Color{ P.blue.r, P.blue.g, P.blue.b, 0.38f * at } : Color{ 0, 0, 0, 0 };
            fg = act ? (dark_theme_ ? hex(0xFFFFFF) : P.blue_text) : (ht > 0.3f ? P.text_primary : P.text_secondary);
        }
        break;
    case Kind::Danger:
        bg = (at > 0.01f) ? Color{ P.red.r, P.red.g, P.red.b, 0.85f * at }
                          : Color{ P.red.r, P.red.g, P.red.b, 0.10f + ht * 0.12f };
        bd = { P.red.r, P.red.g, P.red.b, 0.35f + at * 0.55f };
        fg = act ? hex(0xFFFFFF) : P.red;
        break;
    case Kind::Toggle:
    case Kind::Chip:
        if (at > 0.01f) {
            bg = { acc.r, acc.g, acc.b, (dark_theme_ ? 0.18f : 0.14f) * at + ht * 0.06f };
            bd = { acc.r, acc.g, acc.b, 0.34f * at + ht * 0.16f };
            fg = dark_theme_ ? Color{ 0.96f, 0.97f, 1.0f, 1.0f } : acc;
        } else {
            bg = { 1.0f, 1.0f, 1.0f, dark_theme_ ? (0.04f + ht * 0.06f) : (0.04f + ht * 0.05f) };
            bd = quiet_bd;
            fg = ht > 0.3f ? P.text_primary : P.text_secondary;
        }
        break;
    case Kind::Slot:
        if (is_sel_title) {
            /* Clean borderless bold track title (no boxed rectangle!) */
            bg = (ht > 0.01f) ? Color{ 1.0f, 1.0f, 1.0f, ht * 0.06f } : Color{ 0, 0, 0, 0 };
            bd = { 0, 0, 0, 0 };
            fg = P.text_primary;
        } else if (at > 0.01f) {
            bg = { acc.r, acc.g, acc.b, (dark_theme_ ? 0.14f : 0.11f) * at + ht * 0.05f };
            bd = { acc.r, acc.g, acc.b, 0.22f * at + ht * 0.15f };
            fg = dark_theme_ ? Color{ 0.92f, 0.94f, 0.98f, 1.0f } : acc;
        } else {
            bg = { 1.0f, 1.0f, 1.0f, dark_theme_ ? (0.03f + ht * 0.06f) : (0.03f + ht * 0.05f) };
            bd = { 1.0f, 1.0f, 1.0f, dark_theme_ ? (0.04f + ht * 0.12f) : (0.06f + ht * 0.12f) };
            fg = ht > 0.3f ? P.text_primary : P.text_secondary;
        }
        break;
    case Kind::Field:
        bg = P.bg_inset;
        bd = act ? P.blue : quiet_bd;
        fg = P.text_primary;
        break;
    case Kind::Button:
        bg = { 1.0f, 1.0f, 1.0f, dark_theme_ ? (0.05f + ht * 0.07f) : (0.05f + ht * 0.06f) };
        bd = quiet_bd;
        fg = P.text_primary;
        break;
    }

    const bool has_clip = (k.clip.w > 0.0f && k.clip.h > 0.0f);
    if (has_clip) c.push_clip(k.clip);
    const bool is_arm_btn = (k.id.size() > 4u && k.id.compare(k.id.size() - 4u, 4u, ".arm") == 0);
    if (is_arm_btn) {
        const Color arm_top = act ? Color{ 0.94f, 0.28f, 0.30f, 1.0f } : Color{ 1.0f, 1.0f, 1.0f, 0.05f + ht * 0.07f };
        const Color arm_bot = act ? Color{ 0.76f, 0.16f, 0.19f, 1.0f } : Color{ 1.0f, 1.0f, 1.0f, 0.03f + ht * 0.05f };
        if (act) c.fill_shadow(k.rect, k.radius, 4.0f, 1.0f, 0.35f);
        c.fill_gradient_v(k.rect, k.radius, arm_top, arm_bot);
        c.stroke_rounded(k.rect, k.radius, act ? Color{ 1.0f, 0.45f, 0.48f, 0.65f } : quiet_bd, 1.0f);
        const float cx = k.rect.x + k.rect.w * 0.5f;
        const float cy = k.rect.y + k.rect.h * 0.5f;
        if (act) {
            c.stroke_circle(cx, cy, 5.6f, { 1.0f, 1.0f, 1.0f, 0.50f }, 1.2f);
            c.fill_circle(cx, cy, 3.2f, { 1.0f, 1.0f, 1.0f, 1.0f });
        } else {
            c.stroke_circle(cx, cy, 4.2f, P.text_secondary, 1.35f);
        }
        if (has_clip) c.pop_clip();
        return;
    }

    if (bg.a > 0.005f) c.fill_rounded(k.rect, k.radius, bg);
    if (bd.a > 0.005f) c.stroke_rounded(k.rect, k.radius, bd, 1.0f);

    /* Subtle 2.5px left color bar on active FX / Send slots (Linear / Fairlight aesthetic) */
    if (k.kind == Kind::Slot && !is_sel_title && has_acc && at > 0.1f && k.rect.w > 64.0f && k.rect.h <= 22.0f) {
        c.fill_rounded({ k.rect.x + 1.0f, k.rect.y + 3.0f, 2.5f, k.rect.h - 6.0f }, 1.2f, acc);
    }

    if ((k.kind == Kind::Toggle || k.kind == Kind::Chip) && act && k.icon == Icon::None && k.rect.w >= 54.0f) {
        c.fill_circle(k.rect.x + 8.0f, k.rect.y + k.rect.h * 0.5f, 2.4f, acc);
    }
    if (k.icon != Icon::None) {
        if (k.label.empty()) {
            c.draw_icon(k.icon, k.rect, fg);
        } else {
            const float ic_w = std::min(15.0f, k.rect.h - 2.0f);
            c.draw_icon(k.icon, { k.rect.x + 5.0f, k.rect.y, ic_w, k.rect.h }, fg);
            const Font f = (k.rect.h <= 20.0f) ? Font::Small : ((k.kind == Kind::Primary || act) ? Font::Bold : Font::Normal);
            c.text({ k.rect.x + ic_w + 3.0f, k.rect.y, k.rect.w - ic_w - 6.0f, k.rect.h }, k.label, f, fg, Align::Center);
        }
    } else if (!k.label.empty()) {
        const Font f = is_sel_title ? Font::Bold : ((k.rect.h <= 20.0f) ? Font::Small : ((k.kind == Kind::Primary || act) ? Font::Bold : Font::Normal));
        const Align al = is_sel_title ? Align::Left : ((k.kind == Kind::Slot && k.rect.w > 88.0f) ? Align::Left : Align::Center);
        Rect tr = k.rect;
        if (k.kind == Kind::Slot && !is_sel_title && al == Align::Left) { tr.x += 9.0f; tr.w -= 12.0f; }
        else if ((k.kind == Kind::Toggle || k.kind == Kind::Chip) && act && k.rect.w >= 54.0f) { tr.x += 8.0f; tr.w -= 8.0f; }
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

bool DawUi::pointer_down(float x, float y, int click_count, bool shift) {
    const float lx = x / ui_scale_;
    const float ly = y / ui_scale_;
    hover_x_ = lx;
    hover_y_ = ly;

    /* 0. Floating ChronoFX Studio Plugin Windows (top-most hit-tested inside bounds, 0 click-through!) */
    for (int wi = static_cast<int>(cfx_windows_.size()) - 1; wi >= 0; --wi) {
        auto *cw = cfx_windows_[static_cast<size_t>(wi)].get();
        if (cw && cw->bounds.contains(lx, ly)) {
            if (wi != static_cast<int>(cfx_windows_.size()) - 1) {
                auto moved = std::move(cfx_windows_[static_cast<size_t>(wi)]);
                cfx_windows_.erase(cfx_windows_.begin() + wi);
                cfx_windows_.push_back(std::move(moved));
                cw = cfx_windows_.back().get();
            }
            (void)cw->pointer_down(lx, ly, click_count, shift);
            if (cw->close_requested) {
                cfx_windows_.pop_back();
            }
            ++view_epoch_;
            build();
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
        if (popover_rect_.contains(lx, ly)) {
            return true; /* Intercept clicks on popover background so nothing underneath triggers */
        }
        popover_ = PopoverKind::None;
        ++view_epoch_;
        build();
        return true;
    }

    /* 2. Standard controls */
    for (int i = static_cast<int>(controls_.size()) - 1; i >= 0; --i) {
        const auto &ctrl = controls_[static_cast<size_t>(i)];
        if (!ctrl.overlay && ctrl.rect.contains(lx, ly)) {
            if (ctrl.clip.w > 0.0f && !ctrl.clip.contains(lx, ly)) continue;
            const Palette &P = palette(dark_theme_);
            ripples_.push_back({ lx, ly, 1.0f, ctrl.accent.a > 0.0f ? ctrl.accent : P.blue });
            if (ripples_.size() > 8u) ripples_.erase(ripples_.begin());
            if (click_count >= 2 && ctrl.id.rfind(".sel") != std::string::npos) {
                if (ctrl.id.rfind("st.0.", 0) == 0) {
                    const size_t dot = ctrl.id.find('.', 5u);
                    if (dot != std::string::npos) {
                        const uint32_t ch_idx = static_cast<uint32_t>(std::atoi(ctrl.id.substr(5u, dot - 5u).c_str()));
                        if (ch_idx < kMaxTracks) {
                            begin_rename_track(ch_idx);
                            return true;
                        }
                    }
                }
                modal_ = ModalKind::Dsp;
                ++view_epoch_;
                build();
                return true;
            }
            /* Clicking a strip title (.sel) when unlocked also arms within-pane / cross-pane strip drag */
            if (!ui_locked_ && click_count == 1 && ctrl.id.rfind(".sel") != std::string::npos) {
                for (const auto &dz : drag_zones_) {
                    if (dz.rect.contains(lx, ly)) {
                        drag_kind_ = DragKind::Strip;
                        drag_strip_type_ = dz.type;
                        drag_strip_idx_ = dz.index;
                        drag_strip_src_pane_ = dz.pane;
                        drag_hover_pane_ = static_cast<int8_t>(dz.pane);
                        drag_insert_slot_ = -1;
                        drag_start_x_ = lx;
                        drag_start_y_ = ly;
                        drag_active_ = false;
                        break;
                    }
                }
            }
            auto act = ctrl.action;
            if (act) act();
            return true;
        }
    }

    /* 2b. Clean Bipolar Pan / Stereo Balance zones (drag or double-click -> Center) */
    for (const auto &pz : pan_zones_) {
        if (pz.rect.contains(lx, ly)) {
            const float norm = std::clamp((lx - pz.rect.x) / std::max(1.0f, pz.rect.w), 0.0f, 1.0f);
            ch_pan_[pz.track] = (click_count >= 2) ? 0.0f : (norm * 2.0f - 1.0f);
            e_.track(pz.track).p.pan.store(ch_pan_[pz.track], std::memory_order_relaxed);
            e_.touch();
            ++view_epoch_;
            if (click_count < 2) {
                drag_kind_ = DragKind::Pan;
                drag_pan_ = pz;
            }
            build();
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

    /* 3b. Custom Horizontal Scrollbar drag */
    for (size_t p = 0; p < pane_rects_.size() && p < 4u; ++p) {
        if (pane_scrollbar_rects_[p].w > 20.0f && pane_scrollbar_rects_[p].contains(lx, ly)) {
            const float sw = strip_px_width();
            const auto idxs = pane_strip_indices(static_cast<uint8_t>(p));
            const float content_w = static_cast<float>(idxs.size()) * (sw + 10.0f) + 16.0f;
            const float max_scroll = std::max(1.0f, content_w - pane_rects_[p].w);
            const float norm = std::clamp((lx - pane_scrollbar_rects_[p].x) / pane_scrollbar_rects_[p].w, 0.0f, 1.0f);
            pane_scroll_target_[p] = norm * max_scroll;
            pane_scroll_[p] = pane_scroll_target_[p];
            drag_kind_ = DragKind::Scrollbar;
            drag_scroll_pane_ = static_cast<uint8_t>(p);
            build();
            return true;
        }
    }

    /* 4. Panel & Grid Splitters (disabled when ui_locked_; double-click resets) */
    if (!ui_locked_) {
        if (master_split_rect_.w > 0.0f && master_split_rect_.contains(lx, ly)) {
            if (click_count >= 2) { master_w_ = 296.0f; ++view_epoch_; build(); }
            else drag_kind_ = DragKind::MasterSplit;
            return true;
        }
        if (bridge_split_rect_.w > 0.0f && bridge_split_rect_.contains(lx, ly)) {
            if (click_count >= 2) { bridge_h_ = 78.0f; ++view_epoch_; build(); }
            else drag_kind_ = DragKind::BridgeSplit;
            return true;
        }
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
                drag_insert_slot_ = -1;
                drag_start_x_ = lx;
                drag_start_y_ = ly;
                drag_active_ = false;
                return true;
            }
        }
    }

    /* 6. Interactive NLE Arrange Timeline (Ruler Seek, Clip Split/Move/Trim/Fade, Automation Nodes) */
    if (view_ == View::Arrange && modal_ == ModalKind::None && popover_ == PopoverKind::None &&
        nle_tl_card_.w > 100.0f && nle_tl_card_.contains(lx, ly)) {
        const float hdr_w = 176.0f;
        const float ruler_h = 28.0f;
        const float lane_x0 = nle_tl_card_.x + hdr_w;
        const float lane_y0 = nle_tl_card_.y + ruler_h + 2.0f;
        const float lane_h = 72.0f;
        const float sr = static_cast<float>(nle_timeline().sample_rate() > 0u ? nle_timeline().sample_rate() : 48000u);

        if (lx >= lane_x0 && ly <= nle_tl_card_.y + ruler_h) {
            const double sec = std::max(0.0, static_cast<double>(lx - lane_x0) / static_cast<double>(nle_px_per_sec_));
            e_.locate(static_cast<uint64_t>(sec * sr));
            st_ = e_.status();
            ++view_epoch_;
            return true;
        }
        if (lx < lane_x0 && ly >= lane_y0 && active_ch_count_ > 0u) {
            const uint32_t tr_idx = std::min(active_ch_count_ - 1u, static_cast<uint32_t>(std::max(0.0f, (ly - lane_y0) / lane_h)));
            sel_ = tr_idx;
            ++view_epoch_;
            build();
            return true;
        }
        if (lx >= lane_x0 && ly >= lane_y0 && active_ch_count_ > 0u) {
            /* Check automation nodes on selected track first if lanes visible */
            if (nle_auto_lanes_) {
                const float sel_ly = lane_y0 + static_cast<float>(std::min(sel_, active_ch_count_ - 1u)) * lane_h;
                const float lane_w = std::max(100.0f, nle_tl_card_.w - hdr_w - 8.0f);
                for (int ni = 0; ni < 5; ++ni) {
                    const float nx = lane_x0 + 24.0f + (lane_w - 48.0f) * (static_cast<float>(ni) / 4.0f);
                    const float ny = sel_ly + 8.0f + (1.0f - nle_auto_pts_[static_cast<size_t>(ni)]) * (lane_h - 18.0f);
                    if (std::fabs(lx - nx) <= 8.0f && std::fabs(ly - ny) <= 8.0f) {
                        drag_kind_ = DragKind::NleAutoNode;
                        drag_nle_auto_idx_ = ni;
                        return true;
                    }
                }
            }
            auto &clips = nle_timeline().audio_clips_mut();
            for (int ci = static_cast<int>(clips.size()) - 1; ci >= 0; --ci) {
                auto &cl = clips[static_cast<size_t>(ci)];
                if (cl.track_index >= active_ch_count_) continue;
                const float cly = lane_y0 + static_cast<float>(cl.track_index) * lane_h + 4.0f;
                const float clh = lane_h - 10.0f;
                const float cx0 = lane_x0 + (static_cast<float>(cl.timeline_start_smp) / sr) * nle_px_per_sec_;
                const float cw  = std::max(24.0f, (static_cast<float>(cl.length_smp) / sr) * nle_px_per_sec_);
                const Rect cr{ cx0, cly, cw, clh };
                if (cr.contains(lx, ly)) {
                    sel_ = cl.track_index;
                    if (nle_tool_idx_ == 1u) { /* Split tool */
                        const uint64_t split_smp = static_cast<uint64_t>(std::max(0.0f, (lx - lane_x0) / nle_px_per_sec_) * sr);
                        if (nle_timeline().split_at(cl.track_index, split_smp)) {
                            project_dirty_ = true;
                            say("Кліп розрізано (Split)");
                        }
                        ++view_epoch_;
                        return true;
                    }
                    drag_nle_clip_id_ = cl.id;
                    drag_start_x_ = lx;
                    drag_start_y_ = ly;
                    drag_nle_orig_start_ = static_cast<int64_t>(cl.timeline_start_smp);
                    drag_nle_orig_len_   = static_cast<int64_t>(cl.length_smp);
                    if (ly <= cr.y + 14.0f && lx <= cr.x + 16.0f) {
                        drag_kind_ = DragKind::NleClipFadeIn;
                        drag_nle_orig_fade_ = static_cast<int64_t>(cl.fade_in_smp);
                    } else if (ly <= cr.y + 14.0f && lx >= cr.x + cr.w - 16.0f) {
                        drag_kind_ = DragKind::NleClipFadeOut;
                        drag_nle_orig_fade_ = static_cast<int64_t>(cl.fade_out_smp);
                    } else if (lx <= cr.x + 8.0f) {
                        drag_kind_ = DragKind::NleClipTrimL;
                    } else if (lx >= cr.x + cr.w - 8.0f) {
                        drag_kind_ = DragKind::NleClipTrimR;
                    } else {
                        drag_kind_ = DragKind::NleClipMove;
                    }
                    ++view_epoch_;
                    return true;
                }
            }
        }
    }

    /* 7. Interactive 8-Band Parametric EQ Graph Drag (Канал і FX view + Quick DSP modal) */
    if ((view_ == View::Dsp || modal_ == ModalKind::Dsp) && popover_ == PopoverKind::None &&
        eq_graph_rect_.w > 80.0f && eq_graph_rect_.contains(lx, ly)) {
        const auto &eqp = e_.track(sel_).p.eq8;
        const float mid_y = eq_graph_rect_.y + eq_graph_rect_.h * 0.5f;
        uint32_t best_b = eq_band_ % dsp::kEqBands;
        float best_d2 = 1e9f;
        for (uint32_t b = 0u; b < dsp::kEqBands; ++b) {
            const float bf = std::clamp(eqp.bands[b].freq_hz.load(), 20.0f, 20000.0f);
            const float u = std::log10(bf / 20.0f) / 3.0f;
            const float nx = eq_graph_rect_.x + 12.0f + u * (eq_graph_rect_.w - 24.0f);
            const float ny = std::clamp(mid_y - eqp.bands[b].gain_db.load() * (eq_graph_rect_.h * 0.022f),
                                        eq_graph_rect_.y + 10.0f, eq_graph_rect_.y + eq_graph_rect_.h - 10.0f);
            const float dx = lx - nx, dy = ly - ny;
            const float d2 = dx * dx + dy * dy;
            if (d2 < best_d2) { best_d2 = d2; best_b = b; }
        }
        eq_band_ = best_b;
        e_.track(sel_).p.eq_on.store(true, std::memory_order_relaxed);
        ch_mod_eq_[sel_] = true;
        if (click_count >= 2) {
            e_.track(sel_).p.eq8.bands[eq_band_].gain_db.store(0.0f, std::memory_order_relaxed);
            e_.touch();
            project_dirty_ = true;
            ++view_epoch_;
            build();
            return true;
        }
        drag_kind_ = DragKind::EqNode;
        /* Immediately update band to click location if within 28px or dragging */
        const float u_new = std::clamp((lx - (eq_graph_rect_.x + 12.0f)) / std::max(24.0f, eq_graph_rect_.w - 24.0f), 0.0f, 1.0f);
        const float f_new = std::clamp(20.0f * std::pow(1000.0f, u_new), 20.0f, 20000.0f);
        const float g_new = std::clamp((mid_y - ly) / std::max(1.0f, eq_graph_rect_.h * 0.022f), -18.0f, 18.0f);
        e_.track(sel_).p.eq8.bands[eq_band_].freq_hz.store(f_new, std::memory_order_relaxed);
        e_.track(sel_).p.eq8.bands[eq_band_].gain_db.store(g_new, std::memory_order_relaxed);
        e_.touch();
        project_dirty_ = true;
        ++view_epoch_;
        build();
        return true;
    }

    focus_.clear();
    return false;
}

void DawUi::pointer_move(float x, float y, bool dragging, bool shift) {
    const float lx = x / ui_scale_;
    const float ly = y / ui_scale_;
    hover_x_ = lx;
    hover_y_ = ly;
    if (!cfx_windows_.empty() && cfx_windows_.back()) {
        auto *cw = cfx_windows_.back().get();
        if (dragging && cw->is_dragging()) {
            cw->pointer_move(lx, ly, true, shift);
            return;
        }
        /* Isolate hover/cursor inside open plugin windows so mixer underneath never reacts */
        for (int wi = static_cast<int>(cfx_windows_.size()) - 1; wi >= 0; --wi) {
            if (cfx_windows_[static_cast<size_t>(wi)] && cfx_windows_[static_cast<size_t>(wi)]->bounds.contains(lx, ly)) {
                hover_id_.clear();
                cursor_shape_ = CursorShape::Hand;
                return;
            }
        }
    }
    if (!dragging || drag_kind_ == DragKind::None) {
        /* Update hover_id_ & dynamic Win32 cursor shape */
        hover_id_.clear();
        cursor_shape_ = CursorShape::Arrow;
        if (!ui_locked_ && master_split_rect_.w > 0.0f && master_split_rect_.contains(lx, ly)) {
            cursor_shape_ = CursorShape::SizeWE;
            return;
        }
        if (!ui_locked_ && bridge_split_rect_.w > 0.0f && bridge_split_rect_.contains(lx, ly)) {
            cursor_shape_ = CursorShape::SizeNS;
            return;
        }
        if (!ui_locked_) {
            for (const auto &sp : splitters_) {
                if (sp.rect.contains(lx, ly)) {
                    cursor_shape_ = sp.vertical ? CursorShape::SizeWE : CursorShape::SizeNS;
                    return;
                }
            }
        }
        for (size_t p = 0; p < pane_rects_.size() && p < 4u; ++p) {
            if (pane_scrollbar_rects_[p].w > 20.0f && pane_scrollbar_rects_[p].contains(lx, ly)) {
                cursor_shape_ = CursorShape::Hand;
                return;
            }
        }
        for (int i = static_cast<int>(controls_.size()) - 1; i >= 0; --i) {
            const auto &ctrl = controls_[static_cast<size_t>(i)];
            if (ctrl.rect.contains(lx, ly)) {
                if (!ctrl.overlay && ctrl.clip.w > 0.0f && !ctrl.clip.contains(lx, ly)) continue;
                hover_id_ = ctrl.id;
                cursor_shape_ = CursorShape::Hand;
                return;
            }
        }
        for (const auto &pz : pan_zones_) {
            if (pz.rect.contains(lx, ly)) { cursor_shape_ = CursorShape::SizeWE; return; }
        }
        for (const auto &fz : fader_zones_) {
            if (fz.track_rect.contains(lx, ly)) { cursor_shape_ = CursorShape::SizeNS; return; }
        }
        return;
    }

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
    } else if (drag_kind_ == DragKind::Pan) {
        const float norm = std::clamp((lx - drag_pan_.rect.x) / std::max(1.0f, drag_pan_.rect.w), 0.0f, 1.0f);
        ch_pan_[drag_pan_.track] = norm * 2.0f - 1.0f;
        e_.track(drag_pan_.track).p.pan.store(ch_pan_[drag_pan_.track], std::memory_order_relaxed);
        e_.touch();
        ++view_epoch_;
    } else if (drag_kind_ == DragKind::MasterSplit) {
        master_w_ = std::clamp(w_ - lx - 14.0f, 248.0f, 420.0f);
        build();
    } else if (drag_kind_ == DragKind::BridgeSplit) {
        bridge_h_ = std::clamp(ly - meter_bridge_rect_.y, 58.0f, 136.0f);
        build();
    } else if (drag_kind_ == DragKind::Scrollbar) {
        const size_t p = drag_scroll_pane_;
        if (p < pane_rects_.size() && p < 4u && pane_scrollbar_rects_[p].w > 20.0f) {
            const float sw = strip_px_width();
            const auto idxs = pane_strip_indices(static_cast<uint8_t>(p));
            const float content_w = static_cast<float>(idxs.size()) * (sw + 10.0f) + 16.0f;
            const float max_scroll = std::max(1.0f, content_w - pane_rects_[p].w);
            const float norm = std::clamp((lx - pane_scrollbar_rects_[p].x) / pane_scrollbar_rects_[p].w, 0.0f, 1.0f);
            pane_scroll_target_[p] = norm * max_scroll;
            pane_scroll_[p] = pane_scroll_target_[p];
            build();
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
        if (!drag_active_) {
            const float ddx = lx - drag_start_x_;
            const float ddy = ly - drag_start_y_;
            if (ddx * ddx + ddy * ddy < 25.0f) return; /* 5px drag threshold so clicks stay crisp */
            drag_active_ = true;
        }
        drag_hover_pane_ = -1;
        drag_insert_slot_ = -1;
        for (size_t p = 0; p < pane_rects_.size(); ++p) {
            if (pane_rects_[p].contains(lx, ly)) {
                drag_hover_pane_ = static_cast<int8_t>(p);
                const auto idxs = pane_strip_indices(static_cast<uint8_t>(p));
                const float sw = strip_px_width();
                const float pitch = sw + 10.0f;
                int32_t slot = static_cast<int32_t>(idxs.size());
                for (size_t k = 0; k < idxs.size(); ++k) {
                    const float cx = pane_rects_[p].x + 8.0f + static_cast<float>(k) * pitch - pane_scroll_[p] + sw * 0.5f;
                    if (lx < cx) { slot = static_cast<int32_t>(k); break; }
                }
                drag_insert_slot_ = slot;
                drag_insert_x_ = pane_rects_[p].x + 8.0f + static_cast<float>(slot) * pitch - pane_scroll_[p] - 5.0f;
                break;
            }
        }
    } else if (drag_kind_ == DragKind::NleAutoNode && drag_nle_auto_idx_ >= 0 && drag_nle_auto_idx_ < 5) {
        const float lane_y0 = nle_tl_card_.y + 30.0f;
        const float lane_h = 72.0f;
        const float sel_ly = lane_y0 + static_cast<float>(std::min(sel_, std::max(1u, active_ch_count_) - 1u)) * lane_h;
        const float norm = 1.0f - std::clamp((ly - (sel_ly + 8.0f)) / (lane_h - 18.0f), 0.0f, 1.0f);
        nle_auto_pts_[static_cast<size_t>(drag_nle_auto_idx_)] = norm;
        project_dirty_ = true;
        ++view_epoch_;
    } else if (drag_kind_ >= DragKind::NleClipMove && drag_kind_ <= DragKind::NleClipFadeOut && nle_timeline_) {
        const float sr = static_cast<float>(nle_timeline_->sample_rate() > 0u ? nle_timeline_->sample_rate() : 48000u);
        const int64_t dsmp = static_cast<int64_t>(((lx - drag_start_x_) / std::max(4.0f, nle_px_per_sec_)) * sr);
        auto &clips = nle_timeline_->audio_clips_mut();
        for (auto &cl : clips) {
            if (cl.id != drag_nle_clip_id_) continue;
            if (drag_kind_ == DragKind::NleClipMove) {
                const int64_t ns = std::max<int64_t>(0, drag_nle_orig_start_ + dsmp);
                cl.timeline_start_smp = static_cast<uint64_t>(ns);
                if (active_ch_count_ > 0u) {
                    const float lane_y0 = nle_tl_card_.y + 30.0f;
                    const uint32_t nt = std::min(active_ch_count_ - 1u,
                        static_cast<uint32_t>(std::max(0.0f, (ly - lane_y0) / 72.0f)));
                    cl.track_index = nt;
                    sel_ = nt;
                }
            } else if (drag_kind_ == DragKind::NleClipTrimL) {
                const int64_t max_trim = std::max<int64_t>(0, drag_nle_orig_len_ - 2400);
                const int64_t d_clamped = std::clamp<int64_t>(dsmp, -drag_nle_orig_start_, max_trim);
                cl.timeline_start_smp = static_cast<uint64_t>(drag_nle_orig_start_ + d_clamped);
                cl.length_smp = static_cast<uint64_t>(std::max<int64_t>(2400, drag_nle_orig_len_ - d_clamped));
            } else if (drag_kind_ == DragKind::NleClipTrimR) {
                const uint64_t max_src = cl.pcm_l ? static_cast<uint64_t>(cl.pcm_l->size()) : 4800000u;
                const int64_t nl = std::clamp<int64_t>(drag_nle_orig_len_ + dsmp, 2400, static_cast<int64_t>(max_src));
                cl.length_smp = static_cast<uint64_t>(nl);
            } else if (drag_kind_ == DragKind::NleClipFadeIn) {
                cl.fade_in_smp = static_cast<uint64_t>(std::clamp<int64_t>(drag_nle_orig_fade_ + dsmp, 0, static_cast<int64_t>(cl.length_smp / 2u)));
            } else if (drag_kind_ == DragKind::NleClipFadeOut) {
                cl.fade_out_smp = static_cast<uint64_t>(std::clamp<int64_t>(drag_nle_orig_fade_ - dsmp, 0, static_cast<int64_t>(cl.length_smp / 2u)));
            }
            nle_timeline_->publish_rt_snapshot();
            project_dirty_ = true;
            ++view_epoch_;
            break;
        }
    } else if (drag_kind_ == DragKind::EqNode && eq_graph_rect_.w > 80.0f) {
        const float mid_y = eq_graph_rect_.y + eq_graph_rect_.h * 0.5f;
        const float u_new = std::clamp((lx - (eq_graph_rect_.x + 12.0f)) / std::max(24.0f, eq_graph_rect_.w - 24.0f), 0.0f, 1.0f);
        const float f_new = std::clamp(20.0f * std::pow(1000.0f, u_new), 20.0f, 20000.0f);
        const float g_new = std::clamp((mid_y - ly) / std::max(1.0f, eq_graph_rect_.h * 0.022f), -18.0f, 18.0f);
        auto &band = e_.track(sel_).p.eq8.bands[eq_band_ % dsp::kEqBands];
        band.freq_hz.store(f_new, std::memory_order_relaxed);
        band.gain_db.store(g_new, std::memory_order_relaxed);
        e_.touch();
        project_dirty_ = true;
        ++view_epoch_;
    }
}

void DawUi::pointer_up(float x, float y) {
    if (view_ == View::Matrix && matrix_view_) matrix_view_->pointer_up(x / ui_scale_, y / ui_scale_);
    if (!cfx_windows_.empty() && cfx_windows_.back()) {
        cfx_windows_.back()->pointer_up(x / ui_scale_, y / ui_scale_);
    }
    if (drag_kind_ == DragKind::Strip && drag_active_ && drag_hover_pane_ >= 0) {
        size_t src_pos = strips_.size();
        for (size_t i = 0; i < strips_.size(); ++i) {
            if (strips_[i].type == drag_strip_type_ && strips_[i].index == drag_strip_idx_) {
                src_pos = i;
                break;
            }
        }
        if (src_pos < strips_.size()) {
            const auto target_idxs = pane_strip_indices(static_cast<uint8_t>(drag_hover_pane_));
            size_t insert_global = strips_.size();
            if (drag_insert_slot_ >= 0 && static_cast<size_t>(drag_insert_slot_) < target_idxs.size()) {
                insert_global = target_idxs[static_cast<size_t>(drag_insert_slot_)];
            } else if (!target_idxs.empty()) {
                insert_global = target_idxs.back() + 1u;
            }
            StripItem moved = strips_[src_pos];
            moved.pane = static_cast<uint8_t>(drag_hover_pane_);
            strips_.erase(strips_.begin() + static_cast<ptrdiff_t>(src_pos));
            if (insert_global > src_pos) --insert_global;
            insert_global = std::min(insert_global, strips_.size());
            strips_.insert(strips_.begin() + static_cast<ptrdiff_t>(insert_global), moved);
            ++view_epoch_;
            say("Переміщено: " + strip_title(moved));
            build();
        }
    }
    drag_kind_ = DragKind::None;
    drag_hover_pane_ = -1;
    drag_insert_slot_ = -1;
    drag_active_ = false;
}

void DawUi::scroll(float x, float y, float dx, float dy, bool shift) {
    const float lx = x / ui_scale_;
    const float ly = y / ui_scale_;
    /* Floating ChronoFX windows intercept wheel events first (0 scroll-through to console behind!) */
    for (int wi = static_cast<int>(cfx_windows_.size()) - 1; wi >= 0; --wi) {
        auto *cw = cfx_windows_[static_cast<size_t>(wi)].get();
        if (cw && cw->bounds.contains(lx, ly)) {
            cw->scroll(lx, ly, dy, shift);
            ++view_epoch_;
            return;
        }
    }
    if (popover_ == PopoverKind::MasterOutMenu && popover_rect_.contains(lx, ly)) {
        constexpr size_t kMaxSc = (kMaxIo / 2u) - 8u;
        if (dy > 0.0f && master_out_scroll_ > 0u) --master_out_scroll_;
        else if (dy < 0.0f && master_out_scroll_ < kMaxSc) ++master_out_scroll_;
        ++view_epoch_;
        build();
        return;
    }
    if (popover_ == PopoverKind::AudioMenu && popover_rect_.contains(lx, ly)) {
        constexpr size_t kVis = 8u;
        const bool right_col = (lx >= popover_rect_.x + popover_rect_.w * 0.5f);
        auto &sc = right_col ? aud_out_scroll_ : aud_in_scroll_;
        const size_t tot = right_col ? output_devices_.size() : input_devices_.size();
        const size_t max_sc = (tot > kVis) ? (tot - kVis) : 0u;
        if (dy > 0.0f && sc > 0u) --sc;
        else if (dy < 0.0f && sc < max_sc) ++sc;
        ++view_epoch_;
        build();
        return;
    }
    if (popover_ == PopoverKind::AddFxMenu && popover_rect_.contains(lx, ly)) {
        constexpr size_t kVis = 8u;
        const size_t tot = filtered_cfx_menu_names().size();
        const size_t max_sc = (tot > kVis) ? (tot - kVis) : 0u;
        if (dy > 0.0f && fx_menu_scroll_ > 0u) --fx_menu_scroll_;
        else if (dy < 0.0f && fx_menu_scroll_ < max_sc) ++fx_menu_scroll_;
        ++view_epoch_;
        build();
        return;
    }
    if (popover_ == PopoverKind::AddSendMenu && popover_rect_.contains(lx, ly)) {
        constexpr size_t kVis = 8u;
        constexpr size_t tot = kAux + kMixMinus + kStems + kAux;
        const size_t max_sc = (tot > kVis) ? (tot - kVis) : 0u;
        if (dy > 0.0f && send_menu_scroll_ > 0u) --send_menu_scroll_;
        else if (dy < 0.0f && send_menu_scroll_ < max_sc) ++send_menu_scroll_;
        ++view_epoch_;
        build();
        return;
    }
    if (view_ == View::Matrix && modal_ == ModalKind::None && matrix_view_) {
        matrix_view_->wheel(lx, ly, dy, false, false);
        return;
    }
    if ((view_ == View::Dsp || modal_ == ModalKind::Dsp) && eq_graph_rect_.w > 80.0f && eq_graph_rect_.contains(lx, ly)) {
        auto &q_atom = e_.track(sel_).p.eq8.bands[eq_band_ % dsp::kEqBands].q;
        const float q_cur = q_atom.load(std::memory_order_relaxed);
        const float q_next = std::clamp(q_cur * (dy > 0.0f ? 1.15f : (1.0f / 1.15f)), 0.25f, 16.0f);
        q_atom.store(q_next, std::memory_order_relaxed);
        e_.touch();
        project_dirty_ = true;
        ++view_epoch_;
        return;
    }
    if (view_ == View::Arrange && modal_ == ModalKind::None) {
        const float factor = (dy > 0.0f) ? 1.15f : (1.0f / 1.15f);
        nle_px_per_sec_ = std::clamp(nle_px_per_sec_ * factor, 10.0f, 180.0f);
        ++view_epoch_;
        return;
    }
    if (view_ != View::Mixer || modal_ != ModalKind::None) return;
    const float delta = (std::fabs(dx) > std::fabs(dy)) ? -dx : -dy;
    for (size_t p = 0; p < pane_rects_.size(); ++p) {
        if (pane_rects_[p].contains(lx, ly)) {
            const float sw = strip_px_width();
            const auto idxs = pane_strip_indices(static_cast<uint8_t>(p));
            const float content_w = static_cast<float>(idxs.size()) * (sw + 10.0f) + 16.0f;
            const float max_scroll = std::max(0.0f, content_w - pane_rects_[p].w);
            pane_scroll_target_[p] = std::clamp(pane_scroll_target_[p] + delta * 1.35f, 0.0f, max_scroll);
            build();
            return;
        }
    }
}

bool DawUi::toggle_transport_space() {
    if (!focus_.empty()) return false;
    if (e_.transport() == TransportState::Playing) {
        e_.stop_transport();
    } else if (e_.transport() != TransportState::Recording) {
        if (!e_.running()) { std::string er; (void)e_.start(session_, er); }
        (void)e_.play();
    }
    st_ = e_.status();
    ++view_epoch_;
    build();
    return true;
}

bool DawUi::key_shortcut(char ch, bool cmd_or_ctrl, bool shift) {
    if (!cmd_or_ctrl) return false;
    if (ch == '0') { set_scale(1.0f); return true; }
    if (ch == '+' || ch == '=') { set_scale(ui_scale_ + 0.05f); return true; }
    if (ch == '-' || ch == '_') { set_scale(ui_scale_ - 0.05f); return true; }
    if (!focus_.empty()) return false; /* Do not hijack Ctrl shortcuts while typing in text fields */
    const char up = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    if (up == 'N') { action_file_new(); return true; }
    if (up == 'O') { action_file_open(); return true; }
    if (up == 'S') { action_file_save(shift); return true; }
    if (up == 'I') { action_file_import_audio(); return true; }
    if (up == 'E') { action_file_export_bounce(); return true; }
    return false;
}

void DawUi::key_text(const std::string &utf8) {
    if (!cfx_windows_.empty() && cfx_windows_.back() && cfx_windows_.back()->editing_knob >= 0) {
        cfx_windows_.back()->key_text(utf8);
        return;
    }
    if (focus_ == "rename.ch" && rename_track_idx_ >= 0) {
        for (unsigned char ch : utf8) {
            if (ch < 0x20u) return;
        }
        if (rename_buf_.size() + utf8.size() <= 64u) {
            rename_buf_ += utf8;
            ++view_epoch_;
            build();
        }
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
    if (focus_ == "rename.ch" && rename_track_idx_ >= 0) {
        while (!rename_buf_.empty() && (static_cast<uint8_t>(rename_buf_.back()) & 0xC0u) == 0x80u) {
            rename_buf_.pop_back();
        }
        if (!rename_buf_.empty()) rename_buf_.pop_back();
        ++view_epoch_;
        build();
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
    if (focus_ == "rename.ch" && rename_track_idx_ >= 0) {
        const uint32_t idx = static_cast<uint32_t>(rename_track_idx_);
        const std::string committed = rename_buf_;
        focus_.clear();
        rename_track_idx_ = -1;
        set_track_name(idx, committed);
        say("Назву доріжки збережено: " + track_name(idx));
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
    if (focus_ == "rename.ch") {
        focus_.clear();
        rename_track_idx_ = -1;
        rename_buf_.clear();
        ++view_epoch_;
        build();
        return;
    }
    if (modal_ != ModalKind::None) { modal_ = ModalKind::None; ++view_epoch_; build(); }
    else if (popover_ != PopoverKind::None) { popover_ = PopoverKind::None; ++view_epoch_; build(); }
    else if (!focus_.empty()) { focus_.clear(); ++view_epoch_; build(); }
}

DawUi::~DawUi() {
    e_.set_nle_timeline_rt(nullptr);
}

void DawUi::open_cfx_window(const std::string &plugin_name, daw::cfx::CfxShellInstance *inst) {
    /* Focus existing window if already open */
    for (size_t i = 0u; i < cfx_windows_.size(); ++i) {
        if (cfx_windows_[i] && cfx_windows_[i]->plugin_name == plugin_name && cfx_windows_[i]->instance == inst) {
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
    win->lang_ua    = !lang_en_;
    win->ui_scale   = ui_scale_;
    win->open_plugin(plugin_name, inst);
    cfx_windows_.push_back(std::move(win));
    ++view_epoch_;
    say("ChronoFX Studio: " + plugin_name);
}

void DawUi::open_track_cfx_window(uint32_t track_idx, size_t slot_idx) {
    if (track_idx >= kMaxTracks || slot_idx >= track_fx_[track_idx].size()) return;
    auto &sl = track_fx_[track_idx][slot_idx];
    if (!sl.rt_slot) sl.rt_slot = e_.get_track_cfx(track_idx, slot_idx);
    daw::cfx::CfxShellInstance *inst = (sl.rt_slot && sl.rt_slot->inst) ? sl.rt_slot->inst.get() : nullptr;

    /* Focus existing window for this exact (track, slot) if already open */
    for (size_t i = 0u; i < cfx_windows_.size(); ++i) {
        if (cfx_windows_[i] && cfx_windows_[i]->bound_track == track_idx && cfx_windows_[i]->bound_slot == slot_idx) {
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
    win->bounds      = { 24.0f + off, 72.0f + off, ww, wh };
    win->dark_theme  = dark_theme_;
    win->lang_ua     = !lang_en_;
    win->ui_scale    = ui_scale_;
    win->bound_track = track_idx;
    win->bound_slot  = slot_idx;
    win->bypassed    = sl.bypassed;
    if (sl.rt_slot) {
        std::weak_ptr<Engine::TrackCfxSlotRt> weak_sl = sl.rt_slot;
        win->on_midi_event = [weak_sl](const CfxMidiEvent &ev) {
            if (auto s = weak_sl.lock()) s->push_midi_ui(ev);
        };
    }
    win->on_bypass_changed = [this, track_idx, slot_idx](bool byp) {
        if (track_idx < kMaxTracks && slot_idx < track_fx_[track_idx].size()) {
            track_fx_[track_idx][slot_idx].bypassed = byp;
            e_.set_track_cfx_bypass(track_idx, slot_idx, byp);
            project_dirty_ = true;
            ++view_epoch_;
            build();
        }
    };
    win->open_plugin(sl.name, inst);
    cfx_windows_.push_back(std::move(win));
    ++view_epoch_;
    say("ChronoFX: " + sl.name + " (" + track_name(track_idx) + ")");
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
    put_u32(static_cast<uint32_t>(selected_audio_dev_idx_));
    put_u32(audio_panel_clicks_);
    put_u32(master_cl_pair_ch_);
    put_u32(static_cast<uint32_t>(master_out_scroll_));
    put_u32(cl_auto_tracks_clicks_);
    put_u32(pl.bus[kBusPgm].dest.kind);
    put_u32(pl.bus[kBusPgm].dest.ch);
    put_str(session_.device);
    put_b(session_.use_split_io);
    put_u32(static_cast<uint32_t>(session_.input_ep.kind));
    put_str(session_.input_ep.id);
    put_u32(static_cast<uint32_t>(session_.output_ep.kind));
    put_str(session_.output_ep.id);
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
    put_i32(rename_track_idx_);
    put_str(rename_buf_);
    put_u32(static_cast<uint32_t>(fx_menu_scroll_));
    put_u32(static_cast<uint32_t>(send_menu_scroll_));
    put_u32(static_cast<uint32_t>(fx_menu_cat_));
    for (uint32_t t = 0u; t < active_ch_count_ && t < kMaxTracks; ++t) {
        put_str(ch_names_[t]);
        put_b(ch_mod_eq_[t]);
        put_b(ch_mod_dyn_[t]);
        put_b(ch_mod_trim_[t]);
        put_u32(static_cast<uint32_t>(track_fx_[t].size()));
        for (const auto &fx : track_fx_[t]) { put_str(fx.name); put_b(fx.bypassed); }
        put_u32(static_cast<uint32_t>(track_sends_[t].size()));
        for (const auto &sn : track_sends_[t]) {
            put_u32(static_cast<uint32_t>(sn.kind));
            put_u32(sn.bus_idx);
            put_b(sn.pre_fader);
            put_f32(sn.level_db);
        }
    }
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
    for (int8_t g : ch_mg_group_) put_i32(g);
    for (int8_t g : ch_vca_group_) put_i32(g);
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
        put_b(tr.input_monitor.load());
        put_u32(tr.test_gen_mode.load());
        put_b(tr.p.phase.load());
        put_b(tr.p.mute.load());
        put_b(ch_user_mute_[t]);
        put_b(ch_stereo_[t]);
        put_f32(ch_pan_[t]);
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
        put_u32(pl.ch[t].aux_on);
        put_u32(pl.ch[t].stem);
        put_u32(pl.ch[t].failover_mode);
        put_u32(pl.ch[t].in_kind);
    }
    for (uint32_t b = 0; b < kBusCount; ++b) {
        put_f32(e_.bus(b).level_db.load());
        put_b(e_.bus(b).mute.load());
        put_b(e_.bus(b).afl.load());
        put_b(e_.bus(b).comp.on.load());
        put_b(e_.bus(b).duck_on.load());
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
    put_b(e_.afv_tally_master_enabled());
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
    put_u32(detach_clicks_);
    put_u32(afv_cam_);
    put_u32(static_cast<uint32_t>(lv_diag_is_enabled_fast()));
    put_u32(diag_export_clicks_);
    put_u32(diag_bundle_clicks_);
    put_b(lang_en_);
    put_b(surf_mcu_on_);
    put_b(surf_osc_on_);
    put_b(surf_hid_on_);
    put_u32(cart_triggers_);
    put_u32(scene_morph_clicks_);
    put_b(e_.cartwall().smart_ducking_enabled());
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

    add_tool("nle.add_ch", "+ Додати доріжку", 126.0f,
             [this] { add_new_channel(false); }, nullptr, P.blue);
    add_tool("nle.import_wav", "+ Імпорт WAV…", 112.0f,
             [this] {
                 ++nle_action_clicks_;
                 if (open_file_picker_) action_file_import_audio();
                 else { say("Перетягніть .wav файл на таймлайн"); ++view_epoch_; build(); }
             }, nullptr, P.green);
    add_tool("nle.tool.select", "Select", 60.0f, [this] { nle_tool_idx_ = 0u; ++nle_action_clicks_; ++view_epoch_; build(); }, [this] { return nle_tool_idx_ == 0u; }, P.blue);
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

    /* Secondary row: Transport Play/Stop + Offline Bounce & Stems controls */
    const float y2 = y + bh + 10.0f;
    float x2 = body.x + 8.0f;
    const bool is_play = (st_.transport == TransportState::Playing);
    add("nle.play", is_play ? "■ Стоп (Space)" : "▶ Старт (Space)", Kind::Toggle, { x2, y2, 118.0f, bh },
        [this] { ++nle_action_clicks_; (void)toggle_transport_space(); },
        [this] { return st_.transport == TransportState::Playing; }, P.green, 6.0f);
    x2 += 124.0f;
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
            else {
                ++nle_action_clicks_;
                if (save_file_picker_) {
                    const std::string init_dir = lanvid::fs::user_documents_dir("BroadcastDAW/Exports");
                    const std::string dst = save_file_picker_(
                        "Експорт Offline Bounce (.wav)", "BroadcastMix.wav",
                        "WAV Audio (*.wav)", "*.wav", "wav", init_dir.c_str());
                    if (!dst.empty()) {
                        const bool ok = export_timeline_bounce_wav(dst);
                        say(ok ? "Bounce збережено у WAV" : "Помилка Offline Bounce");
                    }
                } else {
                    say("Fast Offline Bounce & Stems готовий");
                }
            }
            ++view_epoch_; build();
        }, nullptr, P.green, 6.0f);
}

void DawUi::draw_arrange_view(Canvas &c, const Rect &body) {
    const Palette &P = palette(dark_theme_);
    const float tl_y = body.y + 82.0f;
    const float tl_h = std::max(120.0f, body.h - 90.0f);
    const Rect tl_card{ body.x + 8.0f, tl_y, std::max(240.0f, body.w - 16.0f), tl_h };
    nle_tl_card_ = tl_card;

    c.fill_rounded(tl_card, 10.0f, P.bg_card);
    c.stroke_rounded(tl_card, 10.0f, P.border, 1.0f);

    const float hdr_w = 176.0f;
    const float ruler_h = 28.0f;
    const Rect ruler_r{ tl_card.x + hdr_w, tl_card.y, tl_card.w - hdr_w, ruler_h };
    c.fill({ tl_card.x + 1.0f, tl_card.y + 1.0f, tl_card.w - 2.0f, ruler_h }, P.bg_topbar);
    c.line(tl_card.x, tl_card.y + ruler_h, tl_card.x + tl_card.w, tl_card.y + ruler_h, P.border, 1.0f);
    c.line(tl_card.x + hdr_w, tl_card.y, tl_card.x + hdr_w, tl_card.y + tl_card.h, P.border, 1.0f);
    c.text({ tl_card.x + 10.0f, tl_card.y + 5.0f, hdr_w - 20.0f, 18.0f }, "Доріжки таймлайну", Font::Small, P.text_secondary);

    /* Zoomable Timecode Ruler */
    const float px_per_sec = std::clamp(nle_px_per_sec_, 10.0f, 180.0f);
    const int label_step = (px_per_sec >= 70.0f) ? 1 : ((px_per_sec >= 28.0f) ? 2 : 5);
    const int max_sec = std::max(10, static_cast<int>(ruler_r.w / px_per_sec) + 1);
    for (int s = 0; s <= max_sec; ++s) {
        const float gx = ruler_r.x + static_cast<float>(s) * px_per_sec;
        if (gx > tl_card.x + tl_card.w - 2.0f) break;
        const bool major = (s % label_step == 0);
        c.line(gx, major ? tl_card.y + 4.0f : tl_card.y + 18.0f, gx, tl_card.y + ruler_h,
               major ? P.text_muted : P.border_subtle, 1.0f);
        if (major) {
            c.line(gx, tl_card.y + ruler_h, gx, tl_card.y + tl_card.h - 2.0f, P.border_subtle, 0.7f);
            char tb[16];
            std::snprintf(tb, sizeof(tb), "%02d:%02d", s / 60, s % 60);
            c.text({ gx + 3.0f, tl_card.y + 5.0f, 44.0f, 16.0f }, tb, Font::Mono, P.text_muted);
        }
    }

    const float lane_y0 = tl_card.y + ruler_h + 2.0f;
    const float lanes_h = tl_card.h - ruler_h - 4.0f;

    if (active_ch_count_ == 0u) {
        const Rect emp{ tl_card.x + hdr_w + 24.0f, lane_y0 + lanes_h * 0.35f,
                        std::max(120.0f, tl_card.w - hdr_w - 48.0f), 68.0f };
        c.fill_rounded(emp, 8.0f, P.bg_inset);
        c.stroke_rounded(emp, 8.0f, P.border_subtle, 1.0f);
        c.text({ emp.x + 12.0f, emp.y + 14.0f, emp.w - 24.0f, 20.0f },
               "Таймлайн порожній — додайте доріжку кнопкою «+ Додати доріжку» або перетягніть .wav файл",
               Font::Bold, P.text_secondary, Align::Center);
        c.text({ emp.x + 12.0f, emp.y + 38.0f, emp.w - 24.0f, 18.0f },
               "Підтримується 24-bit BWF, Ripple/Snap монтаж, автоматизація та Offline Bounce",
               Font::Small, P.text_muted, Align::Center);
    } else {
        const float lane_h = 72.0f;
        const uint32_t max_vis = static_cast<uint32_t>(std::max(1.0f, lanes_h / lane_h));
        const uint32_t n_draw = std::min(active_ch_count_, max_vis);
        const float sr = (nle_timeline_ && nle_timeline_->sample_rate() > 0u)
            ? static_cast<float>(nle_timeline_->sample_rate()) : 48000.0f;

        for (uint32_t i = 0u; i < n_draw; ++i) {
            const float ly = lane_y0 + static_cast<float>(i) * lane_h;
            const Rect hdr_r{ tl_card.x + 2.0f, ly, hdr_w - 4.0f, lane_h - 2.0f };
            const Rect lane_r{ tl_card.x + hdr_w + 1.0f, ly, tl_card.w - hdr_w - 3.0f, lane_h - 2.0f };

            c.fill(hdr_r, (i == sel_) ? P.bg_card_hover : P.bg_inset);
            c.fill(lane_r, (i % 2u == 0u) ? P.bg_card : P.bg_inset);
            c.line(tl_card.x, ly + lane_h - 1.0f, tl_card.x + tl_card.w, ly + lane_h - 1.0f, P.border_subtle, 1.0f);

            const std::string tname = (i < ch_names_.size() && !ch_names_[i].empty())
                ? ch_names_[i] : ("Доріжка " + std::to_string(i + 1u));
            c.text({ hdr_r.x + 8.0f, hdr_r.y + 6.0f, hdr_r.w - 16.0f, 18.0f }, tname, Font::Bold, P.text_primary);

            const auto &tr = e_.track(i);
            const bool is_m = tr.p.mute.load(std::memory_order_relaxed);
            const bool is_s = tr.p.solo.load(std::memory_order_relaxed);
            const bool is_r = tr.arm.load(std::memory_order_relaxed);
            const Rect bm{ hdr_r.x + 8.0f, hdr_r.y + 32.0f, 24.0f, 20.0f };
            const Rect bs{ hdr_r.x + 36.0f, hdr_r.y + 32.0f, 24.0f, 20.0f };
            const Rect br{ hdr_r.x + 64.0f, hdr_r.y + 32.0f, 32.0f, 20.0f };
            c.fill_rounded(bm, 4.0f, is_m ? P.red : P.bg_card);
            c.text(bm, "M", Font::Small, is_m ? P.bg_canvas : P.text_secondary, Align::Center);
            c.fill_rounded(bs, 4.0f, is_s ? P.amber : P.bg_card);
            c.text(bs, "S", Font::Small, is_s ? P.bg_canvas : P.text_secondary, Align::Center);
            c.fill_rounded(br, 4.0f, is_r ? P.red : P.bg_card);
            c.text(br, "REC", Font::Small, is_r ? P.bg_canvas : P.text_secondary, Align::Center);

            /* Draw audio clips with real multi-bin min/max waveform & Fade In / Fade Out curves */
            if (nle_timeline_) {
                for (const auto &clip : nle_timeline_->audio_clips()) {
                    if (clip.track_index != i) continue;
                    const float cx0 = lane_r.x + (static_cast<float>(clip.timeline_start_smp) / sr) * px_per_sec;
                    const float cw = std::max(24.0f, (static_cast<float>(clip.length_smp) / sr) * px_per_sec);
                    if (cx0 > lane_r.x + lane_r.w) continue;
                    const float vis_w = std::min(cw, lane_r.x + lane_r.w - cx0 - 2.0f);
                    if (vis_w < 6.0f) continue;
                    const Rect cr{ cx0, lane_r.y + 4.0f, vis_w, lane_r.h - 8.0f };
                    c.fill_rounded(cr, 5.0f, P.blue_bg);
                    c.stroke_rounded(cr, 5.0f, (clip.id == drag_nle_clip_id_) ? P.cyan : P.blue, 1.4f);

                    /* Real PCM Waveform Envelope */
                    const float wf_top = cr.y + 18.0f;
                    const float wf_bot = cr.y + cr.h - 4.0f;
                    const float wf_mid = 0.5f * (wf_top + wf_bot);
                    const float wf_amp = 0.48f * std::max(8.0f, wf_bot - wf_top);
                    c.line(cr.x + 2.0f, wf_mid, cr.x + cr.w - 2.0f, wf_mid, P.border_subtle, 0.8f);
                    if (clip.pcm_l && !clip.pcm_l->empty() && clip.length_smp > 0u) {
                        const auto &pl = *clip.pcm_l;
                        const auto *pr = (clip.pcm_r && clip.pcm_r->size() == pl.size()) ? clip.pcm_r.get() : nullptr;
                        const int cols = std::max(4, static_cast<int>(cr.w - 4.0f));
                        const size_t avail = pl.size();
                        for (int px_i = 0; px_i < cols; px_i += 2) {
                            const size_t s0 = std::min(avail - 1u, static_cast<size_t>((static_cast<double>(px_i) / cols) * clip.length_smp));
                            const size_t s1 = std::min(avail, std::max(s0 + 1u, static_cast<size_t>((static_cast<double>(px_i + 2) / cols) * clip.length_smp)));
                            const size_t stride = std::max<size_t>(1u, (s1 - s0) / 32u);
                            float vmin = 0.0f, vmax = 0.0f;
                            for (size_t k = s0; k < s1; k += stride) {
                                const float v = pr ? (0.5f * (pl[k] + (*pr)[k])) : pl[k];
                                if (v < vmin) vmin = v;
                                if (v > vmax) vmax = v;
                            }
                            /* Apply visual fade envelope */
                            float fenv = 1.0f;
                            if (clip.fade_in_smp > 0u && s0 < clip.fade_in_smp)
                                fenv *= static_cast<float>(s0) / static_cast<float>(clip.fade_in_smp);
                            if (clip.fade_out_smp > 0u && s0 + clip.fade_out_smp > clip.length_smp && clip.length_smp > s0)
                                fenv *= static_cast<float>(clip.length_smp - s0) / static_cast<float>(clip.fade_out_smp);
                            const float y_hi = wf_mid - std::clamp(vmax * fenv, -1.0f, 1.0f) * wf_amp;
                            const float y_lo = wf_mid - std::clamp(vmin * fenv, -1.0f, 1.0f) * wf_amp;
                            const float bx = cr.x + 2.0f + static_cast<float>(px_i);
                            c.line(bx, y_hi, bx, std::max(y_hi + 1.2f, y_lo), P.cyan, 1.5f);
                        }
                    }

                    /* Fade In & Fade Out curve lines + corner handles */
                    const float fi_px = std::min(cr.w * 0.48f, (static_cast<float>(clip.fade_in_smp) / sr) * px_per_sec);
                    const float fo_px = std::min(cr.w * 0.48f, (static_cast<float>(clip.fade_out_smp) / sr) * px_per_sec);
                    if (fi_px > 2.0f) c.line(cr.x + 1.0f, cr.y + cr.h - 2.0f, cr.x + fi_px, cr.y + 3.0f, P.amber, 1.4f);
                    if (fo_px > 2.0f) c.line(cr.x + cr.w - fo_px, cr.y + 3.0f, cr.x + cr.w - 1.0f, cr.y + cr.h - 2.0f, P.amber, 1.4f);
                    c.fill_rounded({ cr.x + std::max(2.0f, fi_px) - 3.0f, cr.y + 2.0f, 6.0f, 6.0f }, 2.0f, P.amber);
                    c.fill_rounded({ cr.x + cr.w - std::max(5.0f, fo_px) - 3.0f, cr.y + 2.0f, 6.0f, 6.0f }, 2.0f, P.amber);

                    char dur_b[24];
                    std::snprintf(dur_b, sizeof(dur_b), " (%.1fc)", static_cast<double>(clip.length_smp) / sr);
                    c.push_clip(cr);
                    c.text({ cr.x + 8.0f, cr.y + 2.0f, std::max(20.0f, cr.w - 16.0f), 16.0f },
                           (clip.name.empty() ? "Аудіокліп" : clip.name) + dur_b, Font::Small, P.text_primary);
                    c.pop_clip();
                }
            }

            /* Automation envelope overlay on selected track when Lanes enabled */
            if (nle_auto_lanes_ && i == std::min(sel_, n_draw - 1u)) {
                float prev_x = 0.0f, prev_y = 0.0f;
                for (int ni = 0; ni < 5; ++ni) {
                    const float nx = lane_r.x + 24.0f + (lane_r.w - 48.0f) * (static_cast<float>(ni) / 4.0f);
                    const float ny = ly + 8.0f + (1.0f - nle_auto_pts_[static_cast<size_t>(ni)]) * (lane_h - 18.0f);
                    if (ni > 0) c.line(prev_x, prev_y, nx, ny, P.amber, 1.5f);
                    c.fill_rounded({ nx - 4.0f, ny - 4.0f, 8.0f, 8.0f }, 4.0f, P.amber);
                    prev_x = nx; prev_y = ny;
                }
            }
        }
    }

    /* Live Playhead cursor driven by sample-accurate Engine transport position */
    const double ph_sec = st_.on_air ? st_.on_air_sec
        : (static_cast<double>(st_.position) / static_cast<double>(std::max<uint32_t>(1u, st_.sample_rate > 0u ? st_.sample_rate : 48000u)));
    const float ph_x = ruler_r.x + static_cast<float>(ph_sec) * px_per_sec;
    if (ph_x >= ruler_r.x && ph_x <= tl_card.x + tl_card.w - 2.0f) {
        c.line(ph_x, tl_card.y + 2.0f, ph_x, tl_card.y + tl_card.h - 2.0f, P.red, 2.0f);
        c.fill_rounded({ ph_x - 5.0f, tl_card.y + 2.0f, 10.0f, 8.0f }, 2.0f, P.red);
    }
}

void DawUi::handle_dropped_files(const std::vector<std::string> &utf8_paths) {
    namespace fs = std::filesystem;
    if (utf8_paths.empty()) return;
    for (const auto &raw : utf8_paths) {
        if (raw.empty()) continue;
        const fs::path p = lanvid::fs::utf8_to_path(raw);
        std::error_code ec;
        std::string ext = lanvid::fs::path_to_utf8(p.extension());
        for (char &ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        const std::string fname = lanvid::fs::path_to_utf8(p.filename());

        if (fs::is_directory(p, ec)) {
            if (fs::exists(p / "show_manifest.json", ec) || ext == ".bdshow") {
                std::string err;
                if (load_project_from(raw, err)) {
                    say("Проєкт .bdshow відкрито: " + project_name_);
                } else {
                    say("Помилка .bdshow: " + err);
                }
            } else {
                std::string err;
                if (e_.load_clips(raw, err)) {
                    st_ = e_.status();
                    project_dirty_ = true;
                    say("Кліпи завантажено: " + fname);
                } else {
                    say("Помилка імпорту папки: " + err);
                }
            }
        } else if (ext == ".wav" || ext == ".bwf") {
            if (active_ch_count_ == 0u) add_new_channel(false);
            std::vector<float> pl, pr;
            uint32_t wav_sr = 48000u;
            uint64_t time_ref = 0u;
            if (!daw::nle::OfflineBounceEngine::read_bwf_stereo(raw, pl, pr, wav_sr, time_ref) || pl.empty()) {
                say("Помилка читання WAV: " + fname);
                continue;
            }
            const uint32_t target_tr = (sel_ < active_ch_count_) ? sel_ : 0u;
            uint64_t next_start = 0u;
            for (const auto &ex : nle_timeline().audio_clips()) {
                if (ex.track_index == target_tr) {
                    next_start = std::max(next_start, ex.timeline_start_smp + ex.length_smp + 12000u);
                }
            }
            daw::nle::AudioClip clip{};
            clip.track_index = target_tr;
            clip.name = lanvid::fs::path_to_utf8(p.stem());
            clip.source_path = raw;
            clip.timeline_start_smp = next_start;
            clip.length_smp = static_cast<uint64_t>(pl.size());
            clip.fade_in_smp = std::min<uint64_t>(2400u, clip.length_smp / 8u);
            clip.fade_out_smp = clip.fade_in_smp;
            clip.pcm_l = std::make_shared<const std::vector<float>>(std::move(pl));
            clip.pcm_r = std::make_shared<const std::vector<float>>(std::move(pr));
            (void)nle_timeline().add_audio_clip(std::move(clip));
            e_.set_nle_timeline_rt(&nle_timeline());
            st_ = e_.status();
            project_dirty_ = true;
            say("Імпортовано WAV: " + fname);
        } else if (fname == "show_manifest.json" || fname == "show.json" || ext == ".bdshow") {
            std::string err;
            if (load_project_from(raw, err)) {
                say("Проєкт відкрито: " + project_name_);
            } else {
                say("Помилка .bdshow: " + err);
            }
        } else if (ext == ".flm") {
            const auto parsed = daw::project::FairlightLiveImporter::parse_flm_readonly(raw);
            if (parsed.ok) {
                const std::string shows_dir = lanvid::fs::user_documents_dir("BroadcastDAW/Shows");
                const std::string out_dir = lanvid::fs::path_to_utf8(
                    lanvid::fs::utf8_to_path(shows_dir) / lanvid::fs::utf8_to_path(lanvid::fs::path_to_utf8(p.stem()) + ".bdshow"));
                daw::project::FairlightImportResult applied;
                if (daw::project::FairlightLiveImporter::apply_and_save_bdshow(parsed, e_, out_dir, "", false, applied)) {
                    say("Імпортовано Fairlight .flm -> .bdshow");
                } else {
                    say("Помилка імпорту .flm: " + applied.error);
                }
            } else {
                say("Помилка парсингу .flm: " + parsed.error);
            }
        } else if (ext == ".cfxpreset") {
            say("Пресет .cfxpreset: " + fname);
        }
    }
    ++view_epoch_;
    build();
}

void DawUi::build_matrix_view(const Rect &body) {
    if (!patch_matrix_) {
        patch_matrix_ = std::make_unique<daw::matrix::DawPatchMatrix>();
        patch_matrix_->clear_routes();
    }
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

/* ============================================================================
 * PROJECT & FILE MANAGEMENT (.bdshow FULL SERIALIZATION, RECENT PROJECTS, SHORTCUTS)
 * ============================================================================ */

std::string DawUi::window_title_utf8() const {
    return "BroadcastDAW — " + project_name_ + (project_dirty_ ? "*" : "");
}

daw::nle::NleTimelineEngine &DawUi::nle_timeline() {
    if (!nle_timeline_) {
        nle_timeline_ = std::make_unique<daw::nle::NleTimelineEngine>(session_.sample_rate);
    }
    e_.set_nle_timeline_rt(nle_timeline_.get());
    return *nle_timeline_;
}

void DawUi::reload_nle_clip_pcm_if_needed() {
    if (!nle_timeline_) return;
    bool changed = false;
    for (auto &cl : nle_timeline_->audio_clips_mut()) {
        if ((!cl.pcm_l || cl.pcm_l->empty()) && !cl.source_path.empty()) {
            std::vector<float> pl, pr;
            uint32_t wsr = 48000u;
            uint64_t tref = 0u;
            if (daw::nle::OfflineBounceEngine::read_bwf_stereo(cl.source_path, pl, pr, wsr, tref) && !pl.empty()) {
                if (cl.length_smp == 0u || cl.length_smp > pl.size()) cl.length_smp = pl.size();
                cl.pcm_l = std::make_shared<const std::vector<float>>(std::move(pl));
                cl.pcm_r = std::make_shared<const std::vector<float>>(std::move(pr));
                changed = true;
            }
        }
    }
    if (changed) nle_timeline_->publish_rt_snapshot();
    e_.set_nle_timeline_rt(nle_timeline_.get());
}

bool DawUi::export_timeline_bounce_wav(const std::string &dst_path) {
    if (dst_path.empty()) return false;
    const uint32_t sr = (session_.sample_rate >= 8000u) ? session_.sample_rate : 48000u;
    const uint64_t tl_end = nle_timeline().timeline_end_smp();
    const size_t total_frames = static_cast<size_t>(std::clamp<uint64_t>(tl_end > 0u ? tl_end : sr, sr / 2u, static_cast<uint64_t>(sr) * 300ull));
    std::vector<float> mix_l(total_frames, 0.0f), mix_r(total_frames, 0.0f);
    std::vector<float> blk_l(1024u, 0.0f), blk_r(1024u, 0.0f);

    bool any_solo = false;
    for (uint32_t t = 0u; t < active_ch_count_; ++t) {
        if (e_.track(t).p.solo.load(std::memory_order_relaxed)) { any_solo = true; break; }
    }

    const float master_gain = std::pow(10.0f, e_.master_db.load(std::memory_order_relaxed) / 20.0f);
    for (uint32_t t = 0u; t < std::min<uint32_t>(active_ch_count_, daw::nle::kNleMaxTracks); ++t) {
        const auto &tr = e_.track(t);
        if (tr.p.mute.load(std::memory_order_relaxed)) continue;
        if (any_solo && !tr.p.solo.load(std::memory_order_relaxed)) continue;
        const float f_db = tr.p.fader_db.load(std::memory_order_relaxed);
        if (f_db <= -59.5f) continue;
        const float g = std::pow(10.0f, f_db / 20.0f) * master_gain;
        const float pan = std::clamp(ch_pan_[t], -1.0f, 1.0f);
        const float gl = g * std::sqrt(0.5f * (1.0f - pan));
        const float gr = g * std::sqrt(0.5f * (1.0f + pan));

        const uint8_t tgen = tr.test_gen_mode.load(std::memory_order_relaxed);
        size_t pos = 0u;
        while (pos < total_frames) {
            const uint32_t chunk = static_cast<uint32_t>(std::min<size_t>(1024u, total_frames - pos));
            nle_timeline().render_track_rt(t, pos, blk_l.data(), blk_r.data(), chunk);
            if (tgen == 1u) {
                for (uint32_t i = 0u; i < chunk; ++i) {
                    const float s = 0.12589254f * std::sin(6.283185307179586f * 1000.0f * static_cast<float>(pos + i) / static_cast<float>(sr));
                    blk_l[i] += s; blk_r[i] += s;
                }
            }
            for (uint32_t i = 0u; i < chunk; ++i) {
                mix_l[pos + i] = std::clamp(mix_l[pos + i] + blk_l[i] * gl, -1.0f, 1.0f);
                mix_r[pos + i] = std::clamp(mix_r[pos + i] + blk_r[i] * gr, -1.0f, 1.0f);
            }
            pos += chunk;
        }
    }

    const auto depth = (nle_bounce_bits_ == 0u) ? daw::nle::BounceBitDepth::Pcm16Tpdf
                     : ((nle_bounce_bits_ == 2u) ? daw::nle::BounceBitDepth::Float32
                                                 : daw::nle::BounceBitDepth::Pcm24);
    return daw::nle::OfflineBounceEngine::write_bwf_stereo(
        dst_path, mix_l.data(), mix_r.data(), total_frames, sr, depth, 0u, "BroadcastDAW Offline Bounce");
}

daw::matrix::DawPatchMatrix &DawUi::patch_matrix() {
    if (!patch_matrix_) {
        patch_matrix_ = std::make_unique<daw::matrix::DawPatchMatrix>();
        patch_matrix_->clear_routes();
    }
    return *patch_matrix_;
}

void DawUi::load_recent_projects() {
    recent_projects_.clear();
    const std::string cfg_dir = lanvid::fs::user_appdata_dir("LanVid/BroadcastDAW");
    const auto fp = lanvid::fs::utf8_to_path(cfg_dir) / "recent_projects.json";
    std::ifstream f(fp, std::ios::binary);
    if (!f) return;
    std::ostringstream ss;
    ss << f.rdbuf();
    const std::string doc = ss.str();
    size_t pos = doc.find('[');
    if (pos == std::string::npos) return;
    while (recent_projects_.size() < 8u) {
        const size_t q0 = doc.find('"', pos + 1u);
        if (q0 == std::string::npos) break;
        std::string val;
        size_t i = q0 + 1u;
        while (i < doc.size() && doc[i] != '"') {
            if (doc[i] == '\\' && i + 1u < doc.size()) {
                ++i;
                if (doc[i] == 'n') val += '\n';
                else if (doc[i] == 'r') val += '\r';
                else val += doc[i];
            } else {
                val += doc[i];
            }
            ++i;
        }
        if (!val.empty()) recent_projects_.push_back(std::move(val));
        pos = i;
    }
}

void DawUi::save_recent_projects() {
    const std::string cfg_dir = lanvid::fs::user_appdata_dir("LanVid/BroadcastDAW");
    const auto dir_p = lanvid::fs::utf8_to_path(cfg_dir);
    std::error_code ec;
    std::filesystem::create_directories(dir_p, ec);
    const auto fp = dir_p / "recent_projects.json";
    std::ostringstream js;
    js << "{\n  \"recent\": [\n";
    for (size_t i = 0u; i < recent_projects_.size() && i < 8u; ++i) {
        if (i > 0u) js << ",\n";
        js << "    \"";
        for (char c : recent_projects_[i]) {
            if (c == '\\') js << "\\\\";
            else if (c == '"') js << "\\\"";
            else js << c;
        }
        js << "\"";
    }
    js << "\n  ]\n}\n";
    std::ofstream f(fp, std::ios::binary | std::ios::trunc);
    if (f) {
        const std::string s = js.str();
        f.write(s.data(), static_cast<std::streamsize>(s.size()));
    }
}

void DawUi::push_recent_project(const std::string &show_dir) {
    if (show_dir.empty()) return;
    recent_projects_.erase(
        std::remove(recent_projects_.begin(), recent_projects_.end(), show_dir),
        recent_projects_.end());
    recent_projects_.insert(recent_projects_.begin(), show_dir);
    if (recent_projects_.size() > 8u) recent_projects_.resize(8u);
    save_recent_projects();
}

void DawUi::new_project_reset() {
    const bool is_rec = (e_.status().transport == daw::TransportState::Recording);
    if (e_.on_air() || is_rec) {
        say("Новий проєкт заблоковано під час ON AIR або запису");
        return;
    }
    e_.stop_transport();
    (void)e_.reset_tracks();
    e_.clear_clips();
    e_.master_db.store(0.0f, std::memory_order_relaxed);
    e_.master_mute.store(false, std::memory_order_relaxed);
    e_.cue_dim.store(false, std::memory_order_relaxed);
    e_.cue_mono.store(false, std::memory_order_relaxed);
    for (uint32_t t = 0u; t < kMaxTracks; ++t) {
        e_.track(t).p.fader_db.store(0.0f, std::memory_order_relaxed);
        e_.track(t).p.trim_db.store(0.0f, std::memory_order_relaxed);
        e_.track(t).p.mute.store(false, std::memory_order_relaxed);
        e_.track(t).p.solo.store(false, std::memory_order_relaxed);
        e_.track(t).arm.store(false, std::memory_order_relaxed);
        e_.track(t).pfl.store(false, std::memory_order_relaxed);
        e_.track(t).dca.store(0u, std::memory_order_relaxed);
        for (uint32_t a = 0u; a < kAux; ++a) e_.track(t).aux_db[a].store(-60.0f, std::memory_order_relaxed);
    }
    for (uint32_t b = 0u; b < kBusCount; ++b) {
        e_.bus(b).level_db.store(0.0f, std::memory_order_relaxed);
        e_.bus(b).mute.store(false, std::memory_order_relaxed);
    }
    for (uint32_t d = 0u; d < kDca; ++d) {
        e_.dca(d).level_db.store(0.0f, std::memory_order_relaxed);
        e_.dca(d).mute.store(false, std::memory_order_relaxed);
    }
    ch_base_fader_.fill(0.0f);
    ch_pan_.fill(0.0f);
    ch_vca_group_.fill(-1);
    ch_mg_group_.fill(-1);
    ch_user_mute_.fill(false);
    vca_db_.fill(0.0f);
    vca_mute_.fill(false);
    vca_solo_.fill(false);
    mg_active_.fill(false);
    active_ch_count_ = 0u;
    active_stem_count_ = 0u;
    active_dca_count_ = 0u;
    active_vca_count_ = 0u;
    active_aux_count_ = 0u;
    active_ret_count_ = 0u;
    active_mm_count_ = 0u;
    sel_ = 0u;
    rename_track_idx_ = -1;
    rename_buf_.clear();
    focus_.clear();
    init_default_strips();

    if (patch_matrix_) {
        patch_matrix_->clear_routes();
        matrix_view_.reset();
    }
    if (nle_timeline_) nle_timeline_->clear_all();
    cartwall_pads_.clear();
    grid_layout_ = GridLayout::One;
    col_split_ = 0.58f;
    row_split_ = 0.52f;
    master_w_ = 296.0f;
    bridge_h_ = 78.0f;
    panel_master_dock_ = true;
    panel_dock_dsp_ = false;
    panel_dock_r128_ = false;
    panel_dock_fx_ = false;
    panel_dock_rec_ = false;
    strip_width_ = StripWidth::Normal;
    close_all_cfx_windows();

    project_name_ = "Без назви";
    project_path_.clear();
    project_dirty_ = false;
    st_ = e_.status();
    plan_ = e_.plan_copy();
    ++view_epoch_;
    say("Створено новий чистий проєкт");
    build();
}

bool DawUi::save_project_to(const std::string &show_dir, std::string &err) {
    namespace fs = std::filesystem;
    if (show_dir.empty()) { err = "Порожній шлях проєкту"; return false; }
    std::string target_dir = show_dir;
    const fs::path p = lanvid::fs::utf8_to_path(target_dir);
    std::string ext = lanvid::fs::path_to_utf8(p.extension());
    for (char &ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (ext == ".json") {
        target_dir = lanvid::fs::path_to_utf8(p.parent_path());
    } else if (ext != ".bdshow") {
        target_dir += ".bdshow";
    }
    const fs::path tp = lanvid::fs::utf8_to_path(target_dir);
    const std::string show_name = lanvid::fs::path_to_utf8(tp.stem());

    daw::show::ShowGridLayoutState gl{};
    gl.grid_layout       = static_cast<uint8_t>(grid_layout_);
    gl.col_split         = col_split_;
    gl.row_split         = row_split_;
    gl.master_w          = master_w_;
    gl.bridge_h          = bridge_h_;
    gl.panel_master_dock = panel_master_dock_;
    gl.panel_dock_dsp    = panel_dock_dsp_;
    gl.panel_dock_r128   = panel_dock_r128_;
    gl.panel_dock_fx     = panel_dock_fx_;
    gl.panel_dock_rec    = panel_dock_rec_;
    gl.strip_width       = static_cast<uint8_t>(strip_width_);

    daw::show::ShowContext sctx{};
    sctx.engine        = &e_;
    sctx.patch_matrix  = &patch_matrix();
    sctx.nle_timeline  = &nle_timeline();
    sctx.grid_layout   = &gl;
    sctx.cartwall_pads = &cartwall_pads_;

    const auto res = daw::show::ShowPackageManager::save_show(target_dir, show_name, sctx);
    if (!res.ok) {
        err = res.error;
        return false;
    }
    save_track_ui_state(target_dir);
    project_path_ = target_dir;
    project_name_ = show_name.empty() ? "Show" : show_name;
    project_dirty_ = false;
    push_recent_project(project_path_);
    ++view_epoch_;
    return true;
}

void DawUi::enable_session_persistence(const std::string &custom_session_dir) {
    session_persistence_enabled_ = true;
    if (!custom_session_dir.empty()) {
        session_dir_ = custom_session_dir;
    } else {
        session_dir_ = lanvid::fs::user_appdata_dir("LanVid/BroadcastDAW/last_session");
    }
    last_autosave_epoch_ = view_epoch_;
    session_autosave_countdown_ = 0;
}

bool DawUi::save_last_session(std::string &err) {
    namespace fs = std::filesystem;
    if (session_dir_.empty()) {
        session_dir_ = lanvid::fs::user_appdata_dir("LanVid/BroadcastDAW/last_session");
    }
    std::error_code ec;
    const fs::path base = lanvid::fs::utf8_to_path(session_dir_);
    fs::create_directories(base, ec);
    const fs::path final_dir = base / "session.bdshow";
    const fs::path tmp_dir   = base / "session.bdshow.tmp";
    const fs::path bak_dir   = base / "session.bdshow.bak";
    fs::remove_all(tmp_dir, ec);
    fs::remove_all(bak_dir, ec);

    daw::show::ShowGridLayoutState gl{};
    gl.grid_layout       = static_cast<uint8_t>(grid_layout_);
    gl.col_split         = col_split_;
    gl.row_split         = row_split_;
    gl.master_w          = master_w_;
    gl.bridge_h          = bridge_h_;
    gl.panel_master_dock = panel_master_dock_;
    gl.panel_dock_dsp    = panel_dock_dsp_;
    gl.panel_dock_r128   = panel_dock_r128_;
    gl.panel_dock_fx     = panel_dock_fx_;
    gl.panel_dock_rec    = panel_dock_rec_;
    gl.strip_width       = static_cast<uint8_t>(strip_width_);

    daw::show::ShowContext sctx{};
    sctx.engine        = &e_;
    sctx.patch_matrix  = &patch_matrix();
    sctx.nle_timeline  = &nle_timeline();
    sctx.grid_layout   = &gl;
    sctx.cartwall_pads = &cartwall_pads_;

    const std::string tmp_utf8 = lanvid::fs::path_to_utf8(tmp_dir);
    const auto res = daw::show::ShowPackageManager::save_show(tmp_utf8, "last_session", sctx);
    if (!res.ok) {
        err = res.error;
        fs::remove_all(tmp_dir, ec);
        return false;
    }
    save_track_ui_state(tmp_utf8, true);

    /* Atomic directory swap: final -> bak, tmp -> final, delete bak */
    if (fs::exists(final_dir, ec)) {
        fs::rename(final_dir, bak_dir, ec);
    }
    fs::rename(tmp_dir, final_dir, ec);
    if (ec) {
        err = "Не вдалося атомарно оновити last_session";
        if (fs::exists(bak_dir, ec) && !fs::exists(final_dir, ec)) fs::rename(bak_dir, final_dir, ec);
        return false;
    }
    fs::remove_all(bak_dir, ec);
    last_autosave_epoch_ = view_epoch_;
    session_autosave_countdown_ = 0;
    return true;
}

bool DawUi::restore_last_session(std::string &err) {
    namespace fs = std::filesystem;
    if (session_dir_.empty()) {
        session_dir_ = lanvid::fs::user_appdata_dir("LanVid/BroadcastDAW/last_session");
    }
    std::error_code ec;
    const fs::path final_dir = lanvid::fs::utf8_to_path(session_dir_) / "session.bdshow";
    if (!fs::exists(final_dir, ec) || !fs::is_directory(final_dir, ec)) {
        return false;
    }
    const std::string dir_utf8 = lanvid::fs::path_to_utf8(final_dir);
    daw::show::ShowGridLayoutState gl{};
    daw::show::ShowContext sctx{};
    sctx.engine        = &e_;
    sctx.patch_matrix  = &patch_matrix();
    sctx.nle_timeline  = &nle_timeline();
    sctx.grid_layout   = &gl;
    sctx.cartwall_pads = &cartwall_pads_;

    if (!daw::show::ShowPackageManager::load_show(dir_utf8, sctx, false, false, err)) {
        return false;
    }
    reload_nle_clip_pcm_if_needed();
    grid_layout_       = static_cast<GridLayout>(std::min<uint8_t>(gl.grid_layout, static_cast<uint8_t>(GridLayout::TwoRow)));
    col_split_         = std::clamp(gl.col_split, 0.22f, 0.78f);
    row_split_         = std::clamp(gl.row_split, 0.22f, 0.78f);
    master_w_          = std::clamp(gl.master_w, 248.0f, 420.0f);
    bridge_h_          = std::clamp(gl.bridge_h, 58.0f, 136.0f);
    panel_master_dock_ = gl.panel_master_dock;
    panel_dock_dsp_    = gl.panel_dock_dsp;
    panel_dock_r128_   = gl.panel_dock_r128;
    panel_dock_fx_     = gl.panel_dock_fx;
    panel_dock_rec_    = gl.panel_dock_rec;
    strip_width_       = static_cast<StripWidth>(std::min<uint8_t>(gl.strip_width, static_cast<uint8_t>(StripWidth::Wide)));

    load_track_ui_state(dir_utf8, true);
    project_dirty_ = false;
    st_ = e_.status();
    plan_ = e_.plan_copy();
    ++view_epoch_;
    last_autosave_epoch_ = view_epoch_;
    session_autosave_countdown_ = 0;
    build();
    return true;
}

void DawUi::save_track_ui_state(const std::string &show_dir, bool is_session_snap) const {
    const std::string cfg_path = show_dir + "/track_ui_state.cfg";
    std::ofstream f = lanvid::fs::open_ofstream_utf8(cfg_path, std::ios::binary | std::ios::trunc);
    if (!f.is_open()) return;
    const RoutingPlan pl = e_.plan_copy();
    f << "V2\n";
    const auto vis = visible_tracks();
    f << "VIS";
    for (uint32_t t : vis) f << ' ' << t;
    f << '\n';
    for (const auto &it : strips_) {
        if (it.visible && it.type != StripType::Channel) {
            f << "BUS|" << static_cast<uint32_t>(it.type) << "|" << it.index << "|" << static_cast<uint32_t>(it.pane) << "\n";
        }
    }
    f << "VIEW|" << static_cast<uint32_t>(view_) << "|" << static_cast<uint32_t>(grid_layout_) << "|"
      << sel_ << "|" << (dark_theme_ ? 1 : 0) << "|" << (lang_en_ ? 1 : 0) << "|" << ui_scale_ << "\n";
    f << "MASTER|" << e_.master_db.load(std::memory_order_relaxed) << "|"
      << (e_.master_mute.load(std::memory_order_relaxed) ? 1 : 0) << "|"
      << (e_.cue_dim.load(std::memory_order_relaxed) ? 1 : 0) << "|"
      << (e_.cue_mono.load(std::memory_order_relaxed) ? 1 : 0) << "\n";
    f << "MOUT|" << static_cast<uint32_t>(pl.bus[kBusPgm].dest.kind) << "|"
      << pl.bus[kBusPgm].dest.ch << "|" << master_cl_pair_ch_ << "\n";
    f << "WIN|" << (win_geom_.valid ? 1 : 0) << "|" << win_geom_.x << "|" << win_geom_.y << "|"
      << win_geom_.w << "|" << win_geom_.h << "|" << (win_geom_.maximized ? 1 : 0) << "\n";
    if (is_session_snap) {
        std::string pn = project_name_, pp = project_path_;
        for (char &ch : pn) if (ch == '\n' || ch == '\r' || ch == '|') ch = ' ';
        for (char &ch : pp) if (ch == '\n' || ch == '\r' || ch == '|') ch = ' ';
        f << "PROJ|" << pn << "|" << pp << "\n";
    }
    for (uint32_t t : vis) {
        std::string safe_name = track_name(t);
        for (char &ch : safe_name) if (ch == '\n' || ch == '\r' || ch == '|') ch = ' ';
        const auto &tr = e_.track(t);
        const auto &cr = pl.ch[t];
        f << "TRK|" << t << "|" << (ch_stereo_[t] ? 1 : 0) << "|" << ch_pan_[t] << "|"
          << (ch_mod_eq_[t] ? 1 : 0) << "|" << (ch_mod_dyn_[t] ? 1 : 0) << "|" << (ch_mod_trim_[t] ? 1 : 0)
          << "|" << safe_name << "|"
          << static_cast<uint32_t>(cr.in_kind) << "|" << cr.in_ch << "|" << static_cast<uint32_t>(cr.in_matrix) << "|"
          << (tr.input_monitor.load(std::memory_order_relaxed) ? 1 : 0) << "|"
          << (tr.arm.load(std::memory_order_relaxed) ? 1 : 0) << "|"
          << tr.p.fader_db.load(std::memory_order_relaxed) << "|"
          << (tr.p.mute.load(std::memory_order_relaxed) ? 1 : 0) << "|"
          << (tr.p.solo.load(std::memory_order_relaxed) ? 1 : 0) << "|"
          << (cr.pgm ? 1 : 0) << "|" << (cr.clean ? 1 : 0) << "|" << static_cast<uint32_t>(cr.stem) << "|"
          << static_cast<uint32_t>(cr.nm1) << "|" << static_cast<uint32_t>(cr.direct.kind) << "|" << cr.direct.ch << "|"
          << (tr.p.eq_on.load(std::memory_order_relaxed) ? 1 : 0) << "|"
          << (tr.p.gate_on.load(std::memory_order_relaxed) ? 1 : 0) << "|"
          << (tr.p.comp_on.load(std::memory_order_relaxed) ? 1 : 0) << "\n";
        for (size_t fi = 0u; fi < track_fx_[t].size(); ++fi) {
            const auto &fx = track_fx_[t][fi];
            std::string fn = fx.name;
            for (char &ch : fn) if (ch == '\n' || ch == '\r' || ch == '|') ch = ' ';
            f << "FX|" << t << "|1|0|" << (fx.bypassed ? 1 : 0) << "|" << fn << "\n";
            if (fx.rt_slot && fx.rt_slot->inst) {
                const uint32_t np = std::min<uint32_t>(fx.rt_slot->inst->num_params(), 256u);
                f << "FXP|" << t << "|" << fi << "|";
                for (uint32_t pi = 0u; pi < np; ++pi) {
                    if (pi > 0u) f << ' ';
                    f << fx.rt_slot->inst->get_param(pi);
                }
                f << "\n";
            }
        }
        for (const auto &sn : track_sends_[t]) {
            f << "SND|" << t << "|" << static_cast<uint32_t>(sn.kind) << "|" << sn.bus_idx
              << "|" << (sn.pre_fader ? 1 : 0) << "|" << sn.level_db << "\n";
        }
    }
}

void DawUi::load_track_ui_state(const std::string &show_dir, bool is_session_snap) {
    const std::string cfg_path = show_dir + "/track_ui_state.cfg";
    std::ifstream f = lanvid::fs::open_ifstream_utf8(cfg_path, std::ios::binary);
    if (!f.is_open()) return;
    std::string line;
    if (!std::getline(f, line) || (line.rfind("V1", 0) != 0 && line.rfind("V2", 0) != 0)) return;
    const bool is_v2 = (line.rfind("V2", 0) == 0);

    for (uint32_t i = 0u; i < kMaxTracks; ++i) {
        track_fx_[i].clear();
        track_sends_[i].clear();
        ch_mod_eq_[i] = false;
        ch_mod_dyn_[i] = false;
        ch_mod_trim_[i] = false;
        e_.chain_fx(i).clear(e_.fx_arena());
        e_.clear_track_cfx(i);
    }

    auto split_pipe = [](const std::string &s) {
        std::vector<std::string> out;
        size_t pos = 0u;
        while (pos <= s.size()) {
            const size_t nxt = s.find('|', pos);
            if (nxt == std::string::npos) { out.push_back(s.substr(pos)); break; }
            out.push_back(s.substr(pos, nxt - pos));
            pos = nxt + 1u;
        }
        return out;
    };

    bool has_vis_line = false;
    std::vector<uint32_t> vis_tracks;
    std::vector<StripItem> saved_buses;
    struct PendingRoute { uint32_t t; ChanRoute cr; };
    std::vector<PendingRoute> pending_routes;

    while (std::getline(f, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        if (line.rfind("VIS", 0) == 0) {
            has_vis_line = true;
            std::istringstream iss(line.substr(3));
            uint32_t t = 0u;
            while (iss >> t) if (t < kMaxTracks) vis_tracks.push_back(t);
        } else if (line.rfind("BUS|", 0) == 0) {
            const auto tok = split_pipe(line);
            if (tok.size() >= 4u) {
                saved_buses.push_back({
                    static_cast<StripType>(std::clamp(std::atoi(tok[1].c_str()), 1, 6)),
                    static_cast<uint32_t>(std::atoi(tok[2].c_str())),
                    static_cast<uint8_t>(std::clamp(std::atoi(tok[3].c_str()), 0, 3)),
                    true
                });
            }
        } else if (line.rfind("VIEW|", 0) == 0) {
            const auto tok = split_pipe(line);
            if (tok.size() >= 7u) {
                view_ = static_cast<View>(std::clamp(std::atoi(tok[1].c_str()), 0, 7));
                grid_layout_ = static_cast<GridLayout>(std::clamp(std::atoi(tok[2].c_str()), 0, 4));
                sel_ = static_cast<uint32_t>(std::clamp(std::atoi(tok[3].c_str()), 0, static_cast<int>(kMaxTracks - 1u)));
                dark_theme_ = (std::atoi(tok[4].c_str()) != 0);
                lang_en_ = (std::atoi(tok[5].c_str()) != 0);
                ui_scale_ = std::clamp(static_cast<float>(std::atof(tok[6].c_str())), 0.75f, 1.40f);
            }
        } else if (line.rfind("MASTER|", 0) == 0) {
            const auto tok = split_pipe(line);
            if (tok.size() >= 5u) {
                e_.master_db.store(static_cast<float>(std::atof(tok[1].c_str())), std::memory_order_relaxed);
                e_.master_mute.store(std::atoi(tok[2].c_str()) != 0, std::memory_order_relaxed);
                e_.cue_dim.store(std::atoi(tok[3].c_str()) != 0, std::memory_order_relaxed);
                e_.cue_mono.store(std::atoi(tok[4].c_str()) != 0, std::memory_order_relaxed);
            }
        } else if (line.rfind("MOUT|", 0) == 0) {
            const auto tok = split_pipe(line);
            if (tok.size() >= 4u) {
                const uint8_t dk = static_cast<uint8_t>(std::clamp(std::atoi(tok[1].c_str()), 0, 2));
                const uint16_t dch = static_cast<uint16_t>(std::clamp(std::atoi(tok[2].c_str()), 0, static_cast<int>(kMaxIo - 2u)));
                master_cl_pair_ch_ = static_cast<uint16_t>(std::clamp(std::atoi(tok[3].c_str()) & ~1, 0, static_cast<int>(kMaxIo - 2u)));
                e_.set_bus_dest(kBusPgm, Dest{ dk, dch });
            }
        } else if (line.rfind("WIN|", 0) == 0) {
            const auto tok = split_pipe(line);
            if (tok.size() >= 7u) {
                win_geom_.valid = (std::atoi(tok[1].c_str()) != 0);
                win_geom_.x = std::atoi(tok[2].c_str());
                win_geom_.y = std::atoi(tok[3].c_str());
                win_geom_.w = std::max(640, std::atoi(tok[4].c_str()));
                win_geom_.h = std::max(480, std::atoi(tok[5].c_str()));
                win_geom_.maximized = (std::atoi(tok[6].c_str()) != 0);
            }
        } else if (is_session_snap && line.rfind("PROJ|", 0) == 0) {
            const auto tok = split_pipe(line);
            if (tok.size() >= 3u) {
                project_name_ = tok[1].empty() ? "Без назви" : tok[1];
                project_path_ = tok[2];
            }
        } else if (line.rfind("TRK|", 0) == 0) {
            const auto tok = split_pipe(line);
            if (tok.size() >= 8u) {
                const uint32_t t = static_cast<uint32_t>(std::atoi(tok[1].c_str()));
                if (t < kMaxTracks) {
                    ch_stereo_[t] = (std::atoi(tok[2].c_str()) != 0);
                    ch_pan_[t] = static_cast<float>(std::atof(tok[3].c_str()));
                    ch_mod_eq_[t] = (std::atoi(tok[4].c_str()) != 0);
                    ch_mod_dyn_[t] = (std::atoi(tok[5].c_str()) != 0);
                    ch_mod_trim_[t] = (std::atoi(tok[6].c_str()) != 0);
                    ch_names_[t] = tok[7].empty() ? ("Доріжка " + std::to_string(t + 1u)) : tok[7];
                    if (tok.size() >= 25u) {
                        auto &tr = e_.track(t);
                        ChanRoute cr{};
                        cr.in_kind   = static_cast<uint8_t>(std::atoi(tok[8].c_str()));
                        cr.in_ch     = static_cast<uint16_t>(std::atoi(tok[9].c_str()));
                        cr.in_matrix = static_cast<uint8_t>(std::atoi(tok[10].c_str()));
                        tr.input_monitor.store(std::atoi(tok[11].c_str()) != 0, std::memory_order_relaxed);
                        tr.arm.store(std::atoi(tok[12].c_str()) != 0, std::memory_order_relaxed);
                        const float fdb = static_cast<float>(std::atof(tok[13].c_str()));
                        tr.p.fader_db.store(fdb, std::memory_order_relaxed);
                        ch_base_fader_[t] = fdb;
                        const bool m = (std::atoi(tok[14].c_str()) != 0);
                        tr.p.mute.store(m, std::memory_order_relaxed);
                        ch_user_mute_[t] = m;
                        tr.p.solo.store(std::atoi(tok[15].c_str()) != 0, std::memory_order_relaxed);
                        cr.pgm         = (std::atoi(tok[16].c_str()) != 0);
                        cr.clean       = (std::atoi(tok[17].c_str()) != 0);
                        cr.stem        = static_cast<uint8_t>(std::atoi(tok[18].c_str()));
                        cr.nm1         = static_cast<uint8_t>(std::atoi(tok[19].c_str()));
                        cr.direct.kind = static_cast<uint8_t>(std::atoi(tok[20].c_str()));
                        cr.direct.ch   = static_cast<uint16_t>(std::atoi(tok[21].c_str()));
                        tr.p.eq_on.store(std::atoi(tok[22].c_str()) != 0, std::memory_order_relaxed);
                        tr.p.gate_on.store(std::atoi(tok[23].c_str()) != 0, std::memory_order_relaxed);
                        tr.p.comp_on.store(std::atoi(tok[24].c_str()) != 0, std::memory_order_relaxed);
                        tr.p.pan.store(ch_pan_[t], std::memory_order_relaxed);
                        pending_routes.push_back({ t, cr });
                    }
                }
            }
        } else if (line.rfind("FX|", 0) == 0) {
            const auto tok = split_pipe(line);
            if (tok.size() >= 6u) {
                const uint32_t t = static_cast<uint32_t>(std::atoi(tok[1].c_str()));
                if (t < kMaxTracks && track_fx_[t].size() < 16u) {
                    const bool byp = (std::atoi(tok[4].c_str()) != 0);
                    const std::string nm = tok[5];
                    std::string err;
                    if (auto rt_sl = e_.add_track_cfx(t, nm, err)) {
                        rt_sl->bypassed.store(byp, std::memory_order_release);
                        TrackFxSlot sl{};
                        sl.name = nm;
                        sl.bypassed = byp;
                        sl.rt_slot = std::move(rt_sl);
                        track_fx_[t].push_back(std::move(sl));
                    }
                }
            }
        } else if (line.rfind("FXP|", 0) == 0) {
            const auto tok = split_pipe(line);
            if (tok.size() >= 4u) {
                const uint32_t t = static_cast<uint32_t>(std::atoi(tok[1].c_str()));
                const size_t fi = static_cast<size_t>(std::atoi(tok[2].c_str()));
                if (t < kMaxTracks && fi < track_fx_[t].size() && track_fx_[t][fi].rt_slot && track_fx_[t][fi].rt_slot->inst) {
                    auto &inst = *track_fx_[t][fi].rt_slot->inst;
                    std::istringstream iss(tok[3]);
                    float v = 0.0f;
                    uint32_t pi = 0u;
                    while (iss >> v && pi < inst.num_params()) {
                        inst.set_param_rt(pi++, v);
                    }
                }
            }
        } else if (line.rfind("SND|", 0) == 0) {
            const auto tok = split_pipe(line);
            if (tok.size() >= 6u) {
                const uint32_t t = static_cast<uint32_t>(std::atoi(tok[1].c_str()));
                if (t < kMaxTracks) {
                    TrackSendSlot sl{};
                    sl.kind = static_cast<SendTargetKind>(std::min<int>(std::atoi(tok[2].c_str()), 3));
                    sl.bus_idx = static_cast<uint32_t>(std::atoi(tok[3].c_str()));
                    sl.pre_fader = (std::atoi(tok[4].c_str()) != 0);
                    sl.level_db = static_cast<float>(std::atof(tok[5].c_str()));
                    track_sends_[t].push_back(sl);
                }
            }
        }
    }

    if (has_vis_line) {
        strips_.clear();
        for (uint32_t i = 0u; i < kMaxTracks; ++i) e_.track(i).exists.store(false, std::memory_order_release);
        uint32_t max_t = 0u;
        for (uint32_t t : vis_tracks) {
            e_.track(t).exists.store(true, std::memory_order_release);
            strips_.push_back({ StripType::Channel, t, 0u, true });
            if (t + 1u > max_t) max_t = t + 1u;
        }
        active_ch_count_ = max_t;
        if (is_v2) {
            for (const auto &b : saved_buses) strips_.push_back(b);
        }
        sel_ = vis_tracks.empty() ? 0u : vis_tracks.front();
    }

    if (!pending_routes.empty()) {
        e_.edit([&pending_routes](RoutingPlan &p) {
            for (const auto &pr : pending_routes) {
                p.ch[pr.t] = pr.cr;
            }
        });
    }

    for (uint32_t t = 0u; t < kMaxTracks; ++t) {
        for (const auto &sn : track_sends_[t]) {
            if (sn.kind == SendTargetKind::Aux || sn.kind == SendTargetKind::Iem) {
                const uint32_t a = sn.bus_idx % kAux;
                e_.track(t).aux_db[a].store(sn.level_db, std::memory_order_relaxed);
                e_.set_aux(t, a, true, sn.pre_fader);
            } else if (sn.kind == SendTargetKind::MixMinus) {
                e_.set_nm1(t, static_cast<uint8_t>((sn.bus_idx % kMixMinus) + 1u));
            } else if (sn.kind == SendTargetKind::Stem) {
                e_.set_stem(t, static_cast<uint8_t>((sn.bus_idx % kStems) + 1u));
            }
        }
    }
    e_.flush_routing();
}

bool DawUi::load_project_from(const std::string &show_dir_or_manifest, std::string &err) {
    namespace fs = std::filesystem;
    if (show_dir_or_manifest.empty()) { err = "Порожній шлях"; return false; }
    fs::path p = lanvid::fs::utf8_to_path(show_dir_or_manifest);
    std::error_code ec;
    if (!fs::is_directory(p, ec)) {
        p = p.parent_path();
    }
    const std::string dir_utf8 = lanvid::fs::path_to_utf8(p);

    daw::show::ShowGridLayoutState gl{};
    daw::show::ShowContext sctx{};
    sctx.engine        = &e_;
    sctx.patch_matrix  = &patch_matrix();
    sctx.nle_timeline  = &nle_timeline();
    sctx.grid_layout   = &gl;
    sctx.cartwall_pads = &cartwall_pads_;

    const bool is_rec = (e_.status().transport == daw::TransportState::Recording);
    if (!daw::show::ShowPackageManager::load_show(dir_utf8, sctx, e_.on_air(), is_rec, err)) {
        return false;
    }
    reload_nle_clip_pcm_if_needed();

    grid_layout_       = static_cast<GridLayout>(std::min<uint8_t>(gl.grid_layout, static_cast<uint8_t>(GridLayout::TwoRow)));
    col_split_         = std::clamp(gl.col_split, 0.22f, 0.78f);
    row_split_         = std::clamp(gl.row_split, 0.22f, 0.78f);
    master_w_          = std::clamp(gl.master_w, 248.0f, 420.0f);
    bridge_h_          = std::clamp(gl.bridge_h, 58.0f, 136.0f);
    panel_master_dock_ = gl.panel_master_dock;
    panel_dock_dsp_    = gl.panel_dock_dsp;
    panel_dock_r128_   = gl.panel_dock_r128;
    panel_dock_fx_     = gl.panel_dock_fx;
    panel_dock_rec_    = gl.panel_dock_rec;
    strip_width_       = static_cast<StripWidth>(std::min<uint8_t>(gl.strip_width, static_cast<uint8_t>(StripWidth::Wide)));

    for (uint32_t t = 0u; t < kMaxTracks; ++t) {
        ch_base_fader_[t] = e_.track(t).p.fader_db.load(std::memory_order_relaxed);
        ch_user_mute_[t]  = e_.track(t).p.mute.load(std::memory_order_relaxed);
    }
    load_track_ui_state(dir_utf8);

    project_path_ = dir_utf8;
    const std::string stem = lanvid::fs::path_to_utf8(p.stem());
    project_name_ = stem.empty() ? "Show" : stem;
    project_dirty_ = false;
    push_recent_project(project_path_);
    st_ = e_.status();
    plan_ = e_.plan_copy();
    ++view_epoch_;
    return true;
}

bool DawUi::collect_and_copy_project_media(uint32_t &copied_out, std::string &err) {
    copied_out = 0u;
    if (project_path_.empty()) {
        err = "Спочатку збережіть проєкт (.bdshow)";
        return false;
    }
    daw::show::ShowContext sctx{};
    sctx.nle_timeline  = &nle_timeline();
    sctx.cartwall_pads = &cartwall_pads_;
    const bool is_rec = (e_.status().transport == daw::TransportState::Recording);
    if (!daw::show::ShowPackageManager::collect_and_copy_media(project_path_, sctx, e_.on_air(), is_rec, copied_out, err)) {
        return false;
    }
    return save_project_to(project_path_, err);
}

void DawUi::action_file_new() {
    if (project_dirty_) {
        popover_ = PopoverKind::ConfirmNew;
        ++view_epoch_;
        build();
    } else {
        popover_ = PopoverKind::None;
        new_project_reset();
    }
}

void DawUi::action_file_open() {
    popover_ = PopoverKind::None;
    const std::string init_dir = lanvid::fs::user_documents_dir("BroadcastDAW/Shows");
    std::string chosen;
    if (open_file_picker_) {
        chosen = open_file_picker_("Відкрити проєкт BroadcastDAW", "BroadcastDAW Show (show_manifest.json)", "show_manifest.json;*.bdshow", init_dir.c_str());
    } else if (pick_folder_) {
        chosen = pick_folder_("Виберіть папку проєкту .bdshow");
    }
    if (!chosen.empty()) {
        std::string err;
        if (load_project_from(chosen, err)) say("Проєкт відкрито: " + project_name_);
        else say("Помилка відкриття: " + err);
    }
    ++view_epoch_;
    build();
}

void DawUi::action_file_open_folder() {
    popover_ = PopoverKind::None;
    if (pick_folder_) {
        const std::string dir = pick_folder_("Виберіть папку проєкту (.bdshow)");
        if (!dir.empty()) {
            std::string err;
            if (load_project_from(dir, err)) say("Проєкт відкрито: " + project_name_);
            else say("Помилка відкриття: " + err);
        }
    }
    ++view_epoch_;
    build();
}

void DawUi::action_file_save(bool force_save_as) {
    popover_ = PopoverKind::None;
    std::string target = (!force_save_as && !project_path_.empty()) ? project_path_ : std::string{};
    if (target.empty() && save_file_picker_) {
        const std::string init_dir = lanvid::fs::user_documents_dir("BroadcastDAW/Shows");
        const std::string def_name = (project_name_.empty() || project_name_ == "Без назви")
            ? "NewShow.bdshow" : (project_name_ + ".bdshow");
        target = save_file_picker_("Зберегти проєкт BroadcastDAW", def_name.c_str(),
                                   "BroadcastDAW Show (*.bdshow)", "*.bdshow", "bdshow", init_dir.c_str());
    }
    if (!target.empty()) {
        std::string err;
        if (save_project_to(target, err)) say("Проєкт збережено: " + project_name_ + ".bdshow");
        else say("Помилка збереження: " + err);
    }
    ++view_epoch_;
    build();
}

void DawUi::action_file_collect_media() {
    popover_ = PopoverKind::None;
    if (project_path_.empty()) {
        action_file_save(true);
        if (project_path_.empty()) return;
    }
    uint32_t copied = 0u;
    std::string err;
    if (collect_and_copy_project_media(copied, err)) {
        say("Зібрано медіафайлів у Media/: " + std::to_string(copied));
    } else {
        say("Помилка збору медіа: " + err);
    }
    ++view_epoch_;
    build();
}

void DawUi::action_file_import_audio() {
    popover_ = PopoverKind::None;
    if (open_file_picker_) {
        const std::string init_dir = lanvid::fs::user_documents_dir("BroadcastDAW");
        const std::string chosen = open_file_picker_("Імпорт аудіофайлу (.wav, .bwf)", "Audio Files (*.wav;*.bwf)", "*.wav;*.bwf", init_dir.c_str());
        if (!chosen.empty()) {
            handle_dropped_files({ chosen });
            return;
        }
    }
    ++view_epoch_;
    build();
}

void DawUi::action_file_import_flm() {
    popover_ = PopoverKind::None;
    if (open_file_picker_) {
        const std::string init_dir = lanvid::fs::user_documents_dir("BroadcastDAW");
        const std::string chosen = open_file_picker_("Імпорт проєкту Fairlight (.flm)", "Fairlight Project (*.flm)", "*.flm", init_dir.c_str());
        if (!chosen.empty()) {
            handle_dropped_files({ chosen });
            return;
        }
    }
    ++view_epoch_;
    build();
}

void DawUi::action_file_export_bounce() {
    popover_ = PopoverKind::None;
    set_view(View::Arrange);
    nle_bounce_open_ = true;
    if (save_file_picker_ && !e_.on_air()) {
        const std::string init_dir = lanvid::fs::user_documents_dir("BroadcastDAW/Exports");
        const std::string def_name = (project_name_.empty() || project_name_ == "Без назви")
            ? "BroadcastMix.wav" : (project_name_ + "_Mix.wav");
        const std::string dst = save_file_picker_("Експорт аудіо / Offline Bounce", def_name.c_str(),
                                                  "WAV Audio (*.wav)", "*.wav", "wav", init_dir.c_str());
        if (!dst.empty()) {
            const bool ok = export_timeline_bounce_wav(dst);
            say(ok ? "Експорт аудіо завершено" : "Помилка експорту аудіо");
        }
    }
    ++view_epoch_;
    build();
}

} /* namespace daw::ui */
