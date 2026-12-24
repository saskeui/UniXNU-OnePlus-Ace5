"""Verification tests for Wave 5C XNU Sandbox Extension Engine & Platform Terminal."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))


def _find_reference():
    env = os.environ.get('GIULIA_REFERENCE')
    if env and (Path(env) / 'xnu').is_dir():
        return Path(env)
    default = Path('/home/lzy/ace5-ios16/reference')
    if (default / 'xnu').is_dir():
        return default
    return None


class SandboxAndPlatformTerminalTests(unittest.TestCase):
    def test_sandbox_ext_source_ownership_and_boundaries(self):
        import importlib.util
        from ios16_sources import module_for, source_path
        self.assertEqual(module_for('giulia_sandbox_ext.h'), 'platform')
        self.assertTrue(source_path(ROOT, 'giulia_sandbox_ext.h').is_file())
        spec = importlib.util.spec_from_file_location('check_driver_modules',
                                                      ROOT / 'scripts/check-driver-modules.py')
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        self.assertGreater(mod.validate(ROOT), 140)

    def test_platform_terminal_read_only_and_leak_free_mappings(self):
        src = (ROOT / 'ios16/platform/GiuliaPlatformResources.cpp').read_text(encoding='utf-8')
        self.assertIn('extern "C" int giulia_platform_terminal(const char *cmd)', src)
        self.assertIn('#include "giulia_scm_pas_probe.h"', src)
        self.assertIn('#include "giulia_media_sensors_probe.h"', src)
        self.assertIn('gspp_validate_smem_span(GSPP_SMEM_PHYS, GSPP_SMEM_BYTES)', src)
        self.assertIn('gspp_probe_pas_capabilities(&ops, GSPP_PAS_MASK_ALL, &rep)', src)
        self.assertIn('gspp_inspect_smem_ro(GSPP_SMEM_PHYS, GSPP_SMEM_BYTES, &smemIo, &rep)', src)
        self.assertIn('gspp_inspect_ipcc_ro(&ipccIo, 0u, &rep)', src)
        self.assertIn('gspp_aarch64_mmio_read32', src)
        self.assertIn('gmsp_validate_phys_span(phys, bytes)', src)
        self.assertIn('gmsp_validate_mmio_access(space, offset)', src)
        self.assertIn('gmsp_probe_all_ro(&mediaIo, &rep)', src)
        self.assertIn('gmsp_aarch64_mmio_read32', src)
        self.assertIn('giulia_media_sensors_format_status(&rep, line, sizeof(line))', src)
        self.assertIn('"platform.media.status"', src)
        self.assertIn('"platform.nfc.probe"', src)
        self.assertIn('"platform.vpu.probe"', src)
        self.assertIn('"platform.vpu.status"', src)
        self.assertIn('"platform.vpu.pas"', src)
        self.assertIn('"platform.vpu.start"', src)
        self.assertIn('"platform.cam.probe"', src)
        self.assertIn('"platform.cam.status"', src)
        self.assertIn('"platform.cam.pas"', src)
        self.assertIn('kernel_thread_start(giulia_platform_vpu_worker', src)
        self.assertIn('kernel_thread_start(giulia_platform_cam_worker', src)
        self.assertIn('gmsp_cam_power_acquire(&pwrIo, &ctx->pwr)', src)
        self.assertIn('gmsp_cam_power_release(&pwrIo, &ctx->pwr)', src)
        self.assertIn('gicp_pas_boot(&camOps, &platformCamLastState', src)
        self.assertIn('gicp_pas_shutdown(&camOps, &platformCamLastState)', src)
        self.assertIn('gmsp_vpu_mvs0_acquire(&pwrIo, &ctx->pwr)', src)
        self.assertIn('givp_iris33_mvs0_lpi_quiesce(&vpuOps, &lpiStat)', src)
        self.assertIn('giulia_platform_media_probe_opted_in()', src)
        self.assertIn('gmsp_gpio_is_tz_reserved(gpio)', src)
        self.assertIn('gmsp_aarch64_mmio_write32', src)
        # Strictly read-only mappings for pas/smem/media.status, plus whitelisted RW
        # apertures for double-opt-in nfc/vpu/cam probes and VPU/CAM PAS chunked copy,
        # with symmetric OSSafeReleaseNULL cleanup.
        self.assertNotIn('kIODirectionOut', src)
        self.assertEqual(src.count('IOMemoryDescriptor::withPhysicalAddress('), 9)
        self.assertEqual(src.count('->map(kIOMapReadOnly | kIOMapInhibitCache)'), 4)
        self.assertGreaterEqual(src.count('OSSafeReleaseNULL('), 22)
        self.assertIn('givp_smmu_attach(&smmuIo, &smmuSpec, tblVa, &ctx->smmu)', src)
        self.assertIn('givp_smmu_detach(&smmuIo, &ctx->smmu)', src)
        self.assertIn('OSSafeReleaseNULL(ctx->smmu_tbl_mem)', src)
        for release_sym in ('smemMap', 'smemDesc', 'ipccMap', 'ipccDesc',
                            'hwlMap', 'hwlDesc', 'slot->map', 'slot->desc',
                            'fw->map', 'fw->desc'):
            self.assertIn(f'OSSafeReleaseNULL({release_sym})', src)

    def test_terminal_inc_handles_base_and_platform_profiles(self):
        inc = (ROOT / 'ios16/terminal/giulia_terminal.inc').read_text(encoding='utf-8')
        self.assertIn('#ifndef GIULIA_PLATFORM_INCLUDED', inc)
        self.assertIn('#define GIULIA_PLATFORM_INCLUDED 0', inc)
        self.assertIn('extern int giulia_platform_terminal(const char *cmd);', inc)
        self.assertIn('if(giulia_platform_terminal(cmd))return 1;', inc)
        self.assertIn('"platform.media.status"', inc)
        self.assertIn('"platform.nfc.probe"', inc)
        self.assertIn('"platform.vpu.probe"', inc)
        self.assertIn('"platform.vpu.status"', inc)
        self.assertIn('"platform.vpu.pas"', inc)
        self.assertIn('"platform.vpu.start"', inc)
        self.assertIn('"platform.cam.probe"', inc)
        self.assertIn('"platform.cam.status"', inc)
        self.assertIn('"platform.cam.pas"', inc)
        self.assertIn('GIULIA TERM: platform=platform.pas.probe,platform.smem.status,platform.media.status,platform.nfc.probe,platform.vpu.probe,platform.vpu.status,platform.vpu.pas,platform.vpu.start,platform.vpu.h264,platform.vpu.h264_decode,platform.cam.probe,platform.cam.status,platform.cam.pas compiled=%u', inc)

    def test_platform_media_terminal_host_execution_leak_free(self):
        compiler = os.environ.get('CXX') or shutil.which('clang++') or shutil.which('g++')
        if not compiler:
            self.skipTest('No host C++ compiler available')
        platform = (ROOT / 'ios16/platform/GiuliaPlatformResources.cpp').read_text(encoding='utf-8')
        platform = re.sub(r'^#include <[^\n]+>\n', '', platform, flags=re.M)
        platform = platform.replace('#include "../media/giulia_iris_vpu_pas.h"',
                                    '#include "giulia_iris_vpu_pas.h"')
        platform = platform.replace('#include "../camera/giulia_camera_icp_pas.h"',
                                    '#include "giulia_camera_icp_pas.h"')
        harness = r'''
#include <cassert>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#define ARM64_BOARD_CONFIG_SWEET 1
#define GIULIA_PLATFORM_TERMINAL_HOST_TEST 1
#define GSPP_HOST_TEST 1
#define GMSP_HOST_TEST 1
#define GIVP_HOST_TEST 1
#define GICP_HOST_TEST 1

using IOPhysicalAddress = uint64_t;
using IOByteCount = size_t;
using IOInterruptState = unsigned;
using IODirection = unsigned;
using IOOptionBits = unsigned;
enum {
    kIODirectionIn = 1u,
    kIODirectionInOut = 3u,
    kIOMapReadOnly = 0x100u,
    kIOMapInhibitCache = 0x200u,
};

static int gBootDebug = 0;
static int gBootMediaProbe = 0;
static int PE_parse_boot_argn(const char *name, void *argptr, int max_len)
{
    if (!name || !argptr || max_len < (int)sizeof(int)) return 0;
    if (!std::strcmp(name, "giulia_debug")) { *(int *)argptr = gBootDebug; return gBootDebug != 0; }
    if (!std::strcmp(name, "giulia_media_probe")) { *(int *)argptr = gBootMediaProbe; return gBootMediaProbe != 0; }
    return 0;
}

struct IOSimpleLock { std::mutex m; };
static IOSimpleLock *IOSimpleLockAlloc() { return new IOSimpleLock; }
static void IOSimpleLockFree(IOSimpleLock *l) { delete l; }
static IOInterruptState IOSimpleLockLockDisableInterrupt(IOSimpleLock *l) { l->m.lock(); return 0; }
static void IOSimpleLockUnlockEnableInterrupt(IOSimpleLock *l, IOInterruptState) { l->m.unlock(); }

static std::vector<std::string> gLogs;
static void IOLog(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    gLogs.emplace_back(buf);
}

static std::map<uint64_t, uint32_t> gRegs;
static std::vector<uint64_t> gMappedPhys;
static unsigned gLiveDescs = 0;
static unsigned gLiveMaps = 0;
static unsigned gFailDescAt = 0;
static unsigned gFailMapAt = 0;
static unsigned gDescCalls = 0;
static unsigned gMapCalls = 0;

struct IOMemoryDescriptor;
struct IOMemoryMap {
    IOMemoryDescriptor *desc;
    uintptr_t va;
    size_t len;
    uintptr_t getVirtualAddress() const { return va; }
    size_t getLength() const { return len; }
    void release();
};

struct IOMemoryDescriptor {
    uint64_t phys;
    std::vector<uint8_t> backing;
    unsigned maps = 0;
    IOMemoryDescriptor(uint64_t pa, size_t bytes) : phys(pa), backing(bytes, 0) {
        for (const auto &kv : gRegs) {
            if (kv.first >= pa && kv.first + 4u <= pa + bytes) {
                size_t off = (size_t)(kv.first - pa);
                std::memcpy(&backing[off], &kv.second, 4u);
            }
        }
    }
    static IOMemoryDescriptor *withPhysicalAddress(IOPhysicalAddress pa, IOByteCount bytes, unsigned dir) {
        assert(dir == kIODirectionIn || dir == kIODirectionInOut);
        assert(!(pa < 0x81200000ULL && pa + bytes > 0x80000000ULL));
        ++gDescCalls;
        if (gFailDescAt && gDescCalls == gFailDescAt) {
            return nullptr;
        }
        gMappedPhys.push_back(pa);
        ++gLiveDescs;
        return new IOMemoryDescriptor(pa, bytes);
    }
    IOMemoryMap *map(unsigned opts) {
        assert(opts == (kIOMapReadOnly | kIOMapInhibitCache) || opts == kIOMapInhibitCache);
        ++gMapCalls;
        if (gFailMapAt && gMapCalls == gFailMapAt) {
            return nullptr;
        }
        ++maps;
        ++gLiveMaps;
        return new IOMemoryMap{this, (uintptr_t)backing.data(), backing.size()};
    }
    void release() {
        assert(maps == 0);
        --gLiveDescs;
        delete this;
    }
};

void IOMemoryMap::release()
{
    --desc->maps;
    --gLiveMaps;
    delete this;
}

#define OSSafeReleaseNULL(p) do { if (p) { (p)->release(); (p) = nullptr; } } while (0)

#include "platform_under_test.inc"

static void set_reg(uint64_t pa, uint32_t v) { gRegs[pa] = v; }
static void set_gpio(uint8_t gpio, uint8_t mux, uint8_t oe, uint8_t in_lvl, uint8_t out_lvl)
{
    uint64_t base = GMSP_TLMM_GPIO_PHYS + (uint64_t)gpio * GMSP_TLMM_STRIDE;
    uint32_t cfg = ((uint32_t)(mux & 0x0fu) << GMSP_TLMM_MUX_SHIFT) |
                   (oe ? GMSP_TLMM_OE_BIT : 0u);
    uint32_t io = (uint32_t)(in_lvl & 1u) | ((uint32_t)(out_lvl & 1u) << 1);
    set_reg(base + GMSP_TLMM_CFG_OFF, cfg);
    set_reg(base + GMSP_TLMM_IO_OFF, io);
}

static bool logs_contain(const char *needle)
{
    for (const auto &s : gLogs) {
        if (s.find(needle) != std::string::npos) return true;
    }
    return false;
}

static bool mapped_any(uint64_t pa)
{
    for (uint64_t m : gMappedPhys) {
        if (m == pa) return true;
    }
    return false;
}

int main()
{
    /* 1. Cold boot state: GCC clocks off -> NEVER maps VideoCC, Iris, CamCC, CPAS, CCI, ICP, QUP1/2, NFC/I2C3. */
    gRegs.clear(); gLogs.clear(); gMappedPhys.clear();
    set_reg(GMSP_GCC_PHYS + GMSP_GCC_VIDEO_AHB_CBCR, GMSP_CBCR_CLK_OFF);
    set_reg(GMSP_GCC_PHYS + GMSP_GCC_CAM_AHB_CBCR, GMSP_CBCR_CLK_OFF);
    set_reg(GMSP_GCC_PHYS + GMSP_GCC_QUP1_M_AHB_CBCR, GMSP_CBCR_CLK_OFF);
    set_reg(GMSP_GCC_PHYS + GMSP_GCC_QUP2_M_AHB_CBCR, GMSP_CBCR_CLK_OFF);
    set_gpio(GMSP_NFC_GPIO_SDA, GMSP_NFC_I2C_MUX, 0u, 1u, 0u);
    set_gpio(GMSP_NFC_GPIO_SCL, GMSP_NFC_I2C_MUX, 0u, 1u, 0u);
    set_gpio(GMSP_NFC_GPIO_VEN, 0u, 1u, 0u, 0u);
    assert(giulia_platform_terminal("platform.media.status") == 1);
    assert(gLiveDescs == 0 && gLiveMaps == 0);
    assert(mapped_any(GMSP_GCC_PHYS));
    assert(!mapped_any(GMSP_VIDEOCC_PHYS));
    assert(!mapped_any(GMSP_IRIS_VPU_PHYS));
    assert(!mapped_any(GMSP_CAMCC_PHYS));
    assert(!mapped_any(GMSP_CAM_CPAS_PHYS));
    assert(!mapped_any(GMSP_NFC_I2C_PHYS));
    assert(!mapped_any(GMSP_CAM_I2C3_PHYS));
    assert(logs_contain("GIULIA MEDIA: iris(st=gcc-off,ahb=0,mvs0c=0,mvs0=0,fw=0)"));
    assert(logs_contain("cam(st=gcc-off,ahb=0,titan=0,ver=-,icp=0,i2c3=0)"));
    assert(logs_contain("nfc(st=clk-off,i2c=0,ven=0,irq=0,"));
    assert(logs_contain("writes=0"));

    /* 2. Active clocks & GDSCs: full Iris + Titan 880 + SN220T NFC read-only probe, zero leaks. */
    gRegs.clear(); gLogs.clear(); gMappedPhys.clear();
    set_reg(GMSP_GCC_PHYS + GMSP_GCC_VIDEO_AHB_CBCR, GMSP_CBCR_CLK_ENABLE);
    set_reg(GMSP_GCC_PHYS + GMSP_GCC_VIDEO_XO_CBCR, GMSP_CBCR_CLK_ENABLE);
    set_reg(GMSP_GCC_PHYS + GMSP_GCC_VIDEO_AXI0_CBCR, GMSP_CBCR_CLK_ENABLE);
    set_reg(GMSP_GCC_PHYS + GMSP_GCC_VIDEO_AXI1_CBCR, GMSP_CBCR_CLK_ENABLE);
    set_reg(GMSP_VIDEOCC_PHYS + GMSP_VIDEOCC_MVS0C_GDSCR, GMSP_GDSCR_PWR_ON);
    set_reg(GMSP_VIDEOCC_PHYS + GMSP_VIDEOCC_MVS0C_CBCR, GMSP_CBCR_CLK_ENABLE);
    set_reg(GMSP_VIDEOCC_PHYS + GMSP_VIDEOCC_MVS0_GDSCR, GMSP_GDSCR_PWR_ON);
    set_reg(GMSP_VIDEOCC_PHYS + GMSP_VIDEOCC_MVS0_CBCR, GMSP_CBCR_CLK_ENABLE);
    set_reg(GMSP_IRIS_VPU_PHYS + GMSP_IRIS_CPU_CS_CTRL_STATUS, GMSP_IRIS_HFI_CTRL_READY);
    set_reg(GMSP_IRIS_VPU_PHYS + GMSP_IRIS_VCODEC_IDLE_STATUS0, 0x00400000u);
    set_reg(GMSP_GCC_PHYS + GMSP_GCC_CAM_AHB_CBCR, GMSP_CBCR_CLK_ENABLE);
    set_reg(GMSP_GCC_PHYS + GMSP_GCC_CAM_XO_CBCR, GMSP_CBCR_CLK_ENABLE);
    set_reg(GMSP_CAMCC_PHYS + GMSP_CAMCC_TITAN_TOP_GDSCR, GMSP_GDSCR_PWR_ON);
    set_reg(GMSP_CAMCC_PHYS + GMSP_CAMCC_CPAS_AHB_CBCR, GMSP_CBCR_CLK_ENABLE);
    set_reg(GMSP_CAMCC_PHYS + GMSP_CAMCC_CORE_AHB_CBCR, GMSP_CBCR_CLK_ENABLE);
    set_reg(GMSP_CAMCC_PHYS + GMSP_CAMCC_ICP_AHB_CBCR, GMSP_CBCR_CLK_ENABLE);
    set_reg(GMSP_CAMCC_PHYS + GMSP_CAMCC_ICP_CLK_CBCR, GMSP_CBCR_CLK_ENABLE);
    set_reg(GMSP_CAM_CPAS_PHYS + GMSP_CAM_CPAS_CAM_VERSION, 0x00080800u);
    set_reg(GMSP_CAM_CPAS_PHYS + GMSP_CAM_CPAS_CPAS_VERSION, 0x80800000u);
    set_reg(GMSP_CAM_ICP_PHYS + GMSP_CAM_ICP_SYS_STATUS, GMSP_CAM_ICP_STANDBYWFI_BIT);
    set_reg(GMSP_GCC_PHYS + GMSP_GCC_QUP1_M_AHB_CBCR, GMSP_CBCR_CLK_ENABLE);
    set_reg(GMSP_GCC_PHYS + GMSP_GCC_QUP1_S_AHB_CBCR, GMSP_CBCR_CLK_ENABLE);
    set_reg(GMSP_GCC_PHYS + GMSP_GCC_QUP1_S0_CBCR, GMSP_CBCR_CLK_ENABLE);
    set_reg(GMSP_NFC_I2C_PHYS + GMSP_GENI_FW_REV_RO, (GMSP_GENI_PROTO_I2C << 8) | 0x03u);
    set_reg(GMSP_NFC_I2C_PHYS + GMSP_GENI_IOS, GMSP_GENI_IOS_IDLE_HIGH);
    set_reg(GMSP_GCC_PHYS + GMSP_GCC_QUP2_M_AHB_CBCR, GMSP_CBCR_CLK_ENABLE);
    set_reg(GMSP_GCC_PHYS + GMSP_GCC_QUP2_S_AHB_CBCR, GMSP_CBCR_CLK_ENABLE);
    set_reg(GMSP_GCC_PHYS + GMSP_GCC_QUP2_S1_CBCR, GMSP_CBCR_CLK_ENABLE);
    set_reg(GMSP_CAM_I2C3_PHYS + GMSP_GENI_FW_REV_RO, (GMSP_GENI_PROTO_I2C << 8) | 0x02u);
    set_reg(GMSP_CAM_I2C3_PHYS + GMSP_GENI_IOS, GMSP_GENI_IOS_IDLE_HIGH);
    set_gpio(GMSP_NFC_GPIO_SDA, GMSP_NFC_I2C_MUX, 0u, 1u, 0u);
    set_gpio(GMSP_NFC_GPIO_SCL, GMSP_NFC_I2C_MUX, 0u, 1u, 0u);
    set_gpio(GMSP_NFC_GPIO_VEN, 0u, 1u, 1u, 1u);
    set_gpio(GMSP_NFC_GPIO_VBAT, 0u, 0u, 1u, 0u);
    assert(giulia_platform_terminal("platform.media.status") == 1);
    assert(gLiveDescs == 0 && gLiveMaps == 0);
    assert(logs_contain("GIULIA MEDIA: iris(st=probed,ahb=1,mvs0c=1,mvs0=1,fw=1)"));
    assert(logs_contain("cam(st=probed,ahb=1,titan=1,ver=8.8.0,icp=1,i2c3=1)"));
    assert(logs_contain("nfc(st=probed,i2c=1,ven=1,irq=0,gate=0x0)"));

    /* 3. Fault injection on descriptor & map allocation -> ZERO leaks. */
    for (unsigned step = 1u; step <= 6u; step++) {
        gDescCalls = 0; gMapCalls = 0; gFailDescAt = step; gFailMapAt = 0;
        assert(giulia_platform_terminal("platform.media.status") == 1);
        assert(gLiveDescs == 0 && gLiveMaps == 0);
        gDescCalls = 0; gMapCalls = 0; gFailDescAt = 0; gFailMapAt = step;
        assert(giulia_platform_terminal("platform.media.status") == 1);
        assert(gLiveDescs == 0 && gLiveMaps == 0);
    }
    gFailDescAt = 0; gFailMapAt = 0;

    /* 4. platform.pas.probe & platform.smem.status also run leak-free. */
    gLogs.clear();
    assert(giulia_platform_terminal("platform.pas.probe") == 1);
    assert(gLiveDescs == 0 && gLiveMaps == 0);
    assert(logs_contain("GIULIA PLATFORM: pas.probe"));
    gLogs.clear();
    assert(giulia_platform_terminal("platform.smem.status") == 1);
    assert(gLiveDescs == 0 && gLiveMaps == 0);
    assert(logs_contain("GIULIA PLATFORM: smem.status"));

    /* 5. Double-opt-in guard for platform.nfc.probe, platform.vpu.probe, platform.vpu.start & platform.cam.probe:
     *    ZERO mappings or writes unless BOTH giulia_debug=1 AND giulia_media_probe=1! */
    gBootDebug = 0; gBootMediaProbe = 0;
    gLogs.clear(); gMappedPhys.clear();
    assert(giulia_platform_terminal("platform.nfc.probe") == 1);
    assert(giulia_platform_terminal("platform.vpu.probe") == 1);
    assert(giulia_platform_terminal("platform.vpu.pas") == 1);
    assert(giulia_platform_terminal("platform.vpu.start") == 1);
    assert(giulia_platform_terminal("platform.cam.probe") == 1);
    assert(giulia_platform_terminal("platform.cam.pas") == 1);
    assert(gMappedPhys.empty() && gLiveDescs == 0 && gLiveMaps == 0);
    assert(logs_contain("GIULIA NFC: probe disabled; requires giulia_debug=1 giulia_media_probe=1 writes=0"));
    assert(logs_contain("GIULIA VPU: probe disabled; requires giulia_debug=1 giulia_media_probe=1 writes=0"));
    assert(logs_contain("GIULIA VPU: pas disabled; requires giulia_debug=1 giulia_media_probe=1 writes=0"));
    assert(logs_contain("GIULIA VPU: start disabled; requires giulia_debug=1 giulia_media_probe=1 writes=0"));
    assert(logs_contain("GIULIA CAM: probe disabled; requires giulia_debug=1 giulia_media_probe=1 writes=0"));
    assert(logs_contain("GIULIA CAM: pas disabled; requires giulia_debug=1 giulia_media_probe=1 writes=0"));

    /* platform.vpu.status & platform.cam.status are read-only and work without opt-in. */
    gLogs.clear(); gMappedPhys.clear();
    assert(giulia_platform_terminal("platform.vpu.status") == 1);
    assert(giulia_platform_terminal("platform.cam.status") == 1);
    assert(gMappedPhys.empty() && gLiveDescs == 0 && gLiveMaps == 0);
    assert(logs_contain("GIULIA IRIS VPU:"));
    assert(logs_contain("GIULIA VPU: status "));
    assert(logs_contain("GIULIA CAM ICP:"));
    assert(logs_contain("GIULIA CAM: status "));
    assert(logs_contain("GIULIA CAM: board sensors=4 tz_gpio_ok=1"));

    gBootDebug = 1; gBootMediaProbe = 0;
    gLogs.clear(); gMappedPhys.clear();
    assert(giulia_platform_terminal("platform.nfc.probe") == 1);
    assert(giulia_platform_terminal("platform.vpu.probe") == 1);
    assert(giulia_platform_terminal("platform.vpu.pas") == 1);
    assert(giulia_platform_terminal("platform.vpu.start") == 1);
    assert(giulia_platform_terminal("platform.cam.probe") == 1);
    assert(giulia_platform_terminal("platform.cam.pas") == 1);
    assert(gMappedPhys.empty() && gLiveDescs == 0 && gLiveMaps == 0);

    /* 6. Double-opted-in host execution + strict write whitelist + zero leaks. */
    gBootDebug = 1; gBootMediaProbe = 1;
    assert(giulia_media_rw_write_allowed(GMSP_SPACE_IRIS_VPU, GMSP_IRIS_WRAP_HW_VERSION) == 0);
    assert(giulia_media_rw_write_allowed(GMSP_SPACE_CAM_CPAS, GMSP_CAM_CPAS_CAM_VERSION) == 0);
    assert(giulia_media_rw_write_allowed(GMSP_SPACE_CAM_ICP, GMSP_CAM_ICP_DBG_STATUS) == 0);
    assert(giulia_media_rw_write_allowed(GMSP_SPACE_CAM_CCI0, GMSP_CAM_CCI_HW_VERSION) == 0);
    assert(giulia_media_rw_write_allowed(GMSP_SPACE_TLMM, 36u * GMSP_TLMM_STRIDE) == 0);
    assert(giulia_media_rw_write_allowed(GMSP_SPACE_TLMM, 74u * GMSP_TLMM_STRIDE) == 0);
    assert(giulia_media_rw_write_allowed(GMSP_SPACE_TLMM, GMSP_NFC_GPIO_IRQ * GMSP_TLMM_STRIDE) == 0);
    assert(giulia_media_rw_write_allowed(GMSP_SPACE_TLMM, GMSP_NFC_GPIO_VBAT * GMSP_TLMM_STRIDE) == 0);
    assert(giulia_media_rw_write_allowed(GMSP_SPACE_TLMM, GMSP_NFC_GPIO_VEN * GMSP_TLMM_STRIDE) == 1);
    assert(giulia_media_rw_write_allowed(GMSP_SPACE_TLMM, GMSP_NFC_GPIO_SDA * GMSP_TLMM_STRIDE) == 1);
    assert(giulia_media_rw_write_allowed(GMSP_SPACE_GCC, GMSP_GCC_APCS_VOTE1) == 1);
    assert(giulia_media_rw_write_allowed(GMSP_SPACE_GCC, GMSP_GCC_VIDEO_AHB_CBCR) == 1);
    assert(giulia_media_rw_write_allowed(GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_GDSCR) == 1);
    assert(giulia_media_rw_write_allowed(GMSP_SPACE_VIDEOCC, GMSP_VIDEOCC_MVS0_CBCR) == 1);
    assert(giulia_media_rw_write_allowed(GMSP_SPACE_GCC, GMSP_GCC_CAM_AHB_CBCR) == 1);
    assert(giulia_media_rw_write_allowed(GMSP_SPACE_CAMCC, GMSP_CAMCC_TITAN_TOP_GDSCR) == 1);
    assert(giulia_media_rw_write_allowed(GMSP_SPACE_GCC, 0x0u) == 0);

    gLogs.clear(); gMappedPhys.clear();
    assert(giulia_platform_terminal("platform.nfc.probe") == 1);
    assert(gLiveDescs == 0 && gLiveMaps == 0);
    assert(logs_contain("GIULIA NFC: probe "));
    gLogs.clear(); gMappedPhys.clear();
    assert(giulia_platform_terminal("platform.vpu.probe") == 1);
    assert(gLiveDescs == 0 && gLiveMaps == 0);
    assert(logs_contain("GIULIA VPU: probe "));
    gLogs.clear(); gMappedPhys.clear();
    assert(giulia_platform_terminal("platform.cam.probe") == 1);
    assert(gLiveDescs == 0 && gLiveMaps == 0);
    assert(logs_contain("GIULIA CAM: probe "));

    /* Fault injection on opt-in NFC, VPU & CAM probes -> ZERO leaks. */
    for (unsigned step = 1u; step <= 4u; step++) {
        gDescCalls = 0; gMapCalls = 0; gFailDescAt = step; gFailMapAt = 0;
        assert(giulia_platform_terminal("platform.nfc.probe") == 1);
        assert(gLiveDescs == 0 && gLiveMaps == 0);
        assert(giulia_platform_terminal("platform.vpu.probe") == 1);
        assert(gLiveDescs == 0 && gLiveMaps == 0);
        assert(giulia_platform_terminal("platform.cam.probe") == 1);
        assert(gLiveDescs == 0 && gLiveMaps == 0);
    }
    gFailDescAt = 0; gFailMapAt = 0;

    /* 7. Invalid platform.* rejection and non-platform passthrough. */
    gLogs.clear();
    assert(giulia_platform_terminal("platform.bogus") == 1);
    assert(logs_contain("rejected=invalid-command"));
    assert(logs_contain("platform.nfc.probe"));
    assert(logs_contain("platform.vpu.probe"));
    assert(logs_contain("platform.vpu.status"));
    assert(logs_contain("platform.vpu.pas"));
    assert(logs_contain("platform.vpu.start"));
    assert(logs_contain("platform.cam.probe"));
    assert(logs_contain("platform.cam.status"));
    assert(logs_contain("platform.cam.pas"));
    assert(giulia_platform_terminal("audio.status") == 0);

    std::puts("PASS: platform.media.status host execution (ASan/UBSan/LSan leak-free)");
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as td:
            folder = Path(td)
            (folder / 'platform_under_test.inc').write_text(platform, encoding='utf-8')
            src_path = folder / 'test_media_terminal.cpp'
            src_path.write_text(harness, encoding='utf-8')
            binary = folder / ('media_term_test.exe' if os.name == 'nt' else 'media_term_test')
            cmd = [compiler, '-std=c++14', '-Wall', '-Wextra', '-Werror']
            if Path(compiler).stem.startswith('clang'):
                cmd.append('-Wshorten-64-to-32')
            if os.name != 'nt':
                cmd += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all']
            elif not Path(compiler).stem.startswith('clang'):
                cmd.append('-static')
            cmd += ['-I', str(folder), '-I', str(ROOT / 'ios16/platform'),
                    '-I', str(ROOT / 'ios16/media'), '-I', str(ROOT / 'ios16/camera'),
                    '-I', str(ROOT / 'ios16/common'),
                    str(src_path), '-o', str(binary)]
            subprocess.run(cmd, check=True)
            res = subprocess.run([str(binary)], check=True, capture_output=True, text=True)
            self.assertIn('PASS: platform.media.status host execution', res.stdout)

    def test_sandbox_ext_host_c_suite_builds_and_passes(self):
        compiler = shutil.which('clang') or shutil.which('gcc')
        if not compiler:
            self.skipTest('No host C compiler available')
        with tempfile.TemporaryDirectory() as td:
            binary = Path(td) / ('sandbox_ext_test.exe' if os.name == 'nt' else 'sandbox_ext_test')
            cmd = [compiler, '-std=c11', '-Wall', '-Wextra', '-Werror']
            if Path(compiler).stem.startswith('clang'):
                cmd.append('-Wshorten-64-to-32')
            cmd += ['-I', str(ROOT / 'ios16/platform'),
                    str(ROOT / 'tests/ios16_sandbox_ext.c'), '-o', str(binary)]
            subprocess.run(cmd, check=True)
            res = subprocess.run([str(binary)], check=True, capture_output=True, text=True)
            self.assertIn('PASS: ios16_sandbox_ext', res.stdout)

    def test_prepare_profiles_base_gui_modem_and_full(self):
        ref = _find_reference()
        if ref is None:
            self.skipTest('Reference XNU checkout not available locally')

        cases = [
            ('base', [], False, False),
            ('gui_only', ['--gui'], True, False),
            ('gui_modem', ['--gui', '--modem'], True, True),
            ('gui_full', ['--gui', '--touch', '--wifi', '--gpu', '--audio',
                          '--dualboot-ios-root', 'guid'], True, True),
        ]
        for label, flags, expect_sandbox, expect_platform in cases:
            with self.subTest(profile=label), tempfile.TemporaryDirectory(prefix=f'wave5c-{label}-') as td:
                base = Path(td)
                work = base / 'work'
                out = base / 'out'
                subprocess.run(
                    [sys.executable, str(ROOT / 'scripts/prepare-ios16.py'),
                     '--reference', str(ref), '--work', str(work), '--out', str(out), *flags],
                    check=True, capture_output=True, text=True
                )
                # Verify terminal patch chain via tests/ios16_terminal_profile.py
                subprocess.run(
                    [sys.executable, str(ROOT / 'tests/ios16_terminal_profile.py'), str(out)],
                    check=True, capture_output=True, text=True
                )
                # Inspect applied vermeer_usb_debug.c for GIULIA_PLATFORM_INCLUDED
                usb_tree = base / 'usb_tree'
                subprocess.run(['git', 'init', '-q', str(usb_tree)], check=True)
                for p in sorted(out.glob('*.patch')):
                    subprocess.run(['git', '-C', str(usb_tree), 'apply', '--whitespace=nowarn',
                                    '--include=bsd/dev/vermeer_usb_debug.c', str(p)],
                                   check=True, capture_output=True)
                usb_src = (usb_tree / 'bsd/dev/vermeer_usb_debug.c').read_text(errors='surrogateescape')
                if expect_platform:
                    self.assertIn('#define GIULIA_PLATFORM_INCLUDED 1', usb_src)
                    self.assertTrue((out / '0088-giulia-platform-runtime.patch').is_file())
                    plat_patch = (out / '0088-giulia-platform-runtime.patch').read_text(errors='surrogateescape')
                    self.assertIn('giulia_platform_terminal', plat_patch)
                    self.assertIn('giulia_scm_pas_probe.h', plat_patch)
                    self.assertIn('giulia_media_sensors_probe.h', plat_patch)
                    self.assertIn('platform.media.status', plat_patch)
                else:
                    self.assertIn('#define GIULIA_PLATFORM_INCLUDED 0', usb_src)
                    self.assertNotIn('#define GIULIA_PLATFORM_INCLUDED 1', usb_src)
                    self.assertFalse((out / '0088-giulia-platform-runtime.patch').is_file())
                self.assertIn('platform.pas.probe platform.smem.status', usb_src)

                # Inspect 0094-giulia-sandbox-ext.patch application
                sb_patch = out / '0094-giulia-sandbox-ext.patch'
                self.assertEqual(sb_patch.is_file(), expect_sandbox)
                if expect_sandbox:
                    sb_tree = base / 'sb_tree'
                    subprocess.run(['git', 'init', '-q', str(sb_tree)], check=True)
                    for p in sorted(out.glob('*.patch')):
                        subprocess.run(['git', '-C', str(sb_tree), 'apply', '--whitespace=nowarn',
                                        '--include=bsd/kern/sweet_amfi.c',
                                        '--include=bsd/kern/giulia_sandbox_ext.h', str(p)],
                                       check=True, capture_output=True)
                    amfi_src = (sb_tree / 'bsd/kern/sweet_amfi.c').read_text(errors='surrogateescape')
                    self.assertTrue((sb_tree / 'bsd/kern/giulia_sandbox_ext.h').is_file())
                    self.assertIn('#include "giulia_sandbox_ext.h"', amfi_src)
                    self.assertIn('GSB_OP_EXTENSION_ISSUE', amfi_src)
                    self.assertIn('GSB_OP_EXTENSION_CONSUME', amfi_src)
                    self.assertIn('GSB_OP_EXTENSION_RELEASE', amfi_src)
                    self.assertIn('.mpo_proc_notify_exit = sweet_sandbox_proc_notify_exit', amfi_src)
                    self.assertIn('read_random(sb_seed, sizeof(sb_seed))', amfi_src)
                    # Verify every user pointer copy uses copyin/copyinstr/copyout
                    self.assertIn('copyin(arg, &uargs, sizeof(uargs))', amfi_src)
                    self.assertIn('copyinstr(', amfi_src)
                    self.assertIn('copyout(', amfi_src)
                    # Verify pure LF line endings
                    self.assertNotIn(b'\r\n', sb_patch.read_bytes())


if __name__ == '__main__':
    unittest.main()
