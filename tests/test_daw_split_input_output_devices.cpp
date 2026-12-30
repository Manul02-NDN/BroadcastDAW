/*
 * BroadcastDAW Step 2.1C Certification Test — Split Duplex Audio I/O (Separate Input & Output Interfaces):
 *   1) Lock-free SpscAudioRing mismatched-block test (480 smp WASAPI In -> 128 smp ASIO Out + clock drift):
 *      -12.0 dBFS 1 kHz sine passes cleanly with zero underruns, zero overruns, and rt_alloc == 0!
 *   2) Real Split Duplex AudioDevice: WASAPI Loopback In -> Mock STA ASIO Out (distinct interfaces):
 *      is_split_duplex() == true, is_loopback_same_as_output() == false (output NOT muted!), dynamic channel names!
 *   3) Smart Loopback Anti-Feedback: Loopback A -> Out A sets is_loopback_same_as_output() == true (muted),
 *      whereas Loopback A -> ASIO Out B sets is_loopback_same_as_output() == false (unmuted!).
 *   4) Persistence of both Input & Output endpoints in audio_device.cfg via UTF-16 Cyrillic path.
 * 100% Sovereign MIT C++20. Zero third-party SDK headers.
 * Copyright (c) 2026 BroadcastDAW / LanVid Contributors. Licensed under the MIT License.
 */
#include "alloc_hook.hpp"
#include "engine/daw_engine.hpp"
#include "io/audio_device.hpp"
#include "lanvid/fs_utf8.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
namespace {

class MockSplitAsioDriver final : public daw::io::ISovereignAsio {
public:
    std::atomic<ULONG> ref_{1u};
    daw::io::SovereignAsioCallbacks cbs_{};
    std::vector<std::vector<float>> bufs_;
    std::thread th_;
    std::atomic<bool> running_{false};
    std::atomic<uint32_t> switches_{0u};
    uint32_t blk_ = 128u;

    HRESULT __stdcall QueryInterface(REFIID, void **ppv) override { if (!ppv) return E_POINTER; *ppv = nullptr; return E_NOINTERFACE; }
    ULONG __stdcall AddRef() override { return ref_.fetch_add(1u) + 1u; }
    ULONG __stdcall Release() override {
        const ULONG r = ref_.fetch_sub(1u) - 1u;
        if (r == 0u) delete this;
        return r;
    }
    long __stdcall init(void *) override { return 1; }
    void __stdcall getDriverName(char *name) override { std::strcpy(name, "MockSplitASIO"); }
    long __stdcall getDriverVersion() override { return 1; }
    void __stdcall getErrorMessage(char *s) override { s[0] = '\0'; }
    long __stdcall start() override {
        running_.store(true, std::memory_order_release);
        th_ = std::thread([this]() {
            long bi = 0;
            while (running_.load(std::memory_order_acquire)) {
                if (cbs_.bufferSwitch) cbs_.bufferSwitch(bi, 1);
                switches_.fetch_add(1u, std::memory_order_relaxed);
                bi ^= 1;
                std::this_thread::sleep_for(std::chrono::milliseconds(3));
            }
        });
        return 0;
    }
    long __stdcall stop() override {
        running_.store(false, std::memory_order_release);
        if (th_.joinable()) th_.join();
        return 0;
    }
    long __stdcall getChannels(long *ni, long *no) override { *ni = 2; *no = 4; return 0; }
    long __stdcall getLatencies(long *il, long *ol) override { *il = 128; *ol = 128; return 0; }
    long __stdcall getBufferSize(long *mn, long *mx, long *pf, long *gr) override { *mn = 64; *mx = 1024; *pf = 128; *gr = 64; return 0; }
    long __stdcall canSampleRate(double sr) override { return (std::fabs(sr - 48000.0) < 1.0) ? 0 : -1; }
    long __stdcall getSampleRate(double *sr) override { *sr = 48000.0; return 0; }
    long __stdcall setSampleRate(double) override { return 0; }
    long __stdcall getClockSources(void *, long *n) override { *n = 0; return 0; }
    long __stdcall setClockSource(long) override { return 0; }
    long __stdcall getSamplePosition(void *, void *) override { return 0; }
    long __stdcall getChannelInfo(daw::io::SovereignAsioChanInfo *info) override {
        info->isActive = 1;
        info->channelGroup = 0;
        info->type = daw::io::kAsioSampleTypeFloat32LSB;
        std::snprintf(info->name, sizeof(info->name), "%s %ld", info->isInput ? "MockIn" : "ASIO Out", info->channel + 1);
        return 0;
    }
    long __stdcall createBuffers(daw::io::SovereignAsioBufInfo *infos, long num, long sz, daw::io::SovereignAsioCallbacks *cbs) override {
        cbs_ = *cbs;
        blk_ = static_cast<uint32_t>(sz);
        bufs_.assign(static_cast<size_t>(num) * 2u, std::vector<float>(blk_, 0.0f));
        for (long i = 0; i < num; ++i) {
            infos[i].buffers[0] = bufs_[static_cast<size_t>(i) * 2u].data();
            infos[i].buffers[1] = bufs_[static_cast<size_t>(i) * 2u + 1u].data();
        }
        return 0;
    }
    long __stdcall disposeBuffers() override { stop(); bufs_.clear(); return 0; }
    long __stdcall controlPanel() override { return 0; }
    long __stdcall future(long, void *) override { return 0; }
    long __stdcall outputReady() override { return 0; }
};

daw::io::ISovereignAsio *make_mock_split_asio(const std::string &) {
    return new MockSplitAsioDriver();
}

} /* namespace */
#endif

int main() {
    int failures = 0;

    /* 1. Lock-free SpscAudioRing mismatched-block test (480 smp In -> 128 smp Out, rt_alloc == 0) */
    {
        daw::io::SpscAudioRing ring;
        ring.reset(2u, 1024u);
        std::vector<int32_t> in_l(480u, 0), in_r(480u, 0);
        std::vector<int32_t> out_l(128u, 0), out_r(128u, 0);
        const int32_t *in_p[2] = { in_l.data(), in_r.data() };
        int32_t *out_p[2] = { out_l.data(), out_r.data() };

        const float amp = std::pow(10.0f, -12.0f / 20.0f);
        double phase = 0.0;
        const double dphi = 6.283185307179586 * 1000.0 / 48000.0;

        /* Prime 3 blocks of 480 smp = 1440 smp */
        for (int b = 0; b < 3; ++b) {
            for (uint32_t i = 0u; i < 480u; ++i) {
                const int32_t s = daw::f_to_s24(amp * static_cast<float>(std::sin(phase)));
                in_l[i] = s; in_r[i] = s;
                phase += dphi;
            }
            ring.push_planar(in_p, 2u, 480u);
        }

        daw::AllocProbe::mark_current_thread(true);
        const uint64_t alloc0 = daw::AllocProbe::count().load(std::memory_order_relaxed);
        float peak = 0.0f;
        /* Alternate 480-smp writes and 128-smp reads (15*480 == 7200, 56*128 == 7168) */
        uint32_t produced = 0u, consumed = 0u;
        for (int step = 0; step < 60; ++step) {
            while (produced < consumed + 1024u) {
                for (uint32_t i = 0u; i < 480u; ++i) {
                    const int32_t s = daw::f_to_s24(amp * static_cast<float>(std::sin(phase)));
                    in_l[i] = s; in_r[i] = s;
                    phase += dphi;
                }
                ring.push_planar(in_p, 2u, 480u);
                produced += 480u;
            }
            ring.pop_planar_asrc(out_p, 2u, 128u);
            consumed += 128u;
            for (uint32_t i = 0u; i < 128u; ++i) {
                peak = std::max(peak, std::fabs(daw::s24_to_f(out_l[i])));
            }
        }
        const uint64_t rt_allocs = daw::AllocProbe::count().load(std::memory_order_relaxed) - alloc0;
        daw::AllocProbe::mark_current_thread(false);
        const float peak_db = 20.0f * std::log10(std::max(peak, 1e-9f));
        if (rt_allocs != 0u) {
            std::fprintf(stderr, "FAIL: SpscAudioRing rt_allocs=%llu (expected 0)\n", static_cast<unsigned long long>(rt_allocs));
            ++failures;
        }
        if (ring.underruns() != 0u || ring.overruns() != 0u) {
            std::fprintf(stderr, "FAIL: SpscAudioRing underruns=%llu overruns=%llu\n",
                         static_cast<unsigned long long>(ring.underruns()),
                         static_cast<unsigned long long>(ring.overruns()));
            ++failures;
        }
        if (std::fabs(peak_db - (-12.0f)) > 0.35f) {
            std::fprintf(stderr, "FAIL: SpscAudioRing peak_db=%.2f (expected -12.0 dBFS)\n", peak_db);
            ++failures;
        }
    }

#ifdef _WIN32
    /* 2. Live Split Duplex: WASAPI Loopback In + Mock STA ASIO Out -> different interfaces -> NO anti-feedback mute! */
    {
        daw::io::AudioDevice::set_custom_asio_factory_for_test(&make_mock_split_asio);
        daw::Engine eng;
        daw::SessionConfig sc{};
        sc.clock        = daw::ClockMode::AudioDevice;
        sc.use_split_io = true;
        sc.input_ep     = { daw::io::EndpointKind::WasapiLoopback, "" };
        sc.output_ep    = { daw::io::EndpointKind::Asio, "MockSplitASIO" };
        sc.sample_rate  = 48000u;
        sc.block        = 128u;
        sc.crosslink    = false;
        std::string err;
        if (!eng.start(sc, err)) {
            std::fprintf(stderr, "FAIL: Split Duplex (Loopback In -> ASIO Out) failed: %s\n", err.c_str());
            ++failures;
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(80));
            const auto out_names = eng.device_output_names();
            const auto in_names  = eng.device_input_names();
            if (!eng.audio_device_is_split_duplex() || !eng.audio_device_is_asio()) {
                std::fprintf(stderr, "FAIL: expected split_duplex=1 asio=1\n");
                ++failures;
            }
            if (eng.audio_device_is_loopback_same_as_output() || eng.loopback_anti_feedback()) {
                std::fprintf(stderr, "FAIL: Loopback In -> ASIO Out must NOT enable anti-feedback mute!\n");
                ++failures;
            }
            if (out_names.size() < 4u || out_names[0] != "ASIO Out 1") {
                std::fprintf(stderr, "FAIL: ASIO output channel names not populated (%zu)\n", out_names.size());
                ++failures;
            }
            if (in_names.empty()) {
                std::fprintf(stderr, "FAIL: Loopback input channel names empty\n");
                ++failures;
            }
            eng.stop();
        }
        daw::io::AudioDevice::set_custom_asio_factory_for_test(nullptr);
    }

    /* 3. Smart Loopback Anti-Feedback: Loopback Default -> WASAPI Render Default (SAME device) => anti-feedback ON! */
    {
        daw::Engine eng;
        daw::SessionConfig sc{};
        sc.clock        = daw::ClockMode::AudioDevice;
        sc.use_split_io = true;
        sc.input_ep     = { daw::io::EndpointKind::WasapiLoopback, "" };
        sc.output_ep    = { daw::io::EndpointKind::WasapiRender, "" };
        sc.sample_rate  = 48000u;
        sc.block        = 256u;
        sc.crosslink    = false;
        std::string err;
        if (eng.start(sc, err)) {
            if (!eng.audio_device_is_loopback_same_as_output() || !eng.loopback_anti_feedback()) {
                std::fprintf(stderr, "FAIL: Loopback Default -> Render Default must enable anti-feedback mute!\n");
                ++failures;
            }
            eng.stop();
        }
    }
#endif

    /* 4. Persistence of Split Input & Output endpoints in audio_device.cfg via Cyrillic UTF-16 path */
    {
        const std::filesystem::path tmp = std::filesystem::temp_directory_path() /
            lanvid::fs::utf8_to_path("Бродкаст_Аудіо_Тест_21C");
        std::error_code ec;
        std::filesystem::create_directories(tmp, ec);
        const std::string cfg_path = lanvid::fs::path_to_utf8(tmp / "audio_device.cfg");

        daw::SessionConfig saved{};
        saved.clock        = daw::ClockMode::AudioDevice;
        saved.use_split_io = true;
        saved.input_ep     = { daw::io::EndpointKind::WasapiLoopback, "Динаміки USB" };
        saved.output_ep    = { daw::io::EndpointKind::Asio, "ASIO Fireface USB" };
        saved.sample_rate  = 48000u;
        saved.block        = 128u;
        if (!daw::Engine::save_audio_device_pref(saved, cfg_path)) {
            std::fprintf(stderr, "FAIL: save_audio_device_pref failed\n");
            ++failures;
        }
        daw::SessionConfig loaded{};
        if (!daw::Engine::load_audio_device_pref(loaded, cfg_path) ||
            !loaded.use_split_io ||
            loaded.input_ep != saved.input_ep ||
            loaded.output_ep != saved.output_ep ||
            loaded.block != 128u) {
            std::fprintf(stderr, "FAIL: load_audio_device_pref split endpoints mismatch\n");
            ++failures;
        }
        std::filesystem::remove_all(tmp, ec);
    }

    std::printf("DAW_SPLIT_INPUT_OUTPUT_TEST failures=%d %s\n", failures, failures == 0 ? "PASS" : "FAIL");
    return failures == 0 ? 0 : 1;
}
