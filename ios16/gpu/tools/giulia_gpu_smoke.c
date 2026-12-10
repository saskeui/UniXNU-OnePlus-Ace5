/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Standalone ARM64 iOS 16 userspace Adreno 750v2 (SM8650) GPU smoke client
 * for Milestone G5B (`GiuliaGPU` / `GiuliaGPUUserClient`).
 *
 * Build on macOS for ARM64 iOS 16:
 *   xcrun -sdk iphoneos clang -arch arm64 -std=c11 -O2 -Wall -Wextra -Werror \
 *       -I ios16/gpu ios16/gpu/tools/giulia_gpu_smoke.c -framework IOKit -framework CoreFoundation \
 *       -o giulia_gpu_smoke
 *
 * Flow:
 *   1. Open IOKit service "GiuliaGPU" -> GiuliaGPUUserClient (type 0).
 *   2. Query GGU_SEL_GET_PARAM (abi_version, chip_id==0x43051401, gmem_size,
 *      va_start, va_size, hw_ready/ring_ready==1).
 *   3. Allocate 16 KiB IB1 BO + 16 KiB result BO via GGU_SEL_GEM_NEW.
 *   4. Map both BOs into task address space via IOConnectMapMemory64 (keyed by
 *      BO handle -> GiuliaGPUUserClient::clientMemoryForType).
 *   5. Seed negative sentinels in result BO and write real Adreno Gen7 PM4
 *      Type-7 CP_MEM_WRITE packets (0xCAFEBABE, 0x1337C0DE) + CP_WAIT_MEM_WRITES
 *      into IB1 BO.
 *   6. Submit IB1 via GGU_SEL_SUBMIT_IB and wait via GGU_SEL_WAIT_FENCE.
 *   7. Read back GPU-written result BO words, clean up mappings/BOs/connection,
 *      and print PASS / FAIL.
 *
 * Host mock tests define GIULIA_GPU_SMOKE_HOST_MOCK + GIULIA_GPU_SMOKE_NO_MAIN
 * and supply the 6 IOKit client hooks so this exact source runs end-to-end
 * against GiuliaGPU + GiuliaGPUUserClient + simulated Adreno SQE under ASan/UBSan.
 */
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "../giulia_gpu_uabi.h"
#include "../giulia_gpu_submit.h"

#define GIULIA_SMOKE_BO_BYTES    16384u
#define GIULIA_SMOKE_SENTINEL0   0xdead0001u
#define GIULIA_SMOKE_SENTINEL1   0xdead0002u
#define GIULIA_SMOKE_MAGIC0      0xcafebabeu
#define GIULIA_SMOKE_MAGIC1      0x1337c0deu
#define GIULIA_SMOKE_TIMEOUT_NS  UINT64_C(2000000000)

#ifndef GIULIA_GPU_SMOKE_HOST_MOCK
#include <mach/mach.h>
#include <IOKit/IOKitLib.h>
#ifndef kIOMainPortDefault
#define kIOMainPortDefault kIOMasterPortDefault
#endif
#else
/* Host mock IOKit client declarations (implemented by the test harness) */
typedef uint32_t io_service_t;
typedef uint32_t io_connect_t;
typedef uint32_t task_port_t;
typedef uint32_t IOOptionBits;
typedef int32_t  kern_return_t;
typedef uint64_t mach_vm_address_t;
typedef uint64_t mach_vm_size_t;
#define KERN_SUCCESS         0
#define IO_OBJECT_NULL       0u
#define kIOMainPortDefault   0u
#define kIOMapAnywhere       0x00000001u
#ifdef __cplusplus
extern "C" {
#endif
task_port_t   mach_task_self(void);
void         *IOServiceMatching(const char *name);
io_service_t  IOServiceGetMatchingService(uint32_t mainPort, void *matching);
kern_return_t IOObjectRelease(io_service_t object);
kern_return_t IOServiceOpen(io_service_t service, task_port_t owningTask,
                            uint32_t type, io_connect_t *connect);
kern_return_t IOServiceClose(io_connect_t connect);
kern_return_t IOConnectCallStructMethod(io_connect_t connection, uint32_t selector,
                                        const void *inputStruct, size_t inputStructCnt,
                                        void *outputStruct, size_t *outputStructCnt);
kern_return_t IOConnectMapMemory64(io_connect_t connect, uint32_t memoryType,
                                   task_port_t intoTask, mach_vm_address_t *atAddress,
                                   mach_vm_size_t *ofSize, IOOptionBits options);
kern_return_t IOConnectUnmapMemory64(io_connect_t connect, uint32_t memoryType,
                                     task_port_t fromTask, mach_vm_address_t atAddress);
#ifdef __cplusplus
}
#endif
#endif

static void giulia_smoke_barrier(void)
{
#if defined(__aarch64__)
    __asm__ volatile("dsb sy" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

static int giulia_smoke_get_param(io_connect_t conn, uint32_t param,
                                  struct ggu_get_param_rsp *rsp_out)
{
    struct ggu_get_param_req req;
    size_t out_len = sizeof(*rsp_out);
    kern_return_t kr;

    memset(&req, 0, sizeof(req));
    memset(rsp_out, 0, sizeof(*rsp_out));
    req.param = param;
    kr = IOConnectCallStructMethod(conn, GGU_SEL_GET_PARAM,
                                   &req, sizeof(req), rsp_out, &out_len);
    if (kr != KERN_SUCCESS || out_len != sizeof(*rsp_out)) {
        fprintf(stderr, "FAIL: GGU_SEL_GET_PARAM(param=%u) kr=0x%x out=%zu\n",
                (unsigned)param, (unsigned)kr, out_len);
        return -1;
    }
    return 0;
}

static int giulia_smoke_gem_new(io_connect_t conn, uint64_t bytes, uint32_t flags,
                                struct ggu_gem_new_rsp *rsp_out)
{
    struct ggu_gem_new_req req;
    size_t out_len = sizeof(*rsp_out);
    kern_return_t kr;

    memset(&req, 0, sizeof(req));
    memset(rsp_out, 0, sizeof(*rsp_out));
    req.size = bytes;
    req.flags = flags;
    kr = IOConnectCallStructMethod(conn, GGU_SEL_GEM_NEW,
                                   &req, sizeof(req), rsp_out, &out_len);
    if (kr != KERN_SUCCESS || out_len != sizeof(*rsp_out) || rsp_out->handle == 0u) {
        fprintf(stderr, "FAIL: GGU_SEL_GEM_NEW(bytes=%llu) kr=0x%x out=%zu\n",
                (unsigned long long)bytes, (unsigned)kr, out_len);
        return -1;
    }
    return 0;
}

static void giulia_smoke_gem_close(io_connect_t conn, uint32_t handle)
{
    struct ggu_gem_close_req req;
    size_t out_len = 0u;
    if (handle == 0u)
        return;
    memset(&req, 0, sizeof(req));
    req.handle = handle;
    (void)IOConnectCallStructMethod(conn, GGU_SEL_GEM_CLOSE,
                                    &req, sizeof(req), GGU_NULL, &out_len);
}

static int giulia_gpu_smoke_run(void)
{
    io_service_t svc = IO_OBJECT_NULL;
    io_connect_t conn = IO_OBJECT_NULL;
    struct ggu_get_param_rsp p_abi, p_chip, p_gmem, p_va_start, p_va_size, p_ready;
    struct ggu_gem_new_rsp ib_bo, res_bo;
    mach_vm_address_t ib_addr = 0u, res_addr = 0u;
    mach_vm_size_t ib_size = 0u, res_size = 0u;
    struct ggu_submit_ib_req sreq;
    struct ggu_submit_ib_rsp srsp;
    struct ggu_wait_fence_req wreq;
    struct ggu_wait_fence_rsp wrsp;
    size_t out_len;
    kern_return_t kr;
    int status = 1;

    memset(&ib_bo, 0, sizeof(ib_bo));
    memset(&res_bo, 0, sizeof(res_bo));

    svc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("GiuliaGPU"));
    if (svc == IO_OBJECT_NULL) {
        fprintf(stderr, "FAIL: IOServiceGetMatchingService(\"GiuliaGPU\") returned NULL\n");
        return 1;
    }

    kr = IOServiceOpen(svc, mach_task_self(), 0u, &conn);
    (void)IOObjectRelease(svc);
    svc = IO_OBJECT_NULL;
    if (kr != KERN_SUCCESS || conn == IO_OBJECT_NULL) {
        fprintf(stderr, "FAIL: IOServiceOpen(GiuliaGPU) kr=0x%x\n", (unsigned)kr);
        return 1;
    }

    if (giulia_smoke_get_param(conn, GGU_PARAM_ABI_VERSION, &p_abi) != 0 ||
        giulia_smoke_get_param(conn, GGU_PARAM_CHIP_ID, &p_chip) != 0 ||
        giulia_smoke_get_param(conn, GGU_PARAM_GMEM_SIZE, &p_gmem) != 0 ||
        giulia_smoke_get_param(conn, GGU_PARAM_VA_START, &p_va_start) != 0 ||
        giulia_smoke_get_param(conn, GGU_PARAM_VA_SIZE, &p_va_size) != 0 ||
        giulia_smoke_get_param(conn, GGU_PARAM_RING_READY, &p_ready) != 0) {
        goto cleanup;
    }

    printf("GIULIA GPU SMOKE: abi=%llu chip_id=0x%08llx rev=%s gmem=0x%llx va=0x%llx+0x%llx hw_ready=%llu\n",
           (unsigned long long)p_abi.value,
           (unsigned long long)p_chip.value,
           p_chip.rev_name,
           (unsigned long long)p_gmem.value,
           (unsigned long long)p_va_start.value,
           (unsigned long long)p_va_size.value,
           (unsigned long long)p_ready.value);

    if (p_chip.value != GGU_CHIP_ID) {
        fprintf(stderr, "FAIL: unexpected chip_id=0x%08llx (expected 0x%08x)\n",
                (unsigned long long)p_chip.value, (unsigned)GGU_CHIP_ID);
        goto cleanup;
    }
    if (p_ready.value == 0u) {
        fprintf(stderr, "FAIL: hw_ready=0 (run COM7 `gpu.a750.online` first)\n");
        goto cleanup;
    }

    if (giulia_smoke_gem_new(conn, GIULIA_SMOKE_BO_BYTES, GGU_BO_WC, &ib_bo) != 0 ||
        giulia_smoke_gem_new(conn, GIULIA_SMOKE_BO_BYTES, GGU_BO_WC, &res_bo) != 0) {
        goto cleanup;
    }

    kr = IOConnectMapMemory64(conn, ib_bo.handle, mach_task_self(),
                              &ib_addr, &ib_size, kIOMapAnywhere);
    if (kr != KERN_SUCCESS || ib_addr == 0u || ib_size < GIULIA_SMOKE_BO_BYTES) {
        fprintf(stderr, "FAIL: IOConnectMapMemory64(ib_bo=%u) kr=0x%x size=%llu\n",
                (unsigned)ib_bo.handle, (unsigned)kr, (unsigned long long)ib_size);
        goto cleanup;
    }

    kr = IOConnectMapMemory64(conn, res_bo.handle, mach_task_self(),
                              &res_addr, &res_size, kIOMapAnywhere);
    if (kr != KERN_SUCCESS || res_addr == 0u || res_size < GIULIA_SMOKE_BO_BYTES) {
        fprintf(stderr, "FAIL: IOConnectMapMemory64(res_bo=%u) kr=0x%x size=%llu\n",
                (unsigned)res_bo.handle, (unsigned)kr, (unsigned long long)res_size);
        goto cleanup;
    }

    {
        uint32_t *ib_words = GGU_PTR_CAST(uint32_t *, GGU_CAST(uintptr_t, ib_addr));
        volatile uint32_t *res_words = GGU_PTR_CAST(volatile uint32_t *, GGU_CAST(uintptr_t, res_addr));
        uint32_t pos = 0u;
        uint32_t r0, r1;

        res_words[0] = GIULIA_SMOKE_SENTINEL0;
        res_words[1] = GIULIA_SMOKE_SENTINEL1;

        if (ggu_pm4_emit_mem_write32(ib_words, 64u, &pos, res_bo.iova + 0u, GIULIA_SMOKE_MAGIC0) != GGU_OK ||
            ggu_pm4_emit_mem_write32(ib_words, 64u, &pos, res_bo.iova + 4u, GIULIA_SMOKE_MAGIC1) != GGU_OK ||
            ggu_pm4_emit_wait_mem_writes(ib_words, 64u, &pos) != GGU_OK) {
            fprintf(stderr, "FAIL: PM4 IB1 packet encoding failed\n");
            goto cleanup;
        }
        giulia_smoke_barrier();

        memset(&sreq, 0, sizeof(sreq));
        memset(&srsp, 0, sizeof(srsp));
        sreq.nr_ibs = 1u;
        sreq.flags = GGU_SUBMIT_FLAG_WAIT_IDLE;
        sreq.ibs[0].iova = ib_bo.iova;
        sreq.ibs[0].bo_handle = ib_bo.handle;
        sreq.ibs[0].dwords = pos;
        sreq.ibs[0].offset_bytes = 0u;
        sreq.ibs[0].flags = 0u;

        out_len = sizeof(srsp);
        kr = IOConnectCallStructMethod(conn, GGU_SEL_SUBMIT_IB,
                                       &sreq, sizeof(sreq), &srsp, &out_len);
        if (kr != KERN_SUCCESS || out_len != sizeof(srsp)) {
            fprintf(stderr, "FAIL: GGU_SEL_SUBMIT_IB kr=0x%x out=%zu\n", (unsigned)kr, out_len);
            goto cleanup;
        }

        memset(&wreq, 0, sizeof(wreq));
        memset(&wrsp, 0, sizeof(wrsp));
        wreq.fence_seq64 = srsp.fence_seq64;
        wreq.fence_seq32 = srsp.fence_seq32;
        wreq.timeout_ns = GIULIA_SMOKE_TIMEOUT_NS;
        wreq.flags = 0u;

        out_len = sizeof(wrsp);
        kr = IOConnectCallStructMethod(conn, GGU_SEL_WAIT_FENCE,
                                       &wreq, sizeof(wreq), &wrsp, &out_len);
        if (kr != KERN_SUCCESS || out_len != sizeof(wrsp) || wrsp.signaled == 0u || wrsp.hung != 0u) {
            fprintf(stderr, "FAIL: GGU_SEL_WAIT_FENCE kr=0x%x signaled=%u hung=%u done=%llu\n",
                    (unsigned)kr, (unsigned)wrsp.signaled, (unsigned)wrsp.hung,
                    (unsigned long long)wrsp.completed_seq64);
            goto cleanup;
        }

        giulia_smoke_barrier();
        r0 = res_words[0];
        r1 = res_words[1];
        if (r0 != GIULIA_SMOKE_MAGIC0 || r1 != GIULIA_SMOKE_MAGIC1) {
            fprintf(stderr, "FAIL: result mismatch w0=0x%08x (exp 0x%08x) w1=0x%08x (exp 0x%08x)\n",
                    (unsigned)r0, (unsigned)GIULIA_SMOKE_MAGIC0,
                    (unsigned)r1, (unsigned)GIULIA_SMOKE_MAGIC1);
            goto cleanup;
        }

        printf("PASS: ib_bo=%u@0x%llx(%u dw) res_bo=%u@0x%llx fence=%llu wptr=%u elapsed=%uus w0=0x%08x w1=0x%08x\n",
               (unsigned)ib_bo.handle, (unsigned long long)ib_bo.iova, (unsigned)pos,
               (unsigned)res_bo.handle, (unsigned long long)res_bo.iova,
               (unsigned long long)srsp.fence_seq64, (unsigned)srsp.wptr_after,
               (unsigned)wrsp.elapsed_us, (unsigned)r0, (unsigned)r1);
        status = 0;
    }

cleanup:
    if (res_addr != 0u)
        (void)IOConnectUnmapMemory64(conn, res_bo.handle, mach_task_self(), res_addr);
    if (ib_addr != 0u)
        (void)IOConnectUnmapMemory64(conn, ib_bo.handle, mach_task_self(), ib_addr);
    giulia_smoke_gem_close(conn, res_bo.handle);
    giulia_smoke_gem_close(conn, ib_bo.handle);
    if (conn != IO_OBJECT_NULL)
        (void)IOServiceClose(conn);
    return status;
}

#ifndef GIULIA_GPU_SMOKE_NO_MAIN
int main(void)
{
    return giulia_gpu_smoke_run();
}
#endif
