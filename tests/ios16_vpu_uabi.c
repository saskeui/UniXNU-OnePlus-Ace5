/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Unit tests for ios16/media/giulia_vpu_uabi.h.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "giulia_vpu_uabi.h"

int main(void)
{
    struct gvu_session_open_req req;

    assert(sizeof(struct gvu_caps_rsp) == 96u);
    assert(sizeof(struct gvu_session_open_req) == 24u);
    assert(sizeof(struct gvu_session_open_rsp) == 40u);
    assert(sizeof(struct gvu_session_close_req) == 8u);
    assert(sizeof(struct gvu_session_close_rsp) == 8u);
    assert(sizeof(struct gvu_decode_frame_req) == 32u);
    assert(sizeof(struct gvu_decode_frame_rsp) == 48u);
    assert(sizeof(struct gvu_stats_rsp) == 48u);

    assert(gvu_validate_open_req(NULL) == GVU_ERR_INVAL);

    memset(&req, 0, sizeof(req));
    req.codec = GVU_CODEC_H264;
    req.pixfmt = GVU_PIXFMT_NV12;
    req.width = 1920u;
    req.height = 1080u;
    assert(gvu_validate_open_req(&req) == GVU_OK);

    /* H.264 + P010 rejected; HEVC + P010 accepted */
    req.pixfmt = GVU_PIXFMT_P010;
    assert(gvu_validate_open_req(&req) == GVU_ERR_INVAL);
    req.codec = GVU_CODEC_HEVC;
    assert(gvu_validate_open_req(&req) == GVU_OK);

    /* Bounds checks */
    req.width = 32u;
    assert(gvu_validate_open_req(&req) == GVU_ERR_INVAL);
    req.width = GVU_MAX_WIDTH + 16u;
    assert(gvu_validate_open_req(&req) == GVU_ERR_INVAL);
    req.width = 3840u;
    req.height = 2160u;
    assert(gvu_validate_open_req(&req) == GVU_OK);

    /* Nonzero flags / reserved rejected */
    req.flags = 1u;
    assert(gvu_validate_open_req(&req) == GVU_ERR_INVAL);
    req.flags = 0u;
    req.reserved0 = 1u;
    assert(gvu_validate_open_req(&req) == GVU_ERR_INVAL);

    printf("ios16_vpu_uabi: ALL PASS\n");
    return 0;
}
