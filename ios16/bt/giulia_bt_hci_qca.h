/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Ace 5 (giulia / SM8650): Qualcomm WCN7850 ("Kiwi"/Hamilton) HCI H4 + EDL TLV/NVM core.
 *
 * Protocol provenance: Linux drivers/bluetooth/btqca.h, btqca.c, hci_qca.c (v6.12)
 * and nx789j QCC2072/WCN7850 Stage-2 resync + silent line-drain bring-up patterns.
 *   - H4 packet framing (CMD 0x01, ACL 0x02, SCO 0x03, EVT 0x04, ISO 0x05)
 *   - QCA IBS bytes (WAKE_IND 0xFD, WAKE_ACK 0xFC, SLEEP_IND 0xFE)
 *   - EDL_PATCH_VER_REQ (0xFC00 [0x19]), EDL_GET_BUILD_INFO_REQ (0xFC00 [0x20]),
 *     EDL_GET_BID_REQ (0xFC00 [0x23]), EDL_SET_BAUDRATE (0xFC48 [0x11 = 3.2 Mbps]),
 *     chunked 245-byte EDL_PATCH_TLV_REQ (0xFC00 [0x1E, len<=243, payload]),
 *     QCA_DISABLE_LOGGING (0xFC17 [0x14, 0x00]), HCI_RESET (0x0C03),
 *     HCI_READ_BD_ADDR (0x1009).
 *
 * Pure C11, zero XNU/libc dependencies, integer-only (-mgeneral-regs-only safe),
 * unaligned-safe byte accessors, and overflow-safe TLV parsing (CVE-2026-64573 safe).
 */
#ifndef GIULIA_BT_HCI_QCA_H
#define GIULIA_BT_HCI_QCA_H
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* HCI H4 packet indicators & QCA in-band sleep (IBS) control bytes. */
#define GBT_H4_CMD                    0x01u
#define GBT_H4_ACL                    0x02u
#define GBT_H4_SCO                    0x03u
#define GBT_H4_EVT                    0x04u
#define GBT_H4_ISO                    0x05u
#define GBT_IBS_WAKE_ACK              0xfcu
#define GBT_IBS_WAKE_IND              0xfdu
#define GBT_IBS_SLEEP_IND             0xfeu

/* Standard Bluetooth HCI opcodes & events. */
#define GBT_HCI_OP_INQUIRY            0x0401u
#define GBT_HCI_OP_INQUIRY_CANCEL     0x0402u
#define GBT_HCI_OP_SET_EVENT_MASK     0x0c01u
#define GBT_HCI_OP_RESET              0x0c03u
#define GBT_HCI_OP_WRITE_INQ_MODE     0x0c45u
#define GBT_HCI_OP_READ_LOCAL_VER     0x1001u
#define GBT_HCI_OP_READ_BD_ADDR       0x1009u
#define GBT_HCI_OP_LE_SET_EVT_MASK    0x2001u
#define GBT_HCI_OP_LE_READ_BUF_SIZE   0x2002u
#define GBT_HCI_OP_LE_READ_LOCAL_FEAT 0x2003u
#define GBT_HCI_OP_LE_SET_SCAN_PARAM  0x200bu
#define GBT_HCI_OP_LE_SET_SCAN_EN     0x200cu
#define GBT_HCI_OP_LE_SET_EXT_SCAN_P  0x2041u
#define GBT_HCI_OP_LE_SET_EXT_SCAN_EN 0x2042u
#define GBT_HCI_EVT_INQ_COMPLETE      0x01u
#define GBT_HCI_EVT_INQ_RESULT        0x02u
#define GBT_HCI_EVT_CMD_COMPLETE      0x0eu
#define GBT_HCI_EVT_CMD_STATUS        0x0fu
#define GBT_HCI_EVT_HW_ERROR          0x10u
#define GBT_HCI_EVT_INQ_RESULT_RSSI   0x22u
#define GBT_HCI_EVT_EXT_INQ_RESULT    0x2fu
#define GBT_HCI_EVT_LE_META           0x3eu
#define GBT_HCI_EVT_VENDOR            0xffu
#define GBT_LE_SUBEVT_ADV_REPORT      0x02u
#define GBT_LE_SUBEVT_EXT_ADV_REPORT  0x0du
#define GBT_HCI_STATUS_OK             0x00u
#define GBT_HCI_STATUS_CMD_DISALLOWED 0x0cu
#define GBT_BLE_SCAN_MAX_DEVS         16u
#define GBT_BREDR_INQ_MAX_DEVS        16u
#define GBT_BLE_NAME_MAX              32u
#define GBT_BLE_AD_FLAGS              0x01u
#define GBT_BLE_AD_SHORT_NAME         0x08u
#define GBT_BLE_AD_COMPLETE_NAME      0x09u
#define GBT_BLE_AD_TX_POWER           0x0au
#define GBT_BLE_AD_MFG_DATA           0xffu
#define GBT_BLE_PHY_1M_BIT            0x01u
#define GBT_BLE_PHY_CODED_BIT         0x04u
#define GBT_BLE_EXT_EVT_LEGACY_BIT    0x0010u

/* Tracks legacy vs extended LE scan API state (Core Spec forbids mixing before HCI_Reset). */
enum gbt_le_scan_api_mode {
    GBT_LE_SCAN_API_NONE     = 0u,
    GBT_LE_SCAN_API_LEGACY   = 1u,
    GBT_LE_SCAN_API_EXTENDED = 2u
};

/* Qualcomm QCA / WCN7850 vendor HCI opcodes & EDL subcommands (btqca.h / hci_qca.c). */
#define GBT_QCA_OP_EDL_PATCH          0xfc00u
#define GBT_QCA_OP_PRE_SHUTDOWN       0xfc08u
#define GBT_QCA_OP_NVM_ACCESS         0xfc0bu
#define GBT_QCA_OP_WRITE_BD_ADDR      0xfc14u
#define GBT_QCA_OP_DISABLE_LOGGING    0xfc17u
#define GBT_QCA_OP_SET_BAUDRATE       0xfc48u

#define GBT_EDL_PATCH_VER_REQ         0x19u
#define GBT_EDL_PATCH_TLV_REQ         0x1eu
#define GBT_EDL_GET_BUILD_INFO_REQ    0x20u
#define GBT_EDL_GET_BID_REQ           0x23u
#define GBT_EDL_PATCH_CONFIG_REQ      0x28u
#define GBT_EDL_NVM_ACCESS_SET_REQ    0x01u
#define GBT_QCA_DISABLE_LOG_SUB_OP    0x14u

/* EDL event headers & response types (btqca.h). */
#define GBT_EDL_CMD_REQ_RES_EVT       0x00u
#define GBT_EDL_APP_VER_RES_EVT       0x02u
#define GBT_EDL_TLV_DNLD_RES_EVT      0x04u
#define GBT_EDL_SET_BAUDRATE_RSP_EVT  0x92u
#define GBT_EDL_PATCH_CONFIG_RES_EVT  0x00u

/* TLV container types & NVM tag IDs (btqca.h). */
#define GBT_TLV_TYPE_PATCH            1u
#define GBT_TLV_TYPE_NVM              2u
#define GBT_TLV_TYPE_ELF              3u
#define GBT_TLV_TYPE_NVM_WRAP         4u
#define GBT_EDL_TAG_BD_ADDR           2u
#define GBT_EDL_TAG_HCI               17u
#define GBT_EDL_TAG_DEEP_SLEEP        27u

/* Chunking limits: 2-byte [0x1E, seg_len] header + 243-byte payload = 245-byte HCI params. */
#define GBT_EDL_TLV_HDR_LEN           2u
#define GBT_EDL_TLV_MAX_PAYLOAD       243u
#define GBT_EDL_TLV_MAX_CMD_PARAMS    (GBT_EDL_TLV_HDR_LEN + GBT_EDL_TLV_MAX_PAYLOAD) /* 245 */
#define GBT_H4_MAX_CMD_FRAME          (4u + 255u) /* 259 */
#define GBT_H4_MAX_EVT_FRAME          (3u + 255u) /* 258 */
#define GBT_BUILD_INFO_MAX            128u
#define GBT_FW_NAME_MAX               48u

/* QCA baudrate codes (btqca.h enum qca_baudrate). */
enum gbt_qca_baud_code {
    GBT_QCA_BAUD_115200  = 0x00u,
    GBT_QCA_BAUD_57600   = 0x01u,
    GBT_QCA_BAUD_38400   = 0x02u,
    GBT_QCA_BAUD_19200   = 0x03u,
    GBT_QCA_BAUD_9600    = 0x04u,
    GBT_QCA_BAUD_230400  = 0x05u,
    GBT_QCA_BAUD_250000  = 0x06u,
    GBT_QCA_BAUD_460800  = 0x07u,
    GBT_QCA_BAUD_500000  = 0x08u,
    GBT_QCA_BAUD_720000  = 0x09u,
    GBT_QCA_BAUD_921600  = 0x0au,
    GBT_QCA_BAUD_1000000 = 0x0bu,
    GBT_QCA_BAUD_1250000 = 0x0cu,
    GBT_QCA_BAUD_2000000 = 0x0du,
    GBT_QCA_BAUD_3000000 = 0x0eu,
    GBT_QCA_BAUD_4000000 = 0x0fu,
    GBT_QCA_BAUD_1600000 = 0x10u,
    GBT_QCA_BAUD_3200000 = 0x11u, /* 17: WCN7850 operational HS-UART speed */
    GBT_QCA_BAUD_3500000 = 0x12u,
    GBT_QCA_BAUD_AUTO    = 0xfeu,
    GBT_QCA_BAUD_INVALID = 0xffu
};

/* TLV download acknowledgement modes (btqca.h enum qca_tlv_dnld_mode). */
enum gbt_qca_dnld_mode {
    GBT_QCA_SKIP_NONE   = 0u,
    GBT_QCA_SKIP_VSE    = 1u,
    GBT_QCA_SKIP_CC     = 2u,
    GBT_QCA_SKIP_VSE_CC = 3u
};

enum gbt_hci_error {
    GBT_HCI_OK = 0,
    GBT_HCI_ARGUMENT,
    GBT_HCI_BUFFER,
    GBT_HCI_IO,
    GBT_HCI_TIMEOUT,
    GBT_HCI_PROTOCOL,
    GBT_HCI_STATUS,
    GBT_HCI_UNSUPPORTED,
    GBT_HCI_TLV_FORMAT,
    GBT_HCI_RESYNC
};

/* Bidirectional Qualcomm In-Band Sleep (IBS) state machine (hci_qca.c).
 * Kept disabled (enabled=0) during ROM/EDL boot & firmware download, and enabled
 * after Stage-2 HCI_RESET so 0xFE/0xFD/0xFC are negotiated transparently. */
struct gbt_ibs_state {
    unsigned enabled;
    unsigned peer_tx_asleep;
    unsigned peer_rx_asleep;
    uint32_t rx_sleep_ind;
    uint32_t rx_wake_ind;
    uint32_t rx_wake_ack;
    uint32_t tx_wake_ind;
    uint32_t tx_wake_ack;
    uint32_t wake_retries;
    uint32_t wake_timeouts;
    uint32_t cmd_wake_retries;
    uint8_t  last_unexpected;
    uint8_t  has_unexpected;
    uint16_t reserved;
};

struct gbt_hci_io {
    void *context;
    int (*tx)(void *, const uint8_t *, size_t, unsigned);
    int (*rx_exact)(void *, uint8_t *, size_t, unsigned);
    int (*drain_rx)(void *, size_t, unsigned, size_t *);    /* optional silent line drain */
    int (*set_baud)(void *, uint32_t);                      /* optional UART baud switch */
    void (*sleep_ms)(void *, unsigned);                     /* optional millisecond settle */
    int (*rx_poll_nb)(void *, uint8_t *, size_t, size_t *); /* optional non-blocking RX poll */
    int (*rx_unget)(void *, uint8_t);                       /* optional 1-byte RX pushback */
    struct gbt_ibs_state *ibs;                              /* optional QCA IBS state */
};

struct gbt_hci_event {
    uint8_t evt_code;
    uint8_t plen;
    uint8_t payload[255];
    unsigned ibs_skipped;
    unsigned stray_skipped;
};

struct gbt_qca_soc_ver {
    uint32_t product_id;
    uint16_t patch_ver;
    uint16_t rom_ver;
    uint32_t soc_id;
    uint32_t soc_ver;      /* (soc_id << 16) | rom_ver */
    uint8_t  fw_rom_ver;   /* ((soc_ver & 0x0f00) >> 4) | (soc_ver & 0x0f) */
    unsigned used_cc_mode; /* 1 for WCN3991+/WCN7850 CC response, 0 for legacy VSE */
};

struct gbt_qca_tlv_patch_info {
    unsigned is_elf;
    uint8_t  tlv_type;
    uint32_t total_size;
    uint32_t data_length;
    uint8_t  format_version;
    uint8_t  signature;
    uint8_t  download_mode;
    uint16_t product_id;
    uint16_t rom_build;
    uint16_t patch_version;
    uint32_t entry;
};

struct gbt_qca_nvm_info {
    uint8_t  tlv_type;
    uint32_t payload_len;
    unsigned tag_count;
    unsigned has_bdaddr;
    unsigned hci_tag_patched;
    unsigned sleep_tag_patched;
    uint8_t  bdaddr[6];
};

struct gbt_qca_dl_stats {
    unsigned chunks_sent;
    unsigned acks_verified;
    size_t   bytes_sent;
};

struct gbt_hci_local_ver {
    uint8_t  hci_ver;
    uint8_t  lmp_ver;
    uint16_t hci_subver;
    uint16_t manufacturer;
    uint16_t lmp_subver;
};

struct gbt_hci_le_buf_size {
    uint16_t acl_pkt_len;
    uint8_t  total_acl_pkts;
    uint8_t  reserved;
};

struct gbt_ble_adv_dev {
    uint8_t  addr[6];
    uint8_t  addr_type;
    uint8_t  event_type;
    uint16_t ext_event_type;
    int8_t   last_rssi;
    int8_t   tx_power;
    uint8_t  is_extended;
    uint8_t  primary_phy;
    uint8_t  secondary_phy;
    uint8_t  adv_sid;
    uint8_t  has_name;
    uint8_t  name_complete;
    uint8_t  has_flags;
    uint8_t  ad_flags;
    uint8_t  has_mfg;
    uint8_t  has_tx_power;
    uint16_t mfg_company_id;
    uint32_t seen_count;
    char     name[GBT_BLE_NAME_MAX];
};

struct gbt_ble_scan_result {
    unsigned total_reports;
    unsigned ext_pdu_reports;
    unsigned legacy_pdu_reports;
    unsigned unique_count;
    unsigned invalid_events;
    unsigned scan_enable_ok;
    unsigned scan_disable_ok;
    uint8_t  is_extended_scan;
    uint8_t  used_phys;
    uint8_t  last_hci_status;
    uint8_t  scan_api_reset_done;
    uint32_t elapsed_ms;
    struct gbt_ble_adv_dev devs[GBT_BLE_SCAN_MAX_DEVS];
};

struct gbt_bredr_inq_dev {
    uint8_t  addr[6];
    uint8_t  pscan_rep_mode;
    uint8_t  has_rssi;
    int8_t   last_rssi;
    int8_t   tx_power;
    uint8_t  has_tx_power;
    uint8_t  has_eir;
    uint8_t  has_name;
    uint8_t  name_complete;
    uint8_t  has_mfg;
    uint8_t  reserved;
    uint16_t clock_offset;
    uint16_t mfg_company_id;
    uint32_t cod;
    uint32_t seen_count;
    char     name[GBT_BLE_NAME_MAX];
};

struct gbt_bredr_inq_result {
    unsigned total_reports;
    unsigned std_reports;
    unsigned rssi_reports;
    unsigned eir_reports;
    unsigned unique_count;
    unsigned invalid_events;
    unsigned inquiry_started;
    unsigned inquiry_complete;
    unsigned inquiry_canceled;
    uint8_t  inquiry_mode;
    uint8_t  inquiry_length;
    uint8_t  complete_status;
    uint8_t  last_hci_status;
    uint32_t elapsed_ms;
    struct gbt_bredr_inq_dev devs[GBT_BREDR_INQ_MAX_DEVS];
};

struct gbt_qca_bringup_cfg {
    uint32_t oper_baud;          /* 0 to stay at 115200, or 3200000 for WCN7850 HS-UART */
    unsigned cmd_timeout_us;     /* 0 -> default 500000 us */
    unsigned bulk_timeout_us;    /* 0 -> default 2000000 us for bulk TLV/NVM download */
    unsigned resync_attempts;    /* 0 -> default 3 */
    unsigned disable_soc_log;    /* 1 -> send QCA_DISABLE_LOGGING before HCI_RESET */
    unsigned query_board_id;     /* 1 -> send EDL_GET_BID_REQ after rampatch */
    unsigned read_bd_addr;       /* 1 -> send HCI_READ_BD_ADDR after Stage-2 resync */
    unsigned read_local_ver;     /* 1 -> send HCI_READ_LOCAL_VERSION_INFO after Stage-2 */
    unsigned read_le_buf_size;   /* 1 -> send HCI_LE_READ_BUFFER_SIZE after Stage-2 */
    unsigned read_le_features;   /* 1 -> send HCI_LE_READ_LOCAL_SUPPORTED_FEATURES after Stage-2 */
    unsigned enable_ibs_after_resync; /* 1 -> arm bidirectional QCA IBS right after Stage-2 */
    unsigned wcn7850_cc_mode;    /* 1 for WCN3991+/WCN7850 CC responses */
    unsigned pace_every_n_chunks;/* optional flow-control pacing interval (0 = CTS only) */
    unsigned pace_delay_ms;      /* optional pacing pause in ms when pace_every_n_chunks > 0 */
    const uint8_t *rampatch;
    size_t rampatch_len;
    const uint8_t *nvm;
    size_t nvm_len;
    /* Optional post-BID NVM resolver (overrides static cfg->nvm when provided). */
    int (*resolve_nvm)(void *ctx, const char *nvm_name, const uint8_t **out_data, size_t *out_len);
    void *resolve_ctx;
};

struct gbt_qca_state {
    struct gbt_qca_soc_ver ver;
    struct gbt_qca_tlv_patch_info patch_info;
    struct gbt_qca_nvm_info nvm_info;
    struct gbt_qca_dl_stats patch_dl;
    struct gbt_qca_dl_stats nvm_dl;
    struct gbt_hci_local_ver local_ver;
    struct gbt_hci_le_buf_size le_buf_size;
    uint16_t board_id;
    unsigned board_id_valid;
    unsigned baud_switched;
    uint32_t active_baud;
    unsigned stage2_synced;
    unsigned resync_retries;
    size_t   drained_bytes;
    unsigned has_build_info;
    char     build_info[GBT_BUILD_INFO_MAX];
    unsigned has_bdaddr;
    uint8_t  bdaddr[6];
    unsigned has_local_ver;
    unsigned has_le_buf_size;
    unsigned has_le_features;
    uint64_t le_local_features;
    char     rampatch_name[GBT_FW_NAME_MAX];
    char     nvm_name[GBT_FW_NAME_MAX];
    int      error;
};

static inline uint16_t gbt_le16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0]) | ((uint16_t)p[1] << 8));
}

static inline uint32_t gbt_le32(const uint8_t *p)
{
    return ((uint32_t)p[0]) | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void gbt_hci_zero(void *dst, size_t n)
{
    uint8_t *p = (uint8_t *)dst;
    for (size_t i = 0u; i < n; i++) p[i] = 0u;
}

static inline void gbt_hci_copy(uint8_t *dst, const uint8_t *src, size_t n)
{
    for (size_t i = 0u; i < n; i++) dst[i] = src[i];
}

static inline uint8_t gbt_qca_baud_from_rate(uint32_t baud)
{
    switch (baud) {
    case 115200u:  return (uint8_t)GBT_QCA_BAUD_115200;
    case 57600u:   return (uint8_t)GBT_QCA_BAUD_57600;
    case 38400u:   return (uint8_t)GBT_QCA_BAUD_38400;
    case 19200u:   return (uint8_t)GBT_QCA_BAUD_19200;
    case 9600u:    return (uint8_t)GBT_QCA_BAUD_9600;
    case 230400u:  return (uint8_t)GBT_QCA_BAUD_230400;
    case 250000u:  return (uint8_t)GBT_QCA_BAUD_250000;
    case 460800u:  return (uint8_t)GBT_QCA_BAUD_460800;
    case 500000u:  return (uint8_t)GBT_QCA_BAUD_500000;
    case 720000u:  return (uint8_t)GBT_QCA_BAUD_720000;
    case 921600u:  return (uint8_t)GBT_QCA_BAUD_921600;
    case 1000000u: return (uint8_t)GBT_QCA_BAUD_1000000;
    case 1250000u: return (uint8_t)GBT_QCA_BAUD_1250000;
    case 2000000u: return (uint8_t)GBT_QCA_BAUD_2000000;
    case 3000000u: return (uint8_t)GBT_QCA_BAUD_3000000;
    case 4000000u: return (uint8_t)GBT_QCA_BAUD_4000000;
    case 1600000u: return (uint8_t)GBT_QCA_BAUD_1600000;
    case 3200000u: return (uint8_t)GBT_QCA_BAUD_3200000;
    case 3500000u: return (uint8_t)GBT_QCA_BAUD_3500000;
    default:       return (uint8_t)GBT_QCA_BAUD_INVALID;
    }
}

static inline char gbt_hex_digit(unsigned v)
{
    v &= 0x0fu;
    return (char)(v < 10u ? ('0' + v) : ('a' + (v - 10u)));
}

/* Format WCN7850 ("hmt") rampatch & NVM filenames matching Linux btqca.c. */
static inline void gbt_qca_wcn7850_fw_names(uint8_t fw_rom_ver, uint16_t bid,
    char rampatch_out[GBT_FW_NAME_MAX], char nvm_out[GBT_FW_NAME_MAX])
{
    if (rampatch_out) {
        const char p[] = "hmtbtfw";
        size_t n = 0u;
        for (size_t i = 0u; p[i]; i++) rampatch_out[n++] = p[i];
        rampatch_out[n++] = gbt_hex_digit((unsigned)(fw_rom_ver >> 4));
        rampatch_out[n++] = gbt_hex_digit((unsigned)fw_rom_ver);
        rampatch_out[n++] = '.'; rampatch_out[n++] = 't';
        rampatch_out[n++] = 'l'; rampatch_out[n++] = 'v';
        rampatch_out[n] = '\0';
    }
    if (nvm_out) {
        const char p[] = "hmtnv";
        size_t n = 0u;
        for (size_t i = 0u; p[i]; i++) nvm_out[n++] = p[i];
        nvm_out[n++] = gbt_hex_digit((unsigned)(fw_rom_ver >> 4));
        nvm_out[n++] = gbt_hex_digit((unsigned)fw_rom_ver);
        nvm_out[n++] = '.';
        if (bid == 0u) {
            nvm_out[n++] = 'b'; nvm_out[n++] = 'i'; nvm_out[n++] = 'n';
        } else {
            nvm_out[n++] = 'b';
            if (bid & 0xff00u) {
                unsigned started = 0u;
                for (unsigned shift = 12u; ; shift -= 4u) {
                    unsigned nib = ((unsigned)bid >> shift) & 0x0fu;
                    if (nib || started || shift == 0u) {
                        nvm_out[n++] = gbt_hex_digit(nib);
                        started = 1u;
                    }
                    if (shift == 0u) break;
                }
            } else {
                nvm_out[n++] = gbt_hex_digit((unsigned)(bid >> 4));
                nvm_out[n++] = gbt_hex_digit((unsigned)bid);
            }
        }
        nvm_out[n] = '\0';
    }
}

/* Encode an H4 HCI command packet: [0x01, op_lo, op_hi, plen, params...]. */
static inline int gbt_hci_build_cmd(uint16_t opcode, const uint8_t *params,
    size_t plen, uint8_t *out, size_t cap, size_t *out_len)
{
    if (!out || !out_len || plen > 255u || (plen > 0u && !params))
        return GBT_HCI_ARGUMENT;
    size_t total = 4u + plen;
    if (cap < total) return GBT_HCI_BUFFER;
    out[0] = (uint8_t)GBT_H4_CMD;
    out[1] = (uint8_t)(opcode & 0xffu);
    out[2] = (uint8_t)((opcode >> 8) & 0xffu);
    out[3] = (uint8_t)plen;
    if (plen) gbt_hci_copy(out + 4u, params, plen);
    *out_len = total;
    return GBT_HCI_OK;
}

/* Parse a complete H4 HCI event frame from memory: [0x04, evt, plen, payload...]. */
static inline int gbt_hci_parse_evt(const uint8_t *frame, size_t len,
    struct gbt_hci_event *ev)
{
    if (!frame || !ev || len < 3u) return GBT_HCI_ARGUMENT;
    if (frame[0] != (uint8_t)GBT_H4_EVT) return GBT_HCI_PROTOCOL;
    uint8_t plen = frame[2];
    if (len != (size_t)3u + (size_t)plen) return GBT_HCI_PROTOCOL;
    gbt_hci_zero(ev, sizeof(*ev));
    ev->evt_code = frame[1];
    ev->plen = plen;
    if (plen) gbt_hci_copy(ev->payload, frame + 3u, plen);
    return GBT_HCI_OK;
}

static inline void gbt_ibs_reset(struct gbt_ibs_state *ibs, unsigned enabled)
{
    if (!ibs) return;
    gbt_hci_zero(ibs, sizeof(*ibs));
    ibs->enabled = enabled ? 1u : 0u;
}

static inline int gbt_hci_ibs_send_byte(const struct gbt_hci_io *io, uint8_t b,
    unsigned timeout_us)
{
    if (!io || !io->tx) return GBT_HCI_ARGUMENT;
    unsigned to = (timeout_us && timeout_us < 100000u) ? timeout_us : 100000u;
    int tx_err = io->tx(io->context, &b, 1u, to);
    if (tx_err != GBT_HCI_OK)
        return (tx_err == GBT_HCI_TIMEOUT) ? GBT_HCI_TIMEOUT : GBT_HCI_IO;
    if (io->ibs) {
        if (b == (uint8_t)GBT_IBS_WAKE_IND) io->ibs->tx_wake_ind++;
        else if (b == (uint8_t)GBT_IBS_WAKE_ACK) io->ibs->tx_wake_ack++;
    }
    return GBT_HCI_OK;
}

/* Process a single received IBS control byte. When IBS is enabled, immediately
 * answers 0xFD (WAKE_IND) with 0xFC (WAKE_ACK) so WCN7850 releases queued events. */
static inline int gbt_hci_ibs_handle_rx_byte(const struct gbt_hci_io *io, uint8_t b,
    unsigned timeout_us)
{
    if (b == (uint8_t)GBT_IBS_SLEEP_IND) {
        if (io && io->ibs) {
            io->ibs->rx_sleep_ind++;
            io->ibs->peer_tx_asleep = 1u;
            io->ibs->peer_rx_asleep = 1u;
        }
        return 1;
    }
    if (b == (uint8_t)GBT_IBS_WAKE_IND) {
        if (io && io->ibs) {
            io->ibs->rx_wake_ind++;
            io->ibs->peer_tx_asleep = 0u;
            if (io->ibs->enabled && io->tx)
                (void)gbt_hci_ibs_send_byte(io, (uint8_t)GBT_IBS_WAKE_ACK, timeout_us);
        }
        return 1;
    }
    if (b == (uint8_t)GBT_IBS_WAKE_ACK) {
        if (io && io->ibs) {
            io->ibs->rx_wake_ack++;
            io->ibs->peer_rx_asleep = 0u;
        }
        return 1;
    }
    return 0;
}

/* Non-blocking pre-TX IBS inspection: consumes sitting 0xFE/0xFD/0xFC bytes from
 * RX FIFO (replying 0xFC once to any burst of 0xFD) and pushes back non-IBS bytes
 * (e.g. 0x04 H4 event start) via rx_unget so H4 framing is never disturbed. */
static inline void gbt_hci_ibs_drain_pending_rx(const struct gbt_hci_io *io,
    unsigned timeout_us)
{
    if (!io || !io->ibs || !io->ibs->enabled || !io->rx_poll_nb || !io->rx_unget) return;
    unsigned wake_ack_sent = 0u;
    for (unsigned i = 0u; i < 256u; i++) {
        uint8_t b = 0u;
        size_t got = 0u;
        int err = io->rx_poll_nb(io->context, &b, 1u, &got);
        if (err != GBT_HCI_OK || got == 0u) break;
        if (b == (uint8_t)GBT_IBS_WAKE_IND) {
            io->ibs->rx_wake_ind++;
            io->ibs->peer_tx_asleep = 0u;
            if (!wake_ack_sent && io->tx) {
                (void)gbt_hci_ibs_send_byte(io, (uint8_t)GBT_IBS_WAKE_ACK, timeout_us);
                wake_ack_sent = 1u;
            }
            continue;
        }
        if (gbt_hci_ibs_handle_rx_byte(io, b, timeout_us)) {
            if (b == (uint8_t)GBT_IBS_SLEEP_IND) wake_ack_sent = 0u;
            continue;
        }
        (void)io->rx_unget(io->context, b);
        if (b == (uint8_t)GBT_H4_EVT) {
            io->ibs->peer_tx_asleep = 0u;
            io->ibs->peer_rx_asleep = 0u;
        }
        break;
    }
}

/* Host -> SoC IBS wake handshake: send 0xFD and await 0xFC with bounded retry,
 * handling simultaneous 0xFD collisions, stale 0xFE, and unsolicited 0x04 events. */
static inline int gbt_hci_ibs_wake_tx(const struct gbt_hci_io *io, unsigned timeout_us)
{
    if (!io || !io->ibs || !io->ibs->enabled || !io->tx || !io->rx_exact)
        return GBT_HCI_OK;
    unsigned wait_us = (timeout_us && timeout_us < 100000u) ? (timeout_us / 2u) : 50000u;
    if (wait_us < 1000u) wait_us = 1000u;

    for (unsigned attempt = 0u; attempt < 2u; attempt++) {
        if (attempt > 0u) io->ibs->wake_retries++;
        int terr = gbt_hci_ibs_send_byte(io, (uint8_t)GBT_IBS_WAKE_IND, wait_us);
        if (terr != GBT_HCI_OK) return terr;

        for (unsigned step = 0u; step < 32u; step++) {
            uint8_t b = 0u;
            int rerr = io->rx_exact(io->context, &b, 1u, wait_us);
            if (rerr == GBT_HCI_TIMEOUT) break;
            if (rerr != GBT_HCI_OK) return GBT_HCI_IO;
            if (b == (uint8_t)GBT_IBS_WAKE_ACK) {
                io->ibs->rx_wake_ack++;
                io->ibs->peer_rx_asleep = 0u;
                return GBT_HCI_OK;
            }
            if (b == (uint8_t)GBT_IBS_WAKE_IND) {
                io->ibs->rx_wake_ind++;
                io->ibs->peer_tx_asleep = 0u;
                (void)gbt_hci_ibs_send_byte(io, (uint8_t)GBT_IBS_WAKE_ACK, wait_us);
                continue;
            }
            if (b == (uint8_t)GBT_IBS_SLEEP_IND) {
                io->ibs->rx_sleep_ind++;
                io->ibs->peer_tx_asleep = 1u;
                continue;
            }
            if (io->rx_unget) (void)io->rx_unget(io->context, b);
            io->ibs->peer_rx_asleep = 0u;
            return GBT_HCI_OK;
        }
    }
    io->ibs->wake_timeouts++;
    io->ibs->peer_rx_asleep = 0u;
    return GBT_HCI_OK;
}

static inline int gbt_hci_ibs_prepare_tx(const struct gbt_hci_io *io,
    unsigned force_wake, unsigned timeout_us)
{
    if (!io || !io->ibs || !io->ibs->enabled) return GBT_HCI_OK;
    gbt_hci_ibs_drain_pending_rx(io, timeout_us);
    if (force_wake || io->ibs->peer_rx_asleep)
        return gbt_hci_ibs_wake_tx(io, timeout_us);
    return GBT_HCI_OK;
}

/* Receive one H4 HCI event over transport, handling IBS bytes and optional stray bytes. */
static inline int gbt_hci_recv_event(const struct gbt_hci_io *io,
    struct gbt_hci_event *ev, unsigned timeout_us, unsigned max_stray_skip)
{
    if (!io || !ev || !io->rx_exact) return GBT_HCI_ARGUMENT;
    gbt_hci_zero(ev, sizeof(*ev));
    unsigned max_prefix = 256u + max_stray_skip;

    for (unsigned i = 0u; i < max_prefix; i++) {
        uint8_t b = 0u;
        int err = io->rx_exact(io->context, &b, 1u, timeout_us);
        if (err != GBT_HCI_OK) return (err == GBT_HCI_TIMEOUT) ? GBT_HCI_TIMEOUT : GBT_HCI_IO;
        if (b == (uint8_t)GBT_H4_EVT) {
            uint8_t hdr[2];
            err = io->rx_exact(io->context, hdr, 2u, timeout_us);
            if (err != GBT_HCI_OK) return (err == GBT_HCI_TIMEOUT) ? GBT_HCI_TIMEOUT : GBT_HCI_IO;
            ev->evt_code = hdr[0];
            ev->plen = hdr[1];
            if (ev->plen > 0u) {
                err = io->rx_exact(io->context, ev->payload, ev->plen, timeout_us);
                if (err != GBT_HCI_OK) return (err == GBT_HCI_TIMEOUT) ? GBT_HCI_TIMEOUT : GBT_HCI_IO;
            }
            return GBT_HCI_OK;
        }
        if (gbt_hci_ibs_handle_rx_byte(io, b, timeout_us)) {
            ev->ibs_skipped++;
            continue;
        }
        if (ev->stray_skipped < max_stray_skip) {
            ev->stray_skipped++;
            continue;
        }
        if (io->ibs) {
            io->ibs->last_unexpected = b;
            io->ibs->has_unexpected = 1u;
        }
        return GBT_HCI_PROTOCOL;
    }
    return GBT_HCI_RESYNC;
}

static inline int gbt_hci_send_cmd(const struct gbt_hci_io *io, uint16_t opcode,
    const uint8_t *params, size_t plen, unsigned timeout_us)
{
    if (!io || !io->tx) return GBT_HCI_ARGUMENT;
    int werr = gbt_hci_ibs_prepare_tx(io, 0u, timeout_us);
    if (werr != GBT_HCI_OK) return werr;
    uint8_t frame[GBT_H4_MAX_CMD_FRAME];
    size_t flen = 0u;
    int err = gbt_hci_build_cmd(opcode, params, plen, frame, sizeof(frame), &flen);
    if (err != GBT_HCI_OK) return err;
    int tx_err = io->tx(io->context, frame, flen, timeout_us);
    if (tx_err == GBT_HCI_OK) return GBT_HCI_OK;
    return (tx_err == GBT_HCI_TIMEOUT) ? GBT_HCI_TIMEOUT : GBT_HCI_IO;
}

/* Send an HCI command and await matching Command Complete (0x0E) or VSE (0xFF),
 * skipping up to max_skip_events intervening async events (e.g. LE Meta during scan stop).
 * When IBS is enabled, performs 1 bounded forced-wake retry on initial RX timeout. */
static inline int gbt_hci_cmd_sync_ex(const struct gbt_hci_io *io, uint16_t opcode,
    const uint8_t *params, size_t plen, uint8_t expected_evt,
    struct gbt_hci_event *ev, unsigned timeout_us, unsigned max_stray_skip,
    unsigned max_skip_events)
{
    if (!io || !ev) return GBT_HCI_ARGUMENT;
    if (max_skip_events == 0u) max_skip_events = 4u;
    unsigned max_passes = (io->ibs && io->ibs->enabled) ? 2u : 1u;
    int last_err = GBT_HCI_TIMEOUT;

    for (unsigned pass = 0u; pass < max_passes; pass++) {
        if (pass > 0u && io->ibs && io->ibs->enabled) {
            io->ibs->cmd_wake_retries++;
            int werr = gbt_hci_ibs_prepare_tx(io, 1u, timeout_us);
            if (werr != GBT_HCI_OK) return werr;
        }
        int err = gbt_hci_send_cmd(io, opcode, params, plen, timeout_us);
        if (err != GBT_HCI_OK) return err;

        unsigned timed_out = 0u;
        for (unsigned attempt = 0u; attempt < max_skip_events; attempt++) {
            err = gbt_hci_recv_event(io, ev, timeout_us, attempt == 0u ? max_stray_skip : 0u);
            if (err != GBT_HCI_OK) {
                if (err == GBT_HCI_TIMEOUT) {
                    timed_out = 1u;
                    last_err = err;
                    break;
                }
                return err;
            }
            if (expected_evt == (uint8_t)GBT_HCI_EVT_CMD_COMPLETE &&
                ev->evt_code == (uint8_t)GBT_HCI_EVT_CMD_COMPLETE) {
                if (ev->plen < 3u) return GBT_HCI_PROTOCOL;
                if (gbt_le16(ev->payload + 1u) != opcode) continue;
                return GBT_HCI_OK;
            }
            if (expected_evt == (uint8_t)GBT_HCI_EVT_VENDOR &&
                ev->evt_code == (uint8_t)GBT_HCI_EVT_VENDOR) {
                return GBT_HCI_OK;
            }
            if (ev->evt_code == (uint8_t)GBT_HCI_EVT_CMD_STATUS && ev->plen >= 4u &&
                gbt_le16(ev->payload + 2u) == opcode) {
                if (expected_evt == (uint8_t)GBT_HCI_EVT_CMD_STATUS)
                    return GBT_HCI_OK;
                if (ev->payload[0] != GBT_HCI_STATUS_OK) return GBT_HCI_STATUS;
                continue;
            }
            if (ev->evt_code == (uint8_t)GBT_HCI_EVT_HW_ERROR) return GBT_HCI_IO;
        }
        if (!timed_out) return GBT_HCI_PROTOCOL;
    }
    return last_err;
}

/* Send an HCI command and await matching Command Complete (expected_evt=0x0E) or VSE (0xFF). */
static inline int gbt_hci_cmd_sync(const struct gbt_hci_io *io, uint16_t opcode,
    const uint8_t *params, size_t plen, uint8_t expected_evt,
    struct gbt_hci_event *ev, unsigned timeout_us, unsigned max_stray_skip)
{
    return gbt_hci_cmd_sync_ex(io, opcode, params, plen, expected_evt, ev,
                               timeout_us, max_stray_skip, 4u);
}

/* Standard HCI_RESET (0x0C03). */
static inline int gbt_hci_reset(const struct gbt_hci_io *io, unsigned timeout_us,
    unsigned max_stray_skip)
{
    struct gbt_hci_event ev;
    int err = gbt_hci_cmd_sync(io, GBT_HCI_OP_RESET, NULL, 0u,
                               (uint8_t)GBT_HCI_EVT_CMD_COMPLETE, &ev,
                               timeout_us, max_stray_skip);
    if (err != GBT_HCI_OK) return err;
    if (ev.plen < 4u) return GBT_HCI_PROTOCOL;
    return ev.payload[3] == GBT_HCI_STATUS_OK ? GBT_HCI_OK : GBT_HCI_STATUS;
}

/* Standard HCI_READ_BD_ADDR (0x1009). */
static inline int gbt_hci_read_bd_addr(const struct gbt_hci_io *io,
    uint8_t out_bdaddr[6], unsigned timeout_us)
{
    if (!io || !out_bdaddr) return GBT_HCI_ARGUMENT;
    struct gbt_hci_event ev;
    int err = gbt_hci_cmd_sync(io, GBT_HCI_OP_READ_BD_ADDR, NULL, 0u,
                               (uint8_t)GBT_HCI_EVT_CMD_COMPLETE, &ev, timeout_us, 0u);
    if (err != GBT_HCI_OK) return err;
    if (ev.plen < 10u) return GBT_HCI_PROTOCOL;
    if (ev.payload[3] != GBT_HCI_STATUS_OK) return GBT_HCI_STATUS;
    gbt_hci_copy(out_bdaddr, ev.payload + 4u, 6u);
    return GBT_HCI_OK;
}

/* Standard HCI_READ_LOCAL_VERSION_INFO (0x1001). */
static inline int gbt_hci_read_local_version(const struct gbt_hci_io *io,
    struct gbt_hci_local_ver *out, unsigned timeout_us)
{
    if (!io || !out) return GBT_HCI_ARGUMENT;
    gbt_hci_zero(out, sizeof(*out));
    struct gbt_hci_event ev;
    int err = gbt_hci_cmd_sync(io, GBT_HCI_OP_READ_LOCAL_VER, NULL, 0u,
                               (uint8_t)GBT_HCI_EVT_CMD_COMPLETE, &ev, timeout_us, 0u);
    if (err != GBT_HCI_OK) return err;
    if (ev.plen < 12u) return GBT_HCI_PROTOCOL;
    if (ev.payload[3] != GBT_HCI_STATUS_OK) return GBT_HCI_STATUS;
    out->hci_ver = ev.payload[4];
    out->hci_subver = gbt_le16(ev.payload + 5u);
    out->lmp_ver = ev.payload[7];
    out->manufacturer = gbt_le16(ev.payload + 8u);
    out->lmp_subver = gbt_le16(ev.payload + 10u);
    return GBT_HCI_OK;
}

/* Standard HCI_LE_READ_BUFFER_SIZE (0x2002). */
static inline int gbt_hci_le_read_buffer_size(const struct gbt_hci_io *io,
    struct gbt_hci_le_buf_size *out, unsigned timeout_us)
{
    if (!io || !out) return GBT_HCI_ARGUMENT;
    gbt_hci_zero(out, sizeof(*out));
    struct gbt_hci_event ev;
    int err = gbt_hci_cmd_sync(io, GBT_HCI_OP_LE_READ_BUF_SIZE, NULL, 0u,
                               (uint8_t)GBT_HCI_EVT_CMD_COMPLETE, &ev, timeout_us, 0u);
    if (err != GBT_HCI_OK) return err;
    if (ev.plen < 7u) return GBT_HCI_PROTOCOL;
    if (ev.payload[3] != GBT_HCI_STATUS_OK) return GBT_HCI_STATUS;
    out->acl_pkt_len = gbt_le16(ev.payload + 4u);
    out->total_acl_pkts = ev.payload[6];
    return GBT_HCI_OK;
}

/* Standard HCI_LE_READ_LOCAL_SUPPORTED_FEATURES (0x2003). */
static inline int gbt_hci_le_read_local_features(const struct gbt_hci_io *io,
    uint64_t *out_features, unsigned timeout_us)
{
    if (!io || !out_features) return GBT_HCI_ARGUMENT;
    *out_features = 0ULL;
    struct gbt_hci_event ev;
    int err = gbt_hci_cmd_sync(io, GBT_HCI_OP_LE_READ_LOCAL_FEAT, NULL, 0u,
                               (uint8_t)GBT_HCI_EVT_CMD_COMPLETE, &ev, timeout_us, 0u);
    if (err != GBT_HCI_OK) return err;
    if (ev.plen < 12u) return GBT_HCI_PROTOCOL;
    if (ev.payload[3] != GBT_HCI_STATUS_OK) return GBT_HCI_STATUS;
    uint64_t f = 0ULL;
    for (unsigned i = 0u; i < 8u; i++)
        f |= ((uint64_t)ev.payload[4u + i]) << (i * 8u);
    *out_features = f;
    return GBT_HCI_OK;
}

/* Standard HCI_SET_EVENT_MASK (0x0C01) - must set bit 61 (LE Meta Event) for BLE scans. */
static inline int gbt_hci_set_event_mask(const struct gbt_hci_io *io,
    const uint8_t mask[8], unsigned timeout_us)
{
    if (!io || !mask) return GBT_HCI_ARGUMENT;
    struct gbt_hci_event ev;
    int err = gbt_hci_cmd_sync(io, GBT_HCI_OP_SET_EVENT_MASK, mask, 8u,
                               (uint8_t)GBT_HCI_EVT_CMD_COMPLETE, &ev, timeout_us, 0u);
    if (err != GBT_HCI_OK) return err;
    if (ev.plen < 4u) return GBT_HCI_PROTOCOL;
    return ev.payload[3] == GBT_HCI_STATUS_OK ? GBT_HCI_OK : GBT_HCI_STATUS;
}

/* Standard HCI_LE_SET_EVENT_MASK (0x2001). */
static inline int gbt_hci_le_set_event_mask(const struct gbt_hci_io *io,
    const uint8_t mask[8], unsigned timeout_us)
{
    if (!io || !mask) return GBT_HCI_ARGUMENT;
    struct gbt_hci_event ev;
    int err = gbt_hci_cmd_sync(io, GBT_HCI_OP_LE_SET_EVT_MASK, mask, 8u,
                               (uint8_t)GBT_HCI_EVT_CMD_COMPLETE, &ev, timeout_us, 0u);
    if (err != GBT_HCI_OK) return err;
    if (ev.plen < 4u) return GBT_HCI_PROTOCOL;
    return ev.payload[3] == GBT_HCI_STATUS_OK ? GBT_HCI_OK : GBT_HCI_STATUS;
}

/* Standard HCI_LE_SET_SCAN_PARAMETERS (0x200B) with optional raw HCI status output. */
static inline int gbt_hci_le_set_scan_params_st(const struct gbt_hci_io *io,
    uint8_t scan_type, uint16_t interval, uint16_t window,
    uint8_t own_addr_type, uint8_t filter_policy, unsigned timeout_us,
    uint8_t *out_status)
{
    if (out_status) *out_status = GBT_HCI_STATUS_OK;
    if (!io || scan_type > 1u || interval < 0x0004u || window < 0x0004u || window > interval)
        return GBT_HCI_ARGUMENT;
    uint8_t params[7];
    params[0] = scan_type;
    params[1] = (uint8_t)(interval & 0xffu);
    params[2] = (uint8_t)((interval >> 8) & 0xffu);
    params[3] = (uint8_t)(window & 0xffu);
    params[4] = (uint8_t)((window >> 8) & 0xffu);
    params[5] = own_addr_type;
    params[6] = filter_policy;
    struct gbt_hci_event ev;
    int err = gbt_hci_cmd_sync(io, GBT_HCI_OP_LE_SET_SCAN_PARAM, params, sizeof(params),
                               (uint8_t)GBT_HCI_EVT_CMD_COMPLETE, &ev, timeout_us, 0u);
    if (err != GBT_HCI_OK) return err;
    if (ev.plen < 4u) return GBT_HCI_PROTOCOL;
    if (out_status) *out_status = ev.payload[3];
    return ev.payload[3] == GBT_HCI_STATUS_OK ? GBT_HCI_OK : GBT_HCI_STATUS;
}

/* Standard HCI_LE_SET_SCAN_PARAMETERS (0x200B). scan_type=0 is passive (zero RF TX). */
static inline int gbt_hci_le_set_scan_params(const struct gbt_hci_io *io,
    uint8_t scan_type, uint16_t interval, uint16_t window,
    uint8_t own_addr_type, uint8_t filter_policy, unsigned timeout_us)
{
    return gbt_hci_le_set_scan_params_st(io, scan_type, interval, window,
                                         own_addr_type, filter_policy, timeout_us, NULL);
}

/* Standard HCI_LE_SET_SCAN_ENABLE (0x200C); skips up to 64 queued LE Meta events on stop. */
static inline int gbt_hci_le_set_scan_enable(const struct gbt_hci_io *io,
    uint8_t enable, uint8_t filter_duplicates, unsigned timeout_us)
{
    if (!io || enable > 1u || filter_duplicates > 1u) return GBT_HCI_ARGUMENT;
    uint8_t params[2] = { enable, filter_duplicates };
    struct gbt_hci_event ev;
    int err = gbt_hci_cmd_sync_ex(io, GBT_HCI_OP_LE_SET_SCAN_EN, params, sizeof(params),
                                  (uint8_t)GBT_HCI_EVT_CMD_COMPLETE, &ev, timeout_us,
                                  0u, enable ? 8u : 64u);
    if (err != GBT_HCI_OK) return err;
    if (ev.plen < 4u) return GBT_HCI_PROTOCOL;
    return ev.payload[3] == GBT_HCI_STATUS_OK ? GBT_HCI_OK : GBT_HCI_STATUS;
}

/* BT 5.0+ HCI_LE_SET_EXTENDED_SCAN_PARAMETERS (0x2041) for LE 1M and/or Coded PHY. */
static inline int gbt_hci_le_set_ext_scan_params(const struct gbt_hci_io *io,
    uint8_t own_addr_type, uint8_t filter_policy, uint8_t scanning_phys,
    uint8_t scan_type, uint16_t interval, uint16_t window,
    unsigned timeout_us, uint8_t *out_status)
{
    if (out_status) *out_status = GBT_HCI_STATUS_OK;
    if (!io || scan_type > 1u || interval < 0x0004u || window < 0x0004u || window > interval)
        return GBT_HCI_ARGUMENT;
    uint8_t phys = (uint8_t)(scanning_phys & (GBT_BLE_PHY_1M_BIT | GBT_BLE_PHY_CODED_BIT));
    if (phys == 0u || phys != scanning_phys) return GBT_HCI_ARGUMENT;

    uint8_t params[13]; /* 3-byte header + up to 2 x 5-byte PHY parameter blocks */
    size_t plen = 3u;
    params[0] = own_addr_type;
    params[1] = filter_policy;
    params[2] = phys;
    if (phys & (uint8_t)GBT_BLE_PHY_1M_BIT) {
        params[plen++] = scan_type;
        params[plen++] = (uint8_t)(interval & 0xffu);
        params[plen++] = (uint8_t)((interval >> 8) & 0xffu);
        params[plen++] = (uint8_t)(window & 0xffu);
        params[plen++] = (uint8_t)((window >> 8) & 0xffu);
    }
    if (phys & (uint8_t)GBT_BLE_PHY_CODED_BIT) {
        params[plen++] = scan_type;
        params[plen++] = (uint8_t)(interval & 0xffu);
        params[plen++] = (uint8_t)((interval >> 8) & 0xffu);
        params[plen++] = (uint8_t)(window & 0xffu);
        params[plen++] = (uint8_t)((window >> 8) & 0xffu);
    }

    struct gbt_hci_event ev;
    int err = gbt_hci_cmd_sync(io, GBT_HCI_OP_LE_SET_EXT_SCAN_P, params, plen,
                               (uint8_t)GBT_HCI_EVT_CMD_COMPLETE, &ev, timeout_us, 0u);
    if (err != GBT_HCI_OK) return err;
    if (ev.plen < 4u) return GBT_HCI_PROTOCOL;
    if (out_status) *out_status = ev.payload[3];
    return ev.payload[3] == GBT_HCI_STATUS_OK ? GBT_HCI_OK : GBT_HCI_STATUS;
}

/* BT 5.0+ HCI_LE_SET_EXTENDED_SCAN_ENABLE (0x2042); skips up to 64 LE Meta events on stop. */
static inline int gbt_hci_le_set_ext_scan_enable(const struct gbt_hci_io *io,
    uint8_t enable, uint8_t filter_duplicates, uint16_t duration, uint16_t period,
    unsigned timeout_us, uint8_t *out_status)
{
    if (out_status) *out_status = GBT_HCI_STATUS_OK;
    if (!io || enable > 1u || filter_duplicates > 3u) return GBT_HCI_ARGUMENT;
    uint8_t params[6];
    params[0] = enable;
    params[1] = filter_duplicates;
    params[2] = (uint8_t)(duration & 0xffu);
    params[3] = (uint8_t)((duration >> 8) & 0xffu);
    params[4] = (uint8_t)(period & 0xffu);
    params[5] = (uint8_t)((period >> 8) & 0xffu);
    struct gbt_hci_event ev;
    int err = gbt_hci_cmd_sync_ex(io, GBT_HCI_OP_LE_SET_EXT_SCAN_EN, params, sizeof(params),
                                  (uint8_t)GBT_HCI_EVT_CMD_COMPLETE, &ev, timeout_us,
                                  0u, enable ? 8u : 64u);
    if (err != GBT_HCI_OK) return err;
    if (ev.plen < 4u) return GBT_HCI_PROTOCOL;
    if (out_status) *out_status = ev.payload[3];
    return ev.payload[3] == GBT_HCI_STATUS_OK ? GBT_HCI_OK : GBT_HCI_STATUS;
}

/* Classic BR/EDR HCI_WRITE_INQUIRY_MODE (0x0C45): 0=std, 1=RSSI, 2=RSSI/EIR. */
static inline int gbt_hci_write_inquiry_mode(const struct gbt_hci_io *io,
    uint8_t mode, unsigned timeout_us, uint8_t *out_status)
{
    if (out_status) *out_status = GBT_HCI_STATUS_OK;
    if (!io || mode > 2u) return GBT_HCI_ARGUMENT;
    struct gbt_hci_event ev;
    int err = gbt_hci_cmd_sync(io, GBT_HCI_OP_WRITE_INQ_MODE, &mode, 1u,
                               (uint8_t)GBT_HCI_EVT_CMD_COMPLETE, &ev, timeout_us, 0u);
    if (err != GBT_HCI_OK) return err;
    if (ev.plen < 4u) return GBT_HCI_PROTOCOL;
    if (out_status) *out_status = ev.payload[3];
    return ev.payload[3] == GBT_HCI_STATUS_OK ? GBT_HCI_OK : GBT_HCI_STATUS;
}

/* Classic BR/EDR HCI_INQUIRY (0x0401) using GIAC LAP 0x9E8B33; awaits Command Status (0x0F). */
static inline int gbt_hci_inquiry_start(const struct gbt_hci_io *io,
    uint8_t inq_length, uint8_t max_responses, unsigned timeout_us, uint8_t *out_status)
{
    if (out_status) *out_status = GBT_HCI_STATUS_OK;
    if (!io || inq_length < 1u || inq_length > 0x30u) return GBT_HCI_ARGUMENT;
    uint8_t params[5] = { 0x33u, 0x8bu, 0x9eu, inq_length, max_responses };
    struct gbt_hci_event ev;
    int err = gbt_hci_cmd_sync(io, GBT_HCI_OP_INQUIRY, params, sizeof(params),
                               (uint8_t)GBT_HCI_EVT_CMD_STATUS, &ev, timeout_us, 0u);
    if (err != GBT_HCI_OK) return err;
    if (ev.plen < 4u) return GBT_HCI_PROTOCOL;
    if (out_status) *out_status = ev.payload[0];
    return ev.payload[0] == GBT_HCI_STATUS_OK ? GBT_HCI_OK : GBT_HCI_STATUS;
}

/* Classic BR/EDR HCI_INQUIRY_CANCEL (0x0402); skips up to 64 queued inquiry events. */
static inline int gbt_hci_inquiry_cancel(const struct gbt_hci_io *io,
    unsigned timeout_us, uint8_t *out_status)
{
    if (out_status) *out_status = GBT_HCI_STATUS_OK;
    if (!io) return GBT_HCI_ARGUMENT;
    struct gbt_hci_event ev;
    int err = gbt_hci_cmd_sync_ex(io, GBT_HCI_OP_INQUIRY_CANCEL, NULL, 0u,
                                  (uint8_t)GBT_HCI_EVT_CMD_COMPLETE, &ev, timeout_us,
                                  0u, 64u);
    if (err != GBT_HCI_OK) return err;
    if (ev.plen < 4u) return GBT_HCI_PROTOCOL;
    if (out_status) *out_status = ev.payload[3];
    return ev.payload[3] == GBT_HCI_STATUS_OK ? GBT_HCI_OK : GBT_HCI_STATUS;
}

/* Shared IBS-aware 5 ms quiet drain used after scan disable or inquiry completion. */
static inline void gbt_hci_quiet_drain(const struct gbt_hci_io *io, unsigned cmd_timeout_us)
{
    if (!io) return;
    if (io->ibs && io->ibs->enabled && io->rx_exact) {
        for (unsigned d = 0u; d < 512u; d++) {
            uint8_t b = 0u;
            int derr = io->rx_exact(io->context, &b, 1u, 5000u);
            if (derr != GBT_HCI_OK) break;
            (void)gbt_hci_ibs_handle_rx_byte(io, b, cmd_timeout_us);
        }
    } else if (io->drain_rx) {
        size_t drained = 0u;
        (void)io->drain_rx(io->context, 512u, 5000u, &drained);
    }
}

static inline void gbt_ble_extract_ad(const uint8_t *ad, size_t ad_len,
    struct gbt_ble_adv_dev *d)
{
    size_t pos = 0u;
    while (pos < ad_len) {
        uint8_t flen = ad[pos];
        if (flen == 0u) break;
        if ((size_t)flen > (ad_len - pos - 1u)) break;
        uint8_t ftype = ad[pos + 1u];
        if (ftype == (uint8_t)GBT_BLE_AD_FLAGS && flen >= 2u && !d->has_flags) {
            d->ad_flags = ad[pos + 2u];
            d->has_flags = 1u;
        } else if (ftype == (uint8_t)GBT_BLE_AD_TX_POWER && flen >= 2u && !d->has_tx_power) {
            d->tx_power = (int8_t)ad[pos + 2u];
            d->has_tx_power = 1u;
        } else if (ftype == (uint8_t)GBT_BLE_AD_MFG_DATA && flen >= 3u && !d->has_mfg) {
            d->mfg_company_id = gbt_le16(ad + pos + 2u);
            d->has_mfg = 1u;
        } else if ((ftype == (uint8_t)GBT_BLE_AD_SHORT_NAME ||
                    ftype == (uint8_t)GBT_BLE_AD_COMPLETE_NAME) && flen > 1u) {
            unsigned is_complete = (ftype == (uint8_t)GBT_BLE_AD_COMPLETE_NAME) ? 1u : 0u;
            if (!d->has_name || (is_complete && !d->name_complete)) {
                size_t nlen = (size_t)(flen - 1u);
                if (nlen >= GBT_BLE_NAME_MAX) nlen = GBT_BLE_NAME_MAX - 1u;
                for (size_t i = 0u; i < nlen; i++) {
                    uint8_t c = ad[pos + 2u + i];
                    d->name[i] = (c >= 0x20u && c <= 0x7eu) ? (char)c : '?';
                }
                d->name[nlen] = '\0';
                d->has_name = 1u;
                if (is_complete) d->name_complete = 1u;
            }
        }
        pos += 1u + (size_t)flen;
    }
}

static inline void gbt_ble_extract_name(const uint8_t *ad, size_t ad_len,
    char out_name[GBT_BLE_NAME_MAX], uint8_t *out_has_name)
{
    size_t pos = 0u;
    while (pos < ad_len) {
        uint8_t flen = ad[pos];
        if (flen == 0u) break;
        if ((size_t)flen > (ad_len - pos - 1u)) break;
        uint8_t ftype = ad[pos + 1u];
        if ((ftype == 0x08u || ftype == 0x09u) && flen > 1u) {
            size_t nlen = (size_t)(flen - 1u);
            if (nlen >= GBT_BLE_NAME_MAX) nlen = GBT_BLE_NAME_MAX - 1u;
            for (size_t i = 0u; i < nlen; i++) {
                uint8_t c = ad[pos + 2u + i];
                out_name[i] = (c >= 0x20u && c <= 0x7eu) ? (char)c : '?';
            }
            out_name[nlen] = '\0';
            *out_has_name = 1u;
            if (ftype == 0x09u) return; /* Complete Local Name takes priority */
        }
        pos += 1u + (size_t)flen;
    }
}

struct gbt_ble_adv_meta {
    uint16_t ext_event_type;
    uint8_t  is_extended;
    uint8_t  primary_phy;
    uint8_t  secondary_phy;
    uint8_t  adv_sid;
    int8_t   tx_power;
    uint8_t  has_tx_power;
};

static inline void gbt_ble_record_device_meta(struct gbt_ble_scan_result *res,
    uint8_t event_type, uint8_t addr_type, const uint8_t addr[6],
    int8_t rssi, const struct gbt_ble_adv_meta *meta,
    const uint8_t *ad, size_t ad_len)
{
    res->total_reports++;
    if (meta && meta->is_extended && !(meta->ext_event_type & (uint16_t)GBT_BLE_EXT_EVT_LEGACY_BIT))
        res->ext_pdu_reports++;
    else
        res->legacy_pdu_reports++;

    for (unsigned i = 0u; i < res->unique_count; i++) {
        struct gbt_ble_adv_dev *d = &res->devs[i];
        unsigned same = (d->addr_type == addr_type);
        for (unsigned k = 0u; same && k < 6u; k++) {
            if (d->addr[k] != addr[k]) same = 0u;
        }
        if (same) {
            d->last_rssi = rssi;
            d->event_type = event_type;
            d->seen_count++;
            if (meta && meta->is_extended) {
                d->is_extended = 1u;
                d->ext_event_type = meta->ext_event_type;
                if (meta->primary_phy) d->primary_phy = meta->primary_phy;
                if (meta->secondary_phy) d->secondary_phy = meta->secondary_phy;
                if (meta->adv_sid != 0xffu) d->adv_sid = meta->adv_sid;
                if (meta->has_tx_power) {
                    d->tx_power = meta->tx_power;
                    d->has_tx_power = 1u;
                }
            }
            if (ad && ad_len)
                gbt_ble_extract_ad(ad, ad_len, d);
            return;
        }
    }
    if (res->unique_count < GBT_BLE_SCAN_MAX_DEVS) {
        struct gbt_ble_adv_dev *d = &res->devs[res->unique_count++];
        gbt_hci_zero(d, sizeof(*d));
        gbt_hci_copy(d->addr, addr, 6u);
        d->addr_type = addr_type;
        d->event_type = event_type;
        d->ext_event_type = meta ? meta->ext_event_type : (uint16_t)event_type;
        d->last_rssi = rssi;
        d->tx_power = meta ? meta->tx_power : (int8_t)127;
        d->has_tx_power = meta ? meta->has_tx_power : 0u;
        d->is_extended = meta ? meta->is_extended : 0u;
        d->primary_phy = meta ? meta->primary_phy : 1u;
        d->secondary_phy = meta ? meta->secondary_phy : 0u;
        d->adv_sid = meta ? meta->adv_sid : 0xffu;
        d->seen_count = 1u;
        if (ad && ad_len)
            gbt_ble_extract_ad(ad, ad_len, d);
    }
}

static inline void gbt_ble_record_device(struct gbt_ble_scan_result *res,
    uint8_t event_type, uint8_t addr_type, const uint8_t addr[6],
    int8_t rssi, const uint8_t *ad, size_t ad_len)
{
    struct gbt_ble_adv_meta m;
    gbt_hci_zero(&m, sizeof(m));
    m.ext_event_type = (uint16_t)event_type;
    m.primary_phy = 1u;
    m.adv_sid = 0xffu;
    m.tx_power = (int8_t)127;
    gbt_ble_record_device_meta(res, event_type, addr_type, addr, rssi, &m, ad, ad_len);
}

/* Overflow-safe parser for LE Meta Event (0x3E) legacy (0x02) & extended (0x0D) adv reports. */
static inline int gbt_hci_parse_le_adv_report(const struct gbt_hci_event *ev,
    struct gbt_ble_scan_result *res)
{
    if (!ev || !res || ev->evt_code != (uint8_t)GBT_HCI_EVT_LE_META || ev->plen < 2u)
        return GBT_HCI_PROTOCOL;
    uint8_t sub = ev->payload[0];
    uint8_t num = ev->payload[1];
    size_t pos = 2u;
    size_t plen = (size_t)ev->plen;

    if (sub == (uint8_t)GBT_LE_SUBEVT_ADV_REPORT) {
        for (unsigned r = 0u; r < (unsigned)num; r++) {
            if (plen - pos < 10u) { res->invalid_events++; return GBT_HCI_PROTOCOL; }
            uint8_t evt_type = ev->payload[pos + 0u];
            uint8_t addr_type = ev->payload[pos + 1u];
            const uint8_t *addr = ev->payload + pos + 2u;
            uint8_t dlen = ev->payload[pos + 8u];
            if ((size_t)dlen > (plen - pos - 10u)) { res->invalid_events++; return GBT_HCI_PROTOCOL; }
            int8_t rssi = (int8_t)ev->payload[pos + 9u + (size_t)dlen];
            gbt_ble_record_device(res, evt_type, addr_type, addr, rssi,
                                  ev->payload + pos + 9u, (size_t)dlen);
            pos += 10u + (size_t)dlen;
        }
        return GBT_HCI_OK;
    }
    if (sub == (uint8_t)GBT_LE_SUBEVT_EXT_ADV_REPORT) {
        for (unsigned r = 0u; r < (unsigned)num; r++) {
            if (plen - pos < 24u) { res->invalid_events++; return GBT_HCI_PROTOCOL; }
            uint16_t ext_evt_type = gbt_le16(ev->payload + pos + 0u);
            uint8_t evt_type = ev->payload[pos + 0u];
            uint8_t addr_type = ev->payload[pos + 2u];
            const uint8_t *addr = ev->payload + pos + 3u;
            struct gbt_ble_adv_meta meta;
            meta.ext_event_type = ext_evt_type;
            meta.is_extended = 1u;
            meta.primary_phy = ev->payload[pos + 9u];
            meta.secondary_phy = ev->payload[pos + 10u];
            meta.adv_sid = ev->payload[pos + 11u];
            meta.tx_power = (int8_t)ev->payload[pos + 12u];
            meta.has_tx_power = (ev->payload[pos + 12u] != 0x7fu) ? 1u : 0u;
            int8_t rssi = (int8_t)ev->payload[pos + 13u];
            uint8_t dlen = ev->payload[pos + 23u];
            if ((size_t)dlen > (plen - pos - 24u)) { res->invalid_events++; return GBT_HCI_PROTOCOL; }
            gbt_ble_record_device_meta(res, evt_type, addr_type, addr, rssi, &meta,
                                       ev->payload + pos + 24u, (size_t)dlen);
            pos += 24u + (size_t)dlen;
        }
        return GBT_HCI_OK;
    }
    return GBT_HCI_OK;
}

/* Bounded passive BLE legacy scan with optional legacy/extended scan-API mutual-exclusion guard. */
static inline int gbt_hci_ble_passive_scan_ex(const struct gbt_hci_io *io,
    unsigned duration_ms, unsigned cmd_timeout_us,
    uint64_t (*now_us)(void *), void *now_ctx, unsigned *scan_api_mode,
    struct gbt_ble_scan_result *res)
{
    if (!io || !res || !io->tx || !io->rx_exact) return GBT_HCI_ARGUMENT;
    gbt_hci_zero(res, sizeof(*res));
    if (duration_ms < 200u) duration_ms = 200u;
    if (duration_ms > 5000u) duration_ms = 5000u;
    if (cmd_timeout_us == 0u) cmd_timeout_us = 500000u;

    /* Core Spec forbids mixing legacy (0x200B) and extended (0x2041) scan APIs without HCI_Reset. */
    if (scan_api_mode && *scan_api_mode == (unsigned)GBT_LE_SCAN_API_EXTENDED) {
        int rerr = gbt_hci_reset(io, cmd_timeout_us, 16u);
        if (rerr != GBT_HCI_OK) return rerr;
        *scan_api_mode = (unsigned)GBT_LE_SCAN_API_NONE;
        res->scan_api_reset_done = 1u;
    }

    /* Standard BT 5.4 event mask with bit 61 (LE Meta Event) enabled + LE Adv Report mask. */
    static const uint8_t evt_mask[8] = { 0xffu, 0xffu, 0xfbu, 0xffu, 0x07u, 0xf8u, 0xbfu, 0x3du };
    static const uint8_t le_mask[8]  = { 0x1fu, 0x10u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u };

    int err = gbt_hci_set_event_mask(io, evt_mask, cmd_timeout_us);
    if (err != GBT_HCI_OK) return err;
    err = gbt_hci_le_set_event_mask(io, le_mask, cmd_timeout_us);
    if (err != GBT_HCI_OK) return err;

    uint8_t hci_st = GBT_HCI_STATUS_OK;
    err = gbt_hci_le_set_scan_params_st(io, 0x00u, 0x0060u, 0x0030u, 0x00u, 0x00u,
                                        cmd_timeout_us, &hci_st);
    res->last_hci_status = hci_st;
    if (err == GBT_HCI_STATUS && hci_st == (uint8_t)GBT_HCI_STATUS_CMD_DISALLOWED &&
        !res->scan_api_reset_done) {
        int rerr = gbt_hci_reset(io, cmd_timeout_us, 16u);
        if (rerr != GBT_HCI_OK) return rerr;
        res->scan_api_reset_done = 1u;
        if (scan_api_mode) *scan_api_mode = (unsigned)GBT_LE_SCAN_API_NONE;
        err = gbt_hci_set_event_mask(io, evt_mask, cmd_timeout_us);
        if (err != GBT_HCI_OK) return err;
        err = gbt_hci_le_set_event_mask(io, le_mask, cmd_timeout_us);
        if (err != GBT_HCI_OK) return err;
        err = gbt_hci_le_set_scan_params_st(io, 0x00u, 0x0060u, 0x0030u, 0x00u, 0x00u,
                                            cmd_timeout_us, &hci_st);
        res->last_hci_status = hci_st;
    }
    if (err != GBT_HCI_OK) return err;
    if (scan_api_mode) *scan_api_mode = (unsigned)GBT_LE_SCAN_API_LEGACY;
    res->used_phys = (uint8_t)GBT_BLE_PHY_1M_BIT;

    err = gbt_hci_le_set_scan_enable(io, 0x01u, 0x00u, cmd_timeout_us);
    if (err != GBT_HCI_OK) return err;
    res->scan_enable_ok = 1u;

    uint64_t start = now_us ? now_us(now_ctx) : 0ULL;
    uint64_t budget_us = (uint64_t)duration_ms * 1000ULL;
    unsigned max_iters = (duration_ms / 50u) + 64u;
    unsigned poll_us = 100000u;

    for (unsigned iter = 0u; iter < max_iters; iter++) {
        if (now_us) {
            uint64_t elapsed = now_us(now_ctx) - start;
            if (elapsed >= budget_us) break;
            uint64_t rem = budget_us - elapsed;
            poll_us = rem < 100000ULL ? (unsigned)rem : 100000u;
            if (poll_us < 1000u) poll_us = 1000u;
        }
        struct gbt_hci_event ev;
        int rerr = gbt_hci_recv_event(io, &ev, poll_us, 0u);
        if (rerr == GBT_HCI_OK) {
            if (ev.evt_code == (uint8_t)GBT_HCI_EVT_LE_META)
                (void)gbt_hci_parse_le_adv_report(&ev, res);
            continue;
        }
        if (rerr == GBT_HCI_TIMEOUT) {
            if (!now_us) break;
            continue;
        }
        break;
    }

    int stop_err = gbt_hci_le_set_scan_enable(io, 0x00u, 0x00u, cmd_timeout_us);
    res->scan_disable_ok = (stop_err == GBT_HCI_OK) ? 1u : 0u;
    gbt_hci_quiet_drain(io, cmd_timeout_us);
    if (now_us) {
        uint64_t elapsed_ms = (now_us(now_ctx) - start) / 1000ULL;
        res->elapsed_ms = elapsed_ms <= 0xffffffffULL ? (uint32_t)elapsed_ms : 0xffffffffu;
    }
    return stop_err;
}

/* Bounded passive BLE scan (LE_Scan_Type = 0x00, zero RF TX). Unconditionally stops scan. */
static inline int gbt_hci_ble_passive_scan(const struct gbt_hci_io *io,
    unsigned duration_ms, unsigned cmd_timeout_us,
    uint64_t (*now_us)(void *), void *now_ctx, struct gbt_ble_scan_result *res)
{
    return gbt_hci_ble_passive_scan_ex(io, duration_ms, cmd_timeout_us,
                                       now_us, now_ctx, NULL, res);
}

/* Bounded BT 5.0/5.4 passive Extended Advertising Scan (0x2041 / 0x2042, zero RF TX).
 * Handles legacy/extended scan-API mutual exclusion via bounded HCI_Reset, supports
 * 1M (+ Coded PHY fallback to 1M), and unconditionally disables scanning on exit. */
static inline int gbt_hci_ble_ext_passive_scan(const struct gbt_hci_io *io,
    uint8_t scan_phys, unsigned duration_ms, unsigned cmd_timeout_us,
    uint64_t (*now_us)(void *), void *now_ctx, unsigned *scan_api_mode,
    struct gbt_ble_scan_result *res)
{
    if (!io || !res || !io->tx || !io->rx_exact) return GBT_HCI_ARGUMENT;
    gbt_hci_zero(res, sizeof(*res));
    res->is_extended_scan = 1u;
    if (duration_ms < 200u) duration_ms = 200u;
    if (duration_ms > 5000u) duration_ms = 5000u;
    if (cmd_timeout_us == 0u) cmd_timeout_us = 500000u;

    uint8_t active_phys = (uint8_t)(scan_phys & (GBT_BLE_PHY_1M_BIT | GBT_BLE_PHY_CODED_BIT));
    if (active_phys == 0u) active_phys = (uint8_t)GBT_BLE_PHY_1M_BIT;

    if (scan_api_mode && *scan_api_mode == (unsigned)GBT_LE_SCAN_API_LEGACY) {
        int rerr = gbt_hci_reset(io, cmd_timeout_us, 16u);
        if (rerr != GBT_HCI_OK) return rerr;
        *scan_api_mode = (unsigned)GBT_LE_SCAN_API_NONE;
        res->scan_api_reset_done = 1u;
    }

    static const uint8_t evt_mask[8] = { 0xffu, 0xffu, 0xfbu, 0xffu, 0x07u, 0xf8u, 0xbfu, 0x3du };
    /* Enable subevent 0x02 (bit 1), 0x0D Ext Adv Report (bit 12 = byte1 0x10), 0x11 Timeout (byte2 0x01). */
    static const uint8_t le_mask[8]  = { 0x1fu, 0x10u, 0x01u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u };

    int err = gbt_hci_set_event_mask(io, evt_mask, cmd_timeout_us);
    if (err != GBT_HCI_OK) return err;
    err = gbt_hci_le_set_event_mask(io, le_mask, cmd_timeout_us);
    if (err != GBT_HCI_OK) return err;

    uint8_t hci_st = GBT_HCI_STATUS_OK;
    err = gbt_hci_le_set_ext_scan_params(io, 0x00u, 0x00u, active_phys,
                                         0x00u, 0x0080u, 0x0030u, cmd_timeout_us, &hci_st);
    res->last_hci_status = hci_st;

    if (err == GBT_HCI_STATUS && hci_st == (uint8_t)GBT_HCI_STATUS_CMD_DISALLOWED &&
        !res->scan_api_reset_done) {
        int rerr = gbt_hci_reset(io, cmd_timeout_us, 16u);
        if (rerr != GBT_HCI_OK) return rerr;
        res->scan_api_reset_done = 1u;
        if (scan_api_mode) *scan_api_mode = (unsigned)GBT_LE_SCAN_API_NONE;
        err = gbt_hci_set_event_mask(io, evt_mask, cmd_timeout_us);
        if (err != GBT_HCI_OK) return err;
        err = gbt_hci_le_set_event_mask(io, le_mask, cmd_timeout_us);
        if (err != GBT_HCI_OK) return err;
        err = gbt_hci_le_set_ext_scan_params(io, 0x00u, 0x00u, active_phys,
                                             0x00u, 0x0080u, 0x0030u, cmd_timeout_us, &hci_st);
        res->last_hci_status = hci_st;
    }

    if (err == GBT_HCI_STATUS && active_phys != (uint8_t)GBT_BLE_PHY_1M_BIT) {
        /* Fallback cleanly to LE 1M PHY only if controller rejects Coded PHY scan params. */
        active_phys = (uint8_t)GBT_BLE_PHY_1M_BIT;
        err = gbt_hci_le_set_ext_scan_params(io, 0x00u, 0x00u, active_phys,
                                             0x00u, 0x0060u, 0x0030u, cmd_timeout_us, &hci_st);
        res->last_hci_status = hci_st;
    }
    if (err != GBT_HCI_OK) return err;

    res->used_phys = active_phys;
    if (scan_api_mode) *scan_api_mode = (unsigned)GBT_LE_SCAN_API_EXTENDED;

    err = gbt_hci_le_set_ext_scan_enable(io, 0x01u, 0x00u, 0u, 0u, cmd_timeout_us, &hci_st);
    res->last_hci_status = hci_st;
    if (err != GBT_HCI_OK) return err;
    res->scan_enable_ok = 1u;

    uint64_t start = now_us ? now_us(now_ctx) : 0ULL;
    uint64_t budget_us = (uint64_t)duration_ms * 1000ULL;
    unsigned max_iters = (duration_ms / 50u) + 64u;
    unsigned poll_us = 100000u;

    for (unsigned iter = 0u; iter < max_iters; iter++) {
        if (now_us) {
            uint64_t elapsed = now_us(now_ctx) - start;
            if (elapsed >= budget_us) break;
            uint64_t rem = budget_us - elapsed;
            poll_us = rem < 100000ULL ? (unsigned)rem : 100000u;
            if (poll_us < 1000u) poll_us = 1000u;
        }
        struct gbt_hci_event ev;
        int rerr = gbt_hci_recv_event(io, &ev, poll_us, 0u);
        if (rerr == GBT_HCI_OK) {
            if (ev.evt_code == (uint8_t)GBT_HCI_EVT_LE_META)
                (void)gbt_hci_parse_le_adv_report(&ev, res);
            continue;
        }
        if (rerr == GBT_HCI_TIMEOUT) {
            if (!now_us) break;
            continue;
        }
        break;
    }

    uint8_t dis_st = GBT_HCI_STATUS_OK;
    int stop_err = gbt_hci_le_set_ext_scan_enable(io, 0x00u, 0x00u, 0u, 0u, cmd_timeout_us, &dis_st);
    if (stop_err != GBT_HCI_OK) res->last_hci_status = dis_st;
    res->scan_disable_ok = (stop_err == GBT_HCI_OK) ? 1u : 0u;
    gbt_hci_quiet_drain(io, cmd_timeout_us);
    if (now_us) {
        uint64_t elapsed_ms = (now_us(now_ctx) - start) / 1000ULL;
        res->elapsed_ms = elapsed_ms <= 0xffffffffULL ? (uint32_t)elapsed_ms : 0xffffffffu;
    }
    return stop_err;
}

/* Overflow-safe Classic BR/EDR Extended Inquiry Response (EIR, <=240 B) LTV parser. */
static inline void gbt_bredr_extract_eir(const uint8_t *eir, size_t eir_len,
    struct gbt_bredr_inq_dev *d)
{
    size_t pos = 0u;
    while (pos < eir_len) {
        uint8_t flen = eir[pos];
        if (flen == 0u) break;
        if ((size_t)flen > (eir_len - pos - 1u)) break;
        uint8_t ftype = eir[pos + 1u];
        if (ftype == (uint8_t)GBT_BLE_AD_TX_POWER && flen >= 2u && !d->has_tx_power) {
            d->tx_power = (int8_t)eir[pos + 2u];
            d->has_tx_power = 1u;
        } else if (ftype == (uint8_t)GBT_BLE_AD_MFG_DATA && flen >= 3u && !d->has_mfg) {
            d->mfg_company_id = gbt_le16(eir + pos + 2u);
            d->has_mfg = 1u;
        } else if ((ftype == (uint8_t)GBT_BLE_AD_SHORT_NAME ||
                    ftype == (uint8_t)GBT_BLE_AD_COMPLETE_NAME) && flen > 1u) {
            unsigned is_complete = (ftype == (uint8_t)GBT_BLE_AD_COMPLETE_NAME) ? 1u : 0u;
            if (!d->has_name || (is_complete && !d->name_complete)) {
                size_t nlen = (size_t)(flen - 1u);
                if (nlen >= GBT_BLE_NAME_MAX) nlen = GBT_BLE_NAME_MAX - 1u;
                for (size_t i = 0u; i < nlen; i++) {
                    uint8_t c = eir[pos + 2u + i];
                    d->name[i] = (c >= 0x20u && c <= 0x7eu) ? (char)c : '?';
                }
                d->name[nlen] = '\0';
                d->has_name = 1u;
                if (is_complete) d->name_complete = 1u;
            }
        }
        pos += 1u + (size_t)flen;
    }
}

static inline void gbt_bredr_record_device(struct gbt_bredr_inq_result *res,
    const uint8_t addr[6], uint8_t pscan_rep_mode, uint32_t cod,
    uint16_t clock_offset, unsigned has_rssi, int8_t rssi,
    const uint8_t *eir, size_t eir_len)
{
    res->total_reports++;
    for (unsigned i = 0u; i < res->unique_count; i++) {
        struct gbt_bredr_inq_dev *d = &res->devs[i];
        unsigned same = 1u;
        for (unsigned k = 0u; same && k < 6u; k++) {
            if (d->addr[k] != addr[k]) same = 0u;
        }
        if (same) {
            d->pscan_rep_mode = pscan_rep_mode;
            d->cod = cod;
            d->clock_offset = clock_offset;
            if (has_rssi) {
                d->has_rssi = 1u;
                d->last_rssi = rssi;
            }
            d->seen_count++;
            if (eir && eir_len) {
                d->has_eir = 1u;
                gbt_bredr_extract_eir(eir, eir_len, d);
            }
            return;
        }
    }
    if (res->unique_count < GBT_BREDR_INQ_MAX_DEVS) {
        struct gbt_bredr_inq_dev *d = &res->devs[res->unique_count++];
        gbt_hci_zero(d, sizeof(*d));
        gbt_hci_copy(d->addr, addr, 6u);
        d->pscan_rep_mode = pscan_rep_mode;
        d->cod = cod;
        d->clock_offset = clock_offset;
        d->has_rssi = has_rssi ? 1u : 0u;
        d->last_rssi = has_rssi ? rssi : (int8_t)127;
        d->tx_power = (int8_t)127;
        d->seen_count = 1u;
        if (eir && eir_len) {
            d->has_eir = 1u;
            gbt_bredr_extract_eir(eir, eir_len, d);
        }
    }
}

/* Overflow-safe parser for BR/EDR Inquiry Result (0x02), Inquiry Result w/ RSSI (0x22),
 * and Extended Inquiry Result (0x2F, CVE-2020-36386 safe bounds checks). */
static inline int gbt_hci_parse_bredr_inquiry_evt(const struct gbt_hci_event *ev,
    struct gbt_bredr_inq_result *res)
{
    if (!ev || !res || ev->plen < 1u) return GBT_HCI_PROTOCOL;
    size_t plen = (size_t)ev->plen;

    if (ev->evt_code == (uint8_t)GBT_HCI_EVT_INQ_COMPLETE) {
        res->inquiry_complete = 1u;
        res->complete_status = ev->payload[0];
        return GBT_HCI_OK;
    }

    if (ev->evt_code == (uint8_t)GBT_HCI_EVT_INQ_RESULT) {
        uint8_t num = ev->payload[0];
        if ((size_t)num > (plen - 1u) / 14u) {
            res->invalid_events++;
            return GBT_HCI_PROTOCOL;
        }
        for (unsigned r = 0u; r < (unsigned)num; r++) {
            const uint8_t *e = ev->payload + 1u + (size_t)r * 14u;
            uint32_t cod = ((uint32_t)e[9]) | ((uint32_t)e[10] << 8) | ((uint32_t)e[11] << 16);
            uint16_t clk = gbt_le16(e + 12u);
            res->std_reports++;
            gbt_bredr_record_device(res, e, e[6], cod, clk, 0u, (int8_t)127, NULL, 0u);
        }
        return GBT_HCI_OK;
    }

    if (ev->evt_code == (uint8_t)GBT_HCI_EVT_INQ_RESULT_RSSI) {
        uint8_t num = ev->payload[0];
        if ((size_t)num > (plen - 1u) / 14u) {
            res->invalid_events++;
            return GBT_HCI_PROTOCOL;
        }
        for (unsigned r = 0u; r < (unsigned)num; r++) {
            const uint8_t *e = ev->payload + 1u + (size_t)r * 14u;
            uint32_t cod = ((uint32_t)e[8]) | ((uint32_t)e[9] << 8) | ((uint32_t)e[10] << 16);
            uint16_t clk = gbt_le16(e + 11u);
            int8_t rssi = (int8_t)e[13];
            res->rssi_reports++;
            gbt_bredr_record_device(res, e, e[6], cod, clk, 1u, rssi, NULL, 0u);
        }
        return GBT_HCI_OK;
    }

    if (ev->evt_code == (uint8_t)GBT_HCI_EVT_EXT_INQ_RESULT) {
        uint8_t num = ev->payload[0];
        if (num != 1u || plen < 15u) {
            res->invalid_events++;
            return GBT_HCI_PROTOCOL;
        }
        const uint8_t *e = ev->payload + 1u;
        uint32_t cod = ((uint32_t)e[8]) | ((uint32_t)e[9] << 8) | ((uint32_t)e[10] << 16);
        uint16_t clk = gbt_le16(e + 11u);
        int8_t rssi = (int8_t)e[13];
        size_t eir_len = plen - 15u;
        if (eir_len > 240u) eir_len = 240u;
        res->eir_reports++;
        gbt_bredr_record_device(res, e, e[6], cod, clk, 1u, rssi, e + 14u, eir_len);
        return GBT_HCI_OK;
    }

    return GBT_HCI_OK;
}

/* Bounded Classic BR/EDR Bluetooth Inquiry (Write_Inquiry_Mode=2 EIR -> HCI_Inquiry
 * LAP=0x9E8B33 -> parse 0x02/0x22/0x2F until 0x01 Complete or bounded HCI_Inquiry_Cancel). */
static inline int gbt_hci_bredr_inquiry(const struct gbt_hci_io *io,
    uint8_t inq_length, uint8_t max_responses, unsigned cmd_timeout_us,
    uint64_t (*now_us)(void *), void *now_ctx, struct gbt_bredr_inq_result *res)
{
    if (!io || !res || !io->tx || !io->rx_exact) return GBT_HCI_ARGUMENT;
    gbt_hci_zero(res, sizeof(*res));
    if (inq_length < 1u) inq_length = 3u;
    if (inq_length > 8u) inq_length = 8u;
    if (cmd_timeout_us == 0u) cmd_timeout_us = 500000u;
    res->inquiry_length = inq_length;

    /* Event mask with Inquiry Complete (bit 0), Inquiry Result (bit 1),
     * Inquiry Result w/ RSSI (bit 33), Extended Inquiry Result (bit 46), LE Meta (bit 61). */
    static const uint8_t evt_mask[8] = { 0xffu, 0xffu, 0xfbu, 0xffu, 0x07u, 0xf8u, 0xbfu, 0x3du };
    int err = gbt_hci_set_event_mask(io, evt_mask, cmd_timeout_us);
    if (err != GBT_HCI_OK) return err;

    /* Prefer Mode 2 (EIR + RSSI), falling back to Mode 1 (RSSI) then Mode 0 (Std). */
    uint8_t st = GBT_HCI_STATUS_OK;
    uint8_t mode = 2u;
    err = gbt_hci_write_inquiry_mode(io, mode, cmd_timeout_us, &st);
    if (err == GBT_HCI_STATUS) {
        mode = 1u;
        err = gbt_hci_write_inquiry_mode(io, mode, cmd_timeout_us, &st);
        if (err == GBT_HCI_STATUS) {
            mode = 0u;
            err = gbt_hci_write_inquiry_mode(io, mode, cmd_timeout_us, &st);
        }
    }
    res->last_hci_status = st;
    if (err != GBT_HCI_OK) return err;
    res->inquiry_mode = mode;

    err = gbt_hci_inquiry_start(io, inq_length, max_responses, cmd_timeout_us, &st);
    res->last_hci_status = st;
    if (err != GBT_HCI_OK) return err;
    res->inquiry_started = 1u;

    uint64_t start = now_us ? now_us(now_ctx) : 0ULL;
    unsigned budget_ms = ((unsigned)inq_length * 1280u) + 1500u;
    uint64_t budget_us = (uint64_t)budget_ms * 1000ULL;
    unsigned max_iters = (budget_ms / 50u) + 128u;
    unsigned poll_us = 100000u;

    for (unsigned iter = 0u; iter < max_iters; iter++) {
        if (now_us) {
            uint64_t elapsed = now_us(now_ctx) - start;
            if (elapsed >= budget_us) break;
            uint64_t rem = budget_us - elapsed;
            poll_us = rem < 100000ULL ? (unsigned)rem : 100000u;
            if (poll_us < 1000u) poll_us = 1000u;
        }
        struct gbt_hci_event ev;
        int rerr = gbt_hci_recv_event(io, &ev, poll_us, 0u);
        if (rerr == GBT_HCI_OK) {
            if (ev.evt_code == (uint8_t)GBT_HCI_EVT_INQ_COMPLETE ||
                ev.evt_code == (uint8_t)GBT_HCI_EVT_INQ_RESULT ||
                ev.evt_code == (uint8_t)GBT_HCI_EVT_INQ_RESULT_RSSI ||
                ev.evt_code == (uint8_t)GBT_HCI_EVT_EXT_INQ_RESULT) {
                (void)gbt_hci_parse_bredr_inquiry_evt(&ev, res);
                if (res->inquiry_complete) break;
            }
            continue;
        }
        if (rerr == GBT_HCI_TIMEOUT) {
            if (!now_us) break;
            continue;
        }
        break;
    }

    int end_err = GBT_HCI_OK;
    if (!res->inquiry_complete) {
        uint8_t cst = GBT_HCI_STATUS_OK;
        int cerr = gbt_hci_inquiry_cancel(io, cmd_timeout_us, &cst);
        if (cerr == GBT_HCI_OK) {
            res->inquiry_canceled = 1u;
        } else if (cerr == GBT_HCI_STATUS && cst == (uint8_t)GBT_HCI_STATUS_CMD_DISALLOWED) {
            /* Inquiry Complete arrived concurrently right before Cancel reached controller. */
            res->inquiry_complete = 1u;
            res->complete_status = GBT_HCI_STATUS_OK;
        } else {
            res->last_hci_status = cst;
            end_err = cerr;
        }
    } else if (res->complete_status != GBT_HCI_STATUS_OK) {
        res->last_hci_status = res->complete_status;
        end_err = GBT_HCI_STATUS;
    }

    gbt_hci_quiet_drain(io, cmd_timeout_us);
    if (now_us) {
        uint64_t elapsed_ms = (now_us(now_ctx) - start) / 1000ULL;
        res->elapsed_ms = elapsed_ms <= 0xffffffffULL ? (uint32_t)elapsed_ms : 0xffffffffu;
    }
    return end_err;
}

/* EDL_PATCH_VER_REQ (0xFC00 [0x19]): supports WCN7850 CC-mode and legacy VSE-mode. */
static inline int gbt_qca_read_soc_version(const struct gbt_hci_io *io,
    unsigned wcn7850_cc_mode, struct gbt_qca_soc_ver *out, unsigned timeout_us)
{
    if (!io || !out) return GBT_HCI_ARGUMENT;
    gbt_hci_zero(out, sizeof(*out));
    uint8_t sub = (uint8_t)GBT_EDL_PATCH_VER_REQ;
    uint8_t expect_evt = wcn7850_cc_mode ?
        (uint8_t)GBT_HCI_EVT_CMD_COMPLETE : (uint8_t)GBT_HCI_EVT_VENDOR;
    struct gbt_hci_event ev;
    int err = gbt_hci_cmd_sync(io, GBT_QCA_OP_EDL_PATCH, &sub, 1u, expect_evt, &ev,
                               timeout_us, 0u);
    if (err != GBT_HCI_OK) return err;

    const uint8_t *ver_bytes = NULL;
    if (wcn7850_cc_mode) {
        /* CC payload: [ncmd, op_lo, op_hi, cresp=0x00, rtype=0x19, pad, 12B qca_btsoc_version] */
        if (ev.plen != 18u) return GBT_HCI_PROTOCOL;
        if (ev.payload[3] != GBT_EDL_CMD_REQ_RES_EVT ||
            ev.payload[4] != GBT_EDL_PATCH_VER_REQ) return GBT_HCI_STATUS;
        ver_bytes = ev.payload + 6u;
        out->used_cc_mode = 1u;
    } else {
        /* VSE payload: [cresp=0x00, rtype=0x02, 12B qca_btsoc_version] */
        if (ev.plen != 14u) return GBT_HCI_PROTOCOL;
        if (ev.payload[0] != GBT_EDL_CMD_REQ_RES_EVT ||
            ev.payload[1] != GBT_EDL_APP_VER_RES_EVT) return GBT_HCI_STATUS;
        ver_bytes = ev.payload + 2u;
        out->used_cc_mode = 0u;
    }

    out->product_id = gbt_le32(ver_bytes + 0u);
    out->patch_ver = gbt_le16(ver_bytes + 4u);
    out->rom_ver = gbt_le16(ver_bytes + 6u);
    out->soc_id = gbt_le32(ver_bytes + 8u);
    if (out->soc_id == 0u || out->rom_ver == 0u) return GBT_HCI_PROTOCOL;
    out->soc_ver = (out->soc_id << 16) | (uint32_t)out->rom_ver;
    out->fw_rom_ver = (uint8_t)(((out->soc_ver & 0x0f00u) >> 4) | (out->soc_ver & 0x0fu));
    return GBT_HCI_OK;
}

/* EDL_GET_BUILD_INFO_REQ (0xFC00 [0x20]). */
static inline int gbt_qca_get_build_info(const struct gbt_hci_io *io,
    char *label_out, size_t label_cap, size_t *out_len, unsigned timeout_us)
{
    if (!io || !label_out || label_cap < 2u) return GBT_HCI_ARGUMENT;
    uint8_t sub = (uint8_t)GBT_EDL_GET_BUILD_INFO_REQ;
    struct gbt_hci_event ev;
    int err = gbt_hci_cmd_sync(io, GBT_QCA_OP_EDL_PATCH, &sub, 1u,
                               (uint8_t)GBT_HCI_EVT_CMD_COMPLETE, &ev, timeout_us, 0u);
    if (err != GBT_HCI_OK) return err;
    /* CC payload: [ncmd, op_lo, op_hi, cresp=0x00, rtype=0x20, lbl_len, ascii...] */
    if (ev.plen < 6u) return GBT_HCI_PROTOCOL;
    if (ev.payload[3] != GBT_EDL_CMD_REQ_RES_EVT ||
        ev.payload[4] != GBT_EDL_GET_BUILD_INFO_REQ) return GBT_HCI_STATUS;
    size_t lbl_len = (size_t)ev.payload[5];
    if ((size_t)ev.plen < 6u + lbl_len) return GBT_HCI_PROTOCOL;
    size_t copy_len = lbl_len < (label_cap - 1u) ? lbl_len : (label_cap - 1u);
    for (size_t i = 0u; i < copy_len; i++) {
        uint8_t ch = ev.payload[6u + i];
        label_out[i] = (ch >= 0x20u && ch <= 0x7eu) ? (char)ch : '?';
    }
    label_out[copy_len] = '\0';
    if (out_len) *out_len = copy_len;
    return GBT_HCI_OK;
}

/* EDL_GET_BID_REQ (0xFC00 [0x23]) for WCN7850 board-specific NVM selection. */
static inline int gbt_qca_read_board_id(const struct gbt_hci_io *io,
    uint16_t *out_bid, unsigned timeout_us)
{
    if (!io || !out_bid) return GBT_HCI_ARGUMENT;
    uint8_t sub = (uint8_t)GBT_EDL_GET_BID_REQ;
    struct gbt_hci_event ev;
    int err = gbt_hci_cmd_sync(io, GBT_QCA_OP_EDL_PATCH, &sub, 1u,
                               (uint8_t)GBT_HCI_EVT_CMD_COMPLETE, &ev, timeout_us, 0u);
    if (err != GBT_HCI_OK) return err;
    /* CC payload: [ncmd, op_lo, op_hi, cresp=0x00, rtype=0x23, d0, bid_hi, bid_lo] */
    if (ev.plen < 8u) return GBT_HCI_PROTOCOL;
    if (ev.payload[3] != GBT_EDL_CMD_REQ_RES_EVT ||
        ev.payload[4] != GBT_EDL_GET_BID_REQ) return GBT_HCI_STATUS;
    *out_bid = (uint16_t)(((uint16_t)ev.payload[6] << 8) | (uint16_t)ev.payload[7]);
    return GBT_HCI_OK;
}

/* QCA_DISABLE_LOGGING (0xFC17 [0x14, 0x00]). */
static inline int gbt_qca_disable_logging(const struct gbt_hci_io *io, unsigned timeout_us)
{
    const uint8_t cmd[2] = { (uint8_t)GBT_QCA_DISABLE_LOG_SUB_OP, 0x00u };
    struct gbt_hci_event ev;
    int err = gbt_hci_cmd_sync(io, GBT_QCA_OP_DISABLE_LOGGING, cmd, sizeof(cmd),
                               (uint8_t)GBT_HCI_EVT_CMD_COMPLETE, &ev, timeout_us, 0u);
    if (err != GBT_HCI_OK) return err;
    if (ev.plen < 4u) return GBT_HCI_PROTOCOL;
    return ev.payload[3] == GBT_HCI_STATUS_OK ? GBT_HCI_OK : GBT_HCI_STATUS;
}

/* EDL_SET_BAUDRATE (0xFC48 [qca_code]): e.g. 115200 -> 3,200,000 bps (0x11). */
static inline int gbt_qca_set_baudrate(const struct gbt_hci_io *io, uint32_t target_baud,
    unsigned timeout_us, size_t *out_drained)
{
    if (!io || !io->tx) return GBT_HCI_ARGUMENT;
    uint8_t code = gbt_qca_baud_from_rate(target_baud);
    if (code == (uint8_t)GBT_QCA_BAUD_INVALID || code > (uint8_t)GBT_QCA_BAUD_3200000)
        return GBT_HCI_UNSUPPORTED;

    int err = gbt_hci_send_cmd(io, GBT_QCA_OP_SET_BAUDRATE, &code, 1u, timeout_us);
    if (err != GBT_HCI_OK) return err;

    /* Match hci_qca.c WCN7850 settle window (1..10 ms) before switching host UART clock. */
    if (io->sleep_ms) io->sleep_ms(io->context, 10u);
    if (io->set_baud && io->set_baud(io->context, target_baud) != 0) return GBT_HCI_IO;
    if (io->sleep_ms) io->sleep_ms(io->context, 2u);
    /* Drain optional EDL_SET_BAUDRATE_RSP_EVT (04 FF 01 92) or baud-switch transition glitch. */
    if (io->drain_rx) {
        size_t drained = 0u;
        (void)io->drain_rx(io->context, 64u, 2000u, &drained);
        if (out_drained) *out_drained = drained;
    }
    return GBT_HCI_OK;
}

/* Validate rampatch TLV (type 1) or ELF (0x7f 'E' 'L' 'F') header without unaligned casts. */
static inline int gbt_qca_parse_patch_tlv(const uint8_t *buf, size_t len,
    struct gbt_qca_tlv_patch_info *out)
{
    if (!buf || !out || len < 7u) return GBT_HCI_TLV_FORMAT;
    gbt_hci_zero(out, sizeof(*out));
    if (buf[0] == 0x7fu && buf[1] == (uint8_t)'E' &&
        buf[2] == (uint8_t)'L' && buf[3] == (uint8_t)'F') {
        out->is_elf = 1u;
        out->tlv_type = (uint8_t)GBT_TLV_TYPE_ELF;
        out->total_size = (uint32_t)len;
        out->data_length = (uint32_t)len;
        out->download_mode = (uint8_t)GBT_QCA_SKIP_VSE_CC;
        return GBT_HCI_OK;
    }
    /* struct tlv_type_hdr (4 B) + struct tlv_type_patch (24 B) = 28 B minimum. */
    if (len < 28u) return GBT_HCI_TLV_FORMAT;
    uint32_t type_len = gbt_le32(buf);
    uint8_t tlv_type = (uint8_t)(type_len & 0xffu);
    if (tlv_type != GBT_TLV_TYPE_PATCH) return GBT_HCI_TLV_FORMAT;
    const uint8_t *p = buf + 4u;
    out->tlv_type = tlv_type;
    out->total_size = gbt_le32(p + 0u);
    out->data_length = gbt_le32(p + 4u);
    out->format_version = p[8];
    out->signature = p[9];
    out->download_mode = p[10];
    out->product_id = gbt_le16(p + 12u);
    out->rom_build = gbt_le16(p + 14u);
    out->patch_version = gbt_le16(p + 16u);
    out->entry = gbt_le32(p + 20u);
    if (out->download_mode > (uint8_t)GBT_QCA_SKIP_VSE_CC) return GBT_HCI_TLV_FORMAT;
    if (out->data_length > out->total_size || (size_t)out->total_size > len)
        return GBT_HCI_TLV_FORMAT;
    return GBT_HCI_OK;
}

/* Read-only overflow-safe NVM TLV validator (const-safe, zero mutation). */
static inline int gbt_qca_validate_nvm_tlv(const uint8_t *buf, size_t len,
    struct gbt_qca_nvm_info *out)
{
    if (!buf || !out || len < 4u) return GBT_HCI_TLV_FORMAT;
    gbt_hci_zero(out, sizeof(*out));
    size_t hdr_off = 0u;
    uint32_t type_len = gbt_le32(buf);
    uint8_t type = (uint8_t)(type_len & 0xffu);
    uint32_t body_len = type_len >> 8;

    if (type == GBT_TLV_TYPE_NVM_WRAP) {
        if (len < 8u) return GBT_HCI_TLV_FORMAT;
        hdr_off = 4u;
        type_len = gbt_le32(buf + hdr_off);
        type = (uint8_t)(type_len & 0xffu);
        body_len = type_len >> 8;
    }

    out->tlv_type = type;
    out->payload_len = body_len;
    if (type != GBT_TLV_TYPE_NVM) return GBT_HCI_TLV_FORMAT;

    size_t data_off = hdr_off + 4u;
    if (data_off > len || (size_t)body_len > (len - data_off))
        return GBT_HCI_TLV_FORMAT;

    const uint8_t *data = buf + data_off;
    size_t idx = 0u;
    while (idx < (size_t)body_len) {
        if ((size_t)body_len - idx < 12u) return GBT_HCI_TLV_FORMAT;
        uint16_t tag_id = gbt_le16(data + idx);
        uint16_t tag_len = gbt_le16(data + idx + 2u);
        size_t rem_after_hdr = (size_t)body_len - idx - 12u;
        if ((size_t)tag_len > rem_after_hdr) return GBT_HCI_TLV_FORMAT;
        const uint8_t *tag_data = data + idx + 12u;

        if (tag_id == GBT_EDL_TAG_BD_ADDR) {
            if (tag_len != 6u) return GBT_HCI_TLV_FORMAT;
            gbt_hci_copy(out->bdaddr, tag_data, 6u);
            out->has_bdaddr = 1u;
        } else if (tag_id == GBT_EDL_TAG_HCI) {
            if (tag_len < 3u) return GBT_HCI_TLV_FORMAT;
        } else if (tag_id == GBT_EDL_TAG_DEEP_SLEEP) {
            if (tag_len < 1u) return GBT_HCI_TLV_FORMAT;
        }

        out->tag_count++;
        idx += 12u + (size_t)tag_len;
    }
    return GBT_HCI_OK;
}

/* Overflow-safe NVM TLV validator & explicit HCI/DeepSleep tag patcher.
 * Allows disabling IBS/deep-sleep for polled H4 transport while setting target baud. */
static inline int gbt_qca_prepare_nvm_tlv_ex(uint8_t *buf, size_t len,
    uint8_t target_qca_baud, unsigned wcn7850_layout, unsigned patch_tags,
    unsigned enable_ibs, unsigned enable_deep_sleep, struct gbt_qca_nvm_info *out)
{
    int err = gbt_qca_validate_nvm_tlv(buf, len, out);
    if (err != GBT_HCI_OK || !patch_tags) return err;

    size_t hdr_off = ((gbt_le32(buf) & 0xffu) == GBT_TLV_TYPE_NVM_WRAP) ? 4u : 0u;
    uint32_t body_len = out->payload_len;
    uint8_t *data = buf + hdr_off + 4u;
    size_t idx = 0u;
    while (idx < (size_t)body_len) {
        uint16_t tag_id = gbt_le16(data + idx);
        uint16_t tag_len = gbt_le16(data + idx + 2u);
        uint8_t *tag_data = data + idx + 12u;
        if (tag_id == GBT_EDL_TAG_HCI) {
            if (enable_ibs) tag_data[0] |= 0x80u;
            else tag_data[0] &= (uint8_t)(~0x80u);
            if (target_qca_baud != (uint8_t)GBT_QCA_BAUD_INVALID) {
                if (wcn7850_layout) tag_data[1] = target_qca_baud;
                else tag_data[2] = target_qca_baud;
            }
            out->hci_tag_patched = 1u;
        } else if (tag_id == GBT_EDL_TAG_DEEP_SLEEP) {
            if (enable_deep_sleep) tag_data[0] |= 0x01u;
            else tag_data[0] &= (uint8_t)(~0x01u);
            out->sleep_tag_patched = 1u;
        }
        idx += 12u + (size_t)tag_len;
    }
    return GBT_HCI_OK;
}

/* Overflow-safe NVM TLV validator & optional in-place HCI/DeepSleep tag patcher.
 * Strictly guards every length subtraction (immune to CVE-2026-64573 underflow). */
static inline int gbt_qca_prepare_nvm_tlv(uint8_t *buf, size_t len,
    uint8_t target_qca_baud, unsigned wcn7850_layout, unsigned patch_tags,
    struct gbt_qca_nvm_info *out)
{
    return gbt_qca_prepare_nvm_tlv_ex(buf, len, target_qca_baud, wcn7850_layout,
                                      patch_tags, 1u, 1u, out);
}

/* Stream a rampatch or NVM image in 245-byte EDL_PATCH_TLV_REQ parameter chunks
 * ([0x1E, seg_len, payload[seg_len<=243]]) with proper WAIT_VSE/WAIT_CC handling
 * and optional periodic flow-control pacing. Always verifies ACK on the final chunk. */
static inline int gbt_qca_download_tlv_paced(const struct gbt_hci_io *io,
    const uint8_t *data, size_t len, unsigned dnld_mode, unsigned wcn7850_cc_mode,
    unsigned timeout_us, unsigned pace_every_n, unsigned pace_delay_ms,
    struct gbt_qca_dl_stats *stats)
{
    if (!io || !io->tx || !data || !len) return GBT_HCI_ARGUMENT;
    if (stats) gbt_hci_zero(stats, sizeof(*stats));

    size_t offset = 0u;
    unsigned chunk_idx = 0u;
    uint8_t cmd[GBT_EDL_TLV_MAX_CMD_PARAMS];

    while (offset < len) {
        size_t remain = len - offset;
        size_t seg_len = remain < GBT_EDL_TLV_MAX_PAYLOAD ? remain : GBT_EDL_TLV_MAX_PAYLOAD;
        size_t after = remain - seg_len;
        unsigned is_final = (after == 0u || seg_len < GBT_EDL_TLV_MAX_PAYLOAD);
        /* Final segment is ALWAYS acknowledged regardless of download_mode (btqca.c). */
        unsigned need_ack = (is_final ||
                             dnld_mode == (unsigned)GBT_QCA_SKIP_NONE ||
                             dnld_mode == (unsigned)GBT_QCA_SKIP_CC);

        cmd[0] = (uint8_t)GBT_EDL_PATCH_TLV_REQ;
        cmd[1] = (uint8_t)seg_len;
        gbt_hci_copy(cmd + 2u, data + offset, seg_len);
        size_t param_len = GBT_EDL_TLV_HDR_LEN + seg_len; /* max 245 bytes */

        if (!need_ack) {
            int err = gbt_hci_send_cmd(io, GBT_QCA_OP_EDL_PATCH, cmd, param_len, timeout_us);
            if (err != GBT_HCI_OK) return err;
            if (pace_every_n > 0u && pace_delay_ms > 0u && io->sleep_ms &&
                ((chunk_idx + 1u) % pace_every_n) == 0u) {
                io->sleep_ms(io->context, pace_delay_ms);
            }
        } else {
            struct gbt_hci_event ev;
            unsigned use_cc = wcn7850_cc_mode &&
                              (is_final || dnld_mode != (unsigned)GBT_QCA_SKIP_CC);
            uint8_t expect_evt = use_cc ?
                (uint8_t)GBT_HCI_EVT_CMD_COMPLETE : (uint8_t)GBT_HCI_EVT_VENDOR;
            int err = gbt_hci_cmd_sync(io, GBT_QCA_OP_EDL_PATCH, cmd, param_len,
                                       expect_evt, &ev, timeout_us, 0u);
            if (err != GBT_HCI_OK) return err;
            if (use_cc) {
                /* CC payload: [ncmd, op_lo, op_hi, cresp=0x00, rtype=0x1E] */
                if (ev.plen < 5u) return GBT_HCI_PROTOCOL;
                if (ev.payload[3] != GBT_EDL_CMD_REQ_RES_EVT ||
                    ev.payload[4] != GBT_EDL_PATCH_TLV_REQ) return GBT_HCI_STATUS;
            } else {
                /* VSE payload: [cresp=0x00, rtype=0x04, result=0x00] */
                if (ev.plen < 3u) return GBT_HCI_PROTOCOL;
                if (ev.payload[0] != GBT_EDL_CMD_REQ_RES_EVT ||
                    ev.payload[1] != GBT_EDL_TLV_DNLD_RES_EVT ||
                    ev.payload[2] != 0x00u) return GBT_HCI_STATUS;
            }
            if (stats) stats->acks_verified++;
        }

        offset += seg_len;
        chunk_idx++;
        if (stats) {
            stats->chunks_sent++;
            stats->bytes_sent += seg_len;
        }
    }
    return GBT_HCI_OK;
}

static inline int gbt_qca_download_tlv(const struct gbt_hci_io *io,
    const uint8_t *data, size_t len, unsigned dnld_mode, unsigned wcn7850_cc_mode,
    unsigned timeout_us, struct gbt_qca_dl_stats *stats)
{
    return gbt_qca_download_tlv_paced(io, data, len, dnld_mode, wcn7850_cc_mode,
                                      timeout_us, 0u, 0u, stats);
}

/* Stage-2 HCI resync with silent line drain & bounded HCI_RESET retry loop. */
static inline int gbt_qca_stage2_resync(const struct gbt_hci_io *io,
    unsigned max_attempts, unsigned timeout_us,
    unsigned *out_retries, size_t *out_drained)
{
    if (!io || !io->tx || !io->rx_exact) return GBT_HCI_ARGUMENT;
    if (max_attempts == 0u) max_attempts = 3u;
    size_t drained_total = 0u;

    for (unsigned attempt = 0u; attempt < max_attempts; attempt++) {
        if (io->drain_rx) {
            size_t d = 0u;
            (void)io->drain_rx(io->context, 256u, 3000u, &d);
            drained_total += d;
        }
        int err = gbt_hci_reset(io, timeout_us, 32u);
        if (err == GBT_HCI_OK) {
            if (out_retries) *out_retries = attempt;
            if (out_drained) *out_drained = drained_total;
            return GBT_HCI_OK;
        }
        if (io->sleep_ms) io->sleep_ms(io->context, 20u);
    }

    if (out_retries) *out_retries = max_attempts;
    if (out_drained) *out_drained = drained_total;
    return GBT_HCI_RESYNC;
}

/* Full WCN7850 HCI H4 + EDL TLV/NVM bring-up orchestrator (supports probe-only & full DL). */
static inline int gbt_qca_bringup(const struct gbt_hci_io *io,
    const struct gbt_qca_bringup_cfg *cfg, struct gbt_qca_state *st)
{
    if (!io || !cfg || !st || !io->tx || !io->rx_exact) return GBT_HCI_ARGUMENT;
    gbt_hci_zero(st, sizeof(*st));
    unsigned timeout_us = cfg->cmd_timeout_us ? cfg->cmd_timeout_us : 500000u;
    unsigned bulk_timeout_us = cfg->bulk_timeout_us ? cfg->bulk_timeout_us : 2000000u;
    if (bulk_timeout_us < timeout_us) bulk_timeout_us = timeout_us;
    st->active_baud = 115200u;

    if (io->drain_rx) {
        size_t d = 0u;
        (void)io->drain_rx(io->context, 128u, 2000u, &d);
        st->drained_bytes += d;
    }

    /* Stage 1A: Query SoC & ROM version at 115200 bps (bounded 1-retry for cold ROM settle). */
    int err = GBT_HCI_TIMEOUT;
    unsigned ver_attempts = (cfg->resync_attempts > 1u) ? 2u : 1u;
    for (unsigned attempt = 0u; attempt < ver_attempts; attempt++) {
        err = gbt_qca_read_soc_version(io, cfg->wcn7850_cc_mode, &st->ver, timeout_us);
        if (err == GBT_HCI_OK) break;
        if ((err != GBT_HCI_TIMEOUT && err != GBT_HCI_PROTOCOL) || attempt + 1u >= ver_attempts)
            return (st->error = err);
        if (io->drain_rx) {
            size_t d_retry = 0u;
            (void)io->drain_rx(io->context, 128u, 2000u, &d_retry);
            st->drained_bytes += d_retry;
        }
        if (io->sleep_ms) io->sleep_ms(io->context, 30u);
    }
    if (err != GBT_HCI_OK) return (st->error = err);
    gbt_qca_wcn7850_fw_names(st->ver.fw_rom_ver, 0u, st->rampatch_name, st->nvm_name);

    /* Stage 1B: Optional HS-UART baud switch (115200 -> 3.2 Mbps). */
    if (cfg->oper_baud && cfg->oper_baud != 115200u) {
        size_t d = 0u;
        err = gbt_qca_set_baudrate(io, cfg->oper_baud, timeout_us, &d);
        st->drained_bytes += d;
        if (err != GBT_HCI_OK) return (st->error = err);
        st->baud_switched = 1u;
        st->active_baud = cfg->oper_baud;
    }

    /* Stage 1C: Optional rampatch TLV/ELF chunked download. */
    if (cfg->rampatch && cfg->rampatch_len > 0u) {
        err = gbt_qca_parse_patch_tlv(cfg->rampatch, cfg->rampatch_len, &st->patch_info);
        if (err != GBT_HCI_OK) return (st->error = err);
        err = gbt_qca_download_tlv_paced(io, cfg->rampatch, cfg->rampatch_len,
                                         st->patch_info.download_mode, cfg->wcn7850_cc_mode,
                                         bulk_timeout_us, cfg->pace_every_n_chunks,
                                         cfg->pace_delay_ms, &st->patch_dl);
        if (err != GBT_HCI_OK) return (st->error = err);
        if (io->sleep_ms) io->sleep_ms(io->context, 10u);
    }

    /* Stage 1D: Optional WCN7850 board ID query for NVM selection. */
    if (cfg->query_board_id) {
        if (gbt_qca_read_board_id(io, &st->board_id, timeout_us) == GBT_HCI_OK) {
            st->board_id_valid = 1u;
            gbt_qca_wcn7850_fw_names(st->ver.fw_rom_ver, st->board_id,
                                     st->rampatch_name, st->nvm_name);
        }
    }

    /* Stage 1E: Optional NVM TLV chunked download (dynamic post-BID resolver or static buf). */
    const uint8_t *nvm_ptr = cfg->nvm;
    size_t nvm_len = cfg->nvm_len;
    if (cfg->resolve_nvm) {
        const uint8_t *res_ptr = NULL;
        size_t res_len = 0u;
        err = cfg->resolve_nvm(cfg->resolve_ctx, st->nvm_name, &res_ptr, &res_len);
        if (err != GBT_HCI_OK) return (st->error = err);
        nvm_ptr = res_ptr;
        nvm_len = res_len;
    }
    if (nvm_ptr && nvm_len > 0u) {
        err = gbt_qca_validate_nvm_tlv(nvm_ptr, nvm_len, &st->nvm_info);
        if (err != GBT_HCI_OK) return (st->error = err);
        err = gbt_qca_download_tlv_paced(io, nvm_ptr, nvm_len,
                                         (unsigned)GBT_QCA_SKIP_NONE, cfg->wcn7850_cc_mode,
                                         bulk_timeout_us, 0u, 0u, &st->nvm_dl);
        if (err != GBT_HCI_OK) return (st->error = err);
        if (io->sleep_ms) io->sleep_ms(io->context, 10u);
    }

    /* Stage 2A: Optional disable SoC logging. */
    if (cfg->disable_soc_log) {
        err = gbt_qca_disable_logging(io, timeout_us);
        if (err != GBT_HCI_OK) return (st->error = err);
    }

    /* Stage 2B: Stage-2 HCI resync with silent line drain & HCI_RESET. */
    size_t d2 = 0u;
    err = gbt_qca_stage2_resync(io, cfg->resync_attempts, timeout_us,
                                &st->resync_retries, &d2);
    st->drained_bytes += d2;
    if (err != GBT_HCI_OK) return (st->error = err);
    st->stage2_synced = 1u;
    if (cfg->enable_ibs_after_resync && io->ibs) {
        gbt_ibs_reset(io->ibs, 1u);
    }

    /* Stage 2C: Query firmware build info, local version, BD_ADDR, LE buffer & features. */
    size_t bi_len = 0u;
    if (gbt_qca_get_build_info(io, st->build_info, sizeof(st->build_info),
                               &bi_len, timeout_us) == GBT_HCI_OK) {
        st->has_build_info = 1u;
    }
    if (cfg->read_local_ver) {
        if (gbt_hci_read_local_version(io, &st->local_ver, timeout_us) == GBT_HCI_OK) {
            st->has_local_ver = 1u;
        }
    }
    if (cfg->read_bd_addr) {
        if (gbt_hci_read_bd_addr(io, st->bdaddr, timeout_us) == GBT_HCI_OK) {
            st->has_bdaddr = 1u;
        }
    }
    if (cfg->read_le_buf_size) {
        if (gbt_hci_le_read_buffer_size(io, &st->le_buf_size, timeout_us) == GBT_HCI_OK) {
            st->has_le_buf_size = 1u;
        }
    }
    if (cfg->read_le_features) {
        if (gbt_hci_le_read_local_features(io, &st->le_local_features, timeout_us) == GBT_HCI_OK) {
            st->has_le_features = 1u;
        }
    }

    st->error = GBT_HCI_OK;
    return GBT_HCI_OK;
}

#ifdef __cplusplus
}
#endif
#endif
