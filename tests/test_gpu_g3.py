"""Wave 2/3 Milestone G3 verification: gpu.cmddb, gpu.gmu.probe, gpu.a750.start, patch chain & sizeof(GiuliaGPU)."""
from pathlib import Path
import hashlib
import os
import re
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from ios16_sources import include_flags
from ios16_gpu_patch import gpu_patch


HARNESS = r'''
#include <cassert>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

typedef uint64_t IOByteCount;
typedef uint32_t IOOptionBits;
enum {
    kIODirectionIn = 1,
    kIODirectionInOut = 3,
    kIOMemoryMapperNone = 0x800,
    kIOMapInhibitCache = 0x100,
    kIOMapReadOnly = 0x200,
    kIOMapWriteCombineCache = 0x500
};

static std::vector<std::string> g_logs;
static int g_live_descs = 0;
static int g_live_maps = 0;
static int g_live_bufs = 0;
static int g_live_allocs = 0;
static size_t g_live_bytes = 0;
static unsigned g_delay_calls = 0;
static unsigned g_last_delay_us = 0;
static bool g_fail_map = false;
static int g_debug_bootarg = 0;
static bool g_ib1_drop_write = false;
static uint64_t g_mock_mach_time = 0x1000000ULL;
static int g_live_locks = 0;
static int g_live_ucs = 0;

static uint8_t g_cmd_db_buf[0x20000];
static uint32_t g_gmu_win[0x4000 / 4];
static uint32_t g_a750_gcc[0x1000 / 4];
static uint32_t g_a750_gpucc[0x9800 / 4];
static uint32_t g_a750_smmu[0x40000 / 4];
static uint32_t g_a750_gmu[0x37000 / 4];
static uint32_t g_a750_rscc[0x4000 / 4];
static uint32_t g_a750_pdc[0x4000 / 4];
static uint32_t g_a750_gpu[0x40000 / 4];
static uint8_t g_a750_zap_carveout[0x2000];
static std::vector<uint32_t *> g_live_4k_bufs;
struct DmaSeg { uint64_t pa; uint8_t *cpu; size_t len; };
static std::vector<DmaSeg> g_live_dma_segs;
struct IOBufferMemoryDescriptor;
static std::vector<IOBufferMemoryDescriptor *> g_all_host_bufs;
static uint64_t g_next_host_pa = 0x8cb800000ULL;
static uint32_t g_a750_hfi_ram[0x12000 / 4];
static uint32_t g_a750_log_ram[0x10000 / 4];
static uint32_t g_a750_vrb_ram[0x4000 / 4];
static uint64_t g_a750_table_ram[0x80000 / 8];
static uint64_t g_a750_gputable_ram[0x80000 / 8];
static uint64_t g_aon_ticks = 0x00000001fffffe00ULL;
static uint64_t g_aon_step = 19200ULL;
static uint32_t g_gcc_cfg = 0x80000003u;
static uint32_t g_cx_gdsc = 0xf822f800u;
static uint32_t g_cx_hw = 0x80000202u;
static uint32_t g_gx_gdsc = 0x00000001u;
static uint32_t g_pll1 = 0xc0000007u;
static uint32_t g_gmu_rcg_cmd = 0x00000000u;
static uint32_t g_gmu_rcg_cfg = 0x00000303u;
static uint32_t g_gmu_cbcr = 0x00002001u;
static uint32_t g_hub_cbcr = 0x00000000u;
static uint32_t g_hub_rcg_cmd = 0x00000000u;
static uint32_t g_hub_rcg_cfg = 0x00000505u;
static uint32_t g_smmu_clk = 0x00000001u;
static uint32_t g_smmu_scr0 = 0x00200000u;
static uint32_t g_smmu_id0 = 0x4c017e18u;
static uint32_t g_smmu_id1 = 0x40000016u;
static uint32_t g_smmu_id2 = 0x00005511u;
static uint32_t g_smmu_gfsr = 0x00000000u;
static unsigned g_desc_creates = 0;
static unsigned g_reg_reads = 0;

static int PE_parse_boot_argn(const char *name, void *out, int len)
{
    if (!strcmp(name, "giulia_debug") && len == (int)sizeof(int)) {
        *(int *)out = g_debug_bootarg;
        return g_debug_bootarg ? 1 : 0;
    }
    return 0;
}

extern "C" int giulia_gpu_cache_publish(const void *p, size_t n)
{
    return (p && n) ? 1 : 0;
}

struct PresentTileCall {
    unsigned src_w, src_h, dst_x, dst_y, scale, border_px;
    uint32_t border_bgra;
    std::vector<uint32_t> rgba;
};
static std::vector<PresentTileCall> g_present_calls;
static std::vector<PresentTileCall> g_overlay_calls;
static unsigned g_overlay_clear_calls = 0u;
extern "C" int giulia_screen_present_rgba_tile(const uint32_t *rgba,
                                               unsigned src_w, unsigned src_h,
                                               unsigned dst_x, unsigned dst_y,
                                               unsigned scale,
                                               unsigned border_px,
                                               uint32_t border_bgra)
{
    if (!rgba || !src_w || !src_h || !scale || scale > 16u || border_px > 32u) return 0;
    if (dst_x < border_px || dst_y < border_px) return 0;
    if ((uint64_t)dst_x + (uint64_t)src_w * scale + border_px > 1264u ||
        (uint64_t)dst_y + (uint64_t)src_h * scale + border_px > 2780u) return 0;
    PresentTileCall call;
    call.src_w = src_w;
    call.src_h = src_h;
    call.dst_x = dst_x;
    call.dst_y = dst_y;
    call.scale = scale;
    call.border_px = border_px;
    call.border_bgra = border_bgra;
    call.rgba.assign(rgba, rgba + (size_t)src_w * src_h);
    g_present_calls.push_back(std::move(call));
    return 1;
}
extern "C" int giulia_screen_set_overlay_tile(const uint32_t *rgba,
                                              unsigned src_w, unsigned src_h,
                                              unsigned dst_x, unsigned dst_y,
                                              unsigned scale,
                                              unsigned border_px,
                                              uint32_t border_bgra)
{
    if (!rgba || !src_w || !src_h || src_w > 64u || src_h > 64u ||
        !scale || scale > 16u || border_px > 32u) return 0;
    if (dst_x < border_px || dst_y < border_px) return 0;
    if ((uint64_t)dst_x + (uint64_t)src_w * scale + border_px > 1264u ||
        (uint64_t)dst_y + (uint64_t)src_h * scale + border_px > 2780u) return 0;
    PresentTileCall call;
    call.src_w = src_w;
    call.src_h = src_h;
    call.dst_x = dst_x;
    call.dst_y = dst_y;
    call.scale = scale;
    call.border_px = border_px;
    call.border_bgra = border_bgra;
    call.rgba.assign(rgba, rgba + (size_t)src_w * src_h);
    g_overlay_calls.push_back(call);
    g_present_calls.push_back(std::move(call));
    return 1;
}
extern "C" void giulia_screen_clear_overlay(void)
{
    g_overlay_calls.clear();
    g_overlay_clear_calls++;
}

static void sync_aon_window()
{
    g_gmu_win[0x2200 / 4] = (uint32_t)(g_aon_ticks & 0xffffffffu);
    g_gmu_win[0x2204 / 4] = (uint32_t)(g_aon_ticks >> 32);
}

static void IOSleep(unsigned) {}

static uint8_t *sim_pa_to_cpu(uint64_t pa, size_t len)
{
    for (const DmaSeg &s : g_live_dma_segs) {
        if (pa >= s.pa && len <= s.len && pa - s.pa <= s.len - len)
            return s.cpu + (size_t)(pa - s.pa);
    }
    return nullptr;
}

static uint8_t *sim_cb0_walk(uint64_t iova, size_t len)
{
    const uint32_t cb0 = 0x20000u;
    uint64_t ttbr0 = (uint64_t)g_a750_smmu[(cb0 + 0x20u) / 4u] |
                     ((uint64_t)g_a750_smmu[(cb0 + 0x24u) / 4u] << 32);
    uint64_t tbl_pa = ttbr0 & 0x0000fffffffff000ULL;
    if (iova >= 0x100000000ULL || (iova & 4095u) + len > 4096u)
        return nullptr;
    for (unsigned lvl = 1u; lvl < 3u; ++lvl) {
        uint64_t *tbl = (uint64_t *)sim_pa_to_cpu(tbl_pa, 4096u);
        if (!tbl) return nullptr;
        unsigned shift = 39u - 9u * lvl;
        size_t idx = (size_t)((iova >> shift) & (lvl == 1u ? 3u : 511u));
        uint64_t d = tbl[idx];
        if ((d & 3u) != 3u) return nullptr;
        tbl_pa = d & 0x0000fffffffff000ULL;
    }
    uint64_t *l3 = (uint64_t *)sim_pa_to_cpu(tbl_pa, 4096u);
    if (!l3) return nullptr;
    uint64_t leaf = l3[(size_t)((iova >> 12) & 511u)];
    if ((leaf & 3u) != 3u || (leaf & (1u << 10)) == 0u)
        return nullptr;
    return sim_pa_to_cpu((leaf & 0x0000fffffffff000ULL) + (iova & 4095u), len);
}

static uint32_t g_sim_2d_regs[0x10000];
static uint32_t g_sim_ccu_buf[4096];
static uint64_t g_sim_ccu_dst_iova = 0;
static bool g_sim_ccu_dirty = false;
static uint32_t g_sim_uche_buf[4096];
static uint64_t g_sim_uche_dst_iova = 0;
static bool g_sim_uche_dirty = false;
static uint32_t g_sim_marker = 0;
static uint32_t g_sim_cs_consts[256];
static uint64_t g_sim_cs_uche_addrs[512];
static uint32_t g_sim_cs_uche_vals[512];
static uint32_t g_sim_cs_uche_cnt = 0;
static uint32_t g_sim_vis_override = 0;
static uint32_t g_sim_draw_states_dis = 0;
static uint64_t g_sim_tex_samp_iova = 0;
static uint64_t g_sim_tex_const_iova = 0;

static float sim_u32_f32(uint32_t u) { float f; memcpy(&f, &u, 4u); return f; }
static uint32_t sim_f32_u32(float f) { uint32_t u; memcpy(&u, &f, 4u); return u; }
static uint32_t sim_clamp_u8(float x) {
    if (x <= 0.0f) return 0u;
    if (x >= 1.0f) return 255u;
    float s = std::floor(x * 255.0f + 0.5f);
    return s <= 0.0f ? 0u : (s >= 255.0f ? 255u : (uint32_t)s);
}
static void sim_sample_tex2d(uint32_t samp_idx, uint32_t tex_idx, float u, float v, float out_rgba[4])
{
    assert(samp_idx == 0u && tex_idx == 0u && g_sim_tex_samp_iova != 0u && g_sim_tex_const_iova != 0u);
    uint32_t desc[16]{}, samp[4]{};
    for (uint32_t i = 0u; i < 16u; ++i) {
        uint8_t *dp = sim_cb0_walk(g_sim_tex_const_iova + (uint64_t)i * 4u, 4u);
        assert(dp != nullptr);
        memcpy(&desc[i], dp, 4u);
    }
    for (uint32_t i = 0u; i < 4u; ++i) {
        uint8_t *sp = sim_cb0_walk(g_sim_tex_samp_iova + (uint64_t)i * 4u, 4u);
        assert(sp != nullptr);
        memcpy(&samp[i], sp, 4u);
    }
    assert((desc[0] & 3u) == 0u && (desc[0] & 0xfff0u) == 0x6880u && ((desc[0] >> 22) & 0xffu) == 0x30u);
    uint32_t w = desc[1] & 0x7fffu, h = (desc[1] >> 15) & 0x7fffu;
    uint32_t pitch = (desc[2] >> 7) & 0x3fffffu, type = (desc[2] >> 29) & 7u;
    uint64_t base = (uint64_t)(desc[4] & 0xffffffe0u) | ((uint64_t)(desc[5] & 0x1ffffu) << 32);
    assert(w == 32u && h == 32u && pitch == 128u && type == 1u && ((desc[5] >> 17) & 0x1fffu) == 1u);
    assert(((samp[0] >> 1) & 3u) == 0u && ((samp[0] >> 5) & 7u) == 1u && ((samp[0] >> 8) & 7u) == 1u);
    assert(((samp[1] >> 5) & 1u) == 0u);
    if (u < 0.0f) u = 0.0f;
    if (u > 1.0f) u = 1.0f;
    if (v < 0.0f) v = 0.0f;
    if (v > 1.0f) v = 1.0f;
    int ix = (int)std::floor(u * (float)w);
    int iy = (int)std::floor(v * (float)h);
    if (ix >= (int)w) ix = (int)w - 1;
    if (iy >= (int)h) iy = (int)h - 1;
    uint8_t *tp = sim_cb0_walk(base + (uint64_t)iy * pitch + (uint64_t)ix * 4u, 4u);
    assert(tp != nullptr);
    uint32_t texel = 0u;
    memcpy(&texel, tp, 4u);
    out_rgba[0] = (float)(texel & 0xffu) / 255.0f;
    out_rgba[1] = (float)((texel >> 8) & 0xffu) / 255.0f;
    out_rgba[2] = (float)((texel >> 16) & 0xffu) / 255.0f;
    out_rgba[3] = (float)((texel >> 24) & 0xffu) / 255.0f;
}
static int sim_edge_top_left(float ax, float ay, float bx, float by)
{
    float dx = bx - ax, dy = by - ay;
    return (dy < 0.0f) || (dy == 0.0f && dx > 0.0f);
}
static float sim_blend_factor(uint32_t factor, float src_a)
{
    if (factor == 0u) return 0.0f;
    if (factor == 1u) return 1.0f;
    if (factor == 6u) return src_a;
    if (factor == 7u) return 1.0f - src_a;
    assert(0);
    return 0.0f;
}
static void sim_run_ir3_3d_stage(uint64_t sh_base, uint32_t instrlen, uint32_t *gpr,
                                 const float *v0, const float *v1, const float *v2)
{
    bool ended = false;
    for (uint32_t pc = 0u; pc < instrlen * 16u && !ended; ++pc) {
        uint8_t *sp = sim_cb0_walk(sh_base + (uint64_t)pc * 8u, 8u);
        assert(sp != nullptr);
        uint32_t lo = 0u, hi = 0u;
        memcpy(&lo, sp, 4u);
        memcpy(&hi, sp + 4u, 4u);
        uint64_t insn = (uint64_t)lo | ((uint64_t)hi << 32);
        uint32_t cat = (uint32_t)((insn >> 61) & 7u);
        if (cat == 0u) {
            uint32_t opc = (uint32_t)((insn >> 55) & 0xfu);
            if (opc == 6u) ended = true;
            else assert(opc == 0u);
        } else if (cat == 1u) {
            uint32_t sk = (uint32_t)((insn >> 53) & 3u);
            uint32_t dst = (uint32_t)((insn >> 32) & 0xffu);
            if (sk == 2u) gpr[dst] = (uint32_t)(insn & 0xffffffffu);
            else { assert(sk == 0u); gpr[dst] = gpr[insn & 0xffu]; }
        } else if (cat == 2u) {
            uint32_t opc = (uint32_t)((insn >> 53) & 0x3fu);
            uint32_t dst = (uint32_t)((insn >> 32) & 0xffu);
            uint32_t inloc = (uint32_t)(insn & 0x7ffu);
            uint32_t ij = (uint32_t)((insn >> 16) & 0xffu);
            assert(opc == 0x39u && inloc < 16u && v0 && v1 && v2);
            float iw = sim_u32_f32(gpr[ij]), jw = sim_u32_f32(gpr[ij + 1u]);
            gpr[dst] = sim_f32_u32((1.0f - iw - jw) * v0[inloc] + iw * v1[inloc] + jw * v2[inloc]);
        } else if (cat == 5u) {
            uint32_t src1 = (uint32_t)((insn >> 1) & 0xffu);
            uint32_t samp = (uint32_t)((insn >> 21) & 0xfu);
            uint32_t tex = (uint32_t)((insn >> 25) & 0x7fu);
            uint32_t dst = (uint32_t)((insn >> 32) & 0xffu);
            float rgba[4]{};
            sim_sample_tex2d(samp, tex, sim_u32_f32(gpr[src1]), sim_u32_f32(gpr[src1 + 1u]), rgba);
            for (uint32_t c = 0u; c < 4u; ++c) gpr[dst + c] = sim_f32_u32(rgba[c]);
        } else {
            assert(0);
        }
    }
    assert(ended);
}

static void sim_exec_a750_draw3d(uint32_t ninst, uint32_t nverts)
{
    assert(ninst == 1u && nverts == 3u && g_sim_marker == 1u);
    assert(g_sim_vis_override == 1u && g_sim_draw_states_dis == 1u);
    assert(g_sim_2d_regs[0x8812u] == 0x3ffu && g_sim_2d_regs[0x9308u] == 0x20000u &&
           g_sim_2d_regs[0x9309u] == 0x1e0000u && g_sim_2d_regs[0x9b09u] == 0x20000u);
    assert(g_sim_2d_regs[0x8820u] == 0x780u && g_sim_2d_regs[0x8822u] == 0x30u &&
           (g_sim_2d_regs[0x8823u] << 6) == 256u);
    uint64_t vs_base = (uint64_t)g_sim_2d_regs[0xa81cu] | ((uint64_t)g_sim_2d_regs[0xa81du] << 32);
    uint64_t fs_base = (uint64_t)g_sim_2d_regs[0xa983u] | ((uint64_t)g_sim_2d_regs[0xa984u] << 32);
    uint64_t vb_base = (uint64_t)g_sim_2d_regs[0xa010u] | ((uint64_t)g_sim_2d_regs[0xa011u] << 32);
    uint64_t rt_base = (uint64_t)g_sim_2d_regs[0x8825u] | ((uint64_t)g_sim_2d_regs[0x8826u] << 32);
    uint32_t vs_len = g_sim_2d_regs[0xa824u], fs_len = g_sim_2d_regs[0xab05u];
    uint32_t vb_stride = g_sim_2d_regs[0xa013u];
    uint32_t attr_cnt = g_sim_2d_regs[0xa000u] & 0x3fu;
    uint32_t out_cnt = g_sim_2d_regs[0xa802u] & 0x3fu;
    uint32_t out0 = g_sim_2d_regs[0xa803u], vpc0 = g_sim_2d_regs[0xa813u];
    uint32_t pos_loc = (g_sim_2d_regs[0x9301u] >> 8) & 0xffu;
    uint32_t num_var = g_sim_2d_regs[0x9304u] & 0xffu;
    uint32_t fs_out_reg = g_sim_2d_regs[0xa98eu] & 0xffu;
    uint32_t ij_reg = g_sim_2d_regs[0xa9c9u] & 0xffu;
    for (uint32_t k = 0u; k < 4096u; ++k) {
        uint8_t *rp = sim_cb0_walk(rt_base + (uint64_t)k * 4u, 4u);
        assert(rp != nullptr);
        memcpy(&g_sim_ccu_buf[k], rp, 4u);
    }
    g_sim_ccu_dst_iova = rt_base;
    float vpc_out[3][16]{};
    for (uint32_t v = 0u; v < 3u; ++v) {
        uint32_t gpr[256]{};
        for (uint32_t a = 0u; a < attr_cnt; ++a) {
            uint32_t off = (g_sim_2d_regs[0xa090u + a * 2u] >> 5) & 0xfffu;
            uint32_t reg = (g_sim_2d_regs[0xa0d0u + a] >> 4) & 0xffu;
            for (uint32_t c = 0u; c < 4u; ++c) {
                uint8_t *vp = sim_cb0_walk(vb_base + (uint64_t)(v * vb_stride + off + c * 4u), 4u);
                assert(vp != nullptr);
                memcpy(&gpr[reg + c], vp, 4u);
            }
        }
        sim_run_ir3_3d_stage(vs_base, vs_len, gpr, nullptr, nullptr, nullptr);
        for (uint32_t a = 0u; a < out_cnt; ++a) {
            uint32_t reg = (out0 >> (a * 16u)) & 0xffu;
            uint32_t loc = (vpc0 >> (a * 8u)) & 0xffu;
            for (uint32_t c = 0u; c < 4u; ++c) vpc_out[v][loc + c] = sim_u32_f32(gpr[reg + c]);
        }
    }
    float xoff = sim_u32_f32(g_sim_2d_regs[0x8010u]), xsc = sim_u32_f32(g_sim_2d_regs[0x8011u]);
    float yoff = sim_u32_f32(g_sim_2d_regs[0x8012u]), ysc = sim_u32_f32(g_sim_2d_regs[0x8013u]);
    float sx[3], sy[3];
    for (uint32_t v = 0u; v < 3u; ++v) {
        float w = vpc_out[v][pos_loc + 3u];
        sx[v] = xsc * (vpc_out[v][pos_loc + 0u] / w) + xoff;
        sy[v] = ysc * (vpc_out[v][pos_loc + 1u] / w) + yoff;
    }
    float area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sy[1] - sy[0]) * (sx[2] - sx[0]);
    assert(area > 0.0f);
    for (uint32_t py = 0u; py < 64u; ++py) {
        for (uint32_t px = 0u; px < 64u; ++px) {
            float cx = (float)px + 0.5f, cy = (float)py + 0.5f;
            float e0 = (sx[1] - sx[0]) * (cy - sy[0]) - (sy[1] - sy[0]) * (cx - sx[0]);
            float e1 = (sx[2] - sx[1]) * (cy - sy[1]) - (sy[2] - sy[1]) * (cx - sx[1]);
            float e2 = (sx[0] - sx[2]) * (cy - sy[2]) - (sy[0] - sy[2]) * (cx - sx[2]);
            if (e0 > 0.0f && e1 > 0.0f && e2 > 0.0f) {
                uint32_t gpr[256]{};
                if (num_var > 0u) {
                    gpr[ij_reg + 0u] = sim_f32_u32(e2 / area);
                    gpr[ij_reg + 1u] = sim_f32_u32(e0 / area);
                }
                sim_run_ir3_3d_stage(fs_base, fs_len, gpr, vpc_out[0], vpc_out[1], vpc_out[2]);
                uint32_t r8 = sim_clamp_u8(sim_u32_f32(gpr[fs_out_reg + 0u]));
                uint32_t g8 = sim_clamp_u8(sim_u32_f32(gpr[fs_out_reg + 1u]));
                uint32_t b8 = sim_clamp_u8(sim_u32_f32(gpr[fs_out_reg + 2u]));
                uint32_t a8 = sim_clamp_u8(sim_u32_f32(gpr[fs_out_reg + 3u]));
                g_sim_ccu_buf[py * 64u + px] = (a8 << 24) | (b8 << 16) | (g8 << 8) | r8;
            }
        }
    }
    g_sim_ccu_dirty = true;
}

static void sim_exec_a750_tex(uint32_t ninst, uint32_t nverts)
{
    assert(ninst == 1u && nverts == 6u && g_sim_marker == 1u);
    assert(g_sim_vis_override == 1u && g_sim_draw_states_dis == 1u);
    assert(g_sim_2d_regs[0x8812u] == 0x3ffu && g_sim_2d_regs[0x9308u] == 0x20000u &&
           g_sim_2d_regs[0x9309u] == 0x1e0000u && g_sim_2d_regs[0x9b09u] == 0x20000u);
    assert(g_sim_2d_regs[0xb608u] == 0u && g_sim_2d_regs[0xb609u] == 0x3fe05ff4u &&
           g_sim_2d_regs[0xb60cu] == 0x3f0243f0u);
    assert(g_sim_2d_regs[0xab04u] == 0x00020300u && g_sim_2d_regs[0xa9a7u] == 1u);
    uint64_t samp_base = (uint64_t)g_sim_2d_regs[0xa9e0u] | ((uint64_t)g_sim_2d_regs[0xa9e1u] << 32);
    uint64_t tex_base = (uint64_t)g_sim_2d_regs[0xa9e4u] | ((uint64_t)g_sim_2d_regs[0xa9e5u] << 32);
    assert(samp_base == g_sim_tex_samp_iova && tex_base == g_sim_tex_const_iova);
    uint64_t vs_base = (uint64_t)g_sim_2d_regs[0xa81cu] | ((uint64_t)g_sim_2d_regs[0xa81du] << 32);
    uint64_t fs_base = (uint64_t)g_sim_2d_regs[0xa983u] | ((uint64_t)g_sim_2d_regs[0xa984u] << 32);
    uint64_t vb_base = (uint64_t)g_sim_2d_regs[0xa010u] | ((uint64_t)g_sim_2d_regs[0xa011u] << 32);
    uint64_t rt_base = (uint64_t)g_sim_2d_regs[0x8825u] | ((uint64_t)g_sim_2d_regs[0x8826u] << 32);
    uint32_t vs_len = g_sim_2d_regs[0xa824u], fs_len = g_sim_2d_regs[0xab05u];
    uint32_t vb_stride = g_sim_2d_regs[0xa013u];
    uint32_t mrt_ctrl = g_sim_2d_regs[0x8820u], blend_ctrl = g_sim_2d_regs[0x8821u];
    if (mrt_ctrl & 1u) {
        assert((g_sim_2d_regs[0xa989u] & 0x101u) == 0x101u);
        assert((g_sim_2d_regs[0x8865u] & 0xffff0101u) == 0xffff0101u);
    }
    uint32_t out_cnt = g_sim_2d_regs[0xa802u] & 0x3fu;
    uint32_t out0 = g_sim_2d_regs[0xa803u], vpc0 = g_sim_2d_regs[0xa813u];
    uint32_t pos_loc = (g_sim_2d_regs[0x9301u] >> 8) & 0xffu;
    uint32_t fs_out_reg = g_sim_2d_regs[0xa98eu] & 0xffu;
    uint32_t ij_reg = g_sim_2d_regs[0xa9c9u] & 0xffu;
    for (uint32_t k = 0u; k < 4096u; ++k) {
        uint8_t *rp = sim_cb0_walk(rt_base + (uint64_t)k * 4u, 4u);
        assert(rp != nullptr);
        memcpy(&g_sim_ccu_buf[k], rp, 4u);
    }
    g_sim_ccu_dst_iova = rt_base;
    float xoff = sim_u32_f32(g_sim_2d_regs[0x8010u]), xsc = sim_u32_f32(g_sim_2d_regs[0x8011u]);
    float yoff = sim_u32_f32(g_sim_2d_regs[0x8012u]), ysc = sim_u32_f32(g_sim_2d_regs[0x8013u]);
    for (uint32_t tri = 0u; tri < 2u; ++tri) {
        float vpc_out[3][16]{};
        for (uint32_t v = 0u; v < 3u; ++v) {
            uint32_t vi = tri * 3u + v;
            uint32_t gpr[256]{};
            for (uint32_t a = 0u; a < 2u; ++a) {
                uint32_t off = (g_sim_2d_regs[0xa090u + a * 2u] >> 5) & 0xfffu;
                uint32_t reg = (g_sim_2d_regs[0xa0d0u + a] >> 4) & 0xffu;
                for (uint32_t c = 0u; c < 4u; ++c) {
                    uint8_t *vp = sim_cb0_walk(vb_base + (uint64_t)(vi * vb_stride + off + c * 4u), 4u);
                    assert(vp != nullptr);
                    memcpy(&gpr[reg + c], vp, 4u);
                }
            }
            sim_run_ir3_3d_stage(vs_base, vs_len, gpr, nullptr, nullptr, nullptr);
            for (uint32_t a = 0u; a < out_cnt; ++a) {
                uint32_t entry = (out0 >> (a * 16u)) & 0xffffu;
                uint32_t reg = entry & 0xffu, mask = (entry >> 8) & 0xfu;
                uint32_t loc = (vpc0 >> (a * 8u)) & 0xffu;
                for (uint32_t c = 0u; c < 4u; ++c)
                    if (mask & (1u << c)) vpc_out[v][loc + c] = sim_u32_f32(gpr[reg + c]);
            }
        }
        float sx[3], sy[3];
        for (uint32_t v = 0u; v < 3u; ++v) {
            float w = vpc_out[v][pos_loc + 3u];
            sx[v] = xsc * (vpc_out[v][pos_loc + 0u] / w) + xoff;
            sy[v] = ysc * (vpc_out[v][pos_loc + 1u] / w) + yoff;
        }
        float area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sy[1] - sy[0]) * (sx[2] - sx[0]);
        assert(area > 0.0f);
        int tl0 = sim_edge_top_left(sx[0], sy[0], sx[1], sy[1]);
        int tl1 = sim_edge_top_left(sx[1], sy[1], sx[2], sy[2]);
        int tl2 = sim_edge_top_left(sx[2], sy[2], sx[0], sy[0]);
        for (uint32_t py = 0u; py < 64u; ++py) {
            for (uint32_t px = 0u; px < 64u; ++px) {
                float cx = (float)px + 0.5f, cy = (float)py + 0.5f;
                float e0 = (sx[1] - sx[0]) * (cy - sy[0]) - (sy[1] - sy[0]) * (cx - sx[0]);
                float e1 = (sx[2] - sx[1]) * (cy - sy[1]) - (sy[2] - sy[1]) * (cx - sx[1]);
                float e2 = (sx[0] - sx[2]) * (cy - sy[2]) - (sy[0] - sy[2]) * (cx - sx[2]);
                if (((e0 > 0.0f) || (e0 == 0.0f && tl0)) &&
                    ((e1 > 0.0f) || (e1 == 0.0f && tl1)) &&
                    ((e2 > 0.0f) || (e2 == 0.0f && tl2))) {
                    uint32_t gpr[256]{};
                    gpr[ij_reg + 0u] = sim_f32_u32(e2 / area);
                    gpr[ij_reg + 1u] = sim_f32_u32(e0 / area);
                    sim_run_ir3_3d_stage(fs_base, fs_len, gpr, vpc_out[0], vpc_out[1], vpc_out[2]);
                    float sr = sim_u32_f32(gpr[fs_out_reg + 0u]);
                    float sg = sim_u32_f32(gpr[fs_out_reg + 1u]);
                    float sb = sim_u32_f32(gpr[fs_out_reg + 2u]);
                    float sa = sim_u32_f32(gpr[fs_out_reg + 3u]);
                    float rr = sr, rg = sg, rb = sb, ra = sa;
                    if (mrt_ctrl & 1u) {
                        uint32_t dpx = g_sim_ccu_buf[py * 64u + px];
                        float dr = (float)(dpx & 0xffu) / 255.0f;
                        float dg = (float)((dpx >> 8) & 0xffu) / 255.0f;
                        float db = (float)((dpx >> 16) & 0xffu) / 255.0f;
                        float da = (float)((dpx >> 24) & 0xffu) / 255.0f;
                        float fsr = sim_blend_factor(blend_ctrl & 0x1fu, sa);
                        float fdr = sim_blend_factor((blend_ctrl >> 8) & 0x1fu, sa);
                        float fsa = sim_blend_factor((blend_ctrl >> 16) & 0x1fu, sa);
                        float fda = sim_blend_factor((blend_ctrl >> 24) & 0x1fu, sa);
                        rr = sr * fsr + dr * fdr;
                        rg = sg * fsr + dg * fdr;
                        rb = sb * fsr + db * fdr;
                        ra = sa * fsa + da * fda;
                    }
                    uint32_t r8 = sim_clamp_u8(rr), g8 = sim_clamp_u8(rg);
                    uint32_t b8 = sim_clamp_u8(rb), a8 = sim_clamp_u8(ra);
                    g_sim_ccu_buf[py * 64u + px] = (a8 << 24) | (b8 << 16) | (g8 << 8) | r8;
                }
            }
        }
    }
    g_sim_ccu_dirty = true;
}

static uint32_t sim_ir3_ms(const uint32_t *gpr, uint32_t ms)
{
    uint32_t kind = (ms >> 11) & 7u;
    if (kind == 0u) return gpr[ms & 0xffu];
    assert(kind == 4u);
    uint32_t imm = ms & 0x7ffu;
    return (imm & 0x400u) ? (imm | 0xfffff800u) : imm;
}

static void sim_exec_a750_cs(uint32_t gx, uint32_t gy, uint32_t gz)
{
    assert(g_sim_marker == 8u && gy == 1u && gz == 1u);
    assert(g_sim_2d_regs[0xa9bbu] == 0x100u && g_sim_2d_regs[0xa9cdu] == 0x101u);
    assert(g_sim_2d_regs[0xa9b0u] == 0x80000200u && g_sim_2d_regs[0xa9b1u] == 1u);
    assert(g_sim_2d_regs[0xa9dbu] == 0x444008fcu && g_sim_2d_regs[0xa9c3u] == 0xfcu);
    uint64_t sh_base = (uint64_t)g_sim_2d_regs[0xa9b4u] | ((uint64_t)g_sim_2d_regs[0xa9b5u] << 32);
    uint32_t instrlen = g_sim_2d_regs[0xa9bcu];
    uint32_t nd0 = g_sim_2d_regs[0xa9d4u];
    uint32_t wie0 = g_sim_2d_regs[0xa9c2u];
    uint32_t local_x = ((nd0 >> 2) & 0x3ffu) + 1u;
    uint32_t wgid_reg = wie0 & 0xffu;
    uint32_t lid_reg = (wie0 >> 24) & 0xffu;
    assert(g_sim_2d_regs[0xa9d5u] == local_x * gx && g_sim_2d_regs[0xa9dcu] == gx);
    assert(g_sim_2d_regs[0xa9dfu] == ((local_x - 1u) << 2));
    for (uint32_t wg = 0u; wg < gx; ++wg) {
        for (uint32_t lid = 0u; lid < local_x; ++lid) {
            uint32_t gpr[256]{};
            if (lid_reg != 0xfcu) gpr[lid_reg] = lid;
            if (wgid_reg != 0xfcu) gpr[wgid_reg] = wg;
            bool ended = false;
            for (uint32_t pc = 0u; pc < instrlen * 16u && !ended; ++pc) {
                uint8_t *sp = sim_cb0_walk(sh_base + (uint64_t)pc * 8u, 8u);
                assert(sp != nullptr);
                uint32_t lo = 0u, hi = 0u;
                memcpy(&lo, sp, 4u);
                memcpy(&hi, sp + 4u, 4u);
                uint64_t insn = (uint64_t)lo | ((uint64_t)hi << 32);
                uint32_t cat = (uint32_t)((insn >> 61) & 7u);
                if (cat == 0u) {
                    uint32_t opc = (uint32_t)((insn >> 55) & 0xfu);
                    if (opc == 6u) ended = true;
                    else assert(opc == 0u);
                } else if (cat == 1u) {
                    uint32_t sk = (uint32_t)((insn >> 53) & 3u);
                    uint32_t dst = (uint32_t)((insn >> 32) & 0xffu);
                    if (sk == 2u) gpr[dst] = (uint32_t)(insn & 0xffffffffu);
                    else { assert(sk == 1u); gpr[dst] = g_sim_cs_consts[insn & 0xffu]; }
                } else if (cat == 2u) {
                    uint32_t opc = (uint32_t)((insn >> 53) & 0x3fu);
                    uint32_t dst = (uint32_t)((insn >> 32) & 0xffu);
                    uint32_t a = sim_ir3_ms(gpr, (uint32_t)(insn & 0xffffu));
                    uint32_t b = sim_ir3_ms(gpr, (uint32_t)((insn >> 16) & 0xffffu));
                    if (opc == 0x10u) gpr[dst] = a + b;
                    else if (opc == 0x1fu) gpr[dst] = a ^ b;
                    else if (opc == 0x36u) gpr[dst] = a << (b & 31u);
                    else if (opc == 0x30u) gpr[dst] = (a & 0x00ffffffu) * (b & 0x00ffffffu);
                    else assert(0);
                } else if (cat == 6u) {
                    uint32_t opc = (uint32_t)((insn >> 54) & 0x1fu);
                    if (opc == 0u) {
                        uint32_t ar = (uint32_t)((insn >> 14) & 0xffu);
                        uint32_t dst = (uint32_t)((insn >> 32) & 0xffu);
                        uint64_t va = (uint64_t)gpr[ar] | ((uint64_t)gpr[ar + 1u] << 32);
                        uint8_t *rp = sim_cb0_walk(va, 4u);
                        assert(rp != nullptr);
                        memcpy(&gpr[dst], rp, 4u);
                    } else if (opc == 3u) {
                        uint32_t ar = (uint32_t)((insn >> 41) & 0xffu);
                        uint32_t vr = (uint32_t)((insn >> 1) & 0xffu);
                        uint64_t va = (uint64_t)gpr[ar] | ((uint64_t)gpr[ar + 1u] << 32);
                        assert(g_sim_cs_uche_cnt < 512u);
                        g_sim_cs_uche_addrs[g_sim_cs_uche_cnt] = va;
                        g_sim_cs_uche_vals[g_sim_cs_uche_cnt] = gpr[vr];
                        ++g_sim_cs_uche_cnt;
                    } else {
                        assert(0);
                    }
                } else {
                    assert(0);
                }
            }
            assert(ended);
        }
    }
}

static void sim_exec_live_rb0()
{
    uint32_t rptr = g_a750_gpu[0x806u];
    uint32_t wptr = g_a750_gpu[0x807u];
    uint64_t rb_base = (uint64_t)g_a750_gpu[0x800u] | ((uint64_t)g_a750_gpu[0x801u] << 32);
    uint64_t rptr_addr = (uint64_t)g_a750_gpu[0x804u] | ((uint64_t)g_a750_gpu[0x805u] << 32);
    const uint32_t mask = 0x1fffu;
    if (!sim_cb0_walk(rb_base + (uint64_t)rptr * 4u, 4u))
        return;
    while (rptr != wptr) {
        uint8_t *p = sim_cb0_walk(rb_base + (uint64_t)rptr * 4u, 4u);
        assert(p != nullptr);
        uint32_t hdr = 0u;
        memcpy(&hdr, p, 4u);
        uint32_t op = (hdr >> 16) & 0x7fu;
        uint32_t cnt = hdr & 0x7fffu;
        uint32_t args[8]{};
        assert(cnt <= 8u);
        for (uint32_t k = 0u; k < cnt; ++k) {
            uint8_t *ap = sim_cb0_walk(rb_base + (uint64_t)((rptr + 1u + k) & mask) * 4u, 4u);
            assert(ap != nullptr);
            memcpy(&args[k], ap, 4u);
        }
        if (op == 0x66u) {
            g_a750_gpu[0xf400u] = 0u;
        } else if (op == 0x3fu && cnt == 3u) {
            uint64_t ib = (uint64_t)args[0] | ((uint64_t)args[1] << 32);
            uint32_t ib_dw = args[2];
            uint32_t pos = 0u;
            unsigned writes = 0u;
            while (pos < ib_dw) {
                uint8_t *ip = sim_cb0_walk(ib + (uint64_t)pos * 4u, 4u);
                assert(ip != nullptr);
                uint32_t ih = 0u;
                memcpy(&ih, ip, 4u);
                if ((ih & 0xf0000000u) == 0x40000000u) {
                    /* PM4 Type-4 (PKT4) register write */
                    uint32_t rcnt = ih & 0x7fu;
                    uint32_t rbase = (ih >> 8) & 0x3ffffu;
                    assert(rcnt > 0u && pos + 1u + rcnt <= ib_dw && rbase + rcnt <= 0x10000u);
                    for (uint32_t k = 0u; k < rcnt; ++k) {
                        uint32_t rv = 0u;
                        memcpy(&rv, sim_cb0_walk(ib + (uint64_t)(pos + 1u + k) * 4u, 4u), 4u);
                        g_sim_2d_regs[rbase + k] = rv;
                    }
                    pos += 1u + rcnt;
                    continue;
                }
                uint32_t iop = (ih >> 16) & 0x7fu;
                uint32_t icnt = ih & 0x7fffu;
                if (iop == 0x3du && icnt == 3u) {
                    uint32_t lo = 0u, hi = 0u, val = 0u;
                    memcpy(&lo, sim_cb0_walk(ib + (uint64_t)(pos + 1u) * 4u, 4u), 4u);
                    memcpy(&hi, sim_cb0_walk(ib + (uint64_t)(pos + 2u) * 4u, 4u), 4u);
                    memcpy(&val, sim_cb0_walk(ib + (uint64_t)(pos + 3u) * 4u, 4u), 4u);
                    uint8_t *dp = sim_cb0_walk((uint64_t)lo | ((uint64_t)hi << 32), 4u);
                    assert(dp != nullptr);
                    if (!g_ib1_drop_write || writes < 2u)
                        memcpy(dp, &val, 4u);
                    ++writes;
                } else if (iop == 0x65u && icnt == 1u) {
                    memcpy(&g_sim_marker, sim_cb0_walk(ib + (uint64_t)(pos + 1u) * 4u, 4u), 4u);
                } else if (iop == 0x64u && icnt == 1u) {
                    memcpy(&g_sim_vis_override, sim_cb0_walk(ib + (uint64_t)(pos + 1u) * 4u, 4u), 4u);
                } else if (iop == 0x43u && icnt == 3u) {
                    uint32_t sds = 0u;
                    memcpy(&sds, sim_cb0_walk(ib + (uint64_t)(pos + 1u) * 4u, 4u), 4u);
                    if (sds & (1u << 18)) g_sim_draw_states_dis = 1u;
                } else if (iop == 0x38u && icnt == 3u) {
                    uint32_t di = 0u, ni = 0u, nv = 0u;
                    memcpy(&di, sim_cb0_walk(ib + (uint64_t)(pos + 1u) * 4u, 4u), 4u);
                    memcpy(&ni, sim_cb0_walk(ib + (uint64_t)(pos + 2u) * 4u, 4u), 4u);
                    memcpy(&nv, sim_cb0_walk(ib + (uint64_t)(pos + 3u) * 4u, 4u), 4u);
                    assert(di == 0x84u);
                    if (nv == 3u) sim_exec_a750_draw3d(ni, nv);
                    else sim_exec_a750_tex(ni, nv);
                } else if (iop == 0x2cu && icnt == 1u) {
                    /* Adreno 750v2 CP_BLIT(BLIT_OP_SCALE) via CB0 LPAE into simulated CCU */
                    uint32_t blit_op = 0u;
                    memcpy(&blit_op, sim_cb0_walk(ib + (uint64_t)(pos + 1u) * 4u, 4u), 4u);
                    assert(blit_op == 3u && g_sim_marker == 12u);
                    assert(g_sim_2d_regs[0x88e5u] == 0xc0000000u && g_sim_2d_regs[0x8e07u] == 0x68u);
                    assert(g_sim_2d_regs[0x8c00u] == g_sim_2d_regs[0x8400u]);
                    uint64_t dst_va = (uint64_t)g_sim_2d_regs[0x8c18u] | ((uint64_t)g_sim_2d_regs[0x8c19u] << 32);
                    uint32_t dst_pitch = g_sim_2d_regs[0x8c1au] << 6;
                    uint32_t br = g_sim_2d_regs[0x8406u];
                    uint32_t w = (br & 0x3fffu) + 1u, h = ((br >> 16) & 0x3fffu) + 1u;
                    assert(w == 64u && h == 64u && dst_pitch == 256u);
                    g_sim_ccu_dst_iova = dst_va;
                    if (g_sim_2d_regs[0x8c00u] & (1u << 7)) {
                        uint32_t pix = (g_sim_2d_regs[0x8c2cu] & 0xffu) |
                                       ((g_sim_2d_regs[0x8c2du] & 0xffu) << 8) |
                                       ((g_sim_2d_regs[0x8c2eu] & 0xffu) << 16) |
                                       ((g_sim_2d_regs[0x8c2fu] & 0xffu) << 24);
                        for (uint32_t k = 0u; k < 4096u; ++k) g_sim_ccu_buf[k] = pix;
                    } else {
                        uint64_t src_va = (uint64_t)g_sim_2d_regs[0xb2c2u] | ((uint64_t)g_sim_2d_regs[0xb2c3u] << 32);
                        assert((g_sim_2d_regs[0xb2c4u] >> 3) == 256u);
                        assert(g_sim_2d_regs[0x8401u] == 0u && g_sim_2d_regs[0x8402u] == (63u << 8) &&
                               g_sim_2d_regs[0x8403u] == 0u && g_sim_2d_regs[0x8404u] == (63u << 8));
                        for (uint32_t k = 0u; k < 4096u; ++k) {
                            uint8_t *sp = sim_cb0_walk(src_va + (uint64_t)k * 4u, 4u);
                            assert(sp != nullptr);
                            memcpy(&g_sim_ccu_buf[k], sp, 4u);
                        }
                    }
                    g_sim_ccu_dirty = true;
                } else if (iop == 0x34u && icnt >= 3u) { /* CP_LOAD_STATE6_FRAG */
                    uint32_t w0 = 0u;
                    memcpy(&w0, sim_cb0_walk(ib + (uint64_t)(pos + 1u) * 4u, 4u), 4u);
                    uint32_t dst_off = w0 & 0x3fffu;
                    uint32_t st = (w0 >> 14) & 3u, ssrc = (w0 >> 16) & 3u, sb = (w0 >> 18) & 0xfu;
                    uint32_t nu = (w0 >> 22) & 0x3ffu;
                    if (sb == 0x4u && ssrc == 2u) {
                        uint32_t lo = 0u, hi = 0u;
                        assert(nu == 1u && icnt == 3u);
                        memcpy(&lo, sim_cb0_walk(ib + (uint64_t)(pos + 2u) * 4u, 4u), 4u);
                        memcpy(&hi, sim_cb0_walk(ib + (uint64_t)(pos + 3u) * 4u, 4u), 4u);
                        uint64_t addr = (uint64_t)lo | ((uint64_t)hi << 32);
                        if (st == 0u) g_sim_tex_samp_iova = addr;
                        else { assert(st == 1u); g_sim_tex_const_iova = addr; }
                    } else {
                        assert(st == 1u && ssrc == 0u && sb == 0xdu && icnt == 3u + nu * 4u);
                        for (uint32_t k = 0u; k < nu * 4u; ++k) {
                            uint32_t cv = 0u;
                            memcpy(&cv, sim_cb0_walk(ib + (uint64_t)(pos + 4u + k) * 4u, 4u), 4u);
                            g_sim_cs_consts[dst_off * 4u + k] = cv;
                        }
                    }
                } else if (iop == 0x33u && icnt == 4u) { /* CP_EXEC_CS */
                    uint32_t gx = 0u, gy = 0u, gz = 0u;
                    memcpy(&gx, sim_cb0_walk(ib + (uint64_t)(pos + 2u) * 4u, 4u), 4u);
                    memcpy(&gy, sim_cb0_walk(ib + (uint64_t)(pos + 3u) * 4u, 4u), 4u);
                    memcpy(&gz, sim_cb0_walk(ib + (uint64_t)(pos + 4u) * 4u, 4u), 4u);
                    sim_exec_a750_cs(gx, gy, gz);
                } else if (iop == 0x46u && icnt == 1u) {
                    uint32_t ev = 0u;
                    memcpy(&ev, sim_cb0_walk(ib + (uint64_t)(pos + 1u) * 4u, 4u), 4u);
                    if ((ev & 0xffu) == 0x21u && g_sim_ccu_dirty) { /* CCU_CLEAN_COLOR */
                        memcpy(g_sim_uche_buf, g_sim_ccu_buf, sizeof(g_sim_uche_buf));
                        g_sim_uche_dst_iova = g_sim_ccu_dst_iova;
                        g_sim_ccu_dirty = false;
                        g_sim_uche_dirty = true;
                    } else if ((ev & 0xffu) == 0x31u) { /* CACHE_CLEAN */
                        if (g_sim_uche_dirty) {
                            for (uint32_t k = 0u; k < 4096u; ++k) {
                                uint8_t *dp = sim_cb0_walk(g_sim_uche_dst_iova + (uint64_t)k * 4u, 4u);
                                assert(dp != nullptr);
                                memcpy(dp, &g_sim_uche_buf[k], 4u);
                            }
                            g_sim_uche_dirty = false;
                        }
                        if (g_sim_cs_uche_cnt > 0u) {
                            for (uint32_t k = 0u; k < g_sim_cs_uche_cnt; ++k) {
                                uint8_t *dp = sim_cb0_walk(g_sim_cs_uche_addrs[k], 4u);
                                assert(dp != nullptr);
                                memcpy(dp, &g_sim_cs_uche_vals[k], 4u);
                            }
                            g_sim_cs_uche_cnt = 0u;
                        }
                    }
                }
                pos += 1u + icnt;
            }
        } else if (op == 0x3du) {
            uint64_t dst = (uint64_t)args[0] | ((uint64_t)args[1] << 32);
            if (cnt == 3u) {
                uint8_t *dp = sim_cb0_walk(dst, 4u);
                assert(dp != nullptr);
                memcpy(dp, &args[2], 4u);
            } else if (cnt == 4u) {
                uint8_t *dp = sim_cb0_walk(dst, 8u);
                assert(dp != nullptr);
                memcpy(dp, &args[2], 4u);
                memcpy(dp + 4u, &args[3], 4u);
            }
        } else if (op == 0x46u && cnt == 4u) {
            uint64_t dst = (uint64_t)args[1] | ((uint64_t)args[2] << 32);
            uint8_t *dp = sim_cb0_walk(dst, 4u);
            assert(dp != nullptr);
            memcpy(dp, &args[3], 4u);
        }
        rptr = (rptr + 1u + cnt) & mask;
    }
    g_a750_gpu[0x806u] = rptr;
    if (uint8_t *rp = sim_cb0_walk(rptr_addr, 4u))
        memcpy(rp, &rptr, 4u);
}

static void IODelay(unsigned us)
{
    ++g_delay_calls;
    g_last_delay_us = us;
    g_aon_ticks += g_aon_step;
    sync_aon_window();
    if (g_a750_gpucc[0x1004 / 4] == 1u)
        g_a750_gpucc[0x1000 / 4] |= 0x80000000u;
    if (g_a750_gpucc[0x9318 / 4] & 1u)
        g_a750_gpucc[0x9318 / 4] &= ~1u;
    if (g_a750_gpu[0x11fu] == 1u) {
        g_a750_gpu[0x122u] = 1u;
        if (g_a750_smmu[(0x20000u + 0x58u) / 4u] == 0xffffffffu)
            g_a750_smmu[(0x20000u + 0x58u) / 4u] = 0u;
    }
    if (g_a750_gpu[0x808u] == 1u && g_a750_gpu[0x806u] != g_a750_gpu[0x807u]) {
        sim_exec_live_rb0();
    }
}

static void *IOMalloc(size_t bytes)
{
    void *p = malloc(bytes);
    assert(p);
    ++g_live_allocs;
    g_live_bytes += bytes;
    return p;
}

static void IOFree(void *p, size_t bytes)
{
    assert(p && g_live_allocs > 0 && g_live_bytes >= bytes);
    --g_live_allocs;
    g_live_bytes -= bytes;
    free(p);
}

static void IOLog(const char *fmt, ...)
{
    char line[1024];
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    assert(n > 0 && (size_t)n < 256u && line[n - 1] == '\n');
    g_logs.emplace_back(line);
}

static uint64_t mach_absolute_time() { g_mock_mach_time += 1000ULL; return g_mock_mach_time; }

typedef int IOReturn;
typedef uint32_t UInt32;
typedef void *task_t;
static task_t kernel_task = nullptr;
struct IOLock { bool locked = false; };
static IOLock *IOLockAlloc() { ++g_live_locks; return new IOLock{}; }
static void IOLockFree(IOLock *l) { assert(l && !l->locked); --g_live_locks; delete l; }
static void IOLockLock(IOLock *l) { assert(l && !l->locked); l->locked = true; }
static void IOLockUnlock(IOLock *l) { assert(l && l->locked); l->locked = false; }

enum {
    kIOReturnSuccess = 0,
    kIOReturnError = -100,
    kIOReturnNoMemory = -101,
    kIOReturnBadArgument = -102,
    kIOReturnUnsupported = -103,
    kIOReturnIOError = -104,
    kIOReturnBusy = -105,
    kIOReturnTimeout = -106,
    kIOReturnNotReady = -107,
    kIOReturnNoSpace = -108,
    kIOReturnOverrun = -109,
    kIOReturnDeviceError = -110,
    kIOReturnNotFound = -111
};

struct OSObject {
    int refs = 1;
    virtual ~OSObject() = default;
    virtual void free() {}
    void retain() { ++refs; }
    void release() { if (--refs == 0) { free(); delete this; } }
};
struct IOService : public OSObject {
    virtual bool start(IOService *) { return true; }
    virtual void stop(IOService *) {}
    virtual IOReturn newUserClient(task_t, void *, UInt32, struct IOUserClient **) { return kIOReturnUnsupported; }
};
struct IOExternalMethodDispatch {};
struct IOExternalMethodArguments {
    const void *structureInput = nullptr;
    uint32_t structureInputSize = 0;
    struct IOMemoryDescriptor *structureInputDescriptor = nullptr;
    void *structureOutput = nullptr;
    uint32_t structureOutputSize = 0;
    struct IOMemoryDescriptor *structureOutputDescriptor = nullptr;
    uint32_t scalarInputCount = 0;
    uint32_t scalarOutputCount = 0;
};
struct IOUserClient : public IOService {
    IOService *prov = nullptr;
    bool attached = false;
    bool terminated = false;
    IOUserClient() { ++g_live_ucs; }
    ~IOUserClient() override { --g_live_ucs; }
    virtual bool initWithTask(task_t, void *, UInt32) { return true; }
    bool attach(IOService *p) { prov = p; attached = true; return true; }
    void detach(IOService *) { attached = false; prov = nullptr; }
    void terminate() { terminated = true; if (attached && prov) { stop(prov); detach(prov); } }
    virtual IOReturn clientClose() { return kIOReturnSuccess; }
    virtual IOReturn clientMemoryForType(UInt32, IOOptionBits *, struct IOMemoryDescriptor **) { return kIOReturnUnsupported; }
    virtual IOReturn externalMethod(uint32_t, IOExternalMethodArguments *, IOExternalMethodDispatch *, OSObject *, void *) { return kIOReturnUnsupported; }
};
#define OSDeclareDefaultStructors(cls)
#define OSDefineMetaClassAndStructors(cls, sup)
#define OSTypeAlloc(cls) (new cls())
#define OSDynamicCast(cls, obj) dynamic_cast<cls *>(obj)

struct IOMemoryMap {
    uint64_t va;
    uint64_t getVirtualAddress() { return va; }
    void release() { --g_live_maps; delete this; }
};

struct IOMemoryDescriptor {
    uint64_t pa = 0, bytes = 0;
    uint32_t dir = 0;
    uint8_t *backing = nullptr;
    size_t backingLen = 0;
    int refCount = 1;
    virtual ~IOMemoryDescriptor() = default;
    virtual void retain() { ++refCount; }
    virtual void *getBytesNoCopy() { return backing; }
    virtual uint64_t getLength() const { return backing ? backingLen : bytes; }
    uint64_t readBytes(uint64_t off, void *dst, uint64_t len) const {
        if (!backing || off > backingLen || len > backingLen - off) return 0;
        memcpy(dst, backing + off, (size_t)len);
        return len;
    }
    uint64_t writeBytes(uint64_t off, const void *src, uint64_t len) {
        if (!backing || off > backingLen || len > backingLen - off) return 0;
        memcpy(backing + off, src, (size_t)len);
        return len;
    }
    static IOMemoryDescriptor *withPhysicalAddress(uint64_t pa, uint64_t bytes, uint32_t dir)
    {
        ++g_desc_creates;
        assert(dir == kIODirectionIn || dir == kIODirectionInOut);
        auto *d = new IOMemoryDescriptor();
        d->pa = pa; d->bytes = bytes; d->dir = dir;
        ++g_live_descs;
        return d;
    }
    IOMemoryMap *map(IOOptionBits opts)
    {
        if (g_fail_map)
            return nullptr;
        uint64_t va = 0;
        if (pa == 0x81c60000ULL && bytes == 0x20000ULL) {
            assert(dir == kIODirectionIn && opts == (kIOMapReadOnly | kIOMapWriteCombineCache));
            va = (uint64_t)(uintptr_t)g_cmd_db_buf;
        } else if (pa == 0x03d7c000ULL && bytes == 0x4000ULL) {
            assert(dir == kIODirectionIn && opts == (kIOMapReadOnly | kIOMapInhibitCache));
            va = (uint64_t)(uintptr_t)g_gmu_win;
        } else if (pa == 0x00171000ULL && bytes == 0x1000ULL) {
            va = (uint64_t)(uintptr_t)g_a750_gcc;
        } else if (pa == 0x03d90000ULL && bytes == 0x9800ULL) {
            va = (uint64_t)(uintptr_t)g_a750_gpucc;
        } else if (pa == 0x03da0000ULL && bytes == 0x40000ULL) {
            va = (uint64_t)(uintptr_t)g_a750_smmu;
        } else if (pa == 0x03d68000ULL && bytes == 0x37000ULL) {
            va = (uint64_t)(uintptr_t)g_a750_gmu;
        } else if (pa == 0x03d50000ULL && bytes == 0x4000ULL) {
            va = (uint64_t)(uintptr_t)g_a750_rscc;
        } else if (pa == 0x0b284000ULL && bytes == 0x4000ULL) {
            va = (uint64_t)(uintptr_t)g_a750_pdc;
        } else if (pa == 0x03d00000ULL && (bytes == 0x10000ULL || bytes == 0x40000ULL)) {
            va = (uint64_t)(uintptr_t)g_a750_gpu;
        } else if (pa == 0x9b09a000ULL && (bytes == 0x1000ULL || bytes == 0x2000ULL)) {
            va = (uint64_t)(uintptr_t)g_a750_zap_carveout;
        } else {
            assert(false && "unexpected physical map");
        }
        ++g_live_maps;
        return new IOMemoryMap{va};
    }
    virtual void release() { if (--refCount == 0) { --g_live_descs; delete this; } }
};

struct IOBufferMemoryDescriptor : public IOMemoryDescriptor {
    void *cpu = nullptr;
    void *raw_alloc = nullptr;
    IOByteCount len = 0;
    bool owned = false;
    IOBufferMemoryDescriptor() = default;
    IOBufferMemoryDescriptor(void *c, void *r, uint64_t p, IOByteCount l, bool o)
        : cpu(c), raw_alloc(r), len(l), owned(o) { pa = p; bytes = l; }
    void *getBytesNoCopy() override { return cpu; }
    uint64_t getPhysicalSegment(IOByteCount off, IOByteCount *span, unsigned) {
        if (off >= len) { if (span) *span = 0; return 0; }
        if (span) *span = len - off;
        return pa + off;
    }
    uint64_t getLength() const override { return len; }
    void release() override {
        if (!owned) return;
        if (--refCount == 0) {
            for (auto it = g_live_4k_bufs.begin(); it != g_live_4k_bufs.end(); ++it) {
                if ((void *)(*it) == cpu) { g_live_4k_bufs.erase(it); break; }
            }
            for (auto it = g_live_dma_segs.begin(); it != g_live_dma_segs.end(); ++it) {
                if (it->pa == pa && it->cpu == (uint8_t *)cpu) { g_live_dma_segs.erase(it); break; }
            }
            for (auto it = g_all_host_bufs.begin(); it != g_all_host_bufs.end(); ++it) {
                if (*it == this) { g_all_host_bufs.erase(it); break; }
            }
            free(raw_alloc);
            --g_live_bufs;
            delete this;
        }
    }
};

static IOBufferMemoryDescriptor *gpuAllocateHostMemory(size_t bytes, bool)
{
    assert(bytes && (bytes & 0x3fffu) == 0u);
    void *raw = calloc(1u, bytes + 0x4000u);
    assert(raw != nullptr);
    uintptr_t aligned = ((uintptr_t)raw + 0x3fffu) & ~(uintptr_t)0x3fffu;
    uint64_t pa = g_next_host_pa;
    g_next_host_pa += ((bytes + 0xfffffu) & ~(size_t)0xfffffu);
    ++g_live_bufs;
    if (bytes == 0x4000u)
        g_live_4k_bufs.push_back((uint32_t *)aligned);
    g_live_dma_segs.push_back({pa, (uint8_t *)aligned, bytes});
    auto *d = new IOBufferMemoryDescriptor((void *)aligned, raw, pa, bytes, true);
    g_all_host_bufs.push_back(d);
    return d;
}

static bool gpuHostRangeValid(const void *cpu, uint64_t pa, uint64_t span, size_t bytes)
{
    return cpu && !(pa & 0x3fff) && span >= bytes && pa < (1ULL << 36);
}

#define OSSafeReleaseNULL(x) do { if (x) { (x)->release(); (x) = nullptr; } } while (0)

#include "giulia_gpu_pack.h"
#include "giulia_gpu_memory.h"
#include "giulia_gpu_gmu_boot.h"
#include "giulia_gpu_cmd_db.h"
#include "giulia_gpu_a750_legacy_hfi.h"
#include "giulia_gpu_g3_probe.h"
#include "giulia_gpu_a750_start.h"
#include "giulia_gpu_a750_ring.h"
#include "giulia_gpu_uabi.h"
#include "giulia_gpu_submit.h"
#include "giulia_gpu_a750_live.h"
#include "giulia_gpu_a750_blit.h"
#include "giulia_gpu_a750_compute.h"
#include "giulia_gpu_a750_draw3d.h"
#include "giulia_gpu_a750_tex.h"
#include "giulia_gpu_userclient.h"
#include "giulia_gpu_fence_provider.h"
#include "giulia_gpu_platform.h"
#include "giulia_gpu_hfi.h"
#include "giulia_platform_power.h"
#include "giulia_gpu_control.h"
#include "giulia_gpu_terminal.h"

static struct ggf_registration gpuFenceProvider;

extern "C" void giulia_gpu_log_event(void *, const struct gg_event *) {}
extern "C" int giulia_gpu_gmu_load(const struct gg_gmu_ops *, struct gg_gmu_state *,
    const void *, size_t, struct gg_fw_block *, size_t) { return 1; }
extern "C" int giulia_gpu_gmu_start(const struct gg_gmu_ops *, struct gg_gmu_state *) { return 1; }

struct GiuliaGPU : public IOService {
    unsigned mode = 3, reservationCount = 0, firmwarePowerState = GGPH_PREPARED, hfiIndex = 0;
    bool hostPrepared = true, firmwareVerified = true, smmuActive = false, gmuFaulted = false;
    bool gmuWindowMapped = false, gmuActive = false, manualMemoryPinned = false, platformPoisoned = false;
    bool zapAuthenticated = false, hardwareReady = false;
    uint32_t nextUserClientId = 1u;
    struct gg_a750_live_state *liveState = nullptr;
    IOLock *liveLock = nullptr;
    unsigned retains = 0;
    uint64_t gmuRoot = 0x8cb7b8000ULL, gpuRoot = 0x8cb738000ULL;
    struct ggs_state scmState{};
    struct gpp_report firmwarePower{};
    struct gg_gmu_state gmuState{};
    IOMemoryDescriptor *gmuMemory = nullptr;
    IOMemoryMap *gmuMap = nullptr;
    IOMemoryMap *firmwareMap = nullptr;
    IOBufferMemoryDescriptor *tableMemory = nullptr, *gpuTableMemory = nullptr;
    IOBufferMemoryDescriptor *allocations[GG_FW_MAX_BLOCKS]{};
    unsigned gmuLoadCalls = 0, gmuStartCalls = 0, smmuAsid = 0, smmuBank = 0, smmuSlot = 0;
    void retain() { ++retains; }
    bool gmuEnsureWindow();
    struct ggb_config gmuConfigValues();
    struct gg_gmu_ops gmuOps();
    int gmuCommand(unsigned);
    void gmuReport();
    int cmdDbCommand();
    int gmuProbeCommand();
    int a750StartCommand();
    int a750RingCommand();
    int a750Ib1Command();
    int a750OnlineCommand();
    int a750OfflineCommand();
    int a750BlitCommand();
    int a750UabiSmokeCommand();
    int a750ComputeCommand();
    int a750Draw3dCommand();
    int a750TexCommand();
    int a750PresentCommand();
    int a750PresentClearCommand();
    int a750UcSmokeCommand();
    int a750UcComputeCommand();
    int a750OfflineLocked(bool fromWatchdog);
    void a750WatchdogTick();
    using IOService::newUserClient;
    IOReturn newUserClient(task_t owningTask, void *securityID, UInt32 type,
                           IOUserClient **handler) override;
    bool isHardwareReady() const;
    bool isLiveOnline() const;
    uint32_t liveEpoch() const;
    int liveMapBo(IOBufferMemoryDescriptor *mem, uint64_t aligned_size, uint64_t iova,
                  uint32_t flags, uint32_t *epoch_out);
    void liveUnmapBo(uint64_t iova, uint64_t aligned_size, uint32_t mapped_epoch);
    int liveDispatchRing(struct ggu_context *ctx, uint32_t selector,
                         const void *in_buf, size_t in_len,
                         void *out_buf, size_t out_cap, size_t *out_used);
    uint32_t allocUserContextId();
    int uabiReadTimestamp(uint64_t *ts_out);
    int uabiValidateHwFenceEpoch(uint64_t epoch, uint32_t queue_index);
    static int platformScmCall(void *, struct ggs_regs *r) {
        uint64_t fn = r->x[0];
        r->x[0] = 0;
        r->x[1] = (fn == 0x42000601u || fn == 0xc2000601u) ? 1u : 0u;
        return 0;
    }
    static int platformScmDelay(void *, unsigned) { return 0; }
    static int readRegister(void *, unsigned window, uint32_t offset, uint32_t *v);
    static int gmuProbeRead(void *, unsigned, uint32_t, uint32_t *);
    static int gmuProbeDelay(void *, unsigned);
    static int a750Read32(void *, unsigned, uint32_t, uint32_t *);
    static int a750Write32(void *, unsigned, uint32_t, uint32_t);
    static int a750Read64(void *, unsigned, uint32_t, uint64_t *);
    static int a750Write64(void *, unsigned, uint32_t, uint64_t);
    static int a750RingRead32(void *, unsigned, uint32_t, uint32_t *);
    static int a750RingWrite32(void *, unsigned, uint32_t, uint32_t);
    static int a750RingRead64(void *, unsigned, uint32_t, uint64_t *);
    static int a750RingWrite64(void *, unsigned, uint32_t, uint64_t);
    static int a750RingZapLoad(void *, int *);
    static int a750RingSmmuAperture(void *, int *);
    static void a750RingCheckpoint(void *, const char *, uint32_t, uint32_t);
    static int a750Barrier(void *);
    static int a750DelayUs(void *, unsigned);
    static int a750ScmCall(void *, struct ggs_regs *);
    static int a750ScmDelay(void *, unsigned);
    static int a750ScmPrereq(void *, unsigned);
    static int a750ScmGpuInit(void *, int *);
    static int a750CachePublish(void *, const void *, size_t);
    static int gmuReadWord(void *, uint32_t, uint32_t *);
    static int gmuWriteWord(void *, uint32_t, uint32_t);
    static int gmuBarrierFn(void *);
    static int gmuWaitFn(void *, unsigned);
    static int gmuPreconditions(void *);
    static int gmuRamMatches(void *, uint32_t, const uint8_t *, size_t);
    static int gmuConfigureFn(void *);
    static int gmuHfiFn(void *);
    static int gmuHealthyFn(void *);
};

int GiuliaGPU::readRegister(void *, unsigned window, uint32_t offset, uint32_t *v)
{
    ++g_reg_reads;
    if (window == GG_G3_WIN_GCC && offset == GG_G3_OFF_GCC_CFG) { *v = g_gcc_cfg; return 0; }
    if (window == GG_G3_WIN_GPUCC) {
        switch (offset) {
        case GG_G3_OFF_GPUCC_CX_GDSC:     *v = g_cx_gdsc; return 0;
        case GG_G3_OFF_GPUCC_CX_HW:       *v = g_cx_hw; return 0;
        case GG_G3_OFF_GPUCC_GX_GDSC:     *v = g_gx_gdsc; return 0;
        case GG_G3_OFF_GPUCC_PLL1_MODE:   *v = g_pll1; return 0;
        case GG_G3_OFF_GPUCC_GMU_RCG_CMD: *v = g_gmu_rcg_cmd; return 0;
        case GG_G3_OFF_GPUCC_GMU_RCG_CFG: *v = g_gmu_rcg_cfg; return 0;
        case GG_G3_OFF_GPUCC_GMU_CBCR:    *v = g_gmu_cbcr; return 0;
        case GG_G3_OFF_GPUCC_HUB_CBCR:    *v = g_hub_cbcr; return 0;
        case GG_G3_OFF_GPUCC_HUB_RCG_CMD: *v = g_hub_rcg_cmd; return 0;
        case GG_G3_OFF_GPUCC_HUB_RCG_CFG: *v = g_hub_rcg_cfg; return 0;
        case GG_G3_OFF_GPUCC_SMMU_CLK:    *v = g_smmu_clk; return 0;
        default: return 1;
        }
    }
    if (window == GG_G3_WIN_SMMU) {
        switch (offset) {
        case GG_G3_OFF_SMMU_SCR0: *v = g_smmu_scr0; return 0;
        case GG_G3_OFF_SMMU_ID0:  *v = g_smmu_id0; return 0;
        case GG_G3_OFF_SMMU_ID1:  *v = g_smmu_id1; return 0;
        case GG_G3_OFF_SMMU_ID2:  *v = g_smmu_id2; return 0;
        case GG_G3_OFF_SMMU_GFSR: *v = g_smmu_gfsr; return 0;
        default: return 1;
        }
    }
    return 1;
}

#include "giulia_gpu_gmu_impl.h"
#include "giulia_gpu_userclient_impl.h"

/* Real iOS 16 userspace smoke tool compiled directly against GiuliaGPU + GiuliaGPUUserClient! */
static GiuliaGPU *g_smoke_gpu = nullptr;
static IOUserClient *g_smoke_uc = nullptr;
static std::vector<std::pair<uint32_t, IOMemoryDescriptor *>> g_smoke_maps;

#define GIULIA_GPU_SMOKE_HOST_MOCK 1
#define GIULIA_GPU_SMOKE_NO_MAIN   1
#include "tools/giulia_gpu_smoke.c"

extern "C" {
task_port_t mach_task_self(void) { return 1u; }
void *IOServiceMatching(const char *name) { return (void *)name; }
io_service_t IOServiceGetMatchingService(uint32_t, void *matching) {
    return (matching && strcmp((const char *)matching, "GiuliaGPU") == 0 && g_smoke_gpu) ? 1u : 0u;
}
kern_return_t IOObjectRelease(io_service_t) { return KERN_SUCCESS; }
kern_return_t IOServiceOpen(io_service_t svc, task_port_t, uint32_t type, io_connect_t *connect) {
    if (svc != 1u || !g_smoke_gpu || !connect) return kIOReturnBadArgument;
    IOUserClient *uc = nullptr;
    IOReturn r = g_smoke_gpu->newUserClient(nullptr, nullptr, type, &uc);
    if (r != kIOReturnSuccess || !uc) return r;
    g_smoke_uc = uc;
    *connect = 1u;
    return KERN_SUCCESS;
}
kern_return_t IOServiceClose(io_connect_t conn) {
    if (conn != 1u || !g_smoke_uc) return kIOReturnBadArgument;
    g_smoke_uc->clientClose();
    g_smoke_uc->release();
    g_smoke_uc = nullptr;
    return KERN_SUCCESS;
}
kern_return_t IOConnectCallStructMethod(io_connect_t conn, uint32_t selector,
                                        const void *inStruct, size_t inCnt,
                                        void *outStruct, size_t *outCnt) {
    if (conn != 1u || !g_smoke_uc) return kIOReturnBadArgument;
    IOExternalMethodArguments a{};
    a.structureInput = inStruct;
    a.structureInputSize = (uint32_t)inCnt;
    a.structureOutput = outStruct;
    a.structureOutputSize = outCnt ? (uint32_t)*outCnt : 0u;
    IOReturn r = g_smoke_uc->externalMethod(selector, &a, nullptr, nullptr, nullptr);
    if (outCnt) *outCnt = a.structureOutputSize;
    return r;
}
kern_return_t IOConnectMapMemory64(io_connect_t conn, uint32_t memoryType, task_port_t,
                                   mach_vm_address_t *atAddress, mach_vm_size_t *ofSize, IOOptionBits) {
    if (conn != 1u || !g_smoke_uc || !atAddress || !ofSize) return kIOReturnBadArgument;
    IOOptionBits opts = 0u;
    IOMemoryDescriptor *mem = nullptr;
    IOReturn r = g_smoke_uc->clientMemoryForType(memoryType, &opts, &mem);
    if (r != kIOReturnSuccess || !mem) return r;
    assert(opts == kIOMapWriteCombineCache);
    g_smoke_maps.push_back({memoryType, mem});
    *atAddress = (mach_vm_address_t)(uintptr_t)mem->getBytesNoCopy();
    *ofSize = (mach_vm_size_t)mem->getLength();
    return KERN_SUCCESS;
}
kern_return_t IOConnectUnmapMemory64(io_connect_t conn, uint32_t memoryType, task_port_t, mach_vm_address_t) {
    if (conn != 1u) return kIOReturnBadArgument;
    for (auto it = g_smoke_maps.begin(); it != g_smoke_maps.end(); ++it) {
        if (it->first == memoryType) {
            it->second->release();
            g_smoke_maps.erase(it);
            return KERN_SUCCESS;
        }
    }
    return kIOReturnNotFound;
}
}

static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static void populate_cmd_db()
{
    static const uint16_t gfx[] = { 0, 0x34, 0x38, 0x3c, 0x40, 0x50, 0x80, 0x90, 0xc0, 0xe0, 0x100, 0x140, 0x180, 0x1a0 };
    static const uint16_t mx[]  = { 0, 0x40, 0x80, 0xc0, 0x100, 0x140, 0x180, 0x1a0 };
    static const uint16_t cx[]  = { 0, 0x40, 0x80, 0x100, 0x140 };
    static const uint16_t gmxc[] = { 0, 0x40, 0x80, 0x100, 0x140, 0x180 };
    memset(g_cmd_db_buf, 0, sizeof(g_cmd_db_buf));
    put32(g_cmd_db_buf + 0, GG_CMD_DB_VERSION);
    put32(g_cmd_db_buf + 4, GG_CMD_DB_MAGIC);
    uint8_t *rh0 = g_cmd_db_buf + 8;
    put16(rh0 + 0, GG_CMD_DB_HW_ARC); put16(rh0 + 2, 0x000); put16(rh0 + 4, 0x080); put16(rh0 + 6, 4); put16(rh0 + 8, 0x100);
    uint8_t *rh1 = g_cmd_db_buf + 24;
    put16(rh1 + 0, GG_CMD_DB_HW_BCM); put16(rh1 + 2, 0x100); put16(rh1 + 4, 0x180); put16(rh1 + 6, 4); put16(rh1 + 8, 0x100);
    uint8_t *data = g_cmd_db_buf + GG_CMD_DB_HEADER_BYTES;
    const char *anames[4] = { "gfx.lvl", "mx.lvl", "cx.lvl", "gmxc.lvl" };
    const uint32_t aaddrs[4] = { 0x30050u, 0x30010u, 0x30000u, 0x30060u };
    const uint16_t *atabs[4] = { gfx, mx, cx, gmxc };
    const unsigned acnts[4] = { 14, 8, 5, 6 };
    for (unsigned i = 0; i < 4; ++i) {
        uint8_t *e = data + i * 24u;
        uint8_t *a = data + 0x080u + i * 32u;
        memcpy(e, anames[i], strlen(anames[i]));
        put32(e + 16, aaddrs[i]); put16(e + 20, 32); put16(e + 22, (uint16_t)(i * 32u));
        for (unsigned k = 0; k < acnts[i]; ++k) put16(a + k * 2u, atabs[i][k]);
    }
    const char *bnames[4] = { "SH0", "MC0", "ACV", "CN0" };
    const uint32_t baddrs[4] = { 0x50000u, 0x50004u, 0x50098u, 0x5005cu };
    const uint32_t bunits[4] = { 1000000u, 1000000u, 1u, 1000000u };
    const uint16_t bwidths[4] = { 16u, 4u, 1u, 4u };
    const uint8_t bvcds[4] = { 0u, 1u, 2u, 3u };
    for (unsigned i = 0; i < 4; ++i) {
        uint8_t *e = data + 0x100u + i * 24u;
        uint8_t *a = data + 0x180u + i * 8u;
        memcpy(e, bnames[i], strlen(bnames[i]));
        put32(e + 16, baddrs[i]); put16(e + 20, 8); put16(e + 22, (uint16_t)(i * 8u));
        put32(a + 0, bunits[i]); put16(a + 4, bwidths[i]); a[6] = bvcds[i];
    }
}

static bool has_log(const char *needle)
{
    for (const auto &line : g_logs)
        if (line.find(needle) != std::string::npos)
            return true;
    return false;
}

int main()
{
    GiuliaGPU gpu;

    /* 1. Power gate enforced: when firmwarePowerState != GGPH_PREPARED or mode < 3, ZERO mappings/reads */
    gpu.firmwarePowerState = GGPH_RECORDED;
    assert(gpu.cmdDbCommand() == 1);
    assert(gpu.gmuProbeCommand() == 1);
    assert(g_desc_creates == 0 && g_reg_reads == 0 && g_delay_calls == 0);
    assert(has_log("GIULIA GPU CMDDB: rejected reason=power-not-prepared"));
    assert(has_log("GIULIA GPU GMU PROBE: rejected reason=power-not-prepared"));

    gpu.firmwarePowerState = GGPH_PREPARED;
    gpu.mode = 2;
    assert(gpu.cmdDbCommand() == 1);
    assert(gpu.gmuProbeCommand() == 1);
    assert(g_desc_creates == 0 && g_reg_reads == 0);

    /* 2. Full gpu.cmddb success on SM8650 Ace 5 database */
    gpu.mode = 3;
    populate_cmd_db();
    g_logs.clear();
    assert(gpu.cmdDbCommand() == 0);
    assert(g_live_descs == 0 && g_live_maps == 0 && g_live_allocs == 0 && g_live_bytes == 0);
    assert(has_log("GIULIA GPU CMDDB: arc=gfx.lvl rc=0 addr=0x30050"));
    assert(has_log("GIULIA GPU CMDDB: bcm=SH0 rc=0 addr=0x50000"));
    assert(has_log("GIULIA GPU CMDDB: bcm=CN0 rc=0 addr=0x5005c"));
    assert(has_log("GIULIA GPU CMDDB: perf_table rc=0 hdr_rc=0 gpu_lvls=13 gmu_lvls=3 gmxc=1"));
    assert(has_log("GIULIA GPU CMDDB: bw_table rc=0 hdr_rc=0 lvls=10 ddr_n=3 ddr_mask=0x7 cnoc_n=1 cnoc_mask=0x1"));
    assert(has_log("GIULIA GPU CMDDB: result=ok tables_valid=1 device_writes=0 acceleration=0"));

    /* 3. Corrupt cmd-db & failed map both clean up with 0 leaks */
    memset(g_cmd_db_buf, 0, 16);
    g_logs.clear();
    assert(gpu.cmdDbCommand() == 1);
    assert(g_live_descs == 0 && g_live_maps == 0 && g_live_allocs == 0 && g_live_bytes == 0);
    assert(has_log("GIULIA GPU CMDDB: result=fail tables_valid=0"));

    g_fail_map = true;
    g_logs.clear();
    assert(gpu.cmdDbCommand() == 1);
    assert(g_live_descs == 0 && g_live_maps == 0 && g_live_allocs == 0 && g_live_bytes == 0);
    assert(has_log("GIULIA GPU CMDDB: result=fail reason=map-failed"));
    g_fail_map = false;

    /* 4. Full gpu.gmu.probe success with 1 ms AON rollover across 0xffffffff */
    memset(g_gmu_win, 0, sizeof(g_gmu_win));
    g_gmu_win[0x2000 / 4] = 0x1u;        /* CM3_SYSRESET = 1 */
    g_gmu_win[0x2070 / 4] = 0x0u;        /* CM3_FW_INIT_RESULT = 0 */
    g_gmu_win[0x2340 / 4] = 0x3u;        /* GFX_PWR_CLK_STATUS = off */
    g_gmu_win[0x2600 / 4] = 0x0u;        /* HFI_CTRL_STATUS = 0 */
    g_aon_ticks = 0x00000001fffffe00ULL; /* wraps 32-bit boundary during 1 ms delay */
    sync_aon_window();
    g_logs.clear();
    assert(gpu.gmuProbeCommand() == 0);
    assert(g_live_descs == 0 && g_live_maps == 0 && g_live_allocs == 0 && g_live_bytes == 0);
    assert(g_delay_calls == 1 && g_last_delay_us == 1000u);
    assert(!gpu.gmuWindowMapped); /* Never mutates the RW gmuWindowMapped state */
    assert(has_log("GIULIA GPU GMU PROBE: stage=probed valid_fields=0x7fffff power_prepared=1"));
    assert(has_log("gmu_rcg_cmd=0 gmu_rcg_cfg=0x303"));
    assert(has_log("smmu_id0=0x4c017e18 smmu_id1=0x40000016 smmu_id2=0x5511"));
    assert(has_log("sysreset=0x1 fw_init=0 hfi_status=0 gx_pwr_clk=0x3"));
    assert(has_log("aon_delta=19200 ticking=1"));
    assert(has_log("GIULIA GPU GMU PROBE: result=ok reset_held=1 smmu_id_ok=1 gmu_rcg_625=1 aon_ticking=1 device_writes=0 acceleration=0"));

    /* 5. Blocked CX power stops early and never maps 0x03d7c000 */
    unsigned before_descs = g_desc_creates;
    g_cx_gdsc = 0x1u;
    g_logs.clear();
    assert(gpu.gmuProbeCommand() == 1);
    assert(g_desc_creates == before_descs);
    assert(g_live_descs == 0 && g_live_maps == 0);
    assert(has_log("GIULIA GPU GMU PROBE: blocked stage=cx-off address=0x3d99108"));
    assert(has_log("GIULIA GPU GMU PROBE: result=fail"));

    /* 6. gpu.a750.start strict gates: giulia_debug=0 & power-not-prepared -> 0 mappings */
    g_debug_bootarg = 0;
    g_logs.clear();
    before_descs = g_desc_creates;
    assert(gpu.a750StartCommand() == 1);
    assert(g_desc_creates == before_descs && g_live_descs == 0 && g_live_maps == 0 && g_live_bufs == 0);
    assert(has_log("GIULIA GPU A750: rejected reason=debug-bootarg-required"));

    g_debug_bootarg = 1;
    gpu.firmwarePowerState = GGPH_RECORDED;
    g_logs.clear();
    assert(gpu.a750StartCommand() == 1);
    assert(g_desc_creates == before_descs && g_live_descs == 0 && g_live_maps == 0 && g_live_bufs == 0);
    assert(has_log("GIULIA GPU A750: rejected reason=power-or-host-not-prepared"));

    /* 7. gpu.a750.start clock phase (PLL1 0x100 -> LOCK_DET|OUTCTRL, RCG 0 -> 0x303) +
     *    clean transient window unmap + 0 IOMalloc leaks + PRR cleanup on pre-SMMU fail */
    gpu.firmwarePowerState = GGPH_PREPARED;
    IOBufferMemoryDescriptor hfiDesc{g_a750_hfi_ram, nullptr, 0x8c770c000ULL, 0x12000, false};
    IOBufferMemoryDescriptor logDesc{g_a750_log_ram, nullptr, 0x8c7720000ULL, 0x10000, false};
    IOBufferMemoryDescriptor vrbDesc{g_a750_vrb_ram, nullptr, 0x8c6b3c000ULL, 0x4000, false};
    IOBufferMemoryDescriptor tblDesc{g_a750_table_ram, nullptr, 0x8cb7b8000ULL, 0x80000, false};
    IOBufferMemoryDescriptor gpuTblDesc{g_a750_gputable_ram, nullptr, 0x8cb738000ULL, 0x80000, false};
    IOMemoryMap fwMap{(uint64_t)(uintptr_t)g_synth_pack};
    gpu.firmwareMap = &fwMap;
    gpu.tableMemory = &tblDesc;
    gpu.gpuTableMemory = &gpuTblDesc;
    gpu.allocations[0] = &hfiDesc;
    gpu.allocations[1] = &logDesc;
    gpu.allocations[2] = &vrbDesc;
    populate_cmd_db();
    memset(g_a750_gcc, 0, sizeof(g_a750_gcc));
    memset(g_a750_gpucc, 0, sizeof(g_a750_gpucc));
    memset(g_a750_smmu, 0, sizeof(g_a750_smmu));
    memset(g_a750_gmu, 0, sizeof(g_a750_gmu));
    g_a750_gcc[GG_A750_GCC_CFG / 4] = 0x3u;
    g_a750_gcc[GG_A750_GCC_MEMNOC / 4] = 0x3u;
    g_a750_gpucc[GG_A750_GPUCC_CX_GDSC / 4] = 0xf822f800u;
    g_a750_gpucc[GG_A750_GPUCC_CX_HW / 4] = 0x80000202u;
    g_a750_gpucc[GG_A750_PLL1_MODE / 4] = 0x100u;
    g_a750_gpucc[GG_A750_GPUCC_GMU_CBCR / 4] = 0x2001u;
    g_a750_gpucc[GG_A750_GPUCC_SMMU_CLK / 4] = 0x1u;
    g_a750_smmu[GG_A750_SMMU_ID0 / 4] = GG_A750_SMMU_ID0_SM8650;
    g_a750_gmu[(GG_A750_W_CM3_SYSRESET * 4u - GG_A750_GMU_FIRST) / 4u] = 1u;
    /* Leave SMMU S2CR=0 (!= 0x20000) so SMMU phase fails cleanly right after PLL1+RCG succeed */
    g_logs.clear();
    assert(gpu.a750StartCommand() == 1);
    assert(g_live_descs == 0 && g_live_maps == 0 && g_live_allocs == 0 && g_live_bytes == 0);
    assert(gpu.manualMemoryPinned && gpu.retains == 1);
    assert((g_a750_gpucc[GG_A750_PLL1_MODE / 4] & (GG_A750_PLL_LOCK_DET | GG_A750_PLL_OUTCTRL)) ==
           (GG_A750_PLL_LOCK_DET | GG_A750_PLL_OUTCTRL));
    assert(g_a750_gpucc[GG_A750_GPUCC_GMU_RCG_CFG / 4] == 0x303u);
    assert(has_log("GIULIA GPU A750: clock switched=1 pll1=0x100->0x80000105 rcg_cfg=0->0x303"));
    assert(has_log("GIULIA GPU A750: result=fail phase=smmu err=7"));
    assert(g_live_bufs == 0);

    /* 8. gpu.a750.ring strict gates: giulia_debug=0 & gmuActive/smmuActive=0 -> 0 allocations */
    g_debug_bootarg = 0;
    g_logs.clear();
    before_descs = g_desc_creates;
    assert(gpu.a750RingCommand() == 1);
    assert(g_desc_creates == before_descs && g_live_descs == 0 && g_live_maps == 0 && g_live_bufs == 0);
    assert(has_log("GIULIA GPU A750 RING: rejected reason=debug-bootarg-required"));

    g_debug_bootarg = 1;
    g_logs.clear();
    assert(gpu.a750RingCommand() == 1);
    assert(g_desc_creates == before_descs && g_live_descs == 0 && g_live_maps == 0 && g_live_bufs == 0);
    assert(has_log("GIULIA GPU A750 RING: rejected reason=gmu-or-smmu-not-ready"));

    /* 9. gpu.a750.ring pre-commit preflight fail (GX OFF) cleans up all 5 buffers with 0 leaks */
    gpu.gmuActive = true;
    gpu.smmuActive = true;
    gpu.gmuFaulted = false;
    memset(g_a750_smmu, 0, sizeof(g_a750_smmu));
    memset(g_a750_gmu, 0, sizeof(g_a750_gmu));
    memset(g_a750_gpu, 0, sizeof(g_a750_gpu));
    g_a750_smmu[GG_A750_SMMU_ID0 / 4u] = GG_A750_SMMU_ID0_SM8650;
    g_a750_gmu[(GG_A750_W_GFX_PWR_CLK * 4u - GG_A750_GMU_FIRST) / 4u] = 3u; /* GX OFF */
    g_logs.clear();
    assert(gpu.a750RingCommand() == 1);
    assert(g_live_descs == 0 && g_live_maps == 0 && g_live_bufs == 0 && g_live_allocs == 0 && g_live_bytes == 0);
    assert(!gpu.gmuFaulted);
    assert(has_log("GIULIA GPU A750 RING: result=fail phase=preflight err=2"));

    /* 10. gpu.a750.ring full success (ArmSmmu4K CB0 map -> GX config -> CP_ME_INIT ->
     *     CP_MEM_WRITE 0xA750BEEF -> CB0 restore) with ZERO LSan/ASan leaks */
    {
        uint32_t cb0 = GG_A750_SMMU_CB_BASE + GG_A750_SMMU_GPU_BANK * GG_A750_SMMU_CB_STRIDE;
        uint32_t cb2 = GG_A750_SMMU_CB_BASE + GG_A750_SMMU_GMU_BANK * GG_A750_SMMU_CB_STRIDE;
        g_a750_smmu[GG_A750_SMMU_ID0 / 4u] = GG_A750_SMMU_ID0_SM8650;
        g_a750_smmu[GG_A750_SMMU_GFSR / 4u] = 0u;
        g_a750_smmu[(GG_A750_SMMU_SMR_BASE + 4u * GG_A750_SMMU_GPU_SLOT) / 4u] =
            0x80000000u | GG_A750_SMMU_GPU_SID;
        g_a750_smmu[(GG_A750_SMMU_S2CR_BASE + 4u * GG_A750_SMMU_GPU_SLOT) / 4u] = GG_A750_SMMU_GPU_BANK;
        g_a750_smmu[(GG_A750_SMMU_SMR_BASE + 4u * GG_A750_RING_LPAC_SLOT) / 4u] = 0u;
        g_a750_smmu[(GG_A750_SMMU_S2CR_BASE + 4u * GG_A750_RING_LPAC_SLOT) / 4u] = 0x20000u;
        g_a750_smmu[cb0 / 4u] = 0x27u;
        g_a750_smmu[(cb0 + 0x04u) / 4u] = GG_A750_SMMU_GPU_ACTLR;
        g_a750_smmu[(cb0 + 0x30u) / 4u] = 0x80802020u;
        g_a750_smmu[cb2 / 4u] = 0x27u;
        g_a750_gmu[(GG_A750_W_CM3_SYSRESET * 4u - GG_A750_GMU_FIRST) / 4u] = 0u;
        g_a750_gmu[(GG_A750_W_CM3_FW_INIT * 4u - GG_A750_GMU_FIRST) / 4u] = GG_A750_FW_INIT_OK;
        g_a750_gmu[(GG_A750_W_GFX_PWR_CLK * 4u - GG_A750_GMU_FIRST) / 4u] = 0u;
        g_a750_gmu[(GG_A750_W_AHB_FENCE_CTRL * 4u - GG_A750_GMU_FIRST) / 4u] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_STATUS] = 0x10u;
        g_a750_gpu[GG_A750_W_CP_SQE_CNTL] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_SECVID_TRUST_CNTL] = 0u;
        g_logs.clear();
        assert(gpu.a750RingCommand() == 0);
        assert(g_live_descs == 0 && g_live_maps == 0 && g_live_bufs == 0 && g_live_allocs == 0 && g_live_bytes == 0);
        assert(!gpu.gmuFaulted);
        assert(g_a750_smmu[(GG_A750_SMMU_SMR_BASE + 4u * GG_A750_RING_LPAC_SLOT) / 4u] == 0u);
        assert(g_a750_smmu[(GG_A750_SMMU_S2CR_BASE + 4u * GG_A750_RING_LPAC_SLOT) / 4u] == 0x20000u);
        assert(has_log("GIULIA GPU A750 RING: step=enter"));
        assert(has_log("GIULIA GPU A750 RING: step=cb0_switch_ok"));
        assert(has_log("GIULIA GPU A750 RING: step=cb0_meta"));
        assert(has_log("GIULIA GPU A750 RING: step=gx_cfg_ok"));
        assert(has_log("GIULIA GPU A750 RING: step=sqe_ao_ok"));
        assert(has_log("GIULIA GPU A750 RING: step=wptr_written"));
        assert(has_log("GIULIA GPU A750 RING: step=cp_init_ok"));
        assert(has_log("GIULIA GPU A750 RING: step=fence_done"));
        assert(has_log("GIULIA GPU A750 RING: map cb0=1 restored=1 tbl=3"));
        assert(has_log("lpac=2"));
        assert(has_log("GIULIA GPU A750 RING: gmu pwr=0 fnc=0"));
        assert(has_log("GIULIA GPU A750 RING: rb0 wptr=25 rptr=25 sh=25 fence=0xa750beef(ok=1) ts=0xa7500001(ok=1)"));
        assert(has_log("GIULIA GPU A750 RING: result=ok phase=done err=0 sub=0 halt=1 rb=0 fence_ok=1 acceleration=0"));

        /* 11. gpu.a750.ring ZAP PAS 13 path (RBBM_SECVID_TRUST_CNTL=1 -> PAS 13 ->
         *     CP_SET_SECURE_MODE(0) -> CP_MEM_WRITE 0xA750BEEF) with ZERO LSan leaks */
        g_a750_smmu[(cb0 + 0x58u) / 4u] = 0u; /* model W1C clear from Test 10 CB0 restore */
        g_a750_gpu[GG_A750_W_RBBM_SECVID_TRUST_CNTL] = 1u;
        g_a750_gpu[GG_A750_W_CP_RB_RPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_WPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_SQE_CNTL] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_CGC_P2S_STATUS] = 0u;
        g_logs.clear();
        assert(gpu.a750RingCommand() == 0);
        assert(gpu.zapAuthenticated);
        assert(g_live_descs == 0 && g_live_maps == 0 && g_live_bufs == 0 && g_live_allocs == 0 && g_live_bytes == 0);
        assert(has_log("GIULIA GPU A750 RING: step=zap_init_img"));
        assert(has_log("GIULIA GPU A750 RING: step=zap_auth_reset"));
        assert(has_log("GIULIA GPU A750 RING: cp gx=107 cgc=1 unhalt=1 init=1 zap=1/1/1 secvid=0x1->0"));
        assert(has_log("GIULIA GPU A750 RING: rb0 wptr=27 rptr=27 sh=27 fence=0xa750beef(ok=1) ts=0xa7500001(ok=1)"));
        assert(has_log("GIULIA GPU A750 RING: result=ok phase=done err=0 sub=0 halt=1 rb=0 fence_ok=1 acceleration=0"));

        /* 12. gpu.a750.ib1 strict gates + full live IB1 proof + mismatch rollback (ZERO LSan leaks) */
        g_debug_bootarg = 0;
        g_logs.clear();
        assert(gpu.a750Ib1Command() == 1);
        assert(has_log("GIULIA GPU A750 IB1: rejected reason=debug-bootarg-required"));
        assert(g_live_descs == 0 && g_live_maps == 0 && g_live_bufs == 0 && g_live_allocs == 0 && g_live_bytes == 0);

        g_debug_bootarg = 1;
        g_a750_smmu[(cb0 + 0x58u) / 4u] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_SECVID_TRUST_CNTL] = 1u;
        g_a750_gpu[GG_A750_W_CP_RB_RPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_WPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_SQE_CNTL] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_CGC_P2S_STATUS] = 0u;
        g_ib1_drop_write = false;
        g_logs.clear();
        assert(gpu.a750Ib1Command() == 0);
        assert(g_live_descs == 0 && g_live_maps == 0 && g_live_bufs == 0 && g_live_allocs == 0 && g_live_bytes == 0);
        assert(has_log("GIULIA GPU A750 IB1: map cb0=1 restored=1 tbl=3"));
        assert(has_log("ib1=0x400a0000 scr=0x400b0000 lpac=2"));
        assert(has_log("GIULIA GPU A750 IB1: rb0 wptr=30 rptr=30 sh=30 ib_dw=15 rb_dw=16 fence=0xa7501b01(ok=1) f64=0xa7501b01(ok=1)"));
        assert(has_log("GIULIA GPU A750 IB1: scratch w0=0xcafebabe w1=0x12345678 w2=0x750a750a ib1_ok=1"));
        assert(has_log("GIULIA GPU A750 IB1: result=ok phase=done err=0 sub=0 halt=1 rb=0 fence_ok=1 ib1_ok=1 acceleration=0"));

        /* IB1 mismatch rollback cleans up all 7 DMA buffers + uabiCtx + res */
        g_a750_smmu[(cb0 + 0x58u) / 4u] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_SECVID_TRUST_CNTL] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_RPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_WPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_SQE_CNTL] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_CGC_P2S_STATUS] = 0u;
        g_ib1_drop_write = true;
        g_logs.clear();
        assert(gpu.a750Ib1Command() == 1);
        assert(g_live_descs == 0 && g_live_maps == 0 && g_live_bufs == 0 && g_live_allocs == 0 && g_live_bytes == 0);
        assert(has_log("GIULIA GPU A750 IB1: result=fail phase=fence-wait err=15 sub=0 halt=1 rb=1 fence_ok=1 ib1_ok=0 acceleration=0"));
        g_ib1_drop_write = false;
        gpu.gmuFaulted = false;
    }

    /* 13. GiuliaGPUUserClient (IOUserClient) full lifecycle & 7-selector dispatch */
    {
        IOUserClient *uc = nullptr;
        gpu.hardwareReady = false;
        assert(gpu.newUserClient(nullptr, nullptr, 1u, &uc) == kIOReturnBadArgument);
        assert(gpu.newUserClient(nullptr, nullptr, 0u, &uc) == kIOReturnSuccess && uc != nullptr);
        assert(g_live_ucs == 1);

        /* GET_PARAM works read-only anytime with hardware_ready=0 */
        struct ggu_get_param_req preq{};
        struct ggu_get_param_rsp prsp{};
        IOExternalMethodArguments a{};
        preq.param = GGU_PARAM_CHIP_ID;
        a.structureInput = &preq; a.structureInputSize = sizeof(preq);
        a.structureOutput = &prsp; a.structureOutputSize = sizeof(prsp);
        assert(uc->externalMethod(GGU_SEL_GET_PARAM, &a, nullptr, nullptr, nullptr) == kIOReturnSuccess);
        assert(a.structureOutputSize == sizeof(prsp) && prsp.value == 0x43051401u && strcmp(prsp.rev_name, "a750v2") == 0);

        preq.param = GGU_PARAM_RING_READY;
        a.structureOutputSize = sizeof(prsp);
        assert(uc->externalMethod(GGU_SEL_GET_PARAM, &a, nullptr, nullptr, nullptr) == kIOReturnSuccess);
        assert(prsp.value == 0u);

        gpu.hardwareReady = true;
        a.structureOutputSize = sizeof(prsp);
        assert(uc->externalMethod(GGU_SEL_GET_PARAM, &a, nullptr, nullptr, nullptr) == kIOReturnSuccess);
        assert(prsp.value == 1u);

        preq.param = GGU_PARAM_TIMESTAMP;
        a.structureOutputSize = sizeof(prsp);
        assert(uc->externalMethod(GGU_SEL_GET_PARAM, &a, nullptr, nullptr, nullptr) == kIOReturnSuccess);
        assert(prsp.value > 0u);

        /* GEM_NEW / GEM_INFO / GEM_CLOSE + leaked BO reclamation on clientClose */
        struct ggu_gem_new_req nreq{};
        struct ggu_gem_new_rsp nrsp1{}, nrsp2{};
        nreq.size = 0x4000u; nreq.flags = GGU_BO_WC;
        a = {}; a.structureInput = &nreq; a.structureInputSize = sizeof(nreq);
        a.structureOutput = &nrsp1; a.structureOutputSize = sizeof(nrsp1);
        assert(uc->externalMethod(GGU_SEL_GEM_NEW, &a, nullptr, nullptr, nullptr) == kIOReturnSuccess);
        assert(nrsp1.handle != 0u && g_live_bufs == 1);

        a = {}; a.structureInput = &nreq; a.structureInputSize = sizeof(nreq);
        a.structureOutput = &nrsp2; a.structureOutputSize = sizeof(nrsp2);
        assert(uc->externalMethod(GGU_SEL_GEM_NEW, &a, nullptr, nullptr, nullptr) == kIOReturnSuccess);
        assert(nrsp2.handle != nrsp1.handle && g_live_bufs == 2);

        struct ggu_gem_info_req ireq{};
        struct ggu_gem_info_rsp irsp{};
        ireq.handle = nrsp1.handle;
        a = {}; a.structureInput = &ireq; a.structureInputSize = sizeof(ireq);
        a.structureOutput = &irsp; a.structureOutputSize = sizeof(irsp);
        assert(uc->externalMethod(GGU_SEL_GEM_INFO, &a, nullptr, nullptr, nullptr) == kIOReturnSuccess);
        assert(irsp.iova == nrsp1.iova && irsp.size == 0x4000u);

        struct ggu_gem_close_req creq{};
        creq.handle = nrsp1.handle;
        a = {}; a.structureInput = &creq; a.structureInputSize = sizeof(creq);
        assert(uc->externalMethod(GGU_SEL_GEM_CLOSE, &a, nullptr, nullptr, nullptr) == kIOReturnSuccess);
        assert(g_live_bufs == 1);

        /* SUBMIT_IB & WAIT_FENCE cleanly return kIOReturnNotReady when no persistent RB0 is bound */
        struct ggu_submit_ib_req sreq{};
        struct ggu_submit_ib_rsp srsp{};
        sreq.nr_ibs = 1u; sreq.ibs[0].bo_handle = nrsp2.handle; sreq.ibs[0].dwords = 4u;
        a = {}; a.structureInput = &sreq; a.structureInputSize = sizeof(sreq);
        a.structureOutput = &srsp; a.structureOutputSize = sizeof(srsp);
        assert(uc->externalMethod(GGU_SEL_SUBMIT_IB, &a, nullptr, nullptr, nullptr) == kIOReturnNotReady);

        struct ggu_wait_fence_req wreq{};
        struct ggu_wait_fence_rsp wrsp{};
        wreq.fence_seq64 = 1u;
        a = {}; a.structureInput = &wreq; a.structureInputSize = sizeof(wreq);
        a.structureOutput = &wrsp; a.structureOutputSize = sizeof(wrsp);
        assert(uc->externalMethod(GGU_SEL_WAIT_FENCE, &a, nullptr, nullptr, nullptr) == kIOReturnNotReady);

        /* SYNCOBJ_IMPORT local timeline succeeds; HW_FENCE_V1 validates live gpuFenceProvider epoch */
        struct ggu_syncobj_import_req syreq{};
        struct ggu_syncobj_import_rsp syrsp{};
        syreq.kind = GGU_SYNCOBJ_KIND_LOCAL_FENCE;
        a = {}; a.structureInput = &syreq; a.structureInputSize = sizeof(syreq);
        a.structureOutput = &syrsp; a.structureOutputSize = sizeof(syrsp);
        assert(uc->externalMethod(GGU_SEL_SYNCOBJ_IMPORT, &a, nullptr, nullptr, nullptr) == kIOReturnSuccess);
        assert(syrsp.syncobj_handle != 0u);

        syreq.kind = GGU_SYNCOBJ_KIND_HW_FENCE_V1;
        syreq.fence_abi = 1u; syreq.provider_epoch = 42u;
        a.structureOutputSize = sizeof(syrsp);
        assert(uc->externalMethod(GGU_SEL_SYNCOBJ_IMPORT, &a, nullptr, nullptr, nullptr) == kIOReturnNotReady);

        /* Unknown selector returns kIOReturnUnsupported */
        a = {};
        assert(uc->externalMethod(99u, &a, nullptr, nullptr, nullptr) == kIOReturnUnsupported);

        /* clientClose + release reclaims leaked nrsp2 BO + frees uabiCtx, boSlots, clientLock */
        assert(uc->clientClose() == kIOReturnSuccess);
        uc->release();
        assert(g_live_ucs == 0 && g_live_locks == 0 && g_live_bufs == 0 &&
               g_live_allocs == 0 && g_live_bytes == 0 && g_live_descs == 0 && g_live_maps == 0);
    }

    /* 14. Milestone G5B: gpu.a750.online -> real iOS userspace giulia_gpu_smoke.c
     *     (IOConnectMapMemory64 via clientMemoryForType + live CB0 LPAE user-BO map +
     *     real RB0 CP_INDIRECT_BUFFER -> CP_MEM_WRITE 0xCAFEBABE/0x1337C0DE + HW fence)
     *     -> gpu.a750.offline with ZERO LSan/ASan/UBSan leaks! */
    {
        uint32_t cb0 = GG_A750_SMMU_CB_BASE + GG_A750_SMMU_GPU_BANK * GG_A750_SMMU_CB_STRIDE;
        gpu.liveLock = IOLockAlloc();
        gpu.gmuFaulted = false;
        gpu.hardwareReady = false;
        g_debug_bootarg = 0;
        g_logs.clear();
        assert(gpu.a750OnlineCommand() == 1);
        assert(has_log("GIULIA GPU A750 ONLINE: rejected reason=debug-bootarg-required"));

        g_debug_bootarg = 1;
        g_a750_smmu[(cb0 + 0x58u) / 4u] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_SECVID_TRUST_CNTL] = 1u;
        g_a750_gpu[GG_A750_W_CP_RB_RPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_WPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_SQE_CNTL] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_CGC_P2S_STATUS] = 0u;
        g_logs.clear();
        assert(gpu.a750OnlineCommand() == 0);
        assert(gpu.isLiveOnline() && gpu.isHardwareReady());
        assert(has_log("GIULIA GPU A750 RING: step=kept_online"));
        assert(has_log("GIULIA GPU A750 ONLINE: result=ok"));
        assert(has_log("va=0x40100000..0x43c00000"));

        /* Idempotent re-online & mutual exclusion with transient ring/ib1 commands */
        assert(gpu.a750OnlineCommand() == 0);
        assert(gpu.a750RingCommand() == 1);
        assert(has_log("GIULIA GPU A750 RING: rejected reason=already-online-use-offline-first"));
        assert(gpu.a750Ib1Command() == 1);
        assert(has_log("GIULIA GPU A750 IB1: rejected reason=already-online-use-offline-first"));

        /* Verify live 19.2 MHz GMU_ALWAYS_ON_COUNTER timestamp via GiuliaGPUUserClient */
        {
            uint32_t aon_lo = (GG_A750_W_GMU_ALWAYS_ON_COUNTER_L * 4u - GG_A750_GMU_FIRST) / 4u;
            uint32_t aon_hi = (GG_A750_W_GMU_ALWAYS_ON_COUNTER_H * 4u - GG_A750_GMU_FIRST) / 4u;
            IOUserClient *tsUc = nullptr;
            struct ggu_get_param_req preq{};
            struct ggu_get_param_rsp prsp{};
            IOExternalMethodArguments a{};
            g_a750_gmu[aon_lo] = 0x89abcdefu;
            g_a750_gmu[aon_hi] = 0x00000123u;
            assert(gpu.newUserClient(nullptr, nullptr, 0u, &tsUc) == kIOReturnSuccess && tsUc);
            preq.param = GGU_PARAM_TIMESTAMP;
            a.structureInput = &preq; a.structureInputSize = sizeof(preq);
            a.structureOutput = &prsp; a.structureOutputSize = sizeof(prsp);
            assert(tsUc->externalMethod(GGU_SEL_GET_PARAM, &a, nullptr, nullptr, nullptr) == kIOReturnSuccess);
            assert(prsp.value == 0x0000012389abcdefULL);
            /* Dead-bus 0xffffffffffffffff rejected with kIOReturnIOError */
            g_a750_gmu[aon_lo] = 0xffffffffu;
            g_a750_gmu[aon_hi] = 0xffffffffu;
            a.structureOutputSize = sizeof(prsp);
            assert(tsUc->externalMethod(GGU_SEL_GET_PARAM, &a, nullptr, nullptr, nullptr) == kIOReturnIOError);
            g_a750_gmu[aon_lo] = 0u;
            g_a750_gmu[aon_hi] = 0u;
            assert(tsUc->clientClose() == kIOReturnSuccess);
            tsUc->release();
        }

        /* Execute the REAL standalone iOS 16 userspace smoke tool end-to-end! */
        g_smoke_gpu = &gpu;
        assert(giulia_gpu_smoke_run() == 0);
        assert(g_smoke_maps.empty() && g_live_ucs == 0);
        assert(gpu.liveState && gpu.liveState->ring.total_submits == 1u);
        assert(gpu.liveState->cb0.mapped_bos == 0u && gpu.liveState->cb0.mapped_pages == 0u);
        assert(gpu.liveState->cb0.tlb_flushes == 4u); /* 2 map + 2 unmap */

        /* Clean gpu.a750.offline restores CB0, detaches LPAC, frees all 5 DMA buffers + MMIO maps */
        g_logs.clear();
        assert(gpu.a750OfflineCommand() == 0);
        assert(!gpu.isLiveOnline() && !gpu.hardwareReady && gpu.liveState == nullptr);
        assert(has_log("GIULIA GPU A750 OFFLINE: result=ok reason=manual"));
        assert(has_log("submits=1 bos=0 halt=1 restored=1 hardware_ready=0"));
        assert(g_live_bufs == 0 && g_live_descs == 0 && g_live_maps == 0 &&
               g_live_allocs == 0 && g_live_bytes == 0);

        /* 15. Watchdog AO fault detection while online -> clean watchdog offline + 0 leaks */
        g_a750_smmu[(cb0 + 0x58u) / 4u] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_SECVID_TRUST_CNTL] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_RPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_WPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_SQE_CNTL] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_CGC_P2S_STATUS] = 0u;
        assert(gpu.a750OnlineCommand() == 0);
        assert(gpu.isLiveOnline());
        g_logs.clear();
        gpu.a750WatchdogTick(); /* Healthy tick: stays online */
        assert(gpu.isLiveOnline());
        g_a750_smmu[(cb0 + 0x58u) / 4u] = 0x00000002u; /* Inject AO CB0 TF */
        gpu.a750WatchdogTick();
        assert(!gpu.isLiveOnline() && gpu.gmuFaulted && !gpu.hardwareReady && gpu.liveState == nullptr);
        assert(has_log("GIULIA GPU A750 WATCHDOG: fault"));
        assert(has_log("GIULIA GPU A750 OFFLINE: result=ok reason=watchdog"));
        /* Verify all 5 DMA buffers were intentionally retained on faulted CB0 (safety invariant) */
        assert(g_live_bufs == 5);
        while (!g_all_host_bufs.empty())
            g_all_host_bufs.back()->release();

        /* 16. Milestone G5C: gpu.a750.uabi_smoke (standalone auto-online/offline + already-online) */
        gpu.gmuFaulted = false;
        gpu.hardwareReady = false;
        g_a750_smmu[(cb0 + 0x58u) / 4u] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_SECVID_TRUST_CNTL] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_RPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_WPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_SQE_CNTL] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_CGC_P2S_STATUS] = 0u;
        g_logs.clear();
        assert(gpu.a750UabiSmokeCommand() == 0);
        assert(!gpu.isLiveOnline()); /* auto-offlined since it wasn't online before */
        assert(has_log("GIULIA GPU A750 UABI_SMOKE: bo ib=0x43a00000 res=0x43a04000"));
        assert(has_log("w0=0xcafebabe w1=0x1337c0de"));
        assert(has_log("GIULIA GPU A750 UABI_SMOKE: result=ok err=0 smoke_ok=1 kept_online=0 acceleration=0"));
        assert(g_live_bufs == 0 && g_live_descs == 0 && g_live_maps == 0 &&
               g_live_allocs == 0 && g_live_bytes == 0);

        /* 17. Milestone G5C: gpu.a750.blit (64x64 Fill 0xFF336699 + 64x64 Copy via CB0 L2[29] + CCU/UCHE flush) */
        /* 17a. Standalone: auto-online -> Pass A Fill -> Pass B Copy -> auto-offline (0 leaks) */
        g_a750_smmu[(cb0 + 0x58u) / 4u] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_RPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_WPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_SQE_CNTL] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_CGC_P2S_STATUS] = 0u;
        g_logs.clear();
        assert(gpu.a750BlitCommand() == 0);
        assert(!gpu.isLiveOnline());
        assert(has_log("GIULIA GPU A750 BLIT: bo ib=0x43a00000 src=0x43a04000 dst=0x43a08000"));
        assert(has_log("GIULIA GPU A750 BLIT: fill ok=1 mis=0 p0=0xff336699 pN=0xff336699"));
        assert(has_log("GIULIA GPU A750 BLIT: copy ok=1 mis=0"));
        assert(has_log("GIULIA GPU A750 BLIT: result=ok err=0 fill_ok=1 copy_ok=1 acceleration=0"));
        assert(g_live_bufs == 0 && g_live_descs == 0 && g_live_maps == 0 &&
               g_live_allocs == 0 && g_live_bytes == 0);

        /* 17b. Already online: gpu.a750.online -> uabi_smoke -> blit -> stays online -> offline (0 leaks) */
        g_a750_smmu[(cb0 + 0x58u) / 4u] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_RPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_WPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_SQE_CNTL] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_CGC_P2S_STATUS] = 0u;
        assert(gpu.a750OnlineCommand() == 0);
        assert(gpu.isLiveOnline());
        g_logs.clear();
        assert(gpu.a750UabiSmokeCommand() == 0);
        assert(gpu.isLiveOnline());
        assert(has_log("kept_online=1"));
        g_logs.clear();
        assert(gpu.a750BlitCommand() == 0);
        assert(gpu.isLiveOnline());
        assert(has_log("kept_online=1"));
        assert(has_log("GIULIA GPU A750 BLIT: result=ok err=0 fill_ok=1 copy_ok=1 acceleration=0"));
        assert(gpu.a750OfflineCommand() == 0);
        assert(!gpu.isLiveOnline());

        /* 18. Milestone G6 gpu.a750.compute: strict gate + standalone (offline->online->offline)
         *     + already-online (kept_online=1) running Pass A (64 fibers) & Pass B (256 fibers) */
        g_debug_bootarg = 0;
        g_logs.clear();
        assert(gpu.a750ComputeCommand() == 1);
        assert(has_log("GIULIA GPU A750 COMPUTE: rejected reason=debug-bootarg-required"));
        g_debug_bootarg = 1;

        g_a750_smmu[(cb0 + 0x58u) / 4u] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_RPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_WPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_SQE_CNTL] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_CGC_P2S_STATUS] = 0u;
        g_logs.clear();
        assert(gpu.a750ComputeCommand() == 0);
        assert(!gpu.isLiveOnline());
        assert(has_log("GIULIA GPU A750 COMPUTE: bo ib=0x43a00000 sh=0x43a04000 src=0x43a08000 dst=0x43a0c000"));
        assert(has_log("GIULIA GPU A750 COMPUTE: core ok=1 mis=0"));
        assert(has_log("GIULIA GPU A750 COMPUTE: const ok=1 mis=0"));
        assert(has_log("kept_online=0"));
        assert(has_log("GIULIA GPU A750 COMPUTE: result=ok err=0 core_ok=1 const_ok=1 acceleration=0"));
        assert(g_live_bufs == 0 && g_live_descs == 0 && g_live_maps == 0 &&
               g_live_allocs == 0 && g_live_bytes == 0);

        g_a750_smmu[(cb0 + 0x58u) / 4u] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_RPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_WPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_SQE_CNTL] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_CGC_P2S_STATUS] = 0u;
        assert(gpu.a750OnlineCommand() == 0);
        assert(gpu.isLiveOnline());
        g_logs.clear();
        assert(gpu.a750ComputeCommand() == 0);
        assert(gpu.isLiveOnline());
        assert(has_log("kept_online=1"));
        assert(has_log("GIULIA GPU A750 COMPUTE: result=ok err=0 core_ok=1 const_ok=1 acceleration=0"));
        assert(gpu.a750OfflineCommand() == 0);
        assert(!gpu.isLiveOnline());

        /* 19. Milestone G7 gpu.a750.draw3d: strict gate + standalone (offline->online->offline)
         *     + already-online (kept_online=1) running Pass A (flat 3D) & Pass B (Gouraud RGB 3D) */
        g_debug_bootarg = 0;
        g_logs.clear();
        assert(gpu.a750Draw3dCommand() == 1);
        assert(has_log("GIULIA GPU A750 DRAW3D: rejected reason=debug-bootarg-required"));
        g_debug_bootarg = 1;

        g_a750_smmu[(cb0 + 0x58u) / 4u] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_RPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_WPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_SQE_CNTL] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_CGC_P2S_STATUS] = 0u;
        g_logs.clear();
        assert(gpu.a750Draw3dCommand() == 0);
        assert(!gpu.isLiveOnline());
        assert(has_log("GIULIA GPU A750 DRAW3D: bo ib=0x43a00000 sh=0x43a04000 vb=0x43a08000 rt=0x43a0c000 bc=0x43a09000"));
        assert(has_log("GIULIA GPU A750 DRAW3D: bc last="));
        assert(has_log("GIULIA GPU A750 DRAW3D: flat ok=1 verified=1 lit=1128 in_mis=0 bg_mis=0 bg=0xff101820 c0=0xff33aa55 crc=0x91991dd8"));
        assert(has_log("GIULIA GPU A750 DRAW3D: grad ok=1 verified=1 lit=1128 mis=0 bg_mis=0 crc=0x8bf9c7e1"));
        assert(has_log("GIULIA GPU A750 DRAW3D: grad_px bg=0xff101820"));
        assert(has_log("kept_online=0"));
        assert(has_log("GIULIA GPU A750 DRAW3D: result=ok err=0 flat_ok=1 grad_ok=1 acceleration=0"));
        assert(g_live_bufs == 0 && g_live_descs == 0 && g_live_maps == 0 &&
               g_live_allocs == 0 && g_live_bytes == 0);

        g_a750_smmu[(cb0 + 0x58u) / 4u] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_RPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_WPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_SQE_CNTL] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_CGC_P2S_STATUS] = 0u;
        assert(gpu.a750OnlineCommand() == 0);
        assert(gpu.isLiveOnline());
        g_logs.clear();
        assert(gpu.a750Draw3dCommand() == 0);
        assert(gpu.isLiveOnline());
        assert(has_log("kept_online=1"));
        assert(has_log("GIULIA GPU A750 DRAW3D: result=ok err=0 flat_ok=1 grad_ok=1 acceleration=0"));
        assert(gpu.a750OfflineCommand() == 0);
        assert(!gpu.isLiveOnline());

        /* 20. Milestone G8 gpu.a750.tex: strict gate + standalone (offline->online->offline)
         *     + already-online (kept_online=1) running Pass A (opaque) & Pass B (OVER blend) */
        g_debug_bootarg = 0;
        g_logs.clear();
        assert(gpu.a750TexCommand() == 1);
        assert(has_log("GIULIA GPU A750 TEX: rejected reason=debug-bootarg-required"));
        g_debug_bootarg = 1;

        g_a750_smmu[(cb0 + 0x58u) / 4u] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_RPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_WPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_SQE_CNTL] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_CGC_P2S_STATUS] = 0u;
        g_sim_tex_samp_iova = 0u;
        g_sim_tex_const_iova = 0u;
        g_logs.clear();
        assert(gpu.a750TexCommand() == 0);
        assert(!gpu.isLiveOnline());
        assert(has_log("GIULIA GPU A750 TEX: bo ib=0x43a00000 sh=0x43a04000 vb=0x43a08000 tex=0x43a0c000 rt=0x43a10000"));
        assert(has_log("GIULIA GPU A750 TEX: opaque ok=1 verified=1 lit=1024 in_mis=0 bg_mis=0 bg=0xff101820"));
        assert(has_log("crc=0xd0d7eb36"));
        assert(has_log("GIULIA GPU A750 TEX: blend ok=1 verified=1 lit=1024 mis=0 bg_mis=0 bg=0xff101820"));
        assert(has_log("crc=0xeef18b7b"));
        assert(has_log("kept_online=0"));
        assert(has_log("GIULIA GPU A750 TEX: result=ok err=0 opaque_ok=1 blend_ok=1 acceleration=0"));
        assert(g_live_bufs == 0 && g_live_descs == 0 && g_live_maps == 0 &&
               g_live_allocs == 0 && g_live_bytes == 0);

        g_a750_smmu[(cb0 + 0x58u) / 4u] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_RPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_WPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_SQE_CNTL] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_CGC_P2S_STATUS] = 0u;
        g_sim_tex_samp_iova = 0u;
        g_sim_tex_const_iova = 0u;
        assert(gpu.a750OnlineCommand() == 0);
        assert(gpu.isLiveOnline());
        g_logs.clear();
        assert(gpu.a750TexCommand() == 0);
        assert(gpu.isLiveOnline());
        assert(has_log("kept_online=1"));
        assert(has_log("GIULIA GPU A750 TEX: result=ok err=0 opaque_ok=1 blend_ok=1 acceleration=0"));
        assert(gpu.a750OfflineCommand() == 0);
        assert(!gpu.isLiveOnline());

        /* Milestone G9: gpu.a750.present 2x2 OLED showcase (all 4 real HW passes) */
        g_a750_smmu[(cb0 + 0x58u) / 4u] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_RPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_WPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_SQE_CNTL] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_CGC_P2S_STATUS] = 0u;
        g_sim_tex_samp_iova = 0u;
        g_sim_tex_const_iova = 0u;
        g_present_calls.clear();
        g_overlay_calls.clear();
        g_overlay_clear_calls = 0u;
        g_logs.clear();
        g_debug_bootarg = 0;
        assert(gpu.a750PresentCommand() == 1);
        assert(has_log("rejected reason=debug-bootarg-required"));
        assert(g_present_calls.empty());
        assert(g_overlay_calls.empty());
        assert(gpu.a750PresentClearCommand() == 1);
        assert(g_overlay_clear_calls == 0u);
        g_debug_bootarg = 1;
        g_logs.clear();
        assert(gpu.a750PresentCommand() == 0);
        assert(!gpu.isLiveOnline());
        assert(has_log("GIULIA GPU A750 PRESENT: layout=2x2 scale=6 border=6 card=230,988,804x804"));
        assert(has_log("flat_ok=1(crc=0x91991dd8)"));
        assert(has_log("grad_ok=1("));
        assert(has_log("opaque_ok=1(crc=0xd0d7eb36)"));
        assert(has_log("blend_ok=1(crc=0xeef18b7b)"));
        assert(has_log("fb shown=4/4 overlay=1"));
        assert(has_log("GIULIA GPU A750 PRESENT: result=ok err=0 presented=1 fb_ok=1 acceleration=0"));
        assert(g_overlay_calls.size() == 4u);
        assert(g_overlay_clear_calls == 0u);
        assert(g_present_calls.size() == 4u);
        assert(g_present_calls[0].dst_x == 236u && g_present_calls[0].dst_y == 994u);
        assert(g_present_calls[1].dst_x == 644u && g_present_calls[1].dst_y == 994u);
        assert(g_present_calls[2].dst_x == 236u && g_present_calls[2].dst_y == 1402u);
        assert(g_present_calls[3].dst_x == 644u && g_present_calls[3].dst_y == 1402u);
        for (const auto &c : g_present_calls) {
            assert(c.src_w == 64u && c.src_h == 64u && c.scale == 6u && c.border_px == 6u);
            assert(c.rgba.size() == 4096u);
        }
        assert(g_present_calls[0].rgba[0] == GG_A750_D3D_BG_COLOR);
        assert(g_present_calls[0].rgba[23u * 64u + 24u] == GG_A750_D3D_FLAT_COLOR);
        assert(g_present_calls[2].rgba[0] == GG_A750_D3D_BG_COLOR);
        assert(g_present_calls[3].rgba[0] == GG_A750_D3D_BG_COLOR);
        assert(g_present_calls[2].rgba[32u * 64u + 32u] != g_present_calls[3].rgba[32u * 64u + 32u]);
        /* Explicit gpu.a750.present.clear disables the persistent overlay. */
        g_logs.clear();
        assert(gpu.a750PresentClearCommand() == 0);
        assert(g_overlay_calls.empty());
        assert(g_overlay_clear_calls == 1u);
        assert(has_log("GIULIA GPU A750 PRESENT CLEAR: result=ok overlay=cleared"));
        /* Manual gpu.a750.offline auto-clears the overlay even when already offline. */
        g_a750_smmu[(cb0 + 0x58u) / 4u] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_RPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_WPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_SQE_CNTL] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_CGC_P2S_STATUS] = 0u;
        g_sim_tex_samp_iova = 0u;
        g_sim_tex_const_iova = 0u;
        assert(gpu.a750PresentCommand() == 0);
        assert(g_overlay_calls.size() == 4u);
        assert(gpu.a750OfflineCommand() == 0);
        assert(g_overlay_calls.empty());
        assert(g_overlay_clear_calls == 2u);

        /* 20. Wave 20C: gpu.a750.uc_smoke exercises GiuliaGPUUserClient end-to-end
         *     (debug gate, standalone auto-online/offline, and already-online). */
        g_logs.clear();
        g_debug_bootarg = 0;
        assert(gpu.a750UcSmokeCommand() == 1);
        assert(has_log("GIULIA GPU A750 UC_SMOKE: rejected reason=debug-bootarg-required"));
        assert(g_live_ucs == 0);

        g_debug_bootarg = 1;
        g_logs.clear();
        g_a750_smmu[(cb0 + 0x58u) / 4u] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_RPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_WPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_SQE_CNTL] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_CGC_P2S_STATUS] = 0u;
        assert(gpu.a750UcSmokeCommand() == 0);
        assert(!gpu.isLiveOnline());
        assert(has_log("GIULIA GPU A750 UC_SMOKE: param chip=0x43051401"));
        assert(has_log("va=0x40100000+0x3b00000 page=16384 max_bos=256"));
        assert(has_log("GIULIA GPU A750 UC_SMOKE: status smmu=0x0 cb0=0x0 far=0x0"));
        assert(has_log("kept_online=0"));
        assert(has_log("GIULIA GPU A750 UC_SMOKE: result=ok chip=0x43051401"));
        assert(has_log("w0=0xcafebabe w1=0x1337c0de fence=1 bos=0 err=0"));
        assert(g_live_ucs == 0 && g_live_bufs == 0 && g_live_descs == 0 &&
               g_live_maps == 0 && g_live_allocs == 0 && g_live_bytes == 0);

        /* Already online: stays online with 0 leaked BOs and clean teardown on offline. */
        g_a750_smmu[(cb0 + 0x58u) / 4u] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_RPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_WPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_SQE_CNTL] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_CGC_P2S_STATUS] = 0u;
        assert(gpu.a750OnlineCommand() == 0);
        g_logs.clear();
        assert(gpu.a750UcSmokeCommand() == 0);
        assert(gpu.isLiveOnline());
        assert(gpu.liveState && gpu.liveState->ring.total_submits == 1u);
        assert(gpu.liveState->cb0.mapped_bos == 0u && gpu.liveState->cb0.mapped_pages == 0u);
        assert(has_log("kept_online=1"));
        assert(has_log("GIULIA GPU A750 UC_SMOKE: result=ok chip=0x43051401"));
        assert(has_log("w0=0xcafebabe w1=0x1337c0de fence=1 bos=0 err=0"));
        assert(gpu.a750OfflineCommand() == 0);
        assert(!gpu.isLiveOnline());

        /* 21. Wave 21C: gpu.a750.uc_compute executes the 64-thread ir3 core compute
         *     shader exclusively through GiuliaGPUUserClient (CRC 0xc5355dc9). */
        g_logs.clear();
        g_debug_bootarg = 0;
        assert(gpu.a750UcComputeCommand() == 1);
        assert(has_log("GIULIA GPU A750 UC_COMPUTE: rejected reason=debug-bootarg-required"));
        assert(g_live_ucs == 0);

        g_debug_bootarg = 1;
        g_logs.clear();
        g_a750_smmu[(cb0 + 0x58u) / 4u] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_RPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_WPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_SQE_CNTL] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_CGC_P2S_STATUS] = 0u;
        assert(gpu.a750UcComputeCommand() == 0);
        assert(!gpu.isLiveOnline());
        assert(has_log("GIULIA GPU A750 UC_COMPUTE: param chip=0x43051401"));
        assert(has_log("va=0x40100000+0x3b00000 page=16384 max_bos=256"));
        assert(has_log("GIULIA GPU A750 UC_COMPUTE: status smmu=0x0 cb0=0x0 far=0x0"));
        assert(has_log("kept_online=0"));
        assert(has_log("GIULIA GPU A750 UC_COMPUTE: result=ok chip=0x43051401"));
        assert(has_log("ok=1 mis=0 w0=0xb750c0de wN=0xbefefbe4 crc=0xc5355dc9 fence=1 bos=0 err=0"));
        assert(g_live_ucs == 0 && g_live_bufs == 0 && g_live_descs == 0 &&
               g_live_maps == 0 && g_live_allocs == 0 && g_live_bytes == 0);

        /* Already online: stays online with 0 leaked BOs and clean teardown on offline. */
        g_a750_smmu[(cb0 + 0x58u) / 4u] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_RPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_RB_WPTR] = 0u;
        g_a750_gpu[GG_A750_W_CP_SQE_CNTL] = 0u;
        g_a750_gpu[GG_A750_W_RBBM_CGC_P2S_STATUS] = 0u;
        assert(gpu.a750OnlineCommand() == 0);
        g_logs.clear();
        assert(gpu.a750UcComputeCommand() == 0);
        assert(gpu.isLiveOnline());
        assert(gpu.liveState && gpu.liveState->ring.total_submits == 1u);
        assert(gpu.liveState->cb0.mapped_bos == 0u && gpu.liveState->cb0.mapped_pages == 0u);
        assert(has_log("kept_online=1"));
        assert(has_log("GIULIA GPU A750 UC_COMPUTE: result=ok chip=0x43051401"));
        assert(has_log("ok=1 mis=0 w0=0xb750c0de wN=0xbefefbe4 crc=0xc5355dc9 fence=1 bos=0 err=0"));
        assert(gpu.a750OfflineCommand() == 0);
        assert(!gpu.isLiveOnline());

        g_smoke_gpu = nullptr;
        IOLockFree(gpu.liveLock);
        gpu.liveLock = nullptr;
        assert(g_live_ucs == 0 && g_live_locks == 0 && g_live_bufs == 0 && g_live_descs == 0 &&
               g_live_maps == 0 && g_live_allocs == 0 && g_live_bytes == 0);
    }
    return 0;
}
'''


SIZEOF_HARNESS = r'''
#include <cstdint>
#include <cstddef>
#include <cstdio>
#include "giulia_gpu_pack.h"
#include "giulia_gpu_memory.h"
#include "giulia_gpu_hfi.h"
#include "giulia_gpu_dev.h"
#include "giulia_gpu_platform.h"
#include "giulia_gpu_power.h"
#include "giulia_gpu_control.h"
#include "giulia_gpu_gmu_boot.h"
#include "giulia_gpu_cmd_db.h"
#include "giulia_gpu_a750_legacy_hfi.h"
#include "giulia_gpu_g3_probe.h"
#include "giulia_gpu_a750_start.h"
#include "giulia_gpu_a750_ring.h"
#include "giulia_gpu_uabi.h"
#include "giulia_gpu_submit.h"
#include "giulia_gpu_a750_live.h"
#include "giulia_gpu_a750_blit.h"
#include "giulia_gpu_a750_compute.h"
#include "giulia_gpu_a750_draw3d.h"
#include "giulia_gpu_a750_tex.h"
#include "giulia_gpu_userclient.h"
#include "giulia_gpu_terminal.h"
#include "giulia_platform_power.h"
#include "giulia_gpu_gunyah_boot.h"
#include "giulia_gpu_hfi_alloc_pool.h"
#include "giulia_gpu_hfi_pump.h"
#include "giulia_gpu_stack.h"
#include "giulia_gpu_share_runtime.h"

struct IOService { uint8_t pad[256]; };
struct ggown_state;
struct IOMemoryDescriptor;
struct IOMemoryMap;
struct IOBufferMemoryDescriptor;
struct IOLock;
struct ggf_provider;
struct gg_a750_live_state;
typedef void *thread_t;

struct GiuliaGPUMirror : public IOService {
    struct ggr_report bootGunyah;
    bool bootGunyahCaptured;
    struct ggown_state *gunyahOwner;
    thread_t gunyahWorker;
    unsigned gunyahStopLatch;
    bool gunyahPinned, gunyahWorkerArmed;
    IOMemoryDescriptor *firmwareMemory;
    IOMemoryMap *firmwareMap;
    IOBufferMemoryDescriptor *tableMemory;
    IOBufferMemoryDescriptor *devMemory[GGD_CHUNKS], *gpuTableMemory;
    struct ggd_pool devPool;
    uint32_t devPacket[255]; bool devWritten[255];
    uint64_t gmuRoot, gpuRoot;
    IOBufferMemoryDescriptor *memstoreMemory;
    uint32_t memstoreFlags; bool memstoreMapped;
    bool ipcMapped; uint32_t ipcFlags;
    bool fenceMapped; uint32_t fenceFlags;
    const struct ggf_provider *fenceProvider;
    IOBufferMemoryDescriptor **secureData, *secureTables, *scmMemory, *zapMetadata;
    IOMemoryDescriptor *platformMemory[4], *zapMemory;
    IOMemoryMap *platformMaps[4], *zapMap;
    uint64_t *securePA, secureRoot, scmPA, zapMetadataPA;
    struct ggs_secure_slot secureSlots[GGS_SEC_CHUNKS];
    struct ggs_state scmState;
    bool platformPrepared, platformOwned, platformPoisoned, secureContextActive, zapAuthenticated;
    bool secureOwnershipReady, devMappingsManaged, devUcode[GGD_MAX];
    unsigned platformEpoch, platformSnapshotSequence;
    IOBufferMemoryDescriptor *allocations[GG_FW_MAX_BLOCKS];
    IOMemoryDescriptor *registerMemory[GGP_WINDOWS];
    IOMemoryMap *registerMaps[GGP_WINDOWS];
    IOLock *runtimeLock;
    bool workerRunning, stopping, terminalOwner;
    unsigned mode, reservationCount, tablePages, leafPages, observations;
    bool firmwareVerified, hostPrepared, manualMemoryPinned;
    unsigned hfiIndex, hfiSequence, hfiLastHeader;
    struct gga_pool hfiAllocPool;
    struct gga_ops hfiAllocOps;
    struct ggpp_state hfiPump;
    uint32_t hfiPumpScratch[64];
    bool hfiAllocReady;
    struct ggsk stackState;
    struct ggsk_ops stackOps[GGSK_STAGES];
    bool stackReady;
    struct ggsr_state shareRuntime;
    struct ggsh_owner shareOwner;
    struct ggsr_gate shareGate;
    IOBufferMemoryDescriptor *shareControl;
    uint8_t *shareControlCPU;
    uint64_t shareControlPA;
    bool shareControlReady;
    struct gg_gmu_state gmuState;
    IOMemoryDescriptor *gmuMemory;
    IOMemoryMap *gmuMap;
    bool gmuWindowMapped, gmuActive, gmuFaulted, smmuActive, hardwareReady;
    unsigned gmuLoadCalls, gmuStartCalls, smmuAsid, smmuBank, smmuSlot;
    uint32_t nextUserClientId;
    struct gg_a750_live_state *liveState;
    IOLock *liveLock;
    struct ggp_report powerObservation;
    struct gpp_report firmwarePower;
    unsigned firmwarePowerState;
};

static_assert(sizeof(GiuliaGPUMirror) <= 16384u, "GiuliaGPU exceeds 16384 bytes");
int main() { printf("sizeof(GiuliaGPUMirror)=%zu\n", sizeof(GiuliaGPUMirror)); return 0; }
'''


class GpuG3Hooks(unittest.TestCase):
    def test_runtime_cmddb_and_gmu_probe_adapter(self):
        zap = bytearray(0x600)
        struct.pack_into('<I', zap, 0, 0x464c457f)
        zap[4], zap[5] = 1, 1
        struct.pack_into('<I', zap, 28, 52)
        zap[40], zap[42], zap[44], zap[45] = 52, 32, 3, 0
        struct.pack_into('<I', zap, 52 + 16, 148)
        struct.pack_into('<I', zap, 84 + 0, 1)
        struct.pack_into('<I', zap, 84 + 4, 0x400)
        struct.pack_into('<I', zap, 84 + 16, 0x200)
        struct.pack_into('<I', zap, 84 + 20, 0x1000)
        struct.pack_into('<I', zap, 84 + 24, 1 << 27)
        struct.pack_into('<I', zap, 116 + 4, 0x100)
        struct.pack_into('<I', zap, 116 + 16, 0x180)
        struct.pack_into('<I', zap, 116 + 24, 0x02000000)
        assets = [struct.pack('<9I', 0x60000000, 0, 7, 4096, 0x0, 4, 0xefbeadde, 0, 0x12345678),
                  b'\0\0\0\0' + b'SQE\0' * 16, b'\0\0\0\0' + b'AQE\0' * 16, bytes(zap)]
        pack = bytearray(4096)
        pack[:8] = b'GGFWPK1\0'
        struct.pack_into('<4I', pack, 8, 0x43051401, 4, 0, 1)
        for index, data in enumerate(assets):
            struct.pack_into('<4I', pack, 64 + index * 64, index, len(pack), len(data), 0)
            pack[80 + index * 64:112 + index * 64] = hashlib.sha256(data).digest()
            pack.extend(data)
            pack.extend(bytes(-len(pack) % 4096))
        struct.pack_into('<I', pack, 16, len(pack))
        pin = ','.join(str(b) for b in hashlib.sha256(pack).digest())
        pack_bytes = ','.join(str(b) for b in pack)
        prefix = (
            f'#define GIULIA_GPU_FIRMWARE_PIN_H\n'
            f'#define GG_FIRMWARE_PACK_BYTES {len(pack)}u\n'
            f'static const unsigned char gg_firmware_pack_sha256[32]={{{pin}}};\n'
            f'static const unsigned char g_synth_pack[{len(pack)}]={{{pack_bytes}}};\n'
        )
        cc = os.environ.get('CC', 'cc')
        cxx = os.environ.get('CXX', 'c++')
        cflags = ['-std=c11', '-Wall', '-Wextra', '-Werror']
        flags = ['-std=c++17', '-Wall', '-Wextra', '-Werror', '-Wno-deprecated']
        if sys.platform != 'win32':
            cflags += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all']
            flags += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all']
        else:
            flags += ['-static']
        with tempfile.TemporaryDirectory(prefix='giulia-gpu-g3-') as folder:
            d = Path(folder)
            src = d / 'g3_runtime.cpp'
            smmu_obj = d / 'ArmSmmu4K.o'
            exe = d / ('g3_runtime.exe' if sys.platform == 'win32' else 'g3_runtime')
            src.write_text(prefix + HARNESS, encoding='utf-8')
            subprocess.run([cc, *cflags, '-c', str(ROOT / 'ios16/vendor/ArmSmmu4K/ArmSmmu4K.c'),
                            '-o', str(smmu_obj)], check=True)
            subprocess.run([cxx, *flags, *include_flags(ROOT),
                            '-I', str(ROOT / 'ios16/vendor/ArmSmmu4K'),
                            str(src), str(smmu_obj), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    def test_sizeof_giulia_gpu_under_16384(self):
        gpu_cpp = (ROOT / 'ios16/gpu/GiuliaGPU.cpp').read_text(encoding='utf-8')
        self.assertIn('static_assert(sizeof(GiuliaGPU) <= 16384u', gpu_cpp)
        cxx = os.environ.get('CXX', 'c++')
        with tempfile.TemporaryDirectory(prefix='giulia-gpu-sizeof-') as folder:
            d = Path(folder)
            src = d / 'sizeof.cpp'
            exe = d / ('sizeof.exe' if sys.platform == 'win32' else 'sizeof')
            src.write_text(SIZEOF_HARNESS, encoding='utf-8')
            subprocess.run([cxx, '-std=c++17', '-Wall', '-Wextra', '-Werror',
                            *include_flags(ROOT),
                            '-I', str(ROOT / 'ios16/vendor/ArmSmmu4K'),
                            str(src), '-o', str(exe)], check=True)
            out = subprocess.check_output([str(exe)], text=True)
            m = re.search(r'sizeof\(GiuliaGPUMirror\)=(\d+)', out)
            self.assertIsNotNone(m)
            self.assertLessEqual(int(m.group(1)), 16384)

    def test_gpu_patch_embeds_g3_headers_cleanly(self):
        with tempfile.TemporaryDirectory(prefix='giulia-gpu-patch-g3-') as folder:
            out = Path(folder)
            gpu_patch(out, ROOT)
            patch = (out / '0077-giulia-gpu-runtime.patch').read_text(encoding='utf-8')
            for header in ('giulia_gpu_cmd_db.h', 'giulia_gpu_a750_legacy_hfi.h', 'giulia_gpu_g3_probe.h', 'giulia_gpu_a750_start.h', 'giulia_gpu_a750_ring.h', 'giulia_gpu_a750_live.h', 'giulia_gpu_a750_blit.h', 'giulia_gpu_a750_compute.h', 'giulia_gpu_a750_draw3d.h', 'giulia_gpu_a750_tex.h', 'giulia_gpu_uabi.h', 'giulia_gpu_submit.h', 'giulia_gpu_userclient.h', 'giulia_gpu_userclient_impl.h'):
                self.assertIn(f'+++ b/iokit/Kernel/arm/{header}', patch)
                self.assertIn(f'+#include "{header}"', patch)

    def test_esr_isv1_and_no_automatic_g3_boot_calls(self):
        gmu_impl = (ROOT / 'ios16/gpu/giulia_gpu_gmu_impl.h').read_text(encoding='utf-8')
        self.assertIn('__asm__ volatile("ldr %w0, [%1]"', gmu_impl)
        self.assertIn('__asm__ volatile("str %w0, [%1]"', gmu_impl)
        self.assertIn('__asm__ volatile("ldr %0, [%1]"', gmu_impl)
        self.assertIn('__asm__ volatile("str %0, [%1]"', gmu_impl)
        self.assertIn('__asm__ volatile("dsb sy" ::: "memory")', gmu_impl)
        self.assertIn('firmwarePowerState!=GGPH_PREPARED', gmu_impl)
        self.assertIn('giulia_debug', gmu_impl)
        gpu_cpp = (ROOT / 'ios16/gpu/GiuliaGPU.cpp').read_text(encoding='utf-8')
        start_idx = gpu_cpp.index('bool GiuliaGPU::start(')
        start_body = gpu_cpp[start_idx:gpu_cpp.index('\n}', start_idx) + 2]
        self.assertNotIn('cmdDbCommand', start_body)
        self.assertNotIn('gmuProbeCommand', start_body)
        self.assertNotIn('a750StartCommand', start_body)
        self.assertNotIn('a750RingCommand', start_body)
        self.assertNotIn('a750Ib1Command', start_body)
        self.assertNotIn('a750OnlineCommand', start_body)
        self.assertNotIn('a750OfflineCommand', start_body)
        self.assertNotIn('a750BlitCommand', start_body)
        self.assertNotIn('a750UabiSmokeCommand', start_body)
        self.assertNotIn('a750ComputeCommand', start_body)
        self.assertNotIn('a750Draw3dCommand', start_body)
        self.assertNotIn('a750TexCommand', start_body)
        self.assertNotIn('a750PresentCommand', start_body)
        self.assertNotIn('a750PresentClearCommand', start_body)
        self.assertNotIn('a750UcSmokeCommand', start_body)
        self.assertNotIn('a750UcComputeCommand', start_body)


if __name__ == '__main__':
    unittest.main()
