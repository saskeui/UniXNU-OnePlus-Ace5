/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * GiuliaVPU / GiuliaVPUUserClient versioned UABI (SM8650 Iris VPU v3.3).
 *
 * Shared pure-C header between the XNU IOKit kernel extension
 * (GiuliaPlatformResources / GiuliaVPUUserClient) and standalone iOS 16 arm64
 * /var/jb userspace clients (giulia-vpu-cli, libgiulia-vt).
 *
 * Strictly fixed-width little-endian POD structs with explicit padding,
 * zero floats, zero pointer fields (all buffers pass via BO/handle or inline
 * bounded payloads), and compile-time size/alignment assertions.
 */
#ifndef GIULIA_VPU_UABI_H
#define GIULIA_VPU_UABI_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GVU_ABI_VERSION             1u
#define GVU_MAX_WIDTH               4096u
#define GVU_MAX_HEIGHT              2304u
#define GVU_MAX_BITSTREAM_BYTES     (2u * 1024u * 1024u)
#define GVU_MAX_OUT_PLANES          2u
#define GVU_FW_VER_MAX              64u

/* Status codes returned inside response structs */
#define GVU_OK                      0
#define GVU_ERR_INVAL               (-22)
#define GVU_ERR_BUSY                (-16)
#define GVU_ERR_NOT_READY           (-19)
#define GVU_ERR_NOMEM               (-12)
#define GVU_ERR_TIMEOUT             (-110)
#define GVU_ERR_HFI_FATAL           (-5)

/* External method selectors (IOConnectCallStructMethod) */
enum gvu_selector {
    GVU_SEL_GET_CAPS        = 0u,
    GVU_SEL_SESSION_OPEN    = 1u,
    GVU_SEL_SESSION_CLOSE   = 2u,
    GVU_SEL_DECODE_FRAME    = 3u,
    GVU_SEL_GET_STATS       = 4u,
    GVU_SEL_COUNT           = 5u,
};

/* Supported hardware video codecs */
enum gvu_codec {
    GVU_CODEC_H264          = 1u,
    GVU_CODEC_HEVC          = 2u,
    GVU_CODEC_VP9           = 3u,
    GVU_CODEC_AV1           = 4u,
};

/* Output pixel formats */
enum gvu_pixfmt {
    GVU_PIXFMT_NV12         = 1u, /* 8-bit 4:2:0 semi-planar Y + UV */
    GVU_PIXFMT_P010         = 2u, /* 10-bit 4:2:0 semi-planar Y + UV */
};

/* Capability flags */
#define GVU_CAP_H264_DEC            (1u << 0)
#define GVU_CAP_HEVC_DEC            (1u << 1)
#define GVU_CAP_NV12_OUT            (1u << 2)
#define GVU_CAP_P010_OUT            (1u << 3)
#define GVU_CAP_SMMU_CB68           (1u << 4)
#define GVU_CAP_PAS_ONLINE          (1u << 5)

struct gvu_caps_rsp {
    uint32_t abi_version;
    uint32_t hw_version;
    uint32_t caps_flags;
    uint32_t max_width;
    uint32_t max_height;
    uint32_t max_sessions;
    uint32_t active_sessions;
    uint32_t reserved0;
    char     fw_version[GVU_FW_VER_MAX];
};

struct gvu_session_open_req {
    uint32_t codec;          /* enum gvu_codec */
    uint32_t pixfmt;         /* enum gvu_pixfmt */
    uint32_t width;          /* coded width hint (aligned to 16) */
    uint32_t height;         /* coded height hint (aligned to 16) */
    uint32_t flags;          /* reserved, must be 0 */
    uint32_t reserved0;
};

struct gvu_session_open_rsp {
    int32_t  status;
    uint32_t session_id;
    uint32_t out_width;
    uint32_t out_height;
    uint32_t out_stride_y;
    uint32_t out_stride_uv;
    uint32_t out_plane_y_bytes;
    uint32_t out_plane_uv_bytes;
    uint32_t out_total_bytes;
    uint32_t min_output_bufs;
};

struct gvu_session_close_req {
    uint32_t session_id;
    uint32_t flags;
};

struct gvu_session_close_rsp {
    int32_t  status;
    uint32_t reserved0;
};

/* Decode request referencing mapped shared memory regions (type=0 input, type=1 output) */
struct gvu_decode_frame_req {
    uint32_t session_id;
    uint32_t in_offset;      /* byte offset inside mapped input buffer */
    uint32_t in_bytes;       /* Annex-B NAL unit length */
    uint32_t out_offset;     /* byte offset inside mapped output NV12/P010 buffer */
    uint32_t out_cap_bytes;  /* capacity of output slice */
    uint32_t flags;          /* bit 0 = IDR/keyframe, bit 1 = flush */
    uint64_t pts_us;
};

#define GVU_DEC_FLAG_KEYFRAME       (1u << 0)
#define GVU_DEC_FLAG_FLUSH          (1u << 1)

struct gvu_decode_frame_rsp {
    int32_t  status;
    uint32_t width;
    uint32_t height;
    uint32_t stride_y;
    uint32_t stride_uv;
    uint32_t bytes_written;
    uint32_t elapsed_us;
    uint32_t hfi_seq_changes;
    uint64_t pts_us;
    uint32_t luma_crc32;
    uint32_t luma_fnv32;
};

struct gvu_stats_rsp {
    uint64_t frames_decoded;
    uint64_t bytes_in;
    uint64_t bytes_out;
    uint64_t total_decode_us;
    uint32_t hfi_errors;
    uint32_t pas_boots;
    uint32_t smmu_attaches;
    uint32_t reserved0;
};

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(struct gvu_caps_rsp) == 96u, "gvu_caps_rsp ABI size");
_Static_assert(sizeof(struct gvu_session_open_req) == 24u, "gvu_session_open_req ABI size");
_Static_assert(sizeof(struct gvu_session_open_rsp) == 40u, "gvu_session_open_rsp ABI size");
_Static_assert(sizeof(struct gvu_session_close_req) == 8u, "gvu_session_close_req ABI size");
_Static_assert(sizeof(struct gvu_session_close_rsp) == 8u, "gvu_session_close_rsp ABI size");
_Static_assert(sizeof(struct gvu_decode_frame_req) == 32u, "gvu_decode_frame_req ABI size");
_Static_assert(sizeof(struct gvu_decode_frame_rsp) == 48u, "gvu_decode_frame_rsp ABI size");
_Static_assert(sizeof(struct gvu_stats_rsp) == 48u, "gvu_stats_rsp ABI size");
#endif

static inline int gvu_validate_open_req(const struct gvu_session_open_req *req)
{
    if (!req)
        return GVU_ERR_INVAL;
    if (req->codec != GVU_CODEC_H264 && req->codec != GVU_CODEC_HEVC)
        return GVU_ERR_INVAL;
    if (req->pixfmt != GVU_PIXFMT_NV12 && req->pixfmt != GVU_PIXFMT_P010)
        return GVU_ERR_INVAL;
    if (req->codec == GVU_CODEC_H264 && req->pixfmt == GVU_PIXFMT_P010)
        return GVU_ERR_INVAL;
    if (req->width < 64u || req->width > GVU_MAX_WIDTH ||
        req->height < 64u || req->height > GVU_MAX_HEIGHT)
        return GVU_ERR_INVAL;
    if (req->flags != 0u || req->reserved0 != 0u)
        return GVU_ERR_INVAL;
    return GVU_OK;
}

#ifdef __cplusplus
}
#endif

#endif /* GIULIA_VPU_UABI_H */
