/*
 * Physical audio device of the DAW (Hybrid Monitor + CrossLink mode): one device opened for input and/or output,
 * its callback drives the whole engine (mixer, disk rings, CrossLink Direct exchange).
 *   macOS:   CoreAudio HAL IOProc (AudioDeviceCreateIOProcID) on the chosen device
 *   Windows: Sovereign MIT STA ASIO host (zero Steinberg SDK headers) + WASAPI shared mode event-driven backend
 * The device's sample rate is never changed: a device that does not already run at the session rate is refused.
 * Audio crosses the callback as planar 24-bit-in-int32 (float32/int24/int32/int16 devices converted at the edge).
 * Copyright (c) 2026 BroadcastDAW / LanVid Contributors. Licensed under the MIT License.
 */
#ifndef DAW_AUDIO_DEVICE_HPP
#define DAW_AUDIO_DEVICE_HPP

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <unknwn.h>
#endif

namespace daw::io {

enum class EndpointKind : uint8_t {
    Disabled       = 0, /* Вимкнено */
    WasapiCapture  = 1, /* Windows eCapture (мікрофон / лінійний вхід) */
    WasapiLoopback = 2, /* Windows eRender + AUDCLNT_STREAMFLAGS_LOOPBACK */
    WasapiRender   = 3, /* Windows eRender (динаміки / навушники / вихід) */
    Asio           = 4, /* Нативний ASIO драйвер */
    CrossLink      = 5  /* CrossLink Direct 256x256 SHM */
};

struct EndpointConfig {
    EndpointKind kind = EndpointKind::Disabled;
    std::string  id; /* Назва пристрою / драйвера ("" = типовий системний пристрій) */
    bool operator==(const EndpointConfig &o) const { return kind == o.kind && id == o.id; }
    bool operator!=(const EndpointConfig &o) const { return !(*this == o); }
};

/* Lock-free SPSC planar s24 ring buffer with smooth proportional micro-ASRC clock-drift tracking (rt_alloc == 0). */
class SpscAudioRing {
public:
    static constexpr uint32_t kCapacity = 16384u; /* power of 2 (~341 ms @ 48 kHz) */
    static constexpr uint32_t kMask     = kCapacity - 1u;

    void reset(uint32_t channels, uint32_t target_fill_frames = 1024u) {
        channels_ = std::max<uint32_t>(1u, channels);
        target_fill_ = std::clamp<uint32_t>(target_fill_frames, 256u, kCapacity / 2u);
        buf_.assign(static_cast<size_t>(channels_) * kCapacity, 0);
        write_pos_.store(0u, std::memory_order_relaxed);
        read_pos_.store(0u, std::memory_order_relaxed);
        frac_pos_ = 0.0;
        primed_ = false;
        underruns_.store(0u, std::memory_order_relaxed);
        overruns_.store(0u, std::memory_order_relaxed);
    }

    /* Producer thread (input capture): zero allocations, zero locks. */
    void push_planar(const int32_t *const *in, uint32_t in_ch, uint32_t frames) noexcept {
        if (frames == 0u || buf_.empty()) return;
        const uint64_t w = write_pos_.load(std::memory_order_relaxed);
        const uint64_t r = read_pos_.load(std::memory_order_acquire);
        const uint64_t used = (w >= r) ? (w - r) : 0u;
        if (used + frames >= kCapacity - 64u) {
            overruns_.fetch_add(1u, std::memory_order_relaxed);
            return;
        }
        const uint32_t ch_use = std::min<uint32_t>(channels_, in_ch);
        for (uint32_t c = 0u; c < channels_; ++c) {
            int32_t *dst = buf_.data() + static_cast<size_t>(c) * kCapacity;
            if (c < ch_use && in && in[c]) {
                const int32_t *src = in[c];
                for (uint32_t i = 0u; i < frames; ++i) {
                    dst[(w + i) & kMask] = src[i];
                }
            } else {
                for (uint32_t i = 0u; i < frames; ++i) {
                    dst[(w + i) & kMask] = 0;
                }
            }
        }
        write_pos_.store(w + frames, std::memory_order_release);
    }

    /* Consumer thread (master clock): zero allocations, zero locks, linear micro-ASRC drift tracking. */
    void pop_planar_asrc(int32_t *const *out, uint32_t out_ch, uint32_t frames) noexcept {
        if (frames == 0u || !out) return;
        const uint32_t ch_use = std::min<uint32_t>(channels_, out_ch);
        if (buf_.empty()) {
            for (uint32_t c = 0u; c < out_ch; ++c)
                if (out[c]) std::memset(out[c], 0, static_cast<size_t>(frames) * sizeof(int32_t));
            return;
        }
        const uint64_t w = write_pos_.load(std::memory_order_acquire);
        uint64_t r = read_pos_.load(std::memory_order_relaxed);
        uint64_t avail = (w >= r) ? (w - r) : 0u;

        if (!primed_) {
            if (avail < target_fill_) {
                for (uint32_t c = 0u; c < out_ch; ++c)
                    if (out[c]) std::memset(out[c], 0, static_cast<size_t>(frames) * sizeof(int32_t));
                return;
            }
            primed_ = true;
        }

        if (avail < static_cast<uint64_t>(frames) + 4u) {
            underruns_.fetch_add(1u, std::memory_order_relaxed);
            for (uint32_t c = 0u; c < out_ch; ++c)
                if (out[c]) std::memset(out[c], 0, static_cast<size_t>(frames) * sizeof(int32_t));
            primed_ = false;
            return;
        }
        if (avail > kCapacity - 1024u) {
            r = w - target_fill_;
            frac_pos_ = 0.0;
            avail = target_fill_;
            overruns_.fetch_add(1u, std::memory_order_relaxed);
        }

        /* Smooth proportional micro-ASRC step (+-0.2% max pitch drift, click-free) */
        const double err = static_cast<double>(static_cast<int64_t>(avail) - static_cast<int64_t>(target_fill_));
        const double step = 1.0 + std::clamp(err * 1.0e-6, -0.002, 0.002);

        double pos = frac_pos_;
        for (uint32_t i = 0u; i < frames; ++i) {
            const uint64_t idx0 = r + static_cast<uint64_t>(pos);
            const uint64_t idx1 = idx0 + 1u;
            const double frac = pos - std::floor(pos);
            for (uint32_t c = 0u; c < ch_use; ++c) {
                if (!out[c]) continue;
                const int32_t *src = buf_.data() + static_cast<size_t>(c) * kCapacity;
                const double s0 = static_cast<double>(src[idx0 & kMask]);
                const double s1 = static_cast<double>(src[idx1 & kMask]);
                out[c][i] = static_cast<int32_t>(std::llround(s0 + (s1 - s0) * frac));
            }
            for (uint32_t c = ch_use; c < out_ch; ++c) {
                if (out[c]) out[c][i] = 0;
            }
            pos += step;
        }
        const uint64_t consumed = static_cast<uint64_t>(pos);
        frac_pos_ = pos - static_cast<double>(consumed);
        read_pos_.store(r + consumed, std::memory_order_release);
    }

    uint32_t channels() const noexcept { return channels_; }
    uint64_t available() const noexcept {
        const uint64_t w = write_pos_.load(std::memory_order_acquire);
        const uint64_t r = read_pos_.load(std::memory_order_acquire);
        return (w >= r) ? (w - r) : 0u;
    }
    uint64_t underruns() const noexcept { return underruns_.load(std::memory_order_relaxed); }
    uint64_t overruns() const noexcept { return overruns_.load(std::memory_order_relaxed); }

private:
    uint32_t channels_ = 0u;
    uint32_t target_fill_ = 1024u;
    std::vector<int32_t> buf_;
    std::atomic<uint64_t> write_pos_{0u};
    std::atomic<uint64_t> read_pos_{0u};
    double frac_pos_ = 0.0;
    bool primed_ = false;
    std::atomic<uint64_t> underruns_{0u};
    std::atomic<uint64_t> overruns_{0u};
};

struct DeviceInfo {
    std::string name;
    std::string driver_type = "WASAPI"; /* "ASIO" | "WASAPI" | "WASAPI-IN" | "LOOPBACK" | "CoreAudio" | "ALSA" | "CrossLink" | "Disabled" */
    EndpointKind endpoint_kind = EndpointKind::WasapiRender;
    std::string endpoint_id;
    uint32_t inputs = 0u, outputs = 0u;
    double sample_rate = 0.0;
    bool is_default = false;
    bool unplugged = false;
};

struct DeviceConfig {
    std::string name;            /* legacy: "ASIO:<driver>", "WASAPI_LOOPBACK", or WASAPI endpoint substring, "" = default */
    std::string capture_name;    /* legacy: optional explicit Windows eCapture endpoint substring */
    EndpointConfig input{ EndpointKind::WasapiCapture, "" };
    EndpointConfig output{ EndpointKind::WasapiRender, "" };
    bool use_split_endpoints = false; /* when true, opens independent input & output endpoints */
    uint32_t sample_rate = 48000u;
    uint32_t block = 256u;       /* requested IO buffer size */
    bool strict_asio = false;    /* if true, do not silently fall back to WASAPI when ASIO open fails */
    bool wasapi_loopback = false;/* legacy: capture PC system audio via AUDCLNT_STREAMFLAGS_LOOPBACK */
};

/* in[c] / out[c]: planar lanes of n frames (in_ch / out_ch lanes) */
using DeviceCallback = std::function<void(const int32_t *const *in, uint32_t in_ch, int32_t *const *out, uint32_t out_ch, uint32_t n, int64_t host_ns)>;

#ifdef _WIN32
/* Sovereign MIT 64-bit Windows COM vtable bridge for ASIO (100% own MIT code, zero third-party SDK headers). */
constexpr long kAsioSampleTypeInt16LSB   = 16;
constexpr long kAsioSampleTypeInt24LSB   = 17; /* 3-byte packed little-endian signed 24-bit */
constexpr long kAsioSampleTypeInt32LSB   = 18;
constexpr long kAsioSampleTypeFloat32LSB = 19;
constexpr long kAsioSampleTypeFloat64LSB = 20;
constexpr long kAsioSampleTypeInt32LSB16 = 24; /* 32-bit container with 16-bit signed LSB data */
constexpr long kAsioSampleTypeInt32LSB18 = 25; /* 32-bit container with 18-bit signed LSB data */
constexpr long kAsioSampleTypeInt32LSB20 = 26; /* 32-bit container with 20-bit signed LSB data */
constexpr long kAsioSampleTypeInt32LSB24 = 27; /* 32-bit container with 24-bit signed LSB data */

constexpr long kAsioMsgSelectorSupported = 1;
constexpr long kAsioMsgEngineVersion     = 2;
constexpr long kAsioMsgResetRequest      = 3;
constexpr long kAsioMsgBufferSizeChange  = 4;
constexpr long kAsioMsgResyncRequest     = 5;
constexpr long kAsioMsgLatenciesChanged  = 6;
constexpr long kAsioMsgSupportsTimeInfo  = 7;

#pragma pack(push, 4)
struct SovereignAsioBufInfo {
    long  isInput;
    long  channelNum;
    void *buffers[2];
};

struct SovereignAsioChanInfo {
    long channel;
    long isInput;
    long isActive;
    long channelGroup;
    long type;
    char name[32];
};

struct SovereignAsioCallbacks {
    void (*bufferSwitch)(long doubleBufferIndex, long directProcess);
    void (*sampleRateDidChange)(double sRate);
    long (*asioMessage)(long selector, long value, void *message, double *opt);
    void *(*bufferSwitchTimeInfo)(void *params, long doubleBufferIndex, long directProcess);
};
#pragma pack(pop)

struct ISovereignAsio : public IUnknown {
    virtual long __stdcall init(void *sysHandle) = 0;
    virtual void __stdcall getDriverName(char *name) = 0;
    virtual long __stdcall getDriverVersion() = 0;
    virtual void __stdcall getErrorMessage(char *string) = 0;
    virtual long __stdcall start() = 0;
    virtual long __stdcall stop() = 0;
    virtual long __stdcall getChannels(long *numInputChannels, long *numOutputChannels) = 0;
    virtual long __stdcall getLatencies(long *inputLatency, long *outputLatency) = 0;
    virtual long __stdcall getBufferSize(long *minSize, long *maxSize, long *preferredSize, long *granularity) = 0;
    virtual long __stdcall canSampleRate(double sampleRate) = 0;
    virtual long __stdcall getSampleRate(double *sampleRate) = 0;
    virtual long __stdcall setSampleRate(double sampleRate) = 0;
    virtual long __stdcall getClockSources(void *clocks, long *numSources) = 0;
    virtual long __stdcall setClockSource(long reference) = 0;
    virtual long __stdcall getSamplePosition(void *sPos, void *tStamp) = 0;
    virtual long __stdcall getChannelInfo(SovereignAsioChanInfo *info) = 0;
    virtual long __stdcall createBuffers(SovereignAsioBufInfo *bufferInfos, long numChannels, long bufferSize, SovereignAsioCallbacks *callbacks) = 0;
    virtual long __stdcall disposeBuffers() = 0;
    virtual long __stdcall controlPanel() = 0;
    virtual long __stdcall future(long selector, void *opt) = 0;
    virtual long __stdcall outputReady() = 0;
};

using CustomAsioFactory = ISovereignAsio *(*)(const std::string &driver_name);

bool is_supported_asio_sample_type(long sample_type) noexcept;
bool asio_unpack_to_s24(long sample_type, const void *src, int32_t *dst_s24, uint32_t frames) noexcept;
bool asio_pack_from_s24(long sample_type, const int32_t *src_s24, void *dst, uint32_t frames) noexcept;
long asio_handle_message(long selector, long value, void *message, double *opt) noexcept;
#endif

class AudioDevice {
public:
    AudioDevice();
    ~AudioDevice();
    bool open(const DeviceConfig &cfg, DeviceCallback cb, std::string &err);
    bool start(std::string &err);
    void stop();
    void close();
#ifdef _WIN32
    bool open_control_panel();
    bool is_asio() const;
#else
    bool open_control_panel() { return false; }
    bool is_asio() const { return false; }
#endif
    bool is_open() const;
    bool running() const;
    bool is_loopback() const;
    bool is_loopback_same_as_output() const;
    bool is_split_duplex() const;
    uint32_t inputs() const;
    uint32_t outputs() const;
    uint32_t block() const;
    uint32_t sample_rate() const;
    std::vector<std::string> input_channel_names() const;
    std::vector<std::string> output_channel_names() const;
    std::string input_describe() const;
    std::string output_describe() const;
    std::string describe() const;
    std::string last_error() const;
    uint64_t xruns() const;
    uint64_t callbacks() const;
    static std::vector<DeviceInfo> list();
#ifdef _WIN32
    static std::vector<DeviceInfo> list_capture_devices();
    static std::vector<DeviceInfo> list_asio_drivers();
    static std::vector<DeviceInfo> list_all_os_devices();
    static std::vector<DeviceInfo> list_input_endpoints();
    static std::vector<DeviceInfo> list_output_endpoints();
    static void set_custom_asio_factory_for_test(CustomAsioFactory fn) noexcept;
#else
    static std::vector<DeviceInfo> list_capture_devices() { return {}; }
    static std::vector<DeviceInfo> list_asio_drivers() { return {}; }
    static std::vector<DeviceInfo> list_all_os_devices() {
        std::vector<DeviceInfo> out;
        DeviceInfo cl{};
        cl.name = "CrossLink (256×256)";
        cl.driver_type = "CrossLink";
        cl.endpoint_kind = EndpointKind::CrossLink;
        cl.endpoint_id = "CROSSLINK";
        cl.inputs = 256u;
        cl.outputs = 256u;
        cl.sample_rate = 48000.0;
        out.push_back(std::move(cl));
        for (auto &d : list()) out.push_back(std::move(d));
        return out;
    }
    static std::vector<DeviceInfo> list_input_endpoints() {
        std::vector<DeviceInfo> v;
        DeviceInfo cl{};
        cl.name = "CrossLink (256×256)";
        cl.driver_type = "CrossLink";
        cl.endpoint_kind = EndpointKind::CrossLink;
        cl.endpoint_id = "CROSSLINK";
        cl.inputs = 256u;
        cl.outputs = 256u;
        cl.sample_rate = 48000.0;
        v.push_back(std::move(cl));
        for (auto &d : list()) v.push_back(std::move(d));
        DeviceInfo off{};
        off.name = "Вимкнено";
        off.driver_type = "Disabled";
        off.endpoint_kind = EndpointKind::Disabled;
        off.endpoint_id = "DISABLED";
        v.push_back(std::move(off));
        return v;
    }
    static std::vector<DeviceInfo> list_output_endpoints() {
        return list_input_endpoints();
    }
#endif

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

} /* namespace daw::io */
#endif
