/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Pure freestanding C11/C++14 Milestone G8 Adreno 750v2 (SM8650, FD750,
 * chip_id=0x43051401, A7XX gen3) Hardware Textured Quad + Alpha Blending
 * (TPL1 TEX_MEMOBJ/TEX_SAMP + CP_LOAD_STATE6_FRAG + ir3 bary.f/sam +
 * Porter-Duff SRC_ALPHA / ONE_MINUS_SRC_ALPHA RB_MRT0_BLEND_CONTROL)
 * IB1 Builder, Descriptors & Pure-Integer Verification Helpers.
 *
 * Cross-verified bit-for-bit against upstream Mesa Freedreno/Turnip HEAD:
 *   - src/freedreno/registers/adreno/a6xx_descriptors.xml
 *     (A6XX_TEX_SAMP[0..3], A6XX_TEX_MEMOBJ[0..15])
 *   - src/freedreno/registers/adreno/a6xx_enums.xml
 *     (FMT6_8_8_8_8_UNORM=0x30, TILE6_LINEAR=0, A6XX_TEX_2D=1,
 *      A6XX_TEX_NEAREST=0, A6XX_TEX_LINEAR=1, A6XX_TEX_CLAMP_TO_EDGE=1,
 *      A6XX_TEX_X/Y/Z/W=0..3)
 *   - src/freedreno/registers/adreno/adreno_common.xml
 *     (FACTOR_ONE=1, FACTOR_SRC_ALPHA=6, FACTOR_ONE_MINUS_SRC_ALPHA=7,
 *      BLEND_DST_PLUS_SRC=0, WZYX=0, MSAA_ONE=0)
 *   - src/freedreno/registers/adreno/adreno_pm4.xml
 *     (CP_LOAD_STATE6_FRAG=0x34, ST6_SHADER=0 [TEX_SAMP], ST6_CONSTANTS=1
 *      [TEX_MEMOBJ], SS6_DIRECT=0, SS6_INDIRECT=2, SB6_FS_TEX=4)
 *   - src/freedreno/registers/adreno/a6xx.xml
 *     (RB_MRT0_CONTROL=0x8820, RB_MRT0_BLEND_CONTROL=0x8821,
 *      RB_BLEND_CNTL=0x8865, SP_BLEND_CNTL=0xa989, SP_PS_TSIZE=0xa9a7,
 *      SP_PS_SAMPLER_BASE=0xa9e0, SP_PS_TEXMEMOBJ_BASE=0xa9e4,
 *      TPL1_GFX_BORDER_COLOR_BASE=0xb302, TPL1_MODE_CNTL=0xb309,
 *      TPL1_BICUBIC_TABLE_0..4=0xb608..0xb60c)
 *   - src/freedreno/fdl/fd6_view.cc (fdl6_view_init TEX_MEMOBJ packing)
 *   - src/freedreno/vulkan/tu_clear_blit.cc:1520-1555 (r3d_src_common)
 *   - src/freedreno/vulkan/tu_pipeline.cc:3421-3485 (blend emit)
 *   - src/freedreno/isa/ir3-cat5.xml, ir3-common.xml, ir3-encode.c,
 *     src/freedreno/ir3/ir3_delay.c (sam (f32)(xyzw) encoding & non_alu=6)
 *
 * Note on A6XX/A7XX CP_LOAD_STATE6_FRAG state types (adreno_pm4.xml:848-853
 * & tu_clear_blit.cc:1535-1555): there are no separate ST6_TEX_CONST /
 * ST6_TEX_SAMP enum values on A6XX/A7XX. On SB6_FS_TEX (0x4):
 *   - ST6_SHADER (0)    loads TPL1 TEX_SAMP  descriptors (4 dwords / unit)
 *   - ST6_CONSTANTS (1) loads TPL1 TEX_CONST descriptors (16 dwords / unit)
 *
 * Every register emitted via PKT4 is verified OUTSIDE all 48 gen7_9_0
 * CP_PROTECT_REG protected ranges (matching giulia_gpu_a750_ring.h:1032-1057).
 * Standalone pure freestanding C11/C++14: zero kernel/libc headers, zero
 * floating point (FP_ARITH == 0 on CPU), zero heap allocation, zero DC ZVA,
 * clean under Clang 18 -Weverything -Werror -Wshorten-64-to-32 and
 * AArch64 -mgeneral-regs-only.
 */
#ifndef GIULIA_GPU_A750_TEX_H
#define GIULIA_GPU_A750_TEX_H

#include <stdint.h>
#include <stddef.h>
#include "giulia_gpu_a750_draw3d.h"

/* 64x64 RGBA8_UNORM render target + centered 32x32 RGBA8_UNORM textured quad
 * (screen [16, 48) x [16, 48), 2 triangles = 6 vertices, UV (0,0)..(1,1)).
 * Pixel centers (16.5..47.5, 16.5..47.5) map 1:1 to texel centers (0.5..31.5). */
#define GG_A750_TEX_BO_BYTES               16384u /* 16 KiB (GGU_PAGE_SIZE) */
#define GG_A750_TEX_RT_WIDTH               64u
#define GG_A750_TEX_RT_HEIGHT              64u
#define GG_A750_TEX_RT_PITCH_BYTES         256u   /* 64 * 4, 64-byte aligned */
#define GG_A750_TEX_RT_PIXELS              4096u

#define GG_A750_TEX_SRC_WIDTH              32u
#define GG_A750_TEX_SRC_HEIGHT             32u
#define GG_A750_TEX_SRC_PITCH_BYTES        128u   /* 32 * 4, 64-byte aligned */
#define GG_A750_TEX_SRC_BYTES              4096u  /* 32 * 32 * 4 */
#define GG_A750_TEX_QUAD_X0                16u
#define GG_A750_TEX_QUAD_Y0                16u
#define GG_A750_TEX_QUAD_X1                48u
#define GG_A750_TEX_QUAD_Y1                48u
#define GG_A750_TEX_EXPECTED_LIT_PX        1024u  /* 32 * 32 exact */
#define GG_A750_TEX_VERTEX_COUNT           6u     /* 2 triangles */
#define GG_A750_TEX_VERTEX_STRIDE          32u    /* vec4 pos + vec4 uv */
#define GG_A750_TEX_VB_DWORDS              (GG_A750_TEX_VERTEX_COUNT * 8u)
#define GG_A750_TEX_VB_BYTES               (GG_A750_TEX_VERTEX_COUNT * GG_A750_TEX_VERTEX_STRIDE)

/* Texture BO sub-allocations (all naturally aligned for A750 TPL1) */
#define GG_A750_TEX_OFF_SRC_OPAQUE         0x0000u /* 4 KiB, ALPHA=255 */
#define GG_A750_TEX_OFF_SRC_BLEND          0x1000u /* 4 KiB, ALPHA=128 */
#define GG_A750_TEX_OFF_DESC_CONST_OPAQUE  0x2000u /* 64 B (16 dw), 64B aligned */
#define GG_A750_TEX_OFF_DESC_SAMP_OPAQUE   0x2040u /* 16 B (4 dw), 16B aligned */
#define GG_A750_TEX_OFF_DESC_CONST_BLEND   0x2100u /* 64 B (16 dw), 64B aligned */
#define GG_A750_TEX_OFF_DESC_SAMP_BLEND    0x2140u /* 16 B (4 dw), 16B aligned */
#define GG_A750_TEX_CONST_DWORDS           16u
#define GG_A750_TEX_SAMP_DWORDS            4u

/* Shader binary slots inside 16 KiB shader_bo (256-byte aligned, >= 128 B) */
#define GG_A750_TEX_SHADER_INSTRS_PADDED   16u    /* 1 * 16 instrs = 128 B */
#define GG_A750_TEX_SHADER_INSTRLEN        1u
#define GG_A750_TEX_SHADER_DWORDS          (GG_A750_TEX_SHADER_INSTRS_PADDED * 2u)
#define GG_A750_TEX_OFF_VS                 0x0000u
#define GG_A750_TEX_OFF_FS                 0x0100u
#define GG_A750_TEX_VS_REAL_INSTRS         8u
#define GG_A750_TEX_FS_REAL_INSTRS         6u

/* Alpha, tolerances & expected deterministic CRCs */
#define GG_A750_TEX_ALPHA_OPAQUE           0xffu
#define GG_A750_TEX_ALPHA_HALF             0x80u
#define GG_A750_TEX_BLEND_TOLERANCE        2u     /* +/- 2 LSBs for HW FP32 blend */
#define GG_A750_TEX_OPAQUE_EXPECTED_CRC    0xd0d7eb36u
#define GG_A750_TEX_BLEND_EXPECTED_CRC     0xeef18b7bu

/* Precomputed IEEE-754 FP32 bit patterns (ZERO CPU FP instructions) */
#define GG_A750_F32_NEG_0_5                0xbf000000u /* -0.5f -> screen 16.0 */
#define GG_A750_F32_POS_0_5                0x3f000000u /* +0.5f -> screen 48.0 */

/* CP_LOAD_STATE6_FRAG fields (adreno_pm4.xml:832-880) */
#define GG_A750_ST6_SHADER                 0u /* ST6_SHADER: also loads TEX_SAMP */
#define GG_A750_ST6_UBO                    2u
#define GG_A750_ST6_UAV                    3u
#define GG_A750_ST6_TEX_SAMP               GG_A750_ST6_SHADER
#define GG_A750_ST6_TEX_CONST              GG_A750_ST6_CONSTANTS
#define GG_A750_SS6_INDIRECT               2u
#define GG_A750_SB6_FS_TEX                 0x4u

/* Exact Adreno 750v2 (FD750, A7XX) TPL1 / SP / RB registers for texturing & blending
 * (a6xx.xml — ALL verified strictly OUTSIDE all 48 gen7_9_0 CP_PROTECT_REG ranges). */
#define GG_A750_R_SP_PS_TSIZE              0xa9a7u
#define GG_A750_R_SP_PS_SAMPLER_BASE       0xa9e0u /* 64-bit lo/hi, align 16 */
#define GG_A750_R_SP_PS_TEXMEMOBJ_BASE     0xa9e4u /* 64-bit lo/hi, align 64 */
#define GG_A750_R_TPL1_GFX_BORDER_COLOR    0xb302u /* 64-bit lo/hi, align 128 */
#define GG_A750_R_TPL1_BICUBIC_TABLE_1     0xb609u
#define GG_A750_R_TPL1_BICUBIC_TABLE_2     0xb60au
#define GG_A750_R_TPL1_BICUBIC_TABLE_3     0xb60bu
#define GG_A750_R_TPL1_BICUBIC_TABLE_4     0xb60cu

/* Exact FD750 TPL1_BICUBIC_WEIGHTS_TABLE[1..4] (matching giulia_gpu_a750_ring.h:1551-1554) */
#define GG_A750_VAL_TPL1_BICUBIC_TABLE_1   0x3fe05ff4u
#define GG_A750_VAL_TPL1_BICUBIC_TABLE_2   0x3fa0ebeeu
#define GG_A750_VAL_TPL1_BICUBIC_TABLE_3   0x3f5193edu
#define GG_A750_VAL_TPL1_BICUBIC_TABLE_4   0x3f0243f0u

/* A6XX/A7XX TPL1 descriptor enums (a6xx_enums.xml & adreno_common.xml) */
#define GG_A750_TEX_TILE_LINEAR            0u
#define GG_A750_TEX_TYPE_2D                1u /* A6XX_TEX_2D */
#define GG_A750_TEX_FILTER_NEAREST         0u /* A6XX_TEX_NEAREST */
#define GG_A750_TEX_FILTER_LINEAR          1u /* A6XX_TEX_LINEAR */
#define GG_A750_TEX_WRAP_REPEAT            0u /* A6XX_TEX_REPEAT */
#define GG_A750_TEX_WRAP_CLAMP_TO_EDGE     1u /* A6XX_TEX_CLAMP_TO_EDGE */
#define GG_A750_TEX_SWIZ_X                 0u
#define GG_A750_TEX_SWIZ_Y                 1u
#define GG_A750_TEX_SWIZ_Z                 2u
#define GG_A750_TEX_SWIZ_W                 3u
#define GG_A750_TEX_SWIZ_RGBA_IDENTITY     ((GG_A750_TEX_SWIZ_X << 4) | \
                                            (GG_A750_TEX_SWIZ_Y << 7) | \
                                            (GG_A750_TEX_SWIZ_Z << 10) | \
                                            (GG_A750_TEX_SWIZ_W << 13)) /* 0x6880 */

/* A6XX/A7XX RB/SP Porter-Duff blend enums & values (adreno_common.xml, a6xx.xml) */
#define GG_A750_BLEND_FACTOR_ZERO          0u
#define GG_A750_BLEND_FACTOR_ONE           1u
#define GG_A750_BLEND_FACTOR_SRC_ALPHA     6u
#define GG_A750_BLEND_FACTOR_INV_SRC_ALPHA 7u
#define GG_A750_BLEND_OP_ADD               0u /* BLEND_DST_PLUS_SRC */

/* RB_MRT0_CONTROL: COLOR_BLEND_EN(1) | ALPHA_BLEND_EN(1<<1) | COMPONENT_ENABLE(0xf<<7) */
#define GG_A750_VAL_RB_MRT_CTRL_RGBA_BLEND 0x00000783u
/* RB_MRT0_BLEND_CONTROL:
 *   RGB:   SRC_ALPHA (6) + ONE_MINUS_SRC_ALPHA (7) -> 0x00000706
 *   Alpha: ONE       (1) + ONE_MINUS_SRC_ALPHA (7) -> 0x07010000
 * Matches Porter-Duff OVER (out_rgb = src_rgb*a + dst_rgb*(1-a), out_a = src_a + dst_a*(1-a)). */
#define GG_A750_VAL_RB_MRT_BLEND_OVER      ((GG_A750_BLEND_FACTOR_SRC_ALPHA) | \
                                            (GG_A750_BLEND_OP_ADD << 5) | \
                                            (GG_A750_BLEND_FACTOR_INV_SRC_ALPHA << 8) | \
                                            (GG_A750_BLEND_FACTOR_ONE << 16) | \
                                            (GG_A750_BLEND_OP_ADD << 21) | \
                                            (GG_A750_BLEND_FACTOR_INV_SRC_ALPHA << 24))
/* SP_BLEND_CNTL: ENABLE_BLEND(1<<0) | INDEPENDENT_BLEND_EN(1<<8) (tu_pipeline.cc:3421) */
#define GG_A750_VAL_SP_BLEND_CNTL_MRT0     0x00000101u
/* RB_BLEND_CNTL: BLEND_READS_DEST(1<<0) | INDEPENDENT_BLEND(1<<8) | SAMPLE_MASK(0xffff<<16) */
#define GG_A750_VAL_RB_BLEND_CNTL_MRT0     0xffff0101u

/* SP_PS_CONFIG (a6xx.xml:3701-3708, tu_pipeline.cc:364-367):
 *   ENABLED(1<<8) | NTEX(1<<9) | NSAMP(1<<17) = 0x00020300 */
#define GG_A750_VAL_SP_PS_CONFIG_1TEX_1SAMP ((1u << 8) | (1u << 9) | (1u << 17))

/* VFD_FETCH_INSTR for UV attribute at vertex offset 16 (identical layout to G7 COL) */
#define GG_A750_VAL_VFD_FETCH_UV           GG_A750_VAL_VFD_FETCH_COL

/* ---- Mesa ir3-cat5.xml / ir3-common.xml / ir3-encode.c Verified sam Encoder ----
 * Encoding of: sam (f32)(xyzw)rDst, rCoord, s#samp_idx, t#tex_idx (2D, normal binding)
 *   [63:61] = 101 (cat5 = 5)
 *   [60]    = SY
 *   [59]    = JP (0)
 *   [58:54] = 00011 (OPC=sam = 3)
 *   [53:48] = P(0), O(0), S2EN_BINDLESS(0), SV(0), A(0), 3D(0)
 *   [47]    = BASE_LO (0)
 *   [46:44] = TYPE (1 = f32)
 *   [43:40] = WRMASK (0xf = xyzw)
 *   [39:32] = DST regid
 *   [31:25] = TEX index (0..127)
 *   [24:21] = SAMP index (0..15)
 *   [20:17] = BASE_HI(00), CLP(0), b17(0)
 *   [16:9]  = SRC2 (0, NUM_SRC=1)
 *   [8:1]   = SRC1 coord regid (vec2: rN.x, rN.y)
 *   [0]     = FULL (1 for full 32-bit coord GPR) */
#define GG_A750_IR3_CAT5_OPC_SAM           0x03u
#define GG_A750_IR3_CAT5_TYPE_F32          0x01u

static inline uint64_t gg_a750_ir3_sam_f32_2d(uint32_t dst_regid, uint32_t coord_regid,
                                              uint32_t samp_idx, uint32_t tex_idx,
                                              uint32_t wrmask, uint32_t sy)
{
    return (UINT64_C(5) << 61) |
           (GGU_CAST(uint64_t, sy & 1u) << 60) |
           (GGU_CAST(uint64_t, GG_A750_IR3_CAT5_OPC_SAM) << 54) |
           (GGU_CAST(uint64_t, GG_A750_IR3_CAT5_TYPE_F32) << 44) |
           (GGU_CAST(uint64_t, wrmask & 0xfu) << 40) |
           (GGU_CAST(uint64_t, dst_regid & 0xffu) << 32) |
           (GGU_CAST(uint64_t, tex_idx & 0x7fu) << 25) |
           (GGU_CAST(uint64_t, samp_idx & 0xfu) << 21) |
           (GGU_CAST(uint64_t, coord_regid & 0xffu) << 1) |
           UINT64_C(1); /* FULL=1 */
}

/* ---- 2 Mesa-Verified A750 Textured Quad Shaders (16 instrs = 128 B, instrlen=1) ---- */
static inline int gg_a750_tex_build_vs(uint32_t *out_dw, uint32_t cap_dw)
{
    uint32_t n = 0u, i;
    if (!out_dw || cap_dw < GG_A750_TEX_SHADER_DWORDS)
        return GGU_ERR_INVAL;
    /* Copy VFD pos r0.xyzw -> r2.xyzw (VPC loc 2..5) & uv r1.xy -> r3.xy (VPC loc 0..1) */
    for (i = 0u; i < 4u; ++i)
        gg_a750_ir3_store_insn(out_dw, n++,
            gg_a750_ir3_mov_f32_gpr(gg_a750_ir3_regid(2u, i), gg_a750_ir3_regid(0u, i)));
    for (i = 0u; i < 2u; ++i)
        gg_a750_ir3_store_insn(out_dw, n++,
            gg_a750_ir3_mov_f32_gpr(gg_a750_ir3_regid(3u, i), gg_a750_ir3_regid(1u, i)));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_nop(2u, 0u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_end());
    for (i = n; i < GG_A750_TEX_SHADER_INSTRS_PADDED; ++i)
        gg_a750_ir3_store_insn(out_dw, i, 0u);
    return GGU_OK;
}

static inline int gg_a750_tex_build_fs(uint32_t *out_dw, uint32_t cap_dw)
{
    uint32_t r0x = gg_a750_ir3_regid(0u, 0u);
    uint32_t r1x = gg_a750_ir3_regid(1u, 0u);
    uint32_t r1y = gg_a750_ir3_regid(1u, 1u);
    uint32_t r2x = gg_a750_ir3_regid(2u, 0u);
    uint32_t n = 0u, i;
    if (!out_dw || cap_dw < GG_A750_TEX_SHADER_DWORDS)
        return GGU_ERR_INVAL;
    /* Interpolate UV (VPC loc 0..1) via IJ_PERSP_PIXEL (r0.xy), release LM with (ei),
     * wait 6 non_alu cycles (ir3_delay.c:105), sample t#0/s#0 into r2.xyzw, (sy) wait. */
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_bary_f(r1x, 0u, r0x, 0u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_bary_f(r1y, 1u, r0x, 1u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_nop(5u, 0u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_sam_f32_2d(r2x, r1x, 0u, 0u, 0xfu, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_nop(0u, 1u, 0u)); /* (sy)nop */
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_end());
    for (i = n; i < GG_A750_TEX_SHADER_INSTRS_PADDED; ++i)
        gg_a750_ir3_store_insn(out_dw, i, 0u);
    return GGU_OK;
}

/* ---- TPL1 Hardware Descriptor Builders (a6xx_descriptors.xml & fd6_view.cc) ---- */
static inline int gg_a750_tex_build_const_desc(uint32_t *out_dw, uint32_t cap_dw,
                                               uint64_t tex_iova,
                                               uint32_t width, uint32_t height,
                                               uint32_t pitch_bytes, uint32_t fmt)
{
    uint32_t i;
    uint32_t layer_bytes;
    if (!out_dw || cap_dw < GG_A750_TEX_CONST_DWORDS ||
        (tex_iova & 31u) != 0u || width == 0u || width > 16384u ||
        height == 0u || height > 16384u ||
        pitch_bytes == 0u || (pitch_bytes & 63u) != 0u ||
        pitch_bytes >= (1u << 22) || fmt > 0xffu)
        return GGU_ERR_INVAL;
    if (height > 0xffffffffu / pitch_bytes)
        return GGU_ERR_INVAL;
    layer_bytes = pitch_bytes * height;

    for (i = 0u; i < GG_A750_TEX_CONST_DWORDS; ++i)
        out_dw[i] = 0u;

    /* DW0: TILE6_LINEAR(0), SRGB=0, SWIZ=XYZW(0x6880), MIPLVLS=0, MSAA_ONE(0), FMT, SWAP=WZYX(0) */
    out_dw[0] = (GG_A750_TEX_TILE_LINEAR) |
                GG_A750_TEX_SWIZ_RGBA_IDENTITY |
                ((fmt & 0xffu) << 22);
    /* DW1: WIDTH[14:0] | HEIGHT[29:15] */
    out_dw[1] = (width & 0x7fffu) | ((height & 0x7fffu) << 15);
    /* DW2: PITCHALIGN=0 (64B) | PITCH_BYTES[28:7] | TYPE=A6XX_TEX_2D(1)[31:29] */
    out_dw[2] = ((pitch_bytes & 0x3fffffu) << 7) | (GG_A750_TEX_TYPE_2D << 29);
    /* DW3: ARRAY_PITCH (shr=12)[22:0] */
    out_dw[3] = ((layer_bytes + 4095u) >> 12) & 0x7fffffu;
    /* DW4: BASE_LO (32-byte aligned, bits [4:0]=0) */
    out_dw[4] = GGU_CAST(uint32_t, tex_iova & 0xffffffe0u);
    /* DW5: BASE_HI[16:0] | DEPTH=1[29:17] */
    out_dw[5] = GGU_CAST(uint32_t, (tex_iova >> 32) & 0x1ffffu) | (1u << 17);
    return GGU_OK;
}

static inline int gg_a750_tex_build_samp_desc(uint32_t *out_dw, uint32_t cap_dw,
                                              uint32_t filter, uint32_t wrap,
                                              int unnorm_coords)
{
    if (!out_dw || cap_dw < GG_A750_TEX_SAMP_DWORDS || filter > 1u || wrap > 4u)
        return GGU_ERR_INVAL;
    /* DW0: MIPFILTER_LINEAR_NEAR=0 | XY_MAG[2:1] | XY_MIN[4:3] | WRAP_S/T/R[13:5] */
    out_dw[0] = ((filter & 3u) << 1) |
                ((filter & 3u) << 3) |
                ((wrap & 7u) << 5) |
                ((wrap & 7u) << 8) |
                ((wrap & 7u) << 11);
    /* DW1: UNNORM_COORDS[5] | MIPFILTER_LINEAR_FAR[6], MIN_LOD=MAX_LOD=0 */
    out_dw[1] = (unnorm_coords ? (1u << 5) : 0u) | (1u << 6);
    out_dw[2] = 0u;
    out_dw[3] = 0u;
    return GGU_OK;
}

/* ---- Deterministic 4-Quadrant 32x32 Checkerboard & Centered Quad VB ---- */
static inline uint32_t gg_a750_tex_expected_texel(uint32_t tx, uint32_t ty, uint32_t alpha)
{
    uint32_t checker = (((tx >> 2) + (ty >> 2)) & 1u);
    uint32_t quad = ((ty >= 16u) ? 2u : 0u) | ((tx >= 16u) ? 1u : 0u);
    uint32_t r = 0u, g = 0u, b = 0u;

    if (quad == 0u) {        /* TL: Coral Red vs Dark Slate */
        r = checker ? 0x20u : 0xe0u;
        g = checker ? 0x28u : 0x40u;
        b = checker ? 0x38u : 0x30u;
    } else if (quad == 1u) { /* TR: Emerald Green vs Dark Forest */
        r = checker ? 0x20u : 0x30u;
        g = checker ? 0x38u : 0xd0u;
        b = checker ? 0x28u : 0x50u;
    } else if (quad == 2u) { /* BL: Royal Blue vs Dark Indigo */
        r = checker ? 0x28u : 0x30u;
        g = checker ? 0x20u : 0x60u;
        b = checker ? 0x38u : 0xf0u;
    } else {                 /* BR: Warm Gold vs Dark Umber */
        r = checker ? 0x38u : 0xf0u;
        g = checker ? 0x30u : 0xc0u;
        b = checker ? 0x20u : 0x20u;
    }
    return ((alpha & 0xffu) << 24) | (b << 16) | (g << 8) | r;
}

static inline int gg_a750_tex_populate_checkerboard(uint32_t *tex_dw, uint32_t cap_dw,
                                                    uint32_t alpha)
{
    uint32_t x, y;
    if (!tex_dw || cap_dw < (GG_A750_TEX_SRC_WIDTH * GG_A750_TEX_SRC_HEIGHT))
        return GGU_ERR_INVAL;
    for (y = 0u; y < GG_A750_TEX_SRC_HEIGHT; ++y) {
        for (x = 0u; x < GG_A750_TEX_SRC_WIDTH; ++x) {
            tex_dw[y * GG_A750_TEX_SRC_WIDTH + x] = gg_a750_tex_expected_texel(x, y, alpha);
        }
    }
    return GGU_OK;
}

/* Populate 6-vertex (2 triangles, CCW screen Y-down) centered 32x32 quad VB:
 * Tri 0: (16,16) -> (48,16) -> (16,48)  area = +1024
 * Tri 1: (48,16) -> (48,48) -> (16,48)  area = +1024 */
static inline int gg_a750_tex_populate_vb(uint32_t *vb_dw, uint32_t cap_dw)
{
    static const uint32_t k_verts[GG_A750_TEX_VB_DWORDS] = {
        /* Tri 0, V0: pos=(-0.5, -0.5, 0.5, 1.0), uv=(0, 0, 0, 1) */
        GG_A750_F32_NEG_0_5, GG_A750_F32_NEG_0_5, GG_A750_F32_HALF, GG_A750_F32_ONE,
        GG_A750_F32_ZERO,    GG_A750_F32_ZERO,    GG_A750_F32_ZERO, GG_A750_F32_ONE,
        /* Tri 0, V1: pos=(+0.5, -0.5, 0.5, 1.0), uv=(1, 0, 0, 1) */
        GG_A750_F32_POS_0_5, GG_A750_F32_NEG_0_5, GG_A750_F32_HALF, GG_A750_F32_ONE,
        GG_A750_F32_ONE,     GG_A750_F32_ZERO,    GG_A750_F32_ZERO, GG_A750_F32_ONE,
        /* Tri 0, V2: pos=(-0.5, +0.5, 0.5, 1.0), uv=(0, 1, 0, 1) */
        GG_A750_F32_NEG_0_5, GG_A750_F32_POS_0_5, GG_A750_F32_HALF, GG_A750_F32_ONE,
        GG_A750_F32_ZERO,    GG_A750_F32_ONE,     GG_A750_F32_ZERO, GG_A750_F32_ONE,
        /* Tri 1, V3: pos=(+0.5, -0.5, 0.5, 1.0), uv=(1, 0, 0, 1) */
        GG_A750_F32_POS_0_5, GG_A750_F32_NEG_0_5, GG_A750_F32_HALF, GG_A750_F32_ONE,
        GG_A750_F32_ONE,     GG_A750_F32_ZERO,    GG_A750_F32_ZERO, GG_A750_F32_ONE,
        /* Tri 1, V4: pos=(+0.5, +0.5, 0.5, 1.0), uv=(1, 1, 0, 1) */
        GG_A750_F32_POS_0_5, GG_A750_F32_POS_0_5, GG_A750_F32_HALF, GG_A750_F32_ONE,
        GG_A750_F32_ONE,     GG_A750_F32_ONE,     GG_A750_F32_ZERO, GG_A750_F32_ONE,
        /* Tri 1, V5: pos=(-0.5, +0.5, 0.5, 1.0), uv=(0, 1, 0, 1) */
        GG_A750_F32_NEG_0_5, GG_A750_F32_POS_0_5, GG_A750_F32_HALF, GG_A750_F32_ONE,
        GG_A750_F32_ZERO,    GG_A750_F32_ONE,     GG_A750_F32_ZERO, GG_A750_F32_ONE
    };
    uint32_t i;
    if (!vb_dw || cap_dw < GG_A750_TEX_VB_DWORDS)
        return GGU_ERR_INVAL;
    for (i = 0u; i < GG_A750_TEX_VB_DWORDS; ++i)
        vb_dw[i] = k_verts[i];
    return GGU_OK;
}

/* ---- PM4 CP_LOAD_STATE6_FRAG Helpers (adreno_pm4.xml:867-880) ---- */
static inline int gg_a750_tex_emit_load_state6_indirect(uint32_t *out, uint32_t cap,
                                                        uint32_t *pos,
                                                        uint32_t dst_off,
                                                        uint32_t state_type,
                                                        uint32_t state_block,
                                                        uint32_t num_unit,
                                                        uint64_t src_iova)
{
    if (!out || !pos || dst_off > 0x3fffu || state_type > 3u ||
        state_block > 0xfu || num_unit == 0u || num_unit > 0x3ffu ||
        (src_iova & 3u) != 0u)
        return GGU_ERR_INVAL;
    if (ggu_pm4_reserve(out, cap, pos, 4u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GG_A750_PM4_CP_LOAD_STATE6_FRAG, 3u);
    out[(*pos)++] = (dst_off & 0x3fffu) |
                    ((state_type & 3u) << 14) |
                    (GG_A750_SS6_INDIRECT << 16) |
                    ((state_block & 0xfu) << 18) |
                    ((num_unit & 0x3ffu) << 22);
    out[(*pos)++] = GGU_CAST(uint32_t, src_iova & 0xffffffffu);
    out[(*pos)++] = GGU_CAST(uint32_t, (src_iova >> 32) & 0xffffffffu);
    return GGU_OK;
}

static inline int gg_a750_tex_emit_load_state6_direct(uint32_t *out, uint32_t cap,
                                                      uint32_t *pos,
                                                      uint32_t dst_off,
                                                      uint32_t state_type,
                                                      uint32_t state_block,
                                                      uint32_t num_unit,
                                                      const uint32_t *dwords,
                                                      uint32_t dword_cnt)
{
    uint32_t i;
    if (!out || !pos || !dwords || dword_cnt == 0u || dword_cnt > 256u ||
        dst_off > 0x3fffu || state_type > 3u || state_block > 0xfu ||
        num_unit == 0u || num_unit > 0x3ffu)
        return GGU_ERR_INVAL;
    if (ggu_pm4_reserve(out, cap, pos, 4u + dword_cnt) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GG_A750_PM4_CP_LOAD_STATE6_FRAG, 3u + dword_cnt);
    out[(*pos)++] = (dst_off & 0x3fffu) |
                    ((state_type & 3u) << 14) |
                    (GG_A750_SS6_DIRECT << 16) |
                    ((state_block & 0xfu) << 18) |
                    ((num_unit & 0x3ffu) << 22);
    out[(*pos)++] = 0u;
    out[(*pos)++] = 0u;
    for (i = 0u; i < dword_cnt; ++i)
        out[(*pos)++] = dwords[i];
    return GGU_OK;
}

/* Build complete Adreno 750v2 Direct-Render (RM6_DIRECT_RENDER) Textured Quad IB1:
 *   1. 2D solid fill clear of 64x64 rt_iova to GG_A750_D3D_BG_COLOR + CCU/UCHE flush
 *   2. FD750 3D static init preamble (on first pass) + TPL1 bicubic table[0..4]
 *   3. Full VFD + SP_VS + VPC + GRAS + SP_FS (sam t#0/s#0) + RB_MRT0 + optional Blend
 *   4. CP_LOAD_STATE6_FRAG (SB6_FS_TEX, SS6_INDIRECT) for TEX_SAMP & TEX_CONST + SP_PS bases
 *   5. CP_DRAW_INDX_OFFSET(DI_PT_TRILIST, AUTO_INDEX, 1 inst, 6 verts)
 *   6. CCU_CLEAN_COLOR + CCU_INVALIDATE_COLOR + CACHE_CLEAN + CACHE_INVALIDATE7 + WFI + WAIT_MEM_WRITES */
static inline int gg_a750_tex_build_ib1(uint32_t *out, uint32_t cap, uint32_t *pos,
                                        uint64_t vs_iova, uint64_t fs_iova,
                                        uint64_t vb_iova, uint64_t tex_const_iova,
                                        uint64_t tex_samp_iova, uint64_t rt_iova,
                                        int enable_blend, int emit_init)
{
    static const uint32_t zeros2[2] = { 0u, 0u };
    static const uint32_t zeros3[3] = { 0u, 0u, 0u };
    static const uint32_t zeros4[4] = { 0u, 0u, 0u, 0u };
    uint32_t scissor_64[2];
    uint32_t vp_regs[6];
    uint32_t zclamp[2];
    uint32_t mrt0[8];
    uint32_t vb0[4];
    uint32_t vfd_fetch[4];
    uint32_t vfd_dest[2];
    uint32_t vfd_cntl[7];
    uint32_t vs_pc_base[3];
    uint32_t fs_pc_base[3];
    uint32_t samp_base[2];
    uint32_t tex_base[2];
    uint32_t prog_ids[4];
    uint32_t lm_dis[4];
    uint32_t bicubic[5];
    uint32_t sp_vs_out0, sp_vs_vpc0, vpc_vs_cntl, pc_vs_cntl, vpc_ps_cntl;
    uint32_t vs_cntl0, fs_cntl0, fs_cntl1;
    uint32_t sp_blend_cntl, rb_blend_cntl;
    int rc;

    if (!out || !pos || (vs_iova & 127u) != 0u || (fs_iova & 127u) != 0u ||
        (vb_iova & 15u) != 0u || (tex_const_iova & 63u) != 0u ||
        (tex_samp_iova & 15u) != 0u || (rt_iova & 63u) != 0u)
        return GGU_ERR_INVAL;

    /* Step 1: Hardware 2D clear of 64x64 RT to dark background 0xff101820 */
    rc = gg_a750_blit_build_solid_fill(out, cap, pos, rt_iova,
                                       GG_A750_TEX_RT_WIDTH, GG_A750_TEX_RT_HEIGHT,
                                       GG_A750_TEX_RT_PITCH_BYTES,
                                       GG_A750_D3D_BG_COLOR, emit_init);
    if (rc != GGU_OK)
        return rc;

    /* Step 2: FD750 3D static init preamble (sets THREAD_BOTH, PIPE_SET_BR_OFFSET,
     * switches back to THREAD_BR with bit 27 clear for RB_UNKNOWN_8E09) + TPL1 bicubic table[0..4] */
    if (emit_init) {
        rc = gg_a750_draw3d_build_init_preamble(out, cap, pos);
        if (rc != GGU_OK)
            return rc;
        bicubic[0] = 0u;
        bicubic[1] = GG_A750_VAL_TPL1_BICUBIC_TABLE_1;
        bicubic[2] = GG_A750_VAL_TPL1_BICUBIC_TABLE_2;
        bicubic[3] = GG_A750_VAL_TPL1_BICUBIC_TABLE_3;
        bicubic[4] = GG_A750_VAL_TPL1_BICUBIC_TABLE_4;
        if ((rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_TPL1_BICUBIC_TABLE_0,
                                         bicubic, 5u)) != GGU_OK)
            return rc;
    } else {
        if ((rc = gg_a750_blit_emit_event7(out, cap, pos, GG_A750_EV_CCU_INVALIDATE_COLOR)) != GGU_OK ||
            (rc = gg_a750_blit_emit_event7(out, cap, pos, GG_A750_EV_CACHE_INVALIDATE7)) != GGU_OK ||
            (rc = ggu_pm4_emit_wait_for_idle(out, cap, pos)) != GGU_OK)
            return rc;
    }

    /* Step 3: Sysmem Direct-Render mode, scissors, viewport, MRT0 (+ optional blend) */
    scissor_64[0] = 0u;
    scissor_64[1] = (GG_A750_TEX_RT_WIDTH - 1u) | ((GG_A750_TEX_RT_HEIGHT - 1u) << 16);

    vp_regs[0] = GG_A750_F32_32;
    vp_regs[1] = GG_A750_F32_32;
    vp_regs[2] = GG_A750_F32_32;
    vp_regs[3] = GG_A750_F32_32;
    vp_regs[4] = GG_A750_F32_ZERO;
    vp_regs[5] = GG_A750_F32_ONE;

    zclamp[0] = GG_A750_F32_ZERO;
    zclamp[1] = GG_A750_F32_ONE;

    if (enable_blend) {
        mrt0[0] = GG_A750_VAL_RB_MRT_CTRL_RGBA_BLEND;
        mrt0[1] = GG_A750_VAL_RB_MRT_BLEND_OVER;
        sp_blend_cntl = GG_A750_VAL_SP_BLEND_CNTL_MRT0;
        rb_blend_cntl = GG_A750_VAL_RB_BLEND_CNTL_MRT0;
    } else {
        mrt0[0] = GG_A750_VAL_RB_MRT_CTRL_RGBA;
        mrt0[1] = 0u;
        sp_blend_cntl = 0u;
        rb_blend_cntl = GG_A750_VAL_RB_BLEND_MASK_ALL;
    }
    mrt0[2] = GG_A750_FMT_8_8_8_8_UNORM;
    mrt0[3] = GG_A750_TEX_RT_PITCH_BYTES >> 6;
    mrt0[4] = 0u;
    mrt0[5] = GGU_CAST(uint32_t, rt_iova & 0xffffffffu);
    mrt0[6] = GGU_CAST(uint32_t, (rt_iova >> 32) & 0xffffffffu);
    mrt0[7] = 0u;

    if ((rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_SC_BIN_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_BUFFER_CNTL,
                                    GG_A750_VAL_RB_BUFFER_CNTL_SYSMEM)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_CLEAR_TARGET, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_marker(out, cap, pos, GG_A750_PM4_RM6_DIRECT_RENDER)) != GGU_OK)
        return rc;

    if (ggu_pm4_reserve(out, cap, pos, 6u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GG_A750_PM4_CP_SKIP_IB2_GLOBAL, 1u);
    out[(*pos)++] = 0u;
    out[(*pos)++] = ggu_pm4_pkt7(GG_A750_PM4_CP_SET_VIS_OVERRIDE, 1u);
    out[(*pos)++] = 1u;
    out[(*pos)++] = ggu_pm4_pkt7(GG_A750_PM4_CP_SET_MODE, 1u);
    out[(*pos)++] = 0u;

    if ((rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_WINDOW_OFFSET, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_RESOLVE_WIN_OFFSET, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_WINDOW_OFFSET, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_TPL1_WINDOW_OFFSET, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_TPL1_A2D_WINDOW_OFFSET, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_TPL1_GFX_BORDER_COLOR, zeros2, 2u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_GRAS_SC_WIN_SCISSOR_TL, scissor_64, 2u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_GRAS_A2D_SCISSOR_TL, scissor_64, 2u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_GRAS_SC_VP_SCISSOR0_TL, scissor_64, 2u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_GRAS_SC_SCR_SCISSOR0_TL, scissor_64, 2u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_GRAS_CL_VP0_XOFFSET, vp_regs, 6u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_GRAS_CL_VP0_ZCLAMP_MIN, zclamp, 2u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_RB_VP_ZCLAMP_MIN, zclamp, 2u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_CL_GB_CLIP_ADJ, GG_A750_VAL_GRAS_GB_MAX)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_CL_CNTL, GG_A750_VAL_GRAS_CL_CNTL_3D)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_SU_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_SU_CONSERV_RAS, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_PC_DGEN_SU_CONSERV_RAS, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_SC_CNTL, GG_A750_VAL_GRAS_SC_CNTL)) != GGU_OK)
        return rc;

    /* Step 4: VFD Vertex Buffer 0 (6 verts: pos + uv) */
    vb0[0] = GGU_CAST(uint32_t, vb_iova & 0xffffffffu);
    vb0[1] = GGU_CAST(uint32_t, (vb_iova >> 32) & 0xffffffffu);
    vb0[2] = GG_A750_TEX_VB_BYTES;
    vb0[3] = GG_A750_TEX_VERTEX_STRIDE;

    vfd_fetch[0] = GG_A750_VAL_VFD_FETCH_POS;
    vfd_fetch[1] = 0u;
    vfd_fetch[2] = GG_A750_VAL_VFD_FETCH_UV;
    vfd_fetch[3] = 0u;

    vfd_dest[0] = 0x0000000fu | (gg_a750_ir3_regid(0u, 0u) << 4); /* r0.xyzw = pos */
    vfd_dest[1] = 0x0000000fu | (gg_a750_ir3_regid(1u, 0u) << 4); /* r1.xyzw = uv */

    vfd_cntl[0] = 2u | (2u << 8); /* FETCH_CNT=2 | DECODE_CNT=2 */
    vfd_cntl[1] = 0xfcfcfcfcu;
    vfd_cntl[2] = 0x0000fcfcu;
    vfd_cntl[3] = 0xfcfcfcfcu;
    vfd_cntl[4] = 0x000000fcu;
    vfd_cntl[5] = 0x0000fcfcu;
    vfd_cntl[6] = 0x00000000u;

    if ((rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_VFD_INDEX_OFFSET, zeros2, 2u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_VFD_VERTEX_BUFFER_0, vb0, 4u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_VFD_FETCH_INSTR_0, vfd_fetch, 4u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_VFD_DEST_CNTL_0, vfd_dest, 2u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_VFD_CNTL_0, vfd_cntl, 7u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VFD_STEREO_CNTL, GG_A750_VAL_STEREO_1VIEW)) != GGU_OK)
        return rc;

    /* Step 5: SP VS / PS configuration */
    vs_pc_base[0] = 0u;
    vs_pc_base[1] = GGU_CAST(uint32_t, vs_iova & 0xffffffffu);
    vs_pc_base[2] = GGU_CAST(uint32_t, (vs_iova >> 32) & 0xffffffffu);

    fs_pc_base[0] = 0u;
    fs_pc_base[1] = GGU_CAST(uint32_t, fs_iova & 0xffffffffu);
    fs_pc_base[2] = GGU_CAST(uint32_t, (fs_iova >> 32) & 0xffffffffu);

    /* SP_VS_CNTL_0: FULLREG=4 << 7 | MERGEDREGS(1<<20) */
    vs_cntl0 = (4u << 7) | (1u << 20);
    /* SP_PS_CNTL_0: FULLREG=3 (r0=IJ, r1=UV, r2=RGBA) << 7 | VARYING(1<<22) |
     *               INOUTREGOVERLAP(1<<24) | PIXLODENABLE(1<<26) | MERGEDREGS(1<<31) */
    fs_cntl0 = (3u << 7) | (1u << 22) | (1u << 24) | (1u << 26) | (1u << 31);
    /* SP_PS_CNTL_1: SYSVAL_REGS_COUNT=2 | DEFER_WAVE_ALLOC_DIS(1<<8) | EVICT_BUF_MODE(1<<9) */
    fs_cntl1 = 2u | (1u << 8) | (1u << 9);

    if ((rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_MODE_CNTL,
                                    GG_A750_VAL_SP_MODE_CNTL)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_VS_CONST_CONFIG, 0x00000102u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_HS_CONST_CONFIG, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_DS_CONST_CONFIG, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_GS_CONST_CONFIG, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_CONST_CONFIG, 0x00000100u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_VS_CONFIG, 0x00000100u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_HS_CONFIG, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_DS_CONFIG, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_GS_CONFIG, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_CONFIG,
                                    GG_A750_VAL_SP_PS_CONFIG_1TEX_1SAMP)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_SP_HS_BASE, zeros2, 2u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_SP_DS_BASE, zeros2, 2u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_SP_GS_BASE, zeros2, 2u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_VS_CNTL_0, vs_cntl0)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_VS_INSTR_SIZE, GG_A750_TEX_SHADER_INSTRLEN)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_SP_VS_PC_OFFSET, vs_pc_base, 3u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_SP_VS_PVT_MEM_PARAM, zeros4, 4u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_VS_PVT_STACK_OFF, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_VS_VGS_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_CNTL_0, fs_cntl0)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_INSTR_SIZE, GG_A750_TEX_SHADER_INSTRLEN)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_SP_PS_PC_OFFSET, fs_pc_base, 3u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_SP_PS_PVT_MEM_PARAM, zeros4, 4u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_PVT_STACK_OFF, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_VGS_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_RENDER_CNTL, 0u)) != GGU_OK)
        return rc;

    /* Step 6: PC / VPC linkage (var[0]=uv r3.xy -> loc 0..1, var[1]=pos r2.xyzw -> loc 2..5) */
    sp_vs_out0 = (gg_a750_ir3_regid(3u, 0u) | (0x3u << 8)) |
                 ((gg_a750_ir3_regid(2u, 0u) | (0xfu << 8)) << 16);
    sp_vs_vpc0 = 0u | (2u << 8);
    vpc_vs_cntl = 6u | (2u << 8) | (0xffu << 16);
    pc_vs_cntl = 6u;
    vpc_ps_cntl = 2u | (0xffu << 8) | (1u << 16) | (0xffu << 24);
    lm_dis[0] = 0xfffffffcu; /* enable varying components 0..1 (UV) */
    lm_dis[1] = 0xffffffffu;
    lm_dis[2] = 0xffffffffu;
    lm_dis[3] = 0xffffffffu;

    prog_ids[0] = 0xfcfcfcfcu;
    prog_ids[1] = 0xfcfcfc00u; /* IJ_PERSP_PIXEL = r0.x */
    prog_ids[2] = 0xfcfcfcfcu;
    prog_ids[3] = 0x0000fcfcu;

    if ((rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_PC_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_PC_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_PC_STEREO_CNTL, GG_A750_VAL_STEREO_1VIEW)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_STEREO_CNTL, GG_A750_VAL_STEREO_1VIEW)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_STEREO_VIEWMASK, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_VS_OUTPUT_CNTL, 2u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_VS_OUTPUT_0, sp_vs_out0)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_VS_VPC_DEST_0, sp_vs_vpc0)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_VS_CNTL, vpc_vs_cntl)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_VS_CLIP_CULL_CNTL, 0x00ffff00u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_VS_CLIP_CULL_V2, 0x00ffff00u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_CL_VS_CLIP_CULL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_VS_SIV_CNTL, 0x00ffffffu)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_VS_SIV_CNTL_V2, 0x00ffffffu)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_SU_VS_SIV_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_PC_VS_CNTL, pc_vs_cntl)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_PC_GS_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_PC_HS_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_PC_DS_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_PC_PS_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_VARYING_INTERP_0, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_VARYING_REPLACE_0, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_VPC_VARYING_LM_DIS_0, lm_dis, 4u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_PS_CNTL, vpc_ps_cntl)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_RAST_CNTL, GG_A750_VAL_POLYMODE_TRIANGLES)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_PC_DGEN_RAST_CNTL, GG_A750_VAL_POLYMODE_TRIANGLES)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_PS_RAST_CNTL, GG_A750_VAL_POLYMODE_TRIANGLES)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_RAST_STREAM_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_RAST_STREAM_V2, 0u)) != GGU_OK)
        return rc;

    /* Step 7: FS Inputs / Outputs (r2.xyzw) / Blend / Depth-Stencil-LRZ Off / MSAA 1x / MRT0 */
    if ((rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_INIT_TEX_CNTL, GG_A750_VAL_SP_PS_INIT_TEX_BASE)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_LB_PARAM_LIMIT, 0x7u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_SP_REG_PROG_ID_0, prog_ids, 4u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_CNTL_1, fs_cntl1)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_WAVE_CNTL, 0x2u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_CL_INTERP_CNTL, 0x1u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_INTERP_CNTL, 0x401u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_PS_INPUT_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_PS_SAMPLEFREQ_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_LRZ_PS_INPUT_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_LRZ_PS_SAMPFREQ, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_OUTPUT_CNTL, 0xfcfcfc00u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_OUTPUT_0, gg_a750_ir3_regid(2u, 0u))) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_OUTPUT_MASK, 0xfu)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_OUT_CONST_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_OUT_CONST_MASK, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_PS_OUTPUT_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_PS_OUTPUT_MASK, 0xfu)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_MRT_CNTL, 1u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_PS_MRT_CNTL, 1u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_MRT_0, GG_A750_FMT_8_8_8_8_UNORM)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_BLEND_CNTL, sp_blend_cntl)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_BLEND_CNTL, rb_blend_cntl)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_SRGB_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_SRGB_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_DEPTH_PLANE_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_DEPTH_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_SU_DEPTH_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_SU_DEPTH_PLANE, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_STENCIL_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_SU_STENCIL_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_STENCIL_MASK, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_STENCIL_WRITE_MASK, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_STENCIL_REF_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_LRZ_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_LRZ_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_LRZ_CNTL2, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_LRZ_DEPTH_BUF_INFO, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_LRZ_MRT_BUF_INFO_0, GG_A750_FMT_8_8_8_8_UNORM)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_VRS_CONFIG, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_VRS_CONFIG, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_VRS_CONFIG, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_DITHER_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_DITHER_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_SAMPLE_COUNTER_CNTL, 1u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_TPL1_RAS_MSAA_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_TPL1_DEST_MSAA_CNTL, GG_A750_VAL_DEST_MSAA_1X_DIS)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_SC_RAS_MSAA_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_SC_DEST_MSAA_CNTL, GG_A750_VAL_DEST_MSAA_1X_DIS)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_RAS_MSAA_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_DEST_MSAA_CNTL, GG_A750_VAL_DEST_MSAA_1X_DIS)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_RENDER_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_SU_RENDER_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_RB_MRT0_CONTROL, mrt0, 8u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_RB_COLOR_FLAG_BUF0, zeros3, 3u)) != GGU_OK)
        return rc;

    /* Step 8: Bind FS TPL1 sampler & texture descriptors (tu_clear_blit.cc:1535-1555) */
    samp_base[0] = GGU_CAST(uint32_t, tex_samp_iova & 0xffffffffu);
    samp_base[1] = GGU_CAST(uint32_t, (tex_samp_iova >> 32) & 0xffffffffu);
    tex_base[0] = GGU_CAST(uint32_t, tex_const_iova & 0xffffffffu);
    tex_base[1] = GGU_CAST(uint32_t, (tex_const_iova >> 32) & 0xffffffffu);

    if ((rc = gg_a750_tex_emit_load_state6_indirect(out, cap, pos, 0u,
                                                    GG_A750_ST6_TEX_SAMP,
                                                    GG_A750_SB6_FS_TEX, 1u,
                                                    tex_samp_iova)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_SP_PS_SAMPLER_BASE, samp_base, 2u)) != GGU_OK ||
        (rc = gg_a750_tex_emit_load_state6_indirect(out, cap, pos, 0u,
                                                    GG_A750_ST6_TEX_CONST,
                                                    GG_A750_SB6_FS_TEX, 1u,
                                                    tex_const_iova)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_SP_PS_TEXMEMOBJ_BASE, tex_base, 2u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_TSIZE, 1u)) != GGU_OK)
        return rc;

    /* Step 9: Trigger 6-vertex textured quad draw & flush CCU -> UCHE -> DRAM */
    if ((rc = gg_a750_draw3d_emit_draw(out, cap, pos, 1u, GG_A750_TEX_VERTEX_COUNT)) != GGU_OK ||
        (rc = gg_a750_blit_emit_flush_ccu_uche(out, cap, pos)) != GGU_OK)
        return rc;

    return GGU_OK;
}

/* ---- Pure-Integer Quad Coverage, Alpha-Blend & Verification Helpers ---- */
static inline int gg_a750_tex_pixel_inside(uint32_t px, uint32_t py)
{
    return (px >= GG_A750_TEX_QUAD_X0 && px < GG_A750_TEX_QUAD_X1 &&
            py >= GG_A750_TEX_QUAD_Y0 && py < GG_A750_TEX_QUAD_Y1) ? 1 : 0;
}

/* Exact integer Porter-Duff OVER blend (rounded +127/255):
 *   out_rgb = (src_rgb * src_a + dst_rgb * (255 - src_a) + 127) / 255
 *   out_a   = src_a + ((dst_a * (255 - src_a) + 127) / 255) */
static inline uint32_t gg_a750_tex_blend_expected(uint32_t src_rgba, uint32_t dst_rgba)
{
    uint32_t sa = (src_rgba >> 24) & 0xffu;
    uint32_t inv_sa = 255u - sa;
    uint32_t sr = src_rgba & 0xffu;
    uint32_t sg = (src_rgba >> 8) & 0xffu;
    uint32_t sb = (src_rgba >> 16) & 0xffu;
    uint32_t dr = dst_rgba & 0xffu;
    uint32_t dg = (dst_rgba >> 8) & 0xffu;
    uint32_t db = (dst_rgba >> 16) & 0xffu;
    uint32_t da = (dst_rgba >> 24) & 0xffu;
    uint32_t r = (sr * sa + dr * inv_sa + 127u) / 255u;
    uint32_t g = (sg * sa + dg * inv_sa + 127u) / 255u;
    uint32_t b = (sb * sa + db * inv_sa + 127u) / 255u;
    uint32_t a = sa + ((da * inv_sa + 127u) / 255u);
    if (a > 255u)
        a = 255u;
    return (a << 24) | (b << 16) | (g << 8) | r;
}

/* Verify Pass A (opaque ALPHA=255 textured checkerboard): exact 1024 interior
 * texels match 1:1, exact 3072 exterior pixels equal background clear. */
static inline int gg_a750_tex_verify_opaque_vol(const volatile uint32_t *rt,
                                                uint32_t *lit_out,
                                                uint32_t *in_mis_out,
                                                uint32_t *bg_mis_out,
                                                uint32_t *crc_out)
{
    uint32_t lit = 0u, in_mis = 0u, bg_mis = 0u, px, py;
    for (py = 0u; py < GG_A750_TEX_RT_HEIGHT; ++py) {
        for (px = 0u; px < GG_A750_TEX_RT_WIDTH; ++px) {
            uint32_t v = rt[py * GG_A750_TEX_RT_WIDTH + px];
            if (gg_a750_tex_pixel_inside(px, py)) {
                uint32_t exp = gg_a750_tex_expected_texel(px - GG_A750_TEX_QUAD_X0,
                                                          py - GG_A750_TEX_QUAD_Y0,
                                                          GG_A750_TEX_ALPHA_OPAQUE);
                if (v == exp)
                    lit++;
                else
                    in_mis++;
            } else {
                if (v != GG_A750_D3D_BG_COLOR)
                    bg_mis++;
            }
        }
    }
    if (lit_out)
        *lit_out = lit;
    if (in_mis_out)
        *in_mis_out = in_mis;
    if (bg_mis_out)
        *bg_mis_out = bg_mis;
    if (crc_out)
        *crc_out = gg_a750_blit_crc32_vol(rt, GG_A750_TEX_RT_PIXELS);
    return (lit == GG_A750_TEX_EXPECTED_LIT_PX && in_mis == 0u && bg_mis == 0u) ? 1 : 0;
}

/* Verify Pass B (translucent ALPHA=128 quad blended over solid 0xff101820 clear):
 * exact 3072 background pixels, all 1024 interior pixels within +/-2 LSBs per
 * RGB channel and exact A=0xff. */
static inline int gg_a750_tex_verify_blend_vol(const volatile uint32_t *rt,
                                               uint32_t *lit_out,
                                               uint32_t *mis_out,
                                               uint32_t *bg_mis_out,
                                               uint32_t *crc_out)
{
    uint32_t lit = 0u, mis = 0u, bg_mis = 0u, px, py;
    for (py = 0u; py < GG_A750_TEX_RT_HEIGHT; ++py) {
        for (px = 0u; px < GG_A750_TEX_RT_WIDTH; ++px) {
            uint32_t v = rt[py * GG_A750_TEX_RT_WIDTH + px];
            if (gg_a750_tex_pixel_inside(px, py)) {
                uint32_t src = gg_a750_tex_expected_texel(px - GG_A750_TEX_QUAD_X0,
                                                          py - GG_A750_TEX_QUAD_Y0,
                                                          GG_A750_TEX_ALPHA_HALF);
                uint32_t exp = gg_a750_tex_blend_expected(src, GG_A750_D3D_BG_COLOR);
                uint32_t dr = gg_a750_draw3d_u8_absdiff(v & 0xffu, exp & 0xffu);
                uint32_t dg = gg_a750_draw3d_u8_absdiff((v >> 8) & 0xffu, (exp >> 8) & 0xffu);
                uint32_t db = gg_a750_draw3d_u8_absdiff((v >> 16) & 0xffu, (exp >> 16) & 0xffu);
                uint32_t a = (v >> 24) & 0xffu;
                if (v != GG_A750_D3D_BG_COLOR)
                    lit++;
                if (dr > GG_A750_TEX_BLEND_TOLERANCE || dg > GG_A750_TEX_BLEND_TOLERANCE ||
                    db > GG_A750_TEX_BLEND_TOLERANCE || a != 0xffu)
                    mis++;
            } else {
                if (v != GG_A750_D3D_BG_COLOR)
                    bg_mis++;
            }
        }
    }
    if (lit_out)
        *lit_out = lit;
    if (mis_out)
        *mis_out = mis;
    if (bg_mis_out)
        *bg_mis_out = bg_mis;
    if (crc_out)
        *crc_out = gg_a750_blit_crc32_vol(rt, GG_A750_TEX_RT_PIXELS);
    return (lit == GG_A750_TEX_EXPECTED_LIT_PX && mis == 0u && bg_mis == 0u) ? 1 : 0;
}

#endif /* GIULIA_GPU_A750_TEX_H */
