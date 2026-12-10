"""Generate the native-panel presentation patch against the applied GUI series."""
from ios16_sources import kernel_source
import difflib
from pathlib import Path
import subprocess
import tempfile


def native_display_patch(profile: Path, repository: Path):
    targets = ('iokit/Kernel/arm/SweetFramebuffer.cpp',
               'iokit/Kernel/arm/hid/SweetHID.cpp')
    with tempfile.TemporaryDirectory(prefix='giulia-display-') as temp:
        work = Path(temp)
        subprocess.run(['git', '-C', temp, 'init', '-q'], check=True)
        for patch in sorted(profile.glob('*.patch')):
            if int(patch.name[:4]) >= 75:
                continue
            subprocess.run(['git', '-C', temp, 'apply', '--whitespace=nowarn',
                            *['--include=' + p for p in targets], str(patch.resolve())],
                           check=True, capture_output=True)
        old = [(work / p).read_text(errors='surrogateescape') for p in targets]
    fb, hid = old

    def replace(text, before, after):
        if text.count(before) != 1:
            raise ValueError('Display source drift: ' + repr(before[:100]))
        return text.replace(before, after)

    fb = replace(fb, '#include "SweetSurface.h"',
                 '#include "SweetSurface.h"\n#include "giulia_display.h"')
    fb = replace(fb, '#include <kern/clock.h>\n',
                 '#include <kern/clock.h>\n'
                 '#include <kern/thread.h>\n'
                 '#include <libkern/c++/OSBoolean.h>\n'
                 '#include <libkern/c++/OSDictionary.h>\n'
                 '#include <libkern/c++/OSNumber.h>\n')
    fb = replace(fb, '\tkSweetFBGetDotPitch             = 28,\n',
                 '\tkSweetFBGetDotPitch             = 28,\n'
                 '\tkSweetFBGetDisplayArea          = 29,\n')
    fb = replace(fb, '#define SWEET_FB_FORMAT_BGRA            0x42475241\n',
                 '#define SWEET_FB_FORMAT_BGRA            0x42475241\n'
                 '#define GIULIA_FB_MAX_THREADS           4u\n'
                 '#define GIULIA_FB_DARK_VSYNC_US         2000000u\n'
                 '#define GIULIA_FB_WAKE_VSYNC_US         1000u\n\n'
                 'struct GiuliaStripeJob {\n'
                 '\tconst struct gd_plan *plan;\n'
                 '\tvoid *panel;\n'
                 '};\n')
    fb = replace(fb, '\tint32_t       fOffX, fOffY; /* logical origin relative to the panel */\n', '')
    fb = replace(fb, '\tIOLock       *fLock;            /* swaps and client list */\n',
                 '\tIOLock       *fLock;            /* swaps and client list */\n'
                 '\tIOLock       *fCaptureLock;     /* panel writes and USB snapshots */\n')
    fb = replace(fb, '\tuint8_t       fPending[SWEET_FB_SWAP_REC_SIZE];     /* latest swap, not yet shown */\n',
                 '\tuint8_t       fPending[SWEET_FB_SWAP_REC_SIZE];     /* latest swap, not yet shown */\n'
                 '\tuint8_t       fPresenting[SWEET_FB_SWAP_REC_SIZE];  /* pre-allocated workloop present buffer */\n')
    fb = replace(fb, '\tuint32_t      fFlushTicks;    /* vsync ticks between panel copies */\n',
                 '\tuint32_t      fFlushTicks;    /* vsync ticks between panel copies */\n'
                 '\tuint32_t      fVsyncUS;       /* vsync timer interval in microseconds */\n'
                 '\tuint32_t      fVsyncHz;       /* active refresh rate (15..120 Hz) */\n'
                 '\tuint64_t      fVsyncTicks;    /* absolute ticks per active refresh */\n'
                 '\tuint64_t      fVsyncNext;     /* drift-free next active deadline */\n'
                 '\tbool          fDarkStandby;   /* 0.5 Hz dark VSync while panel is off */\n'
                 '\tbool          fPresentQueued; /* frame ready in fPresenting for worker */\n'
                 '\tbool          fPresentAsync;  /* dedicated presenter thread running */\n'
                 '\tstruct gd_plan *fPlan;        /* heap-allocated reusable scaling LUT */\n'
                 '\tuint32_t     *fStripeLines;   /* per-worker GD_WIDTH line buffers */\n'
                 '\tIOLock       *fStripeLock;\n'
                 '\tconst struct GiuliaStripeJob *fStripeJob;\n'
                 '\tuint64_t      fStripeGen;\n'
                 '\tuint32_t      fStripeThreads, fStripeStarted, fStripeBusy;\n'
                 '\tstatic void   presenterMain(void *self, wait_result_t result);\n'
                 '\tstatic void   stripeHelperMain(void *self, wait_result_t result);\n'
                 '\tvoid          presentLoop();\n'
                 '\tvoid          stripeHelperLoop();\n'
                 '\tvoid          presentPlan(const struct gd_plan *plan);\n'
                 '\tvoid          presentPlanTo(const struct gd_plan *plan, void *target);\n'
                 '\tvoid          publishCapabilities();\n'
                 '\tvoid          wakeVsyncFast();\n')
    fb = replace(fb, 'OSDefineMetaClassAndStructors(AppleCLCD, IOMobileFramebuffer);\n',
                 'OSDefineMetaClassAndStructors(AppleCLCD, IOMobileFramebuffer);\n\n'
                 '#include "giulia_screen_framebuffer.inc"\n\n'
                 'static void\n'
                 'giulia_dict_num(OSDictionary *dict, const char *key, uint64_t val, unsigned bits)\n'
                 '{\n'
                 '\tOSNumber *n = OSNumber::withNumber(val, bits);\n'
                 '\tif (n != NULL) {\n'
                 '\t\tdict->setObject(key, n);\n'
                 '\t\tn->release();\n'
                 '\t}\n'
                 '}\n\n'
                 'void\n'
                 'AppleCLCD::publishCapabilities()\n'
                 '{\n'
                 '\tsetProperty("GiuliaRefreshHz", fVsyncHz, 32);\n'
                 '\tsetProperty("GiuliaStripeThreads", fStripeThreads, 32);\n'
                 '\tOSDictionary *refresh = OSDictionary::withCapacity(6);\n'
                 '\tif (refresh != NULL) {\n'
                 '\t\tuint64_t interval = (1ULL << 32) / fVsyncHz;\n'
                 '\t\tgiulia_dict_num(refresh, "displayMinRefreshInterval", interval, 32);\n'
                 '\t\tgiulia_dict_num(refresh, "displayMaxRefreshInterval", interval, 32);\n'
                 '\t\tgiulia_dict_num(refresh, "displayMinRefreshIntervalMachTime", fVsyncTicks, 64);\n'
                 '\t\tgiulia_dict_num(refresh, "displayMaxRefreshIntervalMachTime", fVsyncTicks, 64);\n'
                 '\t\tgiulia_dict_num(refresh, "displayRefreshStep", 0, 32);\n'
                 '\t\tgiulia_dict_num(refresh, "displayRefreshStepMachTime", 0, 64);\n'
                 '\t\tsetProperty("IOMFBDisplayRefresh", refresh);\n'
                 '\t\trefresh->release();\n'
                 '\t}\n'
                 '\tuint32_t hw_layers = 1;\n'
                 '\tPE_parse_boot_argn("sweetfb_hw_layers", &hw_layers, sizeof(hw_layers));\n'
                 '\tif (hw_layers <= 1) {\n'
                 '\t\tOSDictionary *layers = OSDictionary::withCapacity(1);\n'
                 '\t\tif (layers != NULL) {\n'
                 '\t\t\tgiulia_dict_num(layers, "MaxNumLayers", 1, 32);\n'
                 '\t\t\tsetProperty("IOMFBNumLayers", layers);\n'
                 '\t\t\tlayers->release();\n'
                 '\t\t}\n'
                 '\t\tsetProperty("IOMFBRGBMultiPlaneSupportKey", kOSBooleanFalse);\n'
                 '\t\tsetProperty("IOMFBYUVSupportKey", kOSBooleanFalse);\n'
                 '\t}\n'
                 '}\n\n'
                 'void\n'
                 'AppleCLCD::wakeVsyncFast()\n'
                 '{\n'
                 '\tfVsyncNext = 0;\n'
                 '\tif (fVsync != NULL) {\n'
                 '\t\tfVsync->setTimeoutUS(GIULIA_FB_WAKE_VSYNC_US);\n'
                 '\t}\n'
                 '}\n\n'
                 'void\n'
                 'AppleCLCD::presenterMain(void *self, wait_result_t result __unused)\n'
                 '{\n'
                 '\t((AppleCLCD *)self)->presentLoop();\n'
                 '}\n\n'
                 'void\n'
                 'AppleCLCD::presentLoop()\n'
                 '{\n'
                 '\tuint8_t *local = (uint8_t *)IOMallocData(SWEET_FB_SWAP_REC_SIZE);\n'
                 '\tif (local == NULL) {\n'
                 '\t\tIOLockLock(fLock);\n'
                 '\t\tfPresentAsync = false;\n'
                 '\t\tIOLockUnlock(fLock);\n'
                 '\t\treturn;\n'
                 '\t}\n'
                 '\tfor (;;) {\n'
                 '\t\tIOLockLock(fLock);\n'
                 '\t\twhile (!fPresentQueued) {\n'
                 '\t\t\tIOLockSleep(fLock, &fPresentQueued, THREAD_UNINT);\n'
                 '\t\t}\n'
                 '\t\tmemcpy(local, fPresenting, SWEET_FB_SWAP_REC_SIZE);\n'
                 '\t\tfPresentQueued = false;\n'
                 '\t\tIOLockUnlock(fLock);\n'
                 '\t\tpresent(local);\n'
                 '\t}\n'
                 '}\n\n'
                 'void\n'
                 'AppleCLCD::stripeHelperMain(void *self, wait_result_t result __unused)\n'
                 '{\n'
                 '\t((AppleCLCD *)self)->stripeHelperLoop();\n'
                 '}\n\n'
                 'void\n'
                 'AppleCLCD::stripeHelperLoop()\n'
                 '{\n'
                 '\tIOLockLock(fStripeLock);\n'
                 '\tuint32_t idx = fStripeStarted++;\n'
                 '\tIOLockUnlock(fStripeLock);\n'
                 '\tuint64_t seen = 0;\n'
                 '\tuint32_t *line = fStripeLines + (size_t)(idx + 1u) * GD_WIDTH;\n'
                 '\tfor (;;) {\n'
                 '\t\tIOLockLock(fStripeLock);\n'
                 '\t\twhile (fStripeGen == seen) {\n'
                 '\t\t\tIOLockSleep(fStripeLock, &fStripeGen, THREAD_UNINT);\n'
                 '\t\t}\n'
                 '\t\tseen = fStripeGen;\n'
                 '\t\tconst struct GiuliaStripeJob *job = fStripeJob;\n'
                 '\t\tuint32_t threads = fStripeThreads;\n'
                 '\t\tIOLockUnlock(fStripeLock);\n'
                 '\t\tif (job != NULL && job->plan != NULL && threads > 1u) {\n'
                 '\t\t\tuint32_t rows = job->plan->y1 - job->plan->y0;\n'
                 '\t\t\tunsigned ys = job->plan->y0 + (unsigned)((uint64_t)rows * (idx + 1u) / threads);\n'
                 '\t\t\tunsigned ye = (idx + 2u == threads) ? job->plan->y1 :\n'
                 '\t\t\t    job->plan->y0 + (unsigned)((uint64_t)rows * (idx + 2u) / threads);\n'
                 '\t\t\tgd_present_stripe(job->plan, job->panel, ys, ye, line);\n'
                 '\t\t}\n'
                 '\t\tIOLockLock(fStripeLock);\n'
                 '\t\tif (fStripeBusy > 0u && --fStripeBusy == 0u) {\n'
                 '\t\t\tIOLockWakeup(fStripeLock, &fStripeBusy, true);\n'
                 '\t\t}\n'
                 '\t\tIOLockUnlock(fStripeLock);\n'
                 '\t}\n'
                 '}\n\n'
                 'extern "C" void giulia_cpufreq_boost(void);\n\n'
                 'void\n'
                 'AppleCLCD::presentPlanTo(const struct gd_plan *plan, void *target)\n'
                 '{\n'
                 '\tif (target == NULL) return;\n'
                 '\tuint32_t rows = plan->y1 - plan->y0;\n'
                 '\tif (fStripeThreads <= 1u || rows < 64u || fStripeLock == NULL ||\n'
                 '\t    __atomic_load_n(&fStripeStarted, __ATOMIC_ACQUIRE) + 1u < fStripeThreads) {\n'
                 '\t\tgd_present_stripe(plan, target, plan->y0, plan->y1, fStripeLines);\n'
                 '\t\treturn;\n'
                 '\t}\n'
                 '\tstruct GiuliaStripeJob job = { plan, target };\n'
                 '\tIOLockLock(fStripeLock);\n'
                 '\tfStripeJob = &job;\n'
                 '\tfStripeBusy = fStripeThreads - 1u;\n'
                 '\tfStripeGen++;\n'
                 '\tIOLockWakeup(fStripeLock, &fStripeGen, false);\n'
                 '\tIOLockUnlock(fStripeLock);\n'
                 '\tunsigned y1 = plan->y0 + (unsigned)((uint64_t)rows / fStripeThreads);\n'
                 '\tgd_present_stripe(plan, target, plan->y0, y1, fStripeLines);\n'
                 '\tIOLockLock(fStripeLock);\n'
                 '\twhile (fStripeBusy != 0u) {\n'
                 '\t\tIOLockSleep(fStripeLock, &fStripeBusy, THREAD_UNINT);\n'
                 '\t}\n'
                 '\tIOLockUnlock(fStripeLock);\n'
                 '}\n\n'
                 'void\n'
                 'AppleCLCD::presentPlan(const struct gd_plan *plan)\n'
                 '{\n'
                 '\tpresentPlanTo(plan, (void *)fPixels);\n'
                 '}\n')
    fb = replace(fb, '\t/* Known UIKit layout, centered 1:1 inside the guarded Ace 5 panel. */\n'
                 '\tfOffX = (VERMEER_LOGICAL_W - (int32_t)fWidth) / 2;\n'
                 '\tfOffY = (VERMEER_LOGICAL_H - (int32_t)fHeight) / 2;\n',
                 '\tsetProperty("GiuliaNativeWidth", GD_WIDTH, 32);\n'
                 '\tsetProperty("GiuliaNativeHeight", GD_HEIGHT, 32);\n'
                 '\tsetProperty("GiuliaPresentation", "full-panel");\n')
    fb = replace(fb, 'logical canvas 1125x2436 centered in 1264x2780',
                 'native panel 1264x2780 full coverage; UIKit canvas 1125x2436')
    fb = replace(fb, '/* Clear the border once; all writes stay inside the guarded reservation. */',
                 '/* Clear stale console pixels before the first full-panel frame. */')
    fb = replace(fb, '\tuint32_t hz = 10;\n'
                 '\tPE_parse_boot_argn("sweetfb_hz", &hz, sizeof(hz));\n'
                 '\tfFlushTicks = (hz == 0 || hz >= 60) ? 1 : 60 / hz;\n'
                 '\tfVsync->setTimeoutUS(SWEET_FB_VSYNC_US);\n',
                 '\tuint32_t hz = 10;\n'
                 '\tPE_parse_boot_argn("sweetfb_hz", &hz, sizeof(hz));\n'
                 '\tfVsyncHz = (hz >= 15 && hz <= 120) ? hz : 60u;\n'
                 '\tfVsyncUS = (hz >= 15 && hz <= 120) ? (1000000u / hz) : SWEET_FB_VSYNC_US;\n'
                 '\tfFlushTicks = (hz == 0 || hz >= 15) ? 1 : 60 / hz;\n'
                 '\tnanoseconds_to_absolutetime(1000000000ULL / fVsyncHz, &fVsyncTicks);\n'
                 '\tfVsyncNext = 0;\n'
                 '\tfDarkStandby = false;\n'
                 '\tfPresentQueued = false;\n'
                 '\tfPresentAsync = false;\n'
                 '\tfPlan = (struct gd_plan *)IOMallocZeroData(sizeof(struct gd_plan));\n'
                 '\tfStripeLines = (uint32_t *)IOMallocData(sizeof(uint32_t) * GD_WIDTH * GIULIA_FB_MAX_THREADS);\n'
                 '\tfStripeLock = IOLockAlloc();\n'
                 '\tfStripeJob = NULL;\n'
                 '\tfStripeGen = 0;\n'
                 '\tfStripeStarted = 0;\n'
                 '\tfStripeBusy = 0;\n'
                 '\tuint32_t boot_cpus = 1, req_threads = 0;\n'
                 '\tPE_parse_boot_argn("cpus", &boot_cpus, sizeof(boot_cpus));\n'
                 '\tuint32_t want_threads = 1;\n'
                 '\tif (PE_parse_boot_argn("sweetfb_threads", &req_threads, sizeof(req_threads)) && req_threads >= 1) {\n'
                 '\t\twant_threads = req_threads > GIULIA_FB_MAX_THREADS ? GIULIA_FB_MAX_THREADS : req_threads;\n'
                 '\t} else {\n'
                 '\t\twant_threads = boot_cpus >= 4 ? GIULIA_FB_MAX_THREADS : (boot_cpus >= 2 ? 2u : 1u);\n'
                 '\t}\n'
                 '\tif (fPlan == NULL || fStripeLines == NULL || fStripeLock == NULL) {\n'
                 '\t\twant_threads = 1;\n'
                 '\t}\n'
                 '\tfStripeThreads = 1;\n'
                 '\tfCaptureLock = IOLockAlloc();\n'
                 '\tif (fCaptureLock == NULL) {\n'
                 '\t\tIOLog("GIULIA SCREEN: panel capture lock unavailable\\n");\n'
                 '\t\treturn false;\n\t}\n'
                 '\tthread_t present_thread;\n'
                 '\tif (kernel_thread_start(&AppleCLCD::presenterMain, this, &present_thread) == KERN_SUCCESS) {\n'
                 '\t\tthread_deallocate(present_thread);\n'
                 '\t\tfPresentAsync = true;\n'
                 '\t}\n'
                 '\tuint32_t spawned_helpers = 0;\n'
                 '\tfor (uint32_t ti = 1; ti < want_threads; ti++) {\n'
                 '\t\tthread_t helper;\n'
                 '\t\tif (kernel_thread_start(&AppleCLCD::stripeHelperMain, this, &helper) == KERN_SUCCESS) {\n'
                 '\t\t\tthread_deallocate(helper);\n'
                 '\t\t\tspawned_helpers++;\n'
                 '\t\t} else {\n'
                 '\t\t\tbreak;\n'
                 '\t\t}\n'
                 '\t}\n'
                 '\tif (fStripeLock != NULL) {\n'
                 '\t\tIOLockLock(fStripeLock);\n'
                 '\t\tfStripeThreads = 1u + spawned_helpers;\n'
                 '\t\tIOLockUnlock(fStripeLock);\n'
                 '\t}\n'
                 '\tfVsync->setTimeoutUS(fVsyncUS);\n')
    fb = replace(fb, '\tbool flush = fb->fDirty && (count % fb->fFlushTicks) == 0;\n'
                 '\tuint8_t *rec = NULL;\n'
                 '\tif (flush) {\n'
                 '\t\trec = (uint8_t *)IOMallocData(SWEET_FB_SWAP_REC_SIZE);\n'
                 '\t\tif (rec != NULL) {\n'
                 '\t\t\tmemcpy(rec, fb->fPending, SWEET_FB_SWAP_REC_SIZE);\n'
                 '\t\t\tfb->fDirty = false;\n'
                 '\t\t}\n'
                 '\t}\n'
                 '\tIOLockUnlock(fb->fLock);\n'
                 '\tif (rec != NULL) {\n'
                 '\t\tfb->present(rec);\n'
                 '\t\tIOFreeData(rec, SWEET_FB_SWAP_REC_SIZE);\n'
                 '\t}\n'
                 '\tsender->setTimeoutUS(SWEET_FB_VSYNC_US);\n',
                 '\tbool dark = fb->fDarkStandby;\n'
                 '\tuint64_t vsyncTicks = fb->fVsyncTicks;\n'
                 '\tbool flush = !dark && fb->fDirty && (fb->fFlushTicks <= 1 || (count % fb->fFlushTicks) == 0);\n'
                 '\tbool runSync = false;\n'
                 '\tif (flush) {\n'
                 '\t\tmemcpy(fb->fPresenting, fb->fPending, SWEET_FB_SWAP_REC_SIZE);\n'
                 '\t\tfb->fDirty = false;\n'
                 '\t\tif (fb->fPresentAsync) {\n'
                 '\t\t\tfb->fPresentQueued = true;\n'
                 '\t\t\tIOLockWakeup(fb->fLock, &fb->fPresentQueued, true);\n'
                 '\t\t} else {\n'
                 '\t\t\trunSync = true;\n'
                 '\t\t}\n'
                 '\t}\n'
                 '\tIOLockUnlock(fb->fLock);\n'
                 '\tif (flush) {\n'
                 '\t\tgiulia_cpufreq_boost();\n'
                 '\t}\n'
                 '\tif (dark) {\n'
                 '\t\tfb->fVsyncNext = 0;\n'
                 '\t\tsender->setTimeoutUS(GIULIA_FB_DARK_VSYNC_US);\n'
                 '\t} else {\n'
                 '\t\tuint64_t tnow = mach_absolute_time();\n'
                 '\t\tfb->fVsyncNext += vsyncTicks;\n'
                 '\t\tif (fb->fVsyncNext <= tnow || fb->fVsyncNext > tnow + 2 * vsyncTicks) {\n'
                 '\t\t\tfb->fVsyncNext = tnow + vsyncTicks;\n'
                 '\t\t}\n'
                 '\t\tsender->wakeAtTime(fb->fVsyncNext);\n'
                 '\t}\n'
                 '\tif (runSync) {\n'
                 '\t\tfb->present(fb->fPresenting);\n'
                 '\t}\n')
    fb = replace(fb, '\tregisterService();\n',
                 '\tpublishCapabilities();\n\tgiulia_screen_register(this);\n\tregisterService();\n')
    fb = replace(fb, 'AppleCLCD::present(const uint8_t *rec)\n{\n',
                 'AppleCLCD::present(const uint8_t *rec)\n{\n'
                 '\tif (fCaptureLock == NULL || fPixels == 0) return;\n'
                 '\tIOLockLock(fCaptureLock);\n')
    begin = fb.index('\t\tuintptr_t src = s->kernelAddress();')
    end = fb.index('\t\ts->release();', begin)
    fb = fb[:begin] + '''\t\tuintptr_t address = s->kernelAddress();
\t\tuint32_t bpe = s->bytesPerElement ? s->bytesPerElement : 4;
\t\tint32_t sw = (int32_t)get32(a, 8), sh = (int32_t)get32(a, 12);
\t\tif (sw <= 0 || sh <= 0) { sw = (int32_t)s->width; sh = (int32_t)s->height; }
\t\tif (w <= 0 || h <= 0) { w = sw; h = sh; }
\t\tif (address && bpe == 4 && s->elementWidth == 1 && s->elementHeight == 1 &&
\t\t    s->pixelFormat == SWEET_FB_FORMAT_BGRA && s->memory) {
\t\t\tstruct gd_rect source = { sx, sy, sw, sh }, destination = { dx, dy, w, h };
\t\t\tif (fPlan != NULL && fStripeLines != NULL) {
\t\t\t\tif (gd_present_prepare(fPlan, (void *)fPixels, (size_t)fRowBytes * fHeight,
\t\t\t\t    (const void *)address, s->memory->getLength(), s->offset,
\t\t\t\t    s->width, s->height, s->bytesPerRow, source, destination) && fPlan->valid) {
\t\t\t\t\tpresentPlan(fPlan);
\t\t\t\t}
\t\t\t} else {
\t\t\t\t(void)gd_present((void *)fPixels, (size_t)fRowBytes * fHeight,
\t\t\t\t    (const void *)address, s->memory->getLength(), s->offset,
\t\t\t\t    s->width, s->height, s->bytesPerRow, source, destination);
\t\t\t}
\t\t}
''' + fb[end:]
    fb = replace(fb, '\tuint32_t outCount = 0;\n',
                 '\tuint32_t outCount = 0;\n\tbool wroteStruct = false;\n')
    fb = replace(fb, '\tcase kSweetFBGetDotPitch:\n'
                 '\t\tout[0] = SWEET_FB_DOT_PITCH;\n'
                 '\t\toutCount = 1;\n'
                 '\t\tbreak;\n',
                 '\tcase kSweetFBGetDotPitch:\n'
                 '\t\tout[0] = SWEET_FB_DOT_PITCH;\n'
                 '\t\toutCount = 1;\n'
                 '\t\tbreak;\n'
                 '\tcase kSweetFBGetDisplayArea:\n'
                 '\t\tif (args->structureOutputDescriptor == NULL && args->structureOutput != NULL &&\n'
                 '\t\t    args->structureOutputSize >= 8) {\n'
                 '\t\t\tuint32_t area[2] = { GD_CANVAS_W, GD_CANVAS_H };\n'
                 '\t\t\tmemcpy(args->structureOutput, area, sizeof(area));\n'
                 '\t\t\targs->structureOutputSize = 8;\n'
                 '\t\t\twroteStruct = true;\n'
                 '\t\t}\n'
                 '\t\tbreak;\n')
    fb = replace(fb, '\tif (args->structureOutputDescriptor == NULL && args->structureOutput != NULL) {\n',
                 '\tif (!wroteStruct && args->structureOutputDescriptor == NULL && args->structureOutput != NULL) {\n')
    fb = replace(fb, '\n}\n\nbool\nIOMobileFramebufferUserClient::initWithTask',
                 '\n\tIOLockUnlock(fCaptureLock);\n}\n\nbool\n'
                 'IOMobileFramebufferUserClient::initWithTask')
    fb = fb.replace('/* Copy each enabled layer\'s surface into the panel memory (no scaling). */',
                    '/* Present enabled layers over the native panel using the shared bounded transform. */')
    hid = replace(hid, '\t/* Translate physical panel coordinates into the centered UIKit canvas. */\n'
                  '\tint32_t lx = x - (1264 - 1125) / 2, ly = y - (2780 - 2436) / 2;\n'
                  '\tlx = lx < 0 ? 0 : (lx > 1124 ? 1124 : lx);\n'
                  '\tly = ly < 0 ? 0 : (ly > 2435 ? 2435 : ly);\n'
                  '\tIOFixed nx = (IOFixed)(((int64_t)lx << 16) / 1125);\n'
                  '\tIOFixed ny = (IOFixed)(((int64_t)ly << 16) / 2436);',
                  '\t/* Same full-panel transform as SweetFramebuffer; no centered offset. */\n'
                  '\tIOFixed nx = (IOFixed)gd_touch(x, GD_WIDTH);\n'
                  '\tIOFixed ny = (IOFixed)gd_touch(y, GD_HEIGHT);')
    # The type definitions used by the portable helper have already been
    # included by the existing HID source at this point.
    marker = 'class SweetHIDTouch'
    pos = hid.index(marker)
    hid = hid[:pos] + '#include "../giulia_display.h"\n\n' + hid[pos:]
    hid = replace(hid, '#define SWEET_TOUCH_FINGERS 10',
                  '#define SWEET_TOUCH_FINGERS 11\n'
                  '/*\n'
                  ' * Contacts starting within panel-edge margins (~3.4mm sides/top, ~4.0mm\n'
                  ' * bottom Home bar at 453 PPI) carry kIOHIDDigitizerEventFromEdgeTip for\n'
                  ' * their lifetime so UIKit recognizes Home-bar and edge gestures.\n'
                  ' */\n'
                  '#define GIULIA_TOUCH_EDGE_PX 60\n'
                  '#define GIULIA_TOUCH_BOTTOM_EDGE_PX 72')
    hid = replace(hid, '\tbool fDown[SWEET_TOUCH_FINGERS];\n',
                  '\tbool fDown[SWEET_TOUCH_FINGERS];\n'
                  '\tbool fEdge[SWEET_TOUCH_FINGERS];\n'
                  '\tbool fLogTouch;\n')
    hid = replace(hid,
                  '\t/* The digitizer covers the main display (backboardd maps it 1:1). */\n'
                  '\tsetProperty("DisplayIntegrated", kOSBooleanTrue);\n'
                  '\tsetProperty("SurfaceWidth", (unsigned long long)(68 << 16), 32);\t/* mm, 16.16 */\n'
                  '\tsetProperty("SurfaceHeight", (unsigned long long)(151 << 16), 32);',
                  '\tbzero(fDown, sizeof(fDown));\n'
                  '\tbzero(fEdge, sizeof(fEdge));\n'
                  '\tint touch_log = 0;\n'
                  '\tPE_parse_boot_argn("giulia_touch_log", &touch_log, sizeof(touch_log));\n'
                  '\tfLogTouch = (touch_log == 1);\n'
                  '\t/* The digitizer covers the main display (backboardd maps it 1:1). */\n'
                  '\tsetProperty("DisplayIntegrated", kOSBooleanTrue);\n'
                  '\tsetProperty("SurfaceWidth", (unsigned long long)(71 << 16), 32);\t/* mm, 16.16 */\n'
                  '\tsetProperty("SurfaceHeight", (unsigned long long)(156 << 16), 32);')
    hid = replace(hid, '\tcollection->setIntegerValue(kIOHIDEventFieldDigitizerCollection, TRUE);\n',
                  '\tcollection->setIntegerValue(kIOHIDEventFieldDigitizerCollection, TRUE);\n'
                  '\tif (!was && down) {\n'
                  '\t\tfEdge[finger] = x < GIULIA_TOUCH_EDGE_PX || x > (int)GD_WIDTH - 1 - GIULIA_TOUCH_EDGE_PX ||\n'
                  '\t\t    y < GIULIA_TOUCH_EDGE_PX || y > (int)GD_HEIGHT - 1 - GIULIA_TOUCH_BOTTOM_EDGE_PX;\n'
                  '\t}\n')
    hid = replace(hid, '\t\tUInt32 mask = 0;\n',
                  '\t\tUInt32 mask = fEdge[i] ? kIOHIDDigitizerEventFromEdgeTip : 0;\n')
    # The USB and physical-input workers can now call touch concurrently.
    # Publish each collection in the same order as its fDown/fEdge/fX/fY update.
    hid = replace(hid,
                  '\tIOLockUnlock(fLock);\n\n'
                  '\tif (was != down) {\n'
                  '\t\tIOLog("SWEET HID: touch %d %s at %d,%d\\n", finger, down ? "down" : "up", x, y);\n'
                  '\t}\n'
                  '\tdispatchEvent(collection);\n'
                  '\tcollection->release();',
                  '\t/* Keep physical and remote collections in state-update order. */\n'
                  '\tif (was != down && fLogTouch) {\n'
                  '\t\tIOLog("SWEET HID: touch %d %s at %d,%d%s\\n", finger, down ? "down" : "up", x, y,\n'
                  '\t\t    fEdge[finger] ? " edge" : "");\n'
                  '\t}\n'
                  '\tif (!down) {\n'
                  '\t\tfEdge[finger] = false;\n'
                  '\t}\n'
                  '\tdispatchEvent(collection);\n'
                  '\tcollection->release();\n'
                  '\tIOLockUnlock(fLock);')
    hid = replace(hid, '#include <IOKit/IOLib.h>',
                  '#include <IOKit/IOLib.h>\n#include <machine/atomic.h>')
    hid = replace(hid, '\tvoid key(UInt32 usage, bool down);',
                  '\tvoid key(UInt32 usage, bool down);\n'
                  '\tbool remoteKey(UInt32 page, UInt32 usage, bool down);\n'
                  '\tbool sourceKey(UInt32 usage, bool down, bool remote);\n'
                  '\tbool sliderRing(bool enabled);\n\tUInt32 fSliderRing;\n'
                  '\tIOLock *fButtonLock;\n\tUInt32 fPhysicalButtons, fRemoteButtons;')
    hid = replace(hid, '\tif (PE_parse_boot_argn("sweethidtest",',
                  '\tfButtonLock = IOLockAlloc();\n\tif (!fButtonLock) return false;\n'
                  '\tfPhysicalButtons = fRemoteButtons = 0;\n'
                  '\tfSliderRing = 2;\n'
                  '\tif (PE_parse_boot_argn("sweethidtest",')
    key_begin = hid.index('SweetHIDButtons::key(UInt32 usage, bool down)\n{')
    key_end = hid.index('\nvoid\nSweetHIDButtons::testFired', key_begin)
    hid = hid[:key_begin] + ('SweetHIDButtons::key(UInt32 usage, bool down)\n{\n'
                            '\t(void)sourceKey(usage, down, false);\n}\n') + hid[key_end:]
    hid = replace(hid, 'static SweetHIDButtons *gSweetButtons;',
                  'static SweetHIDButtons *_Atomic gSweetButtons;')
    hid = replace(hid, 'static SweetHIDTouch *gSweetTouch;',
                  'static SweetHIDTouch *_Atomic gSweetTouch;')
    hid = replace(hid, '\tgSweetButtons = this;',
                  '\tthis->retain();\n\tos_atomic_store(&gSweetButtons, this, release);')
    hid = replace(hid, '\tgSweetTouch = this;',
                  '\tthis->retain();\n\tos_atomic_store(&gSweetTouch, this, release);')
    hid = replace(hid, '\tif (gSweetButtons && key >= 0 && key < (int)(sizeof(usages) / sizeof(usages[0]))) {\n'
                  '\t\tgSweetButtons->key(usages[key], down != 0);',
                  '\tSweetHIDButtons *service = os_atomic_load(&gSweetButtons, acquire);\n'
                  '\tif (service && key >= 0 && key < (int)(sizeof(usages) / sizeof(usages[0]))) {\n'
                  '\t\tservice->key(usages[key], down != 0);')
    hid = replace(hid, '\tif (gSweetTouch) {\n\t\tgSweetTouch->touch(finger, down != 0, x, y);',
                  '\tSweetHIDTouch *service = os_atomic_load(&gSweetTouch, acquire);\n'
                  '\tif (service) {\n\t\tservice->touch(finger, down != 0, x, y);')
    hid += '\n#include "../giulia_input_keyboard.inc"\n#include "../giulia_input_hid.inc"\n'
    output = ''
    for name, before, after in zip(targets, old, (fb, hid)):
        output += ''.join(difflib.unified_diff(before.splitlines(True), after.splitlines(True),
                                             fromfile='a/' + name, tofile='b/' + name))
    header = kernel_source((repository / 'ios16/display/giulia_display.h').read_text())
    header = header.replace('#include <stdint.h>\n', '').replace('#include <stddef.h>\n', '')
    output += ''.join(difflib.unified_diff([], header.splitlines(True), fromfile='/dev/null',
                                         tofile='b/iokit/Kernel/arm/giulia_display.h'))
    capture = kernel_source((repository / 'ios16/display/giulia_screen_framebuffer.inc').read_text())
    output += ''.join(difflib.unified_diff([], capture.splitlines(True), fromfile='/dev/null',
                                         tofile='b/iokit/Kernel/arm/giulia_screen_framebuffer.inc'))
    remote = kernel_source((repository / 'ios16/display/giulia_input_hid.inc').read_text())
    output += ''.join(difflib.unified_diff([], remote.splitlines(True), fromfile='/dev/null',
                                         tofile='b/iokit/Kernel/arm/giulia_input_hid.inc'))
    keyboard = kernel_source((repository / 'ios16/display/giulia_input_keyboard.inc').read_text())
    output += ''.join(difflib.unified_diff([], keyboard.splitlines(True), fromfile='/dev/null',
                                         tofile='b/iokit/Kernel/arm/giulia_input_keyboard.inc'))
    personality = ('    "     \'IOClass\'         = SweetHIDTouch;"\n'
                   '    "     \'IOProviderClass\' = IOResources;"\n'
                   '    "     \'IOMatchCategory\' = SweetHIDTouch;"\n'
                   '    "   },"\n')
    composite = personality + ('    "   {"\n'
                   '    "     \'IOClass\'         = GiuliaHIDKeyboard;"\n'
                   '    "     \'IOProviderClass\' = IOResources;"\n'
                   '    "     \'IOMatchCategory\' = GiuliaHIDKeyboard;"\n'
                   '    "   },"\n')
    following = ('#endif\n    "   {"\n'
                 '    "     \'IOClass\'         = IOPanicPlatform;"\n')
    output += ''.join(difflib.unified_diff((personality+following).splitlines(True), (composite+following).splitlines(True),
                     fromfile='a/iokit/KernelConfigTables.cpp', tofile='b/iokit/KernelConfigTables.cpp'))
    contract = (repository / 'ios16/common/giulia_input_provider.h').read_text()
    for directory in ('bsd/dev', 'iokit/Kernel/arm'):
        output += ''.join(difflib.unified_diff([], contract.splitlines(True), fromfile='/dev/null',
                         tofile='b/' + directory + '/giulia_input_provider.h'))
    (profile / '0075-giulia-native-panel.patch').write_text(output, errors='surrogateescape')
