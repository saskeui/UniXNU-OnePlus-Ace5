/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SM8650 (giulia / OnePlus Ace 5) native opt-in ADSP PAS 36+1 bring-up engine.
 *
 * Implements the verified Qualcomm SM8650 ADSP boot sequence:
 *   1. Double opt-in gate (giulia_debug=1 AND giulia_audio_adsp=1) + verified
 *      GAFWPK1 firmware pack mapped read-only (SHA-256 pin + ELF32 gab_validate).
 *   2. Strict carveout disjointness check: [0x9de80000..0xa3180000) and SMEM
 *      [0x81d00000..0x81f00000) must be disjoint from XNU RAM (gPhysBase/Size),
 *      Gunyah hypervisor [0x80000000..0x80e00000), CPUSYS VM, framebuffer,
 *      GPU ZAP/HW-fence, MPSS/IPA, Camera/Video/CDSP, TZApps, and caller spans.
 *   3. Read-only SMC64 convention + PIL availability + PAS_IS_SUPPORTED(36, 1).
 *   4. Read-only SMEM (0x81d00000) host-2 ADSP partition preflight (rejects
 *      prior-running READY=1 or FATAL=1 with zero writes).
 *   5. Contiguous page-aligned <36-bit metadata allocation + cache clean.
 *   6. Optional AOP QMP load_state vote ("{class: image, res: load_state,
 *      name: adsp, val: on}") via shared GPR_QMP broker.
 *   7. SMEM AP-owned items (478/479/429) prepared under TCSR HWLock #3
 *      (0x01f43000), inbound SMP2P (443) baseline captured, IPCC (3,2) rung.
 *   8. PAS 36 (adsp_dtb @ 0x9de80000) then PAS 1 (adsp @ 0x9df00000):
 *      PAS_INIT_IMAGE (0x42000201) -> PAS_MEM_SETUP (0x42000202) ->
 *      segment copy + BSS zero + cache clean -> PAS_AUTH_AND_RESET (0x42000205),
 *      with flushed step checkpoints and clean PAS_SHUTDOWN rollback on failure.
 *   9. Bounded fresh SMP2P READY poll (item 443; reads crash item 423 on FATAL)
 *      followed by bounded GLINK (adsp_apps) + GPR SPF readiness probe.
 *
 * Redlines:
 *   - ZERO hardware access on default boot (audio.adsp.status is writes=0).
 *   - ZERO UFS / LUN 5 access. ZERO TLMM / TZ-reserved GPIO {36,37,38,39,74}.
 *   - Pure freestanding C11/C++14, zero FP (-mgeneral-regs-only), zero heap,
 *     zero <stdio.h>, Gunyah EL2 ESR.ISV=1 non-writeback ldr/str MMIO.
 */
#ifndef GIULIA_AUDIO_ADSP_PAS_H
#define GIULIA_AUDIO_ADSP_PAS_H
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

#include "giulia_audio_boot.h"
#include "giulia_audio_transport.h"
#include "../platform/giulia_scm.h"
#include "../platform/giulia_scm_pas_probe.h"
#include "../platform/giulia_platform_qmp.h"

/* Verified SM8650 (giulia) ADSP carveout and fixed protected spans. */
#define GAAP_DTB_PHYS               UINT64_C(0x9de80000)
#define GAAP_DTB_BYTES              0x00080000u /* 512 KiB */
#define GAAP_ADSP_PHYS              UINT64_C(0x9df00000)
#define GAAP_ADSP_BYTES             0x05280000u /* 82.5 MiB */
#define GAAP_CARVEOUT_PHYS          UINT64_C(0x9de80000)
#define GAAP_CARVEOUT_BYTES         0x05300000u /* 83 MiB [0x9de80000..0xa3180000) */
#define GAAP_SMEM_PHYS              GSPP_SMEM_PHYS
#define GAAP_SMEM_BYTES             GSPP_SMEM_BYTES
#define GAAP_IPCC_MPROC_PHYS        GSPP_IPCC_MPROC_PHYS
#define GAAP_IPCC_SEND_PHYS         UINT64_C(0x0040600c)
#define GAAP_MUTEX_PHYS             GSPP_TCSR_SMEM_HWLOCK_PHYS
#define GAAP_CARVEOUT_CHUNK_BYTES   0x00200000u /* 2 MiB max mapping window */
#define GAAP_META_PA_LIMIT          (UINT64_C(1) << 36)

#define GAAP_CPUSYS_VM_PHYS         UINT64_C(0x80e00000)
#define GAAP_CPUSYS_VM_BYTES        0x00400000u
#define GAAP_MPSS_PIL_PHYS          UINT64_C(0x8bc00000)
#define GAAP_MPSS_PIL_BYTES         0x0f49a000u /* MPSS + DTB + IPA FW/GSI */
#define GAAP_GPU_ZAP_PHYS           UINT64_C(0x9b09a000)
#define GAAP_GPU_ZAP_BYTES          0x00002000u
#define GAAP_MEDIA_CDSP_PHYS        UINT64_C(0x9b300000)
#define GAAP_MEDIA_CDSP_BYTES       0x02b80000u /* Cam+Vid+CVP+CDSP+CDSP_DTB -> 0x9de80000 */
#define GAAP_GPU_FENCE_PHYS         UINT64_C(0xd4e23000)
#define GAAP_GPU_FENCE_BYTES        0x002dd000u
#define GAAP_DISPLAY_RESV_PHYS      UINT64_C(0xd5100000)
#define GAAP_DISPLAY_RESV_BYTES     0x02b00000u
#define GAAP_TZAPPS_RESV_PHYS       UINT64_C(0xd8000000)
#define GAAP_TZAPPS_RESV_BYTES      0x1b800000u

#define GAAP_PAS_DTB                GSPP_PAS_ADSP_DTB /* 36 */
#define GAAP_PAS_ADSP               GSPP_PAS_ADSP     /* 1  */
#define GAAP_SMC_PAS_INIT           0x42000201u
#define GAAP_SMC_PAS_MEM_SETUP      0x42000202u
#define GAAP_SMC_PAS_AUTH_RESET     0x42000205u
#define GAAP_SMC_PAS_SHUTDOWN       0x42000206u
#define GAAP_SMC_PAS_SUPPORTED      GSPP_SMC_PAS_SUPPORTED_STD

#define GAAP_IPCC_ADSP_GLINK        ((3u << 16) | 0u)
#define GAAP_IPCC_ADSP_SMP2P        ((3u << 16) | 2u)
#define GAAP_HWLOCK_TIMEOUT_US      1000000u
#define GAAP_DEFAULT_READY_MS       5000u
#define GAAP_DEFAULT_GLINK_MS       2000u
#define GAAP_MAX_EXTRA_SPANS        8u
#define GAAP_CRASH_MSG_BYTES        96u
#define GAAP_QMP_CMD_BYTES          64u
#define GAAP_QMP_CMD_WORDS          16u

/* Carveout conflict mask bits returned by gaap_validate_carveout_disjoint(). */
#define GAAP_CONFLICT_BAD_INPUT     (1u << 0)
#define GAAP_CONFLICT_XNU_RAM       (1u << 1)
#define GAAP_CONFLICT_GUNYAH_HYP    (1u << 2)
#define GAAP_CONFLICT_SMEM          (1u << 3)
#define GAAP_CONFLICT_FRAMEBUFFER   (1u << 4)
#define GAAP_CONFLICT_GPU           (1u << 5)
#define GAAP_CONFLICT_OTHER_FW      (1u << 6)
#define GAAP_CONFLICT_EXTRA_SPAN    (1u << 7)

enum gaap_stage {
    GAAP_STAGE_IDLE          = 0u,
    GAAP_STAGE_VALIDATE_PACK = 1u,
    GAAP_STAGE_CHECK_MAP     = 2u,
    GAAP_STAGE_SCM_PROBE     = 3u,
    GAAP_STAGE_SMEM_PREFLIGHT = 4u,
    GAAP_STAGE_ALLOC_META    = 5u,
    GAAP_STAGE_AOP_QMP       = 6u,
    GAAP_STAGE_SMEM_PREPARE  = 7u,
    GAAP_STAGE_PAS36_DTB     = 8u,
    GAAP_STAGE_PAS1_ADSP     = 9u,
    GAAP_STAGE_WAIT_SMP2P    = 10u,
    GAAP_STAGE_GLINK_SPF     = 11u,
    GAAP_STAGE_RUNNING       = 12u,
    GAAP_STAGE_STOPPING      = 13u,
    GAAP_STAGE_ROLLED_BACK   = 14u,
    GAAP_STAGE_QUARANTINED   = 15u
};

enum gaap_error {
    GAAP_OK                  = 0,
    GAAP_E_ARG               = -1,
    GAAP_E_GATE              = -2,
    GAAP_E_PACK              = -3,
    GAAP_E_PIN               = -4,
    GAAP_E_CARVEOUT_OVERLAP  = -5,
    GAAP_E_SCM_CONVENTION    = -6,
    GAAP_E_SCM_UNAVAILABLE   = -7,
    GAAP_E_SCM_SECURE        = -8,
    GAAP_E_SCM_TRANSPORT     = -9,
    GAAP_E_SMEM              = -10,
    GAAP_E_ALREADY_RUNNING   = -11,
    GAAP_E_HWLOCK            = -12,
    GAAP_E_META_ALLOC        = -13,
    GAAP_E_CARVEOUT_COPY     = -14,
    GAAP_E_ADSP_FATAL        = -15,
    GAAP_E_SMP2P_TIMEOUT     = -16,
    GAAP_E_GLINK             = -17,
    GAAP_E_QUARANTINED       = -18,
    GAAP_E_STATE             = -19
};

struct gaap_span {
    uint64_t phys;
    uint64_t bytes;
};

struct gaap_memmap {
    uint64_t xnu_ram_base;
    uint64_t xnu_ram_bytes;
    uint64_t fb_base;
    uint64_t fb_bytes;
    struct gaap_span extra[GAAP_MAX_EXTRA_SPANS];
    uint32_t extra_count;
    uint32_t _pad;
};

struct gaap_config {
    uint32_t debug_enabled;
    uint32_t adsp_opt_in;
    uint32_t ready_timeout_ms;
    uint32_t glink_timeout_ms;
    uint32_t enable_aop_qmp;
    uint32_t enable_glink_spf;
};

struct gaap_ops {
    void *cookie;
    /* Read-only exact SHA-256 pin check; returns 1 on exact match. */
    int (*verify_pack)(void *cookie, const void *pack, size_t bytes);
    /* SMC64 register exchange (x0..x7 in/out); returns 0 on transport success. */
    int (*smc_call)(void *cookie, struct ggs_regs *regs);
    int (*delay_ms)(void *cookie, unsigned ms);
    int (*delay_us)(void *cookie, unsigned us);
    /* Page-aligned physically contiguous <36-bit metadata allocation + clean. */
    int (*meta_alloc)(void *cookie, unsigned img_idx, const void *blob,
                      size_t bytes, uint64_t *pa_out);
    void (*meta_free)(void *cookie, unsigned img_idx);
    /* Bounded WriteCombine copy/BSS-zero (src==NULL -> zero) + cache clean. */
    int (*carveout_write)(void *cookie, uint64_t pa, const void *src, size_t bytes);
    /* SMEM non-cached mapping (only called for GAAP_SMEM_PHYS / GAAP_SMEM_BYTES). */
    volatile uint8_t *(*smem_map)(void *cookie, uint64_t pa, size_t bytes);
    void (*smem_unmap)(void *cookie, volatile uint8_t *va, size_t bytes);
    /* Strictly whitelisted MMIO callbacks (HWLock #3 0x1f43000 & IPCC 0x406000). */
    int (*mmio_read32)(void *cookie, uint64_t pa, uint32_t *value);
    int (*mmio_write32)(void *cookie, uint64_t pa, uint32_t value);
    void (*barrier)(void *cookie);
    /* Optional AOP QMP load_state toggle (enable=1 -> on, enable=0 -> off). */
    int (*aop_load_state)(void *cookie, unsigned enable);
    /* Optional flushed step checkpoint (IOLog + short sleep). */
    void (*checkpoint)(void *cookie, const char *step, uint32_t a, uint32_t b);
};

/* Strictly read-only preflight snapshot used by audio.adsp.status (writes=0). */
struct gaap_ro_snapshot {
    struct gspp_smem_ipc_report smem_ipc;
    uint32_t debug_enabled;
    uint32_t adsp_opt_in;
    uint32_t audio_mode;
    uint32_t pack_present;
    uint32_t pack_verified;
    uint32_t pack_bytes;
    uint32_t dtb_load_bytes;
    uint32_t adsp_load_bytes;
    uint32_t segment_count;
    uint32_t carveout_disjoint;
    uint32_t conflict_mask;
    uint32_t _pad;
};

struct gaap_state {
    struct gab_plan plan;
    struct ggs_state scm;
    struct gat_smem smem_part;
    struct gat_smp2p_watch ready_watch;
    uint32_t _watch_pad;
    struct gat_transport transport;
    volatile uint8_t *smem_va;
    uint64_t meta_pa[GAB_IMAGES];
    uint64_t copied_bytes;
    uint64_t zeroed_bytes;
    uint64_t hw_writes;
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
    uint32_t spf_token;
    uint32_t spf_status;
    uint32_t spf_error;
    uint32_t glink_rx_bytes;
    uint8_t aop_voted_on;
    uint8_t smem_mapped;
    uint8_t smem_prepared;
    uint8_t pas36_auth;
    uint8_t pas1_auth;
    uint8_t smp2p_ready;
    uint8_t smp2p_fatal;
    uint8_t glink_rx_attached;
    uint8_t glink_channel_ready;
    uint8_t spf_sent;
    uint8_t spf_ready;
    uint8_t rollback_attempted;
    uint8_t rollback_ok;
    uint8_t quarantined;
    uint8_t running;
    uint8_t crash_msg_present;
    char crash_msg[GAAP_CRASH_MSG_BYTES];
};

#if defined(__aarch64__) && !defined(GAAP_HOST_TEST)
/* Gunyah EL2-safe non-writeback 32-bit MMIO helpers (ESR.ISV=1). */
static inline uint32_t gaap_aarch64_mmio_read32(uintptr_t base, uint32_t offset)
{
    uintptr_t addr = base + (uintptr_t)offset;
    uint32_t v;
    __asm__ volatile("ldr %w0, [%1]" : "=r"(v) : "r"(addr) : "memory");
    __asm__ volatile("dmb oshld" ::: "memory");
    return v;
}

static inline void gaap_aarch64_mmio_write32(uintptr_t base, uint32_t offset, uint32_t v)
{
    uintptr_t addr = base + (uintptr_t)offset;
    __asm__ volatile("str %w0, [%1]" : : "r"(v), "r"(addr) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

static inline int gaap_aarch64_cache_clean(const void *cpu, size_t bytes)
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

static inline void gaap_zero(void *ptr, size_t bytes)
{
    uint8_t *p = (uint8_t *)ptr;
    for (size_t i = 0u; i < bytes; i++) {
        p[i] = 0u;
    }
}

/* Defensive guard: TrustZone-reserved GPIOs on SM8650 MUST never be touched. */
static inline int gaap_gpio_allowed(uint32_t gpio)
{
    if (gpio == 36u || gpio == 37u || gpio == 38u || gpio == 39u || gpio == 74u) {
        return 0;
    }
    return 1;
}

static inline int gaap_span_valid(uint64_t base, uint64_t bytes)
{
    return bytes != 0ULL && base <= UINT64_MAX - bytes;
}

static inline int gaap_span_overlap(uint64_t a, uint64_t an, uint64_t b, uint64_t bn)
{
    if (!an || !bn) {
        return 0;
    }
    return a < b + bn && b < a + an;
}

static inline int gaap_span_hits_adsp_or_smem(uint64_t base, uint64_t bytes)
{
    return gaap_span_overlap(base, bytes, GAAP_CARVEOUT_PHYS, (uint64_t)GAAP_CARVEOUT_BYTES) ||
           gaap_span_overlap(base, bytes, GAAP_SMEM_PHYS, (uint64_t)GAAP_SMEM_BYTES);
}

/* Verify that ADSP carveout [0x9de80000..0xa3180000) and SMEM [0x81d00000..0x81f00000)
 * match SM8650 DT bounds and are strictly disjoint from XNU RAM, Gunyah hyp,
 * CPUSYS VM, framebuffer, GPU ZAP/fence, other firmware carveouts, and caller spans.
 */
static inline int gaap_validate_carveout_disjoint(const struct gaap_memmap *mm,
    uint32_t *conflict_mask_out)
{
    uint32_t mask = 0u;
    if (conflict_mask_out) {
        *conflict_mask_out = 0u;
    }
    if (!mm || !gaap_span_valid(mm->xnu_ram_base, mm->xnu_ram_bytes) ||
        mm->xnu_ram_base == 0ULL || mm->extra_count > GAAP_MAX_EXTRA_SPANS) {
        mask |= GAAP_CONFLICT_BAD_INPUT;
        if (conflict_mask_out) {
            *conflict_mask_out = mask;
        }
        return GAAP_E_CARVEOUT_OVERLAP;
    }
    if (mm->fb_bytes != 0ULL && !gaap_span_valid(mm->fb_base, mm->fb_bytes)) {
        mask |= GAAP_CONFLICT_BAD_INPUT;
    }
    if (gaap_span_overlap(GAAP_DTB_PHYS, (uint64_t)GAAP_DTB_BYTES,
                          GAAP_ADSP_PHYS, (uint64_t)GAAP_ADSP_BYTES) ||
        GAAP_DTB_PHYS + (uint64_t)GAAP_DTB_BYTES != GAAP_ADSP_PHYS ||
        GAAP_DTB_PHYS != GAAP_CARVEOUT_PHYS ||
        GAAP_DTB_BYTES + GAAP_ADSP_BYTES != GAAP_CARVEOUT_BYTES) {
        mask |= GAAP_CONFLICT_BAD_INPUT;
    }
    if (gaap_span_overlap(GAAP_CARVEOUT_PHYS, (uint64_t)GAAP_CARVEOUT_BYTES,
                          GAAP_SMEM_PHYS, (uint64_t)GAAP_SMEM_BYTES)) {
        mask |= GAAP_CONFLICT_SMEM;
    }
    if (gaap_span_hits_adsp_or_smem(mm->xnu_ram_base, mm->xnu_ram_bytes)) {
        mask |= GAAP_CONFLICT_XNU_RAM;
    }
    if (gaap_span_hits_adsp_or_smem(GSPP_GUNYAH_HYP_PHYS, (uint64_t)GSPP_GUNYAH_HYP_BYTES) ||
        gaap_span_hits_adsp_or_smem(GAAP_CPUSYS_VM_PHYS, (uint64_t)GAAP_CPUSYS_VM_BYTES)) {
        mask |= GAAP_CONFLICT_GUNYAH_HYP;
    }
    if (gaap_span_hits_adsp_or_smem(GAAP_DISPLAY_RESV_PHYS, (uint64_t)GAAP_DISPLAY_RESV_BYTES) ||
        (mm->fb_bytes != 0ULL && gaap_span_valid(mm->fb_base, mm->fb_bytes) &&
         gaap_span_hits_adsp_or_smem(mm->fb_base, mm->fb_bytes))) {
        mask |= GAAP_CONFLICT_FRAMEBUFFER;
    }
    if (gaap_span_hits_adsp_or_smem(GAAP_GPU_ZAP_PHYS, (uint64_t)GAAP_GPU_ZAP_BYTES) ||
        gaap_span_hits_adsp_or_smem(GAAP_GPU_FENCE_PHYS, (uint64_t)GAAP_GPU_FENCE_BYTES)) {
        mask |= GAAP_CONFLICT_GPU;
    }
    if (gaap_span_hits_adsp_or_smem(GAAP_MPSS_PIL_PHYS, (uint64_t)GAAP_MPSS_PIL_BYTES) ||
        gaap_span_hits_adsp_or_smem(GAAP_MEDIA_CDSP_PHYS, (uint64_t)GAAP_MEDIA_CDSP_BYTES) ||
        gaap_span_hits_adsp_or_smem(GAAP_TZAPPS_RESV_PHYS, (uint64_t)GAAP_TZAPPS_RESV_BYTES)) {
        mask |= GAAP_CONFLICT_OTHER_FW;
    }
    for (uint32_t i = 0u; i < mm->extra_count; i++) {
        if (!gaap_span_valid(mm->extra[i].phys, mm->extra[i].bytes)) {
            mask |= GAAP_CONFLICT_BAD_INPUT;
            continue;
        }
        if (gaap_span_hits_adsp_or_smem(mm->extra[i].phys, mm->extra[i].bytes)) {
            mask |= GAAP_CONFLICT_EXTRA_SPAN;
        }
    }
    if (conflict_mask_out) {
        *conflict_mask_out = mask;
    }
    return mask == 0u ? GAAP_OK : GAAP_E_CARVEOUT_OVERLAP;
}

/* Format 64-byte (16 LE uint32_t words) AOP QMP load_state command for ADSP. */
static inline int gaap_format_qmp_load_state(uint32_t enable, uint32_t out_words[GAAP_QMP_CMD_WORDS])
{
    static const char msg_on[]  = "{class: image, res: load_state, name: adsp, val: on}";
    static const char msg_off[] = "{class: image, res: load_state, name: adsp, val: off}";
    if (!out_words) {
        return GAAP_E_ARG;
    }
    for (unsigned i = 0u; i < GAAP_QMP_CMD_WORDS; i++) {
        out_words[i] = 0u;
    }
    const char *src = enable ? msg_on : msg_off;
    size_t idx = 0u;
    while (src[idx] != '\0') {
        if (idx >= GAAP_QMP_CMD_BYTES - 1u) {
            return GAAP_E_ARG;
        }
        out_words[idx / 4u] |= ((uint32_t)(uint8_t)src[idx]) << ((idx & 3u) * 8u);
        idx++;
    }
    return GAAP_OK;
}

static inline void gaap_default_config(struct gaap_config *cfg)
{
    if (!cfg) {
        return;
    }
    gaap_zero(cfg, sizeof(*cfg));
    cfg->ready_timeout_ms = GAAP_DEFAULT_READY_MS;
    cfg->glink_timeout_ms = GAAP_DEFAULT_GLINK_MS;
    cfg->enable_aop_qmp = 1u;
    cfg->enable_glink_spf = 1u;
}

static inline void gaap_checkpoint(const struct gaap_ops *ops, const char *step,
    uint32_t a, uint32_t b)
{
    if (ops && ops->checkpoint) {
        ops->checkpoint(ops->cookie, step, a, b);
    }
}

/* Read-only status collector for `audio.adsp.status`. Guaranteed writes=0,
 * zero SMC calls, zero carveout mapping. Safe to run on every boot. */
static inline int gaap_status_ro(const struct gaap_memmap *mm,
    const void *pack, size_t pack_bytes, uint32_t pack_verified,
    uint32_t debug_enabled, uint32_t adsp_opt_in, uint32_t audio_mode,
    const struct gspp_smem_ro_io *smem_ro, const struct gspp_ipcc_ro_io *ipcc_ro,
    struct gaap_ro_snapshot *out)
{
    if (!out) {
        return GAAP_E_ARG;
    }
    gaap_zero(out, sizeof(*out));
    out->debug_enabled = (debug_enabled != 0u) ? 1u : 0u;
    out->adsp_opt_in = (adsp_opt_in != 0u) ? 1u : 0u;
    out->audio_mode = audio_mode;
    out->pack_present = (pack != NULL && pack_bytes >= GAB_PAGE) ? 1u : 0u;
    out->pack_verified = (pack_verified != 0u && out->pack_present != 0u) ? 1u : 0u;
    out->pack_bytes = (pack_bytes <= (size_t)UINT32_MAX) ? (uint32_t)pack_bytes : 0u;

    if (out->pack_present && pack_bytes <= (size_t)GAB_MAX_PACK_BYTES) {
        /* Inspect fixed GAFWPK1 header fields without placing 3 KiB gab_plan on stack. */
        const uint8_t *p = (const uint8_t *)pack;
        static const uint8_t magic[8] = { 'G','A','F','W','P','K','1',0u };
        int hdr_ok = 1;
        for (unsigned i = 0u; i < 8u; i++) {
            if (p[i] != magic[i]) {
                hdr_ok = 0;
            }
        }
        if (hdr_ok && gspp_le32(p + 8u) == out->pack_bytes && gspp_le32(p + 12u) == 2u) {
            out->segment_count = gspp_le32(p + 16u);
            out->dtb_load_bytes = gspp_le32(p + 64u + 28u);
            out->adsp_load_bytes = gspp_le32(p + 128u + 28u);
        }
    }

    uint32_t cmask = 0u;
    if (gaap_validate_carveout_disjoint(mm, &cmask) == GAAP_OK) {
        out->carveout_disjoint = 1u;
    }
    out->conflict_mask = cmask;

    if (smem_ro && smem_ro->read_bytes) {
        (void)gspp_inspect_smem_ro(GAAP_SMEM_PHYS, GAAP_SMEM_BYTES, smem_ro, &out->smem_ipc);
    } else {
        out->smem_ipc.smem_phys = GAAP_SMEM_PHYS;
        out->smem_ipc.smem_bytes = GAAP_SMEM_BYTES;
        out->smem_ipc.smem_result = GSPP_E_UNAVAILABLE;
    }
    if (ipcc_ro && ipcc_ro->read_ipcc32) {
        (void)gspp_inspect_ipcc_ro(ipcc_ro, 0u, &out->smem_ipc);
    } else {
        out->smem_ipc.ipcc_result = GSPP_E_UNAVAILABLE;
    }
    return GAAP_OK;
}

static inline int gaap_scm_exec(const struct gaap_ops *ops, struct gaap_state *st,
    uint32_t fn, uint32_t info, uint64_t a0, uint64_t a1, uint64_t a2,
    int require_x1_zero)
{
    if (st->scm.quarantined) {
        st->quarantined = 1u;
        return GAAP_E_QUARANTINED;
    }
    const struct ggs_ops sops = { ops->cookie, ops->smc_call, ops->delay_ms, NULL };
    const struct ggs_regs frame = { { (uint64_t)fn, (uint64_t)info, a0, a1, a2, 0ULL, 0ULL, 0ULL } };
    int rc = ggs_exchange_frame(&sops, &st->scm, &frame);
    st->last_smc_x0 = st->scm.last_output.x[0];
    st->last_smc_x1 = st->scm.last_output.x[1];
    if (st->scm.quarantined) {
        st->quarantined = 1u;
        return GAAP_E_QUARANTINED;
    }
    if (rc != GGS_OK) {
        return rc == GGS_SECURE_ERROR ? GAAP_E_SCM_SECURE : GAAP_E_SCM_TRANSPORT;
    }
    if (require_x1_zero && st->last_smc_x1 != 0ULL) {
        return GAAP_E_SCM_SECURE;
    }
    return GAAP_OK;
}

static inline int gaap_pas_call(const struct gaap_ops *ops, struct gaap_state *st,
    uint32_t cmd, uint32_t pas_id, uint64_t a1, uint64_t a2)
{
    uint32_t info = 1u;
    if (pas_id != GAAP_PAS_DTB && pas_id != GAAP_PAS_ADSP) {
        return GAAP_E_ARG;
    }
    if (cmd == GAB_PAS_INIT) {
        if (!a1 || (a1 & 4095ULL) != 0ULL || a1 >= GAAP_META_PA_LIMIT || a2 != 0ULL) {
            return GAAP_E_ARG;
        }
        info = 0x82u; /* QCOM_SCM_ARGS(2, VAL, RW) */
    } else if (cmd == GAB_PAS_MEM_SETUP) {
        uint64_t base = (pas_id == GAAP_PAS_ADSP) ? GAAP_ADSP_PHYS : GAAP_DTB_PHYS;
        uint64_t cap  = (pas_id == GAAP_PAS_ADSP) ? (uint64_t)GAAP_ADSP_BYTES : (uint64_t)GAAP_DTB_BYTES;
        if (a1 != base || !a2 || (a2 & 4095ULL) != 0ULL || a2 > cap) {
            return GAAP_E_ARG;
        }
        info = 3u; /* QCOM_SCM_ARGS(3, VAL, VAL, VAL) */
    } else if ((cmd != GAB_PAS_AUTH && cmd != GAB_PAS_SHUTDOWN) || a1 != 0ULL || a2 != 0ULL) {
        return GAAP_E_ARG;
    }
    st->last_pas_cmd = cmd;
    st->last_pas_id = pas_id;
    st->pas_calls++;
    return gaap_scm_exec(ops, st, 0x42000200u | cmd, info, (uint64_t)pas_id, a1, a2, 1);
}

static inline int gaap_mmio_write_checked(const struct gaap_ops *ops, struct gaap_state *st,
    uint64_t pa, uint32_t val)
{
    if (pa == GAAP_MUTEX_PHYS) {
        if (val != 0u && val != 1u) {
            return GAAP_E_ARG;
        }
    } else if (pa == GAAP_IPCC_SEND_PHYS) {
        if (val != GAAP_IPCC_ADSP_GLINK && val != GAAP_IPCC_ADSP_SMP2P) {
            return GAAP_E_ARG;
        }
    } else {
        return GAAP_E_ARG;
    }
    st->hw_writes++;
    return ops->mmio_write32(ops->cookie, pa, val) == 0 ? GAAP_OK : GAAP_E_SMEM;
}

struct gaap_transport_ctx {
    const struct gaap_ops *ops;
    struct gaap_state *st;
};

static inline void gaap_t_barrier(void *cookie)
{
    struct gaap_transport_ctx *c = (struct gaap_transport_ctx *)cookie;
    c->ops->barrier(c->ops->cookie);
}

static inline void gaap_t_kick(void *cookie)
{
    struct gaap_transport_ctx *c = (struct gaap_transport_ctx *)cookie;
    c->ops->barrier(c->ops->cookie);
    if (gaap_mmio_write_checked(c->ops, c->st, GAAP_IPCC_SEND_PHYS, GAAP_IPCC_ADSP_GLINK) != GAAP_OK) {
        c->st->transport.error = GAT_CLOSED;
        return;
    }
    c->ops->barrier(c->ops->cookie);
}

static inline void gaap_read_crash_reason(struct gaap_state *st)
{
    if (!st || !st->smem_mapped || !st->smem_part.base) {
        return;
    }
    volatile void *ptr = NULL;
    size_t bytes = 0u;
    if (gat_smem_get(&st->smem_part, GSPP_SMEM_ADSP_CRASH, &ptr, &bytes) != GAT_OK ||
        !ptr || !bytes) {
        return;
    }
    const volatile uint8_t *src = (const volatile uint8_t *)ptr;
    size_t lim = bytes < (GAAP_CRASH_MSG_BYTES - 1u) ? bytes : (GAAP_CRASH_MSG_BYTES - 1u);
    size_t out_n = 0u;
    for (size_t i = 0u; i < lim; i++) {
        uint8_t ch = src[i];
        if (ch == 0u) {
            break;
        }
        st->crash_msg[out_n++] = (ch >= 32u && ch <= 126u) ? (char)ch : '.';
    }
    st->crash_msg[out_n] = '\0';
    st->crash_msg_present = (out_n > 0u) ? 1u : 0u;
}

static inline void gaap_release_meta(const struct gaap_ops *ops, struct gaap_state *st)
{
    for (unsigned i = GAB_IMAGES; i > 0u; i--) {
        unsigned idx = i - 1u;
        if ((st->meta_mask & (1u << idx)) != 0u) {
            ops->meta_free(ops->cookie, idx);
            st->meta_mask &= ~(1u << idx);
            st->meta_pa[idx] = 0ULL;
        }
    }
}

static inline void gaap_unmap_smem(const struct gaap_ops *ops, struct gaap_state *st)
{
    if (st->smem_mapped && st->smem_va) {
        ops->smem_unmap(ops->cookie, st->smem_va, GAAP_SMEM_BYTES);
    }
    st->smem_va = NULL;
    st->smem_mapped = 0u;
    st->smem_prepared = 0u;
}

/* Attempt clean reverse-order PAS_SHUTDOWN rollback on failure.
 * Never issues shutdown if SCM transport is already quarantined (e.g. WAITQ).
 * Metadata stays pinned (quarantined) if any shutdown fails or was skipped.
 */
static inline void gaap_rollback_on_error(const struct gaap_ops *ops,
    struct gaap_state *st, int primary_err)
{
    st->last_error = primary_err;
    st->running = 0u;

    if (st->init_mask == 0u && st->auth_mask == 0u && !st->smem_prepared) {
        /* Failed before any PAS/SMEM mutation: release cleanly without quarantine. */
        if (st->aop_voted_on && ops->aop_load_state) {
            (void)ops->aop_load_state(ops->cookie, 0u);
            st->aop_voted_on = 0u;
        }
        gaap_release_meta(ops, st);
        gaap_unmap_smem(ops, st);
        return;
    }

    int rb_ok = 1;
    int rb_rc = GAAP_OK;
    if (st->auth_mask != 0u || st->init_mask != 0u) {
        st->rollback_attempted = 1u;
        if (st->quarantined || st->scm.quarantined) {
            rb_ok = 0;
            rb_rc = GAAP_E_QUARANTINED;
        } else {
            /* Reverse order: shut down PAS 1 (if authenticated), then PAS 36 (if authenticated). */
            for (unsigned i = GAB_IMAGES; i > 0u; i--) {
                unsigned idx = i - 1u;
                uint32_t pas_id = (idx == 1u) ? GAAP_PAS_ADSP : GAAP_PAS_DTB;
                if ((st->auth_mask & (1u << idx)) != 0u) {
                    gaap_checkpoint(ops, "rollback_shutdown", pas_id, (uint32_t)primary_err);
                    int s_rc = gaap_pas_call(ops, st, GAB_PAS_SHUTDOWN, pas_id, 0ULL, 0ULL);
                    if (s_rc != GAAP_OK) {
                        rb_ok = 0;
                        rb_rc = s_rc;
                        break;
                    }
                    st->auth_mask &= ~(1u << idx);
                    st->init_mask &= ~(1u << idx);
                    if (idx == 1u) {
                        st->pas1_auth = 0u;
                    } else {
                        st->pas36_auth = 0u;
                    }
                }
            }
            /* If INIT ran on an image that never reached AUTH (e.g. AUTH rejected),
             * clear init_mask only when no authenticated images remain. */
            if (rb_ok && st->auth_mask == 0u) {
                st->init_mask = 0u;
            }
        }
    }

    if (st->aop_voted_on && ops->aop_load_state) {
        gaap_checkpoint(ops, "rollback_aop_off", 0u, 0u);
        (void)ops->aop_load_state(ops->cookie, 0u);
        st->aop_voted_on = 0u;
    }

    st->rollback_rc = rb_rc;
    st->rollback_ok = (uint8_t)(rb_ok != 0);
    if (rb_ok && !st->quarantined && st->auth_mask == 0u) {
        gaap_release_meta(ops, st);
        gaap_unmap_smem(ops, st);
        st->stage = GAAP_STAGE_ROLLED_BACK;
    } else {
        st->quarantined = 1u;
        st->stage = GAAP_STAGE_QUARANTINED;
    }
}

static inline int gaap_hwlock_acquire(const struct gaap_ops *ops, struct gaap_state *st)
{
    uint32_t owner = 0xffffffffu;
    if (ops->mmio_read32(ops->cookie, GAAP_MUTEX_PHYS, &owner) != 0) {
        return GAAP_E_HWLOCK;
    }
    if (owner == 1u) {
        /* Already AP-owned without our acquisition -> refuse takeover. */
        return GAAP_E_HWLOCK;
    }
    for (unsigned elapsed = 0u; elapsed < GAAP_HWLOCK_TIMEOUT_US; elapsed += 100u) {
        if (gaap_mmio_write_checked(ops, st, GAAP_MUTEX_PHYS, 1u) != GAAP_OK) {
            return GAAP_E_HWLOCK;
        }
        if (ops->mmio_read32(ops->cookie, GAAP_MUTEX_PHYS, &owner) != 0) {
            return GAAP_E_HWLOCK;
        }
        if (owner == 1u) {
            ops->barrier(ops->cookie);
            return GAAP_OK;
        }
        if (ops->delay_us(ops->cookie, 100u) != 0) {
            return GAAP_E_HWLOCK;
        }
    }
    return GAAP_E_HWLOCK;
}

static inline int gaap_hwlock_release(const struct gaap_ops *ops, struct gaap_state *st)
{
    uint32_t owner = 0xffffffffu;
    ops->barrier(ops->cookie);
    if (ops->mmio_read32(ops->cookie, GAAP_MUTEX_PHYS, &owner) != 0 || owner != 1u) {
        return GAAP_E_HWLOCK;
    }
    if (gaap_mmio_write_checked(ops, st, GAAP_MUTEX_PHYS, 0u) != GAAP_OK) {
        return GAAP_E_HWLOCK;
    }
    ops->barrier(ops->cookie);
    return GAAP_OK;
}

static inline int gaap_ops_valid(const struct gaap_ops *o)
{
    return o && o->verify_pack && o->smc_call && o->delay_ms && o->delay_us &&
           o->meta_alloc && o->meta_free && o->carveout_write &&
           o->smem_map && o->smem_unmap && o->mmio_read32 && o->mmio_write32 &&
           o->barrier;
}

/* Execute the double-gated opt-in SM8650 ADSP PAS 36+1 bring-up sequence. */
static inline int gaap_start(const struct gaap_ops *ops,
    const struct gaap_config *cfg, const struct gaap_memmap *mm,
    const void *pack, size_t pack_bytes, struct gaap_state *st)
{
    if (!st) {
        return GAAP_E_ARG;
    }
    if (st->quarantined) {
        return GAAP_E_QUARANTINED;
    }
    if (st->running) {
        return GAAP_E_ALREADY_RUNNING;
    }
    if (!gaap_ops_valid(ops) || !cfg || !mm) {
        st->last_error = GAAP_E_ARG;
        return GAAP_E_ARG;
    }
    /* Double opt-in gate: ZERO hardware touches unless BOTH bootargs are set. */
    if (cfg->debug_enabled != 1u || cfg->adsp_opt_in != 1u) {
        st->last_error = GAAP_E_GATE;
        return GAAP_E_GATE;
    }

    gaap_zero(st, sizeof(*st));

    /* Step 1: Validate GAFWPK1 container + ELF32 program headers + SHA-256 pin. */
    st->stage = GAAP_STAGE_VALIDATE_PACK;
    gaap_checkpoint(ops, "validate_pack", (uint32_t)(pack_bytes <= (size_t)UINT32_MAX ? pack_bytes : 0u), 0u);
    if (!pack || gab_validate(pack, pack_bytes, &st->plan) != GAB_OK) {
        st->last_error = GAAP_E_PACK;
        return GAAP_E_PACK;
    }
    if (ops->verify_pack(ops->cookie, pack, pack_bytes) != 1) {
        st->last_error = GAAP_E_PIN;
        return GAAP_E_PIN;
    }

    /* Step 2: Verify carveout [0x9de80000..0xa3180000) & SMEM disjointness. */
    st->stage = GAAP_STAGE_CHECK_MAP;
    uint32_t cmask = 0u;
    if (gaap_validate_carveout_disjoint(mm, &cmask) != GAAP_OK) {
        st->conflict_mask = cmask;
        st->last_error = GAAP_E_CARVEOUT_OVERLAP;
        gaap_checkpoint(ops, "carveout_conflict", cmask, 0u);
        return GAAP_E_CARVEOUT_OVERLAP;
    }
    gaap_checkpoint(ops, "carveout_ok", st->plan.images[0].load_bytes, st->plan.images[1].load_bytes);

    /* Step 3: Read-only SMC64 convention, PIL availability, and PAS 36/1 support. */
    st->stage = GAAP_STAGE_SCM_PROBE;
    gaap_checkpoint(ops, "scm_probe", GAAP_PAS_DTB, GAAP_PAS_ADSP);
    int rc = gaap_scm_exec(ops, st, GSPP_SMC_INFO_AVAIL_FAST, 1u, GSPP_SIP_INFO_AVAIL, 0ULL, 0ULL, 0);
    if (rc != GAAP_OK) {
        st->last_error = rc;
        return rc;
    }
    if (st->last_smc_x1 != 1ULL) {
        st->last_error = GAAP_E_SCM_CONVENTION;
        return GAAP_E_SCM_CONVENTION;
    }
    static const uint32_t req_pil[5] = {
        GSPP_SIP_PIL_INIT, GSPP_SIP_PIL_MEM_SETUP, GSPP_SIP_PIL_AUTH_RESET,
        GSPP_SIP_PIL_SHUTDOWN, GSPP_SIP_PIL_IS_SUPPORTED
    };
    for (unsigned i = 0u; i < 5u; i++) {
        rc = gaap_scm_exec(ops, st, GSPP_SMC_INFO_AVAIL_STD, 1u, req_pil[i], 0ULL, 0ULL, 0);
        if (rc != GAAP_OK) {
            st->last_error = rc;
            return rc;
        }
        if (st->last_smc_x1 == 0ULL) {
            st->last_error = GAAP_E_SCM_UNAVAILABLE;
            return GAAP_E_SCM_UNAVAILABLE;
        }
        st->pil_avail_mask |= (1u << i);
    }
    static const uint32_t pas_ids[2] = { GAAP_PAS_DTB, GAAP_PAS_ADSP };
    for (unsigned i = 0u; i < 2u; i++) {
        rc = gaap_scm_exec(ops, st, GAAP_SMC_PAS_SUPPORTED, 1u, pas_ids[i], 0ULL, 0ULL, 0);
        if (rc != GAAP_OK) {
            st->last_error = rc;
            return rc;
        }
        if (st->last_smc_x1 == 0ULL) {
            st->last_error = GAAP_E_SCM_UNAVAILABLE;
            return GAAP_E_SCM_UNAVAILABLE;
        }
    }

    /* Step 4: Read-only SMEM host-2 ADSP partition preflight (still writes=0). */
    st->stage = GAAP_STAGE_SMEM_PREFLIGHT;
    gaap_checkpoint(ops, "smem_preflight", (uint32_t)GAAP_SMEM_PHYS, GAAP_SMEM_BYTES);
    st->smem_va = ops->smem_map(ops->cookie, GAAP_SMEM_PHYS, GAAP_SMEM_BYTES);
    if (!st->smem_va) {
        st->last_error = GAAP_E_SMEM;
        return GAAP_E_SMEM;
    }
    st->smem_mapped = 1u;
    ops->barrier(ops->cookie);
    if (gat_smem_resolve_partition(st->smem_va, GAAP_SMEM_BYTES, GSPP_HOST_ADSP, &st->smem_part) != GAT_OK) {
        gaap_unmap_smem(ops, st);
        st->last_error = GAAP_E_SMEM;
        return GAAP_E_SMEM;
    }
    /* Verify inbound SMP2P (443) is NOT already READY or FATAL before touching HW. */
    {
        volatile void *in_ptr = NULL;
        size_t in_bytes = 0u;
        int gr = gat_smem_get(&st->smem_part, GSPP_SMEM_ADSP_SMP2P_IN, &in_ptr, &in_bytes);
        if (gr < 0) {
            gaap_unmap_smem(ops, st);
            st->last_error = GAAP_E_SMEM;
            return GAAP_E_SMEM;
        }
        if (gr == GAT_OK) {
            uint32_t s_val = 0u, s_fl = 0u;
            int sr = gat_smp2p_slave(in_ptr, in_bytes, &s_val, &s_fl);
            if (sr < 0) {
                gaap_unmap_smem(ops, st);
                st->last_error = GAAP_E_SMEM;
                return GAAP_E_SMEM;
            }
            if (sr == GAT_OK) {
                st->smp2p_state = s_val;
                st->smp2p_flags = s_fl;
                if ((s_val & GAT_SMP2P_FATAL) != 0u) {
                    gaap_read_crash_reason(st);
                    gaap_unmap_smem(ops, st);
                    st->smp2p_fatal = 1u;
                    st->last_error = GAAP_E_ADSP_FATAL;
                    return GAAP_E_ADSP_FATAL;
                }
                if ((s_val & GAT_SMP2P_READY) != 0u) {
                    gaap_unmap_smem(ops, st);
                    st->last_error = GAAP_E_ALREADY_RUNNING;
                    return GAAP_E_ALREADY_RUNNING;
                }
            }
        }
    }

    /* Step 5: Allocate & cache-clean page-aligned <36-bit metadata buffers. */
    st->stage = GAAP_STAGE_ALLOC_META;
    for (unsigned i = 0u; i < GAB_IMAGES; i++) {
        const struct gab_image *im = &st->plan.images[i];
        uint64_t pa = 0ULL;
        uint64_t aligned = gab_align(im->metadata_bytes);
        rc = ops->meta_alloc(ops->cookie, i, st->plan.pack + im->metadata_offset,
                             im->metadata_bytes, &pa);
        if (rc != 0) {
            gaap_rollback_on_error(ops, st, GAAP_E_META_ALLOC);
            return GAAP_E_META_ALLOC;
        }
        st->meta_mask |= (1u << i);
        st->meta_pa[i] = pa;
        if (!pa || (pa & 4095ULL) != 0ULL || pa >= GAAP_META_PA_LIMIT ||
            aligned > GAAP_META_PA_LIMIT - pa ||
            gaap_span_hits_adsp_or_smem(pa, aligned) ||
            (i != 0u && gaap_span_overlap(pa, aligned, st->meta_pa[0],
                                          gab_align(st->plan.images[0].metadata_bytes)))) {
            gaap_rollback_on_error(ops, st, GAAP_E_META_ALLOC);
            return GAAP_E_META_ALLOC;
        }
    }
    gaap_checkpoint(ops, "meta_ready", (uint32_t)(st->meta_pa[0] & 0xffffffffULL),
                    (uint32_t)(st->meta_pa[1] & 0xffffffffULL));

    /* Step 6: Optional AOP QMP load_state=on vote (logged cleanly if unavailable). */
    st->stage = GAAP_STAGE_AOP_QMP;
    if (cfg->enable_aop_qmp && ops->aop_load_state) {
        int qrc = ops->aop_load_state(ops->cookie, 1u);
        st->aop_qmp_rc = (int32_t)qrc;
        if (qrc == 0) {
            st->aop_voted_on = 1u;
        }
        gaap_checkpoint(ops, "aop_qmp_on", (uint32_t)st->aop_voted_on, (uint32_t)qrc);
    }

    /* Step 7: Prepare AP-owned SMEM items (478/479/429) under TCSR HWLock #3. */
    st->stage = GAAP_STAGE_SMEM_PREPARE;
    gaap_checkpoint(ops, "smem_prepare", GSPP_HOST_ADSP, 0u);
    rc = gaap_hwlock_acquire(ops, st);
    if (rc != GAAP_OK) {
        gaap_rollback_on_error(ops, st, rc);
        return rc;
    }
    {
        static const unsigned ids[3] = { GAT_SMEM_DESC, GAT_SMEM_TX, GSPP_SMEM_ADSP_SMP2P_OUT };
        static const size_t sizes[3] = { 32u, GAT_SMEM_TX_BYTES, GAT_SMP2P_BYTES };
        volatile void *items[3] = { NULL, NULL, NULL };
        struct gaap_transport_ctx tctx = { ops, st };
        const struct gat_ops tops = { gaap_t_barrier, gaap_t_kick, NULL };
        int prep_err = GAAP_OK;
        for (unsigned i = 0u; i < 3u; i++) {
            size_t got_bytes = 0u;
            if (gat_smem_alloc_locked(&st->smem_part, ids[i], sizes[i],
                                      gaap_t_barrier, &tctx) != GAT_OK ||
                gat_smem_get(&st->smem_part, ids[i], &items[i], &got_bytes) != GAT_OK ||
                got_bytes != sizes[i]) {
                prep_err = GAAP_E_SMEM;
                break;
            }
        }
        if (prep_err == GAAP_OK) {
            volatile void *in_ptr = NULL;
            size_t in_bytes = 0u;
            uint32_t s_val = 0u, s_fl = 0u;
            int sr = gat_smem_get(&st->smem_part, GSPP_SMEM_ADSP_SMP2P_IN, &in_ptr, &in_bytes);
            if (sr == GAT_OK) {
                sr = gat_smp2p_slave(in_ptr, in_bytes, &s_val, &s_fl);
            }
            if ((sr != GAT_OK && sr != GAT_WAIT) ||
                gat_smp2p_watch_capture(&st->ready_watch, sr, s_val) != GAT_OK ||
                gat_init(&st->transport, items[0], 32u, items[1], GAT_SMEM_TX_BYTES,
                         NULL, 0u, &tops, &tctx, 1) != GAT_OK ||
                gat_smp2p_init_outbound(items[2], GAT_SMP2P_BYTES,
                                        gaap_t_barrier, &tctx, 1) != GAT_OK) {
                prep_err = GAAP_E_SMEM;
            }
        }
        int unlock_rc = gaap_hwlock_release(ops, st);
        if (unlock_rc != GAAP_OK) {
            st->quarantined = 1u;
            gaap_rollback_on_error(ops, st, unlock_rc);
            return unlock_rc;
        }
        if (prep_err != GAAP_OK) {
            gaap_rollback_on_error(ops, st, prep_err);
            return prep_err;
        }
        st->smem_prepared = 1u;
        ops->barrier(ops->cookie);
        rc = gaap_mmio_write_checked(ops, st, GAAP_IPCC_SEND_PHYS, GAAP_IPCC_ADSP_SMP2P);
        if (rc != GAAP_OK) {
            gaap_rollback_on_error(ops, st, rc);
            return rc;
        }
        ops->barrier(ops->cookie);
    }

    /* Step 8: Authenticate & boot PAS 36 (adsp_dtb), then PAS 1 (adsp). */
    for (unsigned img = 0u; img < GAB_IMAGES; img++) {
        const struct gab_image *im = &st->plan.images[img];
        st->stage = (img == 0u) ? GAAP_STAGE_PAS36_DTB : GAAP_STAGE_PAS1_ADSP;

        gaap_checkpoint(ops, img == 0u ? "pas36_init" : "pas1_init",
                        im->pas_id, (uint32_t)(st->meta_pa[img] & 0xffffffffULL));
        st->init_mask |= (1u << img);
        rc = gaap_pas_call(ops, st, GAB_PAS_INIT, im->pas_id, st->meta_pa[img], 0ULL);
        if (rc != GAAP_OK) {
            gaap_rollback_on_error(ops, st, rc);
            return rc;
        }

        gaap_checkpoint(ops, img == 0u ? "pas36_mem" : "pas1_mem", im->base, im->load_bytes);
        rc = gaap_pas_call(ops, st, GAB_PAS_MEM_SETUP, im->pas_id,
                           (uint64_t)im->base, (uint64_t)im->load_bytes);
        if (rc != GAAP_OK) {
            gaap_rollback_on_error(ops, st, rc);
            return rc;
        }

        gaap_checkpoint(ops, img == 0u ? "pas36_copy" : "pas1_copy",
                        im->segment_count, im->load_bytes);
        for (uint32_t s = im->first_segment; s < im->first_segment + im->segment_count; s++) {
            const struct gab_segment *seg = &st->plan.segments[s];
            uint64_t dst_pa = (uint64_t)im->base + (uint64_t)seg->offset;
            if (seg->file_bytes != 0u) {
                /* Copy in bounded <=2 MiB windows so XNU VA stays minimal. */
                size_t done = 0u;
                while (done < (size_t)seg->file_bytes) {
                    size_t chunk = (size_t)seg->file_bytes - done;
                    if (chunk > (size_t)GAAP_CARVEOUT_CHUNK_BYTES) {
                        chunk = (size_t)GAAP_CARVEOUT_CHUNK_BYTES;
                    }
                    st->hw_writes++;
                    if (ops->carveout_write(ops->cookie, dst_pa + (uint64_t)done,
                                            st->plan.pack + seg->data_offset + done,
                                            chunk) != 0) {
                        gaap_rollback_on_error(ops, st, GAAP_E_CARVEOUT_COPY);
                        return GAAP_E_CARVEOUT_COPY;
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
                    if (chunk > (size_t)GAAP_CARVEOUT_CHUNK_BYTES) {
                        chunk = (size_t)GAAP_CARVEOUT_CHUNK_BYTES;
                    }
                    st->hw_writes++;
                    if (ops->carveout_write(ops->cookie,
                                            dst_pa + (uint64_t)seg->file_bytes + (uint64_t)done,
                                            NULL, chunk) != 0) {
                        gaap_rollback_on_error(ops, st, GAAP_E_CARVEOUT_COPY);
                        return GAAP_E_CARVEOUT_COPY;
                    }
                    done += chunk;
                }
                st->zeroed_bytes += (uint64_t)bss_total;
            }
        }
        ops->barrier(ops->cookie);

        gaap_checkpoint(ops, img == 0u ? "pas36_auth" : "pas1_auth", im->pas_id, im->load_bytes);
        rc = gaap_pas_call(ops, st, GAB_PAS_AUTH, im->pas_id, 0ULL, 0ULL);
        if (rc != GAAP_OK) {
            gaap_rollback_on_error(ops, st, rc);
            return rc;
        }
        st->auth_mask |= (1u << img);
        if (img == 0u) {
            st->pas36_auth = 1u;
        } else {
            st->pas1_auth = 1u;
        }
    }

    /* Step 9: Bounded poll for fresh ADSP SMP2P READY transition on item 443. */
    st->stage = GAAP_STAGE_WAIT_SMP2P;
    if (gat_smp2p_watch_arm(&st->ready_watch) != GAT_OK) {
        gaap_rollback_on_error(ops, st, GAAP_E_SMEM);
        return GAAP_E_SMEM;
    }
    uint32_t ready_ms = cfg->ready_timeout_ms ? cfg->ready_timeout_ms : GAAP_DEFAULT_READY_MS;
    if (ready_ms > GAB_READY_TIMEOUT_MS) {
        ready_ms = GAB_READY_TIMEOUT_MS;
    }
    gaap_checkpoint(ops, "wait_smp2p", ready_ms, 0u);
    for (uint32_t ms = 0u; ; ms++) {
        volatile void *in_ptr = NULL;
        size_t in_bytes = 0u;
        uint32_t s_val = 0u, s_fl = 0u;
        ops->barrier(ops->cookie);
        int sr = gat_smem_get(&st->smem_part, GSPP_SMEM_ADSP_SMP2P_IN, &in_ptr, &in_bytes);
        if (sr == GAT_OK) {
            sr = gat_smp2p_slave(in_ptr, in_bytes, &s_val, &s_fl);
        }
        st->smp2p_state = s_val;
        st->smp2p_flags = s_fl;
        int wr = gat_smp2p_watch_observe(&st->ready_watch, sr, s_val);
        if (wr == GAT_OK) {
            st->smp2p_ready = 1u;
            gaap_checkpoint(ops, "smp2p_ready", s_val, ms);
            break;
        }
        if (wr < 0) {
            st->smp2p_fatal = (uint8_t)((s_val & GAT_SMP2P_FATAL) != 0u);
            gaap_read_crash_reason(st);
            gaap_checkpoint(ops, "smp2p_fatal", s_val, ms);
            gaap_rollback_on_error(ops, st, st->smp2p_fatal ? GAAP_E_ADSP_FATAL : GAAP_E_SMEM);
            return st->last_error;
        }
        if (ms >= ready_ms) {
            gaap_read_crash_reason(st);
            gaap_checkpoint(ops, "smp2p_timeout", s_val, ms);
            gaap_rollback_on_error(ops, st, GAAP_E_SMP2P_TIMEOUT);
            return GAAP_E_SMP2P_TIMEOUT;
        }
        if (ops->delay_ms(ops->cookie, 1u) != 0) {
            gaap_rollback_on_error(ops, st, GAAP_E_SMP2P_TIMEOUT);
            return GAAP_E_SMP2P_TIMEOUT;
        }
    }

    st->running = 1u;

    /* Step 10: Optional bounded GLINK (adsp_apps) + GPR SPF readiness handshake. */
    if (cfg->enable_glink_spf) {
        st->stage = GAAP_STAGE_GLINK_SPF;
        struct gaap_transport_ctx tctx = { ops, st };
        st->transport.ctx = &tctx;
        uint32_t glink_ms = cfg->glink_timeout_ms ? cfg->glink_timeout_ms : GAAP_DEFAULT_GLINK_MS;
        if (glink_ms > 5000u) {
            glink_ms = 5000u;
        }
        gaap_checkpoint(ops, "glink_start", glink_ms, 0u);
        st->spf_token = 1u;
        for (uint32_t ms = 0u; ms < glink_ms; ms++) {
            /* Check fatal on every tick. */
            volatile void *in_ptr = NULL;
            size_t in_bytes = 0u;
            uint32_t s_val = 0u, s_fl = 0u;
            ops->barrier(ops->cookie);
            int sr = gat_smem_get(&st->smem_part, GSPP_SMEM_ADSP_SMP2P_IN, &in_ptr, &in_bytes);
            if (sr == GAT_OK && gat_smp2p_slave(in_ptr, in_bytes, &s_val, &s_fl) == GAT_OK) {
                st->smp2p_state = s_val;
                if ((s_val & GAT_SMP2P_FATAL) != 0u) {
                    st->smp2p_fatal = 1u;
                    gaap_read_crash_reason(st);
                    break;
                }
            }
            if (!st->transport.rx.fifo) {
                volatile void *rx_ptr = NULL;
                size_t rx_bytes = 0u;
                int rr = gat_smem_get(&st->smem_part, GAT_SMEM_RX, &rx_ptr, &rx_bytes);
                if (rr == GAT_OK && gat_attach_rx(&st->transport, rx_ptr, rx_bytes) == GAT_OK) {
                    st->glink_rx_attached = 1u;
                    st->glink_rx_bytes = (rx_bytes <= (size_t)UINT32_MAX) ? (uint32_t)rx_bytes : 0u;
                    gaap_checkpoint(ops, "glink_rx_attached", st->glink_rx_bytes, ms);
                }
            }
            if (gat_start(&st->transport) < 0) {
                break;
            }
            int pr = gat_poll(&st->transport, 32u);
            if (pr < 0) {
                break;
            }
            if (gat_channel_ready(&st->transport)) {
                st->glink_channel_ready = 1u;
                if (!st->spf_sent) {
                    if (gat_spf_query(&st->transport, st->spf_token) == GAT_OK) {
                        st->spf_sent = 1u;
                        gaap_checkpoint(ops, "spf_query_sent", st->spf_token, ms);
                    }
                }
            }
            if (st->spf_sent && st->transport.spf_received) {
                st->spf_status = st->transport.spf_status;
                st->spf_error = st->transport.spf_error;
                st->spf_ready = (uint8_t)(st->transport.spf_ready != 0u);
                gaap_checkpoint(ops, "spf_reply", st->spf_status, st->spf_error);
                break;
            }
            if (ops->delay_ms(ops->cookie, 1u) != 0) {
                break;
            }
        }
        st->transport.ctx = NULL;
    }

    st->stage = GAAP_STAGE_RUNNING;
    st->last_error = GAAP_OK;
    gaap_checkpoint(ops, "running", (uint32_t)st->smp2p_ready, (uint32_t)st->spf_ready);
    return GAAP_OK;
}

/* Cleanly shut down running ADSP (PAS 1 then PAS 36), turn AOP off, release meta. */
static inline int gaap_stop(const struct gaap_ops *ops, struct gaap_state *st)
{
    if (!st || !gaap_ops_valid(ops)) {
        return GAAP_E_ARG;
    }
    if (st->quarantined) {
        return GAAP_E_QUARANTINED;
    }
    if (!st->running && st->auth_mask == 0u) {
        return GAAP_E_STATE;
    }
    st->stage = GAAP_STAGE_STOPPING;
    for (unsigned i = GAB_IMAGES; i > 0u; i--) {
        unsigned idx = i - 1u;
        uint32_t pas_id = (idx == 1u) ? GAAP_PAS_ADSP : GAAP_PAS_DTB;
        if ((st->auth_mask & (1u << idx)) != 0u) {
            gaap_checkpoint(ops, idx == 1u ? "pas1_shutdown" : "pas36_shutdown", pas_id, 0u);
            int rc = gaap_pas_call(ops, st, GAB_PAS_SHUTDOWN, pas_id, 0ULL, 0ULL);
            if (rc != GAAP_OK) {
                st->quarantined = 1u;
                st->last_error = rc;
                st->stage = GAAP_STAGE_QUARANTINED;
                return rc;
            }
            st->auth_mask &= ~(1u << idx);
            st->init_mask &= ~(1u << idx);
            if (idx == 1u) {
                st->pas1_auth = 0u;
            } else {
                st->pas36_auth = 0u;
            }
        }
    }
    if (st->aop_voted_on && ops->aop_load_state) {
        (void)ops->aop_load_state(ops->cookie, 0u);
        st->aop_voted_on = 0u;
    }
    st->running = 0u;
    st->smp2p_ready = 0u;
    st->glink_channel_ready = 0u;
    st->spf_ready = 0u;
    gaap_release_meta(ops, st);
    gaap_unmap_smem(ops, st);
    st->stage = GAAP_STAGE_IDLE;
    st->last_error = GAAP_OK;
    return GAAP_OK;
}

/* ---- Freestanding status formatters (zero <stdio.h>, zero FP, zero heap) ---- */
static inline const char *gaap_stage_name(uint32_t stage)
{
    switch (stage) {
    case GAAP_STAGE_IDLE:           return "idle";
    case GAAP_STAGE_VALIDATE_PACK:  return "validate-pack";
    case GAAP_STAGE_CHECK_MAP:      return "check-map";
    case GAAP_STAGE_SCM_PROBE:      return "scm-probe";
    case GAAP_STAGE_SMEM_PREFLIGHT: return "smem-preflight";
    case GAAP_STAGE_ALLOC_META:     return "alloc-meta";
    case GAAP_STAGE_AOP_QMP:        return "aop-qmp";
    case GAAP_STAGE_SMEM_PREPARE:   return "smem-prepare";
    case GAAP_STAGE_PAS36_DTB:      return "pas36-dtb";
    case GAAP_STAGE_PAS1_ADSP:      return "pas1-adsp";
    case GAAP_STAGE_WAIT_SMP2P:     return "wait-smp2p";
    case GAAP_STAGE_GLINK_SPF:      return "glink-spf";
    case GAAP_STAGE_RUNNING:        return "running";
    case GAAP_STAGE_STOPPING:       return "stopping";
    case GAAP_STAGE_ROLLED_BACK:    return "rolled-back";
    case GAAP_STAGE_QUARANTINED:    return "quarantined";
    default:                        return "unknown";
    }
}

static inline size_t giulia_audio_adsp_format_status(
    const struct gaap_state *st, const struct gaap_ro_snapshot *ro,
    char *buf, size_t cap)
{
    struct gspp_fmt f = { buf, cap, 0u };
    if (!buf || cap == 0u) {
        return 0u;
    }
    gspp_fmt_puts(&f, "GIULIA AUDIO ADSP: stage=");
    gspp_fmt_puts(&f, st ? gaap_stage_name(st->stage) : "idle");
    gspp_fmt_puts(&f, " rc=");
    gspp_fmt_i32(&f, st ? st->last_error : 0);
    gspp_fmt_puts(&f, " opt_in=");
    gspp_fmt_u64(&f, ro ? ro->adsp_opt_in : 0u);
    gspp_fmt_puts(&f, " debug=");
    gspp_fmt_u64(&f, ro ? ro->debug_enabled : 0u);
    gspp_fmt_puts(&f, " fw_ok=");
    gspp_fmt_u64(&f, ro ? ro->pack_verified : 0u);
    gspp_fmt_puts(&f, " disjoint=");
    gspp_fmt_u64(&f, ro ? ro->carveout_disjoint : 0u);
    gspp_fmt_puts(&f, " smem_p=");
    gspp_fmt_u64(&f, ro ? ro->smem_ipc.adsp.part_found : 0u);
    gspp_fmt_puts(&f, " pas36=");
    gspp_fmt_u64(&f, st ? st->pas36_auth : 0u);
    gspp_fmt_puts(&f, " pas1=");
    gspp_fmt_u64(&f, st ? st->pas1_auth : 0u);
    gspp_fmt_puts(&f, " smp2p=");
    gspp_fmt_u64(&f, st ? st->smp2p_ready : 0u);
    gspp_fmt_puts(&f, " glink=");
    gspp_fmt_u64(&f, st ? st->glink_channel_ready : 0u);
    gspp_fmt_puts(&f, " spf=");
    gspp_fmt_u64(&f, st ? st->spf_ready : 0u);
    gspp_fmt_puts(&f, " rb=");
    gspp_fmt_u64(&f, st ? st->rollback_ok : 0u);
    gspp_fmt_puts(&f, " quar=");
    gspp_fmt_u64(&f, st ? st->quarantined : 0u);
    gspp_fmt_puts(&f, " writes=");
    gspp_fmt_u64(&f, st ? st->hw_writes : 0ULL);
    return gspp_fmt_finish(&f);
}

static inline size_t giulia_audio_adsp_format_detail(
    const struct gaap_state *st, const struct gaap_ro_snapshot *ro,
    char *buf, size_t cap)
{
    struct gspp_fmt f = { buf, cap, 0u };
    if (!buf || cap == 0u) {
        return 0u;
    }
    gspp_fmt_puts(&f, "GIULIA AUDIO ADSP DETAIL: pack=");
    gspp_fmt_u64(&f, ro ? ro->pack_bytes : 0u);
    gspp_fmt_puts(&f, " segs=");
    gspp_fmt_u64(&f, ro ? ro->segment_count : 0u);
    gspp_fmt_puts(&f, " dtb=");
    gspp_fmt_hex64(&f, ro ? ro->dtb_load_bytes : 0u);
    gspp_fmt_puts(&f, " adsp=");
    gspp_fmt_hex64(&f, ro ? ro->adsp_load_bytes : 0u);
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
    gspp_fmt_puts(&f, " smp2p_raw=");
    gspp_fmt_hex64(&f, st ? st->smp2p_state : (ro ? ro->smem_ipc.adsp.smp2p_in_state : 0u));
    gspp_fmt_puts(&f, " rx_b=");
    gspp_fmt_u64(&f, st ? st->glink_rx_bytes : (ro ? ro->smem_ipc.adsp.glink_rx_bytes : 0u));
    gspp_fmt_puts(&f, " spf_st=");
    gspp_fmt_u64(&f, st ? st->spf_status : 0u);
    if (st && st->crash_msg_present) {
        gspp_fmt_puts(&f, " crash=");
        gspp_fmt_puts(&f, st->crash_msg);
    }
    return gspp_fmt_finish(&f);
}

#endif /* GIULIA_AUDIO_ADSP_PAS_H */
