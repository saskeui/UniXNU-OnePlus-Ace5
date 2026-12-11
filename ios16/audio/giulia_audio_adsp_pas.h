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
#include "giulia_audio_spf_playback.h"
#include "giulia_audio_stream.h"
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
#define GAAP_DEFAULT_GLINK_MS       3000u
#define GAAP_SMC_INTERRUPT_RESUMES  4096u
#define GAAP_SMP2P_STOP_TIMEOUT_MS  1000u
#define GAAP_SPF_RETRY_INTERVAL_MS  50u
#define GAAP_SPF_INFLIGHT_TIMEOUT_MS 200u
#define GAAP_SPF_HANDSHAKE_MAX_MS   10000u
#define GAAP_GPR_CMD_TIMEOUT_MS     1500u
#define GAAP_TONE_DMA_SLOTS         4u
#define GAAP_TONE_DMA_SLOT_STRIDE   4096u
#define GAAP_TONE_DMA_BYTES         (GAAP_TONE_DMA_SLOTS * GAAP_TONE_DMA_SLOT_STRIDE)
#define GAAP_TONE_PERIOD_BYTES      (GSPF_TONE_PERIOD_FRAMES * 4u)
#define GAAP_TONE_TOTAL_FRAMES      GSPF_TONE_1500MS_FRAMES
#define GAAP_TONE_CLIENT_PORT       GSPF_CLIENT_PORT_MIN
#define GAAP_TONE_AMP_GAIN_PCT      20u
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
    GAAP_E_STATE             = -19,
    GAAP_E_SPF_NOT_READY     = -20,
    GAAP_E_DMA_ALLOC         = -21,
    GAAP_E_GPR_TIMEOUT       = -22,
    GAAP_E_GPR_REMOTE        = -23,
    GAAP_E_AMP               = -24
};

enum gaap_tone_step {
    GAAP_TONE_STEP_NONE       = 0u,
    GAAP_TONE_STEP_GATE       = 1u,
    GAAP_TONE_STEP_SPF        = 2u,
    GAAP_TONE_STEP_DMA_ALLOC  = 3u,
    GAAP_TONE_STEP_SHMEM_MAP  = 4u,
    GAAP_TONE_STEP_GRAPH_OPEN = 5u,
    GAAP_TONE_STEP_SET_CFG    = 6u,
    GAAP_TONE_STEP_MEDIA_FMT  = 7u,
    GAAP_TONE_STEP_PREPARE    = 8u,
    GAAP_TONE_STEP_START      = 9u,
    GAAP_TONE_STEP_AMP_OPEN   = 10u,
    GAAP_TONE_STEP_AMP_ENABLE = 11u,
    GAAP_TONE_STEP_STREAM     = 12u,
    GAAP_TONE_STEP_TEARDOWN   = 13u,
    GAAP_TONE_STEP_PRM_CLK    = 14u,
    GAAP_TONE_STEP_I2S_PINS   = 15u,
    GAAP_TONE_STEP_SMMU       = 16u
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
    uint32_t glink_rx_pkts;
    uint32_t glink_remote_intents;
    int32_t glink_last_err;
    uint32_t spf_queries_sent;
    uint32_t last_gpr_opcode;
    uint32_t last_gpr_len;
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
    uint8_t smp2p_stop_sent;
    uint8_t smp2p_stop_acked;
    uint8_t tone_dma_pinned;
    uint8_t tone_amp_muted;
    uint8_t tone_active;
    uint8_t _flag_pad[3];
    char crash_msg[GAAP_CRASH_MSG_BYTES];
};

struct gaap_spf_report {
    int32_t rc;
    int32_t transport_err;
    uint32_t spf_status;
    uint32_t spf_error;
    uint32_t queries_sent;
    uint32_t rx_bytes;
    uint32_t rx_pkts;
    uint32_t remote_intents;
    uint32_t tx_head;
    uint32_t tx_tail;
    uint32_t rx_head;
    uint32_t rx_tail;
    uint32_t last_gpr_opcode;
    uint32_t elapsed_ms;
    uint32_t rx_frames;
    uint32_t rx_cmd_mask;
    uint32_t last_rx_cmd;
    uint32_t last_rx_cid;
    uint32_t last_rx_p2;
    uint32_t max_intent_bytes;
    uint32_t rx_data_cmds;
    uint32_t open_ch_count;
    uint32_t last_rx_data_len;
    uint32_t rcid;
    uint32_t last_rx_hdr[8];
    uint8_t rx_attached;
    uint8_t glink_ready;
    uint8_t spf_ready;
    uint8_t smp2p_fatal;
    uint8_t version_ack;
    uint8_t open_ack;
    uint8_t remote_open;
    uint8_t local_intent;
    char ch_names[GAT_CH_NAMES_BYTES];
};

struct gaap_tone_ops {
    void *cookie;
    int (*dma_alloc)(void *cookie, size_t bytes, uint8_t **cpu_va_out, uint64_t *pa_out);
    void (*dma_free)(void *cookie);
    int (*dma_clean)(void *cookie, const void *cpu_va, size_t bytes);
    int (*amp_open)(void *cookie);
    int (*amp_close)(void *cookie);
    /* Optional Secondary MI2S TLMM pinmux (GPIO 121..124 func 1 active / restore). */
    int (*i2s_pins_set)(void *cookie, unsigned active);
    /* Optional SM8650 apps_smmu@0x15000000 Stage-1 mapper for ADSP PCM DMA. */
    int (*smmu_map)(void *cookie, uint64_t dma_pa, size_t bytes,
                    uint64_t *dsp_addr_out, uint32_t *cb_out, uint32_t *slots_out);
    int (*smmu_unmap)(void *cookie, uint32_t *fsr_out, uint64_t *far_out);
    struct gspf_amp_io amp_io;
    const struct gspf_amp_program *amp_prog;
    uint32_t duration_frames;
    uint32_t freq_hz;
    uint16_t peak_amp;
    uint16_t amp_gain_pct;
    uint8_t channel_mask;
    uint8_t _pad[3];
};

struct gaap_tone_report {
    int32_t rc;
    int32_t amp_rc;
    int32_t teardown_rc;
    int32_t transport_err;
    uint32_t failed_step;
    uint32_t remote_status;
    uint32_t mem_map_handle;
    uint32_t frames_rendered;
    uint32_t bufs_submitted;
    uint32_t bufs_completed;
    uint32_t freq_hz;
    uint32_t elapsed_ms;
    uint32_t peak_abs;
    uint32_t rx_data_cmds;
    uint32_t unmatched_pkts;
    uint32_t accepted_evts;
    uint32_t tx_head;
    uint32_t tx_tail;
    uint32_t rx_head;
    uint32_t rx_tail;
    uint32_t rx_cmd_mask;
    uint32_t last_rx_data_len;
    uint32_t last_rx_hdr[8];
    uint32_t smmu_fsr;
    uint32_t smmu_slots;
    uint16_t amp_id[GSPF_AMP_CHANNELS];
    uint16_t amp_fault_before[GSPF_AMP_CHANNELS];
    uint16_t amp_fault_after[GSPF_AMP_CHANNELS];
    uint8_t spf_ready;
    uint8_t graph_opened;
    uint8_t graph_started;
    uint8_t graph_closed;
    uint8_t shmem_mapped;
    uint8_t shmem_unmapped;
    uint8_t dma_pinned;
    uint8_t amp_enabled;
    uint8_t amp_muted;
    uint8_t amp_hard_reset_mask;
    uint8_t amp_session_closed;
    uint8_t amp_gain_pct;
    uint8_t prm_clk_on;
    uint8_t i2s_pins_on;
    uint8_t local_intent;
    uint8_t _rep_pad;
    uint8_t smmu_mapped;
    uint8_t smmu_cb;
    uint8_t smmu_restored;
    uint8_t _smmu_pad;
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

/* Explicit volatile byte zeroing for WriteCombine Normal-NC DMA memory so
 * Clang -O2 never emits memset/bzero/DC ZVA (which faults on Normal-NC). */
static inline void gaap_wc_zero(volatile void *ptr, size_t bytes)
{
    volatile uint8_t *p = (volatile uint8_t *)ptr;
    size_t i;
    for (i = 0u; i < bytes; i++) {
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
    unsigned busy = 0u;
    unsigned interrupted = 0u;
    uint64_t function_next = (uint64_t)fn;
    uint64_t cookie = 0ULL;
    const struct ggs_regs original = { { (uint64_t)fn, (uint64_t)info, a0, a1, a2, 0ULL, 0ULL, 0ULL } };

    if (st->scm.quarantined) {
        st->quarantined = 1u;
        return GAAP_E_QUARANTINED;
    }
    /* PAS_AUTH_AND_RESET / PAS_SHUTDOWN on SM8650 (82.5 MiB ADSP carveout) can
     * be preempted by EL1 IRQs >32 times (observed live at smc=74 / 32 resumes).
     * Resume QCOM_SCM_INTERRUPTED (x0==1) up to GAAP_SMC_INTERRUPT_RESUMES while
     * preserving immediate WAITQ (x0==2||3) quarantine and BUSY (-12) retries.
     */
    for (;;) {
        struct ggs_regs regs = original;
        uint64_t status;
        int transport;

        regs.x[0] = function_next;
        regs.x[6] = cookie;
        st->scm.last_input = regs;
        ++st->scm.calls;
        transport = ops->smc_call(ops->cookie, &regs);
        st->scm.last_output = regs;
        st->last_smc_x0 = regs.x[0];
        st->last_smc_x1 = regs.x[1];
        if (transport != 0) {
            st->scm.quarantined = 1u;
            st->quarantined = 1u;
            return GAAP_E_QUARANTINED;
        }
        status = regs.x[0];
        if (status == 0ULL) {
            if (require_x1_zero && st->last_smc_x1 != 0ULL) {
                return GAAP_E_SCM_SECURE;
            }
            return GAAP_OK;
        }
        if (status == 1ULL) {
            if (interrupted++ == GAAP_SMC_INTERRUPT_RESUMES) {
                st->scm.quarantined = 1u;
                st->quarantined = 1u;
                return GAAP_E_QUARANTINED;
            }
            ++st->scm.interrupt_resumes;
            function_next = 1ULL;
            cookie = regs.x[6];
            continue;
        }
        if (status == 2ULL || status == 3ULL) {
            st->scm.quarantined = 1u;
            st->quarantined = 1u;
            return GAAP_E_QUARANTINED;
        }
        if (status == (uint64_t)(int64_t)-12 || status == UINT64_C(0xfffffff4)) {
            if (busy++ == GGS_BUSY_RETRIES) {
                st->scm.quarantined = 1u;
                st->quarantined = 1u;
                return GAAP_E_QUARANTINED;
            }
            ++st->scm.busy_retries;
            if (ops->delay_ms(ops->cookie, GGS_BUSY_DELAY_MS) != 0) {
                st->scm.quarantined = 1u;
                st->quarantined = 1u;
                return GAAP_E_QUARANTINED;
            }
            function_next = original.x[0];
            cookie = 0ULL;
            continue;
        }
        return GAAP_E_SCM_SECURE;
    }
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

struct gaap_tone_rx_ctx {
    struct gspf_playback_fsm *fsm;
    const struct gaap_ops *ops;
    uint64_t last_done_pa;
    uint32_t client_port;
    uint32_t wait_kind; /* 0=none, 1=shmem_map, 2=fsm_basic, 3=direct_basic, 4=prm_rsp */
    uint32_t wait_src_port;
    uint32_t wait_token;
    uint32_t wait_opcode;
    uint32_t wait_prm_rsp_op;
    uint32_t wait_prm_pid;
    uint32_t shmem_handle;
    uint32_t remote_status;
    uint32_t done_count;
    uint32_t done_errors;
    uint32_t accepted_evts;
    uint32_t unmatched_pkts;
    uint32_t last_unm_len;
    uint32_t last_unm_hdr[8];
    uint32_t slot_tokens[GAAP_TONE_DMA_SLOTS];
    uint8_t slot_busy[GAAP_TONE_DMA_SLOTS];
    uint8_t got_reply;
    uint8_t reply_ok;
    uint8_t _pad[2];
};

struct gaap_transport_ctx {
    const struct gaap_ops *ops;
    struct gaap_state *st;
    struct gaap_tone_rx_ctx *tone_rx;
};

static inline void gaap_tone_record_unmatched(struct gaap_tone_rx_ctx *rx,
    const uint8_t *pkt, size_t len)
{
    unsigned w, k;
    rx->unmatched_pkts++;
    rx->last_unm_len = (len <= (size_t)UINT32_MAX) ? (uint32_t)len : 0u;
    for (w = 0u; w < 8u; w++) {
        uint32_t v = 0u;
        for (k = 0u; k < 4u; k++) {
            size_t idx = (size_t)w * 4u + (size_t)k;
            if (idx < len) {
                v |= ((uint32_t)pkt[idx]) << (8u * k);
            }
        }
        rx->last_unm_hdr[w] = v;
    }
    if (rx->ops && rx->unmatched_pkts <= 4u) {
        gaap_checkpoint(rx->ops, "tone_rx_unmatched", rx->last_unm_hdr[5], rx->last_unm_hdr[0]);
    }
}

static inline void gaap_tone_on_gpr_packet(struct gaap_tone_rx_ctx *rx,
    const uint8_t *pkt, size_t len)
{
    uint32_t status = 0u;
    uint32_t handle = 0u;
    unsigned slot;

    if (!rx || !pkt || len < GSPF_GPR_HDR_BYTES) {
        return;
    }
    /* Ignore optional GPR_IBASIC_EVT_ACCEPTED (0x02001006) without aborting wait. */
    if (rx->wait_kind != 0u && !rx->got_reply &&
        gspf_parse_basic_evt_accepted(pkt, len, rx->wait_src_port, rx->client_port,
                                      rx->wait_token, rx->wait_opcode) == GSPF_OK) {
        rx->accepted_evts++;
        return;
    }
    if (rx->wait_kind == 1u && !rx->got_reply) {
        int r = gspf_parse_shmem_map_rsp(pkt, len, rx->client_port, rx->wait_token, &handle);
        if (r == GSPF_OK) {
            rx->shmem_handle = handle;
            rx->remote_status = 0u;
            rx->got_reply = 1u;
            rx->reply_ok = 1u;
            return;
        }
        if (r == GSPF_EREMOTE) {
            rx->remote_status = 1u;
            rx->got_reply = 1u;
            rx->reply_ok = 0u;
            return;
        }
        r = gspf_parse_basic_rsp(pkt, len, GSPF_APM_PORT, rx->client_port,
                                 rx->wait_token, GSPF_OP_SHMEM_MAP, &status);
        if (r != GSPF_EINVAL) {
            rx->remote_status = status;
            rx->got_reply = 1u;
            rx->reply_ok = (r == GSPF_OK) ? 1u : 0u;
            return;
        }
    } else if (rx->wait_kind == 2u && !rx->got_reply && rx->fsm) {
        int r = gspf_fsm_on_basic_rsp(rx->fsm, pkt, len);
        if (r != GSPF_EINVAL) {
            rx->remote_status = rx->fsm->remote_status;
            rx->got_reply = 1u;
            rx->reply_ok = (r == GSPF_OK) ? 1u : 0u;
            return;
        }
    } else if (rx->wait_kind == 3u && !rx->got_reply) {
        int r = gspf_parse_basic_rsp(pkt, len, rx->wait_src_port, rx->client_port,
                                     rx->wait_token, rx->wait_opcode, &status);
        if (r != GSPF_EINVAL) {
            rx->remote_status = status;
            rx->got_reply = 1u;
            rx->reply_ok = (r == GSPF_OK) ? 1u : 0u;
            return;
        }
    } else if (rx->wait_kind == 4u && !rx->got_reply) {
        int r = gspf_parse_prm_rsp(pkt, len, rx->client_port, rx->wait_token,
                                   rx->wait_opcode, rx->wait_prm_rsp_op,
                                   rx->wait_prm_pid, &status);
        if (r != GSPF_EINVAL) {
            rx->remote_status = status;
            rx->got_reply = 1u;
            rx->reply_ok = (r == GSPF_OK) ? 1u : 0u;
            return;
        }
    }
    if (rx->fsm && len >= GSPF_PKT_WR_DONE_V2_BYTES) {
        for (slot = 0u; slot < GAAP_TONE_DMA_SLOTS; slot++) {
            uint64_t done_pa = 0ULL;
            int r;
            if (!rx->slot_busy[slot]) {
                continue;
            }
            r = gspf_fsm_on_wr_done_v2(rx->fsm, pkt, len, rx->slot_tokens[slot], &done_pa);
            if (r != GSPF_EINVAL) {
                rx->slot_busy[slot] = 0u;
                rx->slot_tokens[slot] = 0u;
                rx->last_done_pa = done_pa;
                rx->done_count++;
                if (r != GSPF_OK) {
                    rx->done_errors++;
                    rx->remote_status = rx->fsm->remote_status;
                }
                return;
            }
        }
    }
    gaap_tone_record_unmatched(rx, pkt, len);
}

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

static inline void gaap_t_packet(void *cookie, const uint8_t *pkt, size_t len)
{
    struct gaap_transport_ctx *c = (struct gaap_transport_ctx *)cookie;
    if (!c || !c->st || !pkt) {
        return;
    }
    c->st->glink_rx_pkts++;
    c->st->last_gpr_len = (len <= (size_t)UINT32_MAX) ? (uint32_t)len : 0u;
    if (len >= GSPF_GPR_HDR_BYTES) {
        c->st->last_gpr_opcode = gspf_le32(pkt + 20u);
    }
    if (c->tone_rx) {
        gaap_tone_on_gpr_packet(c->tone_rx, pkt, len);
    }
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

static inline int gaap_check_smp2p_fatal(const struct gaap_ops *ops, struct gaap_state *st)
{
    volatile void *in_ptr = NULL;
    size_t in_bytes = 0u;
    uint32_t s_val = 0u;
    uint32_t s_fl = 0u;
    int sr;

    ops->barrier(ops->cookie);
    sr = gat_smem_get(&st->smem_part, GSPP_SMEM_ADSP_SMP2P_IN, &in_ptr, &in_bytes);
    if (sr == GAT_OK && gat_smp2p_slave(in_ptr, in_bytes, &s_val, &s_fl) == GAT_OK) {
        st->smp2p_state = s_val;
        st->smp2p_flags = s_fl;
        if ((s_val & GAT_SMP2P_FATAL) != 0u) {
            st->smp2p_fatal = 1u;
            gaap_read_crash_reason(st);
            return 1;
        }
    }
    return 0;
}

static inline uint32_t gaap_count_remote_intents(const struct gat_transport *t)
{
    uint32_t count = 0u;
    unsigned i;
    if (!t) {
        return 0u;
    }
    for (i = 0u; i < GAT_INTENTS_MAX; i++) {
        if (t->remote[i].used) {
            count++;
        }
    }
    return count;
}

/* Bounded GLINK (`adsp_apps`) + GPR `APM_CMD_GET_SPF_STATE` handshake.
 * Retries every GAAP_SPF_RETRY_INTERVAL_MS (50 ms) if ADSP replies status==0
 * (SPF still initializing), and captures full GLINK ring/intent diagnostics.
 */
static inline int gaap_spf_handshake(const struct gaap_ops *ops,
    struct gaap_state *st, uint32_t timeout_ms, struct gaap_spf_report *rep_out)
{
    struct gaap_spf_report rep;
    struct gaap_transport_ctx tctx;
    uint32_t limit_ms;
    uint32_t ms = 0u;
    uint32_t retry_wait = 0u;
    uint32_t inflight_ms = 0u;
    uint32_t next_token;
    uint32_t queries_here = 0u;
    int query_in_flight = 0;
    int rc = GAAP_E_SPF_NOT_READY;
    unsigned wi;

    gaap_zero(&rep, sizeof(rep));
    if (!ops || !gaap_ops_valid(ops) || !st) {
        rep.rc = GAAP_E_ARG;
        if (rep_out) {
            *rep_out = rep;
        }
        return GAAP_E_ARG;
    }
    if (st->quarantined) {
        rep.rc = GAAP_E_QUARANTINED;
        if (rep_out) {
            *rep_out = rep;
        }
        return GAAP_E_QUARANTINED;
    }
    if (!st->running || !st->smem_mapped || !st->smem_prepared) {
        rep.rc = GAAP_E_STATE;
        if (rep_out) {
            *rep_out = rep;
        }
        return GAAP_E_STATE;
    }

    limit_ms = timeout_ms ? timeout_ms : GAAP_DEFAULT_GLINK_MS;
    if (limit_ms > GAAP_SPF_HANDSHAKE_MAX_MS) {
        limit_ms = GAAP_SPF_HANDSHAKE_MAX_MS;
    }
    next_token = (st->spf_token == 0u || st->spf_token == 0xffffffffu) ? 1u : (st->spf_token + 1u);

    tctx.ops = ops;
    tctx.st = st;
    tctx.tone_rx = NULL;
    st->transport.ops.packet = gaap_t_packet;
    st->transport.ctx = &tctx;

    /* Always clear any stale unanswered query from an earlier handshake so
     * follow-up audio.adsp.spf / audio.adsp.tone calls always transmit fresh queries. */
    gat_spf_cancel(&st->transport);

    gaap_checkpoint(ops, "glink_start", limit_ms, next_token);
    for (ms = 0u; ms < limit_ms; ms++) {
        int pr;
        if (gaap_check_smp2p_fatal(ops, st)) {
            rc = GAAP_E_ADSP_FATAL;
            break;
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
            st->glink_last_err = st->transport.error;
            rc = GAAP_E_GLINK;
            break;
        }
        pr = gat_poll(&st->transport, 64u);
        if (pr < 0) {
            uint32_t cnt = gaap_count_remote_intents(&st->transport);
            st->glink_last_err = pr;
            gaap_checkpoint(ops, "glink_poll_err", (uint32_t)pr,
                            ((st->transport.last_rx_cmd & 0xffu) << 24) | (cnt & 0xffffffu));
            rc = GAAP_E_GLINK;
            break;
        }
        if (gat_channel_ready(&st->transport)) {
            st->glink_channel_ready = 1u;
            if (!query_in_flight && !st->transport.spf_pending) {
                if (retry_wait > 0u) {
                    retry_wait--;
                } else {
                    int qr = gat_spf_query(&st->transport, next_token);
                    if (qr == GAT_OK) {
                        st->spf_token = next_token;
                        st->spf_sent = 1u;
                        st->spf_queries_sent++;
                        queries_here++;
                        query_in_flight = 1;
                        inflight_ms = 0u;
                        if (queries_here == 1u || (queries_here % 5u) == 0u) {
                            gaap_checkpoint(ops, "spf_query_sent", next_token, ms);
                        }
                    } else if (qr < 0) {
                        st->glink_last_err = qr;
                        rc = GAAP_E_GLINK;
                        break;
                    }
                }
            }
        }
        if (query_in_flight && st->transport.spf_received) {
            query_in_flight = 0;
            inflight_ms = 0u;
            st->spf_status = st->transport.spf_status;
            st->spf_error = st->transport.spf_error;
            st->spf_ready = (uint8_t)(st->transport.spf_ready != 0u);
            gaap_checkpoint(ops, "spf_reply", st->spf_status, st->spf_error);
            if (st->spf_ready) {
                rc = GAAP_OK;
                break;
            }
            if (st->spf_error != 0u) {
                rc = GAAP_E_GPR_REMOTE;
                break;
            }
            /* SPF returned status==0 (not ready yet): retry after 50 ms with new token. */
            gat_spf_cancel(&st->transport);
            next_token = (st->spf_token == 0xffffffffu) ? 1u : (st->spf_token + 1u);
            retry_wait = GAAP_SPF_RETRY_INTERVAL_MS;
        } else if (query_in_flight && inflight_ms >= GAAP_SPF_INFLIGHT_TIMEOUT_MS) {
            /* Unanswered early query (e.g. audio_pd/APM still booting): cancel & retry with next token. */
            gat_spf_cancel(&st->transport);
            query_in_flight = 0;
            inflight_ms = 0u;
            next_token = (st->spf_token == 0xffffffffu) ? 1u : (st->spf_token + 1u);
        }
        if (ops->delay_ms(ops->cookie, 1u) != 0) {
            break;
        }
        if (query_in_flight) {
            inflight_ms++;
        }
    }

    if (query_in_flight) {
        gat_spf_cancel(&st->transport);
    }
    st->glink_remote_intents = gaap_count_remote_intents(&st->transport);
    st->glink_last_err = st->transport.error;
    st->transport.ctx = NULL;

    rep.rc = rc;
    rep.transport_err = st->transport.error;
    rep.spf_status = st->spf_status;
    rep.spf_error = st->spf_error;
    rep.queries_sent = queries_here;
    rep.rx_bytes = st->glink_rx_bytes;
    rep.rx_pkts = st->glink_rx_pkts;
    rep.remote_intents = st->glink_remote_intents;
    rep.tx_head = st->transport.tx.head ? *st->transport.tx.head : 0u;
    rep.tx_tail = st->transport.tx.tail ? *st->transport.tx.tail : 0u;
    rep.rx_head = st->transport.rx.head ? *st->transport.rx.head : 0u;
    rep.rx_tail = st->transport.rx.tail ? *st->transport.rx.tail : 0u;
    rep.last_gpr_opcode = st->last_gpr_opcode;
    rep.elapsed_ms = ms;
    rep.rx_frames = st->transport.rx_frames;
    rep.rx_cmd_mask = st->transport.rx_cmd_mask;
    rep.last_rx_cmd = st->transport.last_rx_cmd;
    rep.last_rx_cid = st->transport.last_rx_cid;
    rep.last_rx_p2 = st->transport.last_rx_p2;
    rep.max_intent_bytes = st->transport.max_intent_bytes;
    rep.rx_data_cmds = st->transport.rx_data_cmds;
    rep.open_ch_count = st->transport.open_ch_count;
    rep.last_rx_data_len = st->transport.last_rx_data_len;
    rep.rcid = (uint32_t)st->transport.rcid;
    for (wi = 0u; wi < 8u; wi++) {
        rep.last_rx_hdr[wi] = st->transport.last_rx_hdr[wi];
    }
    for (wi = 0u; wi < GAT_CH_NAMES_BYTES; wi++) {
        rep.ch_names[wi] = st->transport.ch_names[wi];
    }
    rep.ch_names[GAT_CH_NAMES_BYTES - 1u] = '\0';
    rep.rx_attached = st->glink_rx_attached;
    rep.glink_ready = st->glink_channel_ready;
    rep.spf_ready = st->spf_ready;
    rep.smp2p_fatal = st->smp2p_fatal;
    rep.version_ack = (uint8_t)(st->transport.version_ack != 0u);
    rep.open_ack = (uint8_t)(st->transport.open_ack != 0u);
    rep.remote_open = (uint8_t)(st->transport.remote_open != 0u);
    rep.local_intent = (uint8_t)(st->transport.local_intent != 0u);

    if (rep_out) {
        *rep_out = rep;
    }
    return rc;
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
        struct gaap_transport_ctx tctx = { ops, st, NULL };
        const struct gat_ops tops = { gaap_t_barrier, gaap_t_kick, gaap_t_packet };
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
            st->transport.ctx = NULL;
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
        uint32_t glink_ms = cfg->glink_timeout_ms ? cfg->glink_timeout_ms : GAAP_DEFAULT_GLINK_MS;
        st->stage = GAAP_STAGE_GLINK_SPF;
        (void)gaap_spf_handshake(ops, st, glink_ms, NULL);
    }

    st->stage = GAAP_STAGE_RUNNING;
    st->last_error = GAAP_OK;
    gaap_checkpoint(ops, "running", (uint32_t)st->smp2p_ready, (uint32_t)st->spf_ready);
    return GAAP_OK;
}

/* Bounded GPR send + reply poll helper for audio.adsp.tone.
 * Handles dynamic GLINK_CMD_RX_INTENT_REQ (e.g. 520 B GRAPH_OPEN when ADSP
 * pre-advertises 512 B intents) automatically via gat_send() + gat_poll().
 */
static inline int gaap_gpr_send_and_wait(const struct gaap_ops *ops,
    struct gaap_state *st, struct gaap_tone_rx_ctx *rx,
    const uint8_t *pkt, size_t pkt_len, uint32_t wait_kind,
    uint32_t wait_src_port, uint32_t wait_token, uint32_t wait_opcode,
    uint32_t timeout_ms, uint32_t *elapsed_acc)
{
    uint32_t ms;
    int sent = 0;

    rx->wait_kind = wait_kind;
    rx->wait_src_port = wait_src_port;
    rx->wait_token = wait_token;
    rx->wait_opcode = wait_opcode;
    rx->got_reply = 0u;
    rx->reply_ok = 0u;

    for (ms = 0u; ms <= timeout_ms; ms++) {
        int pr;
        if (gaap_check_smp2p_fatal(ops, st)) {
            rx->wait_kind = 0u;
            if (elapsed_acc) {
                *elapsed_acc += ms;
            }
            return GAAP_E_ADSP_FATAL;
        }
        if (!sent) {
            int sr = gat_send(&st->transport, pkt, pkt_len);
            if (sr == GAT_OK) {
                sent = 1;
            } else if (sr < 0) {
                st->glink_last_err = sr;
                rx->wait_kind = 0u;
                if (elapsed_acc) {
                    *elapsed_acc += ms;
                }
                return GAAP_E_GLINK;
            }
        }
        pr = gat_poll(&st->transport, 64u);
        if (pr < 0) {
            st->glink_last_err = pr;
            rx->wait_kind = 0u;
            if (elapsed_acc) {
                *elapsed_acc += ms;
            }
            return GAAP_E_GLINK;
        }
        if (rx->got_reply) {
            rx->wait_kind = 0u;
            if (elapsed_acc) {
                *elapsed_acc += ms;
            }
            return rx->reply_ok ? GAAP_OK : GAAP_E_GPR_REMOTE;
        }
        if (ms == timeout_ms) {
            break;
        }
        if (ops->delay_ms(ops->cookie, 1u) != 0) {
            break;
        }
    }
    rx->wait_kind = 0u;
    if (elapsed_acc) {
        *elapsed_acc += ms;
    }
    return GAAP_E_GPR_TIMEOUT;
}

/* Bounded opt-in speaker test (`audio.adsp.tone`):
 *   - Requires live running ADSP (auto-runs SPF handshake if !spf_ready).
 *   - Opens AudioReach MI2S-LPAIF-RX-SECONDARY 48 kHz stereo playback graph.
 *   - Configures Dual SIA9177 (0x6c/0x6d, id=0x5890) at strict safe low gain
 *     (<= 30%, boost <= 0x0040 7.0V) with pre-write register snapshot.
 *   - Streams 1.5 s (72,000 frames = 75 x 20 ms buffers) of pure-integer
 *     -24 dBFS 440 Hz tone via GPR DATA_CMD_WR_SH_MEM_EP_DATA_BUFFER_V2.
 *   - UNCONDITIONALLY mutes & restores both SIA9177 amps (active-HIGH GPIO
 *     173/178=1 hard-reset fallback on any mute failure) and stops/closes/
 *     unmaps the SPF graph on EVERY exit path. Pins DMA if unmap fails.
 */
static inline int gaap_play_tone(const struct gaap_ops *ops,
    const struct gaap_tone_ops *tops, struct gaap_state *st,
    struct gaap_tone_report *rep_out)
{
    static const struct gspf_amp_reg_op default_enable_ops[2] = {
        /* Safe OPLUS 7.0V tier-0 boost cap (never 8.0V 0x0080), then minimal enable. */
        { 0xffffu, GSPF_AMP_SAFE_BOOST_MAX, 1000u, GSPF_AMP_REG_BOOST_VOLT, 0u, { 0u, 0u } },
        { 0x0001u, 0x0001u,                 2000u, GSPF_AMP_REG_SYS_CTRL,   1u, { 0u, 0u } }
    };
    static const struct gspf_amp_reg_op default_mute_ops[2] = {
        { 0x0001u, 0x0000u, 1000u, GSPF_AMP_REG_SYS_CTRL, 1u, { 0u, 0u } },
        { 0x0001u, 0x0000u, 1000u, GSPF_AMP_REG_PWR_CFG,  1u, { 0u, 0u } }
    };
    static const struct gspf_amp_program default_amp_prog = {
        default_enable_ops, default_mute_ops, 2u, 2u
    };

    struct gaap_tone_report rep;
    struct gspf_playback_fsm fsm;
    struct gspf_tone_gen tone;
    struct gspf_amp_cfg amp_cfg;
    struct gspf_amp_state amp_st;
    struct gaap_tone_rx_ctx rx;
    struct gaap_transport_ctx tctx;
    uint8_t pkt[GSPF_PKT_OPEN_BYTES];
    size_t pkt_len = 0u;
    uint8_t *dma_cpu = NULL;
    uint64_t dma_pa = 0ULL;
    uint64_t dsp_addr = 0ULL;
    const struct gspf_amp_program *prog;
    uint32_t freq_hz;
    uint32_t dur_frames;
    uint16_t peak_amp;
    uint16_t amp_gain;
    uint8_t ch_mask;
    uint32_t tok = 0u;
    uint32_t stream_deadline_ms;
    uint32_t stream_ms = 0u;
    uint16_t snap_boost[GSPF_AMP_CHANNELS] = { 0u, 0u };
    uint8_t snap_boost_ok[GSPF_AMP_CHANNELS] = { 0u, 0u };
    int dma_allocated = 0;
    int smmu_active = 0;
    int amp_opened = 0;
    int i2s_pins_active = 0;
    int prm_clk_active = 0;
    int transport_bound = 0;
    int buf0_sent_logged = 0;
    int buf0_done_logged = 0;
    int primary_rc = GAAP_OK;
    int td_rc = GAAP_OK;
    unsigned ch;

    gaap_zero(&rep, sizeof(rep));
    gaap_zero(&fsm, sizeof(fsm));
    gaap_zero(&tone, sizeof(tone));
    gaap_zero(&amp_cfg, sizeof(amp_cfg));
    gaap_zero(&amp_st, sizeof(amp_st));
    gaap_zero(&rx, sizeof(rx));

    if (!ops || !gaap_ops_valid(ops) || !tops ||
        !tops->dma_alloc || !tops->dma_free || !tops->dma_clean ||
        !tops->amp_open || !tops->amp_close ||
        ((tops->smmu_map != NULL) != (tops->smmu_unmap != NULL)) ||
        !tops->amp_io.read_reg16 || !tops->amp_io.write_reg16 ||
        !tops->amp_io.set_reset || !st) {
        rep.rc = GAAP_E_ARG;
        rep.failed_step = GAAP_TONE_STEP_GATE;
        if (rep_out) {
            *rep_out = rep;
        }
        return GAAP_E_ARG;
    }
    if (st->quarantined) {
        rep.rc = GAAP_E_QUARANTINED;
        rep.failed_step = GAAP_TONE_STEP_GATE;
        if (rep_out) {
            *rep_out = rep;
        }
        return GAAP_E_QUARANTINED;
    }
    if (!st->running || !st->smem_mapped || !st->smem_prepared ||
        st->tone_active || st->tone_dma_pinned) {
        rep.rc = GAAP_E_STATE;
        rep.failed_step = GAAP_TONE_STEP_GATE;
        if (rep_out) {
            *rep_out = rep;
        }
        return GAAP_E_STATE;
    }

    freq_hz = tops->freq_hz ? tops->freq_hz : GSPF_TONE_DEFAULT_FREQ_HZ;
    dur_frames = tops->duration_frames ? tops->duration_frames : GAAP_TONE_TOTAL_FRAMES;
    peak_amp = tops->peak_amp ? tops->peak_amp : GSPF_TONE_SAFE_MAX_PEAK;
    amp_gain = tops->amp_gain_pct ? tops->amp_gain_pct : GAAP_TONE_AMP_GAIN_PCT;
    ch_mask = tops->channel_mask ? tops->channel_mask : (uint8_t)GSPF_CH_MASK_STEREO;
    prog = tops->amp_prog ? tops->amp_prog : &default_amp_prog;

    if (amp_gain > GSPF_AMP_SAFE_GAIN_CAP_PCT ||
        gspf_tone_init(&tone, freq_hz, peak_amp, dur_frames,
                       GSPF_TONE_DEFAULT_FADE_FRAMES, ch_mask) != GSPF_OK ||
        gspf_fsm_init(&fsm, NULL, NULL, GAAP_TONE_CLIENT_PORT, 0x100u) != GSPF_OK) {
        rep.rc = GAAP_E_ARG;
        rep.failed_step = GAAP_TONE_STEP_GATE;
        if (rep_out) {
            *rep_out = rep;
        }
        return GAAP_E_ARG;
    }
    rep.freq_hz = tone.freq_hz;
    rep.amp_gain_pct = (uint8_t)amp_gain;

    st->tone_active = 1u;

    /* Step 1: Ensure ADSP SPF is ready (auto-run SPF handshake if needed). */
    if (!st->spf_ready) {
        primary_rc = gaap_spf_handshake(ops, st, GAAP_DEFAULT_GLINK_MS, NULL);
        if (primary_rc != GAAP_OK || !st->spf_ready) {
            if (primary_rc == GAAP_OK) {
                primary_rc = GAAP_E_SPF_NOT_READY;
            }
            rep.failed_step = GAAP_TONE_STEP_SPF;
            goto teardown;
        }
    }
    rep.spf_ready = 1u;

    /* Step 2: Allocate 16 KiB contiguous 4 KiB-aligned <36-bit WriteCombine DMA buffer. */
    if (tops->dma_alloc(tops->cookie, GAAP_TONE_DMA_BYTES, &dma_cpu, &dma_pa) != 0 ||
        !dma_cpu || !dma_pa || (dma_pa & 4095ULL) != 0ULL ||
        dma_pa >= GAAP_META_PA_LIMIT ||
        (uint64_t)GAAP_TONE_DMA_BYTES > GAAP_META_PA_LIMIT - dma_pa ||
        gaap_span_hits_adsp_or_smem(dma_pa, (uint64_t)GAAP_TONE_DMA_BYTES)) {
        if (dma_cpu) {
            tops->dma_free(tops->cookie);
        }
        primary_rc = GAAP_E_DMA_ALLOC;
        rep.failed_step = GAAP_TONE_STEP_DMA_ALLOC;
        goto teardown;
    }
    dma_allocated = 1;
    gaap_wc_zero(dma_cpu, GAAP_TONE_DMA_BYTES);
    if (tops->dma_clean(tops->cookie, dma_cpu, GAAP_TONE_DMA_BYTES) != 0) {
        primary_rc = GAAP_E_DMA_ALLOC;
        rep.failed_step = GAAP_TONE_STEP_DMA_ALLOC;
        goto teardown;
    }
    gaap_checkpoint(ops, "tone_dma_ok", (uint32_t)(dma_pa >> 32), (uint32_t)(dma_pa & 0xffffffffULL));

    /* Step 2b: Map PCM DMA pool through apps_smmu@0x15000000 (SID 0x1001/0x80 & 0x1061/0x0)
     * so ADSP fetches via Stage-1 IOVA (dsp_addr = (1ULL << 32) | 0x10000000) instead of raw PA.
     */
    dsp_addr = dma_pa;
    if (tops->smmu_map) {
        uint32_t smmu_cb = 0u;
        uint32_t smmu_slots = 0u;
        if (tops->smmu_map(tops->cookie, dma_pa, GAAP_TONE_DMA_BYTES,
                           &dsp_addr, &smmu_cb, &smmu_slots) != 0) {
            primary_rc = GAAP_E_DMA_ALLOC;
            rep.failed_step = GAAP_TONE_STEP_SMMU;
            goto teardown;
        }
        smmu_active = 1;
        rep.smmu_mapped = 1u;
        rep.smmu_cb = (uint8_t)smmu_cb;
        rep.smmu_slots = smmu_slots;
        if (!dsp_addr || (dsp_addr & 4095ULL) != 0ULL ||
            dsp_addr >= GAAP_META_PA_LIMIT ||
            (uint64_t)GAAP_TONE_DMA_BYTES > GAAP_META_PA_LIMIT - dsp_addr) {
            primary_rc = GAAP_E_DMA_ALLOC;
            rep.failed_step = GAAP_TONE_STEP_SMMU;
            goto teardown;
        }
        gaap_checkpoint(ops, "tone_smmu_ok",
                        ((smmu_cb & 0xffu) << 16) | (uint32_t)(dsp_addr >> 32),
                        smmu_slots);
    }

    /* Bind GPR response router onto live GLINK transport. */
    rx.fsm = &fsm;
    rx.ops = ops;
    rx.client_port = GAAP_TONE_CLIENT_PORT;
    tctx.ops = ops;
    tctx.st = st;
    tctx.tone_rx = &rx;
    st->transport.ops.packet = gaap_t_packet;
    st->transport.ctx = &tctx;
    transport_bound = 1;

    /* Step 3: APM_CMD_SHARED_MEM_MAP_REGIONS (property_flag=0 regular PCM pool via SMMU IOVA). */
    if (gspf_fsm_alloc_token(&fsm, &tok) != GSPF_OK ||
        gspf_build_shmem_map(pkt, sizeof(pkt), dsp_addr, GAAP_TONE_DMA_BYTES, 0u,
                             fsm.src_port, tok, &pkt_len) != GSPF_OK) {
        primary_rc = GAAP_E_ARG;
        rep.failed_step = GAAP_TONE_STEP_SHMEM_MAP;
        goto teardown;
    }
    gaap_checkpoint(ops, "tone_shmem_map", (uint32_t)(dsp_addr & 0xffffffffULL), GAAP_TONE_DMA_BYTES);
    primary_rc = gaap_gpr_send_and_wait(ops, st, &rx, pkt, pkt_len, 1u,
                                        GSPF_APM_PORT, tok, GSPF_OP_SHMEM_MAP,
                                        GAAP_GPR_CMD_TIMEOUT_MS, &rep.elapsed_ms);
    if (primary_rc != GAAP_OK || rx.shmem_handle == 0u) {
        if (primary_rc == GAAP_OK) {
            primary_rc = GAAP_E_GPR_REMOTE;
        }
        rep.remote_status = rx.remote_status;
        rep.failed_step = GAAP_TONE_STEP_SHMEM_MAP;
        goto teardown;
    }
    fsm.mem_map_handle = rx.shmem_handle;
    rep.mem_map_handle = rx.shmem_handle;
    rep.shmem_mapped = 1u;
    gaap_checkpoint(ops, "tone_shmem_mapped", rx.shmem_handle, GAAP_TONE_DMA_BYTES);

    /* Step 4: APM_CMD_GRAPH_OPEN (520 B: WR_SH_MEM_EP -> PCM_CONVERTER -> I2S_SINK). */
    if (gspf_fsm_begin_open(&fsm, pkt, sizeof(pkt), &pkt_len) != GSPF_OK) {
        primary_rc = GAAP_E_STATE;
        rep.failed_step = GAAP_TONE_STEP_GRAPH_OPEN;
        goto teardown;
    }
    gaap_checkpoint(ops, "tone_graph_open", (uint32_t)pkt_len, fsm.pending_token);
    primary_rc = gaap_gpr_send_and_wait(ops, st, &rx, pkt, pkt_len, 2u,
                                        GSPF_APM_PORT, fsm.pending_token, GSPF_OP_GRAPH_OPEN,
                                        GAAP_GPR_CMD_TIMEOUT_MS, &rep.elapsed_ms);
    if (primary_rc != GAAP_OK) {
        rep.remote_status = rx.remote_status;
        rep.failed_step = GAAP_TONE_STEP_GRAPH_OPEN;
        goto teardown;
    }
    rep.graph_opened = 1u;

    /* Step 5: APM_CMD_SET_CFG (176 B: PCM_CNV deinterleaved-unpacked + Secondary MI2S I2S_SINK). */
    if (gspf_fsm_begin_config(&fsm, pkt, sizeof(pkt), &pkt_len) != GSPF_OK) {
        primary_rc = GAAP_E_STATE;
        rep.failed_step = GAAP_TONE_STEP_SET_CFG;
        goto teardown;
    }
    gaap_checkpoint(ops, "tone_set_cfg", fsm.ids.i2s_sink_inst_id, fsm.pending_token);
    primary_rc = gaap_gpr_send_and_wait(ops, st, &rx, pkt, pkt_len, 2u,
                                        GSPF_APM_PORT, fsm.pending_token, GSPF_OP_SET_CFG,
                                        GAAP_GPR_CMD_TIMEOUT_MS, &rep.elapsed_ms);
    if (primary_rc != GAAP_OK) {
        rep.remote_status = rx.remote_status;
        rep.failed_step = GAAP_TONE_STEP_SET_CFG;
        goto teardown;
    }

    /* Step 6a: Enable Secondary MI2S TLMM pinmux (GPIO 121..124 func 1, 4 mA) if bound. */
    if (tops->i2s_pins_set) {
        if (tops->i2s_pins_set(tops->cookie, 1u) != 0) {
            primary_rc = GAAP_E_AMP;
            rep.failed_step = GAAP_TONE_STEP_I2S_PINS;
            goto teardown;
        }
        i2s_pins_active = 1;
        rep.i2s_pins_on = 1u;
        gaap_checkpoint(ops, "tone_i2s_pins", 1u, 0u);
    }

    /* Step 6b: PRM_CMD_REQUEST_HW_RSC for CLOCK_ID_SEC_MI2S_IBIT (3.072 MHz).
     * Matches OnePlusOSS SM8650 msm_common.c:452-493 & audio_prm.c:286-347.
     */
    if (gspf_fsm_alloc_token(&fsm, &tok) != GSPF_OK ||
        gspf_build_prm_clk_req(pkt, sizeof(pkt), GSPF_CLK_ID_SEC_MI2S_IBIT,
                               GSPF_SEC_MI2S_IBIT_3P072M, GSPF_CLK_ATTR_COUPLE_NO,
                               GSPF_CLK_ROOT_DEFAULT, fsm.src_port, tok,
                               &pkt_len) != GSPF_OK) {
        primary_rc = GAAP_E_ARG;
        rep.failed_step = GAAP_TONE_STEP_PRM_CLK;
        goto teardown;
    }
    rx.wait_prm_rsp_op = GSPF_OP_PRM_RSP_REQ_HW_RSC;
    rx.wait_prm_pid = GSPF_PID_PRM_AUDIO_HW_CLK;
    gaap_checkpoint(ops, "tone_prm_clk_req", GSPF_CLK_ID_SEC_MI2S_IBIT, GSPF_SEC_MI2S_IBIT_3P072M);
    primary_rc = gaap_gpr_send_and_wait(ops, st, &rx, pkt, pkt_len, 4u,
                                        GSPF_PRM_PORT, tok, GSPF_OP_PRM_REQ_HW_RSC,
                                        GAAP_GPR_CMD_TIMEOUT_MS, &rep.elapsed_ms);
    if (primary_rc != GAAP_OK) {
        rep.remote_status = rx.remote_status;
        rep.failed_step = GAAP_TONE_STEP_PRM_CLK;
        goto teardown;
    }
    prm_clk_active = 1;
    rep.prm_clk_on = 1u;

    /* Step 7: APM_CMD_GRAPH_PREPARE (72 B). */
    if (gspf_fsm_begin_prepare(&fsm, pkt, sizeof(pkt), &pkt_len) != GSPF_OK) {
        primary_rc = GAAP_E_STATE;
        rep.failed_step = GAAP_TONE_STEP_PREPARE;
        goto teardown;
    }
    gaap_checkpoint(ops, "tone_prepare", fsm.pending_token, 0u);
    primary_rc = gaap_gpr_send_and_wait(ops, st, &rx, pkt, pkt_len, 2u,
                                        GSPF_APM_PORT, fsm.pending_token, GSPF_OP_GRAPH_PREPARE,
                                        GAAP_GPR_CMD_TIMEOUT_MS, &rep.elapsed_ms);
    if (primary_rc != GAAP_OK) {
        rep.remote_status = rx.remote_status;
        rep.failed_step = GAAP_TONE_STEP_PREPARE;
        goto teardown;
    }

    /* Step 8: APM_CMD_GRAPH_START (72 B) -> ADSP starts Secondary MI2S BCLK/WS. */
    if (gspf_fsm_begin_start(&fsm, pkt, sizeof(pkt), &pkt_len) != GSPF_OK) {
        primary_rc = GAAP_E_STATE;
        rep.failed_step = GAAP_TONE_STEP_START;
        goto teardown;
    }
    gaap_checkpoint(ops, "tone_start", fsm.pending_token, 0u);
    primary_rc = gaap_gpr_send_and_wait(ops, st, &rx, pkt, pkt_len, 2u,
                                        GSPF_APM_PORT, fsm.pending_token, GSPF_OP_GRAPH_START,
                                        GAAP_GPR_CMD_TIMEOUT_MS, &rep.elapsed_ms);
    if (primary_rc != GAAP_OK) {
        rep.remote_status = rx.remote_status;
        rep.failed_step = GAAP_TONE_STEP_START;
        goto teardown;
    }
    rep.graph_started = 1u;

    /* Step 8b: DATA_CMD_WR_SH_MEM_EP_MEDIA_FORMAT (56 B: 48 kHz 16-bit LE interleaved stereo).
     * Per spf/api/modules/wr_sh_mem_ep_api.h:424 this command is accepted ONLY in START state.
     */
    if (gspf_fsm_alloc_token(&fsm, &tok) != GSPF_OK ||
        gspf_build_shmem_media_fmt(pkt, sizeof(pkt), fsm.ids.shmem_inst_id,
                                   &fsm.media, fsm.src_port, tok, &pkt_len) != GSPF_OK) {
        primary_rc = GAAP_E_ARG;
        rep.failed_step = GAAP_TONE_STEP_MEDIA_FMT;
        goto teardown;
    }
    gaap_checkpoint(ops, "tone_media_fmt", fsm.ids.shmem_inst_id, tok);
    primary_rc = gaap_gpr_send_and_wait(ops, st, &rx, pkt, pkt_len, 3u,
                                        fsm.ids.shmem_inst_id, tok, GSPF_OP_WR_SHMEM_MEDIA_FMT,
                                        GAAP_GPR_CMD_TIMEOUT_MS, &rep.elapsed_ms);
    if (primary_rc != GAAP_OK) {
        rep.remote_status = rx.remote_status;
        rep.failed_step = GAAP_TONE_STEP_MEDIA_FMT;
        goto teardown;
    }

    /* Step 9: Open GENI SE7 I2C4 session & enable Dual SIA9177 at safe low gain. */
    if (tops->amp_open(tops->cookie) != 0) {
        primary_rc = GAAP_E_AMP;
        rep.amp_rc = GSPF_EIO;
        rep.failed_step = GAAP_TONE_STEP_AMP_OPEN;
        goto teardown;
    }
    amp_opened = 1;
    for (ch = 0u; ch < GSPF_AMP_CHANNELS; ch++) {
        uint8_t addr7 = gspf_amp_addr_for(ch);
        if ((ch_mask & (1u << ch)) != 0u) {
            if (tops->amp_io.read_reg16(tops->amp_io.cookie, addr7,
                                        GSPF_AMP_REG_BOOST_VOLT, &snap_boost[ch]) == 0) {
                snap_boost_ok[ch] = 1u;
            }
        }
    }
    gspf_amp_default_cfg(&amp_cfg);
    amp_cfg.requested_gain_pct = amp_gain;
    amp_cfg.safe_gain_cap_pct = GSPF_AMP_SAFE_GAIN_CAP_PCT;
    amp_cfg.safe_boost_max = GSPF_AMP_SAFE_BOOST_MAX;
    amp_cfg.channel_mask = ch_mask;
    amp_cfg.clear_pori = 1u;

    rep.amp_rc = (int32_t)gspf_amp_enable_safe(&tops->amp_io, &amp_cfg, prog,
                                               GSPF_AMP_PREREQ_ALL, &amp_st);
    for (ch = 0u; ch < GSPF_AMP_CHANNELS; ch++) {
        rep.amp_id[ch] = amp_st.chip_id[ch];
        rep.amp_fault_before[ch] = amp_st.faults_before[ch];
        rep.amp_fault_after[ch] = amp_st.faults_after[ch];
    }
    gaap_checkpoint(ops, "tone_amp_enable", (uint32_t)rep.amp_rc,
                    ((uint32_t)rep.amp_fault_after[0] << 16) | (uint32_t)rep.amp_fault_after[1]);
    if (rep.amp_rc != GSPF_OK) {
        primary_rc = GAAP_E_AMP;
        rep.failed_step = GAAP_TONE_STEP_AMP_ENABLE;
        goto teardown;
    }
    rep.amp_enabled = 1u;

    /* Step 10: Pipelined 4-slot 20 ms streaming of pure-integer -24 dBFS 440 Hz tone. */
    gaap_checkpoint(ops, "tone_stream_start", tone.total_frames, tone.freq_hz);
    stream_deadline_ms = ((dur_frames * 1000u) / GSPF_SAMPLE_RATE_48K) + 3000u;
    while (tone.rendered_frames < tone.total_frames || fsm.bufs_in_flight > 0u) {
        int made_progress = 0;
        unsigned slot;
        int pr;

        if (gaap_check_smp2p_fatal(ops, st)) {
            primary_rc = GAAP_E_ADSP_FATAL;
            rep.failed_step = GAAP_TONE_STEP_STREAM;
            goto teardown;
        }
        while (tone.rendered_frames < tone.total_frames) {
            uint8_t *slot_va;
            uint64_t slot_pa;
            uint32_t frames_w = 0u;
            uint32_t bytes_w;
            uint32_t flags;
            uint32_t buf_tok = 0u;
            uint32_t wait_send;
            int sent = 0;

            for (slot = 0u; slot < GAAP_TONE_DMA_SLOTS; slot++) {
                if (!rx.slot_busy[slot]) {
                    break;
                }
            }
            if (slot >= GAAP_TONE_DMA_SLOTS) {
                break;
            }
            slot_va = dma_cpu + (size_t)slot * GAAP_TONE_DMA_SLOT_STRIDE;
            slot_pa = dsp_addr + (uint64_t)slot * (uint64_t)GAAP_TONE_DMA_SLOT_STRIDE;
            if (gspf_tone_render_s16le(&tone, slot_va, GAAP_TONE_PERIOD_BYTES, &frames_w) != GSPF_OK ||
                frames_w == 0u) {
                primary_rc = GAAP_E_STATE;
                rep.failed_step = GAAP_TONE_STEP_STREAM;
                goto teardown;
            }
            /* Runtime amplitude sanity check (guaranteed <= 2067 = -24 dBFS). */
            {
                uint32_t s_idx;
                for (s_idx = 0u; s_idx < frames_w * 2u; s_idx++) {
                    uint16_t raw16 = (uint16_t)((uint16_t)slot_va[s_idx * 2u] |
                                                ((uint16_t)slot_va[s_idx * 2u + 1u] << 8));
                    int32_t sv = (int32_t)(int16_t)raw16;
                    uint32_t mag = (uint32_t)(sv < 0 ? -sv : sv);
                    if (mag > rep.peak_abs) {
                        rep.peak_abs = mag;
                    }
                }
            }
            bytes_w = frames_w * 4u;
            if (tops->dma_clean(tops->cookie, slot_va, (size_t)bytes_w) != 0) {
                primary_rc = GAAP_E_DMA_ALLOC;
                rep.failed_step = GAAP_TONE_STEP_STREAM;
                goto teardown;
            }
            flags = (tone.rendered_frames >= tone.total_frames) ? GSPF_WR_FLAG_EOF : 0u;
            if (gspf_fsm_submit_buffer_v2(&fsm, slot_pa, bytes_w, 0ULL, flags,
                                          pkt, sizeof(pkt), &pkt_len, &buf_tok) != GSPF_OK) {
                primary_rc = GAAP_E_STATE;
                rep.failed_step = GAAP_TONE_STEP_STREAM;
                goto teardown;
            }
            rx.slot_busy[slot] = 1u;
            rx.slot_tokens[slot] = buf_tok;

            for (wait_send = 0u; wait_send < 200u; wait_send++) {
                int sr = gat_send(&st->transport, pkt, pkt_len);
                if (sr == GAT_OK) {
                    sent = 1;
                    break;
                }
                if (sr < 0) {
                    st->glink_last_err = sr;
                    primary_rc = GAAP_E_GLINK;
                    rep.failed_step = GAAP_TONE_STEP_STREAM;
                    goto teardown;
                }
                pr = gat_poll(&st->transport, 64u);
                if (pr < 0) {
                    st->glink_last_err = pr;
                    primary_rc = GAAP_E_GLINK;
                    rep.failed_step = GAAP_TONE_STEP_STREAM;
                    goto teardown;
                }
                if (ops->delay_ms(ops->cookie, 1u) != 0) {
                    break;
                }
                stream_ms++;
            }
            if (!sent) {
                primary_rc = GAAP_E_GPR_TIMEOUT;
                rep.failed_step = GAAP_TONE_STEP_STREAM;
                goto teardown;
            }
            if (!buf0_sent_logged && fsm.bufs_submitted == 1u) {
                buf0_sent_logged = 1;
                gaap_checkpoint(ops, "tone_buf0_sent",
                                (uint32_t)(slot_pa & 0xffffffffULL), buf_tok);
            }
            made_progress = 1;
        }

        pr = gat_poll(&st->transport, 64u);
        if (pr < 0) {
            st->glink_last_err = pr;
            primary_rc = GAAP_E_GLINK;
            rep.failed_step = GAAP_TONE_STEP_STREAM;
            goto teardown;
        }
        if (!buf0_done_logged && fsm.bufs_completed >= 1u) {
            buf0_done_logged = 1;
            gaap_checkpoint(ops, "tone_buf0_done", fsm.bufs_completed, stream_ms);
        }
        if (rx.done_errors > 0u) {
            rep.remote_status = rx.remote_status;
            primary_rc = GAAP_E_GPR_REMOTE;
            rep.failed_step = GAAP_TONE_STEP_STREAM;
            goto teardown;
        }
        if (tone.rendered_frames >= tone.total_frames && fsm.bufs_in_flight == 0u) {
            break;
        }
        if (!made_progress) {
            if (stream_ms >= stream_deadline_ms) {
                primary_rc = GAAP_E_GPR_TIMEOUT;
                rep.failed_step = GAAP_TONE_STEP_STREAM;
                goto teardown;
            }
            if (ops->delay_ms(ops->cookie, 1u) != 0) {
                primary_rc = GAAP_E_GPR_TIMEOUT;
                rep.failed_step = GAAP_TONE_STEP_STREAM;
                goto teardown;
            }
            stream_ms++;
        }
    }
    gaap_checkpoint(ops, "tone_stream_done", tone.rendered_frames, fsm.bufs_completed);

teardown:
    rep.elapsed_ms += stream_ms;
    rep.frames_rendered = tone.rendered_frames;
    rep.bufs_submitted = fsm.bufs_submitted;
    rep.bufs_completed = fsm.bufs_completed;

    /* UNCONDITIONAL Teardown 1: Mute BOTH SIA9177 amps (hard-reset fallback on error)
     * and close GENI SE7 I2C4 session so speakers can NEVER remain unmuted.
     */
    if (amp_opened) {
        int mrc = gspf_amp_teardown_mute(&tops->amp_io, prog, &amp_st, ch_mask, 0u);
        rep.amp_muted = (amp_st.active_mask == 0u) ? 1u : 0u;
        rep.amp_hard_reset_mask = amp_st.hard_reset_mask;
        if (mrc != GSPF_OK && td_rc == GAAP_OK) {
            td_rc = GAAP_E_AMP;
        }
        /* Restore original 0x03 boost register only if safe (<= 0x0040) and not hard-reset. */
        if (amp_st.hard_reset_mask == 0u) {
            for (ch = 0u; ch < GSPF_AMP_CHANNELS; ch++) {
                if (snap_boost_ok[ch] && snap_boost[ch] <= GSPF_AMP_SAFE_BOOST_MAX) {
                    (void)tops->amp_io.write_reg16(tops->amp_io.cookie,
                                                   gspf_amp_addr_for(ch),
                                                   GSPF_AMP_REG_BOOST_VOLT,
                                                   snap_boost[ch]);
                }
            }
        }
        if (tops->amp_close(tops->cookie) != 0 && td_rc == GAAP_OK) {
            td_rc = GAAP_E_AMP;
        } else {
            rep.amp_session_closed = 1u;
        }
        st->tone_amp_muted = rep.amp_muted;
        gaap_checkpoint(ops, "tone_amp_mute", (uint32_t)rep.amp_muted,
                        (uint32_t)rep.amp_hard_reset_mask);
    }

    /* UNCONDITIONAL Teardown 2: STOP -> CLOSE -> PRM_CLK_RELEASE -> SHMEM_UNMAP. */
    if (transport_bound && !st->smp2p_fatal && st->transport.error == 0) {
        if (fsm.state == GSPF_ST_STARTED || fsm.state == GSPF_ST_PREPARED) {
            fsm.pending_token = 0u;
            if (gspf_fsm_begin_stop(&fsm, pkt, sizeof(pkt), &pkt_len) == GSPF_OK) {
                int stop_rc = gaap_gpr_send_and_wait(ops, st, &rx, pkt, pkt_len, 2u,
                                                     GSPF_APM_PORT, fsm.pending_token,
                                                     GSPF_OP_GRAPH_STOP, 1000u, &rep.elapsed_ms);
                gaap_checkpoint(ops, "tone_graph_stop", (uint32_t)stop_rc, 0u);
                if (stop_rc != GAAP_OK && td_rc == GAAP_OK) {
                    td_rc = stop_rc;
                }
            }
        }
        if (fsm.open_possible) {
            fsm.pending_token = 0u;
            if (gspf_fsm_begin_close(&fsm, pkt, sizeof(pkt), &pkt_len) == GSPF_OK) {
                int close_rc = gaap_gpr_send_and_wait(ops, st, &rx, pkt, pkt_len, 2u,
                                                      GSPF_APM_PORT, fsm.pending_token,
                                                      GSPF_OP_GRAPH_CLOSE, 1000u, &rep.elapsed_ms);
                if (close_rc == GAAP_OK) {
                    rep.graph_closed = 1u;
                } else if (td_rc == GAAP_OK) {
                    td_rc = close_rc;
                }
                gaap_checkpoint(ops, "tone_graph_close", (uint32_t)close_rc,
                                (uint32_t)rep.graph_closed);
            }
        }
        if (prm_clk_active) {
            if (gspf_fsm_alloc_token(&fsm, &tok) == GSPF_OK &&
                gspf_build_prm_clk_rel(pkt, sizeof(pkt), GSPF_CLK_ID_SEC_MI2S_IBIT,
                                       fsm.src_port, tok, &pkt_len) == GSPF_OK) {
                int clk_rc;
                rx.wait_prm_rsp_op = GSPF_OP_PRM_RSP_REL_HW_RSC;
                rx.wait_prm_pid = GSPF_PID_PRM_AUDIO_HW_CLK;
                clk_rc = gaap_gpr_send_and_wait(ops, st, &rx, pkt, pkt_len, 4u,
                                                GSPF_PRM_PORT, tok, GSPF_OP_PRM_REL_HW_RSC,
                                                1000u, &rep.elapsed_ms);
                if (clk_rc == GAAP_OK) {
                    prm_clk_active = 0;
                } else if (td_rc == GAAP_OK) {
                    td_rc = clk_rc;
                }
                gaap_checkpoint(ops, "tone_prm_rel", (uint32_t)clk_rc, 0u);
            }
        }
        if (rep.shmem_mapped && fsm.mem_map_handle != 0u) {
            if (gspf_fsm_alloc_token(&fsm, &tok) == GSPF_OK &&
                gspf_build_shmem_unmap(pkt, sizeof(pkt), fsm.mem_map_handle,
                                       fsm.src_port, tok, &pkt_len) == GSPF_OK) {
                int unmap_rc = gaap_gpr_send_and_wait(ops, st, &rx, pkt, pkt_len, 3u,
                                                      GSPF_APM_PORT, tok,
                                                      GSPF_OP_SHMEM_UNMAP, 1000u, &rep.elapsed_ms);
                if (unmap_rc == GAAP_OK) {
                    rep.shmem_unmapped = 1u;
                    fsm.mem_map_handle = 0u;
                } else if (td_rc == GAAP_OK) {
                    td_rc = unmap_rc;
                }
                gaap_checkpoint(ops, "tone_unmap", (uint32_t)unmap_rc,
                                (uint32_t)rep.shmem_unmapped);
            }
        }
    }

    if (i2s_pins_active && tops->i2s_pins_set) {
        if (tops->i2s_pins_set(tops->cookie, 0u) != 0 && td_rc == GAAP_OK) {
            td_rc = GAAP_E_AMP;
        }
        i2s_pins_active = 0;
    }

    if (transport_bound) {
        unsigned wi;
        st->glink_remote_intents = gaap_count_remote_intents(&st->transport);
        st->glink_last_err = st->transport.error;
        rep.transport_err = st->transport.error;
        rep.rx_data_cmds = st->transport.rx_data_cmds;
        rep.unmatched_pkts = rx.unmatched_pkts;
        rep.accepted_evts = rx.accepted_evts;
        rep.rx_cmd_mask = st->transport.rx_cmd_mask;
        rep.local_intent = (uint8_t)(st->transport.local_intent != 0u);
        if (st->transport.tx.head && st->transport.tx.tail) {
            rep.tx_head = *st->transport.tx.head;
            rep.tx_tail = *st->transport.tx.tail;
        }
        if (st->transport.rx.head && st->transport.rx.tail) {
            rep.rx_head = *st->transport.rx.head;
            rep.rx_tail = *st->transport.rx.tail;
        }
        if (rx.unmatched_pkts > 0u && (primary_rc != GAAP_OK || td_rc != GAAP_OK)) {
            rep.last_rx_data_len = rx.last_unm_len;
            for (wi = 0u; wi < 8u; wi++) {
                rep.last_rx_hdr[wi] = rx.last_unm_hdr[wi];
            }
        } else {
            rep.last_rx_data_len = st->transport.last_rx_data_len;
            for (wi = 0u; wi < 8u; wi++) {
                rep.last_rx_hdr[wi] = st->transport.last_rx_hdr[wi];
            }
        }
        st->transport.ctx = NULL;
    }

    /* UNCONDITIONAL Teardown 3: Restore SMMU and free DMA ONLY if SHMEM was
     * never mapped or was cleanly unmapped by ADSP; otherwise keep BOTH SMMU
     * and DMA pinned!
     */
    {
        int shmem_clear = (!rep.shmem_mapped || rep.shmem_unmapped) ? 1 : 0;
        int smmu_clear = (!smmu_active) ? 1 : 0;
        if (smmu_active && shmem_clear) {
            uint32_t fsr = 0u;
            uint64_t far = 0ULL;
            int s_rc = tops->smmu_unmap(tops->cookie, &fsr, &far);
            rep.smmu_fsr = fsr;
            if (s_rc == 0) {
                rep.smmu_restored = 1u;
                smmu_clear = 1;
            } else if (td_rc == GAAP_OK) {
                td_rc = GAAP_E_DMA_ALLOC;
            }
            gaap_checkpoint(ops, "tone_smmu_restore", fsr, (uint32_t)(far & 0xffffffffULL));
        }
        if (dma_allocated) {
            if (shmem_clear && smmu_clear) {
                tops->dma_free(tops->cookie);
            } else {
                st->tone_dma_pinned = 1u;
                rep.dma_pinned = 1u;
                if (td_rc == GAAP_OK) {
                    td_rc = GAAP_E_GPR_TIMEOUT;
                }
            }
        }
    }

    st->tone_active = 0u;
    rep.teardown_rc = td_rc;
    gaap_checkpoint(ops, "tone_teardown",
                    ((uint32_t)rep.amp_muted << 8) | (uint32_t)rep.graph_closed,
                    ((uint32_t)rep.shmem_unmapped << 8) | (uint32_t)rep.dma_pinned);
    if (primary_rc != GAAP_OK) {
        rep.rc = primary_rc;
    } else if (td_rc != GAAP_OK) {
        rep.rc = td_rc;
        rep.failed_step = GAAP_TONE_STEP_TEARDOWN;
    } else {
        rep.rc = GAAP_OK;
    }
    if (rep_out) {
        *rep_out = rep;
    }
    return rep.rc;
}

/* ============================================================================
 * Wave 13C: Persistent Live ADSP + apps_smmu + Dual SIA9177 PCM Stream Bridge
 *           & Audible Stereo 3-Note Chime (`audio.adsp.chime` / `bridge`)
 * ============================================================================
 */
struct gaap_stream_session {
    struct gaap_ops ops_copy;
    struct gaap_tone_rx_ctx rx;
    struct gaap_transport_ctx tctx;
    uint8_t *dma_cpu;
    uint64_t dma_pa;
    uint64_t dsp_addr;
    uint64_t frames_played;
    uint64_t underruns;
    struct gspf_playback_fsm fsm;
    struct gspf_amp_state amp_st;
    uint32_t silence_ms;
    uint32_t gain_pct;
    uint32_t channel_mask;
    uint32_t smmu_cb;
    uint32_t smmu_slots;
    uint32_t smmu_fsr;
    uint32_t failed_step;
    uint32_t peak_abs;
    uint32_t elapsed_ms;
    int32_t  last_error;
    uint16_t snap_boost[GSPF_AMP_CHANNELS];
    uint16_t amp_diag_regs[GSPF_AMP_CHANNELS][6];
    uint8_t  snap_boost_ok[GSPF_AMP_CHANNELS];
    uint8_t  open;
    uint8_t  faulted;
    uint8_t  dma_allocated;
    uint8_t  smmu_active;
    uint8_t  shmem_mapped;
    uint8_t  shmem_unmapped;
    uint8_t  graph_opened;
    uint8_t  graph_started;
    uint8_t  graph_closed;
    uint8_t  i2s_pins_active;
    uint8_t  prm_clk_active;
    uint8_t  amp_opened;
    uint8_t  amp_unmuted;
    uint8_t  amp_muted_ok;
    uint8_t  amp_session_closed;
    uint8_t  transport_bound;
    uint8_t  smmu_restored;
    uint8_t  dma_pinned;
    uint8_t  buf0_sent_logged;
    uint8_t  buf0_done_logged;
    uint8_t  _pad[6];
    uint8_t  stage_pcm[GAST_RING_PERIOD_BYTES];
};

static inline const struct gspf_amp_program *gaap_default_amp_program(void)
{
    static const struct gspf_amp_reg_op enable_ops[2] = {
        { 0xffffu, GSPF_AMP_SAFE_BOOST_MAX, 1000u, GSPF_AMP_REG_BOOST_VOLT, 0u, { 0u, 0u } },
        { 0x0001u, 0x0001u,                 2000u, GSPF_AMP_REG_SYS_CTRL,   1u, { 0u, 0u } }
    };
    static const struct gspf_amp_reg_op mute_ops[2] = {
        { 0x0001u, 0x0000u, 1000u, GSPF_AMP_REG_SYS_CTRL, 1u, { 0u, 0u } },
        { 0x0001u, 0x0000u, 1000u, GSPF_AMP_REG_PWR_CFG,  1u, { 0u, 0u } }
    };
    static const struct gspf_amp_program prog = { enable_ops, mute_ops, 2u, 2u };
    return &prog;
}

static inline unsigned gaap_stream_free_slots(const struct gaap_stream_session *sess)
{
    unsigned free_n = 0u;
    unsigned i;
    if (!sess || !sess->open || sess->faulted) {
        return 0u;
    }
    for (i = 0u; i < GAAP_TONE_DMA_SLOTS; i++) {
        if (!sess->rx.slot_busy[i]) {
            free_n++;
        }
    }
    return free_n;
}

static inline void gaap_stream_snapshot_amp_regs(const struct gaap_ops *ops,
    const struct gspf_amp_io *amp_io, struct gaap_stream_session *sess)
{
    unsigned ch;
    uint8_t reg;
    if (!amp_io || !amp_io->read_reg16 || !sess) {
        return;
    }
    for (ch = 0u; ch < GSPF_AMP_CHANNELS; ch++) {
        uint8_t addr7 = gspf_amp_addr_for(ch);
        for (reg = 0u; reg < 6u; reg++) {
            uint16_t v = 0u;
            if (amp_io->read_reg16(amp_io->cookie, addr7, reg, &v) == 0) {
                sess->amp_diag_regs[ch][reg] = v;
            }
        }
        gaap_checkpoint(ops, ch == 0u ? "stream_amp_l_regs" : "stream_amp_r_regs",
                        ((uint32_t)sess->amp_diag_regs[ch][0] << 16) |
                        (uint32_t)sess->amp_diag_regs[ch][2],
                        ((uint32_t)sess->amp_diag_regs[ch][3] << 16) |
                        (uint32_t)sess->amp_diag_regs[ch][4]);
    }
}

/* Unconditional safe teardown of a persistent live ADSP PCM stream session.
 * Guarantees SIA9177 mute (with active-HIGH GPIO 173/178 hard-reset fallback),
 * STOP -> CLOSE -> PRM_REL -> SHMEM_UNMAP, and pin-safe SMMU + DMA release.
 */
static inline int gaap_stream_close(const struct gaap_ops *ops,
    const struct gaap_tone_ops *tops, struct gaap_state *st,
    struct gaap_stream_session *sess)
{
    uint8_t pkt[GSPF_PKT_GRAPH_MGMT_BYTES];
    size_t pkt_len = 0u;
    uint32_t tok = 0u;
    const struct gspf_amp_program *prog;
    int td_rc = GAAP_OK;
    unsigned ch;

    if (!ops || !gaap_ops_valid(ops) || !tops || !st || !sess) {
        return GAAP_E_ARG;
    }
    prog = tops->amp_prog ? tops->amp_prog : gaap_default_amp_program();

    /* Refresh embedded ops copy so callbacks stay valid through teardown. */
    sess->ops_copy = *ops;
    sess->rx.ops = &sess->ops_copy;
    sess->tctx.ops = &sess->ops_copy;

    /* Bounded drain of in-flight buffers before muting if transport is healthy. */
    if (sess->transport_bound && !sess->faulted && !st->smp2p_fatal &&
        st->transport.error == 0 && sess->fsm.bufs_in_flight > 0u) {
        uint32_t ms;
        for (ms = 0u; ms < 120u && sess->fsm.bufs_in_flight > 0u; ms++) {
            int pr = gat_poll(&st->transport, 64u);
            if (pr < 0) {
                st->glink_last_err = pr;
                break;
            }
            if (sess->fsm.bufs_in_flight == 0u) {
                break;
            }
            if (ops->delay_ms(ops->cookie, 1u) != 0) {
                break;
            }
            sess->elapsed_ms++;
        }
    }

    /* 1. Unconditional Dual SIA9177 mute + boost restore + I2C4 session close. */
    if (sess->amp_opened) {
        int mrc = gspf_amp_teardown_mute(&tops->amp_io, prog, &sess->amp_st,
                                         (uint8_t)GSPF_CH_MASK_STEREO, 0u);
        sess->amp_unmuted = 0u;
        sess->amp_muted_ok = (sess->amp_st.active_mask == 0u) ? 1u : 0u;
        if (mrc != GSPF_OK && td_rc == GAAP_OK) {
            td_rc = GAAP_E_AMP;
        }
        if (sess->amp_st.hard_reset_mask == 0u) {
            for (ch = 0u; ch < GSPF_AMP_CHANNELS; ch++) {
                if (sess->snap_boost_ok[ch] &&
                    sess->snap_boost[ch] <= GSPF_AMP_SAFE_BOOST_MAX) {
                    (void)tops->amp_io.write_reg16(tops->amp_io.cookie,
                                                   gspf_amp_addr_for(ch),
                                                   GSPF_AMP_REG_BOOST_VOLT,
                                                   sess->snap_boost[ch]);
                }
            }
        }
        if (tops->amp_close(tops->cookie) != 0 && td_rc == GAAP_OK) {
            td_rc = GAAP_E_AMP;
        } else {
            sess->amp_session_closed = 1u;
        }
        sess->amp_opened = 0u;
        st->tone_amp_muted = sess->amp_muted_ok;
        gaap_checkpoint(ops, "stream_amp_mute", (uint32_t)sess->amp_muted_ok,
                        (uint32_t)sess->amp_st.hard_reset_mask);
    }

    /* 2. STOP -> CLOSE -> PRM_CLK_RELEASE -> SHMEM_UNMAP. */
    if (sess->transport_bound && !st->smp2p_fatal && st->transport.error == 0) {
        if (sess->fsm.state == GSPF_ST_STARTED || sess->fsm.state == GSPF_ST_PREPARED) {
            sess->fsm.pending_token = 0u;
            if (gspf_fsm_begin_stop(&sess->fsm, pkt, sizeof(pkt), &pkt_len) == GSPF_OK) {
                int stop_rc = gaap_gpr_send_and_wait(ops, st, &sess->rx, pkt, pkt_len, 2u,
                                                     GSPF_APM_PORT, sess->fsm.pending_token,
                                                     GSPF_OP_GRAPH_STOP, 1000u, &sess->elapsed_ms);
                gaap_checkpoint(ops, "stream_graph_stop", (uint32_t)stop_rc, 0u);
                if (stop_rc != GAAP_OK && td_rc == GAAP_OK) {
                    td_rc = stop_rc;
                }
            }
        }
        if (sess->fsm.open_possible) {
            sess->fsm.pending_token = 0u;
            if (gspf_fsm_begin_close(&sess->fsm, pkt, sizeof(pkt), &pkt_len) == GSPF_OK) {
                int close_rc = gaap_gpr_send_and_wait(ops, st, &sess->rx, pkt, pkt_len, 2u,
                                                      GSPF_APM_PORT, sess->fsm.pending_token,
                                                      GSPF_OP_GRAPH_CLOSE, 1000u, &sess->elapsed_ms);
                if (close_rc == GAAP_OK) {
                    sess->graph_closed = 1u;
                } else if (td_rc == GAAP_OK) {
                    td_rc = close_rc;
                }
                gaap_checkpoint(ops, "stream_graph_close", (uint32_t)close_rc,
                                (uint32_t)sess->graph_closed);
            }
        }
        if (sess->prm_clk_active) {
            if (gspf_fsm_alloc_token(&sess->fsm, &tok) == GSPF_OK &&
                gspf_build_prm_clk_rel(pkt, sizeof(pkt), GSPF_CLK_ID_SEC_MI2S_IBIT,
                                       sess->fsm.src_port, tok, &pkt_len) == GSPF_OK) {
                int clk_rc;
                sess->rx.wait_prm_rsp_op = GSPF_OP_PRM_RSP_REL_HW_RSC;
                sess->rx.wait_prm_pid = GSPF_PID_PRM_AUDIO_HW_CLK;
                clk_rc = gaap_gpr_send_and_wait(ops, st, &sess->rx, pkt, pkt_len, 4u,
                                                GSPF_PRM_PORT, tok, GSPF_OP_PRM_REL_HW_RSC,
                                                1000u, &sess->elapsed_ms);
                if (clk_rc == GAAP_OK) {
                    sess->prm_clk_active = 0u;
                } else if (td_rc == GAAP_OK) {
                    td_rc = clk_rc;
                }
                gaap_checkpoint(ops, "stream_prm_rel", (uint32_t)clk_rc, 0u);
            }
        }
        if (sess->shmem_mapped && sess->fsm.mem_map_handle != 0u) {
            if (gspf_fsm_alloc_token(&sess->fsm, &tok) == GSPF_OK &&
                gspf_build_shmem_unmap(pkt, sizeof(pkt), sess->fsm.mem_map_handle,
                                       sess->fsm.src_port, tok, &pkt_len) == GSPF_OK) {
                int unmap_rc = gaap_gpr_send_and_wait(ops, st, &sess->rx, pkt, pkt_len, 3u,
                                                      GSPF_APM_PORT, tok,
                                                      GSPF_OP_SHMEM_UNMAP, 1000u,
                                                      &sess->elapsed_ms);
                if (unmap_rc == GAAP_OK) {
                    sess->shmem_unmapped = 1u;
                    sess->fsm.mem_map_handle = 0u;
                } else if (td_rc == GAAP_OK) {
                    td_rc = unmap_rc;
                }
                gaap_checkpoint(ops, "stream_unmap", (uint32_t)unmap_rc,
                                (uint32_t)sess->shmem_unmapped);
            }
        }
    }

    if (sess->i2s_pins_active && tops->i2s_pins_set) {
        if (tops->i2s_pins_set(tops->cookie, 0u) != 0 && td_rc == GAAP_OK) {
            td_rc = GAAP_E_AMP;
        }
        sess->i2s_pins_active = 0u;
    }

    if (sess->transport_bound) {
        st->glink_remote_intents = gaap_count_remote_intents(&st->transport);
        st->glink_last_err = st->transport.error;
        st->transport.ctx = NULL;
        sess->transport_bound = 0u;
    }

    /* 3. Pin-safe SMMU + DMA teardown: NEVER unmap SMMU or free DMA while ADSP holds shmem. */
    {
        int shmem_clear = (!sess->shmem_mapped || sess->shmem_unmapped) ? 1 : 0;
        int smmu_clear = (!sess->smmu_active) ? 1 : 0;
        if (sess->smmu_active && shmem_clear) {
            uint32_t fsr = 0u;
            uint64_t far = 0ULL;
            int s_rc = tops->smmu_unmap(tops->cookie, &fsr, &far);
            sess->smmu_fsr = fsr;
            if (s_rc == 0) {
                sess->smmu_restored = 1u;
                sess->smmu_active = 0u;
                smmu_clear = 1;
            } else if (td_rc == GAAP_OK) {
                td_rc = GAAP_E_DMA_ALLOC;
            }
            gaap_checkpoint(ops, "stream_smmu_restore", fsr, (uint32_t)(far & 0xffffffffULL));
        }
        if (sess->dma_allocated) {
            if (shmem_clear && smmu_clear) {
                tops->dma_free(tops->cookie);
                sess->dma_allocated = 0u;
                sess->dma_cpu = NULL;
            } else {
                st->tone_dma_pinned = 1u;
                sess->dma_pinned = 1u;
                if (td_rc == GAAP_OK) {
                    td_rc = GAAP_E_GPR_TIMEOUT;
                }
            }
        }
    }

    sess->open = 0u;
    st->tone_active = 0u;
    if (td_rc != GAAP_OK && sess->last_error == GAAP_OK) {
        sess->last_error = td_rc;
    }
    gaap_checkpoint(ops, "stream_closed", (uint32_t)td_rc,
                    ((uint32_t)sess->shmem_unmapped << 8) | (uint32_t)sess->dma_pinned);
    return td_rc;
}

/* Open a persistent live ADSP + apps_smmu@0x15000000 + Dual SIA9177 PCM stream.
 * Starts with BOTH SIA9177 amplifiers safely MUTED in standby until the first
 * non-silent audio period arrives in gaap_stream_pump_period().
 */
static inline int gaap_stream_open(const struct gaap_ops *ops,
    const struct gaap_tone_ops *tops, struct gaap_state *st,
    uint32_t gain_pct, uint32_t channel_mask, struct gaap_stream_session *sess)
{
    uint8_t pkt[GSPF_PKT_OPEN_BYTES];
    size_t pkt_len = 0u;
    uint32_t tok = 0u;
    int primary_rc = GAAP_OK;
    unsigned ch;

    if (!ops || !gaap_ops_valid(ops) || !tops ||
        !tops->dma_alloc || !tops->dma_free || !tops->dma_clean ||
        !tops->amp_open || !tops->amp_close ||
        ((tops->smmu_map != NULL) != (tops->smmu_unmap != NULL)) ||
        !tops->amp_io.read_reg16 || !tops->amp_io.write_reg16 ||
        !tops->amp_io.set_reset || !st || !sess) {
        return GAAP_E_ARG;
    }
    if (gain_pct > GAST_MAX_GAIN_PCT ||
        channel_mask == 0u || (channel_mask & ~GSPF_CH_MASK_STEREO) != 0u) {
        return GAAP_E_ARG;
    }
    if (st->quarantined) {
        return GAAP_E_QUARANTINED;
    }
    if (!st->running || !st->smem_mapped || !st->smem_prepared ||
        st->tone_active || st->tone_dma_pinned) {
        return GAAP_E_STATE;
    }

    gaap_zero(sess, sizeof(*sess));
    sess->ops_copy = *ops;
    sess->gain_pct = gain_pct;
    sess->channel_mask = channel_mask;
    sess->silence_ms = GAST_SILENCE_AUTOMUTE_MS; /* Standby muted until audio arrives */

    if (gspf_fsm_init(&sess->fsm, NULL, NULL, GAAP_TONE_CLIENT_PORT, 0x200u) != GSPF_OK) {
        return GAAP_E_ARG;
    }
    st->tone_active = 1u;

    /* Step 1: Ensure ADSP SPF is ready. */
    if (!st->spf_ready) {
        primary_rc = gaap_spf_handshake(&sess->ops_copy, st, GAAP_DEFAULT_GLINK_MS, NULL);
        if (primary_rc != GAAP_OK || !st->spf_ready) {
            if (primary_rc == GAAP_OK) {
                primary_rc = GAAP_E_SPF_NOT_READY;
            }
            sess->failed_step = GAAP_TONE_STEP_SPF;
            goto fail;
        }
    }

    /* Step 2: Allocate 16 KiB contiguous 4 KiB-aligned <36-bit WriteCombine DMA buffer. */
    if (tops->dma_alloc(tops->cookie, GAAP_TONE_DMA_BYTES,
                        &sess->dma_cpu, &sess->dma_pa) != 0 ||
        !sess->dma_cpu || !sess->dma_pa || (sess->dma_pa & 4095ULL) != 0ULL ||
        sess->dma_pa >= GAAP_META_PA_LIMIT ||
        (uint64_t)GAAP_TONE_DMA_BYTES > GAAP_META_PA_LIMIT - sess->dma_pa ||
        gaap_span_hits_adsp_or_smem(sess->dma_pa, (uint64_t)GAAP_TONE_DMA_BYTES)) {
        if (sess->dma_cpu) {
            tops->dma_free(tops->cookie);
            sess->dma_cpu = NULL;
        }
        primary_rc = GAAP_E_DMA_ALLOC;
        sess->failed_step = GAAP_TONE_STEP_DMA_ALLOC;
        goto fail;
    }
    sess->dma_allocated = 1u;
    gaap_wc_zero(sess->dma_cpu, GAAP_TONE_DMA_BYTES);
    if (tops->dma_clean(tops->cookie, sess->dma_cpu, GAAP_TONE_DMA_BYTES) != 0) {
        primary_rc = GAAP_E_DMA_ALLOC;
        sess->failed_step = GAAP_TONE_STEP_DMA_ALLOC;
        goto fail;
    }
    gaap_checkpoint(&sess->ops_copy, "stream_dma_ok",
                    (uint32_t)(sess->dma_pa >> 32),
                    (uint32_t)(sess->dma_pa & 0xffffffffULL));

    /* Step 2b: Map PCM DMA pool through apps_smmu@0x15000000. */
    sess->dsp_addr = sess->dma_pa;
    if (tops->smmu_map) {
        if (tops->smmu_map(tops->cookie, sess->dma_pa, GAAP_TONE_DMA_BYTES,
                           &sess->dsp_addr, &sess->smmu_cb, &sess->smmu_slots) != 0) {
            primary_rc = GAAP_E_DMA_ALLOC;
            sess->failed_step = GAAP_TONE_STEP_SMMU;
            goto fail;
        }
        sess->smmu_active = 1u;
        if (!sess->dsp_addr || (sess->dsp_addr & 4095ULL) != 0ULL ||
            sess->dsp_addr >= GAAP_META_PA_LIMIT ||
            (uint64_t)GAAP_TONE_DMA_BYTES > GAAP_META_PA_LIMIT - sess->dsp_addr) {
            primary_rc = GAAP_E_DMA_ALLOC;
            sess->failed_step = GAAP_TONE_STEP_SMMU;
            goto fail;
        }
        gaap_checkpoint(&sess->ops_copy, "stream_smmu_ok",
                        ((sess->smmu_cb & 0xffu) << 16) | (uint32_t)(sess->dsp_addr >> 32),
                        sess->smmu_slots);
    }

    /* Bind persistent GPR response router onto live GLINK transport. */
    sess->rx.fsm = &sess->fsm;
    sess->rx.ops = &sess->ops_copy;
    sess->rx.client_port = GAAP_TONE_CLIENT_PORT;
    sess->tctx.ops = &sess->ops_copy;
    sess->tctx.st = st;
    sess->tctx.tone_rx = &sess->rx;
    st->transport.ops.packet = gaap_t_packet;
    st->transport.ctx = &sess->tctx;
    sess->transport_bound = 1u;

    /* Step 3: APM_CMD_SHARED_MEM_MAP_REGIONS. */
    if (gspf_fsm_alloc_token(&sess->fsm, &tok) != GSPF_OK ||
        gspf_build_shmem_map(pkt, sizeof(pkt), sess->dsp_addr, GAAP_TONE_DMA_BYTES, 0u,
                             sess->fsm.src_port, tok, &pkt_len) != GSPF_OK) {
        primary_rc = GAAP_E_ARG;
        sess->failed_step = GAAP_TONE_STEP_SHMEM_MAP;
        goto fail;
    }
    primary_rc = gaap_gpr_send_and_wait(&sess->ops_copy, st, &sess->rx, pkt, pkt_len, 1u,
                                        GSPF_APM_PORT, tok, GSPF_OP_SHMEM_MAP,
                                        GAAP_GPR_CMD_TIMEOUT_MS, &sess->elapsed_ms);
    if (primary_rc != GAAP_OK || sess->rx.shmem_handle == 0u) {
        if (primary_rc == GAAP_OK) {
            primary_rc = GAAP_E_GPR_REMOTE;
        }
        sess->failed_step = GAAP_TONE_STEP_SHMEM_MAP;
        goto fail;
    }
    sess->fsm.mem_map_handle = sess->rx.shmem_handle;
    sess->shmem_mapped = 1u;
    gaap_checkpoint(&sess->ops_copy, "stream_shmem_mapped",
                    sess->rx.shmem_handle, GAAP_TONE_DMA_BYTES);

    /* Step 4: APM_CMD_GRAPH_OPEN. */
    if (gspf_fsm_begin_open(&sess->fsm, pkt, sizeof(pkt), &pkt_len) != GSPF_OK) {
        primary_rc = GAAP_E_STATE;
        sess->failed_step = GAAP_TONE_STEP_GRAPH_OPEN;
        goto fail;
    }
    primary_rc = gaap_gpr_send_and_wait(&sess->ops_copy, st, &sess->rx, pkt, pkt_len, 2u,
                                        GSPF_APM_PORT, sess->fsm.pending_token,
                                        GSPF_OP_GRAPH_OPEN, GAAP_GPR_CMD_TIMEOUT_MS,
                                        &sess->elapsed_ms);
    if (primary_rc != GAAP_OK) {
        sess->failed_step = GAAP_TONE_STEP_GRAPH_OPEN;
        goto fail;
    }
    sess->graph_opened = 1u;

    /* Step 5: APM_CMD_SET_CFG. */
    if (gspf_fsm_begin_config(&sess->fsm, pkt, sizeof(pkt), &pkt_len) != GSPF_OK) {
        primary_rc = GAAP_E_STATE;
        sess->failed_step = GAAP_TONE_STEP_SET_CFG;
        goto fail;
    }
    primary_rc = gaap_gpr_send_and_wait(&sess->ops_copy, st, &sess->rx, pkt, pkt_len, 2u,
                                        GSPF_APM_PORT, sess->fsm.pending_token,
                                        GSPF_OP_SET_CFG, GAAP_GPR_CMD_TIMEOUT_MS,
                                        &sess->elapsed_ms);
    if (primary_rc != GAAP_OK) {
        sess->failed_step = GAAP_TONE_STEP_SET_CFG;
        goto fail;
    }

    /* Step 6a: Secondary MI2S TLMM pinmux (GPIO 121..124). */
    if (tops->i2s_pins_set) {
        if (tops->i2s_pins_set(tops->cookie, 1u) != 0) {
            primary_rc = GAAP_E_AMP;
            sess->failed_step = GAAP_TONE_STEP_I2S_PINS;
            goto fail;
        }
        sess->i2s_pins_active = 1u;
    }

    /* Step 6b: PRM 3.072 MHz Secondary MI2S IBIT clock request. */
    if (gspf_fsm_alloc_token(&sess->fsm, &tok) != GSPF_OK ||
        gspf_build_prm_clk_req(pkt, sizeof(pkt), GSPF_CLK_ID_SEC_MI2S_IBIT,
                               GSPF_SEC_MI2S_IBIT_3P072M, GSPF_CLK_ATTR_COUPLE_NO,
                               GSPF_CLK_ROOT_DEFAULT, sess->fsm.src_port, tok,
                               &pkt_len) != GSPF_OK) {
        primary_rc = GAAP_E_ARG;
        sess->failed_step = GAAP_TONE_STEP_PRM_CLK;
        goto fail;
    }
    sess->rx.wait_prm_rsp_op = GSPF_OP_PRM_RSP_REQ_HW_RSC;
    sess->rx.wait_prm_pid = GSPF_PID_PRM_AUDIO_HW_CLK;
    primary_rc = gaap_gpr_send_and_wait(&sess->ops_copy, st, &sess->rx, pkt, pkt_len, 4u,
                                        GSPF_PRM_PORT, tok, GSPF_OP_PRM_REQ_HW_RSC,
                                        GAAP_GPR_CMD_TIMEOUT_MS, &sess->elapsed_ms);
    if (primary_rc != GAAP_OK) {
        sess->failed_step = GAAP_TONE_STEP_PRM_CLK;
        goto fail;
    }
    sess->prm_clk_active = 1u;

    /* Step 7: APM_CMD_GRAPH_PREPARE. */
    if (gspf_fsm_begin_prepare(&sess->fsm, pkt, sizeof(pkt), &pkt_len) != GSPF_OK) {
        primary_rc = GAAP_E_STATE;
        sess->failed_step = GAAP_TONE_STEP_PREPARE;
        goto fail;
    }
    primary_rc = gaap_gpr_send_and_wait(&sess->ops_copy, st, &sess->rx, pkt, pkt_len, 2u,
                                        GSPF_APM_PORT, sess->fsm.pending_token,
                                        GSPF_OP_GRAPH_PREPARE, GAAP_GPR_CMD_TIMEOUT_MS,
                                        &sess->elapsed_ms);
    if (primary_rc != GAAP_OK) {
        sess->failed_step = GAAP_TONE_STEP_PREPARE;
        goto fail;
    }

    /* Step 8: APM_CMD_GRAPH_START. */
    if (gspf_fsm_begin_start(&sess->fsm, pkt, sizeof(pkt), &pkt_len) != GSPF_OK) {
        primary_rc = GAAP_E_STATE;
        sess->failed_step = GAAP_TONE_STEP_START;
        goto fail;
    }
    primary_rc = gaap_gpr_send_and_wait(&sess->ops_copy, st, &sess->rx, pkt, pkt_len, 2u,
                                        GSPF_APM_PORT, sess->fsm.pending_token,
                                        GSPF_OP_GRAPH_START, GAAP_GPR_CMD_TIMEOUT_MS,
                                        &sess->elapsed_ms);
    if (primary_rc != GAAP_OK) {
        sess->failed_step = GAAP_TONE_STEP_START;
        goto fail;
    }
    sess->graph_started = 1u;

    /* Step 8b: DATA_CMD_WR_SH_MEM_EP_MEDIA_FORMAT (accepted only in START state). */
    if (gspf_fsm_alloc_token(&sess->fsm, &tok) != GSPF_OK ||
        gspf_build_shmem_media_fmt(pkt, sizeof(pkt), sess->fsm.ids.shmem_inst_id,
                                   &sess->fsm.media, sess->fsm.src_port, tok,
                                   &pkt_len) != GSPF_OK) {
        primary_rc = GAAP_E_ARG;
        sess->failed_step = GAAP_TONE_STEP_MEDIA_FMT;
        goto fail;
    }
    primary_rc = gaap_gpr_send_and_wait(&sess->ops_copy, st, &sess->rx, pkt, pkt_len, 3u,
                                        sess->fsm.ids.shmem_inst_id, tok,
                                        GSPF_OP_WR_SHMEM_MEDIA_FMT,
                                        GAAP_GPR_CMD_TIMEOUT_MS, &sess->elapsed_ms);
    if (primary_rc != GAAP_OK) {
        sess->failed_step = GAAP_TONE_STEP_MEDIA_FMT;
        goto fail;
    }

    /* Step 9: Open GENI SE7 I2C4 session & snapshot boost registers (amps stay muted until audio!). */
    if (tops->amp_open(tops->cookie) != 0) {
        primary_rc = GAAP_E_AMP;
        sess->failed_step = GAAP_TONE_STEP_AMP_OPEN;
        goto fail;
    }
    sess->amp_opened = 1u;
    for (ch = 0u; ch < GSPF_AMP_CHANNELS; ch++) {
        uint8_t addr7 = gspf_amp_addr_for(ch);
        if (tops->amp_io.read_reg16(tops->amp_io.cookie, addr7,
                                    GSPF_AMP_REG_BOOST_VOLT, &sess->snap_boost[ch]) == 0) {
            sess->snap_boost_ok[ch] = 1u;
        }
    }

    sess->open = 1u;
    sess->last_error = GAAP_OK;
    gaap_checkpoint(&sess->ops_copy, "stream_open_ok", sess->smmu_cb, sess->gain_pct);
    return GAAP_OK;

fail:
    sess->last_error = primary_rc;
    (void)gaap_stream_close(&sess->ops_copy, tops, st, sess);
    return primary_rc;
}

static inline int gaap_stream_set_volume(const struct gaap_ops *ops,
    const struct gaap_tone_ops *tops, struct gaap_stream_session *sess,
    uint32_t gain_pct, uint32_t channel_mask)
{
    const struct gspf_amp_program *prog;
    if (!ops || !tops || !sess || !sess->open || sess->faulted ||
        gain_pct > GAST_MAX_GAIN_PCT ||
        channel_mask == 0u || (channel_mask & ~GSPF_CH_MASK_STEREO) != 0u) {
        return GAAP_E_ARG;
    }
    sess->gain_pct = gain_pct;
    sess->channel_mask = channel_mask;
    if (gain_pct == 0u && sess->amp_unmuted && sess->amp_opened) {
        prog = tops->amp_prog ? tops->amp_prog : gaap_default_amp_program();
        (void)gspf_amp_teardown_mute(&tops->amp_io, prog, &sess->amp_st,
                                     (uint8_t)GSPF_CH_MASK_STEREO, 0u);
        sess->amp_unmuted = 0u;
        sess->silence_ms = GAST_SILENCE_AUTOMUTE_MS;
        gaap_checkpoint(ops, "stream_vol_mute", 0u, channel_mask);
    }
    return GAAP_OK;
}

/* Poll GLINK completions and optionally submit one 20 ms (960-frame) stereo S16LE
 * period to ADSP over apps_smmu@0x15000000. Handles SIA9177 auto-unmute on
 * active audio and 500 ms auto-mute on continuous silence.
 *   apply_gain=1: scales full-scale userspace PCM via gast_convert_s16le_gain().
 *   apply_gain=0: pre-scaled bounded PCM (e.g. chime), clamped <= GAST_MAX_PEAK_ABS.
 */
static inline int gaap_stream_pump_period(const struct gaap_ops *ops,
    const struct gaap_tone_ops *tops, struct gaap_state *st,
    struct gaap_stream_session *sess, const uint8_t *in_pcm_s16le,
    uint32_t frames, int has_audio, int apply_gain, int is_eof)
{
    uint8_t pkt[GSPF_PKT_WR_BUF_V2_BYTES];
    size_t pkt_len = 0u;
    const struct gspf_amp_program *prog;
    unsigned slot;
    uint8_t *slot_va;
    uint64_t slot_pa;
    uint32_t buf_tok = 0u;
    uint32_t wait_send;
    uint32_t peak = 0u;
    int sent = 0;
    int pr;
    int silent;

    if (!ops || !gaap_ops_valid(ops) || !tops || !st || !sess ||
        !sess->open || frames > GAST_RING_PERIOD_FRAMES) {
        return GAAP_E_ARG;
    }
    if (sess->faulted) {
        return sess->last_error ? sess->last_error : GAAP_E_STATE;
    }
    prog = tops->amp_prog ? tops->amp_prog : gaap_default_amp_program();

    if (gaap_check_smp2p_fatal(ops, st)) {
        sess->faulted = 1u;
        sess->last_error = GAAP_E_ADSP_FATAL;
        if (sess->amp_opened && sess->amp_unmuted) {
            (void)gspf_amp_teardown_mute(&tops->amp_io, prog, &sess->amp_st,
                                         (uint8_t)GSPF_CH_MASK_STEREO, 0u);
            sess->amp_unmuted = 0u;
        }
        return GAAP_E_ADSP_FATAL;
    }

    pr = gat_poll(&st->transport, 64u);
    if (pr < 0) {
        st->glink_last_err = pr;
        sess->faulted = 1u;
        sess->last_error = GAAP_E_GLINK;
        if (sess->amp_opened && sess->amp_unmuted) {
            (void)gspf_amp_teardown_mute(&tops->amp_io, prog, &sess->amp_st,
                                         (uint8_t)GSPF_CH_MASK_STEREO, 0u);
            sess->amp_unmuted = 0u;
        }
        return GAAP_E_GLINK;
    }
    if (!sess->buf0_done_logged && sess->fsm.bufs_completed >= 1u) {
        sess->buf0_done_logged = 1u;
        gaap_checkpoint(ops, "stream_buf0_done", sess->fsm.bufs_completed, sess->elapsed_ms);
    }
    if (sess->rx.done_errors > 0u) {
        sess->faulted = 1u;
        sess->last_error = GAAP_E_GPR_REMOTE;
        if (sess->amp_opened && sess->amp_unmuted) {
            (void)gspf_amp_teardown_mute(&tops->amp_io, prog, &sess->amp_st,
                                         (uint8_t)GSPF_CH_MASK_STEREO, 0u);
            sess->amp_unmuted = 0u;
        }
        return GAAP_E_GPR_REMOTE;
    }

    silent = (!has_audio || !in_pcm_s16le || frames == 0u || sess->gain_pct == 0u ||
              gast_pcm_is_silent(in_pcm_s16le, frames)) ? 1 : 0;

    if (silent) {
        if (sess->silence_ms < GAST_SILENCE_AUTOMUTE_MS) {
            sess->silence_ms += 20u;
        }
        if (sess->silence_ms >= GAST_SILENCE_AUTOMUTE_MS) {
            if (sess->amp_unmuted && sess->amp_opened) {
                (void)gspf_amp_teardown_mute(&tops->amp_io, prog, &sess->amp_st,
                                             (uint8_t)GSPF_CH_MASK_STEREO, 0u);
                sess->amp_unmuted = 0u;
                gaap_checkpoint(ops, "stream_automute", sess->silence_ms,
                                (uint32_t)sess->amp_st.hard_reset_mask);
            }
            /* Parked silently while muted: zero bus/ADSP DMA churn. */
            return GAAP_OK;
        }
        if (!has_audio) {
            sess->underruns++;
        }
    } else {
        sess->silence_ms = 0u;
        if (!sess->amp_unmuted && sess->amp_opened) {
            struct gspf_amp_cfg amp_cfg;
            int arc;
            gspf_amp_default_cfg(&amp_cfg);
            amp_cfg.requested_gain_pct = sess->gain_pct;
            amp_cfg.safe_gain_cap_pct = GSPF_AMP_AUDIBLE_GAIN_CAP_PCT;
            amp_cfg.safe_boost_max = GSPF_AMP_SAFE_BOOST_MAX;
            amp_cfg.channel_mask = (uint8_t)GSPF_CH_MASK_STEREO;
            amp_cfg.clear_pori = 1u;
            arc = gspf_amp_enable_safe(&tops->amp_io, &amp_cfg, prog,
                                       GSPF_AMP_PREREQ_ALL, &sess->amp_st);
            if (arc != GSPF_OK) {
                sess->faulted = 1u;
                sess->last_error = GAAP_E_AMP;
                return GAAP_E_AMP;
            }
            sess->amp_unmuted = 1u;
            gaap_checkpoint(ops, "stream_unmute", sess->gain_pct, sess->channel_mask);
            gaap_stream_snapshot_amp_regs(ops, &tops->amp_io, sess);
        }
    }

    for (slot = 0u; slot < GAAP_TONE_DMA_SLOTS; slot++) {
        if (!sess->rx.slot_busy[slot]) {
            break;
        }
    }
    if (slot >= GAAP_TONE_DMA_SLOTS) {
        return GAAP_E_STATE;
    }

    slot_va = sess->dma_cpu + (size_t)slot * GAAP_TONE_DMA_SLOT_STRIDE;
    slot_pa = sess->dsp_addr + (uint64_t)slot * (uint64_t)GAAP_TONE_DMA_SLOT_STRIDE;

    if (silent) {
        gaap_wc_zero(slot_va, GAAP_TONE_PERIOD_BYTES);
    } else if (apply_gain) {
        if (gast_convert_s16le_gain(in_pcm_s16le, slot_va, frames, sess->gain_pct,
                                    sess->channel_mask, GAST_MAX_PEAK_ABS, &peak) != GAST_OK) {
            return GAAP_E_ARG;
        }
        if (frames < GAST_RING_PERIOD_FRAMES) {
            gaap_wc_zero(slot_va + (size_t)frames * GAST_RING_FRAME_BYTES,
                         (size_t)(GAST_RING_PERIOD_FRAMES - frames) * GAST_RING_FRAME_BYTES);
        }
    } else {
        uint32_t i;
        for (i = 0u; i < frames; i++) {
            int32_t sl = (int32_t)gast_rd_s16le(in_pcm_s16le + (size_t)i * 4u);
            int32_t sr = (int32_t)gast_rd_s16le(in_pcm_s16le + (size_t)i * 4u + 2u);
            int16_t cl = gast_clamp_s16(sl, (int32_t)GAST_MAX_PEAK_ABS);
            int16_t cr = gast_clamp_s16(sr, (int32_t)GAST_MAX_PEAK_ABS);
            uint32_t ml = (uint32_t)(cl < 0 ? -(int32_t)cl : (int32_t)cl);
            uint32_t mr = (uint32_t)(cr < 0 ? -(int32_t)cr : (int32_t)cr);
            if (ml > peak) peak = ml;
            if (mr > peak) peak = mr;
            gspf_put16(slot_va + (size_t)i * 4u, (uint16_t)cl);
            gspf_put16(slot_va + (size_t)i * 4u + 2u, (uint16_t)cr);
        }
        if (frames < GAST_RING_PERIOD_FRAMES) {
            gaap_wc_zero(slot_va + (size_t)frames * GAST_RING_FRAME_BYTES,
                         (size_t)(GAST_RING_PERIOD_FRAMES - frames) * GAST_RING_FRAME_BYTES);
        }
    }
    if (peak > sess->peak_abs) {
        sess->peak_abs = peak;
    }

    if (tops->dma_clean(tops->cookie, slot_va, GAAP_TONE_PERIOD_BYTES) != 0) {
        sess->faulted = 1u;
        sess->last_error = GAAP_E_DMA_ALLOC;
        return GAAP_E_DMA_ALLOC;
    }

    if (gspf_fsm_submit_buffer_v2(&sess->fsm, slot_pa, GAAP_TONE_PERIOD_BYTES, 0ULL,
                                  is_eof ? GSPF_WR_FLAG_EOF : 0u,
                                  pkt, sizeof(pkt), &pkt_len, &buf_tok) != GSPF_OK) {
        sess->faulted = 1u;
        sess->last_error = GAAP_E_STATE;
        return GAAP_E_STATE;
    }
    sess->rx.slot_busy[slot] = 1u;
    sess->rx.slot_tokens[slot] = buf_tok;

    for (wait_send = 0u; wait_send < 200u; wait_send++) {
        int sr = gat_send(&st->transport, pkt, pkt_len);
        if (sr == GAT_OK) {
            sent = 1;
            break;
        }
        if (sr < 0) {
            st->glink_last_err = sr;
            sess->faulted = 1u;
            sess->last_error = GAAP_E_GLINK;
            return GAAP_E_GLINK;
        }
        pr = gat_poll(&st->transport, 64u);
        if (pr < 0) {
            st->glink_last_err = pr;
            sess->faulted = 1u;
            sess->last_error = GAAP_E_GLINK;
            return GAAP_E_GLINK;
        }
        if (ops->delay_ms(ops->cookie, 1u) != 0) {
            break;
        }
        sess->elapsed_ms++;
    }
    if (!sent) {
        sess->faulted = 1u;
        sess->last_error = GAAP_E_GPR_TIMEOUT;
        return GAAP_E_GPR_TIMEOUT;
    }
    if (!sess->buf0_sent_logged && sess->fsm.bufs_submitted == 1u) {
        sess->buf0_sent_logged = 1u;
        gaap_checkpoint(ops, "stream_buf0_sent",
                        (uint32_t)(slot_pa & 0xffffffffULL), buf_tok);
    }
    sess->frames_played += (uint64_t)GAST_RING_PERIOD_FRAMES;
    (void)gat_poll(&st->transport, 64u);
    if (!sess->buf0_done_logged && sess->fsm.bufs_completed >= 1u) {
        sess->buf0_done_logged = 1u;
        gaap_checkpoint(ops, "stream_buf0_done", sess->fsm.bufs_completed, sess->elapsed_ms);
    }
    return GAAP_OK;
}

/* Bounded audible stereo verification (`audio.adsp.chime`):
 * Plays 1.8 s (86,400 frames = 90 x 20 ms) of pure-integer -12 dBFS (peak <= 8231,
 * gain=50%, boost capped at 7.0V 0x0040) stereo chord sweep:
 *   0.0..0.6 s: C5 (523 Hz) LEFT speaker only
 *   0.6..1.2 s: E5 (659 Hz) RIGHT speaker only
 *   1.2..1.8 s: C5+E5+G5 (523+659+784 Hz) STEREO L+R chord
 * Built directly on gaap_stream_open / pump_period / close with unconditional mute.
 */
static inline int gaap_play_chime(const struct gaap_ops *ops,
    const struct gaap_tone_ops *tops, struct gaap_state *st,
    struct gaap_stream_session *sess, struct gaap_tone_report *rep_out)
{
    struct gaap_tone_report rep;
    struct gast_chime_gen chime;
    uint32_t gain_pct;
    uint16_t peak_req;
    uint32_t stream_ms = 0u;
    uint32_t deadline_ms = 5000u;
    int primary_rc = GAAP_OK;
    int td_rc = GAAP_OK;
    unsigned ch;

    gaap_zero(&rep, sizeof(rep));
    if (!ops || !gaap_ops_valid(ops) || !tops || !st || !sess) {
        rep.rc = GAAP_E_ARG;
        rep.failed_step = GAAP_TONE_STEP_GATE;
        if (rep_out) *rep_out = rep;
        return GAAP_E_ARG;
    }

    gain_pct = tops->amp_gain_pct ? tops->amp_gain_pct : GAST_CHIME_GAIN_PCT;
    peak_req = tops->peak_amp ? tops->peak_amp : (uint16_t)GAST_MAX_PEAK_ABS;
    if (gain_pct > GAST_MAX_GAIN_PCT || peak_req > GAST_MAX_PEAK_ABS ||
        gast_chime_init(&chime, peak_req) != GAST_OK) {
        rep.rc = GAAP_E_ARG;
        rep.failed_step = GAAP_TONE_STEP_GATE;
        if (rep_out) *rep_out = rep;
        return GAAP_E_ARG;
    }
    rep.freq_hz = GAST_CHIME_FREQ_C5_HZ;
    rep.amp_gain_pct = (uint8_t)gain_pct;

    primary_rc = gaap_stream_open(ops, tops, st, gain_pct, GSPF_CH_MASK_STEREO, sess);
    if (primary_rc != GAAP_OK) {
        rep.rc = primary_rc;
        rep.failed_step = sess->failed_step ? sess->failed_step : GAAP_TONE_STEP_GATE;
        rep.remote_status = sess->rx.remote_status;
        rep.smmu_mapped = sess->smmu_active || sess->smmu_restored ? 1u : 0u;
        rep.smmu_cb = (uint8_t)sess->smmu_cb;
        rep.smmu_fsr = sess->smmu_fsr;
        rep.smmu_restored = sess->smmu_restored;
        rep.dma_pinned = sess->dma_pinned;
        if (rep_out) *rep_out = rep;
        return primary_rc;
    }
    rep.spf_ready = 1u;

    gaap_checkpoint(ops, "chime_stream_start", chime.total_frames, (uint32_t)chime.peak_amp);
    while (chime.rendered_frames < chime.total_frames || sess->fsm.bufs_in_flight > 0u) {
        int made_progress = 0;

        while (chime.rendered_frames < chime.total_frames &&
               gaap_stream_free_slots(sess) > 0u) {
            uint32_t frames_w = 0u;
            uint32_t pl = 0u;
            uint32_t pr_v = 0u;
            int eof;
            int prc;
            if (gast_chime_render_s16le(&chime, sess->stage_pcm, sizeof(sess->stage_pcm),
                                        &frames_w, &pl, &pr_v) != GAST_OK || frames_w == 0u) {
                primary_rc = GAAP_E_STATE;
                rep.failed_step = GAAP_TONE_STEP_STREAM;
                goto done;
            }
            eof = (chime.rendered_frames >= chime.total_frames) ? 1 : 0;
            prc = gaap_stream_pump_period(ops, tops, st, sess, sess->stage_pcm,
                                          frames_w, 1, 0, eof);
            if (prc != GAAP_OK) {
                primary_rc = prc;
                rep.failed_step = (prc == GAAP_E_AMP) ?
                                  GAAP_TONE_STEP_AMP_ENABLE : GAAP_TONE_STEP_STREAM;
                goto done;
            }
            made_progress = 1;
        }

        if (gaap_check_smp2p_fatal(ops, st)) {
            primary_rc = GAAP_E_ADSP_FATAL;
            rep.failed_step = GAAP_TONE_STEP_STREAM;
            goto done;
        }
        {
            int poll_r = gat_poll(&st->transport, 64u);
            if (poll_r < 0) {
                st->glink_last_err = poll_r;
                primary_rc = GAAP_E_GLINK;
                rep.failed_step = GAAP_TONE_STEP_STREAM;
                goto done;
            }
        }
        if (sess->rx.done_errors > 0u) {
            primary_rc = GAAP_E_GPR_REMOTE;
            rep.failed_step = GAAP_TONE_STEP_STREAM;
            goto done;
        }
        if (chime.rendered_frames >= chime.total_frames && sess->fsm.bufs_in_flight == 0u) {
            break;
        }
        if (!made_progress) {
            if (stream_ms >= deadline_ms) {
                primary_rc = GAAP_E_GPR_TIMEOUT;
                rep.failed_step = GAAP_TONE_STEP_STREAM;
                goto done;
            }
            if (ops->delay_ms(ops->cookie, 1u) != 0) {
                primary_rc = GAAP_E_GPR_TIMEOUT;
                rep.failed_step = GAAP_TONE_STEP_STREAM;
                goto done;
            }
            stream_ms++;
        }
    }
    gaap_checkpoint(ops, "chime_stream_done", chime.rendered_frames, sess->fsm.bufs_completed);

done:
    rep.amp_enabled = (sess->amp_st.i2c_writes > 0u && sess->amp_st.last_error == 0u) ? 1u : 0u;
    rep.amp_rc = (int32_t)sess->amp_st.last_error;
    rep.prm_clk_on = sess->prm_clk_active;
    rep.i2s_pins_on = sess->i2s_pins_active;
    rep.smmu_mapped = sess->smmu_active ? 1u : 0u;
    rep.smmu_cb = (uint8_t)sess->smmu_cb;
    rep.smmu_slots = sess->smmu_slots;
    rep.mem_map_handle = sess->fsm.mem_map_handle;
    rep.shmem_mapped = sess->shmem_mapped;
    rep.graph_opened = sess->graph_opened;
    rep.graph_started = sess->graph_started;

    td_rc = gaap_stream_close(ops, tops, st, sess);

    rep.elapsed_ms = sess->elapsed_ms + stream_ms;
    rep.frames_rendered = chime.rendered_frames;
    rep.bufs_submitted = sess->fsm.bufs_submitted;
    rep.bufs_completed = sess->fsm.bufs_completed;
    rep.peak_abs = sess->peak_abs;
    rep.remote_status = sess->rx.remote_status;
    rep.graph_closed = sess->graph_closed;
    rep.shmem_unmapped = sess->shmem_unmapped;
    rep.smmu_fsr = sess->smmu_fsr;
    rep.smmu_restored = sess->smmu_restored;
    rep.dma_pinned = sess->dma_pinned;
    rep.amp_muted = sess->amp_muted_ok;
    rep.amp_hard_reset_mask = sess->amp_st.hard_reset_mask;
    rep.amp_session_closed = sess->amp_session_closed;
    for (ch = 0u; ch < GSPF_AMP_CHANNELS; ch++) {
        rep.amp_id[ch] = sess->amp_st.chip_id[ch];
        rep.amp_fault_before[ch] = sess->amp_st.faults_before[ch];
        rep.amp_fault_after[ch] = sess->amp_st.faults_after[ch];
    }
    rep.transport_err = st->transport.error;
    rep.rx_data_cmds = st->transport.rx_data_cmds;
    rep.unmatched_pkts = sess->rx.unmatched_pkts;
    rep.accepted_evts = sess->rx.accepted_evts;
    rep.rx_cmd_mask = st->transport.rx_cmd_mask;
    rep.local_intent = (uint8_t)(st->transport.local_intent != 0u);
    if (st->transport.tx.head && st->transport.tx.tail) {
        rep.tx_head = *st->transport.tx.head;
        rep.tx_tail = *st->transport.tx.tail;
    }
    if (st->transport.rx.head && st->transport.rx.tail) {
        rep.rx_head = *st->transport.rx.head;
        rep.rx_tail = *st->transport.rx.tail;
    }
    rep.teardown_rc = td_rc;
    if (primary_rc != GAAP_OK) {
        rep.rc = primary_rc;
    } else if (td_rc != GAAP_OK) {
        rep.rc = td_rc;
        rep.failed_step = GAAP_TONE_STEP_TEARDOWN;
    } else {
        rep.rc = GAAP_OK;
    }
    if (rep_out) {
        *rep_out = rep;
    }
    return rep.rc;
}

/* Cleanly shut down running ADSP:
 *   1. Graceful SMP2P stop request (outbound item 429 BIT(0)) + wait for
 *      inbound item 443 stop-ack (BIT(3)) up to 1000 ms + clear BIT(0).
 *   2. Reverse-order PAS_SHUTDOWN(1) then PAS_SHUTDOWN(36) with up to 4096
 *      QCOM_SCM_INTERRUPTED resumes.
 *   3. AOP QMP load_state=off, metadata release, SMEM unmap.
 */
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
    st->smp2p_stop_sent = 0u;
    st->smp2p_stop_acked = 0u;

    /* Step 1: Graceful SMP2P stop handshake before PAS_SHUTDOWN(1). */
    if (st->running && st->smem_mapped && st->smem_part.base && !st->smp2p_fatal) {
        volatile void *out_ptr = NULL;
        size_t out_bytes = 0u;
        if (gat_smem_get(&st->smem_part, GSPP_SMEM_ADSP_SMP2P_OUT, &out_ptr, &out_bytes) == GAT_OK) {
            struct gaap_transport_ctx tctx = { ops, st, NULL };
            if (gat_smp2p_set_outbound(out_ptr, out_bytes, GAT_SMP2P_OUT_STOP,
                                       GAT_SMP2P_OUT_STOP, gaap_t_barrier, &tctx) == GAT_OK &&
                gaap_mmio_write_checked(ops, st, GAAP_IPCC_SEND_PHYS, GAAP_IPCC_ADSP_SMP2P) == GAAP_OK) {
                uint32_t ms;
                ops->barrier(ops->cookie);
                st->smp2p_stop_sent = 1u;
                gaap_checkpoint(ops, "smp2p_stop_req", GAT_SMP2P_OUT_STOP, GAAP_SMP2P_STOP_TIMEOUT_MS);
                for (ms = 0u; ms < GAAP_SMP2P_STOP_TIMEOUT_MS; ms++) {
                    volatile void *in_ptr = NULL;
                    size_t in_bytes = 0u;
                    uint32_t s_val = 0u;
                    uint32_t s_fl = 0u;
                    ops->barrier(ops->cookie);
                    if (gat_smem_get(&st->smem_part, GSPP_SMEM_ADSP_SMP2P_IN, &in_ptr, &in_bytes) == GAT_OK &&
                        gat_smp2p_slave(in_ptr, in_bytes, &s_val, &s_fl) == GAT_OK) {
                        st->smp2p_state = s_val;
                        st->smp2p_flags = s_fl;
                        if ((s_val & GAT_SMP2P_STOP_ACK) != 0u) {
                            st->smp2p_stop_acked = 1u;
                            break;
                        }
                        if ((s_val & GAT_SMP2P_FATAL) != 0u) {
                            st->smp2p_fatal = 1u;
                            gaap_read_crash_reason(st);
                            break;
                        }
                    }
                    if (ops->delay_ms(ops->cookie, 1u) != 0) {
                        break;
                    }
                }
                (void)gat_smp2p_set_outbound(out_ptr, out_bytes, GAT_SMP2P_OUT_STOP,
                                             0u, gaap_t_barrier, &tctx);
                (void)gaap_mmio_write_checked(ops, st, GAAP_IPCC_SEND_PHYS, GAAP_IPCC_ADSP_SMP2P);
                ops->barrier(ops->cookie);
                gaap_checkpoint(ops, "smp2p_stop_ack", (uint32_t)st->smp2p_stop_acked, ms);
            }
        }
    }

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
    gspp_fmt_puts(&f, " intents=");
    gspp_fmt_u64(&f, st ? st->glink_remote_intents : 0u);
    gspp_fmt_puts(&f, " terr=");
    gspp_fmt_i32(&f, st ? st->glink_last_err : 0);
    gspp_fmt_puts(&f, " stop_ack=");
    gspp_fmt_u64(&f, st ? st->smp2p_stop_acked : 0u);
    if (st && st->crash_msg_present) {
        gspp_fmt_puts(&f, " crash=");
        gspp_fmt_puts(&f, st->crash_msg);
    }
    return gspp_fmt_finish(&f);
}

static inline size_t giulia_audio_adsp_format_spf(
    const struct gaap_spf_report *r, char *buf, size_t cap)
{
    struct gspp_fmt f = { buf, cap, 0u };
    if (!buf || cap == 0u) {
        return 0u;
    }
    gspp_fmt_puts(&f, "GIULIA AUDIO ADSP SPF: rc=");
    gspp_fmt_i32(&f, r ? r->rc : GAAP_E_ARG);
    gspp_fmt_puts(&f, " glink=");
    gspp_fmt_u64(&f, r ? r->glink_ready : 0u);
    gspp_fmt_puts(&f, " spf=");
    gspp_fmt_u64(&f, r ? r->spf_ready : 0u);
    gspp_fmt_puts(&f, " spf_st=");
    gspp_fmt_u64(&f, r ? r->spf_status : 0u);
    gspp_fmt_puts(&f, " spf_err=");
    gspp_fmt_u64(&f, r ? r->spf_error : 0u);
    gspp_fmt_puts(&f, " q=");
    gspp_fmt_u64(&f, r ? r->queries_sent : 0u);
    gspp_fmt_puts(&f, " rx_b=");
    gspp_fmt_u64(&f, r ? r->rx_bytes : 0u);
    gspp_fmt_puts(&f, " rx_pkts=");
    gspp_fmt_u64(&f, r ? r->rx_pkts : 0u);
    gspp_fmt_puts(&f, " rxd=");
    gspp_fmt_u64(&f, r ? r->rx_data_cmds : 0u);
    gspp_fmt_puts(&f, " li=");
    gspp_fmt_u64(&f, r ? r->local_intent : 0u);
    gspp_fmt_puts(&f, " rcid=");
    gspp_fmt_u64(&f, r ? r->rcid : 0u);
    gspp_fmt_puts(&f, " rx_f=");
    gspp_fmt_u64(&f, r ? r->rx_frames : 0u);
    gspp_fmt_puts(&f, " intents=");
    gspp_fmt_u64(&f, r ? r->remote_intents : 0u);
    gspp_fmt_puts(&f, " imax=");
    gspp_fmt_u64(&f, r ? r->max_intent_bytes : 0u);
    gspp_fmt_puts(&f, " terr=");
    gspp_fmt_i32(&f, r ? r->transport_err : 0);
    gspp_fmt_puts(&f, " cmask=");
    gspp_fmt_hex64(&f, r ? r->rx_cmd_mask : 0u);
    gspp_fmt_puts(&f, " lcmd=");
    gspp_fmt_u64(&f, r ? r->last_rx_cmd : 0u);
    gspp_fmt_putc(&f, ':');
    gspp_fmt_u64(&f, r ? r->last_rx_cid : 0u);
    gspp_fmt_putc(&f, ':');
    gspp_fmt_u64(&f, r ? r->last_rx_p2 : 0u);
    gspp_fmt_puts(&f, " tx=");
    gspp_fmt_u64(&f, r ? r->tx_head : 0u);
    gspp_fmt_putc(&f, '/');
    gspp_fmt_u64(&f, r ? r->tx_tail : 0u);
    gspp_fmt_puts(&f, " rx=");
    gspp_fmt_u64(&f, r ? r->rx_head : 0u);
    gspp_fmt_putc(&f, '/');
    gspp_fmt_u64(&f, r ? r->rx_tail : 0u);
    gspp_fmt_puts(&f, " op=");
    gspp_fmt_hex64(&f, r ? r->last_gpr_opcode : 0u);
    gspp_fmt_puts(&f, " ms=");
    gspp_fmt_u64(&f, r ? r->elapsed_ms : 0u);
    return gspp_fmt_finish(&f);
}

static inline size_t giulia_audio_adsp_format_spf_diag(
    const struct gaap_spf_report *r, char *buf, size_t cap)
{
    struct gspp_fmt f = { buf, cap, 0u };
    unsigned wi;
    if (!buf || cap == 0u) {
        return 0u;
    }
    gspp_fmt_puts(&f, "GIULIA AUDIO ADSP GLINK: open_n=");
    gspp_fmt_u64(&f, r ? r->open_ch_count : 0u);
    gspp_fmt_puts(&f, " chs=");
    gspp_fmt_puts(&f, (r && r->ch_names[0] != '\0') ? r->ch_names : "-");
    if (r && r->last_rx_data_len > 0u) {
        gspp_fmt_puts(&f, " rx_len=");
        gspp_fmt_u64(&f, r->last_rx_data_len);
        gspp_fmt_puts(&f, " hdr=");
        for (wi = 0u; wi < 8u; wi++) {
            if (wi > 0u) {
                gspp_fmt_putc(&f, ',');
            }
            gspp_fmt_hex64(&f, r->last_rx_hdr[wi]);
        }
    }
    return gspp_fmt_finish(&f);
}

static inline size_t giulia_audio_adsp_format_tone(
    const struct gaap_tone_report *r, char *buf, size_t cap)
{
    struct gspp_fmt f = { buf, cap, 0u };
    if (!buf || cap == 0u) {
        return 0u;
    }
    gspp_fmt_puts(&f, "GIULIA AUDIO ADSP TONE: rc=");
    gspp_fmt_i32(&f, r ? r->rc : GAAP_E_ARG);
    gspp_fmt_puts(&f, " step=");
    gspp_fmt_u64(&f, r ? r->failed_step : 0u);
    gspp_fmt_puts(&f, " spf=");
    gspp_fmt_u64(&f, r ? r->spf_ready : 0u);
    gspp_fmt_puts(&f, " map=");
    gspp_fmt_u64(&f, r ? r->shmem_mapped : 0u);
    gspp_fmt_puts(&f, " open=");
    gspp_fmt_u64(&f, r ? r->graph_opened : 0u);
    gspp_fmt_puts(&f, " start=");
    gspp_fmt_u64(&f, r ? r->graph_started : 0u);
    gspp_fmt_puts(&f, " close=");
    gspp_fmt_u64(&f, r ? r->graph_closed : 0u);
    gspp_fmt_puts(&f, " unmap=");
    gspp_fmt_u64(&f, r ? r->shmem_unmapped : 0u);
    gspp_fmt_puts(&f, " pin=");
    gspp_fmt_u64(&f, r ? r->dma_pinned : 0u);
    gspp_fmt_puts(&f, " frames=");
    gspp_fmt_u64(&f, r ? r->frames_rendered : 0u);
    gspp_fmt_puts(&f, " bufs=");
    gspp_fmt_u64(&f, r ? r->bufs_completed : 0u);
    gspp_fmt_putc(&f, '/');
    gspp_fmt_u64(&f, r ? r->bufs_submitted : 0u);
    gspp_fmt_puts(&f, " peak=");
    gspp_fmt_u64(&f, r ? r->peak_abs : 0u);
    gspp_fmt_puts(&f, " hz=");
    gspp_fmt_u64(&f, r ? r->freq_hz : 0u);
    gspp_fmt_puts(&f, " amp(rc=");
    gspp_fmt_i32(&f, r ? r->amp_rc : 0);
    gspp_fmt_puts(&f, ",en=");
    gspp_fmt_u64(&f, r ? r->amp_enabled : 0u);
    gspp_fmt_puts(&f, ",mute=");
    gspp_fmt_u64(&f, r ? r->amp_muted : 0u);
    gspp_fmt_puts(&f, ",rst=");
    gspp_fmt_hex64(&f, r ? r->amp_hard_reset_mask : 0u);
    gspp_fmt_puts(&f, ",gain=");
    gspp_fmt_u64(&f, r ? r->amp_gain_pct : 0u);
    gspp_fmt_puts(&f, "%,id=");
    gspp_fmt_hex64(&f, r ? r->amp_id[0] : 0u);
    gspp_fmt_putc(&f, '/');
    gspp_fmt_hex64(&f, r ? r->amp_id[1] : 0u);
    gspp_fmt_puts(&f, ",flt=");
    gspp_fmt_hex64(&f, r ? r->amp_fault_after[0] : 0u);
    gspp_fmt_putc(&f, '/');
    gspp_fmt_hex64(&f, r ? r->amp_fault_after[1] : 0u);
    gspp_fmt_puts(&f, ") rstat=");
    gspp_fmt_hex64(&f, r ? r->remote_status : 0u);
    gspp_fmt_puts(&f, " td=");
    gspp_fmt_i32(&f, r ? r->teardown_rc : 0);
    gspp_fmt_puts(&f, " ms=");
    gspp_fmt_u64(&f, r ? r->elapsed_ms : 0u);
    return gspp_fmt_finish(&f);
}

static inline size_t giulia_audio_adsp_format_tone_diag(
    const struct gaap_tone_report *r, char *buf, size_t cap)
{
    struct gspp_fmt f = { buf, cap, 0u };
    unsigned wi;
    if (!buf || cap == 0u) {
        return 0u;
    }
    gspp_fmt_puts(&f, "GIULIA AUDIO ADSP TONE GLINK: prm=");
    gspp_fmt_u64(&f, r ? r->prm_clk_on : 0u);
    gspp_fmt_puts(&f, " pins=");
    gspp_fmt_u64(&f, r ? r->i2s_pins_on : 0u);
    gspp_fmt_puts(&f, " smmu=");
    gspp_fmt_u64(&f, r ? r->smmu_mapped : 0u);
    gspp_fmt_puts(&f, " cb=");
    gspp_fmt_u64(&f, r ? r->smmu_cb : 0u);
    gspp_fmt_puts(&f, " fsr=");
    gspp_fmt_hex64(&f, r ? r->smmu_fsr : 0u);
    gspp_fmt_puts(&f, " li=");
    gspp_fmt_u64(&f, r ? r->local_intent : 0u);
    gspp_fmt_puts(&f, " rxd=");
    gspp_fmt_u64(&f, r ? r->rx_data_cmds : 0u);
    gspp_fmt_puts(&f, " acc=");
    gspp_fmt_u64(&f, r ? r->accepted_evts : 0u);
    gspp_fmt_puts(&f, " unm=");
    gspp_fmt_u64(&f, r ? r->unmatched_pkts : 0u);
    gspp_fmt_puts(&f, " terr=");
    gspp_fmt_i32(&f, r ? r->transport_err : 0);
    gspp_fmt_puts(&f, " cmask=");
    gspp_fmt_hex64(&f, r ? r->rx_cmd_mask : 0u);
    gspp_fmt_puts(&f, " tx=");
    gspp_fmt_u64(&f, r ? r->tx_head : 0u);
    gspp_fmt_putc(&f, '/');
    gspp_fmt_u64(&f, r ? r->tx_tail : 0u);
    gspp_fmt_puts(&f, " rx=");
    gspp_fmt_u64(&f, r ? r->rx_head : 0u);
    gspp_fmt_putc(&f, '/');
    gspp_fmt_u64(&f, r ? r->rx_tail : 0u);
    if (r && r->last_rx_data_len > 0u) {
        gspp_fmt_puts(&f, " rx_len=");
        gspp_fmt_u64(&f, r->last_rx_data_len);
        gspp_fmt_puts(&f, " hdr=");
        for (wi = 0u; wi < 8u; wi++) {
            if (wi > 0u) {
                gspp_fmt_putc(&f, ',');
            }
            gspp_fmt_hex64(&f, r->last_rx_hdr[wi]);
        }
    }
    return gspp_fmt_finish(&f);
}

static inline size_t giulia_audio_adsp_format_chime(
    const struct gaap_tone_report *r, char *buf, size_t cap)
{
    struct gspp_fmt f = { buf, cap, 0u };
    if (!buf || cap == 0u) {
        return 0u;
    }
    gspp_fmt_puts(&f, "GIULIA AUDIO ADSP CHIME: rc=");
    gspp_fmt_i32(&f, r ? r->rc : GAAP_E_ARG);
    gspp_fmt_puts(&f, " step=");
    gspp_fmt_u64(&f, r ? r->failed_step : 0u);
    gspp_fmt_puts(&f, " notes=C5L,E5R,CEG5LR frames=");
    gspp_fmt_u64(&f, r ? r->frames_rendered : 0u);
    gspp_fmt_puts(&f, " bufs=");
    gspp_fmt_u64(&f, r ? r->bufs_completed : 0u);
    gspp_fmt_putc(&f, '/');
    gspp_fmt_u64(&f, r ? r->bufs_submitted : 0u);
    gspp_fmt_puts(&f, " peak=");
    gspp_fmt_u64(&f, r ? r->peak_abs : 0u);
    gspp_fmt_puts(&f, " smmu=");
    gspp_fmt_u64(&f, r ? r->smmu_mapped : 0u);
    gspp_fmt_puts(&f, " cb=");
    gspp_fmt_u64(&f, r ? r->smmu_cb : 0u);
    gspp_fmt_puts(&f, " fsr=");
    gspp_fmt_hex64(&f, r ? r->smmu_fsr : 0u);
    gspp_fmt_puts(&f, " amp(en=");
    gspp_fmt_u64(&f, r ? r->amp_enabled : 0u);
    gspp_fmt_puts(&f, ",mute=");
    gspp_fmt_u64(&f, r ? r->amp_muted : 0u);
    gspp_fmt_puts(&f, ",gain=");
    gspp_fmt_u64(&f, r ? r->amp_gain_pct : 0u);
    gspp_fmt_puts(&f, "%,id=");
    gspp_fmt_hex64(&f, r ? r->amp_id[0] : 0u);
    gspp_fmt_putc(&f, '/');
    gspp_fmt_hex64(&f, r ? r->amp_id[1] : 0u);
    gspp_fmt_puts(&f, ",flt=");
    gspp_fmt_hex64(&f, r ? r->amp_fault_after[0] : 0u);
    gspp_fmt_putc(&f, '/');
    gspp_fmt_hex64(&f, r ? r->amp_fault_after[1] : 0u);
    gspp_fmt_puts(&f, ") td=");
    gspp_fmt_i32(&f, r ? r->teardown_rc : 0);
    gspp_fmt_puts(&f, " ms=");
    gspp_fmt_u64(&f, r ? r->elapsed_ms : 0u);
    return gspp_fmt_finish(&f);
}

#endif /* GIULIA_AUDIO_ADSP_PAS_H */
