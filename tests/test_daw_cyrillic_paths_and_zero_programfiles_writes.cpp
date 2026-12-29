#include "disk/wav.hpp"
#include "engine/daw_engine.hpp"
#include "engine/offline_bounce.hpp"
#include "project/show_package.hpp"
#include "ui/cfx_ui_shell.hpp"
#include "ui/daw_ui.hpp"
#include "chronofx_rack_engine.hpp"

#include <lanvid/fs_utf8.hpp>

#include <cmath>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

int main() {
    namespace fs = std::filesystem;

    const std::string tmp_root = lanvid::fs::path_to_utf8(fs::temp_directory_path());
    /* Deep Ukrainian Cyrillic path: "Тест_Студія_ЇЄҐ/Ранковий Ефір Ґанок" */
    const std::string cyr_root = tmp_root +
        "/\xD0\xA2\xD0\xB5\xD1\x81\xD1\x82_\xD0\xA1\xD1\x82\xD1\x83\xD0\xB4\xD1\x96\xD1\x8F_\xD0\x87\xD0\x84\xD2\x90";
    const std::string cyr_dir = cyr_root +
        "/\xD0\xA0\xD0\xB0\xD0\xBD\xD0\xBA\xD0\xBE\xD0\xB2\xD0\xB8\xD0\xB9 \xD0\x95\xD1\x84\xD1\x96\xD1\x80 \xD2\x90\xD0\xB0\xD0\xBD\xD0\xBE\xD0\xBA";

    std::error_code ec;
    fs::remove_all(lanvid::fs::utf8_to_path(cyr_root), ec);
    fs::create_directories(lanvid::fs::utf8_to_path(cyr_dir), ec);
    if (ec) {
        std::cerr << "[FAIL] create Cyrillic test dir failed: " << ec.message() << "\n";
        return 1;
    }

    /* 1. Save & reload .bdshow package in Cyrillic path */
    const std::string show_dir = cyr_dir + "/\xD0\xA8\xD0\xBE\xD1\x83_\xD0\x87\xD0\xB6\xD0\xB0\xD0\xBA.bdshow";
    daw::show::ShowContext sctx{};
    const auto saved = daw::show::ShowPackageManager::save_show(show_dir, "Ранковий Ефір", sctx);
    if (!saved.ok) {
        std::cerr << "[FAIL] save_show Cyrillic failed: " << saved.error << "\n";
        return 2;
    }
    std::string err;
    if (!daw::show::ShowPackageManager::load_show(show_dir, sctx, false, false, err)) {
        std::cerr << "[FAIL] load_show Cyrillic failed: " << err << "\n";
        return 3;
    }

    /* 2. Write & read 24-bit BWF WAV in Cyrillic path */
    const std::string wav_path = cyr_dir + "/track_001.wav";
    {
        daw::disk::WavWriter w;
        daw::disk::BextInfo bext{};
        bext.description = "Cyrillic Test";
        if (!w.open(wav_path, 48000u, 24u, bext)) {
            std::cerr << "[FAIL] WavWriter::open Cyrillic failed\n";
            return 4;
        }
        std::vector<int32_t> pcm(2400u, 0);
        for (size_t i = 0; i < pcm.size(); ++i) {
            pcm[i] = static_cast<int32_t>(std::sin(2.0 * 3.14159265 * 1000.0 * static_cast<double>(i) / 48000.0) * 1000000.0);
        }
        if (!w.write(pcm.data(), static_cast<uint32_t>(pcm.size())) || !w.close()) {
            std::cerr << "[FAIL] WavWriter write/close Cyrillic failed\n";
            return 5;
        }
    }
    {
        daw::disk::WavReader r;
        if (!r.open(wav_path) || r.frames() != 2400u) {
            std::cerr << "[FAIL] WavReader::open Cyrillic failed\n";
            return 6;
        }
    }

    /* 3. Offline Bounce BWF stereo write & read in Cyrillic path */
    {
        const std::string bounce_wav = cyr_dir + "/\xD0\x95\xD1\x84\xD1\x96\xD1\x80_\xD0\x9C\xD1\x96\xD0\xBA\xD1\x81.wav";
        std::vector<float> l(4800u, 0.1f), r(4800u, -0.1f);
        if (!daw::nle::OfflineBounceEngine::write_bwf_stereo(
                bounce_wav, l.data(), r.data(), l.size(), 48000u,
                daw::nle::BounceBitDepth::Pcm24, 0u, "Cyrillic Bounce")) {
            std::cerr << "[FAIL] OfflineBounce write_bwf_stereo Cyrillic failed\n";
            return 7;
        }
        std::vector<float> rl, rr;
        uint32_t sr = 0u;
        uint64_t tref = 0u;
        if (!daw::nle::OfflineBounceEngine::read_bwf_stereo(bounce_wav, rl, rr, sr, tref) || rl.size() != 4800u || sr != 48000u) {
            std::cerr << "[FAIL] OfflineBounce read_bwf_stereo Cyrillic failed\n";
            return 7;
        }
    }

    /* 4. ChronoFX_Rack .cfxrig & CfxStudioWindow .cfxpreset in Cyrillic path */
    {
        daw::rack::ChronoFxRackEngine rack;
        rack.init(48000u, 256u, "");
        const std::string rig_path = cyr_dir + "/\xD0\xA0\xD0\xB5\xD0\xBA_\xD0\x84\xD0\xB4\xD0\xB8\xD0\xBD\xD0\xB8\xD0\xB9.cfxrig";
        if (!rack.save_rig_file(rig_path) || !rack.load_rig_file(rig_path)) {
            std::cerr << "[FAIL] save/load_rig_file Cyrillic failed\n";
            return 8;
        }
        daw::ui::CfxStudioWindow win;
        win.open_plugin("ChronoQ-24", nullptr);
        const std::string pre_path = cyr_dir + "/\xD0\x9F\xD1\x80\xD0\xB5\xD1\x81\xD0\xB5\xD1\x82_\xD2\x90.cfxpreset";
        if (!win.save_preset_file(pre_path) || !win.load_preset_file(pre_path)) {
            std::cerr << "[FAIL] save/load_preset_file Cyrillic failed\n";
            return 9;
        }
    }

    /* 5. Zero writes to CWD (simulating read-only Program Files working directory) */
    {
        const fs::path ro_cwd = lanvid::fs::utf8_to_path(cyr_root + "/ro_program_files_sim");
        fs::create_directories(ro_cwd, ec);
        const fs::path orig_cwd = fs::current_path(ec);
        fs::current_path(ro_cwd, ec);

        daw::rack::ChronoFxRackEngine rack;
        rack.init(48000u, 256u, "");
        daw::rack::ChronoFxRackUi rack_ui(rack);
        rack_ui.layout(1360.0f, 840.0f);
        if (rack_ui.verify_zero_overlaps() != 0) {
            fs::current_path(orig_cwd, ec);
            std::cerr << "[FAIL] ChronoFxRackUi overlaps > 0 after adding Rig/Preset buttons\n";
            return 10;
        }
        /* Default rig path must point to Documents\BroadcastDAW\Presets, NOT CWD! */
        const std::string def_rig = daw::rack::ChronoFxRackUi::default_rig_path_utf8();
        if (def_rig.find("BroadcastDAW") == std::string::npos || def_rig.find("Presets") == std::string::npos) {
            fs::current_path(orig_cwd, ec);
            std::cerr << "[FAIL] default_rig_path_utf8 not in Documents/BroadcastDAW/Presets: " << def_rig << "\n";
            return 11;
        }

        /* Verify ZERO files were created inside ro_cwd */
        int cwd_entries = 0;
        for (const auto &e : fs::directory_iterator(ro_cwd, ec)) {
            (void)e;
            ++cwd_entries;
        }
        fs::current_path(orig_cwd, ec);
        if (cwd_entries != 0) {
            std::cerr << "[FAIL] Unexpected writes to CWD (Program Files sim): count=" << cwd_entries << "\n";
            return 12;
        }
    }

    fs::remove_all(lanvid::fs::utf8_to_path(cyr_root), ec);
    std::cout << "[PASS] test_daw_cyrillic_paths_and_zero_programfiles_writes: .bdshow, WAV, Bounce, .cfxrig, .cfxpreset, 0 CWD writes, 0 overlaps.\n";
    return 0;
}
