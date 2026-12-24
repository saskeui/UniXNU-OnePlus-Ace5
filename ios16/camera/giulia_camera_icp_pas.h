/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Independently implemented SM8650 Titan 880 Camera ICP v2.1 (PAS 33 / 0x21)
 * cold-boot loader, Camera HFI queue/handshake engine, and read-only OnePlus
 * Ace 5 (giulia / PKG110) 4-camera sensor/CCI/OIS board table.
 *
 * Hardware & ABI evidence:
 * - OnePlus Ace 5 live DT (`runtime.dts`):
 *     * `camera_region@9b300000` (`0x9b300000`, `0x800000` = 8 MiB, no-map)
 *     * `qcom,icp@ac00000` (`compatible="qcom,cam-icp_v2_1"`, `icp-version=0x201`,
 *       `fw-pas-id=0x21` = 33, `icp_csr=0x0ac01000/0x1000`, `icp_wd0=0x0ac04000/0x1000`,
 *       SPI `0x1cf`/463 INTID 495, `qos-val=0x808`, UBWC BPS/IPE fetch `0x707b` /
 *       write `0x161ef`).
 *     * `camcc@ade0000` (`0x0ade0000/0x20000`), `cpas@ac13000`, `cci0..2`
 *       (`0x0ac15000`, `0x0ac16000`, `0x0ac17000`), `qupv3_2_se1` (`0x00884000`).
 *     * 4 Ace 5 cameras: `cam-sensor0` (Sony IMX906 + OIS/AF), `cam-sensor1`
 *       (Sony IMX355 ultrawide), `cam-sensor2` (OV02B macro), `cam-sensor3`
 *       (Sony IMX480 front selfie AON). Zero overlap with TZ GPIOs `{36..39, 74}`.
 * - Stock Ace 5 signed `CAMERA_ICP.mbn` (`594,584` B): ELF32 Xtensa (`0x5e`),
 *   21 phdrs, 15 nonempty `PF_RELOCATABLE` `PT_LOAD` (`PH[12]` BSS container
 *   overlaid by TCM `PH[17]`/`PH[18]`, `PH[14]` 4 MiB BSS), 4 zero-sized
 *   `PT_NULL` markers (`PH[10,13,15,19]`), hash segment `PH[20]` (`4,760` B),
 *   compact MDT `5,484` B, span `0x700000` (7.00 MiB, +1.00 MiB headroom).
 * - OnePlusOSS SM8650 `vendor/qcom/opensource/camera-kernel/drivers/cam_icp/`
 *   (`cam_icp_v2_dev.c`, `cam_icp_v2_reg.h`, `fw_inc/hfi_reg.h`, `fw_inc/hfi_sys_defs.h`,
 *   commit `453d8875f815bf9dfad9035982861226a4823a6c`).
 *
 * Strictly freestanding C11/C++14 (`-mgeneral-regs-only`, zero FP, zero libc).
 * All AArch64 MMIO uses single-register non-writeback `ldr`/`str` (`ESR.ISV=1`)
 * for Gunyah EL2 trap safety.
 */
#ifndef GIULIA_CAMERA_ICP_PAS_H
#define GIULIA_CAMERA_ICP_PAS_H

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
 * 1. SM8650 Titan 880 Camera ICP v2.1 Constants & Result / Phase Enums
 * ========================================================================== */

#define GICP_PAS_ID                     UINT32_C(33) /* 0x21 */
#define GICP_CARVEOUT_PHYS              UINT64_C(0x9b300000)
#define GICP_CARVEOUT_BYTES             UINT32_C(0x00800000)

#define GICP_CSR_PHYS                   UINT64_C(0x0ac01000)
#define GICP_CSR_BYTES                  UINT32_C(0x00001000)
#define GICP_WD0_PHYS                   UINT64_C(0x0ac04000)
#define GICP_WD0_BYTES                  UINT32_C(0x00001000)
#define GICP_CAMCC_PHYS                 UINT64_C(0x0ade0000)
#define GICP_CAMCC_BYTES                UINT32_C(0x00020000)
#define GICP_CPAS_PHYS                  UINT64_C(0x0ac13000)
#define GICP_CCI0_PHYS                  UINT64_C(0x0ac15000)
#define GICP_CCI1_PHYS                  UINT64_C(0x0ac16000)
#define GICP_CCI2_PHYS                  UINT64_C(0x0ac17000)
#define GICP_FRONT_I2C_PHYS             UINT64_C(0x00884000)

#define GICP_HW_VERSION_V2_1            UINT32_C(0x00000201)
#define GICP_GIC_SPI                    UINT32_C(463) /* 0x1cf */
#define GICP_GIC_INTID                  UINT32_C(495)
#define GICP_QOS_VAL                    UINT32_C(0x00000808)

/* Ace 5 DT UBWC 4.0 IPE/BPS defaults (runtime.dts:34663-34666). */
#define GICP_ACE5_UBWC_FETCH_CFG        UINT32_C(0x0000707b)
#define GICP_ACE5_UBWC_WRITE_CFG        UINT32_C(0x000161ef)

/* Ace 5 DT `msm_cam_smmu_icp` (apps_smmu@15000000) & HFI IOVA layout
 * (runtime.dts:33267-33355, camera-kernel fw_inc/hfi_reg.h).
 * All 5 SIDs share the single `msm_cam_smmu_icp` SMMU context bank. */
#define GICP_SMMU_SID_ICP               UINT32_C(0x1820)
#define GICP_SMMU_SID_ICP_EXTRA0        UINT32_C(0x1800)
#define GICP_SMMU_SID_ICP_EXTRA1        UINT32_C(0x1840)
#define GICP_SMMU_SID_ICP_EXTRA2        UINT32_C(0x1880)
#define GICP_SMMU_SID_ICP_EXTRA3        UINT32_C(0x18c0)
#define GICP_IOVA_FW_UNCACHED_BASE      UINT32_C(0xc0300000)
#define GICP_IOVA_FW_UNCACHED_BYTES     UINT32_C(0x00400000)
#define GICP_IOVA_QTBL                  UINT32_C(0xc0300000)
#define GICP_IOVA_CMD_Q                 UINT32_C(0xc0302000)
#define GICP_IOVA_MSG_Q                 UINT32_C(0xc0305000)
#define GICP_IOVA_DBG_Q                 UINT32_C(0xc0308000)
#define GICP_IOVA_SFR                   UINT32_C(0xc0322000)
#define GICP_HFI_SLAB_BYTES             UINT32_C(0x00024000) /* 144 KiB: qtbl+cmd+msg+dbg(100K)+sfr */
#define GICP_IOVA_SEC_HEAP              UINT32_C(0xc0400000)
#define GICP_HFI_STOCK_DBG_Q_BYTES      UINT32_C(102400)     /* ICP_DBG_Q_SIZE_IN_BYTES (25*4K) */
#define GICP_HFI_STOCK_SEC_HEAP_BYTES   UINT32_C(0x00100000) /* ICP_SEC_HEAP_SIZE_IN_BYTES (1 MiB) */
#define GICP_IOVA_SHMEM_BASE            UINT32_C(0xc0700000)
#define GICP_IOVA_SHMEM_BYTES           UINT32_C(0x38e00000)
#define GICP_IOVA_IO_BASE               UINT32_C(0xf9500000)
#define GICP_IOVA_IO_BYTES              UINT32_C(0x06a00000)

/* Pack container constants (GCFWPK1). */
#define GICP_PAGE_BYTES                 UINT32_C(4096)
#define GICP_MAX_COPY_CHUNK_BYTES       UINT32_C(0x00200000) /* 2 MiB */
#define GICP_MAX_PACK_BYTES             UINT32_C(0x01000000) /* 16 MiB */
#define GICP_PACK_HEADER_BYTES          UINT32_C(4096)
#define GICP_PACK_FORMAT_VERSION        UINT32_C(1)
#define GICP_PACK_FLAG_RELOCATABLE      UINT32_C(0x00000001)
#define GICP_PACK_FLAG_HAS_BSS_OVERLAY  UINT32_C(0x00000002)
#define GICP_PACK_FLAG_VALID_MASK \
    (GICP_PACK_FLAG_RELOCATABLE | GICP_PACK_FLAG_HAS_BSS_OVERLAY)
#define GICP_PACK_SEG_TABLE_OFF         UINT32_C(192)
#define GICP_PACK_SEG_RECORD_BYTES      UINT32_C(32)
#define GICP_MAX_SEGMENTS               UINT32_C(64)
#define GICP_MAX_PHDRS                  UINT32_C(80)
#define GICP_ELF_MACHINE_XTENSA         UINT32_C(0x5e)
#define GICP_PF_QCOM_TYPE_MASK          UINT32_C(0x07000000)
#define GICP_PF_QCOM_HASH               UINT32_C(0x02000000)
#define GICP_PF_QCOM_RELOCATABLE        UINT32_C(0x08000000)
#define GICP_MAX_DMA_PA_LIMIT           (UINT64_C(1) << 40)

/* Verified stock Ace 5 (PKG110) GCFWPK1 digest pin (zero vendor bytes). */
#define GICP_STOCK_PACK_BYTES           UINT32_C(626688)
static const uint8_t gicp_stock_pack_sha256[32] = {
    0x56u, 0xc4u, 0x40u, 0xa8u, 0xfdu, 0xf4u, 0x8du, 0xdfu,
    0x7eu, 0x94u, 0x43u, 0xbcu, 0xfeu, 0x54u, 0xd5u, 0xafu,
    0x4cu, 0x34u, 0xfau, 0x41u, 0x8fu, 0x8cu, 0x2fu, 0x53u,
    0x74u, 0x00u, 0x48u, 0x89u, 0x58u, 0xc0u, 0x02u, 0x6au
};

/* SCM64 SiP PIL calls. */
#define GICP_SMC_INFO_AVAIL_FAST        UINT32_C(0xc2000601)
#define GICP_SMC_INFO_AVAIL_STD         UINT32_C(0x42000601)
#define GICP_SMC_PAS_BASE               UINT32_C(0x42000200)
#define GICP_PAS_CMD_INIT_IMAGE         UINT32_C(1)
#define GICP_PAS_CMD_MEM_SETUP          UINT32_C(2)
#define GICP_PAS_CMD_AUTH_AND_RESET     UINT32_C(5)
#define GICP_PAS_CMD_SHUTDOWN           UINT32_C(6)
#define GICP_PAS_CMD_IS_SUPPORTED       UINT32_C(7)
#define GICP_SCM_INFO_INIT_IMAGE        UINT32_C(0x82) /* QCOM_SCM_ARGS(2, VAL, RW) */
#define GICP_SCM_INFO_MEM_SETUP         UINT32_C(3)
#define GICP_SCM_INFO_ONE_VAL           UINT32_C(1)

/* ICP v2.1 CSR register offsets relative to 0x0ac01000
 * (cam_icp_v2_reg.h, cam_icp_v2_dev.c, fw_inc/hfi_reg.h).
 * Note: on SM8650 (`qcom,cam-icp_v2_1`), `0x0ac01000` is `icp_csr` (NOT `icp_sys`
 * which is TZ-protected); `icp-version = 0x201` is a DT property, and `0x000` /
 * `0x00c` read 0x0 on live v2.1 silicon. Live firmware handshake uses `GP[1..20]`
 * (`0x24..0x70`), `OB_IRQ_*` (`0x200..0x210`), `HOST2ICPINT` (`0x300`), and
 * `PFAULT_INFO` (`0x400`). */
#define GICP_REG_HW_VERSION             UINT32_C(0x000)
#define GICP_REG_SYS_STATUS             UINT32_C(0x00c)
#define GICP_GP_BASE                    UINT32_C(0x020)
#define GICP_REG_FW_VERSION             (GICP_GP_BASE + UINT32_C(0x04)) /* GP[1]  = 0x24 */
#define GICP_REG_HOST_ICP_INIT_REQ      (GICP_GP_BASE + UINT32_C(0x08)) /* GP[2]  = 0x28 */
#define GICP_REG_ICP_HOST_INIT_RESP     (GICP_GP_BASE + UINT32_C(0x0c)) /* GP[3]  = 0x2c */
#define GICP_REG_SHARED_MEM_PTR         (GICP_GP_BASE + UINT32_C(0x10)) /* GP[4]  = 0x30 */
#define GICP_REG_SHARED_MEM_SIZE        (GICP_GP_BASE + UINT32_C(0x14)) /* GP[5]  = 0x34 */
#define GICP_REG_QTBL_PTR               (GICP_GP_BASE + UINT32_C(0x18)) /* GP[6]  = 0x38 */
#define GICP_REG_SEC_HEAP_PTR           (GICP_GP_BASE + UINT32_C(0x1c)) /* GP[7]  = 0x3c */
#define GICP_REG_SEC_HEAP_SIZE          (GICP_GP_BASE + UINT32_C(0x20)) /* GP[8]  = 0x40 */
#define GICP_REG_SFR_PTR                (GICP_GP_BASE + UINT32_C(0x28)) /* GP[10] = 0x48 */
#define GICP_REG_QDSS_IOVA              (GICP_GP_BASE + UINT32_C(0x2c)) /* GP[11] = 0x4c */
#define GICP_REG_QDSS_SIZE              (GICP_GP_BASE + UINT32_C(0x30)) /* GP[12] = 0x50 */
#define GICP_REG_IO_REGION_IOVA         (GICP_GP_BASE + UINT32_C(0x34)) /* GP[13] = 0x54 */
#define GICP_REG_IO_REGION_SIZE         (GICP_GP_BASE + UINT32_C(0x38)) /* GP[14] = 0x58 */
#define GICP_REG_IO2_REGION_IOVA        (GICP_GP_BASE + UINT32_C(0x3c)) /* GP[15] = 0x5c */
#define GICP_REG_IO2_REGION_SIZE        (GICP_GP_BASE + UINT32_C(0x40)) /* GP[16] = 0x60 */
#define GICP_REG_FWUNCACHED_IOVA        (GICP_GP_BASE + UINT32_C(0x44)) /* GP[17] = 0x64 */
#define GICP_REG_FWUNCACHED_SIZE        (GICP_GP_BASE + UINT32_C(0x48)) /* GP[18] = 0x68 */
#define GICP_REG_DEV_REGION_IOVA        (GICP_GP_BASE + UINT32_C(0x4c)) /* GP[19] = 0x6c */
#define GICP_REG_DEV_REGION_SIZE        (GICP_GP_BASE + UINT32_C(0x50)) /* GP[20] = 0x70 */
#define GICP_REG_CSR_DBG_STATUS         UINT32_C(0x0c0)
#define GICP_REG_CSR_DBG_CTRL           UINT32_C(0x0c4)

#define GICP_REG_OB_IRQ_MASK            UINT32_C(0x200)
#define GICP_REG_OB_IRQ_CLEAR           UINT32_C(0x204)
#define GICP_REG_OB_IRQ_SET             UINT32_C(0x208)
#define GICP_REG_OB_IRQ_STATUS          UINT32_C(0x20c)
#define GICP_REG_OB_IRQ_CMD             UINT32_C(0x210)
#define GICP_REG_HOST2ICPINT            UINT32_C(0x300)
#define GICP_REG_PFAULT_INFO            UINT32_C(0x400)

/* IRQ & handshake bitfields. */
#define GICP_IRQ_ICP2HOSTINT            UINT32_C(1u << 2)
#define GICP_IRQ_WDT_BARK_WS0           UINT32_C(1u << 3)
#define GICP_IRQ_WDT_BITE_WS0           UINT32_C(1u << 4)
#define GICP_IRQ_WDT_BARK_WS1           UINT32_C(1u << 5)
#define GICP_IRQ_WDT_BITE_WS1           UINT32_C(1u << 6)
#define GICP_IRQ_SET_CMD                UINT32_C(1u << 0)
#define GICP_IRQ_CLEAR_CMD              UINT32_C(1u << 1)
#define GICP_HOST2ICPINT_BIT            UINT32_C(1u << 0)

#define GICP_INIT_REQ_RESET             UINT32_C(0)
#define GICP_INIT_REQ_SET               UINT32_C(1)
#define GICP_INIT_RESP_RESET            UINT32_C(0)
#define GICP_INIT_RESP_SUCCESS          UINT32_C(1)
#define GICP_INIT_RESP_FAILED           UINT32_C(2)

/* Camera ICP HFI queue table & packet constants (fw_inc/hfi_reg.h, hfi_sys_defs.h). */
#define GICP_HFI_MAX_QUEUES             UINT32_C(4)
#define GICP_HFI_NUM_ACTIVE_QUEUES      UINT32_C(3)
#define GICP_HFI_QID_CMD                UINT32_C(0)
#define GICP_HFI_QID_MSG                UINT32_C(1)
#define GICP_HFI_QID_DBG                UINT32_C(2)
#define GICP_HFI_QTBL_PAGE_BYTES        UINT32_C(4096)
#define GICP_HFI_SFR_BYTES              UINT32_C(4096)
#define GICP_HFI_DEFAULT_CMD_Q_BYTES    UINT32_C(8192)
#define GICP_HFI_DEFAULT_MSG_Q_BYTES    UINT32_C(8192)
#define GICP_HFI_DEFAULT_DBG_Q_BYTES    UINT32_C(16384)
#define GICP_HFI_MIN_Q_BYTES            UINT32_C(4096)
#define GICP_HFI_MAX_Q_BYTES            UINT32_C(262144)
#define GICP_HFI_MAX_MSG_WORDS          UINT32_C(128)
#define GICP_HFI_QTBL_VERSION           UINT32_C(0xffffffff)
#define GICP_HFI_QHDR_ACTIVE            UINT32_C(1)
#define GICP_HFI_TX_MODE2               UINT32_C(0x01000000)
#define GICP_HFI_RX_MODE2               UINT32_C(0x00010000)
#define GICP_HFI_DBG_TX_WM              UINT32_C(1024)

#define GICP_HFI_CMD_SYS_INIT           UINT32_C(0x00010001)
#define GICP_HFI_CMD_SYS_PC_PREP        UINT32_C(0x00010002)
#define GICP_HFI_CMD_SYS_SET_PROPERTY   UINT32_C(0x00010003)
#define GICP_HFI_CMD_SYS_GET_PROPERTY   UINT32_C(0x00010004)
#define GICP_HFI_CMD_SYS_PING           UINT32_C(0x00010005)
#define GICP_HFI_CMD_SYS_RESET          UINT32_C(0x00010006)

#define GICP_HFI_MSG_SYS_INIT_DONE      UINT32_C(0x00020001)
#define GICP_HFI_MSG_SYS_PC_PREP_DONE   UINT32_C(0x00020002)
#define GICP_HFI_MSG_SYS_DEBUG          UINT32_C(0x00020003)
#define GICP_HFI_MSG_SYS_IDLE           UINT32_C(0x00020004)
#define GICP_HFI_MSG_SYS_PROPERTY_INFO  UINT32_C(0x00020005)
#define GICP_HFI_MSG_SYS_PING_ACK       UINT32_C(0x00020006)
#define GICP_HFI_MSG_SYS_RESET_ACK      UINT32_C(0x00020007)
#define GICP_HFI_MSG_EVENT_NOTIFY       UINT32_C(0x00020008)

#define GICP_HFI_PROP_SYS_UBWC_CFG      UINT32_C(0x00000002)
#define GICP_HFI_PROP_SYS_IMAGE_VER     UINT32_C(0x00000003)
#define GICP_HFI_PROP_SYS_UBWC_CFG_EX   UINT32_C(0x00000009)
#define GICP_HFI_ERR_SYS_NONE           UINT32_C(0)

#define GICP_DEFAULT_INIT_POLLS         UINT32_C(500)
#define GICP_DEFAULT_MSG_POLLS          UINT32_C(200)
#define GICP_POLL_DELAY_US              UINT32_C(100)

/* Ace 5 4-camera board table counts & bus type enums. */
#define GICP_ACE5_SENSOR_COUNT          UINT32_C(4)
#define GICP_ACE5_CCI_COUNT             UINT32_C(3)
#define GICP_BUS_CCI                    UINT32_C(1)
#define GICP_BUS_GENI_I2C               UINT32_C(2)
#define GICP_SENSOR_FLAG_HAS_OIS        UINT32_C(1u << 0)
#define GICP_SENSOR_FLAG_HAS_AF         UINT32_C(1u << 1)
#define GICP_SENSOR_FLAG_HAS_EEPROM     UINT32_C(1u << 2)
#define GICP_SENSOR_FLAG_HAS_FLASH      UINT32_C(1u << 3)
#define GICP_SENSOR_FLAG_AON_FRONT      UINT32_C(1u << 4)
#define GICP_SENSOR_FLAG_HAS_QSC        UINT32_C(1u << 5)

enum gicp_result {
    GICP_OK                  = 0,
    GICP_ERR_ARG             = 1,
    GICP_ERR_PACK            = 2,
    GICP_ERR_SHA256          = 3,
    GICP_ERR_PIN             = 4,
    GICP_ERR_OVERLAP         = 5,
    GICP_ERR_PREREQ          = 6,
    GICP_ERR_METADATA        = 7,
    GICP_ERR_SCM_TRANSPORT   = 8,
    GICP_ERR_SCM_UNSUPPORTED = 9,
    GICP_ERR_SCM_SECURE      = 10,
    GICP_ERR_WC_COPY         = 11,
    GICP_ERR_CACHE_CLEAN     = 12,
    GICP_ERR_HFI_QUEUE       = 13,
    GICP_ERR_HFI_INIT_FAIL   = 14,
    GICP_ERR_HFI_INIT_TMO    = 15,
    GICP_ERR_HFI_CMD_FAIL    = 16,
    GICP_ERR_HFI_WDT_BITE    = 17,
    GICP_ERR_QUARANTINED     = 18,
    GICP_ERR_STATE           = 19,
    GICP_ERR_BOARD_GPIO      = 20
};

enum gicp_phase {
    GICP_PHASE_IDLE         = 0,
    GICP_PHASE_VALIDATED    = 1,
    GICP_PHASE_PAS_PROBED   = 2,
    GICP_PHASE_MDT_LOADED   = 3,
    GICP_PHASE_MEM_SETUP    = 4,
    GICP_PHASE_SEG_LOADED   = 5,
    GICP_PHASE_AUTH_RESET   = 6,
    GICP_PHASE_HFI_BOOTED   = 7,
    GICP_PHASE_SYS_READY    = 8,
    GICP_PHASE_PC_READY     = 9,
    GICP_PHASE_SHUTDOWN     = 10,
    GICP_PHASE_FAILED       = 11
};

/* ==========================================================================
 * 2. Data Structures (Explicitly Padded for -Wpadded Cleanliness)
 * ========================================================================== */

struct gicp_phys_region {
    uint64_t base;
    uint64_t bytes;
    const char *name;
};

struct gicp_mem_policy {
    uint64_t xnu_ram_base;
    uint64_t xnu_ram_bytes;
    uint64_t extra_excl_base;
    uint64_t extra_excl_bytes;
};

struct gicp_segment {
    uint32_t phdr_index;
    uint32_t dest_offset;
    uint32_t mem_bytes;
    uint32_t file_bytes;
    uint32_t data_offset;
    uint32_t elf_paddr;
    uint32_t elf_flags;
    uint32_t reserved;
};

struct gicp_pack_plan {
    const uint8_t *pack;
    uint64_t carveout_phys;
    uint32_t pack_bytes;
    uint32_t pack_flags;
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
    uint32_t bss_overlay_count;
    uint8_t mbn_sha256[32];
    uint8_t payload_sha256[32];
    uint8_t header_sha256[32];
    struct gicp_segment segments[GICP_MAX_SEGMENTS];
};

/* Wire-exact Camera ICP HFI Queue Table Header (24 bytes, fw_inc/hfi_reg.h). */
struct gicp_hfi_qtbl_hdr {
    uint32_t qtbl_version;
    uint32_t qtbl_size;
    uint32_t qtbl_qhdr0_offset;
    uint32_t qtbl_qhdr_size;
    uint32_t qtbl_num_q;
    uint32_t qtbl_num_active_q;
};

/* Wire-exact Camera ICP HFI Queue Header (956 bytes, 60-byte cache-line isolation
 * padding between every register as required by SM8650 CAMERA_ICP.mbn). */
struct gicp_hfi_q_hdr {
    uint32_t dummy0[15];
    uint32_t qhdr_status;
    uint32_t dummy1[15];
    uint32_t qhdr_start_addr;
    uint32_t dummy2[15];
    uint32_t qhdr_type;
    uint32_t dummy3[15];
    uint32_t qhdr_q_size;
    uint32_t dummy4[15];
    uint32_t qhdr_pkt_size;
    uint32_t dummy5[15];
    uint32_t qhdr_pkt_drop_cnt;
    uint32_t dummy6[15];
    uint32_t qhdr_rx_wm;
    uint32_t dummy7[15];
    uint32_t qhdr_tx_wm;
    uint32_t dummy8[15];
    uint32_t qhdr_rx_req;
    uint32_t dummy9[15];
    uint32_t qhdr_tx_req;
    uint32_t dummy10[15];
    uint32_t qhdr_rx_irq_status;
    uint32_t dummy11[15];
    uint32_t qhdr_tx_irq_status;
    uint32_t dummy12[15];
    uint32_t qhdr_read_idx;
    uint32_t dummy13[15];
    uint32_t qhdr_write_idx;
    uint32_t dummy14[15];
};

/* Wire-exact Camera ICP HFI Queue Table (24 + 4*956 = 3848 bytes <= 4 KiB). */
struct gicp_hfi_qtbl {
    struct gicp_hfi_qtbl_hdr q_tbl_hdr;
    struct gicp_hfi_q_hdr q_hdr[GICP_HFI_MAX_QUEUES];
};

/* Camera HFI memory & ring descriptor. */
struct gicp_hfi_ring {
    uint8_t *qtbl_va;
    uint8_t *cmd_q_va;
    uint8_t *msg_q_va;
    uint8_t *dbg_q_va;
    uint8_t *sfr_va;
    uint64_t qtbl_phys;
    uint64_t cmd_q_phys;
    uint64_t msg_q_phys;
    uint64_t dbg_q_phys;
    uint64_t sfr_phys;
    uint32_t qtbl_iova;
    uint32_t cmd_q_iova;
    uint32_t msg_q_iova;
    uint32_t dbg_q_iova;
    uint32_t sfr_iova;
    uint32_t shmem_iova;
    uint32_t shmem_bytes;
    uint32_t sec_heap_iova;
    uint32_t sec_heap_bytes;
    uint32_t cmd_q_bytes;
    uint32_t msg_q_bytes;
    uint32_t dbg_q_bytes;
    uint32_t io_region_iova;
    uint32_t io_region_bytes;
    uint32_t fw_uncached_iova;
    uint32_t fw_uncached_bytes;
    uint32_t dev_region_iova;
    uint32_t dev_region_bytes;
    uint32_t event_mode;    /* 0=INTR_MODE, 1=WM_MODE (mode 2), 2=POLL_MODE */
    uint32_t initialized;
};

struct gicp_ubwc_cfg_ext {
    uint32_t bps_fetch;
    uint32_t bps_write;
    uint32_t ipe_fetch;
    uint32_t ipe_write;
    uint32_t ofe_fetch;
    uint32_t ofe_write;
};

/* Read-only Ace 5 CCI controller descriptor. */
struct gicp_cci_desc {
    uint64_t mmio_phys;
    const char *name;
    uint32_t mmio_bytes;
    uint32_t index;
    uint32_t gic_spi;
    uint32_t camcc_clk_cbcr;
    uint16_t m0_sda_gpio;
    uint16_t m0_scl_gpio;
    uint16_t m1_sda_gpio;
    uint16_t m1_scl_gpio;
};

/* Read-only Ace 5 4-camera sensor board descriptor (runtime.dts). */
struct gicp_sensor_desc {
    uint64_t ctrl_bus_phys;
    uint64_t csiphy_phys;
    const char *role;
    const char *part_name;
    uint32_t cell_index;
    uint32_t bus_type;       /* GICP_BUS_CCI or GICP_BUS_GENI_I2C */
    uint32_t bus_index;      /* CCI index (0..2) or QUP2 SE index (1) */
    uint32_t bus_master;     /* CCI master (0/1) or 0 for GENI I2C */
    uint32_t csiphy_index;
    uint32_t mclk_clk_id;
    uint32_t mclk_cbcr_off;
    uint32_t mclk_rate_hz;
    uint32_t flags;
    uint16_t sda_gpio;
    uint16_t scl_gpio;
    uint16_t mclk_gpio;
    uint16_t reset_gpio;
    uint16_t i2c_addr_7bit;  /* 0 if resolved via sensor driver probe table */
    uint16_t eeprom_addr_7bit;
    uint16_t yaw_deg;
    uint16_t pitch_deg;
    uint16_t roll_deg;
    uint16_t ois_gyro_type;
};

struct gicp_ops {
    void *cookie;
    int (*authorize)(void *cookie, uint32_t op_tag);
    int (*prepare_hw)(void *cookie);
    void (*release_hw)(void *cookie);
    int (*scm_call)(void *cookie, struct ggs_regs *regs);
    int (*delay_us)(void *cookie, uint32_t usec);
    int (*mdt_alloc)(void *cookie, const uint8_t *mdt, size_t mdt_bytes, uint64_t *out_pa);
    void (*mdt_free)(void *cookie);
    int (*wc_write_chunk)(void *cookie, uint64_t phys_addr, const uint8_t *src, size_t bytes);
    int (*cache_clean)(void *cookie, uint64_t phys_addr, const void *va, size_t bytes);
    /* Gunyah-safe single-register 32-bit MMIO relative to icp_csr (0x0ac01000). */
    uint32_t (*mmio_read32)(void *cookie, uint32_t reg_offset);
    void (*mmio_write32)(void *cookie, uint32_t reg_offset, uint32_t value);
};

struct gicp_state {
    struct ggs_state scm;
    uint64_t mdt_pa;
    uint64_t copied_bytes;
    uint64_t zeroed_bytes;
    uint64_t last_secure_result;
    uint64_t last_ping_cookie;
    uint64_t fail_scm_x[2];
    uint32_t phase;
    uint32_t result;
    uint32_t pas_supported;
    uint32_t pas_probed;
    uint32_t hw_prepared;
    uint32_t mdt_allocated;
    uint32_t mem_setup_done;
    uint32_t auth_attempted;
    uint32_t icp_running;
    uint32_t quarantined;
    uint32_t rollback_attempted;
    uint32_t rollback_ok;
    uint32_t copy_chunks;
    uint32_t max_chunk_bytes;
    uint32_t cache_clean_calls;
    uint32_t bss_overlay_segs;
    uint32_t hw_version;
    uint32_t sys_status;
    uint32_t fw_version;
    uint32_t init_resp;
    uint32_t hfi_ready;
    uint32_t hfi_sys_init_ack;
    uint32_t hfi_ubwc_sent;
    uint32_t hfi_ping_ack;
    uint32_t hfi_pc_ready;
    uint32_t last_irq_status;
    uint32_t last_msg_type;
    uint32_t overlap_region_idx;
    int32_t backend_rc;
    uint32_t reserved_pad;
};

/* ==========================================================================
 * 3. AArch64 Gunyah EL2 Safe MMIO (ESR.ISV=1) & `dc cvac` Helpers
 * ========================================================================== */

#if !defined(GICP_HOST_TEST) && defined(__aarch64__)
static inline uint32_t gicp_aarch64_mmio_read32(uintptr_t mmio_base, uint32_t offset)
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

static inline void gicp_aarch64_mmio_write32(uintptr_t mmio_base, uint32_t offset, uint32_t val)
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

static inline void gicp_aarch64_cache_clean_va(const void *va, size_t bytes)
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
#endif

/* ==========================================================================
 * 4. Freestanding Primitives, Little-Endian Helpers & Two-Slice SHA-256
 * ========================================================================== */

static inline uint16_t gicp_rd16(const uint8_t *p)
{
    return (uint16_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8u));
}

static inline uint32_t gicp_rd32(const uint8_t *p)
{
    return (uint32_t)p[0]
        | ((uint32_t)p[1] << 8u)
        | ((uint32_t)p[2] << 16u)
        | ((uint32_t)p[3] << 24u);
}

static inline uint64_t gicp_rd64(const uint8_t *p)
{
    return (uint64_t)gicp_rd32(p) | ((uint64_t)gicp_rd32(p + 4) << 32u);
}

static inline void gicp_wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8u) & 0xffu);
    p[2] = (uint8_t)((v >> 16u) & 0xffu);
    p[3] = (uint8_t)((v >> 24u) & 0xffu);
}

static inline void gicp_wr64(uint8_t *p, uint64_t v)
{
    gicp_wr32(p, (uint32_t)(v & UINT64_C(0xffffffff)));
    gicp_wr32(p + 4, (uint32_t)(v >> 32u));
}

static inline uint32_t gicp_dma_load32(const volatile uint32_t *p)
{
    return *p;
}

static inline void gicp_dma_store32(volatile uint32_t *p, uint32_t v)
{
    *p = v;
}

static inline void gicp_memzero(void *dst, size_t n)
{
    volatile uint8_t *p;
    size_t i;

    p = (volatile uint8_t *)dst;
    for (i = 0u; i < n; ++i) {
        p[i] = 0u;
    }
}

static inline void gicp_memcpy(void *dst, const void *src, size_t n)
{
    volatile uint8_t *d;
    const volatile uint8_t *s;
    size_t i;

    d = (volatile uint8_t *)dst;
    s = (const volatile uint8_t *)src;
    for (i = 0u; i < n; ++i) {
        d[i] = s[i];
    }
}

static inline int gicp_is_all_zero(const uint8_t *p, size_t n)
{
    size_t i;

    for (i = 0u; i < n; ++i) {
        if (p[i] != 0u) {
            return 0;
        }
    }
    return 1;
}

static inline int gicp_range_valid(size_t total, uint32_t offset, uint32_t len)
{
    return (size_t)offset <= total && (size_t)len <= total - (size_t)offset;
}

static inline uint64_t gicp_align_up_u64(uint64_t val, uint64_t align)
{
    return (val + (align - 1u)) & ~(align - 1u);
}

static inline uint32_t gicp_align_up_u32(uint32_t val, uint32_t align)
{
    return (val + (align - 1u)) & ~(align - 1u);
}

static inline int gicp_ranges_overlap(uint64_t a_base, uint64_t a_len,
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

static inline void gicp_sha256_two_slices(const uint8_t *a, size_t a_len,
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
 * 5. Ace 5 Reserved-Memory Disjointness & Read-Only 4-Camera Board Tables
 * ========================================================================== */

#define GICP_HW_EXCL_COUNT UINT32_C(11)

static inline const struct gicp_phys_region *gicp_hw_exclusions(uint32_t *out_count)
{
    static const struct gicp_phys_region k_excl[GICP_HW_EXCL_COUNT] = {
        { UINT64_C(0x80000000), UINT64_C(0x00e00000), "gunyah-hyp" },
        { UINT64_C(0x80e00000), UINT64_C(0x00400000), "cpusys-vm" },
        { UINT64_C(0x81d00000), UINT64_C(0x00200000), "smem" },
        { UINT64_C(0x8bc00000), UINT64_C(0x0f400000), "mpss" },
        { UINT64_C(0x9b000000), UINT64_C(0x00080000), "mpss-dtb" },
        { UINT64_C(0x9b09a000), UINT64_C(0x00002000), "gpu-zap" },
        { UINT64_C(0x9bb00000), UINT64_C(0x00800000), "video-iris" },
        { UINT64_C(0x9c300000), UINT64_C(0x00700000), "cvp-eva" },
        { UINT64_C(0x9ca00000), UINT64_C(0x01400000), "cdsp" },
        { UINT64_C(0x9de80000), UINT64_C(0x05300000), "adsp-dtb-ram" },
        { UINT64_C(0xd5100000), UINT64_C(0x02b00000), "display-splash" }
    };

    if (out_count) {
        *out_count = GICP_HW_EXCL_COUNT;
    }
    return k_excl;
}

static inline int gicp_check_phys_disjoint(uint64_t base, uint64_t bytes,
                                           int check_xnu_ram,
                                           int check_camera_carveout,
                                           const struct gicp_mem_policy *policy,
                                           uint32_t *out_conflict_idx)
{
    const struct gicp_phys_region *excl;
    uint32_t count;
    uint32_t i;

    if (bytes == 0u || base > UINT64_MAX - bytes) {
        if (out_conflict_idx) {
            *out_conflict_idx = UINT32_C(0xffffffff);
        }
        return GICP_ERR_OVERLAP;
    }

    excl = gicp_hw_exclusions(&count);
    for (i = 0u; i < count; ++i) {
        if (gicp_ranges_overlap(base, bytes, excl[i].base, excl[i].bytes)) {
            if (out_conflict_idx) {
                *out_conflict_idx = i;
            }
            return GICP_ERR_OVERLAP;
        }
    }

    if (check_camera_carveout
        && gicp_ranges_overlap(base, bytes, GICP_CARVEOUT_PHYS, (uint64_t)GICP_CARVEOUT_BYTES)) {
        if (out_conflict_idx) {
            *out_conflict_idx = UINT32_C(100);
        }
        return GICP_ERR_OVERLAP;
    }

    if (policy) {
        if (check_xnu_ram && policy->xnu_ram_bytes > 0u
            && gicp_ranges_overlap(base, bytes, policy->xnu_ram_base, policy->xnu_ram_bytes)) {
            if (out_conflict_idx) {
                *out_conflict_idx = UINT32_C(101);
            }
            return GICP_ERR_OVERLAP;
        }
        if (policy->extra_excl_bytes > 0u
            && gicp_ranges_overlap(base, bytes, policy->extra_excl_base, policy->extra_excl_bytes)) {
            if (out_conflict_idx) {
                *out_conflict_idx = UINT32_C(102);
            }
            return GICP_ERR_OVERLAP;
        }
    }

    if (out_conflict_idx) {
        *out_conflict_idx = 0u;
    }
    return GICP_OK;
}

/* SM8650 Ace 5 TrustZone-reserved TLMM GPIOs that must NEVER be touched. */
static inline int gicp_gpio_is_tz_reserved(uint32_t gpio)
{
    return (gpio == 36u || gpio == 37u || gpio == 38u || gpio == 39u || gpio == 74u) ? 1 : 0;
}

static inline const struct gicp_cci_desc *gicp_ace5_cci_buses(uint32_t *out_count)
{
    static const struct gicp_cci_desc k_cci[GICP_ACE5_CCI_COUNT] = {
        { GICP_CCI0_PHYS, "cci0", UINT32_C(0x1000), 0u, 426u, UINT32_C(0x131e4), 113u, 114u, 115u, 116u },
        { GICP_CCI1_PHYS, "cci1", UINT32_C(0x1000), 1u, 427u, UINT32_C(0x13200), 117u, 118u, 12u,  13u  },
        { GICP_CCI2_PHYS, "cci2", UINT32_C(0x1000), 2u, 428u, UINT32_C(0x1321c), 112u, 153u, 119u, 120u }
    };

    if (out_count) {
        *out_count = GICP_ACE5_CCI_COUNT;
    }
    return k_cci;
}

/* Read-only Ace 5 4-camera sensor/CCI/OIS board table grounded in runtime.dts. */
static inline const struct gicp_sensor_desc *gicp_ace5_sensors(uint32_t *out_count)
{
    static const struct gicp_sensor_desc k_sensors[GICP_ACE5_SENSOR_COUNT] = {
        {
            GICP_CCI0_PHYS, UINT64_C(0x0ace6000),
            "rear-main", "Sony IMX906 (50MP + OIS/AF)",
            0u, GICP_BUS_CCI, 0u, 1u, 1u,
            UINT32_C(0x62), UINT32_C(0x15034), UINT32_C(19200000),
            GICP_SENSOR_FLAG_HAS_OIS | GICP_SENSOR_FLAG_HAS_AF
                | GICP_SENSOR_FLAG_HAS_EEPROM | GICP_SENSOR_FLAG_HAS_FLASH
                | GICP_SENSOR_FLAG_HAS_QSC,
            115u, 116u, 101u, 82u,
            0u, UINT16_C(0x50), /* 8-bit 0xa0 -> 7-bit 0x50 */
            180u, 0u, 90u, 3u
        },
        {
            GICP_CCI0_PHYS, UINT64_C(0x0ace4000),
            "rear-ultrawide", "Sony IMX355 (8MP)",
            1u, GICP_BUS_CCI, 0u, 0u, 0u,
            UINT32_C(0x64), UINT32_C(0x15050), UINT32_C(19200000),
            GICP_SENSOR_FLAG_HAS_EEPROM | GICP_SENSOR_FLAG_HAS_FLASH,
            113u, 114u, 102u, 14u,
            0u, 0u,
            180u, 0u, 90u, 0u
        },
        {
            GICP_CCI1_PHYS, UINT64_C(0x0acea000),
            "rear-macro", "OmniVision OV02B (2MP)",
            2u, GICP_BUS_CCI, 1u, 0u, 3u,
            UINT32_C(0x60), UINT32_C(0x15018), UINT32_C(19200000),
            GICP_SENSOR_FLAG_HAS_EEPROM | GICP_SENSOR_FLAG_HAS_FLASH,
            117u, 118u, 100u, 110u,
            0u, 0u,
            180u, 0u, 90u, 0u
        },
        {
            GICP_FRONT_I2C_PHYS, UINT64_C(0x0acec000),
            "front-selfie-aon", "Sony IMX480 (16MP AON)",
            3u, GICP_BUS_GENI_I2C, 1u, 0u, 4u,
            UINT32_C(0x68), UINT32_C(0x15088), UINT32_C(19200000),
            GICP_SENSOR_FLAG_HAS_EEPROM | GICP_SENSOR_FLAG_AON_FRONT,
            4u, 5u, 104u, 7u,
            UINT16_C(0x20), UINT16_C(0x54),
            180u, 0u, 270u, 0u
        }
    };

    if (out_count) {
        *out_count = GICP_ACE5_SENSOR_COUNT;
    }
    return k_sensors;
}

/* Verify that zero GPIOs in the Ace 5 CCI and 4-camera board tables touch TZ-reserved pins. */
static inline int gicp_validate_board_table(void)
{
    const struct gicp_cci_desc *ccis;
    const struct gicp_sensor_desc *sensors;
    uint32_t cci_n;
    uint32_t sen_n;
    uint32_t i;

    ccis = gicp_ace5_cci_buses(&cci_n);
    for (i = 0u; i < cci_n; ++i) {
        if (gicp_gpio_is_tz_reserved(ccis[i].m0_sda_gpio)
            || gicp_gpio_is_tz_reserved(ccis[i].m0_scl_gpio)
            || gicp_gpio_is_tz_reserved(ccis[i].m1_sda_gpio)
            || gicp_gpio_is_tz_reserved(ccis[i].m1_scl_gpio)) {
            return GICP_ERR_BOARD_GPIO;
        }
    }

    sensors = gicp_ace5_sensors(&sen_n);
    for (i = 0u; i < sen_n; ++i) {
        if (gicp_gpio_is_tz_reserved(sensors[i].sda_gpio)
            || gicp_gpio_is_tz_reserved(sensors[i].scl_gpio)
            || gicp_gpio_is_tz_reserved(sensors[i].mclk_gpio)
            || gicp_gpio_is_tz_reserved(sensors[i].reset_gpio)) {
            return GICP_ERR_BOARD_GPIO;
        }
    }

    return GICP_OK;
}

/* ==========================================================================
 * 6. GCFWPK1 Pack Validator (Ordered BSS-Container + TCM Overlay Support)
 * ========================================================================== */

static inline int gicp_validate_pack(const void *data, size_t bytes,
                                     const uint8_t expected_pack_sha256[32],
                                     const struct gicp_mem_policy *policy,
                                     struct gicp_pack_plan *plan,
                                     uint32_t *out_overlap_idx)
{
    static const uint8_t k_magic[8] = { 'G', 'C', 'F', 'W', 'P', 'K', '1', 0u };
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
        return GICP_ERR_ARG;
    }
    gicp_memzero(plan, sizeof(*plan));

    if (bytes < (size_t)GICP_PACK_HEADER_BYTES
        || bytes > (size_t)GICP_MAX_PACK_BYTES
        || (bytes % (size_t)GICP_PAGE_BYTES) != 0u) {
        return GICP_ERR_PACK;
    }

    p = (const uint8_t *)data;
    for (i = 0u; i < 8u; ++i) {
        if (p[i] != k_magic[i]) {
            return GICP_ERR_PACK;
        }
    }

    total_bytes          = gicp_rd32(p + 8);
    version              = gicp_rd32(p + 12);
    flags                = gicp_rd32(p + 16);
    pas_id               = gicp_rd32(p + 20);
    plan->carveout_phys  = gicp_rd64(p + 24);
    plan->carveout_bytes = gicp_rd32(p + 32);
    plan->elf_machine    = gicp_rd32(p + 36);
    plan->elf_entry      = gicp_rd32(p + 40);
    plan->elf_min_pa     = gicp_rd32(p + 44);
    plan->load_bytes     = gicp_rd32(p + 48);
    plan->raw_span_bytes = gicp_rd32(p + 52);
    plan->mdt_offset     = gicp_rd32(p + 56);
    plan->mdt_bytes      = gicp_rd32(p + 60);
    seg_table_off        = gicp_rd32(p + 64);
    plan->seg_count      = gicp_rd32(p + 68);
    plan->phdr_count     = gicp_rd32(p + 72);
    plan->mbn_bytes      = gicp_rd32(p + 76);
    plan->pack_flags     = flags;

    if ((size_t)total_bytes != bytes
        || version != GICP_PACK_FORMAT_VERSION
        || (flags & ~GICP_PACK_FLAG_VALID_MASK) != 0u
        || (flags & GICP_PACK_FLAG_RELOCATABLE) == 0u
        || pas_id != GICP_PAS_ID
        || plan->carveout_phys != GICP_CARVEOUT_PHYS
        || plan->carveout_bytes != GICP_CARVEOUT_BYTES
        || plan->elf_machine != GICP_ELF_MACHINE_XTENSA
        || seg_table_off != GICP_PACK_SEG_TABLE_OFF
        || plan->seg_count == 0u || plan->seg_count > GICP_MAX_SEGMENTS
        || plan->phdr_count < 3u || plan->phdr_count > GICP_MAX_PHDRS
        || plan->mdt_offset != GICP_PACK_HEADER_BYTES
        || plan->mdt_bytes < 52u
        || !gicp_range_valid(bytes, plan->mdt_offset, plan->mdt_bytes)) {
        return GICP_ERR_PACK;
    }

    if (!gicp_is_all_zero(p + 176, 16u)) {
        return GICP_ERR_PACK;
    }
    seg_tail_off = seg_table_off + plan->seg_count * GICP_PACK_SEG_RECORD_BYTES;
    if (seg_tail_off > GICP_PACK_HEADER_BYTES
        || !gicp_is_all_zero(p + seg_tail_off, (size_t)(GICP_PACK_HEADER_BYTES - seg_tail_off))) {
        return GICP_ERR_PACK;
    }

    rc = gicp_check_phys_disjoint(plan->carveout_phys, (uint64_t)plan->carveout_bytes,
                                  1, 0, policy, out_overlap_idx);
    if (rc != GICP_OK) {
        return rc;
    }

    gicp_memcpy(plan->mbn_sha256, p + 80, 32u);
    gicp_memcpy(plan->payload_sha256, p + 112, 32u);
    gicp_memcpy(plan->header_sha256, p + 144, 32u);

    gicp_sha256_two_slices(p, 144u, p + 176, (size_t)(GICP_PACK_HEADER_BYTES - 176u), digest);
    if (!gwh_equal(digest, plan->header_sha256)) {
        return GICP_ERR_SHA256;
    }
    gwh_sha256(p + GICP_PACK_HEADER_BYTES, bytes - (size_t)GICP_PACK_HEADER_BYTES, digest);
    if (!gwh_equal(digest, plan->payload_sha256)) {
        return GICP_ERR_SHA256;
    }

    if (expected_pack_sha256) {
        gwh_sha256(p, bytes, digest);
        if (!gwh_equal(digest, expected_pack_sha256)) {
            return GICP_ERR_PIN;
        }
    }

    cursor = gicp_align_up_u32(plan->mdt_offset + plan->mdt_bytes, GICP_PAGE_BYTES);
    if ((size_t)cursor > bytes
        || !gicp_is_all_zero(p + plan->mdt_offset + plan->mdt_bytes,
                             (size_t)(cursor - plan->mdt_offset - plan->mdt_bytes))) {
        return GICP_ERR_PACK;
    }

    mdt = p + plan->mdt_offset;
    if (gicp_rd32(mdt) != UINT32_C(0x464c457f)
        || mdt[4] != 1u || mdt[5] != 1u || mdt[6] != 1u
        || gicp_rd16(mdt + 16) != 2u
        || gicp_rd16(mdt + 18) != (uint16_t)GICP_ELF_MACHINE_XTENSA
        || gicp_rd32(mdt + 20) != 1u
        || gicp_rd32(mdt + 24) != plan->elf_entry
        || gicp_rd32(mdt + 28) != 52u
        || gicp_rd16(mdt + 40) != 52u
        || gicp_rd16(mdt + 42) != 32u
        || gicp_rd16(mdt + 44) != (uint16_t)plan->phdr_count) {
        return GICP_ERR_PACK;
    }

    elf_hdr_bytes = 52u + plan->phdr_count * 32u;
    if (elf_hdr_bytes > plan->mdt_bytes) {
        return GICP_ERR_PACK;
    }
    if (gicp_rd32(mdt + 52) != 0u
        || gicp_rd32(mdt + 56) != 0u
        || gicp_rd32(mdt + 68) != elf_hdr_bytes
        || gicp_rd32(mdt + 72) != 0u) {
        return GICP_ERR_PACK;
    }
    if ((plan->elf_min_pa & (GICP_PAGE_BYTES - 1u)) != 0u) {
        return GICP_ERR_PACK;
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
        p_type   = gicp_rd32(ph);
        p_paddr  = gicp_rd32(ph + 12);
        p_filesz = gicp_rd32(ph + 16);
        p_memsz  = gicp_rd32(ph + 20);
        p_flags  = gicp_rd32(ph + 24);
        p_align  = gicp_rd32(ph + 28);

        if ((p_flags & GICP_PF_QCOM_TYPE_MASK) == GICP_PF_QCOM_HASH) {
            if (p_type != 0u || p_filesz == 0u || p_filesz != p_memsz
                || elf_hdr_bytes + p_filesz != plan->mdt_bytes) {
                return GICP_ERR_PACK;
            }
            ++hash_count;
            continue;
        }

        /* Stock Ace 5 CAMERA_ICP.mbn contains zero-sized PT_NULL markers (PH[10,13,15,19]). */
        if (p_filesz == 0u && p_memsz == 0u
            && (p_type == 0u || p_type == 1u)
            && (p_flags & GICP_PF_QCOM_RELOCATABLE) != 0u) {
            continue;
        }

        if (p_type != 1u
            || (p_flags & GICP_PF_QCOM_RELOCATABLE) == 0u
            || p_filesz > p_memsz
            || (p_align != 0u && (p_align & (p_align - 1u)) != 0u)) {
            return GICP_ERR_PACK;
        }

        if (nonempty_loads >= plan->seg_count || p_paddr < plan->elf_min_pa) {
            return GICP_ERR_PACK;
        }

        {
            const uint8_t *sr;
            struct gicp_segment *seg;
            uint32_t dest_off;
            uint32_t dest_end;

            sr = p + seg_table_off + nonempty_loads * GICP_PACK_SEG_RECORD_BYTES;
            seg = &plan->segments[nonempty_loads];
            seg->phdr_index  = gicp_rd32(sr);
            seg->dest_offset = gicp_rd32(sr + 4);
            seg->mem_bytes   = gicp_rd32(sr + 8);
            seg->file_bytes  = gicp_rd32(sr + 12);
            seg->data_offset = gicp_rd32(sr + 16);
            seg->elf_paddr   = gicp_rd32(sr + 20);
            seg->elf_flags   = gicp_rd32(sr + 24);
            seg->reserved    = gicp_rd32(sr + 28);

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
                return GICP_ERR_PACK;
            }

            dest_end = dest_off + p_memsz;

            /* Ordered overlap rule matching Qualcomm qcom_mdt_load:
             * - File-backed segments never overlap each other.
             * - Later BSS-only segments never clobber earlier file-backed or BSS segments.
             * - Later file-backed segments may lie strictly inside an earlier BSS-only
             *   container (e.g. CAMERA_ICP.mbn TCM PH[17]/PH[18] inside PH[12]). */
            for (k = 0u; k < nonempty_loads; ++k) {
                const struct gicp_segment *prev;
                uint32_t prev_off;
                uint32_t prev_end;

                prev = &plan->segments[k];
                prev_off = prev->dest_offset;
                prev_end = prev_off + prev->mem_bytes;
                if (!gicp_ranges_overlap((uint64_t)dest_off, (uint64_t)p_memsz,
                                         (uint64_t)prev_off, (uint64_t)prev->mem_bytes)) {
                    continue;
                }
                if (p_filesz > 0u && prev->file_bytes == 0u
                    && prev_off <= dest_off && dest_end <= prev_end) {
                    ++plan->bss_overlay_count;
                    continue;
                }
                return GICP_ERR_PACK;
            }

            if (dest_end > max_end) {
                max_end = dest_end;
            }

            if (p_filesz > 0u) {
                uint32_t next_cur;

                if (seg->data_offset != cursor
                    || !gicp_range_valid(bytes, seg->data_offset, p_filesz)) {
                    return GICP_ERR_PACK;
                }
                next_cur = gicp_align_up_u32(cursor + p_filesz, GICP_PAGE_BYTES);
                if ((size_t)next_cur > bytes
                    || !gicp_is_all_zero(p + cursor + p_filesz,
                                         (size_t)(next_cur - cursor - p_filesz))) {
                    return GICP_ERR_PACK;
                }
                cursor = next_cur;
            } else if (seg->data_offset != 0u) {
                return GICP_ERR_PACK;
            }
        }
        ++nonempty_loads;
    }

    if (hash_count != 1u
        || nonempty_loads != plan->seg_count
        || (size_t)cursor != bytes
        || max_end != plan->raw_span_bytes
        || gicp_align_up_u32(max_end, GICP_PAGE_BYTES) != plan->load_bytes
        || plan->load_bytes == 0u
        || plan->load_bytes > plan->carveout_bytes
        || plan->elf_entry < plan->elf_min_pa
        || (plan->elf_entry - plan->elf_min_pa) >= max_end) {
        return GICP_ERR_PACK;
    }

    plan->pack = p;
    plan->pack_bytes = total_bytes;
    return GICP_OK;
}

/* ==========================================================================
 * 7. SCM64 PAS 33 Cold-Boot & Rollback Engine
 * ========================================================================== */

static inline int gicp_scm_delay_ms_adapter(void *cookie, unsigned ms)
{
    const struct gicp_ops *ops;

    ops = (const struct gicp_ops *)cookie;
    if (!ops || !ops->delay_us) {
        return -1;
    }
    return ops->delay_us(ops->cookie, (uint32_t)ms * UINT32_C(1000));
}

static inline int gicp_scm_call_adapter(void *cookie, struct ggs_regs *regs)
{
    const struct gicp_ops *ops;

    ops = (const struct gicp_ops *)cookie;
    if (!ops || !ops->scm_call) {
        return -1;
    }
    return ops->scm_call(ops->cookie, regs);
}

static inline int gicp_scm_exchange(const struct gicp_ops *ops, struct gicp_state *st,
                                    uint32_t fn, uint32_t info,
                                    uint64_t a0, uint64_t a1, uint64_t a2)
{
    struct ggs_ops transport;
    struct ggs_regs frame;
    int rc;

    gicp_memzero(&transport, sizeof(transport));
    transport.cookie   = (void *)(uintptr_t)ops;
    transport.call     = gicp_scm_call_adapter;
    transport.delay_ms = gicp_scm_delay_ms_adapter;

    gicp_memzero(&frame, sizeof(frame));
    frame.x[0] = (uint64_t)fn;
    frame.x[1] = (uint64_t)info;
    frame.x[2] = a0;
    frame.x[3] = a1;
    frame.x[4] = a2;

    rc = ggs_exchange_frame(&transport, &st->scm, &frame);
    st->last_secure_result = st->scm.last_output.x[1];
    if (rc != GGS_OK) {
        st->backend_rc = (int32_t)rc;
        return GICP_ERR_SCM_TRANSPORT;
    }
    return GICP_OK;
}

static inline int gicp_ops_valid(const struct gicp_ops *ops)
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

static inline int gicp_pas_shutdown(const struct gicp_ops *ops, struct gicp_state *st)
{
    int shutdown_rc;
    int final_rc;

    if (!ops || !st || !ops->scm_call || !ops->delay_us || !ops->mdt_free) {
        return GICP_ERR_ARG;
    }
    final_rc = GICP_OK;

    if (st->mem_setup_done || st->auth_attempted || st->icp_running) {
        st->rollback_attempted = 1u;
        if (st->scm.quarantined) {
            st->quarantined = 1u;
            st->rollback_ok = 0u;
            final_rc = GICP_ERR_QUARANTINED;
        } else {
            shutdown_rc = gicp_scm_exchange(ops, st,
                                            GICP_SMC_PAS_BASE | GICP_PAS_CMD_SHUTDOWN,
                                            GICP_SCM_INFO_ONE_VAL,
                                            (uint64_t)GICP_PAS_ID, 0u, 0u);
            if (shutdown_rc != GICP_OK || st->last_secure_result != 0u) {
                st->quarantined = 1u;
                st->rollback_ok = 0u;
                final_rc = (shutdown_rc != GICP_OK) ? shutdown_rc : GICP_ERR_SCM_SECURE;
            } else {
                st->rollback_ok = 1u;
                st->mem_setup_done = 0u;
                st->auth_attempted = 0u;
                st->icp_running = 0u;
                st->hfi_ready = 0u;
                st->hfi_sys_init_ack = 0u;
                st->hfi_ubwc_sent = 0u;
                st->hfi_ping_ack = 0u;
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

    st->phase = (final_rc == GICP_OK) ? GICP_PHASE_SHUTDOWN : GICP_PHASE_FAILED;
    return final_rc;
}

static inline int gicp_pas_probe(const struct gicp_ops *ops, struct gicp_state *st)
{
    static const uint32_t k_pil_cmds[5] = {
        GICP_PAS_CMD_INIT_IMAGE,
        GICP_PAS_CMD_MEM_SETUP,
        GICP_PAS_CMD_AUTH_AND_RESET,
        GICP_PAS_CMD_SHUTDOWN,
        GICP_PAS_CMD_IS_SUPPORTED
    };
    uint32_t i;
    int rc;

    if (!gicp_ops_valid(ops) || !st) {
        return GICP_ERR_ARG;
    }
    if (st->quarantined || st->scm.quarantined) {
        return GICP_ERR_QUARANTINED;
    }
    if (ops->authorize(ops->cookie, 0u) != 1) {
        return GICP_ERR_PREREQ;
    }
    if (st->pas_probed && st->pas_supported) {
        return GICP_OK;
    }

    rc = gicp_scm_exchange(ops, st, GICP_SMC_INFO_AVAIL_FAST,
                           GICP_SCM_INFO_ONE_VAL, UINT64_C(0x02000601), 0u, 0u);
    if (rc != GICP_OK) {
        return rc;
    }
    if (st->last_secure_result != 1u) {
        return GICP_ERR_SCM_UNSUPPORTED;
    }

    for (i = 0u; i < 5u; ++i) {
        rc = gicp_scm_exchange(ops, st, GICP_SMC_INFO_AVAIL_STD,
                               GICP_SCM_INFO_ONE_VAL,
                               (uint64_t)(UINT32_C(0x02000200) | k_pil_cmds[i]), 0u, 0u);
        if (rc != GICP_OK) {
            return rc;
        }
        if (st->last_secure_result == 0u) {
            return GICP_ERR_SCM_UNSUPPORTED;
        }
    }

    rc = gicp_scm_exchange(ops, st, GICP_SMC_PAS_BASE | GICP_PAS_CMD_IS_SUPPORTED,
                           GICP_SCM_INFO_ONE_VAL, (uint64_t)GICP_PAS_ID, 0u, 0u);
    if (rc != GICP_OK) {
        return rc;
    }
    if (st->last_secure_result != 1u) {
        return GICP_ERR_SCM_UNSUPPORTED;
    }

    st->pas_probed = 1u;
    st->pas_supported = 1u;
    st->phase = GICP_PHASE_PAS_PROBED;
    return GICP_OK;
}

/* Load PT_LOAD segments in strict increasing ELF PHDR order using <=2 MiB WC chunks
 * so BSS container PH[12] is zeroed before TCM images PH[17]/PH[18] are written. */
static inline int gicp_load_segments_chunked(const struct gicp_ops *ops,
                                             const struct gicp_pack_plan *plan,
                                             struct gicp_state *st)
{
    uint32_t i;
    int rc;

    for (i = 0u; i < plan->seg_count; ++i) {
        const struct gicp_segment *seg;
        uint64_t base_pa;
        uint32_t off;
        uint32_t chunk;
        uint32_t bss_len;

        seg = &plan->segments[i];
        base_pa = plan->carveout_phys + (uint64_t)seg->dest_offset;

        off = 0u;
        while (off < seg->file_bytes) {
            chunk = seg->file_bytes - off;
            if (chunk > GICP_MAX_COPY_CHUNK_BYTES) {
                chunk = GICP_MAX_COPY_CHUNK_BYTES;
            }
            rc = ops->wc_write_chunk(ops->cookie, base_pa + (uint64_t)off,
                                     plan->pack + seg->data_offset + off, (size_t)chunk);
            if (rc != 0) {
                st->backend_rc = (int32_t)rc;
                return GICP_ERR_WC_COPY;
            }
            rc = ops->cache_clean(ops->cookie, base_pa + (uint64_t)off, NULL, (size_t)chunk);
            if (rc != 0) {
                st->backend_rc = (int32_t)rc;
                return GICP_ERR_CACHE_CLEAN;
            }
            st->copied_bytes += (uint64_t)chunk;
            ++st->copy_chunks;
            ++st->cache_clean_calls;
            if (chunk > st->max_chunk_bytes) {
                st->max_chunk_bytes = chunk;
            }
            off += chunk;
        }

        bss_len = seg->mem_bytes - seg->file_bytes;
        off = 0u;
        while (off < bss_len) {
            chunk = bss_len - off;
            if (chunk > GICP_MAX_COPY_CHUNK_BYTES) {
                chunk = GICP_MAX_COPY_CHUNK_BYTES;
            }
            rc = ops->wc_write_chunk(ops->cookie,
                                     base_pa + (uint64_t)seg->file_bytes + (uint64_t)off,
                                     NULL, (size_t)chunk);
            if (rc != 0) {
                st->backend_rc = (int32_t)rc;
                return GICP_ERR_WC_COPY;
            }
            rc = ops->cache_clean(ops->cookie,
                                  base_pa + (uint64_t)seg->file_bytes + (uint64_t)off,
                                  NULL, (size_t)chunk);
            if (rc != 0) {
                st->backend_rc = (int32_t)rc;
                return GICP_ERR_CACHE_CLEAN;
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

    return GICP_OK;
}

static inline int gicp_pas_boot(const struct gicp_ops *ops,
                                struct gicp_state *st,
                                const void *pack_data, size_t pack_bytes,
                                const uint8_t expected_pack_sha256[32],
                                const struct gicp_mem_policy *policy)
{
    struct gicp_pack_plan plan;
    uint64_t mdt_pa;
    uint64_t mdt_aligned;
    int rc;

    if (!st) {
        return GICP_ERR_ARG;
    }
    if (!gicp_ops_valid(ops)) {
        st->result = GICP_ERR_ARG;
        return GICP_ERR_ARG;
    }
    if (st->quarantined || st->scm.quarantined) {
        st->result = GICP_ERR_QUARANTINED;
        return GICP_ERR_QUARANTINED;
    }
    if (st->icp_running) {
        st->result = GICP_ERR_STATE;
        return GICP_ERR_STATE;
    }

    rc = gicp_validate_board_table();
    if (rc != GICP_OK) {
        st->phase = GICP_PHASE_FAILED;
        st->result = (uint32_t)rc;
        return rc;
    }

    rc = gicp_validate_pack(pack_data, pack_bytes, expected_pack_sha256,
                            policy, &plan, &st->overlap_region_idx);
    if (rc != GICP_OK) {
        st->phase = GICP_PHASE_FAILED;
        st->result = (uint32_t)rc;
        return rc;
    }
    st->bss_overlay_segs = plan.bss_overlay_count;
    st->phase = GICP_PHASE_VALIDATED;

    rc = gicp_pas_probe(ops, st);
    if (rc != GICP_OK) {
        st->phase = GICP_PHASE_FAILED;
        st->result = (uint32_t)rc;
        return rc;
    }

    mdt_pa = 0u;
    rc = ops->mdt_alloc(ops->cookie, plan.pack + plan.mdt_offset,
                        (size_t)plan.mdt_bytes, &mdt_pa);
    if (rc != 0) {
        st->backend_rc = (int32_t)rc;
        st->phase = GICP_PHASE_FAILED;
        st->result = GICP_ERR_METADATA;
        return GICP_ERR_METADATA;
    }
    st->mdt_allocated = 1u;
    st->mdt_pa = mdt_pa;
    mdt_aligned = gicp_align_up_u64((uint64_t)plan.mdt_bytes, (uint64_t)GICP_PAGE_BYTES);
    if (mdt_pa == 0u
        || (mdt_pa & (uint64_t)(GICP_PAGE_BYTES - 1u)) != 0u
        || mdt_pa >= GICP_MAX_DMA_PA_LIMIT
        || gicp_check_phys_disjoint(mdt_pa, mdt_aligned, 0, 1, policy,
                                    &st->overlap_region_idx) != GICP_OK) {
        (void)gicp_pas_shutdown(ops, st);
        st->phase = GICP_PHASE_FAILED;
        st->result = GICP_ERR_METADATA;
        return GICP_ERR_METADATA;
    }

    rc = ops->cache_clean(ops->cookie, mdt_pa, NULL, (size_t)plan.mdt_bytes);
    if (rc != 0) {
        st->backend_rc = (int32_t)rc;
        (void)gicp_pas_shutdown(ops, st);
        st->phase = GICP_PHASE_FAILED;
        st->result = GICP_ERR_CACHE_CLEAN;
        return GICP_ERR_CACHE_CLEAN;
    }
    ++st->cache_clean_calls;
    st->phase = GICP_PHASE_MDT_LOADED;

    if (ops->prepare_hw) {
        rc = ops->prepare_hw(ops->cookie);
        if (rc != 0) {
            st->backend_rc = (int32_t)rc;
            (void)gicp_pas_shutdown(ops, st);
            st->phase = GICP_PHASE_FAILED;
            st->result = GICP_ERR_PREREQ;
            return GICP_ERR_PREREQ;
        }
        st->hw_prepared = 1u;
    }

    if (ops->authorize(ops->cookie, GICP_PAS_CMD_INIT_IMAGE) != 1) {
        (void)gicp_pas_shutdown(ops, st);
        st->phase = GICP_PHASE_FAILED;
        st->result = GICP_ERR_PREREQ;
        return GICP_ERR_PREREQ;
    }

    rc = gicp_scm_exchange(ops, st,
                           GICP_SMC_PAS_BASE | GICP_PAS_CMD_INIT_IMAGE,
                           GICP_SCM_INFO_INIT_IMAGE,
                           (uint64_t)GICP_PAS_ID, mdt_pa, 0u);
    if (rc != GICP_OK || st->last_secure_result != 0u) {
        st->fail_scm_x[0] = st->scm.last_output.x[0];
        st->fail_scm_x[1] = st->scm.last_output.x[1];
        rc = (rc != GICP_OK) ? rc : GICP_ERR_SCM_SECURE;
        (void)gicp_pas_shutdown(ops, st);
        st->phase = GICP_PHASE_FAILED;
        st->result = (uint32_t)rc;
        return rc;
    }

    rc = gicp_scm_exchange(ops, st,
                           GICP_SMC_PAS_BASE | GICP_PAS_CMD_MEM_SETUP,
                           GICP_SCM_INFO_MEM_SETUP,
                           (uint64_t)GICP_PAS_ID,
                           plan.carveout_phys,
                           (uint64_t)plan.load_bytes);
    if (rc != GICP_OK || st->last_secure_result != 0u) {
        st->fail_scm_x[0] = st->scm.last_output.x[0];
        st->fail_scm_x[1] = st->scm.last_output.x[1];
        rc = (rc != GICP_OK) ? rc : GICP_ERR_SCM_SECURE;
        (void)gicp_pas_shutdown(ops, st);
        st->phase = GICP_PHASE_FAILED;
        st->result = (uint32_t)rc;
        return rc;
    }
    st->mem_setup_done = 1u;
    st->phase = GICP_PHASE_MEM_SETUP;

    rc = gicp_load_segments_chunked(ops, &plan, st);
    if (rc != GICP_OK) {
        (void)gicp_pas_shutdown(ops, st);
        st->phase = GICP_PHASE_FAILED;
        st->result = (uint32_t)rc;
        return rc;
    }
    st->phase = GICP_PHASE_SEG_LOADED;

    st->auth_attempted = 1u;
    rc = gicp_scm_exchange(ops, st,
                           GICP_SMC_PAS_BASE | GICP_PAS_CMD_AUTH_AND_RESET,
                           GICP_SCM_INFO_ONE_VAL,
                           (uint64_t)GICP_PAS_ID, 0u, 0u);
    if (rc != GICP_OK || st->last_secure_result != 0u) {
        st->fail_scm_x[0] = st->scm.last_output.x[0];
        st->fail_scm_x[1] = st->scm.last_output.x[1];
        rc = (rc != GICP_OK) ? rc : GICP_ERR_SCM_SECURE;
        (void)gicp_pas_shutdown(ops, st);
        st->phase = GICP_PHASE_FAILED;
        st->result = (uint32_t)rc;
        return rc;
    }

    st->icp_running = 1u;
    st->phase = GICP_PHASE_AUTH_RESET;
    st->result = GICP_OK;
    return GICP_OK;
}

/* ==========================================================================
 * 8. Titan 880 Camera ICP v2.1 HFI Queue Table & Host/FW Handshake Engine
 * ========================================================================== */

static inline uint32_t gicp_hfi_q_bytes(const struct gicp_hfi_ring *ring, uint32_t qid)
{
    if (qid == GICP_HFI_QID_CMD) {
        return ring->cmd_q_bytes;
    }
    if (qid == GICP_HFI_QID_MSG) {
        return ring->msg_q_bytes;
    }
    return ring->dbg_q_bytes;
}

static inline uint8_t *gicp_hfi_q_va(const struct gicp_hfi_ring *ring, uint32_t qid)
{
    if (qid == GICP_HFI_QID_CMD) {
        return ring->cmd_q_va;
    }
    if (qid == GICP_HFI_QID_MSG) {
        return ring->msg_q_va;
    }
    return ring->dbg_q_va;
}

static inline uint64_t gicp_hfi_q_phys(const struct gicp_hfi_ring *ring, uint32_t qid)
{
    if (qid == GICP_HFI_QID_CMD) {
        return ring->cmd_q_phys;
    }
    if (qid == GICP_HFI_QID_MSG) {
        return ring->msg_q_phys;
    }
    return ring->dbg_q_phys;
}

/* Populate wire-exact 3,848-byte `struct gicp_hfi_qtbl` inside 4 KiB QTBL page. */
static inline int gicp_hfi_init_queues(const struct gicp_ops *ops,
                                       const struct gicp_mem_policy *policy,
                                       struct gicp_hfi_ring *ring,
                                       struct gicp_state *st)
{
    struct gicp_hfi_qtbl *qtbl;
    uint32_t mode_flags;
    int rc;

    if (!gicp_ops_valid(ops) || !ring || !st) {
        return GICP_ERR_ARG;
    }
    if (!ring->qtbl_va || !ring->cmd_q_va || !ring->msg_q_va || !ring->dbg_q_va
        || ring->qtbl_iova == 0u || ring->cmd_q_iova == 0u
        || ring->msg_q_iova == 0u || ring->dbg_q_iova == 0u
        || (ring->qtbl_iova & (GICP_PAGE_BYTES - 1u)) != 0u
        || (ring->cmd_q_iova & 3u) != 0u
        || (ring->msg_q_iova & 3u) != 0u
        || (ring->dbg_q_iova & 3u) != 0u
        || ring->cmd_q_bytes < GICP_HFI_MIN_Q_BYTES || ring->cmd_q_bytes > GICP_HFI_MAX_Q_BYTES
        || ring->msg_q_bytes < GICP_HFI_MIN_Q_BYTES || ring->msg_q_bytes > GICP_HFI_MAX_Q_BYTES
        || ring->dbg_q_bytes < GICP_HFI_MIN_Q_BYTES || ring->dbg_q_bytes > GICP_HFI_MAX_Q_BYTES
        || (ring->cmd_q_bytes & (GICP_PAGE_BYTES - 1u)) != 0u
        || (ring->msg_q_bytes & (GICP_PAGE_BYTES - 1u)) != 0u
        || (ring->dbg_q_bytes & (GICP_PAGE_BYTES - 1u)) != 0u) {
        return GICP_ERR_HFI_QUEUE;
    }

    if (ring->qtbl_phys != 0u) {
        rc = gicp_check_phys_disjoint(ring->qtbl_phys, (uint64_t)GICP_HFI_QTBL_PAGE_BYTES,
                                      0, 1, policy, &st->overlap_region_idx);
        if (rc != GICP_OK) {
            return rc;
        }
    }
    if (ring->cmd_q_phys != 0u) {
        rc = gicp_check_phys_disjoint(ring->cmd_q_phys, (uint64_t)ring->cmd_q_bytes,
                                      0, 1, policy, &st->overlap_region_idx);
        if (rc != GICP_OK) {
            return rc;
        }
    }
    if (ring->msg_q_phys != 0u) {
        rc = gicp_check_phys_disjoint(ring->msg_q_phys, (uint64_t)ring->msg_q_bytes,
                                      0, 1, policy, &st->overlap_region_idx);
        if (rc != GICP_OK) {
            return rc;
        }
    }
    if (ring->sfr_va && ring->sfr_phys != 0u) {
        rc = gicp_check_phys_disjoint(ring->sfr_phys, (uint64_t)GICP_HFI_SFR_BYTES,
                                      0, 1, policy, &st->overlap_region_idx);
        if (rc != GICP_OK) {
            return rc;
        }
    }

    gicp_memzero(ring->qtbl_va, (size_t)GICP_HFI_QTBL_PAGE_BYTES);
    gicp_memzero(ring->cmd_q_va, (size_t)ring->cmd_q_bytes);
    gicp_memzero(ring->msg_q_va, (size_t)ring->msg_q_bytes);
    gicp_memzero(ring->dbg_q_va, (size_t)ring->dbg_q_bytes);

    qtbl = (struct gicp_hfi_qtbl *)(void *)ring->qtbl_va;
    qtbl->q_tbl_hdr.qtbl_version      = GICP_HFI_QTBL_VERSION;
    qtbl->q_tbl_hdr.qtbl_size         = (uint32_t)sizeof(struct gicp_hfi_qtbl);
    qtbl->q_tbl_hdr.qtbl_qhdr0_offset = (uint32_t)offsetof(struct gicp_hfi_qtbl, q_hdr);
    qtbl->q_tbl_hdr.qtbl_qhdr_size    = (uint32_t)sizeof(struct gicp_hfi_q_hdr);
    qtbl->q_tbl_hdr.qtbl_num_q        = GICP_HFI_NUM_ACTIVE_QUEUES;
    qtbl->q_tbl_hdr.qtbl_num_active_q = GICP_HFI_NUM_ACTIVE_QUEUES;

    mode_flags = (ring->event_mode == 1u) ? (GICP_HFI_TX_MODE2 | GICP_HFI_RX_MODE2) : 0u;

    /* Q_CMD (0): Host -> ICP */
    qtbl->q_hdr[GICP_HFI_QID_CMD].qhdr_status     = GICP_HFI_QHDR_ACTIVE;
    qtbl->q_hdr[GICP_HFI_QID_CMD].qhdr_start_addr = ring->cmd_q_iova;
    qtbl->q_hdr[GICP_HFI_QID_CMD].qhdr_type       = GICP_HFI_QID_CMD | mode_flags;
    qtbl->q_hdr[GICP_HFI_QID_CMD].qhdr_q_size     = ring->cmd_q_bytes >> 2u;
    qtbl->q_hdr[GICP_HFI_QID_CMD].qhdr_pkt_size   = 0u;
    qtbl->q_hdr[GICP_HFI_QID_CMD].qhdr_rx_wm      = 1u;
    qtbl->q_hdr[GICP_HFI_QID_CMD].qhdr_tx_wm      = 1u;
    qtbl->q_hdr[GICP_HFI_QID_CMD].qhdr_rx_req     = (ring->event_mode == 1u) ? 0u : 1u;
    qtbl->q_hdr[GICP_HFI_QID_CMD].qhdr_tx_req     = (ring->event_mode == 1u) ? 1u : 0u;

    /* Q_MSG (1): ICP -> Host */
    qtbl->q_hdr[GICP_HFI_QID_MSG].qhdr_status     = GICP_HFI_QHDR_ACTIVE;
    qtbl->q_hdr[GICP_HFI_QID_MSG].qhdr_start_addr = ring->msg_q_iova;
    qtbl->q_hdr[GICP_HFI_QID_MSG].qhdr_type       = GICP_HFI_QID_MSG | mode_flags;
    qtbl->q_hdr[GICP_HFI_QID_MSG].qhdr_q_size     = ring->msg_q_bytes >> 2u;
    qtbl->q_hdr[GICP_HFI_QID_MSG].qhdr_pkt_size   = 0u;
    qtbl->q_hdr[GICP_HFI_QID_MSG].qhdr_rx_wm      = 1u;
    qtbl->q_hdr[GICP_HFI_QID_MSG].qhdr_tx_wm      = 1u;
    qtbl->q_hdr[GICP_HFI_QID_MSG].qhdr_rx_req     = 1u;
    qtbl->q_hdr[GICP_HFI_QID_MSG].qhdr_tx_req     = 0u;

    /* Q_DBG (2): ICP -> Host debug */
    qtbl->q_hdr[GICP_HFI_QID_DBG].qhdr_status     = GICP_HFI_QHDR_ACTIVE;
    qtbl->q_hdr[GICP_HFI_QID_DBG].qhdr_start_addr = ring->dbg_q_iova;
    qtbl->q_hdr[GICP_HFI_QID_DBG].qhdr_type       = GICP_HFI_QID_DBG | mode_flags;
    qtbl->q_hdr[GICP_HFI_QID_DBG].qhdr_q_size     = ring->dbg_q_bytes >> 2u;
    qtbl->q_hdr[GICP_HFI_QID_DBG].qhdr_pkt_size   = 0u;
    qtbl->q_hdr[GICP_HFI_QID_DBG].qhdr_rx_wm      = 1u;
    qtbl->q_hdr[GICP_HFI_QID_DBG].qhdr_tx_wm      = GICP_HFI_DBG_TX_WM;
    qtbl->q_hdr[GICP_HFI_QID_DBG].qhdr_rx_req     = 0u;
    qtbl->q_hdr[GICP_HFI_QID_DBG].qhdr_tx_req     = 0u;

    if (ring->sfr_va) {
        gicp_memzero(ring->sfr_va, (size_t)GICP_HFI_SFR_BYTES);
        gicp_wr32(ring->sfr_va, GICP_HFI_SFR_BYTES - 4u);
        rc = ops->cache_clean(ops->cookie, ring->sfr_phys, ring->sfr_va,
                              (size_t)GICP_HFI_SFR_BYTES);
        if (rc != 0) {
            st->backend_rc = (int32_t)rc;
            return GICP_ERR_CACHE_CLEAN;
        }
        ++st->cache_clean_calls;
    }

    rc = ops->cache_clean(ops->cookie, ring->qtbl_phys, ring->qtbl_va,
                          (size_t)GICP_HFI_QTBL_PAGE_BYTES);
    if (rc != 0) {
        st->backend_rc = (int32_t)rc;
        return GICP_ERR_CACHE_CLEAN;
    }
    ++st->cache_clean_calls;

    ring->initialized = 1u;
    return GICP_OK;
}

/* Program ICP v2.1 CSR GP mailbox registers (`cam_hfi_init` in hfi.c), unmask
 * `ICP2HOSTINT | WDT_BITE_WS0`, assert `HOST_ICP_INIT_REQUEST=1`, and poll
 * `ICP_HOST_INIT_RESPONSE` for `SUCCESS` (`1`) vs `FAILED` (`2`). */
static inline int gicp_hfi_boot_handshake(const struct gicp_ops *ops,
                                          const struct gicp_hfi_ring *ring,
                                          struct gicp_state *st,
                                          uint32_t max_polls)
{
    uint32_t i;
    uint32_t resp;

    if (!gicp_ops_valid(ops) || !ring || !ring->initialized || !st) {
        return GICP_ERR_ARG;
    }
    if (!st->icp_running) {
        return GICP_ERR_STATE;
    }
    if (max_polls == 0u) {
        max_polls = GICP_DEFAULT_INIT_POLLS;
    }

    ops->mmio_write32(ops->cookie, GICP_REG_QTBL_PTR, ring->qtbl_iova);
    ops->mmio_write32(ops->cookie, GICP_REG_SFR_PTR, ring->sfr_iova);
    ops->mmio_write32(ops->cookie, GICP_REG_SHARED_MEM_PTR, ring->shmem_iova);
    ops->mmio_write32(ops->cookie, GICP_REG_SHARED_MEM_SIZE, ring->shmem_bytes);
    ops->mmio_write32(ops->cookie, GICP_REG_SEC_HEAP_PTR, ring->sec_heap_iova);
    ops->mmio_write32(ops->cookie, GICP_REG_SEC_HEAP_SIZE, ring->sec_heap_bytes);
    ops->mmio_write32(ops->cookie, GICP_REG_IO_REGION_IOVA, ring->io_region_iova);
    ops->mmio_write32(ops->cookie, GICP_REG_IO_REGION_SIZE, ring->io_region_bytes);
    ops->mmio_write32(ops->cookie, GICP_REG_FWUNCACHED_IOVA, ring->fw_uncached_iova);
    ops->mmio_write32(ops->cookie, GICP_REG_FWUNCACHED_SIZE, ring->fw_uncached_bytes);
    ops->mmio_write32(ops->cookie, GICP_REG_DEV_REGION_IOVA, ring->dev_region_iova);
    ops->mmio_write32(ops->cookie, GICP_REG_DEV_REGION_SIZE, ring->dev_region_bytes);

    /* Trigger firmware HFI init handshake first (matches Ace 5 hfi.c cam_hfi_init). */
    ops->mmio_write32(ops->cookie, GICP_REG_HOST_ICP_INIT_REQ, GICP_INIT_REQ_SET);

    resp = GICP_INIT_RESP_RESET;
    for (i = 0u; i < max_polls; ++i) {
        resp = ops->mmio_read32(ops->cookie, GICP_REG_ICP_HOST_INIT_RESP);
        st->init_resp = resp;
        if (resp == GICP_INIT_RESP_FAILED) {
            return GICP_ERR_HFI_INIT_FAIL;
        }
        if (resp == GICP_INIT_RESP_SUCCESS) {
            break;
        }
        if (ops->delay_us(ops->cookie, GICP_POLL_DELAY_US) != 0) {
            return GICP_ERR_HFI_INIT_TMO;
        }
    }
    if (resp != GICP_INIT_RESP_SUCCESS) {
        return GICP_ERR_HFI_INIT_TMO;
    }

    st->fw_version = ops->mmio_read32(ops->cookie, GICP_REG_FW_VERSION);
    /* Enable ICP->Host and Watchdog Bite interrupts after init response (cam_icp_v2_irq_enable). */
    ops->mmio_write32(ops->cookie, GICP_REG_OB_IRQ_MASK,
                      GICP_IRQ_WDT_BITE_WS0 | GICP_IRQ_ICP2HOSTINT);
    st->hfi_ready = 1u;
    st->phase = GICP_PHASE_HFI_BOOTED;
    return GICP_OK;
}

/* Write one 32-bit-aligned command packet to Q_CMD (word-indexed with wrap-around)
 * and ring ICP v2.1 `HOST2ICPINT` (`0x300 = 1`). */
static inline int gicp_hfi_write_cmd(const struct gicp_ops *ops,
                                     struct gicp_hfi_ring *ring,
                                     const uint8_t *cmd_pkt, uint32_t pkt_bytes,
                                     struct gicp_state *st)
{
    struct gicp_hfi_qtbl *qtbl;
    struct gicp_hfi_q_hdr *q;
    uint8_t *qbase;
    uint32_t q_bytes;
    uint32_t q_words;
    uint32_t pkt_words;
    uint32_t rd_idx;
    uint32_t wr_idx;
    uint32_t empty_words;
    uint32_t new_wr_idx;
    uint32_t first_bytes;
    int rc;

    if (!ops || !ring || !ring->initialized || !cmd_pkt || !st
        || pkt_bytes < 8u
        || (pkt_bytes & 3u) != 0u
        || (pkt_bytes >> 2u) > GICP_HFI_MAX_MSG_WORDS) {
        return GICP_ERR_HFI_QUEUE;
    }

    qtbl = (struct gicp_hfi_qtbl *)(void *)ring->qtbl_va;
    q = &qtbl->q_hdr[GICP_HFI_QID_CMD];
    qbase = gicp_hfi_q_va(ring, GICP_HFI_QID_CMD);
    q_bytes = gicp_hfi_q_bytes(ring, GICP_HFI_QID_CMD);
    q_words = q->qhdr_q_size;
    pkt_words = pkt_bytes >> 2u;

    if (q_words != (q_bytes >> 2u)) {
        return GICP_ERR_HFI_QUEUE;
    }
    rd_idx = gicp_dma_load32(&q->qhdr_read_idx);
    wr_idx = gicp_dma_load32(&q->qhdr_write_idx);
    if (rd_idx >= q_words || wr_idx >= q_words) {
        return GICP_ERR_HFI_QUEUE;
    }

    empty_words = (wr_idx >= rd_idx) ? (q_words - (wr_idx - rd_idx)) : (rd_idx - wr_idx);
    if (empty_words <= pkt_words) {
        return GICP_ERR_HFI_QUEUE;
    }

    new_wr_idx = wr_idx + pkt_words;
    if (new_wr_idx < q_words) {
        gicp_memcpy(qbase + (wr_idx << 2u), cmd_pkt, (size_t)pkt_bytes);
    } else {
        first_bytes = (q_words - wr_idx) << 2u;
        gicp_memcpy(qbase + (wr_idx << 2u), cmd_pkt, (size_t)first_bytes);
        if (pkt_bytes > first_bytes) {
            gicp_memcpy(qbase, cmd_pkt + first_bytes, (size_t)(pkt_bytes - first_bytes));
        }
        new_wr_idx -= q_words;
    }

    rc = ops->cache_clean(ops->cookie, gicp_hfi_q_phys(ring, GICP_HFI_QID_CMD),
                          qbase, (size_t)q_bytes);
    if (rc != 0) {
        st->backend_rc = (int32_t)rc;
        return GICP_ERR_CACHE_CLEAN;
    }
    ++st->cache_clean_calls;

    gicp_dma_store32(&q->qhdr_write_idx, new_wr_idx);
    rc = ops->cache_clean(ops->cookie, ring->qtbl_phys, ring->qtbl_va,
                          (size_t)GICP_HFI_QTBL_PAGE_BYTES);
    if (rc != 0) {
        st->backend_rc = (int32_t)rc;
        return GICP_ERR_CACHE_CLEAN;
    }
    ++st->cache_clean_calls;

    ops->mmio_write32(ops->cookie, GICP_REG_HOST2ICPINT, GICP_HOST2ICPINT_BIT);
    return GICP_OK;
}

/* Read one variable-size packet from Q_MSG or Q_DBG (word-indexed with wrap-around). */
static inline int gicp_hfi_read_msg(const struct gicp_ops *ops,
                                    struct gicp_hfi_ring *ring,
                                    uint32_t qid,
                                    uint8_t *out_buf, uint32_t out_cap,
                                    uint32_t *out_bytes,
                                    struct gicp_state *st)
{
    struct gicp_hfi_qtbl *qtbl;
    struct gicp_hfi_q_hdr *q;
    uint8_t *qbase;
    uint32_t q_bytes;
    uint32_t q_words;
    uint32_t rd_idx;
    uint32_t wr_idx;
    uint32_t avail_words;
    uint32_t pkt_bytes;
    uint32_t pkt_words;
    uint32_t new_rd_idx;
    uint32_t first_bytes;
    int rc;

    if (!ops || !ring || !ring->initialized || !out_buf || !out_bytes || !st
        || (qid != GICP_HFI_QID_MSG && qid != GICP_HFI_QID_DBG)
        || out_cap < 8u) {
        return GICP_ERR_HFI_QUEUE;
    }
    *out_bytes = 0u;

    qtbl = (struct gicp_hfi_qtbl *)(void *)ring->qtbl_va;
    q = &qtbl->q_hdr[qid];
    qbase = gicp_hfi_q_va(ring, qid);
    q_bytes = gicp_hfi_q_bytes(ring, qid);
    q_words = q->qhdr_q_size;
    if (q_words != (q_bytes >> 2u)) {
        return GICP_ERR_HFI_QUEUE;
    }

    rd_idx = gicp_dma_load32(&q->qhdr_read_idx);
    wr_idx = gicp_dma_load32(&q->qhdr_write_idx);
    if (rd_idx >= q_words || wr_idx >= q_words || rd_idx == wr_idx) {
        return GICP_ERR_HFI_QUEUE;
    }

    avail_words = (wr_idx > rd_idx) ? (wr_idx - rd_idx) : (q_words - (rd_idx - wr_idx));
    pkt_bytes = gicp_rd32(qbase + (rd_idx << 2u));
    if (pkt_bytes < 8u || (pkt_bytes & 3u) != 0u || pkt_bytes > out_cap) {
        return GICP_ERR_HFI_QUEUE;
    }
    pkt_words = pkt_bytes >> 2u;
    if (pkt_words > avail_words || pkt_words > GICP_HFI_MAX_MSG_WORDS) {
        return GICP_ERR_HFI_QUEUE;
    }

    new_rd_idx = rd_idx + pkt_words;
    if (new_rd_idx < q_words) {
        gicp_memcpy(out_buf, qbase + (rd_idx << 2u), (size_t)pkt_bytes);
    } else {
        first_bytes = (q_words - rd_idx) << 2u;
        gicp_memcpy(out_buf, qbase + (rd_idx << 2u), (size_t)first_bytes);
        if (pkt_bytes > first_bytes) {
            gicp_memcpy(out_buf + first_bytes, qbase, (size_t)(pkt_bytes - first_bytes));
        }
        new_rd_idx -= q_words;
    }

    gicp_dma_store32(&q->qhdr_read_idx, new_rd_idx);
    rc = ops->cache_clean(ops->cookie, ring->qtbl_phys, ring->qtbl_va,
                          (size_t)GICP_HFI_QTBL_PAGE_BYTES);
    if (rc != 0) {
        st->backend_rc = (int32_t)rc;
        return GICP_ERR_CACHE_CLEAN;
    }
    ++st->cache_clean_calls;
    *out_bytes = pkt_bytes;
    return GICP_OK;
}

static inline int gicp_hfi_poll_expected_msg(const struct gicp_ops *ops,
                                             struct gicp_hfi_ring *ring,
                                             uint32_t expected_msg_type,
                                             uint8_t *rx_buf, uint32_t rx_cap,
                                             uint32_t *out_rx_bytes,
                                             struct gicp_state *st,
                                             uint32_t max_polls)
{
    uint32_t i;
    int rc;

    if (max_polls == 0u) {
        max_polls = GICP_DEFAULT_MSG_POLLS;
    }

    for (i = 0u; i < max_polls; ++i) {
        uint32_t irq_st;
        uint32_t rx_bytes;

        irq_st = ops->mmio_read32(ops->cookie, GICP_REG_OB_IRQ_STATUS);
        st->last_irq_status = irq_st;
        if (irq_st != 0u) {
            ops->mmio_write32(ops->cookie, GICP_REG_OB_IRQ_CLEAR, irq_st);
            ops->mmio_write32(ops->cookie, GICP_REG_OB_IRQ_CMD, GICP_IRQ_CLEAR_CMD);
        }
        if ((irq_st & GICP_IRQ_WDT_BITE_WS0) != 0u) {
            return GICP_ERR_HFI_WDT_BITE;
        }

        rx_bytes = 0u;
        rc = gicp_hfi_read_msg(ops, ring, GICP_HFI_QID_MSG,
                               rx_buf, rx_cap, &rx_bytes, st);
        if (rc == GICP_OK && rx_bytes >= 8u) {
            uint32_t msg_type;

            msg_type = gicp_rd32(rx_buf + 4);
            st->last_msg_type = msg_type;
            if (msg_type == GICP_HFI_MSG_EVENT_NOTIFY) {
                return GICP_ERR_HFI_CMD_FAIL;
            }
            if (msg_type == expected_msg_type) {
                if (out_rx_bytes) {
                    *out_rx_bytes = rx_bytes;
                }
                return GICP_OK;
            }
        }
        if (ops->delay_us(ops->cookie, GICP_POLL_DELAY_US) != 0) {
            return GICP_ERR_HFI_CMD_FAIL;
        }
    }

    return GICP_ERR_HFI_CMD_FAIL;
}

static inline int gicp_hfi_send_sys_init(const struct gicp_ops *ops,
                                         struct gicp_hfi_ring *ring,
                                         struct gicp_state *st,
                                         uint32_t max_polls)
{
    uint8_t tx[8];
    uint8_t rx[128];
    uint32_t rx_bytes;
    int rc;

    if (!gicp_ops_valid(ops) || !ring || !st || !st->hfi_ready) {
        return GICP_ERR_STATE;
    }

    gicp_wr32(tx + 0, 8u);
    gicp_wr32(tx + 4, GICP_HFI_CMD_SYS_INIT);
    rc = gicp_hfi_write_cmd(ops, ring, tx, 8u, st);
    if (rc != GICP_OK) {
        return rc;
    }

    rx_bytes = 0u;
    rc = gicp_hfi_poll_expected_msg(ops, ring, GICP_HFI_MSG_SYS_INIT_DONE,
                                    rx, (uint32_t)sizeof(rx), &rx_bytes, st, max_polls);
    if (rc != GICP_OK) {
        return rc;
    }
    if (rx_bytes >= 12u && gicp_rd32(rx + 8) != GICP_HFI_ERR_SYS_NONE) {
        return GICP_ERR_HFI_CMD_FAIL;
    }

    st->hfi_sys_init_ack = 1u;
    st->phase = GICP_PHASE_SYS_READY;
    return GICP_OK;
}

/* Send SM8650 Ace 5 UBWC extended config (`HFI_PROP_SYS_UBWC_CONFIG_EX`). */
static inline int gicp_hfi_send_ubwc_cfg_ext(const struct gicp_ops *ops,
                                             struct gicp_hfi_ring *ring,
                                             const struct gicp_ubwc_cfg_ext *cfg_in,
                                             struct gicp_state *st)
{
    uint8_t tx[40];
    struct gicp_ubwc_cfg_ext cfg;
    int rc;

    if (!gicp_ops_valid(ops) || !ring || !st || !st->hfi_sys_init_ack) {
        return GICP_ERR_STATE;
    }
    if (cfg_in) {
        cfg = *cfg_in;
    } else {
        cfg.bps_fetch = GICP_ACE5_UBWC_FETCH_CFG;
        cfg.bps_write = GICP_ACE5_UBWC_WRITE_CFG;
        cfg.ipe_fetch = GICP_ACE5_UBWC_FETCH_CFG;
        cfg.ipe_write = GICP_ACE5_UBWC_WRITE_CFG;
        cfg.ofe_fetch = 0u;
        cfg.ofe_write = 0u;
    }

    /* struct hfi_cmd_prop (16 B: size, pkt_type, num_prop, prop_id) + 24 B ubwc_cfg_ext = 40 B. */
    gicp_wr32(tx + 0, 40u);
    gicp_wr32(tx + 4, GICP_HFI_CMD_SYS_SET_PROPERTY);
    gicp_wr32(tx + 8, 1u);
    gicp_wr32(tx + 12, GICP_HFI_PROP_SYS_UBWC_CFG_EX);
    gicp_wr32(tx + 16, cfg.bps_fetch);
    gicp_wr32(tx + 20, cfg.bps_write);
    gicp_wr32(tx + 24, cfg.ipe_fetch);
    gicp_wr32(tx + 28, cfg.ipe_write);
    gicp_wr32(tx + 32, cfg.ofe_fetch);
    gicp_wr32(tx + 36, cfg.ofe_write);

    rc = gicp_hfi_write_cmd(ops, ring, tx, 40u, st);
    if (rc == GICP_OK) {
        st->hfi_ubwc_sent = 1u;
    }
    return rc;
}

static inline int gicp_hfi_send_ping(const struct gicp_ops *ops,
                                     struct gicp_hfi_ring *ring,
                                     uint64_t cookie,
                                     struct gicp_state *st,
                                     uint32_t max_polls)
{
    uint8_t tx[16];
    uint8_t rx[64];
    uint32_t rx_bytes;
    int rc;

    if (!gicp_ops_valid(ops) || !ring || !st || !st->hfi_sys_init_ack) {
        return GICP_ERR_STATE;
    }

    gicp_wr32(tx + 0, 16u);
    gicp_wr32(tx + 4, GICP_HFI_CMD_SYS_PING);
    gicp_wr64(tx + 8, cookie);
    rc = gicp_hfi_write_cmd(ops, ring, tx, 16u, st);
    if (rc != GICP_OK) {
        return rc;
    }

    rx_bytes = 0u;
    rc = gicp_hfi_poll_expected_msg(ops, ring, GICP_HFI_MSG_SYS_PING_ACK,
                                    rx, (uint32_t)sizeof(rx), &rx_bytes, st, max_polls);
    if (rc != GICP_OK || rx_bytes < 16u) {
        return (rc != GICP_OK) ? rc : GICP_ERR_HFI_CMD_FAIL;
    }
    if (gicp_rd64(rx + 8) != cookie) {
        return GICP_ERR_HFI_CMD_FAIL;
    }

    st->last_ping_cookie = cookie;
    st->hfi_ping_ack = 1u;
    return GICP_OK;
}

static inline int gicp_hfi_send_pc_prep(const struct gicp_ops *ops,
                                        struct gicp_hfi_ring *ring,
                                        struct gicp_state *st,
                                        uint32_t max_polls)
{
    uint8_t tx[8];
    uint8_t rx[64];
    uint32_t rx_bytes;
    int rc;

    if (!gicp_ops_valid(ops) || !ring || !st || !st->hfi_sys_init_ack) {
        return GICP_ERR_STATE;
    }

    gicp_wr32(tx + 0, 8u);
    gicp_wr32(tx + 4, GICP_HFI_CMD_SYS_PC_PREP);
    rc = gicp_hfi_write_cmd(ops, ring, tx, 8u, st);
    if (rc != GICP_OK) {
        return rc;
    }

    rx_bytes = 0u;
    rc = gicp_hfi_poll_expected_msg(ops, ring, GICP_HFI_MSG_SYS_PC_PREP_DONE,
                                    rx, (uint32_t)sizeof(rx), &rx_bytes, st, max_polls);
    if (rc != GICP_OK) {
        return rc;
    }

    st->hfi_pc_ready = 1u;
    st->phase = GICP_PHASE_PC_READY;
    return GICP_OK;
}

/* Complete end-to-end Titan 880 Camera ICP PAS 33 boot + HFI init + SYS_INIT + UBWC
 * with automatic PAS_SHUTDOWN(33) rollback on any post-setup/boot/HFI failure. */
static inline int gicp_cold_boot_and_init(const struct gicp_ops *ops,
                                          struct gicp_state *st,
                                          struct gicp_hfi_ring *ring,
                                          const void *pack_data, size_t pack_bytes,
                                          const uint8_t expected_pack_sha256[32],
                                          const struct gicp_mem_policy *policy,
                                          const struct gicp_ubwc_cfg_ext *ubwc_cfg)
{
    int rc;

    if (!st || !ring) {
        return GICP_ERR_ARG;
    }
    rc = gicp_pas_boot(ops, st, pack_data, pack_bytes, expected_pack_sha256, policy);
    if (rc != GICP_OK) {
        return rc;
    }

    rc = gicp_hfi_init_queues(ops, policy, ring, st);
    if (rc != GICP_OK) {
        (void)gicp_pas_shutdown(ops, st);
        st->phase = GICP_PHASE_FAILED;
        st->result = (uint32_t)rc;
        return rc;
    }

    rc = gicp_hfi_boot_handshake(ops, ring, st, GICP_DEFAULT_INIT_POLLS);
    if (rc != GICP_OK) {
        (void)gicp_pas_shutdown(ops, st);
        st->phase = GICP_PHASE_FAILED;
        st->result = (uint32_t)rc;
        return rc;
    }

    rc = gicp_hfi_send_sys_init(ops, ring, st, GICP_DEFAULT_MSG_POLLS);
    if (rc != GICP_OK) {
        (void)gicp_pas_shutdown(ops, st);
        st->phase = GICP_PHASE_FAILED;
        st->result = (uint32_t)rc;
        return rc;
    }

    rc = gicp_hfi_send_ubwc_cfg_ext(ops, ring, ubwc_cfg, st);
    if (rc != GICP_OK) {
        (void)gicp_pas_shutdown(ops, st);
        st->phase = GICP_PHASE_FAILED;
        st->result = (uint32_t)rc;
        return rc;
    }

    st->result = GICP_OK;
    return GICP_OK;
}

/* ==========================================================================
 * 9. Freestanding Zero-FP Status Formatter (`giulia_camera_icp_format_status`)
 * ========================================================================== */

static inline const char *gicp_phase_name(uint32_t phase)
{
    switch (phase) {
    case GICP_PHASE_IDLE:       return "idle";
    case GICP_PHASE_VALIDATED:  return "validated";
    case GICP_PHASE_PAS_PROBED: return "pas-probed";
    case GICP_PHASE_MDT_LOADED: return "mdt-loaded";
    case GICP_PHASE_MEM_SETUP:  return "mem-setup";
    case GICP_PHASE_SEG_LOADED: return "seg-loaded";
    case GICP_PHASE_AUTH_RESET: return "auth-reset";
    case GICP_PHASE_HFI_BOOTED: return "hfi-booted";
    case GICP_PHASE_SYS_READY:  return "sys-ready";
    case GICP_PHASE_PC_READY:   return "pc-ready";
    case GICP_PHASE_SHUTDOWN:   return "shutdown";
    case GICP_PHASE_FAILED:     return "failed";
    default:                    return "unknown";
    }
}

static inline const char *gicp_result_name(uint32_t rc)
{
    switch (rc) {
    case GICP_OK:                  return "ok";
    case GICP_ERR_ARG:             return "err-arg";
    case GICP_ERR_PACK:            return "err-pack";
    case GICP_ERR_SHA256:          return "err-sha256";
    case GICP_ERR_PIN:             return "err-pin";
    case GICP_ERR_OVERLAP:         return "err-overlap";
    case GICP_ERR_PREREQ:          return "err-prereq";
    case GICP_ERR_METADATA:        return "err-metadata";
    case GICP_ERR_SCM_TRANSPORT:   return "err-scm-tx";
    case GICP_ERR_SCM_UNSUPPORTED: return "err-scm-unsup";
    case GICP_ERR_SCM_SECURE:      return "err-scm-sec";
    case GICP_ERR_WC_COPY:         return "err-wc-copy";
    case GICP_ERR_CACHE_CLEAN:     return "err-cache";
    case GICP_ERR_HFI_QUEUE:       return "err-hfi-q";
    case GICP_ERR_HFI_INIT_FAIL:   return "err-hfi-fail";
    case GICP_ERR_HFI_INIT_TMO:    return "err-hfi-tmo";
    case GICP_ERR_HFI_CMD_FAIL:    return "err-hfi-cmd";
    case GICP_ERR_HFI_WDT_BITE:    return "err-wdt-bite";
    case GICP_ERR_QUARANTINED:     return "quarantined";
    case GICP_ERR_STATE:           return "err-state";
    case GICP_ERR_BOARD_GPIO:      return "err-gpio";
    default:                       return "err-unknown";
    }
}

static inline void gicp_fmt_str(char *buf, size_t cap, size_t *pos, const char *s)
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

static inline void gicp_fmt_u64(char *buf, size_t cap, size_t *pos, uint64_t val)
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

static inline void gicp_fmt_hex32(char *buf, size_t cap, size_t *pos, uint32_t val)
{
    static const char k_hex[16] = {
        '0', '1', '2', '3', '4', '5', '6', '7',
        '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'
    };
    char tmp[8];
    size_t n;

    gicp_fmt_str(buf, cap, pos, "0x");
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

static inline size_t giulia_camera_icp_format_status(const struct gicp_state *st,
                                                     char *buf, size_t cap)
{
    size_t pos;

    if (!buf || cap == 0u) {
        return 0u;
    }
    pos = 0u;
    if (!st) {
        gicp_fmt_str(buf, cap, &pos, "GIULIA CAM ICP: state=null");
        buf[pos] = '\0';
        return pos;
    }

    gicp_fmt_str(buf, cap, &pos, "GIULIA CAM ICP: phase=");
    gicp_fmt_str(buf, cap, &pos, gicp_phase_name(st->phase));
    gicp_fmt_str(buf, cap, &pos, " rc=");
    gicp_fmt_str(buf, cap, &pos, gicp_result_name(st->result));
    gicp_fmt_str(buf, cap, &pos, " pas33=");
    gicp_fmt_u64(buf, cap, &pos, (uint64_t)st->pas_supported);
    gicp_fmt_str(buf, cap, &pos, " fw=");
    gicp_fmt_hex32(buf, cap, &pos, st->fw_version);
    gicp_fmt_str(buf, cap, &pos, " copied=");
    gicp_fmt_u64(buf, cap, &pos, st->copied_bytes);
    gicp_fmt_str(buf, cap, &pos, " zeroed=");
    gicp_fmt_u64(buf, cap, &pos, st->zeroed_bytes);
    gicp_fmt_str(buf, cap, &pos, " chunks=");
    gicp_fmt_u64(buf, cap, &pos, (uint64_t)st->copy_chunks);
    gicp_fmt_str(buf, cap, &pos, " ovl=");
    gicp_fmt_u64(buf, cap, &pos, (uint64_t)st->bss_overlay_segs);
    gicp_fmt_str(buf, cap, &pos, " hfi=");
    gicp_fmt_u64(buf, cap, &pos, (uint64_t)st->hfi_ready);
    gicp_fmt_str(buf, cap, &pos, "/");
    gicp_fmt_u64(buf, cap, &pos, (uint64_t)st->hfi_sys_init_ack);
    gicp_fmt_str(buf, cap, &pos, "/");
    gicp_fmt_u64(buf, cap, &pos, (uint64_t)st->hfi_ping_ack);
    gicp_fmt_str(buf, cap, &pos, "/");
    gicp_fmt_u64(buf, cap, &pos, (uint64_t)st->hfi_pc_ready);
    gicp_fmt_str(buf, cap, &pos, " rb=");
    gicp_fmt_u64(buf, cap, &pos, (uint64_t)st->rollback_attempted);
    gicp_fmt_str(buf, cap, &pos, "/");
    gicp_fmt_u64(buf, cap, &pos, (uint64_t)st->rollback_ok);
    gicp_fmt_str(buf, cap, &pos, " q=");
    gicp_fmt_u64(buf, cap, &pos, (uint64_t)st->quarantined);
    gicp_fmt_str(buf, cap, &pos, " cams=4");
    buf[pos] = '\0';
    return pos;
}

#ifdef __cplusplus
}
#endif

#endif /* GIULIA_CAMERA_ICP_PAS_H */
