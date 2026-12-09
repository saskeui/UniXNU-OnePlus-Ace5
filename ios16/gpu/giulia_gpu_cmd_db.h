/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Standalone Qualcomm SM8650 cmd-db binary parser (no kernel headers).
 *
 * Matches mainline Linux drivers/soc/qcom/cmd-db.c and Ace 5 stock DT:
 *   aop_cmd_db_region@81c60000 (reg = <0x0 0x81c60000 0x0 0x20000>).
 *
 * Strictly validates magic (0x0c0330db), version (1), all 8 resource class
 * headers, entry tables, and auxiliary data slices against the caller's buffer
 * length and the 0x20000 SM8650 cmd-db window. Uses byte-wise LE accessors so
 * arbitrarily aligned buffers never trigger UB.
 */
#ifndef GIULIA_GPU_CMD_DB_H
#define GIULIA_GPU_CMD_DB_H

#include <stdint.h>
#include <stddef.h>

enum {
    GG_CMD_DB_PHYS_ADDR     = 0x81c60000u,
    GG_CMD_DB_MAX_BYTES     = 0x20000u,
    GG_CMD_DB_VERSION       = 1u,
    GG_CMD_DB_MAGIC         = 0x0c0330dbu, /* bytes: { 0xdb, 0x30, 0x03, 0x0c } */
    GG_CMD_DB_MAX_SLV_ID    = 8u,
    GG_CMD_DB_RSC_HDR_BYTES = 16u,
    GG_CMD_DB_HEADER_BYTES  = 144u,        /* 4 + 4 + 8*16 + 4 + 4 */
    GG_CMD_DB_ENTRY_BYTES   = 24u,         /* 8 + 8 + 4 + 2 + 2 */
    GG_CMD_DB_ID_BYTES      = 8u,
    GG_CMD_DB_BCM_AUX_BYTES = 8u,          /* unit(4) + width(2) + vcd(1) + rsv(1) */
    GG_CMD_DB_ARC_MAX_LVLS  = 16u,

    GG_CMD_DB_HW_INVALID    = 0u,
    GG_CMD_DB_HW_ARC        = 3u,
    GG_CMD_DB_HW_VRM        = 4u,
    GG_CMD_DB_HW_BCM        = 5u,

    GG_CMD_DB_OK            = 0,
    GG_CMD_DB_ERR_ARG       = -1,
    GG_CMD_DB_ERR_BOUNDS    = -2,
    GG_CMD_DB_ERR_MAGIC     = -3,
    GG_CMD_DB_ERR_VERSION   = -4,
    GG_CMD_DB_ERR_CORRUPT   = -5,
    GG_CMD_DB_ERR_NOT_FOUND = -6,
    GG_CMD_DB_ERR_AUX       = -7
};

struct gg_cmd_db_entry {
    uint32_t addr;
    uint16_t slv_id;
    uint16_t version;
    uint16_t aux_len;
    uint32_t aux_offset;
    const uint8_t *aux_ptr;
};

struct gg_cmd_db_bcm {
    uint32_t addr;
    uint32_t unit;
    uint16_t width;
    uint8_t  vcd;
    uint8_t  reserved;
};

struct gg_cmd_db_arc {
    uint32_t addr;
    uint16_t levels[GG_CMD_DB_ARC_MAX_LVLS];
    uint32_t count;
};

static inline uint16_t gg_cmd_db_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t gg_cmd_db_le32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static inline int gg_cmd_db_validate(const void *buf, size_t len)
{
    const uint8_t *base = (const uint8_t *)buf;
    uint32_t version, magic;
    unsigned i;

    if (!base)
        return GG_CMD_DB_ERR_ARG;
    if (len < (size_t)GG_CMD_DB_HEADER_BYTES || len > (size_t)GG_CMD_DB_MAX_BYTES)
        return GG_CMD_DB_ERR_BOUNDS;

    version = gg_cmd_db_le32(base + 0u);
    magic = gg_cmd_db_le32(base + 4u);
    if (magic != (uint32_t)GG_CMD_DB_MAGIC)
        return GG_CMD_DB_ERR_MAGIC;
    if (version != (uint32_t)GG_CMD_DB_VERSION)
        return GG_CMD_DB_ERR_VERSION;

    for (i = 0u; i < (unsigned)GG_CMD_DB_MAX_SLV_ID; ++i) {
        const uint8_t *rh = base + 8u + (size_t)i * (size_t)GG_CMD_DB_RSC_HDR_BYTES;
        uint16_t slv_id = gg_cmd_db_le16(rh + 0u);
        uint16_t hdr_off = gg_cmd_db_le16(rh + 2u);
        uint16_t data_off = gg_cmd_db_le16(rh + 4u);
        uint16_t cnt = gg_cmd_db_le16(rh + 6u);
        size_t hdr_start, hdr_bytes, data_start;
        unsigned j;

        if (!slv_id)
            break;

        hdr_start = (size_t)GG_CMD_DB_HEADER_BYTES + (size_t)hdr_off;
        hdr_bytes = (size_t)cnt * (size_t)GG_CMD_DB_ENTRY_BYTES;
        data_start = (size_t)GG_CMD_DB_HEADER_BYTES + (size_t)data_off;

        if (hdr_start > len || hdr_bytes > len - hdr_start)
            return GG_CMD_DB_ERR_BOUNDS;
        if (data_start > len)
            return GG_CMD_DB_ERR_BOUNDS;

        for (j = 0u; j < (unsigned)cnt; ++j) {
            const uint8_t *ent = base + hdr_start + (size_t)j * (size_t)GG_CMD_DB_ENTRY_BYTES;
            uint16_t ent_len = gg_cmd_db_le16(ent + 20u);
            uint16_t ent_off = gg_cmd_db_le16(ent + 22u);

            if (ent_len > 0u) {
                size_t avail = len - data_start;
                if ((size_t)ent_off > avail || (size_t)ent_len > avail - (size_t)ent_off)
                    return GG_CMD_DB_ERR_BOUNDS;
            }
        }
    }

    return GG_CMD_DB_OK;
}

static inline int gg_cmd_db_lookup(const void *buf, size_t len, const char *name,
                                   struct gg_cmd_db_entry *out)
{
    const uint8_t *base = (const uint8_t *)buf;
    uint8_t key[GG_CMD_DB_ID_BYTES];
    size_t nlen = 0u;
    unsigned i;
    int rc;

    if (!buf || !name || !out)
        return GG_CMD_DB_ERR_ARG;

    for (i = 0u; i < (unsigned)GG_CMD_DB_ID_BYTES; ++i)
        key[i] = 0u;

    while (name[nlen] != '\0') {
        if (nlen >= (size_t)GG_CMD_DB_ID_BYTES)
            return GG_CMD_DB_ERR_ARG;
        key[nlen] = (uint8_t)name[nlen];
        ++nlen;
    }
    if (nlen == 0u)
        return GG_CMD_DB_ERR_ARG;

    rc = gg_cmd_db_validate(buf, len);
    if (rc != GG_CMD_DB_OK)
        return rc;

    for (i = 0u; i < (unsigned)GG_CMD_DB_MAX_SLV_ID; ++i) {
        const uint8_t *rh = base + 8u + (size_t)i * (size_t)GG_CMD_DB_RSC_HDR_BYTES;
        uint16_t slv_id = gg_cmd_db_le16(rh + 0u);
        uint16_t hdr_off = gg_cmd_db_le16(rh + 2u);
        uint16_t data_off = gg_cmd_db_le16(rh + 4u);
        uint16_t cnt = gg_cmd_db_le16(rh + 6u);
        uint16_t rsc_ver = gg_cmd_db_le16(rh + 8u);
        size_t hdr_start, data_start;
        unsigned j;

        if (!slv_id)
            break;

        hdr_start = (size_t)GG_CMD_DB_HEADER_BYTES + (size_t)hdr_off;
        data_start = (size_t)GG_CMD_DB_HEADER_BYTES + (size_t)data_off;

        for (j = 0u; j < (unsigned)cnt; ++j) {
            const uint8_t *ent = base + hdr_start + (size_t)j * (size_t)GG_CMD_DB_ENTRY_BYTES;
            unsigned k;
            int eq = 1;

            for (k = 0u; k < (unsigned)GG_CMD_DB_ID_BYTES; ++k) {
                if (ent[k] != key[k]) {
                    eq = 0;
                    break;
                }
            }
            if (eq) {
                uint16_t ent_len = gg_cmd_db_le16(ent + 20u);
                uint16_t ent_off = gg_cmd_db_le16(ent + 22u);
                size_t aux_abs = data_start + (size_t)ent_off;

                out->addr = gg_cmd_db_le32(ent + 16u);
                out->slv_id = slv_id;
                out->version = rsc_ver;
                out->aux_len = ent_len;
                out->aux_offset = (uint32_t)aux_abs;
                out->aux_ptr = ent_len ? (base + aux_abs) : (const uint8_t *)0;
                return GG_CMD_DB_OK;
            }
        }
    }

    return GG_CMD_DB_ERR_NOT_FOUND;
}

static inline int gg_cmd_db_read_addr(const void *buf, size_t len, const char *name,
                                      uint32_t *addr_out)
{
    struct gg_cmd_db_entry entry;
    int rc;

    if (!addr_out)
        return GG_CMD_DB_ERR_ARG;
    *addr_out = 0u;
    rc = gg_cmd_db_lookup(buf, len, name, &entry);
    if (rc != GG_CMD_DB_OK)
        return rc;
    *addr_out = entry.addr;
    return GG_CMD_DB_OK;
}

static inline int gg_cmd_db_read_bcm(const void *buf, size_t len, const char *name,
                                     struct gg_cmd_db_bcm *out)
{
    struct gg_cmd_db_entry entry;
    int rc;

    if (!out)
        return GG_CMD_DB_ERR_ARG;
    out->addr = 0u;
    out->unit = 0u;
    out->width = 0u;
    out->vcd = 0u;
    out->reserved = 0u;

    rc = gg_cmd_db_lookup(buf, len, name, &entry);
    if (rc != GG_CMD_DB_OK)
        return rc;
    if (entry.slv_id != (uint16_t)GG_CMD_DB_HW_BCM)
        return GG_CMD_DB_ERR_AUX;
    if (!entry.aux_ptr || entry.aux_len < (uint16_t)GG_CMD_DB_BCM_AUX_BYTES)
        return GG_CMD_DB_ERR_AUX;

    out->addr = entry.addr;
    out->unit = gg_cmd_db_le32(entry.aux_ptr + 0u);
    out->width = gg_cmd_db_le16(entry.aux_ptr + 4u);
    out->vcd = entry.aux_ptr[6u];
    out->reserved = entry.aux_ptr[7u];
    return GG_CMD_DB_OK;
}

static inline int gg_cmd_db_read_arc(const void *buf, size_t len, const char *name,
                                     struct gg_cmd_db_arc *out)
{
    struct gg_cmd_db_entry entry;
    uint32_t n, i;
    int rc;

    if (!out)
        return GG_CMD_DB_ERR_ARG;
    out->addr = 0u;
    out->count = 0u;
    for (i = 0u; i < (uint32_t)GG_CMD_DB_ARC_MAX_LVLS; ++i)
        out->levels[i] = 0u;

    rc = gg_cmd_db_lookup(buf, len, name, &entry);
    if (rc != GG_CMD_DB_OK)
        return rc;
    if (entry.slv_id != (uint16_t)GG_CMD_DB_HW_ARC)
        return GG_CMD_DB_ERR_AUX;
    if (!entry.aux_ptr || entry.aux_len < 2u || (entry.aux_len & 1u))
        return GG_CMD_DB_ERR_AUX;

    n = (uint32_t)(entry.aux_len >> 1);
    if (n > (uint32_t)GG_CMD_DB_ARC_MAX_LVLS)
        n = (uint32_t)GG_CMD_DB_ARC_MAX_LVLS;
    for (i = 0u; i < n; ++i)
        out->levels[i] = gg_cmd_db_le16(entry.aux_ptr + (size_t)i * 2u);

    /* Match Linux a6xx_gmu_rpmh_read_arc(): strip trailing zero padding. */
    while (n > 0u && out->levels[n - 1u] == 0u)
        --n;
    if (n == 0u)
        return GG_CMD_DB_ERR_AUX;

    out->addr = entry.addr;
    out->count = n;
    return GG_CMD_DB_OK;
}

#endif
