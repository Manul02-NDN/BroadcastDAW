#include "daw_engine.hpp"
#include "cfx/cfx_param_catalog.hpp"

#include "disk/poly_wav.hpp"
#include "disk/wav.hpp"
#include "lanvid/lv_diag_flight_recorder.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <lanvid/fs_utf8.hpp>

#include "dsp/daw_cpu_simd.hpp"
#include "dsp/daw_simd_avx2.hpp"

#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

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
/* Disk headroom per track (48 kHz): playback prefetch 2.73 s, recording 5.46 s (absorbs DRAM-less NVMe GC stalls).
 * Memory: 256 x (131072 + 262144) x 4 B = 384 MiB (+ the pre-roll, at most ~553 MB). */
constexpr uint32_t kRingFrames = 131072u;
constexpr uint32_t kRecRingFrames = 262144u;
constexpr uint32_t kDiskChunk = 8192u;
constexpr uint32_t kCapChunk = 2048u;               /* capture frames moved per step */
constexpr uint64_t kPrerollBudget = 552960000ull;   /* 15 s x 256 ch x 48 kHz x 3 B */

/* accumulator layout (each kMaxBlock floats) */
constexpr uint32_t kParts = 1u + kMixMinus;          /* PGM partitions: unbound + guest 1..8 */
constexpr uint32_t accPgm(uint32_t p, uint32_t side) { return p * 2u + side; }
constexpr uint32_t kAccClean = kParts * 2u;
constexpr uint32_t accStem(uint32_t s, uint32_t p, uint32_t side) { return kAccClean + 2u + (s * kParts + p) * 2u + side; }
constexpr uint32_t kAccAux = kAccClean + 2u + kStems * kParts * 2u;
constexpr uint32_t kAccCue = kAccAux + kAux;
constexpr uint32_t kAccCount = kAccCue + 2u;
constexpr uint32_t accOut(uint32_t b, uint32_t side) { return kAccCount + b * 2u + side; } /* bus outputs */

bool is_file(const std::string &p) {
#if defined(_WIN32)
    const DWORD a = GetFileAttributesA(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) == 0u;
#else
    struct stat st {};
    return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
#endif
}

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

/* per-sample smoothed gain toward target into g[0..n); returns true when every value is exactly 1 */
bool gain_ramp(float *g, uint32_t n, float &state, float target) {
    float v = state;
    if (v == target) {
        for (uint32_t i = 0; i < n; ++i) g[i] = v;
        return v == 1.0f;
    }
    for (uint32_t i = 0; i < n; ++i) {
        v += (target - v) * 0.002f;
        g[i] = v;
    }
    state = std::fabs(v - target) <= 5e-5f * target + 1e-8f ? target : v;
    return false;
}

std::string stamp() {
    char b[32] = "00000000_000000";
    const std::time_t now = std::time(nullptr);
    std::tm tmv{};
#if defined(_WIN32)
    localtime_s(&tmv, &now);
#else
    localtime_r(&now, &tmv);
#endif
    std::strftime(b, sizeof(b), "%Y%m%d_%H%M%S", &tmv);
    return b;
}
} /* namespace */

const char *const kStemNames[kStems] = { "Drums", "Band", "Vocals", "Hosts", "Ambience", "SFX", "Playback", "Spare" };

bool bus_stereo(uint32_t b) { return !(b >= kBusAux0 && b < kBusAux0 + kAux); }

std::string bus_name(uint32_t b) {
    if (b == kBusPgm) return "PGM";
    if (b == kBusClean) return "CLEAN";
    if (b == kBusCue) return "CUE";
    if (b >= kBusMm0 && b < kBusMm0 + kMixMinus) return "N-1 " + std::to_string(b - kBusMm0 + 1u);
    if (b >= kBusAux0 && b < kBusAux0 + kAux) return "AUX " + std::to_string(b - kBusAux0 + 1u);
    if (b >= kBusStem0 && b < kBusStem0 + kStems) return kStemNames[b - kBusStem0];
    if (b >= kBusFx0 && b < kBusFx0 + kFx) return "FX " + std::to_string(b - kBusFx0 + 1u);
    return "?";
}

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

/* ---------------------------------------------------------------------------------------------------- */

Engine::Engine() {
    raise_file_limit();
    cfx_in_l_.assign(kMaxBlock, 0.0f);
    cfx_in_r_.assign(kMaxBlock, 0.0f);
    cfx_out_l_.assign(kMaxBlock, 0.0f);
    cfx_out_r_.assign(kMaxBlock, 0.0f);
    for (uint32_t i = 0u; i < kMaxTracks; ++i) track_cfx_rt_[i].store(nullptr, std::memory_order_relaxed);
    for (auto &t : tracks_) t = std::make_unique<Track>();
    for (auto &b : buses_) b = std::make_unique<BusParams>();
    for (uint32_t i = 0; i < kFx; ++i) fx_params_[i].reset(i);
    for (auto &r : bus_rec_) r.init(kRecRingFrames);
    {
        std::lock_guard<std::mutex> g(route_m_);
        edit_ = RoutingPlan{};
        edit_.bus[kBusPgm].dest = Dest{ static_cast<uint8_t>(DestKind::Hw), 0u };
        (void)commit_locked();
    }
    (void)reset_tracks();
}

Engine::~Engine() {
    stop();
    stop_tandem();
    stop_node();
}

SessionConfig Engine::config() const {
    std::lock_guard<std::mutex> g(cfg_m_);
    return cfg_;
}

void Engine::set_record_dir(const std::string &dir) { { std::lock_guard<std::mutex> g(cfg_m_); cfg_.rec_dir = dir; } disk_probe_gen_.fetch_add(1u, std::memory_order_relaxed); touch(); }
void Engine::set_mirror_dir(const std::string &dir) { { std::lock_guard<std::mutex> g(cfg_m_); cfg_.mirror_dir = dir; } touch(); }
void Engine::set_rec_bits(uint16_t bits) { { std::lock_guard<std::mutex> g(cfg_m_); cfg_.rec_bits = bits == 32u ? 32u : 24u; } touch(); }
void Engine::set_rec_format(RecFormat f) { { std::lock_guard<std::mutex> g(cfg_m_); cfg_.rec_format = f; } touch(); }
void Engine::set_preroll_sec(double s) { { std::lock_guard<std::mutex> g(cfg_m_); cfg_.preroll_sec = std::clamp(s, 0.0, 60.0); } touch(); }
void Engine::set_rec_buses(bool pgm, bool clean) { { std::lock_guard<std::mutex> g(cfg_m_); cfg_.rec_pgm = pgm; cfg_.rec_clean = clean; } touch(); }
void Engine::set_low_disk_limit_bytes(uint64_t bytes) {
    low_disk_limit_bytes_.store(bytes, std::memory_order_release);
    disk_probe_gen_.fetch_add(1u, std::memory_order_release);
    touch();
}
void Engine::refresh_disk_space() {
    disk_probe_gen_.fetch_add(1u, std::memory_order_release);
    touch();
}
void Engine::clear_disk_safe_stop_alert() {
    {
        std::lock_guard<std::mutex> g(rec_m_);
        rec_status_.disk_low_safe_stop = false;
    }
    touch();
}

bool Engine::guard(const char *) const { return !on_air(); }

/* ------------------------------------------- routing (RCU) ------------------------------------------- */

bool Engine::commit_locked() {
    /* Latest-wins mailbox: atomically reclaim any pending plan that the RT thread has not adopted yet */
    const int old_pd = pending_.exchange(-1, std::memory_order_acq_rel);
    if (old_pd >= 0) slot_seq_[static_cast<size_t>(old_pd)] = 0u;

    const bool no_rt = !running() ||
                       (rt_clock_mode_.load(std::memory_order_relaxed) == static_cast<uint8_t>(ClockMode::Manual) &&
                        rt_blocks_.load(std::memory_order_acquire) == 0u);
    const int c = cur_.load(std::memory_order_acquire);
    int slot = -1;
    if (no_rt) {
        slot = (old_pd >= 0 && old_pd != c) ? old_pd : ((c + 1) % static_cast<int>(kPlanSlots));
    } else {
        /* free = not used by the audio thread (cur / prev) and older than the last acknowledged sequence */
        const uint64_t a = ack_seq_.load(std::memory_order_acquire);
        const int c2 = cur_.load(std::memory_order_acquire), p = prev_.load(std::memory_order_acquire);
        if (old_pd >= 0 && old_pd != c2 && old_pd != p) {
            slot = old_pd;
        } else {
            for (int s = 0; s < static_cast<int>(kPlanSlots); ++s) {
                if (s == c2 || s == p) continue;
                if (slot_seq_[static_cast<size_t>(s)] < a) { slot = s; break; }
            }
        }
    }
    if (slot < 0) { dirty_ = true; return false; }
    const uint64_t seq = ++next_seq_;
    plans_[static_cast<size_t>(slot)] = edit_;
    plans_[static_cast<size_t>(slot)].seq = seq;
    slot_seq_[static_cast<size_t>(slot)] = seq;
    dirty_ = false;
    if (no_rt) {
        prev_.store(-1, std::memory_order_relaxed);
        cur_.store(slot, std::memory_order_release);
        ack_seq_.store(seq, std::memory_order_release);
    } else {
        pending_.store(slot, std::memory_order_release);
    }
    /* Silent-Skip mask: the union with the previous one while the crossfade runs (flush_routing narrows it) */
    const std::array<uint64_t, 4> m = active_cl_mask();
    std::array<uint64_t, 4> u{};
    for (size_t i = 0; i < 4; ++i) u[i] = m[i] | mask_[i];
    mask_ = m;
    if (cl_.is_open()) cl_.publish_mask(u.data());
    return true;
}

bool Engine::flush_routing() {
    std::lock_guard<std::mutex> g(route_m_);
    bool ok = true;
    if (dirty_) ok = commit_locked();
    if (!dirty_ && pending_.load() < 0 && !xf_busy_.load() && cl_.is_open()) cl_.publish_mask(mask_.data());
    return ok;
}

uint64_t Engine::plan_seq_published() const {
    std::lock_guard<std::mutex> g(route_m_);
    return next_seq_;
}

bool Engine::edit(const std::function<void(RoutingPlan &)> &f) {
    bool ok;
    {
        std::lock_guard<std::mutex> g(route_m_);
        f(edit_);
        ok = commit_locked();
    }
    touch();
    return ok;
}

ChanRoute Engine::route(uint32_t t) const {
    std::lock_guard<std::mutex> g(route_m_);
    return t < kMaxTracks ? edit_.ch[t] : ChanRoute{};
}

BusRoute Engine::bus_route(uint32_t b) const {
    std::lock_guard<std::mutex> g(route_m_);
    return b < kBusCount ? edit_.bus[b] : BusRoute{};
}

RoutingPlan Engine::plan_copy() const {
    std::lock_guard<std::mutex> g(route_m_);
    return edit_;
}

void Engine::deactivate_track(uint32_t t) {
    if (t >= kMaxTracks) return;
    Track &tr = *tracks_[t];
    tr.exists.store(false, std::memory_order_release);
    tr.input_monitor.store(false, std::memory_order_relaxed);
    tr.arm.store(false, std::memory_order_relaxed);
    tr.p.solo.store(false, std::memory_order_relaxed);
    tr.p.mute.store(false, std::memory_order_relaxed);
    tr.pfl.store(false, std::memory_order_relaxed);
    tr.afl.store(false, std::memory_order_relaxed);
    tr.test_gen_mode.store(0u, std::memory_order_relaxed);
    tr.dca.store(0u, std::memory_order_relaxed);
    tr.p.eq_on.store(false, std::memory_order_relaxed);
    tr.p.gate_on.store(false, std::memory_order_relaxed);
    tr.p.comp_on.store(false, std::memory_order_relaxed);
    tr.p.clean.denoise_on.store(false, std::memory_order_relaxed);
    tr.p.clean.dehum_on.store(false, std::memory_order_relaxed);
    for (uint32_t a = 0u; a < kAux; ++a) tr.aux_db[a].store(-60.0f, std::memory_order_relaxed);
    ch_chain_fx_[t].clear(fx_arena_);
    clear_track_cfx(t);
    (void)tr.meter.take_peak();
    edit([t](RoutingPlan &p) {
        p.ch[t] = ChanRoute{};
        p.ch[t].pgm = false;
    });
    flush_routing();
    touch();
}

void Engine::activate_track(uint32_t t) {
    if (t >= kMaxTracks) return;
    Track &tr = *tracks_[t];
    tr.p.fader_db.store(0.0f, std::memory_order_relaxed);
    tr.p.trim_db.store(0.0f, std::memory_order_relaxed);
    tr.p.pan.store(0.0f, std::memory_order_relaxed);
    tr.p.mute.store(false, std::memory_order_relaxed);
    tr.p.solo.store(false, std::memory_order_relaxed);
    tr.arm.store(false, std::memory_order_relaxed);
    tr.pfl.store(false, std::memory_order_relaxed);
    tr.afl.store(false, std::memory_order_relaxed);
    tr.input_monitor.store(true, std::memory_order_relaxed);
    tr.test_gen_mode.store(0u, std::memory_order_relaxed);
    tr.dca.store(0u, std::memory_order_relaxed);
    tr.p.eq_on.store(false, std::memory_order_relaxed);
    tr.p.gate_on.store(false, std::memory_order_relaxed);
    tr.p.comp_on.store(false, std::memory_order_relaxed);
    tr.p.clean.denoise_on.store(false, std::memory_order_relaxed);
    tr.p.clean.dehum_on.store(false, std::memory_order_relaxed);
    for (uint32_t a = 0u; a < kAux; ++a) tr.aux_db[a].store(-60.0f, std::memory_order_relaxed);
    ch_chain_fx_[t].clear(fx_arena_);
    clear_track_cfx(t);
    (void)tr.meter.take_peak();
    edit([t](RoutingPlan &p) {
        p.ch[t] = ChanRoute{};
        p.ch[t].in_kind = static_cast<uint8_t>(InKind::None);
        p.ch[t].pgm = true;
    });
    tr.exists.store(true, std::memory_order_release);
    flush_routing();
    touch();
}

void Engine::publish_track_cfx_rcu(uint32_t track) {
    if (track >= kMaxTracks) return;
    auto snap = std::make_unique<TrackCfxChainSnapshot>();
    snap->slots = track_cfx_ui_[track];
    const TrackCfxChainSnapshot *raw = snap.get();
    track_cfx_rt_[track].store(raw, std::memory_order_release);
    if (track_cfx_owner_[track]) {
        retired_cfx_snaps_.push_back({ rt_epoch_.load(std::memory_order_acquire), std::move(track_cfx_owner_[track]) });
    }
    track_cfx_owner_[track] = std::move(snap);
    reclaim_retired_cfx_chains();
    touch();
}

void Engine::reclaim_retired_cfx_chains() {
    if (retired_cfx_snaps_.empty()) return;
    const uint64_t cur = rt_epoch_.load(std::memory_order_acquire);
    const bool live = running_.load(std::memory_order_acquire);
    retired_cfx_snaps_.erase(
        std::remove_if(retired_cfx_snaps_.begin(), retired_cfx_snaps_.end(),
                       [cur, live](const RetiredCfxSnapshot &r) {
                           return !live || (cur >= r.retire_epoch + 2u);
                       }),
        retired_cfx_snaps_.end());
}

std::shared_ptr<Engine::TrackCfxSlotRt> Engine::add_track_cfx(uint32_t track, const std::string &plugin_name, std::string &err) {
    if (track >= kMaxTracks || plugin_name.empty()) { err = "Невірний канал або назва плагіна"; return nullptr; }
    if (track_cfx_ui_[track].size() >= 16u) { err = "Досягнуто ліміт 16 .cfx плагінів на доріжці"; return nullptr; }
    const std::string pdir = cfx::cfx_resolve_plugins_dir();
    if (pdir.empty()) { err = "Папку PlugIns_CFX не знайдено"; return nullptr; }
    const std::string cfx_path = pdir + "/" + plugin_name + ".cfx";
    const std::string cache_dir;
    auto loaded = cfx_host_.load_plugin(cfx_path, cache_dir, err);
    if (!loaded) return nullptr;

    auto inst = std::make_shared<cfx::CfxShellInstance>();
    const uint32_t sr = (rt_rate_ >= 8000u) ? rt_rate_ : 48000u;
    if (!inst->create(*loaded, sr, kMaxBlock)) {
        err = "Помилка ініціалізації інстанса " + plugin_name;
        return nullptr;
    }
    cfx::cfx_apply_defaults(plugin_name, *inst);

    auto slot = std::make_shared<TrackCfxSlotRt>();
    slot->name = plugin_name;
    slot->loaded = std::move(loaded);
    slot->inst = std::move(inst);
    slot->bypassed.store(false, std::memory_order_relaxed);
    track_cfx_ui_[track].push_back(slot);
    publish_track_cfx_rcu(track);
    return slot;
}

bool Engine::remove_track_cfx(uint32_t track, size_t slot_idx) {
    if (track >= kMaxTracks || slot_idx >= track_cfx_ui_[track].size()) return false;
    track_cfx_ui_[track].erase(track_cfx_ui_[track].begin() + static_cast<ptrdiff_t>(slot_idx));
    publish_track_cfx_rcu(track);
    return true;
}

void Engine::clear_track_cfx(uint32_t track) {
    if (track >= kMaxTracks || track_cfx_ui_[track].empty()) return;
    track_cfx_ui_[track].clear();
    publish_track_cfx_rcu(track);
}

void Engine::set_track_cfx_bypass(uint32_t track, size_t slot_idx, bool bypassed) {
    if (track >= kMaxTracks || slot_idx >= track_cfx_ui_[track].size()) return;
    if (auto &sl = track_cfx_ui_[track][slot_idx]) {
        sl->bypassed.store(bypassed, std::memory_order_release);
        touch();
    }
}

std::shared_ptr<Engine::TrackCfxSlotRt> Engine::get_track_cfx(uint32_t track, size_t slot_idx) const {
    if (track >= kMaxTracks || slot_idx >= track_cfx_ui_[track].size()) return nullptr;
    return track_cfx_ui_[track][slot_idx];
}

size_t Engine::track_cfx_count(uint32_t track) const {
    return (track < kMaxTracks) ? track_cfx_ui_[track].size() : 0u;
}

uint32_t Engine::active_track_count() const {
    uint32_t c = 0u;
    for (uint32_t i = 0u; i < kMaxTracks; ++i) {
        if (tracks_[i]->exists.load(std::memory_order_acquire)) ++c;
    }
    return c;
}

void Engine::set_input(uint32_t t, InKind k, uint16_t ch) {
    if (t >= kMaxTracks) return;
    edit([&](RoutingPlan &p) { p.ch[t].in_kind = static_cast<uint8_t>(k); p.ch[t].in_ch = static_cast<uint16_t>(std::min<uint32_t>(ch, kMaxIo - 1u)); });
}

void Engine::set_input_matrix(uint32_t t, InputMatrix m) {
    if (t >= kMaxTracks) return;
    edit([&](RoutingPlan &p) { p.ch[t].in_matrix = static_cast<uint8_t>(m); });
}

void Engine::set_backup_input(uint32_t t, InKind k, uint16_t ch) {
    if (t >= kMaxTracks) return;
    edit([&](RoutingPlan &p) { p.ch[t].backup_kind = static_cast<uint8_t>(k); p.ch[t].backup_ch = static_cast<uint16_t>(std::min<uint32_t>(ch, kMaxIo - 1u)); });
}

void Engine::set_failover_mode(uint32_t t, FailoverMode m) {
    if (t >= kMaxTracks) return;
    tracks_[t]->failover_alert.store(false, std::memory_order_relaxed);
    tracks_[t]->failover_reset_gen.fetch_add(1u, std::memory_order_relaxed);
    edit([&](RoutingPlan &p) { p.ch[t].failover_mode = static_cast<uint8_t>(m); });
}

void Engine::reset_failover(uint32_t t) {
    if (t >= kMaxTracks) return;
    tracks_[t]->failover_alert.store(false, std::memory_order_relaxed);
    tracks_[t]->failover_reset_gen.fetch_add(1u, std::memory_order_relaxed);
    touch();
}

void Engine::set_output(uint32_t t, OutKind k, uint16_t ch) {
    if (t >= kMaxTracks) return;
    edit([&](RoutingPlan &p) {
        ChanRoute &r = p.ch[t];
        if (k == OutKind::Master) { r.pgm = true; r.direct = Dest{}; }
        else if (k == OutKind::None) { r.pgm = false; r.direct = Dest{}; }
        else {
            r.pgm = false;
            r.direct = Dest{ static_cast<uint8_t>(k == OutKind::Hw ? DestKind::Hw : DestKind::CrossLink), static_cast<uint16_t>(std::min<uint32_t>(ch, kMaxIo - 1u)) };
        }
    });
}

void Engine::set_direct(uint32_t t, Dest d) {
    if (t >= kMaxTracks) return;
    d.ch = static_cast<uint16_t>(std::min<uint32_t>(d.ch, kMaxIo - 1u));
    edit([&](RoutingPlan &p) { p.ch[t].direct = d; });
}
void Engine::set_pgm(uint32_t t, bool on) { if (t < kMaxTracks) edit([&](RoutingPlan &p) { p.ch[t].pgm = on; }); }
void Engine::set_clean(uint32_t t, bool on) { if (t < kMaxTracks) edit([&](RoutingPlan &p) { p.ch[t].clean = on; }); }
void Engine::set_stem(uint32_t t, uint8_t s) { if (t < kMaxTracks) edit([&](RoutingPlan &p) { p.ch[t].stem = static_cast<uint8_t>(std::min<uint32_t>(s, kStems)); }); }
void Engine::set_nm1(uint32_t t, uint8_t k) { if (t < kMaxTracks) edit([&](RoutingPlan &p) { p.ch[t].nm1 = static_cast<uint8_t>(std::min<uint32_t>(k, kMixMinus)); }); }
void Engine::set_aux(uint32_t t, uint32_t k, bool on, bool pre) {
    if (t >= kMaxTracks || k >= kAux) return;
    edit([&](RoutingPlan &p) {
        const uint16_t bit = static_cast<uint16_t>(1u << k);
        p.ch[t].aux_on = static_cast<uint16_t>(on ? (p.ch[t].aux_on | bit) : (p.ch[t].aux_on & ~bit));
        p.ch[t].aux_pre = static_cast<uint16_t>(pre ? (p.ch[t].aux_pre | bit) : (p.ch[t].aux_pre & ~bit));
    });
}
void Engine::set_bus_dest(uint32_t b, Dest d) {
    if (b >= kBusCount) return;
    d.ch = static_cast<uint16_t>(std::min<uint32_t>(d.ch, kMaxIo - (bus_stereo(b) ? 2u : 1u)));
    edit([&](RoutingPlan &p) { p.bus[b].dest = d; });
}
void Engine::set_stem_assign(uint32_t s, bool to_pgm, bool to_clean) {
    if (s >= kStems) return;
    edit([&](RoutingPlan &p) { p.bus[kBusStem0 + s].to_pgm = to_pgm; p.bus[kBusStem0 + s].to_clean = to_clean; });
}

void Engine::set_fx_assign(uint32_t fx, bool to_pgm, bool to_clean) {
    if (fx >= kFx) return;
    edit([&](RoutingPlan &p) { p.bus[kBusFx0 + fx].to_pgm = to_pgm; p.bus[kBusFx0 + fx].to_clean = to_clean; });
}

std::string Engine::resolved_av_shm_slot() const {
    const SessionConfig c = config();
    if (!c.av_shm_slot.empty()) return c.av_shm_slot;
    if (c.cl_slot.empty() || c.cl_slot == "CrossLink_DAW_Direct") return av::kChronoAvDefaultSlot;
    return std::string("BroadcastDAW_ChronoAV_") + c.cl_slot;
}

bool Engine::poll_tally_arb_lipsync(uint64_t now_ns) noexcept {
    const uint64_t t_ns = (now_ns != 0u) ? now_ns : static_cast<uint64_t>(std::max<int64_t>(0, mono_ns()));
    tally_lipsync_.set_auto_enabled(av_auto_sync.load(std::memory_order_relaxed));
    return tally_poller_.poll(tally_lipsync_, t_ns);
}

bool Engine::poll_tally_arb_lipsync_from(const LvTallyArbShm *shm, uint64_t now_ns) noexcept {
    tally_lipsync_.set_auto_enabled(av_auto_sync.load(std::memory_order_relaxed));
    return tally_lipsync_.poll_tally_arb_shm(shm, now_ns);
}

lanvid::audio::LipSyncStatus Engine::lipsync_status() const noexcept {
    lanvid::audio::LipSyncStatus s = tally_lipsync_.status();
    s.auto_enabled = av_auto_sync.load(std::memory_order_relaxed);
    s.effective_delay_samples = av_eff_samples_.load(std::memory_order_relaxed);
    s.effective_delay_ms = rt_rate_ != 0u
        ? (1000.0f * static_cast<float>(s.effective_delay_samples) / static_cast<float>(rt_rate_))
        : av_delay_ms.load(std::memory_order_relaxed);
    s.stage_iem_delay_ms = 0.0f;
    return s;
}

void Engine::set_afv_tally_master_enabled(bool on) noexcept {
    afv_tally_.set_master_enabled(on);
    touch();
}

bool Engine::afv_tally_master_enabled() const noexcept {
    return afv_tally_.master_enabled();
}

void Engine::set_afv_tally_group(uint32_t group, const lanvid::audio::AfvGroupConfig &cfg) noexcept {
    afv_tally_.set_group_config(group, cfg);
    touch();
}

lanvid::audio::AfvGroupConfig Engine::afv_tally_group(uint32_t group) const noexcept {
    return afv_tally_.group_config(group);
}

void Engine::notify_manual_fader_move(uint32_t group) noexcept {
    afv_tally_.notify_manual_fader_move(group);
}

bool Engine::is_afv_manual_override(uint32_t group) const noexcept {
    return afv_tally_.is_manual_override(group);
}

bool Engine::poll_tally_arb_afv(uint64_t now_ns) noexcept {
    const uint64_t t_ns = (now_ns != 0ULL) ? now_ns : static_cast<uint64_t>(std::max<int64_t>(0, mono_ns()));
    return afv_tally_.poll_system_shm(t_ns);
}

bool Engine::poll_tally_arb_afv_from(const LvTallyArbShm *shm, uint64_t now_ns) noexcept {
    return afv_tally_.poll_tally_arb_shm(shm, now_ns);
}

lanvid::audio::AfvTallyStatus Engine::afv_tally_status() const noexcept {
    return afv_tally_.status();
}

void Engine::AvStereoDelay::init(uint32_t cap_pow2, uint32_t xfade_len) {
    mask = cap_pow2 - 1u;
    wp = 0u;
    cur_dly = 0u;
    prev_dly = 0u;
    xf_left = 0u;
    xf_len = std::max<uint32_t>(16u, xfade_len);
    buf_l.assign(cap_pow2, 0.0f);
    buf_r.assign(cap_pow2, 0.0f);
}

void Engine::AvStereoDelay::process(float *l, float *r, uint32_t n, uint32_t want_dly, bool cold_snap) {
    if (mask == 0u || n == 0u) return;
    const uint32_t clamped = std::min(want_dly, mask - 4u);
    if (cold_snap) {
        cur_dly = clamped;
        prev_dly = clamped;
        xf_left = 0u;
    } else if (clamped != cur_dly && xf_left == 0u) {
        prev_dly = cur_dly;
        cur_dly = clamped;
        xf_left = xf_len;
    }
    if (cur_dly == 0u && xf_left == 0u) {
        for (uint32_t i = 0u; i < n; ++i) {
            buf_l[wp] = l[i];
            buf_r[wp] = r[i];
            wp = (wp + 1u) & mask;
        }
        return;
    }
    for (uint32_t i = 0u; i < n; ++i) {
        buf_l[wp] = l[i];
        buf_r[wp] = r[i];
        const uint32_t rp_c = (wp + mask + 1u - cur_dly) & mask;
        float yl = buf_l[rp_c];
        float yr = buf_r[rp_c];
        if (xf_left > 0u) {
            const uint32_t rp_o = (wp + mask + 1u - prev_dly) & mask;
            const float t = 1.0f - static_cast<float>(xf_left - 1u) / static_cast<float>(xf_len);
            const float w = 0.5f - 0.5f * std::cos(3.14159265358979f * t);
            yl = buf_l[rp_o] * (1.0f - w) + yl * w;
            yr = buf_r[rp_o] * (1.0f - w) + yr * w;
            --xf_left;
        }
        l[i] = yl;
        r[i] = yr;
        wp = (wp + 1u) & mask;
    }
}

bool Engine::set_vsc(uint32_t t, bool on) {
    if (t >= kMaxTracks || !guard("soundcheck")) return false;
    edit([&](RoutingPlan &p) { p.ch[t].vsc = on; });
    return true;
}

bool Engine::set_vsc_all(bool on) {
    if (!guard("soundcheck")) return false;
    edit([&](RoutingPlan &p) { for (auto &r : p.ch) r.vsc = on; });
    return true;
}

uint32_t Engine::vsc_count() const {
    std::lock_guard<std::mutex> g(route_m_);
    uint32_t n = 0u;
    for (const auto &r : edit_.ch) n += r.vsc ? 1u : 0u;
    return n;
}

bool Engine::reset_tracks() {
    if (!guard("reset")) return false;
    for (uint32_t i = 0; i < kMaxTracks; ++i) {
        Track &t = *tracks_[i];
        t.p.reset();
        t.arm = false;
        t.pfl = false;
        t.afl = false;
        t.dca = 0u;
        t.failover_using_b = false;
        t.failover_alert = false;
        t.failover_reset_gen.fetch_add(1u, std::memory_order_relaxed);
        for (auto &a : t.aux_db) a.store(0.0f);
    }
    for (auto &g : amx_groups_) g.reset();
    for (auto &d : duck_buses_) d.reset();
    for (auto &b : buses_) {
        b->comp.reset();
        b->duck_on = false;
        b->duck_bus = 0u;
    }
    fin_pgm_params_.reset();
    fin_clean_params_.reset();
    for (uint32_t i = 0; i < kFx; ++i) fx_params_[i].reset(i);
    cue_mono = false;
    cue_dim = false;
    av_delay_ms = 0.0f;
    av_auto_sync = false;
    reset_all_loudness();
    edit([](RoutingPlan &p) {
        for (auto &r : p.ch) r = ChanRoute{};
        for (uint32_t fx = 0; fx < kFx; ++fx) {
            p.bus[kBusFx0 + fx].to_pgm = true;
            p.bus[kBusFx0 + fx].to_clean = false;
        }
    });
    return true;
}

bool Engine::patch_cl_inputs(uint32_t n) {
    if (!guard("patch")) return false;
    n = std::min(n, kMaxTracks);
    for (uint32_t i = 0; i < n; ++i) tracks_[i]->arm = true;
    edit([n](RoutingPlan &p) {
        for (uint32_t i = 0; i < n; ++i) { p.ch[i].in_kind = static_cast<uint8_t>(InKind::CrossLink); p.ch[i].in_ch = static_cast<uint16_t>(i); }
    });
    return true;
}

bool Engine::patch_cl_outputs(uint32_t n) {
    if (!guard("patch")) return false;
    n = std::min(n, kMaxTracks);
    edit([n](RoutingPlan &p) {
        for (uint32_t i = 0; i < n; ++i) { p.ch[i].direct = Dest{ static_cast<uint8_t>(DestKind::CrossLink), static_cast<uint16_t>(i) }; p.ch[i].pgm = false; }
    });
    return true;
}

bool Engine::patch_hw_inputs(uint32_t n) {
    if (!guard("patch")) return false;
    n = std::min(n, kMaxTracks);
    edit([n](RoutingPlan &p) {
        for (uint32_t i = 0; i < n; ++i) { p.ch[i].in_kind = static_cast<uint8_t>(InKind::Hw); p.ch[i].in_ch = static_cast<uint16_t>(i); }
    });
    return true;
}

std::array<uint64_t, 4> Engine::active_cl_mask() const {
    /* reads edit_: called with route_m_ held, or from the UI thread that owns the edits */
    std::array<uint64_t, 4> m{};
    auto set = [&m](uint32_t c) { if (c < 256u) m[c >> 6u] |= 1ull << (c & 63u); };
    for (uint32_t i = 0; i < kMaxTracks; ++i) {
        const ChanRoute &r = edit_.ch[i];
        if (r.direct.kind != static_cast<uint8_t>(DestKind::CrossLink) || tracks_[i]->p.mute.load()) continue;
        const bool has_source = r.in_kind != static_cast<uint8_t>(InKind::None) || tracks_[i]->has_clip.load();
        if (has_source) set(r.direct.ch);
    }
    for (uint32_t b = 0; b < kBusCount; ++b) {
        const Dest &d = edit_.bus[b].dest;
        if (d.kind != static_cast<uint8_t>(DestKind::CrossLink)) continue;
        set(d.ch);
        if (bus_stereo(b)) set(d.ch + 1u);
    }
    if (stage_tb_active_.load(std::memory_order_relaxed) || tandem_.running()) {
        set(254u);
        set(255u);
    }
    return m;
}

void Engine::update_routing() {
    std::lock_guard<std::mutex> g(route_m_);
    mask_ = active_cl_mask();
    if (cl_.is_open()) cl_.publish_mask(mask_.data());
}

/* -------------------------------------------- broadcast --------------------------------------------- */

void Engine::set_on_air(bool on) {
    if (on && !on_air_.load()) on_air_t0_.store(mono_ns());
    on_air_.store(on, std::memory_order_release);
    touch();
}

void Engine::clear_cue() {
    for (auto &t : tracks_) { t->pfl = false; t->afl = false; }
    for (auto &b : buses_) { b->pfl = false; b->afl = false; }
    touch();
}

bool Engine::cue_active() const {
    for (const auto &t : tracks_) if (t->pfl.load(std::memory_order_relaxed) || t->afl.load(std::memory_order_relaxed)) return true;
    for (const auto &b : buses_) if (b->pfl.load(std::memory_order_relaxed) || b->afl.load(std::memory_order_relaxed)) return true;
    return false;
}

/* ---------------------------------------------------------------------------------------------------- */

std::string Engine::audio_pref_path() {
    return lanvid::fs::user_appdata_dir("LanVid/BroadcastDAW") + "/audio_device.cfg";
}

bool Engine::save_audio_device_pref(const SessionConfig &cfg, const std::string &path) {
    const std::string dst = path.empty() ? audio_pref_path() : path;
    const std::filesystem::path p = lanvid::fs::utf8_to_path(dst);
    std::error_code ec;
    if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream ofs = lanvid::fs::open_ofstream_utf8(dst, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return false;
    ofs << "CLOCK=" << static_cast<unsigned>(cfg.clock) << "\n";
    ofs << "DEVICE=" << cfg.device << "\n";
    ofs << "SPLIT_IO=" << (cfg.use_split_io ? 1u : 0u) << "\n";
    ofs << "INPUT_KIND=" << static_cast<unsigned>(cfg.input_ep.kind) << "\n";
    ofs << "INPUT_ID=" << cfg.input_ep.id << "\n";
    ofs << "OUTPUT_KIND=" << static_cast<unsigned>(cfg.output_ep.kind) << "\n";
    ofs << "OUTPUT_ID=" << cfg.output_ep.id << "\n";
    ofs << "RATE=" << cfg.sample_rate << "\n";
    ofs << "BLOCK=" << cfg.block << "\n";
    ofs.flush();
    return ofs.good();
}

bool Engine::load_audio_device_pref(SessionConfig &cfg, const std::string &path) {
    const std::string src = path.empty() ? audio_pref_path() : path;
    std::ifstream ifs = lanvid::fs::open_ifstream_utf8(src, std::ios::in | std::ios::binary);
    if (!ifs.is_open()) return false;
    std::string line;
    bool got_any = false;
    while (std::getline(ifs, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("CLOCK=", 0) == 0) {
            const unsigned v = static_cast<unsigned>(std::strtoul(line.c_str() + 6, nullptr, 10));
            if (v <= 1u) cfg.clock = static_cast<ClockMode>(v);
            got_any = true;
        } else if (line.rfind("DEVICE=", 0) == 0) {
            cfg.device = line.substr(7);
            got_any = true;
        } else if (line.rfind("SPLIT_IO=", 0) == 0) {
            cfg.use_split_io = (std::strtoul(line.c_str() + 9, nullptr, 10) != 0u);
            got_any = true;
        } else if (line.rfind("INPUT_KIND=", 0) == 0) {
            const unsigned k = static_cast<unsigned>(std::strtoul(line.c_str() + 11, nullptr, 10));
            if (k <= static_cast<unsigned>(io::EndpointKind::CrossLink))
                cfg.input_ep.kind = static_cast<io::EndpointKind>(k);
            got_any = true;
        } else if (line.rfind("INPUT_ID=", 0) == 0) {
            cfg.input_ep.id = line.substr(9);
            got_any = true;
        } else if (line.rfind("OUTPUT_KIND=", 0) == 0) {
            const unsigned k = static_cast<unsigned>(std::strtoul(line.c_str() + 12, nullptr, 10));
            if (k <= static_cast<unsigned>(io::EndpointKind::CrossLink))
                cfg.output_ep.kind = static_cast<io::EndpointKind>(k);
            got_any = true;
        } else if (line.rfind("OUTPUT_ID=", 0) == 0) {
            cfg.output_ep.id = line.substr(10);
            got_any = true;
        } else if (line.rfind("RATE=", 0) == 0) {
            const uint32_t r = static_cast<uint32_t>(std::strtoul(line.c_str() + 5, nullptr, 10));
            if (r == 48000u || r == 96000u) cfg.sample_rate = r;
            got_any = true;
        } else if (line.rfind("BLOCK=", 0) == 0) {
            const uint32_t b = static_cast<uint32_t>(std::strtoul(line.c_str() + 6, nullptr, 10));
            if (b >= 32u && b <= 2048u) cfg.block = b;
            got_any = true;
        }
    }
    return got_any;
}

bool Engine::start(const SessionConfig &cfg_in, std::string &err) {
    stop();
    SessionConfig c = cfg_in;
    if (c.sample_rate != 48000u && c.sample_rate != 96000u) { err = "sample rate must be 48000 or 96000"; return false; }
    c.block = std::clamp<uint32_t>(c.block, 16u, kMaxBlock);
    c.rec_bits = c.rec_bits == 32u ? 32u : 24u;
    c.preroll_sec = std::clamp(c.preroll_sec, 0.0, 60.0);
    {
        std::lock_guard<std::mutex> g(cfg_m_);
        cfg_ = c;
    }
    const size_t io = static_cast<size_t>(kMaxIo) * kMaxBlock;
    cl_in_.assign(io, 0);
    cl_out_.assign(io, 0);
    cl_out_f_.assign(io, 0.0f);
    hw_out_i_.assign(io, 0);
    hw_out_f_.assign(io, 0.0f);
    src_.assign(kMaxBlock, 0);
    src2_.assign(kMaxBlock, 0);
    src_bak_.assign(kMaxBlock, 0);
    src_part_.assign(kMaxBlock, 0);
    clipbuf_.assign(kMaxBlock, 0);
    for (auto *v : { &x_, &pre_, &prem_, &tmp_, &win_, &wout_, &gm_, &out_l_, &out_r_, &sib_buf_ }) v->assign(kMaxBlock, 0.0f);
    ch_x_.assign(static_cast<size_t>(kMaxTracks) * kMaxBlock, 0.0f);
    ch_dsp_ptr_.assign(kMaxTracks, nullptr);
    delay_cap_ = (c.sample_rate / 2u) + 8u; /* >= 500.0 ms sample-accurate Alignment Delay per channel */
    delay_pool_.assign(static_cast<size_t>(kMaxTracks) * delay_cap_, 0.0f);
    acc_.assign(static_cast<size_t>(kAccCount + kBusCount * 2u) * kMaxBlock, 0.0f);
    cl_out_kind_.assign(kMaxIo, 0u);
    hw_out_kind_.assign(kMaxIo, 0u);
    cl_in_ptr_.resize(kMaxIo);
    cl_out_ptr_.resize(kMaxIo);
    for (uint32_t ch = 0; ch < kMaxIo; ++ch) {
        cl_in_ptr_[ch] = cl_in_.data() + static_cast<size_t>(ch) * kMaxBlock;
        cl_out_ptr_[ch] = cl_out_.data() + static_cast<size_t>(ch) * kMaxBlock;
    }
    aux_g_.assign(static_cast<size_t>(kMaxTracks) * kAux, 0.0f);
    for (uint32_t i = 0; i < kMaxTracks; ++i)
        for (uint32_t k = 0; k < kAux; ++k) aux_g_[i * kAux + k] = db_to_gain(tracks_[i]->aux_db[k].load());
    mute_g_.assign(kMaxTracks, 1.0f);
    for (uint32_t i = 0; i < kMaxTracks; ++i) mute_g_[i] = tracks_[i]->p.mute.load() ? 0.0f : 1.0f;
    tandem_g_.assign(kMaxTracks, 1.0f);
    for (uint32_t i = 0; i < kMaxTracks; ++i) tandem_g_[i] = db_to_gain(tandem_.rt_comp_db(i));
    tb_gain_ = stage_tb_active_.load(std::memory_order_relaxed) ? 1.0f : 0.0f;
    tb_osc_phase_ = 0.0f;
    for (uint32_t b = 0; b < kBusCount; ++b) {
        bus_g_[b] = buses_[b]->mute.load() ? 0.0f : db_to_gain(buses_[b]->level_db.load());
        buses_[b]->comp_dsp.prepare(c.sample_rate);
    }
    automixer_.prepare(c.sample_rate);
    ducker_.prepare(c.sample_rate);
    fin_pgm_.prepare(c.sample_rate);
    fin_clean_.prepare(c.sample_rate);
    r128_pgm_.prepare(c.sample_rate);
    r128_clean_.prepare(c.sample_rate);
    for (auto &fx : fx_dsp_) fx.prepare(c.sample_rate);
    const uint32_t xfl = c.sample_rate >= 96000u ? 480u : 240u;
    av_dly_pgm_.init(131072u, xfl);
    av_dly_clean_.init(131072u, xfl);
    tally_lipsync_.prepare_f32(c.sample_rate, 2u, 10u);
    afv_tally_.prepare(c.sample_rate);
    if (!cartwall_.initialized()) {
        cartwall_.init(c.sample_rate, 4096u);
        cartwall_.preload_tone_pad(0u, 880.0f, 0.25f, 2048u, lanvid::audio::PadMode::OneShot, 0x22C55EFFu, "Jingle 1");
        cartwall_.preload_tone_pad(1u, 660.0f, 0.20f, 4096u, lanvid::audio::PadMode::Loop,    0x3B82F6FFu, "Bed Loop");
        cartwall_.preload_tone_pad(2u, 523.25f, 0.20f, 2048u, lanvid::audio::PadMode::Hold,   0xF59E0BFFu, "Hold FX");
        cartwall_.preload_tone_pad(lanvid::audio::kCartwallStingerIdx, 1046.5f, 0.35f, 4096u,
                                   lanvid::audio::PadMode::Stinger50, 0xEF4444FFu, "Stinger #50");
        capture_scene(0u);
        std::array<float, kMaxTracks> s1_f{};
        std::array<float, kMaxTracks> s1_p{};
        for (uint32_t i = 0u; i < kMaxTracks; ++i) { s1_f[i] = -6.0f; s1_p[i] = (i % 2u == 0u) ? -0.25f : 0.25f; }
        scene_morph_.store_scene(1u, s1_f.data(), s1_p.data(), kMaxTracks);
    }
    av_eff_samples_.store(0u, std::memory_order_relaxed);
    av_base_lat_ns_.store(0, std::memory_order_relaxed);
    av_total_lat_ns_.store(0, std::memory_order_relaxed);
    av_vid_lat_ns_.store(0, std::memory_order_relaxed);
    av_sample_seq_ = 0u;
    hs_latched_b_.fill(false);
    hs_bad_samps_.fill(0u);
    hs_mix_.fill(0.0f);
    for (uint32_t ti = 0; ti < kMaxTracks; ++ti) {
        Track &t = *tracks_[ti];
        if (!t.play.ready()) t.play.init(kRingFrames);
        if (!t.rec.ready()) t.rec.init(kRecRingFrames);
        t.play.clear();
        t.rec.clear();
        t.strip.prepare(c.sample_rate, delay_pool_.data() + static_cast<size_t>(ti) * delay_cap_, delay_cap_);
        hs_seen_reset_[ti] = t.failover_reset_gen.load(std::memory_order_relaxed);
    }
    for (auto &r : bus_rec_) r.clear();
    master_g_ = master_mute.load() ? 0.0f : db_to_gain(master_db.load());
    rt_rate_ = c.sample_rate;
    xf_len_ = c.sample_rate >= 96000u ? 480u : 240u;
    xf_on_ = false;
    xf_pos_ = 0u;
    xf_busy_ = false;
    {
        std::lock_guard<std::mutex> g(route_m_);
        const int p = pending_.exchange(-1);
        if (p >= 0) { cur_.store(p); ack_seq_.store(plans_[static_cast<size_t>(p)].seq); }
        prev_.store(-1);
    }
    state_ = static_cast<uint8_t>(TransportState::Stopped);
    run_state_ = state_.load();
    rt_state_ = state_.load();
    rt_clock_mode_.store(static_cast<uint8_t>(c.clock), std::memory_order_relaxed);
    rt_prev_run_ = 0u;
    req_ = ReqNone;
    locate_pending_ = false;
    position_ = 0u;
    rt_blocks_ = 0u;
    cap_on_ = false;
    cap_ack_ = false;
    cap_frames_ = 0u;
    for (auto &w : cap_set_) w.store(0u);
    disk_underruns_ = rec_overruns_ = late_blocks_ = recorded_frames_ = 0u;
    disk_max_ns_ = 0;
    worst_ns_ = 0;
    if (c.crosslink) {
        if (!cl_.open(c.cl_slot)) { err = "CrossLink slot '" + c.cl_slot + "' could not be mapped"; return false; }
        update_routing();
    }
    av_slot_active_ = resolved_av_shm_slot();
    if (c.av_shm && av_shm_.open_slot(av_slot_active_.c_str(), true)) {
        av::ChronoAvShmBlock *ab = av_shm_.block();
        ab->sample_rate.store(c.sample_rate, std::memory_order_release);
#if defined(_WIN32)
        const uint32_t pid = static_cast<uint32_t>(GetCurrentProcessId());
#else
        const uint32_t pid = static_cast<uint32_t>(::getpid());
#endif
        ab->producer_pid.store(pid, std::memory_order_release);
        ab->producer_heartbeat_ns.store(mono_ns(), std::memory_order_release);
    }
    quit_ = false;
    running_ = true;
    disk_th_ = std::thread([this]() { disk_main(); });
    if (c.clock == ClockMode::Hybrid) {
        io::DeviceConfig d;
        d.name = c.device;
        d.input = c.input_ep;
        d.output = c.output_ep;
        d.use_split_endpoints = c.use_split_io;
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
        /* Smart Anti-Feedback: mute HW Out ONLY when WASAPI Loopback captures the SAME endpoint as Output! */
        loopback_anti_feedback_.store(dev_.is_loopback_same_as_output(), std::memory_order_release);
    } else if (c.clock == ClockMode::PureEngine) {
        loopback_anti_feedback_.store(false, std::memory_order_release);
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
    if (state_.load() != static_cast<uint8_t>(TransportState::Stopped)) {
        stop_transport();
        for (int i = 0; i < 400 && state_.load() != static_cast<uint8_t>(TransportState::Stopped); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    quit_ = true;
    if (clock_th_.joinable()) clock_th_.join();
    dev_.stop();
    dev_.close();
    if (disk_th_.joinable()) disk_th_.join();
    cl_.idle();
    cl_.close();
    if (av_shm_.is_open()) {
        av_shm_.block()->producer_pid.store(0u, std::memory_order_release);
        av_shm_.close();
    }
    tally_poller_.close();
    {
        std::lock_guard<std::mutex> g(route_m_);
        running_ = false;
        const int p = pending_.exchange(-1);
        if (p >= 0) { cur_.store(p); ack_seq_.store(plans_[static_cast<size_t>(p)].seq); }
        prev_.store(-1);
        if (dirty_) (void)commit_locked();
    }
    touch();
}

bool Engine::power_off(std::string &why) {
    if (!guard("stop")) { why = "ON AIR: release the ON AIR lock to stop the engine"; return false; }
    stop();
    return true;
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
    req_pos_.store(s, std::memory_order_relaxed);
    locate_pending_.store(true, std::memory_order_release);
    req_.store(ReqLocate, std::memory_order_release);
    if (!running()) position_.store(s);
    touch();
}

int Engine::load_clips(const std::string &src, std::string &err) {
    if (transport() != TransportState::Stopped) { err = "stop the transport first"; return -1; }
    const uint32_t rate = config().sample_rate;
    int loaded = 0;
    {
        std::lock_guard<std::mutex> g(files_m_);
        for (auto &t : tracks_) { t->clip_path.clear(); t->has_clip = false; }
        clip_src_.clear();
        clip_poly_ = false;
        if (is_file(src)) {
            disk::PolyWavReader r;
            if (!r.open(src)) { err = "not a readable WAV: " + src; return 0; }
            if (r.sample_rate() != rate) { err = "file is " + std::to_string(r.sample_rate()) + " Hz, session " + std::to_string(rate) + " Hz"; return 0; }
            for (uint16_t c = 0; c < r.channels(); ++c) {
                const uint16_t m = r.map()[c];
                if (m >= 1u && m <= kMaxTracks) { tracks_[m - 1u]->clip_path = src; tracks_[m - 1u]->has_clip = true; ++loaded; }
            }
            clip_src_ = src;
            clip_poly_ = true;
        } else {
            const std::vector<std::string> files = wav_files(src);
            if (files.empty()) { err = "no .wav files in " + src; return 0; }
            int refused = 0;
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
                const std::string path = src + "/" + f;
                disk::WavReader r;
                if (!r.open(path) || r.sample_rate() != rate) { ++refused; continue; }
                tracks_[idx]->clip_path = path;
                tracks_[idx]->has_clip = true;
                ++loaded;
            }
            if (refused > 0) err = std::to_string(refused) + " file(s) not readable or not at " + std::to_string(rate) + " Hz";
            clip_src_ = src;
        }
    }
    update_routing();
    touch();
    return loaded;
}

void Engine::clear_clips() {
    if (transport() != TransportState::Stopped) return;
    {
        std::lock_guard<std::mutex> g(files_m_);
        for (auto &t : tracks_) { t->clip_path.clear(); t->has_clip = false; }
        clip_src_.clear();
        clip_poly_ = false;
    }
    update_routing();
    touch();
}

std::string Engine::clip_name(uint32_t t) const {
    if (t >= kMaxTracks) return std::string();
    std::lock_guard<std::mutex> g(files_m_);
    const std::string &p = tracks_[t]->clip_path;
    const size_t k = p.find_last_of("/\\");
    std::string n = k == std::string::npos ? p : p.substr(k + 1u);
    if (clip_poly_ && !n.empty()) n += " #" + std::to_string(t + 1u);
    return n;
}

std::string Engine::clip_source() const {
    std::lock_guard<std::mutex> g(files_m_);
    return clip_src_;
}

std::string Engine::last_recording() const {
    std::lock_guard<std::mutex> g(rec_m_);
    return last_rec_path_;
}

void Engine::wait_rt_state(uint8_t s) {
    const uint64_t b0 = rt_blocks_.load();
    for (int i = 0; i < 2000 && rt_state_.load(std::memory_order_acquire) != s; ++i) {
        if (i > 200 && rt_blocks_.load() == b0) break;
        std::this_thread::sleep_for(std::chrono::microseconds(500));
    }
}

/* ------------------------------------------- disk thread ------------------------------------------- */

/*
 * Capture: the audio thread writes every source of the capture set into its ring in every block (whole blocks only,
 * so all rings stay aligned; cap_frames_ counts them). The disk thread moves frames out in the same order for every
 * channel: into the RAM pre-roll while no recording is open, into the recorder sinks while one is. The audio thread
 * marks the capture frame index where Recording started (rec_start_mark_) and ended (rec_end_mark_); the recording
 * is [start - pre-roll, end), so pre-roll and live audio join without a gap or an overlap.
 */
struct Engine::Recorder {
    std::vector<uint16_t> set;            /* sources: 0..255 tracks, 256 + k extra */
    std::vector<SampleRing *> rings;
    uint64_t consumed = 0u;               /* capture frames taken out of the rings */
    /* pre-roll: packed 24-bit interleaved frames */
    std::unique_ptr<uint8_t[]> pr;
    uint64_t pr_cap = 0u;                 /* frames */
    uint64_t pr_w = 0u;                   /* frames ever written (the newest is pr_w - 1) */
    double pr_sec_req = -1.0;
    uint32_t rate = 48000u;
    /* sinks */
    bool open = false;
    RecFormat fmt = RecFormat::PolyWav;
    disk::PolyWavWriter poly;
    std::vector<std::unique_ptr<disk::WavWriter>> mono;
    disk::PolyMirror mirror;
    bool mirror_on = false;
    std::string path;
    uint64_t file_frames = 0u, pr_written = 0u;
    bool failed = false;
    /* scratch */
    std::vector<int32_t> deint, inter;
    std::vector<int32_t *> dptr;
    /* write rate */
    uint64_t rate_bytes0 = 0u;
    int64_t rate_t0 = 0;
    double mb_s = 0.0;

    uint32_t nch() const { return static_cast<uint32_t>(set.size()); }

    void alloc_scratch() {
        deint.assign(static_cast<size_t>(nch()) * kCapChunk, 0);
        inter.assign(static_cast<size_t>(nch()) * kCapChunk, 0);
        dptr.resize(nch());
        for (uint32_t c = 0; c < nch(); ++c) dptr[c] = deint.data() + static_cast<size_t>(c) * kCapChunk;
    }
    void alloc_preroll(double sec, uint32_t sr) {
        pr_sec_req = sec;
        rate = sr;
        pr.reset();
        pr_cap = 0u;
        pr_w = 0u;
        if (sec <= 0.0 || nch() == 0u) return;
        uint64_t frames = static_cast<uint64_t>(sec * sr);
        frames = std::min<uint64_t>(frames, kPrerollBudget / (static_cast<uint64_t>(nch()) * 3u));
        if (frames == 0u) return;
        pr.reset(new (std::nothrow) uint8_t[frames * nch() * 3u]); /* pages are touched as the pre-roll fills */
        if (pr) pr_cap = frames;
    }
    uint64_t pr_fill() const { return std::min(pr_w, pr_cap); }
    /* k frames are available in every ring: read them (deinterleaved + interleaved) */
    void take(uint32_t k) {
        for (uint32_t c = 0; c < nch(); ++c) rings[c]->read(dptr[c], k);
        const uint32_t n = nch();
        for (uint32_t c = 0; c < n; ++c) {
            const int32_t *s = dptr[c];
            int32_t *d = inter.data() + c;
            for (uint32_t i = 0; i < k; ++i) d[static_cast<size_t>(i) * n] = s[i];
        }
        consumed += k;
    }
    void to_preroll(uint32_t k) {
        if (pr_cap == 0u) return;
        const uint32_t n = nch();
        const size_t fb = static_cast<size_t>(n) * 3u;
        for (uint32_t i = 0; i < k; ++i) {
            uint8_t *d = pr.get() + static_cast<size_t>((pr_w + i) % pr_cap) * fb;
            const int32_t *s = inter.data() + static_cast<size_t>(i) * n;
            for (uint32_t c = 0; c < n; ++c, d += 3) {
                const uint32_t v = static_cast<uint32_t>(s[c]);
                d[0] = static_cast<uint8_t>(v); d[1] = static_cast<uint8_t>(v >> 8); d[2] = static_cast<uint8_t>(v >> 16);
            }
        }
        pr_w += k;
    }
    bool sink(const int32_t *frames, uint32_t k, int32_t *const *planar) {
        bool ok = true;
        if (fmt == RecFormat::PolyWav) ok = poly.write_frames(frames, k);
        else
            for (uint32_t c = 0; c < nch(); ++c) {
                if (planar != nullptr) ok = mono[c]->write(planar[c], k) && ok;
                else {
                    std::vector<int32_t> tmp(k);
                    for (uint32_t i = 0; i < k; ++i) tmp[i] = frames[static_cast<size_t>(i) * nch() + c];
                    ok = mono[c]->write(tmp.data(), k) && ok;
                }
            }
        file_frames += k;
        if (!ok) failed = true;
        return ok;
    }
    /* the newest `frames` of the pre-roll into the sinks */
    void flush_preroll(uint64_t frames) {
        frames = std::min(frames, pr_fill());
        const uint32_t n = nch();
        std::vector<int32_t> buf(static_cast<size_t>(n) * kCapChunk);
        uint64_t f = pr_w - frames;
        while (f < pr_w) {
            const uint32_t k = static_cast<uint32_t>(std::min<uint64_t>(kCapChunk, pr_w - f));
            for (uint32_t i = 0; i < k; ++i) {
                const uint8_t *s = pr.get() + static_cast<size_t>((f + i) % pr_cap) * n * 3u;
                int32_t *d = buf.data() + static_cast<size_t>(i) * n;
                for (uint32_t c = 0; c < n; ++c, s += 3)
                    d[c] = static_cast<int32_t>(static_cast<uint32_t>(s[0]) << 8 | static_cast<uint32_t>(s[1]) << 16 | static_cast<uint32_t>(s[2]) << 24) >> 8;
            }
            sink(buf.data(), k, nullptr);
            f += k;
        }
        pr_written = frames;
    }
};

void Engine::disk_main() {
    Recorder R;
    std::vector<int32_t> buf(kDiskChunk);
    std::vector<std::unique_ptr<disk::WavReader>> readers(kMaxTracks);
    std::unique_ptr<disk::PolyWavReader> poly_reader;
    std::vector<int32_t> pbuf;                    /* poly playback: [channel][kDiskChunk] */
    std::vector<int32_t *> pptr;
    std::vector<int> pmap;                        /* poly channel -> track (-1 none) */

    auto ring_of = [this](uint16_t src) -> SampleRing * { return src < kMaxTracks ? &tracks_[src]->rec : &bus_rec_[src - kMaxTracks]; };
    auto desired_set = [this]() {
        std::vector<uint16_t> v;
        for (uint16_t i = 0; i < kMaxTracks; ++i) if (tracks_[i]->arm.load()) v.push_back(i);
        const SessionConfig c = config();
        if (c.rec_pgm) { v.push_back(static_cast<uint16_t>(kMaxTracks + 0u)); v.push_back(static_cast<uint16_t>(kMaxTracks + 1u)); }
        if (c.rec_clean) { v.push_back(static_cast<uint16_t>(kMaxTracks + 2u)); v.push_back(static_cast<uint16_t>(kMaxTracks + 3u)); }
        return v;
    };
    auto wait_cap_ack = [this](bool v) {
        const uint64_t b0 = rt_blocks_.load();
        for (int i = 0; i < 2000 && cap_ack_.load(std::memory_order_acquire) != v; ++i) {
            if (i > 100 && rt_blocks_.load() == b0) break; /* no audio thread running */
            std::this_thread::sleep_for(std::chrono::microseconds(500));
        }
    };
    /* (re)builds the capture set while capture is off; the pre-roll restarts */
    auto set_capture = [&](const std::vector<uint16_t> &want, double pr_sec, uint32_t rate) {
        cap_on_.store(false, std::memory_order_release);
        wait_cap_ack(false);
        for (uint16_t s : R.set) ring_of(s)->clear();
        for (uint16_t s : want) ring_of(s)->clear();
        R.set = want;
        R.rings.clear();
        for (uint16_t s : want) R.rings.push_back(ring_of(s));
        std::array<uint64_t, 5> bits{};
        for (uint16_t s : want) bits[s >> 6u] |= 1ull << (s & 63u);
        for (size_t i = 0; i < 5; ++i) cap_set_[i].store(bits[i], std::memory_order_relaxed);
        cap_frames_.store(0u, std::memory_order_relaxed);
        R.consumed = 0u;
        R.alloc_scratch();
        R.alloc_preroll(pr_sec, rate);
        cap_on_.store(!want.empty(), std::memory_order_release);
        if (!want.empty()) wait_cap_ack(true);
    };
    /* frames readable from every ring (aligned), at most `limit` */
    auto avail = [&](uint64_t limit) -> uint32_t {
        uint64_t a = limit;
        for (SampleRing *r : R.rings) a = std::min<uint64_t>(a, r->available());
        return static_cast<uint32_t>(std::min<uint64_t>(a, kCapChunk));
    };
    int64_t space_t0 = 0;
    uint32_t seen_probe_gen = 0u;
    uint64_t cached_free_bytes = 0u;
    auto query_free_bytes = [&](const std::string &rec_dir) -> uint64_t {
        std::error_code ec;
        std::filesystem::path probe = rec_dir.empty()
            ? lanvid::fs::utf8_to_path(lanvid::fs::user_documents_dir("BroadcastDAW/Recordings"))
            : lanvid::fs::utf8_to_path(rec_dir);
        while (!probe.empty() && !std::filesystem::exists(probe, ec)) {
            const auto par = probe.parent_path();
            if (par == probe) break;
            probe = par;
        }
        if (probe.empty()) probe = std::filesystem::current_path(ec);
#if defined(_WIN32)
        ULARGE_INTEGER avail_caller{}, total_b{}, free_b{};
        const std::wstring wprobe = probe.wstring();
        if (!wprobe.empty() && GetDiskFreeSpaceExW(wprobe.c_str(), &avail_caller, &total_b, &free_b) != 0) {
            return static_cast<uint64_t>(avail_caller.QuadPart);
        }
#endif
        const auto sp = std::filesystem::space(probe, ec);
        return ec ? cached_free_bytes : sp.available;
    };
    auto publish_rec = [&](bool force) {
        const int64_t now = mono_ns();
        const uint32_t cur_probe = disk_probe_gen_.load(std::memory_order_acquire);
        const bool probe_due = (cur_probe != seen_probe_gen);
        if (!force && !probe_due && now - R.rate_t0 < 250000000LL) return;
        if (R.rate_t0 != 0 && now > R.rate_t0) {
            const uint64_t b = R.open && R.fmt == RecFormat::PolyWav ? R.poly.data_bytes() : R.file_frames * R.nch() * 3u;
            R.mb_s = static_cast<double>(b - std::min(b, R.rate_bytes0)) / (static_cast<double>(now - R.rate_t0) / 1e9) / 1e6;
            R.rate_bytes0 = b;
        }
        R.rate_t0 = now;
        const SessionConfig c_now = config();
        if (force || probe_due || space_t0 == 0 || now - space_t0 >= 1000000000LL) {
            space_t0 = now;
            seen_probe_gen = cur_probe;
            cached_free_bytes = query_free_bytes(c_now.rec_dir);
        }
        const uint64_t low_lim = low_disk_limit_bytes_.load(std::memory_order_relaxed);
        std::lock_guard<std::mutex> g(rec_m_);
        RecorderStatus &s = rec_status_;
        s.active = R.open;
        s.channels = R.nch();
        s.preroll_sec = R.rate != 0u ? static_cast<double>(R.pr_cap) / R.rate : 0.0;
        s.preroll_fill_sec = R.rate != 0u ? static_cast<double>(R.pr_fill()) / R.rate : 0.0;
        s.disk_free_bytes = cached_free_bytes;
        s.disk_low_limit_bytes = low_lim;
        const uint64_t usable_bytes = cached_free_bytes > low_lim ? (cached_free_bytes - low_lim) : 0u;
        const uint32_t eff_ch = R.nch() > 0u ? R.nch() : 1u;
        if (c_now.sample_rate > 0u) {
            const double bps = static_cast<double>(eff_ch) * static_cast<double>(c_now.sample_rate) * (c_now.rec_bits == 32u ? 4.0 : 3.0);
            s.disk_rem_sec = bps > 0.0 ? static_cast<double>(usable_bytes) / bps : 0.0;
            s.disk_warn = (s.disk_low_safe_stop || cached_free_bytes < low_lim || s.disk_rem_sec < 120.0)
                              ? 2u
                              : (s.disk_rem_sec < 600.0 ? 1u : 0u);
        } else {
            s.disk_rem_sec = 0.0;
            s.disk_warn = s.disk_low_safe_stop ? 2u : 0u;
        }
        if (R.open) {
            s.format = R.fmt == RecFormat::PolyWav ? "Poly-WAV RF64" : "Mono WAV";
            s.primary_path = R.path;
            s.frames = R.file_frames;
            s.bytes = R.fmt == RecFormat::PolyWav ? R.poly.data_bytes() : R.file_frames * R.nch() * 3u;
            s.mb_s = R.mb_s;
            s.max_chunk_ms = R.fmt == RecFormat::PolyWav ? static_cast<double>(R.poly.max_block_ns()) / 1e6 : s.max_chunk_ms;
            s.preroll_written_sec = R.rate != 0u ? static_cast<double>(R.pr_written) / R.rate : 0.0;
            s.mirror_on = R.mirror_on;
            s.mirror_ok = !R.mirror_on || !R.mirror.degraded();
            s.mirror_dropped = R.mirror.dropped_blocks();
            s.mirror_max_chunk_ms = static_cast<double>(R.mirror.max_block_ns()) / 1e6;
            s.failed = R.failed || R.poly.failed();
        } else {
            s.mb_s = 0.0;
        }
    };
    auto open_sinks = [&](uint64_t time_ref) {
        const SessionConfig c = config();
        R.fmt = c.rec_format;
        R.file_frames = 0u;
        R.pr_written = 0u;
        R.failed = false;
        R.mirror_on = false;
        R.mono.clear();
        if (R.nch() == 0u || c.rec_dir.empty()) return false;
        auto src_code = [](uint16_t s) -> uint16_t {
            if (s < kMaxTracks) return static_cast<uint16_t>(s + 1u);
            static const uint16_t ex[4] = { disk::kMapPgmL, disk::kMapPgmR, disk::kMapCleanL, disk::kMapCleanR };
            return ex[s - kMaxTracks];
        };
        if (R.fmt == RecFormat::PolyWav) {
            disk::PolyFormat f;
            f.sample_rate = c.sample_rate;
            f.bits = c.rec_bits;
            for (uint16_t s : R.set) f.map.push_back(src_code(s));
            f.bext.description = "BroadcastDAW black box, " + std::to_string(R.nch()) + " channels";
            f.bext.time_reference = time_ref;
            const std::string name = "/blackbox_" + stamp() + ".wav";
            R.path = c.rec_dir + name;
            if (!R.poly.open(R.path, f)) return false;
            if (!c.mirror_dir.empty() && R.mirror.start(c.mirror_dir + name, f, disk::PolyWavWriter::kDefaultBlock)) {
                R.mirror_on = true;
                R.poly.set_block_sink([&R](const uint8_t *p, size_t n) { R.mirror.push(p, n); });
            } else {
                R.poly.set_block_sink(nullptr);
            }
        } else {
            uint32_t opened = 0u;
            for (uint16_t s : R.set) {
                char nm[64];
                if (s < kMaxTracks) std::snprintf(nm, sizeof(nm), "/track_%03u.wav", s + 1u);
                else std::snprintf(nm, sizeof(nm), "/%s.wav", s == kMaxTracks ? "pgm_L" : s == kMaxTracks + 1u ? "pgm_R" : s == kMaxTracks + 2u ? "clean_L" : "clean_R");
                auto w = std::make_unique<disk::WavWriter>();
                disk::BextInfo b;
                b.description = s < kMaxTracks ? "BroadcastDAW track " + std::to_string(s + 1u) : std::string("BroadcastDAW bus");
                b.time_reference = time_ref;
                if (w->open(c.rec_dir + nm, c.sample_rate, c.rec_bits, b)) ++opened;
                R.mono.push_back(std::move(w));
            }
            R.path = c.rec_dir;
            if (opened == 0u) return false;
        }
        R.open = true;
        rec_files_ = R.fmt == RecFormat::PolyWav ? 1u : R.nch();
        {
            std::lock_guard<std::mutex> g(rec_m_);
            last_rec_path_ = R.path;
            rec_status_.max_chunk_ms = 0.0;
        }
        return true;
    };
    auto close_sinks = [&]() {
        if (!R.open) return;
        if (R.fmt == RecFormat::PolyWav) {
            if (!R.poly.close()) R.failed = true;
            if (R.mirror_on) R.mirror.stop();
        } else {
            for (auto &w : R.mono) if (w) w->close();
            R.mono.clear();
        }
        publish_rec(true);
        R.open = false;
        rec_files_ = 0u;
        publish_rec(true);
    };
    /* move capture frames until `consumed` reaches `until` (or all available), into the pre-roll or the sinks */
    auto drain = [&](uint64_t until, bool to_file) -> bool {
        bool any = false;
        for (;;) {
            const uint64_t lim = until > R.consumed ? until - R.consumed : 0u;
            const uint32_t k = avail(lim);
            if (k == 0u) break;
            R.take(k);
            if (to_file) R.sink(R.inter.data(), k, R.dptr.data());
            else R.to_preroll(k);
            any = true;
        }
        return any;
    };

    auto prepare_play = [&](uint64_t pos) {
        std::lock_guard<std::mutex> g(files_m_);
        poly_reader.reset();
        for (uint32_t i = 0; i < kMaxTracks; ++i) {
            Track &t = *tracks_[i];
            t.play.clear();
            t.clip_eof = false;
            readers[i].reset();
        }
        if (clip_poly_) {
            poly_reader = std::make_unique<disk::PolyWavReader>();
            if (!poly_reader->open(clip_src_)) { poly_reader.reset(); for (auto &t : tracks_) t->clip_eof = true; return; }
            poly_reader->seek(pos);
            const uint16_t n = poly_reader->channels();
            pbuf.assign(static_cast<size_t>(n) * kDiskChunk, 0);
            pptr.assign(n, nullptr);
            pmap.assign(n, -1);
            for (uint16_t c = 0; c < n; ++c) {
                const uint16_t m = poly_reader->map()[c];
                if (m >= 1u && m <= kMaxTracks && tracks_[m - 1u]->has_clip.load()) { pmap[c] = m - 1; pptr[c] = pbuf.data() + static_cast<size_t>(c) * kDiskChunk; }
            }
            return;
        }
        for (uint32_t i = 0; i < kMaxTracks; ++i) {
            Track &t = *tracks_[i];
            if (!t.has_clip.load()) continue;
            readers[i] = std::make_unique<disk::WavReader>();
            if (!readers[i]->open(t.clip_path)) { readers[i].reset(); t.clip_eof = true; continue; }
            readers[i]->seek(pos);
        }
    };
    auto fill = [&](bool full) {
        bool any = false;
        if (poly_reader) {
            for (;;) {
                uint64_t space = kDiskChunk;
                for (size_t c = 0; c < pmap.size(); ++c) if (pmap[c] >= 0) space = std::min<uint64_t>(space, tracks_[static_cast<size_t>(pmap[c])]->play.space());
                if (space < kDiskChunk / 2u) break;
                const uint32_t k = poly_reader->read(pptr.data(), static_cast<uint32_t>(space));
                for (size_t c = 0; c < pmap.size(); ++c) if (pmap[c] >= 0 && k != 0u) tracks_[static_cast<size_t>(pmap[c])]->play.write(pptr[c], k);
                any = any || k != 0u;
                if (k == 0u || poly_reader->remaining() == 0u) {
                    for (size_t c = 0; c < pmap.size(); ++c) if (pmap[c] >= 0) tracks_[static_cast<size_t>(pmap[c])]->clip_eof.store(true, std::memory_order_release);
                    poly_reader.reset();
                    break;
                }
                if (!full) break;
            }
            return any;
        }
        for (uint32_t i = 0; i < kMaxTracks; ++i) {
            if (!readers[i]) continue;
            Track &t = *tracks_[i];
            while (t.play.space() >= kDiskChunk) {
                const uint32_t k = readers[i]->read(buf.data(), kDiskChunk);
                if (k != 0u) t.play.write(buf.data(), k);
                any = any || k != 0u;
                if (k == 0u || readers[i]->remaining() == 0u) { t.clip_eof.store(true, std::memory_order_release); readers[i].reset(); break; }
                if (!full) break;
            }
        }
        return any;
    };

    {
        const SessionConfig c = config();
        set_capture(desired_set(), c.preroll_sec, c.sample_rate);
    }
    int64_t next_set_check = 0;
    while (!quit_.load(std::memory_order_acquire)) {
        const uint8_t rq = req_.exchange(ReqNone, std::memory_order_acq_rel);
        const uint8_t st = state_.load();
        if (rq == ReqStop || rq == ReqLocate || ((rq == ReqPlay || rq == ReqRecord) && st != static_cast<uint8_t>(TransportState::Stopped))) {
            if (st != static_cast<uint8_t>(TransportState::Stopped)) {
                const bool was_rec = st == static_cast<uint8_t>(TransportState::Recording);
                const uint64_t es0 = rec_end_seq_.load(std::memory_order_acquire);
                run_state_.store(static_cast<uint8_t>(TransportState::Stopped), std::memory_order_release);
                wait_rt_state(static_cast<uint8_t>(TransportState::Stopped));
                if (was_rec && R.open) {
                    /* the recording ends exactly at the block where the audio thread left Recording */
                    const uint64_t end = rec_end_seq_.load(std::memory_order_acquire) != es0 ? rec_end_mark_.load(std::memory_order_acquire) : cap_frames_.load();
                    for (int i = 0; i < 4000 && R.consumed < end; ++i) {
                        if (!drain(end, true)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    }
                    close_sinks();
                }
                state_.store(static_cast<uint8_t>(TransportState::Stopped), std::memory_order_release);
            }
            if (rq == ReqLocate) {
                locate_pending_.store(false, std::memory_order_release);
                position_.store(req_pos_.load(std::memory_order_relaxed));
            }
            if (rq == ReqStop || rq == ReqLocate) { touch(); continue; }
        }
        if (rq == ReqPlay || rq == ReqRecord) {
            if (locate_pending_.exchange(false, std::memory_order_acq_rel))
                position_.store(req_pos_.load(std::memory_order_relaxed));
            const uint64_t pos = position_.load();
            prepare_play(pos);
            fill(true);
            if (rq == ReqRecord) {
                const SessionConfig c = config();
                cached_free_bytes = query_free_bytes(c.rec_dir);
                space_t0 = mono_ns();
                const uint64_t low_lim = low_disk_limit_bytes_.load(std::memory_order_relaxed);
                if (low_lim > 0u && cached_free_bytes < low_lim) {
                    {
                        std::lock_guard<std::mutex> g(rec_m_);
                        rec_status_.disk_low_safe_stop = true;
                        ++rec_status_.safe_stop_count;
                    }
                    state_.store(static_cast<uint8_t>(TransportState::Stopped), std::memory_order_release);
                    publish_rec(true);
                    touch();
                    continue;
                }
                const std::vector<uint16_t> want = desired_set();
                if (want != R.set || c.preroll_sec != R.pr_sec_req) set_capture(want, c.preroll_sec, c.sample_rate);
                const uint64_t ss0 = rec_start_seq_.load(std::memory_order_acquire);
                const uint64_t pr_frames = R.pr_fill();
                const bool opened = open_sinks(pos >= pr_frames ? pos - pr_frames : 0u);
                if (opened) {
                    std::lock_guard<std::mutex> g(rec_m_);
                    rec_status_.disk_low_safe_stop = false;
                }
                run_state_.store(static_cast<uint8_t>(TransportState::Recording), std::memory_order_release);
                wait_rt_state(static_cast<uint8_t>(TransportState::Recording));
                if (opened) {
                    /* everything before the start mark is pre-roll; the newest pre-roll frames lead the file */
                    const uint64_t start = rec_start_seq_.load(std::memory_order_acquire) != ss0 ? rec_start_mark_.load(std::memory_order_acquire) : cap_frames_.load();
                    for (int i = 0; i < 4000 && R.consumed < start; ++i) {
                        if (!drain(start, false)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    }
                    R.flush_preroll(R.pr_fill());
                    R.pr_w = 0u; /* the pre-roll restarts after the recording */
                }
                state_.store(static_cast<uint8_t>(TransportState::Recording), std::memory_order_release);
                publish_rec(true);
            } else {
                run_state_.store(static_cast<uint8_t>(TransportState::Playing), std::memory_order_release);
                state_.store(static_cast<uint8_t>(TransportState::Playing), std::memory_order_release);
            }
            touch();
            continue;
        }
        bool busy = false;
        const int64_t pass0 = mono_ns();
        if (st != static_cast<uint8_t>(TransportState::Stopped)) busy = fill(false);
        if (R.open) {
            busy = drain(UINT64_MAX, true) || busy;
            recorded_frames_.store(R.file_frames);
        } else if (!R.set.empty()) {
            busy = drain(UINT64_MAX, false) || busy;
        }
        /* the capture set follows the armed tracks (and the pre-roll setting) while no recording is open */
        const int64_t now = mono_ns();
        if (!R.open && now >= next_set_check) {
            next_set_check = now + 50000000LL;
            const SessionConfig c = config();
            const std::vector<uint16_t> want = desired_set();
            if (want != R.set || c.preroll_sec != R.pr_sec_req) set_capture(want, c.preroll_sec, c.sample_rate);
        }
        publish_rec(false);
        if (R.open) {
            const uint64_t low_lim = low_disk_limit_bytes_.load(std::memory_order_relaxed);
            if ((low_lim > 0u && cached_free_bytes < low_lim) || R.failed || R.poly.failed()) {
                const uint64_t es0 = rec_end_seq_.load(std::memory_order_acquire);
                run_state_.store(static_cast<uint8_t>(TransportState::Stopped), std::memory_order_release);
                wait_rt_state(static_cast<uint8_t>(TransportState::Stopped));
                const uint64_t end = rec_end_seq_.load(std::memory_order_acquire) != es0
                                         ? rec_end_mark_.load(std::memory_order_acquire)
                                         : cap_frames_.load(std::memory_order_acquire);
                if (!R.failed && !R.poly.failed()) {
                    for (int i = 0; i < 500 && R.consumed < end; ++i) {
                        if (!drain(end, true)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    }
                }
                recorded_frames_.store(R.file_frames);
                close_sinks();
                {
                    std::lock_guard<std::mutex> g(rec_m_);
                    rec_status_.disk_low_safe_stop = true;
                    ++rec_status_.safe_stop_count;
                }
                state_.store(static_cast<uint8_t>(TransportState::Stopped), std::memory_order_release);
                publish_rec(true);
                touch();
            }
        }
        const int64_t pass = mono_ns() - pass0;
        if (pass > disk_max_ns_.load(std::memory_order_relaxed)) disk_max_ns_.store(pass, std::memory_order_relaxed);
        if (!busy) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    run_state_.store(static_cast<uint8_t>(TransportState::Stopped));
    if (R.open) {
        drain(UINT64_MAX, true);
        close_sinks();
    }
    cap_on_.store(false);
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
            LV_DIAG_RECORD(0u, LV_DIAG_DOM_AUDIO_RT, LV_DIAG_EVT_XRUN, now - due, static_cast<int64_t>(period));
            LV_DIAG_COUNTER_INC(LV_DIAG_CTR_AUDIO_XRUNS);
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
    /* Measure raw hardware input peak BEFORE any track patching/faders (rt_alloc == 0) */
    float raw_pk = 0.0f;
    if (hw_in != nullptr && hw_in_ch > 0u) {
        const uint32_t scan_ch = std::min<uint32_t>(hw_in_ch, kMaxIo);
        for (uint32_t c = 0u; c < scan_ch; ++c) {
            const int32_t *lane = hw_in[c];
            if (!lane) continue;
            for (uint32_t i = 0u; i < n; ++i) {
                const float v = std::fabs(s24_to_f(lane[i]));
                if (v > raw_pk) raw_pk = v;
            }
        }
    }
    const float prev_pk = hw_in_peak_.load(std::memory_order_relaxed);
    const float smoothed_pk = (raw_pk >= prev_pk) ? raw_pk : (prev_pk * 0.90f);
    hw_in_peak_.store(smoothed_pk < 1e-6f ? 0.0f : smoothed_pk, std::memory_order_relaxed);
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
    rt_epoch_.fetch_add(1u, std::memory_order_release);
    /* Smooth Mixer Scene Morphing (0.05..10.0 s, rt_alloc == 0) */
    if (scene_morph_.is_active()) {
        if (scene_morph_.advance_block(n, rt_rate_, morph_fader_buf_.data(), morph_pan_buf_.data(), kMaxTracks)) {
            for (uint32_t ti = 0u; ti < kMaxTracks; ++ti) {
                tracks_[ti]->p.fader_db.store(morph_fader_buf_[ti], std::memory_order_relaxed);
                tracks_[ti]->p.pan.store(morph_pan_buf_[ti], std::memory_order_relaxed);
            }
        }
    }

    const uint8_t st = run_state_.load(std::memory_order_acquire);
    const bool rolling = st != static_cast<uint8_t>(TransportState::Stopped);
    const bool recording = st == static_cast<uint8_t>(TransportState::Recording);
    const bool cl = cl_.is_open();
    if (cl) cl_.read_inputs(cl_in_ptr_.data(), n);

    /* ---- plan adoption (RCU): only between crossfades ---- */
    if (!xf_on_) {
        const int p = pending_.exchange(-1, std::memory_order_acq_rel);
        if (p >= 0) {
            const int c = cur_.load(std::memory_order_relaxed);
            if (p != c) {
                const bool first_blk = (rt_blocks_.load(std::memory_order_relaxed) == 0u);
                cur_.store(p, std::memory_order_relaxed);
                ack_seq_.store(plans_[static_cast<size_t>(p)].seq, std::memory_order_release);
                const RoutingPlan &np = plans_[static_cast<size_t>(p)], &op = plans_[static_cast<size_t>(c)];
                uint32_t changed = 0u;
                for (uint32_t i = 0; i < kMaxTracks; ++i) { chg_[i] = np.ch[i] != op.ch[i] ? 1u : 0u; changed += chg_[i]; }
                for (uint32_t b = 0; b < kBusCount; ++b) { bus_chg_[b] = np.bus[b] != op.bus[b] ? 1u : 0u; changed += bus_chg_[b]; }
                plan_swaps_.fetch_add(1u, std::memory_order_relaxed);
                if (!first_blk && changed != 0u) {
                    prev_.store(c, std::memory_order_relaxed);
                    lines_faded_.fetch_add(changed, std::memory_order_relaxed);
                    xf_on_ = true;
                    xf_pos_ = 0u;
                    xf_busy_.store(true, std::memory_order_relaxed);
                } else {
                    prev_.store(-1, std::memory_order_release);
                }
            }
        }
    }
    const RoutingPlan &P = plans_[static_cast<size_t>(cur_.load(std::memory_order_relaxed))];
    const int pv = prev_.load(std::memory_order_relaxed);
    const RoutingPlan &PO = xf_on_ && pv >= 0 ? plans_[static_cast<size_t>(pv)] : P;
    const bool xf = xf_on_ && pv >= 0;
    if (xf) {
        /* raised-cosine crossfade: win + wout = 1 */
        for (uint32_t i = 0; i < n; ++i) {
            const uint32_t k = xf_pos_ + i + 1u;
            const float t = k >= xf_len_ ? 1.0f : static_cast<float>(k) / static_cast<float>(xf_len_);
            win_[i] = 0.5f - 0.5f * std::cos(3.14159265358979f * t);
            wout_[i] = 1.0f - win_[i];
        }
    }

    /* ---- capture (pre-roll / recorder): whole blocks for every source of the set, or none ---- */
    const bool capon = cap_on_.load(std::memory_order_acquire);
    uint64_t cs[5] = { 0u, 0u, 0u, 0u, 0u };
    bool capw = false;
    if (capon) {
        for (size_t i = 0; i < 5; ++i) cs[i] = cap_set_[i].load(std::memory_order_relaxed);
        capw = true;
        for (uint32_t s = 0; s < kMaxTracks + kRecExtra && capw; ++s) {
            if ((cs[s >> 6u] >> (s & 63u) & 1u) == 0u) continue;
            const SampleRing &r = s < kMaxTracks ? tracks_[s]->rec : bus_rec_[s - kMaxTracks];
            if (r.space() < n) capw = false;
        }
        if (!capw) rec_overruns_.fetch_add(1u, std::memory_order_relaxed);
    }
    if (recording && rt_prev_run_ != static_cast<uint8_t>(TransportState::Recording)) {
        rec_start_mark_.store(cap_frames_.load(std::memory_order_relaxed), std::memory_order_relaxed);
        rec_start_seq_.fetch_add(1u, std::memory_order_release);
    } else if (!recording && rt_prev_run_ == static_cast<uint8_t>(TransportState::Recording)) {
        rec_end_mark_.store(cap_frames_.load(std::memory_order_relaxed), std::memory_order_relaxed);
        rec_end_seq_.fetch_add(1u, std::memory_order_release);
    }
    rt_prev_run_ = st;
    auto cap_track = [&](uint32_t ti, const int32_t *s) {
        if (capw && (cs[ti >> 6u] >> (ti & 63u) & 1u) != 0u) tracks_[ti]->rec.write(s, n);
    };

    std::fill(cl_out_kind_.begin(), cl_out_kind_.end(), uint8_t{0});
    std::fill(hw_out_kind_.begin(), hw_out_kind_.end(), uint8_t{0});
    uint8_t used[kAccCount + kBusCount * 2u];
    std::memset(used, 0, sizeof(used));
    float *const A = acc_.data();
    auto buf = [A](uint32_t b) { return A + static_cast<size_t>(b) * kMaxBlock; };
    /* accumulate src * g (* w) into accumulator b (ARM NEON / x86 AVX2 SIMD accelerated) */
    auto acc = [&](uint32_t b, const float *src, float g, const float *w) {
        float *d = buf(b);
        if (used[b] == 0u) {
            if (w != nullptr) {
                for (uint32_t i = 0; i < n; ++i) d[i] = src[i] * g * w[i];
            } else {
#if defined(__ARM_NEON)
                uint32_t i = 0u;
                const float32x4_t vg = vdupq_n_f32(g);
                for (; i + 4u <= n; i += 4u) vst1q_f32(d + i, vmulq_f32(vld1q_f32(src + i), vg));
                for (; i < n; ++i) d[i] = src[i] * g;
#else
#if defined(DAW_HAVE_RUNTIME_AVX2)
                if (daw::simd::cpu_has_avx2_fma()) {
                    daw::simd::gain_copy_avx2(d, src, g, n);
                } else
#endif
                for (uint32_t i = 0u; i < n; ++i) d[i] = src[i] * g;
#endif
            }
            used[b] = 1u;
        } else {
            if (w != nullptr) {
                for (uint32_t i = 0; i < n; ++i) d[i] += src[i] * g * w[i];
            } else {
#if defined(__ARM_NEON)
                uint32_t i = 0u;
                const float32x4_t vg = vdupq_n_f32(g);
                for (; i + 4u <= n; i += 4u) vst1q_f32(d + i, vmlaq_f32(vld1q_f32(d + i), vld1q_f32(src + i), vg));
                for (; i < n; ++i) d[i] += src[i] * g;
#else
#if defined(DAW_HAVE_RUNTIME_AVX2)
                if (daw::simd::cpu_has_avx2_fma()) {
                    daw::simd::gain_mac_avx2(d, src, g, n);
                } else
#endif
                for (uint32_t i = 0u; i < n; ++i) d[i] += src[i] * g;
#endif
            }
        }
    };
    auto acc_ramp = [&](uint32_t b, const float *src, float g0, float g1, const float *w) {
        float *d = buf(b);
        const float dg = (g1 - g0) / static_cast<float>(n);
        const bool first = used[b] == 0u;
        for (uint32_t i = 0; i < n; ++i) {
            const float g = g0 == g1 ? g1 : g0 + dg * static_cast<float>(i + 1u);
            const float v = src[i] * g * (w != nullptr ? w[i] : 1.0f);
            d[i] = first ? v : d[i] + v;
        }
        used[b] = 1u;
    };
    /* direct-output accumulation: a lone unity source stays integer, anything else mixes in float */
    auto add_int = [n](std::vector<uint8_t> &kind, std::vector<int32_t> &oi, std::vector<float> &of, uint32_t ch, const int32_t *s) {
        int32_t *di = oi.data() + static_cast<size_t>(ch) * kMaxBlock;
        float *df = of.data() + static_cast<size_t>(ch) * kMaxBlock;
        if (kind[ch] == 0u) { std::memcpy(di, s, n * sizeof(int32_t)); kind[ch] = 1u; return; }
        if (kind[ch] == 1u) { for (uint32_t i = 0; i < n; ++i) df[i] = s24_to_f(di[i]); kind[ch] = 2u; }
        for (uint32_t i = 0; i < n; ++i) df[i] += s24_to_f(s[i]);
    };
    auto add_float = [n](std::vector<uint8_t> &kind, std::vector<int32_t> &oi, std::vector<float> &of, uint32_t ch, const float *x, const float *w) {
        int32_t *di = oi.data() + static_cast<size_t>(ch) * kMaxBlock;
        float *df = of.data() + static_cast<size_t>(ch) * kMaxBlock;
        if (kind[ch] == 1u) { for (uint32_t i = 0; i < n; ++i) df[i] = s24_to_f(di[i]); kind[ch] = 2u; }
        if (kind[ch] == 0u) {
            if (w != nullptr) for (uint32_t i = 0; i < n; ++i) df[i] = x[i] * w[i];
            else std::memcpy(df, x, n * sizeof(float));
            kind[ch] = 2u;
            return;
        }
        if (w != nullptr) for (uint32_t i = 0; i < n; ++i) df[i] += x[i] * w[i];
        else for (uint32_t i = 0; i < n; ++i) df[i] += x[i];
    };
    auto emit = [&](const Dest &d, const float *x, const float *w) {
        if (d.kind == static_cast<uint8_t>(DestKind::CrossLink) && cl && d.ch < kMaxIo) add_float(cl_out_kind_, cl_out_, cl_out_f_, d.ch, x, w);
        else if (d.kind == static_cast<uint8_t>(DestKind::Hw) && hw_out != nullptr && d.ch < hw_out_ch) add_float(hw_out_kind_, hw_out_i_, hw_out_f_, d.ch, x, w);
    };

    const bool onair = on_air_.load(std::memory_order_relaxed);
    bool any_solo = false;
    if (!onair) {
        for (uint32_t i = 0; i < kMaxTracks && !any_solo; ++i) {
            if (tracks_[i]->exists.load(std::memory_order_relaxed) &&
                tracks_[i]->p.solo.load(std::memory_order_relaxed)) {
                any_solo = true;
            }
        }
    }
    bool cue_any = false;

    /* ================================ channels (Pass A: Input, Hot-Spare A/B, Pre-Fader DSP) ================================ */
    bool any_amx = false, any_duck = false;
    std::array<float, kMaxTracks> ch_dca_db{};
    std::array<uint8_t, kMaxTracks> ch_dca_mute{};

    auto fetch_line = [&](InKind ik, uint16_t ch, bool use_clip, bool clip_ok_flag, int32_t *d) -> bool {
        if (use_clip) {
            if (clip_ok_flag) std::memcpy(d, clipbuf_.data(), n * sizeof(int32_t));
            else std::memset(d, 0, n * sizeof(int32_t));
            return true;
        }
        if (ik == InKind::Hw) {
            if (hw_in != nullptr && ch < hw_in_ch) std::memcpy(d, hw_in[ch], n * sizeof(int32_t));
            else std::memset(d, 0, n * sizeof(int32_t));
            return true;
        }
        if (ik == InKind::CrossLink && cl && ch < kMaxIo) {
            std::memcpy(d, cl_in_ptr_[ch], n * sizeof(int32_t));
            return true;
        }
        std::memset(d, 0, n * sizeof(int32_t));
        return false;
    };

    const uint64_t nle_play_pos = position_.load(std::memory_order_relaxed);
    const auto *nle_tl = rolling ? nle_timeline_rt_.load(std::memory_order_acquire) : nullptr;

    for (uint32_t ti = 0; ti < kMaxTracks; ++ti) {
        Track &t = *tracks_[ti];
        if (!t.exists.load(std::memory_order_relaxed)) {
            ch_mode_[ti] = 0u;
            ch_amx_grp_[ti] = 0u;
            ch_dsp_ptr_[ti] = nullptr;
            if (t.has_clip.load(std::memory_order_relaxed) && rolling) {
                (void)t.play.read(clipbuf_.data(), n);
            }
            continue;
        }
        const TrackCfxChainSnapshot *cfx_snap = track_cfx_rt_[ti].load(std::memory_order_acquire);
        const bool has_cfx = (cfx_snap != nullptr && !cfx_snap->slots.empty());
        const ChanRoute &r = P.ch[ti];
        const bool cx = xf && chg_[ti] != 0u;
        const ChanRoute &ro = cx ? PO.ch[ti] : r;
        const bool has_clip = t.has_clip.load(std::memory_order_relaxed);
        const bool armed = t.arm.load(std::memory_order_relaxed);
        bool clip_ok = false;
        if (has_clip && rolling) {
            const uint32_t got = t.play.read(clipbuf_.data(), n);
            if (got < n && !t.clip_eof.load(std::memory_order_acquire)) disk_underruns_.fetch_add(1u, std::memory_order_relaxed);
            clip_ok = true;
        }
        auto fetch_route_primary = [&](const ChanRoute &q, int32_t *d) -> bool {
            const auto ik = static_cast<InKind>(q.in_kind);
            const bool use_clip = has_clip && (q.vsc || (ik == InKind::None && !armed));
            return fetch_line(ik, q.in_ch, use_clip, clip_ok, d);
        };

        int32_t *s = src_.data();
        bool act_new = fetch_route_primary(r, s);
        if (nle_tl != nullptr && !armed && ti < daw::nle::kNleMaxTracks) {
            float *nl = cfx_in_l_.data();
            float *nr = cfx_in_r_.data();
            nle_tl->render_track_rt(ti, nle_play_pos, nl, nr, n);
            bool has_nle_sig = false;
            for (uint32_t i = 0u; i < n; ++i) {
                if (nl[i] != 0.0f || nr[i] != 0.0f) { has_nle_sig = true; break; }
            }
            if (has_nle_sig) {
                if (!act_new) std::memset(s, 0, static_cast<size_t>(n) * sizeof(int32_t));
                for (uint32_t i = 0u; i < n; ++i) {
                    const float m = std::clamp(0.5f * (nl[i] + nr[i]), -1.0f, 1.0f);
                    const int64_t sum = static_cast<int64_t>(s[i]) + static_cast<int64_t>(f_to_s24(m));
                    s[i] = static_cast<int32_t>(std::clamp<int64_t>(sum, -kS24Max, kS24Max));
                }
                act_new = true;
            }
        }
        if (!act_new && has_cfx) {
            std::memset(s, 0, static_cast<size_t>(n) * sizeof(int32_t));
            act_new = true;
        }
        const uint8_t tgen = t.test_gen_mode.load(std::memory_order_relaxed);
        if (tgen != 0u && !onair) {
            if (tgen == 1u) {
                const float dphi = 6.283185307179586f * 1000.0f / static_cast<float>(std::max<uint32_t>(1u, rt_rate_));
                float phi = t.test_gen_phase;
                for (uint32_t i = 0; i < n; ++i) {
                    s[i] = f_to_s24(0.12589254f * std::sin(phi));
                    phi += dphi;
                    if (phi >= 6.283185307179586f) phi -= 6.283185307179586f;
                }
                t.test_gen_phase = phi;
            } else {
                uint32_t rng = t.test_gen_rng;
                float pk = t.test_gen_pink;
                for (uint32_t i = 0; i < n; ++i) {
                    rng = rng * 1664525u + 1013904223u;
                    const float w = (static_cast<float>(static_cast<int32_t>(rng >> 8u)) / 8388608.0f) - 1.0f;
                    pk = pk * 0.92f + w * 0.08f;
                    s[i] = f_to_s24(std::clamp(pk * 0.35f, -0.5f, 0.5f));
                }
                t.test_gen_rng = rng;
                t.test_gen_pink = pk;
            }
            act_new = true;
        }
        const bool in_xf = cx && !r.input_equal(ro);
        bool act_old = false;
        if (in_xf) act_old = fetch_route_primary(ro, src2_.data());

        /* Hot-Spare Mic Failover (Primary A / Backup B with 5 ms raised-cosine crossfade) */
        const uint32_t rgen = t.failover_reset_gen.load(std::memory_order_relaxed);
        if (rgen != hs_seen_reset_[ti]) {
            hs_seen_reset_[ti] = rgen;
            hs_latched_b_[ti] = false;
            hs_bad_samps_[ti] = 0u;
        }
        const auto fm = static_cast<FailoverMode>(r.failover_mode);
        const auto bk = static_cast<InKind>(r.backup_kind);
        const bool has_backup = (bk != InKind::None && !r.vsc);
        bool act_bak = false;
        float want_b = 0.0f;
        if (fm == FailoverMode::Off || !has_backup) {
            hs_latched_b_[ti] = false;
            hs_bad_samps_[ti] = 0u;
            want_b = 0.0f;
        } else if (fm == FailoverMode::ManualB) {
            act_bak = fetch_line(bk, r.backup_ch, false, false, src_bak_.data());
            want_b = 1.0f;
        } else { /* FailoverMode::Auto */
            act_bak = fetch_line(bk, r.backup_ch, false, false, src_bak_.data());
            if (!hs_latched_b_[ti]) {
                double ea = 0.0, eb = 0.0;
                uint32_t clips_a = 0u, clips_b = 0u;
                for (uint32_t i = 0; i < n; ++i) {
                    const float fa = s24_to_f(s[i]);
                    const float fb = s24_to_f(src_bak_[i]);
                    ea += static_cast<double>(fa) * fa;
                    eb += static_cast<double>(fb) * fb;
                    if (std::fabs(fa) >= 0.998f) ++clips_a;
                    if (std::fabs(fb) >= 0.950f) ++clips_b;
                }
                const float rms_a = static_cast<float>(std::sqrt(ea / n));
                const float rms_b = static_cast<float>(std::sqrt(eb / n));
                /* Primary drops below -65 dBFS while Backup is active (> -52 dBFS), OR sustained digital clip */
                const bool drop_fail = (rms_a < 0.00056234f && rms_b > 0.00251188f);
                const bool clip_fail = (clips_a >= (n / 4u + 1u) && clips_b == 0u);
                if (drop_fail || clip_fail) {
                    hs_bad_samps_[ti] += n;
                    if (hs_bad_samps_[ti] >= std::max<uint32_t>(n, rt_rate_ / 100u)) { /* ~10 ms confirmation */
                        hs_latched_b_[ti] = true;
                        t.failover_alert.store(true, std::memory_order_relaxed);
                    }
                } else {
                    hs_bad_samps_[ti] = 0u;
                }
            }
            want_b = hs_latched_b_[ti] ? 1.0f : 0.0f;
        }
        if (hs_mix_[ti] > 0.0f && !act_bak && has_backup) {
            act_bak = fetch_line(bk, r.backup_ch, false, false, src_bak_.data());
        }
        t.failover_using_b.store(want_b > 0.5f, std::memory_order_relaxed);
        const bool hs_clean_a = (want_b == 0.0f && hs_mix_[ti] == 0.0f);

        const bool pfl = t.pfl.load(std::memory_order_relaxed), afl = t.afl.load(std::memory_order_relaxed);
        if (!act_new && !act_old && hs_clean_a) {
            cap_track(ti, s); /* zeros */
            t.meter.publish(0.0f, 0.0f, false);
            ch_mode_[ti] = 0u;
            ch_dsp_ptr_[ti] = nullptr;
            ch_amx_grp_[ti] = 0u;
            ch_duck_role_[ti] = 0u;
            continue;
        }

        /* DCA evaluation */
        const uint16_t dm = t.dca.load(std::memory_order_relaxed);
        float dca_db = 0.0f;
        bool dca_mute = false;
        for (uint32_t d = 0; d < kDca && dm != 0u; ++d) {
            if ((dm >> d & 1u) == 0u) continue;
            dca_db += dcas_[d].level_db.load(std::memory_order_relaxed);
            dca_mute = dca_mute || dcas_[d].mute.load(std::memory_order_relaxed);
        }
        ch_dca_db[ti] = dca_db;
        ch_dca_mute[ti] = dca_mute ? 1u : 0u;

        const auto imat = static_cast<InputMatrix>(r.in_matrix);
        const bool sends = r.pgm || r.clean || r.stem != 0u || r.aux_on != 0u || ro.pgm || ro.clean || ro.stem != 0u || ro.aux_on != 0u || pfl || afl;
        const float tand_db = tandem_.rt_comp_db(ti);
        const bool tand_unity = (tand_db == 0.0f && tandem_g_[ti] == 1.0f);
        const bool afv_unity = (ti >= lanvid::audio::AfvTallyController::kMaxGroups) ||
            (!afv_tally_.is_afv_active_for_group(ti) && afv_tally_.group_gain(ti) >= 0.999999f);
        const bool has_chain_fx = (ch_chain_fx_[ti].count() > 0u);
        const bool unity = !has_cfx && !has_chain_fx && !cx && hs_clean_a && tand_unity && afv_unity && (imat == InputMatrix::Mono) && t.p.unity() && t.strip.gains_at_unity() && dca_db == 0.0f && !dca_mute;

        if (unity) {
            cap_track(ti, s);
            if (r.direct.kind != static_cast<uint8_t>(DestKind::None)) {
                /* Unity Direct: 24-bit integers straight to the direct output (0 float ops, max_err == 0) */
                if (r.direct.kind == static_cast<uint8_t>(DestKind::CrossLink) && cl) add_int(cl_out_kind_, cl_out_, cl_out_f_, r.direct.ch, s);
                else if (r.direct.kind == static_cast<uint8_t>(DestKind::Hw) && hw_out != nullptr && r.direct.ch < hw_out_ch) add_int(hw_out_kind_, hw_out_i_, hw_out_f_, r.direct.ch, s);
            }
            t.gr_db.store(0.0f, std::memory_order_relaxed);
            mute_g_[ti] = 1.0f;
            ch_dsp_ptr_[ti] = nullptr;
            ch_amx_grp_[ti] = 0u;
            ch_duck_role_[ti] = 0u;
            if (!sends) {
                int32_t pk = 0;
                double e = 0.0;
                for (uint32_t i = 0; i < n; ++i) {
                    const int32_t v = s[i] < 0 ? -s[i] : s[i];
                    pk = v > pk ? v : pk;
                    e += static_cast<double>(s[i]) * s[i];
                }
                t.meter.publish(static_cast<float>(pk) * kS24Inv, static_cast<float>(std::sqrt(e / n)) * kS24Inv, pk >= kS24Max);
                ch_mode_[ti] = 0u;
                continue;
            }
            /* Fused SIMD s24_to_f + peak/RMS scan in a single pass */
            float *x = ch_x_.data() + static_cast<size_t>(ti) * kMaxBlock;
            float pk_f = 0.0f, e_f = 0.0f;
            uint32_t i = 0u;
#if defined(__ARM_NEON)
            const float32x4_t vscale = vdupq_n_f32(kS24Inv);
            float32x4_t vpk = vdupq_n_f32(0.0f), ven = vdupq_n_f32(0.0f);
            for (; i + 4u <= n; i += 4u) {
                const float32x4_t vf = vmulq_f32(vcvtq_f32_s32(vld1q_s32(s + i)), vscale);
                vst1q_f32(x + i, vf);
                vpk = vmaxq_f32(vpk, vabsq_f32(vf));
                ven = vmlaq_f32(ven, vf, vf);
            }
            pk_f = vmaxvq_f32(vpk);
            e_f = vaddvq_f32(ven);
            for (; i < n; ++i) {
                const float vf = s24_to_f(s[i]);
                x[i] = vf;
                pk_f = std::max(pk_f, std::fabs(vf));
                e_f += vf * vf;
            }
#else
#if defined(DAW_HAVE_RUNTIME_AVX2)
            if (daw::simd::cpu_has_avx2_fma()) {
                daw::simd::int24_to_f32_peak_energy_avx2(s, x, n, kS24Inv, pk_f, e_f);
            } else
#endif
            for (; i < n; ++i) {
                const float vf = s24_to_f(s[i]);
                x[i] = vf;
                pk_f = std::max(pk_f, std::fabs(vf));
                e_f += vf * vf;
            }
#endif
            t.meter.publish(pk_f, std::sqrt(e_f / static_cast<float>(n)), pk_f >= static_cast<float>(kS24Max) * kS24Inv);
            ch_mode_[ti] = 1u;
            continue;
        }

        /* Active non-unity channel: build float input (RCU crossfade + InputMatrix + Hot-Spare 5 ms cosine crossfade) */
        float *x = ch_x_.data() + static_cast<size_t>(ti) * kMaxBlock;
        if (in_xf) {
            const int32_t *so = src2_.data();
            for (uint32_t i = 0; i < n; ++i) x[i] = s24_to_f(so[i]) * wout_[i] + s24_to_f(s[i]) * win_[i];
        } else {
            for (uint32_t i = 0; i < n; ++i) x[i] = s24_to_f(s[i]);
        }

        /* Stereo / Mono / Mid-Side Input Matrix */
        if (imat != InputMatrix::Mono && !r.vsc) {
            const auto ik = static_cast<InKind>(r.in_kind);
            const uint16_t ch_even = static_cast<uint16_t>(r.in_ch & ~1u);
            const uint16_t ch_odd = static_cast<uint16_t>(std::min<uint32_t>(ch_even + 1u, kMaxIo - 1u));
            const uint16_t partner_ch = (r.in_ch == ch_even) ? ch_odd : ch_even;
            (void)fetch_line(ik, partner_ch, false, false, src_part_.data());
            const bool is_odd_track = (ti & 1u) != 0u;
            for (uint32_t i = 0; i < n; ++i) {
                const float l = (r.in_ch == ch_even) ? x[i] : s24_to_f(src_part_[i]);
                const float rr = (r.in_ch == ch_even) ? s24_to_f(src_part_[i]) : x[i];
                if (imat == InputMatrix::StereoLR) x[i] = is_odd_track ? rr : l;
                else if (imat == InputMatrix::MonoSum || imat == InputMatrix::Mid) x[i] = 0.5f * (l + rr);
                else if (imat == InputMatrix::Side) x[i] = is_odd_track ? (0.5f * (rr - l)) : (0.5f * (l - rr));
            }
        }

        /* Hot-Spare 5 ms raised-cosine crossfade Primary A <-> Backup B */
        if (!hs_clean_a) {
            const float step = 1.0f / static_cast<float>(std::max<uint32_t>(1u, xf_len_));
            float mix = hs_mix_[ti];
            for (uint32_t i = 0; i < n; ++i) {
                if (mix < want_b) mix = std::min(want_b, mix + step);
                else if (mix > want_b) mix = std::max(want_b, mix - step);
                const float w = (mix <= 0.0f) ? 0.0f : (mix >= 1.0f ? 1.0f : (0.5f - 0.5f * std::cos(3.14159265358979f * mix)));
                x[i] = x[i] * (1.0f - w) + s24_to_f(src_bak_[i]) * w;
            }
            hs_mix_[ti] = mix;
        }

        /* Capture raw input (or post-failover / post-input-xf clean input) to recorder ring */
        if (in_xf || !hs_clean_a || imat != InputMatrix::Mono) {
            for (uint32_t i = 0; i < n; ++i) src2_[i] = f_to_s24(x[i]);
            cap_track(ti, src2_.data());
        } else {
            cap_track(ti, s);
        }

        /* ChronoOS 256-ch Stagebox Preamp Auto-Compensation (-Delta analog gain, micro-ramped, 0 clicks) */
        if (!tand_unity) {
            float *tg = gm_.data();
            if (!gain_ramp(tg, n, tandem_g_[ti], db_to_gain(tand_db))) {
                for (uint32_t i = 0; i < n; ++i) x[i] *= tg[i];
            }
        }

        /* Pre-fader Broadcast DSP chain */
        bool sib_written = false;
        t.strip.process_pre(t.p, x, n, sib_buf_.data(), &sib_written);
        if (has_cfx) {
            float *in_l = cfx_in_l_.data();
            float *in_r = cfx_in_r_.data();
            float *out_l = cfx_out_l_.data();
            float *out_r = cfx_out_r_.data();
            std::memcpy(in_l, x, static_cast<size_t>(n) * sizeof(float));
            std::memcpy(in_r, x, static_cast<size_t>(n) * sizeof(float));
            for (const auto &slot : cfx_snap->slots) {
                if (!slot || !slot->inst) continue;
                float ipk = 0.0f;
                for (uint32_t i = 0u; i < n; ++i) {
                    const float a = std::max(std::fabs(in_l[i]), std::fabs(in_r[i]));
                    if (a > ipk) ipk = a;
                }
                slot->in_peak_l.store(ipk, std::memory_order_relaxed);
                slot->in_peak_r.store(ipk, std::memory_order_relaxed);

                CfxMidiEvent evs[TrackCfxSlotRt::kMidiCap]{};
                const uint32_t n_ev = slot->pop_midi_rt(evs, TrackCfxSlotRt::kMidiCap);

                if (slot->bypassed.load(std::memory_order_acquire)) {
                    slot->out_peak_l.store(ipk, std::memory_order_relaxed);
                    slot->out_peak_r.store(ipk, std::memory_order_relaxed);
                    slot->gr_db.store(0.0f, std::memory_order_relaxed);
                    slot->cpu_ns.store(0u, std::memory_order_relaxed);
                    continue;
                }

                const float *in_ptrs[2] = { in_l, in_r };
                float *out_ptrs[2] = { out_l, out_r };
                slot->inst->process_rt(in_ptrs, out_ptrs, 2u, n, ti, nullptr,
                                       &cfx_host_.cross_track_bus(), nullptr, nullptr,
                                       n_ev > 0u ? evs : nullptr, n_ev);

                float opk_l = 0.0f, opk_r = 0.0f;
                for (uint32_t i = 0u; i < n; ++i) {
                    float yl = out_l[i], yr = out_r[i];
                    if (!std::isfinite(yl)) yl = 0.0f;
                    if (!std::isfinite(yr)) yr = 0.0f;
                    out_l[i] = yl; out_r[i] = yr;
                    const float al = std::fabs(yl), ar = std::fabs(yr);
                    if (al > opk_l) opk_l = al;
                    if (ar > opk_r) opk_r = ar;
                }
                slot->out_peak_l.store(opk_l, std::memory_order_relaxed);
                slot->out_peak_r.store(opk_r, std::memory_order_relaxed);
                const float gr = (ipk > 1e-5f && opk_l < ipk) ? (20.0f * std::log10(std::max(1e-5f, opk_l) / ipk)) : 0.0f;
                slot->gr_db.store(std::clamp(gr, -36.0f, 0.0f), std::memory_order_relaxed);
                slot->cpu_ns.store(slot->inst->last_process_ns(), std::memory_order_relaxed);

                /* Lightweight 16-bin spectral energy proxy (0 heap alloc, O(n)) */
                const uint32_t step = std::max<uint32_t>(1u, n / 16u);
                for (uint32_t b = 0u; b < 16u; ++b) {
                    const uint32_t s0 = b * step;
                    float e_bin = 0.0f;
                    for (uint32_t k = 0u; k < step && (s0 + k) < n; ++k) {
                        const float v = out_l[s0 + k];
                        e_bin += v * v;
                    }
                    const float rms = std::sqrt(e_bin / static_cast<float>(step));
                    slot->rta_bins[b].store(std::clamp(rms * 2.5f, 0.0f, 1.0f), std::memory_order_relaxed);
                }

                std::memcpy(in_l, out_l, static_cast<size_t>(n) * sizeof(float));
                std::memcpy(in_r, out_r, static_cast<size_t>(n) * sizeof(float));
            }
            for (uint32_t i = 0u; i < n; ++i) x[i] = 0.5f * (in_l[i] + in_r[i]);
            cfx_host_.publish_track_spectrum_rt(ti, x, n, rt_rate_);
        }
        if (has_chain_fx) {
            float *r_tmp = pre_.data();
            std::memcpy(r_tmp, x, static_cast<size_t>(n) * sizeof(float));
            ch_chain_fx_[ti].process_stereo_rt(fx_arena_, x, r_tmp, n);
        }
        if (sib_written) {
            acc(kAccCue, sib_buf_.data(), 1.0f, nullptr);
            acc(kAccCue + 1u, sib_buf_.data(), 1.0f, nullptr);
            cue_any = true;
        }

        ch_mode_[ti] = 2u;
        ch_dsp_ptr_[ti] = x;
        ch_amx_grp_[ti] = t.p.amx_group.load(std::memory_order_relaxed);
        ch_amx_w_[ti] = t.p.amx_weight_db.load(std::memory_order_relaxed);
        ch_duck_role_[ti] = t.p.duck_role.load(std::memory_order_relaxed);
        ch_duck_bus_[ti] = t.p.duck_bus.load(std::memory_order_relaxed);
        any_amx = any_amx || (ch_amx_grp_[ti] != 0u);
        any_duck = any_duck || (ch_duck_role_[ti] != 0u);
    }

    /* ================================ Pass B: 64+ Ch Automixer & Smart Ducking Matrix ================================ */
    for (uint32_t s = 0; s < kStems && !any_duck; ++s) {
        any_duck = buses_[kBusStem0 + s]->duck_on.load(std::memory_order_relaxed);
    }
    if (any_amx) {
        automixer_.process(amx_groups_, ch_dsp_ptr_.data(), ch_amx_grp_.data(), ch_amx_w_.data(), kMaxTracks, n);
    }
    if (any_duck) {
        ducker_.process_channels(duck_buses_, ch_dsp_ptr_.data(), ch_duck_role_.data(), ch_duck_bus_.data(), kMaxTracks, n);
    }

    /* ================================ Pass C: Channel Faders, Meters & Bus Routing ================================ */
    for (uint32_t ti = 0; ti < kMaxTracks; ++ti) {
        const uint8_t mode = ch_mode_[ti];
        if (mode == 0u) continue;
        Track &t = *tracks_[ti];
        const ChanRoute &r = P.ch[ti];
        const bool cx = xf && chg_[ti] != 0u;
        const ChanRoute &ro = cx ? PO.ch[ti] : r;
        const bool pfl = t.pfl.load(std::memory_order_relaxed), afl = t.afl.load(std::memory_order_relaxed);
        float *x = ch_x_.data() + static_cast<size_t>(ti) * kMaxBlock;
        float *pre = pre_.data(), *prem = prem_.data();
        float pl = 0.0f, pr = 0.0f;
        dsp::pan_gains(t.p.pan.load(std::memory_order_relaxed), pl, pr);

        const bool need_pre_aux = ((r.aux_on & r.aux_pre) != 0u) || (cx && ((ro.aux_on & ro.aux_pre) != 0u));
        const bool unity = (mode == 1u);
        if (unity) {
            pre = x;
            prem = x;
        } else {
            if (pfl) std::memcpy(pre, x, n * sizeof(float));
            const bool mute = t.p.mute.load(std::memory_order_relaxed);
            const float m1 = mute ? 0.0f : 1.0f, m0 = mute_g_[ti];
            if (need_pre_aux) {
                if (m0 == m1) {
                    if (m1 == 1.0f) prem = x;
                    else std::memset(prem, 0, n * sizeof(float));
                } else {
                    for (uint32_t i = 0; i < n; ++i) prem[i] = x[i] * (m0 + (m1 - m0) * static_cast<float>(i + 1u) / static_cast<float>(n));
                }
            }
            mute_g_[ti] = m1;
            const bool dca_mute = ch_dca_mute[ti] != 0u;
            const float afv_mult = (ti < lanvid::audio::AfvTallyController::kMaxGroups)
                ? afv_tally_.advance_group_gain_rt(ti, n)
                : 1.0f;
            const float target = (mute || dca_mute)
                ? 0.0f
                : db_to_gain(std::min(t.p.fader_db.load(std::memory_order_relaxed) + ch_dca_db[ti], 12.0f)) * afv_mult;
            if (need_pre_aux && prem == x && (t.strip.fader_gain() != 1.0f || target != 1.0f)) {
                prem = prem_.data();
                std::memcpy(prem, x, n * sizeof(float));
            }
            t.strip.apply_fader(x, n, target);
            float pk = 0.0f;
            double e = 0.0;
            for (uint32_t i = 0; i < n; ++i) {
                const float v = std::fabs(x[i]);
                pk = v > pk ? v : pk;
                e += static_cast<double>(x[i]) * x[i];
            }
            t.meter.publish(pk, static_cast<float>(std::sqrt(e / n)), pk >= 1.0f);
            float worst_gr = std::min({ t.strip.gate_gr_db(), t.strip.comp_gr_db(), t.strip.lim_gr_db(), t.strip.deess_gr_db() });
            if (ch_amx_grp_[ti] != 0u) worst_gr = std::min(worst_gr, automixer_.channel_gain_db(ti));
            if (ch_duck_role_[ti] == static_cast<uint8_t>(dsp::DuckRole::Target))
                worst_gr = std::min(worst_gr, ducker_.bus_gr_db(ch_duck_bus_[ti]));
            t.gr_db.store(worst_gr, std::memory_order_relaxed);
        }

        const float *post = x;
        const bool sip_mute = any_solo && !t.p.solo.load(std::memory_order_relaxed);
        float *ag = aux_g_.data() + static_cast<size_t>(ti) * kAux;
        float at[kAux];
        for (uint32_t k = 0; k < kAux; ++k) at[k] = db_to_gain(t.aux_db[k].load(std::memory_order_relaxed));
        auto route_to = [&](const ChanRoute &q, const float *w, bool direct_float) {
            if (!sip_mute) {
                const uint32_t part = q.nm1 <= kMixMinus ? q.nm1 : 0u;
                if (q.pgm) { acc(accPgm(part, 0), post, pl, w); acc(accPgm(part, 1), post, pr, w); }
                if (q.clean) { acc(kAccClean, post, pl, w); acc(kAccClean + 1u, post, pr, w); }
                if (q.stem >= 1u && q.stem <= kStems) { acc(accStem(q.stem - 1u, part, 0), post, pl, w); acc(accStem(q.stem - 1u, part, 1), post, pr, w); }
            }
            for (uint32_t k = 0; k < kAux; ++k) {
                if ((q.aux_on >> k & 1u) == 0u) continue;
                acc_ramp(kAccAux + k, (q.aux_pre >> k & 1u) != 0u ? prem : post, ag[k], at[k], w);
            }
            if (direct_float && q.direct.kind != static_cast<uint8_t>(DestKind::None)) emit(q.direct, post, w);
        };
        if (cx) {
            route_to(ro, wout_.data(), true);
            route_to(r, win_.data(), true);
        } else {
            route_to(r, nullptr, !unity);
        }
        for (uint32_t k = 0; k < kAux; ++k) ag[k] = at[k];
        if (pfl) { acc(kAccCue, pre, 1.0f, nullptr); acc(kAccCue + 1u, pre, 1.0f, nullptr); cue_any = true; }
        if (afl) { acc(kAccCue, post, pl, nullptr); acc(kAccCue + 1u, post, pr, nullptr); cue_any = true; }
    }

    /* ================================ buses ================================ */
    float *g = gm_.data();
    auto bus_gain = [&](uint32_t b, float target) { return gain_ramp(g, n, bus_g_[b], target); };
    auto apply = [&](float *x, bool unit) { if (!unit) for (uint32_t i = 0; i < n; ++i) x[i] *= g[i]; };
    auto cue_bus = [&](uint32_t b, const float *l, const float *rr, bool post_level) {
        BusParams &bp = *buses_[b];
        if ((post_level ? bp.afl : bp.pfl).load(std::memory_order_relaxed)) {
            acc(kAccCue, l, 1.0f, nullptr);
            acc(kAccCue + 1u, rr != nullptr ? rr : l, 1.0f, nullptr);
            cue_any = true;
        }
    };
    auto meter2 = [&](BusParams &bp, const float *l, const float *rr) {
        float pa = 0.0f, pb = 0.0f;
        double ea = 0.0, eb = 0.0;
        for (uint32_t i = 0; i < n; ++i) {
            pa = std::max(pa, std::fabs(l[i]));
            ea += static_cast<double>(l[i]) * l[i];
            if (rr != nullptr) { pb = std::max(pb, std::fabs(rr[i])); eb += static_cast<double>(rr[i]) * rr[i]; }
        }
        bp.ml.publish(pa, static_cast<float>(std::sqrt(ea / n)), pa >= 1.0f);
        if (rr != nullptr) bp.mr.publish(pb, static_cast<float>(std::sqrt(eb / n)), pb >= 1.0f);
        else bp.mr.publish(pa, static_cast<float>(std::sqrt(ea / n)), pa >= 1.0f);
    };
    auto out_of = [&](uint32_t b, uint32_t side) { return buf(accOut(b, side)); };
    auto zero_if_unused = [&](uint32_t b) { if (used[b] == 0u) { std::memset(buf(b), 0, n * sizeof(float)); used[b] = 1u; } };

    /* 4 x Stereo Spatial FX Buses (fed from selected Aux 1..16; returns to Stems, PGM, Clean, Cue & Musician Aux/IEM) */
    for (uint32_t fx = 0; fx < kFx; ++fx) {
        const uint32_t b = kBusFx0 + fx;
        BusParams &bp = *buses_[b];
        const dsp::SpatialFxParams &fp = fx_params_[fx];
        float *ol = out_of(b, 0), *orr = out_of(b, 1);
        if (!fp.on.load(std::memory_order_relaxed)) {
            std::memset(ol, 0, n * sizeof(float));
            std::memset(orr, 0, n * sizeof(float));
            bus_gain(b, bp.mute.load(std::memory_order_relaxed) ? 0.0f : db_to_gain(bp.level_db.load(std::memory_order_relaxed)));
            bp.ml.publish(0.0f, 0.0f, false);
            bp.mr.publish(0.0f, 0.0f, false);
            continue;
        }
        const uint32_t src_aux = fp.src_aux.load(std::memory_order_relaxed) % kAux;
        zero_if_unused(kAccAux + src_aux);
        const uint8_t dsrc = fp.duck_src.load(std::memory_order_relaxed);
        const float ext_duck_gr = (dsrc >= 1u && dsrc <= dsp::kDuckBuses) ? ducker_.bus_gr_db(dsrc - 1u) : 0.0f;
        fx_dsp_[fx].process(fp, buf(kAccAux + src_aux), ol, orr, n, ext_duck_gr);
        cue_bus(b, ol, orr, false);
        const bool unit = bus_gain(b, bp.mute.load(std::memory_order_relaxed) ? 0.0f : db_to_gain(bp.level_db.load(std::memory_order_relaxed)));
        apply(ol, unit);
        apply(orr, unit);
        cue_bus(b, ol, orr, true);
        meter2(bp, ol, orr);

        const uint8_t to_st = fp.to_stem.load(std::memory_order_relaxed);
        if (to_st >= 1u && to_st <= kStems) {
            acc(accStem(to_st - 1u, 0, 0), ol, 1.0f, nullptr);
            acc(accStem(to_st - 1u, 0, 1), orr, 1.0f, nullptr);
        }
        const BusRoute &q = P.bus[b];
        const bool fx_xf = xf && bus_chg_[b] != 0u;
        const BusRoute &qo = fx_xf ? PO.bus[b] : q;
        auto send_fx = [&](const BusRoute &qq, const float *w) {
            if (qq.to_pgm) { acc(accPgm(0, 0), ol, 1.0f, w); acc(accPgm(0, 1), orr, 1.0f, w); }
            if (qq.to_clean) { acc(kAccClean, ol, 1.0f, w); acc(kAccClean + 1u, orr, 1.0f, w); }
        };
        if (fx_xf && (q.to_pgm != qo.to_pgm || q.to_clean != qo.to_clean)) {
            send_fx(qo, wout_.data());
            send_fx(q, win_.data());
        } else {
            send_fx(q, nullptr);
        }
        /* Musician Aux / IEM return sends (skip src_aux to prevent self-feedback) */
        const uint16_t amask = fp.to_aux_mask.load(std::memory_order_relaxed);
        if (amask != 0u) {
            const float ag = 0.5f * db_to_gain(fp.to_aux_db.load(std::memory_order_relaxed));
            for (uint32_t i = 0; i < n; ++i) out_r_[i] = (ol[i] + orr[i]) * ag;
            for (uint32_t k = 0; k < kAux; ++k) {
                if (k == src_aux || ((amask >> k) & 1u) == 0u) continue;
                acc(kAccAux + k, out_r_.data(), 1.0f, nullptr);
            }
        }
    }

    /* stems: level, then into the PGM partitions / Clean per their assignment */
    for (uint32_t s = 0; s < kStems; ++s) {
        const uint32_t b = kBusStem0 + s;
        BusParams &bp = *buses_[b];
        bool any = false;
        for (uint32_t p = 0; p < kParts; ++p) any = any || used[accStem(s, p, 0)] != 0u;
        float *ol = out_of(b, 0), *orr = out_of(b, 1);
        if (!any) {
            std::memset(ol, 0, n * sizeof(float));
            std::memset(orr, 0, n * sizeof(float));
            bus_gain(b, bp.mute.load(std::memory_order_relaxed) ? 0.0f : db_to_gain(bp.level_db.load(std::memory_order_relaxed)));
            bp.ml.publish(0.0f, 0.0f, false);
            bp.mr.publish(0.0f, 0.0f, false);
            continue;
        }
        /* pre-level sum for PFL */
        std::memset(ol, 0, n * sizeof(float));
        std::memset(orr, 0, n * sizeof(float));
        for (uint32_t p = 0; p < kParts; ++p) {
            if (used[accStem(s, p, 0)] == 0u) continue;
            const float *l = buf(accStem(s, p, 0)), *rr = buf(accStem(s, p, 1));
            for (uint32_t i = 0; i < n; ++i) { ol[i] += l[i]; orr[i] += rr[i]; }
        }
        cue_bus(b, ol, orr, false);
        /* v4.2 Stem Bus Glue VCA/Opto Compression + Smart Ducking (partition-coherent so Mix-Minus stays exact!) */
        const bool stem_comp = bp.comp.on.load(std::memory_order_relaxed);
        if (stem_comp) {
            (void)bp.comp_dsp.process_stereo(bp.comp, ol, orr, n, out_l_.data());
        } else {
            bp.comp_dsp.process_stereo(bp.comp, ol, orr, 0u, nullptr);
        }
        const bool stem_duck = bp.duck_on.load(std::memory_order_relaxed);
        const uint32_t s_db = bp.duck_bus.load(std::memory_order_relaxed) % dsp::kDuckBuses;
        if (stem_duck) {
            ducker_.apply_to_stereo(s_db, ol, orr, n);
        }
        const bool unit = bus_gain(b, bp.mute.load(std::memory_order_relaxed) ? 0.0f : db_to_gain(bp.level_db.load(std::memory_order_relaxed)));
        apply(ol, unit);
        apply(orr, unit);
        const BusRoute &q = P.bus[b];
        const bool sx = xf && bus_chg_[b] != 0u;
        const BusRoute &qo = sx ? PO.bus[b] : q;
        for (uint32_t p = 0; p < kParts; ++p) {
            if (used[accStem(s, p, 0)] == 0u) continue;
            float *l = buf(accStem(s, p, 0)), *rr = buf(accStem(s, p, 1));
            if (stem_comp) {
                for (uint32_t i = 0; i < n; ++i) { l[i] *= out_l_[i]; rr[i] *= out_l_[i]; }
            }
            if (stem_duck) {
                ducker_.apply_to_stereo(s_db, l, rr, n);
            }
            apply(l, unit);
            apply(rr, unit);
            auto send = [&](const BusRoute &qq, const float *w) {
                if (qq.to_pgm) { acc(accPgm(p, 0), l, 1.0f, w); acc(accPgm(p, 1), rr, 1.0f, w); }
                if (qq.to_clean) { acc(kAccClean, l, 1.0f, w); acc(kAccClean + 1u, rr, 1.0f, w); }
            };
            if (sx && (q.to_pgm != qo.to_pgm || q.to_clean != qo.to_clean)) { send(qo, wout_.data()); send(q, win_.data()); }
            else send(q, nullptr);
        }
        cue_bus(b, ol, orr, true);
        meter2(bp, ol, orr);
    }

    /* PGM = sum of the 9 partitions (fixed order); Mix-Minus k = the same sum without partition k */
    {
        float *pl = out_of(kBusPgm, 0), *pr = out_of(kBusPgm, 1);
        std::memset(pl, 0, n * sizeof(float));
        std::memset(pr, 0, n * sizeof(float));
        for (uint32_t p = 0; p < kParts; ++p) {
            if (used[accPgm(p, 0)] == 0u) continue;
            const float *l = buf(accPgm(p, 0)), *rr = buf(accPgm(p, 1));
            for (uint32_t i = 0; i < n; ++i) { pl[i] += l[i]; pr[i] += rr[i]; }
        }
        cue_bus(kBusPgm, pl, pr, false);
        const bool pgm_comp = buses_[kBusPgm]->comp.on.load(std::memory_order_relaxed);
        if (pgm_comp) {
            (void)buses_[kBusPgm]->comp_dsp.process_stereo(buses_[kBusPgm]->comp, pl, pr, n, out_l_.data());
        } else {
            buses_[kBusPgm]->comp_dsp.process_stereo(buses_[kBusPgm]->comp, pl, pr, 0u, nullptr);
        }
        const float target = master_mute.load(std::memory_order_relaxed) ? 0.0f : db_to_gain(master_db.load(std::memory_order_relaxed));
        const bool unit = gain_ramp(g, n, master_g_, target);
        std::memcpy(tmp_.data(), g, n * sizeof(float)); /* the master gain, shared with the Mix-Minus buses */
        if (pgm_comp) {
            for (uint32_t i = 0; i < n; ++i) tmp_[i] *= out_l_[i];
        }
        apply(pl, unit);
        apply(pr, unit);
        /* v4.3 Broadcast Master Finalizer (4-Band LR4 + LUFS Target Assist + 4x True-Peak Lookahead Limiter) */
        fin_pgm_.process_stereo(fin_pgm_params_, pl, pr, n);
        r128_pgm_.process_stereo(pl, pr, n, r128_reset_pgm_.load(std::memory_order_relaxed));
        cue_bus(kBusPgm, pl, pr, true);
        master_l.publish(0.0f, 0.0f, false);
        {
            float a = 0.0f, b = 0.0f;
            double ea = 0.0, eb = 0.0;
            for (uint32_t i = 0; i < n; ++i) {
                a = std::max(a, std::fabs(pl[i]));
                b = std::max(b, std::fabs(pr[i]));
                ea += static_cast<double>(pl[i]) * pl[i];
                eb += static_cast<double>(pr[i]) * pr[i];
            }
            master_l.publish(a, static_cast<float>(std::sqrt(ea / n)), a >= 1.0f);
            master_r.publish(b, static_cast<float>(std::sqrt(eb / n)), b >= 1.0f);
            buses_[kBusPgm]->ml.publish(a, static_cast<float>(std::sqrt(ea / n)), a >= 1.0f);
            buses_[kBusPgm]->mr.publish(b, static_cast<float>(std::sqrt(eb / n)), b >= 1.0f);
        }
        for (uint32_t k = 0; k < kMixMinus; ++k) {
            const uint32_t b = kBusMm0 + k;
            float *ml = out_of(b, 0), *mr = out_of(b, 1);
            std::memset(ml, 0, n * sizeof(float));
            std::memset(mr, 0, n * sizeof(float));
            for (uint32_t p = 0; p < kParts; ++p) {
                if (p == k + 1u || used[accPgm(p, 0)] == 0u) continue;
                const float *l = buf(accPgm(p, 0)), *rr = buf(accPgm(p, 1));
                for (uint32_t i = 0; i < n; ++i) { ml[i] += l[i]; mr[i] += rr[i]; }
            }
            if (!unit || pgm_comp) for (uint32_t i = 0; i < n; ++i) { ml[i] *= tmp_[i]; mr[i] *= tmp_[i]; }
            BusParams &bp = *buses_[b];
            cue_bus(b, ml, mr, false);
            const bool u2 = bus_gain(b, bp.mute.load(std::memory_order_relaxed) ? 0.0f : db_to_gain(bp.level_db.load(std::memory_order_relaxed)));
            apply(ml, u2);
            apply(mr, u2);
            cue_bus(b, ml, mr, true);
            meter2(bp, ml, mr);
        }
    }
    /* Clean Feed */
    {
        const uint32_t b = kBusClean;
        BusParams &bp = *buses_[b];
        zero_if_unused(kAccClean);
        zero_if_unused(kAccClean + 1u);
        float *ol = out_of(b, 0), *orr = out_of(b, 1);
        std::memcpy(ol, buf(kAccClean), n * sizeof(float));
        std::memcpy(orr, buf(kAccClean + 1u), n * sizeof(float));
        cue_bus(b, ol, orr, false);
        if (bp.comp.on.load(std::memory_order_relaxed)) {
            (void)bp.comp_dsp.process_stereo(bp.comp, ol, orr, n);
        } else {
            bp.comp_dsp.process_stereo(bp.comp, ol, orr, 0u, nullptr);
        }
        const bool unit = bus_gain(b, bp.mute.load(std::memory_order_relaxed) ? 0.0f : db_to_gain(bp.level_db.load(std::memory_order_relaxed)));
        apply(ol, unit);
        apply(orr, unit);
        /* v4.3 Clean Feed Master Finalizer + ITU-R BS.1770-4 / EBU R128 + 4x True-Peak */
        fin_clean_.process_stereo(fin_clean_params_, ol, orr, n);
        r128_clean_.process_stereo(ol, orr, n, r128_reset_clean_.load(std::memory_order_relaxed));
        cue_bus(b, ol, orr, true);
        meter2(bp, ol, orr);
    }
    /* Aux / IEM (strictly zero A/V lip-sync delay for live musician monitoring) */
    for (uint32_t k = 0; k < kAux; ++k) {
        const uint32_t b = kBusAux0 + k;
        BusParams &bp = *buses_[b];
        zero_if_unused(kAccAux + k);
        float *o = out_of(b, 0);
        std::memcpy(o, buf(kAccAux + k), n * sizeof(float));
        cue_bus(b, o, nullptr, false);
        const bool unit = bus_gain(b, bp.mute.load(std::memory_order_relaxed) ? 0.0f : db_to_gain(bp.level_db.load(std::memory_order_relaxed)));
        apply(o, unit);
        cue_bus(b, o, nullptr, true);
        meter2(bp, o, nullptr);
    }
    /* Cue: cued signals, or pre-A/V-delay PGM (0 samples added A/V delay + Cue Mono Check & Cue Dim -20 dB) */
    {
        const uint32_t b = kBusCue;
        BusParams &bp = *buses_[b];
        float *ol = out_of(b, 0), *orr = out_of(b, 1);
        if (cue_any) {
            std::memcpy(ol, buf(kAccCue), n * sizeof(float));
            std::memcpy(orr, buf(kAccCue + 1u), n * sizeof(float));
        } else {
            std::memcpy(ol, out_of(kBusPgm, 0), n * sizeof(float));
            std::memcpy(orr, out_of(kBusPgm, 1), n * sizeof(float));
        }
        if (cue_mono.load(std::memory_order_relaxed)) {
            for (uint32_t i = 0; i < n; ++i) {
                const float m = 0.5f * (ol[i] + orr[i]);
                ol[i] = m;
                orr[i] = m;
            }
        }
        const bool stage_tb_in = cl && tandem_.rt_stage_tb_incoming();
        float cue_target = bp.mute.load(std::memory_order_relaxed) ? 0.0f : db_to_gain(bp.level_db.load(std::memory_order_relaxed));
        if (cue_dim.load(std::memory_order_relaxed) || stage_tb_in) cue_target *= 0.10f; /* exact -20.0 dB engineering dim */
        const bool unit = bus_gain(b, cue_target);
        apply(ol, unit);
        apply(orr, unit);
        if (stage_tb_in) {
            const int32_t *tl_l = cl_in_ptr_[254], *tl_r = cl_in_ptr_[255];
            for (uint32_t i = 0; i < n; ++i) {
                ol[i]  += s24_to_f(tl_l[i]);
                orr[i] += s24_to_f(tl_r[i]);
            }
        }
        meter2(bp, ol, orr);
    }
    /* v4.3 / ARCH-03 Master A/V Lip-Sync Delay (PGM & Clean ONLY; Cue & Aux/Stage/FOH/IEM strictly 0 samples added) */
    {
        const uint32_t lim_lat = fin_pgm_.latency_samples(fin_pgm_params_);
        const int64_t base_ns = static_cast<int64_t>(std::llround(1e9 * static_cast<double>(lim_lat) / static_cast<double>(rt_rate_)));
        const bool auto_sync = av_auto_sync.load(std::memory_order_relaxed);
        int64_t vid_ns = 0;
        bool tally_fresh = tally_lipsync_.shm_fresh();
        if (tally_fresh) {
            vid_ns = static_cast<int64_t>(tally_lipsync_.video_delay_us()) * 1000LL;
        } else if (av_shm_.is_open()) {
            vid_ns = av_shm_.block()->video_pipeline_latency_ns.load(std::memory_order_acquire);
        }

        uint32_t want_av_samps = 0u;
        if (auto_sync) {
            if (tally_fresh) {
                const int64_t need_ns = std::clamp<int64_t>(vid_ns - base_ns, 0, 120000000LL);
                want_av_samps = static_cast<uint32_t>(std::llround(static_cast<double>(need_ns) * static_cast<double>(rt_rate_) * 1e-9));
                av_delay_ms.store(static_cast<float>(1000.0 * static_cast<double>(want_av_samps) / static_cast<double>(rt_rate_)), std::memory_order_relaxed);
            } else if (vid_ns > 0) {
                const int64_t need_ns = std::clamp<int64_t>(vid_ns - base_ns, 0, 1000000000LL);
                want_av_samps = static_cast<uint32_t>(std::llround(static_cast<double>(need_ns) * static_cast<double>(rt_rate_) * 1e-9));
                av_delay_ms.store(static_cast<float>(1000.0 * static_cast<double>(want_av_samps) / static_cast<double>(rt_rate_)), std::memory_order_relaxed);
            } else {
                /* Stale or absent video delay telemetry: graceful fallback to 0 ms (zero stale delay) */
                want_av_samps = 0u;
                av_delay_ms.store(0.0f, std::memory_order_relaxed);
            }
        } else {
            const float req_ms = std::clamp(av_delay_ms.load(std::memory_order_relaxed), 0.0f, 1000.0f);
            want_av_samps = static_cast<uint32_t>(std::llround(static_cast<double>(req_ms) * 0.001 * static_cast<double>(rt_rate_)));
        }
        /* Broadcast Cartwall-64 & Smart Ducking (-12 dB smooth attack/release; bit-exact bypass when idle) */
        cartwall_.process_block(out_of(kBusPgm, 0), out_of(kBusPgm, 1), n, rt_rate_);

        const bool cold_snap = (rt_blocks_.load(std::memory_order_relaxed) == 0u);
        av_dly_pgm_.process(out_of(kBusPgm, 0), out_of(kBusPgm, 1), n, want_av_samps, cold_snap);
        av_dly_clean_.process(out_of(kBusClean, 0), out_of(kBusClean, 1), n, want_av_samps, cold_snap);

        const uint32_t eff_samps = av_dly_pgm_.cur_dly;
        const int64_t av_ns = static_cast<int64_t>(std::llround(1e9 * static_cast<double>(eff_samps) / static_cast<double>(rt_rate_)));
        const int64_t tot_ns = base_ns + av_ns;
        av_eff_samples_.store(eff_samps, std::memory_order_relaxed);
        av_base_lat_ns_.store(base_ns, std::memory_order_relaxed);
        av_total_lat_ns_.store(tot_ns, std::memory_order_relaxed);
        av_vid_lat_ns_.store(vid_ns, std::memory_order_relaxed);

        if (av_shm_.is_open()) {
            av::ChronoAvShmBlock *ab = av_shm_.block();
            const float *pgm_l = out_of(kBusPgm, 0), *pgm_r = out_of(kBusPgm, 1);
            const float *cln_l = out_of(kBusClean, 0), *cln_r = out_of(kBusClean, 1);
            const float *st_l[kStems], *st_r[kStems];
            for (uint32_t s = 0; s < kStems; ++s) {
                st_l[s] = out_of(kBusStem0 + s, 0);
                st_r[s] = out_of(kBusStem0 + s, 1);
            }
            const uint64_t wp0 = ab->write_pos.load(std::memory_order_relaxed);
            for (uint32_t i = 0; i < n; ++i) {
                float *dst = ab->pcm[(wp0 + i) & (av::kChronoAvRingFrames - 1u)];
                dst[0] = pgm_l[i];
                dst[1] = pgm_r[i];
                dst[2] = cln_l[i];
                dst[3] = cln_r[i];
                for (uint32_t s = 0; s < kStems; ++s) {
                    dst[4u + s * 2u]      = st_l[s][i];
                    dst[4u + s * 2u + 1u] = st_r[s][i];
                }
            }
            ab->write_pos.store(wp0 + n, std::memory_order_release);
            av_sample_seq_ += n;
            const int64_t pts = (t_ns != 0) ? t_ns : mono_ns();
            ab->producer_heartbeat_ns.store(pts, std::memory_order_relaxed);

            const dsp::LoudnessSnapshot lp = r128_pgm_.snapshot();
            const dsp::LoudnessSnapshot lc = r128_clean_.snapshot();
            av::ChronoAvTelemetry tm{};
            tm.sample_seq_64 = av_sample_seq_;
            tm.audio_pts_ns = pts;
            tm.base_audio_latency_ns = base_ns;
            tm.av_delay_ns = av_ns;
            tm.total_audio_latency_ns = tot_ns;
            tm.av_delay_samples = eff_samps;
            tm.sample_rate = rt_rate_;
            tm.on_air = onair ? 1u : 0u;
            tm.auto_lip_sync = auto_sync ? 1u : 0u;
            tm.pgm_lufs_m = lp.momentary_lufs;
            tm.pgm_lufs_s = lp.short_term_lufs;
            tm.pgm_lufs_i = lp.integrated_lufs;
            tm.pgm_lra_lu = lp.lra_lu;
            tm.pgm_true_peak_dbtp = lp.true_peak_dbtp;
            tm.pgm_max_true_peak_dbtp = lp.max_true_peak_dbtp;
            tm.pgm_corr = lp.corr_lr;
            tm.pgm_limiter_gr_db = fin_pgm_.limiter_gr_db();
            tm.clean_lufs_m = lc.momentary_lufs;
            tm.clean_lufs_s = lc.short_term_lufs;
            tm.clean_lufs_i = lc.integrated_lufs;
            tm.clean_lra_lu = lc.lra_lu;
            tm.clean_true_peak_dbtp = lc.true_peak_dbtp;
            tm.clean_max_true_peak_dbtp = lc.max_true_peak_dbtp;
            tm.clean_corr = lc.corr_lr;
            tm.clean_limiter_gr_db = fin_clean_.limiter_gr_db();
            tm.target_lufs = fin_pgm_params_.target_lufs.load(std::memory_order_relaxed);
            tm.ceiling_dbtp = fin_pgm_params_.ceiling_dbtp.load(std::memory_order_relaxed);
            av::chrono_av_publish_telem(ab, tm);
        }
    }
    /* bus outputs -> destinations (crossfaded when the destination changed) */
    for (uint32_t b = 0; b < kBusCount; ++b) {
        const BusRoute &q = P.bus[b];
        const bool bx = xf && bus_chg_[b] != 0u && PO.bus[b].dest != q.dest;
        const Dest &dold = bx ? PO.bus[b].dest : q.dest;
        if (q.dest.kind == static_cast<uint8_t>(DestKind::None) && (!bx || dold.kind == static_cast<uint8_t>(DestKind::None))) continue;
        const bool st2 = bus_stereo(b);
        auto put = [&](const Dest &d, const float *w) {
            if (d.kind == static_cast<uint8_t>(DestKind::None)) return;
            emit(d, out_of(b, 0), w);
            if (st2) emit(Dest{ d.kind, static_cast<uint16_t>(d.ch + 1u) }, out_of(b, 1), w);
        };
        if (bx) { put(dold, wout_.data()); put(q.dest, win_.data()); }
        else put(q.dest, nullptr);
    }
    /* PGM / Clean into the capture set */
    if (capw) {
        const uint32_t srcb[kRecExtra] = { kBusPgm, kBusPgm, kBusClean, kBusClean };
        for (uint32_t e = 0; e < kRecExtra; ++e) {
            const uint32_t s = kMaxTracks + e;
            if ((cs[s >> 6u] >> (s & 63u) & 1u) == 0u) continue;
            const float *f = out_of(srcb[e], e & 1u);
            for (uint32_t i = 0; i < n; ++i) src2_[i] = f_to_s24(f[i]);
            bus_rec_[e].write(src2_.data(), n);
        }
        cap_frames_.fetch_add(n, std::memory_order_release);
    }
    cap_ack_.store(capon, std::memory_order_release);

    /* finalize outputs (+ Studio -> Stage Engineer Tie-Line Talkback on CrossLink Ch 255/256, isolated from PGM/Clean) */
    const float tb_want = stage_tb_active_.load(std::memory_order_relaxed) ? 1.0f : 0.0f;
    if (cl && (tb_want > 0.0f || tb_gain_ > 0.0f)) {
        float *tbg = gm_.data();
        (void)gain_ramp(tbg, n, tb_gain_, tb_want);
        const int32_t tb_trk = tb_src_track_.load(std::memory_order_relaxed);
        float *tbs = out_l_.data();
        if (tb_trk >= 0 && tb_trk < 254 && ch_mode_[static_cast<size_t>(tb_trk)] != 0u) {
            const float *src_ch = ch_x_.data() + static_cast<size_t>(tb_trk) * kMaxBlock;
            for (uint32_t i = 0; i < n; ++i) tbs[i] = src_ch[i] * tbg[i];
        } else {
            const float dphi = 6.283185307179586f * 440.0f / static_cast<float>(std::max<uint32_t>(1u, rt_rate_));
            float phi = tb_osc_phase_;
            for (uint32_t i = 0; i < n; ++i) {
                tbs[i] = 0.12589254f * std::sin(phi) * tbg[i]; /* -18.0 dBFS 440 Hz talkback slate */
                phi += dphi;
                if (phi >= 6.283185307179586f) phi -= 6.283185307179586f;
            }
            tb_osc_phase_ = phi;
        }
        add_float(cl_out_kind_, cl_out_, cl_out_f_, 254u, tbs, nullptr);
        add_float(cl_out_kind_, cl_out_, cl_out_f_, 255u, tbs, nullptr);
    }
    if (hw_out != nullptr) {
        const bool mute_loopback_hw = loopback_anti_feedback_.load(std::memory_order_relaxed);
        for (uint32_t c = 0; c < hw_out_ch; ++c) {
            int32_t *d = hw_out[c];
            if (mute_loopback_hw || hw_out_kind_[c] == 0u) std::memset(d, 0, n * sizeof(int32_t));
            else if (hw_out_kind_[c] == 1u) std::memcpy(d, hw_out_i_.data() + static_cast<size_t>(c) * kMaxBlock, n * sizeof(int32_t));
            else { const float *f = hw_out_f_.data() + static_cast<size_t>(c) * kMaxBlock; for (uint32_t i = 0; i < n; ++i) d[i] = f_to_s24(f[i]); }
        }
    }
    if (cl) {
        for (uint32_t c = 0; c < kMaxIo; ++c) {
            int32_t *d = cl_out_ptr_[c];
            if (cl_out_kind_[c] == 0u) std::memset(d, 0, n * sizeof(int32_t));
            else if (cl_out_kind_[c] == 2u) { const float *f = cl_out_f_.data() + static_cast<size_t>(c) * kMaxBlock; for (uint32_t i = 0; i < n; ++i) d[i] = f_to_s24(f[i]); }
        }
        cl_.write_outputs(cl_out_ptr_.data(), n, t_ns, rt_rate_);
    }
    if (xf) {
        xf_pos_ += n;
        if (xf_pos_ >= xf_len_) {
            xf_on_ = false;
            prev_.store(-1, std::memory_order_release);
            xf_busy_.store(false, std::memory_order_relaxed);
        }
    }
    if (rolling) position_.fetch_add(n, std::memory_order_relaxed);
    rt_state_.store(st, std::memory_order_release);
    rt_blocks_.fetch_add(1u, std::memory_order_relaxed);
}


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
    s.on_air = on_air();
    s.on_air_sec = s.on_air ? static_cast<double>(mono_ns() - on_air_t0_.load()) / 1e9 : 0.0;
    s.cue_active = cue_active();
    s.vsc_channels = vsc_count();
    for (const auto &t : tracks_) s.failover_alerts += t->failover_alert.load(std::memory_order_relaxed) ? 1u : 0u;
    s.plan_swaps = plan_swaps_.load();
    s.plan_lines_faded = lines_faded_.load();
    s.crossfading = xf_busy_.load();
    {
        std::lock_guard<std::mutex> g(rec_m_);
        s.rec = rec_status_;
    }
    if (s.rec.disk_low_safe_stop) {
        s.message = "DISK_LOW_SAFE_STOP: RF64 recording finalized safely (< free-space floor)";
    }
    s.tandem = tandem_.snapshot();
    s.pgm_loudness = r128_pgm_.snapshot();
    s.clean_loudness = r128_clean_.snapshot();
    s.pgm_limiter_gr_db = fin_pgm_.limiter_gr_db();
    s.clean_limiter_gr_db = fin_clean_.limiter_gr_db();
    s.pgm_assist_db = fin_pgm_.assist_gain_db();
    s.clean_assist_db = fin_clean_.assist_gain_db();
    s.av_shm_open = av_shm_.is_open();
    s.av_shm_slot = av_slot_active_;
    s.av_delay_samples = av_eff_samples_.load(std::memory_order_relaxed);
    s.av_delay_ms = c.sample_rate != 0u ? (1000.0 * static_cast<double>(s.av_delay_samples) / static_cast<double>(c.sample_rate))
                                        : static_cast<double>(av_delay_ms.load(std::memory_order_relaxed));
    s.total_audio_latency_ms = static_cast<double>(av_total_lat_ns_.load(std::memory_order_relaxed)) * 1e-6;
    const int64_t vid_ns = av_vid_lat_ns_.load(std::memory_order_relaxed);
    s.video_latency_ms = static_cast<double>(vid_ns) * 1e-6;
    s.av_offset_ms = vid_ns > 0 ? (s.total_audio_latency_ms - s.video_latency_ms) : s.av_delay_ms;
    s.av_auto_sync = av_auto_sync.load(std::memory_order_relaxed);
    s.av_tally_shm_fresh = tally_lipsync_.shm_fresh();
    s.afv_tally = afv_tally_.status();
    s.av_video_profile_mode = tally_lipsync_.video_profile_mode();
    s.av_stage_iem_delay_ms = 0.0f;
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

bool Engine::start_tandem(const std::string &stagebox_ip, uint16_t manifest_port, uint16_t discovery_port) {
    const bool ok = tandem_.start(stagebox_ip, manifest_port, discovery_port);
    if (ok && stage_tb_active_.load(std::memory_order_relaxed)) {
        (void)tandem_.send_set_talkback(true);
    }
    update_routing();
    touch();
    return ok;
}

void Engine::stop_tandem() {
    tandem_.stop();
    update_routing();
    touch();
}

void Engine::set_tandem_auto_gain(bool on) noexcept {
    tandem_.set_auto_gain_tracking(on);
    touch();
}

void Engine::lock_tandem_reference_gains() noexcept {
    tandem_.lock_reference_gains();
    touch();
}

bool Engine::set_stage_tap_post_clean(uint32_t ch, bool post_clean) {
    if (ch >= kMaxTracks) return false;
    const bool ok = tandem_.send_set_tap_post_clean(static_cast<uint16_t>(ch), post_clean);
    touch();
    return ok;
}

bool Engine::stage_tap_post_clean(uint32_t ch) const noexcept {
    return tandem_.snapshot().is_tap_post_clean(ch);
}

void Engine::set_stage_talkback(bool active) {
    stage_tb_active_.store(active, std::memory_order_release);
    (void)tandem_.send_set_talkback(active);
    update_routing();
    touch();
}

std::string Engine::stage_track_name(uint32_t ch) const {
    if (ch >= kMaxTracks) return std::string();
    const io::StageTandemSnapshot ts = tandem_.snapshot();
    if (ts.ch_names[ch][0] != '\0') return std::string(ts.ch_names[ch]);
    return std::string();
}

void Engine::capture_scene(uint32_t scene_idx) noexcept {
    std::array<float, kMaxTracks> f{};
    std::array<float, kMaxTracks> p{};
    for (uint32_t ti = 0u; ti < kMaxTracks; ++ti) {
        f[ti] = tracks_[ti]->p.fader_db.load(std::memory_order_relaxed);
        p[ti] = tracks_[ti]->p.pan.load(std::memory_order_relaxed);
    }
    (void)scene_morph_.store_scene(scene_idx, f.data(), p.data(), kMaxTracks);
}

bool Engine::start_scene_morph(uint32_t scene_idx, float duration_sec, lanvid::audio::MorphCurve curve) noexcept {
    std::array<float, kMaxTracks> f{};
    std::array<float, kMaxTracks> p{};
    for (uint32_t ti = 0u; ti < kMaxTracks; ++ti) {
        f[ti] = tracks_[ti]->p.fader_db.load(std::memory_order_relaxed);
        p[ti] = tracks_[ti]->p.pan.load(std::memory_order_relaxed);
    }
    const bool ok = scene_morph_.start_morph(scene_idx, duration_sec, curve, f.data(), p.data(), kMaxTracks);
    if (ok) touch();
    return ok;
}

} /* namespace daw */
