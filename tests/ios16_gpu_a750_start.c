#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../ios16/gpu/giulia_gpu_a750_start.h"

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void build_sm8650_cmd_db(uint8_t *buf, size_t cap)
{
    static const uint16_t gfx_lvls[14] = {
        0u, 0x34u, 0x38u, 0x3cu, 0x40u, 0x50u, 0x80u,
        0x90u, 0xc0u, 0xe0u, 0x100u, 0x140u, 0x180u, 0x1a0u
    };
    static const uint16_t mx_lvls[10] = {
        0u, 0x10u, 0x40u, 0x80u, 0xc0u, 0x100u, 0x140u, 0x180u, 0x1a0u, 0x1e0u
    };
    static const uint16_t cx_lvls[10] = {
        0u, 0x10u, 0x40u, 0x80u, 0xc0u, 0x100u, 0x140u, 0x180u, 0x1a0u, 0x1e0u
    };
    uint8_t *rh0, *rh1, *data;
    unsigned i;

    memset(buf, 0, cap);
    put32(buf + 0u, GG_CMD_DB_VERSION);
    put32(buf + 4u, GG_CMD_DB_MAGIC);

    rh0 = buf + 8u;
    put16(rh0 + 0u, GG_CMD_DB_HW_ARC);
    put16(rh0 + 2u, 0x000u);
    put16(rh0 + 4u, 0x080u);
    put16(rh0 + 6u, 3u);
    put16(rh0 + 8u, 0x0100u);

    rh1 = buf + 8u + GG_CMD_DB_RSC_HDR_BYTES;
    put16(rh1 + 0u, GG_CMD_DB_HW_BCM);
    put16(rh1 + 2u, 0x100u);
    put16(rh1 + 4u, 0x180u);
    put16(rh1 + 6u, 4u);
    put16(rh1 + 8u, 0x0100u);

    data = buf + GG_CMD_DB_HEADER_BYTES;
    {
        const char *names[3] = { "gfx.lvl", "mx.lvl", "cx.lvl" };
        const uint32_t addrs[3] = { 0x30050u, 0x30010u, 0x30000u };
        const uint16_t *tables[3] = { gfx_lvls, mx_lvls, cx_lvls };
        const unsigned counts[3] = { 14u, 10u, 10u };
        for (i = 0u; i < 3u; ++i) {
            uint8_t *ent = data + (size_t)i * GG_CMD_DB_ENTRY_BYTES;
            uint8_t *aux = data + 0x080u + (size_t)i * 32u;
            unsigned k;
            memcpy(ent, names[i], strlen(names[i]));
            put32(ent + 16u, addrs[i]);
            put16(ent + 20u, 32u);
            put16(ent + 22u, (uint16_t)(i * 32u));
            for (k = 0u; k < counts[i]; ++k)
                put16(aux + (size_t)k * 2u, tables[i][k]);
        }
    }
    {
        /* Exact Ace 5 live cmd-db BCM parameters */
        const char *names[4] = { "SH0", "MC0", "ACV", "CN0" };
        const uint32_t addrs[4] = { 0x50004u, 0x50000u, 0x50068u, 0x50030u };
        const uint32_t units[4] = { 4800000u, 4700000u, 1u, 140000u };
        const uint16_t widths[4] = { 64u, 16u, 0u, 4u };
        const uint8_t vcds[4] = { 1u, 0u, 12u, 5u };
        for (i = 0u; i < 4u; ++i) {
            uint8_t *ent = data + 0x100u + (size_t)i * GG_CMD_DB_ENTRY_BYTES;
            uint8_t *aux = data + 0x180u + (size_t)i * 8u;
            memcpy(ent, names[i], strlen(names[i]));
            put32(ent + 16u, addrs[i]);
            put16(ent + 20u, 8u);
            put16(ent + 22u, (uint16_t)(i * 8u));
            put32(aux + 0u, units[i]);
            put16(aux + 4u, widths[i]);
            aux[6] = vcds[i];
        }
    }
}

/* Build a minimal valid GMU firmware blob matching gmu_gen70900.bin block format */
static size_t build_synth_gmu_fw(uint8_t *buf, size_t cap, uint32_t ver_hfi)
{
    size_t pos = 0u;
    assert(cap >= 512u);
    memset(buf, 0, cap);

    /* ITCM block @ 0x0, 16 bytes (4 dwords) */
    put32(buf + pos + 0u, 0x00000000u);
    put32(buf + pos + 4u, 16u);
    put32(buf + pos + 8u, 0xefbeaddeu);
    put32(buf + pos + 12u, 0u);
    pos += 16u;
    put32(buf + pos + 0u, 0x10007f80u);
    put32(buf + pos + 4u, 0x00000041u);
    put32(buf + pos + 8u, 0x11223344u);
    put32(buf + pos + 12u, 0x55667788u);
    pos += 16u;

    /* DTCM trailer block @ 0x10007fe0 (offset 0x3fe0 = word 0xff8), 20 bytes (5 version words) */
    put32(buf + pos + 0u, 0x10007fe0u);
    put32(buf + pos + 4u, 20u);
    put32(buf + pos + 8u, 0xefbeaddeu);
    put32(buf + pos + 12u, 0u);
    pos += 16u;
    put32(buf + pos + 0u, 0x40020014u);  /* CORE */
    put32(buf + pos + 4u, 0xffffffffu);  /* CORE_DEV */
    put32(buf + pos + 8u, 0x40020010u);  /* POWER */
    put32(buf + pos + 12u, 0x00000000u); /* POWER_DEV */
    put32(buf + pos + 16u, ver_hfi);     /* HFI */
    pos += 20u;

    /* Normal RAM block @ 0x4000, 16 bytes */
    put32(buf + pos + 0u, 0x00004000u);
    put32(buf + pos + 4u, 16u);
    put32(buf + pos + 8u, 0xefbeaddeu);
    put32(buf + pos + 12u, 0u);
    pos += 16u;
    put32(buf + pos + 0u, 0xaabbccddu);
    pos += 16u;

    return pos;
}

struct sim_gpu {
    uint32_t gcc[GG_A750_GCC_BYTES / 4u];
    uint32_t gpucc[GG_A750_GPUCC_BYTES / 4u];
    uint32_t smmu[GG_A750_SMMU_BYTES / 4u];
    uint32_t gmu[GG_A750_GMU_BYTES / 4u];
    uint32_t rscc[GG_A750_RSCC_BYTES / 4u];
    uint32_t pdc[GG_A750_PDC_BYTES / 4u];
    uint32_t gpu[GG_A750_GPU_BYTES / 4u];
    uint32_t *hfi_mem;
    uint32_t hfi_iova;
    int echo_id_ack;
    int emit_dbg_msg;
    int fail_pll_lock;
    int fail_rcg_update;
    int fail_tcm_rb;
    int fail_scm;
    int fail_fw_init;
    int fail_nmi;
    int fail_hfi_init;
    int fail_hfi_ack_at;
    int fail_oob;
    int fail_gx_on;
    int inject_cb2_fault;
    unsigned hfi_cmds_seen;
    uint32_t hfi_ids_seen[8];
    unsigned scm_calls;
    unsigned publish_calls;
    unsigned total_writes;
};

static uint32_t *sim_win_ptr(struct sim_gpu *s, unsigned win, uint32_t off, uint32_t width)
{
    uint32_t limit = 0u;
    uint32_t *base = NULL;
    switch (win) {
    case GG_A750_WIN_GCC:   base = s->gcc;   limit = GG_A750_GCC_BYTES;   break;
    case GG_A750_WIN_GPUCC: base = s->gpucc; limit = GG_A750_GPUCC_BYTES; break;
    case GG_A750_WIN_SMMU:  base = s->smmu;  limit = GG_A750_SMMU_BYTES;  break;
    case GG_A750_WIN_GMU:   base = s->gmu;   limit = GG_A750_GMU_BYTES;   break;
    case GG_A750_WIN_RSCC:  base = s->rscc;  limit = GG_A750_RSCC_BYTES;  break;
    case GG_A750_WIN_PDC:   base = s->pdc;   limit = GG_A750_PDC_BYTES;   break;
    case GG_A750_WIN_GPU:   base = s->gpu;   limit = GG_A750_GPU_BYTES;   break;
    default: return NULL;
    }
    if ((off & (width - 1u)) || off > limit - width)
        return NULL;
    return base + (off / 4u);
}

static void sim_init(struct sim_gpu *s, uint32_t *hfi_mem)
{
    unsigned i;
    memset(s, 0, sizeof(*s));
    s->hfi_mem = hfi_mem;
    s->hfi_iova = 0x60010000u;
    s->echo_id_ack = 1;
    s->emit_dbg_msg = 1;
    /* Exact live Ace 5 initial register state from wave2-test2-gpu3-g2-g3-live.log */
    s->gcc[GG_A750_GCC_CFG / 4u] = 0x3u;
    s->gcc[GG_A750_GCC_MEMNOC / 4u] = 0x3u;
    s->gcc[GG_A750_GCC_DVM / 4u] = 0x1u;
    s->gpucc[GG_A750_GPUCC_CX_GDSC / 4u] = 0xf822f800u;
    s->gpucc[GG_A750_GPUCC_CX_HW / 4u] = 0x80000202u;
    s->gpucc[GG_A750_GPUCC_GX_GDSC / 4u] = 0x00888801u;
    s->gpucc[GG_A750_PLL1_MODE / 4u] = 0x00000100u;
    s->gpucc[GG_A750_GPUCC_GMU_RCG_CMD / 4u] = 0x0u;
    s->gpucc[GG_A750_GPUCC_GMU_RCG_CFG / 4u] = 0x0u;
    s->gpucc[GG_A750_GPUCC_GMU_CBCR / 4u] = 0x2001u;
    s->gpucc[GG_A750_GPUCC_SMMU_CLK / 4u] = 0x1u;
    s->smmu[GG_A750_SMMU_ID0 / 4u] = GG_A750_SMMU_ID0_SM8650;
    s->smmu[GG_A750_SMMU_GFSR / 4u] = 0u;
    for (i = 0u; i < GG_A750_SMMU_SLOTS; ++i) {
        s->smmu[(GG_A750_SMMU_SMR_BASE + 4u * i) / 4u] = 0u;
        s->smmu[(GG_A750_SMMU_S2CR_BASE + 4u * i) / 4u] = 0x20000u;
    }
    s->gmu[(GG_A750_W_CM3_SYSRESET * 4u - GG_A750_GMU_FIRST) / 4u] = 1u;
    s->gmu[(GG_A750_W_GFX_PWR_CLK * 4u - GG_A750_GMU_FIRST) / 4u] = 3u;
    s->gmu[(GG_A750_W_AHB_FENCE_CTRL * 4u - GG_A750_GMU_FIRST) / 4u] = 0u;
    s->gpu[GG_A750_GPU_RBBM_STATUS / 4u] = 0x00000010u;
}

static void sim_gmu_handle_doorbell(struct sim_gpu *s)
{
    uint32_t *w = s->hfi_mem;
    uint32_t *q0h = w + GGL_HFI_HEADER_WORDS + 0u * GGL_HFI_QUEUE_HEADER_WORDS;
    uint32_t *q1h = w + GGL_HFI_HEADER_WORDS + 1u * GGL_HFI_QUEUE_HEADER_WORDS;
    uint32_t *q2h = w + GGL_HFI_HEADER_WORDS + 2u * GGL_HFI_QUEUE_HEADER_WORDS;
    uint32_t *q0r = w + (GGL_HFI_RING_OFFSET / 4u) + 0u * GGL_HFI_RING_WORDS;
    uint32_t *q1r = w + (GGL_HFI_RING_OFFSET / 4u) + 1u * GGL_HFI_RING_WORDS;
    uint32_t *q2r = w + (GGL_HFI_RING_OFFSET / 4u) + 2u * GGL_HFI_RING_WORDS;
    uint32_t r = q0h[10], wr = q0h[11];

    if (r == wr)
        return;

    uint32_t hdr = q0r[r];
    uint32_t dwords = GGL_HFI_HDR_SIZE(hdr);
    uint32_t padded = (dwords + 3u) & ~3u;
    uint32_t req_id = GGL_HFI_HDR_ID(hdr);
    q0h[10] = (r + padded) & (GGL_HFI_RING_WORDS - 1u);

    if (s->hfi_cmds_seen < 8u)
        s->hfi_ids_seen[s->hfi_cmds_seen] = req_id;
    s->hfi_cmds_seen++;

    if (s->fail_nmi && s->hfi_cmds_seen == 2u) {
        s->gmu[(GG_A750_W_CM3_FW_INIT * 4u - GG_A750_GMU_FIRST) / 4u] = 0x00000300u;
        return;
    }

    /* Emit one optional debug packet on Q2 before first ACK to verify drain */
    if (s->emit_dbg_msg && s->hfi_cmds_seen == 1u) {
        uint32_t dw = q2h[11];
        q2r[dw] = GGL_HFI_MAKE_HDR(50u, 2u, GGL_HFI_MSG_CMD, 1u);
        q2r[(dw + 1u) & 1023u] = 0x12345678u;
        q2r[(dw + 2u) & 1023u] = GGL_HFI_PAD_WORD;
        q2r[(dw + 3u) & 1023u] = GGL_HFI_PAD_WORD;
        q2h[11] = (dw + 4u) & 1023u;
    }

    uint32_t ack_err = ((int)s->hfi_cmds_seen == s->fail_hfi_ack_at) ? 0xbad00001u : 0u;
    uint32_t ack_id = s->echo_id_ack ? req_id : (uint32_t)GGL_HFI_F2H_MSG_ACK;
    uint32_t mw = q1h[11];
    q1r[mw] = GGL_HFI_MAKE_HDR(ack_id, 3u, GGL_HFI_MSG_ACK, s->hfi_cmds_seen);
    q1r[(mw + 1u) & 1023u] = hdr;
    q1r[(mw + 2u) & 1023u] = ack_err;
    q1r[(mw + 3u) & 1023u] = GGL_HFI_PAD_WORD;
    q1h[11] = (mw + 4u) & 1023u;
    s->gmu[(GG_A750_W_GMU2HOST_INFO * 4u - GG_A750_GMU_FIRST) / 4u] |= 1u;
}

static int sim_read32(void *cookie, unsigned win, uint32_t off, uint32_t *val)
{
    struct sim_gpu *s = (struct sim_gpu *)cookie;
    uint32_t *p = sim_win_ptr(s, win, off, 4u);
    if (!p)
        return 1;
    *val = *p;
    if (s->fail_tcm_rb && win == GG_A750_WIN_GMU &&
        off == (GG_A750_W_ITCM_START * 4u - GG_A750_GMU_FIRST))
        *val ^= 1u;
    return 0;
}

static int sim_write32(void *cookie, unsigned win, uint32_t off, uint32_t val)
{
    struct sim_gpu *s = (struct sim_gpu *)cookie;
    uint32_t *p = sim_win_ptr(s, win, off, 4u);
    if (!p)
        return 1;
    s->total_writes++;

    /* Model hardware side-effects */
    if (win == GG_A750_WIN_GPUCC) {
        if (off == GG_A750_PLL1_OPMODE && val == GG_A750_PLL_RUN && !s->fail_pll_lock) {
            *p = val;
            s->gpucc[GG_A750_PLL1_MODE / 4u] =
                (s->gpucc[GG_A750_PLL1_MODE / 4u] & ~0x100u) | GG_A750_PLL_LOCK_DET;
            return 0;
        }
        if (off == GG_A750_GPUCC_GMU_RCG_CMD && (val & 1u)) {
            *p = s->fail_rcg_update ? (val | 1u) : (val & ~1u);
            return 0;
        }
    } else if (win == GG_A750_WIN_SMMU) {
        /* Emulate SMMU TCR2 readback (0x38011 -> 0x38071) & SCTLR (0x1027 -> 0x27) */
        if (off >= GG_A750_SMMU_CB_BASE) {
            uint32_t reg = off & 0xfffu;
            if (reg == 0x10u && val == 0x38011u) { *p = 0x38071u; return 0; }
            if (reg == 0x00u && val == 0x1027u) { *p = 0x27u; return 0; }
            if (reg == 0x58u) { *p = 0x400u; return 0; }
            if (reg == 0x7f0u) {
                s->smmu[(off + 4u) / 4u] = 0u; /* TLBSTATUS idle */
                return 0;
            }
        }
    } else if (win == GG_A750_WIN_GMU) {
        uint32_t word = (off + GG_A750_GMU_FIRST) / 4u;
        if (word == GG_A750_W_CM3_SYSRESET) {
            *p = val;
            if (val == 0u && !s->fail_fw_init)
                s->gmu[(GG_A750_W_CM3_FW_INIT * 4u - GG_A750_GMU_FIRST) / 4u] = 0x00000100u;
            return 0;
        }
        if (word == GG_A750_W_HFI_INIT) {
            *p = val;
            if (val == 1u && !s->fail_hfi_init)
                s->gmu[(GG_A750_W_HFI_STATUS * 4u - GG_A750_GMU_FIRST) / 4u] = 1u;
            return 0;
        }
        if (word == GG_A750_W_GMU2HOST_CLR) {
            s->gmu[(GG_A750_W_GMU2HOST_INFO * 4u - GG_A750_GMU_FIRST) / 4u] &= ~val;
            return 0;
        }
        if (word == GG_A750_W_HOST2GMU_SET) {
            if (val & GG_A750_HFI_DOORBELL_BIT)
                sim_gmu_handle_doorbell(s);
            if (val & GG_A750_OOB_GPU_SET_BIT) {
                if (!s->fail_oob) {
                    s->gmu[(GG_A750_W_GMU2HOST_INFO * 4u - GG_A750_GMU_FIRST) / 4u] |=
                        GG_A750_OOB_GPU_ACK_BIT;
                    if (!s->fail_gx_on) {
                        s->gmu[(GG_A750_W_GFX_PWR_CLK * 4u - GG_A750_GMU_FIRST) / 4u] = 0u;
                        s->gpucc[GG_A750_GPUCC_GX_GDSC / 4u] = 0xf822f800u;
                    }
                    if (s->inject_cb2_fault)
                        s->smmu[(GG_A750_SMMU_CB_BASE + 2u * GG_A750_SMMU_CB_STRIDE + 0x58u) / 4u] = 0x40000002u;
                }
            }
            return 0;
        }
    }

    *p = val;
    return 0;
}

static int sim_read64(void *cookie, unsigned win, uint32_t off, uint64_t *val)
{
    struct sim_gpu *s = (struct sim_gpu *)cookie;
    uint32_t *p = sim_win_ptr(s, win, off, 8u);
    if (!p)
        return 1;
    *val = (uint64_t)p[0] | ((uint64_t)p[1] << 32);
    return 0;
}

static int sim_write64(void *cookie, unsigned win, uint32_t off, uint64_t val)
{
    struct sim_gpu *s = (struct sim_gpu *)cookie;
    uint32_t *p = sim_win_ptr(s, win, off, 8u);
    if (!p)
        return 1;
    s->total_writes++;
    p[0] = (uint32_t)(val & 0xffffffffu);
    p[1] = (uint32_t)(val >> 32);
    return 0;
}

static int sim_barrier(void *cookie) { (void)cookie; return 0; }
static int sim_delay_us(void *cookie, unsigned us) { (void)cookie; assert(us > 0u && us <= 1000u); return 0; }
static int sim_scm(void *cookie, int *scm_rc)
{
    struct sim_gpu *s = (struct sim_gpu *)cookie;
    s->scm_calls++;
    *scm_rc = s->fail_scm ? 6 : 0;
    return s->fail_scm ? 6 : 0;
}
static int sim_publish(void *cookie, const void *ptr, size_t bytes)
{
    struct sim_gpu *s = (struct sim_gpu *)cookie;
    assert(ptr && bytes >= GGL_HFI_BYTES);
    s->publish_calls++;
    return 1;
}

int main(void)
{
    struct sim_gpu *sim = (struct sim_gpu *)malloc(sizeof(*sim));
    uint8_t *cdb = (uint8_t *)malloc(GG_CMD_DB_MAX_BYTES);
    uint32_t *hfi_mem = (uint32_t *)malloc(0x12000u);
    uint8_t fw_v2[512], fw_v1[512];
    size_t fw_v2_len, fw_v1_len;
    struct gg_fw_block scratch[64];
    struct ggl_hfi_msg_perf_table perf_v1;
    struct ggl_hfi_msg_perf_table_v2 perf_v2;
    struct ggl_hfi_msg_bw_table bw;
    struct gg_a750_ops ops;
    struct gg_a750_config cfg;
    struct gg_a750_result res;

    assert(sim && cdb && hfi_mem);
    build_sm8650_cmd_db(cdb, GG_CMD_DB_MAX_BYTES);
    fw_v2_len = build_synth_gmu_fw(fw_v2, sizeof(fw_v2), 0x20060001u);
    fw_v1_len = build_synth_gmu_fw(fw_v1, sizeof(fw_v1), 0x20050000u);

    ops.cookie = sim;
    ops.read32 = sim_read32;
    ops.write32 = sim_write32;
    ops.read64 = sim_read64;
    ops.write64 = sim_write64;
    ops.barrier = sim_barrier;
    ops.delay_us = sim_delay_us;
    ops.scm_gpu_init = sim_scm;
    ops.cache_publish = sim_publish;

    memset(&cfg, 0, sizeof(cfg));
    cfg.gmu_root_pa = 0x8cb7b8000ULL;
    cfg.gpu_root_pa = 0x8cb738000ULL;
    cfg.prr_page_pa = 0x8cb800000ULL;
    cfg.hfi_cpu = hfi_mem;
    cfg.hfi_bytes = 0x12000u;
    cfg.hfi_iova = 0x60010000u;
    cfg.log_iova = 0x60030000u;
    cfg.log_bytes = 0x10000u;
    cfg.vrb_iova = 0x60040000u;
    cfg.gmu_fw = fw_v2;
    cfg.gmu_fw_bytes = fw_v2_len;
    cfg.cmd_db = cdb;
    cfg.cmd_db_bytes = GG_CMD_DB_MAX_BYTES;

    /* 1. Full Ace 5 G3-LIVE cold boot (PLL1 0x100 -> locked, RCG 0 -> 0x303, HFI v2.6.1 ID 15, GX_ON!) */
    sim_init(sim, hfi_mem);
    assert(gg_a750_start(&ops, &cfg, &res, scratch, 64u, &perf_v1, &perf_v2, &bw) == GG_A750_OK);
    assert(res.phase == GG_A750_PH_DONE && res.error == GG_A750_OK);
    assert(res.clock_switched == 1u);
    assert(res.pll1_mode_before == 0x100u && (res.pll1_mode_after & (GG_A750_PLL_LOCK_DET | GG_A750_PLL_OUTCTRL)) == (GG_A750_PLL_LOCK_DET | GG_A750_PLL_OUTCTRL));
    assert(res.gmu_rcg_cfg_before == 0u && res.gmu_rcg_cfg_after == 0x303u);
    assert(res.smmu_active == 1u && res.smmu_gfsr == 0u);
    assert(sim->smmu[GG_A750_SMMU_PRR_LO / 4u] == 0xcb800000u && sim->smmu[GG_A750_SMMU_PRR_HI / 4u] == 0x8u);
    assert(sim->smmu[GG_A750_SMMU_SMR_BASE / 4u] == 0x80000005u && sim->smmu[GG_A750_SMMU_S2CR_BASE / 4u] == 2u);
    assert(sim->smmu[(GG_A750_SMMU_SMR_BASE + 4u) / 4u] == 0x80000000u && sim->smmu[(GG_A750_SMMU_S2CR_BASE + 4u) / 4u] == 0u);
    assert(sim->smmu[(GG_A750_SMMU_CB_BASE + 4u) / 4u] == 0x32bu); /* CB0 ACTLR */
    assert(res.tcm_dwords == 9u && res.ver_core == 0x40020014u && res.ver_hfi == 0x20060001u);
    assert(sim->scm_calls == 1u && res.scm_rc == 0);
    assert(res.fw_init_result == 0x100u && res.hfi_ctrl_status == 1u);
    assert(res.perf_msg_id == GGL_HFI_H2F_MSG_TABLE && res.acks_ok == 0x1fu);
    assert(sim->hfi_cmds_seen == 5u);
    assert(sim->hfi_ids_seen[0] == 15u && sim->hfi_ids_seen[1] == 3u &&
           sim->hfi_ids_seen[2] == 14u && sim->hfi_ids_seen[3] == 10u &&
           sim->hfi_ids_seen[4] == 30u);
    assert(res.dbg_drained == 1u);
    assert(res.oob_ack_ok == 1u && res.gx_on == 1u);
    assert(res.gx_gdsc_before == 0x888801u && res.gx_gdsc_after == 0xf822f800u);
    assert(res.gx_pwr_clk_before == 3u && res.gx_pwr_clk_after == 0u);
    assert(res.rbbm_status_valid == 1u && res.rbbm_status == 0x10u);
    assert(res.rolled_back == 0u);

    /* 2. Already-at-625 MHz RCG + legacy HFI < 2.6.1 (ID 4 PERF_TABLE + ID 126 ACK) */
    sim_init(sim, hfi_mem);
    sim->gpucc[GG_A750_GPUCC_GMU_RCG_CFG / 4u] = 0x303u;
    sim->echo_id_ack = 0;
    cfg.gmu_fw = fw_v1;
    cfg.gmu_fw_bytes = fw_v1_len;
    assert(gg_a750_start(&ops, &cfg, &res, scratch, 64u, &perf_v1, &perf_v2, &bw) == GG_A750_OK);
    assert(res.clock_switched == 0u && res.perf_msg_id == GGL_HFI_H2F_MSG_PERF_TABLE && res.acks_ok == 0x1fu);
    cfg.gmu_fw = fw_v2;
    cfg.gmu_fw_bytes = fw_v2_len;

    /* 3. Bad cmd-db fails in preflight with ZERO device writes */
    sim_init(sim, hfi_mem);
    put32(cdb + 4u, 0xdeadbeefu);
    assert(gg_a750_start(&ops, &cfg, &res, scratch, 64u, &perf_v1, &perf_v2, &bw) == GG_A750_ERR_CMD_DB);
    assert(res.phase == GG_A750_PH_PREFLIGHT && sim->total_writes == 0u);
    build_sm8650_cmd_db(cdb, GG_CMD_DB_MAX_BYTES);

    /* 4. PLL1 lock timeout fails safely before touching RCG or SMMU */
    sim_init(sim, hfi_mem);
    sim->fail_pll_lock = 1;
    assert(gg_a750_start(&ops, &cfg, &res, scratch, 64u, &perf_v1, &perf_v2, &bw) == GG_A750_ERR_CLOCK);
    assert(res.phase == GG_A750_PH_CLOCK && sim->gpucc[GG_A750_GPUCC_GMU_RCG_CFG / 4u] == 0u && res.smmu_active == 0u);

    /* 5. RCG update timeout fails before SMMU */
    sim_init(sim, hfi_mem);
    sim->fail_rcg_update = 1;
    assert(gg_a750_start(&ops, &cfg, &res, scratch, 64u, &perf_v1, &perf_v2, &bw) == GG_A750_ERR_CLOCK);
    assert(res.phase == GG_A750_PH_CLOCK && res.smmu_active == 0u);

    /* 6. Non-idle SMMU slot refuses activation */
    sim_init(sim, hfi_mem);
    sim->smmu[GG_A750_SMMU_SMR_BASE / 4u] = 0x80000001u;
    assert(gg_a750_start(&ops, &cfg, &res, scratch, 64u, &perf_v1, &perf_v2, &bw) == GG_A750_ERR_SMMU);
    assert(res.phase == GG_A750_PH_SMMU && res.smmu_active == 0u);

    /* 7. TCM readback mismatch aborts before SCM/CM3 reset release */
    sim_init(sim, hfi_mem);
    sim->fail_tcm_rb = 1;
    assert(gg_a750_start(&ops, &cfg, &res, scratch, 64u, &perf_v1, &perf_v2, &bw) == GG_A750_ERR_TCM_READBACK);
    assert(res.phase == GG_A750_PH_TCM_LOAD && sim->scm_calls == 0u);

    /* 8. SCM error aborts before GMU reset release */
    sim_init(sim, hfi_mem);
    sim->fail_scm = 1;
    assert(gg_a750_start(&ops, &cfg, &res, scratch, 64u, &perf_v1, &perf_v2, &bw) == GG_A750_ERR_SCM);
    assert(res.phase == GG_A750_PH_SCM_INIT && res.scm_rc == 6 && res.rolled_back == 0u);

    /* 9. CM3 FW_INIT_RESULT timeout rolls back CM3_SYSRESET=1 */
    sim_init(sim, hfi_mem);
    sim->fail_fw_init = 1;
    assert(gg_a750_start(&ops, &cfg, &res, scratch, 64u, &perf_v1, &perf_v2, &bw) == GG_A750_ERR_FW_TIMEOUT);
    assert(res.phase == GG_A750_PH_CM3_START && res.rolled_back == 1u);
    assert(sim->gmu[(GG_A750_W_CM3_SYSRESET * 4u - GG_A750_GMU_FIRST) / 4u] == 1u);

    /* 10. HFI_CTRL_STATUS timeout rolls back CM3_SYSRESET=1 */
    sim_init(sim, hfi_mem);
    sim->fail_hfi_init = 1;
    assert(gg_a750_start(&ops, &cfg, &res, scratch, 64u, &perf_v1, &perf_v2, &bw) == GG_A750_ERR_HFI_TIMEOUT);
    assert(res.phase == GG_A750_PH_CM3_START && res.rolled_back == 1u);

    /* 11. HFI NMI during BW_TABLE aborts immediately & rolls back */
    sim_init(sim, hfi_mem);
    sim->fail_nmi = 1;
    assert(gg_a750_start(&ops, &cfg, &res, scratch, 64u, &perf_v1, &perf_v2, &bw) == GG_A750_ERR_FAULT);
    assert(res.phase == GG_A750_PH_HFI_HANDSHAKE && res.acks_ok == 0x1u && res.rolled_back == 1u);

    /* 12. HFI firmware error ACK on CORE_FW_START aborts & rolls back */
    sim_init(sim, hfi_mem);
    sim->fail_hfi_ack_at = 3;
    assert(gg_a750_start(&ops, &cfg, &res, scratch, 64u, &perf_v1, &perf_v2, &bw) == GG_A750_ERR_HFI_ACK);
    assert(res.phase == GG_A750_PH_HFI_HANDSHAKE && res.acks_ok == 0x3u &&
           res.core_start_ack_err == 0xbad00001u && res.rolled_back == 1u);

    /* 13. OOB_GPU timeout rolls back */
    sim_init(sim, hfi_mem);
    sim->fail_oob = 1;
    assert(gg_a750_start(&ops, &cfg, &res, scratch, 64u, &perf_v1, &perf_v2, &bw) == GG_A750_ERR_OOB_TIMEOUT);
    assert(res.phase == GG_A750_PH_OOB_GPU && res.acks_ok == 0x1fu && res.rolled_back == 1u);

    /* 14. OOB_GPU ACKed but GX stayed off -> GG_A750_ERR_GX_OFF + rollback */
    sim_init(sim, hfi_mem);
    sim->fail_gx_on = 1;
    assert(gg_a750_start(&ops, &cfg, &res, scratch, 64u, &perf_v1, &perf_v2, &bw) == GG_A750_ERR_GX_OFF);
    assert(res.phase == GG_A750_PH_OOB_GPU && res.oob_ack_ok == 1u && res.gx_on == 0u && res.rolled_back == 1u);

    /* 15. Post-OOB SMMU CB2 fault -> GG_A750_ERR_FAULT + rollback */
    sim_init(sim, hfi_mem);
    sim->inject_cb2_fault = 1;
    assert(gg_a750_start(&ops, &cfg, &res, scratch, 64u, &perf_v1, &perf_v2, &bw) == GG_A750_ERR_FAULT);
    assert(res.cb2_fsr == 0x40000002u && res.rolled_back == 1u);

    /* 16. Null arguments rejected */
    assert(gg_a750_start(NULL, &cfg, &res, scratch, 64u, &perf_v1, &perf_v2, &bw) == GG_A750_ERR_ARG);
    assert(strcmp(gg_a750_phase_name(GG_A750_PH_DONE), "done") == 0);
    assert(strcmp(gg_a750_phase_name(99u), "invalid") == 0);

    free(hfi_mem);
    free(cdb);
    free(sim);
    puts("A750 G3-LIVE bring-up engine: PLL1/RCG 625MHz, SMMU CB2+CB0, TCM, SCM, PDC/RSCC, 5 HFI ACKs, OOB_GPU/GX_ON & 15 failure/rollback cases passed");
    return 0;
}
