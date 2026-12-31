/*
 * BroadcastDAW 4.1 broadcast core: 256 mono input channels into a live-broadcast bus matrix, multitrack recording
 * (RF64 Poly-WAV black box with RAM pre-roll and an optional mirror), playback / Virtual Soundcheck, physical I/O
 * (CoreAudio / WASAPI) and CrossLink Direct (256 In / 256 Out over a named SHM slot).
 *
 * Bus matrix (all float, summed in a fixed order, so equal inputs give equal bits)
 *   Program (PGM) L/R      the transmission mix; HW Out 1-2 by default
 *   Clean Feed / M&E L/R   a parallel mix without the voices (per channel and per stem: -> PGM, -> CLEAN)
 *   8 x Mix-Minus (N-1)    PGM without the channels bound to guest k: PGM is summed from 9 partitions (unbound
 *                          + guest 1..8); MM k is the same sum with partition k left out, so a guest's own signal
 *                          is never added (exactly 0.0 of it) and the rest is bit-identical to PGM
 *   Cue L/R                PFL (pre-fader) / AFL (post-fader, post-pan) of channels and buses; PGM when no cue
 *   8 x stereo Stems       Drums, Band, Vocals, Hosts, Ambience, SFX, Playback, Spare
 *   16 x Aux / IEM sends   mono, pre / post fader per send
 *   16 x DCA               level offset (dB, added to the fader) and mute of the member channels
 *
 * Routing (sources, bus assignments, send on / pre-post, destinations) lives in a RoutingPlan. The UI edits its own
 * copy and publishes it into a free slot of a pool of 8 (an atomic index; RCU); the audio thread adopts it at a block
 * boundary and, for the lines whose routing changed, crossfades old -> new over 5 ms (raised cosine, 240 samples at
 * 48 kHz / 480 at 96 kHz). Lines that did not change are computed from the same plan as before: bit-identical.
 * Levels (faders, sends, bus levels, DCA) are atomics, smoothed per sample or per block.
 *
 * ON AIR: Solo-In-Place stops affecting any bus (PFL / AFL go to Cue only), and engine stop, 1-Click patches, track
 * reset and Virtual Soundcheck switching are refused until ON AIR is released.
 *
 * Threads
 *   audio   device callback (Hybrid) or the engine clock thread (Pure CrossLink Engine Clock): process()
 *   disk    clip / soundcheck prefetch, pre-roll capture, recorder sinks, transport state machine
 *   mirror  the second recorder copy (PolyMirror), never waited for
 *   UI      parameters (atomics) and routing (plan publish); reads meters and the status snapshot
 * The audio thread allocates nothing, takes no lock and makes no file system call.
 */
#ifndef DAW_ENGINE_HPP
#define DAW_ENGINE_HPP

#include "core/daw_core.hpp"
#include "daw/daw_av_shm.h"
#include "lanvid/afv_tally_controller.hpp"
#include "lanvid/broadcast_bus_lipsync_delay.hpp"
#include "lanvid/cartwall64.hpp"
#include "lanvid/mcu_surface.hpp"
#include "lanvid/osc_surface.hpp"
#include "lanvid/hid_surface.hpp"
#include "dsp/channel_strip.hpp"
#include "dsp/chain_fx.hpp"
#include "dsp/loudness_r128.hpp"
#include "dsp/master_finalizer.hpp"
#include "dsp/meter_bridge.hpp"
#include "dsp/spatial_formats.hpp"
#include "dsp/spatial_fx.hpp"
#include "control/surface_hub.hpp"
#include "cfx/cfx_host.hpp"
#include "iem_server.hpp"
#include "engine/bus_graph.hpp"
#include "engine/console_cluster.hpp"
#include "engine/cue_player.hpp"
#include "engine/iso_recorder.hpp"
#include "engine/nle_timeline.hpp"
#include "engine/snapshots_actions.hpp"
#include "engine/solo_monitor.hpp"
#include "engine/talkback_afv.hpp"
#include "project/show_package.hpp"
#include "io/audio_device.hpp"
#include "io/chrono_stage_tandem.hpp"
#include "io/crosslink_direct.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace daw {

constexpr uint32_t kStems = 8u, kAux = 16u, kMixMinus = 8u, kDca = 16u, kFx = dsp::kSpatialFxBuses, kPlanSlots = 8u;
constexpr uint32_t kRecExtra = 4u; /* PGM L/R, Clean L/R as recordable sources */

enum class InKind : uint8_t { None = 0, Hw = 1, CrossLink = 2 };
/* legacy single-output selector: Master = channel -> PGM; Hw / CrossLink = direct out only */
enum class OutKind : uint8_t { Master = 0, Hw = 1, CrossLink = 2, None = 3 };
enum class DestKind : uint8_t { None = 0, Hw = 1, CrossLink = 2 };
enum class InputMatrix : uint8_t { Mono = 0, StereoLR = 1, MonoSum = 2, Mid = 3, Side = 4 };
enum class FailoverMode : uint8_t { Off = 0, ManualB = 1, Auto = 2 };
enum class ClockMode : uint8_t { PureEngine = 0, Hybrid = 1, AudioDevice = 1, Manual = 2 /* tests: the caller drives process() */ };
enum class TransportState : uint8_t { Stopped = 0, Playing = 1, Recording = 2 };
enum class RecFormat : uint8_t { PolyWav = 0, MonoPerTrack = 1 };

/* bus ids */
enum Bus : uint8_t {
    kBusPgm = 0, kBusClean = 1, kBusCue = 2,
    kBusMm0 = 3,                       /* .. kBusMm0 + 7 */
    kBusAux0 = kBusMm0 + kMixMinus,    /* .. + 15 */
    kBusStem0 = kBusAux0 + kAux,       /* .. + 7 */
    kBusFx0 = kBusStem0 + kStems,      /* .. + 3 (4 x Stereo Spatial FX returns) */
    kBusCount = kBusFx0 + kFx
};
bool bus_stereo(uint32_t b);
std::string bus_name(uint32_t b);
extern const char *const kStemNames[kStems];

struct Dest {
    uint8_t kind = 0u;   /* DestKind */
    uint16_t ch = 0u;    /* first channel (stereo buses use ch, ch + 1) */
    bool operator==(const Dest &o) const { return kind == o.kind && ch == o.ch; }
    bool operator!=(const Dest &o) const { return !(*this == o); }
};

struct ChanRoute {
    uint8_t in_kind = 0u;      /* InKind (Primary A) */
    uint16_t in_ch = 0u;
    uint8_t in_matrix = 0u;    /* InputMatrix: Mono / StereoLR / MonoSum / Mid / Side */
    uint8_t backup_kind = 0u;  /* InKind (Hot-Spare Backup B) */
    uint16_t backup_ch = 0u;
    uint8_t failover_mode = 0u;/* FailoverMode: Off / ManualB / Auto */
    bool vsc = false;          /* Virtual Soundcheck: the recorded / loaded clip instead of the live input */
    bool pgm = true, clean = false;
    uint8_t stem = 0u;         /* 0 none, 1..8 */
    uint8_t nm1 = 0u;          /* 0 none, 1..8: the guest whose Mix-Minus excludes this channel */
    Dest direct;               /* direct out (post fader) */
    uint16_t aux_on = 0u, aux_pre = 0u;
    bool operator==(const ChanRoute &o) const {
        return in_kind == o.in_kind && in_ch == o.in_ch && in_matrix == o.in_matrix &&
               backup_kind == o.backup_kind && backup_ch == o.backup_ch && failover_mode == o.failover_mode &&
               vsc == o.vsc && pgm == o.pgm && clean == o.clean && stem == o.stem && nm1 == o.nm1 &&
               direct == o.direct && aux_on == o.aux_on && aux_pre == o.aux_pre;
    }
    bool operator!=(const ChanRoute &o) const { return !(*this == o); }
    bool input_equal(const ChanRoute &o) const {
        return in_kind == o.in_kind && in_ch == o.in_ch && in_matrix == o.in_matrix &&
               backup_kind == o.backup_kind && backup_ch == o.backup_ch && failover_mode == o.failover_mode &&
               vsc == o.vsc;
    }
};

struct BusRoute {
    Dest dest;
    bool to_pgm = true, to_clean = false; /* stems only */
    bool operator==(const BusRoute &o) const { return dest == o.dest && to_pgm == o.to_pgm && to_clean == o.to_clean; }
    bool operator!=(const BusRoute &o) const { return !(*this == o); }
};

struct RoutingPlan {
    std::array<ChanRoute, kMaxTracks> ch{};
    std::array<BusRoute, kBusCount> bus{};
    uint64_t seq = 0u;
};

struct SessionConfig {
    uint32_t sample_rate = 48000u;   /* 48000 / 96000 */
    uint32_t block = 256u;           /* Pure clock block; Hybrid: requested device buffer */
    ClockMode clock = ClockMode::PureEngine;
    std::string device;              /* legacy Hybrid: device name substring ("" = default output) */
    io::EndpointConfig input_ep{ io::EndpointKind::WasapiCapture, "" };
    io::EndpointConfig output_ep{ io::EndpointKind::WasapiRender, "" };
    bool use_split_io = false;       /* Step 2.1C: independent Input & Output interface selection */
    bool crosslink = true;           /* map the CrossLink Direct slot */
    std::string cl_slot = "CrossLink_DAW_Direct";
    uint16_t rec_bits = 24u;         /* 24 | 32 */
    std::string rec_dir;             /* "" = no recording possible */
    RecFormat rec_format = RecFormat::PolyWav;
    std::string mirror_dir;          /* Dual-Drive Mirror ("" = off; Poly-WAV only) */
    double preroll_sec = 15.0;       /* RAM pre-roll of the armed sources (0..60; limited to ~553 MB) */
    bool rec_pgm = false, rec_clean = false; /* add PGM L/R / Clean L/R to the recording */
    bool av_shm = true;              /* publish 20-ch ChronoAnchor A/V SHM bridge */
    std::string av_shm_slot;         /* "" => BroadcastDAW_ChronoAV_v1 (or derived from custom cl_slot) */
};

struct BusParams {
    std::atomic<float> level_db{0.0f};
    std::atomic<bool> mute{false}, pfl{false}, afl{false};
    /* v4.2 Bus Glue stereo VCA/Opto compression (active on 8 Stems, PGM Master, Clean Feed) */
    dsp::CompParams comp;
    dsp::VcaOptoCompressor comp_dsp;
    /* v4.2 Smart Ducking target on stereo Stems (e.g., Ambience, Playback) */
    std::atomic<bool> duck_on{false};
    std::atomic<uint8_t> duck_bus{0u}; /* 0..3 -> DUCK 1..4 */
    AtomicMeter ml, mr;
};

struct DcaParams {
    std::atomic<float> level_db{0.0f};
    std::atomic<bool> mute{false};
};

struct Track {
    dsp::StripParams p;
    std::atomic<bool> exists{true};                /* Step 2.1E: strictly false for deleted tracks (0 ghost audio) */
    std::atomic<bool> arm{false};
    std::atomic<bool> input_monitor{true};         /* MON: live input monitoring to bus/out */
    std::atomic<uint8_t> test_gen_mode{0u};        /* 0=Off, 1=Sine 1kHz -18dBFS, 2=Pink -20dBFS (disabled ON AIR) */
    std::atomic<bool> pfl{false}, afl{false};
    std::atomic<uint16_t> dca{0u};                 /* DCA membership bits */
    std::array<std::atomic<float>, kAux> aux_db{}; /* send levels */
    std::atomic<bool> has_clip{false};
    std::atomic<bool> clip_eof{false};
    AtomicMeter meter;
    std::atomic<float> gr_db{0.0f};
    /* v4.2 Hot-Spare Failover telemetry */
    std::atomic<bool> failover_using_b{false};
    std::atomic<bool> failover_alert{false};
    std::atomic<uint32_t> failover_reset_gen{0u};
    /* engine-owned */
    float test_gen_phase = 0.0f;
    uint32_t test_gen_rng = 0x12345678u;
    float test_gen_pink = 0.0f;
    dsp::ChannelStrip strip;
    SampleRing play, rec;
    std::string clip_path;           /* guarded by Engine::files_m_ */
};

struct RecorderStatus {
    bool active = false;             /* a recording is open */
    std::string format;              /* "Poly-WAV RF64" / "Mono WAV" */
    std::string primary_path;
    uint32_t channels = 0u;
    uint64_t frames = 0u, bytes = 0u;
    double mb_s = 0.0;               /* primary write rate (last second) */
    double max_chunk_ms = 0.0;       /* slowest block write of the current / last recording */
    double preroll_sec = 0.0;        /* pre-roll length in effect (after the memory limit) */
    double preroll_fill_sec = 0.0;   /* pre-roll held right now */
    double preroll_written_sec = 0.0;/* pre-roll put in front of the current / last recording */
    bool mirror_on = false, mirror_ok = true;
    uint64_t mirror_dropped = 0u;
    double mirror_max_chunk_ms = 0.0;
    uint64_t disk_free_bytes = 0u;   /* free space on record drive */
    uint64_t disk_low_limit_bytes = 512ull << 20;
    double disk_rem_sec = 0.0;       /* remaining record time for armed channels (seconds) */
    uint8_t disk_warn = 0u;          /* 0 = OK, 1 = < 10 min (yellow), 2 = < 2 min / SAFE STOP (red) */
    bool disk_low_safe_stop = false; /* latched when recording auto-finalized due to low free space or write error */
    uint32_t safe_stop_count = 0u;
    bool failed = false;
};

struct EngineStatus {
    bool running = false;
    TransportState transport = TransportState::Stopped;
    uint64_t position = 0u;          /* samples since locate */
    uint32_t sample_rate = 0u, block = 0u;
    ClockMode clock = ClockMode::PureEngine;
    std::string device;
    bool cl_open = false;
    std::string cl_slot;
    bool cl_engine = false;
    uint32_t cl_engine_rate = 0u;
    crosslink::LinkTelemetry link;
    uint64_t blocks = 0u;
    uint64_t disk_underruns = 0u, rec_overruns = 0u, device_xruns = 0u, cl_rx_underruns = 0u, cl_tx_overruns = 0u, late_blocks = 0u;
    uint32_t clips = 0u, armed = 0u, recording_files = 0u;
    uint64_t recorded_frames = 0u;
    double disk_max_ms = 0.0, rec_headroom_ms = 0.0;
    double dsp_load_pct = 0.0, cpu_pct = 0.0, ram_mb = 0.0;
    /* broadcast */
    bool on_air = false;
    double on_air_sec = 0.0;
    bool cue_active = false;
    uint32_t vsc_channels = 0u;
    uint32_t failover_alerts = 0u;
    uint64_t plan_swaps = 0u, plan_lines_faded = 0u;
    bool crossfading = false;
    RecorderStatus rec;
    /* v4.3 Mastering (EBU R128 / 4x True-Peak) & ChronoAnchor A/V Sync */
    dsp::LoudnessSnapshot pgm_loudness, clean_loudness;
    float pgm_limiter_gr_db = 0.0f, clean_limiter_gr_db = 0.0f;
    float pgm_assist_db = 0.0f, clean_assist_db = 0.0f;
    bool av_shm_open = false;
    std::string av_shm_slot;
    double av_delay_ms = 0.0;
    uint32_t av_delay_samples = 0u;
    double total_audio_latency_ms = 0.0;
    double video_latency_ms = 0.0;
    double av_offset_ms = 0.0;
    bool av_auto_sync = false;
    bool av_tally_shm_fresh = false;
    uint8_t av_video_profile_mode = LV_PROFILE_STAGE_ULL;
    float av_stage_iem_delay_ms = 0.0f;
    /* ARCH-05A Audio-Follows-Video (AFV) Tally Controller telemetry */
    lanvid::audio::AfvTallyStatus afv_tally{};
    /* v4.4 ChronoOS Stagebox Tandem (CSPL2 256-ch HMAC) & Engineer Tie-Line Talkback */
    io::StageTandemSnapshot tandem;
    std::string message;
};

class Engine {
public:
    Engine();
    ~Engine();
    Engine(const Engine &) = delete;
    Engine &operator=(const Engine &) = delete;

    bool start(const SessionConfig &cfg, std::string &err);
    void stop();                     /* unconditional (shutdown) */
    bool power_off(std::string &why);/* the UI's stop: refused while ON AIR */
    bool running() const { return running_.load(std::memory_order_acquire); }
    bool open_asio_control_panel() { return dev_.open_control_panel(); }
    bool audio_device_is_asio() const { return dev_.is_asio(); }
    bool audio_device_is_loopback() const { return dev_.is_loopback(); }
    bool audio_device_is_loopback_same_as_output() const { return dev_.is_loopback_same_as_output(); }
    bool audio_device_is_split_duplex() const { return dev_.is_split_duplex(); }
    std::string device_input_describe() const { return dev_.input_describe(); }
    std::string device_output_describe() const { return dev_.output_describe(); }
    void set_loopback_anti_feedback(bool on) noexcept { loopback_anti_feedback_.store(on, std::memory_order_release); }
    bool loopback_anti_feedback() const noexcept { return loopback_anti_feedback_.load(std::memory_order_acquire); }
    float hw_input_peak_lin() const noexcept { return hw_in_peak_.load(std::memory_order_relaxed); }
    float hw_input_peak_dbfs() const noexcept {
        const float p = hw_in_peak_.load(std::memory_order_relaxed);
        return (p > 1e-6f) ? (20.0f * std::log10(p)) : -120.0f;
    }
    uint64_t audio_device_callbacks() const { return dev_.callbacks(); }
    std::string audio_device_last_error() const { return dev_.last_error(); }
    uint32_t device_inputs() const { return dev_.inputs(); }
    uint32_t device_outputs() const { return dev_.outputs(); }
    std::vector<std::string> device_input_names() const { return dev_.input_channel_names(); }
    std::vector<std::string> device_output_names() const { return dev_.output_channel_names(); }
    static std::string audio_pref_path();
    static bool save_audio_device_pref(const SessionConfig &cfg, const std::string &path = {});
    static bool load_audio_device_pref(SessionConfig &cfg, const std::string &path = {});
    SessionConfig config() const;
    void set_record_dir(const std::string &dir);
    void set_mirror_dir(const std::string &dir);
    void set_rec_bits(uint16_t bits);
    void set_rec_format(RecFormat f);
    void set_preroll_sec(double s);
    void set_rec_buses(bool pgm, bool clean);
    void set_low_disk_limit_bytes(uint64_t bytes);
    uint64_t low_disk_limit_bytes() const { return low_disk_limit_bytes_.load(std::memory_order_relaxed); }
    void refresh_disk_space();
    void clear_disk_safe_stop_alert();

    Track &track(uint32_t i) { return *tracks_[i]; }
    const Track &track(uint32_t i) const { return *tracks_[i]; }
    BusParams &bus(uint32_t b) { return *buses_[b]; }
    const BusParams &bus(uint32_t b) const { return *buses_[b]; }
    DcaParams &dca(uint32_t d) { return dcas_[d]; }
    const DcaParams &dca(uint32_t d) const { return dcas_[d]; }
    dsp::AutomixGroupParams &automix_group(uint32_t g) { return amx_groups_[g % dsp::kAutomixGroups]; }
    const dsp::AutomixGroupParams &automix_group(uint32_t g) const { return amx_groups_[g % dsp::kAutomixGroups]; }
    dsp::DuckBusParams &duck_bus(uint32_t b) { return duck_buses_[b % dsp::kDuckBuses]; }
    const dsp::DuckBusParams &duck_bus(uint32_t b) const { return duck_buses_[b % dsp::kDuckBuses]; }
    const dsp::GainSharingAutomixer &automixer() const { return automixer_; }
    const dsp::SmartDuckingMatrix &ducker() const { return ducker_; }

    /* v4.3 Mastering, Loudness R128, 4x Spatial FX & ChronoAnchor A/V Lip-Sync */
    dsp::MasterFinalizerParams &finalizer_params(bool clean_feed = false) { return clean_feed ? fin_clean_params_ : fin_pgm_params_; }
    const dsp::MasterFinalizerParams &finalizer_params(bool clean_feed = false) const { return clean_feed ? fin_clean_params_ : fin_pgm_params_; }
    const dsp::MasterFinalizer &finalizer_dsp(bool clean_feed = false) const { return clean_feed ? fin_clean_ : fin_pgm_; }
    const dsp::LoudnessMeterR128 &loudness_meter(bool clean_feed = false) const { return clean_feed ? r128_clean_ : r128_pgm_; }
    void reset_loudness_integrated(bool clean_feed = false) {
        if (clean_feed) r128_reset_clean_.fetch_add(1u, std::memory_order_relaxed);
        else r128_reset_pgm_.fetch_add(1u, std::memory_order_relaxed);
        touch();
    }
    void reset_all_loudness() {
        r128_reset_pgm_.fetch_add(1u, std::memory_order_relaxed);
        r128_reset_clean_.fetch_add(1u, std::memory_order_relaxed);
        touch();
    }
    uint32_t loudness_reset_gen(bool clean_feed = false) const {
        return (clean_feed ? r128_reset_clean_ : r128_reset_pgm_).load(std::memory_order_relaxed);
    }
    dsp::SpatialFxParams &fx_params(uint32_t fx) { return fx_params_[fx % kFx]; }
    const dsp::SpatialFxParams &fx_params(uint32_t fx) const { return fx_params_[fx % kFx]; }
    const dsp::SpatialFxProcessor &fx_dsp(uint32_t fx) const { return fx_dsp_[fx % kFx]; }
    void set_fx_assign(uint32_t fx, bool to_pgm, bool to_clean);

    /* Cue engineering monitor controls (act strictly on Cue Bus; never alter PGM or Clean Feed) */
    std::atomic<bool> cue_mono{false};
    std::atomic<bool> cue_dim{false};

    /* Master A/V Lip-Sync Delay (0..1000 ms manual, 0..120 ms Auto via LanVidTallyArb_v1 v3 on PGM & Clean only;
       Cue & Aux/Stage/FOH/ChronoIEM stay strictly 0 samples added delay) */
    std::atomic<float> av_delay_ms{0.0f};
    std::atomic<bool> av_auto_sync{false};
    std::string resolved_av_shm_slot() const;
    av::ChronoAvShmBlock *av_shm_block() const { return av_shm_.block(); }
    bool poll_tally_arb_lipsync(uint64_t now_ns = 0u) noexcept;
    bool poll_tally_arb_lipsync_from(const LvTallyArbShm *shm, uint64_t now_ns) noexcept;
    lanvid::audio::LipSyncStatus lipsync_status() const noexcept;

    /* ARCH-05A Audio-Follows-Video (AFV) via LanVidTallyArb_v1 with Instant Manual Override */
    void set_afv_tally_master_enabled(bool on) noexcept;
    bool afv_tally_master_enabled() const noexcept;
    void set_afv_tally_group(uint32_t group, const lanvid::audio::AfvGroupConfig &cfg) noexcept;
    lanvid::audio::AfvGroupConfig afv_tally_group(uint32_t group) const noexcept;
    void notify_manual_fader_move(uint32_t group) noexcept;
    bool is_afv_manual_override(uint32_t group) const noexcept;
    bool poll_tally_arb_afv(uint64_t now_ns = 0ULL) noexcept;
    bool poll_tally_arb_afv_from(const LvTallyArbShm *shm, uint64_t now_ns) noexcept;
    lanvid::audio::AfvTallyStatus afv_tally_status() const noexcept;
    lanvid::audio::AfvTallyController &afv_tally() noexcept { return afv_tally_; }

    /* transport */
    bool play();
    bool record();
    void stop_transport();
    void locate(uint64_t sample);
    TransportState transport() const { return static_cast<TransportState>(state_.load(std::memory_order_acquire)); }

    /* clips: a folder of track_NNN.wav (mono) or one Poly-WAV file (channels mapped by its trkm chunk) */
    int load_clips(const std::string &dir_or_file, std::string &err);
    void clear_clips();
    std::string clip_name(uint32_t t) const;
    std::string clip_source() const;

    /* ---- routing (edits the UI-side plan, then publishes it) ---- */
    ChanRoute route(uint32_t t) const;
    BusRoute bus_route(uint32_t b) const;
    RoutingPlan plan_copy() const;
    /* applies f to the edit plan and publishes once; false when no free slot (published by flush_routing) */
    bool edit(const std::function<void(RoutingPlan &)> &f);
    void set_input(uint32_t t, InKind k, uint16_t ch);
    void set_input_matrix(uint32_t t, InputMatrix m);
    void set_backup_input(uint32_t t, InKind k, uint16_t ch);
    void set_failover_mode(uint32_t t, FailoverMode m);
    void reset_failover(uint32_t t);
    void set_output(uint32_t t, OutKind k, uint16_t ch);   /* legacy: Master = PGM only, else direct only */
    void set_direct(uint32_t t, Dest d);
    void set_pgm(uint32_t t, bool on);
    void set_clean(uint32_t t, bool on);
    void set_stem(uint32_t t, uint8_t stem);
    void set_nm1(uint32_t t, uint8_t guest);
    void set_aux(uint32_t t, uint32_t k, bool on, bool pre);
    void set_bus_dest(uint32_t b, Dest d);
    void set_stem_assign(uint32_t s, bool to_pgm, bool to_clean);
    bool set_vsc(uint32_t t, bool on);                      /* refused while ON AIR */
    bool set_vsc_all(bool on);                              /* refused while ON AIR */
    uint32_t vsc_count() const;
    /* 1-Click Patch 1:1 (refused while ON AIR) */
    bool patch_cl_inputs(uint32_t n);
    bool patch_cl_outputs(uint32_t n);
    bool patch_hw_inputs(uint32_t n);
    bool reset_tracks();
    void deactivate_track(uint32_t t); /* Step 2.1E: hard deactivate & reset deleted track slot */
    void activate_track(uint32_t t);   /* Step 2.1E: clean initialize newly created track slot */
    uint32_t active_track_count() const;
    void update_routing();           /* republish the Silent-Skip mask */
    std::array<uint64_t, 4> active_cl_mask() const;
    bool flush_routing();            /* publishes a plan that found no free slot */

    /* ---- broadcast state ---- */
    void set_on_air(bool on);
    bool on_air() const { return on_air_.load(std::memory_order_acquire); }
    void clear_cue();
    bool cue_active() const;

    /* PGM master level / mute / meters (bus(kBusPgm) holds its PFL / AFL; its level fields are not used) */
    std::atomic<float> master_db{0.0f};
    std::atomic<bool> master_mute{false};
    AtomicMeter master_l, master_r;

    EngineStatus status() const;
    uint64_t control_epoch() const { return epoch_.load(std::memory_order_relaxed); }
    void touch() { epoch_.fetch_add(1u, std::memory_order_relaxed); }

    /* node control (CrossLink) */
    bool start_node(const std::string &peer, bool duplex, std::string &err);
    void stop_node();
    bool node_running() const { return node_.running(); }
    bool open_studio(std::string &err) { return io::NodeLauncher::open_studio(err); }
    std::string last_node_args() const;

    /* v4.4 ChronoOS Stagebox Tandem (CSPL2 256-ch HMAC + Preamp Auto-Comp + Tie-Line Talkback Ch 255/256) */
    bool start_tandem(const std::string &stagebox_ip = std::string(),
                      uint16_t manifest_port = CHRONO_PORT_MANIFEST,
                      uint16_t discovery_port = CHRONO_PORT_CLNK_DISC);
    void stop_tandem();
    bool tandem_running() const noexcept { return tandem_.running(); }
    io::ChronoStageTandemClient &tandem_client() noexcept { return tandem_; }
    const io::ChronoStageTandemClient &tandem_client() const noexcept { return tandem_; }
    io::StageTandemSnapshot tandem_snapshot() const noexcept { return tandem_.snapshot(); }
    void set_tandem_auto_gain(bool on) noexcept;
    bool tandem_auto_gain() const noexcept { return tandem_.auto_gain_tracking(); }
    void lock_tandem_reference_gains() noexcept;
    uint32_t tandem_ref_lock_gen() const noexcept { return tandem_.ref_lock_gen(); }
    bool set_stage_tap_post_clean(uint32_t ch, bool post_clean);
    bool stage_tap_post_clean(uint32_t ch) const noexcept;
    void set_stage_talkback(bool active);
    bool stage_talkback() const noexcept { return stage_tb_active_.load(std::memory_order_relaxed); }
    void set_talkback_source_track(int32_t trk) noexcept { tb_src_track_.store(trk, std::memory_order_relaxed); }
    int32_t talkback_source_track() const noexcept { return tb_src_track_.load(std::memory_order_relaxed); }
    std::string stage_track_name(uint32_t ch) const;

    /* the real-time entry point (public for tests that drive the engine block by block) */
    void process(const int32_t *const *hw_in, uint32_t hw_in_ch, int32_t *const *hw_out, uint32_t hw_out_ch, uint32_t n, int64_t t_ns);

    /* tests / reports */
    std::string last_recording() const;
    uint64_t plan_seq_adopted() const { return ack_seq_.load(); }
    uint64_t plan_seq_published() const;

private:
    struct Recorder;
    void disk_main();
    void clock_main();
    void rt_block(const int32_t *const *hw_in, uint32_t hw_in_ch, int32_t *const *hw_out, uint32_t hw_out_ch, uint32_t n, int64_t t_ns);
    void wait_rt_state(uint8_t s);
    bool commit_locked();            /* route_m_ held */
    bool guard(const char *what) const; /* false while ON AIR */

    std::array<std::unique_ptr<Track>, kMaxTracks> tracks_;
    std::array<std::unique_ptr<BusParams>, kBusCount> buses_;
    std::array<DcaParams, kDca> dcas_;
    std::array<dsp::AutomixGroupParams, dsp::kAutomixGroups> amx_groups_;
    std::array<dsp::DuckBusParams, dsp::kDuckBuses> duck_buses_;
    dsp::GainSharingAutomixer automixer_;
    dsp::SmartDuckingMatrix ducker_;
    /* v4.3 Mastering, R128, Spatial FX & A/V Delay state */
    dsp::MasterFinalizerParams fin_pgm_params_, fin_clean_params_;
    dsp::MasterFinalizer fin_pgm_, fin_clean_;
    dsp::LoudnessMeterR128 r128_pgm_, r128_clean_;
    std::atomic<uint32_t> r128_reset_pgm_{0u}, r128_reset_clean_{0u};
    std::array<dsp::SpatialFxParams, kFx> fx_params_;
    std::array<dsp::SpatialFxProcessor, kFx> fx_dsp_;
    struct AvStereoDelay {
        uint32_t mask = 0u, wp = 0u;
        uint32_t cur_dly = 0u, prev_dly = 0u, xf_left = 0u, xf_len = 240u;
        std::vector<float> buf_l, buf_r;
        void init(uint32_t cap_pow2, uint32_t xfade_len);
        void process(float *l, float *r, uint32_t n, uint32_t want_dly, bool cold_snap);
    };
    AvStereoDelay av_dly_pgm_, av_dly_clean_;
    lanvid::audio::BroadcastBusLipSyncDelay tally_lipsync_;
    lanvid::audio::TallyArbDelayPoller tally_poller_;
    lanvid::audio::AfvTallyController afv_tally_;
    std::atomic<uint32_t> av_eff_samples_{0u};
    std::atomic<int64_t> av_base_lat_ns_{0}, av_total_lat_ns_{0}, av_vid_lat_ns_{0};
    uint64_t av_sample_seq_ = 0u;
    av::ChronoAvShmMapping av_shm_;
    std::string av_slot_active_;
    SessionConfig cfg_;
    mutable std::mutex cfg_m_, files_m_, route_m_;
    std::atomic<bool> running_{false}, quit_{false};
    std::atomic<uint64_t> epoch_{0u};

    /* routing: edit_ (UI side, route_m_) and the slot pool */
    RoutingPlan edit_;
    std::array<RoutingPlan, kPlanSlots> plans_;
    std::array<uint64_t, kPlanSlots> slot_seq_{};       /* route_m_ */
    uint64_t next_seq_ = 0u;                             /* route_m_ */
    bool dirty_ = false;                                 /* route_m_ */
    std::atomic<int> cur_{0}, prev_{-1}, pending_{-1};
    std::atomic<uint64_t> ack_seq_{0u};
    std::atomic<uint64_t> plan_swaps_{0u}, lines_faded_{0u};
    std::atomic<bool> xf_busy_{false};
    std::array<uint64_t, 4> mask_{};

    /* transport */
    enum Req : uint8_t { ReqNone = 0, ReqPlay, ReqRecord, ReqStop, ReqLocate };
    std::atomic<uint8_t> req_{ReqNone};
    std::atomic<bool> locate_pending_{false};
    std::atomic<uint64_t> req_pos_{0u};
    std::atomic<uint8_t> state_{0u}, run_state_{0u}, rt_state_{0u}, rt_clock_mode_{0u};
    std::atomic<uint64_t> position_{0u};
    std::atomic<uint64_t> rt_blocks_{0u};

    /* capture (pre-roll + recorder): channel set chosen by the disk thread while capture is off */
    std::array<std::atomic<uint64_t>, 5> cap_set_{};     /* bits 0..255 tracks, 256..259 PGM L/R, Clean L/R */
    std::atomic<bool> cap_on_{false}, cap_ack_{false};
    std::atomic<uint64_t> cap_frames_{0u};               /* frames written to the capture rings (audio) */
    std::atomic<uint64_t> rec_start_mark_{0u}, rec_end_mark_{0u}, rec_start_seq_{0u}, rec_end_seq_{0u};
    std::array<SampleRing, kRecExtra> bus_rec_;
    mutable std::mutex rec_m_;                           /* recorder status snapshot */
    RecorderStatus rec_status_;
    std::string last_rec_path_;
    std::atomic<uint64_t> low_disk_limit_bytes_{512ull << 20};
    std::atomic<uint32_t> disk_probe_gen_{1u};

    /* broadcast & v4.4 stagebox tandem */
    std::atomic<bool> on_air_{false};
    std::atomic<int64_t> on_air_t0_{0};
    std::atomic<bool> stage_tb_active_{false};
    std::atomic<int32_t> tb_src_track_{-1};
    io::ChronoStageTandemClient tandem_;

    /* audio-thread state (allocated in start) */
    std::vector<int32_t> cl_in_, cl_out_, hw_out_i_, src_, src2_, src_bak_, src_part_, clipbuf_;
    std::vector<float> cl_out_f_, hw_out_f_, x_, pre_, prem_, tmp_, win_, wout_, gm_, out_l_, out_r_, sib_buf_;
    std::vector<float> ch_x_;         /* [kMaxTracks][kMaxBlock] per-channel float working buffers */
    std::vector<float> delay_pool_;   /* [kMaxTracks][delay_cap_] sample-accurate 0..500 ms Alignment Delay pool */
    uint32_t delay_cap_ = 0u;
    std::vector<float *> ch_dsp_ptr_; /* active non-unity buffer pointers for Automixer & Smart Ducking */
    std::array<uint8_t, kMaxTracks> ch_mode_{}; /* 0=silent, 1=unity, 2=dsp */
    std::array<uint8_t, kMaxTracks> ch_amx_grp_{}, ch_duck_role_{}, ch_duck_bus_{};
    std::array<float, kMaxTracks> ch_amx_w_{};
    /* Hot-Spare Mic Failover per-track RT state */
    std::array<bool, kMaxTracks> hs_latched_b_{};
    std::array<uint32_t, kMaxTracks> hs_bad_samps_{}, hs_seen_reset_{};
    std::array<float, kMaxTracks> hs_mix_{}; /* 0.0 = Primary A, 1.0 = Backup B */
    std::vector<float> acc_;          /* bus accumulators, see rt_block */
    std::vector<uint8_t> cl_out_kind_, hw_out_kind_;
    std::vector<int32_t *> cl_in_ptr_, cl_out_ptr_;
    std::vector<float> aux_g_;        /* [track][aux] smoothed send gains */
    std::vector<float> mute_g_;       /* [track] smoothed mute gain of pre-fader sends */
    std::vector<float> tandem_g_;     /* [track] smoothed stagebox preamp auto-compensation gain */
    float tb_gain_ = 0.0f;            /* smoothed studio->stage talkback gain */
    float tb_osc_phase_ = 0.0f;       /* 440 Hz talkback slate phase when tb_src_track_ < 0 */
    std::array<float, kBusCount> bus_g_{};
    std::array<uint8_t, kMaxTracks> chg_{};
    std::array<uint8_t, kBusCount> bus_chg_{};
    uint32_t xf_len_ = 240u, xf_pos_ = 0u;
    bool xf_on_ = false;
    uint8_t rt_prev_run_ = 0u;
    float master_g_ = 1.0f;
    uint32_t rt_rate_ = 48000u;

    /* counters */
    std::atomic<uint64_t> disk_underruns_{0u}, rec_overruns_{0u}, late_blocks_{0u}, recorded_frames_{0u};
    std::atomic<uint32_t> rec_files_{0u};
    std::atomic<int64_t> worst_ns_{0}, disk_max_ns_{0};
    mutable std::mutex proc_m_;
    mutable ProcSample proc_prev_{};
    mutable double cpu_pct_ = 0.0;

    io::CrossLinkDirect cl_;
    io::AudioDevice dev_;
    std::atomic<bool> loopback_anti_feedback_{false};
    std::atomic<float> hw_in_peak_{0.0f};
    io::NodeLauncher node_;
    std::string node_args_;
    std::thread disk_th_, clock_th_;
    std::string clip_src_;           /* files_m_ */
    bool clip_poly_ = false;         /* files_m_ */

    /* v4.5.0 Phase 1 Broadcast Console Graph, FixedFxArena & Internal Signal Generator */
    graph::BroadcastBusGraph       bus_graph_;
    dsp::FixedFxArena              fx_arena_;
    std::unique_ptr<dsp::ChainFxRack[]> ch_chain_fx_{ std::make_unique<dsp::ChainFxRack[]>(256u) };
    graph::InternalSignalGenerator sig_gen_;

    /* v4.6.0 Phase 2 Solo / Control Room / Studio Monitor, 4-Group Talkback & Native AFV */
    monitor::SoloMonitorEngine     solo_mon_;
    monitor::TalkbackMatrix        tb_matrix_;
    monitor::AfvEngine             afv_engine_;

    /* v4.7.0 Phase 3 Show Package, Cue Player, ISO Recorder/VSC, Snapshots & Actions/GPIO */
    show::CuePlayer                cue_player_;
    show::IsoRecorderVsc           iso_rec_;
    show::SnapshotManager          snapshots_;
    show::ActionGpioEngine         actions_;

    /* v4.8.0 Phase 4 Cluster Sync (BDWS1) & 4 Operating Modes (Primary / Failsafe / Remote / Prep) */
    cluster::ConsoleClusterNode    cluster_;

    /* v5.0.0 Phase 5 Scalable Meter Bridge + Index & Control Surface Hub (MCU / OSC / Tablet) */
    dsp::MeterBridgeEngine         meter_bridge_;
    control::SurfaceHub            surface_hub_;

    /* v5.1.0 ChronoFX v1.1 (.cfx) Host Sandbox & Zero-Copy Cross-Track Bus */
    cfx::CfxHost                   cfx_host_;

public:
    /* Lock-free per-track live .cfx insert slot (SPSC MIDI ring + atomic 60 FPS telemetry) */
    struct TrackCfxSlotRt {
        std::string name;
        std::shared_ptr<cfx::CfxLoadedPlugin> loaded;
        std::shared_ptr<cfx::CfxShellInstance> inst;
        std::atomic<bool>     bypassed{false};
        std::atomic<float>    in_peak_l{0.0f};
        std::atomic<float>    in_peak_r{0.0f};
        std::atomic<float>    out_peak_l{0.0f};
        std::atomic<float>    out_peak_r{0.0f};
        std::atomic<float>    gr_db{0.0f};
        std::atomic<uint64_t> cpu_ns{0u};
        std::array<std::atomic<float>, 16> rta_bins{};

        /* Lock-free 32-entry SPSC MIDI queue (UI thread pushes -> RT audio thread drains) */
        static constexpr uint32_t kMidiCap = 32u;
        CfxMidiEvent          midi_ring[kMidiCap]{};
        std::atomic<uint32_t> midi_w{0u};
        std::atomic<uint32_t> midi_r{0u};

        bool push_midi_ui(const CfxMidiEvent &ev) noexcept {
            const uint32_t w = midi_w.load(std::memory_order_relaxed);
            const uint32_t next = (w + 1u) % kMidiCap;
            if (next == midi_r.load(std::memory_order_acquire)) return false;
            midi_ring[w] = ev;
            midi_w.store(next, std::memory_order_release);
            return true;
        }
        uint32_t pop_midi_rt(CfxMidiEvent *dst, uint32_t cap) noexcept {
            uint32_t n = 0u;
            uint32_t r = midi_r.load(std::memory_order_relaxed);
            const uint32_t w = midi_w.load(std::memory_order_acquire);
            while (r != w && n < cap) {
                dst[n++] = midi_ring[r];
                r = (r + 1u) % kMidiCap;
            }
            if (n > 0u) midi_r.store(r, std::memory_order_release);
            return n;
        }
    };

    struct TrackCfxChainSnapshot {
        std::vector<std::shared_ptr<TrackCfxSlotRt>> slots;
    };

private:
    struct RetiredCfxSnapshot {
        uint64_t retire_epoch = 0u;
        std::unique_ptr<TrackCfxChainSnapshot> snap;
    };
    std::atomic<uint64_t> rt_epoch_{0u};
    std::array<std::vector<std::shared_ptr<TrackCfxSlotRt>>, kMaxTracks> track_cfx_ui_{};
    std::array<std::unique_ptr<TrackCfxChainSnapshot>, kMaxTracks> track_cfx_owner_{};
    std::array<std::atomic<const TrackCfxChainSnapshot *>, kMaxTracks> track_cfx_rt_{};
    std::vector<RetiredCfxSnapshot> retired_cfx_snaps_;
    std::vector<float> cfx_in_l_, cfx_in_r_, cfx_out_l_, cfx_out_r_;
    void publish_track_cfx_rcu(uint32_t track);

    /* v6.4.0 Integrated Sovereign ChronoIEM v2.3.0 (CMON2 < 5 ms Wi-Fi Stage IEM) */
    chrono::iem::ChronoIemServer   iem_srv_{48000u, 24u};

    /* ARCH-06 Broadcast Cartwall-64, Smooth Scene Morphing & Tactile Surfaces (MCU / OSC / HID) */
    lanvid::audio::Cartwall64      cartwall_;
    lanvid::audio::SceneMorpher    scene_morph_;
    std::array<float, kMaxTracks>  morph_fader_buf_{};
    std::array<float, kMaxTracks>  morph_pan_buf_{};
    lanvid::surface::McuSurface    mcu_surface_;
    lanvid::surface::OscSurface    osc_surface_;
    lanvid::surface::HidSurface    hid_surface_;
    std::atomic<const daw::nle::NleTimelineEngine *> nle_timeline_rt_{nullptr};

public:
    void set_nle_timeline_rt(const daw::nle::NleTimelineEngine *tl) noexcept {
        nle_timeline_rt_.store(tl, std::memory_order_release);
    }
    lanvid::audio::Cartwall64         &cartwall() noexcept { return cartwall_; }
    const lanvid::audio::Cartwall64   &cartwall() const noexcept { return cartwall_; }
    lanvid::audio::SceneMorpher       &scene_morpher() noexcept { return scene_morph_; }
    const lanvid::audio::SceneMorpher &scene_morpher() const noexcept { return scene_morph_; }
    lanvid::surface::McuSurface       &mcu_surface() noexcept { return mcu_surface_; }
    const lanvid::surface::McuSurface &mcu_surface() const noexcept { return mcu_surface_; }
    lanvid::surface::OscSurface       &osc_surface() noexcept { return osc_surface_; }
    const lanvid::surface::OscSurface &osc_surface() const noexcept { return osc_surface_; }
    lanvid::surface::HidSurface       &hid_surface() noexcept { return hid_surface_; }
    const lanvid::surface::HidSurface &hid_surface() const noexcept { return hid_surface_; }
    void capture_scene(uint32_t scene_idx) noexcept;
    bool start_scene_morph(uint32_t scene_idx, float duration_sec,
                           lanvid::audio::MorphCurve curve = lanvid::audio::MorphCurve::Cosine) noexcept;
    graph::BroadcastBusGraph       &bus_graph() noexcept { return bus_graph_; }
    dsp::FixedFxArena              &fx_arena() noexcept { return fx_arena_; }
    dsp::ChainFxRack               &chain_fx(uint32_t ch) noexcept { return ch_chain_fx_[ch % 256u]; }
    graph::InternalSignalGenerator &signal_gen() noexcept { return sig_gen_; }
    monitor::SoloMonitorEngine     &solo_monitor() noexcept { return solo_mon_; }
    const monitor::SoloMonitorEngine &solo_monitor() const noexcept { return solo_mon_; }
    monitor::TalkbackMatrix        &talkback() noexcept { return tb_matrix_; }
    const monitor::TalkbackMatrix  &talkback() const noexcept { return tb_matrix_; }
    monitor::AfvEngine             &afv() noexcept { return afv_engine_; }
    const monitor::AfvEngine       &afv() const noexcept { return afv_engine_; }
    show::CuePlayer                &cue_player() noexcept { return cue_player_; }
    show::IsoRecorderVsc           &iso_recorder() noexcept { return iso_rec_; }
    show::SnapshotManager          &snapshots() noexcept { return snapshots_; }
    show::ActionGpioEngine         &actions() noexcept { return actions_; }
    cluster::ConsoleClusterNode    &cluster() noexcept { return cluster_; }
    const cluster::ConsoleClusterNode &cluster() const noexcept { return cluster_; }
    dsp::MeterBridgeEngine         &meter_bridge() noexcept { return meter_bridge_; }
    const dsp::MeterBridgeEngine   &meter_bridge() const noexcept { return meter_bridge_; }
    control::SurfaceHub            &surface_hub() noexcept { return surface_hub_; }
    const control::SurfaceHub      &surface_hub() const noexcept { return surface_hub_; }
    cfx::CfxHost                   &cfx_host() noexcept { return cfx_host_; }
    const cfx::CfxHost             &cfx_host() const noexcept { return cfx_host_; }
    std::shared_ptr<TrackCfxSlotRt> add_track_cfx(uint32_t track, const std::string &plugin_name, std::string &err);
    bool                            remove_track_cfx(uint32_t track, size_t slot_idx);
    void                            clear_track_cfx(uint32_t track);
    void                            set_track_cfx_bypass(uint32_t track, size_t slot_idx, bool bypassed);
    std::shared_ptr<TrackCfxSlotRt> get_track_cfx(uint32_t track, size_t slot_idx) const;
    size_t                          track_cfx_count(uint32_t track) const;
    void                            reclaim_retired_cfx_chains();
    chrono::iem::ChronoIemServer   &iem_server() noexcept { return iem_srv_; }
    const chrono::iem::ChronoIemServer &iem_server() const noexcept { return iem_srv_; }
    show::ShowContext               show_context() noexcept {
        return { &bus_graph_, &fx_arena_, ch_chain_fx_.get(), &solo_mon_, &tb_matrix_, &afv_engine_, &cue_player_, &snapshots_, &actions_ };
    }
};

const char *link_state_label(uint32_t engine_state);

} /* namespace daw */
#endif
