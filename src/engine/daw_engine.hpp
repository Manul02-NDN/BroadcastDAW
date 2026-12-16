/*
 * BroadcastDAW engine: 256 mono tracks, deterministic real-time mixer, multitrack WAV / BWF record and playback through
 * lock-free disk rings, physical I/O (CoreAudio / WASAPI) and CrossLink Direct (256 In / 256 Out over a named SHM slot).
 *
 * Threads
 *   audio   the device callback (Hybrid Monitor + CrossLink) or the engine clock thread (Pure CrossLink Engine Clock)
 *           calls process() once per block: CrossLink In -> tracks (clip / input) -> channel DSP -> outputs ->
 *           CrossLink Out + driver clock. No allocation, no locks, no system calls besides the SHM atomics.
 *   disk    prefetches clip samples into per-track play rings, drains per-track record rings into WAV writers,
 *           runs the transport state machine (preroll before Playing, writers opened before Recording).
 *   UI      writes parameters (atomics) and routing; reads meters and the status snapshot.
 *
 * Unity Direct: a track whose strip is bit-transparent (StripParams::unity()) and that is the only source of a
 * direct output (HW Out n or CrossLink Out n) is copied sample by sample as 24-bit integers: a recorded or received
 * signal leaves the DAW bit-identical. Recording always stores the track's raw source (pre-DSP), so
 * CrossLink In -> Record is bit-exact by construction.
 */
#ifndef DAW_ENGINE_HPP
#define DAW_ENGINE_HPP

#include "core/daw_core.hpp"
#include "dsp/channel_strip.hpp"
#include "io/audio_device.hpp"
#include "io/crosslink_direct.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace daw {

enum class InKind : uint8_t { None = 0, Hw = 1, CrossLink = 2 };
enum class OutKind : uint8_t { Master = 0, Hw = 1, CrossLink = 2, None = 3 };
enum class ClockMode : uint8_t { PureEngine = 0, Hybrid = 1, Manual = 2 /* tests: the caller drives process() */ };
enum class TransportState : uint8_t { Stopped = 0, Playing = 1, Recording = 2 };

struct SessionConfig {
    uint32_t sample_rate = 48000u;   /* 48000 / 96000 */
    uint32_t block = 256u;           /* Pure clock block; Hybrid: requested device buffer */
    ClockMode clock = ClockMode::PureEngine;
    std::string device;              /* Hybrid: device name substring ("" = default output) */
    bool crosslink = true;           /* map the CrossLink Direct slot */
    std::string cl_slot = "CrossLink_DAW_Direct";
    uint16_t rec_bits = 24u;         /* 24 | 32 */
    std::string rec_dir;             /* "" = no recording possible */
};

struct Track {
    dsp::StripParams p;
    std::atomic<uint8_t> in_kind{0u};
    std::atomic<uint16_t> in_ch{0u};
    std::atomic<uint8_t> out_kind{0u};
    std::atomic<uint16_t> out_ch{0u};
    std::atomic<bool> arm{false};
    std::atomic<bool> has_clip{false};
    std::atomic<bool> clip_eof{false};
    AtomicMeter meter;
    std::atomic<float> gr_db{0.0f};  /* largest gain reduction of gate / comp / limiter (UI) */
    /* engine-owned */
    dsp::ChannelStrip strip;
    SampleRing play, rec;
    std::string clip_path;           /* guarded by Engine::files_m_ */
};

struct EngineStatus {
    bool running = false;
    TransportState transport = TransportState::Stopped;
    uint64_t position = 0u;          /* samples since locate */
    uint32_t sample_rate = 0u, block = 0u;
    ClockMode clock = ClockMode::PureEngine;
    std::string device;              /* description */
    bool cl_open = false;
    std::string cl_slot;
    bool cl_engine = false;          /* a CrossLink engine serves the slot */
    uint32_t cl_engine_rate = 0u;
    crosslink::LinkTelemetry link;   /* engine_state = CL_LINK_OFFLINE without an engine */
    uint64_t blocks = 0u;
    uint64_t disk_underruns = 0u, rec_overruns = 0u, device_xruns = 0u, cl_rx_underruns = 0u, cl_tx_overruns = 0u, late_blocks = 0u;
    uint32_t clips = 0u, armed = 0u, recording_files = 0u;
    uint64_t recorded_frames = 0u;
    double disk_max_ms = 0.0;      /* longest disk-thread pass since start (the record ring covers rec_headroom_ms) */
    double rec_headroom_ms = 0.0;
    double dsp_load_pct = 0.0;       /* worst process() time / block period over the last second */
    double cpu_pct = 0.0, ram_mb = 0.0;
    std::string message;
};

class Engine {
public:
    Engine();
    ~Engine();
    Engine(const Engine &) = delete;
    Engine &operator=(const Engine &) = delete;

    bool start(const SessionConfig &cfg, std::string &err);
    void stop();
    bool running() const { return running_.load(std::memory_order_acquire); }
    SessionConfig config() const;
    void set_record_dir(const std::string &dir);
    void set_rec_bits(uint16_t bits);

    Track &track(uint32_t i) { return *tracks_[i]; }
    const Track &track(uint32_t i) const { return *tracks_[i]; }

    /* transport */
    bool play();
    bool record();
    void stop_transport();
    void locate(uint64_t sample);
    TransportState transport() const { return static_cast<TransportState>(state_.load(std::memory_order_acquire)); }

    /* clips: track_001.wav .. track_256.wav (or any *.wav in name order); only while stopped. Returns clips loaded. */
    int load_clips(const std::string &dir, std::string &err);
    void clear_clips();
    std::string clip_name(uint32_t t) const;

    /* routing helpers (UI) */
    void set_input(uint32_t t, InKind k, uint16_t ch);
    void set_output(uint32_t t, OutKind k, uint16_t ch);
    /* 1-Click Patch 1:1: tracks 1..n <- CrossLink In 1..n (armed) / tracks 1..n -> CrossLink Out 1..n */
    void patch_cl_inputs(uint32_t n);
    void patch_cl_outputs(uint32_t n);
    void patch_hw_inputs(uint32_t n);
    void reset_tracks();
    /* recomputes the Silent-Skip mask (assigned, unmuted CrossLink outputs) and publishes it to the slot */
    void update_routing();
    std::array<uint64_t, 4> active_cl_mask() const;

    /* master */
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

    /* the real-time entry point (public for tests that drive the engine block by block) */
    void process(const int32_t *const *hw_in, uint32_t hw_in_ch, int32_t *const *hw_out, uint32_t hw_out_ch, uint32_t n, int64_t t_ns);

private:
    void disk_main();
    void clock_main();
    void rt_block(const int32_t *const *hw_in, uint32_t hw_in_ch, int32_t *const *hw_out, uint32_t hw_out_ch, uint32_t n, int64_t t_ns);
    void wait_rt_state(uint8_t s);

    std::array<std::unique_ptr<Track>, kMaxTracks> tracks_;
    SessionConfig cfg_;
    mutable std::mutex cfg_m_, files_m_;
    std::atomic<bool> running_{false}, quit_{false};
    std::atomic<uint64_t> epoch_{0u};

    /* transport: req_ by the UI, state_ by the disk thread, rt_state_ acknowledged by the audio thread */
    enum Req : uint8_t { ReqNone = 0, ReqPlay, ReqRecord, ReqStop, ReqLocate };
    std::atomic<uint8_t> req_{ReqNone};
    std::atomic<uint64_t> req_pos_{0u};
    /* run_state_: what the audio thread does; state_: the public state (Stopped only once every file is closed) */
    std::atomic<uint8_t> state_{0u}, run_state_{0u}, rt_state_{0u};
    std::atomic<uint64_t> position_{0u};
    std::atomic<uint64_t> rt_blocks_{0u};

    /* audio-thread scratch (allocated in start) */
    std::vector<int32_t> cl_in_, cl_out_, hw_out_i_, src_;
    std::vector<float> cl_out_f_, hw_out_f_, x_, mst_l_, mst_r_;
    std::vector<uint8_t> cl_out_kind_, hw_out_kind_; /* per block: 0 none, 1 int (single unity source), 2 float */
    std::vector<int32_t *> cl_in_ptr_, cl_out_ptr_;

    /* counters */
    std::atomic<uint64_t> disk_underruns_{0u}, rec_overruns_{0u}, late_blocks_{0u}, recorded_frames_{0u};
    std::atomic<uint32_t> rec_files_{0u};
    std::atomic<int64_t> worst_ns_{0}, disk_max_ns_{0};
    std::atomic<double> dsp_load_{0.0};
    mutable std::mutex proc_m_;
    mutable ProcSample proc_prev_{};
    mutable double cpu_pct_ = 0.0;

    io::CrossLinkDirect cl_;
    io::AudioDevice dev_;
    io::NodeLauncher node_;
    std::string node_args_;
    std::thread disk_th_, clock_th_;
    std::array<uint64_t, 4> mask_{};
    float master_g_ = 1.0f;
    uint32_t rt_rate_ = 48000u; /* the session rate, readable by the audio thread without a lock */
};

const char *link_state_label(uint32_t engine_state);

} /* namespace daw */
#endif
