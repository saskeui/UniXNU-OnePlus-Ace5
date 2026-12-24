/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Ace 5 (giulia / SM8650): Freestanding Broadcom-to-WCN7850 HCI H4 Translation Shim.
 *
 * Bridges a pure H4 byte stream (such as iOS 16 bluetoothd / BlueTool over
 * /dev/cu.bluetooth) onto the live WCN7850 3.2 Mbps QUPv3 GENI HS-UART + QCA IBS
 * transport without exposing Qualcomm IBS control bytes (0xFE/0xFD/0xFC) or
 * letting Broadcom-specific vendor init opcodes (0xFCxx/0xFDxx) disturb WCN7850:
 *   - Host -> Controller (H4 TX framing & filter):
 *       * Parses framed H4 0x01 (CMD), 0x02 (ACL), 0x03 (SCO) with strict bounds.
 *       * Intercepts Broadcom/Apple vendor commands (OGF 0x3F: 0xFC00..0xFFFF,
 *         including 0xFC2E/0xFC4C/0xFC4E firmware, 0xFC18 baud, 0xFC27 sleep,
 *         0xFC01 Write BD_ADDR, 0xFC1C SCO PCM, 0xFC79 Read Verbose Config) and
 *         synthesizes spec-compliant 0x04 0x0E Command Complete (status=0x00).
 *       * Handles HCI_Reset (0x0C03) cleanly (forwards via IBS by default, keeping
 *         WCN7850 3.2 Mbps + rampatch + IBS intact, or synthesizes if configured).
 *       * Forwards all standard BT 5.4 HCI commands (OGF 0x01..0x08) and ACL/SCO
 *         frames through bidirectional QCA IBS wake (0xFD -> 0xFC) to WCN7850.
 *   - Controller -> Host (IBS-stripping H4 RX framer):
 *       * Strips QCA IBS bytes (0xFE/0xFD/0xFC) at packet boundaries and replies
 *         0xFC to controller 0xFD wakes transparently; preserves 0xFC..0xFE inside
 *         H4 packet payloads bit-identically.
 *       * Optionally rewrites placeholder WCN7850 BD_ADDR (00:00:00:00:5a:ad or
 *         all-00s) or applies host 0xFC01 override on Read_BD_ADDR (0x1009) CC so
 *         iOS 16 bluetoothd always receives a valid non-zero unicast MAC.
 *       * Enqueues complete H4 frames all-or-nothing into a fixed 4 KiB RX ring.
 *
 * Pure freestanding C11/C++14, integer-only (-mgeneral-regs-only safe, FP_ARITH==0),
 * zero kernel headers, zero dynamic allocation.
 */
#ifndef GIULIA_BT_H4_SHIM_H
#define GIULIA_BT_H4_SHIM_H
#include <stdint.h>
#include <stddef.h>
#ifndef GIULIA_BT_HCI_QCA_H
#include "giulia_bt_hci_qca.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Broadcom / Apple bluetoothd vendor opcodes (OGF 0x3F = 0xFC00..0xFFFF). */
#define GBT_BCM_OP_WRITE_BD_ADDR          0xfc01u
#define GBT_BCM_OP_UPDATE_UART_BAUD       0xfc18u
#define GBT_BCM_OP_WRITE_SCO_PCM          0xfc1cu
#define GBT_BCM_OP_SET_SLEEPMODE_PARAM    0xfc27u
#define GBT_BCM_OP_DOWNLOAD_MINIDRIVER    0xfc2eu
#define GBT_BCM_OP_WRITE_RAM              0xfc4cu
#define GBT_BCM_OP_LAUNCH_RAM             0xfc4eu
#define GBT_BCM_OP_READ_VERBOSE_CFG       0xfc79u

#define GBT_HCI_STATUS_INVALID_PARAMS     0x12u
#define GBT_H4_SHIM_MAX_ACL_PAYLOAD       1024u
#define GBT_H4_SHIM_MAX_PKT               (5u + GBT_H4_SHIM_MAX_ACL_PAYLOAD) /* 1029 */
#define GBT_H4_SHIM_RX_RING_CAP           4096u /* power of 2 */
#define GBT_H4_SHIM_RX_RING_MASK          (GBT_H4_SHIM_RX_RING_CAP - 1u)

struct gbt_h4_shim_stats {
    uint32_t cmd_forwarded;
    uint32_t acl_tx_forwarded;
    uint32_t sco_tx_forwarded;
    uint32_t vendor_intercepted;
    uint32_t resets_forwarded;
    uint32_t resets_synthesized;
    uint32_t bdaddr_writes;
    uint32_t bdaddr_rewritten;
    uint32_t evt_forwarded;
    uint32_t acl_rx_forwarded;
    uint32_t sco_rx_forwarded;
    uint32_t ibs_bytes_stripped;
    uint32_t tx_bad_type_drops;
    uint32_t tx_oversize_drops;
    uint32_t rx_bad_type_drops;
    uint32_t rx_oversize_drops;
    uint32_t rx_ring_drops;
    uint32_t tx_io_errors;
    uint32_t last_host_baud;
    uint16_t last_vendor_opcode;
    uint16_t reserved;
};

struct gbt_h4_shim {
    unsigned passthrough_reset;          /* 1: forward 0x0C03 via IBS; 0: synthesize locally */
    unsigned rewrite_placeholder_bdaddr; /* 1: replace 00:00:00:00:5a:ad / all-00s on 0x1009 */
    unsigned has_bdaddr_override;
    uint8_t  bdaddr_override[6];         /* HCI wire order (LSB first) */
    uint8_t  default_bdaddr[6];          /* default 02:47:49:55:4c:02 -> wire 02 4c 55 49 47 02 */

    /* Host -> Controller H4 packet assembly state. */
    uint8_t  tx_buf[GBT_H4_SHIM_MAX_PKT];
    size_t   tx_pos;
    size_t   tx_hdr_len;
    size_t   tx_expect;
    size_t   tx_drop_remaining;

    /* Controller -> Host H4 packet assembly state (post-IBS strip). */
    uint8_t  rx_pkt[GBT_H4_SHIM_MAX_PKT];
    size_t   rx_pos;
    size_t   rx_hdr_len;
    size_t   rx_expect;
    size_t   rx_drop_remaining;

    /* Pure H4 Controller -> Host RX ring buffer (0x04 EVT + 0x02 ACL + 0x03 SCO only). */
    uint8_t  host_rx_ring[GBT_H4_SHIM_RX_RING_CAP];
    uint32_t ring_head;
    uint32_t ring_tail;

    struct gbt_h4_shim_stats stats;
};

static inline void gbt_h4_shim_init(struct gbt_h4_shim *s,
    unsigned passthrough_reset, unsigned rewrite_placeholder_bdaddr)
{
    if (!s) return;
    gbt_hci_zero(s, sizeof(*s));
    s->passthrough_reset = passthrough_reset ? 1u : 0u;
    s->rewrite_placeholder_bdaddr = rewrite_placeholder_bdaddr ? 1u : 0u;
    /* Locally-administered unicast Ace 5 MAC 02:47:49:55:4C:02 ("GIUL"), wire LSB-first. */
    s->default_bdaddr[0] = 0x02u;
    s->default_bdaddr[1] = 0x4cu;
    s->default_bdaddr[2] = 0x55u;
    s->default_bdaddr[3] = 0x49u;
    s->default_bdaddr[4] = 0x47u;
    s->default_bdaddr[5] = 0x02u;
}

static inline uint32_t gbt_h4_shim_rx_available(const struct gbt_h4_shim *s)
{
    if (!s) return 0u;
    return s->ring_tail - s->ring_head;
}

static inline uint32_t gbt_h4_shim_rx_free(const struct gbt_h4_shim *s)
{
    if (!s) return 0u;
    return (uint32_t)GBT_H4_SHIM_RX_RING_CAP - (s->ring_tail - s->ring_head);
}

/* All-or-nothing frame enqueue into host_rx_ring so host never sees a torn H4 frame. */
static inline int gbt_h4_shim_ring_push_frame(struct gbt_h4_shim *s,
    const uint8_t *frame, size_t len)
{
    if (!s || !frame || len == 0u) return GBT_HCI_ARGUMENT;
    if (len > (size_t)gbt_h4_shim_rx_free(s)) {
        s->stats.rx_ring_drops++;
        return GBT_HCI_BUFFER;
    }
    for (size_t i = 0u; i < len; i++) {
        s->host_rx_ring[s->ring_tail & (uint32_t)GBT_H4_SHIM_RX_RING_MASK] = frame[i];
        s->ring_tail++;
    }
    return GBT_HCI_OK;
}

/* Read up to cap pure H4 bytes queued for the host (bluetoothd / BlueTool). */
static inline size_t gbt_h4_shim_host_read(struct gbt_h4_shim *s, uint8_t *out, size_t cap)
{
    if (!s || !out || cap == 0u) return 0u;
    size_t avail = (size_t)gbt_h4_shim_rx_available(s);
    size_t take = avail < cap ? avail : cap;
    for (size_t i = 0u; i < take; i++) {
        out[i] = s->host_rx_ring[s->ring_head & (uint32_t)GBT_H4_SHIM_RX_RING_MASK];
        s->ring_head++;
    }
    return take;
}

static inline unsigned gbt_h4_bdaddr_is_zero(const uint8_t bd[6])
{
    return (bd[0] | bd[1] | bd[2] | bd[3] | bd[4] | bd[5]) == 0u ? 1u : 0u;
}

static inline unsigned gbt_h4_bdaddr_is_wcn_placeholder(const uint8_t bd[6])
{
    if (gbt_h4_bdaddr_is_zero(bd)) return 1u;
    /* Stock hmtnv20.bin Tag 2 placeholder 00:00:00:00:5a:ad (wire LSB-first: ad 5a 00 00 00 00). */
    return (bd[0] == 0xadu && bd[1] == 0x5au &&
            bd[2] == 0x00u && bd[3] == 0x00u &&
            bd[4] == 0x00u && bd[5] == 0x00u) ? 1u : 0u;
}

static inline int gbt_h4_shim_synth_cc(struct gbt_h4_shim *s, uint16_t opcode,
    const uint8_t *ret_params, size_t ret_len)
{
    if (!s || ret_len > 252u || (ret_len > 0u && !ret_params)) return GBT_HCI_ARGUMENT;
    uint8_t pkt[GBT_H4_MAX_EVT_FRAME];
    pkt[0] = (uint8_t)GBT_H4_EVT;
    pkt[1] = (uint8_t)GBT_HCI_EVT_CMD_COMPLETE;
    pkt[2] = (uint8_t)(3u + ret_len);
    pkt[3] = 0x01u; /* Num_HCI_Command_Packets */
    pkt[4] = (uint8_t)(opcode & 0xffu);
    pkt[5] = (uint8_t)((opcode >> 8) & 0xffu);
    if (ret_len) gbt_hci_copy(pkt + 6u, ret_params, ret_len);
    return gbt_h4_shim_ring_push_frame(s, pkt, 6u + ret_len);
}

/* Intercept Broadcom/Apple vendor commands (OGF 0x3F: 0xFC00..0xFFFF). */
static inline int gbt_h4_shim_handle_vendor_cmd(struct gbt_h4_shim *s, uint16_t opcode,
    const uint8_t *params, size_t plen)
{
    s->stats.vendor_intercepted++;
    s->stats.last_vendor_opcode = opcode;

    if (opcode == (uint16_t)GBT_BCM_OP_WRITE_BD_ADDR) {
        if (plen != 6u || gbt_h4_bdaddr_is_zero(params)) {
            uint8_t st = (uint8_t)GBT_HCI_STATUS_INVALID_PARAMS;
            return gbt_h4_shim_synth_cc(s, opcode, &st, 1u);
        }
        gbt_hci_copy(s->bdaddr_override, params, 6u);
        s->has_bdaddr_override = 1u;
        s->stats.bdaddr_writes++;
        uint8_t st = (uint8_t)GBT_HCI_STATUS_OK;
        return gbt_h4_shim_synth_cc(s, opcode, &st, 1u);
    }

    if (opcode == (uint16_t)GBT_BCM_OP_UPDATE_UART_BAUD) {
        if (plen >= 6u) s->stats.last_host_baud = gbt_le32(params + 2u);
        uint8_t st = (uint8_t)GBT_HCI_STATUS_OK;
        return gbt_h4_shim_synth_cc(s, opcode, &st, 1u);
    }

    if (opcode == (uint16_t)GBT_BCM_OP_READ_VERBOSE_CFG) {
        /* 7-byte Broadcom verbose config reply: [status, chip_id, target_id, base_lo/hi, num_lo/hi]. */
        static const uint8_t ver_cfg[7] = { 0x00u, 0x01u, 0x00u, 0x01u, 0x00u, 0x01u, 0x00u };
        return gbt_h4_shim_synth_cc(s, opcode, ver_cfg, sizeof(ver_cfg));
    }

    /* All other Broadcom/Apple OGF 0x3F commands (0xFC2E/4C/4E/27/1C, 0xFDxx, etc.). */
    uint8_t st = (uint8_t)GBT_HCI_STATUS_OK;
    return gbt_h4_shim_synth_cc(s, opcode, &st, 1u);
}

static inline int gbt_h4_shim_forward_raw(struct gbt_h4_shim *s, const struct gbt_hci_io *io,
    const uint8_t *frame, size_t len, unsigned timeout_us)
{
    if (!io || !io->tx) {
        s->stats.tx_io_errors++;
        return GBT_HCI_ARGUMENT;
    }
    int werr = GBT_HCI_OK;
    if (s->rx_pos == 0u && s->rx_drop_remaining == 0u) {
        werr = gbt_hci_ibs_prepare_tx(io, 0u, timeout_us);
    } else if (io->ibs && io->ibs->enabled && io->ibs->peer_rx_asleep) {
        /* Mid-RX-frame: do not consume/strip UART RX bytes as IBS control. */
        werr = gbt_hci_ibs_send_byte(io, (uint8_t)GBT_IBS_WAKE_IND, timeout_us);
    }
    if (werr != GBT_HCI_OK) {
        s->stats.tx_io_errors++;
        return werr;
    }
    int terr = io->tx(io->context, frame, len, timeout_us);
    if (terr != GBT_HCI_OK) {
        s->stats.tx_io_errors++;
        return (terr == GBT_HCI_TIMEOUT) ? GBT_HCI_TIMEOUT : GBT_HCI_IO;
    }
    return GBT_HCI_OK;
}

static inline int gbt_h4_shim_dispatch_tx_pkt(struct gbt_h4_shim *s,
    const struct gbt_hci_io *io, unsigned timeout_us)
{
    uint8_t ptype = s->tx_buf[0];
    if (ptype == (uint8_t)GBT_H4_CMD) {
        uint16_t opcode = gbt_le16(s->tx_buf + 1u);
        size_t plen = (size_t)s->tx_buf[3];
        uint16_t ogf = (uint16_t)(opcode >> 10);
        if (ogf == 0x3fu)
            return gbt_h4_shim_handle_vendor_cmd(s, opcode, s->tx_buf + 4u, plen);
        if (opcode == (uint16_t)GBT_HCI_OP_RESET && !s->passthrough_reset) {
            s->stats.resets_synthesized++;
            uint8_t st = (uint8_t)GBT_HCI_STATUS_OK;
            return gbt_h4_shim_synth_cc(s, opcode, &st, 1u);
        }
        int err = gbt_h4_shim_forward_raw(s, io, s->tx_buf, s->tx_expect, timeout_us);
        if (err == GBT_HCI_OK) {
            s->stats.cmd_forwarded++;
            if (opcode == (uint16_t)GBT_HCI_OP_RESET)
                s->stats.resets_forwarded++;
        }
        return err;
    }
    if (ptype == (uint8_t)GBT_H4_ACL) {
        int err = gbt_h4_shim_forward_raw(s, io, s->tx_buf, s->tx_expect, timeout_us);
        if (err == GBT_HCI_OK) s->stats.acl_tx_forwarded++;
        return err;
    }
    if (ptype == (uint8_t)GBT_H4_SCO) {
        int err = gbt_h4_shim_forward_raw(s, io, s->tx_buf, s->tx_expect, timeout_us);
        if (err == GBT_HCI_OK) s->stats.sco_tx_forwarded++;
        return err;
    }
    s->stats.tx_bad_type_drops++;
    return GBT_HCI_PROTOCOL;
}

/* Feed raw pure-H4 TX bytes from host (bluetoothd / BlueTool); supports arbitrary chunk splits. */
static inline int gbt_h4_shim_host_write(struct gbt_h4_shim *s, const struct gbt_hci_io *io,
    const uint8_t *data, size_t len, unsigned timeout_us)
{
    if (!s || (len > 0u && !data)) return GBT_HCI_ARGUMENT;
    int first_err = GBT_HCI_OK;

    for (size_t i = 0u; i < len; i++) {
        uint8_t b = data[i];
        if (s->tx_drop_remaining > 0u) {
            s->tx_drop_remaining--;
            continue;
        }
        if (s->tx_pos == 0u) {
            if (b == (uint8_t)GBT_H4_CMD) {
                s->tx_hdr_len = 4u;
            } else if (b == (uint8_t)GBT_H4_ACL) {
                s->tx_hdr_len = 5u;
            } else if (b == (uint8_t)GBT_H4_SCO) {
                s->tx_hdr_len = 4u;
            } else {
                s->stats.tx_bad_type_drops++;
                continue;
            }
            s->tx_buf[0] = b;
            s->tx_pos = 1u;
            s->tx_expect = 0u;
            continue;
        }

        s->tx_buf[s->tx_pos++] = b;
        if (s->tx_expect == 0u && s->tx_pos == s->tx_hdr_len) {
            size_t payload_len = 0u;
            if (s->tx_buf[0] == (uint8_t)GBT_H4_ACL) {
                payload_len = (size_t)gbt_le16(s->tx_buf + 3u);
                if (payload_len > (size_t)GBT_H4_SHIM_MAX_ACL_PAYLOAD) {
                    s->stats.tx_oversize_drops++;
                    s->tx_drop_remaining = payload_len;
                    s->tx_pos = 0u;
                    s->tx_hdr_len = 0u;
                    continue;
                }
            } else {
                payload_len = (size_t)s->tx_buf[3];
            }
            s->tx_expect = s->tx_hdr_len + payload_len;
        }

        if (s->tx_expect > 0u && s->tx_pos == s->tx_expect) {
            int derr = gbt_h4_shim_dispatch_tx_pkt(s, io, timeout_us);
            if (derr != GBT_HCI_OK && first_err == GBT_HCI_OK) first_err = derr;
            s->tx_pos = 0u;
            s->tx_hdr_len = 0u;
            s->tx_expect = 0u;
        }
    }
    return first_err;
}

static inline void gbt_h4_shim_maybe_rewrite_bdaddr(struct gbt_h4_shim *s,
    uint8_t *frame, size_t len)
{
    /* H4 Event: [0x04, 0x0E, plen>=10, ncmd, op_lo=0x09, op_hi=0x10, status=0x00, bdaddr[6]]. */
    if (len < 13u || frame[0] != (uint8_t)GBT_H4_EVT ||
        frame[1] != (uint8_t)GBT_HCI_EVT_CMD_COMPLETE)
        return;
    if (gbt_le16(frame + 4u) != (uint16_t)GBT_HCI_OP_READ_BD_ADDR)
        return;
    if (frame[6] != (uint8_t)GBT_HCI_STATUS_OK)
        return;

    if (s->has_bdaddr_override) {
        gbt_hci_copy(frame + 7u, s->bdaddr_override, 6u);
        s->stats.bdaddr_rewritten++;
    } else if (s->rewrite_placeholder_bdaddr &&
               gbt_h4_bdaddr_is_wcn_placeholder(frame + 7u)) {
        gbt_hci_copy(frame + 7u, s->default_bdaddr, 6u);
        s->stats.bdaddr_rewritten++;
    }
}

/* Feed 1 byte received from WCN7850 UART into the IBS-stripping H4 RX framer.
 * Strips 0xFE/0xFD/0xFC ONLY at packet boundary (rx_pos == 0), answering 0xFD
 * with 0xFC immediately when IBS is enabled; preserves binary payloads intact. */
static inline int gbt_h4_shim_feed_ctrl_byte(struct gbt_h4_shim *s,
    const struct gbt_hci_io *io, uint8_t b, unsigned timeout_us)
{
    if (!s) return GBT_HCI_ARGUMENT;
    if (s->rx_drop_remaining > 0u) {
        s->rx_drop_remaining--;
        return GBT_HCI_OK;
    }
    if (s->rx_pos == 0u) {
        if (gbt_hci_ibs_handle_rx_byte(io, b, timeout_us)) {
            s->stats.ibs_bytes_stripped++;
            return GBT_HCI_OK;
        }
        if (b == (uint8_t)GBT_H4_EVT) {
            s->rx_hdr_len = 3u;
        } else if (b == (uint8_t)GBT_H4_ACL) {
            s->rx_hdr_len = 5u;
        } else if (b == (uint8_t)GBT_H4_SCO) {
            s->rx_hdr_len = 4u;
        } else {
            s->stats.rx_bad_type_drops++;
            if (io && io->ibs) {
                io->ibs->last_unexpected = b;
                io->ibs->has_unexpected = 1u;
            }
            return GBT_HCI_OK;
        }
        s->rx_pkt[0] = b;
        s->rx_pos = 1u;
        s->rx_expect = 0u;
        return GBT_HCI_OK;
    }

    s->rx_pkt[s->rx_pos++] = b;
    if (s->rx_expect == 0u && s->rx_pos == s->rx_hdr_len) {
        size_t payload_len = 0u;
        if (s->rx_pkt[0] == (uint8_t)GBT_H4_EVT) {
            payload_len = (size_t)s->rx_pkt[2];
        } else if (s->rx_pkt[0] == (uint8_t)GBT_H4_ACL) {
            payload_len = (size_t)gbt_le16(s->rx_pkt + 3u);
            if (payload_len > (size_t)GBT_H4_SHIM_MAX_ACL_PAYLOAD) {
                s->stats.rx_oversize_drops++;
                s->rx_drop_remaining = payload_len;
                s->rx_pos = 0u;
                s->rx_hdr_len = 0u;
                return GBT_HCI_OK;
            }
        } else {
            payload_len = (size_t)s->rx_pkt[3];
        }
        s->rx_expect = s->rx_hdr_len + payload_len;
    }

    if (s->rx_expect > 0u && s->rx_pos == s->rx_expect) {
        if (s->rx_pkt[0] == (uint8_t)GBT_H4_EVT) {
            gbt_h4_shim_maybe_rewrite_bdaddr(s, s->rx_pkt, s->rx_expect);
            s->stats.evt_forwarded++;
        } else if (s->rx_pkt[0] == (uint8_t)GBT_H4_ACL) {
            s->stats.acl_rx_forwarded++;
        } else if (s->rx_pkt[0] == (uint8_t)GBT_H4_SCO) {
            s->stats.sco_rx_forwarded++;
        }
        int perr = gbt_h4_shim_ring_push_frame(s, s->rx_pkt, s->rx_expect);
        s->rx_pos = 0u;
        s->rx_hdr_len = 0u;
        s->rx_expect = 0u;
        return perr;
    }
    return GBT_HCI_OK;
}

/* Non-blocking controller RX drain into the pure-H4 host RX ring (bounded). */
static inline int gbt_h4_shim_poll_ctrl_rx(struct gbt_h4_shim *s,
    const struct gbt_hci_io *io, size_t max_bytes, unsigned timeout_us,
    size_t *out_consumed)
{
    if (out_consumed) *out_consumed = 0u;
    if (!s || !io || !io->rx_poll_nb) return GBT_HCI_ARGUMENT;
    size_t total = 0u;
    uint8_t chunk[64];

    while (total < max_bytes) {
        size_t want = (max_bytes - total) < sizeof(chunk) ? (max_bytes - total) : sizeof(chunk);
        size_t got = 0u;
        int err = io->rx_poll_nb(io->context, chunk, want, &got);
        if (err != GBT_HCI_OK) {
            if (out_consumed) *out_consumed = total;
            return err;
        }
        if (got == 0u) break;
        for (size_t i = 0u; i < got; i++)
            (void)gbt_h4_shim_feed_ctrl_byte(s, io, chunk[i], timeout_us);
        total += got;
    }
    if (out_consumed) *out_consumed = total;
    return GBT_HCI_OK;
}

/* Read one complete pure-H4 frame from host_rx_ring, pumping controller UART RX
 * (with IBS 0xFE/0xFD/0xFC handling) when no frame is already queued in the ring. */
static inline int gbt_h4_shim_read_host_frame(struct gbt_h4_shim *s,
    const struct gbt_hci_io *io, uint8_t *out, size_t cap, size_t *out_len,
    unsigned timeout_us)
{
    if (!s || !out || !out_len || cap < 3u) return GBT_HCI_ARGUMENT;
    *out_len = 0u;
    if (timeout_us == 0u) timeout_us = 500000u;

    /* Pump controller bytes until at least 1 complete frame sits in host_rx_ring. */
    unsigned max_ctrl_bytes = (unsigned)GBT_H4_SHIM_MAX_PKT + 256u;
    for (unsigned step = 0u; step < max_ctrl_bytes; step++) {
        uint32_t avail = gbt_h4_shim_rx_available(s);
        if (avail >= 3u) {
            uint8_t ptype = s->host_rx_ring[s->ring_head & (uint32_t)GBT_H4_SHIM_RX_RING_MASK];
            size_t flen = 0u;
            if (ptype == (uint8_t)GBT_H4_EVT) {
                uint8_t plen = s->host_rx_ring[(s->ring_head + 2u) & (uint32_t)GBT_H4_SHIM_RX_RING_MASK];
                flen = 3u + (size_t)plen;
            } else if (ptype == (uint8_t)GBT_H4_ACL && avail >= 5u) {
                uint8_t lo = s->host_rx_ring[(s->ring_head + 3u) & (uint32_t)GBT_H4_SHIM_RX_RING_MASK];
                uint8_t hi = s->host_rx_ring[(s->ring_head + 4u) & (uint32_t)GBT_H4_SHIM_RX_RING_MASK];
                flen = 5u + (size_t)(((uint16_t)lo) | ((uint16_t)hi << 8));
            } else if (ptype == (uint8_t)GBT_H4_SCO && avail >= 4u) {
                uint8_t plen = s->host_rx_ring[(s->ring_head + 3u) & (uint32_t)GBT_H4_SHIM_RX_RING_MASK];
                flen = 4u + (size_t)plen;
            }
            if (flen > 0u && (size_t)avail >= flen) {
                if (flen > cap) return GBT_HCI_BUFFER;
                size_t got = gbt_h4_shim_host_read(s, out, flen);
                if (got != flen) return GBT_HCI_BUFFER;
                *out_len = flen;
                return GBT_HCI_OK;
            }
        }
        if (!io || !io->rx_exact) return GBT_HCI_TIMEOUT;
        uint8_t b = 0u;
        int rerr = io->rx_exact(io->context, &b, 1u, timeout_us);
        if (rerr != GBT_HCI_OK) return (rerr == GBT_HCI_TIMEOUT) ? GBT_HCI_TIMEOUT : GBT_HCI_IO;
        (void)gbt_h4_shim_feed_ctrl_byte(s, io, b, timeout_us);
    }
    return GBT_HCI_RESYNC;
}

/* Helper: send 1 pure-H4 command via shim and read matching pure-H4 Command Complete (0x04 0x0E).
 * When IBS is enabled and a forwarded standard command times out on first pass (silent peer sleep),
 * performs 1 bounded forced-wake retry cleanly. */
static inline int gbt_h4_shim_xchg_cmd(struct gbt_h4_shim *s, const struct gbt_hci_io *io,
    uint16_t opcode, const uint8_t *params, size_t plen,
    uint8_t *resp_out, size_t resp_cap, size_t *resp_len, unsigned timeout_us)
{
    if (!s || !resp_out || !resp_len) return GBT_HCI_ARGUMENT;
    uint8_t cmd[GBT_H4_MAX_CMD_FRAME];
    size_t clen = 0u;
    int berr = gbt_hci_build_cmd(opcode, params, plen, cmd, sizeof(cmd), &clen);
    if (berr != GBT_HCI_OK) return berr;

    unsigned is_vendor = ((opcode >> 10) == 0x3fu) ? 1u : 0u;
    unsigned max_passes = (!is_vendor && io && io->ibs && io->ibs->enabled) ? 2u : 1u;
    int last_err = GBT_HCI_TIMEOUT;

    for (unsigned pass = 0u; pass < max_passes; pass++) {
        if (pass > 0u && io && io->ibs && io->ibs->enabled) {
            io->ibs->cmd_wake_retries++;
            int werr = gbt_hci_ibs_prepare_tx(io, 1u, timeout_us);
            if (werr != GBT_HCI_OK) return werr;
        }
        int werr = gbt_h4_shim_host_write(s, io, cmd, clen, timeout_us);
        if (werr != GBT_HCI_OK) return werr;

        unsigned timed_out = 0u;
        for (unsigned skip = 0u; skip < 16u; skip++) {
            size_t flen = 0u;
            int rerr = gbt_h4_shim_read_host_frame(s, io, resp_out, resp_cap, &flen, timeout_us);
            if (rerr != GBT_HCI_OK) {
                if (rerr == GBT_HCI_TIMEOUT) {
                    timed_out = 1u;
                    last_err = rerr;
                    break;
                }
                return rerr;
            }
            if (flen >= 7u && resp_out[0] == (uint8_t)GBT_H4_EVT &&
                resp_out[1] == (uint8_t)GBT_HCI_EVT_CMD_COMPLETE &&
                gbt_le16(resp_out + 4u) == opcode) {
                *resp_len = flen;
                return GBT_HCI_OK;
            }
        }
        if (!timed_out) return GBT_HCI_PROTOCOL;
    }
    return last_err;
}

struct gbt_h4_shim_selftest_res {
    unsigned steps_passed;
    unsigned steps_total;
    unsigned failed_step;
    int      error;
    struct gbt_hci_local_ver local_ver;
    uint8_t  bdaddr[6];
    uint64_t le_local_features;
    unsigned has_local_ver;
    unsigned has_bdaddr;
    unsigned has_le_features;
};

/* Run the exact 9-step iOS 16 bluetoothd/BlueTool init sequence through the H4 shim
 * against live WCN7850 hardware (or mock UART):
 *   1: 0xFC2E Download Minidriver (synthetic CC)
 *   2: 0xFC18 Update UART Baud 3 Mbps (synthetic CC)
 *   3: 0xFC27 Set Sleepmode Param (synthetic CC)
 *   4: 0xFC79 Read Verbose Config (synthetic 7B CC)
 *   5: 0xFC01 Write BD_ADDR 02:47:49:55:4c:02 (synthetic CC + override saved)
 *   6: 0x0C03 HCI_Reset (forwarded to WCN7850 via IBS)
 *   7: 0x1001 Read Local Version Info (live WCN7850)
 *   8: 0x1009 Read BD_ADDR (live WCN7850 + rewritten to valid non-zero MAC)
 *   9: 0x2003 LE Read Local Supported Features (live WCN7850 BT 5.4 mask) */
static inline int gbt_h4_shim_run_ios16_selftest(struct gbt_h4_shim *s,
    const struct gbt_hci_io *io, unsigned timeout_us,
    struct gbt_h4_shim_selftest_res *out)
{
    if (!s || !io || !out) return GBT_HCI_ARGUMENT;
    gbt_hci_zero(out, sizeof(*out));
    out->steps_total = 9u;
    if (timeout_us == 0u) timeout_us = 500000u;

    gbt_h4_shim_init(s, 1u, 1u);
    uint8_t resp[GBT_H4_MAX_EVT_FRAME];
    size_t rlen = 0u;
    int err = GBT_HCI_OK;

    /* Step 1: 0xFC2E BCM_DOWNLOAD_MINIDRIVER */
    err = gbt_h4_shim_xchg_cmd(s, io, (uint16_t)GBT_BCM_OP_DOWNLOAD_MINIDRIVER,
                               NULL, 0u, resp, sizeof(resp), &rlen, timeout_us);
    if (err != GBT_HCI_OK || rlen != 7u || resp[6] != GBT_HCI_STATUS_OK) {
        out->failed_step = 1u;
        return (out->error = (err != GBT_HCI_OK ? err : GBT_HCI_STATUS));
    }
    out->steps_passed++;

    /* Step 2: 0xFC18 BCM_UPDATE_UART_BAUD (3,000,000 bps = 0x002dc6c0 LE) */
    static const uint8_t bcm_baud[6] = { 0x00u, 0x00u, 0xc0u, 0xc6u, 0x2du, 0x00u };
    err = gbt_h4_shim_xchg_cmd(s, io, (uint16_t)GBT_BCM_OP_UPDATE_UART_BAUD,
                               bcm_baud, sizeof(bcm_baud), resp, sizeof(resp), &rlen, timeout_us);
    if (err != GBT_HCI_OK || rlen != 7u || resp[6] != GBT_HCI_STATUS_OK) {
        out->failed_step = 2u;
        return (out->error = (err != GBT_HCI_OK ? err : GBT_HCI_STATUS));
    }
    out->steps_passed++;

    /* Step 3: 0xFC27 BCM_SET_SLEEPMODE_PARAM (12 bytes) */
    static const uint8_t bcm_sleep[12] = {
        0x01u, 0x02u, 0x02u, 0x01u, 0x01u, 0x00u,
        0x01u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u
    };
    err = gbt_h4_shim_xchg_cmd(s, io, (uint16_t)GBT_BCM_OP_SET_SLEEPMODE_PARAM,
                               bcm_sleep, sizeof(bcm_sleep), resp, sizeof(resp), &rlen, timeout_us);
    if (err != GBT_HCI_OK || rlen != 7u || resp[6] != GBT_HCI_STATUS_OK) {
        out->failed_step = 3u;
        return (out->error = (err != GBT_HCI_OK ? err : GBT_HCI_STATUS));
    }
    out->steps_passed++;

    /* Step 4: 0xFC79 BCM_READ_VERBOSE_CFG (7-byte return payload => 13-byte H4 CC) */
    err = gbt_h4_shim_xchg_cmd(s, io, (uint16_t)GBT_BCM_OP_READ_VERBOSE_CFG,
                               NULL, 0u, resp, sizeof(resp), &rlen, timeout_us);
    if (err != GBT_HCI_OK || rlen != 13u || resp[6] != GBT_HCI_STATUS_OK) {
        out->failed_step = 4u;
        return (out->error = (err != GBT_HCI_OK ? err : GBT_HCI_STATUS));
    }
    out->steps_passed++;

    /* Step 5: 0xFC01 BCM_WRITE_BD_ADDR (02:47:49:55:4c:02 wire LSB-first) */
    static const uint8_t bcm_mac[6] = { 0x02u, 0x4cu, 0x55u, 0x49u, 0x47u, 0x02u };
    err = gbt_h4_shim_xchg_cmd(s, io, (uint16_t)GBT_BCM_OP_WRITE_BD_ADDR,
                               bcm_mac, sizeof(bcm_mac), resp, sizeof(resp), &rlen, timeout_us);
    if (err != GBT_HCI_OK || rlen != 7u || resp[6] != GBT_HCI_STATUS_OK) {
        out->failed_step = 5u;
        return (out->error = (err != GBT_HCI_OK ? err : GBT_HCI_STATUS));
    }
    out->steps_passed++;

    /* Step 6: 0x0C03 HCI_Reset (forwarded via IBS to live WCN7850) */
    err = gbt_h4_shim_xchg_cmd(s, io, (uint16_t)GBT_HCI_OP_RESET,
                               NULL, 0u, resp, sizeof(resp), &rlen, timeout_us);
    if (err != GBT_HCI_OK || rlen < 7u || resp[6] != GBT_HCI_STATUS_OK) {
        out->failed_step = 6u;
        return (out->error = (err != GBT_HCI_OK ? err : GBT_HCI_STATUS));
    }
    out->steps_passed++;

    /* Step 7: 0x1001 HCI_Read_Local_Version_Information (live WCN7850) */
    err = gbt_h4_shim_xchg_cmd(s, io, (uint16_t)GBT_HCI_OP_READ_LOCAL_VER,
                               NULL, 0u, resp, sizeof(resp), &rlen, timeout_us);
    if (err != GBT_HCI_OK || rlen < 15u || resp[6] != GBT_HCI_STATUS_OK) {
        out->failed_step = 7u;
        return (out->error = (err != GBT_HCI_OK ? err : GBT_HCI_STATUS));
    }
    out->local_ver.hci_ver = resp[7];
    out->local_ver.hci_subver = gbt_le16(resp + 8u);
    out->local_ver.lmp_ver = resp[10];
    out->local_ver.manufacturer = gbt_le16(resp + 11u);
    out->local_ver.lmp_subver = gbt_le16(resp + 13u);
    out->has_local_ver = 1u;
    out->steps_passed++;

    /* Step 8: 0x1009 HCI_Read_BD_ADDR (live WCN7850 + rewritten to valid non-zero MAC) */
    err = gbt_h4_shim_xchg_cmd(s, io, (uint16_t)GBT_HCI_OP_READ_BD_ADDR,
                               NULL, 0u, resp, sizeof(resp), &rlen, timeout_us);
    if (err != GBT_HCI_OK || rlen < 13u || resp[6] != GBT_HCI_STATUS_OK ||
        gbt_h4_bdaddr_is_zero(resp + 7u)) {
        out->failed_step = 8u;
        return (out->error = (err != GBT_HCI_OK ? err : GBT_HCI_STATUS));
    }
    gbt_hci_copy(out->bdaddr, resp + 7u, 6u);
    out->has_bdaddr = 1u;
    out->steps_passed++;

    /* Step 9: 0x2003 HCI_LE_Read_Local_Supported_Features (live WCN7850 BT 5.4 mask) */
    err = gbt_h4_shim_xchg_cmd(s, io, (uint16_t)GBT_HCI_OP_LE_READ_LOCAL_FEAT,
                               NULL, 0u, resp, sizeof(resp), &rlen, timeout_us);
    if (err != GBT_HCI_OK || rlen < 15u || resp[6] != GBT_HCI_STATUS_OK) {
        out->failed_step = 9u;
        return (out->error = (err != GBT_HCI_OK ? err : GBT_HCI_STATUS));
    }
    uint64_t f = 0ULL;
    for (unsigned i = 0u; i < 8u; i++)
        f |= ((uint64_t)resp[7u + i]) << (i * 8u);
    out->le_local_features = f;
    out->has_le_features = 1u;
    out->steps_passed++;

    out->error = GBT_HCI_OK;
    return GBT_HCI_OK;
}

#ifdef __cplusplus
}
#endif
#endif
