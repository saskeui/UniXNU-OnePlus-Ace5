/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SM8650 (giulia / OnePlus Ace 5) native opt-in Modem MPSS PAS 38+4 bring-up
 * engine with PERMANENT UFS LUN 5 READ-ONLY enforcement.
 *
 * Verified hardware & ABI evidence:
 *   - Live Ace 5 (28aa1a43) platform.pas.probe & platform.smem.status:
 *       smc64=1 pil_avail=0x3f mpss=1 (PAS 4) mpss_dtb=1 (PAS 38) ipa_fw=1 (PAS 15)
 *       SMEM 0x81d00000 / 2 MiB, mpss(p=1,boot=none), IPCC 0x406000 v2.0.3, hwl3=0
 *   - Ace 5 runtime.dts & stock modem_a.img (NON-HLOS.bin):
 *       mpss_region@8bc00000       [0x8bc00000..0x9b000000) 244 MiB (PAS 4, modem.mdt)
 *       q6_mpss_dtb_region@9b000000 [0x9b000000..0x9b080000) 512 KiB (PAS 38, modem_dtb.mdt)
 *       qcom,smp2p-modem: remote_pid=1, smem in=435 (0x1b3), out=428 (0x1ac),
 *         IPCC client=2, signal=2 (SMP2P) / signal=0 (GLINK), crash item=421.
 *
 * CRITICAL HARDWARE REDLINES (NON-NEGOTIABLE):
 *   1. UFS LUN 5 (/dev/block/sdf: modemst1, modemst2, fsg, fsc) MUST REMAIN
 *      100% READ-ONLY FOREVER (`physical_lun5_writes == 0`). This header has NO
 *      storage write callback and integrates giulia_modem_lun5_ro_guard.h.
 *   2. ZERO TrustZone-reserved GPIO {36, 37, 38, 39, 74} access (zero TLMM I/O).
 *   3. ZERO hardware writes on default boot (modem.mpss.status is writes=0).
 *   4. Live bring-up (modem.mpss.start) requires double opt-in (giulia_debug=1
 *      AND giulia_modem_mpss=1), a SHA-256 verified read-only GMFWPK1 pack,
 *      and strict carveout disjointness from XNU RAM, Gunyah, SMEM, FB, GPU, ADSP.
 *   5. Pure freestanding C11/C++14, zero FP (-mgeneral-regs-only), zero heap,
 *      zero <stdio.h>, Gunyah EL2 ESR.ISV=1 non-writeback ldr/str + dc cvac.
 */
#ifndef GIULIA_MODEM_MPSS_PAS_H
#define GIULIA_MODEM_MPSS_PAS_H
#include <stddef.h>
#include <stdint.h>
#ifndef UINT64_C
#define UINT64_C(x) x##ULL
#endif
#ifndef UINT32_C
#define UINT32_C(x) x##U
#endif
#ifndef UINT64_MAX
#define UINT64_MAX (~(uint64_t)0)
#endif
#ifndef UINT32_MAX
#define UINT32_MAX (~(uint32_t)0)
#endif

#include "giulia_modem_lun5_ro_guard.h"
#include "../platform/giulia_scm.h"
#include "../platform/giulia_scm_pas_probe.h"
#include "../platform/giulia_platform_qmp.h"

/* Verified SM8650 (giulia) MPSS carveouts & protected spans (runtime.dts). */
#define GMMP_MPSS_PHYS              UINT64_C(0x8bc00000)
#define GMMP_MPSS_BYTES             0x0f400000u /* 244 MiB (PAS 4) */
#define GMMP_DTB_PHYS               UINT64_C(0x9b000000)
#define GMMP_DTB_BYTES              0x00080000u /* 512 KiB (PAS 38) */
#define GMMP_CARVEOUT_PHYS          UINT64_C(0x8bc00000)
#define GMMP_CARVEOUT_BYTES         0x0f480000u /* 244.5 MiB [0x8bc00000..0x9b080000) */
#define GMMP_QLINK_PHYS             UINT64_C(0x84800000)
#define GMMP_QLINK_BYTES            0x00200000u
#define GMMP_DSM0_PHYS              UINT64_C(0x86b00000)
#define GMMP_DSM0_BYTES             0x04900000u
#define GMMP_DSM1_PHYS              UINT64_C(0x8b400000)
#define GMMP_DSM1_BYTES             0x00800000u

#define GMMP_CPUSYS_VM_PHYS         UINT64_C(0x80e00000)
#define GMMP_CPUSYS_VM_BYTES        0x00400000u
#define GMMP_SMEM_PHYS              GSPP_SMEM_PHYS
#define GMMP_SMEM_BYTES             GSPP_SMEM_BYTES
#define GMMP_IPA_FW_PHYS            UINT64_C(0x9b080000)
#define GMMP_IPA_FW_BYTES           0x0001a000u /* IPA FW + GSI */
#define GMMP_GPU_ZAP_PHYS           UINT64_C(0x9b09a000)
#define GMMP_GPU_ZAP_BYTES          0x00002000u
#define GMMP_MEDIA_CDSP_PHYS        UINT64_C(0x9b300000)
#define GMMP_MEDIA_CDSP_BYTES       0x02b80000u
#define GMMP_ADSP_CARVEOUT_PHYS     UINT64_C(0x9de80000)
#define GMMP_ADSP_CARVEOUT_BYTES    0x05300000u /* ADSP DTB + ADSP [0x9de80000..0xa3180000) */
#define GMMP_GPU_FENCE_PHYS         UINT64_C(0xd4e23000)
#define GMMP_GPU_FENCE_BYTES        0x002dd000u
#define GMMP_DISPLAY_RESV_PHYS      UINT64_C(0xd5100000)
#define GMMP_DISPLAY_RESV_BYTES     0x02b00000u
#define GMMP_TZAPPS_RESV_PHYS       UINT64_C(0xd8000000)
#define GMMP_TZAPPS_RESV_BYTES      0x1b800000u

#define GMMP_IPCC_MPROC_PHYS        GSPP_IPCC_MPROC_PHYS
#define GMMP_IPCC_SEND_PHYS         UINT64_C(0x0040600c)
#define GMMP_MUTEX_PHYS             GSPP_TCSR_SMEM_HWLOCK_PHYS
#define GMMP_IPCC_MPSS_GLINK        ((2u << 16) | 0u) /* IPCC client 2, signal 0 */
#define GMMP_IPCC_MPSS_SMP2P        ((2u << 16) | 2u) /* IPCC client 2, signal 2 */

#define GMMP_PAS_DTB                GSPP_PAS_MPSS_DTB /* 38 */
#define GMMP_PAS_MPSS               GSPP_PAS_MPSS     /* 4  */
#define GMMP_PAS_CMD_INIT           1u
#define GMMP_PAS_CMD_MEM_SETUP      2u
#define GMMP_PAS_CMD_AUTH           5u
#define GMMP_PAS_CMD_SHUTDOWN       6u
#define GMMP_SMC_PAS_SUPPORTED      GSPP_SMC_PAS_SUPPORTED_STD

#define GMMP_HOST_MPSS              GSPP_HOST_MPSS          /* 1 */
#define GMMP_SMEM_SMP2P_IN          GSPP_SMEM_MPSS_SMP2P_IN /* 435 */
#define GMMP_SMEM_SMP2P_OUT         GSPP_SMEM_MPSS_SMP2P_OUT /* 428 */
#define GMMP_SMEM_CRASH             GSPP_SMEM_MPSS_CRASH    /* 421 */
#define GMMP_SMEM_GLINK_DESC        GSPP_SMEM_GLINK_DESC    /* 478 */
#define GMMP_SMEM_GLINK_TX          GSPP_SMEM_GLINK_TX      /* 479 */
#define GMMP_SMEM_GLINK_RX          GSPP_SMEM_GLINK_RX      /* 480 */
#define GMMP_SMEM_GLINK_TX_BYTES    16384u
#define GMMP_SMP2P_STOP_REQ         (1u << 0)

#define GMMP_IMAGES                 2u
#define GMMP_MAX_SEGMENTS           100u
#define GMMP_PAGE                   4096u
#define GMMP_MAX_PACK_BYTES         (256u * 1024u * 1024u) /* 256 MiB (Ace 5 stock ~154 MiB) */
#define GMMP_CARVEOUT_CHUNK_BYTES   0x00200000u            /* 2 MiB max WC mapping window */
#define GMMP_META_PA_LIMIT          (UINT64_C(1) << 36)
#define GMMP_HWLOCK_TIMEOUT_US      1000000u
#define GMMP_DEFAULT_READY_MS       5000u
#define GMMP_DEFAULT_STOP_ACK_MS    500u
#define GMMP_MAX_EXTRA_SPANS        8u
#define GMMP_CRASH_MSG_BYTES        96u
#define GMMP_QMP_CMD_BYTES          64u
#define GMMP_QMP_CMD_WORDS          16u

/* Carveout conflict mask bits returned by gmmp_validate_carveout_disjoint(). */
#define GMMP_CONFLICT_BAD_INPUT     (1u << 0)
#define GMMP_CONFLICT_XNU_RAM       (1u << 1)
#define GMMP_CONFLICT_GUNYAH_HYP    (1u << 2)
#define GMMP_CONFLICT_SMEM          (1u << 3)
#define GMMP_CONFLICT_FRAMEBUFFER   (1u << 4)
#define GMMP_CONFLICT_GPU           (1u << 5)
#define GMMP_CONFLICT_ADSP          (1u << 6)
#define GMMP_CONFLICT_OTHER_FW      (1u << 7)
#define GMMP_CONFLICT_EXTRA_SPAN    (1u << 8)

enum gmmp_stage {
    GMMP_STAGE_IDLE           = 0u,
    GMMP_STAGE_VALIDATE_PACK  = 1u,
    GMMP_STAGE_CHECK_MAP      = 2u,
    GMMP_STAGE_SCM_PROBE      = 3u,
    GMMP_STAGE_SMEM_PREFLIGHT = 4u,
    GMMP_STAGE_ALLOC_META     = 5u,
    GMMP_STAGE_AOP_QMP        = 6u,
    GMMP_STAGE_SMEM_PREPARE   = 7u,
    GMMP_STAGE_PAS38_DTB      = 8u,
    GMMP_STAGE_PAS4_MPSS      = 9u,
    GMMP_STAGE_WAIT_SMP2P     = 10u,
    GMMP_STAGE_RUNNING        = 11u,
    GMMP_STAGE_STOPPING       = 12u,
    GMMP_STAGE_ROLLED_BACK    = 13u,
    GMMP_STAGE_QUARANTINED    = 14u
};

enum gmmp_error {
    GMMP_OK                   = 0,
    GMMP_E_ARG                = -1,
    GMMP_E_GATE               = -2,
    GMMP_E_LUN5_VIOLATION     = -3,
    GMMP_E_PACK               = -4,
    GMMP_E_PIN                = -5,
    GMMP_E_CARVEOUT_OVERLAP   = -6,
    GMMP_E_SCM_CONVENTION     = -7,
    GMMP_E_SCM_UNAVAILABLE    = -8,
    GMMP_E_SCM_SECURE         = -9,
    GMMP_E_SCM_TRANSPORT      = -10,
    GMMP_E_SMEM               = -11,
    GMMP_E_ALREADY_RUNNING    = -12,
    GMMP_E_HWLOCK             = -13,
    GMMP_E_META_ALLOC         = -14,
    GMMP_E_CARVEOUT_COPY      = -15,
    GMMP_E_MPSS_FATAL         = -16,
    GMMP_E_SMP2P_TIMEOUT      = -17,
    GMMP_E_QUARANTINED        = -18,
    GMMP_E_STATE              = -19
};

struct gmmp_image {
    uint32_t pas_id;
    uint32_t base;
    uint32_t bytes;
    uint32_t metadata_offset;
    uint32_t metadata_bytes;
    uint32_t first_segment;
    uint32_t segment_count;
    uint32_t load_bytes;
    uint32_t entry;
    uint32_t relocatable;
};

struct gmmp_segment {
    uint32_t image;
    uint32_t index;
    uint32_t offset;
    uint32_t bytes;
    uint32_t data_offset;
    uint32_t file_bytes;
    uint32_t flags;
    uint32_t _pad;
};

struct gmmp_plan {
    const uint8_t *pack;
    size_t pack_bytes;
    struct gmmp_image images[GMMP_IMAGES];
    struct gmmp_segment segments[GMMP_MAX_SEGMENTS];
    uint32_t segment_count;
    uint32_t _pad;
};

struct gmmp_span {
    uint64_t phys;
    uint64_t bytes;
};

struct gmmp_memmap {
    uint64_t xnu_ram_base;
    uint64_t xnu_ram_bytes;
    uint64_t fb_base;
    uint64_t fb_bytes;
    struct gmmp_span extra[GMMP_MAX_EXTRA_SPANS];
    uint32_t extra_count;
    uint32_t _pad;
};

struct gmmp_config {
    uint32_t debug_enabled;
    uint32_t mpss_opt_in;
    uint32_t ready_timeout_ms;
    uint32_t stop_ack_timeout_ms;
    uint32_t enable_aop_qmp;
    uint32_t lun5_ro_confirmed; /* MUST be 1; physical_lun5_writes MUST stay 0 */
};

/* Strictly NO UFS/block write callback exists in gmmp_ops (LUN 5 RO redline). */
struct gmmp_ops {
    void *cookie;
    int (*verify_pack)(void *cookie, const void *pack, size_t bytes);
    int (*smc_call)(void *cookie, struct ggs_regs *regs);
    int (*delay_ms)(void *cookie, unsigned ms);
    int (*delay_us)(void *cookie, unsigned us);
    int (*meta_alloc)(void *cookie, unsigned img_idx, const void *blob,
                      size_t bytes, uint64_t *pa_out);
    void (*meta_free)(void *cookie, unsigned img_idx);
    int (*carveout_write)(void *cookie, uint64_t pa, const void *src, size_t bytes);
    volatile uint8_t *(*smem_map)(void *cookie, uint64_t pa, size_t bytes);
    void (*smem_unmap)(void *cookie, volatile uint8_t *va, size_t bytes);
    int (*mmio_read32)(void *cookie, uint64_t pa, uint32_t *value);
    int (*mmio_write32)(void *cookie, uint64_t pa, uint32_t value);
    void (*barrier)(void *cookie);
    int (*aop_load_state)(void *cookie, unsigned enable);
    void (*checkpoint)(void *cookie, const char *step, uint32_t a, uint32_t b);
};

struct gmmp_smem_part {
    volatile uint8_t *base;
    uint32_t bytes;
    uint32_t cacheline;
};

struct gmmp_ro_snapshot {
    struct gspp_smem_ipc_report smem_ipc;
    uint64_t physical_lun5_writes; /* ALWAYS 0 */
    uint32_t debug_enabled;
    uint32_t mpss_opt_in;
    uint32_t modem_mode;
    uint32_t lun5_ro_enforced;
    uint32_t pack_present;
    uint32_t pack_verified;
    uint32_t pack_bytes;
    uint32_t dtb_load_bytes;
    uint32_t mpss_load_bytes;
    uint32_t segment_count;
    uint32_t carveout_disjoint;
    uint32_t conflict_mask;
};

struct gmmp_state {
    struct gmmp_plan plan;
    struct ggs_state scm;
    struct gml5_guard lun5_guard;
    struct gmmp_smem_part smem_part;
    volatile uint8_t *smem_va;
    uint64_t meta_pa[GMMP_IMAGES];
    uint64_t copied_bytes;
    uint64_t zeroed_bytes;
    uint64_t hw_writes;
    uint64_t physical_lun5_writes; /* PERMANENT INVARIANT: == 0 forever! */
    uint64_t last_smc_x0;
    uint64_t last_smc_x1;
    uint32_t stage;
    int32_t last_error;
    int32_t aop_qmp_rc;
    int32_t rollback_rc;
    uint32_t conflict_mask;
    uint32_t pil_avail_mask;
    uint32_t meta_mask;
    uint32_t init_mask;
    uint32_t auth_mask;
    uint32_t pas_calls;
    uint32_t last_pas_cmd;
    uint32_t last_pas_id;
    uint32_t smp2p_state;
    uint32_t smp2p_flags;
    uint32_t smp2p_ipa_state;
    uint32_t glink_rx_bytes;
    uint8_t aop_voted_on;
    uint8_t smem_mapped;
    uint8_t smem_prepared;
    uint8_t smp2p_saw_low;
    uint8_t pas38_auth;
    uint8_t pas4_auth;
    uint8_t smp2p_ready;
    uint8_t smp2p_fatal;
    uint8_t smp2p_handover;
    uint8_t smp2p_stop_ack;
    uint8_t glink_rx_present;
    uint8_t meta_below_4g_mask;
    uint8_t rollback_attempted;
    uint8_t rollback_ok;
    uint8_t quarantined;
    uint8_t running;
    uint8_t crash_msg_present;
    uint8_t _pad[7];
    char crash_msg[GMMP_CRASH_MSG_BYTES];
};

#if defined(__aarch64__) && !defined(GMMP_HOST_TEST)
/* Gunyah EL2-safe non-writeback 32-bit MMIO helpers (ESR.ISV=1). */
static inline uint32_t gmmp_aarch64_mmio_read32(uintptr_t base, uint32_t offset)
{
    uintptr_t addr = base + (uintptr_t)offset;
    uint32_t v;
    __asm__ volatile("ldr %w0, [%1]" : "=r"(v) : "r"(addr) : "memory");
    __asm__ volatile("dmb oshld" ::: "memory");
    return v;
}

static inline void gmmp_aarch64_mmio_write32(uintptr_t base, uint32_t offset, uint32_t v)
{
    uintptr_t addr = base + (uintptr_t)offset;
    __asm__ volatile("str %w0, [%1]" : : "r"(v), "r"(addr) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

static inline int gmmp_aarch64_cache_clean(const void *cpu, size_t bytes)
{
    uintptr_t start = (uintptr_t)cpu;
    uint64_t ctr = 0ULL;
    if (!cpu || !bytes || bytes - 1u > (~(uintptr_t)0) - start) {
        return 0;
    }
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    size_t line = (size_t)4u << ((ctr >> 16) & 15u);
    if (!line || line > 4096u) {
        return 0;
    }
    uintptr_t last = (start + bytes - 1u) & ~(uintptr_t)(line - 1u);
    uintptr_t at = start & ~(uintptr_t)(line - 1u);
    for (;;) {
        __asm__ volatile("dc cvac, %0" : : "r"(at) : "memory");
        if (at == last) {
            break;
        }
        at += line;
    }
    __asm__ volatile("dsb sy" ::: "memory");
    return 1;
}
#endif

static inline void gmmp_zero(void *ptr, size_t bytes)
{
    uint8_t *p = (uint8_t *)ptr;
    for (size_t i = 0u; i < bytes; i++) {
        p[i] = 0u;
    }
}

static inline uint16_t gmmp_u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t gmmp_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint16_t gmmp_vle16(const volatile uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t gmmp_vle32(const volatile uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void gmmp_vput16(volatile uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static inline void gmmp_vput32(volatile uint8_t *p, uint32_t v)
{
    for (unsigned i = 0u; i < 4u; i++) {
        p[i] = (uint8_t)((v >> (8u * i)) & 0xffu);
    }
}

static inline int gmmp_mem_is_zero(const uint8_t *p, size_t n)
{
    for (size_t i = 0u; i < n; i++) {
        if (p[i] != 0u) {
            return 0;
        }
    }
    return 1;
}

static inline uint64_t gmmp_align_page(uint64_t n)
{
    return (n + (uint64_t)(GMMP_PAGE - 1u)) & ~(uint64_t)(GMMP_PAGE - 1u);
}

static inline uint32_t gmmp_align8(uint32_t n)
{
    return (n + 7u) & ~7u;
}

/* Defensive guard: TrustZone-reserved GPIOs on SM8650 MUST never be touched. */
static inline int gmmp_gpio_allowed(uint32_t gpio)
{
    if (gpio == 36u || gpio == 37u || gpio == 38u || gpio == 39u || gpio == 74u) {
        return 0;
    }
    return 1;
}

static inline int gmmp_span_valid(uint64_t base, uint64_t bytes)
{
    return bytes != 0ULL && base <= UINT64_MAX - bytes;
}

static inline int gmmp_span_overlap(uint64_t a, uint64_t an, uint64_t b, uint64_t bn)
{
    if (!an || !bn) {
        return 0;
    }
    return a < b + bn && b < a + an;
}

static inline int gmmp_span_hits_mpss_or_smem(uint64_t base, uint64_t bytes)
{
    return gmmp_span_overlap(base, bytes, GMMP_CARVEOUT_PHYS, (uint64_t)GMMP_CARVEOUT_BYTES) ||
           gmmp_span_overlap(base, bytes, GMMP_SMEM_PHYS, (uint64_t)GMMP_SMEM_BYTES);
}

/* Verify that MPSS carveout [0x8bc00000..0x9b080000) and SMEM [0x81d00000..0x81f00000)
 * match SM8650 DT bounds and are strictly disjoint from XNU RAM, Gunyah hyp,
 * CPUSYS VM, framebuffer, GPU ZAP/fence, ADSP, IPA, Camera/Video/CDSP, TZApps,
 * and caller extra spans.
 */
static inline int gmmp_validate_carveout_disjoint(const struct gmmp_memmap *mm,
    uint32_t *conflict_mask_out)
{
    uint32_t mask = 0u;
    if (conflict_mask_out) {
        *conflict_mask_out = 0u;
    }
    if (!mm || !gmmp_span_valid(mm->xnu_ram_base, mm->xnu_ram_bytes) ||
        mm->xnu_ram_base == 0ULL || mm->extra_count > GMMP_MAX_EXTRA_SPANS) {
        mask |= GMMP_CONFLICT_BAD_INPUT;
        if (conflict_mask_out) {
            *conflict_mask_out = mask;
        }
        return GMMP_E_CARVEOUT_OVERLAP;
    }
    if (mm->fb_bytes != 0ULL && !gmmp_span_valid(mm->fb_base, mm->fb_bytes)) {
        mask |= GMMP_CONFLICT_BAD_INPUT;
    }
    if (gmmp_span_overlap(GMMP_MPSS_PHYS, (uint64_t)GMMP_MPSS_BYTES,
                          GMMP_DTB_PHYS, (uint64_t)GMMP_DTB_BYTES) ||
        GMMP_MPSS_PHYS + (uint64_t)GMMP_MPSS_BYTES != GMMP_DTB_PHYS ||
        GMMP_MPSS_PHYS != GMMP_CARVEOUT_PHYS ||
        GMMP_MPSS_BYTES + GMMP_DTB_BYTES != GMMP_CARVEOUT_BYTES) {
        mask |= GMMP_CONFLICT_BAD_INPUT;
    }
    if (gmmp_span_overlap(GMMP_CARVEOUT_PHYS, (uint64_t)GMMP_CARVEOUT_BYTES,
                          GMMP_SMEM_PHYS, (uint64_t)GMMP_SMEM_BYTES)) {
        mask |= GMMP_CONFLICT_SMEM;
    }
    if (gmmp_span_hits_mpss_or_smem(mm->xnu_ram_base, mm->xnu_ram_bytes)) {
        mask |= GMMP_CONFLICT_XNU_RAM;
    }
    if (gmmp_span_hits_mpss_or_smem(GSPP_GUNYAH_HYP_PHYS, (uint64_t)GSPP_GUNYAH_HYP_BYTES) ||
        gmmp_span_hits_mpss_or_smem(GMMP_CPUSYS_VM_PHYS, (uint64_t)GMMP_CPUSYS_VM_BYTES)) {
        mask |= GMMP_CONFLICT_GUNYAH_HYP;
    }
    if (gmmp_span_hits_mpss_or_smem(GMMP_DISPLAY_RESV_PHYS, (uint64_t)GMMP_DISPLAY_RESV_BYTES) ||
        (mm->fb_bytes != 0ULL && gmmp_span_valid(mm->fb_base, mm->fb_bytes) &&
         gmmp_span_hits_mpss_or_smem(mm->fb_base, mm->fb_bytes))) {
        mask |= GMMP_CONFLICT_FRAMEBUFFER;
    }
    if (gmmp_span_hits_mpss_or_smem(GMMP_GPU_ZAP_PHYS, (uint64_t)GMMP_GPU_ZAP_BYTES) ||
        gmmp_span_hits_mpss_or_smem(GMMP_GPU_FENCE_PHYS, (uint64_t)GMMP_GPU_FENCE_BYTES)) {
        mask |= GMMP_CONFLICT_GPU;
    }
    if (gmmp_span_hits_mpss_or_smem(GMMP_ADSP_CARVEOUT_PHYS, (uint64_t)GMMP_ADSP_CARVEOUT_BYTES)) {
        mask |= GMMP_CONFLICT_ADSP;
    }
    if (gmmp_span_hits_mpss_or_smem(GMMP_IPA_FW_PHYS, (uint64_t)GMMP_IPA_FW_BYTES) ||
        gmmp_span_hits_mpss_or_smem(GMMP_MEDIA_CDSP_PHYS, (uint64_t)GMMP_MEDIA_CDSP_BYTES) ||
        gmmp_span_hits_mpss_or_smem(GMMP_TZAPPS_RESV_PHYS, (uint64_t)GMMP_TZAPPS_RESV_BYTES)) {
        mask |= GMMP_CONFLICT_OTHER_FW;
    }
    for (uint32_t i = 0u; i < mm->extra_count; i++) {
        if (!gmmp_span_valid(mm->extra[i].phys, mm->extra[i].bytes)) {
            mask |= GMMP_CONFLICT_BAD_INPUT;
            continue;
        }
        if (gmmp_span_hits_mpss_or_smem(mm->extra[i].phys, mm->extra[i].bytes)) {
            mask |= GMMP_CONFLICT_EXTRA_SPAN;
        }
    }
    if (conflict_mask_out) {
        *conflict_mask_out = mask;
    }
    return mask == 0u ? GMMP_OK : GMMP_E_CARVEOUT_OVERLAP;
}

/* Format 64-byte (16 LE uint32_t words) AOP QMP load_state command for MPSS. */
static inline int gmmp_format_qmp_load_state(uint32_t enable, uint32_t out_words[GMMP_QMP_CMD_WORDS])
{
    static const char msg_on[]  = "{class: image, res: load_state, name: modem, val: on}";
    static const char msg_off[] = "{class: image, res: load_state, name: modem, val: off}";
    if (!out_words) {
        return GMMP_E_ARG;
    }
    for (unsigned i = 0u; i < GMMP_QMP_CMD_WORDS; i++) {
        out_words[i] = 0u;
    }
    const char *src = enable ? msg_on : msg_off;
    size_t idx = 0u;
    while (src[idx] != '\0') {
        if (idx >= GMMP_QMP_CMD_BYTES - 1u) {
            return GMMP_E_ARG;
        }
        out_words[idx / 4u] |= ((uint32_t)(uint8_t)src[idx]) << ((idx & 3u) * 8u);
        idx++;
    }
    return GMMP_OK;
}

/* Validate a GMFWPK1 binary pack completely before any allocation or HW call. */
static inline int gmmp_validate_pack(const void *data, size_t bytes, struct gmmp_plan *plan)
{
    static const uint8_t magic[8] = { 'G','M','F','W','P','K','1',0u };
    const uint8_t *p = (const uint8_t *)data;
    if (!p || !plan || bytes < GMMP_PAGE || bytes > GMMP_MAX_PACK_BYTES || (bytes % GMMP_PAGE) != 0u) {
        return GMMP_E_PACK;
    }
    for (unsigned i = 0u; i < 8u; i++) {
        if (p[i] != magic[i]) {
            return GMMP_E_PACK;
        }
    }
    uint32_t seg_count = gmmp_u32(p + 16u);
    if (gmmp_u32(p + 8u) != (uint32_t)bytes || gmmp_u32(p + 12u) != 2u ||
        seg_count < 2u || seg_count > GMMP_MAX_SEGMENTS ||
        gmmp_u32(p + 20u) != 1u || gmmp_u32(p + 24u) != 64u || gmmp_u32(p + 28u) != 192u ||
        !gmmp_mem_is_zero(p + 32u, 32u) ||
        !gmmp_mem_is_zero(p + 192u + (size_t)seg_count * 32u,
                          GMMP_PAGE - 192u - (size_t)seg_count * 32u)) {
        return GMMP_E_PACK;
    }
    gmmp_zero(plan, sizeof(*plan));
    plan->pack = p;
    plan->pack_bytes = bytes;
    plan->segment_count = seg_count;

    uint32_t next_seg = 0u;
    uint64_t cursor = GMMP_PAGE;
    for (unsigned i = 0u; i < GMMP_IMAGES; i++) {
        struct gmmp_image *im = &plan->images[i];
        const uint8_t *r = p + 64u + (size_t)i * 64u;
        im->pas_id = gmmp_u32(r + 0u);
        im->base = gmmp_u32(r + 4u);
        im->bytes = gmmp_u32(r + 8u);
        im->metadata_offset = gmmp_u32(r + 12u);
        im->metadata_bytes = gmmp_u32(r + 16u);
        im->first_segment = gmmp_u32(r + 20u);
        im->segment_count = gmmp_u32(r + 24u);
        im->load_bytes = gmmp_u32(r + 28u);
        im->entry = gmmp_u32(r + 32u);
        im->relocatable = gmmp_u32(r + 36u);

        uint32_t exp_pas = (i == 0u) ? GMMP_PAS_DTB : GMMP_PAS_MPSS;
        uint32_t exp_base = (i == 0u) ? (uint32_t)GMMP_DTB_PHYS : (uint32_t)GMMP_MPSS_PHYS;
        uint32_t exp_cap  = (i == 0u) ? GMMP_DTB_BYTES : GMMP_MPSS_BYTES;
        if (im->pas_id != exp_pas || im->base != exp_base || im->bytes != exp_cap ||
            !gmmp_mem_is_zero(r + 40u, 24u) || im->relocatable != 1u ||
            im->segment_count == 0u || im->first_segment != next_seg ||
            im->segment_count > seg_count - next_seg ||
            (uint64_t)im->metadata_offset != cursor || im->metadata_bytes < 52u ||
            (size_t)im->metadata_offset > bytes ||
            (size_t)im->metadata_bytes > bytes - (size_t)im->metadata_offset) {
            return GMMP_E_PACK;
        }

        const uint8_t *m = p + im->metadata_offset;
        if (gmmp_u32(m) != UINT32_C(0x464c457f) || m[4] != 1u || m[5] != 1u || m[6] != 1u ||
            gmmp_u16(m + 16u) != 2u || gmmp_u16(m + 18u) != (uint16_t)(i ? 164u : 1u) ||
            gmmp_u32(m + 20u) != 1u || gmmp_u32(m + 24u) != im->entry ||
            gmmp_u32(m + 28u) != 52u || gmmp_u16(m + 40u) != 52u || gmmp_u16(m + 42u) != 32u) {
            return GMMP_E_PACK;
        }
        uint32_t phnum = gmmp_u16(m + 44u);
        uint32_t header_bytes = 52u + phnum * 32u;
        if (phnum < 3u || phnum > GMMP_MAX_SEGMENTS || header_bytes > im->metadata_bytes) {
            return GMMP_E_PACK;
        }
        if (gmmp_u32(m + 52u) != 0u || gmmp_u32(m + 56u) != 0u ||
            gmmp_u32(m + 68u) != header_bytes || gmmp_u32(m + 72u) != 0u) {
            return GMMP_E_PACK;
        }

        uint32_t hash_bytes = 0u, hashes = 0u, load_count = 0u;
        uint64_t lowest = UINT64_MAX, highest = 0ULL;
        for (uint32_t j = 1u; j < phnum; j++) {
            const uint8_t *ph = m + 52u + j * 32u;
            uint32_t kind = gmmp_u32(ph + 0u);
            uint32_t pa = gmmp_u32(ph + 12u);
            uint32_t file_sz = gmmp_u32(ph + 16u);
            uint32_t mem_sz = gmmp_u32(ph + 20u);
            uint32_t flags = gmmp_u32(ph + 24u);
            uint32_t align = gmmp_u32(ph + 28u);
            uint64_t end = (uint64_t)pa + (uint64_t)mem_sz;
            if ((flags & UINT32_C(0x07000000)) == UINT32_C(0x02000000)) {
                if (kind != 0u || !file_sz || mem_sz != file_sz) {
                    return GMMP_E_PACK;
                }
                hashes++;
                hash_bytes = file_sz;
                continue;
            }
            if (kind != 1u || !mem_sz || file_sz > mem_sz ||
                (flags & UINT32_C(0x08000000)) == 0u ||
                end > UINT64_C(0x100000000) || (align != 0u && (align & (align - 1u)) != 0u)) {
                return GMMP_E_PACK;
            }
            if ((uint64_t)pa < lowest) {
                lowest = (uint64_t)pa;
            }
            if (end > highest) {
                highest = end;
            }
            load_count++;
        }
        if (hashes != 1u || (uint64_t)header_bytes + (uint64_t)hash_bytes != (uint64_t)im->metadata_bytes ||
            load_count != im->segment_count || (lowest & (uint64_t)(GMMP_PAGE - 1u)) != 0ULL ||
            lowest < (uint64_t)im->base || highest > (uint64_t)im->base + (uint64_t)im->bytes ||
            (uint64_t)im->entry < lowest || (uint64_t)im->entry >= highest ||
            gmmp_align_page(highest) - lowest != (uint64_t)im->load_bytes ||
            im->load_bytes > im->bytes) {
            return GMMP_E_PACK;
        }
        cursor = gmmp_align_page(cursor + (uint64_t)im->metadata_bytes);
        if (cursor > (uint64_t)bytes ||
            !gmmp_mem_is_zero(p + im->metadata_offset + im->metadata_bytes,
                              (size_t)(cursor - (uint64_t)im->metadata_offset - (uint64_t)im->metadata_bytes))) {
            return GMMP_E_PACK;
        }
        for (uint32_t j = 1u; j < phnum; j++) {
            const uint8_t *ph = m + 52u + j * 32u;
            uint32_t flags = gmmp_u32(ph + 24u);
            if ((flags & UINT32_C(0x07000000)) == UINT32_C(0x02000000)) {
                continue;
            }
            const uint8_t *sr = p + 192u + (size_t)next_seg * 32u;
            struct gmmp_segment *seg = &plan->segments[next_seg];
            seg->image = gmmp_u32(sr + 0u);
            seg->index = gmmp_u32(sr + 4u);
            seg->offset = gmmp_u32(sr + 8u);
            seg->bytes = gmmp_u32(sr + 12u);
            seg->data_offset = gmmp_u32(sr + 16u);
            seg->file_bytes = gmmp_u32(sr + 20u);
            seg->flags = gmmp_u32(sr + 24u);
            if (seg->image != i || seg->index != j ||
                (uint64_t)seg->offset != (uint64_t)gmmp_u32(ph + 12u) - lowest ||
                seg->bytes != gmmp_u32(ph + 20u) || seg->file_bytes != gmmp_u32(ph + 16u) ||
                seg->flags != flags || gmmp_u32(sr + 28u) != 0u ||
                seg->offset > im->bytes || seg->bytes > im->bytes - seg->offset) {
                return GMMP_E_PACK;
            }
            for (uint32_t k = im->first_segment; k < next_seg; k++) {
                const struct gmmp_segment *old = &plan->segments[k];
                if (gmmp_span_overlap((uint64_t)seg->offset, (uint64_t)seg->bytes,
                                      (uint64_t)old->offset, (uint64_t)old->bytes)) {
                    return GMMP_E_PACK;
                }
            }
            if (seg->file_bytes != 0u) {
                if ((uint64_t)seg->data_offset != cursor ||
                    (size_t)seg->data_offset > bytes ||
                    (size_t)seg->file_bytes > bytes - (size_t)seg->data_offset) {
                    return GMMP_E_PACK;
                }
                uint64_t end = cursor + (uint64_t)seg->file_bytes;
                cursor = gmmp_align_page(end);
                if (cursor > (uint64_t)bytes ||
                    !gmmp_mem_is_zero(p + (size_t)end, (size_t)(cursor - end))) {
                    return GMMP_E_PACK;
                }
            } else if (seg->data_offset != 0u) {
                return GMMP_E_PACK;
            }
            next_seg++;
        }
    }
    return (next_seg == seg_count && cursor == (uint64_t)bytes) ? GMMP_OK : GMMP_E_PACK;
}

/* ---- Self-contained SMEM host-1 partition/item/SMP2P helpers (zero cross-driver includes) ---- */
static inline int gmmp_smem_resolve_mpss(volatile uint8_t *base, uint32_t bytes,
    struct gmmp_smem_part *out)
{
    if (!base || !out || bytes < GSPP_SMEM_TOC_TAIL_BYTES || (bytes & 3u) != 0u) {
        return GMMP_E_SMEM;
    }
    volatile uint8_t *toc = base + (bytes - GSPP_SMEM_TOC_TAIL_BYTES);
    if (gmmp_vle32(toc) != GSPP_SMEM_TOC_MAGIC || gmmp_vle32(toc + 4u) != 1u) {
        return GMMP_E_SMEM;
    }
    uint32_t count = gmmp_vle32(toc + 8u);
    if (count > GSPP_SMEM_TOC_MAX_ENTRIES) {
        return GMMP_E_SMEM;
    }
    for (int pass = 0; pass < 2; pass++) {
        unsigned found = 0u;
        struct gmmp_smem_part res = { NULL, 0u, 0u };
        for (uint32_t i = 0u; i < count; i++) {
            volatile uint8_t *e = toc + 32u + 48u * i;
            uint16_t h0 = gmmp_vle16(e + 12u);
            uint16_t h1 = gmmp_vle16(e + 14u);
            if (pass == 0) {
                if (!((h0 == GSPP_HOST_AP && h1 == GMMP_HOST_MPSS) ||
                      (h1 == GSPP_HOST_AP && h0 == GMMP_HOST_MPSS))) {
                    continue;
                }
            } else {
                if (h0 != GSPP_SMEM_GLOBAL_HOST || h1 != GSPP_SMEM_GLOBAL_HOST) {
                    continue;
                }
            }
            uint32_t off = gmmp_vle32(e + 0u);
            uint32_t sz  = gmmp_vle32(e + 4u);
            uint32_t line = gmmp_vle32(e + 16u);
            if (!off || !sz) {
                continue;
            }
            if (++found != 1u || off < GSPP_SMEM_TOC_TAIL_BYTES || sz < 32u ||
                sz > bytes - GSPP_SMEM_TOC_TAIL_BYTES ||
                off > bytes - GSPP_SMEM_TOC_TAIL_BYTES - sz ||
                (off & 7u) != 0u || !line || (line & (line - 1u)) != 0u || line > sz) {
                return GMMP_E_SMEM;
            }
            volatile uint8_t *p = base + off;
            uint32_t u_off = gmmp_vle32(p + 12u);
            uint32_t c_off = gmmp_vle32(p + 16u);
            if (gmmp_vle32(p) != GSPP_SMEM_PRT_MAGIC ||
                gmmp_vle16(p + 4u) != h0 || gmmp_vle16(p + 6u) != h1 ||
                gmmp_vle32(p + 8u) != sz || u_off < 32u || u_off > c_off || c_off > sz) {
                return GMMP_E_SMEM;
            }
            res.base = p;
            res.bytes = sz;
            res.cacheline = line;
        }
        if (found == 1u) {
            *out = res;
            return GMMP_OK;
        }
    }
    return GMMP_E_SMEM;
}

/* Returns 1=found, 0=absent, negative=corrupt. Pure byte-safe volatile access. */
static inline int gmmp_smem_get_item(const struct gmmp_smem_part *part, uint16_t item,
    volatile uint8_t **ptr_out, uint32_t *bytes_out)
{
    if (!part || !part->base || part->bytes < 32u || !ptr_out || !bytes_out ||
        !part->cacheline || (part->cacheline & (part->cacheline - 1u)) != 0u ||
        part->cacheline > part->bytes) {
        return GMMP_E_SMEM;
    }
    volatile uint8_t *b = part->base;
    uint32_t u = gmmp_vle32(b + 12u);
    uint32_t c = gmmp_vle32(b + 16u);
    if (u < 32u || u > c || c > part->bytes) {
        return GMMP_E_SMEM;
    }
    uint32_t off = 32u;
    while (off < u) {
        if (u - off < 16u || gmmp_vle16(b + off) != GSPP_SMEM_ITEM_MAGIC) {
            return GMMP_E_SMEM;
        }
        uint16_t id = gmmp_vle16(b + off + 2u);
        uint32_t sz = gmmp_vle32(b + off + 4u);
        uint16_t pad_d = gmmp_vle16(b + off + 8u);
        uint16_t pad_h = gmmp_vle16(b + off + 10u);
        if (!sz || (sz & 7u) != 0u || (uint32_t)pad_d >= sz ||
            (uint32_t)pad_h > u - off - 16u || sz > u - off - 16u - (uint32_t)pad_h) {
            return GMMP_E_SMEM;
        }
        if (id == item) {
            *ptr_out = b + off + 16u + (uint32_t)pad_h;
            *bytes_out = sz - (uint32_t)pad_d;
            return 1;
        }
        off += 16u + (uint32_t)pad_h + sz;
    }
    if (c == part->bytes) {
        return 0;
    }
    uint32_t hs = (16u + part->cacheline - 1u) & ~(part->cacheline - 1u);
    if (hs > part->bytes - c) {
        return GMMP_E_SMEM;
    }
    off = part->bytes - hs;
    while (off > c) {
        if (part->bytes - off < 16u || gmmp_vle16(b + off) != GSPP_SMEM_ITEM_MAGIC) {
            return GMMP_E_SMEM;
        }
        uint16_t id = gmmp_vle16(b + off + 2u);
        uint32_t sz = gmmp_vle32(b + off + 4u);
        uint16_t pad_d = gmmp_vle16(b + off + 8u);
        if (!sz || (sz & (part->cacheline - 1u)) != 0u || (uint32_t)pad_d >= sz || sz > off - c) {
            return GMMP_E_SMEM;
        }
        if (id == item) {
            *ptr_out = b + off - sz;
            *bytes_out = sz - (uint32_t)pad_d;
            return 1;
        }
        if (off - sz == c) {
            return 0;
        }
        if (hs > off - sz - c) {
            return GMMP_E_SMEM;
        }
        off -= sz + hs;
    }
    return 0;
}

static inline int gmmp_smem_alloc_locked(const struct gmmp_smem_part *part, uint16_t item,
    uint32_t bytes, void (*barrier)(void *), void *cookie)
{
    volatile uint8_t *existing = NULL;
    uint32_t existing_bytes = 0u;
    if (!part || !part->base || !barrier || !bytes) {
        return GMMP_E_SMEM;
    }
    barrier(cookie);
    int r = gmmp_smem_get_item(part, item, &existing, &existing_bytes);
    if (r < 0) {
        return GMMP_E_SMEM;
    }
    if (r == 1) {
        return existing_bytes == bytes ? GMMP_OK : GMMP_E_SMEM;
    }
    uint32_t u = gmmp_vle32(part->base + 12u);
    uint32_t c = gmmp_vle32(part->base + 16u);
    uint32_t aligned = gmmp_align8(bytes);
    if (u > c || c > part->bytes || c - u < 16u || aligned > c - u - 16u) {
        return GMMP_E_SMEM;
    }
    volatile uint8_t *e = part->base + u;
    gmmp_vput16(e + 0u, GSPP_SMEM_ITEM_MAGIC);
    gmmp_vput16(e + 2u, item);
    gmmp_vput32(e + 4u, aligned);
    gmmp_vput16(e + 8u, (uint16_t)(aligned - bytes));
    gmmp_vput16(e + 10u, 0u);
    gmmp_vput32(e + 12u, 0u);
    for (uint32_t i = 0u; i < aligned; i++) {
        e[16u + i] = 0u;
    }
    barrier(cookie);
    gmmp_vput32(part->base + 12u, u + 16u + aligned);
    barrier(cookie);
    return GMMP_OK;
}

static inline int gmmp_smp2p_init_outbound(volatile uint8_t *p, uint32_t bytes,
    void (*barrier)(void *), void *cookie)
{
    static const char name[] = "master-kernel";
    if (!p || bytes != GSPP_SMP2P_BYTES || !barrier) {
        return GMMP_E_SMEM;
    }
    p[4] = 0u;
    barrier(cookie);
    for (uint32_t i = 0u; i < bytes; i++) {
        p[i] = 0u;
    }
    gmmp_vput32(p + 0u, GSPP_SMP2P_MAGIC);
    gmmp_vput16(p + 8u, GSPP_HOST_AP);
    gmmp_vput16(p + 10u, GMMP_HOST_MPSS);
    gmmp_vput16(p + 12u, GSPP_SMP2P_MAX_ENTRIES);
    gmmp_vput16(p + 14u, 1u);
    for (size_t i = 0u; i < sizeof(name); i++) {
        p[20u + i] = (uint8_t)name[i];
    }
    barrier(cookie);
    p[4] = 1u;
    barrier(cookie);
    return GMMP_OK;
}

static inline int gmmp_smp2p_read_entry(const volatile uint8_t *p, uint32_t bytes,
    const char *want_name, uint32_t *state_out, uint32_t *flags_out)
{
    if (!p || bytes != GSPP_SMP2P_BYTES || !want_name || !state_out || !flags_out) {
        return GMMP_E_SMEM;
    }
    if (p[4] != 1u) {
        return 0; /* unpublished */
    }
    if (gmmp_vle32(p) != GSPP_SMP2P_MAGIC ||
        gmmp_vle16(p + 8u) != GMMP_HOST_MPSS ||
        gmmp_vle16(p + 10u) != GSPP_HOST_AP ||
        gmmp_vle16(p + 12u) != GSPP_SMP2P_MAX_ENTRIES) {
        return GMMP_E_SMEM;
    }
    uint16_t valid = gmmp_vle16(p + 14u);
    if (valid > GSPP_SMP2P_MAX_ENTRIES) {
        return GMMP_E_SMEM;
    }
    unsigned found = 0u;
    uint32_t val = 0u;
    for (unsigned i = 0u; i < (unsigned)valid; i++) {
        const volatile uint8_t *e = p + 20u + 20u * i;
        uint8_t name_copy[16];
        for (unsigned j = 0u; j < 16u; j++) {
            name_copy[j] = e[j];
        }
        if (gspp_name_eq16(name_copy, want_name)) {
            if (++found != 1u) {
                return GMMP_E_SMEM;
            }
            val = gmmp_vle32(e + 16u);
        }
    }
    if (!found) {
        return 0;
    }
    *state_out = val;
    *flags_out = gmmp_vle32(p + 16u);
    return 1;
}

static inline void gmmp_default_config(struct gmmp_config *cfg)
{
    if (!cfg) {
        return;
    }
    gmmp_zero(cfg, sizeof(*cfg));
    cfg->ready_timeout_ms = GMMP_DEFAULT_READY_MS;
    cfg->stop_ack_timeout_ms = GMMP_DEFAULT_STOP_ACK_MS;
    cfg->enable_aop_qmp = 1u;
    cfg->lun5_ro_confirmed = 1u;
}

static inline void gmmp_checkpoint(const struct gmmp_ops *ops, const char *step,
    uint32_t a, uint32_t b)
{
    if (ops && ops->checkpoint) {
        ops->checkpoint(ops->cookie, step, a, b);
    }
}

/* Strictly read-only status probe for `modem.mpss.status`. Guaranteed writes=0,
 * zero SMC calls, zero LUN 5 writes. Safe on every boot. */
static inline int gmmp_status_ro(const struct gmmp_memmap *mm,
    const void *pack, size_t pack_bytes, uint32_t pack_verified,
    uint32_t debug_enabled, uint32_t mpss_opt_in, uint32_t modem_mode,
    const struct gspp_smem_ro_io *smem_ro, const struct gspp_ipcc_ro_io *ipcc_ro,
    struct gmmp_ro_snapshot *out)
{
    if (!out) {
        return GMMP_E_ARG;
    }
    gmmp_zero(out, sizeof(*out));
    out->physical_lun5_writes = 0ULL;
    out->lun5_ro_enforced = 1u;
    out->debug_enabled = (debug_enabled != 0u) ? 1u : 0u;
    out->mpss_opt_in = (mpss_opt_in != 0u) ? 1u : 0u;
    out->modem_mode = modem_mode;
    out->pack_present = (pack != NULL && pack_bytes >= GMMP_PAGE) ? 1u : 0u;
    out->pack_verified = (pack_verified != 0u && out->pack_present != 0u) ? 1u : 0u;
    out->pack_bytes = (pack_bytes <= (size_t)UINT32_MAX) ? (uint32_t)pack_bytes : 0u;

    if (out->pack_present && pack_bytes <= (size_t)GMMP_MAX_PACK_BYTES) {
        const uint8_t *p = (const uint8_t *)pack;
        static const uint8_t magic[8] = { 'G','M','F','W','P','K','1',0u };
        int hdr_ok = 1;
        for (unsigned i = 0u; i < 8u; i++) {
            if (p[i] != magic[i]) {
                hdr_ok = 0;
            }
        }
        if (hdr_ok && gmmp_u32(p + 8u) == out->pack_bytes && gmmp_u32(p + 12u) == 2u) {
            out->segment_count = gmmp_u32(p + 16u);
            out->dtb_load_bytes = gmmp_u32(p + 64u + 28u);
            out->mpss_load_bytes = gmmp_u32(p + 128u + 28u);
        }
    }

    uint32_t cmask = 0u;
    if (gmmp_validate_carveout_disjoint(mm, &cmask) == GMMP_OK) {
        out->carveout_disjoint = 1u;
    }
    out->conflict_mask = cmask;

    if (smem_ro && smem_ro->read_bytes) {
        (void)gspp_inspect_smem_ro(GMMP_SMEM_PHYS, GMMP_SMEM_BYTES, smem_ro, &out->smem_ipc);
    } else {
        out->smem_ipc.smem_phys = GMMP_SMEM_PHYS;
        out->smem_ipc.smem_bytes = GMMP_SMEM_BYTES;
        out->smem_ipc.smem_result = GSPP_E_UNAVAILABLE;
    }
    if (ipcc_ro && ipcc_ro->read_ipcc32) {
        (void)gspp_inspect_ipcc_ro(ipcc_ro, 0u, &out->smem_ipc);
    } else {
        out->smem_ipc.ipcc_result = GSPP_E_UNAVAILABLE;
    }
    return GMMP_OK;
}

static inline int gmmp_scm_exec(const struct gmmp_ops *ops, struct gmmp_state *st,
    uint32_t fn, uint32_t info, uint64_t a0, uint64_t a1, uint64_t a2,
    int require_x1_zero)
{
    if (st->scm.quarantined) {
        st->quarantined = 1u;
        return GMMP_E_QUARANTINED;
    }
    const struct ggs_ops sops = { ops->cookie, ops->smc_call, ops->delay_ms, NULL };
    const struct ggs_regs frame = { { (uint64_t)fn, (uint64_t)info, a0, a1, a2, 0ULL, 0ULL, 0ULL } };
    int rc = ggs_exchange_frame(&sops, &st->scm, &frame);
    st->last_smc_x0 = st->scm.last_output.x[0];
    st->last_smc_x1 = st->scm.last_output.x[1];
    if (st->scm.quarantined) {
        st->quarantined = 1u;
        return GMMP_E_QUARANTINED;
    }
    if (rc != GGS_OK) {
        return rc == GGS_SECURE_ERROR ? GMMP_E_SCM_SECURE : GMMP_E_SCM_TRANSPORT;
    }
    if (require_x1_zero && st->last_smc_x1 != 0ULL) {
        return GMMP_E_SCM_SECURE;
    }
    return GMMP_OK;
}

static inline int gmmp_pas_call(const struct gmmp_ops *ops, struct gmmp_state *st,
    uint32_t cmd, uint32_t pas_id, uint64_t a1, uint64_t a2)
{
    uint32_t info = 1u;
    if (pas_id != GMMP_PAS_DTB && pas_id != GMMP_PAS_MPSS) {
        return GMMP_E_ARG;
    }
    if (cmd == GMMP_PAS_CMD_INIT) {
        if (!a1 || (a1 & 4095ULL) != 0ULL || a1 >= GMMP_META_PA_LIMIT || a2 != 0ULL) {
            return GMMP_E_ARG;
        }
        info = 0x82u; /* QCOM_SCM_ARGS(2, VAL, RW) */
    } else if (cmd == GMMP_PAS_CMD_MEM_SETUP) {
        uint64_t base = (pas_id == GMMP_PAS_MPSS) ? GMMP_MPSS_PHYS : GMMP_DTB_PHYS;
        uint64_t cap  = (pas_id == GMMP_PAS_MPSS) ? (uint64_t)GMMP_MPSS_BYTES : (uint64_t)GMMP_DTB_BYTES;
        if (a1 != base || !a2 || (a2 & 4095ULL) != 0ULL || a2 > cap) {
            return GMMP_E_ARG;
        }
        info = 3u;
    } else if ((cmd != GMMP_PAS_CMD_AUTH && cmd != GMMP_PAS_CMD_SHUTDOWN) || a1 != 0ULL || a2 != 0ULL) {
        return GMMP_E_ARG;
    }
    st->last_pas_cmd = cmd;
    st->last_pas_id = pas_id;
    st->pas_calls++;
    return gmmp_scm_exec(ops, st, 0x42000200u | cmd, info, (uint64_t)pas_id, a1, a2, 1);
}

static inline int gmmp_mmio_write_checked(const struct gmmp_ops *ops, struct gmmp_state *st,
    uint64_t pa, uint32_t val)
{
    if (pa == GMMP_MUTEX_PHYS) {
        if (val != 0u && val != 1u) {
            return GMMP_E_ARG;
        }
    } else if (pa == GMMP_IPCC_SEND_PHYS) {
        if (val != GMMP_IPCC_MPSS_GLINK && val != GMMP_IPCC_MPSS_SMP2P) {
            return GMMP_E_ARG;
        }
    } else {
        return GMMP_E_ARG;
    }
    st->hw_writes++;
    return ops->mmio_write32(ops->cookie, pa, val) == 0 ? GMMP_OK : GMMP_E_SMEM;
}

static inline void gmmp_read_crash_reason(struct gmmp_state *st)
{
    if (!st || !st->smem_mapped || !st->smem_part.base) {
        return;
    }
    volatile uint8_t *ptr = NULL;
    uint32_t bytes = 0u;
    if (gmmp_smem_get_item(&st->smem_part, GMMP_SMEM_CRASH, &ptr, &bytes) != 1 || !ptr || !bytes) {
        return;
    }
    uint32_t lim = bytes < (GMMP_CRASH_MSG_BYTES - 1u) ? bytes : (GMMP_CRASH_MSG_BYTES - 1u);
    uint32_t out_n = 0u;
    for (uint32_t i = 0u; i < lim; i++) {
        uint8_t ch = ptr[i];
        if (ch == 0u) {
            break;
        }
        st->crash_msg[out_n++] = (ch >= 32u && ch <= 126u) ? (char)ch : '.';
    }
    st->crash_msg[out_n] = '\0';
    st->crash_msg_present = (out_n > 0u) ? 1u : 0u;
}

static inline void gmmp_release_meta(const struct gmmp_ops *ops, struct gmmp_state *st)
{
    for (unsigned i = GMMP_IMAGES; i > 0u; i--) {
        unsigned idx = i - 1u;
        if ((st->meta_mask & (1u << idx)) != 0u) {
            ops->meta_free(ops->cookie, idx);
            st->meta_mask &= ~(1u << idx);
            st->meta_pa[idx] = 0ULL;
        }
    }
}

static inline void gmmp_unmap_smem(const struct gmmp_ops *ops, struct gmmp_state *st)
{
    if (st->smem_mapped && st->smem_va) {
        ops->smem_unmap(ops->cookie, st->smem_va, GMMP_SMEM_BYTES);
    }
    st->smem_va = NULL;
    st->smem_mapped = 0u;
    st->smem_prepared = 0u;
}

static inline void gmmp_rollback_on_error(const struct gmmp_ops *ops,
    struct gmmp_state *st, int primary_err)
{
    st->last_error = primary_err;
    st->running = 0u;

    if (st->init_mask == 0u && st->auth_mask == 0u && !st->smem_prepared) {
        if (st->aop_voted_on && ops->aop_load_state) {
            (void)ops->aop_load_state(ops->cookie, 0u);
            st->aop_voted_on = 0u;
        }
        gmmp_release_meta(ops, st);
        gmmp_unmap_smem(ops, st);
        return;
    }

    int rb_ok = 1;
    int rb_rc = GMMP_OK;
    if (st->auth_mask != 0u || st->init_mask != 0u) {
        st->rollback_attempted = 1u;
        if (st->quarantined || st->scm.quarantined) {
            rb_ok = 0;
            rb_rc = GMMP_E_QUARANTINED;
        } else {
            /* Reverse order: PAS 4 (modem), then PAS 38 (modem_dtb). */
            for (unsigned i = GMMP_IMAGES; i > 0u; i--) {
                unsigned idx = i - 1u;
                uint32_t pas_id = (idx == 1u) ? GMMP_PAS_MPSS : GMMP_PAS_DTB;
                if ((st->auth_mask & (1u << idx)) != 0u) {
                    gmmp_checkpoint(ops, "rollback_shutdown", pas_id, (uint32_t)primary_err);
                    int s_rc = gmmp_pas_call(ops, st, GMMP_PAS_CMD_SHUTDOWN, pas_id, 0ULL, 0ULL);
                    if (s_rc != GMMP_OK) {
                        rb_ok = 0;
                        rb_rc = s_rc;
                        break;
                    }
                    st->auth_mask &= ~(1u << idx);
                    st->init_mask &= ~(1u << idx);
                    if (idx == 1u) {
                        st->pas4_auth = 0u;
                    } else {
                        st->pas38_auth = 0u;
                    }
                }
            }
            if (rb_ok && st->auth_mask == 0u) {
                st->init_mask = 0u;
            }
        }
    }

    if (st->aop_voted_on && ops->aop_load_state) {
        gmmp_checkpoint(ops, "rollback_aop_off", 0u, 0u);
        (void)ops->aop_load_state(ops->cookie, 0u);
        st->aop_voted_on = 0u;
    }

    st->rollback_rc = rb_rc;
    st->rollback_ok = (uint8_t)(rb_ok != 0);
    if (rb_ok && !st->quarantined && st->auth_mask == 0u) {
        gmmp_release_meta(ops, st);
        gmmp_unmap_smem(ops, st);
        st->stage = GMMP_STAGE_ROLLED_BACK;
    } else {
        st->quarantined = 1u;
        st->stage = GMMP_STAGE_QUARANTINED;
    }
}

static inline int gmmp_hwlock_acquire(const struct gmmp_ops *ops, struct gmmp_state *st)
{
    uint32_t owner = 0xffffffffu;
    if (ops->mmio_read32(ops->cookie, GMMP_MUTEX_PHYS, &owner) != 0 || owner == 1u) {
        return GMMP_E_HWLOCK;
    }
    for (unsigned elapsed = 0u; elapsed < GMMP_HWLOCK_TIMEOUT_US; elapsed += 100u) {
        if (gmmp_mmio_write_checked(ops, st, GMMP_MUTEX_PHYS, 1u) != GMMP_OK) {
            return GMMP_E_HWLOCK;
        }
        if (ops->mmio_read32(ops->cookie, GMMP_MUTEX_PHYS, &owner) != 0) {
            return GMMP_E_HWLOCK;
        }
        if (owner == 1u) {
            ops->barrier(ops->cookie);
            return GMMP_OK;
        }
        if (ops->delay_us(ops->cookie, 100u) != 0) {
            return GMMP_E_HWLOCK;
        }
    }
    return GMMP_E_HWLOCK;
}

static inline int gmmp_hwlock_release(const struct gmmp_ops *ops, struct gmmp_state *st)
{
    uint32_t owner = 0xffffffffu;
    ops->barrier(ops->cookie);
    if (ops->mmio_read32(ops->cookie, GMMP_MUTEX_PHYS, &owner) != 0 || owner != 1u) {
        return GMMP_E_HWLOCK;
    }
    if (gmmp_mmio_write_checked(ops, st, GMMP_MUTEX_PHYS, 0u) != GMMP_OK) {
        return GMMP_E_HWLOCK;
    }
    ops->barrier(ops->cookie);
    return GMMP_OK;
}

static inline int gmmp_ops_valid(const struct gmmp_ops *o)
{
    return o && o->verify_pack && o->smc_call && o->delay_ms && o->delay_us &&
           o->meta_alloc && o->meta_free && o->carveout_write &&
           o->smem_map && o->smem_unmap && o->mmio_read32 && o->mmio_write32 &&
           o->barrier;
}

/* Execute double-gated opt-in SM8650 MPSS PAS 38+4 cold-boot sequence.
 * Optional lun5_store (if non-NULL) is audited to assert physical_lun5_writes == 0.
 */
static inline int gmmp_start(const struct gmmp_ops *ops,
    const struct gmmp_config *cfg, const struct gmmp_memmap *mm,
    const struct gml5_store *lun5_store_opt,
    const void *pack, size_t pack_bytes, struct gmmp_state *st)
{
    if (!st) {
        return GMMP_E_ARG;
    }
    if (st->quarantined) {
        return GMMP_E_QUARANTINED;
    }
    if (st->running) {
        return GMMP_E_ALREADY_RUNNING;
    }
    if (!gmmp_ops_valid(ops) || !cfg || !mm) {
        st->last_error = GMMP_E_ARG;
        return GMMP_E_ARG;
    }
    /* Double opt-in gate: ZERO hardware access unless BOTH bootargs are set. */
    if (cfg->debug_enabled != 1u || cfg->mpss_opt_in != 1u) {
        st->last_error = GMMP_E_GATE;
        return GMMP_E_GATE;
    }
    /* HARD HARDWARE REDLINE: LUN 5 must be permanently read-only (0 writes ever). */
    if (cfg->lun5_ro_confirmed != 1u ||
        (lun5_store_opt != NULL &&
         (lun5_store_opt->physical_lun5_writes != 0ULL || !lun5_store_opt->guard.hard_ro_enforced))) {
        st->last_error = GMMP_E_LUN5_VIOLATION;
        return GMMP_E_LUN5_VIOLATION;
    }

    gmmp_zero(st, sizeof(*st));
    gml5_guard_init(&st->lun5_guard);
    st->physical_lun5_writes = 0ULL;

    /* Step 1: Validate GMFWPK1 container + ELF32 program headers + SHA-256 pin. */
    st->stage = GMMP_STAGE_VALIDATE_PACK;
    gmmp_checkpoint(ops, "validate_pack", (uint32_t)(pack_bytes <= (size_t)UINT32_MAX ? pack_bytes : 0u), 0u);
    if (!pack || gmmp_validate_pack(pack, pack_bytes, &st->plan) != GMMP_OK) {
        st->last_error = GMMP_E_PACK;
        return GMMP_E_PACK;
    }
    if (ops->verify_pack(ops->cookie, pack, pack_bytes) != 1) {
        st->last_error = GMMP_E_PIN;
        return GMMP_E_PIN;
    }

    /* Step 2: Verify carveout [0x8bc00000..0x9b080000) & SMEM disjointness. */
    st->stage = GMMP_STAGE_CHECK_MAP;
    uint32_t cmask = 0u;
    if (gmmp_validate_carveout_disjoint(mm, &cmask) != GMMP_OK) {
        st->conflict_mask = cmask;
        st->last_error = GMMP_E_CARVEOUT_OVERLAP;
        gmmp_checkpoint(ops, "carveout_conflict", cmask, 0u);
        return GMMP_E_CARVEOUT_OVERLAP;
    }
    gmmp_checkpoint(ops, "carveout_ok", st->plan.images[0].load_bytes, st->plan.images[1].load_bytes);

    /* Step 3: Read-only SMC64 convention, PIL availability, and PAS 38/4 support. */
    st->stage = GMMP_STAGE_SCM_PROBE;
    gmmp_checkpoint(ops, "scm_probe", GMMP_PAS_DTB, GMMP_PAS_MPSS);
    int rc = gmmp_scm_exec(ops, st, GSPP_SMC_INFO_AVAIL_FAST, 1u, GSPP_SIP_INFO_AVAIL, 0ULL, 0ULL, 0);
    if (rc != GMMP_OK) {
        st->last_error = rc;
        return rc;
    }
    if (st->last_smc_x1 != 1ULL) {
        st->last_error = GMMP_E_SCM_CONVENTION;
        return GMMP_E_SCM_CONVENTION;
    }
    static const uint32_t req_pil[5] = {
        GSPP_SIP_PIL_INIT, GSPP_SIP_PIL_MEM_SETUP, GSPP_SIP_PIL_AUTH_RESET,
        GSPP_SIP_PIL_SHUTDOWN, GSPP_SIP_PIL_IS_SUPPORTED
    };
    for (unsigned i = 0u; i < 5u; i++) {
        rc = gmmp_scm_exec(ops, st, GSPP_SMC_INFO_AVAIL_STD, 1u, req_pil[i], 0ULL, 0ULL, 0);
        if (rc != GMMP_OK) {
            st->last_error = rc;
            return rc;
        }
        if (st->last_smc_x1 == 0ULL) {
            st->last_error = GMMP_E_SCM_UNAVAILABLE;
            return GMMP_E_SCM_UNAVAILABLE;
        }
        st->pil_avail_mask |= (1u << i);
    }
    static const uint32_t pas_ids[2] = { GMMP_PAS_DTB, GMMP_PAS_MPSS };
    for (unsigned i = 0u; i < 2u; i++) {
        rc = gmmp_scm_exec(ops, st, GMMP_SMC_PAS_SUPPORTED, 1u, pas_ids[i], 0ULL, 0ULL, 0);
        if (rc != GMMP_OK) {
            st->last_error = rc;
            return rc;
        }
        if (st->last_smc_x1 == 0ULL) {
            st->last_error = GMMP_E_SCM_UNAVAILABLE;
            return GMMP_E_SCM_UNAVAILABLE;
        }
    }

    /* Step 4: Read-only SMEM host-1 MPSS partition preflight (still writes=0). */
    st->stage = GMMP_STAGE_SMEM_PREFLIGHT;
    gmmp_checkpoint(ops, "smem_preflight", (uint32_t)GMMP_SMEM_PHYS, GMMP_SMEM_BYTES);
    st->smem_va = ops->smem_map(ops->cookie, GMMP_SMEM_PHYS, GMMP_SMEM_BYTES);
    if (!st->smem_va) {
        st->last_error = GMMP_E_SMEM;
        return GMMP_E_SMEM;
    }
    st->smem_mapped = 1u;
    ops->barrier(ops->cookie);
    if (gmmp_smem_resolve_mpss(st->smem_va, GMMP_SMEM_BYTES, &st->smem_part) != GMMP_OK) {
        gmmp_unmap_smem(ops, st);
        st->last_error = GMMP_E_SMEM;
        return GMMP_E_SMEM;
    }
    {
        volatile uint8_t *in_ptr = NULL;
        uint32_t in_bytes = 0u;
        int gr = gmmp_smem_get_item(&st->smem_part, GMMP_SMEM_SMP2P_IN, &in_ptr, &in_bytes);
        if (gr < 0) {
            gmmp_unmap_smem(ops, st);
            st->last_error = GMMP_E_SMEM;
            return GMMP_E_SMEM;
        }
        if (gr == 1) {
            uint32_t s_val = 0u, s_fl = 0u;
            int sr = gmmp_smp2p_read_entry(in_ptr, in_bytes, "slave-kernel", &s_val, &s_fl);
            if (sr < 0) {
                gmmp_unmap_smem(ops, st);
                st->last_error = GMMP_E_SMEM;
                return GMMP_E_SMEM;
            }
            if (sr == 1) {
                st->smp2p_state = s_val;
                st->smp2p_flags = s_fl;
                if ((s_val & GSPP_SMP2P_BIT_FATAL) != 0u) {
                    gmmp_read_crash_reason(st);
                    gmmp_unmap_smem(ops, st);
                    st->smp2p_fatal = 1u;
                    st->last_error = GMMP_E_MPSS_FATAL;
                    return GMMP_E_MPSS_FATAL;
                }
                if ((s_val & GSPP_SMP2P_BIT_READY) != 0u) {
                    gmmp_unmap_smem(ops, st);
                    st->last_error = GMMP_E_ALREADY_RUNNING;
                    return GMMP_E_ALREADY_RUNNING;
                }
            }
        }
    }

    /* Step 5: Allocate & cache-clean page-aligned <36-bit metadata buffers. */
    st->stage = GMMP_STAGE_ALLOC_META;
    for (unsigned i = 0u; i < GMMP_IMAGES; i++) {
        const struct gmmp_image *im = &st->plan.images[i];
        uint64_t pa = 0ULL;
        uint64_t aligned = gmmp_align_page((uint64_t)im->metadata_bytes);
        rc = ops->meta_alloc(ops->cookie, i, st->plan.pack + im->metadata_offset,
                             im->metadata_bytes, &pa);
        if (rc != 0) {
            gmmp_rollback_on_error(ops, st, GMMP_E_META_ALLOC);
            return GMMP_E_META_ALLOC;
        }
        st->meta_mask |= (1u << i);
        st->meta_pa[i] = pa;
        if (pa < UINT64_C(0x100000000)) {
            st->meta_below_4g_mask |= (uint8_t)(1u << i);
        }
        if (!pa || (pa & 4095ULL) != 0ULL || pa >= GMMP_META_PA_LIMIT ||
            aligned > GMMP_META_PA_LIMIT - pa ||
            gmmp_span_hits_mpss_or_smem(pa, aligned) ||
            (i != 0u && gmmp_span_overlap(pa, aligned, st->meta_pa[0],
                                          gmmp_align_page((uint64_t)st->plan.images[0].metadata_bytes)))) {
            gmmp_rollback_on_error(ops, st, GMMP_E_META_ALLOC);
            return GMMP_E_META_ALLOC;
        }
    }
    gmmp_checkpoint(ops, "meta_ready", (uint32_t)(st->meta_pa[0] & 0xffffffffULL),
                    (uint32_t)(st->meta_pa[1] & 0xffffffffULL));

    /* Step 6: Optional AOP QMP load_state=on vote for "modem". */
    st->stage = GMMP_STAGE_AOP_QMP;
    if (cfg->enable_aop_qmp && ops->aop_load_state) {
        int qrc = ops->aop_load_state(ops->cookie, 1u);
        st->aop_qmp_rc = (int32_t)qrc;
        if (qrc == 0) {
            st->aop_voted_on = 1u;
        }
        gmmp_checkpoint(ops, "aop_qmp_on", (uint32_t)st->aop_voted_on, (uint32_t)qrc);
    }

    /* Step 7: Prepare AP-owned host-1 SMEM items (478/479/428) under TCSR HWLock #3. */
    st->stage = GMMP_STAGE_SMEM_PREPARE;
    gmmp_checkpoint(ops, "smem_prepare", GMMP_HOST_MPSS, 0u);
    rc = gmmp_hwlock_acquire(ops, st);
    if (rc != GMMP_OK) {
        gmmp_rollback_on_error(ops, st, rc);
        return rc;
    }
    {
        static const uint16_t ids[3] = { GMMP_SMEM_GLINK_DESC, GMMP_SMEM_GLINK_TX, GMMP_SMEM_SMP2P_OUT };
        static const uint32_t sizes[3] = { 32u, GMMP_SMEM_GLINK_TX_BYTES, GSPP_SMP2P_BYTES };
        volatile uint8_t *items[3] = { NULL, NULL, NULL };
        int prep_err = GMMP_OK;
        for (unsigned i = 0u; i < 3u; i++) {
            uint32_t got_bytes = 0u;
            if (gmmp_smem_alloc_locked(&st->smem_part, ids[i], sizes[i],
                                       ops->barrier, ops->cookie) != GMMP_OK ||
                gmmp_smem_get_item(&st->smem_part, ids[i], &items[i], &got_bytes) != 1 ||
                got_bytes != sizes[i]) {
                prep_err = GMMP_E_SMEM;
                break;
            }
        }
        if (prep_err == GMMP_OK) {
            /* Reset AP-owned GLINK indices (tx_head=+4, rx_tail=+8); never touch MPSS indices. */
            gmmp_vput32(items[0] + 4u, 0u);
            gmmp_vput32(items[0] + 8u, 0u);
            ops->barrier(ops->cookie);
            if (gmmp_smp2p_init_outbound(items[2], GSPP_SMP2P_BYTES,
                                         ops->barrier, ops->cookie) != GMMP_OK) {
                prep_err = GMMP_E_SMEM;
            } else {
                st->smp2p_saw_low = 1u; /* Preflight already verified inbound READY==0 */
            }
        }
        int unlock_rc = gmmp_hwlock_release(ops, st);
        if (unlock_rc != GMMP_OK) {
            st->quarantined = 1u;
            gmmp_rollback_on_error(ops, st, unlock_rc);
            return unlock_rc;
        }
        if (prep_err != GMMP_OK) {
            gmmp_rollback_on_error(ops, st, prep_err);
            return prep_err;
        }
        st->smem_prepared = 1u;
        ops->barrier(ops->cookie);
        rc = gmmp_mmio_write_checked(ops, st, GMMP_IPCC_SEND_PHYS, GMMP_IPCC_MPSS_SMP2P);
        if (rc != GMMP_OK) {
            gmmp_rollback_on_error(ops, st, rc);
            return rc;
        }
        ops->barrier(ops->cookie);
    }

    /* Step 8: Authenticate & boot PAS 38 (modem_dtb), then PAS 4 (modem). */
    for (unsigned img = 0u; img < GMMP_IMAGES; img++) {
        const struct gmmp_image *im = &st->plan.images[img];
        st->stage = (img == 0u) ? GMMP_STAGE_PAS38_DTB : GMMP_STAGE_PAS4_MPSS;

        gmmp_checkpoint(ops, img == 0u ? "pas38_init" : "pas4_init",
                        im->pas_id, (uint32_t)(st->meta_pa[img] & 0xffffffffULL));
        st->init_mask |= (1u << img);
        rc = gmmp_pas_call(ops, st, GMMP_PAS_CMD_INIT, im->pas_id, st->meta_pa[img], 0ULL);
        if (rc != GMMP_OK) {
            gmmp_rollback_on_error(ops, st, rc);
            return rc;
        }

        gmmp_checkpoint(ops, img == 0u ? "pas38_mem" : "pas4_mem", im->base, im->load_bytes);
        rc = gmmp_pas_call(ops, st, GMMP_PAS_CMD_MEM_SETUP, im->pas_id,
                           (uint64_t)im->base, (uint64_t)im->load_bytes);
        if (rc != GMMP_OK) {
            gmmp_rollback_on_error(ops, st, rc);
            return rc;
        }

        gmmp_checkpoint(ops, img == 0u ? "pas38_copy" : "pas4_copy",
                        im->segment_count, im->load_bytes);
        for (uint32_t s = im->first_segment; s < im->first_segment + im->segment_count; s++) {
            const struct gmmp_segment *seg = &st->plan.segments[s];
            uint64_t dst_pa = (uint64_t)im->base + (uint64_t)seg->offset;
            if (seg->file_bytes != 0u) {
                size_t done = 0u;
                while (done < (size_t)seg->file_bytes) {
                    size_t chunk = (size_t)seg->file_bytes - done;
                    if (chunk > (size_t)GMMP_CARVEOUT_CHUNK_BYTES) {
                        chunk = (size_t)GMMP_CARVEOUT_CHUNK_BYTES;
                    }
                    st->hw_writes++;
                    if (ops->carveout_write(ops->cookie, dst_pa + (uint64_t)done,
                                            st->plan.pack + seg->data_offset + done,
                                            chunk) != 0) {
                        gmmp_rollback_on_error(ops, st, GMMP_E_CARVEOUT_COPY);
                        return GMMP_E_CARVEOUT_COPY;
                    }
                    done += chunk;
                }
                st->copied_bytes += (uint64_t)seg->file_bytes;
            }
            if (seg->bytes > seg->file_bytes) {
                size_t bss_total = (size_t)(seg->bytes - seg->file_bytes);
                size_t done = 0u;
                while (done < bss_total) {
                    size_t chunk = bss_total - done;
                    if (chunk > (size_t)GMMP_CARVEOUT_CHUNK_BYTES) {
                        chunk = (size_t)GMMP_CARVEOUT_CHUNK_BYTES;
                    }
                    st->hw_writes++;
                    if (ops->carveout_write(ops->cookie,
                                            dst_pa + (uint64_t)seg->file_bytes + (uint64_t)done,
                                            NULL, chunk) != 0) {
                        gmmp_rollback_on_error(ops, st, GMMP_E_CARVEOUT_COPY);
                        return GMMP_E_CARVEOUT_COPY;
                    }
                    done += chunk;
                }
                st->zeroed_bytes += (uint64_t)bss_total;
            }
        }
        ops->barrier(ops->cookie);

        gmmp_checkpoint(ops, img == 0u ? "pas38_auth" : "pas4_auth", im->pas_id, im->load_bytes);
        rc = gmmp_pas_call(ops, st, GMMP_PAS_CMD_AUTH, im->pas_id, 0ULL, 0ULL);
        if (rc != GMMP_OK) {
            gmmp_rollback_on_error(ops, st, rc);
            return rc;
        }
        st->auth_mask |= (1u << img);
        if (img == 0u) {
            st->pas38_auth = 1u;
        } else {
            st->pas4_auth = 1u;
        }
    }

    /* Step 9: Bounded poll for fresh MPSS SMP2P READY on item 435 (FATAL prioritized). */
    st->stage = GMMP_STAGE_WAIT_SMP2P;
    uint32_t ready_ms = cfg->ready_timeout_ms ? cfg->ready_timeout_ms : GMMP_DEFAULT_READY_MS;
    if (ready_ms > GMMP_DEFAULT_READY_MS) {
        ready_ms = GMMP_DEFAULT_READY_MS;
    }
    gmmp_checkpoint(ops, "wait_smp2p", ready_ms, 0u);
    for (uint32_t ms = 0u; ; ms++) {
        volatile uint8_t *in_ptr = NULL;
        uint32_t in_bytes = 0u;
        uint32_t s_val = 0u, s_fl = 0u;
        ops->barrier(ops->cookie);
        int gr = gmmp_smem_get_item(&st->smem_part, GMMP_SMEM_SMP2P_IN, &in_ptr, &in_bytes);
        if (gr < 0) {
            gmmp_rollback_on_error(ops, st, GMMP_E_SMEM);
            return GMMP_E_SMEM;
        }
        if (gr == 1) {
            int sr = gmmp_smp2p_read_entry(in_ptr, in_bytes, "slave-kernel", &s_val, &s_fl);
            if (sr < 0) {
                gmmp_rollback_on_error(ops, st, GMMP_E_SMEM);
                return GMMP_E_SMEM;
            }
            if (sr == 1) {
                st->smp2p_state = s_val;
                st->smp2p_flags = s_fl;
                if ((s_val & GSPP_SMP2P_BIT_FATAL) != 0u) {
                    st->smp2p_fatal = 1u;
                    gmmp_read_crash_reason(st);
                    gmmp_checkpoint(ops, "smp2p_fatal", s_val, ms);
                    gmmp_rollback_on_error(ops, st, GMMP_E_MPSS_FATAL);
                    return GMMP_E_MPSS_FATAL;
                }
                if ((s_val & GSPP_SMP2P_BIT_READY) == 0u) {
                    st->smp2p_saw_low = 1u;
                } else if (st->smp2p_saw_low) {
                    st->smp2p_ready = 1u;
                    st->smp2p_handover = (uint8_t)((s_val & GSPP_SMP2P_BIT_HANDOVER) != 0u);
                    uint32_t ipa_val = 0u, ipa_fl = 0u;
                    if (gmmp_smp2p_read_entry(in_ptr, in_bytes, "ipa", &ipa_val, &ipa_fl) == 1) {
                        st->smp2p_ipa_state = ipa_val;
                    }
                    volatile uint8_t *rx_ptr = NULL;
                    uint32_t rx_bytes = 0u;
                    if (gmmp_smem_get_item(&st->smem_part, GMMP_SMEM_GLINK_RX, &rx_ptr, &rx_bytes) == 1) {
                        st->glink_rx_present = 1u;
                        st->glink_rx_bytes = rx_bytes;
                    }
                    gmmp_checkpoint(ops, "smp2p_ready", s_val, ms);
                    break;
                }
            }
        }
        if (ms >= ready_ms) {
            gmmp_read_crash_reason(st);
            gmmp_checkpoint(ops, "smp2p_timeout", s_val, ms);
            gmmp_rollback_on_error(ops, st, GMMP_E_SMP2P_TIMEOUT);
            return GMMP_E_SMP2P_TIMEOUT;
        }
        if (ops->delay_ms(ops->cookie, 1u) != 0) {
            gmmp_rollback_on_error(ops, st, GMMP_E_SMP2P_TIMEOUT);
            return GMMP_E_SMP2P_TIMEOUT;
        }
    }

    st->running = 1u;
    st->stage = GMMP_STAGE_RUNNING;
    st->last_error = GMMP_OK;
    gmmp_checkpoint(ops, "running", (uint32_t)st->smp2p_ready, (uint32_t)st->glink_rx_present);
    return GMMP_OK;
}

/* Cleanly stop running MPSS: SMP2P stop request -> bounded stop-ack wait ->
 * reverse-order PAS_SHUTDOWN(4) then PAS_SHUTDOWN(38) -> AOP off -> release. */
static inline int gmmp_stop(const struct gmmp_ops *ops, const struct gmmp_config *cfg,
    struct gmmp_state *st)
{
    if (!st || !gmmp_ops_valid(ops)) {
        return GMMP_E_ARG;
    }
    if (st->quarantined) {
        return GMMP_E_QUARANTINED;
    }
    if (!st->running && st->auth_mask == 0u) {
        return GMMP_E_STATE;
    }
    st->stage = GMMP_STAGE_STOPPING;

    /* Request graceful stop via outbound SMP2P master-kernel bit 0 + IPCC (2,2). */
    if (st->smem_mapped && st->smem_part.base) {
        volatile uint8_t *out_ptr = NULL;
        uint32_t out_bytes = 0u;
        if (gmmp_smem_get_item(&st->smem_part, GMMP_SMEM_SMP2P_OUT, &out_ptr, &out_bytes) == 1 &&
            out_bytes == GSPP_SMP2P_BYTES && out_ptr[4] == 1u) {
            gmmp_vput32(out_ptr + 36u, GMMP_SMP2P_STOP_REQ);
            ops->barrier(ops->cookie);
            (void)gmmp_mmio_write_checked(ops, st, GMMP_IPCC_SEND_PHYS, GMMP_IPCC_MPSS_SMP2P);
            ops->barrier(ops->cookie);
            uint32_t ack_ms = (cfg && cfg->stop_ack_timeout_ms)
                ? cfg->stop_ack_timeout_ms : GMMP_DEFAULT_STOP_ACK_MS;
            if (ack_ms > 2000u) {
                ack_ms = 2000u;
            }
            for (uint32_t ms = 0u; ms < ack_ms; ms++) {
                volatile uint8_t *in_ptr = NULL;
                uint32_t in_bytes = 0u, s_val = 0u, s_fl = 0u;
                ops->barrier(ops->cookie);
                if (gmmp_smem_get_item(&st->smem_part, GMMP_SMEM_SMP2P_IN, &in_ptr, &in_bytes) == 1 &&
                    gmmp_smp2p_read_entry(in_ptr, in_bytes, "slave-kernel", &s_val, &s_fl) == 1 &&
                    (s_val & GSPP_SMP2P_BIT_STOP_ACK) != 0u) {
                    st->smp2p_stop_ack = 1u;
                    break;
                }
                if (ops->delay_ms(ops->cookie, 1u) != 0) {
                    break;
                }
            }
        }
    }

    for (unsigned i = GMMP_IMAGES; i > 0u; i--) {
        unsigned idx = i - 1u;
        uint32_t pas_id = (idx == 1u) ? GMMP_PAS_MPSS : GMMP_PAS_DTB;
        if ((st->auth_mask & (1u << idx)) != 0u) {
            gmmp_checkpoint(ops, idx == 1u ? "pas4_shutdown" : "pas38_shutdown", pas_id, 0u);
            int rc = gmmp_pas_call(ops, st, GMMP_PAS_CMD_SHUTDOWN, pas_id, 0ULL, 0ULL);
            if (rc != GMMP_OK) {
                st->running = 0u;
                st->quarantined = 1u;
                st->last_error = rc;
                st->stage = GMMP_STAGE_QUARANTINED;
                return rc;
            }
            st->auth_mask &= ~(1u << idx);
            st->init_mask &= ~(1u << idx);
            if (idx == 1u) {
                st->pas4_auth = 0u;
            } else {
                st->pas38_auth = 0u;
            }
        }
    }
    if (st->aop_voted_on && ops->aop_load_state) {
        (void)ops->aop_load_state(ops->cookie, 0u);
        st->aop_voted_on = 0u;
    }
    st->running = 0u;
    st->smp2p_ready = 0u;
    st->glink_rx_present = 0u;
    gmmp_release_meta(ops, st);
    gmmp_unmap_smem(ops, st);
    st->stage = GMMP_STAGE_IDLE;
    st->last_error = GMMP_OK;
    return GMMP_OK;
}

/* ---- Freestanding status formatters (zero <stdio.h>, zero FP, zero heap) ---- */
static inline const char *gmmp_stage_name(uint32_t stage)
{
    switch (stage) {
    case GMMP_STAGE_IDLE:           return "idle";
    case GMMP_STAGE_VALIDATE_PACK:  return "validate-pack";
    case GMMP_STAGE_CHECK_MAP:      return "check-map";
    case GMMP_STAGE_SCM_PROBE:      return "scm-probe";
    case GMMP_STAGE_SMEM_PREFLIGHT: return "smem-preflight";
    case GMMP_STAGE_ALLOC_META:     return "alloc-meta";
    case GMMP_STAGE_AOP_QMP:        return "aop-qmp";
    case GMMP_STAGE_SMEM_PREPARE:   return "smem-prepare";
    case GMMP_STAGE_PAS38_DTB:      return "pas38-dtb";
    case GMMP_STAGE_PAS4_MPSS:      return "pas4-mpss";
    case GMMP_STAGE_WAIT_SMP2P:     return "wait-smp2p";
    case GMMP_STAGE_RUNNING:        return "running";
    case GMMP_STAGE_STOPPING:       return "stopping";
    case GMMP_STAGE_ROLLED_BACK:    return "rolled-back";
    case GMMP_STAGE_QUARANTINED:    return "quarantined";
    default:                        return "unknown";
    }
}

static inline size_t giulia_modem_mpss_format_status(
    const struct gmmp_state *st, const struct gmmp_ro_snapshot *ro,
    char *buf, size_t cap)
{
    struct gspp_fmt f = { buf, cap, 0u };
    if (!buf || cap == 0u) {
        return 0u;
    }
    gspp_fmt_puts(&f, "GIULIA MODEM MPSS: stage=");
    gspp_fmt_puts(&f, st ? gmmp_stage_name(st->stage) : "idle");
    gspp_fmt_puts(&f, " rc=");
    gspp_fmt_i32(&f, st ? st->last_error : 0);
    gspp_fmt_puts(&f, " opt_in=");
    gspp_fmt_u64(&f, ro ? ro->mpss_opt_in : 0u);
    gspp_fmt_puts(&f, " debug=");
    gspp_fmt_u64(&f, ro ? ro->debug_enabled : 0u);
    gspp_fmt_puts(&f, " fw_ok=");
    gspp_fmt_u64(&f, ro ? ro->pack_verified : 0u);
    gspp_fmt_puts(&f, " disjoint=");
    gspp_fmt_u64(&f, ro ? ro->carveout_disjoint : 0u);
    gspp_fmt_puts(&f, " smem_p=");
    gspp_fmt_u64(&f, ro ? ro->smem_ipc.mpss.part_found : 0u);
    gspp_fmt_puts(&f, " pas38=");
    gspp_fmt_u64(&f, st ? st->pas38_auth : 0u);
    gspp_fmt_puts(&f, " pas4=");
    gspp_fmt_u64(&f, st ? st->pas4_auth : 0u);
    gspp_fmt_puts(&f, " smp2p=");
    gspp_fmt_u64(&f, st ? st->smp2p_ready : 0u);
    gspp_fmt_puts(&f, " rx=");
    gspp_fmt_u64(&f, st ? st->glink_rx_present : (ro ? ro->smem_ipc.mpss.glink_rx_present : 0u));
    gspp_fmt_puts(&f, " rb=");
    gspp_fmt_u64(&f, st ? st->rollback_ok : 0u);
    gspp_fmt_puts(&f, " quar=");
    gspp_fmt_u64(&f, st ? st->quarantined : 0u);
    gspp_fmt_puts(&f, " lun5_ro=1 phys_lun5_writes=");
    gspp_fmt_u64(&f, st ? st->physical_lun5_writes : 0ULL);
    gspp_fmt_puts(&f, " writes=");
    gspp_fmt_u64(&f, st ? st->hw_writes : 0ULL);
    return gspp_fmt_finish(&f);
}

static inline size_t giulia_modem_mpss_format_detail(
    const struct gmmp_state *st, const struct gmmp_ro_snapshot *ro,
    char *buf, size_t cap)
{
    struct gspp_fmt f = { buf, cap, 0u };
    if (!buf || cap == 0u) {
        return 0u;
    }
    gspp_fmt_puts(&f, "GIULIA MODEM MPSS DETAIL: pack=");
    gspp_fmt_u64(&f, ro ? ro->pack_bytes : 0u);
    gspp_fmt_puts(&f, " segs=");
    gspp_fmt_u64(&f, ro ? ro->segment_count : 0u);
    gspp_fmt_puts(&f, " dtb=");
    gspp_fmt_hex64(&f, ro ? ro->dtb_load_bytes : 0u);
    gspp_fmt_puts(&f, " mpss=");
    gspp_fmt_hex64(&f, ro ? ro->mpss_load_bytes : 0u);
    gspp_fmt_puts(&f, " conflict=");
    gspp_fmt_hex64(&f, ro ? ro->conflict_mask : (st ? st->conflict_mask : 0u));
    gspp_fmt_puts(&f, " smc=");
    gspp_fmt_u64(&f, st ? st->scm.calls : 0u);
    gspp_fmt_puts(&f, " x0=");
    gspp_fmt_hex64(&f, st ? st->last_smc_x0 : 0ULL);
    gspp_fmt_puts(&f, " x1=");
    gspp_fmt_hex64(&f, st ? st->last_smc_x1 : 0ULL);
    gspp_fmt_puts(&f, " aop=");
    gspp_fmt_i32(&f, st ? st->aop_qmp_rc : 0);
    gspp_fmt_puts(&f, " meta4g=");
    gspp_fmt_hex64(&f, st ? st->meta_below_4g_mask : 0u);
    gspp_fmt_puts(&f, " smp2p_raw=");
    gspp_fmt_hex64(&f, st ? st->smp2p_state : (ro ? ro->smem_ipc.mpss.smp2p_in_state : 0u));
    gspp_fmt_puts(&f, " ipa_raw=");
    gspp_fmt_hex64(&f, st ? st->smp2p_ipa_state : (ro ? ro->smem_ipc.mpss.smp2p_ipa_in_state : 0u));
    if (st && st->crash_msg_present) {
        gspp_fmt_puts(&f, " crash=");
        gspp_fmt_puts(&f, st->crash_msg);
    }
    return gspp_fmt_finish(&f);
}

#endif /* GIULIA_MODEM_MPSS_PAS_H */
