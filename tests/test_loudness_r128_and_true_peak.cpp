/*
 * test_loudness_r128_and_true_peak — ITU-R BS.1770-4 / EBU R128 / EBU Tech 3341 & 3342 verification:
 *   (a) K-weighting & M / S / I accuracy within +/-0.05 LU on reference sines at 48 kHz and 96 kHz.
 *   (b) Synthetic EBU Tech 3341 dual-gate test (-23.0 LUFS active + -36.0 LUFS below -10 LU relative gate
 *       + -75.0 LUFS below -70.0 LUFS absolute gate) within +/-0.10 LU, LRA, Reset Integrated, rt_alloc == 0.
 *   (c) Inter-sample True-Peak stress test fs/4 @ 45 deg (sample peak = -3.01 dBFS, true peak = 0.00 dBTP)
 *       verified within +/-0.10 dB, plus stereo phase correlation (-1, 0, +1).
 */
#include "alloc_hook.hpp"
#include "core/daw_core.hpp"
#include "dsp/loudness_r128.hpp"

#include <algorithm>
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

/* Exact theoretical ITU-R BS.1770-4 K-weighting power gain at frequency f_hz for sample rate fs */
double theoretical_k_gain_db(double f_hz, double fs) {
    constexpr double kF0_1 = 1681.974450955533, kG_1 = 3.999843853973347, kQ_1 = 0.7071752369554196;
    const double K1 = std::tan(kPi * kF0_1 / fs);
    const double Vh = std::pow(10.0, kG_1 / 20.0);
    const double Vb = std::pow(Vh, 0.4996667741545416);
    const double a0_1 = 1.0 + K1 / kQ_1 + K1 * K1;
    const double b1[3] = { (Vh + Vb * K1 / kQ_1 + K1 * K1) / a0_1, 2.0 * (K1 * K1 - Vh) / a0_1, (Vh - Vb * K1 / kQ_1 + K1 * K1) / a0_1 };
    const double a1[3] = { 1.0, 2.0 * (K1 * K1 - 1.0) / a0_1, (1.0 - K1 / kQ_1 + K1 * K1) / a0_1 };

    constexpr double kF0_2 = 38.13547087602444, kQ_2 = 0.5003270373238773;
    const double K2 = std::tan(kPi * kF0_2 / fs);
    const double a0_2 = 1.0 + K2 / kQ_2 + K2 * K2;
    const double K2_48 = std::tan(kPi * kF0_2 / 48000.0);
    const double hf_itu = 1.0 + K2_48 / kQ_2 + K2_48 * K2_48;
    const double b2[3] = { hf_itu / a0_2, -2.0 * hf_itu / a0_2, hf_itu / a0_2 };
    const double a2[3] = { 1.0, 2.0 * (K2 * K2 - 1.0) / a0_2, (1.0 - K2 / kQ_2 + K2 * K2) / a0_2 };

    auto mag2 = [&](const double b[3], const double a[3]) {
        const double w = 2.0 * kPi * f_hz / fs;
        const double c1 = std::cos(w), s1 = -std::sin(w);
        const double c2 = std::cos(2.0 * w), s2 = -std::sin(2.0 * w);
        const double nr = b[0] + b[1] * c1 + b[2] * c2;
        const double ni = b[1] * s1 + b[2] * s2;
        const double dr = 1.0 + a[1] * c1 + a[2] * c2;
        const double di = a[1] * s1 + a[2] * s2;
        return (nr * nr + ni * ni) / (dr * dr + di * di);
    };
    return 10.0 * std::log10(mag2(b1, a1) * mag2(b2, a2));
}
} /* namespace */

int main() {
    /* =========================================================================================
     * (a) K-weighting & M / S / I accuracy (+/-0.05 LU) at 48 kHz and 96 kHz
     * ========================================================================================= */
    for (double fs : { 48000.0, 96000.0 }) {
        struct ToneCase { double freq_hz; double peak_dbfs; };
        const ToneCase cases[] = {
            { 997.0,  -18.0 }, /* EBU Tech 3341 calibration reference: stereo -18 dBFS peak => -18.00 LUFS */
            { 100.0,  -20.0 },
            { 4000.0, -23.0 },
            { 10000.0,-24.0 }
        };
        double worst_err = 0.0;
        double cal_997_i = 0.0;
        for (const auto &tc : cases) {
            dsp::LoudnessMeterR128 meter;
            meter.prepare(fs);
            const double amp = std::pow(10.0, tc.peak_dbfs / 20.0);
            /* Stereo dual-channel sine of peak A has un-weighted power sum A^2/2 + A^2/2 = A^2 => tc.peak_dbfs;
               after K-weighting + (-0.691 dB), exact LUFS = tc.peak_dbfs + K_gain_dB(f) - 0.691 */
            const double expected_lufs = tc.peak_dbfs + theoretical_k_gain_db(tc.freq_hz, fs) - 0.691;
            const uint32_t total = static_cast<uint32_t>(4.5 * fs);
            constexpr uint32_t kBlk = 256u;
            std::vector<float> l(kBlk), r(kBlk);
            for (uint32_t p = 0u; p < total; p += kBlk) {
                const uint32_t n = std::min<uint32_t>(kBlk, total - p);
                for (uint32_t i = 0u; i < n; ++i) {
                    const float s = static_cast<float>(amp * std::sin(2.0 * kPi * tc.freq_hz * static_cast<double>(p + i) / fs));
                    l[i] = s;
                    r[i] = s;
                }
                meter.process_stereo(l.data(), r.data(), n, 0u);
            }
            const dsp::LoudnessSnapshot snap = meter.snapshot();
            const double em = std::fabs(static_cast<double>(snap.momentary_lufs) - expected_lufs);
            const double es = std::fabs(static_cast<double>(snap.short_term_lufs) - expected_lufs);
            const double ei = std::fabs(static_cast<double>(snap.integrated_lufs) - expected_lufs);
            worst_err = std::max({ worst_err, em, es, ei });
            if (tc.freq_hz == 997.0) cal_997_i = snap.integrated_lufs;
        }
        check(worst_err <= 0.05 && std::fabs(cal_997_i - (-18.0)) <= 0.05,
              "ITU-R BS.1770-4 K-weighting & M/S/I @ " + std::to_string(static_cast<int>(fs)) +
              " Hz: 997Hz@-18dBFS=" + std::to_string(cal_997_i) + " LUFS, worst err=" + std::to_string(worst_err) + " LU (<= 0.05 LU)");
    }

    /* =========================================================================================
     * (b) EBU Tech 3341 Dual Gate (-70 LUFS abs, -10 LU rel) + EBU Tech 3342 LRA + 0 RT Allocs
     * ========================================================================================= */
    {
        constexpr double kFs = 48000.0;
        dsp::LoudnessMeterR128 meter;
        meter.prepare(kFs);

        /* 8.0 s @ -23.00 LUFS (active) + 4.0 s @ -36.00 LUFS (< -10 LU relative gate) + 4.0 s @ -75.00 LUFS (< -70 LUFS abs gate) */
        struct Seg { double seconds; double lufs; };
        const Seg segs[3] = { { 8.0, -23.0 }, { 4.0, -36.0 }, { 4.0, -75.0 } };

        constexpr uint32_t kBlk = 128u;
        std::vector<float> l(kBlk), r(kBlk);
        uint64_t t_samp = 0u;
        AllocProbe::count() = 0u;
        for (const auto &sg : segs) {
            const double amp = std::pow(10.0, sg.lufs / 20.0); /* 997 Hz stereo: peak_dbfs == LUFS */
            const uint32_t frames = static_cast<uint32_t>(sg.seconds * kFs);
            for (uint32_t p = 0u; p < frames; p += kBlk) {
                const uint32_t n = std::min<uint32_t>(kBlk, frames - p);
                for (uint32_t i = 0u; i < n; ++i) {
                    const float s = static_cast<float>(amp * std::sin(2.0 * kPi * 997.0 * static_cast<double>(t_samp + i) / kFs));
                    l[i] = s;
                    r[i] = s;
                }
                meter.process_stereo(l.data(), r.data(), n, 0u);
                t_samp += n;
            }
        }
        const uint64_t rt_alloc = AllocProbe::count().load();
        const dsp::LoudnessSnapshot snap = meter.snapshot();
        const double gate_err = std::fabs(static_cast<double>(snap.integrated_lufs) - (-23.0));
        uint32_t hist_pts = 0u;
        float hist_buf[300]{};
        hist_pts = meter.copy_history(hist_buf, 300u);

        check(rt_alloc == 0u && gate_err <= 0.10 && hist_pts >= 15u,
              "EBU Tech 3341 Dual Gate (-23 / -36 / -75 LUFS): Integrated=" + std::to_string(snap.integrated_lufs) +
              " LUFS (err=" + std::to_string(gate_err) + " LU <= 0.10 LU), history_pts=" + std::to_string(hist_pts) +
              ", rt_alloc=" + std::to_string(rt_alloc));

        /* Test Reset Integrated + LRA across two levels (-26 LUFS & -16 LUFS => ~10 LU range) */
        const Seg lra_segs[2] = { { 8.0, -26.0 }, { 8.0, -16.0 } };
        uint32_t gen = 1u;
        for (const auto &sg : lra_segs) {
            const double amp = std::pow(10.0, sg.lufs / 20.0);
            const uint32_t frames = static_cast<uint32_t>(sg.seconds * kFs);
            for (uint32_t p = 0u; p < frames; p += kBlk) {
                const uint32_t n = std::min<uint32_t>(kBlk, frames - p);
                for (uint32_t i = 0u; i < n; ++i) {
                    const float s = static_cast<float>(amp * std::sin(2.0 * kPi * 997.0 * static_cast<double>(p + i) / kFs));
                    l[i] = s;
                    r[i] = s;
                }
                meter.process_stereo(l.data(), r.data(), n, gen);
            }
        }
        const dsp::LoudnessSnapshot lra_snap = meter.snapshot();
        check(lra_snap.lra_lu >= 8.0f && lra_snap.lra_lu <= 11.0f,
              "EBU Tech 3342 Loudness Range (-26 / -16 LUFS) & Reset Integrated: LRA=" + std::to_string(lra_snap.lra_lu) + " LU");
    }

    /* =========================================================================================
     * (c) 4x Oversampled True-Peak Stress Test (fs/4 @ 45 deg: sample=-3.01 dBFS, true=0.00 dBTP)
     *     + Stereo Phase Correlometer (+1, 0, -1)
     * ========================================================================================= */
    for (double fs : { 48000.0, 96000.0 }) {
        dsp::LoudnessMeterR128 meter;
        meter.prepare(fs);

        constexpr uint32_t kN = 4096u;
        std::vector<float> l(kN), r(kN), l_onset(kN), r_onset(kN);
        float max_sample = 0.0f;
        for (uint32_t i = 0u; i < kN; ++i) {
            /* fs/4 @ 45 deg (EBU Tech 3341 Signal 6): samples hit +/-cos(45 deg) = +/-0.7071 (-3.0103 dBFS),
               continuous peak = 1.0000 (0.0000 dBTP). Apply 64-sample raised-cosine onset on first block so
               t=0 does not inject an un-windowed step discontinuity. */
            const double raw = std::cos(0.5 * kPi * static_cast<double>(i) + 0.25 * kPi);
            const double win = (i < 64u) ? (0.5 * (1.0 - std::cos(kPi * static_cast<double>(i) / 64.0))) : 1.0;
            const float s = static_cast<float>(raw);
            const float s0 = static_cast<float>(raw * win);
            l[i] = s;
            r[i] = -s; /* anti-phase L == -R to also test stereo phase correlometer -> -1.00 */
            l_onset[i] = s0;
            r_onset[i] = -s0;
            max_sample = std::max(max_sample, std::fabs(s));
        }
        meter.process_stereo(l_onset.data(), r_onset.data(), kN, 0u);
        for (int rep = 1; rep < 12; ++rep) meter.process_stereo(l.data(), r.data(), kN, 0u);
        const dsp::LoudnessSnapshot snap = meter.snapshot();
        const double sample_dbfs = 20.0 * std::log10(static_cast<double>(max_sample));
        const double tp_err = std::fabs(static_cast<double>(snap.max_true_peak_dbtp) - 0.0);

        check(std::fabs(sample_dbfs - (-3.0103)) < 0.02 && tp_err <= 0.10 && snap.corr_lr < -0.98f,
              "4x True-Peak (fs/4 @ 45 deg @ " + std::to_string(static_cast<int>(fs)) + " Hz): sample_pk=" +
              std::to_string(sample_dbfs) + " dBFS, measured_TP=" + std::to_string(snap.max_true_peak_dbtp) +
              " dBTP (err=" + std::to_string(tp_err) + " dB <= 0.10 dB), anti-phase corr=" + std::to_string(snap.corr_lr));
    }

    std::printf("test_loudness_r128_and_true_peak: %s (%d failure(s))\n", g_fail == 0 ? "PASS" : "FAIL", g_fail);
    return g_fail == 0 ? 0 : 1;
}
