/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SM8650 (giulia / OnePlus Ace 5) NON-NEGOTIABLE UFS LUN 5 Read-Only Guard
 * and Copy-on-Write Isolated RAM / /private/var Overlay for MPSS RMTFS.
 *
 * CRITICAL HARDWARE REDLINE:
 *   UFS LUN 5 (/dev/block/sdf: 1,048,576 x 4096-byte sectors) stores the
 *   device's unique factory modem EFS / IMEI / RF calibration partitions
 *   (modemst1, modemst2, fsg, fsc). LUN 5 MUST NEVER BE WRITTEN BY UNIXNU.
 *
 * Enforcement layers:
 *   1. Type system: struct gml5_lun5_ro_ops intentionally has NO write
 *      callback pointer; only read_blocks exists for physical LUN 5.
 *   2. Raw UFS policy guard: gml5_authorize_raw_ufs_io() unconditionally
 *      rejects ANY write to LUN 5, /dev/block/sdf*, or modemst1/modemst2/
 *      fsg/fsc regardless of caller-supplied LUN index.
 *   3. Isolated CoW overlay: gml5_store_write() redirects all MPSS RMTFS NV
 *      writes strictly into a caller-supplied RAM pool (and optional isolated
 *      /private/var HFSX overlay sink), NEVER touching physical LUN 5.
 *
 * Pure freestanding C11/C++14, zero floating point (-mgeneral-regs-only),
 * zero heap allocation, < 512 B stack per call.
 */
#ifndef GIULIA_MODEM_LUN5_RO_GUARD_H
#define GIULIA_MODEM_LUN5_RO_GUARD_H
#include <stddef.h>
#include <stdint.h>
#include "giulia_modem_contract.h"

#define GML5_PROTECTED_LUN          5u
#define GML5_BLOCK_BYTES            4096u
#define GML5_MAX_SECTORS            1048576ULL /* Ace 5 /dev/block/sdf live survey */
#define GML5_PART_COUNT             4u
#define GML5_OVERLAY_MAX_SLOTS      64u

/* Write flags for gml5_store_write(). */
#define GML5_WRITE_OVERLAY_ONLY     0u
#define GML5_WRITE_DIRECT_PHYSICAL  (1u << 0) /* Always hard-rejected on LUN 5! */

enum gml5_part_id {
    GML5_PART_MODEMST1 = 0u,
    GML5_PART_MODEMST2 = 1u,
    GML5_PART_FSG      = 2u,
    GML5_PART_FSC      = 3u,
    GML5_PART_UNKNOWN  = 255u
};

enum gml5_error {
    GML5_OK                   = 0,
    GML5_E_ARG                = -1,
    GML5_E_LUN5_WRITE_BLOCKED = -2,
    GML5_E_RANGE              = -3,
    GML5_E_IO                 = -4,
    GML5_E_OVERLAY_FULL       = -5,
    GML5_E_PERSIST_UNSAFE     = -6
};

struct gml5_guard {
    uint64_t read_ops_allowed;
    uint64_t write_ops_redirected;
    uint64_t blocked_write_attempts;
    uint64_t last_blocked_lba;
    uint32_t last_blocked_lun;
    uint32_t last_blocked_part;
    uint32_t last_blocked_bytes;
    uint32_t hard_ro_enforced;
};

/* Strictly read-only LUN 5 hardware callback table: NO write pointer exists. */
struct gml5_lun5_ro_ops {
    void *cookie;
    int (*read_blocks)(void *cookie, uint32_t part_id, uint64_t lba,
                       uint32_t block_count, void *dst);
};

/* Optional isolated overlay persistence sink (e.g. /private/var HFSX file).
 * target_is_isolated_var MUST be 1 and target_lun MUST NOT be 5. */
struct gml5_overlay_persist_ops {
    void *cookie;
    int (*write_overlay_block)(void *cookie, uint32_t part_id, uint64_t lba,
                               const uint8_t block[GML5_BLOCK_BYTES]);
    int (*sync_overlay)(void *cookie);
    uint32_t target_lun;
    uint32_t target_is_isolated_var;
};

struct gml5_overlay_slot {
    uint64_t lba;
    uint32_t part_id;
    uint8_t used;
    uint8_t dirty;
    uint8_t _pad[2];
};

struct gml5_store {
    struct gml5_guard guard;
    struct gml5_lun5_ro_ops lun5_ro;
    struct gml5_overlay_persist_ops persist;
    uint64_t part_bytes[GML5_PART_COUNT];
    uint64_t physical_lun5_writes; /* MUST remain 0 forever! */
    uint64_t overlay_writes;
    uint64_t overlay_bytes_written;
    uint64_t overlay_flushes;
    uint64_t lun5_blocks_read;
    uint8_t *overlay_pool;
    uint32_t overlay_capacity;
    uint32_t overlay_used;
    uint32_t dirty_blocks;
    uint32_t initialized;
    struct gml5_overlay_slot slots[GML5_OVERLAY_MAX_SLOTS];
    uint8_t scratch_block[GML5_BLOCK_BYTES];
};

static inline void gml5_zero(void *ptr, size_t bytes)
{
    uint8_t *p = (uint8_t *)ptr;
    for (size_t i = 0u; i < bytes; i++) {
        p[i] = 0u;
    }
}

static inline void gml5_copy(void *dst, const void *src, size_t bytes)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0u; i < bytes; i++) {
        d[i] = s[i];
    }
}

static inline char gml5_tolower(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static inline const char *gml5_basename(const char *path)
{
    if (!path) {
        return NULL;
    }
    const char *base = path;
    for (const char *p = path; *p != '\0'; p++) {
        if (*p == '/' || *p == '\\') {
            base = p + 1;
        }
    }
    return base;
}

static inline int gml5_ci_prefix(const char *s, const char *prefix)
{
    if (!s || !prefix) {
        return 0;
    }
    while (*prefix != '\0') {
        if (gml5_tolower(*s) != gml5_tolower(*prefix)) {
            return 0;
        }
        s++;
        prefix++;
    }
    return 1;
}

static inline int gml5_ci_exact_or_slot(const char *base, const char *stem)
{
    if (!gml5_ci_prefix(base, stem)) {
        return 0;
    }
    size_t n = 0u;
    while (stem[n] != '\0') {
        n++;
    }
    const char *tail = base + n;
    if (tail[0] == '\0') {
        return 1;
    }
    if (tail[0] == '_' && (gml5_tolower(tail[1]) == 'a' || gml5_tolower(tail[1]) == 'b') &&
        tail[2] == '\0') {
        return 1;
    }
    return 0;
}

/* Classify protected LUN 5 modem EFS partition names (case-insensitive,
 * tolerates path prefix and optional _a/_b slot suffix). */
static inline uint32_t gml5_classify_partition_name(const char *name)
{
    const char *base = gml5_basename(name);
    if (!base || base[0] == '\0') {
        return GML5_PART_UNKNOWN;
    }
    if (gml5_ci_exact_or_slot(base, "modemst1")) {
        return GML5_PART_MODEMST1;
    }
    if (gml5_ci_exact_or_slot(base, "modemst2")) {
        return GML5_PART_MODEMST2;
    }
    if (gml5_ci_exact_or_slot(base, "fsg")) {
        return GML5_PART_FSG;
    }
    if (gml5_ci_exact_or_slot(base, "fsc")) {
        return GML5_PART_FSC;
    }
    return GML5_PART_UNKNOWN;
}

static inline int gml5_is_sdf_device_name(const char *name)
{
    const char *base = gml5_basename(name);
    if (!base || !gml5_ci_prefix(base, "sdf")) {
        return 0;
    }
    if (base[3] == '\0') {
        return 1;
    }
    return base[3] >= '0' && base[3] <= '9';
}

static inline void gml5_guard_init(struct gml5_guard *g)
{
    if (!g) {
        return;
    }
    gml5_zero(g, sizeof(*g));
    g->hard_ro_enforced = 1u;
}

static inline void gml5_record_block(struct gml5_guard *g, uint32_t lun,
    uint32_t part_id, uint64_t lba, uint32_t bytes)
{
    if (!g) {
        return;
    }
    g->blocked_write_attempts++;
    g->last_blocked_lun = lun;
    g->last_blocked_part = part_id;
    g->last_blocked_lba = lba;
    g->last_blocked_bytes = bytes;
}

/* Hard raw UFS I/O authorization gate.
 * Unconditionally blocks ANY write targeting UFS LUN 5, /dev/block/sdf*, or
 * modemst1/modemst2/fsg/fsc regardless of caller-supplied LUN index. */
static inline int gml5_authorize_raw_ufs_io(struct gml5_guard *g, uint32_t lun,
    const char *part_name, uint32_t is_write, uint64_t lba, uint32_t bytes)
{
    uint32_t part_id = gml5_classify_partition_name(part_name);
    int protected_target = (lun == GML5_PROTECTED_LUN) ||
                           (part_id != GML5_PART_UNKNOWN) ||
                           gml5_is_sdf_device_name(part_name);
    if (is_write != 0u && protected_target) {
        gml5_record_block(g, lun, part_id, lba, bytes);
        return GML5_E_LUN5_WRITE_BLOCKED;
    }
    if (g && is_write == 0u) {
        g->read_ops_allowed++;
    }
    return GML5_OK;
}

/* Bridge guard for giulia_modem_contract.h storage actions.
 * Rejects any GMR_ACT_STORAGE_WRITE/FLUSH targeting LUN 5 or EFS partitions
 * unless explicitly routed to the isolated RAM/HFSX overlay. */
static inline int gml5_guard_modem_action(struct gml5_guard *g,
    const struct gmr_action *action, uint32_t target_lun, const char *part_name,
    uint32_t routed_to_isolated_overlay)
{
    if (!action) {
        return GML5_E_ARG;
    }
    if (action->kind != GMR_ACT_STORAGE_WRITE && action->kind != GMR_ACT_STORAGE_FLUSH) {
        return GML5_OK;
    }
    uint32_t part_id = gml5_classify_partition_name(part_name);
    int protected_target = (target_lun == GML5_PROTECTED_LUN) ||
                           (part_id != GML5_PART_UNKNOWN) ||
                           gml5_is_sdf_device_name(part_name);
    if (protected_target && routed_to_isolated_overlay == 0u) {
        gml5_record_block(g, target_lun, part_id,
                          action->offset / GML5_BLOCK_BYTES, (uint32_t)action->bytes);
        return GML5_E_LUN5_WRITE_BLOCKED;
    }
    if (g && action->kind == GMR_ACT_STORAGE_WRITE && routed_to_isolated_overlay != 0u) {
        g->write_ops_redirected++;
    }
    return GML5_OK;
}

/* Initialize a LUN-5 Read-Only + Copy-on-Write RAM/Overlay modem EFS store. */
static inline int gml5_store_init(struct gml5_store *s,
    const struct gml5_lun5_ro_ops *lun5_ro,
    const struct gml5_overlay_persist_ops *persist_opt,
    const uint64_t part_bytes[GML5_PART_COUNT],
    uint8_t *overlay_pool, size_t overlay_pool_bytes)
{
    if (!s || !lun5_ro || !lun5_ro->read_blocks || !part_bytes ||
        !overlay_pool || overlay_pool_bytes < GML5_BLOCK_BYTES ||
        (overlay_pool_bytes % GML5_BLOCK_BYTES) != 0u) {
        return GML5_E_ARG;
    }
    if (persist_opt && persist_opt->write_overlay_block) {
        if (persist_opt->target_is_isolated_var == 0u ||
            persist_opt->target_lun == GML5_PROTECTED_LUN) {
            return GML5_E_PERSIST_UNSAFE;
        }
    }
    size_t cap = overlay_pool_bytes / GML5_BLOCK_BYTES;
    if (cap > GML5_OVERLAY_MAX_SLOTS) {
        cap = GML5_OVERLAY_MAX_SLOTS;
    }
    gml5_zero(s, sizeof(*s));
    gml5_guard_init(&s->guard);
    s->lun5_ro = *lun5_ro;
    if (persist_opt) {
        s->persist = *persist_opt;
    }
    for (unsigned i = 0u; i < GML5_PART_COUNT; i++) {
        if ((part_bytes[i] % GML5_BLOCK_BYTES) != 0ULL ||
            part_bytes[i] > GML5_MAX_SECTORS * GML5_BLOCK_BYTES) {
            return GML5_E_ARG;
        }
        s->part_bytes[i] = part_bytes[i];
    }
    s->overlay_pool = overlay_pool;
    s->overlay_capacity = (uint32_t)cap;
    s->physical_lun5_writes = 0ULL;
    s->initialized = 1u;
    return GML5_OK;
}

static inline int gml5_find_slot(const struct gml5_store *s, uint32_t part_id, uint64_t lba)
{
    for (uint32_t i = 0u; i < s->overlay_capacity; i++) {
        if (s->slots[i].used && s->slots[i].part_id == part_id && s->slots[i].lba == lba) {
            return (int)i;
        }
    }
    return -1;
}

static inline int gml5_range_ok(const struct gml5_store *s, uint32_t part_id,
    uint64_t byte_offset, size_t bytes)
{
    if (!s || !s->initialized || part_id >= GML5_PART_COUNT) {
        return 0;
    }
    uint64_t limit = s->part_bytes[part_id];
    if (!limit || byte_offset > limit || (uint64_t)bytes > limit - byte_offset) {
        return 0;
    }
    return 1;
}

/* Read bytes from a protected LUN 5 partition, overlaying any session-local
 * writes from RAM while reading unmodified blocks read-only from LUN 5. */
static inline int gml5_store_read(struct gml5_store *s, uint32_t part_id,
    uint64_t byte_offset, void *dst, size_t bytes)
{
    if (!s || !s->initialized || !dst || !bytes) {
        return GML5_E_ARG;
    }
    if (!gml5_range_ok(s, part_id, byte_offset, bytes)) {
        return GML5_E_RANGE;
    }
    uint8_t *out = (uint8_t *)dst;
    size_t done = 0u;
    while (done < bytes) {
        uint64_t cur = byte_offset + (uint64_t)done;
        uint64_t lba = cur / GML5_BLOCK_BYTES;
        uint32_t blk_off = (uint32_t)(cur % GML5_BLOCK_BYTES);
        uint32_t chunk = GML5_BLOCK_BYTES - blk_off;
        if ((size_t)chunk > bytes - done) {
            chunk = (uint32_t)(bytes - done);
        }
        int slot = gml5_find_slot(s, part_id, lba);
        if (slot >= 0) {
            const uint8_t *src = s->overlay_pool + (size_t)slot * GML5_BLOCK_BYTES + blk_off;
            gml5_copy(out + done, src, chunk);
        } else {
            if (s->lun5_ro.read_blocks(s->lun5_ro.cookie, part_id, lba, 1u,
                                       s->scratch_block) != 0) {
                return GML5_E_IO;
            }
            s->lun5_blocks_read++;
            gml5_copy(out + done, s->scratch_block + blk_off, chunk);
        }
        done += chunk;
    }
    s->guard.read_ops_allowed++;
    return GML5_OK;
}

/* Redirect a modem NV write strictly into the isolated RAM overlay.
 * Hard-rejects GML5_WRITE_DIRECT_PHYSICAL; NEVER writes physical LUN 5. */
static inline int gml5_store_write(struct gml5_store *s, uint32_t part_id,
    uint64_t byte_offset, const void *src, size_t bytes, uint32_t flags)
{
    if (!s || !s->initialized || !src || !bytes) {
        return GML5_E_ARG;
    }
    if ((flags & GML5_WRITE_DIRECT_PHYSICAL) != 0u) {
        gml5_record_block(&s->guard, GML5_PROTECTED_LUN, part_id,
                          byte_offset / GML5_BLOCK_BYTES, (uint32_t)bytes);
        return GML5_E_LUN5_WRITE_BLOCKED;
    }
    if (!gml5_range_ok(s, part_id, byte_offset, bytes)) {
        return GML5_E_RANGE;
    }

    /* Pre-check free overlay slots atomically before modifying any state. */
    uint64_t first_lba = byte_offset / GML5_BLOCK_BYTES;
    uint64_t last_lba = (byte_offset + (uint64_t)bytes - 1ULL) / GML5_BLOCK_BYTES;
    uint32_t need_new = 0u;
    for (uint64_t lba = first_lba; lba <= last_lba; lba++) {
        if (gml5_find_slot(s, part_id, lba) < 0) {
            need_new++;
            if (need_new > s->overlay_capacity - s->overlay_used) {
                return GML5_E_OVERLAY_FULL;
            }
        }
    }

    const uint8_t *in = (const uint8_t *)src;
    size_t done = 0u;
    while (done < bytes) {
        uint64_t cur = byte_offset + (uint64_t)done;
        uint64_t lba = cur / GML5_BLOCK_BYTES;
        uint32_t blk_off = (uint32_t)(cur % GML5_BLOCK_BYTES);
        uint32_t chunk = GML5_BLOCK_BYTES - blk_off;
        if ((size_t)chunk > bytes - done) {
            chunk = (uint32_t)(bytes - done);
        }
        int slot = gml5_find_slot(s, part_id, lba);
        if (slot < 0) {
            for (uint32_t i = 0u; i < s->overlay_capacity; i++) {
                if (!s->slots[i].used) {
                    slot = (int)i;
                    break;
                }
            }
            if (slot < 0) {
                return GML5_E_OVERLAY_FULL;
            }
            uint8_t *dst_blk = s->overlay_pool + (size_t)slot * GML5_BLOCK_BYTES;
            if (blk_off != 0u || chunk != GML5_BLOCK_BYTES) {
                /* Copy-on-write: read base block read-only from LUN 5 first. */
                if (s->lun5_ro.read_blocks(s->lun5_ro.cookie, part_id, lba, 1u,
                                           dst_blk) != 0) {
                    return GML5_E_IO;
                }
                s->lun5_blocks_read++;
            }
            s->slots[slot].lba = lba;
            s->slots[slot].part_id = part_id;
            s->slots[slot].used = 1u;
            s->slots[slot].dirty = 0u;
            s->overlay_used++;
        }
        uint8_t *dst_blk = s->overlay_pool + (size_t)slot * GML5_BLOCK_BYTES;
        gml5_copy(dst_blk + blk_off, in + done, chunk);
        if (!s->slots[slot].dirty) {
            s->slots[slot].dirty = 1u;
            s->dirty_blocks++;
        }
        done += chunk;
    }

    s->overlay_writes++;
    s->overlay_bytes_written += (uint64_t)bytes;
    s->guard.write_ops_redirected++;
    return GML5_OK;
}

/* Flush dirty overlay blocks ONLY to the isolated /private/var overlay sink
 * (never to physical LUN 5). In RAM-only mode, marks checkpoint clean. */
static inline int gml5_store_flush(struct gml5_store *s)
{
    if (!s || !s->initialized) {
        return GML5_E_ARG;
    }
    if (s->persist.write_overlay_block) {
        if (s->persist.target_is_isolated_var == 0u ||
            s->persist.target_lun == GML5_PROTECTED_LUN) {
            gml5_record_block(&s->guard, s->persist.target_lun, GML5_PART_UNKNOWN, 0ULL, 0u);
            return GML5_E_LUN5_WRITE_BLOCKED;
        }
        for (uint32_t i = 0u; i < s->overlay_capacity; i++) {
            if (!s->slots[i].used || !s->slots[i].dirty) {
                continue;
            }
            const uint8_t *blk = s->overlay_pool + (size_t)i * GML5_BLOCK_BYTES;
            if (s->persist.write_overlay_block(s->persist.cookie, s->slots[i].part_id,
                                               s->slots[i].lba, blk) != 0) {
                return GML5_E_IO;
            }
            s->slots[i].dirty = 0u;
            if (s->dirty_blocks > 0u) {
                s->dirty_blocks--;
            }
        }
        if (s->persist.sync_overlay && s->persist.sync_overlay(s->persist.cookie) != 0) {
            return GML5_E_IO;
        }
    } else {
        for (uint32_t i = 0u; i < s->overlay_capacity; i++) {
            if (s->slots[i].used && s->slots[i].dirty) {
                s->slots[i].dirty = 0u;
            }
        }
        s->dirty_blocks = 0u;
    }
    s->overlay_flushes++;
    return GML5_OK;
}

/* Freestanding bounded status formatter for modem LUN-5 RO guard telemetry. */
static inline size_t gml5_format_status(const struct gml5_store *s, char *buf, size_t cap)
{
    if (!buf || cap == 0u) {
        return 0u;
    }
    size_t len = 0u;
    const char *p;
    char num[24];
    uint64_t vals[6];
    const char *keys[6] = {
        "GIULIA MODEM: lun5_ro=1 phys_lun5_writes=",
        " blocked_writes=",
        " overlay_writes=",
        " overlay_used=",
        " overlay_cap=",
        " dirty_blocks="
    };
    if (!s) {
        p = "GIULIA MODEM: lun5_ro=1 store=null phys_lun5_writes=0";
        while (*p != '\0') {
            if (len + 1u < cap) {
                buf[len] = *p;
            }
            len++;
            p++;
        }
        buf[len < cap - 1u ? len : cap - 1u] = '\0';
        return len < cap - 1u ? len : cap - 1u;
    }
    vals[0] = s->physical_lun5_writes;
    vals[1] = s->guard.blocked_write_attempts;
    vals[2] = s->overlay_writes;
    vals[3] = (uint64_t)s->overlay_used;
    vals[4] = (uint64_t)s->overlay_capacity;
    vals[5] = (uint64_t)s->dirty_blocks;
    for (unsigned k = 0u; k < 6u; k++) {
        p = keys[k];
        while (*p != '\0') {
            if (len + 1u < cap) {
                buf[len] = *p;
            }
            len++;
            p++;
        }
        uint64_t v = vals[k];
        unsigned n = 0u;
        if (v == 0ULL) {
            num[n++] = '0';
        } else {
            while (v > 0ULL && n < 24u) {
                num[n++] = (char)('0' + (v % 10ULL));
                v /= 10ULL;
            }
        }
        while (n > 0u) {
            if (len + 1u < cap) {
                buf[len] = num[n - 1u];
            }
            len++;
            n--;
        }
    }
    size_t written = len < cap - 1u ? len : cap - 1u;
    buf[written] = '\0';
    return written;
}

#endif /* GIULIA_MODEM_LUN5_RO_GUARD_H */
