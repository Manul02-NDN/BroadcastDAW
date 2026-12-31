/*
 * ChronoFX Studio Rack v1.0 — Implementation of 8-Slot Live & Studio Rack Engine + Visual UI
 * 100% Sovereign MIT C++20. Zero third-party SDKs. Strictly Hard-RT safe (rt_alloc == 0).
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "chronofx_rack_engine.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <lanvid/fs_utf8.hpp>

namespace daw::rack {

namespace {

constexpr float kPi = 3.14159265358979323846f;

inline float db_to_lin(float db) noexcept {
    return std::pow(10.0f, db * 0.05f);
}

inline float sanitize_sample(float x) noexcept {
    return std::isfinite(x) ? x : 0.0f;
}

inline float soft_brickwall(float x, float ceiling = 0.966f) noexcept {
    const float ax = std::fabs(x);
    if (ax <= ceiling) return x;
    return std::copysign(ceiling, x);
}

bool rects_overlap(const daw::ui::Rect &a, const daw::ui::Rect &b) noexcept {
    constexpr float kEps = 0.5f;
    return (a.x + kEps < b.x + b.w) && (b.x + kEps < a.x + a.w) &&
           (a.y + kEps < b.y + b.h) && (b.y + kEps < a.y + a.h);
}

uint64_t fnv1a_mix(uint64_t h, uint64_t v) noexcept {
    h ^= v;
    h *= 1099511628211ull;
    return h;
}

} /* namespace */

/* ============================================================================
 * RamRiffLooper (60 seconds preallocated stereo RAM buffer, rt_alloc == 0)
 * ========================================================================== */
void RamRiffLooper::allocate(uint32_t sample_rate, uint32_t max_seconds) {
    const uint32_t sr = (sample_rate >= 8000u && sample_rate <= 192000u) ? sample_rate : 48000u;
    const uint32_t secs = std::clamp(max_seconds, 1u, 120u);
    cap_frames_ = sr * secs;
    buf_l_.assign(cap_frames_, 0.0f);
    buf_r_.assign(cap_frames_, 0.0f);
    loop_frames_.store(0u, std::memory_order_release);
    pos_.store(0u, std::memory_order_release);
    state_.store(LooperState::Stopped, std::memory_order_release);
}

void RamRiffLooper::set_state(LooperState st) noexcept {
    const LooperState prev = state_.load(std::memory_order_acquire);
    if (st == LooperState::Recording) {
        pos_.store(0u, std::memory_order_release);
        loop_frames_.store(0u, std::memory_order_release);
    } else if (prev == LooperState::Recording && (st == LooperState::Playing || st == LooperState::Overdub)) {
        const uint32_t rec = pos_.load(std::memory_order_acquire);
        if (rec > 0u) {
            loop_frames_.store(rec, std::memory_order_release);
            pos_.store(0u, std::memory_order_release);
        } else {
            st = LooperState::Stopped;
        }
    }
    state_.store(st, std::memory_order_release);
}

void RamRiffLooper::clear() noexcept {
    state_.store(LooperState::Stopped, std::memory_order_release);
    loop_frames_.store(0u, std::memory_order_release);
    pos_.store(0u, std::memory_order_release);
}

void RamRiffLooper::process_rt(float *l, float *r, uint32_t frames) noexcept {
    const LooperState st = state_.load(std::memory_order_acquire);
    if (st == LooperState::Stopped || cap_frames_ == 0u || !l || !r) return;

    uint32_t p = pos_.load(std::memory_order_relaxed);
    uint32_t len = loop_frames_.load(std::memory_order_relaxed);

    if (st == LooperState::Recording) {
        for (uint32_t i = 0u; i < frames; ++i) {
            if (p < cap_frames_) {
                buf_l_[p] = l[i];
                buf_r_[p] = r[i];
                ++p;
            } else {
                loop_frames_.store(cap_frames_, std::memory_order_release);
                p = 0u;
                state_.store(LooperState::Playing, std::memory_order_release);
                break;
            }
        }
        pos_.store(p, std::memory_order_release);
        loop_frames_.store(p, std::memory_order_release);
    } else if (st == LooperState::Playing) {
        if (len == 0u) return;
        for (uint32_t i = 0u; i < frames; ++i) {
            if (p >= len) p = 0u;
            l[i] += buf_l_[p];
            r[i] += buf_r_[p];
            ++p;
        }
        pos_.store(p, std::memory_order_release);
    } else if (st == LooperState::Overdub) {
        if (len == 0u) return;
        for (uint32_t i = 0u; i < frames; ++i) {
            if (p >= len) p = 0u;
            buf_l_[p] = std::clamp(buf_l_[p] + l[i], -2.0f, 2.0f);
            buf_r_[p] = std::clamp(buf_r_[p] + r[i], -2.0f, 2.0f);
            l[i] = buf_l_[p];
            r[i] = buf_r_[p];
            ++p;
        }
        pos_.store(p, std::memory_order_release);
    }
}

/* ============================================================================
 * ChromaticTuner (zero-crossing detector, rt_alloc == 0)
 * ========================================================================== */
void ChromaticTuner::process_rt(const float *mono, uint32_t frames, uint32_t sample_rate) noexcept {
    if (!mono || frames == 0u || sample_rate == 0u) return;
    float energy = 0.0f;
    for (uint32_t i = 0u; i < frames; ++i) {
        const float s = mono[i];
        energy += s * s;
        ++samples_since_zc;
        if (prev_sample <= 0.0f && s > 0.0f && samples_since_zc >= 20u && samples_since_zc <= 1200u) {
            smoothed_period = smoothed_period * 0.85f + static_cast<float>(samples_since_zc) * 0.15f;
            samples_since_zc = 0u;
        }
        prev_sample = s;
    }
    const float rms = std::sqrt(energy / static_cast<float>(frames));
    signal_valid = (rms > 0.003f);
    if (signal_valid && smoothed_period > 10.0f) {
        freq_hz = static_cast<float>(sample_rate) / smoothed_period;
        const float note_f = 69.0f + 12.0f * std::log2(std::max(freq_hz, 20.0f) / 440.0f);
        midi_note = static_cast<int>(std::lround(note_f));
        cents = (note_f - static_cast<float>(midi_note)) * 100.0f;
    }
}

const char *ChromaticTuner::note_name() const noexcept {
    static constexpr const char *kNotes[12] = {
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
    };
    const int idx = ((midi_note % 12) + 12) % 12;
    return kNotes[idx];
}

/* ============================================================================
 * ChronoFxRackEngine
 * ========================================================================== */
ChronoFxRackEngine::ChronoFxRackEngine() {
    load_factory_rigs();
}

ChronoFxRackEngine::~ChronoFxRackEngine() {
    stop_audio_device();
}

bool ChronoFxRackEngine::open_audio_device(const std::string &device_name, uint32_t sample_rate, uint32_t block, std::string &err, bool strict_asio) {
    stop_audio_device();
    daw::io::DeviceConfig cfg{};
    cfg.name        = device_name;
    cfg.sample_rate = sample_rate > 0u ? sample_rate : sr_;
    cfg.block       = block > 0u ? block : 256u;
    cfg.strict_asio = strict_asio;
    auto cb = [this](const int32_t *const *in, uint32_t in_ch, int32_t *const *out, uint32_t out_ch, uint32_t n, int64_t) {
        const uint32_t frames = (n <= kRackMaxBlock) ? n : kRackMaxBlock;
        for (uint32_t i = 0u; i < frames; ++i) {
            dev_in_l_[i] = (in && in_ch > 0u && in[0]) ? daw::s24_to_f(in[0][i]) : 0.0f;
            dev_in_r_[i] = (in && in_ch > 1u && in[1]) ? daw::s24_to_f(in[1][i]) : dev_in_l_[i];
        }
        process_rt(dev_in_l_.data(), dev_in_r_.data(), dev_out_l_.data(), dev_out_r_.data(), frames);
        if (out && out_ch > 0u) {
            for (uint32_t i = 0u; i < frames; ++i) {
                if (out[0]) out[0][i] = daw::f_to_s24(dev_out_l_[i]);
                if (out_ch > 1u && out[1]) out[1][i] = daw::f_to_s24(dev_out_r_[i]);
            }
        }
    };
    if (!audio_dev_.open(cfg, std::move(cb), err)) return false;
    if (!audio_dev_.start(err)) {
        audio_dev_.close();
        return false;
    }
    return true;
}

bool ChronoFxRackEngine::open_split_audio_devices(const daw::io::EndpointConfig &input_ep,
                                                  const daw::io::EndpointConfig &output_ep,
                                                  uint32_t sample_rate, uint32_t block,
                                                  std::string &err, bool strict_asio) {
    stop_audio_device();
    daw::io::DeviceConfig cfg{};
    cfg.input               = input_ep;
    cfg.output              = output_ep;
    cfg.use_split_endpoints = true;
    cfg.sample_rate         = sample_rate > 0u ? sample_rate : sr_;
    cfg.block               = block > 0u ? block : 256u;
    cfg.strict_asio         = strict_asio;
    auto cb = [this](const int32_t *const *in, uint32_t in_ch, int32_t *const *out, uint32_t out_ch, uint32_t n, int64_t) {
        const uint32_t frames = (n <= kRackMaxBlock) ? n : kRackMaxBlock;
        for (uint32_t i = 0u; i < frames; ++i) {
            dev_in_l_[i] = (in && in_ch > 0u && in[0]) ? daw::s24_to_f(in[0][i]) : 0.0f;
            dev_in_r_[i] = (in && in_ch > 1u && in[1]) ? daw::s24_to_f(in[1][i]) : dev_in_l_[i];
        }
        process_rt(dev_in_l_.data(), dev_in_r_.data(), dev_out_l_.data(), dev_out_r_.data(), frames);
        const bool mute_lb = audio_dev_.is_loopback_same_as_output();
        if (out && out_ch > 0u) {
            for (uint32_t i = 0u; i < frames; ++i) {
                if (out[0]) out[0][i] = mute_lb ? 0 : daw::f_to_s24(dev_out_l_[i]);
                if (out_ch > 1u && out[1]) out[1][i] = mute_lb ? 0 : daw::f_to_s24(dev_out_r_[i]);
            }
        }
    };
    if (!audio_dev_.open(cfg, std::move(cb), err)) return false;
    if (!audio_dev_.start(err)) {
        audio_dev_.close();
        return false;
    }
    return true;
}

void ChronoFxRackEngine::stop_audio_device() {
    audio_dev_.stop();
    audio_dev_.close();
}

bool ChronoFxRackEngine::open_asio_control_panel() {
    return audio_dev_.open_control_panel();
}

bool ChronoFxRackEngine::audio_device_running() const {
    return audio_dev_.running();
}

std::string ChronoFxRackEngine::audio_device_describe() const {
    return audio_dev_.describe();
}

bool ChronoFxRackEngine::init(uint32_t sample_rate, uint32_t max_block_frames, const std::string &plugins_dir) {
    sr_ = (sample_rate >= 44100u && sample_rate <= 192000u) ? sample_rate : 48000u;
    max_blk_ = std::clamp(max_block_frames, 32u, kRackMaxBlock);
    plugins_dir_ = plugins_dir;
    xfade_total_ = std::max(1u, sr_ / 200u); /* 5 ms cosine crossfade (240 samples @ 48 kHz) */
    xfade_rem_ = 0u;
    looper_.allocate(sr_, 60u);
    load_factory_rigs();
    return recall_scene(0u);
}

void ChronoFxRackEngine::load_factory_rigs() {
    for (uint32_t i = 0u; i < kRackNumScenes; ++i) {
        scenes_[i] = RackRigScene{};
        scenes_[i].name = "Scene " + std::to_string(i + 1u);
        scenes_[i].topology = RackTopology::Serial;
        scenes_[i].parallel_blend = 0.5f;
        scenes_[i].slot_mix.fill(1.0f);
        scenes_[i].slot_bypass.fill(false);
    }

    /* Factory Rig 0: Lead Guitar StageRig */
    {
        auto &s = scenes_[0];
        s.name = "Lead Guitar StageRig";
        s.topology = RackTopology::Serial;
        s.slot_plugins[0] = "StageGate-DeBleed";
        s.slot_plugins[1] = "AmpForge-StageRigCapture";
        s.slot_plugins[2] = "Dimension-Chorus2290";
        s.slot_plugins[3] = "EchoMaster30-Groove";
        s.slot_plugins[4] = "VintageSpace-70s80sNow";
        s.slot_plugins[5] = "TruePeak-MaximizerIRC5";
    }
    /* Factory Rig 1: Modern Broadcast Vocal */
    {
        auto &s = scenes_[1];
        s.name = "Modern Broadcast Vocal";
        s.topology = RackTopology::Serial;
        s.slot_plugins[0] = "VoicePure-RXLive";
        s.slot_plugins[1] = "ChronoQ-24";
        s.slot_plugins[2] = "SplitEsser-BreathControl";
        s.slot_plugins[3] = "CompFET-76RevSuite";
        s.slot_plugins[4] = "CompOpto-2ADual";
        s.slot_plugins[5] = "TruePeak-MaximizerIRC5";
    }
    /* Factory Rig 2: Concert Grand & B3 Stack */
    {
        auto &s = scenes_[2];
        s.name = "Concert Grand & B3 Stack";
        s.topology = RackTopology::ParallelAB;
        s.parallel_blend = 0.45f;
        s.slot_plugins[0] = "ChronoKeys-GrandEPB3";
        s.slot_plugins[1] = "UnisonStrip-British73-SSL";
        s.slot_plugins[4] = "RhythmMod-Rack";
        s.slot_plugins[5] = "CapitolChambers-TrueRoom";
        s.slot_plugins[6] = "TruePeak-MaximizerIRC5";
    }
    /* Factory Rig 3: Mastering & Stream Audit Chain */
    {
        auto &s = scenes_[3];
        s.name = "Mastering & Stream Audit Chain";
        s.topology = RackTopology::MidSide;
        s.slot_plugins[0] = "PassiveTube-MasteringEQ";
        s.slot_plugins[1] = "VariMu-TubeMaster670";
        s.slot_plugins[2] = "MasterOzone-StabilizerSuite";
        s.slot_plugins[4] = "StereoField-MonoSafe";
        s.slot_plugins[5] = "R128-CodecTonalAudit";
        s.slot_plugins[6] = "TruePeak-MaximizerIRC5";
    }
    /* Factory Rig 4: Podcast 4-Mic Dugan Rack */
    {
        auto &s = scenes_[4];
        s.name = "Podcast 4-Mic Dugan Rack";
        s.topology = RackTopology::Serial;
        s.slot_plugins[0] = "VoicePure-RXLive";
        s.slot_plugins[1] = "Plosive-RustleGuard";
        s.slot_plugins[2] = "ChronoQ-24";
        s.slot_plugins[3] = "Automix64-DuganPro";
        s.slot_plugins[4] = "BroadcastRider-AGC";
        s.slot_plugins[5] = "TruePeak-MaximizerIRC5";
    }

    for (uint32_t i = 0u; i < kRackNumScenes; ++i) {
        rt_scene_bypass_[i] = scenes_[i].slot_bypass;
        rt_scene_mix_[i]    = scenes_[i].slot_mix;
        rt_scene_topo_[i]   = scenes_[i].topology;
    }
}

bool ChronoFxRackEngine::load_slot_plugin(uint32_t slot_idx, const std::string &plugin_name) {
    if (slot_idx >= kRackNumSlots) return false;
    auto &sl = slots_[slot_idx];
    if (plugin_name.empty()) {
        clear_slot(slot_idx);
        return true;
    }

    std::shared_ptr<daw::cfx::CfxLoadedPlugin> loaded;
    if (!plugins_dir_.empty()) {
        std::error_code ec;
        const std::filesystem::path p = lanvid::fs::utf8_to_path(plugins_dir_) / lanvid::fs::utf8_to_path(plugin_name + ".cfx");
        if (std::filesystem::exists(p, ec)) {
            std::string err;
            const std::string cache_dir_utf8 = lanvid::fs::user_appdata_dir("LanVid/BroadcastDAW/rack_cache");
            loaded = host_.load_plugin(lanvid::fs::path_to_utf8(p), cache_dir_utf8, err);
        }
    }

    /* Fallback to sovereign built-in 50/50 MIT kernel registry if .cfx capsule not on disk */
    if (!loaded) {
        static const ::chrono::cfx::CfxBuiltinStageRegistry kReg;
        const CfxDescriptorV1 *desc = kReg.lookup_by_name(plugin_name.c_str());
        if (!desc) {
            /* Match prefix alias if short name differs slightly */
            for (uint32_t i = 0u; i < ::chrono::cfx::CfxBuiltinStageRegistry::count(); ++i) {
                const CfxDescriptorV1 *cand = kReg.lookup_by_index(i);
                if (cand && std::strncmp(cand->name, plugin_name.c_str(), 8u) == 0) {
                    desc = cand;
                    break;
                }
            }
        }
        if (!desc) desc = kReg.lookup_by_index(0u);
        if (desc) {
            auto builtin = std::make_shared<daw::cfx::CfxLoadedPlugin>();
            builtin->attach_builtin_descriptor(desc, nullptr, 0u);
            loaded = std::move(builtin);
        }
    }
    if (!loaded) return false;

    auto inst = std::make_unique<daw::cfx::CfxShellInstance>();
    if (!inst->create(*loaded, sr_, max_blk_)) return false;
    inst->set_quality_profile(CFX_QUALITY_STAGE_TRACKING_0SMP);
    inst->set_wet_mix(sl.wet_mix);

    sl.plugin_name = plugin_name;
    sl.loaded      = std::move(loaded);
    sl.instance    = std::move(inst);
    sl.enabled     = true;
    return true;
}

void ChronoFxRackEngine::clear_slot(uint32_t slot_idx) {
    if (slot_idx >= kRackNumSlots) return;
    auto &sl = slots_[slot_idx];
    sl.enabled = false;
    sl.plugin_name.clear();
    sl.instance.reset();
    sl.loaded.reset();
    sl.last_us = 0.0;
}

bool ChronoFxRackEngine::move_slot(uint32_t from_idx, uint32_t to_idx) {
    if (from_idx >= kRackNumSlots || to_idx >= kRackNumSlots) return false;
    if (from_idx == to_idx) return true;
    RackSlotState moving = std::move(slots_[from_idx]);
    if (from_idx < to_idx) {
        for (uint32_t i = from_idx; i < to_idx; ++i) {
            slots_[i] = std::move(slots_[i + 1u]);
        }
    } else {
        for (uint32_t i = from_idx; i > to_idx; --i) {
            slots_[i] = std::move(slots_[i - 1u]);
        }
    }
    slots_[to_idx] = std::move(moving);
    return true;
}

void ChronoFxRackEngine::set_slot_bypass(uint32_t slot_idx, bool bypass) noexcept {
    if (slot_idx < kRackNumSlots) slots_[slot_idx].bypassed = bypass;
}

void ChronoFxRackEngine::set_slot_solo(uint32_t slot_idx, bool solo) noexcept {
    if (slot_idx < kRackNumSlots) slots_[slot_idx].solo = solo;
}

void ChronoFxRackEngine::set_slot_mix(uint32_t slot_idx, float mix01) noexcept {
    if (slot_idx >= kRackNumSlots) return;
    const float m = std::clamp(mix01, 0.0f, 1.0f);
    slots_[slot_idx].wet_mix = m;
    if (slots_[slot_idx].instance) slots_[slot_idx].instance->set_wet_mix(m);
}

void ChronoFxRackEngine::set_slot_placement(uint32_t slot_idx, CfxDspPlacement p) noexcept {
    if (slot_idx < kRackNumSlots) slots_[slot_idx].placement = p;
}

void ChronoFxRackEngine::tap_tempo(double now_sec) noexcept {
    if (last_tap_sec_ > 0.0) {
        const double dt = now_sec - last_tap_sec_;
        if (dt >= 0.20 && dt <= 2.00) {
            bpm_.store(static_cast<float>(60.0 / dt), std::memory_order_release);
        }
    }
    last_tap_sec_ = now_sec;
}

bool ChronoFxRackEngine::recall_scene(uint32_t scene_idx) {
    if (scene_idx >= kRackNumScenes) return false;
    const auto &sc = scenes_[scene_idx];
    topology_.store(sc.topology, std::memory_order_release);
    parallel_blend_.store(sc.parallel_blend, std::memory_order_release);
    input_trim_db_.store(sc.input_trim_db, std::memory_order_release);
    input_gate_db_.store(sc.input_gate_db, std::memory_order_release);
    safety_guard_.store(sc.safety_guard_on, std::memory_order_release);

    for (uint32_t i = 0u; i < kRackNumSlots; ++i) {
        slots_[i].bypassed = sc.slot_bypass[i];
        slots_[i].wet_mix  = sc.slot_mix[i];
        if (sc.slot_plugins[i].empty()) {
            clear_slot(i);
        } else {
            load_slot_plugin(i, sc.slot_plugins[i]);
        }
    }
    active_scene_.store(scene_idx, std::memory_order_release);
    xfade_rem_ = xfade_total_;
    return true;
}

void ChronoFxRackEngine::store_scene(uint32_t scene_idx, const std::string &name) {
    if (scene_idx >= kRackNumScenes) return;
    auto &sc = scenes_[scene_idx];
    if (!name.empty()) sc.name = name;
    sc.topology        = topology_.load(std::memory_order_acquire);
    sc.parallel_blend  = parallel_blend_.load(std::memory_order_acquire);
    sc.input_trim_db   = input_trim_db_.load(std::memory_order_acquire);
    sc.input_gate_db   = input_gate_db_.load(std::memory_order_acquire);
    sc.safety_guard_on = safety_guard_.load(std::memory_order_acquire);
    for (uint32_t i = 0u; i < kRackNumSlots; ++i) {
        sc.slot_plugins[i] = slots_[i].enabled ? slots_[i].plugin_name : "";
        sc.slot_bypass[i]  = slots_[i].bypassed;
        sc.slot_mix[i]     = slots_[i].wet_mix;
    }
    rt_scene_bypass_[scene_idx] = sc.slot_bypass;
    rt_scene_mix_[scene_idx]    = sc.slot_mix;
    rt_scene_topo_[scene_idx]   = sc.topology;
}

bool ChronoFxRackEngine::save_rig_file(const std::string &path) const {
    std::ofstream ofs = lanvid::fs::open_ofstream_utf8(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    ofs << "CFXRIG1\n";
    ofs << "active_scene=" << active_scene_.load() << "\n";
    for (uint32_t s = 0u; s < kRackNumScenes; ++s) {
        const auto &sc = scenes_[s];
        ofs << "[scene." << s << "]\n";
        ofs << "name=" << sc.name << "\n";
        ofs << "topology=" << static_cast<int>(sc.topology) << "\n";
        ofs << "blend=" << sc.parallel_blend << "\n";
        for (uint32_t k = 0u; k < kRackNumSlots; ++k) {
            ofs << "slot" << k << "=" << sc.slot_plugins[k] << "|"
                << (sc.slot_bypass[k] ? 1 : 0) << "|" << sc.slot_mix[k] << "\n";
        }
    }
    return ofs.good();
}

bool ChronoFxRackEngine::load_rig_file(const std::string &path) {
    std::ifstream ifs = lanvid::fs::open_ifstream_utf8(path);
    if (!ifs) return false;
    std::string line;
    if (!std::getline(ifs, line) || line.rfind("CFXRIG1", 0) != 0) return false;
    int cur = -1;
    uint32_t target_scene = 0u;
    while (std::getline(ifs, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("active_scene=", 0) == 0) {
            target_scene = static_cast<uint32_t>(std::strtoul(line.c_str() + 13, nullptr, 10));
        } else if (line.rfind("[scene.", 0) == 0) {
            cur = std::atoi(line.c_str() + 7);
        } else if (cur >= 0 && cur < static_cast<int>(kRackNumScenes)) {
            auto &sc = scenes_[static_cast<size_t>(cur)];
            if (line.rfind("name=", 0) == 0) sc.name = line.substr(5);
            else if (line.rfind("topology=", 0) == 0) sc.topology = static_cast<RackTopology>(std::atoi(line.c_str() + 9));
            else if (line.rfind("blend=", 0) == 0) sc.parallel_blend = std::strtof(line.c_str() + 6, nullptr);
            else if (line.rfind("slot", 0) == 0 && line.size() > 6 && line[5] == '=') {
                const int k = line[4] - '0';
                if (k >= 0 && k < static_cast<int>(kRackNumSlots)) {
                    const std::string val = line.substr(6);
                    const size_t p1 = val.find('|');
                    const size_t p2 = (p1 != std::string::npos) ? val.find('|', p1 + 1) : std::string::npos;
                    if (p1 != std::string::npos && p2 != std::string::npos) {
                        sc.slot_plugins[static_cast<size_t>(k)] = val.substr(0, p1);
                        sc.slot_bypass[static_cast<size_t>(k)]  = (val[p1 + 1] == '1');
                        sc.slot_mix[static_cast<size_t>(k)]     = std::strtof(val.c_str() + p2 + 1, nullptr);
                    }
                }
            }
        }
    }
    return recall_scene(target_scene < kRackNumScenes ? target_scene : 0u);
}

void ChronoFxRackEngine::trigger_scene_switch_rt(uint32_t scene_idx) noexcept {
    if (scene_idx >= kRackNumScenes) return;
    if (scene_idx == active_scene_.load(std::memory_order_acquire)) return;
    active_scene_.store(scene_idx, std::memory_order_release);
    topology_.store(rt_scene_topo_[scene_idx], std::memory_order_release);
    for (uint32_t i = 0u; i < kRackNumSlots; ++i) {
        slots_[i].bypassed = rt_scene_bypass_[scene_idx][i];
        slots_[i].wet_mix  = rt_scene_mix_[scene_idx][i];
        if (slots_[i].instance) slots_[i].instance->set_wet_mix(slots_[i].wet_mix);
    }
    xfade_rem_ = xfade_total_;
}

void ChronoFxRackEngine::apply_slot_chain_rt(uint32_t first, uint32_t count,
                                             float *l, float *r, uint32_t frames,
                                             const CfxGrooveContext &groove,
                                             const CfxMidiEvent *midi, uint32_t nmidi) noexcept {
    bool any_solo = false;
    for (uint32_t i = first; i < first + count && i < kRackNumSlots; ++i) {
        if (slots_[i].enabled && slots_[i].solo) { any_solo = true; break; }
    }

    for (uint32_t i = first; i < first + count && i < kRackNumSlots; ++i) {
        auto &sl = slots_[i];
        if (!sl.enabled || !sl.instance || sl.bypassed) continue;
        if (any_solo && !sl.solo) continue;

        const float *in_ptrs[2] = { l, r };
        float *out_ptrs[2]      = { slot_tmp_l_.data(), slot_tmp_r_.data() };

        const auto t0 = std::chrono::steady_clock::now();
        sl.instance->process_rt(in_ptrs, out_ptrs, 2u, frames, i,
                                nullptr, &host_.cross_track_bus(), nullptr, &groove, midi, nmidi);
        const auto t1 = std::chrono::steady_clock::now();
        sl.last_us = std::chrono::duration<double, std::micro>(t1 - t0).count();

        std::memcpy(l, slot_tmp_l_.data(), frames * sizeof(float));
        std::memcpy(r, slot_tmp_r_.data(), frames * sizeof(float));
    }
}

void ChronoFxRackEngine::process_rt(const float *in_l, const float *in_r,
                                    float *out_l, float *out_r,
                                    uint32_t frames,
                                    const CfxMidiEvent *midi_events,
                                    uint32_t num_midi) noexcept {
    if (!in_l || !in_r || !out_l || !out_r || frames == 0u) return;
    const uint32_t n = std::min(frames, max_blk_);

    /* 1. Handle MIDI Program Change (0xC0..0xCF) for instant 5 ms scene switch (rt_alloc == 0) */
    if (midi_events && num_midi > 0u) {
        for (uint32_t m = 0u; m < num_midi; ++m) {
            if ((midi_events[m].status & 0xF0u) == 0xC0u) {
                const uint32_t pc = static_cast<uint32_t>(midi_events[m].data1) & 0x0Fu;
                trigger_scene_switch_rt(pc);
            }
        }
    }

    /* 2. Input Trim + Gate + Chromatic Tuner */
    const float trim = db_to_lin(input_trim_db_.load(std::memory_order_relaxed));
    const float gate_thr = db_to_lin(input_gate_db_.load(std::memory_order_relaxed));
    for (uint32_t i = 0u; i < n; ++i) {
        const float sl = sanitize_sample(in_l[i]) * trim;
        const float sr = sanitize_sample(in_r[i]) * trim;
        const float amp = std::max(std::fabs(sl), std::fabs(sr));
        const float target = (amp >= gate_thr) ? 1.0f : 0.0f;
        gate_env_ += (target - gate_env_) * ((target > gate_env_) ? 0.05f : 0.002f);
        buf_a_l_[i] = sl * gate_env_;
        buf_a_r_[i] = sr * gate_env_;
    }
    tuner_.process_rt(buf_a_l_.data(), n, sr_);

    /* 3. Pre-Rack 60s RAM Riff-Looper (guitarist can record riff & tweak AmpForge mics!) */
    looper_.process_rt(buf_a_l_.data(), buf_a_r_.data(), n);

    /* Save dry/previous-scene reference for smooth 5 ms crossfade */
    if (xfade_rem_ > 0u) {
        std::memcpy(prev_scene_l_.data(), buf_a_l_.data(), n * sizeof(float));
        std::memcpy(prev_scene_r_.data(), buf_a_r_.data(), n * sizeof(float));
    }

    /* 4. Groove context for Tempo-synced delays/modulation */
    CfxGrooveContext groove{};
    groove.bpm            = bpm_.load(std::memory_order_relaxed);
    groove.swing_pct      = 0.0f;
    groove.shuffle_pct    = 0.0f;
    groove.feel_offset_ms = 0.0f;
    groove.transient_env  = 0.0f;

    /* 5. Rack Topology: Serial / Parallel A-B / Mid-Side */
    const RackTopology topo = topology_.load(std::memory_order_acquire);
    if (topo == RackTopology::Serial) {
        apply_slot_chain_rt(0u, 8u, buf_a_l_.data(), buf_a_r_.data(), n, groove, midi_events, num_midi);
    } else if (topo == RackTopology::ParallelAB) {
        std::memcpy(buf_b_l_.data(), buf_a_l_.data(), n * sizeof(float));
        std::memcpy(buf_b_r_.data(), buf_a_r_.data(), n * sizeof(float));
        apply_slot_chain_rt(0u, 4u, buf_a_l_.data(), buf_a_r_.data(), n, groove, midi_events, num_midi);
        apply_slot_chain_rt(4u, 4u, buf_b_l_.data(), buf_b_r_.data(), n, groove, midi_events, num_midi);
        const float b = std::clamp(parallel_blend_.load(std::memory_order_relaxed), 0.0f, 1.0f);
        const float a = 1.0f - b;
        for (uint32_t i = 0u; i < n; ++i) {
            buf_a_l_[i] = buf_a_l_[i] * a + buf_b_l_[i] * b;
            buf_a_r_[i] = buf_a_r_[i] * a + buf_b_r_[i] * b;
        }
    } else { /* MidSide */
        constexpr float kHalf = 0.5f;
        for (uint32_t i = 0u; i < n; ++i) {
            const float mid  = (buf_a_l_[i] + buf_a_r_[i]) * kHalf;
            const float side = (buf_a_l_[i] - buf_a_r_[i]) * kHalf;
            buf_a_l_[i] = mid;  buf_a_r_[i] = mid;
            buf_b_l_[i] = side; buf_b_r_[i] = side;
        }
        apply_slot_chain_rt(0u, 4u, buf_a_l_.data(), buf_a_r_.data(), n, groove, midi_events, num_midi);
        apply_slot_chain_rt(4u, 4u, buf_b_l_.data(), buf_b_r_.data(), n, groove, midi_events, num_midi);
        for (uint32_t i = 0u; i < n; ++i) {
            const float mid  = buf_a_l_[i];
            const float side = buf_b_l_[i];
            buf_a_l_[i] = mid + side;
            buf_a_r_[i] = mid - side;
        }
    }

    /* 6. Optional Metronome Click + 5 ms Cosine Scene Crossfade + Brickwall Safety Guard */
    const bool metro = metronome_on_.load(std::memory_order_relaxed);
    const bool guard = safety_guard_.load(std::memory_order_relaxed);
    const double beats_per_samp = (static_cast<double>(groove.bpm) / 60.0) / static_cast<double>(sr_);

    float pk_l = 0.0f, pk_r = 0.0f;
    for (uint32_t i = 0u; i < n; ++i) {
        float yl = sanitize_sample(buf_a_l_[i]);
        float yr = sanitize_sample(buf_a_r_[i]);

        if (xfade_rem_ > 0u) {
            const float t = 1.0f - static_cast<float>(xfade_rem_) / static_cast<float>(xfade_total_);
            const float w = 0.5f - 0.5f * std::cos(kPi * t);
            yl = prev_out_l_ * (1.0f - w) + yl * w;
            yr = prev_out_r_ * (1.0f - w) + yr * w;
            --xfade_rem_;
        }

        if (metro) {
            const double ph = metro_phase_;
            metro_phase_ += beats_per_samp;
            if (metro_phase_ >= 1.0) metro_phase_ -= 1.0;
            if (ph < 0.015) {
                const float click = 0.15f * std::sin(2.0f * kPi * 1000.0f * static_cast<float>(ph));
                yl += click;
                yr += click;
            }
        }

        if (guard) {
            yl = soft_brickwall(yl);
            yr = soft_brickwall(yr);
        }

        prev_out_l_ = yl;
        prev_out_r_ = yr;
        out_l[i] = yl;
        out_r[i] = yr;
        pk_l = std::max(pk_l, std::fabs(yl));
        pk_r = std::max(pk_r, std::fabs(yr));
    }

    out_peak_l_.store(pk_l, std::memory_order_relaxed);
    out_peak_r_.store(pk_r, std::memory_order_relaxed);
    sample_pos_ += n;
}

/* ============================================================================
 * ChronoFxRackUi (LanVid Neutral Grey Dark/Light, UA/EN, Scale 75..150%)
 * ========================================================================== */
ChronoFxRackUi::ChronoFxRackUi(ChronoFxRackEngine &engine) : engine_(engine) {
    select_slot(0u);
}

void ChronoFxRackUi::select_slot(uint32_t slot_idx) {
    if (slot_idx >= kRackNumSlots) return;
    selected_slot_ = slot_idx;
    const auto &sl = engine_.slot(slot_idx);
    const std::string name = sl.enabled && !sl.plugin_name.empty() ? sl.plugin_name : "ChronoQ-24";
    plugin_win_.dark_theme = dark_theme_;
    plugin_win_.lang_ua    = lang_ua_;
    plugin_win_.ui_scale   = ui_scale_;
    plugin_win_.fullscreen = fullscreen_;
    plugin_win_.open_plugin(name, sl.instance.get());
}

void ChronoFxRackUi::layout(float w, float h) {
    width_  = std::max(w, 1120.0f);
    height_ = std::max(h, 640.0f);
    controls_.clear();

    const float pad = 6.0f;
    const float top_h1 = 36.0f;
    const float top_h2 = 30.0f;
    const float header_h = top_h1 + top_h2 + pad * 2.0f;
    float x = pad;

    /* Row 1: Audio/MIDI, Tuner, Tap, Metro, Looper, Topology, Theme, Lang, Scale, Fullscreen */
    auto add_btn = [&](const char *id, const std::string &lbl, float bw, bool active) {
        daw::ui::Control ctrl{};
        ctrl.id     = id;
        ctrl.label  = lbl;
        ctrl.rect   = { x, pad, bw, top_h1 - 4.0f };
        ctrl.active = [active]() { return active; };
        controls_.push_back(std::move(ctrl));
        x += bw + 4.0f;
    };

    const char *aud_lbl = (audio_dev_idx_ == 0) ? "WASAPI"
                        : (audio_dev_idx_ == 1 ? "ASIO" : (audio_dev_idx_ == 2 ? "CrossLink" : "VirtSys"));
    const char *mid_lbl = (midi_dev_idx_ == 0) ? "MIDI+LAN" : "LAN:50215";
    add_btn("rack.audio.dev", aud_lbl, 80.0f, true);
    add_btn("rack.midi.dev",  mid_lbl, 76.0f, true);

    char tuner_buf[32];
    std::snprintf(tuner_buf, sizeof(tuner_buf), "%s %+.0fc", engine_.tuner().note_name(), engine_.tuner().cents);
    add_btn("rack.tuner", tuner_buf, 68.0f, engine_.tuner().signal_valid);

    char bpm_buf[24];
    std::snprintf(bpm_buf, sizeof(bpm_buf), "%.0f BPM", engine_.bpm());
    add_btn("rack.tap", bpm_buf, 66.0f, false);
    add_btn("rack.metro", lang_ua_ ? "Метр" : "Metro", 52.0f, engine_.metronome());

    const auto lst = engine_.looper().state();
    add_btn("rack.loop.rec",  lang_ua_ ? "Зап" : "Rec",   44.0f, lst == LooperState::Recording);
    add_btn("rack.loop.ovd",  "Ovd",                      42.0f, lst == LooperState::Overdub);
    add_btn("rack.loop.play", lang_ua_ ? "Гр" : "Play",   44.0f, lst == LooperState::Playing);
    add_btn("rack.loop.clr",  "Clr",                      38.0f, false);

    const auto topo = engine_.topology();
    const char *topo_lbl = (topo == RackTopology::Serial) ? "Serial" : (topo == RackTopology::ParallelAB ? "Par A/B" : "M/S");
    add_btn("rack.topology", topo_lbl, 66.0f, true);

    add_btn("rack.theme", dark_theme_ ? "Dark" : "Light", 48.0f, dark_theme_);
    add_btn("rack.lang",  lang_ua_ ? "UA" : "EN",         36.0f, lang_ua_);
    char sc_buf[16];
    std::snprintf(sc_buf, sizeof(sc_buf), "%.0f%%", ui_scale_ * 100.0f);
    add_btn("rack.scale", sc_buf, 48.0f, false);
    add_btn("rack.full",  fullscreen_ ? "ExitFS" : "Full", 48.0f, fullscreen_);
    add_btn("rack.rig.save",    lang_ua_ ? "Збер.Рек" : "SaveRig",  60.0f, false);
    add_btn("rack.rig.load",    lang_ua_ ? "Відкр.Рек" : "LoadRig", 60.0f, false);
    add_btn("rack.preset.save", lang_ua_ ? "Збер.Прес" : "SavePre", 68.0f, false);
    add_btn("rack.preset.load", lang_ua_ ? "Відкр.Прес" : "LoadPre",76.0f, false);

    /* Row 2: 16 Quick Rig Scene buttons */
    const float sc_y = pad + top_h1 + 2.0f;
    const float sc_w = std::floor((width_ - pad * 2.0f - 15.0f * 4.0f) / 16.0f);
    for (uint32_t s = 0u; s < kRackNumScenes; ++s) {
        daw::ui::Control ctrl{};
        ctrl.id     = "rack.scene." + std::to_string(s);
        ctrl.label  = "S" + std::to_string(s + 1u);
        ctrl.rect   = { pad + static_cast<float>(s) * (sc_w + 4.0f), sc_y, sc_w, top_h2 - 4.0f };
        const bool is_act = (engine_.active_scene() == s);
        ctrl.active = [is_act]() { return is_act; };
        controls_.push_back(std::move(ctrl));
    }

    /* Left sidebar: 8-Slot .cfx Rack (hidden in Fullscreen mode) */
    const float body_y = header_h;
    const float body_h = std::max(200.0f, height_ - body_y - pad);
    const float side_w = fullscreen_ ? 0.0f : 276.0f;

    if (!fullscreen_) {
        const float row_h = std::floor((body_h - 7.0f * 4.0f) / 8.0f);
        for (uint32_t i = 0u; i < kRackNumSlots; ++i) {
            const float ry = body_y + static_cast<float>(i) * (row_h + 4.0f);
            const auto &sl = engine_.slot(i);

            /* Select slot button */
            daw::ui::Control sel{};
            sel.id     = "rack.slot." + std::to_string(i) + ".sel";
            sel.label  = std::to_string(i + 1u) + ". " + (sl.enabled ? sl.plugin_name : (lang_ua_ ? "(Порожній)" : "(Empty)"));
            sel.rect   = { pad, ry, 134.0f, row_h };
            const bool is_sel = (selected_slot_ == i);
            sel.active = [is_sel]() { return is_sel; };
            controls_.push_back(std::move(sel));

            /* Bypass */
            daw::ui::Control byp{};
            byp.id     = "rack.slot." + std::to_string(i) + ".byp";
            byp.label  = "Byp";
            byp.rect   = { pad + 138.0f, ry, 34.0f, row_h };
            const bool is_byp = sl.bypassed;
            byp.active = [is_byp]() { return is_byp; };
            controls_.push_back(std::move(byp));

            /* Solo */
            daw::ui::Control sol{};
            sol.id     = "rack.slot." + std::to_string(i) + ".solo";
            sol.label  = "S";
            sol.rect   = { pad + 176.0f, ry, 24.0f, row_h };
            const bool is_sol = sl.solo;
            sol.active = [is_sol]() { return is_sol; };
            controls_.push_back(std::move(sol));

            /* Local PC / Stage Xeon placement */
            daw::ui::Control plc{};
            plc.id     = "rack.slot." + std::to_string(i) + ".place";
            plc.label  = (sl.placement == CFX_PLACE_LOCAL_PC) ? "PC" : "Xeon";
            plc.rect   = { pad + 204.0f, ry, 40.0f, row_h };
            const bool is_plc = (sl.placement != CFX_PLACE_LOCAL_PC);
            plc.active = [is_plc]() { return is_plc; };
            controls_.push_back(std::move(plc));

            /* Reorder down/up */
            daw::ui::Control mv{};
            mv.id     = "rack.slot." + std::to_string(i) + ".move";
            mv.label  = (i + 1u < kRackNumSlots) ? "v" : "^";
            mv.rect   = { pad + 248.0f, ry, 22.0f, row_h };
            mv.active = []() { return false; };
            controls_.push_back(std::move(mv));
        }
    }

    /* Main area: CfxStudioWindow (60-120 FPS interactive canvas) */
    const float main_x = fullscreen_ ? pad : (pad + side_w + 6.0f);
    const float main_w = std::max(480.0f, width_ - main_x - pad);
    plugin_win_.dark_theme = dark_theme_;
    plugin_win_.lang_ua    = lang_ua_;
    plugin_win_.ui_scale   = ui_scale_;
    plugin_win_.fullscreen = fullscreen_;
    plugin_win_.bounds     = { main_x, body_y, main_w, body_h };
    plugin_win_.layout(main_w, body_h);
    /* Shift plugin_win_ controls into rack coordinate space if needed — plugin_win_ draws at its bounds */
}

void ChronoFxRackUi::draw(daw::ui::Canvas &c) {
    const daw::ui::Color bg   = dark_theme_ ? daw::ui::Color{ 0.094f, 0.102f, 0.118f, 1.0f } : daw::ui::Color{ 0.925f, 0.933f, 0.949f, 1.0f };
    const daw::ui::Color card = dark_theme_ ? daw::ui::Color{ 0.141f, 0.157f, 0.188f, 1.0f } : daw::ui::Color{ 1.0f, 1.0f, 1.0f, 1.0f };
    const daw::ui::Color brd  = dark_theme_ ? daw::ui::Color{ 0.208f, 0.231f, 0.271f, 1.0f } : daw::ui::Color{ 0.784f, 0.804f, 0.839f, 1.0f };
    const daw::ui::Color act  = { 0.184f, 0.506f, 0.969f, 1.0f };
    const daw::ui::Color txt  = dark_theme_ ? daw::ui::Color{ 0.902f, 0.929f, 0.953f, 1.0f } : daw::ui::Color{ 0.110f, 0.129f, 0.157f, 1.0f };

    c.fill({ 0.0f, 0.0f, width_, height_ }, bg);
    for (const auto &ctrl : controls_) {
        const bool is_act = ctrl.active && ctrl.active();
        c.fill_rounded(ctrl.rect, 4.0f, is_act ? act : card);
        c.stroke_rounded(ctrl.rect, 4.0f, brd, 1.0f);
        c.text(ctrl.rect, ctrl.label, daw::ui::Font::Small, txt, daw::ui::Align::Center);
    }
    plugin_win_.draw(c);
}

bool ChronoFxRackUi::pointer_down(float x, float y, int click_count, bool shift) {
    for (const auto &ctrl : controls_) {
        if (ctrl.rect.contains(x, y)) {
            const bool handled = press(ctrl.id);
            if (handled) layout(width_, height_);
            return handled;
        }
    }
    if (x >= plugin_win_.bounds.x && y >= plugin_win_.bounds.y) {
        const bool handled = plugin_win_.pointer_down(x - plugin_win_.bounds.x, y - plugin_win_.bounds.y, click_count, shift);
        if (handled) layout(width_, height_);
        return handled;
    }
    return false;
}

void ChronoFxRackUi::pointer_move(float x, float y, bool dragging, bool shift) {
    if (x >= plugin_win_.bounds.x && y >= plugin_win_.bounds.y) {
        plugin_win_.pointer_move(x - plugin_win_.bounds.x, y - plugin_win_.bounds.y, dragging, shift);
    }
}

void ChronoFxRackUi::pointer_up(float x, float y) {
    plugin_win_.pointer_up(x - plugin_win_.bounds.x, y - plugin_win_.bounds.y);
}

bool ChronoFxRackUi::press(const std::string &id) {
    if (id == "rack.audio.dev") {
        audio_dev_idx_ = (audio_dev_idx_ + 1) % 4;
        return true;
    }
    if (id == "rack.midi.dev") {
        midi_dev_idx_ = (midi_dev_idx_ + 1) % 2;
        return true;
    }
    if (id == "rack.tuner") {
        /* Toggle tuner reference/refresh */
        engine_.set_input_trim_db(engine_.scene(engine_.active_scene()).input_trim_db);
        return true;
    }
    if (id == "rack.tap") {
        const float next = (engine_.bpm() >= 160.0f) ? 90.0f : (engine_.bpm() + 5.0f);
        engine_.set_bpm(next);
        return true;
    }
    if (id == "rack.metro") {
        engine_.set_metronome(!engine_.metronome());
        return true;
    }
    if (id == "rack.loop.rec") {
        engine_.looper().set_state(LooperState::Recording);
        return true;
    }
    if (id == "rack.loop.ovd") {
        engine_.looper().set_state(LooperState::Overdub);
        return true;
    }
    if (id == "rack.loop.play") {
        engine_.looper().set_state(LooperState::Playing);
        return true;
    }
    if (id == "rack.loop.clr") {
        engine_.looper().clear();
        return true;
    }
    if (id == "rack.topology") {
        const int next = (static_cast<int>(engine_.topology()) + 1) % 3;
        engine_.set_topology(static_cast<RackTopology>(next));
        return true;
    }
    if (id == "rack.theme") {
        set_dark_theme(!dark_theme_);
        return true;
    }
    if (id == "rack.lang") {
        set_lang_ua(!lang_ua_);
        return true;
    }
    if (id == "rack.scale") {
        if (ui_scale_ < 0.9f) set_ui_scale(1.0f);
        else if (ui_scale_ < 1.25f) set_ui_scale(1.5f);
        else set_ui_scale(0.75f);
        return true;
    }
    if (id == "rack.full") {
        set_fullscreen(!fullscreen_);
        layout(width_, height_);
        return true;
    }
    if (id == "rack.rig.save") {
        const std::string dir = default_presets_dir_utf8();
        std::string dst = save_file_picker_
            ? save_file_picker_(lang_ua_ ? "Зберегти рек (.cfxrig)" : "Save Rig (.cfxrig)",
                                "chronofx_user_rig.cfxrig", "ChronoFX Rig (*.cfxrig)", "*.cfxrig", "cfxrig", dir.c_str())
            : default_rig_path_utf8();
        if (!dst.empty()) (void)engine_.save_rig_file(dst);
        ++io_op_epoch_;
        return true;
    }
    if (id == "rack.rig.load") {
        const std::string dir = default_presets_dir_utf8();
        std::string src = open_file_picker_
            ? open_file_picker_(lang_ua_ ? "Завантажити рек (.cfxrig)" : "Load Rig (.cfxrig)",
                                "ChronoFX Rig (*.cfxrig)", "*.cfxrig", dir.c_str())
            : default_rig_path_utf8();
        if (!src.empty() && engine_.load_rig_file(src)) select_slot(selected_slot_);
        ++io_op_epoch_;
        return true;
    }
    if (id == "rack.preset.save") {
        const std::string dir = default_presets_dir_utf8();
        std::string dst = save_file_picker_
            ? save_file_picker_(lang_ua_ ? "Зберегти пресет (.cfxpreset)" : "Save Preset (.cfxpreset)",
                                "plugin_preset.cfxpreset", "ChronoFX Preset (*.cfxpreset)", "*.cfxpreset", "cfxpreset", dir.c_str())
            : (dir + "/plugin_preset.cfxpreset");
        if (!dst.empty()) (void)plugin_win_.save_preset_file(dst);
        ++io_op_epoch_;
        return true;
    }
    if (id == "rack.preset.load") {
        const std::string dir = default_presets_dir_utf8();
        std::string src = open_file_picker_
            ? open_file_picker_(lang_ua_ ? "Завантажити пресет (.cfxpreset)" : "Load Preset (.cfxpreset)",
                                "ChronoFX Preset (*.cfxpreset)", "*.cfxpreset", dir.c_str())
            : (dir + "/plugin_preset.cfxpreset");
        if (!src.empty()) (void)plugin_win_.load_preset_file(src);
        ++io_op_epoch_;
        return true;
    }
    if (id.rfind("rack.scene.", 0) == 0) {
        const uint32_t s = static_cast<uint32_t>(std::strtoul(id.c_str() + 11, nullptr, 10));
        if (s < kRackNumScenes) {
            engine_.recall_scene(s);
            select_slot(selected_slot_);
            return true;
        }
    }
    if (id.rfind("rack.slot.", 0) == 0) {
        const uint32_t idx = static_cast<uint32_t>(std::strtoul(id.c_str() + 10, nullptr, 10));
        if (idx < kRackNumSlots) {
            if (id.find(".sel") != std::string::npos) {
                select_slot(idx);
                return true;
            }
            if (id.find(".byp") != std::string::npos) {
                engine_.set_slot_bypass(idx, !engine_.slot(idx).bypassed);
                return true;
            }
            if (id.find(".solo") != std::string::npos) {
                engine_.set_slot_solo(idx, !engine_.slot(idx).solo);
                return true;
            }
            if (id.find(".place") != std::string::npos) {
                const auto cur = engine_.slot(idx).placement;
                engine_.set_slot_placement(idx, cur == CFX_PLACE_LOCAL_PC ? CFX_PLACE_STAGE_SERVER_0SMP : CFX_PLACE_LOCAL_PC);
                return true;
            }
            if (id.find(".move") != std::string::npos) {
                const uint32_t dst = (idx + 1u < kRackNumSlots) ? (idx + 1u) : 0u;
                engine_.move_slot(idx, dst);
                select_slot(dst);
                return true;
            }
        }
    }
    return plugin_win_.press(id);
}

int ChronoFxRackUi::verify_zero_overlaps() const {
    int overlaps = 0;
    for (size_t i = 0; i < controls_.size(); ++i) {
        for (size_t j = i + 1; j < controls_.size(); ++j) {
            if (rects_overlap(controls_[i].rect, controls_[j].rect)) ++overlaps;
        }
    }
    overlaps += plugin_win_.verify_zero_overlaps();
    return overlaps;
}

uint64_t ChronoFxRackUi::state_fingerprint() const {
    uint64_t h = 14695981039346656037ull;
    h = fnv1a_mix(h, static_cast<uint64_t>(selected_slot_));
    h = fnv1a_mix(h, static_cast<uint64_t>(audio_dev_idx_));
    h = fnv1a_mix(h, static_cast<uint64_t>(midi_dev_idx_));
    h = fnv1a_mix(h, dark_theme_ ? 1ull : 0ull);
    h = fnv1a_mix(h, lang_ua_ ? 1ull : 0ull);
    h = fnv1a_mix(h, static_cast<uint64_t>(std::lround(ui_scale_ * 100.0f)));
    h = fnv1a_mix(h, fullscreen_ ? 1ull : 0ull);
    h = fnv1a_mix(h, static_cast<uint64_t>(engine_.topology()));
    h = fnv1a_mix(h, static_cast<uint64_t>(engine_.active_scene()));
    h = fnv1a_mix(h, static_cast<uint64_t>(engine_.looper().state()));
    h = fnv1a_mix(h, static_cast<uint64_t>(std::lround(engine_.bpm() * 10.0f)));
    h = fnv1a_mix(h, engine_.metronome() ? 1ull : 0ull);
    h = fnv1a_mix(h, io_op_epoch_);
    for (uint32_t i = 0u; i < kRackNumSlots; ++i) {
        const auto &sl = engine_.slot(i);
        h = fnv1a_mix(h, sl.enabled ? 1ull : 0ull);
        h = fnv1a_mix(h, sl.bypassed ? 1ull : 0ull);
        h = fnv1a_mix(h, sl.solo ? 1ull : 0ull);
        h = fnv1a_mix(h, static_cast<uint64_t>(sl.placement));
        for (char ch : sl.plugin_name) h = fnv1a_mix(h, static_cast<uint64_t>(static_cast<unsigned char>(ch)));
    }
    return h;
}

std::string ChronoFxRackUi::default_presets_dir_utf8() {
    return lanvid::fs::user_documents_dir("BroadcastDAW/Presets");
}

std::string ChronoFxRackUi::default_rig_path_utf8() {
    return lanvid::fs::path_to_utf8(
        lanvid::fs::utf8_to_path(default_presets_dir_utf8()) / "chronofx_user_rig.cfxrig");
}

void ChronoFxRackUi::handle_dropped_files(const std::vector<std::string> &utf8_paths) {
    for (const auto &raw : utf8_paths) {
        if (raw.empty()) continue;
        const auto p = lanvid::fs::utf8_to_path(raw);
        std::string ext = lanvid::fs::path_to_utf8(p.extension());
        for (char &ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (ext == ".cfxrig") {
            if (engine_.load_rig_file(raw)) select_slot(selected_slot_);
            ++io_op_epoch_;
        } else if (ext == ".cfxpreset") {
            (void)plugin_win_.load_preset_file(raw);
            ++io_op_epoch_;
        }
    }
    layout(width_, height_);
}

} /* namespace daw::rack */
