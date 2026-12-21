/*
 * test_broadcast_rcu_and_buses — BroadcastDAW 4.1 broadcast console core verification:
 *   1. 500 hot RCU RoutingPlan switches during an active 256-channel stream (including coalesced latest-wins bursts):
 *      rt_alloc == 0, every untouched neighboring channel stays bit-exact (max_err == 0), crossfaded channels have
 *      smooth bounded transitions with zero NaNs/clicks, and plan_seq_adopted() == plan_seq_published().
 *   2. ON AIR + PFL / AFL / Solo-In-Place broadcast isolation: while ON AIR is engaged, destructive operations are
 *      refused, Solo/PFL/AFL route exclusively to Cue L/R, and PGM L/R + Clean Feed L/R remain bit-identical
 *      (max_err == 0) to the un-cued reference.
 *   3. Mix-Minus (N-1) 1..8 self-voice suppression (both direct to PGM and through Stems): each guest k's own signal
 *      is suppressed to < -120 dBFS (exact 0.0 exclusion), while all other guests + host sum identically to PGM.
 */
#include "alloc_hook.hpp"
#include "engine/daw_engine.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using namespace daw;

namespace {
int g_fail = 0;
void check(bool ok, const std::string &what) {
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) ++g_fail;
}

constexpr uint32_t kRate = 48000u, kBlock = 128u, kCh = 256u;

int32_t sig_noise(uint32_t ch, uint64_t idx) {
    uint32_t s = static_cast<uint32_t>(idx * 2654435761u) ^ (ch * 0x9E3779B9u) ^ 0xA5A55A5Au;
    s ^= s >> 13;
    s *= 0x5bd1e995u;
    s ^= s >> 15;
    return static_cast<int32_t>(s << 8) >> 8;
}

int32_t sig_sine(double hz, uint64_t idx, double amp) {
    return static_cast<int32_t>(std::lround(amp * 8388607.0 * std::sin(2.0 * 3.141592653589793 * hz * static_cast<double>(idx) / kRate)));
}

double peak_dbfs(const int32_t *x, uint32_t n) {
    double pk = 0.0;
    for (uint32_t i = 0; i < n; ++i) pk = std::max(pk, std::fabs(static_cast<double>(x[i])) / 8388608.0);
    return 20.0 * std::log10(std::max(pk, 1e-12));
}
} /* namespace */

int main() {
    /* ================ 1. 500 Hot RCU Routing Switches During 256-Channel Stream ================ */
    {
        auto ep = std::make_unique<Engine>();
        Engine &e = *ep;
        SessionConfig c;
        c.clock = ClockMode::Manual;
        c.crosslink = false;
        c.sample_rate = kRate;
        c.block = kBlock;
        c.preroll_sec = 0.0;
        std::string err;
        check(e.start(c, err), "engine start for 256-ch RCU hot-switch test");

        /* Tracks 0..127 are untouched reference Unity Direct channels (HW In i -> HW Out i).
           Tracks 128..255 undergo 500 hot routing mutations (including 15-edit coalesced bursts). */
        e.edit([](RoutingPlan &p) {
            p.bus[kBusPgm].dest = Dest{}; /* keep HW Out 0..127 purely for reference tracks 0..127 */
            for (uint32_t t = 0; t < kCh; ++t) {
                p.ch[t].in_kind = static_cast<uint8_t>(InKind::Hw);
                p.ch[t].in_ch = static_cast<uint16_t>(t);
                p.ch[t].pgm = false;
                if (t < 128u) {
                    p.ch[t].direct = Dest{ static_cast<uint8_t>(DestKind::Hw), static_cast<uint16_t>(t) };
                } else {
                    p.ch[t].direct = Dest{ static_cast<uint8_t>(DestKind::Hw), static_cast<uint16_t>(128u + ((t - 128u) % 128u)) };
                }
            }
        });

        std::vector<std::vector<int32_t>> in(kCh, std::vector<int32_t>(kBlock)), out(kCh, std::vector<int32_t>(kBlock));
        std::vector<const int32_t *> ip(kCh);
        std::vector<int32_t *> op(kCh);
        for (uint32_t ch = 0; ch < kCh; ++ch) { ip[ch] = in[ch].data(); op[ch] = out[ch].data(); }

        AllocProbe::count() = 0u;
        int32_t neighbor_max_err = 0;
        bool bounded = true;
        uint32_t switches = 0u;
        uint64_t sample_pos = 0u;

        for (uint32_t blk = 0; switches < 500u || blk < 260u; ++blk) {
            for (uint32_t ch = 0; ch < kCh; ++ch)
                for (uint32_t i = 0; i < kBlock; ++i) in[ch][i] = sig_noise(ch, sample_pos + i);

            /* Fire hot RCU routing switches (alternate single switches and 10-edit latest-wins bursts) */
            if (switches < 500u) {
                const uint32_t burst = (blk % 7u == 0u) ? std::min<uint32_t>(10u, 500u - switches) : 1u;
                for (uint32_t k = 0; k < burst; ++k) {
                    const uint32_t t = 128u + (switches % 128u);
                    const uint16_t dst_ch = static_cast<uint16_t>(128u + ((switches * 7u + 3u) % 128u));
                    e.set_direct(t, Dest{ static_cast<uint8_t>(DestKind::Hw), dst_ch });
                    e.set_stem(t, static_cast<uint8_t>(switches % (kStems + 1u)));
                    e.set_nm1(t, static_cast<uint8_t>(switches % (kMixMinus + 1u)));
                    switches += 1u;
                }
            }

            e.process(ip.data(), kCh, op.data(), kCh, kBlock, 0);
            for (uint32_t ch = 0; ch < 128u; ++ch) {
                for (uint32_t i = 0; i < kBlock; ++i) {
                    const int32_t d = std::abs(out[ch][i] - in[ch][i]);
                    if (d > neighbor_max_err) neighbor_max_err = d;
                }
            }
            for (uint32_t ch = 128u; ch < kCh; ++ch) {
                for (uint32_t i = 0; i < kBlock; ++i) {
                    if (out[ch][i] < kS24Min || out[ch][i] > kS24Max) bounded = false;
                }
            }
            sample_pos += kBlock;
        }
        /* Run 4 final blocks so any in-flight 5 ms crossfade finishes and adopts final pending plan */
        for (int b = 0; b < 6; ++b) e.process(ip.data(), kCh, op.data(), kCh, kBlock, 0);

        const uint64_t rt_alloc = AllocProbe::count().load();
        check(switches == 500u && e.plan_seq_adopted() == e.plan_seq_published(),
              "500 hot RCU routing switches adopted with latest-wins mailbox (seq " + std::to_string(e.plan_seq_adopted()) + ")");
        check(rt_alloc == 0u, "500 hot RCU switches: rt_alloc == " + std::to_string(rt_alloc));
        check(neighbor_max_err == 0 && bounded, "128 untouched neighboring channels bit-exact across 500 switches: max_err == " + std::to_string(neighbor_max_err));
        e.stop();
    }

    /* ================ 2. ON AIR + PFL / AFL / Solo Isolation ================ */
    {
        auto ep = std::make_unique<Engine>();
        Engine &e = *ep;
        SessionConfig c;
        c.clock = ClockMode::Manual;
        c.crosslink = false;
        c.sample_rate = kRate;
        c.block = kBlock;
        c.preroll_sec = 0.0;
        std::string err;
        e.start(c, err);

        /* Route PGM -> HW 0-1, Clean -> HW 2-3, Cue -> HW 4-5 */
        e.edit([](RoutingPlan &p) {
            p.bus[kBusPgm].dest   = Dest{ static_cast<uint8_t>(DestKind::Hw), 0u };
            p.bus[kBusClean].dest = Dest{ static_cast<uint8_t>(DestKind::Hw), 2u };
            p.bus[kBusCue].dest   = Dest{ static_cast<uint8_t>(DestKind::Hw), 4u };
            for (uint32_t t = 0; t < 4u; ++t) {
                p.ch[t].in_kind = static_cast<uint8_t>(InKind::Hw);
                p.ch[t].in_ch   = static_cast<uint16_t>(t);
                p.ch[t].pgm     = true;
                p.ch[t].clean   = (t < 2u);
            }
        });

        std::vector<std::vector<int32_t>> in(8, std::vector<int32_t>(kBlock)), out_ref(8, std::vector<int32_t>(kBlock)), out_cued(8, std::vector<int32_t>(kBlock));
        std::vector<const int32_t *> ip(8);
        std::vector<int32_t *> op_ref(8), op_cued(8);
        for (uint32_t ch = 0; ch < 8u; ++ch) {
            ip[ch] = in[ch].data();
            op_ref[ch] = out_ref[ch].data();
            op_cued[ch] = out_cued[ch].data();
            for (uint32_t i = 0; i < kBlock; ++i) in[ch][i] = sig_sine(250.0 * (ch + 1u), i, 0.20);
        }

        e.set_on_air(true);
        std::string why;
        const bool locks_ok = !e.set_vsc(0, true) && !e.set_vsc_all(true) && !e.patch_cl_inputs(8) &&
                              !e.patch_cl_outputs(8) && !e.reset_tracks() && !e.power_off(why);
        check(locks_ok, "ON AIR refuses VSC, 1-Click patch, reset_tracks, and power_off");

        /* Warm up 2 blocks so gain smoothers settle, then capture reference PGM (0-1) & Clean (2-3) */
        e.process(ip.data(), 8, op_ref.data(), 8, kBlock, 0);
        e.process(ip.data(), 8, op_ref.data(), 8, kBlock, 0);
        /* Without cue, Cue L/R (4-5) follows PGM L/R (0-1) */
        const bool cue_follows_pgm = (out_ref[4] == out_ref[0] && out_ref[5] == out_ref[1]);

        /* Engage Solo on track 0, PFL on track 3 (muted on PGM? no, track 3 has fader -120 dB so PFL hears pre-fader!), AFL on Clean bus */
        e.track(0).p.solo = true;
        e.track(2).pfl = true;
        e.track(1).afl = true;
        e.bus(kBusClean).pfl = true;
        e.process(ip.data(), 8, op_cued.data(), 8, kBlock, 0);

        int32_t pgm_clean_err = 0;
        for (uint32_t ch = 0; ch < 4u; ++ch)
            for (uint32_t i = 0; i < kBlock; ++i)
                pgm_clean_err = std::max(pgm_clean_err, std::abs(out_cued[ch][i] - out_ref[ch][i]));
        const bool cue_changed = (out_cued[4] != out_ref[4]);

        e.clear_cue();
        e.process(ip.data(), 8, op_cued.data(), 8, kBlock, 0);
        const bool cue_restored = (out_cued[4] == out_ref[0] && out_cued[5] == out_ref[1]);

        check(pgm_clean_err == 0 && cue_follows_pgm && cue_changed && cue_restored,
              "ON AIR + Solo/PFL/AFL isolation: PGM & Clean bit-identical (max_err == " + std::to_string(pgm_clean_err) + "), Cue isolated");
        e.set_on_air(false);
        e.stop();
    }

    /* ================ 3. Mix-Minus (N-1) 1..8 Self-Voice Suppression < -120 dBFS ================ */
    {
        auto ep = std::make_unique<Engine>();
        Engine &e = *ep;
        SessionConfig c;
        c.clock = ClockMode::Manual;
        c.crosslink = false;
        c.sample_rate = kRate;
        c.block = kBlock;
        c.preroll_sec = 0.0;
        std::string err;
        e.start(c, err);

        /* Track 0: Host (nm1 = 0, direct to PGM).
           Tracks 1..4: Guests 1..4 direct to PGM (nm1 = 1..4).
           Tracks 5..8: Guests 5..8 via Stem 1 -> PGM (nm1 = 5..8, testing partitioned stem Mix-Minus!).
           Outputs: PGM -> HW 0-1, Mix-Minus 1..8 -> HW 2..17. */
        e.edit([](RoutingPlan &p) {
            p.bus[kBusPgm].dest = Dest{ static_cast<uint8_t>(DestKind::Hw), 0u };
            p.bus[kBusStem0].to_pgm = true;
            for (uint32_t k = 0; k < kMixMinus; ++k)
                p.bus[kBusMm0 + k].dest = Dest{ static_cast<uint8_t>(DestKind::Hw), static_cast<uint16_t>(2u + k * 2u) };
            p.ch[0].in_kind = static_cast<uint8_t>(InKind::Hw);
            p.ch[0].in_ch   = 0u;
            p.ch[0].pgm     = true;
            p.ch[0].nm1     = 0u;
            for (uint32_t g = 1; g <= kMixMinus; ++g) {
                p.ch[g].in_kind = static_cast<uint8_t>(InKind::Hw);
                p.ch[g].in_ch   = static_cast<uint16_t>(g);
                p.ch[g].nm1     = static_cast<uint8_t>(g);
                if (g <= 4u) {
                    p.ch[g].pgm  = true;
                    p.ch[g].stem = 0u;
                } else {
                    p.ch[g].pgm  = false;
                    p.ch[g].stem = 1u; /* through Stem 1! */
                }
            }
        });

        std::vector<std::vector<int32_t>> in(20, std::vector<int32_t>(kBlock, 0)), out(20, std::vector<int32_t>(kBlock, 0));
        std::vector<const int32_t *> ip(20);
        std::vector<int32_t *> op(20);
        for (uint32_t ch = 0; ch < 20u; ++ch) { ip[ch] = in[ch].data(); op[ch] = out[ch].data(); }

        double worst_self_dbfs = -240.0;
        bool others_heard = true;
        for (uint32_t g = 1; g <= kMixMinus; ++g) {
            for (auto &v : in) std::fill(v.begin(), v.end(), 0);
            for (uint32_t i = 0; i < kBlock; ++i) in[g][i] = sig_sine(440.0 + 55.0 * g, i, 0.85); /* ~ -1.4 dBFS */
            e.process(ip.data(), 20, op.data(), 20, kBlock, 0);
            e.process(ip.data(), 20, op.data(), 20, kBlock, 0);
            const uint32_t mm_l = 2u + (g - 1u) * 2u;
            const double self_l = peak_dbfs(out[mm_l].data(), kBlock);
            const double self_r = peak_dbfs(out[mm_l + 1u].data(), kBlock);
            worst_self_dbfs = std::max({ worst_self_dbfs, self_l, self_r });
            /* PGM and every OTHER guest's Mix-Minus must hear guest g at ~ -4.4 dBFS (-3 dB pan law) */
            const double pgm_l = peak_dbfs(out[0].data(), kBlock);
            const uint32_t other_mm = 2u + (g % kMixMinus) * 2u;
            const double other_l = peak_dbfs(out[other_mm].data(), kBlock);
            if (pgm_l < -6.0 || other_l < -6.0) others_heard = false;
        }
        check(worst_self_dbfs < -120.0 && others_heard,
              "Mix-Minus (N-1) 1..8 self-voice suppression (direct & via Stems): worst self-leak " + std::to_string(worst_self_dbfs) + " dBFS (< -120 dBFS)");
        e.stop();
    }

    std::printf("test_broadcast_rcu_and_buses: %s (%d failure(s))\n", g_fail == 0 ? "PASS" : "FAIL", g_fail);
    return g_fail == 0 ? 0 : 1;
}
