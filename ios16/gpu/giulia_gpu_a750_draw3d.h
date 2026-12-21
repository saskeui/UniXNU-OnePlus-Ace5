/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Pure freestanding C11/C++14 Milestone G7 Adreno 750v2 (SM8650, FD750,
 * chip_id=0x43051401, A7XX gen3) Hardware 3D Graphics Direct-Render Pipeline
 * (VFD + SP_VS + VPC + GRAS + SP_FS + RB_MRT0 + CCU + CP_DRAW_INDX_OFFSET)
 * IB1 Builder, ir3 VS/FS Encoders & Pure-Integer Verification Helpers.
 *
 * Cross-verified bit-for-bit against upstream Mesa Freedreno/Turnip HEAD:
 *   - src/freedreno/registers/adreno/a6xx.xml & a6xx_enums.xml (A7XX offsets)
 *   - src/freedreno/registers/adreno/adreno_pm4.xml (CP_DRAW_INDX_OFFSET, etc.)
 *   - src/freedreno/common/freedreno_devices.py (FD750 0x43051401 magic regs)
 *   - src/freedreno/common/fd6_gmem_cache.h (FD750 sysmem VPC attr buf 0x1e0000)
 *   - src/freedreno/common/freedreno_gpu_event.h (A7XX CCU/LRZ/UCHE events)
 *   - src/freedreno/vulkan/tu_cmd_buffer.cc, tu_pipeline.cc, tu_shader.cc,
 *     tu_clear_blit.cc (r3d_common/r3d_setup/tu6_emit_vpc/tu6_emit_fs_inputs)
 *   - src/gallium/drivers/freedreno/a6xx/fd6_emit.cc (A7XX restore/static regs)
 *   - src/freedreno/isa/ir3*.xml & generated Mesa ir3-isa.c (gpu_id=750)
 *
 * Every register emitted via PKT4 is verified OUTSIDE all 48 gen7_9_0
 * CP_PROTECT_REG protected ranges. Zero kernel/libc headers, zero floating
 * point (FP_ARITH == 0 on CPU; GPU FP32 constants encoded as IEEE-754 uint32),
 * zero heap allocation, clean under Clang 18 -Weverything -Werror
 * -Wshorten-64-to-32 and AArch64 -mgeneral-regs-only.
 */
#ifndef GIULIA_GPU_A750_DRAW3D_H
#define GIULIA_GPU_A750_DRAW3D_H

#include <stdint.h>
#include <stddef.h>
#include "giulia_gpu_a750_compute.h"

/* 64x64 RGBA8_UNORM direct-render surface & 3-vertex triangle geometry */
#define GG_A750_D3D_BO_BYTES               16384u /* 16 KiB (GGU_PAGE_SIZE) */
#define GG_A750_D3D_WIDTH                  64u
#define GG_A750_D3D_HEIGHT                 64u
#define GG_A750_D3D_PITCH_BYTES            256u   /* 64 * 4, 64-byte aligned */
#define GG_A750_D3D_PIXELS                 4096u
#define GG_A750_D3D_VERTEX_COUNT           3u
#define GG_A750_D3D_VERTEX_STRIDE          32u    /* vec4 pos + vec4 color */
#define GG_A750_D3D_VB_BYTES               (GG_A750_D3D_VERTEX_COUNT * GG_A750_D3D_VERTEX_STRIDE)

/* Shader binary slots inside 16 KiB shader_bo (each 256-byte aligned, >= 128 B) */
#define GG_A750_D3D_SHADER_INSTRS_PADDED   16u    /* 1 * 16 instrs = 128 bytes */
#define GG_A750_D3D_SHADER_INSTRLEN        1u
#define GG_A750_D3D_SHADER_DWORDS          (GG_A750_D3D_SHADER_INSTRS_PADDED * 2u)
#define GG_A750_D3D_OFF_VS_FLAT            0x0000u
#define GG_A750_D3D_OFF_FS_FLAT            0x0100u
#define GG_A750_D3D_OFF_VS_GRAD            0x0200u
#define GG_A750_D3D_OFF_FS_GRAD            0x0300u
/* 13-dword CP_MEM_WRITE breadcrumb array inside 16 KiB vb_bo (VB ends at 0x60) */
#define GG_A750_D3D_OFF_BREADCRUMB         0x1000u
#define GG_A750_D3D_BC_COUNT               13u
#define GG_A750_D3D_BC_TAG_BASE            0xbc150000u
#define GG_A750_D3D_BC_TAG(step)           (GG_A750_D3D_BC_TAG_BASE | ((step) & 0xffu))
#define GG_A750_D3D_BC_ALL_MASK            ((1u << GG_A750_D3D_BC_COUNT) - 1u)
#define GG_A750_D3D_VS_FLAT_REAL_INSTRS    6u
#define GG_A750_D3D_FS_FLAT_REAL_INSTRS    6u
#define GG_A750_D3D_VS_GRAD_REAL_INSTRS    10u
#define GG_A750_D3D_FS_GRAD_REAL_INSTRS    6u

/* Colors & exact mathematical coverage for right triangle V0(8,8)-V1(56,8)-V2(8,55).
 * No pixel center (px+0.5, py+0.5) lies on any edge (min |edge| = 0.5). */
#define GG_A750_D3D_SENTINEL               0x11223344u
#define GG_A750_D3D_BG_COLOR               0xff101820u /* R=0x20, G=0x18, B=0x10, A=0xff */
#define GG_A750_D3D_FLAT_COLOR             0xff33aa55u /* R=0x55, G=0xaa, B=0x33, A=0xff */
#define GG_A750_D3D_EXPECTED_LIT_PX        1128u       /* 48 * 47 / 2 exact */
#define GG_A750_D3D_FLAT_EXPECTED_CRC      0x91991dd8u
#define GG_A750_D3D_GRAD_TOLERANCE         2u          /* +/- 2 LSBs for HW FP32 bary */

/* Sample landmark pixel coordinates */
#define GG_A750_D3D_SAMPLE_RV_X            10u
#define GG_A750_D3D_SAMPLE_RV_Y            10u
#define GG_A750_D3D_SAMPLE_GV_X            50u
#define GG_A750_D3D_SAMPLE_GV_Y            10u
#define GG_A750_D3D_SAMPLE_BV_X            10u
#define GG_A750_D3D_SAMPLE_BV_Y            49u
#define GG_A750_D3D_SAMPLE_CEN_X           24u
#define GG_A750_D3D_SAMPLE_CEN_Y           23u

/* Precomputed IEEE-754 FP32 bit patterns (ZERO CPU FP instructions) */
#define GG_A750_F32_ZERO                   0x00000000u /*  0.0f */
#define GG_A750_F32_HALF                   0x3f000000u /*  0.5f */
#define GG_A750_F32_ONE                    0x3f800000u /*  1.0f */
#define GG_A750_F32_32                     0x42000000u /* 32.0f */
#define GG_A750_F32_NEG_0_75               0xbf400000u /* -0.75f  -> screen  8.0 */
#define GG_A750_F32_POS_0_75               0x3f400000u /* +0.75f  -> screen 56.0 */
#define GG_A750_F32_POS_0_71875            0x3f380000u /* +23/32  -> screen 55.0 */
#define GG_A750_F32_FLAT_R                 0x3eaaaaabu /* 85/255  = 0x55 */
#define GG_A750_F32_FLAT_G                 0x3f2aaaabu /* 170/255 = 0xaa */
#define GG_A750_F32_FLAT_B                 0x3e4ccccdu /* 51/255  = 0x33 */

/* Adreno 7xx 3D PM4 Type-7 opcodes, markers & events (adreno_pm4.xml) */
#define GG_A750_PM4_CP_BV_BR_COUNT_OPS     0x1bu
#define GG_A750_PM4_CP_SKIP_IB2_GLOBAL     0x1du
#define GG_A750_PM4_CP_DRAW_INDX_OFFSET    0x38u
#define GG_A750_PM4_CP_SET_DRAW_STATE      0x43u
#define GG_A750_PM4_CP_SET_VIS_OVERRIDE    0x64u
#define GG_A750_PM4_RM6_DIRECT_RENDER      0x00000001u
/* CP_BV_BR_COUNT_OPS word0: PIPE_SET_BR_OFFSET(2) */
#define GG_A750_PM4_PIPE_SET_BR_OFFSET     0x00000002u
/* CP_THREAD_CONTROL: CP_SET_THREAD_BOTH(3) (keep CONCURRENT_BIN_DISABLE bit 27 clear to
 * match ring/blit/compute and avoid implicit skipsaverestore sync without CP_SET_AMBLE). */
#define GG_A750_PM4_THREAD_BOTH            0x00000003u
/* CP_SET_DRAW_STATE__0: DISABLE_ALL_GROUPS(1<<18) */
#define GG_A750_PM4_SDS_DISABLE_ALL        0x00040000u
/* CP_DRAW_INDX_OFFSET_0: DI_PT_TRILIST(4) | DI_SRC_SEL_AUTO_INDEX(2<<6) | IGNORE_VIS(0<<8) */
#define GG_A750_PM4_DI_TRILIST_AUTO        0x00000084u
/* A7XX CP_EVENT_WRITE7 LRZ_CACHE_INVALIDATE (needs_seqno=false) */
#define GG_A750_EV_LRZ_CACHE_INVALIDATE    0x28u

/* Exact Adreno 750v2 (FD750, A7XX gen3) 3D register word offsets (a6xx.xml —
 * ALL verified strictly OUTSIDE all 48 gen7_9_0 CP_PROTECT_REG ranges). */
#define GG_A750_R_UCHE_UNKNOWN_0E12        0x0e12u

/* GRAS (0x8000..0x840b) */
#define GG_A750_R_GRAS_CL_CNTL             0x8000u
#define GG_A750_R_GRAS_CL_VS_CLIP_CULL     0x8001u
#define GG_A750_R_GRAS_CL_INTERP_CNTL      0x8005u
#define GG_A750_R_GRAS_CL_GB_CLIP_ADJ      0x8006u
#define GG_A750_R_GRAS_BIN_FOVEAT          0x8008u /* A7XX */
#define GG_A750_R_GRAS_CL_VP0_XOFFSET      0x8010u /* 6 dwords: XOFF,XSC,YOFF,YSC,ZOFF,ZSC */
#define GG_A750_R_GRAS_CL_VP0_ZCLAMP_MIN   0x8070u /* 2 dwords: MIN, MAX */
#define GG_A750_R_GRAS_SU_CNTL             0x8090u
#define GG_A750_R_GRAS_SU_DEPTH_PLANE      0x8094u
#define GG_A750_R_GRAS_SU_CONSERV_RAS      0x8099u
#define GG_A750_R_GRAS_SU_VS_SIV_CNTL      0x809bu
#define GG_A750_R_GRAS_SC_CNTL             0x80a0u
#define GG_A750_R_GRAS_SC_BIN_CNTL         0x80a1u
#define GG_A750_R_GRAS_SC_RAS_MSAA_CNTL    0x80a2u
#define GG_A750_R_GRAS_SC_DEST_MSAA_CNTL   0x80a3u
#define GG_A750_R_GRAS_SC_SCR_SCISSOR_CNTL 0x80afu
#define GG_A750_R_GRAS_SC_SCR_SCISSOR0_TL  0x80b0u /* 2 dwords: TL, BR */
#define GG_A750_R_GRAS_SC_VP_SCISSOR0_TL   0x80d0u /* 2 dwords: TL, BR */
#define GG_A750_R_GRAS_SC_WIN_SCISSOR_TL   0x80f0u /* 2 dwords: TL, BR */
#define GG_A750_R_GRAS_VRS_CONFIG          0x80f4u /* A7XX */
#define GG_A750_R_GRAS_LRZ_CNTL            0x8100u /* A7XX */
#define GG_A750_R_GRAS_LRZ_PS_INPUT_CNTL   0x8101u
#define GG_A750_R_GRAS_LRZ_MRT_BUF_INFO_0  0x8102u
#define GG_A750_R_GRAS_LRZ_PS_SAMPFREQ     0x8109u
#define GG_A750_R_GRAS_LRZ_CNTL2           0x810bu /* A7XX */
#define GG_A750_R_GRAS_MODE_CNTL           0x8110u
#define GG_A750_R_GRAS_LRZ_DEPTH_BUF_INFO  0x8113u /* A7XX */
#define GG_A750_R_GRAS_SU_DEPTH_CNTL       0x8114u
#define GG_A750_R_GRAS_SU_STENCIL_CNTL     0x8115u
#define GG_A750_R_GRAS_SU_RENDER_CNTL      0x8116u /* A7XX */
#define GG_A750_R_GRAS_A2D_SCISSOR_TL      0x840au /* 2 dwords: TL, BR */

/* RB (0x8800..0x8e09) */
#define GG_A750_R_RB_CNTL                  0x8800u
#define GG_A750_R_RB_RENDER_CNTL           0x8801u /* A7XX */
#define GG_A750_R_RB_RAS_MSAA_CNTL         0x8802u
#define GG_A750_R_RB_DEST_MSAA_CNTL        0x8803u
#define GG_A750_R_RB_INTERP_CNTL           0x8809u
#define GG_A750_R_RB_PS_INPUT_CNTL         0x880au
#define GG_A750_R_RB_PS_OUTPUT_CNTL        0x880bu
#define GG_A750_R_RB_PS_MRT_CNTL           0x880cu
#define GG_A750_R_RB_PS_OUTPUT_MASK        0x880du
#define GG_A750_R_RB_DITHER_CNTL           0x880eu
#define GG_A750_R_RB_SRGB_CNTL             0x880fu
#define GG_A750_R_RB_PS_SAMPLEFREQ_CNTL    0x8810u
#define GG_A750_R_RB_MODE_CNTL             0x8811u
#define GG_A750_R_RB_BUFFER_CNTL           0x8812u /* A7XX: rt0..7 + z/s sysmem bits */
#define GG_A750_R_RB_UNKNOWN_8818          0x8818u
#define GG_A750_R_RB_MRT0_CONTROL          0x8820u /* 8 dwords: CTRL,BLEND,INFO,PITCH,AP,BASElo/hi,GMEM */
#define GG_A750_R_RB_ALPHA_TEST_CNTL       0x8864u
#define GG_A750_R_RB_BLEND_CNTL            0x8865u
#define GG_A750_R_RB_DEPTH_PLANE_CNTL      0x8870u
#define GG_A750_R_RB_DEPTH_CNTL            0x8871u
#define GG_A750_R_RB_STENCIL_CNTL          0x8880u
#define GG_A750_R_RB_STENCIL_REF_CNTL      0x8887u
#define GG_A750_R_RB_STENCIL_MASK          0x8888u
#define GG_A750_R_RB_STENCIL_WRITE_MASK    0x8889u
#define GG_A750_R_RB_SAMPLE_COUNTER_CNTL   0x8891u
#define GG_A750_R_RB_LRZ_CNTL              0x8898u
#define GG_A750_R_RB_VP_ZCLAMP_MIN         0x88c0u /* 2 dwords: MIN, MAX */
#define GG_A750_R_RB_RESOLVE_WIN_OFFSET    0x88d4u
#define GG_A750_R_RB_CLEAR_TARGET          0x88e4u /* A7XX */
#define GG_A750_R_RB_VRS_CONFIG            0x88f4u
#define GG_A750_R_RB_BIN_FOVEAT            0x88f5u /* A7XX */
#define GG_A750_R_RB_COLOR_FLAG_BUF0       0x8903u /* 3 dwords: addr lo/hi, pitch */
#define GG_A750_R_RB_UNKNOWN_8E09          0x8e09u /* A7XX */

/* VPC (0x9101..0x960a) */
#define GG_A750_R_VPC_VS_CLIP_CULL_CNTL    0x9101u
#define GG_A750_R_VPC_VS_SIV_CNTL          0x9104u
#define GG_A750_R_VPC_RAST_STREAM_CNTL     0x9107u
#define GG_A750_R_VPC_RAST_CNTL            0x9108u
#define GG_A750_R_VPC_PC_CNTL              0x9109u /* A7XX */
#define GG_A750_R_VPC_STEREO_VIEWMASK      0x910bu /* A7XX */
#define GG_A750_R_VPC_STEREO_CNTL          0x910cu /* A7XX */
#define GG_A750_R_VPC_VARYING_INTERP_0     0x9200u
#define GG_A750_R_VPC_VARYING_REPLACE_0    0x9208u
#define GG_A750_R_VPC_VARYING_LM_DIS_0     0x9212u /* 4 dwords: 9212..9215 */
#define GG_A750_R_VPC_SO_MAPPING_WPTR      0x9216u
#define GG_A750_R_VPC_REPLACE_MODE_CNTL    0x9236u
#define GG_A750_R_VPC_ROTATION_CNTL        0x9300u
#define GG_A750_R_VPC_VS_CNTL              0x9301u
#define GG_A750_R_VPC_PS_CNTL              0x9304u
#define GG_A750_R_VPC_SO_CNTL              0x9305u
#define GG_A750_R_VPC_SO_OVERRIDE          0x9306u
#define GG_A750_R_VPC_PS_RAST_CNTL         0x9307u /* A7XX */
#define GG_A750_R_VPC_ATTR_BUF_GMEM_SIZE   0x9308u /* A7XX (FD750 0x20000) */
#define GG_A750_R_VPC_ATTR_BUF_GMEM_BASE   0x9309u /* A7XX (FD750 0x1e0000) */
#define GG_A750_R_VPC_VS_CLIP_CULL_V2      0x9311u
#define GG_A750_R_VPC_VS_SIV_CNTL_V2       0x9314u
#define GG_A750_R_VPC_RAST_STREAM_V2       0x9317u /* A7XX */
#define GG_A750_R_VPC_DBG_ECO_CNTL         0x9600u
#define GG_A750_R_VPC_LB_MODE_CNTL         0x9602u
#define GG_A750_R_VPC_FLATSHADE_MODE_CNTL  0x960au /* A7XX */

/* PC (0x9804..0x9e72) */
#define GG_A750_R_PC_MODE_CNTL             0x9804u
#define GG_A750_R_PC_PS_CNTL               0x9806u
#define GG_A750_R_PC_DGEN_SO_CNTL          0x9808u
#define GG_A750_R_PC_DGEN_RAST_CNTL        0x9809u /* A7XX */
#define GG_A750_R_PC_DGEN_SU_CONSERV_RAS   0x980au
#define GG_A750_R_PC_HS_BUFFER_SIZE        0x9885u /* A7XX */
#define GG_A750_R_PC_TF_BUFFER_SIZE        0x9886u /* A7XX */
#define GG_A750_R_PC_CNTL                  0x9b00u
#define GG_A750_R_PC_VS_CNTL               0x9b01u
#define GG_A750_R_PC_GS_CNTL               0x9b02u
#define GG_A750_R_PC_HS_CNTL               0x9b03u
#define GG_A750_R_PC_DS_CNTL               0x9b04u
#define GG_A750_R_PC_STEREO_CNTL           0x9b07u
#define GG_A750_R_PC_ATTR_BUF_GMEM_SIZE    0x9b09u /* A7XX (FD750 0x20000) */
#define GG_A750_R_PC_DBG_ECO_CNTL          0x9e00u
#define GG_A750_R_PC_UNKNOWN_9E24          0x9e24u /* A7XX */
#define GG_A750_R_PC_CTX_SW_GFX_PREEMPT    0x9e72u

/* VFD (0xa000..0xa600) */
#define GG_A750_R_VFD_CNTL_0               0xa000u /* 7 dwords: CNTL_0..CNTL_6 */
#define GG_A750_R_VFD_RENDER_MODE          0xa007u
#define GG_A750_R_VFD_STEREO_CNTL          0xa008u
#define GG_A750_R_VFD_MODE_CNTL            0xa009u
#define GG_A750_R_VFD_INDEX_OFFSET         0xa00eu /* 2 dwords: INDEX_OFF, INST_START */
#define GG_A750_R_VFD_VERTEX_BUFFER_0      0xa010u /* stride 4: BASElo/hi, SIZE, STRIDE */
#define GG_A750_R_VFD_FETCH_INSTR_0        0xa090u /* stride 2: INSTR, STEP_RATE */
#define GG_A750_R_VFD_DEST_CNTL_0          0xa0d0u /* stride 1 */
#define GG_A750_R_VFD_DBG_ECO_CNTL         0xa600u /* A7XX */

/* SP VS/HS/DS/GS/PS & TPL1 (0xa800..0xb309) */
#define GG_A750_R_SP_VS_CNTL_0             0xa800u
#define GG_A750_R_SP_VS_OUTPUT_CNTL        0xa802u
#define GG_A750_R_SP_VS_OUTPUT_0           0xa803u
#define GG_A750_R_SP_VS_VPC_DEST_0         0xa813u
#define GG_A750_R_SP_VS_PC_OFFSET          0xa81bu /* 3 dwords: PC_OFF, BASElo, BASEhi */
#define GG_A750_R_SP_VS_PVT_MEM_PARAM      0xa81eu /* 4 dwords: PARAM, BASElo/hi, SIZE */
#define GG_A750_R_SP_VS_CONFIG             0xa823u
#define GG_A750_R_SP_VS_INSTR_SIZE         0xa824u
#define GG_A750_R_SP_VS_PVT_STACK_OFF      0xa825u
#define GG_A750_R_SP_VS_CONST_CONFIG       0xa827u /* A7XX */
#define GG_A750_R_SP_VS_VGS_CNTL           0xa82du /* A7XX */
#define GG_A750_R_SP_HS_BASE               0xa834u /* 2 dwords */
#define GG_A750_R_SP_HS_CONFIG             0xa83bu
#define GG_A750_R_SP_HS_CONST_CONFIG       0xa83fu /* A7XX */
#define GG_A750_R_SP_DS_BASE               0xa85cu /* 2 dwords */
#define GG_A750_R_SP_DS_CONFIG             0xa863u
#define GG_A750_R_SP_DS_CONST_CONFIG       0xa867u /* A7XX */
#define GG_A750_R_SP_GS_BASE               0xa88du /* 2 dwords */
#define GG_A750_R_SP_GS_CONFIG             0xa894u
#define GG_A750_R_SP_GS_CONST_CONFIG       0xa898u /* A7XX */

#define GG_A750_R_SP_PS_CNTL_0             0xa980u
#define GG_A750_R_SP_PS_PC_OFFSET          0xa982u /* 3 dwords: PC_OFF, BASElo, BASEhi */
#define GG_A750_R_SP_PS_PVT_MEM_PARAM      0xa985u /* 4 dwords: PARAM, BASElo/hi, SIZE */
#define GG_A750_R_SP_BLEND_CNTL            0xa989u
#define GG_A750_R_SP_SRGB_CNTL             0xa98au
#define GG_A750_R_SP_PS_OUTPUT_MASK        0xa98bu
#define GG_A750_R_SP_PS_OUTPUT_CNTL        0xa98cu
#define GG_A750_R_SP_PS_MRT_CNTL           0xa98du
#define GG_A750_R_SP_PS_OUTPUT_0           0xa98eu
#define GG_A750_R_SP_PS_MRT_0              0xa996u
#define GG_A750_R_SP_PS_INIT_TEX_CNTL      0xa99eu
#define GG_A750_R_SP_PS_PVT_STACK_OFF      0xa9a9u
#define GG_A750_R_SP_RENDER_CNTL           0xa9aau /* A7XX */
#define GG_A750_R_SP_DITHER_CNTL           0xa9acu /* A7XX */
#define GG_A750_R_SP_VRS_CONFIG            0xa9adu /* A7XX */
#define GG_A750_R_SP_PS_CNTL_1             0xa9aeu /* A7XX */
#define GG_A750_R_SP_LB_PARAM_LIMIT        0xa9c7u /* A7XX */
#define GG_A750_R_SP_REG_PROG_ID_0         0xa9c8u /* 4 dwords: ID_0..ID_3 */
#define GG_A750_R_SP_PS_VGS_CNTL           0xaa01u /* A7XX */
#define GG_A750_R_SP_PS_OUT_CONST_CNTL     0xaa02u /* A7XX */
#define GG_A750_R_SP_PS_OUT_CONST_MASK     0xaa03u /* A7XX */
#define GG_A750_R_SP_PS_CONST_CONFIG       0xab03u /* A7XX */
#define GG_A750_R_SP_PS_CONFIG             0xab04u
#define GG_A750_R_SP_PS_INSTR_SIZE         0xab05u
#define GG_A750_R_TPL1_PS_ROTATION_CNTL    0xb182u
#define GG_A750_R_TPL1_PS_SWIZZLE_CNTL     0xb183u
#define GG_A750_R_TPL1_RAS_MSAA_CNTL       0xb300u
#define GG_A750_R_TPL1_DEST_MSAA_CNTL      0xb301u
#define GG_A750_R_TPL1_WINDOW_OFFSET       0xb307u
#define GG_A750_R_TPL1_MODE_CNTL           0xb309u
#define GG_A750_R_TPL1_BICUBIC_TABLE_0     0xb608u /* A7XX: [1..4] set in ring.h */

/* Exact FD750 (0x43051401) 3D static & pipeline register values */
#define GG_A750_VAL_UCHE_UNKNOWN_0E12      0x40000000u
#define GG_A750_VAL_PC_MODE_CNTL           0x00003f1fu
#define GG_A750_VAL_PC_DBG_ECO_CNTL        0x00100000u
#define GG_A750_VAL_PC_UNKNOWN_9E24        0x01585600u
#define GG_A750_VAL_VFD_DBG_ECO_CNTL       0x00008000u
#define GG_A750_VAL_VPC_DBG_ECO_CNTL       0x02000000u
#define GG_A750_VAL_VPC_ATTR_BUF_SIZE      0x00020000u /* FD750 sysmem 128 KiB */
#define GG_A750_VAL_VPC_ATTR_BUF_BASE      0x001e0000u /* 1.5 MiB depth + 384 KiB color */
#define GG_A750_VAL_PC_HS_BUF_SIZE         0x00020000u /* TU_TESS<A7XX>::PARAM_SIZE = 128 KiB */
#define GG_A750_VAL_PC_TF_BUF_SIZE         0x00002000u /* TU_TESS<A7XX>::FACTOR_SIZE = 8 KiB */
#define GG_A750_VAL_TPL1_MODE_CNTL         0x000000a2u /* ISAMMODE_GL(2) | CLAMP_RND(1<<5) | DEST_OVR(1<<7) */
#define GG_A750_VAL_RB_MODE_CNTL           0x00000010u
#define GG_A750_VAL_RB_BUFFER_CNTL_SYSMEM  0x000003ffu /* Z, S, RT0..RT7 all in SYSMEM */
#define GG_A750_VAL_GRAS_GB_MAX            0x0007fdffu /* horz=0x1ff | vert=0x1ff<<10 */
#define GG_A750_VAL_GRAS_CL_CNTL_3D        0x00000020u /* Z_CLAMP_ENABLE=1; clip+VP+persp ON */
#define GG_A750_VAL_GRAS_SC_CNTL           0x00000002u /* CCUSINGLECACHELINESIZE=2 */
#define GG_A750_VAL_POLYMODE_TRIANGLES     0x00000003u /* POLYMODE6_TRIANGLES */
#define GG_A750_VAL_DEST_MSAA_1X_DIS       0x00000004u /* MSAA_ONE(0) | MSAA_DISABLE(1<<2) */
#define GG_A750_VAL_STEREO_1VIEW           0x00000006u /* DISABLEMULTIPOS(1<<1) | VIEWS(1<<2) */
#define GG_A750_VAL_RB_MRT_CTRL_RGBA       0x00000780u /* COMPONENT_ENABLE = 0xf << 7 */
#define GG_A750_VAL_RB_BLEND_MASK_ALL      0xffff0000u /* SAMPLE_MASK = 0xffff << 16 */
#define GG_A750_VAL_FMT_RGBA32F            0x82u       /* FMT6_32_32_32_32_FLOAT */
/* VFD_FETCH_INSTR: IDX=0, INST=0, FMT=0x82<<20, SWAP=WZYX(0), UNK30=1<<30, FLOAT=1<<31 */
#define GG_A750_VAL_VFD_FETCH_POS          0xc8200000u /* offset=0 */
#define GG_A750_VAL_VFD_FETCH_COL          0xc8200200u /* offset=16 (16 << 5 = 0x200) */
/* SP_PS_INITIAL_TEX_LOAD_CNTL: CONSTSLOTID(0x1ff<<6) | CONSTSLOTID4COORD(0x1ff<<16) */
#define GG_A750_VAL_SP_PS_INIT_TEX_BASE    0x01ff7fc0u
#define GG_A750_VAL_SP_PS_INIT_TEX_NO_IJ   0x01ff7fc8u /* | IJ_WRITE_DISABLE (1<<3) */

/* ---- Additional Mesa ir3.xml Verified VS/FS Encoders (A750 / gpu_id=750) ---- */
/* cat1: mov.f32f32 rDst, rSrc (ir3-cat1.xml: mov-gpr, SRC_TYPE=f32(1), DST_TYPE=f32(1)) */
static inline uint64_t gg_a750_ir3_mov_f32_gpr(uint32_t dst_regid, uint32_t src_regid)
{
    return (UINT64_C(1) << 61) |
           (UINT64_C(1) << 50) | /* SRC_TYPE=f32 */
           (UINT64_C(1) << 46) | /* DST_TYPE=f32 */
           (GGU_CAST(uint64_t, dst_regid & 0xffu) << 32) |
           GGU_CAST(uint64_t, src_regid & 0xffu);
}

/* cat2: bary.f [(ei)]rDst, inloc_imm, rIJ (ir3-cat2.xml: opc=0x39, pos50=0, FULL=1) */
static inline uint64_t gg_a750_ir3_bary_f(uint32_t dst_regid, uint32_t inloc,
                                          uint32_t ij_regid, uint32_t ei,
                                          uint32_t post_nops)
{
    uint32_t s1 = gg_a750_ir3_ms_imm(GGU_CAST(int32_t, inloc & 0x7fu));
    uint32_t s2 = gg_a750_ir3_ms_gpr(ij_regid);
    return (UINT64_C(2) << 61) |
           (UINT64_C(0x39) << 53) | /* OPC=bary.f / flat.b */
           (UINT64_C(1) << 52) |    /* FULL=1 */
           (GGU_CAST(uint64_t, (post_nops >> 1) & 1u) << 51) |
           (GGU_CAST(uint64_t, ei & 1u) << 47) |
           (GGU_CAST(uint64_t, post_nops & 1u) << 43) |
           (GGU_CAST(uint64_t, dst_regid & 0xffu) << 32) |
           (GGU_CAST(uint64_t, s2) << 16) |
           GGU_CAST(uint64_t, s1);
}

/* ---- 4 Mesa-Verified A750 3D Shaders (padded to 16 instrs = 128 B, instrlen=1) ---- */
static inline int gg_a750_draw3d_build_vs_flat(uint32_t *out_dw, uint32_t cap_dw)
{
    uint32_t n = 0u, i;
    if (!out_dw || cap_dw < GG_A750_D3D_SHADER_DWORDS)
        return GGU_ERR_INVAL;
    /* Copy VFD pos r0.xyzw -> r1.xyzw (output via SP_VS_OUTPUT_REG[0]) */
    for (i = 0u; i < 4u; ++i)
        gg_a750_ir3_store_insn(out_dw, n++,
            gg_a750_ir3_mov_f32_gpr(gg_a750_ir3_regid(1u, i), gg_a750_ir3_regid(0u, i)));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_nop(2u, 0u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_end());
    for (i = n; i < GG_A750_D3D_SHADER_INSTRS_PADDED; ++i)
        gg_a750_ir3_store_insn(out_dw, i, 0u);
    return GGU_OK;
}

static inline int gg_a750_draw3d_build_fs_flat(uint32_t *out_dw, uint32_t cap_dw)
{
    uint32_t n = 0u, i;
    if (!out_dw || cap_dw < GG_A750_D3D_SHADER_DWORDS)
        return GGU_ERR_INVAL;
    /* Emit constant linear FP32 RGBA -> r0.xyzw -> RB UNORM8 = 0xff33aa55 */
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_mov_u32_imm(gg_a750_ir3_regid(0u, 0u), GG_A750_F32_FLAT_R));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_mov_u32_imm(gg_a750_ir3_regid(0u, 1u), GG_A750_F32_FLAT_G));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_mov_u32_imm(gg_a750_ir3_regid(0u, 2u), GG_A750_F32_FLAT_B));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_mov_u32_imm(gg_a750_ir3_regid(0u, 3u), GG_A750_F32_ONE));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_nop(2u, 0u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_end());
    for (i = n; i < GG_A750_D3D_SHADER_INSTRS_PADDED; ++i)
        gg_a750_ir3_store_insn(out_dw, i, 0u);
    return GGU_OK;
}

static inline int gg_a750_draw3d_build_vs_grad(uint32_t *out_dw, uint32_t cap_dw)
{
    uint32_t n = 0u, i;
    if (!out_dw || cap_dw < GG_A750_D3D_SHADER_DWORDS)
        return GGU_ERR_INVAL;
    /* Copy VFD pos r0.xyzw -> r2.xyzw (VPC loc 4..7) & color r1.xyzw -> r3.xyzw (VPC loc 0..3) */
    for (i = 0u; i < 4u; ++i)
        gg_a750_ir3_store_insn(out_dw, n++,
            gg_a750_ir3_mov_f32_gpr(gg_a750_ir3_regid(2u, i), gg_a750_ir3_regid(0u, i)));
    for (i = 0u; i < 4u; ++i)
        gg_a750_ir3_store_insn(out_dw, n++,
            gg_a750_ir3_mov_f32_gpr(gg_a750_ir3_regid(3u, i), gg_a750_ir3_regid(1u, i)));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_nop(2u, 0u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_end());
    for (i = n; i < GG_A750_D3D_SHADER_INSTRS_PADDED; ++i)
        gg_a750_ir3_store_insn(out_dw, i, 0u);
    return GGU_OK;
}

static inline int gg_a750_draw3d_build_fs_grad(uint32_t *out_dw, uint32_t cap_dw)
{
    uint32_t r0x = gg_a750_ir3_regid(0u, 0u);
    uint32_t n = 0u, i;
    if (!out_dw || cap_dw < GG_A750_D3D_SHADER_DWORDS)
        return GGU_ERR_INVAL;
    /* Interpolate VPC loc 0..3 (RGBA) using hardware-injected IJ_PERSP_PIXEL (r0.xy)
     * into r1.xyzw, setting (ei) on the final bary.f to release VPC varying LM. */
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_bary_f(gg_a750_ir3_regid(1u, 0u), 0u, r0x, 0u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_bary_f(gg_a750_ir3_regid(1u, 1u), 1u, r0x, 0u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_bary_f(gg_a750_ir3_regid(1u, 2u), 2u, r0x, 0u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_bary_f(gg_a750_ir3_regid(1u, 3u), 3u, r0x, 1u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_nop(2u, 0u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_end());
    for (i = n; i < GG_A750_D3D_SHADER_INSTRS_PADDED; ++i)
        gg_a750_ir3_store_insn(out_dw, i, 0u);
    return GGU_OK;
}

/* Populate 3-vertex RGB triangle VB: V0(8,8)=Red, V1(56,8)=Green, V2(8,55)=Blue */
static inline int gg_a750_draw3d_populate_vb(uint32_t *vb_dw, uint32_t cap_dw)
{
    static const uint32_t k_verts[24] = {
        /* V0: pos=(-0.75, -0.75, 0.5, 1.0) -> (8, 8), color=(1, 0, 0, 1) */
        GG_A750_F32_NEG_0_75, GG_A750_F32_NEG_0_75, GG_A750_F32_HALF, GG_A750_F32_ONE,
        GG_A750_F32_ONE,      GG_A750_F32_ZERO,     GG_A750_F32_ZERO, GG_A750_F32_ONE,
        /* V1: pos=(+0.75, -0.75, 0.5, 1.0) -> (56, 8), color=(0, 1, 0, 1) */
        GG_A750_F32_POS_0_75, GG_A750_F32_NEG_0_75, GG_A750_F32_HALF, GG_A750_F32_ONE,
        GG_A750_F32_ZERO,     GG_A750_F32_ONE,      GG_A750_F32_ZERO, GG_A750_F32_ONE,
        /* V2: pos=(-0.75, +0.71875, 0.5, 1.0) -> (8, 55), color=(0, 0, 1, 1) */
        GG_A750_F32_NEG_0_75, GG_A750_F32_POS_0_71875, GG_A750_F32_HALF, GG_A750_F32_ONE,
        GG_A750_F32_ZERO,     GG_A750_F32_ZERO,        GG_A750_F32_ONE,  GG_A750_F32_ONE
    };
    uint32_t i;
    if (!vb_dw || cap_dw < 24u)
        return GGU_ERR_INVAL;
    for (i = 0u; i < 24u; ++i)
        vb_dw[i] = k_verts[i];
    return GGU_OK;
}

/* ---- PM4 3D Packet Helpers ---- */
/* Emit CP_MEM_WRITE(bc_iova + (step-1)*4, 0xbc150000|step) when bc_iova != 0 */
static inline int gg_a750_draw3d_emit_bc(uint32_t *out, uint32_t cap, uint32_t *pos,
                                         uint64_t bc_iova, uint32_t step)
{
    uint64_t addr;
    if (bc_iova == 0u)
        return GGU_OK;
    if (step == 0u || step > GG_A750_D3D_BC_COUNT || (bc_iova & 3u) != 0u)
        return GGU_ERR_INVAL;
    addr = bc_iova + GGU_CAST(uint64_t, (step - 1u) * 4u);
    if (ggu_pm4_reserve(out, cap, pos, 4u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GGU_PM4_CP_MEM_WRITE, 3u);
    out[(*pos)++] = GGU_CAST(uint32_t, addr & 0xffffffffu);
    out[(*pos)++] = GGU_CAST(uint32_t, (addr >> 32) & 0xffffffffu);
    out[(*pos)++] = GG_A750_D3D_BC_TAG(step);
    return GGU_OK;
}

static inline uint32_t gg_a750_draw3d_read_bc_mask_vol(const volatile uint32_t *bc_words,
                                                       uint32_t *last_step_out,
                                                       uint32_t *last_val_out)
{
    uint32_t mask = 0u, last_step = 0u, last_val = 0u, i;
    if (bc_words) {
        for (i = 0u; i < GG_A750_D3D_BC_COUNT; ++i) {
            uint32_t v = bc_words[i];
            if (v == GG_A750_D3D_BC_TAG(i + 1u)) {
                mask |= (1u << i);
                last_step = i + 1u;
                last_val = v;
            }
        }
    }
    if (last_step_out)
        *last_step_out = last_step;
    if (last_val_out)
        *last_val_out = last_val;
    return mask;
}

static inline int gg_a750_draw3d_emit_draw(uint32_t *out, uint32_t cap, uint32_t *pos,
                                           uint32_t num_instances, uint32_t num_vertices)
{
    if (num_instances == 0u || num_vertices == 0u)
        return GGU_ERR_INVAL;
    if (ggu_pm4_reserve(out, cap, pos, 4u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GG_A750_PM4_CP_DRAW_INDX_OFFSET, 3u);
    out[(*pos)++] = GG_A750_PM4_DI_TRILIST_AUTO;
    out[(*pos)++] = num_instances;
    out[(*pos)++] = num_vertices;
    return GGU_OK;
}

/* Cold-start Adreno 750v2 (FD750) 3D direct-render static initialization preamble
 * matching Mesa tu_init_hw + tu6_init_static_regs + tu_init_hw_rp + emit_vpc_attr_buf.
 * Runs invalidations and shared non-ctx/ctx static registers under CP_SET_THREAD_BOTH
 * so BV and BR start coherent, then switches back to CP_SET_THREAD_BR (0x1, bit 27 clear)
 * for BR-only RB_UNKNOWN_8E09 without toggling CONCURRENT_BIN_DISABLE.
 * Optional `bc_iova != 0` emits CP_MEM_WRITE breadcrumbs 2..6 at suspect boundaries. */
static inline int gg_a750_draw3d_build_init_preamble_bc(uint32_t *out, uint32_t cap,
                                                        uint32_t *pos, uint64_t bc_iova)
{
    static const uint32_t zeros6[6] = { 0u, 0u, 0u, 0u, 0u, 0u };
    uint32_t i;
    int rc;

    if (!out || !pos)
        return GGU_ERR_INVAL;

    if (ggu_pm4_reserve(out, cap, pos, 2u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GG_A750_PM4_CP_THREAD_CONTROL, 1u);
    out[(*pos)++] = GG_A750_PM4_THREAD_BOTH;

    if ((rc = gg_a750_blit_emit_event7(out, cap, pos, GG_A750_EV_CCU_INVALIDATE_COLOR)) != GGU_OK ||
        (rc = gg_a750_blit_emit_event7(out, cap, pos, GG_A750_EV_CCU_INVALIDATE_DEPTH)) != GGU_OK ||
        (rc = gg_a750_blit_emit_event7(out, cap, pos, GG_A750_EV_LRZ_CACHE_INVALIDATE)) != GGU_OK ||
        (rc = gg_a750_blit_emit_event7(out, cap, pos, GG_A750_EV_CACHE_INVALIDATE7)) != GGU_OK ||
        (rc = ggu_pm4_emit_wait_for_idle(out, cap, pos)) != GGU_OK ||
        (rc = gg_a750_draw3d_emit_bc(out, cap, pos, bc_iova, 2u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_UPDATE_CNTL,
                                    GG_A750_VAL_SP_UPDATE_CNTL)) != GGU_OK ||
        (rc = ggu_pm4_emit_wait_for_idle(out, cap, pos)) != GGU_OK)
        return rc;

    /* FD750 (0x43051401) static non-context & context magic regs */
    if ((rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_CCU_CNTL, GG_A750_VAL_RB_CCU_CNTL)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_UCHE_CACHE_WAYS, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_UCHE_UNKNOWN_0E10, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_UCHE_UNKNOWN_0E11, GG_A750_VAL_UCHE_UNKNOWN_0E11)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_UCHE_UNKNOWN_0E12, GG_A750_VAL_UCHE_UNKNOWN_0E12)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_SP_UNKNOWN_0CE2, zeros6, 6u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_DBG_ECO_CNTL, GG_A750_VAL_SP_DBG_ECO_CNTL)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_CHICKEN_BITS, GG_A750_VAL_SP_CHICKEN_BITS)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_NC_MODE_CNTL_2, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_ISDB_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_CHICKEN_BITS_1, GG_A750_VAL_SP_CHICKEN_BITS_1)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_CHICKEN_BITS_2, GG_A750_VAL_SP_CHICKEN_BITS_2)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_CHICKEN_BITS_3, GG_A750_VAL_SP_CHICKEN_BITS_3)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PERFCTR_SHADER_MASK, GG_A750_VAL_SP_PERFCTR_SHADER_MASK)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_UNKNOWN_AE6A, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_HLSQ_TIMEOUT_THRESH_DP, GG_A750_VAL_SP_HLSQ_TIMEOUT_THRESH_DP)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_HLSQ_DBG_ECO_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_HLSQ_DBG_ECO_CNTL_1, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_UNKNOWN_A9A8, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_MODE_CNTL, GG_A750_VAL_SP_MODE_CNTL)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_UNKNOWN_AB01, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_HLSQ_MODE_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_GFX_USIZE, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_UNKNOWN_AB22, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_UNKNOWN_B310, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_PC_MODE_CNTL, GG_A750_VAL_PC_MODE_CNTL)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_PC_DBG_ECO_CNTL, GG_A750_VAL_PC_DBG_ECO_CNTL)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_PC_UNKNOWN_9E24, GG_A750_VAL_PC_UNKNOWN_9E24)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_PC_CTX_SW_GFX_PREEMPT, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_PC_HS_BUFFER_SIZE, GG_A750_VAL_PC_HS_BUF_SIZE)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_PC_TF_BUFFER_SIZE, GG_A750_VAL_PC_TF_BUF_SIZE)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VFD_DBG_ECO_CNTL, GG_A750_VAL_VFD_DBG_ECO_CNTL)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VFD_MODE_CNTL, 0x3u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VFD_RENDER_MODE, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_DBG_ECO_CNTL, GG_A750_VAL_VPC_DBG_ECO_CNTL)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_LB_MODE_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_FLATSHADE_MODE_CNTL, 1u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_REPLACE_MODE_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_ROTATION_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_SO_OVERRIDE, 1u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_SO_MAPPING_WPTR, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_SO_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_PC_DGEN_SO_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_UNKNOWN_CNTL, 0u)) != GGU_OK || /* VPC_MESH_CNTL (0x930a) */
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_ROTATION_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_DBG_ECO_CNTL, GG_A750_VAL_GRAS_DBG_ECO_CNTL)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_MODE_CNTL, 0x2u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_SC_SCR_SCISSOR_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_BIN_FOVEAT, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_RBP_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_LRZ_CNTL2, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_CCU_DBG_ECO_CNTL, GG_A750_VAL_RB_CCU_DBG_ECO_CNTL)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_DBG_ECO_CNTL, GG_A750_VAL_RB_DBG_ECO_CNTL)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_MODE_CNTL, GG_A750_VAL_RB_MODE_CNTL)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_UNKNOWN_8818, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_ALPHA_TEST_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_BIN_FOVEAT, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_TPL1_DBG_ECO_CNTL, GG_A750_VAL_TPL1_DBG_ECO_CNTL)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_TPL1_PS_ROTATION_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_TPL1_PS_SWIZZLE_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_TPL1_MODE_CNTL, GG_A750_VAL_TPL1_MODE_CNTL)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_TPL1_BICUBIC_TABLE_0, 0u)) != GGU_OK)
        return rc;

    /* Zero all 32 VFD vertex buffer sizes so no stale slot can fault SMMU */
    for (i = 0u; i < 32u; ++i) {
        rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VFD_VERTEX_BUFFER_0 + i * 4u + 2u, 0u);
        if (rc != GGU_OK)
            return rc;
    }

    /* FD750 sysmem CCU cache & VPC attribute buffer layout in 3 MiB GMEM */
    if ((rc = ggu_pm4_emit_wait_for_idle(out, cap, pos)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_CCU_CACHE_CNTL,
                                    GG_A750_VAL_RB_CCU_CACHE_SYSMEM)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_ATTR_BUF_GMEM_SIZE,
                                    GG_A750_VAL_VPC_ATTR_BUF_SIZE)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_ATTR_BUF_GMEM_BASE,
                                    GG_A750_VAL_VPC_ATTR_BUF_BASE)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_PC_ATTR_BUF_GMEM_SIZE,
                                    GG_A750_VAL_VPC_ATTR_BUF_SIZE)) != GGU_OK ||
        (rc = ggu_pm4_emit_wait_for_idle(out, cap, pos)) != GGU_OK ||
        (rc = gg_a750_draw3d_emit_bc(out, cap, pos, bc_iova, 3u)) != GGU_OK)
        return rc;

    /* Disable all draw state groups, set BV/BR offset, switch back to CP_SET_THREAD_BR
     * (keeping CONCURRENT_BIN_DISABLE bit 27 = 0 so SQE does not trigger an implicit
     * skipsaverestore sync with no BIN_PREAMBLE CP_SET_AMBLE — Wave 15C live pinpoint),
     * and program BR-only RB_UNKNOWN_8E09=0x7 (tu_cmd_buffer.cc:2489-2495,2699-2711). */
    if (ggu_pm4_reserve(out, cap, pos, 4u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GG_A750_PM4_CP_SET_DRAW_STATE, 3u);
    out[(*pos)++] = GG_A750_PM4_SDS_DISABLE_ALL;
    out[(*pos)++] = 0u;
    out[(*pos)++] = 0u;
    if ((rc = gg_a750_draw3d_emit_bc(out, cap, pos, bc_iova, 4u)) != GGU_OK)
        return rc;
    if (ggu_pm4_reserve(out, cap, pos, 3u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GG_A750_PM4_CP_BV_BR_COUNT_OPS, 2u);
    out[(*pos)++] = GG_A750_PM4_PIPE_SET_BR_OFFSET;
    out[(*pos)++] = 1u;
    if ((rc = gg_a750_draw3d_emit_bc(out, cap, pos, bc_iova, 5u)) != GGU_OK)
        return rc;
    if (ggu_pm4_reserve(out, cap, pos, 2u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GG_A750_PM4_CP_THREAD_CONTROL, 1u);
    out[(*pos)++] = GG_A750_PM4_THREAD_BR;
    if ((rc = gg_a750_draw3d_emit_bc(out, cap, pos, bc_iova, 6u)) != GGU_OK)
        return rc;

    if ((rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_UNKNOWN_8E09, 0x7u)) != GGU_OK)
        return rc;

    return GGU_OK;
}

static inline int gg_a750_draw3d_build_init_preamble(uint32_t *out, uint32_t cap, uint32_t *pos)
{
    return gg_a750_draw3d_build_init_preamble_bc(out, cap, pos, 0u);
}

/* Build complete Adreno 750v2 Direct-Render (RM6_DIRECT_RENDER) 3D triangle IB1:
 *   1. 2D solid fill clear of 64x64 rt_iova to GG_A750_D3D_BG_COLOR + CCU/UCHE flush
 *   2. FD750 3D static init preamble (on first pass) + sysmem render target setup
 *   3. Full VFD + SP_VS + VPC + GRAS + SP_FS + RB_MRT0 pipeline programming
 *   4. CP_DRAW_INDX_OFFSET(DI_PT_TRILIST, AUTO_INDEX, 1 inst, 3 verts)
 *   5. CCU_CLEAN_COLOR + CCU_INVALIDATE_COLOR + CACHE_CLEAN + CACHE_INVALIDATE7 + WFI + WAIT_MEM_WRITES
 *
 * `enable_grad == 0`: Pass A (flat solid 3D triangle, 1 VFD attr, 0 varyings)
 * `enable_grad != 0`: Pass B (Gouraud RGB 3D triangle, 2 VFD attrs, 4 VPC varyings + bary.f (ei))
 * `bc_iova != 0`:     Emit 13 CP_MEM_WRITE breadcrumbs (0xbc150001..0xbc15000d) to bc_iova. */
static inline int gg_a750_draw3d_build_ib1_bc(uint32_t *out, uint32_t cap, uint32_t *pos,
                                              uint64_t vs_iova, uint64_t fs_iova,
                                              uint64_t vb_iova, uint64_t rt_iova,
                                              uint64_t bc_iova,
                                              int enable_grad, int emit_init)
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
    uint32_t prog_ids[4];
    uint32_t lm_dis[4];
    uint32_t attr_cnt, vs_cntl0, fs_cntl0, fs_cntl1, fs_init_tex, fs_out_reg0;
    uint32_t sp_vs_out_cnt, sp_vs_out0, sp_vs_vpc0, vpc_vs_cntl, pc_vs_cntl, vpc_ps_cntl;
    uint32_t gras_interp, rb_interp, ps_wave;
    int rc;

    if (!out || !pos || (vs_iova & 127u) != 0u || (fs_iova & 127u) != 0u ||
        (vb_iova & 15u) != 0u || (rt_iova & 63u) != 0u || (bc_iova & 3u) != 0u)
        return GGU_ERR_INVAL;

    /* Step 1: Hardware 2D clear of 64x64 RT to dark background 0xff101820 */
    rc = gg_a750_blit_build_solid_fill(out, cap, pos, rt_iova,
                                       GG_A750_D3D_WIDTH, GG_A750_D3D_HEIGHT,
                                       GG_A750_D3D_PITCH_BYTES,
                                       GG_A750_D3D_BG_COLOR, emit_init);
    if (rc != GGU_OK)
        return rc;
    if ((rc = gg_a750_draw3d_emit_bc(out, cap, pos, bc_iova, 1u)) != GGU_OK)
        return rc;

    /* Step 2: FD750 3D static init preamble (or clean cache invalidation) */
    if (emit_init) {
        rc = gg_a750_draw3d_build_init_preamble_bc(out, cap, pos, bc_iova);
        if (rc != GGU_OK)
            return rc;
    } else {
        if ((rc = gg_a750_blit_emit_event7(out, cap, pos, GG_A750_EV_CCU_INVALIDATE_COLOR)) != GGU_OK ||
            (rc = gg_a750_blit_emit_event7(out, cap, pos, GG_A750_EV_CACHE_INVALIDATE7)) != GGU_OK ||
            (rc = ggu_pm4_emit_wait_for_idle(out, cap, pos)) != GGU_OK)
            return rc;
    }

    /* Step 3: Sysmem Direct-Render mode, window scissor, viewport, MRT0 */
    scissor_64[0] = 0u; /* TL (0, 0) */
    scissor_64[1] = (GG_A750_D3D_WIDTH - 1u) | ((GG_A750_D3D_HEIGHT - 1u) << 16);

    vp_regs[0] = GG_A750_F32_32;   /* XOFFSET = 32.0f */
    vp_regs[1] = GG_A750_F32_32;   /* XSCALE  = 32.0f */
    vp_regs[2] = GG_A750_F32_32;   /* YOFFSET = 32.0f */
    vp_regs[3] = GG_A750_F32_32;   /* YSCALE  = 32.0f */
    vp_regs[4] = GG_A750_F32_ZERO; /* ZOFFSET = 0.0f */
    vp_regs[5] = GG_A750_F32_ONE;  /* ZSCALE  = 1.0f */

    zclamp[0] = GG_A750_F32_ZERO;
    zclamp[1] = GG_A750_F32_ONE;

    mrt0[0] = GG_A750_VAL_RB_MRT_CTRL_RGBA; /* CONTROL: RGBA write, no blend */
    mrt0[1] = 0u;                           /* BLEND_CONTROL */
    mrt0[2] = GG_A750_FMT_8_8_8_8_UNORM;    /* BUF_INFO: RGBA8_UNORM, LINEAR, WZYX */
    mrt0[3] = GG_A750_D3D_PITCH_BYTES >> 6; /* PITCH (shr=6) = 4 */
    mrt0[4] = 0u;                           /* ARRAY_PITCH */
    mrt0[5] = GGU_CAST(uint32_t, rt_iova & 0xffffffffu);
    mrt0[6] = GGU_CAST(uint32_t, (rt_iova >> 32) & 0xffffffffu);
    mrt0[7] = 0u;                           /* BASE_GMEM */

    if ((rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_SC_BIN_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_BUFFER_CNTL,
                                    GG_A750_VAL_RB_BUFFER_CNTL_SYSMEM)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_CLEAR_TARGET, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_marker(out, cap, pos, GG_A750_PM4_RM6_DIRECT_RENDER)) != GGU_OK ||
        (rc = gg_a750_draw3d_emit_bc(out, cap, pos, bc_iova, 7u)) != GGU_OK)
        return rc;

    /* Match Mesa tu6_sysmem_render_begin (tu_cmd_buffer.cc:3544-3556):
     * RM6_DIRECT_RENDER -> CP_SKIP_IB2_GLOBAL(0) -> CP_SET_VIS_OVERRIDE(1) -> CP_SET_MODE(0). */
    if (ggu_pm4_reserve(out, cap, pos, 2u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GG_A750_PM4_CP_SKIP_IB2_GLOBAL, 1u);
    out[(*pos)++] = 0u;
    if ((rc = gg_a750_draw3d_emit_bc(out, cap, pos, bc_iova, 8u)) != GGU_OK)
        return rc;
    if (ggu_pm4_reserve(out, cap, pos, 2u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GG_A750_PM4_CP_SET_VIS_OVERRIDE, 1u);
    out[(*pos)++] = 1u;
    if ((rc = gg_a750_draw3d_emit_bc(out, cap, pos, bc_iova, 9u)) != GGU_OK)
        return rc;
    if (ggu_pm4_reserve(out, cap, pos, 2u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GG_A750_PM4_CP_SET_MODE, 1u);
    out[(*pos)++] = 0u;
    if ((rc = gg_a750_draw3d_emit_bc(out, cap, pos, bc_iova, 10u)) != GGU_OK)
        return rc;

    if ((rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_WINDOW_OFFSET, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_RESOLVE_WIN_OFFSET, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_WINDOW_OFFSET, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_TPL1_WINDOW_OFFSET, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_TPL1_A2D_WINDOW_OFFSET, 0u)) != GGU_OK ||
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

    /* Step 4: VFD Vertex Buffer 0 + Attribute Fetch/Decode/Dest */
    attr_cnt = enable_grad ? 2u : 1u;
    vb0[0] = GGU_CAST(uint32_t, vb_iova & 0xffffffffu);
    vb0[1] = GGU_CAST(uint32_t, (vb_iova >> 32) & 0xffffffffu);
    vb0[2] = GG_A750_D3D_VB_BYTES;
    vb0[3] = GG_A750_D3D_VERTEX_STRIDE;

    vfd_fetch[0] = GG_A750_VAL_VFD_FETCH_POS;
    vfd_fetch[1] = 0u; /* STEP_RATE = 0 */
    vfd_fetch[2] = GG_A750_VAL_VFD_FETCH_COL;
    vfd_fetch[3] = 0u;

    vfd_dest[0] = 0x0000000fu | (gg_a750_ir3_regid(0u, 0u) << 4); /* r0.xyzw */
    vfd_dest[1] = 0x0000000fu | (gg_a750_ir3_regid(1u, 0u) << 4); /* r1.xyzw */

    vfd_cntl[0] = attr_cnt | (attr_cnt << 8); /* FETCH_CNT | DECODE_CNT */
    vfd_cntl[1] = 0xfcfcfcfcu;                /* no vtx/inst/prim/view sysvals */
    vfd_cntl[2] = 0x0000fcfcu;
    vfd_cntl[3] = 0xfcfcfcfcu;
    vfd_cntl[4] = 0x000000fcu;
    vfd_cntl[5] = 0x0000fcfcu;
    vfd_cntl[6] = 0x00000000u;

    if ((rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_VFD_INDEX_OFFSET, zeros2, 2u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_VFD_VERTEX_BUFFER_0, vb0, 4u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_VFD_FETCH_INSTR_0, vfd_fetch, attr_cnt * 2u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_VFD_DEST_CNTL_0, vfd_dest, attr_cnt)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_VFD_CNTL_0, vfd_cntl, 7u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VFD_STEREO_CNTL, GG_A750_VAL_STEREO_1VIEW)) != GGU_OK)
        return rc;

    /* Step 5: SP VS / HS(off) / DS(off) / GS(off) / PS Shader Stage Configuration */
    vs_pc_base[0] = 0u;
    vs_pc_base[1] = GGU_CAST(uint32_t, vs_iova & 0xffffffffu);
    vs_pc_base[2] = GGU_CAST(uint32_t, (vs_iova >> 32) & 0xffffffffu);

    fs_pc_base[0] = 0u;
    fs_pc_base[1] = GGU_CAST(uint32_t, fs_iova & 0xffffffffu);
    fs_pc_base[2] = GGU_CAST(uint32_t, (fs_iova >> 32) & 0xffffffffu);

    /* SP_VS_CNTL_0: FULLREG=2(flat)/4(grad) << 7 | MERGEDREGS(1<<20) */
    vs_cntl0 = ((enable_grad ? 4u : 2u) << 7) | (1u << 20);
    /* SP_PS_CNTL_0: FULLREG=1(flat)/2(grad) << 7 | VARYING<<22 | INOUTOVERLAP(1<<24) | MERGEDREGS(1u<<31) */
    fs_cntl0 = ((enable_grad ? 2u : 1u) << 7) | (enable_grad ? (1u << 22) : 0u) |
               (1u << 24) | (1u << 31);
    /* SP_PS_CNTL_1: SYSVAL_REGS_COUNT=0(flat)/2(grad) | DEFER_WAVE_ALLOC_DIS(1<<8) | EVICT_BUF_MODE(1<<9) */
    fs_cntl1 = (enable_grad ? 2u : 0u) | (1u << 8) | (1u << 9);
    fs_init_tex = enable_grad ? GG_A750_VAL_SP_PS_INIT_TEX_BASE : GG_A750_VAL_SP_PS_INIT_TEX_NO_IJ;
    fs_out_reg0 = enable_grad ? gg_a750_ir3_regid(1u, 0u) : gg_a750_ir3_regid(0u, 0u);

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
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_CONFIG, 0x00000100u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_SP_HS_BASE, zeros2, 2u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_SP_DS_BASE, zeros2, 2u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_SP_GS_BASE, zeros2, 2u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_VS_CNTL_0, vs_cntl0)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_VS_INSTR_SIZE, GG_A750_D3D_SHADER_INSTRLEN)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_SP_VS_PC_OFFSET, vs_pc_base, 3u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_SP_VS_PVT_MEM_PARAM, zeros4, 4u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_VS_PVT_STACK_OFF, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_VS_VGS_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_CNTL_0, fs_cntl0)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_INSTR_SIZE, GG_A750_D3D_SHADER_INSTRLEN)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_SP_PS_PC_OFFSET, fs_pc_base, 3u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_SP_PS_PVT_MEM_PARAM, zeros4, 4u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_PVT_STACK_OFF, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_VGS_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_RENDER_CNTL, 0u)) != GGU_OK)
        return rc;

    /* Step 6: PC / VPC Linkage & Rasterization Control (tu6_emit_vpc + r3d_common) */
    if (enable_grad) {
        /* var[0]=color(r3.xyzw -> loc 0..3), var[1]=pos(r2.xyzw -> loc 4..7) */
        sp_vs_out_cnt = 2u;
        sp_vs_out0 = (gg_a750_ir3_regid(3u, 0u) | (0xfu << 8)) |
                     ((gg_a750_ir3_regid(2u, 0u) | (0xfu << 8)) << 16);
        sp_vs_vpc0 = 0u | (4u << 8);
        vpc_vs_cntl = 8u | (4u << 8) | (0xffu << 16);
        pc_vs_cntl = 8u;
        vpc_ps_cntl = 4u | (0xffu << 8) | (1u << 16) | (0xffu << 24);
        lm_dis[0] = 0xfffffff0u; /* enable varying components 0..3 */
        lm_dis[1] = 0xffffffffu;
        lm_dis[2] = 0xffffffffu;
        lm_dis[3] = 0xffffffffu;
        gras_interp = 0x1u;   /* IJ_PERSP_PIXEL */
        rb_interp = 0x401u;   /* IJ_PERSP_PIXEL | INTERP_EN */
        ps_wave = 0x2u;       /* THREAD64 | VARYINGS */
    } else {
        /* var[0]=pos(r1.xyzw -> loc 0..3), 0 varyings */
        sp_vs_out_cnt = 1u;
        sp_vs_out0 = gg_a750_ir3_regid(1u, 0u) | (0xfu << 8);
        sp_vs_vpc0 = 0u;
        vpc_vs_cntl = 4u | (0u << 8) | (0xffu << 16);
        pc_vs_cntl = 4u;
        vpc_ps_cntl = 0u | (0xffu << 8) | (0u << 16) | (0xffu << 24);
        lm_dis[0] = 0xffffffffu;
        lm_dis[1] = 0xffffffffu;
        lm_dis[2] = 0xffffffffu;
        lm_dis[3] = 0xffffffffu;
        gras_interp = 0u;
        rb_interp = 0u;
        ps_wave = 0u;
    }

    prog_ids[0] = 0xfcfcfcfcu;
    prog_ids[1] = enable_grad ? 0xfcfcfc00u : 0xfcfcfcfcu; /* IJ_PERSP_PIXEL = r0.x */
    prog_ids[2] = 0xfcfcfcfcu;
    prog_ids[3] = 0x0000fcfcu;

    if ((rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_PC_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_PC_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_PC_STEREO_CNTL, GG_A750_VAL_STEREO_1VIEW)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_STEREO_CNTL, GG_A750_VAL_STEREO_1VIEW)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_VPC_STEREO_VIEWMASK, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_VS_OUTPUT_CNTL, sp_vs_out_cnt)) != GGU_OK ||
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

    /* Step 7: FS Inputs / Outputs / Depth-Stencil-LRZ Off / MSAA 1x / MRT0 */
    if ((rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_INIT_TEX_CNTL, fs_init_tex)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_LB_PARAM_LIMIT, 0x7u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_SP_REG_PROG_ID_0, prog_ids, 4u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_CNTL_1, fs_cntl1)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_WAVE_CNTL, ps_wave)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_CL_INTERP_CNTL, gras_interp)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_INTERP_CNTL, rb_interp)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_PS_INPUT_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_PS_SAMPLEFREQ_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_LRZ_PS_INPUT_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_GRAS_LRZ_PS_SAMPFREQ, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_OUTPUT_CNTL, 0xfcfcfc00u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_OUTPUT_0, fs_out_reg0)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_OUTPUT_MASK, 0xfu)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_OUT_CONST_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_OUT_CONST_MASK, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_PS_OUTPUT_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_PS_OUTPUT_MASK, 0xfu)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_MRT_CNTL, 1u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_PS_MRT_CNTL, 1u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_MRT_0, GG_A750_FMT_8_8_8_8_UNORM)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_BLEND_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_RB_BLEND_CNTL, GG_A750_VAL_RB_BLEND_MASK_ALL)) != GGU_OK ||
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

    /* Step 8: Trigger 3D Triangle Draw & Flush CCU -> UCHE -> DRAM */
    if ((rc = gg_a750_draw3d_emit_bc(out, cap, pos, bc_iova, 11u)) != GGU_OK ||
        (rc = gg_a750_draw3d_emit_draw(out, cap, pos, 1u, GG_A750_D3D_VERTEX_COUNT)) != GGU_OK ||
        (rc = gg_a750_draw3d_emit_bc(out, cap, pos, bc_iova, 12u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_flush_ccu_uche(out, cap, pos)) != GGU_OK ||
        (rc = gg_a750_draw3d_emit_bc(out, cap, pos, bc_iova, 13u)) != GGU_OK)
        return rc;

    return GGU_OK;
}

static inline int gg_a750_draw3d_build_ib1(uint32_t *out, uint32_t cap, uint32_t *pos,
                                           uint64_t vs_iova, uint64_t fs_iova,
                                           uint64_t vb_iova, uint64_t rt_iova,
                                           int enable_grad, int emit_init)
{
    return gg_a750_draw3d_build_ib1_bc(out, cap, pos, vs_iova, fs_iova, vb_iova,
                                       rt_iova, 0u, enable_grad, emit_init);
}

/* ---- Pure-Integer Triangle Coverage & Verification Helpers (FP_ARITH == 0) ---- */
/* Right triangle V0(8,8)-V1(56,8)-V2(8,55) evaluated at pixel center (px+0.5, py+0.5).
 * Returns 1 if strictly inside, 0 if strictly outside (edge value is always odd != 0). */
static inline int gg_a750_draw3d_pixel_inside(uint32_t px, uint32_t py)
{
    int32_t dx2, dy2;
    if (px < 8u || py < 8u)
        return 0;
    dx2 = GGU_CAST(int32_t, 2u * px) - 15; /* 2*(px + 0.5 - 8) >= 1 */
    dy2 = GGU_CAST(int32_t, 2u * py) - 15; /* 2*(py + 0.5 - 8) >= 1 */
    return (47 * dx2 + 48 * dy2) < 4512 ? 1 : 0; /* 2 * 47 * 48 = 4512 */
}

/* Pure-integer rounded Gouraud RGB expected pixel at interior (px, py) */
static inline uint32_t gg_a750_draw3d_grad_expected(uint32_t px, uint32_t py)
{
    uint32_t dx2 = 2u * px - 15u; /* 2*(cx - 8) in [1..95] */
    uint32_t dy2 = 2u * py - 15u; /* 2*(cy - 8) in [1..93] */
    uint32_t g = (dx2 * 255u + 48u) / 96u;
    uint32_t b = (dy2 * 255u + 47u) / 94u;
    uint32_t r = (g + b < 255u) ? (255u - g - b) : 0u;
    if (g > 255u)
        g = 255u;
    if (b > 255u)
        b = 255u;
    return 0xff000000u | (b << 16) | (g << 8) | r;
}

static inline uint32_t gg_a750_draw3d_u8_absdiff(uint32_t a, uint32_t b)
{
    return a >= b ? (a - b) : (b - a);
}

/* Verify Pass A (flat 3D triangle): exact 1128 interior pixels == 0xff33aa55,
 * exact 2968 exterior pixels == 0xff101820, exact 0 mismatches, exact CRC32. */
static inline int gg_a750_draw3d_verify_flat_vol(const volatile uint32_t *rt,
                                                 uint32_t *lit_out,
                                                 uint32_t *in_mis_out,
                                                 uint32_t *bg_mis_out,
                                                 uint32_t *crc_out)
{
    uint32_t lit = 0u, in_mis = 0u, bg_mis = 0u, px, py;
    for (py = 0u; py < GG_A750_D3D_HEIGHT; ++py) {
        for (px = 0u; px < GG_A750_D3D_WIDTH; ++px) {
            uint32_t v = rt[py * GG_A750_D3D_WIDTH + px];
            if (gg_a750_draw3d_pixel_inside(px, py)) {
                if (v == GG_A750_D3D_FLAT_COLOR)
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
        *crc_out = gg_a750_blit_crc32_vol(rt, GG_A750_D3D_PIXELS);
    return (lit == GG_A750_D3D_EXPECTED_LIT_PX && in_mis == 0u && bg_mis == 0u) ? 1 : 0;
}

/* Verify Pass B (Gouraud RGB 3D triangle): exact exterior background, every
 * interior pixel within +/-2 LSBs of exact barycentric RGB + exact A=0xff,
 * and all 4 color landmarks (Red V0, Green V1, Blue V2, balanced centroid). */
static inline int gg_a750_draw3d_verify_grad_vol(const volatile uint32_t *rt,
                                                 uint32_t *lit_out,
                                                 uint32_t *mis_out,
                                                 uint32_t *bg_mis_out,
                                                 uint32_t *crc_out)
{
    uint32_t lit = 0u, mis = 0u, bg_mis = 0u, px, py;
    uint32_t rv, gv, bv, cen;
    int landmarks_ok;

    for (py = 0u; py < GG_A750_D3D_HEIGHT; ++py) {
        for (px = 0u; px < GG_A750_D3D_WIDTH; ++px) {
            uint32_t v = rt[py * GG_A750_D3D_WIDTH + px];
            if (gg_a750_draw3d_pixel_inside(px, py)) {
                uint32_t exp = gg_a750_draw3d_grad_expected(px, py);
                uint32_t dr = gg_a750_draw3d_u8_absdiff(v & 0xffu, exp & 0xffu);
                uint32_t dg = gg_a750_draw3d_u8_absdiff((v >> 8) & 0xffu, (exp >> 8) & 0xffu);
                uint32_t db = gg_a750_draw3d_u8_absdiff((v >> 16) & 0xffu, (exp >> 16) & 0xffu);
                uint32_t a = (v >> 24) & 0xffu;
                if (v != GG_A750_D3D_BG_COLOR)
                    lit++;
                if (dr > GG_A750_D3D_GRAD_TOLERANCE || dg > GG_A750_D3D_GRAD_TOLERANCE ||
                    db > GG_A750_D3D_GRAD_TOLERANCE || a != 0xffu)
                    mis++;
            } else {
                if (v != GG_A750_D3D_BG_COLOR)
                    bg_mis++;
            }
        }
    }

    rv = rt[GG_A750_D3D_SAMPLE_RV_Y * GG_A750_D3D_WIDTH + GG_A750_D3D_SAMPLE_RV_X];
    gv = rt[GG_A750_D3D_SAMPLE_GV_Y * GG_A750_D3D_WIDTH + GG_A750_D3D_SAMPLE_GV_X];
    bv = rt[GG_A750_D3D_SAMPLE_BV_Y * GG_A750_D3D_WIDTH + GG_A750_D3D_SAMPLE_BV_X];
    cen = rt[GG_A750_D3D_SAMPLE_CEN_Y * GG_A750_D3D_WIDTH + GG_A750_D3D_SAMPLE_CEN_X];

    landmarks_ok =
        ((rv & 0xffu) > 200u && ((rv >> 8) & 0xffu) < 40u && ((rv >> 16) & 0xffu) < 40u && (rv >> 24) == 0xffu) &&
        (((gv >> 8) & 0xffu) > 200u && (gv & 0xffu) < 40u && ((gv >> 16) & 0xffu) < 40u && (gv >> 24) == 0xffu) &&
        (((bv >> 16) & 0xffu) > 200u && (bv & 0xffu) < 40u && ((bv >> 8) & 0xffu) < 40u && (bv >> 24) == 0xffu) &&
        ((cen & 0xffu) >= 70u && (cen & 0xffu) <= 105u &&
         ((cen >> 8) & 0xffu) >= 70u && ((cen >> 8) & 0xffu) <= 105u &&
         ((cen >> 16) & 0xffu) >= 70u && ((cen >> 16) & 0xffu) <= 105u &&
         (cen >> 24) == 0xffu);

    if (lit_out)
        *lit_out = lit;
    if (mis_out)
        *mis_out = mis;
    if (bg_mis_out)
        *bg_mis_out = bg_mis;
    if (crc_out)
        *crc_out = gg_a750_blit_crc32_vol(rt, GG_A750_D3D_PIXELS);
    return (lit == GG_A750_D3D_EXPECTED_LIT_PX && mis == 0u && bg_mis == 0u && landmarks_ok) ? 1 : 0;
}

#endif /* GIULIA_GPU_A750_DRAW3D_H */
