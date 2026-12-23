"""Syntax-check the GMU adapter against a minimal IOKit surface.

The class in this translation unit mirrors the members GiuliaGPU.cpp declares;
the function bodies and the register sequence are the real installed sources.
No IOKit call, MMIO access or kernel link is performed.
"""
from pathlib import Path as _ModulePath
import sys as _module_sys
_module_sys.path.insert(0, str(_ModulePath(__file__).resolve().parents[1] / "scripts"))
from ios16_sources import include_flags
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]

STUB = r'''
#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef uint64_t IOByteCount;
typedef uint32_t IOOptionBits;
enum { kIODirectionInOut = 3, kIODirectionIn = 1,
       kIOMemoryMapperNone = 0x800,
       kIOMapInhibitCache = 0x100, kIOMapReadOnly = 0x200,
       kIOMapWriteCombineCache = 0x500 };
struct IOMemoryMap { void *getVirtualAddress(); void release(); };
struct IOBufferMemoryDescriptor {
    void *getBytesNoCopy();
    uint64_t getPhysicalSegment(unsigned, IOByteCount *, unsigned);
    IOByteCount getLength();
    void release();
};
struct IOMemoryDescriptor {
    static IOMemoryDescriptor *withPhysicalAddress(uint64_t, uint64_t, uint32_t);
    IOMemoryMap *map(IOOptionBits);
    void release();
};
#define OSSafeReleaseNULL(x) do { if (x) { (x)->release(); (x) = nullptr; } } while (0)
int PE_parse_boot_argn(const char *, void *, int);
void IODelay(unsigned);
void IOSleep(unsigned);
void *IOMalloc(size_t);
void IOFree(void *, size_t);
void IOLog(const char *, ...);
struct IOLock;
void IOLockLock(IOLock *);
void IOLockUnlock(IOLock *);
extern "C" int giulia_gpu_cache_publish(const void *, size_t);
IOBufferMemoryDescriptor *gpuAllocateHostMemory(size_t, bool);
bool gpuHostRangeValid(const void *, uint64_t, uint64_t, size_t);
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
#include "giulia_gpu_platform.h"
#include "giulia_gpu_hfi.h"
#include "giulia_platform_power.h"
#include "giulia_gpu_control.h"
#include "giulia_gpu_terminal.h"
extern "C" int giulia_screen_present_rgba_tile(const uint32_t *, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, uint32_t);
extern "C" int giulia_screen_set_overlay_tile(const uint32_t *, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, uint32_t);
extern "C" void giulia_screen_clear_overlay(void);
struct GiuliaGPU {
    unsigned mode, reservationCount, firmwarePowerState, hfiIndex;
    bool hostPrepared, firmwareVerified, smmuActive, gmuFaulted;
    bool gmuWindowMapped, gmuActive, manualMemoryPinned, platformPoisoned, zapAuthenticated, hardwareReady;
    uint64_t gmuRoot, gpuRoot;
    struct ggs_state scmState;
    struct gpp_report firmwarePower;
    struct gg_gmu_state gmuState;
    struct gg_gmu_state dummyState;


    IOMemoryDescriptor *gmuMemory;
    IOMemoryMap *gmuMap;
    IOMemoryMap *firmwareMap;
    IOBufferMemoryDescriptor *tableMemory, *gpuTableMemory;
    IOBufferMemoryDescriptor *allocations[GG_FW_MAX_BLOCKS];
    unsigned gmuLoadCalls, gmuStartCalls, smmuAsid, smmuBank, smmuSlot;
    struct gg_a750_live_state *liveState;
    IOLock *liveLock;
    void retain();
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
    int a750OfflineLocked(bool);
    void a750WatchdogTick();
    bool isLiveOnline() const;
    uint32_t liveEpoch() const;
    int liveMapBo(IOBufferMemoryDescriptor *, uint64_t, uint64_t, uint32_t, uint32_t *);
    void liveUnmapBo(uint64_t, uint64_t, uint32_t);
    int liveDispatchRing(struct ggu_context *, uint32_t, const void *, size_t, void *, size_t, size_t *);
    int uabiReadTimestamp(uint64_t *);
    static int platformScmCall(void *, struct ggs_regs *);
    static int platformScmDelay(void *, unsigned);
    static int readRegister(void *, unsigned, uint32_t, uint32_t *);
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
#include "giulia_gpu_gmu_impl.h"
int main() { return 0; }
'''


def run() -> None:
    with tempfile.TemporaryDirectory(prefix='giulia-gpu-gmu-adapter-') as directory:
        source = Path(directory) / 'adapter.cpp'
        source.write_text(STUB, encoding='utf-8')
        subprocess.run(['c++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-Wno-deprecated',
                        '-fsyntax-only', *include_flags(ROOT),
                        '-I', str(ROOT / 'ios16/vendor/ArmSmmu4K'),
                        str(source)], check=True)
        print('GPU GMU adapter: class wiring, vendor register sequence and ops '
              'callbacks compile against a minimal IOKit surface; nothing executed')


if __name__ == '__main__':
    run()
