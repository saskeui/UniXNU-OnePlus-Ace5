/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Standalone C11/C++14 unit test for Adreno 750v2 (FD750, A7XX gen3)
 * Milestone G7 Hardware 3D Direct-Render Pipeline (ios16/gpu/giulia_gpu_a750_draw3d.h):
 *   1. Exact Mesa ir3.xml bit-pattern + (ei) + static hazard audit on all 4 VS/FS shaders
 *   2. Exact 48-range gen7_9_0 CP_PROTECT_REG non-collision audit on all PKT4 writes
 *   3. Full PM4 PKT4/PKT7 odd-parity & packet-framing audit on Pass A & Pass B IB1s
 *   4. End-to-end simulated A750 3D pipeline (VFD -> SP_VS -> VPC -> GRAS -> SP_FS ->
 *      RB_MRT0 -> CCU -> UCHE -> DRAM) verifying flat (0x91991dd8) & Gouraud RGB triangles
 *   5. Negative-path tamper, alignment, capacity, and parameter rejection tests
 */
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../ios16/gpu/giulia_gpu_a750_draw3d.h"

/* Exact 48 gen7_9_0 CP_PROTECT_REG protected ranges (matching giulia_gpu_a750_ring.h) */
static const struct { uint32_t start, end; } k_gen7_9_0_protect[48] = {
    { 0x00000u, 0x00007u }, { 0x00008u, 0x0000fu }, { 0x00010u, 0x00017u },
    { 0x00018u, 0x0001fu }, { 0x00020u, 0x00023u }, { 0x00024u, 0x00027u },
    { 0x00028u, 0x0003fu }, { 0x00040u, 0x00041u }, { 0x00042u, 0x00042u },
    { 0x00043u, 0x001ffu }, { 0x00400u, 0x0047fu }, { 0x00500u, 0x0050fu },
    { 0x00800u, 0x00823u }, { 0x00825u, 0x0087fu }, { 0x00880u, 0x0089fu },
    { 0x008a0u, 0x008bfu }, { 0x008c0u, 0x008ffu }, { 0x00900u, 0x009ffu },
    { 0x00a00u, 0x00bffu }, { 0x00c00u, 0x00c07u }, { 0x00c08u, 0x00c0fu },
    { 0x00c10u, 0x00c1fu }, { 0x00c20u, 0x00c7fu }, { 0x00e01u, 0x00e01u },
    { 0x00e07u, 0x00e0fu }, { 0x02840u, 0x03cc3u }, { 0x03cc4u, 0x05cc3u },
    { 0x08630u, 0x087ffu }, { 0x08e00u, 0x08e00u }, { 0x08e08u, 0x08e08u },
    { 0x08e50u, 0x08e6fu }, { 0x08e79u, 0x09100u }, { 0x09624u, 0x097ffu },
    { 0x09b0bu, 0x09dffu }, { 0x09e1au, 0x09e1bu }, { 0x09e40u, 0x09e40u },
    { 0x09e64u, 0x09e64u }, { 0x09e70u, 0x09e71u }, { 0x09e78u, 0x09fffu },
    { 0x0a630u, 0x0a7ffu }, { 0x0ae02u, 0x0ae02u }, { 0x0ae50u, 0x0ae5fu },
    { 0x0ae66u, 0x0ae69u }, { 0x0ae6fu, 0x0ae72u }, { 0x0b602u, 0x0b607u },
    { 0x0ec00u, 0x0fbffu }, { 0x0fc00u, 0x11bffu }, { 0x18400u, 0x27c02u }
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

/* Audit 3D VS/FS ir3 shader binary against Mesa ir3.xml patterns, (ei) rules,
 * register footprint, and ALU delay slot rules. */
static void audit_3d_ir3_shader(const uint32_t *sh_dw, uint32_t expected_real_instrs,
                                uint32_t max_reg_excl, int expect_bary_ei)
{
    uint32_t ready_alu[256];
    uint32_t cyc = 100u, i, r;
    uint32_t seen_end = 0u, bary_cnt = 0u, ei_cnt = 0u, last_bary_had_ei = 0u;

    for (r = 0u; r < 256u; ++r)
        ready_alu[r] = 0u;

    for (i = 0u; i < GG_A750_D3D_SHADER_INSTRS_PADDED; ++i) {
        uint64_t insn = load_insn(sh_dw, i);
        uint32_t cat = GGU_CAST(uint32_t, (insn >> 61) & 7u);

        if (seen_end) {
            assert(insn == 0u);
            continue;
        }
        if (cat == 0u) {
            uint32_t opc = GGU_CAST(uint32_t, (insn >> 55) & 0xfu);
            uint32_t rpt = GGU_CAST(uint32_t, (insn >> 40) & 7u);
            if (opc == 0u) {
                assert((insn & UINT64_C(0xe7fee8f800000000)) == UINT64_C(0x0000000000000000));
                cyc += 1u + rpt;
            } else if (opc == 6u) {
                assert((insn & UINT64_C(0xe7fee8f800000000)) == UINT64_C(0x0300000000000000));
                /* All produced outputs must be settled before end */
                for (r = 0u; r < max_reg_excl; ++r)
                    assert(cyc >= ready_alu[r]);
                seen_end = 1u;
                assert(i + 1u == expected_real_instrs);
                cyc += 1u;
            } else {
                assert(0 && "unexpected cat0 opcode");
            }
        } else if (cat == 1u) {
            uint32_t src_kind = GGU_CAST(uint32_t, (insn >> 53) & 3u);
            uint32_t src_type = GGU_CAST(uint32_t, (insn >> 50) & 7u);
            uint32_t dst_type = GGU_CAST(uint32_t, (insn >> 46) & 7u);
            uint32_t dst = GGU_CAST(uint32_t, (insn >> 32) & 0xffu);
            if (src_kind == 2u) { /* mov.u32u32 imm */
                assert(src_type == 3u && dst_type == 3u);
                assert((insn & UINT64_C(0xe660000000000000)) == UINT64_C(0x2040000000000000));
            } else if (src_kind == 0u) { /* mov.f32f32 gpr */
                uint32_t src = GGU_CAST(uint32_t, insn & 0xffu);
                assert(src_type == 1u && dst_type == 1u);
                assert((insn & UINT64_C(0xe6600000fffffb00)) == UINT64_C(0x2000000000000000));
                assert(src < max_reg_excl && cyc >= ready_alu[src]);
            } else {
                assert(0 && "unexpected cat1 mov form");
            }
            assert(dst < max_reg_excl);
            ready_alu[dst] = cyc + 4u;
            cyc += 1u;
        } else if (cat == 2u) {
            uint32_t opc = GGU_CAST(uint32_t, (insn >> 53) & 0x3fu);
            uint32_t full = GGU_CAST(uint32_t, (insn >> 52) & 1u);
            uint32_t is_flat = GGU_CAST(uint32_t, (insn >> 50) & 1u);
            uint32_t ei = GGU_CAST(uint32_t, (insn >> 47) & 1u);
            uint32_t dst_conv = GGU_CAST(uint32_t, (insn >> 46) & 1u);
            uint32_t dst = GGU_CAST(uint32_t, (insn >> 32) & 0xffu);
            uint32_t s1 = GGU_CAST(uint32_t, insn & 0xffffu);
            uint32_t s2 = GGU_CAST(uint32_t, (insn >> 16) & 0xffffu);
            assert(opc == 0x39u && full == 1u && is_flat == 0u && dst_conv == 0u);
            assert(((s1 >> 11) & 7u) == 4u); /* immediate varying inloc */
            assert(((s2 >> 11) & 7u) == 0u); /* IJ GPR */
            assert(dst < max_reg_excl && (s2 & 0xffu) < max_reg_excl);
            assert(ei_cnt == 0u); /* no bary.f allowed after (ei) */
            bary_cnt++;
            if (ei)
                ei_cnt++;
            last_bary_had_ei = ei;
            ready_alu[dst] = cyc + 4u;
            cyc += 1u;
        } else {
            assert(0 && "unexpected ir3 category in 3D shader");
        }
    }
    assert(seen_end == 1u);
    if (expect_bary_ei) {
        assert(bary_cnt == 4u && ei_cnt == 1u && last_bary_had_ei == 1u);
    } else {
        assert(bary_cnt == 0u && ei_cnt == 0u);
    }
}

/* Full simulated Adreno 750v2 Direct-Render 3D + 2D + CCU/UCHE pipeline */
struct sim_a750_3d {
    uint64_t sh_iova;
    uint64_t vb_iova;
    uint64_t rt_iova;
    uint64_t ccu_dst_iova;
    uint64_t uche_dst_iova;
    uint32_t regs[0x10000];
    uint32_t sh_mem[GG_A750_D3D_BO_BYTES / 4u];
    uint32_t vb_mem[GG_A750_D3D_BO_BYTES / 4u];
    uint32_t rt_mem[GG_A750_D3D_BO_BYTES / 4u];
    uint32_t ccu_buf[GG_A750_D3D_PIXELS];
    uint32_t uche_buf[GG_A750_D3D_PIXELS];
    uint32_t marker;
    uint32_t thread_mode;
    uint32_t seen_thread_both;
    uint32_t seen_bv_br_offset;
    uint32_t set_mode_zero;
    uint32_t skip_ib2_zero;
    uint32_t vis_override;
    uint32_t draw_states_disabled;
    uint32_t ccu_dirty;
    uint32_t uche_dirty;
    uint32_t draws_seen;
    uint32_t blits_seen;
    uint32_t ccu_cleans;
    uint32_t uche_cleans;
    uint32_t pad;
};

static uint32_t sim_read32(const struct sim_a750_3d *s, uint64_t addr)
{
    assert((addr & 3u) == 0u);
    if (addr >= s->sh_iova && addr + 4u <= s->sh_iova + GG_A750_D3D_BO_BYTES)
        return s->sh_mem[(addr - s->sh_iova) / 4u];
    if (addr >= s->vb_iova && addr + 4u <= s->vb_iova + GG_A750_D3D_BO_BYTES)
        return s->vb_mem[(addr - s->vb_iova) / 4u];
    if (addr >= s->rt_iova && addr + 4u <= s->rt_iova + GG_A750_D3D_BO_BYTES)
        return s->rt_mem[(addr - s->rt_iova) / 4u];
    assert(0 && "OOB GPU read");
    return 0u;
}

static void sim_run_ir3_3d(const struct sim_a750_3d *s, uint64_t sh_base,
                           uint32_t instrlen, uint32_t *gpr,
                           const float *vpc_v0, const float *vpc_v1, const float *vpc_v2,
                           float w1, float w2)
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
            uint32_t sk = GGU_CAST(uint32_t, (insn >> 53) & 3u);
            uint32_t dst = GGU_CAST(uint32_t, (insn >> 32) & 0xffu);
            if (sk == 2u)
                gpr[dst] = GGU_CAST(uint32_t, insn & 0xffffffffu);
            else if (sk == 0u)
                gpr[dst] = gpr[insn & 0xffu];
            else
                assert(0);
        } else if (cat == 2u) {
            uint32_t opc = GGU_CAST(uint32_t, (insn >> 53) & 0x3fu);
            uint32_t dst = GGU_CAST(uint32_t, (insn >> 32) & 0xffu);
            uint32_t inloc = GGU_CAST(uint32_t, insn & 0x7ffu);
            uint32_t ij_reg = GGU_CAST(uint32_t, (insn >> 16) & 0xffu);
            float i_w = u32_to_f32(gpr[ij_reg + 0u]);
            float j_w = u32_to_f32(gpr[ij_reg + 1u]);
            float val;
            assert(opc == 0x39u && inloc < 16u && vpc_v0 && vpc_v1 && vpc_v2);
            (void)w1;
            (void)w2;
            val = (1.0f - i_w - j_w) * vpc_v0[inloc] + i_w * vpc_v1[inloc] + j_w * vpc_v2[inloc];
            gpr[dst] = f32_to_u32(val);
        } else {
            assert(0);
        }
    }
    assert(ended == 1);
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

static void sim_exec_3d_draw(struct sim_a750_3d *s, uint32_t num_inst, uint32_t num_verts)
{
    uint64_t vs_base, fs_base, vb_base, rt_base;
    uint32_t vs_len, fs_len, vb_stride, vb_size, attr_cnt, out_cnt, out0, vpc0;
    uint32_t vpc_vs, pos_loc, vpc_ps, num_var, fs_out_reg, ij_reg;
    float vpc_out[3][16];
    float sx[3], sy[3], xoff, xsc, yoff, ysc, area;
    uint32_t v, a, c, px, py;

    assert(num_inst == 1u && num_verts == 3u);
    assert(s->marker == GG_A750_PM4_RM6_DIRECT_RENDER);
    assert(s->thread_mode == GG_A750_PM4_THREAD_BR);
    assert(s->seen_thread_both == 1u && s->seen_bv_br_offset == 1u);
    assert(s->set_mode_zero == 1u && s->skip_ib2_zero == 1u);
    assert(s->vis_override == 1u && s->draw_states_disabled == 1u);
    /* Verify critical A750 (FD750) direct-render registers */
    assert(s->regs[GG_A750_R_RB_BUFFER_CNTL] == GG_A750_VAL_RB_BUFFER_CNTL_SYSMEM);
    assert(s->regs[GG_A750_R_RB_CCU_CNTL] == GG_A750_VAL_RB_CCU_CNTL);
    assert(s->regs[GG_A750_R_RB_CCU_CACHE_CNTL] == GG_A750_VAL_RB_CCU_CACHE_SYSMEM);
    assert(s->regs[GG_A750_R_TPL1_BICUBIC_TABLE_0] == 0u);
    assert(s->regs[GG_A750_R_RB_UNKNOWN_8E09] == 0x7u);
    assert(s->regs[GG_A750_R_VPC_ATTR_BUF_GMEM_SIZE] == GG_A750_VAL_VPC_ATTR_BUF_SIZE);
    assert(s->regs[GG_A750_R_VPC_ATTR_BUF_GMEM_BASE] == GG_A750_VAL_VPC_ATTR_BUF_BASE);
    assert(s->regs[GG_A750_R_PC_ATTR_BUF_GMEM_SIZE] == GG_A750_VAL_VPC_ATTR_BUF_SIZE);
    assert(s->regs[GG_A750_R_VPC_SO_OVERRIDE] == 1u);
    assert(s->regs[GG_A750_R_SP_RENDER_CNTL] == 0u);
    assert(s->regs[GG_A750_R_SP_PS_MRT_CNTL] == 1u && s->regs[GG_A750_R_RB_PS_MRT_CNTL] == 1u);
    assert(s->regs[GG_A750_R_RB_MRT0_CONTROL] == GG_A750_VAL_RB_MRT_CTRL_RGBA);
    assert(s->regs[GG_A750_R_RB_MRT0_CONTROL + 2u] == GG_A750_FMT_8_8_8_8_UNORM);
    assert((s->regs[GG_A750_R_RB_MRT0_CONTROL + 3u] << 6) == GG_A750_D3D_PITCH_BYTES);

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
    attr_cnt = s->regs[GG_A750_R_VFD_CNTL_0] & 0x3fu;
    assert(attr_cnt == ((s->regs[GG_A750_R_VFD_CNTL_0] >> 8) & 0x3fu));
    assert(attr_cnt == 1u || attr_cnt == 2u);
    assert(vb_size >= num_verts * vb_stride && vb_stride == 32u);

    rt_base = GGU_CAST(uint64_t, s->regs[GG_A750_R_RB_MRT0_CONTROL + 5u]) |
              (GGU_CAST(uint64_t, s->regs[GG_A750_R_RB_MRT0_CONTROL + 6u]) << 32);
    assert(rt_base == s->rt_iova);

    /* Load existing DRAM contents into CCU before blending/rendering on top */
    memcpy(s->ccu_buf, s->rt_mem, sizeof(s->ccu_buf));
    s->ccu_dst_iova = rt_base;

    out_cnt = s->regs[GG_A750_R_SP_VS_OUTPUT_CNTL] & 0x3fu;
    out0 = s->regs[GG_A750_R_SP_VS_OUTPUT_0];
    vpc0 = s->regs[GG_A750_R_SP_VS_VPC_DEST_0];
    vpc_vs = s->regs[GG_A750_R_VPC_VS_CNTL];
    pos_loc = (vpc_vs >> 8) & 0xffu;
    vpc_ps = s->regs[GG_A750_R_VPC_PS_CNTL];
    num_var = vpc_ps & 0xffu;
    fs_out_reg = s->regs[GG_A750_R_SP_PS_OUTPUT_0] & 0xffu;
    ij_reg = s->regs[GG_A750_R_SP_REG_PROG_ID_0 + 1u] & 0xffu;

    /* Run VFD + SP_VS for all 3 vertices */
    memset(vpc_out, 0, sizeof(vpc_out));
    for (v = 0u; v < 3u; ++v) {
        uint32_t gpr[256];
        memset(gpr, 0, sizeof(gpr));
        for (a = 0u; a < attr_cnt; ++a) {
            uint32_t finst = s->regs[GG_A750_R_VFD_FETCH_INSTR_0 + a * 2u];
            uint32_t dcntl = s->regs[GG_A750_R_VFD_DEST_CNTL_0 + a];
            uint32_t off = (finst >> 5) & 0xfffu;
            uint32_t fmt = (finst >> 20) & 0xffu;
            uint32_t wmask = dcntl & 0xfu;
            uint32_t reg = (dcntl >> 4) & 0xffu;
            assert(fmt == GG_A750_VAL_FMT_RGBA32F && wmask == 0xfu);
            for (c = 0u; c < 4u; ++c)
                gpr[reg + c] = sim_read32(s, vb_base + GGU_CAST(uint64_t, v * vb_stride + off + c * 4u));
        }
        sim_run_ir3_3d(s, vs_base, vs_len, gpr, NULL, NULL, NULL, 0.0f, 0.0f);
        for (a = 0u; a < out_cnt; ++a) {
            uint32_t entry = (out0 >> (a * 16u)) & 0xffffu;
            uint32_t reg = entry & 0xffu;
            uint32_t mask = (entry >> 8) & 0xfu;
            uint32_t loc = (vpc0 >> (a * 8u)) & 0xffu;
            assert(mask == 0xfu && loc + 4u <= 16u);
            for (c = 0u; c < 4u; ++c)
                vpc_out[v][loc + c] = u32_to_f32(gpr[reg + c]);
        }
    }

    /* Viewport transform from GRAS_CL_VP0 */
    xoff = u32_to_f32(s->regs[GG_A750_R_GRAS_CL_VP0_XOFFSET + 0u]);
    xsc  = u32_to_f32(s->regs[GG_A750_R_GRAS_CL_VP0_XOFFSET + 1u]);
    yoff = u32_to_f32(s->regs[GG_A750_R_GRAS_CL_VP0_XOFFSET + 2u]);
    ysc  = u32_to_f32(s->regs[GG_A750_R_GRAS_CL_VP0_XOFFSET + 3u]);
    for (v = 0u; v < 3u; ++v) {
        float w = vpc_out[v][pos_loc + 3u];
        sx[v] = xsc * (vpc_out[v][pos_loc + 0u] / w) + xoff;
        sy[v] = ysc * (vpc_out[v][pos_loc + 1u] / w) + yoff;
    }
    area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sy[1] - sy[0]) * (sx[2] - sx[0]);
    assert(area > 0.0f);

    /* Rasterize 64x64 pixel centers -> SP_FS -> RB_MRT0 UNORM8 -> CCU */
    for (py = 0u; py < GG_A750_D3D_HEIGHT; ++py) {
        for (px = 0u; px < GG_A750_D3D_WIDTH; ++px) {
            float cx = GGU_CAST(float, px) + 0.5f;
            float cy = GGU_CAST(float, py) + 0.5f;
            float e0 = (sx[1] - sx[0]) * (cy - sy[0]) - (sy[1] - sy[0]) * (cx - sx[0]);
            float e1 = (sx[2] - sx[1]) * (cy - sy[1]) - (sy[2] - sy[1]) * (cx - sx[1]);
            float e2 = (sx[0] - sx[2]) * (cy - sy[2]) - (sy[0] - sy[2]) * (cx - sx[2]);
            if (e0 > 0.0f && e1 > 0.0f && e2 > 0.0f) {
                float w1 = e2 / area; /* weight of V1 */
                float w2 = e0 / area; /* weight of V2 */
                uint32_t gpr[256];
                uint32_t r8, g8, b8, a8;
                memset(gpr, 0, sizeof(gpr));
                if (num_var > 0u) {
                    assert(ij_reg != GG_A750_IR3_INVALID_REG);
                    assert((s->regs[GG_A750_R_GRAS_CL_INTERP_CNTL] & 1u) == 1u);
                    assert((s->regs[GG_A750_R_RB_INTERP_CNTL] & 0x401u) == 0x401u);
                    assert((s->regs[GG_A750_R_VPC_VARYING_LM_DIS_0] & 0xfu) == 0u);
                    gpr[ij_reg + 0u] = f32_to_u32(w1);
                    gpr[ij_reg + 1u] = f32_to_u32(w2);
                }
                sim_run_ir3_3d(s, fs_base, fs_len, gpr, vpc_out[0], vpc_out[1], vpc_out[2], w1, w2);
                r8 = clamp_unorm8(u32_to_f32(gpr[fs_out_reg + 0u]));
                g8 = clamp_unorm8(u32_to_f32(gpr[fs_out_reg + 1u]));
                b8 = clamp_unorm8(u32_to_f32(gpr[fs_out_reg + 2u]));
                a8 = clamp_unorm8(u32_to_f32(gpr[fs_out_reg + 3u]));
                s->ccu_buf[py * GG_A750_D3D_WIDTH + px] = (a8 << 24) | (b8 << 16) | (g8 << 8) | r8;
            }
        }
    }
    s->ccu_dirty = 1u;
    s->draws_seen++;
}

static void sim_exec_ib1(struct sim_a750_3d *s, const uint32_t *ib, uint32_t len)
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
            } else if (op == GG_A750_PM4_CP_BLIT && cnt == 1u) {
                uint32_t pix, k;
                uint64_t dst = GGU_CAST(uint64_t, s->regs[GG_A750_R_RB_A2D_DEST_BUFFER_BASE]) |
                               (GGU_CAST(uint64_t, s->regs[GG_A750_R_RB_A2D_DEST_BUFFER_BASE + 1u]) << 32);
                assert(ib[pos + 1u] == GG_A750_PM4_BLIT_OP_SCALE && s->marker == GG_A750_PM4_RM6_BLIT2DSCALE);
                assert((s->regs[GG_A750_R_RB_A2D_BLT_CNTL] & (1u << 7)) != 0u);
                pix = (s->regs[GG_A750_R_RB_A2D_CLEAR_COLOR_DW0 + 0u] & 0xffu) |
                      ((s->regs[GG_A750_R_RB_A2D_CLEAR_COLOR_DW0 + 1u] & 0xffu) << 8) |
                      ((s->regs[GG_A750_R_RB_A2D_CLEAR_COLOR_DW0 + 2u] & 0xffu) << 16) |
                      ((s->regs[GG_A750_R_RB_A2D_CLEAR_COLOR_DW0 + 3u] & 0xffu) << 24);
                s->ccu_dst_iova = dst;
                for (k = 0u; k < GG_A750_D3D_PIXELS; ++k)
                    s->ccu_buf[k] = pix;
                s->ccu_dirty = 1u;
                s->blits_seen++;
            } else if (op == GGU_PM4_CP_MEM_WRITE && cnt == 3u) {
                uint64_t addr = GGU_CAST(uint64_t, ib[pos + 1u]) |
                                (GGU_CAST(uint64_t, ib[pos + 2u]) << 32);
                uint64_t bc_base = s->vb_iova + GG_A750_D3D_OFF_BREADCRUMB;
                assert((addr & 3u) == 0u);
                assert(addr >= bc_base &&
                       addr + 4u <= bc_base + GGU_CAST(uint64_t, GG_A750_D3D_BC_COUNT * 4u));
                s->vb_mem[(addr - s->vb_iova) / 4u] = ib[pos + 3u];
            } else if (op == GG_A750_PM4_CP_DRAW_INDX_OFFSET && cnt == 3u) {
                assert(ib[pos + 1u] == GG_A750_PM4_DI_TRILIST_AUTO);
                sim_exec_3d_draw(s, ib[pos + 2u], ib[pos + 3u]);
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
    static struct sim_a750_3d sim;
    uint32_t ib[4096];
    uint32_t pos = 0u, i, lit = 0u, mis = 0u, bg_mis = 0u, flat_crc = 0u, grad_crc = 0u;
    uint32_t bc_last = 0u, bc_val = 0u, bc_mask = 0u;
    uint32_t vb_snapshot[24];

    memset(&sim, 0, sizeof(sim));
    sim.sh_iova = UINT64_C(0x43a04000);
    sim.vb_iova = UINT64_C(0x43a08000);
    sim.rt_iova = UINT64_C(0x43a0c000);

    /* 1. Build all 4 A750 3D ir3 shaders & audit ISA bit-patterns + (ei) + hazards */
    assert(gg_a750_draw3d_build_vs_flat(sim.sh_mem + (GG_A750_D3D_OFF_VS_FLAT / 4u),
                                        GG_A750_D3D_SHADER_DWORDS) == GGU_OK);
    assert(gg_a750_draw3d_build_fs_flat(sim.sh_mem + (GG_A750_D3D_OFF_FS_FLAT / 4u),
                                        GG_A750_D3D_SHADER_DWORDS) == GGU_OK);
    assert(gg_a750_draw3d_build_vs_grad(sim.sh_mem + (GG_A750_D3D_OFF_VS_GRAD / 4u),
                                        GG_A750_D3D_SHADER_DWORDS) == GGU_OK);
    assert(gg_a750_draw3d_build_fs_grad(sim.sh_mem + (GG_A750_D3D_OFF_FS_GRAD / 4u),
                                        GG_A750_D3D_SHADER_DWORDS) == GGU_OK);
    assert(gg_a750_draw3d_populate_vb(sim.vb_mem, GG_A750_D3D_BO_BYTES / 4u) == GGU_OK);

    audit_3d_ir3_shader(sim.sh_mem + (GG_A750_D3D_OFF_VS_FLAT / 4u), GG_A750_D3D_VS_FLAT_REAL_INSTRS, 8u, 0);
    audit_3d_ir3_shader(sim.sh_mem + (GG_A750_D3D_OFF_FS_FLAT / 4u), GG_A750_D3D_FS_FLAT_REAL_INSTRS, 4u, 0);
    audit_3d_ir3_shader(sim.sh_mem + (GG_A750_D3D_OFF_VS_GRAD / 4u), GG_A750_D3D_VS_GRAD_REAL_INSTRS, 16u, 0);
    audit_3d_ir3_shader(sim.sh_mem + (GG_A750_D3D_OFF_FS_GRAD / 4u), GG_A750_D3D_FS_GRAD_REAL_INSTRS, 8u, 1);

    /* 2. Pass A ("flat"): 64x64 2D clear + 3D flat triangle (0xff33aa55) + 13 CP breadcrumbs */
    memcpy(vb_snapshot, sim.vb_mem, sizeof(vb_snapshot));
    for (i = 0u; i < GG_A750_D3D_BC_COUNT; ++i)
        sim.vb_mem[(GG_A750_D3D_OFF_BREADCRUMB / 4u) + i] = 0u;
    for (i = 0u; i < GG_A750_D3D_PIXELS; ++i)
        sim.rt_mem[i] = GG_A750_D3D_SENTINEL;
    pos = 0u;
    assert(gg_a750_draw3d_build_ib1_bc(ib, 4096u, &pos,
                                       sim.sh_iova + GG_A750_D3D_OFF_VS_FLAT,
                                       sim.sh_iova + GG_A750_D3D_OFF_FS_FLAT,
                                       sim.vb_iova, sim.rt_iova,
                                       sim.vb_iova + GG_A750_D3D_OFF_BREADCRUMB,
                                       0, 1) == GGU_OK);
    assert(pos > 250u && pos < 1024u);
    sim_exec_ib1(&sim, ib, pos);
    assert(memcmp(vb_snapshot, sim.vb_mem, sizeof(vb_snapshot)) == 0);
    bc_mask = gg_a750_draw3d_read_bc_mask_vol(sim.vb_mem + (GG_A750_D3D_OFF_BREADCRUMB / 4u),
                                              &bc_last, &bc_val);
    assert(bc_last == GG_A750_D3D_BC_COUNT && bc_mask == GG_A750_D3D_BC_ALL_MASK &&
           bc_val == GG_A750_D3D_BC_TAG(GG_A750_D3D_BC_COUNT));
    assert(sim.blits_seen == 1u && sim.draws_seen == 1u &&
           sim.ccu_cleans == 2u && sim.uche_cleans == 2u &&
           sim.ccu_dirty == 0u && sim.uche_dirty == 0u);
    assert(gg_a750_draw3d_verify_flat_vol(sim.rt_mem, &lit, &mis, &bg_mis, &flat_crc) == 1);
    assert(lit == GG_A750_D3D_EXPECTED_LIT_PX && mis == 0u && bg_mis == 0u &&
           flat_crc == GG_A750_D3D_FLAT_EXPECTED_CRC);
    assert(sim.rt_mem[0] == GG_A750_D3D_BG_COLOR && sim.rt_mem[63] == GG_A750_D3D_BG_COLOR &&
           sim.rt_mem[63u * 64u] == GG_A750_D3D_BG_COLOR && sim.rt_mem[4095] == GG_A750_D3D_BG_COLOR);

    /* 3. Negative tamper checks on Pass A */
    sim.rt_mem[GG_A750_D3D_SAMPLE_CEN_Y * 64u + GG_A750_D3D_SAMPLE_CEN_X] ^= 1u;
    assert(gg_a750_draw3d_verify_flat_vol(sim.rt_mem, &lit, &mis, &bg_mis, NULL) == 0);
    assert(mis == 1u && bg_mis == 0u);
    sim.rt_mem[GG_A750_D3D_SAMPLE_CEN_Y * 64u + GG_A750_D3D_SAMPLE_CEN_X] ^= 1u;
    sim.rt_mem[0] ^= 1u;
    assert(gg_a750_draw3d_verify_flat_vol(sim.rt_mem, &lit, &mis, &bg_mis, NULL) == 0);
    assert(mis == 0u && bg_mis == 1u);

    /* 4. Pass B ("grad"): 64x64 2D clear + Gouraud RGB 3D triangle (VPC + bary.f (ei)) */
    pos = 0u;
    assert(gg_a750_draw3d_build_ib1(ib, 4096u, &pos,
                                    sim.sh_iova + GG_A750_D3D_OFF_VS_GRAD,
                                    sim.sh_iova + GG_A750_D3D_OFF_FS_GRAD,
                                    sim.vb_iova, sim.rt_iova, 1, 0) == GGU_OK);
    assert(pos > 150u && pos < 1024u);
    sim_exec_ib1(&sim, ib, pos);
    assert(sim.blits_seen == 2u && sim.draws_seen == 2u &&
           sim.ccu_cleans == 4u && sim.uche_cleans == 4u &&
           sim.ccu_dirty == 0u && sim.uche_dirty == 0u);
    assert(gg_a750_draw3d_verify_grad_vol(sim.rt_mem, &lit, &mis, &bg_mis, &grad_crc) == 1);
    assert(lit == GG_A750_D3D_EXPECTED_LIT_PX && mis == 0u && bg_mis == 0u && grad_crc == 0x8bf9c7e1u);

    /* 5. Negative tamper check on Pass B */
    sim.rt_mem[GG_A750_D3D_SAMPLE_RV_Y * 64u + GG_A750_D3D_SAMPLE_RV_X] = 0xff00ff00u;
    assert(gg_a750_draw3d_verify_grad_vol(sim.rt_mem, &lit, &mis, &bg_mis, NULL) == 0 && mis == 1u);

    /* 6. Parameter, alignment, and capacity rejection tests */
    assert(gg_a750_draw3d_build_vs_flat(NULL, 32u) == GGU_ERR_INVAL);
    assert(gg_a750_draw3d_build_fs_flat(sim.sh_mem, 8u) == GGU_ERR_INVAL);
    assert(gg_a750_draw3d_build_vs_grad(NULL, 32u) == GGU_ERR_INVAL);
    assert(gg_a750_draw3d_build_fs_grad(sim.sh_mem, 8u) == GGU_ERR_INVAL);
    assert(gg_a750_draw3d_populate_vb(sim.vb_mem, 16u) == GGU_ERR_INVAL);
    pos = 0u;
    assert(gg_a750_draw3d_build_ib1(ib, 4096u, &pos, sim.sh_iova + 64u, sim.sh_iova,
                                    sim.vb_iova, sim.rt_iova, 0, 1) == GGU_ERR_INVAL);
    pos = 0u;
    assert(gg_a750_draw3d_build_ib1(ib, 4096u, &pos, sim.sh_iova, sim.sh_iova,
                                    sim.vb_iova + 4u, sim.rt_iova, 0, 1) == GGU_ERR_INVAL);
    pos = 0u;
    assert(gg_a750_draw3d_build_ib1(ib, 4096u, &pos, sim.sh_iova, sim.sh_iova,
                                    sim.vb_iova, sim.rt_iova + 32u, 0, 1) == GGU_ERR_INVAL);
    pos = 0u;
    assert(gg_a750_draw3d_build_ib1(ib, 64u, &pos, sim.sh_iova, sim.sh_iova + 0x100u,
                                    sim.vb_iova, sim.rt_iova, 0, 1) == GGU_ERR_NOSPC);
    pos = 0u;
    assert(gg_a750_draw3d_build_ib1_bc(ib, 4096u, &pos, sim.sh_iova, sim.sh_iova + 0x100u,
                                       sim.vb_iova, sim.rt_iova,
                                       sim.vb_iova + GG_A750_D3D_OFF_BREADCRUMB + 2u,
                                       0, 1) == GGU_ERR_INVAL);
    pos = 0u;
    assert(gg_a750_draw3d_emit_bc(ib, 4096u, &pos, sim.vb_iova + GG_A750_D3D_OFF_BREADCRUMB, 0u)
           == GGU_ERR_INVAL);
    pos = 0u;
    assert(gg_a750_draw3d_emit_bc(ib, 4096u, &pos, sim.vb_iova + GG_A750_D3D_OFF_BREADCRUMB,
                                  GG_A750_D3D_BC_COUNT + 1u) == GGU_ERR_INVAL);
    pos = 0u;
    assert(gg_a750_draw3d_emit_draw(ib, 4096u, &pos, 0u, 3u) == GGU_ERR_INVAL);

    printf("ios16_gpu_a750_draw3d: PASS (lit=%u flat_crc=0x%08x grad_crc=0x%08x bc_last=%u bc_mask=0x%x ir3_hazards=0 prot_hits=0)\n",
           lit, flat_crc, grad_crc, bc_last, bc_mask);
    return 0;
}
