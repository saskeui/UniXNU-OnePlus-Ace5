/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * libgiulia-vt — iOS 16 arm64 Iris VPU v3.3 userspace client library.
 */
#include <stdlib.h>
#include <string.h>
#include <mach/mach.h>
#include <IOKit/IOKitLib.h>

#include "libgiulia-vt.h"

struct giulia_vt_session {
    io_connect_t conn;
    uint32_t session_id;
    struct gvu_session_open_rsp layout;
    mach_vm_address_t in_addr;
    mach_vm_size_t in_size;
    mach_vm_address_t out_addr;
    mach_vm_size_t out_size;
};

static int open_vpu_connect(io_connect_t *conn_out)
{
    io_service_t svc;
    io_connect_t conn = IO_OBJECT_NULL;
    kern_return_t kr;

    if (!conn_out)
        return GVU_ERR_INVAL;
    *conn_out = IO_OBJECT_NULL;
    svc = IOServiceGetMatchingService(kIOMainPortDefault,
                                      IOServiceMatching("GiuliaVPU"));
    if (svc == IO_OBJECT_NULL)
        return GVU_ERR_NOT_READY;
    kr = IOServiceOpen(svc, mach_task_self(), 0u, &conn);
    IOObjectRelease(svc);
    if (kr != KERN_SUCCESS || conn == IO_OBJECT_NULL)
        return GVU_ERR_NOT_READY;
    *conn_out = conn;
    return GVU_OK;
}

int giulia_vt_get_caps(struct gvu_caps_rsp *caps_out)
{
    io_connect_t conn = IO_OBJECT_NULL;
    size_t out_len = sizeof(*caps_out);
    kern_return_t kr;
    int rc;

    if (!caps_out)
        return GVU_ERR_INVAL;
    memset(caps_out, 0, sizeof(*caps_out));
    rc = open_vpu_connect(&conn);
    if (rc != GVU_OK)
        return rc;
    kr = IOConnectCallStructMethod(conn, GVU_SEL_GET_CAPS,
                                   NULL, 0u, caps_out, &out_len);
    IOServiceClose(conn);
    if (kr != KERN_SUCCESS || out_len != sizeof(*caps_out))
        return GVU_ERR_HFI_FATAL;
    caps_out->fw_version[sizeof(caps_out->fw_version) - 1u] = '\0';
    return GVU_OK;
}

int giulia_vt_get_stats(struct gvu_stats_rsp *stats_out)
{
    io_connect_t conn = IO_OBJECT_NULL;
    size_t out_len = sizeof(*stats_out);
    kern_return_t kr;
    int rc;

    if (!stats_out)
        return GVU_ERR_INVAL;
    memset(stats_out, 0, sizeof(*stats_out));
    rc = open_vpu_connect(&conn);
    if (rc != GVU_OK)
        return rc;
    kr = IOConnectCallStructMethod(conn, GVU_SEL_GET_STATS,
                                   NULL, 0u, stats_out, &out_len);
    IOServiceClose(conn);
    if (kr != KERN_SUCCESS || out_len != sizeof(*stats_out))
        return GVU_ERR_HFI_FATAL;
    return GVU_OK;
}

int giulia_vt_open(uint32_t codec, uint32_t pixfmt,
                   uint32_t width, uint32_t height,
                   giulia_vt_session_t **sess_out,
                   struct gvu_session_open_rsp *layout_out)
{
    struct gvu_session_open_req req;
    giulia_vt_session_t *s;
    size_t out_len;
    kern_return_t kr;
    int rc;

    if (!sess_out)
        return GVU_ERR_INVAL;
    *sess_out = NULL;

    memset(&req, 0, sizeof(req));
    req.codec = codec;
    req.pixfmt = pixfmt;
    req.width = width;
    req.height = height;
    rc = gvu_validate_open_req(&req);
    if (rc != GVU_OK)
        return rc;

    s = (giulia_vt_session_t *)calloc(1u, sizeof(*s));
    if (!s)
        return GVU_ERR_NOMEM;

    rc = open_vpu_connect(&s->conn);
    if (rc != GVU_OK) {
        free(s);
        return rc;
    }

    out_len = sizeof(s->layout);
    kr = IOConnectCallStructMethod(s->conn, GVU_SEL_SESSION_OPEN,
                                   &req, sizeof(req), &s->layout, &out_len);
    if (kr != KERN_SUCCESS || out_len != sizeof(s->layout) ||
        s->layout.status != GVU_OK) {
        int err = (out_len == sizeof(s->layout) && s->layout.status != GVU_OK)
            ? s->layout.status : GVU_ERR_HFI_FATAL;
        IOServiceClose(s->conn);
        free(s);
        return err;
    }
    s->session_id = s->layout.session_id;

    /* Map shared bitstream input (type 0) and NV12/P010 output (type 1) buffers */
    kr = IOConnectMapMemory64(s->conn, 0u, mach_task_self(),
                              &s->in_addr, &s->in_size, kIOMapAnywhere);
    if (kr != KERN_SUCCESS || s->in_addr == 0u) {
        giulia_vt_close(s);
        return GVU_ERR_NOMEM;
    }
    kr = IOConnectMapMemory64(s->conn, 1u, mach_task_self(),
                              &s->out_addr, &s->out_size, kIOMapAnywhere);
    if (kr != KERN_SUCCESS || s->out_addr == 0u) {
        giulia_vt_close(s);
        return GVU_ERR_NOMEM;
    }

    if (layout_out)
        *layout_out = s->layout;
    *sess_out = s;
    return GVU_OK;
}

int giulia_vt_decode_frame(giulia_vt_session_t *sess,
                           const uint8_t *nal_data, uint32_t nal_bytes,
                           uint64_t pts_us, uint32_t flags,
                           uint8_t *out_frame, uint32_t out_cap_bytes,
                           struct gvu_decode_frame_rsp *rsp_out)
{
    struct gvu_decode_frame_req req;
    struct gvu_decode_frame_rsp rsp;
    size_t out_len = sizeof(rsp);
    kern_return_t kr;

    if (!sess || !nal_data || nal_bytes == 0u || !out_frame ||
        (mach_vm_size_t)nal_bytes > sess->in_size ||
        (mach_vm_size_t)out_cap_bytes > sess->out_size ||
        out_cap_bytes < sess->layout.out_total_bytes) {
        return GVU_ERR_INVAL;
    }

    memcpy((void *)(uintptr_t)sess->in_addr, nal_data, nal_bytes);
    memset(&req, 0, sizeof(req));
    memset(&rsp, 0, sizeof(rsp));
    req.session_id = sess->session_id;
    req.in_offset = 0u;
    req.in_bytes = nal_bytes;
    req.out_offset = 0u;
    req.out_cap_bytes = out_cap_bytes;
    req.flags = flags;
    req.pts_us = pts_us;

    kr = IOConnectCallStructMethod(sess->conn, GVU_SEL_DECODE_FRAME,
                                   &req, sizeof(req), &rsp, &out_len);
    if (rsp_out && out_len == sizeof(rsp))
        *rsp_out = rsp;
    if (kr != KERN_SUCCESS || out_len != sizeof(rsp) || rsp.status != GVU_OK) {
        return (out_len == sizeof(rsp) && rsp.status != GVU_OK)
            ? rsp.status : GVU_ERR_HFI_FATAL;
    }
    if (rsp.bytes_written > 0u && rsp.bytes_written <= out_cap_bytes) {
        memcpy(out_frame, (const void *)(uintptr_t)sess->out_addr, rsp.bytes_written);
    }
    return GVU_OK;
}

void giulia_vt_close(giulia_vt_session_t *sess)
{
    if (!sess)
        return;
    if (sess->conn != IO_OBJECT_NULL) {
        if (sess->out_addr != 0u)
            IOConnectUnmapMemory64(sess->conn, 1u, mach_task_self(), sess->out_addr);
        if (sess->in_addr != 0u)
            IOConnectUnmapMemory64(sess->conn, 0u, mach_task_self(), sess->in_addr);
        if (sess->session_id != 0u) {
            struct gvu_session_close_req creq;
            struct gvu_session_close_rsp crsp;
            size_t out_len = sizeof(crsp);
            creq.session_id = sess->session_id;
            creq.flags = 0u;
            (void)IOConnectCallStructMethod(sess->conn, GVU_SEL_SESSION_CLOSE,
                                            &creq, sizeof(creq), &crsp, &out_len);
        }
        IOServiceClose(sess->conn);
    }
    free(sess);
}
