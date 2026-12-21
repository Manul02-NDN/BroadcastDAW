/*
 * test_rf64_preroll_and_vsc — BroadcastDAW 4.1 RF64 Poly-WAV Black-Box, Pre-Roll, Dual-Drive Mirror & VSC test:
 *   1. RF64 / ds64 > 4 GiB sparse geometry, 4096-byte data alignment, BWF bext time_reference, and trkm channel map
 *      (tracks + PGM L/R + Clean L/R), verified bit-exact before and past the 4 GiB (2^32) boundary.
 *   2. Seamless RAM Pre-Roll + Live REC splice: 1.5 s pre-roll wrapped by 2.5 s of stopped monitoring followed by
 *      1.5 s of Live REC -> continuous phase ramp across all 16 armed tracks with max_err == 0 and 0-sample phase
 *      jump across the Pre-Roll -> Live REC splice boundary.
 *   3. Asynchronous Dual-Drive PolyMirror: non-blocking secondary writer produces a 100% bit-identical RF64 Poly-WAV
 *      replica (20 channels: 16 tracks + PGM L/R + Clean L/R) with 0 dropped blocks.
 *   4. LIVE <-> Virtual Soundcheck (VSC) 5 ms RCU crossfade + ON AIR safety lock: Poly-WAV trkm clip mapping back to
 *      tracks 1..16, smooth click-free transition LIVE -> VSC -> LIVE, bit-exact steady states, and rt_alloc == 0.
 */
#include "alloc_hook.hpp"
#include "disk/poly_wav.hpp"
#include "engine/daw_engine.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

using namespace daw;
namespace fs = std::filesystem;

namespace {
int g_fail = 0;
void check(bool ok, const std::string &what) {
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) ++g_fail;
}

fs::path test_root() {
    const char *d = std::getenv("DAW_TEST_DIR");
    return d != nullptr && *d != 0 ? fs::path(d) : fs::temp_directory_path();
}

constexpr uint32_t kRate = 48000u, kBlock = 256u, kTracks = 16u;

/* Continuous deterministic 24-bit ramp per channel: strict step of (103 + 7*ch) per sample wrapped in signed 24-bit,
   so any dropped, duplicated, or zeroed sample across the Pre-Roll -> Live REC splice causes an immediate mismatch. */
int32_t ramp24(uint32_t ch, uint64_t sample_idx) {
    const int64_t step = 103 + static_cast<int64_t>(ch) * 7;
    const int64_t span = 16000000LL; /* [-8,000,000 .. +7,999,999] inside 24-bit signed PCM */
    const int64_t v = static_cast<int64_t>((sample_idx * static_cast<uint64_t>(step) + ch * 100003ull) % static_cast<uint64_t>(span)) - (span / 2);
    return static_cast<int32_t>(v);
}

int32_t live_sig(uint32_t ch, uint64_t sample_idx) {
    uint32_t s = static_cast<uint32_t>(sample_idx * 2246822519u) ^ (ch * 0x85EBCA6Bu) ^ 0x5A5AA5A5u;
    s ^= s >> 13;
    s *= 0x5bd1e995u;
    s ^= s >> 15;
    return (static_cast<int32_t>(s << 8) >> 8) / 2;
}
} /* namespace */

int main() {
    const fs::path root = test_root() / ("daw_rf64_vsc_" + std::to_string(static_cast<long long>(mono_ns() % 1000000007LL)));
    const fs::path pri_dir = root / "primary";
    const fs::path mir_dir = root / "mirror";
    fs::create_directories(pri_dir);
    fs::create_directories(mir_dir);

    /* ================ 1. RF64 / ds64 (> 4 GiB Sparse Geometry + trkm + 4096 Alignment) ================ */
    {
        disk::PolyFormat fmt;
        fmt.sample_rate = kRate;
        fmt.bits = 24u;
        fmt.map = { 1u, 2u, 3u, 4u, disk::kMapPgmL, disk::kMapPgmR, disk::kMapCleanL, disk::kMapCleanR };
        fmt.bext.description = "RF64 >4GiB sparse validation";
        fmt.bext.time_reference = 144000ull;

        uint64_t data_off = 0u;
        const std::vector<uint8_t> hdr = disk::poly_header(fmt, data_off);
        check(hdr.size() == data_off && data_off >= 4096u && (data_off % 4096u) == 0u,
              "Poly-WAV RF64 header pads sample data start to 4096-byte page boundary (off=" + std::to_string(data_off) + ")");

        const std::string rf64_path = (root / "sparse_gt4g.wav").string();
        constexpr uint32_t kNch = 8u;
        constexpr uint32_t kBlkFrames = 4096u;
        constexpr size_t kBlkBytes = static_cast<size_t>(kBlkFrames) * kNch * 3u; /* 98,304 B: exact frame & 4K multiple */
        constexpr uint64_t kSkipBlocks = 46000ull; /* 46,000 * 98,304 = 4,521,984,000 B (> 4.21 GiB > 2^32) */
        constexpr uint64_t kSkipFrames = kSkipBlocks * kBlkFrames;

        std::vector<int32_t> head_inter(static_cast<size_t>(kBlkFrames) * kNch);
        std::vector<int32_t> tail_inter(static_cast<size_t>(kBlkFrames) * kNch);
        for (uint32_t f = 0; f < kBlkFrames; ++f) {
            for (uint32_t c = 0; c < kNch; ++c) {
                head_inter[static_cast<size_t>(f) * kNch + c] = ramp24(c, f);
                tail_inter[static_cast<size_t>(f) * kNch + c] = ramp24(c, kBlkFrames + kSkipFrames + f);
            }
        }

        disk::PolyWavWriter w;
        bool wok = w.open(rf64_path, fmt, kBlkBytes, 0u);
        wok = wok && w.write_frames(head_inter.data(), kBlkFrames);
        wok = wok && w.test_skip_frames(kSkipFrames);
        wok = wok && w.write_frames(tail_inter.data(), kBlkFrames);
        wok = wok && w.close() && !w.failed();

        disk::PolyWavReader r;
        const uint64_t expected_total = static_cast<uint64_t>(kBlkFrames) * 2ull + kSkipFrames;
        bool rok = wok && r.open(rf64_path) && r.rf64() &&
                   r.channels() == kNch &&
                   r.frames() == expected_total &&
                   r.data_bytes() > 4294967296ull &&
                   r.time_reference() == 144000ull &&
                   r.map() == fmt.map;

        int32_t max_err = 0;
        if (rok) {
            std::vector<std::vector<int32_t>> pl(kNch, std::vector<int32_t>(kBlkFrames));
            std::vector<int32_t *> ptrs(kNch);
            for (uint32_t c = 0; c < kNch; ++c) ptrs[c] = pl[c].data();

            rok = rok && r.seek(0u) && r.read(ptrs.data(), kBlkFrames) == kBlkFrames;
            for (uint32_t f = 0; f < kBlkFrames && rok; ++f)
                for (uint32_t c = 0; c < kNch; ++c)
                    max_err = std::max(max_err, std::abs(pl[c][f] - ramp24(c, f)));

            const uint64_t tail_off = kBlkFrames + kSkipFrames;
            rok = rok && r.seek(tail_off) && r.read(ptrs.data(), kBlkFrames) == kBlkFrames;
            for (uint32_t f = 0; f < kBlkFrames && rok; ++f)
                for (uint32_t c = 0; c < kNch; ++c)
                    max_err = std::max(max_err, std::abs(pl[c][f] - ramp24(c, tail_off + f)));
            r.close();
        }
        check(rok && max_err == 0,
              "RF64/ds64 > 4 GiB (" + std::to_string(r.data_bytes()) + " B) + trkm + seek/read past 2^32 bit-exact (max_err=" +
              std::to_string(max_err) + ")");
        std::error_code ec_rm;
        fs::remove(rf64_path, ec_rm);
    }

    /* ================ 2 & 3. Seamless Pre-Roll + Live REC Splice & Async PolyMirror ================ */
    std::string recorded_poly;
    uint64_t rec_g0 = 0u;
    uint64_t rec_total_frames = 0u;
    {
        Engine e;
        SessionConfig c;
        c.clock = ClockMode::Manual;
        c.crosslink = false;
        c.sample_rate = kRate;
        c.block = kBlock;
        c.rec_format = RecFormat::PolyWav;
        c.rec_bits = 24u;
        c.rec_dir = pri_dir.string();
        c.mirror_dir = mir_dir.string();
        c.preroll_sec = 1.5; /* 72,000 frames circular RAM pre-roll */
        c.rec_pgm = true;
        c.rec_clean = true;

        /* Arm tracks 0..15 and configure clean routing before start() so disk_main arms pre-roll immediately */
        e.edit([](RoutingPlan &p) {
            p.bus[kBusPgm].dest = Dest{ static_cast<uint8_t>(DestKind::Hw), 0u };
            for (uint32_t t = 0; t < kTracks; ++t) {
                p.ch[t].in_kind = static_cast<uint8_t>(InKind::Hw);
                p.ch[t].in_ch = static_cast<uint16_t>(t);
                p.ch[t].pgm = true;
                p.ch[t].clean = (t >= 8u);
                p.ch[t].direct = Dest{};
            }
        });
        for (uint32_t t = 0; t < kTracks; ++t) e.track(t).arm = true;

        std::string err;
        check(e.start(c, err), "engine start with 1.5 s RAM Pre-Roll + PolyMirror");

        std::vector<std::vector<int32_t>> in(kTracks, std::vector<int32_t>(kBlock)), out(kTracks, std::vector<int32_t>(kBlock));
        std::vector<const int32_t *> ip(kTracks);
        std::vector<int32_t *> op(kTracks);
        for (uint32_t ch = 0; ch < kTracks; ++ch) { ip[ch] = in[ch].data(); op[ch] = out[ch].data(); }

        uint64_t g_pos = 0u;
        auto pump_one_block = [&]() {
            for (uint32_t ch = 0; ch < kTracks; ++ch)
                for (uint32_t i = 0; i < kBlock; ++i)
                    in[ch][i] = ramp24(ch, g_pos + i);
            e.process(ip.data(), kTracks, op.data(), kTracks, kBlock, 0);
            g_pos += kBlock;
        };

        /* Wait briefly for disk_main() initial set_capture() to activate cap_on_ */
        std::this_thread::sleep_for(std::chrono::milliseconds(20));

        /* Phase A: Feed 2.5 s (120,000 samples) while Stopped -> wraps 1.5 s (72,000 samples) pre-roll buffer */
        const uint64_t stop_feed_frames = (kRate * 5u) / 2u;
        const auto t_feed0 = std::chrono::steady_clock::now();
        while (g_pos < stop_feed_frames) {
            pump_one_block();
            std::this_thread::sleep_until(t_feed0 + std::chrono::microseconds(static_cast<int64_t>(g_pos * 1e6 / kRate / 4.0)));
        }
        /* Let disk_main drain the ring into RAM pre-roll so pre-roll reaches full 1.5 s capacity */
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        const EngineStatus st_pre = e.status();
        check(st_pre.rec.preroll_fill_sec >= 1.45,
              "RAM Pre-Roll filled while Stopped (fill=" + std::to_string(st_pre.rec.preroll_fill_sec) + " s)");

        /* Phase B: Punch Record while continuing continuous sample stream -> zero-gap splice! */
        check(e.record(), "punch e.record() from Stopped with full pre-roll");
        for (int i = 0; i < 500 && e.transport() != TransportState::Recording; ++i) {
            pump_one_block();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(e.transport() == TransportState::Recording, "transport entered Recording");

        const uint64_t live_target = g_pos + (kRate * 3u) / 2u; /* +1.5 s of Live REC */
        const auto t_rec0 = std::chrono::steady_clock::now();
        const uint64_t g_rec0 = g_pos;
        while (g_pos < live_target) {
            pump_one_block();
            std::this_thread::sleep_until(t_rec0 + std::chrono::microseconds(static_cast<int64_t>((g_pos - g_rec0) * 1e6 / kRate / 4.0)));
        }

        e.stop_transport();
        for (int i = 0; i < 2000 && e.transport() != TransportState::Stopped; ++i) {
            pump_one_block();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(30));

        const EngineStatus st_post = e.status();
        recorded_poly = e.last_recording();
        check(!recorded_poly.empty() && st_post.rec_overruns == 0u && !st_post.rec.failed && st_post.rec.preroll_written_sec >= 1.45,
              "recording closed cleanly (overruns=" + std::to_string(st_post.rec_overruns) +
              ", preroll_written=" + std::to_string(st_post.rec.preroll_written_sec) + " s)");

        /* Verify Primary Poly-WAV: 20 channels (16 tracks + PGM L/R + Clean L/R) & seamless splice */
        disk::PolyWavReader rp;
        bool pok = rp.open(recorded_poly) && rp.channels() == kTracks + 4u && rp.frames() >= kRate * 3u;
        int32_t splice_max_err = 0;
        uint64_t mismatch_frame = UINT64_MAX;
        std::vector<std::vector<int32_t>> pri_data;
        if (pok) {
            const std::vector<uint16_t> &mp = rp.map();
            for (uint32_t t = 0; t < kTracks; ++t) pok = pok && (mp[t] == t + 1u);
            pok = pok && mp[kTracks + 0u] == disk::kMapPgmL && mp[kTracks + 1u] == disk::kMapPgmR &&
                         mp[kTracks + 2u] == disk::kMapCleanL && mp[kTracks + 3u] == disk::kMapCleanR;

            rec_total_frames = rp.frames();
            pri_data.assign(rp.channels(), std::vector<int32_t>(static_cast<size_t>(rec_total_frames)));
            std::vector<int32_t *> ptrs(rp.channels());
            for (uint16_t ch = 0; ch < rp.channels(); ++ch) ptrs[ch] = pri_data[ch].data();
            pok = pok && rp.read(ptrs.data(), static_cast<uint32_t>(rec_total_frames)) == rec_total_frames;

            /* Locate exact starting global sample index g0 from Track 0 sample 0 across [0 .. stop_feed_frames] */
            bool found_g0 = false;
            for (uint64_t cand = 0; cand <= stop_feed_frames; ++cand) {
                if (pri_data[0][0] == ramp24(0u, cand) && pri_data[1][0] == ramp24(1u, cand)) {
                    rec_g0 = cand;
                    found_g0 = true;
                    break;
                }
            }
            pok = pok && found_g0;
            for (uint64_t f = 0; f < rec_total_frames && found_g0; ++f) {
                for (uint32_t ch = 0; ch < kTracks; ++ch) {
                    const int32_t e_abs = std::abs(pri_data[ch][static_cast<size_t>(f)] - ramp24(ch, rec_g0 + f));
                    if (e_abs > splice_max_err) {
                        splice_max_err = e_abs;
                        if (mismatch_frame == UINT64_MAX) mismatch_frame = f;
                    }
                }
            }
            rp.close();
        }
        check(pok && splice_max_err == 0,
              "Pre-Roll + Live REC seamless splice across " + std::to_string(rec_total_frames) +
              " frames x 16 tracks: max_err=" + std::to_string(splice_max_err) +
              (mismatch_frame == UINT64_MAX ? " (0 phase jump)" : (" (mismatch@" + std::to_string(mismatch_frame) + ")")));

        /* Verify Dual-Drive PolyMirror replica is 100% bit-identical across all 20 channels */
        const fs::path mir_file = mir_dir / fs::path(recorded_poly).filename();
        disk::PolyWavReader rm;
        bool mok = st_post.rec.mirror_on && st_post.rec.mirror_ok && st_post.rec.mirror_dropped == 0u &&
                   fs::exists(mir_file) && rm.open(mir_file.string()) &&
                   rm.channels() == kTracks + 4u && rm.frames() == rec_total_frames;
        int32_t mirror_max_err = 0;
        if (mok && !pri_data.empty()) {
            std::vector<std::vector<int32_t>> mir_data(rm.channels(), std::vector<int32_t>(static_cast<size_t>(rec_total_frames)));
            std::vector<int32_t *> ptrs(rm.channels());
            for (uint16_t ch = 0; ch < rm.channels(); ++ch) ptrs[ch] = mir_data[ch].data();
            mok = mok && rm.read(ptrs.data(), static_cast<uint32_t>(rec_total_frames)) == rec_total_frames;
            for (uint16_t ch = 0; ch < rm.channels() && mok; ++ch)
                for (uint64_t f = 0; f < rec_total_frames; ++f)
                    mirror_max_err = std::max(mirror_max_err, std::abs(mir_data[ch][static_cast<size_t>(f)] - pri_data[ch][static_cast<size_t>(f)]));
            rm.close();
        }
        check(mok && mirror_max_err == 0,
              "PolyMirror Dual-Drive replica 100% bit-identical across all 20 channels (dropped=" +
              std::to_string(st_post.rec.mirror_dropped) + ", max_err=" + std::to_string(mirror_max_err) + ")");

        e.stop();
    }

    /* ================ 4. LIVE <-> Virtual Soundcheck (VSC) Switching & ON AIR Guard ================ */
    {
        Engine e;
        SessionConfig c;
        c.clock = ClockMode::Manual;
        c.crosslink = false;
        c.sample_rate = kRate;
        c.block = kBlock;
        c.preroll_sec = 0.0;
        std::string err;
        check(e.start(c, err), "engine start for LIVE <-> Virtual Soundcheck test");

        e.edit([](RoutingPlan &p) {
            p.bus[kBusPgm].dest = Dest{}; /* dedicate HW Out 0..15 to direct track outputs */
            for (uint32_t t = 0; t < kTracks; ++t) {
                p.ch[t].in_kind = static_cast<uint8_t>(InKind::Hw);
                p.ch[t].in_ch = static_cast<uint16_t>(t);
                p.ch[t].pgm = false;
                p.ch[t].direct = Dest{ static_cast<uint8_t>(DestKind::Hw), static_cast<uint16_t>(t) };
            }
        });

        std::string load_err;
        const int loaded = e.load_clips(recorded_poly, load_err);
        check(loaded == static_cast<int>(kTracks),
              "Poly-WAV trkm auto-mapped " + std::to_string(loaded) + "/16 tracks for Virtual Soundcheck (ignoring bus stems)");

        /* ON AIR safety lock must refuse VSC toggling */
        e.set_on_air(true);
        check(!e.set_vsc_all(true) && e.vsc_count() == 0u, "ON AIR guard refuses Virtual Soundcheck engagement");
        e.set_on_air(false);

        std::vector<std::vector<int32_t>> in(kTracks, std::vector<int32_t>(kBlock)), out(kTracks, std::vector<int32_t>(kBlock));
        std::vector<const int32_t *> ip(kTracks);
        std::vector<int32_t *> op(kTracks);
        for (uint32_t ch = 0; ch < kTracks; ++ch) { ip[ch] = in[ch].data(); op[ch] = out[ch].data(); }

        /* Prime initial routing plan before starting playback */
        for (int b = 0; b < 4; ++b) e.process(ip.data(), kTracks, op.data(), kTracks, kBlock, 0);

        e.locate(0u);
        const uint64_t u0 = e.status().disk_underruns;
        check(e.play(), "start transport Play for VSC stream");
        for (int i = 0; i < 400 && e.transport() != TransportState::Playing; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        check(e.transport() == TransportState::Playing, "transport is Playing");

        AllocProbe::count() = 0u;
        uint64_t play_pos = 0u; /* advances every block while Playing */

        auto run_play_block = [&]() {
            for (uint32_t ch = 0; ch < kTracks; ++ch)
                for (uint32_t i = 0; i < kBlock; ++i)
                    in[ch][i] = live_sig(ch, play_pos + i);
            e.process(ip.data(), kTracks, op.data(), kTracks, kBlock, 0);
        };

        /* Step A: LIVE mode (VSC off) -> HW Out must match live_sig bit-exact */
        int32_t live_err_pre = 0;
        for (int b = 0; b < 20; ++b) {
            run_play_block();
            for (uint32_t ch = 0; ch < kTracks; ++ch)
                for (uint32_t i = 0; i < kBlock; ++i)
                    live_err_pre = std::max(live_err_pre, std::abs(out[ch][i] - live_sig(ch, play_pos + i)));
            play_pos += kBlock;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        /* Step B: Switch LIVE -> VSC (5 ms = 240-sample raised-cosine crossfade) */
        check(e.set_vsc_all(true) && e.vsc_count() == kMaxTracks, "engage Virtual Soundcheck across all channels (16 clip-mapped tracks)");
        bool fade_bounded = true;
        for (int b = 0; b < 4; ++b) { /* 4 * 256 = 1024 samples > 240-sample crossfade */
            run_play_block();
            for (uint32_t ch = 0; ch < kTracks; ++ch)
                for (uint32_t i = 0; i < kBlock; ++i)
                    if (std::abs(out[ch][i]) > kS24Max) fade_bounded = false;
            play_pos += kBlock;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        int32_t vsc_err = 0;
        for (int b = 0; b < 40; ++b) {
            run_play_block();
            for (uint32_t ch = 0; ch < kTracks; ++ch)
                for (uint32_t i = 0; i < kBlock; ++i)
                    vsc_err = std::max(vsc_err, std::abs(out[ch][i] - ramp24(ch, rec_g0 + play_pos + i)));
            play_pos += kBlock;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        /* Step C: Switch VSC -> LIVE (5 ms crossfade back to live inputs) */
        check(e.set_vsc_all(false) && e.vsc_count() == 0u, "return Virtual Soundcheck -> LIVE inputs");
        for (int b = 0; b < 4; ++b) {
            run_play_block();
            for (uint32_t ch = 0; ch < kTracks; ++ch)
                for (uint32_t i = 0; i < kBlock; ++i)
                    if (std::abs(out[ch][i]) > kS24Max) fade_bounded = false;
            play_pos += kBlock;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        int32_t live_err_post = 0;
        for (int b = 0; b < 20; ++b) {
            run_play_block();
            for (uint32_t ch = 0; ch < kTracks; ++ch)
                for (uint32_t i = 0; i < kBlock; ++i)
                    live_err_post = std::max(live_err_post, std::abs(out[ch][i] - live_sig(ch, play_pos + i)));
            play_pos += kBlock;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        const uint64_t rt_alloc = AllocProbe::count().load();
        const uint64_t und = e.status().disk_underruns - u0;
        check(live_err_pre == 0 && vsc_err == 0 && live_err_post == 0 && fade_bounded && und == 0u && rt_alloc == 0u,
              "LIVE -> VSC -> LIVE bit-exact steady states (live_pre=" + std::to_string(live_err_pre) +
              ", vsc=" + std::to_string(vsc_err) + ", live_post=" + std::to_string(live_err_post) +
              ", underruns=" + std::to_string(und) + ", rt_alloc=" + std::to_string(rt_alloc) + ")");

        e.stop_transport();
        for (int i = 0; i < 400 && e.transport() != TransportState::Stopped; ++i) {
            run_play_block();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        e.stop();
    }

    std::error_code ec;
    fs::remove_all(root, ec);
    std::printf("test_rf64_preroll_and_vsc: %s (%d failure(s))\n", g_fail == 0 ? "PASS" : "FAIL", g_fail);
    return g_fail == 0 ? 0 : 1;
}
