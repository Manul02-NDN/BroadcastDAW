/*
 * ChronoFX v1.1 (.cfx) Binary Container Packer, Ed25519/SHA-256 Verifier & Shared ROM Mapper Implementation
 * Copyright (c) 2026 BroadcastDAW Contributors. Licensed under the MIT License.
 */
#include "cfx/cfx_container.hpp"
#include "core/crypto_primitives.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <lanvid/fs_utf8.hpp>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace daw::cfx {

static_assert(sizeof(CfxFileHeader) == 128u, "CfxFileHeader must be 128 bytes");
static_assert(sizeof(CfxCryptoPassport) == 128u, "CfxCryptoPassport must be 128 bytes");

namespace {

uint64_t align_up(uint64_t v, uint64_t a) noexcept {
    return (v + a - 1u) & ~(a - 1u);
}

std::array<uint8_t, 32> compute_merkle_root(const CfxFileHeader &hdr,
                                            const std::array<std::array<uint8_t, 32>, CFX_SEC_COUNT> &sec_hashes) noexcept {
    chrono::crypto::Sha256 h;
    h.update(&hdr, sizeof(hdr));
    for (uint32_t i = 0u; i < CFX_SEC_COUNT; ++i) {
        h.update(sec_hashes[i].data(), 32u);
    }
    return h.finalize();
}

} /* namespace */

std::array<uint8_t, 32> default_cfx_signing_seed() noexcept {
    /* Deterministic ChronoFX v1.1 Wave-0 signing seed (public open-source dev key) */
    return {
        0x43, 0x46, 0x58, 0x31, 0x5F, 0x43, 0x48, 0x52,
        0x4F, 0x4E, 0x4F, 0x5F, 0x46, 0x58, 0x5F, 0x32,
        0x30, 0x32, 0x36, 0x5F, 0x57, 0x41, 0x56, 0x45,
        0x30, 0x5F, 0x53, 0x45, 0x45, 0x44, 0x01, 0x11
    };
}

std::array<uint8_t, 32> default_cfx_public_key() noexcept {
    const auto seed = default_cfx_signing_seed();
    std::array<uint8_t, 32> pk{};
    chrono::crypto::ed25519_public_from_seed(seed.data(), pk.data());
    return pk;
}

bool pack_cfx_file(const std::string &out_path, const CfxPackInput &in, std::string &err) {
    if (out_path.empty() || in.dsp_slice_bytes.empty()) {
        err = "pack_cfx_file: empty output path or empty DSP_SLICE";
        return false;
    }

    CfxFileHeader hdr{};
    hdr.magic          = CFX_FILE_MAGIC;
    hdr.abi_version    = CFX_ABI_VERSION_1_1;
    hdr.category_flags = in.category_flags;
    hdr.section_count  = CFX_SEC_COUNT;
    std::memcpy(hdr.uuid, in.uuid.data(), 16u);
    const size_t nlen = std::min<size_t>(in.plugin_name.size(), sizeof(hdr.plugin_name) - 1u);
    std::memcpy(hdr.plugin_name, in.plugin_name.data(), nlen);

    const std::vector<uint8_t> *secs[CFX_SEC_COUNT] = {
        &in.manifest_json, &in.dsp_slice_bytes, &in.vector_ui_json, &in.rom_arena_bytes
    };

    uint64_t cur_off = CFX_SECTION_ALIGN; /* header(128) + passport(128) padded to 4096 */
    std::array<std::array<uint8_t, 32>, CFX_SEC_COUNT> sec_hashes{};
    for (uint32_t i = 0u; i < CFX_SEC_COUNT; ++i) {
        hdr.sections[i].offset = cur_off;
        hdr.sections[i].size   = secs[i]->size();
        sec_hashes[i] = chrono::crypto::sha256(secs[i]->data(), secs[i]->size());
        cur_off = align_up(cur_off + std::max<uint64_t>(secs[i]->size(), 1u), CFX_SECTION_ALIGN);
    }

    CfxCryptoPassport pass{};
    const auto root = compute_merkle_root(hdr, sec_hashes);
    std::memcpy(pass.merkle_root_sha256, root.data(), 32u);

    std::array<uint8_t, 32> seed = in.ed25519_seed;
    bool all_zero = true;
    for (uint8_t b : seed) if (b != 0u) { all_zero = false; break; }
    if (all_zero) seed = default_cfx_signing_seed();

    chrono::crypto::ed25519_public_from_seed(seed.data(), pass.ed25519_pubkey);
    chrono::crypto::ed25519_sign_detached(seed.data(), pass.ed25519_pubkey,
                                          pass.merkle_root_sha256, 32u, pass.ed25519_sig);

    std::ofstream f = lanvid::fs::open_ofstream_utf8(out_path, std::ios::binary | std::ios::trunc);
    if (!f) { err = "pack_cfx_file: cannot open output file"; return false; }

    std::vector<uint8_t> page0(CFX_SECTION_ALIGN, 0u);
    std::memcpy(page0.data(), &hdr, sizeof(hdr));
    std::memcpy(page0.data() + sizeof(hdr), &pass, sizeof(pass));
    f.write(reinterpret_cast<const char *>(page0.data()), static_cast<std::streamsize>(page0.size()));

    std::vector<uint8_t> zeros(CFX_SECTION_ALIGN, 0u);
    for (uint32_t i = 0u; i < CFX_SEC_COUNT; ++i) {
        const uint64_t sz = secs[i]->size();
        if (sz > 0u) {
            f.write(reinterpret_cast<const char *>(secs[i]->data()), static_cast<std::streamsize>(sz));
        }
        const uint64_t padded = align_up(std::max<uint64_t>(sz, 1u), CFX_SECTION_ALIGN);
        const uint64_t pad_rem = padded - sz;
        if (pad_rem > 0u) {
            f.write(reinterpret_cast<const char *>(zeros.data()), static_cast<std::streamsize>(pad_rem));
        }
    }
    f.flush();
    if (!f.good()) { err = "pack_cfx_file: write failed"; return false; }
    return true;
}

CfxVerifyResult verify_cfx_file(const std::string &cfx_path, const uint8_t *expected_pubkey_opt) {
    CfxVerifyResult res{};
    std::ifstream f = lanvid::fs::open_ifstream_utf8(cfx_path, std::ios::binary | std::ios::ate);
    if (!f) { res.error = "Cannot open .cfx file"; return res; }
    const std::streamoff fsize_off = f.tellg();
    if (fsize_off < static_cast<std::streamoff>(CFX_SECTION_ALIGN)) {
        res.error = "File smaller than 4096B CFX1 header";
        return res;
    }
    const uint64_t fsize = static_cast<uint64_t>(fsize_off);
    f.seekg(0, std::ios::beg);
    f.read(reinterpret_cast<char *>(&res.header), sizeof(res.header));
    f.read(reinterpret_cast<char *>(&res.passport), sizeof(res.passport));
    if (!f.good()) { res.error = "Failed reading CFX1 header/passport"; return res; }

    if (res.header.magic != CFX_FILE_MAGIC || res.header.section_count != CFX_SEC_COUNT) {
        res.error = "Invalid CFX1 magic or section count";
        return res;
    }
    if (expected_pubkey_opt != nullptr &&
        !chrono::crypto::ct_memeq(res.passport.ed25519_pubkey, expected_pubkey_opt, 32u)) {
        res.error = "Ed25519 public key mismatch";
        return res;
    }

    std::array<std::array<uint8_t, 32>, CFX_SEC_COUNT> sec_hashes{};
    for (uint32_t i = 0u; i < CFX_SEC_COUNT; ++i) {
        const uint64_t off = res.header.sections[i].offset;
        const uint64_t sz  = res.header.sections[i].size;
        if ((off & (CFX_SECTION_ALIGN - 1u)) != 0u || off + sz > fsize) {
            res.error = "Section alignment or bounds violation";
            return res;
        }
        std::vector<uint8_t> buf(static_cast<size_t>(sz));
        if (sz > 0u) {
            f.seekg(static_cast<std::streamoff>(off), std::ios::beg);
            f.read(reinterpret_cast<char *>(buf.data()), static_cast<std::streamsize>(sz));
            if (!f.good()) { res.error = "Failed reading section"; return res; }
        }
        sec_hashes[i] = chrono::crypto::sha256(buf.data(), buf.size());
    }

    const auto root = compute_merkle_root(res.header, sec_hashes);
    if (!chrono::crypto::ct_memeq(root.data(), res.passport.merkle_root_sha256, 32u)) {
        res.error = "SHA-256 Merkle Root mismatch (tampered .cfx capsule!)";
        return res;
    }
    if (!chrono::crypto::ed25519_verify_detached(res.passport.ed25519_pubkey,
                                                 res.passport.merkle_root_sha256, 32u,
                                                 res.passport.ed25519_sig)) {
        res.error = "Ed25519 signature verification failed";
        return res;
    }

    res.dsp_sha256_hex = chrono::crypto::to_hex(sec_hashes[CFX_SEC_DSP_SLICE].data(), 32u);
    res.ok = true;
    return res;
}

bool read_cfx_section(const std::string &cfx_path, const CfxFileHeader &hdr,
                      CfxSectionKind kind, std::vector<uint8_t> &out, std::string &err) {
    if (kind >= CFX_SEC_COUNT) { err = "Invalid section kind"; return false; }
    const uint64_t off = hdr.sections[kind].offset;
    const uint64_t sz  = hdr.sections[kind].size;
    std::ifstream f = lanvid::fs::open_ifstream_utf8(cfx_path, std::ios::binary);
    if (!f) { err = "Cannot open .cfx for section read"; return false; }
    out.resize(static_cast<size_t>(sz));
    if (sz > 0u) {
        f.seekg(static_cast<std::streamoff>(off), std::ios::beg);
        f.read(reinterpret_cast<char *>(out.data()), static_cast<std::streamsize>(sz));
        if (!f.good()) { err = "Section read failed"; return false; }
    }
    return true;
}

/* ===================== CfxMappedRom (Zero-Copy Shared Read-Only ROM_ARENA) ===================== */

bool CfxMappedRom::map_from_cfx(const std::string &cfx_path, uint64_t offset, uint64_t size, std::string &err) {
    close();
    if (size == 0u) return true;
#if defined(_WIN32)
    HANDLE fh = CreateFileA(cfx_path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (fh == INVALID_HANDLE_VALUE) { err = "CreateFileA failed for ROM_ARENA"; return false; }
    HANDLE mh = CreateFileMappingA(fh, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (mh == nullptr) { CloseHandle(fh); err = "CreateFileMappingA failed"; return false; }
    /* Map entire file read-only so offset works cleanly regardless of 64 KiB allocation granularity */
    void *base = MapViewOfFile(mh, FILE_MAP_READ, 0, 0, 0);
    if (base == nullptr) { CloseHandle(mh); CloseHandle(fh); err = "MapViewOfFile failed"; return false; }
    file_h_ = fh;
    map_h_ = mh;
    base_ptr_ = base;
    view_ptr_ = static_cast<const uint8_t *>(base) + offset;
    size_ = size;
    return true;
#else
    int fd = ::open(cfx_path.c_str(), O_RDONLY);
    if (fd < 0) { err = "open() failed for ROM_ARENA"; return false; }
    struct stat st {};
    if (fstat(fd, &st) != 0 || static_cast<uint64_t>(st.st_size) < offset + size) {
        ::close(fd);
        err = "fstat() failed or file truncated";
        return false;
    }
    void *base = ::mmap(nullptr, static_cast<size_t>(st.st_size), PROT_READ, MAP_SHARED, fd, 0);
    if (base == MAP_FAILED) { ::close(fd); err = "mmap() failed"; return false; }
    fd_ = fd;
    base_ptr_ = base;
    map_len_ = static_cast<size_t>(st.st_size);
    view_ptr_ = static_cast<const uint8_t *>(base) + offset;
    size_ = size;
    return true;
#endif
}

void CfxMappedRom::close() noexcept {
#if defined(_WIN32)
    if (base_ptr_ != nullptr) UnmapViewOfFile(base_ptr_);
    if (map_h_ != nullptr) CloseHandle(map_h_);
    if (file_h_ != nullptr) CloseHandle(file_h_);
    base_ptr_ = nullptr;
    map_h_ = nullptr;
    file_h_ = nullptr;
#else
    if (base_ptr_ != nullptr) ::munmap(base_ptr_, map_len_);
    if (fd_ >= 0) ::close(fd_);
    base_ptr_ = nullptr;
    map_len_ = 0u;
    fd_ = -1;
#endif
    view_ptr_ = nullptr;
    size_ = 0u;
}

} /* namespace daw::cfx */
