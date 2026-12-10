/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host test suite for Ace 5 (giulia / SM8650) WCN7850 Bluetooth 5.4 foundation:
 *   - QUPv3 GENI HS-UART (0x00898000) clock-gated read-only probe, RCG2 decode,
 *     baud divider math (115200 -> 3.2 Mbps), 4x8 FIFO packing, partial-word RX
 *     stash, manual RFR/CTS flow control, abort & restore.
 *   - QCA WCN7850 H4 HCI + EDL TLV/NVM protocol (version, build info, board ID,
 *     3.2 Mbps baud switch, 245-byte chunked EDL_PATCH_TLV_REQ, overflow-safe
 *     TLV/NVM parser, Stage-2 HCI resync & silent line drain).
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../ios16/bt/giulia_bt_geni_uart.h"
#include "../ios16/bt/giulia_bt_hci_qca.h"

/* Simulated SM8650 TLMM + GCC + QUPv3 Wrapper 2 + GENI HS-UART SE14 + WCN7850 peer. */
struct mock_hw {
    /* GPIO cfg/io/intr_cfg for 7 pins: 16, 17, 18, 24, 25, 26, 27 */
    uint32_t gpio_cfg[7], gpio_io[7], gpio_intr[7];
    /* GCC registers */
    uint32_t gcc_m_ahb, gcc_s_ahb, gcc_se6, gcc_vote2;
    uint32_t gcc_cmd_rcgr, gcc_cfg_rcgr, gcc_rcg_m, gcc_rcg_n, gcc_rcg_d;
    uint32_t gcc_cmd_dfsr, gcc_gpll0_mode, gcc_gpll0_vote;
    uint32_t dfs_cfg[8], dfs_m[8], dfs_n[8];
    uint32_t ser_clk_hz;
    unsigned set_clk_calls, set_clk_fail;
    /* QUPv3 wrap + GENI SE14 registers */
    uint32_t qup_hw_ver;
    uint32_t fw_rev, if_disable, status;
    uint32_t cgc_ctrl, output_ctrl, dma_gen_cfg, clk_sel, gsi_event_en, se_irq_en;
    uint32_t ser_m_clk_cfg, ser_s_clk_cfg;
    uint32_t dma_mode_en, dma_tx_irq, dma_rx_irq, dma_debug;
    uint32_t hw_param0, hw_param1, ios;
    uint32_t tx_pack0, tx_pack1, rx_pack0, rx_pack1, byte_gran;
    uint32_t loopback, tx_trans_cfg, rx_trans_cfg;
    uint32_t tx_par_cfg, rx_par_cfg, tx_word_len, rx_word_len;
    uint32_t tx_stop_len, tx_trans_len, rx_stale_cnt, manual_rfr;
    uint32_t tx_wm, rx_wm, rx_rfr_wm;
    uint32_t m_irq_stat, m_irq_en, s_irq_stat, s_irq_en;

    /* Counters & fault injectors */
    unsigned total_writes, se_reads, ensure_se_calls, ensure_se_fail;
    unsigned gcc_writes, pinmux_writes, bt_en_writes, force_default_writes;
    unsigned allow_hw_writes;
    unsigned m_aborts, s_aborts;
    unsigned inject_tx_timeout, inject_tx_irq_err;
    unsigned inject_rcg_root_timeout, inject_rcg_update_timeout, inject_cbcr_timeout;
    unsigned inject_pinmux_stuck, inject_bt_en_stuck_low;
    uint64_t now_us;
    unsigned sleep_ms_total;

    /* Active GENI TX capture for current UART_START_TX command */
    uint8_t  tx_cur[512];
    size_t   tx_cur_len, tx_cur_expect;

    /* Wire TX history for assertions */
    uint8_t  wire_tx_log[4096];
    size_t   wire_tx_len;
    unsigned tlv_chunks_seen;
    uint8_t  tlv_reasm[2048];
    size_t   tlv_reasm_len;

    /* RX byte queue presented through GENI 32-bit RX FIFO + RX_LAST */
    uint8_t  rx_q[2048];
    size_t   rx_head, rx_tail;

    /* Simulated WCN7850 BT SoC behavior */
    unsigned peer_enabled;
    unsigned peer_cc_mode;
    unsigned peer_drop_ver;    /* drop this many initial EDL_PATCH_VER_REQ replies */
    unsigned peer_drop_resets; /* drop this many HCI_RESET replies */
    unsigned peer_inject_stage2_noise;
    unsigned peer_fail_tlv_chunk; /* 1-based chunk index to return cresp=1 */
    unsigned peer_tlv_skip_ack_until_final;
    uint32_t peer_product_id, peer_soc_id;
    uint16_t peer_rom_ver, peer_patch_ver, peer_bid;
    uint8_t  peer_bdaddr[6];
    char     peer_build[64];
};

static struct mock_hw hw;

static void rx_push(const uint8_t *data, size_t n)
{
    assert(hw.rx_tail + n <= sizeof(hw.rx_q));
    if (n) memcpy(hw.rx_q + hw.rx_tail, data, n);
    hw.rx_tail += n;
}

static void rx_push_byte(uint8_t b) { rx_push(&b, 1u); }

static void rx_compact_if_empty(void)
{
    if (hw.rx_head == hw.rx_tail) {
        hw.rx_head = 0u;
        hw.rx_tail = 0u;
    }
}

static void peer_emit_cc(uint16_t op, const uint8_t *ret, size_t ret_len)
{
    uint8_t pkt[260];
    assert(ret_len <= 252u);
    pkt[0] = (uint8_t)GBT_H4_EVT;
    pkt[1] = (uint8_t)GBT_HCI_EVT_CMD_COMPLETE;
    pkt[2] = (uint8_t)(3u + ret_len);
    pkt[3] = 0x01u;
    pkt[4] = (uint8_t)(op & 0xffu);
    pkt[5] = (uint8_t)((op >> 8) & 0xffu);
    if (ret_len) memcpy(pkt + 6u, ret, ret_len);
    rx_push(pkt, 6u + ret_len);
}

static void peer_emit_vse(const uint8_t *body, size_t len)
{
    uint8_t pkt[260];
    assert(len <= 255u);
    pkt[0] = (uint8_t)GBT_H4_EVT;
    pkt[1] = (uint8_t)GBT_HCI_EVT_VENDOR;
    pkt[2] = (uint8_t)len;
    if (len) memcpy(pkt + 3u, body, len);
    rx_push(pkt, 3u + len);
}

static void peer_handle_hci_cmd(const uint8_t *frame, size_t len)
{
    if (!hw.peer_enabled || len < 4u || frame[0] != (uint8_t)GBT_H4_CMD) return;
    uint16_t op = gbt_le16(frame + 1u);
    uint8_t plen = frame[3];
    assert(len == (size_t)4u + (size_t)plen);
    const uint8_t *p = frame + 4u;

    if (op == GBT_QCA_OP_EDL_PATCH && plen >= 1u) {
        uint8_t sub = p[0];
        if (sub == GBT_EDL_PATCH_VER_REQ) {
            if (hw.peer_drop_ver > 0u) {
                hw.peer_drop_ver--;
                rx_push_byte(0x00u); /* cold-boot stray byte */
                return;
            }
            uint8_t ver[12];
            ver[0] = (uint8_t)(hw.peer_product_id & 0xffu);
            ver[1] = (uint8_t)((hw.peer_product_id >> 8) & 0xffu);
            ver[2] = (uint8_t)((hw.peer_product_id >> 16) & 0xffu);
            ver[3] = (uint8_t)((hw.peer_product_id >> 24) & 0xffu);
            ver[4] = (uint8_t)(hw.peer_patch_ver & 0xffu);
            ver[5] = (uint8_t)((hw.peer_patch_ver >> 8) & 0xffu);
            ver[6] = (uint8_t)(hw.peer_rom_ver & 0xffu);
            ver[7] = (uint8_t)((hw.peer_rom_ver >> 8) & 0xffu);
            ver[8] = (uint8_t)(hw.peer_soc_id & 0xffu);
            ver[9] = (uint8_t)((hw.peer_soc_id >> 8) & 0xffu);
            ver[10] = (uint8_t)((hw.peer_soc_id >> 16) & 0xffu);
            ver[11] = (uint8_t)((hw.peer_soc_id >> 24) & 0xffu);
            if (hw.peer_cc_mode) {
                uint8_t ret[15];
                ret[0] = GBT_EDL_CMD_REQ_RES_EVT;
                ret[1] = GBT_EDL_PATCH_VER_REQ;
                ret[2] = 0x00u;
                memcpy(ret + 3u, ver, 12u);
                peer_emit_cc(op, ret, sizeof(ret));
            } else {
                uint8_t body[14];
                body[0] = GBT_EDL_CMD_REQ_RES_EVT;
                body[1] = GBT_EDL_APP_VER_RES_EVT;
                memcpy(body + 2u, ver, 12u);
                peer_emit_vse(body, sizeof(body));
            }
        } else if (sub == GBT_EDL_GET_BUILD_INFO_REQ) {
            size_t blen = strlen(hw.peer_build);
            uint8_t ret[96];
            ret[0] = GBT_EDL_CMD_REQ_RES_EVT;
            ret[1] = GBT_EDL_GET_BUILD_INFO_REQ;
            ret[2] = (uint8_t)blen;
            memcpy(ret + 3u, hw.peer_build, blen);
            peer_emit_cc(op, ret, 3u + blen);
        } else if (sub == GBT_EDL_GET_BID_REQ) {
            uint8_t ret[5];
            ret[0] = GBT_EDL_CMD_REQ_RES_EVT;
            ret[1] = GBT_EDL_GET_BID_REQ;
            ret[2] = 0x00u;
            ret[3] = (uint8_t)((hw.peer_bid >> 8) & 0xffu);
            ret[4] = (uint8_t)(hw.peer_bid & 0xffu);
            peer_emit_cc(op, ret, sizeof(ret));
        } else if (sub == GBT_EDL_PATCH_TLV_REQ && plen >= 2u) {
            uint8_t seg_len = p[1];
            assert(plen == (uint8_t)(2u + seg_len));
            assert(seg_len <= GBT_EDL_TLV_MAX_PAYLOAD);
            assert(plen <= GBT_EDL_TLV_MAX_CMD_PARAMS);
            hw.tlv_chunks_seen++;
            assert(hw.tlv_reasm_len + seg_len <= sizeof(hw.tlv_reasm));
            memcpy(hw.tlv_reasm + hw.tlv_reasm_len, p + 2u, seg_len);
            hw.tlv_reasm_len += seg_len;
            unsigned is_final_hint = (seg_len < GBT_EDL_TLV_MAX_PAYLOAD);
            if (!hw.peer_tlv_skip_ack_until_final || is_final_hint) {
                if (is_final_hint) hw.peer_tlv_skip_ack_until_final = 0u;
                uint8_t cresp = (hw.peer_fail_tlv_chunk == hw.tlv_chunks_seen) ? 0x01u : 0x00u;
                if (hw.peer_cc_mode) {
                    uint8_t ret[2] = { cresp, GBT_EDL_PATCH_TLV_REQ };
                    peer_emit_cc(op, ret, sizeof(ret));
                } else {
                    uint8_t body[3] = { GBT_EDL_CMD_REQ_RES_EVT, GBT_EDL_TLV_DNLD_RES_EVT, cresp };
                    peer_emit_vse(body, sizeof(body));
                }
            }
        }
    } else if (op == GBT_QCA_OP_SET_BAUDRATE && plen == 1u) {
        /* Optional WCN7850 baudrate response VSE + 1 transition glitch byte. */
        uint8_t body[1] = { GBT_EDL_SET_BAUDRATE_RSP_EVT };
        peer_emit_vse(body, sizeof(body));
        rx_push_byte(0x00u);
    } else if (op == GBT_QCA_OP_DISABLE_LOGGING) {
        uint8_t st = GBT_HCI_STATUS_OK;
        peer_emit_cc(op, &st, 1u);
    } else if (op == GBT_HCI_OP_RESET) {
        if (hw.peer_drop_resets > 0u) {
            hw.peer_drop_resets--;
            /* Emit stray line chatter on dropped first attempt. */
            rx_push_byte(0x55u);
            rx_push_byte((uint8_t)GBT_IBS_WAKE_IND);
            return;
        }
        if (hw.peer_inject_stage2_noise) {
            hw.peer_inject_stage2_noise = 0u;
            rx_push_byte(0x00u);
            rx_push_byte((uint8_t)GBT_IBS_WAKE_IND);
            rx_push_byte((uint8_t)GBT_IBS_WAKE_ACK);
            rx_push_byte(0xaau);
        }
        uint8_t st = GBT_HCI_STATUS_OK;
        peer_emit_cc(op, &st, 1u);
    } else if (op == GBT_HCI_OP_READ_BD_ADDR) {
        uint8_t ret[7];
        ret[0] = GBT_HCI_STATUS_OK;
        memcpy(ret + 1u, hw.peer_bdaddr, 6u);
        peer_emit_cc(op, ret, sizeof(ret));
    }
}

static void reset_hw(void)
{
    memset(&hw, 0, sizeof(hw));
    /* Default Ace 5 verified handoff state: WL_EN=0, BT_EN=1, SW_CTRL PDC75 present+enabled,
     * GPIO 24..27 muxed to qup2_se6_l0..l3 (mux=1). */
    hw.gpio_cfg[0] = (0u << 2) | (2u << 6) | GBT_TLMM_OE_BIT; /* WL_EN=0 */
    hw.gpio_io[0]  = 0u;
    hw.gpio_cfg[1] = (0u << 2) | (2u << 6) | GBT_TLMM_OE_BIT; /* BT_EN=1 */
    hw.gpio_io[1]  = GBT_TLMM_IO_OUT_BIT | GBT_TLMM_IO_IN_BIT;
    hw.gpio_cfg[2] = (0u << 2) | (2u << 6);                   /* SW_CTRL input=1 */
    hw.gpio_io[2]  = GBT_TLMM_IO_IN_BIT;
    hw.gpio_intr[2] = 0x700u | GBT_TLMM_INTR_PDC_PRESENT | GBT_TLMM_INTR_PDC_WAKE_EN;
    for (unsigned i = 3u; i < 7u; i++) {
        hw.gpio_cfg[i] = (GBT_GPIO_UART_MUX << GBT_TLMM_MUX_SHIFT) | (2u << 6);
        hw.gpio_io[i] = GBT_TLMM_IO_IN_BIT;
    }

    /* SM8650 GCC: HWCG-gated AHB clocks voted ON, SE6 clock ON @ 7.3728 MHz. */
    hw.gcc_m_ahb = GBT_GCC_CBCR_CLK_OFF | GBT_GCC_CBCR_HW_CTL;
    hw.gcc_s_ahb = GBT_GCC_CBCR_CLK_OFF | GBT_GCC_CBCR_HW_CTL;
    hw.gcc_se6   = 0x00000000u; /* CLK_OFF=0 */
    hw.gcc_vote2 = GBT_GCC_VOTE2_M_AHB_BIT | GBT_GCC_VOTE2_S_AHB_BIT | GBT_GCC_VOTE2_S6_BIT;
    /* 7,372,800 Hz = 300 MHz (GPLL0_OUT_EVEN src_sel=6) * 384 / 15625, dual-edge mode=2. */
    hw.gcc_cmd_rcgr = 0u;
    hw.gcc_cfg_rcgr = GBT_GCC_RCG_CFG_HW_CLK_CTRL | (2u << 12) | (6u << 8) | 1u;
    hw.gcc_rcg_m = 384u;
    hw.gcc_rcg_n = (~(15625u - 384u)) & 0xffffu;
    hw.gcc_rcg_d = (~15625u) & 0xffffu;
    hw.gcc_cmd_dfsr = 0u;
    hw.gcc_gpll0_mode = GBT_GCC_PLL_LOCK_DET | GBT_GCC_PLL_ACTIVE_FLAG | 1u;
    hw.gcc_gpll0_vote = GBT_GCC_GPLL0_VOTE_BIT;
    hw.ser_clk_hz = 7372800u;

    /* QUPv3 v3.2 (>= 2.5 => oversampling=16), UART FW rev 2.1, 16x32-bit FIFOs, CTS asserted. */
    hw.qup_hw_ver = 0x30020000u;
    hw.fw_rev = (GBT_GENI_PROTO_UART << GBT_GENI_PROTO_SHIFT) | 0x00020001u;
    hw.if_disable = 0u;
    hw.status = 0u;
    hw.hw_param0 = (32u << 24) | (16u << 16);
    hw.hw_param1 = (32u << 24) | (16u << 16);
    hw.ios = GBT_IOS_RX_DATA_IN; /* IO2_DATA_IN=0 => CTS asserted */
    hw.manual_rfr = 0u;

    /* Default simulated WCN7850 ("Kiwi"/Hamilton 2.0) responder. */
    hw.peer_enabled = 1u;
    hw.peer_cc_mode = 1u;
    hw.peer_product_id = 0x00000019u;
    hw.peer_soc_id = 0x40170200u;
    hw.peer_rom_ver = 0x0200u;
    hw.peer_patch_ver = 0x0000u;
    hw.peer_bid = 0x000cu;
    hw.peer_bdaddr[0] = 0x66u; hw.peer_bdaddr[1] = 0x55u; hw.peer_bdaddr[2] = 0x44u;
    hw.peer_bdaddr[3] = 0x33u; hw.peer_bdaddr[4] = 0x22u; hw.peer_bdaddr[5] = 0x11u;
    strcpy(hw.peer_build, "BTFW.HMT.2.0.0-00142-QCAHMT-1");
}

static uint32_t mock_read(void *ctx, unsigned space, unsigned off)
{
    assert(ctx == &hw);
    if (space >= GBT_SPACE_GPIO_WL_EN && space <= GBT_SPACE_GPIO_RX) {
        unsigned idx = space - GBT_SPACE_GPIO_WL_EN;
        if (off == GBT_TLMM_CFG_OFF) return hw.gpio_cfg[idx];
        if (off == GBT_TLMM_IO_OFF) return hw.gpio_io[idx];
        if (off == GBT_TLMM_INTR_CFG_OFF) return hw.gpio_intr[idx];
        assert(0 && "unexpected TLMM offset");
    }
    if (space == GBT_SPACE_GCC) {
        if (off >= GBT_GCC_WRAP2_S6_PERF_DFSR(0u) && off < GBT_GCC_WRAP2_S6_PERF_DFSR(8u))
            return hw.dfs_cfg[(off - GBT_GCC_WRAP2_S6_PERF_DFSR(0u)) / 4u];
        if (off >= GBT_GCC_WRAP2_S6_PERF_M_DFSR(0u) && off < GBT_GCC_WRAP2_S6_PERF_M_DFSR(8u))
            return hw.dfs_m[(off - GBT_GCC_WRAP2_S6_PERF_M_DFSR(0u)) / 4u];
        if (off >= GBT_GCC_WRAP2_S6_PERF_N_DFSR(0u) && off < GBT_GCC_WRAP2_S6_PERF_N_DFSR(8u))
            return hw.dfs_n[(off - GBT_GCC_WRAP2_S6_PERF_N_DFSR(0u)) / 4u];
        switch (off) {
        case GBT_GCC_GPLL0_MODE:        return hw.gcc_gpll0_mode;
        case GBT_GCC_APCS_GPLL_VOTE:    return hw.gcc_gpll0_vote;
        case GBT_GCC_WRAP2_M_AHB_CBCR:  return hw.gcc_m_ahb;
        case GBT_GCC_WRAP2_S_AHB_CBCR:  return hw.gcc_s_ahb;
        case GBT_GCC_WRAP2_S6_CBCR:     return hw.gcc_se6;
        case GBT_GCC_APCS_VOTE2:        return hw.gcc_vote2;
        case GBT_GCC_WRAP2_S6_CMD_RCGR: return hw.gcc_cmd_rcgr;
        case GBT_GCC_WRAP2_S6_CFG_RCGR: return hw.gcc_cfg_rcgr;
        case GBT_GCC_WRAP2_S6_M:        return hw.gcc_rcg_m;
        case GBT_GCC_WRAP2_S6_N:        return hw.gcc_rcg_n;
        case GBT_GCC_WRAP2_S6_D:        return hw.gcc_rcg_d;
        case GBT_GCC_WRAP2_S6_CMD_DFSR: return hw.gcc_cmd_dfsr;
        default: assert(0 && "unexpected GCC offset");
        }
    }
    if (space == GBT_SPACE_QUP_WRAP) {
        hw.se_reads++;
        assert(off == GBT_QUPV3_HW_VER_REG);
        return hw.qup_hw_ver;
    }
    assert(space == GBT_SPACE_UART_SE);
    hw.se_reads++;
    switch (off) {
    case GBT_GENI_OUTPUT_CTRL:     return hw.output_ctrl;
    case GBT_GENI_CGC_CTRL:        return hw.cgc_ctrl;
    case GBT_GENI_STATUS:          return hw.status;
    case GBT_GENI_SER_M_CLK_CFG:   return hw.ser_m_clk_cfg;
    case GBT_GENI_SER_S_CLK_CFG:   return hw.ser_s_clk_cfg;
    case GBT_GENI_IF_DISABLE_RO:   return hw.if_disable;
    case GBT_GENI_FW_REVISION_RO:  return hw.fw_rev;
    case GBT_GENI_CLK_SEL:         return hw.clk_sel;
    case GBT_GENI_DMA_MODE_EN:     return hw.dma_mode_en;
    case GBT_SE_DMA_TX_IRQ_STAT:   return hw.dma_tx_irq;
    case GBT_SE_DMA_RX_IRQ_STAT:   return hw.dma_rx_irq;
    case GBT_SE_GSI_EVENT_EN:      return hw.gsi_event_en;
    case GBT_SE_IRQ_EN:            return hw.se_irq_en;
    case GBT_SE_DMA_GENERAL_CFG:   return hw.dma_gen_cfg;
    case GBT_SE_DMA_DEBUG_REG0:    return hw.dma_debug;
    case GBT_SE_HW_PARAM_0:        return hw.hw_param0;
    case GBT_SE_HW_PARAM_1:        return hw.hw_param1;
    case GBT_GENI_IOS:             return hw.ios;
    case GBT_UART_TX_TRANS_CFG:    return hw.tx_trans_cfg;
    case GBT_UART_RX_TRANS_CFG:    return hw.rx_trans_cfg;
    case GBT_UART_MANUAL_RFR:      return hw.manual_rfr;
    case GBT_UART_TX_WORD_LEN:     return hw.tx_word_len;
    case GBT_UART_RX_WORD_LEN:     return hw.rx_word_len;
    case GBT_UART_RX_STALE_CNT:    return hw.rx_stale_cnt;
    case GBT_GENI_M_IRQ_STATUS:    return hw.m_irq_stat;
    case GBT_GENI_S_IRQ_STATUS:    return hw.s_irq_stat;
    case GBT_GENI_TX_FIFO_STATUS:  return 0u; /* FIFO ready to accept words */
    case GBT_GENI_RX_FIFO_STATUS: {
        size_t avail = hw.rx_tail - hw.rx_head;
        if (avail == 0u) return 0u;
        unsigned words = (unsigned)((avail + 3u) / 4u);
        unsigned rem = (unsigned)(avail % 4u);
        uint32_t st = words & GBT_RX_FIFO_WC_MASK;
        st |= GBT_RX_LAST_BIT;
        st |= (rem & GBT_RX_LAST_VALID_MASK) << GBT_RX_LAST_VALID_SHIFT;
        return st;
    }
    case GBT_GENI_RX_FIFO: {
        size_t avail = hw.rx_tail - hw.rx_head;
        assert(avail > 0u);
        size_t take = avail < 4u ? avail : 4u;
        uint32_t word = 0u;
        for (size_t i = 0u; i < take; i++)
            word |= ((uint32_t)hw.rx_q[hw.rx_head++]) << (i * 8u);
        rx_compact_if_empty();
        return word;
    }
    default:
        assert(0 && "unexpected UART SE read offset");
        return 0xffffffffu;
    }
}

static void mock_write(void *ctx, unsigned space, unsigned off, uint32_t val)
{
    assert(ctx == &hw);
    /* WL_EN (GPIO 16), SW_CTRL (GPIO 18), and QUP wrapper are NEVER writable! */
    assert(space != GBT_SPACE_GPIO_WL_EN && space != GBT_SPACE_GPIO_SW_CTRL &&
           space != GBT_SPACE_QUP_WRAP);
    hw.total_writes++;

    if (space == GBT_SPACE_GCC) {
        assert(hw.allow_hw_writes);
        hw.gcc_writes++;
        switch (off) {
        case GBT_GCC_APCS_VOTE2:
            hw.gcc_vote2 = val;
            if (val & GBT_GCC_VOTE2_S6_BIT) {
                if (!hw.inject_cbcr_timeout) hw.gcc_se6 = 0x00004000u;
            } else {
                hw.gcc_se6 = GBT_GCC_CBCR_CLK_OFF | 0x00004000u;
            }
            return;
        case GBT_GCC_WRAP2_S6_CMD_RCGR: {
            uint32_t next = val & (GBT_GCC_RCG_CMD_ROOT_EN | GBT_GCC_RCG_CMD_UPDATE);
            if (val & GBT_GCC_RCG_CMD_ROOT_EN) {
                if (hw.inject_rcg_root_timeout) next |= GBT_GCC_RCG_CMD_ROOT_OFF;
            } else if (!(hw.gcc_vote2 & GBT_GCC_VOTE2_S6_BIT)) {
                next |= GBT_GCC_RCG_CMD_ROOT_OFF;
            }
            if ((val & GBT_GCC_RCG_CMD_UPDATE) && !hw.inject_rcg_update_timeout) {
                next &= ~GBT_GCC_RCG_CMD_UPDATE;
                hw.ser_clk_hz = gbt_gcc_decode_rcg_hz(hw.gcc_cfg_rcgr, hw.gcc_rcg_m, hw.gcc_rcg_n);
            }
            hw.gcc_cmd_rcgr = next;
            return;
        }
        case GBT_GCC_WRAP2_S6_CFG_RCGR: hw.gcc_cfg_rcgr = val; return;
        case GBT_GCC_WRAP2_S6_M:        hw.gcc_rcg_m = val & 0xffffu; return;
        case GBT_GCC_WRAP2_S6_N:        hw.gcc_rcg_n = val & 0xffffu; return;
        case GBT_GCC_WRAP2_S6_D:        hw.gcc_rcg_d = val & 0xffffu; return;
        default: assert(0 && "unexpected GCC write offset");
        }
    }

    if (space >= GBT_SPACE_GPIO_CTS && space <= GBT_SPACE_GPIO_RX) {
        assert(hw.allow_hw_writes && off == GBT_TLMM_CFG_OFF);
        hw.pinmux_writes++;
        if (!hw.inject_pinmux_stuck)
            hw.gpio_cfg[space - GBT_SPACE_GPIO_WL_EN] = val;
        return;
    }

    if (space == GBT_SPACE_GPIO_BT_EN) {
        assert(hw.allow_hw_writes && (off == GBT_TLMM_CFG_OFF || off == GBT_TLMM_IO_OFF));
        hw.bt_en_writes++;
        if (off == GBT_TLMM_CFG_OFF) {
            hw.gpio_cfg[1] = val;
        } else if (!hw.inject_bt_en_stuck_low) {
            hw.gpio_io[1] = val;
        }
        if ((hw.gpio_cfg[1] & GBT_TLMM_OE_BIT) && (hw.gpio_io[1] & GBT_TLMM_IO_OUT_BIT) &&
            !hw.inject_bt_en_stuck_low) {
            hw.gpio_io[1] |= GBT_TLMM_IO_IN_BIT;
        } else {
            hw.gpio_io[1] &= ~GBT_TLMM_IO_IN_BIT;
        }
        return;
    }

    assert(space == GBT_SPACE_UART_SE);
    switch (off) {
    case GBT_GENI_FORCE_DEFAULT:    hw.force_default_writes++; break;
    case GBT_GENI_OUTPUT_CTRL:      hw.output_ctrl = val; break;
    case GBT_GENI_CGC_CTRL:         hw.cgc_ctrl = val; break;
    case GBT_GENI_CLK_SEL:          hw.clk_sel = val; break;
    case GBT_SE_DMA_TX_IRQ_CLR:     hw.dma_tx_irq &= ~val; break;
    case GBT_SE_DMA_RX_IRQ_CLR:     hw.dma_rx_irq &= ~val; break;
    case GBT_SE_GSI_EVENT_EN:       hw.gsi_event_en = val; break;
    case GBT_SE_IRQ_EN:             hw.se_irq_en = val; break;
    case GBT_SE_DMA_GENERAL_CFG:    hw.dma_gen_cfg = val; break;
    case GBT_GENI_SER_M_CLK_CFG:    hw.ser_m_clk_cfg = val; break;
    case GBT_GENI_SER_S_CLK_CFG:    hw.ser_s_clk_cfg = val; break;
    case GBT_GENI_DMA_MODE_EN:      hw.dma_mode_en = val; break;
    case GBT_GENI_TX_PACKING_CFG0:  hw.tx_pack0 = val; break;
    case GBT_GENI_TX_PACKING_CFG1:  hw.tx_pack1 = val; break;
    case GBT_GENI_RX_PACKING_CFG0:  hw.rx_pack0 = val; break;
    case GBT_GENI_RX_PACKING_CFG1:  hw.rx_pack1 = val; break;
    case GBT_GENI_BYTE_GRAN:        hw.byte_gran = val; break;
    case GBT_UART_LOOPBACK_CFG:     hw.loopback = val; break;
    case GBT_UART_TX_TRANS_CFG:     hw.tx_trans_cfg = val; break;
    case GBT_UART_RX_TRANS_CFG:     hw.rx_trans_cfg = val; break;
    case GBT_UART_TX_PARITY_CFG:    hw.tx_par_cfg = val; break;
    case GBT_UART_RX_PARITY_CFG:    hw.rx_par_cfg = val; break;
    case GBT_UART_TX_WORD_LEN:      hw.tx_word_len = val; break;
    case GBT_UART_RX_WORD_LEN:      hw.rx_word_len = val; break;
    case GBT_UART_TX_STOP_BIT_LEN:  hw.tx_stop_len = val; break;
    case GBT_UART_TX_TRANS_LEN:     hw.tx_trans_len = val; break;
    case GBT_UART_RX_STALE_CNT:     hw.rx_stale_cnt = val; break;
    case GBT_UART_MANUAL_RFR:       hw.manual_rfr = val; break;
    case GBT_GENI_TX_WATERMARK:     hw.tx_wm = val; break;
    case GBT_GENI_RX_WATERMARK:     hw.rx_wm = val; break;
    case GBT_GENI_RX_RFR_WATERMARK: hw.rx_rfr_wm = val; break;
    case GBT_GENI_M_IRQ_EN:         hw.m_irq_en = val; break;
    case GBT_GENI_S_IRQ_EN:         hw.s_irq_en = val; break;
    case GBT_GENI_M_IRQ_CLEAR:      hw.m_irq_stat &= ~val; break;
    case GBT_GENI_S_IRQ_CLEAR:      hw.s_irq_stat &= ~val; break;
    case GBT_GENI_M_CMD0:
        assert(val == GBT_UART_START_TX_CMD);
        hw.status |= GBT_GENI_M_CMD_ACTIVE;
        hw.tx_cur_len = 0u;
        hw.tx_cur_expect = hw.tx_trans_len;
        if (hw.inject_tx_irq_err) hw.m_irq_stat |= GBT_M_ILLEGAL_CMD_EN;
        break;
    case GBT_GENI_M_CMD_CTRL:
        if (val & GBT_CMD_ABORT_BIT) {
            hw.m_aborts++;
            hw.status &= ~GBT_GENI_M_CMD_ACTIVE;
            hw.m_irq_stat |= GBT_M_CMD_ABORT_EN;
        }
        break;
    case GBT_GENI_S_CMD0:
        assert(val == GBT_UART_START_READ_CMD);
        hw.status |= GBT_GENI_S_CMD_ACTIVE;
        break;
    case GBT_GENI_S_CMD_CTRL:
        if (val & GBT_CMD_ABORT_BIT) {
            hw.s_aborts++;
            hw.status &= ~GBT_GENI_S_CMD_ACTIVE;
            hw.s_irq_stat |= GBT_S_CMD_ABORT_EN;
        }
        break;
    case GBT_GENI_TX_FIFO: {
        for (unsigned b = 0u; b < 4u && hw.tx_cur_len < hw.tx_cur_expect; b++) {
            uint8_t byte = (uint8_t)((val >> (b * 8u)) & 0xffu);
            if (hw.tx_cur_len < sizeof(hw.tx_cur)) hw.tx_cur[hw.tx_cur_len] = byte;
            if (hw.wire_tx_len < sizeof(hw.wire_tx_log)) hw.wire_tx_log[hw.wire_tx_len++] = byte;
            hw.tx_cur_len++;
        }
        if (hw.tx_cur_len == hw.tx_cur_expect && !hw.inject_tx_timeout) {
            hw.status &= ~GBT_GENI_M_CMD_ACTIVE;
            hw.m_irq_stat |= GBT_M_CMD_DONE_EN;
            peer_handle_hci_cmd(hw.tx_cur, hw.tx_cur_len);
        }
        break;
    }
    default:
        assert(0 && "unexpected UART SE write offset");
    }
}

static int mock_ensure_se(void *ctx)
{
    assert(ctx == &hw);
    hw.ensure_se_calls++;
    return !hw.ensure_se_fail;
}

static int mock_set_ser_clk(void *ctx, uint32_t hz)
{
    assert(ctx == &hw);
    hw.set_clk_calls++;
    if (hw.set_clk_fail) return -1;
    hw.ser_clk_hz = hz;
    return 0;
}

static uint32_t mock_get_ser_clk(void *ctx)
{
    assert(ctx == &hw);
    return hw.ser_clk_hz;
}

static uint64_t mock_now_us(void *ctx)
{
    assert(ctx == &hw);
    return hw.now_us;
}

static void mock_delay_us(void *ctx, unsigned us)
{
    assert(ctx == &hw);
    hw.now_us += (uint64_t)us;
}

static void mock_sleep_ms(void *ctx, unsigned ms)
{
    assert(ctx == &hw);
    hw.sleep_ms_total += ms;
    hw.now_us += (uint64_t)ms * 1000u;
}

static const struct gbt_uart_io uart_io = {
    &hw, mock_read, mock_write, mock_ensure_se,
    mock_set_ser_clk, mock_get_ser_clk, mock_now_us, mock_delay_us
};

static struct gbt_uart_state g_uart;

static int hci_tx_cb(void *ctx, const uint8_t *buf, size_t len, unsigned timeout_us)
{
    (void)ctx;
    int e = gbt_uart_tx(&uart_io, &g_uart, buf, len, timeout_us);
    return e == GBT_UART_OK ? GBT_HCI_OK : (e == GBT_UART_TIMEOUT ? GBT_HCI_TIMEOUT : GBT_HCI_IO);
}

static int hci_rx_cb(void *ctx, uint8_t *buf, size_t len, unsigned timeout_us)
{
    (void)ctx;
    int e = gbt_uart_rx_exact(&uart_io, &g_uart, buf, len, timeout_us);
    return e == GBT_UART_OK ? GBT_HCI_OK : (e == GBT_UART_TIMEOUT ? GBT_HCI_TIMEOUT : GBT_HCI_IO);
}

static int hci_drain_cb(void *ctx, size_t max_bytes, unsigned quiet_us, size_t *out_drained)
{
    (void)ctx;
    int e = gbt_uart_drain_rx(&uart_io, &g_uart, max_bytes, quiet_us, out_drained);
    return e == GBT_UART_OK ? GBT_HCI_OK : GBT_HCI_IO;
}

static int hci_baud_cb(void *ctx, uint32_t baud)
{
    (void)ctx;
    return gbt_uart_set_baud(&uart_io, &g_uart, baud) == GBT_UART_OK ? 0 : -1;
}

static const struct gbt_hci_io hci_io = {
    &hw, hci_tx_cb, hci_rx_cb, hci_drain_cb, hci_baud_cb, mock_sleep_ms
};

/* --- Suite 1: Strict read-only probe, zero-write proof & GCC clock gates --- */
static void test_ro_probe_zero_writes_and_clock_gates(void)
{
    reset_hw();
    struct gbt_uart_io ro = uart_io;
    ro.write = NULL;
    struct gbt_uart_state s;

    /* Normal active Ace 5 handoff (HWCG-gated AHB + active SE6). */
    assert(gbt_uart_probe_ro(&ro, &s) == GBT_UART_OK);
    assert(hw.total_writes == 0u);
    assert(s.clocks_on == 1u && s.m_ahb_on == 1u && s.s_ahb_on == 1u && s.se6_on == 1u);
    assert(s.inferred_ser_clk_hz == 7372800u);
    assert(s.se_probed == 1u && s.proto == GBT_GENI_PROTO_UART);
    assert(s.oversampling == 16u);
    assert(s.tx_fifo_depth == 16u && s.rx_fifo_depth == 16u);
    assert(s.uart_pins_muxed == 1u && s.cts_asserted == 1u);
    assert(s.sw_ctrl_pdc_present == 1u && s.sw_ctrl_pdc_wake_en == 1u);
    assert(s.bt_en.out_level == 1u && s.wl_en.out_level == 0u);
    assert(s.hw_ready_for_fifo == 1u);

    /* RCG2 decode verification for BI_TCXO (19.2M), 51.2M, and 100M. */
    assert(gbt_gcc_decode_rcg_hz((0u << 8) | 1u, 0u, 0u) == 19200000u);
    assert(gbt_gcc_decode_rcg_hz((2u << 12) | (6u << 8) | 1u, 64u, (~(375u - 64u)) & 0xffffu) == 51200000u);
    assert(gbt_gcc_decode_rcg_hz((1u << 8) | 11u, 0u, 0u) == 100000000u);

    /* Gate 1: SE6 halted -> MUST NOT read QUP wrapper or SE14! */
    reset_hw();
    hw.gcc_se6 = GBT_GCC_CBCR_CLK_OFF;
    assert(gbt_uart_probe_ro(&ro, &s) == GBT_UART_CLOCK_OFF);
    assert(hw.se_reads == 0u && hw.ensure_se_calls == 0u && hw.total_writes == 0u);
    assert(s.se_probed == 0u && s.clocks_on == 0u);

    /* Gate 2: m_ahb halted without vote bit -> MUST NOT read SE14! */
    reset_hw();
    hw.gcc_vote2 &= ~GBT_GCC_VOTE2_M_AHB_BIT;
    assert(gbt_uart_probe_ro(&ro, &s) == GBT_UART_CLOCK_OFF);
    assert(hw.se_reads == 0u && hw.total_writes == 0u);

    /* Gate 3: s_ahb halted without HWCG -> MUST NOT read SE14! */
    reset_hw();
    hw.gcc_s_ahb = GBT_GCC_CBCR_CLK_OFF;
    assert(gbt_uart_probe_ro(&ro, &s) == GBT_UART_CLOCK_OFF);
    assert(hw.se_reads == 0u && hw.total_writes == 0u);

    /* Legacy QUP < 2.5 => oversampling = 32. */
    reset_hw();
    hw.qup_hw_ver = 0x20040000u;
    assert(gbt_uart_probe_ro(&ro, &s) == GBT_UART_OK);
    assert(s.oversampling == 32u);

    /* Wrong protocol (SPI=1), FIFO disabled, DMA active, or unmuxed pins => not ready. */
    reset_hw();
    hw.fw_rev = (1u << GBT_GENI_PROTO_SHIFT) | 1u;
    assert(gbt_uart_probe_ro(&ro, &s) == GBT_UART_OK && s.hw_ready_for_fifo == 0u);

    reset_hw();
    hw.if_disable = GBT_FIFO_IF_DISABLE;
    assert(gbt_uart_probe_ro(&ro, &s) == GBT_UART_OK && s.fifo_disabled == 1u && s.hw_ready_for_fifo == 0u);

    reset_hw();
    hw.dma_mode_en = GBT_GENI_DMA_EN_BIT;
    assert(gbt_uart_probe_ro(&ro, &s) == GBT_UART_OK && s.dma_active == 1u && s.hw_ready_for_fifo == 0u);

    reset_hw();
    hw.gpio_cfg[5] = 0u; /* TX pin mux=0 instead of 1 */
    assert(gbt_uart_probe_ro(&ro, &s) == GBT_UART_OK && s.uart_pins_muxed == 0u);
    assert(hw.total_writes == 0u);
}

/* --- Suite 2: Baud-rate clock divider table (115200 -> 3.2 Mbps) --- */
static void test_baud_table_and_div_math(void)
{
    for (unsigned i = 0u; i < gbt_baud_table_count(); i++) {
        const struct gbt_baud_entry *e = gbt_baud_table_at(i);
        assert(e != NULL);
        uint32_t div = 0u, actual = 0u, err_pm = 999u;
        assert(gbt_uart_calc_div(e->ser_clk_os16_hz, e->baud, 16u, &div, &actual, &err_pm) == GBT_UART_OK);
        assert(div == e->div_os16 && actual == e->baud && err_pm == 0u);
        assert(gbt_uart_calc_div(e->ser_clk_os32_hz, e->baud, 32u, &div, &actual, &err_pm) == GBT_UART_OK);
        assert(div == e->div_os32 && actual == e->baud && err_pm == 0u);
        assert(gbt_qca_baud_from_rate(e->baud) == e->qca_code);
    }

    /* Verify exact SM8650 3.2 Mbps and 115200 entries. */
    const struct gbt_baud_entry *b115 = gbt_baud_lookup(115200u);
    const struct gbt_baud_entry *b32m = gbt_baud_lookup(3200000u);
    assert(b115 && b115->ser_clk_os16_hz == 7372800u && b115->div_os16 == 4u && b115->qca_code == 0x00u);
    assert(b32m && b32m->ser_clk_os16_hz == 51200000u && b32m->div_os16 == 1u && b32m->qca_code == 0x11u);

    /* Reject bad inputs, huge dividers, and >3% framing skew (e.g. 19.2 MHz -> 115200 is 4.17%). */
    uint32_t div = 0u, actual = 0u, err_pm = 0u;
    assert(gbt_uart_calc_div(0u, 115200u, 16u, &div, &actual, &err_pm) == GBT_UART_ARGUMENT);
    assert(gbt_uart_calc_div(19200000u, 115200u, 8u, &div, &actual, &err_pm) == GBT_UART_ARGUMENT);
    assert(gbt_uart_calc_div(19200000u, 115200u, 16u, &div, &actual, &err_pm) == GBT_UART_BAUD);
    assert(err_pm > 30u);
    assert(gbt_uart_calc_div(128000000u, 300u, 16u, &div, &actual, &err_pm) == GBT_UART_BAUD);
}

/* --- Suite 3: UART FIFO init preflight, register programming, RFR/CTS & shutdown --- */
static void test_uart_init_preflight_and_register_setup(void)
{
    reset_hw();
    hw.gpio_cfg[6] = 0u; /* RX unmuxed -> init must refuse without writing SE */
    assert(gbt_uart_init_fifo(&uart_io, &g_uart, 115200u, 1u) == GBT_UART_PINMUX);
    assert(hw.total_writes == 0u);

    reset_hw();
    hw.manual_rfr = GBT_UART_MANUAL_RFR_EN | GBT_UART_RFR_NOT_READY;
    hw.tx_trans_cfg = GBT_UART_CTS_MASK;
    assert(gbt_uart_init_fifo(&uart_io, &g_uart, 115200u, 1u) == GBT_UART_OK);
    assert(g_uart.initialized == 1u && g_uart.active_baud == 115200u && g_uart.active_clk_div == 4u);
    assert(hw.tx_pack0 == GBT_UART_PACKING_CFG0 && hw.tx_pack1 == GBT_UART_PACKING_CFG1);
    assert(hw.rx_pack0 == GBT_UART_PACKING_CFG0 && hw.rx_pack1 == GBT_UART_PACKING_CFG1);
    assert(hw.byte_gran == GBT_UART_BYTE_GRAN_4X8);
    assert(hw.tx_word_len == 8u && hw.rx_word_len == 8u && hw.tx_stop_len == 0u);
    assert(hw.rx_stale_cnt == GBT_UART_STALE_DEFAULT);
    assert(hw.ser_m_clk_cfg == (GBT_SER_CLK_EN | (4u << GBT_SER_CLK_DIV_SHIFT)));
    assert(hw.ser_s_clk_cfg == hw.ser_m_clk_cfg);
    assert(hw.tx_trans_cfg == 0u); /* CTS flow control honored */
    assert(hw.manual_rfr == 0u);   /* auto-RFR released */
    assert(hw.status & GBT_GENI_S_CMD_ACTIVE);

    /* Manual RFR hold-off and CTS toggle. */
    assert(gbt_uart_set_manual_rfr(&uart_io, &g_uart, 1u) == GBT_UART_OK);
    assert(hw.manual_rfr == (GBT_UART_MANUAL_RFR_EN | GBT_UART_RFR_NOT_READY));
    assert(gbt_uart_set_manual_rfr(&uart_io, &g_uart, 0u) == GBT_UART_OK);
    assert(hw.manual_rfr == 0u);
    assert(gbt_uart_set_cts_flow(&uart_io, &g_uart, 0u) == GBT_UART_OK);
    assert((hw.tx_trans_cfg & GBT_UART_CTS_MASK) != 0u);
    assert(gbt_uart_set_cts_flow(&uart_io, &g_uart, 1u) == GBT_UART_OK);
    assert((hw.tx_trans_cfg & GBT_UART_CTS_MASK) == 0u);

    /* Shutdown aborts RX sequencer and restores saved registers. */
    assert(gbt_uart_shutdown(&uart_io, &g_uart) == GBT_UART_OK);
    assert(g_uart.initialized == 0u && hw.s_aborts == 1u);
    assert(hw.manual_rfr == (GBT_UART_MANUAL_RFR_EN | GBT_UART_RFR_NOT_READY));
    assert(hw.tx_trans_cfg == GBT_UART_CTS_MASK);
}

/* --- Suite 4: GENI TX packing, 1-byte RX partial-word stash, drain, timeout & abort --- */
static void test_uart_tx_rx_partial_word_stash_and_errors(void)
{
    reset_hw();
    hw.peer_enabled = 0u;
    assert(gbt_uart_init_fifo(&uart_io, &g_uart, 115200u, 1u) == GBT_UART_OK);

    /* TX lengths covering 1, 3, 4, 5, and 249 bytes. */
    const size_t lengths[] = { 1u, 3u, 4u, 5u, 249u };
    for (unsigned k = 0u; k < 5u; k++) {
        uint8_t msg[256];
        for (size_t i = 0u; i < lengths[k]; i++) msg[i] = (uint8_t)((i * 37u + k) & 0xffu);
        hw.wire_tx_len = 0u;
        assert(gbt_uart_tx(&uart_io, &g_uart, msg, lengths[k], 10000u) == GBT_UART_OK);
        assert(hw.wire_tx_len == lengths[k]);
        assert(memcmp(hw.wire_tx_log, msg, lengths[k]) == 0);
    }

    /* RX partial-word stash: push 11 bytes (2 full words + 3-byte partial last word),
     * read 1 byte at a time so every FIFO word must stash remaining 3 bytes safely! */
    const uint8_t pattern[11] = { 0x04, 0x0e, 0x08, 0x01, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77 };
    rx_push(pattern, sizeof(pattern));
    for (size_t i = 0u; i < sizeof(pattern); i++) {
        uint8_t b = 0u;
        assert(gbt_uart_rx_exact(&uart_io, &g_uart, &b, 1u, 1000u) == GBT_UART_OK);
        assert(b == pattern[i]);
    }
    assert(g_uart.rx_stash_len == 0u && hw.rx_head == hw.rx_tail);

    /* Test 1-byte and 2-byte trailing RX_LAST_BYTE_VALID cases too. */
    const uint8_t p5[5] = { 0xa1, 0xb2, 0xc3, 0xd4, 0xe5 };
    rx_push(p5, 5u);
    uint8_t out5[5] = {0};
    assert(gbt_uart_rx_exact(&uart_io, &g_uart, out5, 5u, 1000u) == GBT_UART_OK);
    assert(memcmp(out5, p5, 5u) == 0);

    /* Silent RX drain. */
    const uint8_t noise[7] = { 0xfd, 0x00, 0xff, 0x12, 0x34, 0x56, 0x78 };
    rx_push(noise, sizeof(noise));
    size_t drained = 0u;
    assert(gbt_uart_drain_rx(&uart_io, &g_uart, 64u, 300u, &drained) == GBT_UART_OK);
    assert(drained == sizeof(noise));

    /* TX timeout triggers M_CMD_ABORT. */
    hw.inject_tx_timeout = 1u;
    uint8_t one = 0x5au;
    assert(gbt_uart_tx(&uart_io, &g_uart, &one, 1u, 200u) == GBT_UART_TIMEOUT);
    assert(hw.m_aborts == 1u && !(hw.status & GBT_GENI_M_CMD_ACTIVE));

    /* TX illegal-cmd IRQ triggers M_CMD_ABORT and returns GBT_UART_IO. */
    hw.inject_tx_timeout = 0u;
    hw.inject_tx_irq_err = 1u;
    assert(gbt_uart_tx(&uart_io, &g_uart, &one, 1u, 200u) == GBT_UART_IO);
    assert(hw.m_aborts == 2u);
    assert(gbt_uart_shutdown(&uart_io, &g_uart) == GBT_UART_OK);
}

/* --- Suite 5: H4 framing & malformed packet rejection --- */
static void test_hci_h4_framing_and_bounds(void)
{
    uint8_t frame[GBT_H4_MAX_CMD_FRAME];
    size_t flen = 0u;
    assert(gbt_hci_build_cmd(GBT_HCI_OP_RESET, NULL, 0u, frame, sizeof(frame), &flen) == GBT_HCI_OK);
    assert(flen == 4u && frame[0] == 0x01u && frame[1] == 0x03u && frame[2] == 0x0cu && frame[3] == 0x00u);

    uint8_t payload[255];
    for (unsigned i = 0u; i < 255u; i++) payload[i] = (uint8_t)i;
    assert(gbt_hci_build_cmd(GBT_QCA_OP_EDL_PATCH, payload, 245u, frame, sizeof(frame), &flen) == GBT_HCI_OK);
    assert(flen == 249u && frame[3] == 245u && memcmp(frame + 4u, payload, 245u) == 0);
    assert(gbt_hci_build_cmd(GBT_QCA_OP_EDL_PATCH, payload, 255u, frame, 258u, &flen) == GBT_HCI_BUFFER);
    assert(gbt_hci_build_cmd(GBT_QCA_OP_EDL_PATCH, payload, 256u, frame, sizeof(frame), &flen) == GBT_HCI_ARGUMENT);

    struct gbt_hci_event ev;
    const uint8_t ok_evt[7] = { 0x04, 0x0e, 0x04, 0x01, 0x03, 0x0c, 0x00 };
    assert(gbt_hci_parse_evt(ok_evt, sizeof(ok_evt), &ev) == GBT_HCI_OK);
    assert(ev.evt_code == 0x0eu && ev.plen == 4u && ev.payload[3] == 0x00u);
    const uint8_t bad_type[4] = { 0x02, 0x0e, 0x01, 0x00 };
    assert(gbt_hci_parse_evt(bad_type, sizeof(bad_type), &ev) == GBT_HCI_PROTOCOL);
    assert(gbt_hci_parse_evt(ok_evt, 6u, &ev) == GBT_HCI_PROTOCOL);
    assert(gbt_hci_parse_evt(ok_evt, 2u, &ev) == GBT_HCI_ARGUMENT);
}

/* --- Suite 6: WCN7850 SoC version, firmware naming, BID & build info --- */
static void test_qca_soc_ver_bid_build_info_and_fw_names(void)
{
    reset_hw();
    assert(gbt_uart_init_fifo(&uart_io, &g_uart, 115200u, 1u) == GBT_UART_OK);

    struct gbt_qca_soc_ver ver;
    assert(gbt_qca_read_soc_version(&hci_io, 1u, &ver, 10000u) == GBT_HCI_OK);
    assert(ver.used_cc_mode == 1u);
    assert(ver.product_id == 0x00000019u && ver.soc_id == 0x40170200u);
    assert(ver.rom_ver == 0x0200u && ver.fw_rom_ver == 0x20u);

    char fw[GBT_FW_NAME_MAX], nvm[GBT_FW_NAME_MAX];
    gbt_qca_wcn7850_fw_names(ver.fw_rom_ver, 0x0000u, fw, nvm);
    assert(strcmp(fw, "hmtbtfw20.tlv") == 0 && strcmp(nvm, "hmtnv20.bin") == 0);
    gbt_qca_wcn7850_fw_names(ver.fw_rom_ver, 0x000cu, fw, nvm);
    assert(strcmp(nvm, "hmtnv20.b0c") == 0);
    gbt_qca_wcn7850_fw_names(ver.fw_rom_ver, 0x020cu, fw, nvm);
    assert(strcmp(nvm, "hmtnv20.b20c") == 0);

    /* Board ID & Build Info with control-character sanitization. */
    uint16_t bid = 0u;
    assert(gbt_qca_read_board_id(&hci_io, &bid, 10000u) == GBT_HCI_OK && bid == 0x000cu);
    hw.peer_build[4] = '\x07'; /* non-printable BEL must be sanitized to '?' */
    char label[GBT_BUILD_INFO_MAX];
    size_t lbl_len = 0u;
    assert(gbt_qca_get_build_info(&hci_io, label, sizeof(label), &lbl_len, 10000u) == GBT_HCI_OK);
    assert(lbl_len == strlen(hw.peer_build) && label[4] == '?');

    /* Legacy VSE-mode fallback works too. */
    hw.peer_cc_mode = 0u;
    assert(gbt_qca_read_soc_version(&hci_io, 0u, &ver, 10000u) == GBT_HCI_OK);
    assert(ver.used_cc_mode == 0u && ver.fw_rom_ver == 0x20u);

    /* Zero soc_id rejected as protocol error. */
    hw.peer_soc_id = 0u;
    assert(gbt_qca_read_soc_version(&hci_io, 0u, &ver, 10000u) == GBT_HCI_PROTOCOL);
    assert(gbt_uart_shutdown(&uart_io, &g_uart) == GBT_UART_OK);
}

static size_t build_sample_patch_tlv(uint8_t *buf, size_t total_len, uint8_t dl_mode)
{
    assert(total_len >= 28u);
    memset(buf, 0x5au, total_len);
    uint32_t body_len = (uint32_t)(total_len - 4u);
    uint32_t type_len = (body_len << 8) | GBT_TLV_TYPE_PATCH;
    buf[0] = (uint8_t)(type_len & 0xffu);
    buf[1] = (uint8_t)((type_len >> 8) & 0xffu);
    buf[2] = (uint8_t)((type_len >> 16) & 0xffu);
    buf[3] = (uint8_t)((type_len >> 24) & 0xffu);
    uint32_t tsz = (uint32_t)total_len;
    uint32_t dlen = (uint32_t)(total_len - 28u);
    buf[4] = (uint8_t)(tsz & 0xffu); buf[5] = (uint8_t)((tsz >> 8) & 0xffu);
    buf[6] = (uint8_t)((tsz >> 16) & 0xffu); buf[7] = (uint8_t)((tsz >> 24) & 0xffu);
    buf[8] = (uint8_t)(dlen & 0xffu); buf[9] = (uint8_t)((dlen >> 8) & 0xffu);
    buf[10] = (uint8_t)((dlen >> 16) & 0xffu); buf[11] = (uint8_t)((dlen >> 24) & 0xffu);
    buf[12] = 0x01u; /* format_version */
    buf[13] = 0x02u; /* signature */
    buf[14] = dl_mode;
    buf[15] = 0x00u;
    buf[16] = 0x19u; buf[17] = 0x00u; /* product_id */
    buf[18] = 0x00u; buf[19] = 0x02u; /* rom_build */
    buf[20] = 0x42u; buf[21] = 0x01u; /* patch_version */
    buf[22] = 0x00u; buf[23] = 0x00u;
    buf[24] = 0x00u; buf[25] = 0x10u; buf[26] = 0x00u; buf[27] = 0x00u; /* entry */
    return total_len;
}

static size_t build_sample_nvm_tlv(uint8_t *buf, unsigned wrapped, size_t pad_tag_len)
{
    size_t pos = 0u;
    /* Tags: BD_ADDR(2, len=6), HCI(17, len=4), DEEP_SLEEP(27, len=1), vendor(99, len=pad_tag_len). */
    size_t body_len = (12u + 6u) + (12u + 4u) + (12u + 1u) + (pad_tag_len ? (12u + pad_tag_len) : 0u);
    if (wrapped) {
        uint32_t wtl = ((uint32_t)(body_len + 4u) << 8) | GBT_TLV_TYPE_NVM_WRAP;
        buf[pos++] = (uint8_t)(wtl & 0xffu); buf[pos++] = (uint8_t)((wtl >> 8) & 0xffu);
        buf[pos++] = (uint8_t)((wtl >> 16) & 0xffu); buf[pos++] = (uint8_t)((wtl >> 24) & 0xffu);
    }
    uint32_t tl = ((uint32_t)body_len << 8) | GBT_TLV_TYPE_NVM;
    buf[pos++] = (uint8_t)(tl & 0xffu); buf[pos++] = (uint8_t)((tl >> 8) & 0xffu);
    buf[pos++] = (uint8_t)((tl >> 16) & 0xffu); buf[pos++] = (uint8_t)((tl >> 24) & 0xffu);

    /* Tag 2: BD_ADDR */
    memset(buf + pos, 0, 12u);
    buf[pos] = GBT_EDL_TAG_BD_ADDR; buf[pos + 2u] = 6u; pos += 12u;
    buf[pos++] = 0xaa; buf[pos++] = 0xbb; buf[pos++] = 0xcc;
    buf[pos++] = 0xdd; buf[pos++] = 0xee; buf[pos++] = 0xff;

    /* Tag 17: HCI transport params */
    memset(buf + pos, 0, 12u);
    buf[pos] = GBT_EDL_TAG_HCI; buf[pos + 2u] = 4u; pos += 12u;
    buf[pos++] = 0x02u; buf[pos++] = 0x00u; buf[pos++] = 0x00u; buf[pos++] = 0x00u;

    /* Tag 27: Deep Sleep */
    memset(buf + pos, 0, 12u);
    buf[pos] = GBT_EDL_TAG_DEEP_SLEEP; buf[pos + 2u] = 1u; pos += 12u;
    buf[pos++] = 0x00u;

    if (pad_tag_len) {
        memset(buf + pos, 0, 12u);
        buf[pos] = 99u;
        buf[pos + 2u] = (uint8_t)(pad_tag_len & 0xffu);
        buf[pos + 3u] = (uint8_t)((pad_tag_len >> 8) & 0xffu);
        pos += 12u;
        for (size_t i = 0u; i < pad_tag_len; i++) buf[pos++] = (uint8_t)(i & 0xffu);
    }
    return pos;
}

/* --- Suite 7: TLV rampatch & NVM parser + CVE-2026-64573 overflow/underflow checks --- */
static void test_qca_tlv_patch_and_nvm_bounds_security(void)
{
    /* Valid TLV rampatch. */
    uint8_t patch[64];
    build_sample_patch_tlv(patch, sizeof(patch), (uint8_t)GBT_QCA_SKIP_VSE_CC);
    struct gbt_qca_tlv_patch_info pi;
    assert(gbt_qca_parse_patch_tlv(patch, sizeof(patch), &pi) == GBT_HCI_OK);
    assert(pi.is_elf == 0u && pi.download_mode == GBT_QCA_SKIP_VSE_CC);
    assert(pi.total_size == sizeof(patch) && pi.patch_version == 0x0142u);

    /* Valid ELF rampatch. */
    const uint8_t elf[16] = { 0x7f, 'E', 'L', 'F', 1, 1, 1, 0 };
    assert(gbt_qca_parse_patch_tlv(elf, sizeof(elf), &pi) == GBT_HCI_OK);
    assert(pi.is_elf == 1u && pi.download_mode == GBT_QCA_SKIP_VSE_CC);

    /* Malformed rampatch: truncated, bad download_mode, total_size > len. */
    assert(gbt_qca_parse_patch_tlv(patch, 27u, &pi) == GBT_HCI_TLV_FORMAT);
    patch[14] = 9u;
    assert(gbt_qca_parse_patch_tlv(patch, sizeof(patch), &pi) == GBT_HCI_TLV_FORMAT);
    build_sample_patch_tlv(patch, sizeof(patch), 0u);
    patch[4] = 200u; /* total_size=200 > len=64 */
    assert(gbt_qca_parse_patch_tlv(patch, sizeof(patch), &pi) == GBT_HCI_TLV_FORMAT);

    /* Valid wrapped NVM + WCN7850 tag patching (baud written to data[1], NOT data[2]). */
    uint8_t nvm[128];
    size_t nvm_len = build_sample_nvm_tlv(nvm, 1u, 0u);
    struct gbt_qca_nvm_info ni;
    assert(gbt_qca_prepare_nvm_tlv(nvm, nvm_len, (uint8_t)GBT_QCA_BAUD_3200000, 1u, 1u, &ni) == GBT_HCI_OK);
    assert(ni.tag_count == 3u && ni.has_bdaddr == 1u && ni.bdaddr[0] == 0xaau && ni.bdaddr[5] == 0xffu);
    assert(ni.hci_tag_patched == 1u && ni.sleep_tag_patched == 1u);
    /* Verify WCN7850 HCI tag offsets: wrap(4) + hdr(4) + bd(18) + hci_hdr(12) = 38. */
    assert(nvm[38] == 0x82u && nvm[39] == (uint8_t)GBT_QCA_BAUD_3200000 && nvm[40] == 0x00u);
    assert(nvm[38 + 4 + 12] == 0x01u); /* deep sleep enabled */

    /* Legacy layout writes baud to data[2]. */
    nvm_len = build_sample_nvm_tlv(nvm, 0u, 0u);
    assert(gbt_qca_prepare_nvm_tlv(nvm, nvm_len, (uint8_t)GBT_QCA_BAUD_3200000, 0u, 1u, &ni) == GBT_HCI_OK);
    assert(nvm[34] == 0x82u && nvm[35] == 0x00u && nvm[36] == (uint8_t)GBT_QCA_BAUD_3200000);

    /* Adversarial CVE-2026-64573 regression: tiny body_len < 12, tag_len=0xffff, truncated tag. */
    uint8_t bad_underflow[8] = { GBT_TLV_TYPE_NVM, 0x04u, 0x00u, 0x00u, 0, 0, 0, 0 }; /* body_len=4 < 12 */
    assert(gbt_qca_validate_nvm_tlv(bad_underflow, sizeof(bad_underflow), &ni) == GBT_HCI_TLV_FORMAT);

    uint8_t bad_wrap[20];
    memset(bad_wrap, 0, sizeof(bad_wrap));
    bad_wrap[0] = GBT_TLV_TYPE_NVM; bad_wrap[1] = 16u; /* body_len = 16 */
    bad_wrap[4] = GBT_EDL_TAG_HCI; bad_wrap[6] = 0xffu; bad_wrap[7] = 0xffu; /* tag_len = 65535 */
    assert(gbt_qca_validate_nvm_tlv(bad_wrap, sizeof(bad_wrap), &ni) == GBT_HCI_TLV_FORMAT);

    uint8_t bad_bd_len[20];
    memset(bad_bd_len, 0, sizeof(bad_bd_len));
    bad_bd_len[0] = GBT_TLV_TYPE_NVM; bad_bd_len[1] = 16u;
    bad_bd_len[4] = GBT_EDL_TAG_BD_ADDR; bad_bd_len[6] = 4u; /* BD_ADDR must be 6 */
    assert(gbt_qca_validate_nvm_tlv(bad_bd_len, sizeof(bad_bd_len), &ni) == GBT_HCI_TLV_FORMAT);
}

/* --- Suite 8: QCA baudrate switch 115200 -> 3.2 Mbps --- */
static void test_qca_baud_switch_3200000(void)
{
    reset_hw();
    assert(gbt_uart_init_fifo(&uart_io, &g_uart, 115200u, 1u) == GBT_UART_OK);
    hw.wire_tx_len = 0u;
    size_t drained = 0u;
    assert(gbt_qca_set_baudrate(&hci_io, 3200000u, 10000u, &drained) == GBT_HCI_OK);
    /* Exact wire command: 01 48 FC 01 11 */
    const uint8_t expected[5] = { 0x01u, 0x48u, 0xfcu, 0x01u, 0x11u };
    assert(hw.wire_tx_len == 5u && memcmp(hw.wire_tx_log, expected, 5u) == 0);
    assert(g_uart.active_baud == 3200000u && g_uart.active_ser_clk_hz == 51200000u);
    assert(g_uart.active_clk_div == 1u);
    assert(hw.ser_m_clk_cfg == (GBT_SER_CLK_EN | (1u << GBT_SER_CLK_DIV_SHIFT)));
    assert(drained == 5u); /* 4B EDL_SET_BAUDRATE_RSP_EVT + 1 glitch byte */
    assert(hw.sleep_ms_total >= 10u);

    /* Unsupported baud rate rejected before TX. */
    hw.wire_tx_len = 0u;
    assert(gbt_qca_set_baudrate(&hci_io, 123456u, 10000u, NULL) == GBT_HCI_UNSUPPORTED);
    assert(hw.wire_tx_len == 0u);
    assert(gbt_uart_shutdown(&uart_io, &g_uart) == GBT_UART_OK);
}

/* --- Suite 9: Chunked 245-byte EDL_PATCH_TLV_REQ streaming & error abort --- */
static void test_qca_chunked_245b_tlv_download_modes(void)
{
    /* 600 B = 243 + 243 + 114 (3 chunks), SKIP_NONE (3 ACKs). */
    reset_hw();
    assert(gbt_uart_init_fifo(&uart_io, &g_uart, 115200u, 1u) == GBT_UART_OK);
    uint8_t img[600];
    build_sample_patch_tlv(img, sizeof(img), (uint8_t)GBT_QCA_SKIP_NONE);
    struct gbt_qca_dl_stats st;
    assert(gbt_qca_download_tlv(&hci_io, img, sizeof(img), GBT_QCA_SKIP_NONE, 1u, 10000u, &st) == GBT_HCI_OK);
    assert(st.chunks_sent == 3u && st.acks_verified == 3u && st.bytes_sent == sizeof(img));
    assert(hw.tlv_reasm_len == sizeof(img) && memcmp(hw.tlv_reasm, img, sizeof(img)) == 0);
    /* Verify exact first chunk header: [01 00 FC F5 1E F3 ...] (F5 = 245 param bytes, F3 = 243 payload). */
    assert(hw.wire_tx_log[0] == 0x01u && hw.wire_tx_log[1] == 0x00u && hw.wire_tx_log[2] == 0xfcu);
    assert(hw.wire_tx_log[3] == 245u && hw.wire_tx_log[4] == 0x1eu && hw.wire_tx_log[5] == 243u);

    /* SKIP_VSE_CC: intermediate chunks skip ACK, final chunk MUST still be ACKed! */
    reset_hw();
    hw.peer_tlv_skip_ack_until_final = 1u;
    assert(gbt_uart_init_fifo(&uart_io, &g_uart, 115200u, 1u) == GBT_UART_OK);
    assert(gbt_qca_download_tlv(&hci_io, img, sizeof(img), GBT_QCA_SKIP_VSE_CC, 1u, 10000u, &st) == GBT_HCI_OK);
    assert(st.chunks_sent == 3u && st.acks_verified == 1u && st.bytes_sent == sizeof(img));
    assert(hw.tlv_reasm_len == sizeof(img) && memcmp(hw.tlv_reasm, img, sizeof(img)) == 0);

    /* Exact boundary 243 B (1 chunk, 1 ACK) & 244 B (2 chunks: 243 + 1). */
    reset_hw();
    assert(gbt_uart_init_fifo(&uart_io, &g_uart, 115200u, 1u) == GBT_UART_OK);
    assert(gbt_qca_download_tlv(&hci_io, img, 243u, GBT_QCA_SKIP_VSE_CC, 1u, 10000u, &st) == GBT_HCI_OK);
    assert(st.chunks_sent == 1u && st.acks_verified == 1u);
    assert(gbt_qca_download_tlv(&hci_io, img, 244u, GBT_QCA_SKIP_NONE, 1u, 10000u, &st) == GBT_HCI_OK);
    assert(st.chunks_sent == 2u && st.acks_verified == 2u);

    /* Mid-stream error status cresp=1 aborts immediately at chunk 2. */
    reset_hw();
    hw.peer_fail_tlv_chunk = 2u;
    assert(gbt_uart_init_fifo(&uart_io, &g_uart, 115200u, 1u) == GBT_UART_OK);
    assert(gbt_qca_download_tlv(&hci_io, img, sizeof(img), GBT_QCA_SKIP_NONE, 1u, 10000u, &st) == GBT_HCI_STATUS);
    assert(hw.tlv_chunks_seen == 2u);
    assert(gbt_uart_shutdown(&uart_io, &g_uart) == GBT_UART_OK);
}

/* --- Suite 10: Stage-2 HCI resync & silent line drain --- */
static void test_qca_stage2_resync_and_silent_drain(void)
{
    reset_hw();
    assert(gbt_uart_init_fifo(&uart_io, &g_uart, 115200u, 1u) == GBT_UART_OK);

    /* Pre-load boot ROM chatter + IBS 0xFD, drop 1st HCI_RESET, inject pre-event noise on 2nd. */
    const uint8_t junk[4] = { 0xfd, 0x00, 0xfe, 0x99 };
    rx_push(junk, sizeof(junk));
    hw.peer_drop_resets = 1u;
    hw.peer_inject_stage2_noise = 1u;

    unsigned retries = 99u;
    size_t drained = 0u;
    assert(gbt_qca_stage2_resync(&hci_io, 3u, 1000u, &retries, &drained) == GBT_HCI_OK);
    assert(retries == 1u && drained >= sizeof(junk));

    /* If controller never answers, resync fails cleanly after max_attempts. */
    hw.peer_drop_resets = 10u;
    assert(gbt_qca_stage2_resync(&hci_io, 2u, 300u, &retries, &drained) == GBT_HCI_RESYNC);
    assert(retries == 2u);
    assert(gbt_uart_shutdown(&uart_io, &g_uart) == GBT_UART_OK);
}

/* --- Suite 11: Full End-to-End WCN7850 Bring-Up Through Mock GENI 0x00898000 MMIO --- */
static void test_end_to_end_wcn7850_geni_bringup(void)
{
    reset_hw();
    hw.peer_drop_resets = 1u;
    hw.peer_inject_stage2_noise = 1u;
    hw.peer_tlv_skip_ack_until_final = 1u;

    uint8_t rampatch[600];
    build_sample_patch_tlv(rampatch, sizeof(rampatch), (uint8_t)GBT_QCA_SKIP_VSE_CC);

    uint8_t nvm[320];
    size_t nvm_len = build_sample_nvm_tlv(nvm, 1u, 220u); /* >243 B => 2 NVM chunks! */
    struct gbt_qca_nvm_info pre_ni;
    assert(gbt_qca_prepare_nvm_tlv(nvm, nvm_len, (uint8_t)GBT_QCA_BAUD_3200000, 1u, 1u, &pre_ni) == GBT_HCI_OK);
    assert(pre_ni.hci_tag_patched == 1u && pre_ni.sleep_tag_patched == 1u);

    assert(gbt_uart_init_fifo(&uart_io, &g_uart, 115200u, 1u) == GBT_UART_OK);

    struct gbt_qca_bringup_cfg cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.oper_baud = 3200000u;
    cfg.cmd_timeout_us = 2000u;
    cfg.resync_attempts = 3u;
    cfg.disable_soc_log = 1u;
    cfg.query_board_id = 1u;
    cfg.read_bd_addr = 1u;
    cfg.wcn7850_cc_mode = 1u;
    cfg.rampatch = rampatch;
    cfg.rampatch_len = sizeof(rampatch);
    cfg.nvm = nvm;
    cfg.nvm_len = nvm_len;

    struct gbt_qca_state st;
    assert(gbt_qca_bringup(&hci_io, &cfg, &st) == GBT_HCI_OK);
    assert(st.ver.fw_rom_ver == 0x20u);
    assert(st.baud_switched == 1u && st.active_baud == 3200000u);
    assert(g_uart.active_baud == 3200000u && g_uart.active_clk_div == 1u);
    assert(st.patch_dl.chunks_sent == 3u && st.patch_dl.acks_verified == 1u && st.patch_dl.bytes_sent == sizeof(rampatch));
    assert(st.board_id_valid == 1u && st.board_id == 0x000cu);
    assert(strcmp(st.rampatch_name, "hmtbtfw20.tlv") == 0);
    assert(strcmp(st.nvm_name, "hmtnv20.b0c") == 0);
    assert(st.nvm_dl.chunks_sent == 2u && st.nvm_dl.bytes_sent == nvm_len);
    assert(st.stage2_synced == 1u && st.resync_retries == 1u);
    assert(st.has_build_info == 1u && strcmp(st.build_info, "BTFW.HMT.2.0.0-00142-QCAHMT-1") == 0);
    assert(st.has_bdaddr == 1u && memcmp(st.bdaddr, hw.peer_bdaddr, 6u) == 0);
    assert(gbt_uart_shutdown(&uart_io, &g_uart) == GBT_UART_OK);
    assert(g_uart.initialized == 0u);
}

/* Helpers connecting mock GCC RCG2 live switching for Wave 7A end-to-end suites. */
static struct gbt_hw_bringup_state g_hw_br;

static const struct gbt_uart_io hw_bringup_io = {
    &hw, mock_read, mock_write, mock_ensure_se,
    NULL, NULL, mock_now_us, mock_delay_us
};

static int live_set_ser_clk_cb(void *ctx, uint32_t hz)
{
    (void)ctx;
    if (!g_uart.gcc_dfs_enabled && g_hw_br.active_se_clk_hz == hz &&
        g_uart.inferred_ser_clk_hz == hz)
        return 0;
    return gbt_gcc_set_se6_rate(&hw_bringup_io, &g_uart, &g_hw_br, hz) == GBT_UART_OK ? 0 : -1;
}

static uint32_t live_get_ser_clk_cb(void *ctx)
{
    (void)ctx;
    return g_hw_br.active_se_clk_hz ? g_hw_br.active_se_clk_hz : g_uart.inferred_ser_clk_hz;
}

static const struct gbt_uart_io live_probe_io = {
    &hw, mock_read, mock_write, mock_ensure_se,
    live_set_ser_clk_cb, live_get_ser_clk_cb, mock_now_us, mock_delay_us
};

static int live_hci_tx_cb(void *ctx, const uint8_t *buf, size_t len, unsigned timeout_us)
{
    (void)ctx;
    int e = gbt_uart_tx(&live_probe_io, &g_uart, buf, len, timeout_us);
    return e == GBT_UART_OK ? GBT_HCI_OK : (e == GBT_UART_TIMEOUT ? GBT_HCI_TIMEOUT : GBT_HCI_IO);
}

static int live_hci_rx_cb(void *ctx, uint8_t *buf, size_t len, unsigned timeout_us)
{
    (void)ctx;
    int e = gbt_uart_rx_exact(&live_probe_io, &g_uart, buf, len, timeout_us);
    return e == GBT_UART_OK ? GBT_HCI_OK : (e == GBT_UART_TIMEOUT ? GBT_HCI_TIMEOUT : GBT_HCI_IO);
}

static int live_hci_drain_cb(void *ctx, size_t max_bytes, unsigned quiet_us, size_t *out_drained)
{
    (void)ctx;
    int e = gbt_uart_drain_rx(&live_probe_io, &g_uart, max_bytes, quiet_us, out_drained);
    return e == GBT_UART_OK ? GBT_HCI_OK : GBT_HCI_IO;
}

static int live_hci_baud_cb(void *ctx, uint32_t baud)
{
    (void)ctx;
    (void)gbt_uart_set_manual_rfr(&live_probe_io, &g_uart, 1u);
    int e = gbt_uart_set_baud(&live_probe_io, &g_uart, baud);
    (void)gbt_uart_set_manual_rfr(&live_probe_io, &g_uart, 0u);
    return e == GBT_UART_OK ? 0 : -1;
}

static const struct gbt_hci_io live_hci_io = {
    &hw, live_hci_tx_cb, live_hci_rx_cb, live_hci_drain_cb, live_hci_baud_cb, mock_sleep_ms
};

/* Load the exact Ace 5 live silicon snapshot from wave3-test1-wifi-battery-bt-audio-live.log. */
static void load_live_ace5_cold_snapshot(void)
{
    reset_hw();
    hw.allow_hw_writes = 1u;
    /* Live GPIO snapshot: wl_en16=0x3c3/1, bt_en17=0x1/0, sw_ctrl18=0x1/1, uart_mux=0/0/0/0. */
    hw.gpio_cfg[0] = 0x3c3u;
    hw.gpio_io[0]  = GBT_TLMM_IO_OUT_BIT | GBT_TLMM_IO_IN_BIT;
    hw.gpio_cfg[1] = 0x001u;
    hw.gpio_io[1]  = 0u;
    hw.gpio_cfg[2] = 0x001u;
    hw.gpio_io[2]  = GBT_TLMM_IO_IN_BIT;
    hw.gpio_cfg[3] = 0x000u; /* runtime.dts qupv3_se14_default_cts */
    hw.gpio_cfg[4] = 0x001u; /* runtime.dts qupv3_se14_default_rts */
    hw.gpio_cfg[5] = 0x003u; /* runtime.dts qupv3_se14_default_tx  */
    hw.gpio_cfg[6] = 0x001u; /* runtime.dts qupv3_se14_default_rx  */

    /* Live GCC snapshot: m_ahb=0x0(1), s_ahb=0x0(1), se6=0x80004000(0), vote2=0xf2401f,
     * cmd_rcgr=0x80000000, cfg_rcgr=0x00100000, m=0, n=0, d=0 -> 19.2 MHz BI_TCXO. */
    hw.gcc_m_ahb = 0x00000000u;
    hw.gcc_s_ahb = 0x00000000u;
    hw.gcc_se6   = 0x80004000u;
    hw.gcc_vote2 = 0x00f2401fu;
    hw.gcc_cmd_rcgr = 0x80000000u;
    hw.gcc_cfg_rcgr = 0x00100000u;
    hw.gcc_rcg_m = 0u;
    hw.gcc_rcg_n = 0u;
    hw.gcc_rcg_d = 0u;
    hw.gcc_cmd_dfsr = 0u;
    hw.gcc_gpll0_mode = GBT_GCC_PLL_LOCK_DET | GBT_GCC_PLL_ACTIVE_FLAG | 1u;
    hw.ser_clk_hz = 19200000u;
}

/* --- Suite 12: Wave 7A Live Ace 5 Cold-Boot Bring-Up (115200 -> 3.2 Mbps) & Full Restore --- */
static void test_wave7a_live_ace5_cold_bringup_and_restore(void)
{
    load_live_ace5_cold_snapshot();
    hw.peer_drop_ver = 1u; /* verify cold-boot Stage 1A 1-retry recovery */

    /* 1. Strictly read-only bt.status reproduces live silicon snapshot with 0 writes. */
    struct gbt_uart_io ro = live_probe_io;
    ro.write = NULL;
    assert(gbt_uart_probe_ro(&ro, &g_uart) == GBT_UART_CLOCK_OFF);
    assert(hw.total_writes == 0u && hw.se_reads == 0u);
    assert(g_uart.m_ahb_on == 1u && g_uart.s_ahb_on == 1u && g_uart.se6_on == 0u);
    assert(g_uart.gpll0_locked == 1u && g_uart.gcc_dfs_enabled == 0u);
    assert(g_uart.inferred_ser_clk_hz == 19200000u && g_uart.uart_pins_muxed == 0u);

    /* 2. Enable GCC wrap2_s6 @ 7,372,800 Hz (M=384, N=0xc476, D=0xc2f6, CFG=0x102601, vote2|=BIT10). */
    gbt_hw_bringup_zero(&g_hw_br);
    assert(gbt_hw_enable_gcc_se6(&hw_bringup_io, &g_uart, &g_hw_br, 7372800u) == GBT_UART_OK);
    assert(g_hw_br.gcc_configured == 1u && g_hw_br.gcc_voted_by_us == 1u && g_hw_br.gcc_rcg_modified == 1u);
    assert(hw.gcc_rcg_m == 384u && hw.gcc_rcg_n == 0xc476u && hw.gcc_rcg_d == 0xc2f6u);
    assert(hw.gcc_cfg_rcgr == 0x00102601u);
    assert(hw.gcc_vote2 == (0x00f2401fu | GBT_GCC_VOTE2_S6_BIT));
    assert(!(hw.gcc_se6 & GBT_GCC_CBCR_CLK_OFF));
    assert(!(hw.gcc_cmd_rcgr & GBT_GCC_RCG_CMD_ROOT_EN));

    /* 3. Enable TLMM GPIO 24..27 active HS-UART pinmux matching runtime.dts qupv3_se14_*. */
    assert(gbt_hw_enable_uart_pinmux(&hw_bringup_io, &g_hw_br) == GBT_UART_OK);
    assert(g_hw_br.pinmux_configured == 1u);
    assert(hw.gpio_cfg[3] == 0x004u); /* GPIO 24 CTS: mux=1, 2mA, bias-disable */
    assert(hw.gpio_cfg[4] == 0x005u); /* GPIO 25 RTS: mux=1, 2mA, bias-pull-down */
    assert(hw.gpio_cfg[5] == 0x007u); /* GPIO 26 TX:  mux=1, 2mA, bias-pull-up */
    assert(hw.gpio_cfg[6] == 0x004u); /* GPIO 27 RX:  mux=1, 2mA, bias-disable */

    /* 4. Re-probe SE14 read-only now that clocks & pinmux are live. */
    assert(gbt_uart_probe_ro(&ro, &g_uart) == GBT_UART_OK);
    assert(g_uart.clocks_on == 1u && g_uart.se_probed == 1u && g_uart.hw_ready_for_fifo == 1u);
    assert(g_uart.uart_pins_muxed == 1u && g_uart.inferred_ser_clk_hz == 7372800u);

    /* 5. Safe GPIO 17 (BT_EN) pulse verified via WL_EN=1 & SW_CTRL=1, waiting >= 150 ms. */
    hw.sleep_ms_total = 0u;
    assert(gbt_hw_bt_en_assert_safe(&hw_bringup_io, &g_uart, &g_hw_br, mock_sleep_ms, &hw, 1u) == GBT_UART_OK);
    assert(g_hw_br.bt_en_pulsed == 1u && g_hw_br.bt_en_was_high == 0u && g_hw_br.bt_en_refused_unpowered == 0u);
    assert(hw.gpio_cfg[1] == GBT_TLMM_BT_EN_HIGH_CFG);
    assert((hw.gpio_io[1] & GBT_TLMM_IO_OUT_BIT) != 0u);
    assert(hw.sleep_ms_total >= 150u);

    /* 6. Cold-start GENI FIFO init (verifying geni_se_io_init + 10 us pad settle). */
    assert(gbt_uart_init_fifo(&live_probe_io, &g_uart, 115200u, 1u) == GBT_UART_OK);
    assert((hw.cgc_ctrl & GBT_GENI_CGC_DEFAULT) == GBT_GENI_CGC_DEFAULT);
    assert((hw.dma_gen_cfg & GBT_SE_DMA_GEN_CFG_DEFAULT) == GBT_SE_DMA_GEN_CFG_DEFAULT);
    assert(hw.output_ctrl == GBT_GENI_OUTPUT_CTRL_DEFAULT);
    assert(hw.force_default_writes >= 1u && hw.gsi_event_en == 0u && hw.se_irq_en == 0u);
    assert(g_uart.active_baud == 115200u && g_uart.active_clk_div == 4u);

    /* 7. Full WCN7850 HCI/EDL probe including live GCC RCG2 switch to 3.2 Mbps (51.2 MHz). */
    struct gbt_qca_bringup_cfg cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.oper_baud = 3200000u;
    cfg.cmd_timeout_us = 2000u;
    cfg.resync_attempts = 2u;
    cfg.query_board_id = 1u;
    cfg.read_bd_addr = 1u;
    cfg.wcn7850_cc_mode = 1u;

    struct gbt_qca_state st;
    assert(gbt_qca_bringup(&live_hci_io, &cfg, &st) == GBT_HCI_OK);
    assert(st.ver.fw_rom_ver == 0x20u && st.baud_switched == 1u && st.active_baud == 3200000u);
    assert(hw.gcc_rcg_m == 64u && hw.gcc_rcg_n == 0xfec8u && hw.gcc_rcg_d == 0xfe88u);
    assert(g_uart.active_ser_clk_hz == 51200000u && g_uart.active_clk_div == 1u);
    assert(st.stage2_synced == 1u && st.has_build_info == 1u && st.has_bdaddr == 1u);

    /* 8. Unconditional shutdown + full bit-for-bit restoration of BT_EN, pinmux, vote2, and RCG2. */
    assert(gbt_uart_shutdown(&live_probe_io, &g_uart) == GBT_UART_OK);
    gbt_hw_restore_all(&hw_bringup_io, &g_hw_br, mock_sleep_ms, &hw);
    assert(hw.gpio_cfg[1] == 0x001u && hw.gpio_io[1] == 0u);
    assert(hw.gpio_cfg[3] == 0x000u && hw.gpio_cfg[4] == 0x001u &&
           hw.gpio_cfg[5] == 0x003u && hw.gpio_cfg[6] == 0x001u);
    assert(hw.gcc_vote2 == 0x00f2401fu);
    assert(hw.gcc_cfg_rcgr == 0x00100000u && hw.gcc_rcg_m == 0u &&
           hw.gcc_rcg_n == 0u && hw.gcc_rcg_d == 0u);
    assert(g_hw_br.gcc_configured == 0u && g_hw_br.pinmux_configured == 0u &&
           g_hw_br.bt_en_pulsed == 0u);
}

/* --- Suite 13: Wave 7A Safety Refusals, RCG2 M/N/D Math, Fault Rollback & DFS Mode --- */
static void test_wave7a_safety_refusals_faults_and_dfs(void)
{
    /* A. Round-trip verify all 13 OnePlus gcc-pineapple.c ftbl_gcc_qupv3_wrap2_s6_clk_src rates. */
    const uint32_t rates[13] = {
        7372800u, 14745600u, 19200000u, 29491200u, 32000000u, 48000000u,
        51200000u, 64000000u, 75000000u, 80000000u, 96000000u, 100000000u, 102400000u
    };
    for (unsigned i = 0u; i < 13u; i++) {
        uint32_t src = 0u, cfg_bits = 0u, rm = 0u, rn = 0u, rd = 0u;
        assert(gbt_gcc_rcg_config_for_hz(rates[i], &src, &cfg_bits, &rm, &rn, &rd) == GBT_UART_OK);
        assert((cfg_bits & GBT_GCC_RCG_CFG_HW_CLK_CTRL) != 0u);
        assert(gbt_gcc_decode_rcg_hz(cfg_bits, rm, rn) == rates[i]);
    }
    assert(gbt_gcc_rcg_config_for_hz(12345678u, NULL, NULL, NULL, NULL, NULL) == GBT_UART_BAUD);

    /* B. BT_EN safety refusal #1: WL_EN=0 -> MUST NOT write GPIO 17! */
    load_live_ace5_cold_snapshot();
    hw.gpio_cfg[0] = 0x001u; hw.gpio_io[0] = 0u; /* WL_EN=0 */
    assert(gbt_uart_probe_ro(&hw_bringup_io, &g_uart) == GBT_UART_CLOCK_OFF);
    gbt_hw_bringup_zero(&g_hw_br);
    assert(gbt_hw_bt_en_assert_safe(&hw_bringup_io, &g_uart, &g_hw_br, mock_sleep_ms, &hw, 1u) == GBT_UART_POWER_OFF);
    assert(g_hw_br.bt_en_refused_unpowered == 1u && hw.bt_en_writes == 0u);

    /* C. BT_EN safety refusal #2: WL_EN=1 but SW_CTRL=0 -> MUST NOT write GPIO 17! */
    load_live_ace5_cold_snapshot();
    hw.gpio_io[2] = 0u; /* SW_CTRL=0 */
    assert(gbt_uart_probe_ro(&hw_bringup_io, &g_uart) == GBT_UART_CLOCK_OFF);
    gbt_hw_bringup_zero(&g_hw_br);
    assert(gbt_hw_bt_en_assert_safe(&hw_bringup_io, &g_uart, &g_hw_br, mock_sleep_ms, &hw, 1u) == GBT_UART_POWER_OFF);
    assert(g_hw_br.bt_en_refused_unpowered == 1u && hw.bt_en_writes == 0u);

    /* D. BT_EN allow_toggle=0 refuses cleanly with 0 writes. */
    load_live_ace5_cold_snapshot();
    assert(gbt_uart_probe_ro(&hw_bringup_io, &g_uart) == GBT_UART_CLOCK_OFF);
    gbt_hw_bringup_zero(&g_hw_br);
    assert(gbt_hw_bt_en_assert_safe(&hw_bringup_io, &g_uart, &g_hw_br, mock_sleep_ms, &hw, 0u) == GBT_UART_POWER_OFF);
    assert(hw.bt_en_writes == 0u);

    /* E. Already-high BT_EN=1 is preserved without toggle or teardown lowering. */
    load_live_ace5_cold_snapshot();
    hw.gpio_cfg[1] = GBT_TLMM_BT_EN_HIGH_CFG;
    hw.gpio_io[1] = GBT_TLMM_IO_OUT_BIT | GBT_TLMM_IO_IN_BIT;
    assert(gbt_uart_probe_ro(&hw_bringup_io, &g_uart) == GBT_UART_CLOCK_OFF);
    gbt_hw_bringup_zero(&g_hw_br);
    assert(gbt_hw_bt_en_assert_safe(&hw_bringup_io, &g_uart, &g_hw_br, mock_sleep_ms, &hw, 1u) == GBT_UART_OK);
    assert(g_hw_br.bt_en_was_high == 1u && g_hw_br.bt_en_pulsed == 0u && hw.bt_en_writes == 0u);
    gbt_hw_restore_all(&hw_bringup_io, &g_hw_br, mock_sleep_ms, &hw);
    assert(hw.bt_en_writes == 0u && (hw.gpio_io[1] & GBT_TLMM_IO_OUT_BIT) != 0u);

    /* F. GPLL0 unlocked refuses RCG switch without corrupting GCC registers. */
    load_live_ace5_cold_snapshot();
    hw.gcc_gpll0_mode = 0u;
    assert(gbt_uart_probe_ro(&hw_bringup_io, &g_uart) == GBT_UART_CLOCK_OFF);
    assert(g_uart.gpll0_locked == 0u);
    gbt_hw_bringup_zero(&g_hw_br);
    assert(gbt_hw_enable_gcc_se6(&hw_bringup_io, &g_uart, &g_hw_br, 7372800u) == GBT_UART_CLOCK_OFF);
    assert(hw.gcc_writes == 0u);

    /* G. RCG root timeout, update timeout, CBCR timeout & pinmux stuck rollback cleanly. */
    load_live_ace5_cold_snapshot();
    hw.inject_rcg_root_timeout = 1u;
    assert(gbt_uart_probe_ro(&hw_bringup_io, &g_uart) == GBT_UART_CLOCK_OFF);
    gbt_hw_bringup_zero(&g_hw_br);
    assert(gbt_hw_enable_gcc_se6(&hw_bringup_io, &g_uart, &g_hw_br, 7372800u) == GBT_UART_TIMEOUT);
    assert(!(hw.gcc_cmd_rcgr & GBT_GCC_RCG_CMD_ROOT_EN));

    load_live_ace5_cold_snapshot();
    hw.inject_rcg_update_timeout = 1u;
    assert(gbt_uart_probe_ro(&hw_bringup_io, &g_uart) == GBT_UART_CLOCK_OFF);
    gbt_hw_bringup_zero(&g_hw_br);
    assert(gbt_hw_enable_gcc_se6(&hw_bringup_io, &g_uart, &g_hw_br, 7372800u) == GBT_UART_TIMEOUT);
    assert(!(hw.gcc_cmd_rcgr & GBT_GCC_RCG_CMD_ROOT_EN));

    load_live_ace5_cold_snapshot();
    hw.inject_cbcr_timeout = 1u;
    assert(gbt_uart_probe_ro(&hw_bringup_io, &g_uart) == GBT_UART_CLOCK_OFF);
    gbt_hw_bringup_zero(&g_hw_br);
    assert(gbt_hw_enable_gcc_se6(&hw_bringup_io, &g_uart, &g_hw_br, 7372800u) == GBT_UART_TIMEOUT);
    assert(hw.gcc_vote2 == 0x00f2401fu); /* bit 10 rolled back */
    gbt_hw_restore_all(&hw_bringup_io, &g_hw_br, mock_sleep_ms, &hw);
    assert(hw.gcc_cfg_rcgr == 0x00100000u && hw.gcc_rcg_m == 0u);

    load_live_ace5_cold_snapshot();
    hw.inject_pinmux_stuck = 1u;
    gbt_hw_bringup_zero(&g_hw_br);
    assert(gbt_hw_enable_uart_pinmux(&hw_bringup_io, &g_hw_br) == GBT_UART_PINMUX);
    assert(g_hw_br.pinmux_configured == 0u);

    /* H. DFS-enabled mode (SE_CMD_DFSR bit 0 = 1): never writes RCG2; switches via SE_GENI_CLK_SEL. */
    load_live_ace5_cold_snapshot();
    hw.gcc_cmd_dfsr = GBT_GCC_CMD_DFSR_EN | (0u << GBT_GCC_CMD_DFSR_LVL_SHIFT);
    hw.dfs_cfg[0] = (0u << 8) | 1u; /* level 0: 19.2 MHz */
    hw.dfs_cfg[2] = (2u << 12) | (6u << 8) | 1u; hw.dfs_m[2] = 384u; hw.dfs_n[2] = 0xc476u; /* 7.3728 MHz */
    hw.dfs_cfg[5] = (2u << 12) | (6u << 8) | 1u; hw.dfs_m[5] = 64u;  hw.dfs_n[5] = 0xfec8u; /* 51.2 MHz */
    assert(gbt_uart_probe_ro(&hw_bringup_io, &g_uart) == GBT_UART_CLOCK_OFF);
    assert(g_uart.gcc_dfs_enabled == 1u && g_uart.dfs_rates[2] == 7372800u && g_uart.dfs_rates[5] == 51200000u);
    gbt_hw_bringup_zero(&g_hw_br);
    assert(gbt_hw_enable_gcc_se6(&hw_bringup_io, &g_uart, &g_hw_br, 7372800u) == GBT_UART_OK);
    assert(g_hw_br.gcc_rcg_modified == 0u && g_hw_br.gcc_voted_by_us == 1u && hw.gcc_writes == 1u);
    assert(gbt_hw_enable_uart_pinmux(&hw_bringup_io, &g_hw_br) == GBT_UART_OK);
    assert(gbt_uart_init_fifo(&live_probe_io, &g_uart, 115200u, 1u) == GBT_UART_OK);
    assert(hw.clk_sel == 2u && g_uart.active_ser_clk_hz == 7372800u && g_uart.active_clk_div == 4u);
    assert(gbt_uart_set_baud(&live_probe_io, &g_uart, 3200000u) == GBT_UART_OK);
    assert(hw.clk_sel == 5u && g_uart.active_ser_clk_hz == 51200000u && g_uart.active_clk_div == 1u);
    assert(gbt_uart_shutdown(&live_probe_io, &g_uart) == GBT_UART_OK);
    gbt_hw_restore_all(&hw_bringup_io, &g_hw_br, mock_sleep_ms, &hw);
    assert(hw.gcc_vote2 == 0x00f2401fu);
}

int main(void)
{
    test_ro_probe_zero_writes_and_clock_gates();
    test_baud_table_and_div_math();
    test_uart_init_preflight_and_register_setup();
    test_uart_tx_rx_partial_word_stash_and_errors();
    test_hci_h4_framing_and_bounds();
    test_qca_soc_ver_bid_build_info_and_fw_names();
    test_qca_tlv_patch_and_nvm_bounds_security();
    test_qca_baud_switch_3200000();
    test_qca_chunked_245b_tlv_download_modes();
    test_qca_stage2_resync_and_silent_drain();
    test_end_to_end_wcn7850_geni_bringup();
    test_wave7a_live_ace5_cold_bringup_and_restore();
    test_wave7a_safety_refusals_faults_and_dfs();
    printf("ios16_bt_hci: all 13 suites passed\n");
    return 0;
}
