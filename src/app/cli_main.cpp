/*
 * broadcastdaw_cli — the BroadcastDAW engine without a window (tests, live runs, servers).
 *
 *   broadcastdaw_cli [--clock pure|device] [--rate 48000|96000] [--block N] [--device NAME] [--shm-name NAME | --no-crosslink]
 *                    [--play DIR_OR_POLY] [--record DIR] [--rec-format poly|mono] [--preroll-sec S] [--mirror-dir DIR]
 *                    [--rec-pgm 0|1] [--rec-clean 0|1] [--bits 24|32] [--io N] [--direction cl-out|cl-in|both]
 *                    [--dsp-live32] [--cl-passthru] [--seconds S] [--start-delay-ms N] [--log-ms N]
 *
 *   --play DIR          loads DIR/track_NNN.wav; tracks 1..N go to CrossLink Out 1..N (Unity Direct, fader 0 dB, DSP off)
 *   --record DIR        CrossLink In 1..N -> tracks 1..N, armed, recorded raw (24/32-bit BWF)
 *   --io N              channels patched 1:1 (default 256)
 *   --seconds S         transport time; the CLI then stops the transport, closes the files and exits
 *   --start-delay-ms N  waits before rolling (lets a CrossLink engine lock first)
 *
 * Prints DAW_STAT lines every --log-ms and one DAW_SUMMARY line at the end.
 */
#include "engine/daw_engine.hpp"
#include "project/fairlight_importer.hpp"

#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

using namespace daw;

namespace {
std::atomic<bool> g_stop{false};
void on_sig(int) { g_stop = true; }
bool eq(const char *a, const char *b) { return std::strcmp(a, b) == 0; }

void stat_line(const char *tag, const Engine &e, uint64_t alloc_rt) {
    const EngineStatus s = e.status();
    std::printf("%s t=%.3f state=%s pos=%llu blocks=%llu pill=\"%s\" wire=%.2f fill=%.3f pll=%+.3f healed=%u plc=%u eng_underruns=%u gaps=%u "
                "disk_underruns=%llu rec_overruns=%llu cl_rx_underruns=%llu cl_tx_overruns=%llu dev_xruns=%llu late=%llu rec_frames=%llu files=%u "
                "disk_max_ms=%.1f chunk_max_ms=%.2f preroll_w=%.2f mirror=%d/%llu disk_free_gib=%.2f disk_rem_s=%.0f "
                "pgm_rms=%.1f clean_rms=%.1f mm1_rms=%.1f amx_pwr=%.1f duck1_gr=%.1f "
                "lufs_s=%.2f lufs_i=%.2f dbtp=%.2f max_dbtp=%.2f lim_gr=%.2f av_dly_ms=%.2f av_delta_ms=%+.2f "
                "dsp=%.1f cpu=%.1f ram=%.1f rt_alloc=%llu safe_stop=%d/%u tandem=%d/%llu/%llu ch1_db=%.3f ch128_db=%.3f ch256_db=%.3f ch1_nm=\"%s\" rec_path=\"%s\"\n",
                tag, static_cast<double>(s.position) / (s.sample_rate ? s.sample_rate : 1u),
                s.transport == TransportState::Recording ? "REC" : (s.transport == TransportState::Playing ? "PLAY" : "STOP"),
                static_cast<unsigned long long>(s.position), static_cast<unsigned long long>(s.blocks), link_state_label(s.link.engine_state), s.link.wire_mbps,
                s.link.fill_ms, s.link.pll_ppm, s.link.fec_healed, s.link.plc_frames, s.link.underruns, s.link.link_gaps,
                static_cast<unsigned long long>(s.disk_underruns), static_cast<unsigned long long>(s.rec_overruns), static_cast<unsigned long long>(s.cl_rx_underruns),
                static_cast<unsigned long long>(s.cl_tx_overruns), static_cast<unsigned long long>(s.device_xruns), static_cast<unsigned long long>(s.late_blocks),
                static_cast<unsigned long long>(s.recorded_frames), s.recording_files, s.disk_max_ms, s.rec.max_chunk_ms, s.rec.preroll_written_sec,
                s.rec.mirror_on ? (s.rec.mirror_ok ? 1 : -1) : 0, static_cast<unsigned long long>(s.rec.mirror_dropped),
                static_cast<double>(s.rec.disk_free_bytes) / (1024.0 * 1024.0 * 1024.0), s.rec.disk_rem_sec,
                gain_to_db(e.master_l.rms.load()), gain_to_db(e.bus(kBusClean).ml.rms.load()), gain_to_db(e.bus(kBusMm0).ml.rms.load()),
                e.automixer().group_power_db(0), e.ducker().bus_gr_db(0),
                s.pgm_loudness.short_term_lufs, s.pgm_loudness.integrated_lufs, s.pgm_loudness.true_peak_dbtp, s.pgm_loudness.max_true_peak_dbtp,
                s.pgm_limiter_gr_db, s.av_delay_ms, s.av_offset_ms,
                s.dsp_load_pct, s.cpu_pct, s.ram_mb, static_cast<unsigned long long>(alloc_rt),
                s.rec.disk_low_safe_stop ? 1 : 0, s.rec.safe_stop_count,
                s.tandem.online ? 1 : 0, static_cast<unsigned long long>(s.tandem.rx_manifests), static_cast<unsigned long long>(s.tandem.auth_rejected),
                gain_to_db(e.track(0).meter.rms.load()), gain_to_db(e.track(127).meter.rms.load()), gain_to_db(e.track(255).meter.rms.load()),
                s.tandem.ch_names[0], e.last_recording().c_str());
    std::fflush(stdout);
}
} /* namespace */

int main(int argc, char **argv) {
    SessionConfig c;
    std::string play_dir, rec_dir, direction;
    uint32_t io = 256u;
    double seconds = 10.0;
    int start_delay = 0, log_ms = 1000;
    bool dsp_live32 = false, cl_passthru = false, master_stream = false, fx_live = false, av_auto = false;
    bool patch_in_only = false, stage_tb = false, tandem_on = false;
    int tandem_lock_ms = -1, tandem_tap_clean_ch = -1;
    uint64_t low_disk_bytes = 0ull, raise_low_disk_ms = 0ull, raise_low_disk_bytes = 0ull;
    std::string tandem_ip, tandem_key_hex;
    std::string fl_import_path, fl_out_dir, fl_cfx_dir, fl_report_path;
    bool fl_verify_cfx = false;
    double av_dly_ms = -1.0;
    for (int i = 1; i < argc; ++i) {
        const char *a = argv[i];
        auto next = [&]() -> const char * { return i + 1 < argc ? argv[++i] : ""; };
        if (eq(a, "--clock")) c.clock = eq(next(), "device") ? ClockMode::Hybrid : ClockMode::PureEngine;
        else if (eq(a, "--rate")) c.sample_rate = static_cast<uint32_t>(std::atoi(next()));
        else if (eq(a, "--block")) c.block = static_cast<uint32_t>(std::atoi(next()));
        else if (eq(a, "--device")) c.device = next();
        else if (eq(a, "--shm-name")) c.cl_slot = next();
        else if (eq(a, "--no-crosslink")) c.crosslink = false;
        else if (eq(a, "--av-shm-name")) c.av_shm_slot = next();
        else if (eq(a, "--no-av-shm")) c.av_shm = false;
        else if (eq(a, "--play")) play_dir = next();
        else if (eq(a, "--record")) rec_dir = next();
        else if (eq(a, "--rec-format")) { const char *v = next(); c.rec_format = eq(v, "mono") ? RecFormat::MonoPerTrack : RecFormat::PolyWav; }
        else if (eq(a, "--preroll-sec")) c.preroll_sec = std::atof(next());
        else if (eq(a, "--mirror-dir")) c.mirror_dir = next();
        else if (eq(a, "--rec-pgm")) c.rec_pgm = std::atoi(next()) != 0;
        else if (eq(a, "--rec-clean")) c.rec_clean = std::atoi(next()) != 0;
        else if (eq(a, "--bits")) c.rec_bits = static_cast<uint16_t>(std::atoi(next()));
        else if (eq(a, "--io")) io = static_cast<uint32_t>(std::atoi(next()));
        else if (eq(a, "--seconds")) seconds = std::atof(next());
        else if (eq(a, "--start-delay-ms")) start_delay = std::atoi(next());
        else if (eq(a, "--log-ms")) log_ms = std::max(50, std::atoi(next()));
        else if (eq(a, "--direction")) direction = next();
        else if (eq(a, "--dsp-live32")) dsp_live32 = true;
        else if (eq(a, "--cl-passthru")) cl_passthru = true;
        else if (eq(a, "--master-stream")) master_stream = true;
        else if (eq(a, "--fx-live")) fx_live = true;
        else if (eq(a, "--av-auto-sync")) av_auto = std::atoi(next()) != 0;
        else if (eq(a, "--av-delay-ms")) av_dly_ms = std::atof(next());
        else if (eq(a, "--patch-in")) patch_in_only = true;
        else if (eq(a, "--tandem")) tandem_on = true;
        else if (eq(a, "--tandem-ip")) { tandem_ip = next(); tandem_on = true; }
        else if (eq(a, "--tandem-key-hex")) tandem_key_hex = next();
        else if (eq(a, "--tandem-lock-ref-ms")) tandem_lock_ms = std::atoi(next());
        else if (eq(a, "--tandem-tap-clean-ch")) tandem_tap_clean_ch = std::atoi(next());
        else if (eq(a, "--stage-tb")) stage_tb = std::atoi(next()) != 0;
        else if (eq(a, "--low-disk-bytes")) low_disk_bytes = std::strtoull(next(), nullptr, 10);
        else if (eq(a, "--raise-low-disk-ms")) raise_low_disk_ms = std::strtoull(next(), nullptr, 10);
        else if (eq(a, "--raise-low-disk-bytes")) raise_low_disk_bytes = std::strtoull(next(), nullptr, 10);
        else if (eq(a, "--import-fairlight")) fl_import_path = next();
        else if (eq(a, "--out")) fl_out_dir = next();
        else if (eq(a, "--cfx-dir")) fl_cfx_dir = next();
        else if (eq(a, "--report")) fl_report_path = next();
        else if (eq(a, "--verify-cfx")) fl_verify_cfx = true;
        else { std::fprintf(stderr, "unknown option %s\n", a); return 2; }
    }
    if (!fl_import_path.empty()) {
        if (fl_out_dir.empty()) { std::fprintf(stderr, "DAW_ERROR --import-fairlight requires --out <dir.bdshow>\n"); return 2; }
        auto parsed = daw::project::FairlightLiveImporter::parse_flm_readonly(fl_import_path);
        if (!parsed.ok) {
            std::fprintf(stderr, "FL_IMPORT_ERROR: %s\n", parsed.error.c_str());
            return 1;
        }
        Engine fl_eng;
        daw::project::FairlightImportResult res{};
        if (!daw::project::FairlightLiveImporter::apply_and_save_bdshow(parsed, fl_eng, fl_out_dir, fl_cfx_dir, fl_verify_cfx, res)) {
            std::fprintf(stderr, "FL_SAVE_ERROR: %s\n", res.error.c_str());
            return 1;
        }
        if (!fl_report_path.empty()) {
            (void)daw::project::FairlightLiveImporter::write_markdown_report(res, fl_report_path);
        }
        std::printf("FL_IMPORT_OK show=\"%s\" channels=%u buses=%u vcas=%u sends=%u plugins=%u cfx_verified=%u nan_inf=%u sha256=%s\n",
                    res.show_name.c_str(), res.tracks_imported, res.buses_imported, res.vcas_imported,
                    res.sends_imported, res.plugins_imported, res.cfx_verified_ok, res.cfx_nan_inf_count,
                    res.manifest_sha256.c_str());
        return (res.cfx_nan_inf_count == 0u) ? 0 : 1;
    }
    (void)direction;
    std::signal(SIGINT, on_sig);
    std::signal(SIGTERM, on_sig);
    c.rec_dir = rec_dir;
    Engine e;
    if (low_disk_bytes > 0ull) e.set_low_disk_limit_bytes(low_disk_bytes);
    if (!tandem_key_hex.empty()) (void)e.tandem_client().set_tandem_key_hex(tandem_key_hex);
    std::string err;
    if (!e.start(c, err)) { std::fprintf(stderr, "DAW_ERROR %s\n", err.c_str()); return 1; }
    if (patch_in_only) e.patch_cl_inputs(io);
    if (tandem_on) (void)e.start_tandem(tandem_ip);
    if (stage_tb) e.set_stage_talkback(true);
    if (!play_dir.empty()) {
        const int n = e.load_clips(play_dir, err);
        if (n <= 0) { std::fprintf(stderr, "DAW_ERROR clips: %s\n", err.c_str()); return 1; }
        std::printf("DAW_INFO clips=%d %s\n", n, err.c_str());
        e.patch_cl_outputs(io);
    }
    if (!rec_dir.empty()) e.patch_cl_inputs(io);
    if (cl_passthru) {
        /* Route CrossLink In 1..io through tracks 1..io out to CrossLink Out 1..io (channels 33..256 stay Unity Direct!) */
        e.edit([io](RoutingPlan &p) {
            for (uint32_t i = 0; i < io && i < kMaxTracks; ++i) {
                p.ch[i].direct = Dest{ static_cast<uint8_t>(DestKind::CrossLink), static_cast<uint16_t>(i) };
                if (i >= 32u) p.ch[i].pgm = false;
            }
        });
    }
    if (dsp_live32) {
        /* Channels 1..32 run the full v4.2 live broadcast DSP chain (-> PGM, Clean Feed & Mix-Minus 1..8),
           while Channels 33..256 remain 100% 24-bit Int32LSB Unity Direct (max_err == 0). */
        for (uint32_t i = 0; i < 32u && i < io; ++i) {
            if (i < 8u) e.track(i).p.apply_preset(dsp::ChannelPreset::HostMic);
            else if (i < 24u) e.track(i).p.apply_preset(dsp::ChannelPreset::GuestHeadset);
            else if (i < 28u) e.track(i).p.apply_preset(dsp::ChannelPreset::CrowdAmbience);
            else e.track(i).p.apply_preset(dsp::ChannelPreset::PlaybackMusic);
        }
        e.edit([io](RoutingPlan &p) {
            for (uint32_t i = 0; i < 32u && i < io; ++i) {
                p.ch[i].pgm = true;
                if (i < 24u) {
                    p.ch[i].clean = false; /* dialogue excluded from M&E Clean Feed */
                    p.ch[i].nm1 = static_cast<uint8_t>((i % kMixMinus) + 1u);
                } else {
                    p.ch[i].clean = true;  /* Crowd Ambience & Playback Music feed M&E Clean Feed */
                    p.ch[i].stem = (i < 28u) ? 5u : 7u; /* Ambience (5) / Playback (7) */
                }
            }
            for (uint32_t i = 32u; i < io && i < kMaxTracks; ++i) {
                p.ch[i].pgm = false;
                p.ch[i].clean = false;
            }
        });
        e.bus(kBusPgm).comp.on = true;
        e.bus(kBusPgm).comp.mode = static_cast<uint8_t>(dsp::CompMode::SmoothOpto);
        e.bus(kBusPgm).comp.ratio = 2.0f;
        e.bus(kBusPgm).comp.thresh_db = -14.0f;
        e.bus(kBusClean).comp.on = true;
        e.bus(kBusClean).comp.mode = static_cast<uint8_t>(dsp::CompMode::FastVca);
        e.bus(kBusClean).comp.ratio = 2.5f;
        e.bus(kBusClean).comp.thresh_db = -14.0f;
        e.update_routing();
    }
    if (fx_live) {
        /* Enable FX 1 (Vocal Lush Plate on Aux 13) + FX 3 (Ambience Room on Aux 15) with Tail Auto-Ducking */
        e.fx_params(0).on = true;
        e.fx_params(0).type = static_cast<uint8_t>(dsp::FxType::VocalPlate);
        e.fx_params(0).duck_on = true;
        e.bus(kBusFx0 + 0u).level_db = -8.0f;
        e.fx_params(2).on = true;
        e.fx_params(2).type = static_cast<uint8_t>(dsp::FxType::AmbienceRoom);
        e.fx_params(2).duck_on = true;
        e.bus(kBusFx0 + 2u).level_db = -10.0f;
        e.set_fx_assign(2u, true, true); /* Room ambience into both PGM and Clean M&E */
        for (uint32_t i = 0; i < 16u && i < io; ++i) e.track(i).aux_db[12] = -9.0f;
        for (uint32_t i = 16u; i < 28u && i < io; ++i) e.track(i).aux_db[14] = -10.0f;
        e.edit([io](RoutingPlan &p) {
            for (uint32_t i = 0; i < 16u && i < io; ++i) p.ch[i].aux_on |= static_cast<uint16_t>(1u << 12u);
            for (uint32_t i = 16u; i < 28u && i < io; ++i) p.ch[i].aux_on |= static_cast<uint16_t>(1u << 14u);
        });
    }
    if (master_stream) {
        /* Engage Stream (-14.0 LUFS / -1.0 dBTP) Mastering: 4-Band LR4 Finalizer + LUFS Target Assist + 4x True-Peak Limiter */
        for (bool cf : { false, true }) {
            auto &fp = e.finalizer_params(cf);
            fp.apply_preset(dsp::LoudnessPreset::Stream);
            fp.multiband_on = true;
            fp.lufs_assist_on = true;
            fp.limiter_on = true;
        }
    }
    if (av_dly_ms >= 0.0) e.av_delay_ms = static_cast<float>(av_dly_ms);
    if (av_auto) e.av_auto_sync = true;
    const auto m = e.active_cl_mask();
    std::printf("DAW_INFO slot=%s rate=%u block=%u clock=%s mask=%016llx%016llx%016llx%016llx\n", c.cl_slot.c_str(), c.sample_rate, c.block,
                c.clock == ClockMode::Hybrid ? "hybrid" : "pure", static_cast<unsigned long long>(m[3]), static_cast<unsigned long long>(m[2]),
                static_cast<unsigned long long>(m[1]), static_cast<unsigned long long>(m[0]));
    std::fflush(stdout);
    const auto t_delay = std::chrono::steady_clock::now() + std::chrono::milliseconds(start_delay);
    while (std::chrono::steady_clock::now() < t_delay && !g_stop.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    const uint64_t a0 = AllocProbe::count().load();
    if (!rec_dir.empty()) (void)e.record();
    else if (!play_dir.empty()) (void)e.play();
    const auto t0 = std::chrono::steady_clock::now();
    auto t_log = t0;
    bool locked_done = false, tap_done = false, raised_done = false;
    while (!g_stop.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        const auto now = std::chrono::steady_clock::now();
        const double el_ms = std::chrono::duration<double, std::milli>(now - t0).count();
        if (!locked_done && tandem_lock_ms >= 0 && el_ms >= static_cast<double>(tandem_lock_ms)) {
            e.lock_tandem_reference_gains();
            locked_done = true;
        }
        if (!tap_done && tandem_tap_clean_ch >= 0 && el_ms >= 400.0) {
            (void)e.set_stage_tap_post_clean(static_cast<uint32_t>(tandem_tap_clean_ch), true);
            tap_done = true;
        }
        if (!raised_done && raise_low_disk_ms > 0ull && el_ms >= static_cast<double>(raise_low_disk_ms)) {
            e.set_low_disk_limit_bytes(raise_low_disk_bytes);
            raised_done = true;
        }
        if (now - t_log >= std::chrono::milliseconds(log_ms)) {
            t_log = now;
            stat_line("DAW_STAT", e, AllocProbe::count().load() - a0);
        }
        if (std::chrono::duration<double>(now - t0).count() >= seconds) break;
    }
    e.stop_transport();
    for (int i = 0; i < 400 && e.transport() != TransportState::Stopped; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    stat_line("DAW_SUMMARY", e, AllocProbe::count().load() - a0);
    e.stop();
    return 0;
}
