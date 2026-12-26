/*
 * Phase C Certification Test: NLE Clip Timeline, Automation Lanes (inc. BroadcastRider Print)
 * & Fast Offline Multi-Stem Bounce with ITU-R BS.1770-4 LUFS Normalization + Full Offline PDC
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "disk/wav.hpp"
#include "dsp/loudness_r128.hpp"
#include "engine/automation_lanes.hpp"
#include "engine/daw_engine.hpp"
#include "engine/nle_timeline.hpp"
#include "engine/offline_bounce.hpp"
#include "ui/daw_ui.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <new>
#include <vector>

namespace {

std::atomic<bool>     g_track_alloc{false};
std::atomic<uint64_t> g_rt_allocs{0u};

constexpr float kTwoPi = 6.28318530717958647692f;

bool rects_overlap(const daw::ui::Rect &a, const daw::ui::Rect &b) noexcept {
    constexpr float kEps = 0.5f;
    return (a.x + kEps < b.x + b.w) && (b.x + kEps < a.x + a.w) &&
           (a.y + kEps < b.y + b.h) && (b.y + kEps < a.y + a.h);
}

} /* namespace */

void *operator new(std::size_t sz) {
    if (g_track_alloc.load(std::memory_order_relaxed)) {
        g_rt_allocs.fetch_add(1u, std::memory_order_relaxed);
    }
    void *p = std::malloc(sz ? sz : 1u);
    if (!p) throw std::bad_alloc();
    return p;
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }

int main() {
    int failures = 0;
    constexpr uint32_t kSr = 48000u;
    const auto tmp_dir = std::filesystem::temp_directory_path() / "broadcastdaw_phase_c_test";
    std::error_code ec;
    std::filesystem::create_directories(tmp_dir, ec);

    /* ========================================================================
     * 1. NLE Clips, Equal-Power Crossfade (50 ms), Split/Trim/Ripple, Undo/Redo,
     *    Spot-to-BWF Timecode, Mipmap Peak Cache (.bdpeaks) & rt_alloc == 0
     * ====================================================================== */
    daw::nle::NleTimelineEngine tl(kSr);

    constexpr size_t kClipFrames = kSr * 2u; /* 2.0 s @ 48 kHz */
    auto pcm1_l = std::make_shared<std::vector<float>>(kClipFrames, 0.0f);
    auto pcm1_r = std::make_shared<std::vector<float>>(kClipFrames, 0.0f);
    auto pcm2_l = std::make_shared<std::vector<float>>(kClipFrames, 0.0f);
    auto pcm2_r = std::make_shared<std::vector<float>>(kClipFrames, 0.0f);
    for (size_t i = 0; i < kClipFrames; ++i) {
        const float s1 = 0.12f * std::sin(kTwoPi * 220.0f * static_cast<float>(i) / static_cast<float>(kSr));
        const float s2 = 0.12f * std::sin(kTwoPi * 330.0f * static_cast<float>(i) / static_cast<float>(kSr));
        (*pcm1_l)[i] = s1; (*pcm1_r)[i] = s1;
        (*pcm2_l)[i] = s2; (*pcm2_r)[i] = s2;
    }

    daw::nle::AudioClip c1{};
    c1.track_index = 0u; c1.name = "Vocals_A"; c1.timeline_start_smp = 0u; c1.length_smp = kClipFrames;
    c1.pcm_l = pcm1_l; c1.pcm_r = pcm1_r;
    const uint64_t id1 = tl.add_audio_clip(c1);

    /* Overlap clip 2 by 50 ms (2400 samples) for automatic Equal-Power Crossfade */
    constexpr uint64_t kXfadeSmp = 2400u; /* 50 ms @ 48 kHz */
    daw::nle::AudioClip c2{};
    c2.track_index = 0u; c2.name = "Vocals_B"; c2.timeline_start_smp = kClipFrames - kXfadeSmp; c2.length_smp = kClipFrames;
    c2.pcm_l = pcm2_l; c2.pcm_r = pcm2_r;
    const uint64_t id2 = tl.add_audio_clip(c2);

    daw::nle::MidiClip mc{};
    mc.track_index = 1u; mc.name = "Keys_MIDI"; mc.timeline_start_smp = 0u; mc.length_smp = kClipFrames;
    tl.add_midi_clip(mc);

    /* Mipmap Peak Cache (.bdpeaks) round-trip */
    daw::nle::MipmapPeakCache peaks, peaks_loaded;
    peaks.build_from_mono(pcm1_l->data(), pcm1_l->size(), kSr);
    const std::string peaks_path = (tmp_dir / "test.bdpeaks").string();
    if (!peaks.save_bdpeaks(peaks_path) || !peaks_loaded.load_bdpeaks(peaks_path) ||
        peaks_loaded.level_64.size() != peaks.level_64.size()) {
        std::fprintf(stderr, "FAIL: MipmapPeakCache .bdpeaks round-trip\n");
        ++failures;
    }

    /* Check smooth Equal-Power Crossfade boundary (max step < 0.02) & rt_alloc == 0 */
    std::vector<float> rt_l(256u), rt_r(256u);
    g_rt_allocs.store(0u, std::memory_order_relaxed);
    g_track_alloc.store(true, std::memory_order_release);

    float prev_s = 0.0f;
    float xfade_max_step = 0.0f;
    bool first_s = true;
    for (uint64_t pos = kClipFrames - kXfadeSmp - 256u; pos < kClipFrames + 256u; pos += 256u) {
        tl.render_track_rt(0u, pos, rt_l.data(), rt_r.data(), 256u);
        for (uint32_t i = 0u; i < 256u; ++i) {
            if (!first_s) {
                xfade_max_step = std::max(xfade_max_step, std::fabs(rt_l[i] - prev_s));
            }
            prev_s = rt_l[i];
            first_s = false;
        }
    }

    g_track_alloc.store(false, std::memory_order_release);
    const uint64_t rt_alloc_tl = g_rt_allocs.load(std::memory_order_acquire);
    if (xfade_max_step >= 0.02f || rt_alloc_tl != 0u) {
        std::fprintf(stderr, "FAIL: xfade_max_step=%.5f rt_alloc=%llu\n",
                     xfade_max_step, static_cast<unsigned long long>(rt_alloc_tl));
        ++failures;
    }

    /* Split, Trim, Ripple Delete & Undo -> Redo 100% restoration */
    const size_t before_cnt = tl.audio_clips().size();
    tl.split_at(0u, 24000u);
    tl.trim_end(id2, -4800);
    tl.delete_clip(id1, daw::nle::RippleMode::SingleTrack);
    while (tl.undo_depth() > 3u) tl.undo(); /* undo back to before split/trim/delete */
    if (tl.audio_clips().size() != before_cnt) {
        std::fprintf(stderr, "FAIL: Undo did not restore clip count (%zu vs %zu)\n",
                     tl.audio_clips().size(), before_cnt);
        ++failures;
    }
    tl.redo();
    if (tl.audio_clips().size() != before_cnt + 1u) {
        std::fprintf(stderr, "FAIL: Redo did not re-apply split\n");
        ++failures;
    }
    tl.undo();

    /* Spot-to-BWF Timecode */
    constexpr uint64_t kBwfRef = 96000u; /* 00:00:02:00 */
    const std::string bwf_path = (tmp_dir / "spot_test.wav").string();
    {
        daw::disk::WavWriter w;
        daw::disk::BextInfo bext{};
        bext.description = "ISO_BWF_TEST";
        bext.time_reference = kBwfRef;
        w.open(bwf_path, kSr, 24u, bext);
        std::vector<int32_t> s24(4800u, 100000);
        w.write(s24.data(), static_cast<uint32_t>(s24.size()));
        w.close();
    }
    const uint64_t spotted_id = tl.spot_to_bwf_timecode(2u, bwf_path);
    bool spotted_ok = false;
    for (const auto &c : tl.audio_clips()) {
        if (c.id == spotted_id && c.timeline_start_smp == kBwfRef) spotted_ok = true;
    }
    if (!spotted_ok) { std::fprintf(stderr, "FAIL: Spot-to-BWF TimeReference\n"); ++failures; }

    /* Serialize / deserialize clips JSON */
    const std::string clips_json = tl.serialize_clips_json();
    daw::nle::NleTimelineEngine tl_restored(kSr);
    if (!tl_restored.deserialize_clips_json(clips_json) || tl_restored.audio_clips().size() != tl.audio_clips().size()) {
        std::fprintf(stderr, "FAIL: NLE JSON serialization round-trip\n");
        ++failures;
    }

    /* ========================================================================
     * 2. Sample-Accurate Automation Lanes (Fader + ChronoQ-24) + Touch + BroadcastRider Print
     * ====================================================================== */
    daw::nle::AutomationEngine auto_eng(kSr);
    const uint32_t fader_lane = auto_eng.create_lane(0u, daw::nle::AutoTargetKind::TrackFaderDb, 0u, 0u, "Ch1 Fader");
    const uint32_t eq_lane    = auto_eng.create_lane(0u, daw::nle::AutoTargetKind::CfxPluginParam, 0u, 2u, "ChronoQ-24 B1 Freq");
    const uint32_t rider_lane = auto_eng.create_lane(1u, daw::nle::AutoTargetKind::TrackFaderDb, 0u, 0u, "Ch2 BroadcastRider");

    auto_eng.add_or_update_node(fader_lane, 0u, 0.0f);
    auto_eng.add_or_update_node(fader_lane, 48000u, -12.0f);
    auto_eng.add_or_update_node(eq_lane, 0u, 0.25f);
    auto_eng.add_or_update_node(eq_lane, 48000u, 0.75f);

    /* Touch mode test: write during hold, auto-glide back after release */
    auto_eng.set_track_mode(0u, daw::nle::AutoMode::Touch);
    auto_eng.begin_touch(fader_lane, 12000u, -6.0f);
    auto_eng.update_touch(fader_lane, 18000u, -8.0f);
    auto_eng.end_touch(fader_lane, 18000u);

    /* Print BroadcastRider-AGC curve with varying voice levels + Douglas-Peucker thinning */
    auto_eng.set_rider_record_armed(rider_lane, true);
    for (uint32_t k = 0u; k < 200u; ++k) {
        const float voice_lvl = (k < 70u) ? 0.05f : ((k < 140u) ? 0.35f : 0.12f);
        const float rider_db = std::clamp(20.0f * std::log10(0.15f / voice_lvl), -12.0f, 12.0f);
        auto_eng.record_rider_sample(rider_lane, static_cast<uint64_t>(k) * 480u, rider_db);
    }
    const size_t rider_pts = auto_eng.simplify_douglas_peucker(rider_lane, 0.25f);
    if (rider_pts < 3u || rider_pts >= 200u) {
        std::fprintf(stderr, "FAIL: BroadcastRider Douglas-Peucker points=%zu\n", rider_pts);
        ++failures;
    }

    /* Verify RT evaluation is zero-allocation */
    g_rt_allocs.store(0u, std::memory_order_relaxed);
    g_track_alloc.store(true, std::memory_order_release);
    const float eq_mid = auto_eng.evaluate_lane_rt(eq_lane, 24000u, 0.0f);
    g_track_alloc.store(false, std::memory_order_release);
    const uint64_t rt_alloc_auto = g_rt_allocs.load(std::memory_order_acquire);
    if (std::fabs(eq_mid - 0.50f) > 0.02f || rt_alloc_auto != 0u) {
        std::fprintf(stderr, "FAIL: automation eval=%.4f rt_alloc=%llu\n",
                     eq_mid, static_cast<unsigned long long>(rt_alloc_auto));
        ++failures;
    }

    /* ========================================================================
     * 3. Fast Offline Multi-Stem Bounce + -14.0 LUFS / -1.0 dBTP + Full PDC (64 smp) + ON AIR Block
     * ====================================================================== */
    daw::nle::NleTimelineEngine bounce_tl(kSr);
    constexpr size_t kBounceFrames = kSr * 4u; /* 4.0 s stereo signal for accurate R128 gating */
    auto b_l = std::make_shared<std::vector<float>>(kBounceFrames, 0.0f);
    auto b_r = std::make_shared<std::vector<float>>(kBounceFrames, 0.0f);
    for (size_t i = 0; i < kBounceFrames; ++i) {
        /* Distinct impulse burst at frame 10000 for exact PDC cross-correlation verification + 1 kHz tone */
        float v = 0.08f * std::sin(kTwoPi * 1000.0f * static_cast<float>(i) / static_cast<float>(kSr));
        if (i == 10000u) v += 0.35f;
        (*b_l)[i] = v;
        (*b_r)[i] = v;
    }
    daw::nle::AudioClip bc{};
    bc.track_index = 0u; bc.name = "Music_Stem"; bc.timeline_start_smp = 0u; bc.length_smp = kBounceFrames;
    bc.pcm_l = b_l; bc.pcm_r = b_r;
    bounce_tl.add_audio_clip(bc);

    /* Simulate #40 TruePeak-MaximizerIRC5 HQ 64-sample latency delay line on Master PGM */
    constexpr uint32_t kHqPdc = 64u;
    std::vector<float> delay_l(kHqPdc, 0.0f), delay_r(kHqPdc, 0.0f);
    uint32_t d_pos = 0u;
    auto hq_delay_dsp = [&](const float *il, const float *ir, float *ol, float *or_, uint32_t n) {
        for (uint32_t i = 0u; i < n; ++i) {
            ol[i]  = delay_l[d_pos];
            or_[i] = delay_r[d_pos];
            delay_l[d_pos] = il[i];
            delay_r[d_pos] = ir[i];
            d_pos = (d_pos + 1u) % kHqPdc;
        }
    };

    daw::nle::BounceConfig cfg{};
    cfg.output_dir         = tmp_dir.string();
    cfg.base_name          = "PhaseC_Show";
    cfg.out_sample_rate    = kSr;
    cfg.bit_depth          = daw::nle::BounceBitDepth::Pcm24;
    cfg.norm_preset        = daw::nle::BounceNormPreset::Stream; /* -14.0 LUFS / -1.0 dBTP */
    cfg.export_main_pgm    = true;
    cfg.export_clean_me    = true;
    cfg.master_pdc_samples = kHqPdc;
    cfg.master_dsp_cb      = hq_delay_dsp;
    cfg.stems.push_back(daw::nle::BounceStemSpec{ "MusicStem", { 0u }, 0u, nullptr });

    daw::nle::OfflineBounceEngine bouncer;
    /* First verify ON AIR blocks Offline Bounce */
    const auto blocked = bouncer.run_bounce(bounce_tl, nullptr, cfg, true);
    if (blocked.ok) { std::fprintf(stderr, "FAIL: Offline Bounce was not blocked during ON AIR\n"); ++failures; }

    /* Now run real offline bounce */
    const auto rep = bouncer.run_bounce(bounce_tl, nullptr, cfg, false);
    if (!rep.ok || rep.output_files.size() != 3u) {
        std::fprintf(stderr, "FAIL: Offline Bounce failed: %s\n", rep.error.c_str());
        ++failures;
    }

    /* Independently read back MainPGM & MusicStem WAVs, verify PDC offset == 0 and R128 LUFS/dBTP */
    std::vector<float> pgm_l, pgm_r, stem_l, stem_r;
    uint32_t read_sr = 0u;
    uint64_t read_tr = 0u;
    if (!daw::nle::OfflineBounceEngine::read_bwf_stereo(rep.output_files[0], pgm_l, pgm_r, read_sr, read_tr) ||
        !daw::nle::OfflineBounceEngine::read_bwf_stereo(rep.output_files[2], stem_l, stem_r, read_sr, read_tr)) {
        std::fprintf(stderr, "FAIL: read back bounced BWF files\n");
        ++failures;
    }

    /* Measure exact peak sample index around frame 10000 in both MainPGM and MusicStem -> PDC offset == 0 */
    size_t pgm_pk_idx = 9900u, stem_pk_idx = 9900u;
    float pgm_pk_v = 0.0f, stem_pk_v = 0.0f;
    for (size_t i = 9900u; i < std::min<size_t>(10200u, std::min(pgm_l.size(), stem_l.size())); ++i) {
        if (std::fabs(pgm_l[i]) > pgm_pk_v) { pgm_pk_v = std::fabs(pgm_l[i]); pgm_pk_idx = i; }
        if (std::fabs(stem_l[i]) > stem_pk_v) { stem_pk_v = std::fabs(stem_l[i]); stem_pk_idx = i; }
    }
    const int64_t pdc_offset = static_cast<int64_t>(pgm_pk_idx) - static_cast<int64_t>(stem_pk_idx);

    daw::dsp::LoudnessMeterR128 verify_meter;
    verify_meter.prepare(static_cast<double>(kSr));
    for (size_t off = 0; off < pgm_l.size(); off += 512u) {
        const uint32_t blk = static_cast<uint32_t>(std::min<size_t>(512u, pgm_l.size() - off));
        verify_meter.process_stereo(pgm_l.data() + off, pgm_r.data() + off, blk, 0u);
    }
    const auto vsnap = verify_meter.snapshot();

    if (pdc_offset != 0) {
        std::fprintf(stderr, "FAIL: PDC offset=%lld (expected 0)\n", static_cast<long long>(pdc_offset));
        ++failures;
    }
    if (std::fabs(vsnap.integrated_lufs - (-14.0f)) > 0.12f) {
        std::fprintf(stderr, "FAIL: Bounced Integrated LUFS=%.2f (expected -14.00 +/- 0.12)\n", vsnap.integrated_lufs);
        ++failures;
    }
    if (vsnap.max_true_peak_dbtp > -0.95f) {
        std::fprintf(stderr, "FAIL: Bounced True-Peak=%.2f dBTP (expected <= -0.95)\n", vsnap.max_true_peak_dbtp);
        ++failures;
    }

    /* ========================================================================
     * 4. UI Arrange / Automation / Bounce Tab Audit: overlaps == 0, dead == 0
     * ====================================================================== */
    daw::Engine daw_eng;
    daw::ui::DawUi ui(daw_eng);
    ui.layout(1600.0f, 940.0f);
    ui.press("nav.arrange");
    ui.layout(1600.0f, 940.0f);

    int overlaps = 0;
    const auto ctrls = ui.controls();
    for (size_t i = 0; i < ctrls.size(); ++i) {
        for (size_t j = i + 1; j < ctrls.size(); ++j) {
            if (ctrls[i].overlay != ctrls[j].overlay) continue;
            if (rects_overlap(ctrls[i].rect, ctrls[j].rect)) ++overlaps;
        }
    }
    int dead = 0;
    for (const auto &c : ctrls) {
        if (c.id.rfind("nle.", 0) != 0) continue;
        const std::string before = ui.fingerprint(false);
        ui.press(c.id);
        const std::string after = ui.fingerprint(false);
        if (before == after) {
            std::fprintf(stderr, "DEAD_NLE_CTRL: %s\n", c.id.c_str());
            ++dead;
        }
    }
    if (overlaps != 0 || dead != 0) ++failures;

    std::filesystem::remove_all(tmp_dir, ec);

    std::printf("PHASE_C_NLE_AUTO_BOUNCE speed=%.1fx lufs=%.2f dbtp=%.2f pdc_offset=%lld rider_pts=%zu xfade_step=%.5f rt_alloc=%llu overlaps=%d dead=%d failures=%d\n",
                rep.speed_x_realtime, vsnap.integrated_lufs, vsnap.max_true_peak_dbtp,
                static_cast<long long>(pdc_offset), rider_pts, xfade_max_step,
                static_cast<unsigned long long>(rt_alloc_tl + rt_alloc_auto),
                overlaps, dead, failures);
    return failures == 0 ? 0 : 1;
}
