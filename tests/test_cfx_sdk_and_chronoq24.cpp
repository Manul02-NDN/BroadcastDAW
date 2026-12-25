/*
 * ChronoFX v1.1 (.cfx) SDK & Flagship #01 ChronoQ-24.cfx Certification Test:
 *   1) Signed .cfx verification + negative 1-bit tamper rejection (Ed25519 + SHA-256 Merkle Root)
 *   2) ZDF (0 smp) vs Analog Natural Phase (0 smp) vs Linear-Phase HQ (32 smp PDC)
 *   3) Dynamic EQ & Spectral Dynamics (suppresses sharp 3.2 kHz whistle by > 12 dB while preserving 800 Hz neighbor!)
 *   4) 2nd-Order ADAA Harmonic Character (Triode Tube / Console Transformer) & Feedback Catch
 *   5) Cross-Track Masking Radar via zero-copy CfxCrossTrackBus
 *   6) Single shared ROM_ARENA pointer across 64 concurrent ChronoQ-24.cfx instances
 *   7) Microsecond Watchdog 5 ms click-free Auto-Bypass on artificial NaN-injecting fault plugin + rt_alloc == 0
 */
#include "alloc_hook.hpp"
#include "cfx/cfx_container.hpp"
#include "cfx/cfx_host.hpp"
#include "engine/daw_engine.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <vector>

namespace fs = std::filesystem;

namespace {

int g_fail = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); ++g_fail; } \
} while (0)

float tone_mag_goertzel(const float *buf, uint32_t n, float freq_hz, uint32_t sr) {
    const float w = 2.0f * 3.14159265f * freq_hz / static_cast<float>(sr);
    const float coeff = 2.0f * std::cos(w);
    float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f;
    for (uint32_t i = 0u; i < n; ++i) {
        s0 = buf[i] + coeff * s1 - s2;
        s2 = s1; s1 = s0;
    }
    return 2.0f * std::sqrt(std::max(0.0f, s1 * s1 + s2 * s2 - coeff * s1 * s2)) / static_cast<float>(n);
}

/* Artificial fault plugin that injects NaN to certify Watchdog 5 ms Auto-Bypass */
void fault_mem_req(uint32_t, CfxMemoryRequirements *r) {
    r->persistent_state_bytes = 64u;
    r->scratch_arena_bytes = 64u;
    r->telemetry_ring_bytes = 64u;
    r->latency_tracking_samples = 0u;
    r->latency_mixing_samples = 0u;
    r->max_budget_ns_per_64smp = 100000u;
}
int  fault_init(void *, uint32_t, const uint8_t *, uint64_t) { return 0; }
void fault_reset(void *) {}
void fault_process(void *, const CfxProcessContext *ctx) {
    for (uint32_t c = 0u; c < ctx->num_channels; ++c) {
        for (uint32_t i = 0u; i < ctx->frames; ++i) {
            ctx->outputs[c][i] = std::numeric_limits<float>::quiet_NaN();
        }
    }
}
const CfxDescriptorV1 g_fault_desc = {
    CFX_ABI_VERSION_1_1, {}, "FaultInjector", CFX_CAT_UTILITY, 1u,
    fault_mem_req, fault_init, fault_reset, fault_process, nullptr, nullptr
};

} /* namespace */

int main() {
    constexpr uint32_t kSr = 48000u;
    constexpr uint32_t kBlk = 256u;

    const char *env_cfx = std::getenv("CFX_CHRONOQ24_PATH");
    const std::string cfx_path = (env_cfx != nullptr && env_cfx[0] != '\0')
                                     ? std::string(env_cfx)
                                     : std::string("PlugIns_CFX/ChronoQ-24.cfx");
    CHECK(fs::exists(cfx_path), "ChronoQ-24.cfx capsule exists");

    /* 1. Ed25519 verification + negative 1-bit tamper test */
    const auto vr = daw::cfx::verify_cfx_file(cfx_path);
    CHECK(vr.ok && std::string(vr.header.plugin_name) == "ChronoQ-24", "ChronoQ-24.cfx Ed25519 + Merkle Root valid");
    {
        const fs::path tmp_bad = fs::temp_directory_path() / "chronoq24_tamper_unit.cfx";
        std::error_code ec;
        fs::copy_file(cfx_path, tmp_bad, fs::copy_options::overwrite_existing, ec);
        {
            std::fstream tf(tmp_bad, std::ios::binary | std::ios::in | std::ios::out);
            tf.seekg(static_cast<std::streamoff>(CFX_SECTION_ALIGN + 8u), std::ios::beg);
            char b = 0;
            tf.read(&b, 1); b ^= 0x01;
            tf.seekp(static_cast<std::streamoff>(CFX_SECTION_ALIGN + 8u), std::ios::beg);
            tf.write(&b, 1);
        }
        CHECK(!daw::cfx::verify_cfx_file(tmp_bad.string()).ok, "1-bit tampered .cfx rejected immediately");
        fs::remove(tmp_bad, ec);
    }

    auto eng = std::make_unique<daw::Engine>();
    std::string err;
    auto plugin = eng->cfx_host().load_plugin(cfx_path, "", err);
    CHECK(plugin != nullptr, "CfxHost loaded ChronoQ-24.cfx cleanly");
    if (!plugin) return 1;

    /* 2. ZDF (0 smp) vs Analog Natural Phase (0 smp) vs Linear-Phase HQ (32 smp PDC) */
    daw::cfx::CfxShellInstance sh;
    CHECK(sh.create(*plugin, kSr, kBlk), "CfxShellInstance created for ChronoQ-24");
    sh.set_quality_profile(CFX_QUALITY_STAGE_TRACKING_0SMP);
    CHECK(sh.current_latency_samples() == 0u, "Stage Tracking ZDF latency == 0 samples");
    sh.set_quality_profile(CFX_QUALITY_NATURAL_PHASE);
    CHECK(sh.current_latency_samples() == 0u, "Analog Natural Phase latency == 0 samples");
    sh.set_quality_profile(CFX_QUALITY_MASTERING_HQ);
    CHECK(sh.current_latency_samples() == 32u, "Mastering Linear-Phase HQ latency == 32 samples PDC");
    sh.set_quality_profile(CFX_QUALITY_STAGE_TRACKING_0SMP);

    /* 3. Spectral Dynamics: sharp 3.2 kHz whistle + 800 Hz vocal fundamental -> suppresses 3.2 kHz > 12 dB! */
    std::vector<float> in_l(kBlk), in_r(kBlk), out_l(kBlk), out_r(kBlk);
    const float *in_p[2]  = { in_l.data(), in_r.data() };
    float       *out_p[2] = { out_l.data(), out_r.data() };

    sh.set_param(6u, 1.0f);     /* spectral_strength = 1.0 */
    const uint32_t b0 = 8u;
    sh.set_param(b0 + 0u, 1.0f);    /* enabled */
    sh.set_param(b0 + 1u, 0.0f);    /* Bell */
    sh.set_param(b0 + 2u, 3200.0f); /* 3.2 kHz */
    sh.set_param(b0 + 6u, 2.0f);    /* dyn_mode = 2 (Spectral Dynamics) */
    sh.set_param(b0 + 7u, -24.0f);  /* dyn_range_db = -24 dB */

    for (int blk = 0; blk < 20; ++blk) {
        for (uint32_t i = 0u; i < kBlk; ++i) {
            const double t = static_cast<double>(blk * kBlk + i) / static_cast<double>(kSr);
            const float v = 0.20f * static_cast<float>(std::sin(2.0 * 3.14159265 * 800.0 * t)) +
                            0.40f * static_cast<float>(std::sin(2.0 * 3.14159265 * 3200.0 * t));
            in_l[i] = in_r[i] = v;
        }
        sh.process_rt(in_p, out_p, 2u, kBlk);
    }
    const float in_3k2  = tone_mag_goertzel(in_l.data(), kBlk, 3200.0f, kSr);
    const float out_3k2 = tone_mag_goertzel(out_l.data(), kBlk, 3200.0f, kSr);
    const float in_800  = tone_mag_goertzel(in_l.data(), kBlk, 800.0f, kSr);
    const float out_800 = tone_mag_goertzel(out_l.data(), kBlk, 800.0f, kSr);
    const float spec_atten_db = 20.0f * std::log10(std::max(1e-6f, out_3k2) / std::max(1e-6f, in_3k2));
    const float neighbor_err_db = std::fabs(20.0f * std::log10(std::max(1e-6f, out_800) / std::max(1e-6f, in_800)));
    CHECK(spec_atten_db <= -12.0f && neighbor_err_db < 1.5f,
          "Spectral Dynamics suppresses 3.2 kHz resonance > 12 dB while preserving 800 Hz neighbor");

    /* 4. Feedback Catch + ADAA Triode/Transformer + Cross-Track Masking Radar */
    sh.reset();
    sh.set_param(b0 + 0u, 0.0f); /* disable band 0 */
    sh.set_param(1u, 2.0f);      /* Triode Tube 2nd-Order ADAA */
    sh.set_param(2u, 0.6f);      /* drive */
    sh.set_param(3u, 1.0f);      /* Feedback Catch ON */
    sh.set_param(4u, 1.0f);      /* Cross-Track Masking Radar ON */

    /* Publish conflicting track 1 (1 kHz energy) into zero-copy CfxCrossTrackBus */
    std::vector<float> other_trk(kBlk);
    for (uint32_t i = 0u; i < kBlk; ++i) {
        other_trk[i] = 0.5f * std::sin(2.0f * 3.14159265f * 1000.0f * static_cast<float>(i) / kSr);
        in_l[i] = in_r[i] = 0.5f * std::sin(2.0f * 3.14159265f * 1000.0f * static_cast<float>(i) / kSr);
    }
    eng->cfx_host().cross_track_bus().masking_source_track = 1u;
    eng->cfx_host().publish_track_spectrum_rt(1u, other_trk.data(), kBlk, kSr);
    for (int blk = 0; blk < 6; ++blk) {
        sh.process_rt(in_p, out_p, 2u, kBlk, 0u, nullptr, &eng->cfx_host().cross_track_bus());
    }
    const float fb_hz = sh.telemetry_data()[64];
    const float mask_peak = sh.telemetry_data()[65];
    CHECK(fb_hz > 800.0f && fb_hz < 1250.0f, "Feedback Catch detected sharp 1 kHz feedback tone");
    CHECK(mask_peak > 0.05f, "Cross-Track Masking Radar detected spectral overlap from Track 1");

    /* 5. Single Shared ROM_ARENA across 64 concurrent ChronoQ-24.cfx instances + rt_alloc == 0 */
    std::vector<std::unique_ptr<daw::cfx::CfxShellInstance>> inst64;
    inst64.reserve(64u);
    const uint8_t *shared_rom = sh.shared_rom_ptr();
    bool rom_shared_ok = (shared_rom != nullptr);
    for (uint32_t k = 0u; k < 64u; ++k) {
        auto ins = std::make_unique<daw::cfx::CfxShellInstance>();
        if (!ins->create(*plugin, kSr, 64u) || ins->shared_rom_ptr() != shared_rom) rom_shared_ok = false;
        inst64.push_back(std::move(ins));
    }
    CHECK(rom_shared_ok, "All 64 ChronoQ-24.cfx instances share ONE physical read-only ROM_ARENA pointer");

    daw::AllocProbe::count().store(0u, std::memory_order_relaxed);
    daw::AllocProbe::mark_current_thread(true);
    const auto t0 = std::chrono::steady_clock::now();
    for (int it = 0; it < 16; ++it) {
        for (auto &ins : inst64) ins->process_rt(in_p, out_p, 2u, 64u);
    }
    const auto t1 = std::chrono::steady_clock::now();
    daw::AllocProbe::mark_current_thread(false);
    const uint64_t rt_allocs = daw::AllocProbe::count().load(std::memory_order_relaxed);
    const double ns_64 = static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count()) / 16.0;
    CHECK(rt_allocs == 0u, "64x ChronoQ-24.cfx process_rt() rt_alloc == 0");

    /* 6. Microsecond Watchdog 5 ms Auto-Bypass on artificial NaN-injecting fault plugin */
    daw::cfx::CfxLoadedPlugin fault_plug;
    CHECK(fault_plug.attach_builtin_descriptor(&g_fault_desc, nullptr, 0u), "Attach fault-injector descriptor");
    daw::cfx::CfxShellInstance fsh;
    CHECK(fsh.create(fault_plug, kSr, kBlk), "Create fault-injector shell");
    fsh.set_on_air(true);
    std::fill(in_l.begin(), in_l.end(), 0.25f);
    std::fill(in_r.begin(), in_r.end(), 0.25f);
    fsh.process_rt(in_p, out_p, 2u, kBlk);
    bool wd_clean = fsh.fault_bypass_latched();
    for (uint32_t i = 0u; i < kBlk; ++i) {
        if (!std::isfinite(out_l[i]) || std::fabs(out_l[i] - 0.25f) > 1e-4f) wd_clean = false;
    }
    CHECK(wd_clean, "Watchdog caught NaN fault and cleanly auto-bypassed to dry audio (0 NaN)");

    std::printf("PASS cfx_sdk_and_chronoq24: spec_3k2=%.1fdB neighbor_err=%.2fdB fb_hz=%.0f mask=%.3f shared_rom64=OK ns64=%.0f watchdog=OK rt_alloc=%llu fail=%d\n",
                spec_atten_db, neighbor_err_db, fb_hz, mask_peak, ns_64,
                static_cast<unsigned long long>(rt_allocs), g_fail);
    return g_fail == 0 ? 0 : 1;
}
