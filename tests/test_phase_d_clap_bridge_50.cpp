/*
 * Phase D Certification Test: Real CLAP v1.2 Host Loading Compiled ChronoFX.clap Binary
 * Verifies all 50/50 plugins:
 *   - clap_entry.init + clap_plugin_factory (50 unique plugin IDs)
 *   - Full lifecycle on all 50 plugins: uneven buffers (37, 64, 256, 513), PARAM_VALUE, NOTE_ON, 128 BPM
 *   - 0 NaN/Inf, CLAP_EXT_LATENCY (0 Stage vs 64 HQ), CLAP_EXT_STATE save/load round-trip
 *   - value_to_text / text_to_value ("2.5k" -> 2500.0 Hz)
 *   - Live audio generation in instruments (#46..#49) from CLAP_EVENT_NOTE_ON
 *   - 4-instance cross-track #21 Automix64 via shared CfxCrossTrackBus (-6.02 dB +/- 0.25 dB)
 *   - CLAP_EXT_GUI create/set_scale/set_size/show/hide/destroy (overlaps == 0)
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#endif

#include "cfx/clap_bridge/clap_abi_min.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <new>
#include <set>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <malloc.h>
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#if defined(__GNUC__) || defined(__clang__)
#define CFX_TEST_NOINLINE __attribute__((noinline))
#elif defined(_MSC_VER)
#define CFX_TEST_NOINLINE __declspec(noinline)
#else
#define CFX_TEST_NOINLINE
#endif

namespace {

std::atomic<bool>     g_track_alloc{false};
std::atomic<uint64_t> g_rt_allocs{0u};

struct MemStream {
    std::vector<uint8_t> buf;
    size_t rpos = 0;
};

int64_t CLAP_ABI mem_write(const clap_ostream_t *s, const void *data, uint64_t sz) {
    auto *m = static_cast<MemStream *>(s->ctx);
    const auto *p = static_cast<const uint8_t *>(data);
    m->buf.insert(m->buf.end(), p, p + sz);
    return static_cast<int64_t>(sz);
}

int64_t CLAP_ABI mem_read(const clap_istream_t *s, void *data, uint64_t sz) {
    auto *m = static_cast<MemStream *>(s->ctx);
    const size_t avail = (m->rpos < m->buf.size()) ? (m->buf.size() - m->rpos) : 0u;
    const size_t n = std::min<size_t>(static_cast<size_t>(sz), avail);
    if (n > 0) {
        std::memcpy(data, m->buf.data() + m->rpos, n);
        m->rpos += n;
    }
    return static_cast<int64_t>(n);
}

struct EventList {
    std::vector<const clap_event_header_t *> evs;
};

uint32_t CLAP_ABI ev_size(const clap_input_events_t *l) {
    return static_cast<uint32_t>(static_cast<const EventList *>(l->ctx)->evs.size());
}
const clap_event_header_t *CLAP_ABI ev_get(const clap_input_events_t *l, uint32_t idx) {
    return static_cast<const EventList *>(l->ctx)->evs[idx];
}
bool CLAP_ABI ev_push(const clap_output_events_t * /*l*/, const clap_event_header_t * /*e*/) { return true; }

const void *CLAP_ABI host_get_ext(const clap_host_t *, const char *) { return nullptr; }
void CLAP_ABI host_noop(const clap_host_t *) {}

} /* namespace */

CFX_TEST_NOINLINE void *operator new(std::size_t sz) {
    if (g_track_alloc.load(std::memory_order_relaxed)) {
        g_rt_allocs.fetch_add(1u, std::memory_order_relaxed);
    }
    void *p = std::malloc(sz ? sz : 1u);
    if (!p) throw std::bad_alloc();
    return p;
}

CFX_TEST_NOINLINE void operator delete(void *p) noexcept {
    std::free(p);
}

CFX_TEST_NOINLINE void operator delete(void *p, std::size_t) noexcept {
    std::free(p);
}

CFX_TEST_NOINLINE void *operator new(std::size_t sz, std::align_val_t al) {
    if (g_track_alloc.load(std::memory_order_relaxed)) {
        g_rt_allocs.fetch_add(1u, std::memory_order_relaxed);
    }
    const std::size_t align = std::max<std::size_t>(static_cast<std::size_t>(al), sizeof(void *));
    const std::size_t alloc_sz = (sz ? sz : 1u);
#ifdef _WIN32
    void *p = _aligned_malloc(alloc_sz, align);
    if (!p) throw std::bad_alloc();
    return p;
#else
    void *p = nullptr;
    if (posix_memalign(&p, align, alloc_sz) != 0 || !p) throw std::bad_alloc();
    return p;
#endif
}

CFX_TEST_NOINLINE void operator delete(void *p, std::align_val_t) noexcept {
#ifdef _WIN32
    _aligned_free(p);
#else
    std::free(p);
#endif
}

CFX_TEST_NOINLINE void operator delete(void *p, std::size_t, std::align_val_t) noexcept {
#ifdef _WIN32
    _aligned_free(p);
#else
    std::free(p);
#endif
}

int main() {
    int failures = 0;
    const char *clap_path = std::getenv("CHRONOFX_CLAP_PATH");
    if (!clap_path || clap_path[0] == '\0') {
        clap_path = "./ChronoFX.clap";
    }

    /* Support both raw Mach-O/ELF/PE .clap file and macOS CFBundle (.clap/Contents/MacOS/ChronoFX) */
    std::string resolved_binary = clap_path;
    {
        std::error_code ec;
        const std::filesystem::path cp(clap_path);
        if (std::filesystem::is_directory(cp, ec)) {
            const auto stem = cp.stem().empty() ? std::filesystem::path("ChronoFX") : cp.stem();
            const auto mac_bin = cp / "Contents" / "MacOS" / stem;
            const auto mac_def = cp / "Contents" / "MacOS" / "ChronoFX";
            if (std::filesystem::is_regular_file(mac_bin, ec)) {
                resolved_binary = mac_bin.string();
            } else if (std::filesystem::is_regular_file(mac_def, ec)) {
                resolved_binary = mac_def.string();
            }
        }
    }

    const clap_plugin_entry_t *entry = nullptr;
#ifdef _WIN32
    HMODULE mod = LoadLibraryA(resolved_binary.c_str());
    if (!mod) {
        std::fprintf(stderr, "FAIL: LoadLibraryA(%s) err=%lu\n", resolved_binary.c_str(), GetLastError());
        return 1;
    }
    {
        FARPROC sym = GetProcAddress(mod, "clap_entry");
        static_assert(sizeof(entry) == sizeof(sym), "pointer size match");
        std::memcpy(&entry, &sym, sizeof(entry));
    }
#else
    void *mod = dlopen(resolved_binary.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!mod) {
        std::fprintf(stderr, "FAIL: dlopen(%s): %s\n", resolved_binary.c_str(), dlerror());
        return 1;
    }
    entry = static_cast<const clap_plugin_entry_t *>(dlsym(mod, "clap_entry"));
#endif

    if (!entry || !clap_version_is_compatible(entry->clap_version) || !entry->init(clap_path)) {
        std::fprintf(stderr, "FAIL: invalid clap_entry\n");
        return 1;
    }

    const auto *factory = static_cast<const clap_plugin_factory_t *>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
    if (!factory) { std::fprintf(stderr, "FAIL: no plugin factory\n"); return 1; }

    const uint32_t count = factory->get_plugin_count(factory);
    if (count != 50u) {
        std::fprintf(stderr, "FAIL: plugin count=%u (expected 50)\n", count);
        ++failures;
    }

    clap_host_t host{};
    host.clap_version     = CLAP_VERSION_INIT;
    host.name             = "ChronoFX-CertHost";
    host.vendor           = "LanVid";
    host.url              = "https://github.com/Manul02-NDN/BroadcastDAW";
    host.version          = "1.0.0";
    host.get_extension    = host_get_ext;
    host.request_restart  = host_noop;
    host.request_process  = host_noop;
    host.request_callback = host_noop;

    std::set<std::string> unique_ids;
    const uint32_t uneven_blocks[4] = { 37u, 64u, 256u, 513u };
    std::vector<float> in_l(513u), in_r(513u), out_l(513u), out_r(513u);
    for (uint32_t i = 0u; i < 513u; ++i) {
        const float s = 0.2f * std::sin(6.2831853f * 440.0f * static_cast<float>(i) / 48000.0f);
        in_l[i] = s; in_r[i] = s;
    }

    uint32_t tested_ok = 0u;
    int instr_audio_ok = 0;
    int gui_ok = 0;
    std::string automix_id;

    for (uint32_t idx = 0u; idx < count; ++idx) {
        const auto *desc = factory->get_plugin_descriptor(factory, idx);
        if (!desc || !desc->id || !desc->name) { ++failures; continue; }
        unique_ids.insert(desc->id);
        if (std::strstr(desc->name, "Automix64") != nullptr) automix_id = desc->id;

        const clap_plugin_t *plug = factory->create_plugin(factory, &host, desc->id);
        if (!plug || !plug->init(plug) || !plug->activate(plug, 48000.0, 32u, 1024u) || !plug->start_processing(plug)) {
            std::fprintf(stderr, "FAIL: lifecycle init/activate for %s\n", desc->id);
            ++failures;
            if (plug) plug->destroy(plug);
            continue;
        }

        const auto *ext_params  = static_cast<const clap_plugin_params_t *>(plug->get_extension(plug, CLAP_EXT_PARAMS));
        const auto *ext_latency = static_cast<const clap_plugin_latency_t *>(plug->get_extension(plug, CLAP_EXT_LATENCY));
        const auto *ext_state   = static_cast<const clap_plugin_state_t *>(plug->get_extension(plug, CLAP_EXT_STATE));
        const auto *ext_gui     = static_cast<const clap_plugin_gui_t *>(plug->get_extension(plug, CLAP_EXT_GUI));

        if (idx == 0u && ext_params) {
            double parsed = 0.0;
            char txt[64]{};
            if (!ext_params->text_to_value(plug, 0u, "2.5k", &parsed) || std::fabs(parsed - 2500.0) > 0.1) {
                std::fprintf(stderr, "FAIL: text_to_value('2.5k') = %.2f\n", parsed);
                ++failures;
            }
            if (!ext_params->value_to_text(plug, 0u, 2500.0, txt, sizeof(txt)) || std::strstr(txt, "2.50") == nullptr) {
                std::fprintf(stderr, "FAIL: value_to_text(2500) = '%s'\n", txt);
                ++failures;
            }
        }

        /* Process uneven blocks 37, 64, 256, 513 with PARAM_VALUE + NOTE_ON + 128 BPM transport */
        clap_event_param_value_t pev{};
        pev.header.size     = sizeof(pev);
        pev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
        pev.header.type     = CLAP_EVENT_PARAM_VALUE;
        pev.param_id        = 1u;
        pev.value           = 0.73;

        clap_event_note_t nev{};
        nev.header.size     = sizeof(nev);
        nev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
        nev.header.type     = CLAP_EVENT_NOTE_ON;
        nev.key             = 60;
        nev.velocity        = 0.9;

        EventList evl;
        evl.evs.push_back(&pev.header);
        evl.evs.push_back(&nev.header);

        clap_input_events_t  in_ev{ &evl, ev_size, ev_get };
        clap_output_events_t out_ev{ nullptr, ev_push };
        clap_event_transport_t tr{};
        tr.tempo = 128.0;

        float *in_ptrs[2]  = { in_l.data(), in_r.data() };
        float *out_ptrs[2] = { out_l.data(), out_r.data() };
        float peak_out = 0.0f;
        bool nan_free = true;

        for (uint32_t b = 0u; b < 4u; ++b) {
            const uint32_t nf = uneven_blocks[b];
            clap_audio_buffer_t ibuf{ in_ptrs, nullptr, 2u, 0u, 0u };
            clap_audio_buffer_t obuf{ out_ptrs, nullptr, 2u, 0u, 0u };
            clap_process_t pr{};
            pr.frames_count        = nf;
            pr.transport           = &tr;
            pr.audio_inputs        = &ibuf;
            pr.audio_outputs       = &obuf;
            pr.audio_inputs_count  = 1u;
            pr.audio_outputs_count = 1u;
            pr.in_events           = (b == 0u) ? &in_ev : nullptr;
            pr.out_events          = &out_ev;

            g_track_alloc.store(true, std::memory_order_release);
            const clap_process_status st = plug->process(plug, &pr);
            g_track_alloc.store(false, std::memory_order_release);
            if (st != CLAP_PROCESS_CONTINUE) ++failures;
            for (uint32_t i = 0u; i < nf; ++i) {
                if (!std::isfinite(out_l[i]) || !std::isfinite(out_r[i])) nan_free = false;
                peak_out = std::max(peak_out, std::fabs(out_l[i]));
            }
        }
        if (!nan_free) ++failures;
        if (idx >= 45u && idx <= 48u && peak_out > 0.01f) ++instr_audio_ok;

        /* Latency Stage (0) vs HQ (64) check on plugin 0 */
        if (idx == 0u && ext_latency && ext_params) {
            const uint32_t lat0 = ext_latency->get(plug);
            clap_event_param_value_t qev{};
            qev.header.size = sizeof(qev); qev.header.type = CLAP_EVENT_PARAM_VALUE;
            qev.param_id = 16u; qev.value = 2.0; /* Mastering HQ */
            EventList ql; ql.evs.push_back(&qev.header);
            clap_input_events_t qin{ &ql, ev_size, ev_get };
            ext_params->flush(plug, &qin, &out_ev);
            const uint32_t lat_hq = ext_latency->get(plug);
            if (lat0 != 0u || lat_hq != 64u) {
                std::fprintf(stderr, "FAIL: CLAP_EXT_LATENCY stage=%u hq=%u\n", lat0, lat_hq);
                ++failures;
            }
        }

        /* State save/load round-trip */
        if (ext_state && ext_params) {
            MemStream ms{};
            clap_ostream_t os{ &ms, mem_write };
            clap_istream_t is{ &ms, mem_read };
            if (!ext_state->save(plug, &os) || !ext_state->load(plug, &is)) {
                std::fprintf(stderr, "FAIL: CLAP_EXT_STATE on %s\n", desc->id);
                ++failures;
            }
            double v1 = 0.0;
            ext_params->get_value(plug, 1u, &v1);
            if (std::fabs(v1 - 0.73) > 0.01) ++failures;
        }

        /* GUI create/parent/scale/resize/show/hide/destroy check (overlaps == 0 enforced inside create/set_size) */
        if (ext_gui) {
            const char *api = nullptr;
            bool flt = false;
            uint32_t gw = 0u, gh = 0u;
            bool parent_ok = true;
            if (ext_gui->get_preferred_api(plug, &api, &flt) &&
                ext_gui->is_api_supported(plug, api, flt) &&
                ext_gui->is_api_supported(plug, "", true) &&
                ext_gui->create(plug, api, flt)) {
                if (!flt) {
                    clap_window_t dummy_win{};
                    dummy_win.api = api;
                    parent_ok = ext_gui->set_parent(plug, &dummy_win);
                }
                ext_gui->suggest_title(plug, desc->name);
                if (parent_ok &&
                    ext_gui->set_scale(plug, 1.25) &&
                    ext_gui->set_size(plug, 1024u, 660u) &&
                    ext_gui->get_size(plug, &gw, &gh) &&
                    gw == 1024u && gh == 660u &&
                    ext_gui->show(plug) &&
                    ext_gui->hide(plug)) {
                    ++gui_ok;
                } else {
                    ++failures;
                }
            } else {
                ++failures;
            }
            ext_gui->destroy(plug);
        }

        plug->stop_processing(plug);
        plug->deactivate(plug);
        plug->destroy(plug);
        ++tested_ok;
    }

    /* 4-instance Cross-Track #21 Automix64 inside the same CLAP host process */
    float automix_db = 0.0f;
    if (!automix_id.empty()) {
        std::vector<const clap_plugin_t *> amx(4u, nullptr);
        for (uint32_t m = 0u; m < 4u; ++m) {
            amx[m] = factory->create_plugin(factory, &host, automix_id.c_str());
            amx[m]->init(amx[m]);
            amx[m]->activate(amx[m], 48000.0, 64u, 512u);
            amx[m]->start_processing(amx[m]);
        }
        std::vector<float> al(256u), ar(256u), ol(256u), or_(256u);
        for (uint32_t i = 0u; i < 256u; ++i) {
            al[i] = 0.25f * std::sin(6.2831853f * 500.0f * static_cast<float>(i) / 48000.0f);
            ar[i] = al[i];
        }
        float *ip[2] = { al.data(), ar.data() };
        float *op[2] = { ol.data(), or_.data() };
        double last_ratio = 1.0;
        for (int it = 0; it < 20; ++it) {
            for (uint32_t m = 0u; m < 4u; ++m) {
                clap_audio_buffer_t ib{ ip, nullptr, 2u, 0u, 0u };
                clap_audio_buffer_t ob{ op, nullptr, 2u, 0u, 0u };
                clap_process_t pr{};
                pr.frames_count = 256u; pr.audio_inputs = &ib; pr.audio_outputs = &ob;
                pr.audio_inputs_count = 1u; pr.audio_outputs_count = 1u;
                g_track_alloc.store(true, std::memory_order_release);
                amx[m]->process(amx[m], &pr);
                g_track_alloc.store(false, std::memory_order_release);
                if (it == 19 && m == 3u) {
                    double pin = 0.0, pout = 0.0;
                    for (uint32_t i = 0u; i < 256u; ++i) { pin += al[i] * al[i]; pout += ol[i] * ol[i]; }
                    last_ratio = std::sqrt(pout / std::max(pin, 1e-12));
                }
            }
        }
        automix_db = static_cast<float>(20.0 * std::log10(std::max(last_ratio, 1e-6)));
        for (uint32_t m = 0u; m < 4u; ++m) {
            amx[m]->stop_processing(amx[m]);
            amx[m]->deactivate(amx[m]);
            amx[m]->destroy(amx[m]);
        }
        if (std::fabs(automix_db - (-6.02f)) > 0.25f) {
            std::fprintf(stderr, "FAIL: CLAP 4-mic Automix64 gain=%.2f dB (expected -6.02 +/- 0.25)\n", automix_db);
            ++failures;
        }
    }

    const uint64_t rt_allocs = g_rt_allocs.load(std::memory_order_acquire);
    if (rt_allocs != 0u) {
        std::fprintf(stderr, "FAIL: CLAP RT heap allocations=%llu (expected 0)\n",
                     static_cast<unsigned long long>(rt_allocs));
        ++failures;
    }
    if (unique_ids.size() != 50u) ++failures;
    if (instr_audio_ok != 4) ++failures;
    if (gui_ok != 50) ++failures;

    entry->deinit();
#ifdef _WIN32
    FreeLibrary(mod);
#else
    dlclose(mod);
#endif

    std::printf("PHASE_D_CLAP_BRIDGE plugins=%u/50 unique_ids=%zu buffers=37/64/256/513 rt_alloc=%llu gui_ok=%d/50 instr_ok=%d/4 automix4_db=%.2f failures=%d\n",
                static_cast<unsigned>(tested_ok), unique_ids.size(),
                static_cast<unsigned long long>(rt_allocs),
                gui_ok, instr_audio_ok, automix_db, failures);
    return failures == 0 ? 0 : 1;
}
