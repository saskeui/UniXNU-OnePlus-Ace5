/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Ace 5 (giulia / SM8650): Freestanding H4 Bluetooth Character-Device Transport Core.
 *
 * Bridges POSIX character-device semantics (open/close/read/write/ioctl/poll for
 * iOS 16 bluetoothd / BlueTool on /dev/cu.bluetooth) onto the live-verified
 * Broadcom-to-WCN7850 H4 translation shim (giulia_bt_h4_shim.h) without tearing
 * down or disrupting the underlying 3.2 Mbps QUPv3 GENI HS-UART + QCA IBS link.
 *
 * Pure freestanding C11/C++14, integer-only (-mgeneral-regs-only safe, FP_ARITH==0),
 * zero kernel/libc headers, zero dynamic allocation, zero DC ZVA.
 */
#ifndef GIULIA_BT_CDEV_H
#define GIULIA_BT_CDEV_H
#include <stdint.h>
#include <stddef.h>
#ifndef GIULIA_BT_H4_SHIM_H
#include "giulia_bt_h4_shim.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Open flags (self-contained subset of POSIX fcntl.h). */
#define GBT_CDEV_O_RDONLY               0x0000u
#define GBT_CDEV_O_WRONLY               0x0001u
#define GBT_CDEV_O_RDWR                 0x0002u
#define GBT_CDEV_O_NONBLOCK             0x0004u

/* Poll event bitmask (matches BSD/XNU <sys/poll.h>). */
#define GBT_CDEV_POLLIN                 0x0001u
#define GBT_CDEV_POLLOUT                0x0004u
#define GBT_CDEV_POLLERR                0x0008u
#define GBT_CDEV_POLLHUP                0x0010u

/* Flush direction bits (matches BSD/XNU FREAD/FWRITE). */
#define GBT_CDEV_FREAD                  0x0001u
#define GBT_CDEV_FWRITE                 0x0002u

/* Abstract ioctl command IDs mapped by thin XNU cdevsw glue. */
#define GBT_CDEV_IOC_TIOCGETA           0x01u
#define GBT_CDEV_IOC_TIOCSETA           0x02u
#define GBT_CDEV_IOC_TIOCSETAW          0x03u
#define GBT_CDEV_IOC_TIOCSETAF          0x04u
#define GBT_CDEV_IOC_TIOCFLUSH          0x05u
#define GBT_CDEV_IOC_FIONREAD           0x06u

/* Safe termios control flag bits (POSIX/BSD subset). */
#define GBT_CDEV_CS8                    0x00000300u
#define GBT_CDEV_CREAD                  0x00000800u
#define GBT_CDEV_CLOCAL                 0x00008000u
#define GBT_CDEV_CRTSCTS                0x00030000u
#define GBT_CDEV_CC_LEN                 20u
#define GBT_CDEV_VMIN                   16u
#define GBT_CDEV_VTIME                  17u

/* WCN7850 operational baud stays locked; termios tracks/clamps host echo only. */
#define GBT_CDEV_HW_BAUD                3200000u
#define GBT_CDEV_MIN_BAUD               9600u
#define GBT_CDEV_MAX_BAUD               4000000u

/* Bounded TX chunk size per gbt_cdev_write() call. */
#define GBT_CDEV_MAX_WRITE_CHUNK        512u
#define GBT_CDEV_DEFAULT_TX_TIMEOUT_US  500000u

enum gbt_cdev_error {
    GBT_CDEV_OK        = 0,
    GBT_CDEV_EINVAL    = 1,
    GBT_CDEV_EBUSY     = 2,
    GBT_CDEV_EAGAIN    = 3,
    GBT_CDEV_EBADF     = 4,
    GBT_CDEV_ENODEV    = 5,
    GBT_CDEV_EIO       = 6,
    GBT_CDEV_ETIMEDOUT = 7,
    GBT_CDEV_EPROTO    = 8,
    GBT_CDEV_ENOSPC    = 9,
    GBT_CDEV_ENOTTY    = 10
};

enum gbt_cdev_state {
    GBT_CDEV_CLOSED   = 0u,
    GBT_CDEV_OPEN     = 1u,
    GBT_CDEV_DRAINING = 2u
};

struct gbt_cdev_termios {
    uint32_t c_iflag;
    uint32_t c_oflag;
    uint32_t c_cflag;
    uint32_t c_lflag;
    uint8_t  c_cc[GBT_CDEV_CC_LEN];
    uint32_t c_ispeed;
    uint32_t c_ospeed;
};

struct gbt_cdev_stats {
    uint32_t opens;
    uint32_t closes;
    uint32_t ebusy_rejects;
    uint32_t tx_bytes;
    uint32_t rx_bytes;
    uint32_t rx_wakeups;
    uint32_t flushes;
    uint32_t io_errors;
    uint32_t rx_ring_overflows;
    uint32_t tx_partial_resets;
    uint32_t termios_sets;
    uint32_t hw_baud_locked;
    struct gbt_h4_shim_stats shim;
};

struct gbt_cdev {
    struct gbt_h4_shim      shim;
    struct gbt_cdev_termios termios;
    struct gbt_cdev_stats   stats;
    uint32_t state;
    uint32_t link_ready;
    uint32_t nonblock;
    uint32_t sticky_err;
    uint32_t tx_timeout_us;
};

static inline uint32_t gbt_cdev_clamp_baud(uint32_t baud)
{
    if (baud == 0u)
        return (uint32_t)GBT_CDEV_HW_BAUD;
    if (baud < (uint32_t)GBT_CDEV_MIN_BAUD)
        return (uint32_t)GBT_CDEV_MIN_BAUD;
    if (baud > (uint32_t)GBT_CDEV_MAX_BAUD)
        return (uint32_t)GBT_CDEV_MAX_BAUD;
    return baud;
}

static inline int gbt_cdev_map_hci_err(int hci_err)
{
    if (hci_err == GBT_HCI_OK)        return GBT_CDEV_OK;
    if (hci_err == GBT_HCI_ARGUMENT)  return GBT_CDEV_EINVAL;
    if (hci_err == GBT_HCI_BUFFER)    return GBT_CDEV_ENOSPC;
    if (hci_err == GBT_HCI_TIMEOUT)   return GBT_CDEV_ETIMEDOUT;
    if (hci_err == GBT_HCI_PROTOCOL)  return GBT_CDEV_EPROTO;
    return GBT_CDEV_EIO;
}

static inline void gbt_cdev_reset_tx_framing(struct gbt_cdev *st)
{
    struct gbt_h4_shim *s = &st->shim;
    if (s->tx_pos != 0u || s->tx_drop_remaining != 0u)
        st->stats.tx_partial_resets++;
    s->tx_pos = 0u;
    s->tx_hdr_len = 0u;
    s->tx_expect = 0u;
    s->tx_drop_remaining = 0u;
}

static inline void gbt_cdev_reset_rx_ring(struct gbt_cdev *st)
{
    st->shim.ring_head = 0u;
    st->shim.ring_tail = 0u;
}

static inline void gbt_cdev_reset_rx_framing(struct gbt_cdev *st)
{
    struct gbt_h4_shim *s = &st->shim;
    s->rx_pos = 0u;
    s->rx_hdr_len = 0u;
    s->rx_expect = 0u;
    s->rx_drop_remaining = 0u;
}

static inline void gbt_cdev_init_termios(struct gbt_cdev_termios *t)
{
    gbt_hci_zero(t, sizeof(*t));
    t->c_cflag = (uint32_t)(GBT_CDEV_CS8 | GBT_CDEV_CREAD | GBT_CDEV_CLOCAL | GBT_CDEV_CRTSCTS);
    t->c_cc[GBT_CDEV_VMIN] = 1u;
    t->c_cc[GBT_CDEV_VTIME] = 0u;
    t->c_ispeed = (uint32_t)GBT_CDEV_HW_BAUD;
    t->c_ospeed = (uint32_t)GBT_CDEV_HW_BAUD;
}

/* Initialize character-device transport state (link starts offline, state closed). */
static inline void gbt_cdev_init(struct gbt_cdev *st,
    unsigned passthrough_reset, unsigned rewrite_placeholder_bdaddr)
{
    if (!st) return;
    gbt_hci_zero(st, sizeof(*st));
    gbt_h4_shim_init(&st->shim, passthrough_reset, rewrite_placeholder_bdaddr);
    gbt_cdev_init_termios(&st->termios);
    st->state = (uint32_t)GBT_CDEV_CLOSED;
    st->link_ready = 0u;
    st->tx_timeout_us = (uint32_t)GBT_CDEV_DEFAULT_TX_TIMEOUT_US;
    st->stats.hw_baud_locked = (uint32_t)GBT_CDEV_HW_BAUD;
}

/* Attach or detach the live WCN7850 3.2 Mbps + IBS link independently of open/close. */
static inline void gbt_cdev_set_link_ready(struct gbt_cdev *st, unsigned ready)
{
    if (!st) return;
    if (ready) {
        st->link_ready = 1u;
        st->sticky_err = 0u;
    } else {
        st->link_ready = 0u;
    }
}

/* Optional explicit transition into draining state (e.g., before teardown). */
static inline int gbt_cdev_begin_drain(struct gbt_cdev *st)
{
    if (!st) return GBT_CDEV_EINVAL;
    if (st->state == (uint32_t)GBT_CDEV_CLOSED)
        return GBT_CDEV_EBADF;
    st->state = (uint32_t)GBT_CDEV_DRAINING;
    return GBT_CDEV_OK;
}

/* Exclusive single-opener open (closed -> open). Rejects concurrent opens with EBUSY. */
static inline int gbt_cdev_open(struct gbt_cdev *st, uint32_t flags)
{
    if (!st) return GBT_CDEV_EINVAL;
    if (st->state != (uint32_t)GBT_CDEV_CLOSED) {
        st->stats.ebusy_rejects++;
        return GBT_CDEV_EBUSY;
    }
    if (!st->link_ready)
        return GBT_CDEV_ENODEV;

    gbt_cdev_reset_tx_framing(st);
    st->sticky_err = 0u;
    st->nonblock = (flags & (uint32_t)GBT_CDEV_O_NONBLOCK) ? 1u : 0u;
    st->state = (uint32_t)GBT_CDEV_OPEN;
    st->stats.opens++;
    return GBT_CDEV_OK;
}

/* Clean close (open/draining -> draining -> closed): resets partial H4 TX framing and
 * discards stale queued RX bytes without tearing down the 3.2 Mbps WCN7850/IBS link
 * or clearing any host 0xFC01 BD_ADDR override. */
static inline int gbt_cdev_close(struct gbt_cdev *st)
{
    if (!st) return GBT_CDEV_EINVAL;
    if (st->state == (uint32_t)GBT_CDEV_CLOSED)
        return GBT_CDEV_EBADF;

    st->state = (uint32_t)GBT_CDEV_DRAINING;
    if (st->shim.tx_pos != 0u || st->shim.tx_drop_remaining != 0u ||
        gbt_h4_shim_rx_available(&st->shim) != 0u) {
        st->stats.flushes++;
    }
    gbt_cdev_reset_tx_framing(st);
    gbt_cdev_reset_rx_ring(st);
    st->sticky_err = 0u;
    st->nonblock = 0u;
    st->state = (uint32_t)GBT_CDEV_CLOSED;
    st->stats.closes++;
    return GBT_CDEV_OK;
}

/* Host -> Controller write: feeds at most GBT_CDEV_MAX_WRITE_CHUNK pure-H4 bytes
 * through gbt_h4_shim, synthesizing Broadcom vendor CCs without touching UART TX. */
static inline int gbt_cdev_write(struct gbt_cdev *st, const struct gbt_hci_io *io,
    const uint8_t *data, size_t len, size_t *out_written)
{
    if (out_written) *out_written = 0u;
    if (!st || (len > 0u && !data)) return GBT_CDEV_EINVAL;
    if (st->state != (uint32_t)GBT_CDEV_OPEN) return GBT_CDEV_EBADF;
    if (!st->link_ready) return GBT_CDEV_ENODEV;
    if (len == 0u) return GBT_CDEV_OK;

    size_t chunk = len < (size_t)GBT_CDEV_MAX_WRITE_CHUNK ?
                   len : (size_t)GBT_CDEV_MAX_WRITE_CHUNK;
    uint32_t before_avail = gbt_h4_shim_rx_available(&st->shim);
    int err = gbt_h4_shim_host_write(&st->shim, io, data, chunk, st->tx_timeout_us);

    st->stats.tx_bytes += (uint32_t)chunk;
    if (out_written) *out_written = chunk;
    if (gbt_h4_shim_rx_available(&st->shim) > before_avail)
        st->stats.rx_wakeups++;

    if (err != GBT_HCI_OK) {
        st->stats.io_errors++;
        st->sticky_err = 1u;
        return gbt_cdev_map_hci_err(err);
    }
    return GBT_CDEV_OK;
}

/* Controller -> Host feed: pushes raw UART bytes (IBS + H4) through gbt_h4_shim
 * into the 4 KiB pure-H4 RX ring, answering controller 0xFD wakes with 0xFC. */
static inline int gbt_cdev_rx_feed(struct gbt_cdev *st, const struct gbt_hci_io *io,
    const uint8_t *raw_uart_bytes, size_t len)
{
    if (!st || (len > 0u && !raw_uart_bytes)) return GBT_CDEV_EINVAL;
    if (!st->link_ready) return GBT_CDEV_ENODEV;
    if (len == 0u) return GBT_CDEV_OK;

    uint32_t before_avail = gbt_h4_shim_rx_available(&st->shim);
    int first_err = GBT_CDEV_OK;

    for (size_t i = 0u; i < len; i++) {
        int err = gbt_h4_shim_feed_ctrl_byte(&st->shim, io, raw_uart_bytes[i],
                                             st->tx_timeout_us);
        if (err == GBT_HCI_BUFFER) {
            st->stats.rx_ring_overflows++;
            if (first_err == GBT_CDEV_OK)
                first_err = GBT_CDEV_ENOSPC;
        } else if (err != GBT_HCI_OK) {
            st->stats.io_errors++;
            st->sticky_err = 1u;
            if (first_err == GBT_CDEV_OK)
                first_err = gbt_cdev_map_hci_err(err);
        }
    }

    if (gbt_h4_shim_rx_available(&st->shim) > before_avail)
        st->stats.rx_wakeups++;

    return first_err;
}

/* Drain pure-H4 bytes from the 4 KiB RX ring for bluetoothd / BlueTool.
 * Returns GBT_CDEV_EAGAIN when open and empty (non-blocking contract). */
static inline int gbt_cdev_read(struct gbt_cdev *st, uint8_t *out, size_t cap,
    size_t *out_got)
{
    if (out_got) *out_got = 0u;
    if (!st || (cap > 0u && !out)) return GBT_CDEV_EINVAL;
    if (st->state == (uint32_t)GBT_CDEV_CLOSED) return GBT_CDEV_EBADF;
    if (cap == 0u) return GBT_CDEV_OK;

    uint32_t avail = gbt_h4_shim_rx_available(&st->shim);
    if (avail == 0u) {
        if (st->state == (uint32_t)GBT_CDEV_DRAINING)
            return GBT_CDEV_OK;
        if (!st->link_ready)
            return GBT_CDEV_ENODEV;
        return GBT_CDEV_EAGAIN;
    }

    size_t got = gbt_h4_shim_host_read(&st->shim, out, cap);
    st->stats.rx_bytes += (uint32_t)got;
    if (out_got) *out_got = got;
    return GBT_CDEV_OK;
}

/* Compute poll()/select() readiness bitmask. */
static inline uint32_t gbt_cdev_poll_mask(const struct gbt_cdev *st)
{
    if (!st) return (uint32_t)GBT_CDEV_POLLERR;
    if (st->state == (uint32_t)GBT_CDEV_CLOSED)
        return (uint32_t)GBT_CDEV_POLLHUP;

    uint32_t mask = 0u;
    if (gbt_h4_shim_rx_available(&st->shim) > 0u)
        mask |= (uint32_t)GBT_CDEV_POLLIN;
    if (st->sticky_err)
        mask |= (uint32_t)GBT_CDEV_POLLERR;

    if (st->state == (uint32_t)GBT_CDEV_DRAINING || !st->link_ready)
        mask |= (uint32_t)GBT_CDEV_POLLHUP;
    else
        mask |= (uint32_t)GBT_CDEV_POLLOUT;

    return mask;
}

/* Safe termios & flush ioctls; never modifies real GENI HS-UART baud or IBS state. */
static inline int gbt_cdev_ioctl(struct gbt_cdev *st, uint32_t cmd, void *arg)
{
    if (!st) return GBT_CDEV_EINVAL;
    if (st->state == (uint32_t)GBT_CDEV_CLOSED) return GBT_CDEV_EBADF;

    if (cmd == (uint32_t)GBT_CDEV_IOC_TIOCGETA) {
        if (!arg) return GBT_CDEV_EINVAL;
        struct gbt_cdev_termios *out = (struct gbt_cdev_termios *)arg;
        *out = st->termios;
        return GBT_CDEV_OK;
    }

    if (cmd == (uint32_t)GBT_CDEV_IOC_TIOCSETA ||
        cmd == (uint32_t)GBT_CDEV_IOC_TIOCSETAW ||
        cmd == (uint32_t)GBT_CDEV_IOC_TIOCSETAF) {
        if (!arg) return GBT_CDEV_EINVAL;
        const struct gbt_cdev_termios *in = (const struct gbt_cdev_termios *)arg;
        st->termios = *in;
        st->termios.c_ispeed = gbt_cdev_clamp_baud(in->c_ispeed);
        st->termios.c_ospeed = gbt_cdev_clamp_baud(in->c_ospeed);
        st->stats.termios_sets++;
        if (cmd == (uint32_t)GBT_CDEV_IOC_TIOCSETAF) {
            gbt_cdev_reset_rx_ring(st);
            gbt_cdev_reset_rx_framing(st);
            gbt_cdev_reset_tx_framing(st);
            st->sticky_err = 0u;
            st->stats.flushes++;
        }
        return GBT_CDEV_OK;
    }

    if (cmd == (uint32_t)GBT_CDEV_IOC_TIOCFLUSH) {
        uint32_t dir = arg ? *(const uint32_t *)arg :
                             (uint32_t)(GBT_CDEV_FREAD | GBT_CDEV_FWRITE);
        if (dir == 0u)
            dir = (uint32_t)(GBT_CDEV_FREAD | GBT_CDEV_FWRITE);
        if (dir & (uint32_t)GBT_CDEV_FREAD) {
            gbt_cdev_reset_rx_ring(st);
            gbt_cdev_reset_rx_framing(st);
        }
        if (dir & (uint32_t)GBT_CDEV_FWRITE) {
            gbt_cdev_reset_tx_framing(st);
            st->sticky_err = 0u;
        }
        st->stats.flushes++;
        return GBT_CDEV_OK;
    }

    if (cmd == (uint32_t)GBT_CDEV_IOC_FIONREAD) {
        if (!arg) return GBT_CDEV_EINVAL;
        *(uint32_t *)arg = gbt_h4_shim_rx_available(&st->shim);
        return GBT_CDEV_OK;
    }

    return GBT_CDEV_ENOTTY;
}

/* Export exact cdev diagnostic counters plus underlying gbt_h4_shim stats. */
static inline void gbt_cdev_get_stats(const struct gbt_cdev *st,
    struct gbt_cdev_stats *out)
{
    if (!st || !out) return;
    *out = st->stats;
    out->shim = st->shim.stats;
}

#ifdef __cplusplus
}
#endif
#endif

/* ============================================================================
 * Wave 16 XNU Kernel Integration Guide (/dev/cu.bluetooth)
 * ============================================================================
 * Follow ios16/terminal/giulia_shell.inc conventions with a sleeping mutex
 * (lck_mtx_lock) because uiomove() may page-fault:
 *
 *   static LCK_GRP_DECLARE(gbt_cdev_grp, "giulia_bt_cdev");
 *   static LCK_MTX_DECLARE(gbt_cdev_mtx, &gbt_cdev_grp);
 *   static struct selinfo  gbt_cdev_sel;
 *   static struct gbt_cdev gbt_cdev_rt;
 *
 * 1. Registration (after bt.start brings WCN7850 to 3.2 Mbps + IBS):
 *      gbt_cdev_init(&gbt_cdev_rt, 1u, 1u);
 *      gbt_cdev_set_link_ready(&gbt_cdev_rt, 1u);
 *      int major = cdevsw_add(-1, &gbt_cdev_sw);
 *      devfs_make_node(makedev(major, 0), DEVFS_CHAR,
 *                      UID_ROOT, GID_WHEEL, 0600, "cu.bluetooth");
 *
 * 2. cdevsw callbacks (map GBT_CDEV_* errors to POSIX errno values):
 *      - d_open:   lock, gbt_cdev_open(&gbt_cdev_rt, flags), unlock.
 *      - d_close:  lock, gbt_cdev_close(&gbt_cdev_rt), unlock; selwakeup().
 *      - d_read:   lock, gbt_cdev_read() into stack buffer (<=4096 B), unlock,
 *                  uiomove() outside lock; support IO_NDELAY -> EAGAIN vs
 *                  msleep(&gbt_cdev_rt.shim.ring_tail, &gbt_cdev_mtx, ...).
 *      - d_write:  uiomove() <= GBT_CDEV_MAX_WRITE_CHUNK into stack buffer,
 *                  lock, gbt_cdev_write(&gbt_cdev_rt, &gbt_hci_ops, ...),
 *                  unlock; if rx_wakeups increased, selwakeup(&gbt_cdev_sel).
 *      - d_ioctl:  translate XNU TIOCGETA/TIOCSETA/TIOCSETAW/TIOCSETAF ->
 *                  struct gbt_cdev_termios, TIOCFLUSH -> FREAD|FWRITE bitmask,
 *                  FIONREAD -> uint32_t; call gbt_cdev_ioctl() under lock.
 *      - d_select: lock, check gbt_cdev_poll_mask(&gbt_cdev_rt); if not ready,
 *                  selrecord(p, &gbt_cdev_sel, wql), unlock.
 *
 * 3. RX pump thread (while gbt_rt.running):
 *      Poll GENI UART with rx_poll_nb() into a small chunk, acquire
 *      gbt_cdev_mtx, call gbt_cdev_rx_feed(), release, and on rx_wakeups
 *      delta call wakeup(&gbt_cdev_rt.shim.ring_tail) + selwakeup().
 *
 * 4. Shutdown (bt.stop):
 *      Set gbt_cdev_set_link_ready(&gbt_cdev_rt, 0u), gbt_cdev_begin_drain(),
 *      wake waiters / selwakeup(), then quiesce GENI HS-UART and WCN7850.
 * ============================================================================ */
