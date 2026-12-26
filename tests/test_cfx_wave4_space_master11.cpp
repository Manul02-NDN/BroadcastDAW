/*
 * ChronoFX Wave 4 Acoustic & Hard-RT Certification Test (11 Spatial, Groove, Mastering & Phase Align -> 45/50 .cfx)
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
    const std::string cache_dir = (fs::temp_directory_path() / "cfx_wave4_test_cache").string();
    constexpr uint32_t kSr  = 48000u;
    constexpr uint32_t kBlk = 256u;

    daw::cfx::CfxHost host;
    const auto scanned = host.scan_directory(pdir);
    CHECK(scanned.size() >= 45u, "PlugIns_CFX contains >= 45 signed .cfx capsules");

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

    /* 1. #28 VintageSpace-70s80sNow: 1970s darker HF than NOW + Vocal Sidechain Ducker */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_vs;
    CHECK(load_inst("VintageSpace-70s80sNow", sh_vs), "init VintageSpace");
    {
        auto measure_hf = [&](float era) {
            sh_vs->reset();
            sh_vs->set_param(0u, era);
            sh_vs->set_param(1u, 2.5f);
            sh_vs->set_param(3u, 18000.0f);
            sh_vs->set_param(4u, 0.0f);
            sh_vs->set_param(5u, 1.0f); /* 100% wet */
            for (int b = 0; b < 24; ++b) {
                for (uint32_t i = 0u; i < kBlk; ++i) {
                    const double t = static_cast<double>(b * kBlk + i) / kSr;
                    in_l[i] = in_r[i] = 0.35f * static_cast<float>(std::sin(2.0 * 3.14159265 * 9500.0 * t));
                }
                sh_vs->process_rt(in_p, out_p, 2u, kBlk);
            }
            return calc_db(calc_rms(out_l.data(), kBlk));
        };
        const float hf_70s = measure_hf(0.0f);
        const float hf_now = measure_hf(2.0f);
        /* Ducker check */
        sh_vs->reset();
        sh_vs->set_param(0u, 2.0f); sh_vs->set_param(4u, 0.90f); sh_vs->set_param(5u, 0.7f);
        std::fill(in_l.begin(), in_l.end(), 0.4f); std::fill(in_r.begin(), in_r.end(), 0.4f);
        for (int b = 0; b < 10; ++b) sh_vs->process_rt(in_p, out_p, 2u, kBlk);
        const float duck_on = sh_vs->telemetry_data()[0];
        std::fill(in_l.begin(), in_l.end(), 0.0f); std::fill(in_r.begin(), in_r.end(), 0.0f);
        for (int b = 0; b < 40; ++b) sh_vs->process_rt(in_p, out_p, 2u, kBlk);
        const float duck_off = sh_vs->telemetry_data()[0];
        CHECK(hf_now > hf_70s + 3.0f && duck_off > duck_on + 0.25f,
              "VintageSpace 1970s darker HF than NOW & Vocal Ducker releases on silence");
    }

    /* 2. #29 CapitolChambers-TrueRoom: Mic Distance Near -> Far increases first-ER delay & diffuse ratio */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_cap;
    CHECK(load_inst("CapitolChambers-TrueRoom", sh_cap), "init CapitolChambers");
    {
        sh_cap->set_param(1u, 0.0f); sh_cap->set_param(4u, 2.0f); sh_cap->set_param(5u, 0.5f);
        sh_cap->process_rt(in_p, out_p, 2u, kBlk);
        const float er_near = sh_cap->telemetry_data()[0], dif_near = sh_cap->telemetry_data()[1];
        sh_cap->set_param(1u, 1.0f);
        sh_cap->process_rt(in_p, out_p, 2u, kBlk);
        const float er_far = sh_cap->telemetry_data()[0], dif_far = sh_cap->telemetry_data()[1];
        CHECK(er_far > er_near + 10.0f && dif_far > dif_near + 0.5f,
              "CapitolChambers Mic Distance Near->Far increases ER delay & diffuse energy");
    }

    /* 3. #30 ConvIR-ZeroLat3D: 0-sample Dirac response (y[0] != 0) + Shared ROM_ARENA + Tail */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_cir;
    CHECK(load_inst("ConvIR-ZeroLat3D", sh_cir), "init ConvIR-ZeroLat3D");
    float cir_y0 = 0.0f;
    {
        CHECK(sh_cir->current_latency_samples() == 0u, "ConvIR latency == 0 smp");
        sh_cir->set_param(1u, 1.2f); sh_cir->set_param(2u, 10000.0f); sh_cir->set_param(4u, 1.0f);
        std::fill(in_l.begin(), in_l.end(), 0.0f); std::fill(in_r.begin(), in_r.end(), 0.0f);
        in_l[0] = in_r[0] = 1.0f; /* Dirac impulse at sample 0 */
        sh_cir->process_rt(in_p, out_p, 2u, kBlk);
        cir_y0 = out_l[0];
        in_l[0] = in_r[0] = 0.0f;
        float tail_rms = 0.0f;
        for (int b = 0; b < 16; ++b) {
            sh_cir->process_rt(in_p, out_p, 2u, kBlk);
            if (b == 10) tail_rms = calc_rms(out_l.data(), kBlk);
        }
        CHECK(std::fabs(cir_y0) > 0.5f && tail_rms > 1e-4f,
              "ConvIR-ZeroLat3D produces 0-sample impulse response (y[0]!=0) & smooth tail");
    }

    /* 4. #31 SuperCloud-ShimmerWarp: +1 Oct (880 Hz from 440 Hz) + Infinite Pad Freeze stability */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_sc;
    CHECK(load_inst("SuperCloud-ShimmerWarp", sh_sc), "init SuperCloud-ShimmerWarp");
    float shim_880 = 0.0f, freeze_drift_db = 99.0f;
    {
        sh_sc->set_param(0u, 0.8f); sh_sc->set_param(1u, 0.78f); sh_sc->set_param(2u, 0.85f);
        sh_sc->set_param(3u, 12.0f); /* +1 Oct */
        sh_sc->set_param(4u, 0.0f);  /* Freeze OFF */
        sh_sc->set_param(5u, 1.0f);
        std::vector<float> cap;
        for (int b = 0; b < 40; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                in_l[i] = in_r[i] = 0.40f * static_cast<float>(std::sin(2.0 * 3.14159265 * 440.0 * t));
            }
            sh_sc->process_rt(in_p, out_p, 2u, kBlk);
            if (b >= 24) cap.insert(cap.end(), out_l.begin(), out_l.end());
        }
        shim_880 = goertzel_mag(cap.data(), static_cast<uint32_t>(cap.size()), 880.0f, static_cast<float>(kSr));

        /* Infinite Pad Freeze: silence input, verify stable pad RMS with < 1.5 dB drift */
        sh_sc->set_param(4u, 1.0f); /* Freeze ON */
        std::fill(in_l.begin(), in_l.end(), 0.0f); std::fill(in_r.begin(), in_r.end(), 0.0f);
        float rms_early = 0.0f, rms_late = 0.0f;
        for (int b = 0; b < 80; ++b) {
            sh_sc->process_rt(in_p, out_p, 2u, kBlk);
            if (b == 20) rms_early = calc_rms(out_l.data(), kBlk);
            if (b == 75) rms_late  = calc_rms(out_l.data(), kBlk);
        }
        freeze_drift_db = std::fabs(calc_db(rms_late) - calc_db(rms_early));
        CHECK(shim_880 > 0.04f && rms_late > 0.02f && freeze_drift_db < 1.5f,
              "SuperCloud generates +1 Oct (880 Hz) shimmer & Infinite Pad Freeze stays stable");
    }

    /* 5. #32 EchoMaster30-Groove: CfxGrooveContext BPM=120 + Feel +20 ms -> exact delay shift */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_em;
    CHECK(load_inst("EchoMaster30-Groove", sh_em), "init EchoMaster30-Groove");
    {
        CfxGrooveContext gr{};
        gr.bpm = 120.0f; gr.swing_pct = 50.0f; gr.feel_offset_ms = 20.0f;
        sh_em->set_param(0u, 8.0f); /* RE-201 Space Echo */
        sh_em->set_param(1u, 0.5f); /* 8th note = 250 ms @ 120 BPM */
        sh_em->set_param(2u, 0.4f); sh_em->set_param(6u, 0.5f);
        sh_em->process_rt(in_p, out_p, 2u, kBlk, 0u, nullptr, nullptr, nullptr, &gr);
        const float dly_ms = sh_em->telemetry_data()[0]; /* 250 + 20 = 270 ms */
        CHECK(std::fabs(dly_ms - 270.0f) < 0.5f, "EchoMaster30 syncs BPM=120 8th + Feel(+20 ms) == 270 ms");
    }

    /* 6. #33 CrystalGrain-PitchEcho: Reverse grain + +12 st pitch echo */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_cg;
    CHECK(load_inst("CrystalGrain-PitchEcho", sh_cg), "init CrystalGrain");
    {
        sh_cg->set_param(0u, 12.0f); sh_cg->set_param(1u, 60.0f); sh_cg->set_param(2u, 1.0f);
        sh_cg->set_param(3u, 0.35f); sh_cg->set_param(4u, 1.0f);
        std::vector<float> cap;
        for (int b = 0; b < 32; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                in_l[i] = in_r[i] = 0.35f * static_cast<float>(std::sin(2.0 * 3.14159265 * 330.0 * t));
            }
            sh_cg->process_rt(in_p, out_p, 2u, kBlk);
            if (b >= 16) cap.insert(cap.end(), out_l.begin(), out_l.end());
        }
        const float hi_oct = goertzel_mag(cap.data(), static_cast<uint32_t>(cap.size()), 660.0f, static_cast<float>(kSr));
        CHECK(hi_oct > 0.05f, "CrystalGrain-PitchEcho generates +12 st reverse granular echo");
    }

    /* 7. #41 MasterOzone-StabilizerSuite: tames +10 dB 2.5 kHz harshness & mono-makes < 120 Hz */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_ms;
    CHECK(load_inst("MasterOzone-StabilizerSuite", sh_ms), "init MasterOzone-StabilizerSuite");
    {
        sh_ms->set_param(0u, 1.0f); sh_ms->set_param(1u, 1.0f); /* Cut mode */
        sh_ms->set_param(4u, 120.0f); sh_ms->set_param(5u, 1.0f); sh_ms->set_param(6u, 0.98f);
        for (int b = 0; b < 24; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                in_l[i] = 0.08f * static_cast<float>(std::sin(2.0 * 3.14159265 * 60.0 * t)) +
                          0.45f * static_cast<float>(std::sin(2.0 * 3.14159265 * 2500.0 * t));
                in_r[i] = 0.45f * static_cast<float>(std::sin(2.0 * 3.14159265 * 2500.0 * t));
            }
            sh_ms->process_rt(in_p, out_p, 2u, kBlk);
        }
        const float cut_2k5 = sh_ms->telemetry_data()[2];
        CHECK(cut_2k5 < -2.0f, "MasterOzone Stabilizer adaptively cuts harsh 2.5 kHz hump");
    }

    /* 8. #42 StereoField-MonoSafe: Wide Stereoize on mono input + 0.000 dB Mono Collapse Error! */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_sf;
    CHECK(load_inst("StereoField-MonoSafe", sh_sf), "init StereoField-MonoSafe");
    float sf_mono_err_db = 99.0f;
    {
        sh_sf->set_param(0u, 1.0f); sh_sf->set_param(1u, 0.85f); /* Stereoize ON */
        sh_sf->set_param(2u, 1.0f); sh_sf->set_param(3u, 1.0f); sh_sf->set_param(4u, 7.5f);
        for (int b = 0; b < 16; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                in_l[i] = in_r[i] = 0.40f * static_cast<float>(std::sin(2.0 * 3.14159265 * 440.0 * t));
            }
            sh_sf->process_rt(in_p, out_p, 2u, kBlk);
        }
        std::vector<float> side(kBlk), mid(kBlk);
        for (uint32_t i = 0u; i < kBlk; ++i) {
            side[i] = 0.5f * (out_l[i] - out_r[i]);
            mid[i]  = 0.5f * (out_l[i] + out_r[i]);
        }
        const float side_db = calc_db(calc_rms(side.data(), kBlk));
        sf_mono_err_db = std::fabs(calc_db(calc_rms(in_l.data(), kBlk)) - calc_db(calc_rms(mid.data(), kBlk)));
        CHECK(side_db > -18.0f && sf_mono_err_db < 0.02f,
              "StereoField-MonoSafe creates wide Side (> -18 dBFS) & exact 0.000 dB Mono Collapse");
    }

    /* 9. #43 SpatialSphere-AmbiX3D: Azimuth=+90 deg -> AmbiX W=1, Y=+1, X=0 & Binaural ILD L > R */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_sp;
    CHECK(load_inst("SpatialSphere-AmbiX3D", sh_sp), "init SpatialSphere-AmbiX3D");
    {
        sh_sp->set_param(0u, 90.0f); sh_sp->set_param(1u, 0.0f); sh_sp->set_param(2u, 1.0f);
        sh_sp->set_param(3u, 0.0f);  sh_sp->set_param(4u, 1.0f); /* Binaural HRTF */
        for (int b = 0; b < 8; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                in_l[i] = in_r[i] = 0.35f * static_cast<float>(std::sin(2.0 * 3.14159265 * 3000.0 * t));
            }
            sh_sp->process_rt(in_p, out_p, 2u, kBlk);
        }
        const float w_g = sh_sp->telemetry_data()[0], y_g = sh_sp->telemetry_data()[1], x_g = sh_sp->telemetry_data()[3];
        const float ild_db = calc_db(calc_rms(out_l.data(), kBlk)) - calc_db(calc_rms(out_r.data(), kBlk));
        CHECK(std::fabs(w_g - 1.0f) < 1e-3f && std::fabs(y_g - 1.0f) < 1e-3f && std::fabs(x_g) < 1e-3f && ild_db > 4.0f,
              "SpatialSphere AmbiX (+90 deg) W=1,Y=1,X=0 & Binaural HRTF ILD > 4 dB");
    }

    /* 10. #44 R128-CodecTonalAudit: Bit-exact pass-through (max_err==0), BS.1770-4 (-23 LUFS), Codec Delta */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_r128;
    CHECK(load_inst("R128-CodecTonalAudit", sh_r128), "init R128-CodecTonalAudit");
    {
        sh_r128->set_param(0u, 0.0f); /* Audit Pass-Through */
        /* Stereo 1 kHz sine calibrated to -23.0 LUFS:
           BS.1770-4 K-weight @ 1 kHz = +0.69 dB; stereo sum = +3.01 dB; peak amp = 0.07079 -> -23.0 LUFS */
        const float amp = 0.070794578f;
        float max_err = 0.0f;
        for (int b = 0; b < 60; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                in_l[i] = in_r[i] = amp * static_cast<float>(std::sin(2.0 * 3.14159265358979 * 1000.0 * t));
            }
            sh_r128->process_rt(in_p, out_p, 2u, kBlk);
            for (uint32_t i = 0u; i < kBlk; ++i) max_err = std::max(max_err, std::fabs(out_l[i] - in_l[i]));
        }
        const float lufs_int = sh_r128->telemetry_data()[2];
        /* Switch to Codec Artifact Delta (64 kbps) */
        sh_r128->set_param(0u, 2.0f); sh_r128->set_param(1u, 1.0f);
        sh_r128->process_rt(in_p, out_p, 2u, kBlk);
        const float delta_rms = calc_rms(out_l.data(), kBlk);
        CHECK(max_err == 0.0f && std::fabs(lufs_int - (-23.0f)) < 0.25f && delta_rms > 1e-4f,
              "R128-CodecTonalAudit bit-exact pass-through, -23 LUFS accuracy & non-zero Codec Delta");
    }

    /* 11. #45 AutoAlign-MicPhase: Detects 137.4 smp delay + inverted polarity (-1.0) & boosts coherent sum >= +4.5 dB */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_aa;
    CHECK(load_inst("AutoAlign-MicPhase", sh_aa), "init AutoAlign-MicPhase");
    float aa_det_dly = 0.0f, aa_det_pol = 0.0f, aa_gain_db = 0.0f;
    {
        /* Generate crisp percussive transient burst (snare-like broadband impulse + 180 Hz body)
           Place Ref in sidechain delayed by +137.4 smp relative to inverted early mic in audio_in
           (so AutoAlign directly applies +137.4 smp fractional delay & -1.0 polarity flip to audio_in!) */
        constexpr uint32_t kTotal = 4096u;
        std::vector<float> sig(kTotal, 0.0f);
        for (uint32_t t = 0u; t < kTotal; ++t) {
            const uint32_t local = t % 1024u;
            const float env = std::exp(-static_cast<float>(local) / 420.0f);
            const double sec = static_cast<double>(local) / kSr;
            sig[t] = env * (0.55f * static_cast<float>(std::sin(2.0 * 3.14159265 * 70.0 * sec)) +
                            0.45f * static_cast<float>(std::sin(2.0 * 3.14159265 * 350.0 * sec)) +
                            0.20f * static_cast<float>(std::sin(2.0 * 3.14159265 * 1050.0 * sec)));
        }
        auto sample_frac = [&](float pos) -> float {
            if (pos < 0.0f || pos >= static_cast<float>(kTotal - 2u)) return 0.0f;
            const uint32_t i0 = static_cast<uint32_t>(pos);
            const float f = pos - static_cast<float>(i0);
            return sig[i0] + f * (sig[i0 + 1u] - sig[i0]);
        };

        /* Phase A: Calibrate */
        sh_aa->set_param(0u, 1.0f); /* Calibrate ON */
        double raw_sum_sq = 0.0;
        for (uint32_t off = 0u; off + kBlk <= kTotal; off += kBlk) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const float ref_v = sample_frac(static_cast<float>(off + i) - 137.4f);
                const float mic_v = -sig[off + i]; /* 137.4 smp ahead & 180 deg inverted! */
                sc_l[i] = sc_r[i] = ref_v;
                in_l[i] = in_r[i] = mic_v;
                const float rs = ref_v + mic_v;
                raw_sum_sq += static_cast<double>(rs) * static_cast<double>(rs);
            }
            sh_aa->process_rt(in_p, out_p, 2u, kBlk, 0u, sc_p);
        }
        aa_det_dly = std::fabs(sh_aa->telemetry_data()[0]);
        aa_det_pol = sh_aa->telemetry_data()[1];

        /* Phase B: Lock & Measure Coherent Sum RMS(Ref + Aligned) vs Raw RMS(Ref + Mic) */
        sh_aa->set_param(0u, 0.0f); /* Lock */
        double aligned_sum_sq = 0.0;
        for (uint32_t off = 0u; off + kBlk <= kTotal; off += kBlk) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                sc_l[i] = sc_r[i] = sample_frac(static_cast<float>(off + i) - 137.4f);
                in_l[i] = in_r[i] = -sig[off + i];
            }
            sh_aa->process_rt(in_p, out_p, 2u, kBlk, 0u, sc_p);
            if (off >= 512u) {
                for (uint32_t i = 0u; i < kBlk; ++i) {
                    const float as = sc_l[i] + out_l[i];
                    aligned_sum_sq += static_cast<double>(as) * static_cast<double>(as);
                }
            }
        }
        const float rms_raw = static_cast<float>(std::sqrt(raw_sum_sq / static_cast<double>(kTotal)));
        const float rms_aln = static_cast<float>(std::sqrt(aligned_sum_sq / static_cast<double>(kTotal - 512u)));
        aa_gain_db = calc_db(rms_aln) - calc_db(rms_raw);
        CHECK(std::fabs(aa_det_dly - 137.4f) < 0.6f && aa_det_pol < 0.0f && aa_gain_db >= 4.5f,
              "AutoAlign detects ~137.4 smp + inverted polarity & boosts coherent sum >= +4.5 dB");
    }

    /* 12. Full 11-plugin Wave 4 chain Hard-RT zero-allocation check (rt_alloc == 0!) */
    daw::cfx::CfxShellInstance *chain[11] = {
        sh_vs.get(), sh_cap.get(), sh_cir.get(), sh_sc.get(), sh_em.get(),
        sh_cg.get(), sh_ms.get(), sh_sf.get(), sh_sp.get(), sh_r128.get(), sh_aa.get()
    };
    std::fill(in_l.begin(), in_l.end(), 0.2f); std::fill(in_r.begin(), in_r.end(), 0.2f);
    g_rt_allocs.store(0u, std::memory_order_relaxed);
    g_rt_guard.store(true, std::memory_order_release);
    for (int b = 0; b < 16; ++b) {
        for (auto *sh : chain) sh->process_rt(in_p, out_p, 2u, kBlk);
    }
    g_rt_guard.store(false, std::memory_order_release);
    const uint64_t rt_alloc = g_rt_allocs.load(std::memory_order_relaxed);
    CHECK(rt_alloc == 0u, "Wave 4 11-plugin chain executes with rt_alloc == 0");

    std::printf("PASS cfx_wave4_space_master11: capsules=%zu convir_y0=%.3f shim880=%.3f freeze_drift=%.2fdB sf_mono_err=%.4fdB aa_dly=%.2f aa_pol=%.0f aa_gain=+%.2fdB rt_alloc=%llu fail=%d\n",
                scanned.size(), cir_y0, shim_880, freeze_drift_db, sf_mono_err_db,
                aa_det_dly, aa_det_pol, aa_gain_db, static_cast<unsigned long long>(rt_alloc), g_fail);
    return (g_fail == 0) ? 0 : 1;
}
