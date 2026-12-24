/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host ASan+UBSan unit test for giulia_vpu_userclient.h (Iris VPU v3.3 UABI dispatcher).
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "giulia_vpu_userclient.h"

struct mock_vpu_ctx {
    uint32_t calls;
    int force_rc;
};

static int mock_decode(void *ctx,
                       const struct gvu_uc_session *sess,
                       const struct gvu_decode_frame_req *req,
                       struct gvu_decode_frame_rsp *rsp)
{
    struct mock_vpu_ctx *m = (struct mock_vpu_ctx *)ctx;
    m->calls++;
    if (m->force_rc != GVU_OK)
        return m->force_rc;
    rsp->width = sess->width;
    rsp->height = sess->height;
    rsp->stride_y = sess->stride_y;
    rsp->stride_uv = sess->stride_uv;
    rsp->bytes_written = sess->total_bytes;
    rsp->elapsed_us = 1234u;
    rsp->hfi_seq_changes = 1u;
    rsp->pts_us = req->pts_us;
    rsp->luma_crc32 = 0xa5a55a5au;
    rsp->luma_fnv32 = 0x12345678u;
    return GVU_OK;
}

int main(void)
{
    struct gvu_uc_state st;
    struct gvu_caps_rsp caps;
    struct gvu_stats_rsp stats;
    struct gvu_session_open_req oreq;
    struct gvu_session_open_rsp orsp;
    struct gvu_session_close_req creq;
    struct gvu_session_close_rsp crsp;
    struct gvu_decode_frame_req dreq;
    struct gvu_decode_frame_rsp drsp;
    struct mock_vpu_ctx mctx = { 0u, GVU_OK };
    struct gvu_uc_ops ops = { &mctx, mock_decode };
    size_t used = 0u;
    int rc;

    gvu_uc_state_init(&st);
    gvu_uc_set_hw_info(&st, 0x03030000u, 1u, "VIDEO.VPU.3.3-00060");
    st.stats.pas_boots = 1u;
    st.stats.smmu_attaches = 1u;

    assert(gvu_uc_selector_valid(GVU_SEL_GET_CAPS) == 1);
    assert(gvu_uc_selector_valid(GVU_SEL_COUNT) == 0);

    /* 1. GET_CAPS */
    rc = gvu_uc_dispatch(&st, &ops, GVU_SEL_GET_CAPS, NULL, 0u, &caps, sizeof(caps), &used);
    assert(rc == GVU_OK && used == sizeof(caps));
    assert(caps.abi_version == GVU_ABI_VERSION);
    assert(caps.hw_version == 0x03030000u);
    assert((caps.caps_flags & GVU_CAP_PAS_ONLINE) != 0u);
    assert((caps.caps_flags & GVU_CAP_P010_OUT) != 0u);
    assert(caps.max_sessions == GVU_MAX_SESSIONS);
    assert(caps.active_sessions == 0u);
    assert(strcmp(caps.fw_version, "VIDEO.VPU.3.3-00060") == 0);

    /* 2. Open H.264 NV12 320x240 */
    memset(&oreq, 0, sizeof(oreq));
    oreq.codec = GVU_CODEC_H264;
    oreq.pixfmt = GVU_PIXFMT_NV12;
    oreq.width = 320u;
    oreq.height = 240u;
    rc = gvu_uc_dispatch(&st, &ops, GVU_SEL_SESSION_OPEN, &oreq, sizeof(oreq), &orsp, sizeof(orsp), &used);
    assert(rc == GVU_OK && used == sizeof(orsp));
    assert(orsp.status == GVU_OK && orsp.session_id == 1u);
    assert(orsp.out_width == 320u && orsp.out_height == 240u);
    assert(orsp.out_stride_y == 384u);
    assert(orsp.out_total_bytes == 147456u); /* ALIGN(384*256,4096)=98304 + ALIGN(384*128,4096)=49152 */
    assert(orsp.min_output_bufs == GVU_DEFAULT_MIN_OUT_BUFS);
    assert(st.active_sessions == 1u);

    /* 3. Open HEVC P010 3840x2160 */
    oreq.codec = GVU_CODEC_HEVC;
    oreq.pixfmt = GVU_PIXFMT_P010;
    oreq.width = 3840u;
    oreq.height = 2160u;
    rc = gvu_uc_dispatch(&st, &ops, GVU_SEL_SESSION_OPEN, &oreq, sizeof(oreq), &orsp, sizeof(orsp), &used);
    assert(rc == GVU_OK && orsp.session_id == 2u);
    assert(orsp.out_stride_y == 7680u);
    assert(orsp.out_total_bytes == givp_hevc_raw_p010_bytes(3840u, 2160u));
    assert(st.active_sessions == 2u);

    /* 4. Reject H.264 + P010 */
    oreq.codec = GVU_CODEC_H264;
    oreq.pixfmt = GVU_PIXFMT_P010;
    rc = gvu_uc_dispatch(&st, &ops, GVU_SEL_SESSION_OPEN, &oreq, sizeof(oreq), &orsp, sizeof(orsp), &used);
    assert(rc == GVU_ERR_INVAL && orsp.status == GVU_ERR_INVAL);
    assert(st.active_sessions == 2u);

    /* 5. Decode frame on session 1 */
    memset(&dreq, 0, sizeof(dreq));
    dreq.session_id = 1u;
    dreq.in_bytes = 256u;
    dreq.out_cap_bytes = 200000u;
    dreq.flags = GVU_DEC_FLAG_KEYFRAME;
    dreq.pts_us = 33333u;
    rc = gvu_uc_dispatch(&st, &ops, GVU_SEL_DECODE_FRAME, &dreq, sizeof(dreq), &drsp, sizeof(drsp), &used);
    assert(rc == GVU_OK && drsp.status == GVU_OK);
    assert(drsp.luma_crc32 == 0xa5a55a5au && drsp.pts_us == 33333u);
    assert(mctx.calls == 1u);

    /* 6. Decode without backend returns GVU_ERR_NOT_READY */
    rc = gvu_uc_dispatch(&st, NULL, GVU_SEL_DECODE_FRAME, &dreq, sizeof(dreq), &drsp, sizeof(drsp), &used);
    assert(rc == GVU_ERR_NOT_READY && drsp.status == GVU_ERR_NOT_READY);

    /* 7. GET_STATS reflects 1 decoded frame + 1234us */
    rc = gvu_uc_dispatch(&st, &ops, GVU_SEL_GET_STATS, NULL, 0u, &stats, sizeof(stats), &used);
    assert(rc == GVU_OK && stats.frames_decoded == 1u && stats.bytes_in == 256u && stats.total_decode_us == 1234u);

    /* 8. Close session 1, verify double-close rejected */
    creq.session_id = 1u;
    creq.flags = 0u;
    rc = gvu_uc_dispatch(&st, &ops, GVU_SEL_SESSION_CLOSE, &creq, sizeof(creq), &crsp, sizeof(crsp), &used);
    assert(rc == GVU_OK && crsp.status == GVU_OK && st.active_sessions == 1u);
    rc = gvu_uc_dispatch(&st, &ops, GVU_SEL_SESSION_CLOSE, &creq, sizeof(creq), &crsp, sizeof(crsp), &used);
    assert(rc == GVU_ERR_INVAL);

    gvu_uc_close_all_sessions(&st);
    assert(st.active_sessions == 0u);

    printf("ios16_vpu_userclient: ALL PASS (h264_nv12=%u hevc_4k_p010=%u)\n",
           (unsigned)(98304u + 49152u), (unsigned)givp_hevc_raw_p010_bytes(3840u, 2160u));
    return 0;
}
