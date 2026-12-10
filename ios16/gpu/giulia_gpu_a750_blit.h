/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Pure freestanding C11/C++14 Milestone G5C Adreno 750v2 (SM8650, FD750,
 * chip_id=0x43051401) Hardware 2D Blit Engine (GRAS_A2D / RB_A2D / TPL1_A2D /
 * SP_A2D / CCU / CP_BLIT) IB1 packet builder & pixel verification helpers.
 *
 * Cross-verified bit-for-bit against upstream Mesa Freedreno/Turnip:
 *   - src/freedreno/registers/adreno/a6xx.xml (A7XX register offsets & fields)
 *   - src/freedreno/registers/adreno/a6xx_enums.xml (FMT6_8_8_8_8_UNORM=0x30)
 *   - src/freedreno/registers/adreno/adreno_pm4.xml (CP_BLIT=0x2c, EVENT_WRITE7)
 *   - src/freedreno/common/freedreno_devices.py (FD750 0x43051401 magic regs)
 *   - src/freedreno/common/fd6_gmem_cache.h (FD750 6-CCU 3MiB sysmem offsets)
 *   - src/freedreno/common/freedreno_gpu_event.h (A7XX CCU_CLEAN_COLOR=0x21)
 *   - src/freedreno/vulkan/tu_clear_blit.cc & tu_cmd_buffer.cc
 *   - src/gallium/drivers/freedreno/a6xx/fd6_blitter.cc
 *
 * Every register emitted via PKT4 is verified OUTSIDE all 48 gen7_9_0
 * CP_PROTECT_REG protected ranges. Zero kernel/libc headers, zero floating
 * point (FP_ARITH == 0), zero heap allocation, clean under Clang 18
 * -Weverything -Werror -Wshorten-64-to-32 and AArch64 -mgeneral-regs-only.
 */
#ifndef GIULIA_GPU_A750_BLIT_H
#define GIULIA_GPU_A750_BLIT_H

#include <stdint.h>
#include <stddef.h>
#include "giulia_gpu_uabi.h"
#include "giulia_gpu_submit.h"

/* Dedicated 2 MiB self-test VA slice at the top of the 59 MiB live CB0 pool
 * (L2[29], 0x43a00000..0x43bfffff), disjoint from UserClients at 0x40100000. */
#define GG_A750_BLIT_VA_START          UINT64_C(0x43a00000)
#define GG_A750_BLIT_VA_SIZE           UINT64_C(0x00200000)

/* Default 64x64 RGBA8888 (16 KiB) surface geometry & proof constants */
#define GG_A750_BLIT_WIDTH             64u
#define GG_A750_BLIT_HEIGHT            64u
#define GG_A750_BLIT_PITCH_BYTES       256u  /* 64 * 4, 64-byte aligned */
#define GG_A750_BLIT_PIXELS            4096u /* 64 * 64 */
#define GG_A750_BLIT_SURFACE_BYTES     16384u
#define GG_A750_BLIT_FILL_COLOR        0xff336699u
#define GG_A750_BLIT_SENTINEL          0xdead0001u
#define GG_A750_UABI_SMOKE_SENTINEL0   0xdead0001u
#define GG_A750_UABI_SMOKE_SENTINEL1   0xdead0002u
#define GG_A750_UABI_SMOKE_MAGIC0      0xcafebabeu
#define GG_A750_UABI_SMOKE_MAGIC1      0x1337c0deu

/* Adreno 7xx PM4 Type-4 & Type-7 opcodes and markers (adreno_pm4.xml) */
#define GG_A750_PM4_PKT4_TAG           0x40000000u
#define GG_A750_PM4_PKT4_MAX_COUNT     0x0000007eu /* < 0x7f */
#define GG_A750_PM4_CP_THREAD_CONTROL  0x17u
#define GG_A750_PM4_CP_BLIT            0x2cu
#define GG_A750_PM4_CP_SET_MODE        0x63u
#define GG_A750_PM4_CP_SET_MARKER      0x65u

#define GG_A750_PM4_THREAD_BR          0x00000001u
#define GG_A750_PM4_BLIT_OP_SCALE      0x00000003u
#define GG_A750_PM4_RM6_BLIT2DSCALE    0x0000000cu

/* A7XX CP_EVENT_WRITE7 (opcode 0x46) vgt_event_type IDs (needs_seqno=false) */
#define GG_A750_EV_CCU_INVALIDATE_DEPTH 0x18u
#define GG_A750_EV_CCU_INVALIDATE_COLOR 0x19u
#define GG_A750_EV_CCU_CLEAN_DEPTH      0x20u
#define GG_A750_EV_CCU_CLEAN_COLOR      0x21u
#define GG_A750_EV_CACHE_CLEAN          0x31u
#define GG_A750_EV_CACHE_INVALIDATE7    0x33u

/* Exact Adreno 750v2 (A7XX / FD750) register word offsets (a6xx.xml) */
#define GG_A750_R_GRAS_ROTATION_CNTL        0x80a7u
#define GG_A750_R_GRAS_A2D_BLT_CNTL         0x8400u
#define GG_A750_R_GRAS_A2D_SRC_XMIN         0x8401u
#define GG_A750_R_GRAS_A2D_SRC_XMAX         0x8402u
#define GG_A750_R_GRAS_A2D_SRC_YMIN         0x8403u
#define GG_A750_R_GRAS_A2D_SRC_YMAX         0x8404u
#define GG_A750_R_GRAS_A2D_DEST_TL          0x8405u
#define GG_A750_R_GRAS_A2D_DEST_BR          0x8406u
#define GG_A750_R_GRAS_DBG_ECO_CNTL         0x8600u

#define GG_A750_R_RB_WINDOW_OFFSET          0x8890u
#define GG_A750_R_RB_LRZ_CNTL2              0x8899u
#define GG_A750_R_RB_CCU_CACHE_CNTL         0x88e5u /* A7XX CCU cache offsets/sizes */
#define GG_A750_R_RB_A2D_BLT_CNTL           0x8c00u
#define GG_A750_R_RB_A2D_PIXEL_CNTL         0x8c01u
#define GG_A750_R_RB_A2D_DEST_BUFFER_INFO   0x8c17u
#define GG_A750_R_RB_A2D_DEST_BUFFER_BASE   0x8c18u /* 64-bit lo/hi */
#define GG_A750_R_RB_A2D_DEST_BUFFER_PITCH  0x8c1au /* shr=6 */
#define GG_A750_R_RB_A2D_DEST_FLAG_BASE     0x8c20u /* 64-bit lo/hi + pitch at 0x8c22 */
#define GG_A750_R_RB_A2D_CLEAR_COLOR_DW0    0x8c2cu /* 4 dwords DW0..DW3 */
#define GG_A750_R_RB_A2D_DEST_ARRAY_PITCH   0x8c34u /* A7XX+ */
#define GG_A750_R_RB_RBP_CNTL               0x8e01u
#define GG_A750_R_RB_DBG_ECO_CNTL           0x8e04u
#define GG_A750_R_RB_CCU_DBG_ECO_CNTL       0x8e06u /* A7XX+ */
#define GG_A750_R_RB_CCU_CNTL               0x8e07u /* A7XX static CCU modes */

#define GG_A750_R_VPC_UNKNOWN_CNTL          0x930au /* A7XX */

#define GG_A750_R_SP_A2D_OUTPUT_INFO        0xa9bfu /* A7XX (moved from A6XX 0xacc0) */
#define GG_A750_R_SP_UPDATE_CNTL            0xab1fu /* A7XX (moved from A6XX 0xbb08) */
#define GG_A750_R_SP_WINDOW_OFFSET          0xab21u /* A7XX */

#define GG_A750_R_TPL1_A2D_SRC_TEX_INFO     0xb2c0u /* A7XX (moved from A6XX 0xb4c0) */
#define GG_A750_R_TPL1_A2D_SRC_TEX_SIZE     0xb2c1u /* A7XX */
#define GG_A750_R_TPL1_A2D_SRC_TEX_BASE     0xb2c2u /* A7XX 64-bit lo/hi */
#define GG_A750_R_TPL1_A2D_SRC_TEX_PITCH    0xb2c4u /* A7XX [23:3] = pitch_bytes << 3 */
#define GG_A750_R_TPL1_A2D_SRC_FLAG_BASE    0xb2cau /* A7XX 64-bit lo/hi + pitch at 0xb2cc */
#define GG_A750_R_TPL1_A2D_WINDOW_OFFSET    0xb2d1u /* A7XX */
#define GG_A750_R_TPL1_A2D_BLT_CNTL         0xb2d2u /* A7XX */
#define GG_A750_R_TPL1_DBG_ECO_CNTL         0xb600u

/* Exact FD750 (0x43051401, 6 CCUs, 3 MiB GMEM) register values */
#define GG_A750_VAL_SP_UPDATE_CNTL          0x01fffeffu
#define GG_A750_VAL_RB_CCU_CNTL             0x00000068u /* resolve_mode=2, unresolve=full */
/* FD750 sysmem CCU: depth_off=0, depth_sz=FULL(0), color_off=0x180000 (6*256K), color_sz=FULL(0)
 * RB_CCU_CACHE_CNTL[31:23] = (0x180000 >> 12) << 23 = 0x180 << 23 = 0xc0000000u */
#define GG_A750_VAL_RB_CCU_CACHE_SYSMEM     0xc0000000u
#define GG_A750_VAL_RB_CCU_DBG_ECO_CNTL     0x02082000u
#define GG_A750_VAL_RB_DBG_ECO_CNTL         0x00000001u
#define GG_A750_VAL_GRAS_DBG_ECO_CNTL       0x00004800u
#define GG_A750_VAL_TPL1_DBG_ECO_CNTL       0x11100000u

/* FMT6_8_8_8_8_UNORM (0x30), TILE6_LINEAR (0), WZYX (0 = R8G8B8A8_UNORM), R2D_UNORM8 (0) */
#define GG_A750_FMT_8_8_8_8_UNORM           0x30u
#define GG_A750_A2D_BLT_CNTL_FILL_RGBA8     0x00f03080u /* SOLID_COLOR=1, FMT=0x30, MASK=0xf, IFMT=0 */
#define GG_A750_A2D_BLT_CNTL_COPY_RGBA8     0x00f03000u /* SOLID_COLOR=0, FMT=0x30, MASK=0xf, IFMT=0 */
#define GG_A750_TPL1_A2D_BLT_CNTL_TEX2D     0x20000000u /* raw_copy=0, type=A6XX_TEX_2D (1 << 29) */
#define GG_A750_SP_A2D_OUTPUT_RGBA8         0x0000f180u /* half=0, float=0, fmt=0x30<<3, mask=0xf<<12 */
#define GG_A750_RB_A2D_DST_INFO_RGBA8       0x00000030u /* fmt=0x30, linear=0, WZYX=0 */
#define GG_A750_TPL1_A2D_SRC_INFO_RGBA8     0x00500030u /* fmt=0x30, linear=0, WZYX=0, unk20|unk22 */

/* ---- PM4 Type-4 (PKT4) odd-parity header builder & validator ---- */
static inline uint32_t gg_a750_pm4_pkt4(uint32_t reg, uint32_t count)
{
    uint32_t r = reg & 0x3ffffu;
    uint32_t c = count & 0x7fu;
    return GG_A750_PM4_PKT4_TAG |
           c |
           (ggu_pm4_parity(c) << 7) |
           (r << 8) |
           (ggu_pm4_parity(r) << 27);
}

static inline int gg_a750_pm4_pkt4_valid(uint32_t hdr)
{
    uint32_t c = hdr & 0x7fu;
    uint32_t r = (hdr >> 8) & 0x3ffffu;
    if ((hdr & 0xf0000000u) != GG_A750_PM4_PKT4_TAG || c == 0u || r == 0u)
        return 0;
    if (((hdr >> 7) & 1u) != ggu_pm4_parity(c))
        return 0;
    if (((hdr >> 27) & 1u) != ggu_pm4_parity(r))
        return 0;
    return 1;
}

static inline int gg_a750_blit_emit_reg(uint32_t *out, uint32_t cap, uint32_t *pos,
                                        uint32_t reg, uint32_t val)
{
    if (reg == 0u || reg > 0x3ffffu)
        return GGU_ERR_INVAL;
    if (ggu_pm4_reserve(out, cap, pos, 2u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = gg_a750_pm4_pkt4(reg, 1u);
    out[(*pos)++] = val;
    return GGU_OK;
}

static inline int gg_a750_blit_emit_regs(uint32_t *out, uint32_t cap, uint32_t *pos,
                                         uint32_t reg, const uint32_t *vals, uint32_t count)
{
    uint32_t i;
    if (!vals || count == 0u || count > GG_A750_PM4_PKT4_MAX_COUNT || reg == 0u || reg > 0x3ffffu)
        return GGU_ERR_INVAL;
    if (ggu_pm4_reserve(out, cap, pos, 1u + count) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = gg_a750_pm4_pkt4(reg, count);
    for (i = 0u; i < count; ++i)
        out[(*pos)++] = vals[i];
    return GGU_OK;
}

static inline int gg_a750_blit_emit_event7(uint32_t *out, uint32_t cap, uint32_t *pos,
                                           uint32_t event_id)
{
    if (ggu_pm4_reserve(out, cap, pos, 2u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GGU_PM4_CP_EVENT_WRITE, 1u);
    out[(*pos)++] = event_id & 0xffu;
    return GGU_OK;
}

static inline int gg_a750_blit_emit_marker(uint32_t *out, uint32_t cap, uint32_t *pos,
                                           uint32_t marker)
{
    if (ggu_pm4_reserve(out, cap, pos, 2u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GG_A750_PM4_CP_SET_MARKER, 1u);
    out[(*pos)++] = marker;
    return GGU_OK;
}

static inline int gg_a750_blit_emit_cp_blit(uint32_t *out, uint32_t cap, uint32_t *pos,
                                            uint32_t blit_op)
{
    if (ggu_pm4_reserve(out, cap, pos, 2u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GG_A750_PM4_CP_BLIT, 1u);
    out[(*pos)++] = blit_op & 0xfu;
    return GGU_OK;
}

static inline int gg_a750_blit_emit_flush_ccu_uche(uint32_t *out, uint32_t cap, uint32_t *pos)
{
    int rc;
    if ((rc = ggu_pm4_emit_wait_for_idle(out, cap, pos)) != GGU_OK ||
        (rc = gg_a750_blit_emit_event7(out, cap, pos, GG_A750_EV_CCU_CLEAN_COLOR)) != GGU_OK ||
        (rc = gg_a750_blit_emit_event7(out, cap, pos, GG_A750_EV_CCU_INVALIDATE_COLOR)) != GGU_OK ||
        (rc = gg_a750_blit_emit_event7(out, cap, pos, GG_A750_EV_CACHE_CLEAN)) != GGU_OK ||
        (rc = gg_a750_blit_emit_event7(out, cap, pos, GG_A750_EV_CACHE_INVALIDATE7)) != GGU_OK ||
        (rc = ggu_pm4_emit_wait_for_idle(out, cap, pos)) != GGU_OK ||
        (rc = ggu_pm4_emit_wait_mem_writes(out, cap, pos)) != GGU_OK)
        return rc;
    return GGU_OK;
}

/* Cold-start Adreno 750v2 (FD750) 2D + CCU static state preamble (matching
 * Mesa Turnip tu_init_hw + tu6_init_static_regs + emit_rb_ccu_cntl). */
static inline int gg_a750_blit_build_init_preamble(uint32_t *out, uint32_t cap, uint32_t *pos)
{
    static const uint32_t zeros3[3] = { 0u, 0u, 0u };
    int rc;

    if (!out || !pos)
        return GGU_ERR_INVAL;

    if (ggu_pm4_reserve(out, cap, pos, 4u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GG_A750_PM4_CP_THREAD_CONTROL, 1u);
    out[(*pos)++] = GG_A750_PM4_THREAD_BR;
    out[(*pos)++] = ggu_pm4_pkt7(GG_A750_PM4_CP_SET_MODE, 1u);
    out[(*pos)++] = 0u; /* 64-bit addressing mode */

    if ((rc = gg_a750_blit_emit_event7(out, cap, pos, GG_A750_EV_CCU_INVALIDATE_COLOR)) != GGU_OK ||
        (rc = gg_a750_blit_emit_event7(out, cap, pos, GG_A750_EV_CCU_INVALIDATE_DEPTH)) != GGU_OK ||
        (rc = gg_a750_blit_emit_event7(out, cap, pos, GG_A750_EV_CACHE_INVALIDATE7)) != GGU_OK ||
        (rc = ggu_pm4_emit_wait_for_idle(out, cap, pos)) != GGU_OK)
        return rc;

    if ((rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_UPDATE_CNTL,
                                    GG_A750_VAL_SP_UPDATE_CNTL)) != GGU_OK ||
        (rc = ggu_pm4_emit_wait_for_idle(out, cap, pos)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_CCU_CNTL,
                                    GG_A750_VAL_RB_CCU_CNTL)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_CCU_DBG_ECO_CNTL,
                                    GG_A750_VAL_RB_CCU_DBG_ECO_CNTL)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_DBG_ECO_CNTL,
                                    GG_A750_VAL_RB_DBG_ECO_CNTL)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_RBP_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_DBG_ECO_CNTL,
                                    GG_A750_VAL_GRAS_DBG_ECO_CNTL)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_ROTATION_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_TPL1_DBG_ECO_CNTL,
                                    GG_A750_VAL_TPL1_DBG_ECO_CNTL)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_LRZ_CNTL2, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_UNKNOWN_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_WINDOW_OFFSET, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_WINDOW_OFFSET, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_TPL1_A2D_WINDOW_OFFSET, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_A2D_DEST_ARRAY_PITCH, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_RB_A2D_DEST_FLAG_BASE, zeros3, 3u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_TPL1_A2D_SRC_FLAG_BASE, zeros3, 3u)) != GGU_OK ||
        (rc = ggu_pm4_emit_wait_for_idle(out, cap, pos)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_CCU_CACHE_CNTL,
                                    GG_A750_VAL_RB_CCU_CACHE_SYSMEM)) != GGU_OK)
        return rc;

    return GGU_OK;
}

static inline int gg_a750_blit_dims_valid(uint32_t width, uint32_t height, uint32_t pitch_bytes)
{
    if (width == 0u || height == 0u || width > 16384u || height > 16384u)
        return 0;
    if ((pitch_bytes & 63u) != 0u || pitch_bytes < width * 4u || pitch_bytes > 0x000fffffu)
        return 0;
    return 1;
}

/* Build Adreno 750v2 Hardware 2D Solid Fill IB1 (RGBA8888 linear, `rgba_pixel`
 * stored in little-endian memory as bytes [7:0], [15:8], [23:16], [31:24]). */
static inline int gg_a750_blit_build_solid_fill(uint32_t *out, uint32_t cap, uint32_t *pos,
                                                uint64_t dst_iova,
                                                uint32_t width, uint32_t height,
                                                uint32_t pitch_bytes, uint32_t rgba_pixel,
                                                int emit_init)
{
    uint32_t rb_blt[2];
    uint32_t dst_regs[4];
    uint32_t clear_dw[4];
    uint32_t src_zeros[5] = { 0u, 0u, 0u, 0u, 0u };
    uint32_t coords[6];
    int rc;

    if (!out || !pos || (dst_iova & 63u) != 0u || !gg_a750_blit_dims_valid(width, height, pitch_bytes))
        return GGU_ERR_INVAL;

    if (emit_init) {
        rc = gg_a750_blit_build_init_preamble(out, cap, pos);
        if (rc != GGU_OK)
            return rc;
    }

    rb_blt[0] = GG_A750_A2D_BLT_CNTL_FILL_RGBA8;
    rb_blt[1] = 0u; /* RB_A2D_PIXEL_CNTL: PIXEL_OP_DISABLED */

    clear_dw[0] = rgba_pixel & 0xffu;
    clear_dw[1] = (rgba_pixel >> 8) & 0xffu;
    clear_dw[2] = (rgba_pixel >> 16) & 0xffu;
    clear_dw[3] = (rgba_pixel >> 24) & 0xffu;

    dst_regs[0] = GG_A750_RB_A2D_DST_INFO_RGBA8;
    dst_regs[1] = GGU_CAST(uint32_t, dst_iova & 0xffffffffu);
    dst_regs[2] = GGU_CAST(uint32_t, (dst_iova >> 32) & 0xffffffffu);
    dst_regs[3] = pitch_bytes >> 6;

    coords[0] = 0u;
    coords[1] = 0u;
    coords[2] = 0u;
    coords[3] = 0u;
    coords[4] = 0u; /* DEST_TL (0, 0) */
    coords[5] = ((width - 1u) & 0x3fffu) | (((height - 1u) & 0x3fffu) << 16);

    if ((rc = gg_a750_blit_emit_marker(out, cap, pos, GG_A750_PM4_RM6_BLIT2DSCALE)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_RB_A2D_BLT_CNTL, rb_blt, 2u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_A2D_BLT_CNTL,
                                    GG_A750_A2D_BLT_CNTL_FILL_RGBA8)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_TPL1_A2D_BLT_CNTL,
                                    GG_A750_TPL1_A2D_BLT_CNTL_TEX2D)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_A2D_OUTPUT_INFO,
                                    GG_A750_SP_A2D_OUTPUT_RGBA8)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_TPL1_A2D_SRC_TEX_INFO, src_zeros, 5u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_RB_A2D_CLEAR_COLOR_DW0, clear_dw, 4u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_RB_A2D_DEST_BUFFER_INFO, dst_regs, 4u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_GRAS_A2D_SRC_XMIN, coords, 6u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_cp_blit(out, cap, pos, GG_A750_PM4_BLIT_OP_SCALE)) != GGU_OK ||
        (rc = gg_a750_blit_emit_flush_ccu_uche(out, cap, pos)) != GGU_OK)
        return rc;

    return GGU_OK;
}

/* Build Adreno 750v2 Hardware 2D Surface Copy IB1 (TPL1 -> SP -> RB -> CCU -> DRAM). */
static inline int gg_a750_blit_build_copy(uint32_t *out, uint32_t cap, uint32_t *pos,
                                          uint64_t src_iova, uint64_t dst_iova,
                                          uint32_t width, uint32_t height,
                                          uint32_t pitch_bytes, int emit_init)
{
    uint32_t rb_blt[2];
    uint32_t src_regs[5];
    uint32_t dst_regs[4];
    uint32_t coords[6];
    int rc;

    if (!out || !pos || (src_iova & 63u) != 0u || (dst_iova & 63u) != 0u ||
        !gg_a750_blit_dims_valid(width, height, pitch_bytes))
        return GGU_ERR_INVAL;

    if (emit_init) {
        rc = gg_a750_blit_build_init_preamble(out, cap, pos);
        if (rc != GGU_OK)
            return rc;
    }

    rb_blt[0] = GG_A750_A2D_BLT_CNTL_COPY_RGBA8;
    rb_blt[1] = 0u; /* RB_A2D_PIXEL_CNTL: PIXEL_OP_DISABLED */

    src_regs[0] = GG_A750_TPL1_A2D_SRC_INFO_RGBA8;
    src_regs[1] = (width & 0x7fffu) | ((height & 0x7fffu) << 15);
    src_regs[2] = GGU_CAST(uint32_t, src_iova & 0xffffffffu);
    src_regs[3] = GGU_CAST(uint32_t, (src_iova >> 32) & 0xffffffffu);
    src_regs[4] = (pitch_bytes << 3) & 0x00fffff8u; /* A7XX TPL1_A2D_SRC_TEXTURE_PITCH[23:3] */

    dst_regs[0] = GG_A750_RB_A2D_DST_INFO_RGBA8;
    dst_regs[1] = GGU_CAST(uint32_t, dst_iova & 0xffffffffu);
    dst_regs[2] = GGU_CAST(uint32_t, (dst_iova >> 32) & 0xffffffffu);
    dst_regs[3] = pitch_bytes >> 6;

    /* GRAS_A2D_SRC_{X,Y}{MIN,MAX} (0x8401..0x8404) use [24:8] fixed-point
     * coordinates (a6xx.xml:2203-2206: low="8" high="24", integer << 8). */
    coords[0] = 0u;
    coords[1] = ((width - 1u) & 0x1ffffu) << 8;
    coords[2] = 0u;
    coords[3] = ((height - 1u) & 0x1ffffu) << 8;
    coords[4] = 0u; /* DEST_TL (0, 0) */
    coords[5] = ((width - 1u) & 0x3fffu) | (((height - 1u) & 0x3fffu) << 16);

    if ((rc = gg_a750_blit_emit_marker(out, cap, pos, GG_A750_PM4_RM6_BLIT2DSCALE)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_RB_A2D_BLT_CNTL, rb_blt, 2u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_A2D_BLT_CNTL,
                                    GG_A750_A2D_BLT_CNTL_COPY_RGBA8)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_TPL1_A2D_BLT_CNTL,
                                    GG_A750_TPL1_A2D_BLT_CNTL_TEX2D)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_A2D_OUTPUT_INFO,
                                    GG_A750_SP_A2D_OUTPUT_RGBA8)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_TPL1_A2D_SRC_TEX_INFO, src_regs, 5u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_RB_A2D_DEST_BUFFER_INFO, dst_regs, 4u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_GRAS_A2D_SRC_XMIN, coords, 6u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_cp_blit(out, cap, pos, GG_A750_PM4_BLIT_OP_SCALE)) != GGU_OK ||
        (rc = gg_a750_blit_emit_flush_ccu_uche(out, cap, pos)) != GGU_OK)
        return rc;

    return GGU_OK;
}

/* Build the 9-dword UABI smoke IB1 (identical to giulia_gpu_smoke.c). */
static inline int gg_a750_blit_build_uabi_smoke(uint32_t *out, uint32_t cap, uint32_t *pos,
                                                uint64_t res_iova,
                                                uint32_t magic0, uint32_t magic1)
{
    int rc;
    if (!out || !pos || (res_iova & 3u) != 0u)
        return GGU_ERR_INVAL;
    if ((rc = ggu_pm4_emit_mem_write32(out, cap, pos, res_iova + 0u, magic0)) != GGU_OK ||
        (rc = ggu_pm4_emit_mem_write32(out, cap, pos, res_iova + 4u, magic1)) != GGU_OK ||
        (rc = ggu_pm4_emit_wait_mem_writes(out, cap, pos)) != GGU_OK)
        return rc;
    return GGU_OK;
}

/* Deterministic non-trivial 64x64 RGBA8888 test pattern (pure integer). */
static inline uint32_t gg_a750_blit_pattern_pixel(uint32_t x, uint32_t y)
{
    uint32_t r = ((x * 4u) + 0x05u) & 0xffu;
    uint32_t g = ((y * 4u) + 0x11u) & 0xffu;
    uint32_t b = (((x ^ y) * 3u) + 0x29u) & 0xffu;
    return 0xff000000u | (b << 16) | (g << 8) | r;
}

/* Standard IEEE 802.3 CRC32 over 32-bit little-endian pixel words (zero LUT). */
static inline uint32_t gg_a750_blit_crc32_vol(const volatile uint32_t *words, uint32_t count)
{
    uint32_t crc = 0xffffffffu;
    uint32_t i, b, k;
    for (i = 0u; i < count; ++i) {
        uint32_t w = words[i];
        for (b = 0u; b < 4u; ++b) {
            crc ^= (w >> (b * 8u)) & 0xffu;
            for (k = 0u; k < 8u; ++k)
                crc = (crc & 1u) ? ((crc >> 1) ^ 0xedb88320u) : (crc >> 1);
        }
    }
    return crc ^ 0xffffffffu;
}

static inline int gg_a750_blit_verify_fill(const volatile uint32_t *dst, uint32_t count,
                                           uint32_t expected_pixel,
                                           uint32_t *mismatch_out,
                                           uint32_t *first_bad_idx,
                                           uint32_t *first_bad_val,
                                           uint32_t *crc_out)
{
    uint32_t i, mis = 0u, bad_idx = 0u, bad_val = 0u;
    if (!dst || count == 0u)
        return 0;
    for (i = 0u; i < count; ++i) {
        uint32_t v = dst[i];
        if (v != expected_pixel) {
            if (mis == 0u) {
                bad_idx = i;
                bad_val = v;
            }
            mis++;
        }
    }
    if (mismatch_out) *mismatch_out = mis;
    if (first_bad_idx) *first_bad_idx = bad_idx;
    if (first_bad_val) *first_bad_val = bad_val;
    if (crc_out) *crc_out = gg_a750_blit_crc32_vol(dst, count);
    return mis == 0u ? 1 : 0;
}

static inline int gg_a750_blit_verify_copy(const uint32_t *src, const volatile uint32_t *dst,
                                           uint32_t count,
                                           uint32_t *mismatch_out,
                                           uint32_t *first_bad_idx,
                                           uint32_t *first_bad_val,
                                           uint32_t *src_crc_out,
                                           uint32_t *dst_crc_out)
{
    uint32_t i, mis = 0u, bad_idx = 0u, bad_val = 0u;
    if (!src || !dst || count == 0u)
        return 0;
    for (i = 0u; i < count; ++i) {
        uint32_t sv = src[i];
        uint32_t dv = dst[i];
        if (dv != sv) {
            if (mis == 0u) {
                bad_idx = i;
                bad_val = dv;
            }
            mis++;
        }
    }
    if (mismatch_out) *mismatch_out = mis;
    if (first_bad_idx) *first_bad_idx = bad_idx;
    if (first_bad_val) *first_bad_val = bad_val;
    if (src_crc_out) *src_crc_out = gg_a750_blit_crc32_vol(src, count);
    if (dst_crc_out) *dst_crc_out = gg_a750_blit_crc32_vol(dst, count);
    return mis == 0u ? 1 : 0;
}

#endif
