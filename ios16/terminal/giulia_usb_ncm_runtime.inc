/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SM8650 DWC3 USB 2.0 High-Speed CDC-NCM 1.0 Runtime + Darwin 22 BSD ifnet (en1).
 *
 * Opt-in strictly behind boot-arg `giulia_usb_ncm=1` (default 0):
 *   - When `giulia_usb_ncm=0`, ZERO DMA is allocated, ZERO threads or ifnets are
 *     created, and DWC3 descriptors/endpoints/COM7 ACM behavior are 100% untouched.
 *   - When `giulia_usb_ncm=1`, switches DWC3 to the 160-byte Composite IAD
 *     configuration (VID 0x1209, PID 0x0002):
 *       Function 0 (IF 0..1): CDC-ACM Console (EP 0x82 INT, 0x01 OUT, 0x81 IN)
 *       Function 1 (IF 2..3): CDC-NCM 1.0 en1 (EP 0x84 INT, 0x02 OUT, 0x83 IN)
 *   - DWC3 physical endpoints:
 *       EP 4 = 0x02 (NCM Bulk OUT RX NTB16, 16 KiB single-page DMA)
 *       EP 7 = 0x83 (NCM Bulk IN  TX NTB16, 16 KiB single-page DMA, TxFIFO 3)
 *       EP 9 = 0x84 (NCM Interrupt IN,      64 B cache-line buffer, TxFIFO 4)
 *   - Decoupled lock-free SPSC Ethernet frame rings separate DWC3 transfer
 *     completions from a dedicated kernel worker thread driving Darwin 22 BSD
 *     `ifnet` (`en1`, MTU 1500, device MAC 02:47:49:55:4c:01 paired with host
 *     MAC 02:47:49:55:4c:02). Zero mbuf/ifnet calls occur inside DWC3 event
 *     handling, and DWC3 polling never acquires any mutex.
 */
#ifndef GIULIA_USB_NCM_H
#include "giulia_usb_ncm.h"
#endif

#define GNCM_EP_OUT             4u  /* USB 0x02 (EP2 OUT) -> Bulk OUT RX NTB16 */
#define GNCM_EP_IN              7u  /* USB 0x83 (EP3 IN)  -> Bulk IN  TX NTB16 */
#define GNCM_EP_INT             9u  /* USB 0x84 (EP4 IN)  -> Interrupt IN */
#define GNCM_SLOT_OUT           0u
#define GNCM_SLOT_IN            1u
#define GNCM_SLOT_INT           2u
#define GNCM_EP_SLOTS           3u

#define GNCM_DMA_PAGE           0x4000u /* 16 KiB single page (passes vusb_dma_allowed) */
#define GNCM_TRB_OUT_OFF        0x0000u /* Separate 64 B cache lines in ctl_dma */
#define GNCM_TRB_IN_OFF         0x0040u
#define GNCM_TRB_INT_OFF        0x0080u
#define GNCM_INT_BUF_OFF        0x0100u

#define GNCM_EP_MASK_DATA       ((1u << GNCM_EP_OUT) | (1u << GNCM_EP_IN))
#define GNCM_EP_MASK_INT        (1u << GNCM_EP_INT)
#define GNCM_GHWPARAMS3         0xc14cu
#define GNCM_EP0_DATA_CAP       512u    /* u.dma + DATA (0x1300) .. NOTIFY (0x1500) */

#define GNCM_NOTIFY_LINK_DOWN   0x01u
#define GNCM_NOTIFY_LINK_UP     0x02u
#define GNCM_NOTIFY_SPEED       0x04u
#define GNCM_NET_RX_BUDGET      64u
#define GNCM_IF_UNIT_FIRST      1u
#define GNCM_IF_UNIT_LAST       7u

extern void giulia_usb_ncm_status(void);
extern int giulia_usb_ncm_command(const char *cmd);

static const unsigned gncm_slot_ep[GNCM_EP_SLOTS] = {
    GNCM_EP_OUT, GNCM_EP_IN, GNCM_EP_INT
};
static const unsigned gncm_slot_trb_off[GNCM_EP_SLOTS] = {
    GNCM_TRB_OUT_OFF, GNCM_TRB_IN_OFF, GNCM_TRB_INT_OFF
};

#ifndef GIULIA_USBNCM_HOST_TEST
static LCK_GRP_DECLARE(gncm_lck_grp, "giulia_usb_ncm");
static LCK_MTX_DECLARE(gncm_tx_prod_lock, &gncm_lck_grp);

static void gncm_tx_prod_acquire(void) { lck_mtx_lock(&gncm_tx_prod_lock); }
static void gncm_tx_prod_release(void) { lck_mtx_unlock(&gncm_tx_prod_lock); }

static int gncm_bootarg_enabled(void)
{
    int enabled = 0;
    PE_parse_boot_argn("giulia_usb_ncm", &enabled, sizeof(enabled));
    return enabled == 1;
}

static int gncm_debug_enabled(void)
{
    int dbg = 0;
    PE_parse_boot_argn("giulia_debug", &dbg, sizeof(dbg));
    return dbg == 1;
}

static void gncm_sync_pa(uint64_t pa, unsigned len)
{
    flush_dcache64((addr64_t)pa, len, TRUE);
    __asm__ volatile("dsb sy" ::: "memory");
}

static int gncm_alloc_dma_page(unsigned width, vm_offset_t *va_out, uint64_t *pa_out)
{
    vm_offset_t va = 0;
    if (kmem_alloc_contig(kernel_map, &va, GNCM_DMA_PAGE, PAGE_MASK, 0, 0,
            KMA_DATA | KMA_ZERO | KMA_PERMANENT, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
        return -1;
    }
    ppnum_t pn = pmap_find_phys(kernel_pmap, (addr64_t)va);
    if (!pn) {
        return -1;
    }
    uint64_t pa = ptoa_64(pn);
    if (!vusb_dma_allowed(pa, GNCM_DMA_PAGE, width)) {
        return -1;
    }
    for (unsigned off = 0u; off < GNCM_DMA_PAGE; off += (unsigned)PAGE_SIZE) {
        ppnum_t page = pmap_find_phys(kernel_pmap, (addr64_t)(va + off));
        if (!page || ptoa_64(page) != pa + off) {
            return -1;
        }
    }
    gncm_sync_pa(pa, GNCM_DMA_PAGE);
    *va_out = va;
    *pa_out = pa;
    return 0;
}

static void gncm_wake_usb(void)
{
    (void)thread_wakeup((event_t)&u.sleep_channel);
}
#endif

static struct {
    struct gusbncm_config cfg;
    struct gusbncm_stats stats;
    struct gusbncm_frame_ring rx_ring;
    struct gusbncm_frame_ring tx_ring;
    vm_offset_t ctl_dma;
    vm_offset_t rx_dma;
    vm_offset_t tx_dma;
    uint64_t ctl_pa;
    uint64_t rx_pa;
    uint64_t tx_pa;
    ifnet_t ifp;
    uint64_t tx_pkts;
    uint64_t rx_pkts;
    uint64_t tx_bytes;
    uint64_t rx_bytes;
    uint64_t tx_ntb_ok;
    uint64_t rx_ntb_ok;
    uint64_t tx_drops;
    uint64_t rx_errors;
    uint64_t arp_replies;
    uint64_t icmp_replies;
    uint32_t local_ipv4;
    unsigned responder_enabled;
    unsigned resource[GNCM_EP_SLOTS];
    unsigned requested[GNCM_EP_SLOTS];
    unsigned busy[GNCM_EP_SLOTS];
    unsigned enabled;
    unsigned failed;
    unsigned configured;
    unsigned altsetting;
    unsigned link_up;
    unsigned link_change_pending;
    unsigned stopping;
    unsigned net_started;
    unsigned notify_mask;
    unsigned int_inflight_kind;
    unsigned speed_notified;
    unsigned notify_cnt;
    unsigned tx_zlp_pending;
    unsigned if_unit;
    uint16_t tx_seq;
    uint8_t ep0_out_pending;
    uint8_t ep0_req;
    uint16_t ep0_val;
    uint16_t ep0_idx;
    uint16_t ep0_len;
    uint8_t dev_mac[6];
    uint8_t reply_buf[GUSBNCM_RING_FRAME_CAP];
    char ifname[16];
    int net_wake;
} gncm;

#ifndef GIULIA_USBNCM_HOST_TEST
static void gncm_wake_net(void)
{
    (void)thread_wakeup((event_t)&gncm.net_wake);
}
#endif

static int gncm_ep_to_slot(unsigned ep)
{
    if (ep == GNCM_EP_OUT) return (int)GNCM_SLOT_OUT;
    if (ep == GNCM_EP_IN)  return (int)GNCM_SLOT_IN;
    if (ep == GNCM_EP_INT) return (int)GNCM_SLOT_INT;
    return -1;
}

static void gncm_fail(const char *why)
{
    if (!__atomic_exchange_n(&gncm.failed, 1u, __ATOMIC_ACQ_REL)) {
        printf("GIULIA NCM: stopped (%s); COM7 ACM console remains active\n", why);
    }
    __atomic_store_n(&gncm.altsetting, 0u, __ATOMIC_RELEASE);
    if (__atomic_exchange_n(&gncm.link_up, 0u, __ATOMIC_ACQ_REL) != 0u) {
        __atomic_store_n(&gncm.link_change_pending, 1u, __ATOMIC_RELEASE);
        gncm_wake_net();
    }
}

static int gncm_epcmd(unsigned ep, unsigned cmd, uint32_t p0, uint32_t p1, uint32_t p2)
{
    int slot = gncm_ep_to_slot(ep);
    if (u.failed || __atomic_load_n(&gncm.failed, __ATOMIC_ACQUIRE) || slot < 0) {
        return -1;
    }
    wr(EPBASE(ep) + 8u, p0);
    wr(EPBASE(ep) + 4u, p1);
    wr(EPBASE(ep), p2);
    wr(EPBASE(ep) + 12u, cmd | ACTIVE);
    for (unsigned n = 0u; n < 1000u; n++) {
        uint32_t v = rd(EPBASE(ep) + 12u);
        if (!(v & ACTIVE)) {
            if ((v >> 12) & 15u) {
                gncm_fail("endpoint command status");
                return -1;
            }
            if ((cmd & 15u) == START) {
                gncm.resource[slot] = (v >> 16) & 0x7fu;
            }
            return 0;
        }
        delay(1);
    }
    gncm_fail("endpoint command timeout");
    return -1;
}

static int gncm_transfer(unsigned slot, uint64_t buf_pa, unsigned length)
{
    if (u.failed || __atomic_load_n(&gncm.failed, __ATOMIC_ACQUIRE)) {
        return -1;
    }
    if (slot >= GNCM_EP_SLOTS || gncm.busy[slot] || length > GNCM_DMA_PAGE) {
        gncm_fail("transfer ownership/bounds");
        return -1;
    }
    unsigned off = gncm_slot_trb_off[slot];
    uint64_t trb_pa = gncm.ctl_pa + off;
    volatile uint32_t *trb = (volatile uint32_t *)(gncm.ctl_dma + off);
    trb[0] = (uint32_t)buf_pa;
    trb[1] = (uint32_t)(buf_pa >> 32);
    trb[2] = length;
    trb[3] = T_NORMAL | TRB_FLAGS;
    gncm.requested[slot] = length;
    if (length) {
        gncm_sync_pa(buf_pa, length);
    }
    gncm_sync_pa(trb_pa, 16u);
    gncm.busy[slot] = 1u;
    if (gncm_epcmd(gncm_slot_ep[slot], START,
            (uint32_t)(trb_pa >> 32), (uint32_t)trb_pa, 0u) != 0) {
        gncm.busy[slot] = 0u;
        return -1;
    }
    return 0;
}

static int gncm_complete(unsigned slot)
{
    if (slot >= GNCM_EP_SLOTS || !gncm.busy[slot]) {
        return -1;
    }
    unsigned off = gncm_slot_trb_off[slot];
    gncm_sync_pa(gncm.ctl_pa + off, 16u);
    volatile uint32_t *trb = (volatile uint32_t *)(gncm.ctl_dma + off);
    unsigned left = trb[2] & 0xffffffu;
    if ((trb[3] & HWO) || (trb[2] >> 28) || left > gncm.requested[slot]) {
        gncm.busy[slot] = 0u;
        return -1;
    }
    gncm.busy[slot] = 0u;
    return (int)(gncm.requested[slot] - left);
}

static void gncm_end_ep(unsigned slot)
{
    if (slot >= GNCM_EP_SLOTS || !gncm.busy[slot]) {
        return;
    }
    unsigned ep = gncm_slot_ep[slot];
    if (gncm.resource[slot] != 0u) {
        (void)gncm_epcmd(ep, END | FORCE_REMOVE | (gncm.resource[slot] << 16), 0u, 0u, 0u);
    }
    gncm.busy[slot] = 0u;
    if (slot == GNCM_SLOT_INT) {
        gncm.int_inflight_kind = 0u;
    }
}

static void gncm_rx_arm(void)
{
    if (!gncm.enabled || !gncm.configured ||
        __atomic_load_n(&gncm.altsetting, __ATOMIC_ACQUIRE) != 1u ||
        __atomic_load_n(&gncm.failed, __ATOMIC_ACQUIRE) ||
        gncm.busy[GNCM_SLOT_OUT]) {
        return;
    }
    unsigned max_rx = gncm.cfg.ntb_out_max_size;
    if (max_rx > GNCM_DMA_PAGE) {
        max_rx = GNCM_DMA_PAGE;
    }
    (void)gncm_transfer(GNCM_SLOT_OUT, gncm.rx_pa, max_rx);
}

static void gncm_init_dma(unsigned width)
{
    gusbncm_zero(&gncm, sizeof(gncm));
    if (!gncm_bootarg_enabled()) {
        return;
    }
    uint32_t hw3 = rd(GNCM_GHWPARAMS3);
    unsigned num_eps = (hw3 >> 12) & 0x3fu;
    unsigned num_in_eps = (hw3 >> 18) & 0x1fu;
    if (num_eps < 10u || num_in_eps < 5u) {
        printf("GIULIA NCM: controller lacks EP budget (eps=%u in_eps=%u); staying ACM-only\n",
            num_eps, num_in_eps);
        return;
    }
    vm_offset_t ctl_va = 0, rx_va = 0, tx_va = 0;
    uint64_t ctl_pa = 0, rx_pa = 0, tx_pa = 0;
    if (gncm_alloc_dma_page(width, &ctl_va, &ctl_pa) != 0 ||
        gncm_alloc_dma_page(width, &rx_va, &rx_pa) != 0 ||
        gncm_alloc_dma_page(width, &tx_va, &tx_pa) != 0) {
        printf("GIULIA NCM: DMA allocation/guard failed; staying ACM-only\n");
        return;
    }
    static const uint8_t dev_mac[6] = GUSBNCM_DEFAULT_DEV_MAC_INIT;
    gusbncm_config_default(&gncm.cfg);
    gusbncm_copy(gncm.dev_mac, dev_mac, 6u);
    gncm.local_ipv4 = GUSBNCM_DEFAULT_IPV4;
    gncm.responder_enabled = 0u;
    gusbncm_ring_reset(&gncm.rx_ring);
    gusbncm_ring_reset(&gncm.tx_ring);
    gncm.ctl_dma = ctl_va;
    gncm.rx_dma = rx_va;
    gncm.tx_dma = tx_va;
    gncm.ctl_pa = ctl_pa;
    gncm.rx_pa = rx_pa;
    gncm.tx_pa = tx_pa;
    __atomic_store_n(&gncm.enabled, 1u, __ATOMIC_RELEASE);
    printf("GIULIA NCM: opt-in enabled; composite ACM+NCM (1209:0002) "
           "dev_mac=%02x:%02x:%02x:%02x:%02x:%02x host_mac=%02x:%02x:%02x:%02x:%02x:%02x "
           "dma=%llx/%llx/%llx\n",
           gncm.dev_mac[0], gncm.dev_mac[1], gncm.dev_mac[2],
           gncm.dev_mac[3], gncm.dev_mac[4], gncm.dev_mac[5],
           gncm.cfg.net_address[0], gncm.cfg.net_address[1], gncm.cfg.net_address[2],
           gncm.cfg.net_address[3], gncm.cfg.net_address[4], gncm.cfg.net_address[5],
           (unsigned long long)ctl_pa, (unsigned long long)rx_pa, (unsigned long long)tx_pa);
}

static void gncm_stop_all(void)
{
    if (!__atomic_load_n(&gncm.enabled, __ATOMIC_ACQUIRE)) {
        return;
    }
    for (unsigned slot = 0u; slot < GNCM_EP_SLOTS; slot++) {
        gncm_end_ep(slot);
    }
    gncm.configured = 0u;
    gncm.ep0_out_pending = 0u;
    gncm.tx_zlp_pending = 0u;
    gncm.notify_mask = 0u;
    gncm.int_inflight_kind = 0u;
    __atomic_store_n(&gncm.speed_notified, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&gncm.altsetting, 0u, __ATOMIC_RELEASE);
    uint32_t drained = gusbncm_ring_drain(&gncm.tx_ring);
    if (drained != 0u) {
        __atomic_fetch_add(&gncm.tx_drops, (uint64_t)drained, __ATOMIC_RELAXED);
    }
    if (__atomic_exchange_n(&gncm.link_up, 0u, __ATOMIC_ACQ_REL) != 0u) {
        __atomic_store_n(&gncm.link_change_pending, 1u, __ATOMIC_RELEASE);
        gncm_wake_net();
    }
}

static uint32_t gncm_configure(unsigned mps)
{
    if (!__atomic_load_n(&gncm.enabled, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&gncm.failed, __ATOMIC_ACQUIRE)) {
        return 0u;
    }
    unsigned bulk_mps = (mps == 512u) ? 512u : 64u;
    gncm.cfg.usb_mps = (uint16_t)bulk_mps;

    /* Allocate DWC3 transfer resources once under configure()'s DEPSTARTCFG(2):
     *   EP 9 (0x84): NCM Interrupt IN, 16 B MPS, TxFIFO 4, bInterval_m1=8
     *   EP 4 (0x02): NCM Bulk OUT, bulk_mps, RxFIFO (kept masked until alt=1)
     *   EP 7 (0x83): NCM Bulk IN,  bulk_mps, TxFIFO 3 (kept masked until alt=1)
     */
    if (gncm_epcmd(GNCM_EP_INT, SET_CONFIG,
            (3u << 1) | (16u << 3) | (4u << 17),
            (1u << 8) | (8u << 16) | (GNCM_EP_INT << 25), 0u) ||
        gncm_epcmd(GNCM_EP_INT, SET_RESOURCE, 1u, 0u, 0u) ||
        gncm_epcmd(GNCM_EP_OUT, SET_CONFIG,
            (2u << 1) | (bulk_mps << 3),
            (1u << 8) | (GNCM_EP_OUT << 25), 0u) ||
        gncm_epcmd(GNCM_EP_OUT, SET_RESOURCE, 1u, 0u, 0u) ||
        gncm_epcmd(GNCM_EP_IN, SET_CONFIG,
            (2u << 1) | (bulk_mps << 3) | (3u << 17),
            (1u << 8) | (GNCM_EP_IN << 25), 0u) ||
        gncm_epcmd(GNCM_EP_IN, SET_RESOURCE, 1u, 0u, 0u)) {
        return 0u;
    }
    gncm.configured = 1u;
    gncm.tx_zlp_pending = 0u;
    gncm.tx_seq = 0u;
    gncm.notify_mask = 0u;
    gncm.int_inflight_kind = 0u;
    __atomic_store_n(&gncm.speed_notified, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&gncm.altsetting, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&gncm.link_up, 0u, __ATOMIC_RELEASE);
    printf("GIULIA NCM: CDC-NCM configured (bulk MPS %u, IF 3 alt 0 idle)\n", bulk_mps);
    /* Enable only NCM Interrupt IN (EP 9) initially; Bulk EPs wait for alt 1. */
    return GNCM_EP_MASK_INT;
}

static int gncm_set_altsetting(unsigned alt)
{
    if (!__atomic_load_n(&gncm.enabled, __ATOMIC_ACQUIRE) ||
        !gncm.configured ||
        __atomic_load_n(&gncm.failed, __ATOMIC_ACQUIRE) ||
        alt > 1u) {
        return -1;
    }
    /* Always stop in-flight data transfers cleanly before changing altsetting. */
    gncm_end_ep(GNCM_SLOT_OUT);
    gncm_end_ep(GNCM_SLOT_IN);
    gncm.tx_zlp_pending = 0u;

    if (alt == 0u) {
        wr(DALEPENA, rd(DALEPENA) & ~GNCM_EP_MASK_DATA);
        uint32_t drained = gusbncm_ring_drain(&gncm.tx_ring);
        if (drained != 0u) {
            __atomic_fetch_add(&gncm.tx_drops, (uint64_t)drained, __ATOMIC_RELAXED);
        }
        __atomic_store_n(&gncm.altsetting, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&gncm.speed_notified, 0u, __ATOMIC_RELEASE);
        unsigned was_up = __atomic_exchange_n(&gncm.link_up, 0u, __ATOMIC_ACQ_REL);
        if (was_up != 0u) {
            gncm.notify_mask = GNCM_NOTIFY_LINK_DOWN;
            __atomic_store_n(&gncm.link_change_pending, 1u, __ATOMIC_RELEASE);
            gncm_wake_net();
        }
        printf("GIULIA NCM: IF 3 alt=0 (bulk disabled, link down)\n");
        return 0;
    }

    /* Alt 1: reset DATA0 toggles via DEPCFG(INIT) without re-allocating resources,
     * enable Bulk OUT/IN in DALEPENA, arm RX, and announce speed BEFORE link-up
     * on INT IN (Windows UsbNcm.sys caches m_TxLinkSpeed/m_RxLinkSpeed on
     * CONNECTION_SPEED_CHANGE and applies them in NetAdapterSetLinkState on
     * NETWORK_CONNECTION(1); per USB CDC-NCM 1.0 sec. 7.2).
     */
    unsigned bulk_mps = gncm.cfg.usb_mps;
    if (gncm_epcmd(GNCM_EP_OUT, SET_CONFIG,
            (2u << 1) | (bulk_mps << 3),
            (1u << 8) | (GNCM_EP_OUT << 25), 0u) ||
        gncm_epcmd(GNCM_EP_IN, SET_CONFIG,
            (2u << 1) | (bulk_mps << 3) | (3u << 17),
            (1u << 8) | (GNCM_EP_IN << 25), 0u)) {
        return -1;
    }
    wr(DALEPENA, rd(DALEPENA) | GNCM_EP_MASK_DATA);
    gncm.tx_seq = 0u;
    gncm.stats.rx_seq_init = 0u;
    __atomic_store_n(&gncm.speed_notified, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&gncm.altsetting, 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&gncm.link_up, 1u, __ATOMIC_RELEASE);
    gncm_rx_arm();
    gncm.notify_mask = GNCM_NOTIFY_SPEED | GNCM_NOTIFY_LINK_UP;
    __atomic_store_n(&gncm.link_change_pending, 1u, __ATOMIC_RELEASE);
    gncm_wake_net();
    printf("GIULIA NCM: IF 3 alt=1 (bulk enabled, link up, %u Mbps)\n",
        bulk_mps == 512u ? 480u : 12u);
    return 0;
}

static int gncm_handle_setup(const uint8_t *s, uint8_t *data)
{
    if (!__atomic_load_n(&gncm.enabled, __ATOMIC_ACQUIRE)) {
        return 0;
    }
    gncm.ep0_out_pending = 0u;

    uint8_t bm = s[0];
    uint8_t req = s[1];
    uint16_t val = (uint16_t)((uint16_t)s[2] | ((uint16_t)s[3] << 8));
    uint16_t idx = (uint16_t)((uint16_t)s[4] | ((uint16_t)s[5] << 8));
    uint16_t len = (uint16_t)((uint16_t)s[6] | ((uint16_t)s[7] << 8));

    /* Standard GET_DESCRIPTOR overrides for Composite IAD (ACM + NCM) */
    if (bm == 0x80u && req == 0x06u) {
        uint8_t dtype = (uint8_t)(val >> 8);
        uint8_t didx = (uint8_t)(val & 0xffu);
        size_t out_len = 0u;
        if (dtype == 1u && didx == 0u) {
            if (gusbncm_build_device_desc(GUSBNCM_DEFAULT_VID, GUSBNCM_DEFAULT_PID,
                    0x0100u, data) != GUSBNCM_OK) {
                stall();
                return 1;
            }
            out_len = GUSBNCM_DEV_DESC_LEN;
        } else if ((dtype == 2u || dtype == 7u) && didx == 0u) {
            uint16_t mps = (dtype == 7u)
                ? (uint16_t)(u.mps == 512u ? 64u : 512u)
                : (uint16_t)(u.mps == 512u ? 512u : 64u);
            if (gusbncm_build_composite_config_desc(mps, GUSBNCM_ETH_MAX_LEN, 4u,
                    GUSBNCM_CAP_ALL_SUPPORTED, data, GNCM_EP0_DATA_CAP, &out_len) != GUSBNCM_OK) {
                stall();
                return 1;
            }
            data[1] = dtype;
        } else if (dtype == 6u && didx == 0u) {
            if (gusbncm_build_qualifier_desc(data) != GUSBNCM_OK) {
                stall();
                return 1;
            }
            out_len = GUSBNCM_QUALIFIER_DESC_LEN;
        } else if (dtype == 3u && didx == 4u) {
            if (gusbncm_format_mac_usb_string(gncm.cfg.net_address,
                    data, GNCM_EP0_DATA_CAP, &out_len) != GUSBNCM_OK) {
                stall();
                return 1;
            }
        } else {
            return 0; /* Strings 0..3 and unknown descriptors use existing path */
        }
        if (len == 0u) {
            u.phase = WAIT2;
            return 1;
        }
        u.data_in = true;
        u.set_line = false;
        u.phase = DATA_PHASE;
        transfer(1u, DATA, (unsigned)(out_len < (size_t)len ? out_len : (size_t)len), T_DATA);
        return 1;
    }

    /* Standard SET_INTERFACE for NCM Comm (IF 2) and NCM Data (IF 3) */
    if (bm == 0x01u && req == 0x0bu &&
        (idx == GUSBNCM_IF_NCM_COMM || idx == GUSBNCM_IF_NCM_DATA)) {
        if (len != 0u) {
            stall();
            return 1;
        }
        if (idx == GUSBNCM_IF_NCM_COMM) {
            if (val != 0u) {
                stall();
                return 1;
            }
            u.phase = WAIT2;
            return 1;
        }
        if (gncm_set_altsetting((unsigned)val) != 0) {
            stall();
            return 1;
        }
        u.phase = WAIT2;
        return 1;
    }

    /* Standard GET_INTERFACE for NCM Comm (IF 2) and NCM Data (IF 3) */
    if (bm == 0x81u && req == 0x0au &&
        (idx == GUSBNCM_IF_NCM_COMM || idx == GUSBNCM_IF_NCM_DATA)) {
        if (val != 0u || len != 1u) {
            stall();
            return 1;
        }
        data[0] = (idx == GUSBNCM_IF_NCM_DATA)
            ? (uint8_t)__atomic_load_n(&gncm.altsetting, __ATOMIC_ACQUIRE)
            : 0u;
        u.data_in = true;
        u.set_line = false;
        u.phase = DATA_PHASE;
        transfer(1u, DATA, 1u, T_DATA);
        return 1;
    }

    /* Standard CLEAR_FEATURE(ENDPOINT_HALT) on NCM endpoints 0x02, 0x83, 0x84 */
    if (bm == 0x02u && req == 0x01u && val == 0u && len == 0u &&
        (idx == GUSBNCM_EP_NCM_OUT || idx == GUSBNCM_EP_NCM_IN || idx == GUSBNCM_EP_NCM_INT)) {
        unsigned ep = (((unsigned)idx & 15u) * 2u) + (((unsigned)idx >> 7) & 1u);
        int slot = gncm_ep_to_slot(ep);
        if (slot < 0 || __atomic_load_n(&gncm.failed, __ATOMIC_ACQUIRE)) {
            stall();
            return 1;
        }
        gncm_end_ep((unsigned)slot);
        (void)gncm_epcmd(ep, CLEAR_STALL, 0u, 0u, 0u);
        if ((unsigned)slot == GNCM_SLOT_OUT &&
            __atomic_load_n(&gncm.altsetting, __ATOMIC_ACQUIRE) == 1u) {
            gncm_rx_arm();
        }
        u.phase = WAIT2;
        return 1;
    }

    /* Class-specific CDC-NCM control requests on Interface 2 */
    if ((bm == 0xa1u || bm == 0x21u) && idx == GUSBNCM_IF_NCM_COMM) {
        if (bm == 0xa1u) {
            size_t out_len = 0u;
            int rc = gusbncm_handle_control(&gncm.cfg, bm, req, val, idx, len,
                NULL, 0u, data, GNCM_EP0_DATA_CAP, &out_len);
            if (rc != GUSBNCM_OK || out_len == 0u) {
                stall();
                return 1;
            }
            u.data_in = true;
            u.set_line = false;
            u.phase = DATA_PHASE;
            transfer(1u, DATA, (unsigned)(out_len < (size_t)len ? out_len : (size_t)len), T_DATA);
            return 1;
        }
        if (len == 0u) {
            int rc = gusbncm_handle_control(&gncm.cfg, bm, req, val, idx, 0u,
                NULL, 0u, NULL, 0u, NULL);
            if (rc != GUSBNCM_OK) {
                stall();
                return 1;
            }
            u.phase = WAIT2;
            return 1;
        }
        if (!gusbncm_is_out_data_req(bm, req, val, idx, len) || len > 64u) {
            stall();
            return 1;
        }
        gncm.ep0_out_pending = 1u;
        gncm.ep0_req = req;
        gncm.ep0_val = val;
        gncm.ep0_idx = idx;
        gncm.ep0_len = len;
        u.data_in = false;
        u.set_line = false;
        u.phase = DATA_PHASE;
        transfer(0u, DATA, 64u, T_DATA);
        return 1;
    }

    return 0;
}

static int gncm_ep0_out_complete(unsigned ep, unsigned n)
{
    if (!__atomic_load_n(&gncm.enabled, __ATOMIC_ACQUIRE) || !gncm.ep0_out_pending) {
        return 0;
    }
    gncm.ep0_out_pending = 0u;
    if (ep != 0u || n < (unsigned)gncm.ep0_len) {
        stall();
        return 1;
    }
    sync_dma(DATA, 64u);
    int rc = gusbncm_handle_control(&gncm.cfg, 0x21u, gncm.ep0_req, gncm.ep0_val,
        gncm.ep0_idx, gncm.ep0_len, (const uint8_t *)(u.dma + DATA), (size_t)n,
        NULL, 0u, NULL);
    if (rc != GUSBNCM_OK) {
        stall();
        return 1;
    }
    u.phase = WAIT3;
    return 1;
}

static int gncm_handle_ep_event(unsigned ep, unsigned type, unsigned status)
{
    if (!__atomic_load_n(&gncm.enabled, __ATOMIC_ACQUIRE)) {
        return 0;
    }
    int slot_i = gncm_ep_to_slot(ep);
    if (slot_i < 0) {
        return 0;
    }
    unsigned slot = (unsigned)slot_i;
    if (type != 1u || !gncm.busy[slot]) {
        return 1;
    }
    int n = gncm_complete(slot);
    if (n < 0 || (status & 1u)) {
        if (slot == GNCM_SLOT_OUT) {
            __atomic_fetch_add(&gncm.rx_errors, 1ULL, __ATOMIC_RELAXED);
            gncm_rx_arm();
        } else if (slot == GNCM_SLOT_IN) {
            __atomic_fetch_add(&gncm.tx_drops, 1ULL, __ATOMIC_RELAXED);
        } else if (slot == GNCM_SLOT_INT) {
            gncm.int_inflight_kind = 0u;
        }
        return 1;
    }

    if (slot == GNCM_SLOT_INT) {
        unsigned kind = gncm.int_inflight_kind;
        gncm.int_inflight_kind = 0u;
        __atomic_fetch_add(&gncm.notify_cnt, 1u, __ATOMIC_RELAXED);
        if (kind == GNCM_NOTIFY_SPEED) {
            __atomic_store_n(&gncm.speed_notified, 1u, __ATOMIC_RELEASE);
        } else if (kind == GNCM_NOTIFY_LINK_DOWN) {
            __atomic_store_n(&gncm.speed_notified, 0u, __ATOMIC_RELEASE);
        }
        return 1;
    }

    if (slot == GNCM_SLOT_OUT) {
        if (__atomic_load_n(&gncm.altsetting, __ATOMIC_ACQUIRE) != 1u) {
            return 1;
        }
        if (n > 0) {
            gncm_sync_pa(gncm.rx_pa, (unsigned)n);
            struct gusbncm_rx_frame frames[GUSBNCM_MAX_DATAGRAMS_PER_NTB];
            size_t count = 0u;
            int rc = gusbncm_rx_unpack(&gncm.cfg, &gncm.stats,
                (const uint8_t *)gncm.rx_dma, (size_t)n,
                frames, GUSBNCM_MAX_DATAGRAMS_PER_NTB, &count, NULL);
            if (rc != GUSBNCM_OK) {
                __atomic_fetch_add(&gncm.rx_errors, 1ULL, __ATOMIC_RELAXED);
            } else {
                __atomic_fetch_add(&gncm.rx_ntb_ok, 1ULL, __ATOMIC_RELAXED);
                unsigned pushed = 0u;
                for (size_t i = 0u; i < count; i++) {
                    if (gusbncm_ring_push(&gncm.rx_ring, frames[i].data,
                            (size_t)frames[i].length) == GUSBNCM_OK) {
                        pushed++;
                    } else {
                        __atomic_fetch_add(&gncm.rx_errors, 1ULL, __ATOMIC_RELAXED);
                    }
                }
                if (pushed != 0u) {
                    gncm_wake_net();
                }
            }
        }
        gncm_rx_arm();
    }
    /* GNCM_SLOT_IN and GNCM_SLOT_INT completions clear busy[] so gncm_poll()
     * immediately dispatches the next queued NTB16, ZLP, or notification. */
    return 1;
}

static unsigned gncm_poll(void)
{
    if (!__atomic_load_n(&gncm.enabled, __ATOMIC_ACQUIRE) ||
        !gncm.configured ||
        __atomic_load_n(&gncm.failed, __ATOMIC_ACQUIRE) ||
        u.failed) {
        return 0u;
    }
    unsigned advanced = 0u;

    /* Drain pending CDC-NCM Interrupt IN notifications on EP 9 (0x84).
     * Order matters for Windows UsbNcm.sys: CONNECTION_SPEED_CHANGE (0x2A)
     * MUST precede NETWORK_CONNECTION(1) (0x00) so NetAdapterSetLinkState()
     * reads the 480 Mbps bitrate instead of 0 bps. */
    if (!gncm.busy[GNCM_SLOT_INT] && gncm.notify_mask != 0u) {
        uint8_t *nbuf = (uint8_t *)(gncm.ctl_dma + GNCM_INT_BUF_OFF);
        uint64_t npa = gncm.ctl_pa + GNCM_INT_BUF_OFF;
        if (gncm.notify_mask & GNCM_NOTIFY_LINK_DOWN) {
            gncm.notify_mask &= ~GNCM_NOTIFY_LINK_DOWN;
            (void)gusbncm_build_notify_link(GUSBNCM_IF_NCM_COMM, 0u, nbuf);
            if (gncm_transfer(GNCM_SLOT_INT, npa, GUSBNCM_NOTIFY_LINK_LEN) == 0) {
                gncm.int_inflight_kind = GNCM_NOTIFY_LINK_DOWN;
                advanced = 1u;
            }
        } else if (gncm.notify_mask & GNCM_NOTIFY_SPEED) {
            gncm.notify_mask &= ~GNCM_NOTIFY_SPEED;
            uint32_t bps = (gncm.cfg.usb_mps == 512u)
                ? GUSBNCM_HS_BITRATE_BPS : GUSBNCM_FS_BITRATE_BPS;
            (void)gusbncm_build_notify_speed(GUSBNCM_IF_NCM_COMM, bps, bps, nbuf);
            if (gncm_transfer(GNCM_SLOT_INT, npa, GUSBNCM_NOTIFY_SPEED_LEN) == 0) {
                gncm.int_inflight_kind = GNCM_NOTIFY_SPEED;
                advanced = 1u;
            }
        } else if (gncm.notify_mask & GNCM_NOTIFY_LINK_UP) {
            gncm.notify_mask &= ~GNCM_NOTIFY_LINK_UP;
            (void)gusbncm_build_notify_link(GUSBNCM_IF_NCM_COMM, 1u, nbuf);
            if (gncm_transfer(GNCM_SLOT_INT, npa, GUSBNCM_NOTIFY_LINK_LEN) == 0) {
                gncm.int_inflight_kind = GNCM_NOTIFY_LINK_UP;
                advanced = 1u;
            }
        }
    }

    /* Pack queued TX Ethernet frames into one NTB16 on EP 7 (0x83), lock-free. */
    if (__atomic_load_n(&gncm.altsetting, __ATOMIC_ACQUIRE) == 1u &&
        !gncm.busy[GNCM_SLOT_IN]) {
        if (gncm.tx_zlp_pending) {
            gncm.tx_zlp_pending = 0u;
            if (gncm_transfer(GNCM_SLOT_IN, gncm.tx_pa, 0u) == 0) {
                advanced = 1u;
            }
        } else if (gusbncm_ring_count(&gncm.tx_ring) != 0u) {
            struct gusbncm_tx tx;
            if (gusbncm_tx_begin(&tx, &gncm.cfg, (uint8_t *)gncm.tx_dma,
                    GNCM_DMA_PAGE, gncm.tx_seq) == GUSBNCM_OK) {
                const uint8_t *frame = NULL;
                size_t flen = 0u;
                uint64_t batch_bytes = 0ULL;
                while (gusbncm_ring_peek(&gncm.tx_ring, &frame, &flen) == GUSBNCM_OK) {
                    int rc = gusbncm_tx_append(&tx, frame, flen);
                    if (rc == GUSBNCM_OK) {
                        gusbncm_ring_consume(&gncm.tx_ring);
                        batch_bytes += (uint64_t)flen;
                    } else if (rc == GUSBNCM_EFULL) {
                        if (tx.count == 0u) {
                            gusbncm_ring_consume(&gncm.tx_ring);
                            __atomic_fetch_add(&gncm.tx_drops, 1ULL, __ATOMIC_RELAXED);
                        } else {
                            break;
                        }
                    } else {
                        gusbncm_ring_consume(&gncm.tx_ring);
                        __atomic_fetch_add(&gncm.tx_drops, 1ULL, __ATOMIC_RELAXED);
                    }
                }
                if (tx.count != 0u) {
                    size_t total = 0u;
                    unsigned need_zlp = 0u;
                    if (gusbncm_tx_finish(&tx, &gncm.stats, &total, &need_zlp) == GUSBNCM_OK) {
                        gncm.tx_seq++;
                        gncm.tx_zlp_pending = need_zlp ? 1u : 0u;
                        if (gncm_transfer(GNCM_SLOT_IN, gncm.tx_pa, (unsigned)total) == 0) {
                            __atomic_fetch_add(&gncm.tx_pkts, (uint64_t)tx.count, __ATOMIC_RELAXED);
                            __atomic_fetch_add(&gncm.tx_bytes, batch_bytes, __ATOMIC_RELAXED);
                            __atomic_fetch_add(&gncm.tx_ntb_ok, 1ULL, __ATOMIC_RELAXED);
                            advanced = 1u;
                        } else {
                            __atomic_fetch_add(&gncm.tx_drops, (uint64_t)tx.count, __ATOMIC_RELAXED);
                        }
                    } else {
                        __atomic_fetch_add(&gncm.tx_drops, (uint64_t)tx.count, __ATOMIC_RELAXED);
                    }
                }
            }
        }
    }

    return advanced;
}

/* Producer-serialized raw Ethernet frame enqueue onto TX SPSC ring (used by
 * opt-in ARP/ICMP responder and usb.ncm.txtest; DWC3 consumer stays lock-free). */
static errno_t gncm_enqueue_tx_frame(const uint8_t *frame, size_t flen)
{
    if (!frame || flen < GUSBNCM_ETH_MIN_LEN || flen > GUSBNCM_RING_FRAME_CAP) {
        return EINVAL;
    }
    if (!__atomic_load_n(&gncm.link_up, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&gncm.stopping, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&gncm.failed, __ATOMIC_ACQUIRE)) {
        __atomic_fetch_add(&gncm.tx_drops, 1ULL, __ATOMIC_RELAXED);
        return ENETDOWN;
    }
    gncm_tx_prod_acquire();
    int rc = gusbncm_ring_push(&gncm.tx_ring, frame, flen);
    gncm_tx_prod_release();
    if (rc != GUSBNCM_OK) {
        __atomic_fetch_add(&gncm.tx_drops, 1ULL, __ATOMIC_RELAXED);
        return rc == GUSBNCM_EFULL ? ENOBUFS : EINVAL;
    }
    gncm_wake_usb();
    return 0;
}

/* ---- Darwin 22 BSD ifnet (en1) callbacks & dedicated worker thread ---- */

static void gncm_if_detached(ifnet_t ifp)
{
    __atomic_store_n(&gncm.ifp, NULL, __ATOMIC_RELEASE);
    ifnet_release(ifp);
}

static errno_t gncm_if_output(ifnet_t ifp, mbuf_t m)
{
    if (!m) {
        return EINVAL;
    }
    if (!ifp || ifnet_softc(ifp) != &gncm) {
        mbuf_freem(m);
        return ENXIO;
    }
    size_t flen = mbuf_pkthdr_len(m);
    size_t max_len = (size_t)__atomic_load_n(&gncm.cfg.max_datagram_size, __ATOMIC_RELAXED);
    if (max_len > GUSBNCM_RING_FRAME_CAP) {
        max_len = GUSBNCM_RING_FRAME_CAP;
    }
    if (flen < GUSBNCM_ETH_MIN_LEN || flen > max_len) {
        __atomic_fetch_add(&gncm.tx_drops, 1ULL, __ATOMIC_RELAXED);
        (void)ifnet_stat_increment_out(ifp, 0u, 0u, 1u);
        mbuf_freem(m);
        return EMSGSIZE;
    }
    if (!__atomic_load_n(&gncm.link_up, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&gncm.stopping, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&gncm.failed, __ATOMIC_ACQUIRE)) {
        __atomic_fetch_add(&gncm.tx_drops, 1ULL, __ATOMIC_RELAXED);
        (void)ifnet_stat_increment_out(ifp, 0u, 0u, 1u);
        mbuf_freem(m);
        return ENETDOWN;
    }

    /* Serialize multi-core BSD TX callers against each other while keeping the
     * DWC3 usb_thread consumer 100% lock-free via acquire/release atomics. */
    errno_t err = 0;
    gncm_tx_prod_acquire();
    uint32_t h = __atomic_load_n(&gncm.tx_ring.head, __ATOMIC_RELAXED);
    uint32_t t = __atomic_load_n(&gncm.tx_ring.tail, __ATOMIC_ACQUIRE);
    if ((h - t) >= GUSBNCM_RING_SLOTS) {
        __atomic_fetch_add(&gncm.tx_ring.drops, 1ULL, __ATOMIC_RELAXED);
        err = ENOBUFS;
    } else {
        struct gusbncm_ring_slot *slot = &gncm.tx_ring.slots[h & GUSBNCM_RING_MASK];
        if (mbuf_copydata(m, 0u, flen, slot->data) != 0) {
            err = EINVAL;
        } else {
            slot->length = (uint16_t)flen;
            slot->flags = 0u;
            slot->reserved = 0u;
            __atomic_store_n(&gncm.tx_ring.head, h + 1u, __ATOMIC_RELEASE);
        }
    }
    gncm_tx_prod_release();

    mbuf_freem(m);
    if (err != 0) {
        __atomic_fetch_add(&gncm.tx_drops, 1ULL, __ATOMIC_RELAXED);
        (void)ifnet_stat_increment_out(ifp, 0u, 0u, 1u);
        return err;
    }
    (void)ifnet_stat_increment_out(ifp, 1u, (uint32_t)flen, 0u);
    gncm_wake_usb();
    return 0;
}

static errno_t gncm_if_ioctl(ifnet_t ifp, unsigned long command, void *data)
{
    if (!ifp || ifnet_softc(ifp) != &gncm) {
        return ENXIO;
    }
    /* ether_ioctl is an EOPNOTSUPP stub in Darwin 22 XNU; implement the
     * address, flags, MTU, multicast, and media ioctls directly. */
    if (command == SIOCSIFADDR) {
        unsigned up = __atomic_load_n(&gncm.link_up, __ATOMIC_ACQUIRE);
        return ifnet_set_flags(ifp,
            (uint16_t)(IFF_UP | (up ? IFF_RUNNING : 0u)),
            (uint16_t)(IFF_UP | IFF_RUNNING));
    }
    if (command == SIOCSIFFLAGS) {
        unsigned want_up = (ifnet_flags(ifp) & IFF_UP) != 0u;
        unsigned link = __atomic_load_n(&gncm.link_up, __ATOMIC_ACQUIRE);
        return ifnet_set_flags(ifp, (uint16_t)((want_up && link) ? IFF_RUNNING : 0u),
            (uint16_t)IFF_RUNNING);
    }
    if (command == SIOCSIFMTU || command == SIOCGIFDEVMTU) {
        if (!data) {
            return EINVAL;
        }
        struct ifreq *request = (struct ifreq *)data;
        if (command == SIOCSIFMTU) {
            if (request->ifr_mtu < IF_MINMTU || request->ifr_mtu > (int)GUSBNCM_ETH_MTU) {
                return EINVAL;
            }
            return ifnet_set_mtu(ifp, (uint32_t)request->ifr_mtu);
        }
        request->ifr_devmtu.ifdm_current = (int)ifnet_mtu(ifp);
        request->ifr_devmtu.ifdm_min = IF_MINMTU;
        request->ifr_devmtu.ifdm_max = (int)GUSBNCM_ETH_MTU;
        return 0;
    }
    if (command == SIOCADDMULTI || command == SIOCDELMULTI) {
        return 0;
    }
    if (command == SIOCGIFMEDIA32 || command == SIOCGIFMEDIA64) {
        if (!data) {
            return EINVAL;
        }
        struct ifmediareq *ifm = (struct ifmediareq *)data;
        unsigned active = __atomic_load_n(&gncm.link_up, __ATOMIC_ACQUIRE);
        ifm->ifm_current = IFM_ETHER | IFM_AUTO;
        ifm->ifm_active = active ? (IFM_ETHER | IFM_1000_T | IFM_FDX) : (IFM_ETHER | IFM_NONE);
        ifm->ifm_mask = 0;
        ifm->ifm_status = IFM_AVALID | (active ? IFM_ACTIVE : 0);
        ifm->ifm_count = 0;
        return 0;
    }
    if (command == SIOCSIFMEDIA) {
        if (!data) {
            return EINVAL;
        }
        return ((struct ifreq *)data)->ifr_media == (IFM_ETHER | IFM_AUTO) ? 0 : EOPNOTSUPP;
    }
    return EOPNOTSUPP;
}

static int gncm_attach_ifnet(void)
{
    if (__atomic_load_n(&gncm.ifp, __ATOMIC_ACQUIRE) != NULL) {
        return 0;
    }
    static const uint8_t broadcast[6] = { 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu };
    for (unsigned unit = GNCM_IF_UNIT_FIRST; unit <= GNCM_IF_UNIT_LAST; unit++) {
        struct ifnet_init_eparams p;
        bzero(&p, sizeof(p));
        p.ver = IFNET_INIT_CURRENT_VERSION;
        p.len = (uint32_t)sizeof(p);
        p.flags = IFNET_INIT_LEGACY;
        p.name = "en";
        p.unit = unit;
        p.family = IFNET_FAMILY_ETHERNET;
        p.type = IFT_ETHER;
        p.subfamily = IFNET_SUBFAMILY_USB;
        p.output = gncm_if_output;
        p.demux = ether_demux;
        p.add_proto = ether_add_proto;
        p.del_proto = ether_del_proto;
        p.check_multi = ether_check_multi;
        p.framer_extended = ether_frameout_extended;
        p.ioctl = gncm_if_ioctl;
        p.detach = gncm_if_detached;
        p.softc = &gncm;
        p.broadcast_addr = broadcast;
        p.broadcast_len = 6u;

        ifnet_t ifp = NULL;
        errno_t err = ifnet_allocate_extended(&p, &ifp);
        if (err == EEXIST) {
            continue;
        }
        if (err != 0 || !ifp) {
            return -1;
        }

        struct sockaddr_dl sdl;
        bzero(&sdl, sizeof(sdl));
        sdl.sdl_len = (uint8_t)sizeof(sdl);
        sdl.sdl_family = AF_LINK;
        sdl.sdl_type = IFT_ETHER;
        sdl.sdl_alen = 6u;
        memcpy(sdl.sdl_data, gncm.dev_mac, 6u);

        err = ifnet_attach(ifp, &sdl);
        if (err != 0) {
            ifnet_release(ifp);
            if (err == EEXIST) {
                continue;
            }
            return -1;
        }

        (void)ifnet_set_lladdr(ifp, gncm.dev_mac, 6u);
        (void)ifnet_set_mtu(ifp, GUSBNCM_ETH_MTU);
        (void)ifnet_set_addrlen(ifp, 6u);
        (void)ifnet_set_hdrlen(ifp, GUSBNCM_ETH_HDR_LEN);
        (void)ifnet_set_baudrate(ifp, GUSBNCM_HS_BITRATE_BPS);
        unsigned up = __atomic_load_n(&gncm.link_up, __ATOMIC_ACQUIRE);
        (void)ifnet_set_flags(ifp,
            (uint16_t)(IFF_UP | IFF_BROADCAST | IFF_SIMPLEX | IFF_MULTICAST |
                       (up ? IFF_RUNNING : 0u)),
            0xffffu);

        gncm.if_unit = unit;
        (void)snprintf(gncm.ifname, sizeof(gncm.ifname), "en%u", unit);
        __atomic_store_n(&gncm.ifp, ifp, __ATOMIC_RELEASE);
        printf("GIULIA NCM: attached %s mac=%02x:%02x:%02x:%02x:%02x:%02x mtu=%u link=%u\n",
            gncm.ifname,
            gncm.dev_mac[0], gncm.dev_mac[1], gncm.dev_mac[2],
            gncm.dev_mac[3], gncm.dev_mac[4], gncm.dev_mac[5],
            GUSBNCM_ETH_MTU, up);
        return 0;
    }
    return -1;
}

static unsigned gncm_net_deliver_step(void)
{
    ifnet_t ifp = __atomic_load_n(&gncm.ifp, __ATOMIC_ACQUIRE);
    if (!ifp) {
        if (gncm_attach_ifnet() != 0) {
            return 0u;
        }
        ifp = __atomic_load_n(&gncm.ifp, __ATOMIC_ACQUIRE);
        if (!ifp) {
            return 0u;
        }
    }

    if (__atomic_exchange_n(&gncm.link_change_pending, 0u, __ATOMIC_ACQ_REL) != 0u) {
        unsigned up = __atomic_load_n(&gncm.link_up, __ATOMIC_ACQUIRE);
        unsigned want_running = up && ((ifnet_flags(ifp) & IFF_UP) != 0u);
        (void)ifnet_set_flags(ifp, (uint16_t)(want_running ? IFF_RUNNING : 0u),
            (uint16_t)IFF_RUNNING);
        (void)ifnet_set_baudrate(ifp,
            (gncm.cfg.usb_mps == 512u) ? GUSBNCM_HS_BITRATE_BPS : GUSBNCM_FS_BITRATE_BPS);
        struct net_event_data ev_data;
        bzero(&ev_data, sizeof(ev_data));
        ev_data.if_family = IFNET_FAMILY_ETHERNET;
        ev_data.if_unit = gncm.if_unit;
        strlcpy(ev_data.if_name, "en", sizeof(ev_data.if_name));
        struct kev_msg ev;
        bzero(&ev, sizeof(ev));
        ev.vendor_code = KEV_VENDOR_APPLE;
        ev.kev_class = KEV_NETWORK_CLASS;
        ev.kev_subclass = KEV_DL_SUBCLASS;
        ev.event_code = up ? KEV_DL_LINK_ON : KEV_DL_LINK_OFF;
        ev.dv[0].data_ptr = &ev_data;
        ev.dv[0].data_length = (uint32_t)sizeof(ev_data);
        (void)kev_post_msg(&ev);
    }

    unsigned delivered = 0u;
    for (unsigned budget = 0u; budget < GNCM_NET_RX_BUDGET; budget++) {
        const uint8_t *frame = NULL;
        size_t flen = 0u;
        if (gusbncm_ring_peek(&gncm.rx_ring, &frame, &flen) != GUSBNCM_OK) {
            break;
        }
        if (flen < GUSBNCM_ETH_MIN_LEN || flen > GUSBNCM_RING_FRAME_CAP) {
            gusbncm_ring_consume(&gncm.rx_ring);
            __atomic_fetch_add(&gncm.rx_errors, 1ULL, __ATOMIC_RELAXED);
            (void)ifnet_stat_increment_in(ifp, 0u, 0u, 1u);
            continue;
        }
        /* Optional opt-in in-kernel ARP + ICMPv4 Echo responder for bring-up
         * verification before userland configd/ifconfig assigns en1 an IP.
         * Disabled by default (responder_enabled == 0) so BSD owns all traffic. */
        if (__atomic_load_n(&gncm.responder_enabled, __ATOMIC_ACQUIRE) != 0u) {
            uint32_t lip = __atomic_load_n(&gncm.local_ipv4, __ATOMIC_RELAXED);
            size_t rlen = 0u;
            int handled_kind = 0;
            if (gusbncm_handle_arp_request(gncm.dev_mac, lip, frame, flen,
                    gncm.reply_buf, sizeof(gncm.reply_buf), &rlen)) {
                handled_kind = 1;
            } else if (gusbncm_handle_icmp_echo(gncm.dev_mac, lip, frame, flen,
                    gncm.reply_buf, sizeof(gncm.reply_buf), &rlen)) {
                handled_kind = 2;
            }
            if (handled_kind != 0) {
                gusbncm_ring_consume(&gncm.rx_ring);
                (void)ifnet_stat_increment_in(ifp, 1u, (uint32_t)flen, 0u);
                __atomic_fetch_add(&gncm.rx_pkts, 1ULL, __ATOMIC_RELAXED);
                __atomic_fetch_add(&gncm.rx_bytes, (uint64_t)flen, __ATOMIC_RELAXED);
                if (gncm_enqueue_tx_frame(gncm.reply_buf, rlen) == 0) {
                    if (handled_kind == 1) {
                        __atomic_fetch_add(&gncm.arp_replies, 1ULL, __ATOMIC_RELAXED);
                    } else {
                        __atomic_fetch_add(&gncm.icmp_replies, 1ULL, __ATOMIC_RELAXED);
                    }
                    (void)ifnet_stat_increment_out(ifp, 1u, (uint32_t)rlen, 0u);
                } else {
                    (void)ifnet_stat_increment_out(ifp, 0u, 0u, 1u);
                }
                delivered++;
                continue;
            }
        }
        mbuf_t m = NULL;
        unsigned chunks = 1u;
        if (mbuf_allocpacket(MBUF_DONTWAIT, flen, &chunks, &m) != 0 || !m) {
            gusbncm_ring_consume(&gncm.rx_ring);
            __atomic_fetch_add(&gncm.rx_errors, 1ULL, __ATOMIC_RELAXED);
            (void)ifnet_stat_increment_in(ifp, 0u, 0u, 1u);
            continue;
        }
        if (mbuf_copyback(m, 0u, flen, frame, MBUF_DONTWAIT) != 0) {
            mbuf_freem(m);
            gusbncm_ring_consume(&gncm.rx_ring);
            __atomic_fetch_add(&gncm.rx_errors, 1ULL, __ATOMIC_RELAXED);
            (void)ifnet_stat_increment_in(ifp, 0u, 0u, 1u);
            continue;
        }
        unsigned is_bcast = (frame[0] == 0xffu && frame[1] == 0xffu && frame[2] == 0xffu &&
                             frame[3] == 0xffu && frame[4] == 0xffu && frame[5] == 0xffu);
        unsigned is_mcast = (!is_bcast) && ((frame[0] & 0x01u) != 0u);
        gusbncm_ring_consume(&gncm.rx_ring);

        (void)mbuf_pkthdr_setrcvif(m, ifp);
        mbuf_pkthdr_setheader(m, mbuf_data(m));
        if (is_bcast) {
            (void)mbuf_setflags_mask(m, MBUF_BCAST, MBUF_BCAST);
        } else if (is_mcast) {
            (void)mbuf_setflags_mask(m, MBUF_MCAST, MBUF_MCAST);
        }
        mbuf_adj(m, (int)GUSBNCM_ETH_HDR_LEN);
        (void)ifnet_stat_increment_in(ifp, 1u, (uint32_t)flen, 0u);
        __atomic_fetch_add(&gncm.rx_pkts, 1ULL, __ATOMIC_RELAXED);
        __atomic_fetch_add(&gncm.rx_bytes, (uint64_t)flen, __ATOMIC_RELAXED);
        /* Deliver with zero locks held so re-entrant output/ioctl cannot deadlock. */
        (void)ifnet_input(ifp, m, NULL);
        delivered++;
    }
    return delivered;
}

#ifndef GIULIA_USBNCM_HOST_TEST
static void gncm_net_thread(void *arg __unused, wait_result_t result __unused)
{
    while (!__atomic_load_n(&gncm.stopping, __ATOMIC_ACQUIRE)) {
        (void)gncm_net_deliver_step();
        if (gusbncm_ring_count(&gncm.rx_ring) != 0u ||
            __atomic_load_n(&gncm.link_change_pending, __ATOMIC_ACQUIRE) != 0u) {
            continue;
        }
        uint32_t wait_ms = (__atomic_load_n(&gncm.ifp, __ATOMIC_ACQUIRE) != NULL) ? 10u : 100u;
        uint64_t deadline = 0;
        clock_interval_to_deadline(wait_ms, NSEC_PER_MSEC, &deadline);
        (void)assert_wait_deadline((event_t)&gncm.net_wake, THREAD_UNINT, deadline);
        if (__atomic_load_n(&gncm.stopping, __ATOMIC_ACQUIRE) ||
            gusbncm_ring_count(&gncm.rx_ring) != 0u ||
            __atomic_load_n(&gncm.link_change_pending, __ATOMIC_ACQUIRE) != 0u) {
            (void)thread_wakeup((event_t)&gncm.net_wake);
        }
        thread_block(THREAD_CONTINUE_NULL);
    }
    ifnet_t ifp = __atomic_load_n(&gncm.ifp, __ATOMIC_ACQUIRE);
    if (ifp != NULL) {
        (void)ifnet_set_flags(ifp, 0u, (uint16_t)IFF_RUNNING);
        (void)ifnet_detach(ifp);
    }
    thread_terminate(current_thread());
}

static void gncm_start_net_thread(void)
{
    if (!__atomic_load_n(&gncm.enabled, __ATOMIC_ACQUIRE) || gncm.net_started) {
        return;
    }
    thread_t thread = THREAD_NULL;
    if (kernel_thread_start(gncm_net_thread, NULL, &thread) != KERN_SUCCESS) {
        gncm_fail("net worker thread creation");
        return;
    }
    thread_deallocate(thread);
    gncm.net_started = 1u;
}
#endif

static void gncm_shutdown(void)
{
    if (!__atomic_load_n(&gncm.enabled, __ATOMIC_ACQUIRE)) {
        return;
    }
    gncm_stop_all();
    __atomic_store_n(&gncm.stopping, 1u, __ATOMIC_RELEASE);
    gncm_wake_net();
}

void giulia_usb_ncm_status(void)
{
    const char *ifn = gncm.ifname[0] ? gncm.ifname : "none";
    unsigned enabled = __atomic_load_n(&gncm.enabled, __ATOMIC_ACQUIRE);
    unsigned alt = __atomic_load_n(&gncm.altsetting, __ATOMIC_ACQUIRE);
    unsigned link = __atomic_load_n(&gncm.link_up, __ATOMIC_ACQUIRE);
    unsigned failed = __atomic_load_n(&gncm.failed, __ATOMIC_ACQUIRE);
    unsigned speed_ack = __atomic_load_n(&gncm.speed_notified, __ATOMIC_ACQUIRE);
    unsigned ncnt = __atomic_load_n(&gncm.notify_cnt, __ATOMIC_RELAXED);
    unsigned resp = __atomic_load_n(&gncm.responder_enabled, __ATOMIC_ACQUIRE);
    uint32_t lip = __atomic_load_n(&gncm.local_ipv4, __ATOMIC_RELAXED);
    uint64_t tx_pkts = __atomic_load_n(&gncm.tx_pkts, __ATOMIC_RELAXED);
    uint64_t rx_pkts = __atomic_load_n(&gncm.rx_pkts, __ATOMIC_RELAXED);
    uint64_t tx_bytes = __atomic_load_n(&gncm.tx_bytes, __ATOMIC_RELAXED);
    uint64_t rx_bytes = __atomic_load_n(&gncm.rx_bytes, __ATOMIC_RELAXED);
    uint64_t tx_ntb = __atomic_load_n(&gncm.tx_ntb_ok, __ATOMIC_RELAXED);
    uint64_t rx_ntb = __atomic_load_n(&gncm.rx_ntb_ok, __ATOMIC_RELAXED);
    uint64_t tx_drops = __atomic_load_n(&gncm.tx_drops, __ATOMIC_RELAXED);
    uint64_t rx_errors = __atomic_load_n(&gncm.rx_errors, __ATOMIC_RELAXED);
    uint64_t arp_rep = __atomic_load_n(&gncm.arp_replies, __ATOMIC_RELAXED);
    uint64_t icmp_rep = __atomic_load_n(&gncm.icmp_replies, __ATOMIC_RELAXED);
    printf("GIULIA NCM: enabled=%u altsetting=%u link_up=%u ifname=%s failed=%u mps=%u crc=%u "
           "tx_pkts=%llu rx_pkts=%llu tx_ntb=%llu rx_ntb=%llu tx_drops=%llu rx_errors=%llu "
           "tx_bytes=%llu rx_bytes=%llu speed_notified=%u notify_cnt=%u "
           "ipv4=%u.%u.%u.%u responder=%u arp_replies=%llu icmp_replies=%llu\n",
           enabled, alt, link, ifn, failed, (unsigned)gncm.cfg.usb_mps, (unsigned)gncm.cfg.crc_mode,
           (unsigned long long)tx_pkts, (unsigned long long)rx_pkts,
           (unsigned long long)tx_ntb, (unsigned long long)rx_ntb,
           (unsigned long long)tx_drops, (unsigned long long)rx_errors,
           (unsigned long long)tx_bytes, (unsigned long long)rx_bytes,
           speed_ack, ncnt,
           (unsigned)((lip >> 24) & 0xffu), (unsigned)((lip >> 16) & 0xffu),
           (unsigned)((lip >> 8) & 0xffu), (unsigned)(lip & 0xffu),
           resp, (unsigned long long)arp_rep, (unsigned long long)icmp_rep);
}

static int gncm_parse_burst_count(const char *arg, unsigned *count_out)
{
    if (!arg || !count_out || *arg == '\0') {
        return 0;
    }
    unsigned val = 0u;
    const char *p = arg;
    while (*p >= '0' && *p <= '9') {
        val = val * 10u + (unsigned)(*p - '0');
        if (val > 32u) {
            return 0;
        }
        p++;
    }
    if (*p != '\0' || val == 0u) {
        return 0;
    }
    *count_out = val;
    return 1;
}

int giulia_usb_ncm_command(const char *cmd)
{
    if (!cmd || strncmp(cmd, "usb.ncm.", 8u) != 0) {
        return 0;
    }
    const char *sub = cmd + 8u;
    if (strcmp(sub, "status") == 0) {
        giulia_usb_ncm_status();
        return 1;
    }
    if (strcmp(sub, "txtest") == 0 || strncmp(sub, "txtest ", 7u) == 0 ||
        strcmp(sub, "ping") == 0   || strncmp(sub, "ping ", 5u) == 0 ||
        strcmp(sub, "probe") == 0  || strncmp(sub, "probe ", 6u) == 0) {
        if (!gncm_debug_enabled()) {
            printf("GIULIA NCM TXTEST: disabled; requires giulia_debug=1 giulia_usb_ncm=1\n");
            return 1;
        }
        if (!__atomic_load_n(&gncm.enabled, __ATOMIC_ACQUIRE)) {
            printf("GIULIA NCM TXTEST: disabled; boot giulia_usb_ncm=1\n");
            return 1;
        }
        if (!__atomic_load_n(&gncm.link_up, __ATOMIC_ACQUIRE)) {
            printf("GIULIA NCM TXTEST: link_down; awaiting host SET_INTERFACE alt=1\n");
            return 1;
        }
        unsigned burst = 4u;
        const char *sp = strchr(sub, ' ');
        if (sp != NULL) {
            if (!gncm_parse_burst_count(sp + 1, &burst)) {
                printf("GIULIA NCM TXTEST: rejected=invalid-count range=1..32\n");
                return 1;
            }
        }
        uint32_t lip = __atomic_load_n(&gncm.local_ipv4, __ATOMIC_RELAXED);
        uint8_t arp[GUSBNCM_ETH_MIN_WIRE_LEN];
        size_t alen = 0u;
        if (gusbncm_build_gratuitous_arp(gncm.dev_mac, lip, arp, sizeof(arp), &alen) != GUSBNCM_OK) {
            printf("GIULIA NCM TXTEST: failed=arp-build\n");
            return 1;
        }
        unsigned queued = 0u, dropped = 0u;
        for (unsigned i = 0u; i < burst; i++) {
            if (gncm_enqueue_tx_frame(arp, alen) == 0) {
                queued++;
            } else {
                dropped++;
            }
        }
        printf("GIULIA NCM TXTEST: queued=%u dropped=%u ipv4=%u.%u.%u.%u tx_ring=%u link_up=%u\n",
               queued, dropped,
               (unsigned)((lip >> 24) & 0xffu), (unsigned)((lip >> 16) & 0xffu),
               (unsigned)((lip >> 8) & 0xffu), (unsigned)(lip & 0xffu),
               (unsigned)gusbncm_ring_count(&gncm.tx_ring),
               __atomic_load_n(&gncm.link_up, __ATOMIC_ACQUIRE));
        return 1;
    }
    if (strcmp(sub, "ipv4") == 0 || strncmp(sub, "ipv4 ", 5u) == 0) {
        if (strcmp(sub, "ipv4") == 0) {
            uint32_t lip = __atomic_load_n(&gncm.local_ipv4, __ATOMIC_RELAXED);
            printf("GIULIA NCM IPV4: enabled=%u responder=%u ipv4=%u.%u.%u.%u arp_replies=%llu icmp_replies=%llu\n",
                   __atomic_load_n(&gncm.enabled, __ATOMIC_ACQUIRE),
                   __atomic_load_n(&gncm.responder_enabled, __ATOMIC_ACQUIRE),
                   (unsigned)((lip >> 24) & 0xffu), (unsigned)((lip >> 16) & 0xffu),
                   (unsigned)((lip >> 8) & 0xffu), (unsigned)(lip & 0xffu),
                   (unsigned long long)__atomic_load_n(&gncm.arp_replies, __ATOMIC_RELAXED),
                   (unsigned long long)__atomic_load_n(&gncm.icmp_replies, __ATOMIC_RELAXED));
            return 1;
        }
        if (!gncm_debug_enabled() || !__atomic_load_n(&gncm.enabled, __ATOMIC_ACQUIRE)) {
            printf("GIULIA NCM IPV4: disabled; requires giulia_debug=1 giulia_usb_ncm=1\n");
            return 1;
        }
        const char *arg = sub + 5u;
        if (strcmp(arg, "off") == 0 || strcmp(arg, "0") == 0) {
            __atomic_store_n(&gncm.responder_enabled, 0u, __ATOMIC_RELEASE);
            printf("GIULIA NCM IPV4: responder=0 (BSD ifnet owns ARP/ICMP)\n");
            return 1;
        }
        uint32_t new_ip = __atomic_load_n(&gncm.local_ipv4, __ATOMIC_RELAXED);
        if (strcmp(arg, "on") != 0 && strcmp(arg, "1") != 0) {
            if (gusbncm_parse_ipv4(arg, &new_ip) != GUSBNCM_OK) {
                printf("GIULIA NCM IPV4: rejected=invalid-ipv4 usage=usb.ncm.ipv4 [on|off|A.B.C.D]\n");
                return 1;
            }
            __atomic_store_n(&gncm.local_ipv4, new_ip, __ATOMIC_RELEASE);
        }
        __atomic_store_n(&gncm.responder_enabled, 1u, __ATOMIC_RELEASE);
        unsigned announced = 0u;
        if (__atomic_load_n(&gncm.link_up, __ATOMIC_ACQUIRE) != 0u) {
            uint8_t arp[GUSBNCM_ETH_MIN_WIRE_LEN];
            size_t alen = 0u;
            if (gusbncm_build_gratuitous_arp(gncm.dev_mac, new_ip, arp, sizeof(arp), &alen) == GUSBNCM_OK &&
                gncm_enqueue_tx_frame(arp, alen) == 0) {
                announced = 1u;
            }
        }
        printf("GIULIA NCM IPV4: responder=1 ipv4=%u.%u.%u.%u announced=%u\n",
               (unsigned)((new_ip >> 24) & 0xffu), (unsigned)((new_ip >> 16) & 0xffu),
               (unsigned)((new_ip >> 8) & 0xffu), (unsigned)(new_ip & 0xffu),
               announced);
        return 1;
    }
    if (strcmp(sub, "renotify") == 0) {
        if (!gncm_debug_enabled() || !__atomic_load_n(&gncm.enabled, __ATOMIC_ACQUIRE)) {
            printf("GIULIA NCM RENOTIFY: disabled; requires giulia_debug=1 giulia_usb_ncm=1\n");
            return 1;
        }
        if (!__atomic_load_n(&gncm.link_up, __ATOMIC_ACQUIRE)) {
            printf("GIULIA NCM RENOTIFY: link_down\n");
            return 1;
        }
        __atomic_store_n(&gncm.speed_notified, 0u, __ATOMIC_RELEASE);
        gncm.notify_mask |= (GNCM_NOTIFY_SPEED | GNCM_NOTIFY_LINK_UP);
        gncm_wake_usb();
        printf("GIULIA NCM RENOTIFY: queued speed=%uMbps link=1\n",
               gncm.cfg.usb_mps == 512u ? 480u : 12u);
        return 1;
    }
    printf("GIULIA NCM: rejected=invalid-command commands=usb.ncm.status,usb.ncm.txtest,usb.ncm.ping,usb.ncm.probe,usb.ncm.ipv4,usb.ncm.renotify\n");
    return 1;
}
