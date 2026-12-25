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

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"
#if defined(__cplusplus)
#pragma clang diagnostic ignored "-Wc++98-compat-pedantic"
#endif
#endif

#ifdef __cplusplus
#define GSSC_NULL nullptr
extern "C" {
#else
#define GSSC_NULL NULL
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
#define GSSC_SUID_LOOKUP_LO             UINT64_C(0xabababababababab)
#define GSSC_SUID_LOOKUP_HI             UINT64_C(0xabababababababab)
#define GSSC_SNS_MSG_SUID_REQ           UINT32_C(512)
#define GSSC_SNS_MSG_SUID_EVENT         UINT32_C(768)
#define GSSC_SNS_MSG_DISABLE_REQ        UINT32_C(10)
#define GSSC_SNS_MSG_STD_SENSOR_CONFIG  UINT32_C(513)
#define GSSC_SNS_MSG_STD_ON_CHANGE_CONFIG UINT32_C(514)
#define GSSC_SNS_MSG_STD_SENSOR_EVENT   UINT32_C(1025)

/* IEEE-754 binary32 sample rates (little-endian bit patterns, zero float) */
#define GSSC_F32_10HZ_BITS              UINT32_C(0x41200000)
#define GSSC_F32_50HZ_BITS              UINT32_C(0x42480000)

#define GSSC_MAX_SERVICES               32u
#define GSSC_MAX_SUIDS                  8u
#define GSSC_MAX_DATA_TYPE_LEN          48u
#define GSSC_MAX_SAMPLE_VALUES          4u

#define GSSC_QMI_TLV_CLIENT_ID          UINT8_C(0x10)
#define GSSC_QMI_TLV_SNS_RESULT         UINT8_C(0x11)

#define GSSC_PB_WIRE_VARINT             UINT32_C(0)
#define GSSC_PB_WIRE_64BIT              UINT32_C(1)
#define GSSC_PB_WIRE_LEN                UINT32_C(2)
#define GSSC_PB_WIRE_32BIT              UINT32_C(5)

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

struct gssc_qmi_client_rsp {
    uint64_t client_id;
    uint32_t has_client_id;
    uint32_t has_sns_result;
    uint32_t sns_result;
    uint16_t txn_id;
    uint16_t msg_id;
    uint16_t qmi_result;
    uint16_t qmi_error;
};

struct gssc_suid_event_result {
    char data_type[GSSC_MAX_DATA_TYPE_LEN];
    uint32_t suid_count;
    uint32_t msg_id;
    struct gssc_suid suids[GSSC_MAX_SUIDS];
};

struct gssc_sensor_sample {
    struct gssc_suid suid;
    uint64_t timestamp;
    uint32_t msg_id;
    uint32_t status;
    uint32_t value_count;
    uint32_t values_f32_bits[GSSC_MAX_SAMPLE_VALUES];
    int32_t values_milli[GSSC_MAX_SAMPLE_VALUES];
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

/* Pure integer IEEE-754 binary32 -> signed milli-units (round to nearest, ties to even).
 * Returns 0 on finite normal/subnormal/zero, -1 on NaN/Inf/overflow/NULL. */
static inline int gssc_f32_bits_to_milli(uint32_t bits, int32_t *out_milli)
{
    uint32_t sign;
    uint32_t exp_bits;
    uint32_t frac;
    uint32_t sig;
    uint32_t shift;
    uint64_t num;
    uint64_t q;

    if (!out_milli)
        return -1;

    *out_milli = 0;
    sign = (bits >> 31u) & 1u;
    exp_bits = (bits >> 23u) & 0xffu;
    frac = bits & UINT32_C(0x7fffff);

    if (exp_bits == 0xffu)
        return -1; /* NaN or Inf */
    if (exp_bits == 0u)
        return 0;  /* +0.0, -0.0, or subnormal (|v * 1000| < 1e-34) */
    if (exp_bits >= 149u)
        return -1; /* >= 2^22 = 4194304.0 -> *1000 overflows int32_t */
    if (exp_bits < 110u)
        return 0;  /* < 2^-17 -> *1000 < 0.008, rounds to 0 */

    sig = UINT32_C(0x800000) | frac;
    num = (uint64_t)sig * UINT64_C(1000);
    shift = 150u - exp_bits; /* in [2, 40] */

    if (shift >= 35u) {
        q = 0u;
    } else {
        uint64_t rem;
        uint64_t half;
        q = num >> shift;
        rem = num & ((UINT64_C(1) << shift) - UINT64_C(1));
        half = UINT64_C(1) << (shift - 1u);
        if (rem > half || (rem == half && (q & UINT64_C(1)) != 0u))
            q++;
    }

    if (sign == 0u) {
        if (q > UINT64_C(2147483647))
            return -1;
        *out_milli = (int32_t)q;
    } else {
        if (q > UINT64_C(2147483648))
            return -1;
        if (q == UINT64_C(2147483648))
            *out_milli = INT32_MIN;
        else
            *out_milli = -(int32_t)q;
    }
    return 0;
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

/* Read an unsigned base-128 protobuf varint with strict bounds and 64-bit overflow checks. */
static inline int gssc_pb_get_varint(const uint8_t *buf, size_t len,
                                     size_t *pos, uint64_t *val_out)
{
    size_t p;
    uint64_t acc = 0u;
    uint32_t i;

    if (!buf || !pos || !val_out || *pos >= len)
        return -1;

    p = *pos;
    for (i = 0u; i < 10u; ++i) {
        uint8_t b;
        if (p >= len)
            return -1;
        b = buf[p++];
        if (i == 9u && b > 1u)
            return -1;
        acc |= ((uint64_t)(b & 0x7fu)) << (i * 7u);
        if ((b & 0x80u) == 0u) {
            *pos = p;
            *val_out = acc;
            return 0;
        }
    }
    return -1;
}

/* Skip one protobuf field payload according to wire_type (0, 1, 2, 5). */
static inline int gssc_pb_skip_field(const uint8_t *buf, size_t len,
                                     size_t *pos, uint32_t wire_type)
{
    uint64_t tmp;

    if (!buf || !pos || *pos > len)
        return -1;

    switch (wire_type) {
    case GSSC_PB_WIRE_VARINT:
        return gssc_pb_get_varint(buf, len, pos, &tmp);
    case GSSC_PB_WIRE_64BIT:
        if (len - *pos < 8u)
            return -1;
        *pos += 8u;
        return 0;
    case GSSC_PB_WIRE_LEN:
        if (gssc_pb_get_varint(buf, len, pos, &tmp) != 0)
            return -1;
        if (tmp > (uint64_t)(len - *pos))
            return -1;
        *pos += (size_t)tmp;
        return 0;
    case GSSC_PB_WIRE_32BIT:
        if (len - *pos < 4u)
            return -1;
        *pos += 4u;
        return 0;
    default:
        return -1;
    }
}

static inline int gssc_pb_get_tag(const uint8_t *buf, size_t len, size_t *pos,
                                  uint32_t *field_num_out, uint32_t *wire_type_out)
{
    uint64_t tag;
    uint64_t fnum;

    if (gssc_pb_get_varint(buf, len, pos, &tag) != 0)
        return -1;
    fnum = tag >> 3u;
    if (fnum == 0u || fnum > UINT64_C(0x1fffffff))
        return -1;
    *field_num_out = (uint32_t)fnum;
    *wire_type_out = (uint32_t)(tag & 0x7u);
    return 0;
}

static inline int gssc_pb_get_slice(const uint8_t *buf, size_t len, size_t *pos,
                                    const uint8_t **slice_out, size_t *slice_len_out)
{
    uint64_t slen;

    if (gssc_pb_get_varint(buf, len, pos, &slen) != 0)
        return -1;
    if (slen > (uint64_t)(len - *pos))
        return -1;
    *slice_out = buf + *pos;
    *slice_len_out = (size_t)slen;
    *pos += (size_t)slen;
    return 0;
}

static inline int gssc_pb_parse_suid(const uint8_t *buf, size_t len, struct gssc_suid *out)
{
    size_t pos = 0u;

    if (!buf || !out)
        return -1;
    gssc_zero(out, sizeof(*out));
    while (pos < len) {
        uint32_t fnum = 0u;
        uint32_t wtype = 0u;
        if (gssc_pb_get_tag(buf, len, &pos, &fnum, &wtype) != 0)
            return -1;
        if (fnum == 1u) {
            if (wtype != GSSC_PB_WIRE_64BIT || len - pos < 8u)
                return -1;
            out->lo = gssc_rd64(buf + pos);
            pos += 8u;
        } else if (fnum == 2u) {
            if (wtype != GSSC_PB_WIRE_64BIT || len - pos < 8u)
                return -1;
            out->hi = gssc_rd64(buf + pos);
            pos += 8u;
        } else {
            if (gssc_pb_skip_field(buf, len, &pos, wtype) != 0)
                return -1;
        }
    }
    return 0;
}

static inline int gssc_qmi_validate_hdr(const uint8_t *qrtr_pkt, size_t len,
                                        uint8_t expected_ctrl, uint16_t expected_msg_id,
                                        uint16_t *txn_out,
                                        const uint8_t **tlvs_out, size_t *tlvs_len_out)
{
    struct gssc_qrtr_hdr h;
    const uint8_t *q;
    uint16_t qmi_msg_id;
    uint16_t qmi_len;

    if (!qrtr_pkt || !tlvs_out || !tlvs_len_out)
        return -1;
    if (gssc_decode_qrtr_hdr(qrtr_pkt, len, &h) != 0)
        return -1;
    if (h.type != GSSC_QRTR_TYPE_DATA || h.size < GSSC_QMI_HDR_BYTES)
        return -1;

    q = qrtr_pkt + GSSC_QRTR_HDR_BYTES;
    if (q[0] != expected_ctrl)
        return -1;
    qmi_msg_id = gssc_rd16(q + 3u);
    if (qmi_msg_id != expected_msg_id)
        return -1;
    qmi_len = gssc_rd16(q + 5u);
    if ((size_t)GSSC_QMI_HDR_BYTES + (size_t)qmi_len > (size_t)h.size)
        return -1;

    if (txn_out)
        *txn_out = gssc_rd16(q + 1u);
    *tlvs_out = q + GSSC_QMI_HDR_BYTES;
    *tlvs_len_out = (size_t)qmi_len;
    return 0;
}

static inline int gssc_qmi_find_tlv(const uint8_t *tlvs, size_t tlvs_len,
                                    uint8_t target_type,
                                    const uint8_t **val_out, size_t *val_len_out)
{
    size_t pos = 0u;
    int found = 0;

    if (!tlvs || !val_out || !val_len_out)
        return -1;
    *val_out = GSSC_NULL;
    *val_len_out = 0u;

    while (pos < tlvs_len) {
        uint8_t ttype;
        uint16_t tlen;
        if (tlvs_len - pos < 3u)
            return -1;
        ttype = tlvs[pos];
        tlen = gssc_rd16(tlvs + pos + 1u);
        pos += 3u;
        if ((size_t)tlen > tlvs_len - pos)
            return -1;
        if (ttype == target_type && !found) {
            *val_out = tlvs + pos;
            *val_len_out = (size_t)tlen;
            found = 1;
        }
        pos += (size_t)tlen;
    }
    return found ? 0 : -1;
}

/* Decode QMI SNS_CLIENT_REQ response (ctrl=0x02, msg_id=0x0020) and TLV 0x02 result. */
static inline int gssc_decode_qmi_client_rsp(const uint8_t *qrtr_pkt, size_t len,
                                             struct gssc_qmi_client_rsp *out)
{
    const uint8_t *tlvs = GSSC_NULL;
    size_t tlvs_len = 0u;
    size_t pos = 0u;
    uint16_t txn_id = 0u;
    int saw_result = 0;

    if (!qrtr_pkt || !out)
        return -1;
    gssc_zero(out, sizeof(*out));

    if (gssc_qmi_validate_hdr(qrtr_pkt, len, GSSC_QMI_CTRL_RSP, GSSC_QMI_MSG_CLIENT_REQ,
                              &txn_id, &tlvs, &tlvs_len) != 0)
        return -1;

    out->txn_id = txn_id;
    out->msg_id = GSSC_QMI_MSG_CLIENT_REQ;

    while (pos < tlvs_len) {
        uint8_t ttype;
        uint16_t tlen;
        if (tlvs_len - pos < 3u)
            return -1;
        ttype = tlvs[pos];
        tlen = gssc_rd16(tlvs + pos + 1u);
        pos += 3u;
        if ((size_t)tlen > tlvs_len - pos)
            return -1;

        if (ttype == GSSC_QMI_TLV_RESULT) {
            if (tlen != 4u)
                return -1;
            out->qmi_result = gssc_rd16(tlvs + pos);
            out->qmi_error = gssc_rd16(tlvs + pos + 2u);
            saw_result = 1;
        } else if (ttype == GSSC_QMI_TLV_CLIENT_ID) {
            if (tlen != 8u)
                return -1;
            out->has_client_id = 1u;
            out->client_id = gssc_rd64(tlvs + pos);
        } else if (ttype == GSSC_QMI_TLV_SNS_RESULT) {
            if (tlen != 4u)
                return -1;
            out->has_sns_result = 1u;
            out->sns_result = gssc_rd32(tlvs + pos);
        }
        pos += (size_t)tlen;
    }

    return saw_result ? 0 : -1;
}

static inline int gssc_pb_parse_suid_event_payload(const uint8_t *buf, size_t len,
                                                   struct gssc_suid_event_result *out)
{
    size_t pos = 0u;

    while (pos < len) {
        uint32_t fnum = 0u;
        uint32_t wtype = 0u;
        if (gssc_pb_get_tag(buf, len, &pos, &fnum, &wtype) != 0)
            return -1;
        if (fnum == 1u) {
            const uint8_t *s = GSSC_NULL;
            size_t slen = 0u;
            size_t copy_len;
            size_t i;
            if (wtype != GSSC_PB_WIRE_LEN ||
                gssc_pb_get_slice(buf, len, &pos, &s, &slen) != 0)
                return -1;
            copy_len = (slen < (size_t)(GSSC_MAX_DATA_TYPE_LEN - 1u))
                           ? slen
                           : (size_t)(GSSC_MAX_DATA_TYPE_LEN - 1u);
            for (i = 0u; i < copy_len; ++i)
                out->data_type[i] = (char)s[i];
            out->data_type[copy_len] = '\0';
        } else if (fnum == 2u) {
            const uint8_t *s = GSSC_NULL;
            size_t slen = 0u;
            struct gssc_suid parsed_suid;
            if (wtype != GSSC_PB_WIRE_LEN ||
                gssc_pb_get_slice(buf, len, &pos, &s, &slen) != 0)
                return -1;
            if (gssc_pb_parse_suid(s, slen, &parsed_suid) != 0)
                return -1;
            if (out->suid_count < GSSC_MAX_SUIDS)
                out->suids[out->suid_count++] = parsed_suid;
        } else {
            if (gssc_pb_skip_field(buf, len, &pos, wtype) != 0)
                return -1;
        }
    }
    return 0;
}

static inline int gssc_pb_parse_client_event(const uint8_t *buf, size_t len,
                                             uint32_t *msg_id_out,
                                             uint64_t *ts_out,
                                             const uint8_t **pay_out,
                                             size_t *pay_len_out)
{
    size_t pos = 0u;
    uint32_t msg_id = 0u;
    uint64_t ts = 0u;
    const uint8_t *pay = GSSC_NULL;
    size_t pay_len = 0u;
    int has_msg_id = 0;

    while (pos < len) {
        uint32_t fnum = 0u;
        uint32_t wtype = 0u;
        uint64_t v = 0u;
        if (gssc_pb_get_tag(buf, len, &pos, &fnum, &wtype) != 0)
            return -1;
        if (fnum == 1u) {
            if (wtype != GSSC_PB_WIRE_VARINT ||
                gssc_pb_get_varint(buf, len, &pos, &v) != 0 ||
                v > UINT64_C(0xffffffff))
                return -1;
            msg_id = (uint32_t)v;
            has_msg_id = 1;
        } else if (fnum == 2u) {
            if (wtype != GSSC_PB_WIRE_VARINT ||
                gssc_pb_get_varint(buf, len, &pos, &v) != 0)
                return -1;
            ts = v;
        } else if (fnum == 3u) {
            if (wtype != GSSC_PB_WIRE_LEN ||
                gssc_pb_get_slice(buf, len, &pos, &pay, &pay_len) != 0)
                return -1;
        } else {
            if (gssc_pb_skip_field(buf, len, &pos, wtype) != 0)
                return -1;
        }
    }
    if (!has_msg_id)
        return -1;
    *msg_id_out = msg_id;
    *ts_out = ts;
    *pay_out = pay;
    *pay_len_out = pay_len;
    return 0;
}

/* Decode QMI SNS_CLIENT_IND (0x0022) containing sns_client_event_msg -> sns_suid_event (768).
 * Returns 0 on success, -1 on malformed/wrong packet or missing SUID event. */
static inline int gssc_decode_qmi_suid_ind(const uint8_t *qrtr_pkt, size_t len,
                                           struct gssc_suid_event_result *out)
{
    const uint8_t *tlvs = GSSC_NULL;
    const uint8_t *pb = GSSC_NULL;
    size_t tlvs_len = 0u;
    size_t pb_len = 0u;
    size_t pos = 0u;
    int found_suid_event = 0;

    if (!qrtr_pkt || !out)
        return -1;
    gssc_zero(out, sizeof(*out));

    if (gssc_qmi_validate_hdr(qrtr_pkt, len, GSSC_QMI_CTRL_IND, GSSC_QMI_MSG_CLIENT_IND,
                              GSSC_NULL, &tlvs, &tlvs_len) != 0)
        return -1;
    if (gssc_qmi_find_tlv(tlvs, tlvs_len, GSSC_QMI_TLV_PAYLOAD, &pb, &pb_len) != 0)
        return -1;

    while (pos < pb_len) {
        uint32_t fnum = 0u;
        uint32_t wtype = 0u;
        if (gssc_pb_get_tag(pb, pb_len, &pos, &fnum, &wtype) != 0)
            return -1;
        if (fnum == 1u) {
            const uint8_t *s = GSSC_NULL;
            size_t slen = 0u;
            struct gssc_suid hdr_suid;
            if (wtype != GSSC_PB_WIRE_LEN ||
                gssc_pb_get_slice(pb, pb_len, &pos, &s, &slen) != 0)
                return -1;
            if (gssc_pb_parse_suid(s, slen, &hdr_suid) != 0)
                return -1;
        } else if (fnum == 2u) {
            const uint8_t *ev = GSSC_NULL;
            const uint8_t *ev_pay = GSSC_NULL;
            size_t ev_len = 0u;
            size_t ev_pay_len = 0u;
            uint32_t ev_msg_id = 0u;
            uint64_t ev_ts = 0u;
            if (wtype != GSSC_PB_WIRE_LEN ||
                gssc_pb_get_slice(pb, pb_len, &pos, &ev, &ev_len) != 0)
                return -1;
            if (gssc_pb_parse_client_event(ev, ev_len, &ev_msg_id, &ev_ts,
                                           &ev_pay, &ev_pay_len) != 0)
                return -1;
            if (ev_msg_id == GSSC_SNS_MSG_SUID_EVENT) {
                if (!ev_pay)
                    return -1;
                gssc_zero(out, sizeof(*out));
                out->msg_id = ev_msg_id;
                if (gssc_pb_parse_suid_event_payload(ev_pay, ev_pay_len, out) != 0)
                    return -1;
                found_suid_event = 1;
            }
        } else {
            if (gssc_pb_skip_field(pb, pb_len, &pos, wtype) != 0)
                return -1;
        }
    }

    return found_suid_event ? 0 : -1;
}

static inline int gssc_pb_parse_sensor_event_payload(const uint8_t *buf, size_t len,
                                                     struct gssc_sensor_sample *out)
{
    size_t pos = 0u;

    while (pos < len) {
        uint32_t fnum = 0u;
        uint32_t wtype = 0u;
        if (gssc_pb_get_tag(buf, len, &pos, &fnum, &wtype) != 0)
            return -1;
        if (fnum == 1u) {
            if (wtype == GSSC_PB_WIRE_LEN) {
                const uint8_t *packed = GSSC_NULL;
                size_t plen = 0u;
                size_t off;
                if (gssc_pb_get_slice(buf, len, &pos, &packed, &plen) != 0)
                    return -1;
                if ((plen % 4u) != 0u)
                    return -1;
                for (off = 0u; off < plen; off += 4u) {
                    uint32_t bits = gssc_rd32(packed + off);
                    int32_t milli = 0;
                    if (gssc_f32_bits_to_milli(bits, &milli) != 0)
                        return -1;
                    if (out->value_count < GSSC_MAX_SAMPLE_VALUES) {
                        out->values_f32_bits[out->value_count] = bits;
                        out->values_milli[out->value_count] = milli;
                        out->value_count++;
                    }
                }
            } else if (wtype == GSSC_PB_WIRE_32BIT) {
                uint32_t bits;
                int32_t milli = 0;
                if (len - pos < 4u)
                    return -1;
                bits = gssc_rd32(buf + pos);
                pos += 4u;
                if (gssc_f32_bits_to_milli(bits, &milli) != 0)
                    return -1;
                if (out->value_count < GSSC_MAX_SAMPLE_VALUES) {
                    out->values_f32_bits[out->value_count] = bits;
                    out->values_milli[out->value_count] = milli;
                    out->value_count++;
                }
            } else {
                return -1;
            }
        } else if (fnum == 2u) {
            uint64_t v = 0u;
            if (wtype != GSSC_PB_WIRE_VARINT ||
                gssc_pb_get_varint(buf, len, &pos, &v) != 0 ||
                v > UINT64_C(0xffffffff))
                return -1;
            out->status = (uint32_t)v;
        } else {
            if (gssc_pb_skip_field(buf, len, &pos, wtype) != 0)
                return -1;
        }
    }
    return 0;
}

/* Decode QMI SNS_CLIENT_IND (0x0022) containing sns_client_event_msg -> sns_std_sensor_event (1025).
 * Supports both packed (wire type 2) and unpacked (wire type 5) float data fields. */
static inline int gssc_decode_qmi_sensor_sample_ind(const uint8_t *qrtr_pkt, size_t len,
                                                    struct gssc_sensor_sample *out)
{
    const uint8_t *tlvs = GSSC_NULL;
    const uint8_t *pb = GSSC_NULL;
    size_t tlvs_len = 0u;
    size_t pb_len = 0u;
    size_t pos = 0u;
    struct gssc_suid msg_suid;
    int found_sample = 0;

    if (!qrtr_pkt || !out)
        return -1;
    gssc_zero(out, sizeof(*out));
    gssc_zero(&msg_suid, sizeof(msg_suid));

    if (gssc_qmi_validate_hdr(qrtr_pkt, len, GSSC_QMI_CTRL_IND, GSSC_QMI_MSG_CLIENT_IND,
                              GSSC_NULL, &tlvs, &tlvs_len) != 0)
        return -1;
    if (gssc_qmi_find_tlv(tlvs, tlvs_len, GSSC_QMI_TLV_PAYLOAD, &pb, &pb_len) != 0)
        return -1;

    while (pos < pb_len) {
        uint32_t fnum = 0u;
        uint32_t wtype = 0u;
        if (gssc_pb_get_tag(pb, pb_len, &pos, &fnum, &wtype) != 0)
            return -1;
        if (fnum == 1u) {
            const uint8_t *s = GSSC_NULL;
            size_t slen = 0u;
            if (wtype != GSSC_PB_WIRE_LEN ||
                gssc_pb_get_slice(pb, pb_len, &pos, &s, &slen) != 0)
                return -1;
            if (gssc_pb_parse_suid(s, slen, &msg_suid) != 0)
                return -1;
        } else if (fnum == 2u) {
            const uint8_t *ev = GSSC_NULL;
            const uint8_t *ev_pay = GSSC_NULL;
            size_t ev_len = 0u;
            size_t ev_pay_len = 0u;
            uint32_t ev_msg_id = 0u;
            uint64_t ev_ts = 0u;
            if (wtype != GSSC_PB_WIRE_LEN ||
                gssc_pb_get_slice(pb, pb_len, &pos, &ev, &ev_len) != 0)
                return -1;
            if (gssc_pb_parse_client_event(ev, ev_len, &ev_msg_id, &ev_ts,
                                           &ev_pay, &ev_pay_len) != 0)
                return -1;
            if (ev_msg_id == GSSC_SNS_MSG_STD_SENSOR_EVENT) {
                if (!ev_pay)
                    return -1;
                gssc_zero(out, sizeof(*out));
                out->msg_id = ev_msg_id;
                out->timestamp = ev_ts;
                if (gssc_pb_parse_sensor_event_payload(ev_pay, ev_pay_len, out) != 0)
                    return -1;
                found_sample = 1;
            }
        } else {
            if (gssc_pb_skip_field(pb, pb_len, &pos, wtype) != 0)
                return -1;
        }
    }

    if (!found_sample)
        return -1;
    out->suid = msg_suid;
    return 0;
}

static inline size_t gssc_build_client_req_packet(uint8_t *out, size_t cap,
                                                  uint32_t dst_node, uint32_t dst_port,
                                                  uint16_t txn_id,
                                                  const struct gssc_suid *suid,
                                                  uint32_t msg_id,
                                                  const uint8_t *event_payload,
                                                  size_t event_payload_len)
{
    uint8_t pb[128];
    uint8_t std_req[80];
    size_t std_pos = 0u, pb_pos = 0u;
    size_t qmi_len, total_len, i;
    struct gssc_qrtr_hdr h;
    uint8_t *q;

    if (!out || !suid)
        return 0u;
    if (event_payload_len > 0u && !event_payload)
        return 0u;

    /* sns_std_request: optional field 3 bytes payload (tag 0x1a) */
    if (event_payload_len > 0u) {
        std_req[std_pos++] = 0x1au;
        std_pos = gssc_pb_put_varint(std_req, sizeof(std_req), std_pos,
                                     (uint64_t)event_payload_len);
        if (std_pos == 0u || std_pos + event_payload_len > sizeof(std_req))
            return 0u;
        for (i = 0u; i < event_payload_len; ++i)
            std_req[std_pos++] = event_payload[i];
    }

    /* sns_client_request_msg:
     * field 1 (0x0a) suid = { field 1 fixed64 lo (0x09), field 2 fixed64 hi (0x11) } (18 bytes)
     * field 2 (0x10) msg_id (varint)
     * field 3 (0x1a) susp_config = { field 1 varint 0 (0x08 0x00) } (2 bytes)
     * field 4 (0x22) request = std_req */
    pb[pb_pos++] = 0x0au;
    pb[pb_pos++] = 18u;
    pb[pb_pos++] = 0x09u;
    gssc_wr64(pb + pb_pos, suid->lo);
    pb_pos += 8u;
    pb[pb_pos++] = 0x11u;
    gssc_wr64(pb + pb_pos, suid->hi);
    pb_pos += 8u;

    pb[pb_pos++] = 0x10u;
    pb_pos = gssc_pb_put_varint(pb, sizeof(pb), pb_pos, (uint64_t)msg_id);
    if (pb_pos == 0u || pb_pos + 6u > sizeof(pb))
        return 0u;

    pb[pb_pos++] = 0x1au;
    pb[pb_pos++] = 2u;
    pb[pb_pos++] = 0x08u;
    pb[pb_pos++] = 0x00u;

    pb[pb_pos++] = 0x22u;
    pb_pos = gssc_pb_put_varint(pb, sizeof(pb), pb_pos, (uint64_t)std_pos);
    if (pb_pos == 0u || pb_pos + std_pos > sizeof(pb))
        return 0u;
    for (i = 0u; i < std_pos; ++i)
        pb[pb_pos++] = std_req[i];

    /* QMI header (7 bytes) + TLV 0x01 (3 bytes + pb_pos) */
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

/* Encode a complete QRTR+QMI SNS_CLIENT_REQ (0x0020) carrying SNS_SUID_REQ (512)
 * for a named sensor data_type (e.g. "accel", "gyro", "ambient_light").
 * Returns total QRTR packet length in bytes, or 0 on error. */
static inline size_t gssc_build_suid_req_packet(uint8_t *out, size_t cap,
                                                uint32_t dst_node, uint32_t dst_port,
                                                uint16_t txn_id,
                                                const char *data_type)
{
    uint8_t suid_req[64];
    struct gssc_suid lookup_suid;
    size_t dt_len = 0u;
    size_t sr_pos = 0u, i;

    if (!out || !data_type)
        return 0u;
    while (data_type[dt_len] != '\0') {
        if (dt_len >= GSSC_MAX_DATA_TYPE_LEN)
            return 0u;
        dt_len++;
    }
    if (dt_len == 0u)
        return 0u;

    /* sns_suid_req: field 1 string data_type (tag 0x0a), field 2 bool register_updates=0 (0x10 0x00) */
    suid_req[sr_pos++] = 0x0au;
    suid_req[sr_pos++] = (uint8_t)dt_len;
    for (i = 0u; i < dt_len; ++i)
        suid_req[sr_pos++] = (uint8_t)data_type[i];
    suid_req[sr_pos++] = 0x10u;
    suid_req[sr_pos++] = 0x00u;

    lookup_suid.lo = GSSC_SUID_LOOKUP_LO;
    lookup_suid.hi = GSSC_SUID_LOOKUP_HI;
    return gssc_build_client_req_packet(out, cap, dst_node, dst_port, txn_id,
                                        &lookup_suid, GSSC_SNS_MSG_SUID_REQ,
                                        suid_req, sr_pos);
}

/* Encode QRTR+QMI SNS_CLIENT_REQ (0x0020) for SNS_STD_SENSOR_CONFIG (513, on_change==0)
 * or SNS_STD_ON_CHANGE_CONFIG (514, on_change!=0) targeting a resolved sensor SUID. */
static inline size_t gssc_build_sensor_config_packet(uint8_t *out, size_t cap,
                                                     uint32_t dst_node, uint32_t dst_port,
                                                     uint16_t txn_id,
                                                     const struct gssc_suid *suid,
                                                     uint32_t sample_rate_f32_bits,
                                                     uint32_t on_change)
{
    uint8_t cfg[5];

    if (on_change != 0u) {
        return gssc_build_client_req_packet(out, cap, dst_node, dst_port, txn_id,
                                            suid, GSSC_SNS_MSG_STD_ON_CHANGE_CONFIG,
                                            GSSC_NULL, 0u);
    }

    /* sns_std_sensor_config: field 1 fixed32 sample_rate (tag 0x0d + 4-byte LE float bits) */
    cfg[0] = 0x0du;
    gssc_wr32(cfg + 1u, sample_rate_f32_bits);
    return gssc_build_client_req_packet(out, cap, dst_node, dst_port, txn_id,
                                        suid, GSSC_SNS_MSG_STD_SENSOR_CONFIG,
                                        cfg, sizeof(cfg));
}

/* Encode QRTR+QMI SNS_CLIENT_REQ (0x0020) for GSSC_SNS_MSG_DISABLE_REQ (10)
 * to cleanly stop streaming on a sensor SUID. */
static inline size_t gssc_build_disable_req_packet(uint8_t *out, size_t cap,
                                                   uint32_t dst_node, uint32_t dst_port,
                                                   uint16_t txn_id,
                                                   const struct gssc_suid *suid)
{
    return gssc_build_client_req_packet(out, cap, dst_node, dst_port, txn_id,
                                        suid, GSSC_SNS_MSG_DISABLE_REQ,
                                        GSSC_NULL, 0u);
}

#ifdef __cplusplus
}
#endif

#if defined(__clang__)
#pragma clang diagnostic pop
#endif

#endif /* GIULIA_ADSP_SSC_PROBE_H */
