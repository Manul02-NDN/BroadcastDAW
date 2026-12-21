#include "daw_ui.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sstream>

namespace daw::ui {

namespace {
constexpr Color kBg{ 0.071f, 0.078f, 0.090f, 1.f };
constexpr Color kPanel{ 0.106f, 0.118f, 0.137f, 1.f };
constexpr Color kPanel2{ 0.137f, 0.153f, 0.176f, 1.f };
constexpr Color kLine{ 0.224f, 0.247f, 0.282f, 1.f };
constexpr Color kText{ 0.886f, 0.906f, 0.929f, 1.f };
constexpr Color kDim{ 0.545f, 0.580f, 0.624f, 1.f };
constexpr Color kAccent{ 0.204f, 0.596f, 0.859f, 1.f };
constexpr Color kGreen{ 0.180f, 0.800f, 0.443f, 1.f };
constexpr Color kAmber{ 0.953f, 0.612f, 0.071f, 1.f };
constexpr Color kRed{ 0.906f, 0.298f, 0.235f, 1.f };
constexpr Color kYellow{ 0.85f, 0.78f, 0.20f, 1.f };
constexpr Color kViolet{ 0.608f, 0.349f, 0.714f, 1.f };
constexpr Color kMeterBg{ 0.050f, 0.055f, 0.064f, 1.f };
constexpr Color kInk{ 0.05f, 0.05f, 0.06f, 1.f };

constexpr float kStripTop = 128.0f;
constexpr float kRow = 20.0f, kPitch = 22.0f;
constexpr double kPreroll[] = { 0.0, 2.0, 5.0, 10.0, 15.0, 30.0, 60.0 };

std::string f1(const char *f, double v) {
    char b[64];
    std::snprintf(b, sizeof(b), f, v);
    return b;
}
std::string tstr(uint64_t samples, uint32_t rate) {
    const double s = rate != 0u ? static_cast<double>(samples) / rate : 0.0;
    const int m = static_cast<int>(s / 60.0);
    char b[32];
    std::snprintf(b, sizeof(b), "%02d:%06.3f", m, s - m * 60.0);
    return b;
}
std::string hms(double s) {
    const long t = static_cast<long>(s);
    char b[32];
    std::snprintf(b, sizeof(b), "%02ld:%02ld:%02ld", t / 3600, (t / 60) % 60, t % 60);
    return b;
}
Color pill_color(uint32_t s) {
    switch (s) {
    case CL_LINK_LIVE_L0_EXACT: case CL_LINK_LIVE: return kGreen;
    case CL_LINK_FEC_HEALING: case CL_LINK_CONCEALING: return kAmber;
    case CL_LINK_GAP: case CL_LINK_ERROR: return kRed;
    case CL_LINK_CALIBRATING: case CL_LINK_WAITING: case CL_LINK_STARTING: return kAccent;
    default: return kDim;
    }
}
float meter_pos(float lin) {
    const float db = gain_to_db(lin);
    return std::clamp((db + 60.0f) / 66.0f, 0.0f, 1.0f); /* -60 .. +6 dBFS */
}
Color meter_color(float lin) {
    const float db = gain_to_db(lin);
    return db > -1.0f ? kRed : (db > -12.0f ? kAmber : kGreen);
}
std::string in_label(const ChanRoute &r) {
    const auto k = static_cast<InKind>(r.in_kind);
    if (k == InKind::Hw) return "HW " + std::to_string(r.in_ch + 1u);
    if (k == InKind::CrossLink) return "CL " + std::to_string(r.in_ch + 1u);
    return "IN —";
}
std::string dest_label(const Dest &d, bool stereo = false) {
    const auto k = static_cast<DestKind>(d.kind);
    const std::string ch = std::to_string(d.ch + 1u) + (stereo ? "-" + std::to_string(d.ch + 2u) : std::string());
    if (k == DestKind::Hw) return "→HW " + ch;
    if (k == DestKind::CrossLink) return "→CL " + ch;
    return "→ —";
}
uint32_t first_dca(uint16_t m) {
    for (uint32_t d = 0; d < kDca; ++d) if ((m >> d & 1u) != 0u) return d + 1u;
    return 0u;
}
void bump(std::atomic<float> &a, float d, float lo, float hi) { a.store(std::clamp(std::round((a.load() + d) * 10.0f) / 10.0f, lo, hi)); }
void fader_step(std::atomic<float> &a, bool up) {
    const float v = a.load();
    if (up) a.store(v <= -120.0f ? -60.0f : std::min(12.0f, v + 1.0f));
    else a.store(v <= -60.0f ? -120.0f : std::max(-120.0f, v - 1.0f));
}
std::string db_text(float db) { return db <= -120.0f ? std::string("-inf") : f1("%+.1f", db); }
uint32_t id_num(const std::string &id, size_t prefix) { return static_cast<uint32_t>(std::stoul(id.substr(prefix))); }
bool starts(const std::string &s, const char *p) { return s.rfind(p, 0) == 0; }
} /* namespace */

DawUi::DawUi(Engine &e) : e_(e) {
    session_ = e_.config();
    devices_ = io::AudioDevice::list();
    plan_ = e_.plan_copy();
    layout(w_, h_);
}

void DawUi::say(const std::string &s) {
    toast_ = s;
    toast_ticks_ = 240;
}

void DawUi::add(const std::string &id, const std::string &label, Kind k, Rect r, std::function<void()> act, std::function<bool()> active) {
    Control c;
    c.id = id;
    c.label = label;
    c.kind = k;
    c.rect = r;
    c.action = std::move(act);
    c.active = std::move(active);
    controls_.push_back(std::move(c));
}

void DawUi::layout(float w, float h) {
    w_ = std::max(w, 1600.f);
    h_ = std::max(h, 900.f);
    build();
}

void DawUi::restart() {
    if (e_.running() && e_.on_air()) { say("ON AIR: release ON AIR to restart the engine (the change applies at the next start)"); e_.touch(); return; }
    if (e_.running()) e_.stop();
    std::string err;
    if (!e_.start(session_, err)) say("engine: " + err);
    else say(std::string("engine running: ") + (session_.clock == ClockMode::Hybrid ? "Hybrid Monitor + CrossLink" : "Pure CrossLink Engine Clock"));
}

void DawUi::set_view(View v, uint32_t arg) {
    view_ = v;
    if (v == View::Bank) bank_ = arg % kBanks;
    if (v == View::Dca) dca_sel_ = arg % kDca;
    ++view_epoch_;
    build();
}

std::vector<uint32_t> DawUi::visible_tracks() const {
    std::vector<uint32_t> v;
    if (view_ == View::Bank) {
        for (uint32_t k = 0; k < kBankSize; ++k) v.push_back(bank_ * kBankSize + k);
    } else if (view_ == View::Dca) {
        for (uint32_t t = 0; t < kMaxTracks && v.size() < kBankSize; ++t)
            if ((e_.track(t).dca.load() >> dca_sel_ & 1u) != 0u) v.push_back(t);
    }
    return v;
}

std::vector<uint32_t> DawUi::view_buses() const {
    std::vector<uint32_t> v;
    if (view_ == View::Stems) for (uint32_t s = 0; s < kStems; ++s) v.push_back(kBusStem0 + s);
    if (view_ == View::Aux) for (uint32_t k = 0; k < kAux; ++k) v.push_back(kBusAux0 + k);
    if (view_ == View::MixMinus) for (uint32_t k = 0; k < kMixMinus; ++k) v.push_back(kBusMm0 + k);
    if (view_ == View::Masters) v = { kBusPgm, kBusClean, kBusCue };
    return v;
}

void DawUi::build() {
    controls_.clear();
    /* ================= HUD row: transport, ON AIR, engine, Link Pill, CrossLink ================= */
    const float ty = 12, th = 40;
    add("transport.rtz", "|◀", Kind::Button, { 12, ty, 46, th }, [this]() { e_.locate(0u); say("return to zero"); });
    add("transport.stop", "■", Kind::Button, { 62, ty, 46, th }, [this]() { e_.stop_transport(); },
        [this]() { return e_.transport() == TransportState::Stopped; });
    add("transport.play", "▶", Kind::Toggle, { 112, ty, 46, th }, [this]() {
        if (!e_.running()) restart();
        if (!e_.play()) say("play: engine not running");
    }, [this]() { return e_.transport() == TransportState::Playing; });
    add("transport.record", "●", Kind::Toggle, { 162, ty, 46, th }, [this]() {
        if (e_.config().rec_dir.empty() && pick_folder_) {
            const std::string d = pick_folder_("Folder for the black-box recordings");
            if (!d.empty()) e_.set_record_dir(d);
        }
        if (!e_.running()) restart();
        if (!e_.record()) say("record: choose a record folder and arm channels");
    }, [this]() { return e_.transport() == TransportState::Recording; });
    add("onair", "ON AIR", Kind::Toggle, { 380, ty, 110, th }, [this]() {
        const bool on = !e_.on_air();
        e_.set_on_air(on);
        say(on ? "ON AIR: PGM / Clean locked (PFL / AFL to Cue only; stop, patch, soundcheck and close need the unlock)" : "ON AIR released");
    }, [this]() { return e_.on_air(); });
    add("engine.power", "ENGINE", Kind::Toggle, { 494, ty, 76, th }, [this]() {
        if (e_.running()) {
            std::string why;
            if (!e_.power_off(why)) { say(why); e_.touch(); }
            else say("engine stopped");
        } else {
            restart();
        }
    }, [this]() { return e_.running(); });
    add("clock.pure", "PURE CLOCK", Kind::Segment, { 576, ty, 90, 19 }, [this]() { session_.clock = ClockMode::PureEngine; if (e_.running()) restart(); else e_.touch(); },
        [this]() { return session_.clock == ClockMode::PureEngine; });
    add("clock.hybrid", "HYBRID", Kind::Segment, { 576, ty + 21, 90, 19 }, [this]() {
        session_.clock = ClockMode::Hybrid;
        if (e_.running()) restart(); else e_.touch();
    }, [this]() { return session_.clock == ClockMode::Hybrid; });
    add("rate.48", "48k", Kind::Segment, { 670, ty, 44, 19 }, [this]() { session_.sample_rate = 48000u; if (e_.running()) restart(); else e_.touch(); },
        [this]() { return session_.sample_rate == 48000u; });
    add("rate.96", "96k", Kind::Segment, { 670, ty + 21, 44, 19 }, [this]() { session_.sample_rate = 96000u; if (e_.running()) restart(); else e_.touch(); },
        [this]() { return session_.sample_rate == 96000u; });
    add("block.minus", "−", Kind::Button, { 718, ty, 24, th }, [this]() {
        session_.block = std::max(32u, session_.block / 2u);
        if (e_.running()) restart(); else e_.touch();
    });
    add("block.plus", "+", Kind::Button, { 790, ty, 24, th }, [this]() {
        session_.block = std::min(2048u, session_.block * 2u);
        if (e_.running()) restart(); else e_.touch();
    });
    add("device.next", "Device", Kind::Button, { 818, ty, 140, th }, [this]() {
        devices_ = io::AudioDevice::list();
        if (devices_.empty()) { ++device_idx_; session_.device.clear(); e_.touch(); say("no audio devices"); return; }
        device_idx_ = (device_idx_ + 1u) % (devices_.size() + 1u);
        session_.device = device_idx_ == 0u ? std::string() : devices_[device_idx_ - 1u].name;
        e_.touch();
        say("device: " + (session_.device.empty() ? std::string("system default output") : session_.device) + (session_.clock == ClockMode::Hybrid ? "" : " (used in HYBRID)"));
        if (e_.running() && session_.clock == ClockMode::Hybrid) restart();
    });
    const float rx = w_ - 240;
    add("cl.node", "NODE", Kind::Toggle, { rx, ty, 72, 19 }, [this]() {
        if (e_.node_running()) { e_.stop_node(); say("crosslink_node stopped"); return; }
        std::string err;
        const std::string peer = node_mode_ == 1 ? std::string() : peer_text_;
        if (node_mode_ != 1 && peer.empty()) { say("enter the peer IP:port first"); e_.touch(); return; }
        if (!e_.start_node(peer, node_mode_ == 2, err)) say("node: " + err);
        else say("crosslink_node " + e_.last_node_args());
    }, [this]() { return e_.node_running(); });
    add("cl.studio", "STUDIO", Kind::Button, { rx, ty + 21, 72, 19 }, [this]() {
        std::string err;
        e_.touch();
        const bool ok = open_studio_ ? open_studio_(err) : e_.open_studio(err);
        if (!ok) { say(err); return; }
        ++studio_opens_;
        say("CrossLink Studio opened");
    });
    const char *nm[3] = { "TX", "RX", "DUP" };
    for (int i = 0; i < 3; ++i)
        add(std::string("cl.mode.") + nm[i], nm[i], Kind::Segment, { rx + 78 + i * 38.f, ty, 36, 19 }, [this, i]() { node_mode_ = i; ++view_epoch_; },
            [this, i]() { return node_mode_ == i; });
    add("cl.peer", "peer IP:port", Kind::Field, { rx + 78, ty + 21, 150, 19 }, [this]() { focus_ = "cl.peer"; ++view_epoch_; });

    /* ================= row 2: clips, patch, soundcheck ================= */
    const float by = 70, bh = 24;
    add("files.import", "IMPORT CLIPS…", Kind::Button, { 12, by, 110, bh }, [this]() {
        const std::string d = pick_folder_ ? pick_folder_("Folder with track_001.wav … track_256.wav") : std::string();
        if (d.empty()) { say("import cancelled"); return; }
        if (!e_.running()) restart();
        std::string err;
        const int n = e_.load_clips(d, err);
        say(std::to_string(n < 0 ? 0 : n) + " clip(s) loaded" + (err.empty() ? "" : " — " + err));
    });
    add("files.loadrec", "LOAD LAST REC", Kind::Button, { 126, by, 110, bh }, [this]() {
        const std::string last = e_.last_recording();
        if (last.empty()) { say("no recording yet"); e_.touch(); return; }
        std::string err;
        const int n = e_.load_clips(last, err);
        say(std::to_string(n < 0 ? 0 : n) + " channel(s) from the last recording for Virtual Soundcheck" + (err.empty() ? "" : " — " + err));
    });
    add("files.clear", "CLEAR CLIPS", Kind::Button, { 240, by, 90, bh }, [this]() { e_.clear_clips(); say("clips cleared"); });
    add("files.recdir", "REC FOLDER…", Kind::Button, { 334, by, 100, bh }, [this]() {
        const std::string d = pick_folder_ ? pick_folder_("Folder for the black-box recordings") : std::string();
        if (d.empty()) { say("cancelled"); return; }
        e_.set_record_dir(d);
        say("recording to " + d);
    });
    const uint32_t sizes[4] = { 8u, 16u, 32u, 256u };
    for (int i = 0; i < 4; ++i) {
        const uint32_t n = sizes[i];
        add("patch.in." + std::to_string(n), std::to_string(n), Kind::Button, { 524 + i * 42.f, by, 40, bh }, [this, n]() {
            if (!e_.patch_cl_inputs(n)) { say("ON AIR: patching is locked"); e_.touch(); return; }
            say("CrossLink In 1-" + std::to_string(n) + " → channels 1-" + std::to_string(n) + " (armed)");
        });
        add("patch.out." + std::to_string(n), std::to_string(n), Kind::Button, { 774 + i * 42.f, by, 40, bh }, [this, n]() {
            if (!e_.patch_cl_outputs(n)) { say("ON AIR: patching is locked"); e_.touch(); return; }
            say("channels 1-" + std::to_string(n) + " → CrossLink Out 1-" + std::to_string(n));
        });
    }
    add("patch.hw.2", "HW IN 1-2", Kind::Button, { 948, by, 76, bh }, [this]() {
        if (!e_.patch_hw_inputs(2u)) { say("ON AIR: patching is locked"); e_.touch(); return; }
        say("HW In 1-2 → channels 1-2");
    });
    add("patch.reset", "RESET", Kind::Button, { 1028, by, 56, bh }, [this]() {
        if (!e_.reset_tracks()) { say("ON AIR: reset is locked"); e_.touch(); return; }
        say("all channels reset");
    });
    add("vsc.live", "LIVE", Kind::Segment, { 1094, by, 60, bh }, [this]() {
        if (!e_.set_vsc_all(false)) { say("ON AIR: soundcheck switching is locked"); e_.touch(); return; }
        say("LIVE inputs (5 ms crossfade)");
    }, [this]() { return e_.vsc_count() == 0u; });
    add("vsc.virtual", "VIRTUAL SOUNDCHECK", Kind::Segment, { 1156, by, 140, bh }, [this]() {
        if (!e_.set_vsc_all(true)) { say("ON AIR: soundcheck switching is locked"); e_.touch(); return; }
        say("Virtual Soundcheck: the recording plays into the channels (5 ms crossfade)");
    }, [this]() { return e_.vsc_count() != 0u; });
    const float px = w_ - 232, pw = 220;
    add("cue.clear", "CLEAR CUE", Kind::Button, { px, by, pw, bh }, [this]() { e_.clear_cue(); say("cue cleared: Cue follows PGM"); },
        [this]() { return e_.cue_active(); });

    /* ================= navigation row (DCA Spill) ================= */
    const float ny = 100, nh = 22;
    add("view.overview", "OVERVIEW 256", Kind::Segment, { 12, ny, 92, nh }, [this]() { set_view(View::Overview); }, [this]() { return view_ == View::Overview; });
    add("bank.prev", "◀", Kind::Button, { 108, ny, 24, nh }, [this]() { set_view(View::Bank, (bank_ + kBanks - 1u) % kBanks); });
    add("view.bank", "CH", Kind::Segment, { 134, ny, 84, nh }, [this]() { set_view(View::Bank, bank_); }, [this]() { return view_ == View::Bank; });
    add("bank.next", "▶", Kind::Button, { 220, ny, 24, nh }, [this]() { set_view(View::Bank, (bank_ + 1u) % kBanks); });
    for (uint32_t d = 0; d < kDca; ++d)
        add("view.dca." + std::to_string(d + 1u), std::to_string(d + 1u), Kind::Segment, { 284 + d * 28.f, ny, 26, nh }, [this, d]() { set_view(View::Dca, d); },
            [this, d]() { return view_ == View::Dca && dca_sel_ == d; });
    add("view.stems", "STEMS", Kind::Segment, { 736, ny, 60, nh }, [this]() { set_view(View::Stems); }, [this]() { return view_ == View::Stems; });
    add("view.aux", "AUX/IEM", Kind::Segment, { 800, ny, 66, nh }, [this]() { set_view(View::Aux); }, [this]() { return view_ == View::Aux; });
    add("view.mm", "N-1", Kind::Segment, { 870, ny, 50, nh }, [this]() { set_view(View::MixMinus); }, [this]() { return view_ == View::MixMinus; });
    add("view.masters", "MASTERS", Kind::Segment, { 924, ny, 76, nh }, [this]() { set_view(View::Masters); }, [this]() { return view_ == View::Masters; });
    if (view_ == View::Bank || view_ == View::Dca) {
        add("auxsel.minus", "◀", Kind::Button, { 1010, ny, 22, nh }, [this]() { aux_sel_ = (aux_sel_ + kAux - 1u) % kAux; ++view_epoch_; });
        add("auxsel.plus", "▶", Kind::Button, { 1090, ny, 22, nh }, [this]() { aux_sel_ = (aux_sel_ + 1u) % kAux; ++view_epoch_; });
    }
    if (view_ == View::Dca) {
        DcaParams *d = &e_.dca(dca_sel_);
        add("dca.minus", "−", Kind::Button, { 1122, ny, 26, nh }, [this, d]() { fader_step(d->level_db, false); e_.touch(); });
        add("dca.zero", "0 dB", Kind::Button, { 1150, ny, 42, nh }, [this, d]() { d->level_db = 0.0f; e_.touch(); });
        add("dca.plus", "+", Kind::Button, { 1194, ny, 26, nh }, [this, d]() { fader_step(d->level_db, true); e_.touch(); });
        add("dca.mute", "MUTE", Kind::Toggle, { 1222, ny, 50, nh }, [this, d]() { d->mute = !d->mute.load(); e_.touch(); }, [d]() { return d->mute.load(); });
    }

    /* ================= main area ================= */
    const float mx0 = 12, mw = w_ - 252 - mx0;
    if (view_ == View::Overview) {
        const float cw = mw / 32.0f, chh = (h_ - 36 - kStripTop) / 8.0f;
        for (uint32_t t = 0; t < kMaxTracks; ++t) {
            const float x = mx0 + static_cast<float>(t % 32u) * cw, y = kStripTop + static_cast<float>(t / 32u) * chh;
            add("ov." + std::to_string(t), std::to_string(t + 1u), Kind::Toggle, { x, y, cw - 2, chh - 2 }, [this, t]() {
                sel_ = t;
                bank_ = t / kBankSize;
                ++view_epoch_;
            }, [this, t]() { return sel_ == t; });
        }
    } else if (view_ == View::Bank || view_ == View::Dca) {
        const float sw = mw / static_cast<float>(kBankSize);
        const std::vector<uint32_t> vis = visible_tracks();
        for (size_t k = 0; k < vis.size(); ++k) build_strip(vis[k], mx0 + static_cast<float>(k) * sw, sw - 3);
    } else {
        const std::vector<uint32_t> buses = view_buses();
        const float sw = mw / static_cast<float>(std::max<size_t>(buses.size(), 8u));
        for (size_t k = 0; k < buses.size(); ++k) build_bus_strip(buses[k], mx0 + static_cast<float>(k) * sw, sw - 6);
    }

    /* ================= side panel: master, selected channel, black box ================= */
    float y = 150;
    add("master.down", "−", Kind::Button, { px, y, 50, 22 }, [this]() { bump(e_.master_db, -1.0f, -60.0f, 12.0f); e_.touch(); });
    add("master.zero", "0 dB", Kind::Button, { px + 54, y, 54, 22 }, [this]() { e_.master_db = 0.0f; e_.touch(); });
    add("master.up", "+", Kind::Button, { px + 112, y, 50, 22 }, [this]() { bump(e_.master_db, 1.0f, -60.0f, 12.0f); e_.touch(); });
    add("master.mute", "MUTE", Kind::Toggle, { px + 166, y, 54, 22 }, [this]() { e_.master_mute = !e_.master_mute.load(); e_.touch(); },
        [this]() { return e_.master_mute.load(); });
    y = 230;
    struct Tog { const char *id; const char *label; std::atomic<bool> dsp::StripParams::*field; };
    static const Tog togs[] = { { "phase", "Ø", &dsp::StripParams::phase }, { "gate", "GATE", &dsp::StripParams::gate_on }, { "eq", "EQ", &dsp::StripParams::eq_on },
                                { "comp", "COMP", &dsp::StripParams::comp_on }, { "lim", "LIM", &dsp::StripParams::lim_on } };
    for (int i = 0; i < 5; ++i) {
        const Tog *pt = &togs[i];
        add(std::string("dsp.") + pt->id, pt->label, Kind::Toggle, { px + i * 44.f, y, 42, 22 }, [this, pt]() {
            std::atomic<bool> &a = e_.track(sel_).p.*(pt->field);
            a.store(!a.load());
            e_.touch();
        }, [this, pt]() { return (e_.track(sel_).p.*(pt->field)).load(); });
    }
    y = 256;
    struct Row { const char *id; std::atomic<float> dsp::StripParams::*field; float step, lo, hi; };
    static const Row rows[] = {
        { "trim", &dsp::StripParams::trim_db, 1.0f, -24.0f, 24.0f },
        { "gatethr", &dsp::StripParams::gate_thresh_db, 2.0f, -90.0f, 0.0f },
        { "eqlow", &dsp::StripParams::eq_low_db, 1.0f, -15.0f, 15.0f },
        { "eqmid", &dsp::StripParams::eq_mid_db, 1.0f, -15.0f, 15.0f },
        { "eqfreq", &dsp::StripParams::eq_mid_hz, 0.0f, 100.0f, 10000.0f },
        { "eqhigh", &dsp::StripParams::eq_high_db, 1.0f, -15.0f, 15.0f },
        { "compthr", &dsp::StripParams::comp_thresh_db, 2.0f, -60.0f, 0.0f },
        { "compratio", &dsp::StripParams::comp_ratio, 1.0f, 1.0f, 20.0f },
        { "compmk", &dsp::StripParams::comp_makeup_db, 1.0f, 0.0f, 24.0f },
        { "limceil", &dsp::StripParams::lim_ceiling_db, 0.5f, -12.0f, 0.0f },
    };
    for (const Row &r : rows) {
        const Row *pr = &r;
        add(std::string("dsp.") + r.id + ".minus", "−", Kind::Button, { px + 130, y, 40, 21 }, [this, pr]() {
            std::atomic<float> &a = e_.track(sel_).p.*(pr->field);
            if (pr->step == 0.0f) a.store(std::max(pr->lo, std::round(a.load() / 1.25f)));
            else bump(a, -pr->step, pr->lo, pr->hi);
            e_.touch();
        });
        add(std::string("dsp.") + r.id + ".plus", "+", Kind::Button, { px + 174, y, 40, 21 }, [this, pr]() {
            std::atomic<float> &a = e_.track(sel_).p.*(pr->field);
            if (pr->step == 0.0f) a.store(std::min(pr->hi, std::round(a.load() * 1.25f)));
            else bump(a, pr->step, pr->lo, pr->hi);
            e_.touch();
        });
        y += 24;
    }
    add("dsp.reset", "RESET STRIP (UNITY)", Kind::Button, { px, y + 2, pw, 22 }, [this]() { e_.track(sel_).p.reset(); e_.update_routing(); e_.touch(); });
    y += 52;
    /* RF64 black box */
    add("rec.poly", "POLY RF64", Kind::Segment, { px, y, 108, 22 }, [this]() { e_.set_rec_format(RecFormat::PolyWav); },
        [this]() { return e_.config().rec_format == RecFormat::PolyWav; });
    add("rec.mono", "MONO / TRACK", Kind::Segment, { px + 112, y, 108, 22 }, [this]() { e_.set_rec_format(RecFormat::MonoPerTrack); },
        [this]() { return e_.config().rec_format == RecFormat::MonoPerTrack; });
    y += 26;
    add("rec.pgm", "+ PGM L/R", Kind::Toggle, { px, y, 108, 22 }, [this]() { const SessionConfig c = e_.config(); e_.set_rec_buses(!c.rec_pgm, c.rec_clean); },
        [this]() { return e_.config().rec_pgm; });
    add("rec.clean", "+ CLEAN L/R", Kind::Toggle, { px + 112, y, 108, 22 }, [this]() { const SessionConfig c = e_.config(); e_.set_rec_buses(c.rec_pgm, !c.rec_clean); },
        [this]() { return e_.config().rec_clean; });
    y += 26;
    add("rec.24", "24-BIT", Kind::Segment, { px, y, 108, 22 }, [this]() { e_.set_rec_bits(24u); }, [this]() { return e_.config().rec_bits == 24u; });
    add("rec.32", "32-BIT", Kind::Segment, { px + 112, y, 108, 22 }, [this]() { e_.set_rec_bits(32u); }, [this]() { return e_.config().rec_bits == 32u; });
    y += 26;
    add("preroll.minus", "−", Kind::Button, { px, y, 40, 22 }, [this]() {
        const double cur = e_.config().preroll_sec;
        double v = 0.0;
        for (double p : kPreroll) if (p < cur) v = p;
        e_.set_preroll_sec(v);
    });
    add("preroll.plus", "+", Kind::Button, { px + 180, y, 40, 22 }, [this]() {
        const double cur = e_.config().preroll_sec;
        double v = 60.0;
        for (int i = static_cast<int>(std::size(kPreroll)) - 1; i >= 0; --i) if (kPreroll[i] > cur) v = kPreroll[i];
        e_.set_preroll_sec(v);
    });
    y += 26;
    add("files.mirror", "MIRROR FOLDER…", Kind::Button, { px, y, 150, 22 }, [this]() {
        const std::string d = pick_folder_ ? pick_folder_("Second drive for the black-box mirror") : std::string();
        if (d.empty()) { say("cancelled"); return; }
        e_.set_mirror_dir(d);
        say("mirror to " + d);
    });
    add("files.mirror.off", "OFF", Kind::Button, { px + 154, y, 66, 22 }, [this]() { e_.set_mirror_dir(std::string()); say("mirror off"); });
}

void DawUi::build_strip(uint32_t t, float x, float cw) {
    const std::string s = std::to_string(t);
    const float h2 = cw / 2 - 1;
    float y = kStripTop;
    Track *pt = &e_.track(t);
    add("sel." + s, std::to_string(t + 1u), Kind::Toggle, { x, y, cw, kRow }, [this, t]() { sel_ = t; ++view_epoch_; }, [this, t]() { return sel_ == t; });
    y += kPitch + 16; /* clip / state line */
    add("in.kind." + s, "IN", Kind::Button, { x, y, cw, kRow }, [this, t]() {
        const ChanRoute r = e_.route(t);
        e_.set_input(t, static_cast<InKind>((r.in_kind + 1u) % 3u), r.in_ch);
    });
    y += kPitch;
    add("in.minus." + s, "−", Kind::Button, { x, y, h2, kRow }, [this, t]() {
        const ChanRoute r = e_.route(t);
        e_.set_input(t, static_cast<InKind>(r.in_kind), static_cast<uint16_t>((r.in_ch + kMaxIo - 1u) % kMaxIo));
    });
    add("in.plus." + s, "+", Kind::Button, { x + h2 + 2, y, h2, kRow }, [this, t]() {
        const ChanRoute r = e_.route(t);
        e_.set_input(t, static_cast<InKind>(r.in_kind), static_cast<uint16_t>((r.in_ch + 1u) % kMaxIo));
    });
    y += kPitch;
    add("out.kind." + s, "OUT", Kind::Button, { x, y, cw, kRow }, [this, t]() {
        Dest d = e_.route(t).direct;
        d.kind = static_cast<uint8_t>((d.kind + 1u) % 3u);
        e_.set_direct(t, d);
    });
    y += kPitch;
    add("out.minus." + s, "−", Kind::Button, { x, y, h2, kRow }, [this, t]() {
        Dest d = e_.route(t).direct;
        d.ch = static_cast<uint16_t>((d.ch + kMaxIo - 1u) % kMaxIo);
        e_.set_direct(t, d);
    });
    add("out.plus." + s, "+", Kind::Button, { x + h2 + 2, y, h2, kRow }, [this, t]() {
        Dest d = e_.route(t).direct;
        d.ch = static_cast<uint16_t>((d.ch + 1u) % kMaxIo);
        e_.set_direct(t, d);
    });
    y += kPitch;
    add("pgm." + s, "PGM", Kind::Toggle, { x, y, cw, kRow }, [this, t]() { e_.set_pgm(t, !e_.route(t).pgm); }, [this, t]() { return plan_.ch[t].pgm; });
    y += kPitch;
    add("clean." + s, "CLEAN", Kind::Toggle, { x, y, cw, kRow }, [this, t]() { e_.set_clean(t, !e_.route(t).clean); }, [this, t]() { return plan_.ch[t].clean; });
    y += kPitch;
    add("stem." + s, "STEM", Kind::Button, { x, y, cw, kRow }, [this, t]() { e_.set_stem(t, static_cast<uint8_t>((e_.route(t).stem + 1u) % (kStems + 1u))); });
    y += kPitch;
    add("dca." + s, "DCA", Kind::Button, { x, y, cw, kRow }, [this, pt]() {
        const uint32_t next = (first_dca(pt->dca.load()) + 1u) % (kDca + 1u);
        pt->dca = static_cast<uint16_t>(next == 0u ? 0u : 1u << (next - 1u));
        e_.touch();
        if (view_ == View::Dca) build(); /* the spill follows the membership */
    });
    y += kPitch;
    add("nm1." + s, "N-1", Kind::Button, { x, y, cw, kRow }, [this, t]() { e_.set_nm1(t, static_cast<uint8_t>((e_.route(t).nm1 + 1u) % (kMixMinus + 1u))); });
    y += kPitch;
    add("aux.on." + s, "A", Kind::Toggle, { x, y, h2, kRow }, [this, t]() {
        const ChanRoute r = e_.route(t);
        e_.set_aux(t, aux_sel_, (r.aux_on >> aux_sel_ & 1u) == 0u, (r.aux_pre >> aux_sel_ & 1u) != 0u);
    }, [this, t]() { return (plan_.ch[t].aux_on >> aux_sel_ & 1u) != 0u; });
    add("aux.pre." + s, "PRE", Kind::Toggle, { x + h2 + 2, y, h2, kRow }, [this, t]() {
        const ChanRoute r = e_.route(t);
        e_.set_aux(t, aux_sel_, (r.aux_on >> aux_sel_ & 1u) != 0u, (r.aux_pre >> aux_sel_ & 1u) == 0u);
    }, [this, t]() { return (plan_.ch[t].aux_pre >> aux_sel_ & 1u) != 0u; });
    y += kPitch;
    add("aux.minus." + s, "−", Kind::Button, { x, y, h2, kRow }, [this, pt]() { fader_step(pt->aux_db[aux_sel_], false); e_.touch(); });
    add("aux.plus." + s, "+", Kind::Button, { x + h2 + 2, y, h2, kRow }, [this, pt]() { fader_step(pt->aux_db[aux_sel_], true); e_.touch(); });
    y += kPitch;
    auto tog = [&](const std::string &id, const std::string &lb, float xx, std::atomic<bool> &a, bool routing) {
        std::atomic<bool> *pa = &a;
        add(id + "." + s, lb, Kind::Toggle, { xx, y, h2, kRow }, [this, pa, routing]() {
            pa->store(!pa->load());
            if (routing) e_.update_routing();
            e_.touch();
        }, [pa]() { return pa->load(); });
    };
    tog("arm", "R", x, pt->arm, false);
    tog("mute", "M", x + h2 + 2, pt->p.mute, true);
    y += kPitch;
    tog("solo", "S", x, pt->p.solo, false);
    add("vsc." + s, "V", Kind::Toggle, { x + h2 + 2, y, h2, kRow }, [this, t]() {
        if (!e_.set_vsc(t, !e_.route(t).vsc)) { say("ON AIR: soundcheck switching is locked"); e_.touch(); }
    }, [this, t]() { return plan_.ch[t].vsc; });
    y += kPitch;
    tog("pfl", "PFL", x, pt->pfl, false);
    tog("afl", "AFL", x + h2 + 2, pt->afl, false);
    y += kPitch;
    add("pan.l." + s, "◀", Kind::Button, { x, y, h2, kRow }, [this, pt]() { bump(pt->p.pan, -0.1f, -1.0f, 1.0f); e_.touch(); });
    add("pan.r." + s, "▶", Kind::Button, { x + h2 + 2, y, h2, kRow }, [this, pt]() { bump(pt->p.pan, 0.1f, -1.0f, 1.0f); e_.touch(); });
    y += kPitch;
    add("fader.zero." + s, "0", Kind::Button, { x, y, cw, kRow }, [this, pt]() { pt->p.fader_db = 0.0f; e_.touch(); });
    const float fb = h_ - 36 - kRow;
    add("fader.down." + s, "−", Kind::Button, { x, fb, h2, kRow }, [this, pt]() { fader_step(pt->p.fader_db, false); e_.touch(); });
    add("fader.up." + s, "+", Kind::Button, { x + h2 + 2, fb, h2, kRow }, [this, pt]() { fader_step(pt->p.fader_db, true); e_.touch(); });
}

void DawUi::build_bus_strip(uint32_t b, float x, float cw) {
    const std::string s = std::to_string(b);
    const float h2 = cw / 2 - 1;
    float y = kStripTop + kPitch;
    BusParams *bp = &e_.bus(b);
    const bool stereo = bus_stereo(b);
    add("bdest.kind." + s, "DEST", Kind::Button, { x, y, cw, kRow }, [this, b]() {
        Dest d = e_.bus_route(b).dest;
        d.kind = static_cast<uint8_t>((d.kind + 1u) % 3u);
        e_.set_bus_dest(b, d);
    });
    y += kPitch;
    const uint32_t span = kMaxIo - (stereo ? 1u : 0u);
    add("bdest.minus." + s, "−", Kind::Button, { x, y, h2, kRow }, [this, b, span]() {
        Dest d = e_.bus_route(b).dest;
        d.ch = static_cast<uint16_t>((d.ch + span - 1u) % span);
        e_.set_bus_dest(b, d);
    });
    add("bdest.plus." + s, "+", Kind::Button, { x + h2 + 2, y, h2, kRow }, [this, b, span]() {
        Dest d = e_.bus_route(b).dest;
        d.ch = static_cast<uint16_t>((d.ch + 1u) % span);
        e_.set_bus_dest(b, d);
    });
    y += kPitch;
    if (b == kBusPgm) {
        add("blevel.minus." + s, "−", Kind::Button, { x, y, h2, kRow }, [this]() { fader_step(e_.master_db, false); e_.touch(); });
        add("blevel.plus." + s, "+", Kind::Button, { x + h2 + 2, y, h2, kRow }, [this]() { fader_step(e_.master_db, true); e_.touch(); });
        y += kPitch;
        add("blevel.zero." + s, "0 dB", Kind::Button, { x, y, cw, kRow }, [this]() { e_.master_db = 0.0f; e_.touch(); });
        y += kPitch;
        add("bmute." + s, "MUTE", Kind::Toggle, { x, y, cw, kRow }, [this]() { e_.master_mute = !e_.master_mute.load(); e_.touch(); }, [this]() { return e_.master_mute.load(); });
    } else {
        add("blevel.minus." + s, "−", Kind::Button, { x, y, h2, kRow }, [this, bp]() { fader_step(bp->level_db, false); e_.touch(); });
        add("blevel.plus." + s, "+", Kind::Button, { x + h2 + 2, y, h2, kRow }, [this, bp]() { fader_step(bp->level_db, true); e_.touch(); });
        y += kPitch;
        add("blevel.zero." + s, "0 dB", Kind::Button, { x, y, cw, kRow }, [this, bp]() { bp->level_db = 0.0f; e_.touch(); });
        y += kPitch;
        add("bmute." + s, "MUTE", Kind::Toggle, { x, y, cw, kRow }, [this, bp]() { bp->mute = !bp->mute.load(); e_.touch(); }, [bp]() { return bp->mute.load(); });
    }
    y += kPitch;
    if (b != kBusCue) {
        add("bpfl." + s, "PFL", Kind::Toggle, { x, y, h2, kRow }, [this, bp]() { bp->pfl = !bp->pfl.load(); e_.touch(); }, [bp]() { return bp->pfl.load(); });
        add("bafl." + s, "AFL", Kind::Toggle, { x + h2 + 2, y, h2, kRow }, [this, bp]() { bp->afl = !bp->afl.load(); e_.touch(); }, [bp]() { return bp->afl.load(); });
        y += kPitch;
    }
    if (b >= kBusStem0 && b < kBusStem0 + kStems) {
        const uint32_t st = b - kBusStem0;
        add("stem.pgm." + std::to_string(st), "→PGM", Kind::Toggle, { x, y, h2, kRow }, [this, b, st]() {
            const BusRoute r = e_.bus_route(b);
            e_.set_stem_assign(st, !r.to_pgm, r.to_clean);
        }, [this, b]() { return plan_.bus[b].to_pgm; });
        add("stem.clean." + std::to_string(st), "→CLN", Kind::Toggle, { x + h2 + 2, y, h2, kRow }, [this, b, st]() {
            const BusRoute r = e_.bus_route(b);
            e_.set_stem_assign(st, r.to_pgm, !r.to_clean);
        }, [this, b]() { return plan_.bus[b].to_clean; });
    }
}

bool DawUi::click(float x, float y) {
    for (auto it = controls_.rbegin(); it != controls_.rend(); ++it) {
        if (it->rect.contains(x, y)) {
            if (it->kind != Kind::Field) focus_.clear();
            const auto act = it->action; /* the action may rebuild controls_ */
            act();
            plan_ = e_.plan_copy();
            return true;
        }
    }
    focus_.clear();
    return false;
}

bool DawUi::press(const std::string &id) {
    for (const auto &c : controls_)
        if (c.id == id) return click(c.rect.x + c.rect.w * 0.5f, c.rect.y + c.rect.h * 0.5f);
    return false;
}

bool DawUi::request_close() {
    if (e_.on_air()) {
        ++close_refusals_;
        say("ON AIR: release ON AIR before closing BroadcastDAW");
        return false;
    }
    return true;
}

void DawUi::key_text(const std::string &s) {
    if (focus_ == "cl.peer") { if (peer_text_.size() < 40u) peer_text_ += s; ++view_epoch_; }
}
void DawUi::key_backspace() {
    if (focus_ == "cl.peer" && !peer_text_.empty()) { peer_text_.pop_back(); ++view_epoch_; }
}
void DawUi::key_enter() { focus_.clear(); ++view_epoch_; }
void DawUi::key_escape() { focus_.clear(); ++view_epoch_; }

std::string DawUi::fingerprint(bool with_epochs) const {
    std::ostringstream o;
    if (with_epochs) o << e_.control_epoch() << '|' << view_epoch_ << '|';
    const SessionConfig ec = e_.config();
    o << studio_opens_ << '|' << e_.node_running() << '|' << ec.rec_dir << '|' << ec.rec_bits << '|' << static_cast<int>(ec.rec_format) << '|' << ec.mirror_dir << '|'
      << ec.preroll_sec << '|' << ec.rec_pgm << ec.rec_clean << '|' << e_.status().position << '|' << static_cast<int>(view_) << '|' << bank_ << '|' << dca_sel_ << '|'
      << sel_ << '|' << aux_sel_ << '|' << focus_ << '|' << node_mode_ << '|' << peer_text_ << '|' << session_.sample_rate << '|' << session_.block << '|'
      << static_cast<int>(session_.clock) << '|' << device_idx_ << '|' << session_.device << '|' << e_.running() << '|' << static_cast<int>(e_.transport()) << '|' << e_.master_db.load()
      << e_.master_mute.load() << '|' << e_.on_air() << '|' << e_.cue_active() << '|' << close_refusals_ << '|' << e_.clip_source() << '|' << e_.last_recording();
    const RoutingPlan p = e_.plan_copy();
    for (uint32_t t = 0; t < kMaxTracks; ++t) {
        const Track &q = e_.track(t);
        const ChanRoute &r = p.ch[t];
        o << '#' << int(r.in_kind) << ',' << r.in_ch << ',' << r.vsc << r.pgm << r.clean << ',' << int(r.stem) << ',' << int(r.nm1) << ',' << int(r.direct.kind) << ','
          << r.direct.ch << ',' << r.aux_on << ',' << r.aux_pre << ',' << q.arm.load() << q.pfl.load() << q.afl.load() << ',' << q.dca.load() << ',' << q.p.mute.load()
          << q.p.solo.load() << q.p.phase.load() << q.p.gate_on.load() << q.p.eq_on.load() << q.p.comp_on.load() << q.p.lim_on.load() << ',' << q.p.fader_db.load()
          << ',' << q.p.pan.load() << ',' << q.p.trim_db.load() << ',' << q.p.gate_thresh_db.load() << ',' << q.p.eq_low_db.load() << ',' << q.p.eq_mid_db.load() << ','
          << q.p.eq_mid_hz.load() << ',' << q.p.eq_high_db.load() << ',' << q.p.comp_thresh_db.load() << ',' << q.p.comp_ratio.load() << ',' << q.p.comp_makeup_db.load()
          << ',' << q.p.lim_ceiling_db.load() << ',' << q.has_clip.load();
        for (uint32_t k = 0; k < kAux; ++k) o << ',' << q.aux_db[k].load();
    }
    for (uint32_t b = 0; b < kBusCount; ++b) {
        const BusParams &bp = e_.bus(b);
        o << "@" << int(p.bus[b].dest.kind) << ',' << p.bus[b].dest.ch << ',' << p.bus[b].to_pgm << p.bus[b].to_clean << ',' << bp.level_db.load() << bp.mute.load()
          << bp.pfl.load() << bp.afl.load();
    }
    for (uint32_t d = 0; d < kDca; ++d) o << "%" << e_.dca(d).level_db.load() << e_.dca(d).mute.load();
    return o.str();
}

void DawUi::tick() {
    (void)e_.flush_routing();
    st_ = e_.status();
    plan_ = e_.plan_copy();
    for (uint32_t t = 0; t < kMaxTracks; ++t) {
        const float pk = e_.track(t).meter.take_peak();
        meters_[t] = std::max(pk, meters_[t] * 0.86f); /* ~20 dB/s fall-back at 60 FPS */
    }
    for (uint32_t b = 0; b < kBusCount; ++b) {
        bus_m_[b][0] = std::max(e_.bus(b).ml.take_peak(), bus_m_[b][0] * 0.86f);
        bus_m_[b][1] = std::max(e_.bus(b).mr.take_peak(), bus_m_[b][1] * 0.86f);
    }
    master_m_[0] = std::max(e_.master_l.take_peak(), master_m_[0] * 0.86f);
    master_m_[1] = std::max(e_.master_r.take_peak(), master_m_[1] * 0.86f);
    if (toast_ticks_ > 0 && --toast_ticks_ == 0) toast_.clear();
}

std::string DawUi::pill_text() const {
    const auto &l = st_.link;
    std::string s = link_state_label(l.engine_state);
    if (!st_.cl_open) return "CROSSLINK OFF";
    if (l.engine_state == CL_LINK_OFFLINE) return s + "  ·  slot " + st_.cl_slot;
    const uint64_t xr = st_.cl_rx_underruns + l.underruns;
    s += f1("  ·  Wire %.1f Mbps", l.wire_mbps) + f1("  ·  Fill %.2f ms", l.fill_ms) + f1("  ·  PLL %+.3f ppm", l.pll_ppm);
    s += "  ·  " + std::to_string(xr) + " XRUN";
    if (l.link_gaps != 0u) s += "  ·  gaps " + std::to_string(l.link_gaps);
    return s;
}

/* ------------------------------------------- drawing ------------------------------------------- */

void DawUi::draw_control(Canvas &c, const Control &k) {
    const bool on = k.active && k.active();
    Color bg = kPanel2, fg = kText;
    const std::string &id = k.id;
    if (on) {
        bg = kAccent;
        if (starts(id, "arm.") || id == "transport.record" || id == "onair") bg = kRed;
        else if (starts(id, "mute.") || id == "master.mute" || starts(id, "bmute.") || id == "dca.mute") bg = kAmber;
        else if (starts(id, "solo.") || starts(id, "pfl.") || starts(id, "afl.") || starts(id, "bpfl.") || starts(id, "bafl.") || id == "cue.clear") bg = kYellow;
        else if (starts(id, "vsc.") || id == "vsc.virtual") bg = kViolet;
        else if (id == "transport.play" || id == "engine.power" || id == "cl.node" || starts(id, "pgm.") || starts(id, "stem.pgm.")) bg = kGreen;
        fg = kInk;
    }
    if (k.kind == Kind::Field) {
        c.fill(k.rect, kMeterBg);
        c.stroke(k.rect, focus_ == k.id ? kAccent : kLine);
        const std::string &txt = peer_text_;
        c.text(k.rect, txt.empty() ? k.label : txt + (focus_ == k.id ? "|" : ""), Font::Mono, txt.empty() ? kDim : kText);
        return;
    }
    std::string label = k.label;
    if (starts(id, "in.kind.")) label = in_label(plan_.ch[id_num(id, 8)]);
    else if (starts(id, "out.kind.")) label = dest_label(plan_.ch[id_num(id, 9)].direct);
    else if (starts(id, "stem.") && !starts(id, "stem.pgm.") && !starts(id, "stem.clean.")) {
        const uint8_t st = plan_.ch[id_num(id, 5)].stem;
        label = st == 0u ? std::string("STEM —") : std::string(kStemNames[st - 1u]);
    } else if (starts(id, "dca.") && id != "dca.minus" && id != "dca.plus" && id != "dca.zero" && id != "dca.mute") {
        const uint32_t d = first_dca(e_.track(id_num(id, 4)).dca.load());
        label = d == 0u ? std::string("DCA —") : "DCA " + std::to_string(d);
    } else if (starts(id, "nm1.")) {
        const uint8_t g = plan_.ch[id_num(id, 4)].nm1;
        label = g == 0u ? std::string("N-1 —") : "N-1 " + std::to_string(g);
    } else if (starts(id, "aux.on.")) label = "A" + std::to_string(aux_sel_ + 1u);
    else if (starts(id, "bdest.kind.")) { const uint32_t b = id_num(id, 11); label = dest_label(plan_.bus[b].dest, bus_stereo(b)); }
    else if (id == "device.next") label = session_.device.empty() ? "Device: default" : session_.device;
    else if (id == "onair") label = on ? "ON AIR " + hms(st_.on_air_sec) : "ON AIR";
    else if (id == "cue.clear") label = on ? "PFL/AFL CUE ACTIVE · CLEAR CUE" : "CUE = PGM · CLEAR CUE";
    else if (id == "view.bank") label = "CH " + std::to_string(bank_ * kBankSize + 1u) + "–" + std::to_string(bank_ * kBankSize + kBankSize);
    if (id == "onair" && on) {
        /* the ON AIR lamp: solid red, white text */
        c.fill(k.rect, kRed);
        c.stroke(k.rect, kText, 2.0f);
        c.text(k.rect, label, Font::Bold, kText, Align::Center);
        return;
    }
    c.fill(k.rect, bg);
    c.stroke(k.rect, kLine);
    c.text(k.rect, label, k.rect.h < 21 ? Font::Small : Font::Normal, fg, Align::Center);
}

void DawUi::draw_hud(Canvas &c) {
    c.fill({ 0, 0, w_, 64 }, e_.on_air() ? Color{ 0.20f, 0.07f, 0.07f, 1.f } : kPanel);
    c.line(0, 64, w_, 64, kLine);
    c.text({ 214, 12, 162, 22 }, tstr(st_.position, st_.sample_rate != 0u ? st_.sample_rate : session_.sample_rate), Font::Big, kText);
    const char *ts = st_.transport == TransportState::Recording ? "RECORDING" : (st_.transport == TransportState::Playing ? "PLAYING" : "STOPPED");
    c.text({ 214, 36, 162, 16 }, std::string(ts) + (st_.running ? "" : " · engine off"), Font::Small, st_.transport == TransportState::Recording ? kRed : kDim);
    c.text({ 742, 12, 48, 40 }, std::to_string(session_.block), Font::Mono, kText, Align::Center);
    /* CrossLink Link Pill (60 Hz) */
    const Rect pill{ 968, 10, w_ - 250 - 968, 44 };
    const Color pc = st_.cl_open ? pill_color(st_.link.engine_state) : kDim;
    c.fill(pill, kMeterBg);
    c.fill({ pill.x, pill.y, 8, pill.h }, pc);
    c.stroke(pill, pc, 1.5f);
    c.text({ pill.x + 14, pill.y + 2, pill.w - 18, 20 }, std::string("CrossLink  ") + link_state_label(st_.cl_open ? st_.link.engine_state : CL_LINK_OFFLINE), Font::Bold, pc);
    std::string sub = pill_text();
    const size_t k = sub.find("  ·  ");
    sub = k == std::string::npos ? std::string("slot ") + st_.cl_slot : sub.substr(k + 5);
    c.text({ pill.x + 14, pill.y + 22, pill.w - 18, 18 }, sub, Font::Mono, kText);
    /* row 2 / navigation labels */
    c.text({ 438, 70, 82, 24 }, "CL IN→CH", Font::Small, kDim, Align::Right);
    c.text({ 694, 70, 76, 24 }, "CH→CL OUT", Font::Small, kDim, Align::Right);
    c.text({ 250, 100, 32, 22 }, "DCA", Font::Small, kDim, Align::Right);
    if (view_ == View::Bank || view_ == View::Dca)
        c.text({ 1034, 100, 54, 22 }, "AUX " + std::to_string(aux_sel_ + 1u), Font::Bold, kText, Align::Center);
    if (view_ == View::Dca)
        c.text({ 1278, 100, 90, 22 }, "DCA " + std::to_string(dca_sel_ + 1u) + " " + db_text(e_.dca(dca_sel_).level_db.load()), Font::Bold, kAccent);
}

void DawUi::draw_overview(Canvas &c) {
    const float mx0 = 12, mw = w_ - 252 - mx0;
    const float cw = mw / 32.0f, chh = (h_ - 36 - kStripTop) / 8.0f;
    for (uint32_t t = 0; t < kMaxTracks; ++t) {
        const float x = mx0 + static_cast<float>(t % 32u) * cw, y = kStripTop + static_cast<float>(t / 32u) * chh;
        const Rect m{ x + cw - 10, y + 16, 6, chh - 22 };
        c.fill(m, kMeterBg);
        const float lv = meter_pos(meters_[t]);
        c.fill({ m.x, m.y + m.h * (1 - lv), m.w, m.h * lv }, meter_color(meters_[t]));
        const ChanRoute &r = plan_.ch[t];
        const Track &q = e_.track(t);
        std::string f;
        if (r.pgm) f += "P";
        if (r.clean) f += "C";
        if (r.stem != 0u) f += "S" + std::to_string(r.stem);
        c.text({ x + 2, y + 18, cw - 14, 12 }, f, Font::Small, kGreen);
        std::string g;
        if (first_dca(q.dca.load()) != 0u) g += "D" + std::to_string(first_dca(q.dca.load()));
        if (r.nm1 != 0u) g += " N" + std::to_string(r.nm1);
        c.text({ x + 2, y + 31, cw - 14, 12 }, g, Font::Small, kAccent);
        std::string h;
        if (q.arm.load()) h += "R";
        if (r.vsc) h += "V";
        if (q.p.mute.load()) h += "M";
        if (q.pfl.load() || q.afl.load()) h += "Q";
        c.text({ x + 2, y + 44, cw - 14, 12 }, h, Font::Small, kAmber);
    }
}

void DawUi::draw_strips(Canvas &c) {
    const float mx0 = 12, sw = (w_ - 252 - mx0) / static_cast<float>(kBankSize);
    const std::vector<uint32_t> vis = visible_tracks();
    if (vis.empty()) {
        c.text({ mx0, kStripTop + 40, 600, 24 }, view_ == View::Dca ? "DCA " + std::to_string(dca_sel_ + 1u) + ": no member channels (assign with the DCA button of a strip)"
                                                                    : std::string("no channels"), Font::Normal, kDim);
        return;
    }
    for (size_t k = 0; k < vis.size(); ++k) {
        const uint32_t t = vis[k];
        const Track &q = e_.track(t);
        const ChanRoute &r = plan_.ch[t];
        const float x = mx0 + static_cast<float>(k) * sw, cw = sw - 3;
        c.fill({ x - 1, kStripTop - 2, cw + 2, h_ - 36 - kStripTop + 2 }, sel_ == t ? Color{ 0.13f, 0.17f, 0.22f, 1.f } : kPanel);
        const std::string cn = e_.clip_name(t);
        std::string line = r.vsc ? "VSC" : (q.arm.load() ? "REC" : (cn.empty() ? "" : "clip"));
        c.text({ x, kStripTop + kPitch, cw, 14 }, line, Font::Small, r.vsc ? kViolet : (q.arm.load() ? kRed : kAccent), Align::Center);
        const float my = kStripTop + kPitch + 16 + 17 * kPitch + 4, mh = h_ - 36 - kRow - my - 36;
        const Rect mr{ x + cw * 0.5f - 5, my, 10, mh };
        c.fill(mr, kMeterBg);
        const float lv = meter_pos(meters_[t]);
        c.fill({ mr.x, mr.y + mr.h * (1 - lv), mr.w, mr.h * lv }, meter_color(meters_[t]));
        c.text({ x, my + mh + 1, cw, 16 }, db_text(q.p.fader_db.load()), Font::Mono, kText, Align::Center);
        const float aux = q.aux_db[aux_sel_].load();
        c.text({ x, my + mh + 17, cw, 14 }, "A" + std::to_string(aux_sel_ + 1u) + " " + db_text(aux), Font::Small, kDim, Align::Center);
    }
}

void DawUi::draw_buses(Canvas &c) {
    const std::vector<uint32_t> buses = view_buses();
    const float mx0 = 12, sw = (w_ - 252 - mx0) / static_cast<float>(std::max<size_t>(buses.size(), 8u));
    for (size_t k = 0; k < buses.size(); ++k) {
        const uint32_t b = buses[k];
        const float x = mx0 + static_cast<float>(k) * sw, cw = sw - 6;
        c.fill({ x - 2, kStripTop - 2, cw + 4, h_ - 36 - kStripTop + 2 }, kPanel);
        c.text({ x, kStripTop, cw, kRow }, bus_name(b), Font::Bold, kText, Align::Center);
        const float level = b == kBusPgm ? e_.master_db.load() : e_.bus(b).level_db.load();
        const float my = kStripTop + 9 * kPitch, mh = h_ - 36 - my - 24;
        const int nmeters = bus_stereo(b) ? 2 : 1;
        for (int i = 0; i < nmeters; ++i) {
            const Rect mr{ x + cw * 0.5f - 13 + i * 14.f, my, 12, mh };
            c.fill(mr, kMeterBg);
            const float lv = meter_pos(bus_m_[b][i]);
            c.fill({ mr.x, mr.y + mr.h * (1 - lv), mr.w, mr.h * lv }, meter_color(bus_m_[b][i]));
        }
        c.text({ x, my + mh + 2, cw, 18 }, db_text(level) + " dB", Font::Mono, kText, Align::Center);
    }
}

void DawUi::draw_side(Canvas &c) {
    const float px = w_ - 232, pw = 220;
    c.fill({ px - 6, 100, pw + 12, h_ - 136 }, kPanel);
    c.text({ px, 102, pw, 22 }, "PGM MASTER " + db_text(e_.master_db.load()) + " dB", Font::Bold, kText);
    c.text({ px, 126, pw, 20 }, std::string("Cue: ") + (st_.cue_active ? "PFL / AFL" : "PGM") + (st_.on_air ? "  ·  ON AIR LOCK" : ""), Font::Small,
           st_.cue_active ? kYellow : kDim);
    for (int i = 0; i < 2; ++i) {
        const Rect mr{ px + i * 112.f, 178, 108, 10 };
        c.fill(mr, kMeterBg);
        c.fill({ mr.x, mr.y, mr.w * meter_pos(master_m_[i]), mr.h }, meter_color(master_m_[i]));
    }
    const Track &q = e_.track(sel_);
    const ChanRoute &r = plan_.ch[sel_];
    c.text({ px, 192, pw, 18 }, "CH " + std::to_string(sel_ + 1u) + "  " + in_label(r) + "  " + dest_label(r.direct), Font::Bold, kText);
    const bool unity = q.p.unity() && r.direct.kind != static_cast<uint8_t>(DestKind::None);
    c.text({ px, 210, pw, 18 }, std::string("Unity Direct ") + (unity ? "24-bit" : "off") + f1("  ·  GR %.1f dB", q.gr_db.load()), Font::Small, unity ? kGreen : kDim);
    const float vals[] = { q.p.trim_db.load(), q.p.gate_thresh_db.load(), q.p.eq_low_db.load(), q.p.eq_mid_db.load(), q.p.eq_mid_hz.load(),
                           q.p.eq_high_db.load(), q.p.comp_thresh_db.load(), q.p.comp_ratio.load(), q.p.comp_makeup_db.load(), q.p.lim_ceiling_db.load() };
    const char *names[] = { "Trim dB", "Gate thr dB", "EQ low 100 Hz", "EQ mid dB", "EQ mid Hz", "EQ high 8 kHz", "Comp thr dB", "Comp ratio", "Comp makeup dB", "Limiter ceiling" };
    for (int i = 0; i < 10; ++i) {
        c.text({ px, 256 + i * 24.f, 86, 21 }, names[i], Font::Small, kDim);
        c.text({ px + 84, 256 + i * 24.f, 44, 21 }, f1(i == 4 ? "%.0f" : "%.1f", vals[i]), Font::Mono, kText, Align::Right);
    }
    /* RF64 black box panel */
    const RecorderStatus &rs = st_.rec;
    const float ry = 256 + 10 * 24.f + 30;
    c.text({ px, ry, pw, 18 }, "RF64 BLACK BOX", Font::Bold, rs.active ? kRed : kText);
    const float y5 = ry + 22 + 4 * 26.f;
    c.text({ px + 42, y5 - 26, 136, 22 }, f1("Pre-roll %.0f s", e_.config().preroll_sec), Font::Normal, kText, Align::Center);
    float y = y5 + 4;
    char b[200];
    std::snprintf(b, sizeof(b), "Pre-roll held %.1f / %.1f s", rs.preroll_fill_sec, rs.preroll_sec);
    c.text({ px, y, pw, 16 }, b, Font::Small, kDim);
    y += 16;
    std::snprintf(b, sizeof(b), "%s  %.1f MB/s  %u ch", rs.active ? "REC" : "idle", rs.mb_s, rs.channels);
    c.text({ px, y, pw, 16 }, b, Font::Small, rs.active ? kRed : kDim);
    y += 16;
    std::snprintf(b, sizeof(b), "Primary %s  max block %.1f ms", rs.failed ? "FAILED" : "OK", rs.max_chunk_ms);
    c.text({ px, y, pw, 16 }, b, Font::Small, rs.failed ? kRed : kGreen);
    y += 16;
    if (rs.mirror_on || !e_.config().mirror_dir.empty())
        std::snprintf(b, sizeof(b), "Mirror %s  dropped %llu  max %.1f ms", rs.mirror_on ? (rs.mirror_ok ? "OK" : "DEGRADED") : "armed",
                      static_cast<unsigned long long>(rs.mirror_dropped), rs.mirror_max_chunk_ms);
    else
        std::snprintf(b, sizeof(b), "Mirror off");
    c.text({ px, y, pw, 16 }, b, Font::Small, rs.mirror_on && !rs.mirror_ok ? kAmber : kDim);
    y += 16;
    std::snprintf(b, sizeof(b), "%llu Overruns", static_cast<unsigned long long>(st_.rec_overruns));
    c.text({ px, y, pw, 16 }, b, Font::Bold, st_.rec_overruns == 0u ? kGreen : kRed);
}

void DawUi::draw(Canvas &c) {
    plan_ = e_.plan_copy();
    c.fill({ 0, 0, w_, h_ }, kBg);
    draw_hud(c);
    if (view_ == View::Overview) draw_overview(c);
    else if (view_ == View::Bank || view_ == View::Dca) draw_strips(c);
    else draw_buses(c);
    draw_side(c);
    for (const auto &k : controls_) draw_control(c, k);
    /* status bar */
    c.fill({ 0, h_ - 28, w_, 28 }, kPanel);
    char b[480];
    std::snprintf(b, sizeof(b),
                  "%s  ·  %u Hz / %u  ·  DSP %.0f%%  ·  CPU %.1f%%  ·  RAM %.1f MB  ·  disk xruns %llu  ·  rec overruns %llu  ·  dev xruns %llu  ·  clips %u  ·  armed %u"
                  "  ·  VSC %u  ·  plan swaps %llu",
                  st_.running ? st_.device.c_str() : "engine off", st_.sample_rate, st_.block, st_.dsp_load_pct, st_.cpu_pct, st_.ram_mb,
                  static_cast<unsigned long long>(st_.disk_underruns), static_cast<unsigned long long>(st_.rec_overruns),
                  static_cast<unsigned long long>(st_.device_xruns), st_.clips, st_.armed, st_.vsc_channels, static_cast<unsigned long long>(st_.plan_swaps));
    c.text({ 10, h_ - 28, w_ * 0.64f, 28 }, b, Font::Small, kDim);
    const std::string right = !toast_.empty() ? toast_ : st_.message;
    c.text({ w_ * 0.64f, h_ - 28, w_ * 0.36f - 10, 28 }, right, Font::Small, kAmber, Align::Right);
}

} /* namespace daw::ui */
