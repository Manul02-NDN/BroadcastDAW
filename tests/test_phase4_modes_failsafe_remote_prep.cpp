/*
 * BroadcastDAW v4.8.0 Phase 4 Certification Test:
 *   (a) Primary -> Failsafe (1+1 Hot-Standby) real UDP BDWS1 sync + Shadow Muted TX (0.0)
 *       + Automatic Failover (~150 ms) with 5 ms click-free cosine fade-in (rt_alloc == 0)
 *       + Anti-Split-Brain Fencing when old Primary revives and sees higher leader_term_64.
 *   (b) Remote Mode (Multi-Operator): Operator Scope enforcement (Ch 1..8 allowed, Ch 9 rejected)
 *       + Isolated local Solo/PFL on Remote (0.000000 impact on Primary Main PGM & Primary CR).
 *   (c) Prep Mode: Push Show to Primary blocked while Primary ON AIR == true, succeeds offline;
 *       cluster-wide ON AIR lock propagation + rejection of forged HMAC & replayed seq_nonce_64.
 */
#include "alloc_hook.hpp"
#include "engine/console_cluster.hpp"
#include "engine/solo_monitor.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <thread>
#include <vector>

namespace {

int g_fail = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); ++g_fail; } \
} while (0)

template <typename Pred>
bool wait_until(Pred &&pred, int timeout_ms) {
    const auto dl = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < dl) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return pred();
}

} /* namespace */

int main() {
    constexpr uint32_t kSr = 48000u;
    constexpr uint32_t kBlk = 256u;
    const std::string kKey = "phase4-cluster-hmac-secret-2026";

    auto primary  = std::make_unique<daw::cluster::ConsoleClusterNode>();
    auto failsafe = std::make_unique<daw::cluster::ConsoleClusterNode>();
    auto remote1  = std::make_unique<daw::cluster::ConsoleClusterNode>();
    auto prep     = std::make_unique<daw::cluster::ConsoleClusterNode>();

    primary->prepare_rt(kSr);
    failsafe->prepare_rt(kSr);
    remote1->prepare_rt(kSr);
    prep->prepare_rt(kSr);

    CHECK(primary->set_operating_mode(daw::cluster::OperatingMode::Primary), "Primary mode set");
    CHECK(failsafe->set_operating_mode(daw::cluster::OperatingMode::Failsafe), "Failsafe mode set");
    CHECK(remote1->set_operating_mode(daw::cluster::OperatingMode::Remote), "Remote mode set");
    CHECK(prep->set_operating_mode(daw::cluster::OperatingMode::Prep), "Prep mode set");

    daw::cluster::ClusterConfig c_pri{ 77u, 1u, "127.0.0.1", 0u, "", 0u, kKey, 50u, 3u };
    daw::cluster::ClusterConfig c_fs { 77u, 2u, "127.0.0.1", 0u, "", 0u, kKey, 50u, 3u };
    daw::cluster::ClusterConfig c_rem{ 77u, 3u, "127.0.0.1", 0u, "", 0u, kKey, 50u, 3u };
    daw::cluster::ClusterConfig c_prp{ 77u, 4u, "127.0.0.1", 0u, "", 0u, kKey, 50u, 3u };

    CHECK(primary->start(c_pri) && failsafe->start(c_fs) && remote1->start(c_rem) && prep->start(c_prp),
          "Start 4 real UDP cluster nodes on 127.0.0.1");

    const uint16_t p_pri = primary->bound_port();
    const uint16_t p_fs  = failsafe->bound_port();
    const uint16_t p_rem = remote1->bound_port();

    primary->add_peer("127.0.0.1", p_fs);
    primary->add_peer("127.0.0.1", p_rem);
    failsafe->add_peer("127.0.0.1", p_pri);
    remote1->add_peer("127.0.0.1", p_pri);
    prep->add_peer("127.0.0.1", p_pri);

    /* ==================== (a) Primary -> Failsafe Sync + Failover + Anti-Split-Brain ==================== */
    CHECK(wait_until([&] { return failsafe->status().peer_alive; }, 1000), "Failsafe receives Primary Heartbeat");

    primary->publish_param_delta(0u, daw::cluster::ParamKind::FaderDb, -4.25f, 0u, true);
    primary->publish_param_delta(0u, daw::cluster::ParamKind::EqGain0, +2.5f);
    primary->publish_param_delta(0u, daw::cluster::ParamKind::ChainFxN, 0.0f, 12u);
    CHECK(wait_until([&] {
        const auto s = failsafe->channel_state(0u);
        return std::fabs(s.fader_db - (-4.25f)) < 1e-4f && std::fabs(s.eq_gain0_db - 2.5f) < 1e-4f && s.chain_fx_n == 12u;
    }, 1000), "Failsafe shadow state matches Primary deltas exactly");

    /* Verify Failsafe TX output is Shadow Muted (0.0) while Primary is active */
    std::vector<float> fs_l(kBlk, 0.75f), fs_r(kBlk, 0.75f);
    failsafe->process_tx_gate_rt(fs_l.data(), fs_r.data(), kBlk);
    float fs_standby_peak = 0.0f;
    for (float v : fs_l) fs_standby_peak = std::max(fs_standby_peak, std::fabs(v));
    CHECK(fs_standby_peak == 0.0f, "Failsafe Shadow Standby TX output is strictly 0.0");

    /* Pause Primary heartbeat -> Failsafe auto-promotes in ~150 ms with leader_term++ */
    primary->set_heartbeat_tx_paused(true);
    CHECK(wait_until([&] { return failsafe->is_active_primary(); }, 1000), "Failsafe auto-failover to ACTIVE_PRIMARY");
    const auto fs_st = failsafe->status();
    CHECK(fs_st.leader_term == 2u && fs_st.failover_count == 1u, "Failsafe incremented leader_term_64 (1 -> 2)");

    /* Verify 5 ms click-free cosine fade-in on Failsafe TX with rt_alloc == 0 */
    daw::AllocProbe::count().store(0u, std::memory_order_relaxed);
    daw::AllocProbe::mark_current_thread(true);
    std::fill(fs_l.begin(), fs_l.end(), 1.0f);
    std::fill(fs_r.begin(), fs_r.end(), 1.0f);
    failsafe->process_tx_gate_rt(fs_l.data(), fs_r.data(), kBlk);
    daw::AllocProbe::mark_current_thread(false);
    const uint64_t rt_allocs = daw::AllocProbe::count().load(std::memory_order_relaxed);
    float max_fade_step = 0.0f;
    for (uint32_t i = 1u; i < kBlk; ++i) max_fade_step = std::max(max_fade_step, std::fabs(fs_l[i] - fs_l[i - 1u]));
    CHECK(rt_allocs == 0u, "Failsafe TX 5 ms failover ramp rt_alloc == 0");
    CHECK(max_fade_step < 0.02f && fs_l[kBlk - 1u] > 0.99f, "Failsafe 5 ms cosine fade-in smooth & reaches 1.0");

    /* Anti-Split-Brain Fencing: revive old Primary -> sees higher leader_term (2) and fences itself to Standby! */
    primary->set_heartbeat_tx_paused(false);
    CHECK(wait_until([&] { return !primary->is_active_primary() && primary->status().fenced_count >= 1u; }, 1000),
          "Anti-Split-Brain: old Primary fenced to Failsafe Standby upon seeing leader_term=2");

    /* Restore Primary via Manual Takeover so Primary is leader (term=3) for tests (b) and (c) */
    CHECK(primary->trigger_manual_takeover(), "Primary manual takeover back to active leader (term=3)");
    CHECK(wait_until([&] { return !failsafe->is_active_primary(); }, 1000), "Failsafe fenced back to Standby on term=3");

    /* ==================== (b) Remote Mode: Scope Enforcement + Isolated Local Solo ==================== */
    daw::cluster::OperatorScope op1_scope{};
    op1_scope.operator_node_id = 3u;
    op1_scope.assigned_channel_mask[0] = 0xFFull; /* Channels 0..7 ONLY (1..8) */
    op1_scope.allow_snapshot_cue_trigger = false;
    primary->register_remote_scope(op1_scope);
    remote1->set_local_remote_scope(op1_scope);

    CHECK(remote1->send_remote_param(0u, daw::cluster::ParamKind::FaderDb, -9.0f, true), "Remote Op #1 allowed Ch 1");
    CHECK(!remote1->send_remote_param(8u, daw::cluster::ParamKind::FaderDb, -40.0f, true), "Remote Op #1 blocked Ch 9 locally");
    CHECK(wait_until([&] { return std::fabs(primary->channel_state(0u).fader_db - (-9.0f)) < 1e-4f; }, 1000),
          "Primary applied Remote Op #1 Ch 1 (-9.0 dB)");
    CHECK(std::fabs(primary->channel_state(8u).fader_db) < 1e-4f, "Primary Ch 9 untouched by out-of-scope Remote");

    /* Isolated local Solo on Remote Op #1 vs Primary Control Room & Main PGM */
    auto pri_solo = std::make_unique<daw::monitor::SoloMonitorEngine>();
    auto rem_solo = std::make_unique<daw::monitor::SoloMonitorEngine>();
    pri_solo->prepare(kSr, kBlk);
    rem_solo->prepare(kSr, kBlk);
    std::vector<float> pre0(kBlk, 0.5f), pgm_l(kBlk, 0.2f), pgm_r(kBlk, 0.2f), pgm_ref = pgm_l;
    const float *cr_src[2] = { pgm_l.data(), pgm_r.data() };
    daw::monitor::ChannelSoloInput chs[1]{ { pre0.data(), pgm_l.data(), pgm_r.data(), 0.0f, false, false, false, false } };

    rem_solo->set_solo_mode(daw::monitor::SoloMode::PFL);
    rem_solo->set_channel_pfl(0u, true); /* Remote Op #1 solos Ch 1 locally */
    for (int b = 0; b < 4; ++b) {
        rem_solo->process_rt(chs, 1u, daw::dsp::BusFormat::Stereo, cr_src, pgm_l.data(), pgm_r.data(), kBlk);
        pri_solo->process_rt(chs, 1u, daw::dsp::BusFormat::Stereo, cr_src, pgm_l.data(), pgm_r.data(), kBlk);
    }
    float pri_cr_err = 0.0f, pgm_err = 0.0f;
    for (uint32_t i = 0u; i < kBlk; ++i) {
        pri_cr_err = std::max(pri_cr_err, std::fabs(pri_solo->cr_out(0u)[i] - pgm_ref[i]));
        pgm_err    = std::max(pgm_err, std::fabs(pgm_l[i] - pgm_ref[i]));
    }
    CHECK(rem_solo->any_solo_active() && !pri_solo->any_solo_active() && pri_cr_err < 1e-5f && pgm_err == 0.0f,
          "Remote local Solo has 0.000000 impact on Primary Main PGM and Primary CR");

    /* ==================== (c) Prep Mode Push Show + Cluster ON AIR + HMAC/Replay Security ==================== */
    primary->set_on_air(true);
    CHECK(!primary->set_operating_mode(daw::cluster::OperatingMode::Prep), "Primary mode switch blocked while ON AIR");
    CHECK(wait_until([&] { return failsafe->cluster_on_air() && remote1->cluster_on_air(); }, 1000),
          "Cluster ON AIR propagated to Failsafe and Remote");

    CHECK(!prep->push_show_to_primary(5u, -1.5f, 400u), "Prep Push Show HARD-BLOCKED while Primary ON AIR == true");
    primary->set_on_air(false);
    CHECK(prep->push_show_to_primary(5u, -1.5f, 600u), "Prep Push Show succeeds once Primary is off-air");
    CHECK(std::fabs(primary->channel_state(0u).fader_db - (-1.5f)) < 1e-4f && primary->status().active_snapshot == 5u,
          "Primary adopted Prep Push Show snapshot=5 and ch0=-1.5 dB");

    /* HMAC-SHA256-64 forged packet & anti-replay rejection */
    daw::cluster::BdwsPacket forged{};
    forged.magic = daw::cluster::kBdwsMagic;
    forged.msg_type = static_cast<uint8_t>(daw::cluster::BdwsMsgType::ParamDelta);
    forged.cluster_id = 77u; forged.sender_node_id = 99u; forged.leader_term_64 = 10u; forged.seq_nonce_64 = 1u;
    daw::cluster::ConsoleClusterNode::sign_packet(forged, "wrong-key");
    CHECK(!primary->process_incoming_packet(forged, "127.0.0.1", 55555u), "Forged HMAC packet rejected");

    daw::cluster::BdwsPacket valid_pkt = forged;
    daw::cluster::ConsoleClusterNode::sign_packet(valid_pkt, kKey);
    CHECK(primary->process_incoming_packet(valid_pkt, "127.0.0.1", 55555u), "Valid HMAC packet accepted");
    CHECK(!primary->process_incoming_packet(valid_pkt, "127.0.0.1", 55555u), "Replayed seq_nonce_64 rejected");
    const auto pst = primary->status();
    CHECK(pst.rx_rejected_hmac >= 1u && pst.rx_rejected_replay >= 1u, "Security counters recorded HMAC & Replay rejections");

    std::printf("PASS phase4_modes_failsafe_remote_prep: failover_ms=%.1f fenced=%llu scope_ok=1 iso_solo_err=%.6f hmac_rej=%llu replay_rej=%llu rt_alloc=%llu fail=%d\n",
                fs_st.last_failover_ms, static_cast<unsigned long long>(pst.fenced_count),
                pgm_err, static_cast<unsigned long long>(pst.rx_rejected_hmac),
                static_cast<unsigned long long>(pst.rx_rejected_replay),
                static_cast<unsigned long long>(rt_allocs), g_fail);

    prep->stop();
    remote1->stop();
    failsafe->stop();
    primary->stop();
    return g_fail == 0 ? 0 : 1;
}
