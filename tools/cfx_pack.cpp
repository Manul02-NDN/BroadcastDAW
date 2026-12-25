/*
 * cfx_pack — ChronoFX v1.1 (.cfx) Signed Capsule Packer CLI
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_container.hpp"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {
bool read_all_bytes(const std::string &path, std::vector<uint8_t> &out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    const auto sz = f.tellg();
    if (sz < 0) return false;
    out.resize(static_cast<size_t>(sz));
    f.seekg(0, std::ios::beg);
    if (sz > 0) f.read(reinterpret_cast<char *>(out.data()), sz);
    return f.good();
}
} /* namespace */

int main(int argc, char **argv) {
    std::string out_path, dsp_path, name = "ChronoPlugin";
    std::string manifest_str = "{\"schema\":\"cfx-manifest-v1.1\",\"macro_view\":true,\"expert_view\":true}";
    std::string ui_str       = "{\"canvas\":\"vector-120fps\",\"theme\":\"lanvid-neutral-grey\"}";
    uint32_t cat_flags       = CFX_CAT_EQ | CFX_CAT_DYNAMICS | CFX_CAT_SPECTRAL | CFX_CAT_ANALOG;

    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--out" && i + 1 < argc) out_path = argv[++i];
        else if (a == "--dsp" && i + 1 < argc) dsp_path = argv[++i];
        else if (a == "--name" && i + 1 < argc) name = argv[++i];
    }
    if (out_path.empty() || dsp_path.empty()) {
        std::fprintf(stderr, "Usage: cfx_pack --name <Name> --dsp <plugin.dll/.so/.dylib> --out <Plugin.cfx>\n");
        return 1;
    }

    daw::cfx::CfxPackInput in{};
    in.plugin_name = name;
    in.category_flags = cat_flags;
    in.uuid = { 0xC1, 0x24, 0x00, 0x01, 0x43, 0x48, 0x52, 0x4F, 0x4E, 0x4F, 0x51, 0x32, 0x34, 0x00, 0x01, 0x01 };
    in.manifest_json.assign(manifest_str.begin(), manifest_str.end());
    in.vector_ui_json.assign(ui_str.begin(), ui_str.end());
    if (!read_all_bytes(dsp_path, in.dsp_slice_bytes)) {
        std::fprintf(stderr, "cfx_pack: failed reading DSP_SLICE: %s\n", dsp_path.c_str());
        return 2;
    }

    /* Prepopulate 8 KiB read-only ROM_ARENA with factory presets & lookup tables */
    in.rom_arena_bytes.assign(8192u, 0u);
    const char *rom_hdr = "CFX1_ROM_ARENA_PRESETS_V1.1:Broadcast_Vocal,Live_Kick,Mastering_Air,Feedback_Safe";
    std::memcpy(in.rom_arena_bytes.data(), rom_hdr, std::strlen(rom_hdr));

    std::string err;
    if (!daw::cfx::pack_cfx_file(out_path, in, err)) {
        std::fprintf(stderr, "cfx_pack: %s\n", err.c_str());
        return 3;
    }
    const auto vr = daw::cfx::verify_cfx_file(out_path);
    if (!vr.ok) {
        std::fprintf(stderr, "cfx_pack: self-verify failed: %s\n", vr.error.c_str());
        return 4;
    }
    std::printf("cfx_pack: OK -> %s (dsp_sha256=%s)\n", out_path.c_str(), vr.dsp_sha256_hex.c_str());
    return 0;
}
