/*
 * BroadcastDAW v4.5.0 — 30 Native MIT C++20 DSP Processors & ChainFX Container (up to 24 FX per channel)
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 *
 * Strictly Hard-RT:
 *   - Fixed preallocated arena pool (FixedFxArena, 1024 processor slots in RAM at init).
 *   - 0 heap allocations (rt_alloc == 0), 0 mutex locks, 0 NaN/Inf/denormals during audio processing.
 *   - 4 Insert Slots per channel/bus; each slot hosts a single FX or a ChainFX rack (up to 24 FX total).
 */
#ifndef DAW_CHAIN_FX_HPP
#define DAW_CHAIN_FX_HPP

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

namespace daw::dsp {

constexpr uint32_t kChannelInsertSlots = 4u;
constexpr uint32_t kMaxChainFxPerChan  = 24u;
constexpr uint32_t kFxArenaCapacity    = 1024u;
constexpr uint32_t kFxDelayBufLen      = 4096u; /* power-of-2 (~85 ms @ 48 kHz per slot, zero heap!) */

enum class ChainFxType : uint8_t {
    /* 1. Voice & Clean (6) */
    DeEsserSplit             = 0,
    DeHum50_60               = 1,
    VoiceSpectralCleaner     = 2,
    PlosiveTamer             = 3,
    SpeechLevelRider         = 4,
    FeedbackNotchFinder      = 5,
    /* 2. Dynamics (5) */
    DynamicEQ_4Band          = 6,
    MultibandCompressor_4Band = 7,
    TransientDesigner        = 8,
    AutoDuckerSidechain      = 9,
    BroadcastBrickwallLimiter = 10,
    /* 3. EQ & Tone (5) */
    TiltToneEQ               = 11,
    GraphicEQ_10Band         = 12,
    BrickwallBandpass        = 13,
    SubharmonicEnhancer      = 14,
    AirPresenceExciter       = 15,
    /* 4. Saturation & Character (4) */
    TapeWarmthSaturation     = 16,
    ConsoleTransformerDrive  = 17,
    SoftTubeClipper          = 18,
    BitcrusherLoFi           = 19,
    /* 5. Modulation & Stereo (5) */
    StereoChorus             = 20,
    StudioFlanger            = 21,
    AnalogPhaser_6Stage      = 22,
    OpticalTremoloAutoPan    = 23,
    MidSideStereoMatrix      = 24,
    /* 6. Space & Delays (5) */
    VocalLushPlateReverb     = 25,
    ConcertHallReverb        = 26,
    StudioRoomAmbience       = 27,
    TapStereoPingPongDelay   = 28,
    MultiTapRhythmicDelay    = 29,
    Count                    = 30
};

const char *chain_fx_name(ChainFxType t) noexcept;
const char *chain_fx_category(ChainFxType t) noexcept;

struct FxParams {
    ChainFxType type = ChainFxType::TiltToneEQ;
    bool   bypass  = false;
    float  wet_mix = 1.0f; /* 0..1 */
    float  amount  = 0.5f; /* 0..1 primary drive / threshold / depth */
    float  param1  = 0.5f; /* 0..1 frequency / rate / size */
    float  param2  = 0.5f; /* 0..1 feedback / release / tone */
};

/* Preallocated per-instance DSP state (pure POD, zero heap pointers) */
struct FxInstance {
    bool     in_use = false;
    FxParams params{};
    uint32_t sr     = 48000u;
    float    env_l  = 0.0f, env_r = 0.0f;
    float    env2_l = 0.0f, env2_r = 0.0f;
    float    lfo_ph = 0.0f;
    float    sub_ph = 0.0f;
    float    s1_l[6]{}, s2_l[6]{}, s1_r[6]{}, s2_r[6]{};
    uint32_t dpos   = 0u;
    std::array<float, kFxDelayBufLen> dl_l{};
    std::array<float, kFxDelayBufLen> dl_r{};

    void prepare(uint32_t sample_rate) noexcept;
    void reset() noexcept;
    void process_stereo_rt(float *l, float *r, uint32_t frames) noexcept;
};

/* Fixed Preallocated Arena Pool (allocated once at engine startup -> 0 RT allocations) */
class FixedFxArena {
public:
    FixedFxArena();
    void prepare(uint32_t sample_rate) noexcept;

    int32_t     allocate(ChainFxType type) noexcept; /* returns slot index 0..1023 or -1 */
    void        release(int32_t slot) noexcept;
    FxInstance *get(int32_t slot) noexcept;
    uint32_t    used_count() const noexcept { return used_.load(std::memory_order_relaxed); }

private:
    uint32_t sr_ = 48000u;
    std::atomic<uint32_t> used_{0u};
    std::vector<FxInstance> pool_;
};

/*
 * ChainFX Rack: holds up to 24 serial/parallel effects (referenced by FixedFxArena slot indices)
 * mapped across the 4 Insert Slots of a channel or bus.
 */
class ChainFxRack {
public:
    void clear(FixedFxArena &arena) noexcept;
    int32_t add_effect(FixedFxArena &arena, ChainFxType type, float wet_mix = 1.0f, float amount = 0.5f) noexcept;
    bool    remove_effect(FixedFxArena &arena, uint32_t idx) noexcept;
    void    set_bypass(uint32_t idx, bool bypass) noexcept;
    void    set_master_bypass(bool bypass) noexcept { master_bypass_.store(bypass, std::memory_order_relaxed); }
    void    set_master_wet(float wet) noexcept { master_wet_.store(wet, std::memory_order_relaxed); }

    uint32_t count() const noexcept { return count_.load(std::memory_order_acquire); }
    int32_t  slot_at(uint32_t idx) const noexcept { return (idx < kMaxChainFxPerChan) ? slots_[idx].load(std::memory_order_acquire) : -1; }

    /* Strictly RT-safe: 0 heap allocations, 0 locks */
    void process_stereo_rt(FixedFxArena &arena, float *l, float *r, uint32_t frames) noexcept;

private:
    std::atomic<uint32_t> count_{0u};
    std::atomic<bool>     master_bypass_{false};
    std::atomic<float>    master_wet_{1.0f};
    std::array<std::atomic<int32_t>, kMaxChainFxPerChan> slots_{};
    std::array<std::atomic<bool>, kMaxChainFxPerChan>    slot_bypass_{};
};

} /* namespace daw::dsp */
#endif /* DAW_CHAIN_FX_HPP */
