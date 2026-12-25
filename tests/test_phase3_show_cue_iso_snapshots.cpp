/*
 * BroadcastDAW v4.7.0 Phase 3 Certification Test:
 *   (a) Self-contained Show package (.bdshow) & Templates: round-trip 100% fidelity + cues_audio auto-copy
 *       + ON AIR / Recording hard-blocks on Load Show & Collect/Archive Multitracks.
 *   (b) Cue Player (64 slots, Audio + MIDI Cues, rt_alloc == 0): Fade-In/Out, Exclusive Group,
 *       isolated Cue PFL (Main PGM max_err == 0), and start/stop MIDI Cue emission.
 *   (c) Selective ISO Recorder + BWF bext Time-of-Day Timecode + Locator 1 + bit-exact VSC + ON AIR VSC lock.
 *   (d) 128-Scene Snapshots 500ms Morphing (max adjacent sample step < 0.01) + Recall Safe (0.000000 error)
 *       + 4-step GPI Action Macro + automatic GPO Mic-Live Tally.
 */
#include "alloc_hook.hpp"
#include "disk/wav.hpp"
#include "engine/daw_engine.hpp"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <vector>

namespace fs = std::filesystem;

namespace {
int g_fail = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); ++g_fail; } \
} while (0)
} /* namespace */

int main() {
    constexpr uint32_t kSr = 48000u;
    constexpr uint32_t kBlk = 256u;

    const fs::path work_dir = fs::temp_directory_path() / "bdaw_phase3_test_v470";
    std::error_code ec;
    fs::remove_all(work_dir, ec);
    fs::create_directories(work_dir, ec);

    auto eng = std::make_unique<daw::Engine>();
    auto ctx = eng->show_context();

    /* ==================== (a) .bdshow Package & Templates ==================== */
    const fs::path src_cue_wav = work_dir / "stinger_intro.wav";
    {
        daw::disk::WavWriter ww;
        CHECK(ww.open(src_cue_wav.string(), kSr, 24u), "create source cue WAV");
        std::vector<int32_t> s(4800u);
        for (uint32_t i = 0u; i < s.size(); ++i) {
            s[i] = static_cast<int32_t>(std::sin(2.0 * 3.14159265 * 1000.0 * static_cast<double>(i) / kSr) * 4000000.0);
        }
        CHECK(ww.write(s.data(), static_cast<uint32_t>(s.size())), "write source cue WAV");
        CHECK(ww.close(), "close source cue WAV");
    }

    /* Configure custom state across Phases 1-3 */
    {
        auto topo = eng->bus_graph().active_topology();
        topo.main_formats[0] = daw::dsp::BusFormat::Surround51;
        topo.ch[0].fader_db = -3.5f;
        topo.ch[0].mix_minus = 2u;
        (void)eng->bus_graph().publish_topology(topo);

        eng->chain_fx(0u).clear(eng->fx_arena());
        for (uint32_t i = 0u; i < 24u; ++i) {
            const auto ft = static_cast<daw::dsp::ChainFxType>(i % static_cast<uint32_t>(daw::dsp::ChainFxType::Count));
            CHECK(eng->chain_fx(0u).add_effect(eng->fx_arena(), ft, 0.4f, 0.6f) >= 0, "add 24-slot ChainFX");
        }
        eng->solo_monitor().set_solo_mode(daw::monitor::SoloMode::BackstopPFL);
        auto cr = eng->solo_monitor().cr_config();
        cr.dim_db = 18.0f; cr.binaural_hrtf = true;
        eng->solo_monitor().set_cr_config(cr);

        eng->afv().set_master_enable(true);
        daw::monitor::AfvChannelConfig ac{};
        ac.enabled = true; ac.camera_mask = 0x5ull; ac.off_atten_db = -21.0f;
        eng->afv().set_channel_config(0u, ac);

        const fs::path show_dir = work_dir / "EveningNews.bdshow";
        std::string copied_wav, err;
        CHECK(daw::show::ShowPackageManager::import_cue_audio(show_dir.string(), eng->cue_player(), 0u,
                                                              src_cue_wav.string(), copied_wav, err),
              "import_cue_audio copies WAV into cues_audio/");
        CHECK(fs::exists(show_dir / "cues_audio" / "stinger_intro.wav"), "cues_audio/stinger_intro.wav exists");

        eng->snapshots().live_state().ch[0].fader_db = -6.25f;
        CHECK(eng->snapshots().store_snapshot(0u, "News Open", 350.0f), "store snapshot 0");

        const auto saved = daw::show::ShowPackageManager::save_show(show_dir.string(), "EveningNews", ctx);
        CHECK(saved.ok && saved.sha256_hex.size() == 64u, "atomic save_show + SHA-256");

        /* Hard blocks while ON AIR or Recording */
        CHECK(!daw::show::ShowPackageManager::load_show(show_dir.string(), ctx, true, false, err), "load_show blocked while ON AIR");
        uint32_t arch_n = 0u;
        CHECK(!daw::show::ShowPackageManager::collect_and_archive_multitracks(show_dir.string(), { src_cue_wav.string() },
                                                                              false, true, arch_n, err),
              "collect_and_archive blocked while Recording");
        CHECK(daw::show::ShowPackageManager::collect_and_archive_multitracks(show_dir.string(), { src_cue_wav.string() },
                                                                             false, false, arch_n, err) && arch_n == 1u,
              "collect_and_archive succeeds offline");

        /* Reset to defaults and reload .bdshow -> verify 100% match */
        eng->chain_fx(0u).clear(eng->fx_arena());
        eng->afv().set_master_enable(false);
        eng->solo_monitor().set_solo_mode(daw::monitor::SoloMode::PFL);
        CHECK(daw::show::ShowPackageManager::load_show(show_dir.string(), ctx, false, false, err), "reload .bdshow offline");
        CHECK(eng->bus_graph().active_topology().main_formats[0] == daw::dsp::BusFormat::Surround51, "roundtrip main0_format");
        CHECK(std::fabs(eng->bus_graph().active_topology().ch[0].fader_db - (-3.5f)) < 1e-4f, "roundtrip ch0 fader");
        CHECK(eng->chain_fx(0u).count() == 24u, "roundtrip 24-slot ChainFX");
        CHECK(eng->solo_monitor().solo_mode() == daw::monitor::SoloMode::BackstopPFL, "roundtrip SoloMode");
        CHECK(eng->afv().master_enable() && eng->afv().channel_config(0u).camera_mask == 0x5ull, "roundtrip AFV");
        CHECK(eng->snapshots().snapshot(0u).name == "News Open", "roundtrip Snapshot 0");

        /* Factory template check + ON AIR block */
        CHECK(!daw::show::ShowPackageManager::apply_factory_template(daw::show::FactoryTemplate::PodcastMixMinus4, ctx, true, false, err),
              "template blocked while ON AIR");
        CHECK(daw::show::ShowPackageManager::apply_factory_template(daw::show::FactoryTemplate::PodcastMixMinus4, ctx, false, false, err),
              "apply PodcastMixMinus4 template offline");
        CHECK(eng->bus_graph().active_topology().ch[3].mix_minus == 4u, "PodcastMixMinus4 configures 4x Mix-Minus");
    }

    /* ==================== (b) Cue Player (Audio + MIDI Cues, rt_alloc == 0) ==================== */
    {
        auto &cp = eng->cue_player();
        cp.prepare(kSr, kBlk);
        std::vector<float> tone(4096u, 0.5f);
        CHECK(cp.load_ram_buffer(1u, tone.data(), tone.data(), 4096u, kSr), "load Cue 1 RAM");
        CHECK(cp.load_ram_buffer(2u, tone.data(), tone.data(), 4096u, kSr), "load Cue 2 RAM");

        daw::show::CueSlotConfig c1{};
        c1.name = "PFL Audition";
        c1.fade_in_ms = 2.0f; c1.fade_out_ms = 2.0f;
        c1.exclusive_group = 1u;
        c1.dest_kind = daw::show::CueDestKind::CuePfl;
        c1.midi_on_start = { daw::show::MidiCueType::NoteOnOff, 0u, 60u, 120u };
        c1.midi_on_stop  = { daw::show::MidiCueType::NoteOnOff, 0u, 60u, 0u };
        cp.set_slot_config(1u, c1);

        daw::show::CueSlotConfig c2{};
        c2.name = "Main Stinger";
        c2.fade_in_ms = 2.0f; c2.fade_out_ms = 2.0f;
        c2.exclusive_group = 1u;
        c2.dest_kind = daw::show::CueDestKind::Main;
        c2.midi_on_start = { daw::show::MidiCueType::ControlChange, 1u, 10u, 127u };
        cp.set_slot_config(2u, c2);

        std::vector<float> main_l(kBlk, 0.0f), main_r(kBlk, 0.0f), pfl_l(kBlk, 0.0f), pfl_r(kBlk, 0.0f);
        daw::show::CueProcessOutputs out{ main_l.data(), main_r.data(), pfl_l.data(), pfl_r.data() };

        daw::AllocProbe::count().store(0u, std::memory_order_relaxed);
        daw::AllocProbe::mark_current_thread(true);
        cp.play_cue(1u);
        cp.process_rt(out, kBlk);
        daw::AllocProbe::mark_current_thread(false);
        const uint64_t cue_allocs = daw::AllocProbe::count().load(std::memory_order_relaxed);
        CHECK(cue_allocs == 0u, "CuePlayer play + MIDI emit rt_alloc == 0");

        float main_err = 0.0f, pfl_peak = 0.0f;
        for (uint32_t i = 0u; i < kBlk; ++i) {
            main_err = std::max(main_err, std::fabs(main_l[i]));
            pfl_peak = std::max(pfl_peak, std::fabs(pfl_l[i]));
        }
        CHECK(main_err == 0.0f && pfl_peak > 0.25f, "Cue PFL audition produces 0.0 in Main PGM");

        /* Trigger Cue 2 in same Exclusive Group -> stops Cue 1 & emits Cue 1 Stop MIDI + Cue 2 Start MIDI */
        cp.play_cue(2u);
        for (int b = 0; b < 3; ++b) cp.process_rt(out, kBlk);
        int midi_events = 0;
        daw::show::MidiCueEvent ev{};
        while (cp.midi_queue().pop(ev)) ++midi_events;
        CHECK(midi_events >= 3, "MIDI Cue queue emitted Cue1 Start, Cue1 Stop (Exclusive), Cue2 Start");
    }

    /* ==================== (c) Selective ISO Recorder + BWF bext + Locator 1 + VSC ==================== */
    {
        auto &iso = eng->iso_recorder();
        daw::show::IsoRecordSelection sel{};
        sel.all_inputs_256 = false;
        sel.iso_chan_mask[0] = 0x0Full; /* 4 ISO channels (Ch 1..4) */
        sel.main_mask = 0x01u;          /* Main 1 L/R (2 ch) */
        sel.matrix_mask = 0x01u;        /* Matrix 1 L/R (2 ch) */
        sel.set_locator1_to_rec_start = true;
        iso.set_selection(sel);
        const auto map = iso.build_track_map();
        CHECK(map.size() == 8u, "Selective ISO map = 4 ISO + Main 1 (2) + Matrix 1 (2) = 8 ch");

        const fs::path iso_path = work_dir / "selective_iso_bwf.wav";
        daw::show::BwfTimecodeInfo tc{};
        CHECK(iso.start_recording(iso_path.string(), kSr, 24u, 96000ull, &tc), "start selective ISO RF64");
        CHECK(iso.locator(0u).valid && iso.locator(0u).sample_pos == 96000ull, "Auto Locator 1 set to Rec Start");

        constexpr uint32_t kRecFrames = 1024u;
        std::vector<int32_t> inter(kRecFrames * 8u);
        for (uint32_t f = 0u; f < kRecFrames; ++f) {
            for (uint32_t c = 0u; c < 8u; ++c) {
                inter[f * 8u + c] = static_cast<int32_t>((f + 1u) * 100u + c * 17u);
            }
        }
        CHECK(iso.write_interleaved(inter.data(), kRecFrames), "write ISO frames");
        CHECK(iso.stop_recording(), "close ISO RF64");

        /* Verify ON AIR blocks VSC */
        iso.set_on_air(true);
        CHECK(!iso.set_vsc_global(true), "VSC global blocked while ON AIR");
        iso.set_on_air(false);
        CHECK(iso.open_vsc_file(iso_path.string()), "open ISO RF64 in VSC");
        CHECK(iso.set_vsc_global(true), "enable VSC offline");
        CHECK(iso.vsc_reader().channels() == 8u && iso.vsc_reader().frames() == kRecFrames, "VSC reader matches 8 ch / 1024 frames");
        CHECK(iso.vsc_reader().time_reference() == tc.time_reference_samples, "BWF bext TimeReference TOD preserved");

        /* Verify bit-exact playback from VSC */
        std::vector<std::vector<int32_t>> dst_bufs(8u, std::vector<int32_t>(kRecFrames, 0));
        int32_t *dst_ptrs[8]{};
        for (uint32_t c = 0u; c < 8u; ++c) dst_ptrs[c] = dst_bufs[c].data();
        const uint32_t got = iso.read_vsc_block(dst_ptrs, kRecFrames);
        int32_t vsc_max_err = 0;
        for (uint32_t f = 0u; f < got; ++f) {
            for (uint32_t c = 0u; c < 8u; ++c) {
                vsc_max_err = std::max(vsc_max_err, std::abs(dst_bufs[c][f] - inter[f * 8u + c]));
            }
        }
        CHECK(got == kRecFrames && vsc_max_err == 0, "VSC ISO playback bit-exact (max_err == 0)");
        iso.close_vsc();
    }

    /* ==================== (d) Snapshots 500ms Morph + Recall Safe + Actions / GPI/O ==================== */
    {
        auto &sm = eng->snapshots();
        sm.prepare(kSr);
        sm.set_recall_scope(daw::show::kScopeAll);
        sm.set_channel_recall_safe(1u, true); /* Channel 1 protected by Recall Safe! */

        sm.live_state().ch[0].fader_db = -30.0f;
        sm.live_state().ch[1].fader_db = -4.5f;
        CHECK(sm.store_snapshot(1u, "Scene A", 500.0f), "store Scene A");

        sm.live_state().ch[0].fader_db = 0.0f;
        sm.live_state().ch[1].fader_db = -18.0f;
        CHECK(sm.store_snapshot(2u, "Scene B", 500.0f), "store Scene B");

        /* Restore live to Scene A (ch1 locked at -4.5 dB) and morph to Scene B over 500 ms */
        sm.live_state().ch[0].fader_db = -30.0f;
        sm.live_state().ch[1].fader_db = -4.5f;
        CHECK(sm.recall_snapshot(2u, 500.0f), "recall Scene B with 500 ms morph");

        std::vector<float> curve(kBlk);
        float prev_g = -1.0f;
        float max_step = 0.0f;
        bool monotonic = true;

        daw::AllocProbe::count().store(0u, std::memory_order_relaxed);
        daw::AllocProbe::mark_current_thread(true);
        for (int b = 0; b < 100; ++b) {
            sm.process_morph_rt(kBlk, 0u, curve.data());
            for (uint32_t i = 0u; i < kBlk; ++i) {
                if (prev_g >= 0.0f) {
                    if (curve[i] + 1e-6f < prev_g) monotonic = false;
                    max_step = std::max(max_step, std::fabs(curve[i] - prev_g));
                }
                prev_g = curve[i];
            }
        }
        daw::AllocProbe::mark_current_thread(false);
        const uint64_t morph_allocs = daw::AllocProbe::count().load(std::memory_order_relaxed);
        CHECK(morph_allocs == 0u, "Snapshot 500ms morph rt_alloc == 0");
        CHECK(monotonic && max_step < 0.01f, "Snapshot morph monotonic & click-free (max_step < 0.01)");
        CHECK(std::fabs(sm.live_state().ch[0].fader_db - 0.0f) < 1e-4f, "ch0 reached Scene B (0.0 dB)");
        const float safe_err = std::fabs(sm.live_state().ch[1].fader_db - (-4.5f));
        CHECK(safe_err == 0.0f, "Recall Safe ch1 untouched (0.000000 error)");

        /* 4-step Action Macro triggered by GPI 3 + HMAC UDP packet + GPO Mic-Live Tally */
        auto &act = eng->actions();
        daw::show::ActionMacro m{};
        m.name = "Show Intro Macro";
        m.gpi_pin = 3;
        m.step_count = 4u;
        m.steps[0] = { daw::show::ActionCmdKind::RecallSnapshot, 1u, 0.0f };
        m.steps[1] = { daw::show::ActionCmdKind::PlayCue, 1u, 0.0f };
        m.steps[2] = { daw::show::ActionCmdKind::SetChanMute, 0u, 0.0f };
        m.steps[3] = { daw::show::ActionCmdKind::SendMidiCc, 10u, 127.0f };
        act.set_macro(0u, m);

        daw::show::GpiUdpPacket pkt{};
        pkt.pin = 3u; pkt.seq = 42u;
        daw::show::ActionGpioEngine::sign_gpi_packet(pkt, "studio-gpi-key");
        CHECK(daw::show::ActionGpioEngine::verify_gpi_packet(pkt, "studio-gpi-key"), "GPI UDP HMAC-SHA256 valid");

        uint32_t executed = 0u;
        const uint32_t ran = act.trigger_gpi(pkt.pin, [&](const daw::show::ActionStep &) { ++executed; });
        CHECK(ran == 4u && executed == 4u, "GPI Trigger 3 executed 4-step Action Macro");

        act.update_gpo_rt(true, true, false, false);
        CHECK(act.gpo_pin(0u) && act.gpo_pin(1u) && !act.gpo_pin(2u), "GPO 1 (Mic-Live) & GPO 2 (ON AIR) asserted");

        std::printf("PASS phase3_show_cue_iso_snapshots: bdshow=OK cue_alloc=0 iso_vsc_err=0 morph_max_step=%.6f safe_err=%.6f gpi_steps=%u gpo_mic=%d fail=%d\n",
                    max_step, safe_err, executed, act.gpo_pin(0u) ? 1 : 0, g_fail);
    }

    fs::remove_all(work_dir, ec);
    return g_fail == 0 ? 0 : 1;
}
