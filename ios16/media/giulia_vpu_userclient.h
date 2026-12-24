/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Pure freestanding C11/C++14 UserClient selector dispatcher for
 * GiuliaVPU / GiuliaVPUUserClient (SM8650 Iris VPU v3.3 H.264/HEVC decoder).
 *
 * Bridges IOConnectCallStructMethod to giulia_vpu_uabi.h + giulia_iris_vpu_hevc.h.
 * Zero kernel/libc headers, zero floating point (FP_ARITH == 0), zero heap
 * allocation, strict bounds validation, clean under Clang
 * -mgeneral-regs-only -Weverything -Werror -Wshorten-64-to-32.
 */
#ifndef GIULIA_VPU_USERCLIENT_H
#define GIULIA_VPU_USERCLIENT_H

#include <stdint.h>
#include <stddef.h>
#include "giulia_vpu_uabi.h"
#include "giulia_iris_vpu_hevc.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GVU_MAX_SESSIONS            4u
#define GVU_DEFAULT_MIN_OUT_BUFS    18u

struct gvu_uc_session {
    uint32_t in_use;
    uint32_t session_id;
    uint32_t codec;
    uint32_t pixfmt;
    uint32_t width;
    uint32_t height;
    uint32_t stride_y;
    uint32_t stride_uv;
    uint32_t plane_y_bytes;
    uint32_t plane_uv_bytes;
    uint32_t total_bytes;
    uint32_t min_output_bufs;
};

struct gvu_uc_state {
    uint32_t hw_version;
    uint32_t pas_online;
    uint32_t next_session_id;
    uint32_t active_sessions;
    char     fw_version[GVU_FW_VER_MAX];
    struct gvu_stats_rsp stats;
    struct gvu_uc_session sessions[GVU_MAX_SESSIONS];
};

struct gvu_uc_ops {
    void *ctx;
    int (*decode_frame)(void *ctx,
                        const struct gvu_uc_session *sess,
                        const struct gvu_decode_frame_req *req,
                        struct gvu_decode_frame_rsp *rsp);
};

static inline void gvu_uc_zero(void *dst, size_t n)
{
    uint8_t *p = (uint8_t *)dst;
    size_t i;
    for (i = 0u; i < n; ++i)
        p[i] = 0u;
}

static inline void gvu_uc_copy(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    size_t i;
    for (i = 0u; i < n; ++i)
        d[i] = s[i];
}

static inline int gvu_uc_selector_valid(uint32_t selector)
{
    return (selector < (uint32_t)GVU_SEL_COUNT) ? 1 : 0;
}

static inline void gvu_uc_state_init(struct gvu_uc_state *st)
{
    if (!st)
        return;
    gvu_uc_zero(st, sizeof(*st));
    st->next_session_id = 1u;
}

static inline void gvu_uc_set_hw_info(struct gvu_uc_state *st,
                                      uint32_t hw_version,
                                      uint32_t pas_online,
                                      const char *fw_version)
{
    size_t i;
    if (!st)
        return;
    st->hw_version = hw_version;
    st->pas_online = pas_online ? 1u : 0u;
    gvu_uc_zero(st->fw_version, sizeof(st->fw_version));
    if (fw_version) {
        for (i = 0u; i + 1u < sizeof(st->fw_version) && fw_version[i] != '\0'; ++i)
            st->fw_version[i] = fw_version[i];
        st->fw_version[i] = '\0';
    }
}

static inline void gvu_uc_compute_layout(uint32_t pixfmt,
                                         uint32_t width,
                                         uint32_t height,
                                         uint32_t *out_w,
                                         uint32_t *out_h,
                                         uint32_t *stride_y,
                                         uint32_t *stride_uv,
                                         uint32_t *plane_y_bytes,
                                         uint32_t *plane_uv_bytes,
                                         uint32_t *total_bytes)
{
    uint32_t aw = givp_hevc_align_up(width, 16u);
    uint32_t ah = givp_hevc_align_up(height, 16u);
    uint32_t sy, suv, scan_y, scan_uv, py, puv;

    if (pixfmt == (uint32_t)GVU_PIXFMT_P010) {
        sy = givp_hevc_raw_p010_stride(aw);
        suv = sy;
        scan_y = givp_hevc_align_up(ah, 32u);
        scan_uv = scan_y / 2u;
        py = givp_hevc_align_up(sy * scan_y, 4096u);
        puv = givp_hevc_align_up(suv * scan_uv, 4096u);
    } else {
        /* NV12 linear 8-bit 4:2:0: Iris v3.3 aligns stride to 128, scanlines to 32. */
        sy = givp_hevc_align_up(aw, 128u);
        suv = sy;
        scan_y = givp_hevc_align_up(ah, 32u);
        scan_uv = scan_y / 2u;
        py = givp_hevc_align_up(sy * scan_y, 4096u);
        puv = givp_hevc_align_up(suv * scan_uv, 4096u);
    }

    *out_w = aw;
    *out_h = ah;
    *stride_y = sy;
    *stride_uv = suv;
    *plane_y_bytes = py;
    *plane_uv_bytes = puv;
    *total_bytes = py + puv;
}

static inline struct gvu_uc_session *gvu_uc_find_session(struct gvu_uc_state *st,
                                                         uint32_t session_id)
{
    uint32_t i;
    if (!st || session_id == 0u)
        return (struct gvu_uc_session *)0;
    for (i = 0u; i < GVU_MAX_SESSIONS; ++i) {
        if (st->sessions[i].in_use && st->sessions[i].session_id == session_id)
            return &st->sessions[i];
    }
    return (struct gvu_uc_session *)0;
}

static inline void gvu_uc_close_all_sessions(struct gvu_uc_state *st)
{
    uint32_t i;
    if (!st)
        return;
    for (i = 0u; i < GVU_MAX_SESSIONS; ++i)
        gvu_uc_zero(&st->sessions[i], sizeof(st->sessions[i]));
    st->active_sessions = 0u;
}

static inline int gvu_uc_dispatch(struct gvu_uc_state *st,
                                  const struct gvu_uc_ops *ops,
                                  uint32_t selector,
                                  const void *in_buf, size_t in_len,
                                  void *out_buf, size_t out_cap,
                                  size_t *out_used)
{
    if (!st || !out_used)
        return GVU_ERR_INVAL;
    *out_used = 0u;
    if (out_buf && out_cap > 0u)
        gvu_uc_zero(out_buf, out_cap);

    switch (selector) {
    case GVU_SEL_GET_CAPS: {
        struct gvu_caps_rsp rsp;
        if (in_len != 0u || !out_buf || out_cap != sizeof(rsp))
            return GVU_ERR_INVAL;
        gvu_uc_zero(&rsp, sizeof(rsp));
        rsp.abi_version = GVU_ABI_VERSION;
        rsp.hw_version = st->hw_version;
        rsp.caps_flags = GVU_CAP_H264_DEC | GVU_CAP_HEVC_DEC |
                         GVU_CAP_NV12_OUT | GVU_CAP_P010_OUT |
                         GVU_CAP_SMMU_CB68 |
                         (st->pas_online ? GVU_CAP_PAS_ONLINE : 0u);
        rsp.max_width = GVU_MAX_WIDTH;
        rsp.max_height = GVU_MAX_HEIGHT;
        rsp.max_sessions = GVU_MAX_SESSIONS;
        rsp.active_sessions = st->active_sessions;
        gvu_uc_copy(rsp.fw_version, st->fw_version, sizeof(rsp.fw_version));
        rsp.fw_version[sizeof(rsp.fw_version) - 1u] = '\0';
        gvu_uc_copy(out_buf, &rsp, sizeof(rsp));
        *out_used = sizeof(rsp);
        return GVU_OK;
    }
    case GVU_SEL_GET_STATS: {
        if (in_len != 0u || !out_buf || out_cap != sizeof(st->stats))
            return GVU_ERR_INVAL;
        gvu_uc_copy(out_buf, &st->stats, sizeof(st->stats));
        *out_used = sizeof(st->stats);
        return GVU_OK;
    }
    case GVU_SEL_SESSION_OPEN: {
        struct gvu_session_open_req req;
        struct gvu_session_open_rsp rsp;
        struct gvu_uc_session *slot = (struct gvu_uc_session *)0;
        uint32_t i;
        int rc;

        if (!in_buf || in_len != sizeof(req) || !out_buf || out_cap != sizeof(rsp))
            return GVU_ERR_INVAL;
        gvu_uc_copy(&req, in_buf, sizeof(req));
        gvu_uc_zero(&rsp, sizeof(rsp));

        rc = gvu_validate_open_req(&req);
        if (rc != GVU_OK) {
            rsp.status = rc;
            gvu_uc_copy(out_buf, &rsp, sizeof(rsp));
            *out_used = sizeof(rsp);
            return rc;
        }
        for (i = 0u; i < GVU_MAX_SESSIONS; ++i) {
            if (!st->sessions[i].in_use) {
                slot = &st->sessions[i];
                break;
            }
        }
        if (!slot) {
            rsp.status = GVU_ERR_BUSY;
            gvu_uc_copy(out_buf, &rsp, sizeof(rsp));
            *out_used = sizeof(rsp);
            return GVU_ERR_BUSY;
        }

        gvu_uc_zero(slot, sizeof(*slot));
        slot->in_use = 1u;
        slot->session_id = st->next_session_id++;
        if (st->next_session_id == 0u)
            st->next_session_id = 1u;
        slot->codec = req.codec;
        slot->pixfmt = req.pixfmt;
        slot->min_output_bufs = GVU_DEFAULT_MIN_OUT_BUFS;
        gvu_uc_compute_layout(req.pixfmt, req.width, req.height,
                              &slot->width, &slot->height,
                              &slot->stride_y, &slot->stride_uv,
                              &slot->plane_y_bytes, &slot->plane_uv_bytes,
                              &slot->total_bytes);
        st->active_sessions++;

        rsp.status = GVU_OK;
        rsp.session_id = slot->session_id;
        rsp.out_width = slot->width;
        rsp.out_height = slot->height;
        rsp.out_stride_y = slot->stride_y;
        rsp.out_stride_uv = slot->stride_uv;
        rsp.out_plane_y_bytes = slot->plane_y_bytes;
        rsp.out_plane_uv_bytes = slot->plane_uv_bytes;
        rsp.out_total_bytes = slot->total_bytes;
        rsp.min_output_bufs = slot->min_output_bufs;
        gvu_uc_copy(out_buf, &rsp, sizeof(rsp));
        *out_used = sizeof(rsp);
        return GVU_OK;
    }
    case GVU_SEL_SESSION_CLOSE: {
        struct gvu_session_close_req req;
        struct gvu_session_close_rsp rsp;
        struct gvu_uc_session *slot;

        if (!in_buf || in_len != sizeof(req) || !out_buf || out_cap != sizeof(rsp))
            return GVU_ERR_INVAL;
        gvu_uc_copy(&req, in_buf, sizeof(req));
        gvu_uc_zero(&rsp, sizeof(rsp));
        if (req.flags != 0u) {
            rsp.status = GVU_ERR_INVAL;
            gvu_uc_copy(out_buf, &rsp, sizeof(rsp));
            *out_used = sizeof(rsp);
            return GVU_ERR_INVAL;
        }
        slot = gvu_uc_find_session(st, req.session_id);
        if (!slot) {
            rsp.status = GVU_ERR_INVAL;
            gvu_uc_copy(out_buf, &rsp, sizeof(rsp));
            *out_used = sizeof(rsp);
            return GVU_ERR_INVAL;
        }
        gvu_uc_zero(slot, sizeof(*slot));
        if (st->active_sessions > 0u)
            st->active_sessions--;
        rsp.status = GVU_OK;
        gvu_uc_copy(out_buf, &rsp, sizeof(rsp));
        *out_used = sizeof(rsp);
        return GVU_OK;
    }
    case GVU_SEL_DECODE_FRAME: {
        struct gvu_decode_frame_req req;
        struct gvu_decode_frame_rsp rsp;
        struct gvu_uc_session *slot;
        int rc;

        if (!in_buf || in_len != sizeof(req) || !out_buf || out_cap != sizeof(rsp))
            return GVU_ERR_INVAL;
        gvu_uc_copy(&req, in_buf, sizeof(req));
        gvu_uc_zero(&rsp, sizeof(rsp));
        slot = gvu_uc_find_session(st, req.session_id);
        if (!slot) {
            rsp.status = GVU_ERR_INVAL;
            gvu_uc_copy(out_buf, &rsp, sizeof(rsp));
            *out_used = sizeof(rsp);
            return GVU_ERR_INVAL;
        }
        if (req.in_bytes == 0u || req.in_bytes > GVU_MAX_BITSTREAM_BYTES ||
            req.out_cap_bytes < slot->total_bytes) {
            rsp.status = GVU_ERR_INVAL;
            gvu_uc_copy(out_buf, &rsp, sizeof(rsp));
            *out_used = sizeof(rsp);
            return GVU_ERR_INVAL;
        }
        if (!ops || !ops->decode_frame) {
            rsp.status = GVU_ERR_NOT_READY;
            gvu_uc_copy(out_buf, &rsp, sizeof(rsp));
            *out_used = sizeof(rsp);
            return GVU_ERR_NOT_READY;
        }
        rc = ops->decode_frame(ops->ctx, slot, &req, &rsp);
        rsp.status = rc;
        if (rc == GVU_OK) {
            st->stats.frames_decoded++;
            st->stats.bytes_in += (uint64_t)req.in_bytes;
            st->stats.bytes_out += (uint64_t)rsp.bytes_written;
            st->stats.total_decode_us += (uint64_t)rsp.elapsed_us;
        } else {
            st->stats.hfi_errors++;
        }
        gvu_uc_copy(out_buf, &rsp, sizeof(rsp));
        *out_used = sizeof(rsp);
        return rc;
    }
    default:
        return GVU_ERR_INVAL;
    }
}

#ifdef __cplusplus
}
#endif

#endif /* GIULIA_VPU_USERCLIENT_H */
