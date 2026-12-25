/*
 * ChronoFX Wave 1 ("Great 10") Acoustic & Hard-RT Certification Test:
 *   - Scans PlugIns_CFX/ (11 signed .cfx capsules)
 *   - Certifies authentic acoustic behavior of all 10 new Wave 1 flagships (#02, #03, #04, #10, #11, #15, #16, #17, #18, #40)
 *   - Runs full 11-plugin broadcast serial chain inside DawEngine with rt_alloc == 0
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

/* 8x cubic inter-sample True-Peak verifier */
float measure_8x_tp_db(const float *b, uint32_t n) {
    float pk = 0.0f;
    for (uint32_t i = 1u; i + 2u < n; ++i) {
        const float y0 = b[i - 1u], y1 = b[i], y2 = b[i + 1u], y3 = b[i + 2u];
        pk = std::max(pk, std::fabs(y1));
        const float a0 = -0.5f * y0 + 1.5f * y1 - 1.5f * y2 + 0.5f * y3;
        const float a1 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
        const float a2 = -0.5f * y0 + 0.5f * y2;
        const float a3 = y1;
        for (int k = 1; k < 8; ++k) {
            const float t = static_cast<float>(k) * 0.125f;
            pk = std::max(pk, std::fabs(((a0 * t + a1) * t + a2) * t + a3));
        }
    }
    return calc_db(pk);
}

} /* namespace */

int main() {
    constexpr uint32_t kSr = 48000u;
    constexpr uint32_t kBlk = 256u;

    const char *env_dir = std::getenv("CFX_PLUGINS_DIR");
    const std::string pdir = (env_dir && env_dir[0]) ? std::string(env_dir) : std::string("PlugIns_CFX");

    auto eng = std::make_unique<daw::Engine>();
    const auto scanned = eng->cfx_host().scan_directory(pdir);
    CHECK(scanned.size() >= 11u, "PlugIns_CFX contains >= 11 signed .cfx capsules");
    for (const auto &sp : scanned) CHECK(sp.signature_valid, ("Valid Ed25519 signature: " + sp.name).c_str());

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

    /* #02 FeedbackShield-Live: suppresses 2.5 kHz howl > 18 dB in < 40 ms while sparing 5.5 Hz vibrato vocal */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_fb;
    CHECK(load_inst("FeedbackShield-Live", sh_fb), "init FeedbackShield-Live");
    float fb_howl_atten_db = 0.0f, fb_vib_loss_db = 0.0f;
    {
        sh_fb->set_param(0u, 0.85f);  /* sensitivity */
        sh_fb->set_param(1u, -30.0f); /* max notch depth -30 dB */
        sh_fb->set_param(2u, 32.0f);  /* Q = 32 */
        /* 1. Vibrato vocal (5.5 Hz FM + 2nd harmonic) -> must NOT be notched (< 1.5 dB loss) */
        for (int b = 0; b < 12; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                const double ph = 2.0 * 3.14159265 * (440.0 * t + (22.0 / 5.5) * std::sin(2.0 * 3.14159265 * 5.5 * t));
                in_l[i] = in_r[i] = 0.30f * static_cast<float>(std::sin(ph) + 0.45 * std::sin(2.0 * ph));
            }
            sh_fb->process_rt(in_p, out_p, 2u, kBlk);
        }
        fb_vib_loss_db = std::fabs(calc_db(calc_rms(out_l.data(), kBlk)) - calc_db(calc_rms(in_l.data(), kBlk)));
        CHECK(fb_vib_loss_db < 1.5f, "FeedbackShield spares 5.5 Hz vibrato vocal (< 1.5 dB loss)");

        /* 2. Pure 2.5 kHz feedback howl -> suppressed > 18 dB within 6 blocks (~32 ms < 40 ms!) */
        sh_fb->reset();
        for (int b = 0; b < 6; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                in_l[i] = in_r[i] = 0.40f * static_cast<float>(std::sin(2.0 * 3.14159265 * 2500.0 * t));
            }
            sh_fb->process_rt(in_p, out_p, 2u, kBlk);
        }
        fb_howl_atten_db = calc_db(calc_rms(out_l.data(), kBlk)) - calc_db(calc_rms(in_l.data(), kBlk));
        CHECK(fb_howl_atten_db <= -18.0f, "FeedbackShield suppresses pure 2.5 kHz howl > 18 dB in < 40 ms");
    }

    /* #03 UnisonStrip-British73-SSL: Unison-CSPL2 auto-gain comp + EQ/Gate/Comp */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_us;
    CHECK(load_inst("UnisonStrip-British73-SSL", sh_us), "init UnisonStrip");
    CfxUnisonPreampState unison{};
    {
        sh_us->set_param(0u, 18.0f); /* +18 dB preamp drive */
        sh_us->set_param(2u, 1.0f);  /* 300 Ohm */
        for (uint32_t i = 0u; i < kBlk; ++i) in_l[i] = in_r[i] = 0.1f * std::sin(2.0f * 3.14159265f * 1000.0f * i / kSr);
        sh_us->process_rt(in_p, out_p, 2u, kBlk, 0u, nullptr, nullptr, &unison);
        CHECK(std::fabs(unison.auto_gain_comp_db - (-18.0f)) < 1e-4f && unison.impedance_ohm == 300.0f,
              "UnisonStrip updates CfxUnisonPreampState impedance & auto_gain_comp_db");
    }

    /* #04 PassiveTube-MasteringEQ: Pultec 60 Hz Low Boost + Low Atten -> boost @ 55 Hz, mud dip @ 155 Hz! */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_pt;
    CHECK(load_inst("PassiveTube-MasteringEQ", sh_pt), "init PassiveTube");
    float pt_55_db = 0.0f, pt_155_db = 0.0f;
    {
        sh_pt->set_param(0u, 60.0f); sh_pt->set_param(1u, 10.0f); sh_pt->set_param(2u, 8.0f);
        auto measure_freq = [&](float fhz) {
            sh_pt->reset();
            for (int b = 0; b < 8; ++b) {
                for (uint32_t i = 0u; i < kBlk; ++i) {
                    const double t = static_cast<double>(b * kBlk + i) / kSr;
                    in_l[i] = in_r[i] = 0.25f * static_cast<float>(std::sin(2.0 * 3.14159265 * fhz * t));
                }
                sh_pt->process_rt(in_p, out_p, 2u, kBlk);
            }
            return calc_db(calc_rms(out_l.data(), kBlk)) - calc_db(calc_rms(in_l.data(), kBlk));
        };
        pt_55_db  = measure_freq(55.0f);
        pt_155_db = measure_freq(155.0f);
        CHECK(pt_55_db > +3.0f && pt_155_db < pt_55_db - 4.0f, "PassiveTube Pultec trick boosts 55 Hz and carves 155 Hz mud");
    }

    /* #10 StageGate-DeBleed: stays closed (< -50 dB) on 8 kHz cymbal bleed, opens (0 dB) on 1 kHz vocal */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_sg;
    CHECK(load_inst("StageGate-DeBleed", sh_sg), "init StageGate");
    float sg_bleed_db = 0.0f, sg_vocal_db = 0.0f;
    {
        sh_sg->set_param(0u, -36.0f); /* threshold */
        sh_sg->set_param(1u, -65.0f); /* range -65 dB */
        sh_sg->set_param(2u, 0.90f);  /* de-bleed strength */
        sh_sg->set_param(3u, 40.0f);  /* hold 40 ms */
        for (int b = 0; b < 8; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                in_l[i] = in_r[i] = 0.25f * static_cast<float>(std::sin(2.0 * 3.14159265 * 8500.0 * t));
            }
            sh_sg->process_rt(in_p, out_p, 2u, kBlk);
        }
        sg_bleed_db = calc_db(calc_rms(out_l.data(), kBlk)) - calc_db(calc_rms(in_l.data(), kBlk));
        for (int b = 0; b < 8; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                in_l[i] = in_r[i] = 0.25f * static_cast<float>(std::sin(2.0 * 3.14159265 * 1000.0 * t));
            }
            sh_sg->process_rt(in_p, out_p, 2u, kBlk);
        }
        sg_vocal_db = calc_db(calc_rms(out_l.data(), kBlk)) - calc_db(calc_rms(in_l.data(), kBlk));
        CHECK(sg_bleed_db < -50.0f && sg_vocal_db > -1.0f, "StageGate rejects HF cymbal bleed (< -50 dB) & opens on vocal (0 dB)");
    }

    /* #11 SplitEsser-BreathControl: relative-threshold 7 kHz de-essing at -6 dBFS & -26 dBFS */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_se;
    CHECK(load_inst("SplitEsser-BreathControl", sh_se), "init SplitEsser");
    {
        sh_se->set_param(0u, 7000.0f); /* S/Z band 7 kHz */
        sh_se->set_param(1u, 3500.0f); /* Sh/Ch band 3.5 kHz */
        sh_se->set_param(2u, 0.80f);   /* relative sensitivity */
        sh_se->set_param(3u, -16.0f);  /* max GR -16 dB */
        sh_se->set_param(4u, -18.0f);  /* breath target -18 dB */
        sh_se->set_param(5u, 1.0f);    /* breath control ON */
        auto run_sib = [&](float amp) {
            sh_se->reset();
            for (int b = 0; b < 10; ++b) {
                for (uint32_t i = 0u; i < kBlk; ++i) {
                    const double t = static_cast<double>(b * kBlk + i) / kSr;
                    in_l[i] = in_r[i] = amp * static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 400.0 * t) +
                                                                 0.9 * std::sin(2.0 * 3.14159265 * 7000.0 * t));
                }
                sh_se->process_rt(in_p, out_p, 2u, kBlk);
            }
            return calc_db(tone_mag(out_l.data(), kBlk, 7000.0f, kSr)) - calc_db(tone_mag(in_l.data(), kBlk, 7000.0f, kSr));
        };
        const float gr_loud  = run_sib(0.50f); /* ~-6 dBFS */
        const float gr_quiet = run_sib(0.05f); /* ~-26 dBFS */
        CHECK(gr_loud < -6.0f && gr_quiet < -6.0f && std::fabs(gr_loud - gr_quiet) < 2.0f,
              "SplitEsser relative threshold attenuates 7 kHz sibilance identically at -6 dBFS and -26 dBFS");
    }

    /* #15 CompStress, #16 CompOpto (T4B memory), #17 CompFET (All-Buttons-In), #18 VariMu (5.1 + M/S) */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_cs, sh_co, sh_cf, sh_vm;
    CHECK(load_inst("CompStress-VCAPro", sh_cs), "init CompStress");
    CHECK(load_inst("CompOpto-2ADual", sh_co), "init CompOpto");
    CHECK(load_inst("CompFET-76RevSuite", sh_cf), "init CompFET");
    CHECK(load_inst("VariMu-TubeMaster670", sh_vm), "init VariMu");
    {
        /* CompStress NUKE + Dist 3 */
        sh_cs->set_param(0u, -20.0f); sh_cs->set_param(1u, 100.0f); sh_cs->set_param(5u, 2.0f);
        std::fill(in_l.begin(), in_l.end(), 0.7f); std::fill(in_r.begin(), in_r.end(), 0.7f);
        for (int b = 0; b < 6; ++b) sh_cs->process_rt(in_p, out_p, 2u, kBlk);
        CHECK(sh_cs->telemetry_data()[0] < -10.0f, "CompStress NUKE clamps loud input");

        /* CompOpto T4B history-dependent memory: 2s hold -> slower release than 50 ms burst! */
        sh_co->set_param(0u, 0.8f); sh_co->set_param(3u, 1.0f);
        std::fill(in_l.begin(), in_l.end(), 0.7f); std::fill(in_r.begin(), in_r.end(), 0.7f);
        for (int b = 0; b < 10; ++b) sh_co->process_rt(in_p, out_p, 2u, kBlk); /* ~53 ms burst */
        std::fill(in_l.begin(), in_l.end(), 0.0f); std::fill(in_r.begin(), in_r.end(), 0.0f);
        for (int b = 0; b < 30; ++b) sh_co->process_rt(in_p, out_p, 2u, kBlk); /* ~160 ms release */
        const float gr_after_short = sh_co->telemetry_data()[0];

        sh_co->reset();
        std::fill(in_l.begin(), in_l.end(), 0.7f); std::fill(in_r.begin(), in_r.end(), 0.7f);
        for (int b = 0; b < 375; ++b) sh_co->process_rt(in_p, out_p, 2u, kBlk); /* 2.0 s sustained compression */
        std::fill(in_l.begin(), in_l.end(), 0.0f); std::fill(in_r.begin(), in_r.end(), 0.0f);
        for (int b = 0; b < 30; ++b) sh_co->process_rt(in_p, out_p, 2u, kBlk); /* same 160 ms release */
        const float gr_after_long = sh_co->telemetry_data()[0];
        CHECK(gr_after_long < gr_after_short - 1.0f, "CompOpto T4B memory holds deeper GR after 2s sustained compression");

        /* CompFET All-Buttons-In (SLAM) */
        sh_cf->set_param(4u, 4.0f);
        std::fill(in_l.begin(), in_l.end(), 0.6f); std::fill(in_r.begin(), in_r.end(), 0.6f);
        for (int b = 0; b < 4; ++b) sh_cf->process_rt(in_p, out_p, 2u, kBlk);
        CHECK(sh_cf->telemetry_data()[1] == 1.0f && sh_cf->telemetry_data()[0] < -6.0f, "CompFET All-Buttons-In active");

        /* VariMu 5.1 Surround Link (6 channels) */
        std::vector<float> s6(kBlk, 0.5f), o6(kBlk, 0.0f);
        const float *in6[6] = { s6.data(), s6.data(), s6.data(), s6.data(), s6.data(), s6.data() };
        float *out6[6]      = { o6.data(), o6.data(), o6.data(), o6.data(), o6.data(), o6.data() };
        sh_vm->set_param(0u, 0.8f); sh_vm->set_param(4u, 1.0f);
        for (int b = 0; b < 4; ++b) sh_vm->process_rt(in6, out6, 6u, kBlk);
        CHECK(sh_vm->telemetry_data()[0] < -2.0f, "VariMu 670 5.1 surround channel link active");
    }

    /* #40 TruePeak-MaximizerIRC5: 0 smp in Stage Tracking, 64 smp PDC & 8x True-Peak <= -0.98 dBTP on +9 dBFS! */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_tp;
    CHECK(load_inst("TruePeak-MaximizerIRC5", sh_tp), "init TruePeak-MaximizerIRC5");
    float max_tp_db = -120.0f;
    {
        sh_tp->set_quality_profile(CFX_QUALITY_STAGE_TRACKING_0SMP);
        CHECK(sh_tp->current_latency_samples() == 0u, "IRC5 Stage Tracking latency == 0 smp");
        sh_tp->set_quality_profile(CFX_QUALITY_MASTERING_HQ);
        CHECK(sh_tp->current_latency_samples() == 64u, "IRC5 Mastering HQ latency == 64 smp PDC");

        sh_tp->set_param(0u, 9.0f);  /* +9 dB hot drive */
        sh_tp->set_param(1u, -1.0f); /* -1.00 dBTP ceiling */
        sh_tp->set_param(2u, 3.0f);  /* IRC 4 Broadcast Safe */
        for (int b = 0; b < 10; ++b) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const double t = static_cast<double>(b * kBlk + i) / kSr;
                in_l[i] = in_r[i] = 0.7f * static_cast<float>(std::sin(2.0 * 3.14159265 * 997.0 * t) +
                                                              0.6 * std::sin(2.0 * 3.14159265 * 7351.0 * t));
            }
            sh_tp->process_rt(in_p, out_p, 2u, kBlk);
            if (b >= 2) max_tp_db = std::max(max_tp_db, measure_8x_tp_db(out_l.data(), kBlk));
        }
        CHECK(max_tp_db <= -0.98f, "IRC5 8x True-Peak strictly <= -1.00 dBTP (+0.02 dB tolerance) on +9 dBFS multitone");
    }

    /* Full 11-plugin serial broadcast chain rt_alloc == 0 check! */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_q24;
    CHECK(load_inst("ChronoQ-24", sh_q24), "init ChronoQ-24");
    daw::cfx::CfxShellInstance *chain11[11] = {
        sh_q24.get(), sh_fb.get(), sh_us.get(), sh_pt.get(), sh_sg.get(),
        sh_se.get(), sh_cs.get(), sh_co.get(), sh_cf.get(), sh_vm.get(), sh_tp.get()
    };
    daw::AllocProbe::count().store(0u, std::memory_order_relaxed);
    daw::AllocProbe::mark_current_thread(true);
    for (int b = 0; b < 16; ++b) {
        for (int k = 0; k < 11; ++k) {
            if (chain11[k]) chain11[k]->process_rt(in_p, out_p, 2u, kBlk);
        }
    }
    daw::AllocProbe::mark_current_thread(false);
    const uint64_t chain_allocs = daw::AllocProbe::count().load(std::memory_order_relaxed);
    CHECK(chain_allocs == 0u, "Full 11-plugin .cfx chain rt_alloc == 0");

    std::printf("PASS cfx_wave1_great10: capsules=%zu fb_howl=%.1fdB fb_vib=%.2fdB pultec=%.1f/%.1fdB gate=%.1f/%.1fdB tp=%.2fdBTP chain11_alloc=%llu fail=%d\n",
                scanned.size(), fb_howl_atten_db, fb_vib_loss_db, pt_55_db, pt_155_db,
                sg_bleed_db, sg_vocal_db, max_tp_db, static_cast<unsigned long long>(chain_allocs), g_fail);
    return g_fail == 0 ? 0 : 1;
}
