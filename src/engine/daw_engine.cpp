#include "daw_engine.hpp"

#include "disk/wav.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdio>
#else
#include <dirent.h>
#include <sys/resource.h>
#include <sys/stat.h>
#endif

namespace daw {

namespace {
/* Disk headroom per track (48 kHz): playback prefetch 1.37 s, recording 2.73 s. Measured on a nearly full DRAM-less
 * NVMe system drive: whole-device write stalls of 1.3 - 2.1 s while 256 files grow; the rings ride through them.
 * Memory: 256 x (65536 + 131072) x 4 B = 192 MiB. */
constexpr uint32_t kRingFrames = 65536u;
constexpr uint32_t kRecRingFrames = 131072u;
constexpr uint32_t kDiskChunk = 8192u;

std::vector<std::string> wav_files(const std::string &dir) {
    std::vector<std::string> v;
#if defined(_WIN32)
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "\\*.wav").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do { if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0u) v.push_back(fd.cFileName); } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#else
    if (DIR *d = opendir(dir.c_str())) {
        while (dirent *e = readdir(d)) {
            const std::string n = e->d_name;
            if (n.size() > 4 && (n.compare(n.size() - 4, 4, ".wav") == 0 || n.compare(n.size() - 4, 4, ".WAV") == 0)) v.push_back(n);
        }
        closedir(d);
    }
#endif
    std::sort(v.begin(), v.end());
    return v;
}

/* enough file handles for 256 readers + 256 writers (+ a second engine in tests) */
void raise_file_limit() {
#if defined(_WIN32)
    (void)_setmaxstdio(4096);
#else
    struct rlimit rl {};
    if (getrlimit(RLIMIT_NOFILE, &rl) == 0) {
        const rlim_t want = std::min<rlim_t>(rl.rlim_max, 8192);
        if (rl.rlim_cur < want) { rl.rlim_cur = want; (void)setrlimit(RLIMIT_NOFILE, &rl); }
    }
#endif
}
} /* namespace */

const char *link_state_label(uint32_t s) {
    switch (s) {
    case CL_LINK_IDLE: return "IDLE";
    case CL_LINK_STARTING: return "STARTING";
    case CL_LINK_WAITING: return "WAITING FOR STREAM";
    case CL_LINK_CALIBRATING: return "CALIBRATING";
    case CL_LINK_LIVE_L0_EXACT: return "LIVE L0 BIT-EXACT";
    case CL_LINK_LIVE: return "LIVE";
    case CL_LINK_FEC_HEALING: return "FEC HEALING";
    case CL_LINK_CONCEALING: return "CONCEALING (PLC)";
    case CL_LINK_GAP: return "LINK_GAP";
    case CL_LINK_ERROR: return "ERROR";
    default: return "OFFLINE";
    }
}

Engine::Engine() {
    raise_file_limit();
    for (auto &t : tracks_) t = std::make_unique<Track>();
    reset_tracks();
}

Engine::~Engine() {
    stop();
    stop_node();
}

SessionConfig Engine::config() const {
    std::lock_guard<std::mutex> g(cfg_m_);
    return cfg_;
}

void Engine::set_record_dir(const std::string &dir) {
    std::lock_guard<std::mutex> g(cfg_m_);
    cfg_.rec_dir = dir;
    touch();
}

void Engine::set_rec_bits(uint16_t bits) {
    std::lock_guard<std::mutex> g(cfg_m_);
    cfg_.rec_bits = bits == 32u ? 32u : 24u;
    touch();
}

void Engine::reset_tracks() {
    for (uint32_t i = 0; i < kMaxTracks; ++i) {
        Track &t = *tracks_[i];
        t.p.reset();
        t.in_kind = static_cast<uint8_t>(InKind::None);
        t.in_ch = 0u;
        t.out_kind = static_cast<uint8_t>(OutKind::Master);
        t.out_ch = 0u;
        t.arm = false;
    }
    update_routing();
    touch();
}

void Engine::set_input(uint32_t t, InKind k, uint16_t ch) {
    if (t >= kMaxTracks) return;
    tracks_[t]->in_kind.store(static_cast<uint8_t>(k));
    tracks_[t]->in_ch.store(static_cast<uint16_t>(std::min<uint32_t>(ch, kMaxIo - 1u)));
    update_routing();
    touch();
}

void Engine::set_output(uint32_t t, OutKind k, uint16_t ch) {
    if (t >= kMaxTracks) return;
    tracks_[t]->out_kind.store(static_cast<uint8_t>(k));
    tracks_[t]->out_ch.store(static_cast<uint16_t>(std::min<uint32_t>(ch, kMaxIo - 1u)));
    update_routing();
    touch();
}

void Engine::patch_cl_inputs(uint32_t n) {
    n = std::min(n, kMaxTracks);
    for (uint32_t i = 0; i < n; ++i) {
        tracks_[i]->in_kind = static_cast<uint8_t>(InKind::CrossLink);
        tracks_[i]->in_ch = static_cast<uint16_t>(i);
        tracks_[i]->arm = true;
    }
    update_routing();
    touch();
}

void Engine::patch_cl_outputs(uint32_t n) {
    n = std::min(n, kMaxTracks);
    for (uint32_t i = 0; i < n; ++i) {
        tracks_[i]->out_kind = static_cast<uint8_t>(OutKind::CrossLink);
        tracks_[i]->out_ch = static_cast<uint16_t>(i);
    }
    update_routing();
    touch();
}

void Engine::patch_hw_inputs(uint32_t n) {
    n = std::min(n, kMaxTracks);
    for (uint32_t i = 0; i < n; ++i) {
        tracks_[i]->in_kind = static_cast<uint8_t>(InKind::Hw);
        tracks_[i]->in_ch = static_cast<uint16_t>(i);
    }
    update_routing();
    touch();
}

std::array<uint64_t, 4> Engine::active_cl_mask() const {
    std::array<uint64_t, 4> m{};
    for (uint32_t i = 0; i < kMaxTracks; ++i) {
        const Track &t = *tracks_[i];
        if (t.out_kind.load() != static_cast<uint8_t>(OutKind::CrossLink) || t.p.mute.load()) continue;
        const bool has_source = t.in_kind.load() != static_cast<uint8_t>(InKind::None) || t.has_clip.load();
        if (!has_source) continue;
        const uint32_t c = t.out_ch.load();
        m[c >> 6u] |= 1ull << (c & 63u);
    }
    return m;
}

void Engine::update_routing() {
    mask_ = active_cl_mask();
    if (cl_.is_open()) cl_.publish_mask(mask_.data());
}

/* ------------------------------------------------------------------------------------------------ */

bool Engine::start(const SessionConfig &cfg_in, std::string &err) {
    stop();
    SessionConfig c = cfg_in;
    if (c.sample_rate != 48000u && c.sample_rate != 96000u) { err = "sample rate must be 48000 or 96000"; return false; }
    c.block = std::clamp<uint32_t>(c.block, 16u, kMaxBlock);
    c.rec_bits = c.rec_bits == 32u ? 32u : 24u;
    {
        std::lock_guard<std::mutex> g(cfg_m_);
        cfg_ = c;
    }
    /* memory for the audio thread */
    cl_in_.assign(static_cast<size_t>(kMaxIo) * kMaxBlock, 0);
    cl_out_.assign(static_cast<size_t>(kMaxIo) * kMaxBlock, 0);
    cl_out_f_.assign(static_cast<size_t>(kMaxIo) * kMaxBlock, 0.0f);
    hw_out_i_.assign(static_cast<size_t>(kMaxIo) * kMaxBlock, 0);
    hw_out_f_.assign(static_cast<size_t>(kMaxIo) * kMaxBlock, 0.0f);
    src_.assign(kMaxBlock, 0);
    x_.assign(kMaxBlock, 0.0f);
    mst_l_.assign(kMaxBlock, 0.0f);
    mst_r_.assign(kMaxBlock, 0.0f);
    cl_out_kind_.assign(kMaxIo, 0u);
    hw_out_kind_.assign(kMaxIo, 0u);
    cl_in_ptr_.resize(kMaxIo);
    cl_out_ptr_.resize(kMaxIo);
    for (uint32_t ch = 0; ch < kMaxIo; ++ch) {
        cl_in_ptr_[ch] = cl_in_.data() + static_cast<size_t>(ch) * kMaxBlock;
        cl_out_ptr_[ch] = cl_out_.data() + static_cast<size_t>(ch) * kMaxBlock;
    }
    for (auto &t : tracks_) {
        if (!t->play.ready()) t->play.init(kRingFrames);
        if (!t->rec.ready()) t->rec.init(kRecRingFrames);
        t->play.clear();
        t->rec.clear();
        t->strip.prepare(c.sample_rate);
    }
    master_g_ = db_to_gain(master_db.load());
    rt_rate_ = c.sample_rate;
    state_ = static_cast<uint8_t>(TransportState::Stopped);
    run_state_ = state_.load();
    rt_state_ = state_.load();
    req_ = ReqNone;
    position_ = 0u;
    rt_blocks_ = 0u;
    disk_underruns_ = rec_overruns_ = late_blocks_ = recorded_frames_ = 0u;
    disk_max_ns_ = 0;
    worst_ns_ = 0;
    if (c.crosslink) {
        if (!cl_.open(c.cl_slot)) { err = "CrossLink slot '" + c.cl_slot + "' could not be mapped"; return false; }
        update_routing();
    }
    quit_ = false;
    running_ = true;
    disk_th_ = std::thread([this]() { disk_main(); });
    if (c.clock == ClockMode::Hybrid) {
        io::DeviceConfig d;
        d.name = c.device;
        d.sample_rate = c.sample_rate;
        d.block = c.block;
        std::string e;
        const bool ok = dev_.open(d, [this](const int32_t *const *in, uint32_t ic, int32_t *const *out, uint32_t oc, uint32_t n, int64_t t) { process(in, ic, out, oc, n, t); }, e) &&
                        dev_.start(e);
        if (!ok) {
            err = e;
            stop();
            return false;
        }
    } else if (c.clock == ClockMode::PureEngine) {
        clock_th_ = std::thread([this]() { clock_main(); });
    }
    {
        std::lock_guard<std::mutex> g(proc_m_);
        proc_prev_ = proc_sample();
    }
    touch();
    return true;
}

void Engine::stop() {
    if (!running_.load() && !disk_th_.joinable() && !clock_th_.joinable()) return;
    /* the transport stops first so the disk thread closes every recording cleanly */
    if (state_.load() != static_cast<uint8_t>(TransportState::Stopped)) {
        stop_transport();
        for (int i = 0; i < 300 && state_.load() != static_cast<uint8_t>(TransportState::Stopped); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    quit_ = true;
    if (clock_th_.joinable()) clock_th_.join();
    dev_.stop();
    dev_.close();
    if (disk_th_.joinable()) disk_th_.join();
    cl_.idle();
    cl_.close();
    running_ = false;
    touch();
}

/* --------------------------------- transport ---------------------------------------------------- */

bool Engine::play() {
    if (!running()) return false;
    req_.store(ReqPlay, std::memory_order_release);
    touch();
    return true;
}

bool Engine::record() {
    if (!running()) return false;
    if (config().rec_dir.empty()) return false;
    req_.store(ReqRecord, std::memory_order_release);
    touch();
    return true;
}

void Engine::stop_transport() {
    req_.store(ReqStop, std::memory_order_release);
    touch();
}

void Engine::locate(uint64_t s) {
    req_pos_.store(s);
    req_.store(ReqLocate, std::memory_order_release);
    if (!running()) position_.store(s);
    touch();
}

int Engine::load_clips(const std::string &dir, std::string &err) {
    if (transport() != TransportState::Stopped) { err = "stop the transport first"; return -1; }
    const std::vector<std::string> files = wav_files(dir);
    if (files.empty()) { err = "no .wav files in " + dir; return 0; }
    const uint32_t rate = config().sample_rate;
    int loaded = 0, refused = 0;
    std::lock_guard<std::mutex> g(files_m_);
    for (auto &t : tracks_) { t->clip_path.clear(); t->has_clip = false; }
    /* track_NNN.wav goes to track NNN; other names fill tracks in name order */
    uint32_t next = 0u;
    for (const std::string &f : files) {
        uint32_t idx = kMaxTracks;
        unsigned v = 0;
        if (std::sscanf(f.c_str(), "track_%3u.wav", &v) == 1 && v >= 1u && v <= kMaxTracks) idx = v - 1u;
        else {
            while (next < kMaxTracks && tracks_[next]->has_clip.load()) ++next;
            idx = next;
        }
        if (idx >= kMaxTracks) break;
        const std::string path = dir + "/" + f;
        disk::WavReader r;
        if (!r.open(path) || r.sample_rate() != rate) { ++refused; continue; }
        tracks_[idx]->clip_path = path;
        tracks_[idx]->has_clip = true;
        ++loaded;
    }
    if (refused > 0) err = std::to_string(refused) + " file(s) not readable or not at " + std::to_string(rate) + " Hz";
    update_routing();
    touch();
    return loaded;
}

void Engine::clear_clips() {
    if (transport() != TransportState::Stopped) return;
    std::lock_guard<std::mutex> g(files_m_);
    for (auto &t : tracks_) { t->clip_path.clear(); t->has_clip = false; }
    update_routing();
    touch();
}

std::string Engine::clip_name(uint32_t t) const {
    if (t >= kMaxTracks) return std::string();
    std::lock_guard<std::mutex> g(files_m_);
    const std::string &p = tracks_[t]->clip_path;
    const size_t k = p.find_last_of("/\\");
    return k == std::string::npos ? p : p.substr(k + 1u);
}

void Engine::wait_rt_state(uint8_t s) {
    /* the audio thread acknowledges every state at the end of a block; without one running there is nothing to wait for */
    const uint64_t b0 = rt_blocks_.load();
    for (int i = 0; i < 2000 && rt_state_.load(std::memory_order_acquire) != s; ++i) {
        if (i > 200 && rt_blocks_.load() == b0) break;
        std::this_thread::sleep_for(std::chrono::microseconds(500));
    }
}

void Engine::disk_main() {
    std::vector<int32_t> buf(kDiskChunk);
    std::vector<std::unique_ptr<disk::WavReader>> readers(kMaxTracks);
    std::vector<std::unique_ptr<disk::WavWriter>> writers(kMaxTracks);
    auto close_writers = [&]() {
        /* drain what the audio thread queued, then close */
        for (uint32_t i = 0; i < kMaxTracks; ++i) {
            if (!writers[i]) continue;
            Track &t = *tracks_[i];
            for (;;) {
                const uint32_t k = static_cast<uint32_t>(std::min<uint64_t>(t.rec.available(), kDiskChunk));
                if (k == 0u) break;
                t.rec.read(buf.data(), k);
                writers[i]->write(buf.data(), k);
            }
            writers[i]->close();
            writers[i].reset();
        }
        rec_files_ = 0u;
    };
    auto prepare_play = [&](uint64_t pos) {
        std::lock_guard<std::mutex> g(files_m_);
        for (uint32_t i = 0; i < kMaxTracks; ++i) {
            Track &t = *tracks_[i];
            t.play.clear();
            t.clip_eof = false;
            if (!t.has_clip.load()) { readers[i].reset(); continue; }
            if (!readers[i]) readers[i] = std::make_unique<disk::WavReader>();
            if (!readers[i]->open(t.clip_path)) { readers[i].reset(); t.clip_eof = true; continue; }
            readers[i]->seek(pos);
        }
    };
    auto fill = [&](bool full) {
        bool any = false;
        for (uint32_t i = 0; i < kMaxTracks; ++i) {
            if (!readers[i]) continue;
            Track &t = *tracks_[i];
            while (t.play.space() >= kDiskChunk) {
                const uint32_t k = readers[i]->read(buf.data(), kDiskChunk);
                if (k != 0u) t.play.write(buf.data(), k);
                any = any || k != 0u;
                /* the last frame of the file is queued: the audio thread may drain the ring to empty without an underrun */
                if (k == 0u || readers[i]->remaining() == 0u) { t.clip_eof.store(true, std::memory_order_release); readers[i].reset(); break; }
                if (!full) break;
            }
            if (!readers[i]) continue;
        }
        return any;
    };
    while (!quit_.load(std::memory_order_acquire)) {
        const uint8_t rq = req_.exchange(ReqNone, std::memory_order_acq_rel);
        const uint8_t st = state_.load();
        if (rq == ReqStop || rq == ReqLocate || ((rq == ReqPlay || rq == ReqRecord) && st != static_cast<uint8_t>(TransportState::Stopped))) {
            if (st != static_cast<uint8_t>(TransportState::Stopped)) {
                run_state_.store(static_cast<uint8_t>(TransportState::Stopped), std::memory_order_release);
                wait_rt_state(static_cast<uint8_t>(TransportState::Stopped));
                close_writers();
                state_.store(static_cast<uint8_t>(TransportState::Stopped), std::memory_order_release);
            }
            if (rq == ReqLocate) position_.store(req_pos_.load());
            if (rq == ReqStop || rq == ReqLocate) { touch(); continue; }
        }
        if (rq == ReqPlay || rq == ReqRecord) {
            const uint64_t pos = position_.load();
            prepare_play(pos);
            fill(true);
            if (rq == ReqRecord) {
                const SessionConfig c = config();
                uint32_t opened = 0u;
                for (uint32_t i = 0; i < kMaxTracks; ++i) {
                    Track &t = *tracks_[i];
                    if (!t.arm.load()) continue;
                    t.rec.clear();
                    char nm[64];
                    std::snprintf(nm, sizeof(nm), "/track_%03u.wav", i + 1u);
                    auto w = std::make_unique<disk::WavWriter>();
                    disk::BextInfo b;
                    b.description = "BroadcastDAW track " + std::to_string(i + 1u);
                    b.time_reference = pos;
                    if (w->open(c.rec_dir + nm, c.sample_rate, c.rec_bits, b)) { writers[i] = std::move(w); ++opened; }
                }
                rec_files_ = opened;
                run_state_.store(static_cast<uint8_t>(TransportState::Recording), std::memory_order_release);
                state_.store(static_cast<uint8_t>(TransportState::Recording), std::memory_order_release);
            } else {
                run_state_.store(static_cast<uint8_t>(TransportState::Playing), std::memory_order_release);
                state_.store(static_cast<uint8_t>(TransportState::Playing), std::memory_order_release);
            }
            touch();
            continue;
        }
        bool busy = false;
        const int64_t pass0 = mono_ns();
        if (st != static_cast<uint8_t>(TransportState::Stopped)) {
            busy = fill(false);
            if (st == static_cast<uint8_t>(TransportState::Recording)) {
                uint64_t rec_max = 0u;
                for (uint32_t i = 0; i < kMaxTracks; ++i) {
                    if (!writers[i]) continue;
                    Track &t = *tracks_[i];
                    /* drain everything queued for this track (fewer, larger writes) */
                    for (;;) {
                        const uint32_t k = static_cast<uint32_t>(std::min<uint64_t>(t.rec.available(), kDiskChunk));
                        if (k == 0u) break;
                        t.rec.read(buf.data(), k);
                        writers[i]->write(buf.data(), k);
                        busy = true;
                    }
                    rec_max = std::max(rec_max, writers[i]->frames());
                }
                recorded_frames_.store(rec_max);
            }
        }
        const int64_t pass = mono_ns() - pass0;
        if (pass > disk_max_ns_.load(std::memory_order_relaxed)) disk_max_ns_.store(pass, std::memory_order_relaxed);
        if (!busy) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    run_state_.store(static_cast<uint8_t>(TransportState::Stopped));
    close_writers();
    state_.store(static_cast<uint8_t>(TransportState::Stopped));
}

void Engine::clock_main() {
    const SessionConfig c = config();
    promote_audio_thread(c.block, c.sample_rate);
    enable_ftz();
    const int64_t t0 = mono_ns() + 2000000LL;
    const double period = 1e9 * c.block / c.sample_rate;
    uint64_t k = 0u;
    while (!quit_.load(std::memory_order_acquire)) {
        const int64_t due = t0 + static_cast<int64_t>(static_cast<double>(k) * period);
        precise_wait_until(due);
        const int64_t now = mono_ns();
        if (now - due > static_cast<int64_t>(period)) {
            late_blocks_.fetch_add(1u, std::memory_order_relaxed);
            /* far behind (debugger, sleep): resynchronise instead of bursting */
            if (now - due > static_cast<int64_t>(period * 8.0)) { k = static_cast<uint64_t>(static_cast<double>(now - t0) / period); }
        }
        process(nullptr, 0u, nullptr, 0u, c.block, due);
        ++k;
    }
}

/* ------------------------------------------- real time -------------------------------------------- */

void Engine::process(const int32_t *const *hw_in, uint32_t hw_in_ch, int32_t *const *hw_out, uint32_t hw_out_ch, uint32_t n, int64_t t_ns) {
    AllocProbe::mark_current_thread(true);
    const int64_t a = mono_ns();
    uint32_t done = 0u;
    while (done < n) {
        const uint32_t k = std::min(n - done, kMaxBlock);
        const int32_t *in_off[kMaxIo];
        int32_t *out_off[kMaxIo];
        for (uint32_t c = 0; c < hw_in_ch && c < kMaxIo; ++c) in_off[c] = hw_in[c] + done;
        for (uint32_t c = 0; c < hw_out_ch && c < kMaxIo; ++c) out_off[c] = hw_out[c] + done;
        rt_block(hw_in != nullptr ? in_off : nullptr, std::min(hw_in_ch, kMaxIo), hw_out != nullptr ? out_off : nullptr, std::min(hw_out_ch, kMaxIo), k, t_ns);
        done += k;
    }
    const int64_t dt = mono_ns() - a;
    int64_t w = worst_ns_.load(std::memory_order_relaxed);
    while (dt > w && !worst_ns_.compare_exchange_weak(w, dt, std::memory_order_relaxed)) {}
    AllocProbe::mark_current_thread(false);
}

void Engine::rt_block(const int32_t *const *hw_in, uint32_t hw_in_ch, int32_t *const *hw_out, uint32_t hw_out_ch, uint32_t n, int64_t t_ns) {
    const uint8_t st = run_state_.load(std::memory_order_acquire);
    const bool rolling = st != static_cast<uint8_t>(TransportState::Stopped);
    const bool recording = st == static_cast<uint8_t>(TransportState::Recording);
    const bool cl = cl_.is_open();
    if (cl) cl_.read_inputs(cl_in_ptr_.data(), n);

    std::fill(cl_out_kind_.begin(), cl_out_kind_.end(), uint8_t{0});
    std::fill(hw_out_kind_.begin(), hw_out_kind_.end(), uint8_t{0});
    std::fill_n(mst_l_.data(), n, 0.0f);
    std::fill_n(mst_r_.data(), n, 0.0f);
    bool any_solo = false;
    for (uint32_t i = 0; i < kMaxTracks && !any_solo; ++i) any_solo = tracks_[i]->p.solo.load(std::memory_order_relaxed);

    /* direct-output accumulation: a lone unity source stays integer, anything else mixes in float */
    auto add_int = [n](std::vector<uint8_t> &kind, std::vector<int32_t> &oi, std::vector<float> &of, uint32_t ch, const int32_t *s) {
        int32_t *di = oi.data() + static_cast<size_t>(ch) * kMaxBlock;
        float *df = of.data() + static_cast<size_t>(ch) * kMaxBlock;
        if (kind[ch] == 0u) { std::memcpy(di, s, n * sizeof(int32_t)); kind[ch] = 1u; return; }
        if (kind[ch] == 1u) { for (uint32_t i = 0; i < n; ++i) df[i] = s24_to_f(di[i]); kind[ch] = 2u; }
        for (uint32_t i = 0; i < n; ++i) df[i] += s24_to_f(s[i]);
    };
    auto add_float = [n](std::vector<uint8_t> &kind, std::vector<int32_t> &oi, std::vector<float> &of, uint32_t ch, const float *x) {
        int32_t *di = oi.data() + static_cast<size_t>(ch) * kMaxBlock;
        float *df = of.data() + static_cast<size_t>(ch) * kMaxBlock;
        if (kind[ch] == 0u) { std::memcpy(df, x, n * sizeof(float)); kind[ch] = 2u; return; }
        if (kind[ch] == 1u) { for (uint32_t i = 0; i < n; ++i) df[i] = s24_to_f(di[i]); kind[ch] = 2u; }
        for (uint32_t i = 0; i < n; ++i) df[i] += x[i];
    };

    for (uint32_t ti = 0; ti < kMaxTracks; ++ti) {
        Track &t = *tracks_[ti];
        const auto ik = static_cast<InKind>(t.in_kind.load(std::memory_order_relaxed));
        const bool clip = t.has_clip.load(std::memory_order_relaxed);
        const bool armed = t.arm.load(std::memory_order_relaxed);
        if (ik == InKind::None && !clip) continue;
        int32_t *s = src_.data();
        /* source: the clip while the transport rolls (armed tracks record their input instead), else the input */
        if (clip && rolling && !armed) {
            const uint32_t got = t.play.read(s, n);
            if (got < n && !t.clip_eof.load(std::memory_order_acquire)) disk_underruns_.fetch_add(1u, std::memory_order_relaxed);
        } else if (ik == InKind::Hw) {
            const uint32_t ch = t.in_ch.load(std::memory_order_relaxed);
            if (hw_in != nullptr && ch < hw_in_ch) std::memcpy(s, hw_in[ch], n * sizeof(int32_t));
            else std::memset(s, 0, n * sizeof(int32_t));
        } else if (ik == InKind::CrossLink && cl) {
            std::memcpy(s, cl_in_ptr_[t.in_ch.load(std::memory_order_relaxed)], n * sizeof(int32_t));
        } else {
            std::memset(s, 0, n * sizeof(int32_t));
        }
        if (recording && armed && t.rec.write(s, n) < n) rec_overruns_.fetch_add(1u, std::memory_order_relaxed);

        const auto ok = static_cast<OutKind>(t.out_kind.load(std::memory_order_relaxed));
        const uint32_t och = t.out_ch.load(std::memory_order_relaxed);
        const bool soloed_out = any_solo && !t.p.solo.load(std::memory_order_relaxed);
        if (ok != OutKind::Master && t.p.unity()) {
            /* Unity Direct: 24-bit integers straight to the output */
            int32_t pk = 0;
            double e = 0.0;
            for (uint32_t i = 0; i < n; ++i) {
                const int32_t v = s[i] < 0 ? -s[i] : s[i];
                pk = v > pk ? v : pk;
                e += static_cast<double>(s[i]) * s[i];
            }
            if (ok == OutKind::CrossLink && cl) add_int(cl_out_kind_, cl_out_, cl_out_f_, och, s);
            else if (ok == OutKind::Hw && och < hw_out_ch) add_int(hw_out_kind_, hw_out_i_, hw_out_f_, och, s);
            t.meter.publish(static_cast<float>(pk) * kS24Inv, static_cast<float>(std::sqrt(e / n)) * kS24Inv, pk >= kS24Max);
            t.gr_db.store(0.0f, std::memory_order_relaxed);
            continue;
        }
        float *x = x_.data();
        for (uint32_t i = 0; i < n; ++i) x[i] = s24_to_f(s[i]);
        float pl = 0.0f, pr = 0.0f;
        t.strip.process(t.p, x, n, pl, pr);
        float pk = 0.0f;
        double e = 0.0;
        for (uint32_t i = 0; i < n; ++i) {
            const float v = std::fabs(x[i]);
            pk = v > pk ? v : pk;
            e += static_cast<double>(x[i]) * x[i];
        }
        t.meter.publish(pk, static_cast<float>(std::sqrt(e / n)), pk >= 1.0f);
        t.gr_db.store(std::min({ t.strip.gate_gr_db(), t.strip.comp_gr_db(), t.strip.lim_gr_db() }), std::memory_order_relaxed);
        if (ok == OutKind::Master) {
            if (soloed_out) continue;
            for (uint32_t i = 0; i < n; ++i) { mst_l_[i] += x[i] * pl; mst_r_[i] += x[i] * pr; }
        } else if (ok == OutKind::CrossLink && cl) {
            add_float(cl_out_kind_, cl_out_, cl_out_f_, och, x);
        } else if (ok == OutKind::Hw && och < hw_out_ch) {
            add_float(hw_out_kind_, hw_out_i_, hw_out_f_, och, x);
        }
    }

    /* master bus -> HW Out 1-2 */
    {
        const float target = master_mute.load(std::memory_order_relaxed) ? 0.0f : db_to_gain(master_db.load(std::memory_order_relaxed));
        float g = master_g_, pl = 0.0f, pr = 0.0f;
        double el = 0.0, er = 0.0;
        for (uint32_t i = 0; i < n; ++i) {
            g += (target - g) * 0.002f;
            mst_l_[i] *= g;
            mst_r_[i] *= g;
            pl = std::max(pl, std::fabs(mst_l_[i]));
            pr = std::max(pr, std::fabs(mst_r_[i]));
            el += static_cast<double>(mst_l_[i]) * mst_l_[i];
            er += static_cast<double>(mst_r_[i]) * mst_r_[i];
        }
        master_g_ = std::fabs(g - target) <= 1e-5f * target + 1e-9f ? target : g;
        master_l.publish(pl, static_cast<float>(std::sqrt(el / n)), pl >= 1.0f);
        master_r.publish(pr, static_cast<float>(std::sqrt(er / n)), pr >= 1.0f);
        if (hw_out != nullptr && hw_out_ch >= 1u) add_float(hw_out_kind_, hw_out_i_, hw_out_f_, 0u, mst_l_.data());
        if (hw_out != nullptr && hw_out_ch >= 2u) add_float(hw_out_kind_, hw_out_i_, hw_out_f_, 1u, mst_r_.data());
    }

    /* finalize outputs */
    if (hw_out != nullptr)
        for (uint32_t c = 0; c < hw_out_ch; ++c) {
            int32_t *d = hw_out[c];
            if (hw_out_kind_[c] == 0u) std::memset(d, 0, n * sizeof(int32_t));
            else if (hw_out_kind_[c] == 1u) std::memcpy(d, hw_out_i_.data() + static_cast<size_t>(c) * kMaxBlock, n * sizeof(int32_t));
            else { const float *f = hw_out_f_.data() + static_cast<size_t>(c) * kMaxBlock; for (uint32_t i = 0; i < n; ++i) d[i] = f_to_s24(f[i]); }
        }
    if (cl) {
        for (uint32_t c = 0; c < kMaxIo; ++c) {
            int32_t *d = cl_out_ptr_[c];
            if (cl_out_kind_[c] == 0u) std::memset(d, 0, n * sizeof(int32_t));
            else if (cl_out_kind_[c] == 2u) { const float *f = cl_out_f_.data() + static_cast<size_t>(c) * kMaxBlock; for (uint32_t i = 0; i < n; ++i) d[i] = f_to_s24(f[i]); }
            /* kind 1: cl_out_ already holds the integers */
        }
        cl_.write_outputs(cl_out_ptr_.data(), n, t_ns, rt_rate_);
    }
    if (rolling) position_.fetch_add(n, std::memory_order_relaxed);
    rt_state_.store(st, std::memory_order_release);
    rt_blocks_.fetch_add(1u, std::memory_order_relaxed);
}

/* ------------------------------------------------------------------------------------------------ */

EngineStatus Engine::status() const {
    EngineStatus s;
    const SessionConfig c = config();
    s.running = running();
    s.transport = transport();
    s.position = position_.load();
    s.sample_rate = c.sample_rate;
    s.block = c.block;
    s.clock = c.clock;
    s.device = c.clock == ClockMode::Hybrid ? dev_.describe() : (c.clock == ClockMode::Manual ? "manual clock" : "Pure CrossLink Engine Clock (monotonic timer)");
    s.cl_open = cl_.is_open();
    s.cl_slot = c.cl_slot;
    s.cl_engine = cl_.engine_alive();
    s.cl_engine_rate = cl_.engine_rate();
    (void)cl_.telemetry(s.link);
    s.blocks = rt_blocks_.load();
    s.disk_underruns = disk_underruns_.load();
    s.rec_overruns = rec_overruns_.load();
    s.device_xruns = dev_.xruns();
    s.cl_rx_underruns = cl_.rx_underruns();
    s.cl_tx_overruns = cl_.tx_overruns();
    s.late_blocks = late_blocks_.load();
    for (const auto &t : tracks_) { s.clips += t->has_clip.load() ? 1u : 0u; s.armed += t->arm.load() ? 1u : 0u; }
    s.recording_files = rec_files_.load();
    s.recorded_frames = recorded_frames_.load();
    s.disk_max_ms = static_cast<double>(disk_max_ns_.load()) / 1e6;
    s.rec_headroom_ms = c.sample_rate != 0u ? 1000.0 * kRecRingFrames / c.sample_rate : 0.0;
    const double period = c.sample_rate != 0u ? 1e9 * c.block / c.sample_rate : 1.0;
    s.dsp_load_pct = 100.0 * static_cast<double>(worst_ns_.load()) / period;
    {
        std::lock_guard<std::mutex> g(proc_m_);
        const ProcSample now = proc_sample();
        if (now.wall_ns - proc_prev_.wall_ns >= 500000000LL) {
            cpu_pct_ = proc_cpu_pct(proc_prev_, now);
            proc_prev_ = now;
            const_cast<std::atomic<int64_t> &>(worst_ns_).store(0);
        }
        s.cpu_pct = cpu_pct_;
        s.ram_mb = static_cast<double>(now.rss_bytes) / (1024.0 * 1024.0);
    }
    if (s.cl_open && s.cl_engine && s.cl_engine_rate != 0u && s.cl_engine_rate != c.sample_rate) {
        char b[120];
        std::snprintf(b, sizeof(b), "CrossLink engine runs at %u Hz, session at %u Hz", s.cl_engine_rate, c.sample_rate);
        s.message = b;
    }
    return s;
}

bool Engine::start_node(const std::string &peer, bool duplex, std::string &err) {
    const std::string exe = io::NodeLauncher::find_node();
    if (exe.empty()) { err = "crosslink_node not found (set CROSSLINK_NODE)"; return false; }
    const SessionConfig c = config();
    std::string args = std::string("--mode ") + (duplex ? "duplex" : (peer.empty() ? "rx" : "tx")) + " --ch 256 --rate " + std::to_string(c.sample_rate) +
                       " --quality L0 --fec raid6 --buffer locked --buffer-ms 12 --asrc bypass --source virtual --sink virtual --shm-name " + c.cl_slot;
    if (!peer.empty()) args += " --peer " + peer;
    node_args_ = args;
    touch();
    return node_.start(exe, args, err);
}

void Engine::stop_node() {
    node_.stop();
    touch();
}

std::string Engine::last_node_args() const { return node_args_; }

} /* namespace daw */
