/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * libgiulia-vt — Standalone iOS 16 arm64 Hardware Video Decode C Library
 * backed by SM8650 Iris VPU v3.3 (GiuliaVPU / GiuliaVPUUserClient).
 *
 * Designed for direct linking by /var/jb media tools, FFmpeg/mpv decoders,
 * and VideoToolbox/CoreMedia hardware decode shims.
 */
#ifndef LIBGIULIA_VT_H
#define LIBGIULIA_VT_H

#include <stdint.h>
#include <stddef.h>
#include "giulia_vpu_uabi.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct giulia_vt_session giulia_vt_session_t;

/* Query hardware/firmware capabilities without opening a decode session. */
int giulia_vt_get_caps(struct gvu_caps_rsp *caps_out);

/* Query cumulative kernel Iris VPU decode counters. */
int giulia_vt_get_stats(struct gvu_stats_rsp *stats_out);

/* Open a hardware H.264/HEVC NV12/P010 decode session + map shared buffers. */
int giulia_vt_open(uint32_t codec, uint32_t pixfmt,
                   uint32_t width, uint32_t height,
                   giulia_vt_session_t **sess_out,
                   struct gvu_session_open_rsp *layout_out);

/* Decode one Annex-B NAL frame into caller's NV12/P010 buffer. */
int giulia_vt_decode_frame(giulia_vt_session_t *sess,
                           const uint8_t *nal_data, uint32_t nal_bytes,
                           uint64_t pts_us, uint32_t flags,
                           uint8_t *out_frame, uint32_t out_cap_bytes,
                           struct gvu_decode_frame_rsp *rsp_out);

/* Close hardware session and unmap shared memory. */
void giulia_vt_close(giulia_vt_session_t *sess);

#ifdef __cplusplus
}
#endif

#endif /* LIBGIULIA_VT_H */
