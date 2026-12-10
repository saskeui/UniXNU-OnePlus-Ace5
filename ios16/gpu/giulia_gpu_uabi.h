/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Pure C11/C++14 versioned userspace/kernel MSM-compatible IOKit ABI contract
 * for Adreno 750v2 (SM8650, chip_id=0x43051401) on OnePlus Ace 5 (giulia).
 *
 * Designed for IOConnectCallStructMethod between a userspace Mesa Turnip /
 * Metal backend shim and GiuliaGPUUserClient without pulling in any kernel
 * headers or mutating GiuliaGPU class size.
 *
 * Every structure is explicitly 8-byte aligned with zero compiler-inserted
 * padding bytes and compile-time size assertions.
 */
#ifndef GIULIA_GPU_UABI_H
#define GIULIA_GPU_UABI_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
#define GGU_CAST(T, x)           static_cast<T>(x)
#define GGU_PTR_CAST(T, x)       reinterpret_cast<T>(x)
#define GGU_NULL                 nullptr
#define GGU_STATIC_ASSERT(c, m)  static_assert((c), m)
#else
#define GGU_CAST(T, x)           ((T)(x))
#define GGU_PTR_CAST(T, x)       ((T)(x))
#define GGU_NULL                 ((void *)0)
#define GGU_STATIC_ASSERT(c, m)  _Static_assert((c), m)
#endif

/* 32-bit unsigned and 64-bit constants kept as macros for strict C11 -Wpedantic */
#define GGU_ABI_VERSION          1u
#define GGU_FENCE_IMPORT_ABI     1u
#define GGU_CHIP_ID              0x43051401u
#define GGU_GPU_ID               750u
#define GGU_REV_ID               0x07090100u /* a750v2 (gen7_9_1) */
#define GGU_REV_NAME             "a750v2"
#define GGU_GMEM_SIZE_BYTES      0x00c00000u /* 12 MiB */
#define GGU_GMEM_BASE_ADDR       UINT64_C(0x0000000001000000)
#define GGU_VA_START             UINT64_C(0x0000000100000000) /* 4 GiB */
#define GGU_VA_SIZE              UINT64_C(0x0000007f00000000) /* 508 GiB (39-bit VA) */
#define GGU_MAX_FREQ_HZ          1000000000u /* 1000 MHz */
#define GGU_PAGE_SIZE            16384u      /* 16 KiB Darwin arm64 BO alignment */
#define GGU_MAX_BOS              256u
#define GGU_MAX_IBS_PER_SUBMIT   16u
#define GGU_MAX_SYNCOBJS         64u
#define GGU_MAX_BO_SIZE          UINT64_C(0x20000000) /* 512 MiB per BO cap */
#define GGU_MAX_IB_DWORDS        0x000fffffu /* 20-bit A7xx CP_INDIRECT_BUFFER size */

/* GEM BO creation / mapping flags */
#define GGU_BO_WC                (1u << 0) /* Write-combine / Normal-NC (default) */
#define GGU_BO_CACHED            (1u << 1) /* Write-back cached (mutually exclusive with WC) */
#define GGU_BO_GPU_READONLY      (1u << 2)
#define GGU_BO_GPU_EXEC          (1u << 3)
#define GGU_BO_MAP_FIXED         (1u << 4) /* Reserve exact requested fixed_iova */
#define GGU_BO_VALID_FLAGS       0x0000001fu

/* Command submission flags */
#define GGU_SUBMIT_FLAG_FLUSH_CACHE (1u << 0) /* Emit CP_CACHE_INVALIDATE + CP_CACHE_FLUSH_TS */
#define GGU_SUBMIT_FLAG_WAIT_IDLE   (1u << 1) /* Explicit idle sync (always emitted before fence) */
#define GGU_SUBMIT_FLAG_IN_SYNCOBJ  (1u << 2) /* Validate in_syncobj handle before submit */
#define GGU_SUBMIT_FLAG_OUT_SYNCOBJ (1u << 3) /* Update out_syncobj timeline with emitted fence */
#define GGU_SUBMIT_VALID_FLAGS      0x0000000fu

/* Per-IB descriptor flags */
#define GGU_IB_VALID_FLAGS          0x00000000u

/* Fence wait flags */
#define GGU_WAIT_FLAG_USE_SEQ32     (1u << 0) /* Compare 32-bit wrap-around sequence */
#define GGU_WAIT_FLAG_NONBLOCK      (1u << 1) /* Single immediate check, 0 delay */
#define GGU_WAIT_VALID_FLAGS        0x00000003u

/* Syncobj import kinds & flags (integrates with fence_import_abi=1) */
#define GGU_SYNCOBJ_KIND_HW_FENCE_V1 1u /* Gunyah CTX0 hardware-fence provider (GGFP_ABI=1) */
#define GGU_SYNCOBJ_KIND_LOCAL_FENCE 2u /* Local RB0 timeline syncobj */
#define GGU_SYNCOBJ_FLAG_SIGNALED    (1u << 0)
#define GGU_SYNCOBJ_VALID_FLAGS      0x00000001u

/* IOKit UserClient external method selectors */
enum ggu_selector {
    GGU_SEL_GET_PARAM      = 0,
    GGU_SEL_GEM_NEW        = 1,
    GGU_SEL_GEM_INFO       = 2,
    GGU_SEL_GEM_CLOSE      = 3,
    GGU_SEL_SUBMIT_IB      = 4,
    GGU_SEL_WAIT_FENCE     = 5,
    GGU_SEL_SYNCOBJ_IMPORT = 6,
    GGU_SEL_COUNT          = 7
};

/* Queryable GPU device parameters for GGU_SEL_GET_PARAM */
enum ggu_param_id {
    GGU_PARAM_ABI_VERSION  = 0,
    GGU_PARAM_CHIP_ID      = 1,
    GGU_PARAM_GPU_ID       = 2,
    GGU_PARAM_REV_ID       = 3,
    GGU_PARAM_GMEM_SIZE    = 4,
    GGU_PARAM_GMEM_BASE    = 5,
    GGU_PARAM_VA_START     = 6,
    GGU_PARAM_VA_SIZE      = 7,
    GGU_PARAM_MAX_FREQ_HZ  = 8,
    GGU_PARAM_RING_READY   = 9,
    GGU_PARAM_TIMESTAMP    = 10,
    GGU_PARAM_FENCE_ABI    = 11,
    GGU_PARAM_MAX_BOS      = 12,
    GGU_PARAM_MAX_IBS      = 13,
    GGU_PARAM_PAGE_SIZE    = 14,
    GGU_PARAM_COUNT        = 15
};

/* Uniform negative error codes (0 = success) */
enum ggu_status {
    GGU_OK             = 0,
    GGU_ERR_INVAL      = -1,
    GGU_ERR_NOMEM      = -2,
    GGU_ERR_NOSPC      = -3,
    GGU_ERR_NOENT      = -4,
    GGU_ERR_BUSY       = -5,
    GGU_ERR_TIMEOUT    = -6,
    GGU_ERR_OVERFLOW   = -7,
    GGU_ERR_NOT_READY  = -8,
    GGU_ERR_FAULT      = -9,
    GGU_ERR_PROVIDER   = -10,
    GGU_ERR_IO         = -11
};

/* ---- GGU_SEL_GET_PARAM ---- */
struct ggu_get_param_req {
    uint32_t param;
    uint32_t reserved;
};

struct ggu_get_param_rsp {
    uint64_t value;
    uint32_t param;
    uint32_t abi_version;
    char     rev_name[16]; /* NUL-terminated ASCII e.g. "a750v2" */
};

/* ---- GGU_SEL_GEM_NEW / INFO / CLOSE ---- */
struct ggu_gem_new_req {
    uint64_t size;
    uint64_t fixed_iova; /* Used only when GGU_BO_MAP_FIXED is set; else must be 0 */
    uint32_t flags;
    uint32_t reserved;
};

struct ggu_gem_new_rsp {
    uint64_t iova;
    uint64_t aligned_size;
    uint32_t handle;
    uint32_t flags;
};

struct ggu_gem_info_req {
    uint32_t handle;
    uint32_t reserved;
};

struct ggu_gem_info_rsp {
    uint64_t iova;
    uint64_t size;
    uint32_t handle;
    uint32_t flags;
    uint32_t refcount;
    uint32_t reserved;
};

struct ggu_gem_close_req {
    uint32_t handle;
    uint32_t reserved;
};

/* ---- GGU_SEL_SUBMIT_IB ---- */
struct ggu_ib_desc {
    uint64_t iova;         /* Exact BO IOVA + offset_bytes, or 0 to auto-derive */
    uint32_t bo_handle;    /* Must belong to submitting context */
    uint32_t dwords;       /* Non-zero, <= GGU_MAX_IB_DWORDS */
    uint32_t offset_bytes; /* 4-byte aligned offset inside BO */
    uint32_t flags;        /* Must be 0 (reserved) */
};

struct ggu_submit_ib_req {
    uint32_t           nr_ibs;
    uint32_t           flags;
    uint32_t           in_syncobj;
    uint32_t           out_syncobj;
    struct ggu_ib_desc ibs[GGU_MAX_IBS_PER_SUBMIT];
};

struct ggu_submit_ib_rsp {
    uint64_t fence_seq64;
    uint32_t fence_seq32;
    uint32_t wptr_after;
    uint32_t ring_dwords;
    uint32_t reserved;
};

/* ---- GGU_SEL_WAIT_FENCE ---- */
struct ggu_wait_fence_req {
    uint64_t fence_seq64;
    uint64_t timeout_ns;
    uint32_t fence_seq32;
    uint32_t flags;
};

struct ggu_wait_fence_rsp {
    uint64_t completed_seq64;
    uint32_t completed_seq32;
    uint32_t signaled;
    uint32_t elapsed_us;
    uint32_t hung;
};

/* ---- GGU_SEL_SYNCOBJ_IMPORT ---- */
struct ggu_syncobj_import_req {
    uint64_t provider_epoch; /* Non-zero verified epoch for HW_FENCE_V1 */
    uint64_t fence_seq64;
    uint32_t kind;
    uint32_t flags;
    uint32_t fence_abi;      /* Must equal GGU_FENCE_IMPORT_ABI (1) for HW_FENCE_V1 */
    uint32_t queue_index;
};

struct ggu_syncobj_import_rsp {
    uint64_t fence_seq64;
    uint64_t provider_epoch;
    uint32_t syncobj_handle;
    uint32_t kind;
};

/* Strict ABI wire-size checks (zero hidden padding across C11 & C++14) */
GGU_STATIC_ASSERT(sizeof(struct ggu_get_param_req) == 8u,      "ggu_get_param_req size");
GGU_STATIC_ASSERT(sizeof(struct ggu_get_param_rsp) == 32u,     "ggu_get_param_rsp size");
GGU_STATIC_ASSERT(sizeof(struct ggu_gem_new_req) == 24u,       "ggu_gem_new_req size");
GGU_STATIC_ASSERT(sizeof(struct ggu_gem_new_rsp) == 24u,       "ggu_gem_new_rsp size");
GGU_STATIC_ASSERT(sizeof(struct ggu_gem_info_req) == 8u,       "ggu_gem_info_req size");
GGU_STATIC_ASSERT(sizeof(struct ggu_gem_info_rsp) == 32u,      "ggu_gem_info_rsp size");
GGU_STATIC_ASSERT(sizeof(struct ggu_gem_close_req) == 8u,      "ggu_gem_close_req size");
GGU_STATIC_ASSERT(sizeof(struct ggu_ib_desc) == 24u,           "ggu_ib_desc size");
GGU_STATIC_ASSERT(sizeof(struct ggu_submit_ib_req) == 400u,    "ggu_submit_ib_req size");
GGU_STATIC_ASSERT(sizeof(struct ggu_submit_ib_rsp) == 24u,     "ggu_submit_ib_rsp size");
GGU_STATIC_ASSERT(sizeof(struct ggu_wait_fence_req) == 24u,    "ggu_wait_fence_req size");
GGU_STATIC_ASSERT(sizeof(struct ggu_wait_fence_rsp) == 24u,    "ggu_wait_fence_rsp size");
GGU_STATIC_ASSERT(sizeof(struct ggu_syncobj_import_req) == 32u,"ggu_syncobj_import_req size");
GGU_STATIC_ASSERT(sizeof(struct ggu_syncobj_import_rsp) == 24u,"ggu_syncobj_import_rsp size");

#endif
