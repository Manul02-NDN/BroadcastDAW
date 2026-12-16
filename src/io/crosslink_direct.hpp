/*
 * CrossLink Direct: the DAW plays the driver side of a named CrossLink SHM bus v2 slot ("CrossLink_DAW_Direct" by
 * default; crosslink_node --shm-name CrossLink_DAW_Direct serves it). Per audio block, on the audio thread:
 *   read  n frames x 256 ch from the rx ring  (network -> DAW "CrossLink In 1..256")
 *   write n frames x 256 ch to the tx ring    (DAW "CrossLink Out 1..256" -> network)
 *   publish the driver clock (sample time <-> monotonic ns), heartbeat and IO block size
 * No allocation, no locks. The UI reads the engine's link telemetry from the slot header in O(1) (Link Pill) and the
 * engine thread publishes the active-output mask (Silent-Skip, 0 bps on unused channels).
 */
#ifndef DAW_CROSSLINK_DIRECT_HPP
#define DAW_CROSSLINK_DIRECT_HPP

#include "crosslink/cl_shm_map.hpp"

#include <atomic>
#include <cstdint>
#include <string>

namespace daw::io {

class CrossLinkDirect {
public:
    ~CrossLinkDirect() { close(); }
    /* maps (creates if missing) the slot; the engine may start before or after the DAW */
    bool open(const std::string &slot_name);
    void close();
    bool is_open() const { return map_.is_open(); }
    const std::string &slot() const { return slot_; }

    /* audio thread, once per block, before the mixer: n frames x 256 lanes from the rx ring (zeros without an engine) */
    void read_inputs(int32_t *const *in256, uint32_t n);
    /* audio thread, after the mixer: n frames x 256 lanes into the tx ring, then the driver clock + heartbeat */
    void write_outputs(const int32_t *const *out256, uint32_t n, int64_t block_time_ns, uint32_t sample_rate);
    /* audio thread: the DAW stopped clocking the slot (stream end) */
    void idle();

    bool engine_alive() const;
    uint32_t engine_rate() const; /* the rate the engine runs the slot at (0 = no engine) */
    /* UI thread: Link Pill */
    bool telemetry(crosslink::LinkTelemetry &t) const;
    /* engine/UI thread: outputs that are assigned and not muted */
    void publish_mask(const uint64_t mask[4]);

    uint64_t rx_underruns() const;
    uint64_t tx_overruns() const;
    uint64_t frames_exchanged() const { return frames_.load(std::memory_order_relaxed); }

private:
    crosslink::ShmMapping map_;
    std::string slot_;
    std::atomic<uint64_t> frames_{0u};
    uint64_t sample_time_ = 0u;
    bool engine_tx_ = false;
    std::atomic<uint64_t> rx_underruns_{0u};
    bool engine_was_alive_ = false;
};

/* starts / stops a local crosslink_node serving a slot; opens CrossLink Studio */
class NodeLauncher {
public:
    ~NodeLauncher() { stop(); }
    /* args: the full crosslink_node argument list (without the executable) */
    bool start(const std::string &exe, const std::string &args, std::string &err, const std::string &log_path = std::string()); /* log: stdout+stderr */
    void stop();
    bool running() const;
    static bool open_studio(std::string &err);
    /* finds crosslink_node next to the DAW, in ../CrossLink/build-*, or on PATH ("" = not found) */
    static std::string find_node();

private:
#if defined(_WIN32)
    void *proc_ = nullptr; /* HANDLE */
#else
    int pid_ = 0;
#endif
};

} /* namespace daw::io */
#endif
