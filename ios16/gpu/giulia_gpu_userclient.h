/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Pure freestanding C11/C++14 Milestone G5A UserClient selector dispatcher
 * bridging IOConnectCallStructMethod (GiuliaGPUUserClient) to the Adreno 750v2
 * MSM-ABI BO/VA/PM4/RB0/Fence/Syncobj engine (giulia_gpu_uabi.h +
 * giulia_gpu_submit.h).
 *
 * Zero kernel/libc headers, zero floating point (FP_ARITH == 0), zero heap
 * allocation, safe stack footprint (<= 512 bytes), clean under Clang 18
 * -Weverything -Wno-unsafe-buffer-usage -Werror -Wshorten-64-to-32.
 */
#ifndef GIULIA_GPU_USERCLIENT_H
#define GIULIA_GPU_USERCLIENT_H

#include <stdint.h>
#include <stddef.h>
#include "giulia_gpu_submit.h"

static inline void ggu_uc_copy_bytes(void *dst, const void *src, size_t bytes)
{
    uint8_t *d = GGU_CAST(uint8_t *, dst);
    const uint8_t *s = GGU_CAST(const uint8_t *, src);
    size_t i;
    for (i = 0u; i < bytes; ++i)
        d[i] = s[i];
}

static inline int ggu_uc_selector_valid(uint32_t selector)
{
    return selector < GGU_CAST(uint32_t, GGU_SEL_COUNT) ? 1 : 0;
}

static inline int ggu_uc_dispatch(const struct ggu_device_info *dev,
                                  struct ggu_ring_state *ring,
                                  const struct ggu_ring_ops *rops,
                                  struct ggu_context *ctx,
                                  const struct ggu_bo_ops *bo_ops,
                                  const struct ggu_syncobj_ops *sops,
                                  uint32_t selector,
                                  const void *in_buf, size_t in_len,
                                  void *out_buf, size_t out_cap,
                                  size_t *out_used)
{
    if (!out_used)
        return GGU_ERR_INVAL;
    *out_used = 0u;
    if (out_buf && out_cap > 0u)
        ggu_zero_mem(out_buf, out_cap);

    switch (selector) {
    case GGU_SEL_GET_PARAM: {
        struct ggu_get_param_req req;
        struct ggu_get_param_rsp rsp;
        int rc;
        if (!dev || !in_buf || in_len != sizeof(req) || !out_buf || out_cap != sizeof(rsp))
            return GGU_ERR_INVAL;
        ggu_uc_copy_bytes(&req, in_buf, sizeof(req));
        rc = ggu_get_param(dev, ring, rops, &req, &rsp);
        if (rc != GGU_OK)
            return rc;
        ggu_uc_copy_bytes(out_buf, &rsp, sizeof(rsp));
        *out_used = sizeof(rsp);
        return GGU_OK;
    }
    case GGU_SEL_GEM_NEW: {
        struct ggu_gem_new_req req;
        struct ggu_gem_new_rsp rsp;
        int rc;
        if (!ctx || !in_buf || in_len != sizeof(req) || !out_buf || out_cap != sizeof(rsp))
            return GGU_ERR_INVAL;
        ggu_uc_copy_bytes(&req, in_buf, sizeof(req));
        rc = ggu_gem_new(ctx, bo_ops, &req, &rsp);
        if (rc != GGU_OK)
            return rc;
        ggu_uc_copy_bytes(out_buf, &rsp, sizeof(rsp));
        *out_used = sizeof(rsp);
        return GGU_OK;
    }
    case GGU_SEL_GEM_INFO: {
        struct ggu_gem_info_req req;
        struct ggu_gem_info_rsp rsp;
        int rc;
        if (!ctx || !in_buf || in_len != sizeof(req) || !out_buf || out_cap != sizeof(rsp))
            return GGU_ERR_INVAL;
        ggu_uc_copy_bytes(&req, in_buf, sizeof(req));
        rc = ggu_gem_info(ctx, &req, &rsp);
        if (rc != GGU_OK)
            return rc;
        ggu_uc_copy_bytes(out_buf, &rsp, sizeof(rsp));
        *out_used = sizeof(rsp);
        return GGU_OK;
    }
    case GGU_SEL_GEM_CLOSE: {
        struct ggu_gem_close_req req;
        if (!ctx || !in_buf || in_len != sizeof(req) || out_cap != 0u)
            return GGU_ERR_INVAL;
        ggu_uc_copy_bytes(&req, in_buf, sizeof(req));
        return ggu_gem_close(ctx, bo_ops, &req);
    }
    case GGU_SEL_SUBMIT_IB: {
        struct ggu_submit_ib_req req;
        struct ggu_submit_ib_rsp rsp;
        int rc;
        if (!ctx || !in_buf || in_len != sizeof(req) || !out_buf || out_cap != sizeof(rsp))
            return GGU_ERR_INVAL;
        if (!ring || !rops || !ring->ring_ready)
            return GGU_ERR_NOT_READY;
        ggu_uc_copy_bytes(&req, in_buf, sizeof(req));
        rc = ggu_submit_ib(ctx, ring, rops, &req, &rsp);
        if (rc != GGU_OK)
            return rc;
        ggu_uc_copy_bytes(out_buf, &rsp, sizeof(rsp));
        *out_used = sizeof(rsp);
        return GGU_OK;
    }
    case GGU_SEL_WAIT_FENCE: {
        struct ggu_wait_fence_req req;
        struct ggu_wait_fence_rsp rsp;
        int rc;
        if (!in_buf || in_len != sizeof(req) || !out_buf || out_cap != sizeof(rsp))
            return GGU_ERR_INVAL;
        if (!ring || !rops || !ring->ring_ready)
            return GGU_ERR_NOT_READY;
        ggu_uc_copy_bytes(&req, in_buf, sizeof(req));
        rc = ggu_wait_fence(ring, rops, &req, &rsp);
        if (rc != GGU_OK && rc != GGU_ERR_TIMEOUT && rc != GGU_ERR_FAULT)
            return rc;
        ggu_uc_copy_bytes(out_buf, &rsp, sizeof(rsp));
        *out_used = sizeof(rsp);
        return rc;
    }
    case GGU_SEL_SYNCOBJ_IMPORT: {
        struct ggu_syncobj_import_req req;
        struct ggu_syncobj_import_rsp rsp;
        int rc;
        if (!ctx || !in_buf || in_len != sizeof(req) || !out_buf || out_cap != sizeof(rsp))
            return GGU_ERR_INVAL;
        ggu_uc_copy_bytes(&req, in_buf, sizeof(req));
        rc = ggu_syncobj_import(ctx, sops, &req, &rsp);
        if (rc != GGU_OK)
            return rc;
        ggu_uc_copy_bytes(out_buf, &rsp, sizeof(rsp));
        *out_used = sizeof(rsp);
        return GGU_OK;
    }
    default:
        return GGU_ERR_INVAL;
    }
}

#endif
