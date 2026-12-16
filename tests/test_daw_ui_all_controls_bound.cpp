/*
 * test_daw_ui_all_controls_bound — presses every control of the BroadcastDAW window through the same click path as a
 * mouse (hit-test at the control's centre), on all 16 track banks, and requires that each press changes the engine /
 * view state (fingerprint without change counters). A control that changes nothing is "dead"; the test needs dead = 0.
 *
 * Set-type controls (segments, "0 dB", "reset", "stop", ...) are idempotent when their target state already holds; for
 * those the test first moves the state away with the control's counterpart, then presses it again. The native folder
 * chooser and CrossLink Studio launcher are replaced by test hooks (the real ones open system windows / apps);
 * the NODE button starts the real crosslink_node when CROSSLINK_NODE points to it.
 */
#include "alloc_hook.hpp"
#include "disk/wav.hpp"
#include "ui/daw_ui.hpp"

#include <chrono>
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

std::string counterpart(const std::string &id, const ui::DawUi &u) {
    static const std::map<std::string, std::string> fixed = {
        { "clock.pure", "clock.hybrid" }, { "clock.hybrid", "clock.pure" }, { "rate.48", "rate.96" }, { "rate.96", "rate.48" },
        { "rec.24", "rec.32" }, { "rec.32", "rec.24" }, { "cl.mode.TX", "cl.mode.RX" }, { "cl.mode.RX", "cl.mode.DUP" }, { "cl.mode.DUP", "cl.mode.TX" },
        { "master.zero", "master.down" }, { "master.up", "master.down" }, { "master.down", "master.up" }, { "dsp.reset", "dsp.trim.plus" },
        { "transport.stop", "transport.play" }, { "transport.rtz", "transport.play" }, { "patch.reset", "patch.in.8" },
        { "files.clear", "files.import" }, { "block.minus", "block.plus" }, { "block.plus", "block.minus" }, { "files.import", "files.clear" },
        { "files.recdir", "files.recdir" },
    };
    if (auto it = fixed.find(id); it != fixed.end()) return it->second;
    if (id.rfind("patch.", 0) == 0) return "patch.reset";
    auto swap_suffix = [&](const char *a, const char *b) -> std::string {
        const size_t k = id.find(a);
        return k == std::string::npos ? std::string() : id.substr(0, k) + b + id.substr(k + std::strlen(a));
    };
    for (auto [a, b] : { std::pair{ ".minus", ".plus" }, std::pair{ ".plus", ".minus" }, std::pair{ "fader.up.", "fader.down." },
                         std::pair{ "fader.down.", "fader.up." }, std::pair{ "pan.l.", "pan.r." }, std::pair{ "pan.r.", "pan.l." } })
        if (std::string s = swap_suffix(a, b); !s.empty()) return s;
    if (id.rfind("fader.zero.", 0) == 0) return "fader.down." + id.substr(11);
    if (id.rfind("sel.", 0) == 0) {
        const uint32_t t = static_cast<uint32_t>(std::stoul(id.substr(4)));
        return "sel." + std::to_string(t % 16u == 15u ? t - 1u : t + 1u);
    }
    (void)u;
    return std::string();
}
} /* namespace */

int main() {
    const fs::path dir = fs::temp_directory_path() / ("daw_ui_test_" + std::to_string(static_cast<long long>(mono_ns() % 1000000007LL)));
    const fs::path clips = dir / "clips", rec_a = dir / "rec_a", rec_b = dir / "rec_b";
    fs::create_directories(clips);
    fs::create_directories(rec_a);
    fs::create_directories(rec_b);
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
    int pick = 0;
    u.set_folder_picker([&](const char *title) -> std::string {
        const std::string t = title;
        if (t.find("track_001") != std::string::npos) return clips.string();
        return (++pick % 2 == 0 ? rec_a : rec_b).string();
    });
    uint32_t studio = 0;
    u.set_studio_opener([&](std::string &) { ++studio; return true; });
    u.layout(1600, 940);
    const char *node = std::getenv("CROSSLINK_NODE");
    const bool have_node = node != nullptr && fs::exists(node);
    /* the peer field gets text through the keyboard path */
    u.press("cl.peer");
    u.key_text("127.0.0.1:50217");
    u.key_enter();

    /* controls whose effect lands asynchronously (disk thread, engine restart, child process) get time to settle */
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
        /* back to a stopped transport so the position does not move between fingerprints */
        if (e.transport() != TransportState::Stopped) {
            e.stop_transport();
            for (int i = 0; i < 500 && e.transport() != TransportState::Stopped; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        settle();
    };

    std::set<std::string> pressed, dead, skipped;
    uint64_t presses = 0;
    NullCanvas cv;
    auto test_control = [&](const std::string &id) {
        if (pressed.count(id)) return;
        if (id == "cl.node" && !have_node) { skipped.insert(id); return; }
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
                if (cp == "clock.hybrid") e.stop(); /* never open the physical device from a test */
                u.press(cp);
                ++presses;
                cur = is_async(cp) ? cp : id;
                settle();
                if (id != "transport.stop") quiesce(); /* stop needs the rolling transport its counterpart started */
                cur = id;
                before = u.fingerprint(false);
                u.press(id);
                ++presses;
                settle();
                after = u.fingerprint(false);
            }
        }
        if (before == after) dead.insert(id);
        pressed.insert(id);
        if (pressed.size() % 64u == 0u) u.draw(cv);
        if (id == "cl.node" && e.node_running()) { u.press("cl.node"); settle(); }
        if (id == "clock.hybrid") u.press("clock.pure"); /* the tests never open the physical device */
        if (id == "rate.96") { u.press("rate.48"); settle(); } /* the test clips are 48 kHz */
    };

    /* the engine starts through the power button; every other global control is pressed with it running */
    for (int bank = 0; bank < 16; ++bank) {
        std::vector<std::string> ids;
        for (const auto &c : u.controls()) ids.push_back(c.id);
        for (const auto &id : ids) {
            if (id == "bank.next" || id == "bank.prev") continue;
            if (id == "clock.hybrid" && e.running()) { e.stop(); }
            test_control(id);
            if (!e.running() && id != "engine.power") { std::string er; e.start(u.session(), er); }
        }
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
    u.draw(cv);
    std::printf("controls pressed %zu (presses %llu) dead %zu skipped %zu draw ops %llu studio opens %u node %s\n", pressed.size(),
                static_cast<unsigned long long>(presses), dead.size(), skipped.size(), static_cast<unsigned long long>(cv.ops), studio, have_node ? node : "(not set)");
    for (const auto &d : dead) std::printf("DEAD %s\n", d.c_str());
    for (const auto &s : skipped) std::printf("SKIPPED %s (set CROSSLINK_NODE)\n", s.c_str());
    e.stop_node();
    e.stop();
    std::error_code ec;
    fs::remove_all(dir, ec);
    const bool ok = dead.empty() && pressed.size() >= 16u * 16u * 20u /* strip controls of all banks */ && studio > 0u;
    std::printf("test_daw_ui_all_controls_bound: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
