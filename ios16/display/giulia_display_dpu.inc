/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Included after giulia_display_power.inc in SweetFramebuffer.cpp.
 * Wave 2A: Strictly read-only SM8650 MDSS DPU 10.0 telemetry (display.dpu.status).
 * Wave 2B: AA577 OLED backlight DBV (0x51 hi lo) + AppleARMBacklight CoreBrightness
 *          service + opt-in AA577 60<->120 Hz DCS switching (display.hz).
 * Wave 3A: Opt-in (giulia_dpu_zerocopy=1) 3-slot splash_region hardware DPU
 *          SSPP_SRC0_ADDR + CTL_FLUSH zero-copy flip engine & display.dpu.flip.
 * All ARM64 MMIO uses non-writeback ldr/str inline asm for Gunyah EL2 ESR.ISV=1.
 */
static AppleCLCD *giulia_display_ctrl_fb;

static void giulia_display_ctrl_register(AppleCLCD *fb)
{
    if (!fb) return;
    fb->retain();
    AppleCLCD *expected = NULL;
    if (!__atomic_compare_exchange_n(&giulia_display_ctrl_fb, &expected, fb,
            0, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {
        fb->release();
    }
}

static uint32_t giulia_dpu_mmio_read(vm_offset_t base, unsigned offset)
{
    vm_offset_t addr = base + offset;
#if defined(__aarch64__)
    uint32_t v;
    __asm__ volatile("ldr %w0, [%1]" : "=r"(v) : "r"(addr) : "memory");
    __asm__ volatile("dmb oshld" ::: "memory");
    return v;
#else
    uint32_t v = *(volatile uint32_t *)addr;
    __asm__ volatile("dsb sy" ::: "memory");
    return v;
#endif
}

static void giulia_dpu_mmio_write(vm_offset_t base, unsigned offset, uint32_t v)
{
    vm_offset_t addr = base + offset;
#if defined(__aarch64__)
    __asm__ volatile("str %w0, [%1]" : : "r"(v), "r"(addr) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
#else
    *(volatile uint32_t *)addr = v;
    __asm__ volatile("dsb sy" ::: "memory");
#endif
}

static int giulia_dpu_ensure_space(void *ctx, unsigned space)
{
    AppleCLCD *fb = (AppleCLCD *)ctx;
    if (!fb) return 0;
    if (space == GDPU_SPACE_GCC) {
        vm_offset_t base = __atomic_load_n(&fb->fDpuGcc, __ATOMIC_ACQUIRE);
        if (!base) {
            base = ml_io_map((vm_offset_t)GDPU_GCC_PHYS, GDPU_GCC_SIZE);
            if (base) __atomic_store_n(&fb->fDpuGcc, base, __ATOMIC_RELEASE);
        }
        return base != 0;
    }
    if (space == GDPU_SPACE_DISPCC) {
        vm_offset_t base = __atomic_load_n(&fb->fDpuDispcc, __ATOMIC_ACQUIRE);
        if (!base) {
            base = ml_io_map((vm_offset_t)GDPU_DISPCC_PHYS, GDPU_DISPCC_SIZE);
            if (base) __atomic_store_n(&fb->fDpuDispcc, base, __ATOMIC_RELEASE);
        }
        return base != 0;
    }
    if (space == GDPU_SPACE_MDSS) {
        vm_offset_t base = __atomic_load_n(&fb->fDpuMdss, __ATOMIC_ACQUIRE);
        if (!base) {
            base = ml_io_map((vm_offset_t)GDPU_MDSS_PHYS, GDPU_MDSS_SIZE);
            if (base) __atomic_store_n(&fb->fDpuMdss, base, __ATOMIC_RELEASE);
        }
        return base != 0;
    }
    return 0;
}

static uint32_t giulia_dpu_read(void *ctx, unsigned space, unsigned offset)
{
    AppleCLCD *fb = (AppleCLCD *)ctx;
    if (!fb || (offset & 3u) != 0u) return 0xffffffffu;
    if (space == GDPU_SPACE_GCC && offset < GDPU_GCC_SIZE) {
        vm_offset_t base = __atomic_load_n(&fb->fDpuGcc, __ATOMIC_ACQUIRE);
        if (base) return giulia_dpu_mmio_read(base, offset);
    }
    if (space == GDPU_SPACE_DISPCC && offset < GDPU_DISPCC_SIZE) {
        vm_offset_t base = __atomic_load_n(&fb->fDpuDispcc, __ATOMIC_ACQUIRE);
        if (base) return giulia_dpu_mmio_read(base, offset);
    }
    if (space == GDPU_SPACE_MDSS && offset < GDPU_MDSS_SIZE) {
        vm_offset_t base = __atomic_load_n(&fb->fDpuMdss, __ATOMIC_ACQUIRE);
        if (base) return giulia_dpu_mmio_read(base, offset);
    }
    return 0xffffffffu;
}

/* Strictly bounded MDSS-only write (INTF1 AR/VSYNC + opt-in discovered CTL/SSPP
 * flip registers); never writes GCC, DISPCC, or unverified MDSS offsets. */
static void giulia_dpu_write(void *ctx, unsigned space, unsigned offset, uint32_t value)
{
    AppleCLCD *fb = (AppleCLCD *)ctx;
    if (!fb || space != GDPU_SPACE_MDSS) return;
    vm_offset_t base = __atomic_load_n(&fb->fDpuMdss, __ATOMIC_ACQUIRE);
    if (!base || !gdpu_mdss_write_allowed(&fb->fDpuZc, offset)) return;
    giulia_dpu_mmio_write(base, offset, value);
}

static void giulia_dpu_sleep_ms(void *ctx, unsigned ms)
{
    (void)ctx;
    IOSleep(ms);
}

static void giulia_dpu_delay_us(void *ctx, unsigned us)
{
    (void)ctx;
    if (us >= 1000u) IOSleep(us / 1000u);
    else IODelay(us);
}

static void giulia_dpu_clean_slot(void *ctx, unsigned slot, uint32_t pa, uint32_t bytes)
{
    AppleCLCD *fb = (AppleCLCD *)ctx;
    if (!fb || slot >= GDPU_ZC_SLOT_COUNT || bytes == 0u ||
        !gdpu_zc_pa_in_pool(pa, bytes)) {
        return;
    }
    uintptr_t va = fb->fDpuSlotVa[slot];
    if (va == 0) return;
#if defined(__aarch64__)
    if (fb->fDpuSlotCached[slot]) {
        uint64_t ctr = 0ULL;
        __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
        unsigned dmin = (unsigned)((ctr >> 16) & 15u);
        size_t line = (size_t)4u << dmin;
        if (line >= 16u && line <= 4096u) {
            uintptr_t start = va & ~(uintptr_t)(line - 1u);
            uintptr_t last = (va + (uintptr_t)bytes - 1u) & ~(uintptr_t)(line - 1u);
            for (uintptr_t at = start; ; at += line) {
                __asm__ volatile("dc cvac, %0" : : "r"(at) : "memory");
                if (at == last) break;
            }
        }
    }
    __asm__ volatile("dsb sy" ::: "memory");
#else
    (void)va;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

static uint64_t giulia_dpu_now_us(void *ctx)
{
    (void)ctx;
    uint64_t ns = 0ULL;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000ULL;
}

static void giulia_bl_set_num(OSDictionary *dict, const char *key, uint64_t val, unsigned bits)
{
    OSNumber *n = OSNumber::withNumber(val, bits);
    if (n != NULL) {
        dict->setObject(key, n);
        n->release();
    }
}

static OSDictionary *giulia_bl_range(uint32_t lo, uint32_t hi, uint32_t val)
{
    OSDictionary *dict = OSDictionary::withCapacity(3);
    if (dict != NULL) {
        giulia_bl_set_num(dict, "min", lo, 32);
        giulia_bl_set_num(dict, "max", hi, 32);
        giulia_bl_set_num(dict, "value", val, 32);
    }
    return dict;
}

class AppleARMBacklight : public IOService {
    OSDeclareDefaultStructors(AppleARMBacklight);

public:
    AppleCLCD *fOwner;
    virtual IOReturn setProperties(OSObject *properties) APPLE_KEXT_OVERRIDE;
    void publishParameters(uint32_t dbv, uint32_t millinits);
    void publishCalibration();
};

OSDefineMetaClassAndStructors(AppleARMBacklight, IOService);

void AppleARMBacklight::publishParameters(uint32_t dbv, uint32_t millinits)
{
    OSDictionary *params = OSDictionary::withCapacity(3);
    uint32_t pos = gdpu_millinits_to_slider16(millinits);
    OSDictionary *br = giulia_bl_range(0u, GDPU_SLIDER16_MAX, pos);
    OSDictionary *raw = giulia_bl_range(GDPU_AA577_DBV_MIN_VISIBLE, GDPU_AA577_DBV_MAX, dbv);
    OSDictionary *mn = giulia_bl_range(GDPU_BL_MILLINITS_MIN, GDPU_BL_MILLINITS_MAX, millinits);
    if (params != NULL && br != NULL && raw != NULL && mn != NULL) {
        params->setObject("brightness", br);
        params->setObject("rawBrightness", raw);
        params->setObject("BrightnessMilliNits", mn);
        setProperty("IODisplayParameters", params);
    }
    OSSafeReleaseNULL(mn);
    OSSafeReleaseNULL(raw);
    OSSafeReleaseNULL(br);
    OSSafeReleaseNULL(params);
}

void AppleARMBacklight::publishCalibration()
{
    OSDictionary *cal = OSDictionary::withCapacity(9);
    const uint32_t *m = gdpu_bl_marketing_table();
    uint32_t table[11];
    for (unsigned i = 0u; i < 11u; i++) {
        table[i] = gdpu_fixed_nits(m[i]);
    }
    uint32_t zero = 0u;
    OSData *marketing = OSData::withBytes(table, (unsigned int)sizeof(table));
    OSData *zeroData = OSData::withBytes(&zero, (unsigned int)sizeof(zero));
    if (cal != NULL) {
        giulia_bl_set_num(cal, "lMinPanel", gdpu_fixed_nits(GDPU_BL_MILLINITS_MIN), 32);
        giulia_bl_set_num(cal, "lMidPanel", gdpu_fixed_nits(GDPU_BL_MILLINITS_MID), 32);
        giulia_bl_set_num(cal, "lMaxPanel", gdpu_fixed_nits(GDPU_BL_MILLINITS_MAX), 32);
        giulia_bl_set_num(cal, "lMinProduct", gdpu_fixed_nits(GDPU_BL_MILLINITS_MIN), 32);
        giulia_bl_set_num(cal, "lMidProduct", gdpu_fixed_nits(GDPU_BL_MILLINITS_MID), 32);
        giulia_bl_set_num(cal, "lMaxProduct", gdpu_fixed_nits(GDPU_BL_MILLINITS_MAX), 32);
        giulia_bl_set_num(cal, "current-for-max-backlight", 0u, 32);
        giulia_bl_set_num(cal, "current-for-mid-backlight", 0u, 32);
        giulia_bl_set_num(cal, "hardware-max-current-limit", 0u, 32);
        setProperty("backlight-calibration-parameters", cal);
    }
    if (marketing != NULL) setProperty("backlight-marketing-table", marketing);
    if (zeroData != NULL) {
        setProperty("use-AAP", zeroData);
        setProperty("use-cabal", zeroData);
        setProperty("use-new-AAP-ramp", zeroData);
    }
    OSSafeReleaseNULL(zeroData);
    OSSafeReleaseNULL(marketing);
    OSSafeReleaseNULL(cal);
}

IOReturn AppleARMBacklight::setProperties(OSObject *properties)
{
    OSDictionary *dict = OSDynamicCast(OSDictionary, properties);
    if (dict == NULL) return kIOReturnBadArgument;
    if (fOwner == NULL) return kIOReturnNotReady;
    return fOwner->handleBrightnessProperties(dict, true);
}

static void giulia_display_backlight_wake_hook(void)
{
    AppleCLCD *fb = __atomic_load_n(&giulia_display_ctrl_fb, __ATOMIC_ACQUIRE);
    if (fb != NULL) fb->scheduleBacklightWakeRestore();
}

void AppleCLCD::backlightWorkerMain(void *self, wait_result_t result __unused)
{
    ((AppleCLCD *)self)->backlightWorkerLoop();
}

void AppleCLCD::backlightWorkerLoop()
{
    uint64_t minGap = 0ULL;
    nanoseconds_to_absolutetime(16ULL * NSEC_PER_MSEC, &minGap);
    for (;;) {
        IOLockLock(fBacklightLock);
        while (!fBacklightPending) {
            IOLockSleep(fBacklightLock, &fBacklightPending, THREAD_UNINT);
        }
        uint64_t now = mach_absolute_time();
        uint64_t last = fBacklightLastApply;
        IOLockUnlock(fBacklightLock);

        if (last != 0ULL && now > last && (now - last) < minGap) {
            uint64_t remNs = 0ULL;
            absolutetime_to_nanoseconds(minGap - (now - last), &remNs);
            unsigned remMs = (unsigned)((remNs + NSEC_PER_MSEC - 1ULL) / NSEC_PER_MSEC);
            if (remMs > 0u && remMs <= 20u) IOSleep(remMs);
        }

        IOLockLock(fBacklightLock);
        if (!fBacklightPending) {
            IOLockUnlock(fBacklightLock);
            continue;
        }
        uint32_t targetDbv = fBacklightPendingDbv;
        bool doBlank = fBacklightBlankPending;
        fBacklightPending = false;
        fBacklightBlankPending = false;
        fBacklightLastApply = mach_absolute_time();
        IOLockUnlock(fBacklightLock);

        unsigned vblank = 0u;
        int err = applyBrightnessDbv(doBlank ? 0u : targetDbv, &vblank);
        if (err == GDP_OK) {
            IOLockLock(fBacklightLock);
            if (!fBacklightPending) {
                fBacklightAppliedDbv = doBlank ? 0u : targetDbv;
            }
            IOLockUnlock(fBacklightLock);
        }
    }
}

void AppleCLCD::scheduleBacklightWakeRestore()
{
    if (fBacklightLock == NULL || !fBacklightWorkerStarted) return;
    IOLockLock(fBacklightLock);
    if (fBacklightAppliedDbv != 0u || fBacklightRequests > 0u) {
        uint32_t restore = fBacklightDbv;
        if (restore < GDPU_AA577_DBV_MIN_VISIBLE) restore = GDPU_AA577_DBV_DEFAULT;
        if (restore > GDPU_AA577_DBV_MAX) restore = GDPU_AA577_DBV_MAX;
        fBacklightPendingDbv = restore;
        fBacklightBlankPending = false;
        fBacklightPending = true;
        IOLockWakeup(fBacklightLock, &fBacklightPending, true);
    }
    IOLockUnlock(fBacklightLock);
}

int AppleCLCD::applyBrightnessDbv(uint32_t dbv, unsigned *vblankOut)
{
    if (vblankOut) *vblankOut = 0u;
    if (fDisplayPowerLock == NULL || fCaptureLock == NULL) return GDP_IO;
    if (dbv > GDPU_AA577_DBV_MAX) dbv = GDPU_AA577_DBV_MAX;
    IOLockLock(fDisplayPowerLock);
    IOLockLock(fCaptureLock);
    int error = GDP_IO;
    if (fDisplayPowerOff) {
        error = GDP_OK;
    } else {
        if (!fDisplayRegisters) fDisplayRegisters = ml_io_map(0x0ae94000, 0x4000);
        if (fDisplayRegisters) {
            const struct gdp_io io = { (void *)fDisplayRegisters, giulia_panel_read,
                giulia_panel_write, giulia_panel_delay };
            error = gdpu_aa577_set_dbv(&io, &fDisplayPower, dbv, 1u, vblankOut);
        }
    }
    IOLockUnlock(fCaptureLock);
    setProperty("GiuliaDisplayBrightnessDbv", dbv, 32);
    setProperty("GiuliaDisplayBrightnessError", error, 32);
    IOLockUnlock(fDisplayPowerLock);
    return error;
}

IOReturn AppleCLCD::handleBrightnessProperties(OSDictionary *dict, bool fromService)
{
    if (dict == NULL) return kIOReturnBadArgument;
    if (fBacklightLock == NULL) return fromService ? kIOReturnNotReady : kIOReturnUnsupported;

    /* Ignore iBoot NVRAM seed when no live brightness property accompanies it. */
    if (fromService &&
        OSDynamicCast(OSNumber, dict->getObject("DisplayBrightnessNitsNVRAM")) != NULL &&
        dict->getObject("brightness-nits") == NULL &&
        dict->getObject("brightness") == NULL &&
        dict->getObject("DisplayBrightness") == NULL) {
        return kIOReturnSuccess;
    }

    OSNumber *nitsFixed = OSDynamicCast(OSNumber, dict->getObject(fromService ? "brightness-nits" : "IOMFBBrightnessLevel"));
    if (!fromService && nitsFixed == NULL) {
        nitsFixed = OSDynamicCast(OSNumber, dict->getObject("brightness-nits"));
    }
    OSNumber *brightNum = OSDynamicCast(OSNumber, dict->getObject("brightness"));
    OSDictionary *dbDict = OSDynamicCast(OSDictionary, dict->getObject("DisplayBrightness"));
    OSNumber *dbNits = NULL;
    OSNumber *dbPhys = NULL;
    if (nitsFixed == NULL && brightNum == NULL && dbDict != NULL) {
        dbNits = OSDynamicCast(OSNumber, dbDict->getObject("Nits"));
        dbPhys = OSDynamicCast(OSNumber, dbDict->getObject("NitsPhysical"));
    }

    if (nitsFixed == NULL && brightNum == NULL && dbNits == NULL && dbPhys == NULL) {
        return fromService ? kIOReturnSuccess : kIOReturnUnsupported;
    }

    bool blank = false;
    uint32_t dbv = GDPU_AA577_DBV_DEFAULT;
    uint32_t millinits = GDPU_BL_MILLINITS_MID;

    if (nitsFixed != NULL) {
        int64_t s16 = (int64_t)nitsFixed->unsigned64BitValue();
        if (s16 <= 0) {
            blank = true;
        } else {
            millinits = gdpu_fixed16_to_millinits((uint64_t)s16);
            dbv = gdpu_millinits_to_dbv(millinits);
        }
    } else if (dbPhys != NULL || dbNits != NULL) {
        int64_t phys = dbPhys != NULL ? (int64_t)dbPhys->unsigned64BitValue() : -1;
        int64_t logical = dbNits != NULL ? (int64_t)dbNits->unsigned64BitValue() : -1;
        /* Guard CoreBrightness sub-1-nit truncation { NitsPhysical=0 Nits=5 }. */
        if (phys <= 0 && logical <= 0) {
            blank = true;
        } else {
            int64_t chosen = phys > 0 ? phys : logical;
            uint64_t nits = (uint64_t)chosen;
            uint64_t maxNits = (uint64_t)(GDPU_BL_MILLINITS_MAX / 1000u);
            if (nits > maxNits) nits = maxNits;
            uint64_t mn64 = nits * 1000ULL;
            if (mn64 < GDPU_BL_MILLINITS_MIN) mn64 = GDPU_BL_MILLINITS_MIN;
            millinits = (uint32_t)mn64;
            dbv = gdpu_millinits_to_dbv(millinits);
        }
    } else {
        uint64_t raw = brightNum->unsigned64BitValue();
        if (raw == 0ULL) {
            blank = true;
        } else {
            uint32_t s16 = raw > GDPU_SLIDER16_MAX ? GDPU_SLIDER16_MAX : (uint32_t)raw;
            millinits = gdpu_slider16_to_millinits(s16);
            dbv = gdpu_millinits_to_dbv(millinits);
        }
    }

    uint32_t pubDbv = 0u, pubMn = 0u, reqCount = 0u;
    bool mayWrite = false;
    bool runSync = false;

    IOLockLock(fBacklightLock);
    mayWrite = fromService || (!fBacklightServiceActive && !fBacklightServiceOff);
    if (fromService) {
        if (blank) {
            fBacklightServiceOff = true;
        } else {
            fBacklightServiceActive = true;
            fBacklightServiceOff = false;
        }
    }
    if (mayWrite) {
        fBacklightRequests++;
        reqCount = fBacklightRequests;
        if (blank) {
            fBacklightPendingDbv = 0u;
            fBacklightBlankPending = true;
            pubDbv = fBacklightDbv;
            pubMn = gdpu_dbv_to_millinits(pubDbv);
        } else {
            fBacklightDbv = dbv;
            fBacklightPendingDbv = dbv;
            fBacklightBlankPending = false;
            pubDbv = dbv;
            pubMn = millinits;
        }
        if (fBacklightWorkerStarted) {
            if (blank || dbv != fBacklightAppliedDbv || fBacklightPending) {
                fBacklightPending = true;
                IOLockWakeup(fBacklightLock, &fBacklightPending, true);
            }
        } else {
            runSync = true;
        }
    }
    AppleARMBacklight *svc = fBacklightService;
    IOLockUnlock(fBacklightLock);

    if (mayWrite && runSync) {
        unsigned vblank = 0u;
        int err = applyBrightnessDbv(blank ? 0u : dbv, &vblank);
        if (err == GDP_OK) {
            IOLockLock(fBacklightLock);
            fBacklightAppliedDbv = blank ? 0u : dbv;
            IOLockUnlock(fBacklightLock);
        }
    }
    if (mayWrite && svc != NULL && !blank) {
        svc->publishParameters(pubDbv, pubMn);
    }
    if (mayWrite && (reqCount <= 4u || (reqCount % 32u) == 0u)) {
        IOLog("GIULIA BACKLIGHT: source=%s blank=%u dbv=%u (%#x) nits=%u.%03u req=%u\n",
            fromService ? "AppleARMBacklight" : "AppleCLCD", blank ? 1u : 0u,
            blank ? 0u : pubDbv, blank ? 0u : pubDbv,
            pubMn / 1000u, pubMn % 1000u, reqCount);
    }
    return kIOReturnSuccess;
}

IOReturn AppleCLCD::setProperties(OSObject *properties)
{
    OSDictionary *dict = OSDynamicCast(OSDictionary, properties);
    if (dict != NULL) {
        IOReturn r = handleBrightnessProperties(dict, false);
        if (r != kIOReturnUnsupported) return r;
    }
    return IOMobileFramebuffer::setProperties(properties);
}

void AppleCLCD::startBacklight()
{
    fBacklightLock = IOLockAlloc();
    fBacklightService = NULL;
    fBacklightWorkerStarted = false;
    fBacklightPending = false;
    fBacklightBlankPending = false;
    fBacklightServiceActive = false;
    fBacklightServiceOff = false;
    fBacklightDbv = GDPU_AA577_DBV_DEFAULT;
    fBacklightPendingDbv = GDPU_AA577_DBV_DEFAULT;
    fBacklightAppliedDbv = 0u;
    fBacklightLastApply = 0ULL;
    fBacklightRequests = 0u;
    fDpuGcc = 0;
    fDpuDispcc = 0;
    fDpuMdss = 0;

    int hz_arg = 0;
    fDisplayHzAllowed = (PE_parse_boot_argn("giulia_display_hz", &hz_arg, sizeof(hz_arg)) && hz_arg == 1);
    setProperty("GiuliaDisplayHzOptIn", fDisplayHzAllowed);

    giulia_display_ctrl_register(this);
    startZeroCopy();

    int bl_enabled = 1;
    if (PE_parse_boot_argn("giulia_backlight", &bl_enabled, sizeof(bl_enabled)) && bl_enabled == 0) {
        IOLog("GIULIA BACKLIGHT: disabled by giulia_backlight=0\n");
        return;
    }
    if (fBacklightLock == NULL) {
        IOLog("GIULIA BACKLIGHT: lock alloc failed\n");
        return;
    }
    thread_t bl_thread;
    if (kernel_thread_start(&AppleCLCD::backlightWorkerMain, this, &bl_thread) == KERN_SUCCESS) {
        thread_deallocate(bl_thread);
        fBacklightWorkerStarted = true;
    }
    AppleARMBacklight *bl = OSTypeAlloc(AppleARMBacklight);
    if (bl == NULL || !bl->init()) {
        OSSafeReleaseNULL(bl);
        IOLog("GIULIA BACKLIGHT: AppleARMBacklight alloc failed\n");
        return;
    }
    bl->fOwner = this;
    bl->setProperty("backlight-control", kOSBooleanTrue);
    bl->publishParameters(fBacklightDbv, gdpu_dbv_to_millinits(fBacklightDbv));
    bl->publishCalibration();
    if (!bl->attach(this)) {
        bl->release();
        IOLog("GIULIA BACKLIGHT: AppleARMBacklight attach failed\n");
        return;
    }
    bl->setName("backlight");
    if (!bl->start(this)) {
        bl->detach(this);
        bl->release();
        IOLog("GIULIA BACKLIGHT: AppleARMBacklight start failed\n");
        return;
    }
    IOLockLock(fBacklightLock);
    fBacklightService = bl;
    IOLockUnlock(fBacklightLock);
    giulia_display_register_backlight_wake(giulia_display_backlight_wake_hook);
    bl->registerService();
    IOLog("GIULIA BACKLIGHT: AppleARMBacklight ready dbv=%u..%u default=%u calibration=5/140/400nits worker=%u\n",
        GDPU_AA577_DBV_MIN_VISIBLE, GDPU_AA577_DBV_MAX, fBacklightDbv, fBacklightWorkerStarted ? 1u : 0u);
}

#ifdef GIULIA_SCREEN_FRAMEBUFFER_INC
static void giulia_dpu_on_overlay_cleared(AppleCLCD *fb)
{
    if (!fb || !fb->fCaptureLock) return;
    IOLockLock(fb->fCaptureLock);
    if (fb->fComp != NULL) gcomp_invalidate_all(fb->fComp);
    IOLockUnlock(fb->fCaptureLock);
    if (fb->fLock) {
        IOLockLock(fb->fLock);
        fb->fDirty = true;
        IOLockUnlock(fb->fLock);
    }
}
#endif

void AppleCLCD::startZeroCopy()
{
    if (fDisplayPowerLock == NULL || fCaptureLock == NULL) return;
#ifdef GIULIA_SCREEN_FRAMEBUFFER_INC
    __atomic_store_n(&giulia_screen_overlay_clear_cb, giulia_dpu_on_overlay_cleared, __ATOMIC_RELEASE);
#endif
    IOLockLock(fDisplayPowerLock);
    IOLockLock(fCaptureLock);
    gdpu_zero(&fDpuZc, (unsigned)sizeof(fDpuZc));
    for (unsigned s = 0u; s < GDPU_ZC_SLOT_COUNT; s++) {
        fDpuSlotVa[s] = 0;
        fDpuSlotCached[s] = false;
    }
    fDpuSlotVa[0] = fPixels;

    int zc_arg = 0;
    unsigned opt_in = (PE_parse_boot_argn("giulia_dpu_zerocopy", &zc_arg, sizeof(zc_arg)) && zc_arg == 1) ? 1u : 0u;
    const struct gdpu_io dpu_io = { this, giulia_dpu_ensure_space, giulia_dpu_read,
        giulia_dpu_write, giulia_dpu_sleep_ms, giulia_dpu_now_us };
    int rc = gdpu_zc_init(&fDpuZc, &dpu_io, opt_in);
    if (opt_in && rc == GDPU_FLIP_OK) {
        if (fDpuSlotVa[0] == 0) {
            fDpuZc.ready = 0u;
            fDpuZc.fallback_active = 1u;
            fDpuZc.fallback_reason = GDPU_FLIP_IO_ERROR;
            fDpuZc.fallbacks++;
            rc = GDPU_FLIP_IO_ERROR;
        } else {
            for (unsigned s = 1u; s < GDPU_ZC_SLOT_COUNT; s++) {
                uint32_t pa = fDpuZc.slot_pa[s];
                IOMemoryDescriptor *desc = gdpu_zc_pa_in_pool(pa, GDPU_SPLASH_SLOT_BYTES) ?
                    IOMemoryDescriptor::withPhysicalAddress((IOPhysicalAddress)pa,
                        (IOByteCount)GDPU_SPLASH_SLOT_BYTES, kIODirectionInOut) : NULL;
                IOMemoryMap *map = desc ? desc->map(kIOMapWriteCombineCache) : NULL;
                uintptr_t mapped = map ? (uintptr_t)map->getVirtualAddress() : 0;
                if (!desc || !map || mapped == 0) {
                    OSSafeReleaseNULL(map);
                    OSSafeReleaseNULL(desc);
                    for (unsigned k = 1u; k < s; k++) {
                        OSSafeReleaseNULL(fDpuSlotMap[k]);
                        OSSafeReleaseNULL(fDpuSlotMem[k]);
                        fDpuSlotVa[k] = 0;
                    }
                    fDpuZc.ready = 0u;
                    fDpuZc.fallback_active = 1u;
                    fDpuZc.fallback_reason = GDPU_FLIP_IO_ERROR;
                    fDpuZc.fallbacks++;
                    rc = GDPU_FLIP_IO_ERROR;
                    break;
                }
                fDpuSlotMem[s] = desc;
                fDpuSlotMap[s] = map;
                fDpuSlotVa[s] = mapped;
                fDpuSlotCached[s] = false;
            }
        }
    }
    bool ready = (fDpuZc.ready != 0u && !fDpuZc.fallback_active);
    bool fb_active = (fDpuZc.fallback_active != 0u);
    unsigned ctl_idx = fDpuZc.ctl_index;
    uint32_t pipes = fDpuZc.pipe_mask;
    uint32_t flush = fDpuZc.flush_mask;
    unsigned need_start = fDpuZc.need_start;
    unsigned reason = fDpuZc.fallback_reason;
    uint32_t pa0 = fDpuZc.slot_pa[0], pa1 = fDpuZc.slot_pa[1], pa2 = fDpuZc.slot_pa[2];
    IOLockUnlock(fCaptureLock);

    setProperty("GiuliaDpuZeroCopyOptIn", opt_in != 0u);
    setProperty("GiuliaDpuZeroCopyReady", ready);
    setProperty("GiuliaDpuZeroCopyFallback", fb_active);
    IOLockUnlock(fDisplayPowerLock);

    if (opt_in) {
        if (ready) {
            IOLog("GIULIA DPU ZC: ready ctl=%u pipes=%#x flush=%#x need_start=%u slots=%#x,%#x,%#x\n",
                ctl_idx, pipes, flush, need_start, pa0, pa1, pa2);
        } else {
            IOLog("GIULIA DPU ZC: disabled-fallback rc=%d fallback=%u reason=%u (using slot0 CPU blit)\n",
                rc, fb_active ? 1u : 0u, reason);
        }
    }
}

/* Called with fCaptureLock held. Selects next free back slot when Wave 3A
 * zero-copy is active, or falls back transparently to slot 0 (0xD5100000). */
uintptr_t AppleCLCD::beginFrameTarget(unsigned *slotOut, bool *zeroCopyOut)
{
    if (slotOut) *slotOut = 0u;
    if (zeroCopyOut) *zeroCopyOut = false;
    if (fDpuZc.opt_in && fDpuZc.ready && !fDpuZc.fallback_active) {
        unsigned slot = 0u;
        if (gdpu_zc_acquire_back_slot(&fDpuZc, &slot) == GDPU_FLIP_OK &&
            slot < GDPU_ZC_SLOT_COUNT && fDpuSlotVa[slot] != 0) {
            if (slotOut) *slotOut = slot;
            if (zeroCopyOut) *zeroCopyOut = true;
            return fDpuSlotVa[slot];
        }
    }
    if (fDpuSlotVa[0] != 0) {
        fPixels = fDpuSlotVa[0];
        return fDpuSlotVa[0];
    }
    return fPixels;
}

/* Called with fCaptureLock held after presenting enabled layers into slot. */
void AppleCLCD::flushFrame(unsigned slot, bool zeroCopy, bool drew)
{
    if (!zeroCopy) {
#ifdef GIULIA_SCREEN_FRAMEBUFFER_INC
        giulia_screen_composite_overlay_locked(fPixels);
#endif
        return;
    }
    if (!drew) {
        gdpu_zc_abort_back_slot(&fDpuZc, slot);
#ifdef GIULIA_SCREEN_FRAMEBUFFER_INC
        giulia_screen_composite_overlay_locked(fPixels);
#endif
        return;
    }
#ifdef GIULIA_SCREEN_FRAMEBUFFER_INC
    if (slot < GDPU_ZC_SLOT_COUNT && fDpuSlotVa[slot] != 0) {
        giulia_screen_composite_overlay_locked(fDpuSlotVa[slot]);
    }
#endif
    const struct gdpu_io dpu_io = { this, giulia_dpu_ensure_space, giulia_dpu_read,
        giulia_dpu_write, giulia_dpu_sleep_ms, giulia_dpu_now_us };
    const struct gdpu_flip_ops flip_ops = { &dpu_io, this, giulia_dpu_delay_us,
        giulia_dpu_clean_slot };
    int rc = gdpu_flip_slot(&fDpuZc, &flip_ops, slot);
    if (rc == GDPU_FLIP_OK && slot < GDPU_ZC_SLOT_COUNT && fDpuSlotVa[slot] != 0) {
        fPixels = fDpuSlotVa[slot];
        return;
    }
    if (fDpuSlotVa[0] != 0) {
        if (slot != 0u && slot < GDPU_ZC_SLOT_COUNT && fDpuSlotVa[slot] != 0) {
            gd_stream_copy((void *)fDpuSlotVa[0], (const void *)fDpuSlotVa[slot],
                (size_t)GDPU_ZC_FRAME_BYTES);
            if (fComp != NULL) gcomp_sync_slot_from(fComp, 0u, slot);
        } else if (fComp != NULL) {
            gcomp_invalidate_slot(fComp, 0u);
        }
        fPixels = fDpuSlotVa[0];
#ifdef GIULIA_SCREEN_FRAMEBUFFER_INC
        giulia_screen_composite_overlay_locked(fPixels);
#endif
    } else if (fComp != NULL) {
        gcomp_invalidate_all(fComp);
    }
    IOLog("GIULIA DPU ZC: fallback to slot0 rc=%d flips=%llu fallbacks=%llu active_slot=%u sspp_pa=%#x\n",
        rc, (unsigned long long)fDpuZc.flips, (unsigned long long)fDpuZc.fallbacks,
        fDpuZc.active_slot, fDpuZc.active_sspp_pa);
}

int AppleCLCD::dpuFlipTest()
{
    if (fDisplayPowerLock == NULL || fCaptureLock == NULL) {
        IOLog("GIULIA DPU FLIP: unavailable reason=lock-not-ready\n");
        return 0;
    }
    IOLockLock(fDisplayPowerLock);
    IOLockLock(fCaptureLock);
    if (!fDpuZc.opt_in) {
        uint64_t flips = fDpuZc.flips, fallbacks = fDpuZc.fallbacks;
        unsigned active = fDpuZc.active_slot;
        uint32_t sspp_pa = fDpuZc.active_sspp_pa ? fDpuZc.active_sspp_pa : GDPU_SPLASH_PHYS;
        IOLockUnlock(fCaptureLock);
        IOLockUnlock(fDisplayPowerLock);
        IOLog("GIULIA DPU FLIP: opt_in=0 ready=0 rc=%d flips=%llu fallbacks=%llu active_slot=%u sspp_pa=%#x (requires giulia_dpu_zerocopy=1)\n",
            GDPU_FLIP_DISABLED, (unsigned long long)flips, (unsigned long long)fallbacks,
            active, sspp_pa);
        return 0;
    }
    if (fDisplayPowerOff) {
        uint64_t flips = fDpuZc.flips, fallbacks = fDpuZc.fallbacks;
        unsigned active = fDpuZc.active_slot;
        uint32_t sspp_pa = fDpuZc.active_sspp_pa;
        IOLockUnlock(fCaptureLock);
        IOLockUnlock(fDisplayPowerLock);
        IOLog("GIULIA DPU FLIP: opt_in=1 rejected=panel-off flips=%llu fallbacks=%llu active_slot=%u sspp_pa=%#x\n",
            (unsigned long long)flips, (unsigned long long)fallbacks, active, sspp_pa);
        return 0;
    }
    if (!fDpuZc.ready || fDpuZc.fallback_active) {
        uint64_t flips = fDpuZc.flips, fallbacks = fDpuZc.fallbacks;
        unsigned active = fDpuZc.active_slot, reason = fDpuZc.fallback_reason;
        uint32_t sspp_pa = fDpuZc.active_sspp_pa;
        IOLockUnlock(fCaptureLock);
        IOLockUnlock(fDisplayPowerLock);
        IOLog("GIULIA DPU FLIP: opt_in=1 ready=0 fallback=1 reason=%u flips=%llu fallbacks=%llu active_slot=%u sspp_pa=%#x\n",
            reason, (unsigned long long)flips, (unsigned long long)fallbacks, active, sspp_pa);
        return 0;
    }

    unsigned from_slot = fDpuZc.active_slot;
    unsigned next_slot = 0u;
    int rc = gdpu_zc_acquire_back_slot(&fDpuZc, &next_slot);
    if (rc == GDPU_FLIP_OK && next_slot < GDPU_ZC_SLOT_COUNT && fDpuSlotVa[next_slot] != 0) {
        if (fPixels != 0 && fDpuSlotVa[next_slot] != fPixels) {
            gd_stream_copy((void *)fDpuSlotVa[next_slot], (const void *)fPixels,
                (size_t)GDPU_ZC_FRAME_BYTES);
            if (fComp != NULL) gcomp_sync_slot_from(fComp, next_slot, from_slot);
        }
        const struct gdpu_io dpu_io = { this, giulia_dpu_ensure_space, giulia_dpu_read,
            giulia_dpu_write, giulia_dpu_sleep_ms, giulia_dpu_now_us };
        const struct gdpu_flip_ops flip_ops = { &dpu_io, this, giulia_dpu_delay_us,
            giulia_dpu_clean_slot };
        rc = gdpu_flip_slot(&fDpuZc, &flip_ops, next_slot);
        if (rc == GDPU_FLIP_OK) {
            fPixels = fDpuSlotVa[next_slot];
        } else if (fDpuSlotVa[0] != 0) {
            fPixels = fDpuSlotVa[0];
        }
    } else if (rc == GDPU_FLIP_OK) {
        gdpu_zc_abort_back_slot(&fDpuZc, next_slot);
        rc = GDPU_FLIP_IO_ERROR;
    }

    uint64_t flips = fDpuZc.flips, fallbacks = fDpuZc.fallbacks, kicks = fDpuZc.start_kicks;
    unsigned ready = fDpuZc.ready, active = fDpuZc.active_slot, need_start = fDpuZc.need_start;
    unsigned ctl_idx = fDpuZc.ctl_index;
    uint32_t sspp_pa = fDpuZc.active_sspp_pa;
    uint32_t pipes = fDpuZc.pipe_mask, flush_m = fDpuZc.flush_mask;
    bool fb_active = (fDpuZc.fallback_active != 0u);
    IOLockUnlock(fCaptureLock);

    setProperty("GiuliaDpuZeroCopyReady", ready != 0u && !fb_active);
    setProperty("GiuliaDpuZeroCopyFallback", fb_active);
    IOLockUnlock(fDisplayPowerLock);

    IOLog("GIULIA DPU FLIP: opt_in=1 ready=%u rc=%d from_slot=%u active_slot=%u sspp_pa=%#x flips=%llu fallbacks=%llu start_kicks=%llu need_start=%u ctl=%u pipes=%#x flush=%#x\n",
        ready, rc, from_slot, active, sspp_pa,
        (unsigned long long)flips, (unsigned long long)fallbacks,
        (unsigned long long)kicks, need_start, ctl_idx, pipes, flush_m);
    return rc == GDPU_FLIP_OK ? 1 : 0;
}

void AppleCLCD::updateVsyncHz(unsigned hz)
{
    if (hz < 15u || hz > 120u || fLock == NULL) return;
    uint64_t ticks = 0ULL;
    nanoseconds_to_absolutetime(1000000000ULL / hz, &ticks);
    IOLockLock(fLock);
    fVsyncHz = (uint32_t)hz;
    fVsyncUS = 1000000u / (uint32_t)hz;
    fVsyncTicks = ticks;
    fVsyncNext = 0ULL;
    IOLockUnlock(fLock);
    publishCapabilities();
    wakeVsyncFast();
}

int AppleCLCD::dpuStatus()
{
    if (fDisplayPowerLock == NULL) {
        IOLog("GIULIA DPU: unavailable reason=lock-not-ready\n");
        return 0;
    }
    struct gdpu_telemetry t;
    struct gdpu_zc_state zc_snap;
    struct gcomp_stats comp_snap;
    gdpu_zero(&zc_snap, (unsigned)sizeof(zc_snap));
    gdpu_zero(&comp_snap, (unsigned)sizeof(comp_snap));
    IOLockLock(fDisplayPowerLock);
    if (fCaptureLock != NULL) {
        IOLockLock(fCaptureLock);
        zc_snap = fDpuZc;
        if (fComp != NULL) comp_snap = fComp->stats;
        IOLockUnlock(fCaptureLock);
    }
    const struct gdpu_io dpu_io = { this, giulia_dpu_ensure_space, giulia_dpu_read,
        giulia_dpu_write, giulia_dpu_sleep_ms, giulia_dpu_now_us };
    (void)gdpu_read_telemetry(&dpu_io, &t);
    IOLockUnlock(fDisplayPowerLock);

    const struct gdpu_clock_status *c = &t.clocks;
    IOLog("GIULIA DPU: clocks gcc_ok=%u gcc_disp_ahb=%#x gcc_qmip=%#x gcc_axi=%#x gcc_xo=%#x dispcc_probed=%u mdss_gdsc=%#x(on=%u) int2_gdsc=%#x(on=%u) mdp_clk=%#x(ok=%u) ahb_clk=%#x(ok=%u) vsync_clk=%#x(ok=%u) ahb1_clk=%#x non_gdsc=%#x mdss_safe=%u\n",
        c->gcc_ahb_ok, c->gcc_disp_ahb, c->gcc_qmip_ahb, c->gcc_hf_axi, c->gcc_disp_xo,
        c->dispcc_probed, c->mdss_gdsc, c->gdsc_on, c->mdss_int2_gdsc, c->int2_gdsc_on,
        c->mdp_clk, c->mdp_ok, c->ahb_clk, c->ahb_ok, c->vsync_clk, c->vsync_ok,
        c->ahb1_clk, c->non_gdsc_ahb, c->mdss_safe);
    if (!t.mdss_probed) {
        IOLog("GIULIA DPU: mdss_probed=0 reason=clocks-gated-or-unmapped read_only=1\n");
        return 1;
    }
    if (t.mdss_io_err) {
        IOLog("GIULIA DPU: mdss_probed=1 io_error=1 mdss_ver=%#x mdp_rev=%#x\n",
            t.mdss_hw_ver, t.mdp_hw_rev);
        return 1;
    }
    IOLog("GIULIA DPU: rev mdss=%#x mdp=%#x dsi_ctl=%d active_ctls=%u active_sspps=%u splash_mask=%#x scanout_pa=%#x\n",
        t.mdss_hw_ver, t.mdp_hw_rev, t.dsi_ctl_found ? (int)t.dsi_ctl_index : -1,
        t.active_ctl_count, t.active_sspp_count, t.splash_pipe_mask, t.primary_scanout_pa);
    for (unsigned i = 0u; i < t.active_ctl_count; i++) {
        const struct gdpu_ctl_info *ci = &t.ctls[i];
        IOLog("GIULIA DPU: ctl%u layer0=%#x top=%#x flush=%#x start=%#x intf=%#x fetch=%#x\n",
            ci->index, ci->layer0, ci->top, ci->flush, ci->start, ci->intf_active, ci->fetch_active);
    }
    for (unsigned i = 0u; i < t.active_sspp_count; i++) {
        const struct gdpu_sspp_info *si = &t.sspps[i];
        IOLog("GIULIA DPU: sspp=%s src=%#x xy=%#x out=%#x oxy=%#x addr=%#x stride=%#x fmt=%#x splash=%u\n",
            gdpu_sspp_name(si->index), si->src_size, si->src_xy, si->out_size, si->out_xy,
            si->src0_addr, si->ystride0, si->format, si->hits_splash);
    }
    IOLog("GIULIA DPU: intf1 timing_en=%#x te_en=%#x vsync=%#x ar=%#x frame=%u->%u(+%u) line=%u->%u elapsed_us=%llu measured_hz=%u.%u sw_vsync_hz=%u\n",
        t.intf1_timing_en, t.intf1_te_en, t.intf1_vsync_cfg, t.intf1_ar_cfg,
        t.intf1_frame0, t.intf1_frame1, t.intf1_frame_delta,
        t.intf1_line0, t.intf1_line1, (unsigned long long)t.sample_elapsed_us,
        t.measured_hz_x10 / 10u, t.measured_hz_x10 % 10u, fVsyncHz);
    IOLog("GIULIA DPU: zerocopy opt_in=%u ready=%u fallback=%u active_slot=%u sspp_pa=%#x flips=%llu fallbacks=%llu\n",
        zc_snap.opt_in, zc_snap.ready, zc_snap.fallback_active, zc_snap.active_slot,
        zc_snap.active_sspp_pa ? zc_snap.active_sspp_pa : GDPU_SPLASH_PHYS,
        (unsigned long long)zc_snap.flips, (unsigned long long)zc_snap.fallbacks);
    IOLog("GIULIA DPU: compositor layers_composited=%llu yuv_frames=%llu w30r_frames=%llu dirty_skips=%llu full_blits=%llu partial_blits=%llu\n",
        (unsigned long long)comp_snap.layers_composited,
        (unsigned long long)comp_snap.yuv_frames,
        (unsigned long long)comp_snap.w30r_frames,
        (unsigned long long)comp_snap.dirty_skips,
        (unsigned long long)comp_snap.full_blits,
        (unsigned long long)comp_snap.partial_blits);
    return 1;
}

int AppleCLCD::setBrightnessPct(unsigned percent)
{
    if (percent > 100u) {
        IOLog("GIULIA DISPLAY: brightness rejected=out-of-range range=0..100\n");
        return 0;
    }
    uint32_t dbv = gdpu_aa577_pct_to_dbv(percent);
    unsigned vblank = 0u;
    int err = applyBrightnessDbv(dbv, &vblank);
    AppleARMBacklight *svc = NULL;
    if (err == GDP_OK && fBacklightLock != NULL) {
        IOLockLock(fBacklightLock);
        if (dbv > 0u) fBacklightDbv = dbv;
        fBacklightAppliedDbv = dbv;
        fBacklightRequests++;
        svc = fBacklightService;
        IOLockUnlock(fBacklightLock);
        if (svc != NULL && dbv > 0u) {
            svc->publishParameters(dbv, gdpu_dbv_to_millinits(dbv));
        }
    }
    IOLog("GIULIA DISPLAY: brightness pct=%u dbv=%u (%#x) max=%#x vblank=%u off=%u error=%d\n",
        percent, dbv, dbv, GDPU_AA577_DBV_MAX, vblank, fDisplayPowerOff ? 1u : 0u, err);
    return err == GDP_OK ? 1 : 0;
}

int AppleCLCD::setPanelHz(unsigned hz)
{
    if (hz != 60u && hz != 120u) {
        IOLog("GIULIA DISPLAY: hz rejected=invalid-rate allowed=60,120\n");
        return 0;
    }
    if (!fDisplayHzAllowed) {
        int dbg = 0;
        if (!PE_parse_boot_argn("giulia_debug", &dbg, sizeof(dbg)) || dbg != 1) {
            IOLog("GIULIA DISPLAY: hz disabled; requires giulia_debug=1 or giulia_display_hz=1\n");
            return 0;
        }
    }
    if (fDisplayPowerLock == NULL || fCaptureLock == NULL) {
        IOLog("GIULIA DISPLAY: hz unavailable reason=lock-not-ready\n");
        return 0;
    }
    struct gdpu_hz_result res;
    int err = GDP_IO;
    IOLockLock(fDisplayPowerLock);
    IOLockLock(fCaptureLock);
    if (fDisplayPowerOff) {
        IOLockUnlock(fCaptureLock);
        IOLockUnlock(fDisplayPowerLock);
        IOLog("GIULIA DISPLAY: hz rejected=panel-off target=%u\n", hz);
        return 0;
    }
    if (!fDisplayRegisters) fDisplayRegisters = ml_io_map(0x0ae94000, 0x4000);
    if (fDisplayRegisters) {
        const struct gdp_io dsi_io = { (void *)fDisplayRegisters, giulia_panel_read,
            giulia_panel_write, giulia_panel_delay };
        const struct gdpu_io dpu_io = { this, giulia_dpu_ensure_space, giulia_dpu_read,
            giulia_dpu_write, giulia_dpu_sleep_ms, giulia_dpu_now_us };
        err = gdpu_aa577_set_hz(&dsi_io, &fDisplayPower, &dpu_io, hz, &res);
    } else {
        gdpu_zero(&res, (unsigned)sizeof(res));
        res.error = GDP_IO;
        res.requested_hz = hz;
    }
    IOLockUnlock(fCaptureLock);
    IOLockUnlock(fDisplayPowerLock);

    if (err == GDP_OK && !res.reverted) {
        updateVsyncHz(hz);
    }
    IOLog("GIULIA DISPLAY: hz target=%u error=%d mdss_safe=%u ar_paused=%u vsync_upd=%u reverted=%u before=%u.%uHz(%u) after=%u.%uHz(%u) vsync=%#x->%#x ar=%#x failed_step=%u\n",
        hz, err, res.mdss_safe, res.ar_paused, res.vsync_updated, res.reverted,
        res.before_hz_x10 / 10u, res.before_hz_x10 % 10u, res.before_delta,
        res.after_hz_x10 / 10u, res.after_hz_x10 % 10u, res.after_delta,
        res.vsync_before, res.vsync_after, res.ar_cfg, res.failed_step);
    return (err == GDP_OK && !res.reverted) ? 1 : 0;
}

extern "C" int giulia_display_dpu_status(void)
{
    AppleCLCD *fb = __atomic_load_n(&giulia_display_ctrl_fb, __ATOMIC_ACQUIRE);
    if (fb == NULL) {
        IOLog("GIULIA DPU: unavailable reason=framebuffer-not-started\n");
        return 0;
    }
    return fb->dpuStatus();
}

extern "C" int giulia_display_dpu_flip(void)
{
    AppleCLCD *fb = __atomic_load_n(&giulia_display_ctrl_fb, __ATOMIC_ACQUIRE);
    if (fb == NULL) {
        IOLog("GIULIA DPU FLIP: unavailable reason=framebuffer-not-started\n");
        return 0;
    }
    return fb->dpuFlipTest();
}

extern "C" int giulia_display_set_brightness_pct(unsigned percent)
{
    AppleCLCD *fb = __atomic_load_n(&giulia_display_ctrl_fb, __ATOMIC_ACQUIRE);
    if (fb == NULL) {
        IOLog("GIULIA DISPLAY: brightness unavailable reason=framebuffer-not-started\n");
        return 0;
    }
    return fb->setBrightnessPct(percent);
}

extern "C" int giulia_display_set_hz(unsigned hz)
{
    AppleCLCD *fb = __atomic_load_n(&giulia_display_ctrl_fb, __ATOMIC_ACQUIRE);
    if (fb == NULL) {
        IOLog("GIULIA DISPLAY: hz unavailable reason=framebuffer-not-started\n");
        return 0;
    }
    return fb->setPanelHz(hz);
}
