/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Independently implemented SM8650 Iris VPU v3.3 (PAS 9) cold-boot loader
 * and HFIv2 initialization engine for OnePlus Ace 5 (giulia / PKG110).
 *
 * Hardware & ABI evidence:
 * - OnePlus Ace 5 live DT (`runtime.dts`): `video_region@9bb00000` (8 MiB),
 *   `qcom,msm-vidc@aa00000` (`0x0aa00000`, `0xf0000`), non-secure SMMU CBs
 *   SID `0x1940` (`[0x25800000..0xe0000000)`) and `0x1947`.
 * - Live Ace 5 TrustZone probe (`platform.pas.probe`): PAS 9 (`iris_vpu=1`).
 * - Stock Ace 5 signed `vpu33_4v.mbn`: ELF32 Xtensa (`0x5e`), 22 phdrs,
 *   15 nonempty `PF_RELOCATABLE` `PT_LOAD` segments (`0x7ff020` B span,
 *   `+4,064` B headroom inside `0x800000` B), hash segment `PH[21]`,
 *   compact MDT `5,564` B.
 * - OnePlusOSS SM8650 `vendor/qcom/opensource/video-driver/driver/variant/
 *   iris33/src/msm_vidc_iris33.c` (commit `453d8875f815bf9dfad9035982861226a4823a6c`)
 *   and mainline Linux `drivers/media/platform/qcom/iris/` HFI Gen2 wire ABI.
 *
 * Strictly freestanding C11/C++14 (`-mgeneral-regs-only`, zero FP, zero libc).
 * All MMIO accesses on AArch64 use single-register non-writeback `ldr`/`str`
 * instructions (`ESR.ISV=1`) for Gunyah EL2 trap emulation safety.
 */
#ifndef GIULIA_IRIS_VPU_PAS_H
#define GIULIA_IRIS_VPU_PAS_H

#include <stddef.h>
#include <stdint.h>

#ifndef UINT16_C
#define UINT16_C(x) ((uint16_t)(x##U))
#endif
#ifndef UINT32_C
#define UINT32_C(x) x##U
#endif
#ifndef UINT64_C
#define UINT64_C(x) x##ULL
#endif
#ifndef UINT64_MAX
#define UINT64_MAX (~(uint64_t)0)
#endif

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wpadded"
#pragma clang diagnostic ignored "-Wsign-conversion"
#pragma clang diagnostic ignored "-Wdeclaration-after-statement"
#endif
#include "../common/giulia_sha256.h"
#include "../platform/giulia_scm.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ==========================================================================
 * 1. SM8650 OnePlus Ace 5 Iris VPU v3.3 Hardware Constants & Status Codes
 * ========================================================================== */

#define GIVP_PAS_ID_IRIS_VPU            UINT32_C(9)
#define GIVP_CARVEOUT_PHYS              UINT64_C(0x9bb00000)
#define GIVP_CARVEOUT_BYTES             UINT32_C(0x00800000)
#define GIVP_IRIS_MMIO_PHYS             UINT64_C(0x0aa00000)
#define GIVP_IRIS_MMIO_BYTES            UINT32_C(0x000f0000)

#define GIVP_SMMU_NONSEC_SID            UINT32_C(0x1940)
#define GIVP_SMMU_NONSEC_IOVA_START     UINT32_C(0x25800000)
#define GIVP_SMMU_NONSEC_IOVA_END       UINT32_C(0xe0000000)
#define GIVP_SMMU_NONSEC_PIXEL_SID      UINT32_C(0x1947)

#define GIVP_PAGE_BYTES                 UINT32_C(4096)
#define GIVP_MAX_COPY_CHUNK_BYTES       UINT32_C(0x00200000)
#define GIVP_MAX_PACK_BYTES             UINT32_C(0x01000000)
#define GIVP_PACK_HEADER_BYTES          UINT32_C(4096)
#define GIVP_PACK_FORMAT_VERSION        UINT32_C(1)
#define GIVP_PACK_FLAG_RELOCATABLE      UINT32_C(0x00000001)
#define GIVP_PACK_SEG_TABLE_OFF         UINT32_C(192)
#define GIVP_PACK_SEG_RECORD_BYTES      UINT32_C(32)
#define GIVP_MAX_SEGMENTS               UINT32_C(64)
#define GIVP_MAX_PHDRS                  UINT32_C(80)
#define GIVP_ELF_MACHINE_XTENSA         UINT32_C(0x5e)
#define GIVP_PF_QCOM_TYPE_MASK          UINT32_C(0x07000000)
#define GIVP_PF_QCOM_HASH               UINT32_C(0x02000000)
#define GIVP_PF_QCOM_RELOCATABLE        UINT32_C(0x08000000)
#define GIVP_MAX_DMA_PA_LIMIT           (UINT64_C(1) << 40)

/* SM8650 apps_smmu@15000000 (QSMMU-v500) verified Ace 5 live geometry & SID 0x1940. */
#define GIVP_APPS_SMMU_PHYS             UINT64_C(0x15000000)
#define GIVP_APPS_SMMU_BYTES            UINT32_C(0x00100000)
#define GIVP_SMMU_PA_LIMIT              (UINT64_C(1) << 36) /* IDR2.OAS=1 -> 36-bit PA */
#define GIVP_SMMU_IDR0_EXPECTED         UINT32_C(0x4c017e6b)
#define GIVP_SMMU_IDR1_EXPECTED         UINT32_C(0x60000047)
#define GIVP_SMMU_IDR2_EXPECTED         UINT32_C(0x00005111)
#define GIVP_SMMU_NUM_SMR               UINT32_C(107)
#define GIVP_SMMU_NUM_CB                UINT32_C(71)
#define GIVP_SMMU_CB_BASE               UINT32_C(0x80000)
#define GIVP_SMMU_CB_STRIDE             UINT32_C(0x1000)
#define GIVP_SMMU_TABLES_BYTES          UINT32_C(0x4000)
/* Expanded decode LPAE table allocation (64 KiB): L1 (4K) + L2 (4K) + 14x L3 (56K)
 * covering 28 MiB [0x25800000..0x27400000) (l2_idx 300..313). */
#define GIVP_SMMU_DEC_TABLES_BYTES      UINT32_C(0x10000)
#define GIVP_SMMU_HFI_QTBL_IOVA         UINT32_C(0x25800000)
#define GIVP_SMMU_HFI_SFR_IOVA          UINT32_C(0x25820000)
#define GIVP_SMMU_HFI_MMAP_IOVA         UINT32_C(0x25821000)
#define GIVP_HFI_MMAP_BYTES             UINT32_C(4096)
/* Legacy 2 MiB L2 SMMU window [0x25800000..0x25a00000) constants kept intact. */
#define GIVP_SMMU_HFI_DEC_BUF_IOVA      UINT32_C(0x25900000)
#define GIVP_HFI_DEC_BITSTREAM_OFF      UINT32_C(0x00000000)
#define GIVP_HFI_DEC_BITSTREAM_BYTES    UINT32_C(0x00001000)
#define GIVP_HFI_DEC_PERSIST_OFF        UINT32_C(0x00001000)
#define GIVP_HFI_H264_PERSIST_BYTES     UINT32_C(498176)
#define GIVP_HFI_H264_PERSIST_PAGES     UINT32_C(0x0007a000)
#define GIVP_HFI_DEC_BUF_TOTAL_BYTES    (GIVP_HFI_DEC_BITSTREAM_BYTES + GIVP_HFI_H264_PERSIST_PAGES)
#define GIVP_HFI_DEC_BUF_ALLOC_BYTES    UINT32_C(0x0007c000)
/* Full SM8650 Iris v3.3 (num_vpp_pipe=4) 320x240 H.264 IDR -> NV12 IOVA layout.
 * Strictly disjoint from firmware uc_region [0x25800000..0x25900000).
 * Sized for up to 20 COMV/DPB/RAW buffers (covers H.264 Level 2.0 MIN_OUT=18). */
#define GIVP_HFI_NUM_VPP_PIPES_SM8650   UINT32_C(4)
#define GIVP_HFI_DEC_COMV_POOL_COUNT    UINT32_C(20)
#define GIVP_HFI_DEC_DPB_POOL_MAX       UINT32_C(20)
#define GIVP_HFI_DEC_RAW_POOL_MAX       UINT32_C(20)
#define GIVP_HFI_DEC_DEFAULT_MIN_OUT    UINT32_C(4)
#define GIVP_HFI_DEC_SMMU_EXTRA_MAX     UINT32_C(1024)
#define GIVP_SMMU_HFI_DEC_BS_IOVA       UINT32_C(0x25a00000)
#define GIVP_SMMU_HFI_DEC_PERSIST_IOVA  UINT32_C(0x25a01000)
#define GIVP_SMMU_HFI_DEC_NONCOMV_IOVA  UINT32_C(0x25ad0000)
#define GIVP_SMMU_HFI_DEC_NONCOMV_PAGES UINT32_C(0x00088000)
#define GIVP_SMMU_HFI_DEC_LINE_IOVA     UINT32_C(0x25b58000)
#define GIVP_SMMU_HFI_DEC_LINE_PAGES    UINT32_C(0x000a8000)
#define GIVP_SMMU_HFI_DEC_BIN_IOVA      UINT32_C(0x25c00000)
#define GIVP_SMMU_HFI_DEC_BIN_PAGES     UINT32_C(0x00564000)
#define GIVP_SMMU_HFI_DEC_COMV_IOVA     UINT32_C(0x26200000)
#define GIVP_SMMU_HFI_DEC_COMV_PAGES    UINT32_C(0x000d4000)
#define GIVP_SMMU_HFI_DEC_DPB_BASE_IOVA UINT32_C(0x26400000)
#define GIVP_SMMU_HFI_DEC_DPB_STRIDE    UINT32_C(0x00026000)
#define GIVP_SMMU_HFI_DEC_RAW_BASE_IOVA UINT32_C(0x26800000)
#define GIVP_SMMU_HFI_DEC_RAW_STRIDE    UINT32_C(0x00024000)
#define GIVP_SMMU_ASID_BASE             UINT32_C(0x5600)
#define GIVP_SMMU_SMR_VALID_BIT         UINT32_C(0x80000000)
#define GIVP_SMMU_S2CR_FAULT            UINT32_C(0x00020000)
#define GIVP_SMMU_S2CR_TRANS_PRIV       UINT32_C(0x02000000)
#define GIVP_SMMU_CBAR_S1_BYPASS_S2     UINT32_C(0x0001f300)
#define GIVP_SMMU_CBA2R_VA64            UINT32_C(0x00000001)
#define GIVP_SMMU_TCR2_36BIT_AS16       UINT32_C(0x00038011)
#define GIVP_SMMU_TCR2_TBI_MASK         UINT32_C(0x00000060)
#define GIVP_SMMU_TCR_32BIT_4K_COH      UINT32_C(0x00803520)
#define GIVP_SMMU_MAIR0_NC_WB           UINT32_C(0x0000ff44)
#define GIVP_SMMU_SCTLR_ENABLE          UINT32_C(0x00001127)
#define GIVP_SMMU_SCTLR_ASIDPNE_BIT     UINT32_C(0x00001000)
#define GIVP_SMMU_FSR_CLEAR_ALL         UINT32_C(0xffffffff)
#define GIVP_SMMU_FSR_FAULT_MASK        UINT32_C(0xc00001fe)
#define GIVP_SMMU_PTE_TABLE_ATTRS       ((UINT64_C(1) << 63) | UINT64_C(0x3))
#define GIVP_SMMU_PTE_L3_NC_ATTRS       ((UINT64_C(3) << 53) | UINT64_C(0xe63))
#define GIVP_SMMU_PTE_L3_WB_ATTRS       ((UINT64_C(3) << 53) | UINT64_C(0xf67))

/* Fine-grained step markers for live diagnostic tracing. */
#define GIVP_STEP_NONE                  UINT32_C(0)
#define GIVP_STEP_VALIDATE              UINT32_C(1)
#define GIVP_STEP_PAS_PROBE             UINT32_C(2)
#define GIVP_STEP_MDT_ALLOC             UINT32_C(3)
#define GIVP_STEP_INIT_IMAGE            UINT32_C(4)
#define GIVP_STEP_MEM_SETUP             UINT32_C(5)
#define GIVP_STEP_SEG_COPY              UINT32_C(6)
#define GIVP_STEP_AUTH_RESET            UINT32_C(7)
#define GIVP_STEP_HFI_QUEUES            UINT32_C(8)
#define GIVP_STEP_HFI_BOOT              UINT32_C(9)
#define GIVP_STEP_HFI_SYS_INIT          UINT32_C(10)
#define GIVP_STEP_HFI_IMG_VER           UINT32_C(11)
#define GIVP_STEP_HFI_PC_PREP           UINT32_C(12)
#define GIVP_STEP_PAS_SHUTDOWN          UINT32_C(13)
#define GIVP_STEP_CP_PROTECT            UINT32_C(14)
#define GIVP_STEP_HFI_SESS_OPEN         UINT32_C(15)
#define GIVP_STEP_HFI_SESS_PROPS        UINT32_C(16)
#define GIVP_STEP_HFI_SESS_CLOSE        UINT32_C(17)
#define GIVP_STEP_HFI_SESS_START        UINT32_C(18)
#define GIVP_STEP_HFI_SESS_BUF          UINT32_C(19)
#define GIVP_STEP_HFI_SESS_STOP         UINT32_C(20)

/* SMC64 SiP PIL & MP calls (Qualcomm SM8650 TZ). */
#define GIVP_SMC_INFO_AVAIL_FAST        UINT32_C(0xc2000601)
#define GIVP_SMC_INFO_AVAIL_STD         UINT32_C(0x42000601)
#define GIVP_SMC_PAS_BASE               UINT32_C(0x42000200)
#define GIVP_SMC_MP_VIDEO_VAR           UINT32_C(0x42000c08) /* QCOM_SCM_SVC_MP(0xc)|MP_VIDEO_VAR(0x8) */
#define GIVP_SMC_MP_VIDEO_VAR_ID        UINT32_C(0x02000c08) /* OWNER_SIP(2)|SVC_MP(0xc)|CMD(0x8) */
#define GIVP_PAS_CMD_INIT_IMAGE         UINT32_C(1)
#define GIVP_PAS_CMD_MEM_SETUP          UINT32_C(2)
#define GIVP_PAS_CMD_AUTH_AND_RESET     UINT32_C(5)
#define GIVP_PAS_CMD_SHUTDOWN           UINT32_C(6)
#define GIVP_PAS_CMD_IS_SUPPORTED       UINT32_C(7)
#define GIVP_SCM_INFO_INIT_IMAGE        UINT32_C(0x82) /* QCOM_SCM_ARGS(2, VAL, RW) */
#define GIVP_SCM_INFO_MEM_SETUP         UINT32_C(3)
#define GIVP_SCM_INFO_MP_VIDEO_VAR      UINT32_C(4) /* QCOM_SCM_ARGS(4, VAL, VAL, VAL, VAL) */
#define GIVP_SCM_INFO_ONE_VAL           UINT32_C(1)

/* SM8650 Iris v3.3 TZ Content Protection (CP) boundaries (firmware.c / iris_platform_vpu3x.c). */
#define GIVP_CP_START_SM8650            UINT32_C(0x00000000)
#define GIVP_CP_SIZE_SM8650             UINT32_C(0x25800000)
#define GIVP_CP_NONPIXEL_START_SM8650   UINT32_C(0x01000000)
#define GIVP_CP_NONPIXEL_SIZE_SM8650    UINT32_C(0x24800000)

/* SM8650 Iris v3.3 MMIO offsets relative to 0x0aa00000 (msm_vidc_iris33.c). */
#define GIVP_CPU_CS_BASE                UINT32_C(0x0a0000)
#define GIVP_WRAPPER_BASE               UINT32_C(0x0b0000)
#define GIVP_WRAPPER_TZ_BASE            UINT32_C(0x0c0000)
#define GIVP_AON_BASE                   UINT32_C(0x0e0000)

#define GIVP_REG_NOC_QOS_0_30           UINT32_C(0x013030)
#define GIVP_REG_NOC_QOS_0_34           UINT32_C(0x013034)
#define GIVP_REG_NOC_QOS_0_38           UINT32_C(0x013038)
#define GIVP_REG_NOC_QOS_0_40           UINT32_C(0x013040)
#define GIVP_REG_NOC_QOS_0_48           UINT32_C(0x013048)
#define GIVP_REG_NOC_QOS_4_30           UINT32_C(0x013430)
#define GIVP_REG_NOC_QOS_4_34           UINT32_C(0x013434)
#define GIVP_REG_NOC_QOS_4_38           UINT32_C(0x013438)
#define GIVP_REG_NOC_QOS_4_40           UINT32_C(0x013440)
#define GIVP_REG_NOC_QOS_4_48           UINT32_C(0x013448)

#define GIVP_REG_NOC_SBM_FAULTINEN0_LOW UINT32_C(0x017040)
#define GIVP_REG_NOC_ERL_MAINCTL_LOW    UINT32_C(0x01a008)
#define GIVP_REG_NOC_ERL_ERRCLR_LOW     UINT32_C(0x01a018)
#define GIVP_REG_NOC_ERL_ERRLOG0_LOW    UINT32_C(0x01a020)
#define GIVP_REG_NOC_ERL_ERRLOG0_HIGH   UINT32_C(0x01a024)
#define GIVP_REG_NOC_ERL_ERRLOG1_LOW    UINT32_C(0x01a028)
#define GIVP_REG_NOC_ERL_ERRLOG1_HIGH   UINT32_C(0x01a02c)
#define GIVP_REG_NOC_ERL_ERRLOG2_LOW    UINT32_C(0x01a030)
#define GIVP_REG_NOC_ERL_ERRLOG2_HIGH   UINT32_C(0x01a034)
#define GIVP_REG_NOC_ERL_ERRLOG3_LOW    UINT32_C(0x01a038)
#define GIVP_REG_NOC_ERL_ERRLOG3_HIGH   UINT32_C(0x01a03c)

#define GIVP_REG_CPU_CS_A2HSOFTINTCLR   (GIVP_CPU_CS_BASE + UINT32_C(0x01c))
#define GIVP_REG_DEVICE_REGION_ADDR     (GIVP_CPU_CS_BASE + UINT32_C(0x024))
#define GIVP_REG_DEVICE_REGION_SIZE     (GIVP_CPU_CS_BASE + UINT32_C(0x028))
#define GIVP_REG_CTRL_INIT              (GIVP_CPU_CS_BASE + UINT32_C(0x048))
#define GIVP_REG_CTRL_STATUS            (GIVP_CPU_CS_BASE + UINT32_C(0x04c))
#define GIVP_REG_QTBL_INFO              (GIVP_CPU_CS_BASE + UINT32_C(0x050))
#define GIVP_REG_QTBL_ADDR              (GIVP_CPU_CS_BASE + UINT32_C(0x054))
#define GIVP_REG_SCIACMDARG3            (GIVP_CPU_CS_BASE + UINT32_C(0x058))
#define GIVP_REG_SFR_ADDR               (GIVP_CPU_CS_BASE + UINT32_C(0x05c))
#define GIVP_REG_MMAP_ADDR              (GIVP_CPU_CS_BASE + UINT32_C(0x060))
#define GIVP_REG_UC_REGION_ADDR         (GIVP_CPU_CS_BASE + UINT32_C(0x064))
#define GIVP_REG_UC_REGION_SIZE         (GIVP_CPU_CS_BASE + UINT32_C(0x068))
#define GIVP_REG_CPU_CS_PRESET_A013C    (GIVP_CPU_CS_BASE + UINT32_C(0x13c))
#define GIVP_REG_CPU_CS_H2XSOFTINTEN    (GIVP_CPU_CS_BASE + UINT32_C(0x148))
#define GIVP_REG_CPU_IC_SOFTINT         (GIVP_CPU_CS_BASE + UINT32_C(0x150))
#define GIVP_REG_AHB_BRIDGE_SYNC_RESET  (GIVP_CPU_CS_BASE + UINT32_C(0x160))
#define GIVP_REG_CPU_CS_X2RPMH          (GIVP_CPU_CS_BASE + UINT32_C(0x168))

#define GIVP_REG_WRAPPER_HW_VERSION     (GIVP_WRAPPER_BASE + UINT32_C(0x000))
#define GIVP_REG_WRAPPER_INTR_STATUS    (GIVP_WRAPPER_BASE + UINT32_C(0x00c))
#define GIVP_REG_WRAPPER_INTR_MASK      (GIVP_WRAPPER_BASE + UINT32_C(0x010))
#define GIVP_REG_WRAPPER_DBG_LPI_CTRL   (GIVP_WRAPPER_BASE + UINT32_C(0x054))
#define GIVP_REG_WRAPPER_DBG_LPI_STAT   (GIVP_WRAPPER_BASE + UINT32_C(0x058))
#define GIVP_REG_WRAPPER_CPU_LPI_CTRL   (GIVP_WRAPPER_BASE + UINT32_C(0x05c))
#define GIVP_REG_WRAPPER_CPU_LPI_STAT   (GIVP_WRAPPER_BASE + UINT32_C(0x060))
#define GIVP_REG_WRAPPER_CORE_PWR_STAT  (GIVP_WRAPPER_BASE + UINT32_C(0x080))
#define GIVP_REG_WRAPPER_CORE_CLK_CFG   (GIVP_WRAPPER_BASE + UINT32_C(0x088))

#define GIVP_REG_WRAPPER_TZ_CPU_STATUS  (GIVP_WRAPPER_TZ_BASE + UINT32_C(0x010))
#define GIVP_REG_WRAPPER_TZ_AXI_CLK     (GIVP_WRAPPER_TZ_BASE + UINT32_C(0x014))
#define GIVP_REG_WRAPPER_TZ_QNS_RESET   (GIVP_WRAPPER_TZ_BASE + UINT32_C(0x018))

#define GIVP_REG_VCODEC_SS_IDLE_STATUS0 UINT32_C(0x000070)

#define GIVP_REG_AON_MVP_NOC_LPI_CTRL   (GIVP_AON_BASE + UINT32_C(0x000))
#define GIVP_REG_AON_MVP_NOC_LPI_STAT   (GIVP_AON_BASE + UINT32_C(0x004))
#define GIVP_REG_AON_MVP_NOC_SW_RESET   (GIVP_AON_BASE + UINT32_C(0x018))
#define GIVP_REG_AON_MVP_NOC_CLK_CTRL   (GIVP_AON_BASE + UINT32_C(0x020))
#define GIVP_REG_AON_WRAPPER_SPARE      (GIVP_AON_BASE + UINT32_C(0x028))

/* Register bitfields (msm_vidc_iris33.c / iris_vpu_register_defines.h). */
#define GIVP_CTRL_INIT_START            UINT32_C(0x00000001)
#define GIVP_CTRL_STATUS_READY          UINT32_C(0x00000001)
#define GIVP_CTRL_STATUS_ERROR_FATAL    UINT32_C(0x00000002)
#define GIVP_CTRL_STATUS_ERROR_UCREG    UINT32_C(0x00000004)
#define GIVP_CTRL_STATUS_ERROR_FENCE    UINT32_C(0x00000008)
#define GIVP_CTRL_STATUS_ERROR_MASK \
    (GIVP_CTRL_STATUS_ERROR_FATAL | GIVP_CTRL_STATUS_ERROR_UCREG | GIVP_CTRL_STATUS_ERROR_FENCE)
#define GIVP_CTRL_STATUS_PC_READY       UINT32_C(0x00000100)
#define GIVP_CTRL_STATUS_VCODEC_IDLE    UINT32_C(0x40000000)

#define GIVP_QTBL_INFO_DISABLED         UINT32_C(0x00000000)
#define GIVP_QTBL_INFO_ENABLED          UINT32_C(0x00000001)
#define GIVP_H2XSOFTINTEN_ENABLE        UINT32_C(0x00000001)
#define GIVP_SOFTINT_H2A_BIT            UINT32_C(0x00000001)
#define GIVP_A2HSOFTINTCLR_BIT          UINT32_C(0x00000001)
#define GIVP_WRAPPER_INTR_A2HCPU_BIT    UINT32_C(0x00000004)
#define GIVP_WRAPPER_INTR_A2HWD_BIT     UINT32_C(0x00000008)
#define GIVP_TZ_CPU_STATUS_WFI_BIT      UINT32_C(0x00000001)
#define GIVP_X2RPMH_MASK_TENSILICA      UINT32_C(0x00000001)
#define GIVP_X2RPMH_MASK_CORE_PWR_ON    UINT32_C(0x00000002)
#define GIVP_CORE_BRIDGE_SW_RESET       UINT32_C(0x00000001)
#define GIVP_CORE_BRIDGE_HW_RST_DIS     UINT32_C(0x00000002)
#define GIVP_PRESET_A013C_VALUE         UINT32_C(0x00000099)
#define GIVP_WRAPPER_CORE_CLK_CFG_MASK  UINT32_C(0x00000011)
#define GIVP_WRAPPER_CORE_PWR_ON_BIT    UINT32_C(0x00000002)
#define GIVP_VCODEC_IDLE_BIT            UINT32_C(0x00400000)
#define GIVP_CPU_LPI_REQ_PWR_DOWN       UINT32_C(0x00000001)
#define GIVP_CPU_LPI_STATUS_DONE        UINT32_C(0x00000001)
#define GIVP_CTL_AXI_CLK_HALT           UINT32_C(0x00000003)
#define GIVP_QNS_RESET_HIGH             UINT32_C(0x00000001)
#define GIVP_AON_LPI_REQ_PWR_DOWN       UINT32_C(0x00000001)
#define GIVP_AON_LPI_STATUS_DONE        UINT32_C(0x00000001)
#define GIVP_AON_LPI_STATUS_BUSY        UINT32_C(0x00000006)

/* HFIv2 queue and packet constants (iris_hfi_queue.h / iris_hfi_gen2_defines.h). */
#define GIVP_HFI_QTBL_REGION_BYTES      UINT32_C(4096)
#define GIVP_HFI_SFR_BYTES              UINT32_C(4096)
#define GIVP_HFI_QHDR_DEFAULT_TYPE      UINT16_C(0x0101)
#define GIVP_HFI_QUEUE_ACTIVE           UINT32_C(0x00000001)
#define GIVP_HFI_NUM_QUEUES             UINT32_C(3)
#define GIVP_HFI_QID_CMD                UINT32_C(0)
#define GIVP_HFI_QID_MSG                UINT32_C(1)
#define GIVP_HFI_QID_DBG                UINT32_C(2)
#define GIVP_HFI_MIN_QUEUE_BYTES        UINT32_C(4096)
#define GIVP_HFI_MAX_QUEUE_BYTES        UINT32_C(0x00100000)
#define GIVP_HFI_MAX_PKT_BYTES          UINT32_C(1024)

#define GIVP_HFI_VIDEO_ARCH_LX          UINT32_C(0x00000001)
#define GIVP_HFI_CMD_INIT               UINT32_C(0x01000001)
#define GIVP_HFI_CMD_POWER_COLLAPSE     UINT32_C(0x01000002)
/* Verified verbatim from mainline Linux drivers/media/platform/qcom/iris/iris_hfi_gen2_defines.h. */
#define GIVP_HFI_CMD_OPEN               UINT32_C(0x01000003)
#define GIVP_HFI_CMD_CLOSE              UINT32_C(0x01000004)
#define GIVP_HFI_CMD_START              UINT32_C(0x01000005)
#define GIVP_HFI_CMD_STOP               UINT32_C(0x01000006)
#define GIVP_HFI_CMD_DRAIN              UINT32_C(0x01000007)
#define GIVP_HFI_CMD_RESUME             UINT32_C(0x01000008)
#define GIVP_HFI_CMD_BUFFER             UINT32_C(0x01000009)
#define GIVP_HFI_CMD_SUBSCRIBE_MODE     UINT32_C(0x0100000b)
#define GIVP_HFI_CMD_SETTINGS_CHANGE    UINT32_C(0x0100000c)
#define GIVP_HFI_CMD_PAUSE              UINT32_C(0x01000011)
#define GIVP_HFI_PROP_IMAGE_VERSION     UINT32_C(0x03000001)
#define GIVP_HFI_PROP_UBWC_MAX_CHANNELS UINT32_C(0x03000003)
#define GIVP_HFI_PROP_UBWC_MAL_LENGTH   UINT32_C(0x03000004)
#define GIVP_HFI_PROP_UBWC_HBB          UINT32_C(0x03000005)
#define GIVP_HFI_PROP_UBWC_SWZL_LVL1    UINT32_C(0x03000006)
#define GIVP_HFI_PROP_UBWC_SWZL_LVL2    UINT32_C(0x03000007)
#define GIVP_HFI_PROP_UBWC_SWZL_LVL3    UINT32_C(0x03000008)
#define GIVP_HFI_PROP_UBWC_BANK_SPREAD  UINT32_C(0x03000009)
#define GIVP_HFI_PROP_CODEC             UINT32_C(0x03000100)
#define GIVP_HFI_PROP_COLOR_FORMAT      UINT32_C(0x03000101)
#define GIVP_HFI_PROP_BITSTREAM_RES     UINT32_C(0x03000103)
#define GIVP_HFI_PROP_LINEAR_STRIDE_SL  UINT32_C(0x03000104)
#define GIVP_HFI_PROP_CROP_OFFSETS      UINT32_C(0x03000105)
#define GIVP_HFI_PROP_PROFILE           UINT32_C(0x03000107)
#define GIVP_HFI_PROP_LEVEL             UINT32_C(0x03000108)
#define GIVP_HFI_PROP_STAGE             UINT32_C(0x0300010a)
#define GIVP_HFI_PROP_PIPE              UINT32_C(0x0300010b)
#define GIVP_HFI_PROP_FRAME_RATE        UINT32_C(0x0300010c)
#define GIVP_HFI_PROP_LUMA_CHROMA_BD    UINT32_C(0x0300010f)
#define GIVP_HFI_PROP_CODED_FRAMES      UINT32_C(0x03000120)
#define GIVP_HFI_PROP_CABAC_SESSION     UINT32_C(0x03000121)
#define GIVP_HFI_PROP_BUF_HOST_MAX_CNT  UINT32_C(0x03000123)
#define GIVP_HFI_PROP_BUF_FW_MIN_OUT    UINT32_C(0x03000124)
#define GIVP_HFI_PROP_PIC_ORDER_CNT     UINT32_C(0x03000128)
#define GIVP_HFI_PROP_SIG_COLOR_INFO    UINT32_C(0x03000155)
#define GIVP_HFI_PROP_PICTURE_TYPE      UINT32_C(0x03000162)
#define GIVP_HFI_PROP_DEC_DEFAULT_HDR   UINT32_C(0x03000168)
#define GIVP_HFI_PROP_DEC_RAP_START     UINT32_C(0x03000169)
#define GIVP_HFI_PROP_NO_OUTPUT         UINT32_C(0x0300016a)
#define GIVP_HFI_PROP_OPB_ENABLE        UINT32_C(0x03000184)
#define GIVP_HFI_PROP_COMV_BUF_COUNT    UINT32_C(0x03000193)

/* Upstream iris_platform_common.h / iris_hfi_gen2.c SM8650 decoder defaults. */
#define GIVP_HFI_BIT_DEPTH_8            UINT32_C(0x00080008) /* (8 << 16) | 8 */
#define GIVP_HFI_FRAME_MBS_ONLY_FLAG    UINT32_C(0x00000001)
#define GIVP_HFI_STAGE_1                UINT32_C(1)
#define GIVP_HFI_STAGE_2                UINT32_C(2)
#define GIVP_HFI_DEFAULT_HOST_MAX_CNT   UINT32_C(64)
#define GIVP_HFI_H264_PROFILE_HIGH      UINT32_C(4)  /* V4L2_MPEG_VIDEO_H264_PROFILE_HIGH */
#define GIVP_HFI_H264_LEVEL_6_1         UINT32_C(18) /* V4L2_MPEG_VIDEO_H264_LEVEL_6_1 */
#define GIVP_HFI_COLOR_INFO_UNSPEC      UINT32_C(0x14000003) /* matrix=3(RES) | vidfmt=5<<26 */

#define GIVP_HFI_SESSION_ERROR_BEGIN    UINT32_C(0x04000000)
#define GIVP_HFI_ERR_UNKNOWN_SESSION    UINT32_C(0x04000001)
#define GIVP_HFI_ERR_MAX_SESSIONS       UINT32_C(0x04000002)
#define GIVP_HFI_ERR_FATAL              UINT32_C(0x04000003)
#define GIVP_HFI_ERR_INVALID_STATE      UINT32_C(0x04000004)
#define GIVP_HFI_ERR_INSUFF_RESOURCES   UINT32_C(0x04000005)
#define GIVP_HFI_ERR_BUFFER_NOT_SET     UINT32_C(0x04000006)
#define GIVP_HFI_ERR_STREAM_UNSUPPORTED UINT32_C(0x04000008)
#define GIVP_HFI_SESSION_ERROR_END      UINT32_C(0x04ffffff)
#define GIVP_HFI_SYSTEM_ERROR_BEGIN     UINT32_C(0x05000000)
#define GIVP_HFI_SYS_ERROR_WD_TIMEOUT   UINT32_C(0x05000001)
#define GIVP_HFI_SYSTEM_ERROR_END       UINT32_C(0x05ffffff)
#define GIVP_HFI_INFO_BEGIN             UINT32_C(0x06000000)
#define GIVP_HFI_INFO_UNSUPPORTED       UINT32_C(0x06000001)
#define GIVP_HFI_INFO_DATA_CORRUPT      UINT32_C(0x06000002)
#define GIVP_HFI_INFO_BUF_OVERFLOW      UINT32_C(0x06000004)
#define GIVP_HFI_INFO_DRAIN_LAST        UINT32_C(0x06000006)
#define GIVP_HFI_INFO_PSC_LAST          UINT32_C(0x06000007)
#define GIVP_HFI_INFO_END               UINT32_C(0x06ffffff)

/* HFIv2 Gen2 subscribe modes (iris_hfi_gen2_defines.h). */
#define GIVP_HFI_MODE_PORT_SETTINGS_CHG UINT32_C(0x00000001)
#define GIVP_HFI_MODE_PROPERTY          UINT32_C(0x00000002)

/* HFIv2 Gen2 buffer types and flags (iris_hfi_gen2_defines.h). */
#define GIVP_HFI_BUF_BITSTREAM          UINT32_C(0x00000001)
#define GIVP_HFI_BUF_RAW                UINT32_C(0x00000002)
#define GIVP_HFI_BUF_METADATA           UINT32_C(0x00000003)
#define GIVP_HFI_BUF_SUBCACHE           UINT32_C(0x00000004)
#define GIVP_HFI_BUF_PARTIAL_DATA       UINT32_C(0x00000005)
#define GIVP_HFI_BUF_DPB                UINT32_C(0x00000006)
#define GIVP_HFI_BUF_BIN                UINT32_C(0x00000007)
#define GIVP_HFI_BUF_LINE               UINT32_C(0x00000008)
#define GIVP_HFI_BUF_ARP                UINT32_C(0x00000009)
#define GIVP_HFI_BUF_COMV               UINT32_C(0x0000000a)
#define GIVP_HFI_BUF_NON_COMV           UINT32_C(0x0000000b)
#define GIVP_HFI_BUF_PERSIST            UINT32_C(0x0000000c)
#define GIVP_HFI_BUF_VPSS               UINT32_C(0x0000000d)
#define GIVP_HFI_BUF_HOST_FLAG_RELEASE  UINT32_C(0x00000001)
#define GIVP_HFI_BUF_HOST_FLAG_READONLY UINT32_C(0x00000010)
#define GIVP_HFI_BUF_HOST_FLAG_CONFIG   UINT32_C(0x00000100)
#define GIVP_HFI_BUF_HOST_FLAG_CB_NSEC  UINT32_C(0x00000200)
#define GIVP_HFI_BUF_FW_FLAG_REL_DONE   UINT32_C(0x00000001)
#define GIVP_HFI_BUF_FW_FLAG_READONLY   UINT32_C(0x00000010)
#define GIVP_HFI_BUF_FW_FLAG_LAST       UINT32_C(0x10000000)
#define GIVP_HFI_BUF_FW_FLAG_PSC_LAST   UINT32_C(0x20000000)

#define GIVP_HFI_PORT_NONE              UINT32_C(0x00000000)
#define GIVP_HFI_PORT_BITSTREAM         UINT32_C(0x00000001)
#define GIVP_HFI_PORT_RAW               UINT32_C(0x00000002)
#define GIVP_HFI_PAYLOAD_NONE           UINT32_C(0x00000000)
#define GIVP_HFI_PAYLOAD_U32            UINT32_C(0x00000001)
#define GIVP_HFI_PAYLOAD_STRUCTURE      UINT32_C(0x00000005)
#define GIVP_HFI_PAYLOAD_STRING         UINT32_C(0x00000007)
#define GIVP_HFI_PAYLOAD_U32_ENUM       UINT32_C(0x00000009)
#define GIVP_HFI_PAYLOAD_32_PACKED      UINT32_C(0x0000000a)
#define GIVP_HFI_PAYLOAD_U32_ARRAY      UINT32_C(0x0000000b)
#define GIVP_HFI_PAYLOAD_64_PACKED      UINT32_C(0x0000000d)
#define GIVP_HFI_COLOR_FMT_OPAQUE       UINT32_C(0)
#define GIVP_HFI_COLOR_FMT_NV12         UINT32_C(1)
#define GIVP_HFI_COLOR_FMT_NV12_UBWC    UINT32_C(2)
#define GIVP_HFI_COLOR_FMT_P010         UINT32_C(3)
#define GIVP_HFI_COLOR_FMT_TP10_UBWC    UINT32_C(4)
#define GIVP_HFI_CODEC_DECODE_AVC       UINT32_C(1)
#define GIVP_HFI_CODEC_ENCODE_AVC       UINT32_C(2)
#define GIVP_HFI_CODEC_DECODE_HEVC      UINT32_C(3)
#define GIVP_HFI_CODEC_ENCODE_HEVC      UINT32_C(4)
#define GIVP_HFI_CODEC_DECODE_VP9       UINT32_C(5)
#define GIVP_HFI_CODEC_DECODE_AV1       UINT32_C(7)
#define GIVP_HFI_HOST_FLAGS_NONE        UINT32_C(0x00000000)
#define GIVP_HFI_HOST_FLAGS_INTR        UINT32_C(0x00000001)
#define GIVP_HFI_HOST_FLAGS_RESPONSE    UINT32_C(0x00000002)
#define GIVP_HFI_HOST_FLAGS_NON_DISCARD UINT32_C(0x00000004)
#define GIVP_HFI_HOST_FLAGS_GET_PROP    UINT32_C(0x00000008)
#define GIVP_HFI_FW_FLAGS_SUCCESS       UINT32_C(0x00000001)
#define GIVP_HFI_FW_FLAGS_INFO          UINT32_C(0x00000002)
#define GIVP_HFI_FW_FLAGS_SESS_ERROR    UINT32_C(0x00000004)
#define GIVP_HFI_FW_FLAGS_SYS_ERROR     UINT32_C(0x00000008)
#define GIVP_FW_VERSION_STR_MAX         UINT32_C(128)

/* Verified stock Ace 5 (PKG110) GVFWPK1 digest pin (zero vendor bytes). */
#define GIVP_STOCK_PACK_BYTES           UINT32_C(1331200)
static const uint8_t givp_stock_pack_sha256[32] = {
    0xfau, 0x56u, 0x23u, 0x06u, 0x1eu, 0x4au, 0x73u, 0x94u,
    0xf9u, 0xdbu, 0xf7u, 0xabu, 0xd9u, 0x33u, 0x47u, 0x55u,
    0x4fu, 0x18u, 0x2au, 0x8bu, 0x64u, 0x4du, 0x22u, 0x68u,
    0x9bu, 0x0cu, 0x14u, 0xbbu, 0x9au, 0xb7u, 0x82u, 0xfau
};

/* SM8650 UBWC 4.0 HBB16 defaults (drivers/soc/qcom/ubwc_config.c). */
#define GIVP_SM8650_UBWC_MAX_CHANNELS   UINT32_C(8)
#define GIVP_SM8650_UBWC_MAL_LENGTH     UINT32_C(32)
#define GIVP_SM8650_UBWC_HBB            UINT32_C(16)
#define GIVP_SM8650_UBWC_SWZL_LVL1      UINT32_C(0)
#define GIVP_SM8650_UBWC_SWZL_LVL2      UINT32_C(1)
#define GIVP_SM8650_UBWC_SWZL_LVL3      UINT32_C(1)
#define GIVP_SM8650_UBWC_BANK_SPREAD    UINT32_C(1)

#define GIVP_DEFAULT_BOOT_POLLS         UINT32_C(1000)
#define GIVP_DEFAULT_HFI_POLLS          UINT32_C(200)
#define GIVP_DEFAULT_PC_POLLS           UINT32_C(20)
#define GIVP_DEFAULT_SESS_POLLS         UINT32_C(400)
#define GIVP_DEFAULT_DEC_POLLS          UINT32_C(600)
#define GIVP_HFI_DEC_LOG_PKT_MAX        UINT32_C(24)
#define GIVP_DEFAULT_SESS_ID            UINT32_C(0x00000001)
#define GIVP_DEFAULT_SESS_WIDTH         UINT32_C(320)
#define GIVP_DEFAULT_SESS_HEIGHT        UINT32_C(240)
#define GIVP_HFI_SESS_MSG_CAP           UINT32_C(512)
#define GIVP_POLL_DELAY_US              UINT32_C(50)
#define GIVP_PC_POLL_DELAY_US           UINT32_C(250)

/* Result codes. */
enum givp_result {
    GIVP_OK                  = 0,
    GIVP_ERR_ARG             = 1,
    GIVP_ERR_PACK            = 2,
    GIVP_ERR_SHA256          = 3,
    GIVP_ERR_PIN             = 4,
    GIVP_ERR_OVERLAP         = 5,
    GIVP_ERR_PREREQ          = 6,
    GIVP_ERR_METADATA        = 7,
    GIVP_ERR_SCM_TRANSPORT   = 8,
    GIVP_ERR_SCM_UNSUPPORTED = 9,
    GIVP_ERR_SCM_SECURE      = 10,
    GIVP_ERR_WC_COPY         = 11,
    GIVP_ERR_CACHE_CLEAN     = 12,
    GIVP_ERR_HFI_QUEUE       = 13,
    GIVP_ERR_HFI_BOOT_FATAL  = 14,
    GIVP_ERR_HFI_BOOT_TMO    = 15,
    GIVP_ERR_HFI_SYS_INIT    = 16,
    GIVP_ERR_HFI_PC_PREP     = 17,
    GIVP_ERR_QUARANTINED     = 18,
    GIVP_ERR_STATE           = 19,
    GIVP_ERR_HFI_SESS_OPEN   = 20,
    GIVP_ERR_HFI_SESS_PROPS  = 21,
    GIVP_ERR_HFI_SESS_CLOSE  = 22,
    GIVP_ERR_HFI_SESS_FW_ERR = 23,
    GIVP_ERR_HFI_SESS_TMO    = 24,
    GIVP_ERR_HFI_SESS_START  = 25,
    GIVP_ERR_HFI_SESS_BUF    = 26,
    GIVP_ERR_HFI_SESS_STOP   = 27
};

/* Lifecycle phases. */
enum givp_phase {
    GIVP_PHASE_IDLE         = 0,
    GIVP_PHASE_VALIDATED    = 1,
    GIVP_PHASE_PAS_PROBED   = 2,
    GIVP_PHASE_MDT_LOADED   = 3,
    GIVP_PHASE_MEM_SETUP    = 4,
    GIVP_PHASE_SEG_LOADED   = 5,
    GIVP_PHASE_AUTH_RESET   = 6,
    GIVP_PHASE_HFI_BOOTED   = 7,
    GIVP_PHASE_SYS_READY    = 8,
    GIVP_PHASE_PC_READY     = 9,
    GIVP_PHASE_SHUTDOWN     = 10,
    GIVP_PHASE_FAILED       = 11
};

/* ==========================================================================
 * 2. Data Structures (Explicitly Padded for -Wpadded Cleanliness)
 * ========================================================================== */

struct givp_phys_region {
    uint64_t base;
    uint64_t bytes;
    const char *name;
};

struct givp_mem_policy {
    uint64_t xnu_ram_base;
    uint64_t xnu_ram_bytes;
    uint64_t extra_excl_base;
    uint64_t extra_excl_bytes;
};

struct givp_segment {
    uint32_t phdr_index;
    uint32_t dest_offset;
    uint32_t mem_bytes;
    uint32_t file_bytes;
    uint32_t data_offset;
    uint32_t elf_paddr;
    uint32_t elf_flags;
    uint32_t reserved;
};

struct givp_pack_plan {
    const uint8_t *pack;
    uint64_t carveout_phys;
    uint32_t pack_bytes;
    uint32_t carveout_bytes;
    uint32_t elf_machine;
    uint32_t elf_entry;
    uint32_t elf_min_pa;
    uint32_t load_bytes;
    uint32_t raw_span_bytes;
    uint32_t mdt_offset;
    uint32_t mdt_bytes;
    uint32_t seg_count;
    uint32_t phdr_count;
    uint32_t mbn_bytes;
    uint8_t mbn_sha256[32];
    uint8_t payload_sha256[32];
    uint8_t header_sha256[32];
    struct givp_segment segments[GIVP_MAX_SEGMENTS];
};

/* Wire-exact HFIv2 queue header (56 bytes, 4-byte aligned, zero padding). */
struct givp_hfi_queue_header {
    uint32_t status;
    uint32_t start_addr;
    uint16_t queue_type;
    uint16_t header_type;
    uint32_t q_size;
    uint32_t pkt_size;
    uint32_t pkt_drop_cnt;
    uint32_t rx_wm;
    uint32_t tx_wm;
    uint32_t rx_req;
    uint32_t tx_req;
    uint32_t rx_irq_status;
    uint32_t tx_irq_status;
    uint32_t read_idx;
    uint32_t write_idx;
};

/* Wire-exact HFIv2 queue table header (456 bytes, 8-byte aligned, zero padding). */
struct givp_hfi_queue_table_header {
    uint32_t version;
    uint32_t size;
    uint32_t qhdr0_offset;
    uint32_t qhdr_size;
    uint32_t num_q;
    uint32_t num_active_q;
    uint64_t device_addr;
    char name[256];
    struct givp_hfi_queue_header q_hdr[GIVP_HFI_NUM_QUEUES];
};

/* Wire-exact HFIv2 message envelope (32 bytes) and packet header (32 bytes). */
struct givp_hfi_header {
    uint32_t size;
    uint32_t session_id;
    uint32_t header_id;
    uint32_t reserved[4];
    uint32_t num_packets;
};

struct givp_hfi_packet_hdr {
    uint32_t size;
    uint32_t type;
    uint32_t flags;
    uint32_t payload_info;
    uint32_t port;
    uint32_t packet_id;
    uint32_t reserved[2];
};

struct givp_hfi_ring {
    uint8_t *qtbl_va;       /* 4 KiB QTBL header + 3 * queue_bytes slab */
    uint8_t *sfr_va;        /* 4 KiB SFR diagnostic page (optional) */
    uint8_t *mmap_va;       /* 4 KiB HFI_MMAP_ADDR v1 table page (optional) */
    uint64_t qtbl_phys;     /* Physical address of QTBL slab for disjoint check */
    uint64_t sfr_phys;      /* Physical address of SFR page (0 if omitted) */
    uint64_t mmap_phys;     /* Physical address of MMAP page (0 if omitted) */
    uint32_t qtbl_iova;     /* 32-bit SMMU non_secure_cb IOVA of QTBL slab */
    uint32_t sfr_iova;      /* 32-bit SMMU IOVA of SFR page (0 if omitted) */
    uint32_t mmap_iova;     /* Optional Iris33 mmap buffer IOVA */
    uint32_t dev_reg_iova;  /* Optional Iris33 device region IOVA */
    uint32_t dev_reg_size;  /* Optional Iris33 device region size */
    uint32_t queue_bytes;   /* Per-queue ring bytes (4 KiB multiple, >= 4096) */
    uint32_t uc_region_size;/* 1 MiB-aligned UC_REGION_SIZE */
    uint32_t next_header_id;
    uint32_t next_packet_id;
    uint32_t initialized;
};

struct givp_ubwc_cfg {
    uint32_t max_channels;
    uint32_t mal_length;
    uint32_t hbb;
    uint32_t swzl_lvl1;
    uint32_t swzl_lvl2;
    uint32_t swzl_lvl3;
    uint32_t bank_spreading;
    uint32_t enable;
};

/* Optional callback for freestanding single-line diagnostic breadcrumbs. */
typedef void (*givp_log_fn)(void *cookie, const char *line);

/* Explicitly padded session probe config (32 bytes, 4-byte aligned). */
struct givp_hfi_session_cfg {
    uint32_t session_id;
    uint32_t codec;
    uint32_t width;
    uint32_t height;
    uint32_t color_format;
    uint32_t set_props;
    uint32_t open_polls;
    uint32_t close_polls;
};

/* Parsed HFIv2 Gen2 session response packet metadata (40 bytes). */
struct givp_hfi_pkt_rx_info {
    uint32_t hdr_session_id;
    uint32_t pkt_size;
    uint32_t pkt_type;
    uint32_t pkt_flags;
    uint32_t pkt_id;
    uint32_t fw_err_code;
    uint32_t matched_ack;
    uint32_t is_sess_err;
    uint32_t is_sys_err;
    uint32_t reserved0;
};

/* Wire-exact HFIv2 Gen2 buffer descriptor (64 bytes, iris_hfi_gen2_packet.h). */
struct givp_hfi_buffer {
    uint32_t type;
    uint32_t index;
    uint64_t base_address;
    uint32_t addr_offset;
    uint32_t buffer_size;
    uint32_t data_offset;
    uint32_t data_size;
    uint64_t timestamp;
    uint32_t flags;
    uint32_t reserved[5];
};

/* Explicitly padded decode probe config (160 bytes, 8-byte aligned). */
struct givp_hfi_decode_cfg {
    uint64_t input_iova;
    uint64_t persist_iova;
    uint64_t bin_iova;
    uint64_t comv_iova;
    uint64_t non_comv_iova;
    uint64_t line_iova;
    uint64_t dpb_base_iova;
    uint64_t raw_base_iova;
    uint32_t session_id;
    uint32_t width;
    uint32_t height;
    uint32_t color_format;
    uint32_t input_buf_bytes;
    uint32_t input_data_bytes;
    uint32_t persist_bytes;
    uint32_t bin_bytes;
    uint32_t comv_bytes;
    uint32_t comv_count;
    uint32_t non_comv_bytes;
    uint32_t line_bytes;
    uint32_t dpb_stride_bytes;
    uint32_t dpb_pool_count;
    uint32_t raw_stride_bytes;
    uint32_t raw_pool_count;
    uint32_t open_polls;
    uint32_t start_polls;
    uint32_t dec_polls;
    uint32_t output_polls;
    uint32_t stop_polls;
    uint32_t close_polls;
    uint32_t codec;          /* 0 -> GIVP_HFI_CODEC_DECODE_AVC; or GIVP_HFI_CODEC_DECODE_HEVC */
    uint32_t _pad_codec;
};

/* Decode probe telemetry & SFR capture (384 bytes, 4-byte aligned). */
struct givp_hfi_decode_result {
    uint32_t session_id;
    uint32_t fw_session_id;
    uint32_t open_rc;
    uint32_t props_rc;
    uint32_t persist_rc;
    uint32_t bin_rc;
    uint32_t comv_rc;
    uint32_t non_comv_rc;
    uint32_t line_rc;
    uint32_t sub_psc_rc;
    uint32_t sub_prop_rc;
    uint32_t start_rc;
    uint32_t buf_rc;
    uint32_t out_cfg_rc;
    uint32_t out_sub_psc_rc;
    uint32_t out_sub_prop_rc;
    uint32_t out_start_rc;
    uint32_t dpb_rc;
    uint32_t raw_rc;
    uint32_t out_stop_rc;
    uint32_t stop_rc;
    uint32_t close_rc;
    uint32_t pc_rc;
    uint32_t shutdown_rc;
    uint32_t fw_err_code;
    uint32_t resp_n;
    uint32_t seq_chg;
    uint32_t buf_done;
    uint32_t in_buf_done;
    uint32_t out_buf_done;
    uint32_t out_buf_done_idx;
    uint32_t out_buf_done_bytes;
    uint32_t out_buf_done_flags;
    uint32_t info_n;
    uint32_t psc_res;
    uint32_t psc_crop[2];
    uint32_t psc_bit_depth;
    uint32_t psc_coded_frames;
    uint32_t psc_min_out;
    uint32_t psc_poc;
    uint32_t psc_profile;
    uint32_t psc_level;
    uint32_t psc_color_info;
    uint32_t psc_last;
    uint32_t drain_last;
    uint32_t drained;
    uint32_t open_acked;
    uint32_t start_acked;
    uint32_t out_started;
    uint32_t out_stop_acked;
    uint32_t stop_acked;
    uint32_t close_acked;
    uint32_t sfr_captured;
    uint32_t teardown_ran;
    uint32_t last_pkt_type;
    uint32_t last_pkt_flags;
    uint32_t nv12_crc32;
    uint32_t nv12_fnv1a;
    uint32_t nv12_nonzero;
    uint32_t y_min;
    uint32_t y_max;
    uint32_t y_avg;
    uint8_t y_samples[8];
    char sfr_msg[GIVP_FW_VERSION_STR_MAX];
};

/* Session lifecycle probe telemetry & SFR capture (208 bytes). */
struct givp_hfi_session_result {
    uint32_t session_id;
    uint32_t fw_session_id;
    uint32_t open_rc;
    uint32_t props_rc;
    uint32_t close_rc;
    uint32_t pc_rc;
    uint32_t shutdown_rc;
    uint32_t fw_err_code;
    uint32_t fw_flags;
    uint32_t last_pkt_type;
    uint32_t last_pkt_size;
    uint32_t open_polls;
    uint32_t close_polls;
    uint32_t open_acked;
    uint32_t close_acked;
    uint32_t sfr_captured;
    uint32_t props_sent;
    uint32_t teardown_ran;
    uint32_t reserved0;
    uint32_t reserved1;
    char sfr_msg[GIVP_FW_VERSION_STR_MAX];
};

struct givp_ops {
    void *cookie;
    /* Authoritative prerequisite check (clocks/GDSCs/ownership). Return 1 iff OK. */
    int (*authorize)(void *cookie, uint32_t op_tag);
    /* Optional power/clock prepare & release (may be NULL if caller manages). */
    int (*prepare_hw)(void *cookie);
    void (*release_hw)(void *cookie);
    /* SMC64 transport call (same contract as giulia_scm.h ggs_ops::call). */
    int (*scm_call)(void *cookie, struct ggs_regs *regs);
    /* Bounded microsecond sleep/delay. Return 0 on success. */
    int (*delay_us)(void *cookie, uint32_t usec);
    /* Page-isolated physically contiguous DMA allocation for compact MDT blob. */
    int (*mdt_alloc)(void *cookie, const uint8_t *mdt, size_t mdt_bytes, uint64_t *out_pa);
    void (*mdt_free)(void *cookie);
    /* Bounded <= 2 MiB chunk write to video_region@9bb00000 WC mapping.
     * src == NULL means zero `bytes` (BSS). Return 0 on success. */
    int (*wc_write_chunk)(void *cookie, uint64_t phys_addr, const uint8_t *src, size_t bytes);
    /* Clean D-cache (`dc cvac` + `dsb sy`) for written physical/DMA range. */
    int (*cache_clean)(void *cookie, uint64_t phys_addr, const void *va, size_t bytes);
    /* Gunyah-safe single-register 32-bit MMIO access relative to 0x0aa00000. */
    uint32_t (*mmio_read32)(void *cookie, uint32_t reg_offset);
    void (*mmio_write32)(void *cookie, uint32_t reg_offset, uint32_t value);
};

struct givp_state {
    struct ggs_state scm;
    uint64_t mdt_pa;
    uint64_t copied_bytes;
    uint64_t zeroed_bytes;
    uint64_t last_secure_result;
    uint64_t fail_scm_x[4];
    uint64_t cp_scm_x[4];
    uint32_t phase;
    uint32_t result;
    uint32_t pas_supported;
    uint32_t pas_probed;
    uint32_t hw_prepared;
    uint32_t mdt_allocated;
    uint32_t mem_setup_done;
    uint32_t auth_attempted;
    uint32_t pas_auth_ok;
    uint32_t vpu_running;
    uint32_t quarantined;
    uint32_t rollback_attempted;
    uint32_t rollback_ok;
    uint32_t copy_chunks;
    uint32_t max_chunk_bytes;
    uint32_t cache_clean_calls;
    uint32_t wrapper_hw_version;
    uint32_t tz_cpu_status;
    uint32_t ctrl_status;
    uint32_t hfi_ready;
    uint32_t hfi_sys_init_ack;
    uint32_t hfi_image_ver_ok;
    uint32_t hfi_pc_ready;
    uint32_t last_hfi_fw_flags;
    uint32_t last_hfi_pkt_type;
    uint32_t overlap_region_idx;
    int32_t backend_rc;
    uint32_t pas_step;
    uint32_t cp_avail;
    uint32_t cp_probed;
    uint32_t cp_protect_ok;
    uint32_t cp_protect_rc;
    uint32_t ctrl_before_init;
    uint32_t uc_addr_rb;
    uint32_t uc_size_rb;
    uint32_t ctrl_init_rb;
    uint32_t ctrl_init_pre;
    uint32_t ctrl_init_t0;
    uint32_t ctrl_init_changes;
    uint32_t ctrl_status_changes;
    uint32_t ctrl_init_samples[4]; /* t >= 50 ms, 200 ms, 500 ms, 1000 ms */
    uint32_t boot_polls;
    uint32_t boot_elapsed_us;
    char fw_image_version[GIVP_FW_VERSION_STR_MAX];
};

/* ==========================================================================
 * 3. AArch64 Gunyah EL2 Safe MMIO (ESR.ISV=1) & `dc cvac` Helpers
 * ========================================================================== */

#if !defined(GIVP_HOST_TEST) && defined(__aarch64__)
static inline uint32_t givp_aarch64_mmio_read32(uintptr_t mmio_base, uint32_t offset)
{
    uint32_t val;
    uintptr_t addr;

    addr = mmio_base + (uintptr_t)offset;
    __asm__ volatile(
        "ldr %w0, [%1]\n"
        "dsb ld\n"
        : "=r"(val)
        : "r"(addr)
        : "memory");
    return val;
}

static inline void givp_aarch64_mmio_write32(uintptr_t mmio_base, uint32_t offset, uint32_t val)
{
    uintptr_t addr;

    addr = mmio_base + (uintptr_t)offset;
    __asm__ volatile(
        "dsb st\n"
        "str %w0, [%1]\n"
        "dsb sy\n"
        :
        : "r"(val), "r"(addr)
        : "memory");
}

static inline void givp_aarch64_cache_clean_va(const void *va, size_t bytes)
{
    uint64_t ctr;
    uintptr_t line_bytes;
    uintptr_t cur;
    uintptr_t end;

    if (!va || bytes == 0u) {
        return;
    }
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    line_bytes = (uintptr_t)4u << ((ctr >> 16u) & UINT64_C(0xf));
    if (line_bytes < 16u || line_bytes > 256u) {
        line_bytes = 64u;
    }
    cur = ((uintptr_t)va) & ~(line_bytes - 1u);
    end = (uintptr_t)va + bytes;
    __asm__ volatile("dsb ish" ::: "memory");
    while (cur < end) {
        __asm__ volatile("dc cvac, %0" :: "r"(cur) : "memory");
        cur += line_bytes;
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

static inline void givp_aarch64_cache_inval_va(const void *va, size_t bytes)
{
    uint64_t ctr;
    uintptr_t line_bytes;
    uintptr_t cur;
    uintptr_t end;

    if (!va || bytes == 0u) {
        return;
    }
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    line_bytes = (uintptr_t)4u << ((ctr >> 16u) & UINT64_C(0xf));
    if (line_bytes < 16u || line_bytes > 256u) {
        line_bytes = 64u;
    }
    cur = ((uintptr_t)va) & ~(line_bytes - 1u);
    end = (uintptr_t)va + bytes;
    __asm__ volatile("dsb ish" ::: "memory");
    while (cur < end) {
        __asm__ volatile("dc civac, %0" :: "r"(cur) : "memory");
        cur += line_bytes;
    }
    __asm__ volatile("dsb sy" ::: "memory");
}
#endif

/* ==========================================================================
 * 4. Freestanding Primitives, Little-Endian Readers & Two-Slice SHA-256
 * ========================================================================== */

static inline uint16_t givp_rd16(const uint8_t *p)
{
    return (uint16_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8u));
}

static inline uint32_t givp_rd32(const uint8_t *p)
{
    return (uint32_t)p[0]
        | ((uint32_t)p[1] << 8u)
        | ((uint32_t)p[2] << 16u)
        | ((uint32_t)p[3] << 24u);
}

static inline uint64_t givp_rd64(const uint8_t *p)
{
    return (uint64_t)givp_rd32(p) | ((uint64_t)givp_rd32(p + 4) << 32u);
}

static inline void givp_wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8u) & 0xffu);
}

static inline void givp_wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8u) & 0xffu);
    p[2] = (uint8_t)((v >> 16u) & 0xffu);
    p[3] = (uint8_t)((v >> 24u) & 0xffu);
}

static inline void givp_wr64(uint8_t *p, uint64_t v)
{
    givp_wr32(p, (uint32_t)(v & UINT64_C(0xffffffff)));
    givp_wr32(p + 4, (uint32_t)(v >> 32u));
}

static inline void givp_memzero(void *dst, size_t n)
{
    uint8_t *p;
    size_t i;

    p = (uint8_t *)dst;
    for (i = 0u; i < n; ++i) {
        p[i] = 0u;
    }
}

static inline void givp_memcpy(void *dst, const void *src, size_t n)
{
    uint8_t *d;
    const uint8_t *s;
    size_t i;

    d = (uint8_t *)dst;
    s = (const uint8_t *)src;
    for (i = 0u; i < n; ++i) {
        d[i] = s[i];
    }
}

/* Device-nGnRnE (kIOMapInhibitCache) / WriteCombine (Normal-NC) safe DMA
 * accessors: volatile scalar ops prevent Clang from lowering loops to
 * bzero/DC ZVA or unaligned NEON stp q instructions (SM8650 ESR=0x96000061). */
static inline void givp_dma_store64(volatile uint64_t *slot, uint64_t val)
{
#if defined(__aarch64__) && !defined(GIVP_HOST_TEST)
    __asm__ volatile("str %0, [%1]" :: "r"(val), "r"(slot) : "memory");
#else
    *slot = val;
#endif
}

static inline void givp_dma_store8(volatile uint8_t *slot, uint8_t val)
{
#if defined(__aarch64__) && !defined(GIVP_HOST_TEST)
    __asm__ volatile("strb %w0, [%1]" :: "r"((uint32_t)val), "r"(slot) : "memory");
#else
    *slot = val;
#endif
}

static inline uint8_t givp_dma_load8(const volatile uint8_t *slot)
{
#if defined(__aarch64__) && !defined(GIVP_HOST_TEST)
    uint32_t v;
    __asm__ volatile("ldrb %w0, [%1]" : "=r"(v) : "r"(slot) : "memory");
    return (uint8_t)v;
#else
    return *slot;
#endif
}

static inline uint32_t givp_dma_rd32(const uint8_t *p)
{
    const volatile uint8_t *vp = (const volatile uint8_t *)p;
    return (uint32_t)givp_dma_load8(vp)
        | ((uint32_t)givp_dma_load8(vp + 1) << 8u)
        | ((uint32_t)givp_dma_load8(vp + 2) << 16u)
        | ((uint32_t)givp_dma_load8(vp + 3) << 24u);
}

static inline void givp_dma_wr16(uint8_t *p, uint16_t v)
{
    volatile uint8_t *vp = (volatile uint8_t *)p;
    givp_dma_store8(vp, (uint8_t)(v & 0xffu));
    givp_dma_store8(vp + 1, (uint8_t)((v >> 8u) & 0xffu));
}

static inline void givp_dma_wr32(uint8_t *p, uint32_t v)
{
    volatile uint8_t *vp = (volatile uint8_t *)p;
    givp_dma_store8(vp, (uint8_t)(v & 0xffu));
    givp_dma_store8(vp + 1, (uint8_t)((v >> 8u) & 0xffu));
    givp_dma_store8(vp + 2, (uint8_t)((v >> 16u) & 0xffu));
    givp_dma_store8(vp + 3, (uint8_t)((v >> 24u) & 0xffu));
}

static inline void givp_dma_wr64(uint8_t *p, uint64_t v)
{
    givp_dma_wr32(p, (uint32_t)(v & UINT64_C(0xffffffff)));
    givp_dma_wr32(p + 4, (uint32_t)(v >> 32u));
}

static inline void givp_dma_memzero(void *dst, size_t n)
{
    volatile uint8_t *p = (volatile uint8_t *)dst;
    size_t i = 0u;

    while (i < n && (((uintptr_t)(p + i) & 7u) != 0u)) {
        givp_dma_store8(p + i, 0u);
        ++i;
    }
    while (n - i >= 8u) {
        givp_dma_store64((volatile uint64_t *)(uintptr_t)(p + i), UINT64_C(0));
        i += 8u;
    }
    while (i < n) {
        givp_dma_store8(p + i, 0u);
        ++i;
    }
}

static inline void givp_dma_memcpy_to(void *dst, const void *src, size_t n)
{
    volatile uint8_t *d = (volatile uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    size_t i;

    for (i = 0u; i < n; ++i) {
        givp_dma_store8(d + i, s[i]);
    }
}

static inline void givp_dma_memcpy_from(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const volatile uint8_t *s = (const volatile uint8_t *)src;
    size_t i;

    for (i = 0u; i < n; ++i) {
        d[i] = givp_dma_load8(s + i);
    }
}

static inline int givp_is_all_zero(const uint8_t *p, size_t n)
{
    size_t i;

    for (i = 0u; i < n; ++i) {
        if (p[i] != 0u) {
            return 0;
        }
    }
    return 1;
}

static inline int givp_range_valid(size_t total, uint32_t offset, uint32_t len)
{
    return (size_t)offset <= total && (size_t)len <= total - (size_t)offset;
}

static inline uint64_t givp_align_up_u64(uint64_t val, uint64_t align)
{
    return (val + (align - 1u)) & ~(align - 1u);
}

static inline uint32_t givp_align_up_u32(uint32_t val, uint32_t align)
{
    return (val + (align - 1u)) & ~(align - 1u);
}

static inline int givp_ranges_overlap(uint64_t a_base, uint64_t a_len,
                                      uint64_t b_base, uint64_t b_len)
{
    uint64_t a_end;
    uint64_t b_end;

    if (a_len == 0u || b_len == 0u) {
        return 0;
    }
    if (a_base > UINT64_MAX - a_len || b_base > UINT64_MAX - b_len) {
        return 1;
    }
    a_end = a_base + a_len;
    b_end = b_base + b_len;
    return (a_base < b_end && b_base < a_end) ? 1 : 0;
}

/* Streaming SHA-256 over two non-adjacent slices using giulia_sha256.h's gwh_block.
 * Uses < 128 bytes of stack so kernel callers never allocate a 4 KiB scratch buffer. */
static inline void givp_sha256_two_slices(const uint8_t *a, size_t a_len,
                                          const uint8_t *b, size_t b_len,
                                          uint8_t out[32])
{
    uint32_t st[8];
    uint8_t blk[64];
    size_t pos;
    size_t i;
    uint64_t bits;

    st[0] = UINT32_C(0x6a09e667);
    st[1] = UINT32_C(0xbb67ae85);
    st[2] = UINT32_C(0x3c6ef372);
    st[3] = UINT32_C(0xa54ff53a);
    st[4] = UINT32_C(0x510e527f);
    st[5] = UINT32_C(0x9b05688c);
    st[6] = UINT32_C(0x1f83d9ab);
    st[7] = UINT32_C(0x5be0cd19);
    pos = 0u;

    for (i = 0u; i < a_len; ++i) {
        blk[pos++] = a[i];
        if (pos == 64u) {
            gwh_block(st, blk);
            pos = 0u;
        }
    }
    for (i = 0u; i < b_len; ++i) {
        blk[pos++] = b[i];
        if (pos == 64u) {
            gwh_block(st, blk);
            pos = 0u;
        }
    }

    blk[pos++] = 0x80u;
    if (pos > 56u) {
        while (pos < 64u) {
            blk[pos++] = 0u;
        }
        gwh_block(st, blk);
        pos = 0u;
    }
    while (pos < 56u) {
        blk[pos++] = 0u;
    }

    bits = ((uint64_t)a_len + (uint64_t)b_len) * UINT64_C(8);
    for (i = 0u; i < 8u; ++i) {
        blk[63u - i] = (uint8_t)((bits >> (8u * i)) & UINT64_C(0xff));
    }
    gwh_block(st, blk);

    for (i = 0u; i < 32u; ++i) {
        out[i] = (uint8_t)((st[i / 4u] >> (24u - 8u * (i % 4u))) & UINT32_C(0xff));
    }
}

/* ==========================================================================
 * 5. Ace 5 SM8650 Reserved-Memory Disjointness Verification (`runtime.dts`)
 * ========================================================================== */

#define GIVP_HW_EXCL_COUNT UINT32_C(11)

static inline const struct givp_phys_region *givp_hw_exclusions(uint32_t *out_count)
{
    static const struct givp_phys_region k_excl[GIVP_HW_EXCL_COUNT] = {
        { UINT64_C(0x80000000), UINT64_C(0x00e00000), "gunyah-hyp" },
        { UINT64_C(0x80e00000), UINT64_C(0x00400000), "cpusys-vm" },
        { UINT64_C(0x81d00000), UINT64_C(0x00200000), "smem" },
        { UINT64_C(0x8bc00000), UINT64_C(0x0f400000), "mpss" },
        { UINT64_C(0x9b000000), UINT64_C(0x00080000), "mpss-dtb" },
        { UINT64_C(0x9b09a000), UINT64_C(0x00002000), "gpu-zap" },
        { UINT64_C(0x9b300000), UINT64_C(0x00800000), "camera-icp" },
        { UINT64_C(0x9c300000), UINT64_C(0x00700000), "cvp-eva" },
        { UINT64_C(0x9ca00000), UINT64_C(0x01400000), "cdsp" },
        { UINT64_C(0x9de80000), UINT64_C(0x05300000), "adsp-dtb-ram" },
        { UINT64_C(0xd5100000), UINT64_C(0x02b00000), "display-splash" }
    };

    if (out_count) {
        *out_count = GIVP_HW_EXCL_COUNT;
    }
    return k_excl;
}

/* Verify [base, base + bytes) does not overlap any SM8650 reserved hardware region,
 * optionally also rejecting overlap with video_region and caller XNU RAM. */
static inline int givp_check_phys_disjoint(uint64_t base, uint64_t bytes,
                                           int check_xnu_ram,
                                           int check_video_carveout,
                                           const struct givp_mem_policy *policy,
                                           uint32_t *out_conflict_idx)
{
    const struct givp_phys_region *excl;
    uint32_t count;
    uint32_t i;

    if (bytes == 0u || base > UINT64_MAX - bytes) {
        if (out_conflict_idx) {
            *out_conflict_idx = UINT32_C(0xffffffff);
        }
        return GIVP_ERR_OVERLAP;
    }

    excl = givp_hw_exclusions(&count);
    for (i = 0u; i < count; ++i) {
        if (givp_ranges_overlap(base, bytes, excl[i].base, excl[i].bytes)) {
            if (out_conflict_idx) {
                *out_conflict_idx = i;
            }
            return GIVP_ERR_OVERLAP;
        }
    }

    if (check_video_carveout
        && givp_ranges_overlap(base, bytes, GIVP_CARVEOUT_PHYS, (uint64_t)GIVP_CARVEOUT_BYTES)) {
        if (out_conflict_idx) {
            *out_conflict_idx = UINT32_C(100);
        }
        return GIVP_ERR_OVERLAP;
    }

    if (policy) {
        if (check_xnu_ram && policy->xnu_ram_bytes > 0u
            && givp_ranges_overlap(base, bytes, policy->xnu_ram_base, policy->xnu_ram_bytes)) {
            if (out_conflict_idx) {
                *out_conflict_idx = UINT32_C(101);
            }
            return GIVP_ERR_OVERLAP;
        }
        if (policy->extra_excl_bytes > 0u
            && givp_ranges_overlap(base, bytes, policy->extra_excl_base, policy->extra_excl_bytes)) {
            if (out_conflict_idx) {
                *out_conflict_idx = UINT32_C(102);
            }
            return GIVP_ERR_OVERLAP;
        }
    }

    if (out_conflict_idx) {
        *out_conflict_idx = 0u;
    }
    return GIVP_OK;
}

/* ==========================================================================
 * 6. GVFWPK1 Pack Parser & Cryptographic / ELF32 Cross-Validator
 * ========================================================================== */

static inline int givp_validate_pack(const void *data, size_t bytes,
                                     const uint8_t expected_pack_sha256[32],
                                     const struct givp_mem_policy *policy,
                                     struct givp_pack_plan *plan,
                                     uint32_t *out_overlap_idx)
{
    static const uint8_t k_magic[8] = { 'G', 'V', 'F', 'W', 'P', 'K', '1', 0u };
    const uint8_t *p;
    const uint8_t *mdt;
    uint8_t digest[32];
    uint32_t total_bytes;
    uint32_t version;
    uint32_t flags;
    uint32_t pas_id;
    uint32_t seg_table_off;
    uint32_t seg_tail_off;
    uint32_t elf_hdr_bytes;
    uint32_t hash_count;
    uint32_t nonempty_loads;
    uint32_t cursor;
    uint32_t max_end;
    uint32_t i;
    uint32_t k;
    int rc;

    if (!data || !plan) {
        return GIVP_ERR_ARG;
    }
    givp_memzero(plan, sizeof(*plan));

    if (bytes < (size_t)GIVP_PACK_HEADER_BYTES
        || bytes > (size_t)GIVP_MAX_PACK_BYTES
        || (bytes % (size_t)GIVP_PAGE_BYTES) != 0u) {
        return GIVP_ERR_PACK;
    }

    p = (const uint8_t *)data;
    for (i = 0u; i < 8u; ++i) {
        if (p[i] != k_magic[i]) {
            return GIVP_ERR_PACK;
        }
    }

    total_bytes          = givp_rd32(p + 8);
    version              = givp_rd32(p + 12);
    flags                = givp_rd32(p + 16);
    pas_id               = givp_rd32(p + 20);
    plan->carveout_phys  = givp_rd64(p + 24);
    plan->carveout_bytes = givp_rd32(p + 32);
    plan->elf_machine    = givp_rd32(p + 36);
    plan->elf_entry      = givp_rd32(p + 40);
    plan->elf_min_pa     = givp_rd32(p + 44);
    plan->load_bytes     = givp_rd32(p + 48);
    plan->raw_span_bytes = givp_rd32(p + 52);
    plan->mdt_offset     = givp_rd32(p + 56);
    plan->mdt_bytes      = givp_rd32(p + 60);
    seg_table_off        = givp_rd32(p + 64);
    plan->seg_count      = givp_rd32(p + 68);
    plan->phdr_count     = givp_rd32(p + 72);
    plan->mbn_bytes      = givp_rd32(p + 76);

    if ((size_t)total_bytes != bytes
        || version != GIVP_PACK_FORMAT_VERSION
        || flags != GIVP_PACK_FLAG_RELOCATABLE
        || pas_id != GIVP_PAS_ID_IRIS_VPU
        || plan->carveout_phys != GIVP_CARVEOUT_PHYS
        || plan->carveout_bytes != GIVP_CARVEOUT_BYTES
        || plan->elf_machine != GIVP_ELF_MACHINE_XTENSA
        || seg_table_off != GIVP_PACK_SEG_TABLE_OFF
        || plan->seg_count == 0u || plan->seg_count > GIVP_MAX_SEGMENTS
        || plan->phdr_count < 3u || plan->phdr_count > GIVP_MAX_PHDRS
        || plan->mdt_offset != GIVP_PACK_HEADER_BYTES
        || plan->mdt_bytes < 52u
        || !givp_range_valid(bytes, plan->mdt_offset, plan->mdt_bytes)) {
        return GIVP_ERR_PACK;
    }

    if (!givp_is_all_zero(p + 176, 16u)) {
        return GIVP_ERR_PACK;
    }
    seg_tail_off = seg_table_off + plan->seg_count * GIVP_PACK_SEG_RECORD_BYTES;
    if (seg_tail_off > GIVP_PACK_HEADER_BYTES
        || !givp_is_all_zero(p + seg_tail_off, (size_t)(GIVP_PACK_HEADER_BYTES - seg_tail_off))) {
        return GIVP_ERR_PACK;
    }

    /* Check carveout disjointness against Ace 5 reserved regions + XNU RAM. */
    rc = givp_check_phys_disjoint(plan->carveout_phys, (uint64_t)plan->carveout_bytes,
                                  1, 0, policy, out_overlap_idx);
    if (rc != GIVP_OK) {
        return rc;
    }

    givp_memcpy(plan->mbn_sha256, p + 80, 32u);
    givp_memcpy(plan->payload_sha256, p + 112, 32u);
    givp_memcpy(plan->header_sha256, p + 144, 32u);

    /* Verify embedded header_sha256 and payload_sha256. */
    givp_sha256_two_slices(p, 144u, p + 176, (size_t)(GIVP_PACK_HEADER_BYTES - 176u), digest);
    if (!gwh_equal(digest, plan->header_sha256)) {
        return GIVP_ERR_SHA256;
    }
    gwh_sha256(p + GIVP_PACK_HEADER_BYTES, bytes - (size_t)GIVP_PACK_HEADER_BYTES, digest);
    if (!gwh_equal(digest, plan->payload_sha256)) {
        return GIVP_ERR_SHA256;
    }

    /* Optional compiled pack digest pin. */
    if (expected_pack_sha256) {
        gwh_sha256(p, bytes, digest);
        if (!gwh_equal(digest, expected_pack_sha256)) {
            return GIVP_ERR_PIN;
        }
    }

    /* Verify MDT padding and cross-check ELF32 header & program headers. */
    cursor = givp_align_up_u32(plan->mdt_offset + plan->mdt_bytes, GIVP_PAGE_BYTES);
    if ((size_t)cursor > bytes
        || !givp_is_all_zero(p + plan->mdt_offset + plan->mdt_bytes,
                             (size_t)(cursor - plan->mdt_offset - plan->mdt_bytes))) {
        return GIVP_ERR_PACK;
    }

    mdt = p + plan->mdt_offset;
    if (givp_rd32(mdt) != UINT32_C(0x464c457f)
        || mdt[4] != 1u || mdt[5] != 1u || mdt[6] != 1u
        || givp_rd16(mdt + 16) != 2u
        || givp_rd16(mdt + 18) != (uint16_t)GIVP_ELF_MACHINE_XTENSA
        || givp_rd32(mdt + 20) != 1u
        || givp_rd32(mdt + 24) != plan->elf_entry
        || givp_rd32(mdt + 28) != 52u
        || givp_rd16(mdt + 40) != 52u
        || givp_rd16(mdt + 42) != 32u
        || givp_rd16(mdt + 44) != (uint16_t)plan->phdr_count) {
        return GIVP_ERR_PACK;
    }

    elf_hdr_bytes = 52u + plan->phdr_count * 32u;
    if (elf_hdr_bytes > plan->mdt_bytes) {
        return GIVP_ERR_PACK;
    }
    /* PH[0] describes the ELF header + phdr table itself. */
    if (givp_rd32(mdt + 52) != 0u
        || givp_rd32(mdt + 56) != 0u
        || givp_rd32(mdt + 68) != elf_hdr_bytes
        || givp_rd32(mdt + 72) != 0u) {
        return GIVP_ERR_PACK;
    }

    if ((plan->elf_min_pa & (GIVP_PAGE_BYTES - 1u)) != 0u) {
        return GIVP_ERR_PACK;
    }

    hash_count = 0u;
    nonempty_loads = 0u;
    max_end = 0u;

    for (i = 1u; i < plan->phdr_count; ++i) {
        const uint8_t *ph;
        uint32_t p_type;
        uint32_t p_paddr;
        uint32_t p_filesz;
        uint32_t p_memsz;
        uint32_t p_flags;
        uint32_t p_align;

        ph       = mdt + 52u + i * 32u;
        p_type   = givp_rd32(ph);
        p_paddr  = givp_rd32(ph + 12);
        p_filesz = givp_rd32(ph + 16);
        p_memsz  = givp_rd32(ph + 20);
        p_flags  = givp_rd32(ph + 24);
        p_align  = givp_rd32(ph + 28);

        if ((p_flags & GIVP_PF_QCOM_TYPE_MASK) == GIVP_PF_QCOM_HASH) {
            if (p_type != 0u || p_filesz == 0u || p_filesz != p_memsz
                || elf_hdr_bytes + p_filesz != plan->mdt_bytes) {
                return GIVP_ERR_PACK;
            }
            ++hash_count;
            continue;
        }

        if (p_type != 1u
            || (p_flags & GIVP_PF_QCOM_RELOCATABLE) == 0u
            || p_filesz > p_memsz
            || (p_align != 0u && (p_align & (p_align - 1u)) != 0u)) {
            return GIVP_ERR_PACK;
        }

        /* Stock Ace 5 vpu33_4v.mbn includes zero-sized PT_LOAD markers (e.g. PH[10,12,14,16,18]). */
        if (p_memsz == 0u) {
            continue;
        }

        if (nonempty_loads >= plan->seg_count || p_paddr < plan->elf_min_pa) {
            return GIVP_ERR_PACK;
        }

        {
            const uint8_t *sr;
            struct givp_segment *seg;
            uint32_t dest_off;
            uint32_t dest_end;

            sr = p + seg_table_off + nonempty_loads * GIVP_PACK_SEG_RECORD_BYTES;
            seg = &plan->segments[nonempty_loads];
            seg->phdr_index  = givp_rd32(sr);
            seg->dest_offset = givp_rd32(sr + 4);
            seg->mem_bytes   = givp_rd32(sr + 8);
            seg->file_bytes  = givp_rd32(sr + 12);
            seg->data_offset = givp_rd32(sr + 16);
            seg->elf_paddr   = givp_rd32(sr + 20);
            seg->elf_flags   = givp_rd32(sr + 24);
            seg->reserved    = givp_rd32(sr + 28);

            dest_off = p_paddr - plan->elf_min_pa;
            if (seg->phdr_index != i
                || seg->dest_offset != dest_off
                || seg->mem_bytes != p_memsz
                || seg->file_bytes != p_filesz
                || seg->elf_paddr != p_paddr
                || seg->elf_flags != p_flags
                || seg->reserved != 0u
                || dest_off > plan->carveout_bytes
                || p_memsz > plan->carveout_bytes - dest_off) {
                return GIVP_ERR_PACK;
            }

            dest_end = dest_off + p_memsz;
            for (k = 0u; k < nonempty_loads; ++k) {
                if (givp_ranges_overlap((uint64_t)dest_off, (uint64_t)p_memsz,
                                        (uint64_t)plan->segments[k].dest_offset,
                                        (uint64_t)plan->segments[k].mem_bytes)) {
                    return GIVP_ERR_PACK;
                }
            }
            if (dest_end > max_end) {
                max_end = dest_end;
            }

            if (p_filesz > 0u) {
                uint32_t next_cur;

                if (seg->data_offset != cursor
                    || !givp_range_valid(bytes, seg->data_offset, p_filesz)) {
                    return GIVP_ERR_PACK;
                }
                next_cur = givp_align_up_u32(cursor + p_filesz, GIVP_PAGE_BYTES);
                if ((size_t)next_cur > bytes
                    || !givp_is_all_zero(p + cursor + p_filesz,
                                         (size_t)(next_cur - cursor - p_filesz))) {
                    return GIVP_ERR_PACK;
                }
                cursor = next_cur;
            } else if (seg->data_offset != 0u) {
                return GIVP_ERR_PACK;
            }
        }
        ++nonempty_loads;
    }

    if (hash_count != 1u
        || nonempty_loads != plan->seg_count
        || (size_t)cursor != bytes
        || max_end != plan->raw_span_bytes
        || givp_align_up_u32(max_end, GIVP_PAGE_BYTES) != plan->load_bytes
        || plan->load_bytes == 0u
        || plan->load_bytes > plan->carveout_bytes
        || plan->elf_entry < plan->elf_min_pa
        || (plan->elf_entry - plan->elf_min_pa) >= max_end) {
        return GIVP_ERR_PACK;
    }

    plan->pack = p;
    plan->pack_bytes = total_bytes;
    return GIVP_OK;
}

/* ==========================================================================
 * 7. SCM64 PAS 9 Transport & Cold-Boot Engine with Clean Rollback
 * ========================================================================== */

static inline int givp_scm_delay_ms_adapter(void *cookie, unsigned ms)
{
    const struct givp_ops *ops;

    ops = (const struct givp_ops *)cookie;
    if (!ops || !ops->delay_us) {
        return -1;
    }
    return ops->delay_us(ops->cookie, (uint32_t)ms * UINT32_C(1000));
}

static inline int givp_scm_call_adapter(void *cookie, struct ggs_regs *regs)
{
    const struct givp_ops *ops;

    ops = (const struct givp_ops *)cookie;
    if (!ops || !ops->scm_call) {
        return -1;
    }
    return ops->scm_call(ops->cookie, regs);
}

static inline int givp_scm_exchange4(const struct givp_ops *ops, struct givp_state *st,
                                     uint32_t fn, uint32_t info,
                                     uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3)
{
    struct ggs_ops transport;
    struct ggs_regs frame;
    int rc;

    givp_memzero(&transport, sizeof(transport));
    transport.cookie   = (void *)(uintptr_t)ops;
    transport.call     = givp_scm_call_adapter;
    transport.delay_ms = givp_scm_delay_ms_adapter;

    givp_memzero(&frame, sizeof(frame));
    frame.x[0] = (uint64_t)fn;
    frame.x[1] = (uint64_t)info;
    frame.x[2] = a0;
    frame.x[3] = a1;
    frame.x[4] = a2;
    frame.x[5] = a3;

    rc = ggs_exchange_frame(&transport, &st->scm, &frame);
    st->last_secure_result = st->scm.last_output.x[1];
    if (rc != GGS_OK) {
        st->backend_rc = (int32_t)rc;
        return GIVP_ERR_SCM_TRANSPORT;
    }
    return GIVP_OK;
}

static inline int givp_scm_exchange(const struct givp_ops *ops, struct givp_state *st,
                                    uint32_t fn, uint32_t info,
                                    uint64_t a0, uint64_t a1, uint64_t a2)
{
    return givp_scm_exchange4(ops, st, fn, info, a0, a1, a2, 0u);
}

/* Strictly read-only availability probe for QCOM_SCM_MP_VIDEO_VAR (0x02000c08). */
static inline int givp_scm_probe_video_var(const struct givp_ops *ops,
                                           struct givp_state *st)
{
    int rc;

    if (!ops || !ops->scm_call || !ops->delay_us || !st) {
        return GIVP_ERR_ARG;
    }
    if (st->quarantined || st->scm.quarantined) {
        return GIVP_ERR_QUARANTINED;
    }
    if (st->cp_probed) {
        return st->cp_avail ? GIVP_OK : GIVP_ERR_SCM_UNSUPPORTED;
    }
    rc = givp_scm_exchange(ops, st, GIVP_SMC_INFO_AVAIL_STD,
                           GIVP_SCM_INFO_ONE_VAL,
                           (uint64_t)GIVP_SMC_MP_VIDEO_VAR_ID, 0u, 0u);
    if (rc != GIVP_OK) {
        return rc;
    }
    st->cp_probed = 1u;
    st->cp_avail = (st->last_secure_result != 0u) ? 1u : 0u;
    return st->cp_avail ? GIVP_OK : GIVP_ERR_SCM_UNSUPPORTED;
}

/* Program SM8650 TrustZone VPU Content Protection (CP) boundaries via
 * QCOM_SCM_MP_VIDEO_VAR (0x42000c08, 4 VAL args in x2..x5). Probes availability
 * via INFO_IS_CALL_AVAIL first; never invokes 0x42000c08 if unavailable. */
static inline int givp_scm_mem_protect_video_var(const struct givp_ops *ops,
                                                 struct givp_state *st,
                                                 uint32_t cp_start,
                                                 uint32_t cp_size,
                                                 uint32_t cp_nonpixel_start,
                                                 uint32_t cp_nonpixel_size)
{
    int rc;

    if (!ops || !ops->scm_call || !ops->delay_us || !st) {
        return GIVP_ERR_ARG;
    }
    if (st->quarantined || st->scm.quarantined) {
        return GIVP_ERR_QUARANTINED;
    }
    st->pas_step = GIVP_STEP_CP_PROTECT;
    rc = givp_scm_probe_video_var(ops, st);
    if (rc != GIVP_OK) {
        st->cp_protect_ok = 0u;
        st->cp_protect_rc = (uint32_t)rc;
        return rc;
    }
    rc = givp_scm_exchange4(ops, st,
                            GIVP_SMC_MP_VIDEO_VAR,
                            GIVP_SCM_INFO_MP_VIDEO_VAR,
                            (uint64_t)cp_start,
                            (uint64_t)cp_size,
                            (uint64_t)cp_nonpixel_start,
                            (uint64_t)cp_nonpixel_size);
    st->cp_scm_x[0] = st->scm.last_output.x[0];
    st->cp_scm_x[1] = st->scm.last_output.x[1];
    st->cp_scm_x[2] = st->scm.last_output.x[2];
    st->cp_scm_x[3] = st->scm.last_output.x[3];
    if (rc != GIVP_OK) {
        st->cp_protect_ok = 0u;
        st->cp_protect_rc = (uint32_t)rc;
        return rc;
    }
    if (st->last_secure_result != 0u) {
        st->cp_protect_ok = 0u;
        st->cp_protect_rc = GIVP_ERR_SCM_SECURE;
        return GIVP_ERR_SCM_SECURE;
    }
    st->cp_protect_ok = 1u;
    st->cp_protect_rc = GIVP_OK;
    return GIVP_OK;
}

/* Pre-shutdown Iris v3.3 register snapshot captured immediately after HFI boot. */
struct givp_boot_diag {
    uint32_t ctrl_status;
    uint32_t ctrl_init_rb;
    uint32_t tz_cpu_status;
    uint32_t wrapper_intr_status;
    uint32_t wrapper_core_pwr_stat;
    uint32_t wrapper_core_clk_cfg;
    uint32_t sciacmdarg3_rb;
    uint32_t qtbl_info_rb;
    uint32_t qtbl_addr_rb;
    uint32_t sfr_addr_rb;
    uint32_t mmap_addr_rb;
    uint32_t preset_a013c_rb;
    uint32_t uc_addr_rb;
    uint32_t uc_size_rb;
    uint32_t h2xsoftinten_rb;
    uint32_t x2rpmh_rb;
    uint32_t aon_lpi_stat;
    uint32_t vcodec_idle0;
    uint32_t noc_erl_mainctl;
    uint32_t noc_sbm_faultinen0;
    uint32_t noc_errlog0_lo;
    uint32_t noc_errlog0_hi;
    uint32_t noc_errlog1_lo;
    uint32_t noc_errlog1_hi;
    uint32_t noc_errlog2_lo;
    uint32_t noc_errlog2_hi;
    uint32_t noc_errlog3_lo;
    uint32_t noc_errlog3_hi;
};

/* Apply SM8650 Iris v3.3 controller/NoC preset registers from OnePlusOSS
 * pineapple_reg_preset_table (msm_vidc_pineapple.c:2747-2760). Call AFTER
 * MVS0 + MVS0C are powered on and BEFORE PAS_AUTH_AND_RESET / HFI boot. */
static inline void givp_iris33_apply_presets(const struct givp_ops *ops)
{
    uint32_t clk_cfg;

    if (!ops || !ops->mmio_write32) {
        return;
    }
    if (ops->mmio_read32) {
        clk_cfg = ops->mmio_read32(ops->cookie, GIVP_REG_WRAPPER_CORE_CLK_CFG);
        if (clk_cfg != UINT32_C(0xffffffff)) {
            ops->mmio_write32(ops->cookie, GIVP_REG_WRAPPER_CORE_CLK_CFG,
                              clk_cfg & ~GIVP_WRAPPER_CORE_CLK_CFG_MASK);
        }
    } else {
        ops->mmio_write32(ops->cookie, GIVP_REG_WRAPPER_CORE_CLK_CFG, UINT32_C(0));
    }
    ops->mmio_write32(ops->cookie, GIVP_REG_NOC_QOS_0_30, UINT32_C(0x33332222));
    ops->mmio_write32(ops->cookie, GIVP_REG_NOC_QOS_0_34, UINT32_C(0x44444444));
    ops->mmio_write32(ops->cookie, GIVP_REG_NOC_QOS_0_38, UINT32_C(0x00001022));
    ops->mmio_write32(ops->cookie, GIVP_REG_NOC_QOS_0_40, UINT32_C(0x00000000));
    ops->mmio_write32(ops->cookie, GIVP_REG_NOC_QOS_0_48, UINT32_C(0x0000ffff));
    ops->mmio_write32(ops->cookie, GIVP_REG_NOC_QOS_4_30, UINT32_C(0x33332222));
    ops->mmio_write32(ops->cookie, GIVP_REG_NOC_QOS_4_34, UINT32_C(0x44444444));
    ops->mmio_write32(ops->cookie, GIVP_REG_NOC_QOS_4_38, UINT32_C(0x00001022));
    ops->mmio_write32(ops->cookie, GIVP_REG_NOC_QOS_4_40, UINT32_C(0x00000000));
    ops->mmio_write32(ops->cookie, GIVP_REG_NOC_QOS_4_48, UINT32_C(0x0000ffff));
    ops->mmio_write32(ops->cookie, GIVP_REG_CPU_CS_PRESET_A013C, GIVP_PRESET_A013C_VALUE);
}

/* Capture Iris v3.3 register state immediately after HFI boot attempt (before teardown). */
static inline void givp_hfi_capture_boot_diag(const struct givp_ops *ops,
                                              struct givp_boot_diag *diag)
{
    if (!diag) {
        return;
    }
    givp_memzero(diag, sizeof(*diag));
    if (!ops || !ops->mmio_read32) {
        return;
    }
    diag->ctrl_status           = ops->mmio_read32(ops->cookie, GIVP_REG_CTRL_STATUS);
    diag->ctrl_init_rb          = ops->mmio_read32(ops->cookie, GIVP_REG_CTRL_INIT);
    diag->tz_cpu_status         = ops->mmio_read32(ops->cookie, GIVP_REG_WRAPPER_TZ_CPU_STATUS);
    diag->wrapper_intr_status   = ops->mmio_read32(ops->cookie, GIVP_REG_WRAPPER_INTR_STATUS);
    diag->wrapper_core_pwr_stat = ops->mmio_read32(ops->cookie, GIVP_REG_WRAPPER_CORE_PWR_STAT);
    diag->wrapper_core_clk_cfg  = ops->mmio_read32(ops->cookie, GIVP_REG_WRAPPER_CORE_CLK_CFG);
    diag->sciacmdarg3_rb        = ops->mmio_read32(ops->cookie, GIVP_REG_SCIACMDARG3);
    diag->qtbl_info_rb          = ops->mmio_read32(ops->cookie, GIVP_REG_QTBL_INFO);
    diag->qtbl_addr_rb          = ops->mmio_read32(ops->cookie, GIVP_REG_QTBL_ADDR);
    diag->sfr_addr_rb           = ops->mmio_read32(ops->cookie, GIVP_REG_SFR_ADDR);
    diag->mmap_addr_rb          = ops->mmio_read32(ops->cookie, GIVP_REG_MMAP_ADDR);
    diag->preset_a013c_rb       = ops->mmio_read32(ops->cookie, GIVP_REG_CPU_CS_PRESET_A013C);
    diag->uc_addr_rb            = ops->mmio_read32(ops->cookie, GIVP_REG_UC_REGION_ADDR);
    diag->uc_size_rb            = ops->mmio_read32(ops->cookie, GIVP_REG_UC_REGION_SIZE);
    diag->h2xsoftinten_rb       = ops->mmio_read32(ops->cookie, GIVP_REG_CPU_CS_H2XSOFTINTEN);
    diag->x2rpmh_rb             = ops->mmio_read32(ops->cookie, GIVP_REG_CPU_CS_X2RPMH);
    diag->aon_lpi_stat          = ops->mmio_read32(ops->cookie, GIVP_REG_AON_MVP_NOC_LPI_STAT);
    diag->vcodec_idle0          = ops->mmio_read32(ops->cookie, GIVP_REG_VCODEC_SS_IDLE_STATUS0);
    diag->noc_erl_mainctl       = ops->mmio_read32(ops->cookie, GIVP_REG_NOC_ERL_MAINCTL_LOW);
    diag->noc_sbm_faultinen0    = ops->mmio_read32(ops->cookie, GIVP_REG_NOC_SBM_FAULTINEN0_LOW);
    diag->noc_errlog0_lo        = ops->mmio_read32(ops->cookie, GIVP_REG_NOC_ERL_ERRLOG0_LOW);
    diag->noc_errlog0_hi        = ops->mmio_read32(ops->cookie, GIVP_REG_NOC_ERL_ERRLOG0_HIGH);
    diag->noc_errlog1_lo        = ops->mmio_read32(ops->cookie, GIVP_REG_NOC_ERL_ERRLOG1_LOW);
    diag->noc_errlog1_hi        = ops->mmio_read32(ops->cookie, GIVP_REG_NOC_ERL_ERRLOG1_HIGH);
    diag->noc_errlog2_lo        = ops->mmio_read32(ops->cookie, GIVP_REG_NOC_ERL_ERRLOG2_LOW);
    diag->noc_errlog2_hi        = ops->mmio_read32(ops->cookie, GIVP_REG_NOC_ERL_ERRLOG2_HIGH);
    diag->noc_errlog3_lo        = ops->mmio_read32(ops->cookie, GIVP_REG_NOC_ERL_ERRLOG3_LOW);
    diag->noc_errlog3_hi        = ops->mmio_read32(ops->cookie, GIVP_REG_NOC_ERL_ERRLOG3_HIGH);
}

/* Pulse SM8650 CPU_CS_AHB_BRIDGE_SYNC_RESET (0x0a0160: 3 -> 2 -> 0) during
 * MVS0 hardware power-off, matching mainline iris_vpu33_power_off_hardware. */
static inline void givp_iris33_pulse_ahb_bridge(const struct givp_ops *ops)
{
    if (!ops || !ops->mmio_write32) {
        return;
    }
    ops->mmio_write32(ops->cookie, GIVP_REG_AHB_BRIDGE_SYNC_RESET,
                      GIVP_CORE_BRIDGE_SW_RESET | GIVP_CORE_BRIDGE_HW_RST_DIS);
    ops->mmio_write32(ops->cookie, GIVP_REG_AHB_BRIDGE_SYNC_RESET,
                      GIVP_CORE_BRIDGE_HW_RST_DIS);
    ops->mmio_write32(ops->cookie, GIVP_REG_AHB_BRIDGE_SYNC_RESET, UINT32_C(0));
}

/* SM8650 HPG 6.1.1 Iris v3.3 MNoC LPI quiesce & AHB2AHB bridge sync reset
 * (verbatim mainline iris_vpu3x.c:iris_vpu33_power_off_hardware & OnePlus
 * msm_vidc_iris33.c:__power_off_iris33_hardware). MUST run AFTER PAS_SHUTDOWN(9)
 * and BEFORE disabling video_cc_mvs0_clk / collapsing video_cc_mvs0_gdsc. */
static inline int givp_iris33_mvs0_lpi_quiesce(const struct givp_ops *ops,
                                               uint32_t *lpi_status_out)
{
    uint32_t pwr_st;
    uint32_t clk_cfg;
    uint32_t idle_val;
    uint32_t lpi_val;
    uint32_t i;

    if (lpi_status_out) {
        *lpi_status_out = 0u;
    }
    if (!ops || !ops->mmio_read32 || !ops->mmio_write32 || !ops->delay_us) {
        return GIVP_ERR_ARG;
    }

    pwr_st = ops->mmio_read32(ops->cookie, GIVP_REG_WRAPPER_CORE_PWR_STAT);
    if (pwr_st == UINT32_C(0xffffffff)) {
        return GIVP_ERR_STATE;
    }
    if ((pwr_st & GIVP_WRAPPER_CORE_PWR_ON_BIT) == 0u) {
        return GIVP_OK; /* MVS0 hardware is already power-collapsed. */
    }

    /* Ensure core clock branch is unhalted before reading VCODEC idle status. */
    clk_cfg = ops->mmio_read32(ops->cookie, GIVP_REG_WRAPPER_CORE_CLK_CFG);
    if (clk_cfg != 0u && clk_cfg != UINT32_C(0xffffffff)) {
        ops->mmio_write32(ops->cookie, GIVP_REG_WRAPPER_CORE_CLK_CFG, UINT32_C(0));
    }

    for (i = 0u; i < 10u; ++i) {
        idle_val = ops->mmio_read32(ops->cookie, GIVP_REG_VCODEC_SS_IDLE_STATUS0);
        if (idle_val == UINT32_C(0xffffffff)) {
            return GIVP_ERR_STATE;
        }
        if ((idle_val & GIVP_VCODEC_IDLE_BIT) != 0u) {
            break;
        }
        if (ops->delay_us(ops->cookie, 2000u) != 0) {
            break;
        }
    }

    /* Bounded SM8650 HPG 6.1.1 AON_WRAPPER_MVP_NOC_LPI handshake. */
    lpi_val = 0u;
    for (i = 0u; i < 100u; ++i) {
        ops->mmio_write32(ops->cookie, GIVP_REG_AON_MVP_NOC_LPI_CTRL,
                          GIVP_AON_LPI_REQ_PWR_DOWN);
        (void)ops->delay_us(ops->cookie, 15u);
        lpi_val = ops->mmio_read32(ops->cookie, GIVP_REG_AON_MVP_NOC_LPI_STAT);
        if (lpi_val == UINT32_C(0xffffffff)) {
            break;
        }
        if ((lpi_val & GIVP_AON_LPI_STATUS_DONE) != 0u
            || (lpi_val & GIVP_AON_LPI_STATUS_BUSY) == 0u) {
            break;
        }
        ops->mmio_write32(ops->cookie, GIVP_REG_AON_MVP_NOC_LPI_CTRL, UINT32_C(0));
        (void)ops->delay_us(ops->cookie, 15u);
    }
    for (i = 0u; i < 10u; ++i) {
        lpi_val = ops->mmio_read32(ops->cookie, GIVP_REG_AON_MVP_NOC_LPI_STAT);
        if (lpi_val == UINT32_C(0xffffffff) || (lpi_val & GIVP_AON_LPI_STATUS_DONE) != 0u) {
            break;
        }
        (void)ops->delay_us(ops->cookie, 200u);
    }
    ops->mmio_write32(ops->cookie, GIVP_REG_AON_MVP_NOC_LPI_CTRL, UINT32_C(0));
    if (lpi_status_out) {
        *lpi_status_out = lpi_val;
    }

    givp_iris33_pulse_ahb_bridge(ops);
    return ((lpi_val != UINT32_C(0xffffffff)) && (lpi_val & GIVP_AON_LPI_STATUS_DONE) != 0u)
        ? GIVP_OK : GIVP_ERR_HFI_PC_PREP;
}

/* SM8650 HPG 6.1.2 Iris v3.3 controller-domain quiesce matching OnePlusOSS
 * msm_vidc_iris33.c:473-513 and mainline iris_vpu3x.c:144-165.
 * MUST run AFTER PAS_SHUTDOWN(9) + MVS0 hardware teardown and BEFORE MVS0C
 * clock/GDSC release. Intentionally leaves AON_WRAPPER_MVP_NOC_CORE_SW_RESET
 * untouched because GCC video_*_reset lines are not toggled here. */
static inline int givp_iris33_controller_quiesce(const struct givp_ops *ops,
                                                 uint32_t *cpu_lpi_out,
                                                 uint32_t *dbg_lpi_out)
{
    uint32_t cpu_ctrl;
    uint32_t cpu_stat;
    uint32_t dbg_stat;
    uint32_t i;
    int cpu_ok;
    int dbg_ok;

    if (cpu_lpi_out) {
        *cpu_lpi_out = 0u;
    }
    if (dbg_lpi_out) {
        *dbg_lpi_out = 0u;
    }
    if (!ops || !ops->mmio_read32 || !ops->mmio_write32 || !ops->delay_us) {
        return GIVP_ERR_ARG;
    }

    cpu_ctrl = ops->mmio_read32(ops->cookie, GIVP_REG_WRAPPER_CPU_LPI_CTRL);
    if (cpu_ctrl == UINT32_C(0xffffffff)) {
        return GIVP_ERR_STATE;
    }

    /* Mask FAL10 veto signals from Xtensa & core power-on. */
    ops->mmio_write32(ops->cookie, GIVP_REG_CPU_CS_X2RPMH,
                      GIVP_X2RPMH_MASK_TENSILICA | GIVP_X2RPMH_MASK_CORE_PWR_ON);

    /* Request Iris CPU NoC low-power state and poll bit 0 up to 2 ms. */
    ops->mmio_write32(ops->cookie, GIVP_REG_WRAPPER_CPU_LPI_CTRL,
                      cpu_ctrl | GIVP_CPU_LPI_REQ_PWR_DOWN);
    cpu_stat = 0u;
    cpu_ok = 0;
    for (i = 0u; i < 10u; ++i) {
        cpu_stat = ops->mmio_read32(ops->cookie, GIVP_REG_WRAPPER_CPU_LPI_STAT);
        if (cpu_stat == UINT32_C(0xffffffff)) {
            break;
        }
        if ((cpu_stat & GIVP_CPU_LPI_STATUS_DONE) != 0u) {
            cpu_ok = 1;
            break;
        }
        if (ops->delay_us(ops->cookie, 200u) != 0) {
            break;
        }
    }
    if (cpu_lpi_out) {
        *cpu_lpi_out = cpu_stat;
    }

    /* Release debug bridge LPI and poll status == 0 up to 2 ms. */
    ops->mmio_write32(ops->cookie, GIVP_REG_WRAPPER_DBG_LPI_CTRL, UINT32_C(0));
    dbg_stat = UINT32_C(0xffffffff);
    dbg_ok = 0;
    for (i = 0u; i < 10u; ++i) {
        dbg_stat = ops->mmio_read32(ops->cookie, GIVP_REG_WRAPPER_DBG_LPI_STAT);
        if (dbg_stat == UINT32_C(0xffffffff)) {
            break;
        }
        if (dbg_stat == 0u) {
            dbg_ok = 1;
            break;
        }
        if (ops->delay_us(ops->cookie, 200u) != 0) {
            break;
        }
    }
    if (dbg_lpi_out) {
        *dbg_lpi_out = dbg_stat;
    }

    /* Halt CTL/AXI clocks, pulse QNS4PDXFIFO reset 1 -> 0, unhalt CTL/AXI clocks. */
    ops->mmio_write32(ops->cookie, GIVP_REG_WRAPPER_TZ_AXI_CLK, GIVP_CTL_AXI_CLK_HALT);
    ops->mmio_write32(ops->cookie, GIVP_REG_WRAPPER_TZ_QNS_RESET, GIVP_QNS_RESET_HIGH);
    ops->mmio_write32(ops->cookie, GIVP_REG_WRAPPER_TZ_QNS_RESET, UINT32_C(0));
    ops->mmio_write32(ops->cookie, GIVP_REG_WRAPPER_TZ_AXI_CLK, UINT32_C(0));

    return (cpu_ok && dbg_ok) ? GIVP_OK : GIVP_ERR_HFI_PC_PREP;
}

static inline int givp_ops_valid(const struct givp_ops *ops)
{
    return (ops
            && ops->authorize
            && ops->scm_call
            && ops->delay_us
            && ops->mdt_alloc
            && ops->mdt_free
            && ops->wc_write_chunk
            && ops->cache_clean
            && ops->mmio_read32
            && ops->mmio_write32) ? 1 : 0;
}

static inline void givp_record_scm_failure(struct givp_state *st)
{
    st->fail_scm_x[0] = st->scm.last_output.x[0];
    st->fail_scm_x[1] = st->scm.last_output.x[1];
    st->fail_scm_x[2] = st->scm.last_output.x[2];
    st->fail_scm_x[3] = st->scm.last_output.x[3];
}

/* Cleanly shut down PAS 9 if MEM_SETUP or AUTH_AND_RESET was performed, release
 * MDT DMA allocation and hardware votes. Quarantines state if PAS_SHUTDOWN fails. */
static inline int givp_pas_shutdown(const struct givp_ops *ops, struct givp_state *st)
{
    int shutdown_rc;
    int final_rc;

    if (!ops || !st || !ops->scm_call || !ops->delay_us || !ops->mdt_free) {
        return GIVP_ERR_ARG;
    }
    final_rc = GIVP_OK;

    if (st->mem_setup_done || st->auth_attempted || st->vpu_running) {
        st->rollback_attempted = 1u;
        if (st->scm.quarantined) {
            st->quarantined = 1u;
            st->rollback_ok = 0u;
            final_rc = GIVP_ERR_QUARANTINED;
        } else {
            shutdown_rc = givp_scm_exchange(ops, st,
                                            GIVP_SMC_PAS_BASE | GIVP_PAS_CMD_SHUTDOWN,
                                            GIVP_SCM_INFO_ONE_VAL,
                                            (uint64_t)GIVP_PAS_ID_IRIS_VPU, 0u, 0u);
            if (shutdown_rc != GIVP_OK || st->last_secure_result != 0u) {
                st->quarantined = 1u;
                st->rollback_ok = 0u;
                final_rc = (shutdown_rc != GIVP_OK) ? shutdown_rc : GIVP_ERR_SCM_SECURE;
            } else {
                st->rollback_ok = 1u;
                st->mem_setup_done = 0u;
                st->auth_attempted = 0u;
                st->vpu_running = 0u;
                st->hfi_ready = 0u;
                st->hfi_sys_init_ack = 0u;
                st->hfi_pc_ready = 0u;
            }
        }
    }

    if (st->mdt_allocated && !st->quarantined) {
        ops->mdt_free(ops->cookie);
        st->mdt_allocated = 0u;
        st->mdt_pa = 0u;
    }
    if (st->hw_prepared && ops->release_hw && !st->quarantined) {
        ops->release_hw(ops->cookie);
        st->hw_prepared = 0u;
    }

    if (final_rc == GIVP_OK) {
        st->phase = GIVP_PHASE_SHUTDOWN;
    } else {
        st->phase = GIVP_PHASE_FAILED;
    }
    return final_rc;
}

static inline int givp_pas_probe(const struct givp_ops *ops, struct givp_state *st)
{
    static const uint32_t k_pil_cmds[5] = {
        GIVP_PAS_CMD_INIT_IMAGE,
        GIVP_PAS_CMD_MEM_SETUP,
        GIVP_PAS_CMD_AUTH_AND_RESET,
        GIVP_PAS_CMD_SHUTDOWN,
        GIVP_PAS_CMD_IS_SUPPORTED
    };
    uint32_t i;
    int rc;

    if (!givp_ops_valid(ops) || !st) {
        return GIVP_ERR_ARG;
    }
    if (st->quarantined || st->scm.quarantined) {
        return GIVP_ERR_QUARANTINED;
    }
    if (ops->authorize(ops->cookie, 0u) != 1) {
        return GIVP_ERR_PREREQ;
    }
    if (st->pas_probed && st->pas_supported) {
        return GIVP_OK;
    }

    /* Confirm SCM64 INFO_IS_CALL_AVAIL convention. */
    rc = givp_scm_exchange(ops, st, GIVP_SMC_INFO_AVAIL_FAST,
                           GIVP_SCM_INFO_ONE_VAL, UINT64_C(0x02000601), 0u, 0u);
    if (rc != GIVP_OK) {
        return rc;
    }
    if (st->last_secure_result != 1u) {
        return GIVP_ERR_SCM_UNSUPPORTED;
    }

    for (i = 0u; i < 5u; ++i) {
        rc = givp_scm_exchange(ops, st, GIVP_SMC_INFO_AVAIL_STD,
                               GIVP_SCM_INFO_ONE_VAL,
                               (uint64_t)(UINT32_C(0x02000200) | k_pil_cmds[i]), 0u, 0u);
        if (rc != GIVP_OK) {
            return rc;
        }
        if (st->last_secure_result == 0u) {
            return GIVP_ERR_SCM_UNSUPPORTED;
        }
    }

    rc = givp_scm_exchange(ops, st, GIVP_SMC_PAS_BASE | GIVP_PAS_CMD_IS_SUPPORTED,
                           GIVP_SCM_INFO_ONE_VAL, (uint64_t)GIVP_PAS_ID_IRIS_VPU, 0u, 0u);
    if (rc != GIVP_OK) {
        return rc;
    }
    if (st->last_secure_result != 1u) {
        return GIVP_ERR_SCM_UNSUPPORTED;
    }

    st->pas_probed = 1u;
    st->pas_supported = 1u;
    st->phase = GIVP_PHASE_PAS_PROBED;
    return GIVP_OK;
}

static inline int givp_load_segments_chunked(const struct givp_ops *ops,
                                             const struct givp_pack_plan *plan,
                                             struct givp_state *st)
{
    uint32_t i;
    int rc;

    for (i = 0u; i < plan->seg_count; ++i) {
        const struct givp_segment *seg;
        uint64_t base_pa;
        uint32_t off;
        uint32_t chunk;
        uint32_t bss_len;

        seg = &plan->segments[i];
        base_pa = plan->carveout_phys + (uint64_t)seg->dest_offset;

        /* 1. Copy file-backed bytes in <= 2 MiB chunks + clean D-cache per chunk. */
        off = 0u;
        while (off < seg->file_bytes) {
            chunk = seg->file_bytes - off;
            if (chunk > GIVP_MAX_COPY_CHUNK_BYTES) {
                chunk = GIVP_MAX_COPY_CHUNK_BYTES;
            }
            rc = ops->wc_write_chunk(ops->cookie, base_pa + (uint64_t)off,
                                     plan->pack + seg->data_offset + off, (size_t)chunk);
            if (rc != 0) {
                st->backend_rc = (int32_t)rc;
                return GIVP_ERR_WC_COPY;
            }
            rc = ops->cache_clean(ops->cookie, base_pa + (uint64_t)off, NULL, (size_t)chunk);
            if (rc != 0) {
                st->backend_rc = (int32_t)rc;
                return GIVP_ERR_CACHE_CLEAN;
            }
            st->copied_bytes += (uint64_t)chunk;
            ++st->copy_chunks;
            ++st->cache_clean_calls;
            if (chunk > st->max_chunk_bytes) {
                st->max_chunk_bytes = chunk;
            }
            off += chunk;
        }

        /* 2. Zero BSS tail [file_bytes .. mem_bytes) in <= 2 MiB chunks + clean D-cache. */
        bss_len = seg->mem_bytes - seg->file_bytes;
        off = 0u;
        while (off < bss_len) {
            chunk = bss_len - off;
            if (chunk > GIVP_MAX_COPY_CHUNK_BYTES) {
                chunk = GIVP_MAX_COPY_CHUNK_BYTES;
            }
            rc = ops->wc_write_chunk(ops->cookie,
                                     base_pa + (uint64_t)seg->file_bytes + (uint64_t)off,
                                     NULL, (size_t)chunk);
            if (rc != 0) {
                st->backend_rc = (int32_t)rc;
                return GIVP_ERR_WC_COPY;
            }
            rc = ops->cache_clean(ops->cookie,
                                  base_pa + (uint64_t)seg->file_bytes + (uint64_t)off,
                                  NULL, (size_t)chunk);
            if (rc != 0) {
                st->backend_rc = (int32_t)rc;
                return GIVP_ERR_CACHE_CLEAN;
            }
            st->zeroed_bytes += (uint64_t)chunk;
            ++st->copy_chunks;
            ++st->cache_clean_calls;
            if (chunk > st->max_chunk_bytes) {
                st->max_chunk_bytes = chunk;
            }
            off += chunk;
        }
    }

    return GIVP_OK;
}

/* Full PAS 9 cold-boot:
 * Validate pack -> PAS_IS_SUPPORTED(9) -> MDT alloc -> PAS_INIT_IMAGE(9, mdt_pa)
 * -> PAS_MEM_SETUP(9, 0x9bb00000, 0x800000) -> <=2 MiB WC copy + BSS zero + dc cvac
 * -> PAS_AUTH_AND_RESET(9). On any failure after MEM_SETUP/AUTH, rolls back cleanly
 * with PAS_SHUTDOWN(9). */
static inline int givp_pas_boot(const struct givp_ops *ops,
                                struct givp_state *st,
                                const void *pack_data, size_t pack_bytes,
                                const uint8_t expected_pack_sha256[32],
                                const struct givp_mem_policy *policy)
{
    struct givp_pack_plan plan;
    uint64_t mdt_pa;
    uint64_t mdt_aligned;
    int rc;

    if (!st) {
        return GIVP_ERR_ARG;
    }
    if (!givp_ops_valid(ops)) {
        st->result = GIVP_ERR_ARG;
        return GIVP_ERR_ARG;
    }
    if (st->quarantined || st->scm.quarantined) {
        st->result = GIVP_ERR_QUARANTINED;
        return GIVP_ERR_QUARANTINED;
    }
    if (st->vpu_running) {
        st->result = GIVP_ERR_STATE;
        return GIVP_ERR_STATE;
    }

    /* Step 1: Cryptographic & ELF32 validation + carveout disjointness check. */
    st->pas_step = GIVP_STEP_VALIDATE;
    rc = givp_validate_pack(pack_data, pack_bytes, expected_pack_sha256,
                            policy, &plan, &st->overlap_region_idx);
    if (rc != GIVP_OK) {
        st->phase = GIVP_PHASE_FAILED;
        st->result = (uint32_t)rc;
        return rc;
    }
    st->phase = GIVP_PHASE_VALIDATED;

    /* Step 2: Prerequisite check + PAS_IS_SUPPORTED(9). */
    st->pas_step = GIVP_STEP_PAS_PROBE;
    rc = givp_pas_probe(ops, st);
    if (rc != GIVP_OK) {
        givp_record_scm_failure(st);
        st->phase = GIVP_PHASE_FAILED;
        st->result = (uint32_t)rc;
        return rc;
    }

    /* Step 3: Allocate page-isolated DMA buffer for compact MDT (5,564 B on Ace 5). */
    st->pas_step = GIVP_STEP_MDT_ALLOC;
    mdt_pa = 0u;
    rc = ops->mdt_alloc(ops->cookie, plan.pack + plan.mdt_offset,
                        (size_t)plan.mdt_bytes, &mdt_pa);
    if (rc != 0) {
        st->backend_rc = (int32_t)rc;
        st->phase = GIVP_PHASE_FAILED;
        st->result = GIVP_ERR_METADATA;
        return GIVP_ERR_METADATA;
    }
    st->mdt_allocated = 1u;
    st->mdt_pa = mdt_pa;
    mdt_aligned = givp_align_up_u64((uint64_t)plan.mdt_bytes, (uint64_t)GIVP_PAGE_BYTES);
    if (mdt_pa == 0u
        || (mdt_pa & (uint64_t)(GIVP_PAGE_BYTES - 1u)) != 0u
        || mdt_pa >= GIVP_MAX_DMA_PA_LIMIT
        || givp_check_phys_disjoint(mdt_pa, mdt_aligned, 0, 1, policy,
                                    &st->overlap_region_idx) != GIVP_OK) {
        (void)givp_pas_shutdown(ops, st);
        st->phase = GIVP_PHASE_FAILED;
        st->result = GIVP_ERR_METADATA;
        return GIVP_ERR_METADATA;
    }

    /* Clean MDT DMA cache lines before handing physical address to TrustZone. */
    rc = ops->cache_clean(ops->cookie, mdt_pa, NULL, (size_t)plan.mdt_bytes);
    if (rc != 0) {
        st->backend_rc = (int32_t)rc;
        (void)givp_pas_shutdown(ops, st);
        st->phase = GIVP_PHASE_FAILED;
        st->result = GIVP_ERR_CACHE_CLEAN;
        return GIVP_ERR_CACHE_CLEAN;
    }
    ++st->cache_clean_calls;
    st->phase = GIVP_PHASE_MDT_LOADED;

    /* Step 4: Prepare VPU clocks/power domains (if callback supplied). */
    if (ops->prepare_hw) {
        rc = ops->prepare_hw(ops->cookie);
        if (rc != 0) {
            st->backend_rc = (int32_t)rc;
            (void)givp_pas_shutdown(ops, st);
            st->phase = GIVP_PHASE_FAILED;
            st->result = GIVP_ERR_PREREQ;
            return GIVP_ERR_PREREQ;
        }
        st->hw_prepared = 1u;
    }

    if (ops->authorize(ops->cookie, GIVP_PAS_CMD_INIT_IMAGE) != 1) {
        (void)givp_pas_shutdown(ops, st);
        st->phase = GIVP_PHASE_FAILED;
        st->result = GIVP_ERR_PREREQ;
        return GIVP_ERR_PREREQ;
    }

    /* Step 5: PAS_INIT_IMAGE(9, mdt_pa). */
    st->pas_step = GIVP_STEP_INIT_IMAGE;
    rc = givp_scm_exchange(ops, st,
                           GIVP_SMC_PAS_BASE | GIVP_PAS_CMD_INIT_IMAGE,
                           GIVP_SCM_INFO_INIT_IMAGE,
                           (uint64_t)GIVP_PAS_ID_IRIS_VPU, mdt_pa, 0u);
    if (rc != GIVP_OK || st->last_secure_result != 0u) {
        uint64_t saved_sec;
        saved_sec = st->last_secure_result;
        givp_record_scm_failure(st);
        rc = (rc != GIVP_OK) ? rc : GIVP_ERR_SCM_SECURE;
        (void)givp_pas_shutdown(ops, st);
        if (saved_sec != 0u) {
            st->last_secure_result = saved_sec;
        }
        st->phase = GIVP_PHASE_FAILED;
        st->result = (uint32_t)rc;
        return rc;
    }

    /* Step 6: PAS_MEM_SETUP(9, 0x9bb00000, 0x800000). */
    st->pas_step = GIVP_STEP_MEM_SETUP;
    rc = givp_scm_exchange(ops, st,
                           GIVP_SMC_PAS_BASE | GIVP_PAS_CMD_MEM_SETUP,
                           GIVP_SCM_INFO_MEM_SETUP,
                           (uint64_t)GIVP_PAS_ID_IRIS_VPU,
                           plan.carveout_phys,
                           (uint64_t)plan.carveout_bytes);
    if (rc != GIVP_OK || st->last_secure_result != 0u) {
        uint64_t saved_sec;
        saved_sec = st->last_secure_result;
        givp_record_scm_failure(st);
        rc = (rc != GIVP_OK) ? rc : GIVP_ERR_SCM_SECURE;
        (void)givp_pas_shutdown(ops, st);
        if (saved_sec != 0u) {
            st->last_secure_result = saved_sec;
        }
        st->phase = GIVP_PHASE_FAILED;
        st->result = (uint32_t)rc;
        return rc;
    }
    st->mem_setup_done = 1u;
    st->phase = GIVP_PHASE_MEM_SETUP;

    /* Step 7: <= 2 MiB chunked WC copy + BSS zero + dc cvac cache clean. */
    st->pas_step = GIVP_STEP_SEG_COPY;
    rc = givp_load_segments_chunked(ops, &plan, st);
    if (rc != GIVP_OK) {
        (void)givp_pas_shutdown(ops, st);
        st->phase = GIVP_PHASE_FAILED;
        st->result = (uint32_t)rc;
        return rc;
    }
    st->phase = GIVP_PHASE_SEG_LOADED;

    /* Step 8: PAS_AUTH_AND_RESET(9). */
    st->pas_step = GIVP_STEP_AUTH_RESET;
    st->auth_attempted = 1u;
    rc = givp_scm_exchange(ops, st,
                           GIVP_SMC_PAS_BASE | GIVP_PAS_CMD_AUTH_AND_RESET,
                           GIVP_SCM_INFO_ONE_VAL,
                           (uint64_t)GIVP_PAS_ID_IRIS_VPU, 0u, 0u);
    if (rc != GIVP_OK || st->last_secure_result != 0u) {
        uint64_t saved_sec;
        saved_sec = st->last_secure_result;
        givp_record_scm_failure(st);
        rc = (rc != GIVP_OK) ? rc : GIVP_ERR_SCM_SECURE;
        (void)givp_pas_shutdown(ops, st);
        if (saved_sec != 0u) {
            st->last_secure_result = saved_sec;
        }
        st->phase = GIVP_PHASE_FAILED;
        st->result = (uint32_t)rc;
        return rc;
    }

    st->pas_auth_ok = 1u;
    st->vpu_running = 1u;
    st->phase = GIVP_PHASE_AUTH_RESET;
    st->result = GIVP_OK;
    return GIVP_OK;
}

/* ==========================================================================
 * 8. SM8650 Iris v3.3 HFIv2 Queue Table, Firmware Boot & SYS_INIT Handshake
 * ========================================================================== */

static inline uint32_t givp_hfi_total_slab_bytes(uint32_t queue_bytes)
{
    return GIVP_HFI_QTBL_REGION_BYTES + (GIVP_HFI_NUM_QUEUES * queue_bytes);
}

static inline uint32_t givp_hfi_queue_offset(uint32_t qid, uint32_t queue_bytes)
{
    return GIVP_HFI_QTBL_REGION_BYTES + (qid * queue_bytes);
}

/* Initialize 4 KiB QTBL header + CMD/MSG/DBG queue headers + optional 4 KiB SFR page. */
static inline int givp_hfi_init_queues(const struct givp_ops *ops,
                                       const struct givp_mem_policy *policy,
                                       struct givp_hfi_ring *ring,
                                       struct givp_state *st)
{
    static const char k_qname[] = "iris-hfi-queues";
    uint32_t slab_bytes;
    uint32_t uc_sz;
    uint32_t qid;
    uint32_t i;
    int rc;

    if (!givp_ops_valid(ops) || !ring || !st) {
        return GIVP_ERR_ARG;
    }
    st->pas_step = GIVP_STEP_HFI_QUEUES;
    if (!ring->qtbl_va
        || ring->queue_bytes < GIVP_HFI_MIN_QUEUE_BYTES
        || ring->queue_bytes > GIVP_HFI_MAX_QUEUE_BYTES
        || (ring->queue_bytes & (GIVP_PAGE_BYTES - 1u)) != 0u
        || (ring->qtbl_iova & (GIVP_PAGE_BYTES - 1u)) != 0u
        || ring->qtbl_iova == 0u
        || (ring->qtbl_phys & (uint64_t)(GIVP_PAGE_BYTES - 1u)) != 0u) {
        return GIVP_ERR_HFI_QUEUE;
    }
    if (ring->sfr_va && ((ring->sfr_iova & (GIVP_PAGE_BYTES - 1u)) != 0u || ring->sfr_iova == 0u)) {
        return GIVP_ERR_HFI_QUEUE;
    }
    if (ring->mmap_va && ((ring->mmap_iova & (GIVP_PAGE_BYTES - 1u)) != 0u || ring->mmap_iova == 0u)) {
        return GIVP_ERR_HFI_QUEUE;
    }

    slab_bytes = givp_hfi_total_slab_bytes(ring->queue_bytes);
    if ((uint64_t)ring->qtbl_iova + (uint64_t)slab_bytes > (uint64_t)GIVP_SMMU_NONSEC_IOVA_END) {
        return GIVP_ERR_HFI_QUEUE;
    }

    /* Ensure DMA slab does not collide with hardware carveouts or video_region. */
    if (ring->qtbl_phys != 0u) {
        rc = givp_check_phys_disjoint(ring->qtbl_phys, (uint64_t)slab_bytes,
                                      0, 1, policy, &st->overlap_region_idx);
        if (rc != GIVP_OK) {
            return rc;
        }
    }
    if (ring->sfr_va && ring->sfr_phys != 0u) {
        rc = givp_check_phys_disjoint(ring->sfr_phys, (uint64_t)GIVP_HFI_SFR_BYTES,
                                      0, 1, policy, &st->overlap_region_idx);
        if (rc != GIVP_OK) {
            return rc;
        }
    }
    if (ring->mmap_va && ring->mmap_phys != 0u) {
        rc = givp_check_phys_disjoint(ring->mmap_phys, (uint64_t)GIVP_HFI_MMAP_BYTES,
                                      0, 1, policy, &st->overlap_region_idx);
        if (rc != GIVP_OK) {
            return rc;
        }
    }

    givp_dma_memzero(ring->qtbl_va, (size_t)slab_bytes);

    /* Populate wire-exact 456-byte Queue Table Header at offset 0 of QTBL page. */
    givp_dma_wr32(ring->qtbl_va + 0, 0u);                                    /* version */
    givp_dma_wr32(ring->qtbl_va + 4, (uint32_t)sizeof(struct givp_hfi_queue_table_header)); /* 456 */
    givp_dma_wr32(ring->qtbl_va + 8, 288u);                                  /* qhdr0_offset */
    givp_dma_wr32(ring->qtbl_va + 12, (uint32_t)sizeof(struct givp_hfi_queue_header));      /* 56 */
    givp_dma_wr32(ring->qtbl_va + 16, GIVP_HFI_NUM_QUEUES);                  /* num_q = 3 */
    givp_dma_wr32(ring->qtbl_va + 20, GIVP_HFI_NUM_QUEUES);                  /* num_active_q = 3 */
    givp_dma_wr64(ring->qtbl_va + 24, (uint64_t)ring->qtbl_iova);            /* device_addr */
    for (i = 0u; i < (uint32_t)(sizeof(k_qname) - 1u); ++i) {
        givp_dma_store8((volatile uint8_t *)(ring->qtbl_va + 32u + i), (uint8_t)k_qname[i]);
    }

    /* Populate CMD (0), MSG (1), DBG (2) queue headers (56 bytes each at offset 288). */
    for (qid = 0u; qid < GIVP_HFI_NUM_QUEUES; ++qid) {
        uint8_t *qh;
        uint32_t q_iova;

        qh = ring->qtbl_va + 288u + qid * 56u;
        q_iova = ring->qtbl_iova + givp_hfi_queue_offset(qid, ring->queue_bytes);

        givp_dma_wr32(qh + 0, GIVP_HFI_QUEUE_ACTIVE);      /* status */
        givp_dma_wr32(qh + 4, q_iova);                     /* start_addr */
        givp_dma_wr16(qh + 8, (uint16_t)qid);              /* queue_type */
        givp_dma_wr16(qh + 10, GIVP_HFI_QHDR_DEFAULT_TYPE);/* header_type = 0x0101 */
        givp_dma_wr32(qh + 12, ring->queue_bytes / 4u);    /* q_size in u32 words */
        givp_dma_wr32(qh + 16, 0u);                        /* pkt_size = 0 (variable) */
        givp_dma_wr32(qh + 20, 0u);                        /* pkt_drop_cnt */
        givp_dma_wr32(qh + 24, 1u);                        /* rx_wm */
        givp_dma_wr32(qh + 28, 1u);                        /* tx_wm */
        givp_dma_wr32(qh + 32, (qid == GIVP_HFI_QID_DBG) ? 0u : 1u); /* rx_req */
        givp_dma_wr32(qh + 36, 0u);                        /* tx_req */
        givp_dma_wr32(qh + 40, 0u);                        /* rx_irq_status */
        givp_dma_wr32(qh + 44, 0u);                        /* tx_irq_status */
        givp_dma_wr32(qh + 48, 0u);                        /* read_idx */
        givp_dma_wr32(qh + 52, 0u);                        /* write_idx */
    }

    if (ring->sfr_va) {
        givp_dma_memzero(ring->sfr_va, (size_t)GIVP_HFI_SFR_BYTES);
        givp_dma_wr32(ring->sfr_va, GIVP_HFI_SFR_BYTES);
        rc = ops->cache_clean(ops->cookie, ring->sfr_phys, ring->sfr_va,
                              (size_t)GIVP_HFI_SFR_BYTES);
        if (rc != 0) {
            st->backend_rc = (int32_t)rc;
            return GIVP_ERR_CACHE_CLEAN;
        }
        ++st->cache_clean_calls;
    }

    if (ring->mmap_va) {
        givp_dma_memzero(ring->mmap_va, (size_t)GIVP_HFI_MMAP_BYTES);
        /* HFI_MMAP_ADDR v1 payload header (OnePlus venus_hfi_queue.c:305). */
        givp_dma_wr32(ring->mmap_va, UINT32_C(1));
        rc = ops->cache_clean(ops->cookie, ring->mmap_phys, ring->mmap_va,
                              (size_t)GIVP_HFI_MMAP_BYTES);
        if (rc != 0) {
            st->backend_rc = (int32_t)rc;
            return GIVP_ERR_CACHE_CLEAN;
        }
        ++st->cache_clean_calls;
    }

    rc = ops->cache_clean(ops->cookie, ring->qtbl_phys, ring->qtbl_va, (size_t)slab_bytes);
    if (rc != 0) {
        st->backend_rc = (int32_t)rc;
        return GIVP_ERR_CACHE_CLEAN;
    }
    ++st->cache_clean_calls;

    uc_sz = givp_align_up_u32(slab_bytes
                              + (ring->sfr_va ? GIVP_HFI_SFR_BYTES : 0u)
                              + (ring->mmap_va ? GIVP_HFI_MMAP_BYTES : 0u),
                              UINT32_C(0x100000));
    ring->uc_region_size = uc_sz;
    ring->next_header_id = 1u;
    ring->next_packet_id = 1u;
    ring->initialized = 1u;
    return GIVP_OK;
}

/* Enqueue one variable-size HFIv2 packet (4-byte aligned) into CMDQ with wrap-around. */
static inline int givp_hfi_queue_write(const struct givp_ops *ops,
                                       struct givp_hfi_ring *ring,
                                       uint32_t qid,
                                       const uint8_t *pkt, uint32_t pkt_bytes,
                                       struct givp_state *st)
{
    uint8_t *qh;
    uint8_t *qbase;
    uint32_t q_words;
    uint32_t q_bytes;
    uint32_t wr_idx;
    uint32_t rd_idx;
    uint32_t wr_off;
    uint32_t rd_off;
    uint32_t free_bytes;
    uint32_t new_wr_off;
    uint32_t first_part;
    int rc;

    if (!ops || !ring || !ring->initialized || !pkt || !st
        || qid >= GIVP_HFI_NUM_QUEUES
        || pkt_bytes < (uint32_t)sizeof(struct givp_hfi_header)
        || pkt_bytes > GIVP_HFI_MAX_PKT_BYTES
        || (pkt_bytes & 3u) != 0u) {
        return GIVP_ERR_HFI_QUEUE;
    }

    qh = ring->qtbl_va + 288u + qid * 56u;
    qbase = ring->qtbl_va + givp_hfi_queue_offset(qid, ring->queue_bytes);
    q_words = givp_dma_rd32(qh + 12);
    q_bytes = ring->queue_bytes;
    if (q_words != q_bytes / 4u) {
        return GIVP_ERR_HFI_QUEUE;
    }

    rd_idx = givp_dma_rd32(qh + 48);
    wr_idx = givp_dma_rd32(qh + 52);
    if (rd_idx >= q_words || wr_idx >= q_words) {
        return GIVP_ERR_HFI_QUEUE;
    }
    rd_off = rd_idx * 4u;
    wr_off = wr_idx * 4u;

    if (wr_off < rd_off) {
        free_bytes = rd_off - wr_off;
    } else {
        free_bytes = q_bytes - (wr_off - rd_off);
    }
    /* Keep at least 4 bytes sentinel so write_idx == read_idx always means empty. */
    if (free_bytes <= pkt_bytes) {
        return GIVP_ERR_HFI_QUEUE;
    }

    givp_dma_wr32(qh + 36, 0u); /* tx_req = 0 */
    new_wr_off = wr_off + pkt_bytes;
    if (new_wr_off < q_bytes) {
        givp_dma_memcpy_to(qbase + wr_off, pkt, (size_t)pkt_bytes);
    } else {
        first_part = q_bytes - wr_off;
        givp_dma_memcpy_to(qbase + wr_off, pkt, (size_t)first_part);
        if (pkt_bytes > first_part) {
            givp_dma_memcpy_to(qbase, pkt + first_part, (size_t)(pkt_bytes - first_part));
        }
        new_wr_off -= q_bytes;
    }

    /* Clean payload before publishing write_idx, then clean header. */
    rc = ops->cache_clean(ops->cookie,
                          ring->qtbl_phys + (uint64_t)givp_hfi_queue_offset(qid, q_bytes),
                          qbase, (size_t)q_bytes);
    if (rc != 0) {
        st->backend_rc = (int32_t)rc;
        return GIVP_ERR_CACHE_CLEAN;
    }
    ++st->cache_clean_calls;

    givp_dma_wr32(qh + 52, new_wr_off / 4u);
    rc = ops->cache_clean(ops->cookie, ring->qtbl_phys + 288u + (uint64_t)(qid * 56u),
                          qh, 56u);
    if (rc != 0) {
        st->backend_rc = (int32_t)rc;
        return GIVP_ERR_CACHE_CLEAN;
    }
    ++st->cache_clean_calls;
    return GIVP_OK;
}

/* Dequeue one variable-size HFIv2 packet from MSGQ or DBGQ with wrap-around.
 * Returns GIVP_OK with *out_bytes populated, or GIVP_ERR_HFI_QUEUE if empty/corrupt. */
static inline int givp_hfi_queue_read(const struct givp_ops *ops,
                                      struct givp_hfi_ring *ring,
                                      uint32_t qid,
                                      uint8_t *out_pkt, uint32_t out_cap,
                                      uint32_t *out_bytes,
                                      struct givp_state *st)
{
    uint8_t *qh;
    uint8_t *qbase;
    uint32_t q_words;
    uint32_t q_bytes;
    uint32_t rd_idx;
    uint32_t wr_idx;
    uint32_t rd_off;
    uint32_t wr_off;
    uint32_t avail_bytes;
    uint32_t pkt_size;
    uint32_t new_rd_off;
    uint32_t first_part;
    int rc;

    if (!ops || !ring || !ring->initialized || !out_pkt || !out_bytes || !st
        || qid >= GIVP_HFI_NUM_QUEUES || out_cap < (uint32_t)sizeof(struct givp_hfi_header)) {
        return GIVP_ERR_HFI_QUEUE;
    }
    *out_bytes = 0u;

    qh = ring->qtbl_va + 288u + qid * 56u;
    qbase = ring->qtbl_va + givp_hfi_queue_offset(qid, ring->queue_bytes);
    q_words = givp_dma_rd32(qh + 12);
    q_bytes = ring->queue_bytes;
    if (q_words != q_bytes / 4u) {
        return GIVP_ERR_HFI_QUEUE;
    }

    rd_idx = givp_dma_rd32(qh + 48);
    wr_idx = givp_dma_rd32(qh + 52);
    if (rd_idx >= q_words || wr_idx >= q_words || rd_idx == wr_idx) {
        return GIVP_ERR_HFI_QUEUE;
    }
    rd_off = rd_idx * 4u;
    wr_off = wr_idx * 4u;

    if (wr_off > rd_off) {
        avail_bytes = wr_off - rd_off;
    } else {
        avail_bytes = q_bytes - (rd_off - wr_off);
    }

    /* First 32-bit word of every HFIv2 message is total packet size in bytes. */
    pkt_size = givp_dma_rd32(qbase + rd_off);
    if (pkt_size < (uint32_t)sizeof(struct givp_hfi_header)
        || pkt_size > out_cap
        || pkt_size > avail_bytes
        || (pkt_size & 3u) != 0u) {
        return GIVP_ERR_HFI_QUEUE;
    }

    new_rd_off = rd_off + pkt_size;
    if (new_rd_off < q_bytes) {
        givp_dma_memcpy_from(out_pkt, qbase + rd_off, (size_t)pkt_size);
    } else {
        first_part = q_bytes - rd_off;
        givp_dma_memcpy_from(out_pkt, qbase + rd_off, (size_t)first_part);
        if (pkt_size > first_part) {
            givp_dma_memcpy_from(out_pkt + first_part, qbase, (size_t)(pkt_size - first_part));
        }
        new_rd_off -= q_bytes;
    }

    givp_dma_wr32(qh + 48, new_rd_off / 4u);
    rc = ops->cache_clean(ops->cookie, ring->qtbl_phys + 288u + (uint64_t)(qid * 56u),
                          qh, 56u);
    if (rc != 0) {
        st->backend_rc = (int32_t)rc;
        return GIVP_ERR_CACHE_CLEAN;
    }
    ++st->cache_clean_calls;
    *out_bytes = pkt_size;
    return GIVP_OK;
}

/* Program SM8650 Iris v3.3 boot registers (`__program_bootup_registers_iris33` +
 * `__boot_firmware_iris33`) and poll `CTRL_STATUS` until `HFI_CTRL_READY`. */
static inline int givp_hfi_boot_firmware(const struct givp_ops *ops,
                                         const struct givp_hfi_ring *ring,
                                         struct givp_state *st,
                                         uint32_t max_polls)
{
    uint32_t i;
    uint32_t status;
    uint32_t mask_val;

    if (!givp_ops_valid(ops) || !ring || !ring->initialized || !st) {
        return GIVP_ERR_ARG;
    }
    if (!st->vpu_running) {
        return GIVP_ERR_STATE;
    }
    st->pas_step = GIVP_STEP_HFI_BOOT;
    if (max_polls == 0u) {
        max_polls = GIVP_DEFAULT_BOOT_POLLS;
    }

    /* Snapshot wrapper hardware version, TZ CPU status, and pre-init CTRL_STATUS.
     * Avoid writing MVS0-domain presets (0x0b0088 / 0x0a013c) or pulsing
     * AHB_BRIDGE_SYNC_RESET (0x0a0160) on an MVS0C-only boot path. */
    st->wrapper_hw_version = ops->mmio_read32(ops->cookie, GIVP_REG_WRAPPER_HW_VERSION);
    st->tz_cpu_status = ops->mmio_read32(ops->cookie, GIVP_REG_WRAPPER_TZ_CPU_STATUS);
    st->ctrl_before_init = ops->mmio_read32(ops->cookie, GIVP_REG_CTRL_STATUS);

    /* Unmask A2H CPU and watchdog interrupts in wrapper. */
    mask_val = ops->mmio_read32(ops->cookie, GIVP_REG_WRAPPER_INTR_MASK);
    mask_val &= ~(GIVP_WRAPPER_INTR_A2HCPU_BIT | GIVP_WRAPPER_INTR_A2HWD_BIT);
    ops->mmio_write32(ops->cookie, GIVP_REG_WRAPPER_INTR_MASK, mask_val);

    /* Program UC region, queue table, optional mmap/device region, and SFR+VIDEO_ARCH_LX. */
    ops->mmio_write32(ops->cookie, GIVP_REG_UC_REGION_ADDR, ring->qtbl_iova);
    ops->mmio_write32(ops->cookie, GIVP_REG_UC_REGION_SIZE, ring->uc_region_size);
    ops->mmio_write32(ops->cookie, GIVP_REG_QTBL_ADDR, ring->qtbl_iova);
    ops->mmio_write32(ops->cookie, GIVP_REG_QTBL_INFO, GIVP_QTBL_INFO_ENABLED);
    if (ring->mmap_iova != 0u) {
        ops->mmio_write32(ops->cookie, GIVP_REG_MMAP_ADDR, ring->mmap_iova);
    }
    if (ring->dev_reg_iova != 0u && ring->dev_reg_size != 0u) {
        ops->mmio_write32(ops->cookie, GIVP_REG_DEVICE_REGION_ADDR, ring->dev_reg_iova);
        ops->mmio_write32(ops->cookie, GIVP_REG_DEVICE_REGION_SIZE, ring->dev_reg_size);
    }
    if (ring->sfr_iova != 0u) {
        ops->mmio_write32(ops->cookie, GIVP_REG_SFR_ADDR,
                          ring->sfr_iova | GIVP_HFI_VIDEO_ARCH_LX);
    }
    st->uc_addr_rb = ops->mmio_read32(ops->cookie, GIVP_REG_UC_REGION_ADDR);
    st->uc_size_rb = ops->mmio_read32(ops->cookie, GIVP_REG_UC_REGION_SIZE);

    /* Assert HFI_CTRL_INIT and poll CTRL_STATUS.
     * Matches OnePlusOSS msm_vidc_iris33.c:1330-1336 verbatim (writes only
     * HFI_CTRL_INIT_IRIS33=1; does NOT write CPU_CS_SCIACMDARG3 0x0a0058). */
    st->ctrl_init_pre = ops->mmio_read32(ops->cookie, GIVP_REG_CTRL_INIT);
    ops->mmio_write32(ops->cookie, GIVP_REG_CTRL_INIT, GIVP_CTRL_INIT_START);
    st->ctrl_init_t0 = ops->mmio_read32(ops->cookie, GIVP_REG_CTRL_INIT);

    {
        static const uint32_t k_sample_us[4] = {
            UINT32_C(50000), UINT32_C(200000), UINT32_C(500000), UINT32_C(1000000)
        };
        uint32_t prev_init = st->ctrl_init_t0;
        uint32_t prev_status = st->ctrl_before_init;
        uint32_t elapsed_us = 0u;
        uint32_t sample_mask = 0u;
        uint32_t k;

        st->ctrl_init_rb = st->ctrl_init_t0;
        st->ctrl_init_changes = 0u;
        st->ctrl_status_changes = 0u;
        st->boot_polls = 0u;
        st->boot_elapsed_us = 0u;
        for (k = 0u; k < 4u; ++k) {
            st->ctrl_init_samples[k] = st->ctrl_init_t0;
        }

        status = 0u;
        for (i = 0u; i < max_polls; ++i) {
            uint32_t init_val;
            uint32_t step_us;

            status = ops->mmio_read32(ops->cookie, GIVP_REG_CTRL_STATUS);
            init_val = ops->mmio_read32(ops->cookie, GIVP_REG_CTRL_INIT);
            st->ctrl_status = status;
            st->ctrl_init_rb = init_val;
            st->boot_polls = i + 1u;
            st->boot_elapsed_us = elapsed_us;

            if (init_val != prev_init) {
                ++st->ctrl_init_changes;
                prev_init = init_val;
            }
            if (status != prev_status) {
                ++st->ctrl_status_changes;
                prev_status = status;
            }
            for (k = 0u; k < 4u; ++k) {
                if ((sample_mask & (UINT32_C(1) << k)) == 0u
                    && elapsed_us >= k_sample_us[k]) {
                    st->ctrl_init_samples[k] = init_val;
                    sample_mask |= (UINT32_C(1) << k);
                }
            }
            if ((status & GIVP_CTRL_STATUS_ERROR_MASK) != 0u) {
                return GIVP_ERR_HFI_BOOT_FATAL;
            }
            if ((status & GIVP_CTRL_STATUS_READY) != 0u) {
                break;
            }
            /* Poll fast (50 us) for the first 10 ms, then yield (1 ms) so long
             * XO-clocked boot waits do not busy-wait and starve USB/watchdog. */
            step_us = (i < UINT32_C(200)) ? GIVP_POLL_DELAY_US : UINT32_C(1000);
            if (ops->delay_us(ops->cookie, step_us) != 0) {
                return GIVP_ERR_HFI_BOOT_TMO;
            }
            elapsed_us += step_us;
        }
        st->boot_elapsed_us = elapsed_us;
        for (k = 0u; k < 4u; ++k) {
            if ((sample_mask & (UINT32_C(1) << k)) == 0u) {
                st->ctrl_init_samples[k] = st->ctrl_init_rb;
            }
        }
    }
    if ((status & GIVP_CTRL_STATUS_READY) == 0u) {
        return GIVP_ERR_HFI_BOOT_TMO;
    }

    /* Enable Host->Xtensa software interrupt & unmask RPMh signaling.
     * Note: OnePlus msm_vidc_iris33.c does NOT pulse AHB_BRIDGE_SYNC_RESET
     * (0x0a0160) during boot_firmware (only during MVS0 hardware power-off). */
    ops->mmio_write32(ops->cookie, GIVP_REG_CPU_CS_H2XSOFTINTEN, GIVP_H2XSOFTINTEN_ENABLE);
    ops->mmio_write32(ops->cookie, GIVP_REG_CPU_CS_X2RPMH, UINT32_C(0));
    st->tz_cpu_status = ops->mmio_read32(ops->cookie, GIVP_REG_WRAPPER_TZ_CPU_STATUS);
    st->hfi_ready = 1u;
    st->phase = GIVP_PHASE_HFI_BOOTED;
    return GIVP_OK;
}

static inline uint32_t givp_hfi_append_u32_pkt(uint8_t *buf, uint32_t buf_cap,
                                               uint32_t offset,
                                               uint32_t pkt_type, uint32_t flags,
                                               uint32_t payload_info, uint32_t port,
                                               uint32_t pkt_id,
                                               uint32_t has_u32, uint32_t val)
{
    uint32_t pkt_sz;

    pkt_sz = (uint32_t)sizeof(struct givp_hfi_packet_hdr) + (has_u32 ? 4u : 0u);
    if (offset > buf_cap || pkt_sz > buf_cap - offset) {
        return 0u;
    }
    givp_memzero(buf + offset, (size_t)pkt_sz);
    givp_wr32(buf + offset + 0, pkt_sz);
    givp_wr32(buf + offset + 4, pkt_type);
    givp_wr32(buf + offset + 8, flags);
    givp_wr32(buf + offset + 12, payload_info);
    givp_wr32(buf + offset + 16, port);
    givp_wr32(buf + offset + 20, pkt_id);
    if (has_u32) {
        givp_wr32(buf + offset + 32, val);
    }
    return pkt_sz;
}

/* Build & send HFIv2 SYS_INIT (`HFI_CMD_INIT` + SM8650 UBWC 4.0 HBB16 properties),
 * ring `CPU_IC_SOFTINT`, and poll MSGQ for `HFI_CMD_INIT` success response. */
static inline int givp_hfi_sys_init(const struct givp_ops *ops,
                                    struct givp_hfi_ring *ring,
                                    const struct givp_ubwc_cfg *ubwc_in,
                                    struct givp_state *st,
                                    uint32_t max_polls)
{
    uint8_t tx_buf[384];
    uint8_t rx_buf[512];
    struct givp_ubwc_cfg ubwc;
    uint32_t off;
    uint32_t num_pkts;
    uint32_t init_pkt_id;
    uint32_t step;
    uint32_t i;
    int rc;

    if (!givp_ops_valid(ops) || !ring || !ring->initialized || !st) {
        return GIVP_ERR_ARG;
    }
    if (!st->hfi_ready) {
        return GIVP_ERR_STATE;
    }
    st->pas_step = GIVP_STEP_HFI_SYS_INIT;
    if (max_polls == 0u) {
        max_polls = GIVP_DEFAULT_HFI_POLLS;
    }

    if (ubwc_in) {
        ubwc = *ubwc_in;
    } else {
        ubwc.max_channels   = GIVP_SM8650_UBWC_MAX_CHANNELS;
        ubwc.mal_length     = GIVP_SM8650_UBWC_MAL_LENGTH;
        ubwc.hbb            = GIVP_SM8650_UBWC_HBB;
        ubwc.swzl_lvl1      = GIVP_SM8650_UBWC_SWZL_LVL1;
        ubwc.swzl_lvl2      = GIVP_SM8650_UBWC_SWZL_LVL2;
        ubwc.swzl_lvl3      = GIVP_SM8650_UBWC_SWZL_LVL3;
        ubwc.bank_spreading = GIVP_SM8650_UBWC_BANK_SPREAD;
        ubwc.enable         = 1u;
    }

    givp_memzero(tx_buf, sizeof(tx_buf));
    off = (uint32_t)sizeof(struct givp_hfi_header);
    num_pkts = 0u;
    init_pkt_id = ring->next_packet_id++;

    step = givp_hfi_append_u32_pkt(
        tx_buf, (uint32_t)sizeof(tx_buf), off,
        GIVP_HFI_CMD_INIT,
        GIVP_HFI_HOST_FLAGS_RESPONSE | GIVP_HFI_HOST_FLAGS_INTR | GIVP_HFI_HOST_FLAGS_NON_DISCARD,
        GIVP_HFI_PAYLOAD_U32, GIVP_HFI_PORT_NONE, init_pkt_id,
        1u, GIVP_HFI_VIDEO_ARCH_LX);
    if (step == 0u) {
        return GIVP_ERR_HFI_SYS_INIT;
    }
    off += step;
    ++num_pkts;

    if (ubwc.enable) {
        const uint32_t prop_types[7] = {
            GIVP_HFI_PROP_UBWC_MAX_CHANNELS,
            GIVP_HFI_PROP_UBWC_MAL_LENGTH,
            GIVP_HFI_PROP_UBWC_HBB,
            GIVP_HFI_PROP_UBWC_SWZL_LVL1,
            GIVP_HFI_PROP_UBWC_SWZL_LVL2,
            GIVP_HFI_PROP_UBWC_SWZL_LVL3,
            GIVP_HFI_PROP_UBWC_BANK_SPREAD
        };
        const uint32_t prop_vals[7] = {
            ubwc.max_channels,
            ubwc.mal_length,
            ubwc.hbb,
            ubwc.swzl_lvl1,
            ubwc.swzl_lvl2,
            ubwc.swzl_lvl3,
            ubwc.bank_spreading
        };
        for (i = 0u; i < 7u; ++i) {
            step = givp_hfi_append_u32_pkt(
                tx_buf, (uint32_t)sizeof(tx_buf), off,
                prop_types[i], GIVP_HFI_HOST_FLAGS_NONE,
                GIVP_HFI_PAYLOAD_U32, GIVP_HFI_PORT_NONE, ring->next_packet_id++,
                1u, prop_vals[i]);
            if (step == 0u) {
                return GIVP_ERR_HFI_SYS_INIT;
            }
            off += step;
            ++num_pkts;
        }
    }

    /* Fill 32-byte HFIv2 header (session_id = 0 for system packet). */
    givp_wr32(tx_buf + 0, off);
    givp_wr32(tx_buf + 4, 0u);
    givp_wr32(tx_buf + 8, ring->next_header_id++);
    givp_wr32(tx_buf + 28, num_pkts);

    rc = givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, off, st);
    if (rc != GIVP_OK) {
        return rc;
    }
    ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);

    /* Poll MSGQ for HFI_CMD_INIT response. */
    for (i = 0u; i < max_polls; ++i) {
        uint32_t rx_bytes;
        uint32_t intr_st;

        intr_st = ops->mmio_read32(ops->cookie, GIVP_REG_WRAPPER_INTR_STATUS);
        if ((intr_st & GIVP_WRAPPER_INTR_A2HWD_BIT) != 0u) {
            return GIVP_ERR_HFI_SYS_INIT;
        }
        if ((intr_st & GIVP_WRAPPER_INTR_A2HCPU_BIT) != 0u) {
            ops->mmio_write32(ops->cookie, GIVP_REG_CPU_CS_A2HSOFTINTCLR,
                              GIVP_A2HSOFTINTCLR_BIT);
        }

        rx_bytes = 0u;
        rc = givp_hfi_queue_read(ops, ring, GIVP_HFI_QID_MSG,
                                 rx_buf, (uint32_t)sizeof(rx_buf), &rx_bytes, st);
        if (rc == GIVP_OK && rx_bytes >= (uint32_t)sizeof(struct givp_hfi_header)) {
            uint32_t hdr_sz;
            uint32_t hdr_pkts;
            uint32_t p_off;
            uint32_t p_idx;

            hdr_sz   = givp_rd32(rx_buf + 0);
            hdr_pkts = givp_rd32(rx_buf + 28);
            p_off    = (uint32_t)sizeof(struct givp_hfi_header);
            if (hdr_sz > rx_bytes) {
                return GIVP_ERR_HFI_SYS_INIT;
            }
            for (p_idx = 0u; p_idx < hdr_pkts && p_off + 32u <= hdr_sz; ++p_idx) {
                uint32_t p_sz;
                uint32_t p_type;
                uint32_t p_flags;
                uint32_t p_id;

                p_sz    = givp_rd32(rx_buf + p_off + 0);
                p_type  = givp_rd32(rx_buf + p_off + 4);
                p_flags = givp_rd32(rx_buf + p_off + 8);
                p_id    = givp_rd32(rx_buf + p_off + 20);
                st->last_hfi_pkt_type = p_type;
                st->last_hfi_fw_flags = p_flags;
                if (p_sz < 32u || p_sz > hdr_sz - p_off) {
                    return GIVP_ERR_HFI_SYS_INIT;
                }
                if ((p_flags & GIVP_HFI_FW_FLAGS_SYS_ERROR) != 0u
                    || p_type == GIVP_HFI_SYS_ERROR_WD_TIMEOUT) {
                    return GIVP_ERR_HFI_SYS_INIT;
                }
                if (p_type == GIVP_HFI_CMD_INIT
                    && (p_id == init_pkt_id || p_id == 0u)
                    && (p_flags & GIVP_HFI_FW_FLAGS_SUCCESS) != 0u) {
                    st->hfi_sys_init_ack = 1u;
                    st->phase = GIVP_PHASE_SYS_READY;
                    return GIVP_OK;
                }
                p_off += p_sz;
            }
        }
        if (ops->delay_us(ops->cookie, GIVP_POLL_DELAY_US) != 0) {
            return GIVP_ERR_HFI_SYS_INIT;
        }
    }

    return GIVP_ERR_HFI_SYS_INIT;
}

/* Send `HFI_CMD_POWER_COLLAPSE` (`HFI_SYS_PC_PREP`) after verifying idle/WFI and
 * poll `CTRL_STATUS & PC_READY` + `WRAPPER_TZ_CPU_STATUS & WFI`. */
static inline int givp_hfi_sys_pc_prep(const struct givp_ops *ops,
                                       struct givp_hfi_ring *ring,
                                       struct givp_state *st,
                                       uint32_t max_polls)
{
    uint8_t tx_buf[64];
    uint32_t ctrl;
    uint32_t wfi;
    uint32_t step;
    uint32_t total;
    uint32_t i;
    int rc;

    if (!givp_ops_valid(ops) || !ring || !ring->initialized || !st) {
        return GIVP_ERR_ARG;
    }
    if (!st->hfi_sys_init_ack) {
        return GIVP_ERR_STATE;
    }
    if (max_polls == 0u) {
        max_polls = GIVP_DEFAULT_PC_POLLS;
    }

    ctrl = ops->mmio_read32(ops->cookie, GIVP_REG_CTRL_STATUS);
    st->ctrl_status = ctrl;
    if ((ctrl & GIVP_CTRL_STATUS_PC_READY) != 0u) {
        st->hfi_pc_ready = 1u;
        st->phase = GIVP_PHASE_PC_READY;
        return GIVP_OK;
    }

    wfi = ops->mmio_read32(ops->cookie, GIVP_REG_WRAPPER_TZ_CPU_STATUS);
    st->tz_cpu_status = wfi;
    if ((wfi & GIVP_TZ_CPU_STATUS_WFI_BIT) == 0u
        || (ctrl & GIVP_CTRL_STATUS_VCODEC_IDLE) == 0u) {
        return GIVP_ERR_HFI_PC_PREP;
    }

    givp_memzero(tx_buf, sizeof(tx_buf));
    step = givp_hfi_append_u32_pkt(
        tx_buf, (uint32_t)sizeof(tx_buf), (uint32_t)sizeof(struct givp_hfi_header),
        GIVP_HFI_CMD_POWER_COLLAPSE, GIVP_HFI_HOST_FLAGS_NONE,
        GIVP_HFI_PAYLOAD_NONE, GIVP_HFI_PORT_NONE, ring->next_packet_id++,
        0u, 0u);
    if (step == 0u) {
        return GIVP_ERR_HFI_PC_PREP;
    }
    total = (uint32_t)sizeof(struct givp_hfi_header) + step;
    givp_wr32(tx_buf + 0, total);
    givp_wr32(tx_buf + 4, 0u);
    givp_wr32(tx_buf + 8, ring->next_header_id++);
    givp_wr32(tx_buf + 28, 1u);

    rc = givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, total, st);
    if (rc != GIVP_OK) {
        return rc;
    }
    ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);

    for (i = 0u; i < max_polls; ++i) {
        ctrl = ops->mmio_read32(ops->cookie, GIVP_REG_CTRL_STATUS);
        wfi  = ops->mmio_read32(ops->cookie, GIVP_REG_WRAPPER_TZ_CPU_STATUS);
        st->ctrl_status = ctrl;
        st->tz_cpu_status = wfi;
        if ((ctrl & GIVP_CTRL_STATUS_PC_READY) != 0u
            && (wfi & GIVP_TZ_CPU_STATUS_WFI_BIT) != 0u) {
            st->hfi_pc_ready = 1u;
            st->phase = GIVP_PHASE_PC_READY;
            return GIVP_OK;
        }
        if (ops->delay_us(ops->cookie, GIVP_PC_POLL_DELAY_US) != 0) {
            return GIVP_ERR_HFI_PC_PREP;
        }
    }

    return GIVP_ERR_HFI_PC_PREP;
}

/* Query Iris v3.3 firmware build string via HFI_PROP_IMAGE_VERSION (0x03000001).
 * Matches mainline `iris_hfi_gen2_packet_image_version()` wire framing. */
static inline int givp_hfi_get_image_version(const struct givp_ops *ops,
                                             struct givp_hfi_ring *ring,
                                             struct givp_state *st,
                                             uint32_t max_polls)
{
    uint8_t tx_buf[64];
    uint8_t rx_buf[512];
    uint32_t req_id;
    uint32_t step;
    uint32_t total;
    uint32_t i;
    int rc;

    if (!givp_ops_valid(ops) || !ring || !ring->initialized || !st) {
        return GIVP_ERR_ARG;
    }
    if (!st->hfi_sys_init_ack) {
        return GIVP_ERR_STATE;
    }
    if (max_polls == 0u) {
        max_polls = GIVP_DEFAULT_HFI_POLLS;
    }

    givp_memzero(tx_buf, sizeof(tx_buf));
    req_id = ring->next_packet_id++;
    step = givp_hfi_append_u32_pkt(
        tx_buf, (uint32_t)sizeof(tx_buf), (uint32_t)sizeof(struct givp_hfi_header),
        GIVP_HFI_PROP_IMAGE_VERSION,
        GIVP_HFI_HOST_FLAGS_RESPONSE | GIVP_HFI_HOST_FLAGS_INTR | GIVP_HFI_HOST_FLAGS_GET_PROP,
        GIVP_HFI_PAYLOAD_NONE, GIVP_HFI_PORT_NONE, req_id,
        0u, 0u);
    if (step == 0u) {
        return GIVP_ERR_HFI_SYS_INIT;
    }
    total = (uint32_t)sizeof(struct givp_hfi_header) + step;
    givp_wr32(tx_buf + 0, total);
    givp_wr32(tx_buf + 4, 0u);
    givp_wr32(tx_buf + 8, ring->next_header_id++);
    givp_wr32(tx_buf + 28, 1u);

    rc = givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, total, st);
    if (rc != GIVP_OK) {
        return rc;
    }
    ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);

    for (i = 0u; i < max_polls; ++i) {
        uint32_t rx_bytes;
        uint32_t intr_st;

        intr_st = ops->mmio_read32(ops->cookie, GIVP_REG_WRAPPER_INTR_STATUS);
        if ((intr_st & GIVP_WRAPPER_INTR_A2HWD_BIT) != 0u) {
            return GIVP_ERR_HFI_SYS_INIT;
        }
        if ((intr_st & GIVP_WRAPPER_INTR_A2HCPU_BIT) != 0u) {
            ops->mmio_write32(ops->cookie, GIVP_REG_CPU_CS_A2HSOFTINTCLR,
                              GIVP_A2HSOFTINTCLR_BIT);
        }

        rx_bytes = 0u;
        rc = givp_hfi_queue_read(ops, ring, GIVP_HFI_QID_MSG,
                                 rx_buf, (uint32_t)sizeof(rx_buf), &rx_bytes, st);
        if (rc == GIVP_OK && rx_bytes >= (uint32_t)sizeof(struct givp_hfi_header)) {
            uint32_t hdr_sz;
            uint32_t hdr_pkts;
            uint32_t p_off;
            uint32_t p_idx;

            hdr_sz   = givp_rd32(rx_buf + 0);
            hdr_pkts = givp_rd32(rx_buf + 28);
            p_off    = (uint32_t)sizeof(struct givp_hfi_header);
            if (hdr_sz > rx_bytes) {
                return GIVP_ERR_HFI_SYS_INIT;
            }
            for (p_idx = 0u; p_idx < hdr_pkts && p_off + 32u <= hdr_sz; ++p_idx) {
                uint32_t p_sz;
                uint32_t p_type;
                uint32_t p_flags;

                p_sz    = givp_rd32(rx_buf + p_off + 0);
                p_type  = givp_rd32(rx_buf + p_off + 4);
                p_flags = givp_rd32(rx_buf + p_off + 8);
                st->last_hfi_pkt_type = p_type;
                st->last_hfi_fw_flags = p_flags;
                if (p_sz < 32u || p_sz > hdr_sz - p_off) {
                    return GIVP_ERR_HFI_SYS_INIT;
                }
                if ((p_flags & GIVP_HFI_FW_FLAGS_SYS_ERROR) != 0u) {
                    return GIVP_ERR_HFI_SYS_INIT;
                }
                if (p_type == GIVP_HFI_PROP_IMAGE_VERSION) {
                    uint32_t pay_len;
                    uint32_t out_n;
                    uint32_t j;
                    uint32_t pending_sep;

                    /* Qualcomm Iris firmware embeds leading/interior NUL bytes in
                     * HFI_PROP_IMAGE_VERSION (OnePlus venus_hfi_response.c). Skip
                     * leading/trailing NULs and collapse interior NULs to '/'. */
                    pay_len = p_sz - 32u;
                    if (pay_len >= GIVP_FW_VERSION_STR_MAX) {
                        pay_len = GIVP_FW_VERSION_STR_MAX - 1u;
                    }
                    givp_memzero(st->fw_image_version, sizeof(st->fw_image_version));
                    out_n = 0u;
                    pending_sep = 0u;
                    for (j = 0u; j < pay_len && out_n + 1u < GIVP_FW_VERSION_STR_MAX; ++j) {
                        uint8_t ch;
                        ch = rx_buf[p_off + 32u + j];
                        if (ch == 0u || ch == (uint8_t)' ') {
                            if (out_n > 0u) {
                                pending_sep = 1u;
                            }
                            continue;
                        }
                        if (pending_sep && out_n + 2u < GIVP_FW_VERSION_STR_MAX) {
                            st->fw_image_version[out_n++] = '/';
                        }
                        pending_sep = 0u;
                        if (ch >= 0x21u && ch <= 0x7eu) {
                            st->fw_image_version[out_n++] = (char)ch;
                        } else {
                            st->fw_image_version[out_n++] = '_';
                        }
                    }
                    st->fw_image_version[out_n] = '\0';
                    st->hfi_image_ver_ok = 1u;
                    return GIVP_OK;
                }
                p_off += p_sz;
            }
        }
        if (ops->delay_us(ops->cookie, GIVP_POLL_DELAY_US) != 0) {
            return GIVP_ERR_HFI_SYS_INIT;
        }
    }

    return GIVP_ERR_HFI_SYS_INIT;
}

/* Complete end-to-end Iris v3.3 bring-up with automatic PAS_SHUTDOWN(9) rollback
 * if queue setup, firmware boot, or HFI_CMD_INIT fails. */
static inline int givp_cold_boot_and_init(const struct givp_ops *ops,
                                          struct givp_state *st,
                                          struct givp_hfi_ring *ring,
                                          const void *pack_data, size_t pack_bytes,
                                          const uint8_t expected_pack_sha256[32],
                                          const struct givp_mem_policy *policy,
                                          const struct givp_ubwc_cfg *ubwc_cfg)
{
    int rc;

    if (!st || !ring) {
        return GIVP_ERR_ARG;
    }
    rc = givp_pas_boot(ops, st, pack_data, pack_bytes, expected_pack_sha256, policy);
    if (rc != GIVP_OK) {
        return rc;
    }

    rc = givp_scm_mem_protect_video_var(ops, st,
                                        GIVP_CP_START_SM8650,
                                        GIVP_CP_SIZE_SM8650,
                                        GIVP_CP_NONPIXEL_START_SM8650,
                                        GIVP_CP_NONPIXEL_SIZE_SM8650);
    if (rc != GIVP_OK) {
        uint64_t saved_sec;
        saved_sec = st->last_secure_result;
        givp_record_scm_failure(st);
        (void)givp_pas_shutdown(ops, st);
        if (saved_sec != 0u) {
            st->last_secure_result = saved_sec;
        }
        st->phase = GIVP_PHASE_FAILED;
        st->result = (uint32_t)rc;
        return rc;
    }

    rc = givp_hfi_init_queues(ops, policy, ring, st);
    if (rc != GIVP_OK) {
        (void)givp_pas_shutdown(ops, st);
        st->phase = GIVP_PHASE_FAILED;
        st->result = (uint32_t)rc;
        return rc;
    }

    rc = givp_hfi_boot_firmware(ops, ring, st, GIVP_DEFAULT_BOOT_POLLS);
    if (rc != GIVP_OK) {
        (void)givp_pas_shutdown(ops, st);
        st->phase = GIVP_PHASE_FAILED;
        st->result = (uint32_t)rc;
        return rc;
    }

    rc = givp_hfi_sys_init(ops, ring, ubwc_cfg, st, GIVP_DEFAULT_HFI_POLLS);
    if (rc != GIVP_OK) {
        (void)givp_pas_shutdown(ops, st);
        st->phase = GIVP_PHASE_FAILED;
        st->result = (uint32_t)rc;
        return rc;
    }

    st->result = GIVP_OK;
    return GIVP_OK;
}

/* ==========================================================================
 * 8b. HFIv2 Gen2 H.264 Decode Session Lifecycle (OPEN -> Props -> CLOSE)
 * ==========================================================================
 * Wire format verified verbatim from mainline Linux
 * drivers/media/platform/qcom/iris/{iris_hfi_gen2_defines.h,
 * iris_hfi_common.h, iris_hfi_gen2_command.c}.
 *
 * Strictly opt-in / explicit: ZERO automatic boot execution. On hardware,
 * callers must gate invocation behind `giulia_debug=1` and terminal command
 * `vpu.session.h264` after a verified `SYS_INIT` handshake.
 */

static inline uint32_t givp_hfi_append_pkt_bytes(uint8_t *buf, uint32_t buf_cap,
                                                 uint32_t offset,
                                                 uint32_t pkt_type, uint32_t flags,
                                                 uint32_t payload_info, uint32_t port,
                                                 uint32_t pkt_id,
                                                 const uint8_t *payload,
                                                 uint32_t payload_bytes)
{
    uint32_t pkt_sz;

    if ((payload_bytes & 3u) != 0u || (payload_bytes > 0u && !payload)) {
        return 0u;
    }
    if (payload_bytes > UINT32_C(0x10000)) {
        return 0u;
    }
    pkt_sz = (uint32_t)sizeof(struct givp_hfi_packet_hdr) + payload_bytes;
    if (offset > buf_cap || pkt_sz > buf_cap - offset) {
        return 0u;
    }
    givp_memzero(buf + offset, (size_t)pkt_sz);
    givp_wr32(buf + offset + 0, pkt_sz);
    givp_wr32(buf + offset + 4, pkt_type);
    givp_wr32(buf + offset + 8, flags);
    givp_wr32(buf + offset + 12, payload_info);
    givp_wr32(buf + offset + 16, port);
    givp_wr32(buf + offset + 20, pkt_id);
    if (payload_bytes > 0u) {
        givp_memcpy(buf + offset + 32, payload, (size_t)payload_bytes);
    }
    return pkt_sz;
}

static inline uint32_t givp_hfi_capture_sfr_msg(const struct givp_hfi_ring *ring,
                                                char out[GIVP_FW_VERSION_STR_MAX])
{
    uint32_t avail;
    uint32_t limit;
    uint32_t i;
    uint32_t out_n;
    const volatile uint8_t *vp;

    if (!out) {
        return 0u;
    }
    givp_memzero(out, (size_t)GIVP_FW_VERSION_STR_MAX);
    if (!ring || !ring->sfr_va) {
        return 0u;
    }
    /* First 4 bytes of SFR page hold buffer size (GIVP_HFI_SFR_BYTES); text follows. */
    avail = GIVP_HFI_SFR_BYTES - 4u;
    limit = GIVP_FW_VERSION_STR_MAX - 1u;
    if (avail < limit) {
        limit = avail;
    }
    vp = (const volatile uint8_t *)(ring->sfr_va + 4u);
    out_n = 0u;
    for (i = 0u; i < limit; ++i) {
        uint8_t ch;
        ch = givp_dma_load8(vp + i);
        if (ch == 0u) {
            break;
        }
        if (ch >= 0x20u && ch <= 0x7eu) {
            out[out_n++] = (char)ch;
        } else {
            out[out_n++] = '.';
        }
    }
    while (out_n > 0u && out[out_n - 1u] == ' ') {
        --out_n;
    }
    out[out_n] = '\0';
    return (out_n > 0u) ? 1u : 0u;
}

/* Build HFIv2 Gen2 HFI_CMD_OPEN packet (hdr.session_id == 0, payload[0] == sid). */
static inline uint32_t givp_hfi_session_build_open_pkt(uint8_t *buf, uint32_t buf_cap,
                                                       uint32_t header_id,
                                                       uint32_t packet_id,
                                                       uint32_t session_id)
{
    uint32_t hdr_sz;
    uint32_t step;
    uint32_t total;

    if (!buf || session_id == 0u) {
        return 0u;
    }
    hdr_sz = (uint32_t)sizeof(struct givp_hfi_header);
    if (buf_cap < hdr_sz + 36u) {
        return 0u;
    }
    givp_memzero(buf, (size_t)(hdr_sz + 36u));
    step = givp_hfi_append_u32_pkt(
        buf, buf_cap, hdr_sz,
        GIVP_HFI_CMD_OPEN,
        GIVP_HFI_HOST_FLAGS_RESPONSE | GIVP_HFI_HOST_FLAGS_INTR,
        GIVP_HFI_PAYLOAD_U32,
        GIVP_HFI_PORT_NONE,
        packet_id,
        1u, session_id);
    if (step == 0u) {
        return 0u;
    }
    total = hdr_sz + step;
    givp_wr32(buf + 0, total);
    givp_wr32(buf + 4, 0u); /* HFI_CMD_OPEN envelope session_id MUST be 0. */
    givp_wr32(buf + 8, header_id);
    givp_wr32(buf + 28, 1u);
    return total;
}

/* Build HFI_PROP_CODEC session property packet. */
static inline uint32_t givp_hfi_session_build_codec_pkt(uint8_t *buf, uint32_t buf_cap,
                                                        uint32_t header_id,
                                                        uint32_t packet_id,
                                                        uint32_t session_id,
                                                        uint32_t codec)
{
    uint32_t hdr_sz;
    uint32_t step;
    uint32_t total;

    if (!buf || session_id == 0u || codec == 0u) {
        return 0u;
    }
    hdr_sz = (uint32_t)sizeof(struct givp_hfi_header);
    if (buf_cap < hdr_sz + 36u) {
        return 0u;
    }
    givp_memzero(buf, (size_t)(hdr_sz + 36u));
    step = givp_hfi_append_u32_pkt(
        buf, buf_cap, hdr_sz,
        GIVP_HFI_PROP_CODEC,
        GIVP_HFI_HOST_FLAGS_NONE,
        GIVP_HFI_PAYLOAD_U32_ENUM,
        GIVP_HFI_PORT_NONE,
        packet_id,
        1u, codec);
    if (step == 0u) {
        return 0u;
    }
    total = hdr_sz + step;
    givp_wr32(buf + 0, total);
    givp_wr32(buf + 4, session_id);
    givp_wr32(buf + 8, header_id);
    givp_wr32(buf + 28, 1u);
    return total;
}

/* Build HFI_PROP_DEC_DEFAULT_HEADER packet (default_header = 0 on BITSTREAM port). */
static inline uint32_t givp_hfi_session_build_default_hdr_pkt(uint8_t *buf, uint32_t buf_cap,
                                                              uint32_t header_id,
                                                              uint32_t packet_id,
                                                              uint32_t session_id)
{
    uint32_t hdr_sz;
    uint32_t step;
    uint32_t total;

    if (!buf || session_id == 0u) {
        return 0u;
    }
    hdr_sz = (uint32_t)sizeof(struct givp_hfi_header);
    if (buf_cap < hdr_sz + 36u) {
        return 0u;
    }
    givp_memzero(buf, (size_t)(hdr_sz + 36u));
    step = givp_hfi_append_u32_pkt(
        buf, buf_cap, hdr_sz,
        GIVP_HFI_PROP_DEC_DEFAULT_HDR,
        GIVP_HFI_HOST_FLAGS_NONE,
        GIVP_HFI_PAYLOAD_U32,
        GIVP_HFI_PORT_BITSTREAM,
        packet_id,
        1u, 0u);
    if (step == 0u) {
        return 0u;
    }
    total = hdr_sz + step;
    givp_wr32(buf + 0, total);
    givp_wr32(buf + 4, session_id);
    givp_wr32(buf + 8, header_id);
    givp_wr32(buf + 28, 1u);
    return total;
}

/* Build minimal safe H.264 decoder property bundle:
 *  1. HFI_PROP_BITSTREAM_RESOLUTION (port=BITSTREAM, PAYLOAD_U32, aligned16 w<<16|h)
 *  2. HFI_PROP_COLOR_FORMAT (port=RAW, PAYLOAD_U32_ENUM)
 *  3. HFI_PROP_LINEAR_STRIDE_SCANLINE (port=RAW, PAYLOAD_64_PACKED) for NV12/P010. */
static inline uint32_t givp_hfi_session_build_h264_props_pkts(uint8_t *buf, uint32_t buf_cap,
                                                              uint32_t header_id,
                                                              uint32_t *next_pkt_id,
                                                              uint32_t session_id,
                                                              uint32_t width,
                                                              uint32_t height,
                                                              uint32_t color_format)
{
    uint32_t off;
    uint32_t num_pkts;
    uint32_t step;
    uint32_t align_w;
    uint32_t align_h;
    uint32_t packed_res;
    uint32_t pid;
    uint8_t stride_pay[8];

    if (!buf || !next_pkt_id || session_id == 0u
        || width == 0u || height == 0u || width > 8192u || height > 8192u) {
        return 0u;
    }
    off = (uint32_t)sizeof(struct givp_hfi_header);
    if (buf_cap < off) {
        return 0u;
    }
    givp_memzero(buf, (size_t)off);
    num_pkts = 0u;

    align_w = givp_align_up_u32(width, 16u);
    align_h = givp_align_up_u32(height, 16u);
    packed_res = ((align_w & UINT32_C(0xffff)) << 16u) | (align_h & UINT32_C(0xffff));

    pid = (*next_pkt_id)++;
    step = givp_hfi_append_u32_pkt(
        buf, buf_cap, off,
        GIVP_HFI_PROP_BITSTREAM_RES,
        GIVP_HFI_HOST_FLAGS_NONE,
        GIVP_HFI_PAYLOAD_U32,
        GIVP_HFI_PORT_BITSTREAM,
        pid, 1u, packed_res);
    if (step == 0u) {
        return 0u;
    }
    off += step;
    ++num_pkts;

    pid = (*next_pkt_id)++;
    step = givp_hfi_append_u32_pkt(
        buf, buf_cap, off,
        GIVP_HFI_PROP_COLOR_FORMAT,
        GIVP_HFI_HOST_FLAGS_NONE,
        GIVP_HFI_PAYLOAD_U32_ENUM,
        GIVP_HFI_PORT_RAW,
        pid, 1u, color_format);
    if (step == 0u) {
        return 0u;
    }
    off += step;
    ++num_pkts;

    if (color_format == GIVP_HFI_COLOR_FMT_NV12
        || color_format == GIVP_HFI_COLOR_FMT_P010) {
        uint32_t y_word;
        uint32_t uv_word;

        y_word  = ((width & UINT32_C(0xffff)) << 16u) | (height & UINT32_C(0xffff));
        uv_word = ((width & UINT32_C(0xffff)) << 16u) | ((height / 2u) & UINT32_C(0xffff));
        givp_wr32(stride_pay + 0, y_word);
        givp_wr32(stride_pay + 4, uv_word);

        pid = (*next_pkt_id)++;
        step = givp_hfi_append_pkt_bytes(
            buf, buf_cap, off,
            GIVP_HFI_PROP_LINEAR_STRIDE_SL,
            GIVP_HFI_HOST_FLAGS_NONE,
            GIVP_HFI_PAYLOAD_64_PACKED,
            GIVP_HFI_PORT_RAW,
            pid, stride_pay, 8u);
        if (step == 0u) {
            return 0u;
        }
        off += step;
        ++num_pkts;
    }

    givp_wr32(buf + 0, off);
    givp_wr32(buf + 4, session_id);
    givp_wr32(buf + 8, header_id);
    givp_wr32(buf + 28, num_pkts);
    return off;
}

/* Build HFIv2 Gen2 HFI_CMD_CLOSE packet (NON_DISCARDABLE | RESPONSE | INTR). */
static inline uint32_t givp_hfi_session_build_close_pkt(uint8_t *buf, uint32_t buf_cap,
                                                        uint32_t header_id,
                                                        uint32_t packet_id,
                                                        uint32_t session_id)
{
    uint32_t hdr_sz;
    uint32_t step;
    uint32_t total;

    if (!buf || session_id == 0u) {
        return 0u;
    }
    hdr_sz = (uint32_t)sizeof(struct givp_hfi_header);
    if (buf_cap < hdr_sz + 32u) {
        return 0u;
    }
    givp_memzero(buf, (size_t)(hdr_sz + 32u));
    step = givp_hfi_append_u32_pkt(
        buf, buf_cap, hdr_sz,
        GIVP_HFI_CMD_CLOSE,
        GIVP_HFI_HOST_FLAGS_RESPONSE | GIVP_HFI_HOST_FLAGS_INTR | GIVP_HFI_HOST_FLAGS_NON_DISCARD,
        GIVP_HFI_PAYLOAD_NONE,
        GIVP_HFI_PORT_NONE,
        packet_id,
        0u, 0u);
    if (step == 0u) {
        return 0u;
    }
    total = hdr_sz + step;
    givp_wr32(buf + 0, total);
    givp_wr32(buf + 4, session_id);
    givp_wr32(buf + 8, header_id);
    givp_wr32(buf + 28, 1u);
    return total;
}

/* Parse an HFIv2 Gen2 MSGQ envelope looking for expected ACK or session/sys error.
 * Returns: 1 = matched ACK, -1 = firmware/malformed error, 0 = continue polling. */
static inline int givp_hfi_parse_session_response(const uint8_t *rx_buf, uint32_t rx_bytes,
                                                  uint32_t expect_pkt_type,
                                                  uint32_t expect_pkt_id,
                                                  uint32_t expect_session_id,
                                                  struct givp_hfi_pkt_rx_info *out)
{
    uint32_t hdr_sz;
    uint32_t hdr_sid;
    uint32_t hdr_pkts;
    uint32_t p_off;
    uint32_t p_idx;
    uint32_t hdr_min;

    if (!rx_buf || !out) {
        return -1;
    }
    givp_memzero(out, sizeof(*out));
    hdr_min = (uint32_t)sizeof(struct givp_hfi_header);
    if (rx_bytes < hdr_min || (rx_bytes & 3u) != 0u) {
        return -1;
    }
    hdr_sz   = givp_rd32(rx_buf + 0);
    hdr_sid  = givp_rd32(rx_buf + 4);
    hdr_pkts = givp_rd32(rx_buf + 28);
    if (hdr_sz < hdr_min || hdr_sz > rx_bytes || (hdr_sz & 3u) != 0u) {
        return -1;
    }
    out->hdr_session_id = hdr_sid;
    p_off = hdr_min;

    for (p_idx = 0u; p_idx < hdr_pkts && p_off + 32u <= hdr_sz; ++p_idx) {
        uint32_t p_sz;
        uint32_t p_type;
        uint32_t p_flags;
        uint32_t p_id;
        uint32_t type_is_sess_err;
        uint32_t type_is_sys_err;

        p_sz    = givp_rd32(rx_buf + p_off + 0);
        p_type  = givp_rd32(rx_buf + p_off + 4);
        p_flags = givp_rd32(rx_buf + p_off + 8);
        p_id    = givp_rd32(rx_buf + p_off + 20);
        if (p_sz < 32u || p_sz > hdr_sz - p_off || (p_sz & 3u) != 0u) {
            return -1;
        }
        out->pkt_size  = p_sz;
        out->pkt_type  = p_type;
        out->pkt_flags = p_flags;
        out->pkt_id    = p_id;

        type_is_sys_err = (p_type >= GIVP_HFI_SYSTEM_ERROR_BEGIN
                           && p_type <= GIVP_HFI_SYSTEM_ERROR_END) ? 1u : 0u;
        if ((p_flags & GIVP_HFI_FW_FLAGS_SYS_ERROR) != 0u || type_is_sys_err) {
            out->is_sys_err = 1u;
            out->fw_err_code = type_is_sys_err ? p_type : ((p_sz >= 36u) ? givp_rd32(rx_buf + p_off + 32u) : p_type);
            return -1;
        }

        type_is_sess_err = (p_type >= GIVP_HFI_SESSION_ERROR_BEGIN
                            && p_type <= GIVP_HFI_SESSION_ERROR_END) ? 1u : 0u;
        if ((p_flags & GIVP_HFI_FW_FLAGS_SESS_ERROR) != 0u || type_is_sess_err) {
            out->is_sess_err = 1u;
            if (type_is_sess_err) {
                out->fw_err_code = p_type;
            } else if (p_sz >= 36u) {
                out->fw_err_code = givp_rd32(rx_buf + p_off + 32u);
            } else {
                out->fw_err_code = p_flags;
            }
            return -1;
        }

        if (p_type == expect_pkt_type
            && (p_id == expect_pkt_id || p_id == 0u)
            && (p_flags & GIVP_HFI_FW_FLAGS_SUCCESS) != 0u
            && (expect_session_id == 0u || hdr_sid == 0u || hdr_sid == expect_session_id)) {
            out->matched_ack = 1u;
            return 1;
        }
        p_off += p_sz;
    }

    return 0;
}

static inline int givp_hfi_session_wait_ack(const struct givp_ops *ops,
                                            struct givp_hfi_ring *ring,
                                            struct givp_state *st,
                                            uint32_t expect_pkt_type,
                                            uint32_t expect_pkt_id,
                                            uint32_t expect_session_id,
                                            uint32_t max_polls,
                                            struct givp_hfi_pkt_rx_info *rx_info,
                                            uint32_t *out_polls,
                                            struct givp_hfi_session_result *res)
{
    uint8_t rx_buf[GIVP_HFI_SESS_MSG_CAP];
    uint32_t i;

    if (out_polls) {
        *out_polls = 0u;
    }
    if (rx_info) {
        givp_memzero(rx_info, sizeof(*rx_info));
    }
    for (i = 0u; i < max_polls; ++i) {
        uint32_t intr_st;
        uint32_t rx_bytes;
        uint32_t step_us;
        int qrc;

        if (out_polls) {
            *out_polls = i + 1u;
        }
        intr_st = ops->mmio_read32(ops->cookie, GIVP_REG_WRAPPER_INTR_STATUS);
        if ((intr_st & GIVP_WRAPPER_INTR_A2HWD_BIT) != 0u) {
            if (res) {
                res->fw_err_code = GIVP_HFI_SYS_ERROR_WD_TIMEOUT;
                res->sfr_captured = givp_hfi_capture_sfr_msg(ring, res->sfr_msg);
            }
            return GIVP_ERR_HFI_SESS_FW_ERR;
        }
        if ((intr_st & GIVP_WRAPPER_INTR_A2HCPU_BIT) != 0u) {
            ops->mmio_write32(ops->cookie, GIVP_REG_CPU_CS_A2HSOFTINTCLR,
                              GIVP_A2HSOFTINTCLR_BIT);
        }

        rx_bytes = 0u;
        qrc = givp_hfi_queue_read(ops, ring, GIVP_HFI_QID_MSG,
                                  rx_buf, (uint32_t)sizeof(rx_buf), &rx_bytes, st);
        if (qrc == GIVP_OK && rx_bytes >= (uint32_t)sizeof(struct givp_hfi_header)) {
            struct givp_hfi_pkt_rx_info info;
            int prc;

            prc = givp_hfi_parse_session_response(rx_buf, rx_bytes,
                                                  expect_pkt_type, expect_pkt_id,
                                                  expect_session_id, &info);
            st->last_hfi_pkt_type = info.pkt_type;
            st->last_hfi_fw_flags = info.pkt_flags;
            if (rx_info) {
                *rx_info = info;
            }
            if (res) {
                res->fw_session_id = info.hdr_session_id;
                res->fw_flags      = info.pkt_flags;
                res->last_pkt_type = info.pkt_type;
                res->last_pkt_size = info.pkt_size;
                if (info.fw_err_code != 0u) {
                    res->fw_err_code = info.fw_err_code;
                }
            }
            if (prc > 0) {
                return GIVP_OK;
            }
            if (prc < 0) {
                if (res) {
                    res->sfr_captured = givp_hfi_capture_sfr_msg(ring, res->sfr_msg);
                }
                return GIVP_ERR_HFI_SESS_FW_ERR;
            }
        }

        /* Fast poll (50 us) for first 10 ms, then yield (1 ms) matching Wave 17 XO boot. */
        step_us = (i < UINT32_C(200)) ? GIVP_POLL_DELAY_US : UINT32_C(1000);
        if (ops->delay_us(ops->cookie, step_us) != 0) {
            if (res) {
                res->sfr_captured = givp_hfi_capture_sfr_msg(ring, res->sfr_msg);
            }
            return GIVP_ERR_HFI_SESS_TMO;
        }
    }
    if (res) {
        res->sfr_captured = givp_hfi_capture_sfr_msg(ring, res->sfr_msg);
    }
    return GIVP_ERR_HFI_SESS_TMO;
}

static inline int givp_hfi_session_open(const struct givp_ops *ops,
                                        struct givp_hfi_ring *ring,
                                        struct givp_state *st,
                                        uint32_t session_id,
                                        uint32_t codec,
                                        uint32_t max_polls,
                                        struct givp_hfi_session_result *res)
{
    uint8_t tx_buf[96];
    struct givp_hfi_pkt_rx_info rx_info;
    uint32_t pkt_id;
    uint32_t pkt_bytes;
    int rc;

    if (!givp_ops_valid(ops) || !ring || !ring->initialized || !st || session_id == 0u) {
        return GIVP_ERR_ARG;
    }
    if (!st->hfi_sys_init_ack) {
        return GIVP_ERR_STATE;
    }
    if (codec == 0u) {
        codec = GIVP_HFI_CODEC_DECODE_AVC;
    }
    if (max_polls == 0u) {
        max_polls = GIVP_DEFAULT_SESS_POLLS;
    }
    st->pas_step = GIVP_STEP_HFI_SESS_OPEN;

    pkt_id = ring->next_packet_id++;
    pkt_bytes = givp_hfi_session_build_open_pkt(tx_buf, (uint32_t)sizeof(tx_buf),
                                                ring->next_header_id++, pkt_id, session_id);
    if (pkt_bytes == 0u) {
        return GIVP_ERR_HFI_SESS_OPEN;
    }
    rc = givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, pkt_bytes, st);
    if (rc != GIVP_OK) {
        return rc;
    }
    ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);

    rc = givp_hfi_session_wait_ack(ops, ring, st,
                                   GIVP_HFI_CMD_OPEN, pkt_id, session_id,
                                   max_polls, &rx_info,
                                   res ? &res->open_polls : NULL, res);
    if (rc != GIVP_OK) {
        return rc;
    }
    if (res) {
        res->open_acked = 1u;
    }

    /* Upstream iris_hfi_gen2_session_open(): immediately follow with CODEC + DEFAULT_HEADER. */
    pkt_bytes = givp_hfi_session_build_codec_pkt(tx_buf, (uint32_t)sizeof(tx_buf),
                                                 ring->next_header_id++,
                                                 ring->next_packet_id++,
                                                 session_id, codec);
    if (pkt_bytes == 0u) {
        return GIVP_ERR_HFI_SESS_OPEN;
    }
    rc = givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, pkt_bytes, st);
    if (rc != GIVP_OK) {
        return rc;
    }
    ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);

    if (codec == GIVP_HFI_CODEC_DECODE_AVC || codec == GIVP_HFI_CODEC_DECODE_HEVC
        || codec == GIVP_HFI_CODEC_DECODE_VP9 || codec == GIVP_HFI_CODEC_DECODE_AV1) {
        pkt_bytes = givp_hfi_session_build_default_hdr_pkt(tx_buf, (uint32_t)sizeof(tx_buf),
                                                           ring->next_header_id++,
                                                           ring->next_packet_id++,
                                                           session_id);
        if (pkt_bytes == 0u) {
            return GIVP_ERR_HFI_SESS_OPEN;
        }
        rc = givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, pkt_bytes, st);
        if (rc != GIVP_OK) {
            return rc;
        }
        ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);
    }

    return GIVP_OK;
}

static inline int givp_hfi_session_set_h264_props(const struct givp_ops *ops,
                                                  struct givp_hfi_ring *ring,
                                                  struct givp_state *st,
                                                  uint32_t session_id,
                                                  uint32_t width,
                                                  uint32_t height,
                                                  uint32_t color_format)
{
    uint8_t tx_buf[192];
    uint32_t pkt_bytes;
    int rc;

    if (!givp_ops_valid(ops) || !ring || !ring->initialized || !st || session_id == 0u) {
        return GIVP_ERR_ARG;
    }
    if (!st->hfi_sys_init_ack) {
        return GIVP_ERR_STATE;
    }
    st->pas_step = GIVP_STEP_HFI_SESS_PROPS;
    pkt_bytes = givp_hfi_session_build_h264_props_pkts(tx_buf, (uint32_t)sizeof(tx_buf),
                                                       ring->next_header_id++,
                                                       &ring->next_packet_id,
                                                       session_id, width, height, color_format);
    if (pkt_bytes == 0u) {
        return GIVP_ERR_HFI_SESS_PROPS;
    }
    rc = givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, pkt_bytes, st);
    if (rc != GIVP_OK) {
        return rc;
    }
    ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);
    return GIVP_OK;
}

static inline int givp_hfi_session_close(const struct givp_ops *ops,
                                         struct givp_hfi_ring *ring,
                                         struct givp_state *st,
                                         uint32_t session_id,
                                         uint32_t max_polls,
                                         struct givp_hfi_session_result *res)
{
    uint8_t tx_buf[96];
    struct givp_hfi_pkt_rx_info rx_info;
    uint32_t pkt_id;
    uint32_t pkt_bytes;
    int rc;

    if (!givp_ops_valid(ops) || !ring || !ring->initialized || !st || session_id == 0u) {
        return GIVP_ERR_ARG;
    }
    if (!st->hfi_sys_init_ack) {
        return GIVP_ERR_STATE;
    }
    if (max_polls == 0u) {
        max_polls = GIVP_DEFAULT_SESS_POLLS;
    }
    st->pas_step = GIVP_STEP_HFI_SESS_CLOSE;

    pkt_id = ring->next_packet_id++;
    pkt_bytes = givp_hfi_session_build_close_pkt(tx_buf, (uint32_t)sizeof(tx_buf),
                                                 ring->next_header_id++, pkt_id, session_id);
    if (pkt_bytes == 0u) {
        return GIVP_ERR_HFI_SESS_CLOSE;
    }
    rc = givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, pkt_bytes, st);
    if (rc != GIVP_OK) {
        return rc;
    }
    ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);

    rc = givp_hfi_session_wait_ack(ops, ring, st,
                                   GIVP_HFI_CMD_CLOSE, pkt_id, session_id,
                                   max_polls, &rx_info,
                                   res ? &res->close_polls : NULL, res);
    if (rc != GIVP_OK) {
        return rc;
    }
    if (res) {
        res->close_acked = 1u;
    }
    return GIVP_OK;
}

/* ==========================================================================
 * 9. Freestanding Zero-FP Status Formatter (`giulia_iris_vpu_format_status`)
 * ========================================================================== */

static inline const char *givp_phase_name(uint32_t phase)
{
    switch (phase) {
    case GIVP_PHASE_IDLE:       return "idle";
    case GIVP_PHASE_VALIDATED:  return "validated";
    case GIVP_PHASE_PAS_PROBED: return "pas-probed";
    case GIVP_PHASE_MDT_LOADED: return "mdt-loaded";
    case GIVP_PHASE_MEM_SETUP:  return "mem-setup";
    case GIVP_PHASE_SEG_LOADED: return "seg-loaded";
    case GIVP_PHASE_AUTH_RESET: return "auth-reset";
    case GIVP_PHASE_HFI_BOOTED: return "hfi-booted";
    case GIVP_PHASE_SYS_READY:  return "sys-ready";
    case GIVP_PHASE_PC_READY:   return "pc-ready";
    case GIVP_PHASE_SHUTDOWN:   return "shutdown";
    case GIVP_PHASE_FAILED:     return "failed";
    default:                    return "unknown";
    }
}

static inline const char *givp_result_name(uint32_t rc)
{
    switch (rc) {
    case GIVP_OK:                  return "ok";
    case GIVP_ERR_ARG:             return "err-arg";
    case GIVP_ERR_PACK:            return "err-pack";
    case GIVP_ERR_SHA256:          return "err-sha256";
    case GIVP_ERR_PIN:             return "err-pin";
    case GIVP_ERR_OVERLAP:         return "err-overlap";
    case GIVP_ERR_PREREQ:          return "err-prereq";
    case GIVP_ERR_METADATA:        return "err-metadata";
    case GIVP_ERR_SCM_TRANSPORT:   return "err-scm-tx";
    case GIVP_ERR_SCM_UNSUPPORTED: return "err-scm-unsup";
    case GIVP_ERR_SCM_SECURE:      return "err-scm-sec";
    case GIVP_ERR_WC_COPY:         return "err-wc-copy";
    case GIVP_ERR_CACHE_CLEAN:     return "err-cache";
    case GIVP_ERR_HFI_QUEUE:       return "err-hfi-q";
    case GIVP_ERR_HFI_BOOT_FATAL:  return "err-hfi-fatal";
    case GIVP_ERR_HFI_BOOT_TMO:    return "err-hfi-tmo";
    case GIVP_ERR_HFI_SYS_INIT:    return "err-hfi-init";
    case GIVP_ERR_HFI_PC_PREP:     return "err-hfi-pc";
    case GIVP_ERR_QUARANTINED:     return "quarantined";
    case GIVP_ERR_STATE:           return "err-state";
    case GIVP_ERR_HFI_SESS_OPEN:   return "err-sess-open";
    case GIVP_ERR_HFI_SESS_PROPS:  return "err-sess-props";
    case GIVP_ERR_HFI_SESS_CLOSE:  return "err-sess-close";
    case GIVP_ERR_HFI_SESS_FW_ERR: return "err-sess-fw";
    case GIVP_ERR_HFI_SESS_TMO:    return "err-sess-tmo";
    case GIVP_ERR_HFI_SESS_START:  return "err-sess-start";
    case GIVP_ERR_HFI_SESS_BUF:    return "err-sess-buf";
    case GIVP_ERR_HFI_SESS_STOP:   return "err-sess-stop";
    default:                       return "err-unknown";
    }
}

static inline void givp_fmt_str(char *buf, size_t cap, size_t *pos, const char *s)
{
    size_t i;

    if (!buf || cap == 0u || !pos || !s) {
        return;
    }
    i = 0u;
    while (s[i] != '\0' && *pos + 1u < cap) {
        buf[*pos] = s[i];
        ++(*pos);
        ++i;
    }
}

static inline void givp_fmt_u64(char *buf, size_t cap, size_t *pos, uint64_t val)
{
    char tmp[24];
    size_t n;

    n = 0u;
    if (val == 0u) {
        tmp[n++] = '0';
    } else {
        while (val > 0u && n < sizeof(tmp)) {
            tmp[n++] = (char)('0' + (val % 10u));
            val /= 10u;
        }
    }
    while (n > 0u && *pos + 1u < cap) {
        buf[*pos] = tmp[--n];
        ++(*pos);
    }
}

static inline void givp_fmt_hex32(char *buf, size_t cap, size_t *pos, uint32_t val)
{
    static const char k_hex[16] = {
        '0', '1', '2', '3', '4', '5', '6', '7',
        '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'
    };
    char tmp[8];
    size_t n;

    givp_fmt_str(buf, cap, pos, "0x");
    n = 0u;
    if (val == 0u) {
        tmp[n++] = '0';
    } else {
        while (val > 0u && n < sizeof(tmp)) {
            tmp[n++] = k_hex[val & UINT32_C(0xf)];
            val >>= 4u;
        }
    }
    while (n > 0u && *pos + 1u < cap) {
        buf[*pos] = tmp[--n];
        ++(*pos);
    }
}

static inline size_t giulia_iris_vpu_format_status(const struct givp_state *st,
                                                   char *buf, size_t cap)
{
    size_t pos;

    if (!buf || cap == 0u) {
        return 0u;
    }
    pos = 0u;
    if (!st) {
        givp_fmt_str(buf, cap, &pos, "GIULIA IRIS VPU: state=null");
        buf[pos] = '\0';
        return pos;
    }

    givp_fmt_str(buf, cap, &pos, "GIULIA IRIS VPU: phase=");
    givp_fmt_str(buf, cap, &pos, givp_phase_name(st->phase));
    givp_fmt_str(buf, cap, &pos, " rc=");
    givp_fmt_str(buf, cap, &pos, givp_result_name(st->result));
    givp_fmt_str(buf, cap, &pos, " pas9=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)st->pas_supported);
    givp_fmt_str(buf, cap, &pos, " auth=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)st->pas_auth_ok);
    givp_fmt_str(buf, cap, &pos, " hw=");
    givp_fmt_hex32(buf, cap, &pos, st->wrapper_hw_version);
    givp_fmt_str(buf, cap, &pos, " tz=");
    givp_fmt_hex32(buf, cap, &pos, st->tz_cpu_status);
    givp_fmt_str(buf, cap, &pos, " ctrl=");
    givp_fmt_hex32(buf, cap, &pos, st->ctrl_status);
    givp_fmt_str(buf, cap, &pos, " copied=");
    givp_fmt_u64(buf, cap, &pos, st->copied_bytes);
    givp_fmt_str(buf, cap, &pos, " zeroed=");
    givp_fmt_u64(buf, cap, &pos, st->zeroed_bytes);
    givp_fmt_str(buf, cap, &pos, " chunks=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)st->copy_chunks);
    givp_fmt_str(buf, cap, &pos, " hfi=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)st->hfi_ready);
    givp_fmt_str(buf, cap, &pos, "/");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)st->hfi_sys_init_ack);
    givp_fmt_str(buf, cap, &pos, "/");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)st->hfi_pc_ready);
    givp_fmt_str(buf, cap, &pos, " rb=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)st->rollback_attempted);
    givp_fmt_str(buf, cap, &pos, "/");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)st->rollback_ok);
    givp_fmt_str(buf, cap, &pos, " q=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)st->quarantined);
    givp_fmt_str(buf, cap, &pos, " imgver=");
    givp_fmt_str(buf, cap, &pos, (st->fw_image_version[0] != '\0') ? st->fw_image_version : "-");
    buf[pos] = '\0';
    return pos;
}

static inline size_t giulia_iris_vpu_format_session_result(
    const struct givp_hfi_session_result *res, char *buf, size_t cap)
{
    size_t pos;

    if (!buf || cap == 0u) {
        return 0u;
    }
    pos = 0u;
    if (!res) {
        givp_fmt_str(buf, cap, &pos, "GIULIA IRIS SESS: res=null");
        buf[pos] = '\0';
        return pos;
    }
    givp_fmt_str(buf, cap, &pos, "GIULIA IRIS SESS: sid=");
    givp_fmt_hex32(buf, cap, &pos, res->session_id);
    givp_fmt_str(buf, cap, &pos, " fwsid=");
    givp_fmt_hex32(buf, cap, &pos, res->fw_session_id);
    givp_fmt_str(buf, cap, &pos, " open=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)res->open_rc);
    givp_fmt_str(buf, cap, &pos, "/ack=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)res->open_acked);
    givp_fmt_str(buf, cap, &pos, " props=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)res->props_rc);
    givp_fmt_str(buf, cap, &pos, " close=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)res->close_rc);
    givp_fmt_str(buf, cap, &pos, "/ack=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)res->close_acked);
    givp_fmt_str(buf, cap, &pos, " fw_err=");
    givp_fmt_hex32(buf, cap, &pos, res->fw_err_code);
    givp_fmt_str(buf, cap, &pos, " pc=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)res->pc_rc);
    givp_fmt_str(buf, cap, &pos, " sd=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)res->shutdown_rc);
    if (res->sfr_captured && res->sfr_msg[0] != '\0') {
        givp_fmt_str(buf, cap, &pos, " sfr=");
        givp_fmt_str(buf, cap, &pos, res->sfr_msg);
    }
    buf[pos] = '\0';
    return pos;
}

static inline void givp_sess_emit_rc(givp_log_fn log_fn, void *log_cookie,
                                     const char *step, uint32_t rc)
{
    char line[96];
    size_t pos;

    if (!log_fn) {
        return;
    }
    pos = 0u;
    givp_fmt_str(line, sizeof(line), &pos, step);
    givp_fmt_str(line, sizeof(line), &pos, " rc=");
    givp_fmt_u64(line, sizeof(line), &pos, (uint64_t)rc);
    line[pos] = '\0';
    log_fn(log_cookie, line);
}

/* Explicit H.264 decode session lifecycle probe:
 *   SYS_INIT (prerequisite) -> HFI_CMD_OPEN -> optional H.264 props ->
 *   HFI_CMD_CLOSE (when OPEN was ACKed) -> ALWAYS PC_PREP + PAS_SHUTDOWN
 *   when `run_teardown != 0` even if OPEN/PROPS/CLOSE failed or timed out. */
static inline int givp_hfi_session_probe_h264(const struct givp_ops *ops,
                                              struct givp_hfi_ring *ring,
                                              struct givp_state *st,
                                              const struct givp_hfi_session_cfg *cfg_in,
                                              uint32_t run_teardown,
                                              givp_log_fn log_fn,
                                              void *log_cookie,
                                              struct givp_hfi_session_result *out)
{
    struct givp_hfi_session_cfg cfg;
    struct givp_hfi_session_result local_res;
    struct givp_hfi_session_result *res;
    char line[128];
    size_t pos;
    int overall_rc;
    int rc;

    if (!givp_ops_valid(ops) || !ring || !ring->initialized || !st) {
        return GIVP_ERR_ARG;
    }
    if (!st->hfi_sys_init_ack) {
        return GIVP_ERR_STATE;
    }

    if (cfg_in) {
        cfg = *cfg_in;
    } else {
        givp_memzero(&cfg, sizeof(cfg));
    }
    if (cfg.session_id == 0u) {
        cfg.session_id = GIVP_DEFAULT_SESS_ID;
    }
    if (cfg.codec == 0u) {
        cfg.codec = GIVP_HFI_CODEC_DECODE_AVC;
    }
    if (cfg.width == 0u) {
        cfg.width = GIVP_DEFAULT_SESS_WIDTH;
    }
    if (cfg.height == 0u) {
        cfg.height = GIVP_DEFAULT_SESS_HEIGHT;
    }
    if (cfg.color_format == 0u) {
        cfg.color_format = GIVP_HFI_COLOR_FMT_NV12;
    }
    if (cfg.open_polls == 0u) {
        cfg.open_polls = GIVP_DEFAULT_SESS_POLLS;
    }
    if (cfg.close_polls == 0u) {
        cfg.close_polls = GIVP_DEFAULT_SESS_POLLS;
    }

    res = out ? out : &local_res;
    givp_memzero(res, sizeof(*res));
    res->session_id = cfg.session_id;
    overall_rc = GIVP_OK;

    if (log_fn) {
        log_fn(log_cookie, "step=sess_open_send");
    }
    rc = givp_hfi_session_open(ops, ring, st, cfg.session_id, cfg.codec,
                               cfg.open_polls, res);
    res->open_rc = (uint32_t)rc;
    if (log_fn) {
        pos = 0u;
        givp_fmt_str(line, sizeof(line), &pos, "step=sess_open_done rc=");
        givp_fmt_u64(line, sizeof(line), &pos, (uint64_t)(uint32_t)rc);
        givp_fmt_str(line, sizeof(line), &pos, " sid=");
        givp_fmt_hex32(line, sizeof(line), &pos,
                       (res->fw_session_id != 0u) ? res->fw_session_id : cfg.session_id);
        givp_fmt_str(line, sizeof(line), &pos, " fw_err=");
        givp_fmt_hex32(line, sizeof(line), &pos, res->fw_err_code);
        line[pos] = '\0';
        log_fn(log_cookie, line);
    }
    if (rc != GIVP_OK) {
        overall_rc = rc;
    }

    if (overall_rc == GIVP_OK && cfg.set_props) {
        rc = givp_hfi_session_set_h264_props(ops, ring, st, cfg.session_id,
                                             cfg.width, cfg.height, cfg.color_format);
        res->props_rc = (uint32_t)rc;
        if (rc == GIVP_OK) {
            res->props_sent = 1u;
        } else {
            overall_rc = rc;
        }
        givp_sess_emit_rc(log_fn, log_cookie, "step=sess_props_done", (uint32_t)rc);
    }

    /* Send HFI_CMD_CLOSE only if firmware ACKed OPEN; avoids hanging a second
     * timeout on a wedged/rejecting firmware before running PC_PREP + shutdown. */
    if (res->open_acked) {
        rc = givp_hfi_session_close(ops, ring, st, cfg.session_id, cfg.close_polls, res);
        res->close_rc = (uint32_t)rc;
        if (rc != GIVP_OK && overall_rc == GIVP_OK) {
            overall_rc = rc;
        }
        givp_sess_emit_rc(log_fn, log_cookie, "step=sess_close_done", (uint32_t)rc);
    }

    if (run_teardown) {
        int pc_rc;
        int sd_rc;

        res->teardown_ran = 1u;
        pc_rc = givp_hfi_sys_pc_prep(ops, ring, st, GIVP_DEFAULT_PC_POLLS);
        res->pc_rc = (uint32_t)pc_rc;
        givp_sess_emit_rc(log_fn, log_cookie, "step=pc_prep_done", (uint32_t)pc_rc);

        sd_rc = givp_pas_shutdown(ops, st);
        res->shutdown_rc = (uint32_t)sd_rc;
        givp_sess_emit_rc(log_fn, log_cookie, "step=shutdown_done", (uint32_t)sd_rc);

        if (overall_rc == GIVP_OK && sd_rc != GIVP_OK) {
            overall_rc = sd_rc;
        }
    }

    return overall_rc;
}

/* ==========================================================================
 * 9b. HFIv2 Gen2 H.264 Bitstream Decode Probe (`platform.vpu.h264_decode`)
 * ========================================================================== */

/* Exact SM8650 Iris v3.3 H.264 decoder buffer size formulas, matching mainline
 * Linux drivers/media/platform/qcom/iris/iris_vpu_buffer.c & iris_buffer.c. */
static inline uint32_t givp_hfi_div_round_up_u32(uint32_t val, uint32_t div)
{
    return (div == 0u) ? 0u : ((val + div - 1u) / div);
}

static inline uint32_t givp_hfi_max_u32(uint32_t a, uint32_t b)
{
    return (a > b) ? a : b;
}

static inline uint32_t givp_hfi_min_u32(uint32_t a, uint32_t b)
{
    return (a < b) ? a : b;
}

static inline uint32_t givp_hfi_h264_bin_bytes(uint32_t width, uint32_t height,
                                               uint32_t num_vpp_pipes)
{
    uint32_t aw;
    uint32_t ah;
    uint32_t area;
    uint32_t thresh;
    uint32_t size_yuv;
    uint32_t size_hdr;
    uint32_t size_res;

    if (num_vpp_pipes == 0u) {
        return 0u;
    }
    aw = givp_align_up_u32(width, 16u);
    ah = givp_align_up_u32(height, 16u);
    area = aw * ah;
    thresh = UINT32_C(1280) * UINT32_C(736);
    size_yuv = (area <= thresh) ? ((thresh * 3u) >> 1u) : ((area * 3u) >> 1u);
    size_hdr = givp_align_up_u32(size_yuv / num_vpp_pipes, 256u) * num_vpp_pipes;
    size_res = givp_align_up_u32((size_yuv * 3u) / num_vpp_pipes, 256u) * num_vpp_pipes;
    return size_hdr + size_res;
}

static inline uint32_t givp_hfi_h264_comv_bytes(uint32_t width, uint32_t height,
                                                uint32_t comv_count)
{
    uint32_t h_mbs;
    uint32_t w_mbs;
    uint32_t half_h;
    uint32_t col_zero_w;
    uint32_t col_mv_w;
    uint32_t col_zero_sz;
    uint32_t colloc_sz;

    h_mbs = givp_hfi_div_round_up_u32(height, 16u);
    w_mbs = givp_hfi_div_round_up_u32(width, 16u);
    half_h = (h_mbs + 1u) >> 1u;
    col_zero_w = givp_align_up_u32(w_mbs << 2u, 16u);
    col_mv_w = givp_align_up_u32(w_mbs << 7u, 16u);
    col_zero_sz = givp_align_up_u32(givp_align_up_u32(col_zero_w * half_h, 64u) << 1u, 512u);
    colloc_sz = givp_align_up_u32(givp_align_up_u32(col_mv_w * half_h, 64u) << 1u, 512u);
    colloc_sz += col_zero_sz + UINT32_C(256) * 2u;
    return (colloc_sz * comv_count) + UINT32_C(512);
}

static inline uint32_t givp_hfi_h264_non_comv_bytes(uint32_t width, uint32_t height,
                                                    uint32_t num_vpp_pipes)
{
    uint32_t h32;
    uint32_t slices;
    uint32_t size_bse;
    uint32_t size_vpp;
    uint32_t size_hw_pic;

    (void)width;
    (void)num_vpp_pipes;
    h32 = givp_align_up_u32(height, 32u);
    slices = givp_hfi_min_u32(givp_hfi_div_round_up_u32(h32, 16u) * UINT32_C(48),
                              UINT32_C(1800));
    size_bse = slices * UINT32_C(128);
    size_vpp = givp_hfi_min_u32(slices * UINT32_C(512), UINT32_C(1) << 20);
    size_hw_pic = UINT32_C(32) * UINT32_C(2048);
    return givp_align_up_u32(givp_align_up_u32(size_bse, 256u)
                             + givp_align_up_u32(size_vpp, 256u)
                             + givp_align_up_u32(size_hw_pic, 256u), 256u);
}

static inline uint32_t givp_hfi_h264_line_bytes(uint32_t width, uint32_t height,
                                                uint32_t is_opb, uint32_t num_vpp_pipes)
{
    uint32_t w_mbs;
    uint32_t h_mbs;
    uint32_t size;
    uint32_t vpss_lb;

    w_mbs = givp_hfi_div_round_up_u32(width, 16u);
    h_mbs = givp_hfi_div_round_up_u32(height, 16u);
    size = givp_align_up_u32(UINT32_C(640) * givp_align_up_u32(width, 16u) * 3u, 256u)
        + givp_align_up_u32(UINT32_C(64) * w_mbs, 256u)
        + givp_align_up_u32(UINT32_C(64) * h_mbs, 256u) * num_vpp_pipes
        + givp_align_up_u32(UINT32_C(16) * w_mbs, 256u)
        + givp_align_up_u32(UINT32_C(16) * h_mbs, 256u) * num_vpp_pipes
        + givp_align_up_u32(UINT32_C(384) * w_mbs, 256u)
        + givp_align_up_u32(w_mbs << 7u, 256u)
        + givp_align_up_u32(givp_align_up_u32(height, 16u) * UINT32_C(32), 256u) * 2u
        + givp_align_up_u32(givp_hfi_div_round_up_u32(width, 64u)
                            * givp_hfi_div_round_up_u32(height, 64u) * UINT32_C(128), 256u);
    size = givp_align_up_u32(size, 256u);
    vpss_lb = 0u;
    if (is_opb != 0u) {
        uint32_t top_y;
        uint32_t top_uv;
        uint32_t llb;

        top_y = (givp_align_up_u32(width, 32u) / 32u) * UINT32_C(256);
        top_y = givp_align_up_u32(top_y, 256u) + (UINT32_C(32) - 1u) * UINT32_C(256);
        top_y = givp_hfi_max_u32(top_y, UINT32_C(32) * givp_align_up_u32(height, 8u));
        top_uv = top_y;
        llb = givp_align_up_u32((givp_align_up_u32(height, 8u) / 2u) * UINT32_C(64), 32u);
        vpss_lb = top_y + top_uv + llb + llb;
    }
    return givp_align_up_u32(size + vpss_lb, 256u);
}

static inline uint32_t givp_hfi_h264_persist_bytes(void)
{
    return givp_align_up_u32(UINT32_C(512) * UINT32_C(288)
                             + UINT32_C(3328) * UINT32_C(66)
                             + UINT32_C(32) * UINT32_C(4096), 256u);
}

static inline uint32_t givp_hfi_dpb_qc08c_bytes(uint32_t width, uint32_t height)
{
    uint32_t ym;
    uint32_t yp;
    uint32_t uvm;
    uint32_t uvp;
    uint32_t uv_h;

    uv_h = (height + 1u) / 2u;
    ym = givp_align_up_u32(givp_align_up_u32(givp_hfi_div_round_up_u32(width, 32u), 64u)
                           * givp_align_up_u32(givp_hfi_div_round_up_u32(height, 8u), 16u),
                           GIVP_PAGE_BYTES);
    yp = givp_align_up_u32(givp_align_up_u32(width, 128u) * givp_align_up_u32(height, 32u),
                           GIVP_PAGE_BYTES);
    uvm = givp_align_up_u32(givp_align_up_u32(givp_hfi_div_round_up_u32(width, 32u), 64u)
                            * givp_align_up_u32(givp_hfi_div_round_up_u32(uv_h, 8u), 16u),
                            GIVP_PAGE_BYTES);
    uvp = givp_align_up_u32(givp_align_up_u32(width, 128u) * givp_align_up_u32(uv_h, 32u),
                            GIVP_PAGE_BYTES);
    return ym + yp + uvm + uvp;
}

static inline uint32_t givp_hfi_raw_nv12_bytes(uint32_t width, uint32_t height)
{
    uint32_t stride_y;
    uint32_t scanline_y;

    stride_y = givp_align_up_u32(width, 128u);
    scanline_y = givp_align_up_u32(height, 32u);
    return stride_y * (scanline_y + (scanline_y / 2u));
}

/* Verified minimal 320x240 H.264 Constrained Baseline Level 3.0 Annex-B IDR
 * frame (SPS len=23, PPS len=5, IDR len=235; 275 bytes total, SEI stripped).
 * Verified with ffprobe (yuv420p 320x240) and ffmpeg decode to 115200 NV12 bytes. */
#define GIVP_HFI_DEC_H264_IDR_320X240_BYTES UINT32_C(275)
static const uint8_t givp_hfi_dec_h264_idr_320x240[GIVP_HFI_DEC_H264_IDR_320X240_BYTES] = {
    0x00u, 0x00u, 0x00u, 0x01u, 0x67u, 0x42u, 0xc0u, 0x1eu, 0xdcu, 0x14u, 0x1fu, 0xb0u,
    0x11u, 0x00u, 0x00u, 0x03u, 0x00u, 0x01u, 0x00u, 0x00u, 0x03u, 0x00u, 0x32u, 0x0fu,
    0x16u, 0x2fu, 0x80u, 0x00u, 0x00u, 0x00u, 0x01u, 0x68u, 0xceu, 0x03u, 0x92u, 0xc8u,
    0x00u, 0x00u, 0x00u, 0x01u, 0x65u, 0x88u, 0x84u, 0x3fu, 0x26u, 0xe4u, 0xe4u, 0xe4u,
    0xe4u, 0xe4u, 0xe4u, 0xe4u, 0xe4u, 0xe4u, 0xe4u, 0xe4u, 0xe4u, 0xe4u, 0xe4u, 0xe4u,
    0xe4u, 0xe4u, 0xe4u, 0xe4u, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu,
    0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu,
    0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu,
    0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu,
    0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu,
    0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu,
    0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu,
    0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu,
    0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu,
    0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu,
    0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu,
    0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu,
    0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu,
    0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu,
    0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu,
    0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu,
    0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu,
    0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xebu, 0xaeu, 0xbau, 0xf0u
};

/* Build HFIv2 Gen2 HFI_CMD_SUBSCRIBE_MODE (iris_hfi_gen2_session_subscribe_mode).
 * Payload layout: u32[0] = mode, u32[1..prop_count] = property IDs. */
static inline uint32_t givp_hfi_session_build_subscribe_mode_pkt(uint8_t *buf, uint32_t buf_cap,
                                                                 uint32_t header_id,
                                                                 uint32_t packet_id,
                                                                 uint32_t session_id,
                                                                 uint32_t port,
                                                                 uint32_t mode,
                                                                 const uint32_t *props,
                                                                 uint32_t prop_count)
{
    uint8_t pay[32u * 4u];
    uint32_t hdr_sz;
    uint32_t pay_bytes;
    uint32_t step;
    uint32_t total;
    uint32_t i;

    if (!buf || session_id == 0u || prop_count > 31u || (prop_count > 0u && !props)) {
        return 0u;
    }
    hdr_sz = (uint32_t)sizeof(struct givp_hfi_header);
    pay_bytes = (prop_count + 1u) * 4u;
    if (buf_cap < hdr_sz + 32u + pay_bytes) {
        return 0u;
    }
    givp_memzero(pay, (size_t)pay_bytes);
    givp_wr32(pay + 0, mode);
    for (i = 0u; i < prop_count; ++i) {
        givp_wr32(pay + (i + 1u) * 4u, props[i]);
    }
    givp_memzero(buf, (size_t)hdr_sz);
    step = givp_hfi_append_pkt_bytes(
        buf, buf_cap, hdr_sz,
        GIVP_HFI_CMD_SUBSCRIBE_MODE,
        GIVP_HFI_HOST_FLAGS_RESPONSE | GIVP_HFI_HOST_FLAGS_INTR,
        GIVP_HFI_PAYLOAD_U32_ARRAY,
        port,
        packet_id,
        pay, pay_bytes);
    if (step == 0u) {
        return 0u;
    }
    total = hdr_sz + step;
    givp_wr32(buf + 0, total);
    givp_wr32(buf + 4, session_id);
    givp_wr32(buf + 8, header_id);
    givp_wr32(buf + 28, 1u);
    return total;
}

/* Build HFIv2 Gen2 HFI_CMD_START packet (iris_hfi_gen2_session_start). */
static inline uint32_t givp_hfi_session_build_start_pkt(uint8_t *buf, uint32_t buf_cap,
                                                        uint32_t header_id,
                                                        uint32_t packet_id,
                                                        uint32_t session_id,
                                                        uint32_t port)
{
    uint32_t hdr_sz;
    uint32_t step;
    uint32_t total;

    if (!buf || session_id == 0u) {
        return 0u;
    }
    hdr_sz = (uint32_t)sizeof(struct givp_hfi_header);
    if (buf_cap < hdr_sz + 32u) {
        return 0u;
    }
    givp_memzero(buf, (size_t)(hdr_sz + 32u));
    step = givp_hfi_append_u32_pkt(
        buf, buf_cap, hdr_sz,
        GIVP_HFI_CMD_START,
        GIVP_HFI_HOST_FLAGS_RESPONSE | GIVP_HFI_HOST_FLAGS_INTR,
        GIVP_HFI_PAYLOAD_NONE,
        port,
        packet_id,
        0u, 0u);
    if (step == 0u) {
        return 0u;
    }
    total = hdr_sz + step;
    givp_wr32(buf + 0, total);
    givp_wr32(buf + 4, session_id);
    givp_wr32(buf + 8, header_id);
    givp_wr32(buf + 28, 1u);
    return total;
}

/* Build HFIv2 Gen2 HFI_CMD_STOP packet (iris_hfi_gen2_session_stop). */
static inline uint32_t givp_hfi_session_build_stop_pkt(uint8_t *buf, uint32_t buf_cap,
                                                       uint32_t header_id,
                                                       uint32_t packet_id,
                                                       uint32_t session_id,
                                                       uint32_t port)
{
    uint32_t hdr_sz;
    uint32_t step;
    uint32_t total;

    if (!buf || session_id == 0u) {
        return 0u;
    }
    hdr_sz = (uint32_t)sizeof(struct givp_hfi_header);
    if (buf_cap < hdr_sz + 32u) {
        return 0u;
    }
    givp_memzero(buf, (size_t)(hdr_sz + 32u));
    step = givp_hfi_append_u32_pkt(
        buf, buf_cap, hdr_sz,
        GIVP_HFI_CMD_STOP,
        GIVP_HFI_HOST_FLAGS_RESPONSE | GIVP_HFI_HOST_FLAGS_INTR | GIVP_HFI_HOST_FLAGS_NON_DISCARD,
        GIVP_HFI_PAYLOAD_NONE,
        port,
        packet_id,
        0u, 0u);
    if (step == 0u) {
        return 0u;
    }
    total = hdr_sz + step;
    givp_wr32(buf + 0, total);
    givp_wr32(buf + 4, session_id);
    givp_wr32(buf + 8, header_id);
    givp_wr32(buf + 28, 1u);
    return total;
}

/* Build HFIv2 Gen2 HFI_CMD_BUFFER packet (iris_hfi_gen2_session_queue_buffer).
 * Uses INTR_REQUIRED and PAYLOAD_STRUCTURE with wire-exact 64-byte iris_hfi_buffer. */
static inline uint32_t givp_hfi_session_build_buffer_pkt(uint8_t *buf, uint32_t buf_cap,
                                                         uint32_t header_id,
                                                         uint32_t packet_id,
                                                         uint32_t session_id,
                                                         uint32_t port,
                                                         const struct givp_hfi_buffer *hbuf)
{
    uint8_t pay[64];
    uint32_t hdr_sz;
    uint32_t step;
    uint32_t total;
    uint32_t buf_sz;
    uint32_t i;

    if (!buf || !hbuf || session_id == 0u || hbuf->base_address == 0u || hbuf->buffer_size == 0u) {
        return 0u;
    }
    hdr_sz = (uint32_t)sizeof(struct givp_hfi_header);
    if (buf_cap < hdr_sz + 32u + 64u) {
        return 0u;
    }
    buf_sz = (hbuf->type == GIVP_HFI_BUF_BITSTREAM)
        ? givp_align_up_u32(hbuf->buffer_size, 256u)
        : hbuf->buffer_size;
    if (buf_sz == 0u) {
        return 0u;
    }
    givp_memzero(pay, sizeof(pay));
    givp_wr32(pay + 0,  hbuf->type);
    givp_wr32(pay + 4,  hbuf->index);
    givp_wr64(pay + 8,  hbuf->base_address);
    givp_wr32(pay + 16, hbuf->addr_offset);
    givp_wr32(pay + 20, buf_sz);
    givp_wr32(pay + 24, hbuf->data_offset);
    givp_wr32(pay + 28, hbuf->data_size);
    givp_wr64(pay + 32, hbuf->timestamp);
    givp_wr32(pay + 40, hbuf->flags);
    for (i = 0u; i < 5u; ++i) {
        givp_wr32(pay + 44u + i * 4u, hbuf->reserved[i]);
    }
    givp_memzero(buf, (size_t)hdr_sz);
    step = givp_hfi_append_pkt_bytes(
        buf, buf_cap, hdr_sz,
        GIVP_HFI_CMD_BUFFER,
        GIVP_HFI_HOST_FLAGS_INTR,
        GIVP_HFI_PAYLOAD_STRUCTURE,
        port,
        packet_id,
        pay, 64u);
    if (step == 0u) {
        return 0u;
    }
    total = hdr_sz + step;
    givp_wr32(buf + 0, total);
    givp_wr32(buf + 4, session_id);
    givp_wr32(buf + 8, header_id);
    givp_wr32(buf + 28, 1u);
    return total;
}

/* Build HFIv2 Gen2 HFI_CMD_DRAIN packet (iris_hfi_gen2_session_drain). */
static inline uint32_t givp_hfi_session_build_drain_pkt(uint8_t *buf, uint32_t buf_cap,
                                                        uint32_t header_id,
                                                        uint32_t packet_id,
                                                        uint32_t session_id,
                                                        uint32_t port)
{
    uint32_t hdr_sz;
    uint32_t step;
    uint32_t total;

    if (!buf || session_id == 0u) {
        return 0u;
    }
    hdr_sz = (uint32_t)sizeof(struct givp_hfi_header);
    if (buf_cap < hdr_sz + 32u) {
        return 0u;
    }
    givp_memzero(buf, (size_t)(hdr_sz + 32u));
    step = givp_hfi_append_u32_pkt(
        buf, buf_cap, hdr_sz,
        GIVP_HFI_CMD_DRAIN,
        GIVP_HFI_HOST_FLAGS_RESPONSE | GIVP_HFI_HOST_FLAGS_INTR | GIVP_HFI_HOST_FLAGS_NON_DISCARD,
        GIVP_HFI_PAYLOAD_NONE,
        port,
        packet_id,
        0u, 0u);
    if (step == 0u) {
        return 0u;
    }
    total = hdr_sz + step;
    givp_wr32(buf + 0, total);
    givp_wr32(buf + 4, session_id);
    givp_wr32(buf + 8, header_id);
    givp_wr32(buf + 28, 1u);
    return total;
}

/* Build HFIv2 Gen2 HFI_CMD_RESUME packet (iris_hfi_gen2_session_resume_drc/drain). */
static inline uint32_t givp_hfi_session_build_resume_pkt(uint8_t *buf, uint32_t buf_cap,
                                                         uint32_t header_id,
                                                         uint32_t packet_id,
                                                         uint32_t session_id,
                                                         uint32_t port,
                                                         uint32_t resume_cmd)
{
    uint32_t hdr_sz;
    uint32_t step;
    uint32_t total;

    if (!buf || session_id == 0u) {
        return 0u;
    }
    hdr_sz = (uint32_t)sizeof(struct givp_hfi_header);
    if (buf_cap < hdr_sz + 36u) {
        return 0u;
    }
    givp_memzero(buf, (size_t)(hdr_sz + 36u));
    step = givp_hfi_append_u32_pkt(
        buf, buf_cap, hdr_sz,
        GIVP_HFI_CMD_RESUME,
        GIVP_HFI_HOST_FLAGS_RESPONSE | GIVP_HFI_HOST_FLAGS_INTR,
        GIVP_HFI_PAYLOAD_U32,
        port,
        packet_id,
        1u, resume_cmd);
    if (step == 0u) {
        return 0u;
    }
    total = hdr_sz + step;
    givp_wr32(buf + 0, total);
    givp_wr32(buf + 4, session_id);
    givp_wr32(buf + 8, header_id);
    givp_wr32(buf + 28, 1u);
    return total;
}

/* Build single HFIv2 Gen2 property packet (e.g. HFI_PROP_COMV_BUFFER_COUNT). */
static inline uint32_t givp_hfi_session_build_u32_prop_pkt(uint8_t *buf, uint32_t buf_cap,
                                                           uint32_t header_id,
                                                           uint32_t packet_id,
                                                           uint32_t session_id,
                                                           uint32_t port,
                                                           uint32_t prop_type,
                                                           uint32_t payload_type,
                                                           uint32_t value)
{
    uint32_t hdr_sz;
    uint32_t step;
    uint32_t total;

    if (!buf || session_id == 0u) {
        return 0u;
    }
    hdr_sz = (uint32_t)sizeof(struct givp_hfi_header);
    if (buf_cap < hdr_sz + 36u) {
        return 0u;
    }
    givp_memzero(buf, (size_t)(hdr_sz + 36u));
    step = givp_hfi_append_u32_pkt(
        buf, buf_cap, hdr_sz,
        prop_type,
        GIVP_HFI_HOST_FLAGS_NONE,
        payload_type,
        port,
        packet_id,
        1u, value);
    if (step == 0u) {
        return 0u;
    }
    total = hdr_sz + step;
    givp_wr32(buf + 0, total);
    givp_wr32(buf + 4, session_id);
    givp_wr32(buf + 8, header_id);
    givp_wr32(buf + 28, 1u);
    return total;
}

/* Compute CRC32, FNV-1a, non-zero byte count, and Y-plane stats over decoded
 * NV12 output using strictly scalar volatile byte loads (safe on WC memory). */
static inline void givp_nv12_compute_stats(const uint8_t *buf, uint32_t buf_bytes,
                                           uint32_t width, uint32_t height,
                                           uint32_t stride_y,
                                           struct givp_hfi_decode_result *res)
{
    const volatile uint8_t *vp;
    uint32_t crc;
    uint32_t fnv;
    uint32_t nz;
    uint32_t i;
    uint32_t b;
    uint32_t y_min;
    uint32_t y_max;
    uint64_t y_sum;
    uint32_t y_cnt;
    uint32_t row;
    uint32_t col;

    if (!buf || buf_bytes == 0u || !res) {
        return;
    }
    vp = (const volatile uint8_t *)buf;
    crc = UINT32_C(0xffffffff);
    fnv = UINT32_C(2166136261);
    nz = 0u;
    for (i = 0u; i < buf_bytes; ++i) {
        uint8_t v = givp_dma_load8(vp + i);
        if (v != 0u) {
            ++nz;
        }
        fnv ^= (uint32_t)v;
        fnv *= UINT32_C(16777619);
        crc ^= (uint32_t)v;
        for (b = 0u; b < 8u; ++b) {
            uint32_t mask = (uint32_t)(0u - (crc & 1u));
            crc = (crc >> 1u) ^ (UINT32_C(0xedb88320) & mask);
        }
    }
    res->nv12_crc32 = crc ^ UINT32_C(0xffffffff);
    res->nv12_fnv1a = fnv;
    res->nv12_nonzero = nz;

    for (i = 0u; i < 8u; ++i) {
        res->y_samples[i] = (i < buf_bytes) ? givp_dma_load8(vp + i) : 0u;
    }

    y_min = UINT32_C(255);
    y_max = 0u;
    y_sum = 0u;
    y_cnt = 0u;
    if (stride_y > 0u) {
        for (row = 0u; row < height; ++row) {
            uint32_t row_off = row * stride_y;
            if (row_off >= buf_bytes) {
                break;
            }
            for (col = 0u; col < width && row_off + col < buf_bytes; ++col) {
                uint32_t yv = (uint32_t)givp_dma_load8(vp + row_off + col);
                if (yv < y_min) {
                    y_min = yv;
                }
                if (yv > y_max) {
                    y_max = yv;
                }
                y_sum += (uint64_t)yv;
                ++y_cnt;
            }
        }
    }
    if (y_cnt > 0u) {
        res->y_min = y_min;
        res->y_max = y_max;
        res->y_avg = (uint32_t)(y_sum / (uint64_t)y_cnt);
    } else {
        res->y_min = 0u;
        res->y_max = 0u;
        res->y_avg = 0u;
    }
}

static inline size_t giulia_iris_vpu_format_decode_result(
    const struct givp_hfi_decode_result *res, char *buf, size_t cap)
{
    size_t pos;
    uint32_t i;

    if (!buf || cap == 0u) {
        return 0u;
    }
    pos = 0u;
    if (!res) {
        givp_fmt_str(buf, cap, &pos, "GIULIA IRIS DEC: res=null");
        buf[pos] = '\0';
        return pos;
    }
    givp_fmt_str(buf, cap, &pos, "GIULIA IRIS DEC: sid=");
    givp_fmt_hex32(buf, cap, &pos, res->session_id);
    givp_fmt_str(buf, cap, &pos, " start=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)res->start_rc);
    givp_fmt_str(buf, cap, &pos, "/");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)res->out_start_rc);
    givp_fmt_str(buf, cap, &pos, " buf=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)res->buf_rc);
    givp_fmt_str(buf, cap, &pos, " resp_n=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)res->resp_n);
    givp_fmt_str(buf, cap, &pos, " seq_chg=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)res->seq_chg);
    givp_fmt_str(buf, cap, &pos, " buf_done=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)res->buf_done);
    givp_fmt_str(buf, cap, &pos, " in=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)res->in_buf_done);
    givp_fmt_str(buf, cap, &pos, " out=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)res->out_buf_done);
    givp_fmt_str(buf, cap, &pos, "/");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)res->out_buf_done_bytes);
    givp_fmt_str(buf, cap, &pos, " info=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)res->info_n);
    givp_fmt_str(buf, cap, &pos, " fw_err=");
    givp_fmt_hex32(buf, cap, &pos, res->fw_err_code);
    givp_fmt_str(buf, cap, &pos, " stop=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)res->stop_rc);
    givp_fmt_str(buf, cap, &pos, "/");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)res->out_stop_rc);
    givp_fmt_str(buf, cap, &pos, " close=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)res->close_rc);
    givp_fmt_str(buf, cap, &pos, " pc=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)res->pc_rc);
    givp_fmt_str(buf, cap, &pos, " sd=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)res->shutdown_rc);
    givp_fmt_str(buf, cap, &pos, " psc=");
    givp_fmt_hex32(buf, cap, &pos, res->psc_res);
    givp_fmt_str(buf, cap, &pos, "/min=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)res->psc_min_out);
    givp_fmt_str(buf, cap, &pos, "/prof=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)res->psc_profile);
    givp_fmt_str(buf, cap, &pos, "/lvl=");
    givp_fmt_u64(buf, cap, &pos, (uint64_t)res->psc_level);
    if (res->nv12_crc32 != 0u || res->nv12_nonzero != 0u || res->out_buf_done > 0u) {
        givp_fmt_str(buf, cap, &pos, " crc=");
        givp_fmt_hex32(buf, cap, &pos, res->nv12_crc32);
        givp_fmt_str(buf, cap, &pos, " fnv=");
        givp_fmt_hex32(buf, cap, &pos, res->nv12_fnv1a);
        givp_fmt_str(buf, cap, &pos, " nz=");
        givp_fmt_u64(buf, cap, &pos, (uint64_t)res->nv12_nonzero);
        givp_fmt_str(buf, cap, &pos, " y=");
        givp_fmt_u64(buf, cap, &pos, (uint64_t)res->y_min);
        givp_fmt_str(buf, cap, &pos, "/");
        givp_fmt_u64(buf, cap, &pos, (uint64_t)res->y_avg);
        givp_fmt_str(buf, cap, &pos, "/");
        givp_fmt_u64(buf, cap, &pos, (uint64_t)res->y_max);
        givp_fmt_str(buf, cap, &pos, " ys=");
        for (i = 0u; i < 8u; ++i) {
            static const char k_hx[16] = {
                '0', '1', '2', '3', '4', '5', '6', '7',
                '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'
            };
            if (pos + 2u < cap) {
                buf[pos++] = k_hx[(res->y_samples[i] >> 4u) & 0xfu];
                buf[pos++] = k_hx[res->y_samples[i] & 0xfu];
            }
        }
    }
    if (res->sfr_captured && res->sfr_msg[0] != '\0') {
        givp_fmt_str(buf, cap, &pos, " sfr=");
        givp_fmt_str(buf, cap, &pos, res->sfr_msg);
    }
    buf[pos] = '\0';
    return pos;
}

static inline const char *givp_dec_pkt_type_name(uint32_t t)
{
    switch (t) {
    case GIVP_HFI_CMD_OPEN:              return "OPEN";
    case GIVP_HFI_CMD_CLOSE:             return "CLOSE";
    case GIVP_HFI_CMD_START:             return "START";
    case GIVP_HFI_CMD_STOP:              return "STOP";
    case GIVP_HFI_CMD_DRAIN:             return "DRAIN";
    case GIVP_HFI_CMD_RESUME:            return "RESUME";
    case GIVP_HFI_CMD_BUFFER:            return "BUF";
    case GIVP_HFI_CMD_SUBSCRIBE_MODE:    return "SUB";
    case GIVP_HFI_CMD_SETTINGS_CHANGE:   return "PSC";
    case GIVP_HFI_PROP_BITSTREAM_RES:    return "BS_RES";
    case GIVP_HFI_PROP_CROP_OFFSETS:     return "CROP";
    case GIVP_HFI_PROP_LUMA_CHROMA_BD:   return "BD";
    case GIVP_HFI_PROP_CODED_FRAMES:     return "CF";
    case GIVP_HFI_PROP_BUF_FW_MIN_OUT:   return "MIN_OUT";
    case GIVP_HFI_PROP_PIC_ORDER_CNT:    return "POC";
    case GIVP_HFI_PROP_PROFILE:          return "PROF";
    case GIVP_HFI_PROP_LEVEL:            return "LVL";
    case GIVP_HFI_PROP_SIG_COLOR_INFO:   return "COLOR";
    case GIVP_HFI_PROP_PICTURE_TYPE:     return "PICTYPE";
    case GIVP_HFI_PROP_CABAC_SESSION:    return "CABAC";
    case GIVP_HFI_INFO_DRAIN_LAST:       return "DRN_LAST";
    case GIVP_HFI_INFO_PSC_LAST:         return "PSC_LAST";
    case GIVP_HFI_ERR_INVALID_STATE:     return "ERR_STATE";
    case GIVP_HFI_ERR_INSUFF_RESOURCES:  return "ERR_RES";
    case GIVP_HFI_ERR_BUFFER_NOT_SET:    return "ERR_BUF";
    case GIVP_HFI_ERR_FATAL:             return "ERR_FATAL";
    case GIVP_HFI_ERR_STREAM_UNSUPPORTED:return "ERR_UNSUP";
    case GIVP_HFI_SYS_ERROR_WD_TIMEOUT:  return "WD_TMO";
    default:                             return NULL;
    }
}

static inline void givp_dec_log_pkt(givp_log_fn log_fn, void *log_cookie,
                                    uint32_t pkt_no, uint32_t hdr_sid,
                                    const uint8_t *pkt, uint32_t pkt_sz)
{
    char line[224];
    size_t pos;
    const char *tname;
    uint32_t p_type;
    uint32_t p_flags;
    uint32_t p_port;
    uint32_t p_id;
    uint32_t p0;
    uint32_t p1;
    uint32_t p2;
    uint32_t p3;

    if (!log_fn || !pkt || pkt_sz < 32u || pkt_no >= GIVP_HFI_DEC_LOG_PKT_MAX) {
        return;
    }
    p_type  = givp_rd32(pkt + 4);
    p_flags = givp_rd32(pkt + 8);
    p_port  = givp_rd32(pkt + 16);
    p_id    = givp_rd32(pkt + 20);
    p0 = (pkt_sz >= 36u) ? givp_rd32(pkt + 32) : 0u;
    p1 = (pkt_sz >= 40u) ? givp_rd32(pkt + 36) : 0u;
    p2 = (pkt_sz >= 44u) ? givp_rd32(pkt + 40) : 0u;
    p3 = (pkt_sz >= 48u) ? givp_rd32(pkt + 44) : 0u;
    tname = givp_dec_pkt_type_name(p_type);

    pos = 0u;
    givp_fmt_str(line, sizeof(line), &pos, "pkt[");
    givp_fmt_u64(line, sizeof(line), &pos, (uint64_t)pkt_no);
    givp_fmt_str(line, sizeof(line), &pos, "] sid=");
    givp_fmt_hex32(line, sizeof(line), &pos, hdr_sid);
    givp_fmt_str(line, sizeof(line), &pos, " t=");
    givp_fmt_hex32(line, sizeof(line), &pos, p_type);
    if (tname) {
        givp_fmt_str(line, sizeof(line), &pos, "(");
        givp_fmt_str(line, sizeof(line), &pos, tname);
        givp_fmt_str(line, sizeof(line), &pos, ")");
    }
    givp_fmt_str(line, sizeof(line), &pos, " f=");
    givp_fmt_hex32(line, sizeof(line), &pos, p_flags);
    givp_fmt_str(line, sizeof(line), &pos, " id=");
    givp_fmt_u64(line, sizeof(line), &pos, (uint64_t)p_id);
    givp_fmt_str(line, sizeof(line), &pos, " port=");
    givp_fmt_u64(line, sizeof(line), &pos, (uint64_t)p_port);
    givp_fmt_str(line, sizeof(line), &pos, " sz=");
    givp_fmt_u64(line, sizeof(line), &pos, (uint64_t)pkt_sz);
    givp_fmt_str(line, sizeof(line), &pos, " p=");
    givp_fmt_hex32(line, sizeof(line), &pos, p0);
    givp_fmt_str(line, sizeof(line), &pos, "/");
    givp_fmt_hex32(line, sizeof(line), &pos, p1);
    givp_fmt_str(line, sizeof(line), &pos, "/");
    givp_fmt_hex32(line, sizeof(line), &pos, p2);
    givp_fmt_str(line, sizeof(line), &pos, "/");
    givp_fmt_hex32(line, sizeof(line), &pos, p3);
    line[pos] = '\0';
    log_fn(log_cookie, line);
}

/* Process one MSGQ envelope during decode/ack polling: log every packet,
 * track PSC fields, seq_chg, buf_done, info_n, fw_err_code, and optional ACK match.
 * Returns: 1 = matched ACK, -1 = firmware/malformed error, 0 = continue polling. */
static inline int givp_dec_ingest_msg(const uint8_t *rx_buf, uint32_t rx_bytes,
                                      uint32_t expect_pkt_type,
                                      uint32_t expect_pkt_id,
                                      uint32_t expect_session_id,
                                      struct givp_state *st,
                                      struct givp_hfi_decode_result *res,
                                      givp_log_fn log_fn,
                                      void *log_cookie)
{
    uint32_t hdr_min;
    uint32_t hdr_sz;
    uint32_t hdr_sid;
    uint32_t hdr_pkts;
    uint32_t p_off;
    uint32_t p_idx;
    int matched;
    int saw_err;

    hdr_min = (uint32_t)sizeof(struct givp_hfi_header);
    if (!rx_buf || rx_bytes < hdr_min || (rx_bytes & 3u) != 0u) {
        return -1;
    }
    hdr_sz   = givp_rd32(rx_buf + 0);
    hdr_sid  = givp_rd32(rx_buf + 4);
    hdr_pkts = givp_rd32(rx_buf + 28);
    if (hdr_sz < hdr_min || hdr_sz > rx_bytes || (hdr_sz & 3u) != 0u) {
        return -1;
    }
    if (res && hdr_sid != 0u) {
        res->fw_session_id = hdr_sid;
    }
    matched = 0;
    saw_err = 0;
    p_off = hdr_min;
    for (p_idx = 0u; p_idx < hdr_pkts && p_off + 32u <= hdr_sz; ++p_idx) {
        const uint8_t *pkt;
        uint32_t p_sz;
        uint32_t p_type;
        uint32_t p_flags;
        uint32_t p_id;
        uint32_t is_sys_err;
        uint32_t is_sess_err;
        uint32_t is_info;

        pkt     = rx_buf + p_off;
        p_sz    = givp_rd32(pkt + 0);
        p_type  = givp_rd32(pkt + 4);
        p_flags = givp_rd32(pkt + 8);
        p_id    = givp_rd32(pkt + 20);
        if (p_sz < 32u || p_sz > hdr_sz - p_off || (p_sz & 3u) != 0u) {
            return -1;
        }
        if (res) {
            givp_dec_log_pkt(log_fn, log_cookie, res->resp_n, hdr_sid, pkt, p_sz);
            ++res->resp_n;
            res->last_pkt_type  = p_type;
            res->last_pkt_flags = p_flags;
        }
        if (st) {
            st->last_hfi_pkt_type = p_type;
            st->last_hfi_fw_flags = p_flags;
        }

        is_sys_err = (p_type >= GIVP_HFI_SYSTEM_ERROR_BEGIN
                      && p_type <= GIVP_HFI_SYSTEM_ERROR_END) ? 1u : 0u;
        if ((p_flags & GIVP_HFI_FW_FLAGS_SYS_ERROR) != 0u || is_sys_err) {
            if (res) {
                res->fw_err_code = is_sys_err ? p_type
                    : ((p_sz >= 36u) ? givp_rd32(pkt + 32) : p_type);
            }
            saw_err = 1;
            p_off += p_sz;
            continue;
        }

        is_sess_err = (p_type >= GIVP_HFI_SESSION_ERROR_BEGIN
                       && p_type <= GIVP_HFI_SESSION_ERROR_END) ? 1u : 0u;
        if ((p_flags & GIVP_HFI_FW_FLAGS_SESS_ERROR) != 0u || is_sess_err) {
            if (res) {
                if (is_sess_err) {
                    res->fw_err_code = p_type;
                } else if (p_sz >= 36u) {
                    res->fw_err_code = givp_rd32(pkt + 32);
                } else {
                    res->fw_err_code = p_flags;
                }
            }
            saw_err = 1;
            p_off += p_sz;
            continue;
        }

        is_info = (p_type >= GIVP_HFI_INFO_BEGIN && p_type <= GIVP_HFI_INFO_END) ? 1u : 0u;
        if ((p_flags & GIVP_HFI_FW_FLAGS_INFO) != 0u || is_info) {
            if (res) {
                ++res->info_n;
                if (p_type == GIVP_HFI_INFO_PSC_LAST) {
                    res->psc_last = 1u;
                } else if (p_type == GIVP_HFI_INFO_DRAIN_LAST) {
                    res->drain_last = 1u;
                }
            }
        }

        if (res) {
            if (p_type == GIVP_HFI_CMD_SETTINGS_CHANGE) {
                ++res->seq_chg;
            } else if (p_type == GIVP_HFI_CMD_BUFFER) {
                ++res->buf_done;
                if (p_sz >= 96u) {
                    uint32_t b_type  = givp_rd32(pkt + 32u + 0u);
                    uint32_t b_idx   = givp_rd32(pkt + 32u + 4u);
                    uint32_t b_dsz   = givp_rd32(pkt + 32u + 28u);
                    uint32_t b_flags = givp_rd32(pkt + 32u + 40u);
                    if ((b_flags & GIVP_HFI_BUF_FW_FLAG_PSC_LAST) != 0u) {
                        res->psc_last = 1u;
                    }
                    if ((b_flags & GIVP_HFI_BUF_FW_FLAG_LAST) != 0u) {
                        res->drain_last = 1u;
                    }
                    if (b_type == GIVP_HFI_BUF_BITSTREAM) {
                        ++res->in_buf_done;
                    } else if (b_type == GIVP_HFI_BUF_RAW) {
                        ++res->out_buf_done;
                        if (b_dsz > 0u || res->out_buf_done_bytes == 0u) {
                            res->out_buf_done_idx   = b_idx;
                            res->out_buf_done_bytes = b_dsz;
                            res->out_buf_done_flags = b_flags;
                        }
                    }
                }
            } else if (p_type == GIVP_HFI_PROP_BITSTREAM_RES && p_sz >= 36u) {
                res->psc_res = givp_rd32(pkt + 32);
            } else if (p_type == GIVP_HFI_PROP_CROP_OFFSETS && p_sz >= 40u) {
                res->psc_crop[0] = givp_rd32(pkt + 32);
                res->psc_crop[1] = givp_rd32(pkt + 36);
            } else if (p_type == GIVP_HFI_PROP_LUMA_CHROMA_BD && p_sz >= 36u) {
                res->psc_bit_depth = givp_rd32(pkt + 32);
            } else if (p_type == GIVP_HFI_PROP_CODED_FRAMES && p_sz >= 36u) {
                res->psc_coded_frames = givp_rd32(pkt + 32);
            } else if (p_type == GIVP_HFI_PROP_BUF_FW_MIN_OUT && p_sz >= 36u) {
                res->psc_min_out = givp_rd32(pkt + 32);
            } else if (p_type == GIVP_HFI_PROP_PIC_ORDER_CNT && p_sz >= 36u) {
                res->psc_poc = givp_rd32(pkt + 32);
            } else if (p_type == GIVP_HFI_PROP_PROFILE && p_sz >= 36u) {
                res->psc_profile = givp_rd32(pkt + 32);
            } else if (p_type == GIVP_HFI_PROP_LEVEL && p_sz >= 36u) {
                res->psc_level = givp_rd32(pkt + 32);
            } else if (p_type == GIVP_HFI_PROP_SIG_COLOR_INFO && p_sz >= 36u) {
                res->psc_color_info = givp_rd32(pkt + 32);
            }
        }

        if (expect_pkt_type != 0u
            && p_type == expect_pkt_type
            && (p_id == expect_pkt_id || p_id == 0u)
            && (p_flags & GIVP_HFI_FW_FLAGS_SUCCESS) != 0u
            && (expect_session_id == 0u || hdr_sid == 0u || hdr_sid == expect_session_id)) {
            matched = 1;
        }
        p_off += p_sz;
    }

    if (saw_err) {
        return -1;
    }
    return matched ? 1 : 0;
}

static inline int givp_dec_wait_ack(const struct givp_ops *ops,
                                    struct givp_hfi_ring *ring,
                                    struct givp_state *st,
                                    uint32_t expect_pkt_type,
                                    uint32_t expect_pkt_id,
                                    uint32_t expect_session_id,
                                    uint32_t max_polls,
                                    struct givp_hfi_decode_result *res,
                                    givp_log_fn log_fn,
                                    void *log_cookie)
{
    uint8_t rx_buf[GIVP_HFI_SESS_MSG_CAP];
    uint32_t i;

    for (i = 0u; i < max_polls; ++i) {
        uint32_t intr_st;
        uint32_t rx_bytes;
        uint32_t step_us;
        int qrc;

        intr_st = ops->mmio_read32(ops->cookie, GIVP_REG_WRAPPER_INTR_STATUS);
        if ((intr_st & GIVP_WRAPPER_INTR_A2HWD_BIT) != 0u) {
            if (res) {
                res->fw_err_code = GIVP_HFI_SYS_ERROR_WD_TIMEOUT;
                res->sfr_captured = givp_hfi_capture_sfr_msg(ring, res->sfr_msg);
            }
            return GIVP_ERR_HFI_SESS_FW_ERR;
        }
        if ((intr_st & GIVP_WRAPPER_INTR_A2HCPU_BIT) != 0u) {
            ops->mmio_write32(ops->cookie, GIVP_REG_CPU_CS_A2HSOFTINTCLR,
                              GIVP_A2HSOFTINTCLR_BIT);
        }

        rx_bytes = 0u;
        qrc = givp_hfi_queue_read(ops, ring, GIVP_HFI_QID_MSG,
                                  rx_buf, (uint32_t)sizeof(rx_buf), &rx_bytes, st);
        if (qrc == GIVP_OK && rx_bytes >= (uint32_t)sizeof(struct givp_hfi_header)) {
            int prc = givp_dec_ingest_msg(rx_buf, rx_bytes,
                                          expect_pkt_type, expect_pkt_id,
                                          expect_session_id, st, res,
                                          log_fn, log_cookie);
            if (prc > 0) {
                return GIVP_OK;
            }
            if (prc < 0) {
                if (res) {
                    res->sfr_captured = givp_hfi_capture_sfr_msg(ring, res->sfr_msg);
                }
                return GIVP_ERR_HFI_SESS_FW_ERR;
            }
        }

        step_us = (i < UINT32_C(200)) ? GIVP_POLL_DELAY_US : UINT32_C(1000);
        if (ops->delay_us(ops->cookie, step_us) != 0) {
            if (res) {
                res->sfr_captured = givp_hfi_capture_sfr_msg(ring, res->sfr_msg);
            }
            return GIVP_ERR_HFI_SESS_TMO;
        }
    }
    if (res) {
        res->sfr_captured = givp_hfi_capture_sfr_msg(ring, res->sfr_msg);
    }
    return GIVP_ERR_HFI_SESS_TMO;
}

static inline int givp_dec_queue_buf(const struct givp_ops *ops,
                                     struct givp_hfi_ring *ring,
                                     struct givp_state *st,
                                     uint32_t session_id,
                                     uint32_t port,
                                     uint32_t btype,
                                     uint32_t idx,
                                     uint64_t iova,
                                     uint32_t buf_bytes,
                                     uint32_t data_bytes,
                                     uint32_t flags)
{
    struct givp_hfi_buffer hbuf;
    uint8_t tx_buf[192];
    uint32_t pkt_id;
    uint32_t pkt_bytes;
    int rc;

    if (iova == 0u || buf_bytes == 0u) {
        return GIVP_ERR_ARG;
    }
    st->pas_step = GIVP_STEP_HFI_SESS_BUF;
    givp_memzero(&hbuf, sizeof(hbuf));
    hbuf.type         = btype;
    hbuf.index        = idx;
    hbuf.base_address = iova;
    hbuf.buffer_size  = (btype == GIVP_HFI_BUF_BITSTREAM)
        ? givp_align_up_u32(buf_bytes, 256u) : buf_bytes;
    hbuf.data_offset  = 0u;
    hbuf.data_size    = data_bytes;
    hbuf.flags        = flags;
    pkt_id = ring->next_packet_id++;
    pkt_bytes = givp_hfi_session_build_buffer_pkt(tx_buf, (uint32_t)sizeof(tx_buf),
                                                  ring->next_header_id++, pkt_id,
                                                  session_id, port, &hbuf);
    if (pkt_bytes == 0u) {
        return GIVP_ERR_HFI_SESS_BUF;
    }
    rc = givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, pkt_bytes, st);
    if (rc == GIVP_OK) {
        ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);
    }
    return rc;
}

static inline int givp_dec_send_out_cfg_and_psc(const struct givp_ops *ops,
                                                struct givp_hfi_ring *ring,
                                                struct givp_state *st,
                                                const struct givp_hfi_decode_cfg *cfg,
                                                const uint32_t *psc_props,
                                                uint32_t psc_count,
                                                struct givp_hfi_decode_result *res,
                                                givp_log_fn log_fn,
                                                void *log_cookie)
{
    uint8_t tx_buf[512];
    uint8_t stride_pay[8];
    uint8_t crop_pay[8];
    uint32_t dec_w;
    uint32_t dec_h;
    uint32_t stride_y;
    uint32_t scanline_y;
    uint32_t scanline_uv;
    uint32_t hdr_sz;
    uint32_t off;
    uint32_t step;
    uint32_t count;
    uint32_t pkt_id;
    uint32_t pkt_bytes;
    uint32_t i;
    int rc;

    dec_w = (res->psc_res != 0u) ? ((res->psc_res >> 16u) & UINT32_C(0xffff)) : cfg->width;
    dec_h = (res->psc_res != 0u) ? (res->psc_res & UINT32_C(0xffff)) : cfg->height;
    if (dec_w == 0u) {
        dec_w = cfg->width;
    }
    if (dec_h == 0u) {
        dec_h = cfg->height;
    }
    stride_y = givp_align_up_u32(dec_w, 128u);
    scanline_y = givp_align_up_u32(dec_h, 32u);
    scanline_uv = scanline_y / 2u;
    givp_wr32(stride_pay + 0, (stride_y << 16u) | (scanline_y & UINT32_C(0xffff)));
    givp_wr32(stride_pay + 4, (stride_y << 16u) | (scanline_uv & UINT32_C(0xffff)));

    /* 1. OPB_ENABLE=1 + COLOR_FORMAT=NV12 + LINEAR_STRIDE_SCANLINE on HFI_PORT_RAW. */
    hdr_sz = (uint32_t)sizeof(struct givp_hfi_header);
    givp_memzero(tx_buf, (size_t)hdr_sz);
    off = hdr_sz;
    count = 0u;

    step = givp_hfi_append_u32_pkt(tx_buf, (uint32_t)sizeof(tx_buf), off,
                                   GIVP_HFI_PROP_OPB_ENABLE, GIVP_HFI_HOST_FLAGS_NONE,
                                   GIVP_HFI_PAYLOAD_U32, GIVP_HFI_PORT_RAW,
                                   ring->next_packet_id++, 1u, 1u);
    if (step == 0u) {
        return GIVP_ERR_HFI_SESS_PROPS;
    }
    off += step;
    ++count;

    step = givp_hfi_append_u32_pkt(tx_buf, (uint32_t)sizeof(tx_buf), off,
                                   GIVP_HFI_PROP_COLOR_FORMAT, GIVP_HFI_HOST_FLAGS_NONE,
                                   GIVP_HFI_PAYLOAD_U32_ENUM, GIVP_HFI_PORT_RAW,
                                   ring->next_packet_id++, 1u, cfg->color_format);
    if (step == 0u) {
        return GIVP_ERR_HFI_SESS_PROPS;
    }
    off += step;
    ++count;

    step = givp_hfi_append_pkt_bytes(tx_buf, (uint32_t)sizeof(tx_buf), off,
                                     GIVP_HFI_PROP_LINEAR_STRIDE_SL, GIVP_HFI_HOST_FLAGS_NONE,
                                     GIVP_HFI_PAYLOAD_64_PACKED, GIVP_HFI_PORT_RAW,
                                     ring->next_packet_id++, stride_pay, 8u);
    if (step == 0u) {
        return GIVP_ERR_HFI_SESS_PROPS;
    }
    off += step;
    ++count;

    givp_wr32(tx_buf + 0, off);
    givp_wr32(tx_buf + 4, cfg->session_id);
    givp_wr32(tx_buf + 8, ring->next_header_id++);
    givp_wr32(tx_buf + 28, count);
    rc = givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, off, st);
    if (rc != GIVP_OK) {
        res->out_cfg_rc = (uint32_t)rc;
        return rc;
    }
    ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);
    res->out_cfg_rc = 0u;
    givp_sess_emit_rc(log_fn, log_cookie, "step=dec_out_cfg_done", 0u);

    /* 1b. Upstream iris_process_streamon_output(): update COMV_BUF_COUNT (if PSC
     * min_out differs and fits within our pre-sized COMV pool) and assert STAGE +
     * PIPE on HFI_PORT_NONE BEFORE SUBSCRIBE_MODE(PSC) + HFI_CMD_START(RAW). */
    {
        uint32_t work_stage = (dec_w < UINT32_C(1280) && dec_h < UINT32_C(720))
            ? GIVP_HFI_STAGE_1 : GIVP_HFI_STAGE_2;
        uint32_t work_pipe = GIVP_HFI_NUM_VPP_PIPES_SM8650;

        if (res->psc_min_out > 0u && res->psc_min_out != cfg->comv_count
            && res->psc_min_out <= GIVP_HFI_DEC_COMV_POOL_COUNT) {
            pkt_bytes = givp_hfi_session_build_u32_prop_pkt(
                tx_buf, (uint32_t)sizeof(tx_buf),
                ring->next_header_id++, ring->next_packet_id++,
                cfg->session_id, GIVP_HFI_PORT_BITSTREAM,
                GIVP_HFI_PROP_COMV_BUF_COUNT, GIVP_HFI_PAYLOAD_U32,
                res->psc_min_out);
            if (pkt_bytes == 0u
                || givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, pkt_bytes, st) != GIVP_OK) {
                return GIVP_ERR_HFI_SESS_PROPS;
            }
            ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);
        }

        pkt_bytes = givp_hfi_session_build_u32_prop_pkt(
            tx_buf, (uint32_t)sizeof(tx_buf),
            ring->next_header_id++, ring->next_packet_id++,
            cfg->session_id, GIVP_HFI_PORT_NONE,
            GIVP_HFI_PROP_STAGE, GIVP_HFI_PAYLOAD_U32, work_stage);
        if (pkt_bytes == 0u
            || givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, pkt_bytes, st) != GIVP_OK) {
            return GIVP_ERR_HFI_SESS_PROPS;
        }
        ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);

        pkt_bytes = givp_hfi_session_build_u32_prop_pkt(
            tx_buf, (uint32_t)sizeof(tx_buf),
            ring->next_header_id++, ring->next_packet_id++,
            cfg->session_id, GIVP_HFI_PORT_NONE,
            GIVP_HFI_PROP_PIPE, GIVP_HFI_PAYLOAD_U32, work_pipe);
        if (pkt_bytes == 0u
            || givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, pkt_bytes, st) != GIVP_OK) {
            return GIVP_ERR_HFI_SESS_PROPS;
        }
        ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);
    }

    /* 2. SUBSCRIBE_MODE(PORT_SETTINGS_CHANGE) on HFI_PORT_RAW. */
    pkt_id = ring->next_packet_id++;
    pkt_bytes = givp_hfi_session_build_subscribe_mode_pkt(
        tx_buf, (uint32_t)sizeof(tx_buf),
        ring->next_header_id++, pkt_id,
        cfg->session_id, GIVP_HFI_PORT_RAW,
        GIVP_HFI_MODE_PORT_SETTINGS_CHG,
        psc_props, psc_count);
    if (pkt_bytes == 0u) {
        rc = GIVP_ERR_HFI_SESS_START;
    } else {
        rc = givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, pkt_bytes, st);
        if (rc == GIVP_OK) {
            ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);
            rc = givp_dec_wait_ack(ops, ring, st,
                                   GIVP_HFI_CMD_SUBSCRIBE_MODE, pkt_id, cfg->session_id,
                                   cfg->start_polls, res, log_fn, log_cookie);
        }
    }
    res->out_sub_psc_rc = (uint32_t)rc;
    givp_sess_emit_rc(log_fn, log_cookie, "step=dec_out_sub_psc_done", (uint32_t)rc);

    /* 3. Echo the 9 PSC properties on HFI_PORT_RAW (exact upstream payload types:
     * CROP_OFFSETS = 64_PACKED 8 B, all other 8 = HFI_PAYLOAD_U32 4 B). */
    givp_memzero(tx_buf, (size_t)hdr_sz);
    off = hdr_sz;
    count = 0u;
    for (i = 0u; i < psc_count; ++i) {
        uint32_t prop = psc_props[i];
        uint32_t val = 0u;
        step = 0u;
        switch (prop) {
        case GIVP_HFI_PROP_BITSTREAM_RES:
            val = (res->psc_res != 0u) ? res->psc_res : ((dec_w << 16u) | dec_h);
            break;
        case GIVP_HFI_PROP_CROP_OFFSETS:
            givp_wr32(crop_pay + 0, res->psc_crop[0]);
            givp_wr32(crop_pay + 4, res->psc_crop[1]);
            step = givp_hfi_append_pkt_bytes(tx_buf, (uint32_t)sizeof(tx_buf), off,
                                             prop, GIVP_HFI_HOST_FLAGS_NONE,
                                             GIVP_HFI_PAYLOAD_64_PACKED, GIVP_HFI_PORT_RAW,
                                             ring->next_packet_id++, crop_pay, 8u);
            break;
        case GIVP_HFI_PROP_LUMA_CHROMA_BD:
            val = res->psc_bit_depth;
            break;
        case GIVP_HFI_PROP_CODED_FRAMES:
            val = res->psc_coded_frames;
            break;
        case GIVP_HFI_PROP_BUF_FW_MIN_OUT:
            val = (res->psc_min_out != 0u) ? res->psc_min_out : GIVP_HFI_DEC_DEFAULT_MIN_OUT;
            break;
        case GIVP_HFI_PROP_PIC_ORDER_CNT:
            val = res->psc_poc;
            break;
        case GIVP_HFI_PROP_PROFILE:
            val = res->psc_profile;
            break;
        case GIVP_HFI_PROP_LEVEL:
            val = res->psc_level;
            break;
        case GIVP_HFI_PROP_SIG_COLOR_INFO:
            val = res->psc_color_info;
            break;
        default:
            continue;
        }
        if (prop != GIVP_HFI_PROP_CROP_OFFSETS) {
            step = givp_hfi_append_u32_pkt(tx_buf, (uint32_t)sizeof(tx_buf), off,
                                           prop, GIVP_HFI_HOST_FLAGS_NONE,
                                           GIVP_HFI_PAYLOAD_U32, GIVP_HFI_PORT_RAW,
                                           ring->next_packet_id++, 1u, val);
        }
        if (step == 0u) {
            return GIVP_ERR_HFI_SESS_PROPS;
        }
        off += step;
        ++count;
    }
    if (count > 0u) {
        givp_wr32(tx_buf + 0, off);
        givp_wr32(tx_buf + 4, cfg->session_id);
        givp_wr32(tx_buf + 8, ring->next_header_id++);
        givp_wr32(tx_buf + 28, count);
        rc = givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, off, st);
        if (rc != GIVP_OK) {
            return rc;
        }
        ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);
    }

    /* 4. SUBSCRIBE_MODE(PROPERTY: PICTURE_TYPE, CABAC_SESSION) on HFI_PORT_RAW. */
    {
        static const uint32_t k_out_props[2] = {
            GIVP_HFI_PROP_PICTURE_TYPE,
            GIVP_HFI_PROP_CABAC_SESSION
        };
        pkt_id = ring->next_packet_id++;
        pkt_bytes = givp_hfi_session_build_subscribe_mode_pkt(
            tx_buf, (uint32_t)sizeof(tx_buf),
            ring->next_header_id++, pkt_id,
            cfg->session_id, GIVP_HFI_PORT_RAW,
            GIVP_HFI_MODE_PROPERTY,
            k_out_props, 2u);
        if (pkt_bytes == 0u) {
            rc = GIVP_ERR_HFI_SESS_START;
        } else {
            rc = givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, pkt_bytes, st);
            if (rc == GIVP_OK) {
                ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);
                rc = givp_dec_wait_ack(ops, ring, st,
                                       GIVP_HFI_CMD_SUBSCRIBE_MODE, pkt_id, cfg->session_id,
                                       cfg->start_polls, res, log_fn, log_cookie);
            }
        }
        res->out_sub_prop_rc = (uint32_t)rc;
        givp_sess_emit_rc(log_fn, log_cookie, "step=dec_out_sub_prop_done", (uint32_t)rc);
    }
    return GIVP_OK;
}

/* Upstream iris_vdec_streamon_input() -> iris_set_properties(OUTPUT_MPLANE) exact
 * 13-property sequence for SM8650 Iris v3.3 H.264 decoder:
 *   9x sm8550_vdec_input_config_params_default on HFI_PORT_BITSTREAM
 *   + BUFFER_HOST_MAX_COUNT (64, BITSTREAM)
 *   + STAGE (STAGE_1 < 720p else STAGE_2, PORT_NONE)
 *   + PIPE (num_vpp_pipe=4, PORT_NONE)
 *   + DEC_START_FROM_RAP_FRAME (1, BITSTREAM).
 * Does NOT send PORT_RAW properties before HFI_CMD_START(BITSTREAM). */
static inline int givp_dec_send_input_props(const struct givp_ops *ops,
                                            struct givp_hfi_ring *ring,
                                            struct givp_state *st,
                                            const struct givp_hfi_decode_cfg *cfg)
{
    uint8_t tx_buf[128];
    uint8_t crop_pay[8];
    uint32_t align_w;
    uint32_t align_h;
    uint32_t packed_res;
    uint32_t min_out;
    uint32_t work_stage;
    uint32_t hdr_sz;
    uint32_t step;
    uint32_t pkt_bytes;
    uint32_t i;
    int rc;

    struct prop_u32_item {
        uint32_t prop;
        uint32_t port;
        uint32_t pay_type;
        uint32_t value;
    };

    align_w = givp_align_up_u32(cfg->width, 16u);
    align_h = givp_align_up_u32(cfg->height, 16u);
    packed_res = ((align_w & UINT32_C(0xffff)) << 16u) | (align_h & UINT32_C(0xffff));
    min_out = (cfg->comv_count != 0u) ? cfg->comv_count : GIVP_HFI_DEC_DEFAULT_MIN_OUT;
    work_stage = (align_w < UINT32_C(1280) && align_h < UINT32_C(720))
        ? GIVP_HFI_STAGE_1 : GIVP_HFI_STAGE_2;

    st->pas_step = GIVP_STEP_HFI_SESS_PROPS;

    /* 0. HFI_PROP_DEC_DEFAULT_HEADER=0 (upstream iris_hfi_gen2_session_open). */
    pkt_bytes = givp_hfi_session_build_u32_prop_pkt(
        tx_buf, (uint32_t)sizeof(tx_buf),
        ring->next_header_id++, ring->next_packet_id++,
        cfg->session_id, GIVP_HFI_PORT_BITSTREAM,
        GIVP_HFI_PROP_DEC_DEFAULT_HDR, GIVP_HFI_PAYLOAD_U32, 0u);
    if (pkt_bytes == 0u) {
        return GIVP_ERR_HFI_SESS_PROPS;
    }
    rc = givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, pkt_bytes, st);
    if (rc != GIVP_OK) {
        return rc;
    }
    ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);

    /* 1. HFI_PROP_BITSTREAM_RESOLUTION (PORT_BITSTREAM, PAYLOAD_U32) */
    pkt_bytes = givp_hfi_session_build_u32_prop_pkt(
        tx_buf, (uint32_t)sizeof(tx_buf),
        ring->next_header_id++, ring->next_packet_id++,
        cfg->session_id, GIVP_HFI_PORT_BITSTREAM,
        GIVP_HFI_PROP_BITSTREAM_RES, GIVP_HFI_PAYLOAD_U32, packed_res);
    if (pkt_bytes == 0u) {
        return GIVP_ERR_HFI_SESS_PROPS;
    }
    rc = givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, pkt_bytes, st);
    if (rc != GIVP_OK) {
        return rc;
    }
    ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);

    /* 2. HFI_PROP_CROP_OFFSETS (PORT_BITSTREAM, PAYLOAD_64_PACKED, {0, 0}) */
    hdr_sz = (uint32_t)sizeof(struct givp_hfi_header);
    givp_memzero(tx_buf, (size_t)hdr_sz);
    givp_wr32(crop_pay + 0, 0u);
    givp_wr32(crop_pay + 4, 0u);
    step = givp_hfi_append_pkt_bytes(
        tx_buf, (uint32_t)sizeof(tx_buf), hdr_sz,
        GIVP_HFI_PROP_CROP_OFFSETS, GIVP_HFI_HOST_FLAGS_NONE,
        GIVP_HFI_PAYLOAD_64_PACKED, GIVP_HFI_PORT_BITSTREAM,
        ring->next_packet_id++, crop_pay, 8u);
    if (step == 0u) {
        return GIVP_ERR_HFI_SESS_PROPS;
    }
    pkt_bytes = hdr_sz + step;
    givp_wr32(tx_buf + 0, pkt_bytes);
    givp_wr32(tx_buf + 4, cfg->session_id);
    givp_wr32(tx_buf + 8, ring->next_header_id++);
    givp_wr32(tx_buf + 28, 1u);
    rc = givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, pkt_bytes, st);
    if (rc != GIVP_OK) {
        return rc;
    }
    ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);

    /* 3..13: remaining input config params + 4 decoder fw_caps (.set). */
    {
        const uint32_t is_hevc = (cfg->codec == GIVP_HFI_CODEC_DECODE_HEVC) ? 1u : 0u;
        const struct prop_u32_item items[11] = {
            { GIVP_HFI_PROP_LUMA_CHROMA_BD,  GIVP_HFI_PORT_BITSTREAM, GIVP_HFI_PAYLOAD_U32,       GIVP_HFI_BIT_DEPTH_8 },
            { GIVP_HFI_PROP_CODED_FRAMES,    GIVP_HFI_PORT_BITSTREAM, GIVP_HFI_PAYLOAD_U32,       GIVP_HFI_FRAME_MBS_ONLY_FLAG },
            { GIVP_HFI_PROP_BUF_FW_MIN_OUT,  GIVP_HFI_PORT_BITSTREAM, GIVP_HFI_PAYLOAD_U32,       min_out },
            { GIVP_HFI_PROP_PIC_ORDER_CNT,   GIVP_HFI_PORT_BITSTREAM, GIVP_HFI_PAYLOAD_U32,       0u },
            { GIVP_HFI_PROP_PROFILE,         GIVP_HFI_PORT_BITSTREAM, GIVP_HFI_PAYLOAD_U32_ENUM,  is_hevc ? UINT32_C(1) : GIVP_HFI_H264_PROFILE_HIGH },
            { GIVP_HFI_PROP_LEVEL,           GIVP_HFI_PORT_BITSTREAM, GIVP_HFI_PAYLOAD_U32_ENUM,  is_hevc ? UINT32_C(10) : GIVP_HFI_H264_LEVEL_6_1 },
            { GIVP_HFI_PROP_SIG_COLOR_INFO,  GIVP_HFI_PORT_BITSTREAM, GIVP_HFI_PAYLOAD_32_PACKED, GIVP_HFI_COLOR_INFO_UNSPEC },
            { GIVP_HFI_PROP_BUF_HOST_MAX_CNT,GIVP_HFI_PORT_BITSTREAM, GIVP_HFI_PAYLOAD_U32,       GIVP_HFI_DEFAULT_HOST_MAX_CNT },
            { GIVP_HFI_PROP_STAGE,           GIVP_HFI_PORT_NONE,      GIVP_HFI_PAYLOAD_U32,       work_stage },
            { GIVP_HFI_PROP_PIPE,            GIVP_HFI_PORT_NONE,      GIVP_HFI_PAYLOAD_U32,       GIVP_HFI_NUM_VPP_PIPES_SM8650 },
            { GIVP_HFI_PROP_DEC_RAP_START,   GIVP_HFI_PORT_BITSTREAM, GIVP_HFI_PAYLOAD_U32,       1u }
        };

        for (i = 0u; i < 11u; ++i) {
            if (is_hevc && items[i].prop == GIVP_HFI_PROP_PIC_ORDER_CNT) {
                continue;
            }
            pkt_bytes = givp_hfi_session_build_u32_prop_pkt(
                tx_buf, (uint32_t)sizeof(tx_buf),
                ring->next_header_id++, ring->next_packet_id++,
                cfg->session_id, items[i].port,
                items[i].prop, items[i].pay_type, items[i].value);
            if (pkt_bytes == 0u) {
                return GIVP_ERR_HFI_SESS_PROPS;
            }
            rc = givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, pkt_bytes, st);
            if (rc != GIVP_OK) {
                return rc;
            }
            ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);
        }
    }
    return GIVP_OK;
}

/* Explicit SM8650 Iris v3.3 H.264 IDR -> NV12 decode probe (`platform.vpu.h264_decode`):
 *   OPEN -> H.264 PROPS -> PERSIST -> BIN -> COMV_BUFFER_COUNT+COMV -> NON_COMV -> LINE ->
 *   SUBSCRIBE_MODE(PSC + NO_OUTPUT) -> START(BITSTREAM) -> BUFFER(BITSTREAM) ->
 *   wait SETTINGS_CHANGE -> OPB_ENABLE + COLOR_FORMAT + LINEAR_STRIDE_SL ->
 *   SUBSCRIBE_MODE(PSC) + echo 9 PSC props + SUBSCRIBE_MODE(PROPERTY) -> START(RAW) ->
 *   DPB + RAW pools -> RESUME_DRC (if PSC_LAST) -> DRAIN(BITSTREAM) -> poll BUF_DONE(RAW) ->
 *   ordered teardown STOP(RAW) -> STOP(BITSTREAM) -> CLOSE -> optional PC_PREP + SHUTDOWN. */
static inline int givp_hfi_decode_h264_probe(const struct givp_ops *ops,
                                             struct givp_hfi_ring *ring,
                                             struct givp_state *st,
                                             const struct givp_hfi_decode_cfg *cfg_in,
                                             uint32_t run_teardown,
                                             givp_log_fn log_fn,
                                             void *log_cookie,
                                             struct givp_hfi_decode_result *out)
{
    static const uint32_t k_psc_props[9] = {
        GIVP_HFI_PROP_BITSTREAM_RES,
        GIVP_HFI_PROP_CROP_OFFSETS,
        GIVP_HFI_PROP_LUMA_CHROMA_BD,
        GIVP_HFI_PROP_CODED_FRAMES,
        GIVP_HFI_PROP_BUF_FW_MIN_OUT,
        GIVP_HFI_PROP_PIC_ORDER_CNT,
        GIVP_HFI_PROP_PROFILE,
        GIVP_HFI_PROP_LEVEL,
        GIVP_HFI_PROP_SIG_COLOR_INFO
    };
    static const uint32_t k_in_props[1] = {
        GIVP_HFI_PROP_NO_OUTPUT
    };
    struct givp_hfi_decode_cfg cfg;
    struct givp_hfi_decode_result local_res;
    struct givp_hfi_decode_result *res;
    struct givp_hfi_session_result sres;
    uint8_t tx_buf[192];
    uint8_t rx_buf[GIVP_HFI_SESS_MSG_CAP];
    uint32_t pkt_id;
    uint32_t pkt_bytes;
    uint32_t i;
    uint32_t quiet_after_evt;
    uint32_t prev_events;
    uint32_t drc_resumed;
    uint32_t drain_sent;
    int overall_rc;
    int rc;

    if (!givp_ops_valid(ops) || !ring || !ring->initialized || !st || !cfg_in) {
        return GIVP_ERR_ARG;
    }
    if (!st->hfi_sys_init_ack) {
        return GIVP_ERR_STATE;
    }
    if (cfg_in->input_iova == 0u || cfg_in->input_buf_bytes == 0u
        || cfg_in->input_data_bytes == 0u
        || cfg_in->input_data_bytes > cfg_in->input_buf_bytes) {
        return GIVP_ERR_ARG;
    }

    cfg = *cfg_in;
    if (cfg.session_id == 0u) {
        cfg.session_id = GIVP_DEFAULT_SESS_ID;
    }
    if (cfg.width == 0u) {
        cfg.width = GIVP_DEFAULT_SESS_WIDTH;
    }
    if (cfg.height == 0u) {
        cfg.height = GIVP_DEFAULT_SESS_HEIGHT;
    }
    if (cfg.color_format == 0u) {
        cfg.color_format = GIVP_HFI_COLOR_FMT_NV12;
    }
    if (cfg.comv_count == 0u) {
        cfg.comv_count = GIVP_HFI_DEC_DEFAULT_MIN_OUT;
    }
    if (cfg.open_polls == 0u) {
        cfg.open_polls = GIVP_DEFAULT_SESS_POLLS;
    }
    if (cfg.start_polls == 0u) {
        cfg.start_polls = GIVP_DEFAULT_SESS_POLLS;
    }
    if (cfg.dec_polls == 0u) {
        cfg.dec_polls = GIVP_DEFAULT_DEC_POLLS;
    }
    if (cfg.output_polls == 0u) {
        cfg.output_polls = GIVP_DEFAULT_DEC_POLLS;
    }
    if (cfg.stop_polls == 0u) {
        cfg.stop_polls = GIVP_DEFAULT_SESS_POLLS;
    }
    if (cfg.close_polls == 0u) {
        cfg.close_polls = GIVP_DEFAULT_SESS_POLLS;
    }

    if (cfg.codec == 0u) {
        cfg.codec = GIVP_HFI_CODEC_DECODE_AVC;
    }
    res = out ? out : &local_res;
    givp_memzero(res, sizeof(*res));
    givp_memzero(&sres, sizeof(sres));
    res->session_id = cfg.session_id;
    overall_rc = GIVP_OK;
    drc_resumed = 0u;
    drain_sent = 0u;

    if (log_fn) {
        log_fn(log_cookie, "step=dec_open_send");
    }
    rc = givp_hfi_session_open(ops, ring, st, cfg.session_id,
                               cfg.codec, cfg.open_polls, &sres);
    res->open_rc = (uint32_t)rc;
    res->open_acked = sres.open_acked;
    if (sres.fw_session_id != 0u) {
        res->fw_session_id = sres.fw_session_id;
    }
    if (sres.fw_err_code != 0u) {
        res->fw_err_code = sres.fw_err_code;
    }
    if (sres.sfr_captured) {
        res->sfr_captured = 1u;
        givp_memcpy(res->sfr_msg, sres.sfr_msg, sizeof(res->sfr_msg));
    }
    givp_sess_emit_rc(log_fn, log_cookie, "step=dec_open_done", (uint32_t)rc);
    if (rc != GIVP_OK) {
        overall_rc = rc;
    }

    if (overall_rc == GIVP_OK) {
        rc = givp_dec_send_input_props(ops, ring, st, &cfg);
        res->props_rc = (uint32_t)rc;
        givp_sess_emit_rc(log_fn, log_cookie, "step=dec_props_done", (uint32_t)rc);
        if (rc != GIVP_OK) {
            overall_rc = rc;
        }
    }

    /* Upstream iris_vdec_streamon_input(): queue PERSIST + BIN + COMV(with count prop)
     * + NON_COMV + LINE BEFORE SUBSCRIBE_MODE + HFI_CMD_START(BITSTREAM). */
    if (overall_rc == GIVP_OK && cfg.persist_iova != 0u && cfg.persist_bytes != 0u) {
        rc = givp_dec_queue_buf(ops, ring, st, cfg.session_id, GIVP_HFI_PORT_NONE,
                                GIVP_HFI_BUF_PERSIST, 0u, cfg.persist_iova,
                                cfg.persist_bytes, 0u, GIVP_HFI_BUF_HOST_FLAG_CB_NSEC);
        res->persist_rc = (uint32_t)rc;
        givp_sess_emit_rc(log_fn, log_cookie, "step=dec_persist_done", (uint32_t)rc);
        if (rc != GIVP_OK) {
            overall_rc = rc;
        }
    }
    if (overall_rc == GIVP_OK && cfg.bin_iova != 0u && cfg.bin_bytes != 0u) {
        rc = givp_dec_queue_buf(ops, ring, st, cfg.session_id, GIVP_HFI_PORT_BITSTREAM,
                                GIVP_HFI_BUF_BIN, 0u, cfg.bin_iova,
                                cfg.bin_bytes, 0u, GIVP_HFI_BUF_HOST_FLAG_CB_NSEC);
        res->bin_rc = (uint32_t)rc;
        givp_sess_emit_rc(log_fn, log_cookie, "step=dec_bin_done", (uint32_t)rc);
        if (rc != GIVP_OK) {
            overall_rc = rc;
        }
    }
    if (overall_rc == GIVP_OK && cfg.comv_iova != 0u && cfg.comv_bytes != 0u) {
        pkt_id = ring->next_packet_id++;
        pkt_bytes = givp_hfi_session_build_u32_prop_pkt(
            tx_buf, (uint32_t)sizeof(tx_buf),
            ring->next_header_id++, pkt_id,
            cfg.session_id, GIVP_HFI_PORT_BITSTREAM,
            GIVP_HFI_PROP_COMV_BUF_COUNT, GIVP_HFI_PAYLOAD_U32,
            cfg.comv_count);
        if (pkt_bytes == 0u) {
            rc = GIVP_ERR_HFI_SESS_BUF;
        } else {
            rc = givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, pkt_bytes, st);
            if (rc == GIVP_OK) {
                ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);
                rc = givp_dec_queue_buf(ops, ring, st, cfg.session_id, GIVP_HFI_PORT_BITSTREAM,
                                        GIVP_HFI_BUF_COMV, 0u, cfg.comv_iova,
                                        cfg.comv_bytes, 0u, GIVP_HFI_BUF_HOST_FLAG_CB_NSEC);
            }
        }
        res->comv_rc = (uint32_t)rc;
        givp_sess_emit_rc(log_fn, log_cookie, "step=dec_comv_done", (uint32_t)rc);
        if (rc != GIVP_OK) {
            overall_rc = rc;
        }
    }
    if (overall_rc == GIVP_OK && cfg.non_comv_iova != 0u && cfg.non_comv_bytes != 0u) {
        rc = givp_dec_queue_buf(ops, ring, st, cfg.session_id, GIVP_HFI_PORT_BITSTREAM,
                                GIVP_HFI_BUF_NON_COMV, 0u, cfg.non_comv_iova,
                                cfg.non_comv_bytes, 0u, GIVP_HFI_BUF_HOST_FLAG_CB_NSEC);
        res->non_comv_rc = (uint32_t)rc;
        givp_sess_emit_rc(log_fn, log_cookie, "step=dec_non_comv_done", (uint32_t)rc);
        if (rc != GIVP_OK) {
            overall_rc = rc;
        }
    }
    if (overall_rc == GIVP_OK && cfg.line_iova != 0u && cfg.line_bytes != 0u) {
        rc = givp_dec_queue_buf(ops, ring, st, cfg.session_id, GIVP_HFI_PORT_BITSTREAM,
                                GIVP_HFI_BUF_LINE, 0u, cfg.line_iova,
                                cfg.line_bytes, 0u, GIVP_HFI_BUF_HOST_FLAG_CB_NSEC);
        res->line_rc = (uint32_t)rc;
        givp_sess_emit_rc(log_fn, log_cookie, "step=dec_line_done", (uint32_t)rc);
        if (rc != GIVP_OK) {
            overall_rc = rc;
        }
    }

    /* Subscribe to port settings change and NO_OUTPUT on HFI_PORT_BITSTREAM. */
    if (overall_rc == GIVP_OK) {
        st->pas_step = GIVP_STEP_HFI_SESS_START;
        pkt_id = ring->next_packet_id++;
        pkt_bytes = givp_hfi_session_build_subscribe_mode_pkt(
            tx_buf, (uint32_t)sizeof(tx_buf),
            ring->next_header_id++, pkt_id,
            cfg.session_id, GIVP_HFI_PORT_BITSTREAM,
            GIVP_HFI_MODE_PORT_SETTINGS_CHG,
            k_psc_props, 9u);
        if (pkt_bytes == 0u) {
            rc = GIVP_ERR_HFI_SESS_START;
        } else {
            rc = givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, pkt_bytes, st);
            if (rc == GIVP_OK) {
                ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);
                rc = givp_dec_wait_ack(ops, ring, st,
                                       GIVP_HFI_CMD_SUBSCRIBE_MODE, pkt_id, cfg.session_id,
                                       cfg.start_polls, res, log_fn, log_cookie);
            }
        }
        res->sub_psc_rc = (uint32_t)rc;
        givp_sess_emit_rc(log_fn, log_cookie, "step=dec_sub_psc_done", (uint32_t)rc);
    }

    if (overall_rc == GIVP_OK) {
        pkt_id = ring->next_packet_id++;
        pkt_bytes = givp_hfi_session_build_subscribe_mode_pkt(
            tx_buf, (uint32_t)sizeof(tx_buf),
            ring->next_header_id++, pkt_id,
            cfg.session_id, GIVP_HFI_PORT_BITSTREAM,
            GIVP_HFI_MODE_PROPERTY,
            k_in_props, 1u);
        if (pkt_bytes == 0u) {
            rc = GIVP_ERR_HFI_SESS_START;
        } else {
            rc = givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, pkt_bytes, st);
            if (rc == GIVP_OK) {
                ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);
                rc = givp_dec_wait_ack(ops, ring, st,
                                       GIVP_HFI_CMD_SUBSCRIBE_MODE, pkt_id, cfg.session_id,
                                       cfg.start_polls, res, log_fn, log_cookie);
            }
        }
        res->sub_prop_rc = (uint32_t)rc;
        givp_sess_emit_rc(log_fn, log_cookie, "step=dec_sub_prop_done", (uint32_t)rc);
    }

    if (overall_rc == GIVP_OK) {
        st->pas_step = GIVP_STEP_HFI_SESS_START;
        pkt_id = ring->next_packet_id++;
        pkt_bytes = givp_hfi_session_build_start_pkt(
            tx_buf, (uint32_t)sizeof(tx_buf),
            ring->next_header_id++, pkt_id,
            cfg.session_id, GIVP_HFI_PORT_BITSTREAM);
        if (pkt_bytes == 0u) {
            rc = GIVP_ERR_HFI_SESS_START;
        } else {
            rc = givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, pkt_bytes, st);
            if (rc == GIVP_OK) {
                ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);
                rc = givp_dec_wait_ack(ops, ring, st,
                                       GIVP_HFI_CMD_START, pkt_id, cfg.session_id,
                                       cfg.start_polls, res, log_fn, log_cookie);
            }
        }
        res->start_rc = (uint32_t)rc;
        if (rc == GIVP_OK) {
            res->start_acked = 1u;
        } else {
            overall_rc = rc;
        }
        givp_sess_emit_rc(log_fn, log_cookie, "step=dec_start_done", (uint32_t)rc);
    }

    /* Queue the H.264 Annex-B IDR input bitstream buffer and wait for SETTINGS_CHANGE. */
    if (overall_rc == GIVP_OK) {
        rc = givp_dec_queue_buf(ops, ring, st, cfg.session_id, GIVP_HFI_PORT_BITSTREAM,
                                GIVP_HFI_BUF_BITSTREAM, 0u, cfg.input_iova,
                                cfg.input_buf_bytes, cfg.input_data_bytes,
                                GIVP_HFI_BUF_HOST_FLAG_CB_NSEC);
        res->buf_rc = (uint32_t)rc;
        givp_sess_emit_rc(log_fn, log_cookie, "step=dec_buf_done", (uint32_t)rc);
        if (rc != GIVP_OK) {
            overall_rc = rc;
        } else {
            quiet_after_evt = 0u;
            prev_events = 0u;
            for (i = 0u; i < cfg.dec_polls; ++i) {
                uint32_t intr_st;
                uint32_t rx_bytes;
                uint32_t step_us;
                uint32_t cur_events;
                int qrc;

                intr_st = ops->mmio_read32(ops->cookie, GIVP_REG_WRAPPER_INTR_STATUS);
                if ((intr_st & GIVP_WRAPPER_INTR_A2HWD_BIT) != 0u) {
                    res->fw_err_code = GIVP_HFI_SYS_ERROR_WD_TIMEOUT;
                    res->sfr_captured = givp_hfi_capture_sfr_msg(ring, res->sfr_msg);
                    overall_rc = GIVP_ERR_HFI_SESS_FW_ERR;
                    break;
                }
                if ((intr_st & GIVP_WRAPPER_INTR_A2HCPU_BIT) != 0u) {
                    ops->mmio_write32(ops->cookie, GIVP_REG_CPU_CS_A2HSOFTINTCLR,
                                      GIVP_A2HSOFTINTCLR_BIT);
                }

                rx_bytes = 0u;
                qrc = givp_hfi_queue_read(ops, ring, GIVP_HFI_QID_MSG,
                                          rx_buf, (uint32_t)sizeof(rx_buf), &rx_bytes, st);
                if (qrc == GIVP_OK && rx_bytes >= (uint32_t)sizeof(struct givp_hfi_header)) {
                    int prc = givp_dec_ingest_msg(rx_buf, rx_bytes,
                                                  0u, 0u, cfg.session_id,
                                                  st, res, log_fn, log_cookie);
                    if (prc < 0) {
                        res->sfr_captured = givp_hfi_capture_sfr_msg(ring, res->sfr_msg);
                        overall_rc = GIVP_ERR_HFI_SESS_FW_ERR;
                        break;
                    }
                    if (res->seq_chg > 0u && res->psc_res != 0u && res->psc_min_out != 0u) {
                        if (cfg.raw_base_iova != 0u || res->buf_done > 0u) {
                            break;
                        }
                    }
                }

                cur_events = res->seq_chg + res->buf_done + res->info_n;
                if (cur_events > prev_events) {
                    prev_events = cur_events;
                    quiet_after_evt = 0u;
                } else if (cur_events > 0u) {
                    ++quiet_after_evt;
                    if (quiet_after_evt >= 20u) {
                        break;
                    }
                }

                step_us = (i < UINT32_C(200)) ? GIVP_POLL_DELAY_US : UINT32_C(1000);
                if (ops->delay_us(ops->cookie, step_us) != 0) {
                    break;
                }
            }
            givp_sess_emit_rc(log_fn, log_cookie, "step=dec_poll_done", (uint32_t)overall_rc);
        }
    }

    /* Output streamon on SETTINGS_CHANGE when caller supplied RAW/DPB pools. */
    if (overall_rc == GIVP_OK && res->seq_chg > 0u
        && cfg.raw_base_iova != 0u && cfg.raw_stride_bytes != 0u && cfg.raw_pool_count > 0u) {
        rc = givp_dec_send_out_cfg_and_psc(ops, ring, st, &cfg, k_psc_props, 9u,
                                           res, log_fn, log_cookie);
        if (rc != GIVP_OK) {
            overall_rc = rc;
        }
    }

    if (overall_rc == GIVP_OK && res->seq_chg > 0u
        && cfg.raw_base_iova != 0u && cfg.raw_stride_bytes != 0u && cfg.raw_pool_count > 0u) {
        st->pas_step = GIVP_STEP_HFI_SESS_START;
        pkt_id = ring->next_packet_id++;
        pkt_bytes = givp_hfi_session_build_start_pkt(
            tx_buf, (uint32_t)sizeof(tx_buf),
            ring->next_header_id++, pkt_id,
            cfg.session_id, GIVP_HFI_PORT_RAW);
        if (pkt_bytes == 0u) {
            rc = GIVP_ERR_HFI_SESS_START;
        } else {
            rc = givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, pkt_bytes, st);
            if (rc == GIVP_OK) {
                ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);
                rc = givp_dec_wait_ack(ops, ring, st,
                                       GIVP_HFI_CMD_START, pkt_id, cfg.session_id,
                                       cfg.start_polls, res, log_fn, log_cookie);
            }
        }
        res->out_start_rc = (uint32_t)rc;
        if (rc == GIVP_OK) {
            res->out_started = 1u;
        } else {
            overall_rc = rc;
        }
        givp_sess_emit_rc(log_fn, log_cookie, "step=dec_out_start_done", (uint32_t)rc);
    }

    /* Queue DPB (QC08C) and RAW (NV12) output buffers on HFI_PORT_RAW. */
    if (overall_rc == GIVP_OK && res->out_started) {
        uint32_t min_out = (res->psc_min_out != 0u) ? res->psc_min_out : GIVP_HFI_DEC_DEFAULT_MIN_OUT;
        uint32_t dpb_n = (cfg.dpb_base_iova != 0u && cfg.dpb_stride_bytes != 0u && cfg.dpb_pool_count > 0u)
            ? givp_hfi_min_u32(min_out, cfg.dpb_pool_count) : 0u;
        uint32_t raw_n = givp_hfi_min_u32(min_out, cfg.raw_pool_count);

        for (i = 0u; i < dpb_n; ++i) {
            rc = givp_dec_queue_buf(ops, ring, st, cfg.session_id, GIVP_HFI_PORT_RAW,
                                    GIVP_HFI_BUF_DPB, i,
                                    cfg.dpb_base_iova + (uint64_t)i * (uint64_t)cfg.dpb_stride_bytes,
                                    cfg.dpb_stride_bytes, 0u, GIVP_HFI_BUF_HOST_FLAG_CB_NSEC);
            if (rc != GIVP_OK) {
                res->dpb_rc = (uint32_t)rc;
                overall_rc = rc;
                break;
            }
        }
        if (dpb_n > 0u) {
            givp_sess_emit_rc(log_fn, log_cookie, "step=dec_dpb_done", res->dpb_rc);
        }

        if (overall_rc == GIVP_OK) {
            for (i = 0u; i < raw_n; ++i) {
                rc = givp_dec_queue_buf(ops, ring, st, cfg.session_id, GIVP_HFI_PORT_RAW,
                                        GIVP_HFI_BUF_RAW, i,
                                        cfg.raw_base_iova + (uint64_t)i * (uint64_t)cfg.raw_stride_bytes,
                                        cfg.raw_stride_bytes, 0u, GIVP_HFI_BUF_HOST_FLAG_CB_NSEC);
                if (rc != GIVP_OK) {
                    res->raw_rc = (uint32_t)rc;
                    overall_rc = rc;
                    break;
                }
            }
            givp_sess_emit_rc(log_fn, log_cookie, "step=dec_raw_done", res->raw_rc);
        }

        /* Resume DRC after SETTINGS_CHANGE (initial PSC or mid-stream PSC_LAST)
         * on both ports before draining so Iris v3.3 unpauses and writes NV12 output. */
        if (overall_rc == GIVP_OK && (res->psc_last || res->seq_chg > 0u) && !drc_resumed) {
            uint32_t rports[2] = { GIVP_HFI_PORT_BITSTREAM, GIVP_HFI_PORT_RAW };
            uint32_t rp;
            for (rp = 0u; rp < 2u; ++rp) {
                pkt_bytes = givp_hfi_session_build_resume_pkt(
                    tx_buf, (uint32_t)sizeof(tx_buf),
                    ring->next_header_id++, ring->next_packet_id++,
                    cfg.session_id, rports[rp], GIVP_HFI_CMD_SETTINGS_CHANGE);
                if (pkt_bytes > 0u && givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, pkt_bytes, st) == GIVP_OK) {
                    ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);
                }
            }
            drc_resumed = 1u;
            givp_sess_emit_rc(log_fn, log_cookie, "step=dec_resume_drc", 0u);
        }

        /* Send HFI_CMD_DRAIN(BITSTREAM) to flush single-frame IDR out to RAW. */
        if (overall_rc == GIVP_OK && !drain_sent) {
            pkt_bytes = givp_hfi_session_build_drain_pkt(
                tx_buf, (uint32_t)sizeof(tx_buf),
                ring->next_header_id++, ring->next_packet_id++,
                cfg.session_id, GIVP_HFI_PORT_BITSTREAM);
            if (pkt_bytes > 0u && givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, pkt_bytes, st) == GIVP_OK) {
                ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);
                drain_sent = 1u;
                res->drained = 1u;
                givp_sess_emit_rc(log_fn, log_cookie, "step=dec_drain_sent", 0u);
            }
        }

        /* Poll MSGQ for BUF_DONE(RAW) with decoded NV12 frame. */
        if (overall_rc == GIVP_OK) {
            quiet_after_evt = 0u;
            prev_events = res->out_buf_done;
            for (i = 0u; i < cfg.output_polls; ++i) {
                uint32_t intr_st;
                uint32_t rx_bytes;
                uint32_t step_us;
                int qrc;

                intr_st = ops->mmio_read32(ops->cookie, GIVP_REG_WRAPPER_INTR_STATUS);
                if ((intr_st & GIVP_WRAPPER_INTR_A2HWD_BIT) != 0u) {
                    res->fw_err_code = GIVP_HFI_SYS_ERROR_WD_TIMEOUT;
                    res->sfr_captured = givp_hfi_capture_sfr_msg(ring, res->sfr_msg);
                    overall_rc = GIVP_ERR_HFI_SESS_FW_ERR;
                    break;
                }
                if ((intr_st & GIVP_WRAPPER_INTR_A2HCPU_BIT) != 0u) {
                    ops->mmio_write32(ops->cookie, GIVP_REG_CPU_CS_A2HSOFTINTCLR,
                                      GIVP_A2HSOFTINTCLR_BIT);
                }

                rx_bytes = 0u;
                qrc = givp_hfi_queue_read(ops, ring, GIVP_HFI_QID_MSG,
                                          rx_buf, (uint32_t)sizeof(rx_buf), &rx_bytes, st);
                if (qrc == GIVP_OK && rx_bytes >= (uint32_t)sizeof(struct givp_hfi_header)) {
                    int prc = givp_dec_ingest_msg(rx_buf, rx_bytes,
                                                  0u, 0u, cfg.session_id,
                                                  st, res, log_fn, log_cookie);
                    if (prc < 0) {
                        res->sfr_captured = givp_hfi_capture_sfr_msg(ring, res->sfr_msg);
                        overall_rc = GIVP_ERR_HFI_SESS_FW_ERR;
                        break;
                    }
                    if (res->psc_last && !drc_resumed) {
                        uint32_t rports[2] = { GIVP_HFI_PORT_BITSTREAM, GIVP_HFI_PORT_RAW };
                        uint32_t rp;
                        for (rp = 0u; rp < 2u; ++rp) {
                            pkt_bytes = givp_hfi_session_build_resume_pkt(
                                tx_buf, (uint32_t)sizeof(tx_buf),
                                ring->next_header_id++, ring->next_packet_id++,
                                cfg.session_id, rports[rp], GIVP_HFI_CMD_SETTINGS_CHANGE);
                            if (pkt_bytes > 0u && givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, pkt_bytes, st) == GIVP_OK) {
                                ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);
                            }
                        }
                        drc_resumed = 1u;
                        givp_sess_emit_rc(log_fn, log_cookie, "step=dec_resume_drc", 0u);
                    }
                    if (res->out_buf_done > 0u && res->out_buf_done_bytes > 0u) {
                        break;
                    }
                }

                if (res->out_buf_done > prev_events) {
                    prev_events = res->out_buf_done;
                    quiet_after_evt = 0u;
                } else if (res->out_buf_done > 0u) {
                    ++quiet_after_evt;
                    if (quiet_after_evt >= 20u) {
                        break;
                    }
                }

                step_us = (i < UINT32_C(200)) ? GIVP_POLL_DELAY_US : UINT32_C(1000);
                if (ops->delay_us(ops->cookie, step_us) != 0) {
                    break;
                }
            }
            givp_sess_emit_rc(log_fn, log_cookie, "step=dec_out_poll_done", (uint32_t)overall_rc);
        }
    }

    /* Ordered teardown: STOP(RAW) -> STOP(BITSTREAM) -> CLOSE -> PC_PREP -> SHUTDOWN. */
    if (res->out_started) {
        st->pas_step = GIVP_STEP_HFI_SESS_STOP;
        pkt_id = ring->next_packet_id++;
        pkt_bytes = givp_hfi_session_build_stop_pkt(
            tx_buf, (uint32_t)sizeof(tx_buf),
            ring->next_header_id++, pkt_id,
            cfg.session_id, GIVP_HFI_PORT_RAW);
        if (pkt_bytes == 0u) {
            rc = GIVP_ERR_HFI_SESS_STOP;
        } else {
            rc = givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, pkt_bytes, st);
            if (rc == GIVP_OK) {
                ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);
                rc = givp_dec_wait_ack(ops, ring, st,
                                       GIVP_HFI_CMD_STOP, pkt_id, cfg.session_id,
                                       cfg.stop_polls, res, log_fn, log_cookie);
            }
        }
        res->out_stop_rc = (uint32_t)rc;
        if (rc == GIVP_OK) {
            res->out_stop_acked = 1u;
        } else if (overall_rc == GIVP_OK) {
            overall_rc = rc;
        }
        givp_sess_emit_rc(log_fn, log_cookie, "step=dec_out_stop_done", (uint32_t)rc);
    }

    if (res->start_acked) {
        st->pas_step = GIVP_STEP_HFI_SESS_STOP;
        pkt_id = ring->next_packet_id++;
        pkt_bytes = givp_hfi_session_build_stop_pkt(
            tx_buf, (uint32_t)sizeof(tx_buf),
            ring->next_header_id++, pkt_id,
            cfg.session_id, GIVP_HFI_PORT_BITSTREAM);
        if (pkt_bytes == 0u) {
            rc = GIVP_ERR_HFI_SESS_STOP;
        } else {
            rc = givp_hfi_queue_write(ops, ring, GIVP_HFI_QID_CMD, tx_buf, pkt_bytes, st);
            if (rc == GIVP_OK) {
                ops->mmio_write32(ops->cookie, GIVP_REG_CPU_IC_SOFTINT, GIVP_SOFTINT_H2A_BIT);
                rc = givp_dec_wait_ack(ops, ring, st,
                                       GIVP_HFI_CMD_STOP, pkt_id, cfg.session_id,
                                       cfg.stop_polls, res, log_fn, log_cookie);
            }
        }
        res->stop_rc = (uint32_t)rc;
        if (rc == GIVP_OK) {
            res->stop_acked = 1u;
        } else if (overall_rc == GIVP_OK) {
            overall_rc = rc;
        }
        givp_sess_emit_rc(log_fn, log_cookie, "step=dec_stop_done", (uint32_t)rc);
    }

    if (res->open_acked) {
        givp_memzero(&sres, sizeof(sres));
        rc = givp_hfi_session_close(ops, ring, st, cfg.session_id, cfg.close_polls, &sres);
        res->close_rc = (uint32_t)rc;
        res->close_acked = sres.close_acked;
        if (sres.fw_err_code != 0u && res->fw_err_code == 0u) {
            res->fw_err_code = sres.fw_err_code;
        }
        if (sres.sfr_captured && !res->sfr_captured) {
            res->sfr_captured = 1u;
            givp_memcpy(res->sfr_msg, sres.sfr_msg, sizeof(res->sfr_msg));
        }
        if (rc != GIVP_OK && overall_rc == GIVP_OK) {
            overall_rc = rc;
        }
        givp_sess_emit_rc(log_fn, log_cookie, "step=dec_close_done", (uint32_t)rc);
    }

    if (run_teardown) {
        int pc_rc;
        int sd_rc;

        res->teardown_ran = 1u;
        pc_rc = givp_hfi_sys_pc_prep(ops, ring, st, GIVP_DEFAULT_PC_POLLS);
        res->pc_rc = (uint32_t)pc_rc;
        givp_sess_emit_rc(log_fn, log_cookie, "step=pc_prep_done", (uint32_t)pc_rc);

        sd_rc = givp_pas_shutdown(ops, st);
        res->shutdown_rc = (uint32_t)sd_rc;
        givp_sess_emit_rc(log_fn, log_cookie, "step=shutdown_done", (uint32_t)sd_rc);

        if (overall_rc == GIVP_OK && sd_rc != GIVP_OK) {
            overall_rc = sd_rc;
        }
    }

    return overall_rc;
}

/* ==========================================================================
 * 10. SM8650 apps_smmu@15000000 Stage-1 4 KiB 3-Level LPAE Mapper (SID 0x1940)
 * ==========================================================================
 * Mirrors the exact live-verified Ace 5 QSMMU-v500 (apps_smmu@15000000)
 * register geometry, bank allocation, and Gunyah-safe teardown order proven
 * by giulia_wifi_smmu.h (never writes CBAR=0 on release; faults owned S2CR
 * before disabling SCTLR and invalidating TLB by ASID; restores SMR before
 * S2CR). Maps 32-bit Iris non_secure_cb IOVAs [0x25800000..0x25a00000) to
 * 36-bit XNU DRAM physical pages using 3-level 4 KiB LPAE tables (L1->L2->L3).
 */

enum givp_smmu_result {
    GIVP_SMMU_OK             = 0,
    GIVP_SMMU_ERR_ARG        = 1,
    GIVP_SMMU_ERR_NOT_QUIES  = 2,
    GIVP_SMMU_ERR_GEOMETRY   = 3,
    GIVP_SMMU_ERR_SHARED_SID = 4,
    GIVP_SMMU_ERR_NO_SLOT    = 5,
    GIVP_SMMU_ERR_NO_CB      = 6,
    GIVP_SMMU_ERR_BUSY       = 7,
    GIVP_SMMU_ERR_WRITE      = 8,
    GIVP_SMMU_ERR_TLB_TMO    = 9,
    GIVP_SMMU_ERR_RESTORE    = 10
};

struct givp_smmu_io {
    void *cookie;
    uint32_t (*read32)(void *cookie, uint32_t offset);
    void (*write32)(void *cookie, uint32_t offset, uint32_t value);
    int (*delay_us)(void *cookie, uint32_t usec);
    int (*quiescent)(void *cookie);
    int (*clean)(void *cookie, const void *va, size_t bytes);
};

struct givp_smmu_region {
    uint64_t pa;
    uint32_t iova;
    uint32_t bytes;
};

#define GIVP_SMMU_EXTRA_SID_MAX         UINT32_C(4)

struct givp_smmu_map_spec {
    uint64_t table_pa;
    uint64_t qtbl_pa;
    uint64_t sfr_pa;
    uint64_t buf_pa;
    const struct givp_smmu_region *extra_regions;
    uint32_t qtbl_iova;
    uint32_t qtbl_bytes;
    uint32_t sfr_iova;
    uint32_t sfr_bytes;
    uint32_t buf_iova;
    uint32_t buf_bytes;
    uint32_t sid;
    uint32_t use_wb_pte;
    uint32_t extra_region_count;
    uint32_t tables_bytes;
    uint32_t extra_sid_count;
    uint32_t extra_sids[GIVP_SMMU_EXTRA_SID_MAX];
    uint32_t reserved_sid_pad;
};

struct givp_smmu_state {
    uint64_t table_pa;
    uint64_t qtbl_pa;
    uint64_t sfr_pa;
    uint64_t fault_far;
    uint64_t gfault_far;
    uint32_t idr0;
    uint32_t idr1;
    uint32_t idr2;
    uint32_t sid;
    uint32_t cb;
    uint32_t slot;
    uint32_t asid;
    uint32_t qtbl_iova;
    uint32_t qtbl_bytes;
    uint32_t sfr_iova;
    uint32_t sfr_bytes;
    uint32_t old_smr;
    uint32_t old_s2cr;
    uint32_t old_cbar;
    uint32_t old_cba2r;
    uint32_t old_sctlr;
    uint32_t check_offset;
    uint32_t check_expected;
    uint32_t check_value;
    uint32_t fault_fsr_init;
    uint32_t fault_fsr;
    uint32_t fault_fsynr0;
    uint32_t fault_fsynr1;
    uint32_t gfault_fsr;
    uint32_t gfault_fsynr0;
    uint32_t gfault_fsynr1;
    uint32_t extra_sid_attached;
    uint32_t extra_sids[GIVP_SMMU_EXTRA_SID_MAX];
    uint32_t extra_slots[GIVP_SMMU_EXTRA_SID_MAX];
    uint32_t extra_old_smr[GIVP_SMMU_EXTRA_SID_MAX];
    uint32_t extra_old_s2cr[GIVP_SMMU_EXTRA_SID_MAX];
    uint32_t smmu_writes;
    uint32_t probed;
    uint32_t changed;
    uint32_t active;
    uint32_t restored;
    uint32_t quarantined;
    uint32_t error;
};

static inline uint32_t givp_smmu_cb_off(uint32_t cb)
{
    return GIVP_SMMU_CB_BASE + cb * GIVP_SMMU_CB_STRIDE;
}

static inline uint32_t givp_smmu_r(const struct givp_smmu_io *io, uint32_t off)
{
    return io->read32(io->cookie, off);
}

static inline void givp_smmu_w(const struct givp_smmu_io *io, struct givp_smmu_state *st,
                               uint32_t off, uint32_t val)
{
    io->write32(io->cookie, off, val);
    ++st->smmu_writes;
}

static inline int givp_smmu_smr_matches(uint32_t smr, uint32_t sid)
{
    uint32_t mask;

    if ((smr & GIVP_SMMU_SMR_VALID_BIT) == 0u) {
        return 0;
    }
    mask = (smr >> 16u) & UINT32_C(0x7fff);
    return (((smr ^ sid) & (~mask) & UINT32_C(0x7fff)) == 0u) ? 1 : 0;
}

static inline int givp_smmu_tlb_sync(const struct givp_smmu_io *io,
                                     struct givp_smmu_state *st,
                                     uint32_t cb, uint32_t asid)
{
    uint32_t base;
    uint32_t i;

    base = givp_smmu_cb_off(cb);
    givp_smmu_w(io, st, base + UINT32_C(0x610), asid);
    givp_smmu_w(io, st, base + UINT32_C(0x7f0), 0u);
    for (i = 0u; i < UINT32_C(1000); ++i) {
        uint32_t v;
        v = givp_smmu_r(io, base + UINT32_C(0x7f4));
        if (v == UINT32_C(0xffffffff)) {
            return 0;
        }
        if ((v & 1u) == 0u) {
            return 1;
        }
        if (io->delay_us(io->cookie, 10u) != 0) {
            return 0;
        }
    }
    return 0;
}

static inline int givp_smmu_expect_mask(const struct givp_smmu_io *io,
                                        struct givp_smmu_state *st,
                                        uint32_t off, uint32_t expected, uint32_t mask)
{
    st->check_offset = off;
    st->check_expected = expected;
    st->check_value = givp_smmu_r(io, off);
    return ((st->check_value & mask) == (expected & mask)) ? 1 : 0;
}

static inline void givp_smmu_snapshot_fault(const struct givp_smmu_io *io,
                                            struct givp_smmu_state *st)
{
    uint32_t base;
    uint32_t far_lo;
    uint32_t far_hi;
    uint32_t gfar_lo;
    uint32_t gfar_hi;

    if (!io || !io->read32 || !st || !st->probed || st->cb >= GIVP_SMMU_NUM_CB) {
        return;
    }
    base = givp_smmu_cb_off(st->cb);
    st->fault_fsr     = givp_smmu_r(io, base + UINT32_C(0x58));
    far_lo            = givp_smmu_r(io, base + UINT32_C(0x60));
    far_hi            = givp_smmu_r(io, base + UINT32_C(0x64));
    st->fault_far     = ((uint64_t)far_hi << 32u) | (uint64_t)far_lo;
    st->fault_fsynr0  = givp_smmu_r(io, base + UINT32_C(0x68));
    st->fault_fsynr1  = givp_smmu_r(io, base + UINT32_C(0x6c));
    /* Global SMMU fault registers (GR0 +0x40..0x54) capture unmatched StreamIDs. */
    gfar_lo           = givp_smmu_r(io, UINT32_C(0x40));
    gfar_hi           = givp_smmu_r(io, UINT32_C(0x44));
    st->gfault_far    = ((uint64_t)gfar_hi << 32u) | (uint64_t)gfar_lo;
    st->gfault_fsr    = givp_smmu_r(io, UINT32_C(0x48));
    st->gfault_fsynr0 = givp_smmu_r(io, UINT32_C(0x50));
    st->gfault_fsynr1 = givp_smmu_r(io, UINT32_C(0x54));
}

/* Strictly read-only apps_smmu@15000000 audit for Iris SID 0x1940 (zero writes). */
static inline int givp_smmu_probe_ro(const struct givp_smmu_io *io,
                                     uint32_t sid,
                                     struct givp_smmu_state *st)
{
    uint8_t used[GIVP_SMMU_NUM_CB];
    uint32_t slot;
    uint32_t free_slot;
    uint32_t matches;
    uint32_t cb;
    uint32_t asid;
    uint32_t i;

    if (!io || !io->read32 || !st || (sid & ~UINT32_C(0x7fff)) != 0u) {
        return GIVP_SMMU_ERR_ARG;
    }
    givp_memzero(st, sizeof(*st));
    givp_memzero(used, sizeof(used));
    st->sid = sid;
    st->cb = GIVP_SMMU_NUM_CB;
    st->slot = GIVP_SMMU_NUM_SMR;

    st->idr0 = givp_smmu_r(io, UINT32_C(0x20));
    st->idr1 = givp_smmu_r(io, UINT32_C(0x24));
    st->idr2 = givp_smmu_r(io, UINT32_C(0x28));
    if (st->idr0 != GIVP_SMMU_IDR0_EXPECTED
        || st->idr1 != GIVP_SMMU_IDR1_EXPECTED
        || st->idr2 != GIVP_SMMU_IDR2_EXPECTED) {
        st->error = GIVP_SMMU_ERR_GEOMETRY;
        return GIVP_SMMU_ERR_GEOMETRY;
    }

    slot = GIVP_SMMU_NUM_SMR;
    free_slot = GIVP_SMMU_NUM_SMR;
    matches = 0u;
    for (i = 0u; i < GIVP_SMMU_NUM_SMR; ++i) {
        uint32_t m;
        uint32_t route;

        m = givp_smmu_r(io, UINT32_C(0x800) + i * 4u);
        route = givp_smmu_r(io, UINT32_C(0xc00) + i * 4u);
        if (m == UINT32_C(0xffffffff) || route == UINT32_C(0xffffffff)) {
            st->error = GIVP_SMMU_ERR_GEOMETRY;
            return GIVP_SMMU_ERR_GEOMETRY;
        }
        if ((m & GIVP_SMMU_SMR_VALID_BIT) == 0u) {
            if (free_slot == GIVP_SMMU_NUM_SMR) {
                free_slot = i;
            }
            continue;
        }
        if (((route >> 16u) & 3u) == 0u && (route & UINT32_C(0xff)) < GIVP_SMMU_NUM_CB) {
            used[route & UINT32_C(0xff)] = 1u;
        }
        if (givp_smmu_smr_matches(m, sid)) {
            uint32_t mask;
            mask = (m >> 16u) & UINT32_C(0x7fff);
            if (mask != 0u) {
                st->error = GIVP_SMMU_ERR_SHARED_SID;
                return GIVP_SMMU_ERR_SHARED_SID;
            }
            slot = i;
            ++matches;
        }
    }
    if (matches > 1u) {
        st->error = GIVP_SMMU_ERR_SHARED_SID;
        return GIVP_SMMU_ERR_SHARED_SID;
    }
    if (slot == GIVP_SMMU_NUM_SMR) {
        slot = free_slot;
    }
    if (slot == GIVP_SMMU_NUM_SMR) {
        st->error = GIVP_SMMU_ERR_NO_SLOT;
        return GIVP_SMMU_ERR_NO_SLOT;
    }

    /* Scan CB68 down to CB8 first (avoiding firmware CB0..CB7, Wi-Fi preferred
     * CB69, and XNU UFS CB70); fall back to CB69 only if CB8..CB68 are full. */
    cb = GIVP_SMMU_NUM_CB;
    for (i = UINT32_C(69); i > UINT32_C(8); --i) {
        uint32_t cand;
        uint32_t ctl;

        cand = i - 1u;
        ctl = givp_smmu_r(io, givp_smmu_cb_off(cand));
        if (!used[cand] && ctl != UINT32_C(0xffffffff) && (ctl & 1u) == 0u) {
            cb = cand;
            break;
        }
    }
    if (cb == GIVP_SMMU_NUM_CB) {
        uint32_t ctl69;
        ctl69 = givp_smmu_r(io, givp_smmu_cb_off(UINT32_C(69)));
        if (!used[69] && ctl69 != UINT32_C(0xffffffff) && (ctl69 & 1u) == 0u) {
            cb = UINT32_C(69);
        }
    }
    if (cb == GIVP_SMMU_NUM_CB) {
        st->error = GIVP_SMMU_ERR_NO_CB;
        return GIVP_SMMU_ERR_NO_CB;
    }

    asid = GIVP_SMMU_ASID_BASE + cb;
    for (i = 0u; i < GIVP_SMMU_NUM_CB; ++i) {
        uint32_t base_i;
        uint32_t ctl_i;

        base_i = givp_smmu_cb_off(i);
        ctl_i = givp_smmu_r(io, base_i);
        if (ctl_i != UINT32_C(0xffffffff) && (ctl_i & 1u) != 0u) {
            if ((givp_smmu_r(io, base_i + UINT32_C(0x24)) >> 16u) == asid
                || (givp_smmu_r(io, base_i + UINT32_C(0x2c)) >> 16u) == asid) {
                st->error = GIVP_SMMU_ERR_BUSY;
                return GIVP_SMMU_ERR_BUSY;
            }
        }
    }

    st->slot = slot;
    st->cb = cb;
    st->asid = asid;
    st->old_smr = givp_smmu_r(io, UINT32_C(0x800) + slot * 4u);
    st->old_s2cr = givp_smmu_r(io, UINT32_C(0xc00) + slot * 4u);
    st->old_cbar = givp_smmu_r(io, UINT32_C(0x1000) + cb * 4u);
    st->old_cba2r = givp_smmu_r(io, UINT32_C(0x1800) + cb * 4u);
    st->old_sctlr = givp_smmu_r(io, givp_smmu_cb_off(cb));
    if (st->old_cbar == UINT32_C(0xffffffff)
        || st->old_cba2r == UINT32_C(0xffffffff)
        || st->old_sctlr == UINT32_C(0xffffffff)) {
        st->error = GIVP_SMMU_ERR_GEOMETRY;
        return GIVP_SMMU_ERR_GEOMETRY;
    }
    st->probed = 1u;
    return GIVP_SMMU_OK;
}

/* Map contiguous 4 KiB pages into multi-L3-page tables using scalar volatile stores. */
static inline void givp_smmu_map_pages(volatile uint64_t *vt,
                                       uint32_t win_start,
                                       uint64_t pa,
                                       uint32_t iova,
                                       uint32_t bytes,
                                       uint64_t pte_attrs)
{
    uint32_t pages;
    uint32_t i;

    pages = bytes / GIVP_PAGE_BYTES;
    for (i = 0u; i < pages; ++i) {
        uint32_t cur_iova = iova + i * GIVP_PAGE_BYTES;
        uint32_t l2_off = (cur_iova >> 21u) - (win_start >> 21u);
        uint32_t l3_idx = (cur_iova >> 12u) & UINT32_C(0x1ff);
        uint64_t pte = (pa + (uint64_t)i * (uint64_t)GIVP_PAGE_BYTES) | pte_attrs;
        givp_dma_store64(vt + (uint32_t)((2u + l2_off) * 512u) + l3_idx, pte);
    }
}

/* Populate 3-level 4 KiB LPAE Stage-1 page tables (L1 + L2 + 1..14x L3). */
static inline int givp_smmu_build_tables(const struct givp_smmu_map_spec *spec,
                                         uint64_t *tables)
{
    volatile uint64_t *vt;
    uint64_t pte_attrs;
    uint64_t win_end;
    uint32_t tbl_bytes;
    uint32_t l3_count;
    uint32_t l1_idx;
    uint32_t l2_base;
    uint32_t win_start;
    uint32_t i;
    uint32_t j;

    if (!spec || !tables || ((uintptr_t)tables & 7u) != 0u) {
        return GIVP_SMMU_ERR_ARG;
    }
    tbl_bytes = (spec->tables_bytes != 0u) ? spec->tables_bytes : GIVP_SMMU_TABLES_BYTES;
    if (tbl_bytes < GIVP_SMMU_TABLES_BYTES || tbl_bytes > GIVP_SMMU_DEC_TABLES_BYTES
        || (tbl_bytes & UINT32_C(0xfff)) != 0u) {
        return GIVP_SMMU_ERR_ARG;
    }
    l3_count = (tbl_bytes / GIVP_PAGE_BYTES) - 2u;
    win_start = spec->qtbl_iova & ~UINT32_C(0x001fffff);
    l1_idx = (spec->qtbl_iova >> 30u) & 3u;
    l2_base = (spec->qtbl_iova >> 21u) & UINT32_C(0x1ff);
    if (l3_count == 0u || l2_base + l3_count > 512u) {
        return GIVP_SMMU_ERR_ARG;
    }
    win_end = (uint64_t)win_start + (uint64_t)l3_count * UINT64_C(0x00200000);
    if (win_end > (uint64_t)GIVP_SMMU_NONSEC_IOVA_END) {
        win_end = (uint64_t)GIVP_SMMU_NONSEC_IOVA_END;
    }

    if (spec->table_pa == 0u || (spec->table_pa & UINT64_C(0x3fff)) != 0u
        || spec->table_pa > GIVP_SMMU_PA_LIMIT - (uint64_t)tbl_bytes
        || spec->qtbl_pa == 0u || (spec->qtbl_pa & UINT64_C(0xfff)) != 0u
        || spec->qtbl_bytes == 0u || (spec->qtbl_bytes & UINT32_C(0xfff)) != 0u
        || spec->qtbl_bytes > UINT32_C(0x00100000)
        || spec->qtbl_pa > GIVP_SMMU_PA_LIMIT - (uint64_t)spec->qtbl_bytes
        || (spec->qtbl_iova & UINT32_C(0xfff)) != 0u
        || spec->qtbl_iova < GIVP_SMMU_NONSEC_IOVA_START
        || (uint64_t)spec->qtbl_iova + (uint64_t)spec->qtbl_bytes > win_end) {
        return GIVP_SMMU_ERR_ARG;
    }
    if ((spec->qtbl_iova >> 21u) != ((spec->qtbl_iova + spec->qtbl_bytes - 1u) >> 21u)) {
        return GIVP_SMMU_ERR_ARG;
    }
    if (givp_ranges_overlap(spec->table_pa, (uint64_t)tbl_bytes,
                            spec->qtbl_pa, (uint64_t)spec->qtbl_bytes)) {
        return GIVP_SMMU_ERR_ARG;
    }

    if (spec->sfr_bytes != 0u) {
        if (spec->sfr_pa == 0u || (spec->sfr_pa & UINT64_C(0xfff)) != 0u
            || (spec->sfr_bytes & UINT32_C(0xfff)) != 0u
            || spec->sfr_bytes > UINT32_C(0x00010000)
            || spec->sfr_pa > GIVP_SMMU_PA_LIMIT - (uint64_t)spec->sfr_bytes
            || (spec->sfr_iova & UINT32_C(0xfff)) != 0u
            || spec->sfr_iova < GIVP_SMMU_NONSEC_IOVA_START
            || (uint64_t)spec->sfr_iova + (uint64_t)spec->sfr_bytes > win_end
            || (spec->sfr_iova >> 21u) != (spec->qtbl_iova >> 21u)
            || (spec->sfr_iova >> 21u) != ((spec->sfr_iova + spec->sfr_bytes - 1u) >> 21u)
            || givp_ranges_overlap((uint64_t)spec->qtbl_iova, (uint64_t)spec->qtbl_bytes,
                                   (uint64_t)spec->sfr_iova, (uint64_t)spec->sfr_bytes)
            || givp_ranges_overlap(spec->table_pa, (uint64_t)tbl_bytes,
                                   spec->sfr_pa, (uint64_t)spec->sfr_bytes)
            || givp_ranges_overlap(spec->qtbl_pa, (uint64_t)spec->qtbl_bytes,
                                   spec->sfr_pa, (uint64_t)spec->sfr_bytes)) {
            return GIVP_SMMU_ERR_ARG;
        }
    }

    if (spec->buf_bytes != 0u) {
        if (spec->buf_pa == 0u || (spec->buf_pa & UINT64_C(0xfff)) != 0u
            || (spec->buf_bytes & UINT32_C(0xfff)) != 0u
            || spec->buf_bytes > UINT32_C(0x00100000)
            || spec->buf_pa > GIVP_SMMU_PA_LIMIT - (uint64_t)spec->buf_bytes
            || (spec->buf_iova & UINT32_C(0xfff)) != 0u
            || spec->buf_iova < GIVP_SMMU_NONSEC_IOVA_START
            || (uint64_t)spec->buf_iova + (uint64_t)spec->buf_bytes > win_end
            || (spec->buf_iova >> 21u) != (spec->qtbl_iova >> 21u)
            || (spec->buf_iova >> 21u) != ((spec->buf_iova + spec->buf_bytes - 1u) >> 21u)
            || givp_ranges_overlap((uint64_t)spec->qtbl_iova, (uint64_t)spec->qtbl_bytes,
                                   (uint64_t)spec->buf_iova, (uint64_t)spec->buf_bytes)
            || (spec->sfr_bytes != 0u
                && givp_ranges_overlap((uint64_t)spec->sfr_iova, (uint64_t)spec->sfr_bytes,
                                       (uint64_t)spec->buf_iova, (uint64_t)spec->buf_bytes))
            || givp_ranges_overlap(spec->table_pa, (uint64_t)tbl_bytes,
                                   spec->buf_pa, (uint64_t)spec->buf_bytes)
            || givp_ranges_overlap(spec->qtbl_pa, (uint64_t)spec->qtbl_bytes,
                                   spec->buf_pa, (uint64_t)spec->buf_bytes)
            || (spec->sfr_bytes != 0u
                && givp_ranges_overlap(spec->sfr_pa, (uint64_t)spec->sfr_bytes,
                                       spec->buf_pa, (uint64_t)spec->buf_bytes))) {
            return GIVP_SMMU_ERR_ARG;
        }
    }

    if (spec->extra_region_count > 0u) {
        if (!spec->extra_regions || spec->extra_region_count > GIVP_HFI_DEC_SMMU_EXTRA_MAX) {
            return GIVP_SMMU_ERR_ARG;
        }
        for (i = 0u; i < spec->extra_region_count; ++i) {
            const struct givp_smmu_region *r = &spec->extra_regions[i];
            if (r->pa == 0u || (r->pa & UINT64_C(0xfff)) != 0u
                || r->bytes == 0u || (r->bytes & UINT32_C(0xfff)) != 0u
                || r->pa > GIVP_SMMU_PA_LIMIT - (uint64_t)r->bytes
                || (r->iova & UINT32_C(0xfff)) != 0u
                || r->iova < win_start
                || (uint64_t)r->iova + (uint64_t)r->bytes > win_end
                || ((r->iova >> 30u) & 3u) != l1_idx
                /* Strictly forbid overlap with firmware uc_region [0x25800000..0x25900000). */
                || givp_ranges_overlap((uint64_t)r->iova, (uint64_t)r->bytes,
                                       (uint64_t)GIVP_SMMU_NONSEC_IOVA_START, UINT64_C(0x00100000))
                || givp_ranges_overlap((uint64_t)r->iova, (uint64_t)r->bytes,
                                       (uint64_t)spec->qtbl_iova, (uint64_t)spec->qtbl_bytes)
                || (spec->sfr_bytes != 0u
                    && givp_ranges_overlap((uint64_t)r->iova, (uint64_t)r->bytes,
                                           (uint64_t)spec->sfr_iova, (uint64_t)spec->sfr_bytes))
                || (spec->buf_bytes != 0u
                    && givp_ranges_overlap((uint64_t)r->iova, (uint64_t)r->bytes,
                                           (uint64_t)spec->buf_iova, (uint64_t)spec->buf_bytes))
                || givp_ranges_overlap(spec->table_pa, (uint64_t)tbl_bytes,
                                       r->pa, (uint64_t)r->bytes)
                || givp_ranges_overlap(spec->qtbl_pa, (uint64_t)spec->qtbl_bytes,
                                       r->pa, (uint64_t)r->bytes)
                || (spec->sfr_bytes != 0u
                    && givp_ranges_overlap(spec->sfr_pa, (uint64_t)spec->sfr_bytes,
                                           r->pa, (uint64_t)r->bytes))
                || (spec->buf_bytes != 0u
                    && givp_ranges_overlap(spec->buf_pa, (uint64_t)spec->buf_bytes,
                                           r->pa, (uint64_t)r->bytes))) {
                return GIVP_SMMU_ERR_ARG;
            }
            for (j = 0u; j < i; ++j) {
                const struct givp_smmu_region *prev = &spec->extra_regions[j];
                if (givp_ranges_overlap((uint64_t)r->iova, (uint64_t)r->bytes,
                                        (uint64_t)prev->iova, (uint64_t)prev->bytes)
                    || givp_ranges_overlap(r->pa, (uint64_t)r->bytes,
                                           prev->pa, (uint64_t)prev->bytes)) {
                    return GIVP_SMMU_ERR_ARG;
                }
            }
        }
    }

    /* tables is mapped kIOMapInhibitCache (Device-nGnRnE): emit strictly aligned
     * scalar 64-bit stores so Clang can never vectorize to unaligned stp q or
     * lower zero-fill to bzero/DC ZVA (Wave 13 live panic: ESR=0x96000061). */
    vt = (volatile uint64_t *)tables;
    for (i = 0u; i < tbl_bytes / 8u; ++i) {
        givp_dma_store64(vt + i, UINT64_C(0));
    }

    givp_dma_store64(vt + l1_idx,
                     (spec->table_pa + UINT64_C(0x1000)) | GIVP_SMMU_PTE_TABLE_ATTRS);
    for (i = 0u; i < l3_count; ++i) {
        givp_dma_store64(vt + 512u + l2_base + i,
                         (spec->table_pa + (uint64_t)(2u + i) * UINT64_C(0x1000))
                         | GIVP_SMMU_PTE_TABLE_ATTRS);
    }

    pte_attrs = spec->use_wb_pte ? GIVP_SMMU_PTE_L3_WB_ATTRS : GIVP_SMMU_PTE_L3_NC_ATTRS;
    givp_smmu_map_pages(vt, win_start, spec->qtbl_pa, spec->qtbl_iova, spec->qtbl_bytes, pte_attrs);
    if (spec->sfr_bytes != 0u) {
        givp_smmu_map_pages(vt, win_start, spec->sfr_pa, spec->sfr_iova, spec->sfr_bytes, pte_attrs);
    }
    if (spec->buf_bytes != 0u) {
        givp_smmu_map_pages(vt, win_start, spec->buf_pa, spec->buf_iova, spec->buf_bytes, pte_attrs);
    }
    for (i = 0u; i < spec->extra_region_count; ++i) {
        const struct givp_smmu_region *r = &spec->extra_regions[i];
        givp_smmu_map_pages(vt, win_start, r->pa, r->iova, r->bytes, pte_attrs);
    }
    return GIVP_SMMU_OK;
}

static inline int givp_smmu_verify_live(const struct givp_smmu_io *io,
                                        struct givp_smmu_state *st)
{
    uint32_t base;
    uint32_t expected_smr;
    uint64_t ttbr0;

    if (!io || !io->read32 || !st || !st->active || st->quarantined) {
        return 0;
    }
    base = givp_smmu_cb_off(st->cb);
    expected_smr = ((st->old_smr & GIVP_SMMU_SMR_VALID_BIT) != 0u)
        ? st->old_smr
        : (GIVP_SMMU_SMR_VALID_BIT | (st->sid & UINT32_C(0x7fff)));
    ttbr0 = st->table_pa | ((uint64_t)st->asid << 48u);

    return givp_smmu_expect_mask(io, st, UINT32_C(0x800) + st->slot * 4u,
                                 expected_smr, UINT32_C(0xffffffff))
        && givp_smmu_expect_mask(io, st, UINT32_C(0xc00) + st->slot * 4u,
                                 GIVP_SMMU_S2CR_TRANS_PRIV | st->cb, UINT32_C(0xffffffff))
        && givp_smmu_expect_mask(io, st, UINT32_C(0x1000) + st->cb * 4u,
                                 GIVP_SMMU_CBAR_S1_BYPASS_S2, UINT32_C(0xffffffff))
        && givp_smmu_expect_mask(io, st, UINT32_C(0x1800) + st->cb * 4u,
                                 GIVP_SMMU_CBA2R_VA64, UINT32_C(0xffffffff))
        && givp_smmu_expect_mask(io, st, base,
                                 GIVP_SMMU_SCTLR_ENABLE, ~GIVP_SMMU_SCTLR_ASIDPNE_BIT)
        && givp_smmu_expect_mask(io, st, base + UINT32_C(0x10),
                                 GIVP_SMMU_TCR2_36BIT_AS16, ~GIVP_SMMU_TCR2_TBI_MASK)
        && givp_smmu_expect_mask(io, st, base + UINT32_C(0x30),
                                 GIVP_SMMU_TCR_32BIT_4K_COH, UINT32_C(0xffffffff))
        && givp_smmu_expect_mask(io, st, base + UINT32_C(0x38),
                                 GIVP_SMMU_MAIR0_NC_WB, UINT32_C(0xffffffff))
        && givp_smmu_expect_mask(io, st, base + UINT32_C(0x3c),
                                 0u, UINT32_C(0xffffffff))
        && givp_smmu_expect_mask(io, st, base + UINT32_C(0x28),
                                 0u, UINT32_C(0xffffffff))
        && givp_smmu_expect_mask(io, st, base + UINT32_C(0x2c),
                                 st->asid << 16u, UINT32_C(0xffffffff))
        && givp_smmu_expect_mask(io, st, base + UINT32_C(0x20),
                                 (uint32_t)(ttbr0 & UINT64_C(0xffffffff)), UINT32_C(0xffffffff))
        && givp_smmu_expect_mask(io, st, base + UINT32_C(0x24),
                                 (uint32_t)(ttbr0 >> 32u), UINT32_C(0xffffffff));
}

/* Safe Gunyah-compatible teardown: fault owned S2CR -> SCTLR=0 -> TLB sync ->
 * restore SMR then S2CR (never writes CBAR=0 on mediated apps_smmu). */
static inline int givp_smmu_detach(const struct givp_smmu_io *io,
                                   struct givp_smmu_state *st)
{
    uint32_t cur_smr;
    uint32_t cur_s2cr;
    uint32_t owned_smr;
    uint32_t base;

    if (!io || !io->read32 || !io->write32 || !io->delay_us || !io->quiescent || !st) {
        return GIVP_SMMU_ERR_ARG;
    }
    if (!st->changed) {
        return GIVP_SMMU_OK;
    }
    if (st->active) {
        givp_smmu_snapshot_fault(io, st);
    }
    if (io->quiescent(io->cookie) != 1) {
        st->quarantined = 1u;
        st->error = GIVP_SMMU_ERR_NOT_QUIES;
        return GIVP_SMMU_ERR_NOT_QUIES;
    }

    owned_smr = GIVP_SMMU_SMR_VALID_BIT | (st->sid & UINT32_C(0x7fff));
    cur_smr = givp_smmu_r(io, UINT32_C(0x800) + st->slot * 4u);
    cur_s2cr = givp_smmu_r(io, UINT32_C(0xc00) + st->slot * 4u);
    if ((cur_smr != st->old_smr && cur_smr != owned_smr)
        || (cur_s2cr != st->old_s2cr
            && cur_s2cr != (GIVP_SMMU_S2CR_TRANS_PRIV | st->cb)
            && cur_s2cr != GIVP_SMMU_S2CR_FAULT)) {
        st->quarantined = 1u;
        st->error = GIVP_SMMU_ERR_BUSY;
        return GIVP_SMMU_ERR_BUSY;
    }

    base = givp_smmu_cb_off(st->cb);
    {
        uint32_t ei;
        for (ei = 0u; ei < st->extra_sid_attached; ++ei) {
            uint32_t eslot = st->extra_slots[ei];
            givp_smmu_w(io, st, UINT32_C(0xc00) + eslot * 4u, GIVP_SMMU_S2CR_FAULT);
            if (givp_smmu_r(io, UINT32_C(0xc00) + eslot * 4u) != GIVP_SMMU_S2CR_FAULT) {
                st->quarantined = 1u;
                st->error = GIVP_SMMU_ERR_RESTORE;
                return GIVP_SMMU_ERR_RESTORE;
            }
        }
    }
    givp_smmu_w(io, st, UINT32_C(0xc00) + st->slot * 4u, GIVP_SMMU_S2CR_FAULT);
    if (givp_smmu_r(io, UINT32_C(0xc00) + st->slot * 4u) != GIVP_SMMU_S2CR_FAULT) {
        st->quarantined = 1u;
        st->error = GIVP_SMMU_ERR_RESTORE;
        return GIVP_SMMU_ERR_RESTORE;
    }
    givp_smmu_w(io, st, base, 0u);
    if (givp_smmu_r(io, base) != 0u) {
        st->quarantined = 1u;
        st->error = GIVP_SMMU_ERR_RESTORE;
        return GIVP_SMMU_ERR_RESTORE;
    }
    if (!givp_smmu_tlb_sync(io, st, st->cb, st->asid)) {
        st->quarantined = 1u;
        st->error = GIVP_SMMU_ERR_TLB_TMO;
        return GIVP_SMMU_ERR_TLB_TMO;
    }
    /* Restore SMR first so an originally unused slot is invalidated before S2CR. */
    {
        uint32_t ei;
        for (ei = 0u; ei < st->extra_sid_attached; ++ei) {
            uint32_t eslot = st->extra_slots[ei];
            givp_smmu_w(io, st, UINT32_C(0x800) + eslot * 4u, st->extra_old_smr[ei]);
            givp_smmu_w(io, st, UINT32_C(0xc00) + eslot * 4u, st->extra_old_s2cr[ei]);
            if (givp_smmu_r(io, UINT32_C(0x800) + eslot * 4u) != st->extra_old_smr[ei]
                || givp_smmu_r(io, UINT32_C(0xc00) + eslot * 4u) != st->extra_old_s2cr[ei]) {
                st->quarantined = 1u;
                st->error = GIVP_SMMU_ERR_RESTORE;
                return GIVP_SMMU_ERR_RESTORE;
            }
        }
        st->extra_sid_attached = 0u;
    }
    givp_smmu_w(io, st, UINT32_C(0x800) + st->slot * 4u, st->old_smr);
    givp_smmu_w(io, st, UINT32_C(0xc00) + st->slot * 4u, st->old_s2cr);
    if (givp_smmu_r(io, UINT32_C(0x800) + st->slot * 4u) != st->old_smr
        || givp_smmu_r(io, UINT32_C(0xc00) + st->slot * 4u) != st->old_s2cr
        || givp_smmu_r(io, base) != 0u) {
        st->quarantined = 1u;
        st->error = GIVP_SMMU_ERR_RESTORE;
        return GIVP_SMMU_ERR_RESTORE;
    }

    st->active = 0u;
    st->changed = 0u;
    st->restored = 1u;
    st->quarantined = 0u;
    return GIVP_SMMU_OK;
}

/* Probe, build 3-level 4 KiB LPAE tables, and attach SID 0x1940 on apps_smmu. */
static inline int givp_smmu_attach(const struct givp_smmu_io *io,
                                   const struct givp_smmu_map_spec *spec,
                                   uint64_t *tables,
                                   struct givp_smmu_state *st)
{
    uint32_t sid;
    uint32_t base;
    uint64_t ttbr0;
    int rc;

    if (!io || !io->read32 || !io->write32 || !io->delay_us
        || !io->quiescent || !io->clean || !spec || !tables || !st) {
        return GIVP_SMMU_ERR_ARG;
    }
    if (st->changed || st->quarantined) {
        return GIVP_SMMU_ERR_BUSY;
    }
    if (io->quiescent(io->cookie) != 1) {
        return GIVP_SMMU_ERR_NOT_QUIES;
    }

    sid = (spec->sid != 0u) ? spec->sid : GIVP_SMMU_NONSEC_SID;
    rc = givp_smmu_probe_ro(io, sid, st);
    if (rc != GIVP_SMMU_OK) {
        return rc;
    }

    rc = givp_smmu_build_tables(spec, tables);
    if (rc != GIVP_SMMU_OK) {
        st->error = (uint32_t)rc;
        return rc;
    }
    {
        uint32_t tbl_bytes = (spec->tables_bytes != 0u) ? spec->tables_bytes : GIVP_SMMU_TABLES_BYTES;
        if (io->clean(io->cookie, tables, (size_t)tbl_bytes) != 0) {
            st->error = GIVP_SMMU_ERR_WRITE;
            return GIVP_SMMU_ERR_WRITE;
        }
    }

    base = givp_smmu_cb_off(st->cb);
    if (io->quiescent(io->cookie) != 1
        || givp_smmu_r(io, UINT32_C(0x800) + st->slot * 4u) != st->old_smr
        || givp_smmu_r(io, UINT32_C(0xc00) + st->slot * 4u) != st->old_s2cr
        || givp_smmu_r(io, base) != st->old_sctlr) {
        st->error = GIVP_SMMU_ERR_BUSY;
        return GIVP_SMMU_ERR_BUSY;
    }

    st->table_pa = spec->table_pa;
    st->qtbl_pa = spec->qtbl_pa;
    st->sfr_pa = spec->sfr_pa;
    st->qtbl_iova = spec->qtbl_iova;
    st->qtbl_bytes = spec->qtbl_bytes;
    st->sfr_iova = spec->sfr_iova;
    st->sfr_bytes = spec->sfr_bytes;
    st->changed = 1u;

    ttbr0 = spec->table_pa | ((uint64_t)st->asid << 48u);
    givp_smmu_w(io, st, base, 0u);
    givp_smmu_w(io, st, UINT32_C(0x1800) + st->cb * 4u, GIVP_SMMU_CBA2R_VA64);
    givp_smmu_w(io, st, UINT32_C(0x1000) + st->cb * 4u, GIVP_SMMU_CBAR_S1_BYPASS_S2);
    givp_smmu_w(io, st, base + UINT32_C(0x10), GIVP_SMMU_TCR2_36BIT_AS16);
    givp_smmu_w(io, st, base + UINT32_C(0x30), GIVP_SMMU_TCR_32BIT_4K_COH);
    givp_smmu_w(io, st, base + UINT32_C(0x24), (uint32_t)(ttbr0 >> 32u));
    givp_smmu_w(io, st, base + UINT32_C(0x20), (uint32_t)(ttbr0 & UINT64_C(0xffffffff)));
    givp_smmu_w(io, st, base + UINT32_C(0x2c), st->asid << 16u);
    givp_smmu_w(io, st, base + UINT32_C(0x28), 0u);
    givp_smmu_w(io, st, base + UINT32_C(0x38), GIVP_SMMU_MAIR0_NC_WB);
    givp_smmu_w(io, st, base + UINT32_C(0x3c), 0u);
    givp_smmu_w(io, st, base + UINT32_C(0x58), GIVP_SMMU_FSR_CLEAR_ALL);
    st->fault_fsr_init = givp_smmu_r(io, base + UINT32_C(0x58));
    if (!givp_smmu_tlb_sync(io, st, st->cb, st->asid)) {
        st->error = GIVP_SMMU_ERR_TLB_TMO;
        (void)givp_smmu_detach(io, st);
        return GIVP_SMMU_ERR_TLB_TMO;
    }

    givp_smmu_w(io, st, base, GIVP_SMMU_SCTLR_ENABLE);
    /* Publish S2CR before SMR so a newly allocated slot can never bypass. */
    givp_smmu_w(io, st, UINT32_C(0xc00) + st->slot * 4u,
                GIVP_SMMU_S2CR_TRANS_PRIV | st->cb);
    if ((st->old_smr & GIVP_SMMU_SMR_VALID_BIT) == 0u) {
        givp_smmu_w(io, st, UINT32_C(0x800) + st->slot * 4u,
                    GIVP_SMMU_SMR_VALID_BIT | (sid & UINT32_C(0x7fff)));
    }

    /* Optional sibling SIDs sharing the same SMMU context bank (e.g. msm_cam_smmu_icp). */
    if (spec->extra_sid_count > GIVP_SMMU_EXTRA_SID_MAX) {
        st->error = GIVP_SMMU_ERR_ARG;
        (void)givp_smmu_detach(io, st);
        return GIVP_SMMU_ERR_ARG;
    }
    {
        uint32_t ei;
        for (ei = 0u; ei < spec->extra_sid_count; ++ei) {
            uint32_t esid = spec->extra_sids[ei];
            uint32_t eslot = GIVP_SMMU_NUM_SMR;
            uint32_t efree = GIVP_SMMU_NUM_SMR;
            uint32_t ematches = 0u;
            uint32_t si;

            if (esid == 0u || (esid & ~UINT32_C(0x7fff)) != 0u || esid == sid) {
                continue;
            }
            for (si = 0u; si < GIVP_SMMU_NUM_SMR; ++si) {
                uint32_t m;
                uint32_t prev_k;
                int taken = (si == st->slot) ? 1 : 0;
                for (prev_k = 0u; prev_k < st->extra_sid_attached; ++prev_k) {
                    if (st->extra_slots[prev_k] == si) {
                        taken = 1;
                    }
                }
                m = givp_smmu_r(io, UINT32_C(0x800) + si * 4u);
                if ((m & GIVP_SMMU_SMR_VALID_BIT) == 0u) {
                    if (!taken && efree == GIVP_SMMU_NUM_SMR) {
                        efree = si;
                    }
                    continue;
                }
                if (givp_smmu_smr_matches(m, esid)) {
                    if (((m >> 16u) & UINT32_C(0x7fff)) != 0u) {
                        st->error = GIVP_SMMU_ERR_SHARED_SID;
                        (void)givp_smmu_detach(io, st);
                        return GIVP_SMMU_ERR_SHARED_SID;
                    }
                    eslot = si;
                    ++ematches;
                }
            }
            if (ematches > 1u) {
                st->error = GIVP_SMMU_ERR_SHARED_SID;
                (void)givp_smmu_detach(io, st);
                return GIVP_SMMU_ERR_SHARED_SID;
            }
            if (eslot == GIVP_SMMU_NUM_SMR) {
                eslot = efree;
            }
            if (eslot == GIVP_SMMU_NUM_SMR) {
                st->error = GIVP_SMMU_ERR_NO_SLOT;
                (void)givp_smmu_detach(io, st);
                return GIVP_SMMU_ERR_NO_SLOT;
            }
            st->extra_sids[st->extra_sid_attached] = esid;
            st->extra_slots[st->extra_sid_attached] = eslot;
            st->extra_old_smr[st->extra_sid_attached] = givp_smmu_r(io, UINT32_C(0x800) + eslot * 4u);
            st->extra_old_s2cr[st->extra_sid_attached] = givp_smmu_r(io, UINT32_C(0xc00) + eslot * 4u);
            ++st->extra_sid_attached;
            givp_smmu_w(io, st, UINT32_C(0xc00) + eslot * 4u,
                        GIVP_SMMU_S2CR_TRANS_PRIV | st->cb);
            if ((st->extra_old_smr[st->extra_sid_attached - 1u] & GIVP_SMMU_SMR_VALID_BIT) == 0u) {
                givp_smmu_w(io, st, UINT32_C(0x800) + eslot * 4u,
                            GIVP_SMMU_SMR_VALID_BIT | (esid & UINT32_C(0x7fff)));
            }
        }
    }

    st->active = 1u;
    if (!givp_smmu_verify_live(io, st)) {
        st->error = GIVP_SMMU_ERR_WRITE;
        (void)givp_smmu_detach(io, st);
        return GIVP_SMMU_ERR_WRITE;
    }
    return GIVP_SMMU_OK;
}

#ifdef __cplusplus
}
#endif

#endif /* GIULIA_IRIS_VPU_PAS_H */
