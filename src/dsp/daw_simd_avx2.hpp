/*
 * BroadcastDAW — Isolated AVX2+FMA DSP Kernel Declarations
 * 100% Sovereign MIT C++20. Zero third-party dependencies.
 * Copyright (c) 2026 BroadcastDAW / LanVid Contributors. Licensed under the MIT License.
 */
#pragma once

#include <cstdint>

namespace daw {
namespace simd {

/* Isolated AVX2+FMA DSP kernels compiled ONLY in daw_simd_avx2.cpp (/arch:AVX2 / -mavx2 -mfma).
 * Call strictly behind daw::simd::cpu_has_avx2_fma(). */

float r128_true_peak_4x_avx2(const float v[16], const float h[4][16], float pk) noexcept;

void gain_copy_avx2(float *d, const float *src, float g, uint32_t n) noexcept;
void gain_mac_avx2(float *d, const float *src, float g, uint32_t n) noexcept;
void int24_to_f32_peak_energy_avx2(
    const int32_t *s, float *x, uint32_t n, float scale24_inv,
    float &pk_f, float &e_f) noexcept;

void iem_mix_steady_avx2(
    const float *const *in_channels, uint32_t nch,
    const uint64_t active_mask[4],
    const float *cur_gain_l, const float *cur_gain_r,
    float *ol, float *or_, uint32_t frames) noexcept;

void iem_mix_add_ch_avx2(
    const float *src, float tl, float tr,
    float *ol, float *or_, uint32_t frames) noexcept;

} /* namespace simd */
} /* namespace daw */
