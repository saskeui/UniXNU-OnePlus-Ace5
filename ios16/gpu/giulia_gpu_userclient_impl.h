/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * IOKit GiuliaGPUUserClient + GiuliaGPU::newUserClient() bridge for Milestone G5A.
 * Included inside GiuliaGPU.cpp; dispatches GGU_SEL_* IOConnectCallStructMethod
 * calls through pure freestanding ggu_uc_dispatch() with per-client heap-allocated
 * ggu_context so sizeof(GiuliaGPU) <= 16384 remains untouched.
 */
#ifndef GIULIA_GPU_USERCLIENT_IMPL_H
#define GIULIA_GPU_USERCLIENT_IMPL_H

#define GGU_UC_MAX_HOST_BO_BYTES (64u * 1024u * 1024u)

static IOReturn gguStatusToIOReturn(int rc)
{
    switch (rc) {
    case GGU_OK:            return kIOReturnSuccess;
    case GGU_ERR_INVAL:     return kIOReturnBadArgument;
    case GGU_ERR_NOMEM:     return kIOReturnNoMemory;
    case GGU_ERR_NOSPC:     return kIOReturnNoSpace;
    case GGU_ERR_NOENT:     return kIOReturnNotFound;
    case GGU_ERR_BUSY:      return kIOReturnBusy;
    case GGU_ERR_TIMEOUT:   return kIOReturnTimeout;
    case GGU_ERR_OVERFLOW:  return kIOReturnOverrun;
    case GGU_ERR_NOT_READY: return kIOReturnNotReady;
    case GGU_ERR_FAULT:     return kIOReturnDeviceError;
    case GGU_ERR_PROVIDER:  return kIOReturnNotReady;
    case GGU_ERR_IO:        return kIOReturnIOError;
    default:                return kIOReturnError;
    }
}

bool GiuliaGPU::isHardwareReady() const
{
    return hardwareReady && gmuActive && smmuActive && !gmuFaulted && !platformPoisoned;
}

uint32_t GiuliaGPU::allocUserContextId()
{
    uint32_t id = __atomic_fetch_add(&nextUserClientId, 1u, __ATOMIC_RELAXED);
    if (id == 0u)
        id = __atomic_fetch_add(&nextUserClientId, 1u, __ATOMIC_RELAXED);
    return id ? id : 1u;
}

int GiuliaGPU::uabiReadTimestamp(uint64_t *ts_out)
{
    if (!ts_out)
        return 1;
    if (liveLock) {
        IOLockLock(liveLock);
        if (isLiveOnline()) {
            uint64_t aon = 0u;
            int rc = gg_a750_live_read_aon64(&liveState->ringOps, &aon);
            IOLockUnlock(liveLock);
            if (rc == 0) {
                *ts_out = aon;
                return 0;
            }
            return 1;
        }
        IOLockUnlock(liveLock);
    }
    *ts_out = mach_absolute_time();
    return 0;
}

int GiuliaGPU::uabiValidateHwFenceEpoch(uint64_t epoch, uint32_t queue_index)
{
    const struct ggf_provider *p = ggfp_get(&gpuFenceProvider);
    return (p && p->epoch != 0u && p->epoch == epoch && queue_index < 2u) ? 1 : 0;
}

struct gg_uc_bo_slot {
    IOBufferMemoryDescriptor *mem;
    uint64_t iova;
    uint64_t size;
    uint32_t mappedEpoch;
    uint32_t flags;
};

class GiuliaGPUUserClient : public IOUserClient {
    OSDeclareDefaultStructors(GiuliaGPUUserClient)
    GiuliaGPU *gpuProvider;
    IOLock *clientLock;
    struct ggu_context *uabiCtx;
    struct gg_uc_bo_slot *boSlots;
    uint32_t contextId;
    bool clientReady;

    static int boAllocBacking(void *cookie, uint64_t aligned_size, uint64_t iova,
                              uint32_t flags, uint64_t *backing_id_out);
    static void boFreeBacking(void *cookie, uint64_t backing_id, uint64_t iova,
                              uint64_t aligned_size);
    static int readTimestampCb(void *cookie, uint64_t *ts_out);
    static int validateHwFenceCb(void *cookie, uint64_t epoch, uint32_t queue_index);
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
static_assert(sizeof(GiuliaGPUUserClient) <= 4096u, "GiuliaGPUUserClient exceeds 4 KiB");
OSDefineMetaClassAndStructors(GiuliaGPUUserClient, IOUserClient)

int GiuliaGPUUserClient::boAllocBacking(void *cookie, uint64_t aligned_size, uint64_t iova,
                                        uint32_t flags, uint64_t *backing_id_out)
{
    GiuliaGPUUserClient *self = static_cast<GiuliaGPUUserClient *>(cookie);
    if (!self || !self->boSlots || !self->gpuProvider || !backing_id_out)
        return GGU_ERR_INVAL;
    if (aligned_size == 0u || aligned_size > (uint64_t)GGU_UC_MAX_HOST_BO_BYTES)
        return GGU_ERR_OVERFLOW;

    uint32_t slot = GGU_MAX_BOS;
    for (uint32_t i = 0u; i < GGU_MAX_BOS; ++i) {
        if (!self->boSlots[i].mem) {
            slot = i;
            break;
        }
    }
    if (slot >= GGU_MAX_BOS)
        return GGU_ERR_NOSPC;

    bool writeCombine = (flags & GGU_BO_CACHED) == 0u;
    IOBufferMemoryDescriptor *mem = gpuAllocateHostMemory((size_t)aligned_size, writeCombine);
    if (!mem)
        return GGU_ERR_NOMEM;

    IOByteCount span = 0;
    uint64_t pa = mem->getPhysicalSegment(0, &span, kIOMemoryMapperNone);
    void *cpu = mem->getBytesNoCopy();
    if (!cpu || (pa & 4095u) != 0u || span < 4096u || pa >= (UINT64_C(1) << 36) ||
        (span >= aligned_size && aligned_size > (UINT64_C(1) << 36) - pa)) {
        OSSafeReleaseNULL(mem);
        return GGU_ERR_NOMEM;
    }
    memset(cpu, 0, (size_t)aligned_size);
    if (!giulia_gpu_cache_publish(cpu, (size_t)aligned_size)) {
        OSSafeReleaseNULL(mem);
        return GGU_ERR_IO;
    }

    uint32_t mappedEpoch = 0u;
    if (self->gpuProvider->isLiveOnline()) {
        int mrc = self->gpuProvider->liveMapBo(mem, aligned_size, iova, flags, &mappedEpoch);
        if (mrc != GGU_OK) {
            OSSafeReleaseNULL(mem);
            return mrc;
        }
    }

    self->boSlots[slot].mem = mem;
    self->boSlots[slot].iova = iova;
    self->boSlots[slot].size = aligned_size;
    self->boSlots[slot].mappedEpoch = mappedEpoch;
    self->boSlots[slot].flags = flags;
    *backing_id_out = (uint64_t)(slot + 1u);
    return GGU_OK;
}

void GiuliaGPUUserClient::boFreeBacking(void *cookie, uint64_t backing_id, uint64_t iova,
                                        uint64_t aligned_size)
{
    GiuliaGPUUserClient *self = static_cast<GiuliaGPUUserClient *>(cookie);
    (void)iova;
    (void)aligned_size;
    if (!self || !self->boSlots)
        return;
    if (backing_id >= 1u && backing_id <= (uint64_t)GGU_MAX_BOS) {
        uint32_t slot = (uint32_t)(backing_id - 1u);
        if (self->gpuProvider && self->boSlots[slot].mappedEpoch != 0u)
            self->gpuProvider->liveUnmapBo(self->boSlots[slot].iova,
                                           self->boSlots[slot].size,
                                           self->boSlots[slot].mappedEpoch);
        OSSafeReleaseNULL(self->boSlots[slot].mem);
        memset(&self->boSlots[slot], 0, sizeof(self->boSlots[slot]));
    }
}

int GiuliaGPUUserClient::readTimestampCb(void *cookie, uint64_t *ts_out)
{
    GiuliaGPU *gpu = static_cast<GiuliaGPU *>(cookie);
    return gpu ? gpu->uabiReadTimestamp(ts_out) : 1;
}

int GiuliaGPUUserClient::validateHwFenceCb(void *cookie, uint64_t epoch, uint32_t queue_index)
{
    GiuliaGPU *gpu = static_cast<GiuliaGPU *>(cookie);
    return gpu ? gpu->uabiValidateHwFenceEpoch(epoch, queue_index) : 0;
}

bool GiuliaGPUUserClient::initWithTask(task_t owningTask, void *securityID, UInt32 type)
{
    gpuProvider = NULL;
    clientLock = NULL;
    uabiCtx = NULL;
    boSlots = NULL;
    contextId = 0u;
    clientReady = false;
    return type == 0 && IOUserClient::initWithTask(owningTask, securityID, type);
}

bool GiuliaGPUUserClient::start(IOService *provider)
{
    if (!IOUserClient::start(provider))
        return false;
    gpuProvider = OSDynamicCast(GiuliaGPU, provider);
    if (!gpuProvider)
        return false;

    clientLock = IOLockAlloc();
    uabiCtx = (struct ggu_context *)IOMalloc(sizeof(*uabiCtx));
    boSlots = (struct gg_uc_bo_slot *)IOMalloc(sizeof(*boSlots) * GGU_MAX_BOS);
    if (!clientLock || !uabiCtx || !boSlots) {
        if (boSlots) { IOFree(boSlots, sizeof(*boSlots) * GGU_MAX_BOS); boSlots = NULL; }
        if (uabiCtx) { IOFree(uabiCtx, sizeof(*uabiCtx)); uabiCtx = NULL; }
        if (clientLock) { IOLockFree(clientLock); clientLock = NULL; }
        gpuProvider = NULL;
        return false;
    }
    memset(boSlots, 0, sizeof(*boSlots) * GGU_MAX_BOS);

    contextId = gpuProvider->allocUserContextId();
    if (ggu_ctx_init(uabiCtx, contextId, GG_A750_LIVE_VA_START,
                     GG_A750_LIVE_VA_SIZE, GGU_PAGE_SIZE) != GGU_OK) {
        IOFree(boSlots, sizeof(*boSlots) * GGU_MAX_BOS); boSlots = NULL;
        IOFree(uabiCtx, sizeof(*uabiCtx)); uabiCtx = NULL;
        IOLockFree(clientLock); clientLock = NULL;
        gpuProvider = NULL;
        return false;
    }

    clientReady = true;
    IOLog("GIULIA GPU UC: open ctx=%u hardware_ready=%u live=%u abi=%u\n",
          (unsigned)contextId, (unsigned)gpuProvider->isHardwareReady(),
          (unsigned)gpuProvider->isLiveOnline(), (unsigned)GGU_ABI_VERSION);
    return true;
}

void GiuliaGPUUserClient::teardownClient()
{
    if (!clientLock)
        return;
    IOLockLock(clientLock);
    if (clientReady && uabiCtx && uabiCtx->active) {
        struct ggu_bo_ops boOps = { this, boAllocBacking, boFreeBacking };
        uint32_t reclaimed = 0u;
        (void)ggu_ctx_teardown(uabiCtx, &boOps, &reclaimed);
        if (reclaimed > 0u)
            IOLog("GIULIA GPU UC: close ctx=%u reclaimed_bos=%u\n",
                  (unsigned)contextId, (unsigned)reclaimed);
    }
    if (boSlots) {
        for (uint32_t i = 0u; i < GGU_MAX_BOS; ++i) {
            if (gpuProvider && boSlots[i].mappedEpoch != 0u)
                gpuProvider->liveUnmapBo(boSlots[i].iova, boSlots[i].size, boSlots[i].mappedEpoch);
            OSSafeReleaseNULL(boSlots[i].mem);
            memset(&boSlots[i], 0, sizeof(boSlots[i]));
        }
    }
    clientReady = false;
    IOLockUnlock(clientLock);
}

IOReturn GiuliaGPUUserClient::clientClose()
{
    teardownClient();
    terminate();
    return kIOReturnSuccess;
}

void GiuliaGPUUserClient::stop(IOService *provider)
{
    teardownClient();
    gpuProvider = NULL;
    IOUserClient::stop(provider);
}

void GiuliaGPUUserClient::free()
{
    teardownClient();
    if (boSlots) {
        IOFree(boSlots, sizeof(*boSlots) * GGU_MAX_BOS);
        boSlots = NULL;
    }
    if (uabiCtx) {
        IOFree(uabiCtx, sizeof(*uabiCtx));
        uabiCtx = NULL;
    }
    if (clientLock) {
        IOLockFree(clientLock);
        clientLock = NULL;
    }
    gpuProvider = NULL;
    IOUserClient::free();
}

/* Keyed by BO handle (type == bo_handle) so iOS 16 userspace can call
 * IOConnectMapMemory64(connect, bo_handle, mach_task_self(), &addr, &size, kIOMapAnywhere)
 * to write real PM4 IB1 commands and read back GPU-written scratch BO results. */
IOReturn GiuliaGPUUserClient::clientMemoryForType(UInt32 type, IOOptionBits *options,
                                                  IOMemoryDescriptor **memory)
{
    if (!memory)
        return kIOReturnBadArgument;
    *memory = NULL;
    if (!clientLock)
        return kIOReturnNotReady;

    IOLockLock(clientLock);
    if (!clientReady || !uabiCtx || !boSlots) {
        IOLockUnlock(clientLock);
        return kIOReturnNotReady;
    }
    const struct ggu_bo *bo = ggu_ctx_find_bo_const(uabiCtx, (uint32_t)type);
    if (!bo || bo->backing_id < 1u || bo->backing_id > (uint64_t)GGU_MAX_BOS) {
        IOLockUnlock(clientLock);
        return kIOReturnNotFound;
    }
    uint32_t slot = (uint32_t)(bo->backing_id - 1u);
    IOBufferMemoryDescriptor *mem = boSlots[slot].mem;
    if (!mem) {
        IOLockUnlock(clientLock);
        return kIOReturnNotFound;
    }
    if (options)
        *options = (bo->flags & GGU_BO_CACHED) ? 0u : (IOOptionBits)kIOMapWriteCombineCache;
    mem->retain();
    *memory = mem;
    IOLockUnlock(clientLock);
    return kIOReturnSuccess;
}

IOReturn GiuliaGPUUserClient::dispatchLocked(uint32_t selector, IOExternalMethodArguments *args)
{
    if (!args)
        return kIOReturnBadArgument;
    size_t directOutCap = args->structureOutputSize;
    args->structureOutputSize = 0;

    if (!clientReady || !gpuProvider || !uabiCtx)
        return kIOReturnNotReady;
    if (!ggu_uc_selector_valid(selector))
        return kIOReturnUnsupported;
    if (args->scalarInputCount || args->scalarOutputCount)
        return kIOReturnBadArgument;

    uint8_t inBuf[sizeof(struct ggu_submit_ib_req)];
    uint8_t outBuf[sizeof(struct ggu_get_param_rsp)];
    static_assert(sizeof(inBuf) >= sizeof(struct ggu_get_param_req) &&
                  sizeof(inBuf) >= sizeof(struct ggu_gem_new_req) &&
                  sizeof(inBuf) >= sizeof(struct ggu_gem_info_req) &&
                  sizeof(inBuf) >= sizeof(struct ggu_gem_close_req) &&
                  sizeof(inBuf) >= sizeof(struct ggu_wait_fence_req) &&
                  sizeof(inBuf) >= sizeof(struct ggu_syncobj_import_req),
                  "inBuf must hold every UABI request");
    static_assert(sizeof(outBuf) >= sizeof(struct ggu_gem_new_rsp) &&
                  sizeof(outBuf) >= sizeof(struct ggu_gem_info_rsp) &&
                  sizeof(outBuf) >= sizeof(struct ggu_submit_ib_rsp) &&
                  sizeof(outBuf) >= sizeof(struct ggu_wait_fence_rsp) &&
                  sizeof(outBuf) >= sizeof(struct ggu_syncobj_import_rsp),
                  "outBuf must hold every UABI response");

    size_t inLen = args->structureInputDescriptor ?
                   (size_t)args->structureInputDescriptor->getLength() :
                   (size_t)args->structureInputSize;
    size_t outCap = args->structureOutputDescriptor ?
                    (size_t)args->structureOutputDescriptor->getLength() :
                    directOutCap;
    if (inLen > sizeof(inBuf) || outCap > sizeof(outBuf))
        return kIOReturnBadArgument;
    if (inLen > 0u) {
        if (args->structureInputDescriptor) {
            if (args->structureInputDescriptor->readBytes(0, inBuf, inLen) != inLen)
                return kIOReturnBadArgument;
        } else {
            if (!args->structureInput)
                return kIOReturnBadArgument;
            memcpy(inBuf, args->structureInput, inLen);
        }
    }
    if (outCap > 0u && !args->structureOutputDescriptor && !args->structureOutput)
        return kIOReturnBadArgument;

    struct ggu_device_info dev;
    ggu_device_info_init_a750v2(&dev);
    bool liveOnline = gpuProvider->isLiveOnline();
    if (liveOnline) {
        dev.va_start = GG_A750_LIVE_VA_START;
        dev.va_size = GG_A750_LIVE_VA_SIZE;
    }

    struct ggu_ring_state paramRing;
    ggu_zero_mem(&paramRing, sizeof(paramRing));
    paramRing.ring_ready = gpuProvider->isHardwareReady() ? 1u : 0u;

    struct ggu_ring_ops rops;
    ggu_zero_mem(&rops, sizeof(rops));
    rops.cookie = gpuProvider;
    rops.read_timestamp = readTimestampCb;

    struct ggu_bo_ops boOps = { this, boAllocBacking, boFreeBacking };
    struct ggu_syncobj_ops sops = { gpuProvider, validateHwFenceCb };

    size_t outUsed = 0u;
    int rc;
    if ((selector == GGU_SEL_SUBMIT_IB || selector == GGU_SEL_WAIT_FENCE) && liveOnline) {
        /* Publish userspace-written IB1 BO pages to RAM before ringing CP_RB_WPTR
         * so Adreno 750v2 SQE observes every dword written via IOConnectMapMemory64. */
        if (selector == GGU_SEL_SUBMIT_IB && inLen == sizeof(struct ggu_submit_ib_req) && boSlots) {
            uint32_t curEpoch = gpuProvider->liveEpoch();
            for (uint32_t s = 0u; s < GGU_MAX_BOS; ++s) {
                if (!boSlots[s].mem)
                    continue;
                /* Late-map any client BO allocated prior to gpu.a750.online */
                if (boSlots[s].mappedEpoch != curEpoch) {
                    uint32_t ep = 0u;
                    int mrc = gpuProvider->liveMapBo(boSlots[s].mem, boSlots[s].size,
                                                     boSlots[s].iova, boSlots[s].flags, &ep);
                    if (mrc != GGU_OK)
                        return gguStatusToIOReturn(mrc);
                    boSlots[s].mappedEpoch = ep;
                }
                void *cpu = boSlots[s].mem->getBytesNoCopy();
                if (cpu && !giulia_gpu_cache_publish(cpu, (size_t)boSlots[s].size))
                    return kIOReturnIOError;
            }
        }
        rc = gpuProvider->liveDispatchRing(uabiCtx, selector,
                                           inLen ? inBuf : NULL, inLen,
                                           outCap ? outBuf : NULL, outCap, &outUsed);
    } else {
        /* GET_PARAM reads live hardwareReady status safely anytime; SUBMIT_IB and
         * WAIT_FENCE return GGU_ERR_NOT_READY / kIOReturnNotReady while offline. */
        struct ggu_ring_state *dispatchRing = (selector == GGU_SEL_GET_PARAM) ? &paramRing : NULL;
        rc = ggu_uc_dispatch(&dev, dispatchRing, &rops, uabiCtx, &boOps, &sops,
                             selector, inLen ? inBuf : NULL, inLen,
                             outCap ? outBuf : NULL, outCap, &outUsed);
    }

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
    return gguStatusToIOReturn(rc);
}

IOReturn GiuliaGPUUserClient::externalMethod(uint32_t selector, IOExternalMethodArguments *args,
                                             IOExternalMethodDispatch *dispatch, OSObject *target,
                                             void *reference)
{
    (void)dispatch;
    (void)target;
    (void)reference;
    if (!clientLock) {
        if (args)
            args->structureOutputSize = 0;
        return kIOReturnNotReady;
    }
    IOLockLock(clientLock);
    IOReturn ret = dispatchLocked(selector, args);
    IOLockUnlock(clientLock);
    return ret;
}

IOReturn GiuliaGPU::newUserClient(task_t owningTask, void *securityID, UInt32 type,
                                  IOUserClient **handler)
{
    if (type != 0 || !handler)
        return kIOReturnBadArgument;
    GiuliaGPUUserClient *client = OSTypeAlloc(GiuliaGPUUserClient);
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

static IOReturn gguUcCallStruct(IOUserClient *uc, uint32_t selector,
                                const void *inBuf, size_t inLen,
                                void *outBuf, size_t outCap, size_t *outUsed)
{
    IOExternalMethodArguments args = {};
    args.structureInput = inBuf;
    args.structureInputSize = (uint32_t)inLen;
    args.structureOutput = outBuf;
    args.structureOutputSize = (uint32_t)outCap;
    IOReturn ret = uc->externalMethod(selector, &args, NULL, NULL, NULL);
    if (outUsed)
        *outUsed = (size_t)args.structureOutputSize;
    return ret;
}

static inline bool gguUcIovaInLiveAperture(uint64_t iova, uint64_t size)
{
    return size != 0u &&
           iova >= GG_A750_LIVE_VA_START &&
           iova < GG_A750_LIVE_VA_END &&
           size <= GG_A750_LIVE_VA_END - iova;
}

static bool gguUcGetParam(IOUserClient *uc, uint32_t param, struct ggu_get_param_rsp *rsp)
{
    struct ggu_get_param_req req;
    size_t used = 0u;
    memset(&req, 0, sizeof(req));
    req.param = param;
    if (gguUcCallStruct(uc, GGU_SEL_GET_PARAM, &req, sizeof(req),
                        rsp, sizeof(*rsp), &used) != kIOReturnSuccess)
        return false;
    return used == sizeof(*rsp) && rsp->param == param;
}

/* Explicit opt-in COM7 command `gpu.a750.uc_smoke`: exercises the real
 * GiuliaGPUUserClient IOKit dispatch layer end-to-end against the live
 * persistent Adreno 750v2 CB0/RB0 epoch (newUserClient -> GET_PARAM ->
 * GEM_NEW -> GEM_INFO -> clientMemoryForType -> SUBMIT_IB -> WAIT_FENCE ->
 * CPU readback -> GEM_CLOSE -> clientClose + release). */
int GiuliaGPU::a750UcSmokeCommand()
{
    int debug = 0;
    PE_parse_boot_argn("giulia_debug", &debug, sizeof(debug));
    if (!debug) {
        IOLog("GIULIA GPU A750 UC_SMOKE: rejected reason=debug-bootarg-required\n");
        return 1;
    }
    if (!hostPrepared || !firmwareVerified || !firmwareMap || !gpuTableMemory || !gpuRoot ||
        mode < 3 || firmwarePowerState != GGPH_PREPARED) {
        IOLog("GIULIA GPU A750 UC_SMOKE: rejected reason=power-or-host-not-prepared mode=%u prep=%u\n",
              mode, (unsigned)(firmwarePowerState == GGPH_PREPARED));
        return 1;
    }
    if (gmuFaulted || platformPoisoned) {
        IOLog("GIULIA GPU A750 UC_SMOKE: rejected reason=faulted-or-poisoned flt=%u psn=%u\n",
              (unsigned)gmuFaulted, (unsigned)platformPoisoned);
        return 1;
    }

    bool wasOnline = isLiveOnline();
    if (!wasOnline) {
        if (a750OnlineCommand() != 0 || !isLiveOnline()) {
            IOLog("GIULIA GPU A750 UC_SMOKE: result=fail chip=0x0 epoch=0 w0=0x0 w1=0x0 fence=0 bos=0 err=-8\n");
            return 1;
        }
    }

    uint32_t epoch = liveEpoch();
    uint32_t chipId = 0u, gmemSize = 0u, pageSize = 0u, maxBos = 0u;
    uint64_t vaStart = 0u, vaSize = 0u;
    uint32_t w0 = 0u, w1 = 0u, fence32 = 0u, elapsedUs = 0u;
    uint32_t bosAfter = 0u, tlbAfter = 0u;
    uint32_t smmuGfsr = 0u, cb0Fsr = 0u, rbbmIrq = 0u;
    uint64_t cb0Far = 0u;
    uint32_t smokeOk = 0u;
    int err = 0;

    IOUserClient *uc = NULL;
    struct ggu_gem_new_rsp ibBo, resBo;
    memset(&ibBo, 0, sizeof(ibBo));
    memset(&resBo, 0, sizeof(resBo));
    IOMemoryDescriptor *ibMem = NULL;
    IOMemoryDescriptor *resMem = NULL;

    IOReturn kr = newUserClient(kernel_task, NULL, 0u, &uc);
    if (kr != kIOReturnSuccess || !uc) {
        err = (int)kr;
        uc = NULL;
    }

    if (uc && err == 0) {
        struct ggu_get_param_rsp pAbi, pChip, pGmem, pVaStart, pVaSize, pReady, pPage, pMaxBos;
        if (!gguUcGetParam(uc, GGU_PARAM_ABI_VERSION, &pAbi) ||
            !gguUcGetParam(uc, GGU_PARAM_CHIP_ID, &pChip) ||
            !gguUcGetParam(uc, GGU_PARAM_GMEM_SIZE, &pGmem) ||
            !gguUcGetParam(uc, GGU_PARAM_VA_START, &pVaStart) ||
            !gguUcGetParam(uc, GGU_PARAM_VA_SIZE, &pVaSize) ||
            !gguUcGetParam(uc, GGU_PARAM_RING_READY, &pReady) ||
            !gguUcGetParam(uc, GGU_PARAM_PAGE_SIZE, &pPage) ||
            !gguUcGetParam(uc, GGU_PARAM_MAX_BOS, &pMaxBos)) {
            err = GGU_ERR_IO;
        } else {
            chipId = (uint32_t)pChip.value;
            gmemSize = (uint32_t)pGmem.value;
            vaStart = pVaStart.value;
            vaSize = pVaSize.value;
            pageSize = (uint32_t)pPage.value;
            maxBos = (uint32_t)pMaxBos.value;
            if (pAbi.value != (uint64_t)GGU_ABI_VERSION ||
                chipId != GGU_CHIP_ID ||
                epoch == 0u ||
                gmemSize != GGU_GMEM_SIZE_BYTES ||
                vaStart != GG_A750_LIVE_VA_START ||
                vaSize != GG_A750_LIVE_VA_SIZE ||
                pReady.value != 1u ||
                pageSize != GGU_PAGE_SIZE ||
                maxBos != GGU_MAX_BOS) {
                err = GGU_ERR_FAULT;
            }
        }
    }

    if (uc && err == 0) {
        struct ggu_gem_new_req nreq;
        size_t used = 0u;
        memset(&nreq, 0, sizeof(nreq));
        nreq.size = GGU_PAGE_SIZE;
        nreq.flags = GGU_BO_WC;
        if (gguUcCallStruct(uc, GGU_SEL_GEM_NEW, &nreq, sizeof(nreq),
                            &ibBo, sizeof(ibBo), &used) != kIOReturnSuccess ||
            used != sizeof(ibBo) || ibBo.handle == 0u ||
            !gguUcIovaInLiveAperture(ibBo.iova, ibBo.aligned_size)) {
            err = GGU_ERR_NOMEM;
        } else if (gguUcCallStruct(uc, GGU_SEL_GEM_NEW, &nreq, sizeof(nreq),
                                   &resBo, sizeof(resBo), &used) != kIOReturnSuccess ||
                   used != sizeof(resBo) || resBo.handle == 0u ||
                   !gguUcIovaInLiveAperture(resBo.iova, resBo.aligned_size)) {
            err = GGU_ERR_NOMEM;
        }
    }

    if (uc && err == 0) {
        struct ggu_gem_info_req ireq;
        struct ggu_gem_info_rsp irsp;
        size_t used = 0u;
        memset(&ireq, 0, sizeof(ireq));
        memset(&irsp, 0, sizeof(irsp));
        ireq.handle = resBo.handle;
        if (gguUcCallStruct(uc, GGU_SEL_GEM_INFO, &ireq, sizeof(ireq),
                            &irsp, sizeof(irsp), &used) != kIOReturnSuccess ||
            used != sizeof(irsp) || irsp.iova != resBo.iova || irsp.size != resBo.aligned_size) {
            err = GGU_ERR_FAULT;
        }
    }

    if (uc && err == 0) {
        IOOptionBits ibOpts = 0u, resOpts = 0u;
        if (uc->clientMemoryForType(ibBo.handle, &ibOpts, &ibMem) != kIOReturnSuccess || !ibMem ||
            uc->clientMemoryForType(resBo.handle, &resOpts, &resMem) != kIOReturnSuccess || !resMem) {
            err = GGU_ERR_NOMEM;
        } else {
            IOBufferMemoryDescriptor *ibBuf = OSDynamicCast(IOBufferMemoryDescriptor, ibMem);
            IOBufferMemoryDescriptor *resBuf = OSDynamicCast(IOBufferMemoryDescriptor, resMem);
            uint32_t *ibWords = ibBuf ? (uint32_t *)ibBuf->getBytesNoCopy() : NULL;
            volatile uint32_t *resWords = resBuf ? (volatile uint32_t *)resBuf->getBytesNoCopy() : NULL;
            if (!ibWords || !resWords ||
                ibMem->getLength() < (uint64_t)GGU_PAGE_SIZE ||
                resMem->getLength() < (uint64_t)GGU_PAGE_SIZE) {
                err = GGU_ERR_NOMEM;
            } else {
                uint32_t pos = 0u;
                resWords[0] = GG_A750_UABI_SMOKE_SENTINEL0;
                resWords[1] = GG_A750_UABI_SMOKE_SENTINEL1;
                if (ggu_pm4_emit_mem_write32(ibWords, 64u, &pos,
                                             resBo.iova + 0u, GG_A750_UABI_SMOKE_MAGIC0) != GGU_OK ||
                    ggu_pm4_emit_mem_write32(ibWords, 64u, &pos,
                                             resBo.iova + 4u, GG_A750_UABI_SMOKE_MAGIC1) != GGU_OK ||
                    ggu_pm4_emit_wait_mem_writes(ibWords, 64u, &pos) != GGU_OK) {
                    err = GGU_ERR_INVAL;
                } else if (!giulia_gpu_cache_publish((const void *)resWords, GGU_PAGE_SIZE) ||
                           !giulia_gpu_cache_publish(ibWords, GGU_PAGE_SIZE)) {
                    err = GGU_ERR_IO;
                } else {
                    gmuProbeBarrier();
                    struct ggu_submit_ib_req sreq;
                    struct ggu_submit_ib_rsp srsp;
                    size_t used = 0u;
                    memset(&sreq, 0, sizeof(sreq));
                    memset(&srsp, 0, sizeof(srsp));
                    sreq.nr_ibs = 1u;
                    sreq.flags = GGU_SUBMIT_FLAG_WAIT_IDLE;
                    sreq.ibs[0].iova = ibBo.iova;
                    sreq.ibs[0].bo_handle = ibBo.handle;
                    sreq.ibs[0].dwords = pos;
                    if (gguUcCallStruct(uc, GGU_SEL_SUBMIT_IB, &sreq, sizeof(sreq),
                                        &srsp, sizeof(srsp), &used) != kIOReturnSuccess ||
                        used != sizeof(srsp)) {
                        err = GGU_ERR_IO;
                    } else {
                        fence32 = srsp.fence_seq32;
                        struct ggu_wait_fence_req wreq;
                        struct ggu_wait_fence_rsp wrsp;
                        memset(&wreq, 0, sizeof(wreq));
                        memset(&wrsp, 0, sizeof(wrsp));
                        wreq.fence_seq64 = srsp.fence_seq64;
                        wreq.fence_seq32 = srsp.fence_seq32;
                        wreq.timeout_ns = UINT64_C(2000000000);
                        used = 0u;
                        if (gguUcCallStruct(uc, GGU_SEL_WAIT_FENCE, &wreq, sizeof(wreq),
                                            &wrsp, sizeof(wrsp), &used) != kIOReturnSuccess ||
                            used != sizeof(wrsp) || wrsp.signaled == 0u || wrsp.hung != 0u) {
                            err = GGU_ERR_TIMEOUT;
                        } else {
                            elapsedUs = wrsp.elapsed_us;
                            gmuProbeBarrier();
                            w0 = resWords[0];
                            w1 = resWords[1];
                            smokeOk = (w0 == GG_A750_UABI_SMOKE_MAGIC0 &&
                                       w1 == GG_A750_UABI_SMOKE_MAGIC1) ? 1u : 0u;
                            if (!smokeOk)
                                err = GGU_ERR_FAULT;
                        }
                    }
                }
            }
        }
    }

    OSSafeReleaseNULL(resMem);
    OSSafeReleaseNULL(ibMem);

    if (uc) {
        if (resBo.handle != 0u) {
            struct ggu_gem_close_req creq;
            size_t used = 0u;
            memset(&creq, 0, sizeof(creq));
            creq.handle = resBo.handle;
            if (gguUcCallStruct(uc, GGU_SEL_GEM_CLOSE, &creq, sizeof(creq),
                                NULL, 0u, &used) != kIOReturnSuccess && err == 0)
                err = GGU_ERR_IO;
        }
        if (ibBo.handle != 0u) {
            struct ggu_gem_close_req creq;
            size_t used = 0u;
            memset(&creq, 0, sizeof(creq));
            creq.handle = ibBo.handle;
            if (gguUcCallStruct(uc, GGU_SEL_GEM_CLOSE, &creq, sizeof(creq),
                                NULL, 0u, &used) != kIOReturnSuccess && err == 0)
                err = GGU_ERR_IO;
        }
        (void)uc->clientClose();
        uc->release();
        uc = NULL;
    }

    if (liveLock) {
        IOLockLock(liveLock);
        if (liveState && liveState->online) {
            (void)gg_a750_ring_capture_ao(&liveState->ringOps, &liveState->lastDiag);
            smmuGfsr = liveState->lastDiag.smmu_gfsr;
            cb0Fsr = liveState->lastDiag.cb0_fsr;
            cb0Far = liveState->lastDiag.cb0_far;
            rbbmIrq = liveState->lastDiag.rbbm_int_0_status;
            bosAfter = liveState->cb0.mapped_bos;
            tlbAfter = liveState->cb0.tlb_flushes;
        }
        IOLockUnlock(liveLock);
    }

    if (err == 0 && bosAfter != 0u)
        err = GGU_ERR_FAULT;

    if (!wasOnline && isLiveOnline())
        (void)a750OfflineCommand();

    IOLog("GIULIA GPU A750 UC_SMOKE: param chip=0x%x epoch=%u gmem=0x%x va=0x%llx+0x%llx page=%u max_bos=%u ib=0x%llx res=0x%llx\n",
          (unsigned)chipId, (unsigned)epoch, (unsigned)gmemSize,
          (unsigned long long)vaStart, (unsigned long long)vaSize,
          (unsigned)pageSize, (unsigned)maxBos,
          (unsigned long long)ibBo.iova, (unsigned long long)resBo.iova);
    IOLog("GIULIA GPU A750 UC_SMOKE: status smmu=0x%x cb0=0x%x far=0x%llx irq=0x%x tlb=%u elapsed=%uus kept_online=%u\n",
          (unsigned)smmuGfsr, (unsigned)cb0Fsr, (unsigned long long)cb0Far,
          (unsigned)rbbmIrq, (unsigned)tlbAfter, (unsigned)elapsedUs,
          (unsigned)(wasOnline && isLiveOnline()));
    IOLog("GIULIA GPU A750 UC_SMOKE: result=%s chip=0x%x epoch=%u w0=0x%x w1=0x%x fence=%u bos=%u err=%d\n",
          (err == 0 && smokeOk) ? "ok" : "fail",
          (unsigned)chipId, (unsigned)epoch, (unsigned)w0, (unsigned)w1,
          (unsigned)fence32, (unsigned)bosAfter, err);
    return (err == 0 && smokeOk) ? 0 : 1;
}

static void gguUcCloseBo(IOUserClient *uc, uint32_t handle, int *err)
{
    if (!uc || handle == 0u)
        return;
    struct ggu_gem_close_req creq;
    size_t used = 0u;
    memset(&creq, 0, sizeof(creq));
    creq.handle = handle;
    if (gguUcCallStruct(uc, GGU_SEL_GEM_CLOSE, &creq, sizeof(creq),
                        NULL, 0u, &used) != kIOReturnSuccess && err && *err == 0)
        *err = GGU_ERR_IO;
}

/* Explicit opt-in COM7 command `gpu.a750.uc_compute`: executes the verified
 * 64-thread Adreno 750v2 ir3 compute shader ("core", expected CRC 0xc5355dc9)
 * EXCLUSIVELY through the real GiuliaGPUUserClient UABI dispatch layer
 * (newUserClient -> GET_PARAM -> GEM_NEW -> GEM_INFO -> clientMemoryForType +
 * OSDynamicCast(IOBufferMemoryDescriptor) -> SUBMIT_IB -> WAIT_FENCE ->
 * CPU readback -> GEM_CLOSE -> clientClose + release). */
int GiuliaGPU::a750UcComputeCommand()
{
    int debug = 0;
    PE_parse_boot_argn("giulia_debug", &debug, sizeof(debug));
    if (!debug) {
        IOLog("GIULIA GPU A750 UC_COMPUTE: rejected reason=debug-bootarg-required\n");
        return 1;
    }
    if (!hostPrepared || !firmwareVerified || !firmwareMap || !gpuTableMemory || !gpuRoot ||
        mode < 3 || firmwarePowerState != GGPH_PREPARED) {
        IOLog("GIULIA GPU A750 UC_COMPUTE: rejected reason=power-or-host-not-prepared mode=%u prep=%u\n",
              mode, (unsigned)(firmwarePowerState == GGPH_PREPARED));
        return 1;
    }
    if (gmuFaulted || platformPoisoned) {
        IOLog("GIULIA GPU A750 UC_COMPUTE: rejected reason=faulted-or-poisoned flt=%u psn=%u\n",
              (unsigned)gmuFaulted, (unsigned)platformPoisoned);
        return 1;
    }

    bool wasOnline = isLiveOnline();
    if (!wasOnline) {
        if (a750OnlineCommand() != 0 || !isLiveOnline()) {
            IOLog("GIULIA GPU A750 UC_COMPUTE: result=fail chip=0x0 epoch=0 ok=0 mis=%u w0=0x0 wN=0x0 crc=0x0 fence=0 bos=0 err=-8\n",
                  (unsigned)GG_A750_CS_CORE_WORDS);
            return 1;
        }
    }

    uint32_t epoch = liveEpoch();
    uint32_t chipId = 0u, gmemSize = 0u, pageSize = 0u, maxBos = 0u;
    uint64_t vaStart = 0u, vaSize = 0u;
    uint32_t ibDwords = 0u, fence32 = 0u, elapsedUs = 0u;
    uint32_t coreOk = 0u, coreMis = GG_A750_CS_CORE_WORDS;
    uint32_t coreW0 = 0u, coreWN = 0u, coreCrc = 0u;
    uint32_t bosAfter = 0u, tlbAfter = 0u;
    uint32_t smmuGfsr = 0u, cb0Fsr = 0u, rbbmIrq = 0u;
    uint64_t cb0Far = 0u;
    int err = 0;

    IOUserClient *uc = NULL;
    struct ggu_gem_new_rsp ibBo, shBo, srcBo, dstBo;
    memset(&ibBo, 0, sizeof(ibBo));
    memset(&shBo, 0, sizeof(shBo));
    memset(&srcBo, 0, sizeof(srcBo));
    memset(&dstBo, 0, sizeof(dstBo));
    IOMemoryDescriptor *ibMem = NULL;
    IOMemoryDescriptor *shMem = NULL;
    IOMemoryDescriptor *srcMem = NULL;
    IOMemoryDescriptor *dstMem = NULL;

    IOReturn kr = newUserClient(kernel_task, NULL, 0u, &uc);
    if (kr != kIOReturnSuccess || !uc) {
        err = (int)kr;
        uc = NULL;
    }

    if (uc && err == 0) {
        struct ggu_get_param_rsp pAbi, pChip, pGmem, pVaStart, pVaSize, pReady, pPage, pMaxBos;
        if (!gguUcGetParam(uc, GGU_PARAM_ABI_VERSION, &pAbi) ||
            !gguUcGetParam(uc, GGU_PARAM_CHIP_ID, &pChip) ||
            !gguUcGetParam(uc, GGU_PARAM_GMEM_SIZE, &pGmem) ||
            !gguUcGetParam(uc, GGU_PARAM_VA_START, &pVaStart) ||
            !gguUcGetParam(uc, GGU_PARAM_VA_SIZE, &pVaSize) ||
            !gguUcGetParam(uc, GGU_PARAM_RING_READY, &pReady) ||
            !gguUcGetParam(uc, GGU_PARAM_PAGE_SIZE, &pPage) ||
            !gguUcGetParam(uc, GGU_PARAM_MAX_BOS, &pMaxBos)) {
            err = GGU_ERR_IO;
        } else {
            chipId = (uint32_t)pChip.value;
            gmemSize = (uint32_t)pGmem.value;
            vaStart = pVaStart.value;
            vaSize = pVaSize.value;
            pageSize = (uint32_t)pPage.value;
            maxBos = (uint32_t)pMaxBos.value;
            if (pAbi.value != (uint64_t)GGU_ABI_VERSION ||
                chipId != GGU_CHIP_ID ||
                epoch == 0u ||
                gmemSize != GGU_GMEM_SIZE_BYTES ||
                vaStart != GG_A750_LIVE_VA_START ||
                vaSize != GG_A750_LIVE_VA_SIZE ||
                pReady.value != 1u ||
                pageSize != GGU_PAGE_SIZE ||
                maxBos != GGU_MAX_BOS) {
                err = GGU_ERR_FAULT;
            }
        }
    }

    if (uc && err == 0) {
        struct ggu_gem_new_req nreq;
        size_t used = 0u;
        memset(&nreq, 0, sizeof(nreq));
        nreq.size = GG_A750_CS_BO_BYTES;
        nreq.flags = GGU_BO_WC;
        if (gguUcCallStruct(uc, GGU_SEL_GEM_NEW, &nreq, sizeof(nreq),
                            &ibBo, sizeof(ibBo), &used) != kIOReturnSuccess ||
            used != sizeof(ibBo) || ibBo.handle == 0u ||
            !gguUcIovaInLiveAperture(ibBo.iova, ibBo.aligned_size)) {
            err = GGU_ERR_NOMEM;
        } else if (gguUcCallStruct(uc, GGU_SEL_GEM_NEW, &nreq, sizeof(nreq),
                                   &shBo, sizeof(shBo), &used) != kIOReturnSuccess ||
                   used != sizeof(shBo) || shBo.handle == 0u ||
                   !gguUcIovaInLiveAperture(shBo.iova, shBo.aligned_size)) {
            err = GGU_ERR_NOMEM;
        } else if (gguUcCallStruct(uc, GGU_SEL_GEM_NEW, &nreq, sizeof(nreq),
                                   &srcBo, sizeof(srcBo), &used) != kIOReturnSuccess ||
                   used != sizeof(srcBo) || srcBo.handle == 0u ||
                   !gguUcIovaInLiveAperture(srcBo.iova, srcBo.aligned_size)) {
            err = GGU_ERR_NOMEM;
        } else if (gguUcCallStruct(uc, GGU_SEL_GEM_NEW, &nreq, sizeof(nreq),
                                   &dstBo, sizeof(dstBo), &used) != kIOReturnSuccess ||
                   used != sizeof(dstBo) || dstBo.handle == 0u ||
                   !gguUcIovaInLiveAperture(dstBo.iova, dstBo.aligned_size)) {
            err = GGU_ERR_NOMEM;
        }
    }

    if (uc && err == 0) {
        struct ggu_gem_info_req ireq;
        struct ggu_gem_info_rsp irsp;
        size_t used = 0u;
        memset(&ireq, 0, sizeof(ireq));
        memset(&irsp, 0, sizeof(irsp));
        ireq.handle = shBo.handle;
        if (gguUcCallStruct(uc, GGU_SEL_GEM_INFO, &ireq, sizeof(ireq),
                            &irsp, sizeof(irsp), &used) != kIOReturnSuccess ||
            used != sizeof(irsp) || irsp.iova != shBo.iova || irsp.size != shBo.aligned_size) {
            err = GGU_ERR_FAULT;
        } else {
            memset(&irsp, 0, sizeof(irsp));
            ireq.handle = dstBo.handle;
            used = 0u;
            if (gguUcCallStruct(uc, GGU_SEL_GEM_INFO, &ireq, sizeof(ireq),
                                &irsp, sizeof(irsp), &used) != kIOReturnSuccess ||
                used != sizeof(irsp) || irsp.iova != dstBo.iova || irsp.size != dstBo.aligned_size) {
                err = GGU_ERR_FAULT;
            }
        }
    }

    if (uc && err == 0) {
        IOOptionBits opts = 0u;
        if (uc->clientMemoryForType(ibBo.handle, &opts, &ibMem) != kIOReturnSuccess || !ibMem ||
            uc->clientMemoryForType(shBo.handle, &opts, &shMem) != kIOReturnSuccess || !shMem ||
            uc->clientMemoryForType(srcBo.handle, &opts, &srcMem) != kIOReturnSuccess || !srcMem ||
            uc->clientMemoryForType(dstBo.handle, &opts, &dstMem) != kIOReturnSuccess || !dstMem) {
            err = GGU_ERR_NOMEM;
        } else {
            IOBufferMemoryDescriptor *ibBuf = OSDynamicCast(IOBufferMemoryDescriptor, ibMem);
            IOBufferMemoryDescriptor *shBuf = OSDynamicCast(IOBufferMemoryDescriptor, shMem);
            IOBufferMemoryDescriptor *srcBuf = OSDynamicCast(IOBufferMemoryDescriptor, srcMem);
            IOBufferMemoryDescriptor *dstBuf = OSDynamicCast(IOBufferMemoryDescriptor, dstMem);
            uint32_t *ibWords = ibBuf ? (uint32_t *)ibBuf->getBytesNoCopy() : NULL;
            uint32_t *shWords = shBuf ? (uint32_t *)shBuf->getBytesNoCopy() : NULL;
            uint32_t *srcWords = srcBuf ? (uint32_t *)srcBuf->getBytesNoCopy() : NULL;
            volatile uint32_t *dstWords = dstBuf ? (volatile uint32_t *)dstBuf->getBytesNoCopy() : NULL;
            if (!ibWords || !shWords || !srcWords || !dstWords ||
                ibMem->getLength() < (uint64_t)GG_A750_CS_BO_BYTES ||
                shMem->getLength() < (uint64_t)GG_A750_CS_BO_BYTES ||
                srcMem->getLength() < (uint64_t)GG_A750_CS_BO_BYTES ||
                dstMem->getLength() < (uint64_t)GG_A750_CS_BO_BYTES) {
                err = GGU_ERR_NOMEM;
            } else {
                uint32_t pos = 0u;
                for (uint32_t i = 0u; i < GG_A750_CS_CORE_WORDS; ++i) {
                    srcWords[i] = gg_a750_compute_core_input(i);
                    dstWords[i] = GG_A750_CS_SENTINEL_CORE;
                }
                if (gg_a750_compute_build_core_shader(
                        shWords, GG_A750_CS_SHADER_DWORDS,
                        srcBo.iova, dstBo.iova,
                        GG_A750_CS_MUL_KEY, GG_A750_CS_XOR_KEY) != GGU_OK ||
                    gg_a750_compute_build_core_ib1(ibWords, 512u, &pos, shBo.iova, 1) != GGU_OK) {
                    err = GGU_ERR_INVAL;
                } else if (!giulia_gpu_cache_publish(shWords, GG_A750_CS_BO_BYTES) ||
                           !giulia_gpu_cache_publish(srcWords, GG_A750_CS_BO_BYTES) ||
                           !giulia_gpu_cache_publish((const void *)dstWords, GG_A750_CS_BO_BYTES) ||
                           !giulia_gpu_cache_publish(ibWords, GG_A750_CS_BO_BYTES)) {
                    err = GGU_ERR_IO;
                } else {
                    ibDwords = pos;
                    gmuProbeBarrier();
                    struct ggu_submit_ib_req sreq;
                    struct ggu_submit_ib_rsp srsp;
                    size_t used = 0u;
                    memset(&sreq, 0, sizeof(sreq));
                    memset(&srsp, 0, sizeof(srsp));
                    sreq.nr_ibs = 1u;
                    sreq.flags = GGU_SUBMIT_FLAG_WAIT_IDLE;
                    sreq.ibs[0].iova = ibBo.iova;
                    sreq.ibs[0].bo_handle = ibBo.handle;
                    sreq.ibs[0].dwords = pos;
                    if (gguUcCallStruct(uc, GGU_SEL_SUBMIT_IB, &sreq, sizeof(sreq),
                                        &srsp, sizeof(srsp), &used) != kIOReturnSuccess ||
                        used != sizeof(srsp)) {
                        err = GGU_ERR_IO;
                    } else {
                        fence32 = srsp.fence_seq32;
                        struct ggu_wait_fence_req wreq;
                        struct ggu_wait_fence_rsp wrsp;
                        memset(&wreq, 0, sizeof(wreq));
                        memset(&wrsp, 0, sizeof(wrsp));
                        wreq.fence_seq64 = srsp.fence_seq64;
                        wreq.fence_seq32 = srsp.fence_seq32;
                        wreq.timeout_ns = UINT64_C(2000000000);
                        used = 0u;
                        if (gguUcCallStruct(uc, GGU_SEL_WAIT_FENCE, &wreq, sizeof(wreq),
                                            &wrsp, sizeof(wrsp), &used) != kIOReturnSuccess ||
                            used != sizeof(wrsp) || wrsp.signaled == 0u || wrsp.hung != 0u) {
                            err = GGU_ERR_TIMEOUT;
                        } else {
                            elapsedUs = wrsp.elapsed_us;
                            gmuProbeBarrier();
                            coreW0 = dstWords[0];
                            coreWN = dstWords[GG_A750_CS_CORE_WORDS - 1u];
                            coreOk = (uint32_t)gg_a750_compute_verify_core_vol(
                                dstWords, GG_A750_CS_CORE_WORDS,
                                GG_A750_CS_MUL_KEY, GG_A750_CS_XOR_KEY,
                                &coreMis, NULL, NULL, &coreCrc);
                            if (!coreOk || coreMis != 0u ||
                                coreW0 != 0xb750c0deu ||
                                coreWN != 0xbefefbe4u ||
                                coreCrc != 0xc5355dc9u) {
                                coreOk = 0u;
                                err = GGU_ERR_FAULT;
                            }
                        }
                    }
                }
            }
        }
    }

    OSSafeReleaseNULL(dstMem);
    OSSafeReleaseNULL(srcMem);
    OSSafeReleaseNULL(shMem);
    OSSafeReleaseNULL(ibMem);

    if (uc) {
        gguUcCloseBo(uc, dstBo.handle, &err);
        gguUcCloseBo(uc, srcBo.handle, &err);
        gguUcCloseBo(uc, shBo.handle, &err);
        gguUcCloseBo(uc, ibBo.handle, &err);
        (void)uc->clientClose();
        uc->release();
        uc = NULL;
    }

    if (liveLock) {
        IOLockLock(liveLock);
        if (liveState && liveState->online) {
            (void)gg_a750_ring_capture_ao(&liveState->ringOps, &liveState->lastDiag);
            smmuGfsr = liveState->lastDiag.smmu_gfsr;
            cb0Fsr = liveState->lastDiag.cb0_fsr;
            cb0Far = liveState->lastDiag.cb0_far;
            rbbmIrq = liveState->lastDiag.rbbm_int_0_status;
            bosAfter = liveState->cb0.mapped_bos;
            tlbAfter = liveState->cb0.tlb_flushes;
        }
        IOLockUnlock(liveLock);
    }

    if (err == 0 && bosAfter != 0u)
        err = GGU_ERR_FAULT;

    if (!wasOnline && isLiveOnline())
        (void)a750OfflineCommand();

    IOLog("GIULIA GPU A750 UC_COMPUTE: param chip=0x%x epoch=%u gmem=0x%x va=0x%llx+0x%llx page=%u max_bos=%u\n",
          (unsigned)chipId, (unsigned)epoch, (unsigned)gmemSize,
          (unsigned long long)vaStart, (unsigned long long)vaSize,
          (unsigned)pageSize, (unsigned)maxBos);
    IOLog("GIULIA GPU A750 UC_COMPUTE: bo ib=0x%llx sh=0x%llx src=0x%llx dst=0x%llx dwords=%u\n",
          (unsigned long long)ibBo.iova, (unsigned long long)shBo.iova,
          (unsigned long long)srcBo.iova, (unsigned long long)dstBo.iova,
          (unsigned)ibDwords);
    IOLog("GIULIA GPU A750 UC_COMPUTE: status smmu=0x%x cb0=0x%x far=0x%llx irq=0x%x tlb=%u elapsed=%uus kept_online=%u\n",
          (unsigned)smmuGfsr, (unsigned)cb0Fsr, (unsigned long long)cb0Far,
          (unsigned)rbbmIrq, (unsigned)tlbAfter, (unsigned)elapsedUs,
          (unsigned)(wasOnline && isLiveOnline()));
    IOLog("GIULIA GPU A750 UC_COMPUTE: result=%s chip=0x%x epoch=%u ok=%u mis=%u w0=0x%x wN=0x%x crc=0x%x fence=%u bos=%u err=%d\n",
          (err == 0 && coreOk) ? "ok" : "fail",
          (unsigned)chipId, (unsigned)epoch, (unsigned)coreOk, (unsigned)coreMis,
          (unsigned)coreW0, (unsigned)coreWN, (unsigned)coreCrc,
          (unsigned)fence32, (unsigned)bosAfter, err);
    return (err == 0 && coreOk) ? 0 : 1;
}

#endif
