/*
 * BroadcastDAW v4.7.0 — Self-Contained Show Package (.bdshow) & Factory/User Templates Implementation
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 */
#include "project/show_package.hpp"
#include "core/crypto_primitives.hpp"
#include "engine/daw_engine.hpp"
#include <lanvid/fs_utf8.hpp>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace daw::show {

namespace fs = std::filesystem;

namespace {

std::string json_escape(const std::string &s) {
    std::string out;
    out.reserve(s.size() + 8u);
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else out += c;
    }
    return out;
}

std::string tsv_escape(const std::string &s) {
    std::string out;
    out.reserve(s.size() + 8u);
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '\t') out += "\\t";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else out += c;
    }
    return out;
}

std::string tsv_unescape(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0u; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1u < s.size()) {
            ++i;
            if (s[i] == 't') out += '\t';
            else if (s[i] == 'n') out += '\n';
            else if (s[i] == 'r') out += '\r';
            else out += s[i];
        } else {
            out += s[i];
        }
    }
    return out;
}

std::vector<std::string> split_tabs(const std::string &line) {
    std::vector<std::string> cols;
    size_t start = 0u;
    while (start <= line.size()) {
        const size_t tab = line.find('\t', start);
        if (tab == std::string::npos) {
            cols.push_back(line.substr(start));
            break;
        }
        cols.push_back(line.substr(start, tab - start));
        start = tab + 1u;
    }
    return cols;
}

std::string resolve_media_path(const fs::path &base_dir, const std::string &stored) {
    if (stored.empty()) return stored;
    const fs::path p = lanvid::fs::utf8_to_path(stored);
    if (p.is_relative()) {
        const fs::path abs_p = base_dir / p;
        std::error_code ec;
        if (fs::exists(abs_p, ec)) return lanvid::fs::path_to_utf8(abs_p);
    }
    return stored;
}

bool read_text_file(const fs::path &src, std::string &out) {
    std::ifstream f(src, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

bool find_json_str(const std::string &doc, const std::string &key, std::string &out) {
    const std::string pat = "\"" + key + "\":\"";
    const size_t p = doc.find(pat);
    if (p == std::string::npos) return false;
    size_t i = p + pat.size();
    std::string val;
    while (i < doc.size() && doc[i] != '"') {
        if (doc[i] == '\\' && i + 1u < doc.size()) {
            ++i;
            if (doc[i] == 'n') val += '\n';
            else if (doc[i] == 'r') val += '\r';
            else val += doc[i];
        } else {
            val += doc[i];
        }
        ++i;
    }
    out = val;
    return true;
}

bool find_json_u64(const std::string &doc, const std::string &key, uint64_t &out) {
    const std::string pat = "\"" + key + "\":";
    const size_t p = doc.find(pat);
    if (p == std::string::npos) return false;
    const char *start = doc.c_str() + p + pat.size();
    char *end = nullptr;
    out = std::strtoull(start, &end, 10);
    return end != start;
}

bool find_json_f32(const std::string &doc, const std::string &key, float &out) {
    const std::string pat = "\"" + key + "\":";
    const size_t p = doc.find(pat);
    if (p == std::string::npos) return false;
    const char *start = doc.c_str() + p + pat.size();
    char *end = nullptr;
    out = std::strtof(start, &end);
    return end != start;
}

bool atomic_write_file(const fs::path &dst, const std::string &content, std::string &err) {
    fs::path tmp = dst;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) { err = "Failed to open tmp manifest for writing"; return false; }
        f.write(content.data(), static_cast<std::streamsize>(content.size()));
        f.flush();
        if (!f.good()) { err = "Failed to flush tmp manifest"; return false; }
    }
    std::error_code ec;
    fs::rename(tmp, dst, ec);
    if (ec) {
        fs::remove(dst, ec);
        ec.clear();
        fs::rename(tmp, dst, ec);
        if (ec) { err = "Atomic rename failed: " + ec.message(); return false; }
    }
    return true;
}

} /* namespace */

const char *factory_template_name(FactoryTemplate t) noexcept {
    switch (t) {
    case FactoryTemplate::Concert64:         return "ChronoOS 64-ch Live Concert";
    case FactoryTemplate::BroadcastSplit256: return "ChronoOS 256-ch Broadcast Split";
    case FactoryTemplate::ObsLanVidStudio:   return "OBS + LanVid Multi-Cam Studio (AFV Ready)";
    case FactoryTemplate::PodcastMixMinus4:  return "Podcast & Remote Guests (4x Mix-Minus)";
    default:                                 return "Custom Show";
    }
}

bool ShowPackageManager::create_package_layout(const std::string &show_dir, std::string &err) {
    if (show_dir.empty()) { err = "Empty show directory"; return false; }
    std::error_code ec;
    const fs::path base = lanvid::fs::utf8_to_path(show_dir);
    fs::create_directories(base, ec);
    fs::create_directories(base / "snapshots", ec);
    fs::create_directories(base / "cues_audio", ec);
    fs::create_directories(base / "recordings", ec);
    fs::create_directories(base / "templates", ec);
    fs::create_directories(base / "Media", ec);
    if (ec) { err = "Failed to create .bdshow directories: " + ec.message(); return false; }
    return true;
}

bool ShowPackageManager::import_cue_audio(const std::string &show_dir, CuePlayer &player, uint32_t slot,
                                          const std::string &src_wav_path, std::string &out_copied_path, std::string &err) {
    if (!create_package_layout(show_dir, err)) return false;
    std::error_code ec;
    const fs::path src = lanvid::fs::utf8_to_path(src_wav_path);
    if (!fs::exists(src, ec)) { err = "Source cue WAV not found"; return false; }
    const fs::path dst = lanvid::fs::utf8_to_path(show_dir) / "cues_audio" / src.filename();
    fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
    if (ec) { err = "Failed to copy cue audio: " + ec.message(); return false; }
    out_copied_path = lanvid::fs::path_to_utf8(dst);
    if (!player.load_wav_file(slot, out_copied_path)) {
        err = "CuePlayer failed to decode copied WAV";
        return false;
    }
    return true;
}

ShowSaveResult ShowPackageManager::save_show(const std::string &show_dir, const std::string &show_name,
                                             const ShowContext &ctx) {
    ShowSaveResult res{};
    if (!create_package_layout(show_dir, res.error)) return res;
    const fs::path base = lanvid::fs::utf8_to_path(show_dir);

    std::ostringstream js;
    js << "{\n";
    js << "  \"schema\":\"bdshow-v2\",\n";
    js << "  \"daw_version\":\"6.5.1\",\n";
    js << "  \"show_name\":\"" << json_escape(show_name) << "\",\n";

    /* Phase 1: Bus Graph + ChainFX (legacy ch0 summary kept for v1 compatibility) */
    if (ctx.bus_graph != nullptr) {
        const auto &topo = ctx.bus_graph->active_topology();
        js << "  \"main0_format\":" << static_cast<uint32_t>(topo.main_formats[0]) << ",\n";
        js << "  \"ch0_fader_db\":" << topo.ch[0].fader_db << ",\n";
        js << "  \"ch0_mix_minus\":" << static_cast<uint32_t>(topo.ch[0].mix_minus) << ",\n";
        js << "  \"ch0_main_mask\":" << static_cast<uint32_t>(topo.ch[0].main_mask) << ",\n";
    }
    if (ctx.ch_chain_fx != nullptr && ctx.fx_arena != nullptr) {
        const uint32_t fx_n = ctx.ch_chain_fx[0].count();
        js << "  \"ch0_chainfx_count\":" << fx_n << ",\n";
        js << "  \"ch0_chainfx_types\":\"";
        for (uint32_t i = 0u; i < fx_n; ++i) {
            if (i > 0u) js << ",";
            const auto *inst = ctx.fx_arena->get(ctx.ch_chain_fx[0].slot_at(i));
            const uint32_t ft = (inst != nullptr) ? static_cast<uint32_t>(inst->params.type) : 0u;
            js << ft;
        }
        js << "\",\n";
    }

    /* Phase 2: Solo / CR / Studio / AFV */
    if (ctx.solo_mon != nullptr) {
        js << "  \"solo_mode\":" << static_cast<uint32_t>(ctx.solo_mon->solo_mode()) << ",\n";
        js << "  \"cr_dim_db\":" << ctx.solo_mon->cr_config().dim_db << ",\n";
        js << "  \"cr_binaural\":" << (ctx.solo_mon->cr_config().binaural_hrtf ? 1 : 0) << ",\n";
    }
    if (ctx.afv != nullptr) {
        js << "  \"afv_master\":" << (ctx.afv->master_enable() ? 1 : 0) << ",\n";
        js << "  \"afv_ch0_en\":" << (ctx.afv->channel_config(0u).enabled ? 1 : 0) << ",\n";
        js << "  \"afv_ch0_cam_mask\":" << ctx.afv->channel_config(0u).camera_mask << ",\n";
        js << "  \"afv_ch0_atten_db\":" << ctx.afv->channel_config(0u).off_atten_db << ",\n";
    }

    /* Phase 3: Cue Player slot 0 + Snapshots count + Snapshot 0 */
    if (ctx.cue_player != nullptr) {
        const auto c0 = ctx.cue_player->slot_config(0u);
        js << "  \"cue0_name\":\"" << json_escape(c0.name) << "\",\n";
        js << "  \"cue0_path\":\"" << json_escape(c0.source_path) << "\",\n";
        js << "  \"cue0_gain_db\":" << c0.gain_db << ",\n";
        js << "  \"cue0_dest\":" << static_cast<uint32_t>(c0.dest_kind) << ",\n";
    }
    if (ctx.snapshots != nullptr) {
        js << "  \"snap_used\":" << ctx.snapshots->used_count() << ",\n";
        const auto &s0 = ctx.snapshots->snapshot(0u);
        js << "  \"snap0_used\":" << (s0.used ? 1 : 0) << ",\n";
        js << "  \"snap0_name\":\"" << json_escape(s0.name) << "\",\n";
        js << "  \"snap0_glide_ms\":" << s0.glide_ms << ",\n";
        js << "  \"snap0_ch0_fader_db\":" << s0.ch[0].fader_db << ",\n";
    }
    if (ctx.actions != nullptr) {
        const auto m0 = ctx.actions->macro(0u);
        js << "  \"macro0_name\":\"" << json_escape(m0.name) << "\",\n";
        js << "  \"macro0_gpi\":" << static_cast<int>(m0.gpi_pin) << ",\n";
    }

    /* --- Full v2 Sidecars (all 256 channels, 64x24 ChainFX, 256x256 Matrix, NLE, Cartwall, GridLayout, Engine) --- */
    if (ctx.bus_graph != nullptr || ctx.channel_names != nullptr || ctx.channel_colors != nullptr) {
        std::ostringstream cs;
        cs << std::setprecision(7);
        if (ctx.bus_graph != nullptr) {
            const auto &topo = ctx.bus_graph->active_topology();
            cs << "MAIN_FMT";
            for (uint32_t i = 0u; i < graph::kMainBusses; ++i) cs << "\t" << static_cast<uint32_t>(topo.main_formats[i]);
            cs << "\nSUB_FMT";
            for (uint32_t i = 0u; i < graph::kSubBusses; ++i) cs << "\t" << static_cast<uint32_t>(topo.sub_formats[i]);
            cs << "\n";
            for (uint32_t c = 0u; c < graph::GraphTopology::kGraphCh; ++c) {
                const auto &ch = topo.ch[c];
                cs << "CH\t" << c
                   << "\t" << ch.fader_db
                   << "\t" << ch.pan
                   << "\t" << (ch.mute ? 1 : 0)
                   << "\t" << static_cast<uint32_t>(ch.main_mask)
                   << "\t" << static_cast<uint32_t>(ch.sub_mask)
                   << "\t" << static_cast<uint32_t>(ch.aux_mask)
                   << "\t" << static_cast<uint32_t>(ch.mix_minus)
                   << "\t" << static_cast<uint32_t>(ch.vca_mask)
                   << "\t" << (ch.vca_mute_override ? 1 : 0)
                   << "\t" << static_cast<uint32_t>(ch.aux_tap);
                for (uint32_t a = 0u; a < graph::kAuxBusses; ++a) cs << "\t" << ch.aux_db[a];
                cs << "\n";
            }
        }
        if (ctx.channel_names != nullptr) {
            for (size_t i = 0u; i < ctx.channel_names->size() && i < 256u; ++i) {
                if (!(*ctx.channel_names)[i].empty()) {
                    cs << "NAME\t" << i << "\t" << tsv_escape((*ctx.channel_names)[i]) << "\n";
                }
            }
        }
        if (ctx.channel_colors != nullptr) {
            for (size_t i = 0u; i < ctx.channel_colors->size() && i < 256u; ++i) {
                if ((*ctx.channel_colors)[i] != 0u) {
                    cs << "COLOR\t" << i << "\t" << (*ctx.channel_colors)[i] << "\n";
                }
            }
        }
        if (!atomic_write_file(base / "channels_full.dat", cs.str(), res.error)) return res;
        js << "  \"has_channels_full\":1,\n";
    }

    if (ctx.engine != nullptr) {
        std::ostringstream es;
        es << std::setprecision(7);
        es << "MASTER\t" << ctx.engine->master_db.load(std::memory_order_relaxed)
           << "\t" << (ctx.engine->master_mute.load(std::memory_order_relaxed) ? 1 : 0) << "\n";
        const auto pl = ctx.engine->plan_copy();
        for (uint32_t t = 0u; t < kMaxTracks; ++t) {
            const auto &tr = ctx.engine->track(t);
            const auto &cr = pl.ch[t];
            es << "TRK\t" << t
               << "\t" << tr.p.fader_db.load(std::memory_order_relaxed)
               << "\t" << tr.p.trim_db.load(std::memory_order_relaxed)
               << "\t" << (tr.p.mute.load(std::memory_order_relaxed) ? 1 : 0)
               << "\t" << (tr.p.solo.load(std::memory_order_relaxed) ? 1 : 0)
               << "\t" << (tr.arm.load(std::memory_order_relaxed) ? 1 : 0)
               << "\t" << (tr.pfl.load(std::memory_order_relaxed) ? 1 : 0)
               << "\t" << static_cast<uint32_t>(tr.dca.load(std::memory_order_relaxed))
               << "\t" << (cr.pgm ? 1 : 0)
               << "\t" << (cr.clean ? 1 : 0)
               << "\t" << static_cast<uint32_t>(cr.stem)
               << "\t" << static_cast<uint32_t>(cr.aux_on);
            for (uint32_t a = 0u; a < kAux; ++a) es << "\t" << tr.aux_db[a].load(std::memory_order_relaxed);
            es << "\n";
        }
        for (uint32_t b = 0u; b < kBusCount; ++b) {
            const auto &bp = ctx.engine->bus(b);
            es << "BUS\t" << b
               << "\t" << bp.level_db.load(std::memory_order_relaxed)
               << "\t" << (bp.mute.load(std::memory_order_relaxed) ? 1 : 0)
               << "\t" << (pl.bus[b].to_pgm ? 1 : 0)
               << "\t" << (pl.bus[b].to_clean ? 1 : 0) << "\n";
        }
        for (uint32_t d = 0u; d < kDca; ++d) {
            es << "DCA\t" << d
               << "\t" << ctx.engine->dca(d).level_db.load(std::memory_order_relaxed)
               << "\t" << (ctx.engine->dca(d).mute.load(std::memory_order_relaxed) ? 1 : 0) << "\n";
        }
        if (!atomic_write_file(base / "engine_state.dat", es.str(), res.error)) return res;
        js << "  \"has_engine_state\":1,\n";
    }

    if (ctx.ch_chain_fx != nullptr && ctx.fx_arena != nullptr) {
        std::ostringstream fs_out;
        fs_out << std::setprecision(7);
        for (uint32_t ch = 0u; ch < 64u; ++ch) {
            const uint32_t cnt = ctx.ch_chain_fx[ch].count();
            for (uint32_t s = 0u; s < cnt; ++s) {
                const auto *inst = ctx.fx_arena->get(ctx.ch_chain_fx[ch].slot_at(s));
                if (!inst) continue;
                fs_out << "FX\t" << ch
                       << "\t" << static_cast<uint32_t>(inst->params.type)
                       << "\t" << (inst->params.bypass ? 1 : 0)
                       << "\t" << inst->params.wet_mix
                       << "\t" << inst->params.amount
                       << "\t" << inst->params.param1
                       << "\t" << inst->params.param2 << "\n";
            }
        }
        if (!atomic_write_file(base / "chain_fx_full.dat", fs_out.str(), res.error)) return res;
        js << "  \"has_chain_fx_full\":1,\n";
    }

    if (ctx.patch_matrix != nullptr) {
        if (!atomic_write_file(base / "patch_matrix.json", ctx.patch_matrix->serialize_json(), res.error)) return res;
        js << "  \"has_patch_matrix\":1,\n";
    }

    if (ctx.nle_timeline != nullptr) {
        std::ostringstream ns;
        ns << std::setprecision(7);
        for (const auto &c : ctx.nle_timeline->audio_clips()) {
            ns << "CLIP\t" << c.id
               << "\t" << c.track_index
               << "\t" << c.timeline_start_smp
               << "\t" << c.length_smp
               << "\t" << c.source_offset_smp
               << "\t" << c.clip_gain_db
               << "\t" << (c.mute ? 1 : 0)
               << "\t" << (c.phase_invert ? 1 : 0)
               << "\t" << c.color_rgba
               << "\t" << c.fade_in_smp
               << "\t" << c.fade_out_smp
               << "\t" << tsv_escape(c.name)
               << "\t" << tsv_escape(c.source_path) << "\n";
        }
        if (!atomic_write_file(base / "nle_clips.dat", ns.str(), res.error)) return res;
        js << "  \"has_nle_clips\":1,\n";
    }

    if (ctx.cartwall_pads != nullptr) {
        std::ostringstream cw;
        cw << std::setprecision(7);
        for (const auto &p : *ctx.cartwall_pads) {
            cw << "PAD\t" << p.pad_index
               << "\t" << p.gain_db
               << "\t" << (p.loop ? 1 : 0)
               << "\t" << tsv_escape(p.name)
               << "\t" << tsv_escape(p.source_path) << "\n";
        }
        if (!atomic_write_file(base / "cartwall_pads.dat", cw.str(), res.error)) return res;
        js << "  \"has_cartwall_pads\":1,\n";
    }

    if (ctx.grid_layout != nullptr) {
        std::ostringstream gl;
        gl << std::setprecision(7);
        gl << "GRID\t" << static_cast<uint32_t>(ctx.grid_layout->grid_layout)
           << "\t" << ctx.grid_layout->col_split
           << "\t" << ctx.grid_layout->row_split
           << "\t" << ctx.grid_layout->master_w
           << "\t" << ctx.grid_layout->bridge_h
           << "\t" << (ctx.grid_layout->panel_master_dock ? 1 : 0)
           << "\t" << (ctx.grid_layout->panel_dock_dsp ? 1 : 0)
           << "\t" << (ctx.grid_layout->panel_dock_r128 ? 1 : 0)
           << "\t" << (ctx.grid_layout->panel_dock_fx ? 1 : 0)
           << "\t" << (ctx.grid_layout->panel_dock_rec ? 1 : 0)
           << "\t" << static_cast<uint32_t>(ctx.grid_layout->strip_width) << "\n";
        if (!atomic_write_file(base / "grid_layout.dat", gl.str(), res.error)) return res;
        js << "  \"has_grid_layout\":1,\n";
    }

    const std::string body = js.str();
    const std::string sha = chrono::crypto::sha256_hex(body.data(), body.size());
    const std::string full = body + "  \"manifest_sha256\":\"" + sha + "\"\n}\n";

    const fs::path mf = base / "show_manifest.json";
    if (!atomic_write_file(mf, full, res.error)) return res;

    res.ok = true;
    res.manifest_path = lanvid::fs::path_to_utf8(mf);
    res.sha256_hex = sha;
    return res;
}

bool ShowPackageManager::load_show(const std::string &show_dir, const ShowContext &ctx,
                                   bool on_air, bool is_recording, std::string &err) {
    if (on_air) { err = "Blocked: cannot load Show while ON AIR"; return false; }
    if (is_recording) { err = "Blocked: cannot load Show while recording"; return false; }

    const fs::path base = lanvid::fs::utf8_to_path(show_dir);
    const fs::path mf = base / "show_manifest.json";
    std::string doc;
    if (!read_text_file(mf, doc)) { err = "show_manifest.json not found"; return false; }

    /* Verify SHA-256 integrity */
    const size_t sha_pos = doc.find("  \"manifest_sha256\":\"");
    if (sha_pos == std::string::npos) { err = "Corrupt manifest: missing sha256"; return false; }
    std::string expected_sha;
    if (!find_json_str(doc, "manifest_sha256", expected_sha)) { err = "Corrupt sha256 field"; return false; }
    const std::string actual_sha = chrono::crypto::sha256_hex(doc.data(), sha_pos);
    if (actual_sha != expected_sha) { err = "Manifest SHA-256 mismatch"; return false; }

    uint64_t u = 0u;
    float fv = 0.0f;
    std::string sv;

    /* 1. Legacy v1 fallback fields first (overridden by full v2 sidecars when present) */
    if (ctx.bus_graph != nullptr) {
        auto topo = ctx.bus_graph->active_topology();
        if (find_json_u64(doc, "main0_format", u)) topo.main_formats[0] = static_cast<dsp::BusFormat>(u);
        if (find_json_f32(doc, "ch0_fader_db", fv)) topo.ch[0].fader_db = fv;
        if (find_json_u64(doc, "ch0_mix_minus", u)) topo.ch[0].mix_minus = static_cast<uint8_t>(u);
        if (find_json_u64(doc, "ch0_main_mask", u)) topo.ch[0].main_mask = static_cast<uint8_t>(u);
        (void)ctx.bus_graph->publish_topology(topo);
    }

    if (ctx.ch_chain_fx != nullptr && ctx.fx_arena != nullptr) {
        ctx.ch_chain_fx[0].clear(*ctx.fx_arena);
        if (find_json_str(doc, "ch0_chainfx_types", sv) && !sv.empty()) {
            std::stringstream ts(sv);
            std::string item;
            while (std::getline(ts, item, ',')) {
                if (item.empty()) continue;
                const uint32_t ft = static_cast<uint32_t>(std::strtoul(item.c_str(), nullptr, 10));
                if (ft < static_cast<uint32_t>(dsp::ChainFxType::Count)) {
                    (void)ctx.ch_chain_fx[0].add_effect(*ctx.fx_arena, static_cast<dsp::ChainFxType>(ft), 0.5f, 0.5f);
                }
            }
        }
    }

    if (ctx.solo_mon != nullptr) {
        if (find_json_u64(doc, "solo_mode", u)) ctx.solo_mon->set_solo_mode(static_cast<monitor::SoloMode>(u));
        auto cr = ctx.solo_mon->cr_config();
        if (find_json_f32(doc, "cr_dim_db", fv)) cr.dim_db = fv;
        if (find_json_u64(doc, "cr_binaural", u)) cr.binaural_hrtf = (u != 0u);
        ctx.solo_mon->set_cr_config(cr);
    }

    if (ctx.afv != nullptr) {
        if (find_json_u64(doc, "afv_master", u)) ctx.afv->set_master_enable(u != 0u);
        auto c0 = ctx.afv->channel_config(0u);
        if (find_json_u64(doc, "afv_ch0_en", u)) c0.enabled = (u != 0u);
        if (find_json_u64(doc, "afv_ch0_cam_mask", u)) c0.camera_mask = u;
        if (find_json_f32(doc, "afv_ch0_atten_db", fv)) c0.off_atten_db = fv;
        ctx.afv->set_channel_config(0u, c0);
    }

    if (ctx.cue_player != nullptr) {
        auto c0 = ctx.cue_player->slot_config(0u);
        if (find_json_str(doc, "cue0_name", sv)) c0.name = sv;
        if (find_json_str(doc, "cue0_path", sv)) c0.source_path = resolve_media_path(base, sv);
        if (find_json_f32(doc, "cue0_gain_db", fv)) c0.gain_db = fv;
        if (find_json_u64(doc, "cue0_dest", u)) c0.dest_kind = static_cast<CueDestKind>(u);
        ctx.cue_player->set_slot_config(0u, c0);
        std::error_code ec;
        if (!c0.source_path.empty() && fs::exists(lanvid::fs::utf8_to_path(c0.source_path), ec)) {
            (void)ctx.cue_player->load_wav_file(0u, c0.source_path);
        }
    }

    if (ctx.snapshots != nullptr) {
        if (find_json_u64(doc, "snap0_used", u) && u != 0u) {
            std::string sname = "Snapshot 1";
            float glide = 0.0f;
            float fdb = 0.0f;
            (void)find_json_str(doc, "snap0_name", sname);
            (void)find_json_f32(doc, "snap0_glide_ms", glide);
            (void)find_json_f32(doc, "snap0_ch0_fader_db", fdb);
            ctx.snapshots->live_state().ch[0].fader_db = fdb;
            (void)ctx.snapshots->store_snapshot(0u, sname, glide);
        }
    }

    /* 2. Full v2 Sidecars */
    std::string side;
    if (read_text_file(base / "channels_full.dat", side)) {
        graph::GraphTopology topo = ctx.bus_graph ? ctx.bus_graph->active_topology() : graph::GraphTopology{};
        bool topo_modified = false;
        std::istringstream iss(side);
        std::string line;
        while (std::getline(iss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            const auto cols = split_tabs(line);
            if (cols[0] == "MAIN_FMT" && ctx.bus_graph != nullptr) {
                for (uint32_t i = 0u; i < graph::kMainBusses && i + 1u < cols.size(); ++i)
                    topo.main_formats[i] = static_cast<dsp::BusFormat>(std::strtoul(cols[i + 1u].c_str(), nullptr, 10));
                topo_modified = true;
            } else if (cols[0] == "SUB_FMT" && ctx.bus_graph != nullptr) {
                for (uint32_t i = 0u; i < graph::kSubBusses && i + 1u < cols.size(); ++i)
                    topo.sub_formats[i] = static_cast<dsp::BusFormat>(std::strtoul(cols[i + 1u].c_str(), nullptr, 10));
                topo_modified = true;
            } else if (cols[0] == "CH" && cols.size() >= 12u && ctx.bus_graph != nullptr) {
                const uint32_t c = static_cast<uint32_t>(std::strtoul(cols[1].c_str(), nullptr, 10));
                if (c < graph::GraphTopology::kGraphCh) {
                    auto &ch = topo.ch[c];
                    ch.fader_db          = std::strtof(cols[2].c_str(), nullptr);
                    ch.pan               = std::strtof(cols[3].c_str(), nullptr);
                    ch.mute              = (std::strtoul(cols[4].c_str(), nullptr, 10) != 0u);
                    ch.main_mask         = static_cast<uint8_t>(std::strtoul(cols[5].c_str(), nullptr, 10));
                    ch.sub_mask          = static_cast<uint16_t>(std::strtoul(cols[6].c_str(), nullptr, 10));
                    ch.aux_mask          = static_cast<uint16_t>(std::strtoul(cols[7].c_str(), nullptr, 10));
                    ch.mix_minus         = static_cast<uint8_t>(std::strtoul(cols[8].c_str(), nullptr, 10));
                    ch.vca_mask          = static_cast<uint16_t>(std::strtoul(cols[9].c_str(), nullptr, 10));
                    ch.vca_mute_override = (std::strtoul(cols[10].c_str(), nullptr, 10) != 0u);
                    ch.aux_tap           = static_cast<graph::AuxTapPoint>(std::strtoul(cols[11].c_str(), nullptr, 10));
                    for (uint32_t a = 0u; a < graph::kAuxBusses && (12u + a) < cols.size(); ++a) {
                        ch.aux_db[a] = std::strtof(cols[12u + a].c_str(), nullptr);
                    }
                    topo_modified = true;
                }
            } else if (cols[0] == "NAME" && cols.size() >= 3u && ctx.channel_names != nullptr) {
                const size_t idx = static_cast<size_t>(std::strtoul(cols[1].c_str(), nullptr, 10));
                if (idx < 256u) {
                    if (ctx.channel_names->size() <= idx) ctx.channel_names->resize(idx + 1u);
                    (*ctx.channel_names)[idx] = tsv_unescape(cols[2]);
                }
            } else if (cols[0] == "COLOR" && cols.size() >= 3u && ctx.channel_colors != nullptr) {
                const size_t idx = static_cast<size_t>(std::strtoul(cols[1].c_str(), nullptr, 10));
                if (idx < 256u) {
                    if (ctx.channel_colors->size() <= idx) ctx.channel_colors->resize(idx + 1u, 0u);
                    (*ctx.channel_colors)[idx] = static_cast<uint32_t>(std::strtoul(cols[2].c_str(), nullptr, 10));
                }
            }
        }
        if (topo_modified && ctx.bus_graph != nullptr) (void)ctx.bus_graph->publish_topology(topo);
    }

    if (ctx.engine != nullptr && read_text_file(base / "engine_state.dat", side)) {
        std::istringstream iss(side);
        std::string line;
        RoutingPlan pl = ctx.engine->plan_copy();
        while (std::getline(iss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            const auto cols = split_tabs(line);
            if (cols[0] == "MASTER" && cols.size() >= 3u) {
                ctx.engine->master_db.store(std::strtof(cols[1].c_str(), nullptr), std::memory_order_relaxed);
                ctx.engine->master_mute.store(std::strtoul(cols[2].c_str(), nullptr, 10) != 0u, std::memory_order_relaxed);
            } else if (cols[0] == "TRK" && cols.size() >= 13u) {
                const uint32_t t = static_cast<uint32_t>(std::strtoul(cols[1].c_str(), nullptr, 10));
                if (t < kMaxTracks) {
                    auto &tr = ctx.engine->track(t);
                    tr.p.fader_db.store(std::strtof(cols[2].c_str(), nullptr), std::memory_order_relaxed);
                    tr.p.trim_db.store(std::strtof(cols[3].c_str(), nullptr), std::memory_order_relaxed);
                    tr.p.mute.store(std::strtoul(cols[4].c_str(), nullptr, 10) != 0u, std::memory_order_relaxed);
                    tr.p.solo.store(std::strtoul(cols[5].c_str(), nullptr, 10) != 0u, std::memory_order_relaxed);
                    tr.arm.store(std::strtoul(cols[6].c_str(), nullptr, 10) != 0u, std::memory_order_relaxed);
                    tr.pfl.store(std::strtoul(cols[7].c_str(), nullptr, 10) != 0u, std::memory_order_relaxed);
                    tr.dca.store(static_cast<uint16_t>(std::strtoul(cols[8].c_str(), nullptr, 10)), std::memory_order_relaxed);
                    pl.ch[t].pgm    = (std::strtoul(cols[9].c_str(), nullptr, 10) != 0u);
                    pl.ch[t].clean  = (std::strtoul(cols[10].c_str(), nullptr, 10) != 0u);
                    pl.ch[t].stem   = static_cast<uint8_t>(std::strtoul(cols[11].c_str(), nullptr, 10));
                    pl.ch[t].aux_on = static_cast<uint16_t>(std::strtoul(cols[12].c_str(), nullptr, 10));
                    for (uint32_t a = 0u; a < kAux && (13u + a) < cols.size(); ++a) {
                        tr.aux_db[a].store(std::strtof(cols[13u + a].c_str(), nullptr), std::memory_order_relaxed);
                    }
                }
            } else if (cols[0] == "BUS" && cols.size() >= 6u) {
                const uint32_t b = static_cast<uint32_t>(std::strtoul(cols[1].c_str(), nullptr, 10));
                if (b < kBusCount) {
                    ctx.engine->bus(b).level_db.store(std::strtof(cols[2].c_str(), nullptr), std::memory_order_relaxed);
                    ctx.engine->bus(b).mute.store(std::strtoul(cols[3].c_str(), nullptr, 10) != 0u, std::memory_order_relaxed);
                    pl.bus[b].to_pgm   = (std::strtoul(cols[4].c_str(), nullptr, 10) != 0u);
                    pl.bus[b].to_clean = (std::strtoul(cols[5].c_str(), nullptr, 10) != 0u);
                }
            } else if (cols[0] == "DCA" && cols.size() >= 4u) {
                const uint32_t d = static_cast<uint32_t>(std::strtoul(cols[1].c_str(), nullptr, 10));
                if (d < kDca) {
                    ctx.engine->dca(d).level_db.store(std::strtof(cols[2].c_str(), nullptr), std::memory_order_relaxed);
                    ctx.engine->dca(d).mute.store(std::strtoul(cols[3].c_str(), nullptr, 10) != 0u, std::memory_order_relaxed);
                }
            }
        }
        ctx.engine->edit([&pl](RoutingPlan &dst) { dst = pl; });
        ctx.engine->touch();
    }

    if (ctx.ch_chain_fx != nullptr && ctx.fx_arena != nullptr && read_text_file(base / "chain_fx_full.dat", side)) {
        for (uint32_t ch = 0u; ch < 64u; ++ch) ctx.ch_chain_fx[ch].clear(*ctx.fx_arena);
        std::istringstream iss(side);
        std::string line;
        while (std::getline(iss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            const auto cols = split_tabs(line);
            if (cols[0] == "FX" && cols.size() >= 8u) {
                const uint32_t ch = static_cast<uint32_t>(std::strtoul(cols[1].c_str(), nullptr, 10));
                const uint32_t ft = static_cast<uint32_t>(std::strtoul(cols[2].c_str(), nullptr, 10));
                if (ch < 64u && ft < static_cast<uint32_t>(dsp::ChainFxType::Count)) {
                    const bool byp  = (std::strtoul(cols[3].c_str(), nullptr, 10) != 0u);
                    const float wet = std::strtof(cols[4].c_str(), nullptr);
                    const float amt = std::strtof(cols[5].c_str(), nullptr);
                    const float p1  = std::strtof(cols[6].c_str(), nullptr);
                    const float p2  = std::strtof(cols[7].c_str(), nullptr);
                    const int32_t rack_pos = ctx.ch_chain_fx[ch].add_effect(*ctx.fx_arena, static_cast<dsp::ChainFxType>(ft), wet, amt);
                    if (rack_pos >= 0) {
                        const int32_t arena_slot = ctx.ch_chain_fx[ch].slot_at(static_cast<uint32_t>(rack_pos));
                        if (auto *inst = ctx.fx_arena->get(arena_slot)) {
                            inst->params.bypass = byp;
                            inst->params.param1 = p1;
                            inst->params.param2 = p2;
                        }
                    }
                }
            }
        }
    }

    if (ctx.patch_matrix != nullptr && read_text_file(base / "patch_matrix.json", side)) {
        (void)ctx.patch_matrix->deserialize_json(side);
    }

    if (ctx.nle_timeline != nullptr && read_text_file(base / "nle_clips.dat", side)) {
        ctx.nle_timeline->clear_all();
        std::istringstream iss(side);
        std::string line;
        while (std::getline(iss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            const auto cols = split_tabs(line);
            if (cols[0] == "CLIP" && cols.size() >= 14u) {
                nle::AudioClip c{};
                c.id                 = std::strtoull(cols[1].c_str(), nullptr, 10);
                c.track_index        = static_cast<uint32_t>(std::strtoul(cols[2].c_str(), nullptr, 10));
                c.timeline_start_smp = std::strtoull(cols[3].c_str(), nullptr, 10);
                c.length_smp         = std::strtoull(cols[4].c_str(), nullptr, 10);
                c.source_offset_smp  = std::strtoull(cols[5].c_str(), nullptr, 10);
                c.clip_gain_db       = std::strtof(cols[6].c_str(), nullptr);
                c.mute               = (std::strtoul(cols[7].c_str(), nullptr, 10) != 0u);
                c.phase_invert       = (std::strtoul(cols[8].c_str(), nullptr, 10) != 0u);
                c.color_rgba         = static_cast<uint32_t>(std::strtoul(cols[9].c_str(), nullptr, 10));
                c.fade_in_smp        = std::strtoull(cols[10].c_str(), nullptr, 10);
                c.fade_out_smp       = std::strtoull(cols[11].c_str(), nullptr, 10);
                c.name               = tsv_unescape(cols[12]);
                c.source_path        = resolve_media_path(base, tsv_unescape(cols[13]));
                (void)ctx.nle_timeline->add_audio_clip(std::move(c));
            }
        }
    }

    if (ctx.cartwall_pads != nullptr && read_text_file(base / "cartwall_pads.dat", side)) {
        ctx.cartwall_pads->clear();
        std::istringstream iss(side);
        std::string line;
        while (std::getline(iss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            const auto cols = split_tabs(line);
            if (cols[0] == "PAD" && cols.size() >= 6u) {
                ShowCartwallPadState p{};
                p.pad_index   = static_cast<uint32_t>(std::strtoul(cols[1].c_str(), nullptr, 10));
                p.gain_db     = std::strtof(cols[2].c_str(), nullptr);
                p.loop        = (std::strtoul(cols[3].c_str(), nullptr, 10) != 0u);
                p.name        = tsv_unescape(cols[4]);
                p.source_path = resolve_media_path(base, tsv_unescape(cols[5]));
                ctx.cartwall_pads->push_back(std::move(p));
            }
        }
    }

    if (ctx.grid_layout != nullptr && read_text_file(base / "grid_layout.dat", side)) {
        std::istringstream iss(side);
        std::string line;
        while (std::getline(iss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const auto cols = split_tabs(line);
            if (cols.size() >= 12u && cols[0] == "GRID") {
                ctx.grid_layout->grid_layout       = static_cast<uint8_t>(std::strtoul(cols[1].c_str(), nullptr, 10));
                ctx.grid_layout->col_split         = std::strtof(cols[2].c_str(), nullptr);
                ctx.grid_layout->row_split         = std::strtof(cols[3].c_str(), nullptr);
                ctx.grid_layout->master_w          = std::strtof(cols[4].c_str(), nullptr);
                ctx.grid_layout->bridge_h          = std::strtof(cols[5].c_str(), nullptr);
                ctx.grid_layout->panel_master_dock = (std::strtoul(cols[6].c_str(), nullptr, 10) != 0u);
                ctx.grid_layout->panel_dock_dsp    = (std::strtoul(cols[7].c_str(), nullptr, 10) != 0u);
                ctx.grid_layout->panel_dock_r128   = (std::strtoul(cols[8].c_str(), nullptr, 10) != 0u);
                ctx.grid_layout->panel_dock_fx     = (std::strtoul(cols[9].c_str(), nullptr, 10) != 0u);
                ctx.grid_layout->panel_dock_rec    = (std::strtoul(cols[10].c_str(), nullptr, 10) != 0u);
                ctx.grid_layout->strip_width       = static_cast<uint8_t>(std::strtoul(cols[11].c_str(), nullptr, 10));
            }
        }
    }

    return true;
}

bool ShowPackageManager::collect_and_copy_media(const std::string &show_dir, const ShowContext &ctx,
                                                bool on_air, bool is_recording,
                                                uint32_t &copied_count_out, std::string &err) {
    copied_count_out = 0u;
    if (on_air) { err = "Blocked: Collect & Copy Media forbidden while ON AIR"; return false; }
    if (is_recording) { err = "Blocked: Collect & Copy Media forbidden while Recording"; return false; }
    if (!create_package_layout(show_dir, err)) return false;

    const fs::path base = lanvid::fs::utf8_to_path(show_dir);
    const fs::path media_dir = base / "Media";
    std::error_code ec;
    fs::create_directories(media_dir, ec);

    auto copy_one = [&](std::string &path_str) {
        if (path_str.empty()) return;
        const fs::path orig = lanvid::fs::utf8_to_path(path_str);
        const fs::path src = orig.is_relative() ? (base / orig) : orig;
        std::error_code lec;
        if (!fs::exists(src, lec) || fs::is_directory(src, lec)) return;
        const fs::path fname = src.filename();
        const fs::path dst = media_dir / fname;
        if (!fs::equivalent(src, dst, lec)) {
            lec.clear();
            fs::copy_file(src, dst, fs::copy_options::overwrite_existing, lec);
            if (lec) return;
        }
        path_str = "Media/" + lanvid::fs::path_to_utf8(fname);
        ++copied_count_out;
    };

    if (ctx.nle_timeline != nullptr) {
        for (auto &clip : ctx.nle_timeline->audio_clips_mut()) {
            copy_one(clip.source_path);
        }
        ctx.nle_timeline->publish_rt_snapshot();
    }
    if (ctx.cartwall_pads != nullptr) {
        for (auto &pad : *ctx.cartwall_pads) {
            copy_one(pad.source_path);
        }
    }
    return true;
}

bool ShowPackageManager::collect_and_archive_multitracks(const std::string &show_dir,
                                                         const std::vector<std::string> &external_rec_paths,
                                                         bool on_air, bool is_recording,
                                                         uint32_t &archived_count_out, std::string &err) {
    archived_count_out = 0u;
    if (on_air) { err = "Blocked: Collect & Archive forbidden while ON AIR"; return false; }
    if (is_recording) { err = "Blocked: Collect & Archive forbidden while Recording"; return false; }
    if (!create_package_layout(show_dir, err)) return false;

    std::error_code ec;
    const fs::path rec_dir = lanvid::fs::utf8_to_path(show_dir) / "recordings";
    for (const auto &p : external_rec_paths) {
        const fs::path src = lanvid::fs::utf8_to_path(p);
        if (!fs::exists(src, ec)) continue;
        fs::copy_file(src, rec_dir / src.filename(), fs::copy_options::overwrite_existing, ec);
        if (!ec) ++archived_count_out;
    }
    return true;
}

bool ShowPackageManager::apply_factory_template(FactoryTemplate tmpl, const ShowContext &ctx,
                                                bool on_air, bool is_recording, std::string &err) {
    if (on_air) { err = "Blocked: cannot apply template while ON AIR"; return false; }
    if (is_recording) { err = "Blocked: cannot apply template while recording"; return false; }

    if (ctx.bus_graph != nullptr) {
        auto topo = ctx.bus_graph->active_topology();
        switch (tmpl) {
        case FactoryTemplate::Concert64:
            topo.main_formats[0] = dsp::BusFormat::Stereo;
            for (uint32_t c = 0u; c < 64u; ++c) { topo.ch[c].main_mask = 1u; topo.ch[c].mix_minus = 0u; }
            break;
        case FactoryTemplate::BroadcastSplit256:
            topo.main_formats[0] = dsp::BusFormat::Stereo;
            topo.main_formats[1] = dsp::BusFormat::Surround51;
            for (uint32_t c = 0u; c < 64u; ++c) { topo.ch[c].main_mask = 3u; }
            break;
        case FactoryTemplate::ObsLanVidStudio:
            topo.main_formats[0] = dsp::BusFormat::Stereo;
            if (ctx.afv != nullptr) {
                ctx.afv->set_master_enable(true);
                for (uint32_t c = 0u; c < 8u; ++c) {
                    monitor::AfvChannelConfig ac{};
                    ac.enabled = true; ac.camera_mask = (1ull << c); ac.off_atten_db = -18.0f; ac.pvw_prewarm = true;
                    ctx.afv->set_channel_config(c, ac);
                }
            }
            break;
        case FactoryTemplate::PodcastMixMinus4:
            topo.main_formats[0] = dsp::BusFormat::Stereo;
            for (uint32_t g = 0u; g < 4u; ++g) {
                topo.ch[g].main_mask = 1u;
                topo.ch[g].mix_minus = static_cast<uint8_t>(g + 1u);
            }
            break;
        default:
            break;
        }
        (void)ctx.bus_graph->publish_topology(topo);
    }
    return true;
}

ShowSaveResult ShowPackageManager::save_user_template(const std::string &template_dir, const std::string &name,
                                                      const ShowContext &ctx) {
    return save_show(template_dir, name, ctx);
}

bool ShowPackageManager::load_user_template(const std::string &template_dir, const ShowContext &ctx,
                                            bool on_air, bool is_recording, std::string &err) {
    return load_show(template_dir, ctx, on_air, is_recording, err);
}

} /* namespace daw::show */
