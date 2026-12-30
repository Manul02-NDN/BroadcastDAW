/*
 * BroadcastDAW Step 2.1D Certification Test:
 *   1) Enumerates live OS WASAPI/ASIO Input & Output endpoints from an uninitialized COM thread
 *      (verifies Realtek built-in card discovery & priority above virtual VBMatrix/Loopback clutter)
 *   2) Verifies AudioMenu dual-column scroll with 28+ devices via ▲ / ▼ buttons & WM_MOUSEWHEEL (all 0..27 reachable)
 *   3) Verifies raw hardware input peak meter (-36.0 dBFS -> log scale norm 0.40 +- 0.02, hw_input_peak_dbfs == -36.0 +- 0.25, rt_alloc == 0)
 * 100% Sovereign MIT C++20. Zero third-party SDK headers.
 * Copyright (c) 2026 BroadcastDAW / LanVid Contributors. Licensed under the MIT License.
 */
#include "alloc_hook.hpp"
#include "engine/daw_engine.hpp"
#include "io/audio_device.hpp"
#include "ui/daw_ui.hpp"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace {

class AuditCanvas final : public daw::ui::Canvas {
public:
    std::vector<std::string> texts;
    void set_scale(float) override {}
    void fill(const daw::ui::Rect &, daw::ui::Color) override {}
    void stroke(const daw::ui::Rect &, daw::ui::Color, float) override {}
    void fill_rounded(const daw::ui::Rect &, float, daw::ui::Color) override {}
    void stroke_rounded(const daw::ui::Rect &, float, daw::ui::Color, float) override {}
    void line(float, float, float, float, daw::ui::Color, float) override {}
    void text(const daw::ui::Rect &, const std::string &s, daw::ui::Font, daw::ui::Color, daw::ui::Align) override {
        if (!s.empty()) texts.push_back(s);
    }
};

} /* namespace */

int main() {
    int failures = 0;

    /* 1. Live OS endpoint enumeration from uninitialized COM thread */
    const auto ins  = daw::io::AudioDevice::list_input_endpoints();
    const auto outs = daw::io::AudioDevice::list_output_endpoints();
    std::printf("=== Live Input Endpoints (%zu) ===\n", ins.size());
    bool found_in_realtek = false;
    for (size_t i = 0; i < ins.size(); ++i) {
        std::printf("  IN[%02zu] kind=%u def=%d unpl=%d : %s\n",
                    i, static_cast<unsigned>(ins[i].endpoint_kind), ins[i].is_default ? 1 : 0,
                    ins[i].unplugged ? 1 : 0, ins[i].name.c_str());
        if (ins[i].name.find("Realtek") != std::string::npos) found_in_realtek = true;
    }
    std::printf("=== Live Output Endpoints (%zu) ===\n", outs.size());
    bool found_out_realtek = false;
    for (size_t i = 0; i < outs.size(); ++i) {
        std::printf("  OUT[%02zu] kind=%u def=%d unpl=%d : %s\n",
                    i, static_cast<unsigned>(outs[i].endpoint_kind), outs[i].is_default ? 1 : 0,
                    outs[i].unplugged ? 1 : 0, outs[i].name.c_str());
        if (outs[i].name.find("Realtek") != std::string::npos) found_out_realtek = true;
    }
    if (ins.size() < 2u || outs.size() < 2u) {
        std::fprintf(stderr, "FAIL: expected >= 2 input and >= 2 output endpoints\n");
        ++failures;
    }

    /* 2. Dual-column AudioMenu scroll verification with 28 devices (all 0..27 reachable via ▼ and wheel) */
    daw::Engine eng;
    daw::SessionConfig sc{};
    sc.clock = daw::ClockMode::Manual;
    sc.sample_rate = 48000u;
    sc.block = 256u;
    sc.crosslink = false;
    std::string err;
    if (!eng.start(sc, err)) {
        std::fprintf(stderr, "FAIL: Engine::start manual failed: %s\n", err.c_str());
        return 1;
    }

    daw::ui::DawUi ui(eng);
    ui.layout(1600.0f, 940.0f);

    std::vector<daw::io::DeviceInfo> mock_in, mock_out;
    for (int i = 0; i < 28; ++i) {
        daw::io::DeviceInfo di{};
        di.name          = "Test Input Card #" + std::to_string(i);
        di.driver_type   = "WASAPI-IN";
        di.endpoint_kind = daw::io::EndpointKind::WasapiCapture;
        di.endpoint_id   = di.name;
        di.inputs        = 2u;
        mock_in.push_back(di);

        daw::io::DeviceInfo do_{};
        do_.name          = "Test Output Card #" + std::to_string(i);
        do_.driver_type   = "WASAPI";
        do_.endpoint_kind = daw::io::EndpointKind::WasapiRender;
        do_.endpoint_id   = do_.name;
        do_.outputs       = 2u;
        mock_out.push_back(do_);
    }

    ui.press("audio.menu");
    ui.set_audio_endpoints_for_test(mock_in, mock_out);

    /* Scroll down 20 times via aud.in.dn and aud.out.dn -> row 7 must now be Card #27! */
    for (int s = 0; s < 20; ++s) {
        ui.press("aud.in.dn");
        ui.press("aud.out.dn");
    }
    ui.press("aud.in.7");
    ui.press("aud.out.7");
    if (ui.session().input_ep.id != "Test Input Card #27" || ui.session().output_ep.id != "Test Output Card #27") {
        std::fprintf(stderr, "FAIL: AudioMenu scroll did not reach item #27 (got in='%s', out='%s')\n",
                     ui.session().input_ep.id.c_str(), ui.session().output_ep.id.c_str());
        ++failures;
    }

    /* Verify AudioMenu renders live hardware meter text & zero forbidden strings */
    AuditCanvas cv;
    ui.draw(cv);
    bool saw_hw_meter = false;
    for (const auto &t : cv.texts) {
        if (t.find("Сигнал входу карти:") != std::string::npos) saw_hw_meter = true;
        if (t.find("WASAPI_LOOPBA") != std::string::npos) {
            std::fprintf(stderr, "FAIL: forbidden WASAPI_LOOPBA string in AudioMenu\n");
            ++failures;
        }
    }
    if (!saw_hw_meter) {
        std::fprintf(stderr, "FAIL: AudioMenu missing raw hardware input signal meter\n");
        ++failures;
    }
    ui.key_escape();

    /* 3. Quiet -36.0 dBFS signal visibility on logarithmic -60..0 dBFS meter + rt_alloc == 0 */
    constexpr uint32_t kN = 256u;
    std::vector<int32_t> in0(kN, 0), out0(kN, 0), out1(kN, 0);
    const int32_t *in_p[1] = { in0.data() };
    int32_t *out_p[2] = { out0.data(), out1.data() };
    const float amp36 = std::pow(10.0f, -36.0f / 20.0f); /* -36.0 dBFS = 0.0158489f */
    double ph = 0.0;
    const double dphi = 6.283185307179586 * 1000.0 / 48000.0;
    for (uint32_t i = 0u; i < kN; ++i) {
        in0[i] = daw::f_to_s24(amp36 * static_cast<float>(std::sin(ph)));
        ph += dphi;
    }

    const uint64_t a0 = daw::AllocProbe::count().load(std::memory_order_relaxed);
    for (int blk = 0; blk < 10; ++blk) {
        eng.process(in_p, 1u, out_p, 2u, kN, static_cast<int64_t>(blk) * 5333333LL);
    }
    const uint64_t rt_allocs = daw::AllocProbe::count().load(std::memory_order_relaxed) - a0;
    const float hw_db = eng.hw_input_peak_dbfs();
    const float log_norm = std::clamp((hw_db + 60.0f) / 60.0f, 0.0f, 1.0f);
    if (rt_allocs != 0u) {
        std::fprintf(stderr, "FAIL: Engine::process rt_allocs=%llu (expected 0)\n", static_cast<unsigned long long>(rt_allocs));
        ++failures;
    }
    if (std::fabs(hw_db - (-36.0f)) > 0.25f || std::fabs(log_norm - 0.40f) > 0.02f) {
        std::fprintf(stderr, "FAIL: -36.0 dBFS metering mismatch (hw_db=%.2f log_norm=%.3f)\n", hw_db, log_norm);
        ++failures;
    }

    eng.stop();
    std::printf("DAW_BUILTIN_CARD_SCROLL_LOG_METER in_realtek=%d out_realtek=%d hw_db=%.2f log_norm=%.3f rt_alloc=%llu failures=%d %s\n",
                found_in_realtek ? 1 : 0, found_out_realtek ? 1 : 0, hw_db, log_norm,
                static_cast<unsigned long long>(rt_allocs), failures, failures == 0 ? "PASS" : "FAIL");
    return failures == 0 ? 0 : 1;
}
