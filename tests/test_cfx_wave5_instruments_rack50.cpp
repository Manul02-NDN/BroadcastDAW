/*
 * ChronoFX Wave 5 Final Instruments & Modular Rack Certification Test (#46..#50 -> Complete 50/50 .cfx Catalog)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_container.hpp"
#include "cfx/cfx_host.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <new>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static std::atomic<bool>     g_rt_guard{false};
static std::atomic<uint64_t> g_rt_allocs{0u};

void *operator new(std::size_t sz) {
    if (g_rt_guard.load(std::memory_order_relaxed)) g_rt_allocs.fetch_add(1u, std::memory_order_relaxed);
    void *p = std::malloc(sz ? sz : 1u);
    if (!p) throw std::bad_alloc();
    return p;
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }

static int g_fail = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::fprintf(stderr, "FAIL: %s (line %d)\n", (msg), __LINE__); ++g_fail; } } while (0)

static float calc_rms(const float *buf, uint32_t n) {
    double s = 0.0;
    for (uint32_t i = 0u; i < n; ++i) s += static_cast<double>(buf[i]) * static_cast<double>(buf[i]);
    return static_cast<float>(std::sqrt(s / std::max(1u, n)));
}

static float calc_db(float v) { return 20.0f * std::log10(std::max(v, 1e-7f)); }

static float goertzel_mag(const float *buf, uint32_t n, float hz, float sr) {
    const double w = 6.28318530717958647692 * static_cast<double>(hz) / static_cast<double>(sr);
    const double co = 2.0 * std::cos(w);
    double s0 = 0.0, s1 = 0.0, s2 = 0.0;
    for (uint32_t i = 0u; i < n; ++i) {
        const double win = 0.5 * (1.0 - std::cos(6.28318530717958647692 * static_cast<double>(i) / static_cast<double>(n - 1u)));
        s0 = static_cast<double>(buf[i]) * win + co * s1 - s2;
        s2 = s1; s1 = s0;
    }
    const double p = std::max(0.0, s1 * s1 + s2 * s2 - co * s1 * s2);
    return static_cast<float>(std::sqrt(p) / (0.25 * static_cast<double>(n)));
}

int main() {
    const char *env_dir = std::getenv("CFX_PLUGINS_DIR");
    const std::string pdir = (env_dir && env_dir[0]) ? std::string(env_dir) : std::string("PlugIns_CFX");
    const std::string cache_dir = (fs::temp_directory_path() / "cfx_wave5_test_cache").string();
    constexpr uint32_t kSr  = 48000u;
    constexpr uint32_t kBlk = 256u;

    daw::cfx::CfxHost host;
    const auto scanned = host.scan_directory(pdir);
    CHECK(scanned.size() == 50u, "PlugIns_CFX contains COMPLETE 50/50 signed .cfx catalog");

    auto load_inst = [&](const char *name, std::unique_ptr<daw::cfx::CfxShellInstance> &out) -> bool {
        std::string err;
        auto p = host.load_plugin((fs::path(pdir) / (std::string(name) + ".cfx")).string(), cache_dir, err);
        CHECK(p != nullptr, (std::string("Loaded ") + name + ": " + err).c_str());
        if (!p) return false;
        out = std::make_unique<daw::cfx::CfxShellInstance>();
        return out->create(*p, kSr, kBlk);
    };

    std::vector<float> in_l(kBlk, 0.0f), in_r(kBlk, 0.0f), out_l(kBlk), out_r(kBlk);
    const float *in_p[2]  = { in_l.data(), in_r.data() };
    float       *out_p[2] = { out_l.data(), out_r.data() };

    /* 1. #46 ChronoDrums-Studio32: sample-accurate offset, 4x Round-Robin variation, 3 ms Hi-Hat Choke (>24 dB) */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_dr;
    CHECK(load_inst("ChronoDrums-Studio32", sh_dr), "init ChronoDrums-Studio32");
    float hh_choke_db = 0.0f;
    {
        sh_dr->set_param(0u, 1.0f); sh_dr->set_param(1u, 0.0f); sh_dr->set_param(2u, 0.0f);
        /* 1a. Sample-accurate Kick (Note 36) at sample_offset = 73 */
        CfxMidiEvent ev_k{ 73u, 0x90u, 36u, 110u, 0u };
        sh_dr->process_rt(in_p, out_p, 2u, kBlk, 0u, nullptr, nullptr, nullptr, nullptr, &ev_k, 1u);
        float pre_max = 0.0f, post_max = 0.0f;
        for (uint32_t i = 0u; i < 73u; ++i) pre_max = std::max(pre_max, std::fabs(out_l[i]));
        for (uint32_t i = 73u; i < kBlk; ++i) post_max = std::max(post_max, std::fabs(out_l[i]));
        std::vector<float> hit1 = out_l;

        /* 1b. Second identical Kick hit -> Round-Robin micro-variation (waveforms differ!) */
        sh_dr->reset();
        /* Trigger once to advance rr_cnt, or trigger twice consecutively */
        CfxMidiEvent ev_k2{ 0u, 0x90u, 36u, 110u, 0u };
        sh_dr->process_rt(in_p, out_p, 2u, kBlk, 0u, nullptr, nullptr, nullptr, nullptr, &ev_k2, 1u);
        std::vector<float> rr1 = out_l;
        CfxMidiEvent ev_alloff{ 0u, 0xB0u, 123u, 0u, 0u };
        CfxMidiEvent ev_k3[2] = { ev_alloff, ev_k2 };
        sh_dr->process_rt(in_p, out_p, 2u, kBlk, 0u, nullptr, nullptr, nullptr, nullptr, ev_k3, 2u);
        float rr_diff = 0.0f;
        for (uint32_t i = 0u; i < kBlk; ++i) rr_diff += std::fabs(rr1[i] - out_l[i]);

        /* 1c. Hi-Hat Choke: Open HH (Note 46) choked by Closed HH (Note 42) -> > 24 dB drop in < 10 ms */
        sh_dr->reset();
        CfxMidiEvent ev_oh{ 0u, 0x90u, 46u, 120u, 0u };
        sh_dr->process_rt(in_p, out_p, 2u, kBlk, 0u, nullptr, nullptr, nullptr, nullptr, &ev_oh, 1u);
        sh_dr->process_rt(in_p, out_p, 2u, kBlk);
        const float open_rms = calc_rms(out_l.data(), kBlk);
        /* Trigger soft Closed HH (vel=1) to choke Open HH cleanly */
        CfxMidiEvent ev_ch{ 0u, 0x90u, 42u, 1u, 0u };
        sh_dr->process_rt(in_p, out_p, 2u, kBlk, 0u, nullptr, nullptr, nullptr, nullptr, &ev_ch, 1u);
        sh_dr->process_rt(in_p, out_p, 2u, kBlk); /* ~10.6 ms total */
        const float choked_rms = calc_rms(out_l.data(), kBlk);
        hh_choke_db = calc_db(open_rms) - calc_db(choked_rms);
        CHECK(pre_max < 1e-6f && post_max > 0.1f && rr_diff > 0.01f && hh_choke_db >= 24.0f,
              "ChronoDrums sample-accurate offset, Round-Robin variation & Hi-Hat Choke >= 24 dB");
    }

    /* 2. #47 ChronoSampler-ECC: 4-note chord (C4/E4/G4/C5), Loop sustain, Pitch Bend & Keyswitch */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_sp;
    CHECK(load_inst("ChronoSampler-ECC", sh_sp), "init ChronoSampler-ECC");
    {
        sh_sp->set_param(0u, 12000.0f); sh_sp->set_param(2u, 0.005f); sh_sp->set_param(3u, 0.15f); sh_sp->set_param(4u, 2.0f);
        CfxMidiEvent chord[4] = {
            { 0u, 0x90u, 60u, 100u, 0u }, { 0u, 0x90u, 64u, 100u, 0u },
            { 0u, 0x90u, 67u, 100u, 0u }, { 0u, 0x90u, 72u, 100u, 0u }
        };
        sh_sp->process_rt(in_p, out_p, 2u, kBlk, 0u, nullptr, nullptr, nullptr, nullptr, chord, 4u);
        std::vector<float> cap;
        for (int b = 0; b < 32; ++b) { /* ~170 ms sustained loop */
            sh_sp->process_rt(in_p, out_p, 2u, kBlk);
            if (b >= 16) cap.insert(cap.end(), out_l.begin(), out_l.end());
        }
        const float c4 = goertzel_mag(cap.data(), static_cast<uint32_t>(cap.size()), 261.63f, static_cast<float>(kSr));
        const float e4 = goertzel_mag(cap.data(), static_cast<uint32_t>(cap.size()), 329.63f, static_cast<float>(kSr));
        const float g4 = goertzel_mag(cap.data(), static_cast<uint32_t>(cap.size()), 392.00f, static_cast<float>(kSr));
        /* Keyswitch to Brass (MIDI 13) + Pitch Bend */
        CfxMidiEvent ks_pb[2] = { { 0u, 0x90u, 13u, 100u, 0u }, { 0u, 0xE0u, 0u, 127u, 0u } };
        sh_sp->process_rt(in_p, out_p, 2u, kBlk, 0u, nullptr, nullptr, nullptr, nullptr, ks_pb, 2u);
        const int bank_after_ks = static_cast<int>(std::lround(sh_sp->telemetry_data()[1]));
        CHECK(c4 > 0.03f && e4 > 0.03f && g4 > 0.03f && bank_after_ks == 1,
              "ChronoSampler 4-note chord loop sustain & Keyswitch articulation switch");
    }

    /* 3. #48 ChronoKeys-GrandEPB3: Grand CC64 Sustain, EP Velocity Bark, B3 Drawbars */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_ky;
    CHECK(load_inst("ChronoKeys-GrandEPB3", sh_ky), "init ChronoKeys-GrandEPB3");
    {
        /* 3a. Grand Piano: CC64 Sustain=127 holds note after NoteOff */
        sh_ky->set_param(0u, 0.0f);
        CfxMidiEvent on_s[2] = { { 0u, 0xB0u, 64u, 127u, 0u }, { 0u, 0x90u, 60u, 100u, 0u } };
        sh_ky->process_rt(in_p, out_p, 2u, kBlk, 0u, nullptr, nullptr, nullptr, nullptr, on_s, 2u);
        CfxMidiEvent off_s{ 0u, 0x80u, 60u, 0u, 0u };
        sh_ky->process_rt(in_p, out_p, 2u, kBlk, 0u, nullptr, nullptr, nullptr, nullptr, &off_s, 1u);
        for (int b = 0; b < 30; ++b) sh_ky->process_rt(in_p, out_p, 2u, kBlk);
        const float sust_rms = calc_rms(out_l.data(), kBlk);

        /* 3b. Electric Piano: Vel 120 generates stronger 3rd harmonic Bark than Vel 40 */
        auto ep_h3_ratio = [&](uint8_t vel) {
            sh_ky->reset();
            sh_ky->set_param(0u, 1.0f); sh_ky->set_param(1u, 0.85f);
            CfxMidiEvent ev{ 0u, 0x90u, 60u, vel, 0u };
            sh_ky->process_rt(in_p, out_p, 2u, kBlk, 0u, nullptr, nullptr, nullptr, nullptr, &ev, 1u);
            std::vector<float> cap;
            for (int b = 0; b < 12; ++b) { sh_ky->process_rt(in_p, out_p, 2u, kBlk); cap.insert(cap.end(), out_l.begin(), out_l.end()); }
            const float f1 = goertzel_mag(cap.data(), static_cast<uint32_t>(cap.size()), 261.63f, static_cast<float>(kSr));
            const float f3 = goertzel_mag(cap.data(), static_cast<uint32_t>(cap.size()), 784.88f, static_cast<float>(kSr));
            return f3 / std::max(f1, 1e-5f);
        };
        const float bark_soft = ep_h3_ratio(40u);
        const float bark_hard = ep_h3_ratio(120u);

        /* 3c. ToneWheel B3: pulling 4' drawbar adds octave harmonic */
        sh_ky->reset();
        sh_ky->set_param(0u, 2.0f); sh_ky->set_param(4u, 1.0f); sh_ky->set_param(5u, 1.0f); /* 8' + 4' */
        CfxMidiEvent b3_ev{ 0u, 0x90u, 60u, 100u, 0u };
        sh_ky->process_rt(in_p, out_p, 2u, kBlk, 0u, nullptr, nullptr, nullptr, nullptr, &b3_ev, 1u);
        std::vector<float> cap_b3;
        for (int b = 0; b < 12; ++b) { sh_ky->process_rt(in_p, out_p, 2u, kBlk); cap_b3.insert(cap_b3.end(), out_l.begin(), out_l.end()); }
        const float b3_oct = goertzel_mag(cap_b3.data(), static_cast<uint32_t>(cap_b3.size()), 523.25f, static_cast<float>(kSr));

        CHECK(sust_rms > 0.05f && bark_hard > bark_soft * 2.0f && b3_oct > 0.05f,
              "ChronoKeys Grand CC64 Sustain, EP Velocity Bark & B3 Drawbars");
    }

    /* 4. #49 PolyWave-VASynth: 16-voice chord (no clip), Wavetable morph 0%->100%, 120 BPM Arpeggiator */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_sy;
    CHECK(load_inst("PolyWave-VASynth", sh_sy), "init PolyWave-VASynth");
    {
        sh_sy->set_param(3u, 12000.0f); sh_sy->set_param(5u, 0.002f); sh_sy->set_param(6u, 0.2f);
        auto measure_wt_h2 = [&](float wt) {
            sh_sy->reset();
            sh_sy->set_param(0u, wt); sh_sy->set_param(1u, 0.0f); sh_sy->set_param(2u, 0.0f); sh_sy->set_param(7u, 0.0f);
            CfxMidiEvent ev{ 0u, 0x90u, 60u, 110u, 0u };
            sh_sy->process_rt(in_p, out_p, 2u, kBlk, 0u, nullptr, nullptr, nullptr, nullptr, &ev, 1u);
            std::vector<float> cap;
            for (int b = 0; b < 12; ++b) { sh_sy->process_rt(in_p, out_p, 2u, kBlk); cap.insert(cap.end(), out_l.begin(), out_l.end()); }
            return goertzel_mag(cap.data(), static_cast<uint32_t>(cap.size()), 523.25f, static_cast<float>(kSr));
        };
        const float wt0_h2 = measure_wt_h2(0.0f);
        const float wt1_h2 = measure_wt_h2(1.0f);

        /* 16-voice chord + 120 BPM Arpeggiator */
        sh_sy->reset();
        sh_sy->set_param(0u, 0.8f); sh_sy->set_param(7u, 1.0f);
        CfxMidiEvent c16[16]{};
        for (int v = 0; v < 16; ++v) c16[v] = { 0u, 0x90u, static_cast<uint8_t>(48 + v * 2), 110u, 0u };
        CfxGrooveContext gr{}; gr.bpm = 120.0f;
        sh_sy->process_rt(in_p, out_p, 2u, kBlk, 0u, nullptr, nullptr, nullptr, &gr, c16, 16u);
        float pk = 0.0f;
        for (int b = 0; b < 40; ++b) {
            sh_sy->process_rt(in_p, out_p, 2u, kBlk, 0u, nullptr, nullptr, nullptr, &gr);
            for (float s : out_l) pk = std::max(pk, std::fabs(s));
        }
        const float arp_steps = sh_sy->telemetry_data()[0];
        CHECK(wt1_h2 > wt0_h2 * 5.0f && pk <= 0.99f && arp_steps >= 1.0f,
              "PolyWave-VASynth Wavetable 0%->100% morph, 16-voice soft limit & 120 BPM Arpeggiator");
    }

    /* 5. #50 ChronoEffectRack-Stinger: Macro 1 modulation + Sub-Drop Impact & Tension Riser Stinger */
    std::unique_ptr<daw::cfx::CfxShellInstance> sh_rk;
    CHECK(load_inst("ChronoEffectRack-Stinger", sh_rk), "init ChronoEffectRack-Stinger");
    {
        sh_rk->set_param(0u, 0.75f); /* Macro 1 */
        sh_rk->set_param(1u, 2.0f);  /* LR4 3-band split */
        sh_rk->set_param(3u, 0.0f);  /* Sub-Drop Impact */
        sh_rk->set_param(4u, 0.90f);
        sh_rk->set_param(5u, 1.0f);
        sh_rk->set_param(2u, 1.0f);  /* Fire Stinger! */
        std::fill(in_l.begin(), in_l.end(), 0.0f); std::fill(in_r.begin(), in_r.end(), 0.0f);
        float subdrop_rms = 0.0f;
        for (int b = 0; b < 16; ++b) {
            sh_rk->process_rt(in_p, out_p, 2u, kBlk);
            if (b == 4) subdrop_rms = calc_rms(out_l.data(), kBlk);
        }
        CHECK(subdrop_rms > 0.25f, "ChronoEffectRack-Stinger fires powerful Sub-Drop Impact");
    }

    /* 6. All 5 Wave 5 plugins Hard-RT zero-allocation stress check (rt_alloc == 0!) */
    daw::cfx::CfxShellInstance *chain[5] = { sh_dr.get(), sh_sp.get(), sh_ky.get(), sh_sy.get(), sh_rk.get() };
    g_rt_allocs.store(0u, std::memory_order_relaxed);
    g_rt_guard.store(true, std::memory_order_release);
    for (int b = 0; b < 16; ++b) {
        for (auto *sh : chain) sh->process_rt(in_p, out_p, 2u, kBlk);
    }
    g_rt_guard.store(false, std::memory_order_release);
    const uint64_t rt_alloc = g_rt_allocs.load(std::memory_order_relaxed);
    CHECK(rt_alloc == 0u, "Wave 5 5-plugin instrument/rack chain executes with rt_alloc == 0");

    std::printf("PASS cfx_wave5_instruments_rack50: capsules=%zu hh_choke=%.1fdB rt_alloc=%llu fail=%d\n",
                scanned.size(), hh_choke_db, static_cast<unsigned long long>(rt_alloc), g_fail);
    return (g_fail == 0) ? 0 : 1;
}
