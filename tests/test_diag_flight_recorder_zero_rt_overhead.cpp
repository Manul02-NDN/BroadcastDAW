/*
 * Unit Test & Benchmark: Sovereign Diagnostics Flight Recorder
 * Copyright (c) 2026 LanVid Project Contributors
 * SPDX-License-Identifier: MIT
 */

#include "lanvid/lv_diag_flight_recorder.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <new>
#include <sstream>
#include <string>

namespace {

std::atomic<bool>     g_track_alloc{false};
std::atomic<uint64_t> g_rt_alloc_count{0};

} // namespace

void* operator new(std::size_t sz) {
    if (g_track_alloc.load(std::memory_order_relaxed)) {
        g_rt_alloc_count.fetch_add(1, std::memory_order_relaxed);
    }
    void* p = std::malloc(sz == 0 ? 1 : sz);
    if (!p) throw std::bad_alloc();
    return p;
}

void* operator new(std::size_t sz, std::align_val_t al) {
    if (g_track_alloc.load(std::memory_order_relaxed)) {
        g_rt_alloc_count.fetch_add(1, std::memory_order_relaxed);
    }
    std::size_t a = static_cast<std::size_t>(al);
    if (a < sizeof(void*)) a = sizeof(void*);
    std::size_t padded = ((sz + a - 1) / a) * a;
    if (padded == 0) padded = a;
#if defined(_MSC_VER)
    void* p = _aligned_malloc(padded, a);
#else
    void* p = std::aligned_alloc(a, padded);
#endif
    if (!p) throw std::bad_alloc();
    return p;
}

void operator delete(void* p) noexcept {
    std::free(p);
}

void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}

void operator delete(void* p, std::align_val_t) noexcept {
#if defined(_MSC_VER)
    _aligned_free(p);
#else
    std::free(p);
#endif
}

void operator delete(void* p, std::size_t, std::align_val_t) noexcept {
#if defined(_MSC_VER)
    _aligned_free(p);
#else
    std::free(p);
#endif
}

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #cond << "\n"; \
            std::exit(1);                                                                \
        }                                                                                \
    } while (0)

static std::string read_entire_file(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

int main() {
    namespace fs = std::filesystem;

    /* 1. Binary Layout Static & Runtime Assertions */
    static_assert(sizeof(LvDiagRecord) == 32, "LvDiagRecord must be 32 bytes");
    static_assert(sizeof(LvDiagCounters) == 4096, "LvDiagCounters must be 4096 bytes");
    static_assert(sizeof(LvDiagMmapHeader) == 4096, "LvDiagMmapHeader must be 4096 bytes");
    static_assert(sizeof(LvDiagMmapFile) == 270336, "LvDiagMmapFile must be 264 KiB");
    CHECK(sizeof(LvDiagRecord) == 32);
    CHECK(sizeof(LvDiagCounters) == 4096);
    CHECK(sizeof(LvDiagMmapFile) == 270336);

    const fs::path temp_root = fs::temp_directory_path() /
                               ("lv_diag_test_" + std::to_string(lv_diag_get_pid()));
    std::error_code ec;
    fs::remove_all(temp_root, ec);
    fs::create_directories(temp_root, ec);

    const fs::path policy_path = temp_root / "diagnostics_policy.ini";
    const fs::path ring_dir    = temp_root / "rings";

    /* 2. Policy enabled=0 -> ZERO ring files / ZERO disk writes + disabled hot-path benchmark */
    CHECK(lv_diag_write_policy(policy_path.string().c_str(), 0, 1) == 1);
    CHECK(lv_diag_init_with_paths("BroadcastDAW", "5.3.0",
                                  policy_path.string().c_str(),
                                  ring_dir.string().c_str()) == 0);
    CHECK(lv_diag_is_enabled_fast() == 0);
    CHECK(!fs::exists(ring_dir));

    constexpr uint64_t kIters = 100000ULL;

    g_rt_alloc_count.store(0, std::memory_order_relaxed);
    g_track_alloc.store(true, std::memory_order_release);
    const auto t0_dis = std::chrono::steady_clock::now();
    for (uint64_t i = 0; i < kIters; ++i) {
        LV_DIAG_RECORD_AT(1000ULL + i, 1u, LV_DIAG_DOM_AUDIO_RT, LV_DIAG_EVT_XRUN, static_cast<int64_t>(i), 0);
        LV_DIAG_COUNTER_INC(LV_DIAG_CTR_AUDIO_FRAMES);
    }
    const auto t1_dis = std::chrono::steady_clock::now();
    g_track_alloc.store(false, std::memory_order_release);
    const uint64_t alloc_dis = g_rt_alloc_count.load(std::memory_order_relaxed);
    const double ns_per_evt_disabled =
        static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(t1_dis - t0_dis).count()) /
        static_cast<double>(kIters);

    CHECK(alloc_dis == 0ULL);
    CHECK(!fs::exists(ring_dir)); /* Still zero files created! */

    /* 3. Live enable via lv_diag_set_policy_enabled(1) + enabled hot-path benchmark (rt_alloc == 0) */
    CHECK(lv_diag_set_policy_enabled(1) == 1);
    CHECK(lv_diag_is_enabled_fast() == 1);
    CHECK(fs::exists(ring_dir));

    /* Verify ring file exists and is exact 270,336 bytes */
    int ring_count = 0;
    for (const auto& entry : fs::directory_iterator(ring_dir)) {
        if (entry.path().extension() == ".lvring") {
            ++ring_count;
            CHECK(entry.file_size() == LV_DIAG_FILE_BYTES);
        }
    }
    CHECK(ring_count == 1);

    /* Install crash handler (smoke check) */
    lv_diag_install_crash_handler();

    g_rt_alloc_count.store(0, std::memory_order_relaxed);
    g_track_alloc.store(true, std::memory_order_release);
    const auto t0_en = std::chrono::steady_clock::now();
    for (uint64_t i = 0; i < kIters; ++i) {
        LV_DIAG_RECORD_AT(5000000ULL + i, 7u, LV_DIAG_DOM_AUDIO_RT, LV_DIAG_EVT_XRUN, static_cast<int64_t>(i), 42);
        LV_DIAG_COUNTER_INC(LV_DIAG_CTR_AUDIO_FRAMES);
    }
    const auto t1_en = std::chrono::steady_clock::now();
    g_track_alloc.store(false, std::memory_order_release);
    const uint64_t alloc_en = g_rt_alloc_count.load(std::memory_order_relaxed);
    const double ns_per_evt_enabled =
        static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(t1_en - t0_en).count()) /
        static_cast<double>(kIters);

    CHECK(alloc_en == 0ULL);
    CHECK(lv_diag_state()->mmap_file != nullptr);
    CHECK(lv_diag_state()->mmap_file->header.write_seq == kIters);
    CHECK(lv_diag_state()->mmap_file->counters.values[LV_DIAG_CTR_AUDIO_FRAMES] == kIters);

    /* 4. UI-Freeze Detector (> 250 ms simulated stall) */
    const uint64_t hb_t0 = 1000000000ULL;
    lv_diag_ui_heartbeat_at(hb_t0);
    CHECK(lv_diag_check_ui_freeze_at(hb_t0 + 100000000ULL) == 0); /* 100 ms -> no freeze */
    CHECK(lv_diag_check_ui_freeze_at(hb_t0 + 260000000ULL) == 1); /* 260 ms -> freeze detected! */
    CHECK(lv_diag_check_ui_freeze_at(hb_t0 + 300000000ULL) == 0); /* Same stall -> reported once */
    CHECK(lv_diag_state()->mmap_file->header.ui_freeze_count == 1ULL);
    CHECK(lv_diag_state()->mmap_file->counters.values[LV_DIAG_CTR_UI_FREEZES] == 1ULL);

    /* 5. Privacy Sanitizer & .lvdiag JSON Export */
    const std::string dirty_extra =
        "file=C:\\Users\\Alice\\secret.wav "
        "src=C:/dev/LanVid/BroadcastDAW "
        "lan1=192." "168.1.55 lan2=10.0.0.12 lan3=172.16.4.9 "
        "auth=Bearer eyJhbGciOiJIUzI1NiJ9.payload.sig "
        "token=mySecretTok123 password=hunter2";

    const fs::path report_path = temp_root / "export" / "diag_report.lvdiag";
    CHECK(lv_diag_export_report(report_path.string().c_str(), dirty_extra.c_str()) == 1);
    const std::string json = read_entire_file(report_path);

    CHECK(json.find("Alice") == std::string::npos);
    CHECK(json.find("192." "168.1.55") == std::string::npos);
    CHECK(json.find("10.0.0.12") == std::string::npos);
    CHECK(json.find("172.16.4.9") == std::string::npos);
    CHECK(json.find("eyJhbGci") == std::string::npos);
    CHECK(json.find("mySecretTok123") == std::string::npos);
    CHECK(json.find("hunter2") == std::string::npos);
    CHECK(json.find("<USER_HOME>") != std::string::npos);
    CHECK(json.find("<DEV_ROOT>/") != std::string::npos);
    CHECK(json.find("192.168.x.REDACTED") != std::string::npos);
    CHECK(json.find("10.x.REDACTED") != std::string::npos);
    CHECK(json.find("172.x.REDACTED") != std::string::npos);
    CHECK(json.find("Bearer <REDACTED>") != std::string::npos);
    CHECK(json.find("token=<REDACTED>") != std::string::npos);
    CHECK(json.find("password=<REDACTED>") != std::string::npos);

    /* 6. Disk-Quota Rotator (<= 8 MiB) */
    const fs::path rot_dir = temp_root / "rot_test";
    fs::create_directories(rot_dir, ec);
    const std::string chunk(1024u * 1024u, 'Z'); /* 1 MiB */
    for (int i = 0; i < 10; ++i) {
        const fs::path f = rot_dir / ("old_" + std::to_string(i) + ".lvdiag.old");
        std::ofstream ofs(f, std::ios::binary);
        ofs.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
    }
    const uint64_t remaining = lv_diag_prune_storage_dir(rot_dir.string().c_str(),
                                                         LV_DIAG_DEFAULT_QUOTA_B,
                                                         nullptr);
    CHECK(remaining <= LV_DIAG_DEFAULT_QUOTA_B);

    /* 7. Clean shutdown & temp directory cleanup */
    lv_diag_shutdown();
    CHECK(lv_diag_is_enabled_fast() == 0);
    fs::remove_all(temp_root, ec);

    std::cout << "[PASS] test_diag_flight_recorder_zero_rt_overhead\n"
              << "  sizeof(LvDiagRecord)   = " << sizeof(LvDiagRecord) << " B\n"
              << "  sizeof(LvDiagCounters) = " << sizeof(LvDiagCounters) << " B\n"
              << "  sizeof(LvDiagMmapFile) = " << sizeof(LvDiagMmapFile) << " B\n"
              << "  rt_alloc (disabled)    = " << alloc_dis << "\n"
              << "  rt_alloc (enabled)     = " << alloc_en << "\n"
              << "  hot-path (disabled)    = " << ns_per_evt_disabled << " ns/event\n"
              << "  hot-path (enabled)     = " << ns_per_evt_enabled << " ns/event\n"
              << "  policy enabled=0 files = 0 (verified)\n"
              << "  privacy sanitizer      = 0 leaks (verified)\n"
              << "  ui-freeze (>250ms)     = 1 stall detected (verified)\n"
              << "  quota rotator (<=8MiB) = " << remaining << " B remaining (verified)\n";
    return 0;
}
