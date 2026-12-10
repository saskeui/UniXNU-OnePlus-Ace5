/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Pure C11/C++14 USB CDC-NCM 1.0 (Network Control Model) Framing Engine and
 * Composite IAD Descriptor Generator (Dual-CDC ACM Console + CDC-NCM en1).
 *
 * Implements USB-IF Communications Class Subclass Specification for Network
 * Control Model (NCM) Devices, Revision 1.0:
 *   - NTH16 ("NCMH") + NDP16 ("NCM0" no-CRC & "NCM1" IEEE 802.3 CRC32)
 *   - Multi-frame TX coalescing with NCM 1.0 sec. 3.3.4 divisor/remainder alignment
 *     and USB 2.0 HS/FS short-packet/ZLP discipline for SM8650 DWC3 (0x0a600000)
 *   - Zero-copy RX NTB16 unpacker with chained-NDP cycle/overlap/bounds rejection
 *   - Mandatory EP0 class-specific control requests (GET_NTB_PARAMETERS et al.)
 *     and Interrupt IN NETWORK_CONNECTION / CONNECTION_SPEED_CHANGE builders
 *   - Composite IAD (EF/02/01) descriptor generator exposing:
 *       Function 0 (IF 0..1): existing CDC-ACM debug console (EP 0x82, 0x01, 0x81)
 *       Function 1 (IF 2..3): native CDC-NCM 1.0 Ethernet    (EP 0x84, 0x02, 0x83)
 *     compatible with Windows 10/11 UsbNcm.sys, macOS AppleUSBECM/NCM, Linux cdc_ncm.
 *
 * Zero XNU dependencies, zero heap allocations, zero floating point (-mgeneral-regs-only).
 */
#ifndef GIULIA_USB_NCM_H
#define GIULIA_USB_NCM_H
#include <stdint.h>
#include <stddef.h>

/* USB CDC-NCM 1.0 signatures (little-endian wire representation) */
#define GUSBNCM_NTH16_SIG               0x484d434eu /* "NCMH" */
#define GUSBNCM_NDP16_NOCRC_SIG         0x304d434eu /* "NCM0" */
#define GUSBNCM_NDP16_CRC_SIG           0x314d434eu /* "NCM1" */

/* NTB16 header & bounds constants (NCM 1.0 Tables 3-1, 3-3, 6-3) */
#define GUSBNCM_NTH16_LEN               12u
#define GUSBNCM_NDP16_HDR_LEN           8u
#define GUSBNCM_NDP16_ENTRY_LEN         4u
#define GUSBNCM_NDP16_MIN_LEN           16u
#define GUSBNCM_NTB_MIN_SIZE            2048u
#define GUSBNCM_NTB_DEFAULT_SIZE        16384u
#define GUSBNCM_NTB_MAX_SIZE            65535u
#define GUSBNCM_NTB_PARAMS_LEN          28u
#define GUSBNCM_CRC32_LEN               4u

/* Ethernet II frame bounds */
#define GUSBNCM_ETH_HDR_LEN             14u
#define GUSBNCM_ETH_MIN_LEN             14u
#define GUSBNCM_ETH_MTU                 1500u
#define GUSBNCM_ETH_MAX_LEN             1514u
#define GUSBNCM_ETH_VLAN_MAX_LEN        1518u
#define GUSBNCM_DATAGRAM_MAX_CAP        2048u
#define GUSBNCM_MAX_DATAGRAMS_PER_NTB   32u
#define GUSBNCM_MAX_NDP_CHAIN           8u

/* USB CDC-NCM 1.0 class-specific control requests (NCM 1.0 Table 6-2) */
#define GUSBNCM_REQ_SET_ETH_PKT_FILTER  0x43u
#define GUSBNCM_REQ_GET_NTB_PARAMETERS  0x80u
#define GUSBNCM_REQ_GET_NET_ADDRESS     0x81u
#define GUSBNCM_REQ_SET_NET_ADDRESS     0x82u
#define GUSBNCM_REQ_GET_NTB_FORMAT      0x83u
#define GUSBNCM_REQ_SET_NTB_FORMAT      0x84u
#define GUSBNCM_REQ_GET_NTB_INPUT_SIZE  0x85u
#define GUSBNCM_REQ_SET_NTB_INPUT_SIZE  0x86u
#define GUSBNCM_REQ_GET_MAX_DGRAM_SIZE  0x87u
#define GUSBNCM_REQ_SET_MAX_DGRAM_SIZE  0x88u
#define GUSBNCM_REQ_GET_CRC_MODE        0x89u
#define GUSBNCM_REQ_SET_CRC_MODE        0x8au

/* USB CDC Interrupt IN notification codes */
#define GUSBNCM_NOTIFY_NET_CONN         0x00u
#define GUSBNCM_NOTIFY_SPEED_CHANGE     0x2au
#define GUSBNCM_NOTIFY_LINK_LEN         8u
#define GUSBNCM_NOTIFY_SPEED_LEN        16u
#define GUSBNCM_HS_BITRATE_BPS          480000000u
#define GUSBNCM_FS_BITRATE_BPS          12000000u

/* Composite Dual-CDC ACM + CDC-NCM descriptor layout & DWC3 endpoints */
#define GUSBNCM_DEV_DESC_LEN            18u
#define GUSBNCM_QUALIFIER_DESC_LEN      10u
#define GUSBNCM_COMPOSITE_CFG_LEN       160u
#define GUSBNCM_MAC_STR_DESC_LEN        26u
#define GUSBNCM_DEFAULT_VID             0x1209u
#define GUSBNCM_DEFAULT_PID             0x0002u
#define GUSBNCM_IF_ACM_COMM             0u
#define GUSBNCM_IF_ACM_DATA             1u
#define GUSBNCM_IF_NCM_COMM             2u
#define GUSBNCM_IF_NCM_DATA             3u
#define GUSBNCM_EP_ACM_OUT              0x01u
#define GUSBNCM_EP_ACM_IN               0x81u
#define GUSBNCM_EP_ACM_INT              0x82u
#define GUSBNCM_EP_NCM_OUT              0x02u
#define GUSBNCM_EP_NCM_IN               0x83u
#define GUSBNCM_EP_NCM_INT              0x84u
#define GUSBNCM_CAP_PKT_FILTER          0x01u
#define GUSBNCM_CAP_NET_ADDRESS         0x02u
#define GUSBNCM_CAP_MAX_DGRAM_SIZE      0x08u
#define GUSBNCM_CAP_CRC_MODE            0x10u
#define GUSBNCM_CAP_8B_INPUT_SIZE       0x20u
#define GUSBNCM_CAP_ALL_SUPPORTED       (GUSBNCM_CAP_PKT_FILTER | \
                                         GUSBNCM_CAP_NET_ADDRESS | \
                                         GUSBNCM_CAP_MAX_DGRAM_SIZE | \
                                         GUSBNCM_CAP_CRC_MODE | \
                                         GUSBNCM_CAP_8B_INPUT_SIZE)

/* Deterministic locally-administered unicast MAC pair ("GIUL" + 01/02):
 *   Device en1 (Ace 5 XNU BSD ifnet): 02:47:49:55:4c:01
 *   Host USB NCM adapter (iMACAddress / GET_NET_ADDRESS): 02:47:49:55:4c:02
 */
#define GUSBNCM_DEFAULT_DEV_MAC_INIT    { 0x02u, 0x47u, 0x49u, 0x55u, 0x4cu, 0x01u }
#define GUSBNCM_DEFAULT_HOST_MAC_INIT   { 0x02u, 0x47u, 0x49u, 0x55u, 0x4cu, 0x02u }
#define GUSBNCM_DEFAULT_IPV4            0x0a4d0002u /* 10.77.0.2 (host byte order) */
#define GUSBNCM_ETH_MIN_WIRE_LEN        60u         /* IEEE 802.3 min frame without FCS */
#define GUSBNCM_ETHERTYPE_IPV4          0x0800u
#define GUSBNCM_ETHERTYPE_ARP           0x0806u

/* Lock-free SPSC Ethernet frame ring bounds (zero heap, cache-safe) */
#define GUSBNCM_RING_SLOTS              64u
#define GUSBNCM_RING_MASK               (GUSBNCM_RING_SLOTS - 1u)
#define GUSBNCM_RING_FRAME_CAP          1520u

enum gusbncm_error {
    GUSBNCM_OK        = 0,
    GUSBNCM_EINVAL    = -1,
    GUSBNCM_EFULL     = -2,
    GUSBNCM_EFORMAT   = -3,
    GUSBNCM_EBOUNDS   = -4,
    GUSBNCM_EOVERLAP  = -5,
    GUSBNCM_ECYCLE    = -6,
    GUSBNCM_ECRC      = -7,
    GUSBNCM_EUNSUP    = -8,
    GUSBNCM_EEMPTY    = -9
};

struct gusbncm_config {
    uint32_t ntb_in_max_size;
    uint32_t ntb_out_max_size;
    uint16_t ndp_in_divisor;
    uint16_t ndp_in_remainder;
    uint16_t ndp_in_alignment;
    uint16_t ndp_out_divisor;
    uint16_t ndp_out_remainder;
    uint16_t ndp_out_alignment;
    uint16_t ntb_in_max_datagrams;
    uint16_t ntb_out_max_datagrams;
    uint16_t max_datagram_size;
    uint16_t usb_mps;
    uint16_t packet_filter;
    uint8_t crc_mode;         /* 0=NCM0 (no CRC), 1=NCM1 (IEEE 802.3 CRC32) */
    uint8_t pad_short_packet; /* 1=append 1 zero pad byte if total<max && total%mps==0 */
    uint8_t net_address[6];   /* Host-side MAC reported via iMACAddress / GET_NET_ADDRESS */
};

struct gusbncm_stats {
    uint64_t tx_ntbs;
    uint64_t tx_frames;
    uint64_t tx_bytes;
    uint64_t rx_ntbs;
    uint64_t rx_frames;
    uint64_t rx_bytes;
    uint64_t rx_drops;
    uint64_t rx_crc_errors;
    uint64_t rx_seq_gaps;
    uint16_t last_rx_seq;
    uint8_t rx_seq_init;
};

struct gusbncm_tx_entry {
    uint16_t offset;
    uint16_t length;
};

struct gusbncm_tx {
    struct gusbncm_config cfg;
    uint8_t *buf;
    size_t cap;
    size_t limit;
    size_t cursor;
    uint16_t sequence;
    uint16_t count;
    uint8_t active;
    struct gusbncm_tx_entry entries[GUSBNCM_MAX_DATAGRAMS_PER_NTB];
};

struct gusbncm_rx_frame {
    const uint8_t *data;
    uint16_t length;
    uint16_t offset;
};

static inline uint16_t gusbncm_get_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t gusbncm_get_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void gusbncm_put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static inline void gusbncm_put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static inline void gusbncm_zero(void *ptr, size_t n)
{
    uint8_t *p = (uint8_t *)ptr;
    for (size_t i = 0u; i < n; i++) {
        p[i] = 0u;
    }
}

static inline void gusbncm_copy(uint8_t *dst, const uint8_t *src, size_t n)
{
    for (size_t i = 0u; i < n; i++) {
        dst[i] = src[i];
    }
}

/* IEEE 802.3 CRC-32 (polynomial 0xedb88320, LSB-first). Pure integer, no table. */
static inline uint32_t gusbncm_crc32(const uint8_t *data, size_t len)
{
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0u; i < len; i++) {
        crc ^= (uint32_t)data[i];
        for (unsigned bit = 0u; bit < 8u; bit++) {
            uint32_t mask = 0u - (crc & 1u);
            crc = (crc >> 1) ^ (0xedb88320u & mask);
        }
    }
    return ~crc;
}

static inline int gusbncm_is_pow2(unsigned v)
{
    return v != 0u && (v & (v - 1u)) == 0u;
}

static inline size_t gusbncm_align_up(size_t offset, uint16_t align)
{
    if (align <= 1u) {
        return offset;
    }
    size_t mask = (size_t)align - 1u;
    if (offset > (~(size_t)0) - mask) {
        return ~(size_t)0;
    }
    return (offset + mask) & ~mask;
}

/* USB CDC-NCM 1.0 sec. 3.3.4: smallest aligned >= offset with
 * (aligned % divisor) == remainder (divisor power-of-2, remainder < divisor).
 */
static inline size_t gusbncm_align_datagram(size_t offset, uint16_t divisor, uint16_t remainder)
{
    if (divisor <= 1u) {
        return offset;
    }
    size_t rem = offset & ((size_t)divisor - 1u);
    size_t delta = (size_t)remainder >= rem
        ? (size_t)remainder - rem
        : (size_t)divisor - rem + (size_t)remainder;
    if (offset > (~(size_t)0) - delta) {
        return ~(size_t)0;
    }
    return offset + delta;
}

static inline void gusbncm_config_default(struct gusbncm_config *cfg)
{
    if (!cfg) {
        return;
    }
    gusbncm_zero(cfg, sizeof(*cfg));
    cfg->ntb_in_max_size = GUSBNCM_NTB_DEFAULT_SIZE;
    cfg->ntb_out_max_size = GUSBNCM_NTB_DEFAULT_SIZE;
    cfg->ndp_in_divisor = 4u;
    cfg->ndp_in_remainder = 0u;
    cfg->ndp_in_alignment = 4u;
    cfg->ndp_out_divisor = 4u;
    cfg->ndp_out_remainder = 0u;
    cfg->ndp_out_alignment = 4u;
    cfg->ntb_in_max_datagrams = 16u;
    cfg->ntb_out_max_datagrams = 16u;
    cfg->max_datagram_size = GUSBNCM_ETH_MAX_LEN;
    cfg->usb_mps = 512u;
    cfg->packet_filter = 0x000cu; /* DIRECTED | BROADCAST */
    cfg->crc_mode = 0u;
    cfg->pad_short_packet = 0u;
    cfg->net_address[0] = 0x02u;
    cfg->net_address[1] = 0x47u;
    cfg->net_address[2] = 0x49u;
    cfg->net_address[3] = 0x55u;
    cfg->net_address[4] = 0x4cu;
    cfg->net_address[5] = 0x02u;
}

static inline int gusbncm_config_valid(const struct gusbncm_config *cfg)
{
    if (!cfg) {
        return 0;
    }
    if (cfg->ntb_in_max_size < GUSBNCM_NTB_MIN_SIZE ||
        cfg->ntb_in_max_size > GUSBNCM_NTB_MAX_SIZE ||
        cfg->ntb_out_max_size < GUSBNCM_NTB_MIN_SIZE ||
        cfg->ntb_out_max_size > GUSBNCM_NTB_MAX_SIZE) {
        return 0;
    }
    if (!gusbncm_is_pow2(cfg->ndp_in_divisor) || cfg->ndp_in_divisor > 32768u ||
        cfg->ndp_in_remainder >= cfg->ndp_in_divisor ||
        !gusbncm_is_pow2(cfg->ndp_in_alignment) || cfg->ndp_in_alignment < 4u ||
        cfg->ndp_in_alignment > 32768u) {
        return 0;
    }
    if (!gusbncm_is_pow2(cfg->ndp_out_divisor) || cfg->ndp_out_divisor > 32768u ||
        cfg->ndp_out_remainder >= cfg->ndp_out_divisor ||
        !gusbncm_is_pow2(cfg->ndp_out_alignment) || cfg->ndp_out_alignment < 4u ||
        cfg->ndp_out_alignment > 32768u) {
        return 0;
    }
    if (cfg->max_datagram_size < GUSBNCM_ETH_MAX_LEN ||
        cfg->max_datagram_size > GUSBNCM_DATAGRAM_MAX_CAP) {
        return 0;
    }
    if (cfg->usb_mps != 64u && cfg->usb_mps != 512u) {
        return 0;
    }
    if (cfg->crc_mode > 1u || cfg->pad_short_packet > 1u) {
        return 0;
    }
    return 1;
}

/* Build 28-byte GET_NTB_PARAMETERS response (NCM 1.0 Table 6-3). */
static inline int gusbncm_build_ntb_parameters(const struct gusbncm_config *cfg, uint8_t out[28])
{
    if (!out || !gusbncm_config_valid(cfg)) {
        return GUSBNCM_EINVAL;
    }
    gusbncm_put_le16(out + 0,  GUSBNCM_NTB_PARAMS_LEN);   /* wLength */
    gusbncm_put_le16(out + 2,  0x0001u);                  /* bmNtbFormatsSupported: NTB16 */
    gusbncm_put_le32(out + 4,  cfg->ntb_in_max_size);     /* dwNtbInMaxSize */
    gusbncm_put_le16(out + 8,  cfg->ndp_in_divisor);      /* wNdpInDivisor */
    gusbncm_put_le16(out + 10, cfg->ndp_in_remainder);    /* wNdpInPayloadRemainder */
    gusbncm_put_le16(out + 12, cfg->ndp_in_alignment);    /* wNdpInAlignment */
    gusbncm_put_le16(out + 14, 0u);                       /* wReserved */
    gusbncm_put_le32(out + 16, cfg->ntb_out_max_size);    /* dwNtbOutMaxSize */
    gusbncm_put_le16(out + 20, cfg->ndp_out_divisor);     /* wNdpOutDivisor */
    gusbncm_put_le16(out + 22, cfg->ndp_out_remainder);   /* wNdpOutPayloadRemainder */
    gusbncm_put_le16(out + 24, cfg->ndp_out_alignment);   /* wNdpOutAlignment */
    gusbncm_put_le16(out + 26, cfg->ntb_out_max_datagrams); /* wNtbOutMaxDatagrams */
    return GUSBNCM_OK;
}

/* Handle USB CDC-NCM 1.0 EP0 class-specific control requests on interface 2. */
static inline int gusbncm_handle_control(struct gusbncm_config *cfg,
    uint8_t bmRequestType, uint8_t bRequest, uint16_t wValue, uint16_t wIndex,
    uint16_t wLength, const uint8_t *data_in, size_t data_in_len,
    uint8_t *data_out, size_t data_out_cap, size_t *data_out_len)
{
    if (data_out_len) {
        *data_out_len = 0u;
    }
    if (!gusbncm_config_valid(cfg) || wIndex != GUSBNCM_IF_NCM_COMM) {
        return GUSBNCM_EINVAL;
    }
    /* Class, Interface recipient: 0xA1 (device->host) or 0x21 (host->device). */
    if (bmRequestType == 0xa1u) {
        if (!data_out || !data_out_len) {
            return GUSBNCM_EINVAL;
        }
        switch (bRequest) {
        case GUSBNCM_REQ_GET_NTB_PARAMETERS:
            if (wValue != 0u || wLength < GUSBNCM_NTB_PARAMS_LEN ||
                data_out_cap < GUSBNCM_NTB_PARAMS_LEN) {
                return GUSBNCM_EINVAL;
            }
            (void)gusbncm_build_ntb_parameters(cfg, data_out);
            *data_out_len = GUSBNCM_NTB_PARAMS_LEN;
            return GUSBNCM_OK;
        case GUSBNCM_REQ_GET_NET_ADDRESS:
            if (wValue != 0u || wLength < 6u || data_out_cap < 6u) {
                return GUSBNCM_EINVAL;
            }
            gusbncm_copy(data_out, cfg->net_address, 6u);
            *data_out_len = 6u;
            return GUSBNCM_OK;
        case GUSBNCM_REQ_GET_NTB_FORMAT:
            if (wValue != 0u || wLength < 2u || data_out_cap < 2u) {
                return GUSBNCM_EINVAL;
            }
            gusbncm_put_le16(data_out, 0u); /* 0 = NTB16 */
            *data_out_len = 2u;
            return GUSBNCM_OK;
        case GUSBNCM_REQ_GET_NTB_INPUT_SIZE:
            if (wValue != 0u || wLength < 4u || data_out_cap < 4u) {
                return GUSBNCM_EINVAL;
            }
            gusbncm_put_le32(data_out, cfg->ntb_in_max_size);
            if (wLength >= 8u && data_out_cap >= 8u) {
                gusbncm_put_le16(data_out + 4u, cfg->ntb_in_max_datagrams);
                gusbncm_put_le16(data_out + 6u, 0u);
                *data_out_len = 8u;
            } else {
                *data_out_len = 4u;
            }
            return GUSBNCM_OK;
        case GUSBNCM_REQ_GET_MAX_DGRAM_SIZE:
            if (wValue != 0u || wLength < 2u || data_out_cap < 2u) {
                return GUSBNCM_EINVAL;
            }
            gusbncm_put_le16(data_out, cfg->max_datagram_size);
            *data_out_len = 2u;
            return GUSBNCM_OK;
        case GUSBNCM_REQ_GET_CRC_MODE:
            if (wValue != 0u || wLength < 2u || data_out_cap < 2u) {
                return GUSBNCM_EINVAL;
            }
            gusbncm_put_le16(data_out, (uint16_t)cfg->crc_mode);
            *data_out_len = 2u;
            return GUSBNCM_OK;
        default:
            return GUSBNCM_EUNSUP;
        }
    }
    if (bmRequestType == 0x21u) {
        switch (bRequest) {
        case GUSBNCM_REQ_SET_NET_ADDRESS:
            if (wValue != 0u || !data_in || wLength != 6u || data_in_len < 6u) {
                return GUSBNCM_EINVAL;
            }
            if ((data_in[0] & 0x01u) != 0u ||
                (data_in[0] == 0u && data_in[1] == 0u && data_in[2] == 0u &&
                 data_in[3] == 0u && data_in[4] == 0u && data_in[5] == 0u)) {
                return GUSBNCM_EINVAL;
            }
            gusbncm_copy(cfg->net_address, data_in, 6u);
            return GUSBNCM_OK;
        case GUSBNCM_REQ_SET_NTB_FORMAT:
            if (wLength != 0u) {
                return GUSBNCM_EINVAL;
            }
            return wValue == 0u ? GUSBNCM_OK : GUSBNCM_EUNSUP;
        case GUSBNCM_REQ_SET_NTB_INPUT_SIZE:
            if (wValue != 0u || !data_in || (wLength != 4u && wLength != 8u) || data_in_len < wLength) {
                return GUSBNCM_EINVAL;
            }
            {
                uint32_t req_size = gusbncm_get_le32(data_in);
                if (req_size < GUSBNCM_NTB_MIN_SIZE || req_size > GUSBNCM_NTB_DEFAULT_SIZE) {
                    return GUSBNCM_EINVAL;
                }
                if (wLength == 8u) {
                    uint16_t req_dgrams = gusbncm_get_le16(data_in + 4);
                    if (req_dgrams > GUSBNCM_MAX_DATAGRAMS_PER_NTB) {
                        req_dgrams = GUSBNCM_MAX_DATAGRAMS_PER_NTB;
                    }
                    cfg->ntb_in_max_datagrams = req_dgrams;
                }
                cfg->ntb_in_max_size = req_size;
            }
            return GUSBNCM_OK;
        case GUSBNCM_REQ_SET_MAX_DGRAM_SIZE:
            if (!data_in || wLength != 2u || data_in_len < 2u) {
                return GUSBNCM_EINVAL;
            }
            {
                uint16_t req_dgram = gusbncm_get_le16(data_in);
                if (req_dgram < GUSBNCM_ETH_MAX_LEN || req_dgram > GUSBNCM_DATAGRAM_MAX_CAP) {
                    return GUSBNCM_EINVAL;
                }
                cfg->max_datagram_size = req_dgram;
            }
            return GUSBNCM_OK;
        case GUSBNCM_REQ_SET_CRC_MODE:
            if (wLength != 0u || wValue > 1u) {
                return GUSBNCM_EINVAL;
            }
            cfg->crc_mode = (uint8_t)wValue;
            return GUSBNCM_OK;
        case GUSBNCM_REQ_SET_ETH_PKT_FILTER:
            if (wLength != 0u) {
                return GUSBNCM_EINVAL;
            }
            cfg->packet_filter = wValue;
            return GUSBNCM_OK;
        default:
            return GUSBNCM_EUNSUP;
        }
    }
    return GUSBNCM_EUNSUP;
}

/* Return 1 if an EP0 class-OUT setup expects an OUT data stage for CDC-NCM. */
static inline int gusbncm_is_out_data_req(uint8_t bmRequestType, uint8_t bRequest,
    uint16_t wValue, uint16_t wIndex, uint16_t wLength)
{
    if (bmRequestType != 0x21u || wIndex != GUSBNCM_IF_NCM_COMM || wValue != 0u) {
        return 0;
    }
    if (bRequest == GUSBNCM_REQ_SET_NTB_INPUT_SIZE && (wLength == 4u || wLength == 8u)) {
        return 1;
    }
    if (bRequest == GUSBNCM_REQ_SET_MAX_DGRAM_SIZE && wLength == 2u) {
        return 1;
    }
    if (bRequest == GUSBNCM_REQ_SET_NET_ADDRESS && wLength == 6u) {
        return 1;
    }
    return 0;
}

/* Lock-free SPSC Ethernet frame ring decoupling DWC3 transfers from BSD ifnet. */
struct gusbncm_ring_slot {
    uint16_t length;
    uint16_t flags;
    uint32_t reserved;
    uint8_t data[GUSBNCM_RING_FRAME_CAP];
};

struct gusbncm_frame_ring {
    uint32_t head;
    uint32_t tail;
    uint64_t drops;
    struct gusbncm_ring_slot slots[GUSBNCM_RING_SLOTS];
};

static inline void gusbncm_ring_reset(struct gusbncm_frame_ring *ring)
{
    if (!ring) {
        return;
    }
    __atomic_store_n(&ring->head, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&ring->tail, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&ring->drops, 0ULL, __ATOMIC_RELEASE);
}

static inline uint32_t gusbncm_ring_count(const struct gusbncm_frame_ring *ring)
{
    if (!ring) {
        return 0u;
    }
    uint32_t h = __atomic_load_n(&ring->head, __ATOMIC_ACQUIRE);
    uint32_t t = __atomic_load_n(&ring->tail, __ATOMIC_ACQUIRE);
    return h - t;
}

static inline int gusbncm_ring_push(struct gusbncm_frame_ring *ring,
    const uint8_t *frame, size_t len)
{
    if (!ring || !frame || len < GUSBNCM_ETH_MIN_LEN || len > GUSBNCM_RING_FRAME_CAP) {
        return GUSBNCM_EINVAL;
    }
    uint32_t h = __atomic_load_n(&ring->head, __ATOMIC_RELAXED);
    uint32_t t = __atomic_load_n(&ring->tail, __ATOMIC_ACQUIRE);
    if ((h - t) >= GUSBNCM_RING_SLOTS) {
        __atomic_fetch_add(&ring->drops, 1ULL, __ATOMIC_RELAXED);
        return GUSBNCM_EFULL;
    }
    struct gusbncm_ring_slot *slot = &ring->slots[h & GUSBNCM_RING_MASK];
    gusbncm_copy(slot->data, frame, len);
    slot->length = (uint16_t)len;
    slot->flags = 0u;
    slot->reserved = 0u;
    __atomic_store_n(&ring->head, h + 1u, __ATOMIC_RELEASE);
    return GUSBNCM_OK;
}

static inline int gusbncm_ring_peek(const struct gusbncm_frame_ring *ring,
    const uint8_t **data_out, size_t *len_out)
{
    if (!ring || !data_out || !len_out) {
        return GUSBNCM_EINVAL;
    }
    uint32_t t = __atomic_load_n(&ring->tail, __ATOMIC_RELAXED);
    uint32_t h = __atomic_load_n(&ring->head, __ATOMIC_ACQUIRE);
    if (h == t) {
        *data_out = NULL;
        *len_out = 0u;
        return GUSBNCM_EEMPTY;
    }
    const struct gusbncm_ring_slot *slot = &ring->slots[t & GUSBNCM_RING_MASK];
    *data_out = slot->data;
    *len_out = (size_t)slot->length;
    return GUSBNCM_OK;
}

static inline void gusbncm_ring_consume(struct gusbncm_frame_ring *ring)
{
    if (!ring) {
        return;
    }
    uint32_t t = __atomic_load_n(&ring->tail, __ATOMIC_RELAXED);
    uint32_t h = __atomic_load_n(&ring->head, __ATOMIC_ACQUIRE);
    if (h != t) {
        __atomic_store_n(&ring->tail, t + 1u, __ATOMIC_RELEASE);
    }
}

static inline int gusbncm_ring_pop(struct gusbncm_frame_ring *ring,
    uint8_t *out, size_t cap, size_t *len_out)
{
    if (!ring || !out || !len_out) {
        return GUSBNCM_EINVAL;
    }
    const uint8_t *src = NULL;
    size_t flen = 0u;
    int rc = gusbncm_ring_peek(ring, &src, &flen);
    if (rc != GUSBNCM_OK) {
        *len_out = 0u;
        return rc;
    }
    if (flen > cap) {
        gusbncm_ring_consume(ring);
        *len_out = 0u;
        return GUSBNCM_EBOUNDS;
    }
    gusbncm_copy(out, src, flen);
    gusbncm_ring_consume(ring);
    *len_out = flen;
    return GUSBNCM_OK;
}

/* Consumer-side drain: discards queued frames safely without touching head. */
static inline uint32_t gusbncm_ring_drain(struct gusbncm_frame_ring *ring)
{
    if (!ring) {
        return 0u;
    }
    uint32_t t = __atomic_load_n(&ring->tail, __ATOMIC_RELAXED);
    uint32_t h = __atomic_load_n(&ring->head, __ATOMIC_ACQUIRE);
    uint32_t dropped = h - t;
    if (dropped != 0u) {
        __atomic_store_n(&ring->tail, h, __ATOMIC_RELEASE);
    }
    return dropped;
}

/* Build 8-byte NETWORK_CONNECTION notification for Interrupt IN EP 0x84. */
static inline int gusbncm_build_notify_link(uint16_t comm_if, unsigned link_up, uint8_t out[8])
{
    if (!out) {
        return GUSBNCM_EINVAL;
    }
    out[0] = 0xa1u;
    out[1] = GUSBNCM_NOTIFY_NET_CONN;
    gusbncm_put_le16(out + 2, link_up ? 1u : 0u);
    gusbncm_put_le16(out + 4, comm_if);
    gusbncm_put_le16(out + 6, 0u);
    return GUSBNCM_OK;
}

/* Build 16-byte CONNECTION_SPEED_CHANGE notification for Interrupt IN EP 0x84. */
static inline int gusbncm_build_notify_speed(uint16_t comm_if,
    uint32_t dl_bps, uint32_t ul_bps, uint8_t out[16])
{
    if (!out) {
        return GUSBNCM_EINVAL;
    }
    out[0] = 0xa1u;
    out[1] = GUSBNCM_NOTIFY_SPEED_CHANGE;
    gusbncm_put_le16(out + 2, 0u);
    gusbncm_put_le16(out + 4, comm_if);
    gusbncm_put_le16(out + 6, 8u);
    gusbncm_put_le32(out + 8, dl_bps);
    gusbncm_put_le32(out + 12, ul_bps);
    return GUSBNCM_OK;
}

/* Begin packing a device->host NTB16 into caller-provided DMA buffer. */
static inline int gusbncm_tx_begin(struct gusbncm_tx *tx, const struct gusbncm_config *cfg,
    uint8_t *buf, size_t cap, uint16_t sequence)
{
    if (!tx || !buf || !gusbncm_config_valid(cfg)) {
        return GUSBNCM_EINVAL;
    }
    size_t limit = cap < (size_t)cfg->ntb_in_max_size ? cap : (size_t)cfg->ntb_in_max_size;
    if (limit < GUSBNCM_NTH16_LEN + GUSBNCM_NDP16_MIN_LEN + GUSBNCM_ETH_MIN_LEN) {
        return GUSBNCM_EINVAL;
    }
    gusbncm_zero(tx, sizeof(*tx));
    tx->cfg = *cfg;
    tx->buf = buf;
    tx->cap = cap;
    tx->limit = limit;
    tx->cursor = GUSBNCM_NTH16_LEN;
    tx->sequence = sequence;
    tx->active = 1u;
    return GUSBNCM_OK;
}

/* Append one Ethernet II frame (14..max_datagram_size B) to the open NTB16.
 * Guarantees trailing aligned NDP16 fits within tx->limit before mutating state.
 */
static inline int gusbncm_tx_append(struct gusbncm_tx *tx,
    const uint8_t *frame, size_t frame_len)
{
    if (!tx || !tx->active || !frame) {
        return GUSBNCM_EINVAL;
    }
    if (frame_len < GUSBNCM_ETH_MIN_LEN || frame_len > (size_t)tx->cfg.max_datagram_size) {
        return GUSBNCM_EINVAL;
    }
    unsigned max_dgrams = tx->cfg.ntb_in_max_datagrams;
    if (max_dgrams == 0u || max_dgrams > GUSBNCM_MAX_DATAGRAMS_PER_NTB) {
        max_dgrams = GUSBNCM_MAX_DATAGRAMS_PER_NTB;
    }
    if ((unsigned)tx->count >= max_dgrams) {
        return GUSBNCM_EFULL;
    }

    size_t start = gusbncm_align_datagram(tx->cursor, tx->cfg.ndp_in_divisor, tx->cfg.ndp_in_remainder);
    size_t wire_len = frame_len + (tx->cfg.crc_mode ? GUSBNCM_CRC32_LEN : 0u);
    if (start == ~(size_t)0 || start > tx->limit || wire_len > tx->limit - start) {
        return GUSBNCM_EFULL;
    }
    size_t after_frame = start + wire_len;
    size_t ndp_off = gusbncm_align_up(after_frame, tx->cfg.ndp_in_alignment);
    /* NDP16 = 8 B header + (count + 1) data entries + 1 zero terminator entry */
    size_t ndp_len = GUSBNCM_NDP16_HDR_LEN + ((size_t)tx->count + 2u) * GUSBNCM_NDP16_ENTRY_LEN;
    if (ndp_off == ~(size_t)0 || ndp_off > tx->limit || ndp_len > tx->limit - ndp_off) {
        return GUSBNCM_EFULL;
    }
    if (start > GUSBNCM_NTB_MAX_SIZE || wire_len > GUSBNCM_NTB_MAX_SIZE) {
        return GUSBNCM_EFULL;
    }

    /* Zero any alignment gap before the datagram so DMA memory never leaks stack/stale bytes. */
    for (size_t i = tx->cursor; i < start; i++) {
        tx->buf[i] = 0u;
    }
    gusbncm_copy(tx->buf + start, frame, frame_len);
    if (tx->cfg.crc_mode) {
        uint32_t crc = gusbncm_crc32(frame, frame_len);
        gusbncm_put_le32(tx->buf + start + frame_len, crc);
    }
    tx->entries[tx->count].offset = (uint16_t)start;
    tx->entries[tx->count].length = (uint16_t)wire_len;
    tx->count++;
    tx->cursor = after_frame;
    return GUSBNCM_OK;
}

/* Finalize open NTB16: emit trailing NDP16 and leading NTH16, compute short-packet ZLP flag. */
static inline int gusbncm_tx_finish(struct gusbncm_tx *tx, struct gusbncm_stats *stats,
    size_t *total_len_out, unsigned *need_zlp_out)
{
    if (!tx || !tx->active || !total_len_out || !need_zlp_out) {
        return GUSBNCM_EINVAL;
    }
    if (tx->count == 0u) {
        return GUSBNCM_EEMPTY;
    }

    size_t ndp_off = gusbncm_align_up(tx->cursor, tx->cfg.ndp_in_alignment);
    size_t ndp_len = GUSBNCM_NDP16_HDR_LEN + ((size_t)tx->count + 1u) * GUSBNCM_NDP16_ENTRY_LEN;
    if (ndp_off == ~(size_t)0 || ndp_off > tx->limit || ndp_len > tx->limit - ndp_off) {
        return GUSBNCM_EBOUNDS;
    }

    for (size_t i = tx->cursor; i < ndp_off; i++) {
        tx->buf[i] = 0u;
    }

    uint8_t *ndp = tx->buf + ndp_off;
    gusbncm_put_le32(ndp + 0, tx->cfg.crc_mode ? GUSBNCM_NDP16_CRC_SIG : GUSBNCM_NDP16_NOCRC_SIG);
    gusbncm_put_le16(ndp + 4, (uint16_t)ndp_len);
    gusbncm_put_le16(ndp + 6, 0u); /* wNextNdpIndex = 0 (single NDP16) */
    for (unsigned i = 0u; i < (unsigned)tx->count; i++) {
        size_t eoff = GUSBNCM_NDP16_HDR_LEN + (size_t)i * GUSBNCM_NDP16_ENTRY_LEN;
        gusbncm_put_le16(ndp + eoff, tx->entries[i].offset);
        gusbncm_put_le16(ndp + eoff + 2u, tx->entries[i].length);
    }
    size_t term_off = GUSBNCM_NDP16_HDR_LEN + (size_t)tx->count * GUSBNCM_NDP16_ENTRY_LEN;
    gusbncm_put_le16(ndp + term_off, 0u);
    gusbncm_put_le16(ndp + term_off + 2u, 0u);

    size_t total = ndp_off + ndp_len;
    unsigned need_zlp = 0u;
    if (total < (size_t)tx->cfg.ntb_in_max_size && (total % (size_t)tx->cfg.usb_mps) == 0u) {
        if (tx->cfg.pad_short_packet && total < tx->limit) {
            tx->buf[total] = 0u;
            total++;
        } else {
            need_zlp = 1u;
        }
    }

    /* Emit 12-byte NTH16 header at offset 0. */
    gusbncm_put_le32(tx->buf + 0,  GUSBNCM_NTH16_SIG);
    gusbncm_put_le16(tx->buf + 4,  GUSBNCM_NTH16_LEN);
    gusbncm_put_le16(tx->buf + 6,  tx->sequence);
    gusbncm_put_le16(tx->buf + 8,  (uint16_t)total);
    gusbncm_put_le16(tx->buf + 10, (uint16_t)ndp_off);

    tx->active = 0u;
    *total_len_out = total;
    *need_zlp_out = need_zlp;
    if (stats) {
        stats->tx_ntbs++;
        stats->tx_frames += (uint64_t)tx->count;
        stats->tx_bytes += (uint64_t)total;
    }
    return GUSBNCM_OK;
}

static inline int gusbncm_spans_overlap(size_t a_off, size_t a_len, size_t b_off, size_t b_len)
{
    return a_off < b_off + b_len && b_off < a_off + a_len;
}

/* Strictly validate and zero-copy unpack a host->device NTB16 into Ethernet II frames.
 * Handles single or chained NDP16 tables, both "NCM0" and "NCM1" (CRC32 verified),
 * and rejects cycles, overlaps, truncations, malformed entries, and out-of-range frames.
 */
static inline int gusbncm_rx_unpack(const struct gusbncm_config *cfg,
    struct gusbncm_stats *stats, const uint8_t *buf, size_t len,
    struct gusbncm_rx_frame *frames, size_t max_frames,
    size_t *frame_count_out, uint16_t *seq_out)
{
    if (frame_count_out) {
        *frame_count_out = 0u;
    }
    if (!buf || !frames || !frame_count_out || !gusbncm_config_valid(cfg)) {
        return GUSBNCM_EINVAL;
    }
    if (len < GUSBNCM_NTH16_LEN + GUSBNCM_NDP16_MIN_LEN || len > (size_t)cfg->ntb_out_max_size) {
        if (stats) {
            stats->rx_drops++;
        }
        return GUSBNCM_EBOUNDS;
    }

    uint32_t nth_sig = gusbncm_get_le32(buf + 0);
    uint16_t hdr_len = gusbncm_get_le16(buf + 4);
    uint16_t seq = gusbncm_get_le16(buf + 6);
    uint16_t block_len = gusbncm_get_le16(buf + 8);
    uint16_t ndp_off = gusbncm_get_le16(buf + 10);

    if (nth_sig != GUSBNCM_NTH16_SIG || hdr_len != GUSBNCM_NTH16_LEN) {
        if (stats) {
            stats->rx_drops++;
        }
        return GUSBNCM_EFORMAT;
    }
    /* Per NCM 1.0 sec. 3.2: wBlockLength == 0 means use transfer length if short-packet ended. */
    size_t eff_len = block_len == 0u ? len : (size_t)block_len;
    if (eff_len < GUSBNCM_NTH16_LEN + GUSBNCM_NDP16_MIN_LEN || eff_len > len ||
        eff_len > (size_t)cfg->ntb_out_max_size) {
        if (stats) {
            stats->rx_drops++;
        }
        return GUSBNCM_EBOUNDS;
    }

    /* Pass 1: Walk & validate the NDP16 chain (cycle + overlap + bounds proof). */
    size_t ndp_offs[GUSBNCM_MAX_NDP_CHAIN];
    size_t ndp_lens[GUSBNCM_MAX_NDP_CHAIN];
    uint8_t ndp_has_crc[GUSBNCM_MAX_NDP_CHAIN];
    unsigned ndp_count = 0u;
    size_t cur_off = (size_t)ndp_off;

    while (cur_off != 0u) {
        if (ndp_count >= GUSBNCM_MAX_NDP_CHAIN) {
            if (stats) {
                stats->rx_drops++;
            }
            return GUSBNCM_ECYCLE;
        }
        if (cur_off < GUSBNCM_NTH16_LEN || (cur_off & 3u) != 0u ||
            cur_off > eff_len || eff_len - cur_off < GUSBNCM_NDP16_MIN_LEN) {
            if (stats) {
                stats->rx_drops++;
            }
            return GUSBNCM_EBOUNDS;
        }
        uint32_t ndp_sig = gusbncm_get_le32(buf + cur_off);
        uint16_t ndp_len = gusbncm_get_le16(buf + cur_off + 4u);
        uint16_t next_off = gusbncm_get_le16(buf + cur_off + 6u);
        uint8_t has_crc = 0u;
        if (ndp_sig == GUSBNCM_NDP16_NOCRC_SIG) {
            has_crc = 0u;
        } else if (ndp_sig == GUSBNCM_NDP16_CRC_SIG) {
            has_crc = 1u;
        } else {
            if (stats) {
                stats->rx_drops++;
            }
            return GUSBNCM_EFORMAT;
        }
        if (ndp_len < GUSBNCM_NDP16_MIN_LEN || (ndp_len & 3u) != 0u ||
            (size_t)ndp_len > eff_len - cur_off) {
            if (stats) {
                stats->rx_drops++;
            }
            return GUSBNCM_EBOUNDS;
        }
        for (unsigned prev = 0u; prev < ndp_count; prev++) {
            if (ndp_offs[prev] == cur_off) {
                if (stats) {
                    stats->rx_drops++;
                }
                return GUSBNCM_ECYCLE;
            }
            if (gusbncm_spans_overlap(ndp_offs[prev], ndp_lens[prev], cur_off, (size_t)ndp_len)) {
                if (stats) {
                    stats->rx_drops++;
                }
                return GUSBNCM_EOVERLAP;
            }
        }
        ndp_offs[ndp_count] = cur_off;
        ndp_lens[ndp_count] = (size_t)ndp_len;
        ndp_has_crc[ndp_count] = has_crc;
        ndp_count++;
        cur_off = (size_t)next_off;
    }

    if (ndp_count == 0u) {
        if (stats) {
            stats->rx_drops++;
        }
        return GUSBNCM_EFORMAT;
    }

    /* Pass 2: Extract & verify every Ethernet datagram across all validated NDPs. */
    unsigned out_limit = cfg->ntb_out_max_datagrams;
    if (out_limit == 0u || out_limit > GUSBNCM_MAX_DATAGRAMS_PER_NTB) {
        out_limit = GUSBNCM_MAX_DATAGRAMS_PER_NTB;
    }
    uint16_t wire_lens[GUSBNCM_MAX_DATAGRAMS_PER_NTB];
    size_t count = 0u;
    for (unsigned ni = 0u; ni < ndp_count; ni++) {
        size_t pos = ndp_offs[ni] + GUSBNCM_NDP16_HDR_LEN;
        size_t end = ndp_offs[ni] + ndp_lens[ni];
        unsigned terminated = 0u;
        for (; pos + GUSBNCM_NDP16_ENTRY_LEN <= end; pos += GUSBNCM_NDP16_ENTRY_LEN) {
            uint16_t d_off = gusbncm_get_le16(buf + pos);
            uint16_t d_len = gusbncm_get_le16(buf + pos + 2u);
            if (d_off == 0u && d_len == 0u) {
                terminated = 1u;
                break;
            }
            if (d_off == 0u || d_len == 0u) {
                if (stats) {
                    stats->rx_drops++;
                }
                return GUSBNCM_EFORMAT;
            }
            if (count >= max_frames || count >= (size_t)out_limit) {
                if (stats) {
                    stats->rx_drops++;
                }
                return GUSBNCM_EFULL;
            }
            if (d_off < GUSBNCM_NTH16_LEN || (size_t)d_off > eff_len ||
                (size_t)d_len > eff_len - (size_t)d_off) {
                if (stats) {
                    stats->rx_drops++;
                }
                return GUSBNCM_EBOUNDS;
            }
            /* Reject any datagram overlapping an NDP16 table. */
            for (unsigned nj = 0u; nj < ndp_count; nj++) {
                if (gusbncm_spans_overlap((size_t)d_off, (size_t)d_len, ndp_offs[nj], ndp_lens[nj])) {
                    if (stats) {
                        stats->rx_drops++;
                    }
                    return GUSBNCM_EOVERLAP;
                }
            }
            /* Reject overlapping datagrams within the same NTB (exact wire lengths). */
            for (size_t prev = 0u; prev < count; prev++) {
                if (gusbncm_spans_overlap((size_t)frames[prev].offset, (size_t)wire_lens[prev],
                                          (size_t)d_off, (size_t)d_len)) {
                    if (stats) {
                        stats->rx_drops++;
                    }
                    return GUSBNCM_EOVERLAP;
                }
            }

            size_t eth_len = (size_t)d_len;
            if (ndp_has_crc[ni]) {
                if (eth_len < GUSBNCM_ETH_MIN_LEN + GUSBNCM_CRC32_LEN) {
                    if (stats) {
                        stats->rx_drops++;
                    }
                    return GUSBNCM_EBOUNDS;
                }
                eth_len -= GUSBNCM_CRC32_LEN;
                uint32_t expected_crc = gusbncm_get_le32(buf + d_off + eth_len);
                uint32_t actual_crc = gusbncm_crc32(buf + d_off, eth_len);
                if (actual_crc != expected_crc) {
                    if (stats) {
                        stats->rx_crc_errors++;
                        stats->rx_drops++;
                    }
                    return GUSBNCM_ECRC;
                }
            }
            if (eth_len < GUSBNCM_ETH_MIN_LEN || eth_len > (size_t)cfg->max_datagram_size) {
                if (stats) {
                    stats->rx_drops++;
                }
                return GUSBNCM_EBOUNDS;
            }

            frames[count].data = buf + d_off;
            frames[count].length = (uint16_t)eth_len;
            frames[count].offset = d_off;
            wire_lens[count] = d_len;
            count++;
        }
        if (!terminated) {
            if (stats) {
                stats->rx_drops++;
            }
            return GUSBNCM_EFORMAT;
        }
    }

    if (seq_out) {
        *seq_out = seq;
    }
    *frame_count_out = count;
    if (stats) {
        if (stats->rx_seq_init && seq != (uint16_t)(stats->last_rx_seq + 1u)) {
            stats->rx_seq_gaps++;
        }
        stats->last_rx_seq = seq;
        stats->rx_seq_init = 1u;
        stats->rx_ntbs++;
        stats->rx_frames += (uint64_t)count;
        stats->rx_bytes += (uint64_t)eff_len;
    }
    return GUSBNCM_OK;
}

/* Derive a deterministic locally-administered unicast MAC address from serial text. */
static inline int gusbncm_derive_local_mac(const char *serial, uint8_t mac_out[6])
{
    if (!serial || !serial[0] || !mac_out) {
        return GUSBNCM_EINVAL;
    }
    uint64_t h = 0xcbf29ce484222325ULL;
    for (size_t i = 0u; serial[i] != '\0'; i++) {
        h ^= (uint64_t)(uint8_t)serial[i];
        h *= 0x100000001b3ULL;
    }
    for (unsigned i = 0u; i < 6u; i++) {
        mac_out[i] = (uint8_t)((h >> (8u * i)) & 0xffu);
    }
    /* Clear multicast bit (bit 0) and set locally-administered bit (bit 1). */
    mac_out[0] = (uint8_t)((mac_out[0] & 0xfeu) | 0x02u);
    return GUSBNCM_OK;
}

/* Format 6-byte MAC into 26-byte USB UTF-16LE String Descriptor (12 uppercase hex chars). */
static inline int gusbncm_format_mac_usb_string(const uint8_t mac[6],
    uint8_t *out, size_t cap, size_t *len_out)
{
    static const uint8_t hex[16] = {
        '0','1','2','3','4','5','6','7','8','9','A','B','C','D','E','F'
    };
    if (!mac || !out || !len_out || cap < GUSBNCM_MAC_STR_DESC_LEN) {
        return GUSBNCM_EINVAL;
    }
    out[0] = GUSBNCM_MAC_STR_DESC_LEN;
    out[1] = 0x03u; /* USB_DT_STRING */
    size_t pos = 2u;
    for (unsigned i = 0u; i < 6u; i++) {
        out[pos++] = hex[(mac[i] >> 4) & 0x0fu];
        out[pos++] = 0x00u;
        out[pos++] = hex[mac[i] & 0x0fu];
        out[pos++] = 0x00u;
    }
    *len_out = GUSBNCM_MAC_STR_DESC_LEN;
    return GUSBNCM_OK;
}

/* Build 18-byte USB 2.0 IAD Composite Device Descriptor (bDeviceClass=0xEF/0x02/0x01). */
static inline int gusbncm_build_device_desc(uint16_t vid, uint16_t pid,
    uint16_t bcd_dev, uint8_t out[GUSBNCM_DEV_DESC_LEN])
{
    if (!out || vid == 0u || pid == 0u) {
        return GUSBNCM_EINVAL;
    }
    out[0] = GUSBNCM_DEV_DESC_LEN; /* bLength */
    out[1] = 0x01u;                /* bDescriptorType: DEVICE */
    gusbncm_put_le16(out + 2, 0x0200u); /* bcdUSB: USB 2.0 */
    out[4] = 0xefu;                /* bDeviceClass: Miscellaneous (IAD) */
    out[5] = 0x02u;                /* bDeviceSubClass: Common Class */
    out[6] = 0x01u;                /* bDeviceProtocol: Interface Association Descriptor */
    out[7] = 64u;                  /* bMaxPacketSize0 */
    gusbncm_put_le16(out + 8,  vid);
    gusbncm_put_le16(out + 10, pid);
    gusbncm_put_le16(out + 12, bcd_dev);
    out[14] = 1u;                  /* iManufacturer */
    out[15] = 2u;                  /* iProduct */
    out[16] = 3u;                  /* iSerialNumber */
    out[17] = 1u;                  /* bNumConfigurations */
    return GUSBNCM_OK;
}

/* Build 10-byte USB 2.0 Device Qualifier Descriptor matching IAD Composite (EF/02/01). */
static inline int gusbncm_build_qualifier_desc(uint8_t out[GUSBNCM_QUALIFIER_DESC_LEN])
{
    if (!out) {
        return GUSBNCM_EINVAL;
    }
    out[0] = GUSBNCM_QUALIFIER_DESC_LEN;
    out[1] = 0x06u; /* USB_DT_DEVICE_QUALIFIER */
    gusbncm_put_le16(out + 2, 0x0200u);
    out[4] = 0xefu;
    out[5] = 0x02u;
    out[6] = 0x01u;
    out[7] = 64u;
    out[8] = 1u;
    out[9] = 0u;
    return GUSBNCM_OK;
}

/* Build 160-byte Composite Configuration Descriptor:
 *   Function 0 (IAD IF 0..1): CDC-ACM Console  (EP 0x82 INT, 0x01 OUT, 0x81 IN)
 *   Function 1 (IAD IF 2..3): CDC-NCM 1.0 en1  (EP 0x84 INT, 0x02 OUT, 0x83 IN,
 *                                               IF 3 alt 0 zero-EP + alt 1 NTB data)
 */
static inline int gusbncm_build_composite_config_desc(uint16_t bulk_mps,
    uint16_t max_seg_size, uint8_t mac_str_idx, uint8_t ncm_caps,
    uint8_t *out, size_t cap, size_t *len_out)
{
    if (!out || !len_out || cap < GUSBNCM_COMPOSITE_CFG_LEN ||
        (bulk_mps != 64u && bulk_mps != 512u) ||
        max_seg_size < GUSBNCM_ETH_MAX_LEN || max_seg_size > GUSBNCM_DATAGRAM_MAX_CAP ||
        mac_str_idx == 0u) {
        return GUSBNCM_EINVAL;
    }

    size_t p = 0u;
    uint8_t int_interval = bulk_mps == 512u ? 9u : 32u;

    /* Configuration Descriptor (9 B) */
    out[p++] = 9u;    out[p++] = 0x02u;
    gusbncm_put_le16(out + p, GUSBNCM_COMPOSITE_CFG_LEN); p += 2u;
    out[p++] = 4u;    /* bNumInterfaces: IF 0..3 */
    out[p++] = 1u;    /* bConfigurationValue */
    out[p++] = 0u;    /* iConfiguration */
    out[p++] = 0x80u; /* bmAttributes: Bus Powered */
    out[p++] = 250u;  /* bMaxPower: 500 mA */

    /* ---- Function 0: CDC-ACM Console (66 B) ---- */
    /* IAD: IF 0..1, CDC ACM (8 B) */
    out[p++] = 8u; out[p++] = 0x0bu;
    out[p++] = GUSBNCM_IF_ACM_COMM; out[p++] = 2u;
    out[p++] = 0x02u; out[p++] = 0x02u; out[p++] = 0x00u; out[p++] = 0u;

    /* Interface 0: CDC-ACM Comm (9 B) */
    out[p++] = 9u; out[p++] = 0x04u;
    out[p++] = GUSBNCM_IF_ACM_COMM; out[p++] = 0u; out[p++] = 1u;
    out[p++] = 0x02u; out[p++] = 0x02u; out[p++] = 0x00u; out[p++] = 0u;

    /* CDC Header Functional (5 B) */
    out[p++] = 5u; out[p++] = 0x24u; out[p++] = 0x00u; out[p++] = 0x10u; out[p++] = 0x01u;
    /* CDC Call Management Functional (5 B) */
    out[p++] = 5u; out[p++] = 0x24u; out[p++] = 0x01u; out[p++] = 0x00u; out[p++] = GUSBNCM_IF_ACM_DATA;
    /* CDC ACM Functional (4 B) */
    out[p++] = 4u; out[p++] = 0x24u; out[p++] = 0x02u; out[p++] = 0x02u;
    /* CDC Union Functional (5 B) */
    out[p++] = 5u; out[p++] = 0x24u; out[p++] = 0x06u;
    out[p++] = GUSBNCM_IF_ACM_COMM; out[p++] = GUSBNCM_IF_ACM_DATA;

    /* EP 0x82: ACM Interrupt IN (7 B) */
    out[p++] = 7u; out[p++] = 0x05u; out[p++] = GUSBNCM_EP_ACM_INT; out[p++] = 0x03u;
    gusbncm_put_le16(out + p, 16u); p += 2u;
    out[p++] = int_interval;

    /* Interface 1: CDC-ACM Data (9 B) */
    out[p++] = 9u; out[p++] = 0x04u;
    out[p++] = GUSBNCM_IF_ACM_DATA; out[p++] = 0u; out[p++] = 2u;
    out[p++] = 0x0au; out[p++] = 0x00u; out[p++] = 0x00u; out[p++] = 0u;

    /* EP 0x01: ACM Bulk OUT (7 B) */
    out[p++] = 7u; out[p++] = 0x05u; out[p++] = GUSBNCM_EP_ACM_OUT; out[p++] = 0x02u;
    gusbncm_put_le16(out + p, bulk_mps); p += 2u;
    out[p++] = 0u;

    /* EP 0x81: ACM Bulk IN (7 B) */
    out[p++] = 7u; out[p++] = 0x05u; out[p++] = GUSBNCM_EP_ACM_IN; out[p++] = 0x02u;
    gusbncm_put_le16(out + p, bulk_mps); p += 2u;
    out[p++] = 0u;

    /* ---- Function 1: CDC-NCM 1.0 USB Ethernet (85 B) ---- */
    /* IAD: IF 2..3, CDC NCM (8 B) */
    out[p++] = 8u; out[p++] = 0x0bu;
    out[p++] = GUSBNCM_IF_NCM_COMM; out[p++] = 2u;
    out[p++] = 0x02u; out[p++] = 0x0du; out[p++] = 0x00u; out[p++] = 0u;

    /* Interface 2: CDC-NCM Comm (9 B) */
    out[p++] = 9u; out[p++] = 0x04u;
    out[p++] = GUSBNCM_IF_NCM_COMM; out[p++] = 0u; out[p++] = 1u;
    out[p++] = 0x02u; out[p++] = 0x0du; out[p++] = 0x00u; out[p++] = 0u;

    /* CDC Header Functional (5 B) */
    out[p++] = 5u; out[p++] = 0x24u; out[p++] = 0x00u; out[p++] = 0x10u; out[p++] = 0x01u;
    /* CDC Union Functional (5 B) */
    out[p++] = 5u; out[p++] = 0x24u; out[p++] = 0x06u;
    out[p++] = GUSBNCM_IF_NCM_COMM; out[p++] = GUSBNCM_IF_NCM_DATA;
    /* CDC Ethernet Networking Functional (13 B) */
    out[p++] = 13u; out[p++] = 0x24u; out[p++] = 0x0fu;
    out[p++] = mac_str_idx;
    gusbncm_put_le32(out + p, 0u); p += 4u; /* bmEthernetStatistics */
    gusbncm_put_le16(out + p, max_seg_size); p += 2u;
    gusbncm_put_le16(out + p, 0u); p += 2u; /* wNumberMCFilters */
    out[p++] = 0u;                          /* bNumberPowerFilters */
    /* CDC NCM Functional (6 B, NCM 1.0 Table 5-2) */
    out[p++] = 6u; out[p++] = 0x24u; out[p++] = 0x1au;
    gusbncm_put_le16(out + p, 0x0100u); p += 2u; /* bcdNcmVersion 1.00 */
    out[p++] = ncm_caps;

    /* EP 0x84: NCM Interrupt IN (7 B) */
    out[p++] = 7u; out[p++] = 0x05u; out[p++] = GUSBNCM_EP_NCM_INT; out[p++] = 0x03u;
    gusbncm_put_le16(out + p, 16u); p += 2u;
    out[p++] = int_interval;

    /* Interface 3 Alt 0: CDC-NCM Data Idle / Zero-EP (9 B, NCM 1.0 sec. 4.2) */
    out[p++] = 9u; out[p++] = 0x04u;
    out[p++] = GUSBNCM_IF_NCM_DATA; out[p++] = 0u; out[p++] = 0u;
    out[p++] = 0x0au; out[p++] = 0x00u; out[p++] = 0x01u; out[p++] = 0u;

    /* Interface 3 Alt 1: CDC-NCM Data Active / NTB (9 B) */
    out[p++] = 9u; out[p++] = 0x04u;
    out[p++] = GUSBNCM_IF_NCM_DATA; out[p++] = 1u; out[p++] = 2u;
    out[p++] = 0x0au; out[p++] = 0x00u; out[p++] = 0x01u; out[p++] = 0u;

    /* EP 0x02: NCM Bulk OUT (7 B) */
    out[p++] = 7u; out[p++] = 0x05u; out[p++] = GUSBNCM_EP_NCM_OUT; out[p++] = 0x02u;
    gusbncm_put_le16(out + p, bulk_mps); p += 2u;
    out[p++] = 0u;

    /* EP 0x83: NCM Bulk IN (7 B) */
    out[p++] = 7u; out[p++] = 0x05u; out[p++] = GUSBNCM_EP_NCM_IN; out[p++] = 0x02u;
    gusbncm_put_le16(out + p, bulk_mps); p += 2u;
    out[p++] = 0u;

    if (p != GUSBNCM_COMPOSITE_CFG_LEN) {
        return GUSBNCM_EFORMAT;
    }
    *len_out = p;
    return GUSBNCM_OK;
}

/* TLV self-validator for the Composite Dual-CDC ACM + CDC-NCM Configuration Descriptor. */
static inline int gusbncm_validate_composite_config_desc(const uint8_t *buf, size_t len,
    uint16_t expected_mps)
{
    if (!buf || len != GUSBNCM_COMPOSITE_CFG_LEN ||
        buf[0] != 9u || buf[1] != 0x02u ||
        gusbncm_get_le16(buf + 2) != GUSBNCM_COMPOSITE_CFG_LEN ||
        buf[4] != 4u) {
        return GUSBNCM_EFORMAT;
    }

    unsigned iad_count = 0u, if_count = 0u, ep_count = 0u;
    unsigned has_ncm_func = 0u, has_eth_func = 0u;
    unsigned has_ncm_alt0 = 0u, has_ncm_alt1 = 0u;
    uint32_t seen_ep_mask = 0u; /* bit (ep_num*2 + dir) -> 0..31 */

    size_t pos = 9u;
    while (pos < len) {
        uint8_t dlen = buf[pos];
        if (dlen < 2u || dlen > len - pos) {
            return GUSBNCM_EBOUNDS;
        }
        uint8_t dtype = buf[pos + 1u];
        if (dtype == 0x0bu) { /* IAD */
            if (dlen != 8u || buf[pos + 3u] != 2u || buf[pos + 4u] != 0x02u) {
                return GUSBNCM_EFORMAT;
            }
            iad_count++;
        } else if (dtype == 0x04u) { /* INTERFACE */
            if (dlen != 9u) {
                return GUSBNCM_EFORMAT;
            }
            uint8_t if_num = buf[pos + 2u];
            uint8_t alt = buf[pos + 3u];
            uint8_t num_eps = buf[pos + 4u];
            uint8_t icls = buf[pos + 5u];
            uint8_t iproto = buf[pos + 7u];
            if (if_num == GUSBNCM_IF_NCM_DATA && icls == 0x0au && iproto == 0x01u) {
                if (alt == 0u && num_eps == 0u) {
                    has_ncm_alt0 = 1u;
                } else if (alt == 1u && num_eps == 2u) {
                    has_ncm_alt1 = 1u;
                } else {
                    return GUSBNCM_EFORMAT;
                }
            }
            if_count++;
        } else if (dtype == 0x24u && dlen >= 3u) { /* CS_INTERFACE */
            if (buf[pos + 2u] == 0x0fu && dlen == 13u) {
                has_eth_func = 1u;
            } else if (buf[pos + 2u] == 0x1au && dlen == 6u &&
                       gusbncm_get_le16(buf + pos + 3u) == 0x0100u) {
                has_ncm_func = 1u;
            }
        } else if (dtype == 0x05u) { /* ENDPOINT */
            if (dlen != 7u) {
                return GUSBNCM_EFORMAT;
            }
            uint8_t addr = buf[pos + 2u];
            uint8_t attr = buf[pos + 3u] & 0x03u;
            uint16_t mps = gusbncm_get_le16(buf + pos + 4u);
            unsigned phys = (((unsigned)(addr & 0x0fu)) << 1) | ((addr & 0x80u) ? 1u : 0u);
            if (phys >= 32u || (seen_ep_mask & (1u << phys))) {
                return GUSBNCM_EOVERLAP;
            }
            seen_ep_mask |= (1u << phys);
            if (attr == 0x02u && mps != expected_mps) {
                return GUSBNCM_EFORMAT;
            }
            ep_count++;
        }
        pos += dlen;
    }

    if (pos != len || iad_count != 2u || if_count != 5u || ep_count != 6u ||
        !has_eth_func || !has_ncm_func || !has_ncm_alt0 || !has_ncm_alt1) {
        return GUSBNCM_EFORMAT;
    }
    return GUSBNCM_OK;
}

static inline uint16_t gusbncm_get_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static inline uint32_t gusbncm_get_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static inline void gusbncm_put_be16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)((v >> 8) & 0xffu);
    p[1] = (uint8_t)(v & 0xffu);
}

static inline void gusbncm_put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)((v >> 24) & 0xffu);
    p[1] = (uint8_t)((v >> 16) & 0xffu);
    p[2] = (uint8_t)((v >> 8) & 0xffu);
    p[3] = (uint8_t)(v & 0xffu);
}

/* RFC 1071 16-bit one's-complement Internet checksum (network byte order result). */
static inline uint16_t gusbncm_inet_cksum(const uint8_t *buf, size_t len)
{
    uint32_t sum = 0u;
    size_t i = 0u;
    while (i + 1u < len) {
        sum += (uint32_t)(((uint32_t)buf[i] << 8) | (uint32_t)buf[i + 1u]);
        i += 2u;
    }
    if (i < len) {
        sum += ((uint32_t)buf[i] << 8);
    }
    while ((sum >> 16) != 0u) {
        sum = (sum & 0xffffu) + (sum >> 16);
    }
    return (uint16_t)(~sum & 0xffffu);
}

/* Parse strict unicast IPv4 dotted-quad "A.B.C.D" into host-order uint32_t.
 * Rejects 0.x.x.x, 127.x.x.x, >=224.x.x.x (multicast/broadcast), leading zeros,
 * and trailing garbage. Returns GUSBNCM_OK on success.
 */
static inline int gusbncm_parse_ipv4(const char *s, uint32_t *out_ipv4)
{
    if (!s || !out_ipv4) {
        return GUSBNCM_EINVAL;
    }
    uint32_t octets[4] = { 0u, 0u, 0u, 0u };
    const char *p = s;
    for (unsigned idx = 0u; idx < 4u; idx++) {
        if (*p < '0' || *p > '9') {
            return GUSBNCM_EINVAL;
        }
        if (*p == '0' && p[1] >= '0' && p[1] <= '9') {
            return GUSBNCM_EINVAL;
        }
        uint32_t val = 0u;
        unsigned digits = 0u;
        while (*p >= '0' && *p <= '9') {
            val = val * 10u + (uint32_t)(*p - '0');
            if (val > 255u) {
                return GUSBNCM_EINVAL;
            }
            p++;
            digits++;
        }
        if (digits == 0u) {
            return GUSBNCM_EINVAL;
        }
        octets[idx] = val;
        if (idx < 3u) {
            if (*p != '.') {
                return GUSBNCM_EINVAL;
            }
            p++;
        }
    }
    if (*p != '\0') {
        return GUSBNCM_EINVAL;
    }
    if (octets[0] == 0u || octets[0] == 127u || octets[0] >= 224u) {
        return GUSBNCM_EINVAL;
    }
    *out_ipv4 = (octets[0] << 24) | (octets[1] << 16) | (octets[2] << 8) | octets[3];
    return GUSBNCM_OK;
}

/* Build a 60-byte RFC 5227 Gratuitous ARP Announcement Ethernet frame. */
static inline int gusbncm_build_gratuitous_arp(const uint8_t dev_mac[6],
    uint32_t local_ipv4, uint8_t *out, size_t cap, size_t *len_out)
{
    if (!dev_mac || !out || !len_out || cap < GUSBNCM_ETH_MIN_WIRE_LEN || local_ipv4 == 0u) {
        return GUSBNCM_EINVAL;
    }
    gusbncm_zero(out, GUSBNCM_ETH_MIN_WIRE_LEN);
    /* Ethernet header: Broadcast dst, dev_mac src, ARP 0x0806 */
    for (unsigned i = 0u; i < 6u; i++) {
        out[i] = 0xffu;
    }
    gusbncm_copy(out + 6u, dev_mac, 6u);
    gusbncm_put_be16(out + 12u, GUSBNCM_ETHERTYPE_ARP);
    /* ARP payload (28 B): Ethernet(1) / IPv4(0x0800) / HLEN=6 / PLEN=4 / REQUEST(1) */
    gusbncm_put_be16(out + 14u, 1u);
    gusbncm_put_be16(out + 16u, GUSBNCM_ETHERTYPE_IPV4);
    out[18] = 6u;
    out[19] = 4u;
    gusbncm_put_be16(out + 20u, 1u);
    gusbncm_copy(out + 22u, dev_mac, 6u);
    gusbncm_put_be32(out + 28u, local_ipv4);
    /* THA = 00:00:00:00:00:00, TPA = local_ipv4 (RFC 5227 announcement) */
    gusbncm_put_be32(out + 38u, local_ipv4);
    *len_out = GUSBNCM_ETH_MIN_WIRE_LEN;
    return GUSBNCM_OK;
}

/* If `frame` is an RFC 826 ARP Request asking for `local_ipv4`, build a 60-byte
 * unicast ARP Reply into `reply` and return 1. Otherwise return 0.
 */
static inline int gusbncm_handle_arp_request(const uint8_t dev_mac[6],
    uint32_t local_ipv4, const uint8_t *frame, size_t len,
    uint8_t *reply, size_t reply_cap, size_t *reply_len_out)
{
    if (!dev_mac || !frame || !reply || !reply_len_out ||
        local_ipv4 == 0u || len < 42u || reply_cap < GUSBNCM_ETH_MIN_WIRE_LEN) {
        return 0;
    }
    if (gusbncm_get_be16(frame + 12u) != GUSBNCM_ETHERTYPE_ARP) {
        return 0;
    }
    if (gusbncm_get_be16(frame + 14u) != 1u ||
        gusbncm_get_be16(frame + 16u) != GUSBNCM_ETHERTYPE_IPV4 ||
        frame[18] != 6u || frame[19] != 4u ||
        gusbncm_get_be16(frame + 20u) != 1u) {
        return 0;
    }
    if (gusbncm_get_be32(frame + 38u) != local_ipv4) {
        return 0;
    }
    /* Reject multicast/broadcast sender hardware address in ARP request. */
    if ((frame[22] & 0x01u) != 0u) {
        return 0;
    }
    const uint8_t *req_mac = frame + 22u;
    uint32_t req_ip = gusbncm_get_be32(frame + 28u);

    gusbncm_zero(reply, GUSBNCM_ETH_MIN_WIRE_LEN);
    gusbncm_copy(reply + 0u, req_mac, 6u);
    gusbncm_copy(reply + 6u, dev_mac, 6u);
    gusbncm_put_be16(reply + 12u, GUSBNCM_ETHERTYPE_ARP);
    gusbncm_put_be16(reply + 14u, 1u);
    gusbncm_put_be16(reply + 16u, GUSBNCM_ETHERTYPE_IPV4);
    reply[18] = 6u;
    reply[19] = 4u;
    gusbncm_put_be16(reply + 20u, 2u); /* ARP Reply */
    gusbncm_copy(reply + 22u, dev_mac, 6u);
    gusbncm_put_be32(reply + 28u, local_ipv4);
    gusbncm_copy(reply + 32u, req_mac, 6u);
    gusbncm_put_be32(reply + 38u, req_ip);
    *reply_len_out = GUSBNCM_ETH_MIN_WIRE_LEN;
    return 1;
}

/* If `frame` is a valid unicast IPv4 ICMP Echo Request addressed to `dev_mac`
 * and `local_ipv4`, build a valid ICMP Echo Reply Ethernet frame into `reply`
 * and return 1. Otherwise return 0.
 */
static inline int gusbncm_handle_icmp_echo(const uint8_t dev_mac[6],
    uint32_t local_ipv4, const uint8_t *frame, size_t len,
    uint8_t *reply, size_t reply_cap, size_t *reply_len_out)
{
    if (!dev_mac || !frame || !reply || !reply_len_out ||
        local_ipv4 == 0u || len < 42u || len > GUSBNCM_ETH_MAX_LEN) {
        return 0;
    }
    /* Must be unicast Ethernet frame addressed directly to dev_mac. */
    for (unsigned i = 0u; i < 6u; i++) {
        if (frame[i] != dev_mac[i]) {
            return 0;
        }
    }
    if ((frame[6] & 0x01u) != 0u) {
        return 0;
    }
    if (gusbncm_get_be16(frame + 12u) != GUSBNCM_ETHERTYPE_IPV4) {
        return 0;
    }
    const uint8_t *ip = frame + GUSBNCM_ETH_HDR_LEN;
    uint8_t ver = (uint8_t)(ip[0] >> 4);
    size_t ihl = (size_t)(ip[0] & 0x0fu) * 4u;
    if (ver != 4u || ihl < 20u || GUSBNCM_ETH_HDR_LEN + ihl + 8u > len) {
        return 0;
    }
    uint16_t ip_tot = gusbncm_get_be16(ip + 2u);
    if ((size_t)ip_tot < ihl + 8u || GUSBNCM_ETH_HDR_LEN + (size_t)ip_tot > len) {
        return 0;
    }
    /* Reject fragmented IPv4 packets (MF flag or non-zero fragment offset). */
    uint16_t frag = gusbncm_get_be16(ip + 6u);
    if ((frag & 0x3fffu) != 0u) {
        return 0;
    }
    if (ip[9] != 1u) { /* IPPROTO_ICMP */
        return 0;
    }
    if (gusbncm_get_be32(ip + 16u) != local_ipv4) {
        return 0;
    }
    if (gusbncm_inet_cksum(ip, ihl) != 0u) {
        return 0;
    }

    const uint8_t *icmp = ip + ihl;
    size_t icmp_len = (size_t)ip_tot - ihl;
    if (icmp[0] != 8u || icmp[1] != 0u) { /* Echo Request (type=8, code=0) */
        return 0;
    }
    if (gusbncm_inet_cksum(icmp, icmp_len) != 0u) {
        return 0;
    }

    size_t out_ip_tot = 20u + icmp_len;
    size_t out_raw_len = GUSBNCM_ETH_HDR_LEN + out_ip_tot;
    size_t out_wire_len = out_raw_len < GUSBNCM_ETH_MIN_WIRE_LEN
        ? GUSBNCM_ETH_MIN_WIRE_LEN : out_raw_len;
    if (out_wire_len > reply_cap || out_wire_len > GUSBNCM_ETH_MAX_LEN) {
        return 0;
    }

    /* Ethernet header */
    gusbncm_copy(reply + 0u, frame + 6u, 6u);
    gusbncm_copy(reply + 6u, dev_mac, 6u);
    gusbncm_put_be16(reply + 12u, GUSBNCM_ETHERTYPE_IPV4);

    /* Canonical 20-byte IPv4 header */
    uint8_t *ip_out = reply + GUSBNCM_ETH_HDR_LEN;
    ip_out[0] = 0x45u;
    ip_out[1] = ip[1]; /* preserve DSCP/ECN */
    gusbncm_put_be16(ip_out + 2u, (uint16_t)out_ip_tot);
    ip_out[4] = ip[4];
    ip_out[5] = ip[5];
    gusbncm_put_be16(ip_out + 6u, 0x4000u); /* DF */
    ip_out[8] = 64u;   /* TTL */
    ip_out[9] = 1u;    /* ICMP */
    gusbncm_put_be16(ip_out + 10u, 0u);
    gusbncm_put_be32(ip_out + 12u, local_ipv4);
    gusbncm_copy(ip_out + 16u, ip + 12u, 4u);
    gusbncm_put_be16(ip_out + 10u, gusbncm_inet_cksum(ip_out, 20u));

    /* ICMP Echo Reply (type=0, code=0) preserving id/seq/payload */
    uint8_t *icmp_out = ip_out + 20u;
    gusbncm_copy(icmp_out, icmp, icmp_len);
    icmp_out[0] = 0u;
    icmp_out[1] = 0u;
    gusbncm_put_be16(icmp_out + 2u, 0u);
    gusbncm_put_be16(icmp_out + 2u, gusbncm_inet_cksum(icmp_out, icmp_len));

    for (size_t i = out_raw_len; i < out_wire_len; i++) {
        reply[i] = 0u;
    }
    *reply_len_out = out_wire_len;
    return 1;
}
#endif
