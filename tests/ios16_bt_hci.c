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
#include "../ios16/bt/giulia_bt_firmware.h"
#include "../ios16/bt/giulia_bt_geni_uart.h"
#include "../ios16/bt/giulia_bt_hci_qca.h"
#include "../ios16/bt/giulia_bt_h4_shim.h"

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
    uint8_t  tx_cur[1040];
    size_t   tx_cur_len, tx_cur_expect;

    /* Wire TX history for assertions */
    uint8_t  wire_tx_log[4096];
    size_t   wire_tx_len;
    unsigned tlv_chunks_seen;
    uint8_t  tlv_reasm[16384];
    size_t   tlv_reasm_len;

    /* RX byte queue presented through GENI 32-bit RX FIFO + RX_LAST */
    uint8_t  rx_q[4096];
    size_t   rx_head, rx_tail;

    /* Simulated WCN7850 BT SoC behavior */
    unsigned peer_enabled;
    unsigned peer_cc_mode;
    unsigned peer_tlv_vse_until_final; /* for SKIP_CC (WAIT_VSE) test */
    unsigned peer_drop_ver;    /* drop this many initial EDL_PATCH_VER_REQ replies */
    unsigned peer_drop_resets; /* drop this many HCI_RESET replies */
    unsigned peer_inject_stage2_noise;
    unsigned peer_fail_tlv_chunk; /* 1-based chunk index to return cresp=1 */
    unsigned peer_tlv_skip_ack_until_final;
    unsigned peer_evt_mask_seen;
    unsigned peer_le_mask_seen;
    unsigned peer_scan_params_seen;
    unsigned peer_scan_en_seen;
    unsigned peer_scan_dis_seen;
    unsigned peer_le_feat_seen;
    /* Wave 11B: BLE 5.0/5.4 Extended Scan + Legacy/Ext Mutex + Classic BR/EDR Inquiry mock state. */
    unsigned peer_resets_seen;
    unsigned peer_enforce_scan_mutex;
    unsigned peer_scan_api_locked;   /* 0=none, 1=legacy, 2=extended (cleared on HCI_RESET) */
    unsigned peer_reject_coded_phy;
    unsigned peer_ext_scan_params_seen;
    unsigned peer_ext_scan_en_seen;
    unsigned peer_ext_scan_dis_seen;
    uint8_t  peer_ext_scan_last_phys;
    unsigned peer_inq_mode_seen;
    unsigned peer_reject_eir_mode;
    uint8_t  peer_inq_mode;
    unsigned peer_inq_start_seen;
    unsigned peer_inq_cancel_seen;
    unsigned peer_omit_inq_complete;
    unsigned peer_inq_cancel_disallowed;
    /* Wave 12C: H4 ACL/SCO loopback counters. */
    unsigned peer_acl_rx_count;
    unsigned peer_sco_rx_count;
    size_t   peer_acl_last_len;
    unsigned peer_acl_echo;
    /* Strict QCA IBS simulation (reproduces live Ace 5 rx_fifo=1/48 0xFE / 0xFD storm). */
    unsigned peer_ibs_strict;
    unsigned peer_ibs_rx_asleep;
    unsigned peer_ibs_tx_asleep;
    unsigned peer_ibs_collide_once;
    unsigned peer_ibs_retransmit_fd;
    unsigned peer_ibs_fd_tx_count;
    unsigned peer_ibs_fc_rx_count;
    unsigned peer_ibs_fd_rx_count;
    uint8_t  peer_hold_q[2048];
    size_t   peer_hold_len;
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

static void peer_emit_raw(const uint8_t *data, size_t n)
{
    if (hw.peer_ibs_strict && hw.peer_ibs_tx_asleep) {
        assert(hw.peer_hold_len + n <= sizeof(hw.peer_hold_q));
        if (n) memcpy(hw.peer_hold_q + hw.peer_hold_len, data, n);
        hw.peer_hold_len += n;
        rx_push_byte((uint8_t)GBT_IBS_WAKE_IND);
        hw.peer_ibs_fd_tx_count++;
        return;
    }
    rx_push(data, n);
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
    peer_emit_raw(pkt, 6u + ret_len);
}

static void peer_emit_vse(const uint8_t *body, size_t len)
{
    uint8_t pkt[260];
    assert(len <= 255u);
    pkt[0] = (uint8_t)GBT_H4_EVT;
    pkt[1] = (uint8_t)GBT_HCI_EVT_VENDOR;
    pkt[2] = (uint8_t)len;
    if (len) memcpy(pkt + 3u, body, len);
    peer_emit_raw(pkt, 3u + len);
}

static void peer_emit_cmd_status(uint16_t op, uint8_t status)
{
    uint8_t pkt[7];
    pkt[0] = (uint8_t)GBT_H4_EVT;
    pkt[1] = (uint8_t)GBT_HCI_EVT_CMD_STATUS;
    pkt[2] = 4u;
    pkt[3] = status;
    pkt[4] = 0x01u;
    pkt[5] = (uint8_t)(op & 0xffu);
    pkt[6] = (uint8_t)((op >> 8) & 0xffu);
    peer_emit_raw(pkt, sizeof(pkt));
}

static void peer_handle_hci_cmd(const uint8_t *frame, size_t len)
{
    if (!hw.peer_enabled || len == 0u) return;
    if (len == 1u) {
        if (frame[0] == (uint8_t)GBT_IBS_WAKE_IND) {
            hw.peer_ibs_fd_rx_count++;
            hw.peer_ibs_rx_asleep = 0u;
            if (hw.peer_ibs_strict) {
                if (hw.peer_ibs_collide_once) {
                    hw.peer_ibs_collide_once = 0u;
                    rx_push_byte((uint8_t)GBT_IBS_WAKE_IND);
                    hw.peer_ibs_fd_tx_count++;
                }
                rx_push_byte((uint8_t)GBT_IBS_WAKE_ACK);
            }
            return;
        }
        if (frame[0] == (uint8_t)GBT_IBS_WAKE_ACK) {
            hw.peer_ibs_fc_rx_count++;
            hw.peer_ibs_tx_asleep = 0u;
            if (hw.peer_hold_len > 0u) {
                rx_push(hw.peer_hold_q, hw.peer_hold_len);
                hw.peer_hold_len = 0u;
            }
            return;
        }
        return;
    }
    if (frame[0] == (uint8_t)GBT_H4_ACL && len >= 5u) {
        if (hw.peer_ibs_strict && hw.peer_ibs_rx_asleep) return;
        uint16_t dlen = gbt_le16(frame + 3u);
        assert(len == (size_t)5u + (size_t)dlen);
        hw.peer_acl_rx_count++;
        hw.peer_acl_last_len = len;
        if (hw.peer_acl_echo) peer_emit_raw(frame, len);
        return;
    }
    if (frame[0] == (uint8_t)GBT_H4_SCO && len >= 4u) {
        if (hw.peer_ibs_strict && hw.peer_ibs_rx_asleep) return;
        assert(len == (size_t)4u + (size_t)frame[3]);
        hw.peer_sco_rx_count++;
        return;
    }
    if (len < 4u || frame[0] != (uint8_t)GBT_H4_CMD) return;
    if (hw.peer_ibs_strict && hw.peer_ibs_rx_asleep) {
        /* While peer RX is asleep under strict IBS, commands without 0xFD wake are dropped! */
        return;
    }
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
                unsigned send_vse = !hw.peer_cc_mode ||
                                    (hw.peer_tlv_vse_until_final && !is_final_hint);
                if (is_final_hint) hw.peer_tlv_vse_until_final = 0u;
                if (!send_vse) {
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
        hw.peer_resets_seen++;
        hw.peer_scan_api_locked = 0u;
        uint8_t st = GBT_HCI_STATUS_OK;
        peer_emit_cc(op, &st, 1u);
    } else if (op == GBT_HCI_OP_READ_BD_ADDR) {
        uint8_t ret[7];
        ret[0] = GBT_HCI_STATUS_OK;
        memcpy(ret + 1u, hw.peer_bdaddr, 6u);
        peer_emit_cc(op, ret, sizeof(ret));
    } else if (op == GBT_HCI_OP_READ_LOCAL_VER) {
        uint8_t ret[9] = {
            GBT_HCI_STATUS_OK,
            0x0du,             /* BT 5.4 */
            0x4du, 0x69u,      /* hci_subver 0x694d */
            0x0du,             /* LMP 5.4 */
            0x1du, 0x00u,      /* Qualcomm 0x001d */
            0x4du, 0x69u       /* lmp_subver 0x694d */
        };
        peer_emit_cc(op, ret, sizeof(ret));
    } else if (op == GBT_HCI_OP_LE_READ_BUF_SIZE) {
        uint8_t ret[4] = { GBT_HCI_STATUS_OK, 0xfbu, 0x00u, 0x08u }; /* 251 B x 8 pkts */
        peer_emit_cc(op, ret, sizeof(ret));
    } else if (op == GBT_HCI_OP_LE_READ_LOCAL_FEAT) {
        hw.peer_le_feat_seen++;
        /* BT 5.4 WCN7850 feature bits: LE Enc, DLE, 2M, Coded, ExtAdv, PerAdv, CSA2, CIS, BIS. */
        uint8_t ret[9] = {
            GBT_HCI_STATUS_OK,
            0x21u, 0x79u, 0x00u, 0x50u, 0x00u, 0x00u, 0x00u, 0x00u
        };
        peer_emit_cc(op, ret, sizeof(ret));
    } else if (op == GBT_HCI_OP_SET_EVENT_MASK && plen == 8u) {
        assert((p[7] & 0x20u) != 0u); /* bit 61 LE Meta Event must be enabled */
        hw.peer_evt_mask_seen++;
        uint8_t st = GBT_HCI_STATUS_OK;
        peer_emit_cc(op, &st, 1u);
    } else if (op == GBT_HCI_OP_LE_SET_EVT_MASK && plen == 8u) {
        hw.peer_le_mask_seen++;
        uint8_t st = GBT_HCI_STATUS_OK;
        peer_emit_cc(op, &st, 1u);
    } else if (op == GBT_HCI_OP_LE_SET_SCAN_PARAM && plen == 7u) {
        assert(p[0] == 0x00u); /* passive scan only */
        hw.peer_scan_params_seen++;
        if (hw.peer_enforce_scan_mutex &&
            hw.peer_scan_api_locked == (unsigned)GBT_LE_SCAN_API_EXTENDED) {
            uint8_t st = (uint8_t)GBT_HCI_STATUS_CMD_DISALLOWED;
            peer_emit_cc(op, &st, 1u);
        } else {
            if (hw.peer_enforce_scan_mutex)
                hw.peer_scan_api_locked = (unsigned)GBT_LE_SCAN_API_LEGACY;
            uint8_t st = GBT_HCI_STATUS_OK;
            peer_emit_cc(op, &st, 1u);
        }
    } else if (op == GBT_HCI_OP_LE_SET_SCAN_EN && plen == 2u) {
        if (p[0] == 1u) {
            hw.peer_scan_en_seen++;
            uint8_t st = GBT_HCI_STATUS_OK;
            peer_emit_cc(op, &st, 1u);
            /* Emit legacy adv #1 (Complete Local Name "Ace5-BLE-Beacon"), duplicate update,
             * legacy adv #2 (Shortened Name with BEL control char), and extended adv #3. */
            const uint8_t adv1[] = {
                0x04u, 0x3eu, 29u,
                0x02u, 0x01u, /* subevt=0x02, num_reports=1 */
                0x00u, 0x01u, /* evt_type=ADV_IND, addr_type=random */
                0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xf1,
                17u,          /* ad_len */
                16u, 0x09u, 'A','c','e','5','-','B','L','E','-','B','e','a','c','o','n',
                (uint8_t)(int8_t)-52
            };
            const uint8_t adv1_dup[] = {
                0x04u, 0x3eu, 12u,
                0x02u, 0x01u,
                0x03u, 0x01u,
                0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xf1,
                0u,
                (uint8_t)(int8_t)-49
            };
            const uint8_t adv2[] = {
                0x04u, 0x3eu, 21u,
                0x02u, 0x01u,
                0x02u, 0x00u,
                0x11, 0x22, 0x33, 0x44, 0x55, 0x66,
                9u,
                8u, 0x08u, 'A','i','r',0x07u,'T','a','g',
                (uint8_t)(int8_t)-71
            };
            const uint8_t adv3_ext[] = {
                0x04u, 0x3eu, 34u,
                0x0du, 0x01u, /* subevt=0x0D extended adv */
                0x13u, 0x00u, /* evt_type (2B) */
                0x01u,        /* addr_type */
                0x01, 0x02, 0x03, 0x04, 0x05, 0x06, /* addr */
                0x01u, 0x00u, 0x00u, 0x7fu, /* phy/sid/tx_pwr */
                (uint8_t)(int8_t)-63, /* rssi */
                0x00u, 0x00u, 0x00u, 0,0,0,0,0,0, /* periodic + direct addr */
                8u,           /* data_len */
                7u, 0x09u, 'E','x','t','B','T','5'
            };
            peer_emit_raw(adv1, sizeof(adv1));
            peer_emit_raw(adv1_dup, sizeof(adv1_dup));
            peer_emit_raw(adv2, sizeof(adv2));
            peer_emit_raw(adv3_ext, sizeof(adv3_ext));
        } else {
            hw.peer_scan_dis_seen++;
            /* Inject 6 queued trailing 0x3E LE Meta events right before 0x200C CC! */
            const uint8_t trailing[] = {
                0x04u, 0x3eu, 12u, 0x02u, 0x01u, 0x00u, 0x01u,
                0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xf1, 0u, (uint8_t)(int8_t)-50
            };
            for (unsigned k = 0u; k < 6u; k++) peer_emit_raw(trailing, sizeof(trailing));
            uint8_t st = GBT_HCI_STATUS_OK;
            peer_emit_cc(op, &st, 1u);
        }
    } else if (op == GBT_HCI_OP_LE_SET_EXT_SCAN_P && plen >= 8u) {
        uint8_t phys = p[2];
        size_t n_phys = ((phys & 0x01u) ? 1u : 0u) + ((phys & 0x04u) ? 1u : 0u);
        assert(n_phys >= 1u && plen == (uint8_t)(3u + n_phys * 5u));
        for (size_t k = 0u; k < n_phys; k++) assert(p[3u + k * 5u] == 0x00u); /* passive only */
        hw.peer_ext_scan_params_seen++;
        hw.peer_ext_scan_last_phys = phys;
        if (hw.peer_enforce_scan_mutex &&
            hw.peer_scan_api_locked == (unsigned)GBT_LE_SCAN_API_LEGACY) {
            uint8_t st = (uint8_t)GBT_HCI_STATUS_CMD_DISALLOWED;
            peer_emit_cc(op, &st, 1u);
        } else if (hw.peer_reject_coded_phy && (phys & (uint8_t)GBT_BLE_PHY_CODED_BIT)) {
            uint8_t st = 0x11u; /* Unsupported Feature or Parameter Value */
            peer_emit_cc(op, &st, 1u);
        } else {
            if (hw.peer_enforce_scan_mutex)
                hw.peer_scan_api_locked = (unsigned)GBT_LE_SCAN_API_EXTENDED;
            uint8_t st = GBT_HCI_STATUS_OK;
            peer_emit_cc(op, &st, 1u);
        }
    } else if (op == GBT_HCI_OP_LE_SET_EXT_SCAN_EN && plen == 6u) {
        if (p[0] == 1u) {
            hw.peer_ext_scan_en_seen++;
            uint8_t st = GBT_HCI_STATUS_OK;
            peer_emit_cc(op, &st, 1u);
            /* Multi-report (num=2) subevent 0x0D:
             *   Report 0: True BLE 5.0 EXT_CONN (0x0001), 1M/2M PHY, SID=5, TxP=+4, RSSI=-51,
             *             AD Flags=0x06, Apple 0x004c, Complete Name "Ace5-BLE54-2M" (ad_len=24).
             *   Report 1: True BLE 5.0 EXT_NONCONN (0x0000), Coded/Coded PHY, SID=0x0a,
             *             TxP=0x7f (unavail -> AD TxP=-8), RSSI=-89, Anon (0xff), Name "LR-Coded" (ad_len=13). */
            const uint8_t ext_multi[] = {
                0x04u, 0x3eu, (uint8_t)(2u + (24u + 24u) + (24u + 13u)),
                0x0du, 0x02u,
                /* Report 0 (24 + 24 = 48 B) */
                0x01u, 0x00u, /* ext_evt = EXT_CONN (bit4=0 -> extended PDU) */
                0x01u,        /* addr_type = rnd */
                0x54, 0x50, 0x78, 0x50, 0xbe, 0xef,
                0x01u, 0x02u, /* pri_phy=1M, sec_phy=2M */
                0x05u,        /* adv_sid=5 */
                0x04u,        /* tx_power=+4 dBm */
                (uint8_t)(int8_t)-51, /* rssi */
                0x00u, 0x00u, 0x00u, 0,0,0,0,0,0, /* periodic + direct */
                24u,          /* ad_len = 3 + 6 + 15 */
                2u, 0x01u, 0x06u,
                5u, 0xffu, 0x4cu, 0x00u, 0x10u, 0x07u,
                14u, 0x09u, 'A','c','e','5','-','B','L','E','5','4','-','2','M',
                /* Report 1 (24 + 13 = 37 B) */
                0x00u, 0x00u, /* ext_evt = EXT_NONCONN (bit4=0 -> extended PDU) */
                0xffu,        /* addr_type = anonymous */
                0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                0x03u, 0x03u, /* pri_phy=Coded, sec_phy=Coded */
                0x0au,        /* adv_sid=10 */
                0x7fu,        /* tx_power unavailable in header */
                (uint8_t)(int8_t)-89, /* rssi */
                0x00u, 0x00u, 0x00u, 0,0,0,0,0,0,
                13u,          /* ad_len = 3 + 10 */
                2u, 0x0au, (uint8_t)(int8_t)-8, /* AD TX Power = -8 dBm */
                9u, 0x08u, 'L','R','-','C','o','d','e','d'
            };
            /* Legacy-wrapped subevent 0x0D report (evt=0x0013 bit4=1). */
            const uint8_t ext_leg[] = {
                0x04u, 0x3eu, (uint8_t)(2u + 24u + 13u),
                0x0du, 0x01u,
                0x13u, 0x00u, /* LEG_ADV_IND */
                0x00u,        /* pub */
                0x67, 0xc2, 0xd8, 0x94, 0xf0, 0xe8,
                0x01u, 0x00u, /* pri_phy=1M, sec_phy=none */
                0xffu, 0x7fu, /* no SID, no TxP */
                (uint8_t)(int8_t)-64,
                0x00u, 0x00u, 0x00u, 0,0,0,0,0,0,
                13u,
                5u, 0xffu, 0xa8u, 0x06u, 0x01u, 0x02u,
                6u, 0x09u, 'm','i','d','e','a'
            };
            peer_emit_raw(ext_multi, sizeof(ext_multi));
            peer_emit_raw(ext_leg, sizeof(ext_leg));
        } else {
            hw.peer_ext_scan_dis_seen++;
            const uint8_t trailing_ext[] = {
                0x04u, 0x3eu, 26u, 0x0du, 0x01u, 0x13u, 0x00u, 0x00u,
                0x67, 0xc2, 0xd8, 0x94, 0xf0, 0xe8,
                0x01u, 0x00u, 0xffu, 0x7fu, (uint8_t)(int8_t)-65,
                0x00u, 0x00u, 0x00u, 0,0,0,0,0,0, 0u
            };
            for (unsigned k = 0u; k < 4u; k++) peer_emit_raw(trailing_ext, sizeof(trailing_ext));
            uint8_t st = GBT_HCI_STATUS_OK;
            peer_emit_cc(op, &st, 1u);
        }
    } else if (op == GBT_HCI_OP_WRITE_INQ_MODE && plen == 1u) {
        hw.peer_inq_mode_seen++;
        if (hw.peer_reject_eir_mode && p[0] == 2u) {
            uint8_t st = 0x11u;
            peer_emit_cc(op, &st, 1u);
        } else {
            hw.peer_inq_mode = p[0];
            uint8_t st = GBT_HCI_STATUS_OK;
            peer_emit_cc(op, &st, 1u);
        }
    } else if (op == GBT_HCI_OP_INQUIRY && plen == 5u) {
        assert(p[0] == 0x33u && p[1] == 0x8bu && p[2] == 0x9eu); /* GIAC LAP 0x9E8B33 */
        hw.peer_inq_start_seen++;
        peer_emit_cmd_status(op, GBT_HCI_STATUS_OK);

        /* 1. Event 0x2F: Extended Inquiry Result (255 B payload = 1 + 14 + 240 EIR). */
        uint8_t eir_pkt[258];
        memset(eir_pkt, 0, sizeof(eir_pkt));
        eir_pkt[0] = (uint8_t)GBT_H4_EVT;
        eir_pkt[1] = (uint8_t)GBT_HCI_EVT_EXT_INQ_RESULT;
        eir_pkt[2] = 255u;
        eir_pkt[3] = 1u; /* num_responses = 1 */
        eir_pkt[4] = 0x10u; eir_pkt[5] = 0x20u; eir_pkt[6] = 0x30u;
        eir_pkt[7] = 0x40u; eir_pkt[8] = 0x50u; eir_pkt[9] = 0x60u;
        eir_pkt[10] = 1u;   /* pscan_rep_mode */
        eir_pkt[11] = 0u;   /* reserved */
        eir_pkt[12] = 0x04u; eir_pkt[13] = 0x04u; eir_pkt[14] = 0x24u; /* CoD 0x240404 audio-video */
        eir_pkt[15] = 0x34u; eir_pkt[16] = 0x12u; /* clock_offset 0x1234 */
        eir_pkt[17] = (uint8_t)(int8_t)-47;       /* RSSI -47 dBm */
        /* EIR LTV structures at offset 18: Complete Name "WH-1000XM5", TX Power +4, Sony 0x012d. */
        const uint8_t eir_body[] = {
            11u, 0x09u, 'W','H','-','1','0','0','0','X','M','5',
            2u,  0x0au, 0x04u,
            4u,  0xffu, 0x2du, 0x01u, 0x99u
        };
        memcpy(eir_pkt + 18u, eir_body, sizeof(eir_body));
        peer_emit_raw(eir_pkt, sizeof(eir_pkt));

        /* 2. Event 0x22: Inquiry Result with RSSI (multi-response num=2: phone + dup of WH-1000XM5). */
        const uint8_t rssi_pkt[] = {
            0x04u, 0x22u, (uint8_t)(1u + 2u * 14u),
            2u,
            /* Dev B: phone CoD 0x5a020c, RSSI -62 */
            0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0x01,
            0x01u, 0x00u,
            0x0cu, 0x02u, 0x5au,
            0x78u, 0x56u,
            (uint8_t)(int8_t)-62,
            /* Dup of Dev A: updates RSSI -47 -> -45 while preserving EIR name! */
            0x10u, 0x20u, 0x30u, 0x40u, 0x50u, 0x60u,
            0x01u, 0x00u,
            0x04u, 0x04u, 0x24u,
            0x35u, 0x12u,
            (uint8_t)(int8_t)-45
        };
        peer_emit_raw(rssi_pkt, sizeof(rssi_pkt));

        /* 3. Event 0x02: Standard Inquiry Result (num=1: peripheral CoD 0x002540). */
        const uint8_t std_pkt[] = {
            0x04u, 0x02u, 15u,
            1u,
            0x01, 0x02, 0x03, 0x04, 0x05, 0x09,
            0x02u, 0x00u, 0x00u,
            0x40u, 0x25u, 0x00u,
            0x22u, 0x11u
        };
        peer_emit_raw(std_pkt, sizeof(std_pkt));

        if (!hw.peer_omit_inq_complete) {
            const uint8_t done_pkt[4] = { 0x04u, 0x01u, 1u, GBT_HCI_STATUS_OK };
            peer_emit_raw(done_pkt, sizeof(done_pkt));
        }
    } else if (op == GBT_HCI_OP_INQUIRY_CANCEL && plen == 0u) {
        hw.peer_inq_cancel_seen++;
        /* Emit 2 trailing 0x22 inquiry results right before 0x0402 CC! */
        const uint8_t trailing_inq[] = {
            0x04u, 0x22u, 15u, 1u,
            0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0x01,
            0x01u, 0x00u, 0x0cu, 0x02u, 0x5au, 0x79u, 0x56u, (uint8_t)(int8_t)-63
        };
        peer_emit_raw(trailing_inq, sizeof(trailing_inq));
        peer_emit_raw(trailing_inq, sizeof(trailing_inq));
        uint8_t st = hw.peer_inq_cancel_disallowed ?
            (uint8_t)GBT_HCI_STATUS_CMD_DISALLOWED : (uint8_t)GBT_HCI_STATUS_OK;
        peer_emit_cc(op, &st, 1u);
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
        /* When strict IBS peer is holding queued HCI events waiting for host 0xFC,
         * retransmit 0xFD just like real WCN7850 silicon whenever host drains rx_q! */
        if (hw.peer_ibs_strict && hw.peer_ibs_tx_asleep &&
            hw.peer_ibs_retransmit_fd && hw.peer_hold_len > 0u &&
            hw.rx_head == hw.rx_tail) {
            rx_push_byte((uint8_t)GBT_IBS_WAKE_IND);
            hw.peer_ibs_fd_tx_count++;
        }
        size_t avail = hw.rx_tail - hw.rx_head;
        if (avail == 0u) return 0u;
        unsigned max_words = (hw.hw_param1 >> 16) & 0xffu;
        if (!max_words) max_words = 16u;
        unsigned total_words = (unsigned)((avail + 3u) / 4u);
        unsigned words = total_words > max_words ? max_words : total_words;
        uint32_t st = words & GBT_RX_FIFO_WC_MASK;
        if (total_words <= max_words) {
            unsigned rem = (unsigned)(avail % 4u);
            st |= GBT_RX_LAST_BIT;
            st |= (rem & GBT_RX_LAST_VALID_MASK) << GBT_RX_LAST_VALID_SHIFT;
        }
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
static struct gbt_ibs_state g_ibs;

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

static int hci_rx_poll_nb_cb(void *ctx, uint8_t *buf, size_t cap, size_t *out_read)
{
    (void)ctx;
    int e = gbt_uart_rx_poll(&uart_io, &g_uart, buf, cap, out_read);
    return e == GBT_UART_OK ? GBT_HCI_OK : GBT_HCI_IO;
}

static int hci_rx_unget_cb(void *ctx, uint8_t byte)
{
    (void)ctx;
    int e = gbt_uart_rx_unget(&g_uart, byte);
    return e == GBT_UART_OK ? GBT_HCI_OK : GBT_HCI_BUFFER;
}

static const struct gbt_hci_io hci_io = {
    &hw, hci_tx_cb, hci_rx_cb, hci_drain_cb, hci_baud_cb, mock_sleep_ms,
    hci_rx_poll_nb_cb, hci_rx_unget_cb, &g_ibs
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

static int live_hci_rx_poll_nb_cb(void *ctx, uint8_t *buf, size_t cap, size_t *out_read)
{
    (void)ctx;
    int e = gbt_uart_rx_poll(&live_probe_io, &g_uart, buf, cap, out_read);
    return e == GBT_UART_OK ? GBT_HCI_OK : GBT_HCI_IO;
}

static int live_hci_rx_unget_cb(void *ctx, uint8_t byte)
{
    (void)ctx;
    int e = gbt_uart_rx_unget(&g_uart, byte);
    return e == GBT_UART_OK ? GBT_HCI_OK : GBT_HCI_BUFFER;
}

static const struct gbt_hci_io live_hci_io = {
    &hw, live_hci_tx_cb, live_hci_rx_cb, live_hci_drain_cb, live_hci_baud_cb, mock_sleep_ms,
    live_hci_rx_poll_nb_cb, live_hci_rx_unget_cb, &g_ibs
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

/* Helper to build a deterministic GBFWPK1 container in memory for host C11 testing. */
static size_t build_mock_gbfwpk1(uint8_t *out, size_t cap,
    const char *name0, uint32_t kind0, const uint8_t *data0, size_t len0,
    const char *name1, uint32_t kind1, const uint8_t *data1, size_t len1)
{
    size_t off0 = GBT_FW_HEADER_PAGE_BYTES;
    size_t off1 = (off0 + len0 + 63u) & ~(size_t)63u;
    size_t total = (off1 + len1 + 4095u) & ~(size_t)4095u;
    assert(total <= cap);
    memset(out, 0, total);
    memcpy(out, "GBFWPK1\0", 8u);
    uint32_t hdr[6] = {
        GBT_FW_PACK_VERSION, GBT_FW_CHIP_WCN7850, (uint32_t)total,
        2u, GBT_FW_HEADER_BYTES, GBT_FW_ENTRY_BYTES
    };
    for (unsigned i = 0u; i < 6u; i++) {
        out[8u + i * 4u + 0u] = (uint8_t)(hdr[i] & 0xffu);
        out[8u + i * 4u + 1u] = (uint8_t)((hdr[i] >> 8) & 0xffu);
        out[8u + i * 4u + 2u] = (uint8_t)((hdr[i] >> 16) & 0xffu);
        out[8u + i * 4u + 3u] = (uint8_t)((hdr[i] >> 24) & 0xffu);
    }
    const char *names[2] = { name0, name1 };
    const uint8_t *datas[2] = { data0, data1 };
    size_t offs[2] = { off0, off1 };
    size_t lens[2] = { len0, len1 };
    uint32_t kinds[2] = { kind0, kind1 };
    for (unsigned i = 0u; i < 2u; i++) {
        uint8_t *e = out + GBT_FW_HEADER_BYTES + (size_t)i * GBT_FW_ENTRY_BYTES;
        memcpy(e, names[i], strlen(names[i]));
        uint32_t o = (uint32_t)offs[i], s = (uint32_t)lens[i], k = kinds[i];
        e[64] = (uint8_t)(o & 0xffu); e[65] = (uint8_t)((o >> 8) & 0xffu);
        e[66] = (uint8_t)((o >> 16) & 0xffu); e[67] = (uint8_t)((o >> 24) & 0xffu);
        e[68] = (uint8_t)(s & 0xffu); e[69] = (uint8_t)((s >> 8) & 0xffu);
        e[70] = (uint8_t)((s >> 16) & 0xffu); e[71] = (uint8_t)((s >> 24) & 0xffu);
        gwh_sha256(datas[i], lens[i], e + 72u);
        e[104] = (uint8_t)(k & 0xffu); e[105] = (uint8_t)((k >> 8) & 0xffu);
        e[106] = (uint8_t)((k >> 16) & 0xffu); e[107] = (uint8_t)((k >> 24) & 0xffu);
        memcpy(out + offs[i], datas[i], lens[i]);
    }
    gwh_sha256(out + GBT_FW_HEADER_BYTES, total - GBT_FW_HEADER_BYTES, out + 32u);
    return total;
}

static void wr_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu); p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu); p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void wr_le64(uint8_t *p, uint64_t v)
{
    wr_le32(p, (uint32_t)(v & 0xffffffffu));
    wr_le32(p + 4u, (uint32_t)((v >> 32) & 0xffffffffu));
}

/* --- Suite 14: Wave 8E GBFWPK1 Container Integrity & Mach-O __BT_FW Locator --- */
static void test_wave8e_gbfwpk1_pack_and_macho_segment(void)
{
    static uint8_t pack[32768];
    uint8_t patch[600], nvm[320];
    build_sample_patch_tlv(patch, sizeof(patch), (uint8_t)GBT_QCA_SKIP_VSE_CC);
    size_t nvm_len = build_sample_nvm_tlv(nvm, 0u, 100u);
    size_t pack_len = build_mock_gbfwpk1(pack, sizeof(pack),
        "hmtbtfw20.tlv", GBT_FW_KIND_RAMPATCH, patch, sizeof(patch),
        "hmtnv20.bin", GBT_FW_KIND_NVM, nvm, nvm_len);
    assert(pack_len == 8192u);

    uint8_t full_sha[32];
    gwh_sha256(pack, pack_len, full_sha);
    struct gbt_fw_view view;
    assert(gbt_fw_open(&view, pack, pack_len, full_sha) == GBT_FW_OK);
    assert(view.valid == 1u && view.asset_count == 2u);

    /* Exact select + board-NVM fallback to hmtnv20.bin. */
    struct gbt_fw_asset pa, na;
    unsigned fb = 99u;
    assert(gbt_fw_select_wcn7850(&view, "hmtbtfw20.tlv", "hmtnv20.bin", &pa, &na, &fb) == GBT_FW_OK);
    assert(fb == 0u && pa.bytes == sizeof(patch) && na.bytes == nvm_len);
    assert(gbt_fw_select_wcn7850(&view, "hmtbtfw20.tlv", "hmtnv20.b0c", &pa, &na, &fb) == GBT_FW_OK);
    assert(fb == 1u && na.bytes == nvm_len);

    /* Tamper 1 payload bit -> body SHA-256 mismatch rejected immediately. */
    pack[4096] ^= 0x01u;
    assert(gbt_fw_open(&view, pack, pack_len, NULL) == GBT_FW_DIGEST_MISMATCH);
    pack[4096] ^= 0x01u;

    /* Tamper asset SHA-256 while updating body_sha256 -> per-asset gbt_fw_get rejects! */
    pack[GBT_FW_HEADER_BYTES + 72u] ^= 0x80u;
    gwh_sha256(pack + GBT_FW_HEADER_BYTES, pack_len - GBT_FW_HEADER_BYTES, pack + 32u);
    assert(gbt_fw_open(&view, pack, pack_len, NULL) == GBT_FW_OK);
    assert(gbt_fw_get(&view, "hmtbtfw20.tlv", GBT_FW_KIND_RAMPATCH, &pa) == GBT_FW_DIGEST_MISMATCH);

    /* Synthetic ARM64 Mach-O 64-bit header with __TEXT + read-only __BT_FW. */
    uint8_t mh[512];
    memset(mh, 0, sizeof(mh));
    wr_le32(mh + 0u, GBT_MH_MAGIC_64);
    wr_le32(mh + 16u, 2u);     /* ncmds */
    wr_le32(mh + 20u, 144u);   /* 2 * 72 */
    /* Seg 0: __TEXT */
    wr_le32(mh + 32u, GBT_LC_SEGMENT_64);
    wr_le32(mh + 36u, 72u);
    memcpy(mh + 40u, "__TEXT", 6u);
    wr_le64(mh + 56u, 0xfffffe0007004000ULL);
    wr_le64(mh + 64u, 0x01000000ULL);
    /* Seg 1: __BT_FW (read-only maxprot=1, initprot=1) */
    uint8_t *s1 = mh + 32u + 72u;
    wr_le32(s1 + 0u, GBT_LC_SEGMENT_64);
    wr_le32(s1 + 4u, 72u);
    memcpy(s1 + 8u, "__BT_FW", 7u);
    wr_le64(s1 + 24u, 0xfffffe0009000000ULL); /* vmaddr */
    wr_le64(s1 + 32u, 0x00048000ULL);         /* vmsize = 288 KiB */
    wr_le64(s1 + 48u, 294912ULL);             /* filesize = 294,912 B */
    wr_le32(s1 + 56u, 1u);                    /* maxprot = READ */
    wr_le32(s1 + 60u, 1u);                    /* initprot = READ */

    uint64_t out_pa = 0ULL;
    size_t out_sz = 0u;
    uint64_t vb = 0xfffffe0007000000ULL, pb = 0x8c0000000ULL, ps = 0x180000000ULL;
    assert(gbt_fw_find_macho_segment(mh, sizeof(mh), "__BT_FW", vb, pb, ps, &out_pa, &out_sz) == GBT_FW_OK);
    assert(out_pa == pb + 0x2000000ULL && out_sz == 294912u);

    /* Missing segment -> GBT_FW_NOT_FOUND (never breaks kernels without __BT_FW!). */
    assert(gbt_fw_find_macho_segment(mh, sizeof(mh), "__OTHER", vb, pb, ps, &out_pa, &out_sz) == GBT_FW_NOT_FOUND);

    /* Writable __BT_FW rejected as GBT_FW_BAD_SEGMENT. */
    wr_le32(s1 + 56u, 3u);
    assert(gbt_fw_find_macho_segment(mh, sizeof(mh), "__BT_FW", vb, pb, ps, &out_pa, &out_sz) == GBT_FW_BAD_SEGMENT);
}

struct mock_nvm_res_ctx {
    struct gbt_fw_view *view;
    uint8_t scratch[4096];
    unsigned calls;
    unsigned used_fallback;
};

static int mock_resolve_nvm_cb(void *ctx, const char *nvm_name,
    const uint8_t **out_data, size_t *out_len)
{
    struct mock_nvm_res_ctx *c = (struct mock_nvm_res_ctx *)ctx;
    c->calls++;
    struct gbt_fw_asset na;
    int err = gbt_fw_get(c->view, nvm_name, GBT_FW_KIND_NVM, &na);
    if (err == GBT_FW_NOT_FOUND) {
        err = gbt_fw_get(c->view, "hmtnv20.bin", GBT_FW_KIND_NVM, &na);
        if (err == GBT_FW_OK) c->used_fallback = 1u;
    }
    if (err != GBT_FW_OK || na.bytes > sizeof(c->scratch)) return GBT_HCI_TLV_FORMAT;
    memcpy(c->scratch, na.data, na.bytes);
    struct gbt_qca_nvm_info ni;
    int pe = gbt_qca_prepare_nvm_tlv_ex(c->scratch, na.bytes,
        (uint8_t)GBT_QCA_BAUD_3200000, 1u, 1u, 0u, 0u, &ni);
    if (pe != GBT_HCI_OK) return pe;
    *out_data = c->scratch;
    *out_len = na.bytes;
    return GBT_HCI_OK;
}

/* --- Suite 15: Wave 8E 3.2 Mbps Bulk Rampatch + Post-BID NVM + Local Ver / LE Buf --- */
static void test_wave8e_bulk_rampatch_nvm_and_hci_info(void)
{
    load_live_ace5_cold_snapshot();
    /* Match real live Ace 5 GENI 48-word FIFOs (tx_fifo=0/48 rx_fifo=0/48). */
    hw.hw_param0 = (32u << 24) | (48u << 16);
    hw.hw_param1 = (32u << 24) | (48u << 16);
    hw.peer_tlv_skip_ack_until_final = 1u;

    /* 10,000-byte bulk rampatch = 42 segments (41*243 + 37), dl_mode=3 (SKIP_VSE_CC). */
    static uint8_t bulk_patch[10000];
    build_sample_patch_tlv(bulk_patch, sizeof(bulk_patch), (uint8_t)GBT_QCA_SKIP_VSE_CC);
    uint8_t raw_nvm[512];
    size_t nvm_len = build_sample_nvm_tlv(raw_nvm, 0u, 300u); /* 2 NVM chunks */
    /* Pre-set IBS=1 and sleep=1 in raw NVM so we prove prepare_nvm_tlv_ex clears both! */
    raw_nvm[4u + 18u + 12u] = 0x95u;
    raw_nvm[4u + 18u + 16u + 12u] = 0x01u;

    static uint8_t pack[32768];
    size_t pack_len = build_mock_gbfwpk1(pack, sizeof(pack),
        "hmtbtfw20.tlv", GBT_FW_KIND_RAMPATCH, bulk_patch, sizeof(bulk_patch),
        "hmtnv20.bin", GBT_FW_KIND_NVM, raw_nvm, nvm_len);
    struct gbt_fw_view view;
    assert(gbt_fw_open(&view, pack, pack_len, NULL) == GBT_FW_OK);
    struct gbt_fw_asset pa;
    assert(gbt_fw_get(&view, "hmtbtfw20.tlv", GBT_FW_KIND_RAMPATCH, &pa) == GBT_FW_OK);

    /* Bring up clocks, pinmux, BT_EN, and GENI FIFO. */
    assert(gbt_uart_probe_ro(&hw_bringup_io, &g_uart) == GBT_UART_CLOCK_OFF);
    gbt_hw_bringup_zero(&g_hw_br);
    assert(gbt_hw_enable_gcc_se6(&hw_bringup_io, &g_uart, &g_hw_br, 7372800u) == GBT_UART_OK);
    assert(gbt_hw_enable_uart_pinmux(&hw_bringup_io, &g_hw_br) == GBT_UART_OK);
    assert(gbt_uart_probe_ro(&hw_bringup_io, &g_uart) == GBT_UART_OK);
    assert(g_uart.tx_fifo_depth == 48u && g_uart.rx_fifo_depth == 48u);
    assert(gbt_hw_bt_en_assert_safe(&hw_bringup_io, &g_uart, &g_hw_br, mock_sleep_ms, &hw, 1u) == GBT_UART_OK);
    assert(gbt_uart_init_fifo(&live_probe_io, &g_uart, 115200u, 1u) == GBT_UART_OK);

    struct mock_nvm_res_ctx nctx;
    memset(&nctx, 0, sizeof(nctx));
    nctx.view = &view;

    struct gbt_qca_bringup_cfg cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.oper_baud = 3200000u;
    cfg.cmd_timeout_us = 5000u;
    cfg.bulk_timeout_us = 20000u;
    cfg.resync_attempts = 3u;
    cfg.disable_soc_log = 1u;
    cfg.query_board_id = 1u;
    cfg.read_bd_addr = 1u;
    cfg.read_local_ver = 1u;
    cfg.read_le_buf_size = 1u;
    cfg.wcn7850_cc_mode = 1u;
    cfg.pace_every_n_chunks = 20u;
    cfg.pace_delay_ms = 1u;
    cfg.rampatch = pa.data;
    cfg.rampatch_len = pa.bytes;
    cfg.resolve_nvm = mock_resolve_nvm_cb;
    cfg.resolve_ctx = &nctx;

    struct gbt_qca_state st;
    assert(gbt_qca_bringup(&live_hci_io, &cfg, &st) == GBT_HCI_OK);
    assert(st.active_baud == 3200000u && st.baud_switched == 1u);
    assert(st.patch_dl.chunks_sent == 42u && st.patch_dl.acks_verified == 1u &&
           st.patch_dl.bytes_sent == sizeof(bulk_patch));
    assert(nctx.calls == 1u && nctx.used_fallback == 1u);
    /* Verify IBS bit 7 and deep-sleep bit 0 were cleared in prepared NVM, baud=0x11! */
    assert(nctx.scratch[4u + 18u + 12u] == 0x15u);
    assert(nctx.scratch[4u + 18u + 13u] == (uint8_t)GBT_QCA_BAUD_3200000);
    assert(nctx.scratch[4u + 18u + 16u + 12u] == 0x00u);
    assert(st.nvm_dl.chunks_sent == 2u && st.nvm_dl.acks_verified == 2u &&
           st.nvm_dl.bytes_sent == nvm_len);
    assert(st.stage2_synced == 1u && st.resync_retries == 0u);
    assert(st.has_local_ver == 1u && st.local_ver.hci_ver == 0x0du &&
           st.local_ver.manufacturer == 0x001du && st.local_ver.hci_subver == 0x694du);
    assert(st.has_le_buf_size == 1u && st.le_buf_size.acl_pkt_len == 251u &&
           st.le_buf_size.total_acl_pkts == 8u);
    assert(g_uart.rx_overflows == 0u);

    /* Also verify GBT_QCA_SKIP_CC (WAIT_VSE intermediate, CC on final chunk). */
    hw.tlv_chunks_seen = 0u;
    hw.tlv_reasm_len = 0u;
    hw.peer_tlv_vse_until_final = 1u;
    struct gbt_qca_dl_stats vs;
    assert(gbt_qca_download_tlv(&live_hci_io, bulk_patch, 600u,
                                GBT_QCA_SKIP_CC, 1u, 5000u, &vs) == GBT_HCI_OK);
    assert(vs.chunks_sent == 3u && vs.acks_verified == 3u);

    assert(gbt_uart_shutdown(&live_probe_io, &g_uart) == GBT_UART_OK);
    gbt_hw_restore_all(&hw_bringup_io, &g_hw_br, mock_sleep_ms, &hw);
}

/* --- Suite 16: Wave 8E Passive BLE Scan, AD Name Parsing & Trailing-Event Stop --- */
static void test_wave8e_passive_ble_scan_and_adv_parser(void)
{
    reset_hw();
    assert(gbt_uart_init_fifo(&uart_io, &g_uart, 115200u, 1u) == GBT_UART_OK);

    struct gbt_ble_scan_result sr;
    assert(gbt_hci_ble_passive_scan(&hci_io, 200u, 5000u, mock_now_us, &hw, &sr) == GBT_HCI_OK);
    assert(hw.peer_evt_mask_seen == 1u && hw.peer_le_mask_seen == 1u);
    assert(hw.peer_scan_params_seen == 1u && hw.peer_scan_en_seen == 1u && hw.peer_scan_dis_seen == 1u);
    assert(sr.scan_enable_ok == 1u && sr.scan_disable_ok == 1u);
    assert(sr.total_reports == 4u && sr.unique_count == 3u && sr.invalid_events == 0u);
    /* Dev 0: Ace5-BLE-Beacon seen twice, latest RSSI -49. */
    assert(sr.devs[0].seen_count == 2u && sr.devs[0].last_rssi == -49);
    assert(sr.devs[0].has_name == 1u && strcmp(sr.devs[0].name, "Ace5-BLE-Beacon") == 0);
    /* Dev 1: Shortened name with BEL sanitized to '?'. */
    assert(sr.devs[1].has_name == 1u && strcmp(sr.devs[1].name, "Air?Tag") == 0 && sr.devs[1].last_rssi == -71);
    /* Dev 2: Extended adv report (subevent 0x0D) parsed cleanly. */
    assert(sr.devs[2].has_name == 1u && strcmp(sr.devs[2].name, "ExtBT5") == 0 && sr.devs[2].last_rssi == -63);

    /* Adversarial truncated LE Meta Event rejected safely without OOB read. */
    struct gbt_hci_event bad;
    memset(&bad, 0, sizeof(bad));
    bad.evt_code = GBT_HCI_EVT_LE_META;
    bad.plen = 12u;
    bad.payload[0] = GBT_LE_SUBEVT_ADV_REPORT;
    bad.payload[1] = 1u;
    bad.payload[10] = 200u; /* data_len=200 > remaining 1 byte */
    assert(gbt_hci_parse_le_adv_report(&bad, &sr) == GBT_HCI_PROTOCOL);
    assert(sr.invalid_events == 1u);

    assert(gbt_uart_shutdown(&uart_io, &g_uart) == GBT_UART_OK);
}

/* --- Suite 17: Wave 8E Hardware RX FIFO Overflow (rx_lost) Telemetry --- */
static void test_wave8e_rx_overflow_tracking(void)
{
    reset_hw();
    assert(gbt_uart_init_fifo(&uart_io, &g_uart, 115200u, 1u) == GBT_UART_OK);
    assert(g_uart.rx_overflows == 0u);
    hw.s_irq_stat |= GBT_S_RX_FIFO_WR_ERR_EN;
    uint8_t tmp[4];
    size_t got = 99u;
    assert(gbt_uart_rx_poll(&uart_io, &g_uart, tmp, sizeof(tmp), &got) == GBT_UART_OK);
    assert(got == 0u && g_uart.rx_overflows == 1u);
    assert((hw.s_irq_stat & GBT_S_RX_FIFO_WR_ERR_EN) == 0u);
    assert(gbt_uart_shutdown(&uart_io, &g_uart) == GBT_UART_OK);
}

/* --- Suite 18: Wave 10B QCA IBS Sleep/Wake & Live Silicon rx_fifo=1/48 Regression --- */
static void test_wave10b_ibs_sleep_wake_and_rx_fifo_1_48_regression(void)
{
    /* Part A: Reproduce the EXACT Wave 8E live silicon failure (err=9 / GBT_HCI_RESYNC):
     * 0xFE sits in rx_fifo=1/48, peer waits for host 0xFC before releasing HCI events,
     * and with IBS disabled (old Wave 8E path) gbt_hci_set_event_mask hits GBT_HCI_RESYNC (9)! */
    reset_hw();
    gbt_ibs_reset(&g_ibs, 0u);
    assert(gbt_uart_init_fifo(&uart_io, &g_uart, 115200u, 1u) == GBT_UART_OK);
    hw.peer_ibs_strict = 1u;
    hw.peer_ibs_rx_asleep = 0u; /* WCN7850 woke RX on command, but TX needed host 0xFC! */
    hw.peer_ibs_tx_asleep = 1u;
    hw.peer_ibs_retransmit_fd = 1u;
    rx_push_byte((uint8_t)GBT_IBS_SLEEP_IND); /* exact rx_fifo=1/48 byte */
    assert((mock_read(&hw, GBT_SPACE_UART_SE, GBT_GENI_RX_FIFO_STATUS) & GBT_RX_FIFO_WC_MASK) == 1u);
    static const uint8_t evt_mask[8] = { 0xffu, 0xffu, 0xfbu, 0xffu, 0x07u, 0xf8u, 0xbfu, 0x3du };
    assert(gbt_hci_set_event_mask(&hci_io, evt_mask, 5000u) == GBT_HCI_RESYNC);
    assert(hw.peer_ibs_fc_rx_count == 0u && hw.peer_ibs_fd_tx_count == 255u);

    /* Part B: Now enable Wave 10B bidirectional QCA IBS with the EXACT same rx_fifo=1/48
     * 0xFE byte AND BOTH peer RX + TX asleep (strict bidirectional 0xFD <-> 0xFC)! */
    reset_hw();
    gbt_ibs_reset(&g_ibs, 1u);
    assert(gbt_uart_init_fifo(&uart_io, &g_uart, 115200u, 1u) == GBT_UART_OK);
    hw.peer_ibs_strict = 1u;
    hw.peer_ibs_rx_asleep = 1u;
    hw.peer_ibs_tx_asleep = 1u;
    hw.peer_ibs_retransmit_fd = 1u;
    rx_push_byte((uint8_t)GBT_IBS_SLEEP_IND); /* exact rx_fifo=1/48 */
    assert((mock_read(&hw, GBT_SPACE_UART_SE, GBT_GENI_RX_FIFO_STATUS) & GBT_RX_FIFO_WC_MASK) == 1u);

    /* bt.scan MUST succeed cleanly (err=0, NOT err=9!) and discover all 3 unique BLE devices! */
    struct gbt_ble_scan_result sr;
    assert(gbt_hci_ble_passive_scan(&hci_io, 200u, 5000u, mock_now_us, &hw, &sr) == GBT_HCI_OK);
    assert(sr.scan_enable_ok == 1u && sr.scan_disable_ok == 1u);
    assert(sr.total_reports == 4u && sr.unique_count == 3u && sr.invalid_events == 0u);
    assert(g_ibs.rx_sleep_ind == 1u && g_ibs.tx_wake_ind >= 1u && g_ibs.rx_wake_ack >= 1u);
    assert(g_ibs.rx_wake_ind >= 1u && g_ibs.tx_wake_ack >= 1u && g_ibs.wake_timeouts == 0u);
    assert(hw.peer_ibs_fd_rx_count >= 1u && hw.peer_ibs_fc_rx_count >= 1u);

    /* Part C: Simulate idle sleep between bt.scan and bt.info, INCLUDING simultaneous 0xFD collision! */
    hw.peer_ibs_rx_asleep = 1u;
    hw.peer_ibs_tx_asleep = 1u;
    hw.peer_ibs_collide_once = 1u;
    rx_push_byte((uint8_t)GBT_IBS_SLEEP_IND);

    struct gbt_hci_local_ver lv;
    uint8_t bd[6];
    struct gbt_hci_le_buf_size lb;
    uint64_t lf = 0ULL;
    assert(gbt_hci_read_local_version(&hci_io, &lv, 5000u) == GBT_HCI_OK);
    assert(gbt_hci_read_bd_addr(&hci_io, bd, 5000u) == GBT_HCI_OK);
    assert(gbt_hci_le_read_buffer_size(&hci_io, &lb, 5000u) == GBT_HCI_OK);
    assert(gbt_hci_le_read_local_features(&hci_io, &lf, 5000u) == GBT_HCI_OK);
    assert(lv.hci_ver == 0x0du && lv.manufacturer == 0x001du && lb.acl_pkt_len == 251u);
    assert(memcmp(bd, hw.peer_bdaddr, 6u) == 0);
    assert(lf == 0x0000000050007921ULL && hw.peer_le_feat_seen == 1u);

    /* Part D: Silent peer RX sleep (NO 0xFE seen by host) -> automatic 1-time cmd_wake_retry recovers! */
    hw.peer_ibs_rx_asleep = 1u;
    hw.peer_ibs_tx_asleep = 1u;
    g_ibs.peer_rx_asleep = 0u; /* host unaware peer slept */
    uint32_t prev_retries = g_ibs.cmd_wake_retries;
    assert(gbt_hci_reset(&hci_io, 5000u, 16u) == GBT_HCI_OK);
    assert(g_ibs.cmd_wake_retries == prev_retries + 1u);

    /* Part E: Unsolicited 0x04 H4 event already queued in RX FIFO before TX MUST NOT be dropped! */
    hw.peer_ibs_rx_asleep = 0u;
    hw.peer_ibs_tx_asleep = 0u;
    g_ibs.peer_rx_asleep = 0u;
    const uint8_t unsolicited_adv[] = {
        0x04u, 0x3eu, 12u, 0x02u, 0x01u, 0x00u, 0x01u,
        0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xf1, 0u, (uint8_t)(int8_t)-55
    };
    rx_push(unsolicited_adv, sizeof(unsolicited_adv));
    /* Command sync drains IBS, pushes 0x04 back via rx_unget, skips the 0x3E event cleanly,
     * and returns the matching Command Complete for HCI_RESET (0x0C03)! */
    assert(gbt_hci_reset(&hci_io, 5000u, 0u) == GBT_HCI_OK);
    assert(g_ibs.has_unexpected == 0u);

    assert(gbt_uart_shutdown(&uart_io, &g_uart) == GBT_UART_OK);
    gbt_ibs_reset(&g_ibs, 0u);
}

/* --- Suite 19: Wave 10B BLE AD Flags / Mfg Company ID / Name Upgrade & LE 5.4 Features --- */
static void test_wave10b_ble_ad_flags_mfg_and_le_features(void)
{
    struct gbt_ble_scan_result sr;
    memset(&sr, 0, sizeof(sr));

    /* Legacy ADV_IND with AD Flags (0x06), Apple Company ID (0x004c), and Shortened Name "iPh". */
    struct gbt_hci_event ev1;
    memset(&ev1, 0, sizeof(ev1));
    ev1.evt_code = GBT_HCI_EVT_LE_META;
    const uint8_t p1[] = {
        0x02u, 0x01u,             /* subevt=0x02, num=1 */
        0x00u, 0x01u,             /* ADV_IND, random addr */
        0x10, 0x20, 0x30, 0x40, 0x50, 0x60,
        14u,                      /* ad_len */
        2u, 0x01u, 0x06u,         /* AD Flags = 0x06 (LE General Disc + BR/EDR Not Supported) */
        5u, 0xffu, 0x4cu, 0x00u, 0x10u, 0x05u, /* Apple Inc. (0x004c) mfg data */
        4u, 0x08u, 'i', 'P', 'h', /* Shortened Local Name */
        (uint8_t)(int8_t)-58
    };
    ev1.plen = (uint8_t)sizeof(p1);
    memcpy(ev1.payload, p1, sizeof(p1));
    assert(gbt_hci_parse_le_adv_report(&ev1, &sr) == GBT_HCI_OK);
    assert(sr.unique_count == 1u && sr.total_reports == 1u);
    assert(sr.devs[0].has_flags == 1u && sr.devs[0].ad_flags == 0x06u);
    assert(sr.devs[0].has_mfg == 1u && sr.devs[0].mfg_company_id == 0x004cu);
    assert(sr.devs[0].has_name == 1u && sr.devs[0].name_complete == 0u);
    assert(strcmp(sr.devs[0].name, "iPh") == 0);

    /* Follow-up SCAN_RSP for same address upgrades Shortened Name -> Complete Local Name! */
    struct gbt_hci_event ev2;
    memset(&ev2, 0, sizeof(ev2));
    ev2.evt_code = GBT_HCI_EVT_LE_META;
    const uint8_t p2[] = {
        0x02u, 0x01u,
        0x04u, 0x01u,             /* SCAN_RSP, random addr */
        0x10, 0x20, 0x30, 0x40, 0x50, 0x60,
        11u,
        10u, 0x09u, 'i','P','h','o','n','e',' ','1','6',
        (uint8_t)(int8_t)-54
    };
    ev2.plen = (uint8_t)sizeof(p2);
    memcpy(ev2.payload, p2, sizeof(p2));
    assert(gbt_hci_parse_le_adv_report(&ev2, &sr) == GBT_HCI_OK);
    assert(sr.unique_count == 1u && sr.total_reports == 2u && sr.devs[0].seen_count == 2u);
    assert(sr.devs[0].has_name == 1u && sr.devs[0].name_complete == 1u);
    assert(strcmp(sr.devs[0].name, "iPhone 16") == 0);
    assert(sr.devs[0].last_rssi == -54 && sr.devs[0].mfg_company_id == 0x004cu);

    /* Extended Adv Report (subevt 0x0D) with Google Company ID (0x00e0) and no local name. */
    struct gbt_hci_event ev3;
    memset(&ev3, 0, sizeof(ev3));
    ev3.evt_code = GBT_HCI_EVT_LE_META;
    const uint8_t p3[] = {
        0x0du, 0x01u,
        0x13u, 0x00u,
        0x01u,
        0xaa, 0xbb, 0xcc, 0x11, 0x22, 0x33,
        0x01u, 0x00u, 0x00u, 0x7fu,
        (uint8_t)(int8_t)-67,
        0x00u, 0x00u, 0x00u, 0,0,0,0,0,0,
        6u,
        5u, 0xffu, 0xe0u, 0x00u, 0x01u, 0x02u
    };
    ev3.plen = (uint8_t)sizeof(p3);
    memcpy(ev3.payload, p3, sizeof(p3));
    assert(gbt_hci_parse_le_adv_report(&ev3, &sr) == GBT_HCI_OK);
    assert(sr.unique_count == 2u && sr.devs[1].has_mfg == 1u && sr.devs[1].mfg_company_id == 0x00e0u);
    assert(sr.devs[1].has_name == 0u && sr.devs[1].last_rssi == -67);

    /* End-to-end bring-up with enable_ibs_after_resync=1 & read_le_features=1. */
    reset_hw();
    gbt_ibs_reset(&g_ibs, 0u);
    assert(gbt_uart_init_fifo(&uart_io, &g_uart, 115200u, 1u) == GBT_UART_OK);
    struct gbt_qca_bringup_cfg cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.cmd_timeout_us = 2000u;
    cfg.resync_attempts = 2u;
    cfg.read_local_ver = 1u;
    cfg.read_bd_addr = 1u;
    cfg.read_le_buf_size = 1u;
    cfg.read_le_features = 1u;
    cfg.enable_ibs_after_resync = 1u;
    cfg.wcn7850_cc_mode = 1u;
    struct gbt_qca_state st;
    assert(gbt_qca_bringup(&hci_io, &cfg, &st) == GBT_HCI_OK);
    assert(g_ibs.enabled == 1u);
    assert(st.has_le_features == 1u && st.le_local_features == 0x0000000050007921ULL);
    assert(gbt_uart_shutdown(&uart_io, &g_uart) == GBT_UART_OK);
    gbt_ibs_reset(&g_ibs, 0u);
}

/* --- Suite 20: Wave 10B UART rx_unget Ordering & Stash Capacity Bounds --- */
static void test_wave10b_uart_rx_unget_and_stash_bounds(void)
{
    reset_hw();
    assert(gbt_uart_init_fifo(&uart_io, &g_uart, 115200u, 1u) == GBT_UART_OK);

    /* Push a 4-byte word, read 1 byte (3 bytes land in rx_stash), unget byte 0 -> order intact! */
    const uint8_t seq[4] = { 0x04u, 0x3eu, 0x1du, 0x02u };
    rx_push(seq, sizeof(seq));
    uint8_t b = 0u;
    size_t got = 0u;
    assert(gbt_uart_rx_poll(&uart_io, &g_uart, &b, 1u, &got) == GBT_UART_OK);
    assert(got == 1u && b == 0x04u && g_uart.rx_stash_len == 3u && g_uart.rx_bytes == 1u);
    assert(gbt_uart_rx_unget(&g_uart, b) == GBT_UART_OK);
    assert(g_uart.rx_stash_len == 4u && g_uart.rx_bytes == 0u);

    uint8_t out[4];
    assert(gbt_uart_rx_exact(&uart_io, &g_uart, out, sizeof(out), 1000u) == GBT_UART_OK);
    assert(memcmp(out, seq, sizeof(seq)) == 0 && g_uart.rx_bytes == 4u);

    /* Fill stash to exact GBT_UART_RX_STASH_CAP (8) and verify 9th unget returns GBT_UART_BUSY! */
    for (unsigned i = 0u; i < GBT_UART_RX_STASH_CAP; i++)
        assert(gbt_uart_rx_unget(&g_uart, (uint8_t)(0xa0u + i)) == GBT_UART_OK);
    assert(gbt_uart_rx_unget(&g_uart, 0xffu) == GBT_UART_BUSY);
    uint8_t popped[GBT_UART_RX_STASH_CAP];
    assert(gbt_uart_rx_exact(&uart_io, &g_uart, popped, sizeof(popped), 1000u) == GBT_UART_OK);
    /* LIFO unget order: last unget (0xa7) pops first. */
    for (unsigned i = 0u; i < GBT_UART_RX_STASH_CAP; i++)
        assert(popped[i] == (uint8_t)(0xa0u + (GBT_UART_RX_STASH_CAP - 1u - i)));

    assert(gbt_uart_shutdown(&uart_io, &g_uart) == GBT_UART_OK);
    assert(gbt_uart_rx_unget(&g_uart, 0x00u) == GBT_UART_ARGUMENT);
}

/* --- Suite 21: Wave 11B BLE 5.0/5.4 Extended Scan (0x2041/0x2042, Multi-Report 0x0D, PHY, IBS) --- */
static void test_wave11b_ble_ext_scan_multi_report_phy_and_ibs(void)
{
    reset_hw();
    gbt_ibs_reset(&g_ibs, 1u);
    assert(gbt_uart_init_fifo(&uart_io, &g_uart, 115200u, 1u) == GBT_UART_OK);
    hw.peer_ibs_strict = 1u;
    hw.peer_ibs_rx_asleep = 1u;
    hw.peer_ibs_tx_asleep = 1u;
    hw.peer_ibs_retransmit_fd = 1u;
    rx_push_byte((uint8_t)GBT_IBS_SLEEP_IND);

    unsigned api_mode = (unsigned)GBT_LE_SCAN_API_NONE;
    struct gbt_ble_scan_result sr;
    uint8_t want_phys = (uint8_t)(GBT_BLE_PHY_1M_BIT | GBT_BLE_PHY_CODED_BIT);
    assert(gbt_hci_ble_ext_passive_scan(&hci_io, want_phys, 200u, 5000u,
                                        mock_now_us, &hw, &api_mode, &sr) == GBT_HCI_OK);
    assert(api_mode == (unsigned)GBT_LE_SCAN_API_EXTENDED);
    assert(sr.is_extended_scan == 1u && sr.used_phys == want_phys);
    assert(sr.scan_enable_ok == 1u && sr.scan_disable_ok == 1u && sr.scan_api_reset_done == 0u);
    assert(hw.peer_ext_scan_params_seen == 1u && hw.peer_ext_scan_en_seen == 1u &&
           hw.peer_ext_scan_dis_seen == 1u && hw.peer_ext_scan_last_phys == want_phys);
    assert(sr.total_reports == 3u && sr.ext_pdu_reports == 2u && sr.legacy_pdu_reports == 1u);
    assert(sr.unique_count == 3u && sr.invalid_events == 0u);

    /* Dev 0: True BLE 5.0 Extended PDU on 1M/2M PHY, SID=5, TxP=+4, Apple 0x004c, "Ace5-BLE54-2M". */
    assert(sr.devs[0].is_extended == 1u && sr.devs[0].ext_event_type == 0x0001u);
    assert(sr.devs[0].primary_phy == 1u && sr.devs[0].secondary_phy == 2u);
    assert(sr.devs[0].adv_sid == 5u && sr.devs[0].has_tx_power == 1u && sr.devs[0].tx_power == 4);
    assert(sr.devs[0].last_rssi == -51 && sr.devs[0].has_flags == 1u && sr.devs[0].ad_flags == 0x06u);
    assert(sr.devs[0].has_mfg == 1u && sr.devs[0].mfg_company_id == 0x004cu);
    assert(sr.devs[0].has_name == 1u && strcmp(sr.devs[0].name, "Ace5-BLE54-2M") == 0);

    /* Dev 1: Coded/Coded anonymous report with AD TX Power fallback (-8 dBm) & "LR-Coded". */
    assert(sr.devs[1].is_extended == 1u && sr.devs[1].ext_event_type == 0x0000u);
    assert(sr.devs[1].addr_type == 0xffu && sr.devs[1].primary_phy == 3u && sr.devs[1].secondary_phy == 3u);
    assert(sr.devs[1].adv_sid == 0x0au && sr.devs[1].has_tx_power == 1u && sr.devs[1].tx_power == -8);
    assert(sr.devs[1].last_rssi == -89 && strcmp(sr.devs[1].name, "LR-Coded") == 0);

    /* Dev 2: Legacy PDU wrapped in 0x0D report (0x0013), 1M/none, mfg=0x06a8, "midea". */
    assert(sr.devs[2].is_extended == 1u && sr.devs[2].ext_event_type == 0x0013u);
    assert(sr.devs[2].primary_phy == 1u && sr.devs[2].secondary_phy == 0u && sr.devs[2].adv_sid == 0xffu);
    assert(sr.devs[2].has_tx_power == 0u && sr.devs[2].mfg_company_id == 0x06a8u);
    assert(strcmp(sr.devs[2].name, "midea") == 0);

    /* IBS handshake verified cleanly end-to-end. */
    assert(g_ibs.rx_sleep_ind == 1u && g_ibs.tx_wake_ind >= 1u && g_ibs.rx_wake_ack >= 1u);
    assert(g_ibs.rx_wake_ind >= 1u && g_ibs.tx_wake_ack >= 1u && g_ibs.wake_timeouts == 0u);

    /* Coded PHY rejection falls back cleanly to LE 1M PHY only! */
    hw.peer_reject_coded_phy = 1u;
    hw.peer_ext_scan_params_seen = 0u;
    assert(gbt_hci_ble_ext_passive_scan(&hci_io, want_phys, 200u, 5000u,
                                        mock_now_us, &hw, &api_mode, &sr) == GBT_HCI_OK);
    assert(hw.peer_ext_scan_params_seen == 2u && sr.used_phys == (uint8_t)GBT_BLE_PHY_1M_BIT);

    /* Adversarial truncated multi-report 0x0D rejected safely without OOB read. */
    struct gbt_hci_event bad;
    memset(&bad, 0, sizeof(bad));
    bad.evt_code = (uint8_t)GBT_HCI_EVT_LE_META;
    bad.plen = 26u;
    bad.payload[0] = (uint8_t)GBT_LE_SUBEVT_EXT_ADV_REPORT;
    bad.payload[1] = 2u; /* claims 2 reports in 26 bytes -> 2nd report truncated */
    assert(gbt_hci_parse_le_adv_report(&bad, &sr) == GBT_HCI_PROTOCOL);
    assert(sr.invalid_events == 1u);

    assert(gbt_uart_shutdown(&uart_io, &g_uart) == GBT_UART_OK);
    gbt_ibs_reset(&g_ibs, 0u);
}

/* --- Suite 22: Wave 11B Legacy vs Extended LE Scan Mutual Exclusion & Auto-Reset --- */
static void test_wave11b_scan_api_mutual_exclusion_auto_reset(void)
{
    reset_hw();
    gbt_ibs_reset(&g_ibs, 1u);
    hw.peer_enforce_scan_mutex = 1u;
    assert(gbt_uart_init_fifo(&uart_io, &g_uart, 115200u, 1u) == GBT_UART_OK);

    unsigned api_mode = (unsigned)GBT_LE_SCAN_API_NONE;
    struct gbt_ble_scan_result sr;

    /* 1. Start with Legacy bt.scan -> locks controller into LEGACY mode (0 resets). */
    assert(gbt_hci_ble_passive_scan_ex(&hci_io, 200u, 5000u, mock_now_us, &hw, &api_mode, &sr) == GBT_HCI_OK);
    assert(api_mode == (unsigned)GBT_LE_SCAN_API_LEGACY && sr.scan_api_reset_done == 0u);
    assert(hw.peer_scan_api_locked == (unsigned)GBT_LE_SCAN_API_LEGACY && hw.peer_resets_seen == 0u);

    /* 2. Switch Legacy -> Extended via tracked api_mode -> proactive HCI_Reset avoids 0x0C! */
    assert(gbt_hci_ble_ext_passive_scan(&hci_io, (uint8_t)GBT_BLE_PHY_1M_BIT, 200u, 5000u,
                                        mock_now_us, &hw, &api_mode, &sr) == GBT_HCI_OK);
    assert(api_mode == (unsigned)GBT_LE_SCAN_API_EXTENDED && sr.scan_api_reset_done == 1u);
    assert(hw.peer_scan_api_locked == (unsigned)GBT_LE_SCAN_API_EXTENDED && hw.peer_resets_seen == 1u);

    /* 3. Switch Extended -> Legacy via UNTRACKED caller (NULL api_mode) -> hits real 0x0C,
     *    auto-issues HCI_Reset, retries 0x200B, and succeeds cleanly! */
    assert(gbt_hci_ble_passive_scan(&hci_io, 200u, 5000u, mock_now_us, &hw, &sr) == GBT_HCI_OK);
    assert(sr.scan_api_reset_done == 1u && sr.last_hci_status == GBT_HCI_STATUS_OK);
    assert(hw.peer_scan_api_locked == (unsigned)GBT_LE_SCAN_API_LEGACY && hw.peer_resets_seen == 2u);

    /* 4. Switch Legacy -> Extended via UNTRACKED caller (NULL api_mode) -> hits real 0x0C,
     *    auto-issues HCI_Reset, retries 0x2041, and succeeds cleanly! */
    assert(gbt_hci_ble_ext_passive_scan(&hci_io, (uint8_t)GBT_BLE_PHY_1M_BIT, 200u, 5000u,
                                        mock_now_us, &hw, NULL, &sr) == GBT_HCI_OK);
    assert(sr.scan_api_reset_done == 1u && sr.last_hci_status == GBT_HCI_STATUS_OK);
    assert(hw.peer_scan_api_locked == (unsigned)GBT_LE_SCAN_API_EXTENDED && hw.peer_resets_seen == 3u);

    assert(gbt_uart_shutdown(&uart_io, &g_uart) == GBT_UART_OK);
    gbt_ibs_reset(&g_ibs, 0u);
}

/* --- Suite 23: Wave 11B Classic BR/EDR Inquiry (0x0C45/0x0401/0x0402, 0x2F EIR, CVE-2020-36386) --- */
static void test_wave11b_bredr_classic_inquiry_eir_and_cancel(void)
{
    /* Part A: Full EIR Inquiry under strict bidirectional QCA IBS with 0xFE sitting in FIFO. */
    reset_hw();
    gbt_ibs_reset(&g_ibs, 1u);
    assert(gbt_uart_init_fifo(&uart_io, &g_uart, 115200u, 1u) == GBT_UART_OK);
    hw.peer_ibs_strict = 1u;
    hw.peer_ibs_rx_asleep = 1u;
    hw.peer_ibs_tx_asleep = 1u;
    hw.peer_ibs_retransmit_fd = 1u;
    rx_push_byte((uint8_t)GBT_IBS_SLEEP_IND);

    struct gbt_bredr_inq_result inq;
    assert(gbt_hci_bredr_inquiry(&hci_io, 3u, 0u, 5000u, mock_now_us, &hw, &inq) == GBT_HCI_OK);
    assert(hw.peer_inq_mode_seen == 1u && hw.peer_inq_mode == 2u && hw.peer_inq_start_seen == 1u);
    assert(hw.peer_inq_cancel_seen == 0u);
    assert(inq.inquiry_mode == 2u && inq.inquiry_length == 3u && inq.inquiry_started == 1u);
    assert(inq.inquiry_complete == 1u && inq.complete_status == 0u && inq.inquiry_canceled == 0u);
    assert(inq.total_reports == 4u && inq.eir_reports == 1u && inq.rssi_reports == 2u &&
           inq.std_reports == 1u && inq.unique_count == 3u && inq.invalid_events == 0u);

    /* Dev 0: WH-1000XM5 from 0x2F EIR, dup-updated by 0x22 RSSI (-47 -> -45), Sony 0x012d, TXP +4. */
    assert(inq.devs[0].cod == 0x240404u && inq.devs[0].has_eir == 1u && inq.devs[0].seen_count == 2u);
    assert(inq.devs[0].has_rssi == 1u && inq.devs[0].last_rssi == -45);
    assert(inq.devs[0].has_tx_power == 1u && inq.devs[0].tx_power == 4);
    assert(inq.devs[0].has_mfg == 1u && inq.devs[0].mfg_company_id == 0x012du);
    assert(inq.devs[0].has_name == 1u && strcmp(inq.devs[0].name, "WH-1000XM5") == 0);

    /* Dev 1: Phone from 0x22 RSSI, CoD 0x5a020c, RSSI -62. */
    assert(inq.devs[1].cod == 0x5a020cu && inq.devs[1].has_rssi == 1u && inq.devs[1].last_rssi == -62);
    assert(inq.devs[1].has_name == 0u);

    /* Dev 2: Peripheral from 0x02 standard Inquiry Result, CoD 0x002540, no RSSI. */
    assert(inq.devs[2].cod == 0x002540u && inq.devs[2].has_rssi == 0u);

    /* IBS counters verified clean. */
    assert(g_ibs.rx_sleep_ind == 1u && g_ibs.tx_wake_ind >= 1u && g_ibs.rx_wake_ack >= 1u);
    assert(g_ibs.rx_wake_ind >= 1u && g_ibs.tx_wake_ack >= 1u && g_ibs.wake_timeouts == 0u);

    /* Part B: Missing Inquiry Complete (0x01) -> bounded timeout triggers HCI_Inquiry_Cancel (0x0402)! */
    hw.peer_omit_inq_complete = 1u;
    hw.peer_reject_eir_mode = 1u; /* also tests mode 2 -> mode 1 fallback! */
    hw.peer_inq_cancel_seen = 0u;
    assert(gbt_hci_bredr_inquiry(&hci_io, 1u, 0u, 5000u, NULL, NULL, &inq) == GBT_HCI_OK);
    assert(inq.inquiry_mode == 1u && inq.inquiry_complete == 0u && inq.inquiry_canceled == 1u);
    assert(hw.peer_inq_cancel_seen == 1u && inq.unique_count == 3u);

    /* Part C: Concurrent Inquiry Complete race -> 0x0402 returns 0x0C Command Disallowed -> benign OK! */
    hw.peer_inq_cancel_disallowed = 1u;
    assert(gbt_hci_bredr_inquiry(&hci_io, 1u, 0u, 5000u, NULL, NULL, &inq) == GBT_HCI_OK);
    assert(inq.inquiry_complete == 1u && inq.inquiry_canceled == 0u);

    /* Part D: CVE-2020-36386 & malformed 0x02/0x22/0x2F bounds regression under ASan+UBSan! */
    struct gbt_hci_event bad;
    memset(&bad, 0, sizeof(bad));
    bad.evt_code = (uint8_t)GBT_HCI_EVT_EXT_INQ_RESULT;
    bad.plen = 10u; /* < 15 B minimum */
    bad.payload[0] = 1u;
    assert(gbt_hci_parse_bredr_inquiry_evt(&bad, &inq) == GBT_HCI_PROTOCOL);

    bad.plen = 255u;
    bad.payload[0] = 2u; /* 0x2F must have num_responses == 1 */
    assert(gbt_hci_parse_bredr_inquiry_evt(&bad, &inq) == GBT_HCI_PROTOCOL);

    bad.evt_code = (uint8_t)GBT_HCI_EVT_INQ_RESULT_RSSI;
    bad.plen = 15u;
    bad.payload[0] = 50u; /* 50 * 14 > 14 */
    assert(gbt_hci_parse_bredr_inquiry_evt(&bad, &inq) == GBT_HCI_PROTOCOL);

    bad.evt_code = (uint8_t)GBT_HCI_EVT_INQ_RESULT;
    bad.plen = 10u;
    bad.payload[0] = 2u; /* 2 * 14 > 9 */
    assert(gbt_hci_parse_bredr_inquiry_evt(&bad, &inq) == GBT_HCI_PROTOCOL);
    assert(inq.invalid_events == 4u);

    assert(gbt_uart_shutdown(&uart_io, &g_uart) == GBT_UART_OK);
    gbt_ibs_reset(&g_ibs, 0u);
}

/* --- Suite 24: Wave 12C H4 Shim Broadcom Vendor Filter & Arbitrary-Split Framing --- */
static void test_wave12c_h4_shim_broadcom_vendor_and_split_framing(void)
{
    reset_hw();
    gbt_ibs_reset(&g_ibs, 1u);
    assert(gbt_uart_init_fifo(&uart_io, &g_uart, 115200u, 1u) == GBT_UART_OK);

    static struct gbt_h4_shim shim;
    gbt_h4_shim_init(&shim, 0u, 1u); /* passthrough_reset = 0 first */
    hw.wire_tx_len = 0u;

    /* Feed Broadcom/Apple vendor init commands byte-by-byte to stress split H4 TX assembly! */
    const uint8_t cmds[][20] = {
        { 4u,  0x01u, 0x2eu, 0xfcu, 0x00u },                                  /* 0xFC2E Download Minidriver */
        { 10u, 0x01u, 0x4cu, 0xfcu, 0x06u, 0,0,0,0, 0xaa, 0xbb },             /* 0xFC4C Write RAM */
        { 8u,  0x01u, 0x4eu, 0xfcu, 0x04u, 0,0,0,0 },                         /* 0xFC4E Launch RAM */
        { 10u, 0x01u, 0x18u, 0xfcu, 0x06u, 0,0, 0xc0,0xc6,0x2d,0x00 },        /* 0xFC18 Baud 3 Mbps */
        { 16u, 0x01u, 0x27u, 0xfcu, 0x0cu, 1,2,2,1,1,0,1,0,0,0,0,0 },         /* 0xFC27 Sleepmode */
        { 9u,  0x01u, 0x1cu, 0xfcu, 0x05u, 0,1,0,0,0 },                       /* 0xFC1C SCO PCM */
        { 4u,  0x01u, 0x79u, 0xfcu, 0x00u },                                  /* 0xFC79 Read Verbose Cfg */
        { 10u, 0x01u, 0x01u, 0xfcu, 0x06u, 0x11,0x22,0x33,0x44,0x55,0x02 },   /* 0xFC01 Write BD_ADDR */
        { 5u,  0x01u, 0x01u, 0xfdu, 0x01u, 0x01u },                           /* 0xFD01 Apple vendor ext */
        { 4u,  0x01u, 0x03u, 0x0cu, 0x00u }                                   /* 0x0C03 synthetic HCI_Reset */
    };
    const uint16_t exp_ops[10] = {
        0xfc2eu, 0xfc4cu, 0xfc4eu, 0xfc18u, 0xfc27u, 0xfc1cu, 0xfc79u, 0xfc01u, 0xfd01u, 0x0c03u
    };
    for (unsigned c = 0u; c < 10u; c++) {
        size_t clen = cmds[c][0];
        for (size_t i = 0u; i < clen; i++)
            assert(gbt_h4_shim_host_write(&shim, &hci_io, &cmds[c][1u + i], 1u, 5000u) == GBT_HCI_OK);
        uint8_t rf[32];
        size_t rlen = 0u;
        assert(gbt_h4_shim_read_host_frame(&shim, NULL, rf, sizeof(rf), &rlen, 5000u) == GBT_HCI_OK);
        assert(rf[0] == (uint8_t)GBT_H4_EVT && rf[1] == (uint8_t)GBT_HCI_EVT_CMD_COMPLETE);
        assert(gbt_le16(rf + 4u) == exp_ops[c] && rf[6] == GBT_HCI_STATUS_OK);
        assert(rlen == (exp_ops[c] == 0xfc79u ? 13u : 7u));
    }
    /* ZERO bytes must have hit WCN7850 UART for all 9 Broadcom/Apple cmds + synthetic reset! */
    assert(hw.wire_tx_len == 0u);
    assert(shim.stats.vendor_intercepted == 9u && shim.stats.resets_synthesized == 1u);
    assert(shim.stats.cmd_forwarded == 0u && shim.stats.last_host_baud == 3000000u);
    assert(shim.has_bdaddr_override == 1u && shim.stats.bdaddr_writes == 1u);

    /* Invalid 0xFC01 (all-zeros MAC or wrong length) returns status 0x12 Invalid Params! */
    uint8_t bad_mac[6] = { 0, 0, 0, 0, 0, 0 };
    uint8_t rf[32];
    size_t rlen = 0u;
    assert(gbt_h4_shim_xchg_cmd(&shim, &hci_io, (uint16_t)GBT_BCM_OP_WRITE_BD_ADDR,
                                bad_mac, sizeof(bad_mac), rf, sizeof(rf), &rlen, 5000u) == GBT_HCI_OK);
    assert(rlen == 7u && rf[6] == (uint8_t)GBT_HCI_STATUS_INVALID_PARAMS);

    /* With passthrough_reset = 1, 0x0C03 forwards cleanly to WCN7850! */
    shim.passthrough_reset = 1u;
    assert(gbt_h4_shim_xchg_cmd(&shim, &hci_io, (uint16_t)GBT_HCI_OP_RESET,
                                NULL, 0u, rf, sizeof(rf), &rlen, 5000u) == GBT_HCI_OK);
    assert(rlen == 7u && rf[6] == GBT_HCI_STATUS_OK);
    assert(shim.stats.resets_forwarded == 1u && hw.peer_resets_seen == 1u);

    assert(gbt_uart_shutdown(&uart_io, &g_uart) == GBT_UART_OK);
    gbt_ibs_reset(&g_ibs, 0u);
}

/* --- Suite 25: Wave 12C BD_ADDR Placeholder Rewrite, IBS Strip & Binary ACL Pass-Through --- */
static void test_wave12c_h4_shim_bdaddr_rewrite_ibs_strip_and_acl(void)
{
    reset_hw();
    gbt_ibs_reset(&g_ibs, 1u);
    assert(gbt_uart_init_fifo(&uart_io, &g_uart, 115200u, 1u) == GBT_UART_OK);

    static struct gbt_h4_shim shim;
    gbt_h4_shim_init(&shim, 1u, 1u);
    uint8_t resp[64];
    size_t rlen = 0u;
    const uint8_t exp_default_mac[6] = { 0x02u, 0x4cu, 0x55u, 0x49u, 0x47u, 0x02u };

    /* 1. Stock Ace 5 WCN7850 placeholder 00:00:00:00:5a:ad (wire: ad 5a 00 00 00 00) -> rewritten! */
    const uint8_t wcn_placeholder[6] = { 0xadu, 0x5au, 0x00u, 0x00u, 0x00u, 0x00u };
    memcpy(hw.peer_bdaddr, wcn_placeholder, 6u);
    assert(gbt_h4_shim_xchg_cmd(&shim, &hci_io, (uint16_t)GBT_HCI_OP_READ_BD_ADDR,
                                NULL, 0u, resp, sizeof(resp), &rlen, 5000u) == GBT_HCI_OK);
    assert(rlen == 13u && memcmp(resp + 7u, exp_default_mac, 6u) == 0);
    assert(shim.stats.bdaddr_rewritten == 1u);

    /* 2. All-zeros controller MAC -> rewritten to default valid MAC! */
    memset(hw.peer_bdaddr, 0, 6u);
    assert(gbt_h4_shim_xchg_cmd(&shim, &hci_io, (uint16_t)GBT_HCI_OP_READ_BD_ADDR,
                                NULL, 0u, resp, sizeof(resp), &rlen, 5000u) == GBT_HCI_OK);
    assert(rlen == 13u && memcmp(resp + 7u, exp_default_mac, 6u) == 0);
    assert(shim.stats.bdaddr_rewritten == 2u);

    /* 3. Real non-placeholder factory MAC -> preserved UNTOUCHED! */
    const uint8_t factory_mac[6] = { 0x33u, 0x22u, 0x11u, 0xf0u, 0xc3u, 0xa4u };
    memcpy(hw.peer_bdaddr, factory_mac, 6u);
    assert(gbt_h4_shim_xchg_cmd(&shim, &hci_io, (uint16_t)GBT_HCI_OP_READ_BD_ADDR,
                                NULL, 0u, resp, sizeof(resp), &rlen, 5000u) == GBT_HCI_OK);
    assert(rlen == 13u && memcmp(resp + 7u, factory_mac, 6u) == 0);
    assert(shim.stats.bdaddr_rewritten == 2u);

    /* 4. Host 0xFC01 MAC override takes priority over factory MAC! */
    const uint8_t custom_mac[6] = { 0x99u, 0x88u, 0x77u, 0x66u, 0x55u, 0x02u };
    assert(gbt_h4_shim_xchg_cmd(&shim, &hci_io, (uint16_t)GBT_BCM_OP_WRITE_BD_ADDR,
                                custom_mac, 6u, resp, sizeof(resp), &rlen, 5000u) == GBT_HCI_OK);
    assert(gbt_h4_shim_xchg_cmd(&shim, &hci_io, (uint16_t)GBT_HCI_OP_READ_BD_ADDR,
                                NULL, 0u, resp, sizeof(resp), &rlen, 5000u) == GBT_HCI_OK);
    assert(rlen == 13u && memcmp(resp + 7u, custom_mac, 6u) == 0);
    assert(shim.stats.bdaddr_rewritten == 3u);

    /* 5. Strict bidirectional IBS + binary ACL payload containing 0xFC/0xFD/0xFE!
     *    Boundary 0xFE/0xFD MUST be stripped while in-frame 0xFC/0xFD/0xFE stay bit-identical! */
    hw.peer_ibs_strict = 1u;
    hw.peer_ibs_rx_asleep = 1u;
    hw.peer_ibs_tx_asleep = 1u;
    hw.peer_ibs_retransmit_fd = 1u;
    hw.peer_acl_echo = 1u;
    rx_push_byte((uint8_t)GBT_IBS_SLEEP_IND);

    const uint8_t acl_pkt[11] = {
        (uint8_t)GBT_H4_ACL, 0x40u, 0x20u, 0x06u, 0x00u,
        0xfcu, 0xfdu, 0xfeu, 0x01u, 0x02u, 0x03u
    };
    assert(gbt_h4_shim_host_write(&shim, &hci_io, acl_pkt, sizeof(acl_pkt), 5000u) == GBT_HCI_OK);
    assert(hw.peer_acl_rx_count == 1u && hw.peer_acl_last_len == sizeof(acl_pkt));
    assert(shim.stats.acl_tx_forwarded == 1u);

    uint8_t acl_rx[32];
    size_t acl_rx_len = 0u;
    assert(gbt_h4_shim_read_host_frame(&shim, &hci_io, acl_rx, sizeof(acl_rx), &acl_rx_len, 5000u) == GBT_HCI_OK);
    assert(acl_rx_len == sizeof(acl_pkt) && memcmp(acl_rx, acl_pkt, sizeof(acl_pkt)) == 0);
    assert(shim.stats.acl_rx_forwarded == 1u && shim.stats.ibs_bytes_stripped >= 1u);
    assert(g_ibs.tx_wake_ind >= 1u && g_ibs.rx_wake_ack >= 1u && g_ibs.tx_wake_ack >= 1u);

    /* Non-blocking poll helper also drains queued SCO/EVT with IBS stripping cleanly. */
    const uint8_t sco_pkt[6] = { (uint8_t)GBT_H4_SCO, 0x01u, 0x00u, 0x02u, 0xabu, 0xcdu };
    assert(gbt_h4_shim_host_write(&shim, &hci_io, sco_pkt, sizeof(sco_pkt), 5000u) == GBT_HCI_OK);
    assert(hw.peer_sco_rx_count == 1u && shim.stats.sco_tx_forwarded == 1u);

    rx_push_byte((uint8_t)GBT_IBS_SLEEP_IND);
    rx_push(acl_pkt, sizeof(acl_pkt));
    size_t consumed = 0u;
    assert(gbt_h4_shim_poll_ctrl_rx(&shim, &hci_io, 64u, 5000u, &consumed) == GBT_HCI_OK);
    assert(consumed == 1u + sizeof(acl_pkt) && gbt_h4_shim_rx_available(&shim) == sizeof(acl_pkt));
    assert(gbt_h4_shim_read_host_frame(&shim, NULL, acl_rx, sizeof(acl_rx), &acl_rx_len, 5000u) == GBT_HCI_OK);
    assert(acl_rx_len == sizeof(acl_pkt) && memcmp(acl_rx, acl_pkt, sizeof(acl_pkt)) == 0);

    assert(gbt_uart_shutdown(&uart_io, &g_uart) == GBT_UART_OK);
    gbt_ibs_reset(&g_ibs, 0u);
}

/* --- Suite 26: Wave 12C Adversarial Oversize Drops, Resync & All-or-Nothing Ring Bounds --- */
static void test_wave12c_h4_shim_malformed_oversize_and_ring_bounds(void)
{
    static struct gbt_h4_shim shim;
    gbt_h4_shim_init(&shim, 0u, 1u);

    /* 1. TX bad packet types + oversized ACL (dlen=1500 > 1024) resync cleanly to next command! */
    const uint8_t junk[3] = { 0x00u, 0xfeu, 0xffu };
    assert(gbt_h4_shim_host_write(&shim, NULL, junk, sizeof(junk), 1000u) == GBT_HCI_OK);
    assert(shim.stats.tx_bad_type_drops == 3u);

    uint8_t big_acl_hdr[5] = { (uint8_t)GBT_H4_ACL, 0x40u, 0x00u, 0xdcu, 0x05u }; /* dlen = 1500 */
    assert(gbt_h4_shim_host_write(&shim, NULL, big_acl_hdr, sizeof(big_acl_hdr), 1000u) == GBT_HCI_OK);
    assert(shim.stats.tx_oversize_drops == 1u && shim.tx_drop_remaining == 1500u);
    uint8_t dummy[100];
    memset(dummy, 0x01u, sizeof(dummy)); /* full of fake 0x01 H4 CMD indicators! */
    for (unsigned k = 0u; k < 15u; k++)
        assert(gbt_h4_shim_host_write(&shim, NULL, dummy, sizeof(dummy), 1000u) == GBT_HCI_OK);
    assert(shim.tx_drop_remaining == 0u && shim.stats.vendor_intercepted == 0u);

    /* Exact next byte is a valid 0xFC2E command -> parsed cleanly! */
    const uint8_t valid_cmd[4] = { 0x01u, 0x2eu, 0xfcu, 0x00u };
    assert(gbt_h4_shim_host_write(&shim, NULL, valid_cmd, sizeof(valid_cmd), 1000u) == GBT_HCI_OK);
    assert(shim.stats.vendor_intercepted == 1u && gbt_h4_shim_rx_available(&shim) == 7u);
    uint8_t rf[16];
    size_t rlen = 0u;
    assert(gbt_h4_shim_read_host_frame(&shim, NULL, rf, sizeof(rf), &rlen, 1000u) == GBT_HCI_OK);
    assert(rlen == 7u && gbt_le16(rf + 4u) == 0xfc2eu);

    /* 2. RX bad packet type + oversized ACL (dlen=1200 > 1024) resync cleanly to next 0x04 event! */
    assert(gbt_h4_shim_feed_ctrl_byte(&shim, NULL, 0x55u, 1000u) == GBT_HCI_OK);
    assert(shim.stats.rx_bad_type_drops == 1u);
    const uint8_t rx_big_hdr[5] = { (uint8_t)GBT_H4_ACL, 0x01u, 0x00u, 0xb0u, 0x04u }; /* dlen = 1200 */
    for (unsigned i = 0u; i < 5u; i++)
        assert(gbt_h4_shim_feed_ctrl_byte(&shim, NULL, rx_big_hdr[i], 1000u) == GBT_HCI_OK);
    assert(shim.stats.rx_oversize_drops == 1u && shim.rx_drop_remaining == 1200u);
    for (unsigned i = 0u; i < 1200u; i++)
        assert(gbt_h4_shim_feed_ctrl_byte(&shim, NULL, 0x04u, 1000u) == GBT_HCI_OK);
    assert(shim.rx_drop_remaining == 0u && gbt_h4_shim_rx_available(&shim) == 0u);

    const uint8_t ok_evt[7] = { 0x04u, 0x0eu, 0x04u, 0x01u, 0x03u, 0x0cu, 0x00u };
    for (unsigned i = 0u; i < sizeof(ok_evt); i++)
        assert(gbt_h4_shim_feed_ctrl_byte(&shim, NULL, ok_evt[i], 1000u) == GBT_HCI_OK);
    assert(gbt_h4_shim_read_host_frame(&shim, NULL, rf, sizeof(rf), &rlen, 1000u) == GBT_HCI_OK);
    assert(rlen == 7u && memcmp(rf, ok_evt, 7u) == 0);

    /* 3. Host RX ring full (4096 B) -> drops whole frame atomically (zero torn bytes!). */
    uint8_t fill_evt[200];
    fill_evt[0] = 0x04u; fill_evt[1] = 0xffu; fill_evt[2] = 197u;
    memset(fill_evt + 3u, 0x5au, 197u);
    for (unsigned k = 0u; k < 20u; k++) /* 20 * 200 = 4000 B fits */
        assert(gbt_h4_shim_ring_push_frame(&shim, fill_evt, sizeof(fill_evt)) == GBT_HCI_OK);
    assert(gbt_h4_shim_rx_available(&shim) == 4000u && shim.stats.rx_ring_drops == 0u);
    /* 21st frame needs 200 B > 96 B free -> rejected atomically; ring stays at exact 4000 B! */
    assert(gbt_h4_shim_ring_push_frame(&shim, fill_evt, sizeof(fill_evt)) == GBT_HCI_BUFFER);
    assert(gbt_h4_shim_rx_available(&shim) == 4000u && shim.stats.rx_ring_drops == 1u);
}

/* --- Suite 27: Wave 12C Live-Mock 9-Step iOS 16 bluetoothd/BlueTool Selftest + Silent-Sleep --- */
static void test_wave12c_h4_shim_live_ios16_selftest_with_strict_ibs(void)
{
    reset_hw();
    gbt_ibs_reset(&g_ibs, 1u);
    assert(gbt_uart_init_fifo(&uart_io, &g_uart, 115200u, 1u) == GBT_UART_OK);

    /* Exact live Ace 5 WCN7850 conditions: placeholder MAC 00:00:00:00:5a:ad + strict IBS + 0xFE. */
    const uint8_t wcn_placeholder[6] = { 0xadu, 0x5au, 0x00u, 0x00u, 0x00u, 0x00u };
    memcpy(hw.peer_bdaddr, wcn_placeholder, 6u);
    hw.peer_ibs_strict = 1u;
    hw.peer_ibs_rx_asleep = 1u;
    hw.peer_ibs_tx_asleep = 1u;
    hw.peer_ibs_retransmit_fd = 1u;
    rx_push_byte((uint8_t)GBT_IBS_SLEEP_IND);

    static struct gbt_h4_shim shim;
    struct gbt_h4_shim_selftest_res res;
    assert(gbt_h4_shim_run_ios16_selftest(&shim, &hci_io, 5000u, &res) == GBT_HCI_OK);
    assert(res.steps_passed == 9u && res.steps_total == 9u && res.failed_step == 0u);
    assert(shim.stats.vendor_intercepted == 5u); /* FC2E, FC18, FC27, FC79, FC01 */
    assert(shim.stats.cmd_forwarded == 4u && shim.stats.resets_forwarded == 1u);
    assert(shim.stats.evt_forwarded == 4u && shim.stats.bdaddr_rewritten == 1u);
    assert(shim.stats.ibs_bytes_stripped >= 1u && shim.stats.last_host_baud == 3000000u);
    assert(res.has_local_ver == 1u && res.local_ver.hci_ver == 0x0du && res.local_ver.manufacturer == 0x001du);
    assert(res.has_bdaddr == 1u);
    const uint8_t exp_mac[6] = { 0x02u, 0x4cu, 0x55u, 0x49u, 0x47u, 0x02u };
    assert(memcmp(res.bdaddr, exp_mac, 6u) == 0);
    assert(res.has_le_features == 1u && res.le_local_features == 0x0000000050007921ULL);
    assert(g_ibs.rx_sleep_ind == 1u && g_ibs.tx_wake_ind >= 1u && g_ibs.rx_wake_ack >= 1u);
    assert(g_ibs.rx_wake_ind >= 1u && g_ibs.tx_wake_ack >= 1u && g_ibs.wake_timeouts == 0u);

    /* Silent peer sleep inside gbt_h4_shim_xchg_cmd() -> automatic 1-time forced-wake retry! */
    hw.peer_ibs_rx_asleep = 1u;
    hw.peer_ibs_tx_asleep = 1u;
    g_ibs.peer_rx_asleep = 0u; /* host unaware */
    uint32_t prev_ret = g_ibs.cmd_wake_retries;
    uint8_t rf[32];
    size_t rlen = 0u;
    assert(gbt_h4_shim_xchg_cmd(&shim, &hci_io, (uint16_t)GBT_HCI_OP_READ_BD_ADDR,
                                NULL, 0u, rf, sizeof(rf), &rlen, 5000u) == GBT_HCI_OK);
    assert(rlen == 13u && memcmp(rf + 7u, exp_mac, 6u) == 0);
    assert(g_ibs.cmd_wake_retries == prev_ret + 1u);

    assert(gbt_uart_shutdown(&uart_io, &g_uart) == GBT_UART_OK);
    gbt_ibs_reset(&g_ibs, 0u);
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
    test_wave8e_gbfwpk1_pack_and_macho_segment();
    test_wave8e_bulk_rampatch_nvm_and_hci_info();
    test_wave8e_passive_ble_scan_and_adv_parser();
    test_wave8e_rx_overflow_tracking();
    test_wave10b_ibs_sleep_wake_and_rx_fifo_1_48_regression();
    test_wave10b_ble_ad_flags_mfg_and_le_features();
    test_wave10b_uart_rx_unget_and_stash_bounds();
    test_wave11b_ble_ext_scan_multi_report_phy_and_ibs();
    test_wave11b_scan_api_mutual_exclusion_auto_reset();
    test_wave11b_bredr_classic_inquiry_eir_and_cancel();
    test_wave12c_h4_shim_broadcom_vendor_and_split_framing();
    test_wave12c_h4_shim_bdaddr_rewrite_ibs_strip_and_acl();
    test_wave12c_h4_shim_malformed_oversize_and_ring_bounds();
    test_wave12c_h4_shim_live_ios16_selftest_with_strict_ibs();
    printf("ios16_bt_hci: all 27 suites passed\n");
    return 0;
}
