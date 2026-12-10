/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Pure C11/C++17 Milestone G3-LIVE Adreno 750v2 (SM8650, chip_id=0x43051401)
 * GMU bring-up & 3-queue legacy HFI handshake state machine.
 *
 * Verified against:
 *   - OnePlus SM8650 pinned gpucc-pineapple.c + clk-alpha-pll.c (LUCID_OLE PLL1
 *     1250 MHz -> gpu_cc_gmu_clk_src parent_map_1 src=3, hid_div=3 -> 0x303 = 625 MHz)
 *   - OnePlus SM8650 pinned adreno_gen7_gmu.c + adreno_gen7_hfi.c + gen7_reg.h
 *   - Ace 5 live hardware captures (scripts/gpu-native-hwsched.py,
 *     wave2-test2-gpu3-g2-g3-live.log)
 *   - Mainline Linux drivers/gpu/drm/msm/adreno/a6xx_{gmu,hfi}.c
 *
 * Zero kernel headers, zero floating point, zero implicit global state.
 * Every MMIO access goes through caller-supplied ESR.ISV=1 callbacks.
 */
#ifndef GIULIA_GPU_A750_START_H
#define GIULIA_GPU_A750_START_H

#include <stdint.h>
#include <stddef.h>
#include "giulia_gpu_pack.h"
#include "giulia_gpu_cmd_db.h"
#include "giulia_gpu_a750_legacy_hfi.h"

enum {
    /* MMIO window identifiers */
    GG_A750_WIN_GCC     = 0u,   /* 0x00171000 / 0x01000 */
    GG_A750_WIN_GPUCC   = 1u,   /* 0x03d90000 / 0x09800 */
    GG_A750_WIN_SMMU    = 2u,   /* 0x03da0000 / 0x40000 */
    GG_A750_WIN_GMU     = 3u,   /* 0x03d68000 / 0x37000 (words 0x1a000..0x27bff) */
    GG_A750_WIN_RSCC    = 4u,   /* 0x03d50000 / 0x04000 */
    GG_A750_WIN_PDC     = 5u,   /* 0x0b284000 / 0x04000 */
    GG_A750_WIN_GPU     = 6u,   /* 0x03d00000 / 0x10000 */
    GG_A750_WINDOWS     = 7u,

    /* Physical bases and sizes (from Ace 5 runtime.dtb) */
    GG_A750_GCC_BASE    = 0x00171000u, GG_A750_GCC_BYTES   = 0x00001000u,
    GG_A750_GPUCC_BASE  = 0x03d90000u, GG_A750_GPUCC_BYTES = 0x00009800u,
    GG_A750_SMMU_BASE   = 0x03da0000u, GG_A750_SMMU_BYTES  = 0x00040000u,
    GG_A750_GMU_BASE    = 0x03d68000u, GG_A750_GMU_BYTES   = 0x00037000u,
    GG_A750_GMU_FIRST   = 0x00068000u, GG_A750_GMU_LAST    = 0x0009f000u,
    GG_A750_RSCC_BASE   = 0x03d50000u, GG_A750_RSCC_BYTES  = 0x00004000u,
    GG_A750_PDC_BASE    = 0x0b284000u, GG_A750_PDC_BYTES   = 0x00004000u,
    GG_A750_GPU_BASE    = 0x03d00000u, GG_A750_GPU_BYTES   = 0x00010000u,

    /* GCC offsets (base 0x00171000) */
    GG_A750_GCC_CFG     = 0x0004u,
    GG_A750_GCC_MEMNOC  = 0x0010u,
    GG_A750_GCC_DVM     = 0x0018u,

    /* GPUCC LUCID_OLE PLL1 offsets (base 0x03d90000, gpu_cc_pll1 @ +0x1000) */
    GG_A750_PLL1_MODE        = 0x1000u,
    GG_A750_PLL1_OPMODE      = 0x1004u,
    GG_A750_PLL1_STATUS      = 0x100cu,
    GG_A750_PLL1_L_VAL       = 0x1010u,
    GG_A750_PLL1_ALPHA_VAL   = 0x1014u,
    GG_A750_PLL1_USER_CTL    = 0x1018u,
    GG_A750_PLL1_USER_CTL_U  = 0x101cu,
    GG_A750_PLL1_CFG_CTL     = 0x1020u,
    GG_A750_PLL1_CFG_CTL_U   = 0x1024u,
    GG_A750_PLL1_CFG_CTL_U1  = 0x1028u,
    GG_A750_PLL1_TEST_CTL    = 0x102cu,
    GG_A750_PLL1_TEST_CTL_U  = 0x1030u,
    GG_A750_PLL1_TEST_CTL_U1 = 0x1034u,
    GG_A750_PLL1_TEST_CTL_U2 = 0x1038u,

    /* LUCID_OLE PLL1 1250 MHz constants (gpucc-pineapple.c + ClockDxe.efi) */
    GG_A750_PLL_OUTCTRL      = 0x00000001u,
    GG_A750_PLL_RESET_N      = 0x00000004u,
    GG_A750_PLL_LOCK_DET     = 0x80000000u,
    GG_A750_PLL_STANDBY      = 0x00000000u,
    GG_A750_PLL_RUN          = 0x00000001u,
    GG_A750_PLL1_L_1250MHZ   = 0x44440041u, /* ringosc=0x44, cal_l=0x44, L=65 */
    GG_A750_PLL1_ALPHA_1250  = 0x00001aaau, /* 19.2*(65 + 6826/65536) = 1250 MHz */
    GG_A750_PLL1_USER_VAL    = 0x00000007u, /* PLL_OUT_MASK = 0x7 */
    GG_A750_PLL1_USER_U_VAL  = 0x00000005u,
    GG_A750_PLL1_CFG_VAL     = 0x20485699u,
    GG_A750_PLL1_CFG_U_VAL   = 0x00182261u,
    GG_A750_PLL1_CFG_U1_VAL  = 0x82aa299cu,
    GG_A750_PLL1_TEST_VAL    = 0x00000000u,
    GG_A750_PLL1_TEST_U_VAL  = 0x00000003u,
    GG_A750_PLL1_TEST_U1_VAL = 0x00009000u,
    GG_A750_PLL1_TEST_U2_VAL = 0x00000034u,

    /* GPUCC clock/GDSC offsets (base 0x03d90000) */
    GG_A750_GPUCC_SMMU_CLK    = 0x7000u,
    GG_A750_GPUCC_GX_GDSC     = 0x905cu,
    GG_A750_GPUCC_CX_GDSC     = 0x9108u,
    GG_A750_GPUCC_GMU_CBCR    = 0x913cu,
    GG_A750_GPUCC_CX_HW       = 0x9168u,
    GG_A750_GPUCC_GMU_RCG_CMD = 0x9318u,
    GG_A750_GPUCC_GMU_RCG_CFG = 0x931cu,
    GG_A750_GMU_RCG_MASK      = 0x0000071fu,
    GG_A750_GMU_RCG_625MHZ    = 0x00000303u, /* src=3 (PLL1_MAIN), hid=3 (/2) */

    /* GPU SMMU offsets (base 0x03da0000) */
    GG_A750_SMMU_ID0          = 0x00020u,
    GG_A750_SMMU_GFSR         = 0x00048u,
    GG_A750_SMMU_SMR_BASE     = 0x00800u,
    GG_A750_SMMU_S2CR_BASE    = 0x00c00u,
    GG_A750_SMMU_CBAR_BASE    = 0x01000u,
    GG_A750_SMMU_CBA2R_BASE   = 0x01800u,
    GG_A750_SMMU_PRR_LO       = 0x06008u,
    GG_A750_SMMU_PRR_HI       = 0x0600cu,
    GG_A750_SMMU_CB_BASE      = 0x20000u,
    GG_A750_SMMU_CB_STRIDE    = 0x01000u,
    GG_A750_SMMU_SLOTS        = 24u,
    GG_A750_SMMU_BANKS        = 22u,
    GG_A750_SMMU_ID0_SM8650   = 0x4c017e18u,
    GG_A750_SMMU_FAULT_MASK   = 0xc00001feu,
    GG_A750_SMMU_GMU_BANK     = 2u,
    GG_A750_SMMU_GMU_SLOT     = 0u,
    GG_A750_SMMU_GMU_SID      = 5u,
    GG_A750_SMMU_GMU_ASID     = 0x750u,
    GG_A750_SMMU_GPU_BANK     = 0u,
    GG_A750_SMMU_GPU_SLOT     = 1u,
    GG_A750_SMMU_GPU_SID      = 0u,
    GG_A750_SMMU_GPU_ASID     = 0x752u,
    GG_A750_SMMU_GPU_ACTLR    = 0x32bu,

    /* GMU register word offsets (relative to 0x03d00000, inside 0x03d68000..0x03d9f000) */
    GG_A750_W_ITCM_START      = 0x1b400u,
    GG_A750_W_DTCM_START      = 0x1c400u,
    GG_A750_W_VER_CORE        = 0x1d3f8u, /* 0x1c400 + 0xff8 */
    GG_A750_W_VER_POWER       = 0x1d3fau, /* 0x1c400 + 0xffa */
    GG_A750_W_VER_HFI         = 0x1d3fcu, /* 0x1c400 + 0xffc */
    GG_A750_W_ICACHE_CFG      = 0x1f400u,
    GG_A750_W_DCACHE_CFG      = 0x1f401u,
    GG_A750_W_SYS_BUS_CFG     = 0x1f40fu,
    GG_A750_W_CM3_SYSRESET    = 0x1f800u,
    GG_A750_W_CM3_BOOT_CFG    = 0x1f801u,
    GG_A750_W_CM3_FW_INIT     = 0x1f81cu,
    GG_A750_W_CM3_CFG         = 0x1f82du,
    GG_A750_W_GFX_PWR_CLK     = 0x1f8d0u,
    GG_A750_W_FAL_INTF        = 0x1f8f0u,
    GG_A750_W_FALNEXT_INTF    = 0x1f8f1u,
    GG_A750_W_HFI_STATUS      = 0x1f980u,
    GG_A750_W_HFI_QTBL_INFO   = 0x1f984u,
    GG_A750_W_HFI_QTBL_ADDR   = 0x1f985u,
    GG_A750_W_HFI_INIT        = 0x1f986u,
    GG_A750_W_GMU2HOST_CLR    = 0x1f991u,
    GG_A750_W_GMU2HOST_INFO   = 0x1f992u,
    GG_A750_W_GMU2HOST_MASK   = 0x1f993u,
    GG_A750_W_HOST2GMU_SET    = 0x1f994u,
    GG_A750_W_GENERAL_8       = 0x1f9cdu,
    GG_A750_W_GENERAL_9       = 0x1f9ceu,
    GG_A750_W_GENERAL_10      = 0x1f9cfu,
    GG_A750_W_GENERAL_11      = 0x1f9d0u,
    GG_A750_W_AO_IRQ_CLR      = 0x23b04u,
    GG_A750_W_AO_IRQ_STATUS   = 0x23b05u,
    GG_A750_W_AO_IRQ_MASK     = 0x23b06u,
    GG_A750_W_AHB_FENCE_CTRL  = 0x23b10u,
    GG_A750_W_AHB_FENCE_RNG0  = 0x23b11u,

    /* GPU window (0x03d00000) byte offsets */
    GG_A750_GPU_RBBM_STATUS   = 0x00840u, /* word 0x210 */
    GG_A750_GPU_GBIF_HALT     = 0x0f114u, /* word 0x3c45 */

    /* PDC window (0x0b284000) byte offsets */
    GG_A750_PDC_ENABLE        = 0x00500u, /* 0x0b280000 + 4*0x1140 */
    GG_A750_PDC_SEQ_START     = 0x00520u, /* 0x0b280000 + 4*0x1148 */

    /* Fixed A750v2 values */
    GG_A750_AHB_FENCE_VAL     = 0x80c808a0u, /* BIT(31) | (0x32<<18) | 0x8a0 */
    GG_A750_CM3_CFG_VAL       = 0x00004052u,
    GG_A750_BOOT_CFG_VAL      = 0x00000002u,
    GG_A750_FW_INIT_MASK      = 0x000001ffu,
    GG_A750_FW_INIT_OK        = 0x00000100u,
    GG_A750_FW_NMI_MASK       = 0x00000e00u,
    GG_A750_INTR_CM3_FAULT    = 0x00008000u,
    GG_A750_OOB_GPU_SET_BIT   = (1u << 30),
    GG_A750_OOB_GPU_CLR_BIT   = (1u << 31),
    GG_A750_OOB_GPU_ACK_BIT   = (1u << 31),
    GG_A750_HFI_DOORBELL_BIT  = 0x00000001u,

    /* Poll bounds */
    GG_A750_POLL_CLK_ITERS    = 500u,  /* 500 * 10us = 5 ms */
    GG_A750_POLL_TLB_ITERS    = 500u,  /* 500 * 10us = 5 ms */
    GG_A750_POLL_FW_ITERS     = 1000u, /* 1000 * 100us = 100 ms */
    GG_A750_POLL_HFI_ITERS    = 500u,  /* 500 * 100us = 50 ms */
    GG_A750_POLL_ACK_ITERS    = 1000u, /* 1000 * 100us = 100 ms */
    GG_A750_POLL_OOB_ITERS    = 1000u, /* 1000 * 100us = 100 ms */

    /* Bring-up phases */
    GG_A750_PH_NONE           = 0u,
    GG_A750_PH_PREFLIGHT      = 1u,
    GG_A750_PH_CLOCK          = 2u,
    GG_A750_PH_SMMU           = 3u,
    GG_A750_PH_TCM_LOAD       = 4u,
    GG_A750_PH_SCM_INIT       = 5u,
    GG_A750_PH_GMU_CFG        = 6u,
    GG_A750_PH_CM3_START      = 7u,
    GG_A750_PH_HFI_HANDSHAKE  = 8u,
    GG_A750_PH_OOB_GPU        = 9u,
    GG_A750_PH_DONE           = 10u,

    /* Error codes */
    GG_A750_OK                = 0,
    GG_A750_ERR_ARG           = 1,
    GG_A750_ERR_PREFLIGHT     = 2,
    GG_A750_ERR_CMD_DB        = 3,
    GG_A750_ERR_FIRMWARE      = 4,
    GG_A750_ERR_IO            = 5,
    GG_A750_ERR_CLOCK         = 6,
    GG_A750_ERR_SMMU          = 7,
    GG_A750_ERR_TCM_READBACK  = 8,
    GG_A750_ERR_SCM           = 9,
    GG_A750_ERR_FW_TIMEOUT    = 10,
    GG_A750_ERR_HFI_TIMEOUT   = 11,
    GG_A750_ERR_HFI_ACK       = 12,
    GG_A750_ERR_OOB_TIMEOUT   = 13,
    GG_A750_ERR_GX_OFF        = 14,
    GG_A750_ERR_FAULT         = 15
};

struct gg_a750_ops {
    void *cookie;
    int (*read32)(void *cookie, unsigned window, uint32_t offset, uint32_t *value);
    int (*write32)(void *cookie, unsigned window, uint32_t offset, uint32_t value);
    int (*read64)(void *cookie, unsigned window, uint32_t offset, uint64_t *value);
    int (*write64)(void *cookie, unsigned window, uint32_t offset, uint64_t value);
    int (*barrier)(void *cookie);
    int (*delay_us)(void *cookie, unsigned us);
    int (*scm_gpu_init)(void *cookie, int *scm_rc);
    int (*cache_publish)(void *cookie, const void *ptr, size_t bytes);
};

struct gg_a750_config {
    uint64_t    gmu_root_pa;
    uint64_t    gpu_root_pa;
    uint64_t    prr_page_pa;
    void       *hfi_cpu;
    size_t      hfi_bytes;
    uint32_t    hfi_iova;
    uint32_t    log_iova;
    uint32_t    log_bytes;
    uint32_t    vrb_iova;
    const void *gmu_fw;
    size_t      gmu_fw_bytes;
    const void *cmd_db;
    size_t      cmd_db_bytes;
};

struct gg_a750_result {
    uint32_t phase;
    int      error;
    int      sub_error;
    uint32_t pll1_mode_before;
    uint32_t pll1_mode_after;
    uint32_t gmu_rcg_cfg_before;
    uint32_t gmu_rcg_cfg_after;
    uint32_t clock_switched;
    uint32_t prr_written;
    uint32_t smmu_active;
    uint32_t smmu_gfsr;
    uint32_t cb2_fsr;
    uint32_t cb0_fsr;
    uint32_t tcm_dwords;
    uint32_t ver_core;
    uint32_t ver_power;
    uint32_t ver_hfi;
    int      scm_rc;
    uint32_t fw_init_result;
    uint32_t hfi_ctrl_status;
    uint32_t perf_msg_id;
    uint32_t perf_ack_err;
    uint32_t bw_ack_err;
    uint32_t core_start_ack_err;
    uint32_t start_ack_err;
    uint32_t vote_ack_err;
    uint32_t acks_ok;
    uint32_t dbg_drained;
    uint32_t oob_ack_ok;
    uint32_t gx_gdsc_before;
    uint32_t gx_gdsc_after;
    uint32_t gx_pwr_clk_before;
    uint32_t gx_pwr_clk_after;
    uint32_t gx_on;
    uint32_t ahb_fence_ctrl;
    uint32_t rbbm_status;
    uint32_t rbbm_status_valid;
    uint32_t gmu_irq_info;
    uint32_t ao_irq_status;
    uint32_t rolled_back;
};

static inline const char *gg_a750_phase_name(unsigned phase)
{
    static const char *const names[] = {
        "none", "preflight", "clock", "smmu", "tcm-load",
        "scm-init", "gmu-cfg", "cm3-start", "hfi-handshake",
        "oob-gpu", "done"
    };
    return phase < (unsigned)(sizeof(names) / sizeof(names[0])) ? names[phase] : "invalid";
}

static inline int gg_a750_gmu_rd(const struct gg_a750_ops *ops, uint32_t word, uint32_t *val)
{
    uint64_t byte_off = (uint64_t)word * 4u;
    if (byte_off < (uint64_t)GG_A750_GMU_FIRST || byte_off + 4u > (uint64_t)GG_A750_GMU_LAST)
        return 1;
    return ops->read32(ops->cookie, GG_A750_WIN_GMU, (uint32_t)(byte_off - GG_A750_GMU_FIRST), val);
}

static inline int gg_a750_gmu_wr(const struct gg_a750_ops *ops, uint32_t word, uint32_t val)
{
    uint64_t byte_off = (uint64_t)word * 4u;
    if (byte_off < (uint64_t)GG_A750_GMU_FIRST || byte_off + 4u > (uint64_t)GG_A750_GMU_LAST)
        return 1;
    return ops->write32(ops->cookie, GG_A750_WIN_GMU, (uint32_t)(byte_off - GG_A750_GMU_FIRST), val);
}

static inline int gg_a750_wr_verify(const struct gg_a750_ops *ops, unsigned win,
                                    uint32_t off, uint32_t val, uint32_t expected)
{
    uint32_t rb = 0u;
    if (ops->write32(ops->cookie, win, off, val) || ops->barrier(ops->cookie))
        return 1;
    if (ops->read32(ops->cookie, win, off, &rb))
        return 1;
    return rb == expected ? 0 : 2;
}

static inline int gg_a750_gmu_wr_verify(const struct gg_a750_ops *ops, uint32_t word, uint32_t val)
{
    uint32_t rb = 0u;
    if (gg_a750_gmu_wr(ops, word, val) || ops->barrier(ops->cookie))
        return 1;
    if (gg_a750_gmu_rd(ops, word, &rb))
        return 1;
    return rb == val ? 0 : 2;
}

static inline int gg_a750_poll32(const struct gg_a750_ops *ops, unsigned win, uint32_t off,
                                 uint32_t mask, uint32_t expected,
                                 unsigned max_iters, unsigned delay_us, uint32_t *last_out)
{
    unsigned i;
    uint32_t v = 0u;
    for (i = 0u; i < max_iters; ++i) {
        if (ops->read32(ops->cookie, win, off, &v))
            return GG_A750_ERR_IO;
        if (last_out)
            *last_out = v;
        if ((v & mask) == expected)
            return GG_A750_OK;
        if (i + 1u < max_iters && ops->delay_us(ops->cookie, delay_us))
            return GG_A750_ERR_IO;
    }
    return GG_A750_ERR_FW_TIMEOUT;
}

static inline int gg_a750_gmu_poll(const struct gg_a750_ops *ops, uint32_t word,
                                   uint32_t mask, uint32_t expected,
                                   unsigned max_iters, unsigned delay_us, uint32_t *last_out)
{
    uint64_t byte_off = (uint64_t)word * 4u;
    if (byte_off < (uint64_t)GG_A750_GMU_FIRST || byte_off + 4u > (uint64_t)GG_A750_GMU_LAST)
        return GG_A750_ERR_IO;
    return gg_a750_poll32(ops, GG_A750_WIN_GMU, (uint32_t)(byte_off - GG_A750_GMU_FIRST),
                          mask, expected, max_iters, delay_us, last_out);
}

static inline int gg_a750_pa_valid(uint64_t pa)
{
    return pa != 0u && (pa & 4095u) == 0u && pa < (UINT64_C(1) << 36);
}

static inline int gg_a750_smmu_program_bank(const struct gg_a750_ops *ops,
                                            unsigned bank, unsigned slot,
                                            uint32_t sid, uint32_t asid,
                                            uint64_t root_pa, int set_actlr,
                                            uint32_t actlr_val)
{
    uint32_t cb = (uint32_t)GG_A750_SMMU_CB_BASE + bank * (uint32_t)GG_A750_SMMU_CB_STRIDE;
    uint64_t ttbr0 = ((uint64_t)asid << 48) | root_pa;
    uint64_t ttbr1 = ((uint64_t)asid << 48);
    uint64_t rb64 = 0u;
    uint32_t v = 0u;

    if (gg_a750_wr_verify(ops, GG_A750_WIN_SMMU, GG_A750_SMMU_CBA2R_BASE + 4u * bank, 1u, 1u) ||
        gg_a750_wr_verify(ops, GG_A750_WIN_SMMU, GG_A750_SMMU_CBAR_BASE + 4u * bank, 0x1f300u, 0x1f300u) ||
        gg_a750_wr_verify(ops, GG_A750_WIN_SMMU, cb + 0x10u, 0x38011u, 0x38071u) ||
        gg_a750_wr_verify(ops, GG_A750_WIN_SMMU, cb + 0x30u, 0x80802020u, 0x80802020u))
        return GG_A750_ERR_SMMU;

    if (ops->write64(ops->cookie, GG_A750_WIN_SMMU, cb + 0x20u, ttbr0) ||
        ops->write64(ops->cookie, GG_A750_WIN_SMMU, cb + 0x28u, ttbr1) ||
        ops->barrier(ops->cookie))
        return GG_A750_ERR_IO;
    if (ops->read64(ops->cookie, GG_A750_WIN_SMMU, cb + 0x20u, &rb64) || rb64 != ttbr0)
        return GG_A750_ERR_SMMU;
    if (ops->read64(ops->cookie, GG_A750_WIN_SMMU, cb + 0x28u, &rb64) || rb64 != ttbr1)
        return GG_A750_ERR_SMMU;

    if (gg_a750_wr_verify(ops, GG_A750_WIN_SMMU, cb + 0x38u, 0xff44u, 0xff44u) ||
        gg_a750_wr_verify(ops, GG_A750_WIN_SMMU, cb + 0x3cu, 0u, 0u))
        return GG_A750_ERR_SMMU;

    if (set_actlr && gg_a750_wr_verify(ops, GG_A750_WIN_SMMU, cb + 0x04u, actlr_val, actlr_val))
        return GG_A750_ERR_SMMU;

    /* Clear stale faults, invalidate TLB, sync */
    if (ops->write32(ops->cookie, GG_A750_WIN_SMMU, cb + 0x58u, 0xffffffffu) ||
        ops->write32(ops->cookie, GG_A750_WIN_SMMU, cb + 0x618u, 0u) ||
        ops->write32(ops->cookie, GG_A750_WIN_SMMU, cb + 0x7f0u, 0xffffffffu) ||
        ops->barrier(ops->cookie))
        return GG_A750_ERR_IO;
    if (gg_a750_poll32(ops, GG_A750_WIN_SMMU, cb + 0x7f4u, 1u, 0u,
                       GG_A750_POLL_TLB_ITERS, 10u, &v) != GG_A750_OK)
        return GG_A750_ERR_SMMU;

    /* Enable stage-1 translation (SCTLR=0x1027 -> readback 0x27) */
    if (gg_a750_wr_verify(ops, GG_A750_WIN_SMMU, cb + 0x00u, 0x1027u, 0x27u))
        return GG_A750_ERR_SMMU;

    /* Route stream SID -> context bank */
    if (gg_a750_wr_verify(ops, GG_A750_WIN_SMMU, GG_A750_SMMU_SMR_BASE + 4u * slot,
                          0x80000000u | sid, 0x80000000u | sid) ||
        gg_a750_wr_verify(ops, GG_A750_WIN_SMMU, GG_A750_SMMU_S2CR_BASE + 4u * slot,
                          bank, bank))
        return GG_A750_ERR_SMMU;

    return GG_A750_OK;
}

static inline void gg_a750_hfi_barrier_bridge(void *cookie)
{
    const struct gg_a750_ops *ops = (const struct gg_a750_ops *)cookie;
    if (ops && ops->barrier)
        (void)ops->barrier(ops->cookie);
}

static inline int gg_a750_hfi_send_and_ack(const struct gg_a750_ops *ops,
                                           struct ggl_hfi_io *hfi_io,
                                           const uint32_t *pkt, uint32_t dwords,
                                           struct gg_a750_result *res,
                                           uint32_t *ack_err_out)
{
    uint32_t rx[GGL_HFI_ACK_MAX_WORDS];
    uint32_t dbg[GGL_HFI_ACK_MAX_WORDS];
    uint32_t rx_words = 0u, dbg_words = 0u;
    struct ggl_hfi_ack ack;
    unsigned i;
    int rc;

    rc = ggl_hfi_enqueue(hfi_io, pkt, dwords);
    if (rc != GGL_HFI_OK) {
        res->sub_error = rc;
        return GG_A750_ERR_HFI_ACK;
    }

    /* Ring HOST2GMU HFI doorbell (BIT 0) */
    if (gg_a750_gmu_wr(ops, GG_A750_W_HOST2GMU_SET, GG_A750_HFI_DOORBELL_BIT) ||
        ops->barrier(ops->cookie))
        return GG_A750_ERR_IO;

    for (i = 0u; i < (unsigned)GG_A750_POLL_ACK_ITERS; ++i) {
        uint32_t fw_st = 0u, irq_info = 0u, cb2_fsr = 0u;

        /* Drain bounded debug queue entries so GMU debug ring never stalls */
        while (ggl_hfi_dequeue(hfi_io, GGL_HFI_DBG_QUEUE, dbg,
                               GGL_HFI_ACK_MAX_WORDS, &dbg_words) == GGL_HFI_OK) {
            res->dbg_drained++;
            if (res->dbg_drained > 64u)
                break;
        }

        rc = ggl_hfi_dequeue(hfi_io, GGL_HFI_MSG_QUEUE, rx,
                             GGL_HFI_ACK_MAX_WORDS, &rx_words);
        if (rc == GGL_HFI_OK) {
            (void)gg_a750_gmu_wr(ops, GG_A750_W_GMU2HOST_CLR, GG_A750_HFI_DOORBELL_BIT);
            rc = ggl_hfi_parse_ack(rx, rx_words, pkt[0], &ack);
            if (ack_err_out)
                *ack_err_out = ack.error;
            if (rc != GGL_HFI_OK) {
                res->sub_error = rc;
                return GG_A750_ERR_HFI_ACK;
            }
            return GG_A750_OK;
        }
        if (rc != GGL_HFI_EMPTY) {
            res->sub_error = rc;
            return GG_A750_ERR_HFI_ACK;
        }

        /* Early fault abort: NMI in FW_INIT_RESULT[11:9], CM3 fault, or CB2 fault */
        if (gg_a750_gmu_rd(ops, GG_A750_W_CM3_FW_INIT, &fw_st) == 0 &&
            (fw_st & (uint32_t)GG_A750_FW_NMI_MASK) != 0u) {
            res->fw_init_result = fw_st;
            res->sub_error = (int)fw_st;
            return GG_A750_ERR_FAULT;
        }
        if (gg_a750_gmu_rd(ops, GG_A750_W_GMU2HOST_INFO, &irq_info) == 0 &&
            (irq_info & (uint32_t)GG_A750_INTR_CM3_FAULT) != 0u) {
            res->gmu_irq_info = irq_info;
            res->sub_error = (int)irq_info;
            return GG_A750_ERR_FAULT;
        }
        if (ops->read32(ops->cookie, GG_A750_WIN_SMMU,
                        GG_A750_SMMU_CB_BASE + GG_A750_SMMU_GMU_BANK * GG_A750_SMMU_CB_STRIDE + 0x58u,
                        &cb2_fsr) == 0 &&
            (cb2_fsr & (uint32_t)GG_A750_SMMU_FAULT_MASK) != 0u) {
            res->cb2_fsr = cb2_fsr;
            res->sub_error = (int)cb2_fsr;
            return GG_A750_ERR_FAULT;
        }

        if (i + 1u < (unsigned)GG_A750_POLL_ACK_ITERS && ops->delay_us(ops->cookie, 100u))
            return GG_A750_ERR_IO;
    }

    return GG_A750_ERR_HFI_TIMEOUT;
}

static inline void gg_a750_snapshot_faults(const struct gg_a750_ops *ops,
                                           struct gg_a750_result *res)
{
    uint32_t v = 0u;
    if (ops->read32(ops->cookie, GG_A750_WIN_SMMU, GG_A750_SMMU_GFSR, &v) == 0)
        res->smmu_gfsr = v;
    if (ops->read32(ops->cookie, GG_A750_WIN_SMMU,
                    GG_A750_SMMU_CB_BASE + GG_A750_SMMU_GMU_BANK * GG_A750_SMMU_CB_STRIDE + 0x58u, &v) == 0)
        res->cb2_fsr = v;
    if (ops->read32(ops->cookie, GG_A750_WIN_SMMU,
                    GG_A750_SMMU_CB_BASE + GG_A750_SMMU_GPU_BANK * GG_A750_SMMU_CB_STRIDE + 0x58u, &v) == 0)
        res->cb0_fsr = v;
    if (gg_a750_gmu_rd(ops, GG_A750_W_CM3_FW_INIT, &v) == 0)
        res->fw_init_result = v;
    if (gg_a750_gmu_rd(ops, GG_A750_W_GMU2HOST_INFO, &v) == 0)
        res->gmu_irq_info = v;
    if (gg_a750_gmu_rd(ops, GG_A750_W_AO_IRQ_STATUS, &v) == 0)
        res->ao_irq_status = v;
}

static inline int gg_a750_rollback(const struct gg_a750_ops *ops,
                                   struct gg_a750_result *res,
                                   int err, int cm3_released, int oob_requested)
{
    res->error = err;
    gg_a750_snapshot_faults(ops, res);
    if (oob_requested) {
        (void)gg_a750_gmu_wr(ops, GG_A750_W_HOST2GMU_SET, GG_A750_OOB_GPU_CLR_BIT);
        (void)ops->barrier(ops->cookie);
    }
    if (cm3_released) {
        (void)gg_a750_gmu_wr(ops, GG_A750_W_CM3_SYSRESET, 1u);
        (void)ops->barrier(ops->cookie);
        res->rolled_back = 1u;
    }
    return err;
}

static inline int gg_a750_start(const struct gg_a750_ops *ops,
                                const struct gg_a750_config *cfg,
                                struct gg_a750_result *res,
                                struct gg_fw_block *fw_scratch, size_t fw_cap,
                                struct ggl_hfi_msg_perf_table *perf_v1,
                                struct ggl_hfi_msg_perf_table_v2 *perf_v2,
                                struct ggl_hfi_msg_bw_table *bw)
{
    size_t i, fw_count = 0u;
    uint32_t v = 0u, v2 = 0u;
    int cm3_released = 0, oob_requested = 0;
    struct ggl_hfi_io hfi_io;
    struct ggl_hfi_msg_core_fw_start core_msg;
    struct ggl_hfi_msg_start start_msg;
    struct ggl_hfi_msg_gx_bw_perf_vote vote_msg;
    int rc;

    if (!res)
        return GG_A750_ERR_ARG;
    for (i = 0u; i < sizeof(*res); ++i)
        ((unsigned char *)res)[i] = 0u;

    if (!ops || !ops->read32 || !ops->write32 || !ops->read64 || !ops->write64 ||
        !ops->barrier || !ops->delay_us || !ops->scm_gpu_init || !ops->cache_publish ||
        !cfg || !fw_scratch || !fw_cap || !perf_v1 || !perf_v2 || !bw) {
        res->error = GG_A750_ERR_ARG;
        return GG_A750_ERR_ARG;
    }

    /* Phase 1: Pre-flight validation (ZERO device writes) */
    res->phase = GG_A750_PH_PREFLIGHT;
    if (!gg_a750_pa_valid(cfg->gmu_root_pa) || !gg_a750_pa_valid(cfg->gpu_root_pa) ||
        !gg_a750_pa_valid(cfg->prr_page_pa) || !cfg->hfi_cpu ||
        cfg->hfi_bytes < (size_t)GGL_HFI_BYTES || (cfg->hfi_iova & 4095u) ||
        (cfg->log_iova & 4095u) || !cfg->log_bytes || (cfg->log_bytes & 4095u) ||
        (cfg->vrb_iova & 4095u) || !cfg->gmu_fw || !cfg->gmu_fw_bytes ||
        !cfg->cmd_db || !cfg->cmd_db_bytes) {
        res->error = GG_A750_ERR_ARG;
        return GG_A750_ERR_ARG;
    }

    if (gg_fw_plan((const uint8_t *)cfg->gmu_fw, cfg->gmu_fw_bytes,
                   fw_scratch, fw_cap, &fw_count) != GG_FW_OK) {
        res->error = GG_A750_ERR_FIRMWARE;
        return GG_A750_ERR_FIRMWARE;
    }

    /* Pre-validate live cmd-db and pre-build all HFI tables before any write */
    rc = gg_cmd_db_validate(cfg->cmd_db, cfg->cmd_db_bytes);
    if (rc != GG_CMD_DB_OK) {
        res->sub_error = rc;
        res->error = GG_A750_ERR_CMD_DB;
        return GG_A750_ERR_CMD_DB;
    }
    if (ggl_hfi_build_perf_table(cfg->cmd_db, cfg->cmd_db_bytes, 1u, perf_v1) != GGL_HFI_OK ||
        ggl_hfi_build_perf_table_v2(cfg->cmd_db, cfg->cmd_db_bytes, 1u, perf_v2) != GGL_HFI_OK ||
        ggl_hfi_build_bw_table(cfg->cmd_db, cfg->cmd_db_bytes, 2u, bw) != GGL_HFI_OK) {
        res->error = GG_A750_ERR_CMD_DB;
        return GG_A750_ERR_CMD_DB;
    }

    /* Verify live GCC/GPUCC/SMMU/CM3-reset prerequisites before any mutation */
    if (ops->read32(ops->cookie, GG_A750_WIN_GCC, GG_A750_GCC_CFG, &v) || (v & 1u) != 1u ||
        ops->read32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_GPUCC_CX_GDSC, &v) || (v & 1u) != 0u ||
        ops->read32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_GPUCC_CX_HW, &v) || (v & 0x80000000u) == 0u ||
        ops->read32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_GPUCC_GMU_CBCR, &v) || (v & 1u) != 1u ||
        ops->read32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_GPUCC_SMMU_CLK, &v) || (v & 1u) != 1u ||
        ops->read32(ops->cookie, GG_A750_WIN_SMMU, GG_A750_SMMU_ID0, &v) || v != (uint32_t)GG_A750_SMMU_ID0_SM8650 ||
        ops->read32(ops->cookie, GG_A750_WIN_SMMU, GG_A750_SMMU_GFSR, &v) || v != 0u ||
        gg_a750_gmu_rd(ops, GG_A750_W_CM3_SYSRESET, &v) || v != 1u) {
        res->error = GG_A750_ERR_PREFLIGHT;
        return GG_A750_ERR_PREFLIGHT;
    }

    /* Phase 2: Ensure GCC bus gates un-HWCG'd + lock PLL1 (1250 MHz) + GMU RCG 625 MHz */
    res->phase = GG_A750_PH_CLOCK;
    if (ops->read32(ops->cookie, GG_A750_WIN_GCC, GG_A750_GCC_CFG, &v) ||
        ops->write32(ops->cookie, GG_A750_WIN_GCC, GG_A750_GCC_CFG, v & ~2u) ||
        ops->read32(ops->cookie, GG_A750_WIN_GCC, GG_A750_GCC_MEMNOC, &v) ||
        ops->write32(ops->cookie, GG_A750_WIN_GCC, GG_A750_GCC_MEMNOC, v & ~2u) ||
        ops->barrier(ops->cookie)) {
        res->error = GG_A750_ERR_IO;
        return GG_A750_ERR_IO;
    }
    if (ops->read32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_PLL1_MODE, &res->pll1_mode_before) ||
        ops->read32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_GPUCC_GMU_RCG_CFG, &res->gmu_rcg_cfg_before)) {
        res->error = GG_A750_ERR_IO;
        return GG_A750_ERR_IO;
    }
    res->pll1_mode_after = res->pll1_mode_before;
    res->gmu_rcg_cfg_after = res->gmu_rcg_cfg_before;

    if ((res->gmu_rcg_cfg_before & (uint32_t)GG_A750_GMU_RCG_MASK) != (uint32_t)GG_A750_GMU_RCG_625MHZ) {
        uint32_t opmode = 0u;
        if (ops->read32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_PLL1_OPMODE, &opmode)) {
            res->error = GG_A750_ERR_IO;
            return GG_A750_ERR_IO;
        }
        /* Lock LUCID_OLE gpu_cc_pll1 at 1250 MHz if not already running & locked */
        if ((res->pll1_mode_before & ((uint32_t)GG_A750_PLL_LOCK_DET | (uint32_t)GG_A750_PLL_OUTCTRL)) !=
                ((uint32_t)GG_A750_PLL_LOCK_DET | (uint32_t)GG_A750_PLL_OUTCTRL) ||
            (opmode & (uint32_t)GG_A750_PLL_RUN) == 0u) {
            if (ops->write32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_PLL1_MODE,
                             res->pll1_mode_before & ~(uint32_t)GG_A750_PLL_OUTCTRL) ||
                ops->write32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_PLL1_OPMODE, GG_A750_PLL_STANDBY) ||
                ops->barrier(ops->cookie) ||
                ops->write32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_PLL1_L_VAL, GG_A750_PLL1_L_1250MHZ) ||
                ops->write32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_PLL1_ALPHA_VAL, GG_A750_PLL1_ALPHA_1250) ||
                ops->write32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_PLL1_CFG_CTL, GG_A750_PLL1_CFG_VAL) ||
                ops->write32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_PLL1_CFG_CTL_U, GG_A750_PLL1_CFG_U_VAL) ||
                ops->write32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_PLL1_CFG_CTL_U1, GG_A750_PLL1_CFG_U1_VAL) ||
                ops->write32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_PLL1_TEST_CTL, GG_A750_PLL1_TEST_VAL) ||
                ops->write32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_PLL1_TEST_CTL_U, GG_A750_PLL1_TEST_U_VAL) ||
                ops->write32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_PLL1_TEST_CTL_U1, GG_A750_PLL1_TEST_U1_VAL) ||
                ops->write32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_PLL1_TEST_CTL_U2, GG_A750_PLL1_TEST_U2_VAL) ||
                ops->write32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_PLL1_USER_CTL, GG_A750_PLL1_USER_VAL) ||
                ops->write32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_PLL1_USER_CTL_U, GG_A750_PLL1_USER_U_VAL) ||
                ops->barrier(ops->cookie)) {
                res->error = GG_A750_ERR_IO;
                return GG_A750_ERR_IO;
            }
            if (ops->read32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_PLL1_MODE, &v) ||
                ops->write32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_PLL1_MODE, v | (uint32_t)GG_A750_PLL_RESET_N) ||
                ops->write32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_PLL1_OPMODE, GG_A750_PLL_RUN) ||
                ops->barrier(ops->cookie)) {
                res->error = GG_A750_ERR_IO;
                return GG_A750_ERR_IO;
            }
            if (gg_a750_poll32(ops, GG_A750_WIN_GPUCC, GG_A750_PLL1_MODE,
                               GG_A750_PLL_LOCK_DET, GG_A750_PLL_LOCK_DET,
                               GG_A750_POLL_CLK_ITERS, 10u, &res->pll1_mode_after) != GG_A750_OK) {
                res->error = GG_A750_ERR_CLOCK;
                return GG_A750_ERR_CLOCK;
            }
            if (ops->write32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_PLL1_MODE,
                             res->pll1_mode_after | (uint32_t)GG_A750_PLL_OUTCTRL) ||
                ops->barrier(ops->cookie) ||
                ops->read32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_PLL1_MODE, &res->pll1_mode_after)) {
                res->error = GG_A750_ERR_IO;
                return GG_A750_ERR_IO;
            }
        }

        /* Switch gpu_cc_gmu_clk_src RCG to PLL1_OUT_MAIN / 2 = 625 MHz (0x303) */
        if (ops->write32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_GPUCC_GMU_RCG_CFG,
                         GG_A750_GMU_RCG_625MHZ) ||
            ops->barrier(ops->cookie) ||
            ops->read32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_GPUCC_GMU_RCG_CMD, &v) ||
            ops->write32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_GPUCC_GMU_RCG_CMD, v | 1u) ||
            ops->barrier(ops->cookie)) {
            res->error = GG_A750_ERR_IO;
            return GG_A750_ERR_IO;
        }
        if (gg_a750_poll32(ops, GG_A750_WIN_GPUCC, GG_A750_GPUCC_GMU_RCG_CMD,
                           1u, 0u, GG_A750_POLL_CLK_ITERS, 10u, &v) != GG_A750_OK) {
            res->error = GG_A750_ERR_CLOCK;
            return GG_A750_ERR_CLOCK;
        }
        if (ops->read32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_GPUCC_GMU_RCG_CFG,
                        &res->gmu_rcg_cfg_after) ||
            (res->gmu_rcg_cfg_after & (uint32_t)GG_A750_GMU_RCG_MASK) != (uint32_t)GG_A750_GMU_RCG_625MHZ) {
            res->error = GG_A750_ERR_CLOCK;
            return GG_A750_ERR_CLOCK;
        }
        res->clock_switched = 1u;
    }

    /* Phase 3: GPU SMMU activation (CB2/SID5 GMU + CB0/SID0 GPU + PRR marker) */
    res->phase = GG_A750_PH_SMMU;
    for (i = 0u; i < (size_t)GG_A750_SMMU_SLOTS; ++i) {
        if (ops->read32(ops->cookie, GG_A750_WIN_SMMU, GG_A750_SMMU_SMR_BASE + 4u * (uint32_t)i, &v) ||
            ops->read32(ops->cookie, GG_A750_WIN_SMMU, GG_A750_SMMU_S2CR_BASE + 4u * (uint32_t)i, &v2) ||
            v != 0u || v2 != 0x20000u) {
            res->error = GG_A750_ERR_SMMU;
            return GG_A750_ERR_SMMU;
        }
    }
    for (i = 0u; i < (size_t)GG_A750_SMMU_BANKS; ++i) {
        if (ops->read32(ops->cookie, GG_A750_WIN_SMMU,
                        GG_A750_SMMU_CB_BASE + (uint32_t)i * GG_A750_SMMU_CB_STRIDE, &v) ||
            (v & 1u) != 0u) {
            res->error = GG_A750_ERR_SMMU;
            return GG_A750_ERR_SMMU;
        }
    }
    res->prr_written = 1u;
    if (gg_a750_wr_verify(ops, GG_A750_WIN_SMMU, GG_A750_SMMU_PRR_LO,
                          (uint32_t)(cfg->prr_page_pa & 0xffffffffu),
                          (uint32_t)(cfg->prr_page_pa & 0xffffffffu)) ||
        gg_a750_wr_verify(ops, GG_A750_WIN_SMMU, GG_A750_SMMU_PRR_HI,
                          (uint32_t)(cfg->prr_page_pa >> 32),
                          (uint32_t)(cfg->prr_page_pa >> 32))) {
        res->error = GG_A750_ERR_SMMU;
        return GG_A750_ERR_SMMU;
    }

    rc = gg_a750_smmu_program_bank(ops, GG_A750_SMMU_GMU_BANK, GG_A750_SMMU_GMU_SLOT,
                                   GG_A750_SMMU_GMU_SID, GG_A750_SMMU_GMU_ASID,
                                   cfg->gmu_root_pa, 0, 0u);
    if (rc != GG_A750_OK) {
        res->error = rc;
        return rc;
    }
    rc = gg_a750_smmu_program_bank(ops, GG_A750_SMMU_GPU_BANK, GG_A750_SMMU_GPU_SLOT,
                                   GG_A750_SMMU_GPU_SID, GG_A750_SMMU_GPU_ASID,
                                   cfg->gpu_root_pa, 1, GG_A750_SMMU_GPU_ACTLR);
    if (rc != GG_A750_OK) {
        res->error = rc;
        return rc;
    }
    gg_a750_snapshot_faults(ops, res);
    if (res->smmu_gfsr != 0u ||
        (res->cb2_fsr & (uint32_t)GG_A750_SMMU_FAULT_MASK) != 0u ||
        (res->cb0_fsr & (uint32_t)GG_A750_SMMU_FAULT_MASK) != 0u) {
        res->error = GG_A750_ERR_SMMU;
        return GG_A750_ERR_SMMU;
    }
    res->smmu_active = 1u;

    /* Phase 4: Initialize 3-queue legacy HFI table + load gmu_gen70900.bin ITCM/DTCM */
    res->phase = GG_A750_PH_TCM_LOAD;
    rc = ggl_hfi_init(cfg->hfi_cpu, cfg->hfi_bytes, cfg->hfi_iova);
    if (rc != GGL_HFI_OK || !ops->cache_publish(ops->cookie, cfg->hfi_cpu, cfg->hfi_bytes) ||
        ops->barrier(ops->cookie)) {
        res->sub_error = rc;
        res->error = GG_A750_ERR_IO;
        return GG_A750_ERR_IO;
    }

    for (i = 0u; i < fw_count; ++i) {
        const struct gg_fw_block *b = fw_scratch + i;
        uint32_t base_word;
        size_t j;
        if (!b->size || (b->region != GG_ITCM && b->region != GG_DTCM))
            continue;
        if (gg_a750_gmu_rd(ops, GG_A750_W_CM3_SYSRESET, &v) || v != 1u) {
            res->error = GG_A750_ERR_PREFLIGHT;
            return GG_A750_ERR_PREFLIGHT;
        }
        base_word = (b->region == GG_ITCM)
                    ? ((uint32_t)GG_A750_W_ITCM_START + b->address / 4u)
                    : ((uint32_t)GG_A750_W_DTCM_START + (b->address - 0x10004000u) / 4u);
        for (j = 0u; j < b->size; j += 4u) {
            uint32_t w = gg_le32((const uint8_t *)cfg->gmu_fw + b->payload_offset + j);
            if (gg_a750_gmu_wr(ops, base_word + (uint32_t)(j / 4u), w)) {
                res->error = GG_A750_ERR_IO;
                return GG_A750_ERR_IO;
            }
            res->tcm_dwords++;
        }
        if (ops->barrier(ops->cookie)) {
            res->error = GG_A750_ERR_IO;
            return GG_A750_ERR_IO;
        }
        for (j = 0u; j < b->size; j += 4u) {
            uint32_t w = gg_le32((const uint8_t *)cfg->gmu_fw + b->payload_offset + j);
            if (gg_a750_gmu_rd(ops, base_word + (uint32_t)(j / 4u), &v) || v != w) {
                res->error = GG_A750_ERR_TCM_READBACK;
                return GG_A750_ERR_TCM_READBACK;
            }
        }
    }
    if (gg_a750_gmu_rd(ops, GG_A750_W_VER_CORE, &res->ver_core) ||
        gg_a750_gmu_rd(ops, GG_A750_W_VER_POWER, &res->ver_power) ||
        gg_a750_gmu_rd(ops, GG_A750_W_VER_HFI, &res->ver_hfi)) {
        res->error = GG_A750_ERR_IO;
        return GG_A750_ERR_IO;
    }

    /* Phase 5: SCM qcom_scm_gpu_init_regs (0x42002801, ALWAYS | BCL | TSENSE) */
    res->phase = GG_A750_PH_SCM_INIT;
    rc = ops->scm_gpu_init(ops->cookie, &res->scm_rc);
    if (rc != 0) {
        res->sub_error = rc;
        res->error = GG_A750_ERR_SCM;
        return GG_A750_ERR_SCM;
    }

    /* Phase 6: PDC, RSCC uCode, GBIF_HALT=0, and Gen7 GMU CX registers */
    res->phase = GG_A750_PH_GMU_CFG;
    if (ops->write32(ops->cookie, GG_A750_WIN_PDC, GG_A750_PDC_SEQ_START, 0u) ||
        ops->write32(ops->cookie, GG_A750_WIN_PDC, GG_A750_PDC_ENABLE, 0x80000001u) ||
        ops->barrier(ops->cookie)) {
        res->error = GG_A750_ERR_IO;
        return GG_A750_ERR_IO;
    }
    {
        static const struct { uint32_t word, val; } rscc_seq[] = {
            { 0x004u, (1u << 24) },
            { 0x00bu, 1u },
            { 0x00eu, 0u }, { 0x00du, 0u },
            { 0x010u, 0u }, { 0x00fu, 0u },
            { 0x012u, 0x80000021u }, { 0x011u, 0u },
            { 0x100u, 0u },
            { 0x008u, 0x4520u }, { 0x009u, 0x4510u }, { 0x00au, 0x4514u },
            { 0x154u, 0xeaaae5a0u }, { 0x155u, 0xe1a1ebabu },
            { 0x156u, 0xa2e0a581u }, { 0x157u, 0xecac82e2u },
            { 0x158u, 0x0020edadu }
        };
        for (i = 0u; i < sizeof(rscc_seq) / sizeof(rscc_seq[0]); ++i) {
            if (ops->write32(ops->cookie, GG_A750_WIN_RSCC, rscc_seq[i].word * 4u, rscc_seq[i].val)) {
                res->error = GG_A750_ERR_IO;
                return GG_A750_ERR_IO;
            }
        }
    }
    {
        uint32_t log_reg = (cfg->log_iova & ~4095u) | (((cfg->log_bytes / 4096u) - 1u) & 0xffu);
        if (ops->write32(ops->cookie, GG_A750_WIN_GPU, GG_A750_GPU_GBIF_HALT, 0u) ||
            gg_a750_gmu_wr_verify(ops, GG_A750_W_FALNEXT_INTF, 1u) ||
            gg_a750_gmu_wr_verify(ops, GG_A750_W_FAL_INTF, 1u) ||
            gg_a750_gmu_wr(ops, GG_A750_W_CM3_FW_INIT, 0u) ||
            gg_a750_gmu_wr_verify(ops, GG_A750_W_CM3_BOOT_CFG, GG_A750_BOOT_CFG_VAL) ||
            gg_a750_gmu_wr_verify(ops, GG_A750_W_HFI_QTBL_ADDR, cfg->hfi_iova) ||
            gg_a750_gmu_wr_verify(ops, GG_A750_W_HFI_QTBL_INFO, 1u) ||
            gg_a750_gmu_wr_verify(ops, GG_A750_W_AHB_FENCE_RNG0, GG_A750_AHB_FENCE_VAL) ||
            gg_a750_gmu_wr_verify(ops, GG_A750_W_CM3_CFG, GG_A750_CM3_CFG_VAL) ||
            gg_a750_gmu_wr_verify(ops, GG_A750_W_GENERAL_11, cfg->vrb_iova) ||
            gg_a750_gmu_wr_verify(ops, GG_A750_W_GENERAL_9, 0u) ||
            gg_a750_gmu_wr_verify(ops, GG_A750_W_GENERAL_10, GGL_GMU_CHIP_ID) ||
            gg_a750_gmu_wr_verify(ops, GG_A750_W_GENERAL_8, log_reg) ||
            gg_a750_gmu_wr_verify(ops, GG_A750_W_SYS_BUS_CFG, 1u) ||
            gg_a750_gmu_wr_verify(ops, GG_A750_W_ICACHE_CFG, 1u) ||
            gg_a750_gmu_wr_verify(ops, GG_A750_W_DCACHE_CFG, 1u) ||
            gg_a750_gmu_wr(ops, GG_A750_W_GMU2HOST_MASK, 0xffffffffu) ||
            gg_a750_gmu_wr(ops, GG_A750_W_AO_IRQ_MASK, 0xffffffffu) ||
            gg_a750_gmu_wr(ops, GG_A750_W_HFI_INIT, 0u) ||
            gg_a750_gmu_wr(ops, GG_A750_W_GMU2HOST_CLR, 0xffffffffu) ||
            gg_a750_gmu_wr(ops, GG_A750_W_AO_IRQ_CLR, 0xffffffffu) ||
            ops->barrier(ops->cookie)) {
            res->error = GG_A750_ERR_IO;
            return GG_A750_ERR_IO;
        }
    }

    /* Phase 7: Release CM3_SYSRESET=0 -> poll FW_INIT_RESULT -> HFI_CTRL_INIT=1 */
    res->phase = GG_A750_PH_CM3_START;
    cm3_released = 1;
    if (gg_a750_gmu_wr(ops, GG_A750_W_CM3_SYSRESET, 0u) || ops->barrier(ops->cookie))
        return gg_a750_rollback(ops, res, GG_A750_ERR_IO, cm3_released, oob_requested);

    rc = gg_a750_gmu_poll(ops, GG_A750_W_CM3_FW_INIT,
                          GG_A750_FW_INIT_MASK, GG_A750_FW_INIT_OK,
                          GG_A750_POLL_FW_ITERS, 100u, &res->fw_init_result);
    if (rc != GG_A750_OK)
        return gg_a750_rollback(ops, res, GG_A750_ERR_FW_TIMEOUT, cm3_released, oob_requested);

    if (gg_a750_gmu_wr(ops, GG_A750_W_HFI_INIT, 1u) || ops->barrier(ops->cookie))
        return gg_a750_rollback(ops, res, GG_A750_ERR_IO, cm3_released, oob_requested);

    rc = gg_a750_gmu_poll(ops, GG_A750_W_HFI_STATUS, 1u, 1u,
                          GG_A750_POLL_HFI_ITERS, 100u, &res->hfi_ctrl_status);
    if (rc != GG_A750_OK)
        return gg_a750_rollback(ops, res, GG_A750_ERR_HFI_TIMEOUT, cm3_released, oob_requested);

    /* Phase 8: Live 3-queue legacy HFI handshake
     * Sequence: PERF_TABLE (ID 15 v2.6.1+ or ID 4) -> BW_TABLE (ID 3) ->
     *           CORE_FW_START (ID 14) -> START (ID 10) -> GX_BW_PERF_VOTE (ID 30) */
    res->phase = GG_A750_PH_HFI_HANDSHAKE;
    hfi_io.words = (volatile uint32_t *)cfg->hfi_cpu;
    hfi_io.bytes = cfg->hfi_bytes;
    hfi_io.iova = cfg->hfi_iova;
    hfi_io.cookie = (void *)ops;
    hfi_io.barrier = gg_a750_hfi_barrier_bridge;
    hfi_io.seqnum = 0u;

    /* 8.1 PERF_TABLE */
    {
        uint32_t seq = ggl_hfi_next_seqnum(&hfi_io.seqnum);
        if (res->ver_hfi >= (uint32_t)GGL_GMU_HFI_VER_TABLE_V2) {
            res->perf_msg_id = (uint32_t)GGL_HFI_H2F_MSG_TABLE;
            (void)ggl_hfi_build_perf_table_v2(cfg->cmd_db, cfg->cmd_db_bytes, seq, perf_v2);
            rc = gg_a750_hfi_send_and_ack(ops, &hfi_io, (const uint32_t *)perf_v2,
                                          GGL_HFI_PERF_TABLE_V2_WORDS, res, &res->perf_ack_err);
        } else {
            res->perf_msg_id = (uint32_t)GGL_HFI_H2F_MSG_PERF_TABLE;
            (void)ggl_hfi_build_perf_table(cfg->cmd_db, cfg->cmd_db_bytes, seq, perf_v1);
            rc = gg_a750_hfi_send_and_ack(ops, &hfi_io, (const uint32_t *)perf_v1,
                                          GGL_HFI_PERF_TABLE_WORDS, res, &res->perf_ack_err);
        }
        if (rc != GG_A750_OK)
            return gg_a750_rollback(ops, res, rc, cm3_released, oob_requested);
        res->acks_ok |= (1u << 0);
    }

    /* 8.2 BW_TABLE */
    {
        uint32_t seq = ggl_hfi_next_seqnum(&hfi_io.seqnum);
        (void)ggl_hfi_build_bw_table(cfg->cmd_db, cfg->cmd_db_bytes, seq, bw);
        rc = gg_a750_hfi_send_and_ack(ops, &hfi_io, (const uint32_t *)bw,
                                      GGL_HFI_BW_TABLE_WORDS, res, &res->bw_ack_err);
        if (rc != GG_A750_OK)
            return gg_a750_rollback(ops, res, rc, cm3_released, oob_requested);
        res->acks_ok |= (1u << 1);
    }

    /* 8.3 CORE_FW_START */
    {
        uint32_t seq = ggl_hfi_next_seqnum(&hfi_io.seqnum);
        (void)ggl_hfi_build_core_fw_start(seq, 0u, &core_msg);
        rc = gg_a750_hfi_send_and_ack(ops, &hfi_io, (const uint32_t *)&core_msg,
                                      GGL_HFI_CORE_FW_START_WORDS, res, &res->core_start_ack_err);
        if (rc != GG_A750_OK)
            return gg_a750_rollback(ops, res, rc, cm3_released, oob_requested);
        res->acks_ok |= (1u << 2);
    }

    /* 8.4 START */
    {
        uint32_t seq = ggl_hfi_next_seqnum(&hfi_io.seqnum);
        (void)ggl_hfi_build_start(seq, &start_msg);
        rc = gg_a750_hfi_send_and_ack(ops, &hfi_io, (const uint32_t *)&start_msg,
                                      GGL_HFI_START_WORDS, res, &res->start_ack_err);
        if (rc != GG_A750_OK)
            return gg_a750_rollback(ops, res, rc, cm3_released, oob_requested);
        res->acks_ok |= (1u << 3);
    }

    /* 8.5 GX_BW_PERF_VOTE (level 1 = 231 MHz, DDR tier 1 = 2136718 kBps) */
    {
        uint32_t seq = ggl_hfi_next_seqnum(&hfi_io.seqnum);
        (void)ggl_hfi_build_gx_bw_perf_vote(seq, 1u, 1u, 1u, &vote_msg);
        rc = gg_a750_hfi_send_and_ack(ops, &hfi_io, (const uint32_t *)&vote_msg,
                                      GGL_HFI_PERF_VOTE_WORDS, res, &res->vote_ack_err);
        if (rc != GG_A750_OK)
            return gg_a750_rollback(ops, res, rc, cm3_released, oob_requested);
        res->acks_ok |= (1u << 4);
    }

    /* Phase 9: OOB_GPU wake & GX power-up verification */
    res->phase = GG_A750_PH_OOB_GPU;
    (void)ops->read32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_GPUCC_GX_GDSC, &res->gx_gdsc_before);
    (void)gg_a750_gmu_rd(ops, GG_A750_W_GFX_PWR_CLK, &res->gx_pwr_clk_before);

    oob_requested = 1;
    if (gg_a750_gmu_wr(ops, GG_A750_W_HOST2GMU_SET, GG_A750_OOB_GPU_SET_BIT) ||
        ops->barrier(ops->cookie))
        return gg_a750_rollback(ops, res, GG_A750_ERR_IO, cm3_released, oob_requested);

    rc = gg_a750_gmu_poll(ops, GG_A750_W_GMU2HOST_INFO,
                          GG_A750_OOB_GPU_ACK_BIT, GG_A750_OOB_GPU_ACK_BIT,
                          GG_A750_POLL_OOB_ITERS, 100u, &res->gmu_irq_info);
    if (rc != GG_A750_OK)
        return gg_a750_rollback(ops, res, GG_A750_ERR_OOB_TIMEOUT, cm3_released, oob_requested);

    (void)gg_a750_gmu_wr(ops, GG_A750_W_GMU2HOST_CLR, GG_A750_OOB_GPU_ACK_BIT);
    (void)ops->barrier(ops->cookie);
    res->oob_ack_ok = 1u;

    if (ops->read32(ops->cookie, GG_A750_WIN_GPUCC, GG_A750_GPUCC_GX_GDSC, &res->gx_gdsc_after) ||
        gg_a750_gmu_rd(ops, GG_A750_W_GFX_PWR_CLK, &res->gx_pwr_clk_after) ||
        gg_a750_gmu_rd(ops, GG_A750_W_AHB_FENCE_CTRL, &res->ahb_fence_ctrl))
        return gg_a750_rollback(ops, res, GG_A750_ERR_IO, cm3_released, oob_requested);

    res->gx_on = ((res->gx_pwr_clk_after & 3u) == 0u) ? 1u : 0u;
    if (!res->gx_on)
        return gg_a750_rollback(ops, res, GG_A750_ERR_GX_OFF, cm3_released, oob_requested);

    /* Only read GX RBBM_STATUS when GX power/clock is proven ON and AHB fence is ALLOW (0) */
    if (res->ahb_fence_ctrl == 0u &&
        ops->read32(ops->cookie, GG_A750_WIN_GPU, GG_A750_GPU_RBBM_STATUS, &res->rbbm_status) == 0 &&
        res->rbbm_status != UINT32_MAX) {
        res->rbbm_status_valid = 1u;
    }

    gg_a750_snapshot_faults(ops, res);
    if (res->smmu_gfsr != 0u ||
        (res->cb2_fsr & (uint32_t)GG_A750_SMMU_FAULT_MASK) != 0u ||
        (res->cb0_fsr & (uint32_t)GG_A750_SMMU_FAULT_MASK) != 0u)
        return gg_a750_rollback(ops, res, GG_A750_ERR_FAULT, cm3_released, oob_requested);

    res->phase = GG_A750_PH_DONE;
    res->error = GG_A750_OK;
    return GG_A750_OK;
}

#endif
