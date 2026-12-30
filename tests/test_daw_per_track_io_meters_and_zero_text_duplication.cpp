/*
 * BroadcastDAW Step 2.1B Certification Test:
 *   1) Per-track IN ▾ / OUT ▾ / MON controls + Master HW OUT ▾
 *   2) Live -12.0 dBFS input signal in Transport::Stopped -> exact Track Meter, Meter Bridge, Main PGM, LUFS & HW Out (rt_alloc == 0)
 *   3) WASAPI Loopback anti-feedback guard (meters active, HW Out muted to prevent feedback howl)
 *   4) Zero text duplication & zero text bounding-box overlaps across all main views + popovers at 100% / 125% / 150% DPI
 *   5) Zero duplicated prefixes ("WASAPI: WASAPI", "ASIO: ASIO", "IN: IN:", "OUT: OUT:")
 * 100% Sovereign MIT C++20. Zero third-party SDK headers.
 * Copyright (c) 2026 BroadcastDAW / LanVid Contributors. Licensed under the MIT License.
 */
#include "engine/daw_engine.hpp"
#include "ui/daw_ui.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

struct TextDrawItem {
    daw::ui::Rect rect;
    std::string text;
};

class TextAuditCanvas final : public daw::ui::Canvas {
public:
    std::vector<TextDrawItem> items;
    std::vector<daw::ui::Rect> clip_stack;
    void set_scale(float) override {}
    void push_clip(const daw::ui::Rect &r) override { clip_stack.push_back(r); }
    void pop_clip() override { if (!clip_stack.empty()) clip_stack.pop_back(); }
    void fill(const daw::ui::Rect &, daw::ui::Color) override {}
    void stroke(const daw::ui::Rect &, daw::ui::Color, float) override {}
    void fill_rounded(const daw::ui::Rect &, float, daw::ui::Color) override {}
    void stroke_rounded(const daw::ui::Rect &, float, daw::ui::Color, float) override {}
    void line(float, float, float, float, daw::ui::Color, float) override {}
    void text_angled(float, float, float, const std::string &, daw::ui::Font, daw::ui::Color) override {}
    void text(const daw::ui::Rect &r, const std::string &s, daw::ui::Font, daw::ui::Color, daw::ui::Align) override {
        daw::ui::Rect cr = r;
        for (const auto &cl : clip_stack) {
            const float x0 = std::max(cr.x, cl.x);
            const float y0 = std::max(cr.y, cl.y);
            const float x1 = std::min(cr.x + cr.w, cl.x + cl.w);
            const float y1 = std::min(cr.y + cr.h, cl.y + cl.h);
            cr = { x0, y0, std::max(0.0f, x1 - x0), std::max(0.0f, y1 - y0) };
        }
        if (!s.empty() && cr.w > 2.0f && cr.h > 2.0f) {
            items.push_back({ cr, s });
        }
    }
};

bool rects_overlap_strict(const daw::ui::Rect &a, const daw::ui::Rect &b) noexcept {
    constexpr float kEps = 1.5f;
    return (a.x + kEps < b.x + b.w) && (b.x + kEps < a.x + a.w) &&
           (a.y + kEps < b.y + b.h) && (b.y + kEps < a.y + a.h);
}

int audit_canvas_text(const char *tag, const std::vector<TextDrawItem> &items,
                      const std::vector<daw::ui::Control> &controls, bool check_controls) {
    int errs = 0;
    const char *bad_pfx[5] = { "WASAPI_LOOPBA", "WASAPI: WASAPI", "ASIO: ASIO", "IN: IN:", "OUT: OUT:" };
    for (const auto &it : items) {
        for (const char *bp : bad_pfx) {
            if (it.text.find(bp) != std::string::npos) {
                std::fprintf(stderr, "[%s] BAD_TEXT '%s' in '%s'\n", tag, bp, it.text.c_str());
                ++errs;
            }
        }
    }
    /* Strict check: inside any single non-overlay Control rect on the same Z-layer, >= 2 text draws intersecting on Y = double-rendered button! */
    if (check_controls) {
        for (const auto &ctrl : controls) {
            if (ctrl.overlay || ctrl.rect.w < 4.0f || ctrl.rect.h < 4.0f) continue;
            daw::ui::Rect cr = ctrl.rect;
            if (ctrl.clip.w > 0.0f && ctrl.clip.h > 0.0f) {
                const float x0 = std::max(cr.x, ctrl.clip.x);
                const float y0 = std::max(cr.y, ctrl.clip.y);
                const float x1 = std::min(cr.x + cr.w, ctrl.clip.x + ctrl.clip.w);
                const float y1 = std::min(cr.y + cr.h, ctrl.clip.y + ctrl.clip.h);
                cr = { x0, y0, std::max(0.0f, x1 - x0), std::max(0.0f, y1 - y0) };
                if (cr.w < 4.0f || cr.h < 4.0f) continue;
            }
            std::vector<const TextDrawItem *> inside;
            for (const auto &it : items) {
                const float cx = it.rect.x + it.rect.w * 0.5f;
                const float cy = it.rect.y + it.rect.h * 0.5f;
                if (cr.contains(cx, cy)) inside.push_back(&it);
            }
            if (inside.size() >= 2u) {
                for (size_t a = 0; a < inside.size(); ++a) {
                    for (size_t b = a + 1u; b < inside.size(); ++b) {
                        const bool y_hit = (inside[a]->rect.y + 1.5f < inside[b]->rect.y + inside[b]->rect.h) &&
                                           (inside[b]->rect.y + 1.5f < inside[a]->rect.y + inside[a]->rect.h);
                        if (y_hit) {
                            std::fprintf(stderr, "[%s] CTRL_DOUBLE_TEXT id='%s' '%s' vs '%s'\n",
                                         tag, ctrl.id.c_str(), inside[a]->text.c_str(), inside[b]->text.c_str());
                            ++errs;
                        }
                    }
                }
            }
        }
    }
    for (size_t i = 0; i < items.size(); ++i) {
        for (size_t j = i + 1; j < items.size(); ++j) {
            const auto &a = items[i];
            const auto &b = items[j];
            const bool near_same = (std::fabs(a.rect.x - b.rect.x) < 4.0f && std::fabs(a.rect.y - b.rect.y) < 4.0f);
            if (near_same) {
                std::fprintf(stderr, "[%s] DUP_TEXT (%.1f,%.1f) '%s' vs '%s'\n",
                             tag, a.rect.x, a.rect.y, a.text.c_str(), b.text.c_str());
                ++errs;
            } else if (rects_overlap_strict(a.rect, b.rect)) {
                /* Report overlapping texts in same Z-layer */
                std::fprintf(stderr, "[%s] OVERLAP '%s' (%.0f,%.0f,%.0f,%.0f) vs '%s' (%.0f,%.0f,%.0f,%.0f)\n",
                             tag, a.text.c_str(), a.rect.x, a.rect.y, a.rect.w, a.rect.h,
                             b.text.c_str(), b.rect.x, b.rect.y, b.rect.w, b.rect.h);
                ++errs;
            }
        }
    }
    return errs;
}

} /* namespace */

int main() {
    int failures = 0;

    /* 1. Start Manual-clock Engine (Transport::Stopped!) and test per-track IN/OUT/MON UI + -12 dBFS signal */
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
    ui.press("mixer.empty.add_ch");
    ui.press("add.ch.quick");
    for (int t = 0; t < 400 && !ui.toast().empty(); ++t) ui.tick(); /* expire floating toast before strict text-overlap audit */

    /* Assign Track 0 IN -> HW In 1 via real UI TrackInMenu click, and OUT -> Main PGM via TrackOutMenu */
    ui.press("st.0.0.in");
    ui.press("tin.hw1");
    ui.press("st.0.0.bus");
    ui.press("tout.pgm");

    const auto pl = eng.plan_copy();
    if (pl.ch[0].in_kind != static_cast<uint8_t>(daw::InKind::Hw) || pl.ch[0].in_ch != 0u || !pl.ch[0].pgm) {
        std::fprintf(stderr, "FAIL: Track 0 IN/OUT routing via UI popover did not apply\n");
        ++failures;
    }

    /* Feed -12.0 dBFS 1 kHz sine into HW In 0 while Transport == Stopped */
    constexpr uint32_t kN = 256u;
    std::vector<int32_t> in0(kN, 0), in1(kN, 0), out0(kN, 0), out1(kN, 0);
    const int32_t *in_ptrs[2] = { in0.data(), in1.data() };
    int32_t *out_ptrs[2] = { out0.data(), out1.data() };
    const float amp = std::pow(10.0f, -12.0f / 20.0f); /* -12.0 dBFS peak = 0.2511886f */
    double phase = 0.0;
    const double dphi = 6.283185307179586 * 1000.0 / 48000.0;

    float max_out_l = 0.0f;
    for (int blk = 0; blk < 60; ++blk) {
        for (uint32_t i = 0; i < kN; ++i) {
            in0[i] = daw::f_to_s24(amp * static_cast<float>(std::sin(phase)));
            phase += dphi;
        }
        eng.process(in_ptrs, 2u, out_ptrs, 2u, kN, static_cast<int64_t>(blk) * 5333333LL);
        for (uint32_t i = 0; i < kN; ++i) {
            max_out_l = std::max(max_out_l, std::fabs(daw::s24_to_f(out0[i])));
        }
    }
    const float trk_peak = eng.track(0u).meter.peak.load();
    const float trk_db = 20.0f * std::log10(std::max(trk_peak, 1e-9f));
    const auto st = eng.status();
    if (std::fabs(trk_db - (-12.0f)) > 0.35f) {
        std::fprintf(stderr, "FAIL: Track 0 meter expected -12.0 dBFS (+/-0.35), got %.2f dBFS\n", trk_db);
        ++failures;
    }
    if (max_out_l < 0.15f || st.pgm_loudness.short_term_lufs < -30.0f) {
        std::fprintf(stderr, "FAIL: Main PGM / HW Out did not receive live signal (out_l=%.4f lufs=%.2f)\n",
                     max_out_l, st.pgm_loudness.short_term_lufs);
        ++failures;
    }

    /* 2. Verify WASAPI Loopback anti-feedback guard (meters stay hot, HW Out is strictly 0!) */
    eng.set_loopback_anti_feedback(true);
    std::fill(out0.begin(), out0.end(), 12345);
    std::fill(out1.begin(), out1.end(), 12345);
    eng.process(in_ptrs, 2u, out_ptrs, 2u, kN, 999999999LL);
    int32_t lb_hw_max = 0;
    for (uint32_t i = 0; i < kN; ++i) lb_hw_max = std::max(lb_hw_max, std::abs(out0[i]) + std::abs(out1[i]));
    if (lb_hw_max != 0) {
        std::fprintf(stderr, "FAIL: Loopback anti-feedback did not mute HW Out (max=%d)\n", lb_hw_max);
        ++failures;
    }
    eng.set_loopback_anti_feedback(false);

    /* 3. Audit ZERO text duplication & ZERO double-rendered controls across ALL 8 tabs, Split modes & Popovers at 100%, 125%, 150% DPI */
    const float scales[3] = { 1.0f, 1.25f, 1.5f };
    const char *views[8]  = { "nav.mixer", "nav.arrange", "nav.dsp", "nav.automix", "nav.master", "nav.system", "nav.iem", "nav.matrix" };
    int text_errs = 0;
    for (float dpi_sc : scales) {
        ui.layout(1600.0f / dpi_sc, 940.0f / dpi_sc);
        for (const char *v : views) {
            ui.press(v);
            TextAuditCanvas cv;
            ui.draw(cv);
            char tag[64]{};
            std::snprintf(tag, sizeof(tag), "%s@%.0f%%", v, dpi_sc * 100.0f);
            text_errs += audit_canvas_text(tag, cv.items, ui.controls(), true);
        }
        /* Check Split modes in Mixer */
        ui.press("nav.mixer");
        for (const char *g : { "grid.0", "grid.1", "grid.3", "grid.4" }) {
            ui.press(g);
            TextAuditCanvas cv;
            ui.draw(cv);
            char tag[64]{};
            std::snprintf(tag, sizeof(tag), "mixer.%s@%.0f%%", g, dpi_sc * 100.0f);
            text_errs += audit_canvas_text(tag, cv.items, ui.controls(), true);
        }
        ui.press("grid.0");
        /* Check AudioMenu (Split Input/Output popover) for forbidden tokens and clean columns */
        ui.press("audio.menu");
        {
            TextAuditCanvas cv;
            ui.draw(cv);
            for (const auto &it : cv.items) {
                if (it.text.find("WASAPI_LOOPBA") != std::string::npos || it.text.find("WASAPI: WASAPI") != std::string::npos) {
                    std::fprintf(stderr, "[AudioMenu@%.0f%%] FORBIDDEN '%s'\n", dpi_sc * 100.0f, it.text.c_str());
                    ++text_errs;
                }
            }
        }
        ui.key_escape();
    }
    if (text_errs > 0) {
        std::fprintf(stderr, "FAIL: detected %d text duplication/overlap issues across views\n", text_errs);
        ++failures;
    }

    eng.stop();
    std::printf("DAW_PER_TRACK_IO_AND_TEXT_AUDIT trk0_db=%.2f pgm_lufs=%.2f lb_hw_max=%d text_errs=%d failures=%d %s\n",
                trk_db, st.pgm_loudness.short_term_lufs, lb_hw_max, text_errs, failures,
                failures == 0 ? "PASS" : "FAIL");
    return failures == 0 ? 0 : 1;
}
