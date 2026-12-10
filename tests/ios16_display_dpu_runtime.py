"""Compile the real giulia_display_power.inc + giulia_display_dpu.inc against IOKit stubs."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
power_src = (root / 'ios16/display/giulia_display_power.inc').read_text(encoding='utf-8')
dpu_src = (root / 'ios16/display/giulia_display_dpu.inc').read_text(encoding='utf-8')
power_src = power_src.replace('__asm__ volatile("dsb sy" ::: "memory");', '')
dpu_src = dpu_src.replace('__asm__ volatile("dsb sy" ::: "memory");', '')

stubs = r'''
#include <cassert>
#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include "giulia_display.h"
#include "giulia_display_compositor.h"
#include "giulia_display_power.h"
#include "giulia_display_dpu.h"

using vm_offset_t = uintptr_t;
using vm_size_t = size_t;
using IOPhysicalAddress = uint64_t;
using IOByteCount = size_t;
using IOReturn = int;
using thread_t = void *;
using wait_result_t = int;
using kern_return_t = int;
enum { kIODirectionInOut = 3, kIOMapWriteCombineCache = 0x400 };
#define APPLE_KEXT_OVERRIDE override
#ifndef __unused
#define __unused __attribute__((unused))
#endif
#define KERN_SUCCESS 0
#define THREAD_UNINT 0
#define NSEC_PER_MSEC 1000000ULL
enum { kIOReturnSuccess = 0, kIOReturnNotReady = 1, kIOReturnBusy = 2, kIOReturnIOError = 3, kIOReturnBadArgument = 4, kIOReturnUnsupported = 5 };

struct OSObject {
    int refcount = 1;
    virtual ~OSObject() = default;
    virtual void retain() { refcount++; }
    virtual void release() { if (--refcount == 0) delete this; }
};
#define OSSafeReleaseNULL(x) do { if (x) { (x)->release(); (x) = nullptr; } } while (0)
#define OSDynamicCast(T, obj) dynamic_cast<T *>(obj)
#define OSDeclareDefaultStructors(cls)
#define OSDefineMetaClassAndStructors(cls, sup)
#define OSTypeAlloc(T) (new T())

struct OSBoolean : OSObject { bool val; OSBoolean(bool v) : val(v) {} };
static OSBoolean gTrue(true), gFalse(false);
#define kOSBooleanTrue (&gTrue)
#define kOSBooleanFalse (&gFalse)

struct OSNumber : OSObject {
    uint64_t v; unsigned bits;
    OSNumber(uint64_t val, unsigned b) : v(val), bits(b) {}
    static OSNumber *withNumber(uint64_t val, unsigned b) { return new OSNumber(val, b); }
    uint64_t unsigned64BitValue() const { return v; }
};

struct OSData : OSObject {
    unsigned len; uint8_t buf[64];
    OSData(const void *p, unsigned n) : len(n) { assert(n <= sizeof(buf)); memcpy(buf, p, n); }
    static OSData *withBytes(const void *p, unsigned n) { return new OSData(p, n); }
};

struct OSDictionary : OSObject {
    std::map<std::string, OSObject *> m;
    static OSDictionary *withCapacity(unsigned) { return new OSDictionary(); }
    ~OSDictionary() override { for (auto &kv : m) kv.second->release(); }
    void setObject(const char *k, OSObject *o) {
        auto it = m.find(k);
        if (it != m.end()) it->second->release();
        o->retain();
        m[k] = o;
    }
    OSObject *getObject(const char *k) {
        auto it = m.find(k);
        return it == m.end() ? nullptr : it->second;
    }
};

struct IOService : OSObject {
    std::map<std::string, OSObject *> props;
    std::string svc_name;
    bool registered = false, attached = false;
    ~IOService() override { for (auto &kv : props) kv.second->release(); }
    bool init() { return true; }
    bool attach(IOService *) { attached = true; return true; }
    void detach(IOService *) { attached = false; }
    bool start(IOService *) { return true; }
    void setName(const char *n) { svc_name = n; }
    void registerService() { registered = true; }
    void setProperty(const char *k, OSObject *o) {
        auto it = props.find(k);
        if (it != props.end()) it->second->release();
        o->retain();
        props[k] = o;
    }
    void setProperty(const char *k, uint64_t v, unsigned bits) {
        OSNumber *n = OSNumber::withNumber(v, bits);
        setProperty(k, n);
        n->release();
    }
    void setProperty(const char *k, bool b) { setProperty(k, b ? kOSBooleanTrue : kOSBooleanFalse); }
    virtual IOReturn setProperties(OSObject *) { return kIOReturnUnsupported; }
};

struct IOMobileFramebuffer : IOService {};

struct IOLock { bool held = false; };
static IOLock lock_pool[32];
static unsigned lock_pool_idx = 0;
static IOLock *IOLockAlloc() { assert(lock_pool_idx < 32); lock_pool[lock_pool_idx] = {}; return &lock_pool[lock_pool_idx++]; }
static void IOLockLock(IOLock *l) { assert(l && !l->held); l->held = true; }
static void IOLockUnlock(IOLock *l) { assert(l && l->held); l->held = false; }
static void IOLockSleep(IOLock *, void *, int) {}
static void IOLockWakeup(IOLock *, void *, bool) {}

static int mock_boot_debug = 0, mock_boot_bl = 1, mock_boot_hz = 0, mock_boot_zc = 0;
static int PE_parse_boot_argn(const char *name, void *arg, int) {
    if (!strcmp(name, "giulia_debug")) { *(int *)arg = mock_boot_debug; return 1; }
    if (!strcmp(name, "giulia_backlight")) { *(int *)arg = mock_boot_bl; return 1; }
    if (!strcmp(name, "giulia_display_hz")) { *(int *)arg = mock_boot_hz; return 1; }
    if (!strcmp(name, "giulia_dpu_zerocopy")) { *(int *)arg = mock_boot_zc; return 1; }
    return 0;
}

static kern_return_t kernel_thread_start(void (*)(void *, wait_result_t), void *, thread_t *) {
    return 1; /* synchronous fallback in single-threaded unit test */
}
static void thread_deallocate(thread_t) {}
static uint64_t mock_time_ns = 1000000000ULL;
static uint64_t mach_absolute_time() { return mock_time_ns; }
static void nanoseconds_to_absolutetime(uint64_t ns, uint64_t *abs) { *abs = ns; }
static void absolutetime_to_nanoseconds(uint64_t abs, uint64_t *ns) { *ns = abs; }
static uint32_t mock_gcc[GDPU_GCC_SIZE / 4u];
static uint32_t mock_dispcc[GDPU_DISPCC_SIZE / 4u];
static uint32_t mock_mdss[GDPU_MDSS_SIZE / 4u];
static std::vector<uint32_t> mock_slot_mem[GDPU_ZC_SLOT_COUNT];
static unsigned mock_wcomb_calls = 0, mock_wcomb_fail_slot = 99u;
static unsigned mock_delay_calls = 0, mock_stall_latch = 0;

static void init_mock_dpu_hw() {
    memset(mock_gcc, 0, sizeof(mock_gcc));
    memset(mock_dispcc, 0, sizeof(mock_dispcc));
    memset(mock_mdss, 0, sizeof(mock_mdss));
    mock_gcc[GDPU_GCC_DISP_AHB_OFF / 4u] = 0x1u;
    mock_gcc[GDPU_GCC_DISP_HF_AXI_OFF / 4u] = 0x1u;
    mock_gcc[GDPU_GCC_DISP_XO_OFF / 4u] = 0x1u;
    mock_dispcc[GDPU_DISPCC_MDSS_GDSCR / 4u] = 0x80000000u;
    mock_dispcc[GDPU_DISPCC_MDSS_MDP_CBCR / 4u] = 0x1u;
    mock_dispcc[GDPU_DISPCC_MDSS_VSYNC_CBCR / 4u] = 0x1u;
    mock_dispcc[GDPU_DISPCC_MDSS_AHB_CBCR / 4u] = 0x1u;
    mock_mdss[0] = 0x10000000u;
    mock_mdss[GDPU_MDP_OFF / 4u] = 0x10000000u;
    mock_mdss[(GDPU_CTL_BASE(0u) + GDPU_CTL_INTF_ACTIVE) / 4u] = 0x2u;
    mock_mdss[(GDPU_CTL_BASE(0u) + GDPU_CTL_FETCH_PIPE_ACTIVE) / 4u] = 0x3u;
    for (unsigned p = 0u; p < 2u; p++) {
        uint32_t b = gdpu_sspp_base(p);
        mock_mdss[(b + GDPU_SSPP_SRC_SIZE) / 4u] = (2780u << 16) | 632u;
        mock_mdss[(b + GDPU_SSPP_SRC_XY) / 4u] = p * 632u;
        mock_mdss[(b + GDPU_SSPP_OUT_SIZE) / 4u] = (2780u << 16) | 632u;
        mock_mdss[(b + GDPU_SSPP_OUT_XY) / 4u] = p * 632u;
        mock_mdss[(b + GDPU_SSPP_SRC0_ADDR) / 4u] = GDPU_SPLASH_PHYS;
        mock_mdss[(b + GDPU_SSPP_YSTRIDE0) / 4u] = GDPU_ZC_STRIDE;
        mock_mdss[(b + GDPU_SSPP_SRC_FORMAT) / 4u] = 0x000236ffu;
    }
    mock_mdss[(GDPU_INTF1_BASE + GDPU_INTF_TEAR_AR_CONFIG) / 4u] = 0x80000001u;
    mock_stall_latch = 0u;
    mock_delay_calls = 0u;
    for (unsigned s = 0u; s < GDPU_ZC_SLOT_COUNT; s++) {
        mock_slot_mem[s].assign(GDPU_ZC_FRAME_BYTES / 4u, 0x10000000u + s);
    }
}

static void IODelay(unsigned) {
    mock_delay_calls++;
    /* Simulate DPU hardware clearing CTL0 FLUSH on next TE edge unless stall injected. */
    if (!mock_stall_latch) {
        mock_mdss[(GDPU_CTL_BASE(0u) + GDPU_CTL_FLUSH) / 4u] = 0u;
    }
}
static void IOSleep(unsigned ms) { mock_time_ns += (uint64_t)ms * 1000000ULL; }
#define IOLog std::printf

static unsigned dsi_dbv_calls = 0, dsi_hz_calls = 0, dpu_status_calls = 0;
static uint32_t last_dbv = 0;
static unsigned last_hz = 0;
static int mock_dbv_err = GDP_OK, mock_hz_err = GDP_OK;

static int mock_gdpu_read_telemetry(const struct gdpu_io *, struct gdpu_telemetry *t) {
    dpu_status_calls++;
    gdpu_zero(t, (unsigned)sizeof(*t));
    t->clocks.gcc_probed = 1u; t->clocks.gcc_ahb_ok = 1u;
    t->clocks.dispcc_probed = 1u; t->clocks.gdsc_on = 1u;
    t->clocks.ahb_ok = 1u; t->clocks.mdp_ok = 1u; t->clocks.mdss_safe = 1u;
    t->mdss_probed = 1u; t->measured_hz_x10 = 600u; t->intf1_frame_delta = 6u;
    t->primary_scanout_pa = GDPU_SPLASH_PHYS;
    return 1;
}
static int mock_gdpu_set_dbv(const struct gdp_io *, struct gdp_state *, uint32_t dbv, unsigned, unsigned *vb) {
    dsi_dbv_calls++;
    last_dbv = dbv > GDPU_AA577_DBV_MAX ? GDPU_AA577_DBV_MAX : dbv;
    if (vb) *vb = 1u;
    return mock_dbv_err;
}
static int mock_gdpu_set_hz(const struct gdp_io *, struct gdp_state *, const struct gdpu_io *, unsigned hz, struct gdpu_hz_result *res) {
    dsi_hz_calls++;
    last_hz = hz;
    gdpu_zero(res, (unsigned)sizeof(*res));
    res->requested_hz = hz; res->mdss_safe = 1u; res->ar_paused = 1u;
    res->before_hz_x10 = 600u; res->after_hz_x10 = hz * 10u; res->error = mock_hz_err;
    return mock_hz_err;
}
static int mock_gdp_power_mode(const struct gdp_io *, struct gdp_state *s, unsigned on, unsigned) {
    s->known = 1u; s->on = on; return GDP_OK;
}
extern "C" vm_offset_t ml_io_map(vm_offset_t phys, vm_size_t) {
    if (phys == (vm_offset_t)GDPU_GCC_PHYS) return (vm_offset_t)mock_gcc;
    if (phys == (vm_offset_t)GDPU_DISPCC_PHYS) return (vm_offset_t)mock_dispcc;
    if (phys == (vm_offset_t)GDPU_MDSS_PHYS) return (vm_offset_t)mock_mdss;
    return phys;
}
struct IOMemoryMap : OSObject {
    uintptr_t va;
    explicit IOMemoryMap(uintptr_t v) : va(v) {}
    uintptr_t getVirtualAddress() const { return va; }
};
struct IOMemoryDescriptor : OSObject {
    uint64_t pa;
    size_t len;
    IOMemoryDescriptor(uint64_t p, size_t n) : pa(p), len(n) {}
    static IOMemoryDescriptor *withPhysicalAddress(IOPhysicalAddress phys, IOByteCount bytes, unsigned dir) {
        assert(dir == kIODirectionInOut);
        assert(bytes == GDPU_SPLASH_SLOT_BYTES);
        assert(phys >= GDPU_ZC_POOL_BASE && phys + bytes <= GDPU_ZC_POOL_END);
        return new IOMemoryDescriptor(phys, bytes);
    }
    IOMemoryMap *map(unsigned options) {
        assert(options == kIOMapWriteCombineCache);
        mock_wcomb_calls++;
        unsigned slot = (unsigned)((pa - GDPU_ZC_POOL_BASE) / GDPU_SPLASH_SLOT_BYTES);
        assert(slot >= 1u && slot < GDPU_ZC_SLOT_COUNT);
        if (slot == mock_wcomb_fail_slot) return nullptr;
        return new IOMemoryMap((uintptr_t)mock_slot_mem[slot].data());
    }
};

#define gdp_power_mode mock_gdp_power_mode
#define gdpu_read_telemetry mock_gdpu_read_telemetry
#define gdpu_aa577_set_dbv mock_gdpu_set_dbv
#define gdpu_aa577_set_hz mock_gdpu_set_hz

class AppleARMBacklight;
class AppleCLCD : public IOMobileFramebuffer {
public:
    IOLock *fDisplayPowerLock = IOLockAlloc();
    IOLock *fCaptureLock = IOLockAlloc();
    IOLock *fLock = IOLockAlloc();
    uintptr_t fPixels = 0;
    vm_offset_t fDisplayRegisters = 0;
    vm_offset_t fDpuGcc = 0, fDpuDispcc = 0, fDpuMdss = 0;
    struct gdp_state fDisplayPower = {};
    struct gdpu_zc_state fDpuZc = {};
    struct gcomp_state *fComp = nullptr;
    IOMemoryDescriptor *fDpuSlotMem[GDPU_ZC_SLOT_COUNT] = {};
    IOMemoryMap *fDpuSlotMap[GDPU_ZC_SLOT_COUNT] = {};
    uintptr_t fDpuSlotVa[GDPU_ZC_SLOT_COUNT] = {};
    ~AppleCLCD() override {
        for (unsigned s = 0u; s < GDPU_ZC_SLOT_COUNT; s++) {
            OSSafeReleaseNULL(fDpuSlotMap[s]);
            OSSafeReleaseNULL(fDpuSlotMem[s]);
        }
    }
    bool fDpuSlotCached[GDPU_ZC_SLOT_COUNT] = {};
    unsigned fDisplaySleepMode = 0;
    bool fDisplayPowerOff = false, fDarkStandby = false, fDirty = false, fDisplayHzAllowed = false;
    uint32_t fVsyncHz = 60u, fVsyncUS = 16667u;
    uint64_t fVsyncTicks = 16666666ULL, fVsyncNext = 0ULL;
    IOLock *fBacklightLock = nullptr;
    AppleARMBacklight *fBacklightService = nullptr;
    bool fBacklightWorkerStarted = false, fBacklightPending = false, fBacklightBlankPending = false;
    bool fBacklightServiceActive = false, fBacklightServiceOff = false;
    uint32_t fBacklightDbv = 0, fBacklightPendingDbv = 0, fBacklightAppliedDbv = 0, fBacklightRequests = 0;
    uint64_t fBacklightLastApply = 0;
    unsigned caps_published = 0, fast_wakes = 0;
    void publishCapabilities() { caps_published++; }
    void wakeVsyncFast() { fast_wakes++; }
    IOReturn setDisplayPower(uint64_t requested);
    IOReturn setProperties(OSObject *properties) APPLE_KEXT_OVERRIDE;
    IOReturn handleBrightnessProperties(OSDictionary *dict, bool fromService);
    static void backlightWorkerMain(void *self, wait_result_t result);
    void backlightWorkerLoop();
    void scheduleBacklightWakeRestore();
    void startBacklight();
    void startZeroCopy();
    uintptr_t beginFrameTarget(unsigned *slotOut, bool *zeroCopyOut);
    void flushFrame(unsigned slot, bool zeroCopy, bool drew);
    void updateVsyncHz(unsigned hz);
    int applyBrightnessDbv(uint32_t dbv, unsigned *vblankOut);
    int dpuStatus();
    int dpuFlipTest();
    int setBrightnessPct(unsigned percent);
    int setPanelHz(unsigned hz);
};
'''

checks = r'''
int main() {
    init_mock_dpu_hw();
    AppleCLCD *fb = new AppleCLCD();
    fb->fPixels = (uintptr_t)mock_slot_mem[0].data();
    fb->startBacklight();
    assert(mock_wcomb_calls == 0); /* default opt-in=0 maps ZERO extra slots */
    assert(fb->fDpuZc.opt_in == 0u && fb->fDpuZc.ready == 0u);
    assert(fb->props["GiuliaDpuZeroCopyOptIn"] == kOSBooleanFalse);
    assert(fb->props["GiuliaDpuZeroCopyReady"] == kOSBooleanFalse);
    assert(giulia_display_dpu_flip() == 0); /* opt-in disabled */
    assert(fb->fBacklightService != nullptr && fb->fBacklightService->registered);
    assert(fb->fBacklightService->svc_name == "backlight");
    assert(fb->fBacklightService->props["backlight-control"] == kOSBooleanTrue);
    assert(fb->fBacklightService->props.count("IODisplayParameters") == 1);
    assert(fb->fBacklightService->props.count("backlight-calibration-parameters") == 1);
    assert(fb->fBacklightService->props.count("backlight-marketing-table") == 1);
    assert(dsi_dbv_calls == 0); /* ZERO boot MMIO */

    /* 1. iBoot NVRAM seed ignored */
    OSDictionary *d = OSDictionary::withCapacity(1);
    OSNumber *n = OSNumber::withNumber(140ULL << 16, 32);
    d->setObject("DisplayBrightnessNitsNVRAM", n); n->release();
    assert(fb->fBacklightService->setProperties(d) == kIOReturnSuccess);
    assert(dsi_dbv_calls == 0);
    d->release();

    /* 2. IOMFBBrightnessLevel works before AppleARMBacklight takes ownership */
    d = OSDictionary::withCapacity(1);
    n = OSNumber::withNumber(gdpu_fixed_nits(200000u), 32);
    d->setObject("IOMFBBrightnessLevel", n); n->release();
    assert(fb->setProperties(d) == kIOReturnSuccess);
    assert(dsi_dbv_calls == 1 && last_dbv == gdpu_millinits_to_dbv(200000u));
    d->release();

    /* 3. AppleARMBacklight brightness-nits takes ownership & single-writer arbitrates against IOMFBBrightnessLevel */
    d = OSDictionary::withCapacity(1);
    n = OSNumber::withNumber(gdpu_fixed_nits(140000u), 32);
    d->setObject("brightness-nits", n); n->release();
    assert(fb->fBacklightService->setProperties(d) == kIOReturnSuccess);
    assert(dsi_dbv_calls == 2 && last_dbv == gdpu_millinits_to_dbv(140000u));
    d->release();

    d = OSDictionary::withCapacity(1);
    n = OSNumber::withNumber(gdpu_fixed_nits(300000u), 32);
    d->setObject("IOMFBBrightnessLevel", n); n->release();
    assert(fb->setProperties(d) == kIOReturnSuccess);
    assert(dsi_dbv_calls == 2); /* arbitrated: IOMFB did not fight AppleARMBacklight */
    d->release();

    /* 4. DisplayBrightness sub-1-nit guard { NitsPhysical=0 Nits=5 } does NOT blank */
    d = OSDictionary::withCapacity(1);
    OSDictionary *sub = OSDictionary::withCapacity(2);
    OSNumber *p0 = OSNumber::withNumber(0, 32), *l5 = OSNumber::withNumber(5, 32);
    sub->setObject("NitsPhysical", p0); sub->setObject("Nits", l5);
    p0->release(); l5->release();
    d->setObject("DisplayBrightness", sub); sub->release();
    assert(fb->fBacklightService->setProperties(d) == kIOReturnSuccess);
    assert(dsi_dbv_calls == 3 && last_dbv == GDPU_AA577_DBV_MIN_VISIBLE);
    d->release();

    /* 5. Slider 0..65536 brightness (50% -> 140 nits) and 0 -> blank preserving saved DBV */
    d = OSDictionary::withCapacity(1);
    n = OSNumber::withNumber(32768u, 32);
    d->setObject("brightness", n); n->release();
    assert(fb->fBacklightService->setProperties(d) == kIOReturnSuccess);
    uint32_t mid_dbv = gdpu_millinits_to_dbv(140000u);
    assert(dsi_dbv_calls == 4 && last_dbv == mid_dbv && fb->fBacklightDbv == mid_dbv);
    d->release();

    d = OSDictionary::withCapacity(1);
    n = OSNumber::withNumber(0u, 32);
    d->setObject("brightness", n); n->release();
    assert(fb->fBacklightService->setProperties(d) == kIOReturnSuccess);
    assert(dsi_dbv_calls == 5 && last_dbv == 0u && fb->fBacklightDbv == mid_dbv);
    d->release();

    /* 6. COM7 display.dpu.status + display.brightness + opt-in display.hz */
    assert(giulia_display_dpu_status() == 1 && dpu_status_calls == 1);
    assert(giulia_display_set_brightness_pct(100u) == 1 && last_dbv == GDPU_AA577_DBV_MAX);
    assert(giulia_display_set_brightness_pct(101u) == 0);
    /* display.hz blocked without opt-in */
    assert(giulia_display_set_hz(120u) == 0 && dsi_hz_calls == 0);
    /* display.hz allowed with giulia_debug=1 -> switches hardware + aligns fVsyncHz to 120 */
    mock_boot_debug = 1;
    assert(giulia_display_set_hz(120u) == 1 && dsi_hz_calls == 1 && last_hz == 120u && fb->fVsyncHz == 120u);
    assert(giulia_display_set_hz(90u) == 0 && dsi_hz_calls == 1);

    /* 7. giulia_backlight=0 opt-out creates no AppleARMBacklight service */
    mock_boot_bl = 0;
    AppleCLCD *fb2 = new AppleCLCD();
    fb2->fPixels = (uintptr_t)mock_slot_mem[0].data();
    fb2->startBacklight();
    assert(fb2->fBacklightService == nullptr);
    fb2->release();

    /* 8. Wave 3A opt-in (giulia_dpu_zerocopy=1): 3-slot mapping, beginFrameTarget -> flushFrame
     * rotation (0 -> 1 -> 2 -> 0 -> 1), COM7 display.dpu.flip, and automatic fallback. */
    init_mock_dpu_hw();
    mock_boot_bl = 0;
    mock_boot_zc = 1;
    mock_wcomb_calls = 0;
    mock_wcomb_fail_slot = 99u;
    AppleCLCD *fb3 = new AppleCLCD();
    struct gcomp_state comp3;
    gcomp_state_init(&comp3);
    comp3.slot_valid[0] = 1u;
    comp3.slot_gen[0] = 7ULL;
    comp3.stats.layers_composited = 12ULL;
    comp3.stats.w30r_frames = 3ULL;
    comp3.stats.yuv_frames = 2ULL;
    comp3.stats.dirty_skips = 4ULL;
    comp3.stats.full_blits = 5ULL;
    fb3->fComp = &comp3;
    fb3->fPixels = (uintptr_t)mock_slot_mem[0].data();
    fb3->startBacklight();
    assert(fb3->dpuStatus() == 1); /* logs compositor stats without touching lock DAG */
    assert(mock_wcomb_calls == 2); /* mapped slots 1 & 2 via ml_io_map_wcomb */
    assert(fb3->fDpuZc.opt_in == 1u && fb3->fDpuZc.ready == 1u && fb3->fDpuZc.fallback_active == 0u);
    assert(fb3->props["GiuliaDpuZeroCopyOptIn"] == kOSBooleanTrue);
    assert(fb3->props["GiuliaDpuZeroCopyReady"] == kOSBooleanTrue);
    assert(fb3->props["GiuliaDpuZeroCopyFallback"] == kOSBooleanFalse);

    /* Present 4 full frames: slots 1 -> 2 -> 0 -> 1 */
    const unsigned want_rot[4] = { 1u, 2u, 0u, 1u };
    for (unsigned step = 0u; step < 4u; step++) {
        unsigned fslot = 99u;
        bool zc_on = false;
        IOLockLock(fb3->fCaptureLock);
        uintptr_t target = fb3->beginFrameTarget(&fslot, &zc_on);
        assert(zc_on && fslot == want_rot[step]);
        assert(target == (uintptr_t)mock_slot_mem[fslot].data());
        *(uint32_t *)target = 0xa0000000u + step;
        fb3->flushFrame(fslot, zc_on, true);
        IOLockUnlock(fb3->fCaptureLock);
        uint32_t want_pa = gdpu_zc_slot_pa(fslot);
        assert(fb3->fPixels == (uintptr_t)mock_slot_mem[fslot].data());
        assert(fb3->fDpuZc.active_slot == fslot && fb3->fDpuZc.active_sspp_pa == want_pa);
        assert(fb3->fDpuZc.flips == (uint64_t)(step + 1u) && fb3->fDpuZc.fallbacks == 0ULL);
        assert(mock_mdss[(gdpu_sspp_base(0u) + GDPU_SSPP_SRC0_ADDR) / 4u] == want_pa);
        assert(mock_mdss[(gdpu_sspp_base(1u) + GDPU_SSPP_SRC0_ADDR) / 4u] == want_pa);
        assert(mock_mdss[(gdpu_sspp_base(0u) + GDPU_SSPP_YSTRIDE0) / 4u] == GDPU_ZC_STRIDE);
    }
    assert(mock_delay_calls >= 4u);

    /* Empty frame (drew=false) aborts back slot without hardware flip */
    {
        unsigned fslot = 99u;
        bool zc_on = false;
        IOLockLock(fb3->fCaptureLock);
        (void)fb3->beginFrameTarget(&fslot, &zc_on);
        assert(zc_on && fslot == 2u);
        fb3->flushFrame(fslot, zc_on, false);
        IOLockUnlock(fb3->fCaptureLock);
        assert(fb3->fDpuZc.active_slot == 1u && fb3->fDpuZc.flips == 4ULL);
        assert(fb3->fDpuZc.write_slot == GDPU_ZC_SLOT_NONE);
    }

    /* COM7 display.dpu.flip (dpuFlipTest) retries aborted slot 2, copies live displayed slot 1, and flips */
    comp3.slot_valid[1] = 1u;
    comp3.slot_gen[1] = 9ULL;
    comp3.slot_dirty[1] = gcomp_rect_zero();
    assert(fb3->dpuFlipTest() == 1);
    assert(fb3->fDpuZc.flips == 5ULL && fb3->fDpuZc.active_slot == 2u);
    assert(comp3.slot_valid[2] == 1u && comp3.slot_gen[2] == 9ULL); /* synced from slot 1 */
    assert(mock_slot_mem[2][0] == 0xa0000003u); /* copied from active slot 1 */
    assert(fb3->fPixels == (uintptr_t)mock_slot_mem[2].data());
    /* Flip once more via COM7 -> rotates cleanly 2 -> 0 */
    assert(fb3->dpuFlipTest() == 1);
    assert(fb3->fDpuZc.flips == 6ULL && fb3->fDpuZc.active_slot == 0u);
    assert(mock_slot_mem[0][0] == 0xa0000003u);
    assert(fb3->fPixels == (uintptr_t)mock_slot_mem[0].data());

    /* Automatic fallback inside flushFrame() on latch stall: restores slot 0 & preserves frame pixels */
    mock_stall_latch = 1u;
    {
        unsigned fslot = 99u;
        bool zc_on = false;
        IOLockLock(fb3->fCaptureLock);
        uintptr_t target = fb3->beginFrameTarget(&fslot, &zc_on);
        assert(zc_on && fslot == 1u);
        *(uint32_t *)target = 0xdeadbeefu;
        fb3->flushFrame(fslot, zc_on, true);
        IOLockUnlock(fb3->fCaptureLock);
        assert(fb3->fDpuZc.fallback_active == 1u && fb3->fDpuZc.ready == 0u && fb3->fDpuZc.fallbacks == 1ULL);
        assert(fb3->fPixels == (uintptr_t)mock_slot_mem[0].data());
        assert(mock_slot_mem[0][0] == 0xdeadbeefu); /* rendered frame preserved in slot 0 */
        /* Subsequent frames stay transparently on slot 0 CPU blit */
        IOLockLock(fb3->fCaptureLock);
        uintptr_t fb_target = fb3->beginFrameTarget(&fslot, &zc_on);
        IOLockUnlock(fb3->fCaptureLock);
        assert(!zc_on && fslot == 0u && fb_target == (uintptr_t)mock_slot_mem[0].data());
    }
    assert(fb3->dpuFlipTest() == 0); /* already fallen back -> zero hardware writes */
    fb3->release();

    /* 9. Mapping failure (ml_io_map_wcomb returns 0 for slot 2) falls back cleanly */
    init_mock_dpu_hw();
    mock_wcomb_fail_slot = 2u;
    AppleCLCD *fb4 = new AppleCLCD();
    fb4->fPixels = (uintptr_t)mock_slot_mem[0].data();
    fb4->startBacklight();
    assert(fb4->fDpuZc.opt_in == 1u && fb4->fDpuZc.ready == 0u && fb4->fDpuZc.fallback_active == 1u);
    assert(fb4->props["GiuliaDpuZeroCopyReady"] == kOSBooleanFalse);
    assert(fb4->props["GiuliaDpuZeroCopyFallback"] == kOSBooleanTrue);
    fb4->release();

    OSSafeReleaseNULL(fb->fBacklightService);
    fb->release();
    puts("AppleCLCD + AppleARMBacklight + Wave 3A DPU zero-copy runtime: telemetry, backlight, 120Hz, 3-slot flip & fallback passed");
    return 0;
}
'''

compiler = shutil.which('clang++') or shutil.which('g++')
if not compiler:
    raise SystemExit('No C++ compiler found')
flags = ['-std=c++17', '-Wall', '-Wextra', '-Wconversion', '-Wno-sign-conversion', '-Werror']
if 'clang++' in Path(compiler).name.lower():
    flags += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all']
elif os.name == 'nt':
    flags += ['-static']

with tempfile.TemporaryDirectory() as folder:
    src = Path(folder) / 'dpu_runtime.cpp'
    exe = Path(folder) / 'dpu_runtime'
    src.write_text(stubs + power_src + '\n' + dpu_src + '\n' + checks, encoding='utf-8')
    subprocess.run([compiler, *flags, '-I' + str(root / 'ios16/display'),
                    '-I' + str(root / 'ios16/common'), str(src), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
