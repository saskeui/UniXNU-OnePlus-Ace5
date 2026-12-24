/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host C11 / C++14 ASan+UBSan test suite for SM8650 Titan 880 Camera ICP v2.1
 * PAS 33 cold-boot loader, Camera HFI queue/handshake engine, and Ace 5
 * 4-camera board table (`IMX906 + OIS`, `IMX355`, `OV02B`, `IMX480`).
 *
 * Optionally accepts a real GCFWPK1 pack path via argv[1] to verify exact
 * Ace 5 `CAMERA_ICP.mbn` parsing, ordered BSS-container + TCM overlay copy,
 * <=2 MiB chunk splitting (4 MiB PH[14] BSS), and PAS 33 / HFI lifecycle.
 */
#define GICP_HOST_TEST 1

#include "../ios16/camera/giulia_camera_icp_pas.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
        ++g_failures; \
    } \
} while (0)

/* ==========================================================================
 * Synthetic GCFWPK1 Pack Builder (mirrors CAMERA_ICP.mbn including PT_NULL
 * marker, BSS container overlaid by TCM file segment, and 4 MiB BSS).
 * ========================================================================== */

static uint8_t *build_synthetic_camera_pack(size_t *out_len, uint8_t out_pack_sha[32])
{
    /* PH[0]: ELF header + 7 phdrs (52 + 7*32 = 276 B)
     * PH[1]: PT_LOAD code at 0x00000000 (file=4096, mem=4096)
     * PH[2]: PT_NULL empty relocatable marker (file=0, mem=0)
     * PH[3]: PT_LOAD BSS container at 0x001f0000 (file=0, mem=32768)
     * PH[4]: PT_LOAD 4 MiB BSS at 0x00200000 (file=0, mem=0x400000 -> 2x2 MiB chunks)
     * PH[5]: PT_LOAD TCM overlay inside PH[3] at 0x001f0040 (file=4096, mem=4096)
     * PH[6]: QCOM hash segment (type=0, flags=0x02000000, size=256)
     * MDT = 276 + 256 = 532 B at off 4096 (padded to 4096 -> cursor 8192)
     * Seg0 payload = 4096 B at off 8192
     * Seg3 payload (PH[5] TCM) = 4096 B at off 12288
     * Total pack = 16384 B (4 pages)
     */
    const uint32_t phnum = 7u;
    const uint32_t elf_hdr_bytes = 52u + phnum * 32u;
    const uint32_t hash_bytes = 256u;
    const uint32_t mdt_bytes = elf_hdr_bytes + hash_bytes;
    const uint32_t raw_span = UINT32_C(0x00600000);
    const size_t total = 16384u;
    uint8_t *pack;
    uint8_t *mdt;
    uint8_t *ph;
    uint8_t *sr;
    size_t i;

    pack = (uint8_t *)calloc(1u, total);
    if (!pack) {
        return NULL;
    }

    mdt = pack + 4096u;
    mdt[0] = 0x7fu; mdt[1] = 'E'; mdt[2] = 'L'; mdt[3] = 'F';
    mdt[4] = 1u; mdt[5] = 1u; mdt[6] = 1u;
    mdt[16] = 2u; mdt[17] = 0u;
    mdt[18] = (uint8_t)GICP_ELF_MACHINE_XTENSA; mdt[19] = 0u;
    gicp_wr32(mdt + 20, 1u);
    gicp_wr32(mdt + 24, 0u);
    gicp_wr32(mdt + 28, 52u);
    mdt[40] = 52u; mdt[42] = 32u; mdt[44] = (uint8_t)phnum;

    /* PH[0]: header descriptor */
    ph = mdt + 52u;
    gicp_wr32(ph + 16, elf_hdr_bytes);
    gicp_wr32(ph + 24, UINT32_C(0x07000000));

    /* PH[1]: code */
    ph = mdt + 52u + 1u * 32u;
    gicp_wr32(ph + 0, 1u); gicp_wr32(ph + 4, 0x1000u);
    gicp_wr32(ph + 8, 0u); gicp_wr32(ph + 12, 0u);
    gicp_wr32(ph + 16, 4096u); gicp_wr32(ph + 20, 4096u);
    gicp_wr32(ph + 24, GICP_PF_QCOM_RELOCATABLE | 5u); gicp_wr32(ph + 28, 1u);

    /* PH[2]: zero-sized PT_NULL marker */
    ph = mdt + 52u + 2u * 32u;
    gicp_wr32(ph + 0, 0u);
    gicp_wr32(ph + 24, GICP_PF_QCOM_RELOCATABLE); gicp_wr32(ph + 28, 4u);

    /* PH[3]: BSS TCM container [0x1f0000..0x1f8000) */
    ph = mdt + 52u + 3u * 32u;
    gicp_wr32(ph + 0, 1u);
    gicp_wr32(ph + 8, UINT32_C(0x1f0000)); gicp_wr32(ph + 12, UINT32_C(0x1f0000));
    gicp_wr32(ph + 16, 0u); gicp_wr32(ph + 20, 32768u);
    gicp_wr32(ph + 24, GICP_PF_QCOM_RELOCATABLE | 6u); gicp_wr32(ph + 28, 1u);

    /* PH[4]: 4 MiB BSS [0x200000..0x600000) */
    ph = mdt + 52u + 4u * 32u;
    gicp_wr32(ph + 0, 1u);
    gicp_wr32(ph + 8, UINT32_C(0x200000)); gicp_wr32(ph + 12, UINT32_C(0x200000));
    gicp_wr32(ph + 16, 0u); gicp_wr32(ph + 20, UINT32_C(0x400000));
    gicp_wr32(ph + 24, GICP_PF_QCOM_RELOCATABLE | 6u); gicp_wr32(ph + 28, 1u);

    /* PH[5]: TCM file overlay inside PH[3] at [0x1f0040..0x1f1040) */
    ph = mdt + 52u + 5u * 32u;
    gicp_wr32(ph + 0, 1u); gicp_wr32(ph + 4, 0x2000u);
    gicp_wr32(ph + 8, UINT32_C(0x04400000)); gicp_wr32(ph + 12, UINT32_C(0x1f0040));
    gicp_wr32(ph + 16, 4096u); gicp_wr32(ph + 20, 4096u);
    gicp_wr32(ph + 24, GICP_PF_QCOM_RELOCATABLE | 5u); gicp_wr32(ph + 28, 1u);

    /* PH[6]: QCOM hash segment */
    ph = mdt + 52u + 6u * 32u;
    gicp_wr32(ph + 0, 0u); gicp_wr32(ph + 4, 0x5000u);
    gicp_wr32(ph + 16, hash_bytes); gicp_wr32(ph + 20, hash_bytes);
    gicp_wr32(ph + 24, GICP_PF_QCOM_HASH); gicp_wr32(ph + 28, 4096u);

    for (i = 0u; i < hash_bytes; ++i) {
        mdt[elf_hdr_bytes + i] = (uint8_t)(0x55u ^ (i & 0xffu));
    }
    for (i = 0u; i < 4096u; ++i) {
        pack[8192u + i] = (uint8_t)((i * 5u + 1u) & 0xffu);
        pack[12288u + i] = (uint8_t)((i * 11u + 7u) & 0xffu);
    }

    memcpy(pack, "GCFWPK1", 8u);
    gicp_wr32(pack + 8, (uint32_t)total);
    gicp_wr32(pack + 12, GICP_PACK_FORMAT_VERSION);
    gicp_wr32(pack + 16, GICP_PACK_FLAG_RELOCATABLE | GICP_PACK_FLAG_HAS_BSS_OVERLAY);
    gicp_wr32(pack + 20, GICP_PAS_ID);
    gicp_wr64(pack + 24, GICP_CARVEOUT_PHYS);
    gicp_wr32(pack + 32, GICP_CARVEOUT_BYTES);
    gicp_wr32(pack + 36, GICP_ELF_MACHINE_XTENSA);
    gicp_wr32(pack + 40, 0u);
    gicp_wr32(pack + 44, 0u);
    gicp_wr32(pack + 48, raw_span);
    gicp_wr32(pack + 52, raw_span);
    gicp_wr32(pack + 56, 4096u);
    gicp_wr32(pack + 60, mdt_bytes);
    gicp_wr32(pack + 64, GICP_PACK_SEG_TABLE_OFF);
    gicp_wr32(pack + 68, 4u);
    gicp_wr32(pack + 72, phnum);
    gicp_wr32(pack + 76, UINT32_C(65536));
    memset(pack + 80, 0x33, 32u);

    /* 4 nonempty segment descriptors */
    sr = pack + GICP_PACK_SEG_TABLE_OFF + 0u * 32u;
    gicp_wr32(sr + 0, 1u); gicp_wr32(sr + 4, 0u); gicp_wr32(sr + 8, 4096u);
    gicp_wr32(sr + 12, 4096u); gicp_wr32(sr + 16, 8192u); gicp_wr32(sr + 20, 0u);
    gicp_wr32(sr + 24, GICP_PF_QCOM_RELOCATABLE | 5u);

    sr = pack + GICP_PACK_SEG_TABLE_OFF + 1u * 32u;
    gicp_wr32(sr + 0, 3u); gicp_wr32(sr + 4, UINT32_C(0x1f0000)); gicp_wr32(sr + 8, 32768u);
    gicp_wr32(sr + 12, 0u); gicp_wr32(sr + 16, 0u); gicp_wr32(sr + 20, UINT32_C(0x1f0000));
    gicp_wr32(sr + 24, GICP_PF_QCOM_RELOCATABLE | 6u);

    sr = pack + GICP_PACK_SEG_TABLE_OFF + 2u * 32u;
    gicp_wr32(sr + 0, 4u); gicp_wr32(sr + 4, UINT32_C(0x200000)); gicp_wr32(sr + 8, UINT32_C(0x400000));
    gicp_wr32(sr + 12, 0u); gicp_wr32(sr + 16, 0u); gicp_wr32(sr + 20, UINT32_C(0x200000));
    gicp_wr32(sr + 24, GICP_PF_QCOM_RELOCATABLE | 6u);

    sr = pack + GICP_PACK_SEG_TABLE_OFF + 3u * 32u;
    gicp_wr32(sr + 0, 5u); gicp_wr32(sr + 4, UINT32_C(0x1f0040)); gicp_wr32(sr + 8, 4096u);
    gicp_wr32(sr + 12, 4096u); gicp_wr32(sr + 16, 12288u); gicp_wr32(sr + 20, UINT32_C(0x1f0040));
    gicp_wr32(sr + 24, GICP_PF_QCOM_RELOCATABLE | 5u);

    gwh_sha256(pack + 4096u, total - 4096u, pack + 112);
    gicp_sha256_two_slices(pack, 144u, pack + 176, 4096u - 176u, pack + 144);
    if (out_pack_sha) {
        gwh_sha256(pack, total, out_pack_sha);
    }
    *out_len = total;
    return pack;
}

/* ==========================================================================
 * Mock SM8650 TrustZone + Titan 880 Camera ICP v2.1 Simulator
 * ========================================================================== */

struct mock_icp {
    uint64_t mdt_pa_to_return;
    uint8_t *carveout_mem;
    struct gicp_hfi_ring *ring;

    int auth_allow;
    int hw_prepare_calls;
    int hw_release_calls;
    int mdt_alloc_calls;
    int mdt_free_calls;

    int inject_scm_intr_once;
    int inject_scm_busy_once;
    int fail_auth_reset;
    int fail_shutdown;
    int fail_wc_chunk_at;
    int fail_hfi_init_resp;
    int fail_hfi_wdt_bite;
    int fail_sys_init_err;

    int wc_calls;
    int cache_calls;
    uint32_t expected_mem_setup_bytes;
    uint32_t last_cmd_type;
    uint32_t last_ubwc_bps_fetch;
    uint32_t last_ubwc_bps_write;
    uint32_t doorbell_count;
    int init_polls;

    uint32_t reg_fw_ver;
    uint32_t reg_init_req;
    uint32_t reg_init_resp;
    uint32_t reg_qtbl_ptr;
    uint32_t reg_sfr_ptr;
    uint32_t reg_irq_mask;
    uint32_t reg_irq_status;
    uint32_t reg_irq_clear;
    uint32_t pad_end;
};

static void mock_icp_init(struct mock_icp *hw, uint8_t *carveout, struct gicp_hfi_ring *ring,
                          uint32_t expected_load_bytes)
{
    memset(hw, 0, sizeof(*hw));
    hw->auth_allow = 1;
    hw->mdt_pa_to_return = UINT64_C(0xc0020000);
    hw->carveout_mem = carveout;
    hw->ring = ring;
    hw->expected_mem_setup_bytes = expected_load_bytes;
    hw->reg_fw_ver = UINT32_C(0x02010500);
}

static int mock_authorize(void *cookie, uint32_t op_tag)
{
    struct mock_icp *hw = (struct mock_icp *)cookie;
    (void)op_tag;
    return hw->auth_allow;
}

static int mock_prepare_hw(void *cookie)
{
    struct mock_icp *hw = (struct mock_icp *)cookie;
    ++hw->hw_prepare_calls;
    return 0;
}

static void mock_release_hw(void *cookie)
{
    struct mock_icp *hw = (struct mock_icp *)cookie;
    ++hw->hw_release_calls;
}

static int mock_delay_us(void *cookie, uint32_t usec)
{
    (void)cookie;
    (void)usec;
    return 0;
}

static int mock_mdt_alloc(void *cookie, const uint8_t *mdt, size_t mdt_bytes, uint64_t *out_pa)
{
    struct mock_icp *hw = (struct mock_icp *)cookie;
    (void)mdt;
    (void)mdt_bytes;
    ++hw->mdt_alloc_calls;
    *out_pa = hw->mdt_pa_to_return;
    return 0;
}

static void mock_mdt_free(void *cookie)
{
    struct mock_icp *hw = (struct mock_icp *)cookie;
    ++hw->mdt_free_calls;
}

static int mock_wc_write_chunk(void *cookie, uint64_t phys_addr, const uint8_t *src, size_t bytes)
{
    struct mock_icp *hw = (struct mock_icp *)cookie;
    uint64_t off;

    ++hw->wc_calls;
    if (hw->fail_wc_chunk_at > 0 && hw->wc_calls == hw->fail_wc_chunk_at) {
        return -5;
    }
    if (bytes > GICP_MAX_COPY_CHUNK_BYTES) {
        return -22;
    }
    if (phys_addr < GICP_CARVEOUT_PHYS
        || phys_addr + bytes > GICP_CARVEOUT_PHYS + GICP_CARVEOUT_BYTES) {
        return -14;
    }
    if (hw->carveout_mem) {
        off = phys_addr - GICP_CARVEOUT_PHYS;
        if (src) {
            memcpy(hw->carveout_mem + off, src, bytes);
        } else {
            memset(hw->carveout_mem + off, 0, bytes);
        }
    }
    return 0;
}

static int mock_cache_clean(void *cookie, uint64_t phys_addr, const void *va, size_t bytes)
{
    struct mock_icp *hw = (struct mock_icp *)cookie;
    (void)phys_addr;
    (void)va;
    (void)bytes;
    ++hw->cache_calls;
    return 0;
}

static int mock_scm_call(void *cookie, struct ggs_regs *r)
{
    struct mock_icp *hw = (struct mock_icp *)cookie;
    uint32_t fn = (uint32_t)r->x[0];
    uint64_t arg_info = r->x[1];

    if (hw->inject_scm_intr_once && fn == (GICP_SMC_PAS_BASE | GICP_PAS_CMD_INIT_IMAGE)) {
        hw->inject_scm_intr_once = 0;
        r->x[0] = 1u;
        r->x[6] = UINT64_C(0x12345678);
        return 0;
    }
    if (fn == 1u && r->x[6] == UINT64_C(0x12345678)) {
        r->x[0] = 0u;
        r->x[1] = 0u;
        return 0;
    }
    if (hw->inject_scm_busy_once && fn == (GICP_SMC_PAS_BASE | GICP_PAS_CMD_MEM_SETUP)) {
        hw->inject_scm_busy_once = 0;
        r->x[0] = (uint64_t)(int64_t)-12;
        return 0;
    }

    r->x[0] = 0u;
    r->x[1] = 0u;
    if (fn == GICP_SMC_INFO_AVAIL_FAST || fn == GICP_SMC_INFO_AVAIL_STD) {
        r->x[1] = 1u;
    } else if (fn == (GICP_SMC_PAS_BASE | GICP_PAS_CMD_IS_SUPPORTED)) {
        r->x[1] = (r->x[2] == GICP_PAS_ID) ? 1u : 0u;
    } else if (fn == (GICP_SMC_PAS_BASE | GICP_PAS_CMD_INIT_IMAGE)) {
        r->x[1] = (arg_info != GICP_SCM_INFO_INIT_IMAGE || r->x[2] != GICP_PAS_ID) ? 1u : 0u;
    } else if (fn == (GICP_SMC_PAS_BASE | GICP_PAS_CMD_MEM_SETUP)) {
        r->x[1] = (arg_info != GICP_SCM_INFO_MEM_SETUP
                   || r->x[2] != GICP_PAS_ID
                   || r->x[3] != GICP_CARVEOUT_PHYS
                   || r->x[4] != hw->expected_mem_setup_bytes) ? 1u : 0u;
    } else if (fn == (GICP_SMC_PAS_BASE | GICP_PAS_CMD_AUTH_AND_RESET)) {
        r->x[1] = (hw->fail_auth_reset || r->x[2] != GICP_PAS_ID) ? 1u : 0u;
    } else if (fn == (GICP_SMC_PAS_BASE | GICP_PAS_CMD_SHUTDOWN)) {
        r->x[1] = (hw->fail_shutdown || r->x[2] != GICP_PAS_ID) ? 1u : 0u;
    }
    return 0;
}

static void mock_icp_push_msg(struct mock_icp *hw, const uint8_t *msg, uint32_t bytes)
{
    struct gicp_hfi_qtbl *qtbl;
    struct gicp_hfi_q_hdr *qm;
    uint32_t q_words;
    uint32_t wr_idx;
    uint32_t words;
    uint32_t new_wr;
    uint32_t first_bytes;

    qtbl = (struct gicp_hfi_qtbl *)(void *)hw->ring->qtbl_va;
    qm = &qtbl->q_hdr[GICP_HFI_QID_MSG];
    q_words = qm->qhdr_q_size;
    wr_idx = qm->qhdr_write_idx;
    words = bytes >> 2u;
    new_wr = wr_idx + words;
    if (new_wr < q_words) {
        memcpy(hw->ring->msg_q_va + (wr_idx << 2u), msg, bytes);
    } else {
        first_bytes = (q_words - wr_idx) << 2u;
        memcpy(hw->ring->msg_q_va + (wr_idx << 2u), msg, first_bytes);
        if (bytes > first_bytes) {
            memcpy(hw->ring->msg_q_va, msg + first_bytes, bytes - first_bytes);
        }
        new_wr -= q_words;
    }
    qm->qhdr_write_idx = new_wr;
    hw->reg_irq_status |= GICP_IRQ_ICP2HOSTINT;
}

static void mock_icp_process_cmd(struct mock_icp *hw)
{
    struct gicp_hfi_qtbl *qtbl;
    struct gicp_hfi_q_hdr *qc;
    uint8_t cmd[128];
    uint8_t resp[32];
    uint32_t q_words;
    uint32_t rd_idx;
    uint32_t wr_idx;
    uint32_t pkt_bytes;
    uint32_t pkt_words;
    uint32_t new_rd;
    uint32_t first_bytes;
    uint32_t pkt_type;

    if (!hw->ring || !hw->ring->initialized) {
        return;
    }
    if (hw->fail_hfi_wdt_bite) {
        hw->reg_irq_status |= GICP_IRQ_WDT_BITE_WS0;
        return;
    }

    qtbl = (struct gicp_hfi_qtbl *)(void *)hw->ring->qtbl_va;
    qc = &qtbl->q_hdr[GICP_HFI_QID_CMD];
    q_words = qc->qhdr_q_size;
    rd_idx = qc->qhdr_read_idx;
    wr_idx = qc->qhdr_write_idx;
    if (rd_idx == wr_idx) {
        return;
    }

    pkt_bytes = gicp_rd32(hw->ring->cmd_q_va + (rd_idx << 2u));
    if (pkt_bytes < 8u || pkt_bytes > sizeof(cmd)) {
        return;
    }
    pkt_words = pkt_bytes >> 2u;
    new_rd = rd_idx + pkt_words;
    if (new_rd < q_words) {
        memcpy(cmd, hw->ring->cmd_q_va + (rd_idx << 2u), pkt_bytes);
    } else {
        first_bytes = (q_words - rd_idx) << 2u;
        memcpy(cmd, hw->ring->cmd_q_va + (rd_idx << 2u), first_bytes);
        if (pkt_bytes > first_bytes) {
            memcpy(cmd + first_bytes, hw->ring->cmd_q_va, pkt_bytes - first_bytes);
        }
        new_rd -= q_words;
    }
    qc->qhdr_read_idx = new_rd;

    pkt_type = gicp_rd32(cmd + 4);
    hw->last_cmd_type = pkt_type;
    memset(resp, 0, sizeof(resp));

    if (pkt_type == GICP_HFI_CMD_SYS_INIT) {
        gicp_wr32(resp + 0, 12u);
        gicp_wr32(resp + 4, GICP_HFI_MSG_SYS_INIT_DONE);
        gicp_wr32(resp + 8, hw->fail_sys_init_err ? 1u : GICP_HFI_ERR_SYS_NONE);
        mock_icp_push_msg(hw, resp, 12u);
    } else if (pkt_type == GICP_HFI_CMD_SYS_SET_PROPERTY && pkt_bytes >= 40u) {
        hw->last_ubwc_bps_fetch = gicp_rd32(cmd + 16);
        hw->last_ubwc_bps_write = gicp_rd32(cmd + 20);
    } else if (pkt_type == GICP_HFI_CMD_SYS_PING && pkt_bytes >= 16u) {
        gicp_wr32(resp + 0, 16u);
        gicp_wr32(resp + 4, GICP_HFI_MSG_SYS_PING_ACK);
        gicp_wr64(resp + 8, gicp_rd64(cmd + 8));
        mock_icp_push_msg(hw, resp, 16u);
    } else if (pkt_type == GICP_HFI_CMD_SYS_PC_PREP) {
        gicp_wr32(resp + 0, 12u);
        gicp_wr32(resp + 4, GICP_HFI_MSG_SYS_PC_PREP_DONE);
        gicp_wr32(resp + 8, GICP_HFI_ERR_SYS_NONE);
        mock_icp_push_msg(hw, resp, 12u);
    }
}

static uint32_t mock_mmio_read32(void *cookie, uint32_t off)
{
    struct mock_icp *hw = (struct mock_icp *)cookie;

    if (off == GICP_REG_FW_VERSION) {
        return hw->reg_fw_ver;
    }
    if (off == GICP_REG_OB_IRQ_STATUS) {
        return hw->reg_irq_status;
    }
    if (off == GICP_REG_ICP_HOST_INIT_RESP) {
        ++hw->init_polls;
        if (hw->reg_init_req == GICP_INIT_REQ_SET && hw->init_polls >= 2) {
            hw->reg_init_resp = hw->fail_hfi_init_resp
                ? GICP_INIT_RESP_FAILED : GICP_INIT_RESP_SUCCESS;
        }
        return hw->reg_init_resp;
    }
    return 0u;
}

static void mock_mmio_write32(void *cookie, uint32_t off, uint32_t val)
{
    struct mock_icp *hw = (struct mock_icp *)cookie;

    if (off == GICP_REG_QTBL_PTR) hw->reg_qtbl_ptr = val;
    else if (off == GICP_REG_SFR_PTR) hw->reg_sfr_ptr = val;
    else if (off == GICP_REG_OB_IRQ_MASK) hw->reg_irq_mask = val;
    else if (off == GICP_REG_OB_IRQ_CLEAR) hw->reg_irq_clear = val;
    else if (off == GICP_REG_OB_IRQ_CMD && (val & GICP_IRQ_CLEAR_CMD)) {
        hw->reg_irq_status &= ~hw->reg_irq_clear;
    } else if (off == GICP_REG_HOST_ICP_INIT_REQ) {
        hw->reg_init_req = val;
    } else if (off == GICP_REG_HOST2ICPINT && (val & GICP_HOST2ICPINT_BIT)) {
        ++hw->doorbell_count;
        mock_icp_process_cmd(hw);
    }
}

static struct gicp_ops make_mock_ops(struct mock_icp *hw)
{
    struct gicp_ops ops;
    memset(&ops, 0, sizeof(ops));
    ops.cookie         = hw;
    ops.authorize      = mock_authorize;
    ops.prepare_hw     = mock_prepare_hw;
    ops.release_hw     = mock_release_hw;
    ops.scm_call       = mock_scm_call;
    ops.delay_us       = mock_delay_us;
    ops.mdt_alloc      = mock_mdt_alloc;
    ops.mdt_free       = mock_mdt_free;
    ops.wc_write_chunk = mock_wc_write_chunk;
    ops.cache_clean    = mock_cache_clean;
    ops.mmio_read32    = mock_mmio_read32;
    ops.mmio_write32   = mock_mmio_write32;
    return ops;
}

static void init_test_ring(struct gicp_hfi_ring *ring,
                           uint8_t *qtbl, uint8_t *cmdq, uint8_t *msgq,
                           uint8_t *dbgq, uint8_t *sfr)
{
    memset(ring, 0, sizeof(*ring));
    ring->qtbl_va = qtbl;
    ring->cmd_q_va = cmdq;
    ring->msg_q_va = msgq;
    ring->dbg_q_va = dbgq;
    ring->sfr_va = sfr;
    ring->qtbl_phys = UINT64_C(0xc0400000);
    ring->cmd_q_phys = UINT64_C(0xc0401000);
    ring->msg_q_phys = UINT64_C(0xc0403000);
    ring->dbg_q_phys = UINT64_C(0xc0405000);
    ring->sfr_phys = UINT64_C(0xc0409000);
    ring->qtbl_iova = UINT32_C(0x40000000);
    ring->cmd_q_iova = UINT32_C(0x40001000);
    ring->msg_q_iova = UINT32_C(0x40003000);
    ring->dbg_q_iova = UINT32_C(0x40005000);
    ring->sfr_iova = UINT32_C(0x40009000);
    ring->cmd_q_bytes = GICP_HFI_DEFAULT_CMD_Q_BYTES;
    ring->msg_q_bytes = GICP_HFI_DEFAULT_MSG_Q_BYTES;
    ring->dbg_q_bytes = GICP_HFI_DEFAULT_DBG_Q_BYTES;
    ring->event_mode = 1u;
}

/* ==========================================================================
 * Test Suites
 * ========================================================================== */

static void test_abi_and_board_table(void)
{
    uint32_t cci_n = 0u;
    uint32_t sen_n = 0u;
    const struct gicp_cci_desc *ccis = gicp_ace5_cci_buses(&cci_n);
    const struct gicp_sensor_desc *sensors = gicp_ace5_sensors(&sen_n);

    CHECK(sizeof(struct gicp_hfi_qtbl_hdr) == 24u, "Camera HFI qtbl_hdr == 24 B");
    CHECK(sizeof(struct gicp_hfi_q_hdr) == 956u, "Camera HFI q_hdr == 956 B (64B stride)");
    CHECK(sizeof(struct gicp_hfi_qtbl) == 3848u, "Camera HFI qtbl == 3848 B <= 4 KiB");
    CHECK(cci_n == 3u && ccis[0].mmio_phys == GICP_CCI0_PHYS
          && ccis[1].mmio_phys == GICP_CCI1_PHYS && ccis[2].mmio_phys == GICP_CCI2_PHYS,
          "3 Ace 5 CCI buses verified");
    CHECK(sen_n == 4u, "4 Ace 5 camera sensors present");
    CHECK(sensors[0].ctrl_bus_phys == GICP_CCI0_PHYS && (sensors[0].flags & GICP_SENSOR_FLAG_HAS_OIS),
          "sensor0 IMX906 on CCI0 with OIS");
    CHECK(sensors[1].csiphy_index == 0u && sensors[2].csiphy_index == 3u,
          "sensor1 IMX355 & sensor2 OV02B CSIPHY indices");
    CHECK(sensors[3].bus_type == GICP_BUS_GENI_I2C && sensors[3].i2c_addr_7bit == 0x20u
          && sensors[3].roll_deg == 270u,
          "sensor3 IMX480 front AON on QUP2_SE1 @ 0x20");
    CHECK(gicp_validate_board_table() == GICP_OK, "zero camera/CCI GPIOs touch TZ {36..39,74}");
    CHECK(gicp_gpio_is_tz_reserved(36u) && gicp_gpio_is_tz_reserved(74u)
          && !gicp_gpio_is_tz_reserved(115u),
          "TZ GPIO guard accurate");
}

static void test_pack_validation_and_disjointness(void)
{
    size_t pack_len = 0u;
    uint8_t pack_sha[32];
    uint8_t bad_pin[32];
    uint8_t *pack = build_synthetic_camera_pack(&pack_len, pack_sha);
    uint8_t *copy = NULL;
    struct gicp_pack_plan plan;
    struct gicp_mem_policy policy;
    uint32_t ov_idx = 0u;

    CHECK(pack != NULL, "synthetic camera pack built");
    if (!pack) {
        return;
    }

    memset(&policy, 0, sizeof(policy));
    policy.xnu_ram_base = UINT64_C(0xb0000000);
    policy.xnu_ram_bytes = UINT64_C(0x20000000);

    CHECK(gicp_validate_pack(pack, pack_len, pack_sha, &policy, &plan, &ov_idx) == GICP_OK,
          "valid synthetic GCFWPK1 passes");
    CHECK(plan.seg_count == 4u && plan.bss_overlay_count == 1u,
          "4 segments with 1 ordered BSS-container TCM overlay");

    memcpy(bad_pin, pack_sha, 32u);
    bad_pin[31] ^= 1u;
    CHECK(gicp_validate_pack(pack, pack_len, bad_pin, &policy, &plan, &ov_idx) == GICP_ERR_PIN,
          "wrong digest pin rejected");

    copy = (uint8_t *)malloc(pack_len);
    CHECK(copy != NULL, "copy malloc");
    if (copy) {
        memcpy(copy, pack, pack_len);
        copy[12288u + 9u] ^= 0x80u;
        CHECK(gicp_validate_pack(copy, pack_len, NULL, &policy, &plan, &ov_idx) == GICP_ERR_SHA256,
              "payload tamper caught");

        memcpy(copy, pack, pack_len);
        copy[76] ^= 1u;
        CHECK(gicp_validate_pack(copy, pack_len, NULL, &policy, &plan, &ov_idx) == GICP_ERR_SHA256,
              "header tamper caught");
        free(copy);
    }

    policy.xnu_ram_base = UINT64_C(0x9b000000);
    policy.xnu_ram_bytes = UINT64_C(0x01000000);
    CHECK(gicp_validate_pack(pack, pack_len, pack_sha, &policy, &plan, &ov_idx) == GICP_ERR_OVERLAP
          && ov_idx == 101u,
          "XNU RAM overlapping camera_region rejected");

    {
        uint32_t count = 0u;
        const struct gicp_phys_region *excl = gicp_hw_exclusions(&count);
        uint32_t i;
        for (i = 0u; i < count; ++i) {
            uint32_t cid = 999u;
            int rc = gicp_check_phys_disjoint(excl[i].base + 4096u, 4096u, 0, 1, NULL, &cid);
            CHECK(rc == GICP_ERR_OVERLAP && cid == i, "all 11 Ace 5 HW exclusion regions guarded");
        }
    }

    free(pack);
}

static void test_full_boot_hfi_and_overlay_order(void)
{
    size_t pack_len = 0u;
    uint8_t pack_sha[32];
    uint8_t *pack = build_synthetic_camera_pack(&pack_len, pack_sha);
    uint8_t *carveout = (uint8_t *)malloc(GICP_CARVEOUT_BYTES);
    uint8_t *qtbl = (uint8_t *)calloc(1u, GICP_HFI_QTBL_PAGE_BYTES);
    uint8_t *cmdq = (uint8_t *)calloc(1u, GICP_HFI_DEFAULT_CMD_Q_BYTES);
    uint8_t *msgq = (uint8_t *)calloc(1u, GICP_HFI_DEFAULT_MSG_Q_BYTES);
    uint8_t *dbgq = (uint8_t *)calloc(1u, GICP_HFI_DEFAULT_DBG_Q_BYTES);
    uint8_t *sfr = (uint8_t *)calloc(1u, GICP_HFI_SFR_BYTES);
    struct gicp_hfi_ring ring;
    struct mock_icp hw;
    struct gicp_ops ops;
    struct gicp_state st;
    char status_buf[256];
    char tiny_buf[16];
    int rc;

    CHECK(pack && carveout && qtbl && cmdq && msgq && dbgq && sfr, "allocations");
    if (!pack || !carveout || !qtbl || !cmdq || !msgq || !dbgq || !sfr) {
        free(pack); free(carveout); free(qtbl); free(cmdq); free(msgq); free(dbgq); free(sfr);
        return;
    }

    memset(carveout, 0xaa, GICP_CARVEOUT_BYTES);
    init_test_ring(&ring, qtbl, cmdq, msgq, dbgq, sfr);
    mock_icp_init(&hw, carveout, &ring, UINT32_C(0x00600000));
    hw.inject_scm_intr_once = 1;
    hw.inject_scm_busy_once = 1;
    ops = make_mock_ops(&hw);
    memset(&st, 0, sizeof(st));

    rc = gicp_cold_boot_and_init(&ops, &st, &ring, pack, pack_len, pack_sha, NULL, NULL);
    CHECK(rc == GICP_OK, "Camera ICP PAS 33 + HFI cold boot succeeds");
    CHECK(st.phase == GICP_PHASE_SYS_READY && st.icp_running == 1u, "reached SYS_READY");
    CHECK(st.scm.interrupt_resumes == 1u && st.scm.busy_retries == 1u, "SCM retries handled");
    CHECK(st.copied_bytes == 8192u && st.zeroed_bytes == (32768u + UINT32_C(0x400000)),
          "exact file + BSS bytes loaded");
    CHECK(st.max_chunk_bytes == GICP_MAX_COPY_CHUNK_BYTES && st.copy_chunks == 5u,
          "4 MiB BSS split cleanly into 2x2 MiB chunks");
    /* Verify ordered BSS container + TCM overlay preservation! */
    CHECK(carveout[0x1f0000u] == 0u && carveout[0x1f003fu] == 0u, "BSS prefix before TCM zeroed");
    CHECK(carveout[0x1f0040u] == pack[12288u] && carveout[0x1f103fu] == pack[12288u + 4095u],
          "TCM overlay written ON TOP of zeroed BSS container");
    CHECK(carveout[0x1f1040u] == 0u && carveout[0x1f7fffu] == 0u, "BSS tail after TCM zeroed");
    CHECK(st.fw_version == UINT32_C(0x02010500), "FW version read from GP[1]");
    CHECK(hw.last_ubwc_bps_fetch == GICP_ACE5_UBWC_FETCH_CFG
          && hw.last_ubwc_bps_write == GICP_ACE5_UBWC_WRITE_CFG,
          "Ace 5 UBWC extended config sent");

    /* Exercise wrap-around on Q_CMD and Q_MSG via PING/ACK. */
    {
        struct gicp_hfi_qtbl *qt = (struct gicp_hfi_qtbl *)(void *)qtbl;
        qt->q_hdr[GICP_HFI_QID_CMD].qhdr_read_idx = (ring.cmd_q_bytes >> 2u) - 2u;
        qt->q_hdr[GICP_HFI_QID_CMD].qhdr_write_idx = (ring.cmd_q_bytes >> 2u) - 2u;
        qt->q_hdr[GICP_HFI_QID_MSG].qhdr_read_idx = (ring.msg_q_bytes >> 2u) - 2u;
        qt->q_hdr[GICP_HFI_QID_MSG].qhdr_write_idx = (ring.msg_q_bytes >> 2u) - 2u;
        rc = gicp_hfi_send_ping(&ops, &ring, UINT64_C(0x0123456789abcdef), &st, 20u);
        CHECK(rc == GICP_OK && st.hfi_ping_ack == 1u
              && st.last_ping_cookie == UINT64_C(0x0123456789abcdef),
              "HFI PING/ACK wrap-around cookie verified");
    }

    /* Power collapse prep handshake. */
    rc = gicp_hfi_send_pc_prep(&ops, &ring, &st, 20u);
    CHECK(rc == GICP_OK && st.hfi_pc_ready == 1u && st.phase == GICP_PHASE_PC_READY,
          "HFI_CMD_SYS_PC_PREP -> PC_PREP_DONE");

    /* Status formatter checks. */
    CHECK(giulia_camera_icp_format_status(&st, status_buf, sizeof(status_buf)) > 40u,
          "status line formatted");
    CHECK(strstr(status_buf, "GIULIA CAM ICP: phase=pc-ready rc=ok pas33=1") != NULL,
          "status contains phase/rc/pas33");
    CHECK(giulia_camera_icp_format_status(&st, tiny_buf, sizeof(tiny_buf)) == sizeof(tiny_buf) - 1u,
          "tiny buffer truncates safely");
    CHECK(giulia_camera_icp_format_status(NULL, status_buf, sizeof(status_buf)) > 0u,
          "NULL state formats safely");

    rc = gicp_pas_shutdown(&ops, &st);
    CHECK(rc == GICP_OK && st.phase == GICP_PHASE_SHUTDOWN && hw.mdt_free_calls == 1,
          "clean PAS_SHUTDOWN(33) completes");

    free(pack); free(carveout); free(qtbl); free(cmdq); free(msgq); free(dbgq); free(sfr);
}

static void test_rollback_and_quarantine(void)
{
    size_t pack_len = 0u;
    uint8_t pack_sha[32];
    uint8_t *pack = build_synthetic_camera_pack(&pack_len, pack_sha);
    uint8_t *qtbl = (uint8_t *)calloc(1u, GICP_HFI_QTBL_PAGE_BYTES);
    uint8_t *cmdq = (uint8_t *)calloc(1u, GICP_HFI_DEFAULT_CMD_Q_BYTES);
    uint8_t *msgq = (uint8_t *)calloc(1u, GICP_HFI_DEFAULT_MSG_Q_BYTES);
    uint8_t *dbgq = (uint8_t *)calloc(1u, GICP_HFI_DEFAULT_DBG_Q_BYTES);
    uint8_t *sfr = (uint8_t *)calloc(1u, GICP_HFI_SFR_BYTES);
    struct gicp_hfi_ring ring;
    struct mock_icp hw;
    struct gicp_ops ops;
    struct gicp_state st;
    int rc;

    CHECK(pack && qtbl && cmdq && msgq && dbgq && sfr, "rollback allocations");
    if (!pack || !qtbl || !cmdq || !msgq || !dbgq || !sfr) {
        free(pack); free(qtbl); free(cmdq); free(msgq); free(dbgq); free(sfr);
        return;
    }

    /* 1. HFI_INIT_RESP_FAILED -> clean PAS_SHUTDOWN(33) rollback. */
    init_test_ring(&ring, qtbl, cmdq, msgq, dbgq, sfr);
    mock_icp_init(&hw, NULL, &ring, UINT32_C(0x00600000));
    hw.fail_hfi_init_resp = 1;
    ops = make_mock_ops(&hw);
    memset(&st, 0, sizeof(st));
    rc = gicp_cold_boot_and_init(&ops, &st, &ring, pack, pack_len, pack_sha, NULL, NULL);
    CHECK(rc == GICP_ERR_HFI_INIT_FAIL && st.rollback_attempted == 1u && st.rollback_ok == 1u,
          "HFI init failure rolled back PAS 33 cleanly");

    /* 2. Watchdog bite during SYS_INIT -> GICP_ERR_HFI_WDT_BITE + rollback. */
    init_test_ring(&ring, qtbl, cmdq, msgq, dbgq, sfr);
    mock_icp_init(&hw, NULL, &ring, UINT32_C(0x00600000));
    hw.fail_hfi_wdt_bite = 1;
    ops = make_mock_ops(&hw);
    memset(&st, 0, sizeof(st));
    rc = gicp_cold_boot_and_init(&ops, &st, &ring, pack, pack_len, pack_sha, NULL, NULL);
    CHECK(rc == GICP_ERR_HFI_WDT_BITE && st.rollback_ok == 1u,
          "WDT bite caught and rolled back PAS 33");

    /* 3. MDT DMA colliding with video-iris carveout rejected before SCM. */
    init_test_ring(&ring, qtbl, cmdq, msgq, dbgq, sfr);
    mock_icp_init(&hw, NULL, &ring, UINT32_C(0x00600000));
    hw.mdt_pa_to_return = UINT64_C(0x9bb00000); /* video-iris! */
    ops = make_mock_ops(&hw);
    memset(&st, 0, sizeof(st));
    rc = gicp_pas_boot(&ops, &st, pack, pack_len, pack_sha, NULL);
    CHECK(rc == GICP_ERR_METADATA && hw.mdt_free_calls == 1,
          "MDT overlapping video-iris rejected");

    /* 4. PAS_AUTH_AND_RESET + PAS_SHUTDOWN both fail -> quarantined. */
    init_test_ring(&ring, qtbl, cmdq, msgq, dbgq, sfr);
    mock_icp_init(&hw, NULL, &ring, UINT32_C(0x00600000));
    hw.fail_auth_reset = 1;
    hw.fail_shutdown = 1;
    ops = make_mock_ops(&hw);
    memset(&st, 0, sizeof(st));
    rc = gicp_pas_boot(&ops, &st, pack, pack_len, pack_sha, NULL);
    CHECK(rc == GICP_ERR_SCM_SECURE && st.quarantined == 1u, "failed shutdown quarantines");
    CHECK(st.fail_scm_x[1] == 1u, "failing TZ secure result preserved in fail_scm_x");
    CHECK(gicp_pas_boot(&ops, &st, pack, pack_len, pack_sha, NULL) == GICP_ERR_QUARANTINED,
          "quarantined state blocks retry");

    /* 5. Ace 5 real 36-bit DRAM PA accepted (< 40-bit limit); >= 40-bit PA rejected. */
    init_test_ring(&ring, qtbl, cmdq, msgq, dbgq, sfr);
    mock_icp_init(&hw, NULL, &ring, UINT32_C(0x00600000));
    hw.mdt_pa_to_return = UINT64_C(0x8c7104000);
    ops = make_mock_ops(&hw);
    memset(&st, 0, sizeof(st));
    CHECK(gicp_pas_boot(&ops, &st, pack, pack_len, pack_sha, NULL) == GICP_OK,
          "36-bit Ace 5 DRAM PA accepted for PAS 33 MDT");
    CHECK(gicp_pas_shutdown(&ops, &st) == GICP_OK, "36-bit PA clean shutdown");

    init_test_ring(&ring, qtbl, cmdq, msgq, dbgq, sfr);
    mock_icp_init(&hw, NULL, &ring, UINT32_C(0x00600000));
    hw.mdt_pa_to_return = UINT64_C(0x10000000000);
    ops = make_mock_ops(&hw);
    memset(&st, 0, sizeof(st));
    CHECK(gicp_pas_boot(&ops, &st, pack, pack_len, pack_sha, NULL) == GICP_ERR_METADATA
          && hw.mdt_free_calls == 1,
          "40-bit overflow PA rejected before SCM");

    CHECK(GICP_STOCK_PACK_BYTES == 626688u && gicp_stock_pack_sha256[0] == 0x56u
          && gicp_stock_pack_sha256[31] == 0x6au,
          "pinned stock Ace 5 GCFWPK1 digest constants intact");

    free(pack); free(qtbl); free(cmdq); free(msgq); free(dbgq); free(sfr);
}

static void test_real_camera_icp_pack(const char *path)
{
    FILE *fp = fopen(path, "rb");
    long fsz;
    uint8_t *buf;
    uint8_t *carveout;
    uint8_t *qtbl;
    uint8_t *cmdq;
    uint8_t *msgq;
    uint8_t *dbgq;
    uint8_t *sfr;
    uint8_t sha[32];
    struct gicp_hfi_ring ring;
    struct mock_icp hw;
    struct gicp_ops ops;
    struct gicp_state st;
    int rc;

    CHECK(fp != NULL, "open real GCFWPK1 pack");
    if (!fp) {
        return;
    }
    fseek(fp, 0, SEEK_END);
    fsz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    buf = (uint8_t *)malloc((size_t)fsz);
    carveout = (uint8_t *)calloc(1u, GICP_CARVEOUT_BYTES);
    qtbl = (uint8_t *)calloc(1u, GICP_HFI_QTBL_PAGE_BYTES);
    cmdq = (uint8_t *)calloc(1u, GICP_HFI_DEFAULT_CMD_Q_BYTES);
    msgq = (uint8_t *)calloc(1u, GICP_HFI_DEFAULT_MSG_Q_BYTES);
    dbgq = (uint8_t *)calloc(1u, GICP_HFI_DEFAULT_DBG_Q_BYTES);
    sfr = (uint8_t *)calloc(1u, GICP_HFI_SFR_BYTES);
    CHECK(buf && carveout && qtbl && cmdq && msgq && dbgq && sfr
          && fread(buf, 1u, (size_t)fsz, fp) == (size_t)fsz,
          "read real CAMERA_ICP pack");
    fclose(fp);
    if (!buf || !carveout || !qtbl || !cmdq || !msgq || !dbgq || !sfr) {
        free(buf); free(carveout); free(qtbl); free(cmdq); free(msgq); free(dbgq); free(sfr);
        return;
    }

    gwh_sha256(buf, (size_t)fsz, sha);
    init_test_ring(&ring, qtbl, cmdq, msgq, dbgq, sfr);
    mock_icp_init(&hw, carveout, &ring, UINT32_C(0x00700000));
    ops = make_mock_ops(&hw);
    memset(&st, 0, sizeof(st));

    rc = gicp_cold_boot_and_init(&ops, &st, &ring, buf, (size_t)fsz, sha, NULL, NULL);
    CHECK(rc == GICP_OK, "real stock Ace 5 CAMERA_ICP.mbn GCFWPK1 cold_boot_and_init passes");
    CHECK(st.copied_bytes == 584052u, "real CAMERA_ICP.mbn copied_bytes == 584,052");
    CHECK(st.zeroed_bytes == 5936836u, "real CAMERA_ICP.mbn zeroed_bytes == 5,936,836");
    CHECK(st.bss_overlay_segs == 2u, "real CAMERA_ICP.mbn PH[17]/PH[18] TCM overlays inside PH[12]");
    CHECK(st.max_chunk_bytes == GICP_MAX_COPY_CHUNK_BYTES, "4 MiB PH[14] split to 2 MiB max chunk");
    CHECK(gicp_hfi_send_ping(&ops, &ring, UINT64_C(0xace5ca3e), &st, 20u) == GICP_OK,
          "real pack PING/ACK ok");
    CHECK(gicp_pas_shutdown(&ops, &st) == GICP_OK, "real pack clean PAS_SHUTDOWN(33)");

    printf("REAL CAMERA_ICP PACK OK: bytes=%ld copied=%llu zeroed=%llu chunks=%u max_chunk=%u overlays=%u\n",
           fsz, (unsigned long long)st.copied_bytes, (unsigned long long)st.zeroed_bytes,
           st.copy_chunks, st.max_chunk_bytes, st.bss_overlay_segs);

    free(buf); free(carveout); free(qtbl); free(cmdq); free(msgq); free(dbgq); free(sfr);
}

int main(int argc, char **argv)
{
    test_abi_and_board_table();
    test_pack_validation_and_disjointness();
    test_full_boot_hfi_and_overlay_order();
    test_rollback_and_quarantine();
    if (argc > 1 && argv[1] && argv[1][0] != '\0') {
        test_real_camera_icp_pack(argv[1]);
    }
    if (g_failures != 0) {
        fprintf(stderr, "ios16_camera_icp_pas: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("ios16_camera_icp_pas: ALL TESTS PASSED\n");
    return 0;
}
