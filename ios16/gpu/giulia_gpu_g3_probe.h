/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Pure C11/C++17 Milestone G3 read-only diagnostics for Adreno 750v2 (SM8650).
 *
 * 1. gg_g3_audit_cmd_db(): validates a read-only Qualcomm cmd-db window
 *    (0x81c60000 / 0x20000), extracts live SM8650 ARC (gfx/mx/cx/gmxc) and
 *    BCM (SH0/MC0/ACV/CN0) vote addresses, and verifies that our legacy
 *    3-queue HFI PERF_TABLE and BW_TABLE builders succeed and cross-check
 *    cleanly against the live database.
 * 2. gg_g3_gmu_probe(): read-only, prerequisite-gated snapshot of SM8650
 *    GPUCC (CX/GX GDSC, PLL1, GMU/HUB RCGs & CBCRs, SMMU vote clock),
 *    GPU SMMU (sCR0, ID0..ID2, GFSR), and GMU CX (CM3_SYSRESET,
 *    CM3_FW_INIT_RESULT, GFX_PWR_CLK_STATUS, HFI_CTRL_STATUS, plus a 1 ms
 *    glitch-free 64-bit ALWAYS_ON_COUNTER ticking proof).
 *
 * Zero kernel headers, zero floating point, zero device writes.
 */
#ifndef GIULIA_GPU_G3_PROBE_H
#define GIULIA_GPU_G3_PROBE_H

#include <stdint.h>
#include <stddef.h>
#include "giulia_gpu_cmd_db.h"
#include "giulia_gpu_a750_legacy_hfi.h"

enum {
    /* Read-only MMIO windows matching SM8650 runtime.dtb */
    GG_G3_WIN_GCC               = 0u,   /* 0x00171000, size 0x1000 */
    GG_G3_WIN_GPUCC             = 1u,   /* 0x03d90000, size 0x9800 */
    GG_G3_WIN_SMMU              = 2u,   /* 0x03da0000, size 0x1000 */
    GG_G3_WIN_GMU               = 3u,   /* 0x03d7c000, size 0x4000 */
    GG_G3_WINDOWS               = 4u,

    /* 16 KiB page-aligned read-only GMU CX AO window (0x03d7c000..0x03d7ffff) */
    GG_G3_GMU_WIN_BASE          = 0x03d7c000u,
    GG_G3_GMU_WIN_BYTES         = 0x4000u,

    /* GCC window (0x00171000) offsets */
    GG_G3_OFF_GCC_CFG           = 0x0004u,  /* 0x00171004 gcc_gpu_cfg_ahb_clk */

    /* GPUCC window (0x03d90000) offsets (verified against runtime.dtb & ClockDxe) */
    GG_G3_OFF_GPUCC_PLL1_MODE   = 0x1000u,  /* 0x03d91000 gpu_cc_pll1 MODE */
    GG_G3_OFF_GPUCC_SMMU_CLK    = 0x7000u,  /* 0x03d97000 gpu_cc_hlos1_vote_gpu_smmu_clk */
    GG_G3_OFF_GPUCC_GX_GDSC     = 0x905cu,  /* 0x03d9905c gpu_cc_gx_gdsc */
    GG_G3_OFF_GPUCC_CX_GDSC     = 0x9108u,  /* 0x03d99108 gpu_cc_cx_gdsc */
    GG_G3_OFF_GPUCC_GMU_CBCR    = 0x913cu,  /* 0x03d9913c gpu_cc_cx_gmu_clk */
    GG_G3_OFF_GPUCC_CX_HW       = 0x9168u,  /* 0x03d99168 gpu_cc_cx_hw_ctrl */
    GG_G3_OFF_GPUCC_GMU_RCG_CMD = 0x9318u,  /* 0x03d99318 gpu_cc_gmu_clk_src CMD_RCGR */
    GG_G3_OFF_GPUCC_GMU_RCG_CFG = 0x931cu,  /* 0x03d9931c gpu_cc_gmu_clk_src CFG_RCGR */
    GG_G3_OFF_GPUCC_HUB_CBCR    = 0x93e8u,  /* 0x03d993e8 gpu_cc_hub_aon_clk */
    GG_G3_OFF_GPUCC_HUB_RCG_CMD = 0x93ecu,  /* 0x03d993ec gpu_cc_hub_clk_src CMD_RCGR */
    GG_G3_OFF_GPUCC_HUB_RCG_CFG = 0x93f0u,  /* 0x03d993f0 gpu_cc_hub_clk_src CFG_RCGR */

    /* GPU SMMU window (0x03da0000) offsets */
    GG_G3_OFF_SMMU_SCR0         = 0x0000u,  /* 0x03da0000 SMMU_sCR0 */
    GG_G3_OFF_SMMU_ID0          = 0x0020u,  /* 0x03da0020 SMMU_ID0 */
    GG_G3_OFF_SMMU_ID1          = 0x0024u,  /* 0x03da0024 SMMU_ID1 */
    GG_G3_OFF_SMMU_ID2          = 0x0028u,  /* 0x03da0028 SMMU_ID2 */
    GG_G3_OFF_SMMU_GFSR         = 0x0048u,  /* 0x03da0048 SMMU_GFSR */

    /* GMU CX window (0x03d7c000) offsets: 0x03d00000 + 4*word - 0x03d7c000 */
    GG_G3_OFF_GMU_SYSRESET      = 0x2000u,  /* 0x03d7e000 word 0x1f800 CM3_SYSRESET */
    GG_G3_OFF_GMU_FW_INIT       = 0x2070u,  /* 0x03d7e070 word 0x1f81c CM3_FW_INIT_RESULT */
    GG_G3_OFF_GMU_AON_LO        = 0x2200u,  /* 0x03d7e200 word 0x1f880 ALWAYS_ON_COUNTER_L */
    GG_G3_OFF_GMU_AON_HI        = 0x2204u,  /* 0x03d7e204 word 0x1f881 ALWAYS_ON_COUNTER_H */
    GG_G3_OFF_GMU_GX_PWR_CLK    = 0x2340u,  /* 0x03d7e340 word 0x1f8d0 GFX_PWR_CLK_STATUS */
    GG_G3_OFF_GMU_HFI_STATUS    = 0x2600u,  /* 0x03d7e600 word 0x1f980 HFI_CTRL_STATUS */

    /* Expected SM8650 reference encodings (verified from gpucc-pineapple.c:
     * gpu_cc_parent_map_1 maps P_GPU_CC_PLL1_OUT_MAIN -> 3; div=2 -> hid=3). */
    GG_G3_AON_DELAY_US          = 1000u,        /* 1 ms ticking sample window */
    GG_G3_SMMU_ID0_EXPECTED     = 0x4c017e18u,  /* SM8650 GPU SMMU ID0 */
    GG_G3_GMU_RCG_CFG_MASK      = 0x0000071fu,  /* SRC_SEL[10:8] | SRC_DIV[4:0] */
    GG_G3_GMU_RCG_CFG_625MHZ    = 0x00000303u,  /* gpu_cc_pll1_out_main / 2 = 625 MHz */

    /* Probe outcome stages */
    GG_G3_STAGE_START           = 0u,
    GG_G3_STAGE_CFG_OFF         = 1u,
    GG_G3_STAGE_CX_OFF          = 2u,
    GG_G3_STAGE_CLOCK_OFF       = 3u,
    GG_G3_STAGE_PROBED          = 4u,
    GG_G3_STAGE_IO_ERROR        = 5u
};

/* Field validity bit positions in gg_g3_probe_report.valid_fields */
enum {
    GG_G3_F_GCC_CFG     = 0u,
    GG_G3_F_CX_GDSC     = 1u,
    GG_G3_F_CX_HW       = 2u,
    GG_G3_F_GX_GDSC     = 3u,
    GG_G3_F_PLL1_MODE   = 4u,
    GG_G3_F_GMU_RCG_CMD = 5u,
    GG_G3_F_GMU_RCG_CFG = 6u,
    GG_G3_F_GMU_CBCR    = 7u,
    GG_G3_F_HUB_CBCR    = 8u,
    GG_G3_F_HUB_RCG_CMD = 9u,
    GG_G3_F_HUB_RCG_CFG = 10u,
    GG_G3_F_SMMU_CLK    = 11u,
    GG_G3_F_SMMU_SCR0   = 12u,
    GG_G3_F_SMMU_ID0    = 13u,
    GG_G3_F_SMMU_ID1    = 14u,
    GG_G3_F_SMMU_ID2    = 15u,
    GG_G3_F_SMMU_GFSR   = 16u,
    GG_G3_F_SYSRESET    = 17u,
    GG_G3_F_FW_INIT     = 18u,
    GG_G3_F_GX_PWR_CLK  = 19u,
    GG_G3_F_HFI_STATUS  = 20u,
    GG_G3_F_AON_BEFORE  = 21u,
    GG_G3_F_AON_AFTER   = 22u,
    GG_G3_F_ALL_MASK    = (1u << 23) - 1u
};

struct gg_g3_probe_io {
    void *cookie;
    int (*read)(void *cookie, unsigned window, uint32_t offset, uint32_t *value);
    int (*delay_us)(void *cookie, unsigned us);
};

struct gg_g3_probe_report {
    uint32_t stage;
    uint32_t valid_fields;
    uint32_t gcc_cfg;
    uint32_t cx_gdsc;
    uint32_t cx_hw;
    uint32_t gx_gdsc;
    uint32_t pll1_mode;
    uint32_t gmu_rcg_cmd;
    uint32_t gmu_rcg_cfg;
    uint32_t gmu_cbcr;
    uint32_t hub_cbcr;
    uint32_t hub_rcg_cmd;
    uint32_t hub_rcg_cfg;
    uint32_t smmu_clk;
    uint32_t smmu_scr0;
    uint32_t smmu_id0;
    uint32_t smmu_id1;
    uint32_t smmu_id2;
    uint32_t smmu_gfsr;
    uint32_t cm3_sysreset;
    uint32_t fw_init_result;
    uint32_t gx_pwr_clk_status;
    uint32_t hfi_ctrl_status;
    uint64_t aon_before;
    uint64_t aon_after;
    uint64_t aon_delta;
    uint32_t aon_ticking;
    uint32_t reset_held;
    uint32_t smmu_id_ok;
    uint32_t gmu_rcg_625;
    uint32_t gx_pwr_on;
    uint32_t window;
    uint32_t offset;
    uint32_t expected;
    uint32_t observed;
    uint32_t mask;
    uint32_t compared;
    int      io_error;
};

struct gg_g3_cmddb_audit {
    int                   validate_rc;
    uint32_t              version;
    uint32_t              magic;
    int                   gfx_rc;
    int                   mx_rc;
    int                   cx_rc;
    int                   gmxc_rc;
    struct gg_cmd_db_arc  gfx;
    struct gg_cmd_db_arc  mx;
    struct gg_cmd_db_arc  cx;
    struct gg_cmd_db_arc  gmxc;
    int                   sh0_rc;
    int                   mc0_rc;
    int                   acv_rc;
    int                   cn0_rc;
    struct gg_cmd_db_bcm  sh0;
    struct gg_cmd_db_bcm  mc0;
    struct gg_cmd_db_bcm  acv;
    struct gg_cmd_db_bcm  cn0;
    int                   perf_rc;
    int                   perf_hdr_rc;
    int                   bw_rc;
    int                   bw_hdr_rc;
    uint32_t              gx_uses_gmxc;
    uint32_t              num_gpu_levels;
    uint32_t              num_gmu_levels;
    uint32_t              gx_vote_min;
    uint32_t              gx_vote_max;
    uint32_t              cx_vote_260;
    uint32_t              cx_vote_625;
    uint32_t              bw_level_num;
    uint32_t              ddr_cmds_num;
    uint32_t              cnoc_cmds_num;
    uint32_t              ddr_wait_bitmask;
    uint32_t              cnoc_wait_bitmask;
    uint32_t              sh0_vote_max;
    uint32_t              mc0_vote_max;
    uint32_t              acv_vote_max;
    uint32_t              cn0_vote_on;
    uint32_t              tables_valid;
    uint32_t              ok;
};

static inline uint32_t gg_g3_window_base(unsigned window)
{
    static const uint32_t bases[GG_G3_WINDOWS] = {
        0x00171000u, 0x03d90000u, 0x03da0000u, (uint32_t)GG_G3_GMU_WIN_BASE
    };
    return window < (unsigned)GG_G3_WINDOWS ? bases[window] : 0u;
}

static inline const char *gg_g3_stage_name(unsigned stage)
{
    static const char *const names[] = {
        "start", "cfg-off", "cx-off", "clock-off", "probed", "io-error"
    };
    return stage < (unsigned)(sizeof(names) / sizeof(names[0])) ? names[stage] : "invalid";
}

static inline int gg_g3_probe_read_reg(const struct gg_g3_probe_io *io,
                                       struct gg_g3_probe_report *r,
                                       unsigned window, uint32_t offset,
                                       unsigned field_bit, uint32_t *out)
{
    uint32_t value = 0u;
    int err;

    r->window = window;
    r->offset = offset;
    err = io->read(io->cookie, window, offset, &value);
    r->io_error = err;
    if (err) {
        r->observed = value;
        r->stage = (uint32_t)GG_G3_STAGE_IO_ERROR;
        return 0;
    }
    *out = value;
    if (field_bit < 32u)
        r->valid_fields |= (1u << field_bit);
    if (value == UINT32_MAX) {
        r->observed = value;
        r->stage = (uint32_t)GG_G3_STAGE_IO_ERROR;
        return 0;
    }
    return 1;
}

static inline int gg_g3_probe_expect(struct gg_g3_probe_report *r,
                                     unsigned stage, unsigned window, uint32_t offset,
                                     uint32_t observed, uint32_t mask, uint32_t expected)
{
    if ((observed & mask) == expected)
        return 1;
    r->stage = stage;
    r->window = window;
    r->offset = offset;
    r->observed = observed;
    r->mask = mask;
    r->expected = expected;
    r->compared = 1u;
    return 0;
}

/* Glitch-free 64-bit snapshot of GMU ALWAYS_ON_COUNTER (bounded: at most 1 retry).
 * Accepts a legitimate 32-bit low-word rollover value of 0xffffffff as long as
 * the full 64-bit reading is not dead-bus 0xffffffffffffffff. */
static inline int gg_g3_probe_read_aon64(const struct gg_g3_probe_io *io,
                                         struct gg_g3_probe_report *r,
                                         unsigned field_bit, uint64_t *out)
{
    uint32_t hi1 = 0u, lo = 0u, hi2 = 0u;
    uint64_t combined;

    r->window = (uint32_t)GG_G3_WIN_GMU;
    r->offset = (uint32_t)GG_G3_OFF_GMU_AON_HI;
    r->io_error = io->read(io->cookie, GG_G3_WIN_GMU, GG_G3_OFF_GMU_AON_HI, &hi1);
    if (r->io_error) {
        r->observed = hi1;
        r->stage = (uint32_t)GG_G3_STAGE_IO_ERROR;
        return 0;
    }

    r->offset = (uint32_t)GG_G3_OFF_GMU_AON_LO;
    r->io_error = io->read(io->cookie, GG_G3_WIN_GMU, GG_G3_OFF_GMU_AON_LO, &lo);
    if (r->io_error) {
        r->observed = lo;
        r->stage = (uint32_t)GG_G3_STAGE_IO_ERROR;
        return 0;
    }

    r->offset = (uint32_t)GG_G3_OFF_GMU_AON_HI;
    r->io_error = io->read(io->cookie, GG_G3_WIN_GMU, GG_G3_OFF_GMU_AON_HI, &hi2);
    if (r->io_error) {
        r->observed = hi2;
        r->stage = (uint32_t)GG_G3_STAGE_IO_ERROR;
        return 0;
    }

    if (hi2 != hi1) {
        r->offset = (uint32_t)GG_G3_OFF_GMU_AON_LO;
        r->io_error = io->read(io->cookie, GG_G3_WIN_GMU, GG_G3_OFF_GMU_AON_LO, &lo);
        if (r->io_error) {
            r->observed = lo;
            r->stage = (uint32_t)GG_G3_STAGE_IO_ERROR;
            return 0;
        }
    }

    combined = ((uint64_t)hi2 << 32) | (uint64_t)lo;
    if (hi2 == UINT32_MAX && lo == UINT32_MAX) {
        r->observed = UINT32_MAX;
        r->stage = (uint32_t)GG_G3_STAGE_IO_ERROR;
        return 0;
    }
    *out = combined;
    if (field_bit < 32u)
        r->valid_fields |= (1u << field_bit);
    return 1;
}

static inline void gg_g3_gmu_probe(const struct gg_g3_probe_io *io,
                                   struct gg_g3_probe_report *r)
{
    size_t i;
    int delay_err;

    if (!r)
        return;
    for (i = 0u; i < sizeof(*r); ++i)
        ((unsigned char *)r)[i] = 0u;

    if (!io || !io->read || !io->delay_us) {
        r->stage = (uint32_t)GG_G3_STAGE_IO_ERROR;
        r->io_error = -1;
        return;
    }

    /* Step 1: GCC GPU CFG AHB gate must be enabled before any GPUCC access. */
    if (!gg_g3_probe_read_reg(io, r, GG_G3_WIN_GCC, GG_G3_OFF_GCC_CFG,
                              GG_G3_F_GCC_CFG, &r->gcc_cfg))
        return;
    if (!gg_g3_probe_expect(r, GG_G3_STAGE_CFG_OFF, GG_G3_WIN_GCC,
                            GG_G3_OFF_GCC_CFG, r->gcc_cfg, 1u, 1u))
        return;

    /* Step 2: GPUCC CX GDSC must be uncollapsed and HW-confirmed PWR_ON. */
    if (!gg_g3_probe_read_reg(io, r, GG_G3_WIN_GPUCC, GG_G3_OFF_GPUCC_CX_GDSC,
                              GG_G3_F_CX_GDSC, &r->cx_gdsc) ||
        !gg_g3_probe_read_reg(io, r, GG_G3_WIN_GPUCC, GG_G3_OFF_GPUCC_CX_HW,
                              GG_G3_F_CX_HW, &r->cx_hw))
        return;
    if (!gg_g3_probe_expect(r, GG_G3_STAGE_CX_OFF, GG_G3_WIN_GPUCC,
                            GG_G3_OFF_GPUCC_CX_HW, r->cx_hw, 0x80000000u, 0x80000000u) ||
        !gg_g3_probe_expect(r, GG_G3_STAGE_CX_OFF, GG_G3_WIN_GPUCC,
                            GG_G3_OFF_GPUCC_CX_GDSC, r->cx_gdsc, 1u, 0u))
        return;

    /* Step 3: GPUCC GX GDSC, PLL1, GMU/HUB RCGs & CBCRs, and SMMU vote clock. */
    if (!gg_g3_probe_read_reg(io, r, GG_G3_WIN_GPUCC, GG_G3_OFF_GPUCC_GX_GDSC,
                              GG_G3_F_GX_GDSC, &r->gx_gdsc) ||
        !gg_g3_probe_read_reg(io, r, GG_G3_WIN_GPUCC, GG_G3_OFF_GPUCC_PLL1_MODE,
                              GG_G3_F_PLL1_MODE, &r->pll1_mode) ||
        !gg_g3_probe_read_reg(io, r, GG_G3_WIN_GPUCC, GG_G3_OFF_GPUCC_GMU_RCG_CMD,
                              GG_G3_F_GMU_RCG_CMD, &r->gmu_rcg_cmd) ||
        !gg_g3_probe_read_reg(io, r, GG_G3_WIN_GPUCC, GG_G3_OFF_GPUCC_GMU_RCG_CFG,
                              GG_G3_F_GMU_RCG_CFG, &r->gmu_rcg_cfg) ||
        !gg_g3_probe_read_reg(io, r, GG_G3_WIN_GPUCC, GG_G3_OFF_GPUCC_GMU_CBCR,
                              GG_G3_F_GMU_CBCR, &r->gmu_cbcr) ||
        !gg_g3_probe_read_reg(io, r, GG_G3_WIN_GPUCC, GG_G3_OFF_GPUCC_HUB_CBCR,
                              GG_G3_F_HUB_CBCR, &r->hub_cbcr) ||
        !gg_g3_probe_read_reg(io, r, GG_G3_WIN_GPUCC, GG_G3_OFF_GPUCC_HUB_RCG_CMD,
                              GG_G3_F_HUB_RCG_CMD, &r->hub_rcg_cmd) ||
        !gg_g3_probe_read_reg(io, r, GG_G3_WIN_GPUCC, GG_G3_OFF_GPUCC_HUB_RCG_CFG,
                              GG_G3_F_HUB_RCG_CFG, &r->hub_rcg_cfg) ||
        !gg_g3_probe_read_reg(io, r, GG_G3_WIN_GPUCC, GG_G3_OFF_GPUCC_SMMU_CLK,
                              GG_G3_F_SMMU_CLK, &r->smmu_clk))
        return;

    r->gmu_rcg_625 = ((r->gmu_rcg_cfg & (uint32_t)GG_G3_GMU_RCG_CFG_MASK) ==
                      (uint32_t)GG_G3_GMU_RCG_CFG_625MHZ) ? 1u : 0u;

    /* Require voted GMU + SMMU clocks before touching SMMU or GMU CX windows. */
    if (!gg_g3_probe_expect(r, GG_G3_STAGE_CLOCK_OFF, GG_G3_WIN_GPUCC,
                            GG_G3_OFF_GPUCC_SMMU_CLK, r->smmu_clk, 1u, 1u) ||
        !gg_g3_probe_expect(r, GG_G3_STAGE_CLOCK_OFF, GG_G3_WIN_GPUCC,
                            GG_G3_OFF_GPUCC_GMU_CBCR, r->gmu_cbcr, 1u, 1u))
        return;

    /* Step 4: GPU SMMU identification & global status (read-only). */
    if (!gg_g3_probe_read_reg(io, r, GG_G3_WIN_SMMU, GG_G3_OFF_SMMU_SCR0,
                              GG_G3_F_SMMU_SCR0, &r->smmu_scr0) ||
        !gg_g3_probe_read_reg(io, r, GG_G3_WIN_SMMU, GG_G3_OFF_SMMU_ID0,
                              GG_G3_F_SMMU_ID0, &r->smmu_id0) ||
        !gg_g3_probe_read_reg(io, r, GG_G3_WIN_SMMU, GG_G3_OFF_SMMU_ID1,
                              GG_G3_F_SMMU_ID1, &r->smmu_id1) ||
        !gg_g3_probe_read_reg(io, r, GG_G3_WIN_SMMU, GG_G3_OFF_SMMU_ID2,
                              GG_G3_F_SMMU_ID2, &r->smmu_id2) ||
        !gg_g3_probe_read_reg(io, r, GG_G3_WIN_SMMU, GG_G3_OFF_SMMU_GFSR,
                              GG_G3_F_SMMU_GFSR, &r->smmu_gfsr))
        return;

    r->smmu_id_ok = (r->smmu_id0 == (uint32_t)GG_G3_SMMU_ID0_EXPECTED) ? 1u : 0u;

    /* Step 5: GMU CX registers & 1 ms 19.2 MHz ALWAYS_ON_COUNTER ticking proof. */
    if (!gg_g3_probe_read_reg(io, r, GG_G3_WIN_GMU, GG_G3_OFF_GMU_SYSRESET,
                              GG_G3_F_SYSRESET, &r->cm3_sysreset) ||
        !gg_g3_probe_read_reg(io, r, GG_G3_WIN_GMU, GG_G3_OFF_GMU_FW_INIT,
                              GG_G3_F_FW_INIT, &r->fw_init_result) ||
        !gg_g3_probe_read_reg(io, r, GG_G3_WIN_GMU, GG_G3_OFF_GMU_GX_PWR_CLK,
                              GG_G3_F_GX_PWR_CLK, &r->gx_pwr_clk_status) ||
        !gg_g3_probe_read_reg(io, r, GG_G3_WIN_GMU, GG_G3_OFF_GMU_HFI_STATUS,
                              GG_G3_F_HFI_STATUS, &r->hfi_ctrl_status))
        return;

    r->reset_held = ((r->cm3_sysreset & 1u) == 1u) ? 1u : 0u;
    r->gx_pwr_on = ((r->gx_pwr_clk_status & 3u) == 0u) ? 1u : 0u;

    if (!gg_g3_probe_read_aon64(io, r, GG_G3_F_AON_BEFORE, &r->aon_before))
        return;

    delay_err = io->delay_us(io->cookie, (unsigned)GG_G3_AON_DELAY_US);
    if (delay_err) {
        r->io_error = delay_err;
        r->stage = (uint32_t)GG_G3_STAGE_IO_ERROR;
        return;
    }

    if (!gg_g3_probe_read_aon64(io, r, GG_G3_F_AON_AFTER, &r->aon_after))
        return;

    r->aon_delta = (r->aon_after >= r->aon_before) ? (r->aon_after - r->aon_before) : 0u;
    r->aon_ticking = (r->aon_delta > 0u) ? 1u : 0u;
    r->stage = (uint32_t)GG_G3_STAGE_PROBED;
}

static inline int gg_g3_audit_cmd_db(const void *buf, size_t len,
                                     struct gg_g3_cmddb_audit *out,
                                     struct ggl_hfi_msg_perf_table *perf,
                                     struct ggl_hfi_msg_bw_table *bw)
{
    size_t i;
    uint32_t lvl;
    int tables_ok = 1;

    if (!out || !perf || !bw)
        return GG_CMD_DB_ERR_ARG;

    for (i = 0u; i < sizeof(*out); ++i)
        ((unsigned char *)out)[i] = 0u;

    out->validate_rc = GG_CMD_DB_ERR_ARG;
    out->gfx_rc = GG_CMD_DB_ERR_NOT_FOUND;
    out->mx_rc = GG_CMD_DB_ERR_NOT_FOUND;
    out->cx_rc = GG_CMD_DB_ERR_NOT_FOUND;
    out->gmxc_rc = GG_CMD_DB_ERR_NOT_FOUND;
    out->sh0_rc = GG_CMD_DB_ERR_NOT_FOUND;
    out->mc0_rc = GG_CMD_DB_ERR_NOT_FOUND;
    out->acv_rc = GG_CMD_DB_ERR_NOT_FOUND;
    out->cn0_rc = GG_CMD_DB_ERR_NOT_FOUND;
    out->perf_rc = GGL_HFI_CMD_DB_ERROR;
    out->perf_hdr_rc = GGL_HFI_INVALID;
    out->bw_rc = GGL_HFI_CMD_DB_ERROR;
    out->bw_hdr_rc = GGL_HFI_INVALID;

    if (buf && len >= 8u) {
        const uint8_t *raw = (const uint8_t *)buf;
        out->version = gg_cmd_db_le32(raw + 0u);
        out->magic = gg_cmd_db_le32(raw + 4u);
    }

    out->validate_rc = gg_cmd_db_validate(buf, len);
    if (out->validate_rc != GG_CMD_DB_OK)
        return out->validate_rc;

    out->gfx_rc  = gg_cmd_db_read_arc(buf, len, "gfx.lvl",  &out->gfx);
    out->mx_rc   = gg_cmd_db_read_arc(buf, len, "mx.lvl",   &out->mx);
    out->cx_rc   = gg_cmd_db_read_arc(buf, len, "cx.lvl",   &out->cx);
    out->gmxc_rc = gg_cmd_db_read_arc(buf, len, "gmxc.lvl", &out->gmxc);

    out->sh0_rc  = gg_cmd_db_read_bcm(buf, len, "SH0", &out->sh0);
    out->mc0_rc  = gg_cmd_db_read_bcm(buf, len, "MC0", &out->mc0);
    out->acv_rc  = gg_cmd_db_read_bcm(buf, len, "ACV", &out->acv);
    out->cn0_rc  = gg_cmd_db_read_bcm(buf, len, "CN0", &out->cn0);

    out->gx_uses_gmxc = (out->gmxc_rc == GG_CMD_DB_OK) ? 1u : 0u;

    out->perf_rc = ggl_hfi_build_perf_table(buf, len, 1u, perf);
    if (out->perf_rc == GGL_HFI_OK) {
        out->perf_hdr_rc = ggl_hfi_validate_packet_header(
            (const uint32_t *)perf, (uint32_t)GGL_HFI_PERF_TABLE_WORDS,
            (uint32_t)GGL_HFI_H2F_MSG_PERF_TABLE);
        out->num_gpu_levels = perf->num_gpu_levels;
        out->num_gmu_levels = perf->num_gmu_levels;
        out->gx_vote_min = perf->gx_votes[1].vote;
        out->gx_vote_max = perf->gx_votes[GGL_SM8650_GPU_PWRLEVELS - 1u].vote;
        out->cx_vote_260 = perf->cx_votes[1].vote;
        out->cx_vote_625 = perf->cx_votes[GGL_SM8650_GMU_PWRLEVELS - 1u].vote;
    }

    out->bw_rc = ggl_hfi_build_bw_table(buf, len, 2u, bw);
    if (out->bw_rc == GGL_HFI_OK) {
        out->bw_hdr_rc = ggl_hfi_validate_packet_header(
            (const uint32_t *)bw, (uint32_t)GGL_HFI_BW_TABLE_WORDS,
            (uint32_t)GGL_HFI_H2F_MSG_BW_TABLE);
        out->bw_level_num = bw->bw_level_num;
        out->ddr_cmds_num = bw->ddr_cmds_num;
        out->cnoc_cmds_num = bw->cnoc_cmds_num;
        out->ddr_wait_bitmask = bw->ddr_wait_bitmask;
        out->cnoc_wait_bitmask = bw->cnoc_wait_bitmask;
        out->sh0_vote_max = bw->ddr_cmds_data[GGL_SM8650_DDR_BW_LEVELS - 1u][0];
        out->mc0_vote_max = bw->ddr_cmds_data[GGL_SM8650_DDR_BW_LEVELS - 1u][1];
        out->acv_vote_max = bw->ddr_cmds_data[GGL_SM8650_DDR_BW_LEVELS - 1u][2];
        out->cn0_vote_on = bw->cnoc_cmds_data[1][0];
    }

    /* Cross-verify both generated legacy HFI tables against parsed cmd-db entries. */
    if (out->perf_rc != GGL_HFI_OK || out->perf_hdr_rc != GGL_HFI_OK ||
        out->bw_rc != GGL_HFI_OK || out->bw_hdr_rc != GGL_HFI_OK) {
        tables_ok = 0;
    } else {
        if (perf->num_gpu_levels != (uint32_t)GGL_SM8650_GPU_PWRLEVELS ||
            perf->num_gmu_levels != (uint32_t)GGL_SM8650_GMU_PWRLEVELS ||
            perf->gx_votes[0].vote != 0u || perf->cx_votes[0].vote != 0u)
            tables_ok = 0;
        for (lvl = 1u; lvl < (uint32_t)GGL_SM8650_GPU_PWRLEVELS; ++lvl) {
            if (perf->gx_votes[lvl].vote == 0u || perf->gx_votes[lvl].freq_khz == 0u)
                tables_ok = 0;
        }
        for (lvl = 1u; lvl < (uint32_t)GGL_SM8650_GMU_PWRLEVELS; ++lvl) {
            if (perf->cx_votes[lvl].vote == 0u || perf->cx_votes[lvl].freq_khz == 0u)
                tables_ok = 0;
        }
        if (bw->bw_level_num != (uint32_t)GGL_SM8650_DDR_BW_LEVELS ||
            bw->ddr_cmds_num != 3u || bw->cnoc_cmds_num != 1u ||
            bw->ddr_wait_bitmask == 0u || bw->cnoc_wait_bitmask != 1u ||
            bw->ddr_cmds_addrs[0] != out->sh0.addr ||
            bw->ddr_cmds_addrs[1] != out->mc0.addr ||
            bw->ddr_cmds_addrs[2] != out->acv.addr ||
            bw->cnoc_cmds_addrs[0] != out->cn0.addr)
            tables_ok = 0;
        for (lvl = 1u; lvl < (uint32_t)GGL_SM8650_DDR_BW_LEVELS; ++lvl) {
            if ((bw->ddr_cmds_data[lvl][0] & (uint32_t)GGL_BCM_VALID_MASK) == 0u ||
                (bw->ddr_cmds_data[lvl][1] & (uint32_t)GGL_BCM_VALID_MASK) == 0u ||
                (bw->ddr_cmds_data[lvl][2] & (uint32_t)GGL_BCM_VALID_MASK) == 0u)
                tables_ok = 0;
        }
    }

    out->tables_valid = tables_ok ? 1u : 0u;
    if (out->gfx_rc == GG_CMD_DB_OK && out->mx_rc == GG_CMD_DB_OK &&
        out->cx_rc == GG_CMD_DB_OK && out->sh0_rc == GG_CMD_DB_OK &&
        out->mc0_rc == GG_CMD_DB_OK && out->acv_rc == GG_CMD_DB_OK &&
        out->cn0_rc == GG_CMD_DB_OK && out->tables_valid) {
        out->ok = 1u;
        return GG_CMD_DB_OK;
    }

    return GG_CMD_DB_ERR_CORRUPT;
}

#endif
