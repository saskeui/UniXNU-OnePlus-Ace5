/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Pure freestanding C11/C++14 Milestone G5 Adreno 750v2 userspace command,
 * buffer object (BO), GPU VA free-list, PM4 Type-7 packet builder, RB0
 * wrap-around submission, hardware fence wait, and syncobj import engine.
 *
 * Design invariants:
 *   - Zero kernel/libc headers, zero floating point (FP_ARITH == 0), zero heap
 *     allocation (caller supplies fixed state block so sizeof(GiuliaGPU) <= 16384
 *     remains untouched when wired into GiuliaGPUUserClient).
 *   - Strictly validates every userspace field against overflow, alignment,
 *     handle ownership, VA non-overlap, and ringbuffer free capacity before
 *     mutating any state or ringbuffer word.
 *   - Clean under Clang 18 -Weverything -Werror -Wshorten-64-to-32 (C11 & C++14)
 *     and AArch64 freestanding -mgeneral-regs-only.
 */
#ifndef GIULIA_GPU_SUBMIT_H
#define GIULIA_GPU_SUBMIT_H

#include <stdint.h>
#include <stddef.h>
#include "giulia_gpu_uabi.h"

/* Adreno 7xx PM4 Type-7 opcodes (exact mainline adreno_pm4.xml / adreno_gen7.c) */
#define GGU_PM4_CP_NOP              0x10u
#define GGU_PM4_CP_WAIT_MEM_WRITES  0x12u
#define GGU_PM4_CP_WAIT_FOR_ME      0x13u
#define GGU_PM4_CP_WAIT_FOR_IDLE    0x26u
#define GGU_PM4_CP_CACHE_INVALIDATE 0x31u
#define GGU_PM4_CP_MEM_WRITE        0x3du
#define GGU_PM4_CP_INDIRECT_BUFFER  0x3fu
#define GGU_PM4_CP_EVENT_WRITE      0x46u
#define GGU_PM4_CP_CACHE_FLUSH_TS   0x4au
#define GGU_PM4_CP_SET_MARKER       0x65u

/* PM4 Type-7 header tag & staging limits */
#define GGU_PM4_PKT7_TAG            0x70000000u
#define GGU_PM4_PKT7_MAX_COUNT      0x00007fffu
#define GGU_VA_MAX_RANGES           (GGU_MAX_BOS + 2u) /* 256 BOs -> at most 257 free gaps */
#define GGU_SUBMIT_STAGE_DWORDS     96u /* Max 16*4 + cache/wait/fence packets <= 84 dwords */
#define GGU_WAIT_STEP_US            100u
#define GGU_WAIT_MAX_ITERS          50000u /* Bounded 5s safety cap per wait call */
#define GGU_HANG_THRESHOLD_NS       UINT64_C(2000000000) /* 2s stall with zero RPTR progress */

/* ---- Static Device Capability Snapshot ---- */
struct ggu_device_info {
    uint64_t gmem_base;
    uint64_t va_start;
    uint64_t va_size;
    uint32_t chip_id;
    uint32_t gpu_id;
    uint32_t rev_id;
    uint32_t gmem_size;
    uint32_t max_freq_hz;
    uint32_t page_size;
    uint32_t fence_abi;
    uint32_t reserved;
    char     rev_name[16];
};

/* ---- 16 KiB-Aligned GPU VA Free-List Allocator ---- */
struct ggu_va_range {
    uint64_t start;
    uint64_t size;
};

struct ggu_va_alloc {
    uint64_t            va_start;
    uint64_t            va_size;
    uint64_t            allocated_bytes;
    uint32_t            page_size;
    uint32_t            free_count;
    struct ggu_va_range free_ranges[GGU_VA_MAX_RANGES];
};

/* ---- Per-Context BO & Syncobj Tables ---- */
struct ggu_bo {
    uint64_t iova;
    uint64_t size;
    uint64_t backing_id;
    uint32_t handle;
    uint32_t flags;
    uint32_t refcount;
    uint32_t active;
};

struct ggu_syncobj {
    uint64_t provider_epoch;
    uint64_t fence_seq64;
    uint32_t handle;
    uint32_t kind;
    uint32_t flags;
    uint32_t queue_index;
    uint32_t active;
    uint32_t reserved;
};

struct ggu_bo_ops {
    void *cookie;
    int (*alloc_backing)(void *cookie, uint64_t aligned_size, uint64_t iova,
                         uint32_t flags, uint64_t *backing_id_out);
    void (*free_backing)(void *cookie, uint64_t backing_id, uint64_t iova,
                         uint64_t aligned_size);
};

struct ggu_syncobj_ops {
    void *cookie;
    /* Returns 1 if provider_epoch & queue_index match a live GGFP_ABI=1 provider. */
    int (*validate_hw_fence_epoch)(void *cookie, uint64_t provider_epoch,
                                   uint32_t queue_index);
};

struct ggu_context {
    uint64_t            last_submitted_fence;
    uint32_t            context_id;
    uint32_t            active;
    uint32_t            next_bo_handle;
    uint32_t            next_syncobj_handle;
    uint32_t            active_bo_count;
    uint32_t            active_syncobj_count;
    struct ggu_va_alloc va;
    struct ggu_bo       bos[GGU_MAX_BOS];
    struct ggu_syncobj  syncobjs[GGU_MAX_SYNCOBJS];
};

/* ---- RB0 Ringbuffer & Hardware Fence Engine ---- */
struct ggu_ring_ops {
    void *cookie;
    int (*read_rptr)(void *cookie, uint32_t *rptr_out);
    int (*write_wptr)(void *cookie, uint32_t wptr);
    int (*cache_publish)(void *cookie, const void *ptr, size_t bytes);
    int (*barrier)(void *cookie);
    int (*delay_us)(void *cookie, unsigned us);
    /* Returns 1 if GPU/SMMU fault or CM3 NMI detected, 0 if healthy. */
    int (*check_fault)(void *cookie);
    /* Optional: read 64-bit GPU/AON timestamp for GGU_PARAM_TIMESTAMP. */
    int (*read_timestamp)(void *cookie, uint64_t *ts_out);
};

struct ggu_ring_state {
    uint32_t          *rb_words;
    volatile uint32_t *fence32_cpu;
    volatile uint64_t *fence64_cpu;
    uint64_t           fence32_iova;
    uint64_t           fence64_iova;
    uint64_t           next_seq64;
    uint64_t           last_completed_seq64;
    uint32_t           rb_dwords;
    uint32_t           wptr;
    uint32_t           rptr_cached;
    uint32_t           ring_ready;
    uint32_t           hung;
    uint32_t           hang_count;
    uint32_t           total_submits;
    uint32_t           reserved;
};

/* ---- Internal freestanding zero-fill & string helpers ---- */
static inline void ggu_zero_mem(void *ptr, size_t bytes)
{
    uint8_t *p = GGU_CAST(uint8_t *, ptr);
    size_t i;
    for (i = 0u; i < bytes; ++i)
        p[i] = 0u;
}

static inline void ggu_copy_name16(char dst[16], const char *src)
{
    size_t i = 0u;
    if (src) {
        while (i < 15u && src[i] != '\0') {
            dst[i] = src[i];
            ++i;
        }
    }
    while (i < 16u) {
        dst[i] = '\0';
        ++i;
    }
}

/* ---- Default Adreno 750v2 (SM8650) Device Info ---- */
static inline void ggu_device_info_init_a750v2(struct ggu_device_info *info)
{
    if (!info)
        return;
    ggu_zero_mem(info, sizeof(*info));
    info->chip_id     = GGU_CHIP_ID;
    info->gpu_id      = GGU_GPU_ID;
    info->rev_id      = GGU_REV_ID;
    info->gmem_size   = GGU_GMEM_SIZE_BYTES;
    info->gmem_base   = GGU_GMEM_BASE_ADDR;
    info->va_start    = GGU_VA_START;
    info->va_size     = GGU_VA_SIZE;
    info->max_freq_hz = GGU_MAX_FREQ_HZ;
    info->page_size   = GGU_PAGE_SIZE;
    info->fence_abi   = GGU_FENCE_IMPORT_ABI;
    ggu_copy_name16(info->rev_name, GGU_REV_NAME);
}

/* ============================================================================
 * 1. Adreno 7xx PM4 Type-7 Packet Builders (Odd-Parity Header Encoding)
 * ============================================================================ */

static inline uint32_t ggu_pm4_parity(uint32_t val)
{
    uint32_t x = val ^ (val >> 4) ^ (val >> 8) ^ (val >> 12) ^
                 (val >> 16) ^ (val >> 20) ^ (val >> 24) ^ (val >> 28);
    return (0x9669u >> (x & 0xfu)) & 1u;
}

static inline uint32_t ggu_pm4_pkt7(uint32_t opcode, uint32_t payload_dwords)
{
    uint32_t op = opcode & 0x7fu;
    uint32_t cnt = payload_dwords & GGU_PM4_PKT7_MAX_COUNT;
    return GGU_PM4_PKT7_TAG |
           cnt |
           (ggu_pm4_parity(cnt) << 15) |
           (op << 16) |
           (ggu_pm4_parity(op) << 23);
}

static inline int ggu_pm4_pkt7_valid(uint32_t hdr)
{
    uint32_t op = (hdr >> 16) & 0x7fu;
    uint32_t cnt = hdr & GGU_PM4_PKT7_MAX_COUNT;
    if ((hdr & 0xff000000u) != GGU_PM4_PKT7_TAG)
        return 0;
    if (((hdr >> 23) & 1u) != ggu_pm4_parity(op))
        return 0;
    if (((hdr >> 15) & 1u) != ggu_pm4_parity(cnt))
        return 0;
    return 1;
}

static inline int ggu_pm4_reserve(uint32_t *out, uint32_t cap,
                                  const uint32_t *pos, uint32_t need)
{
    if (!out || !pos || need == 0u || *pos > cap || need > cap - *pos)
        return GGU_ERR_NOSPC;
    return GGU_OK;
}

static inline int ggu_pm4_emit_nop(uint32_t *out, uint32_t cap,
                                   uint32_t *pos, uint32_t payload_dwords)
{
    uint32_t i;
    if (payload_dwords > GGU_PM4_PKT7_MAX_COUNT)
        return GGU_ERR_INVAL;
    if (ggu_pm4_reserve(out, cap, pos, 1u + payload_dwords) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GGU_PM4_CP_NOP, payload_dwords);
    for (i = 0u; i < payload_dwords; ++i)
        out[(*pos)++] = 0u;
    return GGU_OK;
}

static inline int ggu_pm4_emit_wait_mem_writes(uint32_t *out, uint32_t cap, uint32_t *pos)
{
    if (ggu_pm4_reserve(out, cap, pos, 1u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GGU_PM4_CP_WAIT_MEM_WRITES, 0u);
    return GGU_OK;
}

static inline int ggu_pm4_emit_wait_for_me(uint32_t *out, uint32_t cap, uint32_t *pos)
{
    if (ggu_pm4_reserve(out, cap, pos, 1u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GGU_PM4_CP_WAIT_FOR_ME, 0u);
    return GGU_OK;
}

static inline int ggu_pm4_emit_wait_for_idle(uint32_t *out, uint32_t cap, uint32_t *pos)
{
    if (ggu_pm4_reserve(out, cap, pos, 1u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GGU_PM4_CP_WAIT_FOR_IDLE, 0u);
    return GGU_OK;
}

static inline int ggu_pm4_emit_cache_invalidate(uint32_t *out, uint32_t cap, uint32_t *pos)
{
    if (ggu_pm4_reserve(out, cap, pos, 1u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GGU_PM4_CP_CACHE_INVALIDATE, 0u);
    return GGU_OK;
}

static inline int ggu_pm4_emit_set_marker(uint32_t *out, uint32_t cap,
                                          uint32_t *pos, uint32_t mode)
{
    if (ggu_pm4_reserve(out, cap, pos, 2u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GGU_PM4_CP_SET_MARKER, 1u);
    out[(*pos)++] = mode;
    return GGU_OK;
}

static inline int ggu_pm4_emit_indirect_buffer(uint32_t *out, uint32_t cap,
                                               uint32_t *pos, uint64_t ib_iova,
                                               uint32_t dwords)
{
    if ((ib_iova & 3u) != 0u || dwords == 0u || dwords > GGU_MAX_IB_DWORDS)
        return GGU_ERR_INVAL;
    if (ggu_pm4_reserve(out, cap, pos, 4u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GGU_PM4_CP_INDIRECT_BUFFER, 3u);
    out[(*pos)++] = GGU_CAST(uint32_t, ib_iova & 0xffffffffu);
    out[(*pos)++] = GGU_CAST(uint32_t, (ib_iova >> 32) & 0xffffffffu);
    out[(*pos)++] = dwords;
    return GGU_OK;
}

static inline int ggu_pm4_emit_mem_write32(uint32_t *out, uint32_t cap,
                                           uint32_t *pos, uint64_t dst_iova,
                                           uint32_t val32)
{
    if ((dst_iova & 3u) != 0u)
        return GGU_ERR_INVAL;
    if (ggu_pm4_reserve(out, cap, pos, 4u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GGU_PM4_CP_MEM_WRITE, 3u);
    out[(*pos)++] = GGU_CAST(uint32_t, dst_iova & 0xffffffffu);
    out[(*pos)++] = GGU_CAST(uint32_t, (dst_iova >> 32) & 0xffffffffu);
    out[(*pos)++] = val32;
    return GGU_OK;
}

static inline int ggu_pm4_emit_mem_write64(uint32_t *out, uint32_t cap,
                                           uint32_t *pos, uint64_t dst_iova,
                                           uint64_t val64)
{
    if ((dst_iova & 7u) != 0u)
        return GGU_ERR_INVAL;
    if (ggu_pm4_reserve(out, cap, pos, 5u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GGU_PM4_CP_MEM_WRITE, 4u);
    out[(*pos)++] = GGU_CAST(uint32_t, dst_iova & 0xffffffffu);
    out[(*pos)++] = GGU_CAST(uint32_t, (dst_iova >> 32) & 0xffffffffu);
    out[(*pos)++] = GGU_CAST(uint32_t, val64 & 0xffffffffu);
    out[(*pos)++] = GGU_CAST(uint32_t, (val64 >> 32) & 0xffffffffu);
    return GGU_OK;
}

static inline int ggu_pm4_emit_event_write(uint32_t *out, uint32_t cap,
                                           uint32_t *pos, uint32_t event_id)
{
    if (ggu_pm4_reserve(out, cap, pos, 2u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GGU_PM4_CP_EVENT_WRITE, 1u);
    out[(*pos)++] = event_id;
    return GGU_OK;
}

static inline int ggu_pm4_emit_event_write_ts(uint32_t *out, uint32_t cap,
                                              uint32_t *pos, uint32_t event_flags,
                                              uint64_t dst_iova, uint32_t val32)
{
    if ((dst_iova & 3u) != 0u)
        return GGU_ERR_INVAL;
    if (ggu_pm4_reserve(out, cap, pos, 5u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GGU_PM4_CP_EVENT_WRITE, 4u);
    out[(*pos)++] = event_flags;
    out[(*pos)++] = GGU_CAST(uint32_t, dst_iova & 0xffffffffu);
    out[(*pos)++] = GGU_CAST(uint32_t, (dst_iova >> 32) & 0xffffffffu);
    out[(*pos)++] = val32;
    return GGU_OK;
}

static inline int ggu_pm4_emit_cache_flush_ts(uint32_t *out, uint32_t cap,
                                              uint32_t *pos, uint64_t dst_iova,
                                              uint64_t ts64)
{
    if ((dst_iova & 7u) != 0u)
        return GGU_ERR_INVAL;
    if (ggu_pm4_reserve(out, cap, pos, 5u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GGU_PM4_CP_CACHE_FLUSH_TS, 4u);
    out[(*pos)++] = GGU_CAST(uint32_t, dst_iova & 0xffffffffu);
    out[(*pos)++] = GGU_CAST(uint32_t, (dst_iova >> 32) & 0xffffffffu);
    out[(*pos)++] = GGU_CAST(uint32_t, ts64 & 0xffffffffu);
    out[(*pos)++] = GGU_CAST(uint32_t, (ts64 >> 32) & 0xffffffffu);
    return GGU_OK;
}

/* ============================================================================
 * 2. 16 KiB-Aligned GPU VA Free-List Allocator with Coalescing
 * ============================================================================ */

static inline int ggu_align_up_u64(uint64_t val, uint64_t align, uint64_t *out)
{
    uint64_t mask;
    if (!out || align == 0u || (align & (align - 1u)) != 0u)
        return GGU_ERR_INVAL;
    mask = align - 1u;
    if (val > UINT64_MAX - mask)
        return GGU_ERR_OVERFLOW;
    *out = (val + mask) & ~mask;
    return GGU_OK;
}

static inline int ggu_va_init(struct ggu_va_alloc *va, uint64_t va_start,
                              uint64_t va_size, uint32_t page_size)
{
    uint64_t ps;
    if (!va || page_size < 4096u || (page_size & (page_size - 1u)) != 0u)
        return GGU_ERR_INVAL;
    ps = GGU_CAST(uint64_t, page_size);
    if (va_start == 0u || va_size == 0u || (va_start & (ps - 1u)) != 0u ||
        (va_size & (ps - 1u)) != 0u || va_size > UINT64_MAX - va_start)
        return GGU_ERR_INVAL;

    ggu_zero_mem(va, sizeof(*va));
    va->va_start = va_start;
    va->va_size = va_size;
    va->page_size = page_size;
    va->free_count = 1u;
    va->free_ranges[0].start = va_start;
    va->free_ranges[0].size = va_size;
    return GGU_OK;
}

static inline int ggu_va_check_invariants(const struct ggu_va_alloc *va)
{
    uint64_t ps, free_sum = 0u, end_limit;
    uint32_t i;

    if (!va || va->page_size < 4096u || (va->page_size & (va->page_size - 1u)) != 0u)
        return 0;
    ps = GGU_CAST(uint64_t, va->page_size);
    if (va->va_start == 0u || va->va_size == 0u ||
        va->va_size > UINT64_MAX - va->va_start ||
        va->free_count > GGU_VA_MAX_RANGES)
        return 0;
    end_limit = va->va_start + va->va_size;

    for (i = 0u; i < va->free_count; ++i) {
        uint64_t s = va->free_ranges[i].start;
        uint64_t sz = va->free_ranges[i].size;
        if (sz == 0u || (s & (ps - 1u)) != 0u || (sz & (ps - 1u)) != 0u)
            return 0;
        if (s < va->va_start || s >= end_limit || sz > end_limit - s)
            return 0;
        if (i > 0u) {
            uint64_t prev_end = va->free_ranges[i - 1u].start + va->free_ranges[i - 1u].size;
            /* Must be strictly increasing with a gap (never overlapping or uncoalesced). */
            if (prev_end >= s)
                return 0;
        }
        if (sz > UINT64_MAX - free_sum)
            return 0;
        free_sum += sz;
    }

    if (va->allocated_bytes > va->va_size || free_sum != va->va_size - va->allocated_bytes)
        return 0;
    return 1;
}

static inline int ggu_va_alloc_range(struct ggu_va_alloc *va, uint64_t aligned_size,
                                     uint64_t fixed_iova, int is_fixed,
                                     uint64_t *iova_out)
{
    uint64_t ps;
    uint32_t i, k;

    if (!va || !iova_out || aligned_size == 0u || !ggu_va_check_invariants(va))
        return GGU_ERR_INVAL;
    ps = GGU_CAST(uint64_t, va->page_size);
    if ((aligned_size & (ps - 1u)) != 0u || aligned_size > va->va_size)
        return GGU_ERR_INVAL;

    if (is_fixed) {
        uint64_t end_limit = va->va_start + va->va_size;
        if (fixed_iova < va->va_start || fixed_iova >= end_limit ||
            (fixed_iova & (ps - 1u)) != 0u ||
            aligned_size > end_limit - fixed_iova)
            return GGU_ERR_INVAL;
        for (i = 0u; i < va->free_count; ++i) {
            uint64_t rs = va->free_ranges[i].start;
            uint64_t rsz = va->free_ranges[i].size;
            uint64_t rend = rs + rsz;
            if (fixed_iova >= rs && fixed_iova < rend && aligned_size <= rend - fixed_iova) {
                uint64_t left_sz = fixed_iova - rs;
                uint64_t right_start = fixed_iova + aligned_size;
                uint64_t right_sz = rend - right_start;

                if (left_sz == 0u && right_sz == 0u) {
                    for (k = i; k + 1u < va->free_count; ++k)
                        va->free_ranges[k] = va->free_ranges[k + 1u];
                    va->free_count--;
                    va->free_ranges[va->free_count].start = 0u;
                    va->free_ranges[va->free_count].size = 0u;
                } else if (left_sz == 0u) {
                    va->free_ranges[i].start = right_start;
                    va->free_ranges[i].size = right_sz;
                } else if (right_sz == 0u) {
                    va->free_ranges[i].size = left_sz;
                } else {
                    if (va->free_count >= GGU_VA_MAX_RANGES)
                        return GGU_ERR_NOSPC;
                    for (k = va->free_count; k > i + 1u; --k)
                        va->free_ranges[k] = va->free_ranges[k - 1u];
                    va->free_ranges[i].size = left_sz;
                    va->free_ranges[i + 1u].start = right_start;
                    va->free_ranges[i + 1u].size = right_sz;
                    va->free_count++;
                }
                va->allocated_bytes += aligned_size;
                *iova_out = fixed_iova;
                return GGU_OK;
            }
        }
        return GGU_ERR_NOSPC;
    }

    /* Automatic first-fit allocation */
    for (i = 0u; i < va->free_count; ++i) {
        if (va->free_ranges[i].size >= aligned_size) {
            uint64_t chosen = va->free_ranges[i].start;
            if (va->free_ranges[i].size == aligned_size) {
                for (k = i; k + 1u < va->free_count; ++k)
                    va->free_ranges[k] = va->free_ranges[k + 1u];
                va->free_count--;
                va->free_ranges[va->free_count].start = 0u;
                va->free_ranges[va->free_count].size = 0u;
            } else {
                va->free_ranges[i].start += aligned_size;
                va->free_ranges[i].size -= aligned_size;
            }
            va->allocated_bytes += aligned_size;
            *iova_out = chosen;
            return GGU_OK;
        }
    }
    return GGU_ERR_NOSPC;
}

static inline int ggu_va_free_range(struct ggu_va_alloc *va, uint64_t iova,
                                    uint64_t aligned_size)
{
    uint64_t ps, end, end_limit;
    uint32_t idx, k;
    int merge_left = 0, merge_right = 0;

    if (!va || aligned_size == 0u || !ggu_va_check_invariants(va))
        return GGU_ERR_INVAL;
    ps = GGU_CAST(uint64_t, va->page_size);
    end_limit = va->va_start + va->va_size;
    if ((iova & (ps - 1u)) != 0u || (aligned_size & (ps - 1u)) != 0u ||
        iova < va->va_start || iova >= end_limit || aligned_size > end_limit - iova ||
        aligned_size > va->allocated_bytes)
        return GGU_ERR_INVAL;

    end = iova + aligned_size;

    /* Locate insertion point keeping free_ranges sorted by start address */
    idx = 0u;
    while (idx < va->free_count && va->free_ranges[idx].start < iova)
        ++idx;

    /* Reject double-free / overlap against left or right neighbor */
    if (idx > 0u) {
        uint64_t prev_end = va->free_ranges[idx - 1u].start + va->free_ranges[idx - 1u].size;
        if (prev_end > iova)
            return GGU_ERR_INVAL;
        if (prev_end == iova)
            merge_left = 1;
    }
    if (idx < va->free_count) {
        if (end > va->free_ranges[idx].start)
            return GGU_ERR_INVAL;
        if (end == va->free_ranges[idx].start)
            merge_right = 1;
    }

    if (merge_left && merge_right) {
        va->free_ranges[idx - 1u].size += aligned_size + va->free_ranges[idx].size;
        for (k = idx; k + 1u < va->free_count; ++k)
            va->free_ranges[k] = va->free_ranges[k + 1u];
        va->free_count--;
        va->free_ranges[va->free_count].start = 0u;
        va->free_ranges[va->free_count].size = 0u;
    } else if (merge_left) {
        va->free_ranges[idx - 1u].size += aligned_size;
    } else if (merge_right) {
        va->free_ranges[idx].start = iova;
        va->free_ranges[idx].size += aligned_size;
    } else {
        if (va->free_count >= GGU_VA_MAX_RANGES)
            return GGU_ERR_NOSPC;
        for (k = va->free_count; k > idx; --k)
            va->free_ranges[k] = va->free_ranges[k - 1u];
        va->free_ranges[idx].start = iova;
        va->free_ranges[idx].size = aligned_size;
        va->free_count++;
    }

    va->allocated_bytes -= aligned_size;
    return GGU_OK;
}

/* ============================================================================
 * 3. Context, BO, Syncobj & Device Parameter Management
 * ============================================================================ */

static inline int ggu_ctx_init(struct ggu_context *ctx, uint32_t context_id,
                               uint64_t va_start, uint64_t va_size,
                               uint32_t page_size)
{
    int rc;
    if (!ctx || context_id == 0u)
        return GGU_ERR_INVAL;
    ggu_zero_mem(ctx, sizeof(*ctx));
    rc = ggu_va_init(&ctx->va, va_start, va_size, page_size);
    if (rc != GGU_OK)
        return rc;
    ctx->context_id = context_id;
    ctx->active = 1u;
    ctx->next_bo_handle = 1u;
    ctx->next_syncobj_handle = 1u;
    return GGU_OK;
}

static inline struct ggu_bo *ggu_ctx_find_bo(struct ggu_context *ctx, uint32_t handle)
{
    uint32_t i;
    if (!ctx || !ctx->active || handle == 0u)
        return GGU_NULL;
    for (i = 0u; i < GGU_MAX_BOS; ++i) {
        if (ctx->bos[i].active && ctx->bos[i].handle == handle)
            return &ctx->bos[i];
    }
    return GGU_NULL;
}

static inline const struct ggu_bo *ggu_ctx_find_bo_const(const struct ggu_context *ctx,
                                                         uint32_t handle)
{
    uint32_t i;
    if (!ctx || !ctx->active || handle == 0u)
        return GGU_NULL;
    for (i = 0u; i < GGU_MAX_BOS; ++i) {
        if (ctx->bos[i].active && ctx->bos[i].handle == handle)
            return &ctx->bos[i];
    }
    return GGU_NULL;
}

static inline struct ggu_syncobj *ggu_ctx_find_syncobj(struct ggu_context *ctx,
                                                       uint32_t handle)
{
    uint32_t i;
    if (!ctx || !ctx->active || handle == 0u)
        return GGU_NULL;
    for (i = 0u; i < GGU_MAX_SYNCOBJS; ++i) {
        if (ctx->syncobjs[i].active && ctx->syncobjs[i].handle == handle)
            return &ctx->syncobjs[i];
    }
    return GGU_NULL;
}

static inline uint32_t ggu_ctx_next_bo_handle(struct ggu_context *ctx)
{
    uint32_t tries;
    for (tries = 0u; tries < GGU_MAX_BOS + 2u; ++tries) {
        uint32_t h = ctx->next_bo_handle++;
        if (ctx->next_bo_handle == 0u)
            ctx->next_bo_handle = 1u;
        if (h != 0u && !ggu_ctx_find_bo(ctx, h))
            return h;
    }
    return 0u;
}

static inline uint32_t ggu_ctx_next_syncobj_handle(struct ggu_context *ctx)
{
    uint32_t tries;
    for (tries = 0u; tries < GGU_MAX_SYNCOBJS + 2u; ++tries) {
        uint32_t h = ctx->next_syncobj_handle++;
        if (ctx->next_syncobj_handle == 0u)
            ctx->next_syncobj_handle = 1u;
        if (h != 0u && !ggu_ctx_find_syncobj(ctx, h))
            return h;
    }
    return 0u;
}

static inline int ggu_gem_new(struct ggu_context *ctx,
                              const struct ggu_bo_ops *bo_ops,
                              const struct ggu_gem_new_req *req,
                              struct ggu_gem_new_rsp *rsp)
{
    uint64_t aligned_size = 0u, iova = 0u, backing_id = 0u;
    uint32_t flags, slot = GGU_MAX_BOS, handle, i;
    int is_fixed, rc;

    if (!ctx || !ctx->active || !req || !rsp)
        return GGU_ERR_INVAL;
    ggu_zero_mem(rsp, sizeof(*rsp));

    if (req->reserved != 0u || req->size == 0u)
        return GGU_ERR_INVAL;
    if (req->size > GGU_MAX_BO_SIZE)
        return GGU_ERR_OVERFLOW;
    if ((req->flags & ~GGU_BO_VALID_FLAGS) != 0u)
        return GGU_ERR_INVAL;
    if ((req->flags & GGU_BO_WC) != 0u && (req->flags & GGU_BO_CACHED) != 0u)
        return GGU_ERR_INVAL;

    flags = req->flags;
    if ((flags & (GGU_BO_WC | GGU_BO_CACHED)) == 0u)
        flags |= GGU_BO_WC;

    is_fixed = (flags & GGU_BO_MAP_FIXED) != 0u ? 1 : 0;
    if (!is_fixed && req->fixed_iova != 0u)
        return GGU_ERR_INVAL;

    rc = ggu_align_up_u64(req->size, GGU_CAST(uint64_t, ctx->va.page_size), &aligned_size);
    if (rc != GGU_OK || aligned_size > GGU_MAX_BO_SIZE)
        return GGU_ERR_OVERFLOW;

    if (ctx->active_bo_count >= GGU_MAX_BOS)
        return GGU_ERR_NOSPC;
    for (i = 0u; i < GGU_MAX_BOS; ++i) {
        if (!ctx->bos[i].active) {
            slot = i;
            break;
        }
    }
    if (slot >= GGU_MAX_BOS)
        return GGU_ERR_NOSPC;

    handle = ggu_ctx_next_bo_handle(ctx);
    if (handle == 0u)
        return GGU_ERR_NOSPC;

    rc = ggu_va_alloc_range(&ctx->va, aligned_size, req->fixed_iova, is_fixed, &iova);
    if (rc != GGU_OK)
        return rc;

    if (bo_ops && bo_ops->alloc_backing) {
        rc = bo_ops->alloc_backing(bo_ops->cookie, aligned_size, iova, flags, &backing_id);
        if (rc != GGU_OK) {
            (void)ggu_va_free_range(&ctx->va, iova, aligned_size);
            return rc;
        }
    }

    ctx->bos[slot].iova = iova;
    ctx->bos[slot].size = aligned_size;
    ctx->bos[slot].backing_id = backing_id;
    ctx->bos[slot].handle = handle;
    ctx->bos[slot].flags = flags;
    ctx->bos[slot].refcount = 1u;
    ctx->bos[slot].active = 1u;
    ctx->active_bo_count++;

    rsp->iova = iova;
    rsp->aligned_size = aligned_size;
    rsp->handle = handle;
    rsp->flags = flags;
    return GGU_OK;
}

static inline int ggu_gem_info(const struct ggu_context *ctx,
                               const struct ggu_gem_info_req *req,
                               struct ggu_gem_info_rsp *rsp)
{
    const struct ggu_bo *bo;
    if (!ctx || !ctx->active || !req || !rsp || req->reserved != 0u)
        return GGU_ERR_INVAL;
    ggu_zero_mem(rsp, sizeof(*rsp));

    bo = ggu_ctx_find_bo_const(ctx, req->handle);
    if (!bo)
        return GGU_ERR_NOENT;

    rsp->iova = bo->iova;
    rsp->size = bo->size;
    rsp->handle = bo->handle;
    rsp->flags = bo->flags;
    rsp->refcount = bo->refcount;
    return GGU_OK;
}

static inline int ggu_gem_close(struct ggu_context *ctx,
                                const struct ggu_bo_ops *bo_ops,
                                const struct ggu_gem_close_req *req)
{
    struct ggu_bo *bo;
    uint64_t iova, size, backing_id;
    int rc;

    if (!ctx || !ctx->active || !req || req->reserved != 0u)
        return GGU_ERR_INVAL;

    bo = ggu_ctx_find_bo(ctx, req->handle);
    if (!bo)
        return GGU_ERR_NOENT;

    iova = bo->iova;
    size = bo->size;
    backing_id = bo->backing_id;

    if (bo_ops && bo_ops->free_backing)
        bo_ops->free_backing(bo_ops->cookie, backing_id, iova, size);

    rc = ggu_va_free_range(&ctx->va, iova, size);
    ggu_zero_mem(bo, sizeof(*bo));
    if (ctx->active_bo_count > 0u)
        ctx->active_bo_count--;
    return rc;
}

/* Reclaims every active BO (including leaked handles) and syncobj on client close. */
static inline int ggu_ctx_teardown(struct ggu_context *ctx,
                                   const struct ggu_bo_ops *bo_ops,
                                   uint32_t *reclaimed_bos_out)
{
    uint32_t i, reclaimed = 0u;
    int first_err = GGU_OK;

    if (reclaimed_bos_out)
        *reclaimed_bos_out = 0u;
    if (!ctx || !ctx->active)
        return GGU_ERR_INVAL;

    for (i = 0u; i < GGU_MAX_BOS; ++i) {
        if (ctx->bos[i].active) {
            uint64_t iova = ctx->bos[i].iova;
            uint64_t size = ctx->bos[i].size;
            uint64_t backing_id = ctx->bos[i].backing_id;
            int rc;

            if (bo_ops && bo_ops->free_backing)
                bo_ops->free_backing(bo_ops->cookie, backing_id, iova, size);
            rc = ggu_va_free_range(&ctx->va, iova, size);
            if (rc != GGU_OK && first_err == GGU_OK)
                first_err = rc;
            ggu_zero_mem(&ctx->bos[i], sizeof(ctx->bos[i]));
            reclaimed++;
        }
    }

    for (i = 0u; i < GGU_MAX_SYNCOBJS; ++i)
        ggu_zero_mem(&ctx->syncobjs[i], sizeof(ctx->syncobjs[i]));

    ctx->active_bo_count = 0u;
    ctx->active_syncobj_count = 0u;
    ctx->active = 0u;
    if (reclaimed_bos_out)
        *reclaimed_bos_out = reclaimed;
    return first_err;
}

static inline int ggu_syncobj_import(struct ggu_context *ctx,
                                     const struct ggu_syncobj_ops *sops,
                                     const struct ggu_syncobj_import_req *req,
                                     struct ggu_syncobj_import_rsp *rsp)
{
    uint32_t slot = GGU_MAX_SYNCOBJS, handle, i;

    if (!ctx || !ctx->active || !req || !rsp)
        return GGU_ERR_INVAL;
    ggu_zero_mem(rsp, sizeof(*rsp));

    if ((req->flags & ~GGU_SYNCOBJ_VALID_FLAGS) != 0u)
        return GGU_ERR_INVAL;

    if (req->kind == GGU_SYNCOBJ_KIND_HW_FENCE_V1) {
        if (req->fence_abi != GGU_FENCE_IMPORT_ABI || req->provider_epoch == 0u)
            return GGU_ERR_PROVIDER;
        if (sops && sops->validate_hw_fence_epoch) {
            if (sops->validate_hw_fence_epoch(sops->cookie, req->provider_epoch,
                                              req->queue_index) != 1)
                return GGU_ERR_PROVIDER;
        }
    } else if (req->kind == GGU_SYNCOBJ_KIND_LOCAL_FENCE) {
        if (req->provider_epoch != 0u || req->queue_index != 0u)
            return GGU_ERR_INVAL;
    } else {
        return GGU_ERR_INVAL;
    }

    if (ctx->active_syncobj_count >= GGU_MAX_SYNCOBJS)
        return GGU_ERR_NOSPC;
    for (i = 0u; i < GGU_MAX_SYNCOBJS; ++i) {
        if (!ctx->syncobjs[i].active) {
            slot = i;
            break;
        }
    }
    if (slot >= GGU_MAX_SYNCOBJS)
        return GGU_ERR_NOSPC;

    handle = ggu_ctx_next_syncobj_handle(ctx);
    if (handle == 0u)
        return GGU_ERR_NOSPC;

    ctx->syncobjs[slot].provider_epoch = req->provider_epoch;
    ctx->syncobjs[slot].fence_seq64 = req->fence_seq64;
    ctx->syncobjs[slot].handle = handle;
    ctx->syncobjs[slot].kind = req->kind;
    ctx->syncobjs[slot].flags = req->flags;
    ctx->syncobjs[slot].queue_index = req->queue_index;
    ctx->syncobjs[slot].active = 1u;
    ctx->active_syncobj_count++;

    rsp->syncobj_handle = handle;
    rsp->kind = req->kind;
    rsp->fence_seq64 = req->fence_seq64;
    rsp->provider_epoch = req->provider_epoch;
    return GGU_OK;
}

static inline int ggu_get_param(const struct ggu_device_info *dev,
                                const struct ggu_ring_state *ring,
                                const struct ggu_ring_ops *ops,
                                const struct ggu_get_param_req *req,
                                struct ggu_get_param_rsp *rsp)
{
    uint64_t ts = 0u;
    if (!dev || !req || !rsp || req->reserved != 0u)
        return GGU_ERR_INVAL;
    ggu_zero_mem(rsp, sizeof(*rsp));
    rsp->param = req->param;
    rsp->abi_version = GGU_ABI_VERSION;
    ggu_copy_name16(rsp->rev_name, dev->rev_name);

    switch (req->param) {
    case GGU_PARAM_ABI_VERSION: rsp->value = GGU_ABI_VERSION; break;
    case GGU_PARAM_CHIP_ID:     rsp->value = dev->chip_id; break;
    case GGU_PARAM_GPU_ID:      rsp->value = dev->gpu_id; break;
    case GGU_PARAM_REV_ID:      rsp->value = dev->rev_id; break;
    case GGU_PARAM_GMEM_SIZE:   rsp->value = dev->gmem_size; break;
    case GGU_PARAM_GMEM_BASE:   rsp->value = dev->gmem_base; break;
    case GGU_PARAM_VA_START:    rsp->value = dev->va_start; break;
    case GGU_PARAM_VA_SIZE:     rsp->value = dev->va_size; break;
    case GGU_PARAM_MAX_FREQ_HZ: rsp->value = dev->max_freq_hz; break;
    case GGU_PARAM_RING_READY:  rsp->value = (ring && ring->ring_ready && !ring->hung) ? 1u : 0u; break;
    case GGU_PARAM_TIMESTAMP:
        if (ops && ops->read_timestamp) {
            if (ops->read_timestamp(ops->cookie, &ts) != 0)
                return GGU_ERR_IO;
            rsp->value = ts;
        } else {
            rsp->value = 0u;
        }
        break;
    case GGU_PARAM_FENCE_ABI:   rsp->value = dev->fence_abi; break;
    case GGU_PARAM_MAX_BOS:     rsp->value = GGU_MAX_BOS; break;
    case GGU_PARAM_MAX_IBS:     rsp->value = GGU_MAX_IBS_PER_SUBMIT; break;
    case GGU_PARAM_PAGE_SIZE:   rsp->value = dev->page_size; break;
    default:
        return GGU_ERR_INVAL;
    }
    return GGU_OK;
}

/* ============================================================================
 * 4. Ringbuffer Wrap-Around Submission & Fence Completion / Hang Tracker
 * ============================================================================ */

/* Unsigned wrap-around safe 32-bit and 64-bit fence comparisons (zero UB). */
static inline int ggu_fence32_reached(uint32_t completed, uint32_t target)
{
    return (GGU_CAST(uint32_t, completed - target) < 0x80000000u) ? 1 : 0;
}

static inline int ggu_fence64_reached(uint64_t completed, uint64_t target)
{
    return (GGU_CAST(uint64_t, completed - target) < UINT64_C(0x8000000000000000)) ? 1 : 0;
}

static inline int ggu_ring_init(struct ggu_ring_state *ring,
                                uint32_t *rb_words, uint32_t rb_dwords,
                                volatile uint32_t *fence32_cpu, uint64_t fence32_iova,
                                volatile uint64_t *fence64_cpu, uint64_t fence64_iova)
{
    if (!ring || !rb_words || rb_dwords < 128u || (rb_dwords & (rb_dwords - 1u)) != 0u ||
        !fence32_cpu || !fence64_cpu || (fence32_iova & 3u) != 0u || (fence64_iova & 7u) != 0u)
        return GGU_ERR_INVAL;

    ggu_zero_mem(ring, sizeof(*ring));
    ring->rb_words = rb_words;
    ring->rb_dwords = rb_dwords;
    ring->fence32_cpu = fence32_cpu;
    ring->fence32_iova = fence32_iova;
    ring->fence64_cpu = fence64_cpu;
    ring->fence64_iova = fence64_iova;
    ring->next_seq64 = 1u;
    ring->ring_ready = 1u;
    *fence32_cpu = 0u;
    *fence64_cpu = 0u;
    return GGU_OK;
}

static inline uint32_t ggu_ring_free_dwords(uint32_t rptr, uint32_t wptr, uint32_t rb_dwords)
{
    uint32_t mask = rb_dwords - 1u;
    return (rptr - wptr - 1u) & mask;
}

/* Pure packet builder: validates all IBs against ctx BOs and emits the complete
 * RB0 PM4 Type-7 packet sequence into a caller-provided staging buffer. */
static inline int ggu_submit_build_ring_packets(const struct ggu_context *ctx,
                                                const struct ggu_submit_ib_req *req,
                                                uint64_t fence32_iova,
                                                uint64_t fence64_iova,
                                                uint64_t fence_seq64,
                                                uint32_t *stage, uint32_t stage_cap,
                                                uint32_t *dwords_out)
{
    uint32_t pos = 0u, i;
    int rc;

    if (!ctx || !ctx->active || !req || !stage || !dwords_out)
        return GGU_ERR_INVAL;
    *dwords_out = 0u;

    if (req->nr_ibs == 0u || req->nr_ibs > GGU_MAX_IBS_PER_SUBMIT)
        return GGU_ERR_INVAL;
    if ((req->flags & ~GGU_SUBMIT_VALID_FLAGS) != 0u)
        return GGU_ERR_INVAL;
    if ((fence32_iova & 3u) != 0u || (fence64_iova & 7u) != 0u)
        return GGU_ERR_INVAL;

    if ((req->flags & GGU_SUBMIT_FLAG_FLUSH_CACHE) != 0u) {
        rc = ggu_pm4_emit_cache_invalidate(stage, stage_cap, &pos);
        if (rc != GGU_OK)
            return rc;
    }

    rc = ggu_pm4_emit_wait_for_me(stage, stage_cap, &pos);
    if (rc != GGU_OK)
        return rc;

    for (i = 0u; i < req->nr_ibs; ++i) {
        const struct ggu_ib_desc *ib = &req->ibs[i];
        const struct ggu_bo *bo;
        uint64_t byte_len, end_off, resolved_iova;

        if (ib->flags != 0u || ib->dwords == 0u || ib->dwords > GGU_MAX_IB_DWORDS ||
            (ib->offset_bytes & 3u) != 0u)
            return GGU_ERR_INVAL;

        bo = ggu_ctx_find_bo_const(ctx, ib->bo_handle);
        if (!bo)
            return GGU_ERR_NOENT;

        byte_len = GGU_CAST(uint64_t, ib->dwords) * 4u;
        if (GGU_CAST(uint64_t, ib->offset_bytes) > bo->size ||
            byte_len > bo->size - GGU_CAST(uint64_t, ib->offset_bytes))
            return GGU_ERR_OVERFLOW;

        end_off = GGU_CAST(uint64_t, ib->offset_bytes);
        resolved_iova = bo->iova + end_off;
        if (ib->iova != 0u && ib->iova != resolved_iova)
            return GGU_ERR_INVAL;

        rc = ggu_pm4_emit_indirect_buffer(stage, stage_cap, &pos, resolved_iova, ib->dwords);
        if (rc != GGU_OK)
            return rc;
    }

    /* Guarantee all IB work completes before signaling hardware fence */
    rc = ggu_pm4_emit_wait_for_idle(stage, stage_cap, &pos);
    if (rc != GGU_OK)
        return rc;

    if ((req->flags & GGU_SUBMIT_FLAG_FLUSH_CACHE) != 0u) {
        rc = ggu_pm4_emit_cache_flush_ts(stage, stage_cap, &pos, fence64_iova, fence_seq64);
        if (rc != GGU_OK)
            return rc;
    }

    rc = ggu_pm4_emit_mem_write32(stage, stage_cap, &pos, fence32_iova,
                                  GGU_CAST(uint32_t, fence_seq64 & 0xffffffffu));
    if (rc != GGU_OK)
        return rc;

    rc = ggu_pm4_emit_mem_write64(stage, stage_cap, &pos, fence64_iova, fence_seq64);
    if (rc != GGU_OK)
        return rc;

    rc = ggu_pm4_emit_wait_mem_writes(stage, stage_cap, &pos);
    if (rc != GGU_OK)
        return rc;

    *dwords_out = pos;
    return GGU_OK;
}

static inline int ggu_submit_ib(struct ggu_context *ctx,
                                struct ggu_ring_state *ring,
                                const struct ggu_ring_ops *ops,
                                const struct ggu_submit_ib_req *req,
                                struct ggu_submit_ib_rsp *rsp)
{
    uint32_t stage[GGU_SUBMIT_STAGE_DWORDS];
    uint32_t needed = 0u, free_dw, mask, new_wptr, i;
    struct ggu_syncobj *out_sync = GGU_NULL;
    uint64_t seq64;
    int rc;

    if (!ctx || !ctx->active || !ring || !ops || !req || !rsp ||
        !ops->read_rptr || !ops->write_wptr || !ops->cache_publish || !ops->barrier)
        return GGU_ERR_INVAL;
    ggu_zero_mem(rsp, sizeof(*rsp));

    if (!ring->ring_ready || !ring->rb_words)
        return GGU_ERR_NOT_READY;
    if (ring->hung)
        return GGU_ERR_FAULT;
    if (ops->check_fault && ops->check_fault(ops->cookie)) {
        ring->hung = 1u;
        ring->hang_count++;
        return GGU_ERR_FAULT;
    }

    /* Validate optional syncobj handles before building or mutating ring */
    if ((req->flags & GGU_SUBMIT_FLAG_IN_SYNCOBJ) != 0u) {
        if (!ggu_ctx_find_syncobj(ctx, req->in_syncobj))
            return GGU_ERR_NOENT;
    } else if (req->in_syncobj != 0u) {
        return GGU_ERR_INVAL;
    }

    if ((req->flags & GGU_SUBMIT_FLAG_OUT_SYNCOBJ) != 0u) {
        out_sync = ggu_ctx_find_syncobj(ctx, req->out_syncobj);
        if (!out_sync)
            return GGU_ERR_NOENT;
    } else if (req->out_syncobj != 0u) {
        return GGU_ERR_INVAL;
    }

    seq64 = ring->next_seq64;
    rc = ggu_submit_build_ring_packets(ctx, req, ring->fence32_iova, ring->fence64_iova,
                                       seq64, stage, GGU_SUBMIT_STAGE_DWORDS, &needed);
    if (rc != GGU_OK)
        return rc;

    /* Check RB0 free space; refresh hardware RPTR once if cached space looks tight */
    free_dw = ggu_ring_free_dwords(ring->rptr_cached, ring->wptr, ring->rb_dwords);
    if (free_dw < needed) {
        uint32_t hw_rptr = 0u;
        if (ops->read_rptr(ops->cookie, &hw_rptr) != 0)
            return GGU_ERR_IO;
        ring->rptr_cached = hw_rptr & (ring->rb_dwords - 1u);
        free_dw = ggu_ring_free_dwords(ring->rptr_cached, ring->wptr, ring->rb_dwords);
        if (free_dw < needed)
            return GGU_ERR_NOSPC;
    }

    /* Wrap-around copy into circular RB0 */
    mask = ring->rb_dwords - 1u;
    new_wptr = ring->wptr;
    for (i = 0u; i < needed; ++i) {
        ring->rb_words[new_wptr] = stage[i];
        new_wptr = (new_wptr + 1u) & mask;
    }

    if (!ops->cache_publish(ops->cookie, ring->rb_words,
                            GGU_CAST(size_t, ring->rb_dwords) * 4u) ||
        ops->barrier(ops->cookie) != 0 ||
        ops->write_wptr(ops->cookie, new_wptr) != 0 ||
        ops->barrier(ops->cookie) != 0)
        return GGU_ERR_IO;

    ring->wptr = new_wptr;
    ring->next_seq64++;
    if (ring->next_seq64 == 0u)
        ring->next_seq64 = 1u;
    ring->total_submits++;
    ctx->last_submitted_fence = seq64;

    if (out_sync) {
        out_sync->fence_seq64 = seq64;
        out_sync->flags &= ~GGU_SYNCOBJ_FLAG_SIGNALED;
    }

    rsp->fence_seq64 = seq64;
    rsp->fence_seq32 = GGU_CAST(uint32_t, seq64 & 0xffffffffu);
    rsp->wptr_after = new_wptr;
    rsp->ring_dwords = needed;
    return GGU_OK;
}

static inline int ggu_wait_fence(struct ggu_ring_state *ring,
                                 const struct ggu_ring_ops *ops,
                                 const struct ggu_wait_fence_req *req,
                                 struct ggu_wait_fence_rsp *rsp)
{
    uint32_t max_iters = 1u, elapsed_us = 0u, start_rptr = 0u, cur_rptr = 0u, iter;
    int use_seq32, nonblock, have_start_rptr = 0;

    if (!ring || !ops || !req || !rsp || !ops->barrier || !ops->delay_us)
        return GGU_ERR_INVAL;
    ggu_zero_mem(rsp, sizeof(*rsp));

    if ((req->flags & ~GGU_WAIT_VALID_FLAGS) != 0u)
        return GGU_ERR_INVAL;
    if (!ring->ring_ready || !ring->fence32_cpu || !ring->fence64_cpu)
        return GGU_ERR_NOT_READY;

    use_seq32 = (req->flags & GGU_WAIT_FLAG_USE_SEQ32) != 0u ? 1 : 0;
    nonblock = (req->flags & GGU_WAIT_FLAG_NONBLOCK) != 0u ? 1 : 0;

    if (!nonblock && req->timeout_ns > 0u) {
        uint64_t step_ns = GGU_CAST(uint64_t, GGU_WAIT_STEP_US) * 1000u;
        uint64_t max_ns = GGU_CAST(uint64_t, GGU_WAIT_MAX_ITERS) * step_ns;
        uint64_t steps;
        if (req->timeout_ns >= max_ns)
            steps = GGU_WAIT_MAX_ITERS;
        else
            steps = (req->timeout_ns + step_ns - 1u) / step_ns;
        max_iters = GGU_CAST(uint32_t, steps) + 1u;
    }

    if (ops->read_rptr && ops->read_rptr(ops->cookie, &start_rptr) == 0) {
        start_rptr &= (ring->rb_dwords - 1u);
        have_start_rptr = 1;
    }

    for (iter = 0u; iter < max_iters; ++iter) {
        uint32_t done32;
        uint64_t done64;
        int reached;

        if (ring->hung || (ops->check_fault && ops->check_fault(ops->cookie))) {
            ring->hung = 1u;
            ring->hang_count++;
            rsp->hung = 1u;
            rsp->elapsed_us = elapsed_us;
            return GGU_ERR_FAULT;
        }

        if (ops->barrier(ops->cookie) != 0)
            return GGU_ERR_IO;

        done32 = *ring->fence32_cpu;
        done64 = *ring->fence64_cpu;
        rsp->completed_seq32 = done32;
        rsp->completed_seq64 = done64;
        ring->last_completed_seq64 = done64;

        reached = use_seq32 ? ggu_fence32_reached(done32, req->fence_seq32)
                            : ggu_fence64_reached(done64, req->fence_seq64);
        if (reached) {
            rsp->signaled = 1u;
            rsp->elapsed_us = elapsed_us;
            return GGU_OK;
        }

        if (iter + 1u < max_iters) {
            if (ops->delay_us(ops->cookie, GGU_WAIT_STEP_US) != 0)
                return GGU_ERR_IO;
            elapsed_us += GGU_WAIT_STEP_US;
        }
    }

    /* Detect potential GPU hang when a long wait sees zero RPTR forward motion */
    if (!nonblock && req->timeout_ns >= GGU_HANG_THRESHOLD_NS &&
        have_start_rptr && ops->read_rptr &&
        ops->read_rptr(ops->cookie, &cur_rptr) == 0) {
        cur_rptr &= (ring->rb_dwords - 1u);
        if (cur_rptr == start_rptr && cur_rptr != ring->wptr) {
            ring->hung = 1u;
            ring->hang_count++;
            rsp->hung = 1u;
        }
    }

    rsp->elapsed_us = elapsed_us;
    return GGU_ERR_TIMEOUT;
}

#endif
