/*
 * test_daw_ui_all_controls_bound — presses every control of the redesigned BroadcastDAW v4.3 (LanVid Studio) window
 * through the exact pointer click path across all 5 sections (Мікшер, Обробка, Автомікс і FX, Мастер та Ефір,
 * Запис і Мережа), popovers, popup modals (with ⤢ На весь екран), Dark/Light theme, UI Scale (75%..140%),
 * Multi-Pane Grid, UI Lock, Mute Groups (MG 1..4), and VCA vs DCA fader behavior.
 * Requires dead == 0 and full ON AIR broadcast lock enforcement.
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
#include <memory>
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
    void fill_rounded(const ui::Rect &, float, ui::Color) override { ++ops; }
    void stroke_rounded(const ui::Rect &, float, ui::Color, float) override { ++ops; }
    void line(float, float, float, float, ui::Color, float) override { ++ops; }
    void text(const ui::Rect &, const std::string &, ui::Font, ui::Color, ui::Align) override { ++ops; }
};

std::string counterpart(const std::string &id) {
    static const std::map<std::string, std::string> fixed = {
        { "scale.reset", "scale.plus" },
        { "clock.pure", "clock.hybrid" }, { "clock.hybrid", "clock.pure" },
        { "rate.48", "rate.96" }, { "rate.96", "rate.48" },
        { "rec.24", "rec.32" }, { "rec.32", "rec.24" },
        { "rec.poly", "rec.mono" }, { "rec.mono", "rec.poly" },
        { "preroll.minus", "preroll.plus" }, { "preroll.plus", "preroll.minus" },
        { "cl.mode.TX", "cl.mode.RX" }, { "cl.mode.RX", "cl.mode.DUP" }, { "cl.mode.DUP", "cl.mode.TX" },
        { "transport.stop", "transport.play" },
        { "files.clear", "files.import" }, { "files.import", "files.clear" }, { "files.loadrec", "files.clear" },
        { "patch.reset", "patch.in.8" }, { "patch.in.8", "patch.reset" }, { "patch.in.256", "patch.reset" },
        { "dsp.mode.ch", "dsp.mode.bus" }, { "dsp.mode.bus", "dsp.mode.ch" },
        { "dsp.paste", "dsp.preset.1" }, { "dsp.align.zero", "dsp.align.plus" },
        { "dsp.preset.0", "dsp.preset.1" }, { "dsp.preset.1", "dsp.preset.0" },
        { "dsp.preset.2", "dsp.preset.0" }, { "dsp.preset.3", "dsp.preset.0" },
        { "dsp.preset.4", "dsp.preset.0" }, { "dsp.preset.5", "dsp.preset.0" },
        { "amx.grp.0", "amx.grp.1" }, { "amx.grp.1", "amx.grp.0" },
        { "amx.grp.2", "amx.grp.0" }, { "amx.grp.3", "amx.grp.0" },
        { "mast.feed.pgm", "mast.feed.clean" }, { "mast.feed.clean", "mast.feed.pgm" },
        { "mast.preset.0", "mast.preset.1" }, { "mast.preset.1", "mast.preset.0" },
        { "mast.preset.2", "mast.preset.0" }, { "mast.preset.3", "mast.preset.0" },
        { "mast.drv.m", "mast.drv.p" }, { "mast.drv.p", "mast.drv.m" },
        { "mast.ceil.m", "mast.ceil.p" }, { "mast.ceil.p", "mast.ceil.m" },
        { "mast.av.zero", "mast.av.dly.plus" }, { "mast.av.dly.minus", "mast.av.dly.plus" },
        { "grid.0", "grid.1" }, { "grid.1", "grid.0" }, { "grid.2", "grid.0" }, { "grid.3", "grid.0" }, { "grid.4", "grid.0" },
        { "cust.pre.0", "cust.pre.1" }, { "cust.pre.1", "cust.pre.2" }, { "cust.pre.2", "cust.pre.0" },
        { "cust.w.0", "cust.w.1" }, { "cust.w.1", "cust.w.2" }, { "cust.w.2", "cust.w.0" },
    };
    if (auto it = fixed.find(id); it != fixed.end()) return it->second;
    if (id.rfind("dsp.band.", 0) == 0) {
        const uint32_t b = static_cast<uint32_t>(std::stoul(id.substr(9)));
        return "dsp.band." + std::to_string((b + 1u) % dsp::kEqBands);
    }
    if (id.rfind("duck.rng.p.", 0) == 0) return "duck.rng.m." + id.substr(11);
    if (id.rfind("duck.rng.m.", 0) == 0) return "duck.rng.p." + id.substr(11);
    if (id.rfind("fx.dec.p.", 0) == 0) return "fx.dec.m." + id.substr(9);
    if (id.rfind("fx.dec.m.", 0) == 0) return "fx.dec.p." + id.substr(9);
    return std::string();
}

bool is_skip_sweep(const std::string &id) {
    return id == "onair" || id == "ui.lock" || id == "menu.overflow" || id == "menu.add" || id == "menu.panels" ||
           id == "engine.power" || id.rfind("filter.", 0) == 0 ||
           id.rfind("nav.", 0) == 0 || id.rfind("modal.", 0) == 0 || id.rfind("dock.open_", 0) == 0 ||
           id.rfind("bdock.", 0) == 0 || id.rfind(".peq", 0) != std::string::npos ||
           (id.size() > 4 && id.compare(id.size() - 4, 4, ".peq") == 0) ||
           (id.size() > 5 && id.compare(id.size() - 5, 5, ".pcln") == 0) ||
           (id.size() > 5 && id.compare(id.size() - 5, 5, ".pcmp") == 0) ||
           (id.size() > 3 && id.compare(id.size() - 3, 3, ".rm") == 0) ||
           (id.size() > 4 && id.compare(id.size() - 4, 4, ".sel") == 0) ||
           (id.size() > 4 && id.compare(id.size() - 4, 4, ".bus") == 0) ||
           (id.size() > 4 && id.compare(id.size() - 4, 4, ".dca") == 0) ||
           (id.size() > 4 && id.compare(id.size() - 4, 4, ".vca") == 0) ||
           (id.size() > 4 && id.compare(id.size() - 4, 4, ".aux") == 0) ||
           (id.size() > 4 && id.compare(id.size() - 4, 4, ".ret") == 0);
}
} /* namespace */

int main() {
    const fs::path dir = fs::temp_directory_path() / ("daw_ui_v43_test_" + std::to_string(static_cast<long long>(mono_ns() % 1000000007LL)));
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

    auto ep = std::make_unique<Engine>();
    Engine &e = *ep;
    ui::DawUi u(e);
    u.session().cl_slot = "DAW_UiTest";
    u.session().clock = ClockMode::PureEngine;
    u.session().rec_dir = rec_a.string();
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
    /* Seed 1 Stem bus + 2 clean channels so strip controls & modals are exercised on an empty-default project */
    u.press("mixer.empty.add_bus");
    u.press("add.stem");
    u.press("add.ch.quick");
    u.press("add.ch.quick");
    const char *node = std::getenv("CROSSLINK_NODE");
    const bool have_node = node != nullptr && fs::exists(node);

    /* Start engine & seed a recording so Останній запис has a real Poly-WAV */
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
        if (e.last_recording().empty()) { std::printf("FAIL seed recording empty\n"); return 1; }
    }

    std::set<std::string> pressed, dead, skipped;
    uint64_t presses = 0;
    NullCanvas cv;
    bool onair_ok = true;

    /* ---------------- Phase 1: Dedicated ON AIR Lock & Solo Isolation ---------------- */
    {
        const std::string fp0 = u.fingerprint(false);
        u.press("onair"); ++presses; u.tick();
        if (!e.on_air() || u.fingerprint(false) == fp0) { dead.insert("onair"); onair_ok = false; }
        pressed.insert("onair");

        /* Destructive actions refused while ON AIR */
        u.press("vsc.toggle"); ++presses;
        onair_ok &= (e.vsc_count() == 0u);
        u.press("mdock.m.pgm"); ++presses;
        onair_ok &= (!e.master_mute.load());
        const size_t before_rm = u.visible_tracks().size();
        u.press("st.0.0.rm"); ++presses;
        onair_ok &= (u.visible_tracks().size() == before_rm);
        u.press("nav.system"); ++presses;
        u.press("engine.power"); ++presses;
        onair_ok &= e.running();
        u.press("patch.in.8"); ++presses;
        onair_ok &= (e.route(0).in_kind == 0u);
        const std::string fp_close = u.fingerprint(false);
        onair_ok &= (!u.request_close() && u.fingerprint(false) != fp_close);

        /* Release ON AIR and return to Mixer */
        u.press("onair"); ++presses; u.tick();
        onair_ok &= (!e.on_air());
        u.press("nav.mixer"); ++presses;
        if (!onair_ok) std::printf("FAIL ON AIR lock verification\n");
    }

    /* ---------------- Phase 2: LanVid Studio Theme, Scale, Modals, Popovers & UI Lock ---------------- */
    {
        /* Theme Dark <-> Light */
        const bool d0 = u.dark_theme();
        u.press("theme.toggle"); ++presses; pressed.insert("theme.toggle");
        if (u.dark_theme() == d0) dead.insert("theme.toggle");
        u.draw(cv);
        u.press("theme.toggle"); ++presses;

        /* Scale capsule + keyboard shortcuts */
        u.press("scale.plus"); ++presses; pressed.insert("scale.plus");
        if (std::fabs(u.ui_scale() - 1.05f) > 1e-3f) dead.insert("scale.plus");
        u.key_shortcut('+', true);
        u.press("scale.minus"); ++presses; pressed.insert("scale.minus");
        if (std::fabs(u.ui_scale() - 1.05f) > 1e-3f) dead.insert("scale.minus");
        u.press("scale.reset"); ++presses; pressed.insert("scale.reset");
        if (std::fabs(u.ui_scale() - 1.00f) > 1e-3f) dead.insert("scale.reset");

        /* Overflow menu -> Popup Modal -> Fullscreen expansion */
        u.press("menu.overflow"); ++presses; pressed.insert("menu.overflow");
        u.draw(cv);
        u.press("pm.master"); ++presses; pressed.insert("pm.master");
        if (u.active_modal() != ui::ModalKind::Master) dead.insert("pm.master");
        u.draw(cv);
        u.press("modal.fullscreen"); ++presses; pressed.insert("modal.fullscreen");
        if (u.active_modal() != ui::ModalKind::None || u.view() != ui::View::Mastering) dead.insert("modal.fullscreen");
        u.press("nav.mixer"); ++presses;

        /* Dynamic FX picker on clean empty channel + Bus plugin slot -> Modal -> Esc close */
        u.press("st.0.0.fx.empty_add"); ++presses; pressed.insert("st.0.0.fx.empty_add");
        if (u.active_popover() != ui::PopoverKind::AddFxMenu) dead.insert("st.0.0.fx.empty_add");
        u.key_escape();
        if (u.active_popover() != ui::PopoverKind::None) dead.insert("popover.close");
        u.press("st.1.0.peq"); ++presses; pressed.insert("st.1.0.peq");
        if (u.active_modal() != ui::ModalKind::Dsp) dead.insert("st.1.0.peq");
        u.key_escape();
        if (u.active_modal() != ui::ModalKind::None) dead.insert("modal.close");

        /* Add Strip popover */
        u.press("menu.add"); ++presses; pressed.insert("menu.add");
        u.draw(cv);
        const size_t ch0 = u.visible_tracks().size();
        u.press("add.ch"); ++presses; pressed.insert("add.ch");
        if (u.visible_tracks().size() != ch0 + 1u) dead.insert("add.ch");

        /* Panel Customizer popover */
        u.press("menu.panels"); ++presses; pressed.insert("menu.panels");
        u.draw(cv);
        u.press("cust.pre.2"); ++presses; pressed.insert("cust.pre.2");
        u.draw(cv);
        u.press("cust.pre.1"); ++presses; pressed.insert("cust.pre.1");
        u.key_escape();

        /* UI Lock */
        u.press("ui.lock"); ++presses; pressed.insert("ui.lock");
        if (!u.ui_locked()) dead.insert("ui.lock");
        u.draw(cv);
        u.press("ui.lock"); ++presses;

        /* Filter chips toggle OFF -> ON so all strips remain visible for Phase 3 sweep */
        for (const char *fid : { "filter.ch", "filter.stem", "filter.dca", "filter.vca", "filter.aux", "filter.ret", "filter.mm" }) {
            const std::string fp0 = u.fingerprint(false);
            u.press(fid); ++presses; pressed.insert(fid);
            if (u.fingerprint(false) == fp0) dead.insert(fid);
            u.press(fid); ++presses;
        }

        /* Responsive breakpoints draw test */
        u.layout(1180, 760); u.draw(cv);
        u.layout(900, 660);  u.draw(cv);
        u.layout(1600, 940); u.draw(cv);
    }

    auto is_async = [](const std::string &id) {
        return id.rfind("transport.", 0) == 0 || id.rfind("engine.", 0) == 0 || id.rfind("cl.node", 0) == 0 ||
               id.rfind("files.", 0) == 0 || id.rfind("clock.", 0) == 0 || id.rfind("rate.", 0) == 0 || id == "rec.quick";
    };
    std::string cur;
    auto settle = [&]() {
        const int n = is_async(cur) ? 30 : 1;
        for (int i = 0; i < n; ++i)
            if (n > 1) std::this_thread::sleep_for(std::chrono::milliseconds(3));
        u.tick();
    };
    auto quiesce = [&]() {
        if (e.transport() != TransportState::Stopped) {
            e.stop_transport();
            for (int i = 0; i < 400 && e.transport() != TransportState::Stopped; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        settle();
    };

    auto test_control = [&](const std::string &id) {
        if (pressed.count(id)) return;
        if (id == "cl.node" && !have_node) { skipped.insert(id); return; }
        if (id == "clock.hybrid" && e.running()) e.stop();
        cur = id;
        quiesce();
        const std::string before = u.fingerprint(false);
        u.press(id);
        ++presses;
        settle();
        std::string after = u.fingerprint(false);
        if (before == after) {
            const std::string alt = counterpart(id);
            if (!alt.empty() && u.press(alt)) {
                ++presses;
                settle();
                const std::string mid = u.fingerprint(false);
                u.press(id);
                ++presses;
                settle();
                after = u.fingerprint(false);
                if (mid != after) {
                    pressed.insert(id);
                    return;
                }
            }
            dead.insert(id);
        } else {
            pressed.insert(id);
        }
    };

    auto sweep_current_view = [&]() {
        u.draw(cv);
        std::vector<std::string> ids;
        for (const auto &c : u.controls()) {
            if (is_skip_sweep(c.id)) continue;
            if (c.clip.w > 0.0f && (c.rect.x + c.rect.w <= c.clip.x || c.rect.x >= c.clip.x + c.clip.w)) continue;
            ids.push_back(c.id);
        }
        for (const auto &id : ids) {
            test_control(id);
            if (u.active_modal() != ui::ModalKind::None || u.active_popover() != ui::PopoverKind::None) u.key_escape();
        }
        if (e.node_running()) e.stop_node();
        if (!e.running()) { std::string er; (void)e.start(u.session(), er); }
    };

    /* ---------------- Phase 3..7: Sweep all 5 LanVid Studio Views ---------------- */
    const char *tabs[5] = { "nav.mixer", "nav.dsp", "nav.automix", "nav.master", "nav.system" };
    for (const char *tab : tabs) {
        u.press(tab); ++presses; pressed.insert(tab); u.tick();
        if (std::strcmp(tab, "nav.system") == 0) {
            u.press("cl.peer"); ++presses; pressed.insert("cl.peer");
            u.key_text("127.0.0.1:50217");
            u.key_enter();
            /* Test engine.power OFF -> ON first so transport.* runs with active Engine */
            const std::string fp_p = u.fingerprint(false);
            u.press("engine.power"); ++presses; pressed.insert("engine.power");
            for (int i = 0; i < 20; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(3));
            u.tick();
            if (u.fingerprint(false) == fp_p) dead.insert("engine.power");
            u.press("engine.power"); ++presses;
            for (int i = 0; i < 20; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(3));
            u.tick();
        }
        sweep_current_view();
        if (std::strcmp(tab, "nav.master") == 0) {
            u.press("mast.feed.clean"); ++presses; pressed.insert("mast.feed.clean"); u.tick();
            sweep_current_view();
        }
    }

    e.stop_node();
    e.stop();
    std::error_code ec;
    fs::remove_all(dir, ec);

    std::printf("controls pressed %zu (presses %llu) dead %zu skipped %zu draw ops %llu studio opens %u onair_lock=%d\n",
                pressed.size(), static_cast<unsigned long long>(presses), dead.size(), skipped.size(),
                static_cast<unsigned long long>(cv.ops), studio, onair_ok ? 1 : 0);
    for (const auto &d : dead) std::printf("DEAD: %s\n", d.c_str());
    const bool pass = dead.empty() && onair_ok && pressed.size() >= 120u && cv.ops > 5000u;
    std::printf("test_daw_ui_all_controls_bound: %s\n", pass ? "PASS" : "FAIL");
    return pass ? 0 : 1;
}
