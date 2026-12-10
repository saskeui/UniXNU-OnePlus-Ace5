/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Ace 5 (giulia / SM8650): WCN7850 ("bt_kiwi") QUPv3 GENI HS-UART core.
 *
 * Verified hardware truth (E:\ace5-unixnu\stock\dtb\runtime.dtb +
 * OnePlusOSS/android_kernel_oneplus_sm8650@d763ed47deec55451366c1187f813f2f309d88a7):
 *   - QUPv3 Wrapper 2: /soc/qcom,qupv3_2_geni_se@8c0000 (0x008c0000 / 0x2000)
 *       m-ahb = gcc_qupv3_wrap_2_m_ahb_clk (CBCR 0x2328c HWCG bit1, vote 0x52010 BIT(2))
 *       s-ahb = gcc_qupv3_wrap_2_s_ahb_clk (CBCR 0x23290 HWCG bit1, vote 0x52010 BIT(1))
 *   - GENI HS-UART SE14 (qup2_se6): /soc/qcom,qupv3_2_geni_se@8c0000/qcom,qup_uart@898000
 *       reg = <0x00898000 0x4000>, GIC SPI 461 (0x1cd, INTID 493), wakeup-byte = 0xfd
 *       se-clk = gcc_qupv3_wrap2_s6_clk (CBCR 0x1e754, vote 0x52010 BIT(10), RCG 0x1e760)
 *       pinctrl (TLMM 0x0f100000 + gpio*0x1000, active mux = 1 qup2_se6_l0..l3):
 *         GPIO 24 = CTS, GPIO 25 = RTS/RFR, GPIO 26 = TX, GPIO 27 = RX (wake IRQ)
 *   - Shared WCN7850 combo radio (/soc/bt_kiwi, compatible = "qcom,kiwi"):
 *         GPIO 16 = WL_EN (never mutated by BT), GPIO 17 = BT_EN, GPIO 18 = SW_CTRL (PDC75)
 *
 * Register layout & FIFO/RFR/oversampling rules: Linux qcom_geni_serial.c & geni-se.h.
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

/* SM8650 GCC QUPv3 Wrapper 2 & SE14 (qup2_se6) offsets (gcc-pineapple.c). */
#define GBT_GCC_WRAP2_M_AHB_CBCR     0x2328cu
#define GBT_GCC_WRAP2_S_AHB_CBCR     0x23290u
#define GBT_GCC_WRAP2_S6_CBCR        0x1e754u
#define GBT_GCC_WRAP2_S6_CMD_RCGR    0x1e760u
#define GBT_GCC_WRAP2_S6_CFG_RCGR    0x1e764u
#define GBT_GCC_WRAP2_S6_M           0x1e768u
#define GBT_GCC_WRAP2_S6_N           0x1e76cu
#define GBT_GCC_WRAP2_S6_D           0x1e770u
#define GBT_GCC_APCS_VOTE2           0x52010u
#define GBT_GCC_CBCR_CLK_OFF         0x80000000u
#define GBT_GCC_CBCR_HW_CTL          (1u << 1)
#define GBT_GCC_VOTE2_S_AHB_BIT      (1u << 1)
#define GBT_GCC_VOTE2_M_AHB_BIT      (1u << 2)
#define GBT_GCC_VOTE2_S6_BIT         (1u << 10)

/* QUPv3 Wrapper register offsets (geni-se.h). */
#define GBT_QUPV3_HW_VER_REG         0x004u
#define GBT_QUP_SE_VERSION_2_5       0x20050000u

/* Common QUPv3 GENI Serial Engine register offsets (geni-se.h). */
#define GBT_GENI_FORCE_DEFAULT       0x020u
#define GBT_GENI_OUTPUT_CTRL         0x024u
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
#define GBT_SE_DMA_RX_IRQ_STAT       0xd40u
#define GBT_SE_HW_PARAM_0            0xe24u
#define GBT_SE_HW_PARAM_1            0xe28u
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
    GBT_UART_TIMEOUT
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
    uint32_t gcc_cmd_rcgr, gcc_cfg_rcgr, gcc_rcg_m, gcc_rcg_n;
    uint32_t inferred_ser_clk_hz;
    unsigned m_ahb_on, s_ahb_on, se6_on, clocks_on;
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
    uint8_t  rx_stash[4];
    unsigned rx_stash_pos, rx_stash_len;
    uint32_t last_m_irq, last_s_irq;
    uint64_t tx_bytes, rx_bytes;
    int error;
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

    s->m_ahb_on = gbt_gcc_ahb_clock_on(s->gcc_m_ahb, s->gcc_vote2, GBT_GCC_VOTE2_M_AHB_BIT);
    s->s_ahb_on = gbt_gcc_ahb_clock_on(s->gcc_s_ahb, s->gcc_vote2, GBT_GCC_VOTE2_S_AHB_BIT);
    s->se6_on = gbt_gcc_se_clock_on(s->gcc_se6);
    s->clocks_on = s->m_ahb_on && s->s_ahb_on && s->se6_on;
    s->inferred_ser_clk_hz = gbt_gcc_decode_rcg_hz(s->gcc_cfg_rcgr, s->gcc_rcg_m, s->gcc_rcg_n);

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

    if (io->set_ser_clk_hz && entry) {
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
            if (sirq != 0xffffffffu && (sirq & (GBT_S_RX_FIFO_WM_EN | GBT_S_RX_FIFO_LAST_EN))) {
                io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_S_IRQ_CLEAR,
                          sirq & (GBT_S_RX_FIFO_WM_EN | GBT_S_RX_FIFO_LAST_EN));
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
            } else if (s->rx_stash_len < 4u) {
                s->rx_stash[s->rx_stash_len++] = byte;
            }
        }
    }

    s->rx_bytes += (uint64_t)got;
    *out_read = got;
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
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_M_IRQ_EN, 0u);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_S_IRQ_EN, 0u);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_UART_TX_TRANS_CFG, s->orig_tx_cfg);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_UART_RX_TRANS_CFG, s->orig_rx_cfg);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_SER_M_CLK_CFG, s->orig_m_clk);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_GENI_SER_S_CLK_CFG, s->orig_s_clk);
    io->write(io->context, GBT_SPACE_UART_SE, GBT_UART_MANUAL_RFR, s->orig_manual_rfr);
    s->initialized = 0u;
    s->rx_stash_pos = 0u;
    s->rx_stash_len = 0u;
    return em ? em : es;
}
#endif
