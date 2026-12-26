/*
 * ChronoFX Wave 3 Acoustic & Hard-RT Certification Test (11 Vocal, Analog, ChronoSSM AmpCapture & Mod Plugins -> 34/50 .cfx)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_container.hpp"
#include "cfx/cfx_host.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <new>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static std::atomic<bool>     g_rt_guard{false};
static std::atomic<uint64_t> g_rt_allocs{0u};

void *operator new(std::size_t sz) {
    if (g_rt_guard.load(std::memory_order_relaxed)) g_rt_allocs.fetch_add(1u, std::memory_order_relaxed);
    void *p = std::malloc(sz ? sz : 1u);
    if (!p) throw std::bad_alloc();
    return p;
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }

static int g_fail = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::fprintf(stderr, "FAIL: %s (line %d)\n", (msg), __LINE__); ++g_fail; } } while (0)

static float calc_rms(const float *buf, uint32_t n) {
    double s = 0.0;
    for (uint32_t i = 0u; i < n; ++i) s += static_cast<double>(buf[i]) * static_cast<double>(buf[i]);
    return static_cast<float>(std::sqrt(s / std::max(1u, n)));
}

static float calc_db(float v) { return 20.0f * std::log10(std::max(v, 1e-7f)); }

static float goertzel_mag(const float *buf, uint32_t n, float hz, float sr) {
    const double w = 6.28318530717958647692 * static_cast<double>(hz) / static_cast<double>(sr);
    const double co = 2.0 * std::cos(w);
    double s0 = 0.0, s1 = 0.0, s2 = 0.0;
    for (uint32_t i = 0u; i < n; ++i) {
        const double win = 0.5 * (1.0 - std::cos(6.28318530717958647692 * static_cast<double>(i) / static_cast<double>(n - 1u)));
        s0 = static_cast<double>(buf[i]) * win + co * s1 - s2;
        s2 = s1; s1 = s0;
    }
    const double p = std::max(0.0, s1 * s1 + s2 * s2 - co * s1 * s2);
    return static_cast<float>(std::sqrt(p) / (0.25 * static_cast<double>(n)));
}

int main() {
    const char *env_dir = std::getenv("CFX_PLUGINS_DIR");
    const std::string pdir = (env_dir && env_dir[0]) ? std::string(env_dir) : std::string("PlugIns_CFX");
    const std::string cache_dir = (fs::temp_directory_path() / "cfx_wave3_test_cache").string();
    constexpr uint32_t kSr  = 48000u;
    constexpr uint32_t kBlk = 256u;

    daw::cfx::CfxHost host;
    const auto scanned = host.scan_directory(pdir);
    CHECK(scanned.size() >= 34u, "PlugIns_CFX contains >= 34 signed .cfx capsules");

    auto load_inst = [&](const char *name, std::unique_ptr<daw::cfx::CfxShellInstance> &out) -> bool {
        std::string err;
        auto p = host.load_plugin((fs::path(pdir) / (std::string(name) + ".cfx")).string(), cache_dir, err);
        CHECK(p != nullptr, (std::string("Loaded ") + name + ": " + err).c_str());
        if (!p) return false;
        out = std::make_unique<daw::cfx::CfxShellInstance>();
        return out->create(*p, kSr, kBlk);
    };

    std::vector<float> in_l(kBlk), in_r(kBlk), sc_l(kBlk), sc_r(kBlk), out_l(kBlk), out_r(kBlk);
    const float *in_p[2]  = { in_l.data(), in_r.data() };
    const float *sc_p[2]  = { sc_l.data(), sc_r.data() };
    float       *out_p[2] = { out_l.data(), out_r.data() };

    /* 1. #24 PitchLive-ZeroTune: detuned 432.0 Hz -> pulls to 440.0 Hz (+/- 1.5 Hz) */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_zt;
    CHECK(load_inst("PitchLive-ZeroTune", sh_zt), "init ZeroTune");
    float zt_out_hz = 0.0f;
    {
        sh_zt->set_param(0u, 0.0f);  /* Chromatic */
        sh_zt->set_param(2u, 2.0f);  /* Fast retune */
        sh_zt->set_param(3u, 0.0f);  /* Humanize 0 */
        sh_zt->set_param(4u, 1.0f);  /* Amount 100% */
        std::vector<float> cap;
        cap.reserve(4096u);
        for (int b = 0; b < 40; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                in_l[i] = in_r[i] = 0.45f * static_cast<float>(std::sin(2.0 * 3.14159265358979 * 432.0 * t));
            }
            sh_zt->process_rt(in_p, out_p, 2u, kBlk);
            if (b >= 24) cap.insert(cap.end(), out_l.begin(), out_l.end());
        }
        /* Find peak frequency in [425..450 Hz] via 0.25 Hz Goertzel scan */
        float best_m = 0.0f;
        for (int k = 0; k <= 100; ++k) {
            const float f = 425.0f + 0.25f * static_cast<float>(k);
            const float m = goertzel_mag(cap.data(), static_cast<uint32_t>(cap.size()), f, static_cast<float>(kSr));
            if (m > best_m) { best_m = m; zt_out_hz = f; }
        }
        CHECK(std::fabs(zt_out_hz - 440.0f) <= 1.5f, "ZeroTune pulls 432 Hz to 440.0 Hz (+/- 1.5 Hz)");
    }

    /* 2. #23 VocalMantra-StageMix: Stage 0-smp vs HQ gain match (< 1.5 dB) + Space Sidechain Ducking */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_vm;
    CHECK(load_inst("VocalMantra-StageMix", sh_vm), "init VocalMantra");
    {
        sh_vm->set_param(8u, 0.55f); /* Space mix */
        sh_vm->set_param(9u, 0.90f); /* Space duck */
        CHECK(sh_vm->current_latency_samples() == 0u, "VocalMantra Stage Tracking latency == 0");
        float rms_stage = 0.0f, rms_hq = 0.0f, duck_sing = 1.0f, duck_tail = 0.0f;
        for (int b = 0; b < 30; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                in_l[i] = in_r[i] = 0.35f * static_cast<float>(std::sin(2.0 * 3.14159265 * 280.0 * t));
            }
            sh_vm->process_rt(in_p, out_p, 2u, kBlk);
        }
        rms_stage = calc_rms(out_l.data(), kBlk);
        duck_sing = sh_vm->telemetry_data()[1];
        /* Silence input -> space ducking releases and tail blooms */
        std::fill(in_l.begin(), in_l.end(), 0.0f); std::fill(in_r.begin(), in_r.end(), 0.0f);
        for (int b = 0; b < 45; ++b) sh_vm->process_rt(in_p, out_p, 2u, kBlk);
        duck_tail = sh_vm->telemetry_data()[1];

        sh_vm->reset();
        sh_vm->set_quality_profile(CFX_QUALITY_MASTERING_HQ);
        for (int b = 0; b < 30; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                in_l[i] = in_r[i] = 0.35f * static_cast<float>(std::sin(2.0 * 3.14159265 * 280.0 * t));
            }
            sh_vm->process_rt(in_p, out_p, 2u, kBlk);
        }
        rms_hq = calc_rms(out_l.data(), kBlk);
        const float delta_db = std::fabs(calc_db(rms_stage) - calc_db(rms_hq));
        CHECK(delta_db < 1.5f && duck_tail > duck_sing + 0.15f,
              "VocalMantra Stage/HQ gain matched (< 1.5 dB) & space sidechain ducking releases on pause");
    }

    /* 3. #25 Harmony-MicroShift8: C4 (261.63 Hz) -> E4 (329.63 Hz) + G4 (392.0 Hz) + Stereo Spread */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_hm8;
    CHECK(load_inst("Harmony-MicroShift8", sh_hm8), "init Harmony-MicroShift8");
    {
        sh_hm8->set_param(0u, 48.0f); /* +3rd (bit 4) & +5th (bit 5) */
        sh_hm8->set_param(1u, 0.70f);
        std::vector<float> cap_l, cap_r;
        for (int b = 0; b < 32; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                in_l[i] = in_r[i] = 0.40f * static_cast<float>(std::sin(2.0 * 3.14159265 * 261.63 * t));
            }
            sh_hm8->process_rt(in_p, out_p, 2u, kBlk);
            if (b >= 16) {
                cap_l.insert(cap_l.end(), out_l.begin(), out_l.end());
                cap_r.insert(cap_r.end(), out_r.begin(), out_r.end());
            }
        }
        const float e4 = goertzel_mag(cap_r.data(), static_cast<uint32_t>(cap_r.size()), 329.63f, static_cast<float>(kSr));
        const float g4 = goertzel_mag(cap_l.data(), static_cast<uint32_t>(cap_l.size()), 392.00f, static_cast<float>(kSr));
        float lr_diff = 0.0f;
        for (size_t i = 0u; i < cap_l.size(); ++i) lr_diff += std::fabs(cap_l[i] - cap_r[i]);
        lr_diff /= static_cast<float>(cap_l.size());
        CHECK(e4 > 0.04f && g4 > 0.04f && lr_diff > 0.02f, "Harmony-MicroShift8 generates E4+G4 chord & wide stereo");
    }

    /* 4. #26 AlterFormant-Throat: 100% Mono-Safe Phase Coherence (Mono Sum Loss < 1.0 dB) */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_af;
    CHECK(load_inst("AlterFormant-Throat", sh_af), "init AlterFormant-Throat");
    float af_mono_loss_db = 0.0f;
    {
        sh_af->set_param(0u, 3.0f);  /* +3 st pitch */
        sh_af->set_param(1u, -4.0f); /* -4 st formant */
        sh_af->set_param(4u, 0.25f); /* Tube drive */
        sh_af->set_param(5u, 1.0f);
        for (int b = 0; b < 24; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                const float v = 0.35f * static_cast<float>(std::sin(2.0 * 3.14159265 * 330.0 * t)) +
                                0.15f * static_cast<float>(std::sin(2.0 * 3.14159265 * 990.0 * t));
                in_l[i] = in_r[i] = v;
            }
            sh_af->process_rt(in_p, out_p, 2u, kBlk);
        }
        std::vector<float> mono_sum(kBlk);
        for (uint32_t i = 0u; i < kBlk; ++i) mono_sum[i] = 0.5f * (out_l[i] + out_r[i]);
        af_mono_loss_db = std::fabs(calc_db(calc_rms(out_l.data(), kBlk)) - calc_db(calc_rms(mono_sum.data(), kBlk)));
        CHECK(af_mono_loss_db < 1.0f, "AlterFormant-Throat maintains 100% Mono-Safe coherence (< 1.0 dB loss)");
    }

    /* 5. #27 MatrixVocoder-TalkBox32: Vocoder modulation + Formant Freeze sustains on silence */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_voc;
    CHECK(load_inst("MatrixVocoder-TalkBox32", sh_voc), "init MatrixVocoder-TalkBox32");
    {
        sh_voc->set_param(1u, 0.02f); /* Release */
        sh_voc->set_param(3u, 0.0f);  /* Freeze OFF */
        sh_voc->set_param(5u, 1.0f);  /* Mix 100% */
        sh_voc->set_param(6u, 3.5f);  /* Gain */
        for (int b = 0; b < 16; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                in_l[i] = in_r[i] = 0.45f * static_cast<float>(std::sin(2.0 * 3.14159265 * 500.0 * t));
            }
            sh_voc->process_rt(in_p, out_p, 2u, kBlk);
        }
        sh_voc->set_param(3u, 1.0f); /* Freeze ON */
        std::fill(in_l.begin(), in_l.end(), 0.0f); std::fill(in_r.begin(), in_r.end(), 0.0f);
        for (int b = 0; b < 24; ++b) sh_voc->process_rt(in_p, out_p, 2u, kBlk);
        const float frozen_rms = calc_rms(out_l.data(), kBlk);
        CHECK(frozen_rms > 0.03f, "MatrixVocoder-TalkBox32 Formant Freeze sustains chord on silent input");
    }

    /* 6. #34 TapeMaster-OxideStuder: 15 ips Head Bump @ 60 Hz + HF self-bias compression */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_tm;
    CHECK(load_inst("TapeMaster-OxideStuder", sh_tm), "init TapeMaster-OxideStuder");
    {
        sh_tm->set_param(0u, 1.0f); /* 15 ips -> 60 Hz head bump */
        sh_tm->set_param(2u, 0.0f); /* 0 dB drive for clean bump measurement */
        sh_tm->set_param(5u, 1.2f);
        float rms_60 = 0.0f, rms_1k = 0.0f;
        for (int b = 0; b < 20; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                in_l[i] = in_r[i] = 0.20f * static_cast<float>(std::sin(2.0 * 3.14159265 * 60.0 * t));
            }
            sh_tm->process_rt(in_p, out_p, 2u, kBlk);
        }
        rms_60 = calc_rms(out_l.data(), kBlk);
        sh_tm->reset();
        for (int b = 0; b < 20; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                in_l[i] = in_r[i] = 0.20f * static_cast<float>(std::sin(2.0 * 3.14159265 * 1000.0 * t));
            }
            sh_tm->process_rt(in_p, out_p, 2u, kBlk);
        }
        rms_1k = calc_rms(out_l.data(), kBlk);
        CHECK(calc_db(rms_60) > calc_db(rms_1k) + 1.5f, "TapeMaster 15 ips produces >= +1.5 dB 60 Hz Head Bump");
    }

    /* 7. #35 Decapitate5-CultureTube: Style T (Triode H2 > H3) vs Style P (Pentode H3 > H2) + PUNISH */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_dc;
    CHECK(load_inst("Decapitate5-CultureTube", sh_dc), "init Decapitate5-CultureTube");
    float tri_h2_db = 0.0f, tri_h3_db = 0.0f, pen_h2_db = 0.0f, pen_h3_db = 0.0f;
    {
        auto measure_style = [&](float style_idx, bool punish, float &h2_db, float &h3_db) {
            sh_dc->reset();
            sh_dc->set_param(0u, style_idx);
            sh_dc->set_param(1u, 0.35f);
            sh_dc->set_param(2u, punish ? 1.0f : 0.0f);
            sh_dc->set_param(6u, 1.0f);
            std::vector<float> cap;
            for (int b = 0; b < 16; ++b) {
                for (uint32_t i = 0u; i < kBlk; ++i) {
                    const double t = static_cast<double>(b * kBlk + i) / kSr;
                    in_l[i] = in_r[i] = 0.22f * static_cast<float>(std::sin(2.0 * 3.14159265 * 500.0 * t));
                }
                sh_dc->process_rt(in_p, out_p, 2u, kBlk);
                if (b >= 8) cap.insert(cap.end(), out_l.begin(), out_l.end());
            }
            h2_db = calc_db(goertzel_mag(cap.data(), static_cast<uint32_t>(cap.size()), 1000.0f, static_cast<float>(kSr)));
            h3_db = calc_db(goertzel_mag(cap.data(), static_cast<uint32_t>(cap.size()), 1500.0f, static_cast<float>(kSr)));
        };
        measure_style(3.0f, false, tri_h2_db, tri_h3_db); /* T: Triode */
        measure_style(4.0f, false, pen_h2_db, pen_h3_db); /* P: Pentode */
        float pun_h2 = 0.0f, pun_h3 = 0.0f;
        measure_style(4.0f, true, pun_h2, pun_h3);
        CHECK(tri_h2_db > tri_h3_db + 3.0f && pen_h3_db > pen_h2_db + 6.0f && pun_h3 > pen_h3_db + 2.0f,
              "Decapitate5: Triode T has H2 > H3, Pentode P has H3 > H2, PUNISH boosts harmonics");
    }

    /* 8. #36 SubHarmonic-BassForge: 90 Hz input -> generates clean 45 Hz (-1 Oct) & cuts < 20 Hz */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_sb;
    CHECK(load_inst("SubHarmonic-BassForge", sh_sb), "init SubHarmonic-BassForge");
    {
        sh_sb->set_param(0u, 1.0f);  /* -1 Oct */
        sh_sb->set_param(1u, 0.0f);  /* -2 Oct off */
        sh_sb->set_param(2u, 90.0f);
        sh_sb->set_param(4u, 24.0f); /* 24 Hz guard */
        std::vector<float> cap;
        for (int b = 0; b < 32; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                in_l[i] = in_r[i] = 0.45f * static_cast<float>(std::sin(2.0 * 3.14159265 * 90.0 * t));
            }
            sh_sb->process_rt(in_p, out_p, 2u, kBlk);
            if (b >= 16) cap.insert(cap.end(), out_l.begin(), out_l.end());
        }
        const float sub45  = goertzel_mag(cap.data(), static_cast<uint32_t>(cap.size()), 45.0f, static_cast<float>(kSr));
        const float sub15  = goertzel_mag(cap.data(), static_cast<uint32_t>(cap.size()), 15.0f, static_cast<float>(kSr));
        CHECK(sub45 > 0.08f && sub45 > sub15 * 4.0f, "SubHarmonic generates 45 Hz (-1 Oct) & guards < 20 Hz");
    }

    /* 9. #37 AmpForge-StageRigCapture: Strobe Tuner (<0.5c) + ChronoSSM 0-smp + AmpCapture Match (>= 12 dB) */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_amp;
    CHECK(load_inst("AmpForge-StageRigCapture", sh_amp), "init AmpForge-StageRigCapture");
    float tuner_err_c = 99.0f, cap_match_db = 0.0f;
    {
        CHECK(sh_amp->current_latency_samples() == 0u, "AmpForge Stage Mode latency == 0");
        /* 9a. Strobe Tuner accuracy on 440.0 Hz */
        for (int b = 0; b < 12; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                in_l[i] = in_r[i] = 0.50f * static_cast<float>(std::sin(2.0 * 3.14159265358979 * 440.0 * t));
            }
            sh_amp->process_rt(in_p, out_p, 2u, kBlk);
        }
        tuner_err_c = std::fabs(sh_amp->telemetry_data()[1]);

        /* 9b. AmpCapture Profiler: learn hardware nonlinear curve f(x) = tanh(2.4*x + 0.35*x^2) - 0.05 */
        auto hw_amp = [](float x) noexcept { return std::tanh(2.4f * x + 0.35f * x * x) - 0.05f; };
        sh_amp->set_param(5u, 1.0f); /* capture_learn ON */
        sh_amp->set_param(6u, 0.0f);
        for (int b = 0; b < 80; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                const float di = 0.45f * static_cast<float>(std::sin(2.0 * 3.14159265 * 196.0 * t)) +
                                 0.30f * static_cast<float>(std::sin(2.0 * 3.14159265 * 415.0 * t));
                sc_l[i] = sc_r[i] = di;
                in_l[i] = in_r[i] = hw_amp(di);
            }
            sh_amp->process_rt(in_p, out_p, 2u, kBlk, 0u, sc_p);
        }
        /* Switch to Capture Inference & evaluate RMSE improvement vs raw DI */
        sh_amp->set_param(5u, 0.0f); /* learn OFF */
        sh_amp->set_param(6u, 1.0f); /* capture_on ON */
        double err_di_sq = 0.0, err_cap_sq = 0.0;
        for (int b = 0; b < 8; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                const float di = 0.45f * static_cast<float>(std::sin(2.0 * 3.14159265 * 220.0 * t)) +
                                 0.30f * static_cast<float>(std::sin(2.0 * 3.14159265 * 554.0 * t));
                in_l[i] = in_r[i] = di;
            }
            sh_amp->process_rt(in_p, out_p, 2u, kBlk);
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const float tgt = hw_amp(in_l[i]);
                const double d0 = static_cast<double>(tgt - in_l[i]);
                const double d1 = static_cast<double>(tgt - out_l[i]);
                err_di_sq  += d0 * d0;
                err_cap_sq += d1 * d1;
            }
        }
        cap_match_db = calc_db(static_cast<float>(std::sqrt(err_di_sq))) - calc_db(static_cast<float>(std::sqrt(err_cap_sq)));
        CHECK(tuner_err_c < 0.5f && cap_match_db >= 12.0f,
              "AmpForge Strobe Tuner < 0.5 cents & AmpCapture Match >= 12 dB RMSE gain");
    }

    /* 10. #38 Dimension-Chorus2290: Side RMS > -20 dBFS on mono input & Mono Sum Loss < 1.0 dB */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_dim;
    CHECK(load_inst("Dimension-Chorus2290", sh_dim), "init Dimension-Chorus2290");
    {
        sh_dim->set_param(0u, 0.0f); /* Dimension SDD-320 */
        sh_dim->set_param(1u, 4.0f); /* Mode 4 */
        sh_dim->set_param(5u, 0.70f);
        for (int b = 0; b < 24; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                in_l[i] = in_r[i] = 0.40f * static_cast<float>(std::sin(2.0 * 3.14159265 * 440.0 * t));
            }
            sh_dim->process_rt(in_p, out_p, 2u, kBlk);
        }
        std::vector<float> side(kBlk), mid(kBlk);
        for (uint32_t i = 0u; i < kBlk; ++i) {
            side[i] = 0.5f * (out_l[i] - out_r[i]);
            mid[i]  = 0.5f * (out_l[i] + out_r[i]);
        }
        const float side_db = calc_db(calc_rms(side.data(), kBlk));
        const float mono_diff = std::fabs(calc_db(calc_rms(in_l.data(), kBlk)) - calc_db(calc_rms(mid.data(), kBlk)));
        CHECK(side_db > -20.0f && mono_diff < 1.0f, "Dimension-Chorus2290 wide Side (> -20 dBFS) & Mono-Safe (< 1.0 dB)");
    }

    /* 11. #39 RhythmMod-Rack: Groove BPM=120 sync + Leslie Horn accelerates faster than Drum */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_rm;
    CHECK(load_inst("RhythmMod-Rack", sh_rm), "init RhythmMod-Rack");
    {
        CfxGrooveContext gr{};
        gr.bpm = 120.0f; gr.swing_pct = 55.0f;
        sh_rm->set_param(0u, 3.0f); /* Tremolator */
        sh_rm->set_param(2u, 2.0f); /* 8th notes = 4.0 Hz @ 120 BPM */
        std::fill(in_l.begin(), in_l.end(), 0.5f); std::fill(in_r.begin(), in_r.end(), 0.5f);
        sh_rm->process_rt(in_p, out_p, 2u, kBlk, 0u, nullptr, nullptr, nullptr, &gr);
        const float lfo_hz = sh_rm->telemetry_data()[3];

        /* Switch to Rotary Leslie 3D Fast and verify Horn accelerates faster than Drum */
        sh_rm->set_param(0u, 2.0f); /* Leslie */
        sh_rm->set_param(4u, 1.0f); /* Fast */
        for (int b = 0; b < 60; ++b) { /* ~0.32 s */
            sh_rm->process_rt(in_p, out_p, 2u, kBlk, 0u, nullptr, nullptr, nullptr, &gr);
        }
        const float horn_hz = sh_rm->telemetry_data()[0];
        const float drum_hz = sh_rm->telemetry_data()[1];
        CHECK(std::fabs(lfo_hz - 4.0f) < 0.05f && horn_hz > drum_hz + 1.5f,
              "RhythmMod-Rack syncs 120 BPM (4.0 Hz) & Leslie Horn accelerates faster than heavy Drum");
    }

    /* 12. Full 11-plugin Wave 3 chain Hard-RT zero-allocation check (rt_alloc == 0!) */
    daw::cfx::CfxShellInstance *chain[11] = {
        sh_vm.get(), sh_zt.get(), sh_hm8.get(), sh_af.get(), sh_voc.get(),
        sh_tm.get(), sh_dc.get(), sh_sb.get(), sh_amp.get(), sh_dim.get(), sh_rm.get()
    };
    std::fill(in_l.begin(), in_l.end(), 0.2f); std::fill(in_r.begin(), in_r.end(), 0.2f);
    g_rt_allocs.store(0u, std::memory_order_relaxed);
    g_rt_guard.store(true, std::memory_order_release);
    for (int b = 0; b < 16; ++b) {
        for (auto *sh : chain) sh->process_rt(in_p, out_p, 2u, kBlk);
    }
    g_rt_guard.store(false, std::memory_order_release);
    const uint64_t rt_alloc = g_rt_allocs.load(std::memory_order_relaxed);
    CHECK(rt_alloc == 0u, "Wave 3 11-plugin chain executes with rt_alloc == 0");

    std::printf("PASS cfx_wave3_vocal_analog_amp11: capsules=%zu zt_hz=%.2f af_mono=%.3fdB tri_h2_h3=%.1f/%.1fdB pen_h2_h3=%.1f/%.1fdB tuner_c=%.3f cap_match=+%.1fdB rt_alloc=%llu fail=%d\n",
                scanned.size(), zt_out_hz, af_mono_loss_db, tri_h2_db, tri_h3_db, pen_h2_db, pen_h3_db,
                tuner_err_c, cap_match_db, static_cast<unsigned long long>(rt_alloc), g_fail);
    return (g_fail == 0) ? 0 : 1;
}
