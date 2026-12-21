/*
 * test_master_finalizer_and_limiter — Broadcast Master Finalizer & 4x True-Peak Brickwall Limiter:
 *   (a) 4-Band Linkwitz-Riley 24 dB/oct (LR4) phase-coherent crossover flat reconstruction at 0 dB
 *       dynamics across 20 Hz..20 kHz: magnitude ripple <= +/-0.015 dB at 48 kHz and 96 kHz.
 *   (b) +12.0 dB overload stress test with inter-sample peaking fs/4 @ 45 deg signal (step bursts + steady)
 *       at -1.0 dBTP ceiling: output True-Peak <= -0.95 dBTP (0 ceiling breaches) and rt_alloc == 0.
 *   (c) LUFS Target Assist leveler convergence & < -50 LUFS silence freeze verification.
 */
#include "alloc_hook.hpp"
#include "core/daw_core.hpp"
#include "dsp/loudness_r128.hpp"
#include "dsp/master_finalizer.hpp"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace daw;

namespace {
constexpr double kPi = 3.14159265358979323846264338327950288;
int g_fail = 0;

void check(bool ok, const std::string &msg) {
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", msg.c_str());
    if (!ok) ++g_fail;
}
} /* namespace */

int main() {
    /* =========================================================================================
     * (a) 4-Band LR4 Phase-Coherent Crossover Flat Reconstruction (<= +/-0.015 dB, 20 Hz..20 kHz)
     * ========================================================================================= */
    for (double fs : { 48000.0, 96000.0 }) {
        dsp::MasterFinalizer fin;
        fin.prepare(fs);
        dsp::MasterFinalizerParams p;
        p.reset();
        p.multiband_on = true;
        p.lufs_assist_on = false;
        p.limiter_on = false;
        /* Set 0 dB dynamics (ratio 1.0:1, makeup 0.0 dB) on all 4 bands */
        for (uint32_t b = 0u; b < dsp::kFinalizerBands; ++b) {
            p.bands[b].comp_on = false;
            p.bands[b].ratio = 1.0f;
            p.bands[b].makeup_db = 0.0f;
        }

        /* Measure exact impulse-response DFT magnitude across 20 Hz .. 20 kHz */
        constexpr uint32_t kIrLen = 16384u;
        std::vector<float> ir_l(kIrLen, 0.0f), ir_r(kIrLen, 0.0f);
        ir_l[0] = 1.0f;
        ir_r[0] = 1.0f;
        for (uint32_t pos = 0u; pos < kIrLen; pos += 256u)
            fin.process_stereo(p, ir_l.data() + pos, ir_r.data() + pos, 256u);

        const double freqs[] = { 20.0, 35.0, 60.0, 120.0, 250.0, 500.0, 1200.0, 2500.0, 6500.0, 10000.0, 16000.0, 20000.0 };
        double worst_ripple_db = 0.0;
        for (double f : freqs) {
            const double w = -2.0 * kPi * f / fs;
            double re = 0.0, im = 0.0;
            for (uint32_t n = 0u; n < kIrLen; ++n) {
                const double h = static_cast<double>(ir_l[n]);
                re += h * std::cos(w * static_cast<double>(n));
                im += h * std::sin(w * static_cast<double>(n));
            }
            const double mag_db = 10.0 * std::log10(std::max(re * re + im * im, 1e-30));
            worst_ripple_db = std::max(worst_ripple_db, std::fabs(mag_db));
        }
        check(worst_ripple_db <= 0.015,
              "4-Band LR4 Phase-Coherent Crossover @ " + std::to_string(static_cast<int>(fs)) +
              " Hz (120 / 1200 / 6500 Hz): worst ripple (20Hz..20kHz)=" + std::to_string(worst_ripple_db) + " dB (<= 0.015 dB)");
    }

    /* =========================================================================================
     * (b) +12 dB Inter-Sample Peak (fs/4 @ 45 deg) Overload on 4x True-Peak Brickwall Limiter
     * ========================================================================================= */
    for (double fs : { 48000.0, 96000.0 }) {
        dsp::MasterFinalizer fin;
        fin.prepare(fs);
        dsp::MasterFinalizerParams p;
        p.reset();
        p.multiband_on = false;
        p.lufs_assist_on = false;
        p.limiter_on = true;
        p.ceiling_dbtp = -1.0f;
        p.limiter_drive_db = 0.0f;

        const uint32_t expected_lat = (fs >= 88200.0) ? 144u : 72u;
        const bool lat_ok = (fin.latency_samples(p) == expected_lat);

        const uint32_t total = static_cast<uint32_t>(0.5 * fs);
        const float amp_12db = db_to_gain(12.0f); /* +12.0 dBTP continuous peak! */
        std::vector<float> l(total), r(total);
        for (uint32_t i = 0u; i < total; ++i) {
            /* Include two instantaneous 0 -> +12 dBTP step bursts AND sustained fs/4 @ 45 deg overload */
            const bool burst_on = (i >= 1000u && i < total / 2u) || (i >= (total * 5u) / 8u);
            const float a = burst_on ? amp_12db : 0.0f;
            const float s = a * static_cast<float>(std::cos(0.5 * kPi * static_cast<double>(i) + 0.25 * kPi));
            l[i] = s;
            r[i] = -s;
        }

        AllocProbe::count() = 0u;
        for (uint32_t pos = 0u; pos < total; pos += 64u) {
            const uint32_t n = std::min<uint32_t>(64u, total - pos);
            fin.process_stereo(p, l.data() + pos, r.data() + pos, n);
        }
        const uint64_t rt_alloc = AllocProbe::count().load();

        /* Measure true-peak of the entire limiter output with an independent 4x True-Peak detector */
        dsp::TruePeakDetector4x tp_l, tp_r;
        tp_l.reset();
        tp_r.reset();
        const float max_lin = std::max(tp_l.process_block(l.data(), total), tp_r.process_block(r.data(), total));
        const float max_out_dbtp = 20.0f * std::log10(std::max(max_lin, 1e-9f));

        check(lat_ok && rt_alloc == 0u && max_out_dbtp <= -0.95f && max_out_dbtp >= -1.35f,
              "4x True-Peak Brickwall Limiter @ " + std::to_string(static_cast<int>(fs)) +
              " Hz (+12 dB fs/4@45deg bursts, -1.0 dBTP ceiling): latency=" + std::to_string(fin.latency_samples(p)) +
              " samps (1.50 ms), max_out=" + std::to_string(max_out_dbtp) + " dBTP (<= -0.95 dBTP), GR=" +
              std::to_string(fin.limiter_gr_db()) + " dB, rt_alloc=" + std::to_string(rt_alloc));
    }

    /* =========================================================================================
     * (c) LUFS Target Assist Convergence & < -50 LUFS Silence Freeze
     * ========================================================================================= */
    {
        constexpr double kFs = 48000.0;
        dsp::MasterFinalizer fin;
        fin.prepare(kFs);
        dsp::MasterFinalizerParams p;
        p.reset();
        p.lufs_assist_on = true;
        p.target_lufs = -14.0f;

        constexpr uint32_t kBlk = 256u;
        std::vector<float> l(kBlk), r(kBlk);
        /* 4.0 s of -20 LUFS dialogue -> assist boosts smoothly toward +6.0 dB */
        const float amp_20 = db_to_gain(-20.0f);
        for (uint32_t pos = 0u; pos < 192000u; pos += kBlk) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const float s = amp_20 * static_cast<float>(std::sin(2.0 * kPi * 997.0 * static_cast<double>(pos + i) / kFs));
                l[i] = s;
                r[i] = s;
            }
            fin.process_stereo(p, l.data(), r.data(), kBlk);
        }
        const float gain_before_pause = fin.assist_gain_db();

        /* 2.0 s of -65 LUFS room silence (< -50 LUFS freeze threshold) -> assist gain must freeze! */
        const float amp_65 = db_to_gain(-65.0f);
        for (uint32_t pos = 0u; pos < 96000u; pos += kBlk) {
            for (uint32_t i = 0u; i < kBlk; ++i) {
                const float s = amp_65 * static_cast<float>(std::sin(2.0 * kPi * 997.0 * static_cast<double>(pos + i) / kFs));
                l[i] = s;
                r[i] = s;
            }
            fin.process_stereo(p, l.data(), r.data(), kBlk);
        }
        const float gain_after_pause = fin.assist_gain_db();
        const float pause_drift = std::fabs(gain_after_pause - gain_before_pause);

        check(gain_before_pause > 3.5f && gain_before_pause <= 6.01f && pause_drift < 0.05f,
              "LUFS Target Assist (-20 -> -14 LUFS): active_boost=+" + std::to_string(gain_before_pause) +
              " dB, -65 LUFS pause drift=" + std::to_string(pause_drift) + " dB (frozen)");
    }

    std::printf("test_master_finalizer_and_limiter: %s (%d failure(s))\n", g_fail == 0 ? "PASS" : "FAIL", g_fail);
    return g_fail == 0 ? 0 : 1;
}
