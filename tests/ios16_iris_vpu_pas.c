/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host C11 / C++14 ASan+UBSan verification suite for SM8650 Iris VPU v3.3
 * PAS 9 cold-boot loader & HFIv2 initialization engine.
 *
 * Optionally accepts a real GVFWPK1 pack file path via argv[1] to exercise
 * the exact C validator & chunked <=2 MiB boot path against stock Ace 5
 * vpu33_4v.mbn (without storing any vendor bytes in source).
 */
#define GIVP_HOST_TEST 1

#include "../ios16/media/giulia_iris_vpu_pas.h"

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
 * Synthetic GVFWPK1 Pack Builder (mirrors build-ace5-vpu-pack.py wire ABI)
 * ========================================================================== */

static uint8_t *build_synthetic_vpu_pack(size_t *out_len, uint8_t out_pack_sha[32])
{
    /* Layout:
     *   PH[0]: ELF header + 5 phdrs (52 + 5*32 = 212 B)
     *   PH[1]: PT_LOAD file-backed code at 0x0f500000 (file=4096, mem=4096)
     *   PH[2]: PT_LOAD zero-sized marker at 0x0f500000 (file=0, mem=0)
     *   PH[3]: PT_LOAD large BSS + data at 0x0f510000 (file=8192, mem=4718592 = 4.5 MiB)
     *   PH[4]: QCOM hash segment (type=0, flags=0x02000000, size=256)
     *   MDT = 212 + 256 = 468 B (padded to 4096 at offset 4096)
     *   Seg0 payload = 4096 B at offset 8192
     *   Seg1 payload = 8192 B at offset 12288
     *   Total pack = 20480 B (5 pages)
     */
    const uint32_t phnum = 5u;
    const uint32_t elf_hdr_bytes = 52u + phnum * 32u;
    const uint32_t hash_bytes = 256u;
    const uint32_t mdt_bytes = elf_hdr_bytes + hash_bytes;
    const uint32_t seg0_file = 4096u;
    const uint32_t seg0_mem = 4096u;
    const uint32_t seg1_file = 8192u;
    const uint32_t seg1_mem = 4718592u; /* 4.5 MiB -> requires 3 chunks <= 2 MiB for BSS! */
    const uint32_t min_pa = UINT32_C(0x0f500000);
    const uint32_t seg1_pa = min_pa + UINT32_C(0x10000);
    const uint32_t raw_span = UINT32_C(0x10000) + seg1_mem;
    const uint32_t load_bytes = givp_align_up_u32(raw_span, GIVP_PAGE_BYTES);
    const size_t total = 20480u;
    uint8_t *pack;
    uint8_t *mdt;
    uint8_t *ph;
    uint8_t *sr;
    size_t i;

    pack = (uint8_t *)calloc(1u, total);
    if (!pack) {
        return NULL;
    }

    /* ELF32 header inside MDT at offset 4096. */
    mdt = pack + 4096u;
    mdt[0] = 0x7fu; mdt[1] = 'E'; mdt[2] = 'L'; mdt[3] = 'F';
    mdt[4] = 1u; mdt[5] = 1u; mdt[6] = 1u;
    givp_wr16(mdt + 16, 2u);                          /* ET_EXEC */
    givp_wr16(mdt + 18, (uint16_t)GIVP_ELF_MACHINE_XTENSA);
    givp_wr32(mdt + 20, 1u);                          /* EV_CURRENT */
    givp_wr32(mdt + 24, min_pa);                      /* e_entry */
    givp_wr32(mdt + 28, 52u);                         /* e_phoff */
    givp_wr16(mdt + 40, 52u);                         /* e_ehsize */
    givp_wr16(mdt + 42, 32u);                         /* e_phentsize */
    givp_wr16(mdt + 44, (uint16_t)phnum);             /* e_phnum */

    /* PH[0]: header descriptor. */
    ph = mdt + 52u;
    givp_wr32(ph + 0, 0u);
    givp_wr32(ph + 4, 0u);
    givp_wr32(ph + 16, elf_hdr_bytes);
    givp_wr32(ph + 20, 0u);
    givp_wr32(ph + 24, UINT32_C(0x07000000));

    /* PH[1]: code PT_LOAD. */
    ph = mdt + 52u + 1u * 32u;
    givp_wr32(ph + 0, 1u);
    givp_wr32(ph + 4, UINT32_C(0x1000));
    givp_wr32(ph + 8, min_pa);
    givp_wr32(ph + 12, min_pa);
    givp_wr32(ph + 16, seg0_file);
    givp_wr32(ph + 20, seg0_mem);
    givp_wr32(ph + 24, GIVP_PF_QCOM_RELOCATABLE | 5u);
    givp_wr32(ph + 28, 4096u);

    /* PH[2]: zero-sized marker PT_LOAD (mirrors real Ace 5 vpu33_4v.mbn). */
    ph = mdt + 52u + 2u * 32u;
    givp_wr32(ph + 0, 1u);
    givp_wr32(ph + 4, 0u);
    givp_wr32(ph + 8, min_pa);
    givp_wr32(ph + 12, min_pa);
    givp_wr32(ph + 16, 0u);
    givp_wr32(ph + 20, 0u);
    givp_wr32(ph + 24, GIVP_PF_QCOM_RELOCATABLE | 6u);
    givp_wr32(ph + 28, 4096u);

    /* PH[3]: data + 4.5 MiB BSS PT_LOAD. */
    ph = mdt + 52u + 3u * 32u;
    givp_wr32(ph + 0, 1u);
    givp_wr32(ph + 4, UINT32_C(0x2000));
    givp_wr32(ph + 8, seg1_pa);
    givp_wr32(ph + 12, seg1_pa);
    givp_wr32(ph + 16, seg1_file);
    givp_wr32(ph + 20, seg1_mem);
    givp_wr32(ph + 24, GIVP_PF_QCOM_RELOCATABLE | 6u);
    givp_wr32(ph + 28, 4096u);

    /* PH[4]: Qualcomm hash segment. */
    ph = mdt + 52u + 4u * 32u;
    givp_wr32(ph + 0, 0u);
    givp_wr32(ph + 4, UINT32_C(0x5000));
    givp_wr32(ph + 16, hash_bytes);
    givp_wr32(ph + 20, hash_bytes);
    givp_wr32(ph + 24, GIVP_PF_QCOM_HASH);
    givp_wr32(ph + 28, 4096u);

    for (i = 0u; i < hash_bytes; ++i) {
        mdt[elf_hdr_bytes + i] = (uint8_t)(0xa0u ^ (i & 0xffu));
    }

    /* Deterministic non-zero payloads for seg0 & seg1. */
    for (i = 0u; i < seg0_file; ++i) {
        pack[8192u + i] = (uint8_t)((i * 7u + 3u) & 0xffu);
    }
    for (i = 0u; i < seg1_file; ++i) {
        pack[12288u + i] = (uint8_t)((i * 13u + 5u) & 0xffu);
    }

    /* GVFWPK1 header. */
    memcpy(pack, "GVFWPK1", 8u);
    givp_wr32(pack + 8, (uint32_t)total);
    givp_wr32(pack + 12, GIVP_PACK_FORMAT_VERSION);
    givp_wr32(pack + 16, GIVP_PACK_FLAG_RELOCATABLE);
    givp_wr32(pack + 20, GIVP_PAS_ID_IRIS_VPU);
    givp_wr64(pack + 24, GIVP_CARVEOUT_PHYS);
    givp_wr32(pack + 32, GIVP_CARVEOUT_BYTES);
    givp_wr32(pack + 36, GIVP_ELF_MACHINE_XTENSA);
    givp_wr32(pack + 40, min_pa);
    givp_wr32(pack + 44, min_pa);
    givp_wr32(pack + 48, load_bytes);
    givp_wr32(pack + 52, raw_span);
    givp_wr32(pack + 56, 4096u);
    givp_wr32(pack + 60, mdt_bytes);
    givp_wr32(pack + 64, GIVP_PACK_SEG_TABLE_OFF);
    givp_wr32(pack + 68, 2u);
    givp_wr32(pack + 72, phnum);
    givp_wr32(pack + 76, UINT32_C(65536));
    memset(pack + 80, 0x42, 32u); /* mock mbn_sha256 */

    /* Segment records at offset 192. */
    sr = pack + GIVP_PACK_SEG_TABLE_OFF;
    givp_wr32(sr + 0, 1u);
    givp_wr32(sr + 4, 0u);
    givp_wr32(sr + 8, seg0_mem);
    givp_wr32(sr + 12, seg0_file);
    givp_wr32(sr + 16, 8192u);
    givp_wr32(sr + 20, min_pa);
    givp_wr32(sr + 24, GIVP_PF_QCOM_RELOCATABLE | 5u);
    givp_wr32(sr + 28, 0u);

    sr = pack + GIVP_PACK_SEG_TABLE_OFF + 32u;
    givp_wr32(sr + 0, 3u);
    givp_wr32(sr + 4, UINT32_C(0x10000));
    givp_wr32(sr + 8, seg1_mem);
    givp_wr32(sr + 12, seg1_file);
    givp_wr32(sr + 16, 12288u);
    givp_wr32(sr + 20, seg1_pa);
    givp_wr32(sr + 24, GIVP_PF_QCOM_RELOCATABLE | 6u);
    givp_wr32(sr + 28, 0u);

    /* payload_sha256 and header_sha256. */
    gwh_sha256(pack + 4096u, total - 4096u, pack + 112);
    givp_sha256_two_slices(pack, 144u, pack + 176, 4096u - 176u, pack + 144);
    if (out_pack_sha) {
        gwh_sha256(pack, total, out_pack_sha);
    }
    *out_len = total;
    return pack;
}

/* ==========================================================================
 * Mock SM8650 TrustZone + Iris VPU v3.3 Hardware Simulator
 * ========================================================================== */

struct mock_hw {
    uint64_t mdt_pa_to_return;
    uint8_t *carveout_mem;
    struct givp_hfi_ring *ring;

    int auth_allow;
    int hw_prepare_calls;
    int hw_release_calls;
    int mdt_alloc_calls;
    int mdt_free_calls;

    /* Fault injection knobs. */
    int inject_scm_busy_once;
    int inject_scm_intr_once;
    int fail_pas_supported;
    int fail_init_image;
    int fail_mem_setup;
    int fail_auth_reset;
    int fail_shutdown;
    int fail_wc_chunk_at;
    int fail_cache_clean_at;
    int fail_hfi_boot_fatal;
    int fail_hfi_boot_tmo;
    int fail_hfi_sys_init_err;
    int fail_hfi_pc_busy;

    /* Recorded calls. */
    uint32_t scm_log[64];
    uint32_t scm_log_count;
    int wc_calls;
    int cache_calls;
    uint32_t last_softint_count;
    uint32_t last_cmd_pkt_type;
    uint32_t last_cmd_num_pkts;

    /* Simulated registers. */
    uint32_t reg_hw_ver;
    uint32_t reg_tz_cpu;
    uint32_t reg_ctrl_init;
    uint32_t reg_ctrl_status;
    uint32_t reg_qtbl_info;
    uint32_t reg_qtbl_addr;
    uint32_t reg_uc_addr;
    uint32_t reg_uc_size;
    uint32_t reg_sfr_addr;
    uint32_t reg_h2x_en;
    uint32_t reg_x2rpmh;
    uint32_t reg_intr_mask;
    uint32_t reg_intr_status;
    int ctrl_polls;
};

static void mock_hw_init(struct mock_hw *hw, uint8_t *carveout_mem, struct givp_hfi_ring *ring)
{
    memset(hw, 0, sizeof(*hw));
    hw->auth_allow = 1;
    hw->mdt_pa_to_return = UINT64_C(0xc0010000);
    hw->reg_hw_ver = UINT32_C(0x30300001); /* Iris v3.3 */
    hw->reg_tz_cpu = GIVP_TZ_CPU_STATUS_WFI_BIT;
    hw->reg_intr_mask = UINT32_C(0xffffffff);
    hw->carveout_mem = carveout_mem;
    hw->ring = ring;
}

static int mock_authorize(void *cookie, uint32_t op_tag)
{
    struct mock_hw *hw = (struct mock_hw *)cookie;
    (void)op_tag;
    return hw->auth_allow;
}

static int mock_prepare_hw(void *cookie)
{
    struct mock_hw *hw = (struct mock_hw *)cookie;
    ++hw->hw_prepare_calls;
    return 0;
}

static void mock_release_hw(void *cookie)
{
    struct mock_hw *hw = (struct mock_hw *)cookie;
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
    struct mock_hw *hw = (struct mock_hw *)cookie;
    (void)mdt;
    (void)mdt_bytes;
    ++hw->mdt_alloc_calls;
    *out_pa = hw->mdt_pa_to_return;
    return 0;
}

static void mock_mdt_free(void *cookie)
{
    struct mock_hw *hw = (struct mock_hw *)cookie;
    ++hw->mdt_free_calls;
}

static int mock_wc_write_chunk(void *cookie, uint64_t phys_addr, const uint8_t *src, size_t bytes)
{
    struct mock_hw *hw = (struct mock_hw *)cookie;
    uint64_t off;

    ++hw->wc_calls;
    if (hw->fail_wc_chunk_at > 0 && hw->wc_calls == hw->fail_wc_chunk_at) {
        return -5;
    }
    if (bytes > GIVP_MAX_COPY_CHUNK_BYTES) {
        return -22;
    }
    if (phys_addr < GIVP_CARVEOUT_PHYS
        || phys_addr + bytes > GIVP_CARVEOUT_PHYS + GIVP_CARVEOUT_BYTES) {
        return -14;
    }
    if (hw->carveout_mem) {
        off = phys_addr - GIVP_CARVEOUT_PHYS;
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
    struct mock_hw *hw = (struct mock_hw *)cookie;
    (void)phys_addr;
    (void)va;
    (void)bytes;
    ++hw->cache_calls;
    if (hw->fail_cache_clean_at > 0 && hw->cache_calls == hw->fail_cache_clean_at) {
        return -6;
    }
    return 0;
}

static int mock_scm_call(void *cookie, struct ggs_regs *r)
{
    struct mock_hw *hw = (struct mock_hw *)cookie;
    uint32_t fn = (uint32_t)r->x[0];
    uint64_t arg_info = r->x[1];

    /* Simulate SCM INTERRUPTED resume (x0=1, x6=cookie) once. */
    if (hw->inject_scm_intr_once && fn == (GIVP_SMC_PAS_BASE | GIVP_PAS_CMD_INIT_IMAGE)) {
        hw->inject_scm_intr_once = 0;
        r->x[0] = 1u;
        r->x[6] = UINT64_C(0xdeadbeef);
        return 0;
    }
    if (fn == 1u && r->x[6] == UINT64_C(0xdeadbeef)) {
        r->x[0] = 0u;
        r->x[1] = 0u;
        return 0;
    }
    /* Simulate SCM BUSY (-12) once. */
    if (hw->inject_scm_busy_once && fn == (GIVP_SMC_PAS_BASE | GIVP_PAS_CMD_MEM_SETUP)) {
        hw->inject_scm_busy_once = 0;
        r->x[0] = (uint64_t)(int64_t)-12;
        return 0;
    }

    if (hw->scm_log_count < 64u) {
        hw->scm_log[hw->scm_log_count++] = fn;
    }

    r->x[0] = 0u;
    r->x[1] = 0u;
    if (fn == GIVP_SMC_INFO_AVAIL_FAST || fn == GIVP_SMC_INFO_AVAIL_STD) {
        r->x[1] = 1u;
    } else if (fn == (GIVP_SMC_PAS_BASE | GIVP_PAS_CMD_IS_SUPPORTED)) {
        r->x[1] = hw->fail_pas_supported ? 0u : ((r->x[2] == GIVP_PAS_ID_IRIS_VPU) ? 1u : 0u);
    } else if (fn == (GIVP_SMC_PAS_BASE | GIVP_PAS_CMD_INIT_IMAGE)) {
        r->x[1] = (hw->fail_init_image || arg_info != GIVP_SCM_INFO_INIT_IMAGE || r->x[2] != 9u) ? 1u : 0u;
    } else if (fn == (GIVP_SMC_PAS_BASE | GIVP_PAS_CMD_MEM_SETUP)) {
        r->x[1] = (hw->fail_mem_setup || arg_info != GIVP_SCM_INFO_MEM_SETUP
                   || r->x[2] != 9u || r->x[3] != GIVP_CARVEOUT_PHYS
                   || r->x[4] != GIVP_CARVEOUT_BYTES) ? 1u : 0u;
    } else if (fn == (GIVP_SMC_PAS_BASE | GIVP_PAS_CMD_AUTH_AND_RESET)) {
        r->x[1] = (hw->fail_auth_reset || r->x[2] != 9u) ? 1u : 0u;
    } else if (fn == (GIVP_SMC_PAS_BASE | GIVP_PAS_CMD_SHUTDOWN)) {
        r->x[1] = (hw->fail_shutdown || r->x[2] != 9u) ? 1u : 0u;
    }
    return 0;
}

static void mock_fw_process_cmdq(struct mock_hw *hw)
{
    uint8_t cmd_pkt[512];
    uint8_t resp[64];
    uint8_t *qh_cmd;
    uint8_t *qh_msg;
    uint8_t *qbase_cmd;
    uint8_t *qbase_msg;
    uint32_t q_bytes;
    uint32_t rd_off;
    uint32_t wr_off;
    uint32_t pkt_sz;
    uint32_t first_part;
    uint32_t pkt_type;
    uint32_t pkt_id;
    uint32_t msg_wr_off;
    uint32_t new_msg_wr;

    if (!hw->ring || !hw->ring->initialized) {
        return;
    }
    q_bytes = hw->ring->queue_bytes;
    qh_cmd = hw->ring->qtbl_va + 288u + GIVP_HFI_QID_CMD * 56u;
    qbase_cmd = hw->ring->qtbl_va + givp_hfi_queue_offset(GIVP_HFI_QID_CMD, q_bytes);
    rd_off = givp_rd32(qh_cmd + 48) * 4u;
    wr_off = givp_rd32(qh_cmd + 52) * 4u;
    if (rd_off == wr_off) {
        return;
    }

    pkt_sz = givp_rd32(qbase_cmd + rd_off);
    if (pkt_sz < 64u || pkt_sz > sizeof(cmd_pkt)) {
        return;
    }
    if (rd_off + pkt_sz < q_bytes) {
        memcpy(cmd_pkt, qbase_cmd + rd_off, pkt_sz);
        givp_wr32(qh_cmd + 48, (rd_off + pkt_sz) / 4u);
    } else {
        first_part = q_bytes - rd_off;
        memcpy(cmd_pkt, qbase_cmd + rd_off, first_part);
        memcpy(cmd_pkt + first_part, qbase_cmd, pkt_sz - first_part);
        givp_wr32(qh_cmd + 48, (rd_off + pkt_sz - q_bytes) / 4u);
    }

    hw->last_cmd_num_pkts = givp_rd32(cmd_pkt + 28);
    pkt_type = givp_rd32(cmd_pkt + 32 + 4);
    pkt_id   = givp_rd32(cmd_pkt + 32 + 20);
    hw->last_cmd_pkt_type = pkt_type;

    if (pkt_type == GIVP_HFI_CMD_INIT) {
        memset(resp, 0, sizeof(resp));
        givp_wr32(resp + 0, 64u);
        givp_wr32(resp + 4, 0u);
        givp_wr32(resp + 8, 100u);
        givp_wr32(resp + 28, 1u);
        givp_wr32(resp + 32 + 0, 32u);
        givp_wr32(resp + 32 + 4, GIVP_HFI_CMD_INIT);
        givp_wr32(resp + 32 + 8, hw->fail_hfi_sys_init_err
                  ? GIVP_HFI_FW_FLAGS_SYS_ERROR : GIVP_HFI_FW_FLAGS_SUCCESS);
        givp_wr32(resp + 32 + 12, GIVP_HFI_PAYLOAD_NONE);
        givp_wr32(resp + 32 + 16, GIVP_HFI_PORT_NONE);
        givp_wr32(resp + 32 + 20, pkt_id);

        qh_msg = hw->ring->qtbl_va + 288u + GIVP_HFI_QID_MSG * 56u;
        qbase_msg = hw->ring->qtbl_va + givp_hfi_queue_offset(GIVP_HFI_QID_MSG, q_bytes);
        msg_wr_off = givp_rd32(qh_msg + 52) * 4u;
        new_msg_wr = msg_wr_off + 64u;
        if (new_msg_wr < q_bytes) {
            memcpy(qbase_msg + msg_wr_off, resp, 64u);
        } else {
            first_part = q_bytes - msg_wr_off;
            memcpy(qbase_msg + msg_wr_off, resp, first_part);
            memcpy(qbase_msg, resp + first_part, 64u - first_part);
            new_msg_wr -= q_bytes;
        }
        givp_wr32(qh_msg + 52, new_msg_wr / 4u);
        hw->reg_intr_status |= GIVP_WRAPPER_INTR_A2HCPU_BIT;
    } else if (pkt_type == GIVP_HFI_PROP_IMAGE_VERSION) {
        static const char k_ver[] = "VIDEO.VPU.3.3-00068-PROD-1";
        uint8_t ver_resp[96];
        uint32_t ver_total = 96u;
        memset(ver_resp, 0, sizeof(ver_resp));
        givp_wr32(ver_resp + 0, ver_total);
        givp_wr32(ver_resp + 4, 0u);
        givp_wr32(ver_resp + 8, 101u);
        givp_wr32(ver_resp + 28, 1u);
        givp_wr32(ver_resp + 32 + 0, ver_total - 32u);
        givp_wr32(ver_resp + 32 + 4, GIVP_HFI_PROP_IMAGE_VERSION);
        givp_wr32(ver_resp + 32 + 8, GIVP_HFI_FW_FLAGS_SUCCESS);
        givp_wr32(ver_resp + 32 + 12, GIVP_HFI_PAYLOAD_STRING);
        givp_wr32(ver_resp + 32 + 16, GIVP_HFI_PORT_NONE);
        givp_wr32(ver_resp + 32 + 20, pkt_id);
        memcpy(ver_resp + 64, k_ver, sizeof(k_ver));

        qh_msg = hw->ring->qtbl_va + 288u + GIVP_HFI_QID_MSG * 56u;
        qbase_msg = hw->ring->qtbl_va + givp_hfi_queue_offset(GIVP_HFI_QID_MSG, q_bytes);
        msg_wr_off = givp_rd32(qh_msg + 52) * 4u;
        new_msg_wr = msg_wr_off + ver_total;
        if (new_msg_wr < q_bytes) {
            memcpy(qbase_msg + msg_wr_off, ver_resp, ver_total);
        } else {
            first_part = q_bytes - msg_wr_off;
            memcpy(qbase_msg + msg_wr_off, ver_resp, first_part);
            memcpy(qbase_msg, ver_resp + first_part, ver_total - first_part);
            new_msg_wr -= q_bytes;
        }
        givp_wr32(qh_msg + 52, new_msg_wr / 4u);
        hw->reg_intr_status |= GIVP_WRAPPER_INTR_A2HCPU_BIT;
    } else if (pkt_type == GIVP_HFI_CMD_POWER_COLLAPSE) {
        if (!hw->fail_hfi_pc_busy) {
            hw->reg_ctrl_status |= GIVP_CTRL_STATUS_PC_READY;
            hw->reg_tz_cpu |= GIVP_TZ_CPU_STATUS_WFI_BIT;
        }
    }
}

static uint32_t mock_mmio_read32(void *cookie, uint32_t offset)
{
    struct mock_hw *hw = (struct mock_hw *)cookie;

    if (offset == GIVP_REG_WRAPPER_HW_VERSION) {
        return hw->reg_hw_ver;
    }
    if (offset == GIVP_REG_WRAPPER_TZ_CPU_STATUS) {
        return hw->reg_tz_cpu;
    }
    if (offset == GIVP_REG_WRAPPER_INTR_MASK) {
        return hw->reg_intr_mask;
    }
    if (offset == GIVP_REG_WRAPPER_INTR_STATUS) {
        return hw->reg_intr_status;
    }
    if (offset == GIVP_REG_CTRL_STATUS) {
        ++hw->ctrl_polls;
        if (hw->reg_ctrl_init == GIVP_CTRL_INIT_START && hw->ctrl_polls >= 2) {
            if (hw->fail_hfi_boot_fatal) {
                hw->reg_ctrl_status = GIVP_CTRL_STATUS_ERROR_FATAL;
            } else if (!hw->fail_hfi_boot_tmo) {
                hw->reg_ctrl_status |= GIVP_CTRL_STATUS_READY | GIVP_CTRL_STATUS_VCODEC_IDLE;
            }
        }
        return hw->reg_ctrl_status;
    }
    return 0u;
}

static void mock_mmio_write32(void *cookie, uint32_t offset, uint32_t val)
{
    struct mock_hw *hw = (struct mock_hw *)cookie;

    if (offset == GIVP_REG_UC_REGION_ADDR) hw->reg_uc_addr = val;
    else if (offset == GIVP_REG_UC_REGION_SIZE) hw->reg_uc_size = val;
    else if (offset == GIVP_REG_QTBL_ADDR) hw->reg_qtbl_addr = val;
    else if (offset == GIVP_REG_QTBL_INFO) hw->reg_qtbl_info = val;
    else if (offset == GIVP_REG_SFR_ADDR) hw->reg_sfr_addr = val;
    else if (offset == GIVP_REG_CTRL_INIT) hw->reg_ctrl_init = val;
    else if (offset == GIVP_REG_CPU_CS_H2XSOFTINTEN) hw->reg_h2x_en = val;
    else if (offset == GIVP_REG_CPU_CS_X2RPMH) hw->reg_x2rpmh = val;
    else if (offset == GIVP_REG_WRAPPER_INTR_MASK) hw->reg_intr_mask = val;
    else if (offset == GIVP_REG_CPU_CS_A2HSOFTINTCLR) {
        hw->reg_intr_status &= ~GIVP_WRAPPER_INTR_A2HCPU_BIT;
    } else if (offset == GIVP_REG_CPU_IC_SOFTINT && (val & GIVP_SOFTINT_H2A_BIT)) {
        ++hw->last_softint_count;
        mock_fw_process_cmdq(hw);
    }
}

static struct givp_ops make_mock_ops(struct mock_hw *hw)
{
    struct givp_ops ops;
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

static void init_test_ring(struct givp_hfi_ring *ring, uint8_t *slab, uint8_t *sfr)
{
    memset(ring, 0, sizeof(*ring));
    ring->qtbl_va = slab;
    ring->sfr_va = sfr;
    ring->qtbl_phys = UINT64_C(0xc0200000);
    ring->sfr_phys = UINT64_C(0xc0220000);
    ring->qtbl_iova = UINT32_C(0x25900000);
    ring->sfr_iova = UINT32_C(0x25920000);
    ring->queue_bytes = UINT32_C(16384);
}

/* ==========================================================================
 * Test Cases
 * ========================================================================== */

static void test_abi_wire_sizes(void)
{
    CHECK(sizeof(struct givp_hfi_queue_header) == 56u, "HFI queue header must be 56 B");
    CHECK(sizeof(struct givp_hfi_queue_table_header) == 456u, "HFI qtbl header must be 456 B");
    CHECK(sizeof(struct givp_hfi_header) == 32u, "HFI header must be 32 B");
    CHECK(sizeof(struct givp_hfi_packet_hdr) == 32u, "HFI packet header must be 32 B");
}

static void test_pack_validation_and_tamper(void)
{
    size_t pack_len = 0u;
    uint8_t pack_sha[32];
    uint8_t bad_pin[32];
    uint8_t *pack = build_synthetic_vpu_pack(&pack_len, pack_sha);
    uint8_t *copy = NULL;
    struct givp_pack_plan plan;
    struct givp_mem_policy policy;
    uint32_t ov_idx = 0u;

    CHECK(pack != NULL, "synthetic pack allocation");
    if (!pack) {
        return;
    }

    memset(&policy, 0, sizeof(policy));
    policy.xnu_ram_base = UINT64_C(0xb0000000);
    policy.xnu_ram_bytes = UINT64_C(0x20000000);

    CHECK(givp_validate_pack(pack, pack_len, pack_sha, &policy, &plan, &ov_idx) == GIVP_OK,
          "valid synthetic GVFWPK1 pack passes");
    CHECK(plan.seg_count == 2u, "synthetic pack has 2 nonempty PT_LOAD segments");
    CHECK(plan.carveout_phys == GIVP_CARVEOUT_PHYS, "carveout phys matches video_region");
    CHECK(plan.load_bytes <= GIVP_CARVEOUT_BYTES, "load_bytes fits 8 MiB carveout");

    /* Wrong compiled pin -> GIVP_ERR_PIN. */
    memcpy(bad_pin, pack_sha, 32u);
    bad_pin[0] ^= 0xffu;
    CHECK(givp_validate_pack(pack, pack_len, bad_pin, &policy, &plan, &ov_idx) == GIVP_ERR_PIN,
          "wrong digest pin rejected");

    /* Tamper payload byte -> GIVP_ERR_SHA256. */
    copy = (uint8_t *)malloc(pack_len);
    CHECK(copy != NULL, "copy malloc");
    if (copy) {
        memcpy(copy, pack, pack_len);
        copy[8192u + 17u] ^= 0x01u;
        CHECK(givp_validate_pack(copy, pack_len, NULL, &policy, &plan, &ov_idx) == GIVP_ERR_SHA256,
              "payload bit-flip caught by payload_sha256");

        /* Tamper header field -> GIVP_ERR_SHA256. */
        memcpy(copy, pack, pack_len);
        copy[76] ^= 0x01u;
        CHECK(givp_validate_pack(copy, pack_len, NULL, &policy, &plan, &ov_idx) == GIVP_ERR_SHA256,
              "header bit-flip caught by header_sha256");

        /* Bad magic -> GIVP_ERR_PACK. */
        memcpy(copy, pack, pack_len);
        copy[0] = 'X';
        CHECK(givp_validate_pack(copy, pack_len, NULL, &policy, &plan, &ov_idx) == GIVP_ERR_PACK,
              "bad magic rejected");

        /* Unaligned size -> GIVP_ERR_PACK. */
        CHECK(givp_validate_pack(copy, pack_len - 16u, NULL, &policy, &plan, &ov_idx) == GIVP_ERR_PACK,
              "unaligned pack size rejected");
        free(copy);
    }

    /* XNU RAM overlap with video_region@9bb00000 -> GIVP_ERR_OVERLAP. */
    policy.xnu_ram_base = UINT64_C(0x9b000000);
    policy.xnu_ram_bytes = UINT64_C(0x02000000);
    CHECK(givp_validate_pack(pack, pack_len, pack_sha, &policy, &plan, &ov_idx) == GIVP_ERR_OVERLAP,
          "XNU RAM overlapping video_region rejected");
    CHECK(ov_idx == 101u, "XNU RAM conflict index reported");

    /* Disjointness table catches every Ace 5 reserved hardware carveout. */
    {
        uint32_t count = 0u;
        const struct givp_phys_region *excl = givp_hw_exclusions(&count);
        uint32_t i;
        for (i = 0u; i < count; ++i) {
            uint32_t cid = 999u;
            int rc = givp_check_phys_disjoint(excl[i].base + 4096u, 4096u, 0, 1, NULL, &cid);
            CHECK(rc == GIVP_ERR_OVERLAP && cid == i, "hardware exclusion region overlap caught");
        }
    }

    free(pack);
}

static void test_full_cold_boot_and_pc_prep(void)
{
    size_t pack_len = 0u;
    uint8_t pack_sha[32];
    uint8_t *pack = build_synthetic_vpu_pack(&pack_len, pack_sha);
    uint8_t *carveout = (uint8_t *)malloc(GIVP_CARVEOUT_BYTES);
    uint8_t *slab = (uint8_t *)calloc(1u, givp_hfi_total_slab_bytes(16384u));
    uint8_t *sfr = (uint8_t *)calloc(1u, GIVP_HFI_SFR_BYTES);
    struct givp_hfi_ring ring;
    struct mock_hw hw;
    struct givp_ops ops;
    struct givp_state st;
    struct givp_mem_policy policy;
    char status_buf[256];
    char tiny_buf[16];
    int rc;

    CHECK(pack && carveout && slab && sfr, "allocations for happy-path test");
    if (!pack || !carveout || !slab || !sfr) {
        free(pack); free(carveout); free(slab); free(sfr);
        return;
    }
    memset(carveout, 0xee, GIVP_CARVEOUT_BYTES);
    init_test_ring(&ring, slab, sfr);
    mock_hw_init(&hw, carveout, &ring);
    hw.inject_scm_intr_once = 1;
    hw.inject_scm_busy_once = 1;
    ops = make_mock_ops(&hw);
    memset(&st, 0, sizeof(st));
    memset(&policy, 0, sizeof(policy));
    policy.xnu_ram_base = UINT64_C(0xb0000000);
    policy.xnu_ram_bytes = UINT64_C(0x20000000);

    rc = givp_cold_boot_and_init(&ops, &st, &ring, pack, pack_len, pack_sha, &policy, NULL);
    CHECK(rc == GIVP_OK, "full cold_boot_and_init succeeds");
    CHECK(st.phase == GIVP_PHASE_SYS_READY, "phase reached SYS_READY");
    CHECK(st.pas_supported == 1u && st.vpu_running == 1u, "PAS 9 running");
    CHECK(st.scm.interrupt_resumes == 1u, "SCM INTERRUPTED resume handled");
    CHECK(st.scm.busy_retries == 1u, "SCM BUSY retry handled");
    CHECK(st.copied_bytes == 4096u + 8192u, "exact file-backed bytes copied");
    CHECK(st.zeroed_bytes == (4718592u - 8192u), "exact 4.5 MiB BSS zeroed");
    CHECK(st.max_chunk_bytes <= GIVP_MAX_COPY_CHUNK_BYTES, "all WC chunks <= 2 MiB");
    CHECK(st.copy_chunks == 5u, "2 file chunks + 3 BSS chunks (<=2 MiB each)");
    CHECK(st.cache_clean_calls >= 6u, "dc cvac called on MDT + every chunk + HFI queues");
    CHECK(carveout[0] == pack[8192u] && carveout[4095u] == pack[8192u + 4095u], "seg0 bytes written");
    CHECK(carveout[0x10000u + 8192u] == 0u && carveout[0x10000u + 4718591u] == 0u, "seg1 BSS zeroed");
    CHECK(hw.reg_qtbl_info == GIVP_QTBL_INFO_ENABLED, "QTBL_INFO enabled");
    CHECK(hw.reg_qtbl_addr == ring.qtbl_iova, "QTBL_ADDR programmed");
    CHECK(hw.reg_sfr_addr == (ring.sfr_iova | GIVP_HFI_VIDEO_ARCH_LX), "SFR_ADDR | VIDEO_ARCH_LX");
    CHECK(hw.reg_h2x_en == GIVP_H2XSOFTINTEN_ENABLE, "H2XSOFTINTEN enabled");
    CHECK(hw.reg_x2rpmh == 0u, "X2RPMH unmasked");
    CHECK(hw.last_cmd_pkt_type == GIVP_HFI_CMD_INIT && hw.last_cmd_num_pkts == 8u,
          "HFI_CMD_INIT + 7 SM8650 UBWC 4.0 packets enqueued");
    CHECK(st.wrapper_hw_version == UINT32_C(0x30300001), "WRAPPER_HW_VERSION read");
    CHECK(st.hfi_ready == 1u && st.hfi_sys_init_ack == 1u, "HFI ready & SYS_INIT acked");

    /* Exercise ring wrap-around explicitly near end of 16 KiB CMDQ & MSGQ. */
    {
        uint8_t *qh_cmd = ring.qtbl_va + 288u + GIVP_HFI_QID_CMD * 56u;
        uint8_t *qh_msg = ring.qtbl_va + 288u + GIVP_HFI_QID_MSG * 56u;
        givp_wr32(qh_cmd + 48, (ring.queue_bytes - 32u) / 4u);
        givp_wr32(qh_cmd + 52, (ring.queue_bytes - 32u) / 4u);
        givp_wr32(qh_msg + 48, (ring.queue_bytes - 24u) / 4u);
        givp_wr32(qh_msg + 52, (ring.queue_bytes - 24u) / 4u);
        rc = givp_hfi_sys_init(&ops, &ring, NULL, &st, 20u);
        CHECK(rc == GIVP_OK, "HFI CMDQ + MSGQ wrap-around write/read succeeds");
    }

    /* Query HFI_PROP_IMAGE_VERSION -> firmware build string. */
    rc = givp_hfi_get_image_version(&ops, &ring, &st, 20u);
    CHECK(rc == GIVP_OK && st.hfi_image_ver_ok == 1u
          && strcmp(st.fw_image_version, "VIDEO.VPU.3.3-00068-PROD-1") == 0,
          "HFI_PROP_IMAGE_VERSION retrieves Iris v3.3 firmware string");
    CHECK(sizeof(struct givp_state) <= 16384u, "givp_state size <= 16384 B");

    /* HFI_SYS_PC_PREP handshake -> PC_READY. */
    rc = givp_hfi_sys_pc_prep(&ops, &ring, &st, 10u);
    CHECK(rc == GIVP_OK && st.hfi_pc_ready == 1u && st.phase == GIVP_PHASE_PC_READY,
          "HFI_SYS_PC_PREP reaches PC_READY");

    /* Status formatter checks. */
    CHECK(giulia_iris_vpu_format_status(&st, status_buf, sizeof(status_buf)) > 40u,
          "status formatter produces full line");
    CHECK(strstr(status_buf, "GIULIA IRIS VPU: phase=pc-ready rc=ok pas9=1 auth=1") != NULL,
          "status line contains phase/rc/pas9/auth");
    CHECK(strstr(status_buf, "imgver=VIDEO.VPU.3.3-00068-PROD-1") != NULL,
          "status line contains firmware image version");
    CHECK(giulia_iris_vpu_format_status(&st, tiny_buf, sizeof(tiny_buf)) == sizeof(tiny_buf) - 1u,
          "tiny buffer truncates safely with NUL");
    CHECK(giulia_iris_vpu_format_status(NULL, status_buf, sizeof(status_buf)) > 0u,
          "NULL state formats safely");
    CHECK(giulia_iris_vpu_format_status(&st, status_buf, 0u) == 0u,
          "zero-cap buffer returns 0 safely");

    /* Clean shutdown. */
    rc = givp_pas_shutdown(&ops, &st);
    CHECK(rc == GIVP_OK && st.phase == GIVP_PHASE_SHUTDOWN && st.vpu_running == 0u,
          "clean PAS_SHUTDOWN(9) completes");
    CHECK(hw.mdt_free_calls == 1 && hw.hw_release_calls == 1, "MDT & HW resources released");

    free(pack);
    free(carveout);
    free(slab);
    free(sfr);
}

static void test_rollback_and_quarantine_paths(void)
{
    size_t pack_len = 0u;
    uint8_t pack_sha[32];
    uint8_t *pack = build_synthetic_vpu_pack(&pack_len, pack_sha);
    uint8_t *slab = (uint8_t *)calloc(1u, givp_hfi_total_slab_bytes(16384u));
    uint8_t *sfr = (uint8_t *)calloc(1u, GIVP_HFI_SFR_BYTES);
    struct givp_hfi_ring ring;
    struct mock_hw hw;
    struct givp_ops ops;
    struct givp_state st;
    int rc;

    CHECK(pack && slab && sfr, "allocations for rollback tests");
    if (!pack || !slab || !sfr) {
        free(pack); free(slab); free(sfr);
        return;
    }

    /* Case 1: WC copy failure after PAS_MEM_SETUP -> mandatory PAS_SHUTDOWN(9) rollback. */
    init_test_ring(&ring, slab, sfr);
    mock_hw_init(&hw, NULL, &ring);
    hw.fail_wc_chunk_at = 2;
    ops = make_mock_ops(&hw);
    memset(&st, 0, sizeof(st));
    rc = givp_pas_boot(&ops, &st, pack, pack_len, pack_sha, NULL);
    CHECK(rc == GIVP_ERR_WC_COPY, "WC failure returns GIVP_ERR_WC_COPY");
    CHECK(st.rollback_attempted == 1u && st.rollback_ok == 1u && st.quarantined == 0u,
          "WC failure cleanly rolled back via PAS_SHUTDOWN(9)");
    CHECK(hw.mdt_free_calls == 1 && hw.hw_release_calls == 1, "WC failure released MDT & HW");

    /* Case 2: HFI_CTRL_ERROR_FATAL after PAS_AUTH_AND_RESET -> clean PAS_SHUTDOWN(9) rollback. */
    init_test_ring(&ring, slab, sfr);
    mock_hw_init(&hw, NULL, &ring);
    hw.fail_hfi_boot_fatal = 1;
    ops = make_mock_ops(&hw);
    memset(&st, 0, sizeof(st));
    rc = givp_cold_boot_and_init(&ops, &st, &ring, pack, pack_len, pack_sha, NULL, NULL);
    CHECK(rc == GIVP_ERR_HFI_BOOT_FATAL, "HFI fatal status detected");
    CHECK(st.rollback_attempted == 1u && st.rollback_ok == 1u && st.vpu_running == 0u,
          "HFI boot fatal rolled back PAS 9 cleanly");

    /* Case 3: HFI_CMD_INIT system error -> clean PAS_SHUTDOWN(9) rollback. */
    init_test_ring(&ring, slab, sfr);
    mock_hw_init(&hw, NULL, &ring);
    hw.fail_hfi_sys_init_err = 1;
    ops = make_mock_ops(&hw);
    memset(&st, 0, sizeof(st));
    rc = givp_cold_boot_and_init(&ops, &st, &ring, pack, pack_len, pack_sha, NULL, NULL);
    CHECK(rc == GIVP_ERR_HFI_SYS_INIT, "HFI_CMD_INIT system error detected");
    CHECK(st.rollback_attempted == 1u && st.rollback_ok == 1u, "HFI_CMD_INIT failure rolled back");

    /* Case 4: MDT DMA address collides with camera-icp -> rejected before SCM INIT_IMAGE. */
    init_test_ring(&ring, slab, sfr);
    mock_hw_init(&hw, NULL, &ring);
    hw.mdt_pa_to_return = UINT64_C(0x9b300000); /* camera-icp! */
    ops = make_mock_ops(&hw);
    memset(&st, 0, sizeof(st));
    rc = givp_pas_boot(&ops, &st, pack, pack_len, pack_sha, NULL);
    CHECK(rc == GIVP_ERR_METADATA && hw.mdt_free_calls == 1,
          "MDT overlapping camera-icp rejected and freed");

    /* Case 5: PAS_AUTH_AND_RESET fails AND PAS_SHUTDOWN fails -> quarantined! */
    init_test_ring(&ring, slab, sfr);
    mock_hw_init(&hw, NULL, &ring);
    hw.fail_auth_reset = 1;
    hw.fail_shutdown = 1;
    ops = make_mock_ops(&hw);
    memset(&st, 0, sizeof(st));
    rc = givp_pas_boot(&ops, &st, pack, pack_len, pack_sha, NULL);
    CHECK(rc == GIVP_ERR_SCM_SECURE && st.quarantined == 1u && st.rollback_ok == 0u,
          "failed PAS_SHUTDOWN quarantines state");
    CHECK(givp_pas_boot(&ops, &st, pack, pack_len, pack_sha, NULL) == GIVP_ERR_QUARANTINED,
          "quarantined state refuses retry");

    free(pack);
    free(slab);
    free(sfr);
}

static void test_real_pack_file(const char *path)
{
    FILE *fp = fopen(path, "rb");
    long fsz;
    uint8_t *buf;
    uint8_t *slab;
    uint8_t *sfr;
    uint8_t sha[32];
    struct givp_hfi_ring ring;
    struct mock_hw hw;
    struct givp_ops ops;
    struct givp_state st;
    int rc;

    CHECK(fp != NULL, "open real GVFWPK1 pack file");
    if (!fp) {
        return;
    }
    fseek(fp, 0, SEEK_END);
    fsz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    CHECK(fsz >= 4096 && fsz <= (long)GIVP_MAX_PACK_BYTES, "real pack file size bounded");
    buf = (uint8_t *)malloc((size_t)fsz);
    slab = (uint8_t *)calloc(1u, givp_hfi_total_slab_bytes(16384u));
    sfr = (uint8_t *)calloc(1u, GIVP_HFI_SFR_BYTES);
    CHECK(buf && slab && sfr && fread(buf, 1u, (size_t)fsz, fp) == (size_t)fsz, "read real pack");
    fclose(fp);
    if (!buf || !slab || !sfr) {
        free(buf); free(slab); free(sfr);
        return;
    }

    gwh_sha256(buf, (size_t)fsz, sha);
    init_test_ring(&ring, slab, sfr);
    mock_hw_init(&hw, NULL, &ring);
    ops = make_mock_ops(&hw);
    memset(&st, 0, sizeof(st));

    rc = givp_cold_boot_and_init(&ops, &st, &ring, buf, (size_t)fsz, sha, NULL, NULL);
    CHECK(rc == GIVP_OK, "real stock Ace 5 vpu33_4v.mbn GVFWPK1 cold_boot_and_init passes");
    CHECK(st.copied_bytes == 1282592u, "real vpu33_4v.mbn copied_bytes == 1,282,592");
    CHECK(st.zeroed_bytes == 7031280u, "real vpu33_4v.mbn zeroed_bytes == 7,031,280");
    CHECK(st.max_chunk_bytes <= GIVP_MAX_COPY_CHUNK_BYTES, "real vpu33_4v.mbn chunks <= 2 MiB");
    CHECK(st.hfi_sys_init_ack == 1u, "real vpu33_4v.mbn HFI SYS_INIT acked");
    CHECK(givp_pas_shutdown(&ops, &st) == GIVP_OK, "real vpu33_4v.mbn clean shutdown");

    printf("REAL PACK OK: bytes=%ld copied=%llu zeroed=%llu chunks=%u max_chunk=%u\n",
           fsz, (unsigned long long)st.copied_bytes, (unsigned long long)st.zeroed_bytes,
           st.copy_chunks, st.max_chunk_bytes);

    free(buf);
    free(slab);
    free(sfr);
}

int main(int argc, char **argv)
{
    test_abi_wire_sizes();
    test_pack_validation_and_tamper();
    test_full_cold_boot_and_pc_prep();
    test_rollback_and_quarantine_paths();
    if (argc > 1 && argv[1] && argv[1][0] != '\0') {
        test_real_pack_file(argv[1]);
    }
    if (g_failures != 0) {
        fprintf(stderr, "ios16_iris_vpu_pas: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("ios16_iris_vpu_pas: ALL TESTS PASSED\n");
    return 0;
}
