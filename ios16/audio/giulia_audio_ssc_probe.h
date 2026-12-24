/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Freestanding SM8650 ADSP QRTR v1 + SSC Sensors (SNS_CLIENT_SVC 0x190)
 * read-only discovery & SUID probe codec.
 *
 * Runs over ADSP PAS 36+1 GLINK channel "IPCRTR" (zero MPSS / zero LUN 5).
 * Strictly integer-only (-mgeneral-regs-only, zero float/NEON, zero heap).
 */
#ifndef GIULIA_ADSP_SSC_PROBE_H
#define GIULIA_ADSP_SSC_PROBE_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* QRTR v1 framing constants */
#define GSSC_QRTR_VERSION_1         UINT32_C(1)
#define GSSC_QRTR_HDR_BYTES         UINT32_C(32)
#define GSSC_QRTR_CTRL_BYTES        UINT32_C(20)
#define GSSC_QRTR_NODE_LOCAL        UINT32_C(1)
#define GSSC_QRTR_NODE_BCAST        UINT32_C(0xffffffff)
#define GSSC_QRTR_PORT_CTRL         UINT32_C(0xfffffffe)
#define GSSC_QRTR_CLIENT_PORT       UINT32_C(0x4010)

#define GSSC_QRTR_TYPE_DATA         UINT32_C(1)
#define GSSC_QRTR_TYPE_HELLO        UINT32_C(2)
#define GSSC_QRTR_TYPE_BYE          UINT32_C(3)
#define GSSC_QRTR_TYPE_NEW_SERVER   UINT32_C(4)
#define GSSC_QRTR_TYPE_DEL_SERVER   UINT32_C(5)
#define GSSC_QRTR_TYPE_RESUME_TX    UINT32_C(7)

/* Known ADSP QMI services */
#define GSSC_QMI_SVC_RFSA           UINT32_C(0x001c)
#define GSSC_QMI_SVC_SERVREG_LOC    UINT32_C(0x0042)
#define GSSC_QMI_SVC_SNS_CLIENT     UINT32_C(0x0190) /* 400: Sensors SSC */
#define GSSC_QMI_SVC_TFTP           UINT32_C(0x1000) /* 4096: Storage RFS */

/* QMI SNS_CLIENT_SVC message IDs */
#define GSSC_QMI_CTRL_REQ           UINT8_C(0x00)
#define GSSC_QMI_CTRL_RSP           UINT8_C(0x02)
#define GSSC_QMI_CTRL_IND           UINT8_C(0x04)
#define GSSC_QMI_HDR_BYTES          UINT32_C(7)
#define GSSC_QMI_MSG_CLIENT_REQ     UINT16_C(0x0020)
#define GSSC_QMI_MSG_CLIENT_IND     UINT16_C(0x0022)
#define GSSC_QMI_TLV_PAYLOAD        UINT8_C(0x01)
#define GSSC_QMI_TLV_RESULT         UINT8_C(0x02)

/* Fixed SUID Lookup Sensor (Qualcomm SEE) */
#define GSSC_SUID_LOOKUP_LO         UINT64_C(0xabababababababab)
#define GSSC_SUID_LOOKUP_HI         UINT64_C(0xabababababababab)
#define GSSC_SNS_MSG_SUID_REQ       UINT32_C(512)
#define GSSC_SNS_MSG_SUID_EVENT     UINT32_C(768)
#define GSSC_SNS_MSG_DISABLE_REQ    UINT32_C(10)

#define GSSC_MAX_SERVICES           32u
#define GSSC_MAX_SUIDS              8u

struct gssc_qrtr_hdr {
    uint32_t version;
    uint32_t type;
    uint32_t src_node;
    uint32_t src_port;
    uint32_t confirm_rx;
    uint32_t size;
    uint32_t dst_node;
    uint32_t dst_port;
};

struct gssc_service_entry {
    uint32_t service;
    uint32_t instance;
    uint32_t node;
    uint32_t port;
};

struct gssc_suid {
    uint64_t lo;
    uint64_t hi;
};

struct gssc_discovery_state {
    uint32_t rx_packets;
    uint32_t rx_ctrl;
    uint32_t rx_data;
    uint32_t service_count;
    uint32_t sns_found;
    uint32_t sns_node;
    uint32_t sns_port;
    uint32_t sns_instance;
    uint32_t servreg_found;
    uint32_t rfsa_found;
    struct gssc_service_entry services[GSSC_MAX_SERVICES];
};

static inline uint16_t gssc_rd16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8u));
}

static inline uint32_t gssc_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8u) |
           ((uint32_t)p[2] << 16u) | ((uint32_t)p[3] << 24u);
}

static inline uint64_t gssc_rd64(const uint8_t *p)
{
    return (uint64_t)gssc_rd32(p) | ((uint64_t)gssc_rd32(p + 4u) << 32u);
}

static inline void gssc_wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8u) & 0xffu);
}

static inline void gssc_wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8u) & 0xffu);
    p[2] = (uint8_t)((v >> 16u) & 0xffu);
    p[3] = (uint8_t)((v >> 24u) & 0xffu);
}

static inline void gssc_wr64(uint8_t *p, uint64_t v)
{
    gssc_wr32(p, (uint32_t)(v & 0xffffffffu));
    gssc_wr32(p + 4u, (uint32_t)(v >> 32u));
}

static inline void gssc_zero(void *dst, size_t n)
{
    uint8_t *p = (uint8_t *)dst;
    size_t i;
    for (i = 0u; i < n; ++i)
        p[i] = 0u;
}

static inline size_t gssc_encode_qrtr_hdr(uint8_t *out, size_t cap,
                                          const struct gssc_qrtr_hdr *h)
{
    if (!out || !h || cap < (size_t)GSSC_QRTR_HDR_BYTES)
        return 0u;
    gssc_wr32(out + 0u, h->version);
    gssc_wr32(out + 4u, h->type);
    gssc_wr32(out + 8u, h->src_node);
    gssc_wr32(out + 12u, h->src_port);
    gssc_wr32(out + 16u, h->confirm_rx);
    gssc_wr32(out + 20u, h->size);
    gssc_wr32(out + 24u, h->dst_node);
    gssc_wr32(out + 28u, h->dst_port);
    return (size_t)GSSC_QRTR_HDR_BYTES;
}

static inline int gssc_decode_qrtr_hdr(const uint8_t *buf, size_t len,
                                       struct gssc_qrtr_hdr *h)
{
    if (!buf || !h || len < (size_t)GSSC_QRTR_HDR_BYTES)
        return -1;
    h->version    = gssc_rd32(buf + 0u);
    h->type       = gssc_rd32(buf + 4u);
    h->src_node   = gssc_rd32(buf + 8u);
    h->src_port   = gssc_rd32(buf + 12u);
    h->confirm_rx = gssc_rd32(buf + 16u);
    h->size       = gssc_rd32(buf + 20u);
    h->dst_node   = gssc_rd32(buf + 24u);
    h->dst_port   = gssc_rd32(buf + 28u);
    if (h->version != GSSC_QRTR_VERSION_1)
        return -2;
    if ((size_t)h->size > len - (size_t)GSSC_QRTR_HDR_BYTES)
        return -3;
    return 0;
}

/* Build a QRTR v1 HELLO control packet (52 bytes total). */
static inline size_t gssc_build_qrtr_hello(uint8_t *out, size_t cap)
{
    struct gssc_qrtr_hdr h;
    if (!out || cap < (size_t)(GSSC_QRTR_HDR_BYTES + GSSC_QRTR_CTRL_BYTES))
        return 0u;
    h.version = GSSC_QRTR_VERSION_1;
    h.type = GSSC_QRTR_TYPE_HELLO;
    h.src_node = GSSC_QRTR_NODE_LOCAL;
    h.src_port = GSSC_QRTR_PORT_CTRL;
    h.confirm_rx = 0u;
    h.size = GSSC_QRTR_CTRL_BYTES;
    h.dst_node = GSSC_QRTR_NODE_BCAST;
    h.dst_port = GSSC_QRTR_PORT_CTRL;
    gssc_encode_qrtr_hdr(out, cap, &h);
    gssc_zero(out + GSSC_QRTR_HDR_BYTES, GSSC_QRTR_CTRL_BYTES);
    gssc_wr32(out + GSSC_QRTR_HDR_BYTES, GSSC_QRTR_TYPE_HELLO);
    return (size_t)(GSSC_QRTR_HDR_BYTES + GSSC_QRTR_CTRL_BYTES);
}

/* Build a QRTR v1 RESUME_TX control packet (52 bytes total). */
static inline size_t gssc_build_qrtr_resume_tx(uint8_t *out, size_t cap,
                                               uint32_t remote_node,
                                               uint32_t remote_port)
{
    struct gssc_qrtr_hdr h;
    uint8_t *p;
    if (!out || cap < (size_t)(GSSC_QRTR_HDR_BYTES + GSSC_QRTR_CTRL_BYTES))
        return 0u;
    h.version = GSSC_QRTR_VERSION_1;
    h.type = GSSC_QRTR_TYPE_RESUME_TX;
    h.src_node = GSSC_QRTR_NODE_LOCAL;
    h.src_port = GSSC_QRTR_PORT_CTRL;
    h.confirm_rx = 0u;
    h.size = GSSC_QRTR_CTRL_BYTES;
    h.dst_node = remote_node;
    h.dst_port = GSSC_QRTR_PORT_CTRL;
    gssc_encode_qrtr_hdr(out, cap, &h);
    p = out + GSSC_QRTR_HDR_BYTES;
    gssc_zero(p, GSSC_QRTR_CTRL_BYTES);
    gssc_wr32(p + 0u, GSSC_QRTR_TYPE_RESUME_TX);
    gssc_wr32(p + 4u, remote_node);
    gssc_wr32(p + 8u, remote_port);
    return (size_t)(GSSC_QRTR_HDR_BYTES + GSSC_QRTR_CTRL_BYTES);
}

/* Process one incoming QRTR packet from ADSP "IPCRTR" GLINK channel.
 * Returns 1 if caller should send RESUME_TX to (hdr_out->src_node, hdr_out->src_port),
 * 0 on normal handling, <0 on malformed packet. */
static inline int gssc_feed_qrtr_packet(struct gssc_discovery_state *st,
                                        const uint8_t *pkt, size_t len,
                                        struct gssc_qrtr_hdr *hdr_out)
{
    struct gssc_qrtr_hdr h;
    const uint8_t *pay;
    int rc;

    if (!st || !pkt)
        return -1;
    rc = gssc_decode_qrtr_hdr(pkt, len, &h);
    if (rc != 0)
        return rc;
    if (hdr_out)
        *hdr_out = h;
    st->rx_packets++;
    pay = pkt + GSSC_QRTR_HDR_BYTES;

    if (h.type == GSSC_QRTR_TYPE_NEW_SERVER) {
        st->rx_ctrl++;
        if (h.size >= GSSC_QRTR_CTRL_BYTES) {
            uint32_t svc  = gssc_rd32(pay + 4u);
            uint32_t inst = gssc_rd32(pay + 8u);
            uint32_t node = gssc_rd32(pay + 12u);
            uint32_t port = gssc_rd32(pay + 16u);
            if (svc != 0u && st->service_count < GSSC_MAX_SERVICES) {
                uint32_t i;
                int dup = 0;
                for (i = 0u; i < st->service_count; ++i) {
                    if (st->services[i].service == svc &&
                        st->services[i].instance == inst &&
                        st->services[i].node == node &&
                        st->services[i].port == port) {
                        dup = 1;
                        break;
                    }
                }
                if (!dup) {
                    struct gssc_service_entry *e = &st->services[st->service_count++];
                    e->service = svc;
                    e->instance = inst;
                    e->node = node;
                    e->port = port;
                }
            }
            if (svc == GSSC_QMI_SVC_SNS_CLIENT) {
                st->sns_found = 1u;
                st->sns_node = node;
                st->sns_port = port;
                st->sns_instance = inst;
            } else if (svc == GSSC_QMI_SVC_SERVREG_LOC) {
                st->servreg_found = 1u;
            } else if (svc == GSSC_QMI_SVC_RFSA) {
                st->rfsa_found = 1u;
            }
        }
    } else if (h.type == GSSC_QRTR_TYPE_DATA) {
        st->rx_data++;
    } else {
        st->rx_ctrl++;
    }

    return (h.confirm_rx != 0u) ? 1 : 0;
}

static inline size_t gssc_pb_put_varint(uint8_t *out, size_t cap, size_t pos, uint64_t val)
{
    do {
        uint8_t b = (uint8_t)(val & 0x7fu);
        val >>= 7u;
        if (val != 0u)
            b |= 0x80u;
        if (pos >= cap)
            return 0u;
        out[pos++] = b;
    } while (val != 0u);
    return pos;
}

/* Encode a complete QRTR+QMI SNS_CLIENT_REQ (0x0020) carrying SNS_SUID_REQ (512)
 * for a named sensor data_type (e.g. "accel", "gyro", "ambient_light").
 * Returns total QRTR packet length in bytes, or 0 on error. */
static inline size_t gssc_build_suid_req_packet(uint8_t *out, size_t cap,
                                                uint32_t dst_node, uint32_t dst_port,
                                                uint16_t txn_id,
                                                const char *data_type)
{
    uint8_t pb[128];
    uint8_t suid_req[64];
    uint8_t std_req[80];
    size_t dt_len = 0u;
    size_t sr_pos = 0u, std_pos = 0u, pb_pos = 0u;
    size_t qmi_len, total_len, i;
    struct gssc_qrtr_hdr h;
    uint8_t *q;

    if (!out || !data_type)
        return 0u;
    while (data_type[dt_len] != '\0') {
        if (dt_len >= 48u)
            return 0u;
        dt_len++;
    }
    if (dt_len == 0u)
        return 0u;

    /* 1. sns_suid_req: field 1 string data_type (tag 0x0a), field 2 bool register_updates=0 (0x10 0x00) */
    suid_req[sr_pos++] = 0x0au;
    suid_req[sr_pos++] = (uint8_t)dt_len;
    for (i = 0u; i < dt_len; ++i)
        suid_req[sr_pos++] = (uint8_t)data_type[i];
    suid_req[sr_pos++] = 0x10u;
    suid_req[sr_pos++] = 0x00u;

    /* 2. sns_std_request: field 3 bytes payload (tag 0x1a) = suid_req */
    std_req[std_pos++] = 0x1au;
    std_req[std_pos++] = (uint8_t)sr_pos;
    for (i = 0u; i < sr_pos; ++i)
        std_req[std_pos++] = suid_req[i];

    /* 3. sns_client_request_msg:
     *    field 1 (0x0a) suid = { field 1 fixed64 lo (0x09), field 2 fixed64 hi (0x11) } (18 bytes)
     *    field 2 (0x10) msg_id = 512 (varint)
     *    field 3 (0x1a) susp_config = { field 1 varint 0 (0x08 0x00) } (2 bytes)
     *    field 4 (0x22) request = std_req */
    pb[pb_pos++] = 0x0au;
    pb[pb_pos++] = 18u;
    pb[pb_pos++] = 0x09u;
    gssc_wr64(pb + pb_pos, GSSC_SUID_LOOKUP_LO);
    pb_pos += 8u;
    pb[pb_pos++] = 0x11u;
    gssc_wr64(pb + pb_pos, GSSC_SUID_LOOKUP_HI);
    pb_pos += 8u;

    pb[pb_pos++] = 0x10u;
    pb_pos = gssc_pb_put_varint(pb, sizeof(pb), pb_pos, GSSC_SNS_MSG_SUID_REQ);
    if (pb_pos == 0u)
        return 0u;

    pb[pb_pos++] = 0x1au;
    pb[pb_pos++] = 2u;
    pb[pb_pos++] = 0x08u;
    pb[pb_pos++] = 0x00u;

    if (pb_pos + 2u + std_pos > sizeof(pb))
        return 0u;
    pb[pb_pos++] = 0x22u;
    pb[pb_pos++] = (uint8_t)std_pos;
    for (i = 0u; i < std_pos; ++i)
        pb[pb_pos++] = std_req[i];

    /* 4. QMI header (7 bytes) + TLV 0x01 (3 bytes + pb_pos) */
    qmi_len = (size_t)GSSC_QMI_HDR_BYTES + 3u + pb_pos;
    total_len = (size_t)GSSC_QRTR_HDR_BYTES + qmi_len;
    if (total_len > cap)
        return 0u;

    h.version = GSSC_QRTR_VERSION_1;
    h.type = GSSC_QRTR_TYPE_DATA;
    h.src_node = GSSC_QRTR_NODE_LOCAL;
    h.src_port = GSSC_QRTR_CLIENT_PORT;
    h.confirm_rx = 0u;
    h.size = (uint32_t)qmi_len;
    h.dst_node = dst_node;
    h.dst_port = dst_port;
    gssc_encode_qrtr_hdr(out, cap, &h);

    q = out + GSSC_QRTR_HDR_BYTES;
    q[0] = GSSC_QMI_CTRL_REQ;
    gssc_wr16(q + 1u, txn_id);
    gssc_wr16(q + 3u, GSSC_QMI_MSG_CLIENT_REQ);
    gssc_wr16(q + 5u, (uint16_t)(3u + pb_pos));
    q[7] = GSSC_QMI_TLV_PAYLOAD;
    gssc_wr16(q + 8u, (uint16_t)pb_pos);
    for (i = 0u; i < pb_pos; ++i)
        q[10u + i] = pb[i];
    return total_len;
}

#ifdef __cplusplus
}
#endif

#endif /* GIULIA_ADSP_SSC_PROBE_H */
