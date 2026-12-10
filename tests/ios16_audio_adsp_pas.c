/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host C11/C++14 ASan+UBSan verification for SM8650 (giulia) Wave 8C
 * native opt-in ADSP PAS 36+1 bring-up engine (`giulia_audio_adsp_pas.h`):
 *   - Default writes=0 double-opt-in gate (giulia_debug=1 & giulia_audio_adsp=1)
 *   - Read-only `audio.adsp.status` (`gaap_status_ro`, writes=0, smc=0)
 *   - Carveout [0x9de80000..0xa3180000) & SMEM [0x81d00000..0x81f00000)
 *     disjointness enforcement against XNU RAM, Gunyah hyp, FB, GPU, extra spans
 *   - TZ-reserved GPIO {36,37,38,39,74} hard guard & AOP QMP load_state encoding
 *   - Full mock SM8650 SCM PAS 36+1 -> SMEM/HWLock/IPCC -> SMP2P -> GLINK/SPF
 *     bring-up + clean reverse-order PAS 1+36 shutdown
 *   - Automatic PAS_SHUTDOWN rollback on PAS 36/1 errors and ADSP FATAL + crash 423
 *   - Quarantine preservation on SCM WAITQ / failed rollback
 */
#if defined(__aarch64__)
#define GAAP_HOST_TEST 1
#define GSPP_HOST_TEST 1
#endif

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../ios16/audio/giulia_audio_adsp_pas.h"

/* ---------------- Synthetic GAFWPK1 pack fixture ---------------- */
enum { TEST_PACK_BYTES = 5u * 4096u };
static uint8_t test_pack[TEST_PACK_BYTES];

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static void put32(uint8_t *p, uint32_t v)
{
    for (unsigned i = 0u; i < 4u; i++) {
        p[i] = (uint8_t)((v >> (8u * i)) & 0xffu);
    }
}

static void put_phdr(uint8_t *p, uint32_t kind, uint32_t pa, uint32_t filesz,
    uint32_t memsz, uint32_t flags)
{
    put32(p + 0u, kind);
    put32(p + 12u, pa);
    put32(p + 16u, filesz);
    put32(p + 20u, memsz);
    put32(p + 24u, flags);
}

static void build_test_pack(void)
{
    unsigned at = 0u;
    memset(test_pack, 0, sizeof(test_pack));
    memcpy(test_pack, "GAFWPK1", 7u);
    put32(test_pack + 8u, TEST_PACK_BYTES);
    put32(test_pack + 12u, 2u);
    put32(test_pack + 16u, 3u);
    put32(test_pack + 20u, 1u);
    put32(test_pack + 24u, 64u);
    put32(test_pack + 28u, 192u);
    for (unsigned i = 0u; i < 2u; i++) {
        uint8_t *im = test_pack + 64u + i * 64u;
        uint8_t *m = test_pack + (1u + i * 2u) * 4096u;
        uint32_t base = i ? (uint32_t)GAAP_ADSP_PHYS : (uint32_t)GAAP_DTB_PHYS;
        uint32_t cap  = i ? GAAP_ADSP_BYTES : GAAP_DTB_BYTES;
        uint32_t phnum = i ? 4u : 3u;
        uint32_t meta = 52u + phnum * 32u + 16u;
        put32(im + 0u, i ? GAAP_PAS_ADSP : GAAP_PAS_DTB);
        put32(im + 4u, base);
        put32(im + 8u, cap);
        put32(im + 12u, (1u + i * 2u) * 4096u);
        put32(im + 16u, meta);
        put32(im + 20u, at);
        put32(im + 24u, i ? 2u : 1u);
        put32(im + 28u, i ? 8192u : 4096u);
        put32(im + 32u, base);
        put32(im + 36u, 1u);
        memcpy(m, "\177ELF\1\1\1", 7u);
        put16(m + 16u, 2u);
        put16(m + 18u, (uint16_t)(i ? 164u : 1u));
        put32(m + 20u, 1u);
        put32(m + 24u, base);
        put32(m + 28u, 52u);
        put16(m + 40u, 52u);
        put16(m + 42u, 32u);
        put16(m + 44u, (uint16_t)phnum);
        put_phdr(m + 52u, 0u, 0u, 52u + phnum * 32u, 0u, 0x07000000u);
        put_phdr(m + 84u, 1u, base, 7u + i, 16u, 0x08000005u);
        if (i) {
            put_phdr(m + 116u, 1u, base + 4096u, 0u, 16u, 0x08000006u);
        }
        put_phdr(m + 52u + (phnum - 1u) * 32u, 0u, 0u, 16u, 16u, 0x02000000u);
        for (unsigned j = 0u; j < (i ? 2u : 1u); j++) {
            uint8_t *sr = test_pack + 192u + at * 32u;
            put32(sr + 0u, i);
            put32(sr + 4u, 1u + j);
            put32(sr + 8u, j * 4096u);
            put32(sr + 12u, 16u);
            put32(sr + 16u, j ? 0u : (2u + i * 2u) * 4096u);
            put32(sr + 20u, j ? 0u : 7u + i);
            put32(sr + 24u, j ? 0x08000006u : 0x08000005u);
            at++;
        }
        memset(test_pack + (2u + i * 2u) * 4096u, (int)(0x41u + i), 7u + i);
    }
}

/* ---------------- Full Mock SM8650 Hardware Fixture ---------------- */
struct mock_adsp_hw {
    uint8_t *smem;
    uint8_t dtb_ram[8192];
    uint8_t adsp_ram[8192];
    struct gat_smem part;
    volatile uint8_t *smp2p_in;

    unsigned pin_ok;
    unsigned smc_calls;
    unsigned meta_allocs;
    unsigned meta_frees;
    unsigned carveout_writes;
    unsigned smem_maps;
    unsigned smem_unmaps;
    unsigned mmio_writes;
    unsigned ipcc_glink_kicks;
    unsigned ipcc_smp2p_kicks;
    unsigned aop_on_calls;
    unsigned aop_off_calls;
    unsigned checkpoints;
    unsigned hwlock_owner;

    /* Trace of PAS SCM operations: (cmd << 8) | pas_id */
    uint32_t pas_log[32];
    unsigned pas_log_len;

    /* Fault injection knobs */
    uint32_t fail_pas_cmd;
    uint32_t fail_pas_id;
    uint64_t fail_pas_x0;
    uint64_t fail_pas_x1;
    uint32_t fail_copy_on_img;
    uint32_t fail_shutdown_on_pas;
    uint32_t inject_fatal_at_ms;
    uint32_t publish_ready_at_ms;
    uint32_t glink_peer_step;
    uint32_t elapsed_ms;
    int emulate_glink_spf;
    const char *crash_text;
};

static void hw_barrier(void *cookie)
{
    (void)cookie;
}

static volatile uint8_t *hw_peer_alloc(struct mock_adsp_hw *hw, unsigned id, size_t bytes)
{
    assert(gat_smem_alloc_locked(&hw->part, id, bytes, hw_barrier, hw) == GAT_OK);
    volatile void *p = NULL;
    size_t got = 0u;
    assert(gat_smem_get(&hw->part, id, &p, &got) == GAT_OK && got == bytes);
    return (volatile uint8_t *)p;
}

static void hw_peer_set_smp2p(struct mock_adsp_hw *hw, uint32_t state)
{
    if (!hw->smp2p_in) {
        hw->smp2p_in = hw_peer_alloc(hw, GSPP_SMEM_ADSP_SMP2P_IN, GAT_SMP2P_BYTES);
        assert(gat_smp2p_init_outbound(hw->smp2p_in, GAT_SMP2P_BYTES, hw_barrier, hw, 1) == GAT_OK);
        gat_put16(hw->smp2p_in + 8u, GSPP_HOST_ADSP);
        gat_put16(hw->smp2p_in + 10u, GSPP_HOST_AP);
        for (unsigned i = 0u; i < 16u; i++) {
            hw->smp2p_in[20u + i] = 0u;
        }
        static const char nm[] = "slave-kernel";
        for (size_t i = 0u; i < sizeof(nm); i++) {
            hw->smp2p_in[20u + i] = (uint8_t)nm[i];
        }
    }
    gat_put32(hw->smp2p_in + 36u, state);
}

static void hw_peer_push_rx(struct mock_adsp_hw *hw, unsigned cmd, unsigned cid,
    uint32_t p2, const uint8_t *data, size_t bytes)
{
    volatile void *dp = NULL, *rxp = NULL;
    size_t db = 0u, rxb = 0u;
    assert(gat_smem_get(&hw->part, GAT_SMEM_DESC, &dp, &db) == GAT_OK && db == 32u);
    assert(gat_smem_get(&hw->part, GAT_SMEM_RX, &rxp, &rxb) == GAT_OK && rxb == 16384u);
    volatile uint8_t *d = (volatile uint8_t *)dp;
    volatile uint8_t *rx = (volatile uint8_t *)rxp;
    uint32_t head = gat_le32(d + 12u);
    uint8_t hdr[8];
    put16(hdr + 0u, (uint16_t)cmd);
    put16(hdr + 2u, (uint16_t)cid);
    put32(hdr + 4u, p2);
    size_t total = gat_align8(8u + bytes);
    for (size_t i = 0u; i < total; i++) {
        rx[(head + i) % 16384u] = i < 8u ? hdr[i] : (i < 8u + bytes ? data[i - 8u] : 0u);
    }
    gat_put32(d + 12u, (uint32_t)((head + total) % 16384u));
}

static void hw_peer_drain_tx(struct mock_adsp_hw *hw)
{
    volatile void *dp = NULL;
    size_t db = 0u;
    if (gat_smem_get(&hw->part, GAT_SMEM_DESC, &dp, &db) == GAT_OK && db == 32u) {
        volatile uint8_t *d = (volatile uint8_t *)dp;
        gat_put32(d + 0u, gat_le32(d + 4u)); /* consume AP TX */
    }
}

static void hw_init(struct mock_adsp_hw *hw)
{
    memset(hw, 0, sizeof(*hw));
    hw->smem = (uint8_t *)calloc(1u, GAAP_SMEM_BYTES);
    assert(hw->smem != NULL);
    memset(hw->dtb_ram, 0xcc, sizeof(hw->dtb_ram));
    memset(hw->adsp_ram, 0xcc, sizeof(hw->adsp_ram));
    hw->pin_ok = 1u;
    hw->publish_ready_at_ms = 2u;
    hw->emulate_glink_spf = 1;

    /* Valid SMEM $TOC + AP(0)<->ADSP(2) $PRT partition */
    uint8_t *toc = hw->smem + GAAP_SMEM_BYTES - 4096u;
    uint8_t *e = toc + 32u;
    uint8_t *p = hw->smem + 4096u;
    uint32_t pbytes = GAAP_SMEM_BYTES - 8192u;
    put32(toc + 0u, GSPP_SMEM_TOC_MAGIC);
    put32(toc + 4u, 1u);
    put32(toc + 8u, 1u);
    put32(e + 0u, 4096u);
    put32(e + 4u, pbytes);
    put16(e + 12u, 0u);
    put16(e + 14u, GSPP_HOST_ADSP);
    put32(e + 16u, 64u);
    put32(p + 0u, GSPP_SMEM_PRT_MAGIC);
    put16(p + 4u, 0u);
    put16(p + 6u, GSPP_HOST_ADSP);
    put32(p + 8u, pbytes);
    put32(p + 12u, 32u);
    put32(p + 16u, pbytes);
    assert(gat_smem_resolve_partition(hw->smem, GAAP_SMEM_BYTES, GSPP_HOST_ADSP, &hw->part) == GAT_OK);
}

static void hw_destroy(struct mock_adsp_hw *hw)
{
    free(hw->smem);
    hw->smem = NULL;
}

static int hw_verify_pack(void *cookie, const void *pack, size_t bytes)
{
    struct mock_adsp_hw *hw = (struct mock_adsp_hw *)cookie;
    (void)pack;(void)bytes;
    return hw->pin_ok ? 1 : 0;
}

static int hw_smc_call(void *cookie, struct ggs_regs *r)
{
    struct mock_adsp_hw *hw = (struct mock_adsp_hw *)cookie;
    hw->smc_calls++;
    uint32_t fn = (uint32_t)r->x[0];
    if (fn == GSPP_SMC_INFO_AVAIL_FAST || fn == GSPP_SMC_INFO_AVAIL_STD || fn == GAAP_SMC_PAS_SUPPORTED) {
        r->x[0] = 0ULL;
        r->x[1] = 1ULL;
        return 0;
    }
    if ((fn & 0xffffff00u) == 0x42000200u) {
        uint32_t cmd = fn & 0xffu;
        uint32_t pas = (uint32_t)r->x[2];
        if (hw->pas_log_len < 32u) {
            hw->pas_log[hw->pas_log_len++] = (cmd << 8) | pas;
        }
        if (cmd == GAB_PAS_SHUTDOWN && hw->fail_shutdown_on_pas == pas) {
            r->x[0] = 0ULL;
            r->x[1] = 9ULL;
            return 0;
        }
        if (hw->fail_pas_cmd == cmd && hw->fail_pas_id == pas) {
            r->x[0] = hw->fail_pas_x0;
            r->x[1] = hw->fail_pas_x1;
            return 0;
        }
        r->x[0] = 0ULL;
        r->x[1] = 0ULL;
        return 0;
    }
    assert(0 && "Unexpected SMC fn");
    return -1;
}

static int hw_delay_ms(void *cookie, unsigned ms)
{
    struct mock_adsp_hw *hw = (struct mock_adsp_hw *)cookie;
    hw->elapsed_ms += ms;
    if (hw->inject_fatal_at_ms != 0u && hw->elapsed_ms >= hw->inject_fatal_at_ms) {
        if (hw->crash_text) {
            volatile uint8_t *cr = hw_peer_alloc(hw, GSPP_SMEM_ADSP_CRASH, 64u);
            size_t n = strlen(hw->crash_text);
            for (size_t i = 0u; i < n && i < 63u; i++) {
                cr[i] = (uint8_t)hw->crash_text[i];
            }
            cr[n < 63u ? n : 63u] = 0u;
            hw->crash_text = NULL;
        }
        hw_peer_set_smp2p(hw, GAT_SMP2P_FATAL);
        return 0;
    }
    if (hw->publish_ready_at_ms != 0u && hw->elapsed_ms >= hw->publish_ready_at_ms) {
        hw_peer_set_smp2p(hw, GAT_SMP2P_READY);
    }
    if (hw->emulate_glink_spf && hw->ipcc_glink_kicks > 0u) {
        hw_peer_drain_tx(hw);
        if (hw->glink_peer_step == 0u) {
            (void)hw_peer_alloc(hw, GAT_SMEM_RX, 16384u);
            hw_peer_push_rx(hw, 0u, 1u, 0u, NULL, 0u);
            hw_peer_push_rx(hw, 1u, 1u, 0u, NULL, 0u);
            hw->glink_peer_step = 1u;
        } else if (hw->glink_peer_step == 1u) {
            hw_peer_push_rx(hw, 2u, 9u, 10u, (const uint8_t *)"adsp_apps", 10u);
            hw_peer_push_rx(hw, 4u, 1u, 0u, NULL, 0u);
            uint8_t intent[8];
            put32(intent + 0u, 4096u);
            put32(intent + 4u, 55u);
            hw_peer_push_rx(hw, 5u, 9u, 1u, intent, 8u);
            hw->glink_peer_step = 2u;
        } else if (hw->glink_peer_step == 2u) {
            uint8_t rsp[36];
            memset(rsp, 0, sizeof(rsp));
            put32(rsp + 0u, 28u); /* chunk */
            put32(rsp + 8u, (28u << 8) | (6u << 4));
            rsp[12] = 3u; /* dst=APPS */
            rsp[13] = 2u; /* src=ADSP */
            put32(rsp + 16u, 1u);
            put32(rsp + 20u, 3u);
            put32(rsp + 24u, 1u); /* token=1 */
            put32(rsp + 28u, GAT_SPF_RESPONSE);
            put32(rsp + 32u, 1u); /* status=READY */
            hw_peer_push_rx(hw, 9u, 9u, 1u, rsp, sizeof(rsp));
            hw->glink_peer_step = 3u;
        }
    }
    return 0;
}

static int hw_delay_us(void *cookie, unsigned us)
{
    (void)cookie;(void)us;
    return 0;
}

static int hw_meta_alloc(void *cookie, unsigned idx, const void *blob, size_t bytes, uint64_t *pa_out)
{
    struct mock_adsp_hw *hw = (struct mock_adsp_hw *)cookie;
    assert(blob != NULL && bytes > 52u && idx < GAB_IMAGES);
    hw->meta_allocs++;
    *pa_out = UINT64_C(0x8c0010000) + (uint64_t)idx * 0x10000ULL;
    return 0;
}

static void hw_meta_free(void *cookie, unsigned idx)
{
    struct mock_adsp_hw *hw = (struct mock_adsp_hw *)cookie;
    (void)idx;
    hw->meta_frees++;
}

static int hw_carveout_write(void *cookie, uint64_t pa, const void *src, size_t bytes)
{
    struct mock_adsp_hw *hw = (struct mock_adsp_hw *)cookie;
    hw->carveout_writes++;
    unsigned is_adsp = (pa >= GAAP_ADSP_PHYS) ? 1u : 0u;
    if (hw->fail_copy_on_img == (is_adsp + 1u)) {
        return -1;
    }
    size_t off = (size_t)(pa - (is_adsp ? GAAP_ADSP_PHYS : GAAP_DTB_PHYS));
    assert(off + bytes <= 8192u);
    uint8_t *dst = is_adsp ? hw->adsp_ram : hw->dtb_ram;
    if (src) {
        memcpy(dst + off, src, bytes);
    } else {
        memset(dst + off, 0, bytes);
    }
    return 0;
}

static volatile uint8_t *hw_smem_map(void *cookie, uint64_t pa, size_t bytes)
{
    struct mock_adsp_hw *hw = (struct mock_adsp_hw *)cookie;
    assert(pa == GAAP_SMEM_PHYS && bytes == GAAP_SMEM_BYTES);
    hw->smem_maps++;
    return hw->smem;
}

static void hw_smem_unmap(void *cookie, volatile uint8_t *va, size_t bytes)
{
    struct mock_adsp_hw *hw = (struct mock_adsp_hw *)cookie;
    assert(va == hw->smem && bytes == GAAP_SMEM_BYTES);
    hw->smem_unmaps++;
}

static int hw_mmio_read32(void *cookie, uint64_t pa, uint32_t *val)
{
    struct mock_adsp_hw *hw = (struct mock_adsp_hw *)cookie;
    assert(pa == GAAP_MUTEX_PHYS);
    *val = hw->hwlock_owner;
    return 0;
}

static int hw_mmio_write32(void *cookie, uint64_t pa, uint32_t val)
{
    struct mock_adsp_hw *hw = (struct mock_adsp_hw *)cookie;
    hw->mmio_writes++;
    if (pa == GAAP_MUTEX_PHYS) {
        assert(val == 0u || val == 1u);
        hw->hwlock_owner = val;
        return 0;
    }
    assert(pa == GAAP_IPCC_SEND_PHYS);
    if (val == GAAP_IPCC_ADSP_GLINK) {
        hw->ipcc_glink_kicks++;
    } else {
        assert(val == GAAP_IPCC_ADSP_SMP2P);
        hw->ipcc_smp2p_kicks++;
    }
    return 0;
}

static int hw_aop_load_state(void *cookie, unsigned enable)
{
    struct mock_adsp_hw *hw = (struct mock_adsp_hw *)cookie;
    if (enable) {
        hw->aop_on_calls++;
    } else {
        hw->aop_off_calls++;
    }
    return 0;
}

static void hw_checkpoint(void *cookie, const char *step, uint32_t a, uint32_t b)
{
    struct mock_adsp_hw *hw = (struct mock_adsp_hw *)cookie;
    assert(step != NULL);
    (void)a;(void)b;
    hw->checkpoints++;
}

static struct gaap_ops hw_ops(struct mock_adsp_hw *hw)
{
    struct gaap_ops o = {
        hw, hw_verify_pack, hw_smc_call, hw_delay_ms, hw_delay_us,
        hw_meta_alloc, hw_meta_free, hw_carveout_write,
        hw_smem_map, hw_smem_unmap, hw_mmio_read32, hw_mmio_write32,
        hw_barrier, hw_aop_load_state, hw_checkpoint
    };
    return o;
}

static struct gaap_memmap valid_ace5_memmap(void)
{
    struct gaap_memmap mm;
    memset(&mm, 0, sizeof(mm));
    /* Real live Ace 5 XNU boot_ram_base=0x8c0000000 (6 GiB) & scanout=0xd5100000 */
    mm.xnu_ram_base = UINT64_C(0x8c0000000);
    mm.xnu_ram_bytes = UINT64_C(6442450944);
    mm.fb_base = UINT64_C(0xd5100000);
    mm.fb_bytes = UINT64_C(0x02b00000);
    mm.extra[0].phys = UINT64_C(0x8c1000000); /* __AUDIO_FW inside XNU RAM */
    mm.extra[0].bytes = TEST_PACK_BYTES;
    mm.extra_count = 1u;
    return mm;
}

static void test_gates_gpio_qmp_and_carveout_disjoint(void)
{
    /* 1. TZ-reserved GPIO guard {36, 37, 38, 39, 74} */
    assert(gaap_gpio_allowed(36u) == 0);
    assert(gaap_gpio_allowed(37u) == 0);
    assert(gaap_gpio_allowed(38u) == 0);
    assert(gaap_gpio_allowed(39u) == 0);
    assert(gaap_gpio_allowed(74u) == 0);
    assert(gaap_gpio_allowed(78u) == 1 && gaap_gpio_allowed(173u) == 1);

    /* 2. AOP QMP load_state command wire encoding */
    uint32_t words[GAAP_QMP_CMD_WORDS];
    assert(gaap_format_qmp_load_state(1u, words) == GAAP_OK);
    assert(strcmp((const char *)words, "{class: image, res: load_state, name: adsp, val: on}") == 0);
    assert(gaap_format_qmp_load_state(0u, words) == GAAP_OK);
    assert(strcmp((const char *)words, "{class: image, res: load_state, name: adsp, val: off}") == 0);

    /* 3. Carveout disjointness checks */
    struct gaap_memmap mm = valid_ace5_memmap();
    uint32_t cmask = 0xffffffffu;
    assert(gaap_validate_carveout_disjoint(&mm, &cmask) == GAAP_OK && cmask == 0u);

    /* XNU RAM overlapping ADSP carveout -> rejected */
    mm = valid_ace5_memmap();
    mm.xnu_ram_base = UINT64_C(0x90000000);
    mm.xnu_ram_bytes = UINT64_C(0x20000000);
    assert(gaap_validate_carveout_disjoint(&mm, &cmask) == GAAP_E_CARVEOUT_OVERLAP);
    assert((cmask & GAAP_CONFLICT_XNU_RAM) != 0u);

    /* XNU RAM overlapping SMEM -> rejected */
    mm = valid_ace5_memmap();
    mm.xnu_ram_base = UINT64_C(0x81d00000);
    mm.xnu_ram_bytes = UINT64_C(0x00100000);
    assert(gaap_validate_carveout_disjoint(&mm, &cmask) == GAAP_E_CARVEOUT_OVERLAP);
    assert((cmask & GAAP_CONFLICT_XNU_RAM) != 0u);

    /* Framebuffer overlapping ADSP carveout -> rejected */
    mm = valid_ace5_memmap();
    mm.fb_base = UINT64_C(0xa0000000);
    mm.fb_bytes = UINT64_C(0x01000000);
    assert(gaap_validate_carveout_disjoint(&mm, &cmask) == GAAP_E_CARVEOUT_OVERLAP);
    assert((cmask & GAAP_CONFLICT_FRAMEBUFFER) != 0u);

    /* Caller extra span overlapping DTB carveout -> rejected */
    mm = valid_ace5_memmap();
    mm.extra[0].phys = GAAP_DTB_PHYS;
    mm.extra[0].bytes = 4096ULL;
    assert(gaap_validate_carveout_disjoint(&mm, &cmask) == GAAP_E_CARVEOUT_OVERLAP);
    assert((cmask & GAAP_CONFLICT_EXTRA_SPAN) != 0u);

    /* Missing/zero XNU RAM -> rejected */
    mm = valid_ace5_memmap();
    mm.xnu_ram_bytes = 0ULL;
    assert(gaap_validate_carveout_disjoint(&mm, &cmask) == GAAP_E_CARVEOUT_OVERLAP);
    assert((cmask & GAAP_CONFLICT_BAD_INPUT) != 0u);

    /* 4. Default writes=0 double-opt-in gate & read-only status */
    struct mock_adsp_hw hw;
    hw_init(&hw);
    struct gaap_ops ops = hw_ops(&hw);
    struct gaap_config cfg;
    struct gaap_state *st = (struct gaap_state *)calloc(1u, sizeof(*st));
    assert(st != NULL);
    mm = valid_ace5_memmap();

    /* Default config (debug=0, adsp_opt_in=0) -> GAAP_E_GATE, ZERO hardware touches! */
    gaap_default_config(&cfg);
    assert(gaap_start(&ops, &cfg, &mm, test_pack, sizeof(test_pack), st) == GAAP_E_GATE);
    assert(hw.smc_calls == 0u && hw.mmio_writes == 0u && hw.carveout_writes == 0u &&
           hw.meta_allocs == 0u && st->hw_writes == 0ULL);

    /* Only debug=1 without adsp_opt_in=1 -> still blocked with writes=0! */
    cfg.debug_enabled = 1u;
    cfg.adsp_opt_in = 0u;
    assert(gaap_start(&ops, &cfg, &mm, test_pack, sizeof(test_pack), st) == GAAP_E_GATE);
    assert(hw.smc_calls == 0u && st->hw_writes == 0ULL);

    /* Only adsp_opt_in=1 without debug=1 -> still blocked with writes=0! */
    cfg.debug_enabled = 0u;
    cfg.adsp_opt_in = 1u;
    assert(gaap_start(&ops, &cfg, &mm, test_pack, sizeof(test_pack), st) == GAAP_E_GATE);
    assert(hw.smc_calls == 0u && st->hw_writes == 0ULL);

    /* Both opt-in flags set, but bad SHA-256 pin -> rejected with writes=0! */
    cfg.debug_enabled = 1u;
    cfg.adsp_opt_in = 1u;
    hw.pin_ok = 0u;
    assert(gaap_start(&ops, &cfg, &mm, test_pack, sizeof(test_pack), st) == GAAP_E_PIN);
    assert(hw.smc_calls == 0u && hw.mmio_writes == 0u && st->hw_writes == 0ULL);

    /* Read-only status probe: writes=0, smc=0 */
    struct gaap_ro_snapshot ro;
    assert(gaap_status_ro(&mm, test_pack, sizeof(test_pack), 1u, 0u, 0u, 1u, NULL, NULL, &ro) == GAAP_OK);
    assert(ro.pack_verified == 1u && ro.carveout_disjoint == 1u && ro.segment_count == 3u);
    assert(ro.dtb_load_bytes == 4096u && ro.adsp_load_bytes == 8192u);
    assert(hw.smc_calls == 0u && hw.mmio_writes == 0u);

    char line[384];
    size_t n = giulia_audio_adsp_format_status(st, &ro, line, sizeof(line));
    assert(n > 30u && line[n] == '\0' && strstr(line, "GIULIA AUDIO ADSP:") && strstr(line, "writes=0"));
    n = giulia_audio_adsp_format_detail(st, &ro, line, sizeof(line));
    assert(n > 30u && line[n] == '\0' && strstr(line, "GIULIA AUDIO ADSP DETAIL:"));
    char tiny[12];
    assert(giulia_audio_adsp_format_status(st, &ro, tiny, sizeof(tiny)) == 11u && tiny[11] == '\0');
    assert(giulia_audio_adsp_format_status(NULL, NULL, tiny, 0u) == 0u);

    free(st);
    hw_destroy(&hw);
}

static void test_full_pas36_pas1_boot_and_clean_stop(void)
{
    struct mock_adsp_hw hw;
    hw_init(&hw);
    struct gaap_ops ops = hw_ops(&hw);
    struct gaap_config cfg;
    gaap_default_config(&cfg);
    cfg.debug_enabled = 1u;
    cfg.adsp_opt_in = 1u;
    cfg.ready_timeout_ms = 50u;
    cfg.glink_timeout_ms = 50u;
    struct gaap_memmap mm = valid_ace5_memmap();
    struct gaap_state *st = (struct gaap_state *)calloc(1u, sizeof(*st));
    assert(st != NULL);

    assert(gaap_start(&ops, &cfg, &mm, test_pack, sizeof(test_pack), st) == GAAP_OK);
    assert(st->stage == GAAP_STAGE_RUNNING && st->running == 1u && st->quarantined == 0u);
    assert(st->pas36_auth == 1u && st->pas1_auth == 1u);
    assert(st->smp2p_ready == 1u && st->glink_rx_attached == 1u &&
           st->glink_channel_ready == 1u && st->spf_ready == 1u && st->spf_status == 1u);
    assert(st->copied_bytes == 15ULL && st->zeroed_bytes == 33ULL);
    assert(memcmp(hw.dtb_ram, "AAAAAAA", 7u) == 0 && hw.dtb_ram[7] == 0u);
    assert(memcmp(hw.adsp_ram, "BBBBBBBB", 8u) == 0 && hw.adsp_ram[8] == 0u);
    assert(hw.adsp_ram[4096] == 0u && hw.adsp_ram[16] == 0xccu); /* gap untouched */
    assert(hw.aop_on_calls == 1u && hw.aop_off_calls == 0u);
    assert(hw.ipcc_smp2p_kicks == 1u && hw.ipcc_glink_kicks > 0u);
    assert(hw.hwlock_owner == 0u && hw.checkpoints >= 12u);

    /* Exact PAS 36+1 SMC order: INIT(36), MEM(36), AUTH(36), INIT(1), MEM(1), AUTH(1) */
    assert(hw.pas_log_len == 6u);
    assert(hw.pas_log[0] == ((GAB_PAS_INIT << 8) | GAAP_PAS_DTB));
    assert(hw.pas_log[1] == ((GAB_PAS_MEM_SETUP << 8) | GAAP_PAS_DTB));
    assert(hw.pas_log[2] == ((GAB_PAS_AUTH << 8) | GAAP_PAS_DTB));
    assert(hw.pas_log[3] == ((GAB_PAS_INIT << 8) | GAAP_PAS_ADSP));
    assert(hw.pas_log[4] == ((GAB_PAS_MEM_SETUP << 8) | GAAP_PAS_ADSP));
    assert(hw.pas_log[5] == ((GAB_PAS_AUTH << 8) | GAAP_PAS_ADSP));

    /* Duplicate start rejected while running */
    assert(gaap_start(&ops, &cfg, &mm, test_pack, sizeof(test_pack), st) == GAAP_E_ALREADY_RUNNING);

    /* Clean reverse-order stop: SHUTDOWN(1), then SHUTDOWN(36), AOP off, meta freed */
    assert(gaap_stop(&ops, st) == GAAP_OK);
    assert(st->stage == GAAP_STAGE_IDLE && st->running == 0u && st->quarantined == 0u);
    assert(hw.pas_log_len == 8u);
    assert(hw.pas_log[6] == ((GAB_PAS_SHUTDOWN << 8) | GAAP_PAS_ADSP));
    assert(hw.pas_log[7] == ((GAB_PAS_SHUTDOWN << 8) | GAAP_PAS_DTB));
    assert(hw.aop_off_calls == 1u && hw.meta_allocs == 2u && hw.meta_frees == 2u);
    assert(hw.smem_maps == 1u && hw.smem_unmaps == 1u);

    free(st);
    hw_destroy(&hw);
}

static void test_rollback_and_fault_scenarios(void)
{
    struct gaap_memmap mm = valid_ace5_memmap();
    struct gaap_config cfg;
    gaap_default_config(&cfg);
    cfg.debug_enabled = 1u;
    cfg.adsp_opt_in = 1u;
    cfg.ready_timeout_ms = 20u;
    cfg.glink_timeout_ms = 20u;
    struct gaap_state *st = (struct gaap_state *)calloc(1u, sizeof(*st));
    assert(st != NULL);

    /* 1. PAS 1 AUTH secure error after PAS 36 authenticated -> automatic PAS_SHUTDOWN(36) rollback! */
    {
        struct mock_adsp_hw hw;
        hw_init(&hw);
        hw.fail_pas_cmd = GAB_PAS_AUTH;
        hw.fail_pas_id = GAAP_PAS_ADSP;
        hw.fail_pas_x0 = 0ULL;
        hw.fail_pas_x1 = 0x13ULL; /* TZ auth error */
        struct gaap_ops ops = hw_ops(&hw);
        assert(gaap_start(&ops, &cfg, &mm, test_pack, sizeof(test_pack), st) == GAAP_E_SCM_SECURE);
        assert(st->stage == GAAP_STAGE_ROLLED_BACK && st->rollback_attempted == 1u &&
               st->rollback_ok == 1u && st->quarantined == 0u && st->pas36_auth == 0u && st->pas1_auth == 0u);
        assert(hw.pas_log_len == 7u && hw.pas_log[6] == ((GAB_PAS_SHUTDOWN << 8) | GAAP_PAS_DTB));
        assert(hw.aop_off_calls == 1u && hw.meta_frees == hw.meta_allocs && hw.smem_unmaps == 1u);
        hw_destroy(&hw);
    }

    /* 2. PAS 1 carveout copy failure -> automatic PAS_SHUTDOWN(36) rollback! */
    {
        struct mock_adsp_hw hw;
        hw_init(&hw);
        hw.fail_copy_on_img = 2u; /* img 1 = ADSP */
        struct gaap_ops ops = hw_ops(&hw);
        memset(st, 0, sizeof(*st));
        assert(gaap_start(&ops, &cfg, &mm, test_pack, sizeof(test_pack), st) == GAAP_E_CARVEOUT_COPY);
        assert(st->stage == GAAP_STAGE_ROLLED_BACK && st->rollback_ok == 1u && st->quarantined == 0u);
        assert(hw.pas_log[hw.pas_log_len - 1u] == ((GAB_PAS_SHUTDOWN << 8) | GAAP_PAS_DTB));
        assert(hw.meta_frees == 2u && hw.aop_off_calls == 1u);
        hw_destroy(&hw);
    }

    /* 3. ADSP SMP2P FATAL with SMEM crash item 423 -> extracts crash msg + shuts down PAS 1 & 36! */
    {
        struct mock_adsp_hw hw;
        hw_init(&hw);
        hw.publish_ready_at_ms = 0u;
        hw.inject_fatal_at_ms = 2u;
        hw.crash_text = "ADSP_ERR: missing_lpi_mx_rail";
        struct gaap_ops ops = hw_ops(&hw);
        memset(st, 0, sizeof(*st));
        assert(gaap_start(&ops, &cfg, &mm, test_pack, sizeof(test_pack), st) == GAAP_E_ADSP_FATAL);
        assert(st->smp2p_fatal == 1u && st->crash_msg_present == 1u);
        assert(strcmp(st->crash_msg, "ADSP_ERR: missing_lpi_mx_rail") == 0);
        assert(st->stage == GAAP_STAGE_ROLLED_BACK && st->rollback_ok == 1u);
        assert(hw.pas_log_len == 8u);
        assert(hw.pas_log[6] == ((GAB_PAS_SHUTDOWN << 8) | GAAP_PAS_ADSP));
        assert(hw.pas_log[7] == ((GAB_PAS_SHUTDOWN << 8) | GAAP_PAS_DTB));
        char detail[384];
        assert(giulia_audio_adsp_format_detail(st, NULL, detail, sizeof(detail)) > 0u);
        assert(strstr(detail, "crash=ADSP_ERR: missing_lpi_mx_rail") != NULL);
        hw_destroy(&hw);
    }

    /* 4. SCM WAITQ on PAS 1 AUTH -> immediate quarantine, NO unsafe shutdown, metadata pinned! */
    {
        struct mock_adsp_hw hw;
        hw_init(&hw);
        hw.fail_pas_cmd = GAB_PAS_AUTH;
        hw.fail_pas_id = GAAP_PAS_ADSP;
        hw.fail_pas_x0 = 2ULL; /* WAITQ_SLEEP */
        struct gaap_ops ops = hw_ops(&hw);
        memset(st, 0, sizeof(*st));
        assert(gaap_start(&ops, &cfg, &mm, test_pack, sizeof(test_pack), st) == GAAP_E_QUARANTINED);
        assert(st->stage == GAAP_STAGE_QUARANTINED && st->quarantined == 1u && st->rollback_ok == 0u);
        assert(hw.pas_log_len == 6u); /* NO shutdown issued after WAITQ! */
        assert(hw.meta_frees == 0u);  /* Metadata retained! */
        assert(gaap_start(&ops, &cfg, &mm, test_pack, sizeof(test_pack), st) == GAAP_E_QUARANTINED);
        assert(gaap_stop(&ops, st) == GAAP_E_QUARANTINED);
        hw_destroy(&hw);
    }

    /* 5. Stale pre-existing SMP2P READY before boot -> rejected at SMEM preflight with writes=0! */
    {
        struct mock_adsp_hw hw;
        hw_init(&hw);
        hw_peer_set_smp2p(&hw, GAT_SMP2P_READY);
        struct gaap_ops ops = hw_ops(&hw);
        memset(st, 0, sizeof(*st));
        assert(gaap_start(&ops, &cfg, &mm, test_pack, sizeof(test_pack), st) == GAAP_E_ALREADY_RUNNING);
        assert(hw.mmio_writes == 0u && hw.carveout_writes == 0u && hw.pas_log_len == 0u &&
               st->hw_writes == 0ULL);
        hw_destroy(&hw);
    }

    free(st);
}

int main(int argc, char **argv)
{
    build_test_pack();
    if (argc == 2) {
        FILE *fp = fopen(argv[1], "rb");
        assert(fp != NULL && fseek(fp, 0, SEEK_END) == 0);
        long len = ftell(fp);
        assert(len > 0 && fseek(fp, 0, SEEK_SET) == 0);
        void *buf = malloc((size_t)len);
        assert(buf != NULL && fread(buf, 1u, (size_t)len, fp) == (size_t)len);
        fclose(fp);
        struct gaap_memmap mm = valid_ace5_memmap();
        struct gaap_ro_snapshot ro;
        assert(gaap_status_ro(&mm, buf, (size_t)len, 1u, 1u, 1u, 1u, NULL, NULL, &ro) == GAAP_OK);
        assert(ro.pack_verified == 1u && ro.carveout_disjoint == 1u && ro.segment_count > 2u);
        struct gab_plan *plan = (struct gab_plan *)calloc(1u, sizeof(*plan));
        assert(plan != NULL && gab_validate(buf, (size_t)len, plan) == GAB_OK);
        printf("Validated real Ace 5 ADSP GAFWPK1 pack: %u bytes, %u segments, dtb=0x%x, adsp=0x%x, disjoint=1\n",
               ro.pack_bytes, ro.segment_count, ro.dtb_load_bytes, ro.adsp_load_bytes);
        free(plan);
        free(buf);
        return 0;
    }
    test_gates_gpio_qmp_and_carveout_disjoint();
    test_full_pas36_pas1_boot_and_clean_stop();
    test_rollback_and_fault_scenarios();
    puts("SM8650 ADSP PAS 36+1 gate, disjointness, boot, GLINK/SPF, and rollback checks passed");
    return 0;
}
