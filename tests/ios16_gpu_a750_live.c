/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Standalone C11 & C++14 unit + integration tests for Milestone G5B persistent
 * live Adreno 750v2 RB0/CB0 dynamic user-BO mapping & submission engine
 * (giulia_gpu_a750_live.h + giulia_gpu_a750_ring.h + giulia_gpu_userclient.h).
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../ios16/gpu/giulia_gpu_a750_live.h"
#include "../ios16/gpu/giulia_gpu_userclient.h"

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static size_t build_synth_zap_elf(uint8_t *buf, size_t cap)
{
    assert(cap >= 4096u);
    memset(buf, 0, 4096u);
    put32(buf + 0u, 0x464c457fu);
    buf[4] = 1u; buf[5] = 1u;
    put32(buf + 28u, 52u);
    buf[40] = 52u; buf[42] = 32u; buf[44] = 3u;
    put32(buf + 52u + 16u, 148u);
    put32(buf + 84u + 0u, 1u);
    put32(buf + 84u + 4u, 0x400u);
    put32(buf + 84u + 16u, 0x200u);
    put32(buf + 84u + 20u, 0x1000u);
    put32(buf + 84u + 24u, (1u << 27));
    put32(buf + 116u + 4u, 0x100u);
    put32(buf + 116u + 16u, 0x180u);
    put32(buf + 116u + 24u, 0x02000000u);
    memset(buf + 0x100u, 0x5au, 0x180u);
    memset(buf + 0x400u, 0xa5u, 0x200u);
    return 0x600u;
}

static size_t build_synth_ucode(uint8_t *buf, size_t cap, uint32_t tag, size_t dwords)
{
    size_t i;
    assert(cap >= 4u + dwords * 4u);
    put32(buf, 0u);
    for (i = 0u; i < dwords; ++i)
        put32(buf + 4u + i * 4u, tag ^ (uint32_t)(i * 0x01010101u));
    return 4u + dwords * 4u;
}

struct live_dma_seg {
    uint64_t pa;
    uint8_t *cpu;
    size_t   bytes;
};

struct sim_live_gpu {
    uint32_t gpu[GG_A750_RING_GPU_BYTES / 4u];
    uint32_t gmu[GG_A750_RING_GMU_BYTES / 4u];
    uint32_t smmu[GG_A750_RING_SMMU_BYTES / 4u];
    struct live_dma_seg dma[16];
    unsigned dma_count;

    unsigned tlbi_asid_calls;
    uint32_t last_tlbi_asid;
    unsigned ib1_executed;
    unsigned total_rb_execs;
    unsigned gx_reads_after_fault;
    int      fail_tlb_sync;
    int      fault_active;
    int      rptr_wr_en;
    int      aon_rollover_once;
};

static void sim_add_dma(struct sim_live_gpu *s, uint64_t pa, void *cpu, size_t bytes)
{
    assert(s->dma_count < 16u);
    s->dma[s->dma_count].pa = pa;
    s->dma[s->dma_count].cpu = (uint8_t *)cpu;
    s->dma[s->dma_count].bytes = bytes;
    s->dma_count++;
}

static uint8_t *sim_pa_to_cpu(struct sim_live_gpu *s, uint64_t pa, size_t len)
{
    unsigned i;
    for (i = 0u; i < s->dma_count; ++i) {
        if (pa >= s->dma[i].pa && len <= s->dma[i].bytes &&
            pa - s->dma[i].pa <= s->dma[i].bytes - len)
            return s->dma[i].cpu + (size_t)(pa - s->dma[i].pa);
    }
    return NULL;
}

/* Full 3-level 32-bit ARMv8 LPAE walk of CB0 TTBR0 verifying AF, AP, XN, MAIR */
static uint8_t *sim_cb0_walk(struct sim_live_gpu *s, uint64_t iova, size_t len,
                             int want_write, int want_exec, int is_priv, uint64_t *leaf_out)
{
    uint32_t cb0 = (uint32_t)GG_A750_SMMU_CB_BASE +
                   (uint32_t)GG_A750_SMMU_GPU_BANK * (uint32_t)GG_A750_SMMU_CB_STRIDE;
    uint64_t ttbr0 = (uint64_t)s->smmu[(cb0 + 0x20u) / 4u] |
                     ((uint64_t)s->smmu[(cb0 + 0x24u) / 4u] << 32);
    uint64_t tbl_pa = ttbr0 & UINT64_C(0x0000fffffffff000);
    uint64_t leaf, ap, xn, pa;
    unsigned lvl;

    if (iova >= UINT64_C(0x100000000) || (iova & 4095u) + len > 4096u)
        return NULL;
    for (lvl = 1u; lvl < 3u; ++lvl) {
        uint64_t *tbl = (uint64_t *)sim_pa_to_cpu(s, tbl_pa, 4096u);
        unsigned shift = 39u - 9u * lvl;
        size_t idx = (size_t)((iova >> shift) & (lvl == 1u ? 3u : 511u));
        uint64_t d;
        if (!tbl)
            return NULL;
        d = tbl[idx];
        if ((d & 3u) != 3u)
            return NULL;
        tbl_pa = d & UINT64_C(0x0000fffffffff000);
    }
    {
        uint64_t *l3 = (uint64_t *)sim_pa_to_cpu(s, tbl_pa, 4096u);
        if (!l3)
            return NULL;
        leaf = l3[(size_t)((iova >> 12) & 511u)];
    }
    if (leaf_out)
        *leaf_out = leaf;
    if ((leaf & 3u) != 3u || (leaf & (1u << 10)) == 0u)
        return NULL;
    ap = (leaf >> 6) & 3u;
    xn = (leaf >> 53) & 3u;
    if (!is_priv && (ap == 0u || ap == 2u))
        return NULL;
    if (want_write && (ap == 2u || ap == 3u))
        return NULL;
    if (want_exec && xn != 0u)
        return NULL;
    pa = (leaf & UINT64_C(0x0000fffffffff000)) + (iova & 4095u);
    return sim_pa_to_cpu(s, pa, len);
}

static void sim_exec_ib1(struct sim_live_gpu *s, uint64_t ib_iova, uint32_t dwords)
{
    uint32_t pos = 0u;
    while (pos < dwords) {
        uint8_t *p = sim_cb0_walk(s, ib_iova + (uint64_t)pos * 4u, 4u, 0, 0, 0, NULL);
        uint32_t hdr, op, cnt;
        assert(p != NULL);
        memcpy(&hdr, p, 4u);
        assert(ggu_pm4_pkt7_valid(hdr));
        op = (hdr >> 16) & 0x7fu;
        cnt = hdr & 0x7fffu;
        assert(pos + 1u + cnt <= dwords);
        if (op == GGU_PM4_CP_MEM_WRITE && cnt == 3u) {
            uint32_t lo = 0u, hi = 0u, val = 0u;
            uint64_t dst;
            uint8_t *dp;
            memcpy(&lo, sim_cb0_walk(s, ib_iova + (uint64_t)(pos + 1u) * 4u, 4u, 0, 0, 0, NULL), 4u);
            memcpy(&hi, sim_cb0_walk(s, ib_iova + (uint64_t)(pos + 2u) * 4u, 4u, 0, 0, 0, NULL), 4u);
            memcpy(&val, sim_cb0_walk(s, ib_iova + (uint64_t)(pos + 3u) * 4u, 4u, 0, 0, 0, NULL), 4u);
            dst = (uint64_t)lo | ((uint64_t)hi << 32);
            dp = sim_cb0_walk(s, dst, 4u, 1, 0, 0, NULL);
            assert(dp != NULL);
            memcpy(dp, &val, 4u);
        }
        pos += 1u + cnt;
    }
    s->ib1_executed++;
}

static void sim_exec_rb0(struct sim_live_gpu *s)
{
    uint32_t wptr = s->gpu[GG_A750_W_CP_RB_WPTR];
    uint32_t rptr = s->gpu[GG_A750_W_CP_RB_RPTR];
    uint64_t rb_base = (uint64_t)s->gpu[GG_A750_W_CP_RB_BASE] |
                       ((uint64_t)s->gpu[GG_A750_W_CP_RB_BASE_HI] << 32);
    uint64_t rptr_addr = (uint64_t)s->gpu[GG_A750_W_CP_RB_RPTR_ADDR_LO] |
                         ((uint64_t)s->gpu[GG_A750_W_CP_RB_RPTR_ADDR_HI] << 32);
    const uint32_t mask = (uint32_t)GG_A750_RING_RB0_DWORDS - 1u;

    if (s->gpu[GG_A750_W_CP_SQE_CNTL] != (uint32_t)GG_A750_RING_SQE_RUN)
        return;

    while (rptr != wptr) {
        uint8_t *p = sim_cb0_walk(s, rb_base + (uint64_t)rptr * 4u, 4u, 0, 0, 0, NULL);
        uint32_t hdr, op, cnt, k;
        uint32_t args[8];
        assert(p != NULL);
        memcpy(&hdr, p, 4u);
        assert(ggu_pm4_pkt7_valid(hdr));
        op = (hdr >> 16) & 0x7fu;
        cnt = hdr & 0x7fffu;
        assert(cnt <= 8u);
        for (k = 0u; k < cnt; ++k) {
            uint32_t idx = (rptr + 1u + k) & mask;
            uint8_t *ap = sim_cb0_walk(s, rb_base + (uint64_t)idx * 4u, 4u, 0, 0, 0, NULL);
            assert(ap != NULL);
            memcpy(&args[k], ap, 4u);
        }
        if (op == (uint32_t)GG_PM4_CP_SET_SECURE_MODE) {
            s->gpu[GG_A750_W_RBBM_SECVID_TRUST_CNTL] = 0u;
        } else if (op == GGU_PM4_CP_INDIRECT_BUFFER) {
            uint64_t ib = (uint64_t)args[0] | ((uint64_t)args[1] << 32);
            assert(cnt == 3u);
            sim_exec_ib1(s, ib, args[2]);
        } else if (op == GGU_PM4_CP_MEM_WRITE) {
            uint64_t dst = (uint64_t)args[0] | ((uint64_t)args[1] << 32);
            if (cnt == 3u) {
                uint8_t *dp = sim_cb0_walk(s, dst, 4u, 1, 0, 1, NULL);
                assert(dp != NULL);
                memcpy(dp, &args[2], 4u);
            } else if (cnt == 4u) {
                uint8_t *dp = sim_cb0_walk(s, dst, 8u, 1, 0, 1, NULL);
                assert(dp != NULL);
                memcpy(dp, &args[2], 4u);
                memcpy(dp + 4u, &args[3], 4u);
            }
        } else if (op == (uint32_t)GG_PM4_CP_EVENT_WRITE7) {
            uint64_t dst = (uint64_t)args[1] | ((uint64_t)args[2] << 32);
            uint8_t *dp = sim_cb0_walk(s, dst, 4u, 1, 0, 0, NULL);
            assert(dp != NULL);
            memcpy(dp, &args[3], 4u);
        }
        rptr = (rptr + 1u + cnt) & mask;
    }

    s->gpu[GG_A750_W_CP_RB_RPTR] = rptr;
    {
        uint8_t *rp = sim_cb0_walk(s, rptr_addr, 4u, 1, 0, 1, NULL);
        assert(rp != NULL);
        memcpy(rp, &rptr, 4u);
    }
    s->gmu[(GG_A750_W_AO_GPU_CX_BUSY_STATUS * 4u - GG_A750_GMU_FIRST) / 4u] = 0u;
    s->total_rb_execs++;
}

static uint32_t *sim_ptr(struct sim_live_gpu *s, unsigned win, uint32_t off, uint32_t w)
{
    uint32_t lim = 0u;
    uint32_t *base = NULL;
    if (win == GG_A750_RING_WIN_GPU) { base = s->gpu; lim = GG_A750_RING_GPU_BYTES; }
    else if (win == GG_A750_RING_WIN_GMU) { base = s->gmu; lim = GG_A750_RING_GMU_BYTES; }
    else if (win == GG_A750_RING_WIN_SMMU) { base = s->smmu; lim = GG_A750_RING_SMMU_BYTES; }
    if (!base || (off & (w - 1u)) || off > lim - w)
        return NULL;
    return base + (off / 4u);
}

static int sim_r32(void *c, unsigned win, uint32_t off, uint32_t *v)
{
    struct sim_live_gpu *s = (struct sim_live_gpu *)c;
    uint32_t *p = sim_ptr(s, win, off, 4u);
    if (!p) return 1;
    if (win == GG_A750_RING_WIN_GPU && s->fault_active)
        s->gx_reads_after_fault++;
    if (win == GG_A750_RING_WIN_GMU && s->aon_rollover_once &&
        off == (uint32_t)(GG_A750_W_GMU_ALWAYS_ON_COUNTER_L * 4u - GG_A750_GMU_FIRST)) {
        /* Simulate 32-bit low-word rollover between hi1 and hi2 */
        uint32_t hi_idx = (uint32_t)(GG_A750_W_GMU_ALWAYS_ON_COUNTER_H * 4u - GG_A750_GMU_FIRST) / 4u;
        uint32_t lo_idx = off / 4u;
        s->aon_rollover_once = 0;
        *v = s->gmu[lo_idx];
        s->gmu[lo_idx] = 0x00000042u;
        s->gmu[hi_idx] = s->gmu[hi_idx] + 1u;
        return 0;
    }
    *v = *p;
    return 0;
}

static int sim_w32(void *c, unsigned win, uint32_t off, uint32_t val)
{
    struct sim_live_gpu *s = (struct sim_live_gpu *)c;
    uint32_t *p = sim_ptr(s, win, off, 4u);
    uint32_t cb0 = (uint32_t)GG_A750_SMMU_CB_BASE +
                   (uint32_t)GG_A750_SMMU_GPU_BANK * (uint32_t)GG_A750_SMMU_CB_STRIDE;
    if (!p) return 1;
    if (win == GG_A750_RING_WIN_SMMU) {
        if (off == cb0 + 0x00u) {
            *p = (val == 0x1127u) ? 0x127u : (val == 0x1027u) ? 0x27u : val;
            return 0;
        }
        if (off == cb0 + 0x58u) { *p &= ~val; return 0; }
        if (off == cb0 + GG_A750_LIVE_CB0_TLBIASID) {
            s->tlbi_asid_calls++;
            s->last_tlbi_asid = val;
            return 0;
        }
        if (off == cb0 + GG_A750_LIVE_CB0_TLBSYNC) {
            s->smmu[(cb0 + GG_A750_LIVE_CB0_TLBSTATUS) / 4u] = s->fail_tlb_sync ? 1u : 0u;
            return 0;
        }
        *p = val;
        return 0;
    }
    if (win == GG_A750_RING_WIN_GPU) {
        uint32_t word = off / 4u;
        if (word == (uint32_t)GG_A750_W_RBBM_CGC_P2S_TRIG_CMD) {
            s->gpu[GG_A750_W_RBBM_CGC_P2S_STATUS] = 1u;
            return 0;
        }
        if (word == (uint32_t)GG_A750_W_CP_RB_CNTL) {
            s->rptr_wr_en = (val & (1u << 31)) ? 1 : 0;
            *p = val;
            return 0;
        }
        if (word == (uint32_t)GG_A750_W_CP_RB_RPTR) {
            if (s->rptr_wr_en) *p = val;
            return 0;
        }
        *p = val;
        if (word == (uint32_t)GG_A750_W_CP_RB_WPTR)
            sim_exec_rb0(s);
        return 0;
    }
    *p = val;
    return 0;
}

static int sim_r64(void *c, unsigned win, uint32_t off, uint64_t *v)
{
    uint32_t lo = 0u, hi = 0u;
    if (sim_r32(c, win, off, &lo) || sim_r32(c, win, off + 4u, &hi)) return 1;
    *v = (uint64_t)lo | ((uint64_t)hi << 32);
    return 0;
}

static int sim_w64(void *c, unsigned win, uint32_t off, uint64_t v)
{
    return (sim_w32(c, win, off, (uint32_t)(v & 0xffffffffu)) ||
            sim_w32(c, win, off + 4u, (uint32_t)(v >> 32))) ? 1 : 0;
}

static int sim_bar(void *c) { (void)c; return 0; }
static int sim_dly(void *c, unsigned us) { (void)c; (void)us; return 0; }
static int sim_pub(void *c, const void *p, size_t n) { (void)c; return (p && n) ? 1 : 0; }
static int sim_zap(void *c, int *rc) { (void)c; *rc = 0; return 0; }
static int sim_ap(void *c, int *rc) { (void)c; *rc = 0; return 0; }
static int sim_ts(void *c, uint64_t *out) { (void)c; *out = UINT64_C(0x123456789); return 0; }

static void sim_init_g3(struct sim_live_gpu *s, uint64_t prev_root)
{
    uint32_t cb0 = (uint32_t)GG_A750_SMMU_CB_BASE +
                   (uint32_t)GG_A750_SMMU_GPU_BANK * (uint32_t)GG_A750_SMMU_CB_STRIDE;
    uint32_t cb2 = (uint32_t)GG_A750_SMMU_CB_BASE +
                   (uint32_t)GG_A750_SMMU_GMU_BANK * (uint32_t)GG_A750_SMMU_CB_STRIDE;
    memset(s, 0, sizeof(*s));
    s->smmu[GG_A750_SMMU_ID0 / 4u] = GG_A750_SMMU_ID0_SM8650;
    s->smmu[(GG_A750_SMMU_SMR_BASE + 4u * GG_A750_SMMU_GPU_SLOT) / 4u] =
        0x80000000u | (uint32_t)GG_A750_SMMU_GPU_SID;
    s->smmu[(GG_A750_SMMU_S2CR_BASE + 4u * GG_A750_SMMU_GPU_SLOT) / 4u] =
        (uint32_t)GG_A750_SMMU_GPU_BANK;
    s->smmu[(GG_A750_SMMU_S2CR_BASE + 4u * GG_A750_RING_LPAC_SLOT) / 4u] = 0x20000u;
    s->smmu[cb0 / 4u] = 0x27u;
    s->smmu[(cb0 + 0x04u) / 4u] = GG_A750_SMMU_GPU_ACTLR;
    s->smmu[(cb0 + 0x20u) / 4u] = (uint32_t)(prev_root & 0xffffffffu);
    s->smmu[(cb0 + 0x24u) / 4u] = (uint32_t)(prev_root >> 32) | ((uint32_t)GG_A750_SMMU_GPU_ASID << 16);
    s->smmu[(cb0 + 0x30u) / 4u] = 0x80802020u;
    s->smmu[cb2 / 4u] = 0x27u;
    s->gmu[(GG_A750_W_CM3_FW_INIT * 4u - GG_A750_GMU_FIRST) / 4u] = GG_A750_FW_INIT_OK;
    s->gpu[GG_A750_W_RBBM_STATUS] = 0x10u;
    s->gpu[GG_A750_W_RBBM_SECVID_TRUST_CNTL] = 1u;
}

static uint8_t *load_file(const char *path, size_t *sz_out)
{
    FILE *f = fopen(path, "rb");
    long sz;
    uint8_t *b;
    assert(f != NULL && fseek(f, 0, SEEK_END) == 0);
    sz = ftell(f);
    assert(sz > 0 && fseek(f, 0, SEEK_SET) == 0);
    b = (uint8_t *)malloc((size_t)sz);
    assert(b != NULL && fread(b, 1u, (size_t)sz, f) == (size_t)sz);
    fclose(f);
    *sz_out = (size_t)sz;
    return b;
}

int main(int argc, char **argv)
{
    static uint8_t tbl_buf[GG_A750_LIVE_TABLE_BYTES] __attribute__((aligned(4096)));
    static uint8_t sqe_buf[0x20000] __attribute__((aligned(4096)));
    static uint8_t aqe_buf[0x10000] __attribute__((aligned(4096)));
    static uint8_t rb0_buf[GG_A750_RING_RB0_BYTES] __attribute__((aligned(4096)));
    static uint8_t fnc_buf[0x4000] __attribute__((aligned(4096)));
    static uint8_t ib_bo_buf[0x4000] __attribute__((aligned(4096)));
    static uint8_t res_bo_buf[0x4000] __attribute__((aligned(4096)));
    static uint8_t sg_bo_buf[0x8000] __attribute__((aligned(4096)));
    static uint8_t sqe_fw[0x4004];
    static uint8_t aqe_fw[0x2004];
    static uint8_t zap_fw[0x1000];

    struct sim_live_gpu *sim = (struct sim_live_gpu *)calloc(1u, sizeof(*sim));
    struct ggu_context *ctx = (struct ggu_context *)calloc(1u, sizeof(*ctx));
    struct gg_a750_ring_ops ops;
    struct gg_a750_ring_config cfg;
    struct gg_a750_ring_result res, diag;
    struct gg_a750_live_cb0 cb0;
    struct ggu_ring_state ring;
    struct gg_a750_live_ring_bridge bridge;
    struct ggu_ring_ops rops;
    struct ggu_device_info dev;
    const uint64_t prev_root = 0x8cb738000ULL;
    const uint32_t cb0_off = (uint32_t)GG_A750_SMMU_CB_BASE +
                             (uint32_t)GG_A750_SMMU_GPU_BANK * (uint32_t)GG_A750_SMMU_CB_STRIDE;
    size_t sqe_len = build_synth_ucode(sqe_fw, sizeof(sqe_fw), 0x01520181u, 1024u);
    size_t aqe_len = build_synth_ucode(aqe_fw, sizeof(aqe_fw), 0x01520023u, 512u);
    size_t zap_len = build_synth_zap_elf(zap_fw, sizeof(zap_fw));
    uint8_t *real_sqe = NULL, *real_aqe = NULL, *real_zap = NULL;

    assert(sim != NULL && ctx != NULL);

    if (argc >= 2) {
        char path[512];
        snprintf(path, sizeof(path), "%s/gen70900_sqe.fw", argv[1]);
        real_sqe = load_file(path, &sqe_len);
        snprintf(path, sizeof(path), "%s/gen70900_aqe.fw", argv[1]);
        real_aqe = load_file(path, &aqe_len);
        snprintf(path, sizeof(path), "%s/gen70900_zap.mbn", argv[1]);
        real_zap = load_file(path, &zap_len);
    }

    sim_init_g3(sim, prev_root);
    sim_add_dma(sim, 0x8d0000000ULL, tbl_buf, sizeof(tbl_buf));
    sim_add_dma(sim, 0x8d0100000ULL, sqe_buf, sizeof(sqe_buf));
    sim_add_dma(sim, 0x8d0200000ULL, aqe_buf, sizeof(aqe_buf));
    sim_add_dma(sim, 0x8d0300000ULL, rb0_buf, sizeof(rb0_buf));
    sim_add_dma(sim, 0x8d0400000ULL, fnc_buf, sizeof(fnc_buf));
    sim_add_dma(sim, 0x8d0500000ULL, ib_bo_buf, sizeof(ib_bo_buf));
    sim_add_dma(sim, 0x8d0600000ULL, res_bo_buf, sizeof(res_bo_buf));
    sim_add_dma(sim, 0x8d0700000ULL, sg_bo_buf, sizeof(sg_bo_buf));

    memset(&ops, 0, sizeof(ops));
    ops.cookie = sim;
    ops.read32 = sim_r32; ops.write32 = sim_w32;
    ops.read64 = sim_r64; ops.write64 = sim_w64;
    ops.barrier = sim_bar; ops.delay_us = sim_dly;
    ops.cache_publish = sim_pub; ops.zap_load = sim_zap;
    ops.smmu_aperture = sim_ap;

    memset(&cfg, 0, sizeof(cfg));
    cfg.prev_gpu_root_pa = prev_root;
    cfg.table_cpu = tbl_buf; cfg.table_pa = 0x8d0000000ULL; cfg.table_bytes = sizeof(tbl_buf);
    cfg.sqe_cpu = sqe_buf;   cfg.sqe_pa = 0x8d0100000ULL;   cfg.sqe_buf_bytes = sizeof(sqe_buf);
    cfg.aqe_cpu = aqe_buf;   cfg.aqe_pa = 0x8d0200000ULL;   cfg.aqe_buf_bytes = sizeof(aqe_buf);
    cfg.rb0_cpu = rb0_buf;   cfg.rb0_pa = 0x8d0300000ULL;   cfg.rb0_bytes = sizeof(rb0_buf);
    cfg.fence_cpu = fnc_buf; cfg.fence_pa = 0x8d0400000ULL; cfg.fence_bytes = sizeof(fnc_buf);
    cfg.sqe_fw = real_sqe ? real_sqe : sqe_fw; cfg.sqe_fw_bytes = sqe_len;
    cfg.aqe_fw = real_aqe ? real_aqe : aqe_fw; cfg.aqe_fw_bytes = aqe_len;
    cfg.zap_fw = real_zap ? real_zap : zap_fw; cfg.zap_fw_bytes = zap_len;
    cfg.keep_online = 1u;

    /* 1. Persistent G5B bring-up (keep_online=1) leaves SQE running & 32-page CB0 live */
    assert(gg_a750_ring_run(&ops, &cfg, &res) == GG_A750_RING_OK);
    assert(res.kept_online == 1u && res.cb0_switched == 1u &&
           res.cb0_restored == 0u && res.cp_halted == 0u && res.table_pages == 32u);
    assert(sim->gpu[GG_A750_W_CP_SQE_CNTL] == GG_A750_RING_SQE_RUN);
    assert(sim->gpu[GG_A750_W_RBBM_SECVID_TRUST_CNTL] == 0u);
    assert(res.lpac_sid_routed == 1u);

    /* 2. Init live CB0 mapper & verify bounds/collision/rollback/scatter-gather */
    assert(gg_a750_live_cb0_init(&cb0, (uint64_t *)tbl_buf, cfg.table_pa,
                                 (uint32_t)sizeof(tbl_buf), GG_A750_RING_CB0_ASID) == GGU_OK);
    assert(gg_a750_live_cb0_map_contig(&ops, &cb0, 0x40080000ULL, 0x8d0500000ULL, 0x4000u, GGU_BO_WC) == GGU_ERR_OVERFLOW);
    assert(gg_a750_live_cb0_map_contig(&ops, &cb0, GG_A750_LIVE_VA_END, 0x8d0500000ULL, 0x4000u, GGU_BO_WC) == GGU_ERR_OVERFLOW);
    assert(gg_a750_live_cb0_map_contig(&ops, &cb0, GG_A750_LIVE_VA_START, (UINT64_C(1) << 36), 0x4000u, GGU_BO_WC) == GGU_ERR_INVAL);

    /* Map IB1 BO @ 0x40100000 (WC RW) & Result BO @ 0x40104000 (WC RW) */
    assert(gg_a750_live_cb0_map_contig(&ops, &cb0, 0x40100000ULL, 0x8d0500000ULL, 0x4000u, GGU_BO_WC) == GGU_OK);
    assert(gg_a750_live_cb0_map_contig(&ops, &cb0, 0x40104000ULL, 0x8d0600000ULL, 0x4000u, GGU_BO_WC) == GGU_OK);
    assert(sim->tlbi_asid_calls == 2u && sim->last_tlbi_asid == GG_A750_RING_CB0_ASID);
    assert(cb0.mapped_bos == 2u && cb0.mapped_pages == 8u);

    /* Overlap refusal leaves existing PTEs untouched */
    assert(gg_a750_live_cb0_map_contig(&ops, &cb0, 0x40100000ULL, 0x8d0700000ULL, 0x4000u, GGU_BO_WC) == GGU_ERR_BUSY);
    assert(sim_cb0_walk(sim, 0x40100000ULL, 4u, 1, 0, 0, NULL) == ib_bo_buf);

    /* Scatter-gather BO crossing L2[0] -> L2[1] 2 MiB boundary (0x401fc000 .. 0x40204000) + RO+EXEC PTE bits */
    {
        uint64_t pas[8];
        uint64_t leaf = 0u;
        unsigned k;
        for (k = 0u; k < 8u; ++k)
            pas[k] = 0x8d0700000ULL + (uint64_t)(7u - k) * 4096u;
        assert(gg_a750_live_cb0_map_pages(&ops, &cb0, 0x401fc000ULL, pas, 8u,
                                          GGU_BO_CACHED | GGU_BO_GPU_READONLY | GGU_BO_GPU_EXEC) == GGU_OK);
        assert(sim_cb0_walk(sim, 0x401fc000ULL, 4u, 0, 1, 0, &leaf) == sg_bo_buf + 7u * 4096u);
        assert(((leaf >> 2) & 7u) == 1u); /* MAIR[1] cached WB/WA */
        assert(sim_cb0_walk(sim, 0x401fc000ULL, 4u, 1, 0, 0, NULL) == NULL); /* RO enforced */
        assert(sim_cb0_walk(sim, 0x40200000ULL, 4u, 0, 1, 0, NULL) == sg_bo_buf + 3u * 4096u);
        assert(gg_a750_live_cb0_unmap(&ops, &cb0, 0x401fc000ULL, 0x8000u) == GGU_OK);
        assert(sim_cb0_walk(sim, 0x401fc000ULL, 4u, 0, 0, 1, NULL) == NULL);
        assert(sim_cb0_walk(sim, 0x40200000ULL, 4u, 0, 0, 1, NULL) == NULL);
    }

    /* TLB sync timeout rolls back ALL written PTEs cleanly */
    sim->fail_tlb_sync = 1;
    assert(gg_a750_live_cb0_map_contig(&ops, &cb0, 0x40210000ULL, 0x8d0700000ULL, 0x4000u, GGU_BO_WC) == GGU_ERR_TIMEOUT);
    assert(sim_cb0_walk(sim, 0x40210000ULL, 4u, 0, 0, 1, NULL) == NULL);
    sim->fail_tlb_sync = 0;

    /* 3. Live RB0 submission via ggu_uc_dispatch + real CB0 LPAE SQE IB1 execution + 600 wrap-around submits */
    ggu_device_info_init_a750v2(&dev);
    dev.va_start = GG_A750_LIVE_VA_START;
    dev.va_size = GG_A750_LIVE_VA_SIZE;
    assert(ggu_ctx_init(ctx, 1u, GG_A750_LIVE_VA_START, GG_A750_LIVE_VA_SIZE, GGU_PAGE_SIZE) == GGU_OK);

    assert(ggu_ring_init(&ring, (uint32_t *)rb0_buf, GG_A750_RING_RB0_DWORDS,
                         (volatile uint32_t *)fnc_buf + (GG_A750_RING_OFF_FENCE / 4u),
                         (uint64_t)GG_A750_RING_IOVA_FENCE + GG_A750_RING_OFF_FENCE,
                         (volatile uint64_t *)fnc_buf + (GG_A750_RING_OFF_FENCE64 / 8u),
                         (uint64_t)GG_A750_RING_IOVA_FENCE + GG_A750_RING_OFF_FENCE64) == GGU_OK);
    ring.wptr = res.wptr_submitted;
    ring.rptr_cached = res.wptr_submitted;

    memset(&diag, 0, sizeof(diag));
    bridge.ring_ops = &ops;
    bridge.last_ao = &diag;
    bridge.ts_cookie = NULL;
    bridge.read_timestamp = NULL;
    gg_a750_live_fill_ring_ops(&rops, &bridge);

    /* 2b. Live 19.2 MHz GMU_ALWAYS_ON_COUNTER 64-bit snapshot + hi-lo-hi rollover + dead-bus rejection */
    {
        uint32_t lo_idx = (uint32_t)(GG_A750_W_GMU_ALWAYS_ON_COUNTER_L * 4u - GG_A750_GMU_FIRST) / 4u;
        uint32_t hi_idx = (uint32_t)(GG_A750_W_GMU_ALWAYS_ON_COUNTER_H * 4u - GG_A750_GMU_FIRST) / 4u;
        struct ggu_get_param_req preq;
        struct ggu_get_param_rsp prsp;
        size_t out_used = 0u;

        sim->gmu[lo_idx] = 0x456789abu;
        sim->gmu[hi_idx] = 0x00000123u;
        memset(&preq, 0, sizeof(preq));
        preq.param = GGU_PARAM_TIMESTAMP;
        assert(ggu_uc_dispatch(&dev, &ring, &rops, ctx, NULL, NULL, GGU_SEL_GET_PARAM,
                               &preq, sizeof(preq), &prsp, sizeof(prsp), &out_used) == GGU_OK);
        assert(out_used == sizeof(prsp) && prsp.value == UINT64_C(0x00000123456789ab));

        /* Rollover across 0xffffffff boundary retries and returns coherent post-rollover pair */
        sim->gmu[lo_idx] = 0xfffffff0u;
        sim->gmu[hi_idx] = 0x00000005u;
        sim->aon_rollover_once = 1;
        assert(ggu_uc_dispatch(&dev, &ring, &rops, ctx, NULL, NULL, GGU_SEL_GET_PARAM,
                               &preq, sizeof(preq), &prsp, sizeof(prsp), &out_used) == GGU_OK);
        assert(prsp.value == UINT64_C(0x0000000600000042));

        /* Dead-bus 0xffffffffffffffff rejected with GGU_ERR_IO */
        sim->gmu[lo_idx] = 0xffffffffu;
        sim->gmu[hi_idx] = 0xffffffffu;
        assert(ggu_uc_dispatch(&dev, &ring, &rops, ctx, NULL, NULL, GGU_SEL_GET_PARAM,
                               &preq, sizeof(preq), &prsp, sizeof(prsp), &out_used) == GGU_ERR_IO);
        sim->gmu[lo_idx] = 0u;
        sim->gmu[hi_idx] = 0u;
    }

    bridge.read_timestamp = sim_ts;
    gg_a750_live_fill_ring_ops(&rops, &bridge);

    {
        struct ggu_gem_new_req nreq;
        struct ggu_gem_new_rsp ib_rsp, res_rsp;
        uint32_t *ib_w = (uint32_t *)ib_bo_buf;
        volatile uint32_t *res_w = (volatile uint32_t *)res_bo_buf;
        unsigned iter;
        size_t out_used = 0u;

        memset(&nreq, 0, sizeof(nreq));
        nreq.size = 0x4000u; nreq.flags = GGU_BO_WC;
        assert(ggu_uc_dispatch(&dev, &ring, &rops, ctx, NULL, NULL, GGU_SEL_GEM_NEW,
                               &nreq, sizeof(nreq), &ib_rsp, sizeof(ib_rsp), &out_used) == GGU_OK);
        assert(ib_rsp.iova == 0x40100000ULL);
        assert(ggu_uc_dispatch(&dev, &ring, &rops, ctx, NULL, NULL, GGU_SEL_GEM_NEW,
                               &nreq, sizeof(nreq), &res_rsp, sizeof(res_rsp), &out_used) == GGU_OK);
        assert(res_rsp.iova == 0x40104000ULL);

        for (iter = 0u; iter < 600u; ++iter) {
            uint32_t pos = 0u;
            uint32_t m0 = 0xcafebabeu ^ iter;
            uint32_t m1 = 0x1337c0deu + iter;
            struct ggu_submit_ib_req sreq;
            struct ggu_submit_ib_rsp srsp;
            struct ggu_wait_fence_req wreq;
            struct ggu_wait_fence_rsp wrsp;

            res_w[0] = 0xdead0001u;
            res_w[1] = 0xdead0002u;
            assert(ggu_pm4_emit_mem_write32(ib_w, 64u, &pos, res_rsp.iova + 0u, m0) == GGU_OK);
            assert(ggu_pm4_emit_mem_write32(ib_w, 64u, &pos, res_rsp.iova + 4u, m1) == GGU_OK);
            assert(ggu_pm4_emit_wait_mem_writes(ib_w, 64u, &pos) == GGU_OK);

            memset(&sreq, 0, sizeof(sreq));
            sreq.nr_ibs = 1u;
            sreq.flags = GGU_SUBMIT_FLAG_WAIT_IDLE;
            sreq.ibs[0].iova = ib_rsp.iova;
            sreq.ibs[0].bo_handle = ib_rsp.handle;
            sreq.ibs[0].dwords = pos;
            assert(ggu_uc_dispatch(&dev, &ring, &rops, ctx, NULL, NULL, GGU_SEL_SUBMIT_IB,
                                   &sreq, sizeof(sreq), &srsp, sizeof(srsp), &out_used) == GGU_OK);
            assert(srsp.fence_seq64 == (uint64_t)(iter + 1u));

            memset(&wreq, 0, sizeof(wreq));
            wreq.fence_seq64 = srsp.fence_seq64;
            wreq.timeout_ns = UINT64_C(100000000);
            assert(ggu_uc_dispatch(&dev, &ring, &rops, ctx, NULL, NULL, GGU_SEL_WAIT_FENCE,
                                   &wreq, sizeof(wreq), &wrsp, sizeof(wrsp), &out_used) == GGU_OK);
            assert(wrsp.signaled == 1u && wrsp.completed_seq64 == srsp.fence_seq64);
            assert(res_w[0] == m0 && res_w[1] == m1);
        }
        assert(sim->ib1_executed == 600u && ring.total_submits == 600u);
    }

    /* 4. AO fault detection during live operation triggers ZERO GX reads */
    sim->smmu[(cb0_off + 0x58u) / 4u] = 0x2u; /* CB0 TF */
    sim->fault_active = 1;
    assert(rops.check_fault(rops.cookie) == 1);
    assert(sim->gx_reads_after_fault == 0u);
    {
        struct ggu_wait_fence_req wreq;
        struct ggu_wait_fence_rsp wrsp;
        size_t out_used = 0u;
        memset(&wreq, 0, sizeof(wreq));
        wreq.fence_seq64 = 9999u;
        assert(ggu_uc_dispatch(&dev, &ring, &rops, ctx, NULL, NULL, GGU_SEL_WAIT_FENCE,
                               &wreq, sizeof(wreq), &wrsp, sizeof(wrsp), &out_used) == GGU_ERR_FAULT);
        assert(wrsp.hung == 1u && sim->gx_reads_after_fault == 0u);
    }

    /* Clear injected fault and verify clean unmap + quiesce + CB0 restore + LPAC detach */
    sim->smmu[(cb0_off + 0x58u) / 4u] = 0u;
    sim->fault_active = 0;
    assert(gg_a750_live_cb0_unmap(&ops, &cb0, 0x40100000ULL, 0x4000u) == GGU_OK);
    assert(gg_a750_live_cb0_unmap(&ops, &cb0, 0x40104000ULL, 0x4000u) == GGU_OK);
    assert(cb0.mapped_bos == 0u && cb0.mapped_pages == 0u);

    res.cb0_fsr = 0u;
    res.smmu_gfsr = 0u;
    (void)gg_a750_ring_quiesce_and_restore(&ops, &cfg, &res, 1, 1);
    assert(res.cp_halted == 1u && res.cb0_restored == 1u && res.lpac_sid_routed == 2u);
    assert(sim->gpu[GG_A750_W_CP_SQE_CNTL] == GG_A750_RING_SQE_HALT);
    assert(sim->smmu[cb0_off / 4u] == 0x27u);
    assert(((uint64_t)sim->smmu[(cb0_off + 0x20u) / 4u] |
            ((uint64_t)sim->smmu[(cb0_off + 0x24u) / 4u] << 32)) ==
           (((uint64_t)GG_A750_SMMU_GPU_ASID << 48) | prev_root));
    assert(sim->smmu[(GG_A750_SMMU_SMR_BASE + 4u * GG_A750_RING_LPAC_SLOT) / 4u] == 0u);
    assert(sim->smmu[(GG_A750_SMMU_S2CR_BASE + 4u * GG_A750_RING_LPAC_SLOT) / 4u] == 0x20000u);

    free(real_zap); free(real_aqe); free(real_sqe);
    free(ctx); free(sim);
    printf("A750 G5B persistent live CB0/RB0 engine passed (600 wrap-around IB1 submits + scatter-gather LPAE + TLBIASID + AO fault guard%s)\n",
           argc >= 2 ? " + real Ace 5 stock firmware" : "");
    return 0;
}
