/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * libgiulia-gpu — iOS 16 arm64 Adreno 750v2 userspace submission library.
 */
#include <stdlib.h>
#include <string.h>
#include <mach/mach.h>
#include <IOKit/IOKitLib.h>

#include "libgiulia-gpu.h"

struct giulia_gpu_dev {
    io_connect_t conn;
};

static int query_param(io_connect_t conn, uint32_t param, uint64_t *val_out)
{
    struct ggu_get_param_req req;
    struct ggu_get_param_rsp rsp;
    size_t out_len = sizeof(rsp);
    kern_return_t kr;

    memset(&req, 0, sizeof(req));
    memset(&rsp, 0, sizeof(rsp));
    req.param = param;
    kr = IOConnectCallStructMethod(conn, GGU_SEL_GET_PARAM,
                                   &req, sizeof(req), &rsp, &out_len);
    if (kr != KERN_SUCCESS || out_len != sizeof(rsp))
        return GGU_ERR_INVAL;
    *val_out = rsp.value;
    return GGU_OK;
}

int giulia_gpu_open(giulia_gpu_dev_t **dev_out)
{
    io_service_t svc;
    io_connect_t conn = IO_OBJECT_NULL;
    giulia_gpu_dev_t *dev;
    kern_return_t kr;

    if (!dev_out)
        return GGU_ERR_INVAL;
    *dev_out = NULL;

    svc = IOServiceGetMatchingService(kIOMainPortDefault,
                                      IOServiceMatching("GiuliaGPU"));
    if (svc == IO_OBJECT_NULL)
        return GGU_ERR_NOT_READY;
    kr = IOServiceOpen(svc, mach_task_self(), 0u, &conn);
    IOObjectRelease(svc);
    if (kr != KERN_SUCCESS || conn == IO_OBJECT_NULL)
        return GGU_ERR_NOT_READY;

    dev = (giulia_gpu_dev_t *)calloc(1u, sizeof(*dev));
    if (!dev) {
        IOServiceClose(conn);
        return GGU_ERR_NOMEM;
    }
    dev->conn = conn;
    *dev_out = dev;
    return GGU_OK;
}

void giulia_gpu_close(giulia_gpu_dev_t *dev)
{
    if (!dev)
        return;
    if (dev->conn != IO_OBJECT_NULL)
        IOServiceClose(dev->conn);
    free(dev);
}

int giulia_gpu_get_info(giulia_gpu_dev_t *dev, struct giulia_gpu_info *info_out)
{
    if (!dev || !info_out)
        return GGU_ERR_INVAL;
    memset(info_out, 0, sizeof(*info_out));
    if (query_param(dev->conn, GGU_PARAM_CHIP_ID, &info_out->chip_id) != GGU_OK)
        return GGU_ERR_NOT_READY;
    (void)query_param(dev->conn, GGU_PARAM_GPU_ID, &info_out->gpu_id);
    (void)query_param(dev->conn, GGU_PARAM_GMEM_SIZE, &info_out->gmem_size);
    (void)query_param(dev->conn, GGU_PARAM_GMEM_BASE, &info_out->gmem_base);
    (void)query_param(dev->conn, GGU_PARAM_MAX_FREQ_HZ, &info_out->max_freq_hz);
    (void)query_param(dev->conn, GGU_PARAM_TIMESTAMP, &info_out->aon_timestamp_ticks);
    (void)query_param(dev->conn, GGU_PARAM_ABI_VERSION, &info_out->uabi_version);
    return GGU_OK;
}

int giulia_gpu_read_timestamp(giulia_gpu_dev_t *dev, uint64_t *ticks_out)
{
    if (!dev || !ticks_out)
        return GGU_ERR_INVAL;
    return query_param(dev->conn, GGU_PARAM_TIMESTAMP, ticks_out);
}

int giulia_gpu_bo_alloc(giulia_gpu_dev_t *dev, uint64_t size, uint32_t flags,
                        struct giulia_gpu_bo *bo_out)
{
    struct ggu_gem_new_req nreq;
    struct ggu_gem_new_rsp nrsp;
    struct ggu_gem_info_req ireq;
    struct ggu_gem_info_rsp irsp;
    mach_vm_address_t addr = 0u;
    mach_vm_size_t mapped_sz = 0u;
    size_t out_len;
    kern_return_t kr;

    if (!dev || !bo_out || size == 0u)
        return GGU_ERR_INVAL;
    memset(bo_out, 0, sizeof(*bo_out));

    memset(&nreq, 0, sizeof(nreq));
    memset(&nrsp, 0, sizeof(nrsp));
    nreq.size = size;
    nreq.flags = flags;
    out_len = sizeof(nrsp);
    kr = IOConnectCallStructMethod(dev->conn, GGU_SEL_GEM_NEW,
                                   &nreq, sizeof(nreq), &nrsp, &out_len);
    if (kr != KERN_SUCCESS || out_len != sizeof(nrsp) || nrsp.handle == 0u)
        return GGU_ERR_NOMEM;

    memset(&ireq, 0, sizeof(ireq));
    memset(&irsp, 0, sizeof(irsp));
    ireq.handle = nrsp.handle;
    out_len = sizeof(irsp);
    kr = IOConnectCallStructMethod(dev->conn, GGU_SEL_GEM_INFO,
                                   &ireq, sizeof(ireq), &irsp, &out_len);
    if (kr != KERN_SUCCESS || out_len != sizeof(irsp)) {
        struct ggu_gem_close_req creq = { nrsp.handle, 0u };
        size_t zero = 0u;
        (void)IOConnectCallStructMethod(dev->conn, GGU_SEL_GEM_CLOSE,
                                        &creq, sizeof(creq), NULL, &zero);
        return GGU_ERR_INVAL;
    }

    kr = IOConnectMapMemory64(dev->conn, nrsp.handle, mach_task_self(),
                              &addr, &mapped_sz, kIOMapAnywhere);
    if (kr != KERN_SUCCESS || addr == 0u || mapped_sz < irsp.size) {
        struct ggu_gem_close_req creq = { nrsp.handle, 0u };
        size_t zero = 0u;
        (void)IOConnectCallStructMethod(dev->conn, GGU_SEL_GEM_CLOSE,
                                        &creq, sizeof(creq), NULL, &zero);
        return GGU_ERR_NOMEM;
    }

    bo_out->handle = nrsp.handle;
    bo_out->gpu_va = irsp.iova;
    bo_out->size = irsp.size;
    bo_out->cpu_va = (void *)(uintptr_t)addr;
    return GGU_OK;
}

void giulia_gpu_bo_free(giulia_gpu_dev_t *dev, struct giulia_gpu_bo *bo)
{
    struct ggu_gem_close_req creq;
    size_t zero = 0u;

    if (!dev || !bo || bo->handle == 0u)
        return;
    if (bo->cpu_va)
        (void)IOConnectUnmapMemory64(dev->conn, bo->handle, mach_task_self(),
                                     (mach_vm_address_t)(uintptr_t)bo->cpu_va);
    creq.handle = bo->handle;
    creq.reserved = 0u;
    (void)IOConnectCallStructMethod(dev->conn, GGU_SEL_GEM_CLOSE,
                                    &creq, sizeof(creq), NULL, &zero);
    memset(bo, 0, sizeof(*bo));
}

int giulia_gpu_submit_ib1(giulia_gpu_dev_t *dev,
                          uint32_t ib_bo_handle,
                          uint64_t ib_gpu_va, uint32_t ib_dwords,
                          uint64_t wait_timeout_ns,
                          uint64_t *fence_out)
{
    struct ggu_submit_ib_req sreq;
    struct ggu_submit_ib_rsp srsp;
    size_t out_len;
    kern_return_t kr;

    if (!dev || ib_bo_handle == 0u || ib_dwords == 0u)
        return GGU_ERR_INVAL;

#if defined(__aarch64__)
    __asm__ volatile("dsb sy" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif

    memset(&sreq, 0, sizeof(sreq));
    memset(&srsp, 0, sizeof(srsp));
    sreq.nr_ibs = 1u;
    sreq.flags = GGU_SUBMIT_FLAG_FLUSH_CACHE | GGU_SUBMIT_FLAG_WAIT_IDLE;
    sreq.ibs[0].iova = ib_gpu_va;
    sreq.ibs[0].bo_handle = ib_bo_handle;
    sreq.ibs[0].dwords = ib_dwords;
    out_len = sizeof(srsp);
    kr = IOConnectCallStructMethod(dev->conn, GGU_SEL_SUBMIT_IB,
                                   &sreq, sizeof(sreq), &srsp, &out_len);
    if (kr != KERN_SUCCESS || out_len != sizeof(srsp) || srsp.fence_seq64 == 0u)
        return GGU_ERR_FAULT;
    if (fence_out)
        *fence_out = srsp.fence_seq64;

    if (wait_timeout_ns > 0u) {
        struct ggu_wait_fence_req wreq;
        struct ggu_wait_fence_rsp wrsp;
        memset(&wreq, 0, sizeof(wreq));
        memset(&wrsp, 0, sizeof(wrsp));
        wreq.fence_seq64 = srsp.fence_seq64;
        wreq.timeout_ns = wait_timeout_ns;
        out_len = sizeof(wrsp);
        kr = IOConnectCallStructMethod(dev->conn, GGU_SEL_WAIT_FENCE,
                                       &wreq, sizeof(wreq), &wrsp, &out_len);
        if (kr != KERN_SUCCESS || out_len != sizeof(wrsp) || wrsp.signaled == 0u)
            return GGU_ERR_TIMEOUT;
#if defined(__aarch64__)
        __asm__ volatile("dsb sy" ::: "memory");
#endif
    }
    return GGU_OK;
}
