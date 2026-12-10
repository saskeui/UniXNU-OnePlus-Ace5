/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SM8650 (giulia / OnePlus Ace 5) shared, strictly read-only platform prober:
 *   1. Qualcomm SCM SMC64 PAS capability queries (PAS_IS_SUPPORTED &
 *      INFO_IS_CALL_AVAIL) for ADSP (1/36), MPSS (4/38), GPU ZAP (13),
 *      Venus/Iris VPU (9), IPA FW (15), and CDSP (18/37).
 *   2. SMEM (0x81d00000 / 0x200000) TOC, private/global partition headers,
 *      SMP2P inbound/outbound state (including UEFI FULL_ADSP already-running
 *      evidence), and GLINK descriptor/FIFO presence inspection.
 *   3. IPCC MPROC (0x00406000 / 0x1000, inside 0x00400000 top aperture) and
 *      TCSR SMEM hardware spinlock #3 (0x01f43000) read-only inspection.
 *
 * Verified hardware & ABI evidence:
 *   - OnePlus Ace 5 live runtime.dts & UEFI MemoryMapLib.c:
 *       smem_region@81d00000 (reg 0x81d00000 / 0x200000, hwlocks <0x02 0x03>)
 *       gunyah_hyp_region@80000000 (reg 0x80000000 / 0x00e00000) -- MUST NEVER
 *         be probed (note: legacy 0x80900000 falls inside Gunyah hyp RAM!).
 *       qcom,ipcc@406000 (reg 0x406000 / 0x1000, SPI 229 / INTID 261)
 *       qcom,smp2p-adsp  (remote_pid=2, smem in=443/0x1bb, out=429/0x1ad)
 *       qcom,smp2p-modem (remote_pid=1, smem in=435/0x1b3, out=428/0x1ac)
 *       qcom,smp2p-cdsp  (remote_pid=5, smem in=94/0x5e,   out=432/0x1b0)
 *   - OnePlusOSS/android_kernel_oneplus_sm8650 @ d763ed47deec55451366c1187f813f2f309d88a7:
 *       drivers/firmware/qcom_scm{,-smc}.c: QCOM_SCM_SVC_INFO=0x06,
 *         QCOM_SCM_INFO_IS_CALL_AVAIL=0x01 (SiP 0x02000601),
 *         QCOM_SCM_SVC_PIL=0x02, QCOM_SCM_PIL_PAS_IS_SUPPORTED=0x07
 *         (SiP 0x02000207, SMC64 STD 0x42000207).
 *       drivers/soc/qcom/{smem.c,smp2p.c}, drivers/mailbox/qcom-ipcc.c.
 *
 * Pure freestanding C11/C++14, zero floating point (-mgeneral-regs-only),
 * zero heap allocation, zero device/memory writes, zero subsystem resets.
 */
#ifndef GIULIA_SCM_PAS_PROBE_H
#define GIULIA_SCM_PAS_PROBE_H
#include <stddef.h>
#include <stdint.h>
#ifndef UINT64_C
#define UINT64_C(x) x##ULL
#endif
#include "giulia_scm.h"

/* Verified SM8650 (giulia) physical apertures (runtime.dts & MemoryMapLib.c). */
#define GSPP_GUNYAH_HYP_PHYS        0x80000000ULL
#define GSPP_GUNYAH_HYP_BYTES       0x00e00000u /* 14 MiB; contains legacy 0x80900000! */
#define GSPP_SMEM_PHYS              0x81d00000ULL
#define GSPP_SMEM_BYTES             0x00200000u /* 2 MiB */
#define GSPP_SMEM_TOC_TAIL_BYTES    4096u
#define GSPP_SMEM_TOC_MAX_ENTRIES   84u         /* (4096 - 32) / 48 */
#define GSPP_SMEM_TOC_MAGIC         0x434f5424u /* "$TOC" */
#define GSPP_SMEM_PRT_MAGIC         0x54525024u /* "$PRT" */
#define GSPP_SMEM_ITEM_MAGIC        0xa5a5u
#define GSPP_SMEM_GLOBAL_HOST       0xfffeu

#define GSPP_IPCC_TOP_PHYS          0x00400000ULL
#define GSPP_IPCC_TOP_BYTES         0x00100000u
#define GSPP_IPCC_MPROC_PHYS        0x00406000ULL
#define GSPP_IPCC_MPROC_BYTES       0x1000u
#define GSPP_IPCC_REG_VERSION       0x00u
#define GSPP_IPCC_REG_ID            0x04u
#define GSPP_IPCC_REG_CONFIG        0x08u
#define GSPP_IPCC_REG_RECV_ID       0x10u
#define GSPP_IPCC_CFG_CLEAR_ON_RD   (1u << 0)
#define GSPP_IPCC_NO_PENDING_IRQ    0xffffffffu
#define GSPP_TCSR_SMEM_HWLOCK_PHYS  0x01f43000ULL

/* Verified Qualcomm SCM SMC64 function & SiP call IDs (read-only queries only). */
#define GSPP_SMC_INFO_AVAIL_FAST    0xc2000601u
#define GSPP_SMC_INFO_AVAIL_STD     0x42000601u
#define GSPP_SMC_PAS_SUPPORTED_STD  0x42000207u

#define GSPP_SIP_INFO_AVAIL         0x02000601u
#define GSPP_SIP_PIL_INIT           0x02000201u
#define GSPP_SIP_PIL_MEM_SETUP      0x02000202u
#define GSPP_SIP_PIL_AUTH_RESET     0x02000205u
#define GSPP_SIP_PIL_SHUTDOWN       0x02000206u
#define GSPP_SIP_PIL_IS_SUPPORTED   0x02000207u
#define GSPP_SIP_PIL_RESV_MEM       0x02000209u

/* Bitmask of PIL calls reported available by INFO_IS_CALL_AVAIL (read-only). */
#define GSPP_PIL_AVAIL_INIT         (1u << 0)
#define GSPP_PIL_AVAIL_MEM_SETUP    (1u << 1)
#define GSPP_PIL_AVAIL_AUTH_RESET   (1u << 2)
#define GSPP_PIL_AVAIL_SHUTDOWN     (1u << 3)
#define GSPP_PIL_AVAIL_SUPPORTED    (1u << 4)
#define GSPP_PIL_AVAIL_RESV_MEM     (1u << 5)

/* Verified SM8650 Peripheral Authentication Service (PAS) subsystem IDs. */
#define GSPP_PAS_ADSP               1u
#define GSPP_PAS_MPSS               4u
#define GSPP_PAS_IRIS_VPU           9u
#define GSPP_PAS_GPU_ZAP            13u
#define GSPP_PAS_IPA_FW             15u
#define GSPP_PAS_CDSP               18u
#define GSPP_PAS_ADSP_DTB           36u
#define GSPP_PAS_CDSP_DTB           37u
#define GSPP_PAS_MPSS_DTB           38u
#define GSPP_PAS_TARGET_COUNT       9u
#define GSPP_PAS_MASK_ALL           ((1u << GSPP_PAS_TARGET_COUNT) - 1u)

/* Verified SM8650 SMEM host IDs and SMP2P / GLINK item IDs (runtime.dts). */
#define GSPP_HOST_AP                0u
#define GSPP_HOST_MPSS              1u
#define GSPP_HOST_ADSP              2u
#define GSPP_HOST_CDSP              5u

#define GSPP_SMEM_GLINK_DESC        478u
#define GSPP_SMEM_GLINK_TX          479u
#define GSPP_SMEM_GLINK_RX          480u
#define GSPP_SMEM_ADSP_SMP2P_IN     443u /* 0x1bb */
#define GSPP_SMEM_ADSP_SMP2P_OUT    429u /* 0x1ad */
#define GSPP_SMEM_ADSP_CRASH        423u
#define GSPP_SMEM_MPSS_SMP2P_IN     435u /* 0x1b3 */
#define GSPP_SMEM_MPSS_SMP2P_OUT    428u /* 0x1ac */
#define GSPP_SMEM_MPSS_CRASH        421u
#define GSPP_SMEM_CDSP_SMP2P_IN     94u  /* 0x05e */
#define GSPP_SMEM_CDSP_SMP2P_OUT    432u /* 0x1b0 */

#define GSPP_SMP2P_MAGIC            0x504d5324u /* "$SMP" */
#define GSPP_SMP2P_BYTES            340u
#define GSPP_SMP2P_MAX_ENTRIES      16u
#define GSPP_SMP2P_BIT_FATAL        (1u << 0)
#define GSPP_SMP2P_BIT_READY        (1u << 1)
#define GSPP_SMP2P_BIT_HANDOVER     (1u << 2)
#define GSPP_SMP2P_BIT_STOP_ACK     (1u << 3)
#define GSPP_SMP2P_BIT_SHUTDOWN_ACK (1u << 7)

enum gspp_error {
    GSPP_OK              = 0,
    GSPP_E_ARG           = -1,
    GSPP_E_HYP_OVERLAP   = -2,
    GSPP_E_IO            = -3,
    GSPP_E_FORMAT        = -4,
    GSPP_E_CONVENTION    = -5,
    GSPP_E_UNAVAILABLE   = -6,
    GSPP_E_QUARANTINED   = -7,
    GSPP_E_DENIED_PAS    = -8
};

/* Observational remoteproc evidence from SMEM/SMP2P (NOT a cold-boot proof). */
enum gspp_boot_evidence {
    GSPP_BOOT_NONE                 = 0u,
    GSPP_BOOT_UEFI_OR_PRIOR_ACTIVE = 1u,
    GSPP_BOOT_FATAL_LATCHED        = 2u,
    GSPP_BOOT_STOPPED_ACK          = 3u
};

struct gspp_pas_target {
    const char *name;
    uint64_t reserved_phys;
    uint32_t reserved_bytes;
    uint32_t pas_id;
};

static inline const struct gspp_pas_target *gspp_pas_target_at(unsigned index)
{
    static const struct gspp_pas_target targets[GSPP_PAS_TARGET_COUNT] = {
        { "adsp",     0x9df00000ULL, 0x05280000u, GSPP_PAS_ADSP     },
        { "adsp_dtb", 0x9de80000ULL, 0x00080000u, GSPP_PAS_ADSP_DTB },
        { "mpss",     0x8bc00000ULL, 0x0f400000u, GSPP_PAS_MPSS     },
        { "mpss_dtb", 0x9b000000ULL, 0x00080000u, GSPP_PAS_MPSS_DTB },
        { "gpu_zap",  0x9b09a000ULL, 0x00002000u, GSPP_PAS_GPU_ZAP  },
        { "iris_vpu", 0x9bb00000ULL, 0x00800000u, GSPP_PAS_IRIS_VPU },
        { "ipa_fw",   0x9b080000ULL, 0x00010000u, GSPP_PAS_IPA_FW   },
        { "cdsp",     0x9ca00000ULL, 0x01400000u, GSPP_PAS_CDSP     },
        { "cdsp_dtb", 0x9de00000ULL, 0x00080000u, GSPP_PAS_CDSP_DTB }
    };
    if (index >= GSPP_PAS_TARGET_COUNT) {
        return NULL;
    }
    return &targets[index];
}

static inline int gspp_pas_index_for_id(uint32_t pas_id)
{
    for (unsigned i = 0u; i < GSPP_PAS_TARGET_COUNT; i++) {
        const struct gspp_pas_target *t = gspp_pas_target_at(i);
        if (t && t->pas_id == pas_id) {
            return (int)i;
        }
    }
    return -1;
}

/* Strictly read-only SCM transport callbacks. */
struct gspp_smc_ops {
    void *cookie;
    int (*call)(void *cookie, struct ggs_regs *regs);
    int (*delay_ms)(void *cookie, unsigned ms);
};

struct gspp_smc_reply {
    uint64_t x[4];
    uint32_t fn_id;
    uint32_t arg0;
    int32_t exchange_rc;
    uint32_t executed;
};

struct gspp_pas_entry {
    struct gspp_smc_reply reply;
    uint32_t pas_id;
    uint32_t supported;
};

struct gspp_pas_report {
    struct ggs_state exchange;
    struct gspp_smc_reply convention_reply;
    struct gspp_smc_reply pil_avail_reply[6];
    struct gspp_pas_entry targets[GSPP_PAS_TARGET_COUNT];
    uint32_t convention_ok;
    uint32_t pas_supported_avail;
    uint32_t pil_avail_mask;
    uint32_t queried_mask;
    uint32_t supported_mask;
    uint32_t quarantined;
    int32_t result;
    uint32_t _pad;
};

/* Strictly read-only SMEM callback table: intentionally has NO write pointer. */
struct gspp_smem_ro_io {
    void *cookie;
    int (*read_bytes)(void *cookie, uint32_t offset, void *dst, uint32_t bytes);
    void (*barrier)(void *cookie);
};

/* Strictly read-only IPCC/TCSR callback table: intentionally has NO write pointer. */
struct gspp_ipcc_ro_io {
    void *cookie;
    int (*read_ipcc32)(void *cookie, uint32_t offset, uint32_t *value);
    int (*read_hwlock32)(void *cookie, uint32_t *value);
};

struct gspp_subsys_smem {
    uint32_t host_id;
    uint32_t part_offset;
    uint32_t part_bytes;
    uint32_t part_cacheline;
    uint32_t uncached_used;
    uint32_t cached_free_off;
    uint32_t free_bytes;
    uint32_t smp2p_in_state;
    uint32_t smp2p_in_flags;
    uint32_t smp2p_out_state;
    uint32_t smp2p_ipa_in_state;
    uint32_t glink_tx_tail;
    uint32_t glink_tx_head;
    uint32_t glink_rx_tail;
    uint32_t glink_rx_head;
    uint32_t glink_tx_bytes;
    uint32_t glink_rx_bytes;
    uint32_t crash_item_bytes;
    uint32_t boot_evidence;
    uint8_t part_found;
    uint8_t part_used_global;
    uint8_t part_corrupt;
    uint8_t smp2p_in_valid;
    uint8_t smp2p_out_valid;
    uint8_t smp2p_ipa_in_valid;
    uint8_t smp2p_ready_bit;
    uint8_t smp2p_fatal_bit;
    uint8_t smp2p_handover_bit;
    uint8_t smp2p_stop_ack_bit;
    uint8_t smp2p_shutdown_ack_bit;
    uint8_t glink_desc_present;
    uint8_t glink_tx_present;
    uint8_t glink_rx_present;
    uint8_t crash_item_present;
    uint8_t _pad;
};

struct gspp_ipcc_snap {
    uint32_t version;
    uint32_t id;
    uint32_t config;
    uint32_t recv_id;
    uint32_t hwlock3_owner;
    uint8_t probed;
    uint8_t bus_error;
    uint8_t clear_on_recv_rd;
    uint8_t recv_id_read;
    uint8_t recv_id_skipped_for_safety;
    uint8_t hwlock3_valid;
    uint8_t major;
    uint8_t minor;
    uint8_t step;
    uint8_t _pad[3];
};

struct gspp_smem_ipc_report {
    uint64_t smem_phys;
    uint32_t smem_bytes;
    uint32_t toc_magic;
    uint32_t toc_version;
    uint32_t toc_entries_declared;
    uint32_t toc_entries_valid;
    int32_t smem_result;
    int32_t ipcc_result;
    uint8_t smem_span_valid;
    uint8_t toc_valid;
    uint8_t global_part_present;
    uint8_t _pad[5];
    struct gspp_subsys_smem adsp;
    struct gspp_subsys_smem mpss;
    struct gspp_subsys_smem cdsp;
    struct gspp_ipcc_snap ipcc;
};

#if defined(__aarch64__) && !defined(GSPP_HOST_TEST)
/* Gunyah EL2-safe non-writeback 32-bit MMIO read (ESR.ISV=1). Strictly RO. */
static inline uint32_t gspp_aarch64_mmio_read32(uintptr_t base, uint32_t offset)
{
    uintptr_t addr = base + (uintptr_t)offset;
    uint32_t v;
    __asm__ volatile("ldr %w0, [%1]" : "=r"(v) : "r"(addr) : "memory");
    __asm__ volatile("dmb oshld" ::: "memory");
    return v;
}

static inline int gspp_aarch64_smc_call(void *cookie, struct ggs_regs *regs)
{
    return ggs_aarch64_call(cookie, regs);
}
#endif

static inline void gspp_zero(void *ptr, size_t bytes)
{
    uint8_t *p = (uint8_t *)ptr;
    for (size_t i = 0u; i < bytes; i++) {
        p[i] = 0u;
    }
}

static inline uint16_t gspp_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t gspp_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline int gspp_spans_overlap(uint64_t a, uint64_t an, uint64_t b, uint64_t bn)
{
    if (!an || !bn) {
        return 0;
    }
    return a < b + bn && b < a + an;
}

/* Validate SMEM physical span before mapping or reading. Explicitly rejects
 * overlap with SM8650 Gunyah hypervisor memory [0x80000000, 0x80e00000),
 * catching legacy SoC SMEM addresses such as 0x80900000 before any fault. */
static inline int gspp_validate_smem_span(uint64_t phys, uint32_t bytes)
{
    if (!phys || bytes < 0x10000u || (phys & 0xfffULL) != 0ULL || (bytes & 0xfffu) != 0u) {
        return GSPP_E_ARG;
    }
    if (phys > (~0ULL) - (uint64_t)bytes) {
        return GSPP_E_ARG;
    }
    if (gspp_spans_overlap(phys, (uint64_t)bytes, GSPP_GUNYAH_HYP_PHYS,
                           (uint64_t)GSPP_GUNYAH_HYP_BYTES)) {
        return GSPP_E_HYP_OVERLAP;
    }
    return GSPP_OK;
}

/* Internal strictly read-only SCM call wrapper. Only allows the three fixed
 * read-only SMC64 SiP query function IDs; refuses every mutating call ID. */
static inline int gspp_smc_query_ro(const struct gspp_smc_ops *ops,
    struct ggs_state *ex, uint32_t fn_id, uint32_t arg0,
    struct gspp_smc_reply *out)
{
    if (!ops || !ops->call || !ops->delay_ms || !ex || !out) {
        return GSPP_E_ARG;
    }
    if (fn_id != GSPP_SMC_INFO_AVAIL_FAST &&
        fn_id != GSPP_SMC_INFO_AVAIL_STD &&
        fn_id != GSPP_SMC_PAS_SUPPORTED_STD) {
        return GSPP_E_ARG;
    }
    gspp_zero(out, sizeof(*out));
    out->fn_id = fn_id;
    out->arg0 = arg0;
    if (ex->quarantined) {
        out->exchange_rc = GGS_QUARANTINED;
        return GSPP_E_QUARANTINED;
    }
    const struct ggs_ops transport = { ops->cookie, ops->call, ops->delay_ms, NULL };
    const struct ggs_regs frame = { { (uint64_t)fn_id, 1ULL, (uint64_t)arg0, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL } };
    int rc = ggs_exchange_frame(&transport, ex, &frame);
    out->executed = 1u;
    out->exchange_rc = (int32_t)rc;
    for (unsigned i = 0u; i < 4u; i++) {
        out->x[i] = ex->last_output.x[i];
    }
    if (rc == GGS_QUARANTINED || ex->quarantined) {
        return GSPP_E_QUARANTINED;
    }
    if (rc != GGS_OK) {
        return GSPP_E_IO;
    }
    return GSPP_OK;
}

/* Probe SCM64 SiP convention, read-only PIL call availability, and PAS_IS_SUPPORTED
 * for all selected SM8650 subsystems (pass target_mask = GSPP_PAS_MASK_ALL for all 9).
 * Strictly read-only: NEVER initiates PAS_INIT, MEM_SETUP, AUTH_AND_RESET, or SHUTDOWN.
 */
static inline int gspp_probe_pas_capabilities(const struct gspp_smc_ops *ops,
    uint32_t target_mask, struct gspp_pas_report *out)
{
    static const uint32_t pil_sip_calls[6] = {
        GSPP_SIP_PIL_INIT,
        GSPP_SIP_PIL_MEM_SETUP,
        GSPP_SIP_PIL_AUTH_RESET,
        GSPP_SIP_PIL_SHUTDOWN,
        GSPP_SIP_PIL_IS_SUPPORTED,
        GSPP_SIP_PIL_RESV_MEM
    };
    if (!out) {
        return GSPP_E_ARG;
    }
    gspp_zero(out, sizeof(*out));
    if (!ops || !ops->call || !ops->delay_ms) {
        out->result = GSPP_E_ARG;
        return GSPP_E_ARG;
    }
    target_mask &= GSPP_PAS_MASK_ALL;
    for (unsigned i = 0u; i < GSPP_PAS_TARGET_COUNT; i++) {
        const struct gspp_pas_target *t = gspp_pas_target_at(i);
        out->targets[i].pas_id = t ? t->pas_id : 0u;
    }

    /* Step 1: FAST SMC64 SiP convention probe (INFO_IS_CALL_AVAIL on itself). */
    int rc = gspp_smc_query_ro(ops, &out->exchange, GSPP_SMC_INFO_AVAIL_FAST,
                               GSPP_SIP_INFO_AVAIL, &out->convention_reply);
    if (rc != GSPP_OK) {
        out->quarantined = (uint32_t)(out->exchange.quarantined != 0u);
        out->result = rc;
        return rc;
    }
    if (out->convention_reply.x[1] != 1ULL) {
        out->result = GSPP_E_CONVENTION;
        return GSPP_E_CONVENTION;
    }
    out->convention_ok = 1u;

    /* Step 2: Read-only INFO_IS_CALL_AVAIL queries for PIL service 0x02 commands. */
    for (unsigned i = 0u; i < 6u; i++) {
        rc = gspp_smc_query_ro(ops, &out->exchange, GSPP_SMC_INFO_AVAIL_STD,
                               pil_sip_calls[i], &out->pil_avail_reply[i]);
        if (rc == GSPP_E_QUARANTINED) {
            out->quarantined = 1u;
            out->result = rc;
            return rc;
        }
        if (rc == GSPP_OK && out->pil_avail_reply[i].x[1] != 0ULL) {
            out->pil_avail_mask |= (1u << i);
        }
    }
    out->pas_supported_avail = (uint32_t)((out->pil_avail_mask & GSPP_PIL_AVAIL_SUPPORTED) != 0u);
    if (!out->pas_supported_avail) {
        out->result = GSPP_E_UNAVAILABLE;
        return GSPP_E_UNAVAILABLE;
    }

    /* Step 3: Read-only PAS_IS_SUPPORTED (0x42000207) for each selected SM8650 PAS ID. */
    for (unsigned i = 0u; i < GSPP_PAS_TARGET_COUNT; i++) {
        if ((target_mask & (1u << i)) == 0u) {
            continue;
        }
        const struct gspp_pas_target *t = gspp_pas_target_at(i);
        if (!t) {
            continue;
        }
        out->queried_mask |= (1u << i);
        rc = gspp_smc_query_ro(ops, &out->exchange, GSPP_SMC_PAS_SUPPORTED_STD,
                               t->pas_id, &out->targets[i].reply);
        if (rc == GSPP_E_QUARANTINED) {
            out->quarantined = 1u;
            out->result = rc;
            return rc;
        }
        if (rc == GSPP_OK && out->targets[i].reply.x[1] != 0ULL) {
            out->targets[i].supported = 1u;
            out->supported_mask |= (1u << i);
        }
    }
    out->result = GSPP_OK;
    return GSPP_OK;
}

/* Convenience read-only probe for one allowlisted SM8650 PAS ID. */
static inline int gspp_probe_single_pas(const struct gspp_smc_ops *ops,
    uint32_t pas_id, struct gspp_pas_report *out)
{
    int idx = gspp_pas_index_for_id(pas_id);
    if (idx < 0) {
        if (out) {
            gspp_zero(out, sizeof(*out));
            out->result = GSPP_E_DENIED_PAS;
        }
        return GSPP_E_DENIED_PAS;
    }
    return gspp_probe_pas_capabilities(ops, 1u << (unsigned)idx, out);
}

/* Internal read-only SMEM item finder operating strictly through io->read_bytes. */
static inline int gspp_smem_find_item_ro(const struct gspp_smem_ro_io *io,
    uint32_t part_off, uint32_t part_bytes, uint32_t cacheline,
    uint32_t uncached_end, uint32_t cached_start, uint16_t want_item,
    uint32_t *payload_off_out, uint32_t *payload_bytes_out)
{
    if (!io || !io->read_bytes || !payload_off_out || !payload_bytes_out) {
        return GSPP_E_ARG;
    }
    if (uncached_end < 32u || uncached_end > cached_start || cached_start > part_bytes ||
        !cacheline || (cacheline & (cacheline - 1u)) != 0u || cacheline > part_bytes) {
        return GSPP_E_FORMAT;
    }
    /* Walk uncached allocation list: [32 .. uncached_end). */
    uint32_t off = 32u;
    while (off < uncached_end) {
        uint8_t hdr[16];
        if (uncached_end - off < 16u) {
            return GSPP_E_FORMAT;
        }
        if (io->read_bytes(io->cookie, part_off + off, hdr, 16u) != 0) {
            return GSPP_E_IO;
        }
        if (gspp_le16(hdr) != GSPP_SMEM_ITEM_MAGIC) {
            return GSPP_E_FORMAT;
        }
        uint16_t item = gspp_le16(hdr + 2u);
        uint32_t sz = gspp_le32(hdr + 4u);
        uint16_t pad_data = gspp_le16(hdr + 8u);
        uint16_t pad_hdr = gspp_le16(hdr + 10u);
        if (!sz || (sz & 7u) != 0u || (uint32_t)pad_data >= sz ||
            (uint32_t)pad_hdr > uncached_end - off - 16u ||
            sz > uncached_end - off - 16u - (uint32_t)pad_hdr) {
            return GSPP_E_FORMAT;
        }
        if (item == want_item) {
            *payload_off_out = part_off + off + 16u + (uint32_t)pad_hdr;
            *payload_bytes_out = sz - (uint32_t)pad_data;
            return 1;
        }
        off += 16u + (uint32_t)pad_hdr + sz;
    }
    /* Walk cached allocation list downward from part_bytes to cached_start. */
    if (cached_start == part_bytes) {
        return 0;
    }
    uint32_t hs = (16u + cacheline - 1u) & ~(cacheline - 1u);
    if (hs > part_bytes - cached_start) {
        return GSPP_E_FORMAT;
    }
    off = part_bytes - hs;
    while (off > cached_start) {
        uint8_t hdr[16];
        if (part_bytes - off < 16u) {
            return GSPP_E_FORMAT;
        }
        if (io->read_bytes(io->cookie, part_off + off, hdr, 16u) != 0) {
            return GSPP_E_IO;
        }
        if (gspp_le16(hdr) != GSPP_SMEM_ITEM_MAGIC) {
            return GSPP_E_FORMAT;
        }
        uint16_t item = gspp_le16(hdr + 2u);
        uint32_t sz = gspp_le32(hdr + 4u);
        uint16_t pad_data = gspp_le16(hdr + 8u);
        if (!sz || (sz & (cacheline - 1u)) != 0u || (uint32_t)pad_data >= sz ||
            sz > off - cached_start) {
            return GSPP_E_FORMAT;
        }
        if (item == want_item) {
            *payload_off_out = part_off + off - sz;
            *payload_bytes_out = sz - (uint32_t)pad_data;
            return 1;
        }
        if (off - sz == cached_start) {
            return 0;
        }
        if (hs > off - sz - cached_start) {
            return GSPP_E_FORMAT;
        }
        off -= sz + hs;
    }
    return 0;
}

static inline int gspp_name_eq16(const uint8_t field[16], const char *want)
{
    for (unsigned i = 0u; i < 16u; i++) {
        uint8_t w = (uint8_t)want[i];
        if (field[i] != w) {
            return 0;
        }
        if (w == 0u) {
            for (unsigned j = i + 1u; j < 16u; j++) {
                if (field[j] != 0u) {
                    return 0;
                }
            }
            return 1;
        }
    }
    return want[16] == '\0';
}

/* Parse a 340-byte SMP2P item read-only, extracting the named 32-bit state entry. */
static inline int gspp_parse_smp2p_entry_ro(const uint8_t buf[GSPP_SMP2P_BYTES],
    uint16_t expected_local_pid, uint16_t expected_remote_pid,
    const char *entry_name, uint32_t *state_out, uint32_t *flags_out)
{
    if (!buf || !entry_name || !state_out || !flags_out) {
        return GSPP_E_ARG;
    }
    if (buf[4] != 1u) {
        return 0; /* unpublished / initializing */
    }
    if (gspp_le32(buf) != GSPP_SMP2P_MAGIC ||
        gspp_le16(buf + 8u) != expected_local_pid ||
        gspp_le16(buf + 10u) != expected_remote_pid ||
        gspp_le16(buf + 12u) != GSPP_SMP2P_MAX_ENTRIES) {
        return GSPP_E_FORMAT;
    }
    uint16_t valid = gspp_le16(buf + 14u);
    if (valid > GSPP_SMP2P_MAX_ENTRIES) {
        return GSPP_E_FORMAT;
    }
    unsigned matches = 0u;
    uint32_t val = 0u;
    for (unsigned i = 0u; i < (unsigned)valid; i++) {
        const uint8_t *e = buf + 20u + 20u * i;
        if (gspp_name_eq16(e, entry_name)) {
            matches++;
            if (matches > 1u) {
                return GSPP_E_FORMAT;
            }
            val = gspp_le32(e + 16u);
        }
    }
    if (!matches) {
        return 0;
    }
    *state_out = val;
    *flags_out = gspp_le32(buf + 16u);
    return 1;
}

static inline void gspp_inspect_subsys_smem_ro(const struct gspp_smem_ro_io *io,
    uint32_t smem_bytes, uint32_t toc_off,
    uint32_t toc_count, uint16_t host_id,
    uint16_t smp2p_in_item, uint16_t smp2p_out_item, uint16_t crash_item,
    int inspect_glink, int inspect_ipa_smp2p,
    struct gspp_subsys_smem *out)
{
    gspp_zero(out, sizeof(*out));
    out->host_id = host_id;

    uint32_t part_off = 0u, part_sz = 0u, part_line = 0u;
    uint16_t part_h0 = 0u, part_h1 = 0u;
    unsigned found = 0u;
    int used_global = 0;

    /* First look for private AP(0) <-> host_id partition; fall back to global
     * (0xfffe/0xfffe) ONLY if private partition is absent (matches qcom_smem_get). */
    for (int pass = 0; pass < 2 && !found && !out->part_corrupt; pass++) {
        for (uint32_t i = 0u; i < toc_count; i++) {
            uint8_t e[48];
            if (io->read_bytes(io->cookie, toc_off + 32u + 48u * i, e, 48u) != 0) {
                out->part_corrupt = 1u;
                return;
            }
            uint16_t h0 = gspp_le16(e + 12u);
            uint16_t h1 = gspp_le16(e + 14u);
            if (pass == 0) {
                if (!((h0 == GSPP_HOST_AP && h1 == host_id) ||
                      (h1 == GSPP_HOST_AP && h0 == host_id))) {
                    continue;
                }
            } else {
                if (h0 != GSPP_SMEM_GLOBAL_HOST || h1 != GSPP_SMEM_GLOBAL_HOST) {
                    continue;
                }
            }
            uint32_t off = gspp_le32(e);
            uint32_t sz = gspp_le32(e + 4u);
            uint32_t line = gspp_le32(e + 16u);
            if (!off || !sz) {
                continue;
            }
            if (++found != 1u || off < GSPP_SMEM_TOC_TAIL_BYTES || sz < 32u ||
                sz > smem_bytes - GSPP_SMEM_TOC_TAIL_BYTES ||
                off > smem_bytes - GSPP_SMEM_TOC_TAIL_BYTES - sz ||
                (off & 7u) != 0u || !line || (line & (line - 1u)) != 0u || line > sz) {
                out->part_corrupt = 1u;
                return;
            }
            part_off = off;
            part_sz = sz;
            part_line = line;
            part_h0 = h0;
            part_h1 = h1;
            used_global = (pass == 1);
        }
    }
    if (!found) {
        return;
    }

    uint8_t prt[32];
    if (io->read_bytes(io->cookie, part_off, prt, 32u) != 0) {
        out->part_corrupt = 1u;
        return;
    }
    uint32_t u_off = gspp_le32(prt + 12u);
    uint32_t c_off = gspp_le32(prt + 16u);
    if (gspp_le32(prt) != GSPP_SMEM_PRT_MAGIC ||
        gspp_le16(prt + 4u) != part_h0 ||
        gspp_le16(prt + 6u) != part_h1 ||
        gspp_le32(prt + 8u) != part_sz ||
        u_off < 32u || u_off > c_off || c_off > part_sz) {
        out->part_corrupt = 1u;
        return;
    }
    out->part_found = 1u;
    out->part_used_global = (uint8_t)(used_global != 0);
    out->part_offset = part_off;
    out->part_bytes = part_sz;
    out->part_cacheline = part_line;
    out->uncached_used = u_off;
    out->cached_free_off = c_off;
    out->free_bytes = c_off - u_off;

    /* Inspect inbound SMP2P item (remote -> AP) for slave-kernel readiness/faults. */
    uint32_t item_off = 0u, item_sz = 0u;
    int r = gspp_smem_find_item_ro(io, part_off, part_sz, part_line, u_off, c_off,
                                   smp2p_in_item, &item_off, &item_sz);
    if (r < 0) {
        out->part_corrupt = 1u;
        return;
    }
    if (r == 1 && item_sz == GSPP_SMP2P_BYTES) {
        uint8_t smp[GSPP_SMP2P_BYTES];
        if (io->read_bytes(io->cookie, item_off, smp, GSPP_SMP2P_BYTES) == 0) {
            uint32_t st = 0u, fl = 0u;
            int pr = gspp_parse_smp2p_entry_ro(smp, host_id, GSPP_HOST_AP,
                                               "slave-kernel", &st, &fl);
            if (pr == 1) {
                out->smp2p_in_valid = 1u;
                out->smp2p_in_state = st;
                out->smp2p_in_flags = fl;
                out->smp2p_fatal_bit = (uint8_t)((st & GSPP_SMP2P_BIT_FATAL) != 0u);
                out->smp2p_ready_bit = (uint8_t)((st & GSPP_SMP2P_BIT_READY) != 0u);
                out->smp2p_handover_bit = (uint8_t)((st & GSPP_SMP2P_BIT_HANDOVER) != 0u);
                out->smp2p_stop_ack_bit = (uint8_t)((st & GSPP_SMP2P_BIT_STOP_ACK) != 0u);
                out->smp2p_shutdown_ack_bit = (uint8_t)((st & GSPP_SMP2P_BIT_SHUTDOWN_ACK) != 0u);
            }
            if (inspect_ipa_smp2p) {
                uint32_t ipa_st = 0u, ipa_fl = 0u;
                if (gspp_parse_smp2p_entry_ro(smp, host_id, GSPP_HOST_AP,
                                              "ipa", &ipa_st, &ipa_fl) == 1) {
                    out->smp2p_ipa_in_valid = 1u;
                    out->smp2p_ipa_in_state = ipa_st;
                }
            }
        }
    }

    /* Inspect outbound SMP2P item (AP -> remote) read-only. */
    r = gspp_smem_find_item_ro(io, part_off, part_sz, part_line, u_off, c_off,
                               smp2p_out_item, &item_off, &item_sz);
    if (r == 1 && item_sz == GSPP_SMP2P_BYTES) {
        uint8_t smp[GSPP_SMP2P_BYTES];
        if (io->read_bytes(io->cookie, item_off, smp, GSPP_SMP2P_BYTES) == 0) {
            uint32_t st = 0u, fl = 0u;
            if (gspp_parse_smp2p_entry_ro(smp, GSPP_HOST_AP, host_id,
                                          "master-kernel", &st, &fl) == 1) {
                out->smp2p_out_valid = 1u;
                out->smp2p_out_state = st;
            }
        }
    }

    /* Inspect GLINK SMEM descriptor (478), TX FIFO (479), RX FIFO (480) read-only. */
    if (inspect_glink) {
        r = gspp_smem_find_item_ro(io, part_off, part_sz, part_line, u_off, c_off,
                                   GSPP_SMEM_GLINK_DESC, &item_off, &item_sz);
        if (r == 1 && item_sz == 32u) {
            uint8_t desc[16];
            if (io->read_bytes(io->cookie, item_off, desc, 16u) == 0) {
                out->glink_desc_present = 1u;
                out->glink_tx_tail = gspp_le32(desc);
                out->glink_tx_head = gspp_le32(desc + 4u);
                out->glink_rx_tail = gspp_le32(desc + 8u);
                out->glink_rx_head = gspp_le32(desc + 12u);
            }
        }
        r = gspp_smem_find_item_ro(io, part_off, part_sz, part_line, u_off, c_off,
                                   GSPP_SMEM_GLINK_TX, &item_off, &item_sz);
        if (r == 1) {
            out->glink_tx_present = 1u;
            out->glink_tx_bytes = item_sz;
        }
        r = gspp_smem_find_item_ro(io, part_off, part_sz, part_line, u_off, c_off,
                                   GSPP_SMEM_GLINK_RX, &item_off, &item_sz);
        if (r == 1) {
            out->glink_rx_present = 1u;
            out->glink_rx_bytes = item_sz;
        }
    }

    if (crash_item != 0u) {
        r = gspp_smem_find_item_ro(io, part_off, part_sz, part_line, u_off, c_off,
                                   crash_item, &item_off, &item_sz);
        if (r == 1) {
            out->crash_item_present = 1u;
            out->crash_item_bytes = item_sz;
        }
    }

    /* Classify observational remoteproc boot state from inbound SMP2P. */
    if (out->smp2p_in_valid) {
        if (out->smp2p_fatal_bit) {
            out->boot_evidence = GSPP_BOOT_FATAL_LATCHED;
        } else if (out->smp2p_ready_bit) {
            out->boot_evidence = GSPP_BOOT_UEFI_OR_PRIOR_ACTIVE;
        } else if (out->smp2p_stop_ack_bit || out->smp2p_shutdown_ack_bit) {
            out->boot_evidence = GSPP_BOOT_STOPPED_ACK;
        }
    }
}

/* Strictly read-only SM8650 SMEM live state inspection (default 0x81d00000 / 2 MiB). */
static inline int gspp_inspect_smem_ro(uint64_t smem_phys, uint32_t smem_bytes,
    const struct gspp_smem_ro_io *io, struct gspp_smem_ipc_report *out)
{
    if (!out) {
        return GSPP_E_ARG;
    }
    gspp_zero(out, sizeof(*out));
    out->smem_phys = smem_phys;
    out->smem_bytes = smem_bytes;

    int rc = gspp_validate_smem_span(smem_phys, smem_bytes);
    if (rc != GSPP_OK) {
        out->smem_result = rc;
        return rc;
    }
    out->smem_span_valid = 1u;
    if (!io || !io->read_bytes) {
        out->smem_result = GSPP_E_ARG;
        return GSPP_E_ARG;
    }
    if (io->barrier) {
        io->barrier(io->cookie);
    }

    uint32_t toc_off = smem_bytes - GSPP_SMEM_TOC_TAIL_BYTES;
    uint8_t toc_hdr[32];
    if (io->read_bytes(io->cookie, toc_off, toc_hdr, 32u) != 0) {
        out->smem_result = GSPP_E_IO;
        return GSPP_E_IO;
    }
    out->toc_magic = gspp_le32(toc_hdr);
    out->toc_version = gspp_le32(toc_hdr + 4u);
    out->toc_entries_declared = gspp_le32(toc_hdr + 8u);
    if (out->toc_magic != GSPP_SMEM_TOC_MAGIC ||
        out->toc_version != 1u ||
        out->toc_entries_declared > GSPP_SMEM_TOC_MAX_ENTRIES) {
        out->smem_result = GSPP_E_FORMAT;
        return GSPP_E_FORMAT;
    }
    out->toc_valid = 1u;

    for (uint32_t i = 0u; i < out->toc_entries_declared; i++) {
        uint8_t e[48];
        if (io->read_bytes(io->cookie, toc_off + 32u + 48u * i, e, 48u) != 0) {
            out->smem_result = GSPP_E_IO;
            return GSPP_E_IO;
        }
        uint32_t off = gspp_le32(e);
        uint32_t sz = gspp_le32(e + 4u);
        uint16_t h0 = gspp_le16(e + 12u);
        uint16_t h1 = gspp_le16(e + 14u);
        if (!off || !sz) {
            continue;
        }
        if (off >= GSPP_SMEM_TOC_TAIL_BYTES && sz >= 32u &&
            sz <= smem_bytes - GSPP_SMEM_TOC_TAIL_BYTES &&
            off <= smem_bytes - GSPP_SMEM_TOC_TAIL_BYTES - sz) {
            out->toc_entries_valid++;
            if (h0 == GSPP_SMEM_GLOBAL_HOST && h1 == GSPP_SMEM_GLOBAL_HOST) {
                out->global_part_present = 1u;
            }
        }
    }

    gspp_inspect_subsys_smem_ro(io, smem_bytes, toc_off, out->toc_entries_declared,
        GSPP_HOST_ADSP, GSPP_SMEM_ADSP_SMP2P_IN, GSPP_SMEM_ADSP_SMP2P_OUT,
        GSPP_SMEM_ADSP_CRASH, 1, 0, &out->adsp);
    gspp_inspect_subsys_smem_ro(io, smem_bytes, toc_off, out->toc_entries_declared,
        GSPP_HOST_MPSS, GSPP_SMEM_MPSS_SMP2P_IN, GSPP_SMEM_MPSS_SMP2P_OUT,
        GSPP_SMEM_MPSS_CRASH, 1, 1, &out->mpss);
    gspp_inspect_subsys_smem_ro(io, smem_bytes, toc_off, out->toc_entries_declared,
        GSPP_HOST_CDSP, GSPP_SMEM_CDSP_SMP2P_IN, GSPP_SMEM_CDSP_SMP2P_OUT,
        0u, 0, 0, &out->cdsp);

    out->smem_result = GSPP_OK;
    return GSPP_OK;
}

/* Strictly read-only IPCC MPROC (0x00406000) & TCSR SMEM HWLock #3 inspector.
 * NEVER writes SEND_ID/CLEAR/ENABLE. Only peeks RECV_ID (+0x10) if caller opts
 * in AND IPC_CONFIG bit 0 (CLEAR_ON_RECV_RD) is confirmed 0 (non-destructive).
 */
static inline int gspp_inspect_ipcc_ro(const struct gspp_ipcc_ro_io *io,
    unsigned allow_recv_peek, struct gspp_smem_ipc_report *out)
{
    if (!out || !io || !io->read_ipcc32) {
        if (out) {
            out->ipcc_result = GSPP_E_ARG;
        }
        return GSPP_E_ARG;
    }
    struct gspp_ipcc_snap *s = &out->ipcc;
    gspp_zero(s, sizeof(*s));
    s->recv_id = GSPP_IPCC_NO_PENDING_IRQ;

    if (io->read_ipcc32(io->cookie, GSPP_IPCC_REG_VERSION, &s->version) != 0 ||
        io->read_ipcc32(io->cookie, GSPP_IPCC_REG_ID, &s->id) != 0 ||
        io->read_ipcc32(io->cookie, GSPP_IPCC_REG_CONFIG, &s->config) != 0) {
        s->bus_error = 1u;
        out->ipcc_result = GSPP_E_IO;
        return GSPP_E_IO;
    }
    if (s->version == 0xffffffffu || s->id == 0xffffffffu || s->config == 0xffffffffu) {
        s->bus_error = 1u;
        out->ipcc_result = GSPP_E_IO;
        return GSPP_E_IO;
    }
    s->probed = 1u;
    s->major = (uint8_t)((s->version >> 16) & 0xffu);
    s->minor = (uint8_t)((s->version >> 8) & 0xffu);
    s->step = (uint8_t)(s->version & 0xffu);
    s->clear_on_recv_rd = (uint8_t)((s->config & GSPP_IPCC_CFG_CLEAR_ON_RD) != 0u);

    if (allow_recv_peek != 0u && s->clear_on_recv_rd == 0u) {
        uint32_t rv = GSPP_IPCC_NO_PENDING_IRQ;
        if (io->read_ipcc32(io->cookie, GSPP_IPCC_REG_RECV_ID, &rv) == 0) {
            s->recv_id = rv;
            s->recv_id_read = 1u;
        }
    } else {
        s->recv_id_skipped_for_safety = 1u;
    }

    if (io->read_hwlock32) {
        uint32_t owner = 0xffffffffu;
        if (io->read_hwlock32(io->cookie, &owner) == 0 && owner != 0xffffffffu) {
            s->hwlock3_owner = owner;
            s->hwlock3_valid = 1u;
        }
    }
    out->ipcc_result = GSPP_OK;
    return GSPP_OK;
}

/* ---- Freestanding bounded text formatters (zero <stdio.h>, zero FP) ---- */
struct gspp_fmt {
    char *buf;
    size_t cap;
    size_t len;
};

static inline void gspp_fmt_putc(struct gspp_fmt *f, char c)
{
    if (f->buf && f->cap > 0u && f->len + 1u < f->cap) {
        f->buf[f->len] = c;
    }
    f->len++;
}

static inline void gspp_fmt_puts(struct gspp_fmt *f, const char *s)
{
    if (!s) {
        return;
    }
    while (*s) {
        gspp_fmt_putc(f, *s++);
    }
}

static inline void gspp_fmt_u64(struct gspp_fmt *f, uint64_t v)
{
    char tmp[24];
    unsigned n = 0u;
    if (v == 0ULL) {
        gspp_fmt_putc(f, '0');
        return;
    }
    while (v > 0ULL && n < 24u) {
        tmp[n++] = (char)('0' + (v % 10ULL));
        v /= 10ULL;
    }
    while (n > 0u) {
        gspp_fmt_putc(f, tmp[--n]);
    }
}

static inline void gspp_fmt_i32(struct gspp_fmt *f, int32_t v)
{
    if (v < 0) {
        gspp_fmt_putc(f, '-');
        uint64_t mag = (uint64_t)(-(int64_t)v);
        gspp_fmt_u64(f, mag);
    } else {
        gspp_fmt_u64(f, (uint64_t)v);
    }
}

static inline void gspp_fmt_hex64(struct gspp_fmt *f, uint64_t v)
{
    static const char hex[16] = {
        '0','1','2','3','4','5','6','7','8','9','a','b','c','d','e','f'
    };
    char tmp[16];
    unsigned n = 0u;
    gspp_fmt_puts(f, "0x");
    if (v == 0ULL) {
        gspp_fmt_putc(f, '0');
        return;
    }
    while (v > 0ULL && n < 16u) {
        tmp[n++] = hex[v & 0xfULL];
        v >>= 4;
    }
    while (n > 0u) {
        gspp_fmt_putc(f, tmp[--n]);
    }
}

static inline size_t gspp_fmt_finish(struct gspp_fmt *f)
{
    if (!f->buf || f->cap == 0u) {
        return 0u;
    }
    size_t written = f->len < f->cap - 1u ? f->len : f->cap - 1u;
    f->buf[written] = '\0';
    return written;
}

static inline const char *gspp_boot_evidence_name(uint32_t ev)
{
    switch (ev) {
    case GSPP_BOOT_NONE:                 return "none";
    case GSPP_BOOT_UEFI_OR_PRIOR_ACTIVE: return "prior-running";
    case GSPP_BOOT_FATAL_LATCHED:        return "fatal";
    case GSPP_BOOT_STOPPED_ACK:          return "stopped-ack";
    default:                             return "unknown";
    }
}

/* Coordinator-ready formatter for `platform.pas.probe` terminal hook.
 * Always NUL-terminates when cap > 0; returns bytes written excluding NUL. */
static inline size_t giulia_platform_pas_format_status(
    const struct gspp_pas_report *rep, char *buf, size_t cap)
{
    struct gspp_fmt f = { buf, cap, 0u };
    if (!buf || cap == 0u) {
        return 0u;
    }
    if (!rep) {
        gspp_fmt_puts(&f, "GIULIA PLATFORM: pas.probe error=null writes=0");
        return gspp_fmt_finish(&f);
    }
    gspp_fmt_puts(&f, "GIULIA PLATFORM: pas.probe rc=");
    gspp_fmt_i32(&f, rep->result);
    gspp_fmt_puts(&f, " smc64=");
    gspp_fmt_u64(&f, rep->convention_ok);
    gspp_fmt_puts(&f, " pil_avail=");
    gspp_fmt_hex64(&f, rep->pil_avail_mask);
    gspp_fmt_puts(&f, " calls=");
    gspp_fmt_u64(&f, rep->exchange.calls);
    gspp_fmt_puts(&f, " quar=");
    gspp_fmt_u64(&f, rep->quarantined);
    for (unsigned i = 0u; i < GSPP_PAS_TARGET_COUNT; i++) {
        const struct gspp_pas_target *t = gspp_pas_target_at(i);
        if (!t) {
            continue;
        }
        gspp_fmt_putc(&f, ' ');
        gspp_fmt_puts(&f, t->name);
        gspp_fmt_putc(&f, '=');
        if ((rep->queried_mask & (1u << i)) == 0u) {
            gspp_fmt_putc(&f, '-');
        } else if (rep->targets[i].reply.exchange_rc != GGS_OK) {
            gspp_fmt_puts(&f, "err");
        } else {
            gspp_fmt_u64(&f, rep->targets[i].supported);
        }
    }
    gspp_fmt_puts(&f, " last_x0=");
    gspp_fmt_hex64(&f, rep->exchange.last_output.x[0]);
    gspp_fmt_puts(&f, " last_x1=");
    gspp_fmt_hex64(&f, rep->exchange.last_output.x[1]);
    gspp_fmt_puts(&f, " writes=0");
    return gspp_fmt_finish(&f);
}

/* Coordinator-ready formatter for `platform.smem.status` terminal hook.
 * Always NUL-terminates when cap > 0; returns bytes written excluding NUL. */
static inline size_t giulia_smem_ipc_format_status(
    const struct gspp_smem_ipc_report *rep, char *buf, size_t cap)
{
    struct gspp_fmt f = { buf, cap, 0u };
    if (!buf || cap == 0u) {
        return 0u;
    }
    if (!rep) {
        gspp_fmt_puts(&f, "GIULIA PLATFORM: smem.status error=null writes=0");
        return gspp_fmt_finish(&f);
    }
    gspp_fmt_puts(&f, "GIULIA PLATFORM: smem.status pa=");
    gspp_fmt_hex64(&f, rep->smem_phys);
    gspp_fmt_puts(&f, " smem_rc=");
    gspp_fmt_i32(&f, rep->smem_result);
    gspp_fmt_puts(&f, " toc=");
    gspp_fmt_u64(&f, rep->toc_valid);
    gspp_fmt_puts(&f, " parts=");
    gspp_fmt_u64(&f, rep->toc_entries_valid);
    gspp_fmt_putc(&f, '/');
    gspp_fmt_u64(&f, rep->toc_entries_declared);

    gspp_fmt_puts(&f, " adsp(p=");
    gspp_fmt_u64(&f, rep->adsp.part_found);
    gspp_fmt_puts(&f, ",boot=");
    gspp_fmt_puts(&f, gspp_boot_evidence_name(rep->adsp.boot_evidence));
    gspp_fmt_puts(&f, ",smp2p=");
    gspp_fmt_hex64(&f, rep->adsp.smp2p_in_state);
    gspp_fmt_puts(&f, ",rx=");
    gspp_fmt_u64(&f, rep->adsp.glink_rx_present);
    gspp_fmt_putc(&f, ')');

    gspp_fmt_puts(&f, " mpss(p=");
    gspp_fmt_u64(&f, rep->mpss.part_found);
    gspp_fmt_puts(&f, ",boot=");
    gspp_fmt_puts(&f, gspp_boot_evidence_name(rep->mpss.boot_evidence));
    gspp_fmt_puts(&f, ",smp2p=");
    gspp_fmt_hex64(&f, rep->mpss.smp2p_in_state);
    gspp_fmt_puts(&f, ",rx=");
    gspp_fmt_u64(&f, rep->mpss.glink_rx_present);
    gspp_fmt_putc(&f, ')');

    gspp_fmt_puts(&f, " cdsp(p=");
    gspp_fmt_u64(&f, rep->cdsp.part_found);
    gspp_fmt_puts(&f, ",boot=");
    gspp_fmt_puts(&f, gspp_boot_evidence_name(rep->cdsp.boot_evidence));
    gspp_fmt_putc(&f, ')');

    gspp_fmt_puts(&f, " ipcc(ok=");
    gspp_fmt_u64(&f, rep->ipcc.probed);
    gspp_fmt_puts(&f, ",ver=");
    gspp_fmt_hex64(&f, rep->ipcc.version);
    gspp_fmt_puts(&f, ",cfg=");
    gspp_fmt_hex64(&f, rep->ipcc.config);
    gspp_fmt_puts(&f, ",hwl3=");
    if (rep->ipcc.hwlock3_valid) {
        gspp_fmt_u64(&f, rep->ipcc.hwlock3_owner);
    } else {
        gspp_fmt_putc(&f, '-');
    }
    gspp_fmt_puts(&f, ") writes=0");
    return gspp_fmt_finish(&f);
}

#endif /* GIULIA_SCM_PAS_PROBE_H */
