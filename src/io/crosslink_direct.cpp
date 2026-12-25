#include "crosslink_direct.hpp"

#include "core/daw_core.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#else
#include <csignal>
#include <fcntl.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

namespace daw::io {

using namespace crosslink;

bool CrossLinkDirect::open(const std::string &slot_name) {
    close();
    if (!map_.open_slot(slot_name.c_str(), true)) return false;
    slot_ = slot_name;
    ClShmHeader *h = map_.header();
    h->driver_channels.store(CL_SHM_MAX_CH, std::memory_order_release);
    /* the DAW owns the rx read side: start at the producer's position (nothing stale) */
    h->rx.read_pos.store(h->rx.write_pos.load(std::memory_order_acquire), std::memory_order_release);
    sample_time_ = 0u;
    frames_.store(0u);
    return true;
}

void CrossLinkDirect::close() {
    if (map_.is_open()) {
        ClShmHeader *h = map_.header();
        h->driver_io_running.fetch_and(~1u, std::memory_order_acq_rel);
        daw_mask_clear(*h);
        map_.close();
    }
    slot_.clear();
}

void CrossLinkDirect::read_inputs(int32_t *const *in256, uint32_t n) {
    if (!map_.is_open()) return;
    ClShmHeader *h = map_.header();
    const bool alive = crosslink::engine_alive(*h, mono_ns());
    if (alive && !engine_was_alive_) {
        /* an engine (re)appeared: skip what it queued before we were listening */
        h->rx.read_pos.store(h->rx.write_pos.load(std::memory_order_acquire), std::memory_order_release);
    }
    engine_was_alive_ = alive;
    /* the engine announces its directions in telem_flags: a TX-only engine never fills rx, an RX-only one never drains tx */
    const uint32_t fl = alive ? h->telem_flags.load(std::memory_order_relaxed) : 0u;
    engine_tx_ = (fl & CL_TELEM_TX) != 0u;
    if (alive && (fl & CL_TELEM_RX) != 0u) {
        const uint32_t got = ring_read(h, h->rx, CL_SHM_MAX_CH, n, [in256](uint32_t c) -> int32_t * { return in256[c]; });
        /* a DAW-side underrun is a short read while the engine reports a live stream (LIVE / FEC / PLC / LINK_GAP) */
        const uint32_t es = h->engine_state.load(std::memory_order_relaxed);
        if (got < n && es >= CL_LINK_LIVE_L0_EXACT && es <= CL_LINK_GAP) rx_underruns_.fetch_add(1u, std::memory_order_relaxed);
    }
    else
        for (uint32_t c = 0u; c < CL_SHM_MAX_CH; ++c) std::memset(in256[c], 0, static_cast<size_t>(n) * sizeof(int32_t));
}

void CrossLinkDirect::write_outputs(const int32_t *const *out256, uint32_t n, int64_t block_time_ns, uint32_t sample_rate) {
    if (!map_.is_open()) return;
    ClShmHeader *h = map_.header();
    if (engine_was_alive_ && engine_tx_) ring_write(h, h->tx, CL_SHM_MAX_CH, n, [out256](uint32_t c) -> const int32_t * { return out256[c]; });
    h->driver_heartbeat.fetch_add(1u, std::memory_order_relaxed);
    h->driver_heartbeat_ns.store(mono_ns(), std::memory_order_release);
    h->driver_io_cycles.fetch_add(1u, std::memory_order_relaxed);
    h->driver_io_frames.store(n, std::memory_order_relaxed);
    h->driver_io_running.fetch_or(1u, std::memory_order_acq_rel);
    clock_publish(h->clock, sample_time_, block_time_ns, static_cast<int64_t>(4294967296.0 * 1e9 / (sample_rate != 0u ? sample_rate : 48000u)));
    sample_time_ += n;
    frames_.fetch_add(n, std::memory_order_relaxed);
}

void CrossLinkDirect::idle() {
    if (map_.is_open()) map_.header()->driver_io_running.fetch_and(~1u, std::memory_order_acq_rel);
}

bool CrossLinkDirect::engine_alive() const { return map_.is_open() && crosslink::engine_alive(*map_.header(), mono_ns()); }
uint32_t CrossLinkDirect::engine_rate() const { return engine_alive() ? map_.header()->sample_rate.load(std::memory_order_acquire) : 0u; }

bool CrossLinkDirect::telemetry(LinkTelemetry &t) const {
    if (!map_.is_open()) { t = LinkTelemetry{}; return false; }
    return telemetry_read(*map_.header(), mono_ns(), t);
}

void CrossLinkDirect::publish_mask(const uint64_t mask[4]) {
    if (map_.is_open()) daw_mask_publish(*map_.header(), mask);
}

uint64_t CrossLinkDirect::rx_underruns() const { return rx_underruns_.load(std::memory_order_relaxed); }
uint64_t CrossLinkDirect::tx_overruns() const { return map_.is_open() ? map_.header()->tx.overruns.load() : 0u; }

/* ---------------------------------------------------------------------------------------------------- */

namespace {
bool file_exists(const std::string &p) {
#if defined(_WIN32)
    const DWORD a = GetFileAttributesA(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) == 0u;
#else
    struct stat st {};
    return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
#endif
}
std::string exe_dir() {
#if defined(_WIN32)
    char b[MAX_PATH];
    const DWORD n = GetModuleFileNameA(nullptr, b, MAX_PATH);
    std::string s(b, n);
#elif defined(__APPLE__)
    std::string s;
    char b[4096];
    uint32_t sz = sizeof(b);
    if (_NSGetExecutablePath(b, &sz) == 0) s = b;
#else
    std::string s;
    char b[4096];
    const ssize_t n = readlink("/proc/self/exe", b, sizeof(b) - 1u);
    if (n > 0) {
        b[n] = '\0';
        s = b;
    }
#endif
    const size_t k = s.find_last_of("/\\");
    return k == std::string::npos ? std::string(".") : s.substr(0, k);
}
} /* namespace */

std::string NodeLauncher::find_node() {
    if (const char *e = std::getenv("CROSSLINK_NODE")) if (file_exists(e)) return e;
#if defined(_WIN32)
    const char *name = "crosslink_node.exe";
#else
    const char *name = "crosslink_node";
#endif
    const std::string d = exe_dir();
    const std::vector<std::string> cand = { d + "/" + name, d + "/../CrossLink/" + name, d + "/../../CrossLink/build-mac/" + name,
                                            d + "/../../../CrossLink/build-mac/" + name, d + "/../../CrossLink/build-win/" + name };
    for (const auto &c : cand) if (file_exists(c)) return c;
    return std::string();
}

#if defined(_WIN32)
bool NodeLauncher::start(const std::string &exe, const std::string &args, std::string &err, const std::string &log_path) {
    stop();
    std::string cmd = "\"" + exe + "\" " + args;
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    HANDLE log = INVALID_HANDLE_VALUE;
    if (!log_path.empty()) {
        SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
        log = CreateFileA(log_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (log != INVALID_HANDLE_VALUE) {
            si.dwFlags = STARTF_USESTDHANDLES;
            si.hStdOutput = log;
            si.hStdError = log;
            si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        }
    }
    const BOOL ok = CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, log != INVALID_HANDLE_VALUE ? TRUE : FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
    if (!ok) {
        err = "CreateProcess failed (" + std::to_string(GetLastError()) + ")";
        return false;
    }
    CloseHandle(pi.hThread);
    proc_ = pi.hProcess;
    return true;
}
void NodeLauncher::stop() {
    if (proc_ == nullptr) return;
    TerminateProcess(static_cast<HANDLE>(proc_), 0);
    WaitForSingleObject(static_cast<HANDLE>(proc_), 3000);
    CloseHandle(static_cast<HANDLE>(proc_));
    proc_ = nullptr;
}
bool NodeLauncher::running() const { return proc_ != nullptr && WaitForSingleObject(static_cast<HANDLE>(proc_), 0) == WAIT_TIMEOUT; }
bool NodeLauncher::open_studio(std::string &err) {
    const std::string d = exe_dir();
    for (const std::string &c : { d + "/CrossLinkStudio.exe", d + "/../../CrossLink/build-win/CrossLinkStudio.exe" })
        if (file_exists(c)) {
            if (reinterpret_cast<INT_PTR>(ShellExecuteA(nullptr, "open", c.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32) return true;
        }
    err = "CrossLinkStudio.exe not found next to the DAW";
    return false;
}
#else
bool NodeLauncher::start(const std::string &exe, const std::string &args, std::string &err, const std::string &log_path) {
    stop();
    std::vector<std::string> parts;
    size_t i = 0;
    while (i < args.size()) {
        while (i < args.size() && args[i] == ' ') ++i;
        size_t j = i;
        while (j < args.size() && args[j] != ' ') ++j;
        if (j > i) parts.push_back(args.substr(i, j - i));
        i = j;
    }
    std::vector<char *> argv;
    argv.push_back(const_cast<char *>(exe.c_str()));
    for (auto &p : parts) argv.push_back(p.data());
    argv.push_back(nullptr);
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    if (log_path.empty()) posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
    else {
        posix_spawn_file_actions_addopen(&fa, 1, log_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        posix_spawn_file_actions_adddup2(&fa, 1, 2);
    }
    pid_t pid = 0;
    const int rc = posix_spawn(&pid, exe.c_str(), &fa, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&fa);
    if (rc != 0) { err = "posix_spawn failed (" + std::to_string(rc) + ")"; return false; }
    pid_ = pid;
    return true;
}
void NodeLauncher::stop() {
    if (pid_ <= 0) return;
    kill(pid_, SIGTERM);
    int st = 0;
    for (int k = 0; k < 300; ++k) {
        if (waitpid(pid_, &st, WNOHANG) == pid_) { pid_ = 0; return; }
        usleep(10000);
    }
    kill(pid_, SIGKILL);
    waitpid(pid_, &st, 0);
    pid_ = 0;
}
bool NodeLauncher::running() const {
    if (pid_ <= 0) return false;
    int st = 0;
    return waitpid(pid_, &st, WNOHANG) == 0;
}
bool NodeLauncher::open_studio(std::string &err) {
    const std::string d = exe_dir();
    for (const std::string &c : { std::string("/Applications/CrossLink Studio.app"), d + "/../../../../CrossLink/build-mac/CrossLink Studio.app",
                                  d + "/../../CrossLink/build-mac/CrossLink Studio.app" }) {
        struct stat st {};
        if (stat(c.c_str(), &st) == 0) {
            pid_t pid = 0;
            const char *argv[] = { "/usr/bin/open", c.c_str(), nullptr };
            if (posix_spawn(&pid, "/usr/bin/open", nullptr, nullptr, const_cast<char *const *>(argv), environ) == 0) {
                int s = 0;
                waitpid(pid, &s, 0);
                return true;
            }
        }
    }
    err = "CrossLink Studio.app not found";
    return false;
}
#endif

} /* namespace daw::io */
