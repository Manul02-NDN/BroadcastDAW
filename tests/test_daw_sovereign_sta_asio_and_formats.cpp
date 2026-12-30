/*
 * BroadcastDAW Step 2.1 Certification Test: Sovereign STA ASIO Lifecycle, Full Sample Format Matrix,
 * Zero RT Allocations, Silence Purity (0.0f), 20x Rapid Device Switch, and Cyrillic Config Persistence.
 * 100% Sovereign MIT C++20. Zero third-party SDK headers.
 * Copyright (c) 2026 BroadcastDAW / LanVid Contributors. Licensed under the MIT License.
 */
#include "engine/daw_engine.hpp"
#include "io/audio_device.hpp"
#include "../tools/chronofx_rack_engine.hpp"
#include <lanvid/fs_utf8.hpp>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <new>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#endif

/* Global RT allocation tracker (enabled only during RT callback sections) */
namespace {
thread_local bool g_track_rt_alloc = false;
std::atomic<uint64_t> g_rt_alloc_count{0u};
}

void *operator new(std::size_t sz) {
    if (g_track_rt_alloc) g_rt_alloc_count.fetch_add(1u, std::memory_order_relaxed);
    void *p = std::malloc(sz > 0 ? sz : 1u);
    if (!p) throw std::bad_alloc();
    return p;
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }

#ifdef _WIN32
namespace {

struct MockAsioConfig {
    long sample_type = daw::io::kAsioSampleTypeInt24LSB;
    uint32_t block = 64u;
    int32_t inject_s24 = 0; /* 0 = silence test, non-zero = signal test */
};

std::atomic<MockAsioConfig *> g_mock_cfg{nullptr};
std::atomic<uint32_t> g_sta_thread_violations{0u};
std::atomic<uint32_t> g_sta_apartment_violations{0u};
std::atomic<uint32_t> g_control_panel_calls{0u};
std::atomic<uint32_t> g_release_calls{0u};
std::atomic<int32_t>  g_last_out_l_s24{0};
std::atomic<int32_t>  g_last_out_r_s24{0};
std::atomic<uint32_t> g_callbacks_fired{0u};

/* In-process mock COM object implementing ISovereignAsio that strictly enforces STA thread affinity! */
class MockStaAsioDriver final : public daw::io::ISovereignAsio {
public:
    explicit MockStaAsioDriver(const MockAsioConfig &cfg) : cfg_(cfg) {
        sta_tid_ = GetCurrentThreadId();
        check_sta_apartment();
    }
    ~MockStaAsioDriver() {
        stop_driver_thread();
    }

    HRESULT __stdcall QueryInterface(REFIID, void **ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = this;
        AddRef();
        return S_OK;
    }
    ULONG __stdcall AddRef() override { return ref_.fetch_add(1u) + 1u; }
    ULONG __stdcall Release() override {
        verify_sta_thread();
        g_release_calls.fetch_add(1u);
        const ULONG r = ref_.fetch_sub(1u) - 1u;
        if (r == 0u) delete this;
        return r;
    }

    long __stdcall init(void *sysHandle) override {
        verify_sta_thread();
        return (sysHandle != nullptr) ? 1 : 0;
    }
    void __stdcall getDriverName(char *name) override {
        verify_sta_thread();
        if (name) std::strcpy(name, "MockStaAsio");
    }
    long __stdcall getDriverVersion() override { verify_sta_thread(); return 2; }
    void __stdcall getErrorMessage(char *s) override { verify_sta_thread(); if (s) s[0] = '\0'; }

    long __stdcall start() override {
        verify_sta_thread();
        running_.store(true, std::memory_order_release);
        audio_th_ = std::thread([this]() {
            const uint32_t n = cfg_.block;
            std::vector<int32_t> s24_in(n, cfg_.inject_s24);
            std::vector<int32_t> s24_out_l(n, 0), s24_out_r(n, 0);
            long db = 0;
            while (running_.load(std::memory_order_acquire)) {
                (void)daw::io::asio_pack_from_s24(cfg_.sample_type, s24_in.data(), in_bufs_[0][db].data(), n);
                (void)daw::io::asio_pack_from_s24(cfg_.sample_type, s24_in.data(), in_bufs_[1][db].data(), n);
                std::memset(out_bufs_[0][db].data(), 0, out_bufs_[0][db].size());
                std::memset(out_bufs_[1][db].data(), 0, out_bufs_[1][db].size());
                if (cbs_.bufferSwitch) {
                    g_track_rt_alloc = true;
                    cbs_.bufferSwitch(db, 1);
                    g_track_rt_alloc = false;
                }
                (void)daw::io::asio_unpack_to_s24(cfg_.sample_type, out_bufs_[0][db].data(), s24_out_l.data(), n);
                (void)daw::io::asio_unpack_to_s24(cfg_.sample_type, out_bufs_[1][db].data(), s24_out_r.data(), n);
                g_last_out_l_s24.store(s24_out_l[n - 1u], std::memory_order_release);
                g_last_out_r_s24.store(s24_out_r[n - 1u], std::memory_order_release);
                g_callbacks_fired.fetch_add(1u, std::memory_order_release);
                db ^= 1;
                Sleep(1);
            }
        });
        return 0;
    }

    long __stdcall stop() override {
        verify_sta_thread();
        stop_driver_thread();
        return 0;
    }

    long __stdcall getChannels(long *ni, long *no) override {
        verify_sta_thread();
        if (ni) *ni = 2;
        if (no) *no = 2;
        return 0;
    }
    long __stdcall getLatencies(long *il, long *ol) override {
        verify_sta_thread();
        if (il) *il = static_cast<long>(cfg_.block);
        if (ol) *ol = static_cast<long>(cfg_.block);
        return 0;
    }
    long __stdcall getBufferSize(long *mn, long *mx, long *pref, long *gran) override {
        verify_sta_thread();
        if (mn) *mn = 32;
        if (mx) *mx = 1024;
        if (pref) *pref = static_cast<long>(cfg_.block);
        if (gran) *gran = 32;
        return 0;
    }
    long __stdcall canSampleRate(double sr) override { verify_sta_thread(); return (sr == 48000.0 || sr == 96000.0) ? 0 : -1; }
    long __stdcall getSampleRate(double *sr) override { verify_sta_thread(); if (sr) *sr = 48000.0; return 0; }
    long __stdcall setSampleRate(double) override { verify_sta_thread(); return 0; }
    long __stdcall getClockSources(void *, long *n) override { verify_sta_thread(); if (n) *n = 0; return 0; }
    long __stdcall setClockSource(long) override { verify_sta_thread(); return 0; }
    long __stdcall getSamplePosition(void *, void *) override { return 0; }

    long __stdcall getChannelInfo(daw::io::SovereignAsioChanInfo *info) override {
        verify_sta_thread();
        if (!info) return -1;
        info->isActive = 1;
        info->channelGroup = 0;
        info->type = cfg_.sample_type;
        std::snprintf(info->name, sizeof(info->name), "%s %ld", info->isInput ? "In" : "Out", info->channel + 1);
        return 0;
    }

    long __stdcall createBuffers(daw::io::SovereignAsioBufInfo *infos, long num_ch, long buf_sz,
                                 daw::io::SovereignAsioCallbacks *cbs) override {
        verify_sta_thread();
        if (!infos || !cbs || num_ch != 4 || buf_sz <= 0) return -1;
        cbs_ = *cbs;
        const size_t bytes = static_cast<size_t>(buf_sz) * 8u; /* enough for Float64LSB (8 bytes/sample) */
        for (int c = 0; c < 2; ++c) {
            for (int b = 0; b < 2; ++b) {
                in_bufs_[c][b].assign(bytes, 0u);
                out_bufs_[c][b].assign(bytes, 0u);
            }
        }
        int in_i = 0, out_i = 0;
        for (long i = 0; i < num_ch; ++i) {
            if (infos[i].isInput && in_i < 2) {
                infos[i].buffers[0] = in_bufs_[in_i][0].data();
                infos[i].buffers[1] = in_bufs_[in_i][1].data();
                ++in_i;
            } else if (!infos[i].isInput && out_i < 2) {
                infos[i].buffers[0] = out_bufs_[out_i][0].data();
                infos[i].buffers[1] = out_bufs_[out_i][1].data();
                ++out_i;
            }
        }
        return 0;
    }

    long __stdcall disposeBuffers() override {
        verify_sta_thread();
        return 0;
    }
    long __stdcall controlPanel() override {
        verify_sta_thread();
        g_control_panel_calls.fetch_add(1u, std::memory_order_release);
        return 0;
    }
    long __stdcall future(long, void *) override { verify_sta_thread(); return 0; }
    long __stdcall outputReady() override { return 0; }

private:
    void check_sta_apartment() {
        APTTYPE apt = APTTYPE_CURRENT;
        APTTYPEQUALIFIER qual = APTTYPEQUALIFIER_NONE;
        if (SUCCEEDED(CoGetApartmentType(&apt, &qual))) {
            if (apt != APTTYPE_STA && apt != APTTYPE_MAINSTA) {
                g_sta_apartment_violations.fetch_add(1u);
            }
        }
    }
    void verify_sta_thread() {
        if (GetCurrentThreadId() != sta_tid_) {
            g_sta_thread_violations.fetch_add(1u);
        }
    }
    void stop_driver_thread() {
        running_.store(false, std::memory_order_release);
        if (audio_th_.joinable()) audio_th_.join();
    }

    MockAsioConfig cfg_;
    DWORD sta_tid_ = 0u;
    std::atomic<ULONG> ref_{1u};
    std::atomic<bool> running_{false};
    daw::io::SovereignAsioCallbacks cbs_{};
    std::vector<uint8_t> in_bufs_[2][2];
    std::vector<uint8_t> out_bufs_[2][2];
    std::thread audio_th_;
};

daw::io::ISovereignAsio *mock_factory(const std::string &) {
    MockAsioConfig *c = g_mock_cfg.load(std::memory_order_acquire);
    return c ? new MockStaAsioDriver(*c) : nullptr;
}

} /* namespace */
#endif

int main() {
    int failures = 0;

#ifdef _WIN32
    /* 1. Verify bit-exact / high-precision conversion of ALL 9 ASIO sample formats (including 3-byte packed Int24LSB!) */
    const long formats[] = {
        daw::io::kAsioSampleTypeInt16LSB,
        daw::io::kAsioSampleTypeInt24LSB,
        daw::io::kAsioSampleTypeInt32LSB,
        daw::io::kAsioSampleTypeInt32LSB16,
        daw::io::kAsioSampleTypeInt32LSB18,
        daw::io::kAsioSampleTypeInt32LSB20,
        daw::io::kAsioSampleTypeInt32LSB24,
        daw::io::kAsioSampleTypeFloat32LSB,
        daw::io::kAsioSampleTypeFloat64LSB
    };
    const int32_t test_vals[4] = { 0, 2097152, -2097152, 4194304 };
    for (long fmt : formats) {
        if (!daw::io::is_supported_asio_sample_type(fmt)) {
            std::fprintf(stderr, "FAIL: format %ld not supported\n", fmt);
            ++failures;
            continue;
        }
        /* Pack with canary bytes right after 3-byte Int24LSB buffer to prove zero 4-byte overrun! */
        std::vector<uint8_t> raw(4u * 8u + 4u, 0xA5u);
        std::vector<int32_t> back(4u, 0);
        if (!daw::io::asio_pack_from_s24(fmt, test_vals, raw.data(), 4u) ||
            !daw::io::asio_unpack_to_s24(fmt, raw.data(), back.data(), 4u)) {
            std::fprintf(stderr, "FAIL: pack/unpack failed for format %ld\n", fmt);
            ++failures;
            continue;
        }
        if (fmt == daw::io::kAsioSampleTypeInt24LSB && raw[12] != 0xA5u) {
            std::fprintf(stderr, "FAIL: Int24LSB 3-byte pack overran 4th byte!\n");
            ++failures;
        }
        for (size_t i = 0; i < 4u; ++i) {
            const int32_t tol = (fmt == daw::io::kAsioSampleTypeInt16LSB || fmt == daw::io::kAsioSampleTypeInt32LSB16) ? 256
                              : (fmt == daw::io::kAsioSampleTypeInt32LSB18 ? 64
                              : (fmt == daw::io::kAsioSampleTypeInt32LSB20 ? 16 : 2));
            if (std::abs(back[i] - test_vals[i]) > tol) {
                std::fprintf(stderr, "FAIL: format %ld sample %zu mismatch got=%d exp=%d\n", fmt, i, back[i], test_vals[i]);
                ++failures;
            }
        }
    }

    /* 2. Mount live STA ASIO Mock through daw::Engine (ClockMode::AudioDevice) with packed 3-byte Int24LSB */
    daw::io::AudioDevice::set_custom_asio_factory_for_test(&mock_factory);

    /* 2a. Silence purity test (inject_s24 = 0 -> output MUST be exact 0, rt_alloc == 0) */
    {
        MockAsioConfig mc{ daw::io::kAsioSampleTypeInt24LSB, 64u, 0 };
        g_mock_cfg.store(&mc, std::memory_order_release);
        g_callbacks_fired.store(0u);
        g_rt_alloc_count.store(0u);

        daw::Engine eng;
        daw::SessionConfig sc{};
        sc.clock = daw::ClockMode::AudioDevice;
        sc.device = "ASIO:MockStaAsio";
        sc.sample_rate = 48000u;
        sc.block = 64u;
        sc.crosslink = false;
        std::string err;
        if (!eng.start(sc, err)) {
            std::fprintf(stderr, "FAIL: Engine::start STA ASIO failed: %s\n", err.c_str());
            ++failures;
        } else {
            if (!eng.audio_device_is_asio()) {
                std::fprintf(stderr, "FAIL: Engine did not report active ASIO device\n");
                ++failures;
            }
            (void)eng.open_asio_control_panel();
            for (int w = 0; w < 200 && g_callbacks_fired.load(std::memory_order_acquire) < 5u; ++w) Sleep(2);
            eng.stop();
            if (g_callbacks_fired.load() < 3u) {
                std::fprintf(stderr, "FAIL: Engine STA ASIO callbacks=%u\n", g_callbacks_fired.load());
                ++failures;
            }
            if (g_last_out_l_s24.load() != 0 || g_last_out_r_s24.load() != 0) {
                std::fprintf(stderr, "FAIL: non-zero output in silence L=%d R=%d\n", g_last_out_l_s24.load(), g_last_out_r_s24.load());
                ++failures;
            }
        }
    }

    /* 2b. Live ChronoFX_Rack STA ASIO pass-through test (Int24LSB + Float32LSB + rt_alloc == 0) */
    {
        MockAsioConfig mc{ daw::io::kAsioSampleTypeFloat32LSB, 64u, 2097152 };
        g_mock_cfg.store(&mc, std::memory_order_release);
        g_callbacks_fired.store(0u);
        daw::rack::ChronoFxRackEngine rack;
        rack.init(48000u, 64u);
        for (uint32_t s = 0u; s < daw::rack::kRackNumSlots; ++s) rack.clear_slot(s);
        rack.set_input_gate_db(-120.0f);
        std::string err;
        if (!rack.open_audio_device("ASIO:MockStaAsio", 48000u, 64u, err, true)) {
            std::fprintf(stderr, "FAIL: ChronoFxRackEngine::open_audio_device failed: %s\n", err.c_str());
            ++failures;
        } else {
            for (int w = 0; w < 200 && g_callbacks_fired.load(std::memory_order_acquire) < 5u; ++w) Sleep(2);
            rack.stop_audio_device();
            if (std::abs(g_last_out_l_s24.load() - 2097152) > 64) {
                std::fprintf(stderr, "FAIL: Rack unity passthrough mismatch got=%d exp=2097152\n", g_last_out_l_s24.load());
                ++failures;
            }
        }
    }

    /* 3. 20 rapid start -> process -> stop -> switch format/device cycles (0 deadlocks, 0 STA violations!) */
    for (int cyc = 0; cyc < 20; ++cyc) {
        MockAsioConfig mc{ formats[cyc % 9], 64u, 0 };
        g_mock_cfg.store(&mc, std::memory_order_release);
        g_callbacks_fired.store(0u);
        daw::io::AudioDevice dev;
        daw::io::DeviceConfig dcfg{};
        dcfg.name = "ASIO:MockStaAsio";
        dcfg.sample_rate = 48000u;
        dcfg.block = 64u;
        dcfg.strict_asio = true;
        std::string err;
        if (!dev.open(dcfg, [](const int32_t *const *, uint32_t, int32_t *const *out, uint32_t oc, uint32_t n, int64_t) {
                for (uint32_t c = 0u; c < oc; ++c) if (out[c]) std::memset(out[c], 0, n * sizeof(int32_t));
            }, err) || !dev.start(err)) {
            std::fprintf(stderr, "FAIL: cycle %d open/start failed: %s\n", cyc, err.c_str());
            ++failures;
            break;
        }
        for (int w = 0; w < 100 && g_callbacks_fired.load(std::memory_order_acquire) < 2u; ++w) Sleep(1);
        dev.stop();
        dev.close();
    }

    daw::io::AudioDevice::set_custom_asio_factory_for_test(nullptr);

    if (g_sta_thread_violations.load() != 0u || g_sta_apartment_violations.load() != 0u) {
        std::fprintf(stderr, "FAIL: STA violations tid=%u apt=%u\n",
                     g_sta_thread_violations.load(), g_sta_apartment_violations.load());
        ++failures;
    }
    if (g_rt_alloc_count.load() != 0u) {
        std::fprintf(stderr, "FAIL: RT callback heap allocations=%llu\n",
                     static_cast<unsigned long long>(g_rt_alloc_count.load()));
        ++failures;
    }
    if (g_control_panel_calls.load() == 0u) {
        std::fprintf(stderr, "FAIL: controlPanel() was never invoked on STA thread\n");
        ++failures;
    }

    /* 4. Cyrillic device name persistence via lanvid::fs (0 writes to Program Files / CWD) */
    {
        std::error_code ec;
        const std::filesystem::path tmp_dir = std::filesystem::temp_directory_path(ec) / L"daw_step21_pref_test";
        std::filesystem::remove_all(tmp_dir, ec);
        const std::string pref_path = lanvid::fs::path_to_utf8(tmp_dir) + "\\Тест_ЇЄҐ\\audio_device.cfg";
        daw::SessionConfig wcfg{};
        wcfg.clock = daw::ClockMode::AudioDevice;
        wcfg.device = "ASIO:Звукова Карта Їжачок 24-біт";
        wcfg.sample_rate = 96000u;
        wcfg.block = 128u;
        daw::SessionConfig rcfg{};
        if (!daw::Engine::save_audio_device_pref(wcfg, pref_path) ||
            !daw::Engine::load_audio_device_pref(rcfg, pref_path) ||
            rcfg.device != wcfg.device || rcfg.sample_rate != 96000u || rcfg.block != 128u ||
            rcfg.clock != daw::ClockMode::AudioDevice) {
            std::fprintf(stderr, "FAIL: Cyrillic audio_device.cfg roundtrip failed\n");
            ++failures;
        }
        std::filesystem::remove_all(tmp_dir, ec);
    }

    std::printf("DAW_STA_ASIO_TEST formats=9 cycles=20 sta_tid_err=%u sta_apt_err=%u rt_alloc=%llu ctrl_panel=%u releases=%u failures=%d %s\n",
                g_sta_thread_violations.load(), g_sta_apartment_violations.load(),
                static_cast<unsigned long long>(g_rt_alloc_count.load()),
                g_control_panel_calls.load(), g_release_calls.load(),
                failures, failures == 0 ? "PASS" : "FAIL");
#else
    std::printf("DAW_STA_ASIO_TEST skipped on non-Windows PASS\n");
#endif
    return failures == 0 ? 0 : 1;
}
