/*
 * BroadcastDAW v4.7.0 — Selective ISO Recorder, BWF bext Timecode & Virtual Soundcheck Implementation
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 */
#include "engine/iso_recorder.hpp"

#include <cstdio>
#include <ctime>

namespace daw::show {

IsoRecorderVsc::IsoRecorderVsc() {
    for (auto &c : vsc_ch_) c.store(false, std::memory_order_relaxed);
    for (uint32_t i = 0u; i < kMaxLocators; ++i) {
        locators_[i].name = "Locator " + std::to_string(i + 1u);
    }
}

BwfTimecodeInfo IsoRecorderVsc::current_bwf_timecode(uint32_t sample_rate) {
    BwfTimecodeInfo tc{};
    const std::time_t now = std::time(nullptr);
    std::tm lt{};
#if defined(_WIN32)
    localtime_s(&lt, &now);
#else
    localtime_r(&now, &lt);
#endif
    char d_buf[32]{};
    char t_buf[32]{};
    std::snprintf(d_buf, sizeof(d_buf), "%04d-%02d-%02d",
                  (lt.tm_year + 1900) % 10000, (lt.tm_mon + 1) % 100, lt.tm_mday % 100);
    std::snprintf(t_buf, sizeof(t_buf), "%02d:%02d:%02d",
                  lt.tm_hour % 100, lt.tm_min % 100, lt.tm_sec % 100);
    tc.origination_date = d_buf;
    tc.origination_time = t_buf;
    const uint64_t secs_since_midnight =
        static_cast<uint64_t>(lt.tm_hour) * 3600ull +
        static_cast<uint64_t>(lt.tm_min) * 60ull +
        static_cast<uint64_t>(lt.tm_sec);
    tc.time_reference_samples = secs_since_midnight * static_cast<uint64_t>(sample_rate > 0u ? sample_rate : 48000u);
    return tc;
}

std::vector<uint16_t> IsoRecorderVsc::build_track_map() const {
    std::vector<uint16_t> map;
    if (sel_.all_inputs_256) {
        map.reserve(256u);
        for (uint16_t c = 1u; c <= 256u; ++c) map.push_back(c);
    } else {
        for (uint32_t w = 0u; w < 4u; ++w) {
            const uint64_t m = sel_.iso_chan_mask[w];
            if (m == 0u) continue;
            for (uint32_t b = 0u; b < 64u; ++b) {
                if ((m & (1ull << b)) != 0u) {
                    map.push_back(static_cast<uint16_t>(w * 64u + b + 1u));
                }
            }
        }
    }
    for (uint8_t m = 0u; m < 8u; ++m) {
        if ((sel_.main_mask & (1u << m)) != 0u) {
            map.push_back(static_cast<uint16_t>(kIsoMapMainBase + m * 2u));
            map.push_back(static_cast<uint16_t>(kIsoMapMainBase + m * 2u + 1u));
        }
    }
    for (uint16_t s = 0u; s < 16u; ++s) {
        if ((sel_.sub_mask & (1u << s)) != 0u) {
            map.push_back(static_cast<uint16_t>(kIsoMapSubBase + s * 2u));
            map.push_back(static_cast<uint16_t>(kIsoMapSubBase + s * 2u + 1u));
        }
    }
    for (uint8_t mx = 0u; mx < 8u; ++mx) {
        if ((sel_.matrix_mask & (1u << mx)) != 0u) {
            map.push_back(static_cast<uint16_t>(kIsoMapMatrixBase + mx * 2u));
            map.push_back(static_cast<uint16_t>(kIsoMapMatrixBase + mx * 2u + 1u));
        }
    }
    return map;
}

bool IsoRecorderVsc::start_recording(const std::string &path, uint32_t sample_rate, uint16_t bits,
                                     uint64_t session_pos_samples, BwfTimecodeInfo *out_tc) {
    if (writer_.is_open() || path.empty()) return false;
    const auto map = build_track_map();
    if (map.empty()) return false;

    const BwfTimecodeInfo tc = current_bwf_timecode(sample_rate);
    if (out_tc != nullptr) *out_tc = tc;

    disk::PolyFormat fmt{};
    fmt.sample_rate = sample_rate;
    fmt.bits = (bits == 32u) ? 32u : 24u;
    fmt.map = map;
    fmt.bext.originator = tc.originator;
    fmt.bext.time_reference = tc.time_reference_samples;
    fmt.bext.description = "BroadcastDAW ISO (" + std::to_string(map.size()) + " ch) TOD " +
                           tc.origination_date + " " + tc.origination_time;

    if (!writer_.open(path, fmt, 64u << 10, 4ull << 20)) return false;
    last_path_ = path;

    if (sel_.set_locator1_to_rec_start) {
        set_locator(0u, session_pos_samples, "Rec Start (" + tc.origination_time + ")");
    }
    return true;
}

bool IsoRecorderVsc::write_interleaved(const int32_t *interleaved, uint32_t frames) {
    if (!writer_.is_open() || interleaved == nullptr || frames == 0u) return false;
    return writer_.write_frames(interleaved, frames);
}

bool IsoRecorderVsc::stop_recording() {
    if (!writer_.is_open()) return false;
    return writer_.close();
}

void IsoRecorderVsc::set_locator(uint32_t idx, uint64_t sample_pos, const std::string &name) {
    if (idx >= kMaxLocators) return;
    locators_[idx].sample_pos = sample_pos;
    locators_[idx].name = name.empty() ? ("Locator " + std::to_string(idx + 1u)) : name;
    locators_[idx].valid = true;
}

LocatorMarker IsoRecorderVsc::locator(uint32_t idx) const {
    return (idx < kMaxLocators) ? locators_[idx] : LocatorMarker{};
}

bool IsoRecorderVsc::open_vsc_file(const std::string &path) {
    if (on_air_.load(std::memory_order_acquire)) return false; /* ON AIR guard */
    return vsc_reader_.open(path);
}

bool IsoRecorderVsc::set_vsc_global(bool enable) noexcept {
    if (enable && on_air_.load(std::memory_order_acquire)) return false; /* Hard ON AIR block */
    vsc_global_.store(enable, std::memory_order_release);
    return true;
}

bool IsoRecorderVsc::set_vsc_channel(uint32_t ch, bool enable) noexcept {
    if (ch >= 256u) return false;
    if (enable && on_air_.load(std::memory_order_acquire)) return false; /* Hard ON AIR block */
    vsc_ch_[ch].store(enable, std::memory_order_release);
    return true;
}

bool IsoRecorderVsc::vsc_channel_active(uint32_t ch) const noexcept {
    if (ch >= 256u) return false;
    return vsc_global_.load(std::memory_order_acquire) || vsc_ch_[ch].load(std::memory_order_acquire);
}

uint32_t IsoRecorderVsc::read_vsc_block(int32_t *const *dst, uint32_t frames) {
    if (!vsc_reader_.is_open() || dst == nullptr || frames == 0u) return 0u;
    return vsc_reader_.read(dst, frames);
}

} /* namespace daw::show */
