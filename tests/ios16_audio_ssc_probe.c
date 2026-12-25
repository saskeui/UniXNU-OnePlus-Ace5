/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host ASan+UBSan unit test for giulia_audio_ssc_probe.h:
 *   - QRTR v1 HELLO / RESUME_TX / NEW_SERVER discovery + SUID request
 *   - Pure-integer IEEE-754 binary32 -> milli-units conversion
 *   - Protobuf varint / skip_field bounds checking
 *   - QMI SNS_CLIENT_RSP (0x02) + QMI SNS_CLIENT_IND (0x04) SUID & sample decoders
 *   - Sensor config (streaming / on-change) & disable request builders
 */
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include "giulia_audio_ssc_probe.h"

/* Helper to wrap a protobuf sns_client_event_msg payload inside QRTR DATA + QMI IND 0x0022. */
static size_t build_test_qmi_ind(uint8_t *out, size_t cap, uint16_t txn_id,
                                 const uint8_t *pb, size_t pb_len)
{
    struct gssc_qrtr_hdr h;
    size_t qmi_len = (size_t)GSSC_QMI_HDR_BYTES + 3u + pb_len;
    size_t total = (size_t)GSSC_QRTR_HDR_BYTES + qmi_len;
    uint8_t *q;

    assert(total <= cap);
    h.version = GSSC_QRTR_VERSION_1;
    h.type = GSSC_QRTR_TYPE_DATA;
    h.src_node = 5u;
    h.src_port = 11u;
    h.confirm_rx = 0u;
    h.size = (uint32_t)qmi_len;
    h.dst_node = GSSC_QRTR_NODE_LOCAL;
    h.dst_port = GSSC_QRTR_CLIENT_PORT;
    assert(gssc_encode_qrtr_hdr(out, cap, &h) == GSSC_QRTR_HDR_BYTES);

    q = out + GSSC_QRTR_HDR_BYTES;
    q[0] = GSSC_QMI_CTRL_IND;
    gssc_wr16(q + 1u, txn_id);
    gssc_wr16(q + 3u, GSSC_QMI_MSG_CLIENT_IND);
    gssc_wr16(q + 5u, (uint16_t)(3u + pb_len));
    q[7] = GSSC_QMI_TLV_PAYLOAD;
    gssc_wr16(q + 8u, (uint16_t)pb_len);
    memcpy(q + 10u, pb, pb_len);
    return total;
}

static size_t encode_pb_suid(uint8_t *out, size_t cap, const struct gssc_suid *s)
{
    assert(cap >= 18u);
    out[0] = 0x09u; /* field 1 fixed64 lo */
    gssc_wr64(out + 1u, s->lo);
    out[9] = 0x11u; /* field 2 fixed64 hi */
    gssc_wr64(out + 10u, s->hi);
    return 18u;
}

static size_t encode_pb_client_event(uint8_t *out, size_t cap,
                                     uint32_t msg_id, uint64_t ts,
                                     const uint8_t *pay, size_t pay_len)
{
    size_t pos = 0u;
    out[pos++] = 0x08u; /* field 1 msg_id */
    pos = gssc_pb_put_varint(out, cap, pos, (uint64_t)msg_id);
    assert(pos > 0u);
    out[pos++] = 0x10u; /* field 2 timestamp */
    pos = gssc_pb_put_varint(out, cap, pos, ts);
    assert(pos > 0u);
    out[pos++] = 0x1au; /* field 3 payload */
    pos = gssc_pb_put_varint(out, cap, pos, (uint64_t)pay_len);
    assert(pos > 0u && pos + pay_len <= cap);
    memcpy(out + pos, pay, pay_len);
    pos += pay_len;
    return pos;
}

static size_t build_test_suid_ind(uint8_t *out, size_t cap,
                                  const char *data_type,
                                  const struct gssc_suid *suids,
                                  size_t suid_count,
                                  int include_extra_event)
{
    uint8_t suid_ev[256];
    uint8_t ev[320];
    uint8_t msg[384];
    size_t se_pos = 0u, msg_pos = 0u, i;
    size_t dt_len = strlen(data_type);
    struct gssc_suid lookup = { GSSC_SUID_LOOKUP_LO, GSSC_SUID_LOOKUP_HI };

    suid_ev[se_pos++] = 0x0au; /* field 1 data_type */
    se_pos = gssc_pb_put_varint(suid_ev, sizeof(suid_ev), se_pos, (uint64_t)dt_len);
    assert(se_pos > 0u && se_pos + dt_len < sizeof(suid_ev));
    memcpy(suid_ev + se_pos, data_type, dt_len);
    se_pos += dt_len;

    for (i = 0u; i < suid_count; ++i) {
        suid_ev[se_pos++] = 0x12u; /* field 2 repeated suid */
        suid_ev[se_pos++] = 18u;
        se_pos += encode_pb_suid(suid_ev + se_pos, sizeof(suid_ev) - se_pos, &suids[i]);
    }

    /* sns_client_event_msg field 1: suid */
    msg[msg_pos++] = 0x0au;
    msg[msg_pos++] = 18u;
    msg_pos += encode_pb_suid(msg + msg_pos, sizeof(msg) - msg_pos, &lookup);

    if (include_extra_event) {
        uint8_t dummy[2] = { 0x08u, 0x00u };
        size_t ev_len = encode_pb_client_event(ev, sizeof(ev), 128u, 111u, dummy, sizeof(dummy));
        msg[msg_pos++] = 0x12u;
        msg_pos = gssc_pb_put_varint(msg, sizeof(msg), msg_pos, (uint64_t)ev_len);
        assert(msg_pos > 0u && msg_pos + ev_len < sizeof(msg));
        memcpy(msg + msg_pos, ev, ev_len);
        msg_pos += ev_len;
    }

    {
        size_t ev_len = encode_pb_client_event(ev, sizeof(ev),
                                               GSSC_SNS_MSG_SUID_EVENT,
                                               UINT64_C(99887766),
                                               suid_ev, se_pos);
        msg[msg_pos++] = 0x12u;
        msg_pos = gssc_pb_put_varint(msg, sizeof(msg), msg_pos, (uint64_t)ev_len);
        assert(msg_pos > 0u && msg_pos + ev_len <= sizeof(msg));
        memcpy(msg + msg_pos, ev, ev_len);
        msg_pos += ev_len;
    }

    return build_test_qmi_ind(out, cap, 7u, msg, msg_pos);
}

static size_t build_test_sample_ind(uint8_t *out, size_t cap,
                                    const struct gssc_suid *suid,
                                    uint64_t timestamp,
                                    const uint32_t *f32_bits,
                                    size_t val_count,
                                    uint32_t status,
                                    int packed)
{
    uint8_t sev[128];
    uint8_t ev[192];
    uint8_t msg[256];
    size_t sev_pos = 0u, msg_pos = 0u, ev_len, i;

    if (packed) {
        sev[sev_pos++] = 0x0au; /* field 1 packed (wire type 2) */
        sev_pos = gssc_pb_put_varint(sev, sizeof(sev), sev_pos, (uint64_t)(val_count * 4u));
        assert(sev_pos > 0u);
        for (i = 0u; i < val_count; ++i) {
            gssc_wr32(sev + sev_pos, f32_bits[i]);
            sev_pos += 4u;
        }
    } else {
        for (i = 0u; i < val_count; ++i) {
            sev[sev_pos++] = 0x0du; /* field 1 unpacked fixed32 (wire type 5) */
            gssc_wr32(sev + sev_pos, f32_bits[i]);
            sev_pos += 4u;
        }
    }
    sev[sev_pos++] = 0x10u; /* field 2 status enum */
    sev_pos = gssc_pb_put_varint(sev, sizeof(sev), sev_pos, (uint64_t)status);
    assert(sev_pos > 0u);

    ev_len = encode_pb_client_event(ev, sizeof(ev),
                                    GSSC_SNS_MSG_STD_SENSOR_EVENT,
                                    timestamp, sev, sev_pos);

    /* Put field 2 events before field 1 suid on packed to verify out-of-order pb fields too. */
    if (packed) {
        msg[msg_pos++] = 0x12u;
        msg_pos = gssc_pb_put_varint(msg, sizeof(msg), msg_pos, (uint64_t)ev_len);
        assert(msg_pos > 0u);
        memcpy(msg + msg_pos, ev, ev_len);
        msg_pos += ev_len;

        msg[msg_pos++] = 0x0au;
        msg[msg_pos++] = 18u;
        msg_pos += encode_pb_suid(msg + msg_pos, sizeof(msg) - msg_pos, suid);
    } else {
        msg[msg_pos++] = 0x0au;
        msg[msg_pos++] = 18u;
        msg_pos += encode_pb_suid(msg + msg_pos, sizeof(msg) - msg_pos, suid);

        msg[msg_pos++] = 0x12u;
        msg_pos = gssc_pb_put_varint(msg, sizeof(msg), msg_pos, (uint64_t)ev_len);
        assert(msg_pos > 0u);
        memcpy(msg + msg_pos, ev, ev_len);
        msg_pos += ev_len;
    }

    return build_test_qmi_ind(out, cap, 9u, msg, msg_pos);
}

static void test_existing_qrtr_and_suid_req(void)
{
    uint8_t buf[256];
    struct gssc_qrtr_hdr hdr;
    struct gssc_discovery_state st;
    size_t n;
    int rc;

    gssc_zero(&st, sizeof(st));

    n = gssc_build_qrtr_hello(buf, sizeof(buf));
    assert(n == 52u);
    assert(gssc_decode_qrtr_hdr(buf, n, &hdr) == 0);
    assert(hdr.version == 1u && hdr.type == GSSC_QRTR_TYPE_HELLO && hdr.size == 20u);

    n = gssc_build_qrtr_resume_tx(buf, sizeof(buf), 5u, 42u);
    assert(n == 52u);
    assert(gssc_rd32(buf + 32u) == GSSC_QRTR_TYPE_RESUME_TX);
    assert(gssc_rd32(buf + 36u) == 5u && gssc_rd32(buf + 40u) == 42u);

    memset(buf, 0, sizeof(buf));
    hdr.version = 1u;
    hdr.type = GSSC_QRTR_TYPE_NEW_SERVER;
    hdr.src_node = 5u;
    hdr.src_port = GSSC_QRTR_PORT_CTRL;
    hdr.confirm_rx = 1u;
    hdr.size = 20u;
    hdr.dst_node = 1u;
    hdr.dst_port = GSSC_QRTR_PORT_CTRL;
    gssc_encode_qrtr_hdr(buf, sizeof(buf), &hdr);
    gssc_wr32(buf + 32u, GSSC_QRTR_TYPE_NEW_SERVER);
    gssc_wr32(buf + 36u, GSSC_QMI_SVC_SNS_CLIENT);
    gssc_wr32(buf + 40u, 74u);
    gssc_wr32(buf + 44u, 5u);
    gssc_wr32(buf + 48u, 11u);

    rc = gssc_feed_qrtr_packet(&st, buf, 52u, &hdr);
    assert(rc == 1);
    assert(st.sns_found == 1u && st.sns_node == 5u && st.sns_port == 11u && st.sns_instance == 74u);
    assert(st.service_count == 1u);

    n = gssc_build_suid_req_packet(buf, sizeof(buf), st.sns_node, st.sns_port, 1u, "accel");
    assert(n > 32u + 10u);
    assert(gssc_decode_qrtr_hdr(buf, n, &hdr) == 0);
    assert(hdr.type == GSSC_QRTR_TYPE_DATA && hdr.dst_node == 5u && hdr.dst_port == 11u);
    assert(buf[32u] == GSSC_QMI_CTRL_REQ);
    assert(gssc_rd16(buf + 35u) == GSSC_QMI_MSG_CLIENT_REQ);
    assert(buf[39u] == GSSC_QMI_TLV_PAYLOAD);
}

static void test_f32_bits_to_milli(void)
{
    int32_t m = 123;

    /* 0.0 and -0.0 */
    assert(gssc_f32_bits_to_milli(UINT32_C(0x00000000), &m) == 0 && m == 0);
    assert(gssc_f32_bits_to_milli(UINT32_C(0x80000000), &m) == 0 && m == 0);

    /* 1.0, -9.81, +9.81, 0.001, 1234.5, 350.25 */
    assert(gssc_f32_bits_to_milli(UINT32_C(0x3f800000), &m) == 0 && m == 1000);
    assert(gssc_f32_bits_to_milli(UINT32_C(0xc11cf5c3), &m) == 0 && m == -9810);
    assert(gssc_f32_bits_to_milli(UINT32_C(0x411cf5c3), &m) == 0 && m == 9810);
    assert(gssc_f32_bits_to_milli(UINT32_C(0x3a83126f), &m) == 0 && m == 1);
    assert(gssc_f32_bits_to_milli(UINT32_C(0x449a5000), &m) == 0 && m == 1234500);
    assert(gssc_f32_bits_to_milli(UINT32_C(0x43af2000), &m) == 0 && m == 350250);
    assert(gssc_f32_bits_to_milli(GSSC_F32_10HZ_BITS, &m) == 0 && m == 10000);
    assert(gssc_f32_bits_to_milli(GSSC_F32_50HZ_BITS, &m) == 0 && m == 50000);

    /* Subnormals (smallest and largest positive/negative) */
    assert(gssc_f32_bits_to_milli(UINT32_C(0x00000001), &m) == 0 && m == 0);
    assert(gssc_f32_bits_to_milli(UINT32_C(0x007fffff), &m) == 0 && m == 0);
    assert(gssc_f32_bits_to_milli(UINT32_C(0x807fffff), &m) == 0 && m == 0);

    /* Very small normal (< 0.0005) */
    assert(gssc_f32_bits_to_milli(UINT32_C(0x34000000), &m) == 0 && m == 0);

    /* Exact boundary near INT32_MAX / INT32_MIN: +/- 2097152.0 (2^21) */
    assert(gssc_f32_bits_to_milli(UINT32_C(0x4a000000), &m) == 0 && m == 2097152000);
    assert(gssc_f32_bits_to_milli(UINT32_C(0xca000000), &m) == 0 && m == -2097152000);

    /* NaN, +Inf, -Inf, overflow, NULL */
    assert(gssc_f32_bits_to_milli(UINT32_C(0x7fc00000), &m) == -1);
    assert(gssc_f32_bits_to_milli(UINT32_C(0x7f800001), &m) == -1);
    assert(gssc_f32_bits_to_milli(UINT32_C(0x7f800000), &m) == -1);
    assert(gssc_f32_bits_to_milli(UINT32_C(0xff800000), &m) == -1);
    assert(gssc_f32_bits_to_milli(UINT32_C(0x4a800000), &m) == -1); /* 2^22 * 1000 > INT32_MAX */
    assert(gssc_f32_bits_to_milli(UINT32_C(0xca800000), &m) == -1); /* -2^22 * 1000 < INT32_MIN */
    assert(gssc_f32_bits_to_milli(UINT32_C(0x3f800000), NULL) == -1);
}

static void test_pb_helpers_and_qmi_rsp(void)
{
    uint8_t buf[64];
    size_t pos = 0u;
    uint64_t val = 0u;

    /* Valid varint round-trip */
    pos = gssc_pb_put_varint(buf, sizeof(buf), 0u, UINT64_C(0x123456789abcdef0));
    assert(pos == 9u);
    pos = 0u;
    assert(gssc_pb_get_varint(buf, 9u, &pos, &val) == 0);
    assert(pos == 9u && val == UINT64_C(0x123456789abcdef0));

    /* Truncated varint & overlong 10-byte varint (> 64-bit) rejected */
    buf[0] = 0x80u;
    pos = 0u;
    assert(gssc_pb_get_varint(buf, 1u, &pos, &val) == -1);
    memset(buf, 0x80, 10u);
    buf[9] = 0x02u;
    pos = 0u;
    assert(gssc_pb_get_varint(buf, 10u, &pos, &val) == -1);

    /* skip_field bounds & deprecated wire types */
    buf[0] = 0x05u; /* len = 5 */
    pos = 0u;
    assert(gssc_pb_skip_field(buf, 3u, &pos, GSSC_PB_WIRE_LEN) == -1);
    pos = 0u;
    assert(gssc_pb_skip_field(buf, 6u, &pos, GSSC_PB_WIRE_LEN) == 0 && pos == 6u);
    pos = 0u;
    assert(gssc_pb_skip_field(buf, 6u, &pos, 3u) == -1);
    assert(gssc_pb_skip_field(buf, 6u, &pos, 4u) == -1);

    /* QMI SNS_CLIENT_REQ response (0x02) decoding */
    {
        struct gssc_qrtr_hdr h;
        struct gssc_qmi_client_rsp rsp;
        uint8_t pkt[128];
        uint8_t *q;
        size_t tlv_bytes = 7u + 11u + 7u; /* TLV 0x02 + TLV 0x10 + TLV 0x11 */

        h.version = GSSC_QRTR_VERSION_1;
        h.type = GSSC_QRTR_TYPE_DATA;
        h.src_node = 5u;
        h.src_port = 11u;
        h.confirm_rx = 0u;
        h.size = (uint32_t)(GSSC_QMI_HDR_BYTES + tlv_bytes);
        h.dst_node = GSSC_QRTR_NODE_LOCAL;
        h.dst_port = GSSC_QRTR_CLIENT_PORT;
        gssc_encode_qrtr_hdr(pkt, sizeof(pkt), &h);

        q = pkt + GSSC_QRTR_HDR_BYTES;
        q[0] = GSSC_QMI_CTRL_RSP;
        gssc_wr16(q + 1u, 0x0042u);
        gssc_wr16(q + 3u, GSSC_QMI_MSG_CLIENT_REQ);
        gssc_wr16(q + 5u, (uint16_t)tlv_bytes);
        /* TLV 0x02: result=1 (FAIL), error=48 (INVALID_ARG) */
        q[7] = GSSC_QMI_TLV_RESULT;
        gssc_wr16(q + 8u, 4u);
        gssc_wr16(q + 10u, 1u);
        gssc_wr16(q + 12u, 48u);
        /* TLV 0x10: client_id */
        q[14] = GSSC_QMI_TLV_CLIENT_ID;
        gssc_wr16(q + 15u, 8u);
        gssc_wr64(q + 17u, UINT64_C(0x1122334455667788));
        /* TLV 0x11: sns_result */
        q[25] = GSSC_QMI_TLV_SNS_RESULT;
        gssc_wr16(q + 26u, 4u);
        gssc_wr32(q + 28u, 5u);

        assert(gssc_decode_qmi_client_rsp(pkt, GSSC_QRTR_HDR_BYTES + h.size, &rsp) == 0);
        assert(rsp.txn_id == 0x0042u && rsp.msg_id == GSSC_QMI_MSG_CLIENT_REQ);
        assert(rsp.qmi_result == 1u && rsp.qmi_error == 48u);
        assert(rsp.has_client_id == 1u && rsp.client_id == UINT64_C(0x1122334455667788));
        assert(rsp.has_sns_result == 1u && rsp.sns_result == 5u);

        /* Truncated TLV rejected */
        assert(gssc_decode_qmi_client_rsp(pkt, GSSC_QRTR_HDR_BYTES + h.size - 1u, &rsp) == -1);
        /* Wrong ctrl byte rejected */
        q[0] = GSSC_QMI_CTRL_IND;
        assert(gssc_decode_qmi_client_rsp(pkt, GSSC_QRTR_HDR_BYTES + h.size, &rsp) == -1);
    }
}

static void test_suid_ind_decoder(void)
{
    uint8_t pkt[512];
    struct gssc_suid accel_suids[2] = {
        { UINT64_C(0x1111111122222222), UINT64_C(0x3333333344444444) },
        { UINT64_C(0x5555555566666666), UINT64_C(0x7777777788888888) }
    };
    struct gssc_suid gyro_suids[1] = {
        { UINT64_C(0x9999aaaabbbbcccc), UINT64_C(0xddddeeeeffff0001) }
    };
    struct gssc_suid als_suids[10];
    struct gssc_suid_event_result res;
    size_t len, i;

    /* 1. Multi-SUID "accel" with preceding non-SUID event */
    len = build_test_suid_ind(pkt, sizeof(pkt), "accel", accel_suids, 2u, 1);
    assert(gssc_decode_qmi_suid_ind(pkt, len, &res) == 0);
    assert(res.msg_id == GSSC_SNS_MSG_SUID_EVENT);
    assert(strcmp(res.data_type, "accel") == 0);
    assert(res.suid_count == 2u);
    assert(res.suids[0].lo == accel_suids[0].lo && res.suids[0].hi == accel_suids[0].hi);
    assert(res.suids[1].lo == accel_suids[1].lo && res.suids[1].hi == accel_suids[1].hi);

    /* 2. "gyro" */
    len = build_test_suid_ind(pkt, sizeof(pkt), "gyro", gyro_suids, 1u, 0);
    assert(gssc_decode_qmi_suid_ind(pkt, len, &res) == 0);
    assert(strcmp(res.data_type, "gyro") == 0 && res.suid_count == 1u);
    assert(res.suids[0].lo == gyro_suids[0].lo && res.suids[0].hi == gyro_suids[0].hi);

    /* 3. "ambient_light" with > GSSC_MAX_SUIDS (10 SUIDs -> capped safely at 8) */
    for (i = 0u; i < 10u; ++i) {
        als_suids[i].lo = UINT64_C(0xaa00) + i;
        als_suids[i].hi = UINT64_C(0xbb00) + i;
    }
    len = build_test_suid_ind(pkt, sizeof(pkt), "ambient_light", als_suids, 10u, 0);
    assert(gssc_decode_qmi_suid_ind(pkt, len, &res) == 0);
    assert(strcmp(res.data_type, "ambient_light") == 0);
    assert(res.suid_count == GSSC_MAX_SUIDS);
    assert(res.suids[7].lo == UINT64_C(0xaa07) && res.suids[7].hi == UINT64_C(0xbb07));

    /* 4. Truncated / malformed / zero-fuzzed rejections */
    for (i = 0u; i < len; ++i) {
        assert(gssc_decode_qmi_suid_ind(pkt, i, &res) == -1);
    }
    assert(gssc_decode_qmi_suid_ind(NULL, len, &res) == -1);
    assert(gssc_decode_qmi_suid_ind(pkt, len, NULL) == -1);

    /* Corrupt QMI message ID */
    pkt[GSSC_QRTR_HDR_BYTES + 3u] = 0x99u;
    assert(gssc_decode_qmi_suid_ind(pkt, len, &res) == -1);
}

static void test_sensor_config_and_disable(void)
{
    uint8_t buf[256];
    struct gssc_qrtr_hdr hdr;
    struct gssc_suid suid = { UINT64_C(0x1122334455667788), UINT64_C(0x99aabbccddeeff00) };
    size_t n;
    const uint8_t *q;
    const uint8_t *pb;
    size_t pb_len;

    /* 1. 10 Hz streaming config (SNS_STD_SENSOR_CONFIG = 513) */
    n = gssc_build_sensor_config_packet(buf, sizeof(buf), 5u, 11u, 10u, &suid,
                                        GSSC_F32_10HZ_BITS, 0u);
    assert(n > GSSC_QRTR_HDR_BYTES + GSSC_QMI_HDR_BYTES + 3u);
    assert(gssc_decode_qrtr_hdr(buf, n, &hdr) == 0);
    assert(hdr.type == GSSC_QRTR_TYPE_DATA && hdr.dst_node == 5u && hdr.dst_port == 11u);
    q = buf + GSSC_QRTR_HDR_BYTES;
    assert(q[0] == GSSC_QMI_CTRL_REQ && gssc_rd16(q + 1u) == 10u);
    assert(gssc_rd16(q + 3u) == GSSC_QMI_MSG_CLIENT_REQ);
    assert(q[7] == GSSC_QMI_TLV_PAYLOAD);
    pb_len = (size_t)gssc_rd16(q + 8u);
    pb = q + 10u;
    assert(pb[0] == 0x0au && pb[1] == 18u);
    assert(gssc_rd64(pb + 3u) == suid.lo && gssc_rd64(pb + 12u) == suid.hi);
    /* msg_id = 513 -> varint 0x81 0x04 */
    assert(pb[20] == 0x10u && pb[21] == 0x81u && pb[22] == 0x04u);
    /* susp_config + request(7 bytes): 0x22 0x07 0x1a 0x05 0x0d <10Hz bits> */
    assert(pb_len >= 36u);
    assert(pb[27] == 0x22u && pb[28] == 7u && pb[29] == 0x1au && pb[30] == 5u && pb[31] == 0x0du);
    assert(gssc_rd32(pb + 32u) == GSSC_F32_10HZ_BITS);

    /* 2. On-change config (SNS_STD_ON_CHANGE_CONFIG = 514, empty payload) */
    n = gssc_build_sensor_config_packet(buf, sizeof(buf), 5u, 11u, 11u, &suid, 0u, 1u);
    assert(n > GSSC_QRTR_HDR_BYTES + GSSC_QMI_HDR_BYTES + 3u);
    q = buf + GSSC_QRTR_HDR_BYTES;
    pb = q + 10u;
    assert(pb[20] == 0x10u && pb[21] == 0x82u && pb[22] == 0x04u); /* 514 */
    assert(pb[27] == 0x22u && pb[28] == 0u); /* empty sns_std_request */

    /* 3. Disable request (GSSC_SNS_MSG_DISABLE_REQ = 10) */
    n = gssc_build_disable_req_packet(buf, sizeof(buf), 5u, 11u, 12u, &suid);
    assert(n > GSSC_QRTR_HDR_BYTES + GSSC_QMI_HDR_BYTES + 3u);
    q = buf + GSSC_QRTR_HDR_BYTES;
    pb = q + 10u;
    assert(pb[20] == 0x10u && pb[21] == 10u);
    assert(pb[26] == 0x22u && pb[27] == 0u);

    /* 4. Error checks (NULL / undersized buffer) */
    assert(gssc_build_sensor_config_packet(buf, 16u, 5u, 11u, 1u, &suid, GSSC_F32_50HZ_BITS, 0u) == 0u);
    assert(gssc_build_sensor_config_packet(buf, sizeof(buf), 5u, 11u, 1u, NULL, GSSC_F32_50HZ_BITS, 0u) == 0u);
    assert(gssc_build_disable_req_packet(buf, 16u, 5u, 11u, 1u, &suid) == 0u);
    assert(gssc_build_disable_req_packet(buf, sizeof(buf), 5u, 11u, 1u, NULL) == 0u);
}

static void test_sensor_sample_ind_decoder(void)
{
    uint8_t pkt[512];
    struct gssc_suid accel_suid = { UINT64_C(0x1111111122222222), UINT64_C(0x3333333344444444) };
    struct gssc_suid als_suid = { UINT64_C(0xaaaa1111bbbb2222), UINT64_C(0xcccc3333dddd4444) };
    uint32_t accel_bits[3] = { UINT32_C(0x00000000), UINT32_C(0x80000000), UINT32_C(0x411cf5c3) }; /* (0, -0, 9.81) */
    uint32_t als_bits[1] = { UINT32_C(0x43af2000) }; /* 350.25 */
    uint32_t nan_bits[1] = { UINT32_C(0x7fc00000) };
    struct gssc_sensor_sample samp;
    size_t len, i;

    /* 1. Packed (wire type 2) 3-axis accel */
    len = build_test_sample_ind(pkt, sizeof(pkt), &accel_suid, UINT64_C(123456789),
                                accel_bits, 3u, 3u, 1);
    assert(gssc_decode_qmi_sensor_sample_ind(pkt, len, &samp) == 0);
    assert(samp.suid.lo == accel_suid.lo && samp.suid.hi == accel_suid.hi);
    assert(samp.timestamp == UINT64_C(123456789));
    assert(samp.msg_id == GSSC_SNS_MSG_STD_SENSOR_EVENT && samp.status == 3u);
    assert(samp.value_count == 3u);
    assert(samp.values_milli[0] == 0 && samp.values_milli[1] == 0 && samp.values_milli[2] == 9810);

    /* 2. Unpacked (wire type 5) 3-axis accel */
    len = build_test_sample_ind(pkt, sizeof(pkt), &accel_suid, UINT64_C(223456789),
                                accel_bits, 3u, 2u, 0);
    assert(gssc_decode_qmi_sensor_sample_ind(pkt, len, &samp) == 0);
    assert(samp.value_count == 3u && samp.status == 2u);
    assert(samp.values_milli[0] == 0 && samp.values_milli[1] == 0 && samp.values_milli[2] == 9810);

    /* 3. Packed 1-axis ALS (350.25) */
    len = build_test_sample_ind(pkt, sizeof(pkt), &als_suid, UINT64_C(999),
                                als_bits, 1u, 3u, 1);
    assert(gssc_decode_qmi_sensor_sample_ind(pkt, len, &samp) == 0);
    assert(samp.suid.lo == als_suid.lo && samp.suid.hi == als_suid.hi);
    assert(samp.value_count == 1u && samp.values_milli[0] == 350250);

    /* 4. Unpacked 1-axis ALS (350.25) */
    len = build_test_sample_ind(pkt, sizeof(pkt), &als_suid, UINT64_C(1000),
                                als_bits, 1u, 1u, 0);
    assert(gssc_decode_qmi_sensor_sample_ind(pkt, len, &samp) == 0);
    assert(samp.value_count == 1u && samp.values_milli[0] == 350250 && samp.status == 1u);

    /* 5. NaN sample rejected */
    len = build_test_sample_ind(pkt, sizeof(pkt), &als_suid, UINT64_C(1001),
                                nan_bits, 1u, 3u, 1);
    assert(gssc_decode_qmi_sensor_sample_ind(pkt, len, &samp) == -1);

    /* 6. Truncation & non-multiple-of-4 packed data rejected */
    len = build_test_sample_ind(pkt, sizeof(pkt), &accel_suid, UINT64_C(123456789),
                                accel_bits, 3u, 3u, 1);
    for (i = 0u; i < len; ++i) {
        assert(gssc_decode_qmi_sensor_sample_ind(pkt, i, &samp) == -1);
    }

    /* Corrupt packed float length (12 -> 11, not % 4 == 0) inside sns_std_sensor_event */
    {
        uint8_t bad_sev[5] = { 0x0au, 0x03u, 0x01u, 0x02u, 0x03u };
        uint8_t bad_ev[32];
        uint8_t bad_msg[64];
        size_t bad_ev_len = encode_pb_client_event(bad_ev, sizeof(bad_ev),
                                                   GSSC_SNS_MSG_STD_SENSOR_EVENT,
                                                   1u, bad_sev, sizeof(bad_sev));
        size_t mp = 0u;
        bad_msg[mp++] = 0x12u;
        bad_msg[mp++] = (uint8_t)bad_ev_len;
        memcpy(bad_msg + mp, bad_ev, bad_ev_len);
        mp += bad_ev_len;
        len = build_test_qmi_ind(pkt, sizeof(pkt), 1u, bad_msg, mp);
        assert(gssc_decode_qmi_sensor_sample_ind(pkt, len, &samp) == -1);
    }
}

int main(void)
{
    test_existing_qrtr_and_suid_req();
    test_f32_bits_to_milli();
    test_pb_helpers_and_qmi_rsp();
    test_suid_ind_decoder();
    test_sensor_config_and_disable();
    test_sensor_sample_ind_decoder();

    printf("ios16_audio_ssc_probe: ALL PASS\n");
    return 0;
}
