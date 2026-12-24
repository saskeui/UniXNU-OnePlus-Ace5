/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SM8650 (OnePlus Ace 5 / giulia) Iris VPU v3.3 IOKit Service & UserClient
 * (GiuliaVPU / GiuliaVPUUserClient).
 *
 * Publishes an IOResources-matched IOService with zero hardware writes at boot.
 * Standalone /var/jb userspace clients (giulia-vpu-cli, libgiulia-vt) open
 * GiuliaVPUUserClient via IOServiceOpen() to query capabilities/stats, manage
 * H.264/HEVC NV12/P010 decode sessions, and map shared bitstream/frame buffers.
 */
#include <pexpert/arm64/board_config.h>
#if defined(ARM64_BOARD_CONFIG_SWEET)
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOMemoryDescriptor.h>
#if defined(KERNEL)
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOUserClient.h>
#ifndef kIOUserClientClassKey
#define kIOUserClientClassKey "IOUserClientClass"
#endif
#endif
#include <pexpert/pexpert.h>
#ifndef UINT32_C
#define UINT32_C(x) x##U
#endif
#ifndef UINT64_C
#define UINT64_C(x) x##ULL
#endif
#include "giulia_vpu_userclient.h"

#if defined(KERNEL)

#define GVU_SHM_INPUT_BYTES     (2u * 1024u * 1024u)
#define GVU_SHM_OUTPUT_BYTES    (4u * 1024u * 1024u)

static IOReturn gvuStatusToIOReturn(int rc)
{
    switch (rc) {
    case GVU_OK:
        return kIOReturnSuccess;
    case GVU_ERR_INVAL:
        return kIOReturnBadArgument;
    case GVU_ERR_BUSY:
        return kIOReturnBusy;
    case GVU_ERR_NOT_READY:
        return kIOReturnNotReady;
    case GVU_ERR_NOMEM:
        return kIOReturnNoMemory;
    case GVU_ERR_TIMEOUT:
        return kIOReturnTimeout;
    case GVU_ERR_HFI_FATAL:
    default:
        return kIOReturnIOError;
    }
}

class GiuliaVPU;

static GiuliaVPU *gVpuService;

class GiuliaVPU : public IOService {
    OSDeclareDefaultStructors(GiuliaVPU)
    IOLock *fLock;
    struct gvu_uc_state fState;
    struct gvu_uc_ops fOps;
    bool fStarted;
public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    void free() override;
    IOReturn newUserClient(task_t owningTask, void *securityID, UInt32 type,
                           IOUserClient **handler) override;
    int ucDispatch(uint32_t selector,
                   const void *inBuf, size_t inLen,
                   void *outBuf, size_t outCap, size_t *outUsed);
    void ucDetach();
    void notifyHwState(uint32_t hwVersion, uint32_t pasOnline, const char *fwVer,
                       uint32_t incPasBoot, uint32_t incSmmu,
                       uint32_t incFrame, uint32_t inBytes,
                       uint32_t outBytes, uint32_t elapsedUs);
};
static_assert(sizeof(GiuliaVPU) <= 4096u, "GiuliaVPU exceeds 4 KiB");
OSDefineMetaClassAndStructors(GiuliaVPU, IOService)

class GiuliaVPUUserClient : public IOUserClient {
    OSDeclareDefaultStructors(GiuliaVPUUserClient)
    GiuliaVPU *fProvider;
    IOLock *fClientLock;
    uint8_t *fScratchIn;
    IOBufferMemoryDescriptor *fInShm;
    IOBufferMemoryDescriptor *fOutShm;
    bool fClientReady;
    void teardownClient();
    IOReturn dispatchLocked(uint32_t selector, IOExternalMethodArguments *args);
public:
    using IOUserClient::initWithTask;
    bool initWithTask(task_t owningTask, void *securityID, UInt32 type) override;
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    IOReturn clientClose() override;
    void free() override;
    using IOUserClient::clientMemoryForType;
    IOReturn clientMemoryForType(UInt32 type, IOOptionBits *options,
                                 IOMemoryDescriptor **memory) override;
    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args,
                            IOExternalMethodDispatch *dispatch, OSObject *target,
                            void *reference) override;
};
static_assert(sizeof(GiuliaVPUUserClient) <= 4096u, "GiuliaVPUUserClient exceeds 4 KiB");
OSDefineMetaClassAndStructors(GiuliaVPUUserClient, IOUserClient)

bool GiuliaVPU::start(IOService *provider)
{
    if (!IOService::start(provider))
        return false;
    fLock = IOLockAlloc();
    if (!fLock)
        return false;
    gvu_uc_state_init(&fState);
    gvu_uc_set_hw_info(&fState, 0x03030000u, 0u, "iris-v3.3-standby");
    fOps.ctx = NULL;
    fOps.decode_frame = NULL;
    fStarted = true;
    __atomic_store_n(&gVpuService, this, __ATOMIC_RELEASE);

    setProperty(kIOUserClientClassKey, "GiuliaVPUUserClient");
    setProperty("GiuliaVpuAbiVersion", (unsigned long long)GVU_ABI_VERSION, 32);
    setProperty("GiuliaVpuHw", "SM8650-Iris-v3.3");
    registerService();
    IOLog("GIULIA VPU SERVICE: started abi=%u max=%ux%u writes=0\n",
          (unsigned)GVU_ABI_VERSION, (unsigned)GVU_MAX_WIDTH, (unsigned)GVU_MAX_HEIGHT);
    return true;
}

void GiuliaVPU::stop(IOService *provider)
{
    if (fLock) {
        IOLockLock(fLock);
        fStarted = false;
        gvu_uc_close_all_sessions(&fState);
        IOLockUnlock(fLock);
    }
    GiuliaVPU *expected = this;
    (void)__atomic_compare_exchange_n(&gVpuService, &expected, (GiuliaVPU *)NULL,
                                      false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
    IOService::stop(provider);
}

void GiuliaVPU::free()
{
    if (fLock) {
        IOLockFree(fLock);
        fLock = NULL;
    }
    IOService::free();
}

int GiuliaVPU::ucDispatch(uint32_t selector,
                          const void *inBuf, size_t inLen,
                          void *outBuf, size_t outCap, size_t *outUsed)
{
    if (!fLock)
        return GVU_ERR_NOT_READY;
    IOLockLock(fLock);
    int rc = fStarted
        ? gvu_uc_dispatch(&fState, &fOps, selector, inBuf, inLen, outBuf, outCap, outUsed)
        : GVU_ERR_NOT_READY;
    IOLockUnlock(fLock);
    return rc;
}

void GiuliaVPU::ucDetach()
{
    if (!fLock)
        return;
    IOLockLock(fLock);
    gvu_uc_close_all_sessions(&fState);
    IOLockUnlock(fLock);
}

void GiuliaVPU::notifyHwState(uint32_t hwVersion, uint32_t pasOnline, const char *fwVer,
                              uint32_t incPasBoot, uint32_t incSmmu,
                              uint32_t incFrame, uint32_t inBytes,
                              uint32_t outBytes, uint32_t elapsedUs)
{
    if (!fLock)
        return;
    IOLockLock(fLock);
    if (hwVersion != 0u || (fwVer && fwVer[0] != '\0')) {
        gvu_uc_set_hw_info(&fState,
                           hwVersion ? hwVersion : fState.hw_version,
                           pasOnline,
                           (fwVer && fwVer[0] != '\0') ? fwVer : fState.fw_version);
    } else {
        fState.pas_online = pasOnline ? 1u : 0u;
    }
    fState.stats.pas_boots += incPasBoot;
    fState.stats.smmu_attaches += incSmmu;
    if (incFrame != 0u) {
        fState.stats.frames_decoded += (uint64_t)incFrame;
        fState.stats.bytes_in += (uint64_t)inBytes;
        fState.stats.bytes_out += (uint64_t)outBytes;
        fState.stats.total_decode_us += (uint64_t)elapsedUs;
    }
    IOLockUnlock(fLock);
}

IOReturn GiuliaVPU::newUserClient(task_t owningTask, void *securityID, UInt32 type,
                                  IOUserClient **handler)
{
    if (type != 0u || !handler)
        return kIOReturnBadArgument;
    GiuliaVPUUserClient *client = OSTypeAlloc(GiuliaVPUUserClient);
    if (!client)
        return kIOReturnNoMemory;
    if (!client->initWithTask(owningTask, securityID, type)) {
        client->release();
        return kIOReturnBadArgument;
    }
    if (!client->attach(this)) {
        client->release();
        return kIOReturnUnsupported;
    }
    if (!client->start(this)) {
        client->detach(this);
        client->release();
        return kIOReturnUnsupported;
    }
    *handler = client;
    return kIOReturnSuccess;
}

bool GiuliaVPUUserClient::initWithTask(task_t owningTask, void *securityID, UInt32 type)
{
    fProvider = NULL;
    fClientLock = NULL;
    fScratchIn = NULL;
    fInShm = NULL;
    fOutShm = NULL;
    fClientReady = false;
    return type == 0u && IOUserClient::initWithTask(owningTask, securityID, type);
}

bool GiuliaVPUUserClient::start(IOService *provider)
{
    if (!IOUserClient::start(provider))
        return false;
    fProvider = OSDynamicCast(GiuliaVPU, provider);
    if (!fProvider)
        return false;
    fClientLock = IOLockAlloc();
    fScratchIn = (uint8_t *)IOMalloc(512u);
    if (!fClientLock || !fScratchIn) {
        if (fScratchIn) { IOFree(fScratchIn, 512u); fScratchIn = NULL; }
        if (fClientLock) { IOLockFree(fClientLock); fClientLock = NULL; }
        fProvider = NULL;
        return false;
    }
    fClientReady = true;
    IOLog("GIULIA VPU UC: open abi=%u\n", (unsigned)GVU_ABI_VERSION);
    return true;
}

void GiuliaVPUUserClient::teardownClient()
{
    if (!fClientLock)
        return;
    IOLockLock(fClientLock);
    if (fClientReady && fProvider)
        fProvider->ucDetach();
    fClientReady = false;
    IOLockUnlock(fClientLock);
}

IOReturn GiuliaVPUUserClient::clientClose()
{
    teardownClient();
    terminate();
    return kIOReturnSuccess;
}

void GiuliaVPUUserClient::stop(IOService *provider)
{
    teardownClient();
    fProvider = NULL;
    IOUserClient::stop(provider);
}

void GiuliaVPUUserClient::free()
{
    teardownClient();
    if (fInShm) { fInShm->release(); fInShm = NULL; }
    if (fOutShm) { fOutShm->release(); fOutShm = NULL; }
    if (fScratchIn) { IOFree(fScratchIn, 512u); fScratchIn = NULL; }
    if (fClientLock) { IOLockFree(fClientLock); fClientLock = NULL; }
    fProvider = NULL;
    IOUserClient::free();
}

IOReturn GiuliaVPUUserClient::clientMemoryForType(UInt32 type, IOOptionBits *options,
                                                  IOMemoryDescriptor **memory)
{
    if (!memory)
        return kIOReturnBadArgument;
    *memory = NULL;
    if (type != 0u && type != 1u)
        return kIOReturnNotFound;
    if (!fClientLock)
        return kIOReturnNotReady;
    IOLockLock(fClientLock);
    IOReturn ret = kIOReturnNotReady;
    if (fClientReady) {
        IOBufferMemoryDescriptor **slot = (type == 0u) ? &fInShm : &fOutShm;
        size_t bytes = (type == 0u) ? (size_t)GVU_SHM_INPUT_BYTES : (size_t)GVU_SHM_OUTPUT_BYTES;
        if (!*slot) {
            *slot = IOBufferMemoryDescriptor::inTaskWithOptions(
                kernel_task, kIODirectionInOut | kIOMapCopybackCache,
                (mach_vm_size_t)bytes, 0x4000u);
        }
        if (*slot) {
            (*slot)->retain();
            *memory = *slot;
            if (options)
                *options = 0u;
            ret = kIOReturnSuccess;
        } else {
            ret = kIOReturnNoMemory;
        }
    }
    IOLockUnlock(fClientLock);
    return ret;
}

IOReturn GiuliaVPUUserClient::dispatchLocked(uint32_t selector, IOExternalMethodArguments *args)
{
    if (!args)
        return kIOReturnBadArgument;
    size_t directOutCap = args->structureOutputSize;
    args->structureOutputSize = 0u;
    if (!fClientReady || !fProvider || !fScratchIn)
        return kIOReturnNotReady;
    if (!gvu_uc_selector_valid(selector))
        return kIOReturnUnsupported;
    if (args->scalarInputCount || args->scalarOutputCount)
        return kIOReturnBadArgument;

    uint8_t outBuf[sizeof(struct gvu_caps_rsp)];
    static_assert(sizeof(outBuf) >= sizeof(struct gvu_session_open_rsp) &&
                  sizeof(outBuf) >= sizeof(struct gvu_session_close_rsp) &&
                  sizeof(outBuf) >= sizeof(struct gvu_decode_frame_rsp) &&
                  sizeof(outBuf) >= sizeof(struct gvu_stats_rsp),
                  "outBuf must hold every VPU UABI response");

    size_t inLen = args->structureInputDescriptor
        ? (size_t)args->structureInputDescriptor->getLength()
        : (size_t)args->structureInputSize;
    size_t outCap = args->structureOutputDescriptor
        ? (size_t)args->structureOutputDescriptor->getLength()
        : directOutCap;
    if (inLen > 512u || outCap > sizeof(outBuf))
        return kIOReturnBadArgument;
    if (inLen > 0u) {
        if (args->structureInputDescriptor) {
            if (args->structureInputDescriptor->readBytes(0, fScratchIn, inLen) != inLen)
                return kIOReturnBadArgument;
        } else {
            if (!args->structureInput)
                return kIOReturnBadArgument;
            memcpy(fScratchIn, args->structureInput, inLen);
        }
    }
    if (outCap > 0u && !args->structureOutputDescriptor && !args->structureOutput)
        return kIOReturnBadArgument;

    size_t outUsed = 0u;
    int rc = fProvider->ucDispatch(selector,
                                   inLen ? fScratchIn : NULL, inLen,
                                   outCap ? outBuf : NULL, outCap, &outUsed);
    if (outUsed > 0u) {
        if (outUsed > outCap)
            return kIOReturnBadArgument;
        if (args->structureOutputDescriptor) {
            if (args->structureOutputDescriptor->writeBytes(0, outBuf, outUsed) != outUsed)
                return kIOReturnBadArgument;
        } else {
            memcpy(args->structureOutput, outBuf, outUsed);
        }
        args->structureOutputSize = (uint32_t)outUsed;
    }
    return gvuStatusToIOReturn(rc);
}

IOReturn GiuliaVPUUserClient::externalMethod(uint32_t selector, IOExternalMethodArguments *args,
                                             IOExternalMethodDispatch *dispatch, OSObject *target,
                                             void *reference)
{
    (void)dispatch;
    (void)target;
    (void)reference;
    if (!fClientLock) {
        if (args)
            args->structureOutputSize = 0u;
        return kIOReturnNotReady;
    }
    IOLockLock(fClientLock);
    IOReturn ret = dispatchLocked(selector, args);
    IOLockUnlock(fClientLock);
    return ret;
}

extern "C" void giulia_vpu_notify_hw_state(uint32_t hwVersion, uint32_t pasOnline,
                                           const char *fwVer,
                                           uint32_t incPasBoot, uint32_t incSmmu,
                                           uint32_t incFrame, uint32_t inBytes,
                                           uint32_t outBytes, uint32_t elapsedUs)
{
    GiuliaVPU *svc = __atomic_load_n(&gVpuService, __ATOMIC_ACQUIRE);
    if (svc) {
        svc->notifyHwState(hwVersion, pasOnline, fwVer,
                           incPasBoot, incSmmu, incFrame,
                           inBytes, outBytes, elapsedUs);
    }
}

#endif /* KERNEL */
#endif /* ARM64_BOARD_CONFIG_SWEET */
