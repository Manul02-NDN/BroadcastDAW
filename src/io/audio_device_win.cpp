/*
 * Sovereign Windows AudioDevice backend (100% MIT C++20, zero third-party SDK headers):
 *   1) Dedicated STA COM thread (COINIT_APARTMENTTHREADED + hidden HWND + MsgWaitForMultipleObjects)
 *      for native ASIO COM drivers via ISovereignAsio vtable, supporting all studio sample formats
 *      (Int16LSB, packed 3-byte Int24LSB, Int32LSB, Int32LSB16/18/20/24, Float32LSB, Float64LSB)
 *      with strictly rt_alloc == 0 in bufferSwitch.
 *   2) WASAPI shared-mode event-driven render + matching capture endpoint backend.
 * Copyright (c) 2026 BroadcastDAW / LanVid Contributors. Licensed under the MIT License.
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
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>

namespace daw::io {

namespace {

std::atomic<CustomAsioFactory> g_custom_asio_factory{nullptr};

template <class T> void rel(T *&p) { if (p != nullptr) { p->Release(); p = nullptr; } }

std::string narrow(const wchar_t *w) {
    if (!w || !*w) return {};
    const int m = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(m > 0 ? m - 1 : 0), '\0');
    if (m > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), m, nullptr, nullptr);
    return s;
}

std::wstring widen(const std::string &u8) {
    if (u8.empty()) return {};
    const int m = MultiByteToWideChar(CP_UTF8, 0, u8.data(), static_cast<int>(u8.size()), nullptr, 0);
    if (m <= 0) return {};
    std::wstring w(static_cast<size_t>(m), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, u8.data(), static_cast<int>(u8.size()), w.data(), m);
    return w;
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

struct StaCom {
    bool ok;
    StaCom() : ok(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {}
    ~StaCom() { if (ok) CoUninitialize(); }
};

struct ScopedAsioHostHwnd {
    HWND hwnd = nullptr;
    ScopedAsioHostHwnd() {
        HINSTANCE hinst = GetModuleHandleW(nullptr);
        static constexpr const wchar_t *kClassName = L"BroadcastDAW_ASIO_STA_Host";
        WNDCLASSEXW wc{};
        wc.cbSize        = sizeof(wc);
        wc.lpfnWndProc   = DefWindowProcW;
        wc.hInstance     = hinst;
        wc.lpszClassName = kClassName;
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return;
        }
        hwnd = CreateWindowExW(0, kClassName, L"BroadcastDAW ASIO Host", WS_OVERLAPPED,
                               0, 0, 1, 1, nullptr, nullptr, hinst, nullptr);
    }
    ~ScopedAsioHostHwnd() {
        if (hwnd) {
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
    }
    ScopedAsioHostHwnd(const ScopedAsioHostHwnd &) = delete;
    ScopedAsioHostHwnd &operator=(const ScopedAsioHostHwnd &) = delete;
};

void pump_sta_messages() noexcept {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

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

inline int32_t sign_extend_nbits(uint32_t u, uint32_t bits) noexcept {
    const uint32_t mask = (1u << bits) - 1u;
    const uint32_t sign = 1u << (bits - 1u);
    u &= mask;
    if ((u & sign) != 0u) u |= ~mask;
    return static_cast<int32_t>(u);
}

bool lookup_asio_clsid(const std::string &driver_name, CLSID &out_clsid, std::string &matched_name) {
    HKEY hAsio = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO", 0, KEY_READ, &hAsio) != ERROR_SUCCESS || !hAsio) {
        return false;
    }
    wchar_t sub[256]{};
    DWORD idx = 0u;
    bool found = false;
    for (;;) {
        DWORD sub_len = static_cast<DWORD>(sizeof(sub) / sizeof(sub[0]));
        if (RegEnumKeyExW(hAsio, idx++, sub, &sub_len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        const std::string candidate = narrow(sub);
        if (!driver_name.empty() && candidate.find(driver_name) == std::string::npos) continue;
        HKEY hSub = nullptr;
        if (RegOpenKeyExW(hAsio, sub, 0, KEY_READ, &hSub) == ERROR_SUCCESS && hSub) {
            wchar_t clsid_w[128]{};
            DWORD cb = sizeof(clsid_w);
            DWORD typ = 0u;
            if (RegQueryValueExW(hSub, L"CLSID", nullptr, &typ, reinterpret_cast<LPBYTE>(clsid_w), &cb) == ERROR_SUCCESS &&
                (typ == REG_SZ || typ == REG_EXPAND_SZ)) {
                if (SUCCEEDED(CLSIDFromString(clsid_w, &out_clsid))) {
                    matched_name = candidate;
                    found = true;
                }
            }
            RegCloseKey(hSub);
        }
        if (found) break;
    }
    RegCloseKey(hAsio);
    return found;
}

} /* namespace */

bool is_supported_asio_sample_type(long sample_type) noexcept {
    switch (sample_type) {
    case kAsioSampleTypeInt16LSB:
    case kAsioSampleTypeInt24LSB:
    case kAsioSampleTypeInt32LSB:
    case kAsioSampleTypeFloat32LSB:
    case kAsioSampleTypeFloat64LSB:
    case kAsioSampleTypeInt32LSB16:
    case kAsioSampleTypeInt32LSB18:
    case kAsioSampleTypeInt32LSB20:
    case kAsioSampleTypeInt32LSB24:
        return true;
    default:
        return false;
    }
}

bool asio_unpack_to_s24(long sample_type, const void *src, int32_t *dst_s24, uint32_t frames) noexcept {
    if (!dst_s24) return false;
    if (frames == 0u) return is_supported_asio_sample_type(sample_type);
    if (!src) {
        std::memset(dst_s24, 0, static_cast<size_t>(frames) * sizeof(int32_t));
        return is_supported_asio_sample_type(sample_type);
    }
    switch (sample_type) {
    case kAsioSampleTypeInt16LSB: {
        const auto *is16 = static_cast<const int16_t *>(src);
        for (uint32_t i = 0u; i < frames; ++i) {
            dst_s24[i] = static_cast<int32_t>(is16[i]) << 8;
        }
        return true;
    }
    case kAsioSampleTypeInt24LSB: {
        /* Exact 3-byte little-endian signed 24-bit unpack with sign-extension (never reads 4 bytes!). */
        const auto *b = static_cast<const uint8_t *>(src);
        for (uint32_t i = 0u; i < frames; ++i) {
            const size_t o = static_cast<size_t>(i) * 3u;
            uint32_t u = static_cast<uint32_t>(b[o]) |
                         (static_cast<uint32_t>(b[o + 1u]) << 8u) |
                         (static_cast<uint32_t>(b[o + 2u]) << 16u);
            if ((u & 0x00800000u) != 0u) u |= 0xFF000000u;
            dst_s24[i] = static_cast<int32_t>(u);
        }
        return true;
    }
    case kAsioSampleTypeInt32LSB: {
        const auto *is32 = static_cast<const int32_t *>(src);
        for (uint32_t i = 0u; i < frames; ++i) {
            dst_s24[i] = is32[i] >> 8;
        }
        return true;
    }
    case kAsioSampleTypeInt32LSB16: {
        const auto *is32 = static_cast<const int32_t *>(src);
        for (uint32_t i = 0u; i < frames; ++i) {
            dst_s24[i] = sign_extend_nbits(static_cast<uint32_t>(is32[i]), 16u) << 8;
        }
        return true;
    }
    case kAsioSampleTypeInt32LSB18: {
        const auto *is32 = static_cast<const int32_t *>(src);
        for (uint32_t i = 0u; i < frames; ++i) {
            dst_s24[i] = sign_extend_nbits(static_cast<uint32_t>(is32[i]), 18u) << 6;
        }
        return true;
    }
    case kAsioSampleTypeInt32LSB20: {
        const auto *is32 = static_cast<const int32_t *>(src);
        for (uint32_t i = 0u; i < frames; ++i) {
            dst_s24[i] = sign_extend_nbits(static_cast<uint32_t>(is32[i]), 20u) << 4;
        }
        return true;
    }
    case kAsioSampleTypeInt32LSB24: {
        const auto *is32 = static_cast<const int32_t *>(src);
        for (uint32_t i = 0u; i < frames; ++i) {
            dst_s24[i] = sign_extend_nbits(static_cast<uint32_t>(is32[i]), 24u);
        }
        return true;
    }
    case kAsioSampleTypeFloat32LSB: {
        const auto *fs = static_cast<const float *>(src);
        for (uint32_t i = 0u; i < frames; ++i) {
            const float v = std::isfinite(fs[i]) ? std::clamp(fs[i], -1.0f, 1.0f) : 0.0f;
            dst_s24[i] = f_to_s24(v);
        }
        return true;
    }
    case kAsioSampleTypeFloat64LSB: {
        const auto *ds = static_cast<const double *>(src);
        for (uint32_t i = 0u; i < frames; ++i) {
            const double d = std::isfinite(ds[i]) ? std::clamp(ds[i], -1.0, 1.0) : 0.0;
            dst_s24[i] = f_to_s24(static_cast<float>(d));
        }
        return true;
    }
    default:
        return false;
    }
}

bool asio_pack_from_s24(long sample_type, const int32_t *src_s24, void *dst, uint32_t frames) noexcept {
    if (!src_s24 || !dst) return false;
    if (frames == 0u) return is_supported_asio_sample_type(sample_type);
    switch (sample_type) {
    case kAsioSampleTypeInt16LSB: {
        auto *id16 = static_cast<int16_t *>(dst);
        for (uint32_t i = 0u; i < frames; ++i) {
            const int32_t c = std::clamp<int32_t>(src_s24[i], kS24Min, kS24Max);
            id16[i] = static_cast<int16_t>(c >> 8);
        }
        return true;
    }
    case kAsioSampleTypeInt24LSB: {
        /* Exact 3-byte little-endian pack with strict [-8388608, 8388607] clamping (no 4-byte overrun!). */
        auto *b = static_cast<uint8_t *>(dst);
        for (uint32_t i = 0u; i < frames; ++i) {
            const int32_t c = std::clamp<int32_t>(src_s24[i], kS24Min, kS24Max);
            const uint32_t u = static_cast<uint32_t>(c);
            const size_t o = static_cast<size_t>(i) * 3u;
            b[o]      = static_cast<uint8_t>(u & 0xFFu);
            b[o + 1u] = static_cast<uint8_t>((u >> 8u) & 0xFFu);
            b[o + 2u] = static_cast<uint8_t>((u >> 16u) & 0xFFu);
        }
        return true;
    }
    case kAsioSampleTypeInt32LSB: {
        auto *id32 = static_cast<int32_t *>(dst);
        for (uint32_t i = 0u; i < frames; ++i) {
            const int32_t c = std::clamp<int32_t>(src_s24[i], kS24Min, kS24Max);
            id32[i] = static_cast<int32_t>(static_cast<uint32_t>(c) << 8u);
        }
        return true;
    }
    case kAsioSampleTypeInt32LSB16: {
        auto *id32 = static_cast<int32_t *>(dst);
        for (uint32_t i = 0u; i < frames; ++i) {
            const int32_t c = std::clamp<int32_t>(src_s24[i], kS24Min, kS24Max);
            id32[i] = c >> 8;
        }
        return true;
    }
    case kAsioSampleTypeInt32LSB18: {
        auto *id32 = static_cast<int32_t *>(dst);
        for (uint32_t i = 0u; i < frames; ++i) {
            const int32_t c = std::clamp<int32_t>(src_s24[i], kS24Min, kS24Max);
            id32[i] = c >> 6;
        }
        return true;
    }
    case kAsioSampleTypeInt32LSB20: {
        auto *id32 = static_cast<int32_t *>(dst);
        for (uint32_t i = 0u; i < frames; ++i) {
            const int32_t c = std::clamp<int32_t>(src_s24[i], kS24Min, kS24Max);
            id32[i] = c >> 4;
        }
        return true;
    }
    case kAsioSampleTypeInt32LSB24: {
        auto *id32 = static_cast<int32_t *>(dst);
        for (uint32_t i = 0u; i < frames; ++i) {
            id32[i] = std::clamp<int32_t>(src_s24[i], kS24Min, kS24Max);
        }
        return true;
    }
    case kAsioSampleTypeFloat32LSB: {
        auto *fd = static_cast<float *>(dst);
        for (uint32_t i = 0u; i < frames; ++i) {
            fd[i] = std::clamp(s24_to_f(src_s24[i]), -1.0f, 1.0f);
        }
        return true;
    }
    case kAsioSampleTypeFloat64LSB: {
        auto *dd = static_cast<double *>(dst);
        for (uint32_t i = 0u; i < frames; ++i) {
            dd[i] = static_cast<double>(std::clamp(s24_to_f(src_s24[i]), -1.0f, 1.0f));
        }
        return true;
    }
    default:
        return false;
    }
}

long asio_handle_message(long selector, long value, void * /*message*/, double * /*opt*/) noexcept {
    switch (selector) {
    case kAsioMsgSelectorSupported:
        switch (value) {
        case kAsioMsgEngineVersion:
        case kAsioMsgResetRequest:
        case kAsioMsgBufferSizeChange:
        case kAsioMsgResyncRequest:
        case kAsioMsgLatenciesChanged:
        case kAsioMsgSupportsTimeInfo:
            return 1;
        default:
            return 0;
        }
    case kAsioMsgEngineVersion:
        return 2;
    case kAsioMsgResetRequest:
    case kAsioMsgBufferSizeChange:
    case kAsioMsgResyncRequest:
    case kAsioMsgLatenciesChanged:
    case kAsioMsgSupportsTimeInfo:
        return 1;
    default:
        return 0;
    }
}

struct AudioDevice::Impl {
    DeviceCallback cb;
    std::string name, out_name, in_name;
    uint32_t in_ch = 0u, out_ch = 0u, block = 0u, rate = 0u;
    bool out_float = true, in_float = true;
    uint32_t out_bits = 32u, in_bits = 32u;
    bool using_asio = false;
    bool using_loopback = false;
    bool asio_fallback = false;
    std::vector<std::string> in_ch_names;
    std::vector<std::string> out_ch_names;
    std::vector<int32_t> in_buf, out_buf;
    std::vector<const int32_t *> in_ptr;
    std::vector<int32_t *> out_ptr;
    std::atomic<bool> run{false}, running{false};
    std::atomic<bool> req_control_panel{false};
    std::atomic<uint64_t> xruns{0u}, calls{0u};
    HANDLE wake_ev = nullptr;
    std::thread th;
    DeviceConfig cfg;
    bool opened = false;

    /* Active ASIO bridge state (single active STA ASIO instance pointer) */
    ISovereignAsio *asio_drv = nullptr;
    std::vector<SovereignAsioBufInfo> asio_bufs;
    std::vector<long> asio_in_types;
    std::vector<long> asio_out_types;
    uint32_t asio_buf_size = 0u;

    static inline std::atomic<Impl *> s_active_asio{nullptr};

    Impl() {
        wake_ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }
    ~Impl() {
        if (wake_ev) {
            CloseHandle(wake_ev);
            wake_ev = nullptr;
        }
    }

    static void asio_buffer_switch(long db_idx, long /*direct*/) {
        Impl *self = s_active_asio.load(std::memory_order_acquire);
        if (!self || !self->running.load(std::memory_order_relaxed)) return;
        const uint32_t n = std::min<uint32_t>(self->asio_buf_size, kMaxBlock);
        const long bi = (db_idx != 0) ? 1 : 0;

        /* Convert ASIO input buffers -> planar s24 (strictly rt_alloc == 0) */
        for (uint32_t c = 0u; c < self->in_ch; ++c) {
            int32_t *dst = self->in_buf.data() + static_cast<size_t>(c) * kMaxBlock;
            const void *src = self->asio_bufs[c].buffers[bi];
            if (!src || !asio_unpack_to_s24(self->asio_in_types[c], src, dst, n)) {
                std::memset(dst, 0, n * sizeof(int32_t));
            }
        }

        self->cb(self->in_ptr.data(), self->in_ch, self->out_ptr.data(), self->out_ch, n, mono_ns());

        /* Convert planar s24 -> ASIO output buffers (strictly rt_alloc == 0) */
        for (uint32_t c = 0u; c < self->out_ch; ++c) {
            const int32_t *src = self->out_buf.data() + static_cast<size_t>(c) * kMaxBlock;
            void *dst = self->asio_bufs[self->in_ch + c].buffers[bi];
            if (dst) {
                (void)asio_pack_from_s24(self->asio_out_types[c], src, dst, n);
            }
        }
        if (self->asio_drv) {
            (void)self->asio_drv->outputReady();
        }
        self->calls.fetch_add(1u, std::memory_order_relaxed);
    }

    static void asio_sr_changed(double /*sRate*/) noexcept {}

    static long asio_message(long selector, long value, void *message, double *opt) noexcept {
        return asio_handle_message(selector, value, message, opt);
    }

    static void *asio_buffer_switch_time_info(void * /*params*/, long db_idx, long direct) {
        asio_buffer_switch(db_idx, direct);
        return nullptr;
    }

    bool try_run_asio_loop(const std::string &drv_name) {
        /* Dedicated STA COM apartment + hidden HWND for all ASIO COM lifecycle calls */
        StaCom sta_com;
        if (!sta_com.ok) return false;
        ScopedAsioHostHwnd host_wnd;

        ISovereignAsio *drv = nullptr;
        std::string matched_name = drv_name;
        CustomAsioFactory custom_factory = g_custom_asio_factory.load(std::memory_order_acquire);
        if (custom_factory != nullptr) {
            drv = custom_factory(drv_name);
            if (!drv) return false;
        } else {
            CLSID clsid{};
            if (!lookup_asio_clsid(drv_name, clsid, matched_name)) {
                return false;
            }
            if (FAILED(CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, clsid, reinterpret_cast<void **>(&drv))) || !drv) {
                return false;
            }
        }

        if (drv->init(host_wnd.hwnd) == 0) {
            char drv_err[128]{};
            drv->getErrorMessage(drv_err);
            err = drv_err[0] ? std::string("ASIO init failed: ") + drv_err : "ASIO init failed (device busy or absent)";
            drv->Release();
            return false;
        }

        long ni = 0, no = 0;
        if (drv->getChannels(&ni, &no) != 0 || (ni <= 0 && no <= 0)) {
            err = "ASIO getChannels failed";
            drv->Release();
            return false;
        }

        long min_sz = 64, max_sz = 1024, pref_sz = 256, gran = 0;
        (void)drv->getBufferSize(&min_sz, &max_sz, &pref_sz, &gran);
        if (pref_sz <= 0) pref_sz = 256;
        long req_blk = static_cast<long>(cfg.block > 0u ? cfg.block : static_cast<uint32_t>(pref_sz));
        if (req_blk < min_sz || req_blk > max_sz) {
            req_blk = pref_sz;
        } else if (gran > 0 && ((req_blk - min_sz) % gran) != 0) {
            req_blk = pref_sz;
        } else if (gran == -1 && (req_blk & (req_blk - 1)) != 0) {
            req_blk = pref_sz;
        }
        if (req_blk <= 0) req_blk = 256;
        if (req_blk > static_cast<long>(kMaxBlock)) req_blk = static_cast<long>(kMaxBlock);

        double cur_sr = static_cast<double>(cfg.sample_rate);
        if (drv->getSampleRate(&cur_sr) != 0 || cur_sr < 8000.0) {
            cur_sr = static_cast<double>(cfg.sample_rate);
        }
        if (std::fabs(cur_sr - static_cast<double>(cfg.sample_rate)) > 1.0 &&
            drv->canSampleRate(static_cast<double>(cfg.sample_rate)) == 0) {
            if (drv->setSampleRate(static_cast<double>(cfg.sample_rate)) == 0) {
                double check_sr = cur_sr;
                if (drv->getSampleRate(&check_sr) == 0 && check_sr >= 8000.0) cur_sr = check_sr;
            }
        }

        out_name = matched_name;
        in_name  = matched_name;
        in_ch    = std::min<uint32_t>(static_cast<uint32_t>(std::max<long>(0, ni)), kMaxIo);
        out_ch   = std::min<uint32_t>(static_cast<uint32_t>(std::max<long>(0, no)), kMaxIo);
        rate     = static_cast<uint32_t>(cur_sr);
        block    = static_cast<uint32_t>(req_blk);
        asio_buf_size = block;

        asio_bufs.clear();
        asio_bufs.reserve(static_cast<size_t>(in_ch) + static_cast<size_t>(out_ch));
        asio_in_types.assign(in_ch, kAsioSampleTypeInt32LSB);
        asio_out_types.assign(out_ch, kAsioSampleTypeInt32LSB);
        in_ch_names.assign(in_ch, {});
        out_ch_names.assign(out_ch, {});

        for (uint32_t c = 0u; c < in_ch; ++c) {
            SovereignAsioBufInfo bi{};
            bi.isInput = 1;
            bi.channelNum = static_cast<long>(c);
            asio_bufs.push_back(bi);
            SovereignAsioChanInfo ci{};
            ci.channel = static_cast<long>(c);
            ci.isInput = 1;
            if (drv->getChannelInfo(&ci) == 0) {
                if (!is_supported_asio_sample_type(ci.type)) {
                    drv->Release();
                    return false;
                }
                asio_in_types[c] = ci.type;
                in_ch_names[c] = ci.name[0] ? std::string(ci.name) : ("ASIO In " + std::to_string(c + 1u));
            } else {
                in_ch_names[c] = "ASIO In " + std::to_string(c + 1u);
            }
        }
        for (uint32_t c = 0u; c < out_ch; ++c) {
            SovereignAsioBufInfo bi{};
            bi.isInput = 0;
            bi.channelNum = static_cast<long>(c);
            asio_bufs.push_back(bi);
            SovereignAsioChanInfo ci{};
            ci.channel = static_cast<long>(c);
            ci.isInput = 0;
            if (drv->getChannelInfo(&ci) == 0) {
                if (!is_supported_asio_sample_type(ci.type)) {
                    drv->Release();
                    return false;
                }
                asio_out_types[c] = ci.type;
                out_ch_names[c] = ci.name[0] ? std::string(ci.name) : ("ASIO Out " + std::to_string(c + 1u));
            } else {
                out_ch_names[c] = "ASIO Out " + std::to_string(c + 1u);
            }
        }

        in_buf.assign(static_cast<size_t>(std::max<uint32_t>(in_ch, 1u)) * kMaxBlock, 0);
        out_buf.assign(static_cast<size_t>(std::max<uint32_t>(out_ch, 1u)) * kMaxBlock, 0);
        in_ptr.resize(std::max<uint32_t>(in_ch, 1u));
        out_ptr.resize(std::max<uint32_t>(out_ch, 1u));
        for (size_t c = 0; c < in_ptr.size(); ++c) in_ptr[c] = in_buf.data() + c * kMaxBlock;
        for (size_t c = 0; c < out_ptr.size(); ++c) out_ptr[c] = out_buf.data() + c * kMaxBlock;

        SovereignAsioCallbacks cbs{};
        cbs.bufferSwitch         = &Impl::asio_buffer_switch;
        cbs.sampleRateDidChange  = &Impl::asio_sr_changed;
        cbs.asioMessage          = &Impl::asio_message;
        cbs.bufferSwitchTimeInfo = &Impl::asio_buffer_switch_time_info;

        asio_drv = drv;
        s_active_asio.store(this, std::memory_order_release);
        if (drv->createBuffers(asio_bufs.data(), static_cast<long>(asio_bufs.size()), req_blk, &cbs) != 0) {
            s_active_asio.store(nullptr, std::memory_order_release);
            asio_drv = nullptr;
            drv->Release();
            return false;
        }

        using_asio = true;
        status.store(1, std::memory_order_release);
        while (!run.load(std::memory_order_acquire) && status.load(std::memory_order_acquire) == 1) {
            if (req_control_panel.exchange(false, std::memory_order_acq_rel)) {
                (void)drv->controlPanel();
            }
            pump_sta_messages();
            (void)MsgWaitForMultipleObjects(wake_ev ? 1u : 0u, wake_ev ? &wake_ev : nullptr, FALSE, 5, QS_ALLINPUT);
        }
        if (status.load(std::memory_order_acquire) == 1) {
            /* Set running BEFORE drv->start() so the very first bufferSwitch callback is never dropped */
            running.store(true, std::memory_order_release);
            if (drv->start() == 0) {
                while (run.load(std::memory_order_acquire)) {
                    if (req_control_panel.exchange(false, std::memory_order_acq_rel)) {
                        (void)drv->controlPanel();
                    }
                    pump_sta_messages();
                    (void)MsgWaitForMultipleObjects(wake_ev ? 1u : 0u, wake_ev ? &wake_ev : nullptr, FALSE, 5, QS_ALLINPUT);
                }
                (void)drv->stop();
            }
            running.store(false, std::memory_order_release);
        }
        s_active_asio.store(nullptr, std::memory_order_release);
        (void)drv->disposeBuffers();
        asio_drv = nullptr;
        drv->Release();
        pump_sta_messages();
        return true;
    }

    /* the audio thread owns every COM object it uses */
    std::atomic<int> status{0};
    std::string err;

    void thread_main() {
        using_asio = false;
        using_loopback = cfg.wasapi_loopback;
        asio_fallback = false;
        in_ch_names.clear();
        out_ch_names.clear();
        std::string target_name = cfg.name;
        bool asio_requested = false;
        if (target_name.rfind("WASAPI_LOOPBACK", 0) == 0) {
            using_loopback = true;
            target_name = (target_name.size() > 16u && target_name[15] == ':') ? target_name.substr(16) : std::string();
        } else if (target_name.rfind("ASIO:", 0) == 0) {
            asio_requested = true;
            const std::string drv = target_name.substr(5);
            if (try_run_asio_loop(drv)) {
                return;
            }
            if (cfg.strict_asio || g_custom_asio_factory.load(std::memory_order_acquire) != nullptr) {
                err = "ASIO driver '" + drv + "' failed to initialize";
                status.store(-1, std::memory_order_release);
                return;
            }
            /* Hardware ASIO driver refused open/exclusive lock or unsupported format -> fall back cleanly to WASAPI */
            asio_fallback = true;
            target_name = drv;
        }
        Com com;
        IMMDeviceEnumerator *en = nullptr;
        IMMDevice *rdev = nullptr, *cdev = nullptr;
        IAudioClient *rc = nullptr, *cc = nullptr;
        IAudioRenderClient *render = nullptr;
        IAudioCaptureClient *capture = nullptr;
        WAVEFORMATEX *rf = nullptr, *cf = nullptr;
        HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        auto fail = [&](const char *m) { err = m; status.store(-1, std::memory_order_release); };
        do {
            if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(&en)))) { fail("MMDeviceEnumerator failed"); break; }
            rdev = find_endpoint(en, eRender, target_name, true);
            if (rdev == nullptr && asio_requested) {
                rdev = find_endpoint(en, eRender, "", true);
            }
            if (rdev == nullptr) { fail("render endpoint not found"); break; }
            out_name = friendly(rdev);
            if (!using_loopback) {
                const std::string cap_q = !cfg.capture_name.empty() ? cfg.capture_name : target_name;
                cdev = find_endpoint(en, eCapture, cap_q, true);
                if (cdev == nullptr) cdev = find_endpoint(en, eCapture, "", true);
            }
            if (FAILED(rdev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&rc))) || FAILED(rc->GetMixFormat(&rf))) { fail("render client failed"); break; }

            /* Try AUTOCONVERTPCM float32 at session rate first so 44.1 / 48 / 96 / 192 kHz Windows devices always open cleanly! */
            WAVEFORMATEXTENSIBLE req_rf{};
            const uint32_t want_out_ch = std::max<uint32_t>(1u, rf->nChannels);
            req_rf.Format.wFormatTag      = WAVE_FORMAT_EXTENSIBLE;
            req_rf.Format.nChannels       = static_cast<WORD>(want_out_ch);
            req_rf.Format.nSamplesPerSec  = cfg.sample_rate;
            req_rf.Format.wBitsPerSample  = 32u;
            req_rf.Format.nBlockAlign     = static_cast<WORD>(want_out_ch * 4u);
            req_rf.Format.nAvgBytesPerSec = cfg.sample_rate * req_rf.Format.nBlockAlign;
            req_rf.Format.cbSize          = 22u;
            req_rf.Samples.wValidBitsPerSample = 32u;
            req_rf.dwChannelMask = (rf->wFormatTag == WAVE_FORMAT_EXTENSIBLE)
                ? reinterpret_cast<const WAVEFORMATEXTENSIBLE *>(rf)->dwChannelMask
                : (want_out_ch == 1u ? SPEAKER_FRONT_CENTER : (SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT));
            req_rf.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;

            const DWORD auto_flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
            HRESULT hr_init = rc->Initialize(AUDCLNT_SHAREMODE_SHARED, auto_flags, 0, 0, &req_rf.Format, nullptr);
            uint32_t active_out_nch = want_out_ch;
            if (SUCCEEDED(hr_init)) {
                rate      = cfg.sample_rate;
                out_ch    = std::min<uint32_t>(want_out_ch, kMaxIo);
                out_float = true;
                out_bits  = 32u;
            } else {
                /* Fallback to device native mix format */
                hr_init = rc->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 0, 0, rf, nullptr);
                if (FAILED(hr_init)) { fail("render initialize failed"); break; }
                rate      = rf->nSamplesPerSec;
                out_ch    = std::min<uint32_t>(rf->nChannels, kMaxIo);
                out_float = is_float(rf);
                out_bits  = rf->wBitsPerSample;
                active_out_nch = rf->nChannels;
            }
            if (FAILED(rc->SetEventHandle(ev)) ||
                FAILED(rc->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void **>(&render)))) { fail("render service failed"); break; }
            UINT32 cap = 0;
            rc->GetBufferSize(&cap);
            block = cap;

            uint32_t active_in_nch = 0u;
            IMMDevice *cap_src_dev = using_loopback ? rdev : cdev;
            if (cap_src_dev != nullptr && SUCCEEDED(cap_src_dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&cc))) &&
                SUCCEEDED(cc->GetMixFormat(&cf))) {
                WAVEFORMATEXTENSIBLE req_cf{};
                const uint32_t want_in_ch = std::max<uint32_t>(1u, cf->nChannels);
                req_cf.Format.wFormatTag      = WAVE_FORMAT_EXTENSIBLE;
                req_cf.Format.nChannels       = static_cast<WORD>(want_in_ch);
                req_cf.Format.nSamplesPerSec  = rate;
                req_cf.Format.wBitsPerSample  = 32u;
                req_cf.Format.nBlockAlign     = static_cast<WORD>(want_in_ch * 4u);
                req_cf.Format.nAvgBytesPerSec = rate * req_cf.Format.nBlockAlign;
                req_cf.Format.cbSize          = 22u;
                req_cf.Samples.wValidBitsPerSample = 32u;
                req_cf.dwChannelMask = (cf->wFormatTag == WAVE_FORMAT_EXTENSIBLE)
                    ? reinterpret_cast<const WAVEFORMATEXTENSIBLE *>(cf)->dwChannelMask
                    : (want_in_ch == 1u ? SPEAKER_FRONT_CENTER : (SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT));
                req_cf.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;

                const DWORD lb_flag = using_loopback ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0u;
                const DWORD cap_auto_flags = lb_flag | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
                HRESULT hr_cap = cc->Initialize(AUDCLNT_SHAREMODE_SHARED, cap_auto_flags, 10000000, 0, &req_cf.Format, nullptr);
                bool cap_ok = false;
                if (SUCCEEDED(hr_cap) && SUCCEEDED(cc->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void **>(&capture)))) {
                    in_name       = using_loopback ? ("Loopback: " + out_name) : friendly(cap_src_dev);
                    in_ch         = std::min<uint32_t>(want_in_ch, kMaxIo);
                    in_float      = true;
                    in_bits       = 32u;
                    active_in_nch = want_in_ch;
                    cap_ok        = true;
                } else if (cf->nSamplesPerSec == rate &&
                           SUCCEEDED(cc->Initialize(AUDCLNT_SHAREMODE_SHARED, lb_flag, 10000000, 0, cf, nullptr)) &&
                           SUCCEEDED(cc->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void **>(&capture)))) {
                    in_name       = using_loopback ? ("Loopback: " + out_name) : friendly(cap_src_dev);
                    in_ch         = std::min<uint32_t>(cf->nChannels, kMaxIo);
                    in_float      = is_float(cf);
                    in_bits       = cf->wBitsPerSample;
                    active_in_nch = cf->nChannels;
                    cap_ok        = true;
                }
                if (!cap_ok) {
                    rel(capture);
                    rel(cc);
                    in_ch = 0u;
                }
            } else {
                rel(capture);
                rel(cc);
                in_ch = 0u;
            }
            for (uint32_t c = 0u; c < in_ch; ++c) {
                in_ch_names.push_back((using_loopback ? "Loopback " : "HW In ") + std::to_string(c + 1u));
            }
            for (uint32_t c = 0u; c < out_ch; ++c) {
                out_ch_names.push_back("HW Out " + std::to_string(c + 1u));
            }
            in_buf.assign(static_cast<size_t>(std::max<uint32_t>(in_ch, 1u)) * kMaxBlock, 0);
            out_buf.assign(static_cast<size_t>(std::max<uint32_t>(out_ch, 1u)) * kMaxBlock, 0);
            in_ptr.resize(std::max<uint32_t>(in_ch, 1u));
            out_ptr.resize(std::max<uint32_t>(out_ch, 1u));
            for (size_t c = 0; c < in_ptr.size(); ++c) in_ptr[c] = in_buf.data() + c * kMaxBlock;
            for (size_t c = 0; c < out_ptr.size(); ++c) out_ptr[c] = out_buf.data() + c * kMaxBlock;
            status.store(1, std::memory_order_release);
            /* wait for start() */
            while (!run.load(std::memory_order_acquire) && status.load(std::memory_order_acquire) == 1) {
                WaitForSingleObject(wake_ev ? wake_ev : ev, 2);
            }
            if (status.load(std::memory_order_acquire) != 1) break;
            DWORD task = 0;
            HANDLE mm = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
            enable_ftz();
            if (cc != nullptr) cc->Start();
            rc->Start();
            running.store(true, std::memory_order_release);
            while (run.load(std::memory_order_acquire)) {
                if (WaitForSingleObject(ev, 200) != WAIT_OBJECT_0) { xruns.fetch_add(1u); continue; }
                UINT32 pad = 0;
                if (FAILED(rc->GetCurrentPadding(&pad))) break;
                uint32_t n = std::min<uint32_t>(cap - pad, kMaxBlock);
                if (n == 0u) continue;
                uint32_t got = 0u;
                if (capture != nullptr && active_in_nch > 0u) {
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
                                const size_t k = static_cast<size_t>(i) * active_in_nch + c;
                                if (in_float) {
                                    d[i] = f_to_s24(reinterpret_cast<const float *>(data)[k]);
                                } else if (in_bits == 16u) {
                                    d[i] = static_cast<int32_t>(reinterpret_cast<const int16_t *>(data)[k]) << 8;
                                } else if (in_bits == 24u) {
                                    const uint8_t *b = data + k * 3u;
                                    uint32_t u = static_cast<uint32_t>(b[0]) | (static_cast<uint32_t>(b[1]) << 8u) | (static_cast<uint32_t>(b[2]) << 16u);
                                    if ((u & 0x00800000u) != 0u) u |= 0xFF000000u;
                                    d[i] = static_cast<int32_t>(u);
                                } else {
                                    d[i] = reinterpret_cast<const int32_t *>(data)[k] >> 8;
                                }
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
                        for (uint32_t c = 0; c < active_out_nch; ++c) {
                            const int32_t v = c < out_ch ? out_buf[static_cast<size_t>(c) * kMaxBlock + i] : 0;
                            const size_t k = static_cast<size_t>(i) * active_out_nch + c;
                            if (out_float) reinterpret_cast<float *>(dst)[k] = s24_to_f(v);
                            else if (out_bits == 16u) reinterpret_cast<int16_t *>(dst)[k] = static_cast<int16_t>(v >> 8);
                            else if (out_bits == 24u) {
                                uint8_t *b = dst + k * 3u;
                                const uint32_t u = static_cast<uint32_t>(std::clamp<int32_t>(v, kS24Min, kS24Max));
                                b[0] = static_cast<uint8_t>(u & 0xFFu);
                                b[1] = static_cast<uint8_t>((u >> 8u) & 0xFFu);
                                b[2] = static_cast<uint8_t>((u >> 16u) & 0xFFu);
                            } else reinterpret_cast<int32_t *>(dst)[k] = v * 256;
                        }
                    render->ReleaseBuffer(n, 0);
                }
                calls.fetch_add(1u, std::memory_order_relaxed);
            }
            rc->Stop();
            if (cc != nullptr) cc->Stop();
            if (mm != nullptr) AvRevertMmThreadCharacteristics(mm);
            running.store(false, std::memory_order_release);
        } while (false);
        if (rf != nullptr) CoTaskMemFree(rf);
        if (cf != nullptr) CoTaskMemFree(cf);
        rel(render); rel(capture); rel(rc); rel(cc); rel(rdev); rel(cdev); rel(en);
        CloseHandle(ev);
    }
};

AudioDevice::AudioDevice() : impl_(std::make_unique<Impl>()) {}
AudioDevice::~AudioDevice() { close(); }

void AudioDevice::set_custom_asio_factory_for_test(CustomAsioFactory fn) noexcept {
    g_custom_asio_factory.store(fn, std::memory_order_release);
}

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
            info.driver_type = "WASAPI";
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

std::vector<DeviceInfo> AudioDevice::list_capture_devices() {
    std::vector<DeviceInfo> v;
    {
        DeviceInfo lb{};
        lb.name        = "Системний звук ПК (WASAPI Loopback L+R)";
        lb.driver_type = "LOOPBACK";
        lb.inputs      = 2u;
        lb.outputs     = 2u;
        lb.sample_rate = 48000.0;
        v.push_back(std::move(lb));
    }
    Com com;
    IMMDeviceEnumerator *en = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(&en)))) return v;
    IMMDeviceCollection *col = nullptr;
    if (SUCCEEDED(en->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &col))) {
        UINT n = 0;
        col->GetCount(&n);
        for (UINT i = 0; i < n; ++i) {
            IMMDevice *d = nullptr;
            if (FAILED(col->Item(i, &d))) continue;
            DeviceInfo info;
            info.name = friendly(d);
            info.driver_type = "WASAPI-IN";
            IAudioClient *c = nullptr;
            WAVEFORMATEX *f = nullptr;
            if (SUCCEEDED(d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&c))) && SUCCEEDED(c->GetMixFormat(&f))) {
                info.inputs = f->nChannels;
                info.sample_rate = f->nSamplesPerSec;
                CoTaskMemFree(f);
            }
            rel(c);
            v.push_back(info);
            d->Release();
        }
        col->Release();
    }
    en->Release();
    return v;
}

std::vector<DeviceInfo> AudioDevice::list_asio_drivers() {
    std::vector<DeviceInfo> out;
    HKEY hAsio = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO", 0, KEY_READ, &hAsio) != ERROR_SUCCESS || !hAsio) {
        return out;
    }
    wchar_t sub[256]{};
    DWORD idx = 0u;
    for (;;) {
        DWORD sub_len = static_cast<DWORD>(sizeof(sub) / sizeof(sub[0]));
        if (RegEnumKeyExW(hAsio, idx++, sub, &sub_len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        std::string aname = narrow(sub);
        DeviceInfo info{};
        info.name        = aname;
        info.driver_type = "ASIO";
        info.inputs      = 64u;
        info.outputs     = 64u;
        info.sample_rate = 48000.0;
        if (aname.find("256") != std::string::npos || aname.find("MADI") != std::string::npos ||
            aname.find("Matrix") != std::string::npos) {
            info.inputs  = 256u;
            info.outputs = 256u;
        }
        HKEY hSub = nullptr;
        if (RegOpenKeyExW(hAsio, sub, 0, KEY_READ, &hSub) == ERROR_SUCCESS && hSub) {
            DWORD val = 0u, sz = sizeof(DWORD), typ = 0u;
            if (RegQueryValueExW(hSub, L"Channels", nullptr, &typ, reinterpret_cast<LPBYTE>(&val), &sz) == ERROR_SUCCESS &&
                typ == REG_DWORD && val > 0u) {
                info.inputs  = std::min<uint32_t>(val, 256u);
                info.outputs = std::min<uint32_t>(val, 256u);
            }
            RegCloseKey(hSub);
        }
        out.push_back(std::move(info));
    }
    RegCloseKey(hAsio);
    return out;
}

std::vector<DeviceInfo> AudioDevice::list_all_os_devices() {
    std::vector<DeviceInfo> out;
    {
        DeviceInfo cl{};
        cl.name        = "CrossLink Direct (256x256 SHM)";
        cl.driver_type = "CrossLink";
        cl.inputs      = 256u;
        cl.outputs     = 256u;
        cl.sample_rate = 48000.0;
        out.push_back(std::move(cl));
    }
    for (auto &d : list_asio_drivers()) {
        out.push_back(std::move(d));
    }
    {
        DeviceInfo lb{};
        lb.name        = "Системний звук ПК (WASAPI Loopback L+R)";
        lb.driver_type = "LOOPBACK";
        lb.inputs      = 2u;
        lb.outputs     = 2u;
        lb.sample_rate = 48000.0;
        out.push_back(std::move(lb));
    }
    for (auto &d : list()) {
        d.driver_type = "WASAPI";
        out.push_back(std::move(d));
    }
    return out;
}

bool AudioDevice::open(const DeviceConfig &cfg, DeviceCallback cb, std::string &err) {
    close();
    Impl &I = *impl_;
    I.cfg = cfg;
    I.cb = std::move(cb);
    I.run.store(false, std::memory_order_release);
    I.req_control_panel.store(false, std::memory_order_release);
    I.status.store(0, std::memory_order_release);
    I.err.clear();
    I.th = std::thread([&I]() { I.thread_main(); });
    while (I.status.load(std::memory_order_acquire) == 0) Sleep(1);
    if (I.status.load(std::memory_order_acquire) < 0) { I.th.join(); err = I.err; return false; }
    I.opened = true;
    return true;
}

bool AudioDevice::start(std::string &err) {
    Impl &I = *impl_;
    if (!I.opened) { err = "device not open"; return false; }
    I.run.store(true, std::memory_order_release);
    if (I.wake_ev) SetEvent(I.wake_ev);
    for (int i = 0; i < 2000 && !I.running.load(std::memory_order_acquire); ++i) Sleep(1);
    if (!I.running.load(std::memory_order_acquire)) { err = I.using_asio ? "ASIO stream did not start" : "WASAPI stream did not start"; return false; }
    return true;
}

void AudioDevice::stop() {
    Impl &I = *impl_;
    if (!I.opened) return;
    I.run.store(false, std::memory_order_release);
    if (I.wake_ev) SetEvent(I.wake_ev);
    for (int i = 0; i < 2000 && I.running.load(std::memory_order_acquire); ++i) Sleep(1);
}

void AudioDevice::close() {
    Impl &I = *impl_;
    if (!I.opened) return;
    I.run.store(false, std::memory_order_release);
    I.opened = false;
    I.status.store(3, std::memory_order_release); /* releases a thread still waiting for start() */
    if (I.wake_ev) SetEvent(I.wake_ev);
    if (I.th.joinable()) I.th.join();
    I.in_ch = I.out_ch = 0u;
    I.using_asio = false;
}

bool AudioDevice::open_control_panel() {
    Impl &I = *impl_;
    if (!I.opened || !I.using_asio) return false;
    I.req_control_panel.store(true, std::memory_order_release);
    if (I.wake_ev) SetEvent(I.wake_ev);
    return true;
}

bool AudioDevice::is_open() const { return impl_->opened; }
bool AudioDevice::running() const { return impl_->running.load(std::memory_order_acquire); }
bool AudioDevice::is_asio() const { return impl_->opened && impl_->using_asio; }
bool AudioDevice::is_loopback() const { return impl_->opened && impl_->using_loopback; }
uint32_t AudioDevice::inputs() const { return impl_->in_ch; }
uint32_t AudioDevice::outputs() const { return impl_->out_ch; }
uint32_t AudioDevice::block() const { return impl_->block; }
uint32_t AudioDevice::sample_rate() const { return impl_->rate; }
std::vector<std::string> AudioDevice::input_channel_names() const { return impl_->in_ch_names; }
std::vector<std::string> AudioDevice::output_channel_names() const { return impl_->out_ch_names; }
std::string AudioDevice::last_error() const { return impl_->err; }
uint64_t AudioDevice::xruns() const { return impl_->xruns.load(std::memory_order_relaxed); }
uint64_t AudioDevice::callbacks() const { return impl_->calls.load(std::memory_order_relaxed); }
std::string AudioDevice::describe() const {
    const Impl &I = *impl_;
    if (!I.opened) return "no device";
    char b[280];
    if (I.using_asio) {
        std::snprintf(b, sizeof(b), "ASIO '%s' %u out / %u in %u Hz buffer %u",
                      I.out_name.c_str(), I.out_ch, I.in_ch, I.rate, I.block);
    } else {
        std::snprintf(b, sizeof(b), "WASAPI shared%s '%s' %u out / %u in%s%s %u Hz buffer %u",
                      I.asio_fallback ? " (ASIO fallback)" : "",
                      I.out_name.c_str(), I.out_ch, I.in_ch, I.in_ch ? " '" : "",
                      I.in_ch ? (I.in_name + "'").c_str() : "", I.rate, I.block);
    }
    return b;
}

} /* namespace daw::io */
