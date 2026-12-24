/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * libgiulia-gpu — Standalone iOS 16 arm64 Adreno 750v2 Userspace GPU Compute
 * & Submission Library backed by GiuliaGPU / GiuliaGPUUserClient.
 *
 * Exposes clean BO allocation/mmap, PM4 IB1 submission, 64-bit fence wait,
 * live 19.2 MHz ALWAYS_ON_COUNTER hardware timestamping, and SP ir3 compute
 * shader dispatch for /var/jb GPU tools, benchmarks, and future Vulkan/Metal
 * Turnip ICD backends.
 */
#ifndef LIBGIULIA_GPU_H
#define LIBGIULIA_GPU_H

#include <stdint.h>
#include <stddef.h>
#include "giulia_gpu_uabi.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct giulia_gpu_dev giulia_gpu_dev_t;

struct giulia_gpu_bo {
    uint32_t handle;
    uint32_t reserved0;
    uint64_t gpu_va;
    uint64_t size;
    void    *cpu_va;
};

struct giulia_gpu_info {
    uint64_t chip_id;
    uint64_t gpu_id;
    uint64_t gmem_size;
    uint64_t gmem_base;
    uint64_t max_freq_hz;
    uint64_t aon_timestamp_ticks;
    uint64_t uabi_version;
};

/* Open GiuliaGPUUserClient connection. Returns 0 on success, <0 on error. */
int giulia_gpu_open(giulia_gpu_dev_t **dev_out);

/* Close GiuliaGPUUserClient connection. */
void giulia_gpu_close(giulia_gpu_dev_t *dev);

/* Query Adreno 750v2 hardware parameters & live 19.2 MHz timestamp. */
int giulia_gpu_get_info(giulia_gpu_dev_t *dev, struct giulia_gpu_info *info_out);

/* Read live 64-bit 19.2 MHz ALWAYS_ON_COUNTER ticks from Adreno 750v2. */
int giulia_gpu_read_timestamp(giulia_gpu_dev_t *dev, uint64_t *ticks_out);

/* Allocate and CPU-map a page-aligned GPU buffer object (BO). */
int giulia_gpu_bo_alloc(giulia_gpu_dev_t *dev, uint64_t size, uint32_t flags,
                        struct giulia_gpu_bo *bo_out);

/* Unmap and release a GPU buffer object. */
void giulia_gpu_bo_free(giulia_gpu_dev_t *dev, struct giulia_gpu_bo *bo);

/* Submit an IB1 PM4 command buffer (dwords) and optionally wait for 64-bit fence. */
int giulia_gpu_submit_ib1(giulia_gpu_dev_t *dev,
                          uint32_t ib_bo_handle,
                          uint64_t ib_gpu_va, uint32_t ib_dwords,
                          uint64_t wait_timeout_ns,
                          uint64_t *fence_out);

#ifdef __cplusplus
}
#endif

#endif /* LIBGIULIA_GPU_H */
