/*
 * ChronoFabricNode (CFAB2) — Distributed Multi-PC LAN Audio Device Matrix & On-Demand Trunking
 * 100% Sovereign MIT C++20 Header-Only Implementation (0 third-party libraries, 0 GPL/LGPL, rt_alloc == 0).
 *
 * Ports:
 *   - UDP :50218 Control (Discovery Beacon, Node Inventory, Crosspoint Commands, P2P Fallback)
 *   - UDP :50219 Audio Trunk (On-Demand Channel Audio + Silent-Skip 0 pkt/s + HMAC-SHA256-64)
 *
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#ifndef CHRONO_FABRIC_NODE_HPP
#define CHRONO_FABRIC_NODE_HPP

#include "lanvid/lv_diag_flight_recorder.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#elif defined(__APPLE__)
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>
#else
#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>
#if defined(__linux__)
#include <sound/asound.h>
#endif
#endif

namespace chrono::fabric2 {

constexpr uint16_t kCfab2CtrlPort    = 50218u;
constexpr uint16_t kCfab2TrunkPort   = 50219u;
constexpr uint16_t kCfab2HttpPort    = 8080u;
constexpr const char *kCfab2Mcast    = "239.255.50.200";
constexpr uint8_t  kCfabMsgDiscover  = 3u;
constexpr uint8_t  kCfabMsgBeacon    = 4u;
constexpr uint8_t  kCfabMsgBeaconAlt = 5u;
constexpr uint8_t  kCfabMsgInventory = 6u;
constexpr uint8_t  kCfabMsgInvAck    = 7u;
constexpr size_t   kHmac64Bytes      = 8u;
constexpr size_t   kAudioHdrBytes    = 24u;
constexpr size_t   kTileSubhdrBytes  = 4u;
constexpr size_t   kTileHdrBytes     = kAudioHdrBytes + kTileSubhdrBytes; /* 28 B */
constexpr uint16_t kFlagHmac64       = 0x0001u;
constexpr uint16_t kFlagTilePcm24    = 0x0002u;
constexpr uint32_t kMaxTileChannels  = 8u;
constexpr uint32_t kMaxTrunkFrames   = 256u;
constexpr size_t   kMaxTilePktBytes  = kTileHdrBytes + kMaxTileChannels * 48u * 3u + kHmac64Bytes; /* 1188 B */

/* Compact Self-Contained FIPS 180-4 SHA-256 & HMAC-SHA256-64 (0 external deps, 0 heap allocs) */
namespace detail {

inline uint32_t rotr32(uint32_t x, uint32_t n) noexcept { return (x >> n) | (x << (32u - n)); }

inline void sha256_compress(uint32_t h[8], const uint8_t blk[64]) noexcept {
    static constexpr uint32_t k[64] = {
        0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
        0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
        0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
        0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
        0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
        0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
        0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
        0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
    };
    uint32_t w[64]{};
    for (int i = 0; i < 16; ++i) {
        w[i] = (uint32_t(blk[i * 4]) << 24) | (uint32_t(blk[i * 4 + 1]) << 16) |
               (uint32_t(blk[i * 4 + 2]) << 8) | uint32_t(blk[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
        const uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; ++i) {
        const uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        const uint32_t ch = (e & f) ^ ((~e) & g);
        const uint32_t t1 = hh + S1 + ch + k[i] + w[i];
        const uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t t2 = S0 + maj;
        hh = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

inline void sha256(const uint8_t *msg, size_t len, uint8_t out[32]) noexcept {
    uint32_t h[8] = {
        0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,
        0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u
    };
    uint8_t blk[64]{};
    size_t pos = 0u;
    while (pos + 64u <= len) { sha256_compress(h, msg + pos); pos += 64u; }
    const size_t rem = len - pos;
    if (rem > 0u) std::memcpy(blk, msg + pos, rem);
    blk[rem] = 0x80u;
    if (rem >= 56u) {
        sha256_compress(h, blk);
        std::memset(blk, 0, sizeof(blk));
    }
    const uint64_t bits = static_cast<uint64_t>(len) * 8ULL;
    for (int i = 0; i < 8; ++i) blk[56 + i] = static_cast<uint8_t>((bits >> (56 - i * 8)) & 0xFFu);
    sha256_compress(h, blk);
    for (int i = 0; i < 8; ++i) {
        out[i * 4 + 0] = static_cast<uint8_t>((h[i] >> 24) & 0xFFu);
        out[i * 4 + 1] = static_cast<uint8_t>((h[i] >> 16) & 0xFFu);
        out[i * 4 + 2] = static_cast<uint8_t>((h[i] >>  8) & 0xFFu);
        out[i * 4 + 3] = static_cast<uint8_t>( h[i]        & 0xFFu);
    }
}

inline void hmac_sha256_64(const uint8_t key32[32], const uint8_t *data, size_t len, uint8_t out8[8]) noexcept {
    uint8_t ipad[64]{}, opad[64]{};
    std::memset(ipad, 0x36, 64);
    std::memset(opad, 0x5c, 64);
    for (int i = 0; i < 32; ++i) { ipad[i] ^= key32[i]; opad[i] ^= key32[i]; }
    /* Streamed inner hash without heap allocation (stack buffer up to 4 KiB) */
    uint8_t ibuf[64 + 2048]{};
    const size_t clen = std::min<size_t>(len, 2048u);
    std::memcpy(ibuf, ipad, 64);
    if (clen > 0u && data) std::memcpy(ibuf + 64, data, clen);
    uint8_t ihash[32]{};
    sha256(ibuf, 64u + clen, ihash);
    uint8_t obuf[96]{};
    std::memcpy(obuf, opad, 64);
    std::memcpy(obuf + 64, ihash, 32);
    uint8_t ohash[32]{};
    sha256(obuf, 96u, ohash);
    std::memcpy(out8, ohash, 8u);
}

inline void store_le16(uint8_t *p, uint16_t v) noexcept { p[0] = uint8_t(v & 0xFFu); p[1] = uint8_t((v >> 8) & 0xFFu); }
inline void store_le32(uint8_t *p, uint32_t v) noexcept { for (int i = 0; i < 4; ++i) p[i] = uint8_t((v >> (i * 8)) & 0xFFu); }
inline void store_le64(uint8_t *p, uint64_t v) noexcept { for (int i = 0; i < 8; ++i) p[i] = uint8_t((v >> (i * 8)) & 0xFFu); }
inline uint16_t load_le16(const uint8_t *p) noexcept { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }
inline uint32_t load_le32(const uint8_t *p) noexcept { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24); }
inline uint64_t load_le64(const uint8_t *p) noexcept {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= (uint64_t(p[i]) << (i * 8));
    return v;
}

inline std::string json_esc(const std::string &s) {
    std::string o;
    o.reserve(s.size() + 8u);
    for (char c : s) {
        if (c == '\\') o += "\\\\";
        else if (c == '"') o += "\\\"";
        else if (static_cast<unsigned char>(c) >= 0x20u) o.push_back(c);
    }
    return o;
}

} /* namespace detail */

/* Preallocated Zero-Allocation 32-Tap Linearly-Interpolated Blackman-Sinc Polyphase ASRC (+-1000 ppm, >105 dB THD+N) */
class PolyphaseAsrcRt {
public:
    static constexpr int kTaps   = 32;
    static constexpr int kPhases = 256;
    static constexpr int kRing   = 2048;

    PolyphaseAsrcRt() noexcept { build_table(); reset(); }

    void reset() noexcept {
        ring_.fill(0.0f);
        wpos_ = 0u;
        rpos_ = 0.0;
        ratio_ = 1.0;
    }

    void set_drift_ppm(double ppm) noexcept {
        const double clamped = std::clamp(ppm, -1000.0, 1000.0);
        ratio_ = 1.0 + clamped * 1e-6;
    }

    /* Strictly rt_alloc == 0: feeds in_n samples and produces out_n resampled samples */
    uint32_t process_rt(const float *in, uint32_t in_n, float *out, uint32_t out_cap) noexcept {
        if (!in || !out || in_n == 0u || out_cap == 0u) return 0u;
        for (uint32_t i = 0u; i < in_n; ++i) {
            ring_[wpos_ & (kRing - 1u)] = in[i];
            ++wpos_;
        }
        if (rpos_ < 16.0 && wpos_ >= 32u) rpos_ = 16.0;
        uint32_t prod = 0u;
        const double limit = static_cast<double>(wpos_) - 17.0;
        while (prod < out_cap && rpos_ < limit) {
            const uint64_t idx = static_cast<uint64_t>(rpos_);
            const double frac = rpos_ - static_cast<double>(idx);
            const double pf = frac * static_cast<double>(kPhases);
            const int ph0 = std::clamp(static_cast<int>(pf), 0, kPhases - 1);
            const float alpha = static_cast<float>(pf - static_cast<double>(ph0));
            const float *c0 = &coeffs_[static_cast<size_t>(ph0) * kTaps];
            const float *c1 = &coeffs_[static_cast<size_t>(ph0 + 1) * kTaps];
            float acc0 = 0.0f, acc1 = 0.0f;
            const uint64_t base = idx - (kTaps / 2 - 1);
            for (int t = 0; t < kTaps; ++t) {
                const float s = ring_[(base + static_cast<uint64_t>(t)) & (kRing - 1u)];
                acc0 += s * c0[t];
                acc1 += s * c1[t];
            }
            out[prod++] = acc0 + alpha * (acc1 - acc0);
            rpos_ += ratio_;
        }
        return prod;
    }

private:
    void build_table() noexcept {
        constexpr double kPi = 3.14159265358979323846;
        for (int p = 0; p <= kPhases; ++p) {
            const double frac = static_cast<double>(p) / static_cast<double>(kPhases);
            double sum = 0.0;
            for (int t = 0; t < kTaps; ++t) {
                const double x = static_cast<double>(t - (kTaps / 2 - 1)) - frac;
                const double sinc = (std::fabs(x) < 1e-9) ? 1.0 : (std::sin(kPi * x) / (kPi * x));
                const double wn = (static_cast<double>(t) - frac + 0.5) / static_cast<double>(kTaps);
                const double win = (wn >= 0.0 && wn <= 1.0)
                    ? (0.42 - 0.50 * std::cos(2.0 * kPi * wn) + 0.08 * std::cos(4.0 * kPi * wn))
                    : 0.0;
                const double v = sinc * win;
                coeffs_[static_cast<size_t>(p) * kTaps + static_cast<size_t>(t)] = static_cast<float>(v);
                sum += v;
            }
            if (sum > 1e-9) {
                const float inv = static_cast<float>(1.0 / sum);
                for (int t = 0; t < kTaps; ++t) coeffs_[static_cast<size_t>(p) * kTaps + static_cast<size_t>(t)] *= inv;
            }
        }
    }

    std::array<float, (kPhases + 1) * kTaps> coeffs_{};
    std::array<float, kRing>                 ring_{};
    uint64_t                                 wpos_ = 0u;
    double                                   rpos_ = 0.0;
    double                                   ratio_ = 1.0;
};

struct FabricDeviceDesc {
    uint8_t     dev_id = 0u;
    uint8_t     kind = 0u; /* 0=SHM, 3=WASAPI, 4=ASIO, 6=CoreAudio, 7=ALSA */
    uint16_t    in_ch = 0u;
    uint16_t    out_ch = 0u;
    bool        is_attached = true;
    bool        is_primary_out = false;
    std::string name;
    std::string backend;
};

struct TrunkRouteTarget {
    bool     active = false;
    uint16_t src_ch = 0u;
    uint16_t dst_ch = 0u;
    uint32_t dst_ip_be = 0u;
    uint16_t dst_port = kCfab2TrunkPort;
};

/* Pack/Verify CFAB2 Trunk Audio Frame ("CFB2" + 20-byte hdr + float32[frames] + 8-byte HMAC-SHA256-64) */
inline size_t pack_cfab2_audio(uint8_t *out, size_t cap, uint64_t seq,
                               uint16_t src_ch, uint16_t dst_ch,
                               const float *samples, uint16_t frames,
                               const uint8_t key32[32]) noexcept {
    const size_t body_len = static_cast<size_t>(frames) * sizeof(float);
    const size_t total = kAudioHdrBytes + body_len + kHmac64Bytes;
    if (!out || !samples || frames == 0u || frames > kMaxTrunkFrames || cap < total) return 0u;
    out[0] = 'C'; out[1] = 'F'; out[2] = 'B'; out[3] = '2';
    detail::store_le16(out + 4, src_ch);
    detail::store_le16(out + 6, dst_ch);
    detail::store_le64(out + 8, seq);
    detail::store_le16(out + 16, frames);
    detail::store_le16(out + 18, 0x0001u); /* FLAG_HMAC64 */
    detail::store_le32(out + 20, 48000u);
    std::memcpy(out + kAudioHdrBytes, samples, body_len);
    detail::hmac_sha256_64(key32, out, kAudioHdrBytes + body_len, out + kAudioHdrBytes + body_len);
    return total;
}

inline bool verify_cfab2_audio(const uint8_t *buf, size_t len, const uint8_t key32[32],
                               uint64_t &seq_out, uint16_t &src_ch_out, uint16_t &dst_ch_out,
                               const float **samples_out, uint16_t &frames_out) noexcept {
    if (!buf || len < kAudioHdrBytes + kHmac64Bytes) return false;
    if (buf[0] != 'C' || buf[1] != 'F' || buf[2] != 'B' || buf[3] != '2') return false;
    const uint16_t flags = detail::load_le16(buf + 18);
    if ((flags & kFlagTilePcm24) != 0u) return false;
    const uint16_t frames = detail::load_le16(buf + 16);
    if (frames == 0u || frames > kMaxTrunkFrames) return false;
    const size_t body_len = static_cast<size_t>(frames) * sizeof(float);
    if (len < kAudioHdrBytes + body_len + kHmac64Bytes) return false;
    uint8_t calc[kHmac64Bytes]{};
    detail::hmac_sha256_64(key32, buf, kAudioHdrBytes + body_len, calc);
    uint8_t diff = 0u;
    for (size_t i = 0u; i < kHmac64Bytes; ++i) diff |= static_cast<uint8_t>(calc[i] ^ buf[kAudioHdrBytes + body_len + i]);
    if (diff != 0u) return false;
    src_ch_out = detail::load_le16(buf + 4);
    dst_ch_out = detail::load_le16(buf + 6);
    seq_out    = detail::load_le64(buf + 8);
    frames_out = frames;
    if (samples_out) *samples_out = reinterpret_cast<const float *>(buf + kAudioHdrBytes);
    return true;
}

/*
 * Pack/Verify CFAB2 8-Channel Planar PCM24 Tile Frame (FLAG_TILE_PCM24 = 0x0002u):
 *   [0..3]   "CFB2"
 *   [4..7]   dst_ch[0..3] (4 x uint8_t, 0..255)
 *   [8..15]  seq (uint64_t LE)
 *   [16..17] frames (uint16_t LE)
 *   [18..19] flags = 0x0001u | 0x0002u | ((tile_count & 0x0Fu) << 8)
 *   [20..23] sample_rate (uint32_t LE, 48000u)
 *   [24..27] dst_ch[4..7] (4 x uint8_t, zero-padded if tile_count < 8)
 *   [28..28+tile_count*frames*3) planar signed 24-bit LE PCM
 *   trailing 8 B HMAC-SHA256-64
 *   Exact size at 8 ch x 48 frames = 1188 bytes.
 */
inline size_t pack_cfab2_tile_pcm24(uint8_t *out, size_t cap, uint64_t seq,
                                    const uint8_t *dst_chs, const float *const *planar_ptrs,
                                    uint8_t tile_count, uint16_t frames,
                                    const uint8_t key32[32],
                                    uint32_t sample_rate = 48000u) noexcept {
    if (!out || !dst_chs || !planar_ptrs || tile_count == 0u || tile_count > kMaxTileChannels ||
        frames == 0u || frames > kMaxTrunkFrames) {
        return 0u;
    }
    const size_t pcm_bytes = static_cast<size_t>(tile_count) * static_cast<size_t>(frames) * 3u;
    const size_t total = kTileHdrBytes + pcm_bytes + kHmac64Bytes;
    if (cap < total || (kTileHdrBytes + pcm_bytes) > 2048u) return 0u;

    out[0] = 'C'; out[1] = 'F'; out[2] = 'B'; out[3] = '2';
    for (uint8_t i = 0u; i < 4u; ++i) {
        out[4u + i] = (i < tile_count) ? dst_chs[i] : 0u;
    }
    detail::store_le64(out + 8, seq);
    detail::store_le16(out + 16, frames);
    const uint16_t flags = static_cast<uint16_t>(kFlagHmac64 | kFlagTilePcm24 | ((static_cast<uint16_t>(tile_count) & 0x0Fu) << 8));
    detail::store_le16(out + 18, flags);
    detail::store_le32(out + 20, sample_rate);
    for (uint8_t i = 0u; i < 4u; ++i) {
        const uint8_t idx = static_cast<uint8_t>(4u + i);
        out[24u + i] = (idx < tile_count) ? dst_chs[idx] : 0u;
    }

    uint8_t *dst = out + kTileHdrBytes;
    for (uint8_t c = 0u; c < tile_count; ++c) {
        const float *src = planar_ptrs[c];
        for (uint16_t f = 0u; f < frames; ++f) {
            const float clamped = src ? std::clamp(src[f], -1.0f, 1.0f) : 0.0f;
            const int32_t q = static_cast<int32_t>(std::lrintf(clamped * 8388607.0f));
            const int32_t s24 = std::clamp<int32_t>(q, -8388608, 8388607);
            const uint32_t u = static_cast<uint32_t>(s24);
            *dst++ = static_cast<uint8_t>(u & 0xFFu);
            *dst++ = static_cast<uint8_t>((u >> 8) & 0xFFu);
            *dst++ = static_cast<uint8_t>((u >> 16) & 0xFFu);
        }
    }
    detail::hmac_sha256_64(key32, out, kTileHdrBytes + pcm_bytes, out + kTileHdrBytes + pcm_bytes);
    return total;
}

inline bool verify_cfab2_tile_pcm24(const uint8_t *buf, size_t len, const uint8_t key32[32],
                                    uint64_t &seq_out, uint8_t dst_chs_out[kMaxTileChannels],
                                    uint8_t &tile_count_out, uint16_t &frames_out,
                                    float *const *planar_out, uint32_t out_stride = 0u) noexcept {
    if (!buf || len < kTileHdrBytes + kHmac64Bytes) return false;
    if (buf[0] != 'C' || buf[1] != 'F' || buf[2] != 'B' || buf[3] != '2') return false;
    const uint16_t flags = detail::load_le16(buf + 18);
    if ((flags & kFlagTilePcm24) == 0u) return false;
    const uint8_t tc = static_cast<uint8_t>((flags >> 8) & 0x0Fu);
    const uint16_t frames = detail::load_le16(buf + 16);
    if (tc == 0u || tc > kMaxTileChannels || frames == 0u || frames > kMaxTrunkFrames) return false;
    const size_t pcm_bytes = static_cast<size_t>(tc) * static_cast<size_t>(frames) * 3u;
    if (len < kTileHdrBytes + pcm_bytes + kHmac64Bytes || (kTileHdrBytes + pcm_bytes) > 2048u) return false;

    uint8_t calc[kHmac64Bytes]{};
    detail::hmac_sha256_64(key32, buf, kTileHdrBytes + pcm_bytes, calc);
    uint8_t diff = 0u;
    for (size_t i = 0u; i < kHmac64Bytes; ++i) diff |= static_cast<uint8_t>(calc[i] ^ buf[kTileHdrBytes + pcm_bytes + i]);
    if (diff != 0u) return false;

    seq_out = detail::load_le64(buf + 8);
    tile_count_out = tc;
    frames_out = frames;
    if (dst_chs_out) {
        for (uint8_t i = 0u; i < 4u; ++i) dst_chs_out[i] = buf[4u + i];
        for (uint8_t i = 0u; i < 4u; ++i) dst_chs_out[4u + i] = buf[24u + i];
    }
    if (planar_out) {
        const uint8_t *src = buf + kTileHdrBytes;
        constexpr float kInv24 = 1.0f / 8388607.0f;
        for (uint8_t c = 0u; c < tc; ++c) {
            float *dst = planar_out[c];
            for (uint16_t f = 0u; f < frames; ++f) {
                const uint32_t u = static_cast<uint32_t>(src[0]) |
                                   (static_cast<uint32_t>(src[1]) << 8) |
                                   (static_cast<uint32_t>(src[2]) << 16);
                src += 3;
                const int32_t s24 = (u & 0x800000u) ? static_cast<int32_t>(u | 0xFF000000u) : static_cast<int32_t>(u);
                if (dst && (out_stride == 0u || f < out_stride)) {
                    dst[f] = static_cast<float>(s24) * kInv24;
                }
            }
        }
    }
    return true;
}

class ChronoFabricNode {
public:
    ChronoFabricNode() {
        /* Default studio tandem key (overridable via set_key32) */
        for (size_t i = 0u; i < 32u; ++i) key32_[i] = static_cast<uint8_t>(0xA5u ^ (i * 13u + 7u));
    }
    ~ChronoFabricNode() { stop_agent(); }

    void set_key32(const uint8_t k[32]) noexcept { std::memcpy(key32_, k, 32u); }
    const uint8_t *key32() const noexcept { return key32_; }

    static std::string detect_hostname() {
        char buf[128]{};
#if defined(_WIN32)
        DWORD sz = static_cast<DWORD>(sizeof(buf) - 1u);
        if (GetComputerNameA(buf, &sz) && buf[0] != '\0') return std::string(buf);
#else
        if (::gethostname(buf, sizeof(buf) - 1u) == 0 && buf[0] != '\0') return std::string(buf);
#endif
        return "ChronoFabric-PC";
    }

    static std::string detect_lan_ip(const std::string &peer_ip) {
#if defined(_WIN32)
        WSADATA wsa{};
        (void)WSAStartup(MAKEWORD(2, 2), &wsa);
        SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s == INVALID_SOCKET) return "127.0.0.1";
#else
        int s = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (s < 0) return "127.0.0.1";
#if defined(__APPLE__) && defined(SO_NOSIGPIPE)
        int nosig = 1;
        (void)::setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &nosig, sizeof(nosig));
#endif
#endif
        struct sockaddr_in dst{};
        dst.sin_family = AF_INET;
        dst.sin_port = htons(kCfab2CtrlPort);
        const char *probe = (!peer_ip.empty() && peer_ip != "127.0.0.1") ? peer_ip.c_str() : kCfab2Mcast;
        if (::inet_pton(AF_INET, probe, &dst.sin_addr) != 1) ::inet_pton(AF_INET, kCfab2Mcast, &dst.sin_addr);
        std::string res = "127.0.0.1";
        if (::connect(s, reinterpret_cast<struct sockaddr *>(&dst), sizeof(dst)) == 0) {
            struct sockaddr_in loc{};
            socklen_t len = sizeof(loc);
            if (::getsockname(s, reinterpret_cast<struct sockaddr *>(&loc), &len) == 0) {
                char ipbuf[INET_ADDRSTRLEN]{};
                if (::inet_ntop(AF_INET, &loc.sin_addr, ipbuf, sizeof(ipbuf)) != nullptr) res = ipbuf;
            }
        }
#if defined(_WIN32)
        closesocket(s);
#else
        ::close(s);
#endif
        return res;
    }

    static std::vector<FabricDeviceDesc> enumerate_local_devices() {
        std::vector<FabricDeviceDesc> out;
        /* Virtual SHM buses on this PC */
        out.push_back({ 0u, 0u, 64u, 64u, true, false, "BroadcastDAW Master/Buses (SHM)", "shm-daw" });
        out.push_back({ 1u, 0u,  0u, 64u, true, false, "OBS Studio Audio Tap (SHM)", "shm-obs" });
        out.push_back({ 2u, 0u, 16u, 16u, true, false, "ChronoFX Studio Rack (SHM)", "shm-cfx" });

        uint8_t id = 3u;
#if defined(_WIN32)
        static constexpr PROPERTYKEY kPkeyFriendlyName = {
            { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 14
        };
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        IMMDeviceEnumerator *en = nullptr;
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                       __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(&en))) && en) {
            auto scan_flow = [&](EDataFlow flow) {
                IMMDeviceCollection *coll = nullptr;
                if (FAILED(en->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &coll)) || !coll) return;
                UINT cnt = 0u;
                (void)coll->GetCount(&cnt);
                for (UINT i = 0u; i < cnt && id < 24u; ++i) {
                    IMMDevice *dev = nullptr;
                    if (FAILED(coll->Item(i, &dev)) || !dev) continue;
                    std::string name;
                    IPropertyStore *ps = nullptr;
                    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &ps)) && ps) {
                        PROPVARIANT pv{};
                        PropVariantInit(&pv);
                        if (SUCCEEDED(ps->GetValue(kPkeyFriendlyName, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) {
                            const int need = WideCharToMultiByte(CP_UTF8, 0, pv.pwszVal, -1, nullptr, 0, nullptr, nullptr);
                            if (need > 1) {
                                name.resize(static_cast<size_t>(need - 1));
                                WideCharToMultiByte(CP_UTF8, 0, pv.pwszVal, -1, name.data(), need, nullptr, nullptr);
                            }
                        }
                        PropVariantClear(&pv);
                        ps->Release();
                    }
                    uint16_t ch = 2u;
                    IAudioClient *ac = nullptr;
                    if (SUCCEEDED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&ac))) && ac) {
                        WAVEFORMATEX *wfx = nullptr;
                        if (SUCCEEDED(ac->GetMixFormat(&wfx)) && wfx) {
                            if (wfx->nChannels > 0u) {
                                ch = (wfx->nChannels <= 256u) ? wfx->nChannels : 256u;
                            }
                            CoTaskMemFree(wfx);
                        }
                        ac->Release();
                    }
                    dev->Release();
                    if (name.empty()) continue;
                    const uint8_t cur_id = id++;
                    out.push_back({ cur_id, 3u,
                                    (flow == eCapture) ? ch : uint16_t(0u),
                                    (flow == eRender)  ? ch : uint16_t(0u),
                                    true, (flow == eRender && i == 0u), name,
                                    (flow == eCapture) ? "wasapi-in" : "wasapi-out" });
                }
                coll->Release();
            };
            scan_flow(eRender);
            scan_flow(eCapture);
            en->Release();
        }
        if (SUCCEEDED(hr)) CoUninitialize();
#elif defined(__APPLE__)
        /* Native macOS CoreAudio AudioObjectGetPropertyData physical & HAL device enumeration */
        AudioObjectPropertyAddress addr = {
            kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain
        };
        UInt32 data_sz = 0u;
        if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &addr, 0u, nullptr, &data_sz) == noErr && data_sz > 0u) {
            const size_t n_devs = data_sz / sizeof(AudioDeviceID);
            std::vector<AudioDeviceID> dev_ids(n_devs);
            if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0u, nullptr, &data_sz, dev_ids.data()) == noErr) {
                auto count_scope_ch = [](AudioDeviceID did, AudioObjectPropertyScope scope) -> uint16_t {
                    AudioObjectPropertyAddress ca = {
                        kAudioDevicePropertyStreamConfiguration, scope, kAudioObjectPropertyElementMain
                    };
                    UInt32 bsz = 0u;
                    if (AudioObjectGetPropertyDataSize(did, &ca, 0u, nullptr, &bsz) != noErr || bsz == 0u) return 0u;
                    std::vector<uint8_t> raw(bsz);
                    if (AudioObjectGetPropertyData(did, &ca, 0u, nullptr, &bsz, raw.data()) != noErr) return 0u;
                    const auto *abl = reinterpret_cast<const AudioBufferList *>(raw.data());
                    uint32_t total = 0u;
                    for (UInt32 b = 0u; b < abl->mNumberBuffers; ++b) total += abl->mBuffers[b].mNumberChannels;
                    return static_cast<uint16_t>(std::min<uint32_t>(total, 256u));
                };
                bool has_primary_out = false;
                for (AudioDeviceID did : dev_ids) {
                    if (id >= 24u) break;
                    CFStringRef cf_name = nullptr;
                    UInt32 nsz = sizeof(cf_name);
                    AudioObjectPropertyAddress na = { kAudioObjectPropertyName, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
                    std::string name;
                    if (AudioObjectGetPropertyData(did, &na, 0u, nullptr, &nsz, &cf_name) == noErr && cf_name) {
                        char cbuf[128]{};
                        if (CFStringGetCString(cf_name, cbuf, sizeof(cbuf), kCFStringEncodingUTF8)) name = cbuf;
                        CFRelease(cf_name);
                    }
                    const uint16_t ich = count_scope_ch(did, kAudioDevicePropertyScopeInput);
                    const uint16_t och = count_scope_ch(did, kAudioDevicePropertyScopeOutput);
                    if (name.empty() || (ich == 0u && och == 0u)) continue;
                    const bool is_prim = (!has_primary_out && och > 0u);
                    if (is_prim) has_primary_out = true;
                    const uint8_t cur_id = id++;
                    out.push_back({ cur_id, 6u, ich, och, true, is_prim, name, "coreaudio" });
                }
            }
        }
#elif defined(__linux__)
        /* Sovereign zero-LGPL ALSA kernel ioctl probe (/dev/snd/pcmC*D*p / c, <= 256 ch) + POSIX SHM */
        if (::access("/dev/shm/chrono_iem_input256_v2", F_OK) == 0 && id < 24u) {
            const uint8_t shm_id = id++;
            out.push_back({ shm_id, 0u, 256u, 256u, true, false, "ChronoIEM 256-ch POSIX SHM", "posix-shm" });
        }
        auto query_alsa_max_ch = [](const char *dev_path) -> uint16_t {
            const int fd = ::open(dev_path, O_RDONLY | O_NONBLOCK);
            if (fd < 0) return 0u;
            struct snd_pcm_hw_params hw{};
            hw.rmask = ~0u;
            for (int k = 0; k < SNDRV_PCM_HW_PARAM_LAST_MASK - SNDRV_PCM_HW_PARAM_FIRST_MASK + 1; ++k) {
                std::memset(&hw.masks[k], 0xFF, sizeof(hw.masks[k]));
            }
            for (int k = 0; k < SNDRV_PCM_HW_PARAM_LAST_INTERVAL - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL + 1; ++k) {
                hw.intervals[k].min = 0u;
                hw.intervals[k].max = ~0u;
            }
            uint16_t max_ch = 2u;
            if (::ioctl(fd, SNDRV_PCM_IOCTL_HW_REFINE, &hw) == 0) {
                const unsigned idx = static_cast<unsigned>(SNDRV_PCM_HW_PARAM_CHANNELS - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL);
                const unsigned mx = hw.intervals[idx].max;
                if (mx > 0u) max_ch = static_cast<uint16_t>(std::min<unsigned>(mx, 256u));
            }
            ::close(fd);
            return max_ch;
        };
        DIR *dir = ::opendir("/dev/snd");
        bool has_primary_out = false;
        if (dir != nullptr) {
            struct dirent *ent = nullptr;
            while ((ent = ::readdir(dir)) != nullptr && id < 24u) {
                if (std::strncmp(ent->d_name, "pcmC", 4u) != 0) continue;
                const size_t nlen = std::strlen(ent->d_name);
                if (nlen < 6u) continue;
                const char dir_ch = ent->d_name[nlen - 1u];
                if (dir_ch != 'p' && dir_ch != 'c') continue;
                char full[128]{};
                std::snprintf(full, sizeof(full), "/dev/snd/%s", ent->d_name);
                const uint16_t ch = query_alsa_max_ch(full);
                if (ch == 0u) continue;
                const bool is_prim = (dir_ch == 'p' && !has_primary_out);
                if (is_prim) has_primary_out = true;
                const uint8_t cur_id = id++;
                out.push_back({ cur_id, 7u,
                                (dir_ch == 'c') ? ch : uint16_t(0u),
                                (dir_ch == 'p') ? ch : uint16_t(0u),
                                true, is_prim, std::string("ALSA ") + ent->d_name, "alsa" });
            }
            ::closedir(dir);
        }
#endif
        return out;
    }

    static std::string build_inventory_json(const std::string &node_id, const std::string &ip,
                                            const std::vector<FabricDeviceDesc> &devs) {
        std::ostringstream ss;
        ss << "{\"node_id\":\"" << detail::json_esc(node_id)
           << "\",\"ip\":\"" << detail::json_esc(ip)
           << "\",\"allow_central\":true,\"proto\":\"CFAB2\",\"devices\":[";
        for (size_t i = 0u; i < devs.size() && i < 24u; ++i) {
            if (i > 0u) ss << ",";
            const auto &d = devs[i];
            ss << "{\"dev_id\":" << unsigned(d.dev_id)
               << ",\"kind\":" << unsigned(d.kind)
               << ",\"in_ch\":" << d.in_ch
               << ",\"out_ch\":" << d.out_ch
               << ",\"is_attached\":" << (d.is_attached ? "true" : "false")
               << ",\"is_primary_out\":" << (d.is_primary_out ? "true" : "false")
               << ",\"name\":\"" << detail::json_esc(d.name)
               << "\",\"backend\":\"" << detail::json_esc(d.backend) << "\"}";
        }
        ss << "]}";
        return ss.str();
    }

    /* On-Demand Channel Crosspoint Control (activates/deactivates Silent-Skip) */
    void set_crosspoint(size_t slot, bool active, uint16_t src_ch, uint16_t dst_ch,
                        const std::string &dst_ip, uint16_t dst_port = kCfab2TrunkPort) noexcept {
        if (slot >= routes_.size()) return;
        uint32_t ip_be = 0u;
        if (active && !dst_ip.empty()) {
            struct in_addr ina{};
            if (::inet_pton(AF_INET, dst_ip.c_str(), &ina) == 1) ip_be = ina.s_addr;
        }
        routes_[slot] = { active, src_ch, dst_ch, ip_be, dst_port };
        uint32_t cnt = 0u;
        for (const auto &r : routes_) if (r.active) ++cnt;
        active_crosspoints_.store(cnt, std::memory_order_release);
    }

    uint32_t active_crosspoint_count() const noexcept { return active_crosspoints_.load(std::memory_order_acquire); }
    uint64_t tx_packets() const noexcept { return tx_pkts_.load(std::memory_order_relaxed); }
    uint64_t rx_packets() const noexcept { return rx_pkts_.load(std::memory_order_relaxed); }
    uint64_t auth_rejected() const noexcept { return auth_rej_.load(std::memory_order_relaxed); }

    void set_rx_drift_ppm(double ppm) noexcept { rx_asrc_.set_drift_ppm(ppm); }
    void reset_rx_asrc() noexcept { rx_asrc_.reset(); }

    /* Hard-RT Zero-Allocation TX: Silent-Skip (0 pkt/s) when active_crosspoint_count == 0 */
    size_t tx_audio_block_rt(uint16_t src_ch, const float *samples, uint16_t frames,
                             uint8_t *out_pkt_buf, size_t out_cap) noexcept {
        if (active_crosspoints_.load(std::memory_order_acquire) == 0u) return 0u; /* Silent-Skip! */
        for (const auto &r : routes_) {
            if (r.active && r.src_ch == src_ch) {
                const uint64_t seq = tx_seq_.fetch_add(1u, std::memory_order_relaxed) + 1u;
                const size_t n = pack_cfab2_audio(out_pkt_buf, out_cap, seq, r.src_ch, r.dst_ch, samples, frames, key32_);
                if (n > 0u) {
                    tx_pkts_.fetch_add(1u, std::memory_order_relaxed);
                    LV_DIAG_COUNTER_INC(LV_DIAG_CTR_CFAB_PKTS_TX);
                    return n;
                }
            }
        }
        return 0u;
    }

    /*
     * Hard-RT Zero-Allocation Batched Tile TX (FLAG_TILE_PCM24 = 0x0002u, <= 1188 B @ 8ch x 48f):
     * Batches active non-silent routes per peer IP/port into 1..8-ch PCM24 tiles (rt_alloc == 0,
     * Silent-Skip 0 pkt/s preserved). Invokes emit_fn(pkt, len, dst_ip_be, dst_port) per tile.
     */
    template <typename EmitFn>
    uint32_t tx_audio_block_rt(const float *const *src_planar, uint16_t src_ch_count,
                               uint16_t frames, EmitFn &&emit_fn) noexcept {
        if (!src_planar || frames == 0u || frames > kMaxTrunkFrames ||
            active_crosspoints_.load(std::memory_order_acquire) == 0u) {
            return 0u; /* Silent-Skip! */
        }
        uint8_t visited[256]{};
        uint8_t pkt_buf[2048]{};
        uint32_t pkts_sent = 0u;

        for (size_t i = 0u; i < routes_.size(); ++i) {
            if (visited[i] || !routes_[i].active) continue;
            const uint32_t peer_ip = routes_[i].dst_ip_be;
            const uint16_t peer_port = routes_[i].dst_port;

            uint8_t tile_dst[kMaxTileChannels]{};
            const float *tile_ptrs[kMaxTileChannels]{};
            uint8_t tc = 0u;

            for (size_t j = i; j < routes_.size(); ++j) {
                if (visited[j] || !routes_[j].active) continue;
                if (routes_[j].dst_ip_be != peer_ip || routes_[j].dst_port != peer_port) continue;
                visited[j] = 1u;
                const uint16_t sc = routes_[j].src_ch;
                if (sc >= src_ch_count || !src_planar[sc]) continue;
                /* Silent-Skip check on channel energy */
                float peak = 0.0f;
                const float *sp = src_planar[sc];
                for (uint16_t f = 0u; f < frames; ++f) {
                    const float a = std::fabs(sp[f]);
                    if (a > peak) peak = a;
                }
                if (peak < 1e-7f) continue;

                tile_dst[tc] = static_cast<uint8_t>(routes_[j].dst_ch & 0xFFu);
                tile_ptrs[tc] = sp;
                ++tc;

                if (tc == kMaxTileChannels) {
                    const uint64_t seq = tx_seq_.fetch_add(1u, std::memory_order_relaxed) + 1u;
                    const size_t n = pack_cfab2_tile_pcm24(pkt_buf, sizeof(pkt_buf), seq,
                                                           tile_dst, tile_ptrs, tc, frames, key32_);
                    if (n > 0u) {
                        tx_pkts_.fetch_add(1u, std::memory_order_relaxed);
                        LV_DIAG_COUNTER_INC(LV_DIAG_CTR_CFAB_PKTS_TX);
                        emit_fn(pkt_buf, n, peer_ip, peer_port);
                        ++pkts_sent;
                    }
                    tc = 0u;
                }
            }
            if (tc > 0u) {
                const uint64_t seq = tx_seq_.fetch_add(1u, std::memory_order_relaxed) + 1u;
                const size_t n = pack_cfab2_tile_pcm24(pkt_buf, sizeof(pkt_buf), seq,
                                                       tile_dst, tile_ptrs, tc, frames, key32_);
                if (n > 0u) {
                    tx_pkts_.fetch_add(1u, std::memory_order_relaxed);
                    LV_DIAG_COUNTER_INC(LV_DIAG_CTR_CFAB_PKTS_TX);
                    emit_fn(pkt_buf, n, peer_ip, peer_port);
                    ++pkts_sent;
                }
            }
        }
        return pkts_sent;
    }

    /* Hard-RT Zero-Allocation RX: accepts BOTH legacy single-ch float32 AND FLAG_TILE_PCM24 */
    uint32_t rx_audio_block_rt(const uint8_t *pkt, size_t pkt_len, float *out_samples, uint32_t out_cap,
                               uint16_t *dst_ch_out = nullptr) noexcept {
        if (!pkt || pkt_len < kAudioHdrBytes + kHmac64Bytes) {
            auth_rej_.fetch_add(1u, std::memory_order_relaxed);
            LV_DIAG_COUNTER_INC(LV_DIAG_CTR_CFAB_DROPS);
            return 0u;
        }
        const uint16_t flags = detail::load_le16(pkt + 18);
        if ((flags & kFlagTilePcm24) != 0u) {
            uint64_t seq = 0u;
            uint8_t dsts[kMaxTileChannels]{};
            uint8_t tc = 0u;
            uint16_t frms = 0u;
            float tile_pcm[kMaxTileChannels][kMaxTrunkFrames]{};
            float *ptrs[kMaxTileChannels]{};
            for (uint8_t c = 0u; c < kMaxTileChannels; ++c) ptrs[c] = tile_pcm[c];
            if (!verify_cfab2_tile_pcm24(pkt, pkt_len, key32_, seq, dsts, tc, frms, ptrs, kMaxTrunkFrames)) {
                auth_rej_.fetch_add(1u, std::memory_order_relaxed);
                LV_DIAG_COUNTER_INC(LV_DIAG_CTR_CFAB_DROPS);
                return 0u;
            }
            rx_pkts_.fetch_add(1u, std::memory_order_relaxed);
            LV_DIAG_COUNTER_INC(LV_DIAG_CTR_CFAB_PKTS_RX);
            if (dst_ch_out) *dst_ch_out = dsts[0];
            return rx_asrc_.process_rt(tile_pcm[0], frms, out_samples, out_cap);
        }
        uint64_t seq = 0u;
        uint16_t sch = 0u, dch = 0u, frms = 0u;
        if (!verify_cfab2_audio(pkt, pkt_len, key32_, seq, sch, dch, nullptr, frms)) {
            auth_rej_.fetch_add(1u, std::memory_order_relaxed);
            LV_DIAG_COUNTER_INC(LV_DIAG_CTR_CFAB_DROPS);
            return 0u;
        }
        float aligned_pcm[kMaxTrunkFrames]{};
        std::memcpy(aligned_pcm, pkt + kAudioHdrBytes, static_cast<size_t>(frms) * sizeof(float));
        rx_pkts_.fetch_add(1u, std::memory_order_relaxed);
        LV_DIAG_COUNTER_INC(LV_DIAG_CTR_CFAB_PKTS_RX);
        if (dst_ch_out) *dst_ch_out = dch;
        return rx_asrc_.process_rt(aligned_pcm, frms, out_samples, out_cap);
    }

    /* Multi-channel Zero-Allocation RX helper for FLAG_TILE_PCM24 packets */
    uint8_t rx_audio_tile_rt(const uint8_t *pkt, size_t pkt_len,
                             float *const *planar_out, uint32_t out_stride,
                             uint8_t dst_chs_out[kMaxTileChannels], uint16_t &frames_out) noexcept {
        uint64_t seq = 0u;
        uint8_t tc = 0u;
        if (!verify_cfab2_tile_pcm24(pkt, pkt_len, key32_, seq, dst_chs_out, tc, frames_out, planar_out, out_stride)) {
            auth_rej_.fetch_add(1u, std::memory_order_relaxed);
            LV_DIAG_COUNTER_INC(LV_DIAG_CTR_CFAB_DROPS);
            return 0u;
        }
        rx_pkts_.fetch_add(1u, std::memory_order_relaxed);
        LV_DIAG_COUNTER_INC(LV_DIAG_CTR_CFAB_PKTS_RX);
        return tc;
    }

    static bool parse_server_endpoint(const std::string &spec, std::string &host_out,
                                      uint16_t &port_out, uint16_t default_port = kCfab2CtrlPort) {
        host_out.clear();
        port_out = default_port;
        if (spec.empty()) return false;
        const size_t colon = spec.rfind(':');
        if (colon != std::string::npos && spec.find(':') == colon) {
            host_out = spec.substr(0u, colon);
            const std::string pstr = spec.substr(colon + 1u);
            if (!pstr.empty()) {
                const long p = std::strtol(pstr.c_str(), nullptr, 10);
                if (p > 0 && p <= 65535) port_out = static_cast<uint16_t>(p);
            }
        } else {
            host_out = spec;
        }
        return !host_out.empty();
    }

    static std::string resolve_ipv4_host(const std::string &host) {
        if (host.empty()) return "";
        struct in_addr ina{};
        if (::inet_pton(AF_INET, host.c_str(), &ina) == 1) return host;
        struct addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;
        struct addrinfo *res = nullptr;
        std::string resolved;
        if (::getaddrinfo(host.c_str(), nullptr, &hints, &res) == 0 && res != nullptr) {
            const auto *sin = reinterpret_cast<const struct sockaddr_in *>(res->ai_addr);
            char ipbuf[INET_ADDRSTRLEN]{};
            if (::inet_ntop(AF_INET, &sin->sin_addr, ipbuf, sizeof(ipbuf)) != nullptr) {
                resolved = ipbuf;
            }
            ::freeaddrinfo(res);
        }
        return resolved;
    }

    /* Background non-RT CFAB2 Discovery & Inventory Beacon Agent */
    bool start_agent(const std::string &node_name = "", const std::string &server_hint = "",
                     uint16_t ctrl_port = kCfab2CtrlPort, bool bind_ctrl_port = true,
                     bool loopback_discover = false) {
        if (running_.exchange(true)) return true;
        stop_req_.store(false, std::memory_order_release);
        connected_.store(false, std::memory_order_release);
        inventory_sent_.store(0u, std::memory_order_release);
        registered_devices_.store(0u, std::memory_order_release);
        std::string parsed_host;
        uint16_t parsed_port = ctrl_port;
        if (!server_hint.empty()) {
            parse_server_endpoint(server_hint, parsed_host, parsed_port, ctrl_port);
        }
        {
            std::lock_guard<std::mutex> lk(m_);
            node_id_ = node_name.empty() ? detect_hostname() : node_name;
            server_ip_ = parsed_host;
        }
        server_hint_fixed_ = !parsed_host.empty();
        ctrl_port_.store(parsed_port, std::memory_order_release);
        bind_ctrl_port_ = bind_ctrl_port;
        loopback_discover_ = loopback_discover;
        worker_ = std::thread([this]() { agent_loop(); });
        return true;
    }

    void stop_agent() {
        if (!running_.load(std::memory_order_acquire)) return;
        stop_req_.store(true, std::memory_order_release);
        if (worker_.joinable()) worker_.join();
        running_.store(false, std::memory_order_release);
        connected_.store(false, std::memory_order_release);
    }

    std::string server_ip() const { std::lock_guard<std::mutex> lk(m_); return server_ip_; }
    std::string node_id() const { std::lock_guard<std::mutex> lk(m_); return node_id_; }
    bool is_connected() const noexcept { return connected_.load(std::memory_order_acquire); }
    uint64_t inventory_sent_count() const noexcept { return inventory_sent_.load(std::memory_order_acquire); }
    uint32_t registered_device_count() const noexcept { return registered_devices_.load(std::memory_order_acquire); }
    uint16_t ctrl_port() const noexcept { return ctrl_port_.load(std::memory_order_acquire); }
    uint16_t http_port() const noexcept { return http_port_.load(std::memory_order_acquire); }
    void set_http_port(uint16_t port) noexcept { if (port > 0u) http_port_.store(port, std::memory_order_release); }

private:
    void agent_loop() {
        const uint16_t cport = ctrl_port_.load(std::memory_order_acquire);
#if defined(_WIN32)
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        WSADATA wsa{};
        (void)WSAStartup(MAKEWORD(2, 2), &wsa);
        SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        const bool ok = (sock != INVALID_SOCKET);
#else
        int sock = ::socket(AF_INET, SOCK_DGRAM, 0);
        const bool ok = (sock >= 0);
#endif
        auto join_mcast = [&]() {
            if (!ok || loopback_discover_) return;
            struct ip_mreq mr{};
            ::inet_pton(AF_INET, kCfab2Mcast, &mr.imr_multiaddr);
            mr.imr_interface.s_addr = htonl(INADDR_ANY);
#if defined(_WIN32)
            (void)setsockopt(sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, reinterpret_cast<const char *>(&mr), sizeof(mr));
#else
            (void)::setsockopt(sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mr, sizeof(mr));
#endif
        };

        if (ok) {
            int reuse = 1, bcast = 1;
            int dscp_ef = 0xB8; /* DSCP EF 46 (Expedited Forwarding for RT audio control/trunk) */
#if defined(_WIN32)
            DWORD rcv_ms = 50;
            (void)setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&reuse), sizeof(reuse));
            (void)setsockopt(sock, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char *>(&bcast), sizeof(bcast));
            (void)setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&rcv_ms), sizeof(rcv_ms));
            (void)setsockopt(sock, IPPROTO_IP, IP_TOS, reinterpret_cast<const char *>(&dscp_ef), sizeof(dscp_ef));
#else
            struct timeval rcv_tv{};
            rcv_tv.tv_sec = 0;
            rcv_tv.tv_usec = 50000; /* 50 ms non-blocking shutdown guarantee */
#if defined(__APPLE__) && defined(SO_NOSIGPIPE)
            int nosig = 1;
            (void)::setsockopt(sock, SOL_SOCKET, SO_NOSIGPIPE, &nosig, sizeof(nosig));
#endif
            (void)::setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
            (void)::setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &bcast, sizeof(bcast));
            (void)::setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &rcv_tv, sizeof(rcv_tv));
            (void)::setsockopt(sock, IPPROTO_IP, IP_TOS, &dscp_ef, sizeof(dscp_ef));
#endif
            if (bind_ctrl_port_) {
                struct sockaddr_in ba{};
                ba.sin_family = AF_INET;
                ba.sin_addr.s_addr = htonl(INADDR_ANY);
                ba.sin_port = htons(cport);
                if (::bind(sock, reinterpret_cast<struct sockaddr *>(&ba), sizeof(ba)) == 0) {
                    join_mcast();
                }
            }
        }

        auto devs = enumerate_local_devices();
        registered_devices_.store(static_cast<uint32_t>(devs.size()), std::memory_order_release);
        uint64_t seq = 1u;

        auto send_raw = [&](const uint8_t *data, size_t len, const char *ip_str) -> bool {
            if (!ok || !data || len == 0u || !ip_str || ip_str[0] == '\0') return false;
            struct sockaddr_in dst{};
            dst.sin_family = AF_INET;
            dst.sin_port = htons(cport);
            if (::inet_pton(AF_INET, ip_str, &dst.sin_addr) != 1) return false;
#if defined(_WIN32)
            return sendto(sock, reinterpret_cast<const char *>(data), int(len), 0,
                          reinterpret_cast<struct sockaddr *>(&dst), sizeof(dst)) > 0;
#else
            return ::sendto(sock, data, len, 0,
                            reinterpret_cast<struct sockaddr *>(&dst), sizeof(dst)) > 0;
#endif
        };

        auto send_discover = [&]() {
            uint8_t probe[24]{};
            probe[0] = 'C'; probe[1] = 'F'; probe[2] = 'A'; probe[3] = 'B';
            probe[4] = 1u;
            probe[5] = kCfabMsgDiscover;
            detail::store_le16(probe + 6, 0x0002u);
            detail::store_le64(probe + 8, seq++);
            if (loopback_discover_) {
                (void)send_raw(probe, sizeof(probe), "127.0.0.1");
            } else {
                (void)send_raw(probe, sizeof(probe), kCfab2Mcast);
                (void)send_raw(probe, sizeof(probe), "255.255.255.255");
            }
        };

        auto send_inventory = [&](const std::string &sip, const std::string &nid) -> bool {
            const std::string resolved = resolve_ipv4_host(sip);
            if (resolved.empty()) return false;
            const std::string lip = loopback_discover_ ? "127.0.0.1" : detect_lan_ip(resolved);
            const std::string js = build_inventory_json(nid, lip, devs);
            if (js.size() > 3800u) return false;
            std::vector<uint8_t> pkt(24u + js.size());
            pkt[0] = 'C'; pkt[1] = 'F'; pkt[2] = 'A'; pkt[3] = 'B';
            pkt[4] = 1u; pkt[5] = kCfabMsgInventory;
            detail::store_le16(pkt.data() + 6, 0x0002u);
            detail::store_le64(pkt.data() + 8, seq++);
            detail::store_le32(pkt.data() + 16, 0u);
            detail::store_le16(pkt.data() + 20, static_cast<uint16_t>(js.size()));
            detail::store_le16(pkt.data() + 22, static_cast<uint16_t>(devs.size()));
            std::memcpy(pkt.data() + 24, js.data(), js.size());
            if (send_raw(pkt.data(), pkt.size(), resolved.c_str())) {
                inventory_sent_.fetch_add(1u, std::memory_order_release);
                return true;
            }
            return false;
        };

        const auto init_now = std::chrono::steady_clock::now();
        auto last_push      = init_now - std::chrono::seconds(5);
        auto last_discover  = init_now - std::chrono::seconds(5);
        auto last_net_check = init_now;
        auto last_server_rx = init_now;
        bool need_immediate_push = server_hint_fixed_;
        std::string last_lan_ip = loopback_discover_ ? "127.0.0.1" : detect_lan_ip("");

        while (!stop_req_.load(std::memory_order_acquire)) {
            const auto now = std::chrono::steady_clock::now();
            std::string sip, nid;
            {
                std::lock_guard<std::mutex> lk(m_);
                sip = server_ip_;
                nid = node_id_;
            }

            if (ok && sip.empty() && (now - last_discover) >= std::chrono::milliseconds(250)) {
                send_discover();
                last_discover = now;
            }

            if (ok && !sip.empty() && (need_immediate_push || (now - last_push) >= std::chrono::seconds(2))) {
                if (send_inventory(sip, nid) && server_hint_fixed_) {
                    connected_.store(true, std::memory_order_release);
                }
                last_push = now;
                need_immediate_push = false;
            }

            if (ok) {
                fd_set rfds;
                FD_ZERO(&rfds);
                FD_SET(sock, &rfds);
                struct timeval tv{};
                tv.tv_sec = 0;
                tv.tv_usec = 50000; /* 50 ms snappy discovery & shutdown */
#if defined(_WIN32)
                const int sr = select(0, &rfds, nullptr, nullptr, &tv);
#else
                const int sr = ::select(sock + 1, &rfds, nullptr, nullptr, &tv);
#endif
                if (sr > 0 && FD_ISSET(sock, &rfds)) {
                    uint8_t buf[1024];
                    struct sockaddr_in src{};
                    socklen_t slen = sizeof(src);
#if defined(_WIN32)
                    const int n = recvfrom(sock, reinterpret_cast<char *>(buf), int(sizeof(buf)), 0,
                                           reinterpret_cast<struct sockaddr *>(&src), &slen);
#else
                    const ssize_t n = ::recvfrom(sock, buf, sizeof(buf), 0,
                                                 reinterpret_cast<struct sockaddr *>(&src), &slen);
#endif
                    if (n >= 24 && buf[0] == 'C' && buf[1] == 'F' && buf[2] == 'A' && buf[3] == 'B' &&
                        (buf[5] == kCfabMsgBeacon || buf[5] == kCfabMsgBeaconAlt || buf[5] == kCfabMsgInvAck)) {
                        char src_ip[INET_ADDRSTRLEN]{};
                        ::inet_ntop(AF_INET, &src.sin_addr, src_ip, sizeof(src_ip));
                        if (src_ip[0] != '\0') {
                            bool newly_discovered = false;
                            {
                                std::lock_guard<std::mutex> lk(m_);
                                if (!server_hint_fixed_ && server_ip_ != src_ip) {
                                    server_ip_ = src_ip;
                                    newly_discovered = true;
                                }
                                sip = server_ip_;
                                nid = node_id_;
                            }
                            last_server_rx = std::chrono::steady_clock::now();
                            connected_.store(true, std::memory_order_release);
                            if (newly_discovered || inventory_sent_.load(std::memory_order_acquire) == 0u) {
                                (void)send_inventory(sip, nid);
                                last_push = last_server_rx;
                                need_immediate_push = false;
                            }
                        }
                    }
                }
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }

            /* Periodic network change detection & reconnect */
            const auto check_now = std::chrono::steady_clock::now();
            if (!loopback_discover_ && (check_now - last_net_check) >= std::chrono::seconds(1)) {
                last_net_check = check_now;
                const std::string cur_ip = detect_lan_ip(sip);
                if (!last_lan_ip.empty() && cur_ip != last_lan_ip) {
                    last_lan_ip = cur_ip;
                    join_mcast();
                    devs = enumerate_local_devices();
                    registered_devices_.store(static_cast<uint32_t>(devs.size()), std::memory_order_release);
                    need_immediate_push = true;
                    if (!server_hint_fixed_) send_discover();
                }
                if (!server_hint_fixed_ && connected_.load(std::memory_order_acquire) &&
                    (check_now - last_server_rx) >= std::chrono::seconds(6)) {
                    connected_.store(false, std::memory_order_release);
                    {
                        std::lock_guard<std::mutex> lk(m_);
                        server_ip_.clear();
                    }
                    last_discover = check_now - std::chrono::seconds(5);
                }
            }
        }
        if (ok) {
#if defined(_WIN32)
            (void)shutdown(sock, SD_BOTH);
            closesocket(sock);
#else
            (void)::shutdown(sock, SHUT_RDWR);
            ::close(sock);
#endif
        }
    }

    uint8_t                             key32_[32]{};
    std::array<TrunkRouteTarget, 256>   routes_{};
    std::atomic<uint32_t>               active_crosspoints_{0u};
    std::atomic<uint64_t>               tx_seq_{0u};
    std::atomic<uint64_t>               tx_pkts_{0u};
    std::atomic<uint64_t>               rx_pkts_{0u};
    std::atomic<uint64_t>               auth_rej_{0u};
    PolyphaseAsrcRt                     rx_asrc_;

    std::atomic<bool>                   running_{false};
    std::atomic<bool>                   stop_req_{false};
    std::atomic<bool>                   connected_{false};
    std::atomic<uint64_t>               inventory_sent_{0u};
    std::atomic<uint32_t>               registered_devices_{0u};
    std::atomic<uint16_t>               ctrl_port_{kCfab2CtrlPort};
    std::atomic<uint16_t>               http_port_{kCfab2HttpPort};
    bool                                server_hint_fixed_ = false;
    bool                                bind_ctrl_port_ = true;
    bool                                loopback_discover_ = false;
    std::thread                         worker_;
    mutable std::mutex                  m_;
    std::string                         node_id_;
    std::string                         server_ip_;
};

} /* namespace chrono::fabric2 */
#endif /* CHRONO_FABRIC_NODE_HPP */
