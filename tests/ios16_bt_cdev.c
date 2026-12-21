/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host unit tests for Ace 5 (giulia / SM8650) standalone H4 Bluetooth
 * character-device transport core (ios16/bt/giulia_bt_cdev.h).
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../ios16/bt/giulia_bt_cdev.h"

struct mock_uart {
    uint8_t  tx_log[4096];
    size_t   tx_len;
    unsigned tx_calls;
    int      force_tx_err;
    struct gbt_ibs_state ibs;
};

static int mock_tx(void *ctx, const uint8_t *buf, size_t len, unsigned timeout_us)
{
    (void)timeout_us;
    struct mock_uart *u = (struct mock_uart *)ctx;
    u->tx_calls++;
    if (u->force_tx_err != GBT_HCI_OK)
        return u->force_tx_err;
    assert(u->tx_len + len <= sizeof(u->tx_log));
    if (len > 0u) memcpy(u->tx_log + u->tx_len, buf, len);
    u->tx_len += len;
    return GBT_HCI_OK;
}

static struct gbt_hci_io make_io(struct mock_uart *u)
{
    struct gbt_hci_io io;
    memset(&io, 0, sizeof(io));
    io.context = u;
    io.tx = mock_tx;
    io.ibs = &u->ibs;
    return io;
}

static void test_exclusive_open_and_state_machine(void)
{
    struct gbt_cdev cdev;
    gbt_cdev_init(&cdev, 1u, 1u);

    /* Closed state: poll returns POLLHUP, read/write/ioctl/close fail with EBADF. */
    assert(gbt_cdev_poll_mask(&cdev) == GBT_CDEV_POLLHUP);
    assert(gbt_cdev_close(&cdev) == GBT_CDEV_EBADF);
    assert(gbt_cdev_begin_drain(&cdev) == GBT_CDEV_EBADF);

    uint8_t buf[16];
    size_t got = 99u;
    assert(gbt_cdev_read(&cdev, buf, sizeof(buf), &got) == GBT_CDEV_EBADF);
    assert(got == 0u);

    /* Link offline: open returns ENODEV. */
    assert(gbt_cdev_open(&cdev, GBT_CDEV_O_RDWR) == GBT_CDEV_ENODEV);

    /* Link online: first open succeeds, second concurrent open fails with EBUSY. */
    gbt_cdev_set_link_ready(&cdev, 1u);
    assert(gbt_cdev_open(&cdev, GBT_CDEV_O_RDWR | GBT_CDEV_O_NONBLOCK) == GBT_CDEV_OK);
    assert(cdev.state == GBT_CDEV_OPEN);
    assert(gbt_cdev_poll_mask(&cdev) == GBT_CDEV_POLLOUT);

    assert(gbt_cdev_open(&cdev, GBT_CDEV_O_RDWR) == GBT_CDEV_EBUSY);
    assert(gbt_cdev_open(&cdev, GBT_CDEV_O_RDONLY) == GBT_CDEV_EBUSY);

    /* Empty open read returns EAGAIN. */
    assert(gbt_cdev_read(&cdev, buf, sizeof(buf), &got) == GBT_CDEV_EAGAIN);
    assert(got == 0u);

    /* Explicit draining rejects new opens with EBUSY and new writes with EBADF. */
    assert(gbt_cdev_begin_drain(&cdev) == GBT_CDEV_OK);
    assert(cdev.state == GBT_CDEV_DRAINING);
    assert(gbt_cdev_poll_mask(&cdev) == GBT_CDEV_POLLHUP);
    assert(gbt_cdev_open(&cdev, GBT_CDEV_O_RDWR) == GBT_CDEV_EBUSY);
    assert(gbt_cdev_read(&cdev, buf, sizeof(buf), &got) == GBT_CDEV_OK);
    assert(got == 0u);

    struct mock_uart u;
    memset(&u, 0, sizeof(u));
    struct gbt_hci_io io = make_io(&u);
    const uint8_t cmd[4] = { 0x01u, 0x03u, 0x0cu, 0x00u };
    size_t wr = 99u;
    assert(gbt_cdev_write(&cdev, &io, cmd, sizeof(cmd), &wr) == GBT_CDEV_EBADF);
    assert(wr == 0u);

    /* Close returns to closed and leaves link online for next opener. */
    assert(gbt_cdev_close(&cdev) == GBT_CDEV_OK);
    assert(cdev.state == GBT_CDEV_CLOSED);
    assert(cdev.link_ready == 1u);
    assert(gbt_cdev_open(&cdev, GBT_CDEV_O_RDWR) == GBT_CDEV_OK);
    assert(gbt_cdev_close(&cdev) == GBT_CDEV_OK);

    struct gbt_cdev_stats st;
    gbt_cdev_get_stats(&cdev, &st);
    assert(st.opens == 2u);
    assert(st.closes == 2u);
    assert(st.ebusy_rejects == 3u);
    assert(st.hw_baud_locked == GBT_CDEV_HW_BAUD);
    printf("[PASS] exclusive open/EBUSY and session state machine\n");
}

static void test_close_recovers_partial_tx_without_teardown(void)
{
    struct gbt_cdev cdev;
    struct mock_uart u;
    memset(&u, 0, sizeof(u));
    gbt_ibs_reset(&u.ibs, 1u);
    struct gbt_hci_io io = make_io(&u);

    gbt_cdev_init(&cdev, 1u, 1u);
    gbt_cdev_set_link_ready(&cdev, 1u);
    assert(gbt_cdev_open(&cdev, GBT_CDEV_O_RDWR) == GBT_CDEV_OK);

    /* First opener sends 0xFC01 BD_ADDR override (should survive close!). */
    const uint8_t write_bd[10] = {
        0x01u, 0x01u, 0xfcu, 0x06u,
        0x66u, 0x55u, 0x44u, 0x33u, 0x22u, 0x02u
    };
    size_t wr = 0u;
    assert(gbt_cdev_write(&cdev, &io, write_bd, sizeof(write_bd), &wr) == GBT_CDEV_OK);
    assert(wr == sizeof(write_bd));
    assert(u.tx_len == 0u); /* synthetic, zero UART TX */

    /* First opener crashes mid-way through a standard H4 CMD frame (only 2 bytes sent). */
    const uint8_t partial_cmd[2] = { 0x01u, 0x01u };
    assert(gbt_cdev_write(&cdev, &io, partial_cmd, sizeof(partial_cmd), &wr) == GBT_CDEV_OK);
    assert(wr == 2u);
    assert(cdev.shim.tx_pos == 2u);

    /* Close resets partial TX framing & stale unread CC without touching link/IBS/override. */
    assert(gbt_cdev_close(&cdev) == GBT_CDEV_OK);
    assert(cdev.shim.tx_pos == 0u);
    assert(cdev.link_ready == 1u);
    assert(u.ibs.enabled == 1u);
    assert(cdev.shim.has_bdaddr_override == 1u);
    assert(gbt_h4_shim_rx_available(&cdev.shim) == 0u);
    assert(u.tx_calls == 0u);

    /* Second opener immediately sends a complete HCI_Read_Local_Version (0x1001). */
    assert(gbt_cdev_open(&cdev, GBT_CDEV_O_RDWR) == GBT_CDEV_OK);
    const uint8_t read_ver[4] = { 0x01u, 0x01u, 0x10u, 0x00u };
    assert(gbt_cdev_write(&cdev, &io, read_ver, sizeof(read_ver), &wr) == GBT_CDEV_OK);
    assert(wr == 4u);
    assert(u.tx_len == 4u);
    assert(memcmp(u.tx_log, read_ver, 4u) == 0);

    struct gbt_cdev_stats st;
    gbt_cdev_get_stats(&cdev, &st);
    assert(st.tx_partial_resets == 1u);
    assert(st.flushes == 1u);
    assert(st.shim.cmd_forwarded == 1u);
    assert(st.shim.vendor_intercepted == 1u);
    printf("[PASS] close recovery from partial H4 CMD without link teardown\n");
}

static void test_broadcom_vendor_synthesis_zero_uart_tx(void)
{
    struct gbt_cdev cdev;
    struct mock_uart u;
    memset(&u, 0, sizeof(u));
    gbt_ibs_reset(&u.ibs, 1u);
    struct gbt_hci_io io = make_io(&u);

    gbt_cdev_init(&cdev, 1u, 1u);
    gbt_cdev_set_link_ready(&cdev, 1u);
    assert(gbt_cdev_open(&cdev, GBT_CDEV_O_RDWR) == GBT_CDEV_OK);

    /* 1. 0xFC2E Download Minidriver */
    const uint8_t cmd_fc2e[4] = { 0x01u, 0x2eu, 0xfcu, 0x00u };
    size_t wr = 0u, got = 0u;
    uint8_t resp[32];
    assert(gbt_cdev_write(&cdev, &io, cmd_fc2e, sizeof(cmd_fc2e), &wr) == GBT_CDEV_OK);
    assert(wr == 4u);
    assert((gbt_cdev_poll_mask(&cdev) & GBT_CDEV_POLLIN) != 0u);
    assert(gbt_cdev_read(&cdev, resp, sizeof(resp), &got) == GBT_CDEV_OK);
    assert(got == 7u);
    assert(resp[0] == 0x04u && resp[1] == 0x0eu && resp[2] == 0x04u && resp[3] == 0x01u);
    assert(resp[4] == 0x2eu && resp[5] == 0xfcu && resp[6] == 0x00u);

    /* 2. 0xFC18 Update UART Baud (3,000,000 bps LE) */
    const uint8_t cmd_fc18[10] = {
        0x01u, 0x18u, 0xfcu, 0x06u,
        0x00u, 0x00u, 0xc0u, 0xc6u, 0x2du, 0x00u
    };
    assert(gbt_cdev_write(&cdev, &io, cmd_fc18, sizeof(cmd_fc18), &wr) == GBT_CDEV_OK);
    assert(wr == sizeof(cmd_fc18));
    assert(gbt_cdev_read(&cdev, resp, sizeof(resp), &got) == GBT_CDEV_OK);
    assert(got == 7u);
    assert(resp[0] == 0x04u && resp[1] == 0x0eu && resp[4] == 0x18u && resp[5] == 0xfcu && resp[6] == 0x00u);

    /* 3. 0xFC01 Write BD_ADDR (02:47:49:55:4c:02 wire LSB-first) */
    const uint8_t cmd_fc01[10] = {
        0x01u, 0x01u, 0xfcu, 0x06u,
        0x02u, 0x4cu, 0x55u, 0x49u, 0x47u, 0x02u
    };
    assert(gbt_cdev_write(&cdev, &io, cmd_fc01, sizeof(cmd_fc01), &wr) == GBT_CDEV_OK);
    assert(wr == sizeof(cmd_fc01));
    assert(gbt_cdev_read(&cdev, resp, sizeof(resp), &got) == GBT_CDEV_OK);
    assert(got == 7u);
    assert(resp[0] == 0x04u && resp[1] == 0x0eu && resp[4] == 0x01u && resp[5] == 0xfcu && resp[6] == 0x00u);

    /* Confirm zero UART TX occurred for all three vendor commands. */
    assert(u.tx_calls == 0u);
    assert(u.tx_len == 0u);

    struct gbt_cdev_stats st;
    gbt_cdev_get_stats(&cdev, &st);
    assert(st.tx_bytes == 24u);
    assert(st.rx_bytes == 21u);
    assert(st.rx_wakeups == 3u);
    assert(st.shim.vendor_intercepted == 3u);
    assert(st.shim.last_host_baud == 3000000u);
    assert(st.shim.bdaddr_writes == 1u);
    printf("[PASS] Broadcom 0xFC2E/0xFC18/0xFC01 synthesis with zero UART TX\n");
}

static void test_read_bdaddr_placeholder_rewrite(void)
{
    struct gbt_cdev cdev;
    struct mock_uart u;
    memset(&u, 0, sizeof(u));
    gbt_ibs_reset(&u.ibs, 1u);
    struct gbt_hci_io io = make_io(&u);

    gbt_cdev_init(&cdev, 1u, 1u);
    gbt_cdev_set_link_ready(&cdev, 1u);
    assert(gbt_cdev_open(&cdev, GBT_CDEV_O_RDWR) == GBT_CDEV_OK);

    /* WCN7850 placeholder 00:00:00:00:5a:ad (wire LSB-first: ad 5a 00 00 00 00). */
    const uint8_t evt_placeholder[13] = {
        0x04u, 0x0eu, 0x0au, 0x01u, 0x09u, 0x10u, 0x00u,
        0xadu, 0x5au, 0x00u, 0x00u, 0x00u, 0x00u
    };
    assert(gbt_cdev_rx_feed(&cdev, &io, evt_placeholder, sizeof(evt_placeholder)) == GBT_CDEV_OK);

    uint8_t out[32];
    size_t got = 0u;
    assert(gbt_cdev_read(&cdev, out, sizeof(out), &got) == GBT_CDEV_OK);
    assert(got == 13u);
    const uint8_t expected_def[6] = { 0x02u, 0x4cu, 0x55u, 0x49u, 0x47u, 0x02u };
    assert(memcmp(out + 7u, expected_def, 6u) == 0);

    /* Now host sends 0xFC01 override and controller sends all-00s placeholder. */
    const uint8_t cmd_fc01[10] = {
        0x01u, 0x01u, 0xfcu, 0x06u,
        0x11u, 0x22u, 0x33u, 0x44u, 0x55u, 0x06u
    };
    size_t wr = 0u;
    assert(gbt_cdev_write(&cdev, &io, cmd_fc01, sizeof(cmd_fc01), &wr) == GBT_CDEV_OK);
    assert(gbt_cdev_read(&cdev, out, sizeof(out), &got) == GBT_CDEV_OK);
    assert(got == 7u);

    const uint8_t evt_zero[13] = {
        0x04u, 0x0eu, 0x0au, 0x01u, 0x09u, 0x10u, 0x00u,
        0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u
    };
    assert(gbt_cdev_rx_feed(&cdev, &io, evt_zero, sizeof(evt_zero)) == GBT_CDEV_OK);
    assert(gbt_cdev_read(&cdev, out, sizeof(out), &got) == GBT_CDEV_OK);
    assert(got == 13u);
    assert(memcmp(out + 7u, cmd_fc01 + 4u, 6u) == 0);

    struct gbt_cdev_stats st;
    gbt_cdev_get_stats(&cdev, &st);
    assert(st.shim.bdaddr_rewritten == 2u);
    printf("[PASS] 0x1009 Read_BD_ADDR placeholder rewrite and override\n");
}

static void test_ibs_stripping_fragmented_preserves_acl_payload(void)
{
    struct gbt_cdev cdev;
    struct mock_uart u;
    memset(&u, 0, sizeof(u));
    gbt_ibs_reset(&u.ibs, 1u);
    struct gbt_hci_io io = make_io(&u);

    gbt_cdev_init(&cdev, 1u, 1u);
    gbt_cdev_set_link_ready(&cdev, 1u);
    assert(gbt_cdev_open(&cdev, GBT_CDEV_O_RDWR) == GBT_CDEV_OK);

    /* Interleave IBS bytes (0xFE, 0xFD, 0xFC) around an ACL frame containing 0xFD/0xFE/0xFC. */
    const uint8_t raw_stream[] = {
        0xfeu, 0xfdu, 0xfcu,
        0x02u, 0x40u, 0x00u, 0x06u, 0x00u,             /* H4 ACL hdr: handle=0x0040, len=6 */
        0xfdu, 0xfeu, 0xfcu, 0x01u, 0xfdu, 0xfeu,      /* ACL payload with IBS-like bytes */
        0xfeu, 0xfdu,
        0x04u, 0x0eu, 0x04u, 0x01u, 0x03u, 0x0cu, 0x00u /* HCI_Reset CC */
    };

    /* Feed in tiny fragmented 1..3 byte chunks. */
    size_t pos = 0u;
    size_t chunk_sz = 1u;
    while (pos < sizeof(raw_stream)) {
        size_t n = sizeof(raw_stream) - pos;
        if (n > chunk_sz) n = chunk_sz;
        assert(gbt_cdev_rx_feed(&cdev, &io, raw_stream + pos, n) == GBT_CDEV_OK);
        pos += n;
        chunk_sz = (chunk_sz % 3u) + 1u;
    }

    /* Confirm controller 0xFD wakes were answered with 0xFC (2x 0xFD in stream). */
    assert(u.tx_len == 2u);
    assert(u.tx_log[0] == 0xfcu && u.tx_log[1] == 0xfcu);

    const uint8_t expected_pure_h4[] = {
        0x02u, 0x40u, 0x00u, 0x06u, 0x00u,
        0xfdu, 0xfeu, 0xfcu, 0x01u, 0xfdu, 0xfeu,
        0x04u, 0x0eu, 0x04u, 0x01u, 0x03u, 0x0cu, 0x00u
    };
    uint8_t out[64];
    size_t got = 0u;
    assert(gbt_cdev_read(&cdev, out, sizeof(out), &got) == GBT_CDEV_OK);
    assert(got == sizeof(expected_pure_h4));
    assert(memcmp(out, expected_pure_h4, sizeof(expected_pure_h4)) == 0);

    struct gbt_cdev_stats st;
    gbt_cdev_get_stats(&cdev, &st);
    assert(st.shim.ibs_bytes_stripped == 5u);
    assert(st.shim.acl_rx_forwarded == 1u);
    assert(st.shim.evt_forwarded == 1u);
    assert(st.rx_wakeups == 2u);
    printf("[PASS] IBS stripping across fragments preserving 0xFD/0xFE in ACL\n");
}

static void test_termios_and_selective_tiocflush(void)
{
    struct gbt_cdev cdev;
    struct mock_uart u;
    memset(&u, 0, sizeof(u));
    gbt_ibs_reset(&u.ibs, 1u);
    struct gbt_hci_io io = make_io(&u);

    gbt_cdev_init(&cdev, 1u, 1u);
    gbt_cdev_set_link_ready(&cdev, 1u);
    assert(gbt_cdev_open(&cdev, GBT_CDEV_O_RDWR) == GBT_CDEV_OK);

    /* TIOCGETA returns locked 3.2 Mbps default. */
    struct gbt_cdev_termios t;
    assert(gbt_cdev_ioctl(&cdev, GBT_CDEV_IOC_TIOCGETA, &t) == GBT_CDEV_OK);
    assert(t.c_ispeed == GBT_CDEV_HW_BAUD);
    assert(t.c_ospeed == GBT_CDEV_HW_BAUD);
    assert((t.c_cflag & GBT_CDEV_CRTSCTS) != 0u);

    /* TIOCSETA clamps out-of-range speeds and echoes valid speeds without UART TX. */
    t.c_ispeed = 100u;        /* below min -> 9600 */
    t.c_ospeed = 9000000u;    /* above max -> 4000000 */
    assert(gbt_cdev_ioctl(&cdev, GBT_CDEV_IOC_TIOCSETA, &t) == GBT_CDEV_OK);
    struct gbt_cdev_termios t2;
    assert(gbt_cdev_ioctl(&cdev, GBT_CDEV_IOC_TIOCGETA, &t2) == GBT_CDEV_OK);
    assert(t2.c_ispeed == GBT_CDEV_MIN_BAUD);
    assert(t2.c_ospeed == GBT_CDEV_MAX_BAUD);

    t.c_ispeed = 0u;          /* 0 -> HW_BAUD */
    t.c_ospeed = 115200u;     /* valid echo */
    assert(gbt_cdev_ioctl(&cdev, GBT_CDEV_IOC_TIOCSETAW, &t) == GBT_CDEV_OK);
    assert(gbt_cdev_ioctl(&cdev, GBT_CDEV_IOC_TIOCGETA, &t2) == GBT_CDEV_OK);
    assert(t2.c_ispeed == GBT_CDEV_HW_BAUD);
    assert(t2.c_ospeed == 115200u);
    assert(u.tx_calls == 0u);

    /* Stage both partial TX frame and queued RX event. */
    const uint8_t partial_tx[2] = { 0x01u, 0x03u };
    size_t wr = 0u;
    assert(gbt_cdev_write(&cdev, &io, partial_tx, sizeof(partial_tx), &wr) == GBT_CDEV_OK);
    const uint8_t evt[7] = { 0x04u, 0x0eu, 0x04u, 0x01u, 0x03u, 0x0cu, 0x00u };
    assert(gbt_cdev_rx_feed(&cdev, &io, evt, sizeof(evt)) == GBT_CDEV_OK);

    uint32_t fion = 0u;
    assert(gbt_cdev_ioctl(&cdev, GBT_CDEV_IOC_FIONREAD, &fion) == GBT_CDEV_OK);
    assert(fion == 7u);

    /* FWRITE flush clears partial TX only, preserving queued RX bytes. */
    uint32_t dir = GBT_CDEV_FWRITE;
    assert(gbt_cdev_ioctl(&cdev, GBT_CDEV_IOC_TIOCFLUSH, &dir) == GBT_CDEV_OK);
    assert(cdev.shim.tx_pos == 0u);
    assert(gbt_h4_shim_rx_available(&cdev.shim) == 7u);

    /* FREAD flush clears queued RX ring only, preserving a new partial TX frame. */
    assert(gbt_cdev_write(&cdev, &io, partial_tx, sizeof(partial_tx), &wr) == GBT_CDEV_OK);
    dir = GBT_CDEV_FREAD;
    assert(gbt_cdev_ioctl(&cdev, GBT_CDEV_IOC_TIOCFLUSH, &dir) == GBT_CDEV_OK);
    assert(gbt_h4_shim_rx_available(&cdev.shim) == 0u);
    assert(cdev.shim.tx_pos == 2u);
    assert((gbt_cdev_poll_mask(&cdev) & GBT_CDEV_POLLIN) == 0u);

    /* TIOCSETAF applies termios AND flushes both directions. */
    assert(gbt_cdev_rx_feed(&cdev, &io, evt, sizeof(evt)) == GBT_CDEV_OK);
    assert(gbt_cdev_ioctl(&cdev, GBT_CDEV_IOC_TIOCSETAF, &t) == GBT_CDEV_OK);
    assert(cdev.shim.tx_pos == 0u);
    assert(gbt_h4_shim_rx_available(&cdev.shim) == 0u);

    /* Unknown ioctl returns ENOTTY. */
    assert(gbt_cdev_ioctl(&cdev, 0x99u, NULL) == GBT_CDEV_ENOTTY);

    struct gbt_cdev_stats st;
    gbt_cdev_get_stats(&cdev, &st);
    assert(st.termios_sets == 3u);
    assert(st.flushes == 3u);
    assert(st.tx_partial_resets == 2u);
    assert(st.hw_baud_locked == GBT_CDEV_HW_BAUD);
    printf("[PASS] termios clamping/echo and selective FREAD/FWRITE TIOCFLUSH\n");
}

static void test_poll_mask_errors_and_rx_ring_overflow(void)
{
    struct gbt_cdev cdev;
    struct mock_uart u;
    memset(&u, 0, sizeof(u));
    gbt_ibs_reset(&u.ibs, 1u);
    struct gbt_hci_io io = make_io(&u);

    gbt_cdev_init(&cdev, 1u, 1u);
    gbt_cdev_set_link_ready(&cdev, 1u);
    assert(gbt_cdev_open(&cdev, GBT_CDEV_O_RDWR) == GBT_CDEV_OK);

    /* Fill 4 KiB RX ring with 4 x 1005-byte ACL frames (4020 bytes), then overflow with 5th. */
    uint8_t acl[5u + 1000u];
    acl[0] = 0x02u;
    acl[1] = 0x01u;
    acl[2] = 0x00u;
    acl[3] = (uint8_t)(1000u & 0xffu);
    acl[4] = (uint8_t)((1000u >> 8) & 0xffu);
    for (size_t i = 0u; i < 1000u; i++)
        acl[5u + i] = (uint8_t)(i & 0xffu);

    for (unsigned k = 0u; k < 4u; k++)
        assert(gbt_cdev_rx_feed(&cdev, &io, acl, sizeof(acl)) == GBT_CDEV_OK);

    assert(gbt_h4_shim_rx_available(&cdev.shim) == 4u * sizeof(acl));
    assert(gbt_cdev_poll_mask(&cdev) == (GBT_CDEV_POLLIN | GBT_CDEV_POLLOUT));

    /* 5th frame overflows the 4096-byte ring -> ENOSPC and exact counter match. */
    assert(gbt_cdev_rx_feed(&cdev, &io, acl, sizeof(acl)) == GBT_CDEV_ENOSPC);
    assert(gbt_h4_shim_rx_available(&cdev.shim) == 4u * sizeof(acl));

    /* Drain all 4 intact frames (zero torn frames!). */
    uint8_t rx[1024];
    for (unsigned k = 0u; k < 4u; k++) {
        size_t got = 0u;
        assert(gbt_cdev_read(&cdev, rx, sizeof(acl), &got) == GBT_CDEV_OK);
        assert(got == sizeof(acl));
        assert(memcmp(rx, acl, sizeof(acl)) == 0);
    }
    assert(gbt_cdev_poll_mask(&cdev) == GBT_CDEV_POLLOUT);

    /* Bounded write chunk check: > 512 bytes reports exact chunk written. */
    uint8_t big_acl[600];
    memset(big_acl, 0u, sizeof(big_acl));
    big_acl[0] = 0x02u;
    big_acl[1] = 0x01u;
    big_acl[2] = 0x00u;
    big_acl[3] = (uint8_t)(595u & 0xffu);
    big_acl[4] = (uint8_t)((595u >> 8) & 0xffu);
    size_t wr = 0u;
    assert(gbt_cdev_write(&cdev, &io, big_acl, sizeof(big_acl), &wr) == GBT_CDEV_OK);
    assert(wr == GBT_CDEV_MAX_WRITE_CHUNK);

    /* Inject UART TX failure on completion -> POLLERR raised, error propagated. */
    u.force_tx_err = GBT_HCI_IO;
    assert(gbt_cdev_write(&cdev, &io, big_acl + wr, sizeof(big_acl) - wr, &wr) == GBT_CDEV_EIO);
    assert(wr == sizeof(big_acl) - GBT_CDEV_MAX_WRITE_CHUNK);
    assert((gbt_cdev_poll_mask(&cdev) & GBT_CDEV_POLLERR) != 0u);

    /* Link drop raises POLLHUP alongside POLLERR. */
    gbt_cdev_set_link_ready(&cdev, 0u);
    assert(gbt_cdev_poll_mask(&cdev) == (GBT_CDEV_POLLHUP | GBT_CDEV_POLLERR));

    /* FWRITE flush clears sticky error after link comes back. */
    gbt_cdev_set_link_ready(&cdev, 1u);
    assert(gbt_cdev_poll_mask(&cdev) == GBT_CDEV_POLLOUT);

    struct gbt_cdev_stats st;
    gbt_cdev_get_stats(&cdev, &st);
    assert(st.rx_ring_overflows == 1u);
    assert(st.shim.rx_ring_drops == 1u);
    assert(st.io_errors == 1u);
    assert(st.shim.tx_io_errors == 1u);
    assert(st.tx_bytes == sizeof(big_acl));
    assert(st.rx_bytes == 4u * sizeof(acl));
    printf("[PASS] poll_mask transitions, TX error propagation, chunking, RX overflow\n");
}

int main(void)
{
    test_exclusive_open_and_state_machine();
    test_close_recovers_partial_tx_without_teardown();
    test_broadcom_vendor_synthesis_zero_uart_tx();
    test_read_bdaddr_placeholder_rewrite();
    test_ibs_stripping_fragmented_preserves_acl_payload();
    test_termios_and_selective_tiocflush();
    test_poll_mask_errors_and_rx_ring_overflow();
    printf("ALL 7 GIULIA BT CDEV TESTS PASSED\n");
    return 0;
}
