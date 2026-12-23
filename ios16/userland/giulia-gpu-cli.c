/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Standalone iOS 16 arm64 userspace proof-of-concept client for GiuliaGPU /
 * GiuliaGPUUserClient (Adreno 750v2, chip_id=0x43051401).
 *
 * Opens GiuliaGPU via IOServiceOpen, queries device parameters (GET_PARAM),
 * allocates two 16 KiB write-combine GEM BOs (GEM_NEW), verifies handle
 * metadata (GEM_INFO), maps both into the process via IOConnectMapMemory64,
 * submits a PM4 Type-7 CP_MEM_WRITE sequence (0xcafebabe / 0x1337c0de) via
 * SUBMIT_IB, waits for completion via WAIT_FENCE, verifies readback, and
 * releases all mappings, BOs, and the IOKit connection cleanly.
 *
 * Build standalone on macOS for /var/jb on iOS 16:
 *   ./build-gpu-cli.sh /path/to/new-output-dir
 */
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include <mach/mach.h>
#include <IOKit/IOKitLib.h>

#include "giulia_gpu_uabi.h"
#include "giulia_gpu_submit.h"

#ifndef kIOMainPortDefault
#define kIOMainPortDefault kIOMasterPortDefault
#endif

#define GIULIA_CLI_BO_BYTES    GGU_PAGE_SIZE
#define GIULIA_CLI_SENTINEL0   0xdead0001u
#define GIULIA_CLI_SENTINEL1   0xdead0002u
#define GIULIA_CLI_MAGIC0      0xcafebabeu
#define GIULIA_CLI_MAGIC1      0x1337c0deu
#define GIULIA_CLI_TIMEOUT_NS  UINT64_C(2000000000)

static void giulia_cli_barrier(void)
{
#if defined(__aarch64__)
    __asm__ volatile("dsb sy" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

static int giulia_cli_get_param(io_connect_t conn, uint32_t param,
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
    if (kr != KERN_SUCCESS || out_len != sizeof(*rsp_out) || rsp_out->param != param) {
        fprintf(stderr, "FAIL: GET_PARAM(%u) kr=0x%x out=%zu\n",
                (unsigned)param, (unsigned)kr, out_len);
        return -1;
    }
    return 0;
}

static int giulia_cli_gem_new(io_connect_t conn, uint64_t bytes, uint32_t flags,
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
        fprintf(stderr, "FAIL: GEM_NEW(%llu) kr=0x%x out=%zu\n",
                (unsigned long long)bytes, (unsigned)kr, out_len);
        return -1;
    }
    return 0;
}

static int giulia_cli_gem_info(io_connect_t conn, uint32_t handle,
                               struct ggu_gem_info_rsp *rsp_out)
{
    struct ggu_gem_info_req req;
    size_t out_len = sizeof(*rsp_out);
    kern_return_t kr;

    memset(&req, 0, sizeof(req));
    memset(rsp_out, 0, sizeof(*rsp_out));
    req.handle = handle;
    kr = IOConnectCallStructMethod(conn, GGU_SEL_GEM_INFO,
                                   &req, sizeof(req), rsp_out, &out_len);
    if (kr != KERN_SUCCESS || out_len != sizeof(*rsp_out) || rsp_out->handle != handle) {
        fprintf(stderr, "FAIL: GEM_INFO(%u) kr=0x%x out=%zu\n",
                (unsigned)handle, (unsigned)kr, out_len);
        return -1;
    }
    return 0;
}

static void giulia_cli_gem_close(io_connect_t conn, uint32_t handle)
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

int main(void)
{
    io_service_t svc = IO_OBJECT_NULL;
    io_connect_t conn = IO_OBJECT_NULL;
    struct ggu_get_param_rsp p_abi, p_chip, p_gmem, p_va_start, p_va_size, p_page, p_max_bos, p_ready;
    struct ggu_gem_new_rsp ib_bo, res_bo;
    struct ggu_gem_info_rsp res_info;
    mach_vm_address_t ib_addr = 0u, res_addr = 0u;
    mach_vm_size_t ib_size = 0u, res_size = 0u;
    struct ggu_submit_ib_req sreq;
    struct ggu_submit_ib_rsp srsp;
    struct ggu_wait_fence_req wreq;
    struct ggu_wait_fence_rsp wrsp;
    size_t out_len;
    kern_return_t kr;
    int rc = 1;

    memset(&ib_bo, 0, sizeof(ib_bo));
    memset(&res_bo, 0, sizeof(res_bo));

    svc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("GiuliaGPU"));
    if (svc == IO_OBJECT_NULL) {
        fprintf(stderr, "FAIL: GiuliaGPU service not found\n");
        return 1;
    }

    kr = IOServiceOpen(svc, mach_task_self(), 0u, &conn);
    (void)IOObjectRelease(svc);
    svc = IO_OBJECT_NULL;
    if (kr != KERN_SUCCESS || conn == IO_OBJECT_NULL) {
        fprintf(stderr, "FAIL: IOServiceOpen(GiuliaGPU) kr=0x%x\n", (unsigned)kr);
        return 1;
    }

    if (giulia_cli_get_param(conn, GGU_PARAM_ABI_VERSION, &p_abi) != 0 ||
        giulia_cli_get_param(conn, GGU_PARAM_CHIP_ID, &p_chip) != 0 ||
        giulia_cli_get_param(conn, GGU_PARAM_GMEM_SIZE, &p_gmem) != 0 ||
        giulia_cli_get_param(conn, GGU_PARAM_VA_START, &p_va_start) != 0 ||
        giulia_cli_get_param(conn, GGU_PARAM_VA_SIZE, &p_va_size) != 0 ||
        giulia_cli_get_param(conn, GGU_PARAM_PAGE_SIZE, &p_page) != 0 ||
        giulia_cli_get_param(conn, GGU_PARAM_MAX_BOS, &p_max_bos) != 0 ||
        giulia_cli_get_param(conn, GGU_PARAM_RING_READY, &p_ready) != 0) {
        goto cleanup;
    }

    printf("giulia-gpu-cli: abi=%llu chip=0x%08llx rev=%s gmem=0x%llx va=0x%llx+0x%llx page=%llu max_bos=%llu ready=%llu\n",
           (unsigned long long)p_abi.value,
           (unsigned long long)p_chip.value,
           p_chip.rev_name,
           (unsigned long long)p_gmem.value,
           (unsigned long long)p_va_start.value,
           (unsigned long long)p_va_size.value,
           (unsigned long long)p_page.value,
           (unsigned long long)p_max_bos.value,
           (unsigned long long)p_ready.value);

    if (p_abi.value != (uint64_t)GGU_ABI_VERSION || p_chip.value != (uint64_t)GGU_CHIP_ID) {
        fprintf(stderr, "FAIL: unexpected ABI/chip (abi=%llu chip=0x%08llx)\n",
                (unsigned long long)p_abi.value, (unsigned long long)p_chip.value);
        goto cleanup;
    }
    if (p_ready.value == 0u) {
        fprintf(stderr, "FAIL: GPU ring not ready (enable gpu.a750.online first)\n");
        goto cleanup;
    }

    if (giulia_cli_gem_new(conn, GIULIA_CLI_BO_BYTES, GGU_BO_WC, &ib_bo) != 0 ||
        giulia_cli_gem_new(conn, GIULIA_CLI_BO_BYTES, GGU_BO_WC, &res_bo) != 0) {
        goto cleanup;
    }
    if (giulia_cli_gem_info(conn, res_bo.handle, &res_info) != 0 ||
        res_info.iova != res_bo.iova || res_info.size != res_bo.aligned_size) {
        fprintf(stderr, "FAIL: GEM_INFO mismatch for res_bo=%u\n", (unsigned)res_bo.handle);
        goto cleanup;
    }

    kr = IOConnectMapMemory64(conn, ib_bo.handle, mach_task_self(),
                              &ib_addr, &ib_size, kIOMapAnywhere);
    if (kr != KERN_SUCCESS || ib_addr == 0u || ib_size < GIULIA_CLI_BO_BYTES) {
        fprintf(stderr, "FAIL: IOConnectMapMemory64(ib_bo=%u) kr=0x%x size=%llu\n",
                (unsigned)ib_bo.handle, (unsigned)kr, (unsigned long long)ib_size);
        goto cleanup;
    }
    kr = IOConnectMapMemory64(conn, res_bo.handle, mach_task_self(),
                              &res_addr, &res_size, kIOMapAnywhere);
    if (kr != KERN_SUCCESS || res_addr == 0u || res_size < GIULIA_CLI_BO_BYTES) {
        fprintf(stderr, "FAIL: IOConnectMapMemory64(res_bo=%u) kr=0x%x size=%llu\n",
                (unsigned)res_bo.handle, (unsigned)kr, (unsigned long long)res_size);
        goto cleanup;
    }

    {
        uint32_t *ib_words = GGU_PTR_CAST(uint32_t *, GGU_CAST(uintptr_t, ib_addr));
        volatile uint32_t *res_words = GGU_PTR_CAST(volatile uint32_t *, GGU_CAST(uintptr_t, res_addr));
        uint32_t pos = 0u;
        uint32_t w0, w1;

        res_words[0] = GIULIA_CLI_SENTINEL0;
        res_words[1] = GIULIA_CLI_SENTINEL1;

        if (ggu_pm4_emit_mem_write32(ib_words, 64u, &pos, res_bo.iova + 0u, GIULIA_CLI_MAGIC0) != GGU_OK ||
            ggu_pm4_emit_mem_write32(ib_words, 64u, &pos, res_bo.iova + 4u, GIULIA_CLI_MAGIC1) != GGU_OK ||
            ggu_pm4_emit_wait_mem_writes(ib_words, 64u, &pos) != GGU_OK) {
            fprintf(stderr, "FAIL: PM4 packet build failed\n");
            goto cleanup;
        }
        giulia_cli_barrier();

        memset(&sreq, 0, sizeof(sreq));
        memset(&srsp, 0, sizeof(srsp));
        sreq.nr_ibs = 1u;
        sreq.flags = GGU_SUBMIT_FLAG_WAIT_IDLE;
        sreq.ibs[0].iova = ib_bo.iova;
        sreq.ibs[0].bo_handle = ib_bo.handle;
        sreq.ibs[0].dwords = pos;

        out_len = sizeof(srsp);
        kr = IOConnectCallStructMethod(conn, GGU_SEL_SUBMIT_IB,
                                       &sreq, sizeof(sreq), &srsp, &out_len);
        if (kr != KERN_SUCCESS || out_len != sizeof(srsp)) {
            fprintf(stderr, "FAIL: SUBMIT_IB kr=0x%x out=%zu\n", (unsigned)kr, out_len);
            goto cleanup;
        }

        memset(&wreq, 0, sizeof(wreq));
        memset(&wrsp, 0, sizeof(wrsp));
        wreq.fence_seq64 = srsp.fence_seq64;
        wreq.fence_seq32 = srsp.fence_seq32;
        wreq.timeout_ns = GIULIA_CLI_TIMEOUT_NS;

        out_len = sizeof(wrsp);
        kr = IOConnectCallStructMethod(conn, GGU_SEL_WAIT_FENCE,
                                       &wreq, sizeof(wreq), &wrsp, &out_len);
        if (kr != KERN_SUCCESS || out_len != sizeof(wrsp) || wrsp.signaled == 0u || wrsp.hung != 0u) {
            fprintf(stderr, "FAIL: WAIT_FENCE kr=0x%x signaled=%u hung=%u done=%llu\n",
                    (unsigned)kr, (unsigned)wrsp.signaled, (unsigned)wrsp.hung,
                    (unsigned long long)wrsp.completed_seq64);
            goto cleanup;
        }

        giulia_cli_barrier();
        w0 = res_words[0];
        w1 = res_words[1];
        if (w0 != GIULIA_CLI_MAGIC0 || w1 != GIULIA_CLI_MAGIC1) {
            fprintf(stderr, "FAIL: readback mismatch w0=0x%08x w1=0x%08x\n",
                    (unsigned)w0, (unsigned)w1);
            goto cleanup;
        }

        printf("PASS: ib=0x%llx(%u dw) res=0x%llx fence=%llu wptr=%u elapsed=%uus w0=0x%08x w1=0x%08x\n",
               (unsigned long long)ib_bo.iova, (unsigned)pos,
               (unsigned long long)res_bo.iova,
               (unsigned long long)srsp.fence_seq64, (unsigned)srsp.wptr_after,
               (unsigned)wrsp.elapsed_us, (unsigned)w0, (unsigned)w1);
        rc = 0;
    }

cleanup:
    if (res_addr != 0u)
        (void)IOConnectUnmapMemory64(conn, res_bo.handle, mach_task_self(), res_addr);
    if (ib_addr != 0u)
        (void)IOConnectUnmapMemory64(conn, ib_bo.handle, mach_task_self(), ib_addr);
    giulia_cli_gem_close(conn, res_bo.handle);
    giulia_cli_gem_close(conn, ib_bo.handle);
    if (conn != IO_OBJECT_NULL)
        (void)IOServiceClose(conn);
    return rc;
}
