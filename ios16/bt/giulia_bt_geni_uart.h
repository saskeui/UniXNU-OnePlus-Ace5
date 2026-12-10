/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Ace 5 (giulia / SM8650): WCN7850 ("bt_kiwi") QUPv3 GENI HS-UART core.
 *
 * Verified hardware truth (/home/lzy/ace5-stock/dtb/runtime.dts +
 * OnePlusOSS/android_kernel_oneplus_sm8650 oneplus/sm8650_v_15.0.0_oneplus_ace5):
 *   - QUPv3 Wrapper 2: /soc/qcom,qupv3_2_geni_se@8c0000 (0x008c0000 / 0x2000)
 *       m-ahb = gcc_qupv3_wrap_2_m_ahb_clk (CBCR 0x2328c HWCG bit1, vote 0x52010 BIT(2))
 *       s-ahb = gcc_qupv3_wrap_2_s_ahb_clk (CBCR 0x23290 HWCG bit1, vote 0x52010 BIT(1))
 *   - GENI HS-UART SE14 (qup2_se6): /soc/qcom,qupv3_2_geni_se@8c0000/qcom,qup_uart@898000
 *       reg = <0x00898000 0x4000>, GIC SPI 461 (0x1cd, INTID 493), wakeup-byte = 0xfd
 *       se-clk = gcc_qupv3_wrap2_s6_clk (CBCR 0x1e754, vote 0x52010 BIT(10), RCG 0x1e760,
 *         HW_CLK_CTRL_MODE BIT(20), parent_map_10: 0=BI_TCXO, 1=GPLL0_MAIN, 6=GPLL0_EVEN,
 *         optional DFS register SE_CMD_DFSR 0x1e774)
 *       pinctrl-1 active (TLMM 0x0f100000 + gpio*0x1000, mux=1 qup2_se6_l0..l3, 2 mA):
 *         GPIO 24 = CTS (bias-disable, 0x004), GPIO 25 = RTS (pull-down, 0x005),
 *         GPIO 26 = TX  (pull-up,      0x007), GPIO 27 = RX  (bias-disable, 0x004)
 *   - Shared WCN7850 combo radio (/soc/bt_kiwi compatible="qcom,kiwi" & qcom,cnss-kiwi):
 *         GPIO 16 = WL_EN (never mutated by BT), GPIO 17 = BT_EN (active-high, >=150 ms boot),
 *         GPIO 18 = SW_CTRL (PDC75 input; high confirms WCN7850 PMU/rails live).
 *         All 5 bt_kiwi PMIC supplies (pm_humu_l15/1.8V, pm_v6c_l3/1.2V, pm_v6c_s3/0.916V,
 *         pm_v6c_s1/1.316V, pm_v6c_s6/1.864V) are a strict subset of cnss-kiwi UEFI Wi-Fi rails.
 *
 * Register layout & FIFO/RFR/oversampling rules: Linux qcom_geni_serial.c & qcom-geni-se.c.
 * Pure C11, integer-only (-mgeneral-regs-only safe), zero XNU dependencies.
 * gbt_uart_probe_ro() is strictly read-only and gates SE reads on live GCC clocks.
 */
#ifndef GIULIA_BT_GENI_UART_H
#define GIULIA_BT_GENI_UART_H
#include <stdint.h>
#include <stddef.h>

/* Verified SM8650 physical windows (all 4 KiB page-aligned). */
#define GBT_GCC_PHYS                 0x00100000u
#define GBT_GCC_SIZE                 0x00054000u
#define GBT_QUP2_WRAP_PHYS           0x008c0000u
#define GBT_QUP2_WRAP_SIZE           0x00002000u
#define GBT_UART_SE_PHYS             0x00898000u
#define GBT_UART_SE_SIZE             0x00004000u
#define GBT_TLMM_GPIO_BASE           0x0f100000u
#define GBT_TLMM_GPIO_STRIDE         0x00001000u
#define GBT_UART_GIC_SPI             461u
#define GBT_UART_GIC_INTID           (32u + GBT_UART_GIC_SPI)
#define GBT_UART_WAKEUP_BYTE         0xfdu

/* Radio and 4-wire UART GPIO numbers from runtime.dtb. */
#define GBT_GPIO_WL_EN               16u
#define GBT_GPIO_BT_EN               17u
#define GBT_GPIO_SW_CTRL             18u
#define GBT_GPIO_UART_CTS            24u
#define GBT_GPIO_UART_RTS            25u
#define GBT_GPIO_UART_TX             26u
#define GBT_GPIO_UART_RX             27u
#define GBT_GPIO_UART_MUX            1u /* pinctrl-pineapple.c: qup2_se6_l0..l3 */

/* TLMM per-pin register offsets and bitfields (pinctrl-pineapple.c / pinctrl-msm.c). */
#define GBT_TLMM_CFG_OFF             0x00u
#define GBT_TLMM_IO_OFF              0x04u
#define GBT_TLMM_INTR_CFG_OFF        0x08u
#define GBT_TLMM_PULL_MASK           0x03u
#define GBT_TLMM_MUX_SHIFT           2u
#define GBT_TLMM_MUX_MASK            0x0fu
#define GBT_TLMM_DRV_SHIFT           6u
#define GBT_TLMM_DRV_MASK            0x07u
#define GBT_TLMM_OE_BIT              (1u << 9)
#define GBT_TLMM_EGPIO_PRESENT_BIT   (1u << 11)
#define GBT_TLMM_EGPIO_ENABLE_BIT    (1u << 12)
#define GBT_TLMM_IO_IN_BIT           (1u << 0)
#define GBT_TLMM_IO_OUT_BIT          (1u << 1)
#define GBT_TLMM_INTR_PDC_PRESENT    (1u << 6)
#define GBT_TLMM_INTR_PDC_WAKE_EN    (1u << 7)
#define GBT_TLMM_PULL_NONE           0u /* MSM_NO_PULL / bias-disable */
#define GBT_TLMM_PULL_DOWN           1u /* MSM_PULL_DOWN / bias-pull-down */
#define GBT_TLMM_PULL_KEEPER         2u /* MSM_KEEPER */
#define GBT_TLMM_PULL_UP             3u /* MSM_PULL_UP / bias-pull-up */
#define GBT_TLMM_DRV_2MA             0u /* (2 / 2) - 1 */
#define GBT_TLMM_CFG_LOW_MASK        0x3ffu /* [9:0]: OE | DRV | MUX | PULL */

/* Verified active pinctrl-1 (qupv3_se14_cts/rts/tx/rx) from runtime.dts lines 1384-1442. */
#define GBT_TLMM_UART_CTS_ACTIVE_CFG \
    ((GBT_GPIO_UART_MUX << GBT_TLMM_MUX_SHIFT) | (GBT_TLMM_DRV_2MA << GBT_TLMM_DRV_SHIFT) | GBT_TLMM_PULL_NONE)
#define GBT_TLMM_UART_RTS_ACTIVE_CFG \
    ((GBT_GPIO_UART_MUX << GBT_TLMM_MUX_SHIFT) | (GBT_TLMM_DRV_2MA << GBT_TLMM_DRV_SHIFT) | GBT_TLMM_PULL_DOWN)
#define GBT_TLMM_UART_TX_ACTIVE_CFG \
    ((GBT_GPIO_UART_MUX << GBT_TLMM_MUX_SHIFT) | (GBT_TLMM_DRV_2MA << GBT_TLMM_DRV_SHIFT) | GBT_TLMM_PULL_UP)
#define GBT_TLMM_UART_RX_ACTIVE_CFG \
    ((GBT_GPIO_UART_MUX << GBT_TLMM_MUX_SHIFT) | (GBT_TLMM_DRV_2MA << GBT_TLMM_DRV_SHIFT) | GBT_TLMM_PULL_NONE)

/* Verified GPIO 17 (qcom,bt-reset-gpio = <0xc5 0x11 0x00>, active-high) & WCN7850 timings. */
#define GBT_TLMM_BT_EN_HIGH_CFG \
    (GBT_TLMM_OE_BIT | (GBT_TLMM_DRV_2MA << GBT_TLMM_DRV_SHIFT) | GBT_TLMM_PULL_NONE)
#define GBT_TLMM_BT_EN_LOW_CFG \
    (GBT_TLMM_OE_BIT | (GBT_TLMM_DRV_2MA << GBT_TLMM_DRV_SHIFT) | GBT_TLMM_PULL_DOWN)
#define GBT_BT_EN_LOW_SETTLE_MS      20u
#define GBT_BT_EN_BOOT_WAIT_MS       160u /* >= 150 ms WCN7850 boot-ROM settle */
#define GBT_BT_EN_OFF_SETTLE_MS      10u

/* SM8650 GCC GPLL0, QUPv3 Wrapper 2 & SE14 (qup2_se6) offsets (gcc-pineapple.c). */
#define GBT_GCC_GPLL0_MODE           0x00000u /* gcc_gpll0 LUCID_OLE PLL_MODE */
#define GBT_GCC_APCS_GPLL_VOTE       0x52020u /* gcc_gpll0 enable_reg BIT(0) */
#define GBT_GCC_PLL_LOCK_DET         0x80000000u
#define GBT_GCC_PLL_ACTIVE_FLAG      0x40000000u
#define GBT_GCC_GPLL0_VOTE_BIT       (1u << 0)
#define GBT_GCC_WRAP2_M_AHB_CBCR     0x2328cu
#define GBT_GCC_WRAP2_S_AHB_CBCR     0x23290u
#define GBT_GCC_WRAP2_S6_CBCR        0x1e754u
#define GBT_GCC_WRAP2_S6_CMD_RCGR    0x1e760u
#define GBT_GCC_WRAP2_S6_CFG_RCGR    0x1e764u
#define GBT_GCC_WRAP2_S6_M           0x1e768u
#define GBT_GCC_WRAP2_S6_N           0x1e76cu
#define GBT_GCC_WRAP2_S6_D           0x1e770u
#define GBT_GCC_WRAP2_S6_CMD_DFSR    0x1e774u
#define GBT_GCC_WRAP2_S6_PERF_DFSR(l)   (0x1e77cu + ((l) * 4u))
#define GBT_GCC_WRAP2_S6_PERF_M_DFSR(l) (0x1e7bcu + ((l) * 4u))
#define GBT_GCC_WRAP2_S6_PERF_N_DFSR(l) (0x1e7fcu + ((l) * 4u))
#define GBT_GCC_DFS_MAX_LEVELS       8u
#define GBT_GCC_CMD_DFSR_EN          (1u << 0)
#define GBT_GCC_CMD_DFSR_LVL_SHIFT   1u
#define GBT_GCC_CMD_DFSR_LVL_MASK    0x07u
#define GBT_GCC_APCS_VOTE2           0x52010u
#define GBT_GCC_CBCR_CLK_OFF         0x80000000u
#define GBT_GCC_CBCR_HW_CTL          (1u << 1)
#define GBT_GCC_CBCR_NOC_FSM_MASK    0x70000000u
#define GBT_GCC_CBCR_NOC_FSM_ON      0x20000000u
#define GBT_GCC_VOTE2_S_AHB_BIT      (1u << 1)
#define GBT_GCC_VOTE2_M_AHB_BIT      (1u << 2)
#define GBT_GCC_VOTE2_S6_BIT         (1u << 10)
#define GBT_GCC_RCG_CMD_UPDATE       (1u << 0)
#define GBT_GCC_RCG_CMD_ROOT_EN      (1u << 1)
#define GBT_GCC_RCG_CMD_ROOT_OFF     0x80000000u
#define GBT_GCC_RCG_CFG_HID_MASK     0x0000001fu
#define GBT_GCC_RCG_CFG_SRC_SHIFT    8u
#define GBT_GCC_RCG_CFG_SRC_MASK     (0x07u << GBT_GCC_RCG_CFG_SRC_SHIFT)
#define GBT_GCC_RCG_CFG_MODE_SHIFT   12u
#define GBT_GCC_RCG_CFG_MODE_MASK    (0x03u << GBT_GCC_RCG_CFG_MODE_SHIFT)
#define GBT_GCC_RCG_CFG_DUAL_EDGE    (0x02u << GBT_GCC_RCG_CFG_MODE_SHIFT)
#define GBT_GCC_RCG_CFG_HW_CLK_CTRL  (1u << 20)
#define GBT_GCC_RCG_CFG_MASK         (GBT_GCC_RCG_CFG_HID_MASK | GBT_GCC_RCG_CFG_SRC_MASK | \
                                      GBT_GCC_RCG_CFG_MODE_MASK | GBT_GCC_RCG_CFG_HW_CLK_CTRL)
#define GBT_GCC_RCG_SRC_BI_TCXO      0u /* 19.2 MHz */
#define GBT_GCC_RCG_SRC_GPLL0_MAIN   1u /* 600 MHz */
#define GBT_GCC_RCG_SRC_GPLL0_EVEN   6u /* 300 MHz */

/* QUPv3 Wrapper register offsets (geni-se.h). */
#define GBT_QUPV3_HW_VER_REG         0x004u
#define GBT_QUP_SE_VERSION_2_5       0x20050000u

/* Common QUPv3 GENI Serial Engine register offsets (geni-se.h / qcom-geni-se.c). */
#define GBT_GENI_FORCE_DEFAULT       0x020u
#define GBT_GENI_OUTPUT_CTRL         0x024u
#define GBT_GENI_CGC_CTRL            0x028u
#define GBT_GENI_STATUS              0x040u
#define GBT_GENI_SER_M_CLK_CFG       0x048u
#define GBT_GENI_SER_S_CLK_CFG       0x04cu
#define GBT_GENI_IF_DISABLE_RO       0x064u
#define GBT_GENI_FW_REVISION_RO      0x068u
#define GBT_GENI_S_FW_REVISION_RO    0x06cu
#define GBT_GENI_CLK_SEL             0x07cu
#define GBT_GENI_BYTE_GRAN           0x254u
#define GBT_GENI_DMA_MODE_EN         0x258u
#define GBT_GENI_TX_PACKING_CFG0     0x260u
#define GBT_GENI_TX_PACKING_CFG1     0x264u
#define GBT_GENI_RX_PACKING_CFG0     0x284u
#define GBT_GENI_RX_PACKING_CFG1     0x288u
#define GBT_GENI_M_CMD0              0x600u
#define GBT_GENI_M_CMD_CTRL          0x604u
#define GBT_GENI_M_IRQ_STATUS        0x610u
#define GBT_GENI_M_IRQ_EN            0x614u
#define GBT_GENI_M_IRQ_CLEAR         0x618u
#define GBT_GENI_M_IRQ_EN_SET        0x61cu
#define GBT_GENI_M_IRQ_EN_CLEAR      0x620u
#define GBT_GENI_S_CMD0              0x630u
#define GBT_GENI_S_CMD_CTRL          0x634u
#define GBT_GENI_S_IRQ_STATUS        0x640u
#define GBT_GENI_S_IRQ_EN            0x644u
#define GBT_GENI_S_IRQ_CLEAR         0x648u
#define GBT_GENI_S_IRQ_EN_SET        0x64cu
#define GBT_GENI_S_IRQ_EN_CLEAR      0x650u
#define GBT_GENI_TX_FIFO             0x700u
#define GBT_GENI_RX_FIFO             0x780u
#define GBT_GENI_TX_FIFO_STATUS      0x800u
#define GBT_GENI_RX_FIFO_STATUS      0x804u
#define GBT_GENI_TX_WATERMARK        0x80cu
#define GBT_GENI_RX_WATERMARK        0x810u
#define GBT_GENI_RX_RFR_WATERMARK    0x814u
#define GBT_GENI_IOS                 0x908u
#define GBT_SE_DMA_TX_IRQ_STAT       0xc40u
#define GBT_SE_DMA_TX_IRQ_CLR        0xc44u
#define GBT_SE_DMA_RX_IRQ_STAT       0xd40u
#define GBT_SE_DMA_RX_IRQ_CLR        0xd44u
#define GBT_SE_GSI_EVENT_EN          0xe18u
#define GBT_SE_IRQ_EN                0xe1cu
#define GBT_SE_HW_PARAM_0            0xe24u
#define GBT_SE_HW_PARAM_1            0xe28u
#define GBT_SE_DMA_GENERAL_CFG       0xe30u
#define GBT_SE_DMA_DEBUG_REG0        0xe40u

/* UART-specific GENI Serial Engine register offsets (qcom_geni_serial.c). */
#define GBT_UART_LOOPBACK_CFG        0x22cu
#define GBT_UART_IO_MACRO_CTRL       0x240u
#define GBT_UART_TX_TRANS_CFG        0x25cu
#define GBT_UART_TX_WORD_LEN         0x268u
#define GBT_UART_TX_STOP_BIT_LEN     0x26cu
#define GBT_UART_TX_TRANS_LEN        0x270u
#define GBT_UART_RX_TRANS_CFG        0x280u
#define GBT_UART_RX_WORD_LEN         0x28cu
#define GBT_UART_RX_STALE_CNT        0x294u
#define GBT_UART_TX_PARITY_CFG       0x2a4u
#define GBT_UART_RX_PARITY_CFG       0x2a8u
#define GBT_UART_MANUAL_RFR          0x2acu

/* GENI / UART bitfields (geni-se.h & qcom_geni_serial.c). */
#define GBT_GENI_FORCE_DEFAULT_BIT   (1u << 0)
#define GBT_GENI_OUTPUT_CTRL_DEFAULT 0x7fu /* GENMASK(6, 0): enable QUP-to-pad outputs */
#define GBT_GENI_CGC_DEFAULT         0x7fu /* GENMASK(6, 0): DEFAULT_CGC_EN */
#define GBT_SE_DMA_GEN_CFG_DEFAULT   0x0fu /* RX/TX/AHB/SEC_SLV CGC ON */
#define GBT_GENI_CLK_SEL_MASK        0x07u
#define GBT_GENI_M_CMD_ACTIVE        (1u << 0)
#define GBT_GENI_S_CMD_ACTIVE        (1u << 12)
#define GBT_SER_CLK_EN               (1u << 0)
#define GBT_SER_CLK_DIV_SHIFT        4u
#define GBT_SER_CLK_DIV_MAX          4095u
#define GBT_FIFO_IF_DISABLE          (1u << 0)
#define GBT_GENI_PROTO_SHIFT         8u
#define GBT_GENI_PROTO_MASK          0xffu
#define GBT_GENI_PROTO_UART          2u
#define GBT_GENI_DMA_EN_BIT          (1u << 0)

#define GBT_UART_START_TX_CMD        (1u << 27)
#define GBT_UART_START_READ_CMD      (1u << 27)
#define GBT_CMD_ABORT_BIT            (1u << 1)
#define GBT_CMD_CANCEL_BIT           (1u << 2)

#define GBT_M_CMD_DONE_EN            (1u << 0)
#define GBT_M_CMD_OVERRUN_EN         (1u << 1)
#define GBT_M_ILLEGAL_CMD_EN         (1u << 2)
#define GBT_M_CMD_FAILURE_EN         (1u << 3)
#define GBT_M_CMD_CANCEL_EN          (1u << 4)
#define GBT_M_CMD_ABORT_EN           (1u << 5)
#define GBT_M_RX_FIFO_WM_EN          (1u << 26)
#define GBT_M_RX_FIFO_LAST_EN        (1u << 27)
#define GBT_M_TX_FIFO_RD_ERR_EN      (1u << 28)
#define GBT_M_TX_FIFO_WR_ERR_EN      (1u << 29)
#define GBT_M_TX_FIFO_WM_EN          (1u << 30)
#define GBT_M_TX_ERR_MASK            (GBT_M_CMD_OVERRUN_EN | GBT_M_ILLEGAL_CMD_EN | \
                                      GBT_M_CMD_FAILURE_EN | GBT_M_TX_FIFO_RD_ERR_EN | \
                                      GBT_M_TX_FIFO_WR_ERR_EN)

#define GBT_S_CMD_DONE_EN            (1u << 0)
#define GBT_S_CMD_OVERRUN_EN         (1u << 1)
#define GBT_S_ILLEGAL_CMD_EN         (1u << 2)
#define GBT_S_CMD_FAILURE_EN         (1u << 3)
#define GBT_S_CMD_CANCEL_EN          (1u << 4)
#define GBT_S_CMD_ABORT_EN           (1u << 5)
#define GBT_S_RX_FIFO_RD_ERR_EN      (1u << 24)
#define GBT_S_RX_FIFO_WR_ERR_EN      (1u << 25)
#define GBT_S_RX_FIFO_WM_EN          (1u << 26)
#define GBT_S_RX_FIFO_LAST_EN        (1u << 27)

#define GBT_TX_FIFO_WC_MASK          0x0fffffffu
#define GBT_RX_FIFO_WC_MASK          0x01ffffffu
#define GBT_RX_LAST_BIT              0x80000000u
#define GBT_RX_LAST_VALID_SHIFT      28u
#define GBT_RX_LAST_VALID_MASK       0x07u

#define GBT_IOS_RX_DATA_IN           (1u << 0)
#define GBT_IOS_CTS_N_IN             (1u << 1) /* active-low CTS on IO2 */

#define GBT_UART_TX_PAR_EN           (1u << 0)
#define GBT_UART_CTS_MASK            (1u << 1) /* 0 = honor CTS, 1 = ignore CTS */
#define GBT_UART_RX_PAR_EN           (1u << 3)
#define GBT_UART_STOP_1BIT           0u
#define GBT_UART_STOP_2BIT           2u
#define GBT_UART_WORD_8BIT           8u
#define GBT_UART_STALE_DEFAULT       160u /* 10 bits/char * 16 char-times */
#define GBT_UART_TX_WM_DEFAULT       2u
#define GBT_UART_RX_WM_DEFAULT       2u
#define GBT_UART_MANUAL_RFR_EN       0x80000000u
#define GBT_UART_RFR_READY           (1u << 0)
#define GBT_UART_RFR_NOT_READY       (1u << 1)

/* 4x8 LSB-first packing vectors from geni_se_config_packing(se, 8, 4, false). */
#define GBT_UART_PACKING_CFG0        0x0004380eu
#define GBT_UART_PACKING_CFG1        0x000c3e0eu
#define GBT_UART_BYTE_GRAN_4X8       0u
#define GBT_UART_TX_LEN_MAX          0x00ffffffu
#define GBT_UART_MAX_BAUD_ERR_PM     30u /* 3.0% max UART framing skew */
#define GBT_UART_RX_STASH_CAP        8u  /* 4B FIFO word remainder + IBS pushback headroom */

enum gbt_uart_space {
    GBT_SPACE_GCC = 0,
    GBT_SPACE_QUP_WRAP = 1,
    GBT_SPACE_UART_SE = 2,
    GBT_SPACE_GPIO_WL_EN = 3,
    GBT_SPACE_GPIO_BT_EN = 4,
    GBT_SPACE_GPIO_SW_CTRL = 5,
    GBT_SPACE_GPIO_CTS = 6,
    GBT_SPACE_GPIO_RTS = 7,
    GBT_SPACE_GPIO_TX = 8,
    GBT_SPACE_GPIO_RX = 9
};

enum gbt_uart_error {
    GBT_UART_OK = 0,
    GBT_UART_ARGUMENT,
    GBT_UART_MAP,
    GBT_UART_CLOCK_OFF,
    GBT_UART_PROTO,
    GBT_UART_FIFO_DISABLED,
    GBT_UART_BUSY,
    GBT_UART_PINMUX,
    GBT_UART_BAUD,
    GBT_UART_IO,
    GBT_UART_TIMEOUT,
    GBT_UART_POWER_OFF
};

struct gbt_rcg_rate_entry {
    uint32_t rate_hz;
    uint32_t src_sel;
    uint32_t hid;
    uint16_t m;
    uint16_t n;
};

/* Verified SM8650 ftbl_gcc_qupv3_wrap2_s6_clk_src baud-rate divider table. */
struct gbt_baud_entry {
    uint32_t baud;
    uint32_t ser_clk_os16_hz;
    uint32_t div_os16;
    uint32_t ser_clk_os32_hz;
    uint32_t div_os32;
    uint8_t  qca_code;
    uint16_t rcg_m_os16;
    uint16_t rcg_n_os16;
};

struct gbt_gpio_snap {
    uint32_t cfg;
    uint32_t io;
    uint32_t intr_cfg;
    unsigned mux;
    unsigned oe;
    unsigned in_level;
    unsigned out_level;
};

struct gbt_uart_io {
    void *context;
    uint32_t (*read)(void *, unsigned, unsigned);
    void (*write)(void *, unsigned, unsigned, uint32_t);
    int (*ensure_se)(void *); /* map QUP2 wrapper + SE14 only after GCC clocks verified ON */
    int (*set_ser_clk_hz)(void *, uint32_t); /* optional clock-rate setter for baud changes */
    uint32_t (*get_ser_clk_hz)(void *);      /* optional live SE clock query; 0 -> infer default */
    uint64_t (*now_us)(void *);
    void (*delay_us)(void *, unsigned);
};

struct gbt_uart_state {
    /* Read-only GPIO & GCC snapshot. */
    struct gbt_gpio_snap wl_en, bt_en, sw_ctrl;
    struct gbt_gpio_snap pin_cts, pin_rts, pin_tx, pin_rx;
    uint32_t gcc_m_ahb, gcc_s_ahb, gcc_se6, gcc_vote2;
    uint32_t gcc_cmd_rcgr, gcc_cfg_rcgr, gcc_rcg_m, gcc_rcg_n, gcc_rcg_d;
    uint32_t gcc_cmd_dfsr, gcc_gpll0_mode, gcc_gpll0_vote;
    uint32_t dfs_rates[GBT_GCC_DFS_MAX_LEVELS];
    uint32_t inferred_ser_clk_hz;
    unsigned m_ahb_on, s_ahb_on, se6_on, clocks_on;
    unsigned gcc_dfs_enabled, gcc_dfs_level, gpll0_locked;
    unsigned sw_ctrl_pdc_present, sw_ctrl_pdc_wake_en;
    unsigned uart_pins_muxed;

    /* Read-only QUPv3 wrapper + GENI SE14 snapshot (valid only when se_probed == 1). */
    unsigned se_probed;
    uint32_t qup_hw_ver;
    uint32_t fw_rev, if_disable, status;
    uint32_t ser_m_clk_cfg, ser_s_clk_cfg;
    uint32_t dma_mode_en, dma_tx_irq, dma_rx_irq, dma_debug;
    uint32_t hw_param0, hw_param1;
    uint32_t tx_fifo_status, rx_fifo_status, ios;
    uint32_t tx_trans_cfg, rx_trans_cfg, manual_rfr;
    uint32_t tx_word_len, rx_word_len, rx_stale_cnt;

    unsigned proto, oversampling;
    unsigned tx_fifo_depth, rx_fifo_depth;
    unsigned tx_fifo_width, rx_fifo_width;
    unsigned fifo_disabled, dma_active, busy, cts_asserted;
    unsigned hw_ready_for_fifo;

    /* Active FIFO transport state (populated only after opt-in gbt_uart_init_fifo). */
    unsigned initialized;
    uint32_t active_baud, active_ser_clk_hz, active_clk_div;
    uint32_t orig_manual_rfr, orig_tx_cfg, orig_rx_cfg;
    uint32_t orig_m_clk, orig_s_clk;
    uint32_t orig_cgc_ctrl, orig_dma_gen_cfg, orig_output_ctrl, orig_clk_sel;
    uint8_t  rx_stash[GBT_UART_RX_STASH_CAP];
    unsigned rx_stash_pos, rx_stash_len;
    uint32_t last_m_irq, last_s_irq;
    uint32_t rx_overflows;
    uint64_t tx_bytes, rx_bytes;
    int error;
};

/* Tracks opt-in live hardware bring-up mutations for unconditional clean restoration. */
struct gbt_hw_bringup_state {
    unsigned gcc_configured;
    unsigned gcc_voted_by_us;
    unsigned gcc_rcg_modified;
    unsigned gcc_dfs_active;
    uint32_t orig_vote2;
    uint32_t orig_cmd_rcgr, orig_cfg_rcgr, orig_rcg_m, orig_rcg_n, orig_rcg_d;
    uint32_t active_se_clk_hz;
    unsigned active_dfs_level;

    unsigned pinmux_configured;
    uint32_t orig_uart_cfg[4]; /* GPIO 24 CTS, 25 RTS, 26 TX, 27 RX */

    unsigned bt_en_pulsed;
    unsigned bt_en_was_high;
    unsigned bt_en_refused_unpowered;
    uint32_t orig_bt_en_cfg;
    uint32_t orig_bt_en_io;
    unsigned post_bt_en_sw_ctrl;
};

static inline unsigned gbt_baud_table_count(void) { return 8u; }

static inline const struct gbt_baud_entry *gbt_baud_table_at(unsigned idx)
{
    /* Exact dividers for SM8650 ftbl_gcc_qupv3_wrap2_s6_clk_src (GPLL0_OUT_EVEN = 300 MHz). */
    static const struct gbt_baud_entry table[8] = {
        {  115200u,  7372800u, 4u,   7372800u, 2u, 0x00u,  384u, 15625u },
        {  230400u,  7372800u, 2u,   7372800u, 1u, 0x05u,  384u, 15625u },
        {  460800u, 14745600u, 2u,  14745600u, 1u, 0x07u,  768u, 15625u },
        {  921600u, 14745600u, 1u,  29491200u, 1u, 0x0au,  768u, 15625u },
        { 1000000u, 32000000u, 2u,  32000000u, 1u, 0x0bu,    8u,    75u },
        { 2000000u, 32000000u, 1u,  64000000u, 1u, 0x0du,    8u,    75u },
        { 3000000u, 48000000u, 1u,  96000000u, 1u, 0x0eu,    4u,    25u },
        { 3200000u, 51200000u, 1u, 102400000u, 1u, 0x11u,   64u,   375u }
    };
    return idx < 8u ? &table[idx] : NULL;
}

static inline const struct gbt_baud_entry *gbt_baud_lookup(uint32_t baud)
{
    for (unsigned i = 0u; i < gbt_baud_table_count(); i++) {
        const struct gbt_baud_entry *e = gbt_baud_table_at(i);
        if (e && e->baud == baud) return e;
    }
    return NULL;
}

/* Pure 64-bit integer clock-divider calculation (zero float / SIMD). */
static inline int gbt_uart_calc_div(uint32_t root_clk_hz, uint32_t baud,
    unsigned oversampling, uint32_t *out_div, uint32_t *out_actual_baud,
    uint32_t *out_err_permille)
{
    if (!root_clk_hz || !baud || (oversampling != 16u && oversampling != 32u))
        return GBT_UART_ARGUMENT;
    uint64_t denom = (uint64_t)baud * (uint64_t)oversampling;
    if (!denom) return GBT_UART_ARGUMENT;
    uint64_t div = ((uint64_t)root_clk_hz + (denom / 2u)) / denom;
    if (div == 0u || div > (uint64_t)GBT_SER_CLK_DIV_MAX) return GBT_UART_BAUD;
    uint64_t eff_div = div * (uint64_t)oversampling;
    uint64_t actual = ((uint64_t)root_clk_hz + (eff_div / 2u)) / eff_div;
    uint64_t diff = actual >= (uint64_t)baud ? (actual - (uint64_t)baud) : ((uint64_t)baud - actual);
    uint64_t err_pm = (diff * 1000u + ((uint64_t)baud / 2u)) / (uint64_t)baud;
    if (out_div) *out_div = (uint32_t)div;
    if (out_actual_baud) *out_actual_baud = (uint32_t)actual;
    if (out_err_permille) *out_err_permille = (uint32_t)err_pm;
    if (err_pm > GBT_UART_MAX_BAUD_ERR_PM) return GBT_UART_BAUD;
    return GBT_UART_OK;
}

static inline void gbt_uart_zero_state(struct gbt_uart_state *s)
{
    unsigned char *p = (unsigned char *)s;
    for (size_t i = 0u; i < sizeof(*s); i++) p[i] = 0u;
}

static inline void gbt_hw_bringup_zero(struct gbt_hw_bringup_state *b)
{
    unsigned char *p = (unsigned char *)b;
    for (size_t i = 0u; i < sizeof(*b); i++) p[i] = 0u;
}

/* Exact ftbl_gcc_qupv3_wrap2_s6_clk_src entries from OnePlus gcc-pineapple.c. */
static inline const struct gbt_rcg_rate_entry *gbt_rcg_rate_lookup(uint32_t target_hz)
{
    static const struct gbt_rcg_rate_entry table[13] = {
        {   7372800u, GBT_GCC_RCG_SRC_GPLL0_EVEN,  1u,  384u, 15625u },
        {  14745600u, GBT_GCC_RCG_SRC_GPLL0_EVEN,  1u,  768u, 15625u },
        {  19200000u, GBT_GCC_RCG_SRC_BI_TCXO,     1u,    0u,     0u },
        {  29491200u, GBT_GCC_RCG_SRC_GPLL0_EVEN,  1u, 1536u, 15625u },
        {  32000000u, GBT_GCC_RCG_SRC_GPLL0_EVEN,  1u,    8u,    75u },
        {  48000000u, GBT_GCC_RCG_SRC_GPLL0_EVEN,  1u,    4u,    25u },
        {  51200000u, GBT_GCC_RCG_SRC_GPLL0_EVEN,  1u,   64u,   375u },
        {  64000000u, GBT_GCC_RCG_SRC_GPLL0_EVEN,  1u,   16u,    75u },
        {  75000000u, GBT_GCC_RCG_SRC_GPLL0_EVEN,  7u,    0u,     0u },
        {  80000000u, GBT_GCC_RCG_SRC_GPLL0_EVEN,  1u,    4u,    15u },
        {  96000000u, GBT_GCC_RCG_SRC_GPLL0_EVEN,  1u,    8u,    25u },
        { 100000000u, GBT_GCC_RCG_SRC_GPLL0_MAIN, 11u,    0u,     0u },
        { 102400000u, GBT_GCC_RCG_SRC_GPLL0_EVEN,  1u,  128u,   375u }
    };
    for (unsigned i = 0u; i < 13u; i++) {
        if (table[i].rate_hz == target_hz) return &table[i];
    }
    return NULL;
}

/* Exact clk-rcg2.c __clk_rcg2_configure() 16-bit M/N/2D register encoding. */
static inline void gbt_gcc_encode_mnd(uint32_t m, uint32_t n,
    uint32_t *out_reg_m, uint32_t *out_reg_n, uint32_t *out_reg_d)
{
    if (n == 0u || m == n) {
        if (out_reg_m) *out_reg_m = 0u;
        if (out_reg_n) *out_reg_n = 0u;
        if (out_reg_d) *out_reg_d = 0u;
        return;
    }
    uint32_t n_minus_m = n - m;
    uint32_t two_n_minus_m = n_minus_m * 2u;
    uint32_t d_val = n;
    if (d_val < m) d_val = m;
    if (d_val > two_n_minus_m) d_val = two_n_minus_m;
    if (out_reg_m) *out_reg_m = m & 0xffffu;
    if (out_reg_n) *out_reg_n = (~n_minus_m) & 0xffffu;
    if (out_reg_d) *out_reg_d = (~d_val) & 0xffffu;
}

static inline int gbt_gcc_rcg_config_for_hz(uint32_t target_hz,
    uint32_t *out_src, uint32_t *out_cfg_bits,
    uint32_t *out_reg_m, uint32_t *out_reg_n, uint32_t *out_reg_d)
{
    const struct gbt_rcg_rate_entry *e = gbt_rcg_rate_lookup(target_hz);
    if (!e) return GBT_UART_BAUD;
    uint32_t reg_m = 0u, reg_n = 0u, reg_d = 0u;
    gbt_gcc_encode_mnd((uint32_t)e->m, (uint32_t)e->n, &reg_m, &reg_n, &reg_d);
    uint32_t cfg = (e->hid & GBT_GCC_RCG_CFG_HID_MASK) |
                   ((e->src_sel & 0x07u) << GBT_GCC_RCG_CFG_SRC_SHIFT) |
                   GBT_GCC_RCG_CFG_HW_CLK_CTRL;
    if (e->n != 0u && e->m != e->n) cfg |= GBT_GCC_RCG_CFG_DUAL_EDGE;
    if (out_src) *out_src = e->src_sel;
    if (out_cfg_bits) *out_cfg_bits = cfg;
    if (out_reg_m) *out_reg_m = reg_m;
    if (out_reg_n) *out_reg_n = reg_n;
    if (out_reg_d) *out_reg_d = reg_d;
    return GBT_UART_OK;
}

static inline void gbt_uart_snap_gpio(const struct gbt_uart_io *io, unsigned space,
    unsigned read_intr, struct gbt_gpio_snap *out)
{
    out->cfg = io->read(io->context, space, GBT_TLMM_CFG_OFF);
    out->io = io->read(io->context, space, GBT_TLMM_IO_OFF);
    out->intr_cfg = read_intr ? io->read(io->context, space, GBT_TLMM_INTR_CFG_OFF) : 0u;
    if (out->cfg == 0xffffffffu || out->io == 0xffffffffu) {
        out->mux = 0xffu;
        out->oe = 0u;
        out->in_level = 0u;
        out->out_level = 0u;
        return;
    }
    out->mux = (out->cfg >> GBT_TLMM_MUX_SHIFT) & GBT_TLMM_MUX_MASK;
    out->oe = !!(out->cfg & GBT_TLMM_OE_BIT);
    out->in_level = !!(out->io & GBT_TLMM_IO_IN_BIT);
    out->out_level = !!(out->io & GBT_TLMM_IO_OUT_BIT);
}

static inline unsigned gbt_gcc_ahb_clock_on(uint32_t cbcr, uint32_t vote, uint32_t vote_bit)
{
    if (cbcr == 0xffffffffu || vote == 0xffffffffu) return 0u;
    if (!(cbcr & GBT_GCC_CBCR_CLK_OFF)) return 1u;
    /* SM8650 QUPv3 AHB clocks enable HWCG (bit 1): CLK_OFF may stay 1 while idle if voted on. */
    return ((cbcr & GBT_GCC_CBCR_HW_CTL) != 0u) && ((vote & vote_bit) != 0u);
}

static inline unsigned gbt_gcc_se_clock_on(uint32_t cbcr)
{
    return cbcr != 0xffffffffu && !(cbcr & GBT_GCC_CBCR_CLK_OFF);
}

/* Decode SM8650 gcc_qupv3_wrap2_s6_clk_src rate from live RCG2 registers (read-only).
 * parent_map_10: 0=BI_TCXO(19.2M), 1=GPLL0_MAIN(600M), 6=GPLL0_EVEN(300M). */
static inline uint32_t gbt_gcc_decode_rcg_hz(uint32_t cfg_rcgr, uint32_t reg_m, uint32_t reg_n)
{
    if (cfg_rcgr == 0xffffffffu || reg_m == 0xffffffffu || reg_n == 0xffffffffu) return 0u;
    unsigned src_sel = (cfg_rcgr >> 8) & 0x07u;
    uint64_t parent_hz = 0u;
    if (src_sel == 0u) parent_hz = 19200000u;
    else if (src_sel == 1u) parent_hz = 600000000u;
    else if (src_sel == 6u) parent_hz = 300000000u;
    else return 0u;

    unsigned hid = cfg_rcgr & 0x1fu;
    uint64_t rate = (hid > 1u) ? ((parent_hz * 2u) / (uint64_t)(hid + 1u)) : parent_hz;
    unsigned mode = (cfg_rcgr >> 12) & 0x03u;
    if (mode == 2u) {
        uint32_t m = reg_m & 0xffffu;
        uint32_t not_n_minus_m = reg_n & 0xffffu;
        uint32_t n_minus_m = (~not_n_minus_m) & 0xffffu;
        uint32_t n = n_minus_m + m;
        if (!m || !n) return 0u;
        rate = (rate * (uint64_t)m) / (uint64_t)n;
    }
    return rate <= 0xffffffffu ? (uint32_t)rate : 0u;
}

/* Strictly read-only probe: inspects TLMM + GCC first; touches 0x008c0000/0x00898000
 * ONLY when GCC proves wrap2 m-ahb, s-ahb, and se6 clocks are active. Zero writes. */
static inline int gbt_uart_probe_ro(const struct gbt_uart_io *io, struct gbt_uart_state *s)
{
    if (!io || !s || !io->read) return GBT_UART_ARGUMENT;
    gbt_uart_zero_state(s);

    gbt_uart_snap_gpio(io, GBT_SPACE_GPIO_WL_EN, 0u, &s->wl_en);
    gbt_uart_snap_gpio(io, GBT_SPACE_GPIO_BT_EN, 0u, &s->bt_en);
    gbt_uart_snap_gpio(io, GBT_SPACE_GPIO_SW_CTRL, 1u, &s->sw_ctrl);
    gbt_uart_snap_gpio(io, GBT_SPACE_GPIO_CTS, 0u, &s->pin_cts);
    gbt_uart_snap_gpio(io, GBT_SPACE_GPIO_RTS, 0u, &s->pin_rts);
    gbt_uart_snap_gpio(io, GBT_SPACE_GPIO_TX, 0u, &s->pin_tx);
    gbt_uart_snap_gpio(io, GBT_SPACE_GPIO_RX, 0u, &s->pin_rx);

    if (s->sw_ctrl.intr_cfg != 0xffffffffu) {
        s->sw_ctrl_pdc_present = !!(s->sw_ctrl.intr_cfg & GBT_TLMM_INTR_PDC_PRESENT);
        s->sw_ctrl_pdc_wake_en = !!(s->sw_ctrl.intr_cfg & GBT_TLMM_INTR_PDC_WAKE_EN);
    }
    s->uart_pins_muxed =
        (s->pin_cts.mux == GBT_GPIO_UART_MUX) &&
        (s->pin_rts.mux == GBT_GPIO_UART_MUX) &&
        (s->pin_tx.mux == GBT_GPIO_UART_MUX) &&
        (s->pin_rx.mux == GBT_GPIO_UART_MUX);

    s->gcc_m_ahb = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_M_AHB_CBCR);
    s->gcc_s_ahb = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S_AHB_CBCR);
    s->gcc_se6 = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_CBCR);
    s->gcc_vote2 = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_APCS_VOTE2);
    s->gcc_cmd_rcgr = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_CMD_RCGR);
    s->gcc_cfg_rcgr = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_CFG_RCGR);
    s->gcc_rcg_m = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_M);
    s->gcc_rcg_n = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_N);
    s->gcc_rcg_d = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_D);
    s->gcc_cmd_dfsr = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_CMD_DFSR);
    s->gcc_gpll0_mode = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_GPLL0_MODE);
    s->gcc_gpll0_vote = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_APCS_GPLL_VOTE);

    s->m_ahb_on = gbt_gcc_ahb_clock_on(s->gcc_m_ahb, s->gcc_vote2, GBT_GCC_VOTE2_M_AHB_BIT);
    s->s_ahb_on = gbt_gcc_ahb_clock_on(s->gcc_s_ahb, s->gcc_vote2, GBT_GCC_VOTE2_S_AHB_BIT);
    s->se6_on = gbt_gcc_se_clock_on(s->gcc_se6);
    s->clocks_on = s->m_ahb_on && s->s_ahb_on && s->se6_on;
    s->gpll0_locked = (s->gcc_gpll0_mode != 0xffffffffu) &&
                      ((s->gcc_gpll0_mode & (GBT_GCC_PLL_LOCK_DET | GBT_GCC_PLL_ACTIVE_FLAG)) != 0u);
    s->gcc_dfs_enabled = (s->gcc_cmd_dfsr != 0xffffffffu) &&
                         ((s->gcc_cmd_dfsr & GBT_GCC_CMD_DFSR_EN) != 0u);
    if (s->gcc_dfs_enabled) {
        s->gcc_dfs_level = (s->gcc_cmd_dfsr >> GBT_GCC_CMD_DFSR_LVL_SHIFT) &
                           GBT_GCC_CMD_DFSR_LVL_MASK;
        for (unsigned l = 0u; l < GBT_GCC_DFS_MAX_LEVELS; l++) {
            uint32_t dcfg = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_PERF_DFSR(l));
            uint32_t dm = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_PERF_M_DFSR(l));
            uint32_t dn = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_PERF_N_DFSR(l));
            s->dfs_rates[l] = gbt_gcc_decode_rcg_hz(dcfg, dm, dn);
        }
        s->inferred_ser_clk_hz = s->dfs_rates[s->gcc_dfs_level];
    } else {
        s->inferred_ser_clk_hz = gbt_gcc_decode_rcg_hz(s->gcc_cfg_rcgr, s->gcc_rcg_m, s->gcc_rcg_n);
    }

    if (!s->clocks_on) {
        s->error = GBT_UART_CLOCK_OFF;
        return GBT_UART_CLOCK_OFF;
    }

    if (io->ensure_se && !io->ensure_se(io->context)) {
        s->error = GBT_UART_MAP;
        return GBT_UART_MAP;
    }

    s->qup_hw_ver = io->read(io->context, GBT_SPACE_QUP_WRAP, GBT_QUPV3_HW_VER_REG);
    s->fw_rev = io->read(io->context, GBT_SPACE_UART_SE, GBT_GENI_FW_REVISION_RO);
    s->if_disable = io->read(io->context, GBT_SPACE_UART_SE, GBT_GENI_IF_DISABLE_RO);
    s->status = io->read(io->context, GBT_SPACE_UART_SE, GBT_GENI_STATUS);
    s->ser_m_clk_cfg = io->read(io->context, GBT_SPACE_UART_SE, GBT_GENI_SER_M_CLK_CFG);
    s->ser_s_clk_cfg = io->read(io->context, GBT_SPACE_UART_SE, GBT_GENI_SER_S_CLK_CFG);
    s->dma_mode_en = io->read(io->context, GBT_SPACE_UART_SE, GBT_GENI_DMA_MODE_EN);
    s->dma_tx_irq = io->read(io->context, GBT_SPACE_UART_SE, GBT_SE_DMA_TX_IRQ_STAT);
    s->dma_rx_irq = io->read(io->context, GBT_SPACE_UART_SE, GBT_SE_DMA_RX_IRQ_STAT);
    s->dma_debug = io->read(io->context, GBT_SPACE_UART_SE, GBT_SE_DMA_DEBUG_REG0);
    s->hw_param0 = io->read(io->context, GBT_SPACE_UART_SE, GBT_SE_HW_PARAM_0);
    s->hw_param1 = io->read(io->context, GBT_SPACE_UART_SE, GBT_SE_HW_PARAM_1);
    s->tx_fifo_status = io->read(io->context, GBT_SPACE_UART_SE, GBT_GENI_TX_FIFO_STATUS);
    s->rx_fifo_status = io->read(io->context, GBT_SPACE_UART_SE, GBT_GENI_RX_FIFO_STATUS);
    s->ios = io->read(io->context, GBT_SPACE_UART_SE, GBT_GENI_IOS);
    s->tx_trans_cfg = io->read(io->context, GBT_SPACE_UART_SE, GBT_UART_TX_TRANS_CFG);
    s->rx_trans_cfg = io->read(io->context, GBT_SPACE_UART_SE, GBT_UART_RX_TRANS_CFG);
    s->manual_rfr = io->read(io->context, GBT_SPACE_UART_SE, GBT_UART_MANUAL_RFR);
    s->tx_word_len = io->read(io->context, GBT_SPACE_UART_SE, GBT_UART_TX_WORD_LEN);
    s->rx_word_len = io->read(io->context, GBT_SPACE_UART_SE, GBT_UART_RX_WORD_LEN);
    s->rx_stale_cnt = io->read(io->context, GBT_SPACE_UART_SE, GBT_UART_RX_STALE_CNT);
    s->se_probed = 1u;

    if (s->qup_hw_ver == 0xffffffffu || s->fw_rev == 0xffffffffu || s->status == 0xffffffffu) {
        s->error = GBT_UART_IO;
        return GBT_UART_IO;
    }

    s->oversampling = (s->qup_hw_ver >= GBT_QUP_SE_VERSION_2_5) ? 16u : 32u;
    s->proto = (s->fw_rev >> GBT_GENI_PROTO_SHIFT) & GBT_GENI_PROTO_MASK;
    s->fifo_disabled = !!(s->if_disable & GBT_FIFO_IF_DISABLE);
    s->tx_fifo_width = (s->hw_param0 >> 24) & 0x3fu;
    s->tx_fifo_depth = (s->hw_param0 >> 16) & 0xffu;
    s->rx_fifo_width = (s->hw_param1 >> 24) & 0x3fu;
    s->rx_fifo_depth = (s->hw_param1 >> 16) & 0xffu;
    s->dma_active = ((s->dma_mode_en & GBT_GENI_DMA_EN_BIT) != 0u) ||
                    ((s->dma_debug & 3u) != 0u) ||
                    (s->dma_tx_irq != 0u) || (s->dma_rx_irq != 0u);
    s->busy = (s->status & (GBT_GENI_M_CMD_ACTIVE | GBT_GENI_S_CMD_ACTIVE)) != 0u;
    s->cts_asserted = !(s->ios & GBT_IOS_CTS_N_IN);

    s->hw_ready_for_fifo =
        (s->proto == GBT_GENI_PROTO_UART) &&
        !s->fifo_disabled &&
        !s->dma_active &&
        !s->busy &&
        (s->tx_fifo_width == 32u) && (s->rx_fifo_width == 32u) &&
        (s->tx_fifo_depth >= 4u) && (s->tx_fifo_depth <= 64u) &&
        (s->rx_fifo_depth >= 4u) && (s->rx_fifo_depth <= 64u);
    s->error = GBT_UART_OK;
    return GBT_UART_OK;
}

static inline void gbt_hw_sleep_ms(const struct gbt_uart_io *io,
    void (*sleep_ms)(void *, unsigned), void *sleep_ctx, unsigned ms)
{
    if (!ms) return;
    if (sleep_ms) {
        sleep_ms(sleep_ctx, ms);
        return;
    }
    if (io && io->delay_us) {
        for (unsigned i = 0u; i < ms; i++) io->delay_us(io->context, 1000u);
    }
}

static inline int gbt_gcc_find_dfs_level_for_baud(const struct gbt_uart_state *s,
    uint32_t baud, unsigned os, unsigned *out_lvl, uint32_t *out_hz, uint32_t *out_div)
{
    if (!s || !s->gcc_dfs_enabled) return GBT_UART_ARGUMENT;
    unsigned found = 0u;
    unsigned best_lvl = 0u;
    uint32_t best_hz = 0u, best_div = 0u, best_err = 0xffffffffu;
    for (unsigned l = 0u; l < GBT_GCC_DFS_MAX_LEVELS; l++) {
        uint32_t hz = s->dfs_rates[l];
        uint32_t div = 0u, err_pm = 0u;
        if (!hz) continue;
        if (gbt_uart_calc_div(hz, baud, os, &div, NULL, &err_pm) != GBT_UART_OK) continue;
        if (!found || err_pm < best_err || (err_pm == best_err && hz < best_hz)) {
            found = 1u;
            best_lvl = l;
            best_hz = hz;
            best_div = div;
            best_err = err_pm;
        }
    }
    if (!found) return GBT_UART_BAUD;
    if (out_lvl) *out_lvl = best_lvl;
    if (out_hz) *out_hz = best_hz;
    if (out_div) *out_div = best_div;
    return GBT_UART_OK;
}

/* Exact OnePlus clk-rcg2.c sequence: CMD_ROOT_EN -> M/N/D/CFG -> CMD_UPDATE -> clear ROOT_EN. */
static inline int gbt_gcc_rcg_write_and_update(const struct gbt_uart_io *io,
    uint32_t cfg_val, uint32_t reg_m, uint32_t reg_n, uint32_t reg_d,
    unsigned raw_cfg_write)
{
    if (!io || !io->read || !io->write || !io->delay_us) return GBT_UART_ARGUMENT;
    uint32_t cmd = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_CMD_RCGR);
    if (cmd == 0xffffffffu) return GBT_UART_IO;
    unsigned was_forced = !!(cmd & GBT_GCC_RCG_CMD_ROOT_EN);

    if (!was_forced) {
        io->write(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_CMD_RCGR,
                  GBT_GCC_RCG_CMD_ROOT_EN);
        unsigned root_ready = 0u;
        for (unsigned i = 0u; i < 500u; i++) {
            uint32_t c = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_CMD_RCGR);
            if (c == 0xffffffffu) {
                io->write(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_CMD_RCGR, 0u);
                return GBT_UART_IO;
            }
            if (!(c & GBT_GCC_RCG_CMD_ROOT_OFF)) {
                root_ready = 1u;
                break;
            }
            io->delay_us(io->context, 1u);
        }
        if (!root_ready) {
            io->write(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_CMD_RCGR, 0u);
            return GBT_UART_TIMEOUT;
        }
    }

    io->write(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_M, reg_m);
    io->write(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_N, reg_n);
    io->write(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_D, reg_d);

    uint32_t next_cfg = cfg_val;
    if (!raw_cfg_write) {
        uint32_t cur_cfg = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_CFG_RCGR);
        if (cur_cfg == 0xffffffffu) {
            if (!was_forced) {
                io->write(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_CMD_RCGR, 0u);
            }
            return GBT_UART_IO;
        }
        next_cfg = (cur_cfg & ~GBT_GCC_RCG_CFG_MASK) | (cfg_val & GBT_GCC_RCG_CFG_MASK);
    }
    io->write(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_CFG_RCGR, next_cfg);

    io->write(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_CMD_RCGR,
              GBT_GCC_RCG_CMD_ROOT_EN | GBT_GCC_RCG_CMD_UPDATE);

    unsigned updated = 0u;
    for (unsigned i = 0u; i < 500u; i++) {
        uint32_t c = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_CMD_RCGR);
        if (c == 0xffffffffu) {
            if (!was_forced) {
                io->write(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_CMD_RCGR, 0u);
            }
            return GBT_UART_IO;
        }
        if (!(c & GBT_GCC_RCG_CMD_UPDATE)) {
            updated = 1u;
            break;
        }
        io->delay_us(io->context, 1u);
    }

    if (!was_forced) {
        io->write(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_CMD_RCGR, 0u);
    }
    return updated ? GBT_UART_OK : GBT_UART_TIMEOUT;
}

/* Program gcc_qupv3_wrap2_s6_clk_src to an exact SM8650 table rate (e.g. 7.3728 MHz / 51.2 MHz). */
static inline int gbt_gcc_set_se6_rate(const struct gbt_uart_io *io,
    struct gbt_uart_state *s, struct gbt_hw_bringup_state *b, uint32_t target_hz)
{
    if (!io || !s || !b || !io->read || !io->write || !io->delay_us) return GBT_UART_ARGUMENT;

    if (s->gcc_dfs_enabled) {
        for (unsigned l = 0u; l < GBT_GCC_DFS_MAX_LEVELS; l++) {
            if (s->dfs_rates[l] == target_hz) {
                if (s->se_probed) {
                    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_CLK_SEL,
                              l & GBT_GENI_CLK_SEL_MASK);
                }
                b->active_dfs_level = l;
                b->active_se_clk_hz = target_hz;
                s->gcc_dfs_level = l;
                s->inferred_ser_clk_hz = target_hz;
                return GBT_UART_OK;
            }
        }
        return GBT_UART_BAUD;
    }

    uint32_t src = 0u, cfg_bits = 0u, reg_m = 0u, reg_n = 0u, reg_d = 0u;
    int err = gbt_gcc_rcg_config_for_hz(target_hz, &src, &cfg_bits, &reg_m, &reg_n, &reg_d);
    if (err != GBT_UART_OK) return err;

    if (src != GBT_GCC_RCG_SRC_BI_TCXO) {
        uint32_t gpll0 = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_GPLL0_MODE);
        if (gpll0 == 0xffffffffu ||
            !(gpll0 & (GBT_GCC_PLL_LOCK_DET | GBT_GCC_PLL_ACTIVE_FLAG))) {
            return GBT_UART_CLOCK_OFF;
        }
    }

    if (!b->gcc_rcg_modified) {
        b->orig_cmd_rcgr = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_CMD_RCGR);
        b->orig_cfg_rcgr = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_CFG_RCGR);
        b->orig_rcg_m = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_M);
        b->orig_rcg_n = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_N);
        b->orig_rcg_d = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_D);
        if (b->orig_cmd_rcgr == 0xffffffffu || b->orig_cfg_rcgr == 0xffffffffu)
            return GBT_UART_IO;
    }

    err = gbt_gcc_rcg_write_and_update(io, cfg_bits, reg_m, reg_n, reg_d, 0u);
    if (err != GBT_UART_OK) return err;

    uint32_t rb_cfg = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_CFG_RCGR);
    uint32_t rb_m = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_M);
    uint32_t rb_n = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_N);
    uint32_t rb_hz = gbt_gcc_decode_rcg_hz(rb_cfg, rb_m, rb_n);
    b->gcc_rcg_modified = 1u;
    if (rb_hz != target_hz) return GBT_UART_IO;

    b->active_se_clk_hz = target_hz;
    s->gcc_cfg_rcgr = rb_cfg;
    s->gcc_rcg_m = rb_m;
    s->gcc_rcg_n = rb_n;
    s->gcc_rcg_d = reg_d;
    s->inferred_ser_clk_hz = target_hz;
    return GBT_UART_OK;
}

/* Opt-in GCC wrap2_s6 enable: requires wrap2 m_ahb & s_ahb already ON, configures RCG2
 * rate (when non-DFS), votes APCS_VOTE2 BIT(10), and waits for SE6_CBCR CLK_OFF == 0. */
static inline int gbt_hw_enable_gcc_se6(const struct gbt_uart_io *io,
    struct gbt_uart_state *s, struct gbt_hw_bringup_state *b, uint32_t init_clk_hz)
{
    if (!io || !s || !b || !io->read || !io->write || !io->delay_us) return GBT_UART_ARGUMENT;
    if (!s->m_ahb_on || !s->s_ahb_on) return GBT_UART_CLOCK_OFF;

    b->orig_vote2 = s->gcc_vote2;
    b->gcc_dfs_active = s->gcc_dfs_enabled;
    b->gcc_configured = 1u;

    if (!s->gcc_dfs_enabled && init_clk_hz != 0u && s->inferred_ser_clk_hz != init_clk_hz) {
        int rerr = gbt_gcc_set_se6_rate(io, s, b, init_clk_hz);
        if (rerr != GBT_UART_OK) return rerr;
    } else if (!s->gcc_dfs_enabled) {
        b->active_se_clk_hz = s->inferred_ser_clk_hz;
    }

    if (!s->se6_on) {
        uint32_t vote2 = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_APCS_VOTE2);
        if (vote2 == 0xffffffffu) return GBT_UART_IO;
        if (!(vote2 & GBT_GCC_VOTE2_S6_BIT)) {
            io->write(io->context, GBT_SPACE_GCC, GBT_GCC_APCS_VOTE2,
                      vote2 | GBT_GCC_VOTE2_S6_BIT);
            b->gcc_voted_by_us = 1u;
        }
        unsigned on = 0u;
        for (unsigned i = 0u; i < 500u; i++) {
            uint32_t cbcr = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_WRAP2_S6_CBCR);
            if (cbcr == 0xffffffffu) return GBT_UART_IO;
            if (gbt_gcc_se_clock_on(cbcr)) {
                s->gcc_se6 = cbcr;
                s->se6_on = 1u;
                on = 1u;
                break;
            }
            io->delay_us(io->context, 1u);
        }
        if (!on) {
            if (b->gcc_voted_by_us) {
                uint32_t cur = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_APCS_VOTE2);
                if (cur != 0xffffffffu) {
                    io->write(io->context, GBT_SPACE_GCC, GBT_GCC_APCS_VOTE2,
                              cur & ~GBT_GCC_VOTE2_S6_BIT);
                }
                b->gcc_voted_by_us = 0u;
            }
            return GBT_UART_TIMEOUT;
        }
    }

    s->clocks_on = s->m_ahb_on && s->s_ahb_on && s->se6_on;
    return GBT_UART_OK;
}

/* Opt-in TLMM GPIO 24..27 active HS-UART pinmux (runtime.dts qupv3_se14_cts/rts/tx/rx). */
static inline int gbt_hw_enable_uart_pinmux(const struct gbt_uart_io *io,
    struct gbt_hw_bringup_state *b)
{
    static const unsigned spaces[4] = {
        GBT_SPACE_GPIO_CTS, GBT_SPACE_GPIO_RTS, GBT_SPACE_GPIO_TX, GBT_SPACE_GPIO_RX
    };
    static const uint32_t active_cfgs[4] = {
        GBT_TLMM_UART_CTS_ACTIVE_CFG, GBT_TLMM_UART_RTS_ACTIVE_CFG,
        GBT_TLMM_UART_TX_ACTIVE_CFG,  GBT_TLMM_UART_RX_ACTIVE_CFG
    };
    if (!io || !b || !io->read || !io->write) return GBT_UART_ARGUMENT;

    for (unsigned i = 0u; i < 4u; i++) {
        uint32_t cfg = io->read(io->context, spaces[i], GBT_TLMM_CFG_OFF);
        if (cfg == 0xffffffffu) return GBT_UART_IO;
        b->orig_uart_cfg[i] = cfg;
    }

    for (unsigned i = 0u; i < 4u; i++) {
        uint32_t next = (b->orig_uart_cfg[i] & ~GBT_TLMM_CFG_LOW_MASK) | active_cfgs[i];
        io->write(io->context, spaces[i], GBT_TLMM_CFG_OFF, next);
    }
    b->pinmux_configured = 1u;

    for (unsigned i = 0u; i < 4u; i++) {
        uint32_t rb = io->read(io->context, spaces[i], GBT_TLMM_CFG_OFF);
        unsigned mux = (rb >> GBT_TLMM_MUX_SHIFT) & GBT_TLMM_MUX_MASK;
        if (rb == 0xffffffffu || mux != GBT_GPIO_UART_MUX) {
            for (unsigned j = 0u; j < 4u; j++) {
                io->write(io->context, spaces[j], GBT_TLMM_CFG_OFF, b->orig_uart_cfg[j]);
            }
            b->pinmux_configured = 0u;
            return GBT_UART_PINMUX;
        }
    }
    return GBT_UART_OK;
}

/* Opt-in safe GPIO 17 (BT_EN, active-high) assertion with shared WCN7850 rail verification.
 * NEVER touches GPIO 16 (WL_EN) or GPIO 18 (SW_CTRL). Refuses to toggle BT_EN unless
 * WL_EN output-high AND SW_CTRL input-high confirm shared UEFI WCN7850 rails are live. */
static inline int gbt_hw_bt_en_assert_safe(const struct gbt_uart_io *io,
    const struct gbt_uart_state *s, struct gbt_hw_bringup_state *b,
    void (*sleep_ms)(void *, unsigned), void *sleep_ctx, unsigned allow_toggle)
{
    if (!io || !s || !b || !io->read || !io->write) return GBT_UART_ARGUMENT;
    unsigned bt_en_high = (s->bt_en.oe && s->bt_en.out_level) || s->bt_en.in_level;
    if (bt_en_high) {
        b->bt_en_was_high = 1u;
        b->post_bt_en_sw_ctrl = s->sw_ctrl.in_level;
        return GBT_UART_OK;
    }
    if (!allow_toggle) return GBT_UART_POWER_OFF;

    unsigned wl_en_high = (s->wl_en.oe && s->wl_en.out_level);
    unsigned sw_ctrl_high = s->sw_ctrl.in_level;
    if (!wl_en_high || !sw_ctrl_high) {
        b->bt_en_refused_unpowered = 1u;
        return GBT_UART_POWER_OFF;
    }
    if (s->bt_en.cfg == 0xffffffffu || s->bt_en.io == 0xffffffffu) return GBT_UART_IO;

    b->orig_bt_en_cfg = s->bt_en.cfg;
    b->orig_bt_en_io = s->bt_en.io;

    /* Clean low settle before rising edge, matching btpower.c / hci_qca.c. */
    uint32_t io_low = b->orig_bt_en_io & ~GBT_TLMM_IO_OUT_BIT;
    uint32_t cfg_low = (b->orig_bt_en_cfg & ~GBT_TLMM_CFG_LOW_MASK) | GBT_TLMM_BT_EN_LOW_CFG;
    io->write(io->context, GBT_SPACE_GPIO_BT_EN, GBT_TLMM_IO_OFF, io_low);
    io->write(io->context, GBT_SPACE_GPIO_BT_EN, GBT_TLMM_CFG_OFF, cfg_low);
    b->bt_en_pulsed = 1u;
    gbt_hw_sleep_ms(io, sleep_ms, sleep_ctx, GBT_BT_EN_LOW_SETTLE_MS);

    /* Assert BT_EN active-high and wait >= 150 ms (160 ms) for WCN7850 ROM boot. */
    uint32_t io_high = io_low | GBT_TLMM_IO_OUT_BIT;
    uint32_t cfg_high = (b->orig_bt_en_cfg & ~GBT_TLMM_CFG_LOW_MASK) | GBT_TLMM_BT_EN_HIGH_CFG;
    io->write(io->context, GBT_SPACE_GPIO_BT_EN, GBT_TLMM_IO_OFF, io_high);
    io->write(io->context, GBT_SPACE_GPIO_BT_EN, GBT_TLMM_CFG_OFF, cfg_high);
    gbt_hw_sleep_ms(io, sleep_ms, sleep_ctx, GBT_BT_EN_BOOT_WAIT_MS);

    uint32_t bt_io_rb = io->read(io->context, GBT_SPACE_GPIO_BT_EN, GBT_TLMM_IO_OFF);
    uint32_t sw_io_rb = io->read(io->context, GBT_SPACE_GPIO_SW_CTRL, GBT_TLMM_IO_OFF);
    if (sw_io_rb != 0xffffffffu) b->post_bt_en_sw_ctrl = !!(sw_io_rb & GBT_TLMM_IO_IN_BIT);
    if (bt_io_rb == 0xffffffffu || !(bt_io_rb & GBT_TLMM_IO_OUT_BIT)) return GBT_UART_IO;
    return GBT_UART_OK;
}

/* Unconditionally restore BT_EN (if pulsed), GPIO 24..27 pinmux, and GCC SE6 vote/RCG2. */
static inline void gbt_hw_restore_all(const struct gbt_uart_io *io,
    struct gbt_hw_bringup_state *b, void (*sleep_ms)(void *, unsigned), void *sleep_ctx)
{
    if (!io || !b || !io->read || !io->write) return;

    if (b->bt_en_pulsed) {
        io->write(io->context, GBT_SPACE_GPIO_BT_EN, GBT_TLMM_IO_OFF,
                  b->orig_bt_en_io & ~GBT_TLMM_IO_OUT_BIT);
        io->write(io->context, GBT_SPACE_GPIO_BT_EN, GBT_TLMM_CFG_OFF, b->orig_bt_en_cfg);
        io->write(io->context, GBT_SPACE_GPIO_BT_EN, GBT_TLMM_IO_OFF, b->orig_bt_en_io);
        b->bt_en_pulsed = 0u;
        gbt_hw_sleep_ms(io, sleep_ms, sleep_ctx, GBT_BT_EN_OFF_SETTLE_MS);
    }

    if (b->pinmux_configured) {
        static const unsigned spaces[4] = {
            GBT_SPACE_GPIO_CTS, GBT_SPACE_GPIO_RTS, GBT_SPACE_GPIO_TX, GBT_SPACE_GPIO_RX
        };
        for (unsigned i = 0u; i < 4u; i++) {
            io->write(io->context, spaces[i], GBT_TLMM_CFG_OFF, b->orig_uart_cfg[i]);
        }
        b->pinmux_configured = 0u;
    }

    if (b->gcc_configured) {
        if (b->gcc_voted_by_us) {
            uint32_t cur = io->read(io->context, GBT_SPACE_GCC, GBT_GCC_APCS_VOTE2);
            if (cur != 0xffffffffu) {
                io->write(io->context, GBT_SPACE_GCC, GBT_GCC_APCS_VOTE2,
                          cur & ~GBT_GCC_VOTE2_S6_BIT);
            }
            if (io->delay_us) io->delay_us(io->context, 10u);
            b->gcc_voted_by_us = 0u;
        }
        if (b->gcc_rcg_modified && !b->gcc_dfs_active) {
            (void)gbt_gcc_rcg_write_and_update(io, b->orig_cfg_rcgr,
                b->orig_rcg_m, b->orig_rcg_n, b->orig_rcg_d, 1u);
            b->gcc_rcg_modified = 0u;
        }
        b->gcc_configured = 0u;
    }
}

static inline int gbt_uart_abort_seq(const struct gbt_uart_io *io,
    unsigned ctrl_reg, unsigned active_mask, unsigned irq_clear_reg)
{
    if (!io || !io->read || !io->write || !io->delay_us) return GBT_UART_ARGUMENT;
    if (!(io->read(io->context, GBT_SPACE_UART_SE, GBT_GENI_STATUS) & active_mask)) {
        io->write(io->context, GBT_SPACE_UART_SE, irq_clear_reg, 0xffffffffu);
        return GBT_UART_OK;
    }
    io->write(io->context, GBT_SPACE_UART_SE, ctrl_reg, GBT_CMD_ABORT_BIT);
    for (unsigned i = 0u; i < 1000u; i++) {
        uint32_t st = io->read(io->context, GBT_SPACE_UART_SE, GBT_GENI_STATUS);
        if (st == 0xffffffffu) return GBT_UART_IO;
        if (!(st & active_mask)) {
            io->write(io->context, GBT_SPACE_UART_SE, irq_clear_reg, 0xffffffffu);
            return GBT_UART_OK;
        }
        io->delay_us(io->context, 10u);
    }
    return GBT_UART_TIMEOUT;
}

static inline int gbt_uart_set_baud(const struct gbt_uart_io *io, struct gbt_uart_state *s,
    uint32_t baud)
{
    if (!io || !s || !io->write || !s->se_probed) return GBT_UART_ARGUMENT;
    unsigned os = s->oversampling ? s->oversampling : 16u;
    uint32_t clk_hz = 0u;
    uint32_t div = 0u;
    const struct gbt_baud_entry *entry = gbt_baud_lookup(baud);

    if (s->gcc_dfs_enabled) {
        unsigned dfs_lvl = 0u;
        int dce = gbt_gcc_find_dfs_level_for_baud(s, baud, os, &dfs_lvl, &clk_hz, &div);
        if (dce != GBT_UART_OK) {
            s->error = dce;
            return dce;
        }
        io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_CLK_SEL,
                  dfs_lvl & GBT_GENI_CLK_SEL_MASK);
        s->gcc_dfs_level = dfs_lvl;
        s->inferred_ser_clk_hz = clk_hz;
    } else if (io->set_ser_clk_hz && entry) {
        uint32_t req_hz = (os == 16u) ? entry->ser_clk_os16_hz : entry->ser_clk_os32_hz;
        if (io->set_ser_clk_hz(io->context, req_hz) == 0) {
            clk_hz = req_hz;
            div = (os == 16u) ? entry->div_os16 : entry->div_os32;
        }
    }
    if (!clk_hz) {
        if (io->get_ser_clk_hz) clk_hz = io->get_ser_clk_hz(io->context);
        if (!clk_hz) clk_hz = s->inferred_ser_clk_hz;
        if (!clk_hz && entry) clk_hz = (os == 16u) ? entry->ser_clk_os16_hz : entry->ser_clk_os32_hz;
        int ce = gbt_uart_calc_div(clk_hz, baud, os, &div, NULL, NULL);
        if (ce != GBT_UART_OK) {
            s->error = ce;
            return ce;
        }
    }

    uint32_t cfg = GBT_SER_CLK_EN | ((div & GBT_SER_CLK_DIV_MAX) << GBT_SER_CLK_DIV_SHIFT);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_SER_M_CLK_CFG, cfg);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_SER_S_CLK_CFG, cfg);
    s->ser_m_clk_cfg = cfg;
    s->ser_s_clk_cfg = cfg;
    s->active_baud = baud;
    s->active_ser_clk_hz = clk_hz;
    s->active_clk_div = div;
    return GBT_UART_OK;
}

static inline int gbt_uart_set_manual_rfr(const struct gbt_uart_io *io, struct gbt_uart_state *s,
    unsigned hold_off)
{
    if (!io || !s || !io->write || !s->initialized) return GBT_UART_ARGUMENT;
    uint32_t val = hold_off ? (GBT_UART_MANUAL_RFR_EN | GBT_UART_RFR_NOT_READY) : 0u;
    io->write(io->context, GBT_SPACE_UART_SE, GBT_UART_MANUAL_RFR, val);
    s->manual_rfr = val;
    return GBT_UART_OK;
}

static inline int gbt_uart_set_cts_flow(const struct gbt_uart_io *io, struct gbt_uart_state *s,
    unsigned enable_cts)
{
    if (!io || !s || !io->read || !io->write || !s->initialized) return GBT_UART_ARGUMENT;
    uint32_t cfg = io->read(io->context, GBT_SPACE_UART_SE, GBT_UART_TX_TRANS_CFG);
    if (cfg == 0xffffffffu) return GBT_UART_IO;
    if (enable_cts) cfg &= ~GBT_UART_CTS_MASK;
    else cfg |= GBT_UART_CTS_MASK;
    io->write(io->context, GBT_SPACE_UART_SE, GBT_UART_TX_TRANS_CFG, cfg);
    s->tx_trans_cfg = cfg;
    return GBT_UART_OK;
}

/* Opt-in FIFO initialization: performs full read-only preflight before any write. */
static inline int gbt_uart_init_fifo(const struct gbt_uart_io *io, struct gbt_uart_state *s,
    uint32_t baud, unsigned flow_control)
{
    if (!io || !s || !io->read || !io->write || !io->delay_us) return GBT_UART_ARGUMENT;
    int err = gbt_uart_probe_ro(io, s);
    if (err != GBT_UART_OK) return err;
    if (s->proto != GBT_GENI_PROTO_UART) return (s->error = GBT_UART_PROTO);
    if (s->fifo_disabled) return (s->error = GBT_UART_FIFO_DISABLED);
    if (s->dma_active || s->busy) return (s->error = GBT_UART_BUSY);
    if (!s->uart_pins_muxed) return (s->error = GBT_UART_PINMUX);
    if (!s->hw_ready_for_fifo) return (s->error = GBT_UART_IO);

    s->orig_manual_rfr = s->manual_rfr;
    s->orig_tx_cfg = s->tx_trans_cfg;
    s->orig_rx_cfg = s->rx_trans_cfg;
    s->orig_m_clk = s->ser_m_clk_cfg;
    s->orig_s_clk = s->ser_s_clk_cfg;
    s->orig_cgc_ctrl = io->read(io->context, GBT_SPACE_UART_SE, GBT_GENI_CGC_CTRL);
    s->orig_dma_gen_cfg = io->read(io->context, GBT_SPACE_UART_SE, GBT_SE_DMA_GENERAL_CFG);
    s->orig_output_ctrl = io->read(io->context, GBT_SPACE_UART_SE, GBT_GENI_OUTPUT_CTRL);
    s->orig_clk_sel = io->read(io->context, GBT_SPACE_UART_SE, GBT_GENI_CLK_SEL);

    /* Cold-start geni_se_io_init() + 10 us pad-output settle (qcom-geni-se.c / msm_geni_serial.c). */
    io->write(io->context, GBT_SPACE_UART_SE, GBT_SE_GSI_EVENT_EN, 0u);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_SE_IRQ_EN, 0u);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_SE_DMA_TX_IRQ_CLR, 0xffffffffu);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_SE_DMA_RX_IRQ_CLR, 0xffffffffu);
    if (s->orig_cgc_ctrl != 0xffffffffu) {
        io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_CGC_CTRL,
                  s->orig_cgc_ctrl | GBT_GENI_CGC_DEFAULT);
    }
    if (s->orig_dma_gen_cfg != 0xffffffffu) {
        io->write(io->context, GBT_SPACE_UART_SE, GBT_SE_DMA_GENERAL_CFG,
                  s->orig_dma_gen_cfg | GBT_SE_DMA_GEN_CFG_DEFAULT);
    }
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_OUTPUT_CTRL, GBT_GENI_OUTPUT_CTRL_DEFAULT);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_FORCE_DEFAULT, GBT_GENI_FORCE_DEFAULT_BIT);
    io->delay_us(io->context, 10u);

    /* Put RFR in manual not-ready while reconfiguring framing and clock dividers. */
    io->write(io->context, GBT_SPACE_UART_SE, GBT_UART_MANUAL_RFR,
              GBT_UART_MANUAL_RFR_EN | GBT_UART_RFR_NOT_READY);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_DMA_MODE_EN, 0u);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_M_IRQ_EN, 0u);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_S_IRQ_EN, 0u);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_M_IRQ_CLEAR, 0xffffffffu);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_S_IRQ_CLEAR, 0xffffffffu);

    /* 4x8 LSB-first FIFO packing, matching qcom_geni_serial_port_setup(). */
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_TX_PACKING_CFG0, GBT_UART_PACKING_CFG0);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_TX_PACKING_CFG1, GBT_UART_PACKING_CFG1);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_RX_PACKING_CFG0, GBT_UART_PACKING_CFG0);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_RX_PACKING_CFG1, GBT_UART_PACKING_CFG1);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_BYTE_GRAN, GBT_UART_BYTE_GRAN_4X8);

    /* 8N1 framing, zero loopback, hardware CTS optional. */
    uint32_t tx_cfg = flow_control ? 0u : GBT_UART_CTS_MASK;
    io->write(io->context, GBT_SPACE_UART_SE, GBT_UART_LOOPBACK_CFG, 0u);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_UART_TX_TRANS_CFG, tx_cfg);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_UART_RX_TRANS_CFG, 0u);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_UART_TX_PARITY_CFG, 0u);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_UART_RX_PARITY_CFG, 0u);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_UART_TX_WORD_LEN, GBT_UART_WORD_8BIT);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_UART_RX_WORD_LEN, GBT_UART_WORD_8BIT);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_UART_TX_STOP_BIT_LEN, GBT_UART_STOP_1BIT);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_UART_RX_STALE_CNT, GBT_UART_STALE_DEFAULT);

    unsigned rfr_wm = s->rx_fifo_depth > 2u ? (s->rx_fifo_depth - 2u) : 1u;
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_TX_WATERMARK, GBT_UART_TX_WM_DEFAULT);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_RX_WATERMARK, GBT_UART_RX_WM_DEFAULT);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_RX_RFR_WATERMARK, rfr_wm);

    err = gbt_uart_set_baud(io, s, baud);
    if (err != GBT_UART_OK) {
        io->write(io->context, GBT_SPACE_UART_SE, GBT_UART_TX_TRANS_CFG, s->orig_tx_cfg);
        io->write(io->context, GBT_SPACE_UART_SE, GBT_UART_RX_TRANS_CFG, s->orig_rx_cfg);
        io->write(io->context, GBT_SPACE_UART_SE, GBT_UART_MANUAL_RFR, s->orig_manual_rfr);
        if (s->orig_output_ctrl != 0xffffffffu)
            io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_OUTPUT_CTRL, s->orig_output_ctrl);
        if (s->orig_cgc_ctrl != 0xffffffffu)
            io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_CGC_CTRL, s->orig_cgc_ctrl);
        if (s->orig_dma_gen_cfg != 0xffffffffu)
            io->write(io->context, GBT_SPACE_UART_SE, GBT_SE_DMA_GENERAL_CFG, s->orig_dma_gen_cfg);
        if (s->gcc_dfs_enabled && s->orig_clk_sel != 0xffffffffu)
            io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_CLK_SEL, s->orig_clk_sel);
        return err;
    }

    /* Start secondary RX sequencer, then release auto-RFR so the controller can send. */
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_S_CMD0, GBT_UART_START_READ_CMD);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_UART_MANUAL_RFR, 0u);
    s->tx_trans_cfg = tx_cfg;
    s->rx_trans_cfg = 0u;
    s->manual_rfr = 0u;
    s->rx_stash_pos = 0u;
    s->rx_stash_len = 0u;
    s->initialized = 1u;
    s->error = GBT_UART_OK;
    return GBT_UART_OK;
}

static inline int gbt_uart_tx(const struct gbt_uart_io *io, struct gbt_uart_state *s,
    const uint8_t *data, size_t len, unsigned timeout_us)
{
    if (!io || !s || !data || !len || len > GBT_UART_TX_LEN_MAX ||
        !io->read || !io->write || !io->delay_us || !s->initialized)
        return GBT_UART_ARGUMENT;
    if (io->read(io->context, GBT_SPACE_UART_SE, GBT_GENI_STATUS) & GBT_GENI_M_CMD_ACTIVE)
        return (s->error = GBT_UART_BUSY);

    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_M_IRQ_CLEAR, 0xffffffffu);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_UART_TX_TRANS_LEN, (uint32_t)len);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_M_CMD0, GBT_UART_START_TX_CMD);

    size_t sent = 0u;
    uint64_t start = io->now_us ? io->now_us(io->context) : 0u;
    unsigned max_polls = timeout_us ? ((timeout_us / 10u) + 2u) : 10000u;

    for (unsigned poll = 0u; poll < max_polls; poll++) {
        uint32_t irq = io->read(io->context, GBT_SPACE_UART_SE, GBT_GENI_M_IRQ_STATUS);
        s->last_m_irq = irq;
        if (irq == 0xffffffffu || (irq & GBT_M_TX_ERR_MASK)) {
            (void)gbt_uart_abort_seq(io, GBT_GENI_M_CMD_CTRL, GBT_GENI_M_CMD_ACTIVE,
                                     GBT_GENI_M_IRQ_CLEAR);
            return (s->error = GBT_UART_IO);
        }

        while (sent < len) {
            uint32_t tfs = io->read(io->context, GBT_SPACE_UART_SE, GBT_GENI_TX_FIFO_STATUS);
            if (tfs == 0xffffffffu) {
                (void)gbt_uart_abort_seq(io, GBT_GENI_M_CMD_CTRL, GBT_GENI_M_CMD_ACTIVE,
                                         GBT_GENI_M_IRQ_CLEAR);
                return (s->error = GBT_UART_IO);
            }
            unsigned occ = tfs & GBT_TX_FIFO_WC_MASK;
            if (occ > s->tx_fifo_depth) {
                (void)gbt_uart_abort_seq(io, GBT_GENI_M_CMD_CTRL, GBT_GENI_M_CMD_ACTIVE,
                                         GBT_GENI_M_IRQ_CLEAR);
                return (s->error = GBT_UART_IO);
            }
            if (occ == s->tx_fifo_depth) break;
            unsigned avail = s->tx_fifo_depth - occ;
            while (avail > 0u && sent < len) {
                uint32_t word = 0u;
                for (unsigned b = 0u; b < 4u && sent < len; b++, sent++)
                    word |= ((uint32_t)data[sent]) << (b * 8u);
                io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_TX_FIFO, word);
                avail--;
            }
        }

        if (sent == len && !(irq & GBT_M_CMD_DONE_EN)) {
            uint32_t irq2 = io->read(io->context, GBT_SPACE_UART_SE, GBT_GENI_M_IRQ_STATUS);
            if (irq2 != 0xffffffffu) {
                s->last_m_irq = irq2;
                irq = irq2;
                if (irq & GBT_M_TX_ERR_MASK) {
                    (void)gbt_uart_abort_seq(io, GBT_GENI_M_CMD_CTRL, GBT_GENI_M_CMD_ACTIVE,
                                             GBT_GENI_M_IRQ_CLEAR);
                    return (s->error = GBT_UART_IO);
                }
            }
        }

        if (irq & GBT_M_CMD_DONE_EN) {
            io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_M_IRQ_CLEAR, irq);
            if (sent != len) return (s->error = GBT_UART_IO);
            s->tx_bytes += (uint64_t)len;
            return GBT_UART_OK;
        }
        if (io->now_us && timeout_us && (io->now_us(io->context) - start) >= (uint64_t)timeout_us)
            break;
        io->delay_us(io->context, 10u);
    }

    (void)gbt_uart_abort_seq(io, GBT_GENI_M_CMD_CTRL, GBT_GENI_M_CMD_ACTIVE, GBT_GENI_M_IRQ_CLEAR);
    return (s->error = GBT_UART_TIMEOUT);
}

/* Non-blocking RX FIFO poll with 4-byte word stash so partial reads never drop bytes. */
static inline int gbt_uart_rx_poll(const struct gbt_uart_io *io, struct gbt_uart_state *s,
    uint8_t *buf, size_t cap, size_t *out_read)
{
    if (!io || !s || !buf || !out_read || !io->read || !io->write || !s->initialized)
        return GBT_UART_ARGUMENT;
    size_t got = 0u;

    while (got < cap && s->rx_stash_pos < s->rx_stash_len)
        buf[got++] = s->rx_stash[s->rx_stash_pos++];
    if (s->rx_stash_pos == s->rx_stash_len) {
        s->rx_stash_pos = 0u;
        s->rx_stash_len = 0u;
    }

    while (got < cap) {
        uint32_t rfs = io->read(io->context, GBT_SPACE_UART_SE, GBT_GENI_RX_FIFO_STATUS);
        if (rfs == 0xffffffffu) {
            *out_read = got;
            return (s->error = GBT_UART_IO);
        }
        unsigned words = rfs & GBT_RX_FIFO_WC_MASK;
        unsigned rx_last = !!(rfs & GBT_RX_LAST_BIT);
        unsigned last_valid = (rfs >> GBT_RX_LAST_VALID_SHIFT) & GBT_RX_LAST_VALID_MASK;
        if (!words) {
            uint32_t sirq = io->read(io->context, GBT_SPACE_UART_SE, GBT_GENI_S_IRQ_STATUS);
            s->last_s_irq = sirq;
            if (sirq != 0xffffffffu) {
                if (sirq & (GBT_S_RX_FIFO_WR_ERR_EN | GBT_S_CMD_OVERRUN_EN))
                    s->rx_overflows++;
                uint32_t clr = sirq & (GBT_S_RX_FIFO_WM_EN | GBT_S_RX_FIFO_LAST_EN |
                                       GBT_S_RX_FIFO_WR_ERR_EN | GBT_S_CMD_OVERRUN_EN);
                if (clr) io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_S_IRQ_CLEAR, clr);
            }
            break;
        }
        if (words > s->rx_fifo_depth) {
            *out_read = got;
            return (s->error = GBT_UART_IO);
        }
        uint32_t word = io->read(io->context, GBT_SPACE_UART_SE, GBT_GENI_RX_FIFO);
        unsigned nbytes = 4u;
        if (words == 1u && rx_last && last_valid != 0u && last_valid < 4u)
            nbytes = last_valid;
        for (unsigned b = 0u; b < nbytes; b++) {
            uint8_t byte = (uint8_t)((word >> (b * 8u)) & 0xffu);
            if (got < cap) {
                buf[got++] = byte;
            } else if (s->rx_stash_len < GBT_UART_RX_STASH_CAP) {
                s->rx_stash[s->rx_stash_len++] = byte;
            }
        }
    }

    s->rx_bytes += (uint64_t)got;
    *out_read = got;
    return GBT_UART_OK;
}

/* Push 1 byte back to the front of rx_stash so non-blocking IBS RX draining
 * never drops a queued H4 packet indicator (e.g. 0x04) already pulled from FIFO. */
static inline int gbt_uart_rx_unget(struct gbt_uart_state *s, uint8_t byte)
{
    if (!s || !s->initialized) return GBT_UART_ARGUMENT;
    if (s->rx_stash_pos > 0u) {
        s->rx_stash[--s->rx_stash_pos] = byte;
    } else {
        if (s->rx_stash_len >= GBT_UART_RX_STASH_CAP) return GBT_UART_BUSY;
        for (unsigned i = s->rx_stash_len; i > 0u; i--)
            s->rx_stash[i] = s->rx_stash[i - 1u];
        s->rx_stash[0] = byte;
        s->rx_stash_len++;
    }
    if (s->rx_bytes > 0u) s->rx_bytes--;
    return GBT_UART_OK;
}

static inline int gbt_uart_rx_exact(const struct gbt_uart_io *io, struct gbt_uart_state *s,
    uint8_t *buf, size_t len, unsigned timeout_us)
{
    if (!io || !s || !buf || !io->delay_us || !s->initialized) return GBT_UART_ARGUMENT;
    if (!len) return GBT_UART_OK;
    size_t got = 0u;
    uint64_t start = io->now_us ? io->now_us(io->context) : 0u;
    unsigned max_polls = timeout_us ? ((timeout_us / 50u) + 2u) : 2000u;

    for (unsigned poll = 0u; poll < max_polls && got < len; poll++) {
        size_t chunk = 0u;
        int err = gbt_uart_rx_poll(io, s, buf + got, len - got, &chunk);
        if (err != GBT_UART_OK) return err;
        got += chunk;
        if (got == len) return GBT_UART_OK;
        if (io->now_us && timeout_us && (io->now_us(io->context) - start) >= (uint64_t)timeout_us)
            break;
        if (!chunk) io->delay_us(io->context, 50u);
    }
    return (s->error = GBT_UART_TIMEOUT);
}

/* Silently drain stale RX FIFO / stashed bytes until line stays quiet for quiet_us. */
static inline int gbt_uart_drain_rx(const struct gbt_uart_io *io, struct gbt_uart_state *s,
    size_t max_bytes, unsigned quiet_us, size_t *out_drained)
{
    if (!io || !s || !io->delay_us || !s->initialized) return GBT_UART_ARGUMENT;
    size_t total = 0u;
    unsigned quiet_elapsed = 0u;
    uint8_t scratch[32];

    while (total < max_bytes) {
        size_t want = (max_bytes - total) < sizeof(scratch) ? (max_bytes - total) : sizeof(scratch);
        size_t chunk = 0u;
        int err = gbt_uart_rx_poll(io, s, scratch, want, &chunk);
        if (err != GBT_UART_OK) {
            if (out_drained) *out_drained = total;
            return err;
        }
        if (chunk > 0u) {
            total += chunk;
            quiet_elapsed = 0u;
            continue;
        }
        if (quiet_elapsed >= quiet_us) break;
        io->delay_us(io->context, 100u);
        quiet_elapsed += 100u;
    }
    if (out_drained) *out_drained = total;
    return GBT_UART_OK;
}

static inline int gbt_uart_shutdown(const struct gbt_uart_io *io, struct gbt_uart_state *s)
{
    if (!io || !s || !io->read || !io->write || !io->delay_us) return GBT_UART_ARGUMENT;
    if (!s->initialized) return GBT_UART_OK;
    /* Hold off peer before aborting sequencers and restoring saved registers. */
    io->write(io->context, GBT_SPACE_UART_SE, GBT_UART_MANUAL_RFR,
              GBT_UART_MANUAL_RFR_EN | GBT_UART_RFR_NOT_READY);
    int em = gbt_uart_abort_seq(io, GBT_GENI_M_CMD_CTRL, GBT_GENI_M_CMD_ACTIVE,
                                GBT_GENI_M_IRQ_CLEAR);
    int es = gbt_uart_abort_seq(io, GBT_GENI_S_CMD_CTRL, GBT_GENI_S_CMD_ACTIVE,
                                GBT_GENI_S_IRQ_CLEAR);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_FORCE_DEFAULT, GBT_GENI_FORCE_DEFAULT_BIT);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_M_IRQ_EN, 0u);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_S_IRQ_EN, 0u);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_UART_TX_TRANS_CFG, s->orig_tx_cfg);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_UART_RX_TRANS_CFG, s->orig_rx_cfg);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_SER_M_CLK_CFG, s->orig_m_clk);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_SER_S_CLK_CFG, s->orig_s_clk);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_UART_MANUAL_RFR, s->orig_manual_rfr);
    if (s->orig_output_ctrl != 0xffffffffu)
        io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_OUTPUT_CTRL, s->orig_output_ctrl);
    if (s->orig_cgc_ctrl != 0xffffffffu)
        io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_CGC_CTRL, s->orig_cgc_ctrl);
    if (s->orig_dma_gen_cfg != 0xffffffffu)
        io->write(io->context, GBT_SPACE_UART_SE, GBT_SE_DMA_GENERAL_CFG, s->orig_dma_gen_cfg);
    if (s->gcc_dfs_enabled && s->orig_clk_sel != 0xffffffffu)
        io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_CLK_SEL, s->orig_clk_sel);
    s->initialized = 0u;
    s->rx_stash_pos = 0u;
    s->rx_stash_len = 0u;
    return em ? em : es;
}
#endif
