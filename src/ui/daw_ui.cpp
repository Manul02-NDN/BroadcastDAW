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
constexpr Color kMeterBg{ 0.050f, 0.055f, 0.064f, 1.f };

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
std::string in_label(const Track &t) {
    const auto k = static_cast<InKind>(t.in_kind.load());
    if (k == InKind::Hw) return "IN HW " + std::to_string(t.in_ch.load() + 1u);
    if (k == InKind::CrossLink) return "IN CL " + std::to_string(t.in_ch.load() + 1u);
    return "IN —";
}
std::string out_label(const Track &t) {
    const auto k = static_cast<OutKind>(t.out_kind.load());
    if (k == OutKind::Hw) return "→ HW " + std::to_string(t.out_ch.load() + 1u);
    if (k == OutKind::CrossLink) return "→ CL " + std::to_string(t.out_ch.load() + 1u);
    if (k == OutKind::Master) return "→ MST";
    return "→ —";
}
void bump(std::atomic<float> &a, float d, float lo, float hi) { a.store(std::clamp(std::round((a.load() + d) * 10.0f) / 10.0f, lo, hi)); }
} /* namespace */

DawUi::DawUi(Engine &e) : e_(e) {
    session_ = e_.config();
    devices_ = io::AudioDevice::list();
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
    w_ = std::max(w, 1280.f);
    h_ = std::max(h, 760.f);
    build();
}

void DawUi::restart() {
    const bool was = e_.running();
    if (was) e_.stop();
    std::string err;
    if (was || true) {
        if (!e_.start(session_, err)) say("engine: " + err);
        else say(std::string("engine running: ") + (session_.clock == ClockMode::Hybrid ? "Hybrid Monitor + CrossLink" : "Pure CrossLink Engine Clock"));
    }
}

void DawUi::build() {
    controls_.clear();
    /* ---------------- transport bar ---------------- */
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
            const std::string d = pick_folder_("Folder for the recorded tracks");
            if (!d.empty()) e_.set_record_dir(d);
        }
        if (!e_.running()) restart();
        if (!e_.record()) say("record: choose a record folder and arm tracks");
    }, [this]() { return e_.transport() == TransportState::Recording; });
    add("engine.power", "ENGINE", Kind::Toggle, { 380, ty, 84, th }, [this]() {
        if (e_.running()) { e_.stop(); say("engine stopped"); }
        else restart();
    }, [this]() { return e_.running(); });
    add("clock.pure", "PURE CLOCK", Kind::Segment, { 470, ty, 96, 19 }, [this]() { session_.clock = ClockMode::PureEngine; if (e_.running()) restart(); else e_.touch(); },
        [this]() { return session_.clock == ClockMode::PureEngine; });
    add("clock.hybrid", "HYBRID", Kind::Segment, { 470, ty + 21, 96, 19 }, [this]() {
        session_.clock = ClockMode::Hybrid;
        if (e_.running()) restart(); else e_.touch();
    }, [this]() { return session_.clock == ClockMode::Hybrid; });
    add("rate.48", "48k", Kind::Segment, { 572, ty, 44, 19 }, [this]() { session_.sample_rate = 48000u; if (e_.running()) restart(); else e_.touch(); },
        [this]() { return session_.sample_rate == 48000u; });
    add("rate.96", "96k", Kind::Segment, { 572, ty + 21, 44, 19 }, [this]() { session_.sample_rate = 96000u; if (e_.running()) restart(); else e_.touch(); },
        [this]() { return session_.sample_rate == 96000u; });
    add("block.minus", "−", Kind::Button, { 622, ty, 24, th }, [this]() {
        session_.block = std::max(32u, session_.block / 2u);
        if (e_.running()) restart(); else e_.touch();
    });
    add("block.plus", "+", Kind::Button, { 700, ty, 24, th }, [this]() {
        session_.block = std::min(2048u, session_.block * 2u);
        if (e_.running()) restart(); else e_.touch();
    });
    add("device.next", "Device", Kind::Button, { 730, ty, 150, th }, [this]() {
        devices_ = io::AudioDevice::list();
        if (devices_.empty()) { session_.device.clear(); e_.touch(); say("no audio devices"); return; }
        device_idx_ = (device_idx_ + 1u) % (devices_.size() + 1u);
        session_.device = device_idx_ == 0u ? std::string() : devices_[device_idx_ - 1u].name;
        e_.touch();
        say("device: " + (session_.device.empty() ? std::string("system default output") : session_.device) + (session_.clock == ClockMode::Hybrid ? "" : " (used in HYBRID)"));
        if (e_.running() && session_.clock == ClockMode::Hybrid) restart();
    });
    /* CrossLink controls (right of the Link Pill) */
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

    /* ---------------- second bar: files, patch, bank ---------------- */
    const float by = 70, bh = 24;
    add("files.import", "IMPORT CLIPS…", Kind::Button, { 12, by, 116, bh }, [this]() {
        const std::string d = pick_folder_ ? pick_folder_("Folder with track_001.wav … track_256.wav") : std::string();
        if (d.empty()) { say("import cancelled"); return; }
        if (!e_.running()) restart();
        std::string err;
        const int n = e_.load_clips(d, err);
        say(std::to_string(n < 0 ? 0 : n) + " clip(s) loaded" + (err.empty() ? "" : " — " + err));
    });
    add("files.clear", "CLEAR CLIPS", Kind::Button, { 132, by, 96, bh }, [this]() { e_.clear_clips(); say("clips cleared"); });
    add("files.recdir", "REC FOLDER…", Kind::Button, { 232, by, 104, bh }, [this]() {
        const std::string d = pick_folder_ ? pick_folder_("Folder for the recorded tracks") : std::string();
        if (d.empty()) { say("cancelled"); return; }
        e_.set_record_dir(d);
        say("recording to " + d);
    });
    add("rec.24", "24-BIT", Kind::Segment, { 340, by, 56, bh }, [this]() { e_.set_rec_bits(24u); }, [this]() { return e_.config().rec_bits == 24u; });
    add("rec.32", "32-BIT", Kind::Segment, { 400, by, 56, bh }, [this]() { e_.set_rec_bits(32u); }, [this]() { return e_.config().rec_bits == 32u; });
    const uint32_t sizes[4] = { 8u, 16u, 32u, 256u };
    for (int i = 0; i < 4; ++i) {
        const uint32_t n = sizes[i];
        add("patch.in." + std::to_string(n), std::to_string(n), Kind::Button, { 560 + i * 42.f, by, 40, bh }, [this, n]() {
            e_.patch_cl_inputs(n);
            say("CrossLink In 1-" + std::to_string(n) + " → tracks 1-" + std::to_string(n) + " (armed)");
        });
        add("patch.out." + std::to_string(n), std::to_string(n), Kind::Button, { 830 + i * 42.f, by, 40, bh }, [this, n]() {
            e_.patch_cl_outputs(n);
            say("tracks 1-" + std::to_string(n) + " → CrossLink Out 1-" + std::to_string(n));
        });
    }
    add("patch.hw.2", "HW IN 1-2", Kind::Button, { 1006, by, 76, bh }, [this]() { e_.patch_hw_inputs(2u); say("HW In 1-2 → tracks 1-2"); });
    add("patch.reset", "RESET", Kind::Button, { 1086, by, 56, bh }, [this]() { e_.reset_tracks(); say("all tracks reset"); });
    add("bank.prev", "◀", Kind::Button, { 12, 100, 28, 22 }, [this]() { bank_ = (bank_ + 15u) % 16u; ++view_epoch_; build(); });
    add("bank.next", "▶", Kind::Button, { 150, 100, 28, 22 }, [this]() { bank_ = (bank_ + 1u) % 16u; ++view_epoch_; build(); });

    /* ---------------- channel strips (16 per bank) ---------------- */
    const float sx0 = 12, sy0 = 128, sw = (w_ - 252 - sx0) / 16.0f, rh = 20, gap = 2;
    for (uint32_t k = 0; k < 16u; ++k) {
        const uint32_t t = bank_ * 16u + k;
        const std::string s = std::to_string(t);
        const float x = sx0 + k * sw, cw = sw - 4;
        float y = sy0;
        Track &tr = e_.track(t);
        add("sel." + s, "T" + std::to_string(t + 1u), Kind::Toggle, { x, y, cw, rh }, [this, t]() { sel_ = t; ++view_epoch_; }, [this, t]() { return sel_ == t; });
        y += rh + gap + 14; /* clip name line */
        add("in.kind." + s, "IN", Kind::Button, { x, y, cw, rh }, [this, t]() {
            Track &q = e_.track(t);
            const auto nk = static_cast<InKind>((q.in_kind.load() + 1u) % 3u);
            e_.set_input(t, nk, q.in_ch.load());
        });
        y += rh + gap;
        add("in.minus." + s, "−", Kind::Button, { x, y, cw / 2 - 1, rh }, [this, t]() {
            Track &q = e_.track(t);
            e_.set_input(t, static_cast<InKind>(q.in_kind.load()), static_cast<uint16_t>((q.in_ch.load() + kMaxIo - 1u) % kMaxIo));
        });
        add("in.plus." + s, "+", Kind::Button, { x + cw / 2 + 1, y, cw / 2 - 1, rh }, [this, t]() {
            Track &q = e_.track(t);
            e_.set_input(t, static_cast<InKind>(q.in_kind.load()), static_cast<uint16_t>((q.in_ch.load() + 1u) % kMaxIo));
        });
        y += rh + gap;
        add("out.kind." + s, "OUT", Kind::Button, { x, y, cw, rh }, [this, t]() {
            Track &q = e_.track(t);
            e_.set_output(t, static_cast<OutKind>((q.out_kind.load() + 1u) % 4u), q.out_ch.load());
        });
        y += rh + gap;
        add("out.minus." + s, "−", Kind::Button, { x, y, cw / 2 - 1, rh }, [this, t]() {
            Track &q = e_.track(t);
            e_.set_output(t, static_cast<OutKind>(q.out_kind.load()), static_cast<uint16_t>((q.out_ch.load() + kMaxIo - 1u) % kMaxIo));
        });
        add("out.plus." + s, "+", Kind::Button, { x + cw / 2 + 1, y, cw / 2 - 1, rh }, [this, t]() {
            Track &q = e_.track(t);
            e_.set_output(t, static_cast<OutKind>(q.out_kind.load()), static_cast<uint16_t>((q.out_ch.load() + 1u) % kMaxIo));
        });
        y += rh + gap;
        const float c3 = (cw - 4) / 3;
        auto tog = [&](const std::string &id, const std::string &lb, float xx, float yy, std::atomic<bool> &a, bool routing) {
            std::atomic<bool> *pa = &a;
            add(id + "." + s, lb, Kind::Toggle, { xx, yy, c3, rh }, [this, pa, routing]() {
                pa->store(!pa->load());
                if (routing) e_.update_routing();
                e_.touch();
            }, [pa]() { return pa->load(); });
        };
        tog("arm", "R", x, y, tr.arm, false);
        tog("mute", "M", x + c3 + 2, y, tr.p.mute, true);
        tog("solo", "S", x + 2 * (c3 + 2), y, tr.p.solo, false);
        y += rh + gap;
        tog("phase", "Ø", x, y, tr.p.phase, false);
        tog("gate", "G", x + c3 + 2, y, tr.p.gate_on, false);
        tog("eq", "EQ", x + 2 * (c3 + 2), y, tr.p.eq_on, false);
        y += rh + gap;
        tog("comp", "C", x, y, tr.p.comp_on, false);
        tog("lim", "L", x + c3 + 2, y, tr.p.lim_on, false);
        add("fader.zero." + s, "0", Kind::Button, { x + 2 * (c3 + 2), y, c3, rh }, [this, t]() { e_.track(t).p.fader_db = 0.0f; e_.touch(); });
        y += rh + gap;
        Track *pt = &tr;
        add("pan.l." + s, "◀", Kind::Button, { x, y, cw / 2 - 1, rh }, [this, pt]() { bump(pt->p.pan, -0.1f, -1.0f, 1.0f); e_.touch(); });
        add("pan.r." + s, "▶", Kind::Button, { x + cw / 2 + 1, y, cw / 2 - 1, rh }, [this, pt]() { bump(pt->p.pan, 0.1f, -1.0f, 1.0f); e_.touch(); });
        const float fb = h_ - 36 - rh;
        add("fader.down." + s, "−", Kind::Button, { x, fb, cw / 2 - 1, rh }, [this, pt]() {
            const float v = pt->p.fader_db.load();
            pt->p.fader_db = v <= -60.0f ? -120.0f : std::max(-120.0f, v - 1.0f);
            e_.touch();
        });
        add("fader.up." + s, "+", Kind::Button, { x + cw / 2 + 1, fb, cw / 2 - 1, rh }, [this, pt]() {
            const float v = pt->p.fader_db.load();
            pt->p.fader_db = v <= -120.0f ? -60.0f : std::min(12.0f, v + 1.0f);
            e_.touch();
        });
    }

    /* ---------------- side panel: master + selected track detail ---------------- */
    const float px = w_ - 232, pw = 220;
    float y = 128;
    add("master.down", "−", Kind::Button, { px, y, 50, 22 }, [this]() { bump(e_.master_db, -1.0f, -60.0f, 12.0f); e_.touch(); });
    add("master.zero", "0 dB", Kind::Button, { px + 54, y, 54, 22 }, [this]() { e_.master_db = 0.0f; e_.touch(); });
    add("master.up", "+", Kind::Button, { px + 112, y, 50, 22 }, [this]() { bump(e_.master_db, 1.0f, -60.0f, 12.0f); e_.touch(); });
    add("master.mute", "MUTE", Kind::Toggle, { px + 166, y, 54, 22 }, [this]() { e_.master_mute = !e_.master_mute.load(); e_.touch(); },
        [this]() { return e_.master_mute.load(); });
    y = 250;
    struct Row { const char *id; const char *label; std::atomic<float> dsp::StripParams::*field; float step, lo, hi; };
    static const Row rows[] = {
        { "trim", "Trim dB", &dsp::StripParams::trim_db, 1.0f, -24.0f, 24.0f },
        { "gatethr", "Gate thr dB", &dsp::StripParams::gate_thresh_db, 2.0f, -90.0f, 0.0f },
        { "eqlow", "EQ low 100 Hz", &dsp::StripParams::eq_low_db, 1.0f, -15.0f, 15.0f },
        { "eqmid", "EQ mid dB", &dsp::StripParams::eq_mid_db, 1.0f, -15.0f, 15.0f },
        { "eqfreq", "EQ mid Hz", &dsp::StripParams::eq_mid_hz, 0.0f, 100.0f, 10000.0f },
        { "eqhigh", "EQ high 8 kHz", &dsp::StripParams::eq_high_db, 1.0f, -15.0f, 15.0f },
        { "compthr", "Comp thr dB", &dsp::StripParams::comp_thresh_db, 2.0f, -60.0f, 0.0f },
        { "compratio", "Comp ratio", &dsp::StripParams::comp_ratio, 1.0f, 1.0f, 20.0f },
        { "compmk", "Comp makeup dB", &dsp::StripParams::comp_makeup_db, 1.0f, 0.0f, 24.0f },
        { "limceil", "Limiter ceiling", &dsp::StripParams::lim_ceiling_db, 0.5f, -12.0f, 0.0f },
    };
    for (const Row &r : rows) {
        const Row *pr = &r;
        add(std::string("dsp.") + r.id + ".minus", "−", Kind::Button, { px + 130, y, 40, 22 }, [this, pr]() {
            std::atomic<float> &a = e_.track(sel_).p.*(pr->field);
            if (pr->step == 0.0f) a.store(std::max(pr->lo, std::round(a.load() / 1.25f)));
            else bump(a, -pr->step, pr->lo, pr->hi);
            e_.touch();
        });
        add(std::string("dsp.") + r.id + ".plus", "+", Kind::Button, { px + 174, y, 40, 22 }, [this, pr]() {
            std::atomic<float> &a = e_.track(sel_).p.*(pr->field);
            if (pr->step == 0.0f) a.store(std::min(pr->hi, std::round(a.load() * 1.25f)));
            else bump(a, pr->step, pr->lo, pr->hi);
            e_.touch();
        });
        y += 26;
    }
    add("dsp.reset", "RESET STRIP (UNITY)", Kind::Button, { px, y + 4, pw, 24 }, [this]() { e_.track(sel_).p.reset(); e_.update_routing(); e_.touch(); });
}

bool DawUi::click(float x, float y) {
    for (auto it = controls_.rbegin(); it != controls_.rend(); ++it) {
        if (it->rect.contains(x, y)) {
            if (it->kind != Kind::Field) focus_.clear();
            it->action();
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
    o << studio_opens_ << '|' << e_.node_running() << '|' << ec.rec_dir << '|' << ec.rec_bits << '|' << e_.status().position << '|' << bank_ << '|' << sel_ << '|' << focus_ << '|' << node_mode_ << '|' << peer_text_ << '|'
      << session_.sample_rate << '|' << session_.block << '|' << static_cast<int>(session_.clock) << '|' << session_.device << '|' << e_.running()
      << '|' << static_cast<int>(e_.transport()) << '|' << e_.master_db.load() << e_.master_mute.load();
    for (uint32_t t = 0; t < kMaxTracks; ++t) {
        const Track &q = e_.track(t);
        o << '#' << int(q.in_kind.load()) << ',' << q.in_ch.load() << ',' << int(q.out_kind.load()) << ',' << q.out_ch.load() << ',' << q.arm.load()
          << q.p.mute.load() << q.p.solo.load() << q.p.phase.load() << q.p.gate_on.load() << q.p.eq_on.load() << q.p.comp_on.load() << q.p.lim_on.load()
          << ',' << q.p.fader_db.load() << ',' << q.p.pan.load() << ',' << q.p.trim_db.load() << ',' << q.p.gate_thresh_db.load() << ',' << q.p.eq_low_db.load()
          << ',' << q.p.eq_mid_db.load() << ',' << q.p.eq_mid_hz.load() << ',' << q.p.eq_high_db.load() << ',' << q.p.comp_thresh_db.load() << ','
          << q.p.comp_ratio.load() << ',' << q.p.comp_makeup_db.load() << ',' << q.p.lim_ceiling_db.load() << ',' << q.has_clip.load();
    }
    return o.str();
}

void DawUi::tick() {
    st_ = e_.status();
    for (uint32_t t = 0; t < kMaxTracks; ++t) {
        const float pk = e_.track(t).meter.take_peak();
        meters_[t] = std::max(pk, meters_[t] * 0.86f); /* ~20 dB/s fall-back at 60 FPS */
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
    if (on) {
        bg = kAccent;
        if (k.id.rfind("arm.", 0) == 0 || k.id == "transport.record") bg = kRed;
        else if (k.id.rfind("mute.", 0) == 0 || k.id == "master.mute") bg = kAmber;
        else if (k.id.rfind("solo.", 0) == 0) bg = Color{ 0.85f, 0.78f, 0.20f, 1.f };
        else if (k.id == "transport.play" || k.id == "engine.power" || k.id == "cl.node") bg = kGreen;
        fg = Color{ 0.05f, 0.05f, 0.06f, 1.f };
    }
    if (k.kind == Kind::Field) {
        c.fill(k.rect, kMeterBg);
        c.stroke(k.rect, focus_ == k.id ? kAccent : kLine);
        const std::string &txt = peer_text_;
        c.text(k.rect, txt.empty() ? k.label : txt + (focus_ == k.id ? "|" : ""), Font::Mono, txt.empty() ? kDim : kText);
        return;
    }
    c.fill(k.rect, bg);
    c.stroke(k.rect, kLine);
    std::string label = k.label;
    if (k.id.rfind("in.kind.", 0) == 0) label = in_label(e_.track(static_cast<uint32_t>(std::stoul(k.id.substr(8)))));
    if (k.id.rfind("out.kind.", 0) == 0) label = out_label(e_.track(static_cast<uint32_t>(std::stoul(k.id.substr(9)))));
    if (k.id == "device.next") label = session_.device.empty() ? "Device: default" : session_.device;
    c.text(k.rect, label, k.rect.h < 21 ? Font::Small : Font::Normal, fg, Align::Center);
}

void DawUi::draw_transport(Canvas &c) {
    c.fill({ 0, 0, w_, 64 }, kPanel);
    c.line(0, 64, w_, 64, kLine);
    c.text({ 214, 12, 162, 22 }, tstr(st_.position, st_.sample_rate != 0u ? st_.sample_rate : session_.sample_rate), Font::Big, kText);
    const char *ts = st_.transport == TransportState::Recording ? "RECORDING" : (st_.transport == TransportState::Playing ? "PLAYING" : "STOPPED");
    c.text({ 214, 36, 162, 16 }, std::string(ts) + (st_.running ? "" : " · engine off"), Font::Small,
           st_.transport == TransportState::Recording ? kRed : kDim);
    c.text({ 646, 12, 54, 40 }, std::to_string(session_.block), Font::Mono, kText, Align::Center);
    /* CrossLink Link Pill */
    const Rect pill{ 890, 10, w_ - 240 - 900, 44 };
    const Color pc = st_.cl_open ? pill_color(st_.link.engine_state) : kDim;
    c.fill(pill, kMeterBg);
    c.fill({ pill.x, pill.y, 8, pill.h }, pc);
    c.stroke(pill, pc, 1.5f);
    c.text({ pill.x + 14, pill.y + 2, pill.w - 18, 20 }, std::string("CrossLink  ") + link_state_label(st_.cl_open ? st_.link.engine_state : CL_LINK_OFFLINE), Font::Bold, pc);
    std::string sub = pill_text();
    const size_t k = sub.find("  ·  ");
    sub = k == std::string::npos ? std::string("slot ") + st_.cl_slot : sub.substr(k + 5);
    c.text({ pill.x + 14, pill.y + 22, pill.w - 18, 18 }, sub, Font::Mono, kText);
}

void DawUi::draw_strips(Canvas &c) {
    c.text({ 44, 100, 104, 22 }, "Tracks " + std::to_string(bank_ * 16u + 1u) + "–" + std::to_string(bank_ * 16u + 16u), Font::Bold, kText, Align::Center);
    c.text({ 462, 70, 96, 24 }, "1:1 CL IN→TRK", Font::Small, kDim, Align::Right);
    c.text({ 726, 70, 102, 24 }, "1:1 TRK→CL OUT", Font::Small, kDim, Align::Right);
    const float sx0 = 12, sy0 = 128, sw = (w_ - 252 - sx0) / 16.0f;
    for (uint32_t k = 0; k < 16u; ++k) {
        const uint32_t t = bank_ * 16u + k;
        const Track &q = e_.track(t);
        const float x = sx0 + k * sw, cw = sw - 4;
        c.fill({ x - 1, sy0 - 2, cw + 2, h_ - 36 - sy0 + 2 }, sel_ == t ? Color{ 0.13f, 0.17f, 0.22f, 1.f } : kPanel);
        std::string cn = e_.clip_name(t);
        c.text({ x, sy0 + 22, cw, 14 }, cn.empty() ? (q.arm.load() ? "armed" : "") : cn, Font::Small, q.has_clip.load() ? kAccent : kRed);
        /* meter + fader value */
        const float my = sy0 + 9 * 22 + 14, mh = h_ - 36 - 22 - my - 40;
        const Rect mr{ x + cw * 0.5f - 6, my, 12, mh };
        c.fill(mr, kMeterBg);
        const float lv = meter_pos(meters_[t]);
        const float db = gain_to_db(meters_[t]);
        c.fill({ mr.x, mr.y + mr.h * (1 - lv), mr.w, mr.h * lv }, db > -1.0f ? kRed : (db > -12.0f ? kAmber : kGreen));
        const float fdb = q.p.fader_db.load();
        c.text({ x, my + mh + 2, cw, 16 }, fdb <= -120.0f ? "-inf" : f1("%+.1f dB", fdb), Font::Mono, kText, Align::Center);
        const bool unity = q.p.unity() && static_cast<OutKind>(q.out_kind.load()) != OutKind::Master;
        const float gr = q.gr_db.load();
        c.text({ x, my + mh + 18, cw, 16 }, unity ? "UNITY 24" : (gr < -0.5f ? f1("GR %.1f", gr) : f1("pan %+.1f", q.p.pan.load())), Font::Small, unity ? kGreen : kDim,
               Align::Center);
    }
}

void DawUi::draw_side(Canvas &c) {
    const float px = w_ - 232, pw = 220;
    c.fill({ px - 6, 100, pw + 12, h_ - 136 }, kPanel);
    c.text({ px, 102, pw, 22 }, "MASTER " + f1("%+.1f dB", e_.master_db.load()), Font::Bold, kText);
    for (int i = 0; i < 2; ++i) {
        const Rect mr{ px + i * 112.f, 156, 108, 10 };
        c.fill(mr, kMeterBg);
        c.fill({ mr.x, mr.y, mr.w * meter_pos(master_m_[i]), mr.h }, kGreen);
    }
    const Track &q = e_.track(sel_);
    c.text({ px, 176, pw, 20 }, "TRACK " + std::to_string(sel_ + 1u) + "  " + in_label(q) + "  " + out_label(q), Font::Bold, kText);
    c.text({ px, 196, pw, 18 }, std::string("Unity Direct: ") + (q.p.unity() && static_cast<OutKind>(q.out_kind.load()) != OutKind::Master ? "yes (24-bit copy)" : "no"),
           Font::Small, kDim);
    c.text({ px, 214, pw, 18 }, f1("Gain reduction %.1f dB", q.gr_db.load()), Font::Small, kDim);
    const float vals[] = { q.p.trim_db.load(), q.p.gate_thresh_db.load(), q.p.eq_low_db.load(), q.p.eq_mid_db.load(), q.p.eq_mid_hz.load(),
                           q.p.eq_high_db.load(), q.p.comp_thresh_db.load(), q.p.comp_ratio.load(), q.p.comp_makeup_db.load(), q.p.lim_ceiling_db.load() };
    const char *names[] = { "Trim dB", "Gate thr dB", "EQ low 100 Hz", "EQ mid dB", "EQ mid Hz", "EQ high 8 kHz", "Comp thr dB", "Comp ratio", "Comp makeup dB", "Limiter ceiling" };
    for (int i = 0; i < 10; ++i) {
        c.text({ px, 250 + i * 26.f, 86, 22 }, names[i], Font::Small, kDim);
        c.text({ px + 84, 250 + i * 26.f, 44, 22 }, f1(i == 4 ? "%.0f" : "%.1f", vals[i]), Font::Mono, kText, Align::Right);
    }
}

void DawUi::draw(Canvas &c) {
    c.fill({ 0, 0, w_, h_ }, kBg);
    draw_transport(c);
    draw_strips(c);
    draw_side(c);
    for (const auto &k : controls_) draw_control(c, k);
    /* status bar */
    c.fill({ 0, h_ - 28, w_, 28 }, kPanel);
    char b[400];
    std::snprintf(b, sizeof(b), "%s  ·  %u Hz / %u  ·  DSP %.0f%%  ·  CPU %.1f%%  ·  RAM %.1f MB  ·  disk xruns %llu  ·  rec overruns %llu  ·  dev xruns %llu  ·  clips %u  ·  armed %u",
                  st_.running ? st_.device.c_str() : "engine off", st_.sample_rate, st_.block, st_.dsp_load_pct, st_.cpu_pct, st_.ram_mb,
                  static_cast<unsigned long long>(st_.disk_underruns), static_cast<unsigned long long>(st_.rec_overruns),
                  static_cast<unsigned long long>(st_.device_xruns), st_.clips, st_.armed);
    c.text({ 10, h_ - 28, w_ * 0.62f, 28 }, b, Font::Small, kDim);
    const std::string right = !toast_.empty() ? toast_ : st_.message;
    c.text({ w_ * 0.62f, h_ - 28, w_ * 0.38f - 10, 28 }, right, Font::Small, kAmber, Align::Right);
}

} /* namespace daw::ui */
