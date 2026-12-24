/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SM8650 Iris VPU v3.3 HEVC (H.265) 8-bit NV12 & 10-bit P010 buffer sizing
 * and HFIv2 Gen2 configuration parameter definitions.
 *
 * Formulas mirror mainline Linux `drivers/media/platform/qcom/iris/iris_vpu_buffer.c`
 * and `iris_hfi_gen2.c` (sm8550_vdec_input_config_param_hevc).
 * Strictly integer-only (-mgeneral-regs-only, zero float/NEON).
 */
#ifndef GIULIA_IRIS_VPU_HEVC_H
#define GIULIA_IRIS_VPU_HEVC_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GIVP_HEVC_DMA_ALIGN             UINT32_C(256)
#define GIVP_HEVC_NUM_HW_PIC_BUF        UINT32_C(32)
#define GIVP_HEVC_LCU_MAX_PELS          UINT32_C(64)
#define GIVP_HEVC_LCU_MIN_PELS          UINT32_C(16)
#define GIVP_HEVC_MAX_SLICE             UINT32_C(3600)
#define GIVP_HEVC_NUM_SLIST_BUF         UINT32_C(100) /* 80 + 20 */
#define GIVP_HEVC_SIZE_SLIST_BUF        UINT32_C(1024)
#define GIVP_HEVC_NUM_FRM_INFO          UINT32_C(48)
#define GIVP_HEVC_DISPLAY_BUF_SIZE      UINT32_C(3072)
#define GIVP_HEVC_NUM_TILE              UINT32_C(4097) /* 128 * 32 + 1 */
#define GIVP_HEVC_SIZE_SEI_USERDATA     UINT32_C(4096)
#define GIVP_HEVC_SIZE_DOLBY_RPU        UINT32_C(41984) /* 41 * 1024 */
#define GIVP_HEVC_SIZE_BSE_CMD_PER_BUF  UINT32_C(64)    /* 16 * sizeof(u32) */
#define GIVP_HEVC_SIZE_VPP_CMD_PER_BUF  UINT32_C(256)
#define GIVP_HEVC_SIZE_HW_PIC_T         UINT32_C(2048)
#define GIVP_HEVC_HDR10_HIST_BYTES      UINT32_C(4096)
#define GIVP_HEVC_BIN_THRESHOLD         UINT32_C(1280 * 736)

/* HFIv2 Gen2 HEVC-specific property & profile/level/tier constants */
#define GIVP_HFI_PROP_TIER              UINT32_C(0x03000109)
#define GIVP_HFI_BIT_DEPTH_10           UINT32_C(0x000a000a) /* (10 << 16) | 10 */
#define GIVP_HFI_HEVC_PROFILE_MAIN      UINT32_C(1)
#define GIVP_HFI_HEVC_PROFILE_MAIN10    UINT32_C(2)
#define GIVP_HFI_HEVC_TIER_MAIN         UINT32_C(0)
#define GIVP_HFI_HEVC_TIER_HIGH         UINT32_C(1)
#define GIVP_HFI_HEVC_LEVEL_5_1         UINT32_C(10)
#define GIVP_HFI_HEVC_LEVEL_6_0         UINT32_C(12)

static inline uint32_t givp_hevc_align_up(uint32_t v, uint32_t a)
{
    return (v + (a - 1u)) & ~(a - 1u);
}

static inline uint32_t givp_hevc_min_u32(uint32_t a, uint32_t b)
{
    return (a < b) ? a : b;
}

static inline uint32_t givp_hevc_max_u32(uint32_t a, uint32_t b)
{
    return (a > b) ? a : b;
}

/* Upstream hfi_buffer_persist_h265d(rpu_enabled). */
static inline uint32_t givp_hevc_persist_bytes(uint32_t rpu_enabled)
{
    uint32_t sz = GIVP_HEVC_SIZE_SLIST_BUF * GIVP_HEVC_NUM_SLIST_BUF
        + GIVP_HEVC_NUM_FRM_INFO * GIVP_HEVC_DISPLAY_BUF_SIZE
        + GIVP_HEVC_NUM_TILE * 4u
        + GIVP_HEVC_NUM_HW_PIC_BUF * GIVP_HEVC_SIZE_SEI_USERDATA
        + (rpu_enabled ? (GIVP_HEVC_NUM_HW_PIC_BUF * GIVP_HEVC_SIZE_DOLBY_RPU) : 0u);
    return givp_hevc_align_up(sz, GIVP_HEVC_DMA_ALIGN);
}

/* Upstream hfi_buffer_comv_h265d(frame_width, frame_height, comv_bufcount). */
static inline uint32_t givp_hevc_comv_bytes(uint32_t width, uint32_t height,
                                            uint32_t comv_bufcount)
{
    uint32_t h_mbs = (height + 15u) >> 4u;
    uint32_t w_mbs = (width + 15u) >> 4u;
    uint32_t per_buf = givp_hevc_align_up((w_mbs * h_mbs) << 8u, 512u);
    return (per_buf * comv_bufcount) + 512u;
}

/* Upstream size_h265d_hw_bin_buffer(width, height, num_vpp_pipes). */
static inline uint32_t givp_hevc_bin_bytes(uint32_t width, uint32_t height,
                                           uint32_t num_vpp_pipes)
{
    uint32_t aw = givp_hevc_align_up(width, 16u);
    uint32_t ah = givp_hevc_align_up(height, 16u);
    uint32_t size_yuv = (aw * ah * 3u) >> 1u;
    uint32_t hdr_ratio;
    uint32_t res_ratio;
    uint32_t sz_hdr;
    uint32_t sz_res;

    if (num_vpp_pipes == 0u) {
        num_vpp_pipes = 4u;
    }
    if (size_yuv <= ((GIVP_HEVC_BIN_THRESHOLD * 3u) >> 1u)) {
        hdr_ratio = 1u; /* H265_CABAC_HDR_RATIO_SM_TOT */
        res_ratio = 6u; /* H265_CABAC_RES_RATIO_SM_TOT */
    } else {
        hdr_ratio = 2u; /* H265_CABAC_HDR_RATIO_HD_TOT */
        res_ratio = 2u; /* H265_CABAC_RES_RATIO_HD_TOT */
    }
    sz_hdr = givp_hevc_align_up((size_yuv * hdr_ratio) / num_vpp_pipes, GIVP_HEVC_DMA_ALIGN);
    sz_res = givp_hevc_align_up((size_yuv * res_ratio) / num_vpp_pipes, GIVP_HEVC_DMA_ALIGN);
    return (sz_hdr + sz_res) * num_vpp_pipes;
}

/* Upstream hfi_buffer_non_comv_h265d(frame_width, frame_height). */
static inline uint32_t givp_hevc_non_comv_bytes(uint32_t width, uint32_t height)
{
    uint32_t w_lcu = givp_hevc_align_up(width, GIVP_HEVC_LCU_MAX_PELS) / GIVP_HEVC_LCU_MIN_PELS;
    uint32_t h_lcu = givp_hevc_align_up(height, GIVP_HEVC_LCU_MAX_PELS) / GIVP_HEVC_LCU_MIN_PELS;
    uint32_t bse_n = givp_hevc_align_up(w_lcu * h_lcu * GIVP_HEVC_NUM_HW_PIC_BUF, GIVP_HEVC_DMA_ALIGN);
    uint32_t bse_sz;
    uint32_t vpp_sz;
    uint32_t total;

    bse_n = givp_hevc_min_u32(bse_n, GIVP_HEVC_MAX_SLICE + 1u);
    bse_sz = 2u * bse_n * GIVP_HEVC_SIZE_BSE_CMD_PER_BUF;
    vpp_sz = givp_hevc_min_u32(bse_n * GIVP_HEVC_SIZE_VPP_CMD_PER_BUF, UINT32_C(1u << 20));
    total = givp_hevc_align_up(bse_sz, GIVP_HEVC_DMA_ALIGN)
        + givp_hevc_align_up(vpp_sz, GIVP_HEVC_DMA_ALIGN)
        + givp_hevc_align_up(GIVP_HEVC_NUM_HW_PIC_BUF * 20u * 22u * 4u, GIVP_HEVC_DMA_ALIGN)
        + givp_hevc_align_up(2u * 2u * w_lcu * h_lcu, GIVP_HEVC_DMA_ALIGN)
        + givp_hevc_align_up(GIVP_HEVC_NUM_HW_PIC_BUF * GIVP_HEVC_SIZE_HW_PIC_T, GIVP_HEVC_DMA_ALIGN)
        + GIVP_HEVC_HDR10_HIST_BYTES;
    return givp_hevc_align_up(total, GIVP_HEVC_DMA_ALIGN);
}

/* Upstream P010 linear 10-bit 4:2:0 output plane size (iris_vdec.c + iris_vpu_buffer.c).
 * Stride = ALIGN(ALIGN(width, 128) * 2, 256), scanline_y = ALIGN(height, 32). */
static inline uint32_t givp_hevc_raw_p010_stride(uint32_t width)
{
    uint32_t aw = givp_hevc_align_up(width, 128u);
    return givp_hevc_align_up(aw * 2u, 256u);
}

static inline uint32_t givp_hevc_raw_p010_bytes(uint32_t width, uint32_t height)
{
    uint32_t stride = givp_hevc_raw_p010_stride(width);
    uint32_t scan_y = givp_hevc_align_up(height, 32u);
    uint32_t scan_uv = scan_y / 2u;
    uint32_t y_bytes = givp_hevc_align_up(stride * scan_y, 4096u);
    uint32_t uv_bytes = givp_hevc_align_up(stride * scan_uv, 4096u);
    return y_bytes + uv_bytes;
}

#ifdef __cplusplus
}
#endif

#endif /* GIULIA_IRIS_VPU_HEVC_H */
