/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host C11/C++14 ASan+UBSan verification for SM8650 (giulia) Wave 4C:
 *   - Read-only Qualcomm SCM SMC64 PAS capability prober
 *   - Read-only SMEM (0x81d00000) TOC/partition/SMP2P/GLINK & UEFI FULL_ADSP
 *     already-running detection + Gunyah hyp overlap guard (0x80900000)
 *   - Read-only IPCC MPROC (0x00406000) & TCSR HW spinlock #3 inspector
 *   - Hard UFS LUN 5 (/dev/block/sdf) read-only enforcement & CoW RAM overlay
 *   - QUPv3 I2C Hub SE7 (0x0099c000) protocol-mode & SIA9177 chip-ID gate
 *   - Freestanding status formatters for terminal hooks
 */
#if defined(__aarch64__)
#define GSPP_HOST_TEST 1
#define GSIA9177_HOST_TEST 1
#endif

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../ios16/platform/giulia_scm_pas_probe.h"
#include "../ios16/modem/giulia_modem_platform.h"
#include "../ios16/audio/giulia_audio_sia9177.h"

/* ---------------- 1. Mock SCM SMC64 fixture ---------------- */
struct mock_smc {
    unsigned calls;
    unsigned delays;
    unsigned mutating_calls;
    uint32_t supported_pas_bits;
    uint32_t avail_pil_bits;
    uint32_t inject_interrupt_once;
    uint32_t inject_busy_signed_once;
    uint32_t inject_busy_u32_once;
    uint32_t inject_waitq_on_pas;
    uint32_t fail_convention;
    uint32_t fail_transport_at_call;
    uint64_t expected_cookie;
    uint32_t seen_fns[64];
    uint32_t seen_args[64];
};

static int mock_smc_delay(void *cookie, unsigned ms)
{
    struct mock_smc *m = (struct mock_smc *)cookie;
    assert(ms == GGS_BUSY_DELAY_MS);
    m->delays++;
    return 0;
}

static int mock_smc_call(void *cookie, struct ggs_regs *r)
{
    struct mock_smc *m = (struct mock_smc *)cookie;
    if (m->calls < 64u) {
        m->seen_fns[m->calls] = (uint32_t)r->x[0];
        m->seen_args[m->calls] = (uint32_t)r->x[2];
    }
    m->calls++;
    if (m->fail_transport_at_call != 0u && m->calls == m->fail_transport_at_call) {
        return -5;
    }

    /* Any mutating PIL SMC64 function ID is a critical violation! */
    if (r->x[0] == 0x42000201ULL || r->x[0] == 0x42000202ULL ||
        r->x[0] == 0x42000205ULL || r->x[0] == 0x42000206ULL) {
        m->mutating_calls++;
        r->x[0] = (uint64_t)(int64_t)-1;
        return 0;
    }

    if (m->inject_interrupt_once && r->x[0] == GSPP_SMC_PAS_SUPPORTED_STD) {
        m->inject_interrupt_once = 0u;
        m->expected_cookie = 0x1234abcdULL;
        r->x[0] = 1ULL; /* INTERRUPTED */
        r->x[6] = m->expected_cookie;
        return 0;
    }
    if (r->x[0] == 1ULL) {
        /* Resume of INTERRUPTED call: must preserve original x2 and x6 cookie. */
        assert(r->x[6] == m->expected_cookie);
        r->x[0] = 0ULL;
        r->x[1] = 1ULL;
        r->x[2] = 0xfeed0001ULL;
        r->x[3] = 0xcafe0002ULL;
        return 0;
    }
    if (m->inject_busy_signed_once && r->x[0] == GSPP_SMC_PAS_SUPPORTED_STD) {
        m->inject_busy_signed_once = 0u;
        r->x[0] = (uint64_t)(int64_t)-12;
        return 0;
    }
    if (m->inject_busy_u32_once && r->x[0] == GSPP_SMC_PAS_SUPPORTED_STD) {
        m->inject_busy_u32_once = 0u;
        r->x[0] = 0xfffffff4ULL;
        return 0;
    }

    assert(r->x[1] == 1ULL); /* QCOM_SCM_ARGS(1) */
    if (r->x[0] == GSPP_SMC_INFO_AVAIL_FAST) {
        assert(r->x[2] == GSPP_SIP_INFO_AVAIL);
        r->x[0] = 0ULL;
        r->x[1] = m->fail_convention ? 0ULL : 1ULL;
        r->x[2] = 0x11ULL;
        r->x[3] = 0x22ULL;
        return 0;
    }
    if (r->x[0] == GSPP_SMC_INFO_AVAIL_STD) {
        uint32_t sip = (uint32_t)r->x[2];
        uint32_t avail = 0u;
        if (sip == GSPP_SIP_PIL_INIT) {
            avail = (m->avail_pil_bits & GSPP_PIL_AVAIL_INIT) != 0u;
        } else if (sip == GSPP_SIP_PIL_MEM_SETUP) {
            avail = (m->avail_pil_bits & GSPP_PIL_AVAIL_MEM_SETUP) != 0u;
        } else if (sip == GSPP_SIP_PIL_AUTH_RESET) {
            avail = (m->avail_pil_bits & GSPP_PIL_AVAIL_AUTH_RESET) != 0u;
        } else if (sip == GSPP_SIP_PIL_SHUTDOWN) {
            avail = (m->avail_pil_bits & GSPP_PIL_AVAIL_SHUTDOWN) != 0u;
        } else if (sip == GSPP_SIP_PIL_IS_SUPPORTED) {
            avail = (m->avail_pil_bits & GSPP_PIL_AVAIL_SUPPORTED) != 0u;
        } else if (sip == GSPP_SIP_PIL_RESV_MEM) {
            avail = (m->avail_pil_bits & GSPP_PIL_AVAIL_RESV_MEM) != 0u;
        }
        r->x[0] = 0ULL;
        r->x[1] = (uint64_t)avail;
        r->x[2] = 0ULL;
        r->x[3] = 0ULL;
        return 0;
    }
    if (r->x[0] == GSPP_SMC_PAS_SUPPORTED_STD) {
        uint32_t pas = (uint32_t)r->x[2];
        if (m->inject_waitq_on_pas != 0u && pas == m->inject_waitq_on_pas) {
            r->x[0] = 2ULL; /* WAITQ_SLEEP -> must quarantine */
            return 0;
        }
        int idx = gspp_pas_index_for_id(pas);
        assert(idx >= 0);
        uint32_t sup = (m->supported_pas_bits & (1u << (unsigned)idx)) != 0u;
        r->x[0] = 0ULL;
        r->x[1] = (uint64_t)sup;
        r->x[2] = 0xaa000000ULL | (uint64_t)pas;
        r->x[3] = 0xbb000000ULL | (uint64_t)sup;
        return 0;
    }
    assert(0 && "Unexpected SMC function ID");
    return -1;
}

static void test_scm_pas_probe(void)
{
    struct mock_smc m;
    struct gspp_smc_ops ops = { &m, mock_smc_call, mock_smc_delay };
    struct gspp_pas_report rep;

    /* 1. Full SM8650 9-target read-only probe with INTERRUPTED + BUSY retries. */
    memset(&m, 0, sizeof(m));
    m.avail_pil_bits = GSPP_PIL_AVAIL_INIT | GSPP_PIL_AVAIL_MEM_SETUP |
                       GSPP_PIL_AVAIL_AUTH_RESET | GSPP_PIL_AVAIL_SHUTDOWN |
                       GSPP_PIL_AVAIL_SUPPORTED | GSPP_PIL_AVAIL_RESV_MEM;
    /* Support ADSP(0), ADSP_DTB(1), MPSS(2), MPSS_DTB(3), GPU_ZAP(4), IRIS_VPU(5). */
    m.supported_pas_bits = (1u << 0) | (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4) | (1u << 5);
    m.inject_interrupt_once = 1u;
    m.inject_busy_signed_once = 1u;
    m.inject_busy_u32_once = 1u;

    assert(gspp_probe_pas_capabilities(&ops, GSPP_PAS_MASK_ALL, &rep) == GSPP_OK);
    assert(m.mutating_calls == 0u);
    assert(rep.convention_ok == 1u);
    assert(rep.pas_supported_avail == 1u);
    assert(rep.pil_avail_mask == m.avail_pil_bits);
    assert(rep.queried_mask == GSPP_PAS_MASK_ALL);
    assert(rep.supported_mask == m.supported_pas_bits);
    assert(rep.quarantined == 0u);
    assert(rep.exchange.interrupt_resumes == 1u);
    assert(rep.exchange.busy_retries == 2u);
    assert(m.delays == 2u);
    /* Verify exact x0..x3 preserved on IRIS_VPU (index 5, PAS 9) & CDSP (index 7, PAS 18). */
    assert(rep.targets[5].pas_id == GSPP_PAS_IRIS_VPU && rep.targets[5].supported == 1u);
    assert(rep.targets[5].reply.x[0] == 0ULL && rep.targets[5].reply.x[1] == 1ULL);
    assert(rep.targets[5].reply.x[2] == 0xaa000009ULL && rep.targets[5].reply.x[3] == 0xbb000001ULL);
    assert(rep.targets[7].pas_id == GSPP_PAS_CDSP && rep.targets[7].supported == 0u);
    assert(rep.targets[7].reply.x[1] == 0ULL && rep.targets[7].reply.x[2] == 0xaa000012ULL);

    /* 2. Reject non-allowlisted PAS ID with zero SMC calls. */
    memset(&m, 0, sizeof(m));
    assert(gspp_probe_single_pas(&ops, 99u, &rep) == GSPP_E_DENIED_PAS && m.calls == 0u);
    assert(gspp_probe_single_pas(&ops, 0u, &rep) == GSPP_E_DENIED_PAS && m.calls == 0u);

    /* 3. Single allowlisted PAS query (GPU ZAP = 13) executes only 1 + 6 + 1 = 8 calls. */
    memset(&m, 0, sizeof(m));
    m.avail_pil_bits = GSPP_PIL_AVAIL_SUPPORTED;
    m.supported_pas_bits = (1u << 4);
    assert(gspp_probe_single_pas(&ops, GSPP_PAS_GPU_ZAP, &rep) == GSPP_OK);
    assert(m.calls == 8u && rep.queried_mask == (1u << 4) && rep.supported_mask == (1u << 4));

    /* 4. Refuse mutating SMC function IDs directly in gspp_smc_query_ro. */
    struct ggs_state ex;
    struct gspp_smc_reply srep;
    memset(&ex, 0, sizeof(ex));
    unsigned before = m.calls;
    assert(gspp_smc_query_ro(&ops, &ex, 0x42000201u, 1u, &srep) == GSPP_E_ARG);
    assert(gspp_smc_query_ro(&ops, &ex, 0x42000202u, 1u, &srep) == GSPP_E_ARG);
    assert(gspp_smc_query_ro(&ops, &ex, 0x42000205u, 1u, &srep) == GSPP_E_ARG);
    assert(gspp_smc_query_ro(&ops, &ex, 0x42000206u, 1u, &srep) == GSPP_E_ARG);
    assert(m.calls == before);

    /* 5. Convention failure stops immediately after call 1. */
    memset(&m, 0, sizeof(m));
    m.fail_convention = 1u;
    assert(gspp_probe_pas_capabilities(&ops, GSPP_PAS_MASK_ALL, &rep) == GSPP_E_CONVENTION);
    assert(m.calls == 1u && rep.convention_ok == 0u);

    /* 6. PAS_IS_SUPPORTED unavailable stops before querying any PAS target. */
    memset(&m, 0, sizeof(m));
    m.avail_pil_bits = GSPP_PIL_AVAIL_INIT; /* missing GSPP_PIL_AVAIL_SUPPORTED */
    assert(gspp_probe_pas_capabilities(&ops, GSPP_PAS_MASK_ALL, &rep) == GSPP_E_UNAVAILABLE);
    assert(m.calls == 7u && rep.queried_mask == 0u);

    /* 7. WAITQ status quarantines immediately and stops further calls. */
    memset(&m, 0, sizeof(m));
    m.avail_pil_bits = GSPP_PIL_AVAIL_SUPPORTED;
    m.inject_waitq_on_pas = GSPP_PAS_MPSS;
    assert(gspp_probe_pas_capabilities(&ops, GSPP_PAS_MASK_ALL, &rep) == GSPP_E_QUARANTINED);
    assert(rep.quarantined == 1u && rep.targets[2].reply.exchange_rc == GGS_WAITQ);
    assert((rep.queried_mask & (1u << 3)) == 0u);

    /* 8. Transport error quarantines cleanly. */
    memset(&m, 0, sizeof(m));
    m.fail_transport_at_call = 1u;
    assert(gspp_probe_pas_capabilities(&ops, GSPP_PAS_MASK_ALL, &rep) == GSPP_E_QUARANTINED);
    assert(rep.quarantined == 1u);

    /* 9. Formatting helper (normal, truncated, edge cases). */
    memset(&m, 0, sizeof(m));
    m.avail_pil_bits = GSPP_PIL_AVAIL_SUPPORTED | GSPP_PIL_AVAIL_INIT;
    m.supported_pas_bits = (1u << 0) | (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4) | (1u << 5);
    assert(gspp_probe_pas_capabilities(&ops, GSPP_PAS_MASK_ALL, &rep) == GSPP_OK);
    char buf[512];
    size_t n = giulia_platform_pas_format_status(&rep, buf, sizeof(buf));
    assert(n > 40u && n < sizeof(buf) && buf[n] == '\0');
    assert(strstr(buf, "GIULIA PLATFORM: pas.probe rc=0 smc64=1"));
    assert(strstr(buf, "adsp=1 adsp_dtb=1 mpss=1 mpss_dtb=1 gpu_zap=1 iris_vpu=1 ipa_fw=0 cdsp=0 cdsp_dtb=0"));
    assert(strstr(buf, "writes=0"));
    char tiny[16];
    size_t tn = giulia_platform_pas_format_status(&rep, tiny, sizeof(tiny));
    assert(tn == 15u && tiny[15] == '\0');
    assert(giulia_platform_pas_format_status(&rep, tiny, 0u) == 0u);
    assert(giulia_platform_pas_format_status(NULL, buf, sizeof(buf)) > 0u);
}

/* ---------------- 2. Synthetic SMEM & IPCC fixture ---------------- */
#define TEST_SMEM_BYTES 0x40000u /* 256 KiB synthetic SMEM */

struct mock_smem {
    uint8_t mem[TEST_SMEM_BYTES];
    unsigned reads;
    unsigned barriers;
    int fail_reads;
};

static void put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static int mock_smem_read(void *cookie, uint32_t offset, void *dst, uint32_t bytes)
{
    struct mock_smem *m = (struct mock_smem *)cookie;
    m->reads++;
    if (m->fail_reads || offset > TEST_SMEM_BYTES || bytes > TEST_SMEM_BYTES - offset) {
        return -1;
    }
    memcpy(dst, m->mem + offset, bytes);
    return 0;
}

static void mock_smem_barrier(void *cookie)
{
    struct mock_smem *m = (struct mock_smem *)cookie;
    m->barriers++;
}

static void build_partition(uint8_t *mem, uint32_t toc_idx, uint32_t off, uint32_t size,
    uint16_t h0, uint16_t h1, uint32_t cacheline)
{
    uint8_t *toc = mem + TEST_SMEM_BYTES - GSPP_SMEM_TOC_TAIL_BYTES;
    uint8_t *e = toc + 32u + 48u * toc_idx;
    put_le32(e + 0u, off);
    put_le32(e + 4u, size);
    put_le32(e + 8u, 0u);
    put_le16(e + 12u, h0);
    put_le16(e + 14u, h1);
    put_le32(e + 16u, cacheline);

    uint8_t *p = mem + off;
    put_le32(p + 0u, GSPP_SMEM_PRT_MAGIC);
    put_le16(p + 4u, h0);
    put_le16(p + 6u, h1);
    put_le32(p + 8u, size);
    put_le32(p + 12u, 32u);
    put_le32(p + 16u, size);
}

static uint8_t *add_uncached_item(uint8_t *mem, uint32_t part_off, uint16_t item, uint32_t payload_bytes)
{
    uint8_t *p = mem + part_off;
    uint32_t u = gspp_le32(p + 12u);
    uint32_t aligned = (payload_bytes + 7u) & ~7u;
    uint8_t *hdr = p + u;
    put_le16(hdr + 0u, GSPP_SMEM_ITEM_MAGIC);
    put_le16(hdr + 2u, item);
    put_le32(hdr + 4u, aligned);
    put_le16(hdr + 8u, (uint16_t)(aligned - payload_bytes));
    put_le16(hdr + 10u, 0u);
    put_le32(hdr + 12u, 0u);
    put_le32(p + 12u, u + 16u + aligned);
    return hdr + 16u;
}

static uint8_t *add_cached_item(uint8_t *mem, uint32_t part_off, uint32_t cacheline,
    uint16_t item, uint32_t payload_bytes)
{
    uint8_t *p = mem + part_off;
    uint32_t c = gspp_le32(p + 16u);
    uint32_t hs = (16u + cacheline - 1u) & ~(cacheline - 1u);
    uint32_t aligned = (payload_bytes + cacheline - 1u) & ~(cacheline - 1u);
    uint32_t hdr_off = c - hs;
    uint32_t data_off = hdr_off - aligned;
    uint8_t *hdr = p + hdr_off;
    put_le16(hdr + 0u, GSPP_SMEM_ITEM_MAGIC);
    put_le16(hdr + 2u, item);
    put_le32(hdr + 4u, aligned);
    put_le16(hdr + 8u, (uint16_t)(aligned - payload_bytes));
    put_le16(hdr + 10u, 0u);
    put_le32(hdr + 12u, 0u);
    put_le32(p + 16u, data_off);
    return p + data_off;
}

static void init_smp2p_item(uint8_t *dst, uint16_t local_pid, uint16_t remote_pid,
    uint32_t flags, const char *name0, uint32_t val0, const char *name1, uint32_t val1)
{
    memset(dst, 0, GSPP_SMP2P_BYTES);
    put_le32(dst + 0u, GSPP_SMP2P_MAGIC);
    dst[4] = 1u;
    put_le16(dst + 8u, local_pid);
    put_le16(dst + 10u, remote_pid);
    put_le16(dst + 12u, GSPP_SMP2P_MAX_ENTRIES);
    uint16_t cnt = (uint16_t)((name0 != NULL) + (name1 != NULL));
    put_le16(dst + 14u, cnt);
    put_le32(dst + 16u, flags);
    if (name0) {
        size_t n = strlen(name0);
        assert(n < 16u);
        memcpy(dst + 20u, name0, n);
        put_le32(dst + 20u + 16u, val0);
    }
    if (name1) {
        size_t n = strlen(name1);
        assert(n < 16u);
        memcpy(dst + 40u, name1, n);
        put_le32(dst + 40u + 16u, val1);
    }
}

struct mock_ipcc {
    uint32_t version;
    uint32_t id;
    uint32_t config;
    uint32_t recv_id;
    uint32_t hwlock3;
    unsigned recv_id_reads;
    int fail_ipcc;
};

static int mock_ipcc_read32(void *cookie, uint32_t off, uint32_t *val)
{
    struct mock_ipcc *m = (struct mock_ipcc *)cookie;
    if (m->fail_ipcc) {
        return -1;
    }
    if (off == GSPP_IPCC_REG_VERSION) { *val = m->version; return 0; }
    if (off == GSPP_IPCC_REG_ID)      { *val = m->id;      return 0; }
    if (off == GSPP_IPCC_REG_CONFIG)  { *val = m->config;  return 0; }
    if (off == GSPP_IPCC_REG_RECV_ID) { m->recv_id_reads++; *val = m->recv_id; return 0; }
    return -1;
}

static int mock_hwlock_read32(void *cookie, uint32_t *val)
{
    struct mock_ipcc *m = (struct mock_ipcc *)cookie;
    *val = m->hwlock3;
    return 0;
}

static void test_smem_and_ipcc_inspector(void)
{
    struct mock_smem ms;
    struct gspp_smem_ro_io sio = { &ms, mock_smem_read, mock_smem_barrier };
    struct gspp_smem_ipc_report rep;

    /* 1. Legacy 0x80900000 falls inside Gunyah hyp [0x80000000, 0x80e00000) -> REJECTED! */
    memset(&ms, 0, sizeof(ms));
    assert(gspp_validate_smem_span(0x80900000ULL, 0x200000u) == GSPP_E_HYP_OVERLAP);
    assert(gspp_inspect_smem_ro(0x80900000ULL, TEST_SMEM_BYTES, &sio, &rep) == GSPP_E_HYP_OVERLAP);
    assert(ms.reads == 0u && rep.smem_span_valid == 0u);
    assert(gspp_validate_smem_span(0x80000000ULL, 0x10000u) == GSPP_E_HYP_OVERLAP);
    assert(gspp_validate_smem_span(0x80dff000ULL, 0x20000u) == GSPP_E_HYP_OVERLAP);
    assert(gspp_validate_smem_span(GSPP_SMEM_PHYS, GSPP_SMEM_BYTES) == GSPP_OK);

    /* 2. Bad TOC magic rejected cleanly. */
    assert(gspp_inspect_smem_ro(GSPP_SMEM_PHYS, TEST_SMEM_BYTES, &sio, &rep) == GSPP_E_FORMAT);
    assert(rep.toc_valid == 0u);

    /* 3. Valid SMEM with UEFI FULL_ADSP running + MPSS stopped-ack + CDSP via global fallback. */
    memset(&ms, 0, sizeof(ms));
    uint8_t *toc = ms.mem + TEST_SMEM_BYTES - GSPP_SMEM_TOC_TAIL_BYTES;
    put_le32(toc + 0u, GSPP_SMEM_TOC_MAGIC);
    put_le32(toc + 4u, 1u);
    put_le32(toc + 8u, 3u);

    /* Entry 0: ADSP private partition (AP=0 <-> ADSP=2) at 0x04000, size 0x14000, cacheline 64. */
    build_partition(ms.mem, 0u, 0x04000u, 0x14000u, 0u, GSPP_HOST_ADSP, 64u);
    uint8_t *adsp_in = add_uncached_item(ms.mem, 0x04000u, GSPP_SMEM_ADSP_SMP2P_IN, GSPP_SMP2P_BYTES);
    init_smp2p_item(adsp_in, GSPP_HOST_ADSP, GSPP_HOST_AP, 0x0u,
                    "slave-kernel", GSPP_SMP2P_BIT_READY | GSPP_SMP2P_BIT_HANDOVER, NULL, 0u);
    uint8_t *adsp_out = add_uncached_item(ms.mem, 0x04000u, GSPP_SMEM_ADSP_SMP2P_OUT, GSPP_SMP2P_BYTES);
    init_smp2p_item(adsp_out, GSPP_HOST_AP, GSPP_HOST_ADSP, 0x0u, "master-kernel", 0u, NULL, 0u);
    uint8_t *adsp_desc = add_uncached_item(ms.mem, 0x04000u, GSPP_SMEM_GLINK_DESC, 32u);
    put_le32(adsp_desc + 0u, 16u);
    put_le32(adsp_desc + 4u, 24u);
    put_le32(adsp_desc + 8u, 8u);
    put_le32(adsp_desc + 12u, 40u);
    (void)add_uncached_item(ms.mem, 0x04000u, GSPP_SMEM_GLINK_TX, 4096u);
    (void)add_cached_item(ms.mem, 0x04000u, 64u, GSPP_SMEM_GLINK_RX, 16384u);

    /* Entry 1: MPSS private partition (AP=0 <-> MPSS=1) at 0x18000, size 0x10000, cacheline 64. */
    build_partition(ms.mem, 1u, 0x18000u, 0x10000u, 0u, GSPP_HOST_MPSS, 64u);
    uint8_t *mpss_in = add_uncached_item(ms.mem, 0x18000u, GSPP_SMEM_MPSS_SMP2P_IN, GSPP_SMP2P_BYTES);
    init_smp2p_item(mpss_in, GSPP_HOST_MPSS, GSPP_HOST_AP, 0x1u,
                    "slave-kernel", GSPP_SMP2P_BIT_STOP_ACK, "ipa", 0x5u);

    /* Entry 2: Global partition (0xfffe/0xfffe) at 0x28000, size 0x10000 (used by CDSP fallback). */
    build_partition(ms.mem, 2u, 0x28000u, 0x10000u, GSPP_SMEM_GLOBAL_HOST, GSPP_SMEM_GLOBAL_HOST, 64u);
    uint8_t *cdsp_in = add_uncached_item(ms.mem, 0x28000u, GSPP_SMEM_CDSP_SMP2P_IN, GSPP_SMP2P_BYTES);
    init_smp2p_item(cdsp_in, GSPP_HOST_CDSP, GSPP_HOST_AP, 0x0u,
                    "slave-kernel", GSPP_SMP2P_BIT_READY, NULL, 0u);

    assert(gspp_inspect_smem_ro(GSPP_SMEM_PHYS, TEST_SMEM_BYTES, &sio, &rep) == GSPP_OK);
    assert(rep.toc_valid == 1u && rep.toc_entries_declared == 3u && rep.toc_entries_valid == 3u);
    assert(rep.global_part_present == 1u);
    /* ADSP UEFI FULL_ADSP already-running detection */
    assert(rep.adsp.part_found == 1u && rep.adsp.part_used_global == 0u);
    assert(rep.adsp.smp2p_in_valid == 1u && rep.adsp.smp2p_ready_bit == 1u && rep.adsp.smp2p_handover_bit == 1u);
    assert(rep.adsp.smp2p_fatal_bit == 0u && rep.adsp.boot_evidence == GSPP_BOOT_UEFI_OR_PRIOR_ACTIVE);
    assert(rep.adsp.glink_desc_present == 1u && rep.adsp.glink_tx_head == 24u && rep.adsp.glink_rx_head == 40u);
    assert(rep.adsp.glink_tx_present == 1u && rep.adsp.glink_rx_present == 1u && rep.adsp.glink_rx_bytes == 16384u);
    /* MPSS stopped-ack + IPA SMP2P */
    assert(rep.mpss.part_found == 1u && rep.mpss.boot_evidence == GSPP_BOOT_STOPPED_ACK);
    assert(rep.mpss.smp2p_stop_ack_bit == 1u && rep.mpss.smp2p_ipa_in_valid == 1u && rep.mpss.smp2p_ipa_in_state == 0x5u);
    /* CDSP fell back to global partition */
    assert(rep.cdsp.part_found == 1u && rep.cdsp.part_used_global == 1u);
    assert(rep.cdsp.boot_evidence == GSPP_BOOT_UEFI_OR_PRIOR_ACTIVE);

    /* 4. FATAL bit takes strict precedence over READY bit. */
    init_smp2p_item(adsp_in, GSPP_HOST_ADSP, GSPP_HOST_AP, 0x0u,
                    "slave-kernel", GSPP_SMP2P_BIT_FATAL | GSPP_SMP2P_BIT_READY, NULL, 0u);
    assert(gspp_inspect_smem_ro(GSPP_SMEM_PHYS, TEST_SMEM_BYTES, &sio, &rep) == GSPP_OK);
    assert(rep.adsp.smp2p_fatal_bit == 1u && rep.adsp.boot_evidence == GSPP_BOOT_FATAL_LATCHED);

    /* 5. Corrupt ADSP partition header flags part_corrupt without crashing. */
    put_le32(ms.mem + 0x04000u, 0xdeadbeefu);
    assert(gspp_inspect_smem_ro(GSPP_SMEM_PHYS, TEST_SMEM_BYTES, &sio, &rep) == GSPP_OK);
    assert(rep.adsp.part_corrupt == 1u && rep.adsp.part_found == 0u);
    assert(rep.mpss.part_found == 1u); /* Independent MPSS partition still inspected cleanly! */

    /* 6. IPCC MPROC (0x00406000) & TCSR HW spinlock #3 safety checks. */
    struct mock_ipcc mi = { 0x00020003u, 0x00010006u, 0x00000001u, 0x00030002u, 0u, 0u, 0 };
    struct gspp_ipcc_ro_io iio = { &mi, mock_ipcc_read32, mock_hwlock_read32 };

    /* CLEAR_ON_RECV_RD=1 -> MUST skip RECV_ID even when allow_recv_peek=1! */
    assert(gspp_inspect_ipcc_ro(&iio, 1u, &rep) == GSPP_OK);
    assert(rep.ipcc.probed == 1u && rep.ipcc.major == 2u && rep.ipcc.minor == 0u && rep.ipcc.step == 3u);
    assert(rep.ipcc.clear_on_recv_rd == 1u && rep.ipcc.recv_id_skipped_for_safety == 1u);
    assert(rep.ipcc.recv_id_read == 0u && mi.recv_id_reads == 0u);
    assert(rep.ipcc.hwlock3_valid == 1u && rep.ipcc.hwlock3_owner == 0u);

    /* CLEAR_ON_RECV_RD=0 with allow_recv_peek=0 -> still skips RECV_ID. */
    mi.config = 0u;
    assert(gspp_inspect_ipcc_ro(&iio, 0u, &rep) == GSPP_OK);
    assert(rep.ipcc.recv_id_skipped_for_safety == 1u && mi.recv_id_reads == 0u);

    /* CLEAR_ON_RECV_RD=0 with allow_recv_peek=1 -> safely peeks RECV_ID. */
    assert(gspp_inspect_ipcc_ro(&iio, 1u, &rep) == GSPP_OK);
    assert(rep.ipcc.recv_id_read == 1u && rep.ipcc.recv_id == 0x00030002u && mi.recv_id_reads == 1u);

    /* Bus error 0xffffffff rejected cleanly. */
    mi.version = 0xffffffffu;
    assert(gspp_inspect_ipcc_ro(&iio, 0u, &rep) == GSPP_E_IO && rep.ipcc.bus_error == 1u);

    /* Formatter verification. */
    mi.version = 0x00020003u;
    assert(gspp_inspect_ipcc_ro(&iio, 0u, &rep) == GSPP_OK);
    char buf[512];
    size_t n = giulia_smem_ipc_format_status(&rep, buf, sizeof(buf));
    assert(n > 40u && buf[n] == '\0');
    assert(strstr(buf, "GIULIA PLATFORM: smem.status pa=0x81d00000"));
    assert(strstr(buf, "ver=0x20003"));
    assert(strstr(buf, "writes=0"));
    char tiny[12];
    assert(giulia_smem_ipc_format_status(&rep, tiny, sizeof(tiny)) == 11u && tiny[11] == '\0');
    assert(giulia_smem_ipc_format_status(NULL, buf, sizeof(buf)) > 0u);
}

/* ---------------- 3. LUN-5 Read-Only Enforcement Guard fixture ---------------- */
#define TEST_LUN5_BLOCKS_PER_PART 8u
#define TEST_OVERLAY_SLOTS        4u

struct mock_lun5_disk {
    uint8_t factory[GML5_PART_COUNT][TEST_LUN5_BLOCKS_PER_PART * GML5_BLOCK_BYTES];
    unsigned read_calls;
};

static int mock_lun5_read(void *cookie, uint32_t part_id, uint64_t lba,
    uint32_t block_count, void *dst)
{
    struct mock_lun5_disk *d = (struct mock_lun5_disk *)cookie;
    if (part_id >= GML5_PART_COUNT || lba >= TEST_LUN5_BLOCKS_PER_PART ||
        block_count == 0u || lba + block_count > TEST_LUN5_BLOCKS_PER_PART) {
        return -1;
    }
    d->read_calls++;
    memcpy(dst, d->factory[part_id] + lba * GML5_BLOCK_BYTES,
           (size_t)block_count * GML5_BLOCK_BYTES);
    return 0;
}

struct mock_var_persist {
    uint8_t saved[GML5_PART_COUNT][TEST_LUN5_BLOCKS_PER_PART * GML5_BLOCK_BYTES];
    unsigned block_writes;
    unsigned syncs;
};

static int mock_var_write(void *cookie, uint32_t part_id, uint64_t lba,
    const uint8_t block[GML5_BLOCK_BYTES])
{
    struct mock_var_persist *p = (struct mock_var_persist *)cookie;
    if (part_id >= GML5_PART_COUNT || lba >= TEST_LUN5_BLOCKS_PER_PART) {
        return -1;
    }
    memcpy(p->saved[part_id] + lba * GML5_BLOCK_BYTES, block, GML5_BLOCK_BYTES);
    p->block_writes++;
    return 0;
}

static int mock_var_sync(void *cookie)
{
    struct mock_var_persist *p = (struct mock_var_persist *)cookie;
    p->syncs++;
    return 0;
}

static void test_lun5_ro_guard_and_overlay(void)
{
    struct gml5_guard g;
    gml5_guard_init(&g);

    /* 1. Raw UFS guard: 100% hard-block on EVERY LUN 5 or EFS partition write. */
    assert(gml5_authorize_raw_ufs_io(&g, 5u, NULL, 1u, 0ULL, 4096u) == GML5_E_LUN5_WRITE_BLOCKED);
    assert(gml5_authorize_raw_ufs_io(&g, 5u, "modemst1", 1u, 10ULL, 4096u) == GML5_E_LUN5_WRITE_BLOCKED);
    assert(gml5_authorize_raw_ufs_io(&g, 5u, "modemst2", 1u, 11ULL, 4096u) == GML5_E_LUN5_WRITE_BLOCKED);
    assert(gml5_authorize_raw_ufs_io(&g, 5u, "fsg", 1u, 12ULL, 4096u) == GML5_E_LUN5_WRITE_BLOCKED);
    assert(gml5_authorize_raw_ufs_io(&g, 5u, "fsc", 1u, 13ULL, 4096u) == GML5_E_LUN5_WRITE_BLOCKED);
    /* Even if caller lies about LUN=0, EFS partition names & /dev/block/sdf* are hard-blocked! */
    assert(gml5_authorize_raw_ufs_io(&g, 0u, "MODEMST1", 1u, 1ULL, 512u) == GML5_E_LUN5_WRITE_BLOCKED);
    assert(gml5_authorize_raw_ufs_io(&g, 0u, "/dev/block/by-name/modemst2_a", 1u, 2ULL, 512u) == GML5_E_LUN5_WRITE_BLOCKED);
    assert(gml5_authorize_raw_ufs_io(&g, 0u, "/dev/block/by-name/fsg", 1u, 3ULL, 512u) == GML5_E_LUN5_WRITE_BLOCKED);
    assert(gml5_authorize_raw_ufs_io(&g, 0u, "fsc_b", 1u, 4ULL, 512u) == GML5_E_LUN5_WRITE_BLOCKED);
    assert(gml5_authorize_raw_ufs_io(&g, 0u, "/dev/block/sdf", 1u, 5ULL, 4096u) == GML5_E_LUN5_WRITE_BLOCKED);
    assert(gml5_authorize_raw_ufs_io(&g, 0u, "/dev/block/sdf3", 1u, 6ULL, 4096u) == GML5_E_LUN5_WRITE_BLOCKED);
    assert(g.blocked_write_attempts == 11ULL);
    assert(g.last_blocked_lba == 6ULL && g.last_blocked_bytes == 4096u);

    /* Reads on LUN 5 are permitted; writes on non-LUN-5 userdata are permitted. */
    assert(gml5_authorize_raw_ufs_io(&g, 5u, "modemst1", 0u, 0ULL, 4096u) == GML5_OK);
    assert(gml5_authorize_raw_ufs_io(&g, 0u, "userdata", 1u, 100ULL, 4096u) == GML5_OK);
    assert(g.read_ops_allowed == 1ULL && g.blocked_write_attempts == 11ULL);

    /* 2. Modem contract action guard. */
    struct gmr_action act;
    memset(&act, 0, sizeof(act));
    act.kind = GMR_ACT_STORAGE_WRITE;
    act.offset = 8192ULL;
    act.bytes = 512u;
    assert(gml5_guard_modem_action(&g, &act, 5u, "modemst1", 0u) == GML5_E_LUN5_WRITE_BLOCKED);
    assert(gml5_guard_modem_action(&g, &act, 0u, "modemst2", 0u) == GML5_E_LUN5_WRITE_BLOCKED);
    assert(gml5_guard_modem_action(&g, &act, 5u, "modemst1", 1u) == GML5_OK);
    assert(g.write_ops_redirected == 1ULL);

    /* 3. Isolated CoW RAM/Overlay store tests. */
    static struct mock_lun5_disk disk;
    static struct mock_lun5_disk orig_snapshot;
    static struct mock_var_persist var_sink;
    static uint8_t overlay_pool[TEST_OVERLAY_SLOTS * GML5_BLOCK_BYTES];
    static struct gml5_store store;

    memset(&disk, 0, sizeof(disk));
    memset(&var_sink, 0, sizeof(var_sink));
    for (unsigned p = 0u; p < GML5_PART_COUNT; p++) {
        for (size_t i = 0u; i < sizeof(disk.factory[p]); i++) {
            disk.factory[p][i] = (uint8_t)((p * 37u + (unsigned)i) & 0xffu);
        }
    }
    memcpy(&orig_snapshot, &disk, sizeof(disk));

    struct gml5_lun5_ro_ops ro_ops = { &disk, mock_lun5_read };
    uint64_t sizes[GML5_PART_COUNT] = {
        TEST_LUN5_BLOCKS_PER_PART * GML5_BLOCK_BYTES,
        TEST_LUN5_BLOCKS_PER_PART * GML5_BLOCK_BYTES,
        TEST_LUN5_BLOCKS_PER_PART * GML5_BLOCK_BYTES,
        TEST_LUN5_BLOCKS_PER_PART * GML5_BLOCK_BYTES
    };

    /* Unsafe persist sink targeting LUN 5 or non-isolated /private/var MUST be rejected! */
    struct gml5_overlay_persist_ops bad_persist_lun5 = { &var_sink, mock_var_write, mock_var_sync, 5u, 1u };
    assert(gml5_store_init(&store, &ro_ops, &bad_persist_lun5, sizes,
                           overlay_pool, sizeof(overlay_pool)) == GML5_E_PERSIST_UNSAFE);
    struct gml5_overlay_persist_ops bad_persist_not_var = { &var_sink, mock_var_write, mock_var_sync, 0u, 0u };
    assert(gml5_store_init(&store, &ro_ops, &bad_persist_not_var, sizes,
                           overlay_pool, sizeof(overlay_pool)) == GML5_E_PERSIST_UNSAFE);

    /* Valid isolated /private/var overlay sink (LUN 0, isolated=1). */
    struct gml5_overlay_persist_ops good_persist = { &var_sink, mock_var_write, mock_var_sync, 0u, 1u };
    assert(gml5_store_init(&store, &ro_ops, &good_persist, sizes,
                           overlay_pool, sizeof(overlay_pool)) == GML5_OK);

    /* Direct physical write flag is ALWAYS hard-blocked. */
    uint8_t patch[64];
    memset(patch, 0x5au, sizeof(patch));
    assert(gml5_store_write(&store, GML5_PART_MODEMST1, 0ULL, patch, sizeof(patch),
                            GML5_WRITE_DIRECT_PHYSICAL) == GML5_E_LUN5_WRITE_BLOCKED);
    assert(store.guard.blocked_write_attempts == 1ULL);
    assert(store.overlay_used == 0u && store.physical_lun5_writes == 0ULL);

    /* Cross-block partial write (offset 4080, len 64 -> spans LBA 0 and LBA 1). */
    assert(gml5_store_write(&store, GML5_PART_MODEMST1, 4080ULL, patch, sizeof(patch),
                            GML5_WRITE_OVERLAY_ONLY) == GML5_OK);
    assert(store.overlay_used == 2u && store.dirty_blocks == 2u && store.physical_lun5_writes == 0ULL);

    /* Read back spanning untouched prefix + patched middle + untouched suffix. */
    uint8_t rbuf[128];
    assert(gml5_store_read(&store, GML5_PART_MODEMST1, 4064ULL, rbuf, sizeof(rbuf)) == GML5_OK);
    assert(memcmp(rbuf, orig_snapshot.factory[GML5_PART_MODEMST1] + 4064u, 16u) == 0);
    assert(memcmp(rbuf + 16u, patch, 64u) == 0);
    assert(memcmp(rbuf + 80u, orig_snapshot.factory[GML5_PART_MODEMST1] + 4144u, 48u) == 0);

    /* Fill remaining 2 overlay slots (total 4), then verify overflow fails atomically. */
    assert(gml5_store_write(&store, GML5_PART_MODEMST2, 0ULL, patch, 16u, GML5_WRITE_OVERLAY_ONLY) == GML5_OK);
    assert(gml5_store_write(&store, GML5_PART_FSG, 0ULL, patch, 16u, GML5_WRITE_OVERLAY_ONLY) == GML5_OK);
    assert(store.overlay_used == TEST_OVERLAY_SLOTS);
    assert(gml5_store_write(&store, GML5_PART_FSC, 0ULL, patch, 16u, GML5_WRITE_OVERLAY_ONLY) == GML5_E_OVERLAY_FULL);
    assert(store.overlay_used == TEST_OVERLAY_SLOTS && store.physical_lun5_writes == 0ULL);

    /* Flush writes ONLY to isolated /private/var sink; LUN 5 remains 100% untouched. */
    assert(gml5_store_flush(&store) == GML5_OK);
    assert(var_sink.block_writes == 4u && var_sink.syncs == 1u);
    assert(store.dirty_blocks == 0u && store.physical_lun5_writes == 0ULL);
    assert(memcmp(&disk.factory, &orig_snapshot.factory, sizeof(disk.factory)) == 0);

    /* Post-init tampering targeting LUN 5 is caught and hard-blocked on flush. */
    assert(gml5_store_write(&store, GML5_PART_MODEMST1, 4080ULL, patch, 8u, GML5_WRITE_OVERLAY_ONLY) == GML5_OK);
    store.persist.target_lun = GML5_PROTECTED_LUN;
    unsigned prev_var_writes = var_sink.block_writes;
    assert(gml5_store_flush(&store) == GML5_E_LUN5_WRITE_BLOCKED);
    assert(var_sink.block_writes == prev_var_writes && store.physical_lun5_writes == 0ULL);

    /* Formatter verification. */
    char buf[256];
    size_t n = gml5_format_status(&store, buf, sizeof(buf));
    assert(n > 30u && buf[n] == '\0');
    assert(strstr(buf, "GIULIA MODEM: lun5_ro=1 phys_lun5_writes=0"));
    assert(strstr(buf, "blocked_writes=2"));
    assert(gml5_format_status(NULL, buf, sizeof(buf)) > 0u);
}

/* ---------------- 4. QUPv3 I2C Hub SE7 & SIA9177 gated chip-ID probe ---------------- */
struct mock_se7_i2c {
    uint16_t id[2];
    unsigned reads;
};

static int mock_se7_read16(void *cookie, uint8_t addr7, uint8_t reg, uint16_t *val)
{
    struct mock_se7_i2c *m = (struct mock_se7_i2c *)cookie;
    m->reads++;
    unsigned ch = addr7 == GSIA9177_ADDR_LEFT ? 0u : 1u;
    if (reg == GSIA9177_REG_CHIP_ID) {
        *val = m->id[ch];
        return 0;
    }
    *val = 0u;
    return 0;
}

static void init_ready_se7_report(struct gsia9177_geni_report *r)
{
    memset(r, 0, sizeof(*r));
    r->stage = GSIA9177_PROBE_PROBED;
    r->s_ahb_on = 1u;
    r->core_on = 1u;
    r->s7_on = 1u;
    r->clocks_ok = 1u;
    r->geni_fw_rev = (GSIA9177_GENI_PROTO_I2C << GSIA9177_GENI_PROTO_SHFT) | 0x01u;
    r->geni_ser_m_clk = GSIA9177_GENI_SER_CLK_EN | (2u << GSIA9177_GENI_SER_CLK_DIV_SHFT);
    r->geni_ios = GSIA9177_GENI_IOS_IDLE_HIGH;
    r->proto = GSIA9177_GENI_PROTO_I2C;
    r->proto_is_i2c = 1u;
    r->bus_idle = 1u;
    r->lines_idle_high = 1u;
    r->fifo_enabled = 1u;
    r->pin_sda.valid = 1u;
    r->pin_sda.func_sel = 1u;
    r->pin_scl.valid = 1u;
    r->pin_scl.func_sel = 1u;
    r->pin_rst_left.valid = 1u;
    r->pin_rst_left.in_level = GSIA9177_RESET_ENABLE_LEVEL;  /* 0 = out of reset */
    r->pin_rst_right.valid = 1u;
    r->pin_rst_right.in_level = GSIA9177_RESET_ENABLE_LEVEL; /* 0 = out of reset */
}

static void test_qupv3_se7_protocol_gate(void)
{
    struct gsia9177_geni_report rep;
    struct mock_se7_i2c bus = { { GSIA9177_ID_REVA, GSIA9177_ID_REVC_MAX }, 0u };
    struct gsia9177_i2c_ro_ops iops = { &bus, mock_se7_read16, NULL };
    struct gsia9177_chip_status st;
    uint32_t gate = 0xffffffffu;

    /* 1. All gates healthy -> both 0x6c and 0x6d chip-ID reads succeed. */
    init_ready_se7_report(&rep);
    assert(gsia9177_geni_fw_version(&rep) == 0x01u);
    assert(gsia9177_geni_ser_clk_enabled(&rep) == 1u);
    assert(gsia9177_geni_ser_clk_div(&rep) == 2u);
    assert(gsia9177_se7_ready_for_i2c_read(&rep, 0u) == GSIA9177_GATE_OK);
    assert(gsia9177_se7_ready_for_i2c_read(&rep, 1u) == GSIA9177_GATE_OK);

    assert(gsia9177_probe_chip_ro_gated(&rep, &iops, 0u, &st, &gate) == GSIA9177_OK);
    assert(gate == GSIA9177_GATE_OK && st.chip_id == GSIA9177_ID_REVA && st.revision == 1u);
    assert(gsia9177_probe_chip_ro_gated(&rep, &iops, 1u, &st, &gate) == GSIA9177_OK);
    assert(gate == GSIA9177_GATE_OK && st.chip_id == GSIA9177_ID_REVC_MAX && st.revision == 3u);

    /* 2. Clock off blocks I2C with GSIA9177_ECLOCK and ZERO I2C reads. */
    bus.reads = 0u;
    init_ready_se7_report(&rep);
    rep.clocks_ok = 0u;
    assert(gsia9177_probe_chip_ro_gated(&rep, &iops, 0u, &st, &gate) == GSIA9177_ECLOCK);
    assert((gate & GSIA9177_GATE_CLOCK_OFF) != 0u && bus.reads == 0u);

    /* 3. Non-I2C protocol (e.g. UART=2) blocks I2C with ZERO I2C reads. */
    init_ready_se7_report(&rep);
    rep.proto = 2u;
    rep.proto_is_i2c = 0u;
    assert(gsia9177_probe_chip_ro_gated(&rep, &iops, 0u, &st, &gate) == GSIA9177_EIO);
    assert((gate & GSIA9177_GATE_NOT_I2C) != 0u && bus.reads == 0u);

    /* 4. Bus busy / lines stuck low / bad pinmux / FIFO disabled each block I2C. */
    init_ready_se7_report(&rep);
    rep.bus_idle = 0u;
    assert(gsia9177_probe_chip_ro_gated(&rep, &iops, 0u, &st, &gate) == GSIA9177_EIO);
    assert((gate & GSIA9177_GATE_BUS_BUSY) != 0u && bus.reads == 0u);

    init_ready_se7_report(&rep);
    rep.lines_idle_high = 0u;
    assert(gsia9177_probe_chip_ro_gated(&rep, &iops, 0u, &st, &gate) == GSIA9177_EIO);
    assert((gate & GSIA9177_GATE_LINES_LOW) != 0u && bus.reads == 0u);

    init_ready_se7_report(&rep);
    rep.pin_sda.func_sel = 0u;
    assert(gsia9177_probe_chip_ro_gated(&rep, &iops, 0u, &st, &gate) == GSIA9177_EIO);
    assert((gate & GSIA9177_GATE_PINMUX_BAD) != 0u && bus.reads == 0u);

    init_ready_se7_report(&rep);
    rep.fifo_enabled = 0u;
    assert(gsia9177_probe_chip_ro_gated(&rep, &iops, 0u, &st, &gate) == GSIA9177_EIO);
    assert((gate & GSIA9177_GATE_FIFO_OFF) != 0u && bus.reads == 0u);

    /* 5. Left amp held in reset (GPIO 173 high) blocks ch 0 only; ch 1 still probes. */
    init_ready_se7_report(&rep);
    rep.pin_rst_left.in_level = GSIA9177_RESET_DISABLE_LEVEL; /* 1 = in reset */
    assert(gsia9177_probe_chip_ro_gated(&rep, &iops, 0u, &st, &gate) == GSIA9177_ERESET);
    assert(gate == GSIA9177_GATE_AMP_RESET && bus.reads == 0u);
    assert(gsia9177_probe_chip_ro_gated(&rep, &iops, 1u, &st, &gate) == GSIA9177_OK);
    assert(gate == GSIA9177_GATE_OK && bus.reads > 0u);

    /* 6. Formatter verification. */
    char buf[256];
    size_t n = gsia9177_format_geni_status(&rep, buf, sizeof(buf));
    assert(n > 30u && buf[n] == '\0');
    assert(strstr(buf, "GIULIA AUDIO: se7.probe stage=2 clk=1 proto=3 i2c=1 fw_ver=1"));
    assert(strstr(buf, "gate_l=0x80 gate_r=0x0 writes=0"));
    assert(gsia9177_format_geni_status(NULL, buf, sizeof(buf)) > 0u);
}

int main(void)
{
    test_scm_pas_probe();
    test_smem_and_ipcc_inspector();
    test_lun5_ro_guard_and_overlay();
    test_qupv3_se7_protocol_gate();
    puts("SM8650 SCM PAS, SMEM/IPCC, LUN-5 RO guard, and QUPv3 SE7 gate checks passed");
    return 0;
}
