/*
 * WASAPI backend of AudioDevice (own code on the Windows Core Audio APIs): shared mode, event driven render client on
 * the chosen endpoint; the capture endpoint with the same friendly name (if any) is read in the same thread. The
 * engine is called with whatever the render endpoint asks for (padding-limited), so blocks vary with the period.
 * ASIO devices are deliberately not opened here: the DAW never touches an ASIO interface's rate or buffer.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <avrt.h>
#include <propkeydef.h>
#include <functiondiscoverykeys_devpkey.h>

#include "audio_device.hpp"

#include "core/daw_core.hpp"

#include <algorithm>
#include <cstdio>
#include <thread>

namespace daw::io {

namespace {
template <class T> void rel(T *&p) { if (p != nullptr) { p->Release(); p = nullptr; } }
std::string narrow(const wchar_t *w) {
    const int m = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(m > 0 ? m - 1 : 0), '\0');
    if (m > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), m, nullptr, nullptr);
    return s;
}
std::string friendly(IMMDevice *d) {
    IPropertyStore *ps = nullptr;
    std::string n;
    if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, &ps))) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR) n = narrow(v.pwszVal);
        PropVariantClear(&v);
        ps->Release();
    }
    return n;
}
struct Com {
    bool ok;
    Com() : ok(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {}
    ~Com() { if (ok) CoUninitialize(); }
};
IMMDevice *find_endpoint(IMMDeviceEnumerator *en, EDataFlow flow, const std::string &name, bool default_if_empty) {
    IMMDevice *dev = nullptr;
    if (name.empty()) {
        if (default_if_empty) en->GetDefaultAudioEndpoint(flow, eConsole, &dev);
        return dev;
    }
    IMMDeviceCollection *col = nullptr;
    if (FAILED(en->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &col))) return nullptr;
    UINT n = 0;
    col->GetCount(&n);
    for (UINT i = 0; i < n && dev == nullptr; ++i) {
        IMMDevice *d = nullptr;
        if (SUCCEEDED(col->Item(i, &d))) {
            if (friendly(d).find(name) != std::string::npos) dev = d;
            else d->Release();
        }
    }
    col->Release();
    return dev;
}
bool is_float(const WAVEFORMATEX *f) {
    if (f->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) return true;
    if (f->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
        const auto *x = reinterpret_cast<const WAVEFORMATEXTENSIBLE *>(f);
        return IsEqualGUID(x->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) != 0;
    }
    return false;
}
} /* namespace */

struct AudioDevice::Impl {
    DeviceCallback cb;
    std::string name, out_name, in_name;
    uint32_t in_ch = 0u, out_ch = 0u, block = 0u, rate = 0u;
    bool out_float = true, in_float = true;
    uint32_t out_bits = 32u, in_bits = 32u;
    std::vector<int32_t> in_buf, out_buf;
    std::vector<const int32_t *> in_ptr;
    std::vector<int32_t *> out_ptr;
    std::atomic<bool> run{false}, running{false};
    std::atomic<uint64_t> xruns{0u}, calls{0u};
    std::thread th;
    DeviceConfig cfg;
    bool opened = false;

    /* the audio thread owns every COM object it uses */
    std::atomic<int> status{0};
    std::string err;
    void thread_main() {
        Com com;
        IMMDeviceEnumerator *en = nullptr;
        IMMDevice *rdev = nullptr, *cdev = nullptr;
        IAudioClient *rc = nullptr, *cc = nullptr;
        IAudioRenderClient *render = nullptr;
        IAudioCaptureClient *capture = nullptr;
        WAVEFORMATEX *rf = nullptr, *cf = nullptr;
        HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        auto fail = [&](const char *m) { err = m; status.store(-1); };
        do {
            if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(&en)))) { fail("MMDeviceEnumerator failed"); break; }
            rdev = find_endpoint(en, eRender, cfg.name, true);
            if (rdev == nullptr) { fail("render endpoint not found"); break; }
            out_name = friendly(rdev);
            cdev = find_endpoint(en, eCapture, cfg.name.empty() ? std::string() : cfg.name, false);
            if (FAILED(rdev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&rc))) || FAILED(rc->GetMixFormat(&rf))) { fail("render client failed"); break; }
            if (rf->nSamplesPerSec != cfg.sample_rate) {
                char b[200];
                std::snprintf(b, sizeof(b), "'%s' mixes at %lu Hz, session is %u Hz (the DAW never changes a device's rate)", out_name.c_str(), rf->nSamplesPerSec, cfg.sample_rate);
                err = b;
                status.store(-1);
                break;
            }
            rate = rf->nSamplesPerSec;
            out_ch = std::min<uint32_t>(rf->nChannels, kMaxIo);
            out_float = is_float(rf);
            out_bits = rf->wBitsPerSample;
            if (FAILED(rc->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 0, 0, rf, nullptr)) || FAILED(rc->SetEventHandle(ev)) ||
                FAILED(rc->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void **>(&render)))) { fail("render initialize failed"); break; }
            UINT32 cap = 0;
            rc->GetBufferSize(&cap);
            block = cap;
            if (cdev != nullptr && SUCCEEDED(cdev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&cc))) &&
                SUCCEEDED(cc->GetMixFormat(&cf)) && cf->nSamplesPerSec == rate &&
                SUCCEEDED(cc->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 10000000, 0, cf, nullptr)) &&
                SUCCEEDED(cc->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void **>(&capture)))) {
                in_name = friendly(cdev);
                in_ch = std::min<uint32_t>(cf->nChannels, kMaxIo);
                in_float = is_float(cf);
                in_bits = cf->wBitsPerSample;
            } else {
                rel(capture);
                rel(cc);
                in_ch = 0u;
            }
            in_buf.assign(static_cast<size_t>(std::max<uint32_t>(in_ch, 1u)) * kMaxBlock, 0);
            out_buf.assign(static_cast<size_t>(std::max<uint32_t>(out_ch, 1u)) * kMaxBlock, 0);
            in_ptr.resize(std::max<uint32_t>(in_ch, 1u));
            out_ptr.resize(std::max<uint32_t>(out_ch, 1u));
            for (size_t c = 0; c < in_ptr.size(); ++c) in_ptr[c] = in_buf.data() + c * kMaxBlock;
            for (size_t c = 0; c < out_ptr.size(); ++c) out_ptr[c] = out_buf.data() + c * kMaxBlock;
            status.store(1);
            /* wait for start() */
            while (!run.load() && status.load() == 1) Sleep(1);
            if (status.load() != 1) break;
            DWORD task = 0;
            HANDLE mm = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
            enable_ftz();
            if (cc != nullptr) cc->Start();
            rc->Start();
            running.store(true);
            while (run.load()) {
                if (WaitForSingleObject(ev, 200) != WAIT_OBJECT_0) { xruns.fetch_add(1u); continue; }
                UINT32 pad = 0;
                if (FAILED(rc->GetCurrentPadding(&pad))) break;
                uint32_t n = std::min<uint32_t>(cap - pad, kMaxBlock);
                if (n == 0u) continue;
                /* capture: drain into the planar input lanes (as much as fits this block) */
                uint32_t got = 0u;
                if (capture != nullptr) {
                    UINT32 pk = 0;
                    while (got < n && SUCCEEDED(capture->GetNextPacketSize(&pk)) && pk > 0u) {
                        BYTE *data = nullptr;
                        UINT32 fr = 0;
                        DWORD fl = 0;
                        if (FAILED(capture->GetBuffer(&data, &fr, &fl, nullptr, nullptr))) break;
                        const uint32_t take = std::min<uint32_t>(fr, n - got);
                        for (uint32_t c = 0; c < in_ch; ++c) {
                            int32_t *d = in_buf.data() + static_cast<size_t>(c) * kMaxBlock + got;
                            for (uint32_t i = 0; i < take; ++i) {
                                if ((fl & AUDCLNT_BUFFERFLAGS_SILENT) != 0u) { d[i] = 0; continue; }
                                const size_t k = static_cast<size_t>(i) * cf->nChannels + c;
                                d[i] = in_float ? f_to_s24(reinterpret_cast<const float *>(data)[k])
                                                : (in_bits == 16u ? static_cast<int32_t>(reinterpret_cast<const int16_t *>(data)[k]) * 256
                                                                  : reinterpret_cast<const int32_t *>(data)[k] >> 8);
                            }
                        }
                        capture->ReleaseBuffer(fr);
                        got += take;
                        if ((fl & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) != 0u) xruns.fetch_add(1u);
                    }
                }
                for (uint32_t c = 0; c < in_ch; ++c) std::fill(in_buf.begin() + static_cast<ptrdiff_t>(c * kMaxBlock + got), in_buf.begin() + static_cast<ptrdiff_t>(c * kMaxBlock + n), 0);
                cb(in_ptr.data(), in_ch, out_ptr.data(), out_ch, n, mono_ns());
                BYTE *dst = nullptr;
                if (SUCCEEDED(render->GetBuffer(n, &dst))) {
                    for (uint32_t i = 0; i < n; ++i)
                        for (uint32_t c = 0; c < rf->nChannels; ++c) {
                            const int32_t v = c < out_ch ? out_buf[static_cast<size_t>(c) * kMaxBlock + i] : 0;
                            const size_t k = static_cast<size_t>(i) * rf->nChannels + c;
                            if (out_float) reinterpret_cast<float *>(dst)[k] = s24_to_f(v);
                            else if (out_bits == 16u) reinterpret_cast<int16_t *>(dst)[k] = static_cast<int16_t>(v >> 8);
                            else reinterpret_cast<int32_t *>(dst)[k] = v * 256;
                        }
                    render->ReleaseBuffer(n, 0);
                }
                calls.fetch_add(1u, std::memory_order_relaxed);
            }
            rc->Stop();
            if (cc != nullptr) cc->Stop();
            if (mm != nullptr) AvRevertMmThreadCharacteristics(mm);
            running.store(false);
        } while (false);
        if (rf != nullptr) CoTaskMemFree(rf);
        if (cf != nullptr) CoTaskMemFree(cf);
        rel(render); rel(capture); rel(rc); rel(cc); rel(rdev); rel(cdev); rel(en);
        CloseHandle(ev);
    }
};

AudioDevice::AudioDevice() : impl_(std::make_unique<Impl>()) {}
AudioDevice::~AudioDevice() { close(); }

std::vector<DeviceInfo> AudioDevice::list() {
    std::vector<DeviceInfo> v;
    Com com;
    IMMDeviceEnumerator *en = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(&en)))) return v;
    IMMDeviceCollection *col = nullptr;
    if (SUCCEEDED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &col))) {
        UINT n = 0;
        col->GetCount(&n);
        for (UINT i = 0; i < n; ++i) {
            IMMDevice *d = nullptr;
            if (FAILED(col->Item(i, &d))) continue;
            DeviceInfo info;
            info.name = friendly(d);
            IAudioClient *c = nullptr;
            WAVEFORMATEX *f = nullptr;
            if (SUCCEEDED(d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&c))) && SUCCEEDED(c->GetMixFormat(&f))) {
                info.outputs = f->nChannels;
                info.sample_rate = f->nSamplesPerSec;
                CoTaskMemFree(f);
            }
            rel(c);
            IMMDevice *cd = find_endpoint(en, eCapture, info.name, false);
            if (cd != nullptr) { info.inputs = 2u; cd->Release(); }
            v.push_back(info);
            d->Release();
        }
        col->Release();
    }
    en->Release();
    return v;
}

bool AudioDevice::open(const DeviceConfig &cfg, DeviceCallback cb, std::string &err) {
    close();
    Impl &I = *impl_;
    I.cfg = cfg;
    I.cb = std::move(cb);
    I.run = false;
    I.status.store(0);
    I.err.clear();
    I.th = std::thread([&I]() { I.thread_main(); });
    while (I.status.load() == 0) Sleep(1);
    if (I.status.load() < 0) { I.th.join(); err = I.err; return false; }
    I.opened = true;
    return true;
}

bool AudioDevice::start(std::string &err) {
    Impl &I = *impl_;
    if (!I.opened) { err = "device not open"; return false; }
    I.run = true;
    for (int i = 0; i < 2000 && !I.running.load(); ++i) Sleep(1);
    if (!I.running.load()) { err = "WASAPI stream did not start"; return false; }
    return true;
}

void AudioDevice::stop() {
    Impl &I = *impl_;
    if (!I.opened) return;
    I.run = false;
    for (int i = 0; i < 2000 && I.running.load(); ++i) Sleep(1);
}

void AudioDevice::close() {
    Impl &I = *impl_;
    if (!I.opened) return;
    I.run = false;
    I.opened = false;
    I.status.store(3); /* releases a thread still waiting for start() */
    if (I.th.joinable()) I.th.join();
    I.in_ch = I.out_ch = 0u;
}

bool AudioDevice::is_open() const { return impl_->opened; }
bool AudioDevice::running() const { return impl_->running.load(); }
uint32_t AudioDevice::inputs() const { return impl_->in_ch; }
uint32_t AudioDevice::outputs() const { return impl_->out_ch; }
uint32_t AudioDevice::block() const { return impl_->block; }
uint64_t AudioDevice::xruns() const { return impl_->xruns.load(); }
uint64_t AudioDevice::callbacks() const { return impl_->calls.load(); }
std::string AudioDevice::describe() const {
    const Impl &I = *impl_;
    if (!I.opened) return "no device";
    char b[240];
    std::snprintf(b, sizeof(b), "WASAPI shared '%s' %u out / %u in%s%s %u Hz buffer %u", I.out_name.c_str(), I.out_ch, I.in_ch, I.in_ch ? " '" : "",
                  I.in_ch ? (I.in_name + "'").c_str() : "", I.rate, I.block);
    return b;
}

} /* namespace daw::io */
