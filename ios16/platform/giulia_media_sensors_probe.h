/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SM8650 (OnePlus Ace 5 / giulia / PKG110) strictly read-only, clock- and
 * GDSC-gated hardware probe for:
 *   1. Iris VPU v3.3 (/soc/qcom,vidc@aa00000, videocc@aaf0000, PAS 9,
 *      video_region@9bb00000 / 8 MiB, vpu33_4v.mbn).
 *   2. Spectra/Titan 880 Camera ISP (/soc/clock-controller@ade0000,
 *      cam-cpas@ac13000, cci0..2@ac15000..ac17000, icp@ac01000 PAS 33
 *      camera_region@9b300000 / 8 MiB, front-cam QUPv3_2 SE1 I2C @ 0x884000,
 *      and 4-sensor MCLK/RESET TLMM GPIO snapshots).
 *   3. NXP SN220T NFC (/soc/qcom,qupv3_1_geni_se@ac0000/i2c@a80000/nq@28,
 *      7-bit addr 0x28, SPI 353 / INTID 385, TLMM GPIOs 32/33/34/35/75/177).
 *
 * Hardware provenance:
 *   - OnePlus Ace 5 live runtime.dts (sha256 81e398e3...3681f9) & iomem.txt
 *   - OnePlusOSS/android_kernel_oneplus_sm8650 @ d763ed47deec55451366c1187f813f2f309d88a7
 *       drivers/clk/qcom/{gcc,videocc,camcc}-pineapple.c, pinctrl-pineapple.c
 *   - OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8650 @ 453d8875f815bf9dfad9035982861226a4823a6c
 *       video-driver/driver/{platform/pineapple/src/msm_vidc_pineapple.c,
 *                            variant/iris33/src/msm_vidc_iris33.c},
 *       camera-kernel/drivers/{cam_cpas/cpas_top/cam_cpastop_hw.c,
 *                              cam_sensor_module/cam_cci/cam_cci_hwreg.h,
 *                              cam_icp/icp_hw/icp_proc/icp_v2_hw/cam_icp_v2_reg.h},
 *       vendor/nxp/opensource/driver/nfc/{common.c,i2c_drv.c}
 *
 * Safety invariants:
 *   1. ZERO hardware writes: gmsp_mmio_ro_io intentionally has NO write pointer.
 *   2. Gunyah EL2 ESR.ISV=1 safe: non-writeback `ldr %w0, [%1]` + `dmb oshld`.
 *   3. Gunyah hypervisor guard: explicitly rejects [0x80000000, 0x80e00000) and
 *      cpusys_vm [0x80e00000, 0x81200000) before any mapping or access.
 *   4. Strict clock/GDSC gating: NEVER touches VideoCC/CamCC without GCC AHB
 *      clock active; NEVER touches Iris VPU, CPAS, CCI, ICP, or GENI SE blocks
 *      unless every required parent GDSC (PWR_ON=1, SW_COLLAPSE=0) and branch
 *      clock (CLK_OFF=0 or valid HWCG+vote) is confirmed active.
 *   5. Pure freestanding C11/C++14, zero floating point (-mgeneral-regs-only),
 *      zero heap allocation, zero <stdio.h>.
 */
#ifndef GIULIA_MEDIA_SENSORS_PROBE_H
#define GIULIA_MEDIA_SENSORS_PROBE_H
#include <stddef.h>
#include <stdint.h>

#ifndef UINT64_C
#define UINT64_C(x) x##ULL
#endif

/* ---- 1. Verified Ace 5 (SM8650) Gunyah & reserved firmware memory spans ---- */
#define GMSP_GUNYAH_HYP_PHYS           UINT64_C(0x80000000) /* runtime.dts L54 */
#define GMSP_GUNYAH_HYP_BYTES          0x00e00000u          /* 14 MiB; no-map  */
#define GMSP_CPUSYS_VM_PHYS            UINT64_C(0x80e00000) /* runtime.dts L60 */
#define GMSP_CPUSYS_VM_BYTES           0x00400000u          /* 4 MiB; no-map   */

#define GMSP_FW_CAMERA_PHYS            UINT64_C(0x9b300000) /* runtime.dts L237 */
#define GMSP_FW_CAMERA_BYTES           0x00800000u          /* 8 MiB; PAS 33    */
#define GMSP_FW_VIDEO_PHYS             UINT64_C(0x9bb00000) /* runtime.dts L243 */
#define GMSP_FW_VIDEO_BYTES            0x00800000u          /* 8 MiB; PAS 9     */
#define GMSP_FW_CVP_PHYS               UINT64_C(0x9c300000) /* runtime.dts L249 */
#define GMSP_FW_CVP_BYTES              0x00700000u          /* 7 MiB; PAS 26    */
#define GMSP_FW_ADSPSLPI_PHYS          UINT64_C(0x9df00000) /* runtime.dts L273 */
#define GMSP_FW_ADSPSLPI_BYTES         0x05280000u          /* 82.5 MiB; PAS 1  */
#define GMSP_FW_MPSS_PHYS              UINT64_C(0x8bc00000) /* runtime.dts L148 */
#define GMSP_FW_MPSS_BYTES             0x0f400000u          /* 244 MiB; PAS 4   */

#define GMSP_PAS_ADSP                  1u
#define GMSP_PAS_MPSS                  4u
#define GMSP_PAS_IRIS_VPU              9u
#define GMSP_PAS_CVP_EVASS             26u
#define GMSP_PAS_CAMERA_ICP            33u
#define GMSP_FW_REGION_COUNT           5u

/* ---- 2. Verified Ace 5 MMIO apertures (runtime.dts & iomem.txt) ---- */
#define GMSP_GCC_PHYS                  UINT64_C(0x00100000)
#define GMSP_GCC_BYTES                 0x001f4200u /* L8830 */
#define GMSP_VIDEOCC_PHYS              UINT64_C(0x0aaf0000)
#define GMSP_VIDEOCC_BYTES             0x00010000u /* L8867 */
#define GMSP_IRIS_VPU_PHYS             UINT64_C(0x0aa00000)
#define GMSP_IRIS_VPU_BYTES            0x000f0000u /* L24549 */
#define GMSP_CAMCC_PHYS                UINT64_C(0x0ade0000)
#define GMSP_CAMCC_BYTES               0x00020000u /* L8802 */
#define GMSP_CAM_CPAS_PHYS             UINT64_C(0x0ac13000)
#define GMSP_CAM_CPAS_BYTES            0x00001000u /* L33452 */
#define GMSP_CAM_CCI0_PHYS             UINT64_C(0x0ac15000)
#define GMSP_CAM_CCI1_PHYS             UINT64_C(0x0ac16000)
#define GMSP_CAM_CCI2_PHYS             UINT64_C(0x0ac17000)
#define GMSP_CAM_CCI_BYTES             0x00001000u /* L32717/L32987/L33141 */
#define GMSP_CAM_ICP_PHYS              UINT64_C(0x0ac01000)
#define GMSP_CAM_ICP_BYTES             0x00001000u /* L34682 */
#define GMSP_QUP1_WRAP_PHYS            UINT64_C(0x00ac0000)
#define GMSP_QUP1_WRAP_BYTES           0x00002000u /* L17124 */
#define GMSP_NFC_I2C_PHYS              UINT64_C(0x00a80000)
#define GMSP_NFC_I2C_BYTES             0x00004000u /* L17140 */
#define GMSP_QUP2_WRAP_PHYS            UINT64_C(0x008c0000)
#define GMSP_QUP2_WRAP_BYTES           0x00002000u /* L17743 */
#define GMSP_CAM_I2C3_PHYS             UINT64_C(0x00884000)
#define GMSP_CAM_I2C3_BYTES            0x00004000u /* L17838 */
#define GMSP_TLMM_GPIO_PHYS            UINT64_C(0x0f100000)
#define GMSP_TLMM_GPIO_BYTES           0x00100000u /* stride 0x1000 * 256 */
#define GMSP_TLMM_STRIDE               0x00001000u

/* ---- 3. Common Qualcomm CBCR / GDSCR / GENI / TLMM bitmasks ---- */
#define GMSP_CBCR_CLK_ENABLE           (1u << 0)
#define GMSP_CBCR_HW_CTL               (1u << 1)
#define GMSP_CBCR_CLK_OFF              (1u << 31)
#define GMSP_GDSCR_SW_COLLAPSE         (1u << 0)
#define GMSP_GDSCR_PWR_ON              (1u << 31)

#define GMSP_TLMM_CFG_OFF              0x00u
#define GMSP_TLMM_IO_OFF               0x04u
#define GMSP_TLMM_MUX_SHIFT            2u
#define GMSP_TLMM_MUX_MASK             0x0fu
#define GMSP_TLMM_OE_BIT               (1u << 9)
#define GMSP_TLMM_EGPIO_PRESENT_BIT    (1u << 11)
#define GMSP_TLMM_EGPIO_APPS_BIT       (1u << 12)

/* ---- 4. Verified SM8650 GCC clock offsets (gcc-pineapple.c) ---- */
#define GMSP_GCC_CAM_AHB_CBCR          0x26004u /* gcc_camera_ahb_clk (ID 0x05) */
#define GMSP_GCC_CAM_HF_AXI_CBCR       0x26010u /* gcc_camera_hf_axi_clk (0x06) */
#define GMSP_GCC_CAM_SF_AXI_CBCR       0x2601cu /* gcc_camera_sf_axi_clk (0x07) */
#define GMSP_GCC_CAM_XO_CBCR           0x26028u /* gcc_camera_xo_clk            */

#define GMSP_GCC_VIDEO_AHB_CBCR        0x32004u /* gcc_video_ahb_clk (ID 0xbb)  */
#define GMSP_GCC_VIDEO_AXI0_CBCR       0x32018u /* gcc_video_axi0_clk (ID 0xbc) */
#define GMSP_GCC_VIDEO_AXI1_CBCR       0x32024u /* gcc_video_axi1_clk (ID 0xbd) */
#define GMSP_GCC_VIDEO_XO_CBCR         0x32030u /* gcc_video_xo_clk             */

#define GMSP_GCC_QUP1_M_AHB_CBCR       0x2313cu /* gcc_qupv3_wrap_1_m_ahb_clk   */
#define GMSP_GCC_QUP1_S_AHB_CBCR       0x23140u /* gcc_qupv3_wrap_1_s_ahb_clk   */
#define GMSP_GCC_QUP1_S0_CBCR          0x18004u /* gcc_qupv3_wrap1_s0_clk (NFC) */
#define GMSP_GCC_QUP1_S0_CMD_RCGR      0x18010u
#define GMSP_GCC_QUP1_S0_CFG_RCGR      0x18014u
#define GMSP_GCC_APCS_VOTE1            0x52008u
#define GMSP_GCC_VOTE1_QUP1_M_AHB      (1u << 20)
#define GMSP_GCC_VOTE1_QUP1_S_AHB      (1u << 21)
#define GMSP_GCC_VOTE1_QUP1_S0         (1u << 22)

#define GMSP_GCC_QUP2_M_AHB_CBCR       0x2328cu /* gcc_qupv3_wrap_2_m_ahb_clk   */
#define GMSP_GCC_QUP2_S_AHB_CBCR       0x23290u /* gcc_qupv3_wrap_2_s_ahb_clk   */
#define GMSP_GCC_QUP2_S1_CBCR          0x1e13cu /* gcc_qupv3_wrap2_s1_clk (CAM) */
#define GMSP_GCC_QUP2_S1_CMD_RCGR      0x1e148u
#define GMSP_GCC_QUP2_S1_CFG_RCGR      0x1e14cu
#define GMSP_GCC_APCS_VOTE2            0x52010u
#define GMSP_GCC_VOTE2_QUP2_S_AHB      (1u << 1)
#define GMSP_GCC_VOTE2_QUP2_M_AHB      (1u << 2)
#define GMSP_GCC_VOTE2_QUP2_S1         (1u << 5)

/* ---- 5. Verified VideoCC v2 & Iris VPU v3.3 read-only offsets ---- */
#define GMSP_VIDEOCC_MVS0_CMD_RCGR     0x8000u
#define GMSP_VIDEOCC_MVS0C_GDSCR       0x804cu /* 0x0aaf804c video_cc_mvs0c_gdsc */
#define GMSP_VIDEOCC_MVS0C_CBCR        0x8064u /* video_cc_mvs0c_clk             */
#define GMSP_VIDEOCC_MVS1C_GDSCR       0x8078u /* 0x0aaf8078 video_cc_mvs1c_gdsc */
#define GMSP_VIDEOCC_MVS0_GDSCR        0x80a4u /* 0x0aaf80a4 video_cc_mvs0_gdsc  */
#define GMSP_VIDEOCC_MVS0_CBCR         0x80b8u /* video_cc_mvs0_clk              */
#define GMSP_VIDEOCC_MVS1_GDSCR        0x80ccu /* 0x0aaf80cc video_cc_mvs1_gdsc  */

#define GMSP_IRIS_VCODEC_IDLE_STATUS0  0x000070u /* core mvs0 domain */
#define GMSP_IRIS_CPU_CS_CTRL_INIT     0x0a0048u /* ctl mvs0c domain */
#define GMSP_IRIS_CPU_CS_CTRL_STATUS   0x0a004cu
#define GMSP_IRIS_CPU_CS_QTBL_INFO     0x0a0050u
#define GMSP_IRIS_WRAP_INTR_STATUS     0x0b000cu
#define GMSP_IRIS_WRAP_INTR_MASK       0x0b0010u
#define GMSP_IRIS_WRAP_CPU_NOC_LPI_ST  0x0b0060u
#define GMSP_IRIS_WRAP_CORE_PWR_ST     0x0b0080u
#define GMSP_IRIS_WRAP_CORE_CLK_CFG    0x0b0088u
#define GMSP_IRIS_WRAP_TZ_CPU_STATUS   0x0c0010u
#define GMSP_IRIS_AON_MVP_NOC_LPI_ST   0x0e0004u

#define GMSP_IRIS_HFI_CTRL_READY       (1u << 0)
#define GMSP_IRIS_HFI_CTRL_FATAL       (1u << 1)
#define GMSP_IRIS_HFI_CTRL_PC_READY    (1u << 8)
#define GMSP_IRIS_HFI_CTRL_VCODEC_IDLE (1u << 30)
#define GMSP_IRIS_GIC_SPI              174u
#define GMSP_IRIS_GIC_INTID            206u

/* ---- 6. Verified CamCC v2 & Titan 880 Camera read-only offsets ---- */
#define GMSP_CAMCC_BPS_GDSCR           0x10004u /* 0x0adf0004 */
#define GMSP_CAMCC_IPE0_GDSCR          0x10080u /* 0x0adf0080 */
#define GMSP_CAMCC_IFE0_GDSCR          0x11004u /* 0x0adf1004 */
#define GMSP_CAMCC_IFE1_GDSCR          0x12004u /* 0x0adf2004 */
#define GMSP_CAMCC_IFE2_GDSCR          0x12054u /* 0x0adf2054 */
#define GMSP_CAMCC_ICP_CLK_CBCR        0x131bcu /* cam_cc_icp_clk           */
#define GMSP_CAMCC_ICP_AHB_CBCR        0x131c8u /* cam_cc_icp_ahb_clk       */
#define GMSP_CAMCC_CCI0_CBCR           0x131e4u /* cam_cc_cci_0_clk         */
#define GMSP_CAMCC_CCI1_CBCR           0x13200u /* cam_cc_cci_1_clk         */
#define GMSP_CAMCC_CCI2_CBCR           0x1321cu /* cam_cc_cci_2_clk         */
#define GMSP_CAMCC_CPAS_AHB_CBCR       0x13220u /* cam_cc_cpas_ahb_clk      */
#define GMSP_CAMCC_CPAS_FAST_AHB_CBCR  0x1322cu /* cam_cc_cpas_fast_ahb_clk */
#define GMSP_CAMCC_CAMNOC_RT_CMD_RCGR  0x1325cu /* cam_cc_camnoc_axi_rt_clk_src */
#define GMSP_CAMCC_CAMNOC_RT_CFG_RCGR  0x13260u /* cam_cc_camnoc_axi_rt_clk_src */
#define GMSP_CAMCC_CAMNOC_RT_CBCR      0x13274u /* cam_cc_camnoc_axi_rt_clk */
#define GMSP_CAMCC_CAMNOC_NRT_CBCR     0x13284u /* cam_cc_camnoc_axi_nrt_clk */
#define GMSP_CAMCC_CAMNOC_DCD_XO_CBCR  0x13290u /* cam_cc_camnoc_dcd_xo_clk */
#define GMSP_CAMCC_CAMNOC_XO_CBCR      0x13294u /* cam_cc_camnoc_xo_clk     */
#define GMSP_CAMCC_QDSS_DEBUG_XO_CBCR  0x132b8u /* cam_cc_qdss_debug_xo_clk */
#define GMSP_CAMCC_TITAN_TOP_GDSCR     0x132bcu /* 0x0adf32bc               */
#define GMSP_CAMCC_CORE_AHB_CBCR       0x132d0u /* cam_cc_core_ahb_clk      */
#define GMSP_CAMCC_GDSC_CBCR           0x132ecu /* cam_cc_gdsc_clk          */
#define GMSP_CAMCC_DRV_XO_CBCR         0x13314u /* cam_cc_drv_xo_clk        */
#define GMSP_CAMCC_DRV_AHB_CBCR        0x13318u /* cam_cc_drv_ahb_clk       */

#define GMSP_CAM_CPAS_CAM_VERSION      0x000u /* cam_cpastop_hw.c:402 */
#define GMSP_CAM_CPAS_CPAS_VERSION     0x004u /* cam_cpastop_hw.c:410 */
#define GMSP_CAM_CCI_HW_VERSION        0x000u /* cam_cci_hwreg.h:10   */
#define GMSP_CAM_CCI_M0_STATUS         0x114u /* cam_cci_hwreg.h:24   */
#define GMSP_CAM_CCI_M1_STATUS         0x214u /* cam_cci_hwreg.h:34   */
#define GMSP_CAM_ICP_SYS_STATUS        0x00cu /* cam_icp_v2_reg.h:29  */
#define GMSP_CAM_ICP_DBG_STATUS        0x0c0u /* cam_icp_v2_reg.h:22  */
#define GMSP_CAM_ICP_STANDBYWFI_BIT    (1u << 7)
#define GMSP_CAM_ICP_EN_CPU_BIT        (1u << 9)

/* Verified Ace 5 4-camera MCLK & RESET TLMM GPIOs (runtime.dts). */
#define GMSP_CAM_SENSOR_COUNT          4u
#define GMSP_CAM0_GPIO_MCLK1           101u /* Rear Main (IMX906 + OIS)  */
#define GMSP_CAM0_GPIO_RST1            82u
#define GMSP_CAM1_GPIO_MCLK2           102u /* Rear Ultrawide (IMX355)   */
#define GMSP_CAM1_GPIO_RST2            14u
#define GMSP_CAM2_GPIO_MCLK0           100u /* Rear Macro (OV02B)        */
#define GMSP_CAM2_GPIO_RST5            110u
#define GMSP_CAM3_GPIO_MCLK4           104u /* Front Selfie (IMX480 AON) */
#define GMSP_CAM3_GPIO_RST4            7u
#define GMSP_CAM3_GPIO_SDA             4u   /* qup2_se1_l0 (mux 1)       */
#define GMSP_CAM3_GPIO_SCL             5u   /* qup2_se1_l1 (mux 1)       */
#define GMSP_CAM3_I2C_ADDR             0x20u
#define GMSP_CAM3_EEPROM_ADDR          0x54u
#define GMSP_CAM3_I2C_MUX              1u

/* ---- 7. Verified Ace 5 NXP SN220T NFC & GENI SE read-only offsets ---- */
#define GMSP_NFC_I2C_ADDR              0x28u /* runtime.dts L17159 */
#define GMSP_NFC_I2C_FREQ_HZ           400000u
#define GMSP_NFC_GIC_SPI               353u
#define GMSP_NFC_GIC_INTID             385u
#define GMSP_NFC_GPIO_SDA              32u  /* qup1_se0_l0 (mux 1) */
#define GMSP_NFC_GPIO_SCL              33u  /* qup1_se0_l1 (mux 1) */
#define GMSP_NFC_GPIO_VEN              34u  /* qcom,sn-ven         */
#define GMSP_NFC_GPIO_CLKREQ           35u  /* qcom,sn-clkreq      */
#define GMSP_NFC_GPIO_IRQ              75u  /* qcom,sn-irq         */
#define GMSP_NFC_GPIO_VBAT             177u /* nxp,sn-vbat (0xb1)  */
#define GMSP_NFC_I2C_MUX               1u

#define GMSP_QUPV3_HW_VER_REG          0x004u
#define GMSP_GENI_STATUS               0x040u
#define GMSP_GENI_SER_M_CLK_CFG        0x048u
#define GMSP_GENI_IF_DISABLE_RO        0x064u
#define GMSP_GENI_FW_REV_RO            0x068u
#define GMSP_GENI_DMA_MODE_EN          0x258u
#define GMSP_GENI_IOS                  0x908u
#define GMSP_GENI_DMA_TX_LEN           0xc3cu
#define GMSP_GENI_DMA_RX_LEN           0xd3cu
#define GMSP_GENI_DMA_DEBUG0           0xe40u

#define GMSP_GENI_STATUS_ACTIVE        0x00001001u
#define GMSP_GENI_PROTO_SHFT           8u
#define GMSP_GENI_PROTO_MASK           0xffu
#define GMSP_GENI_PROTO_I2C            3u
#define GMSP_GENI_IOS_IDLE_HIGH        0x3u
#define GMSP_GENI_DMA_ACTIVE_MASK      0x3u

/* NFC I2C probe readiness gate bitmask. */
#define GMSP_NFC_GATE_OK               0u
#define GMSP_NFC_GATE_NOT_PROBED       (1u << 0)
#define GMSP_NFC_GATE_CLOCK_OFF        (1u << 1)
#define GMSP_NFC_GATE_NOT_I2C          (1u << 2)
#define GMSP_NFC_GATE_BUS_BUSY         (1u << 3)
#define GMSP_NFC_GATE_LINES_LOW        (1u << 4)
#define GMSP_NFC_GATE_PINMUX_BAD       (1u << 5)
#define GMSP_NFC_GATE_VEN_LOW          (1u << 6)

/* MMIO aperture IDs. */
enum gmsp_mmio_space {
    GMSP_SPACE_GCC       = 0u,
    GMSP_SPACE_VIDEOCC   = 1u,
    GMSP_SPACE_IRIS_VPU  = 2u,
    GMSP_SPACE_CAMCC     = 3u,
    GMSP_SPACE_CAM_CPAS  = 4u,
    GMSP_SPACE_CAM_CCI0  = 5u,
    GMSP_SPACE_CAM_CCI1  = 6u,
    GMSP_SPACE_CAM_CCI2  = 7u,
    GMSP_SPACE_CAM_ICP   = 8u,
    GMSP_SPACE_QUP1_WRAP = 9u,
    GMSP_SPACE_NFC_I2C   = 10u,
    GMSP_SPACE_QUP2_WRAP = 11u,
    GMSP_SPACE_CAM_I2C3  = 12u,
    GMSP_SPACE_TLMM      = 13u,
    GMSP_SPACE_COUNT     = 14u
};

/* Error codes (all negative; 0 = OK). */
enum gmsp_error {
    GMSP_OK            = 0,
    GMSP_E_ARG         = -1,
    GMSP_E_HYP_OVERLAP = -2,
    GMSP_E_BOUNDS      = -3,
    GMSP_E_IO          = -4,
    GMSP_E_CLOCK_OFF   = -5,
    GMSP_E_GDSC_OFF    = -6,
    GMSP_E_TZ_GPIO     = -7,
    GMSP_E_NACK        = -8,
    GMSP_E_TIMEOUT     = -9,
    GMSP_E_BUS         = -10,
    GMSP_E_NOT_READY   = -11
};

/* Probe progress stages (used as uint32_t in structs for -Wcovered-switch-default). */
#define GMSP_STAGE_INIT        0u
#define GMSP_STAGE_GCC_OFF     1u
#define GMSP_STAGE_GDSC_OFF    2u
#define GMSP_STAGE_CLK_OFF     3u
#define GMSP_STAGE_PARTIAL     4u
#define GMSP_STAGE_PROBED      5u
#define GMSP_STAGE_IO_ERROR    6u

struct gmsp_aperture_info {
    const char *name;
    uint64_t phys;
    uint32_t bytes;
    uint32_t space;
};

struct gmsp_fw_region_info {
    const char *name;
    uint64_t phys;
    uint32_t bytes;
    uint32_t pas_id;
};

/* Strictly read-only MMIO callback table: intentionally has NO write pointer. */
struct gmsp_mmio_ro_io {
    void *cookie;
    int (*read32)(void *cookie, unsigned space, uint32_t offset, uint32_t *value);
};

struct gmsp_gpio_snap {
    uint32_t cfg;
    uint32_t io;
    uint8_t gpio;
    uint8_t func_sel;
    uint8_t oe;
    uint8_t in_level;
    uint8_t out_level;
    uint8_t egpio_present;
    uint8_t egpio_apps;
    uint8_t valid;
};

struct gmsp_iris_report {
    uint32_t stage;
    int32_t result;
    uint32_t gcc_video_ahb;
    uint32_t gcc_video_xo;
    uint32_t gcc_video_axi0;
    uint32_t gcc_video_axi1;
    uint32_t mvs0c_gdscr;
    uint32_t mvs0c_cbcr;
    uint32_t mvs0_gdscr;
    uint32_t mvs0_cbcr;
    uint32_t mvs0_cmd_rcgr;
    uint32_t mvs1c_gdscr;
    uint32_t mvs1_gdscr;
    uint32_t ctrl_init;
    uint32_t ctrl_status;
    uint32_t qtbl_info;
    uint32_t wrap_intr_status;
    uint32_t wrap_intr_mask;
    uint32_t wrap_cpu_noc_lpi;
    uint32_t wrap_core_pwr_status;
    uint32_t wrap_core_clk_cfg;
    uint32_t wrap_tz_cpu_status;
    uint32_t aon_mvp_noc_lpi;
    uint32_t vcodec_idle_status0;
    uint8_t gcc_ahb_on;
    uint8_t gcc_axi0_on;
    uint8_t videocc_probed;
    uint8_t mvs0c_gdsc_on;
    uint8_t mvs0c_clk_on;
    uint8_t mvs0_gdsc_on;
    uint8_t mvs0_clk_on;
    uint8_t ctl_probed;
    uint8_t core_probed;
    uint8_t fw_ready;
    uint8_t fw_fatal;
    uint8_t cpu_wfi;
};

struct gmsp_cci_snap {
    uint32_t cbcr;
    uint32_t hw_version;
    uint32_t m0_status;
    uint32_t m1_status;
    uint8_t clk_on;
    uint8_t probed;
    uint8_t _pad[2];
};

struct gmsp_geni_i2c_snap {
    uint32_t stage;
    int32_t result;
    uint32_t gcc_m_ahb;
    uint32_t gcc_s_ahb;
    uint32_t gcc_se_clk;
    uint32_t gcc_vote;
    uint32_t qup_hw_ver;
    uint32_t geni_status;
    uint32_t geni_ser_m_clk;
    uint32_t geni_if_disable;
    uint32_t geni_fw_rev;
    uint32_t geni_dma_mode;
    uint32_t geni_ios;
    uint32_t geni_dma_tx_len;
    uint32_t geni_dma_rx_len;
    uint32_t geni_dma_debug0;
    uint8_t m_ahb_on;
    uint8_t s_ahb_on;
    uint8_t se_clk_on;
    uint8_t clocks_ok;
    uint8_t proto;
    uint8_t proto_is_i2c;
    uint8_t bus_idle;
    uint8_t lines_idle_high;
    uint8_t fifo_enabled;
    uint8_t _pad[3];
};

struct gmsp_camera_report {
    uint32_t stage;
    int32_t result;
    uint32_t gcc_cam_ahb;
    uint32_t gcc_cam_xo;
    uint32_t gcc_cam_hf_axi;
    uint32_t gcc_cam_sf_axi;
    uint32_t titan_top_gdscr;
    uint32_t bps_gdscr;
    uint32_t ipe0_gdscr;
    uint32_t ife0_gdscr;
    uint32_t ife1_gdscr;
    uint32_t ife2_gdscr;
    uint32_t cpas_ahb_cbcr;
    uint32_t core_ahb_cbcr;
    uint32_t cpas_fast_ahb_cbcr;
    uint32_t camnoc_rt_cbcr;
    uint32_t icp_ahb_cbcr;
    uint32_t icp_clk_cbcr;
    uint32_t cam_version;
    uint32_t cpas_version;
    uint32_t icp_sys_status;
    uint32_t icp_dbg_status;
    struct gmsp_cci_snap cci[3];
    struct gmsp_geni_i2c_snap front_i2c3;
    struct gmsp_gpio_snap sensor_mclk[GMSP_CAM_SENSOR_COUNT];
    struct gmsp_gpio_snap sensor_rst[GMSP_CAM_SENSOR_COUNT];
    struct gmsp_gpio_snap front_sda;
    struct gmsp_gpio_snap front_scl;
    uint16_t cpas_minor;
    uint16_t cpas_incr;
    uint8_t gcc_ahb_on;
    uint8_t camcc_probed;
    uint8_t titan_gdsc_on;
    uint8_t cpas_clks_on;
    uint8_t cpas_probed;
    uint8_t icp_clks_on;
    uint8_t icp_probed;
    uint8_t icp_standby_wfi;
    uint8_t icp_cpu_enabled;
    uint8_t cam_major;
    uint8_t cam_minor;
    uint8_t cam_incr;
    uint8_t cpas_major;
    uint8_t _pad[3];
};

struct gmsp_nfc_report {
    struct gmsp_geni_i2c_snap geni;
    struct gmsp_gpio_snap pin_sda;
    struct gmsp_gpio_snap pin_scl;
    struct gmsp_gpio_snap pin_ven;
    struct gmsp_gpio_snap pin_clkreq;
    struct gmsp_gpio_snap pin_irq;
    struct gmsp_gpio_snap pin_vbat;
    uint32_t i2c_gate_mask;
    uint8_t ven_high;
    uint8_t irq_high;
    uint8_t clkreq_high;
    uint8_t vbat_high;
};

struct gmsp_report {
    struct gmsp_iris_report iris;
    struct gmsp_camera_report camera;
    struct gmsp_nfc_report nfc;
    uint32_t mmio_reads;
    uint32_t mmio_writes; /* invariant: ALWAYS 0 */
};

#if defined(__aarch64__) && !defined(GMSP_HOST_TEST)
/* Gunyah EL2-safe non-writeback 32-bit MMIO read (ESR.ISV=1). Strictly RO. */
static inline uint32_t gmsp_aarch64_mmio_read32(uintptr_t base, uint32_t offset)
{
    uintptr_t addr = base + (uintptr_t)offset;
    uint32_t v;
    __asm__ volatile("ldr %w0, [%1]" : "=r"(v) : "r"(addr) : "memory");
    __asm__ volatile("dmb oshld" ::: "memory");
    return v;
}

/* Gunyah EL2-safe non-writeback 32-bit MMIO write (ESR.ISV=1).
 * Used ONLY by double-opt-in platform.nfc.probe and platform.vpu.probe. */
static inline void gmsp_aarch64_mmio_write32(uintptr_t base, uint32_t offset, uint32_t val)
{
    uintptr_t addr = base + (uintptr_t)offset;
    __asm__ volatile("dmb oshst" ::: "memory");
    __asm__ volatile("str %w0, [%1]" : : "r"(val), "r"(addr) : "memory");
    __asm__ volatile("dmb oshst" ::: "memory");
}
#endif

/* SM8650 TrustZone-reserved TLMM GPIOs that APPS MUST NEVER read or write. */
static inline int gmsp_gpio_is_tz_reserved(uint32_t gpio)
{
    return (gpio >= 36u && gpio <= 39u) || gpio == 74u;
}

static inline void gmsp_zero(void *ptr, size_t bytes)
{
    uint8_t *p = (uint8_t *)ptr;
    for (size_t i = 0u; i < bytes; i++) {
        p[i] = 0u;
    }
}

static inline const struct gmsp_aperture_info *gmsp_aperture_desc(unsigned space)
{
    static const struct gmsp_aperture_info table[GMSP_SPACE_COUNT] = {
        { "gcc",       GMSP_GCC_PHYS,       GMSP_GCC_BYTES,       GMSP_SPACE_GCC       },
        { "videocc",   GMSP_VIDEOCC_PHYS,   GMSP_VIDEOCC_BYTES,   GMSP_SPACE_VIDEOCC   },
        { "iris_vpu",  GMSP_IRIS_VPU_PHYS,  GMSP_IRIS_VPU_BYTES,  GMSP_SPACE_IRIS_VPU  },
        { "camcc",     GMSP_CAMCC_PHYS,     GMSP_CAMCC_BYTES,     GMSP_SPACE_CAMCC     },
        { "cam_cpas",  GMSP_CAM_CPAS_PHYS,  GMSP_CAM_CPAS_BYTES,  GMSP_SPACE_CAM_CPAS  },
        { "cam_cci0",  GMSP_CAM_CCI0_PHYS,  GMSP_CAM_CCI_BYTES,   GMSP_SPACE_CAM_CCI0  },
        { "cam_cci1",  GMSP_CAM_CCI1_PHYS,  GMSP_CAM_CCI_BYTES,   GMSP_SPACE_CAM_CCI1  },
        { "cam_cci2",  GMSP_CAM_CCI2_PHYS,  GMSP_CAM_CCI_BYTES,   GMSP_SPACE_CAM_CCI2  },
        { "cam_icp",   GMSP_CAM_ICP_PHYS,   GMSP_CAM_ICP_BYTES,   GMSP_SPACE_CAM_ICP   },
        { "qup1_wrap", GMSP_QUP1_WRAP_PHYS, GMSP_QUP1_WRAP_BYTES, GMSP_SPACE_QUP1_WRAP },
        { "nfc_i2c",   GMSP_NFC_I2C_PHYS,   GMSP_NFC_I2C_BYTES,   GMSP_SPACE_NFC_I2C   },
        { "qup2_wrap", GMSP_QUP2_WRAP_PHYS, GMSP_QUP2_WRAP_BYTES, GMSP_SPACE_QUP2_WRAP },
        { "cam_i2c3",  GMSP_CAM_I2C3_PHYS,  GMSP_CAM_I2C3_BYTES,  GMSP_SPACE_CAM_I2C3  },
        { "tlmm",      GMSP_TLMM_GPIO_PHYS, GMSP_TLMM_GPIO_BYTES, GMSP_SPACE_TLMM      }
    };
    if (space >= GMSP_SPACE_COUNT) {
        return NULL;
    }
    return &table[space];
}

static inline const struct gmsp_fw_region_info *gmsp_fw_region_desc(unsigned index)
{
    static const struct gmsp_fw_region_info table[GMSP_FW_REGION_COUNT] = {
        { "video_mem",    GMSP_FW_VIDEO_PHYS,    GMSP_FW_VIDEO_BYTES,    GMSP_PAS_IRIS_VPU   },
        { "camera_mem",   GMSP_FW_CAMERA_PHYS,   GMSP_FW_CAMERA_BYTES,   GMSP_PAS_CAMERA_ICP },
        { "cvp_mem",      GMSP_FW_CVP_PHYS,      GMSP_FW_CVP_BYTES,      GMSP_PAS_CVP_EVASS  },
        { "adspslpi_mem", GMSP_FW_ADSPSLPI_PHYS, GMSP_FW_ADSPSLPI_BYTES, GMSP_PAS_ADSP       },
        { "mpss_mem",     GMSP_FW_MPSS_PHYS,     GMSP_FW_MPSS_BYTES,     GMSP_PAS_MPSS       }
    };
    if (index >= GMSP_FW_REGION_COUNT) {
        return NULL;
    }
    return &table[index];
}

static inline int gmsp_spans_overlap(uint64_t a, uint64_t an, uint64_t b, uint64_t bn)
{
    if (!an || !bn) {
        return 0;
    }
    return a < b + bn && b < a + an;
}

/* Validate any physical aperture or firmware span before mapping/touching it.
 * Explicitly rejects overlap with SM8650 Gunyah hyp RAM [0x80000000, 0x80e00000)
 * and cpusys_vm [0x80e00000, 0x81200000). */
static inline int gmsp_validate_phys_span(uint64_t phys, uint32_t bytes)
{
    if (!phys || bytes == 0u || (phys & UINT64_C(0xfff)) != UINT64_C(0)) {
        return GMSP_E_ARG;
    }
    if (phys > (~UINT64_C(0)) - (uint64_t)bytes) {
        return GMSP_E_ARG;
    }
    if (gmsp_spans_overlap(phys, (uint64_t)bytes, GMSP_GUNYAH_HYP_PHYS,
                           (uint64_t)GMSP_GUNYAH_HYP_BYTES) ||
        gmsp_spans_overlap(phys, (uint64_t)bytes, GMSP_CPUSYS_VM_PHYS,
                           (uint64_t)GMSP_CPUSYS_VM_BYTES)) {
        return GMSP_E_HYP_OVERLAP;
    }
    return GMSP_OK;
}

/* Validate 32-bit aligned offset inside a known Ace 5 MMIO window. */
static inline int gmsp_validate_mmio_access(unsigned space, uint32_t offset)
{
    const struct gmsp_aperture_info *info = gmsp_aperture_desc(space);
    int span_rc;
    if (!info) {
        return GMSP_E_BOUNDS;
    }
    span_rc = gmsp_validate_phys_span(info->phys, info->bytes);
    if (span_rc != GMSP_OK) {
        return span_rc;
    }
    if ((offset & 3u) != 0u || info->bytes < 4u || offset > info->bytes - 4u) {
        return GMSP_E_BOUNDS;
    }
    if (space == GMSP_SPACE_TLMM && gmsp_gpio_is_tz_reserved(offset / GMSP_TLMM_STRIDE)) {
        return GMSP_E_TZ_GPIO;
    }
    return GMSP_OK;
}

/* Internal bounds-checked strictly read-only MMIO read wrapper. */
static inline int gmsp_read32_ro(const struct gmsp_mmio_ro_io *io,
    unsigned space, uint32_t offset, uint32_t *val_out, uint32_t *read_counter)
{
    int rc;
    uint32_t v = 0xffffffffu;
    if (!io || !io->read32 || !val_out) {
        return GMSP_E_ARG;
    }
    rc = gmsp_validate_mmio_access(space, offset);
    if (rc != GMSP_OK) {
        return rc;
    }
    if (io->read32(io->cookie, space, offset, &v) != 0) {
        return GMSP_E_IO;
    }
    if (read_counter) {
        (*read_counter)++;
    }
    *val_out = v;
    return GMSP_OK;
}

static inline uint8_t gmsp_cbcr_is_on(uint32_t cbcr)
{
    if (cbcr == 0xffffffffu) {
        return 0u;
    }
    return (uint8_t)((cbcr & GMSP_CBCR_CLK_OFF) == 0u);
}

static inline uint8_t gmsp_cbcr_hwcg_or_on(uint32_t cbcr, uint32_t vote, uint32_t vote_bit)
{
    if (cbcr == 0xffffffffu) {
        return 0u;
    }
    if ((cbcr & GMSP_CBCR_CLK_OFF) == 0u) {
        return 1u;
    }
    if (vote != 0xffffffffu && (cbcr & GMSP_CBCR_HW_CTL) != 0u && (vote & vote_bit) != 0u) {
        return 1u;
    }
    return 0u;
}

static inline uint8_t gmsp_cbcr_axi_is_on(uint32_t cbcr)
{
    if (cbcr == 0xffffffffu) {
        return 0u;
    }
    if ((cbcr & GMSP_CBCR_CLK_OFF) == 0u) {
        return 1u;
    }
    /* HW-gated AXI branches (BRANCH_HALT_SKIP + HWCG bit1) report on when
     * both CLK_ENABLE(bit0) and HW_CTL(bit1) are asserted. */
    return (uint8_t)(((cbcr & GMSP_CBCR_CLK_ENABLE) != 0u) &&
                     ((cbcr & GMSP_CBCR_HW_CTL) != 0u));
}

static inline uint8_t gmsp_gdscr_is_on(uint32_t gdscr)
{
    if (gdscr == 0xffffffffu) {
        return 0u;
    }
    return (uint8_t)(((gdscr & GMSP_GDSCR_PWR_ON) != 0u) &&
                     ((gdscr & GMSP_GDSCR_SW_COLLAPSE) == 0u));
}

static inline void gmsp_read_tlmm_pin_ro(const struct gmsp_mmio_ro_io *io,
    uint8_t gpio, struct gmsp_gpio_snap *snap, uint32_t *read_counter)
{
    uint32_t base_off = (uint32_t)gpio * GMSP_TLMM_STRIDE;
    uint32_t cfg = 0xffffffffu;
    uint32_t io_v = 0xffffffffu;
    gmsp_zero(snap, sizeof(*snap));
    snap->gpio = gpio;
    if (gmsp_read32_ro(io, GMSP_SPACE_TLMM, base_off + GMSP_TLMM_CFG_OFF, &cfg, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_TLMM, base_off + GMSP_TLMM_IO_OFF, &io_v, read_counter) != GMSP_OK) {
        return;
    }
    if (cfg == 0xffffffffu || io_v == 0xffffffffu) {
        return;
    }
    snap->cfg = cfg;
    snap->io = io_v;
    snap->func_sel = (uint8_t)((cfg >> GMSP_TLMM_MUX_SHIFT) & GMSP_TLMM_MUX_MASK);
    snap->oe = (uint8_t)((cfg & GMSP_TLMM_OE_BIT) != 0u);
    snap->in_level = (uint8_t)(io_v & 1u);
    snap->out_level = (uint8_t)((io_v >> 1) & 1u);
    snap->egpio_present = (uint8_t)((cfg & GMSP_TLMM_EGPIO_PRESENT_BIT) != 0u);
    snap->egpio_apps = (uint8_t)((cfg & GMSP_TLMM_EGPIO_APPS_BIT) != 0u);
    snap->valid = 1u;
}

/* ---- 8. Probe 1: Iris VPU v3.3 (0x0aa00000) & VideoCC v2 (0x0aaf0000) ---- */
static inline int gmsp_probe_iris_vpu_ro(const struct gmsp_mmio_ro_io *io,
    struct gmsp_iris_report *out, uint32_t *read_counter)
{
    if (!out) {
        return GMSP_E_ARG;
    }
    gmsp_zero(out, sizeof(*out));
    out->stage = GMSP_STAGE_INIT;
    if (!io || !io->read32) {
        out->result = GMSP_E_ARG;
        return GMSP_E_ARG;
    }

    /* Step 1: GCC video interface and AXI clocks (always safe on GCC 0x100000). */
    if (gmsp_read32_ro(io, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AHB_CBCR, &out->gcc_video_ahb, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_XO_CBCR, &out->gcc_video_xo, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AXI0_CBCR, &out->gcc_video_axi0, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AXI1_CBCR, &out->gcc_video_axi1, read_counter) != GMSP_OK) {
        out->stage = GMSP_STAGE_IO_ERROR;
        out->result = GMSP_E_IO;
        return GMSP_E_IO;
    }
    out->gcc_ahb_on = gmsp_cbcr_is_on(out->gcc_video_ahb);
    out->gcc_axi0_on = gmsp_cbcr_axi_is_on(out->gcc_video_axi0);
    if (!out->gcc_ahb_on) {
        out->stage = GMSP_STAGE_GCC_OFF;
        out->result = GMSP_E_CLOCK_OFF;
        return GMSP_E_CLOCK_OFF;
    }

    /* Step 2: VideoCC v2 (0x0aaf0000) GDSCs & CBCRs (gated on gcc_video_ahb). */
    if (gmsp_read32_ro(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_GDSCR, &out->mvs0c_gdscr, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_CBCR, &out->mvs0c_cbcr, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_GDSCR, &out->mvs0_gdscr, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CBCR, &out->mvs0_cbcr, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CMD_RCGR, &out->mvs0_cmd_rcgr, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS1C_GDSCR, &out->mvs1c_gdscr, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS1_GDSCR, &out->mvs1_gdscr, read_counter) != GMSP_OK) {
        out->stage = GMSP_STAGE_IO_ERROR;
        out->result = GMSP_E_IO;
        return GMSP_E_IO;
    }
    if (out->mvs0c_gdscr == 0xffffffffu || out->mvs0_gdscr == 0xffffffffu) {
        out->stage = GMSP_STAGE_IO_ERROR;
        out->result = GMSP_E_IO;
        return GMSP_E_IO;
    }
    out->videocc_probed = 1u;
    out->mvs0c_gdsc_on = gmsp_gdscr_is_on(out->mvs0c_gdscr);
    out->mvs0c_clk_on = gmsp_cbcr_is_on(out->mvs0c_cbcr);
    out->mvs0_gdsc_on = gmsp_gdscr_is_on(out->mvs0_gdscr);
    out->mvs0_clk_on = gmsp_cbcr_axi_is_on(out->mvs0_cbcr);

    /* Step 3: Gate Iris VPU controller aperture on mvs0c GDSC + mvs0c clk + AXI0. */
    if (!out->mvs0c_gdsc_on) {
        out->stage = GMSP_STAGE_GDSC_OFF;
        out->result = GMSP_E_GDSC_OFF;
        return GMSP_E_GDSC_OFF;
    }
    if (!out->mvs0c_clk_on || !out->gcc_axi0_on) {
        out->stage = GMSP_STAGE_CLK_OFF;
        out->result = GMSP_E_CLOCK_OFF;
        return GMSP_E_CLOCK_OFF;
    }

    if (gmsp_read32_ro(io, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_CPU_CS_CTRL_INIT, &out->ctrl_init, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_CPU_CS_CTRL_STATUS, &out->ctrl_status, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_CPU_CS_QTBL_INFO, &out->qtbl_info, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_WRAP_INTR_STATUS, &out->wrap_intr_status, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_WRAP_INTR_MASK, &out->wrap_intr_mask, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_WRAP_CPU_NOC_LPI_ST, &out->wrap_cpu_noc_lpi, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_WRAP_CORE_PWR_ST, &out->wrap_core_pwr_status, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_WRAP_CORE_CLK_CFG, &out->wrap_core_clk_cfg, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_WRAP_TZ_CPU_STATUS, &out->wrap_tz_cpu_status, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_AON_MVP_NOC_LPI_ST, &out->aon_mvp_noc_lpi, read_counter) != GMSP_OK) {
        out->stage = GMSP_STAGE_IO_ERROR;
        out->result = GMSP_E_IO;
        return GMSP_E_IO;
    }
    if (out->ctrl_status == 0xffffffffu || out->wrap_tz_cpu_status == 0xffffffffu) {
        out->stage = GMSP_STAGE_IO_ERROR;
        out->result = GMSP_E_IO;
        return GMSP_E_IO;
    }
    out->ctl_probed = 1u;
    out->fw_ready = (uint8_t)((out->ctrl_status & GMSP_IRIS_HFI_CTRL_READY) != 0u);
    out->fw_fatal = (uint8_t)((out->ctrl_status & GMSP_IRIS_HFI_CTRL_FATAL) != 0u);
    out->cpu_wfi = (uint8_t)((out->wrap_tz_cpu_status & 1u) != 0u);

    /* Step 4: Core codec block (VCODEC_SS_IDLE_STATUS0) ONLY if mvs0 GDSC + clk active. */
    if (out->mvs0_gdsc_on && out->mvs0_clk_on) {
        if (gmsp_read32_ro(io, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_VCODEC_IDLE_STATUS0,
                           &out->vcodec_idle_status0, read_counter) != GMSP_OK ||
            out->vcodec_idle_status0 == 0xffffffffu) {
            out->stage = GMSP_STAGE_IO_ERROR;
            out->result = GMSP_E_IO;
            return GMSP_E_IO;
        }
        out->core_probed = 1u;
        out->stage = GMSP_STAGE_PROBED;
    } else {
        out->stage = GMSP_STAGE_PARTIAL;
    }
    out->result = GMSP_OK;
    return GMSP_OK;
}

/* ---- 9. Shared clock-gated QUPv3 GENI I2C read-only inspector ---- */
static inline int gmsp_probe_geni_i2c_ro(const struct gmsp_mmio_ro_io *io,
    uint32_t m_ahb_off, uint32_t s_ahb_off, uint32_t se_cbcr_off,
    uint32_t vote_off, uint32_t m_vote_bit, uint32_t s_vote_bit, uint32_t se_vote_bit,
    unsigned wrap_space, unsigned se_space,
    struct gmsp_geni_i2c_snap *out, uint32_t *read_counter)
{
    if (!out) {
        return GMSP_E_ARG;
    }
    gmsp_zero(out, sizeof(*out));
    out->stage = GMSP_STAGE_INIT;
    if (!io || !io->read32) {
        out->result = GMSP_E_ARG;
        return GMSP_E_ARG;
    }

    if (gmsp_read32_ro(io, GMSP_SPACE_GCC, m_ahb_off, &out->gcc_m_ahb, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_GCC, s_ahb_off, &out->gcc_s_ahb, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_GCC, se_cbcr_off, &out->gcc_se_clk, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_GCC, vote_off, &out->gcc_vote, read_counter) != GMSP_OK) {
        out->stage = GMSP_STAGE_IO_ERROR;
        out->result = GMSP_E_IO;
        return GMSP_E_IO;
    }

    out->m_ahb_on = gmsp_cbcr_hwcg_or_on(out->gcc_m_ahb, out->gcc_vote, m_vote_bit);
    out->s_ahb_on = gmsp_cbcr_hwcg_or_on(out->gcc_s_ahb, out->gcc_vote, s_vote_bit);
    out->se_clk_on = gmsp_cbcr_hwcg_or_on(out->gcc_se_clk, out->gcc_vote, se_vote_bit);
    out->clocks_ok = (uint8_t)(out->m_ahb_on && out->s_ahb_on && out->se_clk_on);
    if (!out->clocks_ok) {
        out->stage = GMSP_STAGE_CLK_OFF;
        out->result = GMSP_E_CLOCK_OFF;
        return GMSP_E_CLOCK_OFF;
    }

    if (gmsp_read32_ro(io, wrap_space, GMSP_QUPV3_HW_VER_REG, &out->qup_hw_ver, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, se_space, GMSP_GENI_STATUS, &out->geni_status, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, se_space, GMSP_GENI_SER_M_CLK_CFG, &out->geni_ser_m_clk, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, se_space, GMSP_GENI_IF_DISABLE_RO, &out->geni_if_disable, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, se_space, GMSP_GENI_FW_REV_RO, &out->geni_fw_rev, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, se_space, GMSP_GENI_DMA_MODE_EN, &out->geni_dma_mode, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, se_space, GMSP_GENI_IOS, &out->geni_ios, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, se_space, GMSP_GENI_DMA_TX_LEN, &out->geni_dma_tx_len, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, se_space, GMSP_GENI_DMA_RX_LEN, &out->geni_dma_rx_len, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, se_space, GMSP_GENI_DMA_DEBUG0, &out->geni_dma_debug0, read_counter) != GMSP_OK) {
        out->stage = GMSP_STAGE_IO_ERROR;
        out->result = GMSP_E_IO;
        return GMSP_E_IO;
    }
    if (out->geni_status == 0xffffffffu || out->geni_fw_rev == 0xffffffffu ||
        out->geni_dma_debug0 == 0xffffffffu) {
        out->stage = GMSP_STAGE_IO_ERROR;
        out->result = GMSP_E_IO;
        return GMSP_E_IO;
    }

    out->proto = (uint8_t)((out->geni_fw_rev >> GMSP_GENI_PROTO_SHFT) & GMSP_GENI_PROTO_MASK);
    out->proto_is_i2c = (uint8_t)(out->proto == GMSP_GENI_PROTO_I2C);
    out->bus_idle = (uint8_t)(!(out->geni_status & GMSP_GENI_STATUS_ACTIVE) &&
                              !(out->geni_dma_debug0 & GMSP_GENI_DMA_ACTIVE_MASK) &&
                              out->geni_dma_tx_len == 0u &&
                              out->geni_dma_rx_len == 0u);
    out->lines_idle_high = (uint8_t)((out->geni_ios & GMSP_GENI_IOS_IDLE_HIGH) ==
                                     GMSP_GENI_IOS_IDLE_HIGH);
    out->fifo_enabled = (uint8_t)((out->geni_if_disable & 1u) == 0u);
    out->stage = GMSP_STAGE_PROBED;
    out->result = GMSP_OK;
    return GMSP_OK;
}

/* ---- 10. Probe 2: CamCC v2 (0x0ade0000) & Spectra/Titan 880 Camera ISP ---- */
static inline int gmsp_probe_camera_ro(const struct gmsp_mmio_ro_io *io,
    struct gmsp_camera_report *out, uint32_t *read_counter)
{
    static const uint8_t mclk_gpios[GMSP_CAM_SENSOR_COUNT] = {
        GMSP_CAM0_GPIO_MCLK1, GMSP_CAM1_GPIO_MCLK2,
        GMSP_CAM2_GPIO_MCLK0, GMSP_CAM3_GPIO_MCLK4
    };
    static const uint8_t rst_gpios[GMSP_CAM_SENSOR_COUNT] = {
        GMSP_CAM0_GPIO_RST1, GMSP_CAM1_GPIO_RST2,
        GMSP_CAM2_GPIO_RST5, GMSP_CAM3_GPIO_RST4
    };
    static const uint32_t cci_cbcrs[3] = {
        GMSP_CAMCC_CCI0_CBCR, GMSP_CAMCC_CCI1_CBCR, GMSP_CAMCC_CCI2_CBCR
    };
    static const unsigned cci_spaces[3] = {
        GMSP_SPACE_CAM_CCI0, GMSP_SPACE_CAM_CCI1, GMSP_SPACE_CAM_CCI2
    };

    if (!out) {
        return GMSP_E_ARG;
    }
    gmsp_zero(out, sizeof(*out));
    out->stage = GMSP_STAGE_INIT;
    if (!io || !io->read32) {
        out->result = GMSP_E_ARG;
        return GMSP_E_ARG;
    }

    /* TLMM camera MCLK/RESET & front-cam I2C pins are independent of CamCC. */
    for (unsigned i = 0u; i < GMSP_CAM_SENSOR_COUNT; i++) {
        gmsp_read_tlmm_pin_ro(io, mclk_gpios[i], &out->sensor_mclk[i], read_counter);
        gmsp_read_tlmm_pin_ro(io, rst_gpios[i], &out->sensor_rst[i], read_counter);
    }
    gmsp_read_tlmm_pin_ro(io, GMSP_CAM3_GPIO_SDA, &out->front_sda, read_counter);
    gmsp_read_tlmm_pin_ro(io, GMSP_CAM3_GPIO_SCL, &out->front_scl, read_counter);

    /* Front selfie camera QUPv3_2 SE1 I2C (0x00884000) clock-gated probe. */
    (void)gmsp_probe_geni_i2c_ro(io,
        GMSP_GCC_QUP2_M_AHB_CBCR, GMSP_GCC_QUP2_S_AHB_CBCR, GMSP_GCC_QUP2_S1_CBCR,
        GMSP_GCC_APCS_VOTE2, GMSP_GCC_VOTE2_QUP2_M_AHB, GMSP_GCC_VOTE2_QUP2_S_AHB,
        GMSP_GCC_VOTE2_QUP2_S1, GMSP_SPACE_QUP2_WRAP, GMSP_SPACE_CAM_I2C3,
        &out->front_i2c3, read_counter);

    /* Step 1: GCC camera AHB / AXI clocks. */
    if (gmsp_read32_ro(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_AHB_CBCR, &out->gcc_cam_ahb, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_XO_CBCR, &out->gcc_cam_xo, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_HF_AXI_CBCR, &out->gcc_cam_hf_axi, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_SF_AXI_CBCR, &out->gcc_cam_sf_axi, read_counter) != GMSP_OK) {
        out->stage = GMSP_STAGE_IO_ERROR;
        out->result = GMSP_E_IO;
        return GMSP_E_IO;
    }
    out->gcc_ahb_on = gmsp_cbcr_is_on(out->gcc_cam_ahb);
    if (!out->gcc_ahb_on) {
        out->stage = GMSP_STAGE_GCC_OFF;
        out->result = GMSP_E_CLOCK_OFF;
        return GMSP_E_CLOCK_OFF;
    }

    /* Step 2: CamCC v2 (0x0ade0000) GDSCs & key CBCRs (gated on gcc_camera_ahb). */
    if (gmsp_read32_ro(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_TITAN_TOP_GDSCR, &out->titan_top_gdscr, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_BPS_GDSCR, &out->bps_gdscr, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_IPE0_GDSCR, &out->ipe0_gdscr, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_IFE0_GDSCR, &out->ife0_gdscr, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_IFE1_GDSCR, &out->ife1_gdscr, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_IFE2_GDSCR, &out->ife2_gdscr, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CPAS_AHB_CBCR, &out->cpas_ahb_cbcr, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CORE_AHB_CBCR, &out->core_ahb_cbcr, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CPAS_FAST_AHB_CBCR, &out->cpas_fast_ahb_cbcr, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CAMNOC_RT_CBCR, &out->camnoc_rt_cbcr, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_AHB_CBCR, &out->icp_ahb_cbcr, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_CLK_CBCR, &out->icp_clk_cbcr, read_counter) != GMSP_OK) {
        out->stage = GMSP_STAGE_IO_ERROR;
        out->result = GMSP_E_IO;
        return GMSP_E_IO;
    }
    for (unsigned i = 0u; i < 3u; i++) {
        if (gmsp_read32_ro(io, GMSP_SPACE_CAMCC, cci_cbcrs[i], &out->cci[i].cbcr, read_counter) != GMSP_OK) {
            out->stage = GMSP_STAGE_IO_ERROR;
            out->result = GMSP_E_IO;
            return GMSP_E_IO;
        }
        out->cci[i].clk_on = gmsp_cbcr_is_on(out->cci[i].cbcr);
    }
    if (out->titan_top_gdscr == 0xffffffffu) {
        out->stage = GMSP_STAGE_IO_ERROR;
        out->result = GMSP_E_IO;
        return GMSP_E_IO;
    }
    out->camcc_probed = 1u;
    out->titan_gdsc_on = gmsp_gdscr_is_on(out->titan_top_gdscr);
    out->cpas_clks_on = (uint8_t)(gmsp_cbcr_is_on(out->cpas_ahb_cbcr) &&
                                  gmsp_cbcr_is_on(out->core_ahb_cbcr));
    out->icp_clks_on = (uint8_t)(gmsp_cbcr_is_on(out->icp_ahb_cbcr) &&
                                 gmsp_cbcr_is_on(out->icp_clk_cbcr));

    /* Step 3: Gate Titan ISP MMIO strictly on titan_top_gdsc + CPAS clocks. */
    if (!out->titan_gdsc_on) {
        out->stage = GMSP_STAGE_GDSC_OFF;
        out->result = GMSP_E_GDSC_OFF;
        return GMSP_E_GDSC_OFF;
    }
    if (!out->cpas_clks_on) {
        out->stage = GMSP_STAGE_CLK_OFF;
        out->result = GMSP_E_CLOCK_OFF;
        return GMSP_E_CLOCK_OFF;
    }

    if (gmsp_read32_ro(io, GMSP_SPACE_CAM_CPAS, GMSP_CAM_CPAS_CAM_VERSION, &out->cam_version, read_counter) != GMSP_OK ||
        gmsp_read32_ro(io, GMSP_SPACE_CAM_CPAS, GMSP_CAM_CPAS_CPAS_VERSION, &out->cpas_version, read_counter) != GMSP_OK ||
        out->cam_version == 0xffffffffu || out->cpas_version == 0xffffffffu) {
        out->stage = GMSP_STAGE_IO_ERROR;
        out->result = GMSP_E_IO;
        return GMSP_E_IO;
    }
    out->cpas_probed = 1u;
    /* Exact bitfields from cam_cpastop_hw.c:402-416. */
    out->cam_major = (uint8_t)((out->cam_version >> 16) & 0xffu);
    out->cam_minor = (uint8_t)((out->cam_version >> 8) & 0xffu);
    out->cam_incr = (uint8_t)(out->cam_version & 0xffu);
    out->cpas_major = (uint8_t)((out->cpas_version >> 28) & 0x0fu);
    out->cpas_minor = (uint16_t)((out->cpas_version >> 16) & 0x0fffu);
    out->cpas_incr = (uint16_t)(out->cpas_version & 0xffffu);

    /* Step 4: Per-CCI read-only version & status (gated on each CCI CBCR). */
    for (unsigned i = 0u; i < 3u; i++) {
        if (!out->cci[i].clk_on) {
            continue;
        }
        if (gmsp_read32_ro(io, cci_spaces[i], GMSP_CAM_CCI_HW_VERSION, &out->cci[i].hw_version, read_counter) == GMSP_OK &&
            gmsp_read32_ro(io, cci_spaces[i], GMSP_CAM_CCI_M0_STATUS, &out->cci[i].m0_status, read_counter) == GMSP_OK &&
            gmsp_read32_ro(io, cci_spaces[i], GMSP_CAM_CCI_M1_STATUS, &out->cci[i].m1_status, read_counter) == GMSP_OK &&
            out->cci[i].hw_version != 0xffffffffu) {
            out->cci[i].probed = 1u;
        }
    }

    /* Step 5: ICP v2.1 read-only status (gated on icp_ahb + icp_clk). */
    if (out->icp_clks_on) {
        if (gmsp_read32_ro(io, GMSP_SPACE_CAM_ICP, GMSP_CAM_ICP_SYS_STATUS, &out->icp_sys_status, read_counter) == GMSP_OK &&
            gmsp_read32_ro(io, GMSP_SPACE_CAM_ICP, GMSP_CAM_ICP_DBG_STATUS, &out->icp_dbg_status, read_counter) == GMSP_OK &&
            out->icp_sys_status != 0xffffffffu) {
            out->icp_probed = 1u;
            out->icp_standby_wfi = (uint8_t)((out->icp_sys_status & GMSP_CAM_ICP_STANDBYWFI_BIT) != 0u);
            out->icp_cpu_enabled = (uint8_t)((out->icp_sys_status & GMSP_CAM_ICP_EN_CPU_BIT) != 0u);
        }
    }

    out->stage = GMSP_STAGE_PROBED;
    out->result = GMSP_OK;
    return GMSP_OK;
}

/* ---- 11. Probe 3: NXP SN220T NFC (QUPv3_1 SE0 I2C 0x00a80000, addr 0x28) ---- */
static inline uint32_t gmsp_nfc_ready_for_i2c_probe(const struct gmsp_nfc_report *r)
{
    uint32_t mask = GMSP_NFC_GATE_OK;
    if (!r) {
        return GMSP_NFC_GATE_NOT_PROBED;
    }
    if (r->geni.stage != GMSP_STAGE_PROBED) {
        mask |= GMSP_NFC_GATE_NOT_PROBED;
    }
    if (!r->geni.clocks_ok) {
        mask |= GMSP_NFC_GATE_CLOCK_OFF;
    }
    if (!r->geni.proto_is_i2c) {
        mask |= GMSP_NFC_GATE_NOT_I2C;
    }
    if (!r->geni.bus_idle) {
        mask |= GMSP_NFC_GATE_BUS_BUSY;
    }
    if (!r->geni.lines_idle_high) {
        mask |= GMSP_NFC_GATE_LINES_LOW;
    }
    if (!r->pin_sda.valid || !r->pin_scl.valid ||
        r->pin_sda.func_sel != GMSP_NFC_I2C_MUX ||
        r->pin_scl.func_sel != GMSP_NFC_I2C_MUX) {
        mask |= GMSP_NFC_GATE_PINMUX_BAD;
    }
    if (!r->pin_ven.valid || !r->ven_high) {
        mask |= GMSP_NFC_GATE_VEN_LOW;
    }
    return mask;
}

static inline int gmsp_probe_nfc_ro(const struct gmsp_mmio_ro_io *io,
    struct gmsp_nfc_report *out, uint32_t *read_counter)
{
    int rc;
    if (!out) {
        return GMSP_E_ARG;
    }
    gmsp_zero(out, sizeof(*out));
    if (!io || !io->read32) {
        out->geni.result = GMSP_E_ARG;
        out->i2c_gate_mask = gmsp_nfc_ready_for_i2c_probe(out);
        return GMSP_E_ARG;
    }

    /* TLMM NFC pins (32/33/34/35/75/177) are always safe to inspect read-only. */
    gmsp_read_tlmm_pin_ro(io, GMSP_NFC_GPIO_SDA, &out->pin_sda, read_counter);
    gmsp_read_tlmm_pin_ro(io, GMSP_NFC_GPIO_SCL, &out->pin_scl, read_counter);
    gmsp_read_tlmm_pin_ro(io, GMSP_NFC_GPIO_VEN, &out->pin_ven, read_counter);
    gmsp_read_tlmm_pin_ro(io, GMSP_NFC_GPIO_CLKREQ, &out->pin_clkreq, read_counter);
    gmsp_read_tlmm_pin_ro(io, GMSP_NFC_GPIO_IRQ, &out->pin_irq, read_counter);
    gmsp_read_tlmm_pin_ro(io, GMSP_NFC_GPIO_VBAT, &out->pin_vbat, read_counter);

    out->ven_high = (uint8_t)(out->pin_ven.valid && (out->pin_ven.oe ? out->pin_ven.out_level : out->pin_ven.in_level));
    out->irq_high = (uint8_t)(out->pin_irq.valid && out->pin_irq.in_level);
    out->clkreq_high = (uint8_t)(out->pin_clkreq.valid && out->pin_clkreq.in_level);
    out->vbat_high = (uint8_t)(out->pin_vbat.valid && out->pin_vbat.in_level);

    rc = gmsp_probe_geni_i2c_ro(io,
        GMSP_GCC_QUP1_M_AHB_CBCR, GMSP_GCC_QUP1_S_AHB_CBCR, GMSP_GCC_QUP1_S0_CBCR,
        GMSP_GCC_APCS_VOTE1, GMSP_GCC_VOTE1_QUP1_M_AHB, GMSP_GCC_VOTE1_QUP1_S_AHB,
        GMSP_GCC_VOTE1_QUP1_S0, GMSP_SPACE_QUP1_WRAP, GMSP_SPACE_NFC_I2C,
        &out->geni, read_counter);
    out->i2c_gate_mask = gmsp_nfc_ready_for_i2c_probe(out);
    return rc;
}

/* ---- 12. Combined strictly read-only probe entry point ---- */
static inline int gmsp_probe_all_ro(const struct gmsp_mmio_ro_io *io,
    struct gmsp_report *out)
{
    if (!out) {
        return GMSP_E_ARG;
    }
    gmsp_zero(out, sizeof(*out));
    if (!io || !io->read32) {
        out->iris.result = GMSP_E_ARG;
        out->camera.result = GMSP_E_ARG;
        out->nfc.geni.result = GMSP_E_ARG;
        out->nfc.i2c_gate_mask = gmsp_nfc_ready_for_i2c_probe(&out->nfc);
        return GMSP_E_ARG;
    }
    (void)gmsp_probe_iris_vpu_ro(io, &out->iris, &out->mmio_reads);
    (void)gmsp_probe_camera_ro(io, &out->camera, &out->mmio_reads);
    (void)gmsp_probe_nfc_ro(io, &out->nfc, &out->mmio_reads);
    out->mmio_writes = 0u;
    return GMSP_OK;
}

/* ---- 13. Freestanding zero-FP bounded status formatter ---- */
struct gmsp_fmt {
    char *buf;
    size_t cap;
    size_t len;
};

static inline void gmsp_fmt_putc(struct gmsp_fmt *f, char c)
{
    if (f->buf && f->cap > 0u && f->len + 1u < f->cap) {
        f->buf[f->len] = c;
    }
    f->len++;
}

static inline void gmsp_fmt_puts(struct gmsp_fmt *f, const char *s)
{
    if (!s) {
        return;
    }
    while (*s) {
        gmsp_fmt_putc(f, *s++);
    }
}

static inline void gmsp_fmt_u64(struct gmsp_fmt *f, uint64_t v)
{
    char tmp[24];
    unsigned n = 0u;
    if (v == UINT64_C(0)) {
        gmsp_fmt_putc(f, '0');
        return;
    }
    while (v > UINT64_C(0) && n < 24u) {
        tmp[n++] = (char)('0' + (unsigned)(v % UINT64_C(10)));
        v /= UINT64_C(10);
    }
    while (n > 0u) {
        gmsp_fmt_putc(f, tmp[--n]);
    }
}

static inline void gmsp_fmt_hex64(struct gmsp_fmt *f, uint64_t v)
{
    static const char hex[16] = {
        '0','1','2','3','4','5','6','7','8','9','a','b','c','d','e','f'
    };
    char tmp[16];
    unsigned n = 0u;
    gmsp_fmt_puts(f, "0x");
    if (v == UINT64_C(0)) {
        gmsp_fmt_putc(f, '0');
        return;
    }
    while (v > UINT64_C(0) && n < 16u) {
        tmp[n++] = hex[v & UINT64_C(0xf)];
        v >>= 4;
    }
    while (n > 0u) {
        gmsp_fmt_putc(f, tmp[--n]);
    }
}

static inline size_t gmsp_fmt_finish(struct gmsp_fmt *f)
{
    size_t written;
    if (!f->buf || f->cap == 0u) {
        return 0u;
    }
    written = f->len < (f->cap - 1u) ? f->len : (f->cap - 1u);
    f->buf[written] = '\0';
    return written;
}

static inline const char *gmsp_stage_name(uint32_t stage)
{
    switch (stage) {
    case GMSP_STAGE_INIT:     return "init";
    case GMSP_STAGE_GCC_OFF:  return "gcc-off";
    case GMSP_STAGE_GDSC_OFF: return "gdsc-off";
    case GMSP_STAGE_CLK_OFF:  return "clk-off";
    case GMSP_STAGE_PARTIAL:  return "partial";
    case GMSP_STAGE_PROBED:   return "probed";
    case GMSP_STAGE_IO_ERROR: return "io-err";
    default:                  return "unknown";
    }
}

/* Freestanding single-line status formatter for terminal/log hooks.
 * Always NUL-terminates when cap > 0; returns bytes written excluding NUL. */
static inline size_t giulia_media_sensors_format_status(
    const struct gmsp_report *rep, char *buf, size_t cap)
{
    struct gmsp_fmt f = { buf, cap, 0u };
    if (!buf || cap == 0u) {
        return 0u;
    }
    if (!rep) {
        gmsp_fmt_puts(&f, "GIULIA MEDIA: error=null writes=0");
        return gmsp_fmt_finish(&f);
    }

    gmsp_fmt_puts(&f, "GIULIA MEDIA: iris(st=");
    gmsp_fmt_puts(&f, gmsp_stage_name(rep->iris.stage));
    gmsp_fmt_puts(&f, ",ahb=");
    gmsp_fmt_u64(&f, rep->iris.gcc_ahb_on);
    gmsp_fmt_puts(&f, ",mvs0c=");
    gmsp_fmt_u64(&f, rep->iris.mvs0c_gdsc_on);
    gmsp_fmt_puts(&f, ",mvs0=");
    gmsp_fmt_u64(&f, rep->iris.mvs0_gdsc_on);
    gmsp_fmt_puts(&f, ",fw=");
    gmsp_fmt_u64(&f, rep->iris.fw_ready);
    gmsp_fmt_puts(&f, ") cam(st=");
    gmsp_fmt_puts(&f, gmsp_stage_name(rep->camera.stage));
    gmsp_fmt_puts(&f, ",ahb=");
    gmsp_fmt_u64(&f, rep->camera.gcc_ahb_on);
    gmsp_fmt_puts(&f, ",titan=");
    gmsp_fmt_u64(&f, rep->camera.titan_gdsc_on);
    gmsp_fmt_puts(&f, ",ver=");
    if (rep->camera.cpas_probed) {
        gmsp_fmt_u64(&f, rep->camera.cam_major);
        gmsp_fmt_putc(&f, '.');
        gmsp_fmt_u64(&f, rep->camera.cam_minor);
        gmsp_fmt_putc(&f, '.');
        gmsp_fmt_u64(&f, rep->camera.cam_incr);
    } else {
        gmsp_fmt_putc(&f, '-');
    }
    gmsp_fmt_puts(&f, ",icp=");
    gmsp_fmt_u64(&f, rep->camera.icp_probed);
    gmsp_fmt_puts(&f, ",i2c3=");
    gmsp_fmt_u64(&f, rep->camera.front_i2c3.proto_is_i2c);
    gmsp_fmt_puts(&f, ") nfc(st=");
    gmsp_fmt_puts(&f, gmsp_stage_name(rep->nfc.geni.stage));
    gmsp_fmt_puts(&f, ",i2c=");
    gmsp_fmt_u64(&f, rep->nfc.geni.proto_is_i2c);
    gmsp_fmt_puts(&f, ",ven=");
    gmsp_fmt_u64(&f, rep->nfc.ven_high);
    gmsp_fmt_puts(&f, ",irq=");
    gmsp_fmt_u64(&f, rep->nfc.irq_high);
    gmsp_fmt_puts(&f, ",gate=");
    gmsp_fmt_hex64(&f, rep->nfc.i2c_gate_mask);
    gmsp_fmt_puts(&f, ") reads=");
    gmsp_fmt_u64(&f, rep->mmio_reads);
    gmsp_fmt_puts(&f, " writes=");
    gmsp_fmt_u64(&f, rep->mmio_writes);
    return gmsp_fmt_finish(&f);
}

/* ============================================================================
 * 14. Wave 8D Double-Opt-In Live Hardware Probes (giulia_debug=1 AND
 *     giulia_media_probe=1 ONLY -- NEVER called by platform.media.status!):
 *       - gmsp_nfc_live_probe() : QUPv3_1 SE0 (0x00a80000) + NXP SN220T (0x28)
 *                                 NCI 2.0 keep-config CORE_RESET probe
 *       - gmsp_vpu_live_probe() : GCC VIDEO_AHB/XO + VideoCC v2 (0x0aaf0000) +
 *                                 safe gated Iris VPU v3.3 (0x0aa00000) probe
 * ============================================================================ */

/* GCC / VideoCC RCG2 & additional VideoCC v2 / Iris33 verified offsets. */
#define GMSP_RCG_CMD_UPDATE             (1u << 0)
#define GMSP_RCG_CMD_ROOT_OFF           (1u << 31)
#define GMSP_RCG_CFG_DIV_MASK           0x1fu
#define GMSP_RCG_CFG_SRC_SHIFT          8u
#define GMSP_RCG_CFG_SRC_MASK           (0x7u << 8)
#define GMSP_RCG_CFG_MODE_MASK          (0x3u << 12)
#define GMSP_RCG_CFG_HW_CLK_CTRL        (1u << 20)
#define GMSP_RCG_CFG_MASK               (GMSP_RCG_CFG_DIV_MASK | GMSP_RCG_CFG_SRC_MASK | \
                                         GMSP_RCG_CFG_MODE_MASK | GMSP_RCG_CFG_HW_CLK_CTRL)
#define GMSP_RCG_CFG_XO_19M2            (0x1u | GMSP_RCG_CFG_HW_CLK_CTRL)

#define GMSP_VIDEOCC_PLL0_MODE          0x0000u /* videocc-pineapple.c:81  */
#define GMSP_VIDEOCC_PLL1_MODE          0x1000u /* videocc-pineapple.c:131 */
#define GMSP_VIDEOCC_MVS0_CFG_RCGR      0x8004u /* video_cc_mvs0_clk_src   */
#define GMSP_VIDEOCC_AHB_CMD_RCGR       0x8030u /* video_cc_ahb_clk_src    */
#define GMSP_VIDEOCC_MVS0C_CFG_GDSCR    0x8050u /* MVS0C CFG_GDSCR (+0x4)  */
#define GMSP_VIDEOCC_MVS0_CFG_GDSCR     0x80a8u /* MVS0  CFG_GDSCR (+0x4)  */
#define GMSP_VIDEOCC_AHB_CBCR           0x80f4u /* videocc-pineapple.c:693 */
#define GMSP_VIDEOCC_XO_CMD_RCGR        0x810cu /* video_cc_xo_clk_src     */
#define GMSP_VIDEOCC_XO_CBCR            0x8124u /* videocc-pineapple.c:694 */

/* Additional CamCC v2 (0x0ade0000) & Titan 880 read-only version offsets
 * (camcc-pineapple.c, cam_cpastop_hw.c, cam_cci_hwreg.h, cam_icp_v2_reg.h). */
#define GMSP_CAMCC_PLL0_MODE            0x00000u
#define GMSP_CAMCC_FAST_AHB_CMD_RCGR    0x10018u
#define GMSP_CAMCC_FAST_AHB_CFG_RCGR    0x1001cu
#define GMSP_CAMCC_SLOW_AHB_CMD_RCGR    0x10034u
#define GMSP_CAMCC_SLOW_AHB_CFG_RCGR    0x10038u
#define GMSP_CAMCC_ICP_CMD_RCGR         0x131a4u
#define GMSP_CAMCC_ICP_CFG_RCGR         0x131a8u
#define GMSP_CAMCC_CCI0_CMD_RCGR        0x131ccu
#define GMSP_CAMCC_CCI0_CFG_RCGR        0x131d0u
#define GMSP_CAM_CPAS_HW_CAPS           0x008u
#define GMSP_CAM_CCI_IRQ_STATUS_0       0xc0cu
#define GMSP_CAM_ICP_FW_VERSION         0x024u /* HFI_REG_FW_VERSION (GP[1]) */
#define GMSP_CAM_ICP_INIT_RESP          0x02cu /* HFI_REG_ICP_HOST_INIT_RESP */
#define GMSP_CAM_ICP_OB_IRQ_STATUS      0x20cu /* cam_icp_v2_1_hw_info       */

#define GMSP_IRIS_WRAP_HW_VERSION       0x0b0000u /* WRAPPER_BASE + 0x00   */

/* TLMM active pinmux constants for QUP1 SE0 I2C (runtime.dts:L1448-L1476). */
#define GMSP_TLMM_PULL_MASK             0x03u
#define GMSP_TLMM_PULL_UP               0x03u
#define GMSP_TLMM_DRV_SHIFT             6u
#define GMSP_TLMM_DRV_MASK              0x07u
#define GMSP_TLMM_IO_OUT_BIT            (1u << 1)
#define GMSP_TLMM_I2C_PULL_BIT          (1u << 13)
#define GMSP_TLMM_NFC_I2C_CFG_MASK      (GMSP_TLMM_PULL_MASK | \
                                         (GMSP_TLMM_MUX_MASK << GMSP_TLMM_MUX_SHIFT) | \
                                         (GMSP_TLMM_DRV_MASK << GMSP_TLMM_DRV_SHIFT) | \
                                         GMSP_TLMM_OE_BIT | GMSP_TLMM_I2C_PULL_BIT)
#define GMSP_TLMM_NFC_I2C_ACTIVE_CFG    (GMSP_TLMM_PULL_UP | \
                                         (GMSP_NFC_I2C_MUX << GMSP_TLMM_MUX_SHIFT))
#define GMSP_TLMM_GPIO_OD_CFG_MASK      (GMSP_TLMM_PULL_MASK | \
                                         (GMSP_TLMM_MUX_MASK << GMSP_TLMM_MUX_SHIFT) | \
                                         (GMSP_TLMM_DRV_MASK << GMSP_TLMM_DRV_SHIFT) | \
                                         GMSP_TLMM_OE_BIT)
#define GMSP_TLMM_GPIO_OD_IN_CFG        (GMSP_TLMM_PULL_UP)
#define GMSP_TLMM_GPIO_OD_LOW_CFG       (GMSP_TLMM_PULL_UP | GMSP_TLMM_OE_BIT)
/* GPIO push-pull output for non-TZ SN220T VEN (GPIO 34: func=0, no pull, 2mA, OE=1). */
#define GMSP_TLMM_GPIO_VEN_OUT_CFG      (GMSP_TLMM_OE_BIT)

/* Standard QUPv3 GENI I2C FIFO & control registers (i2c-msm-geni.c / geni-se.h). */
#define GMSP_GENI_FORCE_DEFAULT         0x020u
#define GMSP_GENI_OUTPUT_CTRL           0x024u
#define GMSP_GENI_CGC_CTRL              0x028u
#define GMSP_GENI_CLK_SEL               0x07cu
#define GMSP_GENI_BYTE_GRAN             0x254u
#define GMSP_GENI_TX_PACKING_CFG0       0x260u
#define GMSP_GENI_TX_PACKING_CFG1       0x264u
#define GMSP_GENI_I2C_TX_TRANS_LEN      0x26cu
#define GMSP_GENI_I2C_RX_TRANS_LEN      0x270u
#define GMSP_GENI_I2C_SCL_COUNTERS      0x278u
#define GMSP_GENI_RX_PACKING_CFG0       0x284u
#define GMSP_GENI_RX_PACKING_CFG1       0x288u
#define GMSP_GENI_M_CMD0                0x600u
#define GMSP_GENI_M_CMD_CTRL            0x604u
#define GMSP_GENI_M_IRQ_STATUS          0x610u
#define GMSP_GENI_M_IRQ_EN              0x614u
#define GMSP_GENI_M_IRQ_CLEAR           0x618u
#define GMSP_GENI_S_IRQ_EN              0x644u
#define GMSP_GENI_S_IRQ_CLEAR           0x648u
#define GMSP_GENI_TX_FIFO               0x700u
#define GMSP_GENI_RX_FIFO               0x780u
#define GMSP_GENI_TX_FIFO_STATUS        0x800u
#define GMSP_GENI_RX_FIFO_STATUS        0x804u
#define GMSP_GENI_TX_WATERMARK          0x80cu
#define GMSP_GENI_RX_WATERMARK          0x810u
#define GMSP_GENI_RX_RFR_WATERMARK      0x814u
#define GMSP_GENI_GSI_EVENT_EN          0xe18u
#define GMSP_GENI_SE_IRQ_EN             0xe1cu
#define GMSP_GENI_HW_PARAM_0            0xe24u
#define GMSP_GENI_HW_PARAM_1            0xe28u

#define GMSP_GENI_DEFAULT_IO_CTRL       0x7fu
#define GMSP_GENI_DEFAULT_CGC_EN        0x7fu
#define GMSP_GENI_FORCE_DEFAULT_BIT     (1u << 0)
#define GMSP_GENI_I2C_PACKING_CFG0      0x0007f8feu
#define GMSP_GENI_I2C_PACKING_CFG1      0x000ffefeu
/* Standard QUPv3 GENI I2C clk_map @ 19.2 MHz BI_TCXO (i2c-msm-geni.c:292-296). */
#define GMSP_QUP_I2C_100K_SER_CLK       ((7u << 4) | 1u)
#define GMSP_QUP_I2C_100K_SCL_CNT       ((10u << 20) | (12u << 10) | 26u)
#define GMSP_QUP_I2C_400K_SER_CLK       ((2u << 4) | 1u)
#define GMSP_QUP_I2C_400K_SCL_CNT       ((3u << 20) | (11u << 10) | 22u)

#define GMSP_GENI_M_OPCODE_SHFT         27u
#define GMSP_GENI_I2C_OP_WRITE          1u
#define GMSP_GENI_I2C_OP_READ           2u
#define GMSP_GENI_I2C_OP_STOP_ON_BUS    7u
#define GMSP_GENI_I2C_SLV_ADDR_SHFT     9u
#define GMSP_GENI_I2C_SLV_ADDR_MASK     0x7fu
#define GMSP_GENI_M_CMD_ABORT           (1u << 1)
#define GMSP_GENI_M_IRQ_CMD_DONE        (1u << 0)
#define GMSP_GENI_M_IRQ_CMD_OVERRUN     (1u << 1)
#define GMSP_GENI_M_IRQ_ILLEGAL_CMD     (1u << 2)
#define GMSP_GENI_M_IRQ_CMD_FAILURE     (1u << 3)
#define GMSP_GENI_M_IRQ_CMD_CANCEL      (1u << 4)
#define GMSP_GENI_M_IRQ_CMD_ABORT       (1u << 5)
#define GMSP_GENI_M_IRQ_GP_IRQ0         (1u << 9)
#define GMSP_GENI_M_IRQ_NACK            (1u << 10)
#define GMSP_GENI_M_IRQ_BUS_PROTO       (1u << 12)
#define GMSP_GENI_M_IRQ_ARB_LOST        (1u << 13)
#define GMSP_GENI_M_IRQ_RX_RD_ERR       (1u << 24)
#define GMSP_GENI_M_IRQ_RX_WR_ERR       (1u << 25)
#define GMSP_GENI_M_IRQ_RX_WM           (1u << 26)
#define GMSP_GENI_M_IRQ_RX_LAST         (1u << 27)
#define GMSP_GENI_M_IRQ_TX_RD_ERR       (1u << 28)
#define GMSP_GENI_M_IRQ_TX_WR_ERR       (1u << 29)
#define GMSP_GENI_M_IRQ_TX_WM           (1u << 30)
#define GMSP_GENI_M_IRQ_ERR_MASK        (GMSP_GENI_M_IRQ_CMD_OVERRUN | \
                                         GMSP_GENI_M_IRQ_ILLEGAL_CMD | \
                                         GMSP_GENI_M_IRQ_CMD_FAILURE | \
                                         GMSP_GENI_M_IRQ_GP_IRQ0 | \
                                         GMSP_GENI_M_IRQ_NACK | \
                                         GMSP_GENI_M_IRQ_BUS_PROTO | \
                                         GMSP_GENI_M_IRQ_ARB_LOST | \
                                         GMSP_GENI_M_IRQ_RX_RD_ERR | \
                                         GMSP_GENI_M_IRQ_RX_WR_ERR | \
                                         GMSP_GENI_M_IRQ_TX_RD_ERR | \
                                         GMSP_GENI_M_IRQ_TX_WR_ERR)
#define GMSP_GENI_M_IRQ_POLL_EN         (GMSP_GENI_M_IRQ_CMD_DONE | \
                                         GMSP_GENI_M_IRQ_CMD_CANCEL | \
                                         GMSP_GENI_M_IRQ_CMD_ABORT | \
                                         GMSP_GENI_M_IRQ_ERR_MASK | \
                                         GMSP_GENI_M_IRQ_RX_WM | \
                                         GMSP_GENI_M_IRQ_RX_LAST | \
                                         GMSP_GENI_M_IRQ_TX_WM)
#define GMSP_GENI_RX_FIFO_WC_MASK       0x01ffffffu
#define GMSP_GENI_DEFAULT_FIFO_DEPTH    16u

/* Bounded polling & timeout limits (all integer microseconds). */
#define GMSP_LIVE_CLK_POLL_ITERS        200u
#define GMSP_LIVE_GDSC_POLL_ITERS       200u
#define GMSP_LIVE_XFER_DEFAULT_US       15000u
#define GMSP_LIVE_XFER_MAX_US           50000u
#define GMSP_LIVE_IRQ_WAIT_DEFAULT_US   50000u
#define GMSP_LIVE_NTF_WAIT_DEFAULT_US   30000u
#define GMSP_LIVE_POLL_STEP_US          50u
#define GMSP_NFC_NCI_MAX_BYTES          32u
/* OnePlusOSS vendor/nxp/opensource/driver/nfc/common.h timing constants. */
#define GMSP_NFC_STANDBY_RETRIES        3u     /* MAX_RETRY_COUNT           */
#define GMSP_NFC_RETRY_WAIT_US          3000u  /* WRITE_RETRY_WAIT_TIME_US  */
#define GMSP_NFC_VEN_WAIT_US            20000u /* NFC_GPIO_SET_WAIT_TIME_US */
#define GMSP_NFC_RESET_SETTLE_US        10000u /* NCI_RESET_RESP_READ_DELAY */

/* Opt-in Camera probe step codes. */
#define GMSP_CAM_STEP_NONE              0u
#define GMSP_CAM_STEP_GCC_CLK           1u
#define GMSP_CAM_STEP_CAMCC             2u
#define GMSP_CAM_STEP_TITAN_GDSC        3u
#define GMSP_CAM_STEP_CPAS_CLK          4u
#define GMSP_CAM_STEP_CPAS_MMIO         5u

/* Opt-in NFC probe step & transport codes. */
#define GMSP_NFC_STEP_NONE              0u
#define GMSP_NFC_STEP_CLOCK             1u
#define GMSP_NFC_STEP_SE_CHECK          2u
#define GMSP_NFC_STEP_VEN_OFF           3u
#define GMSP_NFC_STEP_PINMUX            4u
#define GMSP_NFC_STEP_BUS_IDLE          5u
#define GMSP_NFC_STEP_NCI_TX            6u
#define GMSP_NFC_STEP_NCI_RX            7u

#define GMSP_NFC_XPORT_NONE             0u
#define GMSP_NFC_XPORT_GENI_FIFO        1u
#define GMSP_NFC_XPORT_GPIO_OD          2u

/* Opt-in VPU probe step codes. */
#define GMSP_VPU_STEP_NONE              0u
#define GMSP_VPU_STEP_GCC_CLK           1u
#define GMSP_VPU_STEP_VIDEOCC           2u
#define GMSP_VPU_STEP_MVS0C_GDSC        3u
#define GMSP_VPU_STEP_MVS0C_CLK         4u
#define GMSP_VPU_STEP_IRIS_MMIO         5u

/* Separate RW MMIO callback table used ONLY by opt-in platform.nfc.probe and
 * platform.vpu.probe. Never passed to read-only platform.media.status! */
struct gmsp_live_io {
    void *cookie;
    int (*read32)(void *cookie, unsigned space, uint32_t offset, uint32_t *value);
    int (*write32)(void *cookie, unsigned space, uint32_t offset, uint32_t value);
    int (*delay_us)(void *cookie, uint32_t us);
};

struct gmsp_nfc_probe_cfg {
    uint32_t xfer_timeout_us;
    uint32_t irq_timeout_us;
    uint8_t use_400khz;
    uint8_t allow_gpio_od_fallback;
    uint8_t restore_state;
    uint8_t allow_ven_reset;
    uint8_t max_standby_retries;
    uint8_t _pad[3];
};

struct gmsp_nfc_probe_result {
    int32_t rc;
    uint32_t step_failed;
    uint32_t transport;
    uint32_t s0_cbcr_before;
    uint32_t s0_cbcr_after;
    uint32_t vote1_before;
    uint32_t vote1_after;
    uint32_t qup_hw_ver;
    uint32_t se_fw_rev;
    uint32_t se_if_disable;
    uint32_t se_ios_before;
    uint32_t se_ios_after;
    uint32_t last_m_irq;
    uint32_t writes_gcc;
    uint32_t writes_tlmm;
    uint32_t writes_se0;
    uint32_t aborts_issued;
    uint32_t ven_cfg_before;
    uint32_t clkreq_cfg;
    uint32_t vbat_cfg;
    uint8_t rsp[GMSP_NFC_NCI_MAX_BYTES];
    uint8_t ntf[GMSP_NFC_NCI_MAX_BYTES];
    uint8_t rsp_len;
    uint8_t ntf_len;
    uint8_t se_proto;
    uint8_t se_fw_ver;
    uint8_t se_fifo_depth;
    uint8_t clk_voted_s0;
    uint8_t clk_cfg_changed;
    uint8_t pinmux_changed;
    uint8_t ven_high;
    uint8_t irq_before;
    uint8_t irq_after_tx;
    uint8_t i2c_acked;
    uint8_t nci_rsp_ok;
    uint8_t nci_ntf_ok;
    uint8_t nci_version;
    uint8_t nxp_mfg_id;
    uint8_t restore_failed;
    uint8_t tx_attempts;
    uint8_t ven_toggled;
    uint8_t clkreq_high;
    uint8_t vbat_high;
    uint8_t _pad[3];
};

struct gmsp_cam_probe_cfg {
    uint8_t try_titan_top_enable;
    uint8_t probe_icp;
    uint8_t probe_cci0;
    uint8_t restore_state;
};

struct gmsp_cam_probe_result {
    int32_t rc;
    uint32_t step_failed;
    uint32_t cam_ahb_before;
    uint32_t cam_ahb_after;
    uint32_t cam_xo_before;
    uint32_t cam_hf_axi_before;
    uint32_t cam_sf_axi_before;
    uint32_t pll0_mode;
    uint32_t titan_gdscr_before;
    uint32_t titan_gdscr_after;
    uint32_t bps_gdscr;
    uint32_t ipe0_gdscr;
    uint32_t ife0_gdscr;
    uint32_t cpas_ahb_cbcr;
    uint32_t core_ahb_cbcr;
    uint32_t icp_ahb_cbcr;
    uint32_t icp_clk_cbcr;
    uint32_t cci0_cbcr;
    uint32_t cpas_cam_ver;
    uint32_t cpas_hw_ver;
    uint32_t cpas_hw_caps;
    uint32_t icp_fw_ver;
    uint32_t icp_init_resp;
    uint32_t icp_dbg_status;
    uint32_t icp_irq_status;
    uint32_t cci0_hw_ver;
    uint32_t cci0_irq_status0;
    uint32_t writes_gcc;
    uint32_t writes_camcc;
    uint32_t writes_cam_hw; /* invariant: ALWAYS 0 */
    uint32_t writes_tlmm;   /* invariant: ALWAYS 0 */
    uint8_t camcc_probed;
    uint8_t titan_gdsc_on;
    uint8_t titan_uncollapsed;
    uint8_t titan_requires_rpmh;
    uint8_t cpas_clk_on;
    uint8_t cpas_probed;
    uint8_t icp_clk_on;
    uint8_t icp_probed;
    uint8_t cci0_clk_on;
    uint8_t cci0_probed;
    uint8_t restore_failed;
    uint8_t _pad;
};

struct gmsp_cam_power_lease {
    uint32_t orig_cam_ahb;
    uint32_t orig_cam_xo;
    uint32_t orig_cam_hf_axi;
    uint32_t orig_cam_sf_axi;
    uint32_t orig_titan_gdscr;
    uint32_t orig_cpas_ahb;
    uint32_t orig_core_ahb;
    uint32_t orig_icp_ahb;
    uint32_t orig_icp_clk;
    uint32_t orig_slow_cmd;
    uint32_t orig_slow_cfg;
    uint32_t orig_fast_cmd;
    uint32_t orig_fast_cfg;
    uint32_t orig_icp_cmd;
    uint32_t orig_icp_cfg;
    uint32_t orig_camnoc_cmd;
    uint32_t orig_camnoc_cfg;
    uint32_t orig_camnoc_rt;
    uint32_t orig_camnoc_nrt;
    uint32_t orig_cpas_fast_ahb;
    uint32_t orig_camnoc_dcd_xo;
    uint32_t orig_camnoc_xo;
    uint32_t orig_qdss_debug_xo;
    uint32_t orig_gdsc_clk;
    uint32_t orig_drv_xo;
    uint32_t orig_drv_ahb;
    uint32_t titan_gdscr_on;
    uint32_t icp_ahb_on;
    uint32_t icp_clk_on;
    uint32_t camnoc_nrt_on;
    uint32_t writes_gcc;
    uint32_t writes_camcc;
    uint8_t active;
    uint8_t voted_cam_ahb;
    uint8_t voted_cam_xo;
    uint8_t voted_cam_hf_axi;
    uint8_t voted_cam_sf_axi;
    uint8_t titan_uncollapsed;
    uint8_t changed_slow_rcg;
    uint8_t changed_fast_rcg;
    uint8_t changed_icp_rcg;
    uint8_t changed_camnoc_rcg;
    uint8_t voted_cpas_ahb;
    uint8_t voted_cpas_fast_ahb;
    uint8_t voted_core_ahb;
    uint8_t voted_icp_ahb;
    uint8_t voted_icp_clk;
    uint8_t voted_camnoc_rt;
    uint8_t voted_camnoc_nrt;
    uint8_t voted_extra_mask;
    uint8_t restore_failed;
    uint8_t _pad[1];
};

struct gmsp_vpu_power_lease {
    uint32_t orig_vid_ahb;
    uint32_t orig_vid_xo;
    uint32_t orig_vid_axi0;
    uint32_t orig_vcc_ahb;
    uint32_t orig_vcc_xo;
    uint32_t orig_mvs0c_gdscr;
    uint32_t orig_mvs0c_cbcr;
    uint32_t ro_mvs0_gdscr;
    uint32_t ro_mvs0_cbcr;
    uint32_t ro_xo_clk_cbcr;
    uint32_t mvs0_gdscr_on;
    uint32_t mvs0_cbcr_on;
    uint32_t orig_mvs0_cmd;
    uint32_t orig_mvs0_cfg;
    uint32_t writes_gcc;
    uint32_t writes_videocc;
    uint8_t active;
    uint8_t voted_vid_ahb;
    uint8_t voted_vid_xo;
    uint8_t voted_vid_axi0;
    uint8_t voted_vcc_ahb;
    uint8_t voted_vcc_xo;
    uint8_t mvs0c_uncollapsed;
    uint8_t changed_mvs0_rcg;
    uint8_t voted_mvs0c_clk;
    uint8_t mvs0_active;
    uint8_t mvs0_uncollapsed;
    uint8_t voted_mvs0_clk;
    uint8_t mvs0_gdsc_on;
    uint8_t mvs0_clk_on;
    uint8_t restore_failed;
    uint8_t _pad;
};

struct gmsp_vpu_probe_cfg {
    uint8_t try_mvs0c_enable;
    uint8_t restore_state;
    uint8_t _pad[2];
};

struct gmsp_vpu_probe_result {
    int32_t rc;
    uint32_t step_failed;
    uint32_t vid_ahb_before;
    uint32_t vid_ahb_after;
    uint32_t vid_xo_before;
    uint32_t vid_axi0_before;
    uint32_t pll0_mode;
    uint32_t pll1_mode;
    uint32_t vcc_ahb_cbcr;
    uint32_t vcc_xo_cbcr;
    uint32_t mvs0c_gdscr_before;
    uint32_t mvs0c_gdscr_after;
    uint32_t mvs0c_cfg_gdscr;
    uint32_t mvs0c_cbcr;
    uint32_t mvs0_gdscr;
    uint32_t mvs0_cfg_gdscr;
    uint32_t mvs0_cbcr;
    uint32_t mvs0_cmd_rcgr;
    uint32_t mvs0_cfg_rcgr;
    uint32_t mvs1c_gdscr;
    uint32_t mvs1_gdscr;
    uint32_t iris_hw_version;
    uint32_t iris_ctrl_init;
    uint32_t iris_ctrl_status;
    uint32_t iris_qtbl_info;
    uint32_t iris_wrap_intr_status;
    uint32_t iris_wrap_core_pwr;
    uint32_t iris_wrap_core_clk;
    uint32_t iris_wrap_tz_cpu;
    uint32_t iris_aon_lpi;
    uint32_t iris_vcodec_idle0;
    uint32_t writes_gcc;
    uint32_t writes_videocc;
    uint32_t writes_iris; /* invariant: ALWAYS 0 */
    uint16_t hw_minor;
    uint16_t hw_step;
    uint8_t hw_major;
    uint8_t videocc_probed;
    uint8_t mvs0c_gdsc_on;
    uint8_t mvs0c_uncollapsed;
    uint8_t mvs0c_requires_rpmh;
    uint8_t mvs0c_clk_on;
    uint8_t iris_probed;
    uint8_t iris_core_probed;
    uint8_t restore_failed;
    uint8_t _pad[3];
};

static inline void gmsp_nfc_probe_default_cfg(struct gmsp_nfc_probe_cfg *cfg)
{
    if (!cfg) {
        return;
    }
    gmsp_zero(cfg, sizeof(*cfg));
    cfg->xfer_timeout_us = GMSP_LIVE_XFER_DEFAULT_US;
    cfg->irq_timeout_us = GMSP_LIVE_IRQ_WAIT_DEFAULT_US;
    cfg->use_400khz = 0u;
    cfg->allow_gpio_od_fallback = 1u;
    cfg->restore_state = 1u;
    cfg->allow_ven_reset = 1u;
    cfg->max_standby_retries = (uint8_t)GMSP_NFC_STANDBY_RETRIES;
}

static inline void gmsp_cam_probe_default_cfg(struct gmsp_cam_probe_cfg *cfg)
{
    if (!cfg) {
        return;
    }
    gmsp_zero(cfg, sizeof(*cfg));
    cfg->try_titan_top_enable = 1u;
    cfg->probe_icp = 1u;
    cfg->probe_cci0 = 1u;
    cfg->restore_state = 1u;
}

static inline void gmsp_vpu_probe_default_cfg(struct gmsp_vpu_probe_cfg *cfg)
{
    if (!cfg) {
        return;
    }
    gmsp_zero(cfg, sizeof(*cfg));
    cfg->try_mvs0c_enable = 1u;
    cfg->restore_state = 1u;
}

static inline int gmsp_pin_is_egpio_remote(uint32_t cfg)
{
    return (cfg & GMSP_TLMM_EGPIO_PRESENT_BIT) != 0u &&
           (cfg & GMSP_TLMM_EGPIO_APPS_BIT) == 0u;
}

static inline int gmsp_live_rd32(const struct gmsp_live_io *io,
    unsigned space, uint32_t offset, uint32_t *val_out)
{
    int rc;
    uint32_t v = 0xffffffffu;
    if (!io || !io->read32 || !val_out) {
        return GMSP_E_ARG;
    }
    rc = gmsp_validate_mmio_access(space, offset);
    if (rc != GMSP_OK) {
        return rc;
    }
    if (io->read32(io->cookie, space, offset, &v) != 0) {
        return GMSP_E_IO;
    }
    *val_out = v;
    return GMSP_OK;
}

static inline int gmsp_live_wr32(const struct gmsp_live_io *io,
    unsigned space, uint32_t offset, uint32_t value, uint32_t *counter)
{
    int rc;
    if (!io || !io->write32) {
        return GMSP_E_ARG;
    }
    rc = gmsp_validate_mmio_access(space, offset);
    if (rc != GMSP_OK) {
        return rc;
    }
    if (io->write32(io->cookie, space, offset, value) != 0) {
        return GMSP_E_IO;
    }
    if (counter) {
        (*counter)++;
    }
    return GMSP_OK;
}

static inline void gmsp_live_delay_us(const struct gmsp_live_io *io, uint32_t us)
{
    if (io && io->delay_us && us > 0u) {
        (void)io->delay_us(io->cookie, us);
    }
}

/* Bounded GENI SE0 master abort + stretched-bus STOP cleanup. */
static inline int gmsp_nfc_geni_abort(const struct gmsp_live_io *io,
    uint32_t *writes_se0, uint32_t *aborts)
{
    uint32_t st = 0u;
    uint32_t ios = 0u;
    uint32_t irq = 0u;
    unsigned i;
    int active = 0;

    if (gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_STATUS, &st) != GMSP_OK ||
        st == 0xffffffffu) {
        return GMSP_E_IO;
    }
    if ((st & GMSP_GENI_STATUS_ACTIVE) != 0u) {
        active = 1;
        if (aborts) {
            (*aborts)++;
        }
        if (gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_CMD_CTRL,
                GMSP_GENI_M_CMD_ABORT, writes_se0) != GMSP_OK) {
            return GMSP_E_IO;
        }
        for (i = 0u; i < 400u; i++) {
            if (gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_STATUS, &st) != GMSP_OK ||
                st == 0xffffffffu) {
                return GMSP_E_IO;
            }
            if ((st & GMSP_GENI_STATUS_ACTIVE) == 0u) {
                active = 0;
                break;
            }
            gmsp_live_delay_us(io, 10u);
        }
    }
    (void)gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_IRQ_CLEAR, 0xffffffffu, writes_se0);
    if (active) {
        return GMSP_E_TIMEOUT;
    }
    if (gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_IOS, &ios) == GMSP_OK &&
        ios != 0xffffffffu && (ios & GMSP_GENI_IOS_IDLE_HIGH) != GMSP_GENI_IOS_IDLE_HIGH) {
        if (gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_CMD0,
                GMSP_GENI_I2C_OP_STOP_ON_BUS << GMSP_GENI_M_OPCODE_SHFT, writes_se0) == GMSP_OK) {
            for (i = 0u; i < 100u; i++) {
                if (gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_IRQ_STATUS, &irq) != GMSP_OK) {
                    break;
                }
                if ((irq & (GMSP_GENI_M_IRQ_CMD_DONE | GMSP_GENI_M_IRQ_CMD_ABORT |
                            GMSP_GENI_M_IRQ_ERR_MASK)) != 0u) {
                    break;
                }
                gmsp_live_delay_us(io, 10u);
            }
            (void)gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_IRQ_CLEAR, 0xffffffffu, writes_se0);
        }
    }
    return GMSP_OK;
}

static inline int gmsp_nfc_classify_irq_err(uint32_t m_irq)
{
    if ((m_irq & GMSP_GENI_M_IRQ_NACK) != 0u) {
        return GMSP_E_NACK;
    }
    if ((m_irq & (GMSP_GENI_M_IRQ_BUS_PROTO | GMSP_GENI_M_IRQ_ARB_LOST)) != 0u) {
        return GMSP_E_BUS;
    }
    return GMSP_E_IO;
}

/* Native GENI SE0 FIFO raw I2C write (1..32 bytes, STOP at end). */
static inline int gmsp_nfc_geni_i2c_write(const struct gmsp_live_io *io,
    uint8_t addr7, const uint8_t *tx_buf, uint32_t tx_len,
    uint32_t timeout_us, uint32_t *last_m_irq, uint32_t *writes_se0, uint32_t *aborts)
{
    uint32_t st = 0u;
    uint32_t m_irq_acc = 0u;
    uint32_t stat = 0u;
    uint32_t max_ticks;
    uint32_t tick;
    uint32_t m_param;
    uint32_t i;
    int done = 0;

    if (last_m_irq) {
        *last_m_irq = 0u;
    }
    if (!tx_buf || tx_len == 0u || tx_len > GMSP_NFC_NCI_MAX_BYTES ||
        addr7 > GMSP_GENI_I2C_SLV_ADDR_MASK) {
        return GMSP_E_ARG;
    }
    if (timeout_us == 0u || timeout_us > GMSP_LIVE_XFER_MAX_US) {
        timeout_us = GMSP_LIVE_XFER_DEFAULT_US;
    }
    max_ticks = (timeout_us + GMSP_LIVE_POLL_STEP_US - 1u) / GMSP_LIVE_POLL_STEP_US;
    if (gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_STATUS, &st) != GMSP_OK ||
        st == 0xffffffffu) {
        return GMSP_E_IO;
    }
    if ((st & GMSP_GENI_STATUS_ACTIVE) != 0u) {
        return GMSP_E_BUS;
    }
    m_param = ((uint32_t)addr7 & GMSP_GENI_I2C_SLV_ADDR_MASK) << GMSP_GENI_I2C_SLV_ADDR_SHFT;
    if (gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_IRQ_CLEAR, 0xffffffffu, writes_se0) != GMSP_OK ||
        gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_I2C_TX_TRANS_LEN, tx_len, writes_se0) != GMSP_OK ||
        gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_CMD0,
            (GMSP_GENI_I2C_OP_WRITE << GMSP_GENI_M_OPCODE_SHFT) | m_param, writes_se0) != GMSP_OK) {
        (void)gmsp_nfc_geni_abort(io, writes_se0, aborts);
        return GMSP_E_IO;
    }
    for (i = 0u; i < tx_len; i += 4u) {
        uint32_t word = 0u;
        uint32_t b;
        for (b = 0u; b < 4u && (i + b) < tx_len; b++) {
            word |= ((uint32_t)tx_buf[i + b]) << (b * 8u);
        }
        if (gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_TX_FIFO, word, writes_se0) != GMSP_OK) {
            (void)gmsp_nfc_geni_abort(io, writes_se0, aborts);
            return GMSP_E_IO;
        }
    }
    for (tick = 0u; tick < max_ticks; tick++) {
        if (gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_IRQ_STATUS, &stat) != GMSP_OK ||
            stat == 0xffffffffu) {
            (void)gmsp_nfc_geni_abort(io, writes_se0, aborts);
            return GMSP_E_IO;
        }
        if (stat != 0u) {
            m_irq_acc |= stat;
            (void)gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_IRQ_CLEAR, stat, writes_se0);
            if ((stat & GMSP_GENI_M_IRQ_CMD_DONE) != 0u) {
                done = 1;
                break;
            }
            if ((stat & (GMSP_GENI_M_IRQ_ERR_MASK | GMSP_GENI_M_IRQ_CMD_ABORT)) != 0u) {
                break;
            }
        }
        gmsp_live_delay_us(io, GMSP_LIVE_POLL_STEP_US);
    }
    if (last_m_irq) {
        *last_m_irq = m_irq_acc;
    }
    if ((m_irq_acc & GMSP_GENI_M_IRQ_ERR_MASK) != 0u) {
        if (!done) {
            (void)gmsp_nfc_geni_abort(io, writes_se0, aborts);
        }
        return gmsp_nfc_classify_irq_err(m_irq_acc);
    }
    if (!done) {
        (void)gmsp_nfc_geni_abort(io, writes_se0, aborts);
        return GMSP_E_TIMEOUT;
    }
    return GMSP_OK;
}

/* Native GENI SE0 FIFO raw I2C read (1..32 bytes, STOP at end). */
static inline int gmsp_nfc_geni_i2c_read(const struct gmsp_live_io *io,
    uint8_t addr7, uint8_t *rx_buf, uint32_t rx_len, uint8_t fifo_depth,
    uint32_t timeout_us, uint32_t *last_m_irq, uint32_t *writes_se0, uint32_t *aborts)
{
    uint32_t st = 0u;
    uint32_t m_irq_acc = 0u;
    uint32_t stat = 0u;
    uint32_t rx_st = 0u;
    uint32_t word = 0u;
    uint32_t rxcnt;
    uint32_t got = 0u;
    uint32_t max_ticks;
    uint32_t tick;
    uint32_t m_param;
    uint32_t w;
    unsigned b;
    int done = 0;

    if (last_m_irq) {
        *last_m_irq = 0u;
    }
    if (!rx_buf || rx_len == 0u || rx_len > GMSP_NFC_NCI_MAX_BYTES ||
        addr7 > GMSP_GENI_I2C_SLV_ADDR_MASK) {
        return GMSP_E_ARG;
    }
    if (fifo_depth < 4u || fifo_depth > 64u) {
        fifo_depth = GMSP_GENI_DEFAULT_FIFO_DEPTH;
    }
    if (timeout_us == 0u || timeout_us > GMSP_LIVE_XFER_MAX_US) {
        timeout_us = GMSP_LIVE_XFER_DEFAULT_US;
    }
    max_ticks = (timeout_us + GMSP_LIVE_POLL_STEP_US - 1u) / GMSP_LIVE_POLL_STEP_US;
    if (gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_STATUS, &st) != GMSP_OK ||
        st == 0xffffffffu) {
        return GMSP_E_IO;
    }
    if ((st & GMSP_GENI_STATUS_ACTIVE) != 0u) {
        return GMSP_E_BUS;
    }
    m_param = ((uint32_t)addr7 & GMSP_GENI_I2C_SLV_ADDR_MASK) << GMSP_GENI_I2C_SLV_ADDR_SHFT;
    if (gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_IRQ_CLEAR, 0xffffffffu, writes_se0) != GMSP_OK ||
        gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_I2C_RX_TRANS_LEN, rx_len, writes_se0) != GMSP_OK ||
        gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_CMD0,
            (GMSP_GENI_I2C_OP_READ << GMSP_GENI_M_OPCODE_SHFT) | m_param, writes_se0) != GMSP_OK) {
        (void)gmsp_nfc_geni_abort(io, writes_se0, aborts);
        return GMSP_E_IO;
    }
    for (tick = 0u; tick < max_ticks; tick++) {
        if (gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_IRQ_STATUS, &stat) != GMSP_OK ||
            stat == 0xffffffffu ||
            gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_RX_FIFO_STATUS, &rx_st) != GMSP_OK ||
            rx_st == 0xffffffffu) {
            (void)gmsp_nfc_geni_abort(io, writes_se0, aborts);
            return GMSP_E_IO;
        }
        rxcnt = rx_st & GMSP_GENI_RX_FIFO_WC_MASK;
        if (rxcnt > (uint32_t)fifo_depth) {
            (void)gmsp_nfc_geni_abort(io, writes_se0, aborts);
            return GMSP_E_IO;
        }
        for (w = 0u; w < rxcnt; w++) {
            if (gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_RX_FIFO, &word) != GMSP_OK) {
                (void)gmsp_nfc_geni_abort(io, writes_se0, aborts);
                return GMSP_E_IO;
            }
            for (b = 0u; b < 4u && got < rx_len; b++) {
                rx_buf[got++] = (uint8_t)((word >> (b * 8u)) & 0xffu);
            }
        }
        if (stat != 0u) {
            m_irq_acc |= stat;
            (void)gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_IRQ_CLEAR, stat, writes_se0);
            if ((stat & GMSP_GENI_M_IRQ_CMD_DONE) != 0u) {
                done = 1;
                break;
            }
            if ((stat & (GMSP_GENI_M_IRQ_ERR_MASK | GMSP_GENI_M_IRQ_CMD_ABORT)) != 0u) {
                break;
            }
        }
        gmsp_live_delay_us(io, GMSP_LIVE_POLL_STEP_US);
    }
    if (done && (m_irq_acc & GMSP_GENI_M_IRQ_ERR_MASK) == 0u && got < rx_len) {
        if (gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_RX_FIFO_STATUS, &rx_st) == GMSP_OK &&
            rx_st != 0xffffffffu) {
            rxcnt = rx_st & GMSP_GENI_RX_FIFO_WC_MASK;
            if (rxcnt <= (uint32_t)fifo_depth) {
                for (w = 0u; w < rxcnt; w++) {
                    if (gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_RX_FIFO, &word) != GMSP_OK) {
                        break;
                    }
                    for (b = 0u; b < 4u && got < rx_len; b++) {
                        rx_buf[got++] = (uint8_t)((word >> (b * 8u)) & 0xffu);
                    }
                }
            }
        }
    }
    if (last_m_irq) {
        *last_m_irq = m_irq_acc;
    }
    if ((m_irq_acc & GMSP_GENI_M_IRQ_ERR_MASK) != 0u) {
        if (!done) {
            (void)gmsp_nfc_geni_abort(io, writes_se0, aborts);
        }
        return gmsp_nfc_classify_irq_err(m_irq_acc);
    }
    if (!done) {
        (void)gmsp_nfc_geni_abort(io, writes_se0, aborts);
        return GMSP_E_TIMEOUT;
    }
    return (got == rx_len) ? GMSP_OK : GMSP_E_IO;
}

/* Strictly open-drain TLMM GPIO-I2C bitbang fallback for GPIO 32 (SDA) / 33 (SCL)
 * used ONLY if QUP1 SE0 reports GPI-DMA-only mode (GENI_IF_DISABLE_RO bit0 == 1).
 * Invariant: OUT bit is ALWAYS 0; lines are pulled LOW via OE=1 and released HIGH
 * via OE=0 (never push-pull driven high). */
struct gmsp_od_i2c_pins {
    uint32_t sda_base_cfg;
    uint32_t scl_base_cfg;
    uint32_t *writes_tlmm;
};

static inline int gmsp_od_set_line(const struct gmsp_live_io *io, uint32_t gpio,
    uint32_t base_cfg, int high, uint32_t *writes_tlmm)
{
    uint32_t off = gpio * GMSP_TLMM_STRIDE + GMSP_TLMM_CFG_OFF;
    uint32_t cfg = (base_cfg & ~GMSP_TLMM_GPIO_OD_CFG_MASK) |
                   (high ? GMSP_TLMM_GPIO_OD_IN_CFG : GMSP_TLMM_GPIO_OD_LOW_CFG);
    return gmsp_live_wr32(io, GMSP_SPACE_TLMM, off, cfg, writes_tlmm);
}

static inline int gmsp_od_get_line(const struct gmsp_live_io *io, uint32_t gpio, uint8_t *lvl)
{
    uint32_t v = 0xffffffffu;
    if (gmsp_live_rd32(io, GMSP_SPACE_TLMM, gpio * GMSP_TLMM_STRIDE + GMSP_TLMM_IO_OFF, &v) != GMSP_OK ||
        v == 0xffffffffu) {
        return GMSP_E_IO;
    }
    *lvl = (uint8_t)(v & 1u);
    return GMSP_OK;
}

static inline int gmsp_od_scl_high_wait(const struct gmsp_live_io *io,
    const struct gmsp_od_i2c_pins *p)
{
    uint8_t scl = 0u;
    unsigned i;
    if (gmsp_od_set_line(io, GMSP_NFC_GPIO_SCL, p->scl_base_cfg, 1, p->writes_tlmm) != GMSP_OK) {
        return GMSP_E_IO;
    }
    for (i = 0u; i < 200u; i++) {
        if (gmsp_od_get_line(io, GMSP_NFC_GPIO_SCL, &scl) != GMSP_OK) {
            return GMSP_E_IO;
        }
        if (scl != 0u) {
            return GMSP_OK;
        }
        gmsp_live_delay_us(io, 5u);
    }
    return GMSP_E_TIMEOUT;
}

static inline int gmsp_od_start(const struct gmsp_live_io *io, const struct gmsp_od_i2c_pins *p)
{
    if (gmsp_od_set_line(io, GMSP_NFC_GPIO_SDA, p->sda_base_cfg, 1, p->writes_tlmm) != GMSP_OK ||
        gmsp_od_scl_high_wait(io, p) != GMSP_OK) {
        return GMSP_E_BUS;
    }
    gmsp_live_delay_us(io, 5u);
    if (gmsp_od_set_line(io, GMSP_NFC_GPIO_SDA, p->sda_base_cfg, 0, p->writes_tlmm) != GMSP_OK) {
        return GMSP_E_IO;
    }
    gmsp_live_delay_us(io, 5u);
    return gmsp_od_set_line(io, GMSP_NFC_GPIO_SCL, p->scl_base_cfg, 0, p->writes_tlmm);
}

static inline void gmsp_od_stop(const struct gmsp_live_io *io, const struct gmsp_od_i2c_pins *p)
{
    (void)gmsp_od_set_line(io, GMSP_NFC_GPIO_SDA, p->sda_base_cfg, 0, p->writes_tlmm);
    gmsp_live_delay_us(io, 5u);
    (void)gmsp_od_scl_high_wait(io, p);
    gmsp_live_delay_us(io, 5u);
    (void)gmsp_od_set_line(io, GMSP_NFC_GPIO_SDA, p->sda_base_cfg, 1, p->writes_tlmm);
    gmsp_live_delay_us(io, 5u);
}

static inline int gmsp_od_tx_byte(const struct gmsp_live_io *io,
    const struct gmsp_od_i2c_pins *p, uint8_t byte, uint8_t *acked)
{
    unsigned bit;
    uint8_t sda = 1u;
    for (bit = 0u; bit < 8u; bit++) {
        int val = ((byte & (uint8_t)(0x80u >> bit)) != 0u) ? 1 : 0;
        if (gmsp_od_set_line(io, GMSP_NFC_GPIO_SDA, p->sda_base_cfg, val, p->writes_tlmm) != GMSP_OK) {
            return GMSP_E_IO;
        }
        gmsp_live_delay_us(io, 5u);
        if (gmsp_od_scl_high_wait(io, p) != GMSP_OK) {
            return GMSP_E_TIMEOUT;
        }
        gmsp_live_delay_us(io, 5u);
        if (gmsp_od_set_line(io, GMSP_NFC_GPIO_SCL, p->scl_base_cfg, 0, p->writes_tlmm) != GMSP_OK) {
            return GMSP_E_IO;
        }
    }
    if (gmsp_od_set_line(io, GMSP_NFC_GPIO_SDA, p->sda_base_cfg, 1, p->writes_tlmm) != GMSP_OK) {
        return GMSP_E_IO;
    }
    gmsp_live_delay_us(io, 5u);
    if (gmsp_od_scl_high_wait(io, p) != GMSP_OK) {
        return GMSP_E_TIMEOUT;
    }
    if (gmsp_od_get_line(io, GMSP_NFC_GPIO_SDA, &sda) != GMSP_OK) {
        return GMSP_E_IO;
    }
    gmsp_live_delay_us(io, 5u);
    if (gmsp_od_set_line(io, GMSP_NFC_GPIO_SCL, p->scl_base_cfg, 0, p->writes_tlmm) != GMSP_OK) {
        return GMSP_E_IO;
    }
    *acked = (uint8_t)(sda == 0u);
    return GMSP_OK;
}

static inline int gmsp_od_rx_byte(const struct gmsp_live_io *io,
    const struct gmsp_od_i2c_pins *p, int send_ack, uint8_t *out)
{
    unsigned bit;
    uint8_t acc = 0u;
    uint8_t sda = 0u;
    if (gmsp_od_set_line(io, GMSP_NFC_GPIO_SDA, p->sda_base_cfg, 1, p->writes_tlmm) != GMSP_OK) {
        return GMSP_E_IO;
    }
    for (bit = 0u; bit < 8u; bit++) {
        gmsp_live_delay_us(io, 5u);
        if (gmsp_od_scl_high_wait(io, p) != GMSP_OK) {
            return GMSP_E_TIMEOUT;
        }
        if (gmsp_od_get_line(io, GMSP_NFC_GPIO_SDA, &sda) != GMSP_OK) {
            return GMSP_E_IO;
        }
        acc = (uint8_t)(((uint32_t)acc << 1) | ((uint32_t)sda & 1u));
        gmsp_live_delay_us(io, 5u);
        if (gmsp_od_set_line(io, GMSP_NFC_GPIO_SCL, p->scl_base_cfg, 0, p->writes_tlmm) != GMSP_OK) {
            return GMSP_E_IO;
        }
    }
    if (gmsp_od_set_line(io, GMSP_NFC_GPIO_SDA, p->sda_base_cfg, send_ack ? 0 : 1, p->writes_tlmm) != GMSP_OK) {
        return GMSP_E_IO;
    }
    gmsp_live_delay_us(io, 5u);
    if (gmsp_od_scl_high_wait(io, p) != GMSP_OK) {
        return GMSP_E_TIMEOUT;
    }
    gmsp_live_delay_us(io, 5u);
    if (gmsp_od_set_line(io, GMSP_NFC_GPIO_SCL, p->scl_base_cfg, 0, p->writes_tlmm) != GMSP_OK ||
        gmsp_od_set_line(io, GMSP_NFC_GPIO_SDA, p->sda_base_cfg, 1, p->writes_tlmm) != GMSP_OK) {
        return GMSP_E_IO;
    }
    *out = acc;
    return GMSP_OK;
}

static inline int gmsp_od_i2c_write(const struct gmsp_live_io *io,
    const struct gmsp_od_i2c_pins *p, uint8_t addr7, const uint8_t *buf, uint32_t len)
{
    uint8_t ack = 0u;
    uint32_t i;
    int rc = gmsp_od_start(io, p);
    if (rc != GMSP_OK) {
        gmsp_od_stop(io, p);
        return rc;
    }
    rc = gmsp_od_tx_byte(io, p, (uint8_t)(((uint32_t)addr7 << 1) | 0u), &ack);
    if (rc != GMSP_OK || !ack) {
        gmsp_od_stop(io, p);
        return (rc == GMSP_OK) ? GMSP_E_NACK : rc;
    }
    for (i = 0u; i < len; i++) {
        rc = gmsp_od_tx_byte(io, p, buf[i], &ack);
        if (rc != GMSP_OK || !ack) {
            gmsp_od_stop(io, p);
            return (rc == GMSP_OK) ? GMSP_E_NACK : rc;
        }
    }
    gmsp_od_stop(io, p);
    return GMSP_OK;
}

static inline int gmsp_od_i2c_read(const struct gmsp_live_io *io,
    const struct gmsp_od_i2c_pins *p, uint8_t addr7, uint8_t *buf, uint32_t len)
{
    uint8_t ack = 0u;
    uint32_t i;
    int rc = gmsp_od_start(io, p);
    if (rc != GMSP_OK) {
        gmsp_od_stop(io, p);
        return rc;
    }
    rc = gmsp_od_tx_byte(io, p, (uint8_t)(((uint32_t)addr7 << 1) | 1u), &ack);
    if (rc != GMSP_OK || !ack) {
        gmsp_od_stop(io, p);
        return (rc == GMSP_OK) ? GMSP_E_NACK : rc;
    }
    for (i = 0u; i < len; i++) {
        rc = gmsp_od_rx_byte(io, p, (i + 1u < len) ? 1 : 0, &buf[i]);
        if (rc != GMSP_OK) {
            gmsp_od_stop(io, p);
            return rc;
        }
    }
    gmsp_od_stop(io, p);
    return GMSP_OK;
}

/* Read one NCI packet (3-byte header + payload, clamped to GMSP_NFC_NCI_MAX_BYTES). */
static inline int gmsp_nfc_read_nci_pkt(const struct gmsp_live_io *io,
    uint32_t transport, const struct gmsp_od_i2c_pins *od_pins, uint8_t fifo_depth,
    uint32_t xfer_timeout_us, uint32_t *last_m_irq, uint32_t *writes_se0, uint32_t *aborts,
    uint8_t out_pkt[GMSP_NFC_NCI_MAX_BYTES], uint8_t *out_len)
{
    uint8_t hdr[3] = { 0u, 0u, 0u };
    uint32_t plen;
    int rc;

    *out_len = 0u;
    if (transport == GMSP_NFC_XPORT_GENI_FIFO) {
        rc = gmsp_nfc_geni_i2c_read(io, GMSP_NFC_I2C_ADDR, hdr, 3u, fifo_depth,
            xfer_timeout_us, last_m_irq, writes_se0, aborts);
    } else {
        rc = gmsp_od_i2c_read(io, od_pins, GMSP_NFC_I2C_ADDR, hdr, 3u);
    }
    if (rc != GMSP_OK) {
        return rc;
    }
    out_pkt[0] = hdr[0];
    out_pkt[1] = hdr[1];
    out_pkt[2] = hdr[2];
    *out_len = 3u;
    /* Reject all-0xff idle bus readback before attempting a large payload read. */
    if (hdr[0] == 0xffu && hdr[1] == 0xffu && hdr[2] == 0xffu) {
        return GMSP_E_IO;
    }
    plen = (uint32_t)hdr[2];
    if (plen == 0u) {
        return GMSP_OK;
    }
    if (plen > (GMSP_NFC_NCI_MAX_BYTES - 3u)) {
        plen = GMSP_NFC_NCI_MAX_BYTES - 3u;
    }
    if (transport == GMSP_NFC_XPORT_GENI_FIFO) {
        rc = gmsp_nfc_geni_i2c_read(io, GMSP_NFC_I2C_ADDR, &out_pkt[3], plen, fifo_depth,
            xfer_timeout_us, last_m_irq, writes_se0, aborts);
    } else {
        rc = gmsp_od_i2c_read(io, od_pins, GMSP_NFC_I2C_ADDR, &out_pkt[3], plen);
    }
    if (rc != GMSP_OK) {
        return rc;
    }
    *out_len = (uint8_t)(3u + plen);
    return GMSP_OK;
}

static inline int gmsp_nfc_wait_irq_high(const struct gmsp_live_io *io, uint32_t timeout_us)
{
    uint32_t max_ticks;
    uint32_t i;
    uint32_t v = 0u;
    if (timeout_us > GMSP_LIVE_XFER_MAX_US) {
        timeout_us = GMSP_LIVE_XFER_MAX_US;
    }
    max_ticks = (timeout_us + GMSP_LIVE_POLL_STEP_US - 1u) / GMSP_LIVE_POLL_STEP_US;
    if (max_ticks == 0u) {
        max_ticks = 1u;
    }
    for (i = 0u; i < max_ticks; i++) {
        if (gmsp_live_rd32(io, GMSP_SPACE_TLMM,
                GMSP_NFC_GPIO_IRQ * GMSP_TLMM_STRIDE + GMSP_TLMM_IO_OFF, &v) != GMSP_OK ||
            v == 0xffffffffu) {
            return 0;
        }
        if ((v & 1u) != 0u) {
            return 1;
        }
        gmsp_live_delay_us(io, GMSP_LIVE_POLL_STEP_US);
    }
    return 0;
}

/* Complete double-opt-in NXP SN220T NFC probe (platform.nfc.probe).
 *   1. Enables GCC_QUPV3_WRAP1_S0_CLK (19.2 MHz BI_TCXO + APCS_VOTE1 BIT(22)).
 *   2. Inspects QUP1 wrapper + GENI SE0 (0x00a80000) protocol/FIFO/IOS state.
 *   3. Uses native GENI SE0 FIFO I2C when FIFO is enabled (switching GPIO 32/33
 *      to mux 1), OR safe open-drain GPIO-I2C fallback if SE0 is GPI-DMA-only.
 *   4. Sends non-destructive NCI 2.0 keep-config CORE_RESET_CMD (20 00 01 00)
 *      to I2C 0x28, captures CORE_RESET_RSP + optional CORE_RESET_NTF.
 *   5. Unconditionally restores SE0, GPIO 32/33, RCG, and APCS_VOTE1. */
static inline int gmsp_nfc_live_probe(const struct gmsp_live_io *io,
    const struct gmsp_nfc_probe_cfg *cfg_in, struct gmsp_nfc_probe_result *res)
{
    static const uint8_t nci_reset_keep_cfg[4] = { 0x20u, 0x00u, 0x01u, 0x00u };
    struct gmsp_nfc_probe_cfg cfg;
    struct gmsp_od_i2c_pins od_pins;
    uint32_t gcc_m_ahb = 0xffffffffu;
    uint32_t gcc_s_ahb = 0xffffffffu;
    uint32_t gcc_s0 = 0xffffffffu;
    uint32_t gcc_vote1 = 0xffffffffu;
    uint32_t orig_vote1 = 0u;
    uint32_t orig_s0_cmd = 0u;
    uint32_t orig_s0_cfg = 0u;
    uint32_t orig_sda_cfg = 0xffffffffu;
    uint32_t orig_sda_io = 0xffffffffu;
    uint32_t orig_scl_cfg = 0xffffffffu;
    uint32_t orig_scl_io = 0xffffffffu;
    uint32_t ven_cfg = 0xffffffffu;
    uint32_t ven_io = 0xffffffffu;
    uint32_t clkreq_cfg = 0xffffffffu;
    uint32_t clkreq_io = 0xffffffffu;
    uint32_t vbat_cfg = 0xffffffffu;
    uint32_t vbat_io = 0xffffffffu;
    uint32_t irq_io = 0xffffffffu;
    uint32_t orig_se_clk_sel = 0u;
    uint32_t orig_se_ser_clk = 0u;
    uint32_t orig_se_scl = 0u;
    uint32_t orig_se_dma = 0u;
    uint32_t orig_se_m_irq_en = 0u;
    uint32_t orig_se_irq_en = 0u;
    uint32_t orig_se_out_ctrl = 0u;
    uint32_t se_status = 0u;
    uint32_t se_hw0 = 0u;
    uint32_t se_dma_dbg = 0u;
    uint32_t se_dma_tx = 0u;
    uint32_t se_dma_rx = 0u;
    uint32_t vote_added = 0u;
    uint32_t cur_val = 0u;
    uint32_t pre_div;
    uint32_t src_sel;
    uint32_t rcg_mode;
    uint32_t next_cfg;
    uint32_t max_retries;
    uint32_t attempt;
    unsigned m_on = 0u;
    unsigned s_on = 0u;
    unsigned s0_on = 0u;
    unsigned se_configured = 0u;
    unsigned i;
    int final_rc = GMSP_OK;
    int tx_rc = GMSP_E_NACK;
    int rx_rc;

    if (!io || !io->read32 || !io->write32 || !res) {
        return GMSP_E_ARG;
    }
    gmsp_zero(res, sizeof(*res));
    if (cfg_in) {
        cfg = *cfg_in;
    } else {
        gmsp_nfc_probe_default_cfg(&cfg);
    }
    if (cfg.xfer_timeout_us == 0u || cfg.xfer_timeout_us > GMSP_LIVE_XFER_MAX_US) {
        cfg.xfer_timeout_us = GMSP_LIVE_XFER_DEFAULT_US;
    }
    if (cfg.irq_timeout_us == 0u || cfg.irq_timeout_us > GMSP_LIVE_XFER_MAX_US) {
        cfg.irq_timeout_us = GMSP_LIVE_IRQ_WAIT_DEFAULT_US;
    }

    /* 1. Snapshot GCC QUPv3_1 SE0 clocks and TLMM NFC pins (read-only first). */
    if (gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_QUP1_M_AHB_CBCR, &gcc_m_ahb) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_QUP1_S_AHB_CBCR, &gcc_s_ahb) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_QUP1_S0_CBCR, &gcc_s0) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_APCS_VOTE1, &gcc_vote1) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_QUP1_S0_CMD_RCGR, &orig_s0_cmd) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_QUP1_S0_CFG_RCGR, &orig_s0_cfg) != GMSP_OK ||
        gcc_m_ahb == 0xffffffffu || gcc_s_ahb == 0xffffffffu || gcc_s0 == 0xffffffffu ||
        gcc_vote1 == 0xffffffffu || orig_s0_cmd == 0xffffffffu || orig_s0_cfg == 0xffffffffu) {
        res->step_failed = GMSP_NFC_STEP_CLOCK;
        res->rc = GMSP_E_IO;
        return GMSP_E_IO;
    }
    orig_vote1 = gcc_vote1;
    res->s0_cbcr_before = gcc_s0;
    res->vote1_before = orig_vote1;

    if (gmsp_live_rd32(io, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_SDA * GMSP_TLMM_STRIDE + GMSP_TLMM_CFG_OFF, &orig_sda_cfg) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_SDA * GMSP_TLMM_STRIDE + GMSP_TLMM_IO_OFF, &orig_sda_io) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_SCL * GMSP_TLMM_STRIDE + GMSP_TLMM_CFG_OFF, &orig_scl_cfg) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_SCL * GMSP_TLMM_STRIDE + GMSP_TLMM_IO_OFF, &orig_scl_io) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_VEN * GMSP_TLMM_STRIDE + GMSP_TLMM_CFG_OFF, &ven_cfg) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_VEN * GMSP_TLMM_STRIDE + GMSP_TLMM_IO_OFF, &ven_io) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_IRQ * GMSP_TLMM_STRIDE + GMSP_TLMM_IO_OFF, &irq_io) != GMSP_OK) {
        res->step_failed = GMSP_NFC_STEP_PINMUX;
        res->rc = GMSP_E_IO;
        return GMSP_E_IO;
    }
    res->ven_cfg_before = ven_cfg;
    res->ven_high = (uint8_t)(ven_cfg != 0xffffffffu && ven_io != 0xffffffffu &&
        (((ven_cfg & GMSP_TLMM_OE_BIT) != 0u) ? ((ven_io >> 1) & 1u) : (ven_io & 1u)));
    res->irq_before = (uint8_t)(irq_io != 0xffffffffu && (irq_io & 1u) != 0u);
    if (gmsp_live_rd32(io, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_CLKREQ * GMSP_TLMM_STRIDE + GMSP_TLMM_CFG_OFF, &clkreq_cfg) == GMSP_OK &&
        gmsp_live_rd32(io, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_CLKREQ * GMSP_TLMM_STRIDE + GMSP_TLMM_IO_OFF, &clkreq_io) == GMSP_OK) {
        res->clkreq_cfg = clkreq_cfg;
        res->clkreq_high = (uint8_t)(clkreq_io != 0xffffffffu && (clkreq_io & 1u) != 0u);
    }
    if (gmsp_live_rd32(io, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_VBAT * GMSP_TLMM_STRIDE + GMSP_TLMM_CFG_OFF, &vbat_cfg) == GMSP_OK &&
        gmsp_live_rd32(io, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_VBAT * GMSP_TLMM_STRIDE + GMSP_TLMM_IO_OFF, &vbat_io) == GMSP_OK) {
        res->vbat_cfg = vbat_cfg;
        res->vbat_high = (uint8_t)(vbat_io != 0xffffffffu && (vbat_io & 1u) != 0u);
    }
    max_retries = (cfg.max_standby_retries >= 1u && cfg.max_standby_retries <= 5u)
        ? (uint32_t)cfg.max_standby_retries : GMSP_NFC_STANDBY_RETRIES;

    /* 2. Enable only missing GCC QUP1 clocks (19.2 MHz BI_TCXO on S0 RCG2). */
    m_on = gmsp_cbcr_hwcg_or_on(gcc_m_ahb, gcc_vote1, GMSP_GCC_VOTE1_QUP1_M_AHB);
    s_on = gmsp_cbcr_hwcg_or_on(gcc_s_ahb, gcc_vote1, GMSP_GCC_VOTE1_QUP1_S_AHB);
    s0_on = gmsp_cbcr_is_on(gcc_s0);
    if (!m_on && (gcc_vote1 & GMSP_GCC_VOTE1_QUP1_M_AHB) == 0u) {
        vote_added |= GMSP_GCC_VOTE1_QUP1_M_AHB;
    }
    if (!s_on && (gcc_vote1 & GMSP_GCC_VOTE1_QUP1_S_AHB) == 0u) {
        vote_added |= GMSP_GCC_VOTE1_QUP1_S_AHB;
    }
    if (!s0_on) {
        pre_div = orig_s0_cfg & GMSP_RCG_CFG_DIV_MASK;
        src_sel = (orig_s0_cfg & GMSP_RCG_CFG_SRC_MASK) >> GMSP_RCG_CFG_SRC_SHIFT;
        rcg_mode = orig_s0_cfg & GMSP_RCG_CFG_MODE_MASK;
        if (src_sel != 0u || rcg_mode != 0u || pre_div > 1u ||
            (orig_s0_cfg & GMSP_RCG_CFG_HW_CLK_CTRL) == 0u) {
            next_cfg = (orig_s0_cfg & ~GMSP_RCG_CFG_MASK) | GMSP_RCG_CFG_XO_19M2;
            if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_QUP1_S0_CFG_RCGR,
                    next_cfg, &res->writes_gcc) != GMSP_OK ||
                gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_QUP1_S0_CMD_RCGR,
                    (orig_s0_cmd & ~GMSP_RCG_CMD_ROOT_OFF) | GMSP_RCG_CMD_UPDATE,
                    &res->writes_gcc) != GMSP_OK) {
                res->step_failed = GMSP_NFC_STEP_CLOCK;
                final_rc = GMSP_E_IO;
                goto restore;
            }
            res->clk_cfg_changed = 1u;
            for (i = 0u; i < GMSP_LIVE_CLK_POLL_ITERS; i++) {
                if (gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_QUP1_S0_CMD_RCGR, &cur_val) != GMSP_OK) {
                    res->step_failed = GMSP_NFC_STEP_CLOCK;
                    final_rc = GMSP_E_IO;
                    goto restore;
                }
                if ((cur_val & GMSP_RCG_CMD_UPDATE) == 0u) {
                    break;
                }
                gmsp_live_delay_us(io, 10u);
            }
            if ((cur_val & GMSP_RCG_CMD_UPDATE) != 0u) {
                res->step_failed = GMSP_NFC_STEP_CLOCK;
                final_rc = GMSP_E_CLOCK_OFF;
                goto restore;
            }
        }
        if ((gcc_vote1 & GMSP_GCC_VOTE1_QUP1_S0) == 0u) {
            vote_added |= GMSP_GCC_VOTE1_QUP1_S0;
            res->clk_voted_s0 = 1u;
        }
    }
    if (vote_added != 0u) {
        if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_APCS_VOTE1,
                orig_vote1 | vote_added, &res->writes_gcc) != GMSP_OK) {
            res->step_failed = GMSP_NFC_STEP_CLOCK;
            final_rc = GMSP_E_IO;
            goto restore;
        }
        for (i = 0u; i < GMSP_LIVE_CLK_POLL_ITERS; i++) {
            if (gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_QUP1_M_AHB_CBCR, &gcc_m_ahb) != GMSP_OK ||
                gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_QUP1_S_AHB_CBCR, &gcc_s_ahb) != GMSP_OK ||
                gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_QUP1_S0_CBCR, &gcc_s0) != GMSP_OK ||
                gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_APCS_VOTE1, &gcc_vote1) != GMSP_OK) {
                res->step_failed = GMSP_NFC_STEP_CLOCK;
                final_rc = GMSP_E_IO;
                goto restore;
            }
            m_on = gmsp_cbcr_hwcg_or_on(gcc_m_ahb, gcc_vote1, GMSP_GCC_VOTE1_QUP1_M_AHB);
            s_on = gmsp_cbcr_hwcg_or_on(gcc_s_ahb, gcc_vote1, GMSP_GCC_VOTE1_QUP1_S_AHB);
            s0_on = gmsp_cbcr_is_on(gcc_s0);
            if (m_on && s_on && s0_on) {
                break;
            }
            gmsp_live_delay_us(io, 10u);
        }
    }
    if (!m_on || !s_on || !s0_on) {
        res->step_failed = GMSP_NFC_STEP_CLOCK;
        final_rc = GMSP_E_CLOCK_OFF;
        goto restore;
    }

    /* 3. Inspect QUPv3_1 Wrapper & GENI SE0 (0x00a80000) hardware state. */
    if (gmsp_live_rd32(io, GMSP_SPACE_QUP1_WRAP, GMSP_QUPV3_HW_VER_REG, &res->qup_hw_ver) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_FW_REV_RO, &res->se_fw_rev) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_STATUS, &se_status) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_IF_DISABLE_RO, &res->se_if_disable) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_HW_PARAM_0, &se_hw0) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_DMA_DEBUG0, &se_dma_dbg) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_DMA_TX_LEN, &se_dma_tx) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_DMA_RX_LEN, &se_dma_rx) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_IOS, &res->se_ios_before) != GMSP_OK ||
        res->se_fw_rev == 0xffffffffu || se_status == 0xffffffffu) {
        res->step_failed = GMSP_NFC_STEP_SE_CHECK;
        final_rc = GMSP_E_IO;
        goto restore;
    }
    res->se_proto = (uint8_t)((res->se_fw_rev >> GMSP_GENI_PROTO_SHFT) & GMSP_GENI_PROTO_MASK);
    res->se_fw_ver = (uint8_t)(res->se_fw_rev & 0xffu);
    {
        uint32_t d = (se_hw0 >> 16) & 0xffu;
        res->se_fifo_depth = (uint8_t)((d >= 4u && d <= 64u) ? d : GMSP_GENI_DEFAULT_FIFO_DEPTH);
    }
    if (!res->ven_high) {
        res->step_failed = GMSP_NFC_STEP_VEN_OFF;
        final_rc = GMSP_E_NOT_READY;
        goto restore;
    }
    if (orig_sda_cfg == 0xffffffffu || orig_scl_cfg == 0xffffffffu ||
        orig_sda_io == 0xffffffffu || orig_scl_io == 0xffffffffu ||
        gmsp_pin_is_egpio_remote(orig_sda_cfg) || gmsp_pin_is_egpio_remote(orig_scl_cfg)) {
        res->step_failed = GMSP_NFC_STEP_PINMUX;
        final_rc = GMSP_E_IO;
        goto restore;
    }

    /* 4. Select transport: Native GENI SE0 FIFO if enabled, else safe Open-Drain GPIO. */
    od_pins.sda_base_cfg = orig_sda_cfg;
    od_pins.scl_base_cfg = orig_scl_cfg;
    od_pins.writes_tlmm = &res->writes_tlmm;

    if (res->se_proto == GMSP_GENI_PROTO_I2C && (res->se_if_disable & 1u) == 0u) {
        if ((se_status & GMSP_GENI_STATUS_ACTIVE) != 0u ||
            (se_dma_dbg != 0xffffffffu && (se_dma_dbg & GMSP_GENI_DMA_ACTIVE_MASK) != 0u) ||
            (se_dma_tx != 0xffffffffu && se_dma_tx != 0u) ||
            (se_dma_rx != 0xffffffffu && se_dma_rx != 0u)) {
            res->step_failed = GMSP_NFC_STEP_SE_CHECK;
            final_rc = GMSP_E_BUS;
            goto restore;
        }
        /* Temporarily switch GPIO 32/33 to QUP1 SE0 I2C mux 1 (saved & restored). */
        if ((((orig_sda_cfg >> GMSP_TLMM_MUX_SHIFT) & GMSP_TLMM_MUX_MASK) != GMSP_NFC_I2C_MUX) ||
            ((orig_sda_cfg & GMSP_TLMM_OE_BIT) != 0u) ||
            (((orig_scl_cfg >> GMSP_TLMM_MUX_SHIFT) & GMSP_TLMM_MUX_MASK) != GMSP_NFC_I2C_MUX) ||
            ((orig_scl_cfg & GMSP_TLMM_OE_BIT) != 0u)) {
            uint32_t sda_new = (orig_sda_cfg & ~GMSP_TLMM_NFC_I2C_CFG_MASK) | GMSP_TLMM_NFC_I2C_ACTIVE_CFG;
            uint32_t scl_new = (orig_scl_cfg & ~GMSP_TLMM_NFC_I2C_CFG_MASK) | GMSP_TLMM_NFC_I2C_ACTIVE_CFG;
            if (gmsp_live_wr32(io, GMSP_SPACE_TLMM,
                    GMSP_NFC_GPIO_SDA * GMSP_TLMM_STRIDE + GMSP_TLMM_CFG_OFF,
                    sda_new, &res->writes_tlmm) != GMSP_OK ||
                gmsp_live_wr32(io, GMSP_SPACE_TLMM,
                    GMSP_NFC_GPIO_SCL * GMSP_TLMM_STRIDE + GMSP_TLMM_CFG_OFF,
                    scl_new, &res->writes_tlmm) != GMSP_OK) {
                res->step_failed = GMSP_NFC_STEP_PINMUX;
                final_rc = GMSP_E_IO;
                goto restore;
            }
            res->pinmux_changed = 1u;
            gmsp_live_delay_us(io, 50u);
        }
        (void)gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_CLK_SEL, &orig_se_clk_sel);
        (void)gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_SER_M_CLK_CFG, &orig_se_ser_clk);
        (void)gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_I2C_SCL_COUNTERS, &orig_se_scl);
        (void)gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_DMA_MODE_EN, &orig_se_dma);
        (void)gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_IRQ_EN, &orig_se_m_irq_en);
        (void)gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_SE_IRQ_EN, &orig_se_irq_en);
        (void)gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_OUTPUT_CTRL, &orig_se_out_ctrl);
        se_configured = 1u;

        if (gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_GSI_EVENT_EN, 0u, &res->writes_se0) != GMSP_OK ||
            gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_SE_IRQ_EN, 0u, &res->writes_se0) != GMSP_OK ||
            gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_IRQ_CLEAR, 0xffffffffu, &res->writes_se0) != GMSP_OK ||
            gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_S_IRQ_CLEAR, 0xffffffffu, &res->writes_se0) != GMSP_OK ||
            gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_S_IRQ_EN, 0u, &res->writes_se0) != GMSP_OK ||
            gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_DMA_MODE_EN, 0u, &res->writes_se0) != GMSP_OK ||
            gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_CLK_SEL, 0u, &res->writes_se0) != GMSP_OK ||
            gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_CGC_CTRL, GMSP_GENI_DEFAULT_CGC_EN, &res->writes_se0) != GMSP_OK ||
            gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_OUTPUT_CTRL, GMSP_GENI_DEFAULT_IO_CTRL, &res->writes_se0) != GMSP_OK) {
            res->step_failed = GMSP_NFC_STEP_SE_CHECK;
            final_rc = GMSP_E_IO;
            goto restore;
        }
        gmsp_live_delay_us(io, 10u);
        if (gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_FORCE_DEFAULT, GMSP_GENI_FORCE_DEFAULT_BIT, &res->writes_se0) != GMSP_OK ||
            gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_TX_WATERMARK, 0u, &res->writes_se0) != GMSP_OK ||
            gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_RX_WATERMARK, 1u, &res->writes_se0) != GMSP_OK ||
            gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_RX_RFR_WATERMARK, (uint32_t)(res->se_fifo_depth - 1u), &res->writes_se0) != GMSP_OK ||
            gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_TX_PACKING_CFG0, GMSP_GENI_I2C_PACKING_CFG0, &res->writes_se0) != GMSP_OK ||
            gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_TX_PACKING_CFG1, GMSP_GENI_I2C_PACKING_CFG1, &res->writes_se0) != GMSP_OK ||
            gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_RX_PACKING_CFG0, GMSP_GENI_I2C_PACKING_CFG0, &res->writes_se0) != GMSP_OK ||
            gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_RX_PACKING_CFG1, GMSP_GENI_I2C_PACKING_CFG1, &res->writes_se0) != GMSP_OK ||
            gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_BYTE_GRAN, 0u, &res->writes_se0) != GMSP_OK ||
            gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_SER_M_CLK_CFG,
                cfg.use_400khz ? GMSP_QUP_I2C_400K_SER_CLK : GMSP_QUP_I2C_100K_SER_CLK, &res->writes_se0) != GMSP_OK ||
            gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_I2C_SCL_COUNTERS,
                cfg.use_400khz ? GMSP_QUP_I2C_400K_SCL_CNT : GMSP_QUP_I2C_100K_SCL_CNT, &res->writes_se0) != GMSP_OK ||
            gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_IRQ_EN, GMSP_GENI_M_IRQ_POLL_EN, &res->writes_se0) != GMSP_OK) {
            res->step_failed = GMSP_NFC_STEP_SE_CHECK;
            final_rc = GMSP_E_IO;
            goto restore;
        }
        if (gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_IOS, &cur_val) != GMSP_OK ||
            cur_val == 0xffffffffu ||
            (cur_val & GMSP_GENI_IOS_IDLE_HIGH) != GMSP_GENI_IOS_IDLE_HIGH) {
            res->se_ios_after = cur_val;
            res->step_failed = GMSP_NFC_STEP_BUS_IDLE;
            final_rc = GMSP_E_BUS;
            goto restore;
        }
        res->transport = GMSP_NFC_XPORT_GENI_FIFO;
    } else if (cfg.allow_gpio_od_fallback) {
        /* Strictly open-drain GPIO-I2C fallback: preload OUT=0, release OE=0, verify idle high. */
        if (gmsp_live_wr32(io, GMSP_SPACE_TLMM,
                GMSP_NFC_GPIO_SDA * GMSP_TLMM_STRIDE + GMSP_TLMM_IO_OFF,
                orig_sda_io & ~GMSP_TLMM_IO_OUT_BIT, &res->writes_tlmm) != GMSP_OK ||
            gmsp_live_wr32(io, GMSP_SPACE_TLMM,
                GMSP_NFC_GPIO_SCL * GMSP_TLMM_STRIDE + GMSP_TLMM_IO_OFF,
                orig_scl_io & ~GMSP_TLMM_IO_OUT_BIT, &res->writes_tlmm) != GMSP_OK ||
            gmsp_od_set_line(io, GMSP_NFC_GPIO_SDA, orig_sda_cfg, 1, &res->writes_tlmm) != GMSP_OK ||
            gmsp_od_set_line(io, GMSP_NFC_GPIO_SCL, orig_scl_cfg, 1, &res->writes_tlmm) != GMSP_OK) {
            res->step_failed = GMSP_NFC_STEP_PINMUX;
            final_rc = GMSP_E_IO;
            goto restore;
        }
        res->pinmux_changed = 1u;
        gmsp_live_delay_us(io, 20u);
        {
            uint8_t sda_lvl = 0u;
            uint8_t scl_lvl = 0u;
            if (gmsp_od_get_line(io, GMSP_NFC_GPIO_SDA, &sda_lvl) != GMSP_OK ||
                gmsp_od_get_line(io, GMSP_NFC_GPIO_SCL, &scl_lvl) != GMSP_OK ||
                !sda_lvl || !scl_lvl) {
                res->step_failed = GMSP_NFC_STEP_BUS_IDLE;
                final_rc = GMSP_E_BUS;
                goto restore;
            }
        }
        res->transport = GMSP_NFC_XPORT_GPIO_OD;
    } else {
        res->step_failed = GMSP_NFC_STEP_SE_CHECK;
        final_rc = GMSP_E_NOT_READY;
        goto restore;
    }

    /* 5. Send NCI 2.0 keep-config CORE_RESET_CMD (20 00 01 00) to SN220T @ 0x28.
     *    Per OnePlusOSS vendor/nxp/opensource/driver/nfc/i2c_drv.c:271-284, an
     *    SN220T in low-power standby NACKs the first I2C START as a wakeup pulse,
     *    so retry up to max_standby_retries (3 ms apart). If all standby attempts
     *    NACK and allow_ven_reset=1, perform the official NXP VEN (GPIO 34) hard
     *    reset pulse (LOW 20 ms -> HIGH 20 ms -> 10 ms settle, common.h:64,96,
     *    nfc_vbat_monitor.c:78-81) and retry up to max_standby_retries times. */
    for (attempt = 0u; attempt < max_retries; attempt++) {
        if (attempt > 0u) {
            gmsp_live_delay_us(io, GMSP_NFC_RETRY_WAIT_US);
        }
        res->tx_attempts++;
        if (res->transport == GMSP_NFC_XPORT_GENI_FIFO) {
            tx_rc = gmsp_nfc_geni_i2c_write(io, GMSP_NFC_I2C_ADDR, nci_reset_keep_cfg, 4u,
                cfg.xfer_timeout_us, &res->last_m_irq, &res->writes_se0, &res->aborts_issued);
        } else {
            tx_rc = gmsp_od_i2c_write(io, &od_pins, GMSP_NFC_I2C_ADDR, nci_reset_keep_cfg, 4u);
        }
        if (tx_rc == GMSP_OK || tx_rc != GMSP_E_NACK) {
            break;
        }
    }
    if (tx_rc == GMSP_E_NACK && cfg.allow_ven_reset &&
        !gmsp_gpio_is_tz_reserved(GMSP_NFC_GPIO_VEN) && !gmsp_pin_is_egpio_remote(ven_cfg)) {
        uint32_t ven_out_cfg = (ven_cfg & ~GMSP_TLMM_GPIO_OD_CFG_MASK) | GMSP_TLMM_GPIO_VEN_OUT_CFG;
        if (gmsp_live_wr32(io, GMSP_SPACE_TLMM,
                GMSP_NFC_GPIO_VEN * GMSP_TLMM_STRIDE + GMSP_TLMM_IO_OFF,
                ven_io & ~GMSP_TLMM_IO_OUT_BIT, &res->writes_tlmm) == GMSP_OK &&
            gmsp_live_wr32(io, GMSP_SPACE_TLMM,
                GMSP_NFC_GPIO_VEN * GMSP_TLMM_STRIDE + GMSP_TLMM_CFG_OFF,
                ven_out_cfg, &res->writes_tlmm) == GMSP_OK) {
            res->ven_toggled = 1u;
            gmsp_live_delay_us(io, GMSP_NFC_VEN_WAIT_US);
            if (gmsp_live_wr32(io, GMSP_SPACE_TLMM,
                    GMSP_NFC_GPIO_VEN * GMSP_TLMM_STRIDE + GMSP_TLMM_IO_OFF,
                    ven_io | GMSP_TLMM_IO_OUT_BIT, &res->writes_tlmm) == GMSP_OK) {
                gmsp_live_delay_us(io, GMSP_NFC_VEN_WAIT_US);
                gmsp_live_delay_us(io, GMSP_NFC_RESET_SETTLE_US);
                for (attempt = 0u; attempt < max_retries; attempt++) {
                    if (attempt > 0u) {
                        gmsp_live_delay_us(io, GMSP_NFC_RETRY_WAIT_US);
                    }
                    res->tx_attempts++;
                    if (res->transport == GMSP_NFC_XPORT_GENI_FIFO) {
                        tx_rc = gmsp_nfc_geni_i2c_write(io, GMSP_NFC_I2C_ADDR, nci_reset_keep_cfg, 4u,
                            cfg.xfer_timeout_us, &res->last_m_irq, &res->writes_se0, &res->aborts_issued);
                    } else {
                        tx_rc = gmsp_od_i2c_write(io, &od_pins, GMSP_NFC_I2C_ADDR, nci_reset_keep_cfg, 4u);
                    }
                    if (tx_rc == GMSP_OK || tx_rc != GMSP_E_NACK) {
                        break;
                    }
                }
            }
        }
    }
    if (tx_rc != GMSP_OK) {
        res->step_failed = GMSP_NFC_STEP_NCI_TX;
        final_rc = tx_rc;
        goto restore;
    }
    res->i2c_acked = 1u;

    /* 6. Wait boundedly for GPIO 75 IRQ high and read NCI CORE_RESET_RSP (+ NTF). */
    res->irq_after_tx = (uint8_t)gmsp_nfc_wait_irq_high(io, cfg.irq_timeout_us);
    rx_rc = gmsp_nfc_read_nci_pkt(io, res->transport, &od_pins, res->se_fifo_depth,
        cfg.xfer_timeout_us, &res->last_m_irq, &res->writes_se0, &res->aborts_issued,
        res->rsp, &res->rsp_len);
    if (rx_rc != GMSP_OK) {
        res->step_failed = GMSP_NFC_STEP_NCI_RX;
        final_rc = rx_rc;
        goto restore;
    }
    if (res->rsp_len >= 4u && res->rsp[0] == 0x40u && res->rsp[1] == 0x00u && res->rsp[3] == 0x00u) {
        res->nci_rsp_ok = 1u;
        if (res->rsp_len >= 6u && res->rsp[2] >= 3u) {
            res->nci_version = res->rsp[4]; /* NCI 1.x CORE_RESET_RSP version */
        }
        /* NCI 2.0 (SN220T) follows CORE_RESET_RSP (len=1) with CORE_RESET_NTF (60 00 ...). */
        if (res->rsp[2] == 1u && gmsp_nfc_wait_irq_high(io, GMSP_LIVE_NTF_WAIT_DEFAULT_US)) {
            if (gmsp_nfc_read_nci_pkt(io, res->transport, &od_pins, res->se_fifo_depth,
                    cfg.xfer_timeout_us, &res->last_m_irq, &res->writes_se0, &res->aborts_issued,
                    res->ntf, &res->ntf_len) == GMSP_OK &&
                res->ntf_len >= 7u && res->ntf[0] == 0x60u && res->ntf[1] == 0x00u) {
                res->nci_ntf_ok = 1u;
                res->nci_version = res->ntf[5]; /* 0x20 = NCI 2.0 */
                res->nxp_mfg_id = res->ntf[6];  /* 0x04 = NXP */
            }
        }
    }
    final_rc = GMSP_OK;

restore:
    if (se_configured && m_on && s_on && s0_on) {
        (void)gmsp_live_rd32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_IOS, &res->se_ios_after);
        if (cfg.restore_state) {
            if (gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_IRQ_EN, 0u, &res->writes_se0) != GMSP_OK ||
                gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_IRQ_CLEAR, 0xffffffffu, &res->writes_se0) != GMSP_OK ||
                gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_CLK_SEL, orig_se_clk_sel, &res->writes_se0) != GMSP_OK ||
                gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_SER_M_CLK_CFG, orig_se_ser_clk, &res->writes_se0) != GMSP_OK ||
                gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_I2C_SCL_COUNTERS, orig_se_scl, &res->writes_se0) != GMSP_OK ||
                gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_DMA_MODE_EN, orig_se_dma, &res->writes_se0) != GMSP_OK ||
                gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_M_IRQ_EN, orig_se_m_irq_en, &res->writes_se0) != GMSP_OK ||
                gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_SE_IRQ_EN, orig_se_irq_en, &res->writes_se0) != GMSP_OK ||
                gmsp_live_wr32(io, GMSP_SPACE_NFC_I2C, GMSP_GENI_OUTPUT_CTRL, orig_se_out_ctrl, &res->writes_se0) != GMSP_OK) {
                res->restore_failed = 1u;
            }
        }
    }
    if (res->ven_toggled && cfg.restore_state) {
        if (gmsp_live_wr32(io, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_VEN * GMSP_TLMM_STRIDE + GMSP_TLMM_IO_OFF,
                ven_io, &res->writes_tlmm) != GMSP_OK ||
            gmsp_live_wr32(io, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_VEN * GMSP_TLMM_STRIDE + GMSP_TLMM_CFG_OFF,
                ven_cfg, &res->writes_tlmm) != GMSP_OK) {
            res->restore_failed = 1u;
        }
    }
    if (res->pinmux_changed && cfg.restore_state) {
        if (gmsp_live_wr32(io, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_SDA * GMSP_TLMM_STRIDE + GMSP_TLMM_IO_OFF,
                orig_sda_io, &res->writes_tlmm) != GMSP_OK ||
            gmsp_live_wr32(io, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_SCL * GMSP_TLMM_STRIDE + GMSP_TLMM_IO_OFF,
                orig_scl_io, &res->writes_tlmm) != GMSP_OK ||
            gmsp_live_wr32(io, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_SDA * GMSP_TLMM_STRIDE + GMSP_TLMM_CFG_OFF,
                orig_sda_cfg, &res->writes_tlmm) != GMSP_OK ||
            gmsp_live_wr32(io, GMSP_SPACE_TLMM, GMSP_NFC_GPIO_SCL * GMSP_TLMM_STRIDE + GMSP_TLMM_CFG_OFF,
                orig_scl_cfg, &res->writes_tlmm) != GMSP_OK) {
            res->restore_failed = 1u;
        }
    }
    if (cfg.restore_state) {
        if (res->clk_cfg_changed) {
            if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_QUP1_S0_CFG_RCGR,
                    orig_s0_cfg, &res->writes_gcc) != GMSP_OK ||
                gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_QUP1_S0_CMD_RCGR,
                    (orig_s0_cmd & ~GMSP_RCG_CMD_ROOT_OFF) | GMSP_RCG_CMD_UPDATE,
                    &res->writes_gcc) != GMSP_OK) {
                res->restore_failed = 1u;
            } else {
                for (i = 0u; i < GMSP_LIVE_CLK_POLL_ITERS; i++) {
                    if (gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_QUP1_S0_CMD_RCGR, &cur_val) != GMSP_OK ||
                        (cur_val & GMSP_RCG_CMD_UPDATE) == 0u) {
                        break;
                    }
                    gmsp_live_delay_us(io, 10u);
                }
            }
        }
        if (vote_added != 0u) {
            if (gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_APCS_VOTE1, &cur_val) == GMSP_OK &&
                cur_val != 0xffffffffu) {
                if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_APCS_VOTE1,
                        cur_val & ~vote_added, &res->writes_gcc) != GMSP_OK) {
                    res->restore_failed = 1u;
                }
            } else {
                res->restore_failed = 1u;
            }
        }
    }
    (void)gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_QUP1_S0_CBCR, &res->s0_cbcr_after);
    (void)gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_APCS_VOTE1, &res->vote1_after);
    res->rc = final_rc;
    return final_rc;
}

/* Complete double-opt-in Iris VPU v3.3 & VideoCC v2 probe (platform.vpu.probe).
 *   1. Temporarily enables GCC_VIDEO_AHB_CLK (0x32004) + GCC_VIDEO_XO_CLK (0x32030).
 *   2. Captures full read-only VideoCC v2 (0x0aaf0000) GDSC/CBCR/PLL snapshot.
 *   3. If try_mvs0c_enable==1 and MVS0C_GDSCR (0x804c) is collapsed, attempts a
 *      bounded uncollapse. If PWR_ON does not assert (e.g. RPMh MMCX required),
 *      immediately re-collapses and skips IRIS_VPU (0x0aa00000) with zero reads.
 *   4. When MVS0C_GDSCR PWR_ON=1 and MVS0C/AXI0 clocks are confirmed active,
 *      reads IRIS_VPU (0x0aa00000) WRAPPER_HW_VERSION (0x0b0000) + controller
 *      status registers (ZERO writes to 0x0aa00000!).
 *   5. Unconditionally restores VideoCC & GCC clocks/GDSCs in reverse order. */
static inline int gmsp_vpu_live_probe(const struct gmsp_live_io *io,
    const struct gmsp_vpu_probe_cfg *cfg_in, struct gmsp_vpu_probe_result *res)
{
    struct gmsp_vpu_probe_cfg cfg;
    uint32_t orig_vid_ahb = 0xffffffffu;
    uint32_t orig_vid_xo = 0xffffffffu;
    uint32_t orig_vid_axi0 = 0xffffffffu;
    uint32_t orig_vcc_ahb = 0xffffffffu;
    uint32_t orig_vcc_xo = 0xffffffffu;
    uint32_t orig_mvs0c_gdscr = 0xffffffffu;
    uint32_t orig_mvs0c_cbcr = 0xffffffffu;
    uint32_t orig_mvs0_cmd = 0xffffffffu;
    uint32_t orig_mvs0_cfg = 0xffffffffu;
    uint32_t cur_val = 0u;
    uint8_t voted_vid_ahb = 0u;
    uint8_t voted_vid_xo = 0u;
    uint8_t voted_vid_axi0 = 0u;
    uint8_t voted_vcc_ahb = 0u;
    uint8_t voted_vcc_xo = 0u;
    uint8_t voted_mvs0c_clk = 0u;
    uint8_t changed_mvs0_rcg = 0u;
    unsigned i;
    int final_rc = GMSP_OK;

    if (!io || !io->read32 || !io->write32 || !res) {
        return GMSP_E_ARG;
    }
    gmsp_zero(res, sizeof(*res));
    if (cfg_in) {
        cfg = *cfg_in;
    } else {
        gmsp_vpu_probe_default_cfg(&cfg);
    }

    /* 1. Snapshot & enable GCC_VIDEO_AHB_CLK (0x32004) + GCC_VIDEO_XO_CLK (0x32030). */
    if (gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AHB_CBCR, &orig_vid_ahb) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_XO_CBCR, &orig_vid_xo) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AXI0_CBCR, &orig_vid_axi0) != GMSP_OK ||
        orig_vid_ahb == 0xffffffffu || orig_vid_xo == 0xffffffffu || orig_vid_axi0 == 0xffffffffu) {
        res->step_failed = GMSP_VPU_STEP_GCC_CLK;
        res->rc = GMSP_E_IO;
        return GMSP_E_IO;
    }
    res->vid_ahb_before = orig_vid_ahb;
    res->vid_xo_before = orig_vid_xo;
    res->vid_axi0_before = orig_vid_axi0;

    if (!gmsp_cbcr_axi_is_on(orig_vid_ahb)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AHB_CBCR,
                orig_vid_ahb | GMSP_CBCR_CLK_ENABLE, &res->writes_gcc) != GMSP_OK) {
            res->step_failed = GMSP_VPU_STEP_GCC_CLK;
            final_rc = GMSP_E_IO;
            goto restore;
        }
        voted_vid_ahb = 1u;
    }
    if (!gmsp_cbcr_axi_is_on(orig_vid_xo)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_XO_CBCR,
                orig_vid_xo | GMSP_CBCR_CLK_ENABLE, &res->writes_gcc) != GMSP_OK) {
            res->step_failed = GMSP_VPU_STEP_GCC_CLK;
            final_rc = GMSP_E_IO;
            goto restore;
        }
        voted_vid_xo = 1u;
    }
    cur_val = orig_vid_ahb;
    for (i = 0u; i < GMSP_LIVE_CLK_POLL_ITERS; i++) {
        if (gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AHB_CBCR, &cur_val) != GMSP_OK) {
            res->step_failed = GMSP_VPU_STEP_GCC_CLK;
            final_rc = GMSP_E_IO;
            goto restore;
        }
        if (gmsp_cbcr_axi_is_on(cur_val)) {
            break;
        }
        gmsp_live_delay_us(io, 10u);
    }
    if (!gmsp_cbcr_axi_is_on(cur_val)) {
        res->step_failed = GMSP_VPU_STEP_GCC_CLK;
        final_rc = GMSP_E_CLOCK_OFF;
        goto restore;
    }

    /* 2. Read full VideoCC v2 (0x0aaf0000) snapshot (always safe with GCC_VIDEO_AHB on). */
    if (gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_PLL0_MODE, &res->pll0_mode) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_PLL1_MODE, &res->pll1_mode) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_AHB_CBCR, &orig_vcc_ahb) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_XO_CBCR, &orig_vcc_xo) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_GDSCR, &orig_mvs0c_gdscr) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_CFG_GDSCR, &res->mvs0c_cfg_gdscr) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_CBCR, &orig_mvs0c_cbcr) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_GDSCR, &res->mvs0_gdscr) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CFG_GDSCR, &res->mvs0_cfg_gdscr) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CBCR, &res->mvs0_cbcr) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CMD_RCGR, &orig_mvs0_cmd) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CFG_RCGR, &orig_mvs0_cfg) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS1C_GDSCR, &res->mvs1c_gdscr) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS1_GDSCR, &res->mvs1_gdscr) != GMSP_OK ||
        orig_mvs0c_gdscr == 0xffffffffu || res->mvs0_gdscr == 0xffffffffu) {
        res->step_failed = GMSP_VPU_STEP_VIDEOCC;
        final_rc = GMSP_E_IO;
        goto restore;
    }
    res->videocc_probed = 1u;
    res->vcc_ahb_cbcr = orig_vcc_ahb;
    res->vcc_xo_cbcr = orig_vcc_xo;
    res->mvs0c_gdscr_before = orig_mvs0c_gdscr;
    res->mvs0c_cbcr = orig_mvs0c_cbcr;
    res->mvs0_cmd_rcgr = orig_mvs0_cmd;
    res->mvs0_cfg_rcgr = orig_mvs0_cfg;
    res->mvs0c_gdsc_on = gmsp_gdscr_is_on(orig_mvs0c_gdscr);

    /* 3. Optionally attempt bounded MVS0C GDSC uncollapse if collapsed. */
    if (!res->mvs0c_gdsc_on) {
        if (!cfg.try_mvs0c_enable) {
            res->step_failed = GMSP_VPU_STEP_MVS0C_GDSC;
            final_rc = GMSP_E_GDSC_OFF;
            goto restore;
        }
        if (gmsp_live_wr32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_GDSCR,
                orig_mvs0c_gdscr & ~GMSP_GDSCR_SW_COLLAPSE, &res->writes_videocc) != GMSP_OK) {
            res->step_failed = GMSP_VPU_STEP_MVS0C_GDSC;
            final_rc = GMSP_E_IO;
            goto restore;
        }
        res->mvs0c_uncollapsed = 1u;
        cur_val = orig_mvs0c_gdscr;
        for (i = 0u; i < GMSP_LIVE_GDSC_POLL_ITERS; i++) {
            if (gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_GDSCR, &cur_val) != GMSP_OK) {
                res->step_failed = GMSP_VPU_STEP_MVS0C_GDSC;
                final_rc = GMSP_E_IO;
                goto restore;
            }
            if (gmsp_gdscr_is_on(cur_val)) {
                res->mvs0c_gdsc_on = 1u;
                break;
            }
            gmsp_live_delay_us(io, 10u);
        }
        if (!res->mvs0c_gdsc_on) {
            res->mvs0c_requires_rpmh = 1u;
            res->step_failed = GMSP_VPU_STEP_MVS0C_GDSC;
            final_rc = GMSP_E_GDSC_OFF;
            goto restore;
        }
    }

    /* 4. Enable VideoCC AHB/XO, GCC VIDEO_AXI0, and MVS0C branch clock (safe BI_TCXO). */
    if (!gmsp_cbcr_axi_is_on(orig_vcc_ahb)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_AHB_CBCR,
                orig_vcc_ahb | GMSP_CBCR_CLK_ENABLE, &res->writes_videocc) != GMSP_OK) {
            res->step_failed = GMSP_VPU_STEP_MVS0C_CLK;
            final_rc = GMSP_E_IO;
            goto restore;
        }
        voted_vcc_ahb = 1u;
    }
    if (!gmsp_cbcr_axi_is_on(orig_vcc_xo)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_XO_CBCR,
                orig_vcc_xo | GMSP_CBCR_CLK_ENABLE, &res->writes_videocc) != GMSP_OK) {
            res->step_failed = GMSP_VPU_STEP_MVS0C_CLK;
            final_rc = GMSP_E_IO;
            goto restore;
        }
        voted_vcc_xo = 1u;
    }
    if (!gmsp_cbcr_axi_is_on(orig_vid_axi0)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AXI0_CBCR,
                orig_vid_axi0 | GMSP_CBCR_CLK_ENABLE, &res->writes_gcc) != GMSP_OK) {
            res->step_failed = GMSP_VPU_STEP_MVS0C_CLK;
            final_rc = GMSP_E_IO;
            goto restore;
        }
        voted_vid_axi0 = 1u;
    }
    if ((orig_mvs0_cmd & GMSP_RCG_CMD_ROOT_OFF) != 0u) {
        uint32_t next_cfg = (orig_mvs0_cfg & ~GMSP_RCG_CFG_MASK) | GMSP_RCG_CFG_XO_19M2;
        if (gmsp_live_wr32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CFG_RCGR,
                next_cfg, &res->writes_videocc) != GMSP_OK ||
            gmsp_live_wr32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CMD_RCGR,
                (orig_mvs0_cmd & ~GMSP_RCG_CMD_ROOT_OFF) | GMSP_RCG_CMD_UPDATE,
                &res->writes_videocc) != GMSP_OK) {
            res->step_failed = GMSP_VPU_STEP_MVS0C_CLK;
            final_rc = GMSP_E_IO;
            goto restore;
        }
        changed_mvs0_rcg = 1u;
        for (i = 0u; i < GMSP_LIVE_CLK_POLL_ITERS; i++) {
            if (gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CMD_RCGR, &cur_val) != GMSP_OK) {
                res->step_failed = GMSP_VPU_STEP_MVS0C_CLK;
                final_rc = GMSP_E_IO;
                goto restore;
            }
            if ((cur_val & GMSP_RCG_CMD_UPDATE) == 0u) {
                break;
            }
            gmsp_live_delay_us(io, 10u);
        }
    }
    if (!gmsp_cbcr_is_on(orig_mvs0c_cbcr)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_CBCR,
                orig_mvs0c_cbcr | GMSP_CBCR_CLK_ENABLE, &res->writes_videocc) != GMSP_OK) {
            res->step_failed = GMSP_VPU_STEP_MVS0C_CLK;
            final_rc = GMSP_E_IO;
            goto restore;
        }
        voted_mvs0c_clk = 1u;
    }
    cur_val = orig_mvs0c_cbcr;
    for (i = 0u; i < GMSP_LIVE_CLK_POLL_ITERS; i++) {
        if (gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_CBCR, &cur_val) != GMSP_OK) {
            res->step_failed = GMSP_VPU_STEP_MVS0C_CLK;
            final_rc = GMSP_E_IO;
            goto restore;
        }
        if (gmsp_cbcr_is_on(cur_val)) {
            res->mvs0c_clk_on = 1u;
            break;
        }
        gmsp_live_delay_us(io, 10u);
    }
    res->mvs0c_cbcr = cur_val;
    if (!res->mvs0c_clk_on) {
        res->step_failed = GMSP_VPU_STEP_MVS0C_CLK;
        final_rc = GMSP_E_CLOCK_OFF;
        goto restore;
    }

    /* 5. MVS0C GDSC & clocks confirmed ON: strictly read-only Iris VPU v3.3 audit! */
    if (gmsp_live_rd32(io, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_WRAP_HW_VERSION, &res->iris_hw_version) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_CPU_CS_CTRL_INIT, &res->iris_ctrl_init) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_CPU_CS_CTRL_STATUS, &res->iris_ctrl_status) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_CPU_CS_QTBL_INFO, &res->iris_qtbl_info) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_WRAP_INTR_STATUS, &res->iris_wrap_intr_status) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_WRAP_CORE_PWR_ST, &res->iris_wrap_core_pwr) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_WRAP_CORE_CLK_CFG, &res->iris_wrap_core_clk) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_WRAP_TZ_CPU_STATUS, &res->iris_wrap_tz_cpu) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_AON_MVP_NOC_LPI_ST, &res->iris_aon_lpi) != GMSP_OK ||
        res->iris_hw_version == 0xffffffffu) {
        res->step_failed = GMSP_VPU_STEP_IRIS_MMIO;
        final_rc = GMSP_E_IO;
        goto restore;
    }
    res->iris_probed = 1u;
    res->hw_major = (uint8_t)((res->iris_hw_version >> 28) & 0x0fu);
    res->hw_minor = (uint16_t)((res->iris_hw_version >> 16) & 0x0fffu);
    res->hw_step = (uint16_t)(res->iris_hw_version & 0xffffu);

    if (gmsp_gdscr_is_on(res->mvs0_gdscr) && gmsp_cbcr_axi_is_on(res->mvs0_cbcr)) {
        if (gmsp_live_rd32(io, GMSP_SPACE_IRIS_VPU, GMSP_IRIS_VCODEC_IDLE_STATUS0,
                &res->iris_vcodec_idle0) == GMSP_OK &&
            res->iris_vcodec_idle0 != 0xffffffffu) {
            res->iris_core_probed = 1u;
        }
    }
    final_rc = GMSP_OK;

restore:
    if (cfg.restore_state) {
        if (voted_mvs0c_clk) {
            if (gmsp_live_wr32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_CBCR,
                    orig_mvs0c_cbcr, &res->writes_videocc) != GMSP_OK) {
                res->restore_failed = 1u;
            }
        }
        if (changed_mvs0_rcg) {
            if (gmsp_live_wr32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CFG_RCGR,
                    orig_mvs0_cfg, &res->writes_videocc) != GMSP_OK ||
                gmsp_live_wr32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CMD_RCGR,
                    (orig_mvs0_cmd & ~GMSP_RCG_CMD_ROOT_OFF) | GMSP_RCG_CMD_UPDATE,
                    &res->writes_videocc) != GMSP_OK) {
                res->restore_failed = 1u;
            }
        }
        if (voted_vcc_xo) {
            if (gmsp_live_wr32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_XO_CBCR,
                    orig_vcc_xo, &res->writes_videocc) != GMSP_OK) {
                res->restore_failed = 1u;
            }
        }
        if (voted_vcc_ahb) {
            if (gmsp_live_wr32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_AHB_CBCR,
                    orig_vcc_ahb, &res->writes_videocc) != GMSP_OK) {
                res->restore_failed = 1u;
            }
        }
        if (voted_vid_axi0) {
            if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AXI0_CBCR,
                    orig_vid_axi0, &res->writes_gcc) != GMSP_OK) {
                res->restore_failed = 1u;
            }
        }
        if (res->mvs0c_uncollapsed) {
            if (gmsp_live_wr32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_GDSCR,
                    orig_mvs0c_gdscr, &res->writes_videocc) != GMSP_OK) {
                res->restore_failed = 1u;
            } else {
                for (i = 0u; i < GMSP_LIVE_GDSC_POLL_ITERS; i++) {
                    if (gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_GDSCR, &cur_val) != GMSP_OK ||
                        (cur_val & GMSP_GDSCR_PWR_ON) == 0u) {
                        break;
                    }
                    gmsp_live_delay_us(io, 10u);
                }
            }
        }
        if (res->videocc_probed) {
            (void)gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_GDSCR, &res->mvs0c_gdscr_after);
        }
        if (voted_vid_xo) {
            if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_XO_CBCR,
                    orig_vid_xo, &res->writes_gcc) != GMSP_OK) {
                res->restore_failed = 1u;
            }
        }
        if (voted_vid_ahb) {
            if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AHB_CBCR,
                    orig_vid_ahb, &res->writes_gcc) != GMSP_OK) {
                res->restore_failed = 1u;
            }
        }
    } else if (res->videocc_probed) {
        (void)gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_GDSCR, &res->mvs0c_gdscr_after);
    }
    (void)gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AHB_CBCR, &res->vid_ahb_after);
    res->writes_iris = 0u;
    res->rc = final_rc;
    return final_rc;
}

/* Safe RCG2 19.2 MHz BI_TCXO switch helper for VideoCC / CamCC opt-in probes. */
static inline int gmsp_rcg2_enable_xo_if_off(const struct gmsp_live_io *io,
    unsigned space, uint32_t cmd_off, uint32_t cfg_off,
    uint32_t *orig_cmd, uint32_t *orig_cfg, uint8_t *changed, uint32_t *wr_cnt)
{
    uint32_t cmd = 0xffffffffu;
    uint32_t cfg = 0xffffffffu;
    uint32_t cur = 0u;
    uint32_t next_cfg;
    unsigned i;

    if (gmsp_live_rd32(io, space, cmd_off, &cmd) != GMSP_OK ||
        gmsp_live_rd32(io, space, cfg_off, &cfg) != GMSP_OK ||
        cmd == 0xffffffffu || cfg == 0xffffffffu) {
        return GMSP_E_IO;
    }
    *orig_cmd = cmd;
    *orig_cfg = cfg;
    *changed = 0u;
    if ((cmd & GMSP_RCG_CMD_ROOT_OFF) == 0u) {
        return GMSP_OK;
    }
    next_cfg = (cfg & ~GMSP_RCG_CFG_MASK) | GMSP_RCG_CFG_XO_19M2;
    if (gmsp_live_wr32(io, space, cfg_off, next_cfg, wr_cnt) != GMSP_OK ||
        gmsp_live_wr32(io, space, cmd_off,
            (cmd & ~GMSP_RCG_CMD_ROOT_OFF) | GMSP_RCG_CMD_UPDATE, wr_cnt) != GMSP_OK) {
        return GMSP_E_IO;
    }
    *changed = 1u;
    for (i = 0u; i < GMSP_LIVE_CLK_POLL_ITERS; i++) {
        if (gmsp_live_rd32(io, space, cmd_off, &cur) != GMSP_OK) {
            return GMSP_E_IO;
        }
        if ((cur & GMSP_RCG_CMD_UPDATE) == 0u) {
            return GMSP_OK;
        }
        gmsp_live_delay_us(io, 10u);
    }
    return GMSP_E_CLOCK_OFF;
}

static inline int gmsp_rcg2_restore(const struct gmsp_live_io *io,
    unsigned space, uint32_t cmd_off, uint32_t cfg_off,
    uint32_t orig_cmd, uint32_t orig_cfg, uint32_t *wr_cnt)
{
    uint32_t cur = 0u;
    unsigned i;
    if (gmsp_live_wr32(io, space, cfg_off, orig_cfg, wr_cnt) != GMSP_OK ||
        gmsp_live_wr32(io, space, cmd_off,
            (orig_cmd & ~GMSP_RCG_CMD_ROOT_OFF) | GMSP_RCG_CMD_UPDATE, wr_cnt) != GMSP_OK) {
        return GMSP_E_IO;
    }
    for (i = 0u; i < GMSP_LIVE_CLK_POLL_ITERS; i++) {
        if (gmsp_live_rd32(io, space, cmd_off, &cur) != GMSP_OK ||
            (cur & GMSP_RCG_CMD_UPDATE) == 0u) {
            break;
        }
        gmsp_live_delay_us(io, 10u);
    }
    return GMSP_OK;
}

/* Release VideoCC MVS0 (vcodec core) branch clock & GDSC ONLY AFTER the caller
 * has executed PAS_SHUTDOWN(9) + SM8650 HPG 6.1.1 MNoC LPI quiesce (or on
 * acquire rollback before PAS/HFI started). */
static inline void gmsp_vpu_mvs0_release(const struct gmsp_live_io *io,
    struct gmsp_vpu_power_lease *lease)
{
    uint32_t cur_val = 0u;
    unsigned i;
    if (!io || !lease) {
        return;
    }
    if (lease->voted_mvs0_clk) {
        if (gmsp_live_wr32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CBCR,
                lease->ro_mvs0_cbcr, &lease->writes_videocc) != GMSP_OK) {
            lease->restore_failed = 1u;
        } else if (!gmsp_cbcr_axi_is_on(lease->ro_mvs0_cbcr)) {
            for (i = 0u; i < GMSP_LIVE_CLK_POLL_ITERS; i++) {
                if (gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CBCR, &cur_val) != GMSP_OK ||
                    (cur_val & GMSP_CBCR_CLK_OFF) != 0u) {
                    break;
                }
                gmsp_live_delay_us(io, 10u);
            }
        }
        lease->voted_mvs0_clk = 0u;
    }
    lease->mvs0_clk_on = 0u;
    if (lease->mvs0_uncollapsed) {
        if (gmsp_live_wr32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_GDSCR,
                lease->ro_mvs0_gdscr, &lease->writes_videocc) != GMSP_OK) {
            lease->restore_failed = 1u;
        } else {
            for (i = 0u; i < GMSP_LIVE_GDSC_POLL_ITERS; i++) {
                if (gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_GDSCR, &cur_val) != GMSP_OK ||
                    (cur_val & GMSP_GDSCR_PWR_ON) == 0u) {
                    break;
                }
                gmsp_live_delay_us(io, 10u);
            }
        }
        lease->mvs0_uncollapsed = 0u;
    }
    lease->mvs0_gdsc_on = 0u;
    lease->mvs0_active = 0u;
}

/* Optional SM8650 MVS0 (vcodec core) power-on helper layered strictly on top of
 * an active MVS0C lease (required by both mainline iris_core.c & OnePlus
 * msm_vidc_iris33.c BEFORE PAS_AUTH_AND_RESET + QCOM_SCM_MP_VIDEO_VAR 0x42000c08). */
static inline int gmsp_vpu_mvs0_acquire(const struct gmsp_live_io *io,
    struct gmsp_vpu_power_lease *lease)
{
    uint32_t cur_val = 0u;
    unsigned i;

    if (!io || !io->read32 || !io->write32 || !lease || !lease->active) {
        return GMSP_E_ARG;
    }
    if (lease->mvs0_active) {
        return GMSP_OK;
    }
    if (gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_GDSCR, &lease->ro_mvs0_gdscr) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CBCR, &lease->ro_mvs0_cbcr) != GMSP_OK ||
        lease->ro_mvs0_gdscr == 0xffffffffu || lease->ro_mvs0_cbcr == 0xffffffffu) {
        return GMSP_E_IO;
    }

    if (!gmsp_gdscr_is_on(lease->ro_mvs0_gdscr)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_GDSCR,
                lease->ro_mvs0_gdscr & ~GMSP_GDSCR_SW_COLLAPSE, &lease->writes_videocc) != GMSP_OK) {
            gmsp_vpu_mvs0_release(io, lease);
            return GMSP_E_IO;
        }
        lease->mvs0_uncollapsed = 1u;
        cur_val = lease->ro_mvs0_gdscr;
        for (i = 0u; i < GMSP_LIVE_GDSC_POLL_ITERS; i++) {
            if (gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_GDSCR, &cur_val) != GMSP_OK) {
                gmsp_vpu_mvs0_release(io, lease);
                return GMSP_E_IO;
            }
            if (gmsp_gdscr_is_on(cur_val)) {
                break;
            }
            gmsp_live_delay_us(io, 10u);
        }
        lease->mvs0_gdscr_on = cur_val;
        if (!gmsp_gdscr_is_on(cur_val)) {
            gmsp_vpu_mvs0_release(io, lease);
            return GMSP_E_GDSC_OFF;
        }
    } else {
        lease->mvs0_gdscr_on = lease->ro_mvs0_gdscr;
    }
    lease->mvs0_gdsc_on = 1u;

    if (!gmsp_cbcr_axi_is_on(lease->ro_mvs0_cbcr)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CBCR,
                lease->ro_mvs0_cbcr | GMSP_CBCR_CLK_ENABLE, &lease->writes_videocc) != GMSP_OK) {
            gmsp_vpu_mvs0_release(io, lease);
            return GMSP_E_IO;
        }
        lease->voted_mvs0_clk = 1u;
    }
    cur_val = lease->ro_mvs0_cbcr;
    for (i = 0u; i < GMSP_LIVE_CLK_POLL_ITERS; i++) {
        if (gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CBCR, &cur_val) != GMSP_OK) {
            gmsp_vpu_mvs0_release(io, lease);
            return GMSP_E_IO;
        }
        if (gmsp_cbcr_axi_is_on(cur_val)) {
            break;
        }
        gmsp_live_delay_us(io, 10u);
    }
    lease->mvs0_cbcr_on = cur_val;
    if (!gmsp_cbcr_axi_is_on(cur_val)) {
        gmsp_vpu_mvs0_release(io, lease);
        return GMSP_E_CLOCK_OFF;
    }
    lease->mvs0_clk_on = 1u;
    lease->mvs0_active = 1u;
    return GMSP_OK;
}

/* Hold VideoCC MVS0C power & clocks open for live Iris VPU PAS 9 / HFIv2 bring-up
 * (using the exact sequence proven live on Ace 5 by platform.vpu.probe). */
static inline void gmsp_vpu_power_release(const struct gmsp_live_io *io,
    struct gmsp_vpu_power_lease *lease)
{
    uint32_t cur_val = 0u;
    unsigned i;
    if (!io || !lease) {
        return;
    }
    if (lease->mvs0_active || lease->voted_mvs0_clk || lease->mvs0_uncollapsed) {
        gmsp_vpu_mvs0_release(io, lease);
    }
    if (lease->voted_mvs0c_clk) {
        if (gmsp_live_wr32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_CBCR,
                lease->orig_mvs0c_cbcr, &lease->writes_videocc) != GMSP_OK) {
            lease->restore_failed = 1u;
        } else if (!gmsp_cbcr_is_on(lease->orig_mvs0c_cbcr)) {
            for (i = 0u; i < GMSP_LIVE_CLK_POLL_ITERS; i++) {
                if (gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_CBCR, &cur_val) != GMSP_OK ||
                    (cur_val & GMSP_CBCR_CLK_OFF) != 0u) {
                    break;
                }
                gmsp_live_delay_us(io, 10u);
            }
        }
        lease->voted_mvs0c_clk = 0u;
    }
    if (lease->changed_mvs0_rcg) {
        if (gmsp_rcg2_restore(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CMD_RCGR,
                GMSP_VIDEOCC_MVS0_CFG_RCGR, lease->orig_mvs0_cmd,
                lease->orig_mvs0_cfg, &lease->writes_videocc) != GMSP_OK) {
            lease->restore_failed = 1u;
        }
        lease->changed_mvs0_rcg = 0u;
    }
    if (lease->voted_vcc_xo) {
        if (gmsp_live_wr32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_XO_CBCR,
                lease->orig_vcc_xo, &lease->writes_videocc) != GMSP_OK) {
            lease->restore_failed = 1u;
        }
        lease->voted_vcc_xo = 0u;
    }
    if (lease->voted_vcc_ahb) {
        if (gmsp_live_wr32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_AHB_CBCR,
                lease->orig_vcc_ahb, &lease->writes_videocc) != GMSP_OK) {
            lease->restore_failed = 1u;
        }
        lease->voted_vcc_ahb = 0u;
    }
    if (lease->voted_vid_axi0) {
        if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AXI0_CBCR,
                lease->orig_vid_axi0, &lease->writes_gcc) != GMSP_OK) {
            lease->restore_failed = 1u;
        }
        lease->voted_vid_axi0 = 0u;
    }
    if (lease->mvs0c_uncollapsed) {
        if (gmsp_live_wr32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_GDSCR,
                lease->orig_mvs0c_gdscr, &lease->writes_videocc) != GMSP_OK) {
            lease->restore_failed = 1u;
        } else {
            for (i = 0u; i < GMSP_LIVE_GDSC_POLL_ITERS; i++) {
                if (gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_GDSCR, &cur_val) != GMSP_OK ||
                    (cur_val & GMSP_GDSCR_PWR_ON) == 0u) {
                    break;
                }
                gmsp_live_delay_us(io, 10u);
            }
        }
        lease->mvs0c_uncollapsed = 0u;
    }
    if (lease->voted_vid_xo) {
        if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_XO_CBCR,
                lease->orig_vid_xo, &lease->writes_gcc) != GMSP_OK) {
            lease->restore_failed = 1u;
        }
        lease->voted_vid_xo = 0u;
    }
    if (lease->voted_vid_ahb) {
        if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AHB_CBCR,
                lease->orig_vid_ahb, &lease->writes_gcc) != GMSP_OK) {
            lease->restore_failed = 1u;
        }
        lease->voted_vid_ahb = 0u;
    }
    lease->active = 0u;
}

static inline int gmsp_vpu_power_acquire(const struct gmsp_live_io *io,
    struct gmsp_vpu_power_lease *lease)
{
    uint32_t cur_val = 0u;
    unsigned i;
    int rc;

    if (!io || !io->read32 || !io->write32 || !lease) {
        return GMSP_E_ARG;
    }
    gmsp_zero(lease, sizeof(*lease));

    if (gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AHB_CBCR, &lease->orig_vid_ahb) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_XO_CBCR, &lease->orig_vid_xo) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AXI0_CBCR, &lease->orig_vid_axi0) != GMSP_OK ||
        lease->orig_vid_ahb == 0xffffffffu || lease->orig_vid_xo == 0xffffffffu ||
        lease->orig_vid_axi0 == 0xffffffffu) {
        return GMSP_E_IO;
    }
    if (!gmsp_cbcr_axi_is_on(lease->orig_vid_ahb)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AHB_CBCR,
                lease->orig_vid_ahb | GMSP_CBCR_CLK_ENABLE, &lease->writes_gcc) != GMSP_OK) {
            gmsp_vpu_power_release(io, lease);
            return GMSP_E_IO;
        }
        lease->voted_vid_ahb = 1u;
    }
    if (!gmsp_cbcr_axi_is_on(lease->orig_vid_xo)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_XO_CBCR,
                lease->orig_vid_xo | GMSP_CBCR_CLK_ENABLE, &lease->writes_gcc) != GMSP_OK) {
            gmsp_vpu_power_release(io, lease);
            return GMSP_E_IO;
        }
        lease->voted_vid_xo = 1u;
    }
    cur_val = lease->orig_vid_ahb;
    for (i = 0u; i < GMSP_LIVE_CLK_POLL_ITERS; i++) {
        if (gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AHB_CBCR, &cur_val) != GMSP_OK) {
            gmsp_vpu_power_release(io, lease);
            return GMSP_E_IO;
        }
        if (gmsp_cbcr_axi_is_on(cur_val)) {
            break;
        }
        gmsp_live_delay_us(io, 10u);
    }
    if (!gmsp_cbcr_axi_is_on(cur_val)) {
        gmsp_vpu_power_release(io, lease);
        return GMSP_E_CLOCK_OFF;
    }
    if (gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_AHB_CBCR, &lease->orig_vcc_ahb) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_XO_CBCR, &lease->orig_vcc_xo) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_GDSCR, &lease->orig_mvs0c_gdscr) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_CBCR, &lease->orig_mvs0c_cbcr) != GMSP_OK ||
        lease->orig_vcc_ahb == 0xffffffffu || lease->orig_vcc_xo == 0xffffffffu ||
        lease->orig_mvs0c_gdscr == 0xffffffffu || lease->orig_mvs0c_cbcr == 0xffffffffu) {
        gmsp_vpu_power_release(io, lease);
        return GMSP_E_IO;
    }
    if (!gmsp_gdscr_is_on(lease->orig_mvs0c_gdscr)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_GDSCR,
                lease->orig_mvs0c_gdscr & ~GMSP_GDSCR_SW_COLLAPSE, &lease->writes_videocc) != GMSP_OK) {
            gmsp_vpu_power_release(io, lease);
            return GMSP_E_IO;
        }
        lease->mvs0c_uncollapsed = 1u;
        cur_val = lease->orig_mvs0c_gdscr;
        for (i = 0u; i < GMSP_LIVE_GDSC_POLL_ITERS; i++) {
            if (gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_GDSCR, &cur_val) != GMSP_OK) {
                gmsp_vpu_power_release(io, lease);
                return GMSP_E_IO;
            }
            if (gmsp_gdscr_is_on(cur_val)) {
                break;
            }
            gmsp_live_delay_us(io, 10u);
        }
        if (!gmsp_gdscr_is_on(cur_val)) {
            gmsp_vpu_power_release(io, lease);
            return GMSP_E_GDSC_OFF;
        }
    }
    if (!gmsp_cbcr_axi_is_on(lease->orig_vcc_ahb)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_AHB_CBCR,
                lease->orig_vcc_ahb | GMSP_CBCR_CLK_ENABLE, &lease->writes_videocc) != GMSP_OK) {
            gmsp_vpu_power_release(io, lease);
            return GMSP_E_IO;
        }
        lease->voted_vcc_ahb = 1u;
    }
    if (!gmsp_cbcr_axi_is_on(lease->orig_vcc_xo)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_XO_CBCR,
                lease->orig_vcc_xo | GMSP_CBCR_CLK_ENABLE, &lease->writes_videocc) != GMSP_OK) {
            gmsp_vpu_power_release(io, lease);
            return GMSP_E_IO;
        }
        lease->voted_vcc_xo = 1u;
    }
    if (!gmsp_cbcr_axi_is_on(lease->orig_vid_axi0)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AXI0_CBCR,
                lease->orig_vid_axi0 | GMSP_CBCR_CLK_ENABLE, &lease->writes_gcc) != GMSP_OK) {
            gmsp_vpu_power_release(io, lease);
            return GMSP_E_IO;
        }
        lease->voted_vid_axi0 = 1u;
    }
    rc = gmsp_rcg2_enable_xo_if_off(io, GMSP_SPACE_VIDEOCC,
        GMSP_VIDEOCC_MVS0_CMD_RCGR, GMSP_VIDEOCC_MVS0_CFG_RCGR,
        &lease->orig_mvs0_cmd, &lease->orig_mvs0_cfg,
        &lease->changed_mvs0_rcg, &lease->writes_videocc);
    if (rc != GMSP_OK) {
        gmsp_vpu_power_release(io, lease);
        return rc;
    }
    if (!gmsp_cbcr_is_on(lease->orig_mvs0c_cbcr)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_CBCR,
                lease->orig_mvs0c_cbcr | GMSP_CBCR_CLK_ENABLE, &lease->writes_videocc) != GMSP_OK) {
            gmsp_vpu_power_release(io, lease);
            return GMSP_E_IO;
        }
        lease->voted_mvs0c_clk = 1u;
    }
    cur_val = lease->orig_mvs0c_cbcr;
    for (i = 0u; i < GMSP_LIVE_CLK_POLL_ITERS; i++) {
        if (gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0C_CBCR, &cur_val) != GMSP_OK) {
            gmsp_vpu_power_release(io, lease);
            return GMSP_E_IO;
        }
        if (gmsp_cbcr_is_on(cur_val)) {
            break;
        }
        gmsp_live_delay_us(io, 10u);
    }
    if (!gmsp_cbcr_is_on(cur_val)) {
        gmsp_vpu_power_release(io, lease);
        return GMSP_E_CLOCK_OFF;
    }
    /* Read-only diagnostic snapshots of MVS0 GDSC/CBCR and real video_cc_xo_clk
     * (0x8124 in videocc-pineapple.c). Keep gmsp_vpu_power_acquire strictly
     * MVS0C-only so platform.vpu.pas never writes MVS0; full HFI callers opt
     * into gmsp_vpu_mvs0_acquire() + HPG 6.1.1 MNoC LPI teardown explicitly. */
    (void)gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_GDSCR, &lease->ro_mvs0_gdscr);
    (void)gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CBCR, &lease->ro_mvs0_cbcr);
    (void)gmsp_live_rd32(io, GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_XO_CBCR, &lease->ro_xo_clk_cbcr);
    lease->active = 1u;
    return GMSP_OK;
}

static inline void gmsp_cam_power_release(const struct gmsp_live_io *io,
    struct gmsp_cam_power_lease *lease)
{
    uint32_t cur_val = 0u;
    unsigned i;

    if (!io || !io->read32 || !io->write32 || !lease) {
        return;
    }
    if (lease->voted_icp_clk) {
        if (gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_CLK_CBCR,
                lease->orig_icp_clk, &lease->writes_camcc) != GMSP_OK) {
            lease->restore_failed = 1u;
        }
        lease->voted_icp_clk = 0u;
    }
    if (lease->voted_extra_mask) {
        static const uint32_t extra_regs[6] = {
            GMSP_CAMCC_CAMNOC_DCD_XO_CBCR, GMSP_CAMCC_CAMNOC_XO_CBCR,
            GMSP_CAMCC_QDSS_DEBUG_XO_CBCR, GMSP_CAMCC_GDSC_CBCR,
            GMSP_CAMCC_DRV_XO_CBCR, GMSP_CAMCC_DRV_AHB_CBCR
        };
        const uint32_t extra_orig[6] = {
            lease->orig_camnoc_dcd_xo, lease->orig_camnoc_xo,
            lease->orig_qdss_debug_xo, lease->orig_gdsc_clk,
            lease->orig_drv_xo, lease->orig_drv_ahb
        };
        unsigned ei;
        for (ei = 6u; ei > 0u; --ei) {
            unsigned idx = ei - 1u;
            if ((lease->voted_extra_mask & (uint8_t)(1u << idx)) != 0u) {
                if (gmsp_live_wr32(io, GMSP_SPACE_CAMCC, extra_regs[idx],
                        extra_orig[idx], &lease->writes_camcc) != GMSP_OK) {
                    lease->restore_failed = 1u;
                }
            }
        }
        lease->voted_extra_mask = 0u;
    }
    if (lease->voted_camnoc_nrt) {
        if (gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CAMNOC_NRT_CBCR,
                lease->orig_camnoc_nrt, &lease->writes_camcc) != GMSP_OK) {
            lease->restore_failed = 1u;
        }
        lease->voted_camnoc_nrt = 0u;
    }
    if (lease->voted_camnoc_rt) {
        if (gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CAMNOC_RT_CBCR,
                lease->orig_camnoc_rt, &lease->writes_camcc) != GMSP_OK) {
            lease->restore_failed = 1u;
        }
        lease->voted_camnoc_rt = 0u;
    }
    if (lease->changed_camnoc_rcg) {
        if (gmsp_rcg2_restore(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CAMNOC_RT_CMD_RCGR,
                GMSP_CAMCC_CAMNOC_RT_CFG_RCGR, lease->orig_camnoc_cmd, lease->orig_camnoc_cfg,
                &lease->writes_camcc) != GMSP_OK) {
            lease->restore_failed = 1u;
        }
        lease->changed_camnoc_rcg = 0u;
    }
    if (lease->voted_cpas_fast_ahb) {
        if (gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CPAS_FAST_AHB_CBCR,
                lease->orig_cpas_fast_ahb, &lease->writes_camcc) != GMSP_OK) {
            lease->restore_failed = 1u;
        }
        lease->voted_cpas_fast_ahb = 0u;
    }
    if (lease->voted_icp_ahb) {
        if (gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_AHB_CBCR,
                lease->orig_icp_ahb, &lease->writes_camcc) != GMSP_OK) {
            lease->restore_failed = 1u;
        }
        lease->voted_icp_ahb = 0u;
    }
    if (lease->changed_icp_rcg) {
        if (gmsp_rcg2_restore(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_CMD_RCGR,
                GMSP_CAMCC_ICP_CFG_RCGR, lease->orig_icp_cmd, lease->orig_icp_cfg,
                &lease->writes_camcc) != GMSP_OK) {
            lease->restore_failed = 1u;
        }
        lease->changed_icp_rcg = 0u;
    }
    if (lease->voted_core_ahb) {
        if (gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CORE_AHB_CBCR,
                lease->orig_core_ahb, &lease->writes_camcc) != GMSP_OK) {
            lease->restore_failed = 1u;
        }
        lease->voted_core_ahb = 0u;
    }
    if (lease->voted_cpas_ahb) {
        if (gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CPAS_AHB_CBCR,
                lease->orig_cpas_ahb, &lease->writes_camcc) != GMSP_OK) {
            lease->restore_failed = 1u;
        }
        lease->voted_cpas_ahb = 0u;
    }
    if (lease->changed_fast_rcg) {
        if (gmsp_rcg2_restore(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_FAST_AHB_CMD_RCGR,
                GMSP_CAMCC_FAST_AHB_CFG_RCGR, lease->orig_fast_cmd, lease->orig_fast_cfg,
                &lease->writes_camcc) != GMSP_OK) {
            lease->restore_failed = 1u;
        }
        lease->changed_fast_rcg = 0u;
    }
    if (lease->changed_slow_rcg) {
        if (gmsp_rcg2_restore(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_SLOW_AHB_CMD_RCGR,
                GMSP_CAMCC_SLOW_AHB_CFG_RCGR, lease->orig_slow_cmd, lease->orig_slow_cfg,
                &lease->writes_camcc) != GMSP_OK) {
            lease->restore_failed = 1u;
        }
        lease->changed_slow_rcg = 0u;
    }
    if (lease->voted_cam_sf_axi) {
        if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_SF_AXI_CBCR,
                lease->orig_cam_sf_axi, &lease->writes_gcc) != GMSP_OK) {
            lease->restore_failed = 1u;
        }
        lease->voted_cam_sf_axi = 0u;
    }
    if (lease->voted_cam_hf_axi) {
        if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_HF_AXI_CBCR,
                lease->orig_cam_hf_axi, &lease->writes_gcc) != GMSP_OK) {
            lease->restore_failed = 1u;
        }
        lease->voted_cam_hf_axi = 0u;
    }
    if (lease->titan_uncollapsed) {
        if (gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_TITAN_TOP_GDSCR,
                lease->orig_titan_gdscr, &lease->writes_camcc) != GMSP_OK) {
            lease->restore_failed = 1u;
        } else {
            for (i = 0u; i < GMSP_LIVE_GDSC_POLL_ITERS; i++) {
                if (gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_TITAN_TOP_GDSCR, &cur_val) != GMSP_OK ||
                    (cur_val & GMSP_GDSCR_PWR_ON) == 0u) {
                    break;
                }
                gmsp_live_delay_us(io, 10u);
            }
        }
        lease->titan_uncollapsed = 0u;
    }
    if (lease->voted_cam_xo) {
        if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_XO_CBCR,
                lease->orig_cam_xo, &lease->writes_gcc) != GMSP_OK) {
            lease->restore_failed = 1u;
        }
        lease->voted_cam_xo = 0u;
    }
    if (lease->voted_cam_ahb) {
        if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_AHB_CBCR,
                lease->orig_cam_ahb, &lease->writes_gcc) != GMSP_OK) {
            lease->restore_failed = 1u;
        }
        lease->voted_cam_ahb = 0u;
    }
    lease->active = 0u;
}

static inline int gmsp_cam_power_acquire(const struct gmsp_live_io *io,
    struct gmsp_cam_power_lease *lease)
{
    uint32_t cur_val = 0u;
    unsigned i;
    int rc;

    if (!io || !io->read32 || !io->write32 || !lease) {
        return GMSP_E_ARG;
    }
    gmsp_zero(lease, sizeof(*lease));

    if (gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_AHB_CBCR, &lease->orig_cam_ahb) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_XO_CBCR, &lease->orig_cam_xo) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_HF_AXI_CBCR, &lease->orig_cam_hf_axi) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_SF_AXI_CBCR, &lease->orig_cam_sf_axi) != GMSP_OK ||
        lease->orig_cam_ahb == 0xffffffffu || lease->orig_cam_xo == 0xffffffffu ||
        lease->orig_cam_hf_axi == 0xffffffffu || lease->orig_cam_sf_axi == 0xffffffffu) {
        return GMSP_E_IO;
    }
    if (!gmsp_cbcr_axi_is_on(lease->orig_cam_ahb)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_AHB_CBCR,
                lease->orig_cam_ahb | GMSP_CBCR_CLK_ENABLE, &lease->writes_gcc) != GMSP_OK) {
            gmsp_cam_power_release(io, lease);
            return GMSP_E_IO;
        }
        lease->voted_cam_ahb = 1u;
    }
    if (!gmsp_cbcr_axi_is_on(lease->orig_cam_xo)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_XO_CBCR,
                lease->orig_cam_xo | GMSP_CBCR_CLK_ENABLE, &lease->writes_gcc) != GMSP_OK) {
            gmsp_cam_power_release(io, lease);
            return GMSP_E_IO;
        }
        lease->voted_cam_xo = 1u;
    }
    cur_val = lease->orig_cam_ahb;
    for (i = 0u; i < GMSP_LIVE_CLK_POLL_ITERS; i++) {
        if (gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_AHB_CBCR, &cur_val) != GMSP_OK) {
            gmsp_cam_power_release(io, lease);
            return GMSP_E_IO;
        }
        if (gmsp_cbcr_axi_is_on(cur_val)) {
            break;
        }
        gmsp_live_delay_us(io, 10u);
    }
    if (!gmsp_cbcr_axi_is_on(cur_val)) {
        gmsp_cam_power_release(io, lease);
        return GMSP_E_CLOCK_OFF;
    }

    if (gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_TITAN_TOP_GDSCR, &lease->orig_titan_gdscr) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CPAS_AHB_CBCR, &lease->orig_cpas_ahb) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CORE_AHB_CBCR, &lease->orig_core_ahb) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_AHB_CBCR, &lease->orig_icp_ahb) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_CLK_CBCR, &lease->orig_icp_clk) != GMSP_OK ||
        lease->orig_titan_gdscr == 0xffffffffu) {
        gmsp_cam_power_release(io, lease);
        return GMSP_E_IO;
    }

    cur_val = lease->orig_titan_gdscr;
    if (!gmsp_gdscr_is_on(lease->orig_titan_gdscr)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_TITAN_TOP_GDSCR,
                lease->orig_titan_gdscr & ~GMSP_GDSCR_SW_COLLAPSE, &lease->writes_camcc) != GMSP_OK) {
            gmsp_cam_power_release(io, lease);
            return GMSP_E_IO;
        }
        lease->titan_uncollapsed = 1u;
        for (i = 0u; i < GMSP_LIVE_GDSC_POLL_ITERS; i++) {
            if (gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_TITAN_TOP_GDSCR, &cur_val) != GMSP_OK) {
                gmsp_cam_power_release(io, lease);
                return GMSP_E_IO;
            }
            if (gmsp_gdscr_is_on(cur_val)) {
                break;
            }
            gmsp_live_delay_us(io, 10u);
        }
        if (!gmsp_gdscr_is_on(cur_val)) {
            gmsp_cam_power_release(io, lease);
            return GMSP_E_GDSC_OFF;
        }
    }
    lease->titan_gdscr_on = cur_val;

    if (!gmsp_cbcr_axi_is_on(lease->orig_cam_hf_axi)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_HF_AXI_CBCR,
                lease->orig_cam_hf_axi | GMSP_CBCR_CLK_ENABLE, &lease->writes_gcc) != GMSP_OK) {
            gmsp_cam_power_release(io, lease);
            return GMSP_E_IO;
        }
        lease->voted_cam_hf_axi = 1u;
    }
    if (!gmsp_cbcr_axi_is_on(lease->orig_cam_sf_axi)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_SF_AXI_CBCR,
                lease->orig_cam_sf_axi | GMSP_CBCR_CLK_ENABLE, &lease->writes_gcc) != GMSP_OK) {
            gmsp_cam_power_release(io, lease);
            return GMSP_E_IO;
        }
        lease->voted_cam_sf_axi = 1u;
    }

    rc = gmsp_rcg2_enable_xo_if_off(io, GMSP_SPACE_CAMCC,
        GMSP_CAMCC_SLOW_AHB_CMD_RCGR, GMSP_CAMCC_SLOW_AHB_CFG_RCGR,
        &lease->orig_slow_cmd, &lease->orig_slow_cfg,
        &lease->changed_slow_rcg, &lease->writes_camcc);
    if (rc != GMSP_OK) {
        gmsp_cam_power_release(io, lease);
        return rc;
    }
    rc = gmsp_rcg2_enable_xo_if_off(io, GMSP_SPACE_CAMCC,
        GMSP_CAMCC_FAST_AHB_CMD_RCGR, GMSP_CAMCC_FAST_AHB_CFG_RCGR,
        &lease->orig_fast_cmd, &lease->orig_fast_cfg,
        &lease->changed_fast_rcg, &lease->writes_camcc);
    if (rc != GMSP_OK) {
        gmsp_cam_power_release(io, lease);
        return rc;
    }
    rc = gmsp_rcg2_enable_xo_if_off(io, GMSP_SPACE_CAMCC,
        GMSP_CAMCC_ICP_CMD_RCGR, GMSP_CAMCC_ICP_CFG_RCGR,
        &lease->orig_icp_cmd, &lease->orig_icp_cfg,
        &lease->changed_icp_rcg, &lease->writes_camcc);
    if (rc != GMSP_OK) {
        gmsp_cam_power_release(io, lease);
        return rc;
    }

    if (!gmsp_cbcr_is_on(lease->orig_cpas_ahb)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CPAS_AHB_CBCR,
                lease->orig_cpas_ahb | GMSP_CBCR_CLK_ENABLE, &lease->writes_camcc) != GMSP_OK) {
            gmsp_cam_power_release(io, lease);
            return GMSP_E_IO;
        }
        lease->voted_cpas_ahb = 1u;
    }
    if (!gmsp_cbcr_is_on(lease->orig_core_ahb)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CORE_AHB_CBCR,
                lease->orig_core_ahb | GMSP_CBCR_CLK_ENABLE, &lease->writes_camcc) != GMSP_OK) {
            gmsp_cam_power_release(io, lease);
            return GMSP_E_IO;
        }
        lease->voted_core_ahb = 1u;
    }
    cur_val = lease->orig_cpas_ahb;
    for (i = 0u; i < GMSP_LIVE_CLK_POLL_ITERS; i++) {
        if (gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CPAS_AHB_CBCR, &cur_val) != GMSP_OK) {
            gmsp_cam_power_release(io, lease);
            return GMSP_E_IO;
        }
        if (gmsp_cbcr_is_on(cur_val)) {
            break;
        }
        gmsp_live_delay_us(io, 10u);
    }
    if (!gmsp_cbcr_is_on(cur_val)) {
        gmsp_cam_power_release(io, lease);
        return GMSP_E_CLOCK_OFF;
    }

    if (!gmsp_cbcr_is_on(lease->orig_icp_ahb)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_AHB_CBCR,
                lease->orig_icp_ahb | GMSP_CBCR_CLK_ENABLE, &lease->writes_camcc) != GMSP_OK) {
            gmsp_cam_power_release(io, lease);
            return GMSP_E_IO;
        }
        lease->voted_icp_ahb = 1u;
    }
    if (!gmsp_cbcr_is_on(lease->orig_icp_clk)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_CLK_CBCR,
                lease->orig_icp_clk | GMSP_CBCR_CLK_ENABLE, &lease->writes_camcc) != GMSP_OK) {
            gmsp_cam_power_release(io, lease);
            return GMSP_E_IO;
        }
        lease->voted_icp_clk = 1u;
    }
    cur_val = lease->orig_icp_ahb;
    for (i = 0u; i < GMSP_LIVE_CLK_POLL_ITERS; i++) {
        if (gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_AHB_CBCR, &cur_val) != GMSP_OK) {
            gmsp_cam_power_release(io, lease);
            return GMSP_E_IO;
        }
        if (gmsp_cbcr_is_on(cur_val)) {
            break;
        }
        gmsp_live_delay_us(io, 10u);
    }
    lease->icp_ahb_on = cur_val;
    if (!gmsp_cbcr_is_on(cur_val)) {
        gmsp_cam_power_release(io, lease);
        return GMSP_E_CLOCK_OFF;
    }
    (void)gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_CLK_CBCR, &lease->icp_clk_on);
    lease->active = 1u;
    return GMSP_OK;
}

/* Optional SM8650 CAMNOC AXI (RT + NRT) + CPAS_FAST_AHB clock enable for live
 * Camera ICP v2.1 HFI DMA across apps_smmu@15000000 (SID 0x1820). Released
 * automatically by gmsp_cam_power_release(). */
static inline int gmsp_cam_noc_acquire(const struct gmsp_live_io *io,
    struct gmsp_cam_power_lease *lease)
{
    uint32_t cur_val = 0u;
    unsigned i;
    int rc;

    if (!io || !io->read32 || !io->write32 || !lease || !lease->active) {
        return GMSP_E_ARG;
    }
    if (gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CPAS_FAST_AHB_CBCR, &lease->orig_cpas_fast_ahb) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CAMNOC_RT_CBCR, &lease->orig_camnoc_rt) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CAMNOC_NRT_CBCR, &lease->orig_camnoc_nrt) != GMSP_OK) {
        return GMSP_E_IO;
    }
    if (!gmsp_cbcr_is_on(lease->orig_cpas_fast_ahb)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CPAS_FAST_AHB_CBCR,
                lease->orig_cpas_fast_ahb | GMSP_CBCR_CLK_ENABLE, &lease->writes_camcc) != GMSP_OK) {
            return GMSP_E_IO;
        }
        lease->voted_cpas_fast_ahb = 1u;
    }
    rc = gmsp_rcg2_enable_xo_if_off(io, GMSP_SPACE_CAMCC,
        GMSP_CAMCC_CAMNOC_RT_CMD_RCGR, GMSP_CAMCC_CAMNOC_RT_CFG_RCGR,
        &lease->orig_camnoc_cmd, &lease->orig_camnoc_cfg,
        &lease->changed_camnoc_rcg, &lease->writes_camcc);
    if (rc != GMSP_OK) {
        return rc;
    }
    if (!gmsp_cbcr_is_on(lease->orig_camnoc_rt)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CAMNOC_RT_CBCR,
                lease->orig_camnoc_rt | GMSP_CBCR_CLK_ENABLE, &lease->writes_camcc) != GMSP_OK) {
            return GMSP_E_IO;
        }
        lease->voted_camnoc_rt = 1u;
    }
    if (!gmsp_cbcr_is_on(lease->orig_camnoc_nrt)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CAMNOC_NRT_CBCR,
                lease->orig_camnoc_nrt | GMSP_CBCR_CLK_ENABLE, &lease->writes_camcc) != GMSP_OK) {
            return GMSP_E_IO;
        }
        lease->voted_camnoc_nrt = 1u;
    }
    cur_val = lease->orig_camnoc_nrt;
    for (i = 0u; i < GMSP_LIVE_CLK_POLL_ITERS; i++) {
        if (gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CAMNOC_NRT_CBCR, &cur_val) != GMSP_OK) {
            return GMSP_E_IO;
        }
        if (gmsp_cbcr_is_on(cur_val)) {
            break;
        }
        gmsp_live_delay_us(io, 10u);
    }
    lease->camnoc_nrt_on = cur_val;
    if (!gmsp_cbcr_is_on(cur_val)) {
        return GMSP_E_CLOCK_OFF;
    }
    /* Best-effort enable CamNOC XO/DCD_XO + QDSS_DEBUG_XO + GDSC_CLK + DRV clocks
     * required by Titan 880 CPAS/ICP v2.1 (camcc-pineapple.c & Ace 5 runtime.dts). */
    {
        static const uint32_t extra_regs[6] = {
            GMSP_CAMCC_CAMNOC_DCD_XO_CBCR, GMSP_CAMCC_CAMNOC_XO_CBCR,
            GMSP_CAMCC_QDSS_DEBUG_XO_CBCR, GMSP_CAMCC_GDSC_CBCR,
            GMSP_CAMCC_DRV_XO_CBCR, GMSP_CAMCC_DRV_AHB_CBCR
        };
        uint32_t *extra_orig[6];
        unsigned ei;
        extra_orig[0] = &lease->orig_camnoc_dcd_xo;
        extra_orig[1] = &lease->orig_camnoc_xo;
        extra_orig[2] = &lease->orig_qdss_debug_xo;
        extra_orig[3] = &lease->orig_gdsc_clk;
        extra_orig[4] = &lease->orig_drv_xo;
        extra_orig[5] = &lease->orig_drv_ahb;
        for (ei = 0u; ei < 6u; ++ei) {
            uint32_t v = 0u;
            if (gmsp_live_rd32(io, GMSP_SPACE_CAMCC, extra_regs[ei], &v) == GMSP_OK &&
                v != 0xffffffffu) {
                *extra_orig[ei] = v;
                if (!gmsp_cbcr_is_on(v)) {
                    if (gmsp_live_wr32(io, GMSP_SPACE_CAMCC, extra_regs[ei],
                            v | GMSP_CBCR_CLK_ENABLE, &lease->writes_camcc) == GMSP_OK) {
                        lease->voted_extra_mask |= (uint8_t)(1u << ei);
                    }
                }
            }
        }
    }
    return GMSP_OK;
}

/* Complete double-opt-in Titan 880 Camera hardware probe (platform.cam.probe).
 *   1. Temporarily enables GCC_CAMERA_AHB_CLK (0x26004) + GCC_CAMERA_XO_CLK (0x26028).
 *   2. Captures full read-only CamCC v2 (0x0ade0000) GDSC/CBCR/PLL0 snapshot.
 *   3. If try_titan_top_enable==1 and CAM_CC_TITAN_TOP_GDSCR (0x132bc) is collapsed,
 *      attempts bounded SW uncollapse (immediately failing closed if PWR_ON=0).
 *   4. When TITAN_TOP_GDSCR PWR_ON=1, enables safe 19.2 MHz XO on SLOW/FAST AHB +
 *      CPAS_AHB/CORE_AHB + HF/SF AXI clocks and reads Titan 880 CPAS (0x0ac13000)
 *      CAM_VERSION/CPAS_VERSION/HW_CAPS (ZERO writes to CPAS/ICP/CCI/sensors/TLMM!).
 *   5. Optionally enables ICP_AHB/ICP_CLK & CCI0_CLK (19.2 MHz XO) to read ICP v2.1
 *      (0x0ac01000) & CCI0 (0x0ac15000) hardware version registers read-only.
 *   6. Unconditionally restores all CamCC & GCC clocks/GDSCs in reverse order. */
static inline int gmsp_cam_live_probe(const struct gmsp_live_io *io,
    const struct gmsp_cam_probe_cfg *cfg_in, struct gmsp_cam_probe_result *res)
{
    struct gmsp_cam_probe_cfg cfg;
    uint32_t orig_cam_ahb = 0xffffffffu;
    uint32_t orig_cam_xo = 0xffffffffu;
    uint32_t orig_cam_hf_axi = 0xffffffffu;
    uint32_t orig_cam_sf_axi = 0xffffffffu;
    uint32_t orig_titan_gdscr = 0xffffffffu;
    uint32_t orig_cpas_ahb = 0xffffffffu;
    uint32_t orig_core_ahb = 0xffffffffu;
    uint32_t orig_icp_ahb = 0xffffffffu;
    uint32_t orig_icp_clk = 0xffffffffu;
    uint32_t orig_cci0_clk = 0xffffffffu;
    uint32_t orig_slow_cmd = 0u;
    uint32_t orig_slow_cfg = 0u;
    uint32_t orig_fast_cmd = 0u;
    uint32_t orig_fast_cfg = 0u;
    uint32_t orig_icp_cmd = 0u;
    uint32_t orig_icp_cfg = 0u;
    uint32_t orig_cci0_cmd = 0u;
    uint32_t orig_cci0_cfg = 0u;
    uint32_t cur_val = 0u;
    uint8_t voted_cam_ahb = 0u;
    uint8_t voted_cam_xo = 0u;
    uint8_t voted_cam_hf_axi = 0u;
    uint8_t voted_cam_sf_axi = 0u;
    uint8_t changed_slow_rcg = 0u;
    uint8_t changed_fast_rcg = 0u;
    uint8_t changed_icp_rcg = 0u;
    uint8_t changed_cci0_rcg = 0u;
    uint8_t voted_cpas_ahb = 0u;
    uint8_t voted_core_ahb = 0u;
    uint8_t voted_icp_ahb = 0u;
    uint8_t voted_icp_clk = 0u;
    uint8_t voted_cci0_clk = 0u;
    unsigned i;
    int final_rc = GMSP_OK;

    if (!io || !io->read32 || !io->write32 || !res) {
        return GMSP_E_ARG;
    }
    gmsp_zero(res, sizeof(*res));
    if (cfg_in) {
        cfg = *cfg_in;
    } else {
        gmsp_cam_probe_default_cfg(&cfg);
    }

    /* 1. Snapshot & enable GCC_CAMERA_AHB_CLK (0x26004) + GCC_CAMERA_XO_CLK (0x26028). */
    if (gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_AHB_CBCR, &orig_cam_ahb) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_XO_CBCR, &orig_cam_xo) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_HF_AXI_CBCR, &orig_cam_hf_axi) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_SF_AXI_CBCR, &orig_cam_sf_axi) != GMSP_OK ||
        orig_cam_ahb == 0xffffffffu || orig_cam_xo == 0xffffffffu ||
        orig_cam_hf_axi == 0xffffffffu || orig_cam_sf_axi == 0xffffffffu) {
        res->step_failed = GMSP_CAM_STEP_GCC_CLK;
        res->rc = GMSP_E_IO;
        return GMSP_E_IO;
    }
    res->cam_ahb_before = orig_cam_ahb;
    res->cam_xo_before = orig_cam_xo;
    res->cam_hf_axi_before = orig_cam_hf_axi;
    res->cam_sf_axi_before = orig_cam_sf_axi;

    if (!gmsp_cbcr_axi_is_on(orig_cam_ahb)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_AHB_CBCR,
                orig_cam_ahb | GMSP_CBCR_CLK_ENABLE, &res->writes_gcc) != GMSP_OK) {
            res->step_failed = GMSP_CAM_STEP_GCC_CLK;
            final_rc = GMSP_E_IO;
            goto restore;
        }
        voted_cam_ahb = 1u;
    }
    if (!gmsp_cbcr_axi_is_on(orig_cam_xo)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_XO_CBCR,
                orig_cam_xo | GMSP_CBCR_CLK_ENABLE, &res->writes_gcc) != GMSP_OK) {
            res->step_failed = GMSP_CAM_STEP_GCC_CLK;
            final_rc = GMSP_E_IO;
            goto restore;
        }
        voted_cam_xo = 1u;
    }
    cur_val = orig_cam_ahb;
    for (i = 0u; i < GMSP_LIVE_CLK_POLL_ITERS; i++) {
        if (gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_AHB_CBCR, &cur_val) != GMSP_OK) {
            res->step_failed = GMSP_CAM_STEP_GCC_CLK;
            final_rc = GMSP_E_IO;
            goto restore;
        }
        if (gmsp_cbcr_axi_is_on(cur_val)) {
            break;
        }
        gmsp_live_delay_us(io, 10u);
    }
    if (!gmsp_cbcr_axi_is_on(cur_val)) {
        res->step_failed = GMSP_CAM_STEP_GCC_CLK;
        final_rc = GMSP_E_CLOCK_OFF;
        goto restore;
    }

    /* 2. Read full CamCC v2 (0x0ade0000) snapshot. */
    if (gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_PLL0_MODE, &res->pll0_mode) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_TITAN_TOP_GDSCR, &orig_titan_gdscr) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_BPS_GDSCR, &res->bps_gdscr) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_IPE0_GDSCR, &res->ipe0_gdscr) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_IFE0_GDSCR, &res->ife0_gdscr) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CPAS_AHB_CBCR, &orig_cpas_ahb) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CORE_AHB_CBCR, &orig_core_ahb) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_AHB_CBCR, &orig_icp_ahb) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_CLK_CBCR, &orig_icp_clk) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CCI0_CBCR, &orig_cci0_clk) != GMSP_OK ||
        orig_titan_gdscr == 0xffffffffu) {
        res->step_failed = GMSP_CAM_STEP_CAMCC;
        final_rc = GMSP_E_IO;
        goto restore;
    }
    res->camcc_probed = 1u;
    res->titan_gdscr_before = orig_titan_gdscr;
    res->cpas_ahb_cbcr = orig_cpas_ahb;
    res->core_ahb_cbcr = orig_core_ahb;
    res->icp_ahb_cbcr = orig_icp_ahb;
    res->icp_clk_cbcr = orig_icp_clk;
    res->cci0_cbcr = orig_cci0_clk;
    res->titan_gdsc_on = gmsp_gdscr_is_on(orig_titan_gdscr);

    /* 3. Bounded TITAN_TOP_GDSCR (0x132bc) uncollapse if collapsed. */
    if (!res->titan_gdsc_on) {
        if (!cfg.try_titan_top_enable) {
            res->step_failed = GMSP_CAM_STEP_TITAN_GDSC;
            final_rc = GMSP_E_GDSC_OFF;
            goto restore;
        }
        if (gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_TITAN_TOP_GDSCR,
                orig_titan_gdscr & ~GMSP_GDSCR_SW_COLLAPSE, &res->writes_camcc) != GMSP_OK) {
            res->step_failed = GMSP_CAM_STEP_TITAN_GDSC;
            final_rc = GMSP_E_IO;
            goto restore;
        }
        res->titan_uncollapsed = 1u;
        cur_val = orig_titan_gdscr;
        for (i = 0u; i < GMSP_LIVE_GDSC_POLL_ITERS; i++) {
            if (gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_TITAN_TOP_GDSCR, &cur_val) != GMSP_OK) {
                res->step_failed = GMSP_CAM_STEP_TITAN_GDSC;
                final_rc = GMSP_E_IO;
                goto restore;
            }
            if (gmsp_gdscr_is_on(cur_val)) {
                res->titan_gdsc_on = 1u;
                break;
            }
            gmsp_live_delay_us(io, 10u);
        }
        if (!res->titan_gdsc_on) {
            res->titan_requires_rpmh = 1u;
            res->step_failed = GMSP_CAM_STEP_TITAN_GDSC;
            final_rc = GMSP_E_GDSC_OFF;
            goto restore;
        }
    }

    /* 4. Enable safe 19.2 MHz XO on SLOW/FAST AHB + GCC HF/SF AXI + CPAS/CORE AHB clocks. */
    if (!gmsp_cbcr_axi_is_on(orig_cam_hf_axi)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_HF_AXI_CBCR,
                orig_cam_hf_axi | GMSP_CBCR_CLK_ENABLE, &res->writes_gcc) != GMSP_OK) {
            res->step_failed = GMSP_CAM_STEP_CPAS_CLK;
            final_rc = GMSP_E_IO;
            goto restore;
        }
        voted_cam_hf_axi = 1u;
    }
    if (!gmsp_cbcr_axi_is_on(orig_cam_sf_axi)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_SF_AXI_CBCR,
                orig_cam_sf_axi | GMSP_CBCR_CLK_ENABLE, &res->writes_gcc) != GMSP_OK) {
            res->step_failed = GMSP_CAM_STEP_CPAS_CLK;
            final_rc = GMSP_E_IO;
            goto restore;
        }
        voted_cam_sf_axi = 1u;
    }
    if (gmsp_rcg2_enable_xo_if_off(io, GMSP_SPACE_CAMCC,
            GMSP_CAMCC_SLOW_AHB_CMD_RCGR, GMSP_CAMCC_SLOW_AHB_CFG_RCGR,
            &orig_slow_cmd, &orig_slow_cfg, &changed_slow_rcg, &res->writes_camcc) != GMSP_OK ||
        gmsp_rcg2_enable_xo_if_off(io, GMSP_SPACE_CAMCC,
            GMSP_CAMCC_FAST_AHB_CMD_RCGR, GMSP_CAMCC_FAST_AHB_CFG_RCGR,
            &orig_fast_cmd, &orig_fast_cfg, &changed_fast_rcg, &res->writes_camcc) != GMSP_OK) {
        res->step_failed = GMSP_CAM_STEP_CPAS_CLK;
        final_rc = GMSP_E_CLOCK_OFF;
        goto restore;
    }
    if (!gmsp_cbcr_is_on(orig_cpas_ahb)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CPAS_AHB_CBCR,
                orig_cpas_ahb | GMSP_CBCR_CLK_ENABLE, &res->writes_camcc) != GMSP_OK) {
            res->step_failed = GMSP_CAM_STEP_CPAS_CLK;
            final_rc = GMSP_E_IO;
            goto restore;
        }
        voted_cpas_ahb = 1u;
    }
    if (!gmsp_cbcr_is_on(orig_core_ahb)) {
        if (gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CORE_AHB_CBCR,
                orig_core_ahb | GMSP_CBCR_CLK_ENABLE, &res->writes_camcc) != GMSP_OK) {
            res->step_failed = GMSP_CAM_STEP_CPAS_CLK;
            final_rc = GMSP_E_IO;
            goto restore;
        }
        voted_core_ahb = 1u;
    }
    cur_val = orig_cpas_ahb;
    for (i = 0u; i < GMSP_LIVE_CLK_POLL_ITERS; i++) {
        if (gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CPAS_AHB_CBCR, &cur_val) != GMSP_OK) {
            res->step_failed = GMSP_CAM_STEP_CPAS_CLK;
            final_rc = GMSP_E_IO;
            goto restore;
        }
        if (gmsp_cbcr_is_on(cur_val)) {
            res->cpas_clk_on = 1u;
            break;
        }
        gmsp_live_delay_us(io, 10u);
    }
    res->cpas_ahb_cbcr = cur_val;
    if (!res->cpas_clk_on) {
        res->step_failed = GMSP_CAM_STEP_CPAS_CLK;
        final_rc = GMSP_E_CLOCK_OFF;
        goto restore;
    }

    /* 5. TITAN_TOP + CPAS AHB confirmed ON: strictly read-only Titan 880 CPAS audit! */
    if (gmsp_live_rd32(io, GMSP_SPACE_CAM_CPAS, GMSP_CAM_CPAS_CAM_VERSION, &res->cpas_cam_ver) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_CAM_CPAS, GMSP_CAM_CPAS_CPAS_VERSION, &res->cpas_hw_ver) != GMSP_OK ||
        gmsp_live_rd32(io, GMSP_SPACE_CAM_CPAS, GMSP_CAM_CPAS_HW_CAPS, &res->cpas_hw_caps) != GMSP_OK ||
        res->cpas_cam_ver == 0xffffffffu || res->cpas_hw_ver == 0xffffffffu) {
        res->step_failed = GMSP_CAM_STEP_CPAS_MMIO;
        final_rc = GMSP_E_IO;
        goto restore;
    }
    res->cpas_probed = 1u;

    /* 6. Optional read-only Titan 880 ICP v2.1 CSR audit (0x0ac01000). */
    if (cfg.probe_icp) {
        if (gmsp_rcg2_enable_xo_if_off(io, GMSP_SPACE_CAMCC,
                GMSP_CAMCC_ICP_CMD_RCGR, GMSP_CAMCC_ICP_CFG_RCGR,
                &orig_icp_cmd, &orig_icp_cfg, &changed_icp_rcg, &res->writes_camcc) == GMSP_OK) {
            if (!gmsp_cbcr_is_on(orig_icp_ahb)) {
                if (gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_AHB_CBCR,
                        orig_icp_ahb | GMSP_CBCR_CLK_ENABLE, &res->writes_camcc) == GMSP_OK) {
                    voted_icp_ahb = 1u;
                }
            }
            if (!gmsp_cbcr_is_on(orig_icp_clk)) {
                if (gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_CLK_CBCR,
                        orig_icp_clk | GMSP_CBCR_CLK_ENABLE, &res->writes_camcc) == GMSP_OK) {
                    voted_icp_clk = 1u;
                }
            }
            cur_val = orig_icp_ahb;
            for (i = 0u; i < GMSP_LIVE_CLK_POLL_ITERS; i++) {
                if (gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_AHB_CBCR, &cur_val) != GMSP_OK) {
                    break;
                }
                if (gmsp_cbcr_is_on(cur_val)) {
                    res->icp_clk_on = 1u;
                    break;
                }
                gmsp_live_delay_us(io, 10u);
            }
            res->icp_ahb_cbcr = cur_val;
            if (res->icp_clk_on) {
                if (gmsp_live_rd32(io, GMSP_SPACE_CAM_ICP, GMSP_CAM_ICP_FW_VERSION, &res->icp_fw_ver) == GMSP_OK &&
                    gmsp_live_rd32(io, GMSP_SPACE_CAM_ICP, GMSP_CAM_ICP_INIT_RESP, &res->icp_init_resp) == GMSP_OK &&
                    gmsp_live_rd32(io, GMSP_SPACE_CAM_ICP, GMSP_CAM_ICP_DBG_STATUS, &res->icp_dbg_status) == GMSP_OK &&
                    gmsp_live_rd32(io, GMSP_SPACE_CAM_ICP, GMSP_CAM_ICP_OB_IRQ_STATUS, &res->icp_irq_status) == GMSP_OK &&
                    res->icp_dbg_status != 0xffffffffu) {
                    res->icp_probed = 1u;
                }
            }
        }
    }

    /* 7. Optional read-only CCI0 hardware version read (0x0ac15000, ZERO sensor/EEPROM traffic). */
    if (cfg.probe_cci0) {
        if (gmsp_rcg2_enable_xo_if_off(io, GMSP_SPACE_CAMCC,
                GMSP_CAMCC_CCI0_CMD_RCGR, GMSP_CAMCC_CCI0_CFG_RCGR,
                &orig_cci0_cmd, &orig_cci0_cfg, &changed_cci0_rcg, &res->writes_camcc) == GMSP_OK) {
            if (!gmsp_cbcr_is_on(orig_cci0_clk)) {
                if (gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CCI0_CBCR,
                        orig_cci0_clk | GMSP_CBCR_CLK_ENABLE, &res->writes_camcc) == GMSP_OK) {
                    voted_cci0_clk = 1u;
                }
            }
            cur_val = orig_cci0_clk;
            for (i = 0u; i < GMSP_LIVE_CLK_POLL_ITERS; i++) {
                if (gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CCI0_CBCR, &cur_val) != GMSP_OK) {
                    break;
                }
                if (gmsp_cbcr_is_on(cur_val)) {
                    res->cci0_clk_on = 1u;
                    break;
                }
                gmsp_live_delay_us(io, 10u);
            }
            res->cci0_cbcr = cur_val;
            if (res->cci0_clk_on) {
                if (gmsp_live_rd32(io, GMSP_SPACE_CAM_CCI0, GMSP_CAM_CCI_HW_VERSION, &res->cci0_hw_ver) == GMSP_OK &&
                    gmsp_live_rd32(io, GMSP_SPACE_CAM_CCI0, GMSP_CAM_CCI_IRQ_STATUS_0, &res->cci0_irq_status0) == GMSP_OK &&
                    res->cci0_hw_ver != 0xffffffffu) {
                    res->cci0_probed = 1u;
                }
            }
        }
    }
    final_rc = GMSP_OK;

restore:
    if (cfg.restore_state) {
        if (voted_cci0_clk &&
            gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CCI0_CBCR, orig_cci0_clk, &res->writes_camcc) != GMSP_OK) {
            res->restore_failed = 1u;
        }
        if (changed_cci0_rcg &&
            gmsp_rcg2_restore(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CCI0_CMD_RCGR, GMSP_CAMCC_CCI0_CFG_RCGR,
                orig_cci0_cmd, orig_cci0_cfg, &res->writes_camcc) != GMSP_OK) {
            res->restore_failed = 1u;
        }
        if (voted_icp_clk &&
            gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_CLK_CBCR, orig_icp_clk, &res->writes_camcc) != GMSP_OK) {
            res->restore_failed = 1u;
        }
        if (voted_icp_ahb &&
            gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_AHB_CBCR, orig_icp_ahb, &res->writes_camcc) != GMSP_OK) {
            res->restore_failed = 1u;
        }
        if (changed_icp_rcg &&
            gmsp_rcg2_restore(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_ICP_CMD_RCGR, GMSP_CAMCC_ICP_CFG_RCGR,
                orig_icp_cmd, orig_icp_cfg, &res->writes_camcc) != GMSP_OK) {
            res->restore_failed = 1u;
        }
        if (voted_core_ahb &&
            gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CORE_AHB_CBCR, orig_core_ahb, &res->writes_camcc) != GMSP_OK) {
            res->restore_failed = 1u;
        }
        if (voted_cpas_ahb &&
            gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_CPAS_AHB_CBCR, orig_cpas_ahb, &res->writes_camcc) != GMSP_OK) {
            res->restore_failed = 1u;
        }
        if (changed_fast_rcg &&
            gmsp_rcg2_restore(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_FAST_AHB_CMD_RCGR, GMSP_CAMCC_FAST_AHB_CFG_RCGR,
                orig_fast_cmd, orig_fast_cfg, &res->writes_camcc) != GMSP_OK) {
            res->restore_failed = 1u;
        }
        if (changed_slow_rcg &&
            gmsp_rcg2_restore(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_SLOW_AHB_CMD_RCGR, GMSP_CAMCC_SLOW_AHB_CFG_RCGR,
                orig_slow_cmd, orig_slow_cfg, &res->writes_camcc) != GMSP_OK) {
            res->restore_failed = 1u;
        }
        if (voted_cam_sf_axi &&
            gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_SF_AXI_CBCR, orig_cam_sf_axi, &res->writes_gcc) != GMSP_OK) {
            res->restore_failed = 1u;
        }
        if (voted_cam_hf_axi &&
            gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_HF_AXI_CBCR, orig_cam_hf_axi, &res->writes_gcc) != GMSP_OK) {
            res->restore_failed = 1u;
        }
        if (res->titan_uncollapsed) {
            if (gmsp_live_wr32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_TITAN_TOP_GDSCR,
                    orig_titan_gdscr, &res->writes_camcc) != GMSP_OK) {
                res->restore_failed = 1u;
            } else {
                for (i = 0u; i < GMSP_LIVE_GDSC_POLL_ITERS; i++) {
                    if (gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_TITAN_TOP_GDSCR, &cur_val) != GMSP_OK ||
                        (cur_val & GMSP_GDSCR_PWR_ON) == 0u) {
                        break;
                    }
                    gmsp_live_delay_us(io, 10u);
                }
            }
        }
        if (res->camcc_probed) {
            (void)gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_TITAN_TOP_GDSCR, &res->titan_gdscr_after);
        }
        if (voted_cam_xo &&
            gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_XO_CBCR, orig_cam_xo, &res->writes_gcc) != GMSP_OK) {
            res->restore_failed = 1u;
        }
        if (voted_cam_ahb &&
            gmsp_live_wr32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_AHB_CBCR, orig_cam_ahb, &res->writes_gcc) != GMSP_OK) {
            res->restore_failed = 1u;
        }
    } else if (res->camcc_probed) {
        (void)gmsp_live_rd32(io, GMSP_SPACE_CAMCC, GMSP_CAMCC_TITAN_TOP_GDSCR, &res->titan_gdscr_after);
    }
    (void)gmsp_live_rd32(io, GMSP_SPACE_GCC, GMSP_GCC_CAM_AHB_CBCR, &res->cam_ahb_after);
    res->writes_cam_hw = 0u;
    res->writes_tlmm = 0u;
    res->rc = final_rc;
    return final_rc;
}

static inline void gmsp_fmt_i32(struct gmsp_fmt *f, int32_t v)
{
    uint64_t mag;
    if (v < 0) {
        gmsp_fmt_putc(f, '-');
        mag = (uint64_t)(-(int64_t)v);
    } else {
        mag = (uint64_t)v;
    }
    gmsp_fmt_u64(f, mag);
}

static inline void gmsp_fmt_hex_bytes(struct gmsp_fmt *f, const uint8_t *buf, uint8_t len)
{
    static const char hex[16] = {
        '0','1','2','3','4','5','6','7','8','9','a','b','c','d','e','f'
    };
    uint8_t i;
    if (!buf || len == 0u) {
        gmsp_fmt_putc(f, '-');
        return;
    }
    if (len > 12u) {
        len = 12u;
    }
    for (i = 0u; i < len; i++) {
        gmsp_fmt_putc(f, hex[(buf[i] >> 4) & 0x0fu]);
        gmsp_fmt_putc(f, hex[buf[i] & 0x0fu]);
    }
}

static inline const char *gmsp_nfc_xport_name(uint32_t xport)
{
    switch (xport) {
    case GMSP_NFC_XPORT_GENI_FIFO: return "geni-fifo";
    case GMSP_NFC_XPORT_GPIO_OD:   return "gpio-od";
    default:                       return "none";
    }
}

/* Freestanding single-line formatter for opt-in platform.nfc.probe. */
static inline size_t giulia_media_nfc_format_probe(
    const struct gmsp_nfc_probe_result *res, char *buf, size_t cap)
{
    struct gmsp_fmt f;
    f.buf = buf;
    f.cap = cap;
    f.len = 0u;
    if (!buf || cap == 0u) {
        return 0u;
    }
    if (!res) {
        gmsp_fmt_puts(&f, "GIULIA NFC: probe error=null");
        return gmsp_fmt_finish(&f);
    }
    gmsp_fmt_puts(&f, "GIULIA NFC: probe rc=");
    gmsp_fmt_i32(&f, res->rc);
    gmsp_fmt_puts(&f, " step=");
    gmsp_fmt_u64(&f, res->step_failed);
    gmsp_fmt_puts(&f, " xport=");
    gmsp_fmt_puts(&f, gmsp_nfc_xport_name(res->transport));
    gmsp_fmt_puts(&f, " addr=0x28 proto=");
    gmsp_fmt_u64(&f, res->se_proto);
    gmsp_fmt_puts(&f, " ifdis=");
    gmsp_fmt_hex64(&f, res->se_if_disable);
    gmsp_fmt_puts(&f, " ven=");
    gmsp_fmt_u64(&f, res->ven_high);
    gmsp_fmt_puts(&f, "/");
    gmsp_fmt_u64(&f, res->ven_toggled);
    gmsp_fmt_puts(&f, " try=");
    gmsp_fmt_u64(&f, res->tx_attempts);
    gmsp_fmt_puts(&f, " irq=");
    gmsp_fmt_u64(&f, res->irq_before);
    gmsp_fmt_putc(&f, '/');
    gmsp_fmt_u64(&f, res->irq_after_tx);
    gmsp_fmt_puts(&f, " ack=");
    gmsp_fmt_u64(&f, res->i2c_acked);
    gmsp_fmt_puts(&f, " nci_ok=");
    gmsp_fmt_u64(&f, res->nci_rsp_ok);
    gmsp_fmt_puts(&f, " ver=");
    gmsp_fmt_hex64(&f, res->nci_version);
    gmsp_fmt_puts(&f, " mfg=");
    gmsp_fmt_hex64(&f, res->nxp_mfg_id);
    gmsp_fmt_puts(&f, " rsp=");
    gmsp_fmt_hex_bytes(&f, res->rsp, res->rsp_len);
    gmsp_fmt_puts(&f, " ntf=");
    gmsp_fmt_hex_bytes(&f, res->ntf, res->ntf_len);
    gmsp_fmt_puts(&f, " wr(gcc=");
    gmsp_fmt_u64(&f, res->writes_gcc);
    gmsp_fmt_puts(&f, ",tlmm=");
    gmsp_fmt_u64(&f, res->writes_tlmm);
    gmsp_fmt_puts(&f, ",se0=");
    gmsp_fmt_u64(&f, res->writes_se0);
    gmsp_fmt_puts(&f, ") restored=");
    gmsp_fmt_u64(&f, res->restore_failed ? 0u : 1u);
    return gmsp_fmt_finish(&f);
}

/* Freestanding single-line formatter for opt-in platform.vpu.probe. */
static inline size_t giulia_media_vpu_format_probe(
    const struct gmsp_vpu_probe_result *res, char *buf, size_t cap)
{
    struct gmsp_fmt f;
    f.buf = buf;
    f.cap = cap;
    f.len = 0u;
    if (!buf || cap == 0u) {
        return 0u;
    }
    if (!res) {
        gmsp_fmt_puts(&f, "GIULIA VPU: probe error=null");
        return gmsp_fmt_finish(&f);
    }
    gmsp_fmt_puts(&f, "GIULIA VPU: probe rc=");
    gmsp_fmt_i32(&f, res->rc);
    gmsp_fmt_puts(&f, " step=");
    gmsp_fmt_u64(&f, res->step_failed);
    gmsp_fmt_puts(&f, " vcc=");
    gmsp_fmt_u64(&f, res->videocc_probed);
    gmsp_fmt_puts(&f, " mvs0c(on=");
    gmsp_fmt_u64(&f, res->mvs0c_gdsc_on);
    gmsp_fmt_puts(&f, ",rpmh=");
    gmsp_fmt_u64(&f, res->mvs0c_requires_rpmh);
    gmsp_fmt_puts(&f, ",clk=");
    gmsp_fmt_u64(&f, res->mvs0c_clk_on);
    gmsp_fmt_puts(&f, ",gdscr=");
    gmsp_fmt_hex64(&f, res->mvs0c_gdscr_before);
    gmsp_fmt_puts(&f, ") mvs0_gdscr=");
    gmsp_fmt_hex64(&f, res->mvs0_gdscr);
    gmsp_fmt_puts(&f, " iris(ok=");
    gmsp_fmt_u64(&f, res->iris_probed);
    gmsp_fmt_puts(&f, ",ver=");
    if (res->iris_probed) {
        gmsp_fmt_hex64(&f, res->iris_hw_version);
    } else {
        gmsp_fmt_putc(&f, '-');
    }
    gmsp_fmt_puts(&f, ",ctrl=");
    gmsp_fmt_hex64(&f, res->iris_ctrl_status);
    gmsp_fmt_puts(&f, ",tz=");
    gmsp_fmt_hex64(&f, res->iris_wrap_tz_cpu);
    gmsp_fmt_puts(&f, ") wr(gcc=");
    gmsp_fmt_u64(&f, res->writes_gcc);
    gmsp_fmt_puts(&f, ",vcc=");
    gmsp_fmt_u64(&f, res->writes_videocc);
    gmsp_fmt_puts(&f, ",iris=");
    gmsp_fmt_u64(&f, res->writes_iris);
    gmsp_fmt_puts(&f, ") restored=");
    gmsp_fmt_u64(&f, res->restore_failed ? 0u : 1u);
    return gmsp_fmt_finish(&f);
}

/* Freestanding single-line formatter for opt-in platform.cam.probe. */
static inline size_t giulia_media_cam_format_probe(
    const struct gmsp_cam_probe_result *res, char *buf, size_t cap)
{
    struct gmsp_fmt f;
    f.buf = buf;
    f.cap = cap;
    f.len = 0u;
    if (!buf || cap == 0u) {
        return 0u;
    }
    if (!res) {
        gmsp_fmt_puts(&f, "GIULIA CAM: probe error=null");
        return gmsp_fmt_finish(&f);
    }
    gmsp_fmt_puts(&f, "GIULIA CAM: probe rc=");
    gmsp_fmt_i32(&f, res->rc);
    gmsp_fmt_puts(&f, " step=");
    gmsp_fmt_u64(&f, res->step_failed);
    gmsp_fmt_puts(&f, " camcc=");
    gmsp_fmt_u64(&f, res->camcc_probed);
    gmsp_fmt_puts(&f, " titan(on=");
    gmsp_fmt_u64(&f, res->titan_gdsc_on);
    gmsp_fmt_puts(&f, ",rpmh=");
    gmsp_fmt_u64(&f, res->titan_requires_rpmh);
    gmsp_fmt_puts(&f, ",gdscr=");
    gmsp_fmt_hex64(&f, res->titan_gdscr_before);
    gmsp_fmt_puts(&f, ") cpas(ok=");
    gmsp_fmt_u64(&f, res->cpas_probed);
    gmsp_fmt_puts(&f, ",cam=");
    if (res->cpas_probed) {
        gmsp_fmt_hex64(&f, res->cpas_cam_ver);
    } else {
        gmsp_fmt_putc(&f, '-');
    }
    gmsp_fmt_puts(&f, ",hw=");
    if (res->cpas_probed) {
        gmsp_fmt_hex64(&f, res->cpas_hw_ver);
    } else {
        gmsp_fmt_putc(&f, '-');
    }
    gmsp_fmt_puts(&f, ") icp(ok=");
    gmsp_fmt_u64(&f, res->icp_probed);
    gmsp_fmt_puts(&f, ",dbg=");
    gmsp_fmt_hex64(&f, res->icp_dbg_status);
    gmsp_fmt_puts(&f, ") cci0(ok=");
    gmsp_fmt_u64(&f, res->cci0_probed);
    gmsp_fmt_puts(&f, ",ver=");
    if (res->cci0_probed) {
        gmsp_fmt_hex64(&f, res->cci0_hw_ver);
    } else {
        gmsp_fmt_putc(&f, '-');
    }
    gmsp_fmt_puts(&f, ") wr(gcc=");
    gmsp_fmt_u64(&f, res->writes_gcc);
    gmsp_fmt_puts(&f, ",camcc=");
    gmsp_fmt_u64(&f, res->writes_camcc);
    gmsp_fmt_puts(&f, ",hw=");
    gmsp_fmt_u64(&f, res->writes_cam_hw);
    gmsp_fmt_puts(&f, ",tlmm=");
    gmsp_fmt_u64(&f, res->writes_tlmm);
    gmsp_fmt_puts(&f, ") restored=");
    gmsp_fmt_u64(&f, res->restore_failed ? 0u : 1u);
    return gmsp_fmt_finish(&f);
}

#endif /* GIULIA_MEDIA_SENSORS_PROBE_H */
