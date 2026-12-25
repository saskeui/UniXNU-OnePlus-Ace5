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

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc++98-compat-pedantic"
#if defined(__clang_major__) && __clang_major__ >= 16
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"
#endif
#endif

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
#ifndef GIVP_HFI_CODEC_DECODE_HEVC
#define GIVP_HFI_CODEC_DECODE_HEVC      UINT32_C(3)
#endif
#ifndef GIVP_HFI_COLOR_FMT_P010
#define GIVP_HFI_COLOR_FMT_P010         UINT32_C(3)
#endif
#ifndef GIVP_HFI_COLOR_FMT_TP10_UBWC
#define GIVP_HFI_COLOR_FMT_TP10_UBWC    UINT32_C(4)
#endif
#define GIVP_HFI_PROP_TIER              UINT32_C(0x03000109)
#define GIVP_HFI_BIT_DEPTH_10           UINT32_C(0x000a000a) /* (10 << 16) | 10 */
#define GIVP_HFI_HEVC_PROFILE_MAIN      UINT32_C(1)
#define GIVP_HFI_HEVC_PROFILE_MAIN10    UINT32_C(2)
#define GIVP_HFI_HEVC_TIER_MAIN         UINT32_C(0)
#define GIVP_HFI_HEVC_TIER_HIGH         UINT32_C(1)
#define GIVP_HFI_HEVC_LEVEL_5_1         UINT32_C(10)
#define GIVP_HFI_HEVC_LEVEL_6_0         UINT32_C(12)

/* HEVC Annex-B NAL unit types (ITU-T H.265 Table 7-1). */
#define GIVP_HEVC_NAL_IDR_W_RADL        UINT32_C(19)
#define GIVP_HEVC_NAL_IDR_N_LP          UINT32_C(20)
#define GIVP_HEVC_NAL_VPS               UINT32_C(32)
#define GIVP_HEVC_NAL_SPS               UINT32_C(33)
#define GIVP_HEVC_NAL_PPS               UINT32_C(34)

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

/* Upstream hfi_buffer_line_h265d(frame_width, frame_height, is_opb, num_vpp_pipes)
 * in drivers/media/platform/qcom/iris/iris_vpu_buffer.c. */
static inline uint32_t givp_hevc_line_bytes(uint32_t width, uint32_t height,
                                            uint32_t is_10bit, uint32_t num_vpp_pipes)
{
    uint32_t fe_top_data;
    uint32_t fe_top_ctrl;
    uint32_t fe_left_ctrl;
    uint32_t se_left_ctrl;
    uint32_t se_top_ctrl;
    uint32_t pe_top_data;
    uint32_t vsp_top;
    uint32_t vsp_left;
    uint32_t recon_meta;
    uint32_t qp;
    uint32_t sz;
    uint32_t vpss_lb = 0u;

    if (num_vpp_pipes == 0u) {
        num_vpp_pipes = 4u;
    }

    fe_top_data = UINT32_C(640) * (givp_hevc_align_up(width, 64u) + 8u) * 2u;
    fe_top_ctrl = UINT32_C(64) * (givp_hevc_align_up(width, 64u) / 16u);
    fe_left_ctrl = UINT32_C(64) * (givp_hevc_align_up(height, 64u) / 16u);
    se_left_ctrl = givp_hevc_max_u32(
        ((height + 15u) / 8u) * UINT32_C(16),
        givp_hevc_max_u32(((height + 31u) / 8u) * UINT32_C(16),
                          ((height + 63u) / 8u) * UINT32_C(16)));
    se_top_ctrl = (UINT32_C(64) / 8u * (UINT32_C(128) / 8u)) * ((width + 15u) >> 4u);
    pe_top_data = UINT32_C(384) * (givp_hevc_align_up(width, 16u) / 16u);
    vsp_top = ((width + 63u) >> 6u) * UINT32_C(128);
    vsp_left = ((height + 63u) >> 6u) * UINT32_C(128);
    recon_meta = givp_hevc_align_up(height, 16u) * UINT32_C(32);
    qp = ((width + 63u) / 64u) * ((height + 63u) / 64u) * UINT32_C(128);

    sz = givp_hevc_align_up(fe_top_data, GIVP_HEVC_DMA_ALIGN)
        + givp_hevc_align_up(fe_top_ctrl, GIVP_HEVC_DMA_ALIGN)
        + givp_hevc_align_up(fe_left_ctrl, GIVP_HEVC_DMA_ALIGN) * num_vpp_pipes
        + givp_hevc_align_up(se_left_ctrl, GIVP_HEVC_DMA_ALIGN) * num_vpp_pipes
        + givp_hevc_align_up(se_top_ctrl, GIVP_HEVC_DMA_ALIGN)
        + givp_hevc_align_up(pe_top_data, GIVP_HEVC_DMA_ALIGN)
        + givp_hevc_align_up(vsp_top, GIVP_HEVC_DMA_ALIGN)
        + givp_hevc_align_up(vsp_left, GIVP_HEVC_DMA_ALIGN) * num_vpp_pipes
        + givp_hevc_align_up(recon_meta, GIVP_HEVC_DMA_ALIGN) * 4u
        + givp_hevc_align_up(qp, GIVP_HEVC_DMA_ALIGN);

    if (is_10bit != 0u) {
        uint32_t opb_top_luma = (givp_hevc_align_up(width, 32u) / 32u) * UINT32_C(256);
        uint32_t opb_top_chroma;
        uint32_t opb_llb_uv;
        uint32_t opb_llb_y;

        opb_top_luma = givp_hevc_align_up(opb_top_luma, GIVP_HEVC_DMA_ALIGN)
            + (UINT32_C(32) - 1u) * UINT32_C(256);
        opb_top_luma = givp_hevc_max_u32(opb_top_luma,
                                         UINT32_C(32) * givp_hevc_align_up(height, 8u));
        opb_top_chroma = opb_top_luma;
        opb_llb_uv = givp_hevc_align_up((givp_hevc_align_up(height, 8u) / 2u) * UINT32_C(64),
                                        32u);
        opb_llb_y = opb_llb_uv;
        vpss_lb = opb_top_luma + opb_top_chroma + opb_llb_uv + opb_llb_y;
    }

    return givp_hevc_align_up(sz + vpss_lb, GIVP_HEVC_DMA_ALIGN);
}

/* Validate an Annex-B HEVC IDR access unit: confirms start codes and presence of
 * VPS(32), SPS(33), PPS(34), and IDR(19 or 20) NAL units with valid 2-byte headers.
 * Returns 1 if valid, 0 otherwise. */
static inline int givp_hevc_validate_annexb_idr(const uint8_t *buf, uint32_t len)
{
    uint32_t pos = 0u;
    uint32_t has_vps = 0u;
    uint32_t has_sps = 0u;
    uint32_t has_pps = 0u;
    uint32_t has_idr = 0u;

    if (!buf || len < UINT32_C(6)) {
        return 0;
    }

    if (buf[0] == 0u && buf[1] == 0u && buf[2] == 0u && buf[3] == 1u) {
        pos = 4u;
    } else if (buf[0] == 0u && buf[1] == 0u && buf[2] == 1u) {
        pos = 3u;
    } else {
        return 0;
    }

    while (pos < len) {
        uint32_t next = pos;
        uint32_t nal_end = len;
        uint32_t next_pos = len;
        uint32_t nal_type;
        uint32_t tid_plus1;

        while (next + UINT32_C(3) <= len) {
            if (next + UINT32_C(4) <= len
                && buf[next] == 0u && buf[next + 1u] == 0u
                && buf[next + 2u] == 0u && buf[next + 3u] == 1u) {
                nal_end = next;
                next_pos = next + 4u;
                break;
            }
            if (buf[next] == 0u && buf[next + 1u] == 0u && buf[next + 2u] == 1u) {
                nal_end = next;
                next_pos = next + 3u;
                break;
            }
            ++next;
        }

        if (nal_end - pos < UINT32_C(2)) {
            return 0;
        }
        {
            uint32_t b0 = buf[pos];
            uint32_t b1 = buf[pos + 1u];

            if ((b0 & 0x80u) != 0u) {
                return 0;
            }
            nal_type = (b0 >> 1u) & 0x3fu;
            tid_plus1 = b1 & 0x07u;
        }
        if (tid_plus1 == 0u) {
            return 0;
        }

        if (nal_type == GIVP_HEVC_NAL_VPS) {
            has_vps = 1u;
        } else if (nal_type == GIVP_HEVC_NAL_SPS) {
            has_sps = 1u;
        } else if (nal_type == GIVP_HEVC_NAL_PPS) {
            has_pps = 1u;
        } else if (nal_type == GIVP_HEVC_NAL_IDR_W_RADL
                   || nal_type == GIVP_HEVC_NAL_IDR_N_LP) {
            has_idr = 1u;
        }

        if (next_pos < len && next_pos == nal_end) {
            return 0;
        }
        pos = next_pos;
    }

    return (has_vps && has_sps && has_pps && has_idr) ? 1 : 0;
}

/* Verified minimal 320x240 HEVC (H.265) Main Profile Level 3.0 8-bit 4:2:0
 * Annex-B single IDR frame (VPS len=24, SPS len=41, PPS len=7, IDR_N_LP len=683;
 * 771 bytes total, no SEI). Verified with ffprobe (hevc Main level=90 yuv420p
 * 320x240) and ffmpeg decode to 115200 NV12 bytes (luma CRC32=0xdc5b3898). */
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-const-variable"
#endif
#define GIVP_HFI_DEC_HEVC_IDR_320X240_BYTES 771u
static const uint8_t givp_hfi_dec_hevc_idr_320x240[GIVP_HFI_DEC_HEVC_IDR_320X240_BYTES] = {
    0x00u, 0x00u, 0x00u, 0x01u, 0x40u, 0x01u, 0x0cu, 0x01u, 0xffu, 0xffu, 0x01u, 0x60u,
    0x00u, 0x00u, 0x03u, 0x00u, 0x90u, 0x00u, 0x00u, 0x03u, 0x00u, 0x00u, 0x03u, 0x00u,
    0x5au, 0x95u, 0x98u, 0x09u, 0x00u, 0x00u, 0x00u, 0x01u, 0x42u, 0x01u, 0x01u, 0x01u,
    0x60u, 0x00u, 0x00u, 0x03u, 0x00u, 0x90u, 0x00u, 0x00u, 0x03u, 0x00u, 0x00u, 0x03u,
    0x00u, 0x5au, 0xa0u, 0x0au, 0x08u, 0x0fu, 0x16u, 0x59u, 0x59u, 0xa4u, 0x93u, 0x2bu,
    0x9au, 0x02u, 0x00u, 0x00u, 0x03u, 0x00u, 0x02u, 0x00u, 0x00u, 0x03u, 0x00u, 0x3cu,
    0x10u, 0x00u, 0x00u, 0x00u, 0x01u, 0x44u, 0x01u, 0xc1u, 0x72u, 0xb4u, 0x62u, 0x40u,
    0x00u, 0x00u, 0x00u, 0x01u, 0x28u, 0x01u, 0xafu, 0x08u, 0x48u, 0x22u, 0x9au, 0xc6u,
    0x52u, 0xf9u, 0xefu, 0x55u, 0x70u, 0x91u, 0xc2u, 0x0au, 0x31u, 0x43u, 0xc7u, 0xe2u,
    0x1au, 0x92u, 0x7eu, 0x9au, 0x2fu, 0x5fu, 0xb9u, 0x29u, 0xf9u, 0xb8u, 0x6eu, 0xb3u,
    0xe6u, 0xf7u, 0x9eu, 0x08u, 0x16u, 0x3cu, 0x1cu, 0xa6u, 0x15u, 0xf8u, 0xddu, 0x64u,
    0x60u, 0xf5u, 0xf8u, 0xefu, 0x8fu, 0x0eu, 0x88u, 0xe9u, 0x63u, 0xd7u, 0x0bu, 0x76u,
    0x60u, 0xd3u, 0xfau, 0x0fu, 0x48u, 0x9bu, 0x5du, 0x5eu, 0xa1u, 0xbfu, 0x7cu, 0xbeu,
    0x45u, 0xd1u, 0x96u, 0x3eu, 0x98u, 0x16u, 0x58u, 0x7du, 0xaau, 0x85u, 0xe6u, 0x7du,
    0x2fu, 0x4du, 0x2au, 0xd5u, 0x0au, 0x3cu, 0x8du, 0x42u, 0x9au, 0x60u, 0x37u, 0xe8u,
    0x32u, 0xc0u, 0xe5u, 0x65u, 0x23u, 0x23u, 0x67u, 0x10u, 0x59u, 0x1du, 0xeau, 0x94u,
    0x7fu, 0x00u, 0xeau, 0x66u, 0x5bu, 0x55u, 0x5du, 0xb5u, 0xbdu, 0xc7u, 0xc8u, 0xd2u,
    0x9cu, 0xdfu, 0x35u, 0x70u, 0x53u, 0x88u, 0x7au, 0x1bu, 0x92u, 0x82u, 0x26u, 0xcfu,
    0x47u, 0x81u, 0xb9u, 0x2bu, 0x5cu, 0x99u, 0x8du, 0x17u, 0x11u, 0x29u, 0x6fu, 0x88u,
    0x53u, 0x48u, 0x94u, 0x23u, 0x8eu, 0x2cu, 0x7cu, 0x31u, 0xcfu, 0x2fu, 0xe7u, 0xfbu,
    0x63u, 0x11u, 0x00u, 0xa9u, 0x72u, 0xceu, 0x78u, 0x96u, 0x45u, 0x6bu, 0x38u, 0x2au,
    0xc0u, 0xafu, 0xb4u, 0x25u, 0x1bu, 0x8au, 0x0du, 0x29u, 0x48u, 0x35u, 0x19u, 0x7cu,
    0x08u, 0x76u, 0x7du, 0x0au, 0xbeu, 0x21u, 0x48u, 0x96u, 0xa8u, 0x53u, 0x4cu, 0x0bu,
    0x97u, 0xedu, 0xefu, 0x9eu, 0x78u, 0xa7u, 0xc3u, 0x68u, 0x82u, 0xedu, 0xdbu, 0xe4u,
    0x0eu, 0x7du, 0xc3u, 0x64u, 0x3au, 0x8cu, 0x15u, 0x66u, 0x83u, 0x3cu, 0x4cu, 0x66u,
    0x9fu, 0xadu, 0x46u, 0xceu, 0xecu, 0x18u, 0x14u, 0x7au, 0xb7u, 0x8eu, 0x8cu, 0x46u,
    0x43u, 0xdbu, 0x97u, 0xc8u, 0xceu, 0xb3u, 0x67u, 0xa3u, 0xb4u, 0xceu, 0xadu, 0x3du,
    0x5au, 0x80u, 0xd1u, 0xffu, 0xdau, 0x8cu, 0xe6u, 0x81u, 0xa6u, 0x2fu, 0x52u, 0xa9u,
    0x76u, 0x62u, 0x60u, 0xf8u, 0xbcu, 0x5au, 0xbfu, 0x99u, 0x8cu, 0xdbu, 0x27u, 0x69u,
    0xc4u, 0x9au, 0xb3u, 0x60u, 0x4fu, 0x64u, 0xe3u, 0x9fu, 0xb1u, 0x96u, 0x38u, 0x57u,
    0xf9u, 0x91u, 0xf0u, 0x09u, 0xa7u, 0xbcu, 0xd6u, 0x31u, 0x50u, 0xa9u, 0x36u, 0xb3u,
    0x5au, 0x8bu, 0x97u, 0x37u, 0x0eu, 0x55u, 0x41u, 0x38u, 0x77u, 0x31u, 0x1eu, 0x5fu,
    0xaau, 0x9bu, 0xdfu, 0x67u, 0x20u, 0xaau, 0x94u, 0xeeu, 0x71u, 0x74u, 0xfau, 0xc5u,
    0x99u, 0x21u, 0x5fu, 0x25u, 0x3du, 0xe6u, 0x9au, 0xfau, 0xc8u, 0xa1u, 0xdfu, 0x53u,
    0x4au, 0xdbu, 0x48u, 0x5eu, 0x45u, 0x15u, 0x66u, 0xedu, 0xc6u, 0xa8u, 0x96u, 0x73u,
    0x1cu, 0x57u, 0xb4u, 0x4eu, 0xc2u, 0xb0u, 0x41u, 0x56u, 0x3eu, 0x4eu, 0x35u, 0xa5u,
    0x54u, 0xd9u, 0xccu, 0xcbu, 0x61u, 0x53u, 0xd0u, 0x49u, 0xcdu, 0xe0u, 0x91u, 0xe9u,
    0x2bu, 0x2du, 0xf2u, 0xf7u, 0x2fu, 0x2bu, 0xd6u, 0x5au, 0xddu, 0xdbu, 0x04u, 0x53u,
    0x35u, 0x55u, 0x18u, 0x96u, 0xf1u, 0x5du, 0x3fu, 0xe3u, 0xb4u, 0x1eu, 0x42u, 0x66u,
    0x1cu, 0x0bu, 0xd1u, 0x66u, 0xacu, 0x8bu, 0xdcu, 0xd5u, 0xfbu, 0x93u, 0x9cu, 0xdau,
    0x32u, 0x6cu, 0xdau, 0x0fu, 0x05u, 0x69u, 0xdeu, 0xddu, 0xb6u, 0xf6u, 0x3bu, 0xc9u,
    0xa5u, 0x06u, 0x93u, 0x24u, 0x53u, 0x30u, 0xd8u, 0xe4u, 0x66u, 0xd8u, 0x0au, 0xd1u,
    0x97u, 0x9au, 0x19u, 0xc1u, 0xf2u, 0x32u, 0x40u, 0x42u, 0x9fu, 0x2cu, 0xc1u, 0xd1u,
    0x66u, 0xc9u, 0x66u, 0xb0u, 0x1fu, 0x14u, 0x6bu, 0xdcu, 0xfbu, 0xcdu, 0x49u, 0xdcu,
    0x39u, 0x6fu, 0x98u, 0xfcu, 0xdcu, 0xbeu, 0xcbu, 0x81u, 0x1fu, 0x4fu, 0x84u, 0x4cu,
    0xa6u, 0xebu, 0xc8u, 0x12u, 0xd0u, 0xb2u, 0x06u, 0x8au, 0xeau, 0x51u, 0x5au, 0x6du,
    0x51u, 0x6du, 0xf4u, 0x8cu, 0xf4u, 0x07u, 0xd5u, 0xb0u, 0x64u, 0x34u, 0x2du, 0x41u,
    0xaau, 0x1du, 0x25u, 0x98u, 0x70u, 0x19u, 0xd4u, 0xdfu, 0x13u, 0xf4u, 0xadu, 0x0eu,
    0x91u, 0x2fu, 0xefu, 0x1eu, 0x1eu, 0xa0u, 0x2bu, 0x60u, 0xd3u, 0x37u, 0x93u, 0xc6u,
    0x0cu, 0xa3u, 0x40u, 0xd6u, 0x09u, 0xebu, 0x93u, 0x29u, 0x55u, 0x3fu, 0x2cu, 0xe9u,
    0xd0u, 0x96u, 0x4bu, 0xb3u, 0x49u, 0x44u, 0x71u, 0xc5u, 0x62u, 0xbcu, 0x1au, 0xebu,
    0x5au, 0x67u, 0x22u, 0x7fu, 0xf5u, 0x45u, 0x42u, 0xffu, 0x8cu, 0x13u, 0xc7u, 0xbeu,
    0x35u, 0xd6u, 0xd6u, 0x68u, 0xf6u, 0xa8u, 0xa2u, 0xa5u, 0xfeu, 0x72u, 0x09u, 0xddu,
    0x68u, 0xebu, 0x04u, 0x75u, 0xc8u, 0xd7u, 0x28u, 0x13u, 0x53u, 0xbcu, 0x48u, 0x45u,
    0xffu, 0x2fu, 0x17u, 0xa7u, 0x7du, 0x07u, 0x89u, 0xdfu, 0x6eu, 0xd1u, 0x19u, 0xe8u,
    0x33u, 0xa3u, 0x58u, 0xc3u, 0x4du, 0xcdu, 0x45u, 0x90u, 0xceu, 0x35u, 0xecu, 0x56u,
    0x23u, 0x97u, 0x3du, 0x06u, 0xddu, 0x1bu, 0x1cu, 0xb1u, 0x42u, 0xccu, 0x4eu, 0xebu,
    0x55u, 0x26u, 0xf4u, 0x2cu, 0x2cu, 0xbdu, 0x0bu, 0xa5u, 0x7cu, 0x60u, 0xe8u, 0xd0u,
    0x9au, 0x7eu, 0x3cu, 0x8cu, 0xf9u, 0x4eu, 0xebu, 0xa9u, 0x76u, 0xa1u, 0x98u, 0xddu,
    0xd7u, 0x0eu, 0xddu, 0x5eu, 0xd3u, 0xe9u, 0xf3u, 0x3fu, 0xe8u, 0x51u, 0x68u, 0x5eu,
    0x34u, 0xccu, 0x5au, 0xf0u, 0x55u, 0x30u, 0x09u, 0xccu, 0x36u, 0x4bu, 0xf7u, 0x2bu,
    0xeau, 0x91u, 0x8du, 0x9eu, 0x43u, 0xb7u, 0x21u, 0xfau, 0x8du, 0x02u, 0xd9u, 0x62u,
    0x9eu, 0xa4u, 0x18u, 0x28u, 0xd0u, 0x5fu, 0xcbu, 0x7cu, 0x2du, 0x50u, 0x33u, 0xc1u,
    0xc7u, 0x63u, 0x7du, 0x45u, 0xe0u, 0x02u, 0x7eu, 0x89u, 0x8du, 0x3bu, 0x1du, 0x83u,
    0x45u, 0x47u, 0xd8u
};
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

#ifdef __cplusplus
}
#endif

#if defined(__clang__)
#pragma clang diagnostic pop
#endif

#endif /* GIULIA_IRIS_VPU_HEVC_H */
