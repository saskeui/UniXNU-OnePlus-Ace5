/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Standalone C11/C++14 unit test for Adreno 750v2 (FD750, A7XX gen3)
 * Milestone G6 Programmable SP Compute Engine (ios16/gpu/giulia_gpu_a750_compute.h):
 *   1. Exact Mesa ir3.xml bit-pattern + field decoder verification on Pass A & B
 *   2. Static ir3 pipeline hazard analyzer (ALU->ALU >= 3, ALU->MEM >= 6, (sy))
 *   3. Exact 48-range gen7_9_0 CP_PROTECT_REG non-collision audit on all PKT4s
 *   4. Full PM4 PKT4/PKT7 odd-parity & framing audit on Pass A & Pass B IB1s
 *   5. End-to-end simulated A750 SP compute execution (64 & 256 fibers + UCHE flush)
 *   6. Negative-path tamper, alignment, capacity, and parameter validation tests
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../ios16/gpu/giulia_gpu_a750_compute.h"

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

/* Verify Mesa ir3.xml exact fixed-bit match/mask AND static pipeline hazards
 * (ALU->ALU >= 3 intervening cycles, ALU->MEM >= 6 intervening cycles, (sy)). */
static void audit_ir3_shader(const uint32_t *sh_dw, uint32_t expected_real_instrs)
{
    uint32_t ready_alu[256];
    uint32_t ready_mem[256];
    uint8_t pending_ldg[256];
    uint8_t pending_stg = 0u;
    uint32_t cyc = 100u; /* base cycle so pre-populated inputs are ready */
    uint32_t i, r, seen_end = 0u;

    for (r = 0u; r < 256u; ++r) {
        ready_alu[r] = 0u;
        ready_mem[r] = 0u;
        pending_ldg[r] = 0u;
    }

    for (i = 0u; i < GG_A750_CS_SHADER_INSTRS_PADDED; ++i) {
        uint64_t insn = load_insn(sh_dw, i);
        uint32_t cat = GGU_CAST(uint32_t, (insn >> 61) & 7u);
        uint32_t sy = GGU_CAST(uint32_t, (insn >> 60) & 1u);

        if (seen_end) {
            /* All trailing padding words must be pure 0 (nop) */
            assert(insn == 0u);
            continue;
        }

        if (sy) {
            for (r = 0u; r < 256u; ++r)
                pending_ldg[r] = 0u;
            pending_stg = 0u;
        }

        if (cat == 0u) {
            uint32_t opc = GGU_CAST(uint32_t, (insn >> 55) & 0xfu);
            uint32_t rpt = GGU_CAST(uint32_t, (insn >> 40) & 7u);
            if (opc == 0u) { /* nop */
                assert((insn & UINT64_C(0xe7fee8f800000000)) == UINT64_C(0x0000000000000000));
                cyc += 1u + rpt;
            } else if (opc == 6u) { /* end */
                assert((insn & UINT64_C(0xe7fee8f800000000)) == UINT64_C(0x0300000000000000));
                assert(pending_stg == 0u);
                for (r = 0u; r < 256u; ++r)
                    assert(pending_ldg[r] == 0u);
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
            assert(src_type == 3u && dst_type == 3u); /* u32->u32 */
            if (src_kind == 2u) { /* mov-immed */
                assert((insn & UINT64_C(0xe660000000000000)) == UINT64_C(0x2040000000000000));
            } else if (src_kind == 1u) { /* mov-const */
                assert((insn & UINT64_C(0xe6600000fffff800)) == UINT64_C(0x2020000000000000));
            } else {
                assert(0 && "unexpected cat1 mov form");
            }
            assert(dst < 16u); /* r0..r3 footprint */
            ready_alu[dst] = cyc + 4u;
            ready_mem[dst] = cyc + 7u;
            cyc += 1u;
        } else if (cat == 2u) {
            uint32_t opc = GGU_CAST(uint32_t, (insn >> 53) & 0x3fu);
            uint32_t full = GGU_CAST(uint32_t, (insn >> 52) & 1u);
            uint32_t src2_r = GGU_CAST(uint32_t, (insn >> 51) & 1u);
            uint32_t dst_conv = GGU_CAST(uint32_t, (insn >> 46) & 1u);
            uint32_t src1_r = GGU_CAST(uint32_t, (insn >> 43) & 1u);
            uint32_t rpt = GGU_CAST(uint32_t, (insn >> 40) & 3u);
            uint32_t dst = GGU_CAST(uint32_t, (insn >> 32) & 0xffu);
            uint32_t s1 = GGU_CAST(uint32_t, insn & 0xffffu);
            uint32_t s2 = GGU_CAST(uint32_t, (insn >> 16) & 0xffffu);
            uint32_t post_nops = src1_r | (src2_r << 1);
            assert(full == 1u && dst_conv == 0u && rpt == 0u);
            assert(opc == GG_A750_IR3_OPC_ADD_U || opc == GG_A750_IR3_OPC_XOR_B ||
                   opc == GG_A750_IR3_OPC_MUL_U24 || opc == GG_A750_IR3_OPC_SHL_B);
            if (((s1 >> 11) & 7u) == 0u) {
                uint32_t sr = s1 & 0xffu;
                assert(!pending_ldg[sr]);
                assert(cyc >= ready_alu[sr]);
            }
            if (((s2 >> 11) & 7u) == 0u) {
                uint32_t sr = s2 & 0xffu;
                assert(!pending_ldg[sr]);
                assert(cyc >= ready_alu[sr]);
            }
            assert(dst < 16u);
            ready_alu[dst] = cyc + 4u;
            ready_mem[dst] = cyc + 7u;
            cyc += 1u + post_nops;
        } else if (cat == 6u) {
            uint32_t opc = GGU_CAST(uint32_t, (insn >> 54) & 0x1fu);
            uint32_t typ = GGU_CAST(uint32_t, (insn >> 49) & 7u);
            assert(typ == 3u); /* u32 */
            if (opc == 0u) { /* ldg */
                uint32_t addr = GGU_CAST(uint32_t, (insn >> 14) & 0xffu);
                uint32_t dst = GGU_CAST(uint32_t, (insn >> 32) & 0xffu);
                uint32_t sz = GGU_CAST(uint32_t, (insn >> 24) & 7u);
                assert((insn & UINT64_C(0xe7f1ff00f8c00001)) == UINT64_C(0xc000000000800001));
                assert(sz == 1u && addr + 1u < 16u && dst < 16u);
                assert(cyc >= ready_mem[addr] && cyc >= ready_mem[addr + 1u]);
                assert(!pending_ldg[addr] && !pending_ldg[addr + 1u]);
                pending_ldg[dst] = 1u;
                cyc += 1u;
            } else if (opc == 3u) { /* stg */
                uint32_t addr = GGU_CAST(uint32_t, (insn >> 41) & 0xffu);
                uint32_t val = GGU_CAST(uint32_t, (insn >> 1) & 0xffu);
                uint32_t sz = GGU_CAST(uint32_t, (insn >> 24) & 7u);
                assert((insn & UINT64_C(0xe7f00000f8ffc001)) == UINT64_C(0xc0c0000000800000));
                assert(((insn >> 40) & 1u) == 1u); /* DST_OFF=1 */
                assert(sz == 1u && addr + 1u < 16u && val < 16u);
                assert(cyc >= ready_mem[addr] && cyc >= ready_mem[addr + 1u] && cyc >= ready_mem[val]);
                assert(!pending_ldg[addr] && !pending_ldg[addr + 1u] && !pending_ldg[val]);
                pending_stg = 1u;
                cyc += 1u;
            } else {
                assert(0 && "unexpected cat6 opcode");
            }
        } else {
            assert(0 && "unexpected ir3 category");
        }
    }
    assert(seen_end == 1u);
}

/* Simulated A750 GPU memory + SP compute executor */
struct sim_a750_cs {
    uint64_t sh_iova;
    uint64_t src_iova;
    uint64_t dst_iova;
    uint64_t uche_addrs[512];
    uint32_t regs[0x10000];
    uint32_t consts[256];
    uint32_t sh_mem[GG_A750_CS_BO_BYTES / 4u];
    uint32_t src_mem[GG_A750_CS_BO_BYTES / 4u];
    uint32_t dst_mem[GG_A750_CS_BO_BYTES / 4u];
    uint32_t uche_vals[512];
    uint32_t marker;
    uint32_t cache_clean_seen;
    uint32_t cache_inv_seen;
    uint32_t exec_cs_seen;
    uint32_t load_state_seen;
    uint32_t uche_count;
};

static uint32_t sim_read32(const struct sim_a750_cs *s, uint64_t addr)
{
    assert((addr & 3u) == 0u);
    if (addr >= s->sh_iova && addr + 4u <= s->sh_iova + GG_A750_CS_BO_BYTES)
        return s->sh_mem[(addr - s->sh_iova) / 4u];
    if (addr >= s->src_iova && addr + 4u <= s->src_iova + GG_A750_CS_BO_BYTES)
        return s->src_mem[(addr - s->src_iova) / 4u];
    if (addr >= s->dst_iova && addr + 4u <= s->dst_iova + GG_A750_CS_BO_BYTES)
        return s->dst_mem[(addr - s->dst_iova) / 4u];
    assert(0 && "OOB GPU read");
    return 0u;
}

static void sim_write32_uche(struct sim_a750_cs *s, uint64_t addr, uint32_t val)
{
    assert((addr & 3u) == 0u);
    assert(addr >= s->dst_iova && addr + 4u <= s->dst_iova + GG_A750_CS_BO_BYTES);
    assert(s->uche_count < 512u);
    s->uche_addrs[s->uche_count] = addr;
    s->uche_vals[s->uche_count] = val;
    s->uche_count++;
}

static void sim_flush_uche(struct sim_a750_cs *s)
{
    uint32_t i;
    for (i = 0u; i < s->uche_count; ++i) {
        uint64_t addr = s->uche_addrs[i];
        s->dst_mem[(addr - s->dst_iova) / 4u] = s->uche_vals[i];
    }
    s->uche_count = 0u;
}

static uint32_t eval_multisrc(const uint32_t *gpr, uint32_t ms)
{
    uint32_t kind = (ms >> 11) & 7u;
    if (kind == 0u)
        return gpr[ms & 0xffu];
    if (kind == 4u) {
        uint32_t imm = ms & 0x7ffu;
        if (imm & 0x400u)
            imm |= 0xfffff800u;
        return imm;
    }
    assert(0 && "unsupported multisrc kind");
    return 0u;
}

static void sim_run_compute_dispatch(struct sim_a750_cs *s, uint32_t gx, uint32_t gy, uint32_t gz)
{
    uint64_t sh_base = GGU_CAST(uint64_t, s->regs[GG_A750_R_SP_CS_BASE]) |
                       (GGU_CAST(uint64_t, s->regs[GG_A750_R_SP_CS_BASE + 1u]) << 32);
    uint32_t instrlen = s->regs[GG_A750_R_SP_CS_INSTR_SIZE];
    uint32_t nd0 = s->regs[GG_A750_R_SP_CS_NDRANGE_0];
    uint32_t nd7 = s->regs[GG_A750_R_SP_CS_NDRANGE_7];
    uint32_t wie0 = s->regs[GG_A750_R_SP_CS_WIE_CNTL_0];
    uint32_t local_x = ((nd0 >> 2) & 0x3ffu) + 1u;
    uint32_t local_y = ((nd0 >> 12) & 0x3ffu) + 1u;
    uint32_t local_z = ((nd0 >> 22) & 0x3ffu) + 1u;
    uint32_t wgid_reg = wie0 & 0xffu;
    uint32_t lid_reg = (wie0 >> 24) & 0xffu;
    uint32_t wg, lid;

    assert(s->marker == GG_A750_PM4_RM6_COMPUTE);
    assert(s->regs[GG_A750_R_SP_CS_CONFIG] == GG_A750_VAL_SP_CS_CONFIG_EN);
    assert(s->regs[GG_A750_R_SP_CS_CONST_CONFIG] == GG_A750_VAL_SP_CS_CONST_CONFIG_4);
    assert(s->regs[GG_A750_R_SP_CS_CNTL_0] == GG_A750_VAL_SP_CS_CNTL_0_R4);
    assert(s->regs[GG_A750_R_SP_CS_CNTL_1] == GG_A750_VAL_SP_CS_CNTL_1);
    assert(s->regs[GG_A750_R_SP_CS_WGE_CNTL] == GG_A750_VAL_SP_CS_WGE_CNTL_1D);
    assert(s->regs[GG_A750_R_SP_CS_WIE_CNTL_1] == GG_A750_VAL_SP_CS_WIE_CNTL_1_LIN);
    assert(s->regs[GG_A750_R_SP_MODE_CNTL] == GG_A750_VAL_SP_MODE_CNTL);
    assert(s->regs[GG_A750_R_SP_CS_PROGRAM_COUNTER_OFF] == 0u);
    assert(nd7 == (((local_x - 1u) << 2) | ((local_y - 1u) << 12) | ((local_z - 1u) << 22)));
    assert(s->regs[GG_A750_R_SP_CS_NDRANGE_0 + 1u] == local_x * gx);
    assert(s->regs[GG_A750_R_SP_CS_KERNEL_GROUP_X] == gx && gy == 1u && gz == 1u);
    assert(local_y == 1u && local_z == 1u && instrlen > 0u && instrlen <= 127u);

    for (wg = 0u; wg < gx; ++wg) {
        for (lid = 0u; lid < local_x; ++lid) {
            uint32_t gpr[256];
            uint32_t pc;
            int ended = 0;
            memset(gpr, 0, sizeof(gpr));
            if (lid_reg != GG_A750_IR3_INVALID_REG) {
                gpr[lid_reg + 0u] = lid;
                gpr[lid_reg + 1u] = 0u;
                gpr[lid_reg + 2u] = 0u;
            }
            if (wgid_reg != GG_A750_IR3_INVALID_REG) {
                gpr[wgid_reg + 0u] = wg;
                gpr[wgid_reg + 1u] = 0u;
                gpr[wgid_reg + 2u] = 0u;
            }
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
                    uint32_t src_kind = GGU_CAST(uint32_t, (insn >> 53) & 3u);
                    uint32_t dst = GGU_CAST(uint32_t, (insn >> 32) & 0xffu);
                    if (src_kind == 2u) {
                        gpr[dst] = GGU_CAST(uint32_t, insn & 0xffffffffu);
                    } else if (src_kind == 1u) {
                        uint32_t cid = GGU_CAST(uint32_t, insn & 0x7ffu);
                        assert(cid < 256u);
                        gpr[dst] = s->consts[cid];
                    } else {
                        assert(0);
                    }
                } else if (cat == 2u) {
                    uint32_t opc = GGU_CAST(uint32_t, (insn >> 53) & 0x3fu);
                    uint32_t dst = GGU_CAST(uint32_t, (insn >> 32) & 0xffu);
                    uint32_t a = eval_multisrc(gpr, GGU_CAST(uint32_t, insn & 0xffffu));
                    uint32_t b = eval_multisrc(gpr, GGU_CAST(uint32_t, (insn >> 16) & 0xffffu));
                    if (opc == GG_A750_IR3_OPC_ADD_U)
                        gpr[dst] = a + b;
                    else if (opc == GG_A750_IR3_OPC_XOR_B)
                        gpr[dst] = a ^ b;
                    else if (opc == GG_A750_IR3_OPC_SHL_B)
                        gpr[dst] = a << (b & 31u);
                    else if (opc == GG_A750_IR3_OPC_MUL_U24)
                        gpr[dst] = (a & 0x00ffffffu) * (b & 0x00ffffffu);
                    else
                        assert(0);
                } else if (cat == 6u) {
                    uint32_t opc = GGU_CAST(uint32_t, (insn >> 54) & 0x1fu);
                    if (opc == 0u) {
                        uint32_t ar = GGU_CAST(uint32_t, (insn >> 14) & 0xffu);
                        uint32_t dst = GGU_CAST(uint32_t, (insn >> 32) & 0xffu);
                        uint64_t va = GGU_CAST(uint64_t, gpr[ar]) | (GGU_CAST(uint64_t, gpr[ar + 1u]) << 32);
                        gpr[dst] = sim_read32(s, va);
                    } else if (opc == 3u) {
                        uint32_t ar = GGU_CAST(uint32_t, (insn >> 41) & 0xffu);
                        uint32_t vr = GGU_CAST(uint32_t, (insn >> 1) & 0xffu);
                        uint64_t va = GGU_CAST(uint64_t, gpr[ar]) | (GGU_CAST(uint64_t, gpr[ar + 1u]) << 32);
                        sim_write32_uche(s, va, gpr[vr]);
                    } else {
                        assert(0);
                    }
                } else {
                    assert(0);
                }
            }
            assert(ended == 1);
        }
    }
    s->exec_cs_seen++;
}

static void sim_exec_ib1(struct sim_a750_cs *s, const uint32_t *ib, uint32_t len)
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
            } else if (op == GG_A750_PM4_CP_LOAD_STATE6_FRAG && cnt >= 3u) {
                uint32_t w0 = ib[pos + 1u];
                uint32_t dst_off = w0 & 0x3fffu;
                uint32_t st = (w0 >> 14) & 3u;
                uint32_t ssrc = (w0 >> 16) & 3u;
                uint32_t sb = (w0 >> 18) & 0xfu;
                uint32_t nunits = (w0 >> 22) & 0x3ffu;
                uint32_t k;
                assert(st == GG_A750_ST6_CONSTANTS && ssrc == GG_A750_SS6_DIRECT &&
                       sb == GG_A750_SB6_CS_SHADER);
                assert(ib[pos + 2u] == 0u && ib[pos + 3u] == 0u);
                assert(cnt == 3u + nunits * 4u);
                for (k = 0u; k < nunits * 4u; ++k) {
                    assert(dst_off * 4u + k < 256u);
                    s->consts[dst_off * 4u + k] = ib[pos + 4u + k];
                }
                s->load_state_seen++;
            } else if (op == GG_A750_PM4_CP_EXEC_CS && cnt == 4u) {
                assert(ib[pos + 1u] == 0u);
                sim_run_compute_dispatch(s, ib[pos + 2u], ib[pos + 3u], ib[pos + 4u]);
            } else if (op == GGU_PM4_CP_EVENT_WRITE && cnt == 1u) {
                uint32_t ev = ib[pos + 1u] & 0xffu;
                if (ev == GG_A750_EV_CACHE_CLEAN) {
                    sim_flush_uche(s);
                    s->cache_clean_seen++;
                } else if (ev == GG_A750_EV_CACHE_INVALIDATE7) {
                    s->cache_inv_seen++;
                }
            }
            pos += 1u + cnt;
        }
    }
}

int main(void)
{
    static struct sim_a750_cs sim;
    uint32_t ib[512];
    uint32_t pos = 0u, i, mis = 0u, fidx = 0u, fval = 0u, crc = 0u;
    uint32_t exp_core[GG_A750_CS_CORE_WORDS];
    uint32_t exp_const[GG_A750_CS_CONST_WORDS];

    memset(&sim, 0, sizeof(sim));
    sim.sh_iova = UINT64_C(0x43a04000);
    sim.src_iova = UINT64_C(0x43a08000);
    sim.dst_iova = UINT64_C(0x43a0c000);

    /* 1. Build both A750 ir3 shaders & audit ISA bit-patterns + static hazards */
    assert(gg_a750_compute_build_core_shader(sim.sh_mem, GG_A750_CS_SHADER_DWORDS,
                                             sim.src_iova, sim.dst_iova,
                                             GG_A750_CS_MUL_KEY, GG_A750_CS_XOR_KEY) == GGU_OK);
    assert(gg_a750_compute_build_const_shader(sim.sh_mem + (GG_A750_CS_SHADER_B_OFFSET / 4u),
                                              GG_A750_CS_SHADER_DWORDS) == GGU_OK);
    audit_ir3_shader(sim.sh_mem, GG_A750_CS_CORE_REAL_INSTRS);
    audit_ir3_shader(sim.sh_mem + (GG_A750_CS_SHADER_B_OFFSET / 4u), GG_A750_CS_CONST_REAL_INSTRS);

    /* 2. Pass A ("core"): 1x64 threads, cold-start preamble + CP_EXEC_CS + UCHE flush */
    for (i = 0u; i < GG_A750_CS_CORE_WORDS; ++i) {
        sim.src_mem[i] = gg_a750_compute_core_input(i);
        sim.dst_mem[i] = GG_A750_CS_SENTINEL_CORE;
        exp_core[i] = gg_a750_compute_core_expected(i, sim.src_mem[i],
                                                    GG_A750_CS_MUL_KEY, GG_A750_CS_XOR_KEY);
    }
    pos = 0u;
    assert(gg_a750_compute_build_core_ib1(ib, 512u, &pos, sim.sh_iova, 1) == GGU_OK);
    assert(pos > 60u && pos < 256u);
    sim_exec_ib1(&sim, ib, pos);
    assert(sim.exec_cs_seen == 1u && sim.load_state_seen == 0u &&
           sim.cache_clean_seen == 1u && sim.cache_inv_seen == 2u && sim.uche_count == 0u);
    assert(gg_a750_compute_verify_words(sim.dst_mem, exp_core, GG_A750_CS_CORE_WORDS,
                                        &mis, &fidx, &fval, &crc) == 1);
    assert(mis == 0u && crc != 0u);
    assert(gg_a750_compute_verify_core_vol(sim.dst_mem, GG_A750_CS_CORE_WORDS,
                                           GG_A750_CS_MUL_KEY, GG_A750_CS_XOR_KEY,
                                           &mis, NULL, NULL, NULL) == 1 && mis == 0u);

    /* 3. Negative check: tamper 1 output word and ensure verifier catches it */
    sim.dst_mem[37] ^= 1u;
    assert(gg_a750_compute_verify_core_vol(sim.dst_mem, GG_A750_CS_CORE_WORDS,
                                           GG_A750_CS_MUL_KEY, GG_A750_CS_XOR_KEY,
                                           &mis, &fidx, &fval, NULL) == 0);
    assert(mis == 1u && fidx == 37u && fval == (exp_core[37] ^ 1u));

    /* 4. Pass B ("const"): 4x64=256 threads, CP_LOAD_STATE6_FRAG + WGIDCONSTID r48.x */
    for (i = 0u; i < GG_A750_CS_CONST_WORDS; ++i) {
        sim.src_mem[i] = gg_a750_compute_const_input(i);
        sim.dst_mem[i] = GG_A750_CS_SENTINEL_CONST;
        exp_const[i] = gg_a750_compute_const_expected(i, sim.src_mem[i],
                                                      GG_A750_CS_MUL_KEY, GG_A750_CS_XOR_KEY,
                                                      GG_A750_CS_ADD_BIAS);
    }
    pos = 0u;
    assert(gg_a750_compute_build_const_ib1(ib, 512u, &pos,
                                           sim.sh_iova + GG_A750_CS_SHADER_B_OFFSET,
                                           sim.src_iova, sim.dst_iova,
                                           GG_A750_CS_MUL_KEY, GG_A750_CS_XOR_KEY,
                                           GG_A750_CS_ADD_BIAS, 0) == GGU_OK);
    assert(pos > 50u && pos < 256u);
    sim_exec_ib1(&sim, ib, pos);
    assert(sim.exec_cs_seen == 2u && sim.load_state_seen == 1u &&
           sim.cache_clean_seen == 2u && sim.uche_count == 0u);
    assert(gg_a750_compute_verify_words(sim.dst_mem, exp_const, GG_A750_CS_CONST_WORDS,
                                        &mis, &fidx, &fval, &crc) == 1);
    assert(mis == 0u && crc != 0u);
    assert(gg_a750_compute_verify_const_vol(sim.dst_mem, GG_A750_CS_CONST_WORDS,
                                            GG_A750_CS_MUL_KEY, GG_A750_CS_XOR_KEY,
                                            GG_A750_CS_ADD_BIAS,
                                            &mis, NULL, NULL, NULL) == 1 && mis == 0u);

    /* 5. Parameter, alignment, and capacity rejection tests */
    assert(gg_a750_compute_build_core_shader(NULL, 64u, sim.src_iova, sim.dst_iova, 1u, 1u) == GGU_ERR_INVAL);
    assert(gg_a750_compute_build_core_shader(sim.sh_mem, 10u, sim.src_iova, sim.dst_iova, 1u, 1u) == GGU_ERR_INVAL);
    assert(gg_a750_compute_build_core_shader(sim.sh_mem, 64u, sim.src_iova + 2u, sim.dst_iova, 1u, 1u) == GGU_ERR_INVAL);
    assert(gg_a750_compute_build_core_shader(sim.sh_mem, 64u, sim.src_iova, sim.dst_iova, 0x01000000u, 1u) == GGU_ERR_INVAL);
    assert(gg_a750_compute_build_const_shader(NULL, 64u) == GGU_ERR_INVAL);
    pos = 0u;
    assert(gg_a750_compute_build_core_ib1(ib, 512u, &pos, sim.sh_iova + 64u, 1) == GGU_ERR_INVAL); /* unaligned shader_iova */
    pos = 0u;
    assert(gg_a750_compute_build_core_ib1(ib, 12u, &pos, sim.sh_iova, 1) == GGU_ERR_NOSPC); /* tiny cap */
    pos = 0u;
    assert(gg_a750_compute_emit_exec_cs(ib, 512u, &pos, 0u, 1u, 1u) == GGU_ERR_INVAL);
    pos = 0u;
    assert(gg_a750_compute_emit_load_consts(ib, 512u, &pos, 0u, exp_core, 0u) == GGU_ERR_INVAL);

    printf("ios16_gpu_a750_compute: PASS (core=64w const=256w ir3_hazards=0 prot_hits=0 crc=0x%08x)\n",
           crc);
    return 0;
}
