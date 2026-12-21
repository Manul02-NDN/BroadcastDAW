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

const char *eq_type_name(dsp::EqBandType t) {
    switch (t) {
    case dsp::EqBandType::Bell:      return "Bell";
    case dsp::EqBandType::LowShelf:  return "LoShelf";
    case dsp::EqBandType::HighShelf: return "HiShelf";
    case dsp::EqBandType::FlatTilt:  return "FlatTilt";
    case dsp::EqBandType::Notch:     return "Notch";
    case dsp::EqBandType::AllPass:   return "AllPass";
    case dsp::EqBandType::LowCut:    return "LowCut";
    case dsp::EqBandType::HighCut:   return "HighCut";
    default:                         return "Bell";
    }
}
const char *eq_slope_name(dsp::EqSlope s) {
    switch (s) {
    case dsp::EqSlope::Db12:        return "12 dB/o";
    case dsp::EqSlope::Db24:        return "24 dB/o";
    case dsp::EqSlope::Db48:        return "48 dB/o";
    case dsp::EqSlope::Brickwall10: return "Brick10";
    default:                        return "24 dB/o";
    }
}
const char *matrix_name(InputMatrix m) {
    switch (m) {
    case InputMatrix::Mono:     return "Mono";
    case InputMatrix::StereoLR: return "Stereo";
    case InputMatrix::MonoSum:  return "M-Sum";
    case InputMatrix::Mid:      return "Mid";
    case InputMatrix::Side:     return "Side";
    default:                    return "Mono";
    }
}
const char *failover_name(FailoverMode m) {
    switch (m) {
    case FailoverMode::Off:     return "Fail:Off";
    case FailoverMode::ManualB: return "Manual B";
    case FailoverMode::Auto:    return "Auto A/B";
    default:                    return "Fail:Off";
    }
}
const char *amx_grp_name(uint8_t g) {
    static const char *const kN[5] = { "AMX —", "AMX A", "AMX B", "AMX C", "AMX D" };
    return g <= 4u ? kN[g] : "AMX —";
}
const char *duck_role_name(uint8_t r) {
    static const char *const kN[3] = { "DUCK —", "KEY", "TARGET" };
    return r <= 2u ? kN[r] : "DUCK —";
}
} /* namespace */

DawUi::DawUi(Engine &e) : e_(e) {
    session_ = e_.config();
    devices_ = io::AudioDevice::list();
    plan_ = e_.plan_copy();
    dsp_clip_ = e_.track(0).p.snapshot();
    /* Enable RTA on channel 1 by default when inspected */
    e_.track(0).p.eq8.rta_on = true;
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
    if (view_ == View::Masters) v = { kBusPgm, kBusClean, kBusCue, kBusFx0, kBusFx0 + 1u, kBusFx0 + 2u, kBusFx0 + 3u };
    return v;
}

uint32_t DawUi::current_glue_bus() const {
    static constexpr uint32_t kGlueBuses[2 + kStems] = {
        kBusPgm, kBusClean,
        kBusStem0 + 0u, kBusStem0 + 1u, kBusStem0 + 2u, kBusStem0 + 3u,
        kBusStem0 + 4u, kBusStem0 + 5u, kBusStem0 + 6u, kBusStem0 + 7u
    };
    return kGlueBuses[dsp_bus_idx_ % (2u + kStems)];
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

    /* ================= navigation row (DCA Spill + DSP Rack + Automix/Duck + Mastering/FX/AV) ================= */
    const float ny = 100, nh = 22;
    add("view.overview", "OVERVIEW 256", Kind::Segment, { 12, ny, 88, nh }, [this]() { set_view(View::Overview); }, [this]() { return view_ == View::Overview; });
    add("bank.prev", "◀", Kind::Button, { 102, ny, 20, nh }, [this]() { set_view(View::Bank, (bank_ + kBanks - 1u) % kBanks); });
    add("view.bank", "CH", Kind::Segment, { 124, ny, 80, nh }, [this]() { set_view(View::Bank, bank_); }, [this]() { return view_ == View::Bank; });
    add("bank.next", "▶", Kind::Button, { 206, ny, 20, nh }, [this]() { set_view(View::Bank, (bank_ + 1u) % kBanks); });
    for (uint32_t d = 0; d < kDca; ++d)
        add("view.dca." + std::to_string(d + 1u), std::to_string(d + 1u), Kind::Segment, { 262 + static_cast<float>(d) * 24.f, ny, 22, nh },
            [this, d]() { set_view(View::Dca, d); },
            [this, d]() { return view_ == View::Dca && dca_sel_ == d; });
    add("view.stems", "STEMS", Kind::Segment, { 650, ny, 48, nh }, [this]() { set_view(View::Stems); }, [this]() { return view_ == View::Stems; });
    add("view.aux", "AUX/IEM", Kind::Segment, { 700, ny, 56, nh }, [this]() { set_view(View::Aux); }, [this]() { return view_ == View::Aux; });
    add("view.mm", "N-1", Kind::Segment, { 758, ny, 34, nh }, [this]() { set_view(View::MixMinus); }, [this]() { return view_ == View::MixMinus; });
    add("view.masters", "MASTERS", Kind::Segment, { 794, ny, 60, nh }, [this]() { set_view(View::Masters); }, [this]() { return view_ == View::Masters; });
    add("view.dsp", "DSP RACK", Kind::Segment, { 856, ny, 66, nh }, [this]() { set_view(View::Dsp); }, [this]() { return view_ == View::Dsp; });
    add("view.automix", "AUTOMIX/DUCK", Kind::Segment, { 924, ny, 88, nh }, [this]() { set_view(View::Automix); }, [this]() { return view_ == View::Automix; });
    add("view.mastering", "MASTER & FX", Kind::Segment, { 1014, ny, 84, nh }, [this]() { set_view(View::Mastering); }, [this]() { return view_ == View::Mastering; });
    if (view_ == View::Bank || view_ == View::Dca) {
        add("auxsel.minus", "◀", Kind::Button, { 1102, ny, 18, nh }, [this]() { aux_sel_ = (aux_sel_ + kAux - 1u) % kAux; ++view_epoch_; });
        add("auxsel.plus", "▶", Kind::Button, { 1168, ny, 18, nh }, [this]() { aux_sel_ = (aux_sel_ + 1u) % kAux; ++view_epoch_; });
    }
    if (view_ == View::Dca) {
        DcaParams *d = &e_.dca(dca_sel_);
        add("dca.minus", "−", Kind::Button, { 1190, ny, 20, nh }, [this, d]() { fader_step(d->level_db, false); e_.touch(); });
        add("dca.zero", "0 dB", Kind::Button, { 1212, ny, 34, nh }, [this, d]() { d->level_db = 0.0f; e_.touch(); });
        add("dca.plus", "+", Kind::Button, { 1248, ny, 20, nh }, [this, d]() { fader_step(d->level_db, true); e_.touch(); });
        add("dca.mute", "MUTE", Kind::Toggle, { 1270, ny, 42, nh }, [this, d]() { d->mute = !d->mute.load(); e_.touch(); }, [d]() { return d->mute.load(); });
    }

    /* ================= main area ================= */
    eq_graph_rect_ = {};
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
    } else if (view_ == View::Dsp) {
        build_dsp_inspector(mx0, mw);
    } else if (view_ == View::Automix) {
        build_automix_matrix(mx0, mw);
    } else if (view_ == View::Mastering) {
        build_mastering_view(mx0, mw);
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
        { "trim", &dsp::StripParams::trim_db, 1.0f, -60.0f, 36.0f },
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

void DawUi::build_dsp_inspector(float mx0, float mw) {
    /* Top header bar: Channel DSP vs Bus Glue, target stepper, Copy/Paste DSP, 6 Factory Presets */
    const float hy = kStripTop + 2.0f, hh = 22.0f;
    add("insp.mode.ch", "CHANNEL DSP", Kind::Segment, { mx0 + 4, hy, 102, hh }, [this]() { dsp_bus_mode_ = false; ++view_epoch_; build(); },
        [this]() { return !dsp_bus_mode_; });
    add("insp.mode.bus", "BUS GLUE", Kind::Segment, { mx0 + 110, hy, 84, hh }, [this]() { dsp_bus_mode_ = true; ++view_epoch_; build(); },
        [this]() { return dsp_bus_mode_; });
    add("insp.prev", "◀", Kind::Button, { mx0 + 200, hy, 26, hh }, [this]() {
        if (dsp_bus_mode_) dsp_bus_idx_ = (dsp_bus_idx_ + (2u + kStems) - 1u) % (2u + kStems);
        else { sel_ = (sel_ + kMaxTracks - 1u) % kMaxTracks; bank_ = sel_ / kBankSize; }
        ++view_epoch_;
        build();
    });
    add("insp.next", "▶", Kind::Button, { mx0 + 344, hy, 26, hh }, [this]() {
        if (dsp_bus_mode_) dsp_bus_idx_ = (dsp_bus_idx_ + 1u) % (2u + kStems);
        else { sel_ = (sel_ + 1u) % kMaxTracks; bank_ = sel_ / kBankSize; }
        ++view_epoch_;
        build();
    });

    auto add_pm = [&](const std::string &base, float x, float y, std::atomic<float> &a, float step, float lo, float hi, bool log_hz = false) {
        std::atomic<float> *pa = &a;
        add(base + ".minus", "−", Kind::Button, { x, y, 24, 20 }, [this, pa, step, lo, hi, log_hz]() {
            if (log_hz) pa->store(std::clamp(std::round(pa->load() / 1.15f * 10.0f) / 10.0f, lo, hi));
            else bump(*pa, -step, lo, hi);
            e_.touch();
        });
        add(base + ".plus", "+", Kind::Button, { x + 26, y, 24, 20 }, [this, pa, step, lo, hi, log_hz]() {
            if (log_hz) pa->store(std::clamp(std::round(pa->load() * 1.15f * 10.0f) / 10.0f, lo, hi));
            else bump(*pa, step, lo, hi);
            e_.touch();
        });
    };

    if (dsp_bus_mode_) {
        /* Stereo Bus Glue Inspector (PGM Master, Clean Feed, Stems 1..8) */
        const uint32_t b = current_glue_bus();
        BusParams *bp = &e_.bus(b);
        dsp::CompParams *cp = &bp->comp;
        const float bx = mx0 + 16, by = hy + 38;
        add("bglue.on", "BUS GLUE ON", Kind::Toggle, { bx, by, 120, 24 }, [this, cp]() { cp->on = !cp->on.load(); e_.touch(); },
            [cp]() { return cp->on.load(); });
        add("bglue.mode", "MODE", Kind::Button, { bx + 128, by, 120, 24 }, [this, cp]() {
            cp->mode = static_cast<uint8_t>((cp->mode.load() + 1u) % 2u);
            e_.touch();
        });
        add("bglue.schpf", "SC HPF", Kind::Button, { bx + 256, by, 110, 24 }, [this, cp]() {
            cp->sc_hpf = static_cast<uint8_t>((cp->sc_hpf.load() + 1u) % 3u);
            e_.touch();
        });
        float ry = by + 38;
        add_pm("bglue.thr",  bx + 150, ry, cp->thresh_db,  1.5f, -60.0f, 0.0f);   ry += 26;
        add_pm("bglue.rat",  bx + 150, ry, cp->ratio,      0.5f, 1.2f, 20.0f);    ry += 26;
        add_pm("bglue.knee", bx + 150, ry, cp->knee_db,    1.0f, 0.0f, 18.0f);    ry += 26;
        add_pm("bglue.att",  bx + 150, ry, cp->attack_ms,  1.0f, 0.5f, 100.0f);   ry += 26;
        add_pm("bglue.rel",  bx + 150, ry, cp->release_ms, 15.0f, 10.0f, 1500.0f);ry += 26;
        add_pm("bglue.mk",   bx + 150, ry, cp->makeup_db,  0.5f, -12.0f, 24.0f);  ry += 26;
        add_pm("bglue.wet",  bx + 150, ry, cp->wet_pct,    5.0f, 0.0f, 100.0f);   ry += 34;

        if (b >= kBusStem0 && b < kBusStem0 + kStems) {
            add("bglue.duck.on", "STEM SMART DUCK TARGET", Kind::Toggle, { bx, ry, 180, 24 }, [this, bp]() {
                bp->duck_on = !bp->duck_on.load();
                e_.touch();
            }, [bp]() { return bp->duck_on.load(); });
            add("bglue.duck.bus", "DUCK BUS", Kind::Button, { bx + 188, ry, 100, 24 }, [this, bp]() {
                bp->duck_bus = static_cast<uint8_t>((bp->duck_bus.load() + 1u) % dsp::kDuckBuses);
                e_.touch();
            });
        }
        return;
    }

    /* Channel DSP Mode: Copy/Paste + 6 Presets on header bar */
    add("insp.copy", "COPY DSP", Kind::Button, { mx0 + 380, hy, 78, hh }, [this]() {
        dsp_clip_ = e_.track(sel_).p.snapshot();
        ++dsp_clip_gen_;
        ++view_epoch_;
        say("copied channel " + std::to_string(sel_ + 1u) + " DSP");
    });
    add("insp.paste", "PASTE DSP", Kind::Button, { mx0 + 462, hy, 82, hh }, [this]() {
        if (!dsp_clip_.valid) dsp_clip_ = e_.track(sel_).p.snapshot();
        e_.track(sel_).p.apply_snapshot(dsp_clip_);
        e_.update_routing();
        e_.touch();
        say("pasted DSP to channel " + std::to_string(sel_ + 1u));
    });
    for (uint32_t pi = 0; pi <= 5u; ++pi) {
        const auto pr = static_cast<dsp::ChannelPreset>(pi);
        add("insp.preset." + std::to_string(pi), dsp::preset_name(pr), Kind::Segment, { mx0 + 554 + pi * 126.f, hy, 122, hh },
            [this, pr]() {
                e_.track(sel_).p.apply_preset(pr);
                e_.update_routing();
                e_.touch();
                say(std::string("preset: ") + dsp::preset_name(pr));
            },
            [this, pi]() { return e_.track(sel_).p.preset_id.load() == pi; });
    }

    Track *pt = &e_.track(sel_);
    dsp::StripParams *sp = &pt->p;
    const float lx = mx0 + 8.0f;
    const float gw = std::min(812.0f, mw * 0.60f);
    eq_graph_rect_ = { lx, hy + 28.0f, gw, 232.0f };

    /* ---- 8-Band ZDF / Dynamic EQ + RTA + Feedback Finder controls below graph ---- */
    float ey = eq_graph_rect_.y + eq_graph_rect_.h + 6.0f;
    add("insp.eq.on", "8-BAND EQ", Kind::Toggle, { lx, ey, 84, 22 }, [this, sp]() { sp->eq_on = !sp->eq_on.load(); e_.touch(); },
        [sp]() { return sp->eq_on.load(); });
    add("insp.eq.phase", "PHASE", Kind::Button, { lx + 88, ey, 94, 22 }, [this, sp]() {
        sp->eq8.phase_mode = static_cast<uint8_t>((sp->eq8.phase_mode.load() + 1u) % 2u);
        e_.touch();
    });
    add("insp.eq.sat", "SAT", Kind::Button, { lx + 186, ey, 86, 22 }, [this, sp]() {
        sp->eq8.saturation = static_cast<uint8_t>((sp->eq8.saturation.load() + 1u) % 3u);
        e_.touch();
    });
    add("insp.eq.rta", "PRE/POST RTA", Kind::Toggle, { lx + 276, ey, 102, 22 }, [this, sp]() {
        sp->eq8.rta_on = !sp->eq8.rta_on.load();
        e_.touch();
    }, [sp]() { return sp->eq8.rta_on.load(); });
    add("insp.eq.autonotch", "AUTO-NOTCH", Kind::Toggle, { lx + 382, ey, 96, 22 }, [this, sp]() {
        sp->eq8.auto_notch = !sp->eq8.auto_notch.load();
        e_.touch();
    }, [sp]() { return sp->eq8.auto_notch.load(); });
    add("insp.eq.killfb", "KILL FEEDBACK", Kind::Button, { lx + 482, ey, 118, 22 }, [this, pt]() {
        const float hz = pt->strip.eq().rta().kill_feedback(pt->p.eq8);
        pt->p.eq_on = true;
        e_.touch();
        say(f1("feedback notch placed at %.1f Hz (Q=18)", hz));
    });
    add("insp.eq.clearfb", "CLR NOTCHES", Kind::Button, { lx + 604, ey, 98, 22 }, [this, sp]() {
        for (auto &fn : sp->eq8.fb_notches) fn.active = false;
        e_.touch();
    });

    ey += 26.0f;
    for (uint32_t b = 0; b < dsp::kEqBands; ++b) {
        add("insp.band." + std::to_string(b), "B" + std::to_string(b + 1u), Kind::Segment, { lx + b * 44.f, ey, 40, 20 },
            [this, b]() { eq_band_ = b; ++view_epoch_; build(); },
            [this, b]() { return eq_band_ == b; });
    }
    dsp::EqBandParams *eb = &sp->eq8.bands[eq_band_ % dsp::kEqBands];
    add("insp.b.on", "ON", Kind::Toggle, { lx + 360, ey, 44, 20 }, [this, eb]() { eb->on = !eb->on.load(); e_.touch(); },
        [eb]() { return eb->on.load(); });
    add("insp.b.type", "TYPE", Kind::Button, { lx + 408, ey, 82, 20 }, [this, eb]() {
        eb->type = static_cast<uint8_t>((eb->type.load() + 1u) % 8u);
        e_.touch();
    });
    add("insp.b.slope", "SLOPE", Kind::Button, { lx + 494, ey, 78, 20 }, [this, eb]() {
        eb->slope = static_cast<uint8_t>((eb->slope.load() + 1u) % 4u);
        e_.touch();
    });
    add("insp.b.dyn", "DYN EQ", Kind::Toggle, { lx + 576, ey, 68, 20 }, [this, eb]() { eb->dyn_on = !eb->dyn_on.load(); e_.touch(); },
        [eb]() { return eb->dyn_on.load(); });
    add("insp.b.dynauto", "AUTO THR", Kind::Toggle, { lx + 648, ey, 76, 20 }, [this, eb]() { eb->dyn_auto = !eb->dyn_auto.load(); e_.touch(); },
        [eb]() { return eb->dyn_auto.load(); });

    ey += 24.0f;
    add_pm("insp.b.freq",   lx + 78,  ey, eb->freq_hz,        0.0f, 20.0f, 20000.0f, true);
    add_pm("insp.b.gain",   lx + 214, ey, eb->gain_db,        1.0f, -30.0f, 30.0f);
    add_pm("insp.b.q",      lx + 344, ey, eb->q,              0.2f, 0.1f, 24.0f);
    add_pm("insp.b.dynrng", lx + 488, ey, eb->dyn_range_db,   1.5f, -30.0f, 30.0f);
    add_pm("insp.b.dynthr", lx + 626, ey, eb->dyn_thresh_db,  2.0f, -60.0f, 0.0f);
    add_pm("insp.b.dynatt", lx + 748, ey, eb->dyn_attack_ms,  2.0f, 1.5f, 50.0f);

    /* ---- Bottom-Left Column 1: Input Stage, Alignment Delay & Hot-Spare A/B ---- */
    float iy = ey + 34.0f;
    const float c1x = lx;
    add_pm("insp.trim", c1x + 114, iy, sp->trim_db, 1.5f, -60.0f, 36.0f);
    add("insp.autogain", "AUTO-GAIN 3s", Kind::Toggle, { c1x + 172, iy, 96, 20 }, [this, sp]() {
        sp->auto_gain_arm = !sp->auto_gain_arm.load();
        e_.touch();
    }, [sp]() { return sp->auto_gain_arm.load(); });
    add("insp.phase", "Ø", Kind::Toggle, { c1x + 272, iy, 34, 20 }, [this, sp]() { sp->phase = !sp->phase.load(); e_.touch(); },
        [sp]() { return sp->phase.load(); });
    iy += 24.0f;
    add("insp.matrix", "MATRIX", Kind::Button, { c1x, iy, 108, 20 }, [this]() {
        const ChanRoute r = e_.route(sel_);
        e_.set_input_matrix(sel_, static_cast<InputMatrix>((r.in_matrix + 1u) % 5u));
    });
    add_pm("insp.delay", c1x + 226, iy, sp->align_delay_ms, 1.0f, 0.0f, 500.0f);
    iy += 24.0f;
    add("insp.bak.kind", "BACKUP IN", Kind::Button, { c1x, iy, 108, 20 }, [this]() {
        const ChanRoute r = e_.route(sel_);
        e_.set_backup_input(sel_, static_cast<InKind>((r.backup_kind + 1u) % 3u), r.backup_ch);
    });
    add("insp.bak.minus", "−", Kind::Button, { c1x + 112, iy, 24, 20 }, [this]() {
        const ChanRoute r = e_.route(sel_);
        e_.set_backup_input(sel_, static_cast<InKind>(r.backup_kind), static_cast<uint16_t>((r.backup_ch + kMaxIo - 1u) % kMaxIo));
    });
    add("insp.bak.plus", "+", Kind::Button, { c1x + 138, iy, 24, 20 }, [this]() {
        const ChanRoute r = e_.route(sel_);
        e_.set_backup_input(sel_, static_cast<InKind>(r.backup_kind), static_cast<uint16_t>((r.backup_ch + 1u) % kMaxIo));
    });
    add("insp.fail.mode", "FAILOVER", Kind::Button, { c1x + 168, iy, 86, 20 }, [this]() {
        const ChanRoute r = e_.route(sel_);
        e_.set_failover_mode(sel_, static_cast<FailoverMode>((r.failover_mode + 1u) % 3u));
    });
    add("insp.fail.reset", "RST", Kind::Button, { c1x + 258, iy, 48, 20 }, [this]() {
        e_.reset_failover(sel_);
        say("failover latch reset to Primary A");
    });

    /* ---- Bottom-Left Column 2: Live Speech Hygiene (De-Hum, Bark Denoiser, De-Bleed Gate, De-Esser) ---- */
    const float c2x = lx + 324.0f;
    float sy = ey + 34.0f;
    add("insp.dehum.on", "DE-HUM", Kind::Toggle, { c2x, sy, 74, 20 }, [this, sp]() { sp->clean.dehum_on = !sp->clean.dehum_on.load(); e_.touch(); },
        [sp]() { return sp->clean.dehum_on.load(); });
    add("insp.dehum.60", "50/60Hz", Kind::Toggle, { c2x + 78, sy, 64, 20 }, [this, sp]() { sp->clean.dehum_60hz = !sp->clean.dehum_60hz.load(); e_.touch(); },
        [sp]() { return sp->clean.dehum_60hz.load(); });
    add("insp.dehum.harm.minus", "−", Kind::Button, { c2x + 220, sy, 24, 20 }, [this, sp]() {
        const uint32_t h = sp->clean.dehum_harmonics.load();
        sp->clean.dehum_harmonics = std::max(1u, h > 1u ? h - 1u : 1u);
        e_.touch();
    });
    add("insp.dehum.harm.plus", "+", Kind::Button, { c2x + 246, sy, 24, 20 }, [this, sp]() {
        sp->clean.dehum_harmonics = std::min(8u, sp->clean.dehum_harmonics.load() + 1u);
        e_.touch();
    });
    sy += 24.0f;
    add("insp.denoise.on", "DENOISER", Kind::Toggle, { c2x, sy, 82, 20 }, [this, sp]() { sp->clean.denoise_on = !sp->clean.denoise_on.load(); e_.touch(); },
        [sp]() { return sp->clean.denoise_on.load(); });
    add_pm("insp.denoise.db", c2x + 156, sy, sp->clean.denoise_db, 1.5f, 0.0f, 18.0f);
    add("insp.denoise.learn", "LEARN FLOOR", Kind::Button, { c2x + 212, sy, 96, 20 }, [this, sp]() {
        sp->clean.denoise_learn_gen.fetch_add(1u, std::memory_order_relaxed);
        e_.touch();
        say("learning stationary room noise floor");
    });
    sy += 24.0f;
    add("insp.gate.on", "DE-BLEED", Kind::Toggle, { c2x, sy, 82, 20 }, [this, sp]() { sp->gate_on = !sp->gate_on.load(); e_.touch(); },
        [sp]() { return sp->gate_on.load(); });
    add_pm("insp.gate.thr",  c2x + 156, sy, sp->gate_thresh_db,      2.0f, -90.0f, 0.0f);
    add_pm("insp.gate.rng",  c2x + 266, sy, sp->clean.gate_range_db, 3.0f, -80.0f, 0.0f);
    sy += 24.0f;
    add_pm("insp.gate.hold", c2x + 76,  sy, sp->clean.gate_hold_ms,   10.0f, 0.0f, 250.0f);
    add_pm("insp.gate.hpf",  c2x + 204, sy, sp->clean.gate_sc_hpf_hz, 20.0f, 20.0f, 600.0f);
    add_pm("insp.gate.lpf",  c2x + 332, sy, sp->clean.gate_sc_lpf_hz, 500.0f, 1000.0f, 16000.0f);
    sy += 26.0f;
    add("insp.deess.on", "DE-ESSER", Kind::Toggle, { c2x, sy, 82, 20 }, [this, sp]() { sp->clean.deess_on = !sp->clean.deess_on.load(); e_.touch(); },
        [sp]() { return sp->clean.deess_on.load(); });
    add("insp.deess.wb", "WIDE", Kind::Toggle, { c2x + 86, sy, 56, 20 }, [this, sp]() { sp->clean.deess_wideband = !sp->clean.deess_wideband.load(); e_.touch(); },
        [sp]() { return sp->clean.deess_wideband.load(); });
    add("insp.deess.listen", "LISTEN→CUE", Kind::Toggle, { c2x + 146, sy, 92, 20 }, [this, sp]() { sp->clean.deess_listen = !sp->clean.deess_listen.load(); e_.touch(); },
        [sp]() { return sp->clean.deess_listen.load(); });
    sy += 24.0f;
    add_pm("insp.deess.freq", c2x + 76,  sy, sp->clean.deess_freq_hz,   300.0f, 4000.0f, 12000.0f);
    add_pm("insp.deess.thr",  c2x + 204, sy, sp->clean.deess_thresh_db, 2.0f, -50.0f, 0.0f);
    add_pm("insp.deess.amt",  c2x + 332, sy, sp->clean.deess_amount_db, 1.5f, 0.0f, 18.0f);

    /* ---- Right Column: VCA / Opto Compressor + Limiter + Speech Rider / Automix / Smart Ducking ---- */
    const float rx = lx + gw + 18.0f;
    float cy = hy + 36.0f;
    add("insp.comp.on", "COMPRESSOR", Kind::Toggle, { rx, cy, 102, 22 }, [this, sp]() { sp->comp_on = !sp->comp_on.load(); e_.touch(); },
        [sp]() { return sp->comp_on.load(); });
    add("insp.comp.mode", "MODE", Kind::Button, { rx + 106, cy, 104, 22 }, [this, sp]() {
        sp->comp_mode = static_cast<uint8_t>((sp->comp_mode.load() + 1u) % 2u);
        e_.touch();
    });
    add("insp.comp.schpf", "SC HPF", Kind::Button, { rx + 214, cy, 96, 22 }, [this, sp]() {
        sp->comp_sc_hpf = static_cast<uint8_t>((sp->comp_sc_hpf.load() + 1u) % 3u);
        e_.touch();
    });
    cy += 28.0f;
    add_pm("insp.comp.thr",  rx + 146, cy, sp->comp_thresh_db,  1.5f, -60.0f, 0.0f);    cy += 24.0f;
    add_pm("insp.comp.rat",  rx + 146, cy, sp->comp_ratio,      0.5f, 1.2f, 20.0f);     cy += 24.0f;
    add_pm("insp.comp.knee", rx + 146, cy, sp->comp_knee_db,    1.0f, 0.0f, 18.0f);     cy += 24.0f;
    add_pm("insp.comp.att",  rx + 146, cy, sp->comp_attack_ms,  1.0f, 0.5f, 100.0f);    cy += 24.0f;
    add_pm("insp.comp.rel",  rx + 146, cy, sp->comp_release_ms, 15.0f, 10.0f, 1500.0f); cy += 24.0f;
    add_pm("insp.comp.mk",   rx + 146, cy, sp->comp_makeup_db,  0.5f, -12.0f, 24.0f);   cy += 24.0f;
    add_pm("insp.comp.wet",  rx + 146, cy, sp->comp_wet_pct,    5.0f, 0.0f, 100.0f);    cy += 28.0f;

    add("insp.lim.on", "PEAK LIMITER", Kind::Toggle, { rx, cy, 108, 20 }, [this, sp]() { sp->lim_on = !sp->lim_on.load(); e_.touch(); },
        [sp]() { return sp->lim_on.load(); });
    add_pm("insp.lim.ceil", rx + 196, cy, sp->lim_ceiling_db, 0.5f, -12.0f, 0.0f);
    cy += 36.0f;

    /* Speech Target Rider + Automixer Group + Smart Ducking Role */
    add("insp.rider.on", "SPEECH RIDER", Kind::Toggle, { rx, cy, 112, 22 }, [this, sp]() { sp->rider.on = !sp->rider.on.load(); e_.touch(); },
        [sp]() { return sp->rider.on.load(); });
    cy += 26.0f;
    add_pm("insp.rider.tgt", rx + 146, cy, sp->rider.target_db, 1.0f, -24.0f, -14.0f); cy += 24.0f;
    add_pm("insp.rider.rng", rx + 146, cy, sp->rider.range_db,  1.0f, 0.0f, 12.0f);    cy += 24.0f;
    add_pm("insp.rider.frz", rx + 146, cy, sp->rider.freeze_db, 2.0f, -65.0f, -30.0f); cy += 30.0f;

    add("insp.amx.grp", "AUTOMIX GRP", Kind::Button, { rx, cy, 112, 22 }, [this, sp]() {
        sp->amx_group = static_cast<uint8_t>((sp->amx_group.load() + 1u) % (dsp::kAutomixGroups + 1u));
        e_.touch();
    });
    add_pm("insp.amx.w", rx + 214, cy, sp->amx_weight_db, 1.0f, -12.0f, 12.0f);
    cy += 28.0f;
    add("insp.duck.role", "DUCK ROLE", Kind::Button, { rx, cy, 112, 22 }, [this, sp]() {
        sp->duck_role = static_cast<uint8_t>((sp->duck_role.load() + 1u) % 3u);
        e_.touch();
    });
    add("insp.duck.bus", "DUCK BUS", Kind::Button, { rx + 118, cy, 102, 22 }, [this, sp]() {
        sp->duck_bus = static_cast<uint8_t>((sp->duck_bus.load() + 1u) % dsp::kDuckBuses);
        e_.touch();
    });
}

void DawUi::build_automix_matrix(float mx0, float mw) {
    auto add_pm = [&](const std::string &base, float x, float y, std::atomic<float> &a, float step, float lo, float hi) {
        std::atomic<float> *pa = &a;
        add(base + ".minus", "−", Kind::Button, { x, y, 22, 19 }, [this, pa, step, lo, hi]() { bump(*pa, -step, lo, hi); e_.touch(); });
        add(base + ".plus", "+", Kind::Button, { x + 24, y, 22, 19 }, [this, pa, step, lo, hi]() { bump(*pa, step, lo, hi); e_.touch(); });
    };

    /* 4 Gain-Sharing Automixer Group Cards (AMX A..D) */
    const float cw = (mw - 24.0f) / 4.0f;
    const float gy = kStripTop + 4.0f;
    for (uint32_t g = 0; g < dsp::kAutomixGroups; ++g) {
        const float x = mx0 + g * (cw + 8.0f);
        dsp::AutomixGroupParams *gp = &e_.automix_group(g);
        const std::string s = std::to_string(g);
        add("amx.on." + s, std::string("AMX ") + char('A' + g), Kind::Toggle, { x + 6, gy + 4, 78, 22 },
            [this, gp]() { gp->on = !gp->on.load(); e_.touch(); },
            [gp]() { return gp->on.load(); });
        add_pm("amx.floor." + s, x + 168, gy + 5, gp->floor_db, 2.0f, -24.0f, -6.0f);
        add_pm("amx.spd." + s,   x + 168, gy + 28, gp->speed_ms, 5.0f, 5.0f, 200.0f);
    }

    /* 32-Channel Bank Live Gain-Share Bars + Quick Group & Duck Role Assignment */
    const float strip_y = gy + 74.0f;
    const float sw = mw / static_cast<float>(kBankSize);
    for (uint32_t k = 0; k < kBankSize; ++k) {
        const uint32_t t = bank_ * kBankSize + k;
        const float x = mx0 + k * sw;
        dsp::StripParams *sp = &e_.track(t).p;
        add("amx.ch." + std::to_string(t), "G", Kind::Button, { x, strip_y + 164.0f, sw - 2, 19 }, [this, sp]() {
            sp->amx_group = static_cast<uint8_t>((sp->amx_group.load() + 1u) % (dsp::kAutomixGroups + 1u));
            e_.touch();
        });
        add("duck.ch." + std::to_string(t), "D", Kind::Button, { x, strip_y + 185.0f, sw - 2, 19 }, [this, sp]() {
            sp->duck_role = static_cast<uint8_t>((sp->duck_role.load() + 1u) % 3u);
            e_.touch();
        });
    }

    /* 4 Smart Ducking Trigger Buses (DUCK 1..4) */
    const float dy = strip_y + 222.0f;
    for (uint32_t b = 0; b < dsp::kDuckBuses; ++b) {
        const float x = mx0 + b * (cw + 8.0f);
        dsp::DuckBusParams *dp = &e_.duck_bus(b);
        const std::string s = std::to_string(b);
        add("duck.on." + s, "DUCK " + std::to_string(b + 1u), Kind::Toggle, { x + 6, dy + 4, 82, 22 },
            [this, dp]() { dp->on = !dp->on.load(); e_.touch(); },
            [dp]() { return dp->on.load(); });
        add_pm("duck.thr." + s,  x + 150, dy + 32,  dp->thresh_db,  2.0f, -60.0f, 0.0f);
        add_pm("duck.dep." + s,  x + 150, dy + 54,  dp->depth_db,   2.0f, -30.0f, 0.0f);
        add_pm("duck.att." + s,  x + 150, dy + 76,  dp->attack_ms,  2.0f, 1.0f, 100.0f);
        add_pm("duck.hold." + s, x + 150, dy + 98,  dp->hold_ms,    20.0f, 0.0f, 1000.0f);
        add_pm("duck.rel." + s,  x + 150, dy + 120, dp->release_ms, 50.0f, 50.0f, 3000.0f);
    }

    /* 8 Stereo Stems Smart-Ducking Target Matrix */
    const float sy = dy + 160.0f;
    const float stw = (mw - 28.0f) / static_cast<float>(kStems);
    for (uint32_t s = 0; s < kStems; ++s) {
        const float x = mx0 + s * (stw + 4.0f);
        BusParams *bp = &e_.bus(kBusStem0 + s);
        const std::string id = std::to_string(s);
        add("duck.stem.on." + id, std::string(kStemNames[s]) + " DUCK", Kind::Toggle, { x, sy, stw * 0.64f, 22 },
            [this, bp]() { bp->duck_on = !bp->duck_on.load(); e_.touch(); },
            [bp]() { return bp->duck_on.load(); });
        add("duck.stem.bus." + id, "D1", Kind::Button, { x + stw * 0.64f + 2.0f, sy, stw * 0.36f - 2.0f, 22 },
            [this, bp]() { bp->duck_bus = static_cast<uint8_t>((bp->duck_bus.load() + 1u) % dsp::kDuckBuses); e_.touch(); });
    }
}

void DawUi::build_mastering_view(float mx0, float mw) {
    auto add_pm = [&](const std::string &base, float x, float y, std::atomic<float> &a, float step, float lo, float hi) {
        std::atomic<float> *pa = &a;
        add(base + ".minus", "−", Kind::Button, { x, y, 22, 19 }, [this, pa, step, lo, hi]() { bump(*pa, -step, lo, hi); e_.touch(); });
        add(base + ".plus", "+", Kind::Button, { x + 24, y, 22, 19 }, [this, pa, step, lo, hi]() { bump(*pa, step, lo, hi); e_.touch(); });
    };

    const float top_y = kStripTop + 4.0f;
    /* Top Selector Row: PGM vs Clean Feed + 4 Platform Presets + Reset Integrated + Cue Mono / Cue Dim */
    add("mast.feed.pgm", "PGM MASTER", Kind::Segment, { mx0, top_y, 108, 22 }, [this]() {
        mast_clean_mode_ = false;
        ++view_epoch_;
        build();
    }, [this]() { return !mast_clean_mode_; });
    add("mast.feed.clean", "CLEAN FEED (M&E)", Kind::Segment, { mx0 + 110, top_y, 128, 22 }, [this]() {
        mast_clean_mode_ = true;
        ++view_epoch_;
        build();
    }, [this]() { return mast_clean_mode_; });

    dsp::MasterFinalizerParams *fp = &e_.finalizer_params(mast_clean_mode_);
    static const char *const kPNames[4] = { "Stream -14/-1", "EBU TV -23/-1", "ATSC -24/-2", "Podcast -16/-1" };
    for (uint32_t i = 0; i < 4u; ++i) {
        add("mast.preset." + std::to_string(i), kPNames[i], Kind::Segment,
            { mx0 + 248.0f + static_cast<float>(i) * 116.0f, top_y, 112, 22 },
            [this, fp, i]() {
                fp->apply_preset(static_cast<dsp::LoudnessPreset>(i));
                e_.touch();
            },
            [fp, i]() { return fp->preset.load(std::memory_order_relaxed) == i; });
    }
    add("mast.r128.reset", "RESET INT / TP", Kind::Button, { mx0 + 718.0f, top_y, 112, 22 }, [this]() {
        e_.reset_loudness_integrated(mast_clean_mode_);
        say(mast_clean_mode_ ? "Clean Feed Integrated / LRA / Max TP reset" : "PGM Integrated / LRA / Max TP reset");
    });
    add("mast.cue.mono", "CUE MONO", Kind::Toggle, { mx0 + mw - 210.0f, top_y, 96, 22 }, [this]() {
        e_.cue_mono = !e_.cue_mono.load();
        e_.touch();
    }, [this]() { return e_.cue_mono.load(); });
    add("mast.cue.dim", "CUE DIM -20dB", Kind::Toggle, { mx0 + mw - 110.0f, top_y, 110, 22 }, [this]() {
        e_.cue_dim = !e_.cue_dim.load();
        e_.touch();
    }, [this]() { return e_.cue_dim.load(); });

    /* Right-Top Panel: 4-Band Phase-Coherent LR4 Finalizer + LUFS Assist + 4x True-Peak Brickwall Limiter */
    const float left_w = 510.0f;
    const float fx0 = mx0 + left_w + 10.0f;
    const float fw = mw - left_w - 10.0f;
    const float py = top_y + 30.0f;

    add("mast.mb.on", "4-BAND LR4", Kind::Toggle, { fx0 + 8, py + 6, 98, 22 },
        [this, fp]() { fp->multiband_on = !fp->multiband_on.load(); e_.touch(); },
        [fp]() { return fp->multiband_on.load(); });
    add_pm("mast.xover.0", fx0 + 184, py + 7, fp->xover_hz[0], 10.0f, 35.0f, 600.0f);
    add_pm("mast.xover.1", fx0 + 318, py + 7, fp->xover_hz[1], 100.0f, 300.0f, 4500.0f);
    add_pm("mast.xover.2", fx0 + 456, py + 7, fp->xover_hz[2], 250.0f, 2000.0f, 16000.0f);

    static const char *const kBNames[4] = { "LOW", "LO-MID", "HI-MID", "AIR" };
    const float bw = (fw - 28.0f) / 4.0f;
    const float by0 = py + 34.0f;
    for (uint32_t b = 0; b < dsp::kFinalizerBands; ++b) {
        const float bx = fx0 + 8.0f + static_cast<float>(b) * (bw + 4.0f);
        dsp::FinalizerBandParams *bp = &fp->bands[b];
        const std::string s = std::to_string(b);
        add("mast.band.on." + s, kBNames[b], Kind::Toggle, { bx + 4, by0 + 4, 72, 20 },
            [this, bp]() { bp->comp_on = !bp->comp_on.load(); e_.touch(); },
            [bp]() { return bp->comp_on.load(); });
        add_pm("mast.band.thr." + s, bx + bw - 52.0f, by0 + 30.0f, bp->thresh_db, 1.5f, -48.0f, 0.0f);
        add_pm("mast.band.rat." + s, bx + bw - 52.0f, by0 + 52.0f, bp->ratio,     0.5f, 1.0f, 10.0f);
        add_pm("mast.band.mk." + s,  bx + bw - 52.0f, by0 + 74.0f, bp->makeup_db, 1.0f, -12.0f, 12.0f);
    }

    /* LUFS Target Assist + 4x True-Peak Lookahead Brickwall Limiter row */
    const float ly = by0 + 106.0f;
    add("mast.assist.on", "LUFS ASSIST", Kind::Toggle, { fx0 + 8, ly + 6, 102, 22 },
        [this, fp]() { fp->lufs_assist_on = !fp->lufs_assist_on.load(); e_.touch(); },
        [fp]() { return fp->lufs_assist_on.load(); });
    add_pm("mast.target", fx0 + 210, ly + 7, fp->target_lufs, 1.0f, -36.0f, -6.0f);

    add("mast.lim.on", "4x TP LIMITER", Kind::Toggle, { fx0 + 272, ly + 6, 114, 22 },
        [this, fp]() { fp->limiter_on = !fp->limiter_on.load(); e_.touch(); },
        [fp]() { return fp->limiter_on.load(); });
    add_pm("mast.lim.ceil",  fx0 + 492, ly + 7,  fp->ceiling_dbtp,       0.2f, -6.0f, -0.1f);
    add_pm("mast.lim.drive", fx0 + 210, ly + 32, fp->limiter_drive_db,   1.0f, -12.0f, 18.0f);
    add_pm("mast.lim.rel",   fx0 + 492, ly + 32, fp->limiter_release_ms, 20.0f, 20.0f, 500.0f);

    /* ChronoAnchor A/V Master Lip-Sync & BroadcastDAW_ChronoAV_v1 SHM Panel */
    const float avy = ly + 64.0f;
    add("mast.av.auto", "AUTO LIP-SYNC (SHM)", Kind::Toggle, { fx0 + 8, avy + 6, 152, 22 }, [this]() {
        e_.av_auto_sync = !e_.av_auto_sync.load();
        e_.touch();
    }, [this]() { return e_.av_auto_sync.load(); });
    add_pm("mast.av.dly", fx0 + 296, avy + 7, e_.av_delay_ms, 5.0f, 0.0f, 1000.0f);
    add("mast.av.zero", "0 ms", Kind::Button, { fx0 + 346, avy + 6, 48, 21 }, [this]() {
        e_.av_delay_ms = 0.0f;
        e_.touch();
    });

    /* Bottom Full-Width Rack: 4 x Stereo Spatial FX Buses (Plate / Hall / Room / Tap-Tempo Delay + Tail Ducking) */
    const float fxy = py + 296.0f;
    const float fxcw = (mw - 24.0f) / static_cast<float>(kFx);
    for (uint32_t i = 0; i < kFx; ++i) {
        const float x = mx0 + static_cast<float>(i) * (fxcw + 8.0f);
        dsp::SpatialFxParams *fxp = &e_.fx_params(i);
        BusParams *fbp = &e_.bus(kBusFx0 + i);
        const std::string s = std::to_string(i);

        add("fx.on." + s, "FX " + std::to_string(i + 1u), Kind::Toggle, { x + 6, fxy + 6, 56, 22 },
            [this, fxp]() { fxp->on = !fxp->on.load(); e_.touch(); },
            [fxp]() { return fxp->on.load(); });
        add("fx.type." + s, "TYPE", Kind::Button, { x + 66, fxy + 6, 134, 22 }, [this, fxp]() {
            fxp->type = static_cast<uint8_t>((fxp->type.load() + 1u) % 4u);
            e_.touch();
        });
        add("fx.src." + s, "AUX", Kind::Button, { x + 204, fxy + 6, fxcw - 210.0f, 22 }, [this, fxp]() {
            fxp->src_aux = static_cast<uint8_t>((fxp->src_aux.load() + 1u) % kAux);
            e_.touch();
        });

        /* Routing switches: -> PGM, -> CLEAN, -> STEM, -> IEM 1 */
        add("fx.pgm." + s, "→PGM", Kind::Toggle, { x + 6, fxy + 32, 58, 20 }, [this, i]() {
            const BusRoute br = e_.bus_route(kBusFx0 + i);
            e_.set_fx_assign(i, !br.to_pgm, br.to_clean);
        }, [this, i]() { return plan_.bus[kBusFx0 + i].to_pgm; });
        add("fx.clean." + s, "→CLN", Kind::Toggle, { x + 66, fxy + 32, 58, 20 }, [this, i]() {
            const BusRoute br = e_.bus_route(kBusFx0 + i);
            e_.set_fx_assign(i, br.to_pgm, !br.to_clean);
        }, [this, i]() { return plan_.bus[kBusFx0 + i].to_clean; });
        add("fx.stem." + s, "STEM —", Kind::Button, { x + 126, fxy + 32, 92, 20 }, [this, fxp]() {
            fxp->to_stem = static_cast<uint8_t>((fxp->to_stem.load() + 1u) % (kStems + 1u));
            e_.touch();
        });
        add("fx.iem." + s, "→IEM1", Kind::Toggle, { x + 220, fxy + 32, fxcw - 226.0f, 20 }, [this, fxp]() {
            fxp->to_aux_mask = static_cast<uint16_t>(fxp->to_aux_mask.load() ^ 1u);
            e_.touch();
        }, [fxp]() { return (fxp->to_aux_mask.load() & 1u) != 0u; });

        const float rx = x + fxcw - 54.0f;
        add_pm("fx.lvl." + s, rx, fxy + 58,  fbp->level_db,     1.5f, -60.0f, 12.0f);
        add_pm("fx.pre." + s, rx, fxy + 80,  fxp->predelay_ms,  4.0f, 0.0f, 120.0f);
        add_pm("fx.dec." + s, rx, fxy + 102, fxp->decay_rt60_s, 0.2f, 0.3f, 6.0f);
        add_pm("fx.dmp." + s, rx, fxy + 124, fxp->hf_damp,      0.08f, 0.05f, 0.92f);
        add_pm("fx.bpm." + s, rx, fxy + 146, fxp->bpm,          5.0f, 40.0f, 240.0f);
        add("fx.sub." + s, "1/8D", Kind::Button, { x + 6, fxy + 168, 62, 20 }, [this, fxp]() {
            fxp->subdiv = static_cast<uint8_t>((fxp->subdiv.load() + 1u) % 4u);
            e_.touch();
        });
        add("fx.pp." + s, "PING-PONG", Kind::Toggle, { x + 72, fxy + 168, 92, 20 }, [this, fxp]() {
            fxp->ping_pong = !fxp->ping_pong.load();
            e_.touch();
        }, [fxp]() { return fxp->ping_pong.load(); });
        add_pm("fx.fb." + s, rx, fxy + 168, fxp->feedback, 0.06f, 0.0f, 0.88f);

        /* Built-in FX Tail Auto-Ducking controls */
        add("fx.duck.on." + s, "TAIL DUCK", Kind::Toggle, { x + 6, fxy + 194, 86, 20 },
            [this, fxp]() { fxp->duck_on = !fxp->duck_on.load(); e_.touch(); },
            [fxp]() { return fxp->duck_on.load(); });
        add("fx.duck.src." + s, "Key:Dry", Kind::Button, { x + 96, fxy + 194, 82, 20 }, [this, fxp]() {
            fxp->duck_src = static_cast<uint8_t>((fxp->duck_src.load() + 1u) % (dsp::kDuckBuses + 1u));
            e_.touch();
        });
        add_pm("fx.duck.dep." + s, rx, fxy + 194, fxp->duck_depth_db, 2.0f, -18.0f, 0.0f);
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
    /* Interactive 8-Band EQ graph click: drag/place selected band's (freq_hz, gain_db) */
    if (view_ == View::Dsp && !dsp_bus_mode_ && eq_graph_rect_.w > 0.0f && eq_graph_rect_.contains(x, y)) {
        const float nx = std::clamp((x - eq_graph_rect_.x) / eq_graph_rect_.w, 0.0f, 1.0f);
        const float ny = std::clamp((y - eq_graph_rect_.y) / eq_graph_rect_.h, 0.0f, 1.0f);
        const float hz = static_cast<float>(20.0 * std::pow(1000.0, static_cast<double>(nx)));
        const float db = std::clamp((0.5f - ny) * 48.0f, -24.0f, 24.0f);
        auto &b = e_.track(sel_).p.eq8.bands[eq_band_ % dsp::kEqBands];
        b.freq_hz = std::round(hz * 10.0f) * 0.1f;
        b.gain_db = std::round(db * 10.0f) * 0.1f;
        e_.track(sel_).p.eq_on = true;
        e_.touch();
        return true;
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
    std::string out;
    out.reserve(98304u);
    auto put = [&](const auto &v) {
        using T = std::decay_t<decltype(v)>;
        static_assert(std::is_trivially_copyable_v<T>);
        out.append(reinterpret_cast<const char *>(&v), sizeof(T));
    };
    auto putf = [&](float v) {
        if (v == 0.0f) v = 0.0f;
        put(v);
    };
    auto putd = [&](double v) {
        if (v == 0.0) v = 0.0;
        put(v);
    };
    auto putb = [&](bool v) {
        const uint8_t b = v ? 1u : 0u;
        put(b);
    };
    auto put_str = [&](const std::string &s) {
        const uint32_t len = static_cast<uint32_t>(s.size());
        put(len);
        if (len > 0u) out.append(s.data(), s.size());
    };

    if (with_epochs) {
        put(e_.control_epoch());
        put(view_epoch_);
    }
    const SessionConfig ec = e_.config();
    put(studio_opens_);
    putb(e_.node_running());
    put_str(ec.rec_dir);
    put(ec.rec_bits);
    put(static_cast<int>(ec.rec_format));
    put_str(ec.mirror_dir);
    putd(ec.preroll_sec);
    putb(ec.rec_pgm);
    putb(ec.rec_clean);
    put(e_.status().position);
    put(static_cast<int>(view_));
    put(bank_);
    put(dca_sel_);
    put(sel_);
    put(aux_sel_);
    put(eq_band_);
    putb(dsp_bus_mode_);
    put(dsp_bus_idx_);
    putb(mast_clean_mode_);
    put(dsp_clip_gen_);
    put_str(focus_);
    put(node_mode_);
    put_str(peer_text_);
    put(session_.sample_rate);
    put(session_.block);
    put(static_cast<int>(session_.clock));
    put(device_idx_);
    put_str(session_.device);
    putb(e_.running());
    put(static_cast<int>(e_.transport()));
    putf(e_.master_db.load(std::memory_order_relaxed));
    putb(e_.master_mute.load(std::memory_order_relaxed));
    putb(e_.on_air());
    putb(e_.cue_active());
    put(close_refusals_);
    put_str(e_.clip_source());
    put_str(e_.last_recording());

    const RoutingPlan p = e_.plan_copy();
    for (uint32_t t = 0; t < kMaxTracks; ++t) {
        const Track &q = e_.track(t);
        const ChanRoute &r = p.ch[t];
        put(r.in_kind); put(r.in_ch); put(r.in_matrix);
        put(r.backup_kind); put(r.backup_ch); put(r.failover_mode);
        putb(r.vsc); putb(r.pgm); putb(r.clean);
        put(r.stem); put(r.nm1); put(r.direct.kind); put(r.direct.ch);
        put(r.aux_on); put(r.aux_pre);
        putb(q.arm.load(std::memory_order_relaxed));
        putb(q.pfl.load(std::memory_order_relaxed));
        putb(q.afl.load(std::memory_order_relaxed));
        put(q.dca.load(std::memory_order_relaxed));
        putb(q.p.mute.load(std::memory_order_relaxed));
        putb(q.p.solo.load(std::memory_order_relaxed));
        putb(q.p.phase.load(std::memory_order_relaxed));
        putb(q.p.gate_on.load(std::memory_order_relaxed));
        putb(q.p.eq_on.load(std::memory_order_relaxed));
        putb(q.p.comp_on.load(std::memory_order_relaxed));
        putb(q.p.lim_on.load(std::memory_order_relaxed));
        putb(q.p.auto_gain_arm.load(std::memory_order_relaxed));
        putf(q.p.align_delay_ms.load(std::memory_order_relaxed));
        put(q.failover_reset_gen.load(std::memory_order_relaxed));
        putf(q.p.fader_db.load(std::memory_order_relaxed));
        putf(q.p.pan.load(std::memory_order_relaxed));
        putf(q.p.trim_db.load(std::memory_order_relaxed));
        putf(q.p.gate_thresh_db.load(std::memory_order_relaxed));
        putf(q.p.clean.gate_range_db.load(std::memory_order_relaxed));
        putf(q.p.clean.gate_hold_ms.load(std::memory_order_relaxed));
        putf(q.p.clean.gate_sc_hpf_hz.load(std::memory_order_relaxed));
        putf(q.p.clean.gate_sc_lpf_hz.load(std::memory_order_relaxed));
        putb(q.p.clean.dehum_on.load(std::memory_order_relaxed));
        putb(q.p.clean.dehum_60hz.load(std::memory_order_relaxed));
        put(q.p.clean.dehum_harmonics.load(std::memory_order_relaxed));
        putb(q.p.clean.denoise_on.load(std::memory_order_relaxed));
        putf(q.p.clean.denoise_db.load(std::memory_order_relaxed));
        put(q.p.clean.denoise_learn_gen.load(std::memory_order_relaxed));
        putb(q.p.clean.deess_on.load(std::memory_order_relaxed));
        putb(q.p.clean.deess_wideband.load(std::memory_order_relaxed));
        putb(q.p.clean.deess_listen.load(std::memory_order_relaxed));
        putf(q.p.clean.deess_freq_hz.load(std::memory_order_relaxed));
        putf(q.p.clean.deess_thresh_db.load(std::memory_order_relaxed));
        putf(q.p.clean.deess_amount_db.load(std::memory_order_relaxed));
        putf(q.p.eq_low_db.load(std::memory_order_relaxed));
        putf(q.p.eq_mid_db.load(std::memory_order_relaxed));
        putf(q.p.eq_mid_hz.load(std::memory_order_relaxed));
        putf(q.p.eq_high_db.load(std::memory_order_relaxed));
        put(q.p.eq8.phase_mode.load(std::memory_order_relaxed));
        put(q.p.eq8.saturation.load(std::memory_order_relaxed));
        putb(q.p.eq8.rta_on.load(std::memory_order_relaxed));
        putb(q.p.eq8.auto_notch.load(std::memory_order_relaxed));
        put(q.p.comp_mode.load(std::memory_order_relaxed));
        put(q.p.comp_sc_hpf.load(std::memory_order_relaxed));
        putf(q.p.comp_thresh_db.load(std::memory_order_relaxed));
        putf(q.p.comp_ratio.load(std::memory_order_relaxed));
        putf(q.p.comp_knee_db.load(std::memory_order_relaxed));
        putf(q.p.comp_attack_ms.load(std::memory_order_relaxed));
        putf(q.p.comp_release_ms.load(std::memory_order_relaxed));
        putf(q.p.comp_makeup_db.load(std::memory_order_relaxed));
        putf(q.p.comp_wet_pct.load(std::memory_order_relaxed));
        putf(q.p.lim_ceiling_db.load(std::memory_order_relaxed));
        putb(q.p.rider.on.load(std::memory_order_relaxed));
        putf(q.p.rider.target_db.load(std::memory_order_relaxed));
        putf(q.p.rider.range_db.load(std::memory_order_relaxed));
        putf(q.p.rider.freeze_db.load(std::memory_order_relaxed));
        put(q.p.amx_group.load(std::memory_order_relaxed));
        putf(q.p.amx_weight_db.load(std::memory_order_relaxed));
        put(q.p.duck_role.load(std::memory_order_relaxed));
        put(q.p.duck_bus.load(std::memory_order_relaxed));
        put(q.p.preset_id.load(std::memory_order_relaxed));
        putb(q.has_clip.load(std::memory_order_relaxed));
        for (uint32_t eb = 0; eb < dsp::kEqBands; ++eb) {
            const auto &bd = q.p.eq8.bands[eb];
            putb(bd.on.load(std::memory_order_relaxed));
            put(bd.type.load(std::memory_order_relaxed));
            put(bd.slope.load(std::memory_order_relaxed));
            putf(bd.freq_hz.load(std::memory_order_relaxed));
            putf(bd.gain_db.load(std::memory_order_relaxed));
            putf(bd.q.load(std::memory_order_relaxed));
            putb(bd.dyn_on.load(std::memory_order_relaxed));
            putb(bd.dyn_auto.load(std::memory_order_relaxed));
            putf(bd.dyn_range_db.load(std::memory_order_relaxed));
            putf(bd.dyn_thresh_db.load(std::memory_order_relaxed));
            putf(bd.dyn_attack_ms.load(std::memory_order_relaxed));
        }
        for (uint32_t fn = 0; fn < dsp::kFbNotches; ++fn) {
            const auto &ns = q.p.eq8.fb_notches[fn];
            putb(ns.active.load(std::memory_order_relaxed));
            putf(ns.freq_hz.load(std::memory_order_relaxed));
        }
        for (uint32_t k = 0; k < kAux; ++k) putf(q.aux_db[k].load(std::memory_order_relaxed));
    }
    for (uint32_t b = 0; b < kBusCount; ++b) {
        const BusParams &bp = e_.bus(b);
        put(p.bus[b].dest.kind); put(p.bus[b].dest.ch);
        putb(p.bus[b].to_pgm); putb(p.bus[b].to_clean);
        putf(bp.level_db.load(std::memory_order_relaxed));
        putb(bp.mute.load(std::memory_order_relaxed));
        putb(bp.pfl.load(std::memory_order_relaxed));
        putb(bp.afl.load(std::memory_order_relaxed));
        putb(bp.comp.on.load(std::memory_order_relaxed));
        put(bp.comp.mode.load(std::memory_order_relaxed));
        put(bp.comp.sc_hpf.load(std::memory_order_relaxed));
        putf(bp.comp.thresh_db.load(std::memory_order_relaxed));
        putf(bp.comp.ratio.load(std::memory_order_relaxed));
        putf(bp.comp.knee_db.load(std::memory_order_relaxed));
        putf(bp.comp.attack_ms.load(std::memory_order_relaxed));
        putf(bp.comp.release_ms.load(std::memory_order_relaxed));
        putf(bp.comp.makeup_db.load(std::memory_order_relaxed));
        putf(bp.comp.wet_pct.load(std::memory_order_relaxed));
        putb(bp.duck_on.load(std::memory_order_relaxed));
        put(bp.duck_bus.load(std::memory_order_relaxed));
    }
    for (uint32_t d = 0; d < kDca; ++d) {
        putf(e_.dca(d).level_db.load(std::memory_order_relaxed));
        putb(e_.dca(d).mute.load(std::memory_order_relaxed));
    }
    for (uint32_t g = 0; g < dsp::kAutomixGroups; ++g) {
        const auto &gp = e_.automix_group(g);
        putb(gp.on.load(std::memory_order_relaxed));
        putf(gp.floor_db.load(std::memory_order_relaxed));
        putf(gp.speed_ms.load(std::memory_order_relaxed));
    }
    for (uint32_t b = 0; b < dsp::kDuckBuses; ++b) {
        const auto &dp = e_.duck_bus(b);
        putb(dp.on.load(std::memory_order_relaxed));
        putf(dp.thresh_db.load(std::memory_order_relaxed));
        putf(dp.depth_db.load(std::memory_order_relaxed));
        putf(dp.attack_ms.load(std::memory_order_relaxed));
        putf(dp.hold_ms.load(std::memory_order_relaxed));
        putf(dp.release_ms.load(std::memory_order_relaxed));
    }
    /* v4.3 Mastering, R128, Cue Monitor, 4x Spatial FX & ChronoAnchor A/V Sync */
    putb(e_.cue_mono.load(std::memory_order_relaxed));
    putb(e_.cue_dim.load(std::memory_order_relaxed));
    putf(e_.av_delay_ms.load(std::memory_order_relaxed));
    putb(e_.av_auto_sync.load(std::memory_order_relaxed));
    put(e_.loudness_reset_gen(false));
    put(e_.loudness_reset_gen(true));
    for (int cf = 0; cf < 2; ++cf) {
        const auto &fp = e_.finalizer_params(cf != 0);
        putb(fp.multiband_on.load(std::memory_order_relaxed));
        for (int xk = 0; xk < 3; ++xk) putf(fp.xover_hz[xk].load(std::memory_order_relaxed));
        for (uint32_t fb = 0; fb < dsp::kFinalizerBands; ++fb) {
            const auto &bd = fp.bands[fb];
            putb(bd.comp_on.load(std::memory_order_relaxed));
            putf(bd.thresh_db.load(std::memory_order_relaxed));
            putf(bd.ratio.load(std::memory_order_relaxed));
            putf(bd.attack_ms.load(std::memory_order_relaxed));
            putf(bd.release_ms.load(std::memory_order_relaxed));
            putf(bd.makeup_db.load(std::memory_order_relaxed));
        }
        putb(fp.lufs_assist_on.load(std::memory_order_relaxed));
        putf(fp.target_lufs.load(std::memory_order_relaxed));
        putb(fp.limiter_on.load(std::memory_order_relaxed));
        putf(fp.ceiling_dbtp.load(std::memory_order_relaxed));
        putf(fp.limiter_drive_db.load(std::memory_order_relaxed));
        putf(fp.limiter_release_ms.load(std::memory_order_relaxed));
        put(fp.preset.load(std::memory_order_relaxed));
    }
    for (uint32_t fx = 0; fx < kFx; ++fx) {
        const auto &fxp = e_.fx_params(fx);
        putb(fxp.on.load(std::memory_order_relaxed));
        put(fxp.type.load(std::memory_order_relaxed));
        put(fxp.src_aux.load(std::memory_order_relaxed));
        putf(fxp.predelay_ms.load(std::memory_order_relaxed));
        putf(fxp.decay_rt60_s.load(std::memory_order_relaxed));
        putf(fxp.size.load(std::memory_order_relaxed));
        putf(fxp.diffusion.load(std::memory_order_relaxed));
        putf(fxp.hf_damp.load(std::memory_order_relaxed));
        putf(fxp.lf_damp.load(std::memory_order_relaxed));
        putf(fxp.low_cut_hz.load(std::memory_order_relaxed));
        putf(fxp.high_cut_hz.load(std::memory_order_relaxed));
        putf(fxp.bpm.load(std::memory_order_relaxed));
        put(fxp.subdiv.load(std::memory_order_relaxed));
        putb(fxp.ping_pong.load(std::memory_order_relaxed));
        putf(fxp.feedback.load(std::memory_order_relaxed));
        putb(fxp.duck_on.load(std::memory_order_relaxed));
        put(fxp.duck_src.load(std::memory_order_relaxed));
        putf(fxp.duck_thresh_db.load(std::memory_order_relaxed));
        putf(fxp.duck_depth_db.load(std::memory_order_relaxed));
        putf(fxp.duck_release_ms.load(std::memory_order_relaxed));
        put(fxp.to_stem.load(std::memory_order_relaxed));
        put(fxp.to_aux_mask.load(std::memory_order_relaxed));
        putf(fxp.to_aux_db.load(std::memory_order_relaxed));
    }
    return out;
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
    else if (id == "insp.eq.phase") label = e_.track(sel_).p.eq8.phase_mode.load() == 0u ? "Zero-Lat ZDF" : "Analog Phase";
    else if (id == "insp.eq.sat") {
        const uint8_t s = e_.track(sel_).p.eq8.saturation.load();
        label = s == 0u ? "Sat: Clean" : (s == 1u ? "Sat: Subtle" : "Sat: Warm");
    } else if (id == "insp.b.type") label = eq_type_name(static_cast<dsp::EqBandType>(e_.track(sel_).p.eq8.bands[eq_band_ % dsp::kEqBands].type.load()));
    else if (id == "insp.b.slope") label = eq_slope_name(static_cast<dsp::EqSlope>(e_.track(sel_).p.eq8.bands[eq_band_ % dsp::kEqBands].slope.load()));
    else if (id == "insp.matrix") label = matrix_name(static_cast<InputMatrix>(plan_.ch[sel_].in_matrix));
    else if (id == "insp.bak.kind") {
        const auto bk = static_cast<InKind>(plan_.ch[sel_].backup_kind);
        label = bk == InKind::Hw ? ("Bak HW " + std::to_string(plan_.ch[sel_].backup_ch + 1u))
              : (bk == InKind::CrossLink ? ("Bak CL " + std::to_string(plan_.ch[sel_].backup_ch + 1u)) : std::string("Bak: None"));
    } else if (id == "insp.fail.mode") label = failover_name(static_cast<FailoverMode>(plan_.ch[sel_].failover_mode));
    else if (id == "insp.comp.mode") label = e_.track(sel_).p.comp_mode.load() == 0u ? "Fast VCA" : "Smooth Opto";
    else if (id == "insp.comp.schpf") {
        const uint8_t h = e_.track(sel_).p.comp_sc_hpf.load();
        label = h == 0u ? "SC: Off" : (h == 1u ? "SC: 80 Hz" : "SC: 150 Hz");
    } else if (id == "insp.amx.grp") label = amx_grp_name(e_.track(sel_).p.amx_group.load());
    else if (id == "insp.duck.role") label = duck_role_name(e_.track(sel_).p.duck_role.load());
    else if (id == "insp.duck.bus") label = "DUCK " + std::to_string(e_.track(sel_).p.duck_bus.load() + 1u);
    else if (id == "bglue.mode") label = e_.bus(current_glue_bus()).comp.mode.load() == 0u ? "Fast VCA" : "Smooth Opto";
    else if (id == "bglue.schpf") {
        const uint8_t h = e_.bus(current_glue_bus()).comp.sc_hpf.load();
        label = h == 0u ? "SC: Off" : (h == 1u ? "SC: 80 Hz" : "SC: 150 Hz");
    } else if (id == "bglue.duck.bus") label = "DUCK " + std::to_string(e_.bus(current_glue_bus()).duck_bus.load() + 1u);
    else if (starts(id, "amx.ch.")) {
        const uint8_t g = e_.track(id_num(id, 7)).p.amx_group.load();
        label = g == 0u ? "—" : std::string(1, char('A' + g - 1u));
    } else if (starts(id, "duck.ch.")) {
        const uint8_t r = e_.track(id_num(id, 8)).p.duck_role.load();
        label = r == 0u ? "—" : (r == 1u ? "K" : "T");
    } else if (starts(id, "duck.stem.bus.")) {
        label = "D" + std::to_string(e_.bus(kBusStem0 + id_num(id, 14)).duck_bus.load() + 1u);
    } else if (starts(id, "fx.type.")) {
        label = dsp::fx_type_name(static_cast<dsp::FxType>(e_.fx_params(id_num(id, 8)).type.load()));
    } else if (starts(id, "fx.src.")) {
        label = "IN: AUX " + std::to_string(e_.fx_params(id_num(id, 7)).src_aux.load() + 1u);
    } else if (starts(id, "fx.stem.")) {
        const uint8_t st = e_.fx_params(id_num(id, 8)).to_stem.load();
        label = st == 0u ? "STEM —" : ("→" + std::string(kStemNames[st - 1u]));
    } else if (starts(id, "fx.sub.")) {
        label = dsp::delay_subdiv_name(static_cast<dsp::DelaySubdiv>(e_.fx_params(id_num(id, 7)).subdiv.load()));
    } else if (starts(id, "fx.duck.src.")) {
        const uint8_t ds = e_.fx_params(id_num(id, 12)).duck_src.load();
        label = ds == 0u ? "Key: Dry" : ("Key: DUCK " + std::to_string(ds));
    }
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
    /* CrossLink Link Pill (60 Hz) + Live EBU R128 / True-Peak / A/V Sync Radar + Disk Remaining Monitor */
    const float hud_span = std::max(388.0f, w_ - 246.0f - 962.0f);
    const float r128_w = 138.0f;
    const float disk_w = 118.0f;
    const Rect pill{ 962.0f, 10.0f, std::max(120.0f, hud_span - r128_w - disk_w - 10.0f), 44.0f };
    const Color pc = st_.cl_open ? pill_color(st_.link.engine_state) : kDim;
    c.fill(pill, kMeterBg);
    c.fill({ pill.x, pill.y, 8, pill.h }, pc);
    c.stroke(pill, pc, 1.5f);
    c.text({ pill.x + 12, pill.y + 2, pill.w - 16, 20 }, std::string("CrossLink ") + link_state_label(st_.cl_open ? st_.link.engine_state : CL_LINK_OFFLINE), Font::Bold, pc);
    std::string sub = pill_text();
    const size_t k = sub.find("  ·  ");
    sub = k == std::string::npos ? std::string("slot ") + st_.cl_slot : sub.substr(k + 5);
    c.text({ pill.x + 12, pill.y + 22, pill.w - 16, 18 }, sub, Font::Mono, kText);

    /* Live ITU-R BS.1770-4 / EBU R128 (LUFS-S / I · dBTP) & ChronoAnchor A/V Δ ms Radar Badge */
    const Rect lpill{ pill.x + pill.w + 5.0f, 10.0f, r128_w, 44.0f };
    const dsp::LoudnessSnapshot &ls = st_.pgm_loudness;
    const float ceil_tp = e_.finalizer_params(false).ceiling_dbtp.load(std::memory_order_relaxed);
    const bool tp_over = (ls.true_peak_dbtp > ceil_tp + 0.05f) || (ls.max_true_peak_dbtp > ceil_tp + 0.05f);
    const bool tp_hot = !tp_over && (ls.true_peak_dbtp > ceil_tp - 0.35f);
    const Color lc = tp_over ? kRed : (tp_hot ? kAmber : kAccent);
    c.fill(lpill, kMeterBg);
    c.fill({ lpill.x, lpill.y, 5, lpill.h }, lc);
    c.stroke(lpill, lc, 1.5f);
    const std::string s_txt = ls.short_term_lufs <= -99.0f ? "--.-" : f1("%.1f", ls.short_term_lufs);
    const std::string i_txt = ls.integrated_lufs <= -99.0f ? "--.-" : f1("%.1f", ls.integrated_lufs);
    const std::string tp_txt = ls.true_peak_dbtp <= -99.0f ? "--.-" : f1("%+.1f", ls.true_peak_dbtp);
    c.text({ lpill.x + 8, lpill.y + 3, lpill.w - 10, 18 }, "S " + s_txt + " I " + i_txt + " LU", Font::Bold, lc);
    c.text({ lpill.x + 8, lpill.y + 23, lpill.w - 10, 18 }, "TP " + tp_txt + f1(" · AV%+.0fms", st_.av_offset_ms), Font::Mono, tp_over ? kRed : kText);

    /* Disk Free GiB & Remaining Recording Time HH:MM:SS Badge (Yellow < 10 min, Red < 2 min) */
    const Rect dpill{ lpill.x + lpill.w + 5.0f, 10.0f, disk_w, 44.0f };
    const RecorderStatus &rs = st_.rec;
    const Color dc = (rs.disk_warn == 2u || st_.failover_alerts > 0u) ? kRed : (rs.disk_warn == 1u ? kAmber : kGreen);
    c.fill(dpill, kMeterBg);
    c.fill({ dpill.x, dpill.y, 5, dpill.h }, dc);
    c.stroke(dpill, dc, 1.5f);
    const double gib = static_cast<double>(rs.disk_free_bytes) / (1024.0 * 1024.0 * 1024.0);
    std::string dline1 = f1("DSK %.1fG", gib);
    if (st_.failover_alerts > 0u) dline1 += " SPR!";
    else if (rs.disk_warn == 2u) dline1 += " <2m!";
    else if (rs.disk_warn == 1u) dline1 += " <10m";
    c.text({ dpill.x + 8, dpill.y + 3, dpill.w - 10, 18 }, dline1, Font::Bold, dc);
    const std::string dline2 = rs.channels > 0u ? ("R " + hms(rs.disk_rem_sec)) : std::string("REM --:--:--");
    c.text({ dpill.x + 8, dpill.y + 23, dpill.w - 10, 18 }, dline2, Font::Mono, kText);

    /* row 2 / navigation labels */
    c.text({ 438, 70, 82, 24 }, "CL IN→CH", Font::Small, kDim, Align::Right);
    c.text({ 694, 70, 76, 24 }, "CH→CL OUT", Font::Small, kDim, Align::Right);
    c.text({ 228, 100, 32, 22 }, "DCA", Font::Small, kDim, Align::Right);
    if (view_ == View::Bank || view_ == View::Dca)
        c.text({ 1122, 100, 44, 22 }, "AUX " + std::to_string(aux_sel_ + 1u), Font::Bold, kText, Align::Center);
    if (view_ == View::Dca)
        c.text({ 1314, 100, 46, 22 }, db_text(e_.dca(dca_sel_).level_db.load()), Font::Mono, kAccent);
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

void DawUi::draw_dsp_inspector(Canvas &c) {
    const float mx0 = 12, mw = w_ - 252 - mx0;
    c.fill({ mx0, kStripTop - 2, mw, h_ - 36 - kStripTop + 2 }, kPanel);
    const float hy = kStripTop + 2.0f;

    if (dsp_bus_mode_) {
        const uint32_t b = current_glue_bus();
        const BusParams &bp = e_.bus(b);
        c.text({ mx0 + 230, hy, 110, 22 }, bus_name(b), Font::Bold, kAccent, Align::Center);
        const float bx = mx0 + 16, by = hy + 38;
        const char *labels[7] = { "Threshold dB", "Ratio : 1", "Soft Knee dB", "Attack ms", "Release ms", "Make-Up dB", "Dry / Wet %" };
        const float vals[7] = {
            bp.comp.thresh_db.load(), bp.comp.ratio.load(), bp.comp.knee_db.load(),
            bp.comp.attack_ms.load(), bp.comp.release_ms.load(), bp.comp.makeup_db.load(), bp.comp.wet_pct.load()
        };
        for (int i = 0; i < 7; ++i) {
            const float ry = by + 38 + i * 26.f;
            c.text({ bx, ry, 96, 20 }, labels[i], Font::Small, kDim);
            c.text({ bx + 96, ry, 48, 20 }, f1("%.1f", vals[i]), Font::Mono, kText, Align::Right);
        }
        /* Live Bus Glue GR dB Bar */
        const float gr = std::clamp(-bp.comp_dsp.gr_db(), 0.0f, 24.0f);
        const Rect gr_box{ bx + 240, by + 38, 260, 22 };
        c.fill(gr_box, kMeterBg);
        c.fill({ gr_box.x, gr_box.y, gr_box.w * (gr / 24.0f), gr_box.h }, kAmber);
        c.stroke(gr_box, kLine);
        c.text({ gr_box.x + 8, gr_box.y + 2, gr_box.w - 16, 18 }, f1("BUS GLUE GR  %+.1f dB", bp.comp_dsp.gr_db()), Font::Mono, kText);
        return;
    }

    const Track &q = e_.track(sel_);
    const dsp::StripParams &sp = q.p;
    c.text({ mx0 + 230, hy, 110, 22 }, "CH " + std::to_string(sel_ + 1u) + (q.failover_using_b.load() ? " [B!]" : ""), Font::Bold,
           q.failover_alert.load() ? kRed : kAccent, Align::Center);

    /* ---- Interactive 8-Band ZDF EQ + 64-Bar Pre/Post RTA + Feedback Ring Finder ---- */
    const Rect &gr = eq_graph_rect_;
    c.fill(gr, kMeterBg);
    c.stroke(gr, kLine);
    /* Grid lines: -18, -12, -6, 0, +6, +12, +18 dB and 100 Hz, 1 kHz, 10 kHz */
    for (int db = -18; db <= 18; db += 6) {
        const float y = gr.y + gr.h * (0.5f - static_cast<float>(db) / 48.0f);
        c.line(gr.x, y, gr.x + gr.w, y, db == 0 ? kDim : kPanel2, 1.0f);
    }
    for (double f : { 100.0, 1000.0, 10000.0 }) {
        const float nx = static_cast<float>(std::log10(f / 20.0) / 3.0);
        const float x = gr.x + gr.w * nx;
        c.line(x, gr.y, x, gr.y + gr.h, kPanel2, 1.0f);
    }

    /* Pre/Post 64-Bin RTA Spectrum */
    if (sp.eq8.rta_on.load()) {
        float pre_db[dsp::kRtaBins], post_db[dsp::kRtaBins];
        q.strip.eq().rta().read_rta(pre_db, post_db);
        const float bw = gr.w / static_cast<float>(dsp::kRtaBins);
        for (uint32_t b = 0; b < dsp::kRtaBins; ++b) {
            const float hp = std::clamp((pre_db[b] + 90.0f) / 90.0f, 0.0f, 1.0f) * gr.h;
            const float hq = std::clamp((post_db[b] + 90.0f) / 90.0f, 0.0f, 1.0f) * gr.h;
            c.fill({ gr.x + b * bw, gr.y + gr.h - hp, bw - 1.0f, hp }, Color{ 0.18f, 0.36f, 0.48f, 0.45f });
            c.fill({ gr.x + b * bw + 1.0f, gr.y + gr.h - hq, std::max(1.0f, bw - 2.5f), hq }, Color{ 0.20f, 0.65f, 0.90f, 0.65f });
        }
    }

    /* Composite 8-Band + Feedback Notch Magnitude Curve */
    const double sr = st_.sample_rate != 0u ? st_.sample_rate : session_.sample_rate;
    constexpr int kPts = 128;
    float px0 = gr.x, py0 = gr.y + gr.h * 0.5f;
    for (int i = 0; i <= kPts; ++i) {
        const double nx = static_cast<double>(i) / static_cast<double>(kPts);
        const double hz = 20.0 * std::pow(1000.0, nx);
        const double mdb = sp.eq_on.load()
            ? dsp::BroadcastEq::magnitude_db_at(sp.eq8, sr, hz, sp.eq_low_db.load(), sp.eq_mid_db.load(), sp.eq_mid_hz.load(), sp.eq_high_db.load())
            : 0.0;
        const float px1 = gr.x + static_cast<float>(nx) * gr.w;
        const float py1 = gr.y + gr.h * std::clamp(0.5f - static_cast<float>(mdb) / 48.0f, 0.02f, 0.98f);
        if (i > 0) c.line(px0, py0, px1, py1, sp.eq_on.load() ? kAccent : kDim, 2.0f);
        px0 = px1;
        py0 = py1;
    }

    /* Band node markers + Feedback Ring Alert marker */
    for (uint32_t b = 0; b < dsp::kEqBands; ++b) {
        const auto &bd = sp.eq8.bands[b];
        if (!bd.on.load()) continue;
        const float nx = std::clamp(static_cast<float>(std::log10(std::max(20.0f, bd.freq_hz.load()) / 20.0) / 3.0), 0.0f, 1.0f);
        const float ny = std::clamp(0.5f - (bd.gain_db.load() + q.strip.eq().band_dyn_gain_db(b)) / 48.0f, 0.04f, 0.96f);
        const Rect nr{ gr.x + nx * gr.w - 5.0f, gr.y + ny * gr.h - 5.0f, 10.0f, 10.0f };
        c.fill(nr, b == eq_band_ ? kYellow : kGreen);
    }
    if (q.strip.eq().rta().ring_active()) {
        const float f_ring = q.strip.eq().rta().detected_ring_hz();
        const float nx = std::clamp(static_cast<float>(std::log10(std::max(20.0f, f_ring) / 20.0) / 3.0), 0.0f, 1.0f);
        const float rx_line = gr.x + nx * gr.w;
        c.line(rx_line, gr.y, rx_line, gr.y + gr.h, kRed, 2.0f);
        c.text({ std::min(rx_line + 4.0f, gr.x + gr.w - 150.0f), gr.y + 6.0f, 146.0f, 16.0f },
               f1("RING %.0f Hz!", f_ring), Font::Bold, kRed);
    }

    /* Selected EQ band numeric readouts */
    const auto &eb = sp.eq8.bands[eq_band_ % dsp::kEqBands];
    const float ey = gr.y + gr.h + 56.0f;
    c.text({ gr.x,       ey, 76, 20 }, f1("%.0f Hz", eb.freq_hz.load()), Font::Mono, kText);
    c.text({ gr.x + 136, ey, 76, 20 }, f1("%+.1f dB", eb.gain_db.load()), Font::Mono, kText);
    c.text({ gr.x + 272, ey, 70, 20 }, f1("Q %.2f", eb.q.load()), Font::Mono, kText);
    c.text({ gr.x + 402, ey, 84, 20 }, f1("Dyn %+.1f", eb.dyn_range_db.load()), Font::Mono, kDim);
    c.text({ gr.x + 544, ey, 80, 20 }, f1("Thr %.0f", eb.dyn_thresh_db.load()), Font::Mono, kDim);
    c.text({ gr.x + 682, ey, 64, 20 }, f1("%.0fms", eb.dyn_attack_ms.load()), Font::Mono, kDim);

    /* Input & Speech Clean numeric labels */
    const float iy = ey + 34.0f;
    c.text({ gr.x, iy, 110, 20 }, f1("Trim %+.1f dB", sp.trim_db.load()), Font::Mono, kText);
    c.text({ gr.x + 112, iy + 24.0f, 110, 20 }, f1("Delay %.1f ms", sp.align_delay_ms.load()), Font::Mono, kText);
    const float c2x = gr.x + 324.0f;
    c.text({ c2x + 146, iy, 70, 20 }, std::to_string(sp.clean.dehum_harmonics.load()) + " harm", Font::Mono, kDim);
    c.text({ c2x + 86, iy + 24.0f, 66, 20 }, f1("%.1f dB", sp.clean.denoise_db.load()), Font::Mono, kText);
    c.text({ c2x + 86, iy + 48.0f, 66, 20 }, f1("%.0f dB", sp.gate_thresh_db.load()), Font::Mono, kText);
    c.text({ c2x + 210, iy + 48.0f, 54, 20 }, f1("%.0f", sp.clean.gate_range_db.load()), Font::Mono, kDim);
    c.text({ c2x, iy + 72.0f, 74, 20 }, f1("H %.0fms", sp.clean.gate_hold_ms.load()), Font::Small, kDim);
    c.text({ c2x + 130, iy + 72.0f, 72, 20 }, f1("HP %.0f", sp.clean.gate_sc_hpf_hz.load()), Font::Small, kDim);
    c.text({ c2x + 258, iy + 72.0f, 72, 20 }, f1("LP %.0f", sp.clean.gate_sc_lpf_hz.load()), Font::Small, kDim);
    c.text({ c2x, iy + 122.0f, 74, 20 }, f1("%.0fHz", sp.clean.deess_freq_hz.load()), Font::Small, kDim);
    c.text({ c2x + 130, iy + 122.0f, 72, 20 }, f1("T %.0f", sp.clean.deess_thresh_db.load()), Font::Small, kDim);
    c.text({ c2x + 258, iy + 122.0f, 72, 20 }, f1("A %.1f", sp.clean.deess_amount_db.load()), Font::Small, kDim);

    /* Right Rack: VCA/Opto Dynamics + GR Meter + Speech Rider / Automix */
    const float rx = gr.x + gr.w + 18.0f;
    float cy = hy + 64.0f;
    const char *clabels[7] = { "Thresh dB", "Ratio : 1", "Knee dB", "Attack ms", "Release ms", "Make-Up dB", "Dry/Wet %" };
    const float cvals[7] = {
        sp.comp_thresh_db.load(), sp.comp_ratio.load(), sp.comp_knee_db.load(),
        sp.comp_attack_ms.load(), sp.comp_release_ms.load(), sp.comp_makeup_db.load(), sp.comp_wet_pct.load()
    };
    for (int i = 0; i < 7; ++i) {
        c.text({ rx, cy, 88, 20 }, clabels[i], Font::Small, kDim);
        c.text({ rx + 90, cy, 50, 20 }, f1("%.1f", cvals[i]), Font::Mono, kText, Align::Right);
        cy += 24.0f;
    }
    /* Vertical Compressor GR Bar */
    const Rect cgr_box{ rx + 218, hy + 64.0f, 22, 164.0f };
    c.fill(cgr_box, kMeterBg);
    const float cgr_norm = std::clamp(-q.strip.comp_gr_db() / 24.0f, 0.0f, 1.0f);
    c.fill({ cgr_box.x, cgr_box.y, cgr_box.w, cgr_box.h * cgr_norm }, kAmber);
    c.stroke(cgr_box, kLine);
    c.text({ rx + 246, hy + 64.0f, 92, 18 }, f1("GR %.1f dB", q.strip.comp_gr_db()), Font::Mono, kAmber);
    c.text({ rx + 114, cy + 4.0f, 78, 20 }, f1("%.1f dB", sp.lim_ceiling_db.load()), Font::Mono, kText, Align::Right);

    float rdy = cy + 66.0f;
    c.text({ rx, rdy, 88, 20 }, "Target dB", Font::Small, kDim);
    c.text({ rx + 90, rdy, 50, 20 }, f1("%.1f", sp.rider.target_db.load()), Font::Mono, kText, Align::Right); rdy += 24.0f;
    c.text({ rx, rdy, 88, 20 }, "Range ±dB", Font::Small, kDim);
    c.text({ rx + 90, rdy, 50, 20 }, f1("%.1f", sp.rider.range_db.load()), Font::Mono, kText, Align::Right);  rdy += 24.0f;
    c.text({ rx, rdy, 88, 20 }, "Freeze dB", Font::Small, kDim);
    c.text({ rx + 90, rdy, 50, 20 }, f1("%.0f", sp.rider.freeze_db.load()), Font::Mono, kText, Align::Right); rdy += 30.0f;
    c.text({ rx + 116, rdy, 94, 20 }, f1("W %+.1f dB", sp.amx_weight_db.load()), Font::Mono, kText, Align::Right);
    c.text({ rx + 246, rdy - 54.0f, 110, 18 }, f1("Ride %+.1f dB", q.strip.rider_gain_db()), Font::Mono, kGreen);
    c.text({ rx + 246, rdy, 110, 18 }, f1("AMX %+.1f dB", e_.automixer().channel_gain_db(sel_)), Font::Mono, kAccent);
}

void DawUi::draw_automix_matrix(Canvas &c) {
    const float mx0 = 12, mw = w_ - 252 - mx0;
    const float cw = (mw - 24.0f) / 4.0f;
    const float gy = kStripTop + 4.0f;

    /* 4 Automixer Group Cards */
    for (uint32_t g = 0; g < dsp::kAutomixGroups; ++g) {
        const float x = mx0 + g * (cw + 8.0f);
        const auto &gp = e_.automix_group(g);
        c.fill({ x, gy, cw, 64.0f }, kPanel);
        c.stroke({ x, gy, cw, 64.0f }, kLine);
        c.text({ x + 90, gy + 5, 74, 18 }, f1("Flr %.0fdB", gp.floor_db.load()), Font::Small, kText);
        c.text({ x + 90, gy + 28, 74, 18 }, f1("Spd %.0fms", gp.speed_ms.load()), Font::Small, kDim);
        c.text({ x + 8, gy + 44, cw - 16, 16 },
               std::to_string(e_.automixer().group_member_count(g)) + " mics  ·  Sum " + f1("%.1f dBFS", e_.automixer().group_power_db(g)),
               Font::Mono, kGreen);
    }

    /* 32-Channel Bank Live Gain-Share Bars (0 .. -20 dB) */
    const float strip_y = gy + 74.0f;
    const float sw = mw / static_cast<float>(kBankSize);
    c.fill({ mx0, strip_y, mw, 208.0f }, kPanel);
    for (uint32_t k = 0; k < kBankSize; ++k) {
        const uint32_t t = bank_ * kBankSize + k;
        const float x = mx0 + k * sw;
        c.text({ x, strip_y + 2, sw - 2, 14 }, std::to_string(t + 1u), Font::Small, kDim, Align::Center);
        const Rect bar{ x + sw * 0.25f, strip_y + 18.0f, std::max(6.0f, sw * 0.5f), 140.0f };
        c.fill(bar, kMeterBg);
        const uint8_t grp = e_.track(t).p.amx_group.load();
        if (grp != 0u) {
            const float gdb = std::clamp(e_.automixer().channel_gain_db(t), -20.0f, 0.0f);
            const float open_frac = (gdb + 20.0f) / 20.0f; /* 1.0 = 0 dB open, 0.0 = -20 dB attenuated */
            c.fill({ bar.x, bar.y + bar.h * (1.0f - open_frac), bar.w, bar.h * open_frac }, open_frac > 0.55f ? kGreen : kAccent);
        }
        c.stroke(bar, kLine);
    }

    /* 4 Smart Ducking Trigger Buses (DUCK 1..4) with live attenuation meters */
    const float dy = strip_y + 222.0f;
    const char *dlabels[5] = { "Thresh dB", "Depth dB", "Attack ms", "Hold ms", "Release ms" };
    for (uint32_t b = 0; b < dsp::kDuckBuses; ++b) {
        const float x = mx0 + b * (cw + 8.0f);
        const auto &dp = e_.duck_bus(b);
        c.fill({ x, dy, cw, 148.0f }, kPanel);
        c.stroke({ x, dy, cw, 148.0f }, kLine);
        const float gr = std::clamp(-e_.ducker().bus_gr_db(b), 0.0f, 30.0f);
        const Rect m{ x + 94, dy + 6, cw - 104, 18 };
        c.fill(m, kMeterBg);
        c.fill({ m.x, m.y, m.w * (gr / 30.0f), m.h }, kAmber);
        c.stroke(m, kLine);
        c.text({ m.x + 4, m.y + 1, m.w - 8, 16 }, f1("%+.1f dB", e_.ducker().bus_gr_db(b)), Font::Mono, kText);

        const float dvals[5] = { dp.thresh_db.load(), dp.depth_db.load(), dp.attack_ms.load(), dp.hold_ms.load(), dp.release_ms.load() };
        for (int i = 0; i < 5; ++i) {
            const float ry = dy + 32.0f + i * 22.0f;
            c.text({ x + 8, ry, 76, 18 }, dlabels[i], Font::Small, kDim);
            c.text({ x + 86, ry, 58, 18 }, f1("%.0f", dvals[i]), Font::Mono, kText, Align::Right);
        }
    }
}

void DawUi::draw_mastering_view(Canvas &c) {
    const float mx0 = 12.0f, mw = w_ - 252.0f - mx0;
    const float top_y = kStripTop + 4.0f;
    const float left_w = 510.0f;
    const float fx0 = mx0 + left_w + 10.0f;
    const float fw = mw - left_w - 10.0f;
    const float py = top_y + 30.0f;

    const dsp::LoudnessSnapshot &ls = mast_clean_mode_ ? st_.clean_loudness : st_.pgm_loudness;
    const dsp::MasterFinalizerParams &fp = e_.finalizer_params(mast_clean_mode_);
    const dsp::MasterFinalizer &fdsp = e_.finalizer_dsp(mast_clean_mode_);
    const float target_lufs = fp.target_lufs.load(std::memory_order_relaxed);
    const float ceil_tp = fp.ceiling_dbtp.load(std::memory_order_relaxed);

    /* ---------------- Left Panel: ITU-R BS.1770-4 / EBU R128 + 4x True-Peak + 5-Min History + Phase ---------------- */
    const Rect lbox{ mx0, py, left_w, 286.0f };
    c.fill(lbox, kPanel);
    c.stroke(lbox, kLine);
    c.text({ lbox.x + 10, lbox.y + 6, lbox.w - 20, 18 },
           std::string("ITU-R BS.1770-4 / EBU R128  ·  ") + (mast_clean_mode_ ? "CLEAN FEED (M&E)" : "PROGRAM MASTER (PGM)"),
           Font::Bold, kText);

    /* 4 Vertical Bar Meters: M, S, I, dBTP (-60 .. +3 scale) */
    auto norm60 = [](float db) { return std::clamp((db + 60.0f) / 63.0f, 0.0f, 1.0f); };
    const float vals[4] = { ls.momentary_lufs, ls.short_term_lufs, ls.integrated_lufs, ls.true_peak_dbtp };
    const char *mnames[4] = { "M 400ms", "S 3.0s", "INT", "4x TP" };
    for (int m = 0; m < 4; ++m) {
        const float bx = lbox.x + 14.0f + static_cast<float>(m) * 44.0f;
        const Rect br{ bx, lbox.y + 30.0f, 30.0f, 152.0f };
        c.fill(br, kMeterBg);
        const float nv = norm60(vals[m]);
        const bool over = (m == 3) ? (vals[m] > ceil_tp + 0.05f) : (vals[m] > target_lufs + 1.5f);
        const Color mc = over ? kRed : (m == 3 ? kYellow : kGreen);
        c.fill({ br.x, br.y + br.h * (1.0f - nv), br.w, br.h * nv }, mc);
        /* Target / Ceiling marker tick */
        const float ref_n = norm60(m == 3 ? ceil_tp : target_lufs);
        const float ry = br.y + br.h * (1.0f - ref_n);
        c.line(br.x, ry, br.x + br.w, ry, kAccent, 2.0f);
        c.stroke(br, kLine);
        c.text({ bx - 5, br.y + br.h + 3, 40, 14 }, mnames[m], Font::Small, kDim, Align::Center);
        const std::string vtxt = vals[m] <= -99.0f ? "--.-" : f1("%.1f", vals[m]);
        c.text({ bx - 6, br.y + br.h + 17, 42, 16 }, vtxt, Font::Mono, over ? kRed : kText, Align::Center);
    }

    /* Numeric Readouts (LRA, Delta Target LU, Max True-Peak Hold) + 5-Min Short-Term History Plot */
    const float delta_lu = ls.integrated_lufs <= -99.0f ? 0.0f : (ls.integrated_lufs - target_lufs);
    c.text({ lbox.x + 196, lbox.y + 28, 304, 18 },
           f1("LRA %.1f LU", ls.lra_lu) + "  ·  " +
           (ls.integrated_lufs <= -99.0f ? std::string("Δ --.- LU") : f1("Δ %+.1f LU", delta_lu)) + "  ·  " +
           (ls.max_true_peak_dbtp <= -99.0f ? std::string("MaxTP --.-") : f1("MaxTP %+.2f", ls.max_true_peak_dbtp)),
           Font::Mono, (ls.max_true_peak_dbtp > ceil_tp + 0.05f) ? kRed : kAccent);

    const Rect hgr{ lbox.x + 196.0f, lbox.y + 50.0f, lbox.w - 206.0f, 150.0f };
    c.fill(hgr, kMeterBg);
    const float tgt_y = hgr.y + hgr.h * (1.0f - norm60(target_lufs));
    c.line(hgr.x, tgt_y, hgr.x + hgr.w, tgt_y, kLine, 1.0f);
    std::array<float, dsp::LoudnessMeterR128::kHistoryPoints> hist{};
    const uint32_t hcnt = e_.loudness_meter(mast_clean_mode_).copy_history(hist.data(), static_cast<uint32_t>(hist.size()));
    if (hcnt >= 2u) {
        for (uint32_t i = 1u; i < hcnt; ++i) {
            const float x0 = hgr.x + (static_cast<float>(i - 1u) / static_cast<float>(hist.size() - 1u)) * hgr.w;
            const float x1 = hgr.x + (static_cast<float>(i) / static_cast<float>(hist.size() - 1u)) * hgr.w;
            const float y0 = hgr.y + hgr.h * (1.0f - norm60(hist[i - 1u]));
            const float y1 = hgr.y + hgr.h * (1.0f - norm60(hist[i]));
            c.line(x0, y0, x1, y1, kGreen, 1.5f);
        }
    } else {
        c.text({ hgr.x + 8, hgr.y + 64, hgr.w - 16, 20 }, "5-Min Loudness History (1 Hz Short-Term LUFS)", Font::Small, kDim, Align::Center);
    }
    c.stroke(hgr, kLine);

    /* Stereo Phase Correlometer (-1 .. 0 .. +1) */
    const Rect cgr{ lbox.x + 14.0f, lbox.y + 242.0f, lbox.w - 28.0f, 18.0f };
    c.fill(cgr, kMeterBg);
    const float cx_mid = cgr.x + cgr.w * 0.5f;
    const float cx_val = cx_mid + std::clamp(ls.corr_lr, -1.0f, 1.0f) * (cgr.w * 0.5f);
    const Color cc = ls.corr_lr < 0.0f ? kRed : kGreen;
    c.fill({ std::min(cx_mid, cx_val), cgr.y + 2, std::max(2.0f, std::fabs(cx_val - cx_mid)), cgr.h - 4 }, cc);
    c.line(cx_mid, cgr.y, cx_mid, cgr.y + cgr.h, kText, 1.0f);
    c.stroke(cgr, kLine);
    c.text({ cgr.x, cgr.y + 20, cgr.w, 16 }, f1("STEREO PHASE CORRELATION  %+.2f   (-1 Out-of-Phase  |  0 Wide  |  +1 Mono-Safe)", ls.corr_lr),
           Font::Small, ls.corr_lr < 0.0f ? kRed : kDim, Align::Center);

    /* ---------------- Right-Top Panel: 4-Band LR4 Finalizer & 4x True-Peak Brickwall Limiter ---------------- */
    const Rect fbox{ fx0, py, fw, 198.0f };
    c.fill(fbox, kPanel);
    c.stroke(fbox, kLine);
    c.text({ fx0 + 114, py + 8, 68, 18 }, f1("F1 %.0fHz", fp.xover_hz[0].load()), Font::Mono, kText);
    c.text({ fx0 + 236, py + 8, 80, 18 }, f1("F2 %.0fHz", fp.xover_hz[1].load()), Font::Mono, kText);
    c.text({ fx0 + 370, py + 8, 84, 18 }, f1("F3 %.0fHz", fp.xover_hz[2].load()), Font::Mono, kText);

    const float bw = (fw - 28.0f) / 4.0f;
    const float by0 = py + 34.0f;
    for (uint32_t b = 0; b < dsp::kFinalizerBands; ++b) {
        const float bx = fx0 + 8.0f + static_cast<float>(b) * (bw + 4.0f);
        const auto &bp = fp.bands[b];
        c.fill({ bx, by0, bw, 98.0f }, kPanel2);
        c.stroke({ bx, by0, bw, 98.0f }, kLine);
        const float gr = std::clamp(-fdsp.band_gr_db(b), 0.0f, 18.0f);
        const Rect gbar{ bx + 80.0f, by0 + 6.0f, std::max(24.0f, bw - 86.0f), 16.0f };
        c.fill(gbar, kMeterBg);
        c.fill({ gbar.x, gbar.y, gbar.w * (gr / 18.0f), gbar.h }, kAmber);
        c.text({ gbar.x + 2, gbar.y, gbar.w - 4, 16 }, f1("%.1f", fdsp.band_gr_db(b)), Font::Mono, kText, Align::Right);
        c.text({ bx + 4, by0 + 30, bw - 58, 18 }, f1("Thr %.1f", bp.thresh_db.load()), Font::Small, kText);
        c.text({ bx + 4, by0 + 52, bw - 58, 18 }, f1("Rat %.1f:1", bp.ratio.load()), Font::Small, kText);
        c.text({ bx + 4, by0 + 74, bw - 58, 18 }, f1("Mk %+.1f", bp.makeup_db.load()), Font::Small, kText);
    }

    const float ly = by0 + 106.0f;
    c.text({ fx0 + 114, ly + 8, 94, 18 }, f1("Tgt %.1f LU", target_lufs), Font::Mono, kAccent);
    c.text({ fx0 + 392, ly + 8, 96, 18 }, f1("Ceil %.1f TP", ceil_tp), Font::Mono, kYellow);
    c.text({ fx0 + 114, ly + 33, 94, 18 }, f1("Drv %+.1fdB", fp.limiter_drive_db.load()), Font::Mono, kText);
    c.text({ fx0 + 392, ly + 33, 96, 18 }, f1("Rel %.0fms", fp.limiter_release_ms.load()), Font::Mono, kText);
    const Rect lim_m{ fx0 + 546.0f, ly + 8.0f, std::max(40.0f, fw - 556.0f), 42.0f };
    c.fill(lim_m, kMeterBg);
    const float lgr = std::clamp(-fdsp.limiter_gr_db(), 0.0f, 18.0f);
    c.fill({ lim_m.x, lim_m.y, lim_m.w * (lgr / 18.0f), lim_m.h }, kRed);
    c.stroke(lim_m, kLine);
    c.text({ lim_m.x + 6, lim_m.y + 4, lim_m.w - 12, 16 }, f1("Lim GR %+.1f dB", fdsp.limiter_gr_db()), Font::Mono, kText);
    c.text({ lim_m.x + 6, lim_m.y + 22, lim_m.w - 12, 16 }, f1("Assist %+.1f dB", fdsp.assist_gain_db()), Font::Mono, kAccent);

    /* ---------------- ChronoAnchor A/V Lip-Sync & SHM Video Bridge Box ---------------- */
    const float avy = ly + 64.0f;
    const Rect avbox{ fx0, avy, fw, 82.0f };
    c.fill(avbox, kPanel);
    c.stroke(avbox, kLine);
    c.text({ fx0 + 166, avy + 8, 126, 18 }, f1("A/V %.1f ms", st_.av_delay_ms), Font::Bold, kAccent);
    c.text({ fx0 + 402, avy + 8, fw - 410.0f, 18 },
           std::string("SHM: ") + (st_.av_shm_open ? st_.av_shm_slot : "closed"), Font::Mono, st_.av_shm_open ? kGreen : kDim);
    c.text({ fx0 + 10, avy + 34, fw - 20.0f, 18 },
           f1("Total Audio Latency: %.2f ms (", st_.total_audio_latency_ms) +
           std::to_string(st_.av_delay_samples) + " samps A/V)" +
           f1("  ·  Video Pipeline: %.2f ms", st_.video_latency_ms) +
           f1("  ·  Lip-Sync Δ: %+.2f ms", st_.av_offset_ms),
           Font::Mono, std::fabs(st_.av_offset_ms) <= 1.0 ? kGreen : kYellow);
    c.text({ fx0 + 10, avy + 56, fw - 20.0f, 16 },
           "20-ch SHM (PGM L/R + Clean L/R + 8 Stems) · Cue Bus & Musician Aux/IEM bypass A/V Delay (0.00 ms added)",
           Font::Small, kDim);

    /* ---------------- Bottom Rack: 4 x Stereo Spatial FX Buses ---------------- */
    const float fxy = py + 296.0f;
    const float fxcw = (mw - 24.0f) / static_cast<float>(kFx);
    const char *flabels[5] = { "Return dB", "Pre-Dly ms", "Decay RT60", "HF Damp", "Tap BPM" };
    for (uint32_t i = 0; i < kFx; ++i) {
        const float x = mx0 + static_cast<float>(i) * (fxcw + 8.0f);
        const auto &fxp = e_.fx_params(i);
        const auto &fbp = e_.bus(kBusFx0 + i);
        c.fill({ x, fxy, fxcw, 244.0f }, kPanel);
        c.stroke({ x, fxy, fxcw, 244.0f }, kLine);

        const float fvals[5] = {
            fbp.level_db.load(), fxp.predelay_ms.load(), fxp.decay_rt60_s.load(),
            fxp.hf_damp.load(), fxp.bpm.load()
        };
        for (int r = 0; r < 5; ++r) {
            const float ry = fxy + 58.0f + static_cast<float>(r) * 22.0f;
            c.text({ x + 8, ry, 86, 18 }, flabels[r], Font::Small, kDim);
            c.text({ x + 96, ry, fxcw - 156.0f, 18 }, f1(r == 2 || r == 3 ? "%.2f" : "%.1f", fvals[r]), Font::Mono, kText, Align::Right);
        }
        c.text({ x + 166, fxy + 168, fxcw - 224.0f, 18 }, f1("FB %.0f%%", fxp.feedback.load() * 100.0f), Font::Mono, kText, Align::Right);
        c.text({ x + 180, fxy + 194, fxcw - 238.0f, 18 }, f1("%.0fdB", fxp.duck_depth_db.load()), Font::Mono, kText, Align::Right);

        /* Stereo FX Return Meter + Tail Auto-Ducking GR Bar */
        const Rect m1{ x + 8, fxy + 220, (fxcw - 24.0f) * 0.55f, 14 };
        c.fill(m1, kMeterBg);
        const float pk = std::max(bus_m_[kBusFx0 + i][0], bus_m_[kBusFx0 + i][1]);
        c.fill({ m1.x, m1.y, m1.w * meter_pos(pk), m1.h }, meter_color(pk));
        c.stroke(m1, kLine);

        const Rect m2{ m1.x + m1.w + 8.0f, fxy + 220, (fxcw - 24.0f) * 0.45f, 14 };
        c.fill(m2, kMeterBg);
        const float tgr = std::clamp(-e_.fx_dsp(i).tail_duck_gr_db(), 0.0f, 18.0f);
        c.fill({ m2.x, m2.y, m2.w * (tgr / 18.0f), m2.h }, kAmber);
        c.stroke(m2, kLine);
        c.text({ m2.x + 3, m2.y - 1, m2.w - 6, 15 }, f1("Duck %+.1f", e_.fx_dsp(i).tail_duck_gr_db()), Font::Small, kText);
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
    else if (view_ == View::Dsp) draw_dsp_inspector(c);
    else if (view_ == View::Automix) draw_automix_matrix(c);
    else if (view_ == View::Mastering) draw_mastering_view(c);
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
