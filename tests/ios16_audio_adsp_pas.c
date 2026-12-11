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
#include "../ios16/audio/giulia_audio_smmu.h"
#include "../ios16/platform/giulia_platform_resources.h"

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

    /* Wave 10C live-faithful knobs (SMP2P stop-ack, 100x SMC INTERRUPTED, full GPR peer) */
    unsigned shutdown_interrupt_left;
    unsigned shutdown_interrupt_seen;
    uint64_t expected_resume_cookie;
    int emulate_smp2p_stop_ack;
    int peer_mode_ace5_gpr;
    unsigned spf_not_ready_replies;
    unsigned peer_next_intent_id;
    unsigned peer_ap_intent_ready;
    uint32_t peer_ap_liid;
    uint32_t peer_rx_intents_granted;
    uint32_t peer_gpr_rx_count;
    uint32_t peer_wr_bufs_seen;
    uint32_t peer_fail_wr_buf_at;
    int peer_drop_unmap_rsp;
    uint64_t peer_mapped_pa;
    uint32_t peer_mapped_size;
    uint32_t peer_mapped_handle;
    uint8_t peer_rsp_q[16][64];
    size_t peer_rsp_len[16];
    unsigned peer_rsp_head;
    unsigned peer_rsp_tail;
    unsigned peer_stopped_seen;
    unsigned peer_closed_seen;
    unsigned peer_unmapped_seen;
    unsigned peer_extra_intent_batches;
    unsigned peer_drop_spf_queries;
    unsigned peer_open_sibling_channels;
    unsigned peer_graph_started_seen;
    unsigned peer_media_fmt_after_start;
    unsigned peer_prm_req_seen;
    unsigned peer_prm_rel_seen;
    unsigned peer_extended_basic_rsp;
    unsigned peer_emit_evt_accepted;
    unsigned peer_bad_open_rsp_opcode;
    const char *cp_log[64];
    unsigned cp_log_len;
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
        if (cmd == GAB_PAS_SHUTDOWN && pas == GAAP_PAS_ADSP && hw->shutdown_interrupt_left > 0u) {
            hw->shutdown_interrupt_left--;
            hw->shutdown_interrupt_seen++;
            hw->expected_resume_cookie = UINT64_C(0xabc000) + (uint64_t)hw->shutdown_interrupt_seen;
            r->x[0] = 1ULL; /* QCOM_SCM_INTERRUPTED */
            r->x[1] = 1ULL;
            r->x[6] = hw->expected_resume_cookie;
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
    if (fn == 1u) {
        /* Resume of QCOM_SCM_INTERRUPTED must pass x0=1 and exact prior x6 cookie! */
        assert(r->x[6] == hw->expected_resume_cookie);
        if (hw->shutdown_interrupt_left > 0u) {
            hw->shutdown_interrupt_left--;
            hw->shutdown_interrupt_seen++;
            hw->expected_resume_cookie = UINT64_C(0xabc000) + (uint64_t)hw->shutdown_interrupt_seen;
            r->x[0] = 1ULL;
            r->x[1] = 1ULL;
            r->x[6] = hw->expected_resume_cookie;
            return 0;
        }
        r->x[0] = 0ULL;
        r->x[1] = 0ULL;
        return 0;
    }
    assert(0 && "Unexpected SMC fn");
    return -1;
}

static void hw_peer_enqueue_gpr_rsp(struct mock_adsp_hw *hw, const uint8_t *pkt, size_t len)
{
    unsigned next = (hw->peer_rsp_head + 1u) & 15u;
    assert(len <= 64u && next != hw->peer_rsp_tail);
    memcpy(hw->peer_rsp_q[hw->peer_rsp_head], pkt, len);
    hw->peer_rsp_len[hw->peer_rsp_head] = len;
    hw->peer_rsp_head = next;
}

static void hw_peer_flush_gpr_rsp(struct mock_adsp_hw *hw)
{
    if (hw->peer_ap_intent_ready && hw->peer_rsp_tail != hw->peer_rsp_head) {
        uint8_t buf[8 + 64];
        size_t len = hw->peer_rsp_len[hw->peer_rsp_tail];
        put32(buf + 0u, (uint32_t)len);
        put32(buf + 4u, 0u);
        memcpy(buf + 8u, hw->peer_rsp_q[hw->peer_rsp_tail], len);
        hw_peer_push_rx(hw, 9u, 9u, hw->peer_ap_liid, buf, 8u + len);
        hw->peer_rsp_tail = (hw->peer_rsp_tail + 1u) & 15u;
        hw->peer_ap_intent_ready = 0u;
    }
}

static void hw_peer_handle_gpr_pkt(struct mock_adsp_hw *hw, const uint8_t *pkt, size_t len)
{
    uint32_t src_port, dst_port, tok, op;
    uint8_t rsp[64];

    assert(len >= 24u);
    hw->peer_gpr_rx_count++;
    src_port = gspf_le32(pkt + 8u);
    dst_port = gspf_le32(pkt + 12u);
    tok = gspf_le32(pkt + 16u);
    op = gspf_le32(pkt + 20u);
    memset(rsp, 0, sizeof(rsp));

    if (op == GAT_SPF_GET) {
        uint32_t st = 1u;
        if (hw->peer_drop_spf_queries > 0u) {
            /* Reproduce live Ace 5 t=2ms behavior: RX_DONE_W_REUSE sent, no GPR reply while audio_pd boots. */
            hw->peer_drop_spf_queries--;
            return;
        }
        if (hw->spf_not_ready_replies > 0u) {
            hw->spf_not_ready_replies--;
            st = 0u;
        }
        put32(rsp + 0u, (28u << 8) | (6u << 4));
        rsp[4] = 3u;
        rsp[5] = 2u;
        put32(rsp + 8u, 1u);
        put32(rsp + 12u, src_port);
        put32(rsp + 16u, tok);
        put32(rsp + 20u, GAT_SPF_RESPONSE);
        put32(rsp + 24u, st);
        hw_peer_enqueue_gpr_rsp(hw, rsp, 28u);
        return;
    }
    if (op == GSPF_OP_SHMEM_MAP) {
        assert(len == GSPF_PKT_SHMEM_MAP_BYTES);
        assert(gspf_le32(pkt + 28u) == 0u); /* property_flag == 0 (physical PCM pool) */
        hw->peer_mapped_pa = (uint64_t)gspf_le32(pkt + 32u) | ((uint64_t)gspf_le32(pkt + 36u) << 32);
        hw->peer_mapped_size = gspf_le32(pkt + 40u);
        hw->peer_mapped_handle = 0x55aa0001u;
        put32(rsp + 0u, (GSPF_PKT_SHMEM_MAP_RSP_BYTES << 8) | (6u << 4));
        rsp[4] = 3u;
        rsp[5] = 2u;
        put32(rsp + 8u, GSPF_APM_PORT);
        put32(rsp + 12u, src_port);
        put32(rsp + 16u, tok);
        put32(rsp + 20u, GSPF_OP_RSP_SHMEM_MAP);
        put32(rsp + 24u, hw->peer_mapped_handle);
        hw_peer_enqueue_gpr_rsp(hw, rsp, GSPF_PKT_SHMEM_MAP_RSP_BYTES);
        return;
    }
    if (op == GSPF_OP_PRM_REQ_HW_RSC || op == GSPF_OP_PRM_REL_HW_RSC) {
        uint32_t rsp_op = (op == GSPF_OP_PRM_REQ_HW_RSC) ?
            GSPF_OP_PRM_RSP_REQ_HW_RSC : GSPF_OP_PRM_RSP_REL_HW_RSC;
        assert(dst_port == GSPF_PRM_PORT);
        if (op == GSPF_OP_PRM_REQ_HW_RSC) {
            assert(len == GSPF_PKT_PRM_CLK_REQ_BYTES);
            assert(gspf_le32(pkt + 60u) == GSPF_CLK_ID_SEC_MI2S_IBIT);
            assert(gspf_le32(pkt + 64u) == GSPF_SEC_MI2S_IBIT_3P072M);
            assert(gspf_le32(pkt + 68u) == GSPF_CLK_ATTR_COUPLE_NO);
            hw->peer_prm_req_seen++;
        } else {
            assert(len == GSPF_PKT_PRM_CLK_REL_BYTES);
            assert(gspf_le32(pkt + 60u) == GSPF_CLK_ID_SEC_MI2S_IBIT);
            hw->peer_prm_rel_seen++;
        }
        put32(rsp + 0u, (GSPF_PKT_PRM_RSP_BYTES << 8) | (6u << 4));
        rsp[4] = 3u;
        rsp[5] = 2u;
        put32(rsp + 8u, GSPF_PRM_PORT);
        put32(rsp + 12u, src_port);
        put32(rsp + 16u, tok);
        put32(rsp + 20u, rsp_op);
        put32(rsp + 24u, GSPF_PID_PRM_AUDIO_HW_CLK);
        put32(rsp + 28u, 0u);
        hw_peer_enqueue_gpr_rsp(hw, rsp, GSPF_PKT_PRM_RSP_BYTES);
        return;
    }
    if (op == GSPF_OP_SHMEM_UNMAP) {
        assert(len == GSPF_PKT_SHMEM_UNMAP_BYTES);
        assert(gspf_le32(pkt + 24u) == hw->peer_mapped_handle);
        hw->peer_unmapped_seen++;
        if (hw->peer_drop_unmap_rsp) {
            return;
        }
        if (hw->peer_extended_basic_rsp) {
            put32(rsp + 0u, (36u << 8) | (7u << 4));
            rsp[4] = 3u;
            rsp[5] = 2u;
            rsp[6] = 0x07u;
            rsp[7] = 0x03u;
            put32(rsp + 8u, 0u);
            put32(rsp + 12u, src_port);
            put32(rsp + 16u, 0u);
            put32(rsp + 20u, GSPF_OP_BASIC_RSP);
            put32(rsp + 24u, 0x11223344u);
            put32(rsp + 28u, op);
            put32(rsp + 32u, 0u);
            hw_peer_enqueue_gpr_rsp(hw, rsp, 36u);
            return;
        }
        put32(rsp + 0u, (GSPF_PKT_BASIC_RSP_BYTES << 8) | (6u << 4));
        rsp[4] = 3u;
        rsp[5] = 2u;
        put32(rsp + 8u, GSPF_APM_PORT);
        put32(rsp + 12u, src_port);
        put32(rsp + 16u, tok);
        put32(rsp + 20u, GSPF_OP_BASIC_RSP);
        put32(rsp + 24u, op);
        put32(rsp + 28u, 0u);
        hw_peer_enqueue_gpr_rsp(hw, rsp, GSPF_PKT_BASIC_RSP_BYTES);
        return;
    }
    if (op == GSPF_OP_GRAPH_OPEN || op == GSPF_OP_SET_CFG ||
        op == GSPF_OP_GRAPH_PREPARE || op == GSPF_OP_GRAPH_START ||
        op == GSPF_OP_GRAPH_STOP || op == GSPF_OP_GRAPH_CLOSE ||
        op == GSPF_OP_WR_SHMEM_MEDIA_FMT) {
        if (op == GSPF_OP_GRAPH_OPEN) {
            assert(len == GSPF_PKT_OPEN_BYTES);
            if (hw->peer_bad_open_rsp_opcode) {
                /* Inject unexpected opcode so unmatched diagnostic capture is tested. */
                put32(rsp + 0u, (32u << 8) | (6u << 4));
                rsp[4] = 3u;
                rsp[5] = 2u;
                put32(rsp + 8u, GSPF_APM_PORT);
                put32(rsp + 12u, src_port);
                put32(rsp + 16u, tok);
                put32(rsp + 20u, 0x02009999u);
                put32(rsp + 24u, op);
                put32(rsp + 28u, 0x77u);
                hw_peer_enqueue_gpr_rsp(hw, rsp, 32u);
                return;
            }
        }
        if (op == GSPF_OP_SET_CFG)          assert(len == GSPF_PKT_SET_CFG_BYTES);
        if (op == GSPF_OP_GRAPH_START)      hw->peer_graph_started_seen++;
        if (op == GSPF_OP_WR_SHMEM_MEDIA_FMT) {
            assert(len == GSPF_PKT_SHMEM_MF_BYTES);
            /* Must arrive AFTER GRAPH_START per wr_sh_mem_ep_api.h:424! */
            assert(hw->peer_graph_started_seen > 0u);
            assert(pkt[24u + 18u] == GSPF_PCM_LSB_ALIGNED);
            assert(pkt[24u + 19u] == GSPF_PCM_INTERLEAVED);
            hw->peer_media_fmt_after_start++;
        }
        if (op == GSPF_OP_GRAPH_STOP)       hw->peer_stopped_seen++;
        if (op == GSPF_OP_GRAPH_CLOSE)      hw->peer_closed_seen++;
        if (hw->peer_emit_evt_accepted && op == GSPF_OP_GRAPH_OPEN) {
            uint8_t acc[28];
            memset(acc, 0, sizeof(acc));
            put32(acc + 0u, (28u << 8) | (6u << 4));
            acc[4] = 3u;
            acc[5] = 2u;
            put32(acc + 8u, dst_port);
            put32(acc + 12u, src_port);
            put32(acc + 16u, tok);
            put32(acc + 20u, GSPF_OP_BASIC_EVT_ACCEPTED);
            put32(acc + 24u, op);
            hw_peer_enqueue_gpr_rsp(hw, acc, sizeof(acc));
        }
        if (hw->peer_extended_basic_rsp) {
            put32(rsp + 0u, (36u << 8) | (7u << 4));
            rsp[4] = 3u;
            rsp[5] = 2u;
            rsp[6] = 0x07u;
            rsp[7] = 0x03u;
            put32(rsp + 8u, 0u);
            put32(rsp + 12u, src_port);
            put32(rsp + 16u, 0u);
            put32(rsp + 20u, GSPF_OP_BASIC_RSP);
            put32(rsp + 24u, 0xaabbccddu);
            put32(rsp + 28u, op);
            put32(rsp + 32u, 0u);
            hw_peer_enqueue_gpr_rsp(hw, rsp, 36u);
            return;
        }
        put32(rsp + 0u, (GSPF_PKT_BASIC_RSP_BYTES << 8) | (6u << 4));
        rsp[4] = 3u;
        rsp[5] = 2u;
        put32(rsp + 8u, dst_port);
        put32(rsp + 12u, src_port);
        put32(rsp + 16u, tok);
        put32(rsp + 20u, GSPF_OP_BASIC_RSP);
        put32(rsp + 24u, op);
        put32(rsp + 28u, 0u);
        hw_peer_enqueue_gpr_rsp(hw, rsp, GSPF_PKT_BASIC_RSP_BYTES);
        return;
    }
    if (op == GSPF_OP_WR_SHMEM_BUF_V2) {
        uint64_t bpa;
        uint32_t bhandle, bbytes, status = 0u;
        assert(len == GSPF_PKT_WR_BUF_V2_BYTES);
        bpa = (uint64_t)gspf_le32(pkt + 24u) | ((uint64_t)gspf_le32(pkt + 28u) << 32);
        bhandle = gspf_le32(pkt + 32u);
        bbytes = gspf_le32(pkt + 36u);
        assert(bhandle == hw->peer_mapped_handle);
        assert(bpa >= hw->peer_mapped_pa && bpa + (uint64_t)bbytes <= hw->peer_mapped_pa + (uint64_t)hw->peer_mapped_size);
        hw->peer_wr_bufs_seen++;
        if (hw->peer_fail_wr_buf_at != 0u && hw->peer_wr_bufs_seen == hw->peer_fail_wr_buf_at) {
            status = 0x11u;
        }
        put32(rsp + 0u, (GSPF_PKT_WR_DONE_V2_BYTES << 8) | (6u << 4));
        rsp[4] = 3u;
        rsp[5] = 2u;
        put32(rsp + 8u, dst_port);
        put32(rsp + 12u, src_port);
        put32(rsp + 16u, tok);
        put32(rsp + 20u, GSPF_OP_RSP_WR_SHMEM_DONE_V2);
        put32(rsp + 24u, (uint32_t)(bpa & 0xffffffffULL));
        put32(rsp + 28u, (uint32_t)(bpa >> 32));
        put32(rsp + 32u, bhandle);
        put32(rsp + 36u, status);
        hw_peer_enqueue_gpr_rsp(hw, rsp, GSPF_PKT_WR_DONE_V2_BYTES);
        return;
    }
    assert(0 && "Unexpected GPR opcode");
}

static void hw_peer_process_ace5_glink(struct mock_adsp_hw *hw)
{
    volatile void *dp = NULL, *txp = NULL;
    size_t db = 0u, txb = 0u;
    volatile uint8_t *d, *tx;
    uint32_t tail, head;

    if (hw->glink_peer_step == 0u) {
        (void)hw_peer_alloc(hw, GAT_SMEM_RX, 16384u);
        hw->peer_next_intent_id = 100u;
        hw->glink_peer_step = 1u;
    }
    if (gat_smem_get(&hw->part, GAT_SMEM_DESC, &dp, &db) != GAT_OK || db != 32u ||
        gat_smem_get(&hw->part, GAT_SMEM_TX, &txp, &txb) != GAT_OK || txb != 16384u) {
        return;
    }
    d = (volatile uint8_t *)dp;
    tx = (volatile uint8_t *)txp;
    tail = gat_le32(d + 0u);
    head = gat_le32(d + 4u);

    while (tail != head) {
        uint8_t h[16];
        unsigned cmd, cid;
        uint32_t p2;
        size_t frame = 8u;
        for (size_t i = 0u; i < 8u; i++) {
            h[i] = tx[(tail + i) % txb];
        }
        cmd = gat_le16(h);
        cid = gat_le16(h + 2u);
        p2 = gat_le32(h + 4u);
        if (cmd == 0u) {
            hw_peer_push_rx(hw, 0u, 1u, 0u, NULL, 0u);
            hw_peer_push_rx(hw, 1u, 1u, 0u, NULL, 0u);
        } else if (cmd == 2u) {
            frame = gat_align8(8u + (size_t)(p2 & 0xffffu));
            if (hw->peer_open_sibling_channels) {
                hw_peer_push_rx(hw, 2u, 1u, 7u, (const uint8_t *)"IPCRTR", 7u);
                hw_peer_push_rx(hw, 2u, 2u, 19u, (const uint8_t *)"PMIC_RTR_ADSP_APPS", 19u);
            }
            hw_peer_push_rx(hw, 2u, 9u, 10u, (const uint8_t *)"adsp_apps", 10u);
            if (hw->peer_open_sibling_channels) {
                hw_peer_push_rx(hw, 2u, 10u, 20u, (const uint8_t *)"PMIC_LOGS_ADSP_APPS", 20u);
            }
            hw_peer_push_rx(hw, 4u, cid, 0u, NULL, 0u);
            /* Advertise Ace 5 remote intent batches (1 + extra_batches) x 20 x 512 B! */
            {
                unsigned total_batches = 1u + hw->peer_extra_intent_batches;
                for (unsigned b = 0u; b < total_batches; b++) {
                    uint8_t batch[20u * 8u];
                    for (unsigned i = 0u; i < 20u; i++) {
                        put32(batch + i * 8u, 512u);
                        put32(batch + i * 8u + 4u, hw->peer_next_intent_id++);
                    }
                    hw_peer_push_rx(hw, 5u, 9u, 20u, batch, sizeof(batch));
                }
            }
        } else if (cmd == 5u) {
            frame = 8u + 8u * (size_t)p2;
            if (p2 >= 1u) {
                uint8_t ih[8];
                for (size_t i = 0u; i < 8u; i++) {
                    ih[i] = tx[(tail + 8u + i) % txb];
                }
                hw->peer_ap_liid = gat_le32(ih + 4u);
                hw->peer_ap_intent_ready = 1u;
            }
        } else if (cmd == 7u) {
            /* Dynamic intent request (e.g. 520 B GRAPH_OPEN > 512 B pre-advertised intents)! */
            uint8_t ent[8];
            uint32_t grant_sz = p2 < 64u ? 64u : p2;
            hw_peer_push_rx(hw, 8u, 9u, 1u, NULL, 0u);
            put32(ent + 0u, grant_sz);
            put32(ent + 4u, hw->peer_next_intent_id++);
            hw_peer_push_rx(hw, 5u, 9u, 1u, ent, 8u);
            hw->peer_rx_intents_granted++;
        } else if (cmd == 9u) {
            uint8_t payload[GAT_PACKET_MAX];
            uint32_t chunk, left;
            for (size_t i = 0u; i < 8u; i++) {
                h[8u + i] = tx[(tail + 8u + i) % txb];
            }
            chunk = gat_le32(h + 8u);
            left = gat_le32(h + 12u);
            assert(left == 0u && chunk <= GAT_PACKET_MAX);
            frame = gat_align8(16u + (size_t)chunk);
            for (size_t i = 0u; i < chunk; i++) {
                payload[i] = tx[(tail + 16u + i) % txb];
            }
            hw_peer_push_rx(hw, 14u, 9u, p2, NULL, 0u); /* RX_DONE_W_REUSE */
            hw_peer_handle_gpr_pkt(hw, payload, chunk);
        }
        tail = (uint32_t)((tail + frame) % txb);
    }
    gat_put32(d + 0u, tail);
    hw_peer_flush_gpr_rsp(hw);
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
    if (hw->emulate_smp2p_stop_ack && hw->ipcc_smp2p_kicks >= 2u) {
        volatile void *out_p = NULL;
        size_t out_b = 0u;
        if (gat_smem_get(&hw->part, GSPP_SMEM_ADSP_SMP2P_OUT, &out_p, &out_b) == GAT_OK &&
            out_b == GAT_SMP2P_BYTES) {
            uint32_t out_bits = gat_le32(((const volatile uint8_t *)out_p) + 36u);
            if ((out_bits & GAT_SMP2P_OUT_STOP) != 0u) {
                hw_peer_set_smp2p(hw, GAT_SMP2P_READY | GAT_SMP2P_HANDOVER | GAT_SMP2P_STOP_ACK);
            }
        }
    }
    if (hw->peer_mode_ace5_gpr && hw->ipcc_glink_kicks > 0u) {
        hw_peer_process_ace5_glink(hw);
        return 0;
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
    if (hw->cp_log_len < 64u) {
        hw->cp_log[hw->cp_log_len++] = step;
    }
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

/* ---------------- Wave 10C Mock Tone DMA + Dual SIA9177 Fixture ---------------- */
struct mock_tone_dev {
    uint8_t dma_buf[GAAP_TONE_DMA_BYTES];
    uint16_t amp_regs[2][256];
    uint8_t amp_reset_pin[2];
    unsigned dma_allocs;
    unsigned dma_frees;
    unsigned dma_cleans;
    unsigned amp_opens;
    unsigned amp_closes;
    unsigned amp_reads;
    unsigned amp_writes;
    unsigned amp_reset_calls;
    unsigned i2s_pins_enables;
    unsigned i2s_pins_restores;
    unsigned i2s_pins_active;
    int fail_amp_mute_writes;
};

static int td_dma_alloc(void *c, size_t bytes, uint8_t **cpu_out, uint64_t *pa_out)
{
    struct mock_tone_dev *d = (struct mock_tone_dev *)c;
    assert(bytes == GAAP_TONE_DMA_BYTES);
    d->dma_allocs++;
    *cpu_out = d->dma_buf;
    *pa_out = UINT64_C(0x8c2000000);
    return 0;
}

static void td_dma_free(void *c)
{
    ((struct mock_tone_dev *)c)->dma_frees++;
}

static int td_dma_clean(void *c, const void *cpu, size_t bytes)
{
    struct mock_tone_dev *d = (struct mock_tone_dev *)c;
    assert(cpu != NULL && bytes > 0u && bytes <= GAAP_TONE_DMA_BYTES);
    d->dma_cleans++;
    return 0;
}

static int td_amp_open(void *c)
{
    ((struct mock_tone_dev *)c)->amp_opens++;
    return 0;
}

static int td_amp_close(void *c)
{
    ((struct mock_tone_dev *)c)->amp_closes++;
    return 0;
}

static int td_i2s_pins_set(void *c, unsigned active)
{
    struct mock_tone_dev *d = (struct mock_tone_dev *)c;
    if (active) {
        d->i2s_pins_enables++;
        d->i2s_pins_active = 1u;
    } else {
        d->i2s_pins_restores++;
        d->i2s_pins_active = 0u;
    }
    return 0;
}

static int td_amp_read16(void *c, uint8_t addr7, uint8_t reg, uint16_t *val)
{
    struct mock_tone_dev *d = (struct mock_tone_dev *)c;
    unsigned ch = (addr7 == GSPF_AMP_ADDR_LEFT) ? 0u : (addr7 == GSPF_AMP_ADDR_RIGHT) ? 1u : 2u;
    assert(ch < 2u);
    d->amp_reads++;
    *val = d->amp_regs[ch][reg];
    return 0;
}

static int td_amp_write16(void *c, uint8_t addr7, uint8_t reg, uint16_t val)
{
    struct mock_tone_dev *d = (struct mock_tone_dev *)c;
    unsigned ch = (addr7 == GSPF_AMP_ADDR_LEFT) ? 0u : (addr7 == GSPF_AMP_ADDR_RIGHT) ? 1u : 2u;
    assert(ch < 2u);
    if (d->fail_amp_mute_writes && reg == GSPF_AMP_REG_SYS_CTRL && (val & 1u) == 0u) {
        return -1;
    }
    d->amp_writes++;
    if (reg == GSPF_AMP_REG_INT_WC) {
        d->amp_regs[ch][GSPF_AMP_REG_INT_STAT] &= (uint16_t)(~val);
    } else {
        d->amp_regs[ch][reg] = val;
    }
    return 0;
}

static int td_amp_set_reset(void *c, unsigned ch, unsigned asserted)
{
    struct mock_tone_dev *d = (struct mock_tone_dev *)c;
    assert(ch < 2u);
    d->amp_reset_calls++;
    d->amp_reset_pin[ch] = (uint8_t)(asserted != 0u);
    return 0;
}

static int td_amp_delay_us(void *c, uint32_t us)
{
    (void)c;
    (void)us;
    return 0;
}

static void td_init(struct mock_tone_dev *d)
{
    memset(d, 0, sizeof(*d));
    /* Match live Ace 5 Wave 7B silicon: BOTH amps id=0x5890 Rev B, PORI=0x01. */
    d->amp_regs[0][GSPF_AMP_REG_CHIP_ID] = 0x5890u;
    d->amp_regs[0][GSPF_AMP_REG_INT_STAT] = GSPF_AMP_FAULT_PORI;
    d->amp_regs[0][GSPF_AMP_REG_BOOST_VOLT] = 0x0020u;
    d->amp_regs[1][GSPF_AMP_REG_CHIP_ID] = 0x5890u;
    d->amp_regs[1][GSPF_AMP_REG_INT_STAT] = GSPF_AMP_FAULT_PORI;
    d->amp_regs[1][GSPF_AMP_REG_BOOST_VOLT] = 0x0020u;
}

static struct gaap_tone_ops td_ops(struct mock_tone_dev *d)
{
    struct gaap_tone_ops t;
    memset(&t, 0, sizeof(t));
    t.cookie = d;
    t.dma_alloc = td_dma_alloc;
    t.dma_free = td_dma_free;
    t.dma_clean = td_dma_clean;
    t.amp_open = td_amp_open;
    t.amp_close = td_amp_close;
    t.i2s_pins_set = td_i2s_pins_set;
    t.amp_io.cookie = d;
    t.amp_io.read_reg16 = td_amp_read16;
    t.amp_io.write_reg16 = td_amp_write16;
    t.amp_io.set_reset = td_amp_set_reset;
    t.amp_io.delay_us = td_amp_delay_us;
    return t;
}

static void test_pas_shutdown_100_interrupted_resumes_and_smp2p_stop_ack(void)
{
    struct mock_adsp_hw hw;
    struct gaap_ops ops;
    struct gaap_config cfg;
    struct gaap_memmap mm = valid_ace5_memmap();
    struct gaap_state *st = (struct gaap_state *)calloc(1u, sizeof(*st));
    assert(st != NULL);

    hw_init(&hw);
    hw.emulate_smp2p_stop_ack = 1;
    hw.shutdown_interrupt_left = 100u; /* >32 resumes (live Ace 5 failed at 32!) */
    ops = hw_ops(&hw);
    gaap_default_config(&cfg);
    cfg.debug_enabled = 1u;
    cfg.adsp_opt_in = 1u;
    cfg.ready_timeout_ms = 50u;
    cfg.glink_timeout_ms = 50u;

    assert(gaap_start(&ops, &cfg, &mm, test_pack, sizeof(test_pack), st) == GAAP_OK);
    assert(gaap_stop(&ops, st) == GAAP_OK);
    assert(st->stage == GAAP_STAGE_IDLE && st->quarantined == 0u && st->running == 0u);
    assert(st->smp2p_stop_sent == 1u && st->smp2p_stop_acked == 1u);
    assert(hw.shutdown_interrupt_seen == 100u && st->scm.interrupt_resumes == 100u);
    assert(hw.meta_frees == 2u && hw.smem_unmaps == 1u && hw.aop_off_calls == 1u);

    free(st);
    hw_destroy(&hw);
}

static void test_ace5_20_intents_spf_retry_and_full_1500ms_tone_playback(void)
{
    struct mock_adsp_hw hw;
    struct mock_tone_dev td;
    struct gaap_ops ops;
    struct gaap_tone_ops tops;
    struct gaap_config cfg;
    struct gaap_memmap mm = valid_ace5_memmap();
    struct gaap_spf_report spf_rep;
    struct gaap_tone_report tone_rep;
    struct gaap_state *st = (struct gaap_state *)calloc(1u, sizeof(*st));
    char line[384];
    assert(st != NULL);

    hw_init(&hw);
    hw.emulate_glink_spf = 0;
    hw.peer_mode_ace5_gpr = 1;
    hw.peer_extra_intent_batches = 5u; /* 6 x 20 = 120 remote intents (> 64 old cap!) */
    hw.emulate_smp2p_stop_ack = 1;
    hw.spf_not_ready_replies = 2u; /* SPF replies status=0 twice before status=1! */
    ops = hw_ops(&hw);
    gaap_default_config(&cfg);
    cfg.debug_enabled = 1u;
    cfg.adsp_opt_in = 1u;
    cfg.ready_timeout_ms = 50u;
    cfg.glink_timeout_ms = 300u;

    /* 1. Boot with live-faithful 120 x 512 B remote intents + 2x status=0 retries -> spf=1! */
    assert(gaap_start(&ops, &cfg, &mm, test_pack, sizeof(test_pack), st) == GAAP_OK);
    assert(st->glink_channel_ready == 1u && st->spf_ready == 1u && st->spf_status == 1u);
    assert(st->glink_remote_intents == 120u && st->glink_last_err == 0);
    assert(st->spf_queries_sent == 3u);

    /* 2. Explicit `audio.adsp.spf` fresh live round-trip probe. */
    assert(gaap_spf_handshake(&ops, st, 500u, &spf_rep) == GAAP_OK);
    assert(spf_rep.rc == GAAP_OK && spf_rep.glink_ready == 1u && spf_rep.spf_ready == 1u &&
           spf_rep.spf_status == 1u && spf_rep.remote_intents == 120u && spf_rep.queries_sent == 1u &&
           spf_rep.max_intent_bytes == 512u && spf_rep.rx_frames >= 10u && (spf_rep.rx_cmd_mask & (1u << 5)) != 0u);
    assert(giulia_audio_adsp_format_spf(&spf_rep, line, sizeof(line)) > 40u);
    assert(strstr(line, "GIULIA AUDIO ADSP SPF: rc=0 glink=1 spf=1 spf_st=1") != NULL);
    assert(strstr(line, "intents=120 imax=512 terr=0") != NULL);
    assert(strstr(line, "cmask=") != NULL && strstr(line, "lcmd=") != NULL);

    /* 3. Full `audio.adsp.tone`: 1.5 s (72,000 frames = 75 x 20 ms), -24 dBFS, dynamic 520 B intent! */
    td_init(&td);
    tops = td_ops(&td);
    assert(gaap_play_tone(&ops, &tops, st, &tone_rep) == GAAP_OK);
    assert(tone_rep.rc == GAAP_OK && tone_rep.teardown_rc == GAAP_OK);
    assert(tone_rep.spf_ready == 1u && tone_rep.shmem_mapped == 1u && tone_rep.graph_opened == 1u &&
           tone_rep.graph_started == 1u && tone_rep.graph_closed == 1u && tone_rep.shmem_unmapped == 1u &&
           tone_rep.dma_pinned == 0u);
    assert(tone_rep.frames_rendered == 72000u && tone_rep.bufs_submitted == 75u &&
           tone_rep.bufs_completed == 75u && hw.peer_wr_bufs_seen == 75u);
    assert(hw.peer_media_fmt_after_start == 1u && hw.peer_prm_req_seen == 1u &&
           hw.peer_prm_rel_seen == 1u && tone_rep.prm_clk_on == 1u && tone_rep.i2s_pins_on == 1u);
    assert(td.i2s_pins_enables == 1u && td.i2s_pins_restores == 1u && td.i2s_pins_active == 0u);
    assert(tone_rep.unmatched_pkts == 0u && tone_rep.rx_data_cmds >= 75u);
    assert(tone_rep.peak_abs > 1800u && tone_rep.peak_abs <= GSPF_TONE_SAFE_MAX_PEAK);
    assert(hw.peer_rx_intents_granted >= 1u); /* dynamic >=520B intent requested & granted! */
    assert(tone_rep.amp_enabled == 1u && tone_rep.amp_muted == 1u && tone_rep.amp_hard_reset_mask == 0u &&
           tone_rep.amp_session_closed == 1u && tone_rep.amp_id[0] == 0x5890u && tone_rep.amp_id[1] == 0x5890u);
    assert(td.amp_opens == 1u && td.amp_closes == 1u && td.dma_allocs == 1u && td.dma_frees == 1u);
    /* Boost register restored to original 0x0020 and SYS_CTRL left muted (bit0==0)! */
    assert(td.amp_regs[0][GSPF_AMP_REG_BOOST_VOLT] == 0x0020u &&
           td.amp_regs[1][GSPF_AMP_REG_BOOST_VOLT] == 0x0020u);
    assert((td.amp_regs[0][GSPF_AMP_REG_SYS_CTRL] & 1u) == 0u &&
           (td.amp_regs[1][GSPF_AMP_REG_SYS_CTRL] & 1u) == 0u);
    assert(giulia_audio_adsp_format_tone(&tone_rep, line, sizeof(line)) > 60u);
    assert(strstr(line, "GIULIA AUDIO ADSP TONE: rc=0 step=0") != NULL);
    assert(strstr(line, "frames=72000 bufs=75/75") != NULL);
    assert(giulia_audio_adsp_format_tone_diag(&tone_rep, line, sizeof(line)) > 40u);
    assert(strstr(line, "GIULIA AUDIO ADSP TONE GLINK: prm=1 pins=1 smmu=0 cb=0 fsr=0x0 li=1") != NULL);
    assert(strstr(line, "unm=0 terr=0") != NULL);

    /* 4. Clean stop after playback. */
    assert(gaap_stop(&ops, st) == GAAP_OK);
    assert(st->smp2p_stop_acked == 1u && st->stage == GAAP_STAGE_IDLE);

    free(st);
    hw_destroy(&hw);
}

static void test_tone_error_paths_mandatory_mute_hard_reset_and_dma_pin(void)
{
    struct mock_adsp_hw hw;
    struct mock_tone_dev td;
    struct gaap_ops ops;
    struct gaap_tone_ops tops;
    struct gaap_config cfg;
    struct gaap_memmap mm = valid_ace5_memmap();
    struct gaap_tone_report rep;
    struct gaap_state *st = (struct gaap_state *)calloc(1u, sizeof(*st));
    assert(st != NULL);

    hw_init(&hw);
    hw.emulate_glink_spf = 0;
    hw.peer_mode_ace5_gpr = 1;
    ops = hw_ops(&hw);
    gaap_default_config(&cfg);
    cfg.debug_enabled = 1u;
    cfg.adsp_opt_in = 1u;
    cfg.ready_timeout_ms = 50u;
    cfg.glink_timeout_ms = 200u;
    assert(gaap_start(&ops, &cfg, &mm, test_pack, sizeof(test_pack), st) == GAAP_OK);

    /* Case A: Unsafe amp gain (> 30%) rejected BEFORE any DMA/I2C/GPR work. */
    td_init(&td);
    tops = td_ops(&td);
    tops.amp_gain_pct = 50u;
    assert(gaap_play_tone(&ops, &tops, st, &rep) == GAAP_E_ARG);
    assert(rep.failed_step == GAAP_TONE_STEP_GATE && td.dma_allocs == 0u && td.amp_opens == 0u);

    /* Case B: Mid-stream GPR remote error + I2C mute write failure ->
     * UNCONDITIONAL active-HIGH GPIO 173/178=1 hard-reset fallback + graph STOP/CLOSE/UNMAP! */
    td_init(&td);
    td.fail_amp_mute_writes = 1;
    tops = td_ops(&td);
    hw.peer_fail_wr_buf_at = 3u;
    assert(gaap_play_tone(&ops, &tops, st, &rep) == GAAP_E_GPR_REMOTE);
    assert(rep.failed_step == GAAP_TONE_STEP_STREAM && rep.remote_status == 0x11u);
    assert(rep.amp_muted == 1u && rep.amp_hard_reset_mask == 0x3u);
    assert(td.amp_reset_pin[0] == 1u && td.amp_reset_pin[1] == 1u);
    assert(rep.amp_session_closed == 1u && rep.graph_closed == 1u && rep.shmem_unmapped == 1u);
    assert(td.dma_frees == 1u && rep.dma_pinned == 0u);
    assert(hw.peer_prm_req_seen == 1u && hw.peer_prm_rel_seen == 1u);
    assert(td.i2s_pins_enables == 1u && td.i2s_pins_restores == 1u && td.i2s_pins_active == 0u);

    /* Case C: SHMEM_UNMAP drops response -> DMA MUST stay pinned (dma_frees == 0)
     * and subsequent tone calls refused until reboot! */
    hw.peer_fail_wr_buf_at = 0u;
    hw.peer_drop_unmap_rsp = 1;
    td_init(&td);
    tops = td_ops(&td);
    tops.duration_frames = 1920u; /* 2 x 20 ms buffers */
    assert(gaap_play_tone(&ops, &tops, st, &rep) == GAAP_E_GPR_TIMEOUT);
    assert(rep.failed_step == GAAP_TONE_STEP_TEARDOWN && rep.shmem_mapped == 1u &&
           rep.shmem_unmapped == 0u && rep.dma_pinned == 1u && st->tone_dma_pinned == 1u);
    assert(td.dma_allocs == 1u && td.dma_frees == 0u); /* NEVER freed while mapped on ADSP! */
    assert(rep.amp_muted == 1u && rep.amp_session_closed == 1u && rep.graph_closed == 1u);
    assert(gaap_play_tone(&ops, &tops, st, &rep) == GAAP_E_STATE);

    free(st);
    hw_destroy(&hw);
}

static void test_spf_unanswered_inflight_retry_and_fresh_followup(void)
{
    struct mock_adsp_hw hw;
    struct gaap_ops ops;
    struct gaap_config cfg;
    struct gaap_memmap mm = valid_ace5_memmap();
    struct gaap_spf_report spf_rep;
    struct gaap_state *st = (struct gaap_state *)calloc(1u, sizeof(*st));
    char line[384];
    assert(st != NULL);

    /* Case 1: Early t=2ms queries consumed via RX_DONE_W_REUSE without reply while audio_pd boots ->
     * gaap_spf_handshake times out unanswered query every 200 ms and succeeds on 3rd query! */
    hw_init(&hw);
    hw.emulate_glink_spf = 0;
    hw.peer_mode_ace5_gpr = 1;
    hw.peer_open_sibling_channels = 1;
    hw.peer_drop_spf_queries = 2u;
    ops = hw_ops(&hw);
    gaap_default_config(&cfg);
    cfg.debug_enabled = 1u;
    cfg.adsp_opt_in = 1u;
    cfg.ready_timeout_ms = 50u;
    cfg.glink_timeout_ms = 1000u;

    assert(gaap_start(&ops, &cfg, &mm, test_pack, sizeof(test_pack), st) == GAAP_OK);
    assert(st->spf_ready == 1u && st->spf_status == 1u && st->spf_queries_sent == 3u);
    assert(st->transport.spf_pending == 0u && st->transport.open_ch_count == 4u);
    hw_destroy(&hw);

    /* Case 2: All queries during start timeout unanswered -> follow-up audio.adsp.spf MUST send
     * fresh query (q>=1, never stuck at q=0) and populate chs + raw hdr diagnostics! */
    memset(st, 0, sizeof(*st));
    hw_init(&hw);
    hw.emulate_glink_spf = 0;
    hw.peer_mode_ace5_gpr = 1;
    hw.peer_open_sibling_channels = 1;
    hw.peer_drop_spf_queries = 100u;
    ops = hw_ops(&hw);
    cfg.glink_timeout_ms = 260u;

    assert(gaap_start(&ops, &cfg, &mm, test_pack, sizeof(test_pack), st) == GAAP_OK);
    assert(st->spf_ready == 0u && st->spf_queries_sent >= 2u && st->transport.spf_pending == 0u);

    /* Now ADSP audio_pd is ready: follow-up audio.adsp.spf sends fresh query and succeeds! */
    hw.peer_drop_spf_queries = 0u;
    assert(gaap_spf_handshake(&ops, st, 500u, &spf_rep) == GAAP_OK);
    assert(spf_rep.rc == GAAP_OK && spf_rep.spf_ready == 1u && spf_rep.queries_sent == 1u);
    assert(spf_rep.rx_data_cmds == 1u && spf_rep.last_rx_data_len == 28u &&
           spf_rep.open_ch_count == 4u && spf_rep.rcid == 9u && spf_rep.last_rx_hdr[0] == 0x1c60u);
    assert(giulia_audio_adsp_format_spf(&spf_rep, line, sizeof(line)) > 60u);
    assert(strstr(line, "rxd=1 li=1 rcid=9") != NULL);
    assert(giulia_audio_adsp_format_spf_diag(&spf_rep, line, sizeof(line)) > 40u);
    assert(strstr(line, "GIULIA AUDIO ADSP GLINK: open_n=4 chs=IPCRTR,PMIC_RTR_ADSP_APPS,adsp_apps,PMIC_LOGS_ADSP_APPS") != NULL);
    assert(strstr(line, "rx_len=28 hdr=0x1c60") != NULL);

    free(st);
    hw_destroy(&hw);
}

static void test_wave11d_extended_gpr_evt_accepted_and_unmatched_diag(void)
{
    struct mock_adsp_hw hw;
    struct mock_tone_dev td;
    struct gaap_ops ops;
    struct gaap_tone_ops tops;
    struct gaap_config cfg;
    struct gaap_memmap mm = valid_ace5_memmap();
    struct gaap_tone_report rep;
    struct gaap_state *st = (struct gaap_state *)calloc(1u, sizeof(*st));
    char line[384];
    assert(st != NULL);

    /* Case 1: Extended GPR headers (hs=28B), non-zero client_data/reserved, src_port=0,
     * token=0 on BASIC_RSP, and GPR_IBASIC_EVT_ACCEPTED prior to GRAPH_OPEN BASIC_RSP! */
    hw_init(&hw);
    hw.emulate_glink_spf = 0;
    hw.peer_mode_ace5_gpr = 1;
    hw.peer_extended_basic_rsp = 1;
    hw.peer_emit_evt_accepted = 1;
    ops = hw_ops(&hw);
    gaap_default_config(&cfg);
    cfg.debug_enabled = 1u;
    cfg.adsp_opt_in = 1u;
    cfg.ready_timeout_ms = 50u;
    cfg.glink_timeout_ms = 200u;
    assert(gaap_start(&ops, &cfg, &mm, test_pack, sizeof(test_pack), st) == GAAP_OK);

    td_init(&td);
    tops = td_ops(&td);
    tops.duration_frames = 1920u; /* 2 x 20 ms */
    assert(gaap_play_tone(&ops, &tops, st, &rep) == GAAP_OK);
    assert(rep.rc == GAAP_OK && rep.teardown_rc == GAAP_OK);
    assert(rep.accepted_evts == 1u && rep.unmatched_pkts == 0u &&
           rep.graph_opened == 1u && rep.graph_started == 1u &&
           rep.graph_closed == 1u && rep.shmem_unmapped == 1u &&
           rep.bufs_completed == 2u && rep.prm_clk_on == 1u && rep.i2s_pins_on == 1u);
    assert(hw.peer_prm_req_seen == 1u && hw.peer_prm_rel_seen == 1u &&
           hw.peer_media_fmt_after_start == 1u);
    assert(giulia_audio_adsp_format_tone_diag(&rep, line, sizeof(line)) > 40u);
    assert(strstr(line, "acc=1 unm=0") != NULL);

    /* Case 2: Unexpected opcode during GRAPH_OPEN -> captured into tone_rep.last_rx_hdr
     * and GIULIA AUDIO ADSP TONE GLINK diagnostic line while teardown still cleans up! */
    hw.peer_bad_open_rsp_opcode = 1;
    hw.peer_extended_basic_rsp = 0;
    hw.peer_emit_evt_accepted = 0;
    td_init(&td);
    tops = td_ops(&td);
    tops.duration_frames = 1920u;
    assert(gaap_play_tone(&ops, &tops, st, &rep) == GAAP_E_GPR_TIMEOUT);
    assert(rep.failed_step == GAAP_TONE_STEP_GRAPH_OPEN && rep.unmatched_pkts >= 1u);
    assert(rep.last_rx_data_len == 32u && rep.last_rx_hdr[5] == 0x02009999u);
    assert(rep.graph_closed == 1u && rep.shmem_unmapped == 1u && rep.dma_pinned == 0u);
    assert(giulia_audio_adsp_format_tone_diag(&rep, line, sizeof(line)) > 50u);
    assert(strstr(line, "unm=1") != NULL && strstr(line, "0x2009999") != NULL);

    free(st);
    hw_destroy(&hw);
}

/* ---------------- Wave 12A Mock SM8650 apps_smmu@0x15000000 Fixture ---------------- */
struct mock_apps_smmu {
    uint32_t *regs;
    uint64_t tables[GASM_TABLE_BYTES / 8u];
    uint64_t table_pa;
    struct gasm_state st;
    unsigned writes;
    unsigned cleans;
    unsigned tlb_syncs;
    unsigned map_calls;
    unsigned unmap_calls;
    int inject_tlb_timeout;
    int inject_restore_fail_s2cr;
    int inject_hijack_slot0;
    uint32_t inject_fsr_on_unmap;
    uint64_t inject_far_on_unmap;
    int fail_smmu_map_rc;
    int fail_smmu_unmap_rc;
    unsigned unmap_before_free_ok;
    struct mock_tone_dev *td_ref;
    struct mock_adsp_hw *hw_ref;
};

static uint32_t msmmu_read32(void *cookie, uint32_t off)
{
    struct mock_apps_smmu *m = (struct mock_apps_smmu *)cookie;
    assert(m && m->regs && (off & 3u) == 0u && off < GASM_SMMU_BYTES);
    return m->regs[off / 4u];
}

static void msmmu_write32(void *cookie, uint32_t off, uint32_t val)
{
    struct mock_apps_smmu *m = (struct mock_apps_smmu *)cookie;
    assert(m && m->regs && (off & 3u) == 0u && off < GASM_SMMU_BYTES);
    m->writes++;
    if (off >= 0x80000u) {
        uint32_t cb_off = (off - 0x80000u) & 0xfffu;
        if (cb_off == 0x00u) {
            /* Emulate MMU-500 ASIDPNE (bit 12) readback-as-0 quirk seen on Ace 5. */
            m->regs[off / 4u] = val & ~0x1000u;
            return;
        }
        if (cb_off == 0x10u) {
            /* Emulate MMU-500 TCR2.TBI[1:0] (bits 5..6) readback-as-1 quirk. */
            m->regs[off / 4u] = val | 0x60u;
            return;
        }
        if (cb_off == 0x58u) {
            /* W1C CB_FSR semantics. */
            m->regs[off / 4u] &= ~val;
            return;
        }
        if (cb_off == 0x7f0u) {
            m->tlb_syncs++;
            m->regs[(off + 4u) / 4u] = m->inject_tlb_timeout ? 1u : 0u;
            return;
        }
    }
    if (m->inject_restore_fail_s2cr && off >= 0xc00u && off < 0xc00u + GASM_NUM_SMR * 4u &&
        val == GASM_S2CR_FAULT) {
        /* Refuse to fault S2CR to test quarantine. */
        return;
    }
    m->regs[off / 4u] = val;
}

static void msmmu_delay_us(void *cookie, uint32_t us)
{
    (void)cookie;
    (void)us;
}

static void msmmu_clean(void *cookie, void *va, size_t bytes)
{
    struct mock_apps_smmu *m = (struct mock_apps_smmu *)cookie;
    assert(va == m->tables && bytes == GASM_TABLE_BYTES);
    m->cleans++;
}

static void msmmu_init_ace5(struct mock_apps_smmu *m)
{
    memset(m, 0, sizeof(*m));
    m->regs = (uint32_t *)calloc(GASM_SMMU_BYTES / 4u, sizeof(uint32_t));
    assert(m->regs != NULL);
    m->table_pa = UINT64_C(0x8c2100000);

    /* Exact live Ace 5 apps_smmu@0x15000000 IDR + boot SMRs (wave9f-wifi7-42field-live.log). */
    m->regs[0x20u / 4u] = GASM_IDR0_EXPECTED;
    m->regs[0x24u / 4u] = GASM_IDR1_EXPECTED;
    m->regs[0x28u / 4u] = GASM_IDR2_EXPECTED;

    /* Slots 0..5: Ace 5 boot firmware + UFS CB70. */
    m->regs[(0x800u + 0u * 4u) / 4u] = 0x80000540u; m->regs[(0xc00u + 0u * 4u) / 4u] = 0x02000000u | 0u;
    m->regs[(0x800u + 1u * 4u) / 4u] = 0x80000080u; m->regs[(0xc00u + 1u * 4u) / 4u] = 0x02000000u | 1u;
    m->regs[(0x800u + 2u * 4u) / 4u] = 0x80000060u; m->regs[(0xc00u + 2u * 4u) / 4u] = 0x02000000u | 70u;
    m->regs[(0x800u + 3u * 4u) / 4u] = 0x80000040u; m->regs[(0xc00u + 3u * 4u) / 4u] = 0x02000000u | 3u;
    m->regs[(0x800u + 4u * 4u) / 4u] = 0x80021c00u; m->regs[(0xc00u + 4u * 4u) / 4u] = 0x02000000u | 4u;
    m->regs[(0x800u + 5u * 4u) / 4u] = 0x80000480u; m->regs[(0xc00u + 5u * 4u) / 4u] = 0x02000000u | 5u;
    m->regs[gasm_cb_off(70u) / 4u] = 0x00000127u; /* UFS CB70 active */

    /* Slot 6: Simulate WiFi PCIe0 SID 0x1401 already active on CB69 (ASID 0x4745)! */
    m->regs[(0x800u + 6u * 4u) / 4u] = 0x80001401u;
    m->regs[(0xc00u + 6u * 4u) / 4u] = 0x02000000u | 69u;
    m->regs[gasm_cb_off(69u) / 4u] = 0x00000127u;
    m->regs[(gasm_cb_off(69u) + 0x24u) / 4u] = 0x4745u << 16;

    /* Put a stale W1C fault bit on CB68 to confirm gasm_take() clears it before enable! */
    m->regs[(gasm_cb_off(68u) + 0x58u) / 4u] = 0x00000402u;
}

static void msmmu_destroy(struct mock_apps_smmu *m)
{
    free(m->regs);
    m->regs = NULL;
}

static struct gasm_io msmmu_io(struct mock_apps_smmu *m)
{
    struct gasm_io io = { m, msmmu_read32, msmmu_write32, msmmu_delay_us, msmmu_clean };
    return io;
}

/* Walk 3-level 4 KiB LPAE Stage-1 page table (T0SZ=32) directly from mock hardware registers. */
static int msmmu_walk_4k(const struct mock_apps_smmu *m, uint32_t cb, uint64_t iova,
    uint64_t *pa_out, uint64_t *leaf_attr_out)
{
    uint32_t base = gasm_cb_off(cb);
    uint64_t ttbr0 = (uint64_t)m->regs[(base + 0x20u) / 4u] |
                     ((uint64_t)m->regs[(base + 0x24u) / 4u] << 32);
    uint64_t root_pa = ttbr0 & UINT64_C(0x0000fffffffff000);
    if (root_pa != m->table_pa || iova >= (UINT64_C(1) << 32)) {
        return 0;
    }
    uint64_t l1 = m->tables[(iova >> 30) & 3ULL];
    if ((l1 & 3ULL) != 3ULL || (l1 & UINT64_C(0x0000fffffffff000)) != m->table_pa + 0x1000ULL) {
        return 0;
    }
    uint64_t l2 = m->tables[512u + ((iova >> 21) & 511ULL)];
    if ((l2 & 3ULL) != 3ULL || (l2 & UINT64_C(0x0000fffffffff000)) != m->table_pa + 0x2000ULL) {
        return 0;
    }
    uint64_t l3 = m->tables[1024u + ((iova >> 12) & 511ULL)];
    if ((l3 & 3ULL) != 3ULL) {
        return 0;
    }
    if (pa_out) {
        *pa_out = (l3 & UINT64_C(0x0000fffffffff000)) | (iova & 0xfffULL);
    }
    if (leaf_attr_out) {
        *leaf_attr_out = l3 & ~UINT64_C(0x0000fffffffff000);
    }
    return 1;
}

static int hw_has_checkpoint(const struct mock_adsp_hw *hw, const char *name)
{
    for (unsigned i = 0u; i < hw->cp_log_len; i++) {
        if (strcmp(hw->cp_log[i], name) == 0) {
            return 1;
        }
    }
    return 0;
}

struct mock_tone_smmu_bundle {
    struct mock_tone_dev td;
    struct mock_apps_smmu smmu;
    uint64_t custom_dma_pa;
    int saw_unmap_before_smmu;
    int saw_smmu_before_dma_free;
};

static int bundle_dma_alloc(void *c, size_t bytes, uint8_t **cpu_out, uint64_t *pa_out)
{
    struct mock_tone_smmu_bundle *b = (struct mock_tone_smmu_bundle *)c;
    assert(bytes == GAAP_TONE_DMA_BYTES);
    b->td.dma_allocs++;
    *cpu_out = b->td.dma_buf;
    *pa_out = b->custom_dma_pa ? b->custom_dma_pa : UINT64_C(0xa0d030000);
    return 0;
}

static void bundle_dma_free(void *c)
{
    struct mock_tone_smmu_bundle *b = (struct mock_tone_smmu_bundle *)c;
    if (b->smmu.unmap_calls > 0u && b->smmu.st.active == 0u) {
        b->saw_smmu_before_dma_free = 1;
    }
    b->td.dma_frees++;
}

static int bundle_dma_clean(void *c, const void *cpu, size_t bytes)
{
    return td_dma_clean(&((struct mock_tone_smmu_bundle *)c)->td, cpu, bytes);
}

static int bundle_amp_open(void *c)
{
    return td_amp_open(&((struct mock_tone_smmu_bundle *)c)->td);
}

static int bundle_amp_close(void *c)
{
    return td_amp_close(&((struct mock_tone_smmu_bundle *)c)->td);
}

static int bundle_i2s_pins_set(void *c, unsigned active)
{
    return td_i2s_pins_set(&((struct mock_tone_smmu_bundle *)c)->td, active);
}

static int bundle_smmu_map(void *c, uint64_t dma_pa, size_t bytes,
    uint64_t *dsp_addr_out, uint32_t *cb_out, uint32_t *slots_out)
{
    struct mock_tone_smmu_bundle *b = (struct mock_tone_smmu_bundle *)c;
    struct gasm_io io = msmmu_io(&b->smmu);
    b->smmu.map_calls++;
    if (b->smmu.fail_smmu_map_rc) {
        return -1;
    }
    if (gasm_take(&io, &b->smmu.st, b->smmu.tables, b->smmu.table_pa, dma_pa,
                  GASM_IOVA_BASE, bytes, dsp_addr_out) != GASM_OK) {
        return -1;
    }
    *cb_out = b->smmu.st.cb;
    *slots_out = ((b->smmu.st.slots[0] & 0xffffu) << 16) | (b->smmu.st.slots[1] & 0xffffu);
    return 0;
}

static int bundle_smmu_unmap(void *c, uint32_t *fsr_out, uint64_t *far_out)
{
    struct mock_tone_smmu_bundle *b = (struct mock_tone_smmu_bundle *)c;
    struct gasm_io io = msmmu_io(&b->smmu);
    b->smmu.unmap_calls++;
    if (b->smmu.hw_ref && b->smmu.hw_ref->peer_unmapped_seen > 0u) {
        b->saw_unmap_before_smmu = 1;
    }
    if (b->smmu.inject_fsr_on_unmap) {
        uint32_t base = gasm_cb_off(b->smmu.st.cb);
        b->smmu.regs[(base + 0x58u) / 4u] = b->smmu.inject_fsr_on_unmap;
        b->smmu.regs[(base + 0x60u) / 4u] = (uint32_t)(b->smmu.inject_far_on_unmap & 0xffffffffULL);
        b->smmu.regs[(base + 0x64u) / 4u] = (uint32_t)(b->smmu.inject_far_on_unmap >> 32);
    }
    gasm_read_fault(&io, &b->smmu.st, fsr_out, far_out, NULL, NULL);
    if (b->smmu.fail_smmu_unmap_rc) {
        b->smmu.st.quarantined = 1u;
        return -1;
    }
    return (gasm_restore(&io, &b->smmu.st) == GASM_OK) ? 0 : -1;
}

static void test_wave12a_apps_smmu_mapper_and_fault_injection(void)
{
    struct mock_apps_smmu m;
    struct gasm_io io;
    uint64_t dsp_addr = 0ULL;
    uint64_t pa = 0ULL, attr = 0ULL;
    uint32_t fsr = 0u, fsynr0 = 0u, fsynr1 = 0u;
    uint64_t far = 0ULL;
    const uint64_t dma_pa = UINT64_C(0xa0d030000); /* Exact Wave 11D Ace 5 36-bit DRAM PA! */

    /* 1. Happy path: Ace 5 boot SMRs 0..5 + WiFi slot 6/CB69 -> Audio takes CB68, slots 7 & 8. */
    msmmu_init_ace5(&m);
    io = msmmu_io(&m);
    assert(gasm_take(&io, &m.st, m.tables, m.table_pa, dma_pa,
                     GASM_IOVA_BASE, GAAP_TONE_DMA_BYTES, &dsp_addr) == GASM_OK);
    assert(dsp_addr == UINT64_C(0x110000000));
    assert(m.st.cb == 68u && m.st.asid == 0x4844u);
    assert(m.st.slots[0] == 7u && m.st.slots[1] == 8u);
    assert(m.regs[(0x800u + 7u * 4u) / 4u] == 0x80801001u);
    assert(m.regs[(0xc00u + 7u * 4u) / 4u] == (0x02000000u | 68u));
    assert(m.regs[(0x800u + 8u * 4u) / 4u] == 0x80001061u);
    assert(m.regs[(0xc00u + 8u * 4u) / 4u] == (0x02000000u | 68u));
    assert(gasm_live(&io, &m.st) == 1);
    assert(m.cleans == 1u && m.tlb_syncs == 1u);
    /* Stale fault bit 0x2 on CB68 must have been cleared by gasm_take() while benign bit 0x400 remains! */
    assert((m.regs[(gasm_cb_off(68u) + 0x58u) / 4u] & GASM_FSR_FAULT_MASK) == 0u);
    /* Verify SMR0 matches BOTH 0x1001 & 0x1081, and never collides with WiFi 0x1401 or UFS 0x60. */
    assert(gasm_smr_overlaps(GASM_AUDIO_SMR0, 0x1001u, 0u) == 1);
    assert(gasm_smr_overlaps(GASM_AUDIO_SMR0, 0x1081u, 0u) == 1);
    assert(gasm_smr_overlaps(GASM_AUDIO_SMR0, 0x1061u, 0u) == 0);
    assert(gasm_smr_overlaps(GASM_AUDIO_SMR0, 0x1401u, 0u) == 0);
    assert(gasm_smr_overlaps(GASM_AUDIO_SMR1, 0x1061u, 0u) == 1);
    assert(gasm_smr_overlaps(GASM_AUDIO_SMR1, 0x1401u, 0u) == 0);

    /* Walk 3-level 4 KiB LPAE tables: exact 4 pages mapped, ZERO over-mapping! */
    for (unsigned p = 0u; p < 4u; p++) {
        assert(msmmu_walk_4k(&m, 68u, GASM_IOVA_BASE + (uint64_t)p * 0x1000ULL + 0x234ULL,
                             &pa, &attr) == 1);
        assert(pa == dma_pa + (uint64_t)p * 0x1000ULL + 0x234ULL);
        assert(attr == ((UINT64_C(3) << 53) | UINT64_C(0xf63)));
    }
    assert(msmmu_walk_4k(&m, 68u, GASM_IOVA_BASE - 0x1000ULL, &pa, &attr) == 0);
    assert(msmmu_walk_4k(&m, 68u, GASM_IOVA_BASE + 0x4000ULL, &pa, &attr) == 0);
    assert(msmmu_walk_4k(&m, 68u, GASM_IOVA_BASE + 0x5000ULL, &pa, &attr) == 0);

    /* Fault register readout check. */
    m.regs[(gasm_cb_off(68u) + 0x58u) / 4u] = 0x40000002u;
    m.regs[(gasm_cb_off(68u) + 0x60u) / 4u] = 0x10004000u;
    m.regs[(gasm_cb_off(68u) + 0x64u) / 4u] = 0x00000001u;
    m.regs[(gasm_cb_off(68u) + 0x68u) / 4u] = 0x12345678u;
    m.regs[(gasm_cb_off(68u) + 0x6cu) / 4u] = 0x00001001u;
    gasm_read_fault(&io, &m.st, &fsr, &far, &fsynr0, &fsynr1);
    assert(fsr == 0x40000002u && far == UINT64_C(0x110004000) &&
           fsynr0 == 0x12345678u && fsynr1 == 0x1001u);

    /* Clean restore leaves UFS CB70 & WiFi slot 6/CB69 untouched, clears slots 7 & 8 + CB68 SCTLR=0. */
    assert(gasm_restore(&io, &m.st) == GASM_OK);
    assert(m.st.active == 0u && m.st.changed == 0u && m.st.quarantined == 0u);
    assert(m.regs[(0x800u + 7u * 4u) / 4u] == 0u && m.regs[(0xc00u + 7u * 4u) / 4u] == 0u);
    assert(m.regs[(0x800u + 8u * 4u) / 4u] == 0u && m.regs[(0xc00u + 8u * 4u) / 4u] == 0u);
    assert(m.regs[gasm_cb_off(68u) / 4u] == 0u);
    assert(m.regs[(0x800u + 6u * 4u) / 4u] == 0x80001401u && m.regs[gasm_cb_off(69u) / 4u] == 0x127u);
    assert(m.regs[(0x800u + 2u * 4u) / 4u] == 0x80000060u && m.regs[gasm_cb_off(70u) / 4u] == 0x127u);
    msmmu_destroy(&m);

    /* 2. Platform broker GPR_DMA_STREAM coexistence with WiFi (0x1401/0) and UFS (0x60/0). */
    {
        struct gpr_broker brk;
        struct gpr_token tok_wifi, tok_a0, tok_a1, tok_dup;
        const struct gpr_key k_wifi = { GPR_DMA_STREAM, 0u, 0x1401u, 0u, GASM_SMMU_PHYS, 0ULL };
        const struct gpr_key k_a0 = { GPR_DMA_STREAM, 0u, GASM_AUDIO_SID0, GASM_AUDIO_MASK0, GASM_SMMU_PHYS, 0ULL };
        const struct gpr_key k_a1 = { GPR_DMA_STREAM, 0u, GASM_AUDIO_SID1, GASM_AUDIO_MASK1, GASM_SMMU_PHYS, 0ULL };
        const struct gpr_key k_1081 = { GPR_DMA_STREAM, 0u, 0x1081u, 0u, GASM_SMMU_PHYS, 0ULL };
        int owner_wifi = 1, owner_audio = 2, owner_other = 3;
        memset(&brk, 0, sizeof(brk));
        assert(gpr_open_epoch(&brk, &owner_wifi, 1ULL) == GPR_OK);
        assert(gpr_open_epoch(&brk, &owner_audio, 1ULL) == GPR_OK);
        assert(gpr_open_epoch(&brk, &owner_other, 1ULL) == GPR_OK);
        assert(gpr_claim(&brk, &k_wifi, &owner_wifi, 1ULL, 0u, 0ULL, &tok_wifi) == GPR_OK);
        assert(gpr_claim(&brk, &k_a0, &owner_audio, 1ULL, 0u, 0ULL, &tok_a0) == GPR_OK);
        assert(gpr_claim(&brk, &k_a1, &owner_audio, 1ULL, 0u, 0ULL, &tok_a1) == GPR_OK);
        /* SID 0x1081 overlaps 0x1001/mask 0x80 -> broker MUST reject conflict! */
        assert(gpr_claim(&brk, &k_1081, &owner_other, 1ULL, 0u, 0ULL, &tok_dup) == GPR_CONFLICT);
        assert(gpr_release(&brk, &tok_a1, &owner_audio, 1ULL) == GPR_OK);
        assert(gpr_release(&brk, &tok_a0, &owner_audio, 1ULL) == GPR_OK);
        assert(gpr_retire_epoch(&brk, &owner_audio, 1ULL) == GPR_OK);
    }

    /* 3. Negative checks: overlapping SMR, bad IDR, table/DMA overlap, TLB timeout, hijack. */
    msmmu_init_ace5(&m);
    io = msmmu_io(&m);
    m.regs[(0x800u + 9u * 4u) / 4u] = 0x80001081u; /* Overlaps SID0 0x1001/mask 0x80 */
    assert(gasm_take(&io, &m.st, m.tables, m.table_pa, dma_pa,
                     GASM_IOVA_BASE, GAAP_TONE_DMA_BYTES, &dsp_addr) == GASM_E_SHARED_STREAM);
    assert(m.writes == 0u);
    m.regs[(0x800u + 9u * 4u) / 4u] = 0u;

    m.regs[0x20u / 4u] = 0xdeadbeefu;
    assert(gasm_take(&io, &m.st, m.tables, m.table_pa, dma_pa,
                     GASM_IOVA_BASE, GAAP_TONE_DMA_BYTES, &dsp_addr) == GASM_E_GEOMETRY);
    assert(m.writes == 0u);
    m.regs[0x20u / 4u] = GASM_IDR0_EXPECTED;

    assert(gasm_take(&io, &m.st, m.tables, dma_pa, dma_pa,
                     GASM_IOVA_BASE, GAAP_TONE_DMA_BYTES, &dsp_addr) == GASM_E_ARG);

    /* TLB timeout during take -> returns GASM_E_TLB_TIMEOUT and quarantines because restore sync also fails. */
    m.inject_tlb_timeout = 1;
    assert(gasm_take(&io, &m.st, m.tables, m.table_pa, dma_pa,
                     GASM_IOVA_BASE, GAAP_TONE_DMA_BYTES, &dsp_addr) == GASM_E_TLB_TIMEOUT);
    assert(m.st.quarantined == 1u);
    msmmu_destroy(&m);

    /* Hijacked SMR slot during restore -> GASM_E_BUSY + quarantined! */
    msmmu_init_ace5(&m);
    io = msmmu_io(&m);
    assert(gasm_take(&io, &m.st, m.tables, m.table_pa, dma_pa,
                     GASM_IOVA_BASE, GAAP_TONE_DMA_BYTES, &dsp_addr) == GASM_OK);
    m.regs[(0x800u + m.st.slots[0] * 4u) / 4u] = 0x80009999u;
    assert(gasm_restore(&io, &m.st) == GASM_E_BUSY && m.st.quarantined == 1u);
    msmmu_destroy(&m);
}

static void test_wave12a_tone_end_to_end_with_apps_smmu_and_pin_safety(void)
{
    struct mock_adsp_hw hw;
    struct mock_tone_smmu_bundle *b =
        (struct mock_tone_smmu_bundle *)calloc(1u, sizeof(*b));
    struct gaap_ops ops;
    struct gaap_tone_ops tops;
    struct gaap_config cfg;
    struct gaap_memmap mm = valid_ace5_memmap();
    struct gaap_tone_report rep;
    struct gaap_state *st = (struct gaap_state *)calloc(1u, sizeof(*st));
    char line[384];
    assert(b != NULL && st != NULL);

    hw_init(&hw);
    hw.emulate_glink_spf = 0;
    hw.peer_mode_ace5_gpr = 1;
    hw.emulate_smp2p_stop_ack = 1;
    ops = hw_ops(&hw);
    gaap_default_config(&cfg);
    cfg.debug_enabled = 1u;
    cfg.adsp_opt_in = 1u;
    cfg.ready_timeout_ms = 50u;
    cfg.glink_timeout_ms = 200u;
    assert(gaap_start(&ops, &cfg, &mm, test_pack, sizeof(test_pack), st) == GAAP_OK);

    /* Case 1: Full 1.5s tone playback backed by live-faithful apps_smmu@0x15000000! */
    td_init(&b->td);
    msmmu_init_ace5(&b->smmu);
    b->custom_dma_pa = UINT64_C(0xa0d030000);
    b->smmu.td_ref = &b->td;
    b->smmu.hw_ref = &hw;
    b->saw_unmap_before_smmu = 0;
    b->saw_smmu_before_dma_free = 0;
    memset(&tops, 0, sizeof(tops));
    tops.cookie = b;
    tops.dma_alloc = bundle_dma_alloc;
    tops.dma_free = bundle_dma_free;
    tops.dma_clean = bundle_dma_clean;
    tops.smmu_map = bundle_smmu_map;
    tops.smmu_unmap = bundle_smmu_unmap;
    tops.amp_open = bundle_amp_open;
    tops.amp_close = bundle_amp_close;
    tops.i2s_pins_set = bundle_i2s_pins_set;
    tops.amp_io.cookie = &b->td;
    tops.amp_io.read_reg16 = td_amp_read16;
    tops.amp_io.write_reg16 = td_amp_write16;
    tops.amp_io.set_reset = td_amp_set_reset;
    tops.amp_io.delay_us = td_amp_delay_us;

    hw.cp_log_len = 0u;
    assert(gaap_play_tone(&ops, &tops, st, &rep) == GAAP_OK);
    assert(rep.rc == GAAP_OK && rep.teardown_rc == GAAP_OK);
    /* ADSP MUST receive SMMU dsp_addr (0x1_1000_0000), NEVER raw 36-bit XNU DRAM PA! */
    assert(hw.peer_mapped_pa == UINT64_C(0x110000000));
    assert(hw.peer_mapped_size == GAAP_TONE_DMA_BYTES);
    assert(hw.peer_wr_bufs_seen == 75u && rep.bufs_completed == 75u);
    assert(rep.smmu_mapped == 1u && rep.smmu_cb == 68u && rep.smmu_restored == 1u &&
           (rep.smmu_fsr & GASM_FSR_FAULT_MASK) == 0u && rep.smmu_fsr == 0x400u &&
           rep.dma_pinned == 0u);
    assert(b->smmu.map_calls == 1u && b->smmu.unmap_calls == 1u && b->td.dma_frees == 1u);
    /* Strict teardown order: SHMEM_UNMAP -> smmu_unmap -> dma_free! */
    assert(b->saw_unmap_before_smmu == 1 && b->saw_smmu_before_dma_free == 1);
    assert(b->smmu.st.active == 0u && b->smmu.st.changed == 0u);
    /* Verify every Wave 12A per-stage checkpoint fired! */
    assert(hw_has_checkpoint(&hw, "tone_smmu_ok"));
    assert(hw_has_checkpoint(&hw, "tone_buf0_sent"));
    assert(hw_has_checkpoint(&hw, "tone_buf0_done"));
    assert(hw_has_checkpoint(&hw, "tone_stream_done"));
    assert(hw_has_checkpoint(&hw, "tone_amp_mute"));
    assert(hw_has_checkpoint(&hw, "tone_graph_stop"));
    assert(hw_has_checkpoint(&hw, "tone_graph_close"));
    assert(hw_has_checkpoint(&hw, "tone_prm_rel"));
    assert(hw_has_checkpoint(&hw, "tone_unmap"));
    assert(hw_has_checkpoint(&hw, "tone_smmu_restore"));
    assert(giulia_audio_adsp_format_tone_diag(&rep, line, sizeof(line)) > 50u);
    assert(strstr(line, "smmu=1 cb=68 fsr=0x400") != NULL);
    msmmu_destroy(&b->smmu);

    /* Case 2: Mismatched smmu_map without smmu_unmap rejected at gate! */
    tops.smmu_unmap = NULL;
    assert(gaap_play_tone(&ops, &tops, st, &rep) == GAAP_E_ARG);
    assert(rep.failed_step == GAAP_TONE_STEP_GATE);
    tops.smmu_unmap = bundle_smmu_unmap;

    /* Case 3: SHMEM_UNMAP drops response -> BOTH smmu_unmap AND dma_free MUST be skipped (pinned)! */
    td_init(&b->td);
    msmmu_init_ace5(&b->smmu);
    b->smmu.hw_ref = &hw;
    hw.peer_drop_unmap_rsp = 1;
    tops.duration_frames = 1920u;
    assert(gaap_play_tone(&ops, &tops, st, &rep) == GAAP_E_GPR_TIMEOUT);
    assert(rep.failed_step == GAAP_TONE_STEP_TEARDOWN && rep.shmem_mapped == 1u &&
           rep.shmem_unmapped == 0u && rep.smmu_mapped == 1u && rep.smmu_restored == 0u &&
           rep.dma_pinned == 1u && st->tone_dma_pinned == 1u);
    assert(b->smmu.map_calls == 1u && b->smmu.unmap_calls == 0u && b->td.dma_frees == 0u);
    {
        struct gasm_io io = msmmu_io(&b->smmu);
        assert(gasm_live(&io, &b->smmu.st) == 1); /* SMMU stays mapped while ADSP holds shmem! */
    }
    msmmu_destroy(&b->smmu);

    /* Case 4: SHMEM_UNMAP succeeds, but smmu_unmap fails/quarantines -> DMA stays pinned! */
    st->tone_dma_pinned = 0u;
    hw.peer_drop_unmap_rsp = 0;
    td_init(&b->td);
    msmmu_init_ace5(&b->smmu);
    b->smmu.hw_ref = &hw;
    b->smmu.fail_smmu_unmap_rc = 1;
    b->smmu.inject_fsr_on_unmap = 0x40000002u;
    b->smmu.inject_far_on_unmap = UINT64_C(0x110000000);
    assert(gaap_play_tone(&ops, &tops, st, &rep) == GAAP_E_DMA_ALLOC);
    assert(rep.failed_step == GAAP_TONE_STEP_TEARDOWN && rep.shmem_unmapped == 1u &&
           rep.smmu_restored == 0u && rep.smmu_fsr == 0x40000002u &&
           rep.dma_pinned == 1u && st->tone_dma_pinned == 1u);
    assert(b->smmu.unmap_calls == 1u && b->td.dma_frees == 0u);
    assert(giulia_audio_adsp_format_tone_diag(&rep, line, sizeof(line)) > 50u);
    assert(strstr(line, "smmu=1 cb=68 fsr=0x40000002") != NULL);
    msmmu_destroy(&b->smmu);

    free(b);
    free(st);
    hw_destroy(&hw);
}

/* ---------------- Wave 13C Chime, Converters, SPSC Ring, UABI & Bridge Tests ---------------- */
struct mock_uc_backend {
    void *ring_shm;
    uint32_t gain_pct;
    uint32_t ch_mask;
    unsigned started;
    unsigned stops;
    unsigned pushes;
};

static int muc_get_info(void *c, struct gast_uc_info_rsp *out)
{
    struct mock_uc_backend *u = (struct mock_uc_backend *)c;
    out->abi_version = GAST_ABI_VERSION;
    out->sample_rate = GAST_RING_SAMPLE_RATE;
    out->channels = GAST_RING_CHANNELS;
    out->bits_per_sample = GAST_RING_BITS;
    out->period_frames = GAST_RING_PERIOD_FRAMES;
    out->ring_frames = GAST_RING_FRAMES;
    out->ring_shm_bytes = GAST_RING_SHM_BYTES;
    out->max_gain_pct = GAST_MAX_GAIN_PCT;
    out->active_flags = GAST_FLAG_ADSP_RUNNING | GAST_FLAG_SPF_READY |
                        (u->started ? GAST_FLAG_STREAM_OPEN : 0u);
    out->gain_pct = u->gain_pct;
    out->channel_mask = u->ch_mask;
    return GAST_OK;
}

static int muc_start(void *c, uint32_t gain_pct, uint32_t ch_mask)
{
    struct mock_uc_backend *u = (struct mock_uc_backend *)c;
    u->started = 1u;
    u->gain_pct = gain_pct;
    u->ch_mask = ch_mask;
    return GAST_OK;
}

static int muc_stop(void *c)
{
    struct mock_uc_backend *u = (struct mock_uc_backend *)c;
    u->started = 0u;
    u->stops++;
    return GAST_OK;
}

static int muc_set_vol(void *c, uint32_t gain_pct, uint32_t ch_mask)
{
    struct mock_uc_backend *u = (struct mock_uc_backend *)c;
    u->gain_pct = gain_pct;
    u->ch_mask = ch_mask;
    return GAST_OK;
}

static int muc_push(void *c, const uint8_t *pcm, uint32_t frames, uint32_t format,
    struct gast_uc_push_rsp *out)
{
    struct mock_uc_backend *u = (struct mock_uc_backend *)c;
    uint8_t s16_tmp[960];
    const uint8_t *src = pcm;
    uint32_t written = 0u;
    if (format == GAST_PUSH_FMT_S32LE) {
        assert(frames <= 240u && gast_convert_s32le_to_s16le(pcm, s16_tmp, frames) == GAST_OK);
        src = s16_tmp;
    }
    int rc = gast_ring_write(u->ring_shm, GAST_RING_SHM_BYTES, src, frames, &written);
    u->pushes++;
    out->frames_written = written;
    out->frames_buffered = gast_ring_available(u->ring_shm, GAST_RING_SHM_BYTES);
    out->ring_free_frames = GAST_RING_FRAMES - out->frames_buffered;
    return rc;
}

static int muc_stats(void *c, struct gast_uc_stats_rsp *out)
{
    struct mock_uc_backend *u = (struct mock_uc_backend *)c;
    out->active_flags = u->started ? GAST_FLAG_STREAM_OPEN : 0u;
    out->gain_pct = u->gain_pct;
    out->channel_mask = u->ch_mask;
    out->frames_played = (uint64_t)u->pushes * 240ULL;
    return GAST_OK;
}

static void test_wave13c_chime_generator_converters_ring_and_uabi(void)
{
    /* 1. Stereo 3-note chime generator: C5(L) -> E5(R) -> C5+E5+G5(L+R), hard-clamped <= 8231 (-12 dBFS). */
    {
        struct gast_chime_gen cg;
        uint8_t period[GAST_RING_PERIOD_BYTES];
        uint32_t total = 0u;
        uint32_t seg_pl[3] = { 0u, 0u, 0u };
        uint32_t seg_pr[3] = { 0u, 0u, 0u };
        assert(gast_chime_init(&cg, 32767u) == GAST_OK);
        assert(cg.peak_amp == GAST_MAX_PEAK_ABS); /* Clamped from 32767 -> 8231 (-12 dBFS)! */
        for (unsigned b = 0u; b < 90u; b++) {
            uint32_t fw = 0u, pl = 0u, pr = 0u;
            unsigned seg = b / 30u;
            assert(gast_chime_render_s16le(&cg, period, sizeof(period), &fw, &pl, &pr) == GAST_OK);
            assert(fw == GAST_RING_PERIOD_FRAMES);
            if (b % 30u == 0u) {
                /* Click-free fade-in starts at exact 0 on frame 0 of each segment! */
                assert(gast_rd_s16le(period) == 0 && gast_rd_s16le(period + 2u) == 0);
            }
            if (pl > seg_pl[seg]) seg_pl[seg] = pl;
            if (pr > seg_pr[seg]) seg_pr[seg] = pr;
            total += fw;
        }
        assert(total == GAST_CHIME_TOTAL_FRAMES);
        /* Segment 0 (C5): LEFT ONLY */
        assert(seg_pl[0] >= 8000u && seg_pl[0] <= GAST_MAX_PEAK_ABS && seg_pr[0] == 0u);
        /* Segment 1 (E5): RIGHT ONLY */
        assert(seg_pl[1] == 0u && seg_pr[1] >= 8000u && seg_pr[1] <= GAST_MAX_PEAK_ABS);
        /* Segment 2 (C5+E5+G5 chord): SYNCHRONIZED STEREO L+R */
        assert(seg_pl[2] >= 5000u && seg_pl[2] <= GAST_MAX_PEAK_ABS && seg_pl[2] == seg_pr[2]);
    }

    /* 2. Perceptual Q15 gain curve, S16/S32/deinterleaved converters, and silence detector. */
    {
        uint8_t in16[16], out16[16], in32[16], lbuf[8], rbuf[8];
        uint32_t peak = 0u;
        assert(gast_volume_q15(0u) == 0u);
        assert(gast_volume_q15(30u) == GSPF_TONE_SAFE_MAX_PEAK);
        assert(gast_volume_q15(50u) == GAST_MAX_PEAK_ABS);
        assert(gast_volume_q15(100u) == GAST_MAX_PEAK_ABS);
        for (unsigned i = 0u; i < 4u; i++) {
            gspf_put16(in16 + i * 4u, (uint16_t)(int16_t)32767);
            gspf_put16(in16 + i * 4u + 2u, (uint16_t)(int16_t)(-32767));
        }
        assert(gast_convert_s16le_gain(in16, out16, 4u, 50u, GSPF_CH_MASK_STEREO,
                                       GAST_MAX_PEAK_ABS, &peak) == GAST_OK);
        assert(peak >= 8200u && peak <= GAST_MAX_PEAK_ABS && gast_pcm_is_silent(out16, 4u) == 0);
        assert(gast_convert_s16le_gain(in16, out16, 4u, 50u, GSPF_CH_MASK_LEFT,
                                       GAST_MAX_PEAK_ABS, &peak) == GAST_OK);
        assert(gast_rd_s16le(out16) > 8000 && gast_rd_s16le(out16 + 2u) == 0);
        assert(gast_convert_s16le_gain(in16, out16, 4u, 0u, GSPF_CH_MASK_STEREO,
                                       GAST_MAX_PEAK_ABS, &peak) == GAST_OK);
        assert(peak == 0u && gast_pcm_is_silent(out16, 4u) == 1);

        put32(in32 + 0u, 0x7fff0000u);
        put32(in32 + 4u, 0x80000000u);
        put32(in32 + 8u, 0x40000000u);
        put32(in32 + 12u, 0xc0000000u);
        assert(gast_convert_s32le_to_s16le(in32, out16, 2u) == GAST_OK);
        assert(gast_rd_s16le(out16 + 0u) == 32767 && gast_rd_s16le(out16 + 2u) == -32768);
        assert(gast_rd_s16le(out16 + 4u) == 16384 && gast_rd_s16le(out16 + 6u) == -16384);
        assert(gast_convert_s16le_to_deinterleaved_unpacked(out16, lbuf, rbuf, 2u) == GAST_OK);
        assert(gast_rd_s16le(lbuf + 0u) == 32767 && gast_rd_s16le(lbuf + 2u) == 16384);
        assert(gast_rd_s16le(rbuf + 0u) == -32768 && gast_rd_s16le(rbuf + 2u) == -16384);
    }

    /* 3. Lock-free 64 KiB SPSC ring buffer wrap-around, full overrun, and corrupt cursor guard. */
    {
        void *shm = calloc(1u, GAST_RING_SHM_BYTES);
        uint8_t *src = (uint8_t *)calloc(10000u, 4u);
        uint8_t *dst = (uint8_t *)calloc(10400u, 4u);
        uint32_t w = 0u, got = 0u;
        assert(shm && src && dst);
        for (uint32_t i = 0u; i < 10000u; i++) {
            gspf_put16(src + (size_t)i * 4u, (uint16_t)(i & 0xffffu));
            gspf_put16(src + (size_t)i * 4u + 2u, (uint16_t)((i ^ 0x55aau) & 0xffffu));
        }
        assert(gast_ring_init(shm, GAST_RING_SHM_BYTES) == GAST_OK);
        assert(gast_ring_write(shm, GAST_RING_SHM_BYTES, src, 10000u, &w) == GAST_OK && w == 10000u);
        assert(gast_ring_available(shm, GAST_RING_SHM_BYTES) == 10000u);
        /* Read 9600 frames (10 x 960), then write 10000 more (wraps past 14400!). */
        assert(gast_ring_read_period(shm, GAST_RING_SHM_BYTES, dst, 9600u, &got) == GAST_OK && got == 9600u);
        assert(memcmp(dst, src, 9600u * 4u) == 0);
        assert(gast_ring_write(shm, GAST_RING_SHM_BYTES, src, 10000u, &w) == GAST_OK && w == 10000u);
        assert(gast_ring_available(shm, GAST_RING_SHM_BYTES) == 10400u);
        assert(gast_ring_read_period(shm, GAST_RING_SHM_BYTES, dst, 10400u, &got) == GAST_OK && got == 10400u);
        assert(memcmp(dst, src + 9600u * 4u, 400u * 4u) == 0);
        assert(memcmp(dst + 400u * 4u, src, 10000u * 4u) == 0);
        /* Fill completely and confirm GAST_E_FULL + overrun count. */
        assert(gast_ring_write(shm, GAST_RING_SHM_BYTES, src, 10000u, &w) == GAST_OK && w == 10000u);
        assert(gast_ring_write(shm, GAST_RING_SHM_BYTES, src, 10000u, &w) == GAST_OK && w == 4400u);
        assert(gast_ring_write(shm, GAST_RING_SHM_BYTES, src, 100u, &w) == GAST_E_FULL && w == 0u);
        assert(((struct gast_ring_hdr *)shm)->overruns == 2ULL);
        /* Corrupt producer write_frame -> defensive GAST_E_FAULT + zeroed output! */
        ((struct gast_ring_hdr *)shm)->write_frame = UINT64_C(0x1000000);
        assert(gast_ring_read_period(shm, GAST_RING_SHM_BYTES, dst, 960u, &got) == GAST_E_FAULT);
        assert(got == 0u && gast_pcm_is_silent(dst, 960u) == 1);
        free(dst);
        free(src);
        free(shm);
    }

    /* 4. GiuliaAudioUserClient UABI dispatcher validation & selector coverage. */
    {
        void *shm = calloc(1u, GAST_RING_SHM_BYTES);
        struct mock_uc_backend ub;
        struct gast_uc_ops uops;
        struct gast_uc_info_rsp info;
        struct gast_uc_start_req sreq;
        struct gast_uc_volume_req vreq;
        struct gast_uc_push_req *preq = (struct gast_uc_push_req *)calloc(1u, sizeof(*preq));
        struct gast_uc_push_rsp prsp;
        struct gast_uc_stats_rsp stats;
        size_t out_len = 0u;
        assert(shm && preq && gast_ring_init(shm, GAST_RING_SHM_BYTES) == GAST_OK);
        memset(&ub, 0, sizeof(ub));
        ub.ring_shm = shm;
        ub.gain_pct = 50u;
        ub.ch_mask = GSPF_CH_MASK_STEREO;
        uops.cookie = &ub;
        uops.get_info = muc_get_info;
        uops.stream_start = muc_start;
        uops.stream_stop = muc_stop;
        uops.set_volume = muc_set_vol;
        uops.push_pcm = muc_push;
        uops.get_stats = muc_stats;

        assert(gast_uc_dispatch(&uops, GAST_SEL_GET_INFO, NULL, 0u, &info, sizeof(info), &out_len) == GAST_OK);
        assert(out_len == sizeof(info) && info.abi_version == GAST_ABI_VERSION &&
               info.max_gain_pct == GAST_MAX_GAIN_PCT && info.ring_frames == GAST_RING_FRAMES);

        memset(&sreq, 0, sizeof(sreq));
        sreq.gain_pct = 51u; /* Exceeds 50% hard cap -> rejected! */
        sreq.channel_mask = GSPF_CH_MASK_STEREO;
        assert(gast_uc_dispatch(&uops, GAST_SEL_STREAM_START, &sreq, sizeof(sreq), NULL, 0u, &out_len) == GAST_E_GAIN_CAP);
        sreq.gain_pct = 45u;
        assert(gast_uc_dispatch(&uops, GAST_SEL_STREAM_START, &sreq, sizeof(sreq), NULL, 0u, &out_len) == GAST_OK);
        assert(ub.started == 1u && ub.gain_pct == 45u);

        memset(&vreq, 0, sizeof(vreq));
        vreq.gain_pct = 30u;
        vreq.channel_mask = GSPF_CH_MASK_LEFT;
        assert(gast_uc_dispatch(&uops, GAST_SEL_SET_VOLUME, &vreq, sizeof(vreq), NULL, 0u, &out_len) == GAST_OK);
        assert(ub.gain_pct == 30u && ub.ch_mask == GSPF_CH_MASK_LEFT);

        preq->frames = 240u;
        preq->format = GAST_PUSH_FMT_S32LE;
        assert(gast_uc_dispatch(&uops, GAST_SEL_PUSH_PCM, preq, sizeof(*preq), &prsp, sizeof(prsp), &out_len) == GAST_OK);
        assert(out_len == sizeof(prsp) && prsp.frames_written == 240u && prsp.frames_buffered == 240u);
        preq->frames = 241u; /* 241 * 8 = 1928 > 1920 -> rejected! */
        assert(gast_uc_dispatch(&uops, GAST_SEL_PUSH_PCM, preq, sizeof(*preq), &prsp, sizeof(prsp), &out_len) == GAST_E_INVAL);

        assert(gast_uc_dispatch(&uops, GAST_SEL_GET_STATS, NULL, 0u, &stats, sizeof(stats), &out_len) == GAST_OK);
        assert(out_len == sizeof(stats) && stats.frames_played == 240ULL);
        assert(gast_uc_dispatch(&uops, GAST_SEL_STREAM_STOP, NULL, 0u, NULL, 0u, &out_len) == GAST_OK);
        assert(ub.started == 0u && ub.stops == 1u);
        assert(gast_uc_dispatch(&uops, 99u, NULL, 0u, NULL, 0u, &out_len) == GAST_E_UNSUP);

        free(preq);
        free(shm);
    }
}

static void test_wave13c_live_chime_and_persistent_bridge_automute_and_pin_safety(void)
{
    struct mock_adsp_hw hw;
    struct mock_tone_smmu_bundle *b =
        (struct mock_tone_smmu_bundle *)calloc(1u, sizeof(*b));
    struct gaap_stream_session *sess =
        (struct gaap_stream_session *)calloc(1u, sizeof(*sess));
    struct gaap_ops ops;
    struct gaap_tone_ops tops;
    struct gaap_config cfg;
    struct gaap_memmap mm = valid_ace5_memmap();
    struct gaap_tone_report rep;
    struct gaap_state *st = (struct gaap_state *)calloc(1u, sizeof(*st));
    char line[384];
    assert(b && sess && st);

    hw_init(&hw);
    hw.emulate_glink_spf = 0;
    hw.peer_mode_ace5_gpr = 1;
    hw.emulate_smp2p_stop_ack = 1;
    ops = hw_ops(&hw);
    gaap_default_config(&cfg);
    cfg.debug_enabled = 1u;
    cfg.adsp_opt_in = 1u;
    cfg.ready_timeout_ms = 50u;
    cfg.glink_timeout_ms = 200u;
    assert(gaap_start(&ops, &cfg, &mm, test_pack, sizeof(test_pack), st) == GAAP_OK);

    /* Case 1: Full 1.8 s audible stereo chime (`audio.adsp.chime`) over mock apps_smmu! */
    td_init(&b->td);
    msmmu_init_ace5(&b->smmu);
    b->custom_dma_pa = UINT64_C(0xa0d030000);
    b->smmu.td_ref = &b->td;
    b->smmu.hw_ref = &hw;
    b->saw_unmap_before_smmu = 0;
    b->saw_smmu_before_dma_free = 0;
    memset(&tops, 0, sizeof(tops));
    tops.cookie = b;
    tops.dma_alloc = bundle_dma_alloc;
    tops.dma_free = bundle_dma_free;
    tops.dma_clean = bundle_dma_clean;
    tops.smmu_map = bundle_smmu_map;
    tops.smmu_unmap = bundle_smmu_unmap;
    tops.amp_open = bundle_amp_open;
    tops.amp_close = bundle_amp_close;
    tops.i2s_pins_set = bundle_i2s_pins_set;
    tops.amp_io.cookie = &b->td;
    tops.amp_io.read_reg16 = td_amp_read16;
    tops.amp_io.write_reg16 = td_amp_write16;
    tops.amp_io.set_reset = td_amp_set_reset;
    tops.amp_io.delay_us = td_amp_delay_us;
    tops.amp_gain_pct = GAST_CHIME_GAIN_PCT;
    tops.peak_amp = (uint16_t)GAST_MAX_PEAK_ABS;

    hw.cp_log_len = 0u;
    hw.peer_wr_bufs_seen = 0u;
    assert(gaap_play_chime(&ops, &tops, st, sess, &rep) == GAAP_OK);
    assert(rep.rc == GAAP_OK && rep.teardown_rc == GAAP_OK);
    assert(rep.frames_rendered == GAST_CHIME_TOTAL_FRAMES &&
           rep.bufs_submitted == 90u && rep.bufs_completed == 90u &&
           hw.peer_wr_bufs_seen == 90u);
    assert(rep.peak_abs >= 8000u && rep.peak_abs <= GAST_MAX_PEAK_ABS);
    assert(rep.amp_gain_pct == 50u && rep.amp_enabled == 1u && rep.amp_muted == 1u &&
           rep.amp_hard_reset_mask == 0u && rep.smmu_mapped == 1u && rep.smmu_cb == 68u &&
           rep.smmu_restored == 1u && rep.dma_pinned == 0u);
    assert(hw.peer_mapped_pa == UINT64_C(0x110000000));
    assert(b->saw_unmap_before_smmu == 1 && b->saw_smmu_before_dma_free == 1);
    assert(b->td.amp_regs[0][GSPF_AMP_REG_BOOST_VOLT] == 0x0020u &&
           b->td.amp_regs[1][GSPF_AMP_REG_BOOST_VOLT] == 0x0020u);
    assert((b->td.amp_regs[0][GSPF_AMP_REG_SYS_CTRL] & 1u) == 0u &&
           (b->td.amp_regs[1][GSPF_AMP_REG_SYS_CTRL] & 1u) == 0u);
    assert(hw_has_checkpoint(&hw, "stream_amp_l_regs"));
    assert(hw_has_checkpoint(&hw, "stream_amp_r_regs"));
    assert(giulia_audio_adsp_format_chime(&rep, line, sizeof(line)) > 60u);
    assert(strstr(line, "GIULIA AUDIO ADSP CHIME: rc=0 step=0 notes=C5L,E5R,CEG5LR frames=86400 bufs=90/90") != NULL);
    assert(strstr(line, "gain=50%") != NULL);
    msmmu_destroy(&b->smmu);

    /* Case 2: Persistent live bridge (`gaap_stream_open/pump/set_volume/close`):
     *   - Starts safely muted in standby (amp_unmuted == 0).
     *   - Auto-unmutes when real PCM arrives from SPSC ring.
     *   - Auto-mutes SIA9177 after exact 500 ms (25 x 20 ms) of continuous silence!
     *   - Re-unmutes when audio resumes; mutes immediately on gain=0%; clean teardown! */
    {
        void *shm = calloc(1u, GAST_RING_SHM_BYTES);
        uint8_t loud[GAST_RING_PERIOD_BYTES];
        uint32_t w = 0u, got = 0u;
        assert(shm && gast_ring_init(shm, GAST_RING_SHM_BYTES) == GAST_OK);
        for (unsigned i = 0u; i < GAST_RING_PERIOD_FRAMES; i++) {
            int16_t s = (i & 1u) ? 30000 : -30000;
            gspf_put16(loud + (size_t)i * 4u, (uint16_t)s);
            gspf_put16(loud + (size_t)i * 4u + 2u, (uint16_t)s);
        }
        td_init(&b->td);
        msmmu_init_ace5(&b->smmu);
        b->smmu.hw_ref = &hw;
        b->saw_unmap_before_smmu = 0;
        b->saw_smmu_before_dma_free = 0;
        hw.cp_log_len = 0u;
        hw.peer_wr_bufs_seen = 0u;

        assert(gaap_stream_open(&ops, &tops, st, 50u, GSPF_CH_MASK_STEREO, sess) == GAAP_OK);
        assert(sess->open == 1u && sess->amp_unmuted == 0u && sess->silence_ms == 500u);
        /* Idle silence while parked muted -> 0 frames submitted, stays muted. */
        for (unsigned k = 0u; k < 3u; k++) {
            assert(gaap_stream_pump_period(&ops, &tops, st, sess, NULL, 0u, 0, 1, 0) == GAAP_OK);
        }
        assert(sess->amp_unmuted == 0u && sess->frames_played == 0ULL);

        /* Push 5 loud periods into SPSC ring -> auto-unmute + scaled <= 8231 (-12 dBFS)!
         * First 4 fill all 4 DMA slots; ticking delay_ms lets mock ADSP complete them for #5. */
        for (unsigned k = 0u; k < 5u; k++) {
            assert(gast_ring_write(shm, GAST_RING_SHM_BYTES, loud, GAST_RING_PERIOD_FRAMES, &w) == GAST_OK);
            assert(gast_ring_read_period(shm, GAST_RING_SHM_BYTES, sess->stage_pcm,
                                         GAST_RING_PERIOD_FRAMES, &got) == GAST_OK && got == 960u);
            if (k == 4u) {
                /* All 4 slots still in-flight before mock peer ticks -> backpressure GAAP_E_STATE! */
                assert(gaap_stream_free_slots(sess) == 0u);
                assert(gaap_stream_pump_period(&ops, &tops, st, sess, sess->stage_pcm,
                                               got, 1, 1, 0) == GAAP_E_STATE);
                assert(ops.delay_ms(ops.cookie, 1u) == 0);
            }
            assert(gaap_stream_pump_period(&ops, &tops, st, sess, sess->stage_pcm,
                                           got, 1, 1, 0) == GAAP_OK);
        }
        assert(sess->amp_unmuted == 1u && sess->frames_played == 4800ULL &&
               sess->peak_abs > 7000u && sess->peak_abs <= GAST_MAX_PEAK_ABS);
        assert(hw_has_checkpoint(&hw, "stream_unmute"));

        /* 24 x 20 ms = 480 ms silence -> still unmuted (grace tail). */
        for (unsigned k = 0u; k < 24u; k++) {
            assert(ops.delay_ms(ops.cookie, 1u) == 0);
            assert(gaap_stream_pump_period(&ops, &tops, st, sess, NULL, 0u, 0, 1, 0) == GAAP_OK);
        }
        assert(sess->amp_unmuted == 1u && sess->silence_ms == 480u);
        /* 25th x 20 ms = 500 ms silence -> AUTO-MUTE BOTH SIA9177 AMPS! */
        assert(ops.delay_ms(ops.cookie, 1u) == 0);
        assert(gaap_stream_pump_period(&ops, &tops, st, sess, NULL, 0u, 0, 1, 0) == GAAP_OK);
        assert(sess->amp_unmuted == 0u && sess->silence_ms == 500u);
        assert(hw_has_checkpoint(&hw, "stream_automute"));
        assert((b->td.amp_regs[0][GSPF_AMP_REG_SYS_CTRL] & 1u) == 0u &&
               (b->td.amp_regs[1][GSPF_AMP_REG_SYS_CTRL] & 1u) == 0u);

        /* Resume audio -> auto-unmutes cleanly; set_volume(0%) -> immediate mute! */
        assert(ops.delay_ms(ops.cookie, 1u) == 0);
        assert(gaap_stream_pump_period(&ops, &tops, st, sess, loud, GAST_RING_PERIOD_FRAMES,
                                       1, 1, 0) == GAAP_OK);
        assert(sess->amp_unmuted == 1u);
        assert(gaap_stream_set_volume(&ops, &tops, sess, 0u, GSPF_CH_MASK_STEREO) == GAAP_OK);
        assert(sess->amp_unmuted == 0u);

        assert(gaap_stream_close(&ops, &tops, st, sess) == GAAP_OK);
        assert(sess->open == 0u && st->tone_active == 0u && sess->dma_pinned == 0u);
        assert(b->saw_unmap_before_smmu == 1 && b->saw_smmu_before_dma_free == 1);
        msmmu_destroy(&b->smmu);
        free(shm);
    }

    /* Case 3: Bridge close pin-safety if SHMEM_UNMAP drops response -> BOTH SMMU & DMA stay pinned! */
    td_init(&b->td);
    msmmu_init_ace5(&b->smmu);
    b->smmu.hw_ref = &hw;
    hw.peer_drop_unmap_rsp = 1;
    assert(gaap_stream_open(&ops, &tops, st, 40u, GSPF_CH_MASK_STEREO, sess) == GAAP_OK);
    assert(gaap_stream_close(&ops, &tops, st, sess) == GAAP_E_GPR_TIMEOUT);
    assert(sess->shmem_unmapped == 0u && sess->smmu_restored == 0u &&
           sess->dma_pinned == 1u && st->tone_dma_pinned == 1u);
    assert(b->smmu.unmap_calls == 0u && b->td.dma_frees == 0u);
    {
        struct gasm_io io = msmmu_io(&b->smmu);
        assert(gasm_live(&io, &b->smmu.st) == 1);
    }
    msmmu_destroy(&b->smmu);

    free(sess);
    free(b);
    free(st);
    hw_destroy(&hw);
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
    test_pas_shutdown_100_interrupted_resumes_and_smp2p_stop_ack();
    test_ace5_20_intents_spf_retry_and_full_1500ms_tone_playback();
    test_tone_error_paths_mandatory_mute_hard_reset_and_dma_pin();
    test_spf_unanswered_inflight_retry_and_fresh_followup();
    test_wave11d_extended_gpr_evt_accepted_and_unmatched_diag();
    test_wave12a_apps_smmu_mapper_and_fault_injection();
    test_wave12a_tone_end_to_end_with_apps_smmu_and_pin_safety();
    test_wave13c_chime_generator_converters_ring_and_uabi();
    test_wave13c_live_chime_and_persistent_bridge_automute_and_pin_safety();
    puts("SM8650 ADSP PAS 36+1, 4096-resume shutdown, SMP2P stop-ack, 20-intent GLINK/SPF, apps_smmu, tone/chime, and UABI stream bridge checks passed");
    return 0;
}
