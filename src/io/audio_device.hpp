/*
 * Physical audio device of the DAW (Hybrid Monitor + CrossLink mode): one device opened for input and/or output,
 * its callback drives the whole engine (mixer, disk rings, CrossLink Direct exchange).
 *   macOS:   CoreAudio HAL IOProc (AudioDeviceCreateIOProcID) on the chosen device
 *   Windows: WASAPI shared mode, event driven, render endpoint (+ the capture endpoint of the same name if any)
 * The device's sample rate is never changed: a device that does not already run at the session rate is refused.
 * Audio crosses the callback as planar 24-bit-in-int32 (float32 devices are converted exactly at the edge).
 */
#ifndef DAW_AUDIO_DEVICE_HPP
#define DAW_AUDIO_DEVICE_HPP

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace daw::io {

struct DeviceInfo {
    std::string name;
    uint32_t inputs = 0u, outputs = 0u;
    double sample_rate = 0.0;
};

struct DeviceConfig {
    std::string name;            /* substring of the device name, "" = system default output */
    uint32_t sample_rate = 48000u;
    uint32_t block = 256u;       /* requested IO buffer (macOS: per-process buffer size; Windows: informational) */
};

/* in[c] / out[c]: planar lanes of n frames (in_ch / out_ch lanes) */
using DeviceCallback = std::function<void(const int32_t *const *in, uint32_t in_ch, int32_t *const *out, uint32_t out_ch, uint32_t n, int64_t host_ns)>;

class AudioDevice {
public:
    AudioDevice();
    ~AudioDevice();
    bool open(const DeviceConfig &cfg, DeviceCallback cb, std::string &err);
    bool start(std::string &err);
    void stop();
    void close();
    bool is_open() const;
    bool running() const;
    uint32_t inputs() const;
    uint32_t outputs() const;
    uint32_t block() const;
    std::string describe() const;
    uint64_t xruns() const;
    uint64_t callbacks() const;
    static std::vector<DeviceInfo> list();

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

} /* namespace daw::io */
#endif
