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

#include <atomic>
#include <cstdint>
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

struct DeviceInfo {
    std::string name;
    std::string driver_type = "WASAPI"; /* "ASIO" | "WASAPI" | "CoreAudio" | "ALSA" | "CrossLink" */
    uint32_t inputs = 0u, outputs = 0u;
    double sample_rate = 0.0;
};

struct DeviceConfig {
    std::string name;            /* "ASIO:<driver>", "WASAPI_LOOPBACK", or WASAPI endpoint substring, "" = default */
    std::string capture_name;    /* optional explicit Windows eCapture endpoint substring */
    uint32_t sample_rate = 48000u;
    uint32_t block = 256u;       /* requested IO buffer size */
    bool strict_asio = false;    /* if true, do not silently fall back to WASAPI when ASIO open fails */
    bool wasapi_loopback = false;/* capture PC system audio via AUDCLNT_STREAMFLAGS_LOOPBACK */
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
    uint32_t inputs() const;
    uint32_t outputs() const;
    uint32_t block() const;
    uint32_t sample_rate() const;
    std::vector<std::string> input_channel_names() const;
    std::vector<std::string> output_channel_names() const;
    std::string describe() const;
    std::string last_error() const;
    uint64_t xruns() const;
    uint64_t callbacks() const;
    static std::vector<DeviceInfo> list();
#ifdef _WIN32
    static std::vector<DeviceInfo> list_capture_devices();
    static std::vector<DeviceInfo> list_asio_drivers();
    static std::vector<DeviceInfo> list_all_os_devices();
    static void set_custom_asio_factory_for_test(CustomAsioFactory fn) noexcept;
#else
    static std::vector<DeviceInfo> list_capture_devices() { return {}; }
    static std::vector<DeviceInfo> list_asio_drivers() { return {}; }
    static std::vector<DeviceInfo> list_all_os_devices() { return list(); }
#endif

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

} /* namespace daw::io */
#endif
