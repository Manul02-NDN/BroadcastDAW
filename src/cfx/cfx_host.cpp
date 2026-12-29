/*
 * ChronoFX v1.1 (.cfx) Host Sandbox, Universal Plugin Shell & Watchdog Implementation
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_host.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <lanvid/fs_utf8.hpp>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace daw::cfx {

namespace fs = std::filesystem;

namespace {
constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
} /* namespace */

/* ===================== CfxLoadedPlugin ===================== */

bool CfxLoadedPlugin::load_from_cfx(const std::string &cfx_path, const std::string &cache_dir,
                                    std::string &err, const uint8_t *expected_pubkey_opt) {
    unload();
    const auto vr = verify_cfx_file(cfx_path, expected_pubkey_opt);
    if (!vr.ok) {
        err = vr.error;
        return false;
    }

    name_ = vr.header.plugin_name;

    /* Read MANIFEST & VECTOR_UI */
    std::vector<uint8_t> sec_buf;
    if (read_cfx_section(cfx_path, vr.header, CFX_SEC_MANIFEST, sec_buf, err)) {
        manifest_json_.assign(reinterpret_cast<const char *>(sec_buf.data()), sec_buf.size());
    }
    if (read_cfx_section(cfx_path, vr.header, CFX_SEC_VECTOR_UI, sec_buf, err)) {
        vector_ui_json_.assign(reinterpret_cast<const char *>(sec_buf.data()), sec_buf.size());
    }

    /* Map shared Read-Only ROM_ARENA directly from .cfx file (0 copies!) */
    const auto &rom_sec = vr.header.sections[CFX_SEC_ROM_ARENA];
    if (rom_sec.size > 0u) {
        if (!mapped_rom_.map_from_cfx(cfx_path, rom_sec.offset, rom_sec.size, err)) {
            unload();
            return false;
        }
        rom_ptr_ = mapped_rom_.data();
        rom_bytes_ = mapped_rom_.size();
    }

    /* Materialize verified DSP_SLICE into content-addressed cache & open via OS native loader (0 RWX pages!) */
    std::vector<uint8_t> dsp_bytes;
    if (!read_cfx_section(cfx_path, vr.header, CFX_SEC_DSP_SLICE, dsp_bytes, err) || dsp_bytes.empty()) {
        err = "Empty DSP_SLICE";
        unload();
        return false;
    }

    std::error_code ec;
    const fs::path cdir = cache_dir.empty() ? (fs::temp_directory_path() / "cfx_dsp_cache") : lanvid::fs::utf8_to_path(cache_dir);
    fs::create_directories(cdir, ec);
#if defined(_WIN32)
    const std::string ext = ".dll";
#elif defined(__APPLE__)
    const std::string ext = ".dylib";
#else
    const std::string ext = ".so";
#endif
    const fs::path slice_path = cdir / ("cfx_" + vr.dsp_sha256_hex.substr(0, 16) + ext);
    if (!fs::exists(slice_path, ec) || fs::file_size(slice_path, ec) != dsp_bytes.size()) {
        std::ofstream out(slice_path, std::ios::binary | std::ios::trunc);
        if (!out) { err = "Cannot write DSP_SLICE cache file"; unload(); return false; }
        out.write(reinterpret_cast<const char *>(dsp_bytes.data()), static_cast<std::streamsize>(dsp_bytes.size()));
        out.flush();
    }

    CfxGetDescriptorFn get_desc = nullptr;
#if defined(_WIN32)
    HMODULE hm = LoadLibraryW(slice_path.wstring().c_str());
    if (hm == nullptr) { err = "LoadLibraryW failed for DSP_SLICE"; unload(); return false; }
    lib_h_ = static_cast<void *>(hm);
    get_desc = reinterpret_cast<CfxGetDescriptorFn>(GetProcAddress(hm, "cfx_get_descriptor_v1"));
#else
    void *hm = dlopen(slice_path.string().c_str(), RTLD_NOW | RTLD_LOCAL);
    if (hm == nullptr) { err = std::string("dlopen failed: ") + (dlerror() ? dlerror() : ""); unload(); return false; }
    lib_h_ = hm;
    get_desc = reinterpret_cast<CfxGetDescriptorFn>(dlsym(hm, "cfx_get_descriptor_v1"));
#endif
    if (get_desc == nullptr) {
        err = "Missing cfx_get_descriptor_v1 symbol in DSP_SLICE";
        unload();
        return false;
    }
    desc_ = get_desc();
    if (desc_ == nullptr || desc_->abi_version != CFX_ABI_VERSION_1_1) {
        err = "Invalid or incompatible CfxDescriptorV1";
        unload();
        return false;
    }
    return true;
}

bool CfxLoadedPlugin::attach_builtin_descriptor(const CfxDescriptorV1 *desc, const uint8_t *rom_ptr, uint64_t rom_size) {
    unload();
    if (desc == nullptr || desc->abi_version != CFX_ABI_VERSION_1_1) return false;
    desc_ = desc;
    rom_ptr_ = rom_ptr;
    rom_bytes_ = rom_size;
    name_ = desc->name;
    return true;
}

void CfxLoadedPlugin::unload() noexcept {
    desc_ = nullptr;
    if (lib_h_ != nullptr) {
#if defined(_WIN32)
        FreeLibrary(static_cast<HMODULE>(lib_h_));
#else
        dlclose(lib_h_);
#endif
        lib_h_ = nullptr;
    }
    mapped_rom_.close();
    rom_ptr_ = nullptr;
    rom_bytes_ = 0u;
}

/* ===================== CfxShellInstance ===================== */

bool CfxShellInstance::create(const CfxLoadedPlugin &plugin, uint32_t sample_rate, uint32_t max_block_frames) {
    destroy();
    const CfxDescriptorV1 *d = plugin.descriptor();
    if (d == nullptr || d->get_memory_requirements == nullptr || d->init == nullptr || d->process == nullptr) {
        return false;
    }
    plugin_ = &plugin;
    sr_ = (sample_rate >= 8000u) ? sample_rate : 48000u;
    max_blk_ = (max_block_frames >= 16u) ? max_block_frames : 512u;
    ramp_step_ = 1.0f / std::max(1.0f, static_cast<float>(sr_) * 0.005f); /* 5 ms cosine */

    d->get_memory_requirements(sr_, &req_);
    const size_t state_sz = static_cast<size_t>(std::max<uint64_t>(req_.persistent_state_bytes, 64u));
    raw_state_storage_.assign(state_sz + 64u, 0u);
    const uintptr_t raw_addr = reinterpret_cast<uintptr_t>(raw_state_storage_.data());
    const uintptr_t aligned_addr = (raw_addr + 63u) & ~uintptr_t(63u);
    state_ptr_ = reinterpret_cast<void *>(aligned_addr);

    scratch_.assign(static_cast<size_t>(std::max<uint64_t>(req_.scratch_arena_bytes, 256u)), 0u);
    const size_t telem_f = static_cast<size_t>(std::max<uint64_t>(req_.telemetry_ring_bytes / sizeof(float), 128u));
    telemetry_.assign(telem_f, 0.0f);

    params_.assign(d->num_params, 0.0f);
    mod_params_.assign(d->num_params, 0.0f);
    for (auto &slot : ab_slots_) slot.assign(d->num_params, 0.0f);

    for (uint32_t c = 0u; c < CFX_MAX_CHANNELS; ++c) {
        dry_buf_[c].assign(max_blk_, 0.0f);
        work_in_[c].assign(max_blk_, 0.0f);
        work_out_[c].assign(max_blk_, 0.0f);
    }

    if (d->init(state_ptr_, sr_, plugin_->rom_arena(), plugin_->rom_arena_bytes()) != 0) {
        destroy();
        return false;
    }
    reset();
    return true;
}

void CfxShellInstance::destroy() noexcept {
    plugin_ = nullptr;
    state_ptr_ = nullptr;
    raw_state_storage_.clear();
}

void CfxShellInstance::reset() noexcept {
    if (plugin_ != nullptr && plugin_->descriptor() != nullptr && plugin_->descriptor()->reset != nullptr && state_ptr_ != nullptr) {
        plugin_->descriptor()->reset(state_ptr_);
    }
    env_[0] = env_[1] = 0.0f;
    lfo_ph_[0] = lfo_ph_[1] = 0.0f;
    in_rms_env_ = out_rms_env_ = 0.0f;
    auto_gain_ = 1.0f;
    bypass_env_ = 1.0f;
    budget_overruns_ = 0u;
    fault_latched_.store(false, std::memory_order_release);
}

void CfxShellInstance::set_param(uint32_t idx, float val) {
    if (idx >= params_.size()) return;
    if (undo_stack_.size() < 64u) undo_stack_.push_back(params_);
    redo_stack_.clear();
    params_[idx] = val;
}

float CfxShellInstance::get_param(uint32_t idx) const noexcept {
    return (idx < params_.size()) ? params_[idx] : 0.0f;
}

void CfxShellInstance::store_ab_slot(uint32_t slot0_3) {
    if (slot0_3 < 4u) ab_slots_[slot0_3] = params_;
}

void CfxShellInstance::recall_ab_slot(uint32_t slot0_3) {
    if (slot0_3 < 4u && ab_slots_[slot0_3].size() == params_.size()) {
        if (undo_stack_.size() < 64u) undo_stack_.push_back(params_);
        params_ = ab_slots_[slot0_3];
    }
}

void CfxShellInstance::morph_ab(uint32_t slot_a, uint32_t slot_b, float t01) noexcept {
    if (slot_a >= 4u || slot_b >= 4u) return;
    const float t = std::clamp(t01, 0.0f, 1.0f);
    const size_t n = params_.size();
    if (ab_slots_[slot_a].size() != n || ab_slots_[slot_b].size() != n) return;
    for (size_t i = 0u; i < n; ++i) {
        params_[i] = ab_slots_[slot_a][i] + (ab_slots_[slot_b][i] - ab_slots_[slot_a][i]) * t;
    }
}

bool CfxShellInstance::undo() {
    if (undo_stack_.empty()) return false;
    redo_stack_.push_back(params_);
    params_ = undo_stack_.back();
    undo_stack_.pop_back();
    return true;
}

bool CfxShellInstance::redo() {
    if (redo_stack_.empty()) return false;
    undo_stack_.push_back(params_);
    params_ = redo_stack_.back();
    redo_stack_.pop_back();
    return true;
}

void CfxShellInstance::set_mod_route(uint32_t idx0_7, const CfxModRoute &r) noexcept {
    if (idx0_7 < mod_routes_.size()) mod_routes_[idx0_7] = r;
}

void CfxShellInstance::set_lfo_rate_hz(uint32_t lfo0_1, float hz) noexcept {
    if (lfo0_1 < 2u) lfo_hz_[lfo0_1] = std::clamp(hz, 0.05f, 40.0f);
}

uint32_t CfxShellInstance::current_latency_samples() const noexcept {
    if (plugin_ == nullptr || plugin_->descriptor() == nullptr) return 0u;
    const uint32_t q = quality_.load(std::memory_order_acquire);
    if (plugin_->descriptor()->get_latency != nullptr && state_ptr_ != nullptr) {
        return plugin_->descriptor()->get_latency(state_ptr_, q);
    }
    return (q == CFX_QUALITY_MASTERING_HQ) ? req_.latency_mixing_samples : req_.latency_tracking_samples;
}

void CfxShellInstance::process_rt(const float *const *in_ch, float *const *out_ch,
                                  uint32_t num_ch, uint32_t frames,
                                  uint32_t track_index,
                                  const float *const *sidechain,
                                  CfxCrossTrackBus *bus,
                                  CfxUnisonPreampState *unison,
                                  const CfxGrooveContext *groove,
                                  const CfxMidiEvent *events,
                                  uint32_t num_events) noexcept {
    const uint32_t ch = std::min(num_ch, static_cast<uint32_t>(CFX_MAX_CHANNELS));
    const uint32_t n  = std::min(frames, max_blk_);
    if (ch == 0u || n == 0u || in_ch == nullptr || out_ch == nullptr) return;

    /* Copy dry & sanitize input against incoming NaN/Inf */
    double in_sq = 0.0;
    for (uint32_t c = 0u; c < ch; ++c) {
        for (uint32_t i = 0u; i < n; ++i) {
            const float v = (in_ch[c] != nullptr && std::isfinite(in_ch[c][i])) ? in_ch[c][i] : 0.0f;
            dry_buf_[c][i] = v;
            work_in_[c][i] = v;
            in_sq += static_cast<double>(v) * static_cast<double>(v);
        }
    }

    if (plugin_ == nullptr || plugin_->descriptor() == nullptr || state_ptr_ == nullptr) {
        for (uint32_t c = 0u; c < ch; ++c) {
            if (out_ch[c] != nullptr) std::memcpy(out_ch[c], dry_buf_[c].data(), n * sizeof(float));
        }
        return;
    }

    /* Mid-Side encoding when Shell routing == MidSide */
    if (routing_ == CfxChannelRouting::MidSide && ch >= 2u) {
        for (uint32_t i = 0u; i < n; ++i) {
            const float l = work_in_[0][i];
            const float r = work_in_[1][i];
            work_in_[0][i] = 0.70710678f * (l + r);
            work_in_[1][i] = 0.70710678f * (l - r);
        }
    }

    /* Update 2x Envelope Followers + 2x LFO modulators (0 allocations) */
    const float blk_rms = static_cast<float>(std::sqrt(in_sq / static_cast<double>(n * ch)));
    env_[0] += 0.25f * (blk_rms - env_[0]); /* fast transient follower */
    env_[1] += 0.05f * (blk_rms - env_[1]); /* smooth RMS follower */
    const float dt = static_cast<float>(n) / static_cast<float>(sr_);
    float mod_vals[4]{};
    mod_vals[0] = env_[0];
    mod_vals[1] = env_[1];
    for (uint32_t l = 0u; l < 2u; ++l) {
        lfo_ph_[l] += kTwoPi * lfo_hz_[l] * dt;
        if (lfo_ph_[l] >= kTwoPi) lfo_ph_[l] -= kTwoPi;
        mod_vals[2u + l] = std::sin(lfo_ph_[l]);
    }

    const size_t np = params_.size();
    for (size_t i = 0u; i < np; ++i) mod_params_[i] = params_[i];
    for (const auto &mr : mod_routes_) {
        if (mr.enabled && mr.param_idx < np) {
            mod_params_[mr.param_idx] += mod_vals[mr.source & 3u] * mr.depth;
        }
    }

    const float *in_ptrs[CFX_MAX_CHANNELS]{};
    float *out_ptrs[CFX_MAX_CHANNELS]{};
    for (uint32_t c = 0u; c < ch; ++c) {
        in_ptrs[c] = work_in_[c].data();
        out_ptrs[c] = work_out_[c].data();
    }

    CfxProcessContext ctx{};
    ctx.inputs              = in_ptrs;
    ctx.outputs             = out_ptrs;
    ctx.sidechain           = sidechain;
    ctx.num_channels        = ch;
    ctx.frames              = n;
    ctx.sample_rate         = sr_;
    ctx.quality_profile     = quality_.load(std::memory_order_acquire);
    ctx.track_index         = track_index;
    ctx.num_params          = static_cast<uint32_t>(np);
    ctx.param_values        = mod_params_.data();
    ctx.rom_arena           = plugin_->rom_arena();
    ctx.rom_arena_bytes     = plugin_->rom_arena_bytes();
    ctx.scratch_arena       = scratch_.data();
    ctx.scratch_arena_bytes = scratch_.size();
    ctx.telemetry_out       = telemetry_.data();
    ctx.telemetry_floats    = static_cast<uint32_t>(telemetry_.size());
    ctx.unison              = unison;
    ctx.groove              = groove;
    ctx.cross_track_bus     = bus;
    ctx.events              = events;
    ctx.num_events          = num_events;

    /* Run plugin inside Microsecond Watchdog */
    const auto t0 = std::chrono::steady_clock::now();
    plugin_->descriptor()->process(state_ptr_, &ctx);
    const auto t1 = std::chrono::steady_clock::now();
    const uint64_t ns = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
    last_ns_.store(ns, std::memory_order_relaxed);

    /* NaN/Inf Shield + ON AIR Budget Watchdog */
    bool bad_out = false;
    for (uint32_t c = 0u; c < ch && !bad_out; ++c) {
        for (uint32_t i = 0u; i < n; ++i) {
            if (!std::isfinite(work_out_[c][i]) || std::fabs(work_out_[c][i]) > 1e4f) {
                bad_out = true;
                break;
            }
        }
    }

    if (req_.max_budget_ns_per_64smp > 0u && on_air_.load(std::memory_order_acquire)) {
        const uint64_t allowed = (static_cast<uint64_t>(req_.max_budget_ns_per_64smp) * n) / 64u;
        if (ns > allowed * 4u) {
            if (++budget_overruns_ >= 8u) bad_out = true;
        } else {
            budget_overruns_ = 0u;
        }
    }

    if (bad_out) {
        fault_latched_.store(true, std::memory_order_release);
        for (uint32_t c = 0u; c < ch; ++c) {
            std::memcpy(work_out_[c].data(), dry_buf_[c].data(), n * sizeof(float));
        }
    } else if (routing_ == CfxChannelRouting::MidSide && ch >= 2u) {
        for (uint32_t i = 0u; i < n; ++i) {
            const float m = work_out_[0][i];
            const float s = work_out_[1][i];
            work_out_[0][i] = 0.70710678f * (m + s);
            work_out_[1][i] = 0.70710678f * (m - s);
        }
    }

    /* LUFS Auto-Gain Match */
    if (auto_gain_en_ && !bad_out) {
        double out_sq = 0.0;
        for (uint32_t c = 0u; c < ch; ++c) {
            for (uint32_t i = 0u; i < n; ++i) {
                out_sq += static_cast<double>(work_out_[c][i]) * static_cast<double>(work_out_[c][i]);
            }
        }
        const float out_rms = static_cast<float>(std::sqrt(out_sq / static_cast<double>(n * ch)));
        in_rms_env_  += 0.05f * (blk_rms - in_rms_env_);
        out_rms_env_ += 0.05f * (out_rms - out_rms_env_);
        if (out_rms_env_ > 1e-4f && in_rms_env_ > 1e-4f) {
            const float tgt = std::clamp(in_rms_env_ / out_rms_env_, 0.25f, 4.0f);
            auto_gain_ += 0.05f * (tgt - auto_gain_);
        }
    } else {
        auto_gain_ = 1.0f;
    }

    /* Click-free 5 ms equal-power cosine Auto-Bypass + Wet/Dry mix */
    const float tgt_bypass = fault_latched_.load(std::memory_order_acquire) ? 0.0f : 1.0f;
    const float wm = std::clamp(wet_mix_, 0.0f, 1.0f);
    for (uint32_t i = 0u; i < n; ++i) {
        if (bypass_env_ < tgt_bypass) bypass_env_ = std::min(tgt_bypass, bypass_env_ + ramp_step_);
        else if (bypass_env_ > tgt_bypass) bypass_env_ = std::max(tgt_bypass, bypass_env_ - ramp_step_);
        const float active_w = (0.5f - 0.5f * std::cos(kPi * bypass_env_)) * wm;
        const float dry_w = 1.0f - active_w;
        for (uint32_t c = 0u; c < ch; ++c) {
            if (out_ch[c] != nullptr) {
                out_ch[c][i] = dry_buf_[c][i] * dry_w + work_out_[c][i] * auto_gain_ * active_w;
            }
        }
    }
}

/* ===================== CfxHost ===================== */

CfxHost::CfxHost() {
    std::memset(&bus_, 0, sizeof(bus_));
    bus_.num_tracks = CFX_MAX_BUS_TRACKS;
    for (uint32_t t = 0u; t < CFX_MAX_BUS_TRACKS; ++t) bus_.track_lufs_short[t] = -70.0f;
}

std::vector<CfxScannedPlugin> CfxHost::scan_directory(const std::string &plugins_dir) const {
    std::vector<CfxScannedPlugin> out;
    std::error_code ec;
    if (!fs::exists(plugins_dir, ec)) return out;
    for (const auto &ent : fs::directory_iterator(plugins_dir, ec)) {
        if (!ent.is_regular_file()) continue;
        if (ent.path().extension() != ".cfx") continue;
        const auto vr = verify_cfx_file(ent.path().string());
        CfxScannedPlugin sp{};
        sp.cfx_path        = ent.path().string();
        sp.name            = vr.header.plugin_name;
        sp.category_flags  = vr.header.category_flags;
        sp.dsp_sha256_hex  = vr.dsp_sha256_hex;
        sp.signature_valid = vr.ok;
        out.push_back(sp);
    }
    return out;
}

std::shared_ptr<CfxLoadedPlugin> CfxHost::load_plugin(const std::string &cfx_path, const std::string &cache_dir,
                                                      std::string &err) {
    auto it = loaded_cache_.find(cfx_path);
    if (it != loaded_cache_.end()) return it->second;
    auto p = std::make_shared<CfxLoadedPlugin>();
    if (!p->load_from_cfx(cfx_path, cache_dir, err)) return nullptr;
    loaded_cache_[cfx_path] = p;
    return p;
}

void CfxHost::publish_track_spectrum_rt(uint32_t track_idx, const float *mono, uint32_t frames, uint32_t sr) noexcept {
    if (track_idx >= CFX_MAX_BUS_TRACKS || mono == nullptr || frames == 0u || sr == 0u) return;

    /* Zero-allocation 64-bin Goertzel log-spaced spectrum (25 Hz .. 16 kHz) + short-term LUFS */
    double sum_sq = 0.0;
    for (uint32_t i = 0u; i < frames; ++i) sum_sq += static_cast<double>(mono[i]) * static_cast<double>(mono[i]);
    const double rms = std::sqrt(sum_sq / static_cast<double>(frames));
    bus_.track_lufs_short[track_idx] = (rms > 1e-6) ? static_cast<float>(20.0 * std::log10(rms) - 0.691) : -70.0f;

    const float inv_n = 1.0f / static_cast<float>(frames);
    for (uint32_t b = 0u; b < CFX_SPECTRUM_BINS; ++b) {
        const float f_hz = 25.0f * std::pow(640.0f, static_cast<float>(b) / static_cast<float>(CFX_SPECTRUM_BINS - 1u));
        const float w = kTwoPi * f_hz / static_cast<float>(sr);
        const float coeff = 2.0f * std::cos(w);
        float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f;
        for (uint32_t i = 0u; i < frames; ++i) {
            s0 = mono[i] + coeff * s1 - s2;
            s2 = s1;
            s1 = s0;
        }
        const float mag2 = std::max(0.0f, s1 * s1 + s2 * s2 - coeff * s1 * s2) * inv_n * inv_n;
        const float mag = std::sqrt(mag2);
        bus_.track_spectrum_64[track_idx][b] = 0.6f * bus_.track_spectrum_64[track_idx][b] + 0.4f * mag;
    }
}

} /* namespace daw::cfx */
