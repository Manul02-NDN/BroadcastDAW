/*
 * BroadcastDAW v6.5.0 — Native Blackmagic Fairlight Live (.flm) Project Importer & ChronoFX (.cfx) Mapper
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 *
 * 100% Sovereign MIT C++20: zero third-party libraries (includes clean-room RFC 1951 DEFLATE/zlib decoder
 * to decompress Fairlight FLStudioModelBA directly from read-only .flm SQLite project files).
 * Extracts tracks, mono/stereo formats, Sub/Aux/Main/VCA buses, Aux sends, DawPatchMatrix IO patching,
 * and all VST3/FairlightFX plugin instances (Waves XML, Valhalla XML, UADx, FabFilter FFBS, Slate, Trackspacer)
 * mapped 1:1 onto Ed25519-signed ChronoFX (.cfx) capsules.
 */
#ifndef DAW_FAIRLIGHT_IMPORTER_HPP
#define DAW_FAIRLIGHT_IMPORTER_HPP

#include "engine/daw_engine.hpp"
#include "project/show_package.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace daw::project {

struct FlAuxSend {
    uint32_t    bus_index  = 0u;
    std::string bus_name;
    float       level_db   = -12.0f;
    bool        pre_fader  = false;
    float       pan        = 0.0f;
    bool        enabled    = true;
};

struct FlChannel {
    uint32_t    index         = 0u; /* 0-based channel index */
    uint32_t    mono_slot_id  = 0u; /* Fairlight mono strip index (stereo uses 2) */
    std::string name;
    bool        stereo        = false;
    uint32_t    color_rgb     = 0x6490E2u;
    uint16_t    io_input_ch   = 0u; /* 1-based ASIO / CrossLink input channel */
    float       trim_db       = 0.0f;
    float       delay_ms      = 0.0f;
    bool        phase_invert  = false;
    float       fader_db      = 0.0f;
    float       pan           = 0.0f;
    bool        mute          = false;
    bool        solo_safe     = false;
    uint8_t     sub_bus       = 0u; /* 0 = direct Main, 1..15 = Sub/Group bus */
    uint8_t     vca_group     = 0u; /* 0 = none, 1..16 = VCA */
    std::vector<FlAuxSend> sends;
};

struct FlBus {
    uint32_t    index      = 0u;
    std::string name;
    uint8_t     kind       = 0u; /* 0=Main, 1=Sub, 2=Aux/FX, 3=VCA */
    bool        stereo     = true;
    float       fader_db   = 0.0f;
    bool        mute       = false;
};

struct FlPluginMapping {
    uint32_t    owner_kind      = 0u; /* 0=Track, 7=Bus */
    uint32_t    owner_slot      = 0u; /* Fairlight strip_idx */
    std::string owner_name;
    uint32_t    insert_slot     = 0u; /* 0..5 */
    std::string original_uid;
    std::string original_name;
    std::string original_preset;
    std::string cfx_capsule;          /* e.g. "UnisonStrip-British73-SSL.cfx" */
    std::string param_summary;        /* human-readable extracted Hz/dB/ms/Ratio/Mix */
    std::array<float, 8> cfx_params{}; /* normalized / real-world mapped parameters */
    uint32_t    cfx_param_count = 0u;
};

struct FairlightImportResult {
    bool        ok = false;
    std::string error;
    std::string show_name;
    std::string source_flm_path;
    std::string output_bdshow_dir;
    std::string io_driver_name;
    uint32_t    tracks_imported   = 0u;
    uint32_t    buses_imported    = 0u;
    uint32_t    vcas_imported     = 0u;
    uint32_t    sends_imported    = 0u;
    uint32_t    plugins_imported  = 0u;
    uint32_t    cfx_verified_ok   = 0u;
    uint32_t    cfx_nan_inf_count = 0u;
    std::string manifest_sha256;

    std::vector<FlChannel>       channels;
    std::vector<FlBus>           buses;
    std::vector<std::string>     vca_names;
    std::vector<FlPluginMapping> plugins;
};

class FairlightLiveImporter {
public:
    /* Clean-room RFC 1951 DEFLATE / zlib decompression (0 third-party dependencies) */
    static bool inflate_zlib(const uint8_t *src, size_t src_len, std::vector<uint8_t> &out, size_t max_out = 32u << 20);

    /* Read-only parse of Fairlight Live .flm (SQLite + qCompress FLStudioModelBA) or raw FLStudioModel.bin */
    static FairlightImportResult parse_flm_readonly(const std::string &flm_path);

    /* Apply parsed Fairlight model into BroadcastDAW Engine (BusGraph, DawPatchMatrix, ChainFX, ShowPackage) */
    static bool apply_and_save_bdshow(const FairlightImportResult &parsed,
                                      Engine &engine,
                                      const std::string &out_bdshow_dir,
                                      const std::string &cfx_plugins_dir,
                                      bool verify_cfx_capsules,
                                      FairlightImportResult &out_result);

    /* Generate detailed Markdown migration report */
    static bool write_markdown_report(const FairlightImportResult &res, const std::string &report_path);

    /* Map any Fairlight/VST3 plugin name + UID to one of our 50 ChronoFX (.cfx) capsules */
    static std::string map_plugin_to_cfx(const std::string &vst_uid, const std::string &plugin_name);
};

} /* namespace daw::project */
#endif /* DAW_FAIRLIGHT_IMPORTER_HPP */
