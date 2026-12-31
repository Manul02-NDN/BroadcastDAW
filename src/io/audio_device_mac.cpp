/* CoreAudio HAL backend of AudioDevice (own code on CoreAudio.framework) */
#include "audio_device.hpp"

#include "core/daw_core.hpp"

#include <CoreAudio/CoreAudio.h>
#include <mach/mach_time.h>

#include <algorithm>
#include <cstdio>

namespace daw::io {

namespace {
std::string dev_name(AudioObjectID id) {
    AudioObjectPropertyAddress a{ kAudioObjectPropertyName, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    CFStringRef s = nullptr;
    UInt32 sz = sizeof(s);
    if (AudioObjectGetPropertyData(id, &a, 0, nullptr, &sz, &s) != noErr || s == nullptr) return std::string();
    char buf[256] = {};
    CFStringGetCString(s, buf, sizeof(buf), kCFStringEncodingUTF8);
    CFRelease(s);
    return buf;
}
uint32_t dev_channels(AudioObjectID id, bool input) {
    AudioObjectPropertyAddress a{ kAudioDevicePropertyStreamConfiguration, input ? kAudioObjectPropertyScopeInput : kAudioObjectPropertyScopeOutput,
                                  kAudioObjectPropertyElementMain };
    UInt32 sz = 0;
    if (AudioObjectGetPropertyDataSize(id, &a, 0, nullptr, &sz) != noErr || sz == 0u) return 0u;
    std::vector<uint8_t> b(sz);
    auto *l = reinterpret_cast<AudioBufferList *>(b.data());
    if (AudioObjectGetPropertyData(id, &a, 0, nullptr, &sz, l) != noErr) return 0u;
    uint32_t n = 0u;
    for (UInt32 i = 0; i < l->mNumberBuffers; ++i) n += l->mBuffers[i].mNumberChannels;
    return n;
}
double dev_rate(AudioObjectID id) {
    AudioObjectPropertyAddress a{ kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    Float64 r = 0.0;
    UInt32 sz = sizeof(r);
    return AudioObjectGetPropertyData(id, &a, 0, nullptr, &sz, &r) == noErr ? r : 0.0;
}
std::vector<AudioObjectID> all_devices() {
    AudioObjectPropertyAddress a{ kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    UInt32 sz = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &a, 0, nullptr, &sz) != noErr) return {};
    std::vector<AudioObjectID> ids(sz / sizeof(AudioObjectID));
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, nullptr, &sz, ids.data()) != noErr) return {};
    return ids;
}
AudioObjectID default_output() {
    AudioObjectPropertyAddress a{ kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    AudioObjectID id = kAudioObjectUnknown;
    UInt32 sz = sizeof(id);
    AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, nullptr, &sz, &id);
    return id;
}
int64_t host_to_ns(UInt64 t) {
    static const mach_timebase_info_data_t tb = [] { mach_timebase_info_data_t x; mach_timebase_info(&x); return x; }();
    return static_cast<int64_t>(t / tb.denom * tb.numer + t % tb.denom * tb.numer / tb.denom);
}
} /* namespace */

struct AudioDevice::Impl {
    AudioObjectID dev = kAudioObjectUnknown;
    AudioDeviceIOProcID proc = nullptr;
    DeviceCallback cb;
    std::string name;
    uint32_t in_ch = 0u, out_ch = 0u, block = 0u;
    double rate = 0.0;
    std::vector<int32_t> in_buf, out_buf;
    std::vector<const int32_t *> in_ptr;
    std::vector<int32_t *> out_ptr;
    std::atomic<bool> running{false};
    std::atomic<uint64_t> xruns{0u}, calls{0u};
    bool promoted = false;
    AudioObjectPropertyAddress overload{ kAudioDeviceProcessorOverload, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };

    static OSStatus on_overload(AudioObjectID, UInt32, const AudioObjectPropertyAddress *, void *self) {
        static_cast<Impl *>(self)->xruns.fetch_add(1u, std::memory_order_relaxed);
        return noErr;
    }
    static OSStatus io(AudioObjectID, const AudioTimeStamp *, const AudioBufferList *in, const AudioTimeStamp *in_t, AudioBufferList *out,
                       const AudioTimeStamp *out_t, void *self) {
        auto *s = static_cast<Impl *>(self);
        if (!s->promoted) { enable_ftz(); s->promoted = true; }
        uint32_t n = 0u;
        if (out != nullptr && out->mNumberBuffers > 0u && out->mBuffers[0].mNumberChannels > 0u)
            n = out->mBuffers[0].mDataByteSize / (sizeof(float) * out->mBuffers[0].mNumberChannels);
        else if (in != nullptr && in->mNumberBuffers > 0u && in->mBuffers[0].mNumberChannels > 0u)
            n = in->mBuffers[0].mDataByteSize / (sizeof(float) * in->mBuffers[0].mNumberChannels);
        n = std::min<uint32_t>(n, kMaxBlock);
        if (n == 0u) return noErr;
        /* input: float32 (interleaved per buffer) -> planar s24 */
        uint32_t c0 = 0u;
        if (in != nullptr)
            for (UInt32 b = 0; b < in->mNumberBuffers && c0 < s->in_ch; ++b) {
                const AudioBuffer &ab = in->mBuffers[b];
                const float *src = static_cast<const float *>(ab.mData);
                for (UInt32 k = 0; k < ab.mNumberChannels && c0 < s->in_ch; ++k, ++c0) {
                    int32_t *d = s->in_buf.data() + static_cast<size_t>(c0) * kMaxBlock;
                    for (uint32_t i = 0; i < n; ++i) d[i] = src != nullptr ? f_to_s24(src[i * ab.mNumberChannels + k]) : 0;
                }
            }
        for (; c0 < s->in_ch; ++c0) std::fill_n(s->in_buf.data() + static_cast<size_t>(c0) * kMaxBlock, n, 0);
        const int64_t t = out_t != nullptr && (out_t->mFlags & kAudioTimeStampHostTimeValid) != 0u ? host_to_ns(out_t->mHostTime)
                         : (in_t != nullptr && (in_t->mFlags & kAudioTimeStampHostTimeValid) != 0u ? host_to_ns(in_t->mHostTime) : mono_ns());
        s->cb(s->in_ptr.data(), s->in_ch, s->out_ptr.data(), s->out_ch, n, t);
        /* output: planar s24 -> float32 */
        c0 = 0u;
        if (out != nullptr)
            for (UInt32 b = 0; b < out->mNumberBuffers; ++b) {
                AudioBuffer &ab = out->mBuffers[b];
                float *dst = static_cast<float *>(ab.mData);
                if (dst == nullptr) continue;
                for (UInt32 k = 0; k < ab.mNumberChannels; ++k, ++c0) {
                    const int32_t *src = c0 < s->out_ch ? s->out_buf.data() + static_cast<size_t>(c0) * kMaxBlock : nullptr;
                    for (uint32_t i = 0; i < n; ++i) dst[i * ab.mNumberChannels + k] = src != nullptr ? s24_to_f(src[i]) : 0.0f;
                }
            }
        s->calls.fetch_add(1u, std::memory_order_relaxed);
        return noErr;
    }
};

AudioDevice::AudioDevice() : impl_(std::make_unique<Impl>()) {}
AudioDevice::~AudioDevice() { close(); }

std::vector<DeviceInfo> AudioDevice::list() {
    std::vector<DeviceInfo> v;
    for (AudioObjectID id : all_devices()) {
        DeviceInfo d;
        d.name = dev_name(id);
        d.inputs = dev_channels(id, true);
        d.outputs = dev_channels(id, false);
        d.sample_rate = dev_rate(id);
        if (d.inputs + d.outputs > 0u) v.push_back(d);
    }
    return v;
}

bool AudioDevice::open(const DeviceConfig &cfg, DeviceCallback cb, std::string &err) {
    close();
    Impl &I = *impl_;
    AudioObjectID id = kAudioObjectUnknown;
    if (cfg.name.empty()) id = default_output();
    else
        for (AudioObjectID d : all_devices())
            if (dev_name(d).find(cfg.name) != std::string::npos) { id = d; break; }
    if (id == kAudioObjectUnknown) { err = "audio device not found: " + cfg.name; return false; }
    const double r = dev_rate(id);
    if (static_cast<uint32_t>(r + 0.5) != cfg.sample_rate) {
        char b[160];
        std::snprintf(b, sizeof(b), "'%s' runs at %.0f Hz, session is %u Hz (the DAW never changes a device's rate)", dev_name(id).c_str(), r, cfg.sample_rate);
        err = b;
        return false;
    }
    I.dev = id;
    I.name = dev_name(id);
    I.rate = r;
    I.in_ch = std::min<uint32_t>(dev_channels(id, true), kMaxIo);
    I.out_ch = std::min<uint32_t>(dev_channels(id, false), kMaxIo);
    /* per-process IO buffer size (does not change other applications' buffers) */
    AudioObjectPropertyAddress fa{ kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    UInt32 fr = std::clamp<uint32_t>(cfg.block, 32u, kMaxBlock);
    (void)AudioObjectSetPropertyData(id, &fa, 0, nullptr, sizeof(fr), &fr);
    UInt32 sz = sizeof(fr);
    if (AudioObjectGetPropertyData(id, &fa, 0, nullptr, &sz, &fr) == noErr) I.block = fr;
    I.in_buf.assign(static_cast<size_t>(std::max<uint32_t>(I.in_ch, 1u)) * kMaxBlock, 0);
    I.out_buf.assign(static_cast<size_t>(std::max<uint32_t>(I.out_ch, 1u)) * kMaxBlock, 0);
    I.in_ptr.resize(std::max<uint32_t>(I.in_ch, 1u));
    I.out_ptr.resize(std::max<uint32_t>(I.out_ch, 1u));
    for (uint32_t c = 0; c < I.in_ptr.size(); ++c) I.in_ptr[c] = I.in_buf.data() + static_cast<size_t>(c) * kMaxBlock;
    for (uint32_t c = 0; c < I.out_ptr.size(); ++c) I.out_ptr[c] = I.out_buf.data() + static_cast<size_t>(c) * kMaxBlock;
    I.cb = std::move(cb);
    if (AudioDeviceCreateIOProcID(id, &Impl::io, &I, &I.proc) != noErr) { err = "AudioDeviceCreateIOProcID failed"; I.dev = kAudioObjectUnknown; return false; }
    AudioObjectAddPropertyListener(id, &I.overload, &Impl::on_overload, &I);
    return true;
}

bool AudioDevice::start(std::string &err) {
    Impl &I = *impl_;
    if (I.proc == nullptr) { err = "device not open"; return false; }
    I.promoted = false;
    if (AudioDeviceStart(I.dev, I.proc) != noErr) { err = "AudioDeviceStart failed"; return false; }
    I.running = true;
    return true;
}

void AudioDevice::stop() {
    Impl &I = *impl_;
    if (I.proc != nullptr && I.running.load()) AudioDeviceStop(I.dev, I.proc);
    I.running = false;
}

void AudioDevice::close() {
    Impl &I = *impl_;
    stop();
    if (I.proc != nullptr) {
        AudioObjectRemovePropertyListener(I.dev, &I.overload, &Impl::on_overload, &I);
        AudioDeviceDestroyIOProcID(I.dev, I.proc);
    }
    I.proc = nullptr;
    I.dev = kAudioObjectUnknown;
    I.in_ch = I.out_ch = 0u;
}

bool AudioDevice::is_open() const { return impl_->proc != nullptr; }
bool AudioDevice::running() const { return impl_->running.load(); }
bool AudioDevice::is_loopback() const { return false; }
bool AudioDevice::is_loopback_same_as_output() const { return false; }
bool AudioDevice::is_split_duplex() const { return false; }
uint32_t AudioDevice::inputs() const { return impl_->in_ch; }
uint32_t AudioDevice::outputs() const { return impl_->out_ch; }
uint32_t AudioDevice::block() const { return impl_->block; }
uint32_t AudioDevice::sample_rate() const { return static_cast<uint32_t>(impl_->rate + 0.5); }
std::vector<std::string> AudioDevice::input_channel_names() const {
    std::vector<std::string> out;
    for (uint32_t i = 0; i < impl_->in_ch; ++i) out.push_back("In " + std::to_string(i + 1u));
    return out;
}
std::vector<std::string> AudioDevice::output_channel_names() const {
    std::vector<std::string> out;
    for (uint32_t i = 0; i < impl_->out_ch; ++i) out.push_back("Out " + std::to_string(i + 1u));
    return out;
}
std::string AudioDevice::input_describe() const { return describe(); }
std::string AudioDevice::output_describe() const { return describe(); }
std::string AudioDevice::last_error() const { return {}; }
uint64_t AudioDevice::xruns() const { return impl_->xruns.load(); }
uint64_t AudioDevice::callbacks() const { return impl_->calls.load(); }
std::string AudioDevice::describe() const {
    const Impl &I = *impl_;
    if (I.proc == nullptr) return "no device";
    char b[200];
    std::snprintf(b, sizeof(b), "CoreAudio '%s' %u in / %u out %.0f Hz buffer %u", I.name.c_str(), I.in_ch, I.out_ch, I.rate, I.block);
    return b;
}

} /* namespace daw::io */
