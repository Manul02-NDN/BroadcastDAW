/*
 * test_daw_ui_all_controls_bound — presses every control of the BroadcastDAW 4.1 window through the same click path as
 * a mouse (hit-test at the control's centre) across all 7 views (8 x 32 channel banks, Overview 256, 16 DCA Spill
 * views, 8 Stems, 16 Aux/IEM, 8 Mix-Minus, and Masters) and requires that each press changes the engine / view state
 * (fingerprint without change counters). A control that changes nothing is "dead"; the test requires dead == 0.
 *
 * Also verifies the ON AIR broadcast lock in a dedicated phase: while ON AIR is engaged, VSC toggles, 1-Click patches,
 * channel reset, engine power-off and window close are refused, and Solo-In-Place does not mute non-soloed channels on
 * PGM; ON AIR is then released before sweeping all remaining controls.
 */
#include "alloc_hook.hpp"
#include "disk/wav.hpp"
#include "ui/daw_ui.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace daw;
namespace fs = std::filesystem;

namespace {
class NullCanvas : public ui::Canvas {
public:
    uint64_t ops = 0;
    void fill(const ui::Rect &, ui::Color) override { ++ops; }
    void stroke(const ui::Rect &, ui::Color, float) override { ++ops; }
    void line(float, float, float, float, ui::Color, float) override { ++ops; }
    void text(const ui::Rect &, const std::string &, ui::Font, ui::Color, ui::Align) override { ++ops; }
};

bool is_nav_or_special(const std::string &id) {
    return id == "onair" || id == "bank.next" || id == "bank.prev" || id.rfind("view.", 0) == 0 ||
           id.rfind("insp.mode.", 0) == 0 || id.rfind("insp.band.", 0) == 0 || id.rfind("mast.feed.", 0) == 0;
}

std::string counterpart(const std::string &id, const ui::DawUi &u) {
    static const std::map<std::string, std::string> fixed = {
        { "clock.pure", "clock.hybrid" }, { "clock.hybrid", "clock.pure" },
        { "rate.48", "rate.96" }, { "rate.96", "rate.48" },
        { "rec.24", "rec.32" }, { "rec.32", "rec.24" },
        { "rec.poly", "rec.mono" }, { "rec.mono", "rec.poly" },
        { "preroll.minus", "preroll.plus" }, { "preroll.plus", "preroll.minus" },
        { "files.mirror", "files.mirror.off" }, { "files.mirror.off", "files.mirror" },
        { "vsc.live", "vsc.virtual" }, { "vsc.virtual", "vsc.live" },
        { "cl.mode.TX", "cl.mode.RX" }, { "cl.mode.RX", "cl.mode.DUP" }, { "cl.mode.DUP", "cl.mode.TX" },
        { "cl.peer", "cl.mode.RX" },
        { "master.zero", "master.down" }, { "master.up", "master.down" }, { "master.down", "master.up" },
        { "dca.zero", "dca.minus" }, { "dca.plus", "dca.minus" }, { "dca.minus", "dca.plus" },
        { "dsp.reset", "dsp.trim.plus" },
        { "transport.stop", "transport.play" }, { "transport.rtz", "transport.play" },
        { "patch.reset", "patch.in.8" },
        { "files.clear", "files.import" }, { "files.import", "files.clear" }, { "files.loadrec", "files.clear" },
        { "files.recdir", "files.recdir" },
        { "block.minus", "block.plus" }, { "block.plus", "block.minus" },
        { "auxsel.minus", "auxsel.plus" }, { "auxsel.plus", "auxsel.minus" },
        { "insp.mode.ch", "insp.mode.bus" }, { "insp.mode.bus", "insp.mode.ch" },
        { "insp.paste", "insp.preset.1" },
        { "insp.eq.clearfb", "insp.eq.killfb" },
        { "insp.preset.0", "insp.preset.1" }, { "insp.preset.1", "insp.preset.0" },
        { "insp.preset.2", "insp.preset.0" }, { "insp.preset.3", "insp.preset.0" },
        { "insp.preset.4", "insp.preset.0" }, { "insp.preset.5", "insp.preset.0" },
        { "mast.feed.pgm", "mast.feed.clean" }, { "mast.feed.clean", "mast.feed.pgm" },
        { "mast.preset.0", "mast.preset.1" }, { "mast.preset.1", "mast.preset.0" },
        { "mast.preset.2", "mast.preset.0" }, { "mast.preset.3", "mast.preset.0" },
        { "mast.av.zero", "mast.av.dly.plus" },
    };
    if (auto it = fixed.find(id); it != fixed.end()) return it->second;
    if (id.rfind("insp.band.", 0) == 0) {
        const uint32_t b = static_cast<uint32_t>(std::stoul(id.substr(10)));
        return "insp.band." + std::to_string((b + 1u) % dsp::kEqBands);
    }
    if (id == "cue.clear") {
        for (const auto &c : u.controls())
            if (c.id.rfind("pfl.", 0) == 0 || c.id.rfind("bpfl.", 0) == 0) return c.id;
        return std::string();
    }
    if (id.rfind("patch.", 0) == 0) return "patch.reset";
    if (id.rfind("blevel.zero.", 0) == 0) return "blevel.minus." + id.substr(12);
    if (id.rfind("fader.zero.", 0) == 0) return "fader.down." + id.substr(11);
    auto swap_suffix = [&](const char *a, const char *b) -> std::string {
        const size_t k = id.find(a);
        return k == std::string::npos ? std::string() : id.substr(0, k) + b + id.substr(k + std::strlen(a));
    };
    for (auto [a, b] : { std::pair{ ".minus", ".plus" }, std::pair{ ".plus", ".minus" },
                         std::pair{ "fader.up.", "fader.down." }, std::pair{ "fader.down.", "fader.up." },
                         std::pair{ "pan.l.", "pan.r." }, std::pair{ "pan.r.", "pan.l." } })
        if (std::string s = swap_suffix(a, b); !s.empty()) return s;
    if (id.rfind("sel.", 0) == 0) {
        const uint32_t t = static_cast<uint32_t>(std::stoul(id.substr(4)));
        for (uint32_t vt : u.visible_tracks())
            if (vt != t) return "sel." + std::to_string(vt);
    }
    if (id.rfind("ov.", 0) == 0) {
        const uint32_t t = static_cast<uint32_t>(std::stoul(id.substr(3)));
        return "ov." + std::to_string((t + 1u) % kMaxTracks);
    }
    return std::string();
}
} /* namespace */

int main() {
    const fs::path dir = fs::temp_directory_path() / ("daw_ui_test_" + std::to_string(static_cast<long long>(mono_ns() % 1000000007LL)));
    const fs::path clips = dir / "clips", rec_a = dir / "rec_a", rec_b = dir / "rec_b", mir_a = dir / "mir_a", mir_b = dir / "mir_b";
    for (const auto &p : { clips, rec_a, rec_b, mir_a, mir_b }) fs::create_directories(p);
    std::vector<int32_t> v(4800, 1000);
    for (uint32_t t = 0; t < 4u; ++t) {
        char nm[32];
        std::snprintf(nm, sizeof(nm), "track_%03u.wav", t + 1u);
        disk::WavWriter w;
        w.open((clips / nm).string(), 48000u, 24u);
        w.write(v.data(), static_cast<uint32_t>(v.size()));
        w.close();
    }

    Engine e;
    ui::DawUi u(e);
    u.session().cl_slot = "DAW_UiTest";
    u.session().clock = ClockMode::PureEngine;
    int pick_rec = 0, pick_mir = 0;
    u.set_folder_picker([&](const char *title) -> std::string {
        const std::string t = title;
        if (t.find("track_001") != std::string::npos) return clips.string();
        if (t.find("mirror") != std::string::npos) return (++pick_mir % 2 == 0 ? mir_a : mir_b).string();
        return (++pick_rec % 2 == 0 ? rec_a : rec_b).string();
    });
    uint32_t studio = 0;
    u.set_studio_opener([&](std::string &) { ++studio; return true; });
    u.layout(1600, 940);
    const char *node = std::getenv("CROSSLINK_NODE");
    const bool have_node = node != nullptr && fs::exists(node);

    /* Start engine and seed a short Poly-WAV recording so LOAD LAST REC has a real file to load */
    {
        std::string er;
        if (!e.start(u.session(), er)) { std::printf("FAIL engine start: %s\n", er.c_str()); return 1; }
        e.set_record_dir(rec_a.string());
        e.set_preroll_sec(0.0);
        e.track(0).arm = true;
        e.record();
        for (int i = 0; i < 400 && e.transport() != TransportState::Recording; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        e.stop_transport();
        for (int i = 0; i < 400 && e.transport() != TransportState::Stopped; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        e.set_preroll_sec(15.0);
        e.reset_tracks();
        if (e.last_recording().empty()) { std::printf("FAIL seed recording empty\n"); return 1; }
    }

    u.press("cl.peer");
    u.key_text("127.0.0.1:50217");
    u.key_enter();

    std::set<std::string> pressed, dead, skipped;
    uint64_t presses = 0;
    NullCanvas cv;
    bool onair_ok = true;

    /* ---------------- Phase 1: Dedicated ON AIR Lock & Solo Isolation Check ---------------- */
    {
        const std::string fp0 = u.fingerprint(false);
        u.press("onair");
        ++presses;
        u.tick();
        if (!e.on_air() || u.fingerprint(false) == fp0) { dead.insert("onair"); onair_ok = false; }
        pressed.insert("onair");

        /* Destructive controls must be refused while ON AIR */
        u.press("vsc.virtual"); ++presses;
        onair_ok &= (e.vsc_count() == 0u);
        u.press("vsc.0"); ++presses;
        onair_ok &= (!e.route(0).vsc);
        u.press("patch.in.8"); ++presses;
        onair_ok &= (e.route(0).in_kind == 0u);
        e.track(0).p.fader_db = -3.0f;
        u.press("patch.reset"); ++presses;
        onair_ok &= (e.track(0).p.fader_db.load() == -3.0f);
        e.track(0).p.fader_db = 0.0f;
        u.press("engine.power"); ++presses;
        onair_ok &= e.running();
        const std::string fp_close = u.fingerprint(false);
        onair_ok &= (!u.request_close() && u.fingerprint(false) != fp_close);

        /* Solo while ON AIR must not mute other channels on PGM; verify via Manual block */
        {
            Engine em;
            SessionConfig cm;
            cm.clock = ClockMode::Manual;
            cm.crosslink = false;
            cm.sample_rate = 48000u;
            cm.block = 256u;
            std::string er;
            em.start(cm, er);
            em.set_input(0, InKind::Hw, 0);
            em.set_input(1, InKind::Hw, 1);
            em.set_pgm(0, true);
            em.set_pgm(1, true);
            em.set_bus_dest(kBusCue, Dest{ static_cast<uint8_t>(DestKind::Hw), 2u });
            std::vector<int32_t> in0(256, 2000000), in1(256, 1000000), o0(256), o1(256), o2(256), o3(256);
            const int32_t *ins[2] = { in0.data(), in1.data() };
            int32_t *outs[4] = { o0.data(), o1.data(), o2.data(), o3.data() };
            em.set_on_air(true);
            em.process(ins, 2, outs, 4, 256, 0);
            const std::vector<int32_t> ref_pgm_l = o0;
            em.track(1).p.solo = true;
            em.track(1).pfl = true;
            em.process(ins, 2, outs, 4, 256, 0);
            onair_ok &= (o0 == ref_pgm_l && std::abs(o2[100]) > 500000);
            em.stop();
        }

        /* Release ON AIR before sweeping all controls */
        u.press("onair");
        ++presses;
        u.tick();
        onair_ok &= (!e.on_air());
        if (!onair_ok) std::printf("FAIL ON AIR lock verification\n");
    }

    auto is_async = [](const std::string &id) {
        return id.rfind("transport.", 0) == 0 || id.rfind("engine.", 0) == 0 || id.rfind("cl.node", 0) == 0 || id.rfind("files.", 0) == 0 ||
               id.rfind("clock.", 0) == 0 || id.rfind("rate.", 0) == 0 || id.rfind("block.", 0) == 0 || id == "device.next";
    };
    std::string cur;
    auto settle = [&]() {
        const int n = is_async(cur) ? 40 : 1;
        for (int i = 0; i < n; ++i) {
            if (n > 1) std::this_thread::sleep_for(std::chrono::milliseconds(3));
        }
        u.tick();
    };
    auto quiesce = [&]() {
        if (e.transport() != TransportState::Stopped) {
            e.stop_transport();
            for (int i = 0; i < 500 && e.transport() != TransportState::Stopped; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        settle();
    };

    auto test_control = [&](const std::string &id, const std::string &key_override = std::string()) {
        const std::string key = key_override.empty() ? id : key_override;
        if (pressed.count(key)) return;
        if (id == "cl.node" && !have_node) { skipped.insert(key); return; }
        if (id == "clock.hybrid" && e.running()) e.stop();
        cur = id;
        quiesce();
        std::string before = u.fingerprint(false);
        u.press(id);
        ++presses;
        settle();
        std::string after = u.fingerprint(false);
        if (before == after) {
            const std::string cp = counterpart(id, u);
            if (!cp.empty()) {
                if (cp == "clock.hybrid") e.stop();
                u.press(cp);
                ++presses;
                cur = is_async(cp) ? cp : id;
                settle();
                if (id != "transport.stop") quiesce();
                cur = id;
                before = u.fingerprint(false);
                u.press(id);
                ++presses;
                settle();
                after = u.fingerprint(false);
            }
        }
        if (before == after) dead.insert(key);
        pressed.insert(key);
        if (pressed.size() % 64u == 0u) u.draw(cv);
        if (id == "cl.node" && e.node_running()) { u.press("cl.node"); settle(); }
        if (id == "clock.hybrid") u.press("clock.pure");
        if (id == "rate.96") { u.press("rate.48"); settle(); }
        if (!e.running() && id != "engine.power") { std::string er; e.start(u.session(), er); }
    };

    auto sweep_current_view = [&](const std::string &tag = std::string()) {
        std::vector<std::string> ids;
        for (const auto &c : u.controls())
            if (!is_nav_or_special(c.id)) ids.push_back(c.id);
        for (const auto &id : ids) {
            const bool per_view = !tag.empty() && (id.rfind("dca.", 0) == 0 && id.find('.', 4) == std::string::npos);
            test_control(id, per_view ? (id + "@" + tag) : std::string());
        }
    };

    /* ---------------- Phase 2: All 8 Channel Banks (8 x 32 = 256 strips) ---------------- */
    for (uint32_t b = 0; b < ui::kBanks; ++b) {
        sweep_current_view();
        const uint32_t b0 = u.bank();
        const std::string fp0 = u.fingerprint(false);
        u.press("bank.next");
        ++presses;
        if (u.bank() == b0 || u.fingerprint(false) == fp0) dead.insert("bank.next");
        pressed.insert("bank.next");
    }
    {
        const uint32_t b0 = u.bank();
        u.press("bank.prev");
        ++presses;
        if (u.bank() == b0) dead.insert("bank.prev");
        pressed.insert("bank.prev");
    }

    /* ---------------- Phase 3: Overview 256 ---------------- */
    {
        const std::string fp0 = u.fingerprint(false);
        u.press("view.overview");
        ++presses;
        if (u.view() != ui::View::Overview || u.fingerprint(false) == fp0) dead.insert("view.overview");
        pressed.insert("view.overview");
        sweep_current_view();
        u.draw(cv);
    }

    /* ---------------- Phase 4: All 16 DCA Spill Views ---------------- */
    for (uint32_t d = 0; d < kDca; ++d) {
        e.track(d * 2u).dca = static_cast<uint16_t>(1u << d);
        e.track(d * 2u + 1u).dca = static_cast<uint16_t>(1u << d);
    }
    for (uint32_t d = 0; d < kDca; ++d) {
        const std::string vid = "view.dca." + std::to_string(d + 1u);
        const std::string fp0 = u.fingerprint(false);
        u.press(vid);
        ++presses;
        if (u.view() != ui::View::Dca || u.dca_view() != d || u.fingerprint(false) == fp0) dead.insert(vid);
        pressed.insert(vid);
        sweep_current_view(std::to_string(d + 1u));
        u.draw(cv);
    }

    /* ---------------- Phase 5: Stems, Aux/IEM, Mix-Minus, Masters, DSP Rack, Automix/Duck, and back to Bank ---------------- */
    for (auto [vid, vw] : { std::pair{ "view.stems", ui::View::Stems },
                            std::pair{ "view.aux", ui::View::Aux },
                            std::pair{ "view.mm", ui::View::MixMinus },
                            std::pair{ "view.masters", ui::View::Masters } }) {
        const std::string fp0 = u.fingerprint(false);
        u.press(vid);
        ++presses;
        if (u.view() != vw || u.fingerprint(false) == fp0) dead.insert(vid);
        pressed.insert(vid);
        sweep_current_view();
        u.draw(cv);
    }

    /* Phase 6: Channel & Bus DSP Inspector (Channel mode + all 8 EQ bands + interactive EQ graph + Bus Glue mode) */
    {
        const std::string fp0 = u.fingerprint(false);
        u.press("view.dsp");
        ++presses;
        if (u.view() != ui::View::Dsp || u.fingerprint(false) == fp0) dead.insert("view.dsp");
        pressed.insert("view.dsp");

        /* Sweep Channel DSP controls and all 8 EQ band tabs */
        sweep_current_view();
        for (uint32_t b = 0; b < dsp::kEqBands; ++b) {
            test_control("insp.band." + std::to_string(b));
        }
        /* Test direct mouse click on interactive 8-Band EQ graph canvas */
        {
            const std::string g0 = u.fingerprint(false);
            const bool hit = u.click(220.0f, 220.0f);
            ++presses;
            if (!hit || u.fingerprint(false) == g0) dead.insert("eq_graph.canvas_click");
            pressed.insert("eq_graph.canvas_click");
        }
        u.draw(cv);

        /* Switch to Bus Glue mode (test PGM Master + Stem 1 Bus Glue including Stem Smart Duck controls) */
        test_control("insp.mode.bus");
        sweep_current_view("bus_pgm");
        u.draw(cv);
        /* Advance to Stem 1 (dsp_bus_idx_ = 2) so bglue.duck.on / bglue.duck.bus are also built and verified */
        u.press("insp.next"); ++presses;
        u.press("insp.next"); ++presses;
        sweep_current_view("bus_stem1");
        u.draw(cv);
        test_control("insp.mode.ch");
    }

    /* Phase 7: Automix & Ducking Matrix View */
    {
        const std::string fp0 = u.fingerprint(false);
        u.press("view.automix");
        ++presses;
        if (u.view() != ui::View::Automix || u.fingerprint(false) == fp0) dead.insert("view.automix");
        pressed.insert("view.automix");
        sweep_current_view();
        u.draw(cv);
    }

    /* Phase 8: Mastering, EBU R128, 4-Band Finalizer, 4x Spatial FX & ChronoAnchor A/V Sync View */
    {
        const std::string fp0 = u.fingerprint(false);
        u.press("view.mastering");
        ++presses;
        if (u.view() != ui::View::Mastering || u.fingerprint(false) == fp0) dead.insert("view.mastering");
        pressed.insert("view.mastering");
        sweep_current_view();
        u.draw(cv);

        /* Switch to Clean Feed (M&E) mastering sub-mode and verify Clean Feed Finalizer controls too */
        test_control("mast.feed.clean");
        sweep_current_view("clean_feed");
        u.draw(cv);
        test_control("mast.feed.pgm");
    }

    {
        const std::string fp0 = u.fingerprint(false);
        u.press("view.bank");
        ++presses;
        if (u.view() != ui::View::Bank || u.fingerprint(false) == fp0) dead.insert("view.bank");
        pressed.insert("view.bank");
    }

    u.draw(cv);
    std::printf("controls pressed %zu (presses %llu) dead %zu skipped %zu draw ops %llu studio opens %u onair_lock=%d node %s\n",
                pressed.size(), static_cast<unsigned long long>(presses), dead.size(), skipped.size(),
                static_cast<unsigned long long>(cv.ops), studio, onair_ok ? 1 : 0, have_node ? node : "(not set)");
    for (const auto &d : dead) std::printf("DEAD %s\n", d.c_str());
    for (const auto &s : skipped) std::printf("SKIPPED %s (set CROSSLINK_NODE)\n", s.c_str());
    e.stop_node();
    e.stop();
    std::error_code ec;
    fs::remove_all(dir, ec);
    const bool ok = onair_ok && dead.empty() && pressed.size() >= 6500u && studio > 0u;
    std::printf("test_daw_ui_all_controls_bound: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
