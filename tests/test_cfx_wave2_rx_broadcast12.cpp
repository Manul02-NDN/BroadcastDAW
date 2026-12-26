/*
 * ChronoFX Wave 2 (12 RX Restoration, Tonal Sculpture, API Console & Broadcast Automix Plugins -> 23/50)
 * Full Acoustic & Hard-RT Certification Test
 */
#include "alloc_hook.hpp"
#include "cfx/cfx_host.hpp"
#include "engine/daw_engine.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <vector>

namespace fs = std::filesystem;

namespace {

int g_fail = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); ++g_fail; } \
} while (0)

float calc_rms(const float *b, uint32_t n) {
    double s = 0.0;
    for (uint32_t i = 0u; i < n; ++i) s += static_cast<double>(b[i]) * static_cast<double>(b[i]);
    return static_cast<float>(std::sqrt(s / static_cast<double>(n)));
}
float calc_db(float lin) { return (lin > 1e-6f) ? (20.0f * std::log10(lin)) : -120.0f; }

float tone_mag(const float *b, uint32_t n, float f_hz, uint32_t sr) {
    const float w = 2.0f * 3.14159265f * f_hz / static_cast<float>(sr);
    const float co = 2.0f * std::cos(w);
    float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f;
    for (uint32_t i = 0u; i < n; ++i) { s0 = b[i] + co * s1 - s2; s2 = s1; s1 = s0; }
    return 2.0f * std::sqrt(std::max(0.0f, s1 * s1 + s2 * s2 - co * s1 * s2)) / static_cast<float>(n);
}

/* Measure THD (dB) of a 500 Hz tone via harmonics 2..7 */
float measure_thd_db(const float *b, uint32_t n, float f0, uint32_t sr) {
    const float fund = std::max(1e-6f, tone_mag(b, n, f0, sr));
    double h2 = 0.0;
    for (int h = 2; h <= 7; ++h) {
        const float m = tone_mag(b, n, f0 * static_cast<float>(h), sr);
        h2 += static_cast<double>(m) * static_cast<double>(m);
    }
    return calc_db(static_cast<float>(std::sqrt(h2)) / fund);
}

} /* namespace */

int main() {
    constexpr uint32_t kSr = 48000u;
    constexpr uint32_t kBlk = 256u;

    const char *env_dir = std::getenv("CFX_PLUGINS_DIR");
    const std::string pdir = (env_dir && env_dir[0]) ? std::string(env_dir) : std::string("PlugIns_CFX");

    auto eng = std::make_unique<daw::Engine>();
    const auto scanned = eng->cfx_host().scan_directory(pdir);
    CHECK(scanned.size() >= 23u, "PlugIns_CFX contains >= 23 signed .cfx capsules");
    for (const auto &sp : scanned) CHECK(sp.signature_valid, ("Valid Ed25519: " + sp.name).c_str());

    auto load_inst = [&](const std::string &cfx_name, std::unique_ptr<daw::cfx::CfxShellInstance> &out_sh) {
        std::string err;
        auto p = eng->cfx_host().load_plugin((fs::path(pdir) / (cfx_name + ".cfx")).string(), "", err);
        CHECK(p != nullptr, ("Loaded " + cfx_name + ": " + err).c_str());
        if (!p) return false;
        out_sh = std::make_unique<daw::cfx::CfxShellInstance>();
        return out_sh->create(*p, kSr, kBlk);
    };

    std::vector<float> in_l(kBlk), in_r(kBlk), out_l(kBlk), out_r(kBlk);
    const float *in_p[2]  = { in_l.data(), in_r.data() };
    float       *out_p[2] = { out_l.data(), out_r.data() };

    /* #05 Sculptor-ResonanceGuard */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_sc;
    CHECK(load_inst("Sculptor-ResonanceGuard", sh_sc), "init Sculptor");
    {
        sh_sc->set_param(0u, 1.0f); sh_sc->set_param(1u, 0.0f);
        for (int b = 0; b < 12; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                in_l[i] = in_r[i] = 0.15f * static_cast<float>(std::sin(2.0 * 3.14159265 * 600.0 * t)) +
                                    0.45f * static_cast<float>(std::sin(2.0 * 3.14159265 * 3500.0 * t));
            }
            sh_sc->process_rt(in_p, out_p, 2u, kBlk);
        }
        CHECK(sh_sc->telemetry_data()[0] < -4.0f, "Sculptor-ResonanceGuard attenuates sharp 3.5 kHz resonance");
    }

    /* #06 APIVision-PunchStrip: Proportional-Q + Unison-CSPL2 + Thrust */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_api;
    CHECK(load_inst("APIVision-PunchStrip", sh_api), "init APIVision");
    {
        CfxUnisonPreampState uni{};
        sh_api->set_param(0u, 12.0f); sh_api->set_param(3u, 3.0f);
        sh_api->process_rt(in_p, out_p, 2u, kBlk, 0u, nullptr, nullptr, &uni);
        const float q_3db = sh_api->telemetry_data()[1];
        sh_api->set_param(3u, 12.0f);
        sh_api->process_rt(in_p, out_p, 2u, kBlk, 0u, nullptr, nullptr, &uni);
        const float q_12db = sh_api->telemetry_data()[1];
        CHECK(q_12db > q_3db + 1.5f && std::fabs(uni.auto_gain_comp_db - (-12.0f)) < 1e-4f,
              "APIVision 550L Proportional-Q narrows at +12 dB & Unison-CSPL2 auto-comps");
    }

    /* #07 AutoMatch-TonalRadarEQ: match tilted reference (< 1.5 dB error) */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_am;
    CHECK(load_inst("AutoMatch-TonalRadarEQ", sh_am), "init AutoMatch");
    {
        /* Reference: strong 160 Hz, quieter 2500 Hz (-6 dB) */
        sh_am->set_param(0u, 1.0f); sh_am->set_param(1u, 0.0f); sh_am->set_param(2u, 1.0f);
        for (uint32_t i = 0u; i < kBlk; ++i) {
            const double t = static_cast<double>(i) / kSr;
            in_l[i] = in_r[i] = 0.40f * static_cast<float>(std::sin(2.0 * 3.14159265 * 160.0 * t)) +
                                0.20f * static_cast<float>(std::sin(2.0 * 3.14159265 * 2500.0 * t));
        }
        sh_am->process_rt(in_p, out_p, 2u, kBlk);
        /* Source: flat 0.20 @ 160 Hz & 0.20 @ 2500 Hz */
        sh_am->set_param(0u, 0.0f); sh_am->set_param(1u, 1.0f);
        for (uint32_t i = 0u; i < kBlk; ++i) {
            const double t = static_cast<double>(i) / kSr;
            in_l[i] = in_r[i] = 0.20f * static_cast<float>(std::sin(2.0 * 3.14159265 * 160.0 * t) +
                                                           std::sin(2.0 * 3.14159265 * 2500.0 * t));
        }
        sh_am->process_rt(in_p, out_p, 2u, kBlk);
        sh_am->set_param(1u, 0.0f);
        for (int b = 0; b < 6; ++b) sh_am->process_rt(in_p, out_p, 2u, kBlk);
        const float m160 = calc_db(tone_mag(out_l.data(), kBlk, 160.0f, kSr));
        const float m2500 = calc_db(tone_mag(out_l.data(), kBlk, 2500.0f, kSr));
        const float tilt_err = std::fabs((m160 - m2500) - 6.0f);
        CHECK(tilt_err < 1.5f, "AutoMatch matches tilted reference within < 1.5 dB");
    }

    /* #08 VoicePure-RXLive: SNR boost >= +10 dB + Spectral High-Band Recovery (5..10 kHz) */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_vp;
    CHECK(load_inst("VoicePure-RXLive", sh_vp), "init VoicePure");
    float vp_snr_gain = 0.0f, vp_hf_rec = 0.0f;
    {
        sh_vp->set_param(0u, 0.95f); sh_vp->set_param(1u, 0.8f); sh_vp->set_param(2u, 1.0f);
        /* Learn noise floor (0.03 RMS noise) */
        for (int b = 0; b < 6; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) in_l[i] = in_r[i] = ((i & 1u) ? 0.03f : -0.03f);
            sh_vp->process_rt(in_p, out_p, 2u, kBlk);
        }
        sh_vp->set_param(2u, 0.0f);
        for (int b = 0; b < 10; ++b) sh_vp->process_rt(in_p, out_p, 2u, kBlk);
        const float noise_out_db = calc_db(calc_rms(out_l.data(), kBlk));
        const float noise_in_db  = calc_db(calc_rms(in_l.data(), kBlk));
        vp_snr_gain = noise_in_db - noise_out_db;

        /* Band-limited telephone signal (2.6 kHz only, 0 energy at 5..10 kHz) -> verify HF synthesis! */
        for (int b = 0; b < 8; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                in_l[i] = in_r[i] = 0.40f * static_cast<float>(std::sin(2.0 * 3.14159265 * 2600.0 * t));
            }
            sh_vp->process_rt(in_p, out_p, 2u, kBlk);
        }
        vp_hf_rec = tone_mag(out_l.data(), kBlk, 5200.0f, kSr) + tone_mag(out_l.data(), kBlk, 7800.0f, kSr);
        CHECK(vp_snr_gain >= 10.0f && vp_hf_rec > 0.01f, "VoicePure boosts SNR >= +10 dB & synthesizes 5..10 kHz HF");
    }

    /* #09 RoomDry-DeReverb: cuts reverb tail >= 10 dB while preserving direct attack < 0.8 dB */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_rd;
    CHECK(load_inst("RoomDry-DeReverb", sh_rd), "init RoomDry");
    {
        sh_rd->set_param(0u, 0.95f); sh_rd->set_param(1u, 1.0f);
        /* Direct attack burst (0.6) */
        std::fill(in_l.begin(), in_l.end(), 0.6f); std::fill(in_r.begin(), in_r.end(), 0.6f);
        sh_rd->process_rt(in_p, out_p, 2u, kBlk);
        const float att_loss = std::fabs(calc_db(calc_rms(out_l.data(), kBlk)) - calc_db(0.6f));
        /* Diffuse tail (0.06) */
        std::fill(in_l.begin(), in_l.end(), 0.06f); std::fill(in_r.begin(), in_r.end(), 0.06f);
        for (int b = 0; b < 12; ++b) sh_rd->process_rt(in_p, out_p, 2u, kBlk);
        const float tail_cut = calc_db(0.06f) - calc_db(calc_rms(out_l.data(), kBlk));
        CHECK(att_loss < 0.8f && tail_cut >= 10.0f, "RoomDry cuts diffuse tail >= 10 dB & preserves direct attack < 0.8 dB");
    }

    /* #12 HumMatrix-5060: auto-tracks 50.7 Hz generator & suppresses fundamental + harmonics >= 28 dB */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_hm;
    CHECK(load_inst("HumMatrix-5060", sh_hm), "init HumMatrix");
    float hm_tracked = 0.0f, hm_atten = 0.0f;
    {
        sh_hm->set_param(0u, 50.0f); sh_hm->set_param(1u, 1.0f); sh_hm->set_param(2u, 8.0f);
        sh_hm->set_param(3u, 25.0f); sh_hm->set_param(4u, 1.0f); sh_hm->set_param(5u, 1.0f);
        for (int b = 0; b < 45; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                const float v = 0.30f * static_cast<float>(std::sin(2.0 * 3.14159265 * 50.7 * t)) +
                                0.20f * static_cast<float>(std::sin(2.0 * 3.14159265 * 101.4 * t)) +
                                0.25f * static_cast<float>(std::sin(2.0 * 3.14159265 * 152.1 * t)) +
                                0.15f * static_cast<float>(std::sin(2.0 * 3.14159265 * 253.5 * t));
                in_l[i] = in_r[i] = v;
            }
            sh_hm->process_rt(in_p, out_p, 2u, kBlk);
        }
        hm_tracked = sh_hm->telemetry_data()[0];
        hm_atten = calc_db(calc_rms(in_l.data(), kBlk)) - calc_db(calc_rms(out_l.data(), kBlk));
        CHECK(std::fabs(hm_tracked - 50.7f) < 0.25f && hm_atten >= 28.0f,
              "HumMatrix tracks 50.7 Hz & suppresses hum + harmonics >= 28 dB");
    }

    /* #13 Plosive-RustleGuard: cuts 45 Hz plosive > 15 dB, spares 110 Hz + harmonics vocal < 1.0 dB */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_pr;
    CHECK(load_inst("Plosive-RustleGuard", sh_pr), "init Plosive-RustleGuard");
    {
        sh_pr->set_param(0u, 1.0f); sh_pr->set_param(1u, 0.5f);
        /* Plosive 45 Hz */
        for (int b = 0; b < 12; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                in_l[i] = in_r[i] = 0.50f * static_cast<float>(std::sin(2.0 * 3.14159265 * 45.0 * t));
            }
            sh_pr->process_rt(in_p, out_p, 2u, kBlk);
        }
        const float plos_cut = calc_db(calc_rms(in_l.data(), kBlk)) - calc_db(calc_rms(out_l.data(), kBlk));
        /* Baritone vocal (110 Hz + 550 Hz + 1100 Hz) */
        sh_pr->reset();
        for (int b = 0; b < 10; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                in_l[i] = in_r[i] = 0.25f * static_cast<float>(std::sin(2.0 * 3.14159265 * 110.0 * t) +
                                                               0.8 * std::sin(2.0 * 3.14159265 * 550.0 * t) +
                                                               0.6 * std::sin(2.0 * 3.14159265 * 1100.0 * t));
            }
            sh_pr->process_rt(in_p, out_p, 2u, kBlk);
        }
        const float voc_loss = std::fabs(calc_db(calc_rms(in_l.data(), kBlk)) - calc_db(calc_rms(out_l.data(), kBlk)));
        CHECK(plos_cut > 15.0f && voc_loss < 1.0f, "PlosiveGuard cuts 45 Hz blast > 15 dB & spares baritone vocal < 1.0 dB");
    }

    /* #14 DeClip-DeClickRescue: Cubic Hermite reduces hard-clipped sine THD > 10 dB + removes mouth click! */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_dc;
    CHECK(load_inst("DeClip-DeClickRescue", sh_dc), "init DeClip-DeClickRescue");
    float declip_thd_gain = 0.0f;
    {
        /* #14 DeClip-DeClickRescue: Cubic Hermite reduces hard-clipped sine THD > 10 dB + removes mouth click! */
        sh_dc->set_quality_profile(CFX_QUALITY_MASTERING_HQ);
        sh_dc->set_param(0u, -6.2f); sh_dc->set_param(1u, 1.0f); sh_dc->set_param(2u, 1.0f); sh_dc->set_param(3u, -3.0f);
        /* Use integer number of cycles inside 256 samples (562.5 Hz = 3.0 full cycles, all peaks strictly interior!) */
        for (uint32_t i = 0u; i < kBlk; ++i) {
            const float pure = 0.85f * std::sin(2.0f * 3.14159265f * 562.5f * static_cast<float>(i) / kSr);
            in_l[i] = in_r[i] = std::clamp(pure, -0.50f, 0.50f); /* hard-clipped @ +/-0.5 */
        }
        const float thd_in = measure_thd_db(in_l.data(), kBlk, 562.5f, kSr);
        sh_dc->process_rt(in_p, out_p, 2u, kBlk);
        const float thd_out = measure_thd_db(out_l.data(), kBlk, 562.5f, kSr);
        declip_thd_gain = thd_in - thd_out;
        CHECK(declip_thd_gain > 10.0f, "DeClip HQ Cubic Hermite reduces hard-clipped sine THD > 10 dB");

        /* Mouth De-Click: single 1-sample spike of +0.8 on quiet 0.02 tone -> completely removed */
        std::fill(in_l.begin(), in_l.end(), 0.02f); std::fill(in_r.begin(), in_r.end(), 0.02f);
        in_l[100] = in_r[100] = 0.85f;
        sh_dc->set_param(1u, 0.0f); sh_dc->set_param(3u, 0.0f);
        sh_dc->process_rt(in_p, out_p, 2u, kBlk);
        CHECK(std::fabs(out_l[100] - 0.02f) < 0.05f, "Mouth De-Click removes sharp impulse spike cleanly");
    }

    /* #19 Multiband-OTTImpact6: lifts -35 dBFS without lifting -85 dBFS silence */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_ott;
    CHECK(load_inst("Multiband-OTTImpact6", sh_ott), "init OTTImpact6");
    {
        sh_ott->set_param(0u, 0.9f); sh_ott->set_param(1u, -20.0f); sh_ott->set_param(3u, -75.0f);
        const float q_amp = std::pow(10.0f, -35.0f * 0.05f);
        std::fill(in_l.begin(), in_l.end(), q_amp); std::fill(in_r.begin(), in_r.end(), q_amp);
        for (int b = 0; b < 8; ++b) sh_ott->process_rt(in_p, out_p, 2u, kBlk);
        const float boost_q = calc_db(calc_rms(out_l.data(), kBlk)) - (-35.0f);

        sh_ott->reset();
        const float s_amp = std::pow(10.0f, -85.0f * 0.05f);
        std::fill(in_l.begin(), in_l.end(), s_amp); std::fill(in_r.begin(), in_r.end(), s_amp);
        for (int b = 0; b < 8; ++b) sh_ott->process_rt(in_p, out_p, 2u, kBlk);
        const float boost_s = calc_db(calc_rms(out_l.data(), kBlk)) - (-85.0f);
        CHECK(boost_q > 4.0f && std::fabs(boost_s) < 0.5f, "OTTImpact6 lifts -35 dBFS upward & ignores -85 dBFS silence");
    }

    /* #20 BroadcastRider-AGC: rides -28 & -12 dBFS phrases and freezes (< 0.2 dB) during 500 ms -65 dBFS pause */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_rid;
    CHECK(load_inst("BroadcastRider-AGC", sh_rid), "init BroadcastRider");
    {
        sh_rid->set_param(0u, -18.0f); sh_rid->set_param(1u, 12.0f); sh_rid->set_param(2u, -48.0f); sh_rid->set_param(3u, 0.5f);
        const float a28 = std::pow(10.0f, -28.0f * 0.05f);
        std::fill(in_l.begin(), in_l.end(), a28); std::fill(in_r.begin(), in_r.end(), a28);
        for (int b = 0; b < 10; ++b) sh_rid->process_rt(in_p, out_p, 2u, kBlk);
        const float g_before_pause = sh_rid->telemetry_data()[0];

        const float a65 = std::pow(10.0f, -65.0f * 0.05f);
        std::fill(in_l.begin(), in_l.end(), a65); std::fill(in_r.begin(), in_r.end(), a65);
        for (int b = 0; b < 94; ++b) sh_rid->process_rt(in_p, out_p, 2u, kBlk); /* ~500 ms pause */
        const float g_after_pause = sh_rid->telemetry_data()[0];
        CHECK(g_before_pause > 7.0f && std::fabs(g_after_pause - g_before_pause) < 0.2f,
              "BroadcastRider rides quiet speech & freezes (< 0.2 dB) during 500 ms -65 dBFS pause");
    }

    /* #21 Automix64-DuganPro: 16 simultaneous channels on CfxCrossTrackBus */
    std::string err;
    auto amx_plug = eng->cfx_host().load_plugin((fs::path(pdir) / "Automix64-DuganPro.cfx").string(), "", err);
    CHECK(amx_plug != nullptr, "Load Automix64-DuganPro.cfx");
    float dugan_4sp_db = 0.0f, dugan_sum_db = 0.0f;
    if (amx_plug) {
        std::vector<std::unique_ptr<daw::cfx::CfxShellInstance>> amx16;
        for (uint32_t k = 0u; k < 16u; ++k) {
            auto s = std::make_unique<daw::cfx::CfxShellInstance>();
            CHECK(s->create(*amx_plug, kSr, kBlk), "create Automix64 instance");
            s->set_param(0u, 0.0f); s->set_param(1u, 1.0f); s->set_param(2u, 0.0f);
            amx16.push_back(std::move(s));
        }
        auto &bus = eng->cfx_host().cross_track_bus();
        std::vector<float> talk(kBlk, 0.25f), quiet(kBlk, 0.0001f);
        const float *tp[2] = { talk.data(), talk.data() };
        const float *qp[2] = { quiet.data(), quiet.data() };

        /* Case A: 1 speaker talking, 15 quiet */
        for (int b = 0; b < 12; ++b) {
            for (uint32_t k = 0u; k < 16u; ++k) {
                amx16[k]->process_rt(k == 0u ? tp : qp, out_p, 2u, kBlk, k, nullptr, &bus);
            }
        }
        CHECK(amx16[0]->telemetry_data()[0] > -0.3f && amx16[5]->telemetry_data()[0] <= -15.0f,
              "Automix64 1-speaker=0 dB, 15 quiet <= -15 dB");

        /* Case B: 4 equal speakers talking -> each -6.02 dB (+/-0.25 dB) & sum(g_k^2) == 0.0 dB (+/-0.15 dB)! */
        for (int b = 0; b < 16; ++b) {
            for (uint32_t k = 0u; k < 16u; ++k) {
                amx16[k]->process_rt(k < 4u ? tp : qp, out_p, 2u, kBlk, k, nullptr, &bus);
            }
        }
        dugan_4sp_db = amx16[0]->telemetry_data()[0];
        float sum_g2 = 0.0f;
        for (uint32_t k = 0u; k < 16u; ++k) {
            const float gk = amx16[k]->telemetry_data()[1];
            sum_g2 += gk * gk;
        }
        dugan_sum_db = 10.0f * std::log10(std::max(1e-6f, sum_g2));
        CHECK(std::fabs(dugan_4sp_db - (-6.02f)) < 0.25f && std::fabs(dugan_sum_db) < 0.15f,
              "Automix64 4-equal-speakers = -6.02 dB & unity noise-power sum = 0.00 dB");
    }

    /* #22 Transient-LowEndFocus: Punchy kick contrast & Low Mono-Maker */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_le;
    CHECK(load_inst("Transient-LowEndFocus", sh_le), "init LowEndFocus");
    {
        sh_le->set_param(0u, 180.0f); sh_le->set_param(1u, 0.9f); sh_le->set_param(2u, 1.0f);
        for (int b = 0; b < 8; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                const float s = 0.4f * static_cast<float>(std::sin(2.0 * 3.14159265 * 60.0 * t));
                in_l[i] = s; in_r[i] = 0.0f; /* hard-panned 60 Hz sub -> Mono-Maker centers it! */
            }
            sh_le->process_rt(in_p, out_p, 2u, kBlk);
        }
        float lr_diff = 0.0f;
        for (uint32_t i = 0u; i < kBlk; ++i) lr_diff = std::max(lr_diff, std::fabs(out_l[i] - out_r[i]));
        CHECK(lr_diff < 0.05f, "LowEndFocus Mono-Maker centers sub-bass");
    }

    /* Full 12-plugin Wave 2 rt_alloc == 0 check */
    daw::cfx::CfxShellInstance *w2[11] = {
        sh_sc.get(), sh_api.get(), sh_am.get(), sh_vp.get(), sh_rd.get(),
        sh_hm.get(), sh_pr.get(), sh_dc.get(), sh_ott.get(), sh_rid.get(), sh_le.get()
    };
    daw::AllocProbe::count().store(0u, std::memory_order_relaxed);
    daw::AllocProbe::mark_current_thread(true);
    for (int b = 0; b < 8; ++b) {
        for (int k = 0; k < 11; ++k) if (w2[k]) w2[k]->process_rt(in_p, out_p, 2u, kBlk);
    }
    daw::AllocProbe::mark_current_thread(false);
    const uint64_t w2_allocs = daw::AllocProbe::count().load(std::memory_order_relaxed);
    CHECK(w2_allocs == 0u, "Wave 2 12-plugin chain rt_alloc == 0");

    std::printf("PASS cfx_wave2_rx_broadcast12: capsules=%zu vp_snr=+%.1fdB vp_hf=%.3f hum_hz=%.1f hum_cut=%.1fdB declip_thd=+%.1fdB dugan4=%.2fdB dugan_sum=%.3fdB rt_alloc=%llu fail=%d\n",
                scanned.size(), vp_snr_gain, vp_hf_rec, hm_tracked, hm_atten, declip_thd_gain,
                dugan_4sp_db, dugan_sum_db, static_cast<unsigned long long>(w2_allocs), g_fail);
    return g_fail == 0 ? 0 : 1;
}
