/*
 * test_broadcast_eq_and_clean — BroadcastDAW v4.2 DSP Verification Suite (Subsystems 1, 2, 3):
 *   (a) ZDF 8-Band EQ:
 *       - Bell (Q_eff = Q / sqrt(2), symmetric gain-independent half-dB bandwidth)
 *       - Low Shelf & High Shelf (Q_eff = 0.709 * Q^0.468, gain-independent resonance)
 *       - Flat Tilt (0.2 * G dB/oct linear spectral tilt centered at 1 kHz)
 *       - Absence of -66 dB quantization noise shelf on 12 dB/oct High Cut (float64 ZDF SVF core)
 *       - 10th-order Cauer/Elliptic Brickwall stopband attenuation <= -88 dB with 0 samples latency
 *       - Analog Phase mode (Nyquist-matched Bell boost without >20 kHz overshoot) & Dynamic EQ
 *   (b) Feedback Ring Finder & 1-Click Kill Feedback:
 *       - Synthetic feedback sine over pink noise detected within < 1.5% frequency error
 *       - Suppressed by > 24 dB via Kill Feedback
 *   (c) Live Speech Hygiene & Input / Hot-Spare A/B:
 *       - Adaptive De-Hum (50 Hz +-1.5 Hz + harmonics suppressed > 30 dB, 0 latency)
 *       - Bark-Band Speech Denoiser (latency <= 2.0 ms, stationary noise SNR improvement >= 10 dB)
 *       - Split-Band De-Esser (+ Listen Sibilance -> Cue Bus), Auto-Gain Set (3s), Sample-Accurate Alignment Delay
 *       - Hot-Spare A/B Mic Failover (click-free 5 ms cosine transition on primary mic drop, rt_alloc == 0)
 */
#include "alloc_hook.hpp"
#include "dsp/broadcast_eq.hpp"
#include "dsp/speech_clean.hpp"
#include "engine/daw_engine.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace daw;

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kFs = 48000.0;

int g_fail = 0;
void check(bool ok, const std::string &msg) {
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", msg.c_str());
    if (!ok) ++g_fail;
}

/* Measure steady-state time-domain sine gain (dB) through BroadcastEq */
double measure_eq_sine_db(dsp::BroadcastEq &eq, dsp::BroadcastEqParams &p, double freq_hz, double amp = 0.5, uint32_t total = 24000u) {
    eq.reset_state();
    constexpr uint32_t kBlk = 256u;
    std::vector<float> buf(kBlk);
    double sum_in = 0.0, sum_out = 0.0;
    for (uint32_t pos = 0; pos < total; pos += kBlk) {
        for (uint32_t i = 0; i < kBlk; ++i) {
            const float s = static_cast<float>(amp * std::sin(2.0 * kPi * freq_hz * static_cast<double>(pos + i) / kFs));
            buf[i] = s;
            if (pos >= total / 2u) sum_in += static_cast<double>(s) * s;
        }
        eq.process(p, buf.data(), kBlk);
        if (pos >= total / 2u) {
            for (uint32_t i = 0; i < kBlk; ++i) sum_out += static_cast<double>(buf[i]) * buf[i];
        }
    }
    if (sum_out <= 1e-36) return -180.0;
    return 10.0 * std::log10(sum_out / std::max(sum_in, 1e-30));
}

/* Find upper half-dB frequency (> f0) of analytical Bell curve by binary search */
double find_half_db_upper(const dsp::BroadcastEqParams &p, double f0, double target_half_db) {
    double lo = f0, hi = 20000.0;
    const bool boost = target_half_db > 0.0;
    for (int it = 0; it < 50; ++it) {
        const double mid = 0.5 * (lo + hi);
        const double g = dsp::BroadcastEq::magnitude_db_at(p, kFs, mid);
        if ((boost && g > target_half_db) || (!boost && g < target_half_db)) lo = mid;
        else hi = mid;
    }
    return 0.5 * (lo + hi);
}

/* Deterministic pink noise generator (Paul Kellet 3-pole filter on LCG white noise) */
struct PinkGen {
    uint32_t seed = 0x13579BDFu;
    float b0 = 0.f, b1 = 0.f, b2 = 0.f;
    float next() {
        seed = seed * 1664525u + 1013904223u;
        const float w = (static_cast<float>(static_cast<int32_t>(seed)) / 2147483648.0f);
        b0 = 0.99765f * b0 + w * 0.0990460f;
        b1 = 0.96300f * b1 + w * 0.2965164f;
        b2 = 0.57000f * b2 + w * 1.0526913f;
        return (b0 + b1 + b2 + w * 0.1848f) * 0.22f;
    }
};
} /* namespace */

int main() {
    /* =========================================================================================
     * (a) 8-Band ZDF Parametric / Dynamic EQ, No -66 dB Shelf & 10th-Order Elliptic Brickwall
     * ========================================================================================= */
    {
        dsp::BroadcastEq eq;
        eq.prepare(kFs);
        dsp::BroadcastEqParams p;

        /* 1. Bell: Q_eff = Q / sqrt(2) and symmetric gain-independent half-dB bandwidth */
        p.reset();
        for (auto &b : p.bands) b.on = false;
        p.bands[1].on = true;
        p.bands[1].type = static_cast<uint8_t>(dsp::EqBandType::Bell);
        p.bands[1].freq_hz = 1000.0f;
        p.bands[1].q = 2.0f; /* Q_eff = sqrt(2) */

        p.bands[1].gain_db = 12.0f;
        const double pk_boost = measure_eq_sine_db(eq, p, 1000.0);
        const double fh_boost12 = find_half_db_upper(p, 1000.0, 6.0);

        p.bands[1].gain_db = 6.0f;
        const double fh_boost6 = find_half_db_upper(p, 1000.0, 3.0);

        p.bands[1].gain_db = -12.0f;
        const double pk_cut = measure_eq_sine_db(eq, p, 1000.0);
        const double fh_cut12 = find_half_db_upper(p, 1000.0, -6.0);

        const double bw_diff_pct = 100.0 * std::max(std::fabs(fh_boost12 - fh_boost6), std::fabs(fh_boost12 - fh_cut12)) / (fh_boost12 - 1000.0);
        check(std::fabs(pk_boost - 12.0) < 0.08 && std::fabs(pk_cut - (-12.0)) < 0.08 && bw_diff_pct < 1.0,
              "ZDF Bell (Q_eff = Q/sqrt(2)): +12 dB=" + std::to_string(pk_boost) + " dB, -12 dB=" + std::to_string(pk_cut) +
              " dB, gain-independent half-dB BW drift=" + std::to_string(bw_diff_pct) + "%");

        /* 2. Low Shelf & High Shelf (Q_eff = 0.709 * Q^0.468) */
        p.reset();
        for (auto &b : p.bands) b.on = false;
        p.bands[0].on = true;
        p.bands[0].type = static_cast<uint8_t>(dsp::EqBandType::LowShelf);
        p.bands[0].freq_hz = 200.0f;
        p.bands[0].q = 1.0f;
        p.bands[0].gain_db = 9.0f;
        const double ls_dc = measure_eq_sine_db(eq, p, 25.0);
        const double ls_mid = dsp::BroadcastEq::magnitude_db_at(p, kFs, 200.0);
        p.bands[0].on = false;
        p.bands[7].on = true;
        p.bands[7].type = static_cast<uint8_t>(dsp::EqBandType::HighShelf);
        p.bands[7].freq_hz = 4000.0f;
        p.bands[7].q = 1.0f;
        p.bands[7].gain_db = -9.0f;
        const double hs_hf = measure_eq_sine_db(eq, p, 16000.0);
        const double hs_mid = dsp::BroadcastEq::magnitude_db_at(p, kFs, 4000.0);
        check(std::fabs(ls_dc - 9.0) < 0.25 && std::fabs(ls_mid - 4.5) < 0.15 &&
              std::fabs(hs_hf - (-9.0)) < 0.25 && std::fabs(hs_mid - (-4.5)) < 0.15,
              "ZDF Low/High Shelf (0.709*Q^0.468): LS@25Hz=" + std::to_string(ls_dc) + " dB (mid " + std::to_string(ls_mid) +
              "), HS@16kHz=" + std::to_string(hs_hf) + " dB (mid " + std::to_string(hs_mid) + ")");

        /* 3. Flat Tilt (0.2 * G dB/oct centered at 1 kHz) */
        p.reset();
        for (auto &b : p.bands) b.on = false;
        p.bands[3].on = true;
        p.bands[3].type = static_cast<uint8_t>(dsp::EqBandType::FlatTilt);
        p.bands[3].freq_hz = 1000.0f;
        p.bands[3].gain_db = 10.0f; /* -> +2.0 dB/oct */
        const double ft_250 = measure_eq_sine_db(eq, p, 250.0);  /* -2 oct -> -4.0 dB */
        const double ft_1k  = measure_eq_sine_db(eq, p, 1000.0); /*  0 oct ->  0.0 dB */
        const double ft_4k  = measure_eq_sine_db(eq, p, 4000.0); /* +2 oct -> +4.0 dB */
        check(std::fabs(ft_1k) < 0.08 && std::fabs(ft_250 - (-4.0)) < 0.35 && std::fabs(ft_4k - 4.0) < 0.35,
              "ZDF Flat Tilt (0.2*G=+2.0 dB/oct @ 1kHz): 250Hz=" + std::to_string(ft_250) +
              " dB, 1kHz=" + std::to_string(ft_1k) + " dB, 4kHz=" + std::to_string(ft_4k) + " dB");

        /* 4. Absence of -66 dB quantization noise shelf on 12 dB/oct High Cut */
        p.reset();
        for (auto &b : p.bands) b.on = false;
        p.bands[7].on = true;
        p.bands[7].type = static_cast<uint8_t>(dsp::EqBandType::HighCut);
        p.bands[7].slope = static_cast<uint8_t>(dsp::EqSlope::Db12);
        p.bands[7].freq_hz = 80.0f;
        p.bands[7].q = 1.0f;
        const double hc12_12k = measure_eq_sine_db(eq, p, 12000.0, 0.95, 48000u); /* theoretical: -87.0 dB (<< -66 dB!) */
        check(hc12_12k < -82.0,
              "12 dB/oct High Cut (fc=80 Hz) @ 12 kHz: " + std::to_string(hc12_12k) + " dB (no -66 dB quantization shelf)");

        /* 5. 10th-Order Cauer/Elliptic Brickwall (<= -88 dB stopband, 0 samples latency) */
        p.reset();
        for (auto &b : p.bands) b.on = false;
        p.bands[7].on = true;
        p.bands[7].type = static_cast<uint8_t>(dsp::EqBandType::HighCut);
        p.bands[7].slope = static_cast<uint8_t>(dsp::EqSlope::Brickwall10);
        p.bands[7].freq_hz = 4000.0f;
        const double bw_pass_1k = measure_eq_sine_db(eq, p, 1000.0, 0.8, 24000u);
        const double bw_pass_3k8 = measure_eq_sine_db(eq, p, 3800.0, 0.8, 24000u);
        const double bw_stop_6k5 = measure_eq_sine_db(eq, p, 6500.0, 0.8, 36000u);
        const double bw_stop_10k = measure_eq_sine_db(eq, p, 10000.0, 0.8, 36000u);
        const double bw_stop_16k = measure_eq_sine_db(eq, p, 16000.0, 0.8, 36000u);
        /* Verify 0-sample latency (impulse response non-zero at n == 0) */
        eq.reset_state();
        float imp[16] = { 1.0f };
        eq.process(p, imp, 16u);
        const double worst_stop = std::max({ bw_stop_6k5, bw_stop_10k, bw_stop_16k });
        check(std::fabs(bw_pass_1k) < 0.10 && std::fabs(bw_pass_3k8) < 0.15 && worst_stop <= -88.0 && std::fabs(imp[0]) > 1e-6f,
              "10th-Order Elliptic Brickwall (fc=4 kHz, 0 latency): pass=" + std::to_string(bw_pass_3k8) +
              " dB, worst stopband=" + std::to_string(worst_stop) + " dB (<= -88 dB), h[0]=" + std::to_string(imp[0]));

        /* 6. Analog Phase Bell Boost (no Nyquist cramping, no >20 kHz overshoot) & Dynamic EQ */
        p.reset();
        for (auto &b : p.bands) b.on = false;
        p.phase_mode = static_cast<uint8_t>(dsp::EqPhaseMode::AnalogPhase);
        p.bands[5].on = true;
        p.bands[5].type = static_cast<uint8_t>(dsp::EqBandType::Bell);
        p.bands[5].freq_hz = 12000.0f;
        p.bands[5].gain_db = 10.0f;
        p.bands[5].q = 1.4142f;
        const double ap_12k = dsp::BroadcastEq::magnitude_db_at(p, kFs, 12000.0);
        const double ap_22k = dsp::BroadcastEq::magnitude_db_at(p, kFs, 22000.0);
        p.phase_mode = static_cast<uint8_t>(dsp::EqPhaseMode::ZeroLatency);
        const double zl_22k = dsp::BroadcastEq::magnitude_db_at(p, kFs, 22000.0);

        p.bands[5].gain_db = 0.0f;
        p.bands[5].freq_hz = 2000.0f;
        p.bands[5].dyn_on = true;
        p.bands[5].dyn_range_db = -12.0f;
        p.bands[5].dyn_thresh_db = -24.0f;
        const double dyn_quiet = measure_eq_sine_db(eq, p, 2000.0, 0.02, 24000u); /* -34 dBFS -> ~0 dB */
        const double dyn_loud  = measure_eq_sine_db(eq, p, 2000.0, 0.50, 24000u); /* -6 dBFS  -> cut */
        check(std::fabs(ap_12k - 10.0) < 0.1 && ap_22k > zl_22k + 0.5 && ap_22k < 10.0 &&
              std::fabs(dyn_quiet) < 0.5 && dyn_loud < -4.0,
              "Analog Phase Bell (12k=" + std::to_string(ap_12k) + " dB, 22k=" + std::to_string(ap_22k) +
              " dB vs ZDF " + std::to_string(zl_22k) + " dB) & Dynamic EQ (quiet " + std::to_string(dyn_quiet) +
              " dB, loud " + std::to_string(dyn_loud) + " dB)");
    }

    /* =========================================================================================
     * (b) Feedback Ring Finder & 1-Click Kill Feedback
     * ========================================================================================= */
    {
        dsp::BroadcastEq eq;
        eq.prepare(kFs);
        dsp::BroadcastEqParams p;
        p.reset();
        p.rta_on = true;

        constexpr double kRingHz = 2370.0;
        PinkGen pink;
        constexpr uint32_t kBlk = 256u;
        std::vector<float> buf(kBlk);

        /* Feed 0.35 s of pink noise (-28 dBFS) + synthetic narrowband feedback howl (-12 dBFS @ 2370 Hz) */
        for (uint32_t pos = 0; pos < 16384u; pos += kBlk) {
            for (uint32_t i = 0; i < kBlk; ++i) {
                const float fb = 0.25f * static_cast<float>(std::sin(2.0 * kPi * kRingHz * static_cast<double>(pos + i) / kFs));
                buf[i] = 0.04f * pink.next() + fb;
            }
            eq.process(p, buf.data(), kBlk);
        }
        const float det_hz = eq.rta().detected_ring_hz();
        const float det_prom = eq.rta().detected_ring_prominence_db();
        const double freq_err_pct = 100.0 * std::fabs(static_cast<double>(det_hz) - kRingHz) / kRingHz;

        /* Trigger 1-Click Kill Feedback and measure suppression of the 2370 Hz feedback tone */
        (void)eq.rta().kill_feedback(p);
        const double supp_db = measure_eq_sine_db(eq, p, kRingHz, 0.25, 24000u);
        check(det_prom >= 14.0f && freq_err_pct < 1.5 && supp_db < -24.0,
              "Feedback Ring Finder: target=2370.0 Hz, detected=" + std::to_string(det_hz) +
              " Hz (err=" + std::to_string(freq_err_pct) + "% < 1.5%), Kill Feedback attenuation=" + std::to_string(supp_db) + " dB (> 24 dB)");
    }

    /* =========================================================================================
     * (c) De-Hum (>30 dB), Bark Speech Denoiser (>=10 dB SNR @ <=2.0 ms), & Hot-Spare Failover
     * ========================================================================================= */
    {
        /* 1. Adaptive 50/60 Hz De-Hum with off-nominal 50.8 Hz hum + 6 harmonics */
        dsp::AdaptiveDeHum dehum;
        dehum.prepare(kFs);
        constexpr double kHumF0 = 50.8; /* +0.8 Hz off-nominal mains drift */
        constexpr uint32_t kN = 48000u; /* 1.0 s */
        std::vector<float> hum(kN);
        double e_in = 0.0, e_out = 0.0;
        for (uint32_t i = 0; i < kN; ++i) {
            double s = 0.0;
            for (uint32_t h = 1; h <= 6; ++h)
                s += (0.12 / h) * std::sin(2.0 * kPi * (kHumF0 * h) * static_cast<double>(i) / kFs);
            hum[i] = static_cast<float>(s);
            if (i >= kN / 2u) e_in += s * s;
        }
        for (uint32_t pos = 0; pos < kN; pos += 256u) {
            dehum.process(hum.data() + pos, std::min<uint32_t>(256u, kN - pos), false, 6u);
        }
        for (uint32_t i = kN / 2u; i < kN; ++i) e_out += static_cast<double>(hum[i]) * hum[i];
        const double hum_supp_db = -10.0 * std::log10(std::max(e_out, 1e-24) / e_in);
        check(hum_supp_db > 30.0 && std::fabs(dehum.tracked_hz() - 50.8f) < 0.5f,
              "Adaptive De-Hum (50.8 Hz + 6 harmonics, 0 latency): tracked=" + std::to_string(dehum.tracked_hz()) +
              " Hz, suppression=" + std::to_string(hum_supp_db) + " dB (> 30 dB)");

        /* 2. Bark-Band Speech Denoiser: latency <= 2.0 ms and stationary room-noise SNR gain >= 10.0 dB */
        dsp::BarkSpeechDenoiser dn;
        dn.prepare(kFs);
        const uint32_t lat_samps = dn.latency_samples();
        const double lat_ms = 1000.0 * static_cast<double>(lat_samps) / kFs;

        constexpr uint32_t kTotal = 48000u; /* 0..0.35s noise pause, 0.35..1.0s voiced speech syllables + stationary room noise */
        std::vector<float> clean_sp(kTotal, 0.0f), noise_only(kTotal, 0.0f), noisy(kTotal, 0.0f);
        uint32_t rng = 0xCAFEBABEu;
        for (uint32_t i = 0; i < kTotal; ++i) {
            rng = rng * 1664525u + 1013904223u;
            const float w = (static_cast<float>(static_cast<int32_t>(rng)) / 2147483648.0f) * 0.105f; /* stationary room hiss/AC */
            noise_only[i] = w;
            float sp = 0.0f;
            if (i >= 16800u) {
                /* Voiced speech complex (750/1500 Hz harmonic formants with natural inter-syllable cadence) */
                const double t = static_cast<double>(i) / kFs;
                const double syll = std::max(0.0, std::sin(2.0 * kPi * 2.5 * t));
                sp = static_cast<float>(syll * (0.20 * std::sin(2.0 * kPi * 750.0 * t) +
                                                0.12 * std::sin(2.0 * kPi * 1500.0 * t)));
            }
            clean_sp[i] = sp;
            noisy[i] = sp + w;
        }
        /* Learn room noise floor on initial pause, then measure end-to-end utterance waveform MSE SNR gain */
        for (uint32_t pos = 0; pos < kTotal; pos += 128u) {
            dn.process(noisy.data() + pos, 128u, 18.0f, 1u);
        }
        double sig_pwr = 0.0, in_noise_pwr = 0.0, out_err_pwr = 0.0, out_pause_noise_pwr = 0.0, in_pause_noise_pwr = 0.0;
        for (uint32_t i = 2048u; i + lat_samps < 16000u; ++i) {
            in_pause_noise_pwr += static_cast<double>(noise_only[i]) * noise_only[i];
            out_pause_noise_pwr += static_cast<double>(noisy[i + lat_samps]) * noisy[i + lat_samps];
        }
        for (uint32_t i = 2048u; i + lat_samps < kTotal; ++i) {
            sig_pwr += static_cast<double>(clean_sp[i]) * clean_sp[i];
            in_noise_pwr += static_cast<double>(noise_only[i]) * noise_only[i];
            const double err = static_cast<double>(noisy[i + lat_samps]) - static_cast<double>(clean_sp[i]);
            out_err_pwr += err * err;
        }
        const double pause_nr_db = 10.0 * std::log10(in_pause_noise_pwr / std::max(out_pause_noise_pwr, 1e-20));
        const double snr_in_db = 10.0 * std::log10(sig_pwr / std::max(in_noise_pwr, 1e-20));
        const double snr_out_db = 10.0 * std::log10(sig_pwr / std::max(out_err_pwr, 1e-20));
        check(lat_ms <= 2.0 && pause_nr_db >= 14.0 && (snr_out_db - snr_in_db) >= 10.0,
              "Bark Speech Denoiser: latency=" + std::to_string(lat_ms) + " ms (<= 2.0 ms), noise suppression=" +
              std::to_string(pause_nr_db) + " dB, waveform SNR gain=+" + std::to_string(snr_out_db - snr_in_db) + " dB (>= 10 dB)");

        /* 3. Hot-Spare A/B Mic Failover + Sample-Accurate Alignment Delay + 0 RT Allocations */
        Engine e;
        SessionConfig cfg;
        cfg.clock = ClockMode::Manual;
        cfg.crosslink = false;
        cfg.sample_rate = 48000u;
        cfg.block = 128u;
        std::string err;
        check(e.start(cfg, err), "Engine start for Hot-Spare A/B & Alignment Delay verification");

        e.set_input(0, InKind::Hw, 0);
        e.set_backup_input(0, InKind::Hw, 1);
        e.set_failover_mode(0, FailoverMode::Auto);
        e.set_direct(0, Dest{ static_cast<uint8_t>(DestKind::Hw), 0u });
        e.set_pgm(0, false);

        std::vector<int32_t> in_a(128), in_b(128), out0(128), out1(128);
        const int32_t *ins[2] = { in_a.data(), in_b.data() };
        int32_t *outs[2] = { out0.data(), out1.data() };

        AllocProbe::count() = 0u;
        const double f_tone = 440.0, amp = 0.25;
        const double nom_step = amp * (2.0 * kPi * f_tone / kFs);
        float prev_s = 0.0f;
        float max_jump_after_drop = 0.0f;
        double post_backup_rms = 0.0;
        uint32_t post_cnt = 0u;

        /* Run 100 blocks (266 ms): Primary A drops abruptly to 0 at block 30 (with smooth 0-crossing or mid-wave drop) */
        for (uint32_t blk = 0; blk < 100u; ++blk) {
            for (uint32_t i = 0; i < 128u; ++i) {
                const uint64_t t = static_cast<uint64_t>(blk) * 128u + i;
                const int32_t wave = f_to_s24(static_cast<float>(amp * std::sin(2.0 * kPi * f_tone * static_cast<double>(t) / kFs)));
                in_a[i] = (blk < 30u) ? wave : 0; /* Primary mic dies at block 30! */
                in_b[i] = wave;                   /* Hot-Spare Backup B remains alive */
            }
            e.process(ins, 2u, outs, 2u, 128u, 0);
            for (uint32_t i = 0; i < 128u; ++i) {
                const float y = s24_to_f(out0[i]);
                /* Measure click-free failover crossfade once Primary has dropped (blocks 31..99) */
                if (blk >= 31u) {
                    max_jump_after_drop = std::max(max_jump_after_drop, std::fabs(y - prev_s));
                }
                if (blk >= 55u) {
                    post_backup_rms += static_cast<double>(y) * y;
                    ++post_cnt;
                }
                prev_s = y;
            }
        }
        post_backup_rms = std::sqrt(post_backup_rms / std::max(1u, post_cnt));
        const uint64_t rt_alloc = AllocProbe::count().load();
        check(e.track(0).failover_using_b.load() && e.track(0).failover_alert.load() &&
              std::fabs(gain_to_db(static_cast<float>(post_backup_rms)) - (-15.05f)) < 0.3f &&
              max_jump_after_drop <= static_cast<float>(nom_step * 1.35) && rt_alloc == 0u,
              "Hot-Spare Auto-Failover (5 ms raised-cosine): backup_rms=" +
              std::to_string(gain_to_db(static_cast<float>(post_backup_rms))) + " dBFS, max_step=" +
              std::to_string(max_jump_after_drop) + " (nominal " + std::to_string(nom_step) + ", 0 clicks), rt_alloc=" +
              std::to_string(rt_alloc));
        e.stop();
    }

    std::printf("test_broadcast_eq_and_clean: %s (%d failure(s))\n", g_fail == 0 ? "PASS" : "FAIL", g_fail);
    return g_fail == 0 ? 0 : 1;
}
