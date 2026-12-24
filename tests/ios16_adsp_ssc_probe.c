/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host ASan+UBSan unit test for giulia_adsp_ssc_probe.h (QRTR v1 + SSC SUID REQ).
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "giulia_audio_ssc_probe.h"

int main(void)
{
    uint8_t buf[256];
    struct gssc_qrtr_hdr hdr;
    struct gssc_discovery_state st;
    size_t n;
    int rc;

    gssc_zero(&st, sizeof(st));

    /* 1. Build & decode QRTR HELLO */
    n = gssc_build_qrtr_hello(buf, sizeof(buf));
    assert(n == 52u);
    assert(gssc_decode_qrtr_hdr(buf, n, &hdr) == 0);
    assert(hdr.version == 1u && hdr.type == GSSC_QRTR_TYPE_HELLO && hdr.size == 20u);

    /* 2. Build RESUME_TX */
    n = gssc_build_qrtr_resume_tx(buf, sizeof(buf), 5u, 42u);
    assert(n == 52u);
    assert(gssc_rd32(buf + 32u) == GSSC_QRTR_TYPE_RESUME_TX);
    assert(gssc_rd32(buf + 36u) == 5u && gssc_rd32(buf + 40u) == 42u);

    /* 3. Feed synthetic NEW_SERVER packets from ADSP (node=5) */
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
    gssc_wr32(buf + 36u, GSSC_QMI_SVC_SNS_CLIENT); /* 0x190 */
    gssc_wr32(buf + 40u, 74u);
    gssc_wr32(buf + 44u, 5u);
    gssc_wr32(buf + 48u, 11u);

    rc = gssc_feed_qrtr_packet(&st, buf, 52u, &hdr);
    assert(rc == 1); /* confirm_rx requested */
    assert(st.sns_found == 1u && st.sns_node == 5u && st.sns_port == 11u && st.sns_instance == 74u);
    assert(st.service_count == 1u);

    /* Duplicate NEW_SERVER should not double-count */
    rc = gssc_feed_qrtr_packet(&st, buf, 52u, NULL);
    assert(rc == 1 && st.service_count == 1u);

    /* 4. Build SUID request for "accel" */
    n = gssc_build_suid_req_packet(buf, sizeof(buf), st.sns_node, st.sns_port, 1u, "accel");
    assert(n > 32u + 10u);
    assert(gssc_decode_qrtr_hdr(buf, n, &hdr) == 0);
    assert(hdr.type == GSSC_QRTR_TYPE_DATA && hdr.dst_node == 5u && hdr.dst_port == 11u);
    assert(buf[32u] == GSSC_QMI_CTRL_REQ);
    assert(gssc_rd16(buf + 35u) == GSSC_QMI_MSG_CLIENT_REQ);
    assert(buf[39u] == GSSC_QMI_TLV_PAYLOAD);

    printf("ios16_adsp_ssc_probe: ALL PASS (suid_req_bytes=%zu sns=0x%x@%u:%u)\n",
           n, (unsigned)GSSC_QMI_SVC_SNS_CLIENT,
           (unsigned)st.sns_node, (unsigned)st.sns_port);
    return 0;
}
