/*
 * BroadcastDAW v4.7.0 — Self-Contained Show Package (.bdshow) & Factory/User Templates Implementation
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 */
#include "project/show_package.hpp"
#include "core/crypto_primitives.hpp"
#include <lanvid/fs_utf8.hpp>

#include <cstdio>
#include <filesystem>
#include <fstream>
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
    out_copied_path = dst.string();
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

    std::ostringstream js;
    js << "{\n";
    js << "  \"schema\":\"bdshow-v1\",\n";
    js << "  \"daw_version\":\"4.7.0\",\n";
    js << "  \"show_name\":\"" << json_escape(show_name) << "\",\n";

    /* Phase 1: Bus Graph + ChainFX */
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

    const std::string body = js.str();
    const std::string sha = chrono::crypto::sha256_hex(body.data(), body.size());
    const std::string full = body + "  \"manifest_sha256\":\"" + sha + "\"\n}\n";

    const fs::path mf = lanvid::fs::utf8_to_path(show_dir) / "show_manifest.json";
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

    const fs::path mf = lanvid::fs::utf8_to_path(show_dir) / "show_manifest.json";
    std::ifstream f(mf, std::ios::binary);
    if (!f) { err = "show_manifest.json not found"; return false; }
    std::ostringstream ss;
    ss << f.rdbuf();
    const std::string doc = ss.str();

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
        if (find_json_str(doc, "cue0_path", sv)) c0.source_path = sv;
        if (find_json_f32(doc, "cue0_gain_db", fv)) c0.gain_db = fv;
        if (find_json_u64(doc, "cue0_dest", u)) c0.dest_kind = static_cast<CueDestKind>(u);
        ctx.cue_player->set_slot_config(0u, c0);
        if (!c0.source_path.empty() && fs::exists(c0.source_path)) {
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
    const fs::path rec_dir = fs::path(show_dir) / "recordings";
    for (const auto &p : external_rec_paths) {
        const fs::path src(p);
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
