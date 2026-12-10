/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SM8650 (giulia / OnePlus Ace 5) apps_smmu@0x15000000 Stage-1 4 KiB SMMU
 * mapper for Hexagon ADSP AudioReach shared-memory PCM DMA buffers.
 *
 * Verified hardware & upstream provenance:
 *   - OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8650 @ 453d8875:
 *       vendor/qcom/proprietary/audio-devicetree/pineapple-audio.dtsi:51-59:
 *         msm_audio_ion: iommus = <&apps_smmu 0x1001 0x0080>, <&apps_smmu 0x1061 0x0>;
 *         qcom,iommu-dma-addr-pool = <0x10000000 0x10000000>;
 *         qcom,smmu-sid-mask = /bits/ 64 <0xf>; dma-coherent;
 *       vendor/qcom/opensource/audio-kernel/dsp/msm_audio_ion.c:287-290,997-1006:
 *         smmu_sid = (0x1001 & 0xf) = 1; dsp_addr = (1ULL << 32) | iova;
 *   - Live Ace 5 apps_smmu@0x15000000 hardware observation (wave9f-wifi7-42field-live.log):
 *       IDR0=0x4c017e6b (107 SMRs), IDR1=0x60000047 (71 CBs, 4 KiB pages),
 *       IDR2=0x5111 (36-bit PA/VA), CB stride=0x1000 @ +0x80000,
 *       CBAR=0x1f300, CBA2R=1, TCR2=0x38011, TCR=0x803520, SCTLR=0x1127.
 *
 * Pure freestanding C11/C++14, zero floating point, zero heap allocation,
 * zero global SMMU mutations. Caller owns apps_smmu MMIO, broker leases,
 * and contiguous 4 KiB-aligned DMA & 16 KiB page-table pools.
 */
#ifndef GIULIA_AUDIO_SMMU_H
#define GIULIA_AUDIO_SMMU_H

#include <stddef.h>
#include <stdint.h>

#define GASM_SMMU_PHYS          UINT64_C(0x15000000)
#define GASM_SMMU_BYTES         0x100000u

#define GASM_IDR0_EXPECTED      0x4c017e6bu
#define GASM_IDR1_EXPECTED      0x60000047u
#define GASM_IDR2_EXPECTED      0x00005111u

#define GASM_NUM_SMR            107u
#define GASM_NUM_CB             71u
#define GASM_CB_MIN             8u   /* Preserve firmware low-numbered CBs 0..7 */
#define GASM_CB_MAX             69u  /* Preserve XNU UFS CB70; dynamically avoids WiFi CB69 */
#define GASM_STREAM_COUNT       2u

/* Ace 5 (pineapple-audio.dtsi) ADSP msm_audio_ion streams on apps_smmu@0x15000000 */
#define GASM_AUDIO_SID0         0x1001u
#define GASM_AUDIO_MASK0        0x0080u /* Matches 0x1001 and 0x1081 */
#define GASM_AUDIO_SMR0         (0x80000000u | (GASM_AUDIO_MASK0 << 16) | GASM_AUDIO_SID0)
#define GASM_AUDIO_SID1         0x1061u
#define GASM_AUDIO_MASK1        0x0000u /* Exact match 0x1061 */
#define GASM_AUDIO_SMR1         (0x80000000u | GASM_AUDIO_SID1)

#define GASM_IOVA_BASE          UINT64_C(0x10000000)
#define GASM_IOVA_LIMIT         UINT64_C(0x20000000)
#define GASM_PA_LIMIT           (UINT64_C(1) << 36)
#define GASM_DSP_SID_BITS       (((uint64_t)(GASM_AUDIO_SID0 & 0xfu)) << 32)
#define GASM_PAGE_BYTES         0x1000u
#define GASM_TABLE_BYTES        0x4000u /* L1 (+0x0), L2 (+0x1000), L3 (+0x2000), spare */
#define GASM_ASID_BASE          0x4800u /* Disjoint from WiFi 0x4700 */

#define GASM_CBAR_S1_BYPASS_S2  0x0001f300u
#define GASM_CBA2R_AARCH64      0x00000001u
#define GASM_TCR2_36B_AS16      0x00038011u
#define GASM_TCR_32B_4K_WBWA    0x00803520u
#define GASM_MAIR0_NC0_WB1      0x0000ff44u /* AttrIndx 0 = 0x44 Normal NC, 1 = 0xff WBWA */
#define GASM_SCTLR_ACTIVE       0x00001127u
#define GASM_S2CR_TRANS_BASE    0x02000000u
#define GASM_S2CR_FAULT         0x00020000u
#define GASM_FSR_FAULT_MASK     0xc00001feu

enum gasm_error {
    GASM_OK = 0,
    GASM_E_ARG = -1,
    GASM_E_GEOMETRY = -2,
    GASM_E_SHARED_STREAM = -3,
    GASM_E_NO_STREAM = -4,
    GASM_E_NO_CONTEXT = -5,
    GASM_E_BUSY = -6,
    GASM_E_TLB_TIMEOUT = -7,
    GASM_E_WRITE_FAILED = -8,
    GASM_E_RESTORE_FAILED = -9
};

struct gasm_io {
    void *cookie;
    uint32_t (*read32)(void *cookie, uint32_t offset);
    void (*write32)(void *cookie, uint32_t offset, uint32_t val);
    void (*delay_us)(void *cookie, uint32_t us);
    void (*clean)(void *cookie, void *va, size_t bytes);
};

struct gasm_state {
    uint64_t table_pa;
    uint64_t dma_pa;
    uint64_t iova;
    uint64_t dsp_addr;
    uint64_t mapped_bytes;
    uint32_t cb;
    uint32_t asid;
    uint32_t slots[GASM_STREAM_COUNT];
    uint32_t old_smr[GASM_STREAM_COUNT];
    uint32_t old_s2cr[GASM_STREAM_COUNT];
    uint32_t old_cbar;
    uint32_t old_cba2r;
    uint32_t check_offset;
    uint32_t check_actual;
    uint32_t check_expected;
    int32_t last_error;
    uint8_t changed;
    uint8_t active;
    uint8_t quarantined;
    uint8_t _pad;
    uint32_t _tail_pad;
};

static inline void gasm_zero(void *ptr, size_t bytes)
{
    uint8_t *p = (uint8_t *)ptr;
    size_t i;
    for (i = 0u; i < bytes; i++) {
        p[i] = 0u;
    }
}

static inline uint32_t gasm_cb_off(uint32_t cb)
{
    return 0x80000u + cb * 0x1000u;
}

static inline int gasm_span_overlaps(uint64_t a, uint64_t alen, uint64_t b, uint64_t blen)
{
    return (a <= b) ? (b - a < alen) : (a - b < blen);
}

static inline int gasm_smr_overlaps(uint32_t smr, uint32_t sid, uint32_t mask)
{
    uint32_t smr_sid;
    uint32_t smr_mask;
    if ((smr & 0x80000000u) == 0u) {
        return 0;
    }
    smr_sid = smr & 0x7fffu;
    smr_mask = (smr >> 16) & 0x7fffu;
    return (((smr_sid ^ sid) & ~(smr_mask | mask) & 0x7fffu) == 0u) ? 1 : 0;
}

static inline int gasm_sync_tlb(const struct gasm_io *io, uint32_t cb, uint32_t asid)
{
    uint32_t base = gasm_cb_off(cb);
    unsigned i;
    io->write32(io->cookie, base + 0x610u, asid);
    io->write32(io->cookie, base + 0x7f0u, 0u);
    for (i = 0u; i < 1000u; i++) {
        uint32_t v = io->read32(io->cookie, base + 0x7f4u);
        if (v == 0xffffffffu) {
            return 0;
        }
        if ((v & 1u) == 0u) {
            return 1;
        }
        io->delay_us(io->cookie, 10u);
    }
    return 0;
}

static inline int gasm_expect_mask(const struct gasm_io *io, struct gasm_state *s,
    uint32_t off, uint32_t expected, uint32_t mask)
{
    uint32_t v = io->read32(io->cookie, off);
    s->check_offset = off;
    s->check_actual = v;
    s->check_expected = expected;
    return (v & mask) == (expected & mask);
}

static inline int gasm_live(const struct gasm_io *io, struct gasm_state *s)
{
    uint32_t base;
    uint64_t ttbr0;
    if (!io || !s || !s->active || s->quarantined) {
        return 0;
    }
    base = gasm_cb_off(s->cb);
    ttbr0 = s->table_pa | ((uint64_t)s->asid << 48);
    return gasm_expect_mask(io, s, 0x800u + s->slots[0] * 4u, GASM_AUDIO_SMR0, 0xffffffffu) &&
           gasm_expect_mask(io, s, 0xc00u + s->slots[0] * 4u, GASM_S2CR_TRANS_BASE | s->cb, 0xffffffffu) &&
           gasm_expect_mask(io, s, 0x800u + s->slots[1] * 4u, GASM_AUDIO_SMR1, 0xffffffffu) &&
           gasm_expect_mask(io, s, 0xc00u + s->slots[1] * 4u, GASM_S2CR_TRANS_BASE | s->cb, 0xffffffffu) &&
           gasm_expect_mask(io, s, 0x1000u + s->cb * 4u, GASM_CBAR_S1_BYPASS_S2, 0xffffffffu) &&
           gasm_expect_mask(io, s, 0x1800u + s->cb * 4u, GASM_CBA2R_AARCH64, 0xffffffffu) &&
           /* MMU-500 ASIDPNE (bit 12) may read 0; TCR2 TBI[1:0] (bits 5..6) may read 1. */
           gasm_expect_mask(io, s, base + 0x00u, GASM_SCTLR_ACTIVE, ~0x1000u) &&
           gasm_expect_mask(io, s, base + 0x10u, GASM_TCR2_36B_AS16, ~0x60u) &&
           gasm_expect_mask(io, s, base + 0x30u, GASM_TCR_32B_4K_WBWA, 0xffffffffu) &&
           gasm_expect_mask(io, s, base + 0x38u, GASM_MAIR0_NC0_WB1, 0xffffffffu) &&
           gasm_expect_mask(io, s, base + 0x3cu, 0u, 0xffffffffu) &&
           gasm_expect_mask(io, s, base + 0x20u, (uint32_t)(ttbr0 & 0xffffffffULL), 0xffffffffu) &&
           gasm_expect_mask(io, s, base + 0x24u, (uint32_t)(ttbr0 >> 32), 0xffffffffu) &&
           gasm_expect_mask(io, s, base + 0x28u, 0u, 0xffffffffu) &&
           gasm_expect_mask(io, s, base + 0x2cu, s->asid << 16, 0xffffffffu);
}

static inline void gasm_read_fault(const struct gasm_io *io, const struct gasm_state *s,
    uint32_t *fsr_out, uint64_t *far_out, uint32_t *fsynr0_out, uint32_t *fsynr1_out)
{
    uint32_t base;
    uint32_t far_lo = 0u;
    uint32_t far_hi = 0u;
    if (fsr_out) *fsr_out = 0u;
    if (far_out) *far_out = 0ULL;
    if (fsynr0_out) *fsynr0_out = 0u;
    if (fsynr1_out) *fsynr1_out = 0u;
    if (!io || !io->read32 || !s || !s->changed) {
        return;
    }
    base = gasm_cb_off(s->cb);
    if (fsr_out) {
        *fsr_out = io->read32(io->cookie, base + 0x58u);
    }
    if (far_out) {
        far_lo = io->read32(io->cookie, base + 0x60u);
        far_hi = io->read32(io->cookie, base + 0x64u);
        *far_out = (uint64_t)far_lo | ((uint64_t)far_hi << 32);
    }
    if (fsynr0_out) {
        *fsynr0_out = io->read32(io->cookie, base + 0x68u);
    }
    if (fsynr1_out) {
        *fsynr1_out = io->read32(io->cookie, base + 0x6cu);
    }
}

static inline int gasm_restore(const struct gasm_io *io, struct gasm_state *s)
{
    unsigned k;
    uint32_t base;

    if (!io || !io->read32 || !io->write32 || !io->delay_us || !s) {
        return GASM_E_ARG;
    }
    if (!s->changed) {
        return GASM_OK;
    }
    base = gasm_cb_off(s->cb);

    /* 1. Verify slots were not hijacked, then fault both audio streams BEFORE disabling CB. */
    for (k = 0u; k < GASM_STREAM_COUNT; k++) {
        uint32_t sl = s->slots[k];
        uint32_t expect_smr = (k == 0u) ? GASM_AUDIO_SMR0 : GASM_AUDIO_SMR1;
        uint32_t cur_m = io->read32(io->cookie, 0x800u + sl * 4u);
        uint32_t cur_r = io->read32(io->cookie, 0xc00u + sl * 4u);
        if ((cur_m != s->old_smr[k] && cur_m != expect_smr) ||
            (cur_r != s->old_s2cr[k] && cur_r != (GASM_S2CR_TRANS_BASE | s->cb) &&
             cur_r != GASM_S2CR_FAULT)) {
            s->quarantined = 1u;
            s->last_error = GASM_E_BUSY;
            return GASM_E_BUSY;
        }
    }
    for (k = 0u; k < GASM_STREAM_COUNT; k++) {
        uint32_t sl = s->slots[k];
        io->write32(io->cookie, 0xc00u + sl * 4u, GASM_S2CR_FAULT);
        if (io->read32(io->cookie, 0xc00u + sl * 4u) != GASM_S2CR_FAULT) {
            s->quarantined = 1u;
            s->last_error = GASM_E_RESTORE_FAILED;
            return GASM_E_RESTORE_FAILED;
        }
    }

    /* 2. Disable CB (SCTLR=0) and invalidate TLB by ASID. */
    io->write32(io->cookie, base + 0x00u, 0u);
    if (io->read32(io->cookie, base + 0x00u) != 0u) {
        s->quarantined = 1u;
        s->last_error = GASM_E_RESTORE_FAILED;
        return GASM_E_RESTORE_FAILED;
    }
    if (!gasm_sync_tlb(io, s->cb, s->asid)) {
        s->quarantined = 1u;
        s->last_error = GASM_E_TLB_TIMEOUT;
        return GASM_E_TLB_TIMEOUT;
    }

    /* 3. Clear both SMRs (invalid) BEFORE restoring original S2CRs. Leave CB
     * disabled with SCTLR=0 (do not write reset CBAR=0 under Gunyah EL2). */
    for (k = 0u; k < GASM_STREAM_COUNT; k++) {
        uint32_t sl = s->slots[k];
        io->write32(io->cookie, 0x800u + sl * 4u, s->old_smr[k]);
        io->write32(io->cookie, 0xc00u + sl * 4u, s->old_s2cr[k]);
        if (io->read32(io->cookie, 0x800u + sl * 4u) != s->old_smr[k] ||
            io->read32(io->cookie, 0xc00u + sl * 4u) != s->old_s2cr[k]) {
            s->quarantined = 1u;
            s->last_error = GASM_E_RESTORE_FAILED;
            return GASM_E_RESTORE_FAILED;
        }
    }
    if (io->read32(io->cookie, base + 0x00u) != 0u) {
        s->quarantined = 1u;
        s->last_error = GASM_E_RESTORE_FAILED;
        return GASM_E_RESTORE_FAILED;
    }

    s->active = 0u;
    s->changed = 0u;
    s->quarantined = 0u;
    s->last_error = GASM_OK;
    return GASM_OK;
}

/* Attach Ace 5 ADSP audio streams (SID 0x1001/0x80 and SID 0x1061/0x0) to a
 * dedicated 4 KiB Stage-1 Context Bank mapping [iova, iova+bytes) -> dma_pa.
 * Returns dsp_addr_out = (0x1ULL << 32) | iova for APM_CMD_SHARED_MEM_MAP_REGIONS.
 */
static inline int gasm_take(const struct gasm_io *io, struct gasm_state *s,
    uint64_t *tables_va, uint64_t table_pa, uint64_t dma_pa, uint64_t iova,
    size_t bytes, uint64_t *dsp_addr_out)
{
    uint8_t used_cb[GASM_NUM_CB];
    uint32_t slot0 = GASM_NUM_SMR;
    uint32_t slot1 = GASM_NUM_SMR;
    uint32_t cb = GASM_NUM_CB;
    uint32_t asid;
    uint32_t base;
    uint64_t ttbr0;
    size_t pages;
    unsigned i;

    if (!io || !s || !tables_va || !dsp_addr_out ||
        !io->read32 || !io->write32 || !io->delay_us || !io->clean) {
        return GASM_E_ARG;
    }
    if (s->changed || s->quarantined ||
        (table_pa & (uint64_t)(GASM_PAGE_BYTES - 1u)) != 0ULL ||
        ((uintptr_t)tables_va & 7u) != 0u ||
        (dma_pa & (uint64_t)(GASM_PAGE_BYTES - 1u)) != 0ULL ||
        (iova & (uint64_t)(GASM_PAGE_BYTES - 1u)) != 0ULL ||
        bytes == 0u || (bytes & (size_t)(GASM_PAGE_BYTES - 1u)) != 0u ||
        bytes > 0x200000u ||
        table_pa >= GASM_PA_LIMIT || (uint64_t)GASM_TABLE_BYTES > GASM_PA_LIMIT - table_pa ||
        dma_pa >= GASM_PA_LIMIT || (uint64_t)bytes > GASM_PA_LIMIT - dma_pa ||
        iova < GASM_IOVA_BASE || iova >= GASM_IOVA_LIMIT ||
        (uint64_t)bytes > GASM_IOVA_LIMIT - iova ||
        (iova >> 21) != ((iova + (uint64_t)bytes - 1ULL) >> 21) ||
        gasm_span_overlaps(table_pa, (uint64_t)GASM_TABLE_BYTES, dma_pa, (uint64_t)bytes)) {
        return GASM_E_ARG;
    }

    /* 1. Verify exact Ace 5 SM8650 apps_smmu@0x15000000 hardware identity. */
    if (io->read32(io->cookie, 0x20u) != GASM_IDR0_EXPECTED ||
        io->read32(io->cookie, 0x24u) != GASM_IDR1_EXPECTED ||
        io->read32(io->cookie, 0x28u) != GASM_IDR2_EXPECTED) {
        return GASM_E_GEOMETRY;
    }

    /* 2. Scan all 107 SMRs: forbid any overlapping stream & pick 2 free slots. */
    gasm_zero(used_cb, sizeof(used_cb));
    for (i = 0u; i < GASM_NUM_SMR; i++) {
        uint32_t m = io->read32(io->cookie, 0x800u + i * 4u);
        uint32_t r = io->read32(io->cookie, 0xc00u + i * 4u);
        if (m == 0xffffffffu || r == 0xffffffffu) {
            return GASM_E_GEOMETRY;
        }
        if ((m & 0x80000000u) == 0u) {
            if (slot0 == GASM_NUM_SMR) {
                slot0 = i;
            } else if (slot1 == GASM_NUM_SMR) {
                slot1 = i;
            }
            continue;
        }
        if (((r >> 16) & 3u) == 0u && (r & 0xffu) < GASM_NUM_CB) {
            used_cb[r & 0xffu] = 1u;
        }
        if (gasm_smr_overlaps(m, GASM_AUDIO_SID0, GASM_AUDIO_MASK0) ||
            gasm_smr_overlaps(m, GASM_AUDIO_SID1, GASM_AUDIO_MASK1)) {
            return GASM_E_SHARED_STREAM;
        }
    }
    if (slot0 == GASM_NUM_SMR || slot1 == GASM_NUM_SMR) {
        return GASM_E_NO_STREAM;
    }

    /* 3. Pick an unused disabled Context Bank in [8..69] (avoiding FW 0..7 & UFS 70). */
    for (i = GASM_CB_MAX + 1u; i > GASM_CB_MIN; i--) {
        uint32_t cand = i - 1u;
        uint32_t ctl = io->read32(io->cookie, gasm_cb_off(cand));
        if (!used_cb[cand] && ctl != 0xffffffffu && (ctl & 1u) == 0u) {
            cb = cand;
            break;
        }
    }
    if (cb == GASM_NUM_CB) {
        return GASM_E_NO_CONTEXT;
    }

    /* 4. Ensure ASID = 0x4800 + cb is unused across all active CBs. */
    asid = GASM_ASID_BASE + cb;
    for (i = 0u; i < GASM_NUM_CB; i++) {
        uint32_t b = gasm_cb_off(i);
        uint32_t ctl = io->read32(io->cookie, b);
        if (ctl != 0xffffffffu && (ctl & 1u) != 0u) {
            if ((io->read32(io->cookie, b + 0x24u) >> 16) == asid ||
                (io->read32(io->cookie, b + 0x2cu) >> 16) == asid) {
                return GASM_E_BUSY;
            }
        }
    }

    gasm_zero(s, sizeof(*s));
    s->table_pa = table_pa;
    s->dma_pa = dma_pa;
    s->iova = iova;
    s->dsp_addr = GASM_DSP_SID_BITS | iova;
    s->mapped_bytes = (uint64_t)bytes;
    s->cb = cb;
    s->asid = asid;
    s->slots[0] = slot0;
    s->slots[1] = slot1;
    s->old_smr[0] = io->read32(io->cookie, 0x800u + slot0 * 4u);
    s->old_s2cr[0] = io->read32(io->cookie, 0xc00u + slot0 * 4u);
    s->old_smr[1] = io->read32(io->cookie, 0x800u + slot1 * 4u);
    s->old_s2cr[1] = io->read32(io->cookie, 0xc00u + slot1 * 4u);
    s->old_cbar = io->read32(io->cookie, 0x1000u + cb * 4u);
    s->old_cba2r = io->read32(io->cookie, 0x1800u + cb * 4u);
    if (s->old_cbar == 0xffffffffu || s->old_cba2r == 0xffffffffu) {
        return GASM_E_GEOMETRY;
    }

    /* 5. Build exact 3-level 4 KiB LPAE Stage-1 page tables (ZERO over-mapping!).
     *    Write byte/word explicitly via volatile pointer to avoid DC ZVA on WC RAM. */
    {
        volatile uint64_t *tv = (volatile uint64_t *)tables_va;
        size_t l1_idx = (size_t)((iova >> 30) & 3ULL);
        size_t l2_idx = (size_t)((iova >> 21) & 511ULL);
        size_t l3_idx = (size_t)((iova >> 12) & 511ULL);
        size_t w;
        for (w = 0u; w < GASM_TABLE_BYTES / 8u; w++) {
            tv[w] = 0ULL;
        }
        /* Table descriptors: valid(3) | NSTable(1ULL<<63). */
        tv[l1_idx] = (table_pa + 0x1000ULL) | UINT64_C(3) | (UINT64_C(1) << 63);
        tv[512u + l2_idx] = (table_pa + 0x2000ULL) | UINT64_C(3) | (UINT64_C(1) << 63);
        /* L3 4 KiB page leaves: UXN|PXN(3<<53) | nG(1<<11) | AF(1<<10) | SH=3(3<<8) |
         * AP=01(1<<6, RW) | NS(1<<5) | AttrIndx=0(0x44 Normal NC) | Page(3) = 0xf63. */
        pages = bytes / GASM_PAGE_BYTES;
        for (w = 0u; w < pages; w++) {
            tv[1024u + l3_idx + w] = (dma_pa + (uint64_t)w * (uint64_t)GASM_PAGE_BYTES) |
                                     (UINT64_C(3) << 53) | UINT64_C(0xf63);
        }
    }
    io->clean(io->cookie, tables_va, GASM_TABLE_BYTES);

    /* 6. Program owned CB and publish S2CR BEFORE SMR for both audio streams. */
    s->changed = 1u;
    base = gasm_cb_off(cb);
    ttbr0 = table_pa | ((uint64_t)asid << 48);

    io->write32(io->cookie, base + 0x00u, 0u);
    io->write32(io->cookie, 0x1800u + cb * 4u, GASM_CBA2R_AARCH64);
    io->write32(io->cookie, 0x1000u + cb * 4u, GASM_CBAR_S1_BYPASS_S2);
    io->write32(io->cookie, base + 0x10u, GASM_TCR2_36B_AS16);
    io->write32(io->cookie, base + 0x30u, GASM_TCR_32B_4K_WBWA);
    io->write32(io->cookie, base + 0x24u, (uint32_t)(ttbr0 >> 32));
    io->write32(io->cookie, base + 0x20u, (uint32_t)(ttbr0 & 0xffffffffULL));
    io->write32(io->cookie, base + 0x2cu, asid << 16);
    io->write32(io->cookie, base + 0x28u, 0u);
    io->write32(io->cookie, base + 0x38u, GASM_MAIR0_NC0_WB1);
    io->write32(io->cookie, base + 0x3cu, 0u);
    {
        uint32_t stale_fsr = io->read32(io->cookie, base + 0x58u);
        if (stale_fsr != 0xffffffffu && (stale_fsr & GASM_FSR_FAULT_MASK) != 0u) {
            io->write32(io->cookie, base + 0x58u, stale_fsr & GASM_FSR_FAULT_MASK);
        }
    }
    if (!gasm_sync_tlb(io, cb, asid)) {
        s->last_error = GASM_E_TLB_TIMEOUT;
        (void)gasm_restore(io, s);
        return GASM_E_TLB_TIMEOUT;
    }
    io->write32(io->cookie, base + 0x00u, GASM_SCTLR_ACTIVE);

    /* Publish S2CR before SMR on both slots so neither stream can briefly bypass. */
    io->write32(io->cookie, 0xc00u + slot0 * 4u, GASM_S2CR_TRANS_BASE | cb);
    io->write32(io->cookie, 0x800u + slot0 * 4u, GASM_AUDIO_SMR0);
    io->write32(io->cookie, 0xc00u + slot1 * 4u, GASM_S2CR_TRANS_BASE | cb);
    io->write32(io->cookie, 0x800u + slot1 * 4u, GASM_AUDIO_SMR1);

    s->active = 1u;
    if (!gasm_live(io, s)) {
        s->last_error = GASM_E_WRITE_FAILED;
        (void)gasm_restore(io, s);
        return GASM_E_WRITE_FAILED;
    }

    *dsp_addr_out = s->dsp_addr;
    s->last_error = GASM_OK;
    return GASM_OK;
}

#endif /* GIULIA_AUDIO_SMMU_H */
