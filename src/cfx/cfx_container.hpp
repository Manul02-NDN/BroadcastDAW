/*
 * ChronoFX v1.1 (.cfx) Binary Container Packer, Ed25519/SHA-256 Verifier & Shared Read-Only ROM Mapper
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 */
#ifndef DAW_CFX_CONTAINER_HPP
#define DAW_CFX_CONTAINER_HPP

#include "cfx/cfx_abi.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace daw::cfx {

/* Deterministic development/official Ed25519 seed & public key helpers for ChronoFX capsules */
std::array<uint8_t, 32> default_cfx_signing_seed() noexcept;
std::array<uint8_t, 32> default_cfx_public_key() noexcept;

struct CfxPackInput {
    std::string          plugin_name;
    std::array<uint8_t, 16> uuid{};
    uint32_t             category_flags = 0u;
    std::vector<uint8_t> manifest_json;
    std::vector<uint8_t> dsp_slice_bytes;
    std::vector<uint8_t> vector_ui_json;
    std::vector<uint8_t> rom_arena_bytes;
    std::array<uint8_t, 32> ed25519_seed{};
};

struct CfxVerifyResult {
    bool              ok = false;
    CfxFileHeader     header{};
    CfxCryptoPassport passport{};
    std::string       dsp_sha256_hex;
    std::string       error;
};

/* Pack 4096-byte aligned .cfx capsule with SHA-256 Merkle Root + RFC 8032 Ed25519 signature */
bool pack_cfx_file(const std::string &out_path, const CfxPackInput &in, std::string &err);

/* Verify .cfx header, 4096-byte section bounds, SHA-256 Merkle Root & Ed25519 signature */
CfxVerifyResult verify_cfx_file(const std::string &cfx_path, const uint8_t *expected_pubkey_opt = nullptr);

/* Read a specific section payload from a verified .cfx file */
bool read_cfx_section(const std::string &cfx_path, const CfxFileHeader &hdr,
                      CfxSectionKind kind, std::vector<uint8_t> &out, std::string &err);

/*
 * OS-native Read-Only Shared Memory Mapping for ROM_ARENA inside .cfx
 * (CreateFileMappingW/MapViewOfFile on Windows, mmap PROT_READ|MAP_SHARED on POSIX).
 * All N plugin instances share ONE physical RAM page mapping!
 */
class CfxMappedRom {
public:
    CfxMappedRom() = default;
    ~CfxMappedRom() { close(); }
    CfxMappedRom(const CfxMappedRom &) = delete;
    CfxMappedRom &operator=(const CfxMappedRom &) = delete;

    bool map_from_cfx(const std::string &cfx_path, uint64_t offset, uint64_t size, std::string &err);
    void close() noexcept;

    const uint8_t *data() const noexcept { return view_ptr_; }
    uint64_t       size() const noexcept { return size_; }
    bool           is_mapped() const noexcept { return view_ptr_ != nullptr; }

private:
    const uint8_t *view_ptr_ = nullptr;
    uint64_t       size_     = 0u;
#if defined(_WIN32)
    void          *file_h_   = nullptr;
    void          *map_h_    = nullptr;
    void          *base_ptr_ = nullptr;
#else
    int            fd_       = -1;
    void          *base_ptr_ = nullptr;
    size_t         map_len_  = 0u;
#endif
};

} /* namespace daw::cfx */
#endif /* DAW_CFX_CONTAINER_HPP */
