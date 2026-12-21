/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Standalone C11/C++14 unit test for Adreno 750v2 (FD750, A7XX gen3)
 * Milestone G8 Hardware Textured Quad + Alpha Blending (ios16/gpu/giulia_gpu_a750_tex.h):
 *   1. Exact Mesa ir3.xml / ir3-cat5.xml bit-pattern + (ei) + (sy) + non_alu=6 hazard audit
 *   2. Exact 48-range gen7_9_0 CP_PROTECT_REG non-collision audit (giulia_gpu_a750_ring.h:1032-1057)
 *   3. Full PM4 PKT4/PKT7 odd-parity, CP_SET_THREAD_BOTH, PIPE_SET_BR_OFFSET,
 *      CP_LOAD_STATE6_FRAG, TEX_MEMOBJ, TEX_SAMP & RB_MRT0_BLEND_CONTROL audit
 *   4. End-to-end simulated A750 textured 3D pipeline (VFD -> SP_VS -> VPC -> GRAS
 *      top-left fill rule -> SP_FS + TPL1 sam -> RB_MRT0 blend -> CCU -> UCHE -> DRAM)
 *      verifying BOTH Pass A (opaque checkerboard) and Pass B (alpha=128 Porter-Duff OVER)
 *   5. Negative tamper, UV-orientation, descriptor, alignment, and capacity rejection tests
 */
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../ios16/gpu/giulia_gpu_a750_tex.h"

/* Exact SM8650 Adreno 750v2 (gen7_9_0 / gen7_9_1) 48 protected register ranges
 * matching giulia_gpu_a750_ring.h:1032-1057 verbatim. */
static const struct { uint32_t start, end; } k_gen7_9_0_protect[48] = {
    { 0x00000u, 0x004ffu }, { 0x0050bu, 0x00563u }, { 0x00584u, 0x006c1u },
    { 0x00706u, 0x00706u }, { 0x00720u, 0x0073fu }, { 0x00760u, 0x007ffu },
    { 0x00800u, 0x00882u }, { 0x008a0u, 0x008a8u }, { 0x008abu, 0x00a40u },
    { 0x00900u, 0x0094du }, { 0x0098du, 0x00a3fu }, { 0x00a41u, 0x00bffu },
    { 0x00df0u, 0x00df1u }, { 0x00e01u, 0x00e01u }, { 0x00e07u, 0x00e0fu },
    { 0x02840u, 0x03cc3u }, { 0x03cc4u, 0x05cc3u }, { 0x08630u, 0x087ffu },
    { 0x08e00u, 0x08e00u }, { 0x08e08u, 0x08e08u }, { 0x08e50u, 0x08e6fu },
    { 0x08e79u, 0x09100u }, { 0x09624u, 0x097ffu }, { 0x09b0bu, 0x09dffu },
    { 0x09e1au, 0x09e1bu }, { 0x09e40u, 0x09e40u }, { 0x09e64u, 0x09e64u },
    { 0x09e70u, 0x09e71u }, { 0x09e78u, 0x09fffu }, { 0x0a630u, 0x0a7ffu },
    { 0x0ae02u, 0x0ae02u }, { 0x0ae50u, 0x0ae5fu }, { 0x0ae66u, 0x0ae69u },
    { 0x0ae6fu, 0x0ae72u }, { 0x0b602u, 0x0b607u }, { 0x0ec00u, 0x0fbffu },
    { 0x0fc00u, 0x11bffu }, { 0x18400u, 0x1857fu }, { 0x18580u, 0x1a57fu },
    { 0x1a580u, 0x1c57fu }, { 0x1c580u, 0x1e57fu }, { 0x1f400u, 0x1f843u },
    { 0x1f844u, 0x1f8b7u }, { 0x1f87fu, 0x1f8a2u }, { 0x1f8b8u, 0x218b7u },
    { 0x27800u, 0x2787fu }, { 0x27880u, 0x27c01u }, { 0x27c02u, 0x27c02u }
};

static int reg_is_protected(uint32_t reg)
{
    unsigned i;
    for (i = 0u; i < 48u; ++i) {
        if (reg >= k_gen7_9_0_protect[i].start && reg <= k_gen7_9_0_protect[i].end)
            return 1;
    }
    return 0;
}

static uint64_t load_insn(const uint32_t *dw, uint32_t idx)
{
    return GGU_CAST(uint64_t, dw[idx * 2u + 0u]) |
           (GGU_CAST(uint64_t, dw[idx * 2u + 1u]) << 32);
}

static float u32_to_f32(uint32_t u)
{
    float f;
    memcpy(&f, &u, sizeof(f));
    return f;
}

static uint32_t f32_to_u32(float f)
{
    uint32_t u;
    memcpy(&u, &f, sizeof(u));
    return u;
}

static uint32_t clamp_unorm8(float x)
{
    float s;
    if (x <= 0.0f)
        return 0u;
    if (x >= 1.0f)
        return 255u;
    s = floorf(x * 255.0f + 0.5f);
    if (s < 0.0f)
        return 0u;
    if (s > 255.0f)
        return 255u;
    return GGU_CAST(uint32_t, s);
}

static void audit_tex_ir3_shader(const uint32_t *sh_dw, uint32_t expected_real_instrs,
                                 uint32_t max_reg_excl, int expect_sam)
{
    uint32_t ready_alu[256], ready_nonalu[256], sy_pending[256];
    uint32_t cyc = 100u, i, r;
    uint32_t seen_end = 0u, bary_cnt = 0u, ei_cnt = 0u, sam_cnt = 0u, sy_wait_cnt = 0u;

    for (r = 0u; r < 256u; ++r) {
        ready_alu[r] = 0u;
        ready_nonalu[r] = 0u;
        sy_pending[r] = 0u;
    }

    for (i = 0u; i < GG_A750_TEX_SHADER_INSTRS_PADDED; ++i) {
        uint64_t insn = load_insn(sh_dw, i);
        uint32_t cat = GGU_CAST(uint32_t, (insn >> 61) & 7u);
        uint32_t sy = GGU_CAST(uint32_t, (insn >> 60) & 1u);

        if (seen_end) {
            assert(insn == 0u);
            continue;
        }
        if (sy) {
            for (r = 0u; r < 256u; ++r)
                sy_pending[r] = 0u;
            sy_wait_cnt++;
        }
        if (cat == 0u) {
            uint32_t opc = GGU_CAST(uint32_t, (insn >> 55) & 0xfu);
            uint32_t rpt = GGU_CAST(uint32_t, (insn >> 40) & 7u);
            if (opc == 0u) {
                assert((insn & UINT64_C(0xe7fee8f800000000)) == UINT64_C(0x0000000000000000));
                cyc += 1u + rpt;
            } else if (opc == 6u) {
                assert((insn & UINT64_C(0xe7fee8f800000000)) == UINT64_C(0x0300000000000000));
                for (r = 0u; r < max_reg_excl; ++r) {
                    assert(cyc >= ready_alu[r]);
                    assert(sy_pending[r] == 0u);
                }
                seen_end = 1u;
                assert(i + 1u == expected_real_instrs);
                cyc += 1u;
            } else {
                assert(0 && "unexpected cat0 opcode");
            }
        } else if (cat == 1u) {
            uint32_t sk = GGU_CAST(uint32_t, (insn >> 53) & 3u);
            uint32_t dst = GGU_CAST(uint32_t, (insn >> 32) & 0xffu);
            uint32_t src = GGU_CAST(uint32_t, insn & 0xffu);
            assert(sk == 0u);
            assert(((insn >> 50) & 7u) == 1u && ((insn >> 46) & 7u) == 1u);
            assert(dst < max_reg_excl && src < max_reg_excl);
            assert(cyc >= ready_alu[src] && sy_pending[src] == 0u);
            ready_alu[dst] = cyc + 4u;
            ready_nonalu[dst] = cyc + 7u; /* non_alu=6 delay slots */
            cyc += 1u;
        } else if (cat == 2u) {
            uint32_t opc = GGU_CAST(uint32_t, (insn >> 53) & 0x3fu);
            uint32_t full = GGU_CAST(uint32_t, (insn >> 52) & 1u);
            uint32_t ei = GGU_CAST(uint32_t, (insn >> 47) & 1u);
            uint32_t dst = GGU_CAST(uint32_t, (insn >> 32) & 0xffu);
            uint32_t s1 = GGU_CAST(uint32_t, insn & 0xffffu);
            uint32_t s2 = GGU_CAST(uint32_t, (insn >> 16) & 0xffffu);
            assert(opc == 0x39u && full == 1u);
            assert(((s1 >> 11) & 7u) == 4u && ((s2 >> 11) & 7u) == 0u);
            assert(dst < max_reg_excl && (s2 & 0xffu) < max_reg_excl);
            assert(ei_cnt == 0u);
            bary_cnt++;
            if (ei)
                ei_cnt++;
            ready_alu[dst] = cyc + 4u;
            ready_nonalu[dst] = cyc + 7u; /* bary.f -> sam needs 6 delay slots */
            cyc += 1u;
        } else if (cat == 5u) {
            uint32_t full = GGU_CAST(uint32_t, insn & 1u);
            uint32_t src1 = GGU_CAST(uint32_t, (insn >> 1) & 0xffu);
            uint32_t src2 = GGU_CAST(uint32_t, (insn >> 9) & 0xffu);
            uint32_t samp = GGU_CAST(uint32_t, (insn >> 21) & 0xfu);
            uint32_t tex = GGU_CAST(uint32_t, (insn >> 25) & 0x7fu);
            uint32_t dst = GGU_CAST(uint32_t, (insn >> 32) & 0xffu);
            uint32_t wmask = GGU_CAST(uint32_t, (insn >> 40) & 0xfu);
            uint32_t type = GGU_CAST(uint32_t, (insn >> 44) & 7u);
            uint32_t base_lo = GGU_CAST(uint32_t, (insn >> 47) & 1u);
            uint32_t flags = GGU_CAST(uint32_t, (insn >> 48) & 0x3fu);
            uint32_t opc = GGU_CAST(uint32_t, (insn >> 54) & 0x1fu);
            uint32_t c;
            assert(full == 1u && src2 == 0u && samp == 0u && tex == 0u);
            assert(wmask == 0xfu && type == GG_A750_IR3_CAT5_TYPE_F32);
            assert(base_lo == 0u && flags == 0u && opc == GG_A750_IR3_CAT5_OPC_SAM);
            assert(((insn >> 18) & 7u) == 0u); /* CLP=0, BASE_HI=0 */
            assert(dst + 3u < max_reg_excl && src1 + 1u < max_reg_excl);
            assert(cyc >= ready_nonalu[src1] && cyc >= ready_nonalu[src1 + 1u]);
            assert(ei_cnt == 1u);
            for (c = 0u; c < 4u; ++c)
                sy_pending[dst + c] = 1u;
            sam_cnt++;
            cyc += 1u;
        } else {
            assert(0 && "unexpected ir3 category");
        }
    }
    assert(seen_end == 1u);
    if (expect_sam) {
        assert(bary_cnt == 2u && ei_cnt == 1u && sam_cnt == 1u && sy_wait_cnt >= 1u);
    } else {
        assert(bary_cnt == 0u && sam_cnt == 0u);
    }
}

struct sim_a750_tex {
    uint64_t sh_iova;
    uint64_t vb_iova;
    uint64_t tex_iova;
    uint64_t rt_iova;
    uint64_t ccu_dst_iova;
    uint64_t uche_dst_iova;
    uint64_t loaded_samp_iova;
    uint64_t loaded_const_iova;
    uint32_t regs[0x10000];
    uint32_t sh_mem[GG_A750_TEX_BO_BYTES / 4u];
    uint32_t vb_mem[GG_A750_TEX_BO_BYTES / 4u];
    uint32_t tex_mem[GG_A750_TEX_BO_BYTES / 4u];
    uint32_t rt_mem[GG_A750_TEX_BO_BYTES / 4u];
    uint32_t ccu_buf[GG_A750_TEX_RT_PIXELS];
    uint32_t uche_buf[GG_A750_TEX_RT_PIXELS];
    uint32_t marker;
    uint32_t thread_mode;
    uint32_t seen_thread_both;
    uint32_t seen_bv_br_offset;
    uint32_t set_mode_zero;
    uint32_t skip_ib2_zero;
    uint32_t vis_override;
    uint32_t draw_states_disabled;
    uint32_t load_samp_seen;
    uint32_t load_const_seen;
    uint32_t ccu_dirty;
    uint32_t uche_dirty;
    uint32_t draws_seen;
    uint32_t blits_seen;
    uint32_t ccu_cleans;
    uint32_t uche_cleans;
};

static uint32_t sim_read32(const struct sim_a750_tex *s, uint64_t addr)
{
    assert((addr & 3u) == 0u);
    if (addr >= s->sh_iova && addr + 4u <= s->sh_iova + GG_A750_TEX_BO_BYTES)
        return s->sh_mem[(addr - s->sh_iova) / 4u];
    if (addr >= s->vb_iova && addr + 4u <= s->vb_iova + GG_A750_TEX_BO_BYTES)
        return s->vb_mem[(addr - s->vb_iova) / 4u];
    if (addr >= s->tex_iova && addr + 4u <= s->tex_iova + GG_A750_TEX_BO_BYTES)
        return s->tex_mem[(addr - s->tex_iova) / 4u];
    if (addr >= s->rt_iova && addr + 4u <= s->rt_iova + GG_A750_TEX_BO_BYTES)
        return s->rt_mem[(addr - s->rt_iova) / 4u];
    assert(0 && "OOB GPU read");
    return 0u;
}

static void sim_sample_tex2d(const struct sim_a750_tex *s, uint32_t samp_idx, uint32_t tex_idx,
                             float u, float v, float out_rgba[4])
{
    uint32_t desc[16], samp[4], i;
    uint32_t fmt, tile, swiz, w, h, pitch, type, depth;
    uint64_t base;
    uint32_t filter_mag, wrap_s, wrap_t, unnorm, texel;
    int ix, iy;

    assert(samp_idx == 0u && tex_idx == 0u);
    assert(s->load_samp_seen && s->load_const_seen);
    for (i = 0u; i < 16u; ++i)
        desc[i] = sim_read32(s, s->loaded_const_iova + GGU_CAST(uint64_t, i) * 4u);
    for (i = 0u; i < 4u; ++i)
        samp[i] = sim_read32(s, s->loaded_samp_iova + GGU_CAST(uint64_t, i) * 4u);

    tile = desc[0] & 3u;
    swiz = desc[0] & 0xfff0u;
    fmt = (desc[0] >> 22) & 0xffu;
    w = desc[1] & 0x7fffu;
    h = (desc[1] >> 15) & 0x7fffu;
    pitch = (desc[2] >> 7) & 0x3fffffu;
    type = (desc[2] >> 29) & 7u;
    base = GGU_CAST(uint64_t, desc[4] & 0xffffffe0u) |
           (GGU_CAST(uint64_t, desc[5] & 0x1ffffu) << 32);
    depth = (desc[5] >> 17) & 0x1fffu;

    assert(tile == GG_A750_TEX_TILE_LINEAR && swiz == GG_A750_TEX_SWIZ_RGBA_IDENTITY);
    assert(fmt == GG_A750_FMT_8_8_8_8_UNORM && type == GG_A750_TEX_TYPE_2D);
    assert(w == GG_A750_TEX_SRC_WIDTH && h == GG_A750_TEX_SRC_HEIGHT);
    assert(pitch == GG_A750_TEX_SRC_PITCH_BYTES && depth == 1u);
    assert((desc[3] & 0x7fffffu) == 1u); /* 4096 >> 12 == 1 */

    filter_mag = (samp[0] >> 1) & 3u;
    wrap_s = (samp[0] >> 5) & 7u;
    wrap_t = (samp[0] >> 8) & 7u;
    unnorm = (samp[1] >> 5) & 1u;
    assert(filter_mag == GG_A750_TEX_FILTER_NEAREST);
    assert(wrap_s == GG_A750_TEX_WRAP_CLAMP_TO_EDGE && wrap_t == GG_A750_TEX_WRAP_CLAMP_TO_EDGE);
    assert(unnorm == 0u);

    if (u < 0.0f) u = 0.0f;
    if (u > 1.0f) u = 1.0f;
    if (v < 0.0f) v = 0.0f;
    if (v > 1.0f) v = 1.0f;
    ix = GGU_CAST(int, floorf(u * GGU_CAST(float, w)));
    iy = GGU_CAST(int, floorf(v * GGU_CAST(float, h)));
    if (ix >= GGU_CAST(int, w)) ix = GGU_CAST(int, w) - 1;
    if (iy >= GGU_CAST(int, h)) iy = GGU_CAST(int, h) - 1;

    texel = sim_read32(s, base + GGU_CAST(uint64_t, iy) * pitch + GGU_CAST(uint64_t, ix) * 4u);
    out_rgba[0] = GGU_CAST(float, texel & 0xffu) / 255.0f;
    out_rgba[1] = GGU_CAST(float, (texel >> 8) & 0xffu) / 255.0f;
    out_rgba[2] = GGU_CAST(float, (texel >> 16) & 0xffu) / 255.0f;
    out_rgba[3] = GGU_CAST(float, (texel >> 24) & 0xffu) / 255.0f;
}

static void sim_run_ir3(const struct sim_a750_tex *s, uint64_t sh_base,
                        uint32_t instrlen, uint32_t *gpr,
                        const float *vpc_v0, const float *vpc_v1, const float *vpc_v2)
{
    uint32_t pc;
    int ended = 0;
    for (pc = 0u; pc < instrlen * 16u && !ended; ++pc) {
        uint64_t lo = GGU_CAST(uint64_t, sim_read32(s, sh_base + GGU_CAST(uint64_t, pc) * 8u));
        uint64_t hi = GGU_CAST(uint64_t, sim_read32(s, sh_base + GGU_CAST(uint64_t, pc) * 8u + 4u));
        uint64_t insn = lo | (hi << 32);
        uint32_t cat = GGU_CAST(uint32_t, (insn >> 61) & 7u);
        if (cat == 0u) {
            uint32_t opc = GGU_CAST(uint32_t, (insn >> 55) & 0xfu);
            if (opc == 6u)
                ended = 1;
            else
                assert(opc == 0u);
        } else if (cat == 1u) {
            uint32_t dst = GGU_CAST(uint32_t, (insn >> 32) & 0xffu);
            assert(((insn >> 53) & 3u) == 0u);
            gpr[dst] = gpr[insn & 0xffu];
        } else if (cat == 2u) {
            uint32_t dst = GGU_CAST(uint32_t, (insn >> 32) & 0xffu);
            uint32_t inloc = GGU_CAST(uint32_t, insn & 0x7ffu);
            uint32_t ij_reg = GGU_CAST(uint32_t, (insn >> 16) & 0xffu);
            float i_w = u32_to_f32(gpr[ij_reg + 0u]);
            float j_w = u32_to_f32(gpr[ij_reg + 1u]);
            float val = (1.0f - i_w - j_w) * vpc_v0[inloc] + i_w * vpc_v1[inloc] + j_w * vpc_v2[inloc];
            gpr[dst] = f32_to_u32(val);
        } else if (cat == 5u) {
            uint32_t src1 = GGU_CAST(uint32_t, (insn >> 1) & 0xffu);
            uint32_t samp = GGU_CAST(uint32_t, (insn >> 21) & 0xfu);
            uint32_t tex = GGU_CAST(uint32_t, (insn >> 25) & 0x7fu);
            uint32_t dst = GGU_CAST(uint32_t, (insn >> 32) & 0xffu);
            float rgba[4];
            sim_sample_tex2d(s, samp, tex, u32_to_f32(gpr[src1]), u32_to_f32(gpr[src1 + 1u]), rgba);
            gpr[dst + 0u] = f32_to_u32(rgba[0]);
            gpr[dst + 1u] = f32_to_u32(rgba[1]);
            gpr[dst + 2u] = f32_to_u32(rgba[2]);
            gpr[dst + 3u] = f32_to_u32(rgba[3]);
        } else {
            assert(0);
        }
    }
    assert(ended == 1);
}

static int edge_top_left(float ax, float ay, float bx, float by)
{
    float dx = bx - ax;
    float dy = by - ay;
    return (dy < 0.0f) || (dy == 0.0f && dx > 0.0f);
}

static float apply_blend_factor(uint32_t factor, float src_c, float src_a, float dst_c, float dst_a)
{
    switch (factor) {
    case GG_A750_BLEND_FACTOR_ZERO:          return 0.0f;
    case GG_A750_BLEND_FACTOR_ONE:           return 1.0f;
    case GG_A750_BLEND_FACTOR_SRC_ALPHA:     return src_a;
    case GG_A750_BLEND_FACTOR_INV_SRC_ALPHA: return 1.0f - src_a;
    default:
        (void)src_c; (void)dst_c; (void)dst_a;
        assert(0 && "unexpected blend factor");
        return 0.0f;
    }
}

static void sim_exec_draw(struct sim_a750_tex *s, uint32_t num_inst, uint32_t num_verts)
{
    uint64_t vs_base, fs_base, vb_base, rt_base, samp_base, tex_base;
    uint32_t vs_len, fs_len, vb_stride, vb_size, out_cnt, out0, vpc0;
    uint32_t pos_loc, fs_out_reg, ij_reg, mrt_ctrl, blend_ctrl;
    uint32_t tri, v, a, c, px, py;

    assert(num_inst == 1u && num_verts == GG_A750_TEX_VERTEX_COUNT);
    assert(s->marker == GG_A750_PM4_RM6_DIRECT_RENDER);
    assert(s->thread_mode == GG_A750_PM4_THREAD_BR);
    assert(s->seen_thread_both == 1u && s->seen_bv_br_offset == 1u);
    assert(s->set_mode_zero == 1u && s->skip_ib2_zero == 1u);
    assert(s->vis_override == 1u && s->draw_states_disabled == 1u);
    assert(s->regs[GG_A750_R_TPL1_BICUBIC_TABLE_0] == 0u);
    assert(s->regs[GG_A750_R_TPL1_BICUBIC_TABLE_1] == GG_A750_VAL_TPL1_BICUBIC_TABLE_1);
    assert(s->regs[GG_A750_R_TPL1_BICUBIC_TABLE_4] == GG_A750_VAL_TPL1_BICUBIC_TABLE_4);
    assert(s->regs[GG_A750_R_SP_PS_TSIZE] == 1u);

    samp_base = GGU_CAST(uint64_t, s->regs[GG_A750_R_SP_PS_SAMPLER_BASE]) |
                (GGU_CAST(uint64_t, s->regs[GG_A750_R_SP_PS_SAMPLER_BASE + 1u]) << 32);
    tex_base = GGU_CAST(uint64_t, s->regs[GG_A750_R_SP_PS_TEXMEMOBJ_BASE]) |
               (GGU_CAST(uint64_t, s->regs[GG_A750_R_SP_PS_TEXMEMOBJ_BASE + 1u]) << 32);
    assert(samp_base == s->loaded_samp_iova && tex_base == s->loaded_const_iova);

    vs_base = GGU_CAST(uint64_t, s->regs[GG_A750_R_SP_VS_PC_OFFSET + 1u]) |
              (GGU_CAST(uint64_t, s->regs[GG_A750_R_SP_VS_PC_OFFSET + 2u]) << 32);
    fs_base = GGU_CAST(uint64_t, s->regs[GG_A750_R_SP_PS_PC_OFFSET + 1u]) |
              (GGU_CAST(uint64_t, s->regs[GG_A750_R_SP_PS_PC_OFFSET + 2u]) << 32);
    vs_len = s->regs[GG_A750_R_SP_VS_INSTR_SIZE];
    fs_len = s->regs[GG_A750_R_SP_PS_INSTR_SIZE];
    vb_base = GGU_CAST(uint64_t, s->regs[GG_A750_R_VFD_VERTEX_BUFFER_0]) |
              (GGU_CAST(uint64_t, s->regs[GG_A750_R_VFD_VERTEX_BUFFER_0 + 1u]) << 32);
    vb_size = s->regs[GG_A750_R_VFD_VERTEX_BUFFER_0 + 2u];
    vb_stride = s->regs[GG_A750_R_VFD_VERTEX_BUFFER_0 + 3u];
    assert(vb_size >= num_verts * vb_stride && vb_stride == 32u);

    rt_base = GGU_CAST(uint64_t, s->regs[GG_A750_R_RB_MRT0_CONTROL + 5u]) |
              (GGU_CAST(uint64_t, s->regs[GG_A750_R_RB_MRT0_CONTROL + 6u]) << 32);
    assert(rt_base == s->rt_iova);
    mrt_ctrl = s->regs[GG_A750_R_RB_MRT0_CONTROL];
    blend_ctrl = s->regs[GG_A750_R_RB_MRT0_CONTROL + 1u];

    if (mrt_ctrl & 1u) {
        assert((s->regs[GG_A750_R_SP_BLEND_CNTL] & 0x101u) == 0x101u);
        assert((s->regs[GG_A750_R_RB_BLEND_CNTL] & 0xffff0101u) == 0xffff0101u);
    }
    assert(s->regs[GG_A750_R_SP_PS_CONFIG] == GG_A750_VAL_SP_PS_CONFIG_1TEX_1SAMP);
    assert(s->regs[GG_A750_R_SP_PS_TSIZE] == 1u);

    memcpy(s->ccu_buf, s->rt_mem, sizeof(s->ccu_buf));
    s->ccu_dst_iova = rt_base;

    out_cnt = s->regs[GG_A750_R_SP_VS_OUTPUT_CNTL] & 0x3fu;
    out0 = s->regs[GG_A750_R_SP_VS_OUTPUT_0];
    vpc0 = s->regs[GG_A750_R_SP_VS_VPC_DEST_0];
    pos_loc = (s->regs[GG_A750_R_VPC_VS_CNTL] >> 8) & 0xffu;
    fs_out_reg = s->regs[GG_A750_R_SP_PS_OUTPUT_0] & 0xffu;
    ij_reg = s->regs[GG_A750_R_SP_REG_PROG_ID_0 + 1u] & 0xffu;

    for (tri = 0u; tri < 2u; ++tri) {
        float vpc_out[3][16];
        float sx[3], sy[3], area;
        float xoff = u32_to_f32(s->regs[GG_A750_R_GRAS_CL_VP0_XOFFSET + 0u]);
        float xsc  = u32_to_f32(s->regs[GG_A750_R_GRAS_CL_VP0_XOFFSET + 1u]);
        float yoff = u32_to_f32(s->regs[GG_A750_R_GRAS_CL_VP0_XOFFSET + 2u]);
        float ysc  = u32_to_f32(s->regs[GG_A750_R_GRAS_CL_VP0_XOFFSET + 3u]);
        int tl0, tl1, tl2;

        memset(vpc_out, 0, sizeof(vpc_out));
        for (v = 0u; v < 3u; ++v) {
            uint32_t vi = tri * 3u + v;
            uint32_t gpr[256];
            memset(gpr, 0, sizeof(gpr));
            for (a = 0u; a < 2u; ++a) {
                uint32_t finst = s->regs[GG_A750_R_VFD_FETCH_INSTR_0 + a * 2u];
                uint32_t dcntl = s->regs[GG_A750_R_VFD_DEST_CNTL_0 + a];
                uint32_t off = (finst >> 5) & 0xfffu;
                uint32_t reg = (dcntl >> 4) & 0xffu;
                for (c = 0u; c < 4u; ++c)
                    gpr[reg + c] = sim_read32(s, vb_base + GGU_CAST(uint64_t, vi * vb_stride + off + c * 4u));
            }
            sim_run_ir3(s, vs_base, vs_len, gpr, NULL, NULL, NULL);
            for (a = 0u; a < out_cnt; ++a) {
                uint32_t entry = (out0 >> (a * 16u)) & 0xffffu;
                uint32_t reg = entry & 0xffu;
                uint32_t mask = (entry >> 8) & 0xfu;
                uint32_t loc = (vpc0 >> (a * 8u)) & 0xffu;
                for (c = 0u; c < 4u; ++c) {
                    if (mask & (1u << c))
                        vpc_out[v][loc + c] = u32_to_f32(gpr[reg + c]);
                }
            }
        }
        for (v = 0u; v < 3u; ++v) {
            float w = vpc_out[v][pos_loc + 3u];
            sx[v] = xsc * (vpc_out[v][pos_loc + 0u] / w) + xoff;
            sy[v] = ysc * (vpc_out[v][pos_loc + 1u] / w) + yoff;
        }
        area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sy[1] - sy[0]) * (sx[2] - sx[0]);
        assert(area > 0.0f);
        tl0 = edge_top_left(sx[0], sy[0], sx[1], sy[1]);
        tl1 = edge_top_left(sx[1], sy[1], sx[2], sy[2]);
        tl2 = edge_top_left(sx[2], sy[2], sx[0], sy[0]);

        for (py = 0u; py < GG_A750_TEX_RT_HEIGHT; ++py) {
            for (px = 0u; px < GG_A750_TEX_RT_WIDTH; ++px) {
                float cx = GGU_CAST(float, px) + 0.5f;
                float cy = GGU_CAST(float, py) + 0.5f;
                float e0 = (sx[1] - sx[0]) * (cy - sy[0]) - (sy[1] - sy[0]) * (cx - sx[0]);
                float e1 = (sx[2] - sx[1]) * (cy - sy[1]) - (sy[2] - sy[1]) * (cx - sx[1]);
                float e2 = (sx[0] - sx[2]) * (cy - sy[2]) - (sy[0] - sy[2]) * (cx - sx[2]);
                int in0 = (e0 > 0.0f) || (e0 == 0.0f && tl0);
                int in1 = (e1 > 0.0f) || (e1 == 0.0f && tl1);
                int in2 = (e2 > 0.0f) || (e2 == 0.0f && tl2);
                if (in0 && in1 && in2) {
                    float w1 = e2 / area;
                    float w2 = e0 / area;
                    uint32_t gpr[256];
                    float sr, sg, sb, sa, rr, rg, rb, ra;
                    uint32_t r8, g8, b8, a8;
                    memset(gpr, 0, sizeof(gpr));
                    gpr[ij_reg + 0u] = f32_to_u32(w1);
                    gpr[ij_reg + 1u] = f32_to_u32(w2);
                    sim_run_ir3(s, fs_base, fs_len, gpr, vpc_out[0], vpc_out[1], vpc_out[2]);
                    sr = u32_to_f32(gpr[fs_out_reg + 0u]);
                    sg = u32_to_f32(gpr[fs_out_reg + 1u]);
                    sb = u32_to_f32(gpr[fs_out_reg + 2u]);
                    sa = u32_to_f32(gpr[fs_out_reg + 3u]);
                    if (mrt_ctrl & 1u) {
                        uint32_t dpx = s->ccu_buf[py * GG_A750_TEX_RT_WIDTH + px];
                        float dr = GGU_CAST(float, dpx & 0xffu) / 255.0f;
                        float dg = GGU_CAST(float, (dpx >> 8) & 0xffu) / 255.0f;
                        float db = GGU_CAST(float, (dpx >> 16) & 0xffu) / 255.0f;
                        float da = GGU_CAST(float, (dpx >> 24) & 0xffu) / 255.0f;
                        float fsr = apply_blend_factor(blend_ctrl & 0x1fu, sr, sa, dr, da);
                        float fdr = apply_blend_factor((blend_ctrl >> 8) & 0x1fu, sr, sa, dr, da);
                        float fsa = apply_blend_factor((blend_ctrl >> 16) & 0x1fu, sa, sa, da, da);
                        float fda = apply_blend_factor((blend_ctrl >> 24) & 0x1fu, sa, sa, da, da);
                        rr = sr * fsr + dr * fdr;
                        rg = sg * fsr + dg * fdr;
                        rb = sb * fsr + db * fdr;
                        ra = sa * fsa + da * fda;
                    } else {
                        rr = sr; rg = sg; rb = sb; ra = sa;
                    }
                    r8 = clamp_unorm8(rr);
                    g8 = clamp_unorm8(rg);
                    b8 = clamp_unorm8(rb);
                    a8 = clamp_unorm8(ra);
                    s->ccu_buf[py * GG_A750_TEX_RT_WIDTH + px] = (a8 << 24) | (b8 << 16) | (g8 << 8) | r8;
                }
            }
        }
    }
    s->ccu_dirty = 1u;
    s->draws_seen++;
}

static void sim_exec_ib1(struct sim_a750_tex *s, const uint32_t *ib, uint32_t len)
{
    uint32_t pos = 0u;
    while (pos < len) {
        uint32_t hdr = ib[pos];
        if ((hdr & 0xf0000000u) == GG_A750_PM4_PKT4_TAG) {
            uint32_t cnt = hdr & 0x7fu;
            uint32_t reg = (hdr >> 8) & 0x3ffffu;
            uint32_t k;
            assert(gg_a750_pm4_pkt4_valid(hdr));
            assert(pos + 1u + cnt <= len);
            for (k = 0u; k < cnt; ++k) {
                assert(!reg_is_protected(reg + k));
                assert(reg + k < 0x10000u);
                if (reg + k == GG_A750_R_RB_UNKNOWN_8E09)
                    assert(s->thread_mode == GG_A750_PM4_THREAD_BR);
                s->regs[reg + k] = ib[pos + 1u + k];
            }
            pos += 1u + cnt;
        } else {
            uint32_t op = (hdr >> 16) & 0x7fu;
            uint32_t cnt = hdr & 0x7fffu;
            assert(ggu_pm4_pkt7_valid(hdr));
            assert(pos + 1u + cnt <= len);
            if (op == GG_A750_PM4_CP_SET_MARKER && cnt == 1u) {
                s->marker = ib[pos + 1u];
            } else if (op == GG_A750_PM4_CP_THREAD_CONTROL && cnt == 1u) {
                /* Regression guard (Wave 15C live hang): never toggle CONCURRENT_BIN_DISABLE (bit 27). */
                assert((ib[pos + 1u] & (1u << 27)) == 0u);
                s->thread_mode = ib[pos + 1u];
                if (s->thread_mode == GG_A750_PM4_THREAD_BOTH)
                    s->seen_thread_both = 1u;
            } else if (op == GG_A750_PM4_CP_BV_BR_COUNT_OPS && cnt == 2u) {
                if (ib[pos + 1u] == GG_A750_PM4_PIPE_SET_BR_OFFSET && ib[pos + 2u] == 1u)
                    s->seen_bv_br_offset = 1u;
            } else if (op == GG_A750_PM4_CP_SET_MODE && cnt == 1u) {
                s->set_mode_zero = (ib[pos + 1u] == 0u) ? 1u : 0u;
            } else if (op == GG_A750_PM4_CP_SKIP_IB2_GLOBAL && cnt == 1u) {
                s->skip_ib2_zero = (ib[pos + 1u] == 0u) ? 1u : 0u;
            } else if (op == GG_A750_PM4_CP_SET_VIS_OVERRIDE && cnt == 1u) {
                s->vis_override = ib[pos + 1u];
            } else if (op == GG_A750_PM4_CP_SET_DRAW_STATE && cnt == 3u) {
                if ((ib[pos + 1u] & GG_A750_PM4_SDS_DISABLE_ALL) != 0u)
                    s->draw_states_disabled = 1u;
            } else if (op == GG_A750_PM4_CP_LOAD_STATE6_FRAG && cnt == 3u) {
                uint32_t w0 = ib[pos + 1u];
                uint32_t stype = (w0 >> 14) & 3u;
                uint32_t ssrc = (w0 >> 16) & 3u;
                uint32_t sblk = (w0 >> 18) & 0xfu;
                uint32_t nunit = (w0 >> 22) & 0x3ffu;
                uint64_t addr = GGU_CAST(uint64_t, ib[pos + 2u]) |
                                (GGU_CAST(uint64_t, ib[pos + 3u]) << 32);
                assert(ssrc == GG_A750_SS6_INDIRECT && sblk == GG_A750_SB6_FS_TEX && nunit == 1u);
                if (stype == GG_A750_ST6_TEX_SAMP) {
                    s->loaded_samp_iova = addr;
                    s->load_samp_seen = 1u;
                } else if (stype == GG_A750_ST6_TEX_CONST) {
                    s->loaded_const_iova = addr;
                    s->load_const_seen = 1u;
                } else {
                    assert(0 && "unexpected CP_LOAD_STATE6_FRAG state type");
                }
            } else if (op == GG_A750_PM4_CP_BLIT && cnt == 1u) {
                uint32_t pix, k;
                uint64_t dst = GGU_CAST(uint64_t, s->regs[GG_A750_R_RB_A2D_DEST_BUFFER_BASE]) |
                               (GGU_CAST(uint64_t, s->regs[GG_A750_R_RB_A2D_DEST_BUFFER_BASE + 1u]) << 32);
                assert(ib[pos + 1u] == GG_A750_PM4_BLIT_OP_SCALE && s->marker == GG_A750_PM4_RM6_BLIT2DSCALE);
                pix = (s->regs[GG_A750_R_RB_A2D_CLEAR_COLOR_DW0 + 0u] & 0xffu) |
                      ((s->regs[GG_A750_R_RB_A2D_CLEAR_COLOR_DW0 + 1u] & 0xffu) << 8) |
                      ((s->regs[GG_A750_R_RB_A2D_CLEAR_COLOR_DW0 + 2u] & 0xffu) << 16) |
                      ((s->regs[GG_A750_R_RB_A2D_CLEAR_COLOR_DW0 + 3u] & 0xffu) << 24);
                s->ccu_dst_iova = dst;
                for (k = 0u; k < GG_A750_TEX_RT_PIXELS; ++k)
                    s->ccu_buf[k] = pix;
                s->ccu_dirty = 1u;
                s->blits_seen++;
            } else if (op == GG_A750_PM4_CP_DRAW_INDX_OFFSET && cnt == 3u) {
                assert(ib[pos + 1u] == GG_A750_PM4_DI_TRILIST_AUTO);
                sim_exec_draw(s, ib[pos + 2u], ib[pos + 3u]);
            } else if (op == GGU_PM4_CP_EVENT_WRITE && cnt == 1u) {
                uint32_t ev = ib[pos + 1u] & 0xffu;
                if (ev == GG_A750_EV_CCU_CLEAN_COLOR && s->ccu_dirty) {
                    memcpy(s->uche_buf, s->ccu_buf, sizeof(s->uche_buf));
                    s->uche_dst_iova = s->ccu_dst_iova;
                    s->ccu_dirty = 0u;
                    s->uche_dirty = 1u;
                    s->ccu_cleans++;
                } else if (ev == GG_A750_EV_CACHE_CLEAN && s->uche_dirty) {
                    assert(s->uche_dst_iova == s->rt_iova);
                    memcpy(s->rt_mem, s->uche_buf, sizeof(s->rt_mem));
                    s->uche_dirty = 0u;
                    s->uche_cleans++;
                }
            }
            pos += 1u + cnt;
        }
    }
}

int main(void)
{
    static struct sim_a750_tex sim;
    uint32_t ib[4096];
    uint32_t pos = 0u, i, lit = 0u, mis = 0u, bg_mis = 0u;
    uint32_t opaque_crc = 0u, blend_crc = 0u;

    memset(&sim, 0, sizeof(sim));
    sim.sh_iova  = UINT64_C(0x43a10000);
    sim.vb_iova  = UINT64_C(0x43a14000);
    sim.tex_iova = UINT64_C(0x43a18000);
    sim.rt_iova  = UINT64_C(0x43a1c000);

    /* 1. Build & audit VS/FS ir3 shaders (bary.f + (ei) + nop(5) + sam + (sy)nop + end) */
    assert(gg_a750_tex_build_vs(sim.sh_mem + (GG_A750_TEX_OFF_VS / 4u),
                                GG_A750_TEX_SHADER_DWORDS) == GGU_OK);
    assert(gg_a750_tex_build_fs(sim.sh_mem + (GG_A750_TEX_OFF_FS / 4u),
                                GG_A750_TEX_SHADER_DWORDS) == GGU_OK);
    audit_tex_ir3_shader(sim.sh_mem + (GG_A750_TEX_OFF_VS / 4u), GG_A750_TEX_VS_REAL_INSTRS, 16u, 0);
    audit_tex_ir3_shader(sim.sh_mem + (GG_A750_TEX_OFF_FS / 4u), GG_A750_TEX_FS_REAL_INSTRS, 12u, 1);

    /* 2. Populate quad VB, opaque/blend 32x32 checkerboards & TPL1 descriptors */
    assert(gg_a750_tex_populate_vb(sim.vb_mem, GG_A750_TEX_BO_BYTES / 4u) == GGU_OK);
    assert(gg_a750_tex_populate_checkerboard(sim.tex_mem + (GG_A750_TEX_OFF_SRC_OPAQUE / 4u),
                                             GG_A750_TEX_SRC_BYTES / 4u,
                                             GG_A750_TEX_ALPHA_OPAQUE) == GGU_OK);
    assert(gg_a750_tex_populate_checkerboard(sim.tex_mem + (GG_A750_TEX_OFF_SRC_BLEND / 4u),
                                             GG_A750_TEX_SRC_BYTES / 4u,
                                             GG_A750_TEX_ALPHA_HALF) == GGU_OK);
    assert(gg_a750_tex_build_const_desc(sim.tex_mem + (GG_A750_TEX_OFF_DESC_CONST_OPAQUE / 4u),
                                        GG_A750_TEX_CONST_DWORDS,
                                        sim.tex_iova + GG_A750_TEX_OFF_SRC_OPAQUE,
                                        GG_A750_TEX_SRC_WIDTH, GG_A750_TEX_SRC_HEIGHT,
                                        GG_A750_TEX_SRC_PITCH_BYTES,
                                        GG_A750_FMT_8_8_8_8_UNORM) == GGU_OK);
    assert(gg_a750_tex_build_samp_desc(sim.tex_mem + (GG_A750_TEX_OFF_DESC_SAMP_OPAQUE / 4u),
                                       GG_A750_TEX_SAMP_DWORDS,
                                       GG_A750_TEX_FILTER_NEAREST,
                                       GG_A750_TEX_WRAP_CLAMP_TO_EDGE, 0) == GGU_OK);
    assert(gg_a750_tex_build_const_desc(sim.tex_mem + (GG_A750_TEX_OFF_DESC_CONST_BLEND / 4u),
                                        GG_A750_TEX_CONST_DWORDS,
                                        sim.tex_iova + GG_A750_TEX_OFF_SRC_BLEND,
                                        GG_A750_TEX_SRC_WIDTH, GG_A750_TEX_SRC_HEIGHT,
                                        GG_A750_TEX_SRC_PITCH_BYTES,
                                        GG_A750_FMT_8_8_8_8_UNORM) == GGU_OK);
    assert(gg_a750_tex_build_samp_desc(sim.tex_mem + (GG_A750_TEX_OFF_DESC_SAMP_BLEND / 4u),
                                       GG_A750_TEX_SAMP_DWORDS,
                                       GG_A750_TEX_FILTER_NEAREST,
                                       GG_A750_TEX_WRAP_CLAMP_TO_EDGE, 0) == GGU_OK);

    /* 3. Pass A ("opaque"): 64x64 clear + opaque ALPHA=255 textured checkerboard quad */
    for (i = 0u; i < GG_A750_TEX_RT_PIXELS; ++i)
        sim.rt_mem[i] = GG_A750_D3D_SENTINEL;
    pos = 0u;
    assert(gg_a750_tex_build_ib1(ib, 4096u, &pos,
                                 sim.sh_iova + GG_A750_TEX_OFF_VS,
                                 sim.sh_iova + GG_A750_TEX_OFF_FS,
                                 sim.vb_iova,
                                 sim.tex_iova + GG_A750_TEX_OFF_DESC_CONST_OPAQUE,
                                 sim.tex_iova + GG_A750_TEX_OFF_DESC_SAMP_OPAQUE,
                                 sim.rt_iova, 0, 1) == GGU_OK);
    assert(pos > 250u && pos < 1024u);
    sim_exec_ib1(&sim, ib, pos);
    assert(sim.blits_seen == 1u && sim.draws_seen == 1u &&
           sim.ccu_cleans == 2u && sim.uche_cleans == 2u &&
           sim.ccu_dirty == 0u && sim.uche_dirty == 0u);
    assert(gg_a750_tex_verify_opaque_vol(sim.rt_mem, &lit, &mis, &bg_mis, &opaque_crc) == 1);
    assert(lit == GG_A750_TEX_EXPECTED_LIT_PX && mis == 0u && bg_mis == 0u);
    assert(opaque_crc == GG_A750_TEX_OPAQUE_EXPECTED_CRC);

    /* Negative tamper checks on Pass A */
    sim.rt_mem[20u * 64u + 20u] ^= 1u;
    assert(gg_a750_tex_verify_opaque_vol(sim.rt_mem, &lit, &mis, &bg_mis, NULL) == 0 && mis == 1u);
    sim.rt_mem[20u * 64u + 20u] ^= 1u;
    sim.rt_mem[0] ^= 1u;
    assert(gg_a750_tex_verify_opaque_vol(sim.rt_mem, &lit, &mis, &bg_mis, NULL) == 0 && bg_mis == 1u);

    /* 4. Pass B ("blend"): 64x64 clear + ALPHA=128 quad Porter-Duff OVER blend */
    pos = 0u;
    assert(gg_a750_tex_build_ib1(ib, 4096u, &pos,
                                 sim.sh_iova + GG_A750_TEX_OFF_VS,
                                 sim.sh_iova + GG_A750_TEX_OFF_FS,
                                 sim.vb_iova,
                                 sim.tex_iova + GG_A750_TEX_OFF_DESC_CONST_BLEND,
                                 sim.tex_iova + GG_A750_TEX_OFF_DESC_SAMP_BLEND,
                                 sim.rt_iova, 1, 0) == GGU_OK);
    assert(pos > 150u && pos < 1024u);
    sim_exec_ib1(&sim, ib, pos);
    assert(sim.blits_seen == 2u && sim.draws_seen == 2u &&
           sim.ccu_cleans == 4u && sim.uche_cleans == 4u &&
           sim.ccu_dirty == 0u && sim.uche_dirty == 0u);
    assert(gg_a750_tex_verify_blend_vol(sim.rt_mem, &lit, &mis, &bg_mis, &blend_crc) == 1);
    assert(lit == GG_A750_TEX_EXPECTED_LIT_PX && mis == 0u && bg_mis == 0u);
    assert(blend_crc == GG_A750_TEX_BLEND_EXPECTED_CRC);

    /* Negative tamper check on Pass B */
    sim.rt_mem[40u * 64u + 40u] = 0xff000000u;
    assert(gg_a750_tex_verify_blend_vol(sim.rt_mem, &lit, &mis, &bg_mis, NULL) == 0 && mis == 1u);

    /* 5. Direct CP_LOAD_STATE6_FRAG emitter & parameter rejection tests */
    {
        uint32_t dummy[4] = { 1u, 2u, 3u, 4u };
        pos = 0u;
        assert(gg_a750_tex_emit_load_state6_direct(ib, 4096u, &pos, 0u,
                                                   GG_A750_ST6_CONSTANTS,
                                                   GG_A750_SB6_FS_TEX, 1u,
                                                   dummy, 4u) == GGU_OK);
        assert(pos == 8u && ggu_pm4_pkt7_valid(ib[0]));
        pos = 0u;
        assert(gg_a750_tex_emit_load_state6_direct(ib, 4u, &pos, 0u,
                                                   GG_A750_ST6_CONSTANTS,
                                                   GG_A750_SB6_FS_TEX, 1u,
                                                   dummy, 4u) == GGU_ERR_NOSPC);
    }
    assert(gg_a750_tex_build_vs(NULL, 32u) == GGU_ERR_INVAL);
    assert(gg_a750_tex_build_fs(sim.sh_mem, 8u) == GGU_ERR_INVAL);
    assert(gg_a750_tex_populate_vb(sim.vb_mem, 8u) == GGU_ERR_INVAL);
    assert(gg_a750_tex_populate_checkerboard(sim.tex_mem, 16u, 0xffu) == GGU_ERR_INVAL);
    assert(gg_a750_tex_build_const_desc(sim.tex_mem, 16u, sim.tex_iova + 16u, 32u, 32u, 128u, 0x30u) == GGU_ERR_INVAL);
    assert(gg_a750_tex_build_const_desc(sim.tex_mem, 16u, sim.tex_iova, 32u, 32u, 100u, 0x30u) == GGU_ERR_INVAL);
    assert(gg_a750_tex_build_samp_desc(sim.tex_mem, 4u, 9u, 1u, 0) == GGU_ERR_INVAL);
    assert(gg_a750_tex_build_samp_desc(sim.tex_mem, 4u, 0u, 9u, 0) == GGU_ERR_INVAL);
    pos = 0u;
    assert(gg_a750_tex_build_ib1(ib, 4096u, &pos, sim.sh_iova, sim.sh_iova, sim.vb_iova,
                                 sim.tex_iova + 32u, sim.tex_iova, sim.rt_iova, 0, 1) == GGU_ERR_INVAL);
    pos = 0u;
    assert(gg_a750_tex_build_ib1(ib, 4096u, &pos, sim.sh_iova, sim.sh_iova, sim.vb_iova,
                                 sim.tex_iova, sim.tex_iova + 8u, sim.rt_iova, 0, 1) == GGU_ERR_INVAL);
    pos = 0u;
    assert(gg_a750_tex_build_ib1(ib, 64u, &pos, sim.sh_iova, sim.sh_iova, sim.vb_iova,
                                 sim.tex_iova, sim.tex_iova, sim.rt_iova, 0, 1) == GGU_ERR_NOSPC);

    printf("ios16_gpu_a750_tex: PASS (lit=%u opaque_crc=0x%08x blend_crc=0x%08x ir3_hazards=0 prot_hits=0)\n",
           lit, opaque_crc, blend_crc);
    return 0;
}
