/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host C11 end-to-end runtime verification for SM8650 DWC3 USB CDC-NCM 1.0
 * + Darwin 22 BSD ifnet (en1) driver (`ios16/terminal/giulia_usb_ncm_runtime.inc`).
 *
 * Verifies:
 *   1. Strict opt-in zero-footprint invariant (`giulia_usb_ncm=0`).
 *   2. Hardware EP-budget & DMA guard refusal fallback (COM7 untouched).
 *   3. Composite IAD EP0 enumeration + NCM class control (GET_NTB_PARAMETERS,
 *      SET/GET_NTB_INPUT_SIZE 4/8 B, GET/SET_NET_ADDRESS, CRC mode, MTU, STALLs).
 *   4. SET_INTERFACE 0 -> 1 -> 0 -> 1 lifecycle (DALEPENA, DEPCFG without
 *      resource exhaustion, END|FORCE_REMOVE, NETWORK_CONNECTION + SPEED_CHANGE).
 *   5. Decoupled lock-free SPSC TX/RX rings, NTB16 aggregation/de-aggregation
 *      (NCM0 + NCM1 CRC32), exact MPS ZLP, mbuf lifecycle, re-entrant TX from
 *      ifnet_input without deadlock, backpressure/drops, ioctls, EEXIST en1->en2.
 */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GIULIA_USBNCM_HOST_TEST 1

typedef uintptr_t vm_offset_t;
typedef int errno_t;

/* DWC3 constants matching vermeer_usb_debug.c */
#define DALEPENA        0xc720u
#define EPBASE(n)       (0xc800u + 16u * (n))
#define ACTIVE          (1u << 10)
#define FORCE_REMOVE    (1u << 11)
#define SET_CONFIG      1u
#define SET_RESOURCE    2u
#define CLEAR_STALL     5u
#define START           6u
#define END             8u
#define T_NORMAL        (1u << 4)
#define T_DATA          (5u << 4)
#define HWO             1u
#define TRB_FLAGS       (HWO | 2u | (1u << 10) | (1u << 11))
#define DATA            0x1300u

/* Darwin 22 BSD networking KPI constants & mock types */
enum {
    IFNET_INIT_CURRENT_VERSION = 2,
    IFNET_INIT_LEGACY = 0x1,
    IFNET_FAMILY_ETHERNET = 2,
    IFNET_SUBFAMILY_USB = 1,
    IFT_ETHER = 0x06,
    AF_LINK = 18,
    IFF_UP = 0x0001,
    IFF_BROADCAST = 0x0002,
    IFF_RUNNING = 0x0040,
    IFF_SIMPLEX = 0x0800,
    IFF_MULTICAST = 0x8000,
    IF_MINMTU = 72,
    MBUF_DONTWAIT = 0,
    MBUF_BCAST = 0x10,
    MBUF_MCAST = 0x20,
    IFM_ETHER = 0x20,
    IFM_AUTO = 0x00,
    IFM_NONE = 0x02,
    IFM_1000_T = 0x10,
    IFM_FDX = 0x00100000,
    IFM_AVALID = 0x01,
    IFM_ACTIVE = 0x02,
    KEV_VENDOR_APPLE = 1,
    KEV_NETWORK_CLASS = 1,
    KEV_DL_SUBCLASS = 2,
    KEV_DL_LINK_ON = 16,
    KEV_DL_LINK_OFF = 17
};

enum {
    SIOCSIFADDR = 1,
    SIOCSIFFLAGS,
    SIOCSIFMTU,
    SIOCGIFDEVMTU,
    SIOCADDMULTI,
    SIOCDELMULTI,
    SIOCGIFMEDIA32,
    SIOCGIFMEDIA64,
    SIOCSIFMEDIA
};

struct mock_ifnet;
typedef struct mock_ifnet *ifnet_t;

struct mock_mbuf {
    uint8_t data[2048];
    size_t offset;
    size_t length;
    void *header;
    ifnet_t rcvif;
    unsigned flags;
    int copy_fail;
};
typedef struct mock_mbuf *mbuf_t;

struct ifdevmtu { int ifdm_current, ifdm_min, ifdm_max; };
struct ifreq { int ifr_mtu, ifr_media; struct ifdevmtu ifr_devmtu; };
struct ifmediareq { int ifm_current, ifm_active, ifm_mask, ifm_status, ifm_count; };
struct sockaddr_dl {
    uint8_t sdl_len;
    uint8_t sdl_family;
    uint16_t sdl_index;
    uint8_t sdl_type;
    uint8_t sdl_nlen;
    uint8_t sdl_alen;
    uint8_t sdl_slen;
    char sdl_data[12];
};
struct net_event_data { unsigned if_family, if_unit; char if_name[16]; };
struct kev_msg {
    unsigned vendor_code, kev_class, kev_subclass, event_code;
    struct { void *data_ptr; uint32_t data_length; } dv[1];
};
struct ifnet_init_eparams {
    uint32_t ver, len, flags, unit, family, type, subfamily;
    const char *name;
    errno_t (*output)(ifnet_t, mbuf_t);
    int (*demux)(void);
    int (*add_proto)(void);
    int (*del_proto)(void);
    int (*check_multi)(void);
    int (*framer_extended)(void);
    errno_t (*ioctl)(ifnet_t, unsigned long, void *);
    void (*detach)(ifnet_t);
    void *softc;
    const void *broadcast_addr;
    uint32_t broadcast_len;
};

struct mock_ifnet {
    struct ifnet_init_eparams params;
    uint8_t mac[6];
    uint32_t mtu;
    uint64_t baudrate;
    uint16_t flags;
    uint8_t addrlen;
    uint8_t hdrlen;
    uint64_t in_pkts, in_bytes, in_errs;
    uint64_t out_pkts, out_bytes, out_errs;
    int attached;
    int released;
};

static int ether_demux(void) { return 0; }
static int ether_add_proto(void) { return 0; }
static int ether_del_proto(void) { return 0; }
static int ether_check_multi(void) { return 0; }
static int ether_frameout_extended(void) { return 0; }

static void bzero_mock(void *p, size_t n) { memset(p, 0, n); }
#define bzero bzero_mock

static size_t strlcpy_mock(char *dst, const char *src, size_t n)
{
    size_t len = strlen(src);
    if (n != 0u) {
        size_t cp = len < (n - 1u) ? len : (n - 1u);
        memcpy(dst, src, cp);
        dst[cp] = '\0';
    }
    return len;
}
#define strlcpy strlcpy_mock

/* Mock vermeer_usb_debug.c state */
static uint8_t mock_acm_dma[0x8000];
static struct {
    vm_offset_t dma;
    uint32_t mps;
    bool failed;
    enum { SETUP_PHASE, DATA_PHASE, WAIT2, WAIT3, STATUS_PHASE } phase;
    bool data_in, set_line;
    int sleep_channel;
} u;

/* Mock DWC3 hardware state & trace counters */
static int mock_bootarg_ncm = 0;
static int mock_bootarg_debug = 0;
static uint32_t mock_hwparams3 = (32u << 12) | (16u << 18); /* SM8650: 32 EPs, 16 IN EPs */
static uint32_t mock_dalepena = 0u;
static unsigned mock_ep_set_cfg_calls[16];
static unsigned mock_ep_set_rsc_calls[16];
static unsigned mock_ep_start_calls[16];
static unsigned mock_ep_end_calls[16];
static unsigned mock_ep_clear_stall_calls[16];
static uint32_t mock_ep_last_p0[16];
static uint32_t mock_ep_last_p1[16];
static uint32_t mock_ep_last_p2[16];
static uint32_t mock_ep_last_cmd[16];
static uint64_t mock_ep_active_trb_pa[16];
static unsigned mock_ep_active_len[16];
static unsigned mock_ep_next_rsc = 1u;

static unsigned mock_ep0_tx_calls = 0u;
static unsigned mock_ep0_tx_ep = 0u;
static unsigned mock_ep0_tx_len = 0u;
static unsigned mock_stall_calls = 0u;
static unsigned mock_sync_calls = 0u;
static unsigned mock_usb_wakes = 0u;
static unsigned mock_net_wakes = 0u;
static unsigned mock_tx_lock_held = 0u;
static unsigned mock_tx_lock_acquires = 0u;
static unsigned mock_dma_alloc_calls = 0u;
static int mock_dma_fail_at_call = -1;
static uint8_t mock_ncm_pages[3][0x4000];

/* Mock BSD ifnet / mbuf tracking */
static unsigned mock_ifnet_eexist_mask = 0u;
static unsigned mock_mbuf_live = 0u;
static int mock_mbuf_alloc_fail = 0;
static int mock_mbuf_copyback_fail = 0;
static unsigned mock_ifnet_input_calls = 0u;
static unsigned mock_in_dwc3_event = 0u;
static uint8_t mock_rx_frames[128][2048];
static size_t mock_rx_lens[128];
static unsigned mock_rx_flags[128];
static unsigned mock_rx_captured = 0u;
static unsigned mock_kev_codes[32];
static unsigned mock_kev_units[32];
static unsigned mock_kev_count = 0u;
static int mock_reentrant_tx_on_input = 0;
static struct mock_ifnet mock_ifnet_storage;

static void delay(unsigned us) { (void)us; }

static uint32_t rd(unsigned off)
{
    if (off == 0xc14cu) return mock_hwparams3;
    if (off == DALEPENA) return mock_dalepena;
    if (off >= 0xc800u && off < 0xc900u) {
        unsigned ep = (off - 0xc800u) / 16u;
        unsigned reg = (off - 0xc800u) % 16u;
        if (reg == 12u) {
            return (mock_ep_last_cmd[ep] & ~ACTIVE);
        }
    }
    return 0u;
}

static void wr(unsigned off, uint32_t v)
{
    if (off == DALEPENA) {
        mock_dalepena = v;
        return;
    }
    if (off >= 0xc800u && off < 0xc900u) {
        unsigned ep = (off - 0xc800u) / 16u;
        unsigned reg = (off - 0xc800u) % 16u;
        if (reg == 8u) { mock_ep_last_p0[ep] = v; return; }
        if (reg == 4u) { mock_ep_last_p1[ep] = v; return; }
        if (reg == 0u) { mock_ep_last_p2[ep] = v; return; }
        if (reg == 12u) {
            unsigned cmd = v & 15u;
            uint32_t res = 0u;
            if (cmd == SET_CONFIG) {
                mock_ep_set_cfg_calls[ep]++;
            } else if (cmd == SET_RESOURCE) {
                mock_ep_set_rsc_calls[ep]++;
            } else if (cmd == START) {
                mock_ep_start_calls[ep]++;
                uint64_t trb_pa = ((uint64_t)mock_ep_last_p0[ep] << 32) | mock_ep_last_p1[ep];
                mock_ep_active_trb_pa[ep] = trb_pa;
                res = (mock_ep_next_rsc++ & 0x7fu) << 16;
                if (mock_ep_next_rsc == 0u) mock_ep_next_rsc = 1u;
            } else if (cmd == END) {
                mock_ep_end_calls[ep]++;
            } else if (cmd == CLEAR_STALL) {
                mock_ep_clear_stall_calls[ep]++;
            }
            mock_ep_last_cmd[ep] = (v & ~ACTIVE) | res;
            return;
        }
    }
}

static void sync_dma(unsigned off, unsigned size)
{
    (void)off;
    (void)size;
    mock_sync_calls++;
}

static void transfer(unsigned ep, unsigned buf, unsigned length, unsigned kind)
{
    (void)buf;
    (void)kind;
    mock_ep0_tx_calls++;
    mock_ep0_tx_ep = ep;
    mock_ep0_tx_len = length;
}

static void stall(void)
{
    mock_stall_calls++;
    u.phase = SETUP_PHASE;
}

static int gncm_bootarg_enabled(void) { return mock_bootarg_ncm == 1; }
static int gncm_debug_enabled(void) { return mock_bootarg_debug == 1; }
static void gncm_sync_pa(uint64_t pa, unsigned len) { (void)pa; (void)len; mock_sync_calls++; }
static void gncm_tx_prod_acquire(void)
{
    assert(mock_tx_lock_held == 0u);
    mock_tx_lock_held = 1u;
    mock_tx_lock_acquires++;
}
static void gncm_tx_prod_release(void)
{
    assert(mock_tx_lock_held == 1u);
    mock_tx_lock_held = 0u;
}
static void gncm_wake_usb(void) { mock_usb_wakes++; }
static void gncm_wake_net(void) { mock_net_wakes++; }

static int gncm_alloc_dma_page(unsigned width, vm_offset_t *va_out, uint64_t *pa_out)
{
    (void)width;
    if (mock_dma_fail_at_call >= 0 && (int)mock_dma_alloc_calls == mock_dma_fail_at_call) {
        mock_dma_alloc_calls++;
        return -1;
    }
    assert(mock_dma_alloc_calls < 3u);
    uint8_t *page = mock_ncm_pages[mock_dma_alloc_calls];
    memset(page, 0, 0x4000u);
    *va_out = (vm_offset_t)page;
    *pa_out = (uint64_t)(uintptr_t)page;
    mock_dma_alloc_calls++;
    return 0;
}

/* Mock Darwin 22 ifnet/mbuf KPI implementations */
static errno_t ifnet_allocate_extended(const struct ifnet_init_eparams *p, ifnet_t *out)
{
    assert(!mock_in_dwc3_event);
    if (mock_ifnet_eexist_mask & (1u << p->unit)) {
        return EEXIST;
    }
    memset(&mock_ifnet_storage, 0, sizeof(mock_ifnet_storage));
    mock_ifnet_storage.params = *p;
    *out = &mock_ifnet_storage;
    return 0;
}

static errno_t ifnet_attach(ifnet_t ifp, const struct sockaddr_dl *sdl)
{
    assert(!mock_in_dwc3_event);
    assert(ifp && sdl && sdl->sdl_alen == 6u);
    ifp->attached = 1;
    return 0;
}

static void ifnet_release(ifnet_t ifp) { if (ifp) ifp->released = 1; }
static void *ifnet_softc(ifnet_t ifp) { return ifp ? ifp->params.softc : NULL; }
static errno_t ifnet_set_lladdr(ifnet_t ifp, const void *mac, size_t len)
{
    assert(len == 6u);
    memcpy(ifp->mac, mac, 6u);
    return 0;
}
static errno_t ifnet_set_mtu(ifnet_t ifp, uint32_t mtu) { ifp->mtu = mtu; return 0; }
static uint32_t ifnet_mtu(ifnet_t ifp) { return ifp->mtu; }
static errno_t ifnet_set_addrlen(ifnet_t ifp, uint8_t len) { ifp->addrlen = len; return 0; }
static errno_t ifnet_set_hdrlen(ifnet_t ifp, uint8_t len) { ifp->hdrlen = len; return 0; }
static errno_t ifnet_set_baudrate(ifnet_t ifp, uint64_t bps) { ifp->baudrate = bps; return 0; }
static errno_t ifnet_set_flags(ifnet_t ifp, uint16_t flags, uint16_t mask)
{
    ifp->flags = (uint16_t)((ifp->flags & ~mask) | (flags & mask));
    return 0;
}
static uint16_t ifnet_flags(ifnet_t ifp) { return ifp->flags; }
static errno_t ifnet_stat_increment_in(ifnet_t ifp, uint32_t pkts, uint32_t bytes, uint32_t errs)
{
    ifp->in_pkts += pkts; ifp->in_bytes += bytes; ifp->in_errs += errs;
    return 0;
}
static errno_t ifnet_stat_increment_out(ifnet_t ifp, uint32_t pkts, uint32_t bytes, uint32_t errs)
{
    ifp->out_pkts += pkts; ifp->out_bytes += bytes; ifp->out_errs += errs;
    return 0;
}
static errno_t kev_post_msg(struct kev_msg *ev)
{
    assert(!mock_in_dwc3_event);
    assert(mock_kev_count < 32u);
    const struct net_event_data *d = (const struct net_event_data *)ev->dv[0].data_ptr;
    mock_kev_codes[mock_kev_count] = ev->event_code;
    mock_kev_units[mock_kev_count] = d->if_unit;
    mock_kev_count++;
    return 0;
}

static errno_t mbuf_allocpacket(int how, size_t len, unsigned *chunks, mbuf_t *out)
{
    (void)how;
    assert(!mock_in_dwc3_event);
    assert(chunks && *chunks == 1u && len <= 2048u);
    if (mock_mbuf_alloc_fail) return ENOBUFS;
    mbuf_t m = (mbuf_t)calloc(1u, sizeof(*m));
    assert(m != NULL);
    m->length = len;
    mock_mbuf_live++;
    *out = m;
    return 0;
}
static size_t mbuf_pkthdr_len(mbuf_t m) { return m->length; }
static errno_t mbuf_copydata(mbuf_t m, size_t off, size_t len, void *out)
{
    if (m->copy_fail || off > m->length || len > m->length - off) return EINVAL;
    memcpy(out, m->data + m->offset + off, len);
    return 0;
}
static errno_t mbuf_copyback(mbuf_t m, size_t off, size_t len, const void *in, int how)
{
    (void)how;
    if (mock_mbuf_copyback_fail || off > m->length || len > m->length - off) return EINVAL;
    memcpy(m->data + m->offset + off, in, len);
    return 0;
}
static void mbuf_freem(mbuf_t m)
{
    assert(m != NULL && mock_mbuf_live > 0u);
    mock_mbuf_live--;
    free(m);
}
static errno_t mbuf_pkthdr_setrcvif(mbuf_t m, ifnet_t ifp) { m->rcvif = ifp; return 0; }
static void *mbuf_data(mbuf_t m) { return m->data + m->offset; }
static void mbuf_pkthdr_setheader(mbuf_t m, void *hdr) { m->header = hdr; }
static errno_t mbuf_setflags_mask(mbuf_t m, unsigned flags, unsigned mask)
{
    m->flags = (m->flags & ~mask) | (flags & mask);
    return 0;
}
static void mbuf_adj(mbuf_t m, int len)
{
    assert(len >= 0 && (size_t)len <= m->length);
    m->offset += (size_t)len;
    m->length -= (size_t)len;
}

static errno_t gncm_if_output(ifnet_t ifp, mbuf_t m);

static mbuf_t make_tx_mbuf(const uint8_t *frame, size_t len)
{
    mbuf_t m = NULL;
    unsigned chunks = 1u;
    assert(mbuf_allocpacket(MBUF_DONTWAIT, len, &chunks, &m) == 0);
    assert(mbuf_copyback(m, 0u, len, frame, MBUF_DONTWAIT) == 0);
    return m;
}

static errno_t ifnet_input(ifnet_t ifp, mbuf_t m, const void *stats)
{
    (void)stats;
    assert(!mock_in_dwc3_event);
    assert(mock_tx_lock_held == 0u);
    assert(m->rcvif == ifp);
    assert(m->header == m->data);
    assert(m->offset == 14u);
    size_t full_len = m->offset + m->length;
    if (mock_rx_captured < 128u) {
        memcpy(mock_rx_frames[mock_rx_captured], m->data, full_len);
        mock_rx_lens[mock_rx_captured] = full_len;
        mock_rx_flags[mock_rx_captured] = m->flags;
        mock_rx_captured++;
    }
    mock_ifnet_input_calls++;

    if (mock_reentrant_tx_on_input) {
        /* Simulate synchronous ARP/ICMP reply issued inside Darwin dlil_input! */
        uint8_t reply[64];
        memset(reply, 0x33, sizeof(reply));
        memcpy(reply + 0, m->data + 6, 6u);
        memcpy(reply + 6, m->data + 0, 6u);
        reply[12] = 0x08u; reply[13] = 0x06u;
        mbuf_t rm = make_tx_mbuf(reply, sizeof(reply));
        assert(gncm_if_output(ifp, rm) == 0);
    }

    mbuf_freem(m);
    return 0;
}

/* Include the REAL production runtime code under test! */
#include "../ios16/terminal/giulia_usb_ncm_runtime.inc"

/* Test helpers */
static void reset_mocks(int bootarg_ncm)
{
    memset(mock_acm_dma, 0, sizeof(mock_acm_dma));
    memset(&u, 0, sizeof(u));
    u.dma = (vm_offset_t)mock_acm_dma;
    u.mps = 512u;
    mock_bootarg_ncm = bootarg_ncm;
    mock_bootarg_debug = 0;
    mock_hwparams3 = (32u << 12) | (16u << 18);
    mock_dalepena = 3u | (1u << 2) | (1u << 3) | (1u << 5);
    memset(mock_ep_set_cfg_calls, 0, sizeof(mock_ep_set_cfg_calls));
    memset(mock_ep_set_rsc_calls, 0, sizeof(mock_ep_set_rsc_calls));
    memset(mock_ep_start_calls, 0, sizeof(mock_ep_start_calls));
    memset(mock_ep_end_calls, 0, sizeof(mock_ep_end_calls));
    memset(mock_ep_clear_stall_calls, 0, sizeof(mock_ep_clear_stall_calls));
    memset(mock_ep_active_trb_pa, 0, sizeof(mock_ep_active_trb_pa));
    memset(mock_ep_active_len, 0, sizeof(mock_ep_active_len));
    mock_ep_next_rsc = 1u;
    mock_ep0_tx_calls = 0u;
    mock_ep0_tx_ep = 0u;
    mock_ep0_tx_len = 0u;
    mock_stall_calls = 0u;
    mock_sync_calls = 0u;
    mock_usb_wakes = 0u;
    mock_net_wakes = 0u;
    mock_tx_lock_held = 0u;
    mock_tx_lock_acquires = 0u;
    mock_dma_alloc_calls = 0u;
    mock_dma_fail_at_call = -1;
    mock_ifnet_eexist_mask = 0u;
    assert(mock_mbuf_live == 0u);
    mock_mbuf_alloc_fail = 0;
    mock_mbuf_copyback_fail = 0;
    mock_ifnet_input_calls = 0u;
    mock_in_dwc3_event = 0u;
    mock_rx_captured = 0u;
    mock_kev_count = 0u;
    mock_reentrant_tx_on_input = 0;
}

static void fill_eth(uint8_t *buf, size_t len, uint8_t dst0, uint8_t seed)
{
    assert(len >= 14u && len <= 1514u);
    if (dst0 == 0xffu) {
        memset(buf, 0xff, 6u);
    } else {
        buf[0] = dst0; buf[1] = 0x47u; buf[2] = 0x49u;
        buf[3] = 0x55u; buf[4] = 0x4cu; buf[5] = 0x01u;
    }
    buf[6] = 0x02u; buf[7] = 0x47u; buf[8] = 0x49u;
    buf[9] = 0x55u; buf[10] = 0x4cu; buf[11] = 0x02u;
    buf[12] = 0x08u; buf[13] = 0x00u;
    for (size_t i = 14u; i < len; i++) {
        buf[i] = (uint8_t)((i * 29u + seed * 13u + 5u) & 0xffu);
    }
}

static void complete_dwc3_trb(unsigned ep, unsigned actual_len, unsigned status)
{
    int slot = gncm_ep_to_slot(ep);
    assert(slot >= 0 && gncm.busy[slot]);
    volatile uint32_t *trb = (volatile uint32_t *)(gncm.ctl_dma + gncm_slot_trb_off[slot]);
    assert(actual_len <= gncm.requested[slot]);
    trb[2] = gncm.requested[slot] - actual_len;
    trb[3] &= ~HWO;
    mock_in_dwc3_event = 1u;
    assert(gncm_handle_ep_event(ep, 1u, status) == 1);
    mock_in_dwc3_event = 0u;
}

static unsigned get_trb_requested_len(unsigned ep)
{
    int slot = gncm_ep_to_slot(ep);
    assert(slot >= 0);
    return gncm.requested[slot];
}

static void test_zero_footprint_when_disabled(void)
{
    reset_mocks(0);
    gncm_init_dma(40u);
    assert(gncm.enabled == 0u);
    assert(mock_dma_alloc_calls == 0u);
    assert(gncm_configure(512u) == 0u);
    assert(mock_ep_set_cfg_calls[GNCM_EP_OUT] == 0u);
    assert(mock_ep_set_cfg_calls[GNCM_EP_IN] == 0u);
    assert(mock_ep_set_cfg_calls[GNCM_EP_INT] == 0u);

    uint8_t setup_dev[8] = { 0x80u, 0x06u, 0x00u, 0x01u, 0x00u, 0x00u, 18u, 0u };
    uint8_t setup_cfg[8] = { 0x80u, 0x06u, 0x00u, 0x02u, 0x00u, 0x00u, 160u, 0u };
    uint8_t setup_ncm[8] = { 0xa1u, GUSBNCM_REQ_GET_NTB_PARAMETERS, 0u, 0u, 2u, 0u, 28u, 0u };
    uint8_t *data = mock_acm_dma + DATA;
    assert(gncm_handle_setup(setup_dev, data) == 0);
    assert(gncm_handle_setup(setup_cfg, data) == 0);
    assert(gncm_handle_setup(setup_ncm, data) == 0);
    assert(gncm_ep0_out_complete(0u, 8u) == 0);
    assert(gncm_handle_ep_event(GNCM_EP_OUT, 1u, 0u) == 0);
    assert(gncm_handle_ep_event(GNCM_EP_IN, 1u, 0u) == 0);
    assert(gncm_handle_ep_event(GNCM_EP_INT, 1u, 0u) == 0);
    assert(gncm_poll() == 0u);
    gncm_stop_all();
    gncm_shutdown();
    assert(mock_ep0_tx_calls == 0u && mock_stall_calls == 0u);
    assert(mock_usb_wakes == 0u && mock_net_wakes == 0u);
    giulia_usb_ncm_status();
}

static void test_hw_guard_and_dma_fallback(void)
{
    /* Insufficient DWC3 endpoint budget -> graceful fallback to ACM-only */
    reset_mocks(1);
    mock_hwparams3 = (6u << 12) | (3u << 18);
    gncm_init_dma(40u);
    assert(gncm.enabled == 0u && mock_dma_alloc_calls == 0u);

    /* DMA allocation failure on page 2 -> graceful fallback to ACM-only */
    reset_mocks(1);
    mock_dma_fail_at_call = 1;
    gncm_init_dma(40u);
    assert(gncm.enabled == 0u && mock_dma_alloc_calls == 2u);
}

static void test_composite_ep0_and_set_interface_lifecycle(void)
{
    reset_mocks(1);
    gncm_init_dma(40u);
    assert(gncm.enabled == 1u && mock_dma_alloc_calls == 3u);

    uint8_t *data = mock_acm_dma + DATA;

    /* 1. Device Descriptor (Composite IAD 1209:0002 EF/02/01) */
    uint8_t s_dev[8] = { 0x80u, 0x06u, 0x00u, 0x01u, 0x00u, 0x00u, 18u, 0u };
    assert(gncm_handle_setup(s_dev, data) == 1);
    assert(mock_ep0_tx_ep == 1u && mock_ep0_tx_len == 18u);
    assert(data[4] == 0xefu && data[5] == 0x02u && data[6] == 0x01u);
    assert(gusbncm_get_le16(data + 8) == 0x1209u && gusbncm_get_le16(data + 10) == 0x0002u);

    /* 2. Composite Config Descriptor (160 B HS) & Other-Speed (160 B FS) */
    uint8_t s_cfg[8] = { 0x80u, 0x06u, 0x00u, 0x02u, 0x00u, 0x00u, 255u, 0u };
    assert(gncm_handle_setup(s_cfg, data) == 1);
    assert(mock_ep0_tx_len == GUSBNCM_COMPOSITE_CFG_LEN);
    assert(gusbncm_validate_composite_config_desc(data, GUSBNCM_COMPOSITE_CFG_LEN, 512u) == GUSBNCM_OK);

    uint8_t s_oscfg[8] = { 0x80u, 0x06u, 0x00u, 0x07u, 0x00u, 0x00u, 255u, 0u };
    assert(gncm_handle_setup(s_oscfg, data) == 1);
    assert(mock_ep0_tx_len == GUSBNCM_COMPOSITE_CFG_LEN && data[1] == 0x07u);
    data[1] = 0x02u;
    assert(gusbncm_validate_composite_config_desc(data, GUSBNCM_COMPOSITE_CFG_LEN, 64u) == GUSBNCM_OK);

    /* 3. Device Qualifier (10 B EF/02/01) & String 4 (MAC) vs Strings 0..3 fallthrough */
    uint8_t s_qual[8] = { 0x80u, 0x06u, 0x00u, 0x06u, 0x00u, 0x00u, 10u, 0u };
    assert(gncm_handle_setup(s_qual, data) == 1 && mock_ep0_tx_len == 10u && data[4] == 0xefu);

    uint8_t s_str3[8] = { 0x80u, 0x06u, 0x03u, 0x03u, 0x09u, 0x04u, 64u, 0u };
    assert(gncm_handle_setup(s_str3, data) == 0); /* ACM serial string untouched */

    uint8_t s_str4[8] = { 0x80u, 0x06u, 0x04u, 0x03u, 0x09u, 0x04u, 64u, 0u };
    assert(gncm_handle_setup(s_str4, data) == 1 && mock_ep0_tx_len == 26u);
    /* "024749554C02" UTF-16LE */
    const char *expect_mac_hex = "024749554C02";
    for (unsigned i = 0u; i < 12u; i++) {
        assert(data[2u + i * 2u] == (uint8_t)expect_mac_hex[i]);
        assert(data[3u + i * 2u] == 0u);
    }

    /* 4. SET_CONFIGURATION -> gncm_configure(512) enables ONLY EP 9 in DALEPENA */
    uint32_t extra_ep = gncm_configure(512u);
    assert(extra_ep == (1u << GNCM_EP_INT));
    mock_dalepena |= extra_ep;
    assert(mock_ep_set_cfg_calls[GNCM_EP_INT] == 1u && mock_ep_set_rsc_calls[GNCM_EP_INT] == 1u);
    assert(mock_ep_set_cfg_calls[GNCM_EP_OUT] == 1u && mock_ep_set_rsc_calls[GNCM_EP_OUT] == 1u);
    assert(mock_ep_set_cfg_calls[GNCM_EP_IN] == 1u && mock_ep_set_rsc_calls[GNCM_EP_IN] == 1u);
    assert((mock_dalepena & GNCM_EP_MASK_DATA) == 0u);

    /* 5. Class Control: GET_NTB_PARAMETERS, GET_NET_ADDRESS, SET_NTB_INPUT_SIZE (8 B + invalid stall) */
    uint8_t s_params[8] = { 0xa1u, GUSBNCM_REQ_GET_NTB_PARAMETERS, 0u, 0u, 2u, 0u, 28u, 0u };
    assert(gncm_handle_setup(s_params, data) == 1 && mock_ep0_tx_len == 28u);
    assert(gusbncm_get_le32(data + 4) == 16384u && gusbncm_get_le32(data + 16) == 16384u);

    uint8_t s_getmac[8] = { 0xa1u, GUSBNCM_REQ_GET_NET_ADDRESS, 0u, 0u, 2u, 0u, 6u, 0u };
    assert(gncm_handle_setup(s_getmac, data) == 1 && mock_ep0_tx_len == 6u);
    static const uint8_t expect_host_mac[6] = GUSBNCM_DEFAULT_HOST_MAC_INIT;
    assert(memcmp(data, expect_host_mac, 6u) == 0);

    uint8_t s_setin[8] = { 0x21u, GUSBNCM_REQ_SET_NTB_INPUT_SIZE, 0u, 0u, 2u, 0u, 8u, 0u };
    assert(gncm_handle_setup(s_setin, data) == 1);
    assert(mock_ep0_tx_ep == 0u && mock_ep0_tx_len == 64u && u.phase == DATA_PHASE);
    gusbncm_put_le32(data + 0, 8192u);
    gusbncm_put_le16(data + 4, 12u);
    gusbncm_put_le16(data + 6, 0u);
    assert(gncm_ep0_out_complete(0u, 8u) == 1 && u.phase == WAIT3);
    assert(gncm.cfg.ntb_in_max_size == 8192u && gncm.cfg.ntb_in_max_datagrams == 12u);

    /* Invalid SET_NTB_INPUT_SIZE (<2048) stalls cleanly without failing USB */
    unsigned stalls_before = mock_stall_calls;
    assert(gncm_handle_setup(s_setin, data) == 1);
    gusbncm_put_le32(data + 0, 1024u);
    assert(gncm_ep0_out_complete(0u, 8u) == 1);
    assert(mock_stall_calls == stalls_before + 1u && !u.failed && !gncm.failed);

    /* Restore 16384 for full throughput tests */
    assert(gncm_handle_setup(s_setin, data) == 1);
    gusbncm_put_le32(data + 0, 16384u);
    gusbncm_put_le16(data + 4, 16u);
    gusbncm_put_le16(data + 6, 0u);
    assert(gncm_ep0_out_complete(0u, 8u) == 1 && u.phase == WAIT3);

    /* 6. SET_INTERFACE lifecycle: 0->0 (no spurious link-down), 0->1, 1->0, 0->1 */
    uint8_t s_if3_alt0[8] = { 0x01u, 0x0bu, 0u, 0u, 3u, 0u, 0u, 0u };
    uint8_t s_if3_alt1[8] = { 0x01u, 0x0bu, 1u, 0u, 3u, 0u, 0u, 0u };
    uint8_t s_if3_alt2[8] = { 0x01u, 0x0bu, 2u, 0u, 3u, 0u, 0u, 0u };
    uint8_t s_get_if3[8]  = { 0x81u, 0x0au, 0u, 0u, 3u, 0u, 1u, 0u };

    assert(gncm_handle_setup(s_if3_alt0, data) == 1 && u.phase == WAIT2);
    assert(gncm.altsetting == 0u && gncm.link_up == 0u && gncm.notify_mask == 0u);
    assert(gncm_handle_setup(s_if3_alt2, data) == 1 && mock_stall_calls == stalls_before + 2u);

    /* Transition 0 -> 1: enables EP4+EP7, arms RX, queues LINK_UP + SPEED(480Mbps) */
    assert(gncm_handle_setup(s_if3_alt1, data) == 1 && u.phase == WAIT2);
    assert(gncm.altsetting == 1u && gncm.link_up == 1u);
    assert((mock_dalepena & GNCM_EP_MASK_DATA) == GNCM_EP_MASK_DATA);
    assert(gncm.busy[GNCM_SLOT_OUT] == 1u);
    assert(mock_ep_set_rsc_calls[GNCM_EP_OUT] == 1u && mock_ep_set_rsc_calls[GNCM_EP_IN] == 1u);

    assert(gncm_handle_setup(s_get_if3, data) == 1 && mock_ep0_tx_len == 1u && data[0] == 1u);

    /* Drain INT IN notifications in Windows UsbNcm.sys-required order:
     * 1st: CONNECTION_SPEED_CHANGE(480000000, 480000000) (16 B) -> speed_notified=1
     * 2nd: NETWORK_CONNECTION(1) (8 B) -> Windows calls NetAdapterSetLinkState(480 Mbps)! */
    assert(gncm.speed_notified == 0u && gncm.notify_cnt == 0u);
    assert(gncm_poll() == 1u);
    assert(gncm.busy[GNCM_SLOT_INT] == 1u && get_trb_requested_len(GNCM_EP_INT) == 16u);
    const uint8_t *int_buf = (const uint8_t *)(gncm.ctl_dma + GNCM_INT_BUF_OFF);
    assert(int_buf[0] == 0xa1u && int_buf[1] == GUSBNCM_NOTIFY_SPEED_CHANGE &&
           gusbncm_get_le16(int_buf + 4) == 2u && gusbncm_get_le16(int_buf + 6) == 8u &&
           gusbncm_get_le32(int_buf + 8) == 480000000u &&
           gusbncm_get_le32(int_buf + 12) == 480000000u);
    complete_dwc3_trb(GNCM_EP_INT, 16u, 0u);
    assert(gncm.speed_notified == 1u && gncm.notify_cnt == 1u);

    assert(gncm_poll() == 1u);
    assert(gncm.busy[GNCM_SLOT_INT] == 1u && get_trb_requested_len(GNCM_EP_INT) == 8u);
    assert(int_buf[0] == 0xa1u && int_buf[1] == GUSBNCM_NOTIFY_NET_CONN &&
           gusbncm_get_le16(int_buf + 2) == 1u && gusbncm_get_le16(int_buf + 4) == 2u);
    complete_dwc3_trb(GNCM_EP_INT, 8u, 0u);
    assert(gncm.notify_mask == 0u && gncm.speed_notified == 1u && gncm.notify_cnt == 2u);

    /* Net worker attaches en1 with IFF_UP|IFF_RUNNING|IFF_BROADCAST|IFF_SIMPLEX|IFF_MULTICAST */
    (void)gncm_net_deliver_step();
    assert(gncm.ifp != NULL && strcmp(gncm.ifname, "en1") == 0);
    assert((ifnet_flags(gncm.ifp) & (IFF_UP | IFF_RUNNING | IFF_BROADCAST | IFF_SIMPLEX | IFF_MULTICAST)) ==
           (IFF_UP | IFF_RUNNING | IFF_BROADCAST | IFF_SIMPLEX | IFF_MULTICAST));
    assert(ifnet_mtu(gncm.ifp) == 1500u && gncm.ifp->baudrate == 480000000ULL);
    static const uint8_t expect_dev_mac[6] = GUSBNCM_DEFAULT_DEV_MAC_INIT;
    assert(memcmp(gncm.ifp->mac, expect_dev_mac, 6u) == 0);
    assert(mock_kev_count == 1u && mock_kev_codes[0] == KEV_DL_LINK_ON && mock_kev_units[0] == 1u);

    /* Transition 1 -> 0: END|FORCE_REMOVE active RX, mask bulk EPs, emit LINK_DOWN */
    assert(gncm_handle_setup(s_if3_alt0, data) == 1);
    assert(mock_ep_end_calls[GNCM_EP_OUT] == 1u);
    assert((mock_dalepena & GNCM_EP_MASK_DATA) == 0u);
    assert((mock_dalepena & (3u | (1u << 2) | (1u << 3) | (1u << 5) | (1u << 9))) ==
           (3u | (1u << 2) | (1u << 3) | (1u << 5) | (1u << 9)));
    assert(gncm.altsetting == 0u && gncm.link_up == 0u && gncm.speed_notified == 0u);
    assert(gncm_poll() == 1u && get_trb_requested_len(GNCM_EP_INT) == 8u);
    assert(int_buf[1] == GUSBNCM_NOTIFY_NET_CONN && gusbncm_get_le16(int_buf + 2) == 0u);
    complete_dwc3_trb(GNCM_EP_INT, 8u, 0u);
    assert(gncm.notify_cnt == 3u && gncm.speed_notified == 0u);

    (void)gncm_net_deliver_step();
    assert((ifnet_flags(gncm.ifp) & IFF_RUNNING) == 0u);
    assert(mock_kev_count == 2u && mock_kev_codes[1] == KEV_DL_LINK_OFF);

    /* TX while link down returns ENETDOWN, frees mbuf, increments tx_drops */
    uint8_t eth[64];
    fill_eth(eth, sizeof(eth), 0x02u, 1u);
    assert(gncm_if_output(gncm.ifp, make_tx_mbuf(eth, sizeof(eth))) == ENETDOWN);
    assert(mock_mbuf_live == 0u && gncm.tx_drops == 1u);

    /* Transition 0 -> 1 again: DEPXFERCFG still only called ONCE per EP! */
    assert(gncm_handle_setup(s_if3_alt1, data) == 1);
    assert(mock_ep_set_rsc_calls[GNCM_EP_OUT] == 1u && mock_ep_set_rsc_calls[GNCM_EP_IN] == 1u);
    assert(mock_ep_set_cfg_calls[GNCM_EP_OUT] == 3u && mock_ep_set_cfg_calls[GNCM_EP_IN] == 3u);
    assert(gncm.link_up == 1u && gncm.busy[GNCM_SLOT_OUT] == 1u);
    gncm_shutdown();
    gncm_if_detached(gncm.ifp);
    assert(mock_mbuf_live == 0u);
}

static void test_tx_rx_ntb_aggregation_zlp_and_reentrant_input(void)
{
    for (unsigned crc_mode = 0u; crc_mode <= 1u; crc_mode++) {
        reset_mocks(1);
        gncm_init_dma(40u);
        mock_dalepena |= gncm_configure(512u);
        uint8_t *data = mock_acm_dma + DATA;

        /* Select CRC mode via EP0 */
        uint8_t s_crc[8] = { 0x21u, GUSBNCM_REQ_SET_CRC_MODE, (uint8_t)crc_mode, 0u, 2u, 0u, 0u, 0u };
        assert(gncm_handle_setup(s_crc, data) == 1);
        assert(gncm.cfg.crc_mode == crc_mode);

        /* Bring up Interface 3 alt 1 & attach en1 */
        uint8_t s_alt1[8] = { 0x01u, 0x0bu, 1u, 0u, 3u, 0u, 0u, 0u };
        assert(gncm_handle_setup(s_alt1, data) == 1);
        /* Drain SPEED (16 B) then LINK_UP (8 B) INT notifications */
        assert(gncm_poll() == 1u); complete_dwc3_trb(GNCM_EP_INT, 16u, 0u);
        assert(gncm_poll() == 1u); complete_dwc3_trb(GNCM_EP_INT, 8u, 0u);
        assert(gncm.speed_notified == 1u);
        (void)gncm_net_deliver_step();
        assert(gncm.ifp != NULL && (ifnet_flags(gncm.ifp) & IFF_RUNNING));

        /* ---- TX Aggregation: queue 14 x 1514 B frames -> splits cleanly across 2 NTBs ---- */
        static uint8_t tx_frames[14][1514];
        for (unsigned i = 0u; i < 14u; i++) {
            fill_eth(tx_frames[i], 1514u, 0x02u, (uint8_t)(i + crc_mode * 32u));
            assert(gncm_if_output(gncm.ifp, make_tx_mbuf(tx_frames[i], 1514u)) == 0);
        }
        assert(mock_mbuf_live == 0u);
        assert(gusbncm_ring_count(&gncm.tx_ring) == 14u);
        assert(mock_usb_wakes == 14u);

        unsigned decoded_total = 0u;
        unsigned ntbs_seen = 0u;
        while (gusbncm_ring_count(&gncm.tx_ring) > 0u || gncm.tx_zlp_pending) {
            assert(gncm_poll() == 1u);
            assert(gncm.busy[GNCM_SLOT_IN] == 1u);
            unsigned wire_len = get_trb_requested_len(GNCM_EP_IN);
            if (wire_len > 0u) {
                struct gusbncm_rx_frame rx_out[32];
                size_t rx_n = 0u;
                assert(gusbncm_rx_unpack(&gncm.cfg, NULL, (const uint8_t *)gncm.tx_dma,
                    wire_len, rx_out, 32u, &rx_n, NULL) == GUSBNCM_OK);
                assert(rx_n > 0u);
                for (size_t k = 0u; k < rx_n; k++) {
                    assert(decoded_total < 14u);
                    assert(rx_out[k].length == 1514u);
                    assert(memcmp(rx_out[k].data, tx_frames[decoded_total], 1514u) == 0);
                    decoded_total++;
                }
                ntbs_seen++;
            }
            complete_dwc3_trb(GNCM_EP_IN, wire_len, 0u);
        }
        assert(decoded_total == 14u && ntbs_seen == 2u);
        assert(gncm.tx_pkts == 14u && gncm.tx_ntb_ok == 2u && gncm.tx_drops == 0u);

        /* ---- Exact 512 B MPS ZLP proof (NCM0: 12 + 484 + 16 = 512 B exact!) ---- */
        if (crc_mode == 0u) {
            uint8_t zlp_frame[484];
            fill_eth(zlp_frame, sizeof(zlp_frame), 0x02u, 0x99u);
            assert(gncm_if_output(gncm.ifp, make_tx_mbuf(zlp_frame, sizeof(zlp_frame))) == 0);
            assert(gncm_poll() == 1u);
            assert(get_trb_requested_len(GNCM_EP_IN) == 512u && gncm.tx_zlp_pending == 1u);
            complete_dwc3_trb(GNCM_EP_IN, 512u, 0u);
            /* Next poll MUST emit 0-byte ZLP TRB on EP 7! */
            assert(gncm_poll() == 1u);
            assert(get_trb_requested_len(GNCM_EP_IN) == 0u && gncm.tx_zlp_pending == 0u);
            complete_dwc3_trb(GNCM_EP_IN, 0u, 0u);
        }

        /* ---- RX De-Aggregation (unicast + broadcast + multicast) + Re-Entrant TX ---- */
        static uint8_t host_frames[6][512];
        const size_t host_lens[6] = { 60u, 64u, 128u, 256u, 300u, 512u };
        const uint8_t host_dst0[6] = { 0x02u, 0xffu, 0x01u, 0x02u, 0xffu, 0x01u };
        struct gusbncm_tx host_tx;
        assert(gusbncm_tx_begin(&host_tx, &gncm.cfg, (uint8_t *)gncm.rx_dma,
            GNCM_DMA_PAGE, 0u) == GUSBNCM_OK);
        for (unsigned i = 0u; i < 6u; i++) {
            fill_eth(host_frames[i], host_lens[i], host_dst0[i], (uint8_t)(0x40u + i));
            assert(gusbncm_tx_append(&host_tx, host_frames[i], host_lens[i]) == GUSBNCM_OK);
        }
        size_t rx_wire = 0u;
        unsigned host_zlp = 0u;
        assert(gusbncm_tx_finish(&host_tx, NULL, &rx_wire, &host_zlp) == GUSBNCM_OK);

        /* Fire DWC3 EP 4 XferComplete -> MUST unpack to rx_ring with ZERO mbuf/ifnet calls! */
        unsigned input_before = mock_ifnet_input_calls;
        unsigned net_wakes_before = mock_net_wakes;
        complete_dwc3_trb(GNCM_EP_OUT, (unsigned)rx_wire, 0u);
        assert(mock_ifnet_input_calls == input_before);
        assert(mock_net_wakes == net_wakes_before + 1u);
        assert(gncm.busy[GNCM_SLOT_OUT] == 1u); /* EP 4 immediately re-armed */
        assert(gusbncm_ring_count(&gncm.rx_ring) == 6u);

        /* Deliver in net worker with re-entrant TX active inside ifnet_input! */
        mock_reentrant_tx_on_input = 1;
        unsigned delivered = gncm_net_deliver_step();
        mock_reentrant_tx_on_input = 0;
        assert(delivered == 6u && mock_rx_captured == 6u && mock_mbuf_live == 0u);
        assert(gncm.rx_pkts == 6u && gncm.rx_ntb_ok == 1u && gncm.rx_errors == 0u);
        for (unsigned i = 0u; i < 6u; i++) {
            assert(mock_rx_lens[i] == host_lens[i]);
            assert(memcmp(mock_rx_frames[i], host_frames[i], host_lens[i]) == 0);
            if (host_dst0[i] == 0xffu) assert(mock_rx_flags[i] == MBUF_BCAST);
            else if (host_dst0[i] & 1u) assert(mock_rx_flags[i] == MBUF_MCAST);
            else assert(mock_rx_flags[i] == 0u);
        }
        /* Re-entrant replies landed cleanly in tx_ring without deadlock! */
        assert(gusbncm_ring_count(&gncm.tx_ring) == 6u);
        assert(gncm_poll() == 1u);
        unsigned reply_wire = get_trb_requested_len(GNCM_EP_IN);
        struct gusbncm_rx_frame rframes[16];
        size_t rcnt = 0u;
        assert(gusbncm_rx_unpack(&gncm.cfg, NULL, (const uint8_t *)gncm.tx_dma,
            reply_wire, rframes, 16u, &rcnt, NULL) == GUSBNCM_OK && rcnt == 6u);
        complete_dwc3_trb(GNCM_EP_IN, reply_wire, 0u);

        gncm_shutdown();
        gncm_if_detached(gncm.ifp);
        assert(mock_mbuf_live == 0u);
    }
}

static void test_backpressure_errors_ioctls_and_en2_fallback(void)
{
    reset_mocks(1);
    mock_ifnet_eexist_mask = (1u << 1); /* Simulate en1 busy -> must attach en2 */
    gncm_init_dma(40u);
    mock_dalepena |= gncm_configure(512u);
    uint8_t *data = mock_acm_dma + DATA;
    uint8_t s_alt1[8] = { 0x01u, 0x0bu, 1u, 0u, 3u, 0u, 0u, 0u };
    assert(gncm_handle_setup(s_alt1, data) == 1);
    (void)gncm_net_deliver_step();
    assert(gncm.ifp != NULL && strcmp(gncm.ifname, "en2") == 0);

    /* 1. TX ring backpressure (64 slots -> 65th returns ENOBUFS + drops) */
    uint8_t frame[64];
    fill_eth(frame, sizeof(frame), 0x02u, 0x10u);
    for (unsigned i = 0u; i < GUSBNCM_RING_SLOTS; i++) {
        assert(gncm_if_output(gncm.ifp, make_tx_mbuf(frame, sizeof(frame))) == 0);
    }
    assert(gncm_if_output(gncm.ifp, make_tx_mbuf(frame, sizeof(frame))) == ENOBUFS);
    assert(gncm.tx_drops == 1u && gncm.tx_ring.drops == 1u && mock_mbuf_live == 0u);

    /* Invalid TX sizes rejected cleanly */
    assert(gncm_if_output(gncm.ifp, make_tx_mbuf(frame, 10u)) == EMSGSIZE);
    assert(gncm.tx_drops == 2u && mock_mbuf_live == 0u);

    /* 2. Malformed RX NTB16 increments rx_errors and re-arms EP 4 */
    memset((void *)gncm.rx_dma, 0xde, 64u);
    complete_dwc3_trb(GNCM_EP_OUT, 64u, 0u);
    assert(gncm.rx_errors == 1u && gncm.busy[GNCM_SLOT_OUT] == 1u && !gncm.failed);

    /* 3. RX ring overflow drops counted in rx_errors */
    for (unsigned i = 0u; i < GUSBNCM_RING_SLOTS; i++) {
        assert(gusbncm_ring_push(&gncm.rx_ring, frame, sizeof(frame)) == GUSBNCM_OK);
    }
    struct gusbncm_tx htx;
    assert(gusbncm_tx_begin(&htx, &gncm.cfg, (uint8_t *)gncm.rx_dma, GNCM_DMA_PAGE, 1u) == GUSBNCM_OK);
    assert(gusbncm_tx_append(&htx, frame, sizeof(frame)) == GUSBNCM_OK);
    size_t wire = 0u; unsigned zlp = 0u;
    assert(gusbncm_tx_finish(&htx, NULL, &wire, &zlp) == GUSBNCM_OK);
    complete_dwc3_trb(GNCM_EP_OUT, (unsigned)wire, 0u);
    assert(gncm.rx_errors == 2u && gncm.rx_ring.drops == 1u);

    /* mbuf alloc failure drains rx_ring slot without stalling/leaking */
    mock_mbuf_alloc_fail = 1;
    assert(gncm_net_deliver_step() == 0u);
    mock_mbuf_alloc_fail = 0;
    assert(gusbncm_ring_count(&gncm.rx_ring) == 0u && mock_mbuf_live == 0u);
    assert(gncm.rx_errors == 2u + GUSBNCM_RING_SLOTS);

    /* 4. BSD ifnet ioctl coverage */
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    assert(gncm_if_ioctl(gncm.ifp, SIOCGIFDEVMTU, &ifr) == 0);
    assert(ifr.ifr_devmtu.ifdm_current == 1500 && ifr.ifr_devmtu.ifdm_max == 1500);
    ifr.ifr_mtu = 1400;
    assert(gncm_if_ioctl(gncm.ifp, SIOCSIFMTU, &ifr) == 0 && ifnet_mtu(gncm.ifp) == 1400u);
    ifr.ifr_mtu = 9000;
    assert(gncm_if_ioctl(gncm.ifp, SIOCSIFMTU, &ifr) == EINVAL);
    assert(gncm_if_ioctl(gncm.ifp, SIOCADDMULTI, NULL) == 0);
    assert(gncm_if_ioctl(gncm.ifp, SIOCDELMULTI, NULL) == 0);

    struct ifmediareq ifm;
    memset(&ifm, 0, sizeof(ifm));
    assert(gncm_if_ioctl(gncm.ifp, SIOCGIFMEDIA64, &ifm) == 0);
    assert(ifm.ifm_status == (IFM_AVALID | IFM_ACTIVE));
    assert(ifm.ifm_active == (IFM_ETHER | IFM_1000_T | IFM_FDX));

    ifr.ifr_media = IFM_ETHER | IFM_AUTO;
    assert(gncm_if_ioctl(gncm.ifp, SIOCSIFMEDIA, &ifr) == 0);
    ifr.ifr_media = IFM_ETHER | IFM_NONE;
    assert(gncm_if_ioctl(gncm.ifp, SIOCSIFMEDIA, &ifr) == EOPNOTSUPP);

    /* Clear IFF_UP via SIOCSIFFLAGS -> clears IFF_RUNNING */
    (void)ifnet_set_flags(gncm.ifp, 0u, IFF_UP);
    assert(gncm_if_ioctl(gncm.ifp, SIOCSIFFLAGS, NULL) == 0);
    assert((ifnet_flags(gncm.ifp) & IFF_RUNNING) == 0u);
    assert(gncm_if_ioctl(gncm.ifp, SIOCSIFADDR, NULL) == 0);
    assert((ifnet_flags(gncm.ifp) & (IFF_UP | IFF_RUNNING)) == (IFF_UP | IFF_RUNNING));
    assert(gncm_if_ioctl(gncm.ifp, 0xdeadbeefUL, NULL) == EOPNOTSUPP);

    /* 5. CLEAR_FEATURE(ENDPOINT_HALT) on EP 0x02 re-arms RX cleanly */
    uint8_t s_clrhalt[8] = { 0x02u, 0x01u, 0u, 0u, GUSBNCM_EP_NCM_OUT, 0u, 0u, 0u };
    assert(gncm_handle_setup(s_clrhalt, data) == 1 && u.phase == WAIT2);
    assert(mock_ep_clear_stall_calls[GNCM_EP_OUT] == 1u && gncm.busy[GNCM_SLOT_OUT] == 1u);

    giulia_usb_ncm_status();
    gncm_shutdown();
    assert(gncm.stopping == 1u && gncm.link_up == 0u);
    gncm_if_detached(gncm.ifp);
    assert(gncm.ifp == NULL && mock_mbuf_live == 0u);
}

static void test_txtest_ipv4_arp_icmp_and_renotify(void)
{
    reset_mocks(1);
    gncm_init_dma(40u);
    mock_dalepena |= gncm_configure(512u);
    uint8_t *data = mock_acm_dma + DATA;
    uint8_t s_alt1[8] = { 0x01u, 0x0bu, 1u, 0u, 3u, 0u, 0u, 0u };
    assert(gncm_handle_setup(s_alt1, data) == 1);
    assert(gncm_poll() == 1u); complete_dwc3_trb(GNCM_EP_INT, 16u, 0u);
    assert(gncm_poll() == 1u); complete_dwc3_trb(GNCM_EP_INT, 8u, 0u);
    (void)gncm_net_deliver_step();
    assert(gncm.ifp != NULL && gncm.speed_notified == 1u);

    /* Non-NCM command returns 0; read-only status/ipv4 allowed without giulia_debug=1 */
    assert(giulia_usb_ncm_command("ping") == 0);
    assert(giulia_usb_ncm_command("usb.ncm.status") == 1);
    assert(giulia_usb_ncm_command("usb.ncm.ipv4") == 1);

    /* Mutating commands rejected when giulia_debug=0 */
    mock_bootarg_debug = 0;
    assert(giulia_usb_ncm_command("usb.ncm.txtest") == 1);
    assert(giulia_usb_ncm_command("usb.ncm.ipv4 10.77.0.2") == 1);
    assert(giulia_usb_ncm_command("usb.ncm.renotify") == 1);
    assert(gusbncm_ring_count(&gncm.tx_ring) == 0u && gncm.responder_enabled == 0u);

    /* Enable giulia_debug=1 -> usb.ncm.txtest queues 4 Gratuitous ARP frames -> 1 NTB16 */
    mock_bootarg_debug = 1;
    assert(giulia_usb_ncm_command("usb.ncm.txtest") == 1);
    assert(gusbncm_ring_count(&gncm.tx_ring) == 4u);
    assert(gncm_poll() == 1u);
    unsigned wire_len = get_trb_requested_len(GNCM_EP_IN);
    struct gusbncm_rx_frame rx_out[16];
    size_t rx_n = 0u;
    assert(gusbncm_rx_unpack(&gncm.cfg, NULL, (const uint8_t *)gncm.tx_dma,
        wire_len, rx_out, 16u, &rx_n, NULL) == GUSBNCM_OK);
    assert(rx_n == 4u);
    for (size_t i = 0u; i < 4u; i++) {
        assert(rx_out[i].length == GUSBNCM_ETH_MIN_WIRE_LEN);
        assert(gusbncm_get_be16(rx_out[i].data + 12) == GUSBNCM_ETHERTYPE_ARP);
        assert(gusbncm_get_be32(rx_out[i].data + 28) == GUSBNCM_DEFAULT_IPV4);
        assert(gusbncm_get_be32(rx_out[i].data + 38) == GUSBNCM_DEFAULT_IPV4);
    }
    complete_dwc3_trb(GNCM_EP_IN, wire_len, 0u);
    assert(gncm.tx_pkts == 4u && gncm.tx_ntb_ok == 1u && gncm.tx_drops == 0u);

    /* Reject out-of-range burst counts and invalid IPv4 addresses */
    assert(giulia_usb_ncm_command("usb.ncm.ping 99") == 1);
    assert(giulia_usb_ncm_command("usb.ncm.ipv4 127.0.0.1") == 1);
    assert(gusbncm_ring_count(&gncm.tx_ring) == 0u && gncm.responder_enabled == 0u);

    /* Enable in-kernel ARP + ICMP responder on 10.77.0.2 (also emits 1 gratuitous ARP) */
    assert(giulia_usb_ncm_command("usb.ncm.ipv4 10.77.0.2") == 1);
    assert(gncm.responder_enabled == 1u && gncm.local_ipv4 == GUSBNCM_DEFAULT_IPV4);
    assert(gusbncm_ring_count(&gncm.tx_ring) == 1u);
    assert(gncm_poll() == 1u);
    complete_dwc3_trb(GNCM_EP_IN, get_trb_requested_len(GNCM_EP_IN), 0u);

    /* Host sends aggregated NTB16 containing:
     *   [0] ARP Request for 10.77.0.2 (handled -> ARP Reply)
     *   [1] ICMP Echo Request 64 B payload to 10.77.0.2 (handled -> ICMP Reply)
     *   [2] ICMP Echo Request 1400 B MTU payload to 10.77.0.2 (handled -> ICMP Reply)
     *   [3] Unrelated IPv4 TCP packet (passed through to BSD ifnet_input!)
     */
    static const uint8_t dev_mac[6] = GUSBNCM_DEFAULT_DEV_MAC_INIT;
    static const uint8_t host_mac[6] = GUSBNCM_DEFAULT_HOST_MAC_INIT;
    uint8_t arp_req[60];
    memset(arp_req, 0, sizeof(arp_req));
    memset(arp_req, 0xff, 6u);
    memcpy(arp_req + 6, host_mac, 6u);
    gusbncm_put_be16(arp_req + 12, GUSBNCM_ETHERTYPE_ARP);
    gusbncm_put_be16(arp_req + 14, 1u);
    gusbncm_put_be16(arp_req + 16, GUSBNCM_ETHERTYPE_IPV4);
    arp_req[18] = 6u; arp_req[19] = 4u;
    gusbncm_put_be16(arp_req + 20, 1u);
    memcpy(arp_req + 22, host_mac, 6u);
    gusbncm_put_be32(arp_req + 28, 0x0a4d0001u);
    gusbncm_put_be32(arp_req + 38, GUSBNCM_DEFAULT_IPV4);

    static uint8_t icmp_small[14 + 20 + 8 + 32];
    static uint8_t icmp_mtu[14 + 20 + 8 + 1400];
    uint8_t *icmp_pkts[2] = { icmp_small, icmp_mtu };
    const size_t icmp_plens[2] = { 32u, 1400u };
    for (unsigned k = 0u; k < 2u; k++) {
        size_t plen = icmp_plens[k];
        size_t ilen = 8u + plen;
        size_t itot = 20u + ilen;
        uint8_t *p = icmp_pkts[k];
        memset(p, 0, 14u + itot);
        memcpy(p + 0, dev_mac, 6u);
        memcpy(p + 6, host_mac, 6u);
        gusbncm_put_be16(p + 12, GUSBNCM_ETHERTYPE_IPV4);
        uint8_t *iph = p + 14;
        iph[0] = 0x45u;
        gusbncm_put_be16(iph + 2, (uint16_t)itot);
        gusbncm_put_be16(iph + 4, (uint16_t)(0x2000u + k));
        gusbncm_put_be16(iph + 6, 0x4000u);
        iph[8] = 64u; iph[9] = 1u;
        gusbncm_put_be32(iph + 12, 0x0a4d0001u);
        gusbncm_put_be32(iph + 16, GUSBNCM_DEFAULT_IPV4);
        gusbncm_put_be16(iph + 10, gusbncm_inet_cksum(iph, 20u));
        uint8_t *ic = iph + 20;
        ic[0] = 8u; ic[1] = 0u;
        gusbncm_put_be16(ic + 4, 0x7777u);
        gusbncm_put_be16(ic + 6, (uint16_t)(k + 1u));
        for (size_t j = 0u; j < plen; j++) ic[8u + j] = (uint8_t)((j * 7u + k + 1u) & 0xffu);
        gusbncm_put_be16(ic + 2, gusbncm_inet_cksum(ic, ilen));
    }

    uint8_t tcp_pkt[64];
    fill_eth(tcp_pkt, sizeof(tcp_pkt), 0x02u, 0xaa);
    tcp_pkt[14] = 0x45u;
    tcp_pkt[23] = 6u; /* TCP, not ICMP -> must forward to BSD ifnet_input */

    struct gusbncm_tx htx;
    assert(gusbncm_tx_begin(&htx, &gncm.cfg, (uint8_t *)gncm.rx_dma, GNCM_DMA_PAGE, 0u) == GUSBNCM_OK);
    assert(gusbncm_tx_append(&htx, arp_req, sizeof(arp_req)) == GUSBNCM_OK);
    assert(gusbncm_tx_append(&htx, icmp_small, sizeof(icmp_small)) == GUSBNCM_OK);
    assert(gusbncm_tx_append(&htx, icmp_mtu, sizeof(icmp_mtu)) == GUSBNCM_OK);
    assert(gusbncm_tx_append(&htx, tcp_pkt, sizeof(tcp_pkt)) == GUSBNCM_OK);
    size_t rx_wire = 0u; unsigned hzlp = 0u;
    assert(gusbncm_tx_finish(&htx, NULL, &rx_wire, &hzlp) == GUSBNCM_OK);

    complete_dwc3_trb(GNCM_EP_OUT, (unsigned)rx_wire, 0u);
    assert(gncm_net_deliver_step() == 4u);
    assert(gncm.arp_replies == 1u && gncm.icmp_replies == 2u);
    assert(mock_ifnet_input_calls == 1u && mock_rx_captured == 1u);
    assert(memcmp(mock_rx_frames[0], tcp_pkt, sizeof(tcp_pkt)) == 0);

    /* Coalesced TX NTB16 carries ARP Reply + 2 ICMP Echo Replies back to host! */
    assert(gusbncm_ring_count(&gncm.tx_ring) == 3u);
    assert(gncm_poll() == 1u);
    unsigned rep_wire = get_trb_requested_len(GNCM_EP_IN);
    assert(gusbncm_rx_unpack(&gncm.cfg, NULL, (const uint8_t *)gncm.tx_dma,
        rep_wire, rx_out, 16u, &rx_n, NULL) == GUSBNCM_OK && rx_n == 3u);
    assert(gusbncm_get_be16(rx_out[0].data + 12) == GUSBNCM_ETHERTYPE_ARP &&
           gusbncm_get_be16(rx_out[0].data + 20) == 2u);
    assert(rx_out[1].length == sizeof(icmp_small) && rx_out[1].data[34] == 0u &&
           gusbncm_inet_cksum(rx_out[1].data + 14, 20u) == 0u &&
           gusbncm_inet_cksum(rx_out[1].data + 34, 8u + 32u) == 0u);
    assert(rx_out[2].length == sizeof(icmp_mtu) && rx_out[2].data[34] == 0u &&
           gusbncm_inet_cksum(rx_out[2].data + 14, 20u) == 0u &&
           gusbncm_inet_cksum(rx_out[2].data + 34, 8u + 1400u) == 0u &&
           memcmp(rx_out[2].data + 42, icmp_mtu + 42, 1400u) == 0);
    complete_dwc3_trb(GNCM_EP_IN, rep_wire, 0u);

    /* Turning responder off restores 100% pass-through to BSD ifnet_input */
    assert(giulia_usb_ncm_command("usb.ncm.ipv4 off") == 1 && gncm.responder_enabled == 0u);
    assert(gusbncm_tx_begin(&htx, &gncm.cfg, (uint8_t *)gncm.rx_dma, GNCM_DMA_PAGE, 1u) == GUSBNCM_OK);
    assert(gusbncm_tx_append(&htx, arp_req, sizeof(arp_req)) == GUSBNCM_OK);
    assert(gusbncm_tx_finish(&htx, NULL, &rx_wire, &hzlp) == GUSBNCM_OK);
    complete_dwc3_trb(GNCM_EP_OUT, (unsigned)rx_wire, 0u);
    assert(gncm_net_deliver_step() == 1u);
    assert(gncm.arp_replies == 1u && mock_ifnet_input_calls == 2u);

    /* usb.ncm.renotify re-emits CONNECTION_SPEED_CHANGE (16 B) then NETWORK_CONNECTION (8 B) */
    assert(giulia_usb_ncm_command("usb.ncm.renotify") == 1 && gncm.speed_notified == 0u);
    assert(gncm_poll() == 1u && get_trb_requested_len(GNCM_EP_INT) == 16u);
    complete_dwc3_trb(GNCM_EP_INT, 16u, 0u);
    assert(gncm.speed_notified == 1u);
    assert(gncm_poll() == 1u && get_trb_requested_len(GNCM_EP_INT) == 8u);
    complete_dwc3_trb(GNCM_EP_INT, 8u, 0u);

    giulia_usb_ncm_status();
    gncm_shutdown();
    gncm_if_detached(gncm.ifp);
    assert(mock_mbuf_live == 0u);
}

int main(void)
{
    test_zero_footprint_when_disabled();
    test_hw_guard_and_dma_fallback();
    test_composite_ep0_and_set_interface_lifecycle();
    test_tx_rx_ntb_aggregation_zlp_and_reentrant_input();
    test_backpressure_errors_ioctls_and_en2_fallback();
    test_txtest_ipv4_arp_icmp_and_renotify();
    puts("USB CDC-NCM runtime: opt-in zero-footprint, 480Mbps SPEED->LINK notify, txtest/ARP/ICMP responder, SPSC rings, NTB16+ZLP, and BSD ifnet passed");
    return 0;
}
