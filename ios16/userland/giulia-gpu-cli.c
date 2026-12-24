/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Standalone iOS 16 arm64 userspace CLI for GiuliaGPU / GiuliaGPUUserClient
 * (Adreno 750v2, chip_id=0x43051401).
 *
 * Subcommands:
 *   (none) | smoke : 2-BO CP_MEM_WRITE (0xcafebabe / 0x1337c0de) round-trip
 *   info           : query and print all GGU_PARAM_* device capabilities and
 *                    live 64-bit 19.2 MHz GPU ALWAYS_ON_COUNTER timestamp
 *   compute        : 4-BO 64-thread A750v2 ir3 compute shader dispatch
 *                    (verifies all 64 dwords: w0=0xb750c0de, wN=0xbefefbe4,
 *                    crc=0xc5355dc9)
 *   bench [iters]  : timed multi-dispatch A750v2 ir3 compute throughput
 *                    benchmark using live 19.2 MHz ALWAYS_ON_COUNTER ticks
 *
 * Build standalone on macOS for /var/jb on iOS 16:
 *   ./build-gpu-cli.sh /path/to/new-output-dir
 */
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <mach/mach.h>
#include <IOKit/IOKitLib.h>

#include "giulia_gpu_uabi.h"
#include "giulia_gpu_submit.h"
#include "giulia_gpu_a750_compute.h"

#define GIULIA_CLI_BO_BYTES          GGU_PAGE_SIZE
#define GIULIA_CLI_SENTINEL0         0xdead0001u
#define GIULIA_CLI_SENTINEL1         0xdead0002u
#define GIULIA_CLI_MAGIC0            0xcafebabeu
#define GIULIA_CLI_MAGIC1            0x1337c0deu
#define GIULIA_CLI_COMPUTE_W0        0xb750c0deu
#define GIULIA_CLI_COMPUTE_WN        0xbefefbe4u
#define GIULIA_CLI_COMPUTE_CRC       0xc5355dc9u
#define GIULIA_CLI_TIMEOUT_NS        UINT64_C(2000000000)
#define GIULIA_CLI_BENCH_DEF_ITERS   20u
#define GIULIA_CLI_BENCH_MAX_ITERS   500u
#define GIULIA_CLI_AON_HZ            UINT64_C(19200000)

static void giulia_cli_barrier(void)
{
#if defined(__aarch64__)
    __asm__ volatile("dsb sy" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

static void giulia_cli_usage(FILE *out, const char *argv0)
{
    const char *prog = (argv0 && argv0[0] != '\0') ? argv0 : "giulia-gpu-cli";
    fprintf(out,
            "usage: %s [info|smoke|compute|bench [iters]]\n"
            "  info          query all GGU_PARAM_* values and live 19.2 MHz timestamp\n"
            "  smoke         run 2-BO CP_MEM_WRITE verification (default when omitted)\n"
            "  compute       run 4-BO 64-thread A750v2 ir3 compute shader verification\n"
            "  bench [iters] run timed multi-dispatch ir3 compute benchmark (1..%u, default %u)\n",
            prog, (unsigned)GIULIA_CLI_BENCH_MAX_ITERS, (unsigned)GIULIA_CLI_BENCH_DEF_ITERS);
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
    rsp_out->rev_name[sizeof(rsp_out->rev_name) - 1u] = '\0';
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

static int giulia_cli_map_bo(io_connect_t conn, const char *name,
                             uint32_t handle, uint64_t min_bytes,
                             mach_vm_address_t *addr_out, mach_vm_size_t *size_out)
{
    mach_vm_address_t addr = 0u;
    mach_vm_size_t size = 0u;
    kern_return_t kr;

    *addr_out = 0u;
    *size_out = 0u;
    kr = IOConnectMapMemory64(conn, handle, mach_task_self(),
                              &addr, &size, kIOMapAnywhere);
    if (kr != KERN_SUCCESS || addr == 0u || size < min_bytes) {
        fprintf(stderr, "FAIL: IOConnectMapMemory64(%s=%u) kr=0x%x size=%llu\n",
                name, (unsigned)handle, (unsigned)kr, (unsigned long long)size);
        return -1;
    }
    *addr_out = addr;
    *size_out = size;
    return 0;
}

static int giulia_cli_submit_and_wait(io_connect_t conn,
                                      uint32_t ib_handle, uint64_t ib_iova,
                                      uint32_t ib_dwords,
                                      struct ggu_submit_ib_rsp *srsp_out,
                                      struct ggu_wait_fence_rsp *wrsp_out)
{
    struct ggu_submit_ib_req sreq;
    struct ggu_wait_fence_req wreq;
    size_t out_len;
    kern_return_t kr;

    memset(&sreq, 0, sizeof(sreq));
    memset(srsp_out, 0, sizeof(*srsp_out));
    sreq.nr_ibs = 1u;
    sreq.flags = GGU_SUBMIT_FLAG_WAIT_IDLE;
    sreq.ibs[0].iova = ib_iova;
    sreq.ibs[0].bo_handle = ib_handle;
    sreq.ibs[0].dwords = ib_dwords;

    out_len = sizeof(*srsp_out);
    kr = IOConnectCallStructMethod(conn, GGU_SEL_SUBMIT_IB,
                                   &sreq, sizeof(sreq), srsp_out, &out_len);
    if (kr != KERN_SUCCESS || out_len != sizeof(*srsp_out)) {
        fprintf(stderr, "FAIL: SUBMIT_IB kr=0x%x out=%zu\n", (unsigned)kr, out_len);
        return -1;
    }

    memset(&wreq, 0, sizeof(wreq));
    memset(wrsp_out, 0, sizeof(*wrsp_out));
    wreq.fence_seq64 = srsp_out->fence_seq64;
    wreq.fence_seq32 = srsp_out->fence_seq32;
    wreq.timeout_ns = GIULIA_CLI_TIMEOUT_NS;

    out_len = sizeof(*wrsp_out);
    kr = IOConnectCallStructMethod(conn, GGU_SEL_WAIT_FENCE,
                                   &wreq, sizeof(wreq), wrsp_out, &out_len);
    if (kr != KERN_SUCCESS || out_len != sizeof(*wrsp_out) ||
        wrsp_out->signaled == 0u || wrsp_out->hung != 0u) {
        fprintf(stderr, "FAIL: WAIT_FENCE kr=0x%x signaled=%u hung=%u done=%llu\n",
                (unsigned)kr, (unsigned)wrsp_out->signaled, (unsigned)wrsp_out->hung,
                (unsigned long long)wrsp_out->completed_seq64);
        return -1;
    }
    return 0;
}

static int giulia_cli_check_ready(io_connect_t conn)
{
    struct ggu_get_param_rsp p_abi, p_chip, p_gmem, p_va_start, p_va_size, p_page, p_max_bos, p_ready;

    if (giulia_cli_get_param(conn, GGU_PARAM_ABI_VERSION, &p_abi) != 0 ||
        giulia_cli_get_param(conn, GGU_PARAM_CHIP_ID, &p_chip) != 0 ||
        giulia_cli_get_param(conn, GGU_PARAM_GMEM_SIZE, &p_gmem) != 0 ||
        giulia_cli_get_param(conn, GGU_PARAM_VA_START, &p_va_start) != 0 ||
        giulia_cli_get_param(conn, GGU_PARAM_VA_SIZE, &p_va_size) != 0 ||
        giulia_cli_get_param(conn, GGU_PARAM_PAGE_SIZE, &p_page) != 0 ||
        giulia_cli_get_param(conn, GGU_PARAM_MAX_BOS, &p_max_bos) != 0 ||
        giulia_cli_get_param(conn, GGU_PARAM_RING_READY, &p_ready) != 0) {
        return -1;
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
        return -1;
    }
    if (p_ready.value == 0u) {
        fprintf(stderr, "FAIL: GPU ring not ready (enable gpu.a750.online first)\n");
        return -1;
    }
    return 0;
}

static int giulia_cli_cmd_info(io_connect_t conn)
{
    struct ggu_get_param_rsp vals[GGU_PARAM_COUNT];
    uint32_t p;

    for (p = 0u; p < (uint32_t)GGU_PARAM_COUNT; ++p) {
        if (giulia_cli_get_param(conn, p, &vals[p]) != 0)
            return 1;
    }

    printf("giulia-gpu-cli info:\n");
    printf("  abi_version = %llu\n", (unsigned long long)vals[GGU_PARAM_ABI_VERSION].value);
    printf("  chip_id     = 0x%08llx\n", (unsigned long long)vals[GGU_PARAM_CHIP_ID].value);
    printf("  gpu_id      = %llu\n", (unsigned long long)vals[GGU_PARAM_GPU_ID].value);
    printf("  rev_id      = 0x%08llx (%s)\n",
           (unsigned long long)vals[GGU_PARAM_REV_ID].value,
           vals[GGU_PARAM_REV_ID].rev_name);
    printf("  gmem_base   = 0x%016llx\n", (unsigned long long)vals[GGU_PARAM_GMEM_BASE].value);
    printf("  gmem_size   = 0x%08llx (%llu bytes)\n",
           (unsigned long long)vals[GGU_PARAM_GMEM_SIZE].value,
           (unsigned long long)vals[GGU_PARAM_GMEM_SIZE].value);
    printf("  va_start    = 0x%016llx\n", (unsigned long long)vals[GGU_PARAM_VA_START].value);
    printf("  va_size     = 0x%016llx\n", (unsigned long long)vals[GGU_PARAM_VA_SIZE].value);
    printf("  max_freq_hz = %llu\n", (unsigned long long)vals[GGU_PARAM_MAX_FREQ_HZ].value);
    printf("  ring_ready  = %llu\n", (unsigned long long)vals[GGU_PARAM_RING_READY].value);
    printf("  timestamp   = 0x%016llx (%llu ticks)\n",
           (unsigned long long)vals[GGU_PARAM_TIMESTAMP].value,
           (unsigned long long)vals[GGU_PARAM_TIMESTAMP].value);
    printf("  fence_abi   = %llu\n", (unsigned long long)vals[GGU_PARAM_FENCE_ABI].value);
    printf("  max_bos     = %llu\n", (unsigned long long)vals[GGU_PARAM_MAX_BOS].value);
    printf("  max_ibs     = %llu\n", (unsigned long long)vals[GGU_PARAM_MAX_IBS].value);
    printf("  page_size   = %llu\n", (unsigned long long)vals[GGU_PARAM_PAGE_SIZE].value);
    return 0;
}

static int giulia_cli_cmd_smoke(io_connect_t conn)
{
    struct ggu_gem_new_rsp ib_bo, res_bo;
    struct ggu_gem_info_rsp res_info;
    mach_vm_address_t ib_addr = 0u, res_addr = 0u;
    mach_vm_size_t ib_size = 0u, res_size = 0u;
    struct ggu_submit_ib_rsp srsp;
    struct ggu_wait_fence_rsp wrsp;
    int rc = 1;

    memset(&ib_bo, 0, sizeof(ib_bo));
    memset(&res_bo, 0, sizeof(res_bo));

    if (giulia_cli_check_ready(conn) != 0)
        goto cleanup;

    if (giulia_cli_gem_new(conn, GIULIA_CLI_BO_BYTES, GGU_BO_WC, &ib_bo) != 0 ||
        giulia_cli_gem_new(conn, GIULIA_CLI_BO_BYTES, GGU_BO_WC, &res_bo) != 0) {
        goto cleanup;
    }
    if (giulia_cli_gem_info(conn, res_bo.handle, &res_info) != 0 ||
        res_info.iova != res_bo.iova || res_info.size != res_bo.aligned_size) {
        fprintf(stderr, "FAIL: GEM_INFO mismatch for res_bo=%u\n", (unsigned)res_bo.handle);
        goto cleanup;
    }

    if (giulia_cli_map_bo(conn, "ib_bo", ib_bo.handle, GIULIA_CLI_BO_BYTES, &ib_addr, &ib_size) != 0 ||
        giulia_cli_map_bo(conn, "res_bo", res_bo.handle, GIULIA_CLI_BO_BYTES, &res_addr, &res_size) != 0) {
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

        if (giulia_cli_submit_and_wait(conn, ib_bo.handle, ib_bo.iova, pos, &srsp, &wrsp) != 0)
            goto cleanup;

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
    return rc;
}

static int giulia_cli_cmd_compute(io_connect_t conn)
{
    struct ggu_gem_new_rsp ib_bo, sh_bo, src_bo, dst_bo;
    struct ggu_gem_info_rsp info;
    mach_vm_address_t ib_addr = 0u, sh_addr = 0u, src_addr = 0u, dst_addr = 0u;
    mach_vm_size_t ib_size = 0u, sh_size = 0u, src_size = 0u, dst_size = 0u;
    struct ggu_submit_ib_rsp srsp;
    struct ggu_wait_fence_rsp wrsp;
    int rc = 1;

    memset(&ib_bo, 0, sizeof(ib_bo));
    memset(&sh_bo, 0, sizeof(sh_bo));
    memset(&src_bo, 0, sizeof(src_bo));
    memset(&dst_bo, 0, sizeof(dst_bo));

    if (giulia_cli_check_ready(conn) != 0)
        goto cleanup;

    if (giulia_cli_gem_new(conn, GG_A750_CS_BO_BYTES, GGU_BO_WC, &ib_bo) != 0 ||
        giulia_cli_gem_new(conn, GG_A750_CS_BO_BYTES, GGU_BO_WC, &sh_bo) != 0 ||
        giulia_cli_gem_new(conn, GG_A750_CS_BO_BYTES, GGU_BO_WC, &src_bo) != 0 ||
        giulia_cli_gem_new(conn, GG_A750_CS_BO_BYTES, GGU_BO_WC, &dst_bo) != 0) {
        goto cleanup;
    }

    if (giulia_cli_gem_info(conn, sh_bo.handle, &info) != 0 ||
        info.iova != sh_bo.iova || info.size != sh_bo.aligned_size) {
        fprintf(stderr, "FAIL: GEM_INFO mismatch for sh_bo=%u\n", (unsigned)sh_bo.handle);
        goto cleanup;
    }
    if (giulia_cli_gem_info(conn, dst_bo.handle, &info) != 0 ||
        info.iova != dst_bo.iova || info.size != dst_bo.aligned_size) {
        fprintf(stderr, "FAIL: GEM_INFO mismatch for dst_bo=%u\n", (unsigned)dst_bo.handle);
        goto cleanup;
    }

    if (giulia_cli_map_bo(conn, "ib_bo", ib_bo.handle, GG_A750_CS_BO_BYTES, &ib_addr, &ib_size) != 0 ||
        giulia_cli_map_bo(conn, "sh_bo", sh_bo.handle, GG_A750_CS_BO_BYTES, &sh_addr, &sh_size) != 0 ||
        giulia_cli_map_bo(conn, "src_bo", src_bo.handle, GG_A750_CS_BO_BYTES, &src_addr, &src_size) != 0 ||
        giulia_cli_map_bo(conn, "dst_bo", dst_bo.handle, GG_A750_CS_BO_BYTES, &dst_addr, &dst_size) != 0) {
        goto cleanup;
    }

    {
        uint32_t *ib_words = GGU_PTR_CAST(uint32_t *, GGU_CAST(uintptr_t, ib_addr));
        uint32_t *sh_words = GGU_PTR_CAST(uint32_t *, GGU_CAST(uintptr_t, sh_addr));
        uint32_t *src_words = GGU_PTR_CAST(uint32_t *, GGU_CAST(uintptr_t, src_addr));
        volatile uint32_t *dst_words = GGU_PTR_CAST(volatile uint32_t *, GGU_CAST(uintptr_t, dst_addr));
        uint32_t pos = 0u, i;
        uint32_t mis = GG_A750_CS_CORE_WORDS, first_idx = 0u, first_val = 0u, crc = 0u;
        uint32_t w0, wN;
        int ok;

        for (i = 0u; i < GG_A750_CS_CORE_WORDS; ++i) {
            src_words[i] = gg_a750_compute_core_input(i);
            dst_words[i] = GG_A750_CS_SENTINEL_CORE;
        }

        if (gg_a750_compute_build_core_shader(sh_words, GG_A750_CS_SHADER_DWORDS,
                                              src_bo.iova, dst_bo.iova,
                                              GG_A750_CS_MUL_KEY, GG_A750_CS_XOR_KEY) != GGU_OK ||
            gg_a750_compute_build_core_ib1(ib_words, 512u, &pos, sh_bo.iova, 1) != GGU_OK) {
            fprintf(stderr, "FAIL: ir3 compute shader or IB1 build failed\n");
            goto cleanup;
        }
        giulia_cli_barrier();

        if (giulia_cli_submit_and_wait(conn, ib_bo.handle, ib_bo.iova, pos, &srsp, &wrsp) != 0)
            goto cleanup;

        giulia_cli_barrier();
        w0 = dst_words[0];
        wN = dst_words[GG_A750_CS_CORE_WORDS - 1u];
        ok = gg_a750_compute_verify_core_vol(dst_words, GG_A750_CS_CORE_WORDS,
                                             GG_A750_CS_MUL_KEY, GG_A750_CS_XOR_KEY,
                                             &mis, &first_idx, &first_val, &crc);
        if (!ok || mis != 0u ||
            w0 != GIULIA_CLI_COMPUTE_W0 ||
            wN != GIULIA_CLI_COMPUTE_WN ||
            crc != GIULIA_CLI_COMPUTE_CRC) {
            fprintf(stderr,
                    "FAIL: compute mismatch ok=%d mis=%u first[%u]=0x%08x w0=0x%08x wN=0x%08x crc=0x%08x\n",
                    ok, (unsigned)mis, (unsigned)first_idx, (unsigned)first_val,
                    (unsigned)w0, (unsigned)wN, (unsigned)crc);
            goto cleanup;
        }

        printf("PASS: compute ib=0x%llx(%u dw) sh=0x%llx src=0x%llx dst=0x%llx fence=%llu wptr=%u elapsed=%uus w0=0x%08x wN=0x%08x crc=0x%08x\n",
               (unsigned long long)ib_bo.iova, (unsigned)pos,
               (unsigned long long)sh_bo.iova,
               (unsigned long long)src_bo.iova,
               (unsigned long long)dst_bo.iova,
               (unsigned long long)srsp.fence_seq64, (unsigned)srsp.wptr_after,
               (unsigned)wrsp.elapsed_us,
               (unsigned)w0, (unsigned)wN, (unsigned)crc);
        rc = 0;
    }

cleanup:
    if (dst_addr != 0u)
        (void)IOConnectUnmapMemory64(conn, dst_bo.handle, mach_task_self(), dst_addr);
    if (src_addr != 0u)
        (void)IOConnectUnmapMemory64(conn, src_bo.handle, mach_task_self(), src_addr);
    if (sh_addr != 0u)
        (void)IOConnectUnmapMemory64(conn, sh_bo.handle, mach_task_self(), sh_addr);
    if (ib_addr != 0u)
        (void)IOConnectUnmapMemory64(conn, ib_bo.handle, mach_task_self(), ib_addr);
    giulia_cli_gem_close(conn, dst_bo.handle);
    giulia_cli_gem_close(conn, src_bo.handle);
    giulia_cli_gem_close(conn, sh_bo.handle);
    giulia_cli_gem_close(conn, ib_bo.handle);
    return rc;
}

static uint64_t giulia_cli_now_ns(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0u;
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

static int giulia_cli_cmd_bench(io_connect_t conn, uint32_t iters)
{
    struct ggu_gem_new_rsp ib_bo, sh_bo, src_bo, dst_bo;
    mach_vm_address_t ib_addr = 0u, sh_addr = 0u, src_addr = 0u, dst_addr = 0u;
    mach_vm_size_t ib_size = 0u, sh_size = 0u, src_size = 0u, dst_size = 0u;
    struct ggu_submit_ib_rsp srsp;
    struct ggu_wait_fence_rsp wrsp;
    struct ggu_get_param_rsp ts_start, ts_end;
    int rc = 1;

    memset(&ib_bo, 0, sizeof(ib_bo));
    memset(&sh_bo, 0, sizeof(sh_bo));
    memset(&src_bo, 0, sizeof(src_bo));
    memset(&dst_bo, 0, sizeof(dst_bo));

    if (iters < 1u || iters > GIULIA_CLI_BENCH_MAX_ITERS) {
        fprintf(stderr, "FAIL: bench iters=%u out of range [1..%u]\n",
                (unsigned)iters, (unsigned)GIULIA_CLI_BENCH_MAX_ITERS);
        return 2;
    }

    if (giulia_cli_check_ready(conn) != 0)
        goto cleanup;

    if (giulia_cli_gem_new(conn, GG_A750_CS_BO_BYTES, GGU_BO_WC, &ib_bo) != 0 ||
        giulia_cli_gem_new(conn, GG_A750_CS_BO_BYTES, GGU_BO_WC, &sh_bo) != 0 ||
        giulia_cli_gem_new(conn, GG_A750_CS_BO_BYTES, GGU_BO_WC, &src_bo) != 0 ||
        giulia_cli_gem_new(conn, GG_A750_CS_BO_BYTES, GGU_BO_WC, &dst_bo) != 0) {
        goto cleanup;
    }

    if (giulia_cli_map_bo(conn, "ib_bo", ib_bo.handle, GG_A750_CS_BO_BYTES, &ib_addr, &ib_size) != 0 ||
        giulia_cli_map_bo(conn, "sh_bo", sh_bo.handle, GG_A750_CS_BO_BYTES, &sh_addr, &sh_size) != 0 ||
        giulia_cli_map_bo(conn, "src_bo", src_bo.handle, GG_A750_CS_BO_BYTES, &src_addr, &src_size) != 0 ||
        giulia_cli_map_bo(conn, "dst_bo", dst_bo.handle, GG_A750_CS_BO_BYTES, &dst_addr, &dst_size) != 0) {
        goto cleanup;
    }

    {
        uint32_t *ib_words = GGU_PTR_CAST(uint32_t *, GGU_CAST(uintptr_t, ib_addr));
        uint32_t *sh_words = GGU_PTR_CAST(uint32_t *, GGU_CAST(uintptr_t, sh_addr));
        uint32_t *src_words = GGU_PTR_CAST(uint32_t *, GGU_CAST(uintptr_t, src_addr));
        volatile uint32_t *dst_words = GGU_PTR_CAST(volatile uint32_t *, GGU_CAST(uintptr_t, dst_addr));
        uint32_t pos = 0u, i, iter;
        uint32_t mis = GG_A750_CS_CORE_WORDS, first_idx = 0u, first_val = 0u, crc = 0u;
        uint32_t min_us = UINT32_MAX, max_us = 0u;
        uint64_t sum_us = 0u, t0_ns, t1_ns, wall_us, gpu_ticks, gpu_us, dps;
        uint32_t w0, wN;
        int ok;

        for (i = 0u; i < GG_A750_CS_CORE_WORDS; ++i) {
            src_words[i] = gg_a750_compute_core_input(i);
            dst_words[i] = GG_A750_CS_SENTINEL_CORE;
        }

        if (gg_a750_compute_build_core_shader(sh_words, GG_A750_CS_SHADER_DWORDS,
                                              src_bo.iova, dst_bo.iova,
                                              GG_A750_CS_MUL_KEY, GG_A750_CS_XOR_KEY) != GGU_OK ||
            gg_a750_compute_build_core_ib1(ib_words, 512u, &pos, sh_bo.iova, 1) != GGU_OK) {
            fprintf(stderr, "FAIL: bench ir3 compute shader or IB1 build failed\n");
            goto cleanup;
        }
        giulia_cli_barrier();

        /* Warmup dispatch + correctness check */
        if (giulia_cli_submit_and_wait(conn, ib_bo.handle, ib_bo.iova, pos, &srsp, &wrsp) != 0)
            goto cleanup;
        giulia_cli_barrier();
        ok = gg_a750_compute_verify_core_vol(dst_words, GG_A750_CS_CORE_WORDS,
                                             GG_A750_CS_MUL_KEY, GG_A750_CS_XOR_KEY,
                                             &mis, &first_idx, &first_val, &crc);
        if (!ok || mis != 0u || crc != GIULIA_CLI_COMPUTE_CRC) {
            fprintf(stderr, "FAIL: bench warmup mismatch mis=%u crc=0x%08x\n",
                    (unsigned)mis, (unsigned)crc);
            goto cleanup;
        }

        if (giulia_cli_get_param(conn, GGU_PARAM_TIMESTAMP, &ts_start) != 0)
            goto cleanup;
        t0_ns = giulia_cli_now_ns();

        for (iter = 0u; iter < iters; ++iter) {
            if (iter + 1u == iters) {
                for (i = 0u; i < GG_A750_CS_CORE_WORDS; ++i)
                    dst_words[i] = GG_A750_CS_SENTINEL_CORE;
                giulia_cli_barrier();
            }
            if (giulia_cli_submit_and_wait(conn, ib_bo.handle, ib_bo.iova, pos, &srsp, &wrsp) != 0) {
                fprintf(stderr, "FAIL: bench iter %u/%u failed\n",
                        (unsigned)(iter + 1u), (unsigned)iters);
                goto cleanup;
            }
            if (wrsp.elapsed_us < min_us)
                min_us = wrsp.elapsed_us;
            if (wrsp.elapsed_us > max_us)
                max_us = wrsp.elapsed_us;
            sum_us += (uint64_t)wrsp.elapsed_us;
        }

        t1_ns = giulia_cli_now_ns();
        if (giulia_cli_get_param(conn, GGU_PARAM_TIMESTAMP, &ts_end) != 0)
            goto cleanup;
        giulia_cli_barrier();

        w0 = dst_words[0];
        wN = dst_words[GG_A750_CS_CORE_WORDS - 1u];
        ok = gg_a750_compute_verify_core_vol(dst_words, GG_A750_CS_CORE_WORDS,
                                             GG_A750_CS_MUL_KEY, GG_A750_CS_XOR_KEY,
                                             &mis, &first_idx, &first_val, &crc);
        if (!ok || mis != 0u || w0 != GIULIA_CLI_COMPUTE_W0 ||
            wN != GIULIA_CLI_COMPUTE_WN || crc != GIULIA_CLI_COMPUTE_CRC) {
            fprintf(stderr, "FAIL: bench final verify mismatch mis=%u crc=0x%08x\n",
                    (unsigned)mis, (unsigned)crc);
            goto cleanup;
        }

        wall_us = (t1_ns > t0_ns) ? ((t1_ns - t0_ns) / UINT64_C(1000)) : 1u;
        if (wall_us == 0u)
            wall_us = 1u;
        gpu_ticks = (ts_end.value >= ts_start.value) ? (ts_end.value - ts_start.value) : 0u;
        gpu_us = (gpu_ticks * UINT64_C(1000000)) / GIULIA_CLI_AON_HZ;
        dps = ((uint64_t)iters * UINT64_C(1000000)) / wall_us;

        printf("PASS: bench iters=%u wall_us=%llu gpu_us=%llu gpu_ticks=%llu "
               "kern_avg_us=%llu kern_min_us=%u kern_max_us=%u dispatches_per_sec=%llu "
               "fence=%llu crc=0x%08x\n",
               (unsigned)iters,
               (unsigned long long)wall_us,
               (unsigned long long)gpu_us,
               (unsigned long long)gpu_ticks,
               (unsigned long long)(sum_us / (uint64_t)iters),
               (unsigned)min_us,
               (unsigned)max_us,
               (unsigned long long)dps,
               (unsigned long long)srsp.fence_seq64,
               (unsigned)crc);
        rc = 0;
    }

cleanup:
    if (dst_addr != 0u)
        (void)IOConnectUnmapMemory64(conn, dst_bo.handle, mach_task_self(), dst_addr);
    if (src_addr != 0u)
        (void)IOConnectUnmapMemory64(conn, src_bo.handle, mach_task_self(), src_addr);
    if (sh_addr != 0u)
        (void)IOConnectUnmapMemory64(conn, sh_bo.handle, mach_task_self(), sh_addr);
    if (ib_addr != 0u)
        (void)IOConnectUnmapMemory64(conn, ib_bo.handle, mach_task_self(), ib_addr);
    giulia_cli_gem_close(conn, dst_bo.handle);
    giulia_cli_gem_close(conn, src_bo.handle);
    giulia_cli_gem_close(conn, sh_bo.handle);
    giulia_cli_gem_close(conn, ib_bo.handle);
    return rc;
}

int main(int argc, char **argv)
{
    enum { CMD_SMOKE = 0, CMD_INFO = 1, CMD_COMPUTE = 2, CMD_BENCH = 3 } cmd = CMD_SMOKE;
    uint32_t bench_iters = GIULIA_CLI_BENCH_DEF_ITERS;
    io_service_t svc = IO_OBJECT_NULL;
    io_connect_t conn = IO_OBJECT_NULL;
    kern_return_t kr;
    int rc = 1;

    if (argc >= 2) {
        if (strcmp(argv[1], "smoke") == 0 && argc == 2) {
            cmd = CMD_SMOKE;
        } else if (strcmp(argv[1], "info") == 0 && argc == 2) {
            cmd = CMD_INFO;
        } else if (strcmp(argv[1], "compute") == 0 && argc == 2) {
            cmd = CMD_COMPUTE;
        } else if (strcmp(argv[1], "bench") == 0 && argc <= 3) {
            cmd = CMD_BENCH;
            if (argc == 3) {
                char *endp = NULL;
                unsigned long v = strtoul(argv[2], &endp, 10);
                if (!endp || *endp != '\0' || v < 1ul || v > (unsigned long)GIULIA_CLI_BENCH_MAX_ITERS) {
                    fprintf(stderr, "FAIL: invalid bench iterations '%s' (1..%u)\n",
                            argv[2], (unsigned)GIULIA_CLI_BENCH_MAX_ITERS);
                    return 2;
                }
                bench_iters = (uint32_t)v;
            }
        } else if ((strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0 ||
                    strcmp(argv[1], "help") == 0) && argc == 2) {
            giulia_cli_usage(stdout, argv[0]);
            return 0;
        } else {
            fprintf(stderr, "FAIL: unknown or invalid subcommand '%s'\n", argv[1]);
            giulia_cli_usage(stderr, argv[0]);
            return 2;
        }
    }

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

    switch (cmd) {
    case CMD_INFO:
        rc = giulia_cli_cmd_info(conn);
        break;
    case CMD_COMPUTE:
        rc = giulia_cli_cmd_compute(conn);
        break;
    case CMD_BENCH:
        rc = giulia_cli_cmd_bench(conn, bench_iters);
        break;
    case CMD_SMOKE:
    default:
        rc = giulia_cli_cmd_smoke(conn);
        break;
    }

    (void)IOServiceClose(conn);
    return rc;
}
