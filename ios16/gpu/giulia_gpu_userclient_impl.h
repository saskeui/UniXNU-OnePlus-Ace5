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
    if (!cpu || (pa & 4095u) != 0u || span < 4096u || pa >= (UINT64_C(1) << 36)) {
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

#endif
