"""Attach iOS RequestPowerChange, SM8650 DPU telemetry, AA577 backlight & 120 Hz DCS."""
import difflib
from ios16_sources import source_path, kernel_source
from pathlib import Path
import subprocess
import tempfile


def display_power_patch(profile, repository):
    target = 'iokit/Kernel/arm/SweetFramebuffer.cpp'
    with tempfile.TemporaryDirectory(prefix='giulia-power-profile-') as folder:
        work = Path(folder)
        subprocess.run(['git','init','-q',folder],check=True)
        for patch in sorted(profile.glob('*.patch')):
            if int(patch.name[:4])>=85:
                continue
            subprocess.run(['git','apply','--whitespace=nowarn','--include='+target,
                            str(patch.resolve())],cwd=work,check=True,capture_output=True)
        old=(work/target).read_text()

    def replace(text,before,after):
        if text.count(before)!=1:
            raise ValueError('Display power source drift: '+repr(before[:100]))
        return text.replace(before,after)

    new=replace(old,'#include "giulia_display.h"',
                '#include "giulia_display.h"\n#include "giulia_display_power.h"\n#include "giulia_display_dpu.h"')
    new=replace(new,'#include <libkern/c++/OSBoolean.h>\n',
                '#include <libkern/c++/OSBoolean.h>\n#include <libkern/c++/OSData.h>\n')
    new=replace(new,'\tkSweetFBGetDisplaySize          = 8,',
                '\tkSweetFBGetDisplaySize          = 8,\n\tkSweetFBRequestPowerChange      = 12,')
    new=replace(new,'class IOMobileFramebufferUserClient;\n',
                'class IOMobileFramebufferUserClient;\nclass AppleARMBacklight;\n')
    new=replace(new,'\tbool          fDirty;',
                '\tIOLock       *fDisplayPowerLock;\n\tvm_offset_t   fDisplayRegisters;\n'
                '\tvm_offset_t   fDpuGcc, fDpuDispcc, fDpuMdss;\n'
                '\tstruct gdp_state fDisplayPower;\n\tunsigned      fDisplaySleepMode;\n'
                '\tbool          fDisplayPowerOff;\n'
                '\tbool          fDisplayHzAllowed;\n'
                '\tIOLock       *fBacklightLock;\n'
                '\tAppleARMBacklight *fBacklightService;\n'
                '\tbool          fBacklightWorkerStarted, fBacklightPending, fBacklightBlankPending;\n'
                '\tbool          fBacklightServiceActive, fBacklightServiceOff;\n'
                '\tuint32_t      fBacklightDbv, fBacklightPendingDbv, fBacklightAppliedDbv, fBacklightRequests;\n'
                '\tuint64_t      fBacklightLastApply;\n'
                '\tstruct gdpu_zc_state fDpuZc;\n'
                '\tIOMemoryDescriptor *fDpuSlotMem[GDPU_ZC_SLOT_COUNT];\n'
                '\tIOMemoryMap  *fDpuSlotMap[GDPU_ZC_SLOT_COUNT];\n'
                '\tuintptr_t     fDpuSlotVa[GDPU_ZC_SLOT_COUNT];\n'
                '\tbool          fDpuSlotCached[GDPU_ZC_SLOT_COUNT];\n'
                '\tIOReturn      setDisplayPower(uint64_t requested);\n'
                '\tIOReturn      setProperties(OSObject *properties) APPLE_KEXT_OVERRIDE;\n'
                '\tIOReturn      handleBrightnessProperties(OSDictionary *dict, bool fromService);\n'
                '\tstatic void   backlightWorkerMain(void *self, wait_result_t result);\n'
                '\tvoid          backlightWorkerLoop();\n'
                '\tvoid          scheduleBacklightWakeRestore();\n'
                '\tvoid          startBacklight();\n'
                '\tvoid          startZeroCopy();\n'
                '\tuintptr_t     beginFrameTarget(unsigned *slotOut, bool *zeroCopyOut);\n'
                '\tvoid          flushFrame(unsigned slot, bool zeroCopy, bool drew);\n'
                '\tvoid          updateVsyncHz(unsigned hz);\n'
                '\tint           applyBrightnessDbv(uint32_t dbv, unsigned *vblankOut);\n'
                '\tint           dpuStatus();\n'
                '\tint           dpuFlipTest();\n'
                '\tint           setBrightnessPct(unsigned percent);\n'
                '\tint           setPanelHz(unsigned hz);\n\tbool          fDirty;')
    new=replace(new,'#include "giulia_screen_framebuffer.inc"',
                '#include "giulia_screen_framebuffer.inc"\n#include "giulia_display_power.inc"\n#include "giulia_display_dpu.inc"')
    new=replace(new,'\tfVsync->setTimeoutUS(fVsyncUS);\n',
                '\tfDisplayPowerLock=IOLockAlloc();\n'
                '\tif(!fDisplayPowerLock)return false;\n'
                '\tfDisplayRegisters=0;fDisplayPowerOff=false;\n'
                '\tfDpuGcc=0;fDpuDispcc=0;fDpuMdss=0;fDisplayHzAllowed=false;\n'
                '\tfBacklightLock=NULL;fBacklightService=NULL;\n'
                '\tfBacklightWorkerStarted=false;fBacklightPending=false;fBacklightBlankPending=false;\n'
                '\tfBacklightServiceActive=false;fBacklightServiceOff=false;\n'
                '\tfBacklightDbv=GDPU_AA577_DBV_DEFAULT;fBacklightPendingDbv=GDPU_AA577_DBV_DEFAULT;\n'
                '\tfBacklightAppliedDbv=0;fBacklightRequests=0;fBacklightLastApply=0;\n'
                '\tfDisplaySleepMode=0;\n'
                '\tint disp_sleep=0;\n'
                '\tif(PE_parse_boot_argn("giulia_display_sleep",&disp_sleep,sizeof(disp_sleep)) && disp_sleep==1)\n'
                '\t\tfDisplaySleepMode=1;\n'
                '\tbzero(&fDisplayPower,sizeof(fDisplayPower));\n'
                '\tbzero(&fDpuZc,sizeof(fDpuZc));\n'
                '\tbzero(fDpuSlotMem,sizeof(fDpuSlotMem));\n'
                '\tbzero(fDpuSlotMap,sizeof(fDpuSlotMap));\n'
                '\tbzero(fDpuSlotVa,sizeof(fDpuSlotVa));\n'
                '\tbzero(fDpuSlotCached,sizeof(fDpuSlotCached));\n'
                '\tfVsync->setTimeoutUS(fVsyncUS);\n')
    new=replace(new,'\tgiulia_screen_register(this);\n\tregisterService();\n',
                '\tgiulia_screen_register(this);\n\tregisterService();\n\tstartBacklight();\n')
    new=replace(new,'\tIOLockLock(fCaptureLock);\n\tif (!fConsolePaused)',
                '\tIOLockLock(fCaptureLock);\n'
                '\tif(fDisplayPowerOff){IOLockUnlock(fCaptureLock);return;}\n\tif (!fConsolePaused)')
    new=replace(new,'\t(void)presentComposite(rec, 0u, 0u, fPixels);\n'
                '\tIOLockUnlock(fCaptureLock);\n}\n\nbool\nIOMobileFramebufferUserClient::initWithTask',
                '\tunsigned frameSlot = 0u;\n'
                '\tbool zeroCopy = false;\n'
                '\tunsigned activeSlot = fDpuZc.active_slot < GCOMP_MAX_SLOTS ? fDpuZc.active_slot : 0u;\n'
                '\tuintptr_t frameTarget = beginFrameTarget(&frameSlot, &zeroCopy);\n'
                '\tbool frameDrew = presentComposite(rec, frameSlot, activeSlot, frameTarget);\n'
                '\tflushFrame(frameSlot, zeroCopy, frameDrew);\n'
                '\tIOLockUnlock(fCaptureLock);\n}\n\nbool\nIOMobileFramebufferUserClient::initWithTask')
    new=replace(new,'\tcase kSweetFBSwapWait:\n\tdefault:',
                '\tcase kSweetFBRequestPowerChange:\n'
                '\t\tif(args->scalarInputCount!=1 || !args->scalarInput || args->structureInputSize || args->structureInputDescriptor) {\n'
                '\t\t\tret=kIOReturnBadArgument;\n\t\t} else ret=fFB->setDisplayPower(args->scalarInput[0]);\n'
                '\t\tbreak;\n\tcase kSweetFBSwapWait:\n\tdefault:')
    patch=''.join(difflib.unified_diff(old.splitlines(True),new.splitlines(True),
                                     fromfile='a/'+target,tofile='b/'+target))
    for name in ('giulia_display_power.h','giulia_display_power.inc','giulia_display_dpu.h','giulia_display_dpu.inc'):
        data=kernel_source(source_path(repository,name).read_text())
        patch+=''.join(difflib.unified_diff([],data.splitlines(True),fromfile='/dev/null',
                        tofile='b/iokit/Kernel/arm/'+name))
    (profile/'0085-giulia-native-display-power.patch').write_text(patch,encoding='utf-8',newline='\n')
