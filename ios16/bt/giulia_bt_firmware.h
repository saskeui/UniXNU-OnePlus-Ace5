/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Ace 5 (giulia / SM8650): WCN7850 ("bt_kiwi") read-only GBFWPK1 firmware pack
 * container validator and Mach-O 64-bit __BT_FW segment locator.
 *
 * Container format (little-endian, 4096-byte aligned, <= 2 MiB):
 *   [0..8)    magic        = "GBFWPK1\0"
 *   [8..12)   version      = 1
 *   [12..16)  chip_soc_id  = 0x40170200 (WCN7850 / Hamilton 2.0)
 *   [16..20)  pack_bytes   = exact container byte length (4096-byte aligned)
 *   [20..24)  asset_count  = 1..32
 *   [24..28)  header_bytes = 64
 *   [28..32)  entry_bytes  = 112
 *   [32..64)  body_sha256  = SHA-256(pack[64 .. pack_bytes))
 *   [64 + i * 112):
 *     [0..64)   name       = NUL-terminated ASCII ([A-Za-z0-9._-], no '/' or '..')
 *     [64..68)  offset     = 64-byte aligned payload offset (>= 4096)
 *     [68..72)  size       = payload length (1..1048576)
 *     [72..104) sha256     = SHA-256(pack[offset .. offset + size))
 *     [104..108) kind      = 1 (RAMPATCH) or 2 (NVM)
 *     [108..112) flags     = 0
 *
 * Pure C11, integer-only (-mgeneral-regs-only safe), zero XNU header dependencies.
 */
#ifndef GIULIA_BT_FIRMWARE_H
#define GIULIA_BT_FIRMWARE_H
#include <stdint.h>
#include <stddef.h>
#ifndef GIULIA_WIFI_SHA256_H
#include "../common/giulia_sha256.h"
#endif

#define GBT_FW_PACK_VERSION       1u
#define GBT_FW_CHIP_WCN7850       0x40170200u
#define GBT_FW_HEADER_BYTES       64u
#define GBT_FW_ENTRY_BYTES        112u
#define GBT_FW_HEADER_PAGE_BYTES  4096u
#define GBT_FW_MAX_ASSETS         32u
#define GBT_FW_MIN_PACK_BYTES     8192u
#define GBT_FW_MAX_PACK_BYTES     (2u * 1024u * 1024u)
#define GBT_FW_MAX_ASSET_BYTES    (1024u * 1024u)
#define GBT_FW_NAME_CAP           64u

#define GBT_FW_KIND_ANY           0u
#define GBT_FW_KIND_RAMPATCH      1u
#define GBT_FW_KIND_NVM           2u

/* Mach-O 64-bit constants for pure-C __BT_FW lookup (zero <mach-o/loader.h> dependency). */
#define GBT_MH_MAGIC_64           0xfeedfacfu
#define GBT_LC_SEGMENT_64         0x19u
#define GBT_MACHO_HDR_BYTES       32u
#define GBT_MACHO_SEG64_BYTES     72u
#define GBT_MACHO_MAX_CMDS        128u
#define GBT_MACHO_MAX_CMDS_BYTES  0x10000u
#define GBT_VM_PROT_READ          1u

enum gbt_fw_error {
    GBT_FW_OK = 0,
    GBT_FW_ARGUMENT,
    GBT_FW_NOT_FOUND,
    GBT_FW_BAD_SEGMENT,
    GBT_FW_BAD_CONTAINER,
    GBT_FW_DIGEST_MISMATCH
};

struct gbt_fw_view {
    const uint8_t *data;
    size_t bytes;
    uint32_t chip_soc_id;
    unsigned asset_count;
    unsigned valid;
};

struct gbt_fw_asset {
    const uint8_t *data;
    const uint8_t *sha256;
    size_t bytes;
    uint32_t kind;
    char name[GBT_FW_NAME_CAP];
};

static inline uint32_t gbt_fw_u32(const uint8_t *p)
{
    return ((uint32_t)p[0]) | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint64_t gbt_fw_u64(const uint8_t *p)
{
    return ((uint64_t)gbt_fw_u32(p)) | ((uint64_t)gbt_fw_u32(p + 4u) << 32);
}

static inline int gbt_fw_name_valid(const uint8_t name[GBT_FW_NAME_CAP])
{
    unsigned saw_nul = 0u;
    unsigned len = 0u;
    for (unsigned i = 0u; i < GBT_FW_NAME_CAP; i++) {
        uint8_t c = name[i];
        if (c == 0u) {
            saw_nul = 1u;
            break;
        }
        if (!((c >= (uint8_t)'a' && c <= (uint8_t)'z') ||
              (c >= (uint8_t)'A' && c <= (uint8_t)'Z') ||
              (c >= (uint8_t)'0' && c <= (uint8_t)'9') ||
              c == (uint8_t)'.' || c == (uint8_t)'_' || c == (uint8_t)'-')) {
            return 0;
        }
        if (c == (uint8_t)'.' && i > 0u && name[i - 1u] == (uint8_t)'.') return 0;
        len++;
    }
    if (!saw_nul || len == 0u || name[0] == (uint8_t)'.') return 0;
    for (unsigned i = len; i < GBT_FW_NAME_CAP; i++) {
        if (name[i] != 0u) return 0;
    }
    return 1;
}

static inline int gbt_fw_name_eq(const uint8_t entry_name[GBT_FW_NAME_CAP], const char *target)
{
    if (!target) return 0;
    for (unsigned i = 0u; i < GBT_FW_NAME_CAP; i++) {
        uint8_t a = entry_name[i];
        uint8_t b = (uint8_t)target[i];
        if (a != b) return 0;
        if (a == 0u) return 1;
    }
    return 0;
}

static inline int gbt_fw_open(struct gbt_fw_view *v, const void *bytes, size_t len,
    const uint8_t *expected_pack_sha256)
{
    if (!v) return GBT_FW_ARGUMENT;
    v->data = NULL;
    v->bytes = 0u;
    v->chip_soc_id = 0u;
    v->asset_count = 0u;
    v->valid = 0u;

    if (!bytes || len < GBT_FW_MIN_PACK_BYTES || len > GBT_FW_MAX_PACK_BYTES ||
        (len & (GBT_FW_HEADER_PAGE_BYTES - 1u)) != 0u) {
        return GBT_FW_BAD_CONTAINER;
    }

    const uint8_t *p = (const uint8_t *)bytes;
    static const uint8_t magic[8] = { 'G', 'B', 'F', 'W', 'P', 'K', '1', 0u };
    for (unsigned i = 0u; i < 8u; i++) {
        if (p[i] != magic[i]) return GBT_FW_BAD_CONTAINER;
    }

    uint32_t version = gbt_fw_u32(p + 8u);
    uint32_t soc_id = gbt_fw_u32(p + 12u);
    uint32_t pack_bytes = gbt_fw_u32(p + 16u);
    uint32_t count = gbt_fw_u32(p + 20u);
    uint32_t hdr_bytes = gbt_fw_u32(p + 24u);
    uint32_t ent_bytes = gbt_fw_u32(p + 28u);

    if (version != GBT_FW_PACK_VERSION ||
        soc_id != GBT_FW_CHIP_WCN7850 ||
        (size_t)pack_bytes != len ||
        count == 0u || count > GBT_FW_MAX_ASSETS ||
        hdr_bytes != GBT_FW_HEADER_BYTES ||
        ent_bytes != GBT_FW_ENTRY_BYTES) {
        return GBT_FW_BAD_CONTAINER;
    }

    /* Verify body SHA-256 over [64 .. len) covering all directory entries and payloads. */
    unsigned char body_digest[32];
    gwh_sha256(p + GBT_FW_HEADER_BYTES, len - GBT_FW_HEADER_BYTES, body_digest);
    if (!gwh_equal(body_digest, p + 32u)) return GBT_FW_DIGEST_MISMATCH;

    /* Optional complete-container SHA-256 pin check. */
    if (expected_pack_sha256) {
        unsigned char pack_digest[32];
        gwh_sha256(p, len, pack_digest);
        if (!gwh_equal(pack_digest, expected_pack_sha256)) return GBT_FW_DIGEST_MISMATCH;
    }

    size_t prev_end = GBT_FW_HEADER_PAGE_BYTES;
    for (unsigned i = 0u; i < count; i++) {
        const uint8_t *e = p + GBT_FW_HEADER_BYTES + ((size_t)i * GBT_FW_ENTRY_BYTES);
        if (!gbt_fw_name_valid(e)) return GBT_FW_BAD_CONTAINER;
        uint32_t off = gbt_fw_u32(e + 64u);
        uint32_t sz = gbt_fw_u32(e + 68u);
        uint32_t kind = gbt_fw_u32(e + 104u);
        uint32_t flags = gbt_fw_u32(e + 108u);
        if (sz == 0u || sz > GBT_FW_MAX_ASSET_BYTES ||
            (off & 63u) != 0u || (size_t)off < prev_end ||
            (size_t)off > len || (size_t)sz > (len - (size_t)off) ||
            (kind != GBT_FW_KIND_RAMPATCH && kind != GBT_FW_KIND_NVM) ||
            flags != 0u) {
            return GBT_FW_BAD_CONTAINER;
        }
        /* Reject duplicate asset names. */
        for (unsigned j = 0u; j < i; j++) {
            const uint8_t *other = p + GBT_FW_HEADER_BYTES + ((size_t)j * GBT_FW_ENTRY_BYTES);
            unsigned same = 1u;
            for (unsigned k = 0u; k < GBT_FW_NAME_CAP; k++) {
                if (e[k] != other[k]) { same = 0u; break; }
                if (e[k] == 0u) break;
            }
            if (same) return GBT_FW_BAD_CONTAINER;
        }
        prev_end = (size_t)off + (size_t)sz;
    }

    v->data = p;
    v->bytes = len;
    v->chip_soc_id = soc_id;
    v->asset_count = count;
    v->valid = 1u;
    return GBT_FW_OK;
}

static inline int gbt_fw_get(const struct gbt_fw_view *v, const char *name,
    unsigned expected_kind, struct gbt_fw_asset *out)
{
    if (!v || !v->valid || !name || !out) return GBT_FW_ARGUMENT;
    for (unsigned i = 0u; i < v->asset_count; i++) {
        const uint8_t *e = v->data + GBT_FW_HEADER_BYTES + ((size_t)i * GBT_FW_ENTRY_BYTES);
        if (!gbt_fw_name_eq(e, name)) continue;
        uint32_t off = gbt_fw_u32(e + 64u);
        uint32_t sz = gbt_fw_u32(e + 68u);
        uint32_t kind = gbt_fw_u32(e + 104u);
        if (expected_kind != GBT_FW_KIND_ANY && kind != expected_kind)
            return GBT_FW_BAD_CONTAINER;
        unsigned char digest[32];
        gwh_sha256(v->data + off, (size_t)sz, digest);
        if (!gwh_equal(digest, e + 72u)) return GBT_FW_DIGEST_MISMATCH;
        out->data = v->data + off;
        out->sha256 = e + 72u;
        out->bytes = (size_t)sz;
        out->kind = kind;
        for (unsigned k = 0u; k < GBT_FW_NAME_CAP; k++) out->name[k] = (char)e[k];
        return GBT_FW_OK;
    }
    return GBT_FW_NOT_FOUND;
}

/* Resolve WCN7850 rampatch and NVM (board-specific NVM with clean fallback to hmtnv20.bin). */
static inline int gbt_fw_select_wcn7850(const struct gbt_fw_view *v,
    const char *rampatch_name, const char *nvm_name,
    struct gbt_fw_asset *out_patch, struct gbt_fw_asset *out_nvm,
    unsigned *out_used_fallback_nvm)
{
    if (out_used_fallback_nvm) *out_used_fallback_nvm = 0u;
    if (!v || !v->valid || !rampatch_name || !nvm_name || !out_patch || !out_nvm)
        return GBT_FW_ARGUMENT;

    int err = gbt_fw_get(v, rampatch_name, GBT_FW_KIND_RAMPATCH, out_patch);
    if (err != GBT_FW_OK) return err;

    err = gbt_fw_get(v, nvm_name, GBT_FW_KIND_NVM, out_nvm);
    if (err == GBT_FW_OK) return GBT_FW_OK;
    if (err != GBT_FW_NOT_FOUND) return err;

    err = gbt_fw_get(v, "hmtnv20.bin", GBT_FW_KIND_NVM, out_nvm);
    if (err == GBT_FW_OK && out_used_fallback_nvm) *out_used_fallback_nvm = 1u;
    return err;
}

/* Pure-C Mach-O 64-bit read-only segment locator (e.g. "__BT_FW") mirroring
 * GiuliaGPU.cpp / GiuliaWiFi.cpp / GiuliaAudio.cpp bounds & protection checks. */
static inline int gbt_fw_find_macho_segment(const uint8_t *mh, size_t max_hdr_bytes,
    const char *segname, uint64_t virt_base, uint64_t phys_base, uint64_t phys_size,
    uint64_t *out_pa, size_t *out_bytes)
{
    if (!mh || !segname || !out_pa || !out_bytes || max_hdr_bytes < GBT_MACHO_HDR_BYTES)
        return GBT_FW_ARGUMENT;
    *out_pa = 0u;
    *out_bytes = 0u;

    uint32_t magic = gbt_fw_u32(mh + 0u);
    uint32_t ncmds = gbt_fw_u32(mh + 16u);
    uint32_t sizeofcmds = gbt_fw_u32(mh + 20u);
    if (magic != GBT_MH_MAGIC_64 || ncmds == 0u || ncmds > GBT_MACHO_MAX_CMDS ||
        sizeofcmds > GBT_MACHO_MAX_CMDS_BYTES ||
        (size_t)sizeofcmds > max_hdr_bytes - GBT_MACHO_HDR_BYTES) {
        return GBT_FW_BAD_SEGMENT;
    }

    const uint8_t *p = mh + GBT_MACHO_HDR_BYTES;
    size_t left = (size_t)sizeofcmds;
    unsigned found = 0u;
    uint64_t seg_vmaddr = 0u, seg_vmsize = 0u, seg_filesize = 0u;

    for (unsigned i = 0u; i < ncmds; i++) {
        if (left < 8u) return GBT_FW_BAD_SEGMENT;
        uint32_t cmd = gbt_fw_u32(p + 0u);
        uint32_t cmdsize = gbt_fw_u32(p + 4u);
        if (cmdsize < 8u || (cmdsize & 7u) != 0u || (size_t)cmdsize > left)
            return GBT_FW_BAD_SEGMENT;

        if (cmd == GBT_LC_SEGMENT_64) {
            if (cmdsize < GBT_MACHO_SEG64_BYTES) return GBT_FW_BAD_SEGMENT;
            unsigned match = 1u;
            unsigned ended = 0u;
            for (unsigned k = 0u; k < 16u; k++) {
                uint8_t s = p[8u + k];
                uint8_t t = ended ? 0u : (uint8_t)segname[k];
                if (t == 0u) ended = 1u;
                if (s != t) { match = 0u; break; }
            }
            if (match) {
                uint32_t maxprot = gbt_fw_u32(p + 56u);
                uint32_t initprot = gbt_fw_u32(p + 60u);
                uint32_t nsects = gbt_fw_u32(p + 64u);
                uint32_t flags = gbt_fw_u32(p + 68u);
                if (found || cmdsize != GBT_MACHO_SEG64_BYTES || nsects != 0u ||
                    flags != 0u || maxprot != GBT_VM_PROT_READ ||
                    initprot != GBT_VM_PROT_READ) {
                    return GBT_FW_BAD_SEGMENT;
                }
                seg_vmaddr = gbt_fw_u64(p + 24u);
                seg_vmsize = gbt_fw_u64(p + 32u);
                seg_filesize = gbt_fw_u64(p + 48u);
                found = 1u;
            }
        }
        p += cmdsize;
        left -= (size_t)cmdsize;
    }

    if (left != 0u) return GBT_FW_BAD_SEGMENT;
    if (!found) return GBT_FW_NOT_FOUND;

    if (seg_filesize < GBT_FW_MIN_PACK_BYTES || seg_filesize > GBT_FW_MAX_PACK_BYTES ||
        seg_vmsize < seg_filesize || seg_vmaddr < virt_base) {
        return GBT_FW_BAD_SEGMENT;
    }
    uint64_t delta = seg_vmaddr - virt_base;
    if (delta > phys_size || seg_vmsize > (phys_size - delta) ||
        phys_base > (UINT64_MAX - delta) ||
        seg_filesize > (UINT64_MAX - (phys_base + delta))) {
        return GBT_FW_BAD_SEGMENT;
    }

    *out_pa = phys_base + delta;
    *out_bytes = (size_t)seg_filesize;
    return GBT_FW_OK;
}
#endif
