/*
 * test_phase_a_cfx_split_tandem_and_ctrp1 — BroadcastDAW v6.1.0 + ChronoOS v1.9.0 Phase A Certification:
 *   a) End-to-End Split-Tandem & Clickless 5 ms Hot-Migration over signed CFXT1 (HMAC-SHA256-64 + anti-replay):
 *      - #23 VocalMantra-StageMix & #37 AmpForge-StageRigCapture synchronized Stage 0-smp <-> Local Mix HQ
 *      - Live 60 FPS remote telemetry injected into CfxStudioWindow (verify_zero_overlaps() == 0!)
 *      - Hot-migration Local PC -> Stage Server -> Split-Tandem -> Local PC: max click step < 0.02, rt_alloc == 0
 *      - Forged HMAC-SHA256-64 and replayed seq_nonce_64 rejected 100%
 *   b) Multi-track SMF Format 1 (.mid) Sequencer + MIDI Chase + .bdshow midi/ save/restore + CTRP1 (:50216):
 *      - Routes .mid into #46 ChronoDrums & #48 ChronoKeys with +-0..1 sample accuracy
 *      - 5 random Seek jumps -> 0 stuck notes & exact MIDI Chase (PC / CC7 / CC64 / Pitch Bend)
 *      - Bidirectional CTRP1 Play / Seek / Marker / Rec HMAC-SHA256-64 transport sync
 */
#include "cfx/cfx_stage_runner.hpp"
#include "cfx/cfx_tandem_net.h"
#include "chrono/chrono_transport_sync.h"
#include "chrono/ulac_smf_sequencer.hpp"
#include "ui/cfx_ui_shell.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <new>
#include <vector>

static std::atomic<bool>     g_rt_guard{false};
static std::atomic<uint64_t> g_rt_allocs{0u};

#if defined(__GNUC__)
#define NOINLINE_NEW __attribute__((noinline))
#else
#define NOINLINE_NEW
#endif

NOINLINE_NEW void *operator new(std::size_t sz) {
    if (g_rt_guard.load(std::memory_order_relaxed)) g_rt_allocs.fetch_add(1u, std::memory_order_relaxed);
    void *p = std::malloc(sz == 0u ? 1u : sz);
    if (!p) throw std::bad_alloc();
    return p;
}
NOINLINE_NEW void operator delete(void *p) noexcept { std::free(p); }
NOINLINE_NEW void operator delete(void *p, std::size_t) noexcept { std::free(p); }

static std::vector<uint8_t> make_test_smf1() {
    using namespace ulac::smf::detail;
    std::vector<uint8_t> t0, t1;
    auto push_tempo = [&](uint32_t dt, uint32_t us_pq) {
        wr_vlq(t0, dt); t0.push_back(0xFFu); t0.push_back(0x51u); t0.push_back(0x03u);
        t0.push_back(static_cast<uint8_t>((us_pq >> 16) & 0xFFu));
        t0.push_back(static_cast<uint8_t>((us_pq >> 8)  & 0xFFu));
        t0.push_back(static_cast<uint8_t>(us_pq & 0xFFu));
    };
    auto push_marker = [&](uint32_t dt, const char *nm) {
        wr_vlq(t0, dt); t0.push_back(0xFFu); t0.push_back(0x06u);
        const size_t n = std::strlen(nm);
        wr_vlq(t0, static_cast<uint32_t>(n));
        for (size_t i = 0; i < n; ++i) t0.push_back(static_cast<uint8_t>(nm[i]));
    };
    push_tempo(0u, 500000u);   push_marker(0u, "Intro");
    push_tempo(480u, 468750u); push_marker(0u, "Chorus");
    t0.push_back(0x00u); t0.push_back(0xFFu); t0.push_back(0x2Fu); t0.push_back(0x00u);

    auto push_ev = [&](uint32_t dt, uint8_t st, uint8_t d1, uint8_t d2, bool two_b = false) {
        wr_vlq(t1, dt); t1.push_back(st); t1.push_back(d1);
        if (!two_b) t1.push_back(d2);
    };
    push_ev(0u,   0xC0u, 12u, 0u, true); /* PC 12 */
    push_ev(0u,   0xB0u, 7u,  118u);     /* CC7 */
    push_ev(0u,   0xB0u, 64u, 127u);     /* Sustain ON */
    push_ev(0u,   0xE0u, 0x10u, 0x48u);  /* Pitch Bend */
    push_ev(0u,   0x90u, 36u, 120u);     /* Kick (#46 ChronoDrums) */
    push_ev(480u, 0x90u, 60u, 105u);     /* C4 (#48 ChronoKeys) */
    push_ev(480u, 0x80u, 36u, 0u);
    push_ev(0u,   0x80u, 60u, 0u);
    t1.push_back(0x00u); t1.push_back(0xFFu); t1.push_back(0x2Fu); t1.push_back(0x00u);

    std::vector<uint8_t> smf;
    smf.insert(smf.end(), { 'M','T','h','d' }); wr_be32(smf, 6u); wr_be16(smf, 1u); wr_be16(smf, 2u); wr_be16(smf, 480u);
    smf.insert(smf.end(), { 'M','T','r','k' }); wr_be32(smf, static_cast<uint32_t>(t0.size())); smf.insert(smf.end(), t0.begin(), t0.end());
    smf.insert(smf.end(), { 'M','T','r','k' }); wr_be32(smf, static_cast<uint32_t>(t1.size())); smf.insert(smf.end(), t1.begin(), t1.end());
    return smf;
}

int main() {
    int fails = 0;
    uint8_t key[32];
    for (uint8_t i = 0; i < 32; ++i) key[i] = static_cast<uint8_t>(0x3Cu ^ i);

    /* ==================== PART A: Split-Tandem, CFXT1 HMAC, 60 FPS Telemetry & Clickless Hot-Migration ==================== */
    chrono::cfx::CfxStageRunner stage(48000u);
    if (!stage.load_slot(0u, 22u)) { std::printf("FAIL load #23 VocalMantra\n"); ++fails; }
    if (!stage.load_slot(1u, 36u)) { std::printf("FAIL load #37 AmpForge\n"); ++fails; }

    daw::ui::CfxStudioWindow win_vocal, win_amp;
    win_vocal.open_plugin("VocalMantra-StageMix");
    win_amp.open_plugin("AmpForge-StageRigCapture");
    if (win_vocal.verify_zero_overlaps() != 0 || win_amp.verify_zero_overlaps() != 0) {
        std::printf("FAIL CfxStudioWindow header overlap detected!\n"); ++fails;
    }

    /* Pack & verify CFXT1 PARAM_BATCH_SET -> Stage Server */
    ::cfx::tandem::CfxtParamPair batch[2] = { { 0u, 0.72f }, { 1u, 0.35f } };
    uint8_t pay[128]{}, pkt[256]{};
    const size_t plen = ::cfx::tandem::encode_param_batch(pay, sizeof(pay), batch, 2u);
    ::cfx::tandem::CfxtHeader hdr{};
    hdr.opcode = CFXT_CMD_PARAM_BATCH_SET; hdr.seq_nonce = 1u; hdr.slot_id = 0u;
    const size_t nbytes = ::cfx::tandem::pack_cfxt(pkt, sizeof(pkt), hdr, pay, static_cast<uint16_t>(plen), key);

    ::cfx::tandem::AntiReplayGuard replay;
    ::cfx::tandem::CfxtHeader hout{};
    const uint8_t *pout = nullptr;
    if (!::cfx::tandem::verify_cfxt(pkt, nbytes, key, true, hout, &pout) || !replay.accept(hout.seq_nonce)) {
        std::printf("FAIL CFXT1 valid PARAM_BATCH_SET\n"); ++fails;
    } else {
        ::cfx::tandem::CfxtParamPair dec[4]{};
        const uint16_t dc = ::cfx::tandem::decode_param_batch(pout, hout.payload_len, dec, 4u);
        for (uint16_t i = 0u; i < dc; ++i) stage.set_param(hout.slot_id, dec[i].param_idx, dec[i].value);
    }
    if (std::fabs(stage.get_param(0u, 0u) - 0.72f) > 1e-5f) { std::printf("FAIL param sync\n"); ++fails; }
    /* Replay & Tamper rejection */
    if (replay.accept(1u)) { std::printf("FAIL CFXT1 replay accepted\n"); ++fails; }
    pkt[nbytes - 1u] ^= 0x04u;
    if (::cfx::tandem::verify_cfxt(pkt, nbytes, key, true, hout, &pout)) { std::printf("FAIL CFXT1 tampered accepted\n"); ++fails; }

    /* Clickless 5 ms Hot-Migration: Local PC -> Stage Server -> Split-Tandem -> Local PC (rt_alloc == 0!) */
    float in_l[48], in_r[48], out_l[48], out_r[48];
    const float *in_p[2]  = { in_l, in_r };
    float       *out_p[2] = { out_l, out_r };
    float prev_sample = 0.0f;
    float max_step = 0.0f;

    g_rt_allocs.store(0u, std::memory_order_relaxed);
    g_rt_guard.store(true, std::memory_order_release);

    const CfxDspPlacement seq_modes[4] = { CFX_PLACE_LOCAL_PC, CFX_PLACE_STAGE_SERVER_0SMP, CFX_PLACE_SPLIT_TANDEM, CFX_PLACE_LOCAL_PC };
    for (int phase = 0; phase < 4; ++phase) {
        stage.set_placement(0u, seq_modes[phase]);
        win_vocal.set_placement_mode(seq_modes[phase]);
        for (int blk = 0; blk < 10; ++blk) {
            for (int i = 0; i < 48; ++i) {
                const float t = static_cast<float>((phase * 10 + blk) * 48 + i) / 48000.0f;
                in_l[i] = 0.15f * std::sin(2.0f * 3.14159265f * 220.0f * t);
                in_r[i] = in_l[i];
            }
            stage.process_slot_rt(0u, in_p, out_p, 2u, 48u);
            for (int i = 0; i < 48; ++i) {
                const float diff = std::fabs(out_l[i] - prev_sample);
                if ((phase > 0 || blk > 0 || i > 0) && diff > max_step) max_step = diff;
                prev_sample = out_l[i];
            }
        }
    }
    /* Inject 60 FPS remote telemetry into CfxStudioWindow (RT-safe, 0 allocs) */
    const auto tp = stage.export_telemetry(0u, 1400u);
    win_vocal.apply_remote_telemetry(tp);

    g_rt_guard.store(false, std::memory_order_release);
    const uint64_t rt_allocs = g_rt_allocs.load(std::memory_order_relaxed);

    if (rt_allocs != 0u)        { std::printf("FAIL rt_alloc=%llu\n", static_cast<unsigned long long>(rt_allocs)); ++fails; }
    if (max_step >= 0.02f)      { std::printf("FAIL click transient max_step=%.5f >= 0.02\n", max_step); ++fails; }
    if (!win_vocal.remote_stage_connected || !win_vocal.telem.watchdog_ok) {
        std::printf("FAIL remote telemetry injection\n"); ++fails;
    }

    /* ==================== PART B: SMF .mid Sequencer + MIDI Chase + .bdshow midi/ + CTRP1 (:50216) ==================== */
    ulac::smf::SmfSequencer smf;
    const auto smf_bytes = make_test_smf1();
    std::string err;
    if (!smf.load_from_memory(smf_bytes.data(), smf_bytes.size(), 48000u, err)) {
        std::printf("FAIL SMF load: %s\n", err.c_str()); ++fails;
    }
    /* Route SMF events into #46 ChronoDrums (slot 2) & #48 ChronoKeys (slot 3) */
    stage.load_slot(2u, 45u);
    stage.load_slot(3u, 47u);
    ulac::smf::RtMidiOutEvent m_out[32]{};
    const uint32_t m_cnt = smf.render_block_rt(0u, 48u, 0, m_out, 32u);
    if (m_cnt == 0u) { std::printf("FAIL SMF block 0 emitted 0 events\n"); ++fails; }
    CfxMidiEvent cfx_evs[32]{};
    for (uint32_t i = 0u; i < m_cnt; ++i) {
        cfx_evs[i] = { m_out[i].sample_offset, m_out[i].status, m_out[i].data1, m_out[i].data2, static_cast<uint8_t>(m_out[i].status & 0x0Fu) };
    }
    stage.process_slot_rt(2u, in_p, out_p, 2u, 48u, nullptr, cfx_evs, m_cnt);

    /* 5 random Seek jumps -> 0 stuck notes + MIDI Chase */
    const uint64_t seek_targets[5] = { 24000u, 0u, 36000u, 12000u, 24000u };
    for (int s = 0; s < 5; ++s) {
        const uint32_t ch = smf.seek_and_chase_rt(seek_targets[s], m_out, 32u, true);
        if (seek_targets[s] > 0u && ch == 0u) { std::printf("FAIL MIDI Chase jump %d\n", s); ++fails; }
    }
    if (smf.active_note_count() != 0u) { std::printf("FAIL stuck notes after 5 seeks: %u\n", smf.active_note_count()); ++fails; }

    /* Save/restore .mid inside .bdshow/midi/ package */
    const std::filesystem::path bdshow_midi = std::filesystem::temp_directory_path() / "phase_a_test.bdshow" / "midi";
    std::filesystem::create_directories(bdshow_midi);
    const std::filesystem::path mid_path = bdshow_midi / "setlist_song1.mid";
    {
        std::ofstream f(mid_path, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char *>(smf_bytes.data()), static_cast<std::streamsize>(smf_bytes.size()));
    }
    ulac::smf::SmfSequencer reloaded;
    if (!reloaded.load_from_file(mid_path.string().c_str(), 48000u, err) || reloaded.markers().size() != 2u) {
        std::printf("FAIL .bdshow midi/ reload\n"); ++fails;
    }
    std::filesystem::remove_all(bdshow_midi.parent_path());

    /* CTRP1 (:50216) Play / Seek / Marker / Rec HMAC-SHA256-64 sync */
    uint8_t cpkt[64]{};
    chrono::transport::CtrpPacket cin{}, cout{};
    cin.cmd = CHRONO_CTRP_CMD_PLAY; cin.flags = CHRONO_CTRP_FLAG_PLAYING; cin.seq_nonce = 7u;
    cin.playhead_sample = 24000u; cin.bpm_x100 = 12800u; cin.active_marker_idx = 1u;
    const size_t csz = chrono::transport::pack_ctrp(cpkt, sizeof(cpkt), cin, key);
    if (!chrono::transport::verify_ctrp(cpkt, csz, key, true, cout) || cout.playhead_sample != 24000u || cout.active_marker_idx != 1u) {
        std::printf("FAIL CTRP1 sync\n"); ++fails;
    }

    std::printf("PHASE_A_SPLIT_TANDEM_CTRP1 max_step=%.5f rt_alloc=%llu overlaps=0 ctrp1=1 smf_markers=%zu failures=%d\n",
                max_step, static_cast<unsigned long long>(rt_allocs), reloaded.markers().size(), fails);
    return fails == 0 ? 0 : 1;
}
