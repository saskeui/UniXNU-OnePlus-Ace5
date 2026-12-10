/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host unit & negative-path verification for SM8650 Modem MPSS PAS 38+4 engine
 * (ios16/modem/giulia_modem_mpss_pas.h) with permanent LUN 5 RO enforcement.
 * Compiles cleanly under both C11 and C++14 with -Wall -Wextra -Werror
 * -Wshorten-64-to-32 and ASan+UBSan, plus optional CLI validation of a real
 * GMFWPK1 binary pack produced by scripts/build-ace5-mpss-pack.py.
 */
#if defined(__aarch64__)
#define GMMP_HOST_TEST 1
#define GSPP_HOST_TEST 1
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "giulia_modem_mpss_pas.h"

static void wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

/* Build a valid minimal ELF32 LE MDT blob with PT_NULL(0), PT_LOADs, PT_NULL(hash). */
static size_t build_elf32_mdt(uint8_t *out, uint16_t machine, uint32_t entry,
    const uint32_t *paddrs, const uint32_t *filesz, const uint32_t *memsz,
    const uint32_t *flags, unsigned nload)
{
    unsigned phnum = nload + 2u;
    size_t hdr_bytes = 52u + 32u * (size_t)phnum;
    size_t hash_bytes = 64u;
    memset(out, 0, hdr_bytes + hash_bytes);
    out[0] = 0x7fu; out[1] = 'E'; out[2] = 'L'; out[3] = 'F';
    out[4] = 1u; out[5] = 1u; out[6] = 1u;
    wr16(out + 16u, 2u); /* ET_EXEC */
    wr16(out + 18u, machine);
    wr32(out + 20u, 1u);
    wr32(out + 24u, entry);
    wr32(out + 28u, 52u); /* e_phoff */
    wr16(out + 40u, 52u); /* e_ehsize */
    wr16(out + 42u, 32u); /* e_phentsize */
    wr16(out + 44u, (uint16_t)phnum);

    /* ph[0]: ELF+phdr NULL descriptor */
    wr32(out + 52u + 0u, 0u);
    wr32(out + 52u + 16u, (uint32_t)hdr_bytes);

    /* ph[1..nload]: PT_LOAD segments */
    for (unsigned i = 0u; i < nload; i++) {
        uint8_t *ph = out + 52u + 32u * (i + 1u);
        wr32(ph + 0u, 1u); /* PT_LOAD */
        wr32(ph + 4u, 0x1000u * (i + 1u));
        wr32(ph + 8u, paddrs[i]);
        wr32(ph + 12u, paddrs[i]);
        wr32(ph + 16u, filesz[i]);
        wr32(ph + 20u, memsz[i]);
        wr32(ph + 24u, flags[i]);
        wr32(ph + 28u, 0x1000u);
    }

    /* ph[nload+1]: hash segment PT_NULL with flags (2<<24) */
    {
        uint8_t *ph = out + 52u + 32u * (nload + 1u);
        wr32(ph + 0u, 0u);
        wr32(ph + 4u, (uint32_t)hdr_bytes);
        wr32(ph + 16u, (uint32_t)hash_bytes);
        wr32(ph + 20u, (uint32_t)hash_bytes);
        wr32(ph + 24u, (2u << 24));
    }
    for (size_t i = 0u; i < hash_bytes; i++) {
        out[hdr_bytes + i] = (uint8_t)(0xa0u + (i & 0x3fu));
    }
    return hdr_bytes + hash_bytes;
}

struct test_pack {
    uint8_t *buf;
    size_t bytes;
};

/* Build a valid GMFWPK1 fixture:
 * - image 0: PAS 38 (modem_dtb) @ 0x9b000000, 1 PT_LOAD (4096 B)
 * - image 1: PAS 4  (modem)     @ 0x8bc00000, 3 PT_LOADs:
 *     seg 0: 8192 B file + 4096 B BSS
 *     seg 1: 0 B file + 4096 B pure BSS
 *     seg 2: 2.5 MiB file (> 2 MiB chunk threshold to exercise chunking!)
 */
static struct test_pack build_test_pack(int include_large_chunk)
{
    uint8_t dtb_mdt[512];
    uint32_t dtb_pa[1] = { (uint32_t)GMMP_DTB_PHYS };
    uint32_t dtb_fs[1] = { 4096u };
    uint32_t dtb_ms[1] = { 4096u };
    uint32_t dtb_fl[1] = { 0x08000004u };
    size_t dtb_mdt_len = build_elf32_mdt(dtb_mdt, 1u, (uint32_t)GMMP_DTB_PHYS,
                                         dtb_pa, dtb_fs, dtb_ms, dtb_fl, 1u);

    uint8_t mpss_mdt[512];
    uint32_t big_sz = include_large_chunk ? (2u * 1024u * 1024u + 512u * 1024u) : 4096u;
    uint32_t mp_pa[3] = {
        (uint32_t)GMMP_MPSS_PHYS,
        (uint32_t)GMMP_MPSS_PHYS + 0x4000u,
        (uint32_t)GMMP_MPSS_PHYS + 0x10000u
    };
    uint32_t mp_fs[3] = { 8192u, 0u, big_sz };
    uint32_t mp_ms[3] = { 12288u, 4096u, big_sz };
    uint32_t mp_fl[3] = { 0x08000005u, 0x08000006u, 0x08000004u };
    size_t mpss_mdt_len = build_elf32_mdt(mpss_mdt, 164u, (uint32_t)GMMP_MPSS_PHYS,
                                          mp_pa, mp_fs, mp_ms, mp_fl, 3u);

    uint32_t dtb_meta_off = GMMP_PAGE;
    uint32_t seg0_off = dtb_meta_off + (uint32_t)gmmp_align_page(dtb_mdt_len);
    uint32_t mpss_meta_off = seg0_off + (uint32_t)gmmp_align_page(dtb_fs[0]);
    uint32_t seg1_off = mpss_meta_off + (uint32_t)gmmp_align_page(mpss_mdt_len);
    uint32_t seg3_off = seg1_off + (uint32_t)gmmp_align_page(mp_fs[0]);
    uint32_t total = seg3_off + (uint32_t)gmmp_align_page(mp_fs[2]);

    uint8_t *buf = (uint8_t *)calloc(1u, total);
    assert(buf != NULL);

    /* 64-byte header: magic(8), total(4), images=2(4), segs=4(4), ver=1(4), img_off=64(4), seg_off=192(4) */
    static const uint8_t magic[8] = { 'G','M','F','W','P','K','1',0u };
    memcpy(buf, magic, 8u);
    wr32(buf + 8u, total);
    wr32(buf + 12u, 2u);
    wr32(buf + 16u, 4u); /* 1 DTB + 3 MPSS segments */
    wr32(buf + 20u, 1u);
    wr32(buf + 24u, 64u);
    wr32(buf + 28u, 192u);

    /* Image 0 @ 64: PAS 38 DTB */
    uint8_t *im0 = buf + 64u;
    wr32(im0 + 0u, GMMP_PAS_DTB);
    wr32(im0 + 4u, (uint32_t)GMMP_DTB_PHYS);
    wr32(im0 + 8u, GMMP_DTB_BYTES);
    wr32(im0 + 12u, dtb_meta_off);
    wr32(im0 + 16u, (uint32_t)dtb_mdt_len);
    wr32(im0 + 20u, 0u);
    wr32(im0 + 24u, 1u);
    wr32(im0 + 28u, 0x1000u);
    wr32(im0 + 32u, (uint32_t)GMMP_DTB_PHYS);
    wr32(im0 + 36u, 1u);

    /* Image 1 @ 128: PAS 4 MPSS */
    uint8_t *im1 = buf + 128u;
    wr32(im1 + 0u, GMMP_PAS_MPSS);
    wr32(im1 + 4u, (uint32_t)GMMP_MPSS_PHYS);
    wr32(im1 + 8u, GMMP_MPSS_BYTES);
    wr32(im1 + 12u, mpss_meta_off);
    wr32(im1 + 16u, (uint32_t)mpss_mdt_len);
    wr32(im1 + 20u, 1u);
    wr32(im1 + 24u, 3u);
    wr32(im1 + 28u, 0x10000u + big_sz);
    wr32(im1 + 32u, (uint32_t)GMMP_MPSS_PHYS);
    wr32(im1 + 36u, 1u);

    /* Segment descriptors @ 192 (32 B each) */
    uint8_t *s0 = buf + 192u + 0u * 32u;
    wr32(s0 + 0u, 0u); wr32(s0 + 4u, 1u); wr32(s0 + 8u, 0u);
    wr32(s0 + 12u, dtb_ms[0]); wr32(s0 + 16u, seg0_off);
    wr32(s0 + 20u, dtb_fs[0]); wr32(s0 + 24u, dtb_fl[0]);

    uint8_t *s1 = buf + 192u + 1u * 32u;
    wr32(s1 + 0u, 1u); wr32(s1 + 4u, 1u); wr32(s1 + 8u, 0u);
    wr32(s1 + 12u, mp_ms[0]); wr32(s1 + 16u, seg1_off);
    wr32(s1 + 20u, mp_fs[0]); wr32(s1 + 24u, mp_fl[0]);

    uint8_t *s2 = buf + 192u + 2u * 32u;
    wr32(s2 + 0u, 1u); wr32(s2 + 4u, 2u); wr32(s2 + 8u, 0x4000u);
    wr32(s2 + 12u, mp_ms[1]); wr32(s2 + 16u, 0u);
    wr32(s2 + 20u, 0u); wr32(s2 + 24u, mp_fl[1]);

    uint8_t *s3 = buf + 192u + 3u * 32u;
    wr32(s3 + 0u, 1u); wr32(s3 + 4u, 3u); wr32(s3 + 8u, 0x10000u);
    wr32(s3 + 12u, mp_ms[2]); wr32(s3 + 16u, seg3_off);
    wr32(s3 + 20u, mp_fs[2]); wr32(s3 + 24u, mp_fl[2]);

    memcpy(buf + dtb_meta_off, dtb_mdt, dtb_mdt_len);
    memcpy(buf + mpss_meta_off, mpss_mdt, mpss_mdt_len);
    memset(buf + seg0_off, 0x38, dtb_fs[0]);
    memset(buf + seg1_off, 0x41, mp_fs[0]);
    memset(buf + seg3_off, 0x5a, mp_fs[2]);

    struct test_pack out = { buf, total };
    return out;
}

/* Mock SMEM 2 MiB image with valid TOC and AP(0)<->MPSS(1) partition. */
static void init_mock_smem(uint8_t *smem)
{
    memset(smem, 0, GMMP_SMEM_BYTES);
    uint8_t *toc = smem + (GMMP_SMEM_BYTES - GSPP_SMEM_TOC_TAIL_BYTES);
    wr32(toc + 0u, GSPP_SMEM_TOC_MAGIC);
    wr32(toc + 4u, 1u);
    wr32(toc + 8u, 1u);

    uint32_t part_off = 0x10000u;
    uint32_t part_sz = 0x40000u;
    uint8_t *e = toc + 32u;
    wr32(e + 0u, part_off);
    wr32(e + 4u, part_sz);
    wr16(e + 12u, GSPP_HOST_AP);
    wr16(e + 14u, GMMP_HOST_MPSS);
    wr32(e + 16u, 64u); /* cacheline */

    uint8_t *p = smem + part_off;
    wr32(p + 0u, GSPP_SMEM_PRT_MAGIC);
    wr16(p + 4u, GSPP_HOST_AP);
    wr16(p + 6u, GMMP_HOST_MPSS);
    wr32(p + 8u, part_sz);
    wr32(p + 12u, 32u);      /* uncached free offset */
    wr32(p + 16u, part_sz);  /* cached free offset */
}

static void mock_smem_add_item(uint8_t *smem, uint16_t item, const void *data, uint32_t bytes)
{
    uint8_t *p = smem + 0x10000u;
    uint32_t u = gmmp_u32(p + 12u);
    uint32_t aligned = gmmp_align8(bytes);
    uint8_t *e = p + u;
    wr16(e + 0u, GSPP_SMEM_ITEM_MAGIC);
    wr16(e + 2u, item);
    wr32(e + 4u, aligned);
    wr16(e + 8u, (uint16_t)(aligned - bytes));
    wr16(e + 10u, 0u);
    wr32(e + 12u, 0u);
    memset(e + 16u, 0, aligned);
    if (data && bytes) {
        memcpy(e + 16u, data, bytes);
    }
    wr32(p + 12u, u + 16u + aligned);
}

static void build_smp2p_inbound(uint8_t out[GSPP_SMP2P_BYTES], uint32_t slave_state,
    int with_ipa, uint32_t ipa_state)
{
    memset(out, 0, GSPP_SMP2P_BYTES);
    wr32(out + 0u, GSPP_SMP2P_MAGIC);
    out[4] = 1u;
    wr16(out + 8u, GMMP_HOST_MPSS);
    wr16(out + 10u, GSPP_HOST_AP);
    wr16(out + 12u, GSPP_SMP2P_MAX_ENTRIES);
    wr16(out + 14u, with_ipa ? 2u : 1u);
    wr32(out + 16u, 0x11u); /* flags */
    memcpy(out + 20u, "slave-kernel", 13u);
    wr32(out + 36u, slave_state);
    if (with_ipa) {
        memcpy(out + 40u, "ipa", 4u);
        wr32(out + 56u, ipa_state);
    }
}

struct mock_hw {
    uint8_t *smem;
    uint32_t hwlock;
    uint32_t ipcc_version;
    uint32_t ipcc_config;
    uint32_t ipcc_kicks;
    uint32_t last_ipcc_val;
    int verify_ok;
    int fail_pas4_auth;
    int fail_carveout_at;
    int inject_waitq_on_pas4_auth;
    int inject_fatal_on_poll;
    int inject_stop_ack;
    int fail_pas4_shutdown;
    unsigned carveout_calls;
    size_t max_carveout_chunk;
    uint64_t total_carveout_copied;
    uint64_t total_carveout_zeroed;
    unsigned meta_alloc_count;
    unsigned meta_free_count;
    unsigned aop_on_count;
    unsigned aop_off_count;
    unsigned smc_log_len;
    uint32_t smc_fn_log[64];
    uint64_t smc_a0_log[64];
    unsigned poll_ticks;
    unsigned smem_maps;
    unsigned smem_unmaps;
    unsigned checkpoints;
    uint8_t *smp2p_in_slot;
};

static int mock_verify_pack(void *cookie, const void *pack, size_t bytes)
{
    const struct mock_hw *hw = (const struct mock_hw *)cookie;
    (void)pack;
    (void)bytes;
    return hw->verify_ok ? 1 : 0;
}

static int mock_smc_call(void *cookie, struct ggs_regs *r)
{
    struct mock_hw *hw = (struct mock_hw *)cookie;
    uint32_t fn = (uint32_t)r->x[0];
    uint64_t a0 = r->x[2];
    if (hw->smc_log_len < 64u) {
        hw->smc_fn_log[hw->smc_log_len] = fn;
        hw->smc_a0_log[hw->smc_log_len] = a0;
        hw->smc_log_len++;
    }
    if (fn == GSPP_SMC_INFO_AVAIL_FAST || fn == GSPP_SMC_INFO_AVAIL_STD) {
        r->x[0] = 0ULL;
        r->x[1] = 1ULL;
        return 0;
    }
    if (fn == GMMP_SMC_PAS_SUPPORTED) {
        r->x[0] = 0ULL;
        r->x[1] = (a0 == GMMP_PAS_DTB || a0 == GMMP_PAS_MPSS) ? 1ULL : 0ULL;
        return 0;
    }
    if (fn == (0x42000200u | GMMP_PAS_CMD_INIT) ||
        fn == (0x42000200u | GMMP_PAS_CMD_MEM_SETUP)) {
        r->x[0] = 0ULL;
        r->x[1] = 0ULL;
        return 0;
    }
    if (fn == (0x42000200u | GMMP_PAS_CMD_AUTH)) {
        if (a0 == GMMP_PAS_MPSS && hw->inject_waitq_on_pas4_auth) {
            r->x[0] = 2ULL; /* QCOM_SCM_WAITQ_SLEEP */
            r->x[1] = 0ULL;
            return 0;
        }
        if (a0 == GMMP_PAS_MPSS && hw->fail_pas4_auth) {
            r->x[0] = (uint64_t)(int64_t)(-2); /* secure error */
            r->x[1] = 1ULL;
            return 0;
        }
        if (a0 == GMMP_PAS_MPSS) {
            /* Simulate MPSS publishing inbound SMP2P item 435 initially LOW. */
            uint8_t init_in[GSPP_SMP2P_BYTES];
            build_smp2p_inbound(init_in, 0u, 1, 0u);
            mock_smem_add_item(hw->smem, GMMP_SMEM_SMP2P_IN, init_in, GSPP_SMP2P_BYTES);
            /* Record pointer to item 435 payload inside mock SMEM */
            struct gmmp_smem_part part;
            assert(gmmp_smem_resolve_mpss(hw->smem, GMMP_SMEM_BYTES, &part) == GMMP_OK);
            volatile uint8_t *p = NULL;
            uint32_t sz = 0u;
            assert(gmmp_smem_get_item(&part, GMMP_SMEM_SMP2P_IN, &p, &sz) == 1);
            hw->smp2p_in_slot = (uint8_t *)(uintptr_t)p;
        }
        r->x[0] = 0ULL;
        r->x[1] = 0ULL;
        return 0;
    }
    if (fn == (0x42000200u | GMMP_PAS_CMD_SHUTDOWN)) {
        if (a0 == GMMP_PAS_MPSS && hw->fail_pas4_shutdown) {
            r->x[0] = (uint64_t)(int64_t)(-1);
            r->x[1] = 1ULL;
            return 0;
        }
        r->x[0] = 0ULL;
        r->x[1] = 0ULL;
        return 0;
    }
    r->x[0] = (uint64_t)(int64_t)(-1);
    return 0;
}

static int mock_delay_ms(void *cookie, unsigned ms)
{
    struct mock_hw *hw = (struct mock_hw *)cookie;
    (void)ms;
    hw->poll_ticks++;
    if (hw->smp2p_in_slot && hw->poll_ticks == 2u) {
        if (hw->inject_fatal_on_poll) {
            static const char msg[] = "MPSS_ERR: mock_rf_cal_fatal_421";
            mock_smem_add_item(hw->smem, GMMP_SMEM_CRASH, msg, (uint32_t)sizeof(msg));
            wr32(hw->smp2p_in_slot + 36u, GSPP_SMP2P_BIT_FATAL);
        } else {
            uint8_t rx_dummy[64];
            memset(rx_dummy, 0x77, sizeof(rx_dummy));
            mock_smem_add_item(hw->smem, GMMP_SMEM_GLINK_RX, rx_dummy, (uint32_t)sizeof(rx_dummy));
            wr32(hw->smp2p_in_slot + 36u, GSPP_SMP2P_BIT_READY | GSPP_SMP2P_BIT_HANDOVER);
            wr32(hw->smp2p_in_slot + 56u, 0x3u); /* ipa state */
        }
    }
    return 0;
}

static int mock_delay_us(void *cookie, unsigned us)
{
    (void)cookie;
    (void)us;
    return 0;
}

static int mock_meta_alloc(void *cookie, unsigned img_idx, const void *blob,
    size_t bytes, uint64_t *pa_out)
{
    struct mock_hw *hw = (struct mock_hw *)cookie;
    (void)blob;
    (void)bytes;
    hw->meta_alloc_count++;
    *pa_out = UINT64_C(0x880000000) + (uint64_t)img_idx * UINT64_C(0x10000);
    return 0;
}

static void mock_meta_free(void *cookie, unsigned img_idx)
{
    struct mock_hw *hw = (struct mock_hw *)cookie;
    (void)img_idx;
    hw->meta_free_count++;
}

static int mock_carveout_write(void *cookie, uint64_t pa, const void *src, size_t bytes)
{
    struct mock_hw *hw = (struct mock_hw *)cookie;
    assert(pa >= GMMP_CARVEOUT_PHYS);
    assert(pa - GMMP_CARVEOUT_PHYS + bytes <= (uint64_t)GMMP_CARVEOUT_BYTES);
    assert(bytes <= (size_t)GMMP_CARVEOUT_CHUNK_BYTES);
    hw->carveout_calls++;
    if (bytes > hw->max_carveout_chunk) {
        hw->max_carveout_chunk = bytes;
    }
    if (hw->fail_carveout_at > 0 && (int)hw->carveout_calls == hw->fail_carveout_at) {
        return -1;
    }
    if (src) {
        hw->total_carveout_copied += (uint64_t)bytes;
    } else {
        hw->total_carveout_zeroed += (uint64_t)bytes;
    }
    return 0;
}

static volatile uint8_t *mock_smem_map(void *cookie, uint64_t pa, size_t bytes)
{
    struct mock_hw *hw = (struct mock_hw *)cookie;
    assert(pa == GMMP_SMEM_PHYS && bytes == GMMP_SMEM_BYTES);
    hw->smem_maps++;
    return (volatile uint8_t *)hw->smem;
}

static void mock_smem_unmap(void *cookie, volatile uint8_t *va, size_t bytes)
{
    struct mock_hw *hw = (struct mock_hw *)cookie;
    (void)va;
    (void)bytes;
    hw->smem_unmaps++;
}

static int mock_mmio_read32(void *cookie, uint64_t pa, uint32_t *val)
{
    const struct mock_hw *hw = (const struct mock_hw *)cookie;
    if (pa == GMMP_MUTEX_PHYS) {
        *val = hw->hwlock;
        return 0;
    }
    if (pa == GMMP_IPCC_MPROC_PHYS) {
        *val = hw->ipcc_version;
        return 0;
    }
    if (pa == GMMP_IPCC_MPROC_PHYS + 4ULL) {
        *val = hw->ipcc_config;
        return 0;
    }
    return -1;
}

static int mock_mmio_write32(void *cookie, uint64_t pa, uint32_t val)
{
    struct mock_hw *hw = (struct mock_hw *)cookie;
    if (pa == GMMP_MUTEX_PHYS) {
        if (val == 1u && hw->hwlock == 0u) {
            hw->hwlock = 1u;
        } else if (val == 0u) {
            hw->hwlock = 0u;
        }
        return 0;
    }
    if (pa == GMMP_IPCC_SEND_PHYS) {
        hw->ipcc_kicks++;
        hw->last_ipcc_val = val;
        if (val == GMMP_IPCC_MPSS_SMP2P && hw->inject_stop_ack && hw->smp2p_in_slot) {
            uint32_t cur = gmmp_u32(hw->smp2p_in_slot + 36u);
            wr32(hw->smp2p_in_slot + 36u, cur | GSPP_SMP2P_BIT_STOP_ACK);
        }
        return 0;
    }
    return -1;
}

static void mock_barrier(void *cookie)
{
    (void)cookie;
}

static int mock_aop_load_state(void *cookie, unsigned enable)
{
    struct mock_hw *hw = (struct mock_hw *)cookie;
    if (enable) {
        hw->aop_on_count++;
    } else {
        hw->aop_off_count++;
    }
    return 0;
}

static void mock_checkpoint(void *cookie, const char *step, uint32_t a, uint32_t b)
{
    struct mock_hw *hw = (struct mock_hw *)cookie;
    assert(step != NULL && step[0] != '\0');
    (void)a;
    (void)b;
    hw->checkpoints++;
}

static struct gmmp_ops make_ops(struct mock_hw *hw)
{
    struct gmmp_ops ops;
    memset(&ops, 0, sizeof(ops));
    ops.cookie = hw;
    ops.verify_pack = mock_verify_pack;
    ops.smc_call = mock_smc_call;
    ops.delay_ms = mock_delay_ms;
    ops.delay_us = mock_delay_us;
    ops.meta_alloc = mock_meta_alloc;
    ops.meta_free = mock_meta_free;
    ops.carveout_write = mock_carveout_write;
    ops.smem_map = mock_smem_map;
    ops.smem_unmap = mock_smem_unmap;
    ops.mmio_read32 = mock_mmio_read32;
    ops.mmio_write32 = mock_mmio_write32;
    ops.barrier = mock_barrier;
    ops.aop_load_state = mock_aop_load_state;
    ops.checkpoint = mock_checkpoint;
    return ops;
}

static struct gmmp_memmap ace5_clean_memmap(void)
{
    struct gmmp_memmap mm;
    memset(&mm, 0, sizeof(mm));
    mm.xnu_ram_base = UINT64_C(0x800000000);
    mm.xnu_ram_bytes = UINT64_C(0x300000000); /* 12 GiB high RAM */
    mm.fb_base = UINT64_C(0xd5100000);
    mm.fb_bytes = UINT64_C(0x02b00000);
    return mm;
}

static int ro_smem_read(void *cookie, uint32_t off, void *dst, uint32_t bytes)
{
    const uint8_t *smem = (const uint8_t *)cookie;
    if (off > GMMP_SMEM_BYTES || bytes > GMMP_SMEM_BYTES - off) {
        return -1;
    }
    memcpy(dst, smem + off, bytes);
    return 0;
}

static int ro_ipcc_read32(void *cookie, uint32_t off, uint32_t *val)
{
    const struct mock_hw *hw = (const struct mock_hw *)cookie;
    if (off == GSPP_IPCC_REG_VERSION) {
        *val = hw->ipcc_version;
        return 0;
    }
    if (off == GSPP_IPCC_REG_ID) {
        *val = 0x100u;
        return 0;
    }
    if (off == GSPP_IPCC_REG_CONFIG) {
        *val = hw->ipcc_config;
        return 0;
    }
    return -1;
}

static int ro_hwl_read32(void *cookie, uint32_t *val)
{
    const struct mock_hw *hw = (const struct mock_hw *)cookie;
    *val = hw->hwlock;
    return 0;
}

static void test_gpio_and_qmp_wire(void)
{
    assert(gmmp_gpio_allowed(36u) == 0);
    assert(gmmp_gpio_allowed(37u) == 0);
    assert(gmmp_gpio_allowed(38u) == 0);
    assert(gmmp_gpio_allowed(39u) == 0);
    assert(gmmp_gpio_allowed(74u) == 0);
    assert(gmmp_gpio_allowed(0u) == 1);
    assert(gmmp_gpio_allowed(35u) == 1);
    assert(gmmp_gpio_allowed(40u) == 1);
    assert(gmmp_gpio_allowed(75u) == 1);

    uint32_t on_w[GMMP_QMP_CMD_WORDS];
    uint32_t off_w[GMMP_QMP_CMD_WORDS];
    assert(gmmp_format_qmp_load_state(1u, on_w) == GMMP_OK);
    assert(gmmp_format_qmp_load_state(0u, off_w) == GMMP_OK);
    assert(gmmp_format_qmp_load_state(1u, NULL) == GMMP_E_ARG);
    assert(strstr((const char *)on_w, "name: modem, val: on") != NULL);
    assert(strstr((const char *)off_w, "name: modem, val: off") != NULL);
}

static void test_carveout_disjointness(void)
{
    struct gmmp_memmap mm = ace5_clean_memmap();
    uint32_t mask = 0xffffffffu;
    assert(gmmp_validate_carveout_disjoint(&mm, &mask) == GMMP_OK);
    assert(mask == 0u);

    /* Zero RAM rejected */
    mm.xnu_ram_bytes = 0ULL;
    assert(gmmp_validate_carveout_disjoint(&mm, &mask) == GMMP_E_CARVEOUT_OVERLAP);
    assert((mask & GMMP_CONFLICT_BAD_INPUT) != 0u);

    /* XNU RAM overlapping MPSS carveout rejected */
    mm = ace5_clean_memmap();
    mm.xnu_ram_base = UINT64_C(0x88000000);
    mm.xnu_ram_bytes = UINT64_C(0x10000000);
    assert(gmmp_validate_carveout_disjoint(&mm, &mask) == GMMP_E_CARVEOUT_OVERLAP);
    assert((mask & GMMP_CONFLICT_XNU_RAM) != 0u);

    /* Framebuffer overlapping MPSS DTB rejected */
    mm = ace5_clean_memmap();
    mm.fb_base = UINT64_C(0x9b040000);
    mm.fb_bytes = UINT64_C(0x00100000);
    assert(gmmp_validate_carveout_disjoint(&mm, &mask) == GMMP_E_CARVEOUT_OVERLAP);
    assert((mask & GMMP_CONFLICT_FRAMEBUFFER) != 0u);

    /* Extra span (e.g., firmware pack phys) overlapping MPSS rejected */
    mm = ace5_clean_memmap();
    mm.extra[0].phys = UINT64_C(0x90000000);
    mm.extra[0].bytes = UINT64_C(0x01000000);
    mm.extra_count = 1u;
    assert(gmmp_validate_carveout_disjoint(&mm, &mask) == GMMP_E_CARVEOUT_OVERLAP);
    assert((mask & GMMP_CONFLICT_EXTRA_SPAN) != 0u);

    /* Extra span outside MPSS carveout (e.g., in high RAM) allowed */
    mm.extra[0].phys = UINT64_C(0x8a0000000);
    mm.extra[0].bytes = UINT64_C(0x0a000000);
    assert(gmmp_validate_carveout_disjoint(&mm, &mask) == GMMP_OK);
    assert(mask == 0u);
}

static void test_gates_and_lun5_redline(uint8_t *smem, const struct test_pack *tp)
{
    struct mock_hw hw;
    memset(&hw, 0, sizeof(hw));
    hw.smem = smem;
    hw.verify_ok = 1;
    hw.ipcc_version = 0x20003u;
    hw.ipcc_config = 1u;
    init_mock_smem(smem);

    struct gmmp_ops ops = make_ops(&hw);
    struct gmmp_memmap mm = ace5_clean_memmap();
    struct gmmp_config cfg;
    struct gmmp_state st;
    memset(&st, 0, sizeof(st));

    /* Gate 1: debug_enabled == 0 -> GMMP_E_GATE, writes=0, smc=0 */
    gmmp_default_config(&cfg);
    cfg.debug_enabled = 0u;
    cfg.mpss_opt_in = 1u;
    assert(gmmp_start(&ops, &cfg, &mm, NULL, tp->buf, tp->bytes, &st) == GMMP_E_GATE);
    assert(st.hw_writes == 0ULL && st.physical_lun5_writes == 0ULL && hw.smc_log_len == 0u);

    /* Gate 2: mpss_opt_in == 0 -> GMMP_E_GATE, writes=0, smc=0 */
    gmmp_default_config(&cfg);
    cfg.debug_enabled = 1u;
    cfg.mpss_opt_in = 0u;
    assert(gmmp_start(&ops, &cfg, &mm, NULL, tp->buf, tp->bytes, &st) == GMMP_E_GATE);
    assert(st.hw_writes == 0ULL && st.physical_lun5_writes == 0ULL && hw.smc_log_len == 0u);

    /* Gate 3: lun5_ro_confirmed == 0 -> GMMP_E_LUN5_VIOLATION, writes=0 */
    gmmp_default_config(&cfg);
    cfg.debug_enabled = 1u;
    cfg.mpss_opt_in = 1u;
    cfg.lun5_ro_confirmed = 0u;
    assert(gmmp_start(&ops, &cfg, &mm, NULL, tp->buf, tp->bytes, &st) == GMMP_E_LUN5_VIOLATION);
    assert(st.hw_writes == 0ULL && st.physical_lun5_writes == 0ULL && hw.smc_log_len == 0u);

    /* Gate 4: tampered gml5_store with physical_lun5_writes > 0 -> GMMP_E_LUN5_VIOLATION */
    struct gml5_store bad_store;
    memset(&bad_store, 0, sizeof(bad_store));
    gml5_guard_init(&bad_store.guard);
    bad_store.physical_lun5_writes = 1ULL;
    cfg.lun5_ro_confirmed = 1u;
    assert(gmmp_start(&ops, &cfg, &mm, &bad_store, tp->buf, tp->bytes, &st) == GMMP_E_LUN5_VIOLATION);
    assert(hw.smc_log_len == 0u);

    /* Gate 5: SHA-256 pin mismatch -> GMMP_E_PIN, writes=0, smc=0 */
    hw.verify_ok = 0;
    assert(gmmp_start(&ops, &cfg, &mm, NULL, tp->buf, tp->bytes, &st) == GMMP_E_PIN);
    assert(st.hw_writes == 0ULL && hw.smc_log_len == 0u);

    /* Gate 6: Read-only status probe -> writes=0, smc=0, lun5_ro=1 */
    struct gmmp_ro_snapshot ro;
    const struct gspp_smem_ro_io smem_ro = { smem, ro_smem_read, mock_barrier };
    const struct gspp_ipcc_ro_io ipcc_ro = { &hw, ro_ipcc_read32, ro_hwl_read32 };
    assert(gmmp_status_ro(&mm, tp->buf, tp->bytes, 1u, 0u, 0u, 0u,
                          &smem_ro, &ipcc_ro, &ro) == GMMP_OK);
    assert(ro.lun5_ro_enforced == 1u && ro.physical_lun5_writes == 0ULL);
    assert(ro.carveout_disjoint == 1u && ro.conflict_mask == 0u);
    assert(ro.pack_present == 1u && ro.pack_verified == 1u && ro.segment_count == 4u);
    assert(ro.smem_ipc.mpss.part_found == 1u);
    assert(ro.smem_ipc.ipcc_result == GSPP_OK && ro.smem_ipc.ipcc.version == 0x20003u);
    assert(hw.smc_log_len == 0u && hw.ipcc_kicks == 0u && hw.carveout_calls == 0u);
}

static void test_full_pas38_pas4_and_stop(uint8_t *smem, const struct test_pack *tp)
{
    struct mock_hw hw;
    memset(&hw, 0, sizeof(hw));
    hw.smem = smem;
    hw.verify_ok = 1;
    hw.ipcc_version = 0x20003u;
    hw.ipcc_config = 1u;
    hw.inject_stop_ack = 1;
    init_mock_smem(smem);

    struct gml5_store lun5;
    memset(&lun5, 0, sizeof(lun5));
    gml5_guard_init(&lun5.guard);
    lun5.physical_lun5_writes = 0ULL;

    struct gmmp_ops ops = make_ops(&hw);
    struct gmmp_memmap mm = ace5_clean_memmap();
    struct gmmp_config cfg;
    gmmp_default_config(&cfg);
    cfg.debug_enabled = 1u;
    cfg.mpss_opt_in = 1u;
    cfg.ready_timeout_ms = 50u;
    cfg.stop_ack_timeout_ms = 20u;

    struct gmmp_state st;
    memset(&st, 0, sizeof(st));
    assert(gmmp_start(&ops, &cfg, &mm, &lun5, tp->buf, tp->bytes, &st) == GMMP_OK);
    assert(st.running == 1u && st.stage == GMMP_STAGE_RUNNING);
    assert(st.pas38_auth == 1u && st.pas4_auth == 1u);
    assert(st.smp2p_ready == 1u && st.smp2p_handover == 1u);
    assert(st.smp2p_ipa_state == 0x3u);
    assert(st.glink_rx_present == 1u && st.glink_rx_bytes == 64u);
    assert(st.aop_voted_on == 1u && hw.aop_on_count == 1u);
    assert(st.physical_lun5_writes == 0ULL && st.lun5_guard.hard_ro_enforced == 1u);
    assert(hw.meta_alloc_count == 2u && hw.meta_free_count == 0u);
    assert(hw.max_carveout_chunk == (size_t)GMMP_CARVEOUT_CHUNK_BYTES);
    assert(hw.total_carveout_copied == 4096ULL + 8192ULL + (2ULL * 1024ULL * 1024ULL + 512ULL * 1024ULL));
    assert(hw.total_carveout_zeroed == 4096ULL + 4096ULL);
    assert(hw.hwlock == 0u);
    assert(hw.ipcc_kicks == 1u && hw.last_ipcc_val == GMMP_IPCC_MPSS_SMP2P);

    /* Verify exact PAS 38 -> PAS 4 SCM call sequence (indices 8..13 after 8 probes). */
    assert(hw.smc_log_len == 14u);
    assert(hw.smc_fn_log[0] == GSPP_SMC_INFO_AVAIL_FAST);
    assert(hw.smc_fn_log[6] == GMMP_SMC_PAS_SUPPORTED && hw.smc_a0_log[6] == GMMP_PAS_DTB);
    assert(hw.smc_fn_log[7] == GMMP_SMC_PAS_SUPPORTED && hw.smc_a0_log[7] == GMMP_PAS_MPSS);
    assert(hw.smc_fn_log[8] == (0x42000200u | GMMP_PAS_CMD_INIT) && hw.smc_a0_log[8] == GMMP_PAS_DTB);
    assert(hw.smc_fn_log[9] == (0x42000200u | GMMP_PAS_CMD_MEM_SETUP) && hw.smc_a0_log[9] == GMMP_PAS_DTB);
    assert(hw.smc_fn_log[10] == (0x42000200u | GMMP_PAS_CMD_AUTH) && hw.smc_a0_log[10] == GMMP_PAS_DTB);
    assert(hw.smc_fn_log[11] == (0x42000200u | GMMP_PAS_CMD_INIT) && hw.smc_a0_log[11] == GMMP_PAS_MPSS);
    assert(hw.smc_fn_log[12] == (0x42000200u | GMMP_PAS_CMD_MEM_SETUP) && hw.smc_a0_log[12] == GMMP_PAS_MPSS);
    assert(hw.smc_fn_log[13] == (0x42000200u | GMMP_PAS_CMD_AUTH) && hw.smc_a0_log[13] == GMMP_PAS_MPSS);

    /* Duplicate start rejected while running. */
    assert(gmmp_start(&ops, &cfg, &mm, &lun5, tp->buf, tp->bytes, &st) == GMMP_E_ALREADY_RUNNING);

    /* Verify freestanding formatters contain lun5_ro=1 phys_lun5_writes=0. */
    struct gmmp_ro_snapshot ro;
    memset(&ro, 0, sizeof(ro));
    ro.mpss_opt_in = 1u; ro.debug_enabled = 1u; ro.pack_verified = 1u;
    ro.carveout_disjoint = 1u; ro.pack_bytes = (uint32_t)tp->bytes;
    char buf[384];
    size_t n1 = giulia_modem_mpss_format_status(&st, &ro, buf, sizeof(buf));
    assert(n1 > 0u && strstr(buf, "stage=running") != NULL);
    assert(strstr(buf, "pas38=1 pas4=1 smp2p=1 rx=1") != NULL);
    assert(strstr(buf, "lun5_ro=1 phys_lun5_writes=0") != NULL);
    size_t n2 = giulia_modem_mpss_format_detail(&st, &ro, buf, sizeof(buf));
    assert(n2 > 0u && strstr(buf, "GIULIA MODEM MPSS DETAIL:") != NULL);
    assert(giulia_modem_mpss_format_status(&st, &ro, buf, 16u) == 15u);
    assert(giulia_modem_mpss_format_status(&st, &ro, NULL, 0u) == 0u);

    /* Clean stop: SMP2P STOP_REQ -> STOP_ACK -> PAS_SHUTDOWN(4) -> PAS_SHUTDOWN(38) -> AOP off. */
    assert(gmmp_stop(&ops, &cfg, &st) == GMMP_OK);
    assert(st.running == 0u && st.stage == GMMP_STAGE_IDLE && st.smp2p_stop_ack == 1u);
    assert(st.pas38_auth == 0u && st.pas4_auth == 0u && st.quarantined == 0u);
    assert(hw.smc_log_len == 16u);
    assert(hw.smc_fn_log[14] == (0x42000200u | GMMP_PAS_CMD_SHUTDOWN) && hw.smc_a0_log[14] == GMMP_PAS_MPSS);
    assert(hw.smc_fn_log[15] == (0x42000200u | GMMP_PAS_CMD_SHUTDOWN) && hw.smc_a0_log[15] == GMMP_PAS_DTB);
    assert(hw.aop_off_count == 1u && hw.meta_free_count == 2u && hw.smem_unmaps == hw.smem_maps);
    assert(st.physical_lun5_writes == 0ULL);
}

static void test_rollback_fatal_waitq_stale(uint8_t *smem, const struct test_pack *tp)
{
    struct gmmp_memmap mm = ace5_clean_memmap();
    struct gmmp_config cfg;
    gmmp_default_config(&cfg);
    cfg.debug_enabled = 1u;
    cfg.mpss_opt_in = 1u;
    cfg.ready_timeout_ms = 20u;

    /* Case A: PAS 4 AUTH secure error -> rolls back PAS 38 + AOP off + frees meta */
    {
        struct mock_hw hw;
        memset(&hw, 0, sizeof(hw));
        hw.smem = smem; hw.verify_ok = 1; hw.fail_pas4_auth = 1;
        init_mock_smem(smem);
        struct gmmp_ops ops = make_ops(&hw);
        struct gmmp_state st;
        memset(&st, 0, sizeof(st));
        assert(gmmp_start(&ops, &cfg, &mm, NULL, tp->buf, tp->bytes, &st) == GMMP_E_SCM_SECURE);
        assert(st.stage == GMMP_STAGE_ROLLED_BACK && st.rollback_attempted == 1u && st.rollback_ok == 1u);
        assert(st.quarantined == 0u && st.pas38_auth == 0u && st.pas4_auth == 0u);
        assert(hw.aop_off_count == 1u && hw.meta_free_count == 2u && hw.smem_unmaps == hw.smem_maps);
        assert(st.physical_lun5_writes == 0ULL);
    }

    /* Case B: Carveout copy failure during PAS 4 -> rolls back PAS 38 cleanly */
    {
        struct mock_hw hw;
        memset(&hw, 0, sizeof(hw));
        hw.smem = smem; hw.verify_ok = 1; hw.fail_carveout_at = 3;
        init_mock_smem(smem);
        struct gmmp_ops ops = make_ops(&hw);
        struct gmmp_state st;
        memset(&st, 0, sizeof(st));
        assert(gmmp_start(&ops, &cfg, &mm, NULL, tp->buf, tp->bytes, &st) == GMMP_E_CARVEOUT_COPY);
        assert(st.stage == GMMP_STAGE_ROLLED_BACK && st.rollback_ok == 1u && st.quarantined == 0u);
        assert(hw.meta_free_count == 2u && hw.aop_off_count == 1u);
    }

    /* Case C: MPSS SMP2P FATAL + SMEM crash reason 421 -> rolls back PAS 4 then PAS 38 */
    {
        struct mock_hw hw;
        memset(&hw, 0, sizeof(hw));
        hw.smem = smem; hw.verify_ok = 1; hw.inject_fatal_on_poll = 1;
        init_mock_smem(smem);
        struct gmmp_ops ops = make_ops(&hw);
        struct gmmp_state st;
        memset(&st, 0, sizeof(st));
        assert(gmmp_start(&ops, &cfg, &mm, NULL, tp->buf, tp->bytes, &st) == GMMP_E_MPSS_FATAL);
        assert(st.smp2p_fatal == 1u && st.crash_msg_present == 1u);
        assert(strstr(st.crash_msg, "mock_rf_cal_fatal_421") != NULL);
        assert(st.stage == GMMP_STAGE_ROLLED_BACK && st.rollback_ok == 1u && st.quarantined == 0u);
        assert(hw.meta_free_count == 2u && hw.aop_off_count == 1u);
    }

    /* Case D: SCM WAITQ during PAS 4 AUTH -> immediate quarantine, metadata pinned */
    {
        struct mock_hw hw;
        memset(&hw, 0, sizeof(hw));
        hw.smem = smem; hw.verify_ok = 1; hw.inject_waitq_on_pas4_auth = 1;
        init_mock_smem(smem);
        struct gmmp_ops ops = make_ops(&hw);
        struct gmmp_state st;
        memset(&st, 0, sizeof(st));
        assert(gmmp_start(&ops, &cfg, &mm, NULL, tp->buf, tp->bytes, &st) == GMMP_E_QUARANTINED);
        assert(st.quarantined == 1u && st.stage == GMMP_STAGE_QUARANTINED);
        assert(hw.meta_free_count == 0u); /* pinned on quarantine */
        assert(gmmp_start(&ops, &cfg, &mm, NULL, tp->buf, tp->bytes, &st) == GMMP_E_QUARANTINED);
        assert(gmmp_stop(&ops, &cfg, &st) == GMMP_E_QUARANTINED);
    }

    /* Case E: Stale pre-existing SMP2P READY -> rejected at preflight with writes=0 */
    {
        struct mock_hw hw;
        memset(&hw, 0, sizeof(hw));
        hw.smem = smem; hw.verify_ok = 1;
        init_mock_smem(smem);
        uint8_t stale_in[GSPP_SMP2P_BYTES];
        build_smp2p_inbound(stale_in, GSPP_SMP2P_BIT_READY, 0, 0u);
        mock_smem_add_item(smem, GMMP_SMEM_SMP2P_IN, stale_in, GSPP_SMP2P_BYTES);
        struct gmmp_ops ops = make_ops(&hw);
        struct gmmp_state st;
        memset(&st, 0, sizeof(st));
        assert(gmmp_start(&ops, &cfg, &mm, NULL, tp->buf, tp->bytes, &st) == GMMP_E_ALREADY_RUNNING);
        assert(st.hw_writes == 0ULL && hw.carveout_calls == 0u && hw.meta_alloc_count == 0u);
    }
}

static int validate_pack_file(const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        fprintf(stderr, "cannot open pack: %s\n", path);
        return 1;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return 1;
    }
    long len = ftell(fp);
    if (len <= 0 || (uint64_t)len > (uint64_t)GMMP_MAX_PACK_BYTES) {
        fclose(fp);
        fprintf(stderr, "pack size out of range: %ld\n", len);
        return 1;
    }
    rewind(fp);
    uint8_t *buf = (uint8_t *)malloc((size_t)len);
    if (!buf || fread(buf, 1u, (size_t)len, fp) != (size_t)len) {
        free(buf);
        fclose(fp);
        return 1;
    }
    fclose(fp);
    struct gmmp_plan *plan = (struct gmmp_plan *)calloc(1u, sizeof(*plan));
    assert(plan != NULL);
    int rc = gmmp_validate_pack(buf, (size_t)len, plan);
    if (rc != GMMP_OK) {
        fprintf(stderr, "gmmp_validate_pack failed: rc=%d\n", rc);
        free(plan);
        free(buf);
        return 1;
    }
    printf("GMFWPK1 C-VALIDATED: bytes=%zu segs=%u dtb(pas=%u,base=0x%x,load=0x%x) mpss(pas=%u,base=0x%x,load=0x%x)\n",
           (size_t)len, plan->segment_count,
           plan->images[0].pas_id, plan->images[0].base, plan->images[0].load_bytes,
           plan->images[1].pas_id, plan->images[1].base, plan->images[1].load_bytes);
    free(plan);
    free(buf);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2) {
        return validate_pack_file(argv[1]);
    }
    uint8_t *smem = (uint8_t *)malloc(GMMP_SMEM_BYTES);
    assert(smem != NULL);

    struct test_pack tp_big = build_test_pack(1);
    struct test_pack tp_small = build_test_pack(0);

    test_gpio_and_qmp_wire();
    test_carveout_disjointness();
    test_gates_and_lun5_redline(smem, &tp_small);
    test_full_pas38_pas4_and_stop(smem, &tp_big);
    test_rollback_fatal_waitq_stale(smem, &tp_small);

    free(tp_big.buf);
    free(tp_small.buf);
    free(smem);
    printf("ios16_modem_mpss_pas: ALL TESTS PASSED (lun5_ro=1 phys_lun5_writes=0)\n");
    return 0;
}
