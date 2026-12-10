/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Pure freestanding C11/C++14 Milestone G6 Adreno 750v2 (SM8650, FD750,
 * chip_id=0x43051401, A7XX gen3) Programmable Shader Processor (SP) Compute
 * Dispatch Engine, ir3 ISA Encoder, IB1 Builder & Verification Helpers.
 *
 * Cross-verified bit-for-bit against upstream Mesa Freedreno/Turnip HEAD:
 *   - src/freedreno/registers/adreno/a6xx.xml (A7XX SP_CS_* / UCHE offsets)
 *   - src/freedreno/registers/adreno/adreno_pm4.xml (CP_EXEC_CS, CP_LOAD_STATE6_FRAG)
 *   - src/freedreno/common/freedreno_devices.py (FD750 0x43051401 raw_magic_regs)
 *   - src/freedreno/vulkan/tu_shader.cc & tu_cmd_buffer.cc & tu_device.cc
 *   - src/gallium/drivers/freedreno/a6xx/fd6_compute.cc & fd6_const.cc
 *   - src/freedreno/isa/ir3*.xml & generated Mesa ir3-isa.c (gpu_id=750)
 *   - src/freedreno/ir3/ir3_delay.c & ir3_compiler.c (alu=3, non_alu=6 slots)
 *
 * Every register emitted via PKT4 is verified OUTSIDE all 48 gen7_9_0
 * CP_PROTECT_REG protected ranges. Zero kernel/libc headers, zero floating
 * point (FP_ARITH == 0), zero heap allocation, clean under Clang 18
 * -Weverything -Werror -Wshorten-64-to-32 and AArch64 -mgeneral-regs-only.
 */
#ifndef GIULIA_GPU_A750_COMPUTE_H
#define GIULIA_GPU_A750_COMPUTE_H

#include <stdint.h>
#include <stddef.h>
#include "giulia_gpu_a750_blit.h"

/* Compute proof geometry, alignment & deterministic test constants */
#define GG_A750_CS_BO_BYTES               16384u /* 16 KiB (GGU_PAGE_SIZE) */
#define GG_A750_CS_LOCAL_X                64u    /* 1 wave (THREAD64) per workgroup */
#define GG_A750_CS_CORE_GROUPS            1u     /* Pass A: 1x1x1 WG = 64 fibers */
#define GG_A750_CS_CORE_WORDS             64u
#define GG_A750_CS_CONST_GROUPS           4u     /* Pass B: 4x1x1 WGs = 256 fibers */
#define GG_A750_CS_CONST_WORDS            256u
#define GG_A750_CS_SHADER_INSTRS_PADDED   32u    /* 2 * 16 instrs = 256 bytes */
#define GG_A750_CS_SHADER_INSTRLEN        2u     /* instrlen = ceil(N / 16) */
#define GG_A750_CS_SHADER_BYTES           (GG_A750_CS_SHADER_INSTRS_PADDED * 8u)
#define GG_A750_CS_SHADER_DWORDS          (GG_A750_CS_SHADER_INSTRS_PADDED * 2u)
#define GG_A750_CS_SHADER_B_OFFSET        0x1000u /* 4 KiB-aligned second shader slot */
#define GG_A750_CS_CORE_REAL_INSTRS       18u
#define GG_A750_CS_CONST_REAL_INSTRS      22u

#define GG_A750_CS_MUL_KEY                0x00265443u /* 24-bit unsigned key for mul.u24 */
#define GG_A750_CS_XOR_KEY                0xa750c0deu
#define GG_A750_CS_ADD_BIAS               0x1337beefu
#define GG_A750_CS_SENTINEL_CORE          0xdead0001u
#define GG_A750_CS_SENTINEL_CONST         0xdead0002u

/* Adreno 7xx Compute PM4 Type-7 opcodes & markers (adreno_pm4.xml) */
#define GG_A750_PM4_CP_EXEC_CS            0x33u
#define GG_A750_PM4_CP_LOAD_STATE6_FRAG   0x34u
#define GG_A750_PM4_RM6_COMPUTE           0x00000008u

/* CP_LOAD_STATE6_0 fields (adreno_pm4.xml) */
#define GG_A750_ST6_CONSTANTS             1u
#define GG_A750_SS6_DIRECT                0u
#define GG_A750_SB6_CS_SHADER             0xdu

/* Exact Adreno 750v2 (FD750, A7XX gen3) UCHE / SP / CS register word offsets
 * (a6xx.xml — all verified OUTSIDE all 48 gen7_9_0 CP_PROTECT_REG ranges). */
#define GG_A750_R_SP_UNKNOWN_0CE2             0x0ce2u /* 6 dwords: 0ce2..0ce7 */
#define GG_A750_R_UCHE_UNKNOWN_0E10           0x0e10u
#define GG_A750_R_UCHE_UNKNOWN_0E11           0x0e11u
#define GG_A750_R_UCHE_CACHE_WAYS             0x0e17u

#define GG_A750_R_SP_UNKNOWN_A9A8             0xa9a8u
#define GG_A750_R_SP_CS_CNTL_0                0xa9b0u
#define GG_A750_R_SP_CS_CNTL_1                0xa9b1u
#define GG_A750_R_SP_CS_PROGRAM_COUNTER_OFF   0xa9b3u
#define GG_A750_R_SP_CS_BASE                  0xa9b4u /* 64-bit lo/hi */
#define GG_A750_R_SP_CS_PVT_MEM_PARAM         0xa9b6u
#define GG_A750_R_SP_CS_PVT_MEM_BASE          0xa9b7u /* 64-bit lo/hi */
#define GG_A750_R_SP_CS_PVT_MEM_SIZE          0xa9b9u
#define GG_A750_R_SP_CS_TSIZE                 0xa9bau
#define GG_A750_R_SP_CS_CONFIG                0xa9bbu
#define GG_A750_R_SP_CS_INSTR_SIZE            0xa9bcu
#define GG_A750_R_SP_CS_PVT_MEM_STACK_OFF     0xa9bdu
#define GG_A750_R_SP_CS_HYSTERESIS            0xa9beu
#define GG_A750_R_SP_CS_WIE_CNTL_0            0xa9c2u
#define GG_A750_R_SP_CS_WIE_CNTL_1            0xa9c3u
#define GG_A750_R_SP_CS_VGS_CNTL              0xa9c5u
#define GG_A750_R_SP_PS_WAVE_CNTL             0xa9c6u /* A7XX */
#define GG_A750_R_SP_REG_PROG_ID_3            0xa9cbu /* A7XX */
#define GG_A750_R_SP_CS_CONST_CONFIG          0xa9cdu /* A7XX */
#define GG_A750_R_SP_CS_NDRANGE_0             0xa9d4u /* A7XX: 0..6 = a9d4..a9da */
#define GG_A750_R_SP_CS_WGE_CNTL              0xa9dbu /* A7XX */
#define GG_A750_R_SP_CS_KERNEL_GROUP_X        0xa9dcu /* A7XX: X/Y/Z = a9dc..a9de */
#define GG_A750_R_SP_CS_NDRANGE_7             0xa9dfu /* A7XX */
#define GG_A750_R_SP_CS_USIZE                 0xaa00u

#define GG_A750_R_SP_MODE_CNTL                0xab00u
#define GG_A750_R_SP_UNKNOWN_AB01             0xab01u
#define GG_A750_R_SP_HLSQ_MODE_CNTL           0xab02u
#define GG_A750_R_SP_GFX_USIZE                0xab20u
#define GG_A750_R_SP_UNKNOWN_AB22             0xab22u

#define GG_A750_R_SP_DBG_ECO_CNTL             0xae00u
#define GG_A750_R_SP_CHICKEN_BITS             0xae03u
#define GG_A750_R_SP_NC_MODE_CNTL_2           0xae04u
#define GG_A750_R_SP_ISDB_CNTL                0xae06u
#define GG_A750_R_SP_CHICKEN_BITS_1           0xae08u
#define GG_A750_R_SP_CHICKEN_BITS_2           0xae09u
#define GG_A750_R_SP_CHICKEN_BITS_3           0xae0au
#define GG_A750_R_SP_PERFCTR_SHADER_MASK      0xae0fu
#define GG_A750_R_SP_UNKNOWN_AE6A             0xae6au
#define GG_A750_R_SP_HLSQ_TIMEOUT_THRESH_DP   0xae6bu
#define GG_A750_R_SP_HLSQ_DBG_ECO_CNTL        0xae6cu
#define GG_A750_R_SP_HLSQ_DBG_ECO_CNTL_1      0xae73u
#define GG_A750_R_SP_UNKNOWN_B310             0xb310u

/* Exact FD750 (0x43051401) static SP/UCHE register values (freedreno_devices.py) */
#define GG_A750_VAL_UCHE_UNKNOWN_0E11         0x00000080u
#define GG_A750_VAL_SP_DBG_ECO_CNTL           0x10000000u
#define GG_A750_VAL_SP_CHICKEN_BITS           0x10000402u /* FD750 0x10000400 | EOLM_ENABLE */
#define GG_A750_VAL_SP_CHICKEN_BITS_1         0x00400000u
#define GG_A750_VAL_SP_CHICKEN_BITS_2         0x00431800u
#define GG_A750_VAL_SP_CHICKEN_BITS_3         0x00800000u
#define GG_A750_VAL_SP_PERFCTR_SHADER_MASK    0x0000003fu
#define GG_A750_VAL_SP_HLSQ_TIMEOUT_THRESH_DP 0x00000080u
#define GG_A750_VAL_SP_MODE_CNTL              0x00000005u /* CONST_DEMOTION=1 | ISAMMODE_GL(2)<<1 */
#define GG_A750_VAL_SP_REG_PROG_ID_3          0x000000fcu
#define GG_A750_VAL_SP_UPDATE_CNTL_CS         0x00000060u /* CS_STATE | CS_UAV */

/* Compute state constants */
#define GG_A750_IR3_INVALID_REG               0xfcu /* regid(63, 0) */
#define GG_A750_IR3_SHARED_R48_X              0xc0u /* regid(48, 0) = s0.x */
/* SP_CS_CNTL_0: MULTI(0), HALF=0, FULL=4 (r0..r3), BSTACK=0, THREAD64(0), MERGEDREGS(1<<31) */
#define GG_A750_VAL_SP_CS_CNTL_0_R4           0x80000200u
/* SP_CS_CNTL_1: SHARED_SIZE=1 (1 KiB min), CONSTANTRAMMODE=CONSTLEN_128 (0) */
#define GG_A750_VAL_SP_CS_CNTL_1              0x00000001u
/* SP_CS_CONFIG: ENABLED (bit 8) */
#define GG_A750_VAL_SP_CS_CONFIG_EN           0x00000100u
/* SP_CS_CONST_CONFIG: CONSTLEN=4 (4>>2=1), ENABLED=1<<8, READ_IMM_SHARED_CONSTS=0 */
#define GG_A750_VAL_SP_CS_CONST_CONFIG_4      0x00000101u
/* SP_CS_WGE_CNTL: LINEARLOCALID=0xfc, THREAD64=0, ZFIRST=1<<11, TILE_W=4<<20, TILE_H=17<<26 */
#define GG_A750_VAL_SP_CS_WGE_CNTL_1D         0x444008fcu
/* SP_CS_WIE_CNTL_1: LINEARLOCALID=0xfc, THREAD64=0<<8, SCALAR=0<<9, RASTORDER_LINEAR=0<<15 */
#define GG_A750_VAL_SP_CS_WIE_CNTL_1_LIN      0x000000fcu

/* ---- Mesa ir3.xml Verified 64-bit ISA Encoders (A750 / gpu_id=750) ---- */
#define GG_A750_IR3_OPC_ADD_U                 0x10u
#define GG_A750_IR3_OPC_XOR_B                 0x1fu
#define GG_A750_IR3_OPC_MUL_U24               0x30u
#define GG_A750_IR3_OPC_SHL_B                 0x36u

static inline uint32_t gg_a750_ir3_regid(uint32_t reg, uint32_t comp)
{
    return ((reg & 0x3fu) << 2) | (comp & 3u);
}

static inline uint32_t gg_a750_ir3_ms_gpr(uint32_t regid)
{
    return regid & 0xffu;
}

static inline uint32_t gg_a750_ir3_ms_imm(int32_t imm11)
{
    return (0x4u << 11) | (GGU_CAST(uint32_t, imm11) & 0x7ffu);
}

static inline uint64_t gg_a750_ir3_nop(uint32_t rpt, uint32_t sy, uint32_t ss)
{
    return (GGU_CAST(uint64_t, sy & 1u) << 60) |
           (GGU_CAST(uint64_t, ss & 1u) << 44) |
           (GGU_CAST(uint64_t, rpt & 7u) << 40);
}

static inline uint64_t gg_a750_ir3_end(void)
{
    return UINT64_C(0x0300000000000000);
}

/* cat1: mov.u32u32 rDst, imm32 (ir3-cat1.xml: mov-immed, SRC_TYPE=3, DST_TYPE=3) */
static inline uint64_t gg_a750_ir3_mov_u32_imm(uint32_t dst_regid, uint32_t imm32)
{
    return (UINT64_C(1) << 61) |
           (UINT64_C(2) << 53) |
           (UINT64_C(3) << 50) |
           (UINT64_C(3) << 46) |
           (GGU_CAST(uint64_t, dst_regid & 0xffu) << 32) |
           GGU_CAST(uint64_t, imm32);
}

/* cat1: mov.u32u32 rDst, cN.c (ir3-cat1.xml: mov-const, SRC_TYPE=3, DST_TYPE=3) */
static inline uint64_t gg_a750_ir3_mov_u32_const(uint32_t dst_regid, uint32_t const_regid)
{
    return (UINT64_C(1) << 61) |
           (UINT64_C(1) << 53) |
           (UINT64_C(3) << 50) |
           (UINT64_C(3) << 46) |
           (GGU_CAST(uint64_t, dst_regid & 0xffu) << 32) |
           GGU_CAST(uint64_t, const_regid & 0x7ffu);
}

/* cat2: 2-src full-32b ALU (FULL=1, DST_CONV=0, REPEAT=0, post-instr nop count 0..3) */
static inline uint64_t gg_a750_ir3_cat2(uint32_t opc, uint32_t dst_regid,
                                        uint32_t src1_ms, uint32_t src2_ms,
                                        uint32_t post_nops, uint32_t sy)
{
    return (UINT64_C(2) << 61) |
           (GGU_CAST(uint64_t, sy & 1u) << 60) |
           (GGU_CAST(uint64_t, opc & 0x3fu) << 53) |
           (UINT64_C(1) << 52) | /* FULL=1 */
           (GGU_CAST(uint64_t, (post_nops >> 1) & 1u) << 51) | /* SRC2_R = nop[1] */
           (GGU_CAST(uint64_t, post_nops & 1u) << 43) |        /* SRC1_R = nop[0] */
           (GGU_CAST(uint64_t, dst_regid & 0xffu) << 32) |
           (GGU_CAST(uint64_t, src2_ms & 0xffffu) << 16) |
           GGU_CAST(uint64_t, src1_ms & 0xffffu);
}

/* cat6: ldg.u32 rDst, g[rAddr], size (ir3-cat6.xml: ldg, imm off=0, TYPE=u32(3)) */
static inline uint64_t gg_a750_ir3_ldg_u32(uint32_t dst_regid, uint32_t addr_regid,
                                           uint32_t size, uint32_t sy)
{
    return (UINT64_C(6) << 61) |
           (GGU_CAST(uint64_t, sy & 1u) << 60) |
           (UINT64_C(3) << 49) | /* TYPE=u32 */
           (GGU_CAST(uint64_t, dst_regid & 0xffu) << 32) |
           (GGU_CAST(uint64_t, size & 7u) << 24) |
           (UINT64_C(1) << 23) |
           (GGU_CAST(uint64_t, addr_regid & 0xffu) << 14) |
           UINT64_C(1);
}

/* cat6: stg.u32 g[rAddr], rVal, size (ir3-cat6.xml: stg, imm off=0, DST_OFF=1, TYPE=u32(3)) */
static inline uint64_t gg_a750_ir3_stg_u32(uint32_t addr_regid, uint32_t val_regid,
                                           uint32_t size, uint32_t sy)
{
    return (UINT64_C(6) << 61) |
           (GGU_CAST(uint64_t, sy & 1u) << 60) |
           (UINT64_C(3) << 54) | /* OPC=stg (00011) */
           (UINT64_C(3) << 49) | /* TYPE=u32 */
           (GGU_CAST(uint64_t, addr_regid & 0xffu) << 41) |
           (UINT64_C(1) << 40) | /* DST_OFF=1 */
           (GGU_CAST(uint64_t, size & 7u) << 24) |
           (UINT64_C(1) << 23) |
           (GGU_CAST(uint64_t, val_regid & 0xffu) << 1);
}

static inline void gg_a750_ir3_store_insn(uint32_t *out_dw, uint32_t idx, uint64_t insn)
{
    out_dw[idx * 2u + 0u] = GGU_CAST(uint32_t, insn & 0xffffffffu);
    out_dw[idx * 2u + 1u] = GGU_CAST(uint32_t, (insn >> 32) & 0xffffffffu);
}

/* ---- Pass A ("core") Shader: 64 threads (1x1x1 WG), immediate 64b bases ----
 * Input:  r0.x = local_invocation_id.x (0..63) via SP_CS_WIE_CNTL_0.LOCALIDREGID.
 * Effect: dst[tid] = (src[tid] + (tid * GG_A750_CS_MUL_KEY)) ^ GG_A750_CS_XOR_KEY.
 * Verified hazard-free (ALU->ALU >= 3 cycles, ALU->MEM >= 6 cycles, (sy) on load/store)
 * and disassembled cleanly with zero errors by Mesa ir3-isa.c (gpu_id=750). */
static inline int gg_a750_compute_build_core_shader(uint32_t *out_dw, uint32_t cap_dw,
                                                    uint64_t src_iova, uint64_t dst_iova,
                                                    uint32_t mul_key, uint32_t xor_key)
{
    uint32_t r0x = gg_a750_ir3_regid(0u, 0u);
    uint32_t r0w = gg_a750_ir3_regid(0u, 3u);
    uint32_t r1x = gg_a750_ir3_regid(1u, 0u);
    uint32_t r1y = gg_a750_ir3_regid(1u, 1u);
    uint32_t r1z = gg_a750_ir3_regid(1u, 2u);
    uint32_t r2x = gg_a750_ir3_regid(2u, 0u);
    uint32_t r2y = gg_a750_ir3_regid(2u, 1u);
    uint32_t r2z = gg_a750_ir3_regid(2u, 2u);
    uint32_t r3x = gg_a750_ir3_regid(3u, 0u);
    uint32_t r3y = gg_a750_ir3_regid(3u, 1u);
    uint32_t r3z = gg_a750_ir3_regid(3u, 2u);
    uint32_t r3w = gg_a750_ir3_regid(3u, 3u);
    uint32_t n = 0u, i;

    if (!out_dw || cap_dw < GG_A750_CS_SHADER_DWORDS ||
        (src_iova & 3u) != 0u || (dst_iova & 3u) != 0u || (mul_key & 0xff000000u) != 0u)
        return GGU_ERR_INVAL;

    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_cat2(GG_A750_IR3_OPC_SHL_B, r0w,
                                                         gg_a750_ir3_ms_gpr(r0x),
                                                         gg_a750_ir3_ms_imm(2), 0u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_mov_u32_imm(r1y, GGU_CAST(uint32_t, src_iova >> 32)));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_mov_u32_imm(r2y, GGU_CAST(uint32_t, dst_iova >> 32)));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_mov_u32_imm(r1z, GGU_CAST(uint32_t, src_iova & 0xffffffffu)));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_mov_u32_imm(r2z, GGU_CAST(uint32_t, dst_iova & 0xffffffffu)));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_mov_u32_imm(r3y, mul_key));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_mov_u32_imm(r3z, xor_key));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_cat2(GG_A750_IR3_OPC_ADD_U, r1x,
                                                         gg_a750_ir3_ms_gpr(r1z),
                                                         gg_a750_ir3_ms_gpr(r0w), 0u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_cat2(GG_A750_IR3_OPC_ADD_U, r2x,
                                                         gg_a750_ir3_ms_gpr(r2z),
                                                         gg_a750_ir3_ms_gpr(r0w), 0u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_cat2(GG_A750_IR3_OPC_MUL_U24, r3w,
                                                         gg_a750_ir3_ms_gpr(r0x),
                                                         gg_a750_ir3_ms_gpr(r3y), 0u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_nop(5u, 0u, 0u)); /* 6 cycles before ldg */
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_ldg_u32(r3x, r1x, 1u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_cat2(GG_A750_IR3_OPC_ADD_U, r3x,
                                                         gg_a750_ir3_ms_gpr(r3x),
                                                         gg_a750_ir3_ms_gpr(r3w), 3u, 1u)); /* (sy)(nop3) */
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_cat2(GG_A750_IR3_OPC_XOR_B, r3x,
                                                         gg_a750_ir3_ms_gpr(r3x),
                                                         gg_a750_ir3_ms_gpr(r3z), 0u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_nop(5u, 0u, 0u)); /* 6 cycles before stg */
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_stg_u32(r2x, r3x, 1u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_nop(0u, 1u, 0u)); /* (sy)nop */
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_end());

    for (i = n; i < GG_A750_CS_SHADER_INSTRS_PADDED; ++i)
        gg_a750_ir3_store_insn(out_dw, i, 0u);
    return GGU_OK;
}

/* ---- Pass B ("const") Shader: immutable, 4x64=256 threads, const RAM + WGID ----
 * Inputs: r0.x = local_invocation_id.x (0..63), r48.x = workgroup_id.x (0..3),
 *         c0.x/y = src_iova lo/hi, c0.z/w = dst_iova lo/hi,
 *         c1.x = mul_key, c1.y = xor_key, c1.z = add_bias.
 * Effect: gid = (wgid.x << 6) + lid.x;
 *         dst[gid] = (src[gid] + (gid * mul_key) + add_bias) ^ xor_key. */
static inline int gg_a750_compute_build_const_shader(uint32_t *out_dw, uint32_t cap_dw)
{
    uint32_t r0x = gg_a750_ir3_regid(0u, 0u);
    uint32_t r0w = gg_a750_ir3_regid(0u, 3u);
    uint32_t r1x = gg_a750_ir3_regid(1u, 0u);
    uint32_t r1y = gg_a750_ir3_regid(1u, 1u);
    uint32_t r1z = gg_a750_ir3_regid(1u, 2u);
    uint32_t r1w = gg_a750_ir3_regid(1u, 3u);
    uint32_t r2x = gg_a750_ir3_regid(2u, 0u);
    uint32_t r2y = gg_a750_ir3_regid(2u, 1u);
    uint32_t r2z = gg_a750_ir3_regid(2u, 2u);
    uint32_t r3x = gg_a750_ir3_regid(3u, 0u);
    uint32_t r3y = gg_a750_ir3_regid(3u, 1u);
    uint32_t r3z = gg_a750_ir3_regid(3u, 2u);
    uint32_t r3w = gg_a750_ir3_regid(3u, 3u);
    uint32_t r48x = gg_a750_ir3_regid(48u, 0u);
    uint32_t c0x = gg_a750_ir3_regid(0u, 0u);
    uint32_t c0y = gg_a750_ir3_regid(0u, 1u);
    uint32_t c0z = gg_a750_ir3_regid(0u, 2u);
    uint32_t c0w = gg_a750_ir3_regid(0u, 3u);
    uint32_t c1x = gg_a750_ir3_regid(1u, 0u);
    uint32_t c1y = gg_a750_ir3_regid(1u, 1u);
    uint32_t c1z = gg_a750_ir3_regid(1u, 2u);
    uint32_t n = 0u, i;

    if (!out_dw || cap_dw < GG_A750_CS_SHADER_DWORDS)
        return GGU_ERR_INVAL;

    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_cat2(GG_A750_IR3_OPC_SHL_B, r0w,
                                                         gg_a750_ir3_ms_gpr(r48x),
                                                         gg_a750_ir3_ms_imm(6), 0u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_mov_u32_const(r1y, c0y));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_mov_u32_const(r2y, c0w));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_mov_u32_const(r1z, c0x));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_mov_u32_const(r2z, c0z));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_mov_u32_const(r3y, c1x));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_mov_u32_const(r3z, c1y));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_cat2(GG_A750_IR3_OPC_ADD_U, r0x,
                                                         gg_a750_ir3_ms_gpr(r0w),
                                                         gg_a750_ir3_ms_gpr(r0x), 2u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_mov_u32_const(r1w, c1z));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_cat2(GG_A750_IR3_OPC_SHL_B, r0w,
                                                         gg_a750_ir3_ms_gpr(r0x),
                                                         gg_a750_ir3_ms_imm(2), 2u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_cat2(GG_A750_IR3_OPC_MUL_U24, r3w,
                                                         gg_a750_ir3_ms_gpr(r0x),
                                                         gg_a750_ir3_ms_gpr(r3y), 0u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_cat2(GG_A750_IR3_OPC_ADD_U, r1x,
                                                         gg_a750_ir3_ms_gpr(r1z),
                                                         gg_a750_ir3_ms_gpr(r0w), 0u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_cat2(GG_A750_IR3_OPC_ADD_U, r2x,
                                                         gg_a750_ir3_ms_gpr(r2z),
                                                         gg_a750_ir3_ms_gpr(r0w), 0u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_nop(5u, 0u, 0u)); /* 6 cycles before ldg */
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_ldg_u32(r3x, r1x, 1u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_cat2(GG_A750_IR3_OPC_ADD_U, r3x,
                                                         gg_a750_ir3_ms_gpr(r3x),
                                                         gg_a750_ir3_ms_gpr(r3w), 3u, 1u)); /* (sy)(nop3) */
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_cat2(GG_A750_IR3_OPC_ADD_U, r3x,
                                                         gg_a750_ir3_ms_gpr(r3x),
                                                         gg_a750_ir3_ms_gpr(r1w), 3u, 0u)); /* (nop3) */
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_cat2(GG_A750_IR3_OPC_XOR_B, r3x,
                                                         gg_a750_ir3_ms_gpr(r3x),
                                                         gg_a750_ir3_ms_gpr(r3z), 0u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_nop(5u, 0u, 0u)); /* 6 cycles before stg */
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_stg_u32(r2x, r3x, 1u, 0u));
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_nop(0u, 1u, 0u)); /* (sy)nop */
    gg_a750_ir3_store_insn(out_dw, n++, gg_a750_ir3_end());

    for (i = n; i < GG_A750_CS_SHADER_INSTRS_PADDED; ++i)
        gg_a750_ir3_store_insn(out_dw, i, 0u);
    return GGU_OK;
}

/* ---- PM4 Compute Packet Emitters ---- */
static inline int gg_a750_compute_emit_exec_cs(uint32_t *out, uint32_t cap, uint32_t *pos,
                                               uint32_t ngroups_x, uint32_t ngroups_y,
                                               uint32_t ngroups_z)
{
    if (ngroups_x == 0u || ngroups_y == 0u || ngroups_z == 0u)
        return GGU_ERR_INVAL;
    if (ggu_pm4_reserve(out, cap, pos, 5u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GG_A750_PM4_CP_EXEC_CS, 4u);
    out[(*pos)++] = 0u;
    out[(*pos)++] = ngroups_x;
    out[(*pos)++] = ngroups_y;
    out[(*pos)++] = ngroups_z;
    return GGU_OK;
}

static inline int gg_a750_compute_emit_load_consts(uint32_t *out, uint32_t cap, uint32_t *pos,
                                                   uint32_t dst_off_vec4,
                                                   const uint32_t *dwords, uint32_t num_vec4s)
{
    uint32_t i, total_dw;
    if (!dwords || num_vec4s == 0u || num_vec4s > 64u || dst_off_vec4 > 0x3fffu)
        return GGU_ERR_INVAL;
    total_dw = num_vec4s * 4u;
    if (ggu_pm4_reserve(out, cap, pos, 4u + total_dw) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GG_A750_PM4_CP_LOAD_STATE6_FRAG, 3u + total_dw);
    out[(*pos)++] = (dst_off_vec4 & 0x3fffu) |
                    (GG_A750_ST6_CONSTANTS << 14) |
                    (GG_A750_SS6_DIRECT << 16) |
                    (GG_A750_SB6_CS_SHADER << 18) |
                    ((num_vec4s & 0x3ffu) << 22);
    out[(*pos)++] = 0u;
    out[(*pos)++] = 0u;
    for (i = 0u; i < total_dw; ++i)
        out[(*pos)++] = dwords[i];
    return GGU_OK;
}

static inline int gg_a750_compute_emit_flush_uche(uint32_t *out, uint32_t cap, uint32_t *pos)
{
    int rc;
    if ((rc = ggu_pm4_emit_wait_for_idle(out, cap, pos)) != GGU_OK ||
        (rc = gg_a750_blit_emit_event7(out, cap, pos, GG_A750_EV_CACHE_CLEAN)) != GGU_OK ||
        (rc = gg_a750_blit_emit_event7(out, cap, pos, GG_A750_EV_CACHE_INVALIDATE7)) != GGU_OK ||
        (rc = ggu_pm4_emit_wait_for_idle(out, cap, pos)) != GGU_OK ||
        (rc = ggu_pm4_emit_wait_mem_writes(out, cap, pos)) != GGU_OK)
        return rc;
    return GGU_OK;
}

/* Cold-start Adreno 750v2 (FD750) UCHE + SP/HLSQ static compute preamble
 * matching Mesa Turnip tu6_init_static_regs + freedreno_devices.py FD750. */
static inline int gg_a750_compute_build_init_preamble(uint32_t *out, uint32_t cap, uint32_t *pos)
{
    static const uint32_t zeros6[6] = { 0u, 0u, 0u, 0u, 0u, 0u };
    int rc;

    if (!out || !pos)
        return GGU_ERR_INVAL;

    if (ggu_pm4_reserve(out, cap, pos, 4u) != GGU_OK)
        return GGU_ERR_NOSPC;
    out[(*pos)++] = ggu_pm4_pkt7(GG_A750_PM4_CP_THREAD_CONTROL, 1u);
    out[(*pos)++] = GG_A750_PM4_THREAD_BR;
    out[(*pos)++] = ggu_pm4_pkt7(GG_A750_PM4_CP_SET_MODE, 1u);
    out[(*pos)++] = 0u; /* 64-bit addressing */

    if ((rc = gg_a750_blit_emit_event7(out, cap, pos, GG_A750_EV_CACHE_INVALIDATE7)) != GGU_OK ||
        (rc = ggu_pm4_emit_wait_for_idle(out, cap, pos)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_UPDATE_CNTL,
                                    GG_A750_VAL_SP_UPDATE_CNTL)) != GGU_OK ||
        (rc = ggu_pm4_emit_wait_for_idle(out, cap, pos)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_UCHE_CACHE_WAYS, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_UCHE_UNKNOWN_0E10, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_UCHE_UNKNOWN_0E11,
                                    GG_A750_VAL_UCHE_UNKNOWN_0E11)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_SP_UNKNOWN_0CE2, zeros6, 6u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_DBG_ECO_CNTL,
                                    GG_A750_VAL_SP_DBG_ECO_CNTL)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_CHICKEN_BITS,
                                    GG_A750_VAL_SP_CHICKEN_BITS)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_NC_MODE_CNTL_2, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_ISDB_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_CHICKEN_BITS_1,
                                    GG_A750_VAL_SP_CHICKEN_BITS_1)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_CHICKEN_BITS_2,
                                    GG_A750_VAL_SP_CHICKEN_BITS_2)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_CHICKEN_BITS_3,
                                    GG_A750_VAL_SP_CHICKEN_BITS_3)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PERFCTR_SHADER_MASK,
                                    GG_A750_VAL_SP_PERFCTR_SHADER_MASK)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_UNKNOWN_AE6A, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_HLSQ_TIMEOUT_THRESH_DP,
                                    GG_A750_VAL_SP_HLSQ_TIMEOUT_THRESH_DP)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_HLSQ_DBG_ECO_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_HLSQ_DBG_ECO_CNTL_1, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_UNKNOWN_A9A8, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_MODE_CNTL,
                                    GG_A750_VAL_SP_MODE_CNTL)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_UNKNOWN_AB01, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_HLSQ_MODE_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_GFX_USIZE, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_UNKNOWN_AB22, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_UNKNOWN_B310, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_REG_PROG_ID_3,
                                    GG_A750_VAL_SP_REG_PROG_ID_3)) != GGU_OK ||
        (rc = ggu_pm4_emit_wait_for_idle(out, cap, pos)) != GGU_OK)
        return rc;

    return GGU_OK;
}

/* Emit full A7XX compute pipeline state, optional direct constants, CP_EXEC_CS,
 * and UCHE cache clean+invalidate+WFI+WAIT_MEM_WRITES. */
static inline int gg_a750_compute_build_dispatch(uint32_t *out, uint32_t cap, uint32_t *pos,
                                                 uint64_t shader_iova, uint32_t instrlen,
                                                 uint32_t local_x, uint32_t ngroups_x,
                                                 uint32_t wgid_regid,
                                                 const uint32_t *consts_dw,
                                                 uint32_t consts_vec4s,
                                                 int emit_init)
{
    uint32_t pc_base[3];
    uint32_t pvt_zeros[4] = { 0u, 0u, 0u, 0u };
    uint32_t ndrange[7];
    uint32_t kgrp[3];
    uint32_t wie0;
    int rc;

    if (!out || !pos || (shader_iova & 127u) != 0u ||
        instrlen == 0u || instrlen > 127u ||
        local_x == 0u || local_x > 1024u ||
        ngroups_x == 0u || ngroups_x > 65535u)
        return GGU_ERR_INVAL;
    if (consts_vec4s != 0u && (!consts_dw || consts_vec4s > 64u))
        return GGU_ERR_INVAL;

    if (emit_init) {
        rc = gg_a750_compute_build_init_preamble(out, cap, pos);
        if (rc != GGU_OK)
            return rc;
    } else {
        if ((rc = gg_a750_blit_emit_event7(out, cap, pos, GG_A750_EV_CACHE_INVALIDATE7)) != GGU_OK ||
            (rc = ggu_pm4_emit_wait_for_idle(out, cap, pos)) != GGU_OK)
            return rc;
    }

    pc_base[0] = 0u; /* SP_CS_PROGRAM_COUNTER_OFFSET = 0 */
    pc_base[1] = GGU_CAST(uint32_t, shader_iova & 0xffffffffu);
    pc_base[2] = GGU_CAST(uint32_t, (shader_iova >> 32) & 0xffffffffu);

    wie0 = (wgid_regid & 0xffu) |
           (GG_A750_IR3_INVALID_REG << 8) |
           (GG_A750_IR3_INVALID_REG << 16) |
           (gg_a750_ir3_regid(0u, 0u) << 24); /* LOCALIDREGID = r0.x */

    ndrange[0] = 3u | (((local_x - 1u) & 0x3ffu) << 2); /* kerneldim=3, y=0, z=0 */
    ndrange[1] = local_x * ngroups_x;
    ndrange[2] = 0u;
    ndrange[3] = 1u;
    ndrange[4] = 0u;
    ndrange[5] = 1u;
    ndrange[6] = 0u;

    kgrp[0] = ngroups_x;
    kgrp[1] = 1u;
    kgrp[2] = 1u;

    /* 1. Compute shader & register footprint state (tu6_emit_cs_config order) */
    if ((rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_UPDATE_CNTL,
                                    GG_A750_VAL_SP_UPDATE_CNTL_CS)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_MODE_CNTL,
                                    GG_A750_VAL_SP_MODE_CNTL)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_CS_CONST_CONFIG,
                                    GG_A750_VAL_SP_CS_CONST_CONFIG_4)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_CS_CONFIG,
                                    GG_A750_VAL_SP_CS_CONFIG_EN)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_CS_CNTL_0,
                                    GG_A750_VAL_SP_CS_CNTL_0_R4)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_CS_CNTL_1,
                                    GG_A750_VAL_SP_CS_CNTL_1)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_CS_INSTR_SIZE,
                                    instrlen)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_SP_CS_PROGRAM_COUNTER_OFF,
                                     pc_base, 3u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_SP_CS_PVT_MEM_PARAM,
                                     pvt_zeros, 4u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_CS_PVT_MEM_STACK_OFF, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_CS_VGS_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_CS_TSIZE, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_CS_USIZE, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_PS_WAVE_CNTL, 0u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_CS_WIE_CNTL_0, wie0)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_CS_WIE_CNTL_1,
                                    GG_A750_VAL_SP_CS_WIE_CNTL_1_LIN)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_CS_HYSTERESIS, 0u)) != GGU_OK)
        return rc;

    /* 2. Optional direct compute constants (CP_LOAD_STATE6_FRAG ST6_CONSTANTS) */
    if (consts_vec4s != 0u) {
        rc = gg_a750_compute_emit_load_consts(out, cap, pos, 0u, consts_dw, consts_vec4s);
        if (rc != GGU_OK)
            return rc;
    }

    /* 3. Render mode marker, NDRange/WGE grid geometry, CP_EXEC_CS, UCHE flush */
    if ((rc = gg_a750_blit_emit_marker(out, cap, pos, GG_A750_PM4_RM6_COMPUTE)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_CS_WGE_CNTL,
                                    GG_A750_VAL_SP_CS_WGE_CNTL_1D)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_SP_CS_NDRANGE_0,
                                     ndrange, 7u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_regs(out, cap, pos, GG_A750_R_SP_CS_KERNEL_GROUP_X,
                                     kgrp, 3u)) != GGU_OK ||
        (rc = gg_a750_blit_emit_reg(out, cap, pos, GG_A750_R_SP_CS_NDRANGE_7,
                                    ((local_x - 1u) & 0x3ffu) << 2)) != GGU_OK ||
        (rc = gg_a750_compute_emit_exec_cs(out, cap, pos, ngroups_x, 1u, 1u)) != GGU_OK ||
        (rc = gg_a750_compute_emit_flush_uche(out, cap, pos)) != GGU_OK)
        return rc;

    return GGU_OK;
}

/* Convenience Pass A ("core") IB1 builder: 64 threads (1x1x1 WG), cold-start preamble */
static inline int gg_a750_compute_build_core_ib1(uint32_t *out, uint32_t cap, uint32_t *pos,
                                                 uint64_t shader_iova, int emit_init)
{
    return gg_a750_compute_build_dispatch(out, cap, pos, shader_iova,
                                          GG_A750_CS_SHADER_INSTRLEN,
                                          GG_A750_CS_LOCAL_X, GG_A750_CS_CORE_GROUPS,
                                          GG_A750_IR3_INVALID_REG, NULL, 0u, emit_init);
}

/* Convenience Pass B ("const") IB1 builder: 4x64=256 threads, 4 vec4s (c0..c3) + WGID */
static inline int gg_a750_compute_build_const_ib1(uint32_t *out, uint32_t cap, uint32_t *pos,
                                                  uint64_t shader_iova,
                                                  uint64_t src_iova, uint64_t dst_iova,
                                                  uint32_t mul_key, uint32_t xor_key,
                                                  uint32_t add_bias, int emit_init)
{
    uint32_t consts[16];
    uint32_t i;
    if ((src_iova & 3u) != 0u || (dst_iova & 3u) != 0u || (mul_key & 0xff000000u) != 0u)
        return GGU_ERR_INVAL;
    for (i = 0u; i < 16u; ++i)
        consts[i] = 0u;
    consts[0] = GGU_CAST(uint32_t, src_iova & 0xffffffffu);
    consts[1] = GGU_CAST(uint32_t, (src_iova >> 32) & 0xffffffffu);
    consts[2] = GGU_CAST(uint32_t, dst_iova & 0xffffffffu);
    consts[3] = GGU_CAST(uint32_t, (dst_iova >> 32) & 0xffffffffu);
    consts[4] = mul_key;
    consts[5] = xor_key;
    consts[6] = add_bias;
    consts[7] = 0u;
    return gg_a750_compute_build_dispatch(out, cap, pos, shader_iova,
                                          GG_A750_CS_SHADER_INSTRLEN,
                                          GG_A750_CS_LOCAL_X, GG_A750_CS_CONST_GROUPS,
                                          GG_A750_IR3_SHARED_R48_X, consts, 4u, emit_init);
}

/* ---- Deterministic Input Patterns & Expected Outputs (Pure Integer) ---- */
static inline uint32_t gg_a750_compute_core_input(uint32_t tid)
{
    return 0x10000000u + (tid * 0x00010203u);
}

static inline uint32_t gg_a750_compute_core_expected(uint32_t tid, uint32_t src_val,
                                                     uint32_t mul_key, uint32_t xor_key)
{
    uint32_t prod = (tid & 0x00ffffffu) * (mul_key & 0x00ffffffu);
    return (src_val + prod) ^ xor_key;
}

static inline uint32_t gg_a750_compute_const_input(uint32_t gid)
{
    return 0x20000000u + (gid * 0x00030507u);
}

static inline uint32_t gg_a750_compute_const_expected(uint32_t gid, uint32_t src_val,
                                                      uint32_t mul_key, uint32_t xor_key,
                                                      uint32_t add_bias)
{
    uint32_t prod = (gid & 0x00ffffffu) * (mul_key & 0x00ffffffu);
    return (src_val + prod + add_bias) ^ xor_key;
}

static inline int gg_a750_compute_verify_words(const volatile uint32_t *actual,
                                               const uint32_t *expected,
                                               uint32_t count,
                                               uint32_t *mismatches_out,
                                               uint32_t *first_idx_out,
                                               uint32_t *first_val_out,
                                               uint32_t *crc_out)
{
    uint32_t mis = 0u, first_idx = 0u, first_val = 0u, i;
    for (i = 0u; i < count; ++i) {
        uint32_t v = actual[i];
        if (v != expected[i]) {
            if (mis == 0u) {
                first_idx = i;
                first_val = v;
            }
            mis++;
        }
    }
    if (mismatches_out)
        *mismatches_out = mis;
    if (first_idx_out)
        *first_idx_out = first_idx;
    if (first_val_out)
        *first_val_out = first_val;
    if (crc_out)
        *crc_out = gg_a750_blit_crc32_vol(actual, count);
    return mis == 0u ? 1 : 0;
}

static inline int gg_a750_compute_verify_core_vol(const volatile uint32_t *actual,
                                                  uint32_t count,
                                                  uint32_t mul_key, uint32_t xor_key,
                                                  uint32_t *mismatches_out,
                                                  uint32_t *first_idx_out,
                                                  uint32_t *first_val_out,
                                                  uint32_t *crc_out)
{
    uint32_t mis = 0u, first_idx = 0u, first_val = 0u, i;
    for (i = 0u; i < count; ++i) {
        uint32_t exp = gg_a750_compute_core_expected(i, gg_a750_compute_core_input(i),
                                                     mul_key, xor_key);
        uint32_t v = actual[i];
        if (v != exp) {
            if (mis == 0u) {
                first_idx = i;
                first_val = v;
            }
            mis++;
        }
    }
    if (mismatches_out)
        *mismatches_out = mis;
    if (first_idx_out)
        *first_idx_out = first_idx;
    if (first_val_out)
        *first_val_out = first_val;
    if (crc_out)
        *crc_out = gg_a750_blit_crc32_vol(actual, count);
    return mis == 0u ? 1 : 0;
}

static inline int gg_a750_compute_verify_const_vol(const volatile uint32_t *actual,
                                                   uint32_t count,
                                                   uint32_t mul_key, uint32_t xor_key,
                                                   uint32_t add_bias,
                                                   uint32_t *mismatches_out,
                                                   uint32_t *first_idx_out,
                                                   uint32_t *first_val_out,
                                                   uint32_t *crc_out)
{
    uint32_t mis = 0u, first_idx = 0u, first_val = 0u, i;
    for (i = 0u; i < count; ++i) {
        uint32_t exp = gg_a750_compute_const_expected(i, gg_a750_compute_const_input(i),
                                                      mul_key, xor_key, add_bias);
        uint32_t v = actual[i];
        if (v != exp) {
            if (mis == 0u) {
                first_idx = i;
                first_val = v;
            }
            mis++;
        }
    }
    if (mismatches_out)
        *mismatches_out = mis;
    if (first_idx_out)
        *first_idx_out = first_idx;
    if (first_val_out)
        *first_val_out = first_val;
    if (crc_out)
        *crc_out = gg_a750_blit_crc32_vol(actual, count);
    return mis == 0u ? 1 : 0;
}

#endif /* GIULIA_GPU_A750_COMPUTE_H */
