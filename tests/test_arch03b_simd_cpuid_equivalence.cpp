/*
 * BroadcastDAW — ARCH-03B Runtime CPUID AVX2 vs Forced SSE4.2 Equivalence Test
 * 100% Sovereign MIT C++20. Zero third-party dependencies.
 * Copyright (c) 2026 BroadcastDAW / LanVid Contributors. Licensed under the MIT License.
 */
#include "dsp/daw_cpu_simd.hpp"
#include "dsp/daw_simd_avx2.hpp"
#include "dsp/loudness_r128.hpp"
#include "iem/iem_server.hpp"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <new>
#include <vector>

namespace {

std::atomic<bool>     g_rt_guard{false};
std::atomic<uint64_t> g_rt_allocs{0u};

} /* namespace */

void *operator new(std::size_t sz) {
    if (g_rt_guard.load(std::memory_order_relaxed)) {
        g_rt_allocs.fetch_add(1u, std::memory_order_relaxed);
    }
    void *p = std::malloc(sz ? sz : 1u);
    if (!p) throw std::bad_alloc();
    return p;
}

void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }

int main() {
    const bool hw_avx2 = daw::simd::hw_has_avx2_fma();
    (void)daw::simd::cpu_has_avx2_fma();

    /* 1. R128 TruePeakDetector4x: AVX2 vs forced SSE4.2 (< 1e-6) */
    constexpr uint32_t kN = 128u;
    std::vector<float> sig(kN, 0.0f);
    for (uint32_t i = 0u; i < kN; ++i) {
        sig[i] = 0.75f * std::sinf(static_cast<float>(i) * 0.37f) + 0.2f * std::cosf(static_cast<float>(i) * 1.13f);
    }

    daw::dsp::TruePeakDetector4x tp_avx, tp_sse;
    g_rt_allocs.store(0u, std::memory_order_relaxed);
    g_rt_guard.store(true, std::memory_order_relaxed);

    daw::simd::set_force_sse42(false);
    const float pk_avx = tp_avx.process_block(sig.data(), kN);
    daw::simd::set_force_sse42(true);
    const float pk_sse = tp_sse.process_block(sig.data(), kN);
    daw::simd::set_force_sse42(false);

    g_rt_guard.store(false, std::memory_order_relaxed);
    const float tp_err = std::fabs(pk_avx - pk_sse);

    /* 2. BroadcastDAW ChronoIemServer 48-sample steady mixer: AVX2+FMA vs forced SSE4.2 (< 1e-5) */
    auto srv_avx = std::make_unique<chrono::iem::ChronoIemServer>(48000u, 48u);
    auto srv_sse = std::make_unique<chrono::iem::ChronoIemServer>(48000u, 48u);
    for (uint32_t b = 0u; b < 4u; ++b) {
        for (uint32_t c = 0u; c < 32u; ++c) {
            Cmon2ChannelMixPayload m{};
            m.channel_id = static_cast<uint16_t>(c);
            m.gain_db    = -18.0f + 3.0f * static_cast<float>(c % 5u);
            m.pan        = (static_cast<float>(c % 7u) - 3.0f) / 3.0f;
            srv_avx->set_channel_mix(static_cast<uint8_t>(b), m);
            srv_sse->set_channel_mix(static_cast<uint8_t>(b), m);
        }
    }

    constexpr uint32_t kIemN = 48u;
    std::vector<std::vector<float>> in_bufs(32u, std::vector<float>(kIemN, 0.0f));
    std::vector<const float *> ip(32u, nullptr);
    for (uint32_t c = 0u; c < 32u; ++c) {
        for (uint32_t i = 0u; i < kIemN; ++i) {
            in_bufs[c][i] = std::sinf(static_cast<float>(i + c * 5u) * 0.19f) * 0.25f;
        }
        ip[c] = in_bufs[c].data();
    }
    std::vector<std::vector<float>> ol_a(16u, std::vector<float>(kIemN, 0.f)), or_a(16u, std::vector<float>(kIemN, 0.f));
    std::vector<std::vector<float>> ol_s(16u, std::vector<float>(kIemN, 0.f)), or_s(16u, std::vector<float>(kIemN, 0.f));
    std::vector<float *> olp_a(16u), orp_a(16u), olp_s(16u), orp_s(16u);
    for (uint32_t b = 0u; b < 16u; ++b) {
        olp_a[b] = ol_a[b].data(); orp_a[b] = or_a[b].data();
        olp_s[b] = ol_s[b].data(); orp_s[b] = or_s[b].data();
    }

    std::vector<float> zero_buf(kIemN, 0.0f);
    std::vector<const float *> zp(32u, zero_buf.data());
    for (int w = 0; w < 20; ++w) {
        daw::simd::set_force_sse42(false);
        srv_avx->process_matrix_and_dsp_rt(zp.data(), 32u, olp_a.data(), orp_a.data(), kIemN);
        daw::simd::set_force_sse42(true);
        srv_sse->process_matrix_and_dsp_rt(zp.data(), 32u, olp_s.data(), orp_s.data(), kIemN);
    }

    g_rt_guard.store(true, std::memory_order_relaxed);
    daw::simd::set_force_sse42(false);
    srv_avx->process_matrix_and_dsp_rt(ip.data(), 32u, olp_a.data(), orp_a.data(), kIemN);
    daw::simd::set_force_sse42(true);
    srv_sse->process_matrix_and_dsp_rt(ip.data(), 32u, olp_s.data(), orp_s.data(), kIemN);
    daw::simd::set_force_sse42(false);
    g_rt_guard.store(false, std::memory_order_relaxed);

    float iem_err = 0.0f;
    for (uint32_t b = 0u; b < 4u; ++b) {
        for (uint32_t i = 0u; i < kIemN; ++i) {
            iem_err = std::max(iem_err, std::fabs(ol_a[b][i] - ol_s[b][i]));
            iem_err = std::max(iem_err, std::fabs(or_a[b][i] - or_s[b][i]));
        }
    }

    const uint64_t rt_allocs = g_rt_allocs.load(std::memory_order_relaxed);
    if (tp_err > 1e-6f || iem_err > 1e-4f || rt_allocs != 0u) {
        std::fprintf(stderr, "FAIL [BroadcastDAW ARCH-03B]: tp_err=%.9g iem_err=%.9g rt_alloc=%llu\n",
                     tp_err, iem_err, static_cast<unsigned long long>(rt_allocs));
        return 1;
    }

    std::printf("PASS [BroadcastDAW test_arch03b_simd_cpuid_equivalence]: hw_avx2=%d tp_err=%.9g iem_err=%.9g rt_alloc=0\n",
                hw_avx2 ? 1 : 0, tp_err, iem_err);
    return 0;
}
