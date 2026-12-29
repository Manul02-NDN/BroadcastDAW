/*
 * BroadcastDAW v4.7.0 — Self-Contained Show Package (.bdshow) & Factory/User Templates
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 *
 * Directory layout:
 *   <ShowName>.bdshow/
 *     show_manifest.json   (atomic write tmp -> flush -> rename + SHA-256 integrity hash)
 *     snapshots/
 *     cues_audio/          (auto-copied WAV/BWF cue files off-RT)
 *     recordings/          (populated ONLY by explicit Collect & Archive when NOT recording & NOT ON AIR)
 *     templates/
 */
#ifndef DAW_SHOW_PACKAGE_HPP
#define DAW_SHOW_PACKAGE_HPP

#include "dsp/chain_fx.hpp"
#include "engine/bus_graph.hpp"
#include "engine/cue_player.hpp"
#include "engine/daw_patch_matrix.hpp"
#include "engine/nle_timeline.hpp"
#include "engine/snapshots_actions.hpp"
#include "engine/solo_monitor.hpp"
#include "engine/talkback_afv.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace daw { class Engine; }

namespace daw::show {

enum class FactoryTemplate : uint8_t {
    Concert64         = 0, /* ChronoOS 64-ch Live Concert */
    BroadcastSplit256 = 1, /* ChronoOS 256-ch Broadcast Split */
    ObsLanVidStudio   = 2, /* OBS + LanVid Multi-Cam Studio (AFV Ready) */
    PodcastMixMinus4  = 3, /* Podcast & Remote Guests (4x Mix-Minus) */
    Count             = 4
};

const char *factory_template_name(FactoryTemplate t) noexcept;

struct ShowGridLayoutState {
    uint8_t grid_layout       = 0u;    /* GridLayout enum */
    float   col_split         = 0.58f;
    float   row_split         = 0.52f;
    float   master_w          = 296.0f;
    float   bridge_h          = 78.0f;
    bool    panel_master_dock = true;
    bool    panel_dock_dsp    = false;
    bool    panel_dock_r128   = false;
    bool    panel_dock_fx     = false;
    bool    panel_dock_rec    = false;
    uint8_t strip_width       = 1u;    /* StripWidth enum */
};

struct ShowCartwallPadState {
    uint32_t    pad_index   = 0u;
    std::string name;
    std::string source_path;
    float       gain_db     = 0.0f;
    bool        loop        = false;
};

struct ShowContext {
    graph::BroadcastBusGraph          *bus_graph      = nullptr;
    dsp::FixedFxArena                 *fx_arena       = nullptr;
    dsp::ChainFxRack                  *ch_chain_fx    = nullptr; /* array[64] */
    monitor::SoloMonitorEngine        *solo_mon       = nullptr;
    monitor::TalkbackMatrix           *talkback       = nullptr;
    monitor::AfvEngine                *afv            = nullptr;
    CuePlayer                         *cue_player     = nullptr;
    SnapshotManager                   *snapshots      = nullptr;
    ActionGpioEngine                  *actions        = nullptr;
    /* Full-state v2 extensions (all optional, nullptr-safe) */
    matrix::DawPatchMatrix            *patch_matrix   = nullptr;
    nle::NleTimelineEngine            *nle_timeline   = nullptr;
    ShowGridLayoutState               *grid_layout    = nullptr;
    std::vector<ShowCartwallPadState> *cartwall_pads  = nullptr;
    std::vector<std::string>          *channel_names  = nullptr; /* up to 256 */
    std::vector<uint32_t>             *channel_colors = nullptr; /* up to 256 */
    Engine                            *engine         = nullptr; /* live Engine tracks/routing */
};

struct ShowSaveResult {
    bool        ok = false;
    std::string manifest_path;
    std::string sha256_hex;
    std::string error;
};

class ShowPackageManager {
public:
    /* Ensure <show_dir>/ subdirectories exist */
    static bool create_package_layout(const std::string &show_dir, std::string &err);

    /* Auto-copy a WAV/BWF file into <show_dir>/cues_audio/ and load it into CuePlayer (off-RT) */
    static bool import_cue_audio(const std::string &show_dir, CuePlayer &player, uint32_t slot,
                                 const std::string &src_wav_path, std::string &out_copied_path, std::string &err);

    /* Atomic save (tmp -> flush -> rename) of show_manifest.json + full sidecars with SHA-256 checksum */
    static ShowSaveResult save_show(const std::string &show_dir, const std::string &show_name,
                                    const ShowContext &ctx);

    /* Load show_manifest.json + full sidecars; HARD-BLOCKED if on_air == true or is_recording == true! */
    static bool load_show(const std::string &show_dir, const ShowContext &ctx,
                          bool on_air, bool is_recording, std::string &err);

    /* Collect & Copy external NLE/Cartwall/Cue WAV media into <show_dir>/Media/ and rewrite paths to relative Media/<file> */
    static bool collect_and_copy_media(const std::string &show_dir, const ShowContext &ctx,
                                       bool on_air, bool is_recording,
                                       uint32_t &copied_count_out, std::string &err);

    /* Collect & Archive external RF64 recordings into <show_dir>/recordings/; HARD-BLOCKED if on_air || is_recording */
    static bool collect_and_archive_multitracks(const std::string &show_dir,
                                                const std::vector<std::string> &external_rec_paths,
                                                bool on_air, bool is_recording,
                                                uint32_t &archived_count_out, std::string &err);

    /* Apply one of the 4 Factory Templates; HARD-BLOCKED if on_air || is_recording */
    static bool apply_factory_template(FactoryTemplate tmpl, const ShowContext &ctx,
                                       bool on_air, bool is_recording, std::string &err);

    /* User Templates (saved as .bdshow inside <templates_root>/<name>.bdshow) */
    static ShowSaveResult save_user_template(const std::string &template_dir, const std::string &name,
                                             const ShowContext &ctx);
    static bool load_user_template(const std::string &template_dir, const ShowContext &ctx,
                                   bool on_air, bool is_recording, std::string &err);
};

} /* namespace daw::show */
#endif /* DAW_SHOW_PACKAGE_HPP */
