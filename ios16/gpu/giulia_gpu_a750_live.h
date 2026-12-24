/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Pure freestanding C11/C++14 Milestone G5B Adreno 750v2 persistent live CB0
 * SMMU 4 KiB LPAE dynamic user-BO page-table mapper + live RB0 ring bridge.
 *
 * Precondition: `gpu.a750.online` has completed G3-LIVE + G4 (`keep_online=1`)
 * with a 32-page (128 KiB) pre-linked 32-bit LPAE CB0 table pool:
 *   - Page 0:     L1 root (L1[1] -> Page 1, covering 0x40000000..0x7fffffff)
 *   - Page 1:     L2 directory (L2[0..29] -> Pages 2..31, 60 MiB aperture)
 *   - Page 2:     L3[0] (0x40000000..0x400fffff kernel SQE/AQE/RB0/fence/pwrup;
 *                        0x40100000..0x401fffff first 1 MiB of user BO VA space)
 *   - Pages 3..31: L3[1..29] (0x40200000..0x43bfffff remaining 58 MiB user VA)
 *
 * Zero kernel/libc headers, zero floating point (FP_ARITH == 0), zero heap
 * allocation, safe under Clang -Weverything -Werror -Wshorten-64-to-32 and
 * AArch64 freestanding -mgeneral-regs-only.
 */
#ifndef GIULIA_GPU_A750_LIVE_H
#define GIULIA_GPU_A750_LIVE_H

#include <stdint.h>
#include <stddef.h>
#include "giulia_gpu_a750_ring.h"
#include "giulia_gpu_uabi.h"
#include "giulia_gpu_submit.h"

/* 32-bit CB0 LPAE live user-BO aperture constants (macros for C11 -Wpedantic) */
#define GG_A750_LIVE_TABLE_PAGES   32u
#define GG_A750_LIVE_TABLE_BYTES   0x00020000u /* 128 KiB: L1 + L2 + 30 L3 pages */
#define GG_A750_LIVE_L3_COUNT      30u         /* 30 * 2 MiB = 60 MiB (0x40000000..0x43bfffff) */
#define GG_A750_LIVE_BASE_IOVA     UINT64_C(0x40000000)
#define GG_A750_LIVE_VA_START      UINT64_C(0x40100000) /* User BO aperture start (>= 0x40100000) */
#define GG_A750_LIVE_VA_SIZE       UINT64_C(0x03b00000) /* 59 MiB, 16 KiB-aligned */
#define GG_A750_LIVE_VA_END        (GG_A750_LIVE_VA_START + GG_A750_LIVE_VA_SIZE)
#define GG_A750_LIVE_PA_MASK       UINT64_C(0x0000fffffffff000)
#define GG_A750_LIVE_PAGE_BYTES    4096u
#define GG_A750_LIVE_CB0_TLBIASID  0x0610u
#define GG_A750_LIVE_CB0_TLBSYNC   0x07f0u
#define GG_A750_LIVE_CB0_TLBSTATUS 0x07f4u

struct gg_a750_live_cb0 {
    uint64_t *table_cpu;
    uint64_t  table_pa;
    uint32_t  table_bytes;
    uint32_t  asid;
    uint32_t  l3_count;
    uint32_t  mapped_bos;
    uint32_t  mapped_pages;
    uint32_t  tlb_flushes;
};

struct gg_a750_live_ring_bridge {
    const struct gg_a750_ring_ops *ring_ops;
    struct gg_a750_ring_result    *last_ao;
    void                          *ts_cookie;
    int (*read_timestamp)(void *cookie, uint64_t *ts_out);
};

/* Build an ARMv8 LPAE 4 KiB leaf descriptor matching ArmSmmu4K.c bit-for-bit:
 *   bits [1:0]  = 3 (page descriptor)
 *   bit  [2]    = AttrIndx (0 -> MAIR[0]=0x44 Normal-NC; 1 -> MAIR[1]=0xff WB/WA)
 *   bit  [6]    = AP[1]=1 (EL0+EL1 accessible for both priv & unpriv GPU/IB1)
 *   bit  [7]    = AP[2] (1 = RO when GGU_BO_GPU_READONLY; 0 = RW)
 *   bits [9:8]  = SH=2 (Outer Shareable)
 *   bit  [10]   = AF=1
 *   bit  [11]   = nG=1 (ASID-tagged)
 *   bits [54:53]= UXN|PXN=3 unless GGU_BO_GPU_EXEC is set. */
static inline uint64_t gg_a750_live_cb0_make_pte(uint64_t pa_4k, uint32_t uabi_flags)
{
    uint64_t attr = (UINT64_C(1) << 11) |
                    (UINT64_C(1) << 10) |
                    (UINT64_C(2) << 8)  |
                    (UINT64_C(1) << 6)  |
                    UINT64_C(3);
    if ((uabi_flags & GGU_BO_CACHED) != 0u)
        attr |= (UINT64_C(1) << 2);
    if ((uabi_flags & GGU_BO_GPU_READONLY) != 0u)
        attr |= (UINT64_C(1) << 7);
    if ((uabi_flags & GGU_BO_GPU_EXEC) == 0u)
        attr |= (UINT64_C(3) << 53);
    return (pa_4k & GG_A750_LIVE_PA_MASK) | attr;
}

static inline int gg_a750_live_cb0_init(struct gg_a750_live_cb0 *cb0,
                                        uint64_t *table_cpu, uint64_t table_pa,
                                        uint32_t table_bytes, uint32_t asid)
{
    uint64_t l1_expect, l2_0_expect;
    uint32_t k;

    if (!cb0 || !table_cpu || !gg_a750_pa_valid(table_pa) ||
        table_bytes < GG_A750_LIVE_TABLE_BYTES || (table_bytes & 4095u) != 0u)
        return GGU_ERR_INVAL;

    l1_expect = (table_pa + UINT64_C(4096)) | UINT64_C(3);
    l2_0_expect = (table_pa + UINT64_C(8192)) | UINT64_C(3);
    if (table_cpu[1u] != l1_expect || table_cpu[512u] != l2_0_expect)
        return GGU_ERR_FAULT;

    for (k = 1u; k < GG_A750_LIVE_L3_COUNT; ++k) {
        uint64_t expect = (table_pa + (UINT64_C(2) + GGU_CAST(uint64_t, k)) * UINT64_C(4096)) |
                          UINT64_C(3);
        if (table_cpu[512u + k] != expect)
            return GGU_ERR_FAULT;
    }

    ggu_zero_mem(cb0, sizeof(*cb0));
    cb0->table_cpu = table_cpu;
    cb0->table_pa = table_pa;
    cb0->table_bytes = table_bytes;
    cb0->asid = asid;
    cb0->l3_count = GG_A750_LIVE_L3_COUNT;
    return GGU_OK;
}

/* Flush QSMMU-500 CB0 TLB entries for our ASID and wait for TLBSYNC completion. */
static inline int gg_a750_live_cb0_tlbi_asid(const struct gg_a750_ring_ops *ops,
                                             uint32_t asid)
{
    uint32_t cb = GGU_CAST(uint32_t, GG_A750_SMMU_CB_BASE) +
                  GGU_CAST(uint32_t, GG_A750_SMMU_GPU_BANK) *
                  GGU_CAST(uint32_t, GG_A750_SMMU_CB_STRIDE);
    uint32_t status = 0u;

    if (!ops || !ops->write32 || !ops->read32 || !ops->barrier || !ops->delay_us)
        return GGU_ERR_INVAL;

    if (ops->write32(ops->cookie, GG_A750_RING_WIN_SMMU,
                     cb + GG_A750_LIVE_CB0_TLBIASID, asid & 0xffffu) != 0 ||
        ops->write32(ops->cookie, GG_A750_RING_WIN_SMMU,
                     cb + GG_A750_LIVE_CB0_TLBSYNC, 0xffffffffu) != 0 ||
        ops->barrier(ops->cookie) != 0)
        return GGU_ERR_IO;

    if (gg_a750_ring_poll32(ops, GG_A750_RING_WIN_SMMU,
                            cb + GG_A750_LIVE_CB0_TLBSTATUS, 1u, 0u,
                            GG_A750_RING_POLL_TLB_ITERS, 10u, &status) != GG_A750_RING_OK)
        return GGU_ERR_TIMEOUT;

    return GGU_OK;
}

static inline uint64_t *gg_a750_live_cb0_pte_ptr(const struct gg_a750_live_cb0 *cb0,
                                                 uint64_t iova_4k)
{
    uint64_t rel = iova_4k - GG_A750_LIVE_BASE_IOVA;
    uint32_t l2_idx = GGU_CAST(uint32_t, rel >> 21);
    uint32_t l3_idx = GGU_CAST(uint32_t, (iova_4k >> 12) & 511u);
    uint32_t page_idx = 2u + l2_idx;
    if (l2_idx >= cb0->l3_count)
        return GGU_NULL;
    return cb0->table_cpu + GGU_CAST(size_t, page_idx) * 512u + GGU_CAST(size_t, l3_idx);
}

static inline int gg_a750_live_cb0_va_range_valid(const struct gg_a750_live_cb0 *cb0,
                                                  uint64_t iova, uint64_t bytes)
{
    if (!cb0 || !cb0->table_cpu || bytes == 0u ||
        (iova & 4095u) != 0u || (bytes & 4095u) != 0u)
        return 0;
    if (iova < GG_A750_LIVE_VA_START || iova >= GG_A750_LIVE_VA_END)
        return 0;
    if (bytes > GG_A750_LIVE_VA_END - iova)
        return 0;
    return 1;
}

/* Map a page-array (scatter-gather safe) into live CB0 L3 tables, publish L3
 * pages to RAM, and flush CB0 TLB by ASID. Fails closed on any collision or
 * invalid PA with zero partial PTEs left behind. */
static inline int gg_a750_live_cb0_map_pages(const struct gg_a750_ring_ops *ops,
                                             struct gg_a750_live_cb0 *cb0,
                                             uint64_t iova,
                                             const uint64_t *page_pas,
                                             uint32_t page_count,
                                             uint32_t uabi_flags)
{
    uint64_t bytes = GGU_CAST(uint64_t, page_count) * UINT64_C(4096);
    uint32_t i, first_l2, last_l2;
    size_t pub_off, pub_len;
    int rc;

    if (!ops || !ops->cache_publish || !ops->barrier || !page_pas || page_count == 0u)
        return GGU_ERR_INVAL;
    if ((uabi_flags & ~GGU_BO_VALID_FLAGS) != 0u)
        return GGU_ERR_INVAL;
    if (!gg_a750_live_cb0_va_range_valid(cb0, iova, bytes))
        return GGU_ERR_OVERFLOW;

    /* Pass 1: validate every PA and verify zero PTE overlap before mutating */
    for (i = 0u; i < page_count; ++i) {
        uint64_t va = iova + GGU_CAST(uint64_t, i) * UINT64_C(4096);
        uint64_t *pte = gg_a750_live_cb0_pte_ptr(cb0, va);
        if (!gg_a750_pa_valid(page_pas[i]) || !pte)
            return GGU_ERR_INVAL;
        if (*pte != 0u)
            return GGU_ERR_BUSY;
    }

    /* Pass 2: install 4 KiB leaf PTEs */
    for (i = 0u; i < page_count; ++i) {
        uint64_t va = iova + GGU_CAST(uint64_t, i) * UINT64_C(4096);
        uint64_t *pte = gg_a750_live_cb0_pte_ptr(cb0, va);
        *pte = gg_a750_live_cb0_make_pte(page_pas[i], uabi_flags);
    }

    first_l2 = GGU_CAST(uint32_t, (iova - GG_A750_LIVE_BASE_IOVA) >> 21);
    last_l2 = GGU_CAST(uint32_t, ((iova + bytes - 1u) - GG_A750_LIVE_BASE_IOVA) >> 21);
    pub_off = GGU_CAST(size_t, 2u + first_l2) * 4096u;
    pub_len = GGU_CAST(size_t, last_l2 - first_l2 + 1u) * 4096u;

    if (!ops->cache_publish(ops->cookie,
                            GGU_PTR_CAST(const uint8_t *, cb0->table_cpu) + pub_off,
                            pub_len) ||
        ops->barrier(ops->cookie) != 0) {
        rc = GGU_ERR_IO;
        goto rollback;
    }

    rc = gg_a750_live_cb0_tlbi_asid(ops, cb0->asid);
    if (rc != GGU_OK)
        goto rollback;

    cb0->mapped_bos++;
    cb0->mapped_pages += page_count;
    cb0->tlb_flushes++;
    return GGU_OK;

rollback:
    for (i = 0u; i < page_count; ++i) {
        uint64_t va = iova + GGU_CAST(uint64_t, i) * UINT64_C(4096);
        uint64_t *pte = gg_a750_live_cb0_pte_ptr(cb0, va);
        if (pte)
            *pte = 0u;
    }
    (void)ops->cache_publish(ops->cookie,
                             GGU_PTR_CAST(const uint8_t *, cb0->table_cpu) + pub_off,
                             pub_len);
    (void)ops->barrier(ops->cookie);
    return rc;
}

/* Convenience wrapper for physically contiguous BOs (zero dynamic allocation). */
static inline int gg_a750_live_cb0_map_contig(const struct gg_a750_ring_ops *ops,
                                              struct gg_a750_live_cb0 *cb0,
                                              uint64_t iova, uint64_t base_pa,
                                              uint64_t bytes, uint32_t uabi_flags)
{
    uint32_t page_count, i, first_l2, last_l2;
    size_t pub_off, pub_len;
    int rc;

    if (!ops || !ops->cache_publish || !ops->barrier)
        return GGU_ERR_INVAL;
    if ((uabi_flags & ~GGU_BO_VALID_FLAGS) != 0u)
        return GGU_ERR_INVAL;
    if (!gg_a750_live_cb0_va_range_valid(cb0, iova, bytes))
        return GGU_ERR_OVERFLOW;
    if (!gg_a750_pa_valid(base_pa) || bytes > (UINT64_C(1) << 36) - base_pa)
        return GGU_ERR_INVAL;

    page_count = GGU_CAST(uint32_t, bytes >> 12);
    for (i = 0u; i < page_count; ++i) {
        uint64_t va = iova + GGU_CAST(uint64_t, i) * UINT64_C(4096);
        uint64_t *pte = gg_a750_live_cb0_pte_ptr(cb0, va);
        if (!pte)
            return GGU_ERR_INVAL;
        if (*pte != 0u)
            return GGU_ERR_BUSY;
    }

    for (i = 0u; i < page_count; ++i) {
        uint64_t va = iova + GGU_CAST(uint64_t, i) * UINT64_C(4096);
        uint64_t pa = base_pa + GGU_CAST(uint64_t, i) * UINT64_C(4096);
        uint64_t *pte = gg_a750_live_cb0_pte_ptr(cb0, va);
        *pte = gg_a750_live_cb0_make_pte(pa, uabi_flags);
    }

    first_l2 = GGU_CAST(uint32_t, (iova - GG_A750_LIVE_BASE_IOVA) >> 21);
    last_l2 = GGU_CAST(uint32_t, ((iova + bytes - 1u) - GG_A750_LIVE_BASE_IOVA) >> 21);
    pub_off = GGU_CAST(size_t, 2u + first_l2) * 4096u;
    pub_len = GGU_CAST(size_t, last_l2 - first_l2 + 1u) * 4096u;

    if (!ops->cache_publish(ops->cookie,
                            GGU_PTR_CAST(const uint8_t *, cb0->table_cpu) + pub_off,
                            pub_len) ||
        ops->barrier(ops->cookie) != 0) {
        rc = GGU_ERR_IO;
        goto rollback;
    }

    rc = gg_a750_live_cb0_tlbi_asid(ops, cb0->asid);
    if (rc != GGU_OK)
        goto rollback;

    cb0->mapped_bos++;
    cb0->mapped_pages += page_count;
    cb0->tlb_flushes++;
    return GGU_OK;

rollback:
    for (i = 0u; i < page_count; ++i) {
        uint64_t va = iova + GGU_CAST(uint64_t, i) * UINT64_C(4096);
        uint64_t *pte = gg_a750_live_cb0_pte_ptr(cb0, va);
        if (pte)
            *pte = 0u;
    }
    (void)ops->cache_publish(ops->cookie,
                             GGU_PTR_CAST(const uint8_t *, cb0->table_cpu) + pub_off,
                             pub_len);
    (void)ops->barrier(ops->cookie);
    return rc;
}

/* Unmap [iova, iova + bytes) from live CB0 L3 tables, publish, and flush TLB. */
static inline int gg_a750_live_cb0_unmap(const struct gg_a750_ring_ops *ops,
                                         struct gg_a750_live_cb0 *cb0,
                                         uint64_t iova, uint64_t bytes)
{
    uint32_t page_count, i, cleared = 0u, first_l2, last_l2;
    size_t pub_off, pub_len;
    int rc;

    if (!ops || !ops->cache_publish || !ops->barrier)
        return GGU_ERR_INVAL;
    if (!gg_a750_live_cb0_va_range_valid(cb0, iova, bytes))
        return GGU_ERR_INVAL;

    page_count = GGU_CAST(uint32_t, bytes >> 12);
    for (i = 0u; i < page_count; ++i) {
        uint64_t va = iova + GGU_CAST(uint64_t, i) * UINT64_C(4096);
        uint64_t *pte = gg_a750_live_cb0_pte_ptr(cb0, va);
        if (pte && *pte != 0u) {
            *pte = 0u;
            cleared++;
        }
    }

    first_l2 = GGU_CAST(uint32_t, (iova - GG_A750_LIVE_BASE_IOVA) >> 21);
    last_l2 = GGU_CAST(uint32_t, ((iova + bytes - 1u) - GG_A750_LIVE_BASE_IOVA) >> 21);
    pub_off = GGU_CAST(size_t, 2u + first_l2) * 4096u;
    pub_len = GGU_CAST(size_t, last_l2 - first_l2 + 1u) * 4096u;

    if (!ops->cache_publish(ops->cookie,
                            GGU_PTR_CAST(const uint8_t *, cb0->table_cpu) + pub_off,
                            pub_len) ||
        ops->barrier(ops->cookie) != 0)
        return GGU_ERR_IO;

    rc = gg_a750_live_cb0_tlbi_asid(ops, cb0->asid);
    if (cb0->mapped_pages >= cleared)
        cb0->mapped_pages -= cleared;
    else
        cb0->mapped_pages = 0u;
    if (cleared > 0u && cb0->mapped_bos > 0u)
        cb0->mapped_bos--;
    if (rc == GGU_OK)
        cb0->tlb_flushes++;
    return rc;
}

/* ---- Live RB0 hardware ggu_ring_ops bridge (AO-safe, zero unguarded GX) ---- */
static inline int gg_a750_live_read_rptr(void *cookie, uint32_t *rptr_out)
{
    struct gg_a750_live_ring_bridge *b = GGU_CAST(struct gg_a750_live_ring_bridge *, cookie);
    if (!b || !b->ring_ops || !b->last_ao || !rptr_out)
        return 1;
    if (gg_a750_ring_capture_ao(b->ring_ops, b->last_ao) != 0 ||
        !gg_a750_ring_gx_safe(b->last_ao))
        return 1;
    return gg_a750_ring_gpu_rd(b->ring_ops, GG_A750_W_CP_RB_RPTR, rptr_out);
}

static inline int gg_a750_live_write_wptr(void *cookie, uint32_t wptr)
{
    struct gg_a750_live_ring_bridge *b = GGU_CAST(struct gg_a750_live_ring_bridge *, cookie);
    if (!b || !b->ring_ops || !b->last_ao)
        return 1;
    if (gg_a750_ring_capture_ao(b->ring_ops, b->last_ao) != 0 ||
        !gg_a750_ring_gx_safe(b->last_ao))
        return 1;
    return gg_a750_ring_gpu_wr(b->ring_ops, GG_A750_W_CP_RB_WPTR, wptr);
}

static inline int gg_a750_live_cache_publish(void *cookie, const void *ptr, size_t bytes)
{
    struct gg_a750_live_ring_bridge *b = GGU_CAST(struct gg_a750_live_ring_bridge *, cookie);
    return (b && b->ring_ops && b->ring_ops->cache_publish)
           ? b->ring_ops->cache_publish(b->ring_ops->cookie, ptr, bytes) : 0;
}

static inline int gg_a750_live_barrier(void *cookie)
{
    struct gg_a750_live_ring_bridge *b = GGU_CAST(struct gg_a750_live_ring_bridge *, cookie);
    return (b && b->ring_ops && b->ring_ops->barrier)
           ? b->ring_ops->barrier(b->ring_ops->cookie) : 1;
}

static inline int gg_a750_live_delay_us(void *cookie, unsigned us)
{
    struct gg_a750_live_ring_bridge *b = GGU_CAST(struct gg_a750_live_ring_bridge *, cookie);
    return (b && b->ring_ops && b->ring_ops->delay_us)
           ? b->ring_ops->delay_us(b->ring_ops->cookie, us) : 1;
}

/* AO-only fault check (ZERO GX MMIO reads). */
static inline int gg_a750_live_check_fault(void *cookie)
{
    struct gg_a750_live_ring_bridge *b = GGU_CAST(struct gg_a750_live_ring_bridge *, cookie);
    if (!b || !b->ring_ops || !b->last_ao)
        return 1;
    return gg_a750_ring_capture_ao(b->ring_ops, b->last_ao) ? 1 : 0;
}

/* Glitch-free 64-bit snapshot of the 19.2 MHz Adreno 750v2 ALWAYS_ON_COUNTER
 * (GMU CX/AO words 0x1f880/0x1f881 — exact mirror of CP_ALWAYS_ON_COUNTER with
 * ZERO GX MMIO reads). Uses a bounded hi-lo-hi rollover loop and rejects
 * dead-bus 0xffffffffffffffff. */
static inline int gg_a750_live_read_aon64(const struct gg_a750_ring_ops *ops,
                                          uint64_t *ts_out)
{
    uint32_t hi1 = 0u, lo = 0u, hi2 = 0u;
    unsigned tries;

    if (!ops || !ops->read32 || !ts_out)
        return 1;
    for (tries = 0u; tries < 4u; ++tries) {
        if (gg_a750_ring_gmu_rd(ops, GG_A750_W_GMU_ALWAYS_ON_COUNTER_H, &hi1) != 0 ||
            gg_a750_ring_gmu_rd(ops, GG_A750_W_GMU_ALWAYS_ON_COUNTER_L, &lo) != 0 ||
            gg_a750_ring_gmu_rd(ops, GG_A750_W_GMU_ALWAYS_ON_COUNTER_H, &hi2) != 0)
            return 1;
        if (hi1 == hi2) {
            if (hi1 == 0xffffffffu && lo == 0xffffffffu)
                return 1;
            *ts_out = (GGU_CAST(uint64_t, hi1) << 32) | GGU_CAST(uint64_t, lo);
            return 0;
        }
    }
    return 1;
}

static inline int gg_a750_live_read_timestamp(void *cookie, uint64_t *ts_out)
{
    struct gg_a750_live_ring_bridge *b = GGU_CAST(struct gg_a750_live_ring_bridge *, cookie);
    if (!ts_out)
        return 1;
    if (b && b->read_timestamp)
        return b->read_timestamp(b->ts_cookie, ts_out);
    if (b && b->ring_ops)
        return gg_a750_live_read_aon64(b->ring_ops, ts_out);
    *ts_out = 0u;
    return 0;
}

static inline void gg_a750_live_fill_ring_ops(struct ggu_ring_ops *out,
                                              struct gg_a750_live_ring_bridge *bridge)
{
    if (!out)
        return;
    ggu_zero_mem(out, sizeof(*out));
    out->cookie = bridge;
    out->read_rptr = gg_a750_live_read_rptr;
    out->write_wptr = gg_a750_live_write_wptr;
    out->cache_publish = gg_a750_live_cache_publish;
    out->barrier = gg_a750_live_barrier;
    out->delay_us = gg_a750_live_delay_us;
    out->check_fault = gg_a750_live_check_fault;
    out->read_timestamp = gg_a750_live_read_timestamp;
}

#endif
