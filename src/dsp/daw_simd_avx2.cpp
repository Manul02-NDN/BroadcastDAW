/*
 * BroadcastDAW — Isolated AVX2+FMA DSP Kernels (compiled with per-file /arch:AVX2 / -mavx2 -mfma)
 * 100% Sovereign MIT C++20. Zero third-party dependencies.
 * Copyright (c) 2026 BroadcastDAW / LanVid Contributors. Licensed under the MIT License.
 */
#include "daw_simd_avx2.hpp"

#include <algorithm>
#include <cmath>

#if defined(__AVX2__)
#include <immintrin.h>
#if defined(_MSC_VER)
#include <intrin.h>
#endif

namespace daw {
namespace simd {

float r128_true_peak_4x_avx2(const float v[16], const float h[4][16], float pk) noexcept {
    const __m256 v0 = _mm256_loadu_ps(v + 0);
    const __m256 v1 = _mm256_loadu_ps(v + 8);
    for (uint32_t p = 1u; p < 4u; ++p) {
        const float *hp = h[p];
        __m256 acc = _mm256_add_ps(_mm256_mul_ps(v0, _mm256_load_ps(hp + 0)),
                                   _mm256_mul_ps(v1, _mm256_load_ps(hp + 8)));
        const __m128 hi = _mm256_extractf128_ps(acc, 1);
        __m128 s = _mm_add_ps(_mm256_castps256_ps128(acc), hi);
        s = _mm_add_ps(s, _mm_movehl_ps(s, s));
        s = _mm_add_ss(s, _mm_shuffle_ps(s, s, 1));
        const float y = std::fabs(_mm_cvtss_f32(s));
        if (y > pk) pk = y;
    }
    return pk;
}

void gain_copy_avx2(float *d, const float *src, float g, uint32_t n) noexcept {
    uint32_t i = 0u;
    const __m256 vg = _mm256_set1_ps(g);
    for (; i + 8u <= n; i += 8u) {
        _mm256_storeu_ps(d + i, _mm256_mul_ps(_mm256_loadu_ps(src + i), vg));
    }
    for (; i < n; ++i) d[i] = src[i] * g;
}

void gain_mac_avx2(float *d, const float *src, float g, uint32_t n) noexcept {
    uint32_t i = 0u;
    const __m256 vg = _mm256_set1_ps(g);
    for (; i + 8u <= n; i += 8u) {
        _mm256_storeu_ps(d + i, _mm256_add_ps(_mm256_loadu_ps(d + i), _mm256_mul_ps(_mm256_loadu_ps(src + i), vg)));
    }
    for (; i < n; ++i) d[i] += src[i] * g;
}

void int24_to_f32_peak_energy_avx2(
    const int32_t *s, float *x, uint32_t n, float scale24_inv,
    float &pk_f, float &e_f) noexcept {
    uint32_t i = 0u;
    const __m256 vscale = _mm256_set1_ps(scale24_inv);
    const __m256 vmask = _mm256_castsi256_ps(_mm256_set1_epi32(0x7FFFFFFF));
    __m256 vpk = _mm256_setzero_ps(), ven = _mm256_setzero_ps();
    for (; i + 8u <= n; i += 8u) {
        const __m256 vf = _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(s + i))), vscale);
        _mm256_storeu_ps(x + i, vf);
        vpk = _mm256_max_ps(vpk, _mm256_and_ps(vf, vmask));
        ven = _mm256_add_ps(ven, _mm256_mul_ps(vf, vf));
    }
    alignas(32) float tpk[8], ten[8];
    _mm256_store_ps(tpk, vpk);
    _mm256_store_ps(ten, ven);
    for (int k = 0; k < 8; ++k) {
        pk_f = std::max(pk_f, tpk[k]);
        e_f += ten[k];
    }
    for (; i < n; ++i) {
        const float vf = static_cast<float>(s[i]) * scale24_inv;
        x[i] = vf;
        pk_f = std::max(pk_f, std::fabs(vf));
        e_f += vf * vf;
    }
}

void iem_mix_steady_avx2(
    const float *const *in_channels, uint32_t nch,
    const uint64_t active_mask[4],
    const float *cur_gain_l, const float *cur_gain_r,
    float *ol, float *or_, uint32_t frames) noexcept {
    const uint32_t vecs = frames >> 3; /* 6, 3, or 2 YMM vectors */
    __m256 acc_l[6], acc_r[6];
    for (uint32_t v = 0u; v < vecs; ++v) {
        acc_l[v] = _mm256_setzero_ps();
        acc_r[v] = _mm256_setzero_ps();
    }
    for (uint32_t w = 0u; w < 4u; ++w) {
        uint64_t mask = active_mask[w];
        while (mask != 0u) {
#if defined(_MSC_VER)
            unsigned long bit = 0;
            _BitScanForward64(&bit, mask);
#else
            const unsigned long bit = static_cast<unsigned long>(__builtin_ctzll(mask));
#endif
            mask &= (mask - 1u);
            const uint32_t c = (w << 6) + static_cast<uint32_t>(bit);
            if (c >= nch || !in_channels[c]) continue;
            const float *src = in_channels[c];
            const __m256 vgl = _mm256_set1_ps(cur_gain_l[c]);
            const __m256 vgr = _mm256_set1_ps(cur_gain_r[c]);
            for (uint32_t v = 0u; v < vecs; ++v) {
                const __m256 vs = _mm256_loadu_ps(src + (v << 3));
                acc_l[v] = _mm256_fmadd_ps(vs, vgl, acc_l[v]);
                acc_r[v] = _mm256_fmadd_ps(vs, vgr, acc_r[v]);
            }
        }
    }
    for (uint32_t v = 0u; v < vecs; ++v) {
        _mm256_storeu_ps(ol + (v << 3), acc_l[v]);
        _mm256_storeu_ps(or_ + (v << 3), acc_r[v]);
    }
}

void iem_mix_add_ch_avx2(
    const float *src, float tl, float tr,
    float *ol, float *or_, uint32_t frames) noexcept {
    uint32_t i = 0u;
    const __m256 vgl = _mm256_set1_ps(tl);
    const __m256 vgr = _mm256_set1_ps(tr);
    for (; i + 8u <= frames; i += 8u) {
        const __m256 vs = _mm256_loadu_ps(src + i);
        _mm256_storeu_ps(ol + i, _mm256_fmadd_ps(vs, vgl, _mm256_loadu_ps(ol + i)));
        _mm256_storeu_ps(or_ + i, _mm256_fmadd_ps(vs, vgr, _mm256_loadu_ps(or_ + i)));
    }
    for (; i < frames; ++i) {
        const float s = src[i];
        ol[i] += s * tl;
        or_[i] += s * tr;
    }
}

} /* namespace simd */
} /* namespace daw */

#endif /* defined(__AVX2__) */
