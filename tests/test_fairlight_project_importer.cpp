/*
 * BroadcastDAW v6.5.0 — Fairlight Live (.flm) Project Importer & ChronoFX (.cfx) Mapper Unit Test
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 */
#include "project/fairlight_importer.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <vector>

namespace fs = std::filesystem;

namespace {
int g_fail = 0;
#define CHECK(cond, msg) do { \
    if (!(cond)) { std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); ++g_fail; } \
} while (0)
} /* namespace */

int main() {
    using daw::project::FairlightLiveImporter;

    /* 1. Verify 1:1 mapping of all major Fairlight / Waves / FabFilter / Valhalla / UADx plugins to ChronoFX (.cfx) */
    CHECK(FairlightLiveImporter::map_plugin_to_cfx("vst3:5653545343484D73736C6368616E6E65", "SSLChannel Mono") == "UnisonStrip-British73-SSL.cfx", "map SSLChannel");
    CHECK(FairlightLiveImporter::map_plugin_to_cfx("vst3:565354534C435373736C636F6D702073", "SSLComp Stereo") == "CompStress-VCAPro.cfx", "map SSLComp");
    CHECK(FairlightLiveImporter::map_plugin_to_cfx("vst3:56535454474C536172207467206D6173", "Abbey Road TG Mastering Live St") == "MasterOzone-StabilizerSuite.cfx", "map Abbey Road TG");
    CHECK(FairlightLiveImporter::map_plugin_to_cfx("vst3:ED57BD725C60467EA64DD2F400758B6F", "Pro-Q 4") == "ChronoQ-24.cfx", "map Pro-Q 4");
    CHECK(FairlightLiveImporter::map_plugin_to_cfx("vst3:CD4CA2F2009849AC00439BB9001CB96A", "Fresh Air") == "PassiveTube-MasteringEQ.cfx", "map Fresh Air");
    CHECK(FairlightLiveImporter::map_plugin_to_cfx("vst3:8D067533D8A0491DBAA36C064C6ABBFB", "Saturn 2") == "Decapitate5-CultureTube.cfx", "map Saturn 2");
    CHECK(FairlightLiveImporter::map_plugin_to_cfx("vst3:5653547665653376616C68616C6C6176", "ValhallaVintageVerb") == "VintageSpace-70s80sNow.cfx", "map ValhallaVintageVerb");
    CHECK(FairlightLiveImporter::map_plugin_to_cfx("vst3:56535473686D7276616C68616C6C6173", "ValhallaShimmer") == "SuperCloud-ShimmerWarp.cfx", "map ValhallaShimmer");
    CHECK(FairlightLiveImporter::map_plugin_to_cfx("vst3:56535453704D6476616C68616C6C6173", "ValhallaSpaceModulator") == "Dimension-Chorus2290.cfx", "map ValhallaSpaceModulator");
    CHECK(FairlightLiveImporter::map_plugin_to_cfx("vst3:5653544C564C4D77617665732074756E", "Waves Tune Real-Time Mono") == "PitchLive-ZeroTune.cfx", "map Waves Tune RT");
    CHECK(FairlightLiveImporter::map_plugin_to_cfx("vst3:ABCDEF019182FAEB554144785533444A", "UADx LA-2A Tube Compressor") == "CompOpto-2ADual.cfx", "map UADx LA-2A");
    CHECK(FairlightLiveImporter::map_plugin_to_cfx("vst3:5653544C52444D766F63616C20726964", "Vocal Rider Live Mono") == "BroadcastRider-AGC.cfx", "map Vocal Rider");
    CHECK(FairlightLiveImporter::map_plugin_to_cfx("vst3:56535453424D4D7375626D6172696E65", "Submarine Mono") == "SubHarmonic-BassForge.cfx", "map Submarine");
    CHECK(FairlightLiveImporter::map_plugin_to_cfx("vst3:56535447415453633120676174652073", "C1 gate Stereo") == "StageGate-DeBleed.cfx", "map C1 Gate");

    /* 2. Verify clean-room RFC 1951 inflate_zlib on a stored zlib stream ("FairlightOK!") */
    const uint8_t stored_zlib[] = {
        0x78u, 0x01u, 0x01u, 0x0Cu, 0x00u, 0xF3u, 0xFFu,
        'F','a','i','r','l','i','g','h','t','O','K','!',
        0x1Cu, 0x1Du, 0x04u, 0x5Au
    };
    std::vector<uint8_t> inflated;
    CHECK(FairlightLiveImporter::inflate_zlib(stored_zlib, sizeof(stored_zlib), inflated), "inflate_zlib stored block");
    CHECK(inflated.size() == 12u && std::memcmp(inflated.data(), "FairlightOK!", 12u) == 0, "inflate_zlib exact payload");

    /* 3. Build a synthetic FLStudioModel.bin and test full parse -> apply -> save .bdshow -> report + CFX verify */
    const fs::path work = fs::temp_directory_path() / "bdaw_fl_importer_test";
    std::error_code ec;
    fs::remove_all(work, ec);
    fs::create_directories(work, ec);

    const fs::path syn_bin = work / "Synthetic_Show.bin";
    {
        std::vector<uint8_t> m(4096u, 0u);
        m[0] = 0x66u; m[1] = 0x88u; m[2] = 0x66u; m[3] = 0x77u; /* FLStudioModel magic */
        auto put = [&](size_t off, const std::string &s) { std::memcpy(m.data() + off, s.data(), s.size()); };
        /* Plugin 0: TRK[0] Slot 0 ValhallaVintageVerb */
        const uint32_t key0 = 0x00000000u;
        std::memcpy(m.data() + 100u - 12u, &key0, 4u);
        put(100u, "vst3:5653547665653376616C68616C6C6176");
        put(150u, "ValhallaVintageVerb");
        put(200u, "<ValhallaVintageVerb presetName=\"Fat Drums\" Mix=\"1.0\" Decay=\"0.25\" PreDelay=\"0.12\" Size=\"0.7\"/>");
        /* Track list & Bus list */
        put(1000u, "LogicalIOController  VB-Matrix VASIO-64A");
        put(2000u, std::string("Kick\0Snare\0Vlad\0Speaker\0", 24u));
        put(2600u, std::string("Main Out\0Drums\0Vocals\0Snare Rev\0", 32u));
        std::ofstream f(syn_bin, std::ios::binary);
        f.write(reinterpret_cast<const char *>(m.data()), static_cast<std::streamsize>(m.size()));
    }

    auto parsed = FairlightLiveImporter::parse_flm_readonly(syn_bin.string());
    CHECK(parsed.ok && parsed.tracks_imported >= 4u && parsed.plugins_imported == 1u, "Synthetic FLStudioModel parsed");
    CHECK(parsed.plugins[0].cfx_capsule == "VintageSpace-70s80sNow.cfx", "Synthetic Valhalla mapped to VintageSpace");

    const char *cfx_dir_env = std::getenv("CFX_PLUGINS_DIR");
    const std::string cfx_dir = (cfx_dir_env != nullptr) ? cfx_dir_env : "";
    auto eng = std::make_unique<daw::Engine>();
    daw::project::FairlightImportResult out_res{};
    const fs::path out_show = work / "Synthetic_Show.bdshow";
    CHECK(FairlightLiveImporter::apply_and_save_bdshow(parsed, *eng, out_show.string(), cfx_dir, !cfx_dir.empty(), out_res),
          "apply_and_save_bdshow succeeded");
    CHECK(fs::exists(out_show / "show_manifest.json") && fs::exists(out_show / "fairlight_migration.json") &&
          fs::exists(out_show / "patch_matrix.json"), "All .bdshow artifacts created");
    CHECK(out_res.cfx_nan_inf_count == 0u, "CFX verification 0 NaN/Inf");

    const fs::path rep = work / "report.md";
    CHECK(FairlightLiveImporter::write_markdown_report(out_res, rep.string()) && fs::exists(rep), "Markdown report written");

    std::printf("PASS test_fairlight_project_importer: tracks=%u plugins=%u cfx_ok=%u nan_inf=%u fail=%d\n",
                out_res.tracks_imported, out_res.plugins_imported, out_res.cfx_verified_ok, out_res.cfx_nan_inf_count, g_fail);

    fs::remove_all(work, ec);
    return g_fail == 0 ? 0 : 1;
}
