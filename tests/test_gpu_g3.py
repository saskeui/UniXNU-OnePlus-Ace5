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

static uint8_t g_cmd_db_buf[0x20000];
static uint32_t g_gmu_win[0x4000 / 4];
static uint32_t g_a750_gcc[0x1000 / 4];
static uint32_t g_a750_gpucc[0x9800 / 4];
static uint32_t g_a750_smmu[0x40000 / 4];
static uint32_t g_a750_gmu[0x37000 / 4];
static uint32_t g_a750_rscc[0x4000 / 4];
static uint32_t g_a750_pdc[0x4000 / 4];
static uint32_t g_a750_gpu[0x10000 / 4];
static uint32_t g_a750_hfi_ram[0x12000 / 4];
static uint32_t g_a750_log_ram[0x10000 / 4];
static uint32_t g_a750_vrb_ram[0x4000 / 4];
static uint64_t g_a750_table_ram[0x80000 / 8];
static uint64_t g_a750_gputable_ram[0x80000 / 8];
static uint8_t g_prr_ram[0x4000];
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

static void sync_aon_window()
{
    g_gmu_win[0x2200 / 4] = (uint32_t)(g_aon_ticks & 0xffffffffu);
    g_gmu_win[0x2204 / 4] = (uint32_t)(g_aon_ticks >> 32);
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

struct IOMemoryMap {
    uint64_t va;
    uint64_t getVirtualAddress() { return va; }
    void release() { --g_live_maps; delete this; }
};

struct IOBufferMemoryDescriptor {
    void *cpu = nullptr;
    uint64_t pa = 0;
    IOByteCount len = 0;
    bool owned = false;
    void *getBytesNoCopy() { return cpu; }
    uint64_t getPhysicalSegment(unsigned, IOByteCount *span, unsigned) {
        if (span) *span = len;
        return pa;
    }
    IOByteCount getLength() { return len; }
    void release() { if (owned) { --g_live_bufs; delete this; } }
};

static IOBufferMemoryDescriptor *gpuAllocateHostMemory(size_t bytes, bool)
{
    assert(bytes == 0x4000);
    ++g_live_bufs;
    return new IOBufferMemoryDescriptor{g_prr_ram, 0x8cb800000ULL, bytes, true};
}

static bool gpuHostRangeValid(const void *cpu, uint64_t pa, uint64_t span, size_t bytes)
{
    return cpu && !(pa & 0x3fff) && span >= bytes && pa < (1ULL << 36);
}

struct IOMemoryDescriptor {
    uint64_t pa, bytes;
    uint32_t dir;
    static IOMemoryDescriptor *withPhysicalAddress(uint64_t pa, uint64_t bytes, uint32_t dir)
    {
        ++g_desc_creates;
        assert(dir == kIODirectionIn || dir == kIODirectionInOut);
        auto *d = new IOMemoryDescriptor{pa, bytes, dir};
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
        } else if (pa == 0x03d00000ULL && bytes == 0x10000ULL) {
            va = (uint64_t)(uintptr_t)g_a750_gpu;
        } else {
            assert(false && "unexpected physical map");
        }
        ++g_live_maps;
        return new IOMemoryMap{va};
    }
    void release() { --g_live_descs; delete this; }
};

#define OSSafeReleaseNULL(x) do { if (x) { (x)->release(); (x) = nullptr; } } while (0)

#include "giulia_gpu_pack.h"
#include "giulia_gpu_memory.h"
#include "giulia_gpu_gmu_boot.h"
#include "giulia_gpu_cmd_db.h"
#include "giulia_gpu_a750_legacy_hfi.h"
#include "giulia_gpu_g3_probe.h"
#include "giulia_gpu_a750_start.h"
#include "giulia_gpu_platform.h"
#include "giulia_gpu_hfi.h"
#include "giulia_platform_power.h"
#include "giulia_gpu_control.h"
#include "giulia_gpu_terminal.h"

extern "C" void giulia_gpu_log_event(void *, const struct gg_event *) {}
extern "C" int giulia_gpu_gmu_load(const struct gg_gmu_ops *, struct gg_gmu_state *,
    const void *, size_t, struct gg_fw_block *, size_t) { return 1; }
extern "C" int giulia_gpu_gmu_start(const struct gg_gmu_ops *, struct gg_gmu_state *) { return 1; }

struct GiuliaGPU {
    unsigned mode = 3, reservationCount = 0, firmwarePowerState = GGPH_PREPARED, hfiIndex = 0;
    bool hostPrepared = true, firmwareVerified = true, smmuActive = false, gmuFaulted = false;
    bool gmuWindowMapped = false, gmuActive = false, manualMemoryPinned = false, platformPoisoned = false;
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
    static int platformScmCall(void *, struct ggs_regs *r) { r->x[0] = 0; r->x[1] = 1; return 0; }
    static int platformScmDelay(void *, unsigned) { return 0; }
    static int readRegister(void *, unsigned window, uint32_t offset, uint32_t *v);
    static int gmuProbeRead(void *, unsigned, uint32_t, uint32_t *);
    static int gmuProbeDelay(void *, unsigned);
    static int a750Read32(void *, unsigned, uint32_t, uint32_t *);
    static int a750Write32(void *, unsigned, uint32_t, uint32_t);
    static int a750Read64(void *, unsigned, uint32_t, uint64_t *);
    static int a750Write64(void *, unsigned, uint32_t, uint64_t);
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
    IOBufferMemoryDescriptor hfiDesc{g_a750_hfi_ram, 0x8c770c000ULL, 0x12000, false};
    IOBufferMemoryDescriptor logDesc{g_a750_log_ram, 0x8c7720000ULL, 0x10000, false};
    IOBufferMemoryDescriptor vrbDesc{g_a750_vrb_ram, 0x8c6b3c000ULL, 0x4000, false};
    IOBufferMemoryDescriptor tblDesc{g_a750_table_ram, 0x8cb7b8000ULL, 0x80000, false};
    IOBufferMemoryDescriptor gpuTblDesc{g_a750_gputable_ram, 0x8cb738000ULL, 0x80000, false};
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
    bool gmuWindowMapped, gmuActive, gmuFaulted, smmuActive;
    unsigned gmuLoadCalls, gmuStartCalls, smmuAsid, smmuBank, smmuSlot;
    struct ggp_report powerObservation;
    struct gpp_report firmwarePower;
    unsigned firmwarePowerState;
};

static_assert(sizeof(GiuliaGPUMirror) <= 16384u, "GiuliaGPU exceeds 16384 bytes");
int main() { printf("sizeof(GiuliaGPUMirror)=%zu\n", sizeof(GiuliaGPUMirror)); return 0; }
'''


class GpuG3Hooks(unittest.TestCase):
    def test_runtime_cmddb_and_gmu_probe_adapter(self):
        assets = [struct.pack('<9I', 0x60000000, 0, 7, 4096, 0x0, 4, 0xefbeadde, 0, 0x12345678),
                  b'SQE\0' * 16, b'AQE\0' * 16, b'ZAP\0' * 16]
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
        cxx = os.environ.get('CXX', 'c++')
        flags = ['-std=c++17', '-Wall', '-Wextra', '-Werror', '-Wno-deprecated']
        if sys.platform != 'win32':
            flags += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all']
        else:
            flags += ['-static']
        with tempfile.TemporaryDirectory(prefix='giulia-gpu-g3-') as folder:
            d = Path(folder)
            src = d / 'g3_runtime.cpp'
            exe = d / ('g3_runtime.exe' if sys.platform == 'win32' else 'g3_runtime')
            src.write_text(prefix + HARNESS, encoding='utf-8')
            subprocess.run([cxx, *flags, *include_flags(ROOT),
                            '-I', str(ROOT / 'ios16/vendor/ArmSmmu4K'),
                            str(src), '-o', str(exe)], check=True)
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
            for header in ('giulia_gpu_cmd_db.h', 'giulia_gpu_a750_legacy_hfi.h', 'giulia_gpu_g3_probe.h', 'giulia_gpu_a750_start.h'):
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


if __name__ == '__main__':
    unittest.main()
