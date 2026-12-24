/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Pure C11/C++14 Milestone G4 Adreno 750v2 (SM8650, chip_id=0x43051401)
 * CP/SQE/AQE/ZAP + RB0 hardware fence proof state machine.
 *
 * Verified against:
 *   - OnePlus SM8650 pinned adreno_gen7.c + gen7_reg.h + adreno-gpulist.h
 *     + adreno_gen7_hwsched.c + adreno.c (gen7_9_1 / gen70900)
 *   - Ace 5 live-verified register sequence (scripts/gpu_terminal_gen7_config.py,
 *     scripts/gpu_terminal_diagnostics.py, scripts/gpu-native-hwsched.py)
 *   - Mainline Linux v6.12 drivers/gpu/drm/msm/adreno/a6xx_gpu.c +
 *     a6xx_catalog.c (0x43051401) + adreno_gpu.h + msm_gpu.h +
 *     registers/adreno/{a6xx,adreno_pm4,adreno_common}.xml
 *
 * Precondition: Milestone G3-LIVE (`gpu.a750.start`) has already achieved
 * `gmuActive == 1`, `smmuActive == 1`, `GX_ON == 1`, and `AHB_FENCE_CTRL == 0`.
 *
 * Wave 6C silicon hardenings:
 *   1. Exact Ace-5-proven GX register set and order: global CGC P2S handshake
 *      runs LAST (matching adreno_gen7.c:878 & gpu_terminal_gen7_config.py:59)
 *      so sub-block clocks are never gated while programming UBWC/RB/TPL1/SP.
 *   2. Uses always-on mirror GEN7_GMU_RBBM_INT_UNMASKED_STATUS (0x23b15)
 *      instead of GX RBBM_INT_0_STATUS (0x201) to prevent GX collapse.
 *   3. Maps a real zeroed cpu_gpu_lock pwrup_reglist page at 0x40091000 and
 *      passes DMS-disabled CP_ME_INIT mask 0x0000094b (matching adreno_gen7.c).
 *   4. Clean QSMMU-500 CB0 break-before-make switch (S2CR FAULT -> SCTLR=0 ->
 *      TLBIALL/SYNC -> TTBR0/1 -> TLBIALL/SYNC -> SCTLR=0x1027 -> S2CR=0) plus
 *      CB0_RESUME terminate on stalled fault.
 *   5. Optional SCM SMMU aperture (0x42000c1b) and step-by-step checkpoint
 *      callback for flushed COM7 visibility before every risky hardware step.
 *
 * Wave 8B silicon hardenings (fixing live Ace 5 post-cp_init_submit +6.9s hang):
 *   1. Clears BOTH GBIF_HALT (0x3c45) and GX-side RBBM_GBIF_HALT (0x0016) with
 *      readback, sets CP_AHB_CNTL=1 (ERROR slave response), RBBM_PERFCTR_CNTL=1,
 *      CP_PERFCTR_CP_SEL_0=0, RBBM_NC_MODE_CNTL=1, and disables TSB aperture
 *      (TSB_BASE=0, TSB_SIZE=0) matching mainline Linux v6.14 a6xx_gpu.c.
 *   2. Enables CB0 SCTLR.HUPCF (0x1127 -> 0x127, CFIE=0, CFCFG=0) while active
 *      (matching qcom_adreno_smmu_write_sctlr), routes free SMR slot 2 for LPAC
 *      SID 1 -> CB0 (matching sm8650.dtsi), and restores SCTLR=0x27 + detaches
 *      slot 2 on clean teardown.
 *   3. Populates the 17-entry gen7_pwrup_reglist at 0x40091000 from live GX
 *      register values (matching Linux v6.14 a7xx_patch_pwrup_reglist) before
 *      submitting CP_ME_INIT.
 *   4. Adds post-SQE_UNHALT (+1ms) and post-CP_RB_WPTR (+1ms/+50ms/+250ms, hard
 *      <= 400ms per wait / <= 1000ms total) always-on SMMU+GMU diagnostic
 *      checkpoints BEFORE any GX MMIO read, guarding every GX poll read on
 *      GX_ON==1 && AHB_FENCE==0 && no SMMU fault.
 *
 * Zero kernel headers, zero floating point, zero implicit global state.
 * Every MMIO access goes through caller-supplied ESR.ISV=1 callbacks.
 */
#ifndef GIULIA_GPU_A750_RING_H
#define GIULIA_GPU_A750_RING_H

#include <stdint.h>
#include <stddef.h>
#include "giulia_gpu_pack.h"
#include "giulia_gpu_platform.h"
#include "giulia_gpu_a750_start.h"
#include "giulia_gpu_submit.h"
#include "../vendor/ArmSmmu4K/ArmSmmu4K.h"

/* Hardware proof sentinel & magic values (> INT_MAX, kept out of C11 enum) */
#define GG_A750_RING_FENCE_INIT      0xdead0000u
#define GG_A750_RING_EVENT_TS_INIT   0xdead0001u
#define GG_A750_RING_FENCE_MAGIC     0xa750beefu
#define GG_A750_RING_EVENT_TS_MAGIC  0xa7500001u
#define GG_A750_RING_PWRUP_LEN_FLAG  0x80000000u
#define GG_A750_RING_IB1_FENCE_MAGIC 0xa7501b01u
#define GG_A750_RING_IB1_MAGIC0      0xcafebabeu
#define GG_A750_RING_IB1_MAGIC1      0x12345678u
#define GG_A750_RING_IB1_MAGIC2      0x750a750au
#define GG_A750_RING_IB1_INIT0       0xdead1b00u
#define GG_A750_RING_IB1_INIT1       0xdead1b01u
#define GG_A750_RING_IB1_INIT2       0xdead1b02u
#define GG_A750_RING_FENCE64_INIT    UINT64_C(0xdead0000dead0000)

enum {
    /* MMIO window identifiers */
    GG_A750_RING_WIN_GPU        = 0u, /* 0x03d00000 / 0x40000 (words 0x0000..0xffff) */
    GG_A750_RING_WIN_GMU        = 1u, /* 0x03d68000 / 0x37000 (words 0x1a000..0x27bff) */
    GG_A750_RING_WIN_SMMU       = 2u, /* 0x03da0000 / 0x40000 */
    GG_A750_RING_WINDOWS        = 3u,

    /* Physical apertures (Ace 5 DT kgsl_3d0_reg_memory, gmu, smmu) */
    GG_A750_RING_GPU_BASE       = 0x03d00000u,
    GG_A750_RING_GPU_BYTES      = 0x00040000u,
    GG_A750_RING_GMU_BASE       = GG_A750_GMU_BASE,
    GG_A750_RING_GMU_BYTES      = GG_A750_GMU_BYTES,
    GG_A750_RING_SMMU_BASE      = GG_A750_SMMU_BASE,
    GG_A750_RING_SMMU_BYTES     = GG_A750_SMMU_BYTES,

    /* Dedicated CB0 GPU IOVA layout (all inside one 2 MiB L2 region: 3 table pages) */
    GG_A750_RING_IOVA_SQE       = 0x40000000u, /* max 256 KiB RO+X */
    GG_A750_RING_IOVA_AQE       = 0x40040000u, /* max 256 KiB RO+X */
    GG_A750_RING_IOVA_RB0       = 0x40080000u, /* 32 KiB RW+XN */
    GG_A750_RING_IOVA_FENCE     = 0x40090000u, /* 8 KiB RW+XN (page0=RPTR/fence, page1=pwrup_reglist) */
    GG_A750_RING_IOVA_PWRUP     = 0x40091000u, /* populated 17-entry cpu_gpu_lock */
    GG_A750_RING_IOVA_IB1       = 0x400a0000u, /* 16 KiB RW+XN G5A IB1 command buffer */
    GG_A750_RING_IOVA_SCRATCH   = 0x400b0000u, /* 16 KiB RW+XN G5A IB1 target scratch BO */
    GG_A750_RING_MAX_UCODE_BYTES = 0x00040000u,

    /* RB0 geometry & fence/pwrup/IB1 layout */
    GG_A750_RING_RB0_BYTES      = 0x00008000u, /* 32 KiB (MSM_GPU_RINGBUFFER_SZ) */
    GG_A750_RING_RB0_DWORDS     = 0x00002000u, /* 8192 dwords */
    GG_A750_RING_FENCE_BYTES    = 0x00002000u, /* 8 KiB mapped (RPTR/fence + pwrup_reglist) */
    GG_A750_RING_IB1_BYTES      = 0x00004000u, /* 16 KiB mapped IB1 command buffer */
    GG_A750_RING_SCRATCH_BYTES  = 0x00004000u, /* 16 KiB mapped IB1 scratch target */
    GG_A750_RING_TABLE_MIN_BYTES = 0x00004000u, /* 4 pages (3 required + headroom) */
    GG_A750_RING_OFF_RPTR       = 0x00000000u, /* BR RPTR shadow (written by HW) */
    GG_A750_RING_OFF_BV_RPTR    = 0x00000040u, /* BV RPTR shadow (written by HW) */
    GG_A750_RING_OFF_FENCE      = 0x00000100u, /* CP_MEM_WRITE 32-bit target */
    GG_A750_RING_OFF_FENCE64    = 0x00000108u, /* CP_MEM_WRITE 64-bit target (8B aligned) */
    GG_A750_RING_OFF_EVENT_TS   = 0x00000140u, /* CP_EVENT_WRITE7 CACHE_CLEAN target */
    GG_A750_RING_OFF_PWRUP      = 0x00001000u, /* cpu_gpu_lock + 17-entry gen7_pwrup_reglist */
    GG_A750_RING_IB1_OFF0       = 0x00000000u, /* Scratch target offset 0 (0xCAFEBABE) */
    GG_A750_RING_IB1_OFF1       = 0x00000040u, /* Scratch target offset 1 (0x12345678) */
    GG_A750_RING_IB1_OFF2       = 0x00000100u, /* Scratch target offset 2 (0x750A750A) */

    /* CB0 SMMU ASID & optional LPAC SID 1 slot used during G4 ring proof */
    GG_A750_RING_CB0_ASID       = 0x00000754u,
    GG_A750_RING_LPAC_SLOT      = 2u,
    GG_A750_RING_LPAC_SID       = 1u,
    GG_A750_RING_CB0_SCTLR_RUN  = 0x00001127u, /* M|TRE|AFE|CFRE|HUPCF (CFIE=0, CFCFG=0) -> 0x127 */
    GG_A750_RING_CB0_SCTLR_IDLE = 0x00001027u, /* Restore gpu.a750.start baseline -> 0x27 */
    GG_A750_RING_SMMU_GFSYNR0   = 0x00050u,
    GG_A750_RING_SMMU_GFSYNR1   = 0x00054u,

    /* CP_RB_CNTL: BUFSZ=ilog2(32768/8)=12 (0x0c) | BLKSZ=ilog2(32/8)=2 (0x02 << 8) */
    GG_A750_RING_RB_CNTL_VAL    = 0x0000020cu,

    /* GPU register word offsets (relative to 0x03d00000; exact gen7_reg.h) */
    GG_A750_W_RBBM_GBIF_CLIENT_QOS      = 0x00011u,
    GG_A750_W_RBBM_GBIF_HALT            = 0x00016u,
    GG_A750_W_RBBM_INTERFACE_HANG_CNTL  = 0x0001fu,
    GG_A750_W_RBBM_INT_CLEAR_CMD        = 0x00037u,
    GG_A750_W_RBBM_INT_0_MASK           = 0x00038u,
    GG_A750_W_RBBM_CLOCK_CNTL_GLOBAL    = 0x000adu,
    GG_A750_W_RBBM_CGC_GLOBAL_LOAD_CMD  = 0x0011eu,
    GG_A750_W_RBBM_CGC_P2S_TRIG_CMD     = 0x0011fu,
    GG_A750_W_RBBM_CGC_P2S_STATUS       = 0x00122u,
    GG_A750_W_RBBM_STATUS               = 0x00210u,
    GG_A750_W_RBBM_STATUS3              = 0x00213u,
    GG_A750_W_RBBM_PERFCTR_CNTL         = 0x00500u,
    GG_A750_W_RBBM_PERFCTR_GPU_BUSY     = 0x0050bu,
    GG_A750_W_RBBM_NC_MODE_CNTL         = 0x00534u,

    GG_A750_W_CP_RB_BASE                = 0x00800u,
    GG_A750_W_CP_RB_BASE_HI             = 0x00801u,
    GG_A750_W_CP_RB_CNTL                = 0x00802u,
    GG_A750_W_CP_RB_RPTR_ADDR_LO        = 0x00804u,
    GG_A750_W_CP_RB_RPTR_ADDR_HI        = 0x00805u,
    GG_A750_W_CP_RB_RPTR                = 0x00806u,
    GG_A750_W_CP_RB_WPTR                = 0x00807u,
    GG_A750_W_CP_SQE_CNTL               = 0x00808u, /* GEN7 ADRENO_REG_CP_ME_CNTL */
    GG_A750_W_CP_HW_FAULT               = 0x00821u,
    GG_A750_W_CP_INTERRUPT_STATUS       = 0x00823u,
    GG_A750_W_CP_PROTECT_STATUS         = 0x00824u,
    GG_A750_W_CP_STATUS_1               = 0x00825u,
    GG_A750_W_CP_SQE_INSTR_BASE_LO      = 0x00830u,
    GG_A750_W_CP_SQE_INSTR_BASE_HI      = 0x00831u,
    GG_A750_W_CP_APRIV_CNTL             = 0x00844u,
    GG_A750_W_CP_PROTECT_CNTL           = 0x0084fu,
    GG_A750_W_CP_PROTECT_REG            = 0x00850u,
    GG_A750_W_CP_PERFCTR_CP_SEL_0       = 0x008d0u,
    GG_A750_W_CP_SQE_STAT_ADDR          = 0x00908u,
    GG_A750_W_CP_SQE_STAT_DATA          = 0x00909u,
    GG_A750_W_CP_IB1_BASE_LO            = 0x00928u,
    GG_A750_W_CP_IB1_BASE_HI            = 0x00929u,
    GG_A750_W_CP_IB1_REM_SIZE           = 0x0092au,
    GG_A750_W_CP_ROQ_RB_STATUS          = 0x00939u,
    GG_A750_W_CP_ROQ_IB1_STATUS         = 0x0093au,
    GG_A750_W_CP_ROQ_SDS_STATUS         = 0x0093cu,
    GG_A750_W_CP_ROQ_AVAIL_IB1          = 0x00949u,
    GG_A750_W_CP_AHB_CNTL               = 0x0098du,
    GG_A750_W_CP_BV_RB_RPTR_ADDR_LO     = 0x00a98u,
    GG_A750_W_CP_BV_RB_RPTR_ADDR_HI     = 0x00a99u,
    GG_A750_W_CP_BV_APRIV_CNTL          = 0x00ad0u,
    GG_A750_W_CP_LPAC_APRIV_CNTL        = 0x00b31u,
    GG_A750_W_CP_AQE_INSTR_BASE_LO_0    = 0x00b70u,
    GG_A750_W_CP_AQE_INSTR_BASE_HI_0    = 0x00b71u,
    GG_A750_W_CP_AQE_INSTR_BASE_LO_1    = 0x00b72u,
    GG_A750_W_CP_AQE_INSTR_BASE_HI_1    = 0x00b73u,
    GG_A750_W_CP_AQE_APRIV_CNTL         = 0x00b78u,

    GG_A750_W_UCHE_MODE_CNTL            = 0x00e01u,
    GG_A750_W_UCHE_WRITE_THRU_BASE_LO   = 0x00e07u,
    GG_A750_W_UCHE_WRITE_THRU_BASE_HI   = 0x00e08u,
    GG_A750_W_UCHE_TRAP_BASE_LO         = 0x00e09u,
    GG_A750_W_UCHE_TRAP_BASE_HI         = 0x00e0au,
    GG_A750_W_UCHE_GMEM_RANGE_MIN_LO    = 0x00e0bu,
    GG_A750_W_UCHE_GMEM_RANGE_MIN_HI    = 0x00e0cu,
    GG_A750_W_UCHE_GMEM_RANGE_MAX_LO    = 0x00e0du,
    GG_A750_W_UCHE_GMEM_RANGE_MAX_HI    = 0x00e0eu,
    GG_A750_W_UCHE_CACHE_WAYS           = 0x00e17u,
    GG_A750_W_UCHE_CLIENT_PF            = 0x00e19u,
    GG_A750_W_UCHE_GBIF_GX_CONFIG       = 0x00e3au,
    GG_A750_W_UCHE_CMDQ_CONFIG          = 0x00e3cu,

    GG_A750_W_GBIF_CX_CONFIG            = 0x03c00u,
    GG_A750_W_GBIF_QSB_SIDE0            = 0x03c03u,
    GG_A750_W_GBIF_QSB_SIDE1            = 0x03c04u,
    GG_A750_W_GBIF_QSB_SIDE2            = 0x03c05u,
    GG_A750_W_GBIF_QSB_SIDE3            = 0x03c06u,
    GG_A750_W_GBIF_HALT                 = 0x03c45u,

    GG_A750_W_GRAS_NC_MODE_CNTL         = 0x08602u,
    GG_A750_W_RB_NC_MODE_CNTL           = 0x08e08u,
    GG_A750_W_RB_CMP_DBG_ECO_CNTL       = 0x08e28u,
    GG_A750_W_RB_CTX_SW_GMEM_SR         = 0x08e50u,
    GG_A750_W_SP_NC_MODE_CNTL           = 0x0ae02u,
    GG_A750_W_TPL1_DBG_ECO_CNTL1        = 0x0b602u,
    GG_A750_W_TPL1_NC_MODE_CNTL         = 0x0b604u,
    GG_A750_W_TPL1_BICUBIC_TABLE_1      = 0x0b609u,
    GG_A750_W_TPL1_BICUBIC_TABLE_2      = 0x0b60au,
    GG_A750_W_TPL1_BICUBIC_TABLE_3      = 0x0b60bu,
    GG_A750_W_TPL1_BICUBIC_TABLE_4      = 0x0b60cu,

    GG_A750_W_RBBM_SECVID_TRUST_CNTL    = 0x0f400u,
    GG_A750_W_RBBM_SECVID_TSB_BASE_LO   = 0x0f800u,
    GG_A750_W_RBBM_SECVID_TSB_BASE_HI   = 0x0f801u,
    GG_A750_W_RBBM_SECVID_TSB_SIZE      = 0x0f802u,
    GG_A750_W_RBBM_SECVID_TSB_CNTL      = 0x0f803u,

    /* GMU word offsets inside 0x03d68000..0x03d9f000 (CX / AO domain) */
    GG_A750_W_GMU_PWR_CNTR_EN           = 0x1f840u,
    GG_A750_W_GMU_PWR_CNTR_SEL_0        = 0x1f841u,
    GG_A750_W_GMU_PWR_CNTR_SEL_1        = 0x1f842u,
    GG_A750_W_GMU_ALWAYS_ON_COUNTER_L   = 0x1f880u, /* 19.2 MHz always-on counter lo (CX/AO, mirrors CP_ALWAYS_ON_COUNTER) */
    GG_A750_W_GMU_ALWAYS_ON_COUNTER_H   = 0x1f881u, /* 19.2 MHz always-on counter hi (CX/AO, mirrors CP_ALWAYS_ON_COUNTER) */
    GG_A750_W_GMU_PWR_COL_KEEPALIVE     = 0x1f8c3u,
    GG_A750_W_AO_CGC_MODE_CNTL          = 0x23b09u,
    GG_A750_W_AO_CGC_DELAY_CNTL         = 0x23b0au,
    GG_A750_W_AO_CGC_HYST_CNTL          = 0x23b0bu,
    GG_A750_W_AO_GPU_CX_BUSY_STATUS     = 0x23b0cu,
    GG_A750_W_AO_GPU_CX_BUSY_MASK       = 0x23b0eu,
    GG_A750_W_GMU_RBBM_INT_UNMASKED     = 0x23b15u, /* AO mirror of RBBM_INT_0_STATUS */

    /* Key hardware bitmasks (exact a6xx.xml / adreno_gen7.c) */
    GG_A750_RING_SQE_RUN                = 0x00000001u,
    GG_A750_RING_SQE_HALT               = 0x00000003u,
    GG_A750_RING_GPU_BUSY_BIT           = (1u << 23),
    GG_A750_RING_RBBM_ERR_MASK          = 0x33c002c2u, /* AHB|ATB|GPC|CP_HW|HANG|UCHE|TSB|SWFUSE */
    GG_A750_RING_CP_PROTECT_CNT         = 48u,

    /* PM4 Type-7 opcodes & event values (exact adreno_pm4.xml / adreno_gen7.c) */
    GG_PM4_CP_NOP                       = 0x10u,
    GG_PM4_CP_WAIT_MEM_WRITES           = 0x12u,
    GG_PM4_CP_THREAD_CONTROL            = 0x17u,
    GG_PM4_CP_MEM_WRITE                 = 0x3du,
    GG_PM4_CP_EVENT_WRITE7              = 0x46u,
    GG_PM4_CP_ME_INIT                   = 0x48u,
    GG_PM4_CP_SET_SECURE_MODE           = 0x66u,

    GG_PM4_THREAD_BR                    = 0x00000001u,
    GG_PM4_THREAD_CONCURRENT_BIN_DIS    = (1u << 27),
    /* BIT(0)|BIT(1)|BIT(3)|BIT(6)|BIT(8)|BIT(11) = 0x94b (adreno_gen7.c:233-249, DMS disabled) */
    GG_PM4_ME_INIT_MASK_A7XX            = 0x0000094bu,
    GG_PM4_EVENT_CACHE_CLEAN            = 0x00000031u, /* 49 (A7XX CACHE_CLEAN) */
    GG_PM4_EVENT_WRITE_ENABLED          = (1u << 27),

    /* Poll bounds (hard total wait strictly <= 1000 ms) */
    GG_A750_RING_POLL_CGC_ITERS         = 100u,  /* 100 * 10us = 1 ms */
    GG_A750_RING_POLL_TLB_ITERS         = 500u,  /* 500 * 10us = 5 ms */
    GG_A750_RING_POLL_CP_INIT_ITERS     = 4000u, /* 4000 * 100us = 400 ms */
    GG_A750_RING_POLL_FENCE_ITERS       = 4000u, /* 4000 * 100us = 400 ms */
    GG_A750_RING_POLL_HALT_ITERS        = 50u,   /* 50 * 100us = 5 ms */
    GG_A750_RING_PWRUP_ENTRIES          = 17u,   /* gen7_pwrup_reglist count */

    /* ZAP handling modes recorded in result */
    GG_A750_RING_ZAP_NOT_NEEDED         = 0u,
    GG_A750_RING_ZAP_PAS13              = 1u,
    GG_A750_RING_ZAP_DIRECT             = 2u,
    GG_A750_RING_ZAP_SKIPPED            = 3u,

    /* State machine phases */
    GG_A750_RING_PH_NONE                = 0u,
    GG_A750_RING_PH_PREFLIGHT           = 1u,
    GG_A750_RING_PH_MAP_CB0             = 2u,
    GG_A750_RING_PH_GX_CONFIG           = 3u,
    GG_A750_RING_PH_CP_SETUP            = 4u,
    GG_A750_RING_PH_CP_INIT             = 5u,
    GG_A750_RING_PH_SECVID              = 6u,
    GG_A750_RING_PH_FENCE_SUBMIT        = 7u,
    GG_A750_RING_PH_FENCE_WAIT          = 8u,
    GG_A750_RING_PH_DONE                = 9u,

    /* Error codes */
    GG_A750_RING_OK                     = 0,
    GG_A750_RING_ERR_ARG                = 1,
    GG_A750_RING_ERR_PREFLIGHT          = 2,
    GG_A750_RING_ERR_FIRMWARE           = 3,
    GG_A750_RING_ERR_ZAP_META           = 4,
    GG_A750_RING_ERR_MAP                = 5,
    GG_A750_RING_ERR_IO                 = 6,
    GG_A750_RING_ERR_CGC                = 7,
    GG_A750_RING_ERR_CP_REG             = 8,
    GG_A750_RING_ERR_CP_INIT_TIMEOUT    = 9,
    GG_A750_RING_ERR_ZAP                = 10,
    GG_A750_RING_ERR_SECVID             = 11,
    GG_A750_RING_ERR_FENCE_TIMEOUT      = 12,
    GG_A750_RING_ERR_FAULT              = 13,
    GG_A750_RING_ERR_IB1_SUBMIT         = 14,
    GG_A750_RING_ERR_IB1_MISMATCH       = 15
};

struct gg_a750_ring_ops {
    void *cookie;
    int (*read32)(void *cookie, unsigned window, uint32_t offset, uint32_t *value);
    int (*write32)(void *cookie, unsigned window, uint32_t offset, uint32_t value);
    int (*read64)(void *cookie, unsigned window, uint32_t offset, uint64_t *value);
    int (*write64)(void *cookie, unsigned window, uint32_t offset, uint64_t value);
    int (*barrier)(void *cookie);
    int (*delay_us)(void *cookie, unsigned us);
    int (*cache_publish)(void *cookie, const void *ptr, size_t bytes);
    /* Optional: authenticate ZAP PAS 13 when RBBM_SECVID_TRUST_CNTL != 0. */
    int (*zap_load)(void *cookie, int *zap_rc);
    /* Optional: configure SM8650 GPU SMMU aperture via SCM 0x42000c1b. */
    int (*smmu_aperture)(void *cookie, int *scm_rc);
    /* Optional: flushed step-by-step live telemetry checkpoint. */
    void (*checkpoint)(void *cookie, const char *stage, uint32_t a, uint32_t b);
};

struct gg_a750_ring_config {
    uint64_t    prev_gpu_root_pa; /* CB0 root installed by gpu.a750.start (ASID 0x752) */
    void       *table_cpu;
    uint64_t    table_pa;
    size_t      table_bytes;
    void       *sqe_cpu;
    uint64_t    sqe_pa;
    size_t      sqe_buf_bytes;
    void       *aqe_cpu;          /* optional if aqe_fw == NULL */
    uint64_t    aqe_pa;
    size_t      aqe_buf_bytes;
    void       *rb0_cpu;
    uint64_t    rb0_pa;
    size_t      rb0_bytes;
    void       *fence_cpu;
    uint64_t    fence_pa;
    size_t      fence_bytes;
    const void *sqe_fw;
    size_t      sqe_fw_bytes;
    const void *aqe_fw;           /* optional */
    size_t      aqe_fw_bytes;
    const void *zap_fw;           /* optional: read-only ELF32 metadata validation */
    size_t      zap_fw_bytes;
    uint32_t    allow_direct_secvid_write; /* 0 on retail fused SM8650 */
    uint32_t    ib1_enable;       /* 0 = G4 RB0 fence only; 1 = G5A CP_INDIRECT_BUFFER proof */
    void       *ib1_cpu;          /* optional: 16 KiB IB1 command buffer */
    uint64_t    ib1_pa;
    size_t      ib1_bytes;
    void       *scratch_cpu;      /* optional: 16 KiB IB1 target scratch BO */
    uint64_t    scratch_pa;
    size_t      scratch_bytes;
    struct ggu_context *uabi_ctx; /* optional: caller heap-allocated UABI ctx (keeps stack small) */
    uint32_t    keep_online;      /* 0 = quiesce & restore CB0 on exit; 1 = keep live RB0/CB0 online (G5B) */
};

struct gg_a750_ring_result {
    uint32_t phase;
    int      error;
    int      sub_error;
    uint32_t zap_plan_valid;
    uint32_t zap_load_bytes;
    uint32_t zap_mem_bytes;
    uint32_t zap_hash_bytes;
    uint32_t zap_mode;
    uint32_t zap_authenticated;
    int      zap_scm_rc;
    int      aperture_rc;
    uint32_t table_pages;
    uint32_t leaf_pages;
    uint32_t sqe_payload_bytes;
    uint32_t aqe_payload_bytes;
    uint32_t aqe_mapped;
    uint32_t cb0_switched;
    uint32_t cb0_restored;
    uint32_t gx_regs_programmed;
    uint32_t cgc_txdone;
    uint32_t sqe_cntl_before;
    uint32_t sqe_unhalted;
    uint32_t cp_init_done;
    uint32_t cp_init_rptr;
    uint32_t secvid_trust_before;
    uint32_t secvid_trust_after;
    uint32_t wptr_submitted;
    uint32_t rptr_observed;
    uint32_t rptr_shadow;
    uint32_t bv_rptr_shadow;
    uint32_t fence_val;
    uint32_t fence_ok;
    uint32_t event_ts_val;
    uint32_t event_ts_ok;
    uint32_t rptr_shadow_ok;
    uint32_t rbbm_status_before;
    uint32_t rbbm_status_after;
    uint32_t rbbm_status3;
    uint32_t rbbm_int_0_status;
    uint32_t cp_int_status;
    uint32_t cp_hw_fault;
    uint32_t cp_protect_status;
    uint32_t cp_sqe_pc;
    uint32_t cp_sqe_opcode;
    uint32_t smmu_gfsr;
    uint32_t smmu_gfsynr0;
    uint32_t smmu_gfsynr1;
    uint32_t cb0_sctlr;
    uint32_t cb0_tcr;
    uint32_t cb0_actlr;
    uint32_t cb0_fsr;
    uint64_t cb0_far;
    uint32_t cb0_fsynr0;
    uint32_t cb0_fsynr1;
    uint32_t cb2_fsr;
    uint32_t lpac_sid_routed;
    uint32_t gmu_gx_pwr_clk;
    uint32_t gmu_ahb_fence;
    uint32_t gmu_ao_busy;
    uint32_t gmu_fw_init;
    uint32_t gmu_irq_info;
    uint32_t cp_halted;
    uint32_t rolled_back;
    uint32_t ib1_enabled;
    uint32_t ib1_dwords;
    uint32_t ib1_ring_dwords;
    uint32_t ib1_w0;
    uint32_t ib1_w1;
    uint32_t ib1_w2;
    uint32_t ib1_ok;
    uint32_t ib1_fence64_ok;
    uint64_t ib1_fence64_val;
    uint32_t kept_online;
};

static inline const char *gg_a750_ring_phase_name(unsigned phase)
{
    static const char *const names[] = {
        "none", "preflight", "map-cb0", "gx-config", "cp-setup",
        "cp-init", "secvid", "fence-submit", "fence-wait", "done"
    };
    return phase < (unsigned)(sizeof(names) / sizeof(names[0])) ? names[phase] : "invalid";
}

static inline void gg_a750_ring_ckpt(const struct gg_a750_ring_ops *ops,
                                     const char *stage, uint32_t a, uint32_t b)
{
    if (ops && ops->checkpoint)
        ops->checkpoint(ops->cookie, stage, a, b);
}

/* Adreno PM4 odd-parity helper (matches Linux adreno_gpu.h PM4_PARITY). */
static inline uint32_t gg_a750_pm4_parity(uint32_t val)
{
    uint32_t x = val ^ (val >> 4) ^ (val >> 8) ^ (val >> 12) ^
                 (val >> 16) ^ (val >> 20) ^ (val >> 24) ^ (val >> 28);
    return (0x9669u >> (x & 0xfu)) & 1u;
}

/* PM4 Type-7 packet header with odd-parity bits at bit 15 (count) & bit 23 (opcode). */
static inline uint32_t gg_a750_pm4_pkt7(uint32_t opcode, uint32_t count)
{
    uint32_t op = opcode & 0x7fu;
    uint32_t cnt = count & 0x7fffu;
    return 0x70000000u |
           cnt |
           (gg_a750_pm4_parity(cnt) << 15) |
           (op << 16) |
           (gg_a750_pm4_parity(op) << 23);
}

static inline int gg_a750_ring_gpu_rd(const struct gg_a750_ring_ops *ops,
                                      uint32_t word, uint32_t *val)
{
    uint64_t off = (uint64_t)word * 4u;
    if (off + 4u > (uint64_t)GG_A750_RING_GPU_BYTES)
        return 1;
    return ops->read32(ops->cookie, GG_A750_RING_WIN_GPU, (uint32_t)off, val);
}

static inline int gg_a750_ring_gpu_wr(const struct gg_a750_ring_ops *ops,
                                      uint32_t word, uint32_t val)
{
    uint64_t off = (uint64_t)word * 4u;
    if (off + 4u > (uint64_t)GG_A750_RING_GPU_BYTES)
        return 1;
    return ops->write32(ops->cookie, GG_A750_RING_WIN_GPU, (uint32_t)off, val);
}

static inline int gg_a750_ring_gpu_wr_verify(const struct gg_a750_ring_ops *ops,
                                             uint32_t word, uint32_t val)
{
    uint32_t rb = 0u;
    if (gg_a750_ring_gpu_wr(ops, word, val) || ops->barrier(ops->cookie))
        return 1;
    if (gg_a750_ring_gpu_rd(ops, word, &rb))
        return 1;
    return rb == val ? 0 : 2;
}

static inline int gg_a750_ring_gmu_rd(const struct gg_a750_ring_ops *ops,
                                      uint32_t word, uint32_t *val)
{
    uint64_t off = (uint64_t)word * 4u;
    if (off < (uint64_t)GG_A750_GMU_FIRST || off + 4u > (uint64_t)GG_A750_GMU_LAST)
        return 1;
    return ops->read32(ops->cookie, GG_A750_RING_WIN_GMU,
                       (uint32_t)(off - (uint64_t)GG_A750_GMU_FIRST), val);
}

static inline int gg_a750_ring_gmu_wr(const struct gg_a750_ring_ops *ops,
                                      uint32_t word, uint32_t val)
{
    uint64_t off = (uint64_t)word * 4u;
    if (off < (uint64_t)GG_A750_GMU_FIRST || off + 4u > (uint64_t)GG_A750_GMU_LAST)
        return 1;
    return ops->write32(ops->cookie, GG_A750_RING_WIN_GMU,
                        (uint32_t)(off - (uint64_t)GG_A750_GMU_FIRST), val);
}

static inline int gg_a750_ring_poll32(const struct gg_a750_ring_ops *ops,
                                      unsigned win, uint32_t off,
                                      uint32_t mask, uint32_t expected,
                                      unsigned max_iters, unsigned delay_us,
                                      uint32_t *last_out)
{
    unsigned i;
    uint32_t v = 0u;
    for (i = 0u; i < max_iters; ++i) {
        if (ops->read32(ops->cookie, win, off, &v))
            return GG_A750_RING_ERR_IO;
        if (last_out)
            *last_out = v;
        if ((v & mask) == expected)
            return GG_A750_RING_OK;
        if (i + 1u < max_iters && ops->delay_us(ops->cookie, delay_us))
            return GG_A750_RING_ERR_IO;
    }
    return GG_A750_RING_ERR_FENCE_TIMEOUT;
}

/* Clean QSMMU-500 CB0 break-before-make switch (only called while SQE is halted & idle).
 * When lpac_attach > 0 and free SMR slot 2 is unused (SMR==0 && S2CR==0x20000), also routes
 * LPAC SID 1 -> CB0 matching mainline Linux sm8650.dtsi; when lpac_attach < 0, detaches slot 2. */
static inline int gg_a750_ring_cb0_switch(const struct gg_a750_ring_ops *ops,
                                          uint64_t root_pa, uint32_t asid,
                                          uint32_t sctlr_val, int lpac_attach,
                                          struct gg_a750_ring_result *res)
{
    uint32_t cb = (uint32_t)GG_A750_SMMU_CB_BASE +
                  (uint32_t)GG_A750_SMMU_GPU_BANK * (uint32_t)GG_A750_SMMU_CB_STRIDE;
    uint32_t s2cr_off = (uint32_t)GG_A750_SMMU_S2CR_BASE +
                        4u * (uint32_t)GG_A750_SMMU_GPU_SLOT;
    uint32_t lpac_smr = (uint32_t)GG_A750_SMMU_SMR_BASE +
                        4u * (uint32_t)GG_A750_RING_LPAC_SLOT;
    uint32_t lpac_s2cr = (uint32_t)GG_A750_SMMU_S2CR_BASE +
                         4u * (uint32_t)GG_A750_RING_LPAC_SLOT;
    uint32_t sctlr_expect = sctlr_val & 0x0fffu;
    uint64_t ttbr0 = ((uint64_t)asid << 48) | root_pa;
    uint64_t ttbr1 = ((uint64_t)asid << 48);
    uint64_t rb64 = 0u;
    uint32_t v = 0u, v2 = 0u;
    int attach_lpac = 0;

    if (!gg_a750_pa_valid(root_pa))
        return GG_A750_RING_ERR_ARG;

    /* Check whether free SMR slot 2 can safely route LPAC SID 1 -> CB0 */
    if (lpac_attach > 0 &&
        ops->read32(ops->cookie, GG_A750_RING_WIN_SMMU, lpac_smr, &v) == 0 &&
        ops->read32(ops->cookie, GG_A750_RING_WIN_SMMU, lpac_s2cr, &v2) == 0 &&
        v == 0u && v2 == 0x20000u) {
        attach_lpac = 1;
    }

    /* 1. Detach SID 0 (and LPAC SID 1 if requested) -> FAULT, disable CB0, invalidate TLB */
    if (lpac_attach < 0 && res && res->lpac_sid_routed == 1u) {
        if (ops->write32(ops->cookie, GG_A750_RING_WIN_SMMU, lpac_s2cr, 0x20000u) ||
            ops->write32(ops->cookie, GG_A750_RING_WIN_SMMU, lpac_smr, 0u))
            return GG_A750_RING_ERR_IO;
        res->lpac_sid_routed = 2u; /* routed during run & cleanly detached on restore */
    }
    if (ops->write32(ops->cookie, GG_A750_RING_WIN_SMMU, s2cr_off, 0x20000u) ||
        ops->write32(ops->cookie, GG_A750_RING_WIN_SMMU, cb + 0x00u, 0u) ||
        ops->write32(ops->cookie, GG_A750_RING_WIN_SMMU, cb + 0x618u, 0u) ||
        ops->write32(ops->cookie, GG_A750_RING_WIN_SMMU, cb + 0x7f0u, 0xffffffffu) ||
        ops->barrier(ops->cookie))
        return GG_A750_RING_ERR_IO;
    if (gg_a750_ring_poll32(ops, GG_A750_RING_WIN_SMMU, cb + 0x7f4u, 1u, 0u,
                            GG_A750_RING_POLL_TLB_ITERS, 10u, &v) != GG_A750_RING_OK)
        return GG_A750_RING_ERR_MAP;

    /* 2. Program new 64-bit TTBR0/TTBR1 while CB0 is disabled & verify readback */
    if (ops->write64(ops->cookie, GG_A750_RING_WIN_SMMU, cb + 0x20u, ttbr0) ||
        ops->write64(ops->cookie, GG_A750_RING_WIN_SMMU, cb + 0x28u, ttbr1) ||
        ops->barrier(ops->cookie))
        return GG_A750_RING_ERR_IO;

    if (ops->read64(ops->cookie, GG_A750_RING_WIN_SMMU, cb + 0x20u, &rb64) || rb64 != ttbr0)
        return GG_A750_RING_ERR_MAP;
    if (ops->read64(ops->cookie, GG_A750_RING_WIN_SMMU, cb + 0x28u, &rb64) || rb64 != ttbr1)
        return GG_A750_RING_ERR_MAP;

    /* 3. Clear stale CB0 faults, invalidate all CB0 TLB entries, sync */
    if (ops->write32(ops->cookie, GG_A750_RING_WIN_SMMU, cb + 0x58u, 0xffffffffu) ||
        ops->write32(ops->cookie, GG_A750_RING_WIN_SMMU, cb + 0x618u, 0u) ||
        ops->write32(ops->cookie, GG_A750_RING_WIN_SMMU, cb + 0x7f0u, 0xffffffffu) ||
        ops->barrier(ops->cookie))
        return GG_A750_RING_ERR_IO;
    if (gg_a750_ring_poll32(ops, GG_A750_RING_WIN_SMMU, cb + 0x7f4u, 1u, 0u,
                            GG_A750_RING_POLL_TLB_ITERS, 10u, &v) != GG_A750_RING_OK)
        return GG_A750_RING_ERR_MAP;

    /* 4. Re-enable CB0 (active: 0x1127 -> HUPCF=1, CFIE=0, CFCFG=0; restore: 0x1027 -> 0x27) */
    if (ops->write32(ops->cookie, GG_A750_RING_WIN_SMMU, cb + 0x00u, sctlr_val) ||
        ops->barrier(ops->cookie) ||
        ops->read32(ops->cookie, GG_A750_RING_WIN_SMMU, cb + 0x00u, &v) ||
        (v & sctlr_expect) != sctlr_expect)
        return GG_A750_RING_ERR_MAP;

    if (res && lpac_attach >= 0) {
        res->cb0_sctlr = v;
        if (ops->read32(ops->cookie, GG_A750_RING_WIN_SMMU, cb + 0x04u, &v2) == 0)
            res->cb0_actlr = v2;
        if (ops->read32(ops->cookie, GG_A750_RING_WIN_SMMU, cb + 0x30u, &v2) == 0)
            res->cb0_tcr = v2;
    }

    if (ops->write32(ops->cookie, GG_A750_RING_WIN_SMMU, s2cr_off, GG_A750_SMMU_GPU_BANK) ||
        ops->barrier(ops->cookie) ||
        ops->read32(ops->cookie, GG_A750_RING_WIN_SMMU, s2cr_off, &v) ||
        v != (uint32_t)GG_A750_SMMU_GPU_BANK)
        return GG_A750_RING_ERR_MAP;

    if (attach_lpac) {
        if (ops->write32(ops->cookie, GG_A750_RING_WIN_SMMU, lpac_smr,
                         0x80000000u | (uint32_t)GG_A750_RING_LPAC_SID) ||
            ops->write32(ops->cookie, GG_A750_RING_WIN_SMMU, lpac_s2cr, GG_A750_SMMU_GPU_BANK) ||
            ops->barrier(ops->cookie) ||
            ops->read32(ops->cookie, GG_A750_RING_WIN_SMMU, lpac_s2cr, &v) ||
            v != (uint32_t)GG_A750_SMMU_GPU_BANK) {
            (void)ops->write32(ops->cookie, GG_A750_RING_WIN_SMMU, lpac_s2cr, 0x20000u);
            (void)ops->write32(ops->cookie, GG_A750_RING_WIN_SMMU, lpac_smr, 0u);
            (void)ops->barrier(ops->cookie);
            return GG_A750_RING_ERR_MAP;
        }
        if (res)
            res->lpac_sid_routed = 1u;
    }

    return GG_A750_RING_OK;
}

/* Read ONLY always-on SMMU + GMU registers (ZERO GX MMIO reads).
 * Returns non-zero if any SMMU fault, GMU fault/NMI, RBBM AO error, GX power
 * collapse, or AHB fence drop is present, setting res->sub_error to the cause. */
static inline int gg_a750_ring_capture_ao(const struct gg_a750_ring_ops *ops,
                                          struct gg_a750_ring_result *res)
{
    uint32_t v = 0u;
    uint64_t far64 = 0u;
    uint32_t cb0 = (uint32_t)GG_A750_SMMU_CB_BASE +
                   (uint32_t)GG_A750_SMMU_GPU_BANK * (uint32_t)GG_A750_SMMU_CB_STRIDE;
    uint32_t cb2 = (uint32_t)GG_A750_SMMU_CB_BASE +
                   (uint32_t)GG_A750_SMMU_GMU_BANK * (uint32_t)GG_A750_SMMU_CB_STRIDE;
    int faulted = 0;

    if (ops->read32(ops->cookie, GG_A750_RING_WIN_SMMU, GG_A750_SMMU_GFSR, &v) == 0) {
        res->smmu_gfsr = v;
        if (v != 0u) {
            (void)ops->read32(ops->cookie, GG_A750_RING_WIN_SMMU, GG_A750_RING_SMMU_GFSYNR0, &res->smmu_gfsynr0);
            (void)ops->read32(ops->cookie, GG_A750_RING_WIN_SMMU, GG_A750_RING_SMMU_GFSYNR1, &res->smmu_gfsynr1);
            if (!faulted)
                res->sub_error = (int)v;
            faulted = 1;
        }
    }
    if (ops->read32(ops->cookie, GG_A750_RING_WIN_SMMU, cb0 + 0x58u, &v) == 0) {
        res->cb0_fsr = v;
        if ((v & (uint32_t)GG_A750_SMMU_FAULT_MASK) != 0u) {
            if (ops->read64(ops->cookie, GG_A750_RING_WIN_SMMU, cb0 + 0x60u, &far64) == 0)
                res->cb0_far = far64;
            (void)ops->read32(ops->cookie, GG_A750_RING_WIN_SMMU, cb0 + 0x68u, &res->cb0_fsynr0);
            (void)ops->read32(ops->cookie, GG_A750_RING_WIN_SMMU, cb0 + 0x6cu, &res->cb0_fsynr1);
            if (!faulted)
                res->sub_error = (int)v;
            faulted = 1;
        }
    }
    if (ops->read32(ops->cookie, GG_A750_RING_WIN_SMMU, cb2 + 0x58u, &v) == 0) {
        res->cb2_fsr = v;
        if ((v & (uint32_t)GG_A750_SMMU_FAULT_MASK) != 0u) {
            if (!faulted)
                res->sub_error = (int)v;
            faulted = 1;
        }
    }
    if (gg_a750_ring_gmu_rd(ops, GG_A750_W_GFX_PWR_CLK, &v) == 0) {
        res->gmu_gx_pwr_clk = v;
        if ((v & 3u) != 0u) {
            if (!faulted)
                res->sub_error = (int)(0x60000000u | (v & 0xffffu));
            faulted = 1;
        }
    }
    if (gg_a750_ring_gmu_rd(ops, GG_A750_W_AHB_FENCE_CTRL, &v) == 0) {
        res->gmu_ahb_fence = v;
        if (v != 0u) {
            if (!faulted)
                res->sub_error = (int)(0x61000000u | (v & 0xffffu));
            faulted = 1;
        }
    }
    if (gg_a750_ring_gmu_rd(ops, GG_A750_W_AO_GPU_CX_BUSY_STATUS, &v) == 0)
        res->gmu_ao_busy = v;
    if (gg_a750_ring_gmu_rd(ops, GG_A750_W_GMU_RBBM_INT_UNMASKED, &v) == 0) {
        res->rbbm_int_0_status = v;
        if ((v & (uint32_t)GG_A750_RING_RBBM_ERR_MASK) != 0u) {
            if (!faulted)
                res->sub_error = (int)v;
            faulted = 1;
        }
    }
    if (gg_a750_ring_gmu_rd(ops, GG_A750_W_CM3_FW_INIT, &v) == 0) {
        res->gmu_fw_init = v;
        if ((v & (uint32_t)GG_A750_FW_NMI_MASK) != 0u) {
            if (!faulted)
                res->sub_error = (int)v;
            faulted = 1;
        }
    }
    if (gg_a750_ring_gmu_rd(ops, GG_A750_W_GMU2HOST_INFO, &v) == 0) {
        res->gmu_irq_info = v;
        if ((v & (uint32_t)GG_A750_INTR_CM3_FAULT) != 0u) {
            if (!faulted)
                res->sub_error = (int)v;
            faulted = 1;
        }
    }
    return faulted;
}

static inline int gg_a750_ring_gx_safe(const struct gg_a750_ring_result *res)
{
    return (res->gmu_gx_pwr_clk & 3u) == 0u &&
           res->gmu_ahb_fence == 0u &&
           res->smmu_gfsr == 0u &&
           (res->cb0_fsr & (uint32_t)GG_A750_SMMU_FAULT_MASK) == 0u &&
           (res->cb2_fsr & (uint32_t)GG_A750_SMMU_FAULT_MASK) == 0u &&
           (res->gmu_fw_init & (uint32_t)GG_A750_FW_NMI_MASK) == 0u &&
           (res->gmu_irq_info & (uint32_t)GG_A750_INTR_CM3_FAULT) == 0u;
}

static inline void gg_a750_ring_snapshot(const struct gg_a750_ring_ops *ops,
                                         struct gg_a750_ring_result *res)
{
    uint32_t v = 0u;

    (void)gg_a750_ring_capture_ao(ops, res);

    /* Guard all GX diagnostic reads on live GX_ON=1, AHB_FENCE=ALLOW (0),
     * no SMMU fault/stall, and no GMU NMI/CM3 fault. */
    if (!gg_a750_ring_gx_safe(res))
        return;

    if (gg_a750_ring_gpu_rd(ops, GG_A750_W_RBBM_STATUS, &v) == 0)
        res->rbbm_status_after = v;
    if (gg_a750_ring_gpu_rd(ops, GG_A750_W_RBBM_STATUS3, &v) == 0)
        res->rbbm_status3 = v;
    if (gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_INTERRUPT_STATUS, &v) == 0) {
        res->cp_int_status = v;
        if ((v & 1u) != 0u) { /* CP_INT_OPCODEERROR */
            if (gg_a750_ring_gpu_wr(ops, GG_A750_W_CP_SQE_STAT_ADDR, 1u) == 0 &&
                ops->barrier(ops->cookie) == 0 &&
                gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_SQE_STAT_DATA, &v) == 0)
                res->cp_sqe_opcode = v;
        }
        if ((res->cp_int_status & (1u << 2)) != 0u) { /* CP_INT_CPHWFAULT */
            if (gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_HW_FAULT, &v) == 0)
                res->cp_hw_fault = v;
        }
        if ((res->cp_int_status & (1u << 4)) != 0u) { /* CP_INT_REGISTERPROTECTION */
            if (gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_PROTECT_STATUS, &v) == 0)
                res->cp_protect_status = v;
        }
    }
    if (gg_a750_ring_gpu_wr(ops, GG_A750_W_CP_SQE_STAT_ADDR, 0u) == 0 &&
        ops->barrier(ops->cookie) == 0 &&
        gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_SQE_STAT_DATA, &v) == 0)
        res->cp_sqe_pc = v;
    if (gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_RB_RPTR, &v) == 0)
        res->rptr_observed = v;
}

static inline int gg_a750_ring_check_faults(const struct gg_a750_ring_ops *ops,
                                            struct gg_a750_ring_result *res,
                                            int allow_gx_read)
{
    uint32_t v = 0u;

    if (gg_a750_ring_capture_ao(ops, res))
        return 1;
    if (allow_gx_read && gg_a750_ring_gx_safe(res) &&
        gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_INTERRUPT_STATUS, &v) == 0 && v != 0u) {
        res->cp_int_status = v;
        res->sub_error = (int)v;
        return 1;
    }
    return 0;
}

static inline int gg_a750_ring_quiesce_and_restore(const struct gg_a750_ring_ops *ops,
                                                   const struct gg_a750_ring_config *cfg,
                                                   struct gg_a750_ring_result *res,
                                                   int cp_unhalted, int keepalive_set)
{
    unsigned i;
    int idle = 1;
    uint32_t busy = 0u, gx_pwr = 0u, fence = 0u;
    uint32_t cb0 = (uint32_t)GG_A750_SMMU_CB_BASE +
                   (uint32_t)GG_A750_SMMU_GPU_BANK * (uint32_t)GG_A750_SMMU_CB_STRIDE;

    /* If CB0 stalled on a fault (FSR.SS bit 30), clear FSR & terminate so NOC cannot hang. */
    if ((res->cb0_fsr & (1u << 30)) != 0u) {
        (void)ops->write32(ops->cookie, GG_A750_RING_WIN_SMMU, cb0 + 0x58u, 0xffffffffu);
        (void)ops->write32(ops->cookie, GG_A750_RING_WIN_SMMU, cb0 + 0x08u, 1u);
        (void)ops->barrier(ops->cookie);
    }

    if (cp_unhalted &&
        (res->gmu_fw_init & (uint32_t)GG_A750_FW_NMI_MASK) == 0u &&
        (res->gmu_irq_info & (uint32_t)GG_A750_INTR_CM3_FAULT) == 0u &&
        gg_a750_ring_gmu_rd(ops, GG_A750_W_GFX_PWR_CLK, &gx_pwr) == 0 &&
        gg_a750_ring_gmu_rd(ops, GG_A750_W_AHB_FENCE_CTRL, &fence) == 0 &&
        (gx_pwr & 3u) == 0u && fence == 0u) {
        (void)gg_a750_ring_gpu_wr(ops, GG_A750_W_CP_SQE_CNTL, GG_A750_RING_SQE_HALT);
        (void)ops->barrier(ops->cookie);
        res->cp_halted = 1u;
        idle = 0;
        for (i = 0u; i < (unsigned)GG_A750_RING_POLL_HALT_ITERS; ++i) {
            if (gg_a750_ring_gmu_rd(ops, GG_A750_W_AO_GPU_CX_BUSY_STATUS, &busy) == 0 &&
                (busy & (uint32_t)GG_A750_RING_GPU_BUSY_BIT) == 0u) {
                idle = 1;
                break;
            }
            if (i + 1u < (unsigned)GG_A750_RING_POLL_HALT_ITERS)
                (void)ops->delay_us(ops->cookie, 100u);
        }
    }

    /* Only restore CB0 TTBR0 (and detach optional LPAC slot 2) if GPU is idle and fault-free. */
    if (res->cb0_switched && idle &&
        res->smmu_gfsr == 0u &&
        (res->cb0_fsr & (uint32_t)GG_A750_SMMU_FAULT_MASK) == 0u &&
        gg_a750_ring_cb0_switch(ops, cfg->prev_gpu_root_pa, GG_A750_SMMU_GPU_ASID,
                                GG_A750_RING_CB0_SCTLR_IDLE, -1, res) == GG_A750_RING_OK) {
        res->cb0_restored = 1u;
    }

    if (keepalive_set) {
        (void)gg_a750_ring_gmu_wr(ops, GG_A750_W_GMU_PWR_COL_KEEPALIVE, 0u);
        (void)ops->barrier(ops->cookie);
    }

    gg_a750_ring_ckpt(ops, "teardown_done", res->cp_halted, res->cb0_restored);
    return idle;
}

static inline int gg_a750_ring_rollback(const struct gg_a750_ring_ops *ops,
                                        const struct gg_a750_ring_config *cfg,
                                        struct gg_a750_ring_result *res,
                                        int err, int cp_unhalted, int keepalive_set)
{
    res->error = err;
    gg_a750_ring_snapshot(ops, res);
    if (cp_unhalted || res->cb0_switched || keepalive_set) {
        (void)gg_a750_ring_quiesce_and_restore(ops, cfg, res, cp_unhalted, keepalive_set);
        if (cp_unhalted)
            res->rolled_back = 1u;
    }
    return err;
}

static inline int gg_a750_ring_emit(uint32_t *rb, uint32_t *wptr,
                                    const uint32_t *words, uint32_t count)
{
    uint32_t i;
    if (!rb || !wptr || !words || !count || count >= (uint32_t)GG_A750_RING_RB0_DWORDS)
        return 1;
    for (i = 0u; i < count; ++i) {
        rb[*wptr & ((uint32_t)GG_A750_RING_RB0_DWORDS - 1u)] = words[i];
        *wptr = (*wptr + 1u) & ((uint32_t)GG_A750_RING_RB0_DWORDS - 1u);
    }
    return 0;
}

static inline void gg_a750_ring_emit_ao_diag(const struct gg_a750_ring_ops *ops,
                                             const struct gg_a750_ring_result *res,
                                             const char *ao_tag, const char *gmu_tag,
                                             uint32_t rptr_shadow)
{
    uint32_t b_ao = (res->smmu_gfsr & 0xffffu) | ((rptr_shadow & 0xffffu) << 16);
    uint32_t b_gmu = (res->gmu_gx_pwr_clk & 0xfu) |
                     ((res->gmu_ahb_fence & 0xfu) << 4) |
                     (res->gmu_ao_busy & 0xffffff00u);
    gg_a750_ring_ckpt(ops, ao_tag, res->cb0_fsr, b_ao);
    gg_a750_ring_ckpt(ops, gmu_tag, res->rbbm_int_0_status, b_gmu);
    if ((res->cb0_fsr & (uint32_t)GG_A750_SMMU_FAULT_MASK) != 0u || res->smmu_gfsr != 0u) {
        gg_a750_ring_ckpt(ops, "smmu_flt_far",
                          (uint32_t)(res->cb0_far & 0xffffffffu),
                          (uint32_t)(res->cb0_far >> 32));
        gg_a750_ring_ckpt(ops, "smmu_flt_synr", res->cb0_fsynr0,
                          res->smmu_gfsr ? res->smmu_gfsynr0 : res->cb0_fsynr1);
    }
}

static inline int gg_a750_ring_wait_rptr(const struct gg_a750_ring_ops *ops,
                                         const volatile uint32_t *fence_words,
                                         struct gg_a750_ring_result *res,
                                         uint32_t target_wptr,
                                         unsigned max_iters,
                                         int timeout_err)
{
    unsigned i;
    uint32_t rptr = 0u, sqe_pc = 0u, rsh = 0u;

    for (i = 0u; i < max_iters; ++i) {
        int is_ckpt = (i == 10u || i == 500u || i == 2500u);
        int allow_gx = (i >= 10u);

        if (gg_a750_ring_capture_ao(ops, res)) {
            rsh = fence_words ? fence_words[GG_A750_RING_OFF_RPTR / 4u] : 0u;
            res->rptr_shadow = rsh;
            gg_a750_ring_emit_ao_diag(ops, res, "wait_flt_ao", "wait_flt_gmu", rsh);
            return GG_A750_RING_ERR_FAULT;
        }

        if (fence_words) {
            (void)ops->barrier(ops->cookie);
            rsh = fence_words[GG_A750_RING_OFF_RPTR / 4u];
            res->rptr_shadow = rsh;
            if (rsh == target_wptr &&
                (res->gmu_ao_busy & (uint32_t)GG_A750_RING_GPU_BUSY_BIT) == 0u)
                allow_gx = 1;
        }

        if (is_ckpt) {
            const char *ao_tag = (i == 10u) ? "poll_ao_1ms" :
                                 (i == 500u) ? "poll_ao_50ms" : "poll_ao_250ms";
            const char *gmu_tag = (i == 10u) ? "poll_gmu_1ms" :
                                  (i == 500u) ? "poll_gmu_50ms" : "poll_gmu_250ms";
            gg_a750_ring_emit_ao_diag(ops, res, ao_tag, gmu_tag, rsh);
        }

        if (allow_gx && gg_a750_ring_gx_safe(res)) {
            uint32_t cp_int = 0u;
            if (gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_INTERRUPT_STATUS, &cp_int))
                return GG_A750_RING_ERR_IO;
            if (cp_int != 0u) {
                res->cp_int_status = cp_int;
                res->sub_error = (int)cp_int;
                gg_a750_ring_ckpt(ops, "wait_flt_cp", cp_int, res->rptr_observed);
                return GG_A750_RING_ERR_FAULT;
            }
            if (gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_RB_RPTR, &rptr))
                return GG_A750_RING_ERR_IO;
            res->rptr_observed = rptr;
            if (is_ckpt) {
                const char *gx_tag = (i == 10u) ? "poll_gx_1ms" :
                                     (i == 500u) ? "poll_gx_50ms" : "poll_gx_250ms";
                if (gg_a750_ring_gpu_wr(ops, GG_A750_W_CP_SQE_STAT_ADDR, 0u) == 0 &&
                    ops->barrier(ops->cookie) == 0 &&
                    gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_SQE_STAT_DATA, &sqe_pc) == 0)
                    res->cp_sqe_pc = sqe_pc;
                gg_a750_ring_ckpt(ops, gx_tag, rptr, res->cp_sqe_pc);
            }
            if (rptr == target_wptr &&
                (res->gmu_ao_busy & (uint32_t)GG_A750_RING_GPU_BUSY_BIT) == 0u)
                return GG_A750_RING_OK;
        }

        if (i + 1u < max_iters && ops->delay_us(ops->cookie, 100u))
            return GG_A750_RING_ERR_IO;
    }
    return timeout_err;
}

/* Populate the 17-entry gen7_pwrup_reglist cpu_gpu_lock buffer at 0x40091000
 * from live GX registers (matching Linux v6.14 a7xx_patch_pwrup_reglist and
 * OnePlus adreno_gen7.c:26-44). */
static inline int gg_a750_ring_patch_pwrup(const struct gg_a750_ring_ops *ops,
                                           const struct gg_a750_ring_config *cfg)
{
    static const uint32_t regs[GG_A750_RING_PWRUP_ENTRIES] = {
        GG_A750_W_UCHE_TRAP_BASE_LO,
        GG_A750_W_UCHE_TRAP_BASE_HI,
        GG_A750_W_UCHE_WRITE_THRU_BASE_LO,
        GG_A750_W_UCHE_WRITE_THRU_BASE_HI,
        GG_A750_W_UCHE_GMEM_RANGE_MIN_LO,
        GG_A750_W_UCHE_GMEM_RANGE_MIN_HI,
        GG_A750_W_UCHE_GMEM_RANGE_MAX_LO,
        GG_A750_W_UCHE_GMEM_RANGE_MAX_HI,
        GG_A750_W_UCHE_CACHE_WAYS,
        GG_A750_W_UCHE_MODE_CNTL,
        GG_A750_W_RB_NC_MODE_CNTL,
        GG_A750_W_RB_CMP_DBG_ECO_CNTL,
        GG_A750_W_GRAS_NC_MODE_CNTL,
        GG_A750_W_RB_CTX_SW_GMEM_SR,
        GG_A750_W_UCHE_GBIF_GX_CONFIG,
        GG_A750_W_UCHE_CLIENT_PF,
        GG_A750_W_TPL1_DBG_ECO_CNTL1
    };
    uint32_t *lock = (uint32_t *)cfg->fence_cpu + (GG_A750_RING_OFF_PWRUP / 4u);
    unsigned i;

    lock[0] = 0u; /* gpu_req */
    lock[1] = 0u; /* cpu_req */
    lock[2] = 0u; /* turn */
    lock[3] = ((uint32_t)GG_A750_RING_PWRUP_ENTRIES << 8); /* ifpc=0, preempt=17, dyn=0 */

    for (i = 0u; i < (unsigned)GG_A750_RING_PWRUP_ENTRIES; ++i) {
        uint32_t val = 0u;
        if (gg_a750_ring_gpu_rd(ops, regs[i], &val))
            return 1;
        lock[4u + i * 2u] = regs[i];
        lock[5u + i * 2u] = val;
    }

    if (!ops->cache_publish(ops->cookie, cfg->fence_cpu, GG_A750_RING_FENCE_BYTES) ||
        ops->barrier(ops->cookie))
        return 1;
    return 0;
}

/* Exact SM8650 Adreno 750v2 (gen7_9_0 / gen7_9_1) 48 protected register ranges
 * from pinned OnePlus adreno-gpulist.h:2327-2376. */
static inline int gg_a750_ring_program_protect(const struct gg_a750_ring_ops *ops,
                                               uint32_t *count_out)
{
    static const struct { uint32_t start, end, noaccess; } prot[GG_A750_RING_CP_PROTECT_CNT] = {
        { 0x00000u, 0x004ffu, 0u }, { 0x0050bu, 0x00563u, 0u },
        { 0x00584u, 0x006c1u, 0u }, { 0x00706u, 0x00706u, 0u },
        { 0x00720u, 0x0073fu, 0u }, { 0x00760u, 0x007ffu, 0u },
        { 0x00800u, 0x00882u, 1u }, { 0x008a0u, 0x008a8u, 1u },
        { 0x008abu, 0x00a40u, 0u }, { 0x00900u, 0x0094du, 1u },
        { 0x0098du, 0x00a3fu, 1u }, { 0x00a41u, 0x00bffu, 1u },
        { 0x00df0u, 0x00df1u, 1u }, { 0x00e01u, 0x00e01u, 1u },
        { 0x00e07u, 0x00e0fu, 1u }, { 0x02840u, 0x03cc3u, 1u },
        { 0x03cc4u, 0x05cc3u, 0u }, { 0x08630u, 0x087ffu, 1u },
        { 0x08e00u, 0x08e00u, 1u }, { 0x08e08u, 0x08e08u, 1u },
        { 0x08e50u, 0x08e6fu, 1u }, { 0x08e79u, 0x09100u, 1u },
        { 0x09624u, 0x097ffu, 1u }, { 0x09b0bu, 0x09dffu, 0u },
        { 0x09e1au, 0x09e1bu, 1u }, { 0x09e40u, 0x09e40u, 1u },
        { 0x09e64u, 0x09e64u, 1u }, { 0x09e70u, 0x09e71u, 1u },
        { 0x09e78u, 0x09fffu, 1u }, { 0x0a630u, 0x0a7ffu, 1u },
        { 0x0ae02u, 0x0ae02u, 1u }, { 0x0ae50u, 0x0ae5fu, 1u },
        { 0x0ae66u, 0x0ae69u, 1u }, { 0x0ae6fu, 0x0ae72u, 1u },
        { 0x0b602u, 0x0b607u, 1u }, { 0x0ec00u, 0x0fbffu, 1u },
        { 0x0fc00u, 0x11bffu, 0u }, { 0x18400u, 0x1857fu, 0u },
        { 0x18580u, 0x1a57fu, 1u }, { 0x1a580u, 0x1c57fu, 1u },
        { 0x1c580u, 0x1e57fu, 1u }, { 0x1f400u, 0x1f843u, 1u },
        { 0x1f844u, 0x1f8b7u, 0u }, { 0x1f87fu, 0x1f8a2u, 1u },
        { 0x1f8b8u, 0x218b7u, 1u }, { 0x27800u, 0x2787fu, 1u },
        { 0x27880u, 0x27c01u, 0u }, { 0x27c02u, 0x27c02u, 1u }
    };
    unsigned i;
    if (gg_a750_ring_gpu_wr_verify(ops, GG_A750_W_CP_PROTECT_CNTL, 0xbu))
        return 1;
    (*count_out)++;
    for (i = 0u; i < (unsigned)GG_A750_RING_CP_PROTECT_CNT; ++i) {
        uint32_t span = prot[i].end - prot[i].start;
        uint32_t val = (prot[i].start & 0x3ffffu) |
                       ((span & 0x1fffu) << 18) |
                       (prot[i].noaccess ? (1u << 31) : 0u);
        if (gg_a750_ring_gpu_wr(ops, (uint32_t)GG_A750_W_CP_PROTECT_REG + i, val))
            return 1;
        (*count_out)++;
    }
    return 0;
}

struct gg_a750_ib1_ring_bridge {
    const struct gg_a750_ring_ops *ops;
    struct gg_a750_ring_result    *res;
};

static inline int gg_a750_ib1_read_rptr(void *cookie, uint32_t *rptr_out)
{
    struct gg_a750_ib1_ring_bridge *b = GGU_CAST(struct gg_a750_ib1_ring_bridge *, cookie);
    if (!b || !b->ops || !b->res || !rptr_out)
        return 1;
    if (gg_a750_ring_capture_ao(b->ops, b->res) || !gg_a750_ring_gx_safe(b->res))
        return 1;
    return gg_a750_ring_gpu_rd(b->ops, GG_A750_W_CP_RB_RPTR, rptr_out);
}

static inline int gg_a750_ib1_write_wptr(void *cookie, uint32_t wptr)
{
    struct gg_a750_ib1_ring_bridge *b = GGU_CAST(struct gg_a750_ib1_ring_bridge *, cookie);
    if (!b || !b->ops)
        return 1;
    return gg_a750_ring_gpu_wr(b->ops, GG_A750_W_CP_RB_WPTR, wptr);
}

static inline int gg_a750_ib1_cache_publish(void *cookie, const void *ptr, size_t bytes)
{
    struct gg_a750_ib1_ring_bridge *b = GGU_CAST(struct gg_a750_ib1_ring_bridge *, cookie);
    if (!b || !b->ops || !b->ops->cache_publish)
        return 0;
    return b->ops->cache_publish(b->ops->cookie, ptr, bytes);
}

static inline int gg_a750_ib1_barrier(void *cookie)
{
    struct gg_a750_ib1_ring_bridge *b = GGU_CAST(struct gg_a750_ib1_ring_bridge *, cookie);
    if (!b || !b->ops || !b->ops->barrier)
        return 1;
    return b->ops->barrier(b->ops->cookie);
}

static inline int gg_a750_ib1_delay_us(void *cookie, unsigned us)
{
    struct gg_a750_ib1_ring_bridge *b = GGU_CAST(struct gg_a750_ib1_ring_bridge *, cookie);
    if (!b || !b->ops || !b->ops->delay_us)
        return 1;
    return b->ops->delay_us(b->ops->cookie, us);
}

static inline int gg_a750_ib1_check_fault(void *cookie)
{
    struct gg_a750_ib1_ring_bridge *b = GGU_CAST(struct gg_a750_ib1_ring_bridge *, cookie);
    if (!b || !b->ops || !b->res)
        return 1;
    return gg_a750_ring_capture_ao(b->ops, b->res);
}

static inline int gg_a750_ring_build_ib1_stream(uint32_t *ib1_words, uint32_t cap_dwords,
                                                uint32_t *dwords_out)
{
    uint32_t pos = 0u;
    if (!ib1_words || !dwords_out || cap_dwords < 16u)
        return GGU_ERR_INVAL;
    if (ggu_pm4_emit_nop(ib1_words, cap_dwords, &pos, 1u) != GGU_OK ||
        ggu_pm4_emit_mem_write32(ib1_words, cap_dwords, &pos,
                                 (uint64_t)GG_A750_RING_IOVA_SCRATCH + GG_A750_RING_IB1_OFF0,
                                 GG_A750_RING_IB1_MAGIC0) != GGU_OK ||
        ggu_pm4_emit_mem_write32(ib1_words, cap_dwords, &pos,
                                 (uint64_t)GG_A750_RING_IOVA_SCRATCH + GG_A750_RING_IB1_OFF1,
                                 GG_A750_RING_IB1_MAGIC1) != GGU_OK ||
        ggu_pm4_emit_mem_write32(ib1_words, cap_dwords, &pos,
                                 (uint64_t)GG_A750_RING_IOVA_SCRATCH + GG_A750_RING_IB1_OFF2,
                                 GG_A750_RING_IB1_MAGIC2) != GGU_OK ||
        ggu_pm4_emit_wait_mem_writes(ib1_words, cap_dwords, &pos) != GGU_OK)
        return GGU_ERR_NOSPC;
    *dwords_out = pos;
    return GGU_OK;
}

static inline int gg_a750_ring_run(const struct gg_a750_ring_ops *ops,
                                   const struct gg_a750_ring_config *cfg,
                                   struct gg_a750_ring_result *res)
{
    size_t i;
    uint32_t v = 0u, v2 = 0u, wptr = 0u;
    int cp_unhalted = 0, keepalive_set = 0;
    size_t sqe_payload = 0u, sqe_map_bytes = 0u;
    size_t aqe_payload = 0u, aqe_map_bytes = 0u;
    volatile uint32_t *fence_words;
    int rc;

    if (!res)
        return GG_A750_RING_ERR_ARG;
    for (i = 0u; i < sizeof(*res); ++i)
        ((unsigned char *)res)[i] = 0u;

    if (!ops || !ops->read32 || !ops->write32 || !ops->read64 || !ops->write64 ||
        !ops->barrier || !ops->delay_us || !ops->cache_publish || !cfg) {
        res->error = GG_A750_RING_ERR_ARG;
        return GG_A750_RING_ERR_ARG;
    }

    /* Phase 1: Pre-flight validation (ZERO device writes) */
    res->phase = GG_A750_RING_PH_PREFLIGHT;
    gg_a750_ring_ckpt(ops, "preflight_begin", (uint32_t)cfg->sqe_fw_bytes, (uint32_t)cfg->aqe_fw_bytes);
    if (!gg_a750_pa_valid(cfg->prev_gpu_root_pa) ||
        !cfg->table_cpu || ((uintptr_t)cfg->table_cpu & 7u) ||
        !gg_a750_pa_valid(cfg->table_pa) ||
        cfg->table_bytes < (size_t)GG_A750_RING_TABLE_MIN_BYTES || (cfg->table_bytes & 4095u) ||
        !cfg->sqe_cpu || !gg_a750_pa_valid(cfg->sqe_pa) || (cfg->sqe_buf_bytes & 4095u) ||
        !cfg->rb0_cpu || !gg_a750_pa_valid(cfg->rb0_pa) ||
        cfg->rb0_bytes < (size_t)GG_A750_RING_RB0_BYTES || (cfg->rb0_bytes & 4095u) ||
        !cfg->fence_cpu || !gg_a750_pa_valid(cfg->fence_pa) ||
        cfg->fence_bytes < (size_t)GG_A750_RING_FENCE_BYTES || (cfg->fence_bytes & 4095u) ||
        !cfg->sqe_fw) {
        res->error = GG_A750_RING_ERR_ARG;
        return GG_A750_RING_ERR_ARG;
    }

    if (cfg->ib1_enable != 0u) {
        if (!cfg->ib1_cpu || ((uintptr_t)cfg->ib1_cpu & 7u) ||
            !gg_a750_pa_valid(cfg->ib1_pa) ||
            cfg->ib1_bytes < (size_t)GG_A750_RING_IB1_BYTES || (cfg->ib1_bytes & 4095u) ||
            !cfg->scratch_cpu || ((uintptr_t)cfg->scratch_cpu & 7u) ||
            !gg_a750_pa_valid(cfg->scratch_pa) ||
            cfg->scratch_bytes < (size_t)GG_A750_RING_SCRATCH_BYTES || (cfg->scratch_bytes & 4095u) ||
            !cfg->uabi_ctx) {
            res->error = GG_A750_RING_ERR_ARG;
            return GG_A750_RING_ERR_ARG;
        }
        res->ib1_enabled = 1u;
    }

    if (cfg->sqe_fw_bytes <= 4u || ((cfg->sqe_fw_bytes - 4u) & 3u) != 0u) {
        res->error = GG_A750_RING_ERR_FIRMWARE;
        return GG_A750_RING_ERR_FIRMWARE;
    }
    sqe_payload = cfg->sqe_fw_bytes - 4u;
    sqe_map_bytes = (sqe_payload + 4095u) & ~(size_t)4095u;
    if (sqe_map_bytes == 0u || sqe_map_bytes > (size_t)GG_A750_RING_MAX_UCODE_BYTES ||
        sqe_map_bytes > cfg->sqe_buf_bytes) {
        res->error = GG_A750_RING_ERR_FIRMWARE;
        return GG_A750_RING_ERR_FIRMWARE;
    }
    res->sqe_payload_bytes = (uint32_t)sqe_payload;

    if (cfg->aqe_fw != NULL) {
        if (!cfg->aqe_cpu || !gg_a750_pa_valid(cfg->aqe_pa) || (cfg->aqe_buf_bytes & 4095u) ||
            cfg->aqe_fw_bytes <= 4u || ((cfg->aqe_fw_bytes - 4u) & 3u) != 0u) {
            res->error = GG_A750_RING_ERR_FIRMWARE;
            return GG_A750_RING_ERR_FIRMWARE;
        }
        aqe_payload = cfg->aqe_fw_bytes - 4u;
        aqe_map_bytes = (aqe_payload + 4095u) & ~(size_t)4095u;
        if (aqe_map_bytes == 0u || aqe_map_bytes > (size_t)GG_A750_RING_MAX_UCODE_BYTES ||
            aqe_map_bytes > cfg->aqe_buf_bytes) {
            res->error = GG_A750_RING_ERR_FIRMWARE;
            return GG_A750_RING_ERR_FIRMWARE;
        }
        res->aqe_payload_bytes = (uint32_t)aqe_payload;
    }

    /* Optional read-only ZAP PAS 13 ELF32 metadata validation (0 device writes). */
    if (cfg->zap_fw != NULL) {
        struct ggs_zap_plan zplan;
        if (!ggs_zap_plan(cfg->zap_fw, cfg->zap_fw_bytes, &zplan)) {
            res->error = GG_A750_RING_ERR_ZAP_META;
            return GG_A750_RING_ERR_ZAP_META;
        }
        res->zap_plan_valid = 1u;
        res->zap_load_bytes = zplan.load_bytes;
        res->zap_mem_bytes = zplan.memory_bytes;
        res->zap_hash_bytes = zplan.hash_bytes;
    }

    /* Verify live G3-LIVE hardware prerequisites (SMMU CB0/CB2, GMU running, GX ON, AHB ALLOW) */
    {
        uint32_t cb0 = (uint32_t)GG_A750_SMMU_CB_BASE +
                       (uint32_t)GG_A750_SMMU_GPU_BANK * (uint32_t)GG_A750_SMMU_CB_STRIDE;
        uint32_t cb2 = (uint32_t)GG_A750_SMMU_CB_BASE +
                       (uint32_t)GG_A750_SMMU_GMU_BANK * (uint32_t)GG_A750_SMMU_CB_STRIDE;
        uint32_t pf_id = 0u, pf_val = 0u;
        if (ops->read32(ops->cookie, GG_A750_RING_WIN_SMMU, GG_A750_SMMU_ID0, &v) ||
            v != (uint32_t)GG_A750_SMMU_ID0_SM8650) { pf_id = 1u; pf_val = v; }
        else if (ops->read32(ops->cookie, GG_A750_RING_WIN_SMMU, GG_A750_SMMU_GFSR, &v) ||
                 v != 0u) { pf_id = 2u; pf_val = v; }
        else if (ops->read32(ops->cookie, GG_A750_RING_WIN_SMMU, cb2 + 0x58u, &v) ||
                 (v & (uint32_t)GG_A750_SMMU_FAULT_MASK) != 0u) { pf_id = 3u; pf_val = v; }
        else if (ops->read32(ops->cookie, GG_A750_RING_WIN_SMMU, cb0 + 0x58u, &v) ||
                 (v & (uint32_t)GG_A750_SMMU_FAULT_MASK) != 0u) { pf_id = 4u; pf_val = v; }
        else if (ops->read32(ops->cookie, GG_A750_RING_WIN_SMMU, cb0 + 0x00u, &v) ||
                 (v & 1u) == 0u) { pf_id = 5u; pf_val = v; }
        else if (ops->read32(ops->cookie, GG_A750_RING_WIN_SMMU,
                             GG_A750_SMMU_SMR_BASE + 4u * (uint32_t)GG_A750_SMMU_GPU_SLOT, &v) ||
                 v != (0x80000000u | (uint32_t)GG_A750_SMMU_GPU_SID)) { pf_id = 6u; pf_val = v; }
        else if (ops->read32(ops->cookie, GG_A750_RING_WIN_SMMU,
                             GG_A750_SMMU_S2CR_BASE + 4u * (uint32_t)GG_A750_SMMU_GPU_SLOT, &v2) ||
                 v2 != (uint32_t)GG_A750_SMMU_GPU_BANK) { pf_id = 7u; pf_val = v2; }
        else if (gg_a750_ring_gmu_rd(ops, GG_A750_W_CM3_SYSRESET, &v) ||
                 v != 0u) { pf_id = 8u; pf_val = v; }
        else if (gg_a750_ring_gmu_rd(ops, GG_A750_W_CM3_FW_INIT, &v) ||
                 (v & (uint32_t)GG_A750_FW_INIT_MASK) != (uint32_t)GG_A750_FW_INIT_OK ||
                 (v & (uint32_t)GG_A750_FW_NMI_MASK) != 0u) { pf_id = 9u; pf_val = v; }
        else if (gg_a750_ring_gmu_rd(ops, GG_A750_W_GMU2HOST_INFO, &v) ||
                 (v & (uint32_t)GG_A750_INTR_CM3_FAULT) != 0u) { pf_id = 10u; pf_val = v; }
        else if (gg_a750_ring_gmu_rd(ops, GG_A750_W_GFX_PWR_CLK, &v) ||
                 (v & 3u) != 0u) { pf_id = 11u; pf_val = v; }
        else if (gg_a750_ring_gmu_rd(ops, GG_A750_W_AHB_FENCE_CTRL, &v) ||
                 v != 0u) { pf_id = 12u; pf_val = v; }
        else if (gg_a750_ring_gpu_rd(ops, GG_A750_W_RBBM_STATUS, &res->rbbm_status_before) ||
                 res->rbbm_status_before == UINT32_MAX) { pf_id = 13u; pf_val = res->rbbm_status_before; }
        else if (gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_SQE_CNTL, &res->sqe_cntl_before) ||
                 res->sqe_cntl_before == UINT32_MAX ||
                 res->sqe_cntl_before == (uint32_t)GG_A750_RING_SQE_RUN) { pf_id = 14u; pf_val = res->sqe_cntl_before; }
        if (pf_id != 0u) {
            res->sub_error = (int)pf_id;
            res->error = GG_A750_RING_ERR_PREFLIGHT;
            gg_a750_ring_ckpt(ops, "preflight_fail", pf_id, pf_val);
            return GG_A750_RING_ERR_PREFLIGHT;
        }
    }
    gg_a750_ring_ckpt(ops, "preflight_ok", res->rbbm_status_before, res->sqe_cntl_before);

    /* Phase 2: Populate SQE/AQE/RB0/Fence+Pwrup RAM, build CB0 ArmSmmu4K page table & switch CB0 */
    res->phase = GG_A750_RING_PH_MAP_CB0;
    {
        uint8_t *sqe_dst = (uint8_t *)cfg->sqe_cpu;
        const uint8_t *sqe_src = (const uint8_t *)cfg->sqe_fw + 4u;
        uint8_t *rb_dst = (uint8_t *)cfg->rb0_cpu;
        uint8_t *fence_dst = (uint8_t *)cfg->fence_cpu;
        ArmSmmu4KConfig sconf;
        ArmSmmu4KRange ranges[6];
        ArmSmmu4KResult sres;
        size_t nranges = 0u;
        ArmSmmu4KStatus st;

        for (i = 0u; i < sqe_map_bytes; ++i)
            sqe_dst[i] = (i < sqe_payload) ? sqe_src[i] : 0u;
        for (i = 0u; i < sqe_payload; ++i) {
            if (sqe_dst[i] != sqe_src[i]) {
                res->error = GG_A750_RING_ERR_FIRMWARE;
                return GG_A750_RING_ERR_FIRMWARE;
            }
        }
        if (!ops->cache_publish(ops->cookie, cfg->sqe_cpu, sqe_map_bytes)) {
            res->error = GG_A750_RING_ERR_IO;
            return GG_A750_RING_ERR_IO;
        }

        ranges[nranges].iova = GG_A750_RING_IOVA_SQE;
        ranges[nranges].physical = cfg->sqe_pa;
        ranges[nranges].bytes = sqe_map_bytes;
        ranges[nranges].permissions = ArmSmmu4KRead | ArmSmmu4KExecute;
        ranges[nranges].writeback = 0u;
        ranges[nranges].shareability = 2u;
        nranges++;

        if (cfg->aqe_fw != NULL) {
            uint8_t *aqe_dst = (uint8_t *)cfg->aqe_cpu;
            const uint8_t *aqe_src = (const uint8_t *)cfg->aqe_fw + 4u;
            for (i = 0u; i < aqe_map_bytes; ++i)
                aqe_dst[i] = (i < aqe_payload) ? aqe_src[i] : 0u;
            for (i = 0u; i < aqe_payload; ++i) {
                if (aqe_dst[i] != aqe_src[i]) {
                    res->error = GG_A750_RING_ERR_FIRMWARE;
                    return GG_A750_RING_ERR_FIRMWARE;
                }
            }
            if (!ops->cache_publish(ops->cookie, cfg->aqe_cpu, aqe_map_bytes)) {
                res->error = GG_A750_RING_ERR_IO;
                return GG_A750_RING_ERR_IO;
            }
            ranges[nranges].iova = GG_A750_RING_IOVA_AQE;
            ranges[nranges].physical = cfg->aqe_pa;
            ranges[nranges].bytes = aqe_map_bytes;
            ranges[nranges].permissions = ArmSmmu4KRead | ArmSmmu4KExecute;
            ranges[nranges].writeback = 0u;
            ranges[nranges].shareability = 2u;
            nranges++;
            res->aqe_mapped = 1u;
        }

        /* Poison unused RB0 bytes with 0xaa (matching adreno_gen7.c:1086) */
        for (i = 0u; i < (size_t)GG_A750_RING_RB0_BYTES; ++i)
            rb_dst[i] = 0xaau;
        if (!ops->cache_publish(ops->cookie, cfg->rb0_cpu, GG_A750_RING_RB0_BYTES)) {
            res->error = GG_A750_RING_ERR_IO;
            return GG_A750_RING_ERR_IO;
        }

        ranges[nranges].iova = GG_A750_RING_IOVA_RB0;
        ranges[nranges].physical = cfg->rb0_pa;
        ranges[nranges].bytes = GG_A750_RING_RB0_BYTES;
        ranges[nranges].permissions = ArmSmmu4KRead | ArmSmmu4KWrite;
        ranges[nranges].writeback = 0u;
        ranges[nranges].shareability = 2u;
        nranges++;

        /* Zero 8 KiB: page 0 = RPTR shadow + HW fence, page 1 = cpu_gpu_lock pwrup_reglist */
        for (i = 0u; i < (size_t)GG_A750_RING_FENCE_BYTES; ++i)
            fence_dst[i] = 0u;
        fence_words = (volatile uint32_t *)cfg->fence_cpu;
        fence_words[GG_A750_RING_OFF_FENCE / 4u] = GG_A750_RING_FENCE_INIT;
        fence_words[GG_A750_RING_OFF_EVENT_TS / 4u] = GG_A750_RING_EVENT_TS_INIT;
        if (!ops->cache_publish(ops->cookie, cfg->fence_cpu, GG_A750_RING_FENCE_BYTES)) {
            res->error = GG_A750_RING_ERR_IO;
            return GG_A750_RING_ERR_IO;
        }

        ranges[nranges].iova = GG_A750_RING_IOVA_FENCE;
        ranges[nranges].physical = cfg->fence_pa;
        ranges[nranges].bytes = GG_A750_RING_FENCE_BYTES;
        ranges[nranges].permissions = ArmSmmu4KRead | ArmSmmu4KWrite;
        ranges[nranges].writeback = 0u;
        ranges[nranges].shareability = 2u;
        nranges++;

        if (cfg->ib1_enable != 0u) {
            uint8_t *ib1_dst = (uint8_t *)cfg->ib1_cpu;
            uint8_t *scr_dst = (uint8_t *)cfg->scratch_cpu;
            volatile uint32_t *scr_words = (volatile uint32_t *)cfg->scratch_cpu;
            uint32_t ib_dw = 0u;

            for (i = 0u; i < (size_t)GG_A750_RING_IB1_BYTES; ++i)
                ib1_dst[i] = 0u;
            if (gg_a750_ring_build_ib1_stream((uint32_t *)cfg->ib1_cpu,
                                              (uint32_t)(GG_A750_RING_IB1_BYTES / 4u),
                                              &ib_dw) != GGU_OK) {
                res->error = GG_A750_RING_ERR_IB1_SUBMIT;
                return GG_A750_RING_ERR_IB1_SUBMIT;
            }
            res->ib1_dwords = ib_dw;
            if (!ops->cache_publish(ops->cookie, cfg->ib1_cpu, GG_A750_RING_IB1_BYTES)) {
                res->error = GG_A750_RING_ERR_IO;
                return GG_A750_RING_ERR_IO;
            }

            for (i = 0u; i < (size_t)GG_A750_RING_SCRATCH_BYTES; ++i)
                scr_dst[i] = 0u;
            scr_words[GG_A750_RING_IB1_OFF0 / 4u] = GG_A750_RING_IB1_INIT0;
            scr_words[GG_A750_RING_IB1_OFF1 / 4u] = GG_A750_RING_IB1_INIT1;
            scr_words[GG_A750_RING_IB1_OFF2 / 4u] = GG_A750_RING_IB1_INIT2;
            if (!ops->cache_publish(ops->cookie, cfg->scratch_cpu, GG_A750_RING_SCRATCH_BYTES)) {
                res->error = GG_A750_RING_ERR_IO;
                return GG_A750_RING_ERR_IO;
            }

            ranges[nranges].iova = GG_A750_RING_IOVA_IB1;
            ranges[nranges].physical = cfg->ib1_pa;
            ranges[nranges].bytes = GG_A750_RING_IB1_BYTES;
            ranges[nranges].permissions = ArmSmmu4KRead | ArmSmmu4KWrite;
            ranges[nranges].writeback = 0u;
            ranges[nranges].shareability = 2u;
            nranges++;

            ranges[nranges].iova = GG_A750_RING_IOVA_SCRATCH;
            ranges[nranges].physical = cfg->scratch_pa;
            ranges[nranges].bytes = GG_A750_RING_SCRATCH_BYTES;
            ranges[nranges].permissions = ArmSmmu4KRead | ArmSmmu4KWrite;
            ranges[nranges].writeback = 0u;
            ranges[nranges].shareability = 2u;
            nranges++;
        }

        for (i = 0u; i < cfg->table_bytes; ++i)
            ((uint8_t *)cfg->table_cpu)[i] = 0u;

        sconf.input_bits = 32u;
        sconf.output_bits = 36u;
        sconf.table_physical = cfg->table_pa;
        sconf.leaf_budget = 256u;
        st = ArmSmmu4KBuild(&sconf, ranges, nranges,
                            (uint64_t *)cfg->table_cpu,
                            cfg->table_bytes / 4096u, &sres);
        if (st != ArmSmmu4KSuccess) {
            res->sub_error = (int)st;
            res->error = GG_A750_RING_ERR_MAP;
            return GG_A750_RING_ERR_MAP;
        }
        res->table_pages = (uint32_t)sres.table_pages;
        res->leaf_pages = (uint32_t)sres.leaf_pages;

        /* Persistent G5B live mode: pre-link L2[1..29] -> zeroed L3 pages 3..31
         * (60 MiB aperture 0x40000000..0x43bfffff) so user BOs >= 0x40100000 can
         * map/unmap 4 KiB L3 leaves dynamically without ever mutating L1/L2. */
        if (cfg->keep_online != 0u) {
            uint64_t *tbl = (uint64_t *)cfg->table_cpu;
            uint32_t k;
            if (cfg->table_bytes < 0x20000u || sres.table_pages != 3u) {
                res->error = GG_A750_RING_ERR_MAP;
                return GG_A750_RING_ERR_MAP;
            }
            for (k = 1u; k < 30u; ++k) {
                tbl[512u + k] = (cfg->table_pa + (uint64_t)(2u + k) * UINT64_C(4096)) | UINT64_C(3);
            }
            res->table_pages = 32u;
        }

        if (!ops->cache_publish(ops->cookie, cfg->table_cpu, cfg->table_bytes) ||
            ops->barrier(ops->cookie)) {
            res->error = GG_A750_RING_ERR_IO;
            return GG_A750_RING_ERR_IO;
        }

        gg_a750_ring_ckpt(ops, "cb0_switch_begin", (uint32_t)(cfg->table_pa & 0xffffffffu), res->leaf_pages);
        rc = gg_a750_ring_cb0_switch(ops, cfg->table_pa, GG_A750_RING_CB0_ASID,
                                     GG_A750_RING_CB0_SCTLR_RUN, 1, res);
        if (rc != GG_A750_RING_OK) {
            res->error = rc;
            return rc;
        }
        res->cb0_switched = 1u;
        gg_a750_ring_ckpt(ops, "cb0_switch_ok", res->cb0_sctlr, res->cb0_tcr);
        gg_a750_ring_ckpt(ops, "cb0_meta",
                          (res->table_pages & 0xffffu) | ((res->leaf_pages & 0xffffu) << 16),
                          res->cb0_actlr);
    }

    /* Optional SM8650 SCM SMMU aperture configuration (0x42000c1b, best-effort) */
    if (ops->smmu_aperture != NULL) {
        int ap_rc = 0;
        (void)ops->smmu_aperture(ops->cookie, &ap_rc);
        res->aperture_rc = ap_rc;
        gg_a750_ring_ckpt(ops, "aperture_done", (uint32_t)ap_rc, 0u);
    }

    /* Phase 3: Exact Ace-5-verified Adreno 750v2 (gen7_9_1) GX register setup.
     * Matches adreno_gen7.c:gen7_start() + scripts/gpu_terminal_gen7_config.py;
     * hardware clock gating (CGC P2S) runs LAST after all GX sub-blocks are programmed. */
    res->phase = GG_A750_RING_PH_GX_CONFIG;
    if (gg_a750_ring_gmu_wr(ops, GG_A750_W_GMU_PWR_COL_KEEPALIVE, 1u) ||
        ops->barrier(ops->cookie))
        return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_IO, cp_unhalted, keepalive_set);
    keepalive_set = 1;

    if (gg_a750_ring_gmu_rd(ops, GG_A750_W_GFX_PWR_CLK, &v) ||
        gg_a750_ring_gmu_rd(ops, GG_A750_W_AHB_FENCE_CTRL, &v2) ||
        (v & 3u) != 0u || v2 != 0u)
        return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_PREFLIGHT, cp_unhalted, keepalive_set);
    gg_a750_ring_ckpt(ops, "gx_cfg_begin", v, v2);

    /* Clear BOTH CX-side GBIF_HALT and GX-side RBBM_GBIF_HALT with readback (a6xx_gpu.c:1061),
     * mask all GPU IRQs (pure polling mode), and clear stale IRQ status */
    if (gg_a750_ring_gpu_wr(ops, GG_A750_W_GBIF_HALT, 0u) ||
        gg_a750_ring_gpu_rd(ops, GG_A750_W_GBIF_HALT, &v) ||
        gg_a750_ring_gpu_wr(ops, GG_A750_W_RBBM_GBIF_HALT, 0u) ||
        gg_a750_ring_gpu_rd(ops, GG_A750_W_RBBM_GBIF_HALT, &v2) ||
        gg_a750_ring_gpu_wr_verify(ops, GG_A750_W_RBBM_INT_0_MASK, 0u) ||
        gg_a750_ring_gpu_wr(ops, GG_A750_W_RBBM_INT_CLEAR_CMD, 0xffffffffu) ||
        ops->barrier(ops->cookie))
        return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_IO, cp_unhalted, keepalive_set);
    res->gx_regs_programmed += 4u;

    /* Exact Ace-5-proven GBIF, UCHE, UBWC (HBB=16, MAL=32, UBWC4), CP_AHB_CNTL, ECO & APRIV */
    {
        static const struct { uint32_t word, val; } gx_table[] = {
            { GG_A750_W_GBIF_QSB_SIDE0,            0x00071620u },
            { GG_A750_W_GBIF_QSB_SIDE1,            0x00071620u },
            { GG_A750_W_GBIF_QSB_SIDE2,            0x00071620u },
            { GG_A750_W_GBIF_QSB_SIDE3,            0x00071620u },
            { GG_A750_W_RBBM_GBIF_CLIENT_QOS,      0x02120212u },
            { GG_A750_W_UCHE_GBIF_GX_CONFIG,       0x010240e0u },
            { GG_A750_W_RBBM_PERFCTR_GPU_BUSY,     0xffffffffu },
            { GG_A750_W_UCHE_TRAP_BASE_LO,         0xfffff000u },
            { GG_A750_W_UCHE_TRAP_BASE_HI,         0x0001ffffu },
            { GG_A750_W_UCHE_WRITE_THRU_BASE_LO,   0xfffff000u },
            { GG_A750_W_UCHE_WRITE_THRU_BASE_HI,   0x0001ffffu },
            { GG_A750_W_UCHE_GMEM_RANGE_MIN_LO,    0x01000000u },
            { GG_A750_W_UCHE_GMEM_RANGE_MIN_HI,    0x00000000u },
            { GG_A750_W_UCHE_GMEM_RANGE_MAX_LO,    0x012fffffu },
            { GG_A750_W_UCHE_GMEM_RANGE_MAX_HI,    0x00000000u },
            { GG_A750_W_UCHE_CACHE_WAYS,           0x00800000u },
            { GG_A750_W_UCHE_CMDQ_CONFIG,          0x0006690eu },
            { GG_A750_W_CP_AHB_CNTL,               0x00000001u }, /* default AHB slave response = ERROR */
            { GG_A750_W_RBBM_PERFCTR_CNTL,         0x00000001u },
            { GG_A750_W_CP_PERFCTR_CP_SEL_0,       0x00000000u }, /* PERF_CP_ALWAYS_COUNT */
            { GG_A750_W_RBBM_NC_MODE_CNTL,         0x00000001u }, /* macrotile_mode = 1 */
            { GG_A750_W_RB_NC_MODE_CNTL,           0x00000816u },
            { GG_A750_W_TPL1_NC_MODE_CNTL,         0x00000006u },
            { GG_A750_W_TPL1_BICUBIC_TABLE_1,      0x3fe05ff4u },
            { GG_A750_W_TPL1_BICUBIC_TABLE_2,      0x3fa0ebeeu },
            { GG_A750_W_TPL1_BICUBIC_TABLE_3,      0x3f5193edu },
            { GG_A750_W_TPL1_BICUBIC_TABLE_4,      0x3f0243f0u },
            { GG_A750_W_SP_NC_MODE_CNTL,           0x00000026u },
            { GG_A750_W_GRAS_NC_MODE_CNTL,         0x00000060u },
            { GG_A750_W_UCHE_MODE_CNTL,            0x00600000u },
            { GG_A750_W_RBBM_INTERFACE_HANG_CNTL,  0x40cfffffu },
            { GG_A750_W_UCHE_CLIENT_PF,            0x00000081u },
            { GG_A750_W_TPL1_DBG_ECO_CNTL1,        0x000c0700u },
            { GG_A750_W_CP_APRIV_CNTL,             0x0000006fu },
            { GG_A750_W_CP_BV_APRIV_CNTL,          0x0000000fu },
            { GG_A750_W_CP_LPAC_APRIV_CNTL,        0x0000000fu },
            { GG_A750_W_CP_AQE_APRIV_CNTL,         0x00000001u }
        };
        for (i = 0u; i < sizeof(gx_table) / sizeof(gx_table[0]); ++i) {
            if (gg_a750_ring_gpu_wr(ops, gx_table[i].word, gx_table[i].val))
                return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_IO, cp_unhalted, keepalive_set);
            res->gx_regs_programmed++;
        }
    }

    /* RMW registers: RB_CMP_DBG_ECO_CNTL BIT(19), GBIF_CX_CONFIG[31:29]=1, GMU busy counters */
    if (gg_a750_ring_gpu_rd(ops, GG_A750_W_RB_CMP_DBG_ECO_CNTL, &v) ||
        gg_a750_ring_gpu_wr(ops, GG_A750_W_RB_CMP_DBG_ECO_CNTL, v | (1u << 19)) ||
        gg_a750_ring_gpu_rd(ops, GG_A750_W_GBIF_CX_CONFIG, &v) ||
        gg_a750_ring_gpu_wr(ops, GG_A750_W_GBIF_CX_CONFIG, (v & ~0xe0000000u) | 0x20000000u) ||
        gg_a750_ring_gmu_wr(ops, GG_A750_W_GMU_PWR_CNTR_SEL_1, 4u) ||
        gg_a750_ring_gmu_wr(ops, GG_A750_W_AO_GPU_CX_BUSY_MASK, 0xff000000u) ||
        gg_a750_ring_gmu_rd(ops, GG_A750_W_GMU_PWR_CNTR_SEL_0, &v) ||
        gg_a750_ring_gmu_wr(ops, GG_A750_W_GMU_PWR_CNTR_SEL_0, (v & ~0xffu) | 0x20u) ||
        gg_a750_ring_gmu_wr(ops, GG_A750_W_GMU_PWR_CNTR_EN, 1u) ||
        ops->barrier(ops->cookie))
        return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_IO, cp_unhalted, keepalive_set);
    res->gx_regs_programmed += 6u;

    if (gg_a750_ring_program_protect(ops, &res->gx_regs_programmed) ||
        ops->barrier(ops->cookie))
        return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_CP_REG, cp_unhalted, keepalive_set);

    /* Disable trusted memory range (matching Linux v6.14 a6xx_gpu.c:1068-1079)
     * so no IOVA range is diverted to unmapped secure SID 2. */
    if (gg_a750_ring_gpu_wr(ops, GG_A750_W_RBBM_SECVID_TSB_CNTL, 0u) ||
        gg_a750_ring_gpu_wr(ops, GG_A750_W_RBBM_SECVID_TSB_BASE_LO, 0u) ||
        gg_a750_ring_gpu_wr(ops, GG_A750_W_RBBM_SECVID_TSB_BASE_HI, 0u) ||
        gg_a750_ring_gpu_wr(ops, GG_A750_W_RBBM_SECVID_TSB_SIZE, 0u) ||
        ops->barrier(ops->cookie))
        return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_IO, cp_unhalted, keepalive_set);
    res->gx_regs_programmed += 4u;

    /* LAST in GX_CONFIG: GMU AO CGC & A750v2 global CGC P2S handshake (adreno_gen7.c:878) */
    gg_a750_ring_ckpt(ops, "gx_cgc_begin", res->gx_regs_programmed, 0u);
    if (gg_a750_ring_gmu_wr(ops, GG_A750_W_AO_CGC_MODE_CNTL, 0x00020202u) ||
        gg_a750_ring_gmu_wr(ops, GG_A750_W_AO_CGC_DELAY_CNTL, 0x00010111u) ||
        gg_a750_ring_gmu_wr(ops, GG_A750_W_AO_CGC_HYST_CNTL, 0x00005555u) ||
        gg_a750_ring_gpu_wr(ops, GG_A750_W_RBBM_CLOCK_CNTL_GLOBAL, 1u) ||
        gg_a750_ring_gpu_wr(ops, GG_A750_W_RBBM_CGC_GLOBAL_LOAD_CMD, 1u) ||
        gg_a750_ring_gpu_wr(ops, GG_A750_W_RBBM_CGC_P2S_TRIG_CMD, 1u) ||
        ops->barrier(ops->cookie))
        return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_IO, cp_unhalted, keepalive_set);
    if (gg_a750_ring_poll32(ops, GG_A750_RING_WIN_GPU,
                            (uint32_t)GG_A750_W_RBBM_CGC_P2S_STATUS * 4u, 1u, 1u,
                            GG_A750_RING_POLL_CGC_ITERS, 10u, &v) != GG_A750_RING_OK)
        return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_CGC, cp_unhalted, keepalive_set);
    res->cgc_txdone = 1u;
    if (gg_a750_ring_gpu_wr(ops, GG_A750_W_RBBM_CLOCK_CNTL_GLOBAL, 0u) ||
        ops->barrier(ops->cookie))
        return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_IO, cp_unhalted, keepalive_set);
    res->gx_regs_programmed += 7u;
    if (gg_a750_ring_patch_pwrup(ops, cfg))
        return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_IO, cp_unhalted, keepalive_set);
    gg_a750_ring_ckpt(ops, "gx_cfg_ok", res->gx_regs_programmed, res->cgc_txdone);

    /* Phase 4: Program RB0 / RPTR / SQE / AQE bases and unhalt SQE */
    res->phase = GG_A750_RING_PH_CP_SETUP;
    gg_a750_ring_ckpt(ops, "cp_setup_begin", GG_A750_RING_IOVA_SQE, GG_A750_RING_IOVA_RB0);
    if (gg_a750_ring_gpu_wr_verify(ops, GG_A750_W_CP_RB_RPTR_ADDR_LO,
                                   GG_A750_RING_IOVA_FENCE + GG_A750_RING_OFF_RPTR) ||
        gg_a750_ring_gpu_wr_verify(ops, GG_A750_W_CP_RB_RPTR_ADDR_HI, 0u) ||
        gg_a750_ring_gpu_wr_verify(ops, GG_A750_W_CP_BV_RB_RPTR_ADDR_LO,
                                   GG_A750_RING_IOVA_FENCE + GG_A750_RING_OFF_BV_RPTR) ||
        gg_a750_ring_gpu_wr_verify(ops, GG_A750_W_CP_BV_RB_RPTR_ADDR_HI, 0u) ||
        gg_a750_ring_gpu_wr_verify(ops, GG_A750_W_CP_RB_CNTL, GG_A750_RING_RB_CNTL_VAL) ||
        gg_a750_ring_gpu_wr_verify(ops, GG_A750_W_CP_RB_BASE, GG_A750_RING_IOVA_RB0) ||
        gg_a750_ring_gpu_wr_verify(ops, GG_A750_W_CP_RB_BASE_HI, 0u) ||
        gg_a750_ring_gpu_wr_verify(ops, GG_A750_W_CP_SQE_INSTR_BASE_LO, GG_A750_RING_IOVA_SQE) ||
        gg_a750_ring_gpu_wr_verify(ops, GG_A750_W_CP_SQE_INSTR_BASE_HI, 0u))
        return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_CP_REG, cp_unhalted, keepalive_set);

    /* Ensure RB0 RPTR/WPTR start synchronized (reset RPTR via RPTR_WR_EN on re-run) */
    if (gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_RB_RPTR, &v))
        return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_IO, cp_unhalted, keepalive_set);
    if (v != 0u) {
        if (gg_a750_ring_gpu_wr(ops, GG_A750_W_CP_RB_CNTL, GG_A750_RING_RB_CNTL_VAL | (1u << 31)) ||
            gg_a750_ring_gpu_wr(ops, GG_A750_W_CP_RB_RPTR, 0u) ||
            gg_a750_ring_gpu_wr_verify(ops, GG_A750_W_CP_RB_CNTL, GG_A750_RING_RB_CNTL_VAL) ||
            gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_RB_RPTR, &v))
            return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_CP_REG, cp_unhalted, keepalive_set);
    }
    wptr = v & ((uint32_t)GG_A750_RING_RB0_DWORDS - 1u);
    if (gg_a750_ring_gpu_wr_verify(ops, GG_A750_W_CP_RB_WPTR, wptr))
        return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_CP_REG, cp_unhalted, keepalive_set);

    if (res->aqe_mapped) {
        if (gg_a750_ring_gpu_wr_verify(ops, GG_A750_W_CP_AQE_INSTR_BASE_LO_0, GG_A750_RING_IOVA_AQE) ||
            gg_a750_ring_gpu_wr_verify(ops, GG_A750_W_CP_AQE_INSTR_BASE_HI_0, 0u) ||
            gg_a750_ring_gpu_wr_verify(ops, GG_A750_W_CP_AQE_INSTR_BASE_LO_1, GG_A750_RING_IOVA_AQE) ||
            gg_a750_ring_gpu_wr_verify(ops, GG_A750_W_CP_AQE_INSTR_BASE_HI_1, 0u))
            return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_CP_REG, cp_unhalted, keepalive_set);
    }
    gg_a750_ring_ckpt(ops, "cp_setup_ok", GG_A750_RING_RB_CNTL_VAL, wptr);

    /* Unhalt SQE (GEN7_CP_SQE_CNTL = 1, matching a6xx_gpu.c:1333 & adreno_gen7.c:1124) */
    gg_a750_ring_ckpt(ops, "sqe_unhalt", GG_A750_RING_IOVA_PWRUP, GG_PM4_ME_INIT_MASK_A7XX);
    cp_unhalted = 1;
    res->sqe_unhalted = 1u;
    if (gg_a750_ring_gpu_wr(ops, GG_A750_W_CP_SQE_CNTL, GG_A750_RING_SQE_RUN) ||
        ops->barrier(ops->cookie) ||
        ops->delay_us(ops->cookie, 1000u))
        return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_IO, cp_unhalted, keepalive_set);

    /* Observe ALWAYS-ON SMMU + GMU health 1ms after SQE unhalt BEFORE touching CP_RB_WPTR */
    fence_words = (volatile uint32_t *)cfg->fence_cpu;
    if (gg_a750_ring_capture_ao(ops, res)) {
        gg_a750_ring_emit_ao_diag(ops, res, "sqe_flt_ao", "sqe_flt_gmu",
                                  fence_words[GG_A750_RING_OFF_RPTR / 4u]);
        return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_FAULT, cp_unhalted, keepalive_set);
    }
    gg_a750_ring_ckpt(ops, "sqe_ao_ok", res->cb0_fsr,
                      (res->gmu_gx_pwr_clk & 0xfu) |
                      ((res->gmu_ahb_fence & 0xfu) << 4) |
                      (res->gmu_ao_busy & 0xffffff00u));

    /* Phase 5: Submit gen7_cp_init_cmds (CP_THREAD_CONTROL + CP_ME_INIT with populated pwrup_reglist) */
    res->phase = GG_A750_RING_PH_CP_INIT;
    {
        uint32_t init_cmds[10];
        init_cmds[0] = gg_a750_pm4_pkt7(GG_PM4_CP_THREAD_CONTROL, 1u);
        init_cmds[1] = (uint32_t)GG_PM4_THREAD_CONCURRENT_BIN_DIS;
        init_cmds[2] = gg_a750_pm4_pkt7(GG_PM4_CP_ME_INIT, 7u);
        init_cmds[3] = (uint32_t)GG_PM4_ME_INIT_MASK_A7XX;
        init_cmds[4] = 0x00000003u; /* multiple HW contexts */
        init_cmds[5] = 0x20000000u; /* error detection */
        init_cmds[6] = 0x00000002u; /* operation mode mask */
        init_cmds[7] = (uint32_t)GG_A750_RING_IOVA_PWRUP; /* mapped 17-entry cpu_gpu_lock */
        init_cmds[8] = 0x00000000u;
        init_cmds[9] = GG_A750_RING_PWRUP_LEN_FLAG;       /* BIT(31): triplet format */

        (void)gg_a750_ring_emit((uint32_t *)cfg->rb0_cpu, &wptr, init_cmds, 10u);
        gg_a750_ring_ckpt(ops, "cp_init_submit", wptr, init_cmds[3]);
        if (!ops->cache_publish(ops->cookie, cfg->rb0_cpu, GG_A750_RING_RB0_BYTES) ||
            ops->barrier(ops->cookie) ||
            gg_a750_ring_gpu_wr(ops, GG_A750_W_CP_RB_WPTR, wptr) ||
            ops->barrier(ops->cookie))
            return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_IO, cp_unhalted, keepalive_set);

        gg_a750_ring_ckpt(ops, "wptr_written", wptr, res->phase);
        rc = gg_a750_ring_wait_rptr(ops, fence_words, res, wptr, GG_A750_RING_POLL_CP_INIT_ITERS,
                                    GG_A750_RING_ERR_CP_INIT_TIMEOUT);
        if (rc != GG_A750_RING_OK)
            return gg_a750_ring_rollback(ops, cfg, res, rc, cp_unhalted, keepalive_set);
        res->cp_init_done = 1u;
        res->cp_init_rptr = res->rptr_observed;
        gg_a750_ring_ckpt(ops, "cp_init_ok", res->cp_init_rptr, fence_words[GG_A750_RING_OFF_RPTR / 4u]);
    }

    /* Phase 6: Check RBBM_SECVID_TRUST_CNTL; exit secure mode via ZAP PAS 13 if required */
    res->phase = GG_A750_RING_PH_SECVID;
    if (gg_a750_ring_gpu_rd(ops, GG_A750_W_RBBM_SECVID_TRUST_CNTL, &res->secvid_trust_before))
        return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_IO, cp_unhalted, keepalive_set);
    gg_a750_ring_ckpt(ops, "secvid_check", res->secvid_trust_before, res->zap_plan_valid);

    if (res->secvid_trust_before == 0u) {
        res->secvid_trust_after = 0u;
        res->zap_mode = GG_A750_RING_ZAP_NOT_NEEDED;
    } else if (ops->zap_load != NULL && res->zap_plan_valid) {
        gg_a750_ring_ckpt(ops, "zap_pas13_begin", res->zap_mem_bytes, res->zap_load_bytes);
        rc = ops->zap_load(ops->cookie, &res->zap_scm_rc);
        if (rc != 0) {
            res->sub_error = rc;
            return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_ZAP, cp_unhalted, keepalive_set);
        }
        res->zap_authenticated = 1u;
        res->zap_mode = GG_A750_RING_ZAP_PAS13;
        {
            uint32_t sec_cmds[2];
            sec_cmds[0] = gg_a750_pm4_pkt7(GG_PM4_CP_SET_SECURE_MODE, 1u);
            sec_cmds[1] = 0x00000000u;
            (void)gg_a750_ring_emit((uint32_t *)cfg->rb0_cpu, &wptr, sec_cmds, 2u);
            gg_a750_ring_ckpt(ops, "sec_mode_submit", wptr, 0u);
            if (!ops->cache_publish(ops->cookie, cfg->rb0_cpu, GG_A750_RING_RB0_BYTES) ||
                ops->barrier(ops->cookie) ||
                gg_a750_ring_gpu_wr(ops, GG_A750_W_CP_RB_WPTR, wptr) ||
                ops->barrier(ops->cookie))
                return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_IO, cp_unhalted, keepalive_set);

            gg_a750_ring_ckpt(ops, "wptr_written", wptr, res->phase);
            rc = gg_a750_ring_wait_rptr(ops, fence_words, res, wptr, GG_A750_RING_POLL_CP_INIT_ITERS,
                                        GG_A750_RING_ERR_SECVID);
            if (rc != GG_A750_RING_OK)
                return gg_a750_ring_rollback(ops, cfg, res, rc, cp_unhalted, keepalive_set);
        }
        if (gg_a750_ring_gpu_rd(ops, GG_A750_W_RBBM_SECVID_TRUST_CNTL, &res->secvid_trust_after))
            return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_IO, cp_unhalted, keepalive_set);
        gg_a750_ring_ckpt(ops, "zap_pas13_ok", (uint32_t)res->zap_scm_rc, res->secvid_trust_after);
        if (res->secvid_trust_after != 0u)
            return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_SECVID, cp_unhalted, keepalive_set);
    } else if (cfg->allow_direct_secvid_write) {
        if (gg_a750_ring_gpu_wr(ops, GG_A750_W_RBBM_SECVID_TRUST_CNTL, 0u) ||
            ops->barrier(ops->cookie) ||
            gg_a750_ring_gpu_rd(ops, GG_A750_W_RBBM_SECVID_TRUST_CNTL, &res->secvid_trust_after))
            return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_IO, cp_unhalted, keepalive_set);
        res->zap_mode = GG_A750_RING_ZAP_DIRECT;
        if (res->secvid_trust_after != 0u)
            return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_SECVID, cp_unhalted, keepalive_set);
    } else {
        /* Unprivileged/pre-ZAP RB0 test path: never blindly write TZ-locked register. */
        res->secvid_trust_after = res->secvid_trust_before;
        res->zap_mode = GG_A750_RING_ZAP_SKIPPED;
    }

    /* Phase 7: Submit PM4 Type-7 hardware proof stream on RB0.
     *   G4 (ib1_enable==0): direct RB0 CP_MEM_WRITE(0xA750BEEF) + CP_EVENT_WRITE7(0xA7500001).
     *   G5A (ib1_enable!=0): Wave 9C ggu_submit_ib() emitting CP_INDIRECT_BUFFER(0x400a0000) +
     *     CP_WAIT_FOR_IDLE + CP_MEM_WRITE32/64(0xA7501B01) + CP_WAIT_MEM_WRITES. */
    res->phase = GG_A750_RING_PH_FENCE_SUBMIT;
    if (cfg->ib1_enable != 0u) {
        uint32_t br_cmds[2];
        struct ggu_gem_new_req nreq;
        struct ggu_gem_new_rsp ib_bo, scr_bo;
        struct ggu_ring_state ggu_ring;
        struct ggu_ring_ops ggu_rops;
        struct gg_a750_ib1_ring_bridge bridge;
        struct ggu_submit_ib_req sub_req;
        struct ggu_submit_ib_rsp sub_rsp;
        volatile uint64_t *fence64_cpu =
            (volatile uint64_t *)cfg->fence_cpu + (GG_A750_RING_OFF_FENCE64 / 8u);
        int urc;

        /* Select BR thread explicitly (matching live-verified G4 & Linux a7xx_submit) */
        br_cmds[0] = gg_a750_pm4_pkt7(GG_PM4_CP_THREAD_CONTROL, 1u);
        br_cmds[1] = (uint32_t)GG_PM4_THREAD_BR;
        (void)gg_a750_ring_emit((uint32_t *)cfg->rb0_cpu, &wptr, br_cmds, 2u);

        urc = ggu_ctx_init(cfg->uabi_ctx, 1u, (uint64_t)GG_A750_RING_IOVA_SQE,
                           UINT64_C(0x00200000), GGU_PAGE_SIZE);
        if (urc != GGU_OK) {
            res->sub_error = urc;
            return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_IB1_SUBMIT,
                                         cp_unhalted, keepalive_set);
        }

        ggu_zero_mem(&nreq, sizeof(nreq));
        nreq.size = GG_A750_RING_IB1_BYTES;
        nreq.fixed_iova = GG_A750_RING_IOVA_IB1;
        nreq.flags = GGU_BO_WC | GGU_BO_MAP_FIXED;
        urc = ggu_gem_new(cfg->uabi_ctx, GGU_NULL, &nreq, &ib_bo);
        if (urc == GGU_OK) {
            ggu_zero_mem(&nreq, sizeof(nreq));
            nreq.size = GG_A750_RING_SCRATCH_BYTES;
            nreq.fixed_iova = GG_A750_RING_IOVA_SCRATCH;
            nreq.flags = GGU_BO_WC | GGU_BO_MAP_FIXED;
            urc = ggu_gem_new(cfg->uabi_ctx, GGU_NULL, &nreq, &scr_bo);
        }
        if (urc == GGU_OK) {
            urc = ggu_ring_init(&ggu_ring, (uint32_t *)cfg->rb0_cpu,
                                GG_A750_RING_RB0_DWORDS,
                                &fence_words[GG_A750_RING_OFF_FENCE / 4u],
                                (uint64_t)GG_A750_RING_IOVA_FENCE + GG_A750_RING_OFF_FENCE,
                                fence64_cpu,
                                (uint64_t)GG_A750_RING_IOVA_FENCE + GG_A750_RING_OFF_FENCE64);
        }
        if (urc != GGU_OK) {
            (void)ggu_ctx_teardown(cfg->uabi_ctx, GGU_NULL, GGU_NULL);
            res->sub_error = urc;
            return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_IB1_SUBMIT,
                                         cp_unhalted, keepalive_set);
        }

        /* Re-seed fence sentinels after ggu_ring_init zeroed them & sync RB0 pointers */
        fence_words[GG_A750_RING_OFF_FENCE / 4u] = GG_A750_RING_FENCE_INIT;
        *fence64_cpu = GG_A750_RING_FENCE64_INIT;
        if (!ops->cache_publish(ops->cookie, cfg->fence_cpu, GG_A750_RING_FENCE_BYTES)) {
            (void)ggu_ctx_teardown(cfg->uabi_ctx, GGU_NULL, GGU_NULL);
            return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_IO,
                                         cp_unhalted, keepalive_set);
        }

        ggu_ring.wptr = wptr;
        ggu_ring.rptr_cached = wptr;
        ggu_ring.next_seq64 = (uint64_t)GG_A750_RING_IB1_FENCE_MAGIC;

        bridge.ops = ops;
        bridge.res = res;
        ggu_zero_mem(&ggu_rops, sizeof(ggu_rops));
        ggu_rops.cookie = &bridge;
        ggu_rops.read_rptr = gg_a750_ib1_read_rptr;
        ggu_rops.write_wptr = gg_a750_ib1_write_wptr;
        ggu_rops.cache_publish = gg_a750_ib1_cache_publish;
        ggu_rops.barrier = gg_a750_ib1_barrier;
        ggu_rops.delay_us = gg_a750_ib1_delay_us;
        ggu_rops.check_fault = gg_a750_ib1_check_fault;

        ggu_zero_mem(&sub_req, sizeof(sub_req));
        sub_req.nr_ibs = 1u;
        sub_req.flags = GGU_SUBMIT_FLAG_WAIT_IDLE;
        sub_req.ibs[0].iova = GG_A750_RING_IOVA_IB1;
        sub_req.ibs[0].bo_handle = ib_bo.handle;
        sub_req.ibs[0].dwords = res->ib1_dwords;
        sub_req.ibs[0].offset_bytes = 0u;
        sub_req.ibs[0].flags = 0u;

        gg_a750_ring_ckpt(ops, "ib1_submit", wptr, GG_A750_RING_IOVA_IB1);
        urc = ggu_submit_ib(cfg->uabi_ctx, &ggu_ring, &ggu_rops, &sub_req, &sub_rsp);
        (void)ggu_ctx_teardown(cfg->uabi_ctx, GGU_NULL, GGU_NULL);
        if (urc != GGU_OK) {
            res->sub_error = urc;
            return gg_a750_ring_rollback(ops, cfg, res,
                                         urc == GGU_ERR_FAULT ? GG_A750_RING_ERR_FAULT :
                                         urc == GGU_ERR_IO ? GG_A750_RING_ERR_IO :
                                         GG_A750_RING_ERR_IB1_SUBMIT,
                                         cp_unhalted, keepalive_set);
        }
        wptr = sub_rsp.wptr_after;
        res->wptr_submitted = wptr;
        res->ib1_ring_dwords = sub_rsp.ring_dwords;
    } else {
        uint32_t cmds[15];
        uint32_t fence_lo = (uint32_t)GG_A750_RING_IOVA_FENCE + (uint32_t)GG_A750_RING_OFF_FENCE;
        uint32_t ts_lo = (uint32_t)GG_A750_RING_IOVA_FENCE + (uint32_t)GG_A750_RING_OFF_EVENT_TS;

        cmds[0]  = gg_a750_pm4_pkt7(GG_PM4_CP_NOP, 1u);
        cmds[1]  = 0x00000000u;
        cmds[2]  = gg_a750_pm4_pkt7(GG_PM4_CP_MEM_WRITE, 3u);
        cmds[3]  = fence_lo;
        cmds[4]  = 0x00000000u;
        cmds[5]  = (uint32_t)GG_A750_RING_FENCE_MAGIC;
        cmds[6]  = gg_a750_pm4_pkt7(GG_PM4_CP_WAIT_MEM_WRITES, 0u);
        cmds[7]  = gg_a750_pm4_pkt7(GG_PM4_CP_THREAD_CONTROL, 1u);
        cmds[8]  = (uint32_t)GG_PM4_THREAD_BR;
        cmds[9]  = gg_a750_pm4_pkt7(GG_PM4_CP_EVENT_WRITE7, 4u);
        cmds[10] = (uint32_t)GG_PM4_EVENT_CACHE_CLEAN | (uint32_t)GG_PM4_EVENT_WRITE_ENABLED;
        cmds[11] = ts_lo;
        cmds[12] = 0x00000000u;
        cmds[13] = (uint32_t)GG_A750_RING_EVENT_TS_MAGIC;
        cmds[14] = gg_a750_pm4_pkt7(GG_PM4_CP_WAIT_MEM_WRITES, 0u);

        (void)gg_a750_ring_emit((uint32_t *)cfg->rb0_cpu, &wptr, cmds, 15u);
        res->wptr_submitted = wptr;
        gg_a750_ring_ckpt(ops, "fence_submit", wptr, fence_lo);

        if (!ops->cache_publish(ops->cookie, cfg->rb0_cpu, GG_A750_RING_RB0_BYTES) ||
            ops->barrier(ops->cookie) ||
            gg_a750_ring_gpu_wr(ops, GG_A750_W_CP_RB_WPTR, wptr) ||
            ops->barrier(ops->cookie))
            return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_IO, cp_unhalted, keepalive_set);
    }

    /* Phase 8: Bounded AO-first poll for RB0 RPTR == WPTR, expected fence, and GPU idle */
    res->phase = GG_A750_RING_PH_FENCE_WAIT;
    gg_a750_ring_ckpt(ops, "wptr_written", wptr, res->phase);
    fence_words = (volatile uint32_t *)cfg->fence_cpu;
    {
        uint32_t expected_fence = cfg->ib1_enable ? (uint32_t)GG_A750_RING_IB1_FENCE_MAGIC
                                                  : (uint32_t)GG_A750_RING_FENCE_MAGIC;
        volatile uint64_t *fence64_cpu =
            (volatile uint64_t *)cfg->fence_cpu + (GG_A750_RING_OFF_FENCE64 / 8u);
        for (i = 0u; i < (size_t)GG_A750_RING_POLL_FENCE_ITERS; ++i) {
            uint32_t rptr = 0u, sqe_pc = 0u;
            uint32_t fval, tsval, rsh, bvrsh;
            uint64_t f64 = 0u;
            int is_ckpt = (i == 10u || i == 500u || i == 2500u);
            int allow_gx = (i >= 10u);

            if (gg_a750_ring_capture_ao(ops, res)) {
                rsh = fence_words[GG_A750_RING_OFF_RPTR / 4u];
                res->rptr_shadow = rsh;
                gg_a750_ring_emit_ao_diag(ops, res, "fence_flt_ao", "fence_flt_gmu", rsh);
                return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_FAULT, cp_unhalted, keepalive_set);
            }

            if (ops->barrier(ops->cookie))
                return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_IO, cp_unhalted, keepalive_set);

            rsh = fence_words[GG_A750_RING_OFF_RPTR / 4u];
            bvrsh = fence_words[GG_A750_RING_OFF_BV_RPTR / 4u];
            fval = fence_words[GG_A750_RING_OFF_FENCE / 4u];
            tsval = fence_words[GG_A750_RING_OFF_EVENT_TS / 4u];
            if (cfg->ib1_enable != 0u)
                f64 = *fence64_cpu;

            res->rptr_shadow = rsh;
            res->bv_rptr_shadow = bvrsh;
            res->fence_val = fval;
            res->event_ts_val = tsval;
            if (cfg->ib1_enable != 0u)
                res->ib1_fence64_val = f64;

            if (fval == expected_fence &&
                (res->gmu_ao_busy & (uint32_t)GG_A750_RING_GPU_BUSY_BIT) == 0u)
                allow_gx = 1;

            if (is_ckpt) {
                const char *ao_tag = (i == 10u) ? "fence_ao_1ms" :
                                     (i == 500u) ? "fence_ao_50ms" : "fence_ao_250ms";
                const char *gmu_tag = (i == 10u) ? "fence_gmu_1ms" :
                                      (i == 500u) ? "fence_gmu_50ms" : "fence_gmu_250ms";
                gg_a750_ring_emit_ao_diag(ops, res, ao_tag, gmu_tag, rsh);
            }

            if (allow_gx && gg_a750_ring_gx_safe(res)) {
                if (gg_a750_ring_check_faults(ops, res, 1))
                    return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_FAULT, cp_unhalted, keepalive_set);
                if (gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_RB_RPTR, &rptr))
                    return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_IO, cp_unhalted, keepalive_set);
                res->rptr_observed = rptr;
                if (is_ckpt) {
                    const char *gx_tag = (i == 10u) ? "fence_gx_1ms" :
                                         (i == 500u) ? "fence_gx_50ms" : "fence_gx_250ms";
                    if (gg_a750_ring_gpu_wr(ops, GG_A750_W_CP_SQE_STAT_ADDR, 0u) == 0 &&
                        ops->barrier(ops->cookie) == 0 &&
                        gg_a750_ring_gpu_rd(ops, GG_A750_W_CP_SQE_STAT_DATA, &sqe_pc) == 0)
                        res->cp_sqe_pc = sqe_pc;
                    gg_a750_ring_ckpt(ops, gx_tag, rptr, fval);
                }
                if (rptr == wptr && fval == expected_fence &&
                    (!cfg->ib1_enable || f64 == (uint64_t)GG_A750_RING_IB1_FENCE_MAGIC) &&
                    (res->gmu_ao_busy & (uint32_t)GG_A750_RING_GPU_BUSY_BIT) == 0u) {
                    res->fence_ok = 1u;
                    if (cfg->ib1_enable != 0u)
                        res->ib1_fence64_ok = (f64 == (uint64_t)GG_A750_RING_IB1_FENCE_MAGIC) ? 1u : 0u;
                    else
                        res->event_ts_ok = (tsval == (uint32_t)GG_A750_RING_EVENT_TS_MAGIC) ? 1u : 0u;
                    res->rptr_shadow_ok = (rsh == wptr) ? 1u : 0u;
                    break;
                }
            }
            if (i + 1u < (size_t)GG_A750_RING_POLL_FENCE_ITERS && ops->delay_us(ops->cookie, 100u))
                return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_IO, cp_unhalted, keepalive_set);
        }
    }

    if (!res->fence_ok)
        return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_FENCE_TIMEOUT, cp_unhalted, keepalive_set);

    gg_a750_ring_ckpt(ops, "fence_done", res->rptr_observed, res->fence_val);

    if (cfg->ib1_enable != 0u) {
        volatile uint32_t *scr_words = (volatile uint32_t *)cfg->scratch_cpu;
        if (ops->barrier(ops->cookie))
            return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_IO, cp_unhalted, keepalive_set);
        res->ib1_w0 = scr_words[GG_A750_RING_IB1_OFF0 / 4u];
        res->ib1_w1 = scr_words[GG_A750_RING_IB1_OFF1 / 4u];
        res->ib1_w2 = scr_words[GG_A750_RING_IB1_OFF2 / 4u];
        res->ib1_ok = (res->ib1_w0 == GG_A750_RING_IB1_MAGIC0 &&
                       res->ib1_w1 == GG_A750_RING_IB1_MAGIC1 &&
                       res->ib1_w2 == GG_A750_RING_IB1_MAGIC2) ? 1u : 0u;
        gg_a750_ring_ckpt(ops, "ib1_done", res->ib1_w0, res->ib1_w2);
        if (!res->ib1_ok || !res->ib1_fence64_ok)
            return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_IB1_MISMATCH, cp_unhalted, keepalive_set);
    }

    /* Phase 9: Snapshot final healthy telemetry, cleanly halt CP & restore CB0 */
    gg_a750_ring_snapshot(ops, res);
    if (res->smmu_gfsr != 0u ||
        (res->cb0_fsr & (uint32_t)GG_A750_SMMU_FAULT_MASK) != 0u ||
        (res->cb2_fsr & (uint32_t)GG_A750_SMMU_FAULT_MASK) != 0u ||
        (res->rbbm_int_0_status & (uint32_t)GG_A750_RING_RBBM_ERR_MASK) != 0u ||
        res->cp_int_status != 0u) {
        return gg_a750_ring_rollback(ops, cfg, res, GG_A750_RING_ERR_FAULT, cp_unhalted, keepalive_set);
    }

    if (cfg->keep_online != 0u) {
        res->kept_online = 1u;
        res->phase = GG_A750_RING_PH_DONE;
        res->error = GG_A750_RING_OK;
        gg_a750_ring_ckpt(ops, "kept_online", res->wptr_submitted, res->table_pages);
        return GG_A750_RING_OK;
    }

    (void)gg_a750_ring_quiesce_and_restore(ops, cfg, res, cp_unhalted, keepalive_set);
    res->phase = GG_A750_RING_PH_DONE;
    res->error = GG_A750_RING_OK;
    return GG_A750_RING_OK;
}

#endif
