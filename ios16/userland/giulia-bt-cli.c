/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Standalone iOS 16 arm64 userspace proof-of-concept Bluetooth 5.4 H4 CLI
 * for /dev/cu.bluetooth (Qualcomm WCN7850 via giulia_bt_cdev / giulia_bt_h4_shim).
 *
 * Subcommands:
 *   [--dev <path>] info                 Reset + query local HCI/LMP version & BD_ADDR
 *   [--dev <path>] scan [duration_ms]   Passive BLE scan (200..30000 ms, default 2000)
 *   [--dev <path>] raw <hex-bytes...>   Send raw H4 command (0x01, 1..260 B) & dump event
 *
 * Build standalone on macOS for /var/jb on iOS 16:
 *   ./build-bt-cli.sh /path/to/new-output-dir
 */
#if !defined(__APPLE__) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE 1
#endif

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define GBT_CLI_DEFAULT_DEV       "/dev/cu.bluetooth"

#define GBT_H4_CMD                0x01u
#define GBT_H4_ACL                0x02u
#define GBT_H4_SCO                0x03u
#define GBT_H4_EVT                0x04u
#define GBT_H4_ISO                0x05u

#define GBT_OP_SET_EVENT_MASK     0x0c01u
#define GBT_OP_RESET              0x0c03u
#define GBT_OP_READ_LOCAL_VER     0x1001u
#define GBT_OP_READ_BD_ADDR       0x1009u
#define GBT_OP_LE_SET_EVENT_MASK  0x2001u
#define GBT_OP_LE_SET_SCAN_PARAM  0x200bu
#define GBT_OP_LE_SET_SCAN_ENABLE 0x200cu

#define GBT_EVT_CMD_COMPLETE      0x0eu
#define GBT_EVT_LE_META           0x3eu
#define GBT_LE_SUBEVT_ADV         0x02u
#define GBT_LE_SUBEVT_EXT_ADV     0x0du

#define GBT_AD_SHORT_LOCAL_NAME   0x08u
#define GBT_AD_COMPLETE_NAME      0x09u

#define GBT_CLI_CMD_TIMEOUT_MS    1000u
#define GBT_CLI_SCAN_DEFAULT_MS   2000u
#define GBT_CLI_SCAN_MIN_MS       200u
#define GBT_CLI_SCAN_MAX_MS       30000u
#define GBT_CLI_RAW_MIN_BYTES     1u
#define GBT_CLI_RAW_MAX_BYTES     260u
#define GBT_CLI_POLL_SLICE_MS     100u
#define GBT_CLI_MAX_DEVS          128u
#define GBT_CLI_NAME_MAX          48u

struct hci_event {
    uint8_t evt_code;
    uint8_t plen;
    uint8_t payload[255];
};

struct ble_device {
    uint8_t  addr[6];
    uint8_t  addr_type;
    uint8_t  is_ext;
    int8_t   last_rssi;
    uint8_t  has_name;
    uint8_t  name_complete;
    uint32_t seen_count;
    char     name[GBT_CLI_NAME_MAX];
};

static volatile sig_atomic_t g_stop_requested = 0;

static void bt_on_signal(int sig)
{
    (void)sig;
    g_stop_requested = 1;
}

static void bt_install_signals(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = bt_on_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0; /* No SA_RESTART so poll()/read() wake immediately on SIGINT/SIGTERM. */
    (void)sigaction(SIGINT, &sa, NULL);
    (void)sigaction(SIGTERM, &sa, NULL);
}

static uint16_t bt_rd_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint64_t bt_now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0ULL;
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

static int bt_parse_u32(const char *s, uint32_t min_v, uint32_t max_v, uint32_t *out)
{
    char *end = NULL;
    unsigned long val;

    if (!s || s[0] == '\0' || s[0] == '-' || !out)
        return -1;
    errno = 0;
    val = strtoul(s, &end, 0);
    if (errno != 0 || end == s || *end != '\0' || val < min_v || val > max_v)
        return -1;
    *out = (uint32_t)val;
    return 0;
}

static const char *bt_hci_ver_str(uint8_t v)
{
    switch (v) {
    case 0x06u: return "4.0";
    case 0x07u: return "4.1";
    case 0x08u: return "4.2";
    case 0x09u: return "5.0";
    case 0x0au: return "5.1";
    case 0x0bu: return "5.2";
    case 0x0cu: return "5.3";
    case 0x0du: return "5.4";
    case 0x0eu: return "6.0";
    default:    return "unknown";
    }
}

static const char *bt_mfg_str(uint16_t mfg)
{
    switch (mfg) {
    case 0x000au: return "Qualcomm/CSR";
    case 0x000fu: return "Broadcom";
    case 0x001du: return "Qualcomm";
    case 0x004cu: return "Apple";
    default:      return "other";
    }
}

static const char *bt_addr_type_str(uint8_t t)
{
    switch (t) {
    case 0x00u: return "public";
    case 0x01u: return "random";
    case 0x02u: return "rpa-pub";
    case 0x03u: return "rpa-rnd";
    case 0xffu: return "anon";
    default:    return "unk";
    }
}

static int bt_open_device(const char *dev_path)
{
    int fd;
    struct termios t;
    int avail = 0;

    fd = open(dev_path, O_RDWR | O_NOCTTY);
    if (fd < 0) {
        fprintf(stderr, "FAIL: open(%s): %s\n", dev_path, strerror(errno));
        return -1;
    }

    if (tcgetattr(fd, &t) < 0) {
        fprintf(stderr, "FAIL: tcgetattr(%s): %s\n", dev_path, strerror(errno));
        close(fd);
        return -1;
    }

    t.c_iflag &= ~(tcflag_t)(IGNBRK | BRKINT | PARMRK | ISTRIP |
                             INLCR | IGNCR | ICRNL | IXON);
    t.c_oflag &= ~(tcflag_t)OPOST;
    t.c_lflag &= ~(tcflag_t)(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
    t.c_cflag &= ~(tcflag_t)(CSIZE | PARENB | CSTOPB);
    t.c_cflag |= (tcflag_t)(CS8 | CREAD | CLOCAL);
    t.c_cc[VMIN] = 1;
    t.c_cc[VTIME] = 0;

    if (tcsetattr(fd, TCSANOW, &t) < 0) {
        fprintf(stderr, "FAIL: tcsetattr(%s): %s\n", dev_path, strerror(errno));
        close(fd);
        return -1;
    }

    if (ioctl(fd, FIONREAD, &avail) < 0) {
        fprintf(stderr, "FAIL: ioctl(%s, FIONREAD): %s\n", dev_path, strerror(errno));
        close(fd);
        return -1;
    }
    return fd;
}

static int bt_write_all(int fd, const uint8_t *buf, size_t len, uint32_t timeout_ms,
                        bool ignore_stop)
{
    uint64_t deadline = bt_now_ms() + (uint64_t)timeout_ms;
    size_t sent = 0u;

    while (sent < len) {
        struct pollfd pfd;
        uint64_t now;
        int wait_ms;
        int pr;
        ssize_t n;

        if (!ignore_stop && g_stop_requested)
            return -1;
        now = bt_now_ms();
        if (now >= deadline) {
            errno = ETIMEDOUT;
            return -1;
        }
        wait_ms = (deadline - now > (uint64_t)GBT_CLI_POLL_SLICE_MS) ?
                  (int)GBT_CLI_POLL_SLICE_MS : (int)(deadline - now);

        pfd.fd = fd;
        pfd.events = POLLOUT;
        pfd.revents = 0;
        pr = poll(&pfd, 1, wait_ms);
        if (pr < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (pr == 0)
            continue;
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            errno = EIO;
            return -1;
        }
        n = write(fd, buf + sent, len - sent);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                continue;
            return -1;
        }
        if (n == 0) {
            errno = EIO;
            return -1;
        }
        sent += (size_t)n;
    }
    return 0;
}

/* Returns 1 on exact read, 0 on timeout or stop request, -1 on EOF/error. */
static int bt_read_exact(int fd, uint8_t *buf, size_t len, uint64_t deadline_ms,
                         bool ignore_stop)
{
    size_t got = 0u;

    while (got < len) {
        struct pollfd pfd;
        uint64_t now;
        int wait_ms;
        int pr;
        ssize_t n;

        if (!ignore_stop && g_stop_requested)
            return 0;
        now = bt_now_ms();
        if (now >= deadline_ms)
            return 0;
        wait_ms = (deadline_ms - now > (uint64_t)GBT_CLI_POLL_SLICE_MS) ?
                  (int)GBT_CLI_POLL_SLICE_MS : (int)(deadline_ms - now);

        pfd.fd = fd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        pr = poll(&pfd, 1, wait_ms);
        if (pr < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (pr == 0)
            continue;
        if (pfd.revents & (POLLERR | POLLNVAL)) {
            errno = EIO;
            return -1;
        }
        if ((pfd.revents & POLLHUP) && !(pfd.revents & POLLIN)) {
            errno = EIO;
            return -1;
        }
        n = read(fd, buf + got, len - got);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                continue;
            return -1;
        }
        if (n == 0)
            return -1;
        got += (size_t)n;
    }
    return 1;
}

static int bt_skip_exact(int fd, size_t len, uint64_t deadline_ms, bool ignore_stop)
{
    uint8_t sink[256];
    size_t rem = len;

    while (rem > 0u) {
        size_t chunk = rem > sizeof(sink) ? sizeof(sink) : rem;
        int rr = bt_read_exact(fd, sink, chunk, deadline_ms, ignore_stop);
        if (rr <= 0)
            return rr;
        rem -= chunk;
    }
    return 1;
}

/* Read one H4 Event packet (0x04), safely skipping ACL (0x02), SCO (0x03), and ISO (0x05)
 * packets by their wire lengths. Returns 1 on event, 0 on timeout/stop, -1 on EOF/error. */
static int bt_read_h4_event(int fd, struct hci_event *ev, uint64_t deadline_ms,
                            bool ignore_stop)
{
    memset(ev, 0, sizeof(*ev));

    for (;;) {
        uint8_t ptype = 0u;
        int rr = bt_read_exact(fd, &ptype, 1u, deadline_ms, ignore_stop);
        if (rr <= 0)
            return rr;

        if (ptype == (uint8_t)GBT_H4_EVT) {
            uint8_t hdr[2];
            rr = bt_read_exact(fd, hdr, sizeof(hdr), deadline_ms, true);
            if (rr <= 0)
                return rr;
            ev->evt_code = hdr[0];
            ev->plen = hdr[1];
            if (ev->plen > 0u) {
                rr = bt_read_exact(fd, ev->payload, ev->plen, deadline_ms, true);
                if (rr <= 0)
                    return rr;
            }
            return 1;
        }

        if (ptype == (uint8_t)GBT_H4_ACL) {
            uint8_t hdr[4];
            uint16_t dlen;
            rr = bt_read_exact(fd, hdr, sizeof(hdr), deadline_ms, true);
            if (rr <= 0)
                return rr;
            dlen = bt_rd_le16(hdr + 2u);
            rr = bt_skip_exact(fd, dlen, deadline_ms, true);
            if (rr <= 0)
                return rr;
            continue;
        }

        if (ptype == (uint8_t)GBT_H4_SCO) {
            uint8_t hdr[3];
            rr = bt_read_exact(fd, hdr, sizeof(hdr), deadline_ms, true);
            if (rr <= 0)
                return rr;
            rr = bt_skip_exact(fd, hdr[2], deadline_ms, true);
            if (rr <= 0)
                return rr;
            continue;
        }

        if (ptype == (uint8_t)GBT_H4_ISO) {
            uint8_t hdr[4];
            uint16_t dlen;
            rr = bt_read_exact(fd, hdr, sizeof(hdr), deadline_ms, true);
            if (rr <= 0)
                return rr;
            dlen = (uint16_t)(bt_rd_le16(hdr + 2u) & 0x3fffu);
            rr = bt_skip_exact(fd, dlen, deadline_ms, true);
            if (rr <= 0)
                return rr;
            continue;
        }
    }
}

static int bt_hci_cmd(int fd, uint16_t opcode, const uint8_t *params, uint8_t plen,
                      struct hci_event *cc_out, uint32_t timeout_ms, bool ignore_stop)
{
    uint8_t pkt[4u + 255u];
    uint64_t deadline;

    pkt[0] = (uint8_t)GBT_H4_CMD;
    pkt[1] = (uint8_t)(opcode & 0xffu);
    pkt[2] = (uint8_t)((opcode >> 8) & 0xffu);
    pkt[3] = plen;
    if (plen > 0u)
        memcpy(pkt + 4u, params, plen);

    if (bt_write_all(fd, pkt, 4u + (size_t)plen, timeout_ms, ignore_stop) != 0) {
        fprintf(stderr, "FAIL: write HCI cmd 0x%04x: %s\n",
                (unsigned)opcode, strerror(errno));
        return -1;
    }

    deadline = bt_now_ms() + (uint64_t)timeout_ms;
    for (;;) {
        struct hci_event ev;
        int rr = bt_read_h4_event(fd, &ev, deadline, ignore_stop);
        if (rr < 0) {
            fprintf(stderr, "FAIL: read error waiting for CC 0x%04x\n", (unsigned)opcode);
            return -1;
        }
        if (rr == 0) {
            fprintf(stderr, "FAIL: timeout waiting for CC 0x%04x\n", (unsigned)opcode);
            return -1;
        }
        if (ev.evt_code == (uint8_t)GBT_EVT_CMD_COMPLETE && ev.plen >= 4u &&
            bt_rd_le16(ev.payload + 1u) == opcode) {
            if (cc_out)
                *cc_out = ev;
            return (int)ev.payload[3];
        }
    }
}

static int bt_cmd_info(int fd)
{
    struct hci_event cc;
    int st;
    uint8_t hci_ver, lmp_ver;
    uint16_t hci_subver, mfg, lmp_subver;
    uint8_t bd[6];

    st = bt_hci_cmd(fd, GBT_OP_RESET, NULL, 0u, &cc, GBT_CLI_CMD_TIMEOUT_MS, false);
    if (st != 0) {
        fprintf(stderr, "FAIL: HCI_Reset status=0x%02x\n", (unsigned)(st & 0xff));
        return 1;
    }

    st = bt_hci_cmd(fd, GBT_OP_READ_LOCAL_VER, NULL, 0u, &cc, GBT_CLI_CMD_TIMEOUT_MS, false);
    if (st != 0 || cc.plen < 12u) {
        fprintf(stderr, "FAIL: HCI_Read_Local_Version_Information status=%d plen=%u\n",
                st, (unsigned)cc.plen);
        return 1;
    }
    hci_ver    = cc.payload[4];
    hci_subver = bt_rd_le16(cc.payload + 5u);
    lmp_ver    = cc.payload[7];
    mfg        = bt_rd_le16(cc.payload + 8u);
    lmp_subver = bt_rd_le16(cc.payload + 10u);

    st = bt_hci_cmd(fd, GBT_OP_READ_BD_ADDR, NULL, 0u, &cc, GBT_CLI_CMD_TIMEOUT_MS, false);
    if (st != 0 || cc.plen < 10u) {
        fprintf(stderr, "FAIL: HCI_Read_BD_ADDR status=%d plen=%u\n",
                st, (unsigned)cc.plen);
        return 1;
    }
    memcpy(bd, cc.payload + 4u, 6u);

    printf("giulia-bt-cli: info\n");
    printf("  hci_version : 0x%02x (Bluetooth %s) hci_subver=0x%04x\n",
           (unsigned)hci_ver, bt_hci_ver_str(hci_ver), (unsigned)hci_subver);
    printf("  lmp_version : 0x%02x (Bluetooth %s) lmp_subver=0x%04x\n",
           (unsigned)lmp_ver, bt_hci_ver_str(lmp_ver), (unsigned)lmp_subver);
    printf("  manufacturer: 0x%04x (%s)\n", (unsigned)mfg, bt_mfg_str(mfg));
    printf("  bd_addr     : %02x:%02x:%02x:%02x:%02x:%02x\n",
           (unsigned)bd[5], (unsigned)bd[4], (unsigned)bd[3],
           (unsigned)bd[2], (unsigned)bd[1], (unsigned)bd[0]);
    return 0;
}

static void bt_extract_ad_name(const uint8_t *ad, size_t ad_len, struct ble_device *dev)
{
    size_t pos = 0u;

    while (pos < ad_len) {
        uint8_t flen = ad[pos];
        uint8_t ftype;
        if (flen == 0u)
            break;
        if ((size_t)flen > (ad_len - pos - 1u))
            break;
        ftype = ad[pos + 1u];
        if ((ftype == (uint8_t)GBT_AD_SHORT_LOCAL_NAME ||
             ftype == (uint8_t)GBT_AD_COMPLETE_NAME) && flen > 1u) {
            bool is_complete = (ftype == (uint8_t)GBT_AD_COMPLETE_NAME);
            if (!dev->has_name || (is_complete && !dev->name_complete)) {
                size_t nlen = (size_t)(flen - 1u);
                size_t i;
                if (nlen >= sizeof(dev->name))
                    nlen = sizeof(dev->name) - 1u;
                for (i = 0u; i < nlen; i++) {
                    uint8_t c = ad[pos + 2u + i];
                    dev->name[i] = (c >= 0x20u && c <= 0x7eu) ? (char)c : '?';
                }
                dev->name[nlen] = '\0';
                dev->has_name = 1u;
                if (is_complete)
                    dev->name_complete = 1u;
            }
        }
        pos += 1u + (size_t)flen;
    }
}

static void bt_record_adv(struct ble_device *devs, size_t *dev_count,
                          const uint8_t addr[6], uint8_t addr_type,
                          uint8_t is_ext, int8_t rssi,
                          const uint8_t *ad, size_t ad_len)
{
    size_t i;

    for (i = 0u; i < *dev_count; i++) {
        if (memcmp(devs[i].addr, addr, 6u) == 0) {
            devs[i].last_rssi = rssi;
            devs[i].seen_count++;
            if (is_ext)
                devs[i].is_ext = 1u;
            if (ad && ad_len > 0u)
                bt_extract_ad_name(ad, ad_len, &devs[i]);
            return;
        }
    }

    if (*dev_count < GBT_CLI_MAX_DEVS) {
        struct ble_device *d = &devs[(*dev_count)++];
        memset(d, 0, sizeof(*d));
        memcpy(d->addr, addr, 6u);
        d->addr_type = addr_type;
        d->is_ext = is_ext;
        d->last_rssi = rssi;
        d->seen_count = 1u;
        if (ad && ad_len > 0u)
            bt_extract_ad_name(ad, ad_len, d);
    }
}

static void bt_parse_le_meta(const struct hci_event *ev,
                             struct ble_device *devs, size_t *dev_count,
                             uint32_t *reports_out)
{
    uint8_t sub;
    uint8_t num;
    size_t pos = 2u;
    size_t plen = (size_t)ev->plen;
    unsigned r;

    if (plen < 2u)
        return;
    sub = ev->payload[0];
    num = ev->payload[1];

    if (sub == (uint8_t)GBT_LE_SUBEVT_ADV) {
        for (r = 0u; r < (unsigned)num; r++) {
            uint8_t addr_type, dlen;
            const uint8_t *addr;
            int8_t rssi;

            if (plen - pos < 10u)
                return;
            addr_type = ev->payload[pos + 1u];
            addr = ev->payload + pos + 2u;
            dlen = ev->payload[pos + 8u];
            if ((size_t)dlen > (plen - pos - 10u))
                return;
            rssi = (int8_t)ev->payload[pos + 9u + (size_t)dlen];
            (*reports_out)++;
            bt_record_adv(devs, dev_count, addr, addr_type, 0u, rssi,
                          ev->payload + pos + 9u, (size_t)dlen);
            pos += 10u + (size_t)dlen;
        }
    } else if (sub == (uint8_t)GBT_LE_SUBEVT_EXT_ADV) {
        for (r = 0u; r < (unsigned)num; r++) {
            uint8_t addr_type, dlen;
            const uint8_t *addr;
            int8_t rssi;

            if (plen - pos < 24u)
                return;
            addr_type = ev->payload[pos + 2u];
            addr = ev->payload + pos + 3u;
            rssi = (int8_t)ev->payload[pos + 13u];
            dlen = ev->payload[pos + 23u];
            if ((size_t)dlen > (plen - pos - 24u))
                return;
            (*reports_out)++;
            bt_record_adv(devs, dev_count, addr, addr_type, 1u, rssi,
                          ev->payload + pos + 24u, (size_t)dlen);
            pos += 24u + (size_t)dlen;
        }
    }
}

static int bt_cmd_scan(int fd, int argc, char **argv)
{
    uint32_t duration_ms = GBT_CLI_SCAN_DEFAULT_MS;
    static const uint8_t evt_mask[8] = {
        0xffu, 0xffu, 0xfbu, 0xffu, 0x07u, 0xf8u, 0xbfu, 0x3du
    };
    static const uint8_t le_mask[8] = {
        0x1fu, 0x10u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u
    };
    /* Passive scan (0x00), interval=0x0060 (60ms), window=0x0030 (30ms), public, accept-all. */
    static const uint8_t scan_params[7] = {
        0x00u, 0x60u, 0x00u, 0x30u, 0x00u, 0x00u, 0x00u
    };
    static const uint8_t scan_on[2]  = { 0x01u, 0x00u };
    static const uint8_t scan_off[2] = { 0x00u, 0x00u };
    struct ble_device devs[GBT_CLI_MAX_DEVS];
    size_t dev_count = 0u;
    uint32_t reports = 0u;
    uint64_t t_start, deadline;
    int st;
    int rc = 0;
    size_t i;

    if (argc >= 1 &&
        bt_parse_u32(argv[0], GBT_CLI_SCAN_MIN_MS, GBT_CLI_SCAN_MAX_MS, &duration_ms) != 0) {
        fprintf(stderr, "FAIL: invalid duration_ms (expected %u..%u)\n",
                GBT_CLI_SCAN_MIN_MS, GBT_CLI_SCAN_MAX_MS);
        return 2;
    }

    /* Enable LE Meta Events (bit 61) and legacy + extended LE advertising subevents. */
    st = bt_hci_cmd(fd, GBT_OP_SET_EVENT_MASK, evt_mask, (uint8_t)sizeof(evt_mask),
                    NULL, GBT_CLI_CMD_TIMEOUT_MS, false);
    if (st != 0) {
        fprintf(stderr, "FAIL: HCI_Set_Event_Mask status=0x%02x\n", (unsigned)(st & 0xff));
        return 1;
    }
    st = bt_hci_cmd(fd, GBT_OP_LE_SET_EVENT_MASK, le_mask, (uint8_t)sizeof(le_mask),
                    NULL, GBT_CLI_CMD_TIMEOUT_MS, false);
    if (st != 0) {
        fprintf(stderr, "FAIL: HCI_LE_Set_Event_Mask status=0x%02x\n", (unsigned)(st & 0xff));
        return 1;
    }

    st = bt_hci_cmd(fd, GBT_OP_LE_SET_SCAN_PARAM, scan_params, (uint8_t)sizeof(scan_params),
                    NULL, GBT_CLI_CMD_TIMEOUT_MS, false);
    if (st != 0) {
        fprintf(stderr, "FAIL: HCI_LE_Set_Scan_Parameters status=0x%02x\n", (unsigned)(st & 0xff));
        return 1;
    }

    st = bt_hci_cmd(fd, GBT_OP_LE_SET_SCAN_ENABLE, scan_on, (uint8_t)sizeof(scan_on),
                    NULL, GBT_CLI_CMD_TIMEOUT_MS, false);
    if (st != 0) {
        fprintf(stderr, "FAIL: HCI_LE_Set_Scan_Enable(1) status=0x%02x\n", (unsigned)(st & 0xff));
        return 1;
    }

    t_start = bt_now_ms();
    deadline = t_start + (uint64_t)duration_ms;
    while (!g_stop_requested && bt_now_ms() < deadline) {
        struct hci_event ev;
        int rr = bt_read_h4_event(fd, &ev, deadline, false);
        if (rr < 0) {
            fprintf(stderr, "FAIL: read error during BLE scan\n");
            rc = 1;
            break;
        }
        if (rr == 0)
            break;
        if (ev.evt_code == (uint8_t)GBT_EVT_LE_META)
            bt_parse_le_meta(&ev, devs, &dev_count, &reports);
    }

    /* Always disable scanning cleanly, even after SIGINT/SIGTERM. */
    st = bt_hci_cmd(fd, GBT_OP_LE_SET_SCAN_ENABLE, scan_off, (uint8_t)sizeof(scan_off),
                    NULL, 500u, true);
    if (st != 0) {
        fprintf(stderr, "WARN: HCI_LE_Set_Scan_Enable(0) status=0x%02x\n", (unsigned)(st & 0xff));
        if (rc == 0)
            rc = 1;
    }

    printf("giulia-bt-cli: scan duration_ms=%u elapsed_ms=%llu reports=%u unique=%zu interrupted=%d\n",
           (unsigned)duration_ms,
           (unsigned long long)(bt_now_ms() - t_start),
           (unsigned)reports,
           dev_count,
           g_stop_requested ? 1 : 0);
    printf("%-17s  %-7s  %-4s  %5s  %4s  %s\n",
           "MAC", "TYPE", "MODE", "RSSI", "SEEN", "NAME");
    for (i = 0u; i < dev_count; i++) {
        const struct ble_device *d = &devs[i];
        printf("%02x:%02x:%02x:%02x:%02x:%02x  %-7s  %-4s  %4ddBm  %4u  %s\n",
               (unsigned)d->addr[5], (unsigned)d->addr[4], (unsigned)d->addr[3],
               (unsigned)d->addr[2], (unsigned)d->addr[1], (unsigned)d->addr[0],
               bt_addr_type_str(d->addr_type),
               d->is_ext ? "ext" : "leg",
               (int)d->last_rssi,
               (unsigned)d->seen_count,
               d->has_name ? d->name : "-");
    }
    return rc;
}

static int bt_hex_val(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static int bt_parse_hex_args(int argc, char **argv, uint8_t *out, size_t cap, size_t *out_len)
{
    size_t n = 0u;
    int i;

    for (i = 0; i < argc; i++) {
        const char *p = argv[i];
        if (!p || p[0] == '\0')
            return -1;
        while (*p != '\0') {
            int hi, lo;
            while (*p == ' ' || *p == '\t' || *p == ':' || *p == '-' || *p == ',')
                p++;
            if (*p == '\0')
                break;
            if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X'))
                p += 2;
            if (p[0] == '\0' || p[1] == '\0')
                return -1;
            hi = bt_hex_val((unsigned char)p[0]);
            lo = bt_hex_val((unsigned char)p[1]);
            if (hi < 0 || lo < 0)
                return -1;
            if (n >= cap)
                return -1;
            out[n++] = (uint8_t)((hi << 4) | lo);
            p += 2;
        }
    }
    *out_len = n;
    return 0;
}

static void bt_dump_hex(const char *prefix, const uint8_t *buf, size_t len)
{
    size_t i;
    printf("%s (%zu bytes):", prefix, len);
    for (i = 0u; i < len; i++)
        printf(" %02x", (unsigned)buf[i]);
    printf("\n");
}

static int bt_cmd_raw(int fd, int argc, char **argv)
{
    uint8_t cmd[GBT_CLI_RAW_MAX_BYTES];
    size_t cmd_len = 0u;
    struct hci_event ev;
    uint8_t raw_evt[3u + 255u];
    uint64_t deadline;
    int rr;

    if (argc < 1) {
        fprintf(stderr, "FAIL: raw requires <hex-bytes...>\n");
        return 2;
    }
    if (bt_parse_hex_args(argc, argv, cmd, sizeof(cmd), &cmd_len) != 0 ||
        cmd_len < GBT_CLI_RAW_MIN_BYTES || cmd_len > GBT_CLI_RAW_MAX_BYTES) {
        fprintf(stderr, "FAIL: raw expects %u..%u valid hex bytes\n",
                GBT_CLI_RAW_MIN_BYTES, GBT_CLI_RAW_MAX_BYTES);
        return 2;
    }
    if (cmd[0] != (uint8_t)GBT_H4_CMD) {
        fprintf(stderr, "FAIL: raw H4 command must start with 0x01 (got 0x%02x)\n",
                (unsigned)cmd[0]);
        return 2;
    }

    if (bt_write_all(fd, cmd, cmd_len, GBT_CLI_CMD_TIMEOUT_MS, false) != 0) {
        fprintf(stderr, "FAIL: write raw H4 command: %s\n", strerror(errno));
        return 1;
    }
    bt_dump_hex("tx", cmd, cmd_len);

    deadline = bt_now_ms() + (uint64_t)GBT_CLI_CMD_TIMEOUT_MS;
    rr = bt_read_h4_event(fd, &ev, deadline, false);
    if (rr < 0) {
        fprintf(stderr, "FAIL: read error waiting for H4 event\n");
        return 1;
    }
    if (rr == 0) {
        fprintf(stderr, "FAIL: timeout waiting for H4 event (1000 ms)\n");
        return 1;
    }

    raw_evt[0] = (uint8_t)GBT_H4_EVT;
    raw_evt[1] = ev.evt_code;
    raw_evt[2] = ev.plen;
    if (ev.plen > 0u)
        memcpy(raw_evt + 3u, ev.payload, ev.plen);
    bt_dump_hex("rx", raw_evt, 3u + (size_t)ev.plen);
    return 0;
}

static void bt_usage(const char *prog)
{
    fprintf(stderr,
            "usage: %s [--dev <path>] <command> [args]\n"
            "  info                 HCI reset, local version info, and BD_ADDR\n"
            "  scan [duration_ms]   Passive BLE scan (%u..%u ms, default %u)\n"
            "  raw <hex-bytes...>   Send H4 CMD (0x01, %u..%u bytes) & print H4 event\n",
            prog,
            GBT_CLI_SCAN_MIN_MS, GBT_CLI_SCAN_MAX_MS, GBT_CLI_SCAN_DEFAULT_MS,
            GBT_CLI_RAW_MIN_BYTES, GBT_CLI_RAW_MAX_BYTES);
}

int main(int argc, char **argv)
{
    const char *dev_path = GBT_CLI_DEFAULT_DEV;
    const char *cmd;
    int argi = 1;
    int fd;
    int rc = 1;

    if (argi < argc && (strcmp(argv[argi], "-h") == 0 || strcmp(argv[argi], "--help") == 0)) {
        bt_usage(argv[0]);
        return 0;
    }

    if (argi < argc && strcmp(argv[argi], "--dev") == 0) {
        if (argi + 1 >= argc) {
            fprintf(stderr, "FAIL: --dev requires a device path\n");
            return 2;
        }
        dev_path = argv[argi + 1];
        argi += 2;
    }

    if (argi >= argc) {
        bt_usage(argv[0]);
        return 2;
    }
    cmd = argv[argi++];

    if (strcmp(cmd, "info") != 0 && strcmp(cmd, "scan") != 0 && strcmp(cmd, "raw") != 0) {
        bt_usage(argv[0]);
        return 2;
    }

    bt_install_signals();

    fd = bt_open_device(dev_path);
    if (fd < 0)
        return 1;

    if (strcmp(cmd, "info") == 0) {
        rc = bt_cmd_info(fd);
    } else if (strcmp(cmd, "scan") == 0) {
        rc = bt_cmd_scan(fd, argc - argi, argv + argi);
    } else {
        rc = bt_cmd_raw(fd, argc - argi, argv + argi);
    }

    close(fd);
    return rc;
}
