#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../ios16/gpu/giulia_gpu_a750_ring.h"

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static unsigned popcnt32(uint32_t x)
{
    unsigned c = 0u;
    while (x) {
        c += x & 1u;
        x >>= 1;
    }
    return c;
}

/* Build a minimal valid signed-format ELF32 ZAP matching ggs_zap_plan(). */
static size_t build_synth_zap_elf(uint8_t *buf, size_t cap)
{
    assert(cap >= 4096u);
    memset(buf, 0, 4096u);
    /* ELF32 header (52 bytes) */
    put32(buf + 0u, 0x464c457fu);
    buf[4] = 1u;  /* ELFCLASS32 */
    buf[5] = 1u;  /* ELFDATA2LSB */
    put32(buf + 28u, 52u); /* e_phoff */
    buf[40] = 52u; /* e_ehsize lo */
    buf[42] = 32u; /* e_phentsize lo */
    buf[44] = 3u;  /* e_phnum lo */
    buf[45] = 0u;

    /* PHDR 0: null/metadata header (52 + 3*32 = 148 bytes) */
    put32(buf + 52u + 0u, 0u);
    put32(buf + 52u + 16u, 148u);

    /* PHDR 1: PT_LOAD with QCOM segment flag BIT(27) */
    put32(buf + 84u + 0u, 1u);          /* PT_LOAD */
    put32(buf + 84u + 4u, 0x400u);      /* p_offset */
    put32(buf + 84u + 16u, 0x200u);     /* p_filesz */
    put32(buf + 84u + 20u, 0x1000u);    /* p_memsz <= 8192 */
    put32(buf + 84u + 24u, (1u << 27)); /* p_flags */

    /* PHDR 2: hash segment (PT_NULL, flags & 0x07000000 == 0x02000000) */
    put32(buf + 116u + 0u, 0u);
    put32(buf + 116u + 4u, 0x100u);     /* p_offset */
    put32(buf + 116u + 16u, 0x180u);    /* p_filesz */
    put32(buf + 116u + 24u, 0x02000000u);

    memset(buf + 0x100u, 0x5au, 0x180u);
    memset(buf + 0x400u, 0xa5u, 0x200u);
    return 0x600u;
}

static size_t build_synth_ucode(uint8_t *buf, size_t cap, uint32_t tag, size_t dwords)
{
    size_t i;
    assert(cap >= 4u + dwords * 4u);
    put32(buf, 0u); /* 4-byte leading zero header skipped by adreno_get_firmware */
    for (i = 0u; i < dwords; ++i)
        put32(buf + 4u + i * 4u, tag ^ (uint32_t)(i * 0x01010101u));
    return 4u + dwords * 4u;
}

struct sim_dma_region {
    uint64_t pa;
    uint8_t *cpu;
    size_t   bytes;
};

struct sim_ring_gpu {
    uint32_t gpu[GG_A750_RING_GPU_BYTES / 4u];
    uint32_t gmu[GG_A750_RING_GMU_BYTES / 4u];
    uint32_t smmu[GG_A750_RING_SMMU_BYTES / 4u];
    struct sim_dma_region dma[8];
    unsigned dma_count;

    uint32_t last_executed_wptr;
    unsigned cp_init_seen;
    unsigned cp_sec_mode_seen;
    unsigned cp_nop_seen;
    unsigned cp_mem_write_seen;
    unsigned cp_wait_writes_seen;
    unsigned cp_event_write_seen;
    unsigned cp_ib1_seen;
    unsigned cp_ib1_mem_writes;
    unsigned cp_wait_for_me_seen;
    unsigned cp_wait_for_idle_seen;
    unsigned zap_calls;
    unsigned aperture_calls;
    unsigned checkpoints_seen;
    unsigned cb0_bbm_disables;
    unsigned cb0_resume_writes;
    unsigned cgc_triggered;
    unsigned rbbm_int0_gx_reads;
    unsigned secvid_direct_writes;
    unsigned total_writes;
    unsigned publish_calls;
    unsigned wptr_writes;
    unsigned lpac_slot_writes;
    unsigned gx_reads_after_fault;
    unsigned delay_100us_calls;
    unsigned ckpt_sqe_ao_ok;
    unsigned ckpt_sqe_flt_ao;
    unsigned ckpt_wptr_written;
    unsigned ckpt_poll_1ms;
    unsigned ckpt_poll_50ms;
    unsigned ckpt_poll_250ms;

    int fail_cgc;
    int fail_cp_init_timeout;
    int fail_zap;
    int fail_fence_timeout;
    int fail_ib1_drop_write;
    int inject_cp_hw_fault;
    int inject_cb0_smmu_fault;
    int inject_sqe_unhalt_smmu_fault;
    int inject_gx_collapse_on_wptr;
    int fault_active;
    int hold_busy_on_halt;
    int rptr_wr_en_active;
};

static uint8_t *sim_pa_to_cpu(struct sim_ring_gpu *s, uint64_t pa, size_t len)
{
    unsigned i;
    for (i = 0u; i < s->dma_count; ++i) {
        if (pa >= s->dma[i].pa && len <= s->dma[i].bytes &&
            pa - s->dma[i].pa <= s->dma[i].bytes - len) {
            return s->dma[i].cpu + (size_t)(pa - s->dma[i].pa);
        }
    }
    return NULL;
}

/* Real ARMv8 LPAE 32-bit 4 KiB stage-1 walk of CB0 TTBR0. */
static uint8_t *sim_cb0_translate(struct sim_ring_gpu *s, uint64_t iova, size_t len,
                                  int want_write, int want_exec, int is_priv)
{
    uint32_t cb0 = (uint32_t)GG_A750_SMMU_CB_BASE +
                   (uint32_t)GG_A750_SMMU_GPU_BANK * (uint32_t)GG_A750_SMMU_CB_STRIDE;
    uint64_t ttbr0 = (uint64_t)s->smmu[(cb0 + 0x20u) / 4u] |
                     ((uint64_t)s->smmu[(cb0 + 0x24u) / 4u] << 32);
    uint64_t root_pa = ttbr0 & UINT64_C(0x0000fffffffff000);
    uint64_t table_pa = root_pa;
    uint64_t leaf;
    uint64_t ap, xn, pa;
    unsigned level;

    if (iova >= UINT64_C(0x100000000) || (iova & 4095u) + len > 4096u)
        return NULL;

    for (level = 1u; level < 3u; ++level) {
        uint64_t *tbl = (uint64_t *)sim_pa_to_cpu(s, table_pa, 4096u);
        unsigned shift = 39u - 9u * level;
        size_t idx = (size_t)((iova >> shift) & (level == 1u ? 3u : 511u));
        uint64_t desc;
        if (!tbl)
            return NULL;
        desc = tbl[idx];
        if ((desc & 3u) != 3u)
            return NULL;
        table_pa = desc & UINT64_C(0x0000fffffffff000);
    }
    {
        uint64_t *l3 = (uint64_t *)sim_pa_to_cpu(s, table_pa, 4096u);
        if (!l3)
            return NULL;
        leaf = l3[(size_t)((iova >> 12) & 511u)];
    }
    if ((leaf & 3u) != 3u)
        return NULL;
    if ((leaf & (1u << 10)) == 0u) /* AF */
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

static uint32_t *sim_win_ptr(struct sim_ring_gpu *s, unsigned win, uint32_t off, uint32_t width)
{
    uint32_t limit = 0u;
    uint32_t *base = NULL;
    switch (win) {
    case GG_A750_RING_WIN_GPU:  base = s->gpu;  limit = GG_A750_RING_GPU_BYTES;  break;
    case GG_A750_RING_WIN_GMU:  base = s->gmu;  limit = GG_A750_RING_GMU_BYTES;  break;
    case GG_A750_RING_WIN_SMMU: base = s->smmu; limit = GG_A750_RING_SMMU_BYTES; break;
    default: return NULL;
    }
    if ((off & (width - 1u)) || off > limit - width)
        return NULL;
    return base + (off / 4u);
}

static void sim_cp_execute(struct sim_ring_gpu *s)
{
    uint32_t wptr = s->gpu[GG_A750_W_CP_RB_WPTR];
    uint32_t rptr = s->gpu[GG_A750_W_CP_RB_RPTR];
    uint64_t rb_base = (uint64_t)s->gpu[GG_A750_W_CP_RB_BASE] |
                       ((uint64_t)s->gpu[GG_A750_W_CP_RB_BASE_HI] << 32);
    uint64_t sqe_base = (uint64_t)s->gpu[GG_A750_W_CP_SQE_INSTR_BASE_LO] |
                        ((uint64_t)s->gpu[GG_A750_W_CP_SQE_INSTR_BASE_HI] << 32);
    uint64_t rptr_addr = (uint64_t)s->gpu[GG_A750_W_CP_RB_RPTR_ADDR_LO] |
                         ((uint64_t)s->gpu[GG_A750_W_CP_RB_RPTR_ADDR_HI] << 32);
    uint32_t cb0 = (uint32_t)GG_A750_SMMU_CB_BASE +
                   (uint32_t)GG_A750_SMMU_GPU_BANK * (uint32_t)GG_A750_SMMU_CB_STRIDE;

    if (s->gpu[GG_A750_W_CP_SQE_CNTL] != (uint32_t)GG_A750_RING_SQE_RUN)
        return;

    /* Verify SQE instruction base is executable in CB0 */
    assert(sim_cb0_translate(s, sqe_base, 4u, 0, 1, 1) != NULL);
    if (s->gpu[GG_A750_W_CP_AQE_INSTR_BASE_LO_0] != 0u) {
        uint64_t aqe_base = (uint64_t)s->gpu[GG_A750_W_CP_AQE_INSTR_BASE_LO_0] |
                            ((uint64_t)s->gpu[GG_A750_W_CP_AQE_INSTR_BASE_HI_0] << 32);
        uint64_t aqe1_base = (uint64_t)s->gpu[GG_A750_W_CP_AQE_INSTR_BASE_LO_1] |
                             ((uint64_t)s->gpu[GG_A750_W_CP_AQE_INSTR_BASE_HI_1] << 32);
        assert(sim_cb0_translate(s, aqe_base, 4u, 0, 1, 1) != NULL);
        assert(aqe1_base == aqe_base);
    }

    while (rptr != wptr) {
        /* RB0 is mapped RW for both privileged and unprivileged accesses */
        uint8_t *p = sim_cb0_translate(s, rb_base + (uint64_t)rptr * 4u, 4u, 0, 0, 0);
        uint32_t hdr, op, cnt, p_cnt, p_op;
        assert(p != NULL);
        assert(sim_cb0_translate(s, rb_base + (uint64_t)rptr * 4u, 4u, 0, 0, 1) == p);
        memcpy(&hdr, p, 4u);
        assert((hdr >> 28) == 0x7u);
        cnt = hdr & 0x7fffu;
        p_cnt = (hdr >> 15) & 1u;
        op = (hdr >> 16) & 0x7fu;
        p_op = (hdr >> 23) & 1u;
        assert(((popcnt32(cnt) + p_cnt) & 1u) == 1u);
        assert(((popcnt32(op) + p_op) & 1u) == 1u);

        if (op == (uint32_t)GG_PM4_CP_ME_INIT && s->fail_cp_init_timeout) {
            s->gmu[(GG_A750_W_AO_GPU_CX_BUSY_STATUS * 4u - GG_A750_GMU_FIRST) / 4u] =
                GG_A750_RING_GPU_BUSY_BIT;
            s->gpu[GG_A750_W_CP_SQE_STAT_DATA] = 0x00000123u;
            return;
        }
        if (op == (uint32_t)GG_PM4_CP_MEM_WRITE) {
            if (s->fail_fence_timeout) {
                s->gmu[(GG_A750_W_AO_GPU_CX_BUSY_STATUS * 4u - GG_A750_GMU_FIRST) / 4u] =
                    GG_A750_RING_GPU_BUSY_BIT;
                return;
            }
            if (s->inject_cp_hw_fault) {
                s->gmu[(GG_A750_W_GMU_RBBM_INT_UNMASKED * 4u - GG_A750_GMU_FIRST) / 4u] |= (1u << 9);
                s->gpu[GG_A750_W_CP_INTERRUPT_STATUS] = (1u << 0) | (1u << 2) | (1u << 4);
                s->gpu[GG_A750_W_CP_HW_FAULT] = 0x0000cafeu;
                s->gpu[GG_A750_W_CP_PROTECT_STATUS] = (1u << 20) | 0x00800u;
                s->gpu[GG_A750_W_CP_SQE_STAT_DATA] = 0xdead003du;
                return;
            }
            if (s->inject_cb0_smmu_fault) {
                uint64_t bad_far = GG_A750_RING_IOVA_FENCE + GG_A750_RING_OFF_FENCE;
                s->smmu[(cb0 + 0x58u) / 4u] = 0x40000002u; /* TF | SS (bit 30 stalled) */
                s->smmu[(cb0 + 0x60u) / 4u] = (uint32_t)(bad_far & 0xffffffffu);
                s->smmu[(cb0 + 0x64u) / 4u] = (uint32_t)(bad_far >> 32);
                s->smmu[(cb0 + 0x68u) / 4u] = 0x00aa00bbu;
                s->smmu[(cb0 + 0x6cu) / 4u] = 0x00000010u;
                s->gpu[GG_A750_W_RBBM_STATUS3] = (1u << 24);
                s->fault_active = 1;
                return;
            }
        }

        /* Decode payload words */
        {
            uint32_t args[8];
            uint32_t k;
            assert(cnt <= 8u);
            for (k = 0u; k < cnt; ++k) {
                uint32_t idx = (rptr + 1u + k) & ((uint32_t)GG_A750_RING_RB0_DWORDS - 1u);
                uint8_t *ap = sim_cb0_translate(s, rb_base + (uint64_t)idx * 4u, 4u, 0, 0, 1);
                assert(ap != NULL);
                memcpy(&args[k], ap, 4u);
            }

            if (op == (uint32_t)GG_PM4_CP_ME_INIT) {
                uint64_t pwrup_iova;
                uint8_t *pwrup_ptr;
                uint32_t lock_words[4u + (uint32_t)GG_A750_RING_PWRUP_ENTRIES * 2u];
                unsigned e;
                assert(cnt == 7u);
                assert(args[0] == (uint32_t)GG_PM4_ME_INIT_MASK_A7XX);
                assert(args[6] == GG_A750_RING_PWRUP_LEN_FLAG);
                pwrup_iova = (uint64_t)args[4] | ((uint64_t)args[5] << 32);
                assert(pwrup_iova == (uint64_t)GG_A750_RING_IOVA_PWRUP);
                pwrup_ptr = sim_cb0_translate(s, pwrup_iova, sizeof(lock_words), 1, 0, 1);
                assert(pwrup_ptr != NULL);
                memcpy(lock_words, pwrup_ptr, sizeof(lock_words));
                assert(lock_words[0] == 0u && lock_words[1] == 0u && lock_words[2] == 0u);
                assert(lock_words[3] == ((uint32_t)GG_A750_RING_PWRUP_ENTRIES << 8));
                for (e = 0u; e < (unsigned)GG_A750_RING_PWRUP_ENTRIES; ++e) {
                    uint32_t reg_w = lock_words[4u + e * 2u];
                    uint32_t reg_v = lock_words[5u + e * 2u];
                    assert(reg_w < (GG_A750_RING_GPU_BYTES / 4u));
                    assert(reg_v == s->gpu[reg_w]);
                }
                s->cp_init_seen++;
            } else if (op == (uint32_t)GG_PM4_CP_SET_SECURE_MODE) {
                assert(cnt == 1u && args[0] == 0u);
                s->gpu[GG_A750_W_RBBM_SECVID_TRUST_CNTL] = 0u;
                s->cp_sec_mode_seen++;
            } else if (op == (uint32_t)GG_PM4_CP_NOP) {
                s->cp_nop_seen++;
            } else if (op == (uint32_t)GG_PM4_CP_MEM_WRITE) {
                uint64_t dst_iova;
                uint8_t *dst;
                assert(cnt == 3u || cnt == 4u);
                dst_iova = (uint64_t)args[0] | ((uint64_t)args[1] << 32);
                dst = sim_cb0_translate(s, dst_iova, cnt == 4u ? 8u : 4u, 1, 0, 1);
                assert(dst != NULL);
                memcpy(dst, &args[2], 4u);
                if (cnt == 4u)
                    memcpy(dst + 4u, &args[3], 4u);
                s->cp_mem_write_seen++;
            } else if (op == (uint32_t)GG_PM4_CP_WAIT_MEM_WRITES) {
                assert(cnt == 0u);
                s->cp_wait_writes_seen++;
            } else if (op == (uint32_t)GGU_PM4_CP_WAIT_FOR_ME) {
                assert(cnt == 0u);
                s->cp_wait_for_me_seen++;
            } else if (op == (uint32_t)GGU_PM4_CP_WAIT_FOR_IDLE) {
                assert(cnt == 0u);
                s->cp_wait_for_idle_seen++;
            } else if (op == (uint32_t)GGU_PM4_CP_INDIRECT_BUFFER) {
                uint64_t ib_iova = (uint64_t)args[0] | ((uint64_t)args[1] << 32);
                uint32_t ib_dw = args[2], ib_pos = 0u;
                assert(cnt == 3u && (ib_iova & 3u) == 0u && ib_dw > 0u);
                s->cp_ib1_seen++;
                while (ib_pos < ib_dw) {
                    /* Verify unprivileged CB0 read permission for IB1 fetch */
                    uint8_t *ip = sim_cb0_translate(s, ib_iova + (uint64_t)ib_pos * 4u, 4u, 0, 0, 0);
                    uint32_t ihdr, iop, icnt, ip_cnt, ip_op, ik;
                    uint32_t iargs[8];
                    assert(ip != NULL);
                    memcpy(&ihdr, ip, 4u);
                    assert((ihdr >> 28) == 0x7u);
                    icnt = ihdr & 0x7fffu;
                    ip_cnt = (ihdr >> 15) & 1u;
                    iop = (ihdr >> 16) & 0x7fu;
                    ip_op = (ihdr >> 23) & 1u;
                    assert(((popcnt32(icnt) + ip_cnt) & 1u) == 1u);
                    assert(((popcnt32(iop) + ip_op) & 1u) == 1u);
                    assert(icnt <= 8u && ib_pos + 1u + icnt <= ib_dw);
                    for (ik = 0u; ik < icnt; ++ik) {
                        uint8_t *iap = sim_cb0_translate(
                            s, ib_iova + (uint64_t)(ib_pos + 1u + ik) * 4u, 4u, 0, 0, 0);
                        assert(iap != NULL);
                        memcpy(&iargs[ik], iap, 4u);
                    }
                    if (iop == (uint32_t)GG_PM4_CP_MEM_WRITE) {
                        uint64_t dst_iova = (uint64_t)iargs[0] | ((uint64_t)iargs[1] << 32);
                        /* Verify unprivileged CB0 write permission from IB1 */
                        uint8_t *dst = sim_cb0_translate(s, dst_iova, 4u, 1, 0, 0);
                        assert(icnt == 3u && dst != NULL);
                        if (!s->fail_ib1_drop_write || s->cp_ib1_mem_writes < 2u)
                            memcpy(dst, &iargs[2], 4u);
                        s->cp_ib1_mem_writes++;
                    } else if (iop == (uint32_t)GG_PM4_CP_NOP) {
                        s->cp_nop_seen++;
                    } else if (iop == (uint32_t)GG_PM4_CP_WAIT_MEM_WRITES) {
                        assert(icnt == 0u);
                        s->cp_wait_writes_seen++;
                    } else {
                        assert(0 && "unexpected IB1 opcode");
                    }
                    ib_pos += 1u + icnt;
                }
                assert(ib_pos == ib_dw);
            } else if (op == (uint32_t)GG_PM4_CP_EVENT_WRITE7) {
                uint64_t dst_iova;
                uint8_t *dst;
                assert(cnt == 4u);
                assert(args[0] == ((uint32_t)GG_PM4_EVENT_CACHE_CLEAN | (uint32_t)GG_PM4_EVENT_WRITE_ENABLED));
                dst_iova = (uint64_t)args[1] | ((uint64_t)args[2] << 32);
                /* Verify unprivileged write permission also works for RB/UCHE event write */
                dst = sim_cb0_translate(s, dst_iova, 4u, 1, 0, 0);
                assert(dst != NULL);
                memcpy(dst, &args[3], 4u);
                s->cp_event_write_seen++;
            }
        }

        rptr = (rptr + 1u + cnt) & ((uint32_t)GG_A750_RING_RB0_DWORDS - 1u);
    }

    s->gpu[GG_A750_W_CP_RB_RPTR] = rptr;
    s->last_executed_wptr = rptr;
    /* Hardware APRIV RPTR shadow writeback */
    if ((s->gpu[GG_A750_W_CP_RB_CNTL] & (1u << 27)) == 0u) {
        uint8_t *rp = sim_cb0_translate(s, rptr_addr, 4u, 1, 0, 1);
        assert(rp != NULL);
        memcpy(rp, &rptr, 4u);
    }
    s->gmu[(GG_A750_W_AO_GPU_CX_BUSY_STATUS * 4u - GG_A750_GMU_FIRST) / 4u] = 0u;
}

static int sim_read32(void *cookie, unsigned win, uint32_t off, uint32_t *val)
{
    struct sim_ring_gpu *s = (struct sim_ring_gpu *)cookie;
    uint32_t *p = sim_win_ptr(s, win, off, 4u);
    if (!p)
        return 1;
    if (win == GG_A750_RING_WIN_GPU) {
        if ((off / 4u) == 0x201u)
            s->rbbm_int0_gx_reads++;
        if (s->fault_active)
            s->gx_reads_after_fault++;
    }
    *val = *p;
    return 0;
}

static int sim_write32(void *cookie, unsigned win, uint32_t off, uint32_t val)
{
    struct sim_ring_gpu *s = (struct sim_ring_gpu *)cookie;
    uint32_t *p = sim_win_ptr(s, win, off, 4u);
    if (!p)
        return 1;
    s->total_writes++;

    if (win == GG_A750_RING_WIN_SMMU) {
        uint32_t cb0 = (uint32_t)GG_A750_SMMU_CB_BASE +
                       (uint32_t)GG_A750_SMMU_GPU_BANK * (uint32_t)GG_A750_SMMU_CB_STRIDE;
        if (off == cb0 + 0x00u) {
            if (val == 0u)
                s->cb0_bbm_disables++;
            *p = (val == 0x1127u) ? 0x127u : (val == 0x1027u) ? 0x27u : val;
            return 0;
        }
        if (off == (uint32_t)GG_A750_SMMU_SMR_BASE + 4u * (uint32_t)GG_A750_RING_LPAC_SLOT &&
            val == (0x80000000u | (uint32_t)GG_A750_RING_LPAC_SID)) {
            s->lpac_slot_writes++;
        }
        if (off == cb0 + 0x08u && val == 1u) {
            s->cb0_resume_writes++;
            *p = val;
            return 0;
        }
        if (off == cb0 + 0x20u || off == cb0 + 0x24u || off == cb0 + 0x28u || off == cb0 + 0x2cu) {
            /* Enforce break-before-make: CB0 must be disabled when writing TTBR0/TTBR1 */
            assert((s->smmu[cb0 / 4u] & 1u) == 0u);
            *p = val;
            return 0;
        }
        if (off == cb0 + 0x58u) {
            *p &= ~val;
            return 0;
        }
        if (off == cb0 + 0x7f0u) {
            s->smmu[(cb0 + 0x7f4u) / 4u] = 0u;
            return 0;
        }
        *p = val;
        return 0;
    }

    if (win == GG_A750_RING_WIN_GPU) {
        uint32_t word = off / 4u;
        if (word == (uint32_t)GG_A750_W_RBBM_INT_CLEAR_CMD) {
            s->gmu[(GG_A750_W_GMU_RBBM_INT_UNMASKED * 4u - GG_A750_GMU_FIRST) / 4u] &= ~val;
            return 0;
        }
        if (word == (uint32_t)GG_A750_W_RBBM_CGC_P2S_TRIG_CMD) {
            s->cgc_triggered = 1u;
            if (!s->fail_cgc)
                s->gpu[GG_A750_W_RBBM_CGC_P2S_STATUS] = 1u;
            return 0;
        }
        /* Verify NO UBWC/UCHE/GBIF/PROTECT/TSB write happens after CGC clock gating is enabled */
        if (s->cgc_triggered) {
            assert(word == (uint32_t)GG_A750_W_RBBM_CLOCK_CNTL_GLOBAL ||
                   word == (uint32_t)GG_A750_W_RBBM_SECVID_TRUST_CNTL ||
                   (word >= 0x800u && word <= 0xb78u));
        }
        if (word == (uint32_t)GG_A750_W_CP_RB_CNTL) {
            s->rptr_wr_en_active = (val & (1u << 31)) ? 1 : 0;
            *p = val;
            return 0;
        }
        if (word == (uint32_t)GG_A750_W_CP_RB_RPTR) {
            if (s->rptr_wr_en_active)
                *p = val;
            return 0;
        }
        if (word == (uint32_t)GG_A750_W_RBBM_SECVID_TRUST_CNTL) {
            s->secvid_direct_writes++;
            *p = val;
            return 0;
        }
        if (word == (uint32_t)GG_A750_W_CP_SQE_CNTL) {
            *p = val;
            if (val == (uint32_t)GG_A750_RING_SQE_RUN && s->inject_sqe_unhalt_smmu_fault) {
                uint32_t cb0 = (uint32_t)GG_A750_SMMU_CB_BASE +
                               (uint32_t)GG_A750_SMMU_GPU_BANK * (uint32_t)GG_A750_SMMU_CB_STRIDE;
                s->smmu[(cb0 + 0x58u) / 4u] = 0x00000002u; /* TF (terminate mode, HUPCF=1) */
                s->smmu[(cb0 + 0x60u) / 4u] = GG_A750_RING_IOVA_SQE;
                s->smmu[(cb0 + 0x64u) / 4u] = 0u;
                s->smmu[(cb0 + 0x68u) / 4u] = 0x00110022u;
                s->smmu[(cb0 + 0x6cu) / 4u] = 0x00000001u;
                s->fault_active = 1;
            }
            if (val == (uint32_t)GG_A750_RING_SQE_HALT && !s->hold_busy_on_halt)
                s->gmu[(GG_A750_W_AO_GPU_CX_BUSY_STATUS * 4u - GG_A750_GMU_FIRST) / 4u] = 0u;
            return 0;
        }
        *p = val;
        if (word == (uint32_t)GG_A750_W_CP_RB_WPTR) {
            if (val != 0u)
                s->wptr_writes++;
            if (val != 0u && s->inject_gx_collapse_on_wptr) {
                s->gmu[(GG_A750_W_GFX_PWR_CLK * 4u - GG_A750_GMU_FIRST) / 4u] = 3u;
                s->gmu[(GG_A750_W_AHB_FENCE_CTRL * 4u - GG_A750_GMU_FIRST) / 4u] = 1u;
                s->fault_active = 1;
                return 0;
            }
            sim_cp_execute(s);
        }
        return 0;
    }

    *p = val;
    return 0;
}

static int sim_read64(void *cookie, unsigned win, uint32_t off, uint64_t *val)
{
    uint32_t lo = 0u, hi = 0u;
    if (sim_read32(cookie, win, off, &lo) || sim_read32(cookie, win, off + 4u, &hi))
        return 1;
    *val = (uint64_t)lo | ((uint64_t)hi << 32);
    return 0;
}

static int sim_write64(void *cookie, unsigned win, uint32_t off, uint64_t val)
{
    if (sim_write32(cookie, win, off, (uint32_t)(val & 0xffffffffu)) ||
        sim_write32(cookie, win, off + 4u, (uint32_t)(val >> 32)))
        return 1;
    return 0;
}

static int sim_barrier(void *cookie) { (void)cookie; return 0; }
static int sim_delay_us(void *cookie, unsigned us)
{
    struct sim_ring_gpu *s = (struct sim_ring_gpu *)cookie;
    if (us == 100u)
        s->delay_100us_calls++;
    return 0;
}
static int sim_publish(void *cookie, const void *ptr, size_t bytes)
{
    struct sim_ring_gpu *s = (struct sim_ring_gpu *)cookie;
    if (!ptr || !bytes)
        return 0;
    s->publish_calls++;
    return 1;
}

static int sim_zap_load(void *cookie, int *zap_rc)
{
    struct sim_ring_gpu *s = (struct sim_ring_gpu *)cookie;
    s->zap_calls++;
    if (s->fail_zap) {
        *zap_rc = -12;
        return -12;
    }
    *zap_rc = 0;
    return 0;
}

static int sim_aperture(void *cookie, int *scm_rc)
{
    struct sim_ring_gpu *s = (struct sim_ring_gpu *)cookie;
    s->aperture_calls++;
    *scm_rc = 0;
    return 0;
}

static void sim_checkpoint(void *cookie, const char *stage, uint32_t a, uint32_t b)
{
    struct sim_ring_gpu *s = (struct sim_ring_gpu *)cookie;
    assert(stage != NULL && stage[0] != '\0');
    (void)a;
    (void)b;
    if (strcmp(stage, "sqe_ao_ok") == 0)
        s->ckpt_sqe_ao_ok++;
    else if (strcmp(stage, "sqe_flt_ao") == 0)
        s->ckpt_sqe_flt_ao++;
    else if (strcmp(stage, "wptr_written") == 0)
        s->ckpt_wptr_written++;
    else if (strcmp(stage, "poll_ao_1ms") == 0)
        s->ckpt_poll_1ms++;
    else if (strcmp(stage, "poll_ao_50ms") == 0)
        s->ckpt_poll_50ms++;
    else if (strcmp(stage, "poll_ao_250ms") == 0)
        s->ckpt_poll_250ms++;
    s->checkpoints_seen++;
}

static void sim_init_post_g3(struct sim_ring_gpu *s, uint64_t prev_gpu_root_pa)
{
    uint32_t cb0 = (uint32_t)GG_A750_SMMU_CB_BASE +
                   (uint32_t)GG_A750_SMMU_GPU_BANK * (uint32_t)GG_A750_SMMU_CB_STRIDE;
    uint32_t cb2 = (uint32_t)GG_A750_SMMU_CB_BASE +
                   (uint32_t)GG_A750_SMMU_GMU_BANK * (uint32_t)GG_A750_SMMU_CB_STRIDE;
    memset(s, 0, sizeof(*s));
    /* Live post-G3 SMMU state */
    s->smmu[GG_A750_SMMU_ID0 / 4u] = GG_A750_SMMU_ID0_SM8650;
    s->smmu[GG_A750_SMMU_GFSR / 4u] = 0u;
    s->smmu[(GG_A750_SMMU_SMR_BASE + 4u * GG_A750_SMMU_GPU_SLOT) / 4u] =
        0x80000000u | (uint32_t)GG_A750_SMMU_GPU_SID;
    s->smmu[(GG_A750_SMMU_S2CR_BASE + 4u * GG_A750_SMMU_GPU_SLOT) / 4u] =
        (uint32_t)GG_A750_SMMU_GPU_BANK;
    /* Slot 2 unused FAULT (matching SM8650 post-G3 state, ready for LPAC SID 1 -> CB0) */
    s->smmu[(GG_A750_SMMU_SMR_BASE + 4u * GG_A750_RING_LPAC_SLOT) / 4u] = 0u;
    s->smmu[(GG_A750_SMMU_S2CR_BASE + 4u * GG_A750_RING_LPAC_SLOT) / 4u] = 0x20000u;
    s->smmu[cb0 / 4u] = 0x27u;
    s->smmu[(cb0 + 0x04u) / 4u] = GG_A750_SMMU_GPU_ACTLR;
    s->smmu[(cb0 + 0x20u) / 4u] = (uint32_t)(prev_gpu_root_pa & 0xffffffffu);
    s->smmu[(cb0 + 0x24u) / 4u] = (uint32_t)(prev_gpu_root_pa >> 32) | ((uint32_t)GG_A750_SMMU_GPU_ASID << 16);
    s->smmu[(cb0 + 0x30u) / 4u] = 0x80802020u;
    s->smmu[cb2 / 4u] = 0x27u;

    /* Live post-G3 GMU state (CM3 running, FW ready, GX ON, AHB ALLOW) */
    s->gmu[(GG_A750_W_CM3_SYSRESET * 4u - GG_A750_GMU_FIRST) / 4u] = 0u;
    s->gmu[(GG_A750_W_CM3_FW_INIT * 4u - GG_A750_GMU_FIRST) / 4u] = GG_A750_FW_INIT_OK;
    s->gmu[(GG_A750_W_GFX_PWR_CLK * 4u - GG_A750_GMU_FIRST) / 4u] = 0u;
    s->gmu[(GG_A750_W_AHB_FENCE_CTRL * 4u - GG_A750_GMU_FIRST) / 4u] = 0u;

    /* Live post-G3 GX state (RBBM_STATUS valid, SQE halted, dirty GBIF_HALT & TSB to verify reset) */
    s->gpu[GG_A750_W_RBBM_STATUS] = 0x00000010u;
    s->gpu[GG_A750_W_CP_SQE_CNTL] = 0u;
    s->gpu[GG_A750_W_RBBM_GBIF_HALT] = 1u;
    s->gpu[GG_A750_W_RBBM_SECVID_TSB_BASE_LO] = 0xdeadbeefu;
    s->gpu[GG_A750_W_RBBM_SECVID_TSB_SIZE] = 0x12340000u;
}

static void sim_register_dma(struct sim_ring_gpu *s, uint64_t pa, void *cpu, size_t bytes)
{
    assert(s->dma_count < 8u);
    s->dma[s->dma_count].pa = pa;
    s->dma[s->dma_count].cpu = (uint8_t *)cpu;
    s->dma[s->dma_count].bytes = bytes;
    s->dma_count++;
}

static void test_pm4_odd_parity(void)
{
    uint32_t op, cnt;
    /* Exact verified headers */
    assert(gg_a750_pm4_pkt7(GG_PM4_CP_NOP, 1u)             == 0x70100001u);
    assert(gg_a750_pm4_pkt7(GG_PM4_CP_MEM_WRITE, 3u)       == 0x703d8003u);
    assert(gg_a750_pm4_pkt7(GG_PM4_CP_WAIT_MEM_WRITES, 0u) == 0x70928000u);
    assert(gg_a750_pm4_pkt7(GG_PM4_CP_THREAD_CONTROL, 1u)  == 0x70970001u);
    assert(gg_a750_pm4_pkt7(GG_PM4_CP_EVENT_WRITE7, 4u)    == 0x70460004u);
    assert(gg_a750_pm4_pkt7(GG_PM4_CP_ME_INIT, 7u)         == 0x70c80007u);
    assert(gg_a750_pm4_pkt7(GG_PM4_CP_SET_SECURE_MODE, 1u) == 0x70e60001u);

    for (op = 0u; op < 128u; ++op) {
        for (cnt = 0u; cnt < 64u; ++cnt) {
            uint32_t h = gg_a750_pm4_pkt7(op, cnt);
            assert((h >> 28) == 0x7u);
            assert((h & 0x7fffu) == cnt);
            assert(((h >> 16) & 0x7fu) == op);
            assert(((popcnt32(cnt) + ((h >> 15) & 1u)) & 1u) == 1u);
            assert(((popcnt32(op) + ((h >> 23) & 1u)) & 1u) == 1u);
        }
    }
}

static uint8_t *load_file(const char *path, size_t *size_out)
{
    FILE *f = fopen(path, "rb");
    long sz;
    uint8_t *buf;
    assert(f != NULL);
    assert(fseek(f, 0, SEEK_END) == 0);
    sz = ftell(f);
    assert(sz > 0);
    assert(fseek(f, 0, SEEK_SET) == 0);
    buf = (uint8_t *)malloc((size_t)sz);
    assert(buf != NULL);
    assert(fread(buf, 1u, (size_t)sz, f) == (size_t)sz);
    fclose(f);
    *size_out = (size_t)sz;
    return buf;
}

int main(int argc, char **argv)
{
    static uint8_t table_buf[0x4000] __attribute__((aligned(4096)));
    static uint8_t sqe_buf[0x20000] __attribute__((aligned(4096)));
    static uint8_t aqe_buf[0x10000] __attribute__((aligned(4096)));
    static uint8_t rb0_buf[0x8000] __attribute__((aligned(4096)));
    static uint8_t fence_buf[0x4000] __attribute__((aligned(4096)));
    static uint8_t sqe_fw[0x4004];
    static uint8_t aqe_fw[0x2004];
    static uint8_t zap_fw[0x1000];
    struct sim_ring_gpu *sim;
    struct gg_a750_ring_ops ops;
    struct gg_a750_ring_config cfg;
    struct gg_a750_ring_result res;
    size_t sqe_fw_len, aqe_fw_len, zap_fw_len;
    const uint64_t prev_root = 0x8cb738000ULL;
    const uint32_t cb0 = (uint32_t)GG_A750_SMMU_CB_BASE +
                         (uint32_t)GG_A750_SMMU_GPU_BANK * (uint32_t)GG_A750_SMMU_CB_STRIDE;

    /* 1. PM4 Type-7 odd-parity verification */
    test_pm4_odd_parity();

    sqe_fw_len = build_synth_ucode(sqe_fw, sizeof(sqe_fw), 0x01520181u, 1024u);
    aqe_fw_len = build_synth_ucode(aqe_fw, sizeof(aqe_fw), 0x01520023u, 512u);
    zap_fw_len = build_synth_zap_elf(zap_fw, sizeof(zap_fw));

    sim = (struct sim_ring_gpu *)calloc(1u, sizeof(*sim));
    assert(sim != NULL);

    memset(&ops, 0, sizeof(ops));
    ops.cookie = sim;
    ops.read32 = sim_read32;
    ops.write32 = sim_write32;
    ops.read64 = sim_read64;
    ops.write64 = sim_write64;
    ops.barrier = sim_barrier;
    ops.delay_us = sim_delay_us;
    ops.cache_publish = sim_publish;
    ops.zap_load = sim_zap_load;
    ops.smmu_aperture = sim_aperture;
    ops.checkpoint = sim_checkpoint;

    memset(&cfg, 0, sizeof(cfg));
    cfg.prev_gpu_root_pa = prev_root;
    cfg.table_cpu = table_buf; cfg.table_pa = 0x8d0000000ULL; cfg.table_bytes = sizeof(table_buf);
    cfg.sqe_cpu   = sqe_buf;   cfg.sqe_pa   = 0x8d0010000ULL; cfg.sqe_buf_bytes = sizeof(sqe_buf);
    cfg.aqe_cpu   = aqe_buf;   cfg.aqe_pa   = 0x8d0040000ULL; cfg.aqe_buf_bytes = sizeof(aqe_buf);
    cfg.rb0_cpu   = rb0_buf;   cfg.rb0_pa   = 0x8d0060000ULL; cfg.rb0_bytes = sizeof(rb0_buf);
    cfg.fence_cpu = fence_buf; cfg.fence_pa = 0x8d0070000ULL; cfg.fence_bytes = sizeof(fence_buf);
    cfg.sqe_fw = sqe_fw; cfg.sqe_fw_bytes = sqe_fw_len;
    cfg.aqe_fw = aqe_fw; cfg.aqe_fw_bytes = aqe_fw_len;
    cfg.zap_fw = zap_fw; cfg.zap_fw_bytes = zap_fw_len;

    /* 2. Full happy path (secvid_trust == 0): CB0 ArmSmmu4K walk + CP_ME_INIT + CP_MEM_WRITE 0xA750BEEF */
    sim_init_post_g3(sim, prev_root);
    sim_register_dma(sim, cfg.table_pa, table_buf, sizeof(table_buf));
    sim_register_dma(sim, cfg.sqe_pa, sqe_buf, sizeof(sqe_buf));
    sim_register_dma(sim, cfg.aqe_pa, aqe_buf, sizeof(aqe_buf));
    sim_register_dma(sim, cfg.rb0_pa, rb0_buf, sizeof(rb0_buf));
    sim_register_dma(sim, cfg.fence_pa, fence_buf, sizeof(fence_buf));

    assert(gg_a750_ring_run(&ops, &cfg, &res) == GG_A750_RING_OK);
    assert(res.phase == GG_A750_RING_PH_DONE);
    assert(res.zap_plan_valid == 1u && res.zap_load_bytes == 0x200u && res.zap_mem_bytes == 0x1000u);
    assert(res.zap_mode == GG_A750_RING_ZAP_NOT_NEEDED && sim->zap_calls == 0u);
    assert(res.table_pages == 3u && res.leaf_pages == (1u + 1u + 8u + 2u));
    assert(res.cb0_switched == 1u && res.cb0_restored == 1u);
    assert(res.gx_regs_programmed == 107u && res.cgc_txdone == 1u && res.sqe_unhalted == 1u && res.cp_init_done == 1u);
    assert(res.cb0_sctlr == 0x127u && res.cb0_tcr == 0x80802020u && res.cb0_actlr == GG_A750_SMMU_GPU_ACTLR);
    assert(res.lpac_sid_routed == 2u && sim->lpac_slot_writes == 1u);
    assert(sim->smmu[(GG_A750_SMMU_SMR_BASE + 4u * GG_A750_RING_LPAC_SLOT) / 4u] == 0u);
    assert(sim->smmu[(GG_A750_SMMU_S2CR_BASE + 4u * GG_A750_RING_LPAC_SLOT) / 4u] == 0x20000u);
    assert(sim->smmu[cb0 / 4u] == 0x27u);
    assert(sim->gpu[GG_A750_W_RBBM_GBIF_HALT] == 0u && sim->gpu[GG_A750_W_CP_AHB_CNTL] == 1u &&
           sim->gpu[GG_A750_W_RBBM_PERFCTR_CNTL] == 1u && sim->gpu[GG_A750_W_RBBM_NC_MODE_CNTL] == 1u &&
           sim->gpu[GG_A750_W_RBBM_SECVID_TSB_BASE_LO] == 0u && sim->gpu[GG_A750_W_RBBM_SECVID_TSB_SIZE] == 0u);
    assert(sim->ckpt_sqe_ao_ok == 1u && sim->ckpt_wptr_written == 2u);
    assert(sim->rbbm_int0_gx_reads == 0u && sim->cb0_bbm_disables == 2u &&
           sim->aperture_calls == 1u && sim->checkpoints_seen >= 14u);
    assert(res.cp_init_rptr == 10u);
    assert(res.wptr_submitted == 25u && res.rptr_observed == 25u && res.rptr_shadow == 25u);
    assert(res.rptr_shadow_ok == 1u);
    assert(res.fence_val == GG_A750_RING_FENCE_MAGIC && res.fence_ok == 1u);
    assert(res.event_ts_val == GG_A750_RING_EVENT_TS_MAGIC && res.event_ts_ok == 1u);
    assert(res.cp_halted == 1u && res.rolled_back == 0u);
    assert(sim->cp_init_seen == 1u && sim->cp_nop_seen == 1u && sim->cp_mem_write_seen == 1u &&
           sim->cp_wait_writes_seen == 2u && sim->cp_event_write_seen == 1u);
    /* Verify SQE payload copied skipping the 4-byte header word */
    assert(memcmp(sqe_buf, sqe_fw + 4u, sqe_fw_len - 4u) == 0);
    assert(memcmp(aqe_buf, aqe_fw + 4u, aqe_fw_len - 4u) == 0);
    /* Verify CP halted and CB0 TTBR0 restored to prev_root / ASID 0x752 */
    assert(sim->gpu[GG_A750_W_CP_SQE_CNTL] == GG_A750_RING_SQE_HALT);
    assert(((uint64_t)sim->smmu[(cb0 + 0x20u) / 4u] | ((uint64_t)sim->smmu[(cb0 + 0x24u) / 4u] << 32)) ==
           (((uint64_t)GG_A750_SMMU_GPU_ASID << 48) | prev_root));
    assert(sim->gmu[(GG_A750_W_GMU_PWR_COL_KEEPALIVE * 4u - GG_A750_GMU_FIRST) / 4u] == 0u);

    /* 3. Full ZAP PAS 13 path (secvid_trust_before == 1 -> PAS 13 -> CP_SET_SECURE_MODE(0) -> 0xA750BEEF) */
    sim_init_post_g3(sim, prev_root);
    sim->gpu[GG_A750_W_RBBM_SECVID_TRUST_CNTL] = 1u;
    sim_register_dma(sim, cfg.table_pa, table_buf, sizeof(table_buf));
    sim_register_dma(sim, cfg.sqe_pa, sqe_buf, sizeof(sqe_buf));
    sim_register_dma(sim, cfg.aqe_pa, aqe_buf, sizeof(aqe_buf));
    sim_register_dma(sim, cfg.rb0_pa, rb0_buf, sizeof(rb0_buf));
    sim_register_dma(sim, cfg.fence_pa, fence_buf, sizeof(fence_buf));

    assert(gg_a750_ring_run(&ops, &cfg, &res) == GG_A750_RING_OK);
    assert(res.secvid_trust_before == 1u && res.secvid_trust_after == 0u);
    assert(res.zap_mode == GG_A750_RING_ZAP_PAS13 && res.zap_authenticated == 1u);
    assert(sim->zap_calls == 1u && sim->cp_sec_mode_seen == 1u && sim->secvid_direct_writes == 0u);
    assert(res.wptr_submitted == 27u && res.rptr_observed == 27u && res.fence_ok == 1u);

    /* 4. Re-run with non-zero initial CP_RB_RPTR -> RPTR_WR_EN resets cleanly */
    sim_init_post_g3(sim, prev_root);
    sim->gpu[GG_A750_W_CP_SQE_CNTL] = GG_A750_RING_SQE_HALT;
    sim->gpu[GG_A750_W_CP_RB_RPTR] = 25u;
    sim_register_dma(sim, cfg.table_pa, table_buf, sizeof(table_buf));
    sim_register_dma(sim, cfg.sqe_pa, sqe_buf, sizeof(sqe_buf));
    sim_register_dma(sim, cfg.aqe_pa, aqe_buf, sizeof(aqe_buf));
    sim_register_dma(sim, cfg.rb0_pa, rb0_buf, sizeof(rb0_buf));
    sim_register_dma(sim, cfg.fence_pa, fence_buf, sizeof(fence_buf));
    assert(gg_a750_ring_run(&ops, &cfg, &res) == GG_A750_RING_OK);
    assert(res.wptr_submitted == 25u && res.rptr_observed == 25u && res.fence_ok == 1u);

    /* 5. Pre-ZAP unprivileged RB0 test (zap_load == NULL, allow_direct == 0 -> never touches SECVID reg) */
    {
        struct gg_a750_ring_ops nozap_ops = ops;
        nozap_ops.zap_load = NULL;
        sim_init_post_g3(sim, prev_root);
        sim->gpu[GG_A750_W_RBBM_SECVID_TRUST_CNTL] = 1u;
        sim_register_dma(sim, cfg.table_pa, table_buf, sizeof(table_buf));
        sim_register_dma(sim, cfg.sqe_pa, sqe_buf, sizeof(sqe_buf));
        sim_register_dma(sim, cfg.aqe_pa, aqe_buf, sizeof(aqe_buf));
        sim_register_dma(sim, cfg.rb0_pa, rb0_buf, sizeof(rb0_buf));
        sim_register_dma(sim, cfg.fence_pa, fence_buf, sizeof(fence_buf));
        assert(gg_a750_ring_run(&nozap_ops, &cfg, &res) == GG_A750_RING_OK);
        assert(res.zap_mode == GG_A750_RING_ZAP_SKIPPED && sim->secvid_direct_writes == 0u);
        assert(res.fence_ok == 1u);

        /* 6. Explicit direct SECVID write fallback when opted in */
        cfg.allow_direct_secvid_write = 1u;
        sim_init_post_g3(sim, prev_root);
        sim->gpu[GG_A750_W_RBBM_SECVID_TRUST_CNTL] = 1u;
        sim_register_dma(sim, cfg.table_pa, table_buf, sizeof(table_buf));
        sim_register_dma(sim, cfg.sqe_pa, sqe_buf, sizeof(sqe_buf));
        sim_register_dma(sim, cfg.aqe_pa, aqe_buf, sizeof(aqe_buf));
        sim_register_dma(sim, cfg.rb0_pa, rb0_buf, sizeof(rb0_buf));
        sim_register_dma(sim, cfg.fence_pa, fence_buf, sizeof(fence_buf));
        assert(gg_a750_ring_run(&nozap_ops, &cfg, &res) == GG_A750_RING_OK);
        assert(res.zap_mode == GG_A750_RING_ZAP_DIRECT && res.secvid_trust_after == 0u &&
               sim->secvid_direct_writes == 1u);
        cfg.allow_direct_secvid_write = 0u;
    }

    /* 7. Preflight rejections -> ZERO device writes */
    sim_init_post_g3(sim, prev_root);
    sim->gmu[(GG_A750_W_GFX_PWR_CLK * 4u - GG_A750_GMU_FIRST) / 4u] = 3u; /* GX OFF */
    assert(gg_a750_ring_run(&ops, &cfg, &res) == GG_A750_RING_ERR_PREFLIGHT);
    assert(sim->total_writes == 0u && res.cb0_switched == 0u);

    sim_init_post_g3(sim, prev_root);
    sim->gmu[(GG_A750_W_AHB_FENCE_CTRL * 4u - GG_A750_GMU_FIRST) / 4u] = 1u; /* AHB DROP */
    assert(gg_a750_ring_run(&ops, &cfg, &res) == GG_A750_RING_ERR_PREFLIGHT);
    assert(sim->total_writes == 0u);

    sim_init_post_g3(sim, prev_root);
    sim->gpu[GG_A750_W_CP_SQE_CNTL] = GG_A750_RING_SQE_RUN; /* SQE already running */
    assert(gg_a750_ring_run(&ops, &cfg, &res) == GG_A750_RING_ERR_PREFLIGHT);
    assert(sim->total_writes == 0u);

    {
        uint8_t bad_zap[256];
        struct gg_a750_ring_config bad_cfg = cfg;
        memset(bad_zap, 0, sizeof(bad_zap));
        bad_cfg.zap_fw = bad_zap;
        bad_cfg.zap_fw_bytes = sizeof(bad_zap);
        sim_init_post_g3(sim, prev_root);
        assert(gg_a750_ring_run(&ops, &bad_cfg, &res) == GG_A750_RING_ERR_ZAP_META);
        assert(sim->total_writes == 0u);
    }

    /* 8. CGC P2S handshake timeout -> clean CB0 restore */
    sim_init_post_g3(sim, prev_root);
    sim->fail_cgc = 1;
    sim_register_dma(sim, cfg.table_pa, table_buf, sizeof(table_buf));
    sim_register_dma(sim, cfg.sqe_pa, sqe_buf, sizeof(sqe_buf));
    sim_register_dma(sim, cfg.aqe_pa, aqe_buf, sizeof(aqe_buf));
    sim_register_dma(sim, cfg.rb0_pa, rb0_buf, sizeof(rb0_buf));
    sim_register_dma(sim, cfg.fence_pa, fence_buf, sizeof(fence_buf));
    assert(gg_a750_ring_run(&ops, &cfg, &res) == GG_A750_RING_ERR_CGC);
    assert(res.cb0_switched == 1u && res.cb0_restored == 1u && res.cp_halted == 0u);

    /* 9. CP_ME_INIT timeout -> safe CP halt rollback */
    sim_init_post_g3(sim, prev_root);
    sim->fail_cp_init_timeout = 1;
    sim_register_dma(sim, cfg.table_pa, table_buf, sizeof(table_buf));
    sim_register_dma(sim, cfg.sqe_pa, sqe_buf, sizeof(sqe_buf));
    sim_register_dma(sim, cfg.aqe_pa, aqe_buf, sizeof(aqe_buf));
    sim_register_dma(sim, cfg.rb0_pa, rb0_buf, sizeof(rb0_buf));
    sim_register_dma(sim, cfg.fence_pa, fence_buf, sizeof(fence_buf));
    assert(gg_a750_ring_run(&ops, &cfg, &res) == GG_A750_RING_ERR_CP_INIT_TIMEOUT);
    assert(res.cp_halted == 1u && res.rolled_back == 1u && res.cb0_restored == 1u);
    assert(sim->ckpt_poll_1ms == 1u && sim->ckpt_poll_50ms == 1u && sim->ckpt_poll_250ms == 1u);
    assert(res.cp_sqe_pc == 0x00000123u && sim->delay_100us_calls <= 4060u);
    assert(sim->gpu[GG_A750_W_CP_SQE_CNTL] == GG_A750_RING_SQE_HALT);

    /* 10. ZAP PAS 13 failure -> safe CP halt rollback, 0 direct writes to SECVID */
    sim_init_post_g3(sim, prev_root);
    sim->gpu[GG_A750_W_RBBM_SECVID_TRUST_CNTL] = 1u;
    sim->fail_zap = 1;
    sim_register_dma(sim, cfg.table_pa, table_buf, sizeof(table_buf));
    sim_register_dma(sim, cfg.sqe_pa, sqe_buf, sizeof(sqe_buf));
    sim_register_dma(sim, cfg.aqe_pa, aqe_buf, sizeof(aqe_buf));
    sim_register_dma(sim, cfg.rb0_pa, rb0_buf, sizeof(rb0_buf));
    sim_register_dma(sim, cfg.fence_pa, fence_buf, sizeof(fence_buf));
    assert(gg_a750_ring_run(&ops, &cfg, &res) == GG_A750_RING_ERR_ZAP);
    assert(res.zap_scm_rc == -12 && res.cp_halted == 1u && res.rolled_back == 1u);
    assert(sim->secvid_direct_writes == 0u);

    /* 11. Fence timeout -> safe CP halt rollback */
    sim_init_post_g3(sim, prev_root);
    sim->fail_fence_timeout = 1;
    sim_register_dma(sim, cfg.table_pa, table_buf, sizeof(table_buf));
    sim_register_dma(sim, cfg.sqe_pa, sqe_buf, sizeof(sqe_buf));
    sim_register_dma(sim, cfg.aqe_pa, aqe_buf, sizeof(aqe_buf));
    sim_register_dma(sim, cfg.rb0_pa, rb0_buf, sizeof(rb0_buf));
    sim_register_dma(sim, cfg.fence_pa, fence_buf, sizeof(fence_buf));
    assert(gg_a750_ring_run(&ops, &cfg, &res) == GG_A750_RING_ERR_FENCE_TIMEOUT);
    assert(res.fence_ok == 0u && res.fence_val == GG_A750_RING_FENCE_INIT);
    assert(res.cp_halted == 1u && res.rolled_back == 1u);
    assert(sim->gpu[GG_A750_W_CP_SQE_CNTL] == GG_A750_RING_SQE_HALT);

    /* 12. CP_HW_FAULT + RBBM_INT_0_STATUS error capture + safe CP halt rollback */
    sim_init_post_g3(sim, prev_root);
    sim->inject_cp_hw_fault = 1;
    sim_register_dma(sim, cfg.table_pa, table_buf, sizeof(table_buf));
    sim_register_dma(sim, cfg.sqe_pa, sqe_buf, sizeof(sqe_buf));
    sim_register_dma(sim, cfg.aqe_pa, aqe_buf, sizeof(aqe_buf));
    sim_register_dma(sim, cfg.rb0_pa, rb0_buf, sizeof(rb0_buf));
    sim_register_dma(sim, cfg.fence_pa, fence_buf, sizeof(fence_buf));
    assert(gg_a750_ring_run(&ops, &cfg, &res) == GG_A750_RING_ERR_FAULT);
    assert((res.rbbm_int_0_status & (1u << 9)) != 0u);
    assert(res.cp_hw_fault == 0x0000cafeu);
    assert(res.cp_protect_status == ((1u << 20) | 0x00800u));
    assert(res.cp_sqe_opcode == 0xdead003du);
    assert(res.cp_halted == 1u && res.rolled_back == 1u);

    /* 13. CB0 SMMU translation fault + 64-bit FAR capture -> cb0_restored == 0 (buffers pinned!) */
    sim_init_post_g3(sim, prev_root);
    sim->inject_cb0_smmu_fault = 1;
    sim_register_dma(sim, cfg.table_pa, table_buf, sizeof(table_buf));
    sim_register_dma(sim, cfg.sqe_pa, sqe_buf, sizeof(sqe_buf));
    sim_register_dma(sim, cfg.aqe_pa, aqe_buf, sizeof(aqe_buf));
    sim_register_dma(sim, cfg.rb0_pa, rb0_buf, sizeof(rb0_buf));
    sim_register_dma(sim, cfg.fence_pa, fence_buf, sizeof(fence_buf));
    assert(gg_a750_ring_run(&ops, &cfg, &res) == GG_A750_RING_ERR_FAULT);
    assert(res.cb0_fsr == 0x40000002u);
    assert(res.cb0_far == (uint64_t)(GG_A750_RING_IOVA_FENCE + GG_A750_RING_OFF_FENCE));
    assert(res.cb0_fsynr0 == 0x00aa00bbu && res.cb0_fsynr1 == 0x00000010u);
    assert(sim->gx_reads_after_fault == 0u);
    assert(sim->cb0_resume_writes == 1u);
    assert(res.cp_halted == 1u && res.rolled_back == 1u && res.cb0_restored == 0u);

    /* 14. Post-SQE_UNHALT CB0 SMMU fault -> abort BEFORE touching CP_RB_WPTR, 0 GX reads after fault */
    sim_init_post_g3(sim, prev_root);
    sim->inject_sqe_unhalt_smmu_fault = 1;
    sim_register_dma(sim, cfg.table_pa, table_buf, sizeof(table_buf));
    sim_register_dma(sim, cfg.sqe_pa, sqe_buf, sizeof(sqe_buf));
    sim_register_dma(sim, cfg.aqe_pa, aqe_buf, sizeof(aqe_buf));
    sim_register_dma(sim, cfg.rb0_pa, rb0_buf, sizeof(rb0_buf));
    sim_register_dma(sim, cfg.fence_pa, fence_buf, sizeof(fence_buf));
    assert(gg_a750_ring_run(&ops, &cfg, &res) == GG_A750_RING_ERR_FAULT);
    assert(sim->wptr_writes == 0u && sim->ckpt_sqe_flt_ao == 1u && sim->ckpt_sqe_ao_ok == 0u);
    assert(sim->gx_reads_after_fault == 0u);
    assert(res.cb0_fsr == 0x00000002u && res.cb0_far == GG_A750_RING_IOVA_SQE);
    assert(res.cb0_fsynr0 == 0x00110022u && res.cb0_fsynr1 == 0x00000001u);
    assert(res.cp_halted == 1u && res.rolled_back == 1u && res.cb0_restored == 0u);

    /* 15. Post-CP_RB_WPTR GX power collapse -> AO abort with ZERO GX reads and ZERO GX halt writes */
    sim_init_post_g3(sim, prev_root);
    sim->inject_gx_collapse_on_wptr = 1;
    sim_register_dma(sim, cfg.table_pa, table_buf, sizeof(table_buf));
    sim_register_dma(sim, cfg.sqe_pa, sqe_buf, sizeof(sqe_buf));
    sim_register_dma(sim, cfg.aqe_pa, aqe_buf, sizeof(aqe_buf));
    sim_register_dma(sim, cfg.rb0_pa, rb0_buf, sizeof(rb0_buf));
    sim_register_dma(sim, cfg.fence_pa, fence_buf, sizeof(fence_buf));
    assert(gg_a750_ring_run(&ops, &cfg, &res) == GG_A750_RING_ERR_FAULT);
    assert(sim->wptr_writes == 1u && sim->gx_reads_after_fault == 0u);
    assert(res.gmu_gx_pwr_clk == 3u && res.gmu_ahb_fence == 1u);
    assert(res.cp_halted == 0u && res.rolled_back == 1u);

    /* 16. Slot 2 non-empty -> cleanly skips LPAC SID 1 routing and still succeeds */
    sim_init_post_g3(sim, prev_root);
    sim->smmu[(GG_A750_SMMU_SMR_BASE + 4u * GG_A750_RING_LPAC_SLOT) / 4u] = 0x80000007u;
    sim->smmu[(GG_A750_SMMU_S2CR_BASE + 4u * GG_A750_RING_LPAC_SLOT) / 4u] = 3u;
    sim_register_dma(sim, cfg.table_pa, table_buf, sizeof(table_buf));
    sim_register_dma(sim, cfg.sqe_pa, sqe_buf, sizeof(sqe_buf));
    sim_register_dma(sim, cfg.aqe_pa, aqe_buf, sizeof(aqe_buf));
    sim_register_dma(sim, cfg.rb0_pa, rb0_buf, sizeof(rb0_buf));
    sim_register_dma(sim, cfg.fence_pa, fence_buf, sizeof(fence_buf));
    assert(gg_a750_ring_run(&ops, &cfg, &res) == GG_A750_RING_OK);
    assert(res.lpac_sid_routed == 0u && sim->lpac_slot_writes == 0u);
    assert(sim->smmu[(GG_A750_SMMU_SMR_BASE + 4u * GG_A750_RING_LPAC_SLOT) / 4u] == 0x80000007u);
    assert(sim->smmu[(GG_A750_SMMU_S2CR_BASE + 4u * GG_A750_RING_LPAC_SLOT) / 4u] == 3u);

    /* 17. Null/argument guard */
    assert(gg_a750_ring_run(NULL, &cfg, &res) == GG_A750_RING_ERR_ARG);
    assert(gg_a750_ring_run(&ops, &cfg, NULL) == GG_A750_RING_ERR_ARG);

    /* 18. Milestone G5A: live IB1 CP_INDIRECT_BUFFER (0x3f) via Wave 9C ggu_submit_ib() */
    {
        static uint8_t ib1_buf[GG_A750_RING_IB1_BYTES];
        static uint8_t scr_buf[GG_A750_RING_SCRATCH_BYTES];
        struct ggu_context *uabi_ctx = (struct ggu_context *)malloc(sizeof(*uabi_ctx));
        struct gg_a750_ring_config icfg = cfg;
        assert(uabi_ctx != NULL);

        /* Missing IB1 buffers rejected cleanly with 0 device writes */
        icfg.ib1_enable = 1u;
        sim_init_post_g3(sim, prev_root);
        assert(gg_a750_ring_run(&ops, &icfg, &res) == GG_A750_RING_ERR_ARG);
        assert(sim->total_writes == 0u);

        icfg.ib1_cpu = ib1_buf;
        icfg.ib1_pa = 0x8cc060000ULL;
        icfg.ib1_bytes = sizeof(ib1_buf);
        icfg.scratch_cpu = scr_buf;
        icfg.scratch_pa = 0x8cc070000ULL;
        icfg.scratch_bytes = sizeof(scr_buf);
        icfg.uabi_ctx = uabi_ctx;

        /* Full G5A IB1 proof with ZAP PAS 13 + CB0 LPAE walk + 3 scratch writes */
        sim_init_post_g3(sim, prev_root);
        sim->gpu[GG_A750_W_RBBM_SECVID_TRUST_CNTL] = 1u;
        sim_register_dma(sim, icfg.table_pa, table_buf, sizeof(table_buf));
        sim_register_dma(sim, icfg.sqe_pa, sqe_buf, sizeof(sqe_buf));
        sim_register_dma(sim, icfg.aqe_pa, aqe_buf, sizeof(aqe_buf));
        sim_register_dma(sim, icfg.rb0_pa, rb0_buf, sizeof(rb0_buf));
        sim_register_dma(sim, icfg.fence_pa, fence_buf, sizeof(fence_buf));
        sim_register_dma(sim, icfg.ib1_pa, ib1_buf, sizeof(ib1_buf));
        sim_register_dma(sim, icfg.scratch_pa, scr_buf, sizeof(scr_buf));

        assert(gg_a750_ring_run(&ops, &icfg, &res) == GG_A750_RING_OK);
        assert(res.ib1_enabled == 1u && res.ib1_dwords == 15u && res.ib1_ring_dwords == 16u);
        assert(res.wptr_submitted == 30u && res.rptr_observed == 30u && res.rptr_shadow == 30u);
        assert(res.fence_ok == 1u && res.fence_val == GG_A750_RING_IB1_FENCE_MAGIC);
        assert(res.ib1_fence64_ok == 1u && res.ib1_fence64_val == (uint64_t)GG_A750_RING_IB1_FENCE_MAGIC);
        assert(res.ib1_ok == 1u);
        assert(res.ib1_w0 == GG_A750_RING_IB1_MAGIC0 &&
               res.ib1_w1 == GG_A750_RING_IB1_MAGIC1 &&
               res.ib1_w2 == GG_A750_RING_IB1_MAGIC2);
        assert(res.table_pages == 3u && res.cb0_restored == 1u && res.cp_halted == 1u);
        assert(sim->cp_ib1_seen == 1u && sim->cp_ib1_mem_writes == 3u);
        assert(sim->cp_wait_for_me_seen == 1u && sim->cp_wait_for_idle_seen == 1u);
        assert(sim->rbbm_int0_gx_reads == 0u && uabi_ctx->active == 0u);

        /* IB1 scratch mismatch rolls back cleanly and restores CB0 */
        sim_init_post_g3(sim, prev_root);
        sim->fail_ib1_drop_write = 1;
        sim_register_dma(sim, icfg.table_pa, table_buf, sizeof(table_buf));
        sim_register_dma(sim, icfg.sqe_pa, sqe_buf, sizeof(sqe_buf));
        sim_register_dma(sim, icfg.aqe_pa, aqe_buf, sizeof(aqe_buf));
        sim_register_dma(sim, icfg.rb0_pa, rb0_buf, sizeof(rb0_buf));
        sim_register_dma(sim, icfg.fence_pa, fence_buf, sizeof(fence_buf));
        sim_register_dma(sim, icfg.ib1_pa, ib1_buf, sizeof(ib1_buf));
        sim_register_dma(sim, icfg.scratch_pa, scr_buf, sizeof(scr_buf));

        assert(gg_a750_ring_run(&ops, &icfg, &res) == GG_A750_RING_ERR_IB1_MISMATCH);
        assert(res.fence_ok == 1u && res.ib1_ok == 0u && res.ib1_w2 == GG_A750_RING_IB1_INIT2);
        assert(res.cp_halted == 1u && res.rolled_back == 1u && res.cb0_restored == 1u);

        free(uabi_ctx);
    }

    /* 19. Optional real stock Ace 5 firmware pack validation when directory passed */
    if (argc >= 2) {
        char path[512];
        size_t real_sqe_len = 0u, real_aqe_len = 0u, real_zap_len = 0u;
        uint8_t *real_sqe, *real_aqe, *real_zap;
        struct gg_a750_ring_config rcfg = cfg;

        snprintf(path, sizeof(path), "%s/gen70900_sqe.fw", argv[1]);
        real_sqe = load_file(path, &real_sqe_len);
        snprintf(path, sizeof(path), "%s/gen70900_aqe.fw", argv[1]);
        real_aqe = load_file(path, &real_aqe_len);
        snprintf(path, sizeof(path), "%s/gen70900_zap.mbn", argv[1]);
        real_zap = load_file(path, &real_zap_len);

        rcfg.sqe_fw = real_sqe; rcfg.sqe_fw_bytes = real_sqe_len;
        rcfg.aqe_fw = real_aqe; rcfg.aqe_fw_bytes = real_aqe_len;
        rcfg.zap_fw = real_zap; rcfg.zap_fw_bytes = real_zap_len;

        sim_init_post_g3(sim, prev_root);
        sim->gpu[GG_A750_W_RBBM_SECVID_TRUST_CNTL] = 1u;
        sim_register_dma(sim, rcfg.table_pa, table_buf, sizeof(table_buf));
        sim_register_dma(sim, rcfg.sqe_pa, sqe_buf, sizeof(sqe_buf));
        sim_register_dma(sim, rcfg.aqe_pa, aqe_buf, sizeof(aqe_buf));
        sim_register_dma(sim, rcfg.rb0_pa, rb0_buf, sizeof(rb0_buf));
        sim_register_dma(sim, rcfg.fence_pa, fence_buf, sizeof(fence_buf));

        assert(gg_a750_ring_run(&ops, &rcfg, &res) == GG_A750_RING_OK);
        assert(res.sqe_payload_bytes == 85360u);
        assert(res.aqe_payload_bytes == 33172u);
        assert(res.zap_plan_valid == 1u && res.zap_authenticated == 1u);
        assert(res.table_pages == 3u && res.leaf_pages == (21u + 9u + 8u + 2u));
        assert(res.fence_ok == 1u && res.event_ts_ok == 1u && res.rptr_shadow_ok == 1u);
        assert(res.cb0_restored == 1u && sim->rbbm_int0_gx_reads == 0u);

        free(real_zap);
        free(real_aqe);
        free(real_sqe);
        printf("A750 G4 real Ace 5 stock firmware verified: sqe=%uB aqe=%uB zap_mem=%uB leaf_pages=%u\n",
               res.sqe_payload_bytes, res.aqe_payload_bytes, res.zap_mem_bytes, res.leaf_pages);
    }

    free(sim);
    puts("A750 G4/G5A CP/SQE/AQE/ZAP + RB0 + IB1 hardware proof passed (all 18 unit suites + PM4 parity)");
    return 0;
}
