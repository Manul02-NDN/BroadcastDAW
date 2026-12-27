/*
 * ChronoFX v1.1 (.cfx) Host Sandbox, Universal Plugin Shell (CfxShell),
 * Microsecond Watchdog + NaN/Inf 5 ms Auto-Bypass & Zero-Copy Cross-Track Bus
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 *
 * Strictly Hard-RT safe: 0 heap allocations in process_rt(), 0 mutexes, 0 RWX pages.
 */
#ifndef DAW_CFX_HOST_HPP
#define DAW_CFX_HOST_HPP

#include "cfx/cfx_abi.h"
#include "cfx/cfx_container.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace daw::cfx {

enum class CfxChannelRouting : uint8_t {
    Stereo  = 0,
    MidSide = 1,
    LeftOnly  = 2,
    RightOnly = 3,
    LCR     = 4,
    Surround51 = 5,
    Immersive714 = 6,
    AmbiX   = 7
};

struct CfxModRoute {
    bool     enabled    = false;
    uint8_t  source     = 0u; /* 0=Env1, 1=Env2, 2=LFO1, 3=LFO2 */
    uint32_t param_idx  = 0u;
    float    depth      = 0.0f; /* -1..+1 */
};

struct CfxScannedPlugin {
    std::string   cfx_path;
    std::string   name;
    uint32_t      category_flags = 0u;
    std::string   dsp_sha256_hex;
    bool          signature_valid = false;
};

/* Shared loaded .cfx capsule: ONE OS library handle + ONE read-only mmap ROM_ARENA for all N instances! */
class CfxLoadedPlugin {
public:
    CfxLoadedPlugin() = default;
    ~CfxLoadedPlugin() { unload(); }
    CfxLoadedPlugin(const CfxLoadedPlugin &) = delete;
    CfxLoadedPlugin &operator=(const CfxLoadedPlugin &) = delete;

    bool load_from_cfx(const std::string &cfx_path, const std::string &cache_dir,
                       std::string &err, const uint8_t *expected_pubkey_opt = nullptr);
    /* Direct in-process descriptor wrapper (e.g. for fault-injection unit tests) */
    bool attach_builtin_descriptor(const CfxDescriptorV1 *desc, const uint8_t *rom_ptr, uint64_t rom_size);
    void unload() noexcept;

    const CfxDescriptorV1 *descriptor() const noexcept { return desc_; }
    const uint8_t         *rom_arena() const noexcept { return rom_ptr_; }
    uint64_t               rom_arena_bytes() const noexcept { return rom_bytes_; }
    const std::string     &plugin_name() const noexcept { return name_; }
    const std::string     &manifest_json() const noexcept { return manifest_json_; }
    const std::string     &vector_ui_json() const noexcept { return vector_ui_json_; }

private:
    const CfxDescriptorV1 *desc_      = nullptr;
    void                  *lib_h_     = nullptr;
    CfxMappedRom           mapped_rom_;
    const uint8_t         *rom_ptr_   = nullptr;
    uint64_t               rom_bytes_ = 0u;
    std::string            name_;
    std::string            manifest_json_;
    std::string            vector_ui_json_;
};

/*
 * Universal ChronoFX Shell Instance:
 *   - Preallocated 64B-aligned persistent_state + scratch_arena + telemetry_out (0 RT allocations!)
 *   - Mid-Side / Stereo / Multi-ch routing, 2x Env + 2x LFO modulators, LUFS Auto-Gain Match,
 *     4x A/B/C/D morph slots, Undo/Redo, Macro/Expert view, Stage 0-smp / Natural / Mastering HQ,
 *     and Microsecond Watchdog + NaN/Inf 5 ms click-free Auto-Bypass!
 */
class CfxShellInstance {
public:
    CfxShellInstance() = default;
    ~CfxShellInstance() { destroy(); }
    CfxShellInstance(const CfxShellInstance &) = delete;
    CfxShellInstance &operator=(const CfxShellInstance &) = delete;

    bool create(const CfxLoadedPlugin &plugin, uint32_t sample_rate, uint32_t max_block_frames);
    void destroy() noexcept;
    void reset() noexcept;

    /* Parameters & A/B/C/D Morphing + Undo/Redo */
    uint32_t num_params() const noexcept { return static_cast<uint32_t>(params_.size()); }
    void  set_param(uint32_t idx, float val);
    void  set_param_rt(uint32_t idx, float val) noexcept {
        if (idx < params_.size()) params_[idx] = val;
    }
    float get_param(uint32_t idx) const noexcept;
    void  store_ab_slot(uint32_t slot0_3);
    void  recall_ab_slot(uint32_t slot0_3);
    void  morph_ab(uint32_t slot_a, uint32_t slot_b, float t01) noexcept; /* 0..1 RT-safe */
    bool  undo();
    bool  redo();

    /* Shell features */
    void set_quality_profile(CfxQualityProfile q) noexcept { quality_.store(static_cast<uint32_t>(q), std::memory_order_release); }
    CfxQualityProfile quality_profile() const noexcept { return static_cast<CfxQualityProfile>(quality_.load(std::memory_order_acquire)); }
    void set_routing(CfxChannelRouting r) noexcept { routing_ = r; }
    void set_wet_mix(float w) noexcept { wet_mix_ = w; }
    void set_lufs_auto_gain(bool on) noexcept { auto_gain_en_ = on; }
    void set_macro_view(bool macro) noexcept { macro_view_ = macro; }
    bool macro_view() const noexcept { return macro_view_; }
    void set_on_air(bool on) noexcept { on_air_.store(on, std::memory_order_release); }
    void set_mod_route(uint32_t idx0_7, const CfxModRoute &r) noexcept;
    void set_lfo_rate_hz(uint32_t lfo0_1, float hz) noexcept;

    /* Watchdog & Latency */
    bool     fault_bypass_latched() const noexcept { return fault_latched_.load(std::memory_order_acquire); }
    void     clear_fault_latch() noexcept { fault_latched_.store(false, std::memory_order_release); budget_overruns_ = 0u; }
    uint64_t last_process_ns() const noexcept { return last_ns_.load(std::memory_order_relaxed); }
    uint32_t current_latency_samples() const noexcept;
    const uint8_t *shared_rom_ptr() const noexcept { return plugin_ ? plugin_->rom_arena() : nullptr; }
    const float *telemetry_data() const noexcept { return telemetry_.data(); }
    uint32_t     telemetry_count() const noexcept { return static_cast<uint32_t>(telemetry_.size()); }

    /*
     * Hard-RT Zero-Allocation processing with Watchdog & NaN/Inf Shield:
     *   - Runs plugin process() inside 5 ms cosine-faded wet/dry + auto-bypass envelope.
     *   - Guaranteed 0 NaN/Inf on outputs[0..ch-1] even if plugin faults!
     */
    void process_rt(const float *const *in_ch, float *const *out_ch,
                    uint32_t num_ch, uint32_t frames,
                    uint32_t track_index = 0u,
                    const float *const *sidechain = nullptr,
                    CfxCrossTrackBus *bus = nullptr,
                    CfxUnisonPreampState *unison = nullptr,
                    const CfxGrooveContext *groove = nullptr,
                    const CfxMidiEvent *events = nullptr,
                    uint32_t num_events = 0u) noexcept;

private:
    const CfxLoadedPlugin *plugin_ = nullptr;
    CfxMemoryRequirements  req_{};
    uint32_t sr_ = 48000u;
    uint32_t max_blk_ = 512u;
    float    ramp_step_ = 1.0f / 240.0f;

    /* Preallocated 64B-aligned state + scratch + telemetry + wet/dry buffers */
    std::vector<uint8_t> raw_state_storage_;
    void                *state_ptr_ = nullptr;
    std::vector<uint8_t> scratch_;
    std::vector<float>   telemetry_;
    std::vector<float>   params_;
    std::vector<float>   mod_params_;
    std::array<std::vector<float>, 4> ab_slots_{};
    std::vector<std::vector<float>>   undo_stack_;
    std::vector<std::vector<float>>   redo_stack_;

    std::array<std::vector<float>, CFX_MAX_CHANNELS> dry_buf_;
    std::array<std::vector<float>, CFX_MAX_CHANNELS> work_in_;
    std::array<std::vector<float>, CFX_MAX_CHANNELS> work_out_;

    /* Shell modulators: 2x Env Follower + 2x LFO */
    float env_[2]{};
    float lfo_ph_[2]{};
    float lfo_hz_[2]{ 1.0f, 0.25f };
    std::array<CfxModRoute, 8> mod_routes_{};

    /* LUFS Auto-Gain Match & Watchdog */
    float in_rms_env_  = 0.0f;
    float out_rms_env_ = 0.0f;
    float auto_gain_   = 1.0f;
    float wet_mix_     = 1.0f;
    float bypass_env_  = 1.0f; /* 1.0 = active wet, 0.0 = bypassed dry (5 ms cosine) */
    bool  auto_gain_en_= false;
    bool  macro_view_  = false;
    CfxChannelRouting routing_ = CfxChannelRouting::Stereo;

    std::atomic<uint32_t> quality_{CFX_QUALITY_STAGE_TRACKING_0SMP};
    std::atomic<bool>     on_air_{false};
    std::atomic<bool>     fault_latched_{false};
    std::atomic<uint64_t> last_ns_{0u};
    uint32_t              budget_overruns_ = 0u;
};

/* Host manager: directory scanner, shared plugin cache & zero-copy Cross-Track Spectral Bus */
class CfxHost {
public:
    CfxHost();

    std::vector<CfxScannedPlugin> scan_directory(const std::string &plugins_dir) const;
    std::shared_ptr<CfxLoadedPlugin> load_plugin(const std::string &cfx_path, const std::string &cache_dir,
                                                 std::string &err);
    CfxCrossTrackBus &cross_track_bus() noexcept { return bus_; }
    const CfxCrossTrackBus &cross_track_bus() const noexcept { return bus_; }

    /* Publish 64-bin spectral envelope & short-term LUFS of track into zero-copy Cross-Track Bus (RT-safe) */
    void publish_track_spectrum_rt(uint32_t track_idx, const float *mono, uint32_t frames, uint32_t sr) noexcept;

private:
    CfxCrossTrackBus bus_{};
    std::unordered_map<std::string, std::shared_ptr<CfxLoadedPlugin>> loaded_cache_;
};

} /* namespace daw::cfx */
#endif /* DAW_CFX_HOST_HPP */
