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
    int fail_cp_avail;
    int fail_cp_protect;
    int fail_shutdown;
    int fail_wc_chunk_at;
    int fail_cache_clean_at;
    int fail_hfi_boot_fatal;
    int fail_hfi_boot_tmo;
    int fail_hfi_sys_init_err;
    int fail_hfi_pc_busy;
    int use_embedded_nul_imgver;

    /* Recorded calls. */
    uint32_t scm_log[64];
    uint32_t scm_log_count;
    uint32_t cp_protect_calls;
    uint32_t ahb_bridge_seq[4];
    uint32_t ahb_bridge_writes;
    int wc_calls;
    int cache_calls;
    uint32_t last_softint_count;
    uint32_t last_cmd_pkt_type;
    uint32_t last_cmd_num_pkts;

    /* Session lifecycle mock knobs & trace. */
    int inject_sess_open_fw_err;
    uint32_t sess_fw_err_code;
    int inject_sess_open_tmo;
    int inject_sess_close_tmo;
    int inject_sess_open_wd;
    uint32_t sess_cmd_log[16];
    uint32_t sess_cmd_sid_log[16];
    uint32_t sess_cmd_count;
    uint32_t teardown_seq[4];
    uint32_t teardown_seq_count;

    /* Decode probe mock knobs & trace. */
    int inject_dec_mode;
    int inject_dec_sub_err;
    uint32_t dec_buf_types[32];
    uint32_t dec_buf_ports[32];
    uint32_t dec_buf_count;
    uint32_t dec_last_buf_size;
    uint32_t dec_last_buf_data_size;
    uint32_t dec_last_buf_flags;
    uint32_t dec_comv_count_seen;
    uint32_t dec_out_opb_seen;
    uint32_t dec_out_fmt_seen;
    uint32_t dec_out_stride_y;
    uint32_t dec_out_scanline_y;
    uint32_t dec_out_stride_uv;
    uint32_t dec_out_scanline_uv;
    uint32_t dec_psc_echo_count;
    uint32_t dec_drain_seen;
    uint32_t dec_resume_seen;
    uint32_t dec_start_ports[4];
    uint32_t dec_start_count;
    uint32_t dec_stop_ports[4];
    uint32_t dec_stop_count;
    uint32_t dec_raw_done_sent;
    uint8_t *dec_raw_mock_va;
    uint32_t dec_raw_mock_bytes;

    /* Simulated registers. */
    uint32_t reg_hw_ver;
    uint32_t reg_tz_cpu;
    uint32_t reg_ctrl_init;
    uint32_t reg_ctrl_status;
    uint32_t reg_qtbl_info;
    uint32_t reg_qtbl_addr;
    uint32_t reg_sciacmdarg3;
    uint32_t reg_mmap_addr;
    uint32_t reg_uc_addr;
    uint32_t reg_uc_size;
    uint32_t reg_sfr_addr;
    uint32_t reg_h2x_en;
    uint32_t reg_x2rpmh;
    uint32_t reg_core_clk_cfg;
    uint32_t reg_preset_a013c;
    uint32_t reg_noc_qos[10];
    uint32_t reg_intr_mask;
    uint32_t reg_intr_status;
    uint32_t reg_core_pwr_stat;
    uint32_t reg_vcodec_idle0;
    uint32_t reg_aon_lpi_ctrl;
    uint32_t reg_aon_lpi_stat;
    uint32_t reg_cpu_lpi_ctrl;
    uint32_t reg_cpu_lpi_stat;
    uint32_t reg_dbg_lpi_ctrl;
    uint32_t reg_dbg_lpi_stat;
    uint32_t reg_noc_erl_mainctl;
    uint32_t reg_noc_sbm_faultinen0;
    uint32_t reg_noc_errlog[8];
    uint32_t ctrl_init_mutate_to;
    uint32_t ctrl_init_mutate_at;
    uint32_t reg_tz_axi_clk;
    uint32_t reg_tz_qns_reset;
    uint32_t qns_reset_seq[4];
    uint32_t qns_reset_writes;
    uint32_t axi_clk_seq[4];
    uint32_t axi_clk_writes;
    uint32_t cpu_lpi_writes;
    uint32_t dbg_lpi_writes;
    uint32_t lpi_busy_retries;
    uint32_t lpi_ctrl_writes;
    int ctrl_polls;
};

static void mock_hw_init(struct mock_hw *hw, uint8_t *carveout_mem, struct givp_hfi_ring *ring)
{
    memset(hw, 0, sizeof(*hw));
    hw->auth_allow = 1;
    hw->mdt_pa_to_return = UINT64_C(0xc0010000);
    hw->reg_hw_ver = UINT32_C(0x30300001); /* Iris v3.3 */
    hw->reg_tz_cpu = GIVP_TZ_CPU_STATUS_WFI_BIT;
    hw->reg_core_clk_cfg = UINT32_C(0x11);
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
        if (fn == GIVP_SMC_INFO_AVAIL_STD && r->x[2] == GIVP_SMC_MP_VIDEO_VAR_ID && hw->fail_cp_avail) {
            r->x[1] = 0u;
        } else {
            r->x[1] = 1u;
        }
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
    } else if (fn == GIVP_SMC_MP_VIDEO_VAR) {
        ++hw->cp_protect_calls;
        r->x[1] = (hw->fail_cp_protect || arg_info != GIVP_SCM_INFO_MP_VIDEO_VAR
                   || r->x[2] != GIVP_CP_START_SM8650
                   || r->x[3] != GIVP_CP_SIZE_SM8650
                   || r->x[4] != GIVP_CP_NONPIXEL_START_SM8650
                   || r->x[5] != GIVP_CP_NONPIXEL_SIZE_SM8650) ? 1u : 0u;
    } else if (fn == (GIVP_SMC_PAS_BASE | GIVP_PAS_CMD_SHUTDOWN)) {
        if (hw->teardown_seq_count < 4u) {
            hw->teardown_seq[hw->teardown_seq_count++] = GIVP_PAS_CMD_SHUTDOWN;
        }
        r->x[1] = (hw->fail_shutdown || r->x[2] != 9u) ? 1u : 0u;
    }
    return 0;
}

static void mock_push_msg(struct mock_hw *hw, const uint8_t *msg, uint32_t len)
{
    uint32_t q_bytes = hw->ring->queue_bytes;
    uint8_t *qh_msg = hw->ring->qtbl_va + 288u + GIVP_HFI_QID_MSG * 56u;
    uint8_t *qbase_msg = hw->ring->qtbl_va + givp_hfi_queue_offset(GIVP_HFI_QID_MSG, q_bytes);
    uint32_t msg_wr_off = givp_rd32(qh_msg + 52) * 4u;
    uint32_t new_msg_wr = msg_wr_off + len;
    if (new_msg_wr < q_bytes) {
        memcpy(qbase_msg + msg_wr_off, msg, len);
    } else {
        uint32_t first_part = q_bytes - msg_wr_off;
        memcpy(qbase_msg + msg_wr_off, msg, first_part);
        memcpy(qbase_msg, msg + first_part, len - first_part);
        new_msg_wr -= q_bytes;
    }
    givp_wr32(qh_msg + 52, new_msg_wr / 4u);
    hw->reg_intr_status |= GIVP_WRAPPER_INTR_A2HCPU_BIT;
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
        static const uint8_t k_ver_nul[] = {
            0u, 0u, 0u, 'v', 'i', 'd', 'e', 'o', '-', 'f', 'w', '.', '3', '.', '4',
            0u, 0u, 'P', 'R', 'O', 'D', 0u, 0u, 0u
        };
        uint8_t ver_resp[128];
        uint32_t ver_total = 128u;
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
        if (hw->use_embedded_nul_imgver) {
            memcpy(ver_resp + 64, k_ver_nul, sizeof(k_ver_nul));
        } else {
            memcpy(ver_resp + 64, k_ver, sizeof(k_ver));
        }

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
        if (hw->teardown_seq_count < 4u) {
            hw->teardown_seq[hw->teardown_seq_count++] = GIVP_HFI_CMD_POWER_COLLAPSE;
        }
        if (!hw->fail_hfi_pc_busy) {
            hw->reg_ctrl_status |= GIVP_CTRL_STATUS_PC_READY;
            hw->reg_tz_cpu |= GIVP_TZ_CPU_STATUS_WFI_BIT;
        }
    } else if (pkt_type == GIVP_HFI_CMD_OPEN || pkt_type == GIVP_HFI_CMD_CLOSE
               || pkt_type == GIVP_HFI_CMD_SUBSCRIBE_MODE
               || pkt_type == GIVP_HFI_CMD_START
               || pkt_type == GIVP_HFI_CMD_STOP
               || pkt_type == GIVP_HFI_CMD_DRAIN
               || pkt_type == GIVP_HFI_CMD_RESUME
               || pkt_type == GIVP_HFI_CMD_BUFFER
               || pkt_type == GIVP_HFI_PROP_CODEC
               || pkt_type == GIVP_HFI_PROP_DEC_DEFAULT_HDR
               || pkt_type == GIVP_HFI_PROP_BITSTREAM_RES
               || pkt_type == GIVP_HFI_PROP_COMV_BUF_COUNT
               || pkt_type == GIVP_HFI_PROP_OPB_ENABLE) {
        uint32_t hdr_sid = givp_rd32(cmd_pkt + 4);
        uint32_t n_pkts = givp_rd32(cmd_pkt + 28);
        uint32_t p_off = 32u;
        uint32_t k;

        for (k = 0u; k < n_pkts && p_off + 32u <= pkt_sz; ++k) {
            uint32_t sz_k = givp_rd32(cmd_pkt + p_off + 0);
            uint32_t ty_k = givp_rd32(cmd_pkt + p_off + 4);
            uint32_t port_k = givp_rd32(cmd_pkt + p_off + 16);
            if (sz_k < 32u || sz_k > pkt_sz - p_off) {
                break;
            }
            if (hw->sess_cmd_count < 16u) {
                hw->sess_cmd_log[hw->sess_cmd_count] = ty_k;
                hw->sess_cmd_sid_log[hw->sess_cmd_count] = hdr_sid;
                ++hw->sess_cmd_count;
            }
            if (ty_k == GIVP_HFI_PROP_COMV_BUF_COUNT && sz_k >= 36u) {
                hw->dec_comv_count_seen = givp_rd32(cmd_pkt + p_off + 32u);
            } else if (ty_k == GIVP_HFI_PROP_OPB_ENABLE && sz_k >= 36u) {
                hw->dec_out_opb_seen = givp_rd32(cmd_pkt + p_off + 32u);
            } else if (ty_k == GIVP_HFI_PROP_COLOR_FORMAT && port_k == GIVP_HFI_PORT_RAW && sz_k >= 36u) {
                hw->dec_out_fmt_seen = givp_rd32(cmd_pkt + p_off + 32u);
            } else if (ty_k == GIVP_HFI_PROP_LINEAR_STRIDE_SL && port_k == GIVP_HFI_PORT_RAW && sz_k >= 40u) {
                uint32_t ly = givp_rd32(cmd_pkt + p_off + 32u);
                uint32_t luv = givp_rd32(cmd_pkt + p_off + 36u);
                hw->dec_out_stride_y = ly >> 16u;
                hw->dec_out_scanline_y = ly & UINT32_C(0xffff);
                hw->dec_out_stride_uv = luv >> 16u;
                hw->dec_out_scanline_uv = luv & UINT32_C(0xffff);
            } else if (port_k == GIVP_HFI_PORT_RAW && (
                       ty_k == GIVP_HFI_PROP_BITSTREAM_RES
                       || ty_k == GIVP_HFI_PROP_CROP_OFFSETS
                       || ty_k == GIVP_HFI_PROP_LUMA_CHROMA_BD
                       || ty_k == GIVP_HFI_PROP_CODED_FRAMES
                       || ty_k == GIVP_HFI_PROP_BUF_FW_MIN_OUT
                       || ty_k == GIVP_HFI_PROP_PIC_ORDER_CNT
                       || ty_k == GIVP_HFI_PROP_PROFILE
                       || ty_k == GIVP_HFI_PROP_LEVEL
                       || ty_k == GIVP_HFI_PROP_SIG_COLOR_INFO)) {
                ++hw->dec_psc_echo_count;
            }
            p_off += sz_k;
        }

        if ((pkt_type == GIVP_HFI_CMD_STOP || pkt_type == GIVP_HFI_CMD_CLOSE)
            && hw->teardown_seq_count < 4u) {
            hw->teardown_seq[hw->teardown_seq_count++] = pkt_type;
        }

        if (pkt_type == GIVP_HFI_CMD_SUBSCRIBE_MODE) {
            uint8_t sresp[68];
            uint32_t sresp_sz = hw->inject_dec_sub_err ? 68u : 64u;
            memset(sresp, 0, sizeof(sresp));
            givp_wr32(sresp + 0, sresp_sz);
            givp_wr32(sresp + 4, hdr_sid);
            givp_wr32(sresp + 8, 210u);
            givp_wr32(sresp + 28, 1u);
            givp_wr32(sresp + 32 + 0, sresp_sz - 32u);
            givp_wr32(sresp + 32 + 4, GIVP_HFI_CMD_SUBSCRIBE_MODE);
            if (hw->inject_dec_sub_err) {
                givp_wr32(sresp + 32 + 8, GIVP_HFI_FW_FLAGS_SESS_ERROR);
                givp_wr32(sresp + 32 + 12, GIVP_HFI_PAYLOAD_U32);
                givp_wr32(sresp + 32 + 20, pkt_id);
                givp_wr32(sresp + 64, GIVP_HFI_ERR_FATAL);
            } else {
                givp_wr32(sresp + 32 + 8, GIVP_HFI_FW_FLAGS_SUCCESS);
                givp_wr32(sresp + 32 + 12, GIVP_HFI_PAYLOAD_NONE);
                givp_wr32(sresp + 32 + 20, pkt_id);
            }
            mock_push_msg(hw, sresp, sresp_sz);
        } else if (pkt_type == GIVP_HFI_CMD_START) {
            uint32_t sport = givp_rd32(cmd_pkt + 32u + 16u);
            if (hw->dec_start_count < 4u) {
                hw->dec_start_ports[hw->dec_start_count++] = sport;
            }
            if (hw->inject_dec_mode == 2 && sport == GIVP_HFI_PORT_BITSTREAM) {
                uint8_t eres[68];
                memset(eres, 0, sizeof(eres));
                givp_wr32(eres + 0, 68u);
                givp_wr32(eres + 4, hdr_sid);
                givp_wr32(eres + 8, 211u);
                givp_wr32(eres + 28, 1u);
                givp_wr32(eres + 32 + 0, 36u);
                givp_wr32(eres + 32 + 4, GIVP_HFI_CMD_START);
                givp_wr32(eres + 32 + 8, GIVP_HFI_FW_FLAGS_SESS_ERROR);
                givp_wr32(eres + 32 + 12, GIVP_HFI_PAYLOAD_U32);
                givp_wr32(eres + 32 + 20, pkt_id);
                givp_wr32(eres + 64, GIVP_HFI_ERR_BUFFER_NOT_SET);
                mock_push_msg(hw, eres, 68u);
            } else if (hw->inject_dec_mode != 3) {
                uint8_t sresp[64];
                memset(sresp, 0, sizeof(sresp));
                givp_wr32(sresp + 0, 64u);
                givp_wr32(sresp + 4, hdr_sid);
                givp_wr32(sresp + 8, 211u);
                givp_wr32(sresp + 28, 1u);
                givp_wr32(sresp + 32 + 0, 32u);
                givp_wr32(sresp + 32 + 4, GIVP_HFI_CMD_START);
                givp_wr32(sresp + 32 + 8, GIVP_HFI_FW_FLAGS_SUCCESS);
                givp_wr32(sresp + 32 + 12, GIVP_HFI_PAYLOAD_NONE);
                givp_wr32(sresp + 32 + 20, pkt_id);
                mock_push_msg(hw, sresp, 64u);
            }
        } else if (pkt_type == GIVP_HFI_CMD_STOP) {
            uint32_t sport = givp_rd32(cmd_pkt + 32u + 16u);
            uint8_t sresp[64];
            if (hw->dec_stop_count < 4u) {
                hw->dec_stop_ports[hw->dec_stop_count++] = sport;
            }
            memset(sresp, 0, sizeof(sresp));
            givp_wr32(sresp + 0, 64u);
            givp_wr32(sresp + 4, hdr_sid);
            givp_wr32(sresp + 8, 212u);
            givp_wr32(sresp + 28, 1u);
            givp_wr32(sresp + 32 + 0, 32u);
            givp_wr32(sresp + 32 + 4, GIVP_HFI_CMD_STOP);
            givp_wr32(sresp + 32 + 8, GIVP_HFI_FW_FLAGS_SUCCESS);
            givp_wr32(sresp + 32 + 12, GIVP_HFI_PAYLOAD_NONE);
            givp_wr32(sresp + 32 + 20, pkt_id);
            mock_push_msg(hw, sresp, 64u);
        } else if (pkt_type == GIVP_HFI_CMD_RESUME) {
            ++hw->dec_resume_seen;
        } else if (pkt_type == GIVP_HFI_CMD_DRAIN) {
            ++hw->dec_drain_seen;
            if (hw->inject_dec_mode == 1 && hw->dec_raw_mock_va && !hw->dec_raw_done_sent) {
                uint32_t r;
                uint32_t c;
                uint32_t sy = 384u;
                uint32_t sh = 256u;
                uint32_t y_bytes = sy * sh;
                memset(hw->dec_raw_mock_va, 0, hw->dec_raw_mock_bytes);
                for (r = 0u; r < 240u; ++r) {
                    for (c = 0u; c < 320u; ++c) {
                        uint32_t off = r * sy + c;
                        if (off < hw->dec_raw_mock_bytes) {
                            hw->dec_raw_mock_va[off] = (uint8_t)((16u + ((r + c) & 0x7fu)) & 0xffu);
                        }
                    }
                }
                for (r = y_bytes; r < hw->dec_raw_mock_bytes; ++r) {
                    hw->dec_raw_mock_va[r] = 0x80u;
                }
                {
                    uint8_t bd_msg[32u + 32u + 64u];
                    memset(bd_msg, 0, sizeof(bd_msg));
                    givp_wr32(bd_msg + 0, (uint32_t)sizeof(bd_msg));
                    givp_wr32(bd_msg + 4, hdr_sid);
                    givp_wr32(bd_msg + 8, 225u);
                    givp_wr32(bd_msg + 28, 1u);
                    givp_wr32(bd_msg + 32 + 0, 96u);
                    givp_wr32(bd_msg + 32 + 4, GIVP_HFI_CMD_BUFFER);
                    givp_wr32(bd_msg + 32 + 8, GIVP_HFI_FW_FLAGS_SUCCESS);
                    givp_wr32(bd_msg + 32 + 12, GIVP_HFI_PAYLOAD_STRUCTURE);
                    givp_wr32(bd_msg + 32 + 16, GIVP_HFI_PORT_RAW);
                    givp_wr32(bd_msg + 32 + 20, pkt_id);
                    givp_wr32(bd_msg + 64 + 0, GIVP_HFI_BUF_RAW);
                    givp_wr32(bd_msg + 64 + 4, 0u);
                    givp_wr32(bd_msg + 64 + 28, hw->dec_raw_mock_bytes);
                    givp_wr32(bd_msg + 64 + 40,
                              GIVP_HFI_BUF_FW_FLAG_REL_DONE | GIVP_HFI_BUF_FW_FLAG_LAST);
                    mock_push_msg(hw, bd_msg, (uint32_t)sizeof(bd_msg));
                    hw->dec_raw_done_sent = 1u;
                }
            }
        } else if (pkt_type == GIVP_HFI_CMD_BUFFER && pkt_sz >= 128u) {
            uint32_t btype = givp_rd32(cmd_pkt + 64u + 0u);
            uint32_t bport = givp_rd32(cmd_pkt + 32u + 16u);
            if (hw->dec_buf_count < 32u) {
                hw->dec_buf_types[hw->dec_buf_count] = btype;
                hw->dec_buf_ports[hw->dec_buf_count] = bport;
                ++hw->dec_buf_count;
            }
            if (btype == GIVP_HFI_BUF_BITSTREAM) {
                hw->dec_last_buf_size = givp_rd32(cmd_pkt + 64u + 20u);
                hw->dec_last_buf_data_size = givp_rd32(cmd_pkt + 64u + 28u);
                hw->dec_last_buf_flags = givp_rd32(cmd_pkt + 64u + 40u);
                if (hw->inject_dec_mode == 1) {
                    /* Emit SETTINGS_CHANGE + all 9 PSC properties, then BUF_DONE(BITSTREAM). */
                    uint8_t psc_msg[32u + 32u + 8u * 36u + 40u];
                    uint32_t off = 32u;
                    memset(psc_msg, 0, sizeof(psc_msg));
                    givp_wr32(psc_msg + 0, (uint32_t)sizeof(psc_msg));
                    givp_wr32(psc_msg + 4, hdr_sid);
                    givp_wr32(psc_msg + 8, 220u);
                    givp_wr32(psc_msg + 28, 10u);
                    givp_wr32(psc_msg + off + 0, 32u);
                    givp_wr32(psc_msg + off + 4, GIVP_HFI_CMD_SETTINGS_CHANGE);
                    givp_wr32(psc_msg + off + 8, GIVP_HFI_FW_FLAGS_SUCCESS);
                    givp_wr32(psc_msg + off + 16, GIVP_HFI_PORT_BITSTREAM);
                    off += 32u;
                    givp_wr32(psc_msg + off + 0, 36u);
                    givp_wr32(psc_msg + off + 4, GIVP_HFI_PROP_BITSTREAM_RES);
                    givp_wr32(psc_msg + off + 32, UINT32_C(0x014000f0));
                    off += 36u;
                    givp_wr32(psc_msg + off + 0, 40u);
                    givp_wr32(psc_msg + off + 4, GIVP_HFI_PROP_CROP_OFFSETS);
                    givp_wr32(psc_msg + off + 32, 0u);
                    givp_wr32(psc_msg + off + 36, 0u);
                    off += 40u;
                    givp_wr32(psc_msg + off + 0, 36u);
                    givp_wr32(psc_msg + off + 4, GIVP_HFI_PROP_LUMA_CHROMA_BD);
                    givp_wr32(psc_msg + off + 32, 0u);
                    off += 36u;
                    givp_wr32(psc_msg + off + 0, 36u);
                    givp_wr32(psc_msg + off + 4, GIVP_HFI_PROP_CODED_FRAMES);
                    givp_wr32(psc_msg + off + 32, 1u);
                    off += 36u;
                    givp_wr32(psc_msg + off + 0, 36u);
                    givp_wr32(psc_msg + off + 4, GIVP_HFI_PROP_BUF_FW_MIN_OUT);
                    givp_wr32(psc_msg + off + 32, 4u);
                    off += 36u;
                    givp_wr32(psc_msg + off + 0, 36u);
                    givp_wr32(psc_msg + off + 4, GIVP_HFI_PROP_PIC_ORDER_CNT);
                    givp_wr32(psc_msg + off + 32, 2u);
                    off += 36u;
                    givp_wr32(psc_msg + off + 0, 36u);
                    givp_wr32(psc_msg + off + 4, GIVP_HFI_PROP_PROFILE);
                    givp_wr32(psc_msg + off + 32, 66u);
                    off += 36u;
                    givp_wr32(psc_msg + off + 0, 36u);
                    givp_wr32(psc_msg + off + 4, GIVP_HFI_PROP_LEVEL);
                    givp_wr32(psc_msg + off + 32, 30u);
                    off += 36u;
                    givp_wr32(psc_msg + off + 0, 36u);
                    givp_wr32(psc_msg + off + 4, GIVP_HFI_PROP_SIG_COLOR_INFO);
                    givp_wr32(psc_msg + off + 32, 0u);
                    mock_push_msg(hw, psc_msg, (uint32_t)sizeof(psc_msg));

                    {
                        uint8_t bd_msg[32u + 32u + 64u];
                        memset(bd_msg, 0, sizeof(bd_msg));
                        givp_wr32(bd_msg + 0, (uint32_t)sizeof(bd_msg));
                        givp_wr32(bd_msg + 4, hdr_sid);
                        givp_wr32(bd_msg + 8, 221u);
                        givp_wr32(bd_msg + 28, 1u);
                        givp_wr32(bd_msg + 32 + 0, 96u);
                        givp_wr32(bd_msg + 32 + 4, GIVP_HFI_CMD_BUFFER);
                        givp_wr32(bd_msg + 32 + 8, GIVP_HFI_FW_FLAGS_SUCCESS);
                        givp_wr32(bd_msg + 32 + 12, GIVP_HFI_PAYLOAD_STRUCTURE);
                        givp_wr32(bd_msg + 32 + 16, GIVP_HFI_PORT_BITSTREAM);
                        givp_wr32(bd_msg + 32 + 20, pkt_id);
                        givp_wr32(bd_msg + 64 + 0, GIVP_HFI_BUF_BITSTREAM);
                        givp_wr32(bd_msg + 64 + 40,
                                  hw->dec_raw_mock_va
                                  ? (GIVP_HFI_BUF_FW_FLAG_REL_DONE | GIVP_HFI_BUF_FW_FLAG_PSC_LAST)
                                  : GIVP_HFI_BUF_FW_FLAG_REL_DONE);
                        mock_push_msg(hw, bd_msg, (uint32_t)sizeof(bd_msg));
                    }
                } else if (hw->inject_dec_mode == 4) {
                    uint8_t eres[68];
                    memset(eres, 0, sizeof(eres));
                    givp_wr32(eres + 0, 68u);
                    givp_wr32(eres + 4, hdr_sid);
                    givp_wr32(eres + 8, 222u);
                    givp_wr32(eres + 28, 1u);
                    givp_wr32(eres + 32 + 0, 36u);
                    givp_wr32(eres + 32 + 4, GIVP_HFI_CMD_BUFFER);
                    givp_wr32(eres + 32 + 8, GIVP_HFI_FW_FLAGS_SESS_ERROR);
                    givp_wr32(eres + 32 + 12, GIVP_HFI_PAYLOAD_U32);
                    givp_wr32(eres + 32 + 20, pkt_id);
                    givp_wr32(eres + 64, GIVP_HFI_ERR_BUFFER_NOT_SET);
                    mock_push_msg(hw, eres, 68u);
                }
            }
        } else if (pkt_type == GIVP_HFI_CMD_OPEN) {
            uint32_t req_sid = (pkt_sz >= 68u) ? givp_rd32(cmd_pkt + 64) : 0u;
            if (hw->inject_sess_open_wd) {
                hw->reg_intr_status |= GIVP_WRAPPER_INTR_A2HWD_BIT;
            } else if (!hw->inject_sess_open_tmo) {
                uint8_t sresp[68];
                uint32_t sresp_sz = hw->inject_sess_open_fw_err ? 68u : 64u;
                memset(sresp, 0, sizeof(sresp));
                givp_wr32(sresp + 0, sresp_sz);
                givp_wr32(sresp + 4, req_sid);
                givp_wr32(sresp + 8, 200u);
                givp_wr32(sresp + 28, 1u);
                givp_wr32(sresp + 32 + 0, sresp_sz - 32u);
                givp_wr32(sresp + 32 + 4, GIVP_HFI_CMD_OPEN);
                if (hw->inject_sess_open_fw_err) {
                    givp_wr32(sresp + 32 + 8, GIVP_HFI_FW_FLAGS_SESS_ERROR);
                    givp_wr32(sresp + 32 + 12, GIVP_HFI_PAYLOAD_U32);
                    givp_wr32(sresp + 32 + 20, pkt_id);
                    givp_wr32(sresp + 64, hw->sess_fw_err_code
                              ? hw->sess_fw_err_code : GIVP_HFI_ERR_MAX_SESSIONS);
                } else {
                    givp_wr32(sresp + 32 + 8, GIVP_HFI_FW_FLAGS_SUCCESS);
                    givp_wr32(sresp + 32 + 12, GIVP_HFI_PAYLOAD_NONE);
                    givp_wr32(sresp + 32 + 20, pkt_id);
                }
                qh_msg = hw->ring->qtbl_va + 288u + GIVP_HFI_QID_MSG * 56u;
                qbase_msg = hw->ring->qtbl_va + givp_hfi_queue_offset(GIVP_HFI_QID_MSG, q_bytes);
                msg_wr_off = givp_rd32(qh_msg + 52) * 4u;
                new_msg_wr = msg_wr_off + sresp_sz;
                if (new_msg_wr < q_bytes) {
                    memcpy(qbase_msg + msg_wr_off, sresp, sresp_sz);
                } else {
                    first_part = q_bytes - msg_wr_off;
                    memcpy(qbase_msg + msg_wr_off, sresp, first_part);
                    memcpy(qbase_msg, sresp + first_part, sresp_sz - first_part);
                    new_msg_wr -= q_bytes;
                }
                givp_wr32(qh_msg + 52, new_msg_wr / 4u);
                hw->reg_intr_status |= GIVP_WRAPPER_INTR_A2HCPU_BIT;
            }
        } else if (pkt_type == GIVP_HFI_CMD_CLOSE && !hw->inject_sess_close_tmo) {
            memset(resp, 0, sizeof(resp));
            givp_wr32(resp + 0, 64u);
            givp_wr32(resp + 4, hdr_sid);
            givp_wr32(resp + 8, 201u);
            givp_wr32(resp + 28, 1u);
            givp_wr32(resp + 32 + 0, 32u);
            givp_wr32(resp + 32 + 4, GIVP_HFI_CMD_CLOSE);
            givp_wr32(resp + 32 + 8, GIVP_HFI_FW_FLAGS_SUCCESS);
            givp_wr32(resp + 32 + 12, GIVP_HFI_PAYLOAD_NONE);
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
    if (offset == GIVP_REG_UC_REGION_ADDR) {
        return hw->reg_uc_addr;
    }
    if (offset == GIVP_REG_UC_REGION_SIZE) {
        return hw->reg_uc_size;
    }
    if (offset == GIVP_REG_QTBL_INFO) {
        return hw->reg_qtbl_info;
    }
    if (offset == GIVP_REG_QTBL_ADDR) {
        return hw->reg_qtbl_addr;
    }
    if (offset == GIVP_REG_SCIACMDARG3) {
        return hw->reg_sciacmdarg3;
    }
    if (offset == GIVP_REG_SFR_ADDR) {
        return hw->reg_sfr_addr;
    }
    if (offset == GIVP_REG_MMAP_ADDR) {
        return hw->reg_mmap_addr;
    }
    if (offset == GIVP_REG_CPU_CS_PRESET_A013C) {
        return hw->reg_preset_a013c;
    }
    if (offset == GIVP_REG_CPU_CS_H2XSOFTINTEN) {
        return hw->reg_h2x_en;
    }
    if (offset == GIVP_REG_CPU_CS_X2RPMH) {
        return hw->reg_x2rpmh;
    }
    if (offset == GIVP_REG_NOC_ERL_MAINCTL_LOW) {
        return hw->reg_noc_erl_mainctl;
    }
    if (offset == GIVP_REG_NOC_SBM_FAULTINEN0_LOW) {
        return hw->reg_noc_sbm_faultinen0;
    }
    if (offset >= GIVP_REG_NOC_ERL_ERRLOG0_LOW && offset <= GIVP_REG_NOC_ERL_ERRLOG3_HIGH) {
        return hw->reg_noc_errlog[(offset - GIVP_REG_NOC_ERL_ERRLOG0_LOW) / 4u];
    }
    if (offset == GIVP_REG_WRAPPER_CPU_LPI_CTRL) {
        return hw->reg_cpu_lpi_ctrl;
    }
    if (offset == GIVP_REG_WRAPPER_CPU_LPI_STAT) {
        return hw->reg_cpu_lpi_stat;
    }
    if (offset == GIVP_REG_WRAPPER_DBG_LPI_CTRL) {
        return hw->reg_dbg_lpi_ctrl;
    }
    if (offset == GIVP_REG_WRAPPER_DBG_LPI_STAT) {
        return hw->reg_dbg_lpi_stat;
    }
    if (offset == GIVP_REG_WRAPPER_TZ_AXI_CLK) {
        return hw->reg_tz_axi_clk;
    }
    if (offset == GIVP_REG_WRAPPER_TZ_QNS_RESET) {
        return hw->reg_tz_qns_reset;
    }
    if (offset == GIVP_REG_WRAPPER_CORE_PWR_STAT) {
        return hw->reg_core_pwr_stat;
    }
    if (offset == GIVP_REG_WRAPPER_CORE_CLK_CFG) {
        return hw->reg_core_clk_cfg;
    }
    if (offset == GIVP_REG_VCODEC_SS_IDLE_STATUS0) {
        return hw->reg_vcodec_idle0;
    }
    if (offset == GIVP_REG_AON_MVP_NOC_LPI_STAT) {
        if (hw->lpi_busy_retries > 0u) {
            --hw->lpi_busy_retries;
            return GIVP_AON_LPI_STATUS_BUSY;
        }
        return hw->reg_aon_lpi_stat;
    }
    if (offset == GIVP_REG_CTRL_INIT) {
        return hw->reg_ctrl_init;
    }
    if (offset == GIVP_REG_CTRL_STATUS) {
        if (hw->reg_ctrl_init == GIVP_CTRL_INIT_START || hw->ctrl_init_mutate_to != 0u) {
            ++hw->ctrl_polls;
            if (hw->ctrl_init_mutate_to != 0u
                && (uint32_t)hw->ctrl_polls == hw->ctrl_init_mutate_at) {
                hw->reg_ctrl_init = hw->ctrl_init_mutate_to;
            }
            if (hw->ctrl_polls >= 2) {
                if (hw->fail_hfi_boot_fatal) {
                    hw->reg_ctrl_status = GIVP_CTRL_STATUS_ERROR_FATAL;
                } else if (!hw->fail_hfi_boot_tmo) {
                    hw->reg_ctrl_status |= GIVP_CTRL_STATUS_READY | GIVP_CTRL_STATUS_VCODEC_IDLE;
                }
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
    else if (offset == GIVP_REG_SCIACMDARG3) hw->reg_sciacmdarg3 = val;
    else if (offset == GIVP_REG_MMAP_ADDR) hw->reg_mmap_addr = val;
    else if (offset == GIVP_REG_SFR_ADDR) hw->reg_sfr_addr = val;
    else if (offset == GIVP_REG_CTRL_INIT) hw->reg_ctrl_init = val;
    else if (offset == GIVP_REG_CPU_CS_H2XSOFTINTEN) hw->reg_h2x_en = val;
    else if (offset == GIVP_REG_CPU_CS_X2RPMH) hw->reg_x2rpmh = val;
    else if (offset == GIVP_REG_WRAPPER_CORE_CLK_CFG) hw->reg_core_clk_cfg = val;
    else if (offset == GIVP_REG_CPU_CS_PRESET_A013C) hw->reg_preset_a013c = val;
    else if (offset == GIVP_REG_NOC_QOS_0_30) hw->reg_noc_qos[0] = val;
    else if (offset == GIVP_REG_NOC_QOS_0_34) hw->reg_noc_qos[1] = val;
    else if (offset == GIVP_REG_NOC_QOS_0_38) hw->reg_noc_qos[2] = val;
    else if (offset == GIVP_REG_NOC_QOS_0_40) hw->reg_noc_qos[3] = val;
    else if (offset == GIVP_REG_NOC_QOS_0_48) hw->reg_noc_qos[4] = val;
    else if (offset == GIVP_REG_NOC_QOS_4_30) hw->reg_noc_qos[5] = val;
    else if (offset == GIVP_REG_NOC_QOS_4_34) hw->reg_noc_qos[6] = val;
    else if (offset == GIVP_REG_NOC_QOS_4_38) hw->reg_noc_qos[7] = val;
    else if (offset == GIVP_REG_NOC_QOS_4_40) hw->reg_noc_qos[8] = val;
    else if (offset == GIVP_REG_NOC_QOS_4_48) hw->reg_noc_qos[9] = val;
    else if (offset == GIVP_REG_WRAPPER_CPU_LPI_CTRL) {
        hw->reg_cpu_lpi_ctrl = val;
        ++hw->cpu_lpi_writes;
    }
    else if (offset == GIVP_REG_WRAPPER_DBG_LPI_CTRL) {
        hw->reg_dbg_lpi_ctrl = val;
        ++hw->dbg_lpi_writes;
    }
    else if (offset == GIVP_REG_WRAPPER_TZ_AXI_CLK) {
        hw->reg_tz_axi_clk = val;
        if (hw->axi_clk_writes < 4u) {
            hw->axi_clk_seq[hw->axi_clk_writes++] = val;
        }
    }
    else if (offset == GIVP_REG_WRAPPER_TZ_QNS_RESET) {
        hw->reg_tz_qns_reset = val;
        if (hw->qns_reset_writes < 4u) {
            hw->qns_reset_seq[hw->qns_reset_writes++] = val;
        }
    }
    else if (offset == GIVP_REG_AON_MVP_NOC_LPI_CTRL) {
        hw->reg_aon_lpi_ctrl = val;
        ++hw->lpi_ctrl_writes;
    }
    else if (offset == GIVP_REG_AHB_BRIDGE_SYNC_RESET) {
        if (hw->ahb_bridge_writes < 4u) {
            hw->ahb_bridge_seq[hw->ahb_bridge_writes++] = val;
        }
    }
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
    CHECK(st.cp_probed == 1u && st.cp_avail == 1u && st.cp_protect_ok == 1u && hw.cp_protect_calls == 1u,
          "QCOM_SCM_MP_VIDEO_VAR probed and invoked with exact SM8650 CP bounds");
    CHECK(hw.reg_core_clk_cfg == UINT32_C(0x11) && hw.reg_preset_a013c == 0u && hw.ahb_bridge_writes == 0u,
          "safe MVS0C-only boot never writes MVS0-domain presets (0xb0088/0xa013c) or AHB bridge reset (0xa0160)");
    CHECK(st.uc_addr_rb == ring.qtbl_iova && st.uc_size_rb == ring.uc_region_size,
          "UC_REGION_ADDR/SIZE readback captured");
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

    /* Query HFI_PROP_IMAGE_VERSION -> firmware build string (both embedded-NUL and plain). */
    hw.use_embedded_nul_imgver = 1;
    rc = givp_hfi_get_image_version(&ops, &ring, &st, 20u);
    CHECK(rc == GIVP_OK && st.hfi_image_ver_ok == 1u
          && strcmp(st.fw_image_version, "video-fw.3.4/PROD") == 0,
          "HFI_PROP_IMAGE_VERSION handles Qualcomm leading/interior NUL bytes");
    hw.use_embedded_nul_imgver = 0;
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

    /* Case 6: QCOM_SCM_MP_VIDEO_VAR secure error rolls back PAS 9 cleanly. */
    init_test_ring(&ring, slab, sfr);
    mock_hw_init(&hw, NULL, &ring);
    hw.fail_cp_protect = 1;
    ops = make_mock_ops(&hw);
    memset(&st, 0, sizeof(st));
    rc = givp_cold_boot_and_init(&ops, &st, &ring, pack, pack_len, pack_sha, NULL, NULL);
    CHECK(rc == GIVP_ERR_SCM_SECURE && st.cp_protect_ok == 0u && st.pas_step == GIVP_STEP_CP_PROTECT,
          "QCOM_SCM_MP_VIDEO_VAR failure detected at CP_PROTECT step");
    CHECK(st.rollback_attempted == 1u && st.rollback_ok == 1u && st.fail_scm_x[1] == 1u,
          "CP protect failure rolled back via PAS_SHUTDOWN(9) and preserved fail_scm_x");

    /* Case 6b: QCOM_SCM_MP_VIDEO_VAR unavailable via INFO_IS_CALL_AVAIL -> never invoked. */
    init_test_ring(&ring, slab, sfr);
    mock_hw_init(&hw, NULL, &ring);
    hw.fail_cp_avail = 1;
    ops = make_mock_ops(&hw);
    memset(&st, 0, sizeof(st));
    rc = givp_cold_boot_and_init(&ops, &st, &ring, pack, pack_len, pack_sha, NULL, NULL);
    CHECK(rc == GIVP_ERR_SCM_UNSUPPORTED && st.cp_probed == 1u && st.cp_avail == 0u
          && hw.cp_protect_calls == 0u,
          "unavailable QCOM_SCM_MP_VIDEO_VAR rejected cleanly without invoking 0x42000c08");
    CHECK(st.rollback_attempted == 1u && st.rollback_ok == 1u,
          "unavailable CP protect rolled back PAS 9 cleanly");

    /* Case 7: Optional 4 KiB HFI_MMAP_ADDR v1 page initialized & written to MMAP_ADDR. */
    {
        uint8_t mmap_buf[GIVP_HFI_MMAP_BYTES];
        memset(mmap_buf, 0xaa, sizeof(mmap_buf));
        init_test_ring(&ring, slab, sfr);
        ring.mmap_va = mmap_buf;
        ring.mmap_phys = UINT64_C(0xc0221000);
        ring.mmap_iova = GIVP_SMMU_HFI_MMAP_IOVA;
        mock_hw_init(&hw, NULL, &ring);
        ops = make_mock_ops(&hw);
        memset(&st, 0, sizeof(st));
        rc = givp_cold_boot_and_init(&ops, &st, &ring, pack, pack_len, pack_sha, NULL, NULL);
        CHECK(rc == GIVP_OK && givp_rd32(mmap_buf) == 1u && hw.reg_mmap_addr == GIVP_SMMU_HFI_MMAP_IOVA,
              "HFI_MMAP_ADDR v1 buffer initialized and programmed");
        CHECK(givp_pas_shutdown(&ops, &st) == GIVP_OK, "MMAP test clean shutdown");
    }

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

/* ==========================================================================
 * Wave 10G Tests: 36/40-bit PA MDT, Fail SCM Capture, & apps_smmu SID 0x1940
 * ========================================================================== */

static void test_high_pa_and_phased_pas_fallback(void)
{
    size_t pack_len = 0u;
    uint8_t pack_sha[32];
    uint8_t *pack = build_synthetic_vpu_pack(&pack_len, pack_sha);
    struct mock_hw hw;
    struct givp_ops ops;
    struct givp_state st;
    int rc;

    CHECK(pack != NULL, "high-pa pack allocation");
    if (!pack) {
        return;
    }

    /* 1. Ace 5 real 36-bit XNU DRAM PA (0x8c7104000, ~35 GiB) passes phased PAS 9 boot. */
    mock_hw_init(&hw, NULL, NULL);
    hw.mdt_pa_to_return = UINT64_C(0x8c7104000);
    ops = make_mock_ops(&hw);
    memset(&st, 0, sizeof(st));
    rc = givp_pas_boot(&ops, &st, pack, pack_len, pack_sha, NULL);
    CHECK(rc == GIVP_OK && st.pas_auth_ok == 1u && st.pas_step == GIVP_STEP_AUTH_RESET,
          "36-bit Ace 5 DRAM PA passes phased PAS 9 auth-only boot");
    CHECK(st.mdt_pa == UINT64_C(0x8c7104000), "36-bit mdt_pa recorded");
    CHECK(givp_pas_shutdown(&ops, &st) == GIVP_OK && st.vpu_running == 0u,
          "phased PAS 9 auth-only cleanly shuts down");

    /* 2. 38-bit PA (< 1ULL << 40) also accepted by GIVP_MAX_DMA_PA_LIMIT. */
    mock_hw_init(&hw, NULL, NULL);
    hw.mdt_pa_to_return = UINT64_C(0x2800000000);
    ops = make_mock_ops(&hw);
    memset(&st, 0, sizeof(st));
    rc = givp_pas_boot(&ops, &st, pack, pack_len, pack_sha, NULL);
    CHECK(rc == GIVP_OK, "38-bit PA accepted (< 40-bit MDT limit)");
    CHECK(givp_pas_shutdown(&ops, &st) == GIVP_OK, "38-bit PA clean shutdown");

    /* 3. >= 40-bit PA rejected before SCM INIT_IMAGE. */
    mock_hw_init(&hw, NULL, NULL);
    hw.mdt_pa_to_return = UINT64_C(0x10000000000);
    ops = make_mock_ops(&hw);
    memset(&st, 0, sizeof(st));
    rc = givp_pas_boot(&ops, &st, pack, pack_len, pack_sha, NULL);
    CHECK(rc == GIVP_ERR_METADATA && hw.mdt_free_calls == 1, "40-bit overflow PA rejected");

    /* 4. PAS_AUTH_AND_RESET secure error preserved across clean PAS_SHUTDOWN(9) rollback. */
    mock_hw_init(&hw, NULL, NULL);
    hw.mdt_pa_to_return = UINT64_C(0x8c7104000);
    hw.fail_auth_reset = 1;
    ops = make_mock_ops(&hw);
    memset(&st, 0, sizeof(st));
    rc = givp_pas_boot(&ops, &st, pack, pack_len, pack_sha, NULL);
    CHECK(rc == GIVP_ERR_SCM_SECURE && st.pas_step == GIVP_STEP_AUTH_RESET,
          "AUTH_AND_RESET failure step preserved");
    CHECK(st.rollback_attempted == 1u && st.rollback_ok == 1u, "AUTH_AND_RESET rolled back cleanly");
    CHECK(st.fail_scm_x[1] == 1u && st.last_secure_result == 1u,
          "failing TZ secure result preserved across PAS_SHUTDOWN rollback");

    free(pack);
}

struct mock_apps_smmu {
    uint32_t idr0;
    uint32_t idr1;
    uint32_t idr2;
    uint32_t smr[GIVP_SMMU_NUM_SMR];
    uint32_t s2cr[GIVP_SMMU_NUM_SMR];
    uint32_t cbar[GIVP_SMMU_NUM_CB];
    uint32_t cba2r[GIVP_SMMU_NUM_CB];
    uint32_t cb_sctlr[GIVP_SMMU_NUM_CB];
    uint32_t cb_tcr2[GIVP_SMMU_NUM_CB];
    uint32_t cb_ttbr0_lo[GIVP_SMMU_NUM_CB];
    uint32_t cb_ttbr0_hi[GIVP_SMMU_NUM_CB];
    uint32_t cb_ttbr1_lo[GIVP_SMMU_NUM_CB];
    uint32_t cb_ttbr1_hi[GIVP_SMMU_NUM_CB];
    uint32_t cb_tcr[GIVP_SMMU_NUM_CB];
    uint32_t cb_mair0[GIVP_SMMU_NUM_CB];
    uint32_t cb_mair1[GIVP_SMMU_NUM_CB];
    uint32_t cb_fsr[GIVP_SMMU_NUM_CB];
    uint32_t cb_far_lo[GIVP_SMMU_NUM_CB];
    uint32_t cb_far_hi[GIVP_SMMU_NUM_CB];
    uint32_t cb_fsynr0[GIVP_SMMU_NUM_CB];
    uint32_t cb_fsynr1[GIVP_SMMU_NUM_CB];
    uint32_t tlbi_count;
    uint32_t writes;
    uint32_t cbar_zero_violation;
    uint32_t clean_calls;
    int is_quiescent;
    int inject_tlb_timeout;
};

static void mock_apps_smmu_init_ace5(struct mock_apps_smmu *m)
{
    uint32_t i;

    memset(m, 0, sizeof(*m));
    m->idr0 = GIVP_SMMU_IDR0_EXPECTED;
    m->idr1 = GIVP_SMMU_IDR1_EXPECTED;
    m->idr2 = GIVP_SMMU_IDR2_EXPECTED;
    m->is_quiescent = 1;

    for (i = 0u; i < GIVP_SMMU_NUM_SMR; ++i) {
        m->smr[i] = 0u;
        m->s2cr[i] = GIVP_SMMU_S2CR_FAULT;
    }
    /* Exact live Ace 5 bootloader/UFS/Display/Wi-Fi SMR table from live logs. */
    m->smr[0] = UINT32_C(0x80000540); m->s2cr[0] = 0u;
    m->smr[1] = UINT32_C(0x80000080); m->s2cr[1] = 1u;
    m->smr[2] = UINT32_C(0x80000060); m->s2cr[2] = UINT32_C(70); /* XNU UFS CB70 */
    m->smr[3] = UINT32_C(0x80000040); m->s2cr[3] = 3u;
    m->smr[4] = UINT32_C(0x80021c00); m->s2cr[4] = 4u;           /* MDSS handoff */
    m->smr[5] = UINT32_C(0x80000480); m->s2cr[5] = 5u;
    m->smr[6] = UINT32_C(0x80001401); m->s2cr[6] = UINT32_C(0x02000045); /* Active Wi-Fi CB69 */

    for (i = 0u; i < GIVP_SMMU_NUM_CB; ++i) {
        /* Unused CBs carry non-zero reset garbage with bit 0 (M) = 0, matching live silicon. */
        m->cb_sctlr[i] = UINT32_C(0x3897610e);
        m->cb_fsr[i] = UINT32_C(0x00000400);
    }
    /* Active Wi-Fi CB69 & UFS CB70. */
    m->cb_sctlr[69] = UINT32_C(0x00000127);
    m->cb_ttbr0_hi[69] = UINT32_C(0x47450008);
    m->cb_ttbr1_hi[69] = UINT32_C(0x47450000);
    m->cb_sctlr[70] = UINT32_C(0x00000127);
}

static uint32_t mock_smmu_read32(void *cookie, uint32_t off)
{
    struct mock_apps_smmu *m = (struct mock_apps_smmu *)cookie;

    if (off == UINT32_C(0x20)) return m->idr0;
    if (off == UINT32_C(0x24)) return m->idr1;
    if (off == UINT32_C(0x28)) return m->idr2;
    if (off >= UINT32_C(0x800) && off < UINT32_C(0x800) + GIVP_SMMU_NUM_SMR * 4u) {
        return m->smr[(off - UINT32_C(0x800)) / 4u];
    }
    if (off >= UINT32_C(0xc00) && off < UINT32_C(0xc00) + GIVP_SMMU_NUM_SMR * 4u) {
        return m->s2cr[(off - UINT32_C(0xc00)) / 4u];
    }
    if (off >= UINT32_C(0x1000) && off < UINT32_C(0x1000) + GIVP_SMMU_NUM_CB * 4u) {
        return m->cbar[(off - UINT32_C(0x1000)) / 4u];
    }
    if (off >= UINT32_C(0x1800) && off < UINT32_C(0x1800) + GIVP_SMMU_NUM_CB * 4u) {
        return m->cba2r[(off - UINT32_C(0x1800)) / 4u];
    }
    if (off >= GIVP_SMMU_CB_BASE
        && off < GIVP_SMMU_CB_BASE + GIVP_SMMU_NUM_CB * GIVP_SMMU_CB_STRIDE) {
        uint32_t cb = (off - GIVP_SMMU_CB_BASE) / GIVP_SMMU_CB_STRIDE;
        uint32_t reg = (off - GIVP_SMMU_CB_BASE) % GIVP_SMMU_CB_STRIDE;
        if (reg == 0x00u) return m->cb_sctlr[cb];
        if (reg == 0x10u) return m->cb_tcr2[cb];
        if (reg == 0x20u) return m->cb_ttbr0_lo[cb];
        if (reg == 0x24u) return m->cb_ttbr0_hi[cb];
        if (reg == 0x28u) return m->cb_ttbr1_lo[cb];
        if (reg == 0x2cu) return m->cb_ttbr1_hi[cb];
        if (reg == 0x30u) return m->cb_tcr[cb];
        if (reg == 0x38u) return m->cb_mair0[cb];
        if (reg == 0x3cu) return m->cb_mair1[cb];
        if (reg == 0x58u) return m->cb_fsr[cb];
        if (reg == 0x60u) return m->cb_far_lo[cb];
        if (reg == 0x64u) return m->cb_far_hi[cb];
        if (reg == 0x68u) return m->cb_fsynr0[cb];
        if (reg == 0x6cu) return m->cb_fsynr1[cb];
        if (reg == 0x7f4u) return m->inject_tlb_timeout ? 1u : 0u;
    }
    return UINT32_C(0xffffffff);
}

static void mock_smmu_write32(void *cookie, uint32_t off, uint32_t val)
{
    struct mock_apps_smmu *m = (struct mock_apps_smmu *)cookie;

    ++m->writes;
    if (off >= UINT32_C(0x800) && off < UINT32_C(0x800) + GIVP_SMMU_NUM_SMR * 4u) {
        m->smr[(off - UINT32_C(0x800)) / 4u] = val;
        return;
    }
    if (off >= UINT32_C(0xc00) && off < UINT32_C(0xc00) + GIVP_SMMU_NUM_SMR * 4u) {
        m->s2cr[(off - UINT32_C(0xc00)) / 4u] = val;
        return;
    }
    if (off >= UINT32_C(0x1000) && off < UINT32_C(0x1000) + GIVP_SMMU_NUM_CB * 4u) {
        if (val == 0u) {
            m->cbar_zero_violation = 1u; /* Gunyah abort guard! */
        }
        m->cbar[(off - UINT32_C(0x1000)) / 4u] = val;
        return;
    }
    if (off >= UINT32_C(0x1800) && off < UINT32_C(0x1800) + GIVP_SMMU_NUM_CB * 4u) {
        m->cba2r[(off - UINT32_C(0x1800)) / 4u] = val;
        return;
    }
    if (off >= GIVP_SMMU_CB_BASE
        && off < GIVP_SMMU_CB_BASE + GIVP_SMMU_NUM_CB * GIVP_SMMU_CB_STRIDE) {
        uint32_t cb = (off - GIVP_SMMU_CB_BASE) / GIVP_SMMU_CB_STRIDE;
        uint32_t reg = (off - GIVP_SMMU_CB_BASE) % GIVP_SMMU_CB_STRIDE;
        /* Reproduce real Ace 5 MMU-500 readback quirks (ASIDPNE=0, TBI[1:0]=1). */
        if (reg == 0x00u) m->cb_sctlr[cb] = val & ~GIVP_SMMU_SCTLR_ASIDPNE_BIT;
        else if (reg == 0x10u) m->cb_tcr2[cb] = val | GIVP_SMMU_TCR2_TBI_MASK;
        else if (reg == 0x20u) m->cb_ttbr0_lo[cb] = val;
        else if (reg == 0x24u) m->cb_ttbr0_hi[cb] = val;
        else if (reg == 0x28u) m->cb_ttbr1_lo[cb] = val;
        else if (reg == 0x2cu) m->cb_ttbr1_hi[cb] = val;
        else if (reg == 0x30u) m->cb_tcr[cb] = val;
        else if (reg == 0x38u) m->cb_mair0[cb] = val;
        else if (reg == 0x3cu) m->cb_mair1[cb] = val;
        else if (reg == 0x58u) m->cb_fsr[cb] &= ~val;
        else if (reg == 0x610u) ++m->tlbi_count;
    }
}

static int mock_smmu_quiescent(void *cookie)
{
    struct mock_apps_smmu *m = (struct mock_apps_smmu *)cookie;
    return m->is_quiescent;
}

static int mock_smmu_clean(void *cookie, const void *va, size_t bytes)
{
    struct mock_apps_smmu *m = (struct mock_apps_smmu *)cookie;
    (void)va;
    (void)bytes;
    ++m->clean_calls;
    return 0;
}

static void test_apps_smmu_sid1940_lpae_and_restore(void)
{
    struct mock_apps_smmu smmu;
    struct givp_smmu_io io;
    struct givp_smmu_map_spec spec;
    struct givp_smmu_state st;
    uint64_t tables[GIVP_SMMU_TABLES_BYTES / 8u];
    uint32_t i;
    int rc;

    CHECK(sizeof(struct givp_smmu_state) <= 16384u, "givp_smmu_state size <= 16384 B");
    CHECK(sizeof(struct givp_state) <= 16384u, "givp_state size <= 16384 B");

    mock_apps_smmu_init_ace5(&smmu);
    io.cookie    = &smmu;
    io.read32    = mock_smmu_read32;
    io.write32   = mock_smmu_write32;
    io.delay_us  = mock_delay_us;
    io.quiescent = mock_smmu_quiescent;
    io.clean     = mock_smmu_clean;

    /* 1. Strictly read-only probe picks CB68 & slot 7 (zero writes, avoids Wi-Fi CB69 & UFS CB70). */
    rc = givp_smmu_probe_ro(&io, GIVP_SMMU_NONSEC_SID, &st);
    CHECK(rc == GIVP_SMMU_OK && smmu.writes == 0u, "RO probe succeeds with zero writes");
    CHECK(st.cb == 68u && st.slot == 7u && st.asid == (GIVP_SMMU_ASID_BASE + 68u),
          "RO probe picks free CB68, slot 7, disjoint ASID 0x5644");

    /* 2. Full attach mapping 36-bit Ace 5 XNU DRAM PAs -> 32-bit Iris non_secure_cb IOVAs. */
    memset(&spec, 0, sizeof(spec));
    spec.table_pa   = UINT64_C(0x8c8558000);
    spec.qtbl_pa    = UINT64_C(0x8c8600000);
    spec.sfr_pa     = UINT64_C(0x8c8700000);
    spec.qtbl_iova  = GIVP_SMMU_HFI_QTBL_IOVA; /* 0x25800000 */
    spec.qtbl_bytes = UINT32_C(0x10000);       /* 64 KiB = 16 pages */
    spec.sfr_iova   = GIVP_SMMU_HFI_SFR_IOVA;  /* 0x25820000 */
    spec.sfr_bytes  = GIVP_HFI_SFR_BYTES + GIVP_HFI_MMAP_BYTES; /* 8 KiB = SFR + MMAP_BUF */
    spec.sid        = GIVP_SMMU_NONSEC_SID;    /* 0x1940 */
    spec.use_wb_pte = 0u;

    memset(&st, 0, sizeof(st));
    rc = givp_smmu_attach(&io, &spec, tables, &st);
    CHECK(rc == GIVP_SMMU_OK && st.active == 1u && st.cb == 68u && st.slot == 7u,
          "apps_smmu SID 0x1940 attach succeeds with Ace 5 quirks");
    CHECK(smmu.clean_calls == 1u && smmu.tlbi_count >= 1u, "page tables cleaned & TLB synced");
    CHECK(st.fault_fsr_init == 0u, "stale reset CB_FSR cleared to 0");
    CHECK(smmu.smr[7] == UINT32_C(0x80001940) && smmu.s2cr[7] == (GIVP_SMMU_S2CR_TRANS_PRIV | 68u),
          "SMR[7]=0x80001940 and S2CR[7]=0x02000044 programmed");
    CHECK(smmu.smr[6] == UINT32_C(0x80001401) && smmu.cb_sctlr[69] == UINT32_C(0x127),
          "Wi-Fi CB69 & SMR[6] untouched");
    CHECK(smmu.smr[2] == UINT32_C(0x80000060) && smmu.s2cr[2] == 70u,
          "UFS CB70 & SMR[2] untouched");

    /* 3. Walk 3-level 4 KiB LPAE tables directly to prove bit-exact IOVA -> 36-bit PA mapping. */
    CHECK(tables[0] == ((spec.table_pa + UINT64_C(0x1000)) | GIVP_SMMU_PTE_TABLE_ATTRS),
          "L1[0] points to L2 table with valid|table|NSTable");
    CHECK(tables[512u + 300u] == ((spec.table_pa + UINT64_C(0x2000)) | GIVP_SMMU_PTE_TABLE_ATTRS),
          "L2[300] (0x25800000 >> 21) points to L3 table");
    for (i = 0u; i < 16u; ++i) {
        uint64_t expected_pte = (spec.qtbl_pa + (uint64_t)i * 4096u) | GIVP_SMMU_PTE_L3_NC_ATTRS;
        CHECK(tables[1024u + i] == expected_pte, "L3 qtbl page PTE matches 36-bit PA + Normal-NC");
    }
    CHECK(tables[1024u + 16u] == 0u && tables[1024u + 31u] == 0u, "guard pages between QTBL and SFR unmapped");
    CHECK(tables[1024u + 32u] == (spec.sfr_pa | GIVP_SMMU_PTE_L3_NC_ATTRS),
          "L3[32] (0x25820000) maps 36-bit SFR PA + Normal-NC");
    CHECK(tables[1024u + 33u] == ((spec.sfr_pa + UINT64_C(0x1000)) | GIVP_SMMU_PTE_L3_NC_ATTRS),
          "L3[33] (0x25821000) maps 36-bit MMAP_BUF PA + Normal-NC");
    CHECK(tables[1024u + 34u] == 0u, "guard page after MMAP_BUF unmapped");

    /* 4. Fault snapshot captures simulated FAR/FSR/FSYNR. */
    smmu.cb_fsr[68] = UINT32_C(0x00000002);
    smmu.cb_far_lo[68] = UINT32_C(0x25890000);
    smmu.cb_far_hi[68] = 0u;
    smmu.cb_fsynr0[68] = UINT32_C(0x11223344);
    smmu.cb_fsynr1[68] = UINT32_C(0x00001940);
    givp_smmu_snapshot_fault(&io, &st);
    CHECK(st.fault_fsr == 2u && st.fault_far == UINT64_C(0x25890000)
          && st.fault_fsynr0 == UINT32_C(0x11223344) && st.fault_fsynr1 == UINT32_C(0x1940),
          "SMMU fault snapshot captures FSR/FAR/FSYNR");

    /* 5. Clean quiescent detach restores SMR[7]=0, S2CR[7]=0x20000, SCTLR=0 without CBAR=0! */
    rc = givp_smmu_detach(&io, &st);
    CHECK(rc == GIVP_SMMU_OK && st.restored == 1u && st.active == 0u && st.changed == 0u,
          "clean detach succeeds");
    CHECK(smmu.cbar_zero_violation == 0u, "detach NEVER writes CBAR=0 (Gunyah-safe)");
    CHECK(smmu.smr[7] == 0u && smmu.s2cr[7] == GIVP_SMMU_S2CR_FAULT && smmu.cb_sctlr[68] == 0u,
          "SMR[7], S2CR[7], and CB68 SCTLR cleanly restored");

    /* 6. Non-quiescent detach quarantines without mutating registers. */
    memset(&st, 0, sizeof(st));
    spec.use_wb_pte = 1u;
    CHECK(givp_smmu_attach(&io, &spec, tables, &st) == GIVP_SMMU_OK, "re-attach with WB PTE succeeds");
    CHECK(tables[1024u] == (spec.qtbl_pa | GIVP_SMMU_PTE_L3_WB_ATTRS), "WB PTE attribute selected");
    smmu.is_quiescent = 0;
    CHECK(givp_smmu_detach(&io, &st) == GIVP_SMMU_ERR_NOT_QUIES && st.quarantined == 1u,
          "non-quiescent detach refuses and quarantines");

    /* 7. Negative checks: shared masked SID, PA >= 36-bit, overlapping PAs, bad geometry. */
    mock_apps_smmu_init_ace5(&smmu);
    smmu.smr[8] = UINT32_C(0x80041940); /* mask 0x04 overlaps 0x1940! */
    CHECK(givp_smmu_probe_ro(&io, GIVP_SMMU_NONSEC_SID, &st) == GIVP_SMMU_ERR_SHARED_SID,
          "masked SMR overlapping SID 0x1940 rejected");

    mock_apps_smmu_init_ace5(&smmu);
    spec.qtbl_pa = UINT64_C(0x1000000000); /* 64 GiB >= 36-bit OAS limit */
    CHECK(givp_smmu_build_tables(&spec, tables) == GIVP_SMMU_ERR_ARG,
          "PA >= 36-bit apps_smmu OAS rejected");

    spec.qtbl_pa = spec.table_pa; /* overlap */
    CHECK(givp_smmu_build_tables(&spec, tables) == GIVP_SMMU_ERR_ARG,
          "overlapping table_pa and qtbl_pa rejected");

    smmu.idr0 = UINT32_C(0x12345678);
    CHECK(givp_smmu_probe_ro(&io, GIVP_SMMU_NONSEC_SID, &st) == GIVP_SMMU_ERR_GEOMETRY,
          "unexpected apps_smmu IDR0 rejected");
}

static void test_iris33_mvs0_lpi_quiesce(void)
{
    struct mock_hw hw;
    struct givp_ops ops;
    uint32_t lpi_stat = 0xdeadbeefu;
    int rc;

    /* 1. Already power-collapsed (WRAPPER_CORE_POWER_STATUS bit1 == 0): 0 writes, OK. */
    mock_hw_init(&hw, NULL, NULL);
    hw.reg_core_pwr_stat = 0u;
    ops = make_mock_ops(&hw);
    rc = givp_iris33_mvs0_lpi_quiesce(&ops, &lpi_stat);
    CHECK(rc == GIVP_OK && lpi_stat == 0u && hw.lpi_ctrl_writes == 0u && hw.ahb_bridge_writes == 0u,
          "MVS0 LPI quiesce skips writes when hardware already collapsed");

    /* 2. Active MVS0: clears CORE_CLK_CFG, retries LPI BUSY -> DONE, clears LPI_CTRL, pulses 0xa0160 3->2->0. */
    mock_hw_init(&hw, NULL, NULL);
    hw.reg_core_pwr_stat = GIVP_WRAPPER_CORE_PWR_ON_BIT;
    hw.reg_core_clk_cfg  = UINT32_C(0x11);
    hw.reg_vcodec_idle0  = GIVP_VCODEC_IDLE_BIT;
    hw.lpi_busy_retries  = 2u;
    hw.reg_aon_lpi_stat  = GIVP_AON_LPI_STATUS_DONE;
    ops = make_mock_ops(&hw);
    rc = givp_iris33_mvs0_lpi_quiesce(&ops, &lpi_stat);
    CHECK(rc == GIVP_OK && lpi_stat == GIVP_AON_LPI_STATUS_DONE,
          "MVS0 HPG 6.1.1 LPI handshake succeeds after BUSY retries");
    CHECK(hw.reg_core_clk_cfg == 0u && hw.reg_aon_lpi_ctrl == 0u && hw.lpi_ctrl_writes >= 4u,
          "CORE_CLK_CFG cleared and LPI_CTRL pulsed/cleared cleanly");
    CHECK(hw.ahb_bridge_writes == 3u && hw.ahb_bridge_seq[0] == 3u
          && hw.ahb_bridge_seq[1] == 2u && hw.ahb_bridge_seq[2] == 0u,
          "AHB_BRIDGE_SYNC_RESET (0x0a0160) pulsed 3->2->0 during MVS0 teardown");

    /* 3. Dead 0xffffffff MMIO read fails closed with zero writes. */
    mock_hw_init(&hw, NULL, NULL);
    hw.reg_core_pwr_stat = UINT32_C(0xffffffff);
    ops = make_mock_ops(&hw);
    rc = givp_iris33_mvs0_lpi_quiesce(&ops, &lpi_stat);
    CHECK(rc == GIVP_ERR_STATE && hw.lpi_ctrl_writes == 0u && hw.ahb_bridge_writes == 0u,
          "MVS0 LPI quiesce rejects dead 0xffffffff status read");
}

static void test_iris33_presets_controller_quiesce_and_diag(void)
{
    struct mock_hw hw;
    struct givp_ops ops;
    struct givp_boot_diag diag;
    uint32_t cpu_lpi = 0xdeadbeefu;
    uint32_t dbg_lpi = 0xdeadbeefu;
    int rc;

    /* 1. Full pineapple_reg_preset_table applied with masked 0xB0088 clear. */
    mock_hw_init(&hw, NULL, NULL);
    hw.reg_core_clk_cfg = UINT32_C(0x31); /* bit 0x20 must survive mask 0x11 */
    ops = make_mock_ops(&hw);
    givp_iris33_apply_presets(&ops);
    CHECK(hw.reg_core_clk_cfg == UINT32_C(0x20),
          "presets masked-clear 0x11 on WRAPPER_CORE_CLK_CFG (0xB0088)");
    CHECK(hw.reg_noc_qos[0] == UINT32_C(0x33332222)
          && hw.reg_noc_qos[1] == UINT32_C(0x44444444)
          && hw.reg_noc_qos[2] == UINT32_C(0x00001022)
          && hw.reg_noc_qos[3] == UINT32_C(0x00000000)
          && hw.reg_noc_qos[4] == UINT32_C(0x0000ffff),
          "presets program NOC_QOS 0x13030..0x13048");
    CHECK(hw.reg_noc_qos[5] == UINT32_C(0x33332222)
          && hw.reg_noc_qos[6] == UINT32_C(0x44444444)
          && hw.reg_noc_qos[7] == UINT32_C(0x00001022)
          && hw.reg_noc_qos[8] == UINT32_C(0x00000000)
          && hw.reg_noc_qos[9] == UINT32_C(0x0000ffff),
          "presets program NOC_QOS 0x13430..0x13448");
    CHECK(hw.reg_preset_a013c == GIVP_PRESET_A013C_VALUE,
          "presets program CPU_CS_PRESET_A013C = 0x99");

    /* 2. Boot diag snapshots all key Iris v3.3 registers verbatim. */
    hw.reg_ctrl_status = UINT32_C(0x00000004);
    hw.reg_ctrl_init   = UINT32_C(0x00000001);
    hw.reg_tz_cpu      = UINT32_C(0x00000001);
    hw.reg_intr_status = UINT32_C(0x00000008);
    hw.reg_core_pwr_stat = GIVP_WRAPPER_CORE_PWR_ON_BIT;
    hw.reg_sciacmdarg3 = UINT32_C(0x00000001);
    hw.reg_qtbl_info   = GIVP_QTBL_INFO_ENABLED;
    hw.reg_qtbl_addr   = GIVP_SMMU_HFI_QTBL_IOVA;
    hw.reg_sfr_addr    = GIVP_SMMU_HFI_SFR_IOVA | GIVP_HFI_VIDEO_ARCH_LX;
    hw.reg_mmap_addr   = GIVP_SMMU_HFI_MMAP_IOVA;
    hw.reg_uc_addr     = GIVP_SMMU_HFI_QTBL_IOVA;
    hw.reg_uc_size     = UINT32_C(0x00100000);
    hw.reg_h2x_en      = UINT32_C(0x00000001);
    hw.reg_x2rpmh      = UINT32_C(0x00000003);
    hw.reg_aon_lpi_stat = UINT32_C(0x00000001);
    hw.reg_vcodec_idle0 = GIVP_VCODEC_IDLE_BIT;
    hw.reg_noc_erl_mainctl = UINT32_C(0x00000003);
    hw.reg_noc_sbm_faultinen0 = UINT32_C(0x00000001);
    hw.reg_noc_errlog[0] = UINT32_C(0x11110000);
    hw.reg_noc_errlog[1] = UINT32_C(0x22220001);
    hw.reg_noc_errlog[6] = UINT32_C(0x33330006);
    hw.reg_noc_errlog[7] = UINT32_C(0x44440007);
    givp_hfi_capture_boot_diag(&ops, &diag);
    CHECK(diag.ctrl_status == UINT32_C(0x4)
          && diag.ctrl_init_rb == UINT32_C(0x1)
          && diag.tz_cpu_status == UINT32_C(0x1)
          && diag.wrapper_intr_status == UINT32_C(0x8)
          && diag.wrapper_core_pwr_stat == GIVP_WRAPPER_CORE_PWR_ON_BIT
          && diag.wrapper_core_clk_cfg == UINT32_C(0x20)
          && diag.sciacmdarg3_rb == UINT32_C(0x1)
          && diag.qtbl_info_rb == GIVP_QTBL_INFO_ENABLED
          && diag.qtbl_addr_rb == GIVP_SMMU_HFI_QTBL_IOVA
          && diag.sfr_addr_rb == (GIVP_SMMU_HFI_SFR_IOVA | GIVP_HFI_VIDEO_ARCH_LX)
          && diag.mmap_addr_rb == GIVP_SMMU_HFI_MMAP_IOVA
          && diag.preset_a013c_rb == GIVP_PRESET_A013C_VALUE
          && diag.uc_addr_rb == GIVP_SMMU_HFI_QTBL_IOVA
          && diag.uc_size_rb == UINT32_C(0x00100000)
          && diag.h2xsoftinten_rb == UINT32_C(0x1)
          && diag.x2rpmh_rb == UINT32_C(0x3)
          && diag.aon_lpi_stat == UINT32_C(0x1)
          && diag.vcodec_idle0 == GIVP_VCODEC_IDLE_BIT
          && diag.noc_erl_mainctl == UINT32_C(0x3)
          && diag.noc_sbm_faultinen0 == UINT32_C(0x1)
          && diag.noc_errlog0_lo == UINT32_C(0x11110000)
          && diag.noc_errlog0_hi == UINT32_C(0x22220001)
          && diag.noc_errlog3_lo == UINT32_C(0x33330006)
          && diag.noc_errlog3_hi == UINT32_C(0x44440007),
          "boot diag captures all Iris v3.3 registers accurately");

    /* 2b. Boot firmware does not write SCIACMDARG3 and traces CTRL_INIT mutations. */
    {
        struct givp_state st;
        struct givp_hfi_ring ring;
        memset(&st, 0, sizeof(st));
        memset(&ring, 0, sizeof(ring));
        mock_hw_init(&hw, NULL, NULL);
        hw.reg_ctrl_init = UINT32_C(0x00000555);
        hw.reg_sciacmdarg3 = UINT32_C(0xdead0058);
        hw.fail_hfi_boot_tmo = 1;
        hw.ctrl_init_mutate_to = UINT32_C(0x00000677);
        hw.ctrl_init_mutate_at = 250u;
        st.vpu_running = 1u;
        ring.qtbl_iova = GIVP_SMMU_HFI_QTBL_IOVA;
        ring.sfr_iova = GIVP_SMMU_HFI_SFR_IOVA;
        ring.mmap_iova = GIVP_SMMU_HFI_MMAP_IOVA;
        ring.uc_region_size = UINT32_C(0x00100000);
        ring.initialized = 1u;
        ops = make_mock_ops(&hw);
        rc = givp_hfi_boot_firmware(&ops, &ring, &st, 1300u);
        CHECK(rc == GIVP_ERR_HFI_BOOT_TMO,
              "boot firmware times out cleanly when CTRL_STATUS stays 0");
        CHECK(hw.reg_sciacmdarg3 == UINT32_C(0xdead0058),
              "boot firmware does not write SCIACMDARG3 (OnePlusOSS msm_vidc_iris33.c parity)");
        CHECK(st.ctrl_init_pre == UINT32_C(0x00000555)
              && st.ctrl_init_t0 == GIVP_CTRL_INIT_START
              && st.ctrl_init_rb == UINT32_C(0x00000677)
              && st.ctrl_init_changes == 1u
              && st.ctrl_init_samples[0] == GIVP_CTRL_INIT_START
              && st.ctrl_init_samples[1] == UINT32_C(0x00000677)
              && st.ctrl_init_samples[2] == UINT32_C(0x00000677)
              && st.ctrl_init_samples[3] == UINT32_C(0x00000677)
              && st.boot_polls == 1300u
              && st.boot_elapsed_us == UINT32_C(1110000),
              "boot firmware captures CTRL_INIT pre/t0/timeline/changes/elapsed accurately");
    }

    /* 3. Controller quiesce follows HPG 6.1.2 sequence cleanly. */
    mock_hw_init(&hw, NULL, NULL);
    hw.reg_cpu_lpi_ctrl = UINT32_C(0x0);
    hw.reg_cpu_lpi_stat = GIVP_CPU_LPI_STATUS_DONE;
    hw.reg_dbg_lpi_ctrl = UINT32_C(0x1);
    hw.reg_dbg_lpi_stat = UINT32_C(0x0);
    ops = make_mock_ops(&hw);
    rc = givp_iris33_controller_quiesce(&ops, &cpu_lpi, &dbg_lpi);
    CHECK(rc == GIVP_OK && cpu_lpi == GIVP_CPU_LPI_STATUS_DONE && dbg_lpi == 0u,
          "controller quiesce succeeds when CPU_NOC_LPI & DBG_LPI settle");
    CHECK(hw.reg_x2rpmh == (GIVP_X2RPMH_MASK_TENSILICA | GIVP_X2RPMH_MASK_CORE_PWR_ON),
          "controller quiesce masks X2RPMH=0x3");
    CHECK(hw.reg_cpu_lpi_ctrl == GIVP_CPU_LPI_REQ_PWR_DOWN && hw.cpu_lpi_writes == 1u,
          "controller quiesce requests CPU_NOC_LPI power down");
    CHECK(hw.reg_dbg_lpi_ctrl == 0u && hw.dbg_lpi_writes == 1u,
          "controller quiesce releases DEBUG_BRIDGE_LPI");
    CHECK(hw.axi_clk_writes == 2u && hw.axi_clk_seq[0] == GIVP_CTL_AXI_CLK_HALT
          && hw.axi_clk_seq[1] == 0u,
          "controller quiesce halts and restores TZ_CTL_AXI_CLOCK_CONFIG");
    CHECK(hw.qns_reset_writes == 2u && hw.qns_reset_seq[0] == GIVP_QNS_RESET_HIGH
          && hw.qns_reset_seq[1] == 0u,
          "controller quiesce pulses QNS4PDXFIFO_RESET 1->0");

    /* 4. Dead 0xffffffff CPU_LPI_CTRL fails closed with zero writes. */
    mock_hw_init(&hw, NULL, NULL);
    hw.reg_cpu_lpi_ctrl = UINT32_C(0xffffffff);
    ops = make_mock_ops(&hw);
    rc = givp_iris33_controller_quiesce(&ops, &cpu_lpi, &dbg_lpi);
    CHECK(rc == GIVP_ERR_STATE && hw.cpu_lpi_writes == 0u && hw.dbg_lpi_writes == 0u
          && hw.qns_reset_writes == 0u && hw.axi_clk_writes == 0u,
          "controller quiesce rejects dead 0xffffffff CPU_LPI_CTRL read");
}

struct mock_log_buf {
    char lines[16][128];
    uint32_t count;
};

static void mock_log_capture(void *cookie, const char *line)
{
    struct mock_log_buf *lb = (struct mock_log_buf *)cookie;
    if (!lb || !line || lb->count >= 16u) {
        return;
    }
    strncpy(lb->lines[lb->count], line, sizeof(lb->lines[0]) - 1u);
    lb->lines[lb->count][sizeof(lb->lines[0]) - 1u] = '\0';
    ++lb->count;
}

static void setup_sys_ready_state(struct mock_hw *hw, struct givp_ops *ops,
                                  struct givp_hfi_ring *ring,
                                  uint8_t *qtbl_mem, uint8_t *sfr_mem,
                                  struct givp_state *st)
{
    struct givp_mem_policy pol;
    memset(&pol, 0, sizeof(pol));
    pol.xnu_ram_base = UINT64_C(0x80000000);
    pol.xnu_ram_bytes = UINT64_C(0x100000000);
    memset(ring, 0, sizeof(*ring));
    memset(st, 0, sizeof(*st));
    memset(qtbl_mem, 0, givp_hfi_total_slab_bytes(4096u));
    memset(sfr_mem, 0, GIVP_HFI_SFR_BYTES);
    ring->qtbl_va = qtbl_mem;
    ring->sfr_va = sfr_mem;
    ring->qtbl_phys = UINT64_C(0xc1000000);
    ring->sfr_phys = UINT64_C(0xc1010000);
    ring->qtbl_iova = GIVP_SMMU_HFI_QTBL_IOVA;
    ring->sfr_iova = GIVP_SMMU_HFI_SFR_IOVA;
    ring->queue_bytes = 4096u;
    mock_hw_init(hw, NULL, ring);
    hw->reg_ctrl_status = GIVP_CTRL_STATUS_READY | GIVP_CTRL_STATUS_VCODEC_IDLE;
    hw->reg_tz_cpu = GIVP_TZ_CPU_STATUS_WFI_BIT;
    *ops = make_mock_ops(hw);
    st->vpu_running = 1u;
    st->pas_auth_ok = 1u;
    st->hw_prepared = 1u;
    st->hfi_ready = 1u;
    st->hfi_sys_init_ack = 1u;
    st->phase = GIVP_PHASE_SYS_READY;
    (void)givp_hfi_init_queues(ops, &pol, ring, st);
}

static void test_hfi_gen2_h264_session_lifecycle(void)
{
    static const char k_sfr_text[] = "MAX_SESS_LIMIT_EXCEEDED";
    uint8_t pkt[256];
    uint8_t qtbl_mem[16384];
    uint8_t sfr_mem[GIVP_HFI_SFR_BYTES];
    struct givp_hfi_ring ring;
    struct givp_state st;
    struct givp_ops ops;
    struct mock_hw hw;
    struct givp_hfi_session_cfg cfg;
    struct givp_hfi_session_result res;
    struct givp_hfi_pkt_rx_info rx;
    struct mock_log_buf logs;
    char fmt[320];
    uint32_t next_id;
    uint32_t n;
    int rc;

    /* 1. Struct sizes & explicit zero-padding invariants. */
    CHECK(sizeof(struct givp_hfi_session_cfg) == 32u, "session_cfg exact size 32B");
    CHECK(sizeof(struct givp_hfi_pkt_rx_info) == 40u, "pkt_rx_info exact size 40B");
    CHECK(sizeof(struct givp_hfi_session_result) == 208u, "session_result exact size 208B");

    /* 2. Exact Gen2 HFI_CMD_OPEN packet encoding (hdr.session_id MUST be 0). */
    n = givp_hfi_session_build_open_pkt(pkt, sizeof(pkt), 10u, 20u, 0x07u);
    CHECK(n == 68u
          && givp_rd32(pkt + 0) == 68u
          && givp_rd32(pkt + 4) == 0u
          && givp_rd32(pkt + 8) == 10u
          && givp_rd32(pkt + 28) == 1u
          && givp_rd32(pkt + 32) == 36u
          && givp_rd32(pkt + 36) == UINT32_C(0x01000003)
          && givp_rd32(pkt + 40) == (GIVP_HFI_HOST_FLAGS_RESPONSE | GIVP_HFI_HOST_FLAGS_INTR)
          && givp_rd32(pkt + 44) == GIVP_HFI_PAYLOAD_U32
          && givp_rd32(pkt + 48) == GIVP_HFI_PORT_NONE
          && givp_rd32(pkt + 52) == 20u
          && givp_rd32(pkt + 64) == 0x07u,
          "HFI_CMD_OPEN exact Gen2 wire format");
    CHECK(givp_hfi_session_build_open_pkt(pkt, sizeof(pkt), 1u, 2u, 0u) == 0u,
          "HFI_CMD_OPEN rejects zero session_id");

    /* 3. HFI_PROP_CODEC & HFI_PROP_DEC_DEFAULT_HEADER exact wire formats. */
    n = givp_hfi_session_build_codec_pkt(pkt, sizeof(pkt), 11u, 21u, 0x07u, GIVP_HFI_CODEC_DECODE_AVC);
    CHECK(n == 68u
          && givp_rd32(pkt + 4) == 0x07u
          && givp_rd32(pkt + 36) == UINT32_C(0x03000100)
          && givp_rd32(pkt + 40) == GIVP_HFI_HOST_FLAGS_NONE
          && givp_rd32(pkt + 44) == GIVP_HFI_PAYLOAD_U32_ENUM
          && givp_rd32(pkt + 48) == GIVP_HFI_PORT_NONE
          && givp_rd32(pkt + 64) == 1u,
          "HFI_PROP_CODEC (DECODE_AVC) exact Gen2 wire format");

    n = givp_hfi_session_build_default_hdr_pkt(pkt, sizeof(pkt), 12u, 22u, 0x07u);
    CHECK(n == 68u
          && givp_rd32(pkt + 4) == 0x07u
          && givp_rd32(pkt + 36) == UINT32_C(0x03000168)
          && givp_rd32(pkt + 44) == GIVP_HFI_PAYLOAD_U32
          && givp_rd32(pkt + 48) == GIVP_HFI_PORT_BITSTREAM
          && givp_rd32(pkt + 64) == 0u,
          "HFI_PROP_DEC_DEFAULT_HEADER exact Gen2 wire format");

    /* 4. H.264 decoder properties: 320x240 NV12 (3 pkts), 321x241 align16, UBWC (2 pkts). */
    next_id = 30u;
    n = givp_hfi_session_build_h264_props_pkts(pkt, sizeof(pkt), 13u, &next_id, 0x07u,
                                               320u, 240u, GIVP_HFI_COLOR_FMT_NV12);
    CHECK(n == (32u + 36u + 36u + 40u)
          && givp_rd32(pkt + 4) == 0x07u
          && givp_rd32(pkt + 28) == 3u
          && next_id == 33u
          && givp_rd32(pkt + 32 + 4) == UINT32_C(0x03000103)
          && givp_rd32(pkt + 32 + 12) == GIVP_HFI_PAYLOAD_U32
          && givp_rd32(pkt + 32 + 16) == GIVP_HFI_PORT_BITSTREAM
          && givp_rd32(pkt + 32 + 32) == UINT32_C(0x014000f0)
          && givp_rd32(pkt + 68 + 4) == UINT32_C(0x03000101)
          && givp_rd32(pkt + 68 + 12) == GIVP_HFI_PAYLOAD_U32_ENUM
          && givp_rd32(pkt + 68 + 16) == GIVP_HFI_PORT_RAW
          && givp_rd32(pkt + 68 + 32) == GIVP_HFI_COLOR_FMT_NV12
          && givp_rd32(pkt + 104 + 0) == 40u
          && givp_rd32(pkt + 104 + 4) == UINT32_C(0x03000104)
          && givp_rd32(pkt + 104 + 12) == GIVP_HFI_PAYLOAD_64_PACKED
          && givp_rd32(pkt + 104 + 16) == GIVP_HFI_PORT_RAW
          && givp_rd32(pkt + 104 + 32) == UINT32_C(0x014000f0)
          && givp_rd32(pkt + 104 + 36) == UINT32_C(0x01400078),
          "H.264 320x240 NV12 property bundle exact wire format");

    next_id = 40u;
    n = givp_hfi_session_build_h264_props_pkts(pkt, sizeof(pkt), 14u, &next_id, 0x07u,
                                               321u, 241u, GIVP_HFI_COLOR_FMT_NV12);
    CHECK(n == 144u
          && givp_rd32(pkt + 32 + 32) == ((336u << 16u) | 256u)
          && givp_rd32(pkt + 104 + 32) == ((321u << 16u) | 241u)
          && givp_rd32(pkt + 104 + 36) == ((321u << 16u) | 120u),
          "H.264 bitstream resolution aligns to 16 while linear stride uses exact WxH");

    next_id = 50u;
    n = givp_hfi_session_build_h264_props_pkts(pkt, sizeof(pkt), 15u, &next_id, 0x07u,
                                               320u, 240u, GIVP_HFI_COLOR_FMT_NV12_UBWC);
    CHECK(n == (32u + 36u + 36u) && givp_rd32(pkt + 28) == 2u,
          "H.264 UBWC skips linear stride/scanline packet (upstream parity)");

    /* 5. Exact Gen2 HFI_CMD_CLOSE packet encoding. */
    n = givp_hfi_session_build_close_pkt(pkt, sizeof(pkt), 16u, 55u, 0x07u);
    CHECK(n == 64u
          && givp_rd32(pkt + 0) == 64u
          && givp_rd32(pkt + 4) == 0x07u
          && givp_rd32(pkt + 28) == 1u
          && givp_rd32(pkt + 32) == 32u
          && givp_rd32(pkt + 36) == UINT32_C(0x01000004)
          && givp_rd32(pkt + 40) == (GIVP_HFI_HOST_FLAGS_RESPONSE | GIVP_HFI_HOST_FLAGS_INTR
                                     | GIVP_HFI_HOST_FLAGS_NON_DISCARD)
          && givp_rd32(pkt + 44) == GIVP_HFI_PAYLOAD_NONE
          && givp_rd32(pkt + 48) == GIVP_HFI_PORT_NONE
          && givp_rd32(pkt + 52) == 55u,
          "HFI_CMD_CLOSE exact Gen2 wire format");

    /* 6. Response parser edge cases (ACK, session error type/flag, sys error, info, malformed). */
    memset(pkt, 0, sizeof(pkt));
    givp_wr32(pkt + 0, 64u);
    givp_wr32(pkt + 4, 0x07u);
    givp_wr32(pkt + 28, 1u);
    givp_wr32(pkt + 32, 32u);
    givp_wr32(pkt + 36, GIVP_HFI_CMD_OPEN);
    givp_wr32(pkt + 40, GIVP_HFI_FW_FLAGS_SUCCESS);
    givp_wr32(pkt + 52, 99u);
    CHECK(givp_hfi_parse_session_response(pkt, 64u, GIVP_HFI_CMD_OPEN, 99u, 0x07u, &rx) == 1
          && rx.matched_ack == 1u && rx.hdr_session_id == 0x07u && rx.pkt_size == 32u,
          "parser accepts valid OPEN ACK");

    givp_wr32(pkt + 40, GIVP_HFI_FW_FLAGS_INFO);
    CHECK(givp_hfi_parse_session_response(pkt, 64u, GIVP_HFI_CMD_OPEN, 99u, 0x07u, &rx) == 0
          && rx.matched_ack == 0u,
          "parser ignores informational packet and continues polling");

    givp_wr32(pkt + 36, GIVP_HFI_ERR_UNKNOWN_SESSION);
    givp_wr32(pkt + 40, 0u);
    CHECK(givp_hfi_parse_session_response(pkt, 64u, GIVP_HFI_CMD_OPEN, 99u, 0x07u, &rx) == -1
          && rx.is_sess_err == 1u && rx.fw_err_code == GIVP_HFI_ERR_UNKNOWN_SESSION,
          "parser decodes session error from packet type range");

    givp_wr32(pkt + 36, GIVP_HFI_SYS_ERROR_WD_TIMEOUT);
    CHECK(givp_hfi_parse_session_response(pkt, 64u, GIVP_HFI_CMD_OPEN, 99u, 0x07u, &rx) == -1
          && rx.is_sys_err == 1u && rx.fw_err_code == GIVP_HFI_SYS_ERROR_WD_TIMEOUT,
          "parser decodes system watchdog timeout error");

    CHECK(givp_hfi_parse_session_response(pkt, 20u, GIVP_HFI_CMD_OPEN, 99u, 0x07u, &rx) == -1,
          "parser rejects truncated envelope");
    givp_wr32(pkt + 0, 128u);
    CHECK(givp_hfi_parse_session_response(pkt, 64u, GIVP_HFI_CMD_OPEN, 99u, 0x07u, &rx) == -1,
          "parser rejects hdr_sz > rx_bytes");

    /* 7. Prerequisite guard: refuse before SYS_INIT ACK. */
    setup_sys_ready_state(&hw, &ops, &ring, qtbl_mem, sfr_mem, &st);
    st.hfi_sys_init_ack = 0u;
    CHECK(givp_hfi_session_probe_h264(&ops, &ring, &st, NULL, 1u, NULL, NULL, &res) == GIVP_ERR_STATE
          && hw.sess_cmd_count == 0u && hw.teardown_seq_count == 0u,
          "session probe refuses execution before SYS_INIT ACK");

    /* 8. Full happy path: OPEN -> CODEC -> DEFAULT_HDR -> 3 H.264 props -> CLOSE -> PC_PREP -> SHUTDOWN. */
    setup_sys_ready_state(&hw, &ops, &ring, qtbl_mem, sfr_mem, &st);
    memset(&cfg, 0, sizeof(cfg));
    cfg.session_id = 0x07u;
    cfg.codec = GIVP_HFI_CODEC_DECODE_AVC;
    cfg.width = 320u;
    cfg.height = 240u;
    cfg.color_format = GIVP_HFI_COLOR_FMT_NV12;
    cfg.set_props = 1u;
    cfg.open_polls = 20u;
    cfg.close_polls = 20u;
    memset(&logs, 0, sizeof(logs));
    rc = givp_hfi_session_probe_h264(&ops, &ring, &st, &cfg, 1u, mock_log_capture, &logs, &res);
    CHECK(rc == GIVP_OK
          && res.open_acked == 1u && res.props_sent == 1u && res.close_acked == 1u
          && res.teardown_ran == 1u && res.pc_rc == 0u && res.shutdown_rc == 0u
          && st.phase == GIVP_PHASE_SHUTDOWN,
          "full H.264 session probe succeeds with clean teardown");
    CHECK(hw.sess_cmd_count == 7u
          && hw.sess_cmd_log[0] == GIVP_HFI_CMD_OPEN && hw.sess_cmd_sid_log[0] == 0u
          && hw.sess_cmd_log[1] == GIVP_HFI_PROP_CODEC && hw.sess_cmd_sid_log[1] == 0x07u
          && hw.sess_cmd_log[2] == GIVP_HFI_PROP_DEC_DEFAULT_HDR
          && hw.sess_cmd_log[3] == GIVP_HFI_PROP_BITSTREAM_RES
          && hw.sess_cmd_log[4] == GIVP_HFI_PROP_COLOR_FORMAT
          && hw.sess_cmd_log[5] == GIVP_HFI_PROP_LINEAR_STRIDE_SL
          && hw.sess_cmd_log[6] == GIVP_HFI_CMD_CLOSE && hw.sess_cmd_sid_log[6] == 0x07u,
          "session probe transmits exact ordered Gen2 command/property stream");
    CHECK(hw.teardown_seq_count == 3u
          && hw.teardown_seq[0] == GIVP_HFI_CMD_CLOSE
          && hw.teardown_seq[1] == GIVP_HFI_CMD_POWER_COLLAPSE
          && hw.teardown_seq[2] == GIVP_PAS_CMD_SHUTDOWN,
          "teardown ordering is strictly CLOSE -> PC_PREP -> PAS_SHUTDOWN");
    CHECK(logs.count == 6u
          && strcmp(logs.lines[0], "step=sess_open_send") == 0
          && strcmp(logs.lines[1], "step=sess_open_done rc=0 sid=0x7 fw_err=0x0") == 0
          && strcmp(logs.lines[2], "step=sess_props_done rc=0") == 0
          && strcmp(logs.lines[3], "step=sess_close_done rc=0") == 0
          && strcmp(logs.lines[4], "step=pc_prep_done rc=0") == 0
          && strcmp(logs.lines[5], "step=shutdown_done rc=0") == 0,
          "breadcrumb logs match exact expected format");
    CHECK(giulia_iris_vpu_format_session_result(&res, fmt, sizeof(fmt)) > 0u
          && strstr(fmt, "sid=0x7") != NULL && strstr(fmt, "open=0/ack=1") != NULL,
          "session result formatter outputs expected fields");

    /* 9. FW session error on OPEN captures SFR and still runs PC_PREP -> PAS_SHUTDOWN. */
    setup_sys_ready_state(&hw, &ops, &ring, qtbl_mem, sfr_mem, &st);
    hw.inject_sess_open_fw_err = 1;
    hw.sess_fw_err_code = GIVP_HFI_ERR_MAX_SESSIONS;
    memcpy(sfr_mem + 4u, k_sfr_text, sizeof(k_sfr_text));
    rc = givp_hfi_session_probe_h264(&ops, &ring, &st, &cfg, 1u, NULL, NULL, &res);
    CHECK(rc == GIVP_ERR_HFI_SESS_FW_ERR
          && res.open_acked == 0u && res.close_acked == 0u
          && res.fw_err_code == GIVP_HFI_ERR_MAX_SESSIONS
          && res.sfr_captured == 1u
          && strcmp(res.sfr_msg, k_sfr_text) == 0
          && res.teardown_ran == 1u && res.pc_rc == 0u && res.shutdown_rc == 0u
          && hw.teardown_seq_count == 2u
          && hw.teardown_seq[0] == GIVP_HFI_CMD_POWER_COLLAPSE
          && hw.teardown_seq[1] == GIVP_PAS_CMD_SHUTDOWN,
          "FW OPEN error captures SFR and runs PC_PREP -> PAS_SHUTDOWN without hanging on CLOSE");

    /* 10. OPEN timeout skips CLOSE and still runs PC_PREP -> PAS_SHUTDOWN. */
    setup_sys_ready_state(&hw, &ops, &ring, qtbl_mem, sfr_mem, &st);
    hw.inject_sess_open_tmo = 1;
    cfg.open_polls = 5u;
    rc = givp_hfi_session_probe_h264(&ops, &ring, &st, &cfg, 1u, NULL, NULL, &res);
    CHECK(rc == GIVP_ERR_HFI_SESS_TMO
          && res.open_polls == 5u && res.open_acked == 0u && res.close_acked == 0u
          && hw.teardown_seq_count == 2u
          && hw.teardown_seq[0] == GIVP_HFI_CMD_POWER_COLLAPSE
          && hw.teardown_seq[1] == GIVP_PAS_CMD_SHUTDOWN,
          "OPEN timeout runs clean PC_PREP -> PAS_SHUTDOWN");

    /* 11. CLOSE timeout still runs PC_PREP -> PAS_SHUTDOWN. */
    setup_sys_ready_state(&hw, &ops, &ring, qtbl_mem, sfr_mem, &st);
    hw.inject_sess_close_tmo = 1;
    cfg.open_polls = 20u;
    cfg.close_polls = 4u;
    rc = givp_hfi_session_probe_h264(&ops, &ring, &st, &cfg, 1u, NULL, NULL, &res);
    CHECK(rc == GIVP_ERR_HFI_SESS_TMO
          && res.open_acked == 1u && res.close_acked == 0u && res.close_polls == 4u
          && hw.teardown_seq_count == 3u
          && hw.teardown_seq[0] == GIVP_HFI_CMD_CLOSE
          && hw.teardown_seq[1] == GIVP_HFI_CMD_POWER_COLLAPSE
          && hw.teardown_seq[2] == GIVP_PAS_CMD_SHUTDOWN,
          "CLOSE timeout still runs PC_PREP -> PAS_SHUTDOWN");

    /* 12. Watchdog IRQ during OPEN reports WD timeout and still tears down. */
    setup_sys_ready_state(&hw, &ops, &ring, qtbl_mem, sfr_mem, &st);
    hw.inject_sess_open_wd = 1;
    rc = givp_hfi_session_probe_h264(&ops, &ring, &st, &cfg, 1u, NULL, NULL, &res);
    CHECK(rc == GIVP_ERR_HFI_SESS_FW_ERR
          && res.fw_err_code == GIVP_HFI_SYS_ERROR_WD_TIMEOUT
          && res.teardown_ran == 1u && res.shutdown_rc == 0u
          && hw.teardown_seq_count == 2u
          && hw.teardown_seq[0] == GIVP_HFI_CMD_POWER_COLLAPSE
          && hw.teardown_seq[1] == GIVP_PAS_CMD_SHUTDOWN,
          "watchdog IRQ during OPEN fails fast and tears down cleanly");
}

struct dec_log_cap {
    uint32_t lines;
    uint32_t pkt_lines;
};

static void test_dec_log_cb(void *cookie, const char *line)
{
    struct dec_log_cap *c = (struct dec_log_cap *)cookie;
    if (!c || !line) {
        return;
    }
    ++c->lines;
    if (strncmp(line, "pkt[", 4u) == 0) {
        ++c->pkt_lines;
    }
}

static void test_hfi_gen2_h264_decode_probe(void)
{
    struct mock_hw hw;
    struct givp_ops ops;
    struct givp_hfi_ring ring;
    struct givp_state st;
    struct givp_hfi_buffer hbuf;
    struct givp_hfi_decode_cfg cfg;
    struct givp_hfi_decode_result res;
    struct givp_smmu_map_spec spec;
    struct dec_log_cap lcap;
    uint8_t qtbl_mem[4096 + 3 * 4096];
    uint8_t sfr_mem[GIVP_HFI_SFR_BYTES];
    uint64_t tables[GIVP_SMMU_TABLES_BYTES / 8u];
    uint8_t pkt[256];
    char fbuf[384];
    uint32_t props[2];
    uint32_t n;
    uint32_t first_idx;
    uint32_t last_idx;
    int rc;

    /* 1. Upstream wire struct sizes and field offsets. */
    CHECK(sizeof(struct givp_hfi_buffer) == 64u, "givp_hfi_buffer exact wire size 64B");
    CHECK(offsetof(struct givp_hfi_buffer, type) == 0u
          && offsetof(struct givp_hfi_buffer, index) == 4u
          && offsetof(struct givp_hfi_buffer, base_address) == 8u
          && offsetof(struct givp_hfi_buffer, addr_offset) == 16u
          && offsetof(struct givp_hfi_buffer, buffer_size) == 20u
          && offsetof(struct givp_hfi_buffer, data_offset) == 24u
          && offsetof(struct givp_hfi_buffer, data_size) == 28u
          && offsetof(struct givp_hfi_buffer, timestamp) == 32u
          && offsetof(struct givp_hfi_buffer, flags) == 40u
          && offsetof(struct givp_hfi_buffer, reserved) == 44u,
          "givp_hfi_buffer exact upstream field offsets");
    CHECK(sizeof(struct givp_smmu_region) == 16u, "givp_smmu_region exact size 16B");
    CHECK(sizeof(struct givp_smmu_map_spec) == 104u, "givp_smmu_map_spec exact size 104B");
    CHECK(sizeof(struct givp_hfi_decode_cfg) == 160u, "decode_cfg exact size 160B");
    CHECK(sizeof(struct givp_hfi_decode_result) == 388u, "decode_result exact size 388B");

    /* 1b. Exact SM8650 Iris v3.3 (num_vpp_pipe=4) 320x240 H.264 buffer size formulas. */
    CHECK(givp_hfi_h264_bin_bytes(320u, 240u, 4u) == UINT32_C(5652480)
          && givp_hfi_h264_comv_bytes(320u, 240u, 4u) == UINT32_C(172544)
          && givp_hfi_h264_comv_bytes(320u, 240u, 8u) == UINT32_C(344576)
          && givp_hfi_h264_comv_bytes(320u, 240u, 16u) == UINT32_C(688640)
          && givp_hfi_h264_non_comv_bytes(320u, 240u, 4u) == UINT32_C(557056)
          && givp_hfi_h264_line_bytes(320u, 240u, 0u, 4u) == UINT32_C(649472)
          && givp_hfi_h264_line_bytes(320u, 240u, 1u, 4u) == UINT32_C(685824)
          && givp_hfi_h264_persist_bytes() == UINT32_C(498176)
          && givp_hfi_dpb_qc08c_bytes(320u, 240u) == UINT32_C(155648)
          && givp_hfi_raw_nv12_bytes(320u, 240u) == UINT32_C(147456),
          "exact SM8650 Iris 3.3 320x240 H.264 buffer size formulas match upstream");

    /* 2. Verified 275-byte 320x240 H.264 Annex-B IDR sanity (SPS + PPS + IDR). */
    CHECK(GIVP_HFI_DEC_H264_IDR_320X240_BYTES == 275u
          && givp_hfi_dec_h264_idr_320x240[0] == 0x00u
          && givp_hfi_dec_h264_idr_320x240[1] == 0x00u
          && givp_hfi_dec_h264_idr_320x240[2] == 0x00u
          && givp_hfi_dec_h264_idr_320x240[3] == 0x01u
          && (givp_hfi_dec_h264_idr_320x240[4] & 0x1fu) == 7u
          && givp_hfi_dec_h264_idr_320x240[27] == 0x00u
          && givp_hfi_dec_h264_idr_320x240[30] == 0x01u
          && (givp_hfi_dec_h264_idr_320x240[31] & 0x1fu) == 8u
          && givp_hfi_dec_h264_idr_320x240[36] == 0x00u
          && givp_hfi_dec_h264_idr_320x240[39] == 0x01u
          && (givp_hfi_dec_h264_idr_320x240[40] & 0x1fu) == 5u,
          "embedded 275B 320x240 H.264 Annex-B has SPS/PPS/IDR start codes");

    /* 3. Gen2 packet builders exact wire format. */
    props[0] = GIVP_HFI_PROP_BITSTREAM_RES;
    props[1] = GIVP_HFI_PROP_PROFILE;
    n = givp_hfi_session_build_subscribe_mode_pkt(pkt, (uint32_t)sizeof(pkt),
                                                  1u, 10u, 0x01u,
                                                  GIVP_HFI_PORT_BITSTREAM,
                                                  GIVP_HFI_MODE_PORT_SETTINGS_CHG,
                                                  props, 2u);
    CHECK(n == 32u + 32u + 12u
          && givp_rd32(pkt + 36) == GIVP_HFI_CMD_SUBSCRIBE_MODE
          && givp_rd32(pkt + 40) == (GIVP_HFI_HOST_FLAGS_RESPONSE | GIVP_HFI_HOST_FLAGS_INTR)
          && givp_rd32(pkt + 44) == GIVP_HFI_PAYLOAD_U32_ARRAY
          && givp_rd32(pkt + 48) == GIVP_HFI_PORT_BITSTREAM
          && givp_rd32(pkt + 64) == GIVP_HFI_MODE_PORT_SETTINGS_CHG
          && givp_rd32(pkt + 68) == GIVP_HFI_PROP_BITSTREAM_RES
          && givp_rd32(pkt + 72) == GIVP_HFI_PROP_PROFILE,
          "SUBSCRIBE_MODE exact Gen2 wire format");

    n = givp_hfi_session_build_start_pkt(pkt, (uint32_t)sizeof(pkt),
                                         2u, 11u, 0x01u, GIVP_HFI_PORT_BITSTREAM);
    CHECK(n == 64u
          && givp_rd32(pkt + 36) == GIVP_HFI_CMD_START
          && givp_rd32(pkt + 40) == (GIVP_HFI_HOST_FLAGS_RESPONSE | GIVP_HFI_HOST_FLAGS_INTR)
          && givp_rd32(pkt + 44) == GIVP_HFI_PAYLOAD_NONE
          && givp_rd32(pkt + 48) == GIVP_HFI_PORT_BITSTREAM,
          "HFI_CMD_START exact Gen2 wire format");

    n = givp_hfi_session_build_stop_pkt(pkt, (uint32_t)sizeof(pkt),
                                        3u, 12u, 0x01u, GIVP_HFI_PORT_BITSTREAM);
    CHECK(n == 64u
          && givp_rd32(pkt + 36) == GIVP_HFI_CMD_STOP
          && givp_rd32(pkt + 40) == (GIVP_HFI_HOST_FLAGS_RESPONSE
                                     | GIVP_HFI_HOST_FLAGS_INTR
                                     | GIVP_HFI_HOST_FLAGS_NON_DISCARD)
          && givp_rd32(pkt + 48) == GIVP_HFI_PORT_BITSTREAM,
          "HFI_CMD_STOP exact Gen2 wire format");

    givp_memzero(&hbuf, sizeof(hbuf));
    hbuf.type = GIVP_HFI_BUF_BITSTREAM;
    hbuf.base_address = GIVP_SMMU_HFI_DEC_BUF_IOVA;
    hbuf.buffer_size = 300u; /* Must align up to 512 for DECODER INPUT. */
    hbuf.data_size = GIVP_HFI_DEC_H264_IDR_320X240_BYTES;
    hbuf.flags = GIVP_HFI_BUF_HOST_FLAG_CB_NSEC;
    n = givp_hfi_session_build_buffer_pkt(pkt, (uint32_t)sizeof(pkt),
                                          4u, 13u, 0x01u, GIVP_HFI_PORT_BITSTREAM, &hbuf);
    CHECK(n == 128u
          && givp_rd32(pkt + 36) == GIVP_HFI_CMD_BUFFER
          && givp_rd32(pkt + 40) == GIVP_HFI_HOST_FLAGS_INTR
          && givp_rd32(pkt + 44) == GIVP_HFI_PAYLOAD_STRUCTURE
          && givp_rd32(pkt + 48) == GIVP_HFI_PORT_BITSTREAM
          && givp_rd32(pkt + 64 + 0) == GIVP_HFI_BUF_BITSTREAM
          && givp_rd32(pkt + 64 + 8) == GIVP_SMMU_HFI_DEC_BUF_IOVA
          && givp_rd32(pkt + 64 + 20) == 512u
          && givp_rd32(pkt + 64 + 28) == 275u
          && givp_rd32(pkt + 64 + 40) == GIVP_HFI_BUF_HOST_FLAG_CB_NSEC,
          "HFI_CMD_BUFFER aligns BITSTREAM buffer_size to 256 and encodes 64B struct");

    /* 4. Optional 3rd SMMU DMA range validation inside existing 2 MiB L2 window. */
    givp_memzero(&spec, sizeof(spec));
    spec.table_pa   = UINT64_C(0x100000000);
    spec.qtbl_pa    = UINT64_C(0x100100000);
    spec.qtbl_iova  = GIVP_SMMU_HFI_QTBL_IOVA;
    spec.qtbl_bytes = UINT32_C(0x00010000);
    spec.sfr_pa     = UINT64_C(0x100200000);
    spec.sfr_iova   = GIVP_SMMU_HFI_SFR_IOVA;
    spec.sfr_bytes  = UINT32_C(0x00002000);
    spec.buf_pa     = UINT64_C(0x100300000);
    spec.buf_iova   = GIVP_SMMU_HFI_DEC_BUF_IOVA;
    spec.buf_bytes  = GIVP_HFI_DEC_BUF_ALLOC_BYTES;
    rc = givp_smmu_build_tables(&spec, tables);
    first_idx = (GIVP_SMMU_HFI_DEC_BUF_IOVA >> 12u) & UINT32_C(0x1ff);
    last_idx = ((GIVP_SMMU_HFI_DEC_BUF_IOVA + GIVP_HFI_DEC_BUF_ALLOC_BYTES - 4096u) >> 12u) & UINT32_C(0x1ff);
    CHECK(rc == GIVP_SMMU_OK
          && (tables[1024u + first_idx] & UINT64_C(0x000fffffffff000)) == spec.buf_pa
          && (tables[1024u + last_idx] & UINT64_C(0x000fffffffff000))
             == spec.buf_pa + (uint64_t)(GIVP_HFI_DEC_BUF_ALLOC_BYTES - 4096u),
          "SMMU optional 3rd range maps decode buffers inside existing L2 window");

    spec.buf_iova = GIVP_SMMU_HFI_SFR_IOVA;
    CHECK(givp_smmu_build_tables(&spec, tables) == GIVP_SMMU_ERR_ARG,
          "SMMU rejects decode buffer overlapping SFR IOVA");
    spec.buf_iova = GIVP_SMMU_HFI_DEC_BUF_IOVA;
    spec.buf_pa = spec.qtbl_pa;
    CHECK(givp_smmu_build_tables(&spec, tables) == GIVP_SMMU_ERR_ARG,
          "SMMU rejects decode buffer overlapping QTBL PA");
    spec.buf_pa = UINT64_C(0x100300000);
    spec.buf_iova = UINT32_C(0x259f0000);
    spec.buf_bytes = UINT32_C(0x00020000);
    CHECK(givp_smmu_build_tables(&spec, tables) == GIVP_SMMU_ERR_ARG,
          "SMMU rejects decode buffer crossing 2 MiB L2 boundary");

    /* 4b. Multi-L3-page SMMU mapping covering [0x25800000..0x27400000) (64 KiB tables). */
    {
        static uint64_t dec_tables[GIVP_SMMU_DEC_TABLES_BYTES / 8u];
        struct givp_smmu_region extras[8];
        uint32_t l2_bin;
        uint32_t l3_bin;
        uint32_t l2_raw;
        uint32_t l3_raw;

        givp_memzero(extras, sizeof(extras));
        extras[0].pa = UINT64_C(0x101000000); extras[0].iova = GIVP_SMMU_HFI_DEC_BS_IOVA;       extras[0].bytes = GIVP_HFI_DEC_BITSTREAM_BYTES;
        extras[1].pa = UINT64_C(0x101100000); extras[1].iova = GIVP_SMMU_HFI_DEC_PERSIST_IOVA;  extras[1].bytes = GIVP_HFI_H264_PERSIST_PAGES;
        extras[2].pa = UINT64_C(0x101200000); extras[2].iova = GIVP_SMMU_HFI_DEC_COMV_IOVA;     extras[2].bytes = GIVP_SMMU_HFI_DEC_COMV_PAGES;
        extras[3].pa = UINT64_C(0x101300000); extras[3].iova = GIVP_SMMU_HFI_DEC_NONCOMV_IOVA;  extras[3].bytes = GIVP_SMMU_HFI_DEC_NONCOMV_PAGES;
        extras[4].pa = UINT64_C(0x101400000); extras[4].iova = GIVP_SMMU_HFI_DEC_LINE_IOVA;     extras[4].bytes = GIVP_SMMU_HFI_DEC_LINE_PAGES;
        extras[5].pa = UINT64_C(0x102000000); extras[5].iova = GIVP_SMMU_HFI_DEC_BIN_IOVA;      extras[5].bytes = GIVP_SMMU_HFI_DEC_BIN_PAGES;
        extras[6].pa = UINT64_C(0x103000000); extras[6].iova = GIVP_SMMU_HFI_DEC_DPB_BASE_IOVA; extras[6].bytes = GIVP_SMMU_HFI_DEC_DPB_STRIDE * 8u;
        extras[7].pa = UINT64_C(0x104000000); extras[7].iova = GIVP_SMMU_HFI_DEC_RAW_BASE_IOVA; extras[7].bytes = GIVP_SMMU_HFI_DEC_RAW_STRIDE * 8u;

        givp_memzero(&spec, sizeof(spec));
        spec.table_pa           = UINT64_C(0x100000000);
        spec.qtbl_pa            = UINT64_C(0x100100000);
        spec.qtbl_iova          = GIVP_SMMU_HFI_QTBL_IOVA;
        spec.qtbl_bytes         = UINT32_C(0x00010000);
        spec.sfr_pa             = UINT64_C(0x100200000);
        spec.sfr_iova           = GIVP_SMMU_HFI_SFR_IOVA;
        spec.sfr_bytes          = UINT32_C(0x00002000);
        spec.tables_bytes       = GIVP_SMMU_DEC_TABLES_BYTES;
        spec.extra_regions      = extras;
        spec.extra_region_count = 8u;
        rc = givp_smmu_build_tables(&spec, dec_tables);
        l2_bin = (GIVP_SMMU_HFI_DEC_BIN_IOVA >> 21u) - (GIVP_SMMU_HFI_QTBL_IOVA >> 21u);
        l3_bin = (GIVP_SMMU_HFI_DEC_BIN_IOVA >> 12u) & UINT32_C(0x1ff);
        l2_raw = (GIVP_SMMU_HFI_DEC_RAW_BASE_IOVA >> 21u) - (GIVP_SMMU_HFI_QTBL_IOVA >> 21u);
        l3_raw = (GIVP_SMMU_HFI_DEC_RAW_BASE_IOVA >> 12u) & UINT32_C(0x1ff);
        CHECK(rc == GIVP_SMMU_OK
              && (dec_tables[(2u + l2_bin) * 512u + l3_bin] & UINT64_C(0x000fffffffff000)) == extras[5].pa
              && (dec_tables[(2u + l2_raw) * 512u + l3_raw] & UINT64_C(0x000fffffffff000)) == extras[7].pa,
              "SMMU multi-L3 64KiB tables map full decode IOVA layout");

        extras[0].iova = UINT32_C(0x25880000);
        CHECK(givp_smmu_build_tables(&spec, dec_tables) == GIVP_SMMU_ERR_ARG,
              "SMMU rejects extra region overlapping firmware uc_region");
        extras[0].iova = GIVP_SMMU_HFI_DEC_BS_IOVA;
        extras[1].iova = GIVP_SMMU_HFI_DEC_BS_IOVA;
        CHECK(givp_smmu_build_tables(&spec, dec_tables) == GIVP_SMMU_ERR_ARG,
              "SMMU rejects overlapping extra region IOVAs");
        extras[1].iova = GIVP_SMMU_HFI_DEC_PERSIST_IOVA;
        extras[1].pa = extras[0].pa;
        CHECK(givp_smmu_build_tables(&spec, dec_tables) == GIVP_SMMU_ERR_ARG,
              "SMMU rejects overlapping extra region PAs");
        extras[1].pa = UINT64_C(0x101100000);
        extras[7].iova = UINT32_C(0x27400000);
        CHECK(givp_smmu_build_tables(&spec, dec_tables) == GIVP_SMMU_ERR_ARG,
              "SMMU rejects extra region outside 28 MiB L3 window");
    }

    /* 5. Full Iris 3.3 happy-path decode: internal buffers -> PSC -> out_cfg -> START(RAW) -> DPB+RAW -> DRAIN -> BUF_DONE(RAW) + NV12 CRC. */
    {
        static uint8_t raw_mock_buf[147456];
        setup_sys_ready_state(&hw, &ops, &ring, qtbl_mem, sfr_mem, &st);
        hw.inject_dec_mode = 1;
        hw.dec_raw_mock_va = raw_mock_buf;
        hw.dec_raw_mock_bytes = (uint32_t)sizeof(raw_mock_buf);
        givp_memzero(raw_mock_buf, sizeof(raw_mock_buf));
        givp_memzero(&cfg, sizeof(cfg));
        givp_memzero(&lcap, sizeof(lcap));
        cfg.input_iova       = (uint64_t)GIVP_SMMU_HFI_DEC_BS_IOVA;
        cfg.persist_iova     = (uint64_t)GIVP_SMMU_HFI_DEC_PERSIST_IOVA;
        cfg.bin_iova         = (uint64_t)GIVP_SMMU_HFI_DEC_BIN_IOVA;
        cfg.comv_iova        = (uint64_t)GIVP_SMMU_HFI_DEC_COMV_IOVA;
        cfg.non_comv_iova    = (uint64_t)GIVP_SMMU_HFI_DEC_NONCOMV_IOVA;
        cfg.line_iova        = (uint64_t)GIVP_SMMU_HFI_DEC_LINE_IOVA;
        cfg.dpb_base_iova    = (uint64_t)GIVP_SMMU_HFI_DEC_DPB_BASE_IOVA;
        cfg.raw_base_iova    = (uint64_t)GIVP_SMMU_HFI_DEC_RAW_BASE_IOVA;
        cfg.session_id       = 1u;
        cfg.width            = 320u;
        cfg.height           = 240u;
        cfg.color_format     = GIVP_HFI_COLOR_FMT_NV12;
        cfg.input_buf_bytes  = GIVP_HFI_DEC_BITSTREAM_BYTES;
        cfg.input_data_bytes = GIVP_HFI_DEC_H264_IDR_320X240_BYTES;
        cfg.persist_bytes    = givp_hfi_h264_persist_bytes();
        cfg.bin_bytes        = givp_hfi_h264_bin_bytes(320u, 240u, 4u);
        cfg.comv_bytes       = givp_hfi_h264_comv_bytes(320u, 240u, 4u);
        cfg.comv_count       = 4u;
        cfg.non_comv_bytes   = givp_hfi_h264_non_comv_bytes(320u, 240u, 4u);
        cfg.line_bytes       = givp_hfi_h264_line_bytes(320u, 240u, 1u, 4u);
        cfg.dpb_stride_bytes = givp_hfi_dpb_qc08c_bytes(320u, 240u);
        cfg.dpb_pool_count   = 8u;
        cfg.raw_stride_bytes = givp_hfi_raw_nv12_bytes(320u, 240u);
        cfg.raw_pool_count   = 8u;
        cfg.open_polls       = 20u;
        cfg.start_polls      = 20u;
        cfg.dec_polls        = 40u;
        cfg.output_polls     = 40u;
        cfg.stop_polls       = 20u;
        cfg.close_polls      = 20u;
        rc = givp_hfi_decode_h264_probe(&ops, &ring, &st, &cfg, 1u, test_dec_log_cb, &lcap, &res);
        if (rc == GIVP_OK && res.out_buf_done > 0u) {
            givp_nv12_compute_stats(raw_mock_buf, cfg.raw_stride_bytes, 320u, 240u, 384u, &res);
        }
        CHECK(rc == GIVP_OK
              && res.open_acked == 1u && res.start_acked == 1u
              && res.out_started == 1u && res.out_stop_acked == 1u
              && res.stop_acked == 1u && res.close_acked == 1u
              && res.sub_psc_rc == 0u && res.sub_prop_rc == 0u
              && res.out_sub_psc_rc == 0u && res.out_sub_prop_rc == 0u
              && res.seq_chg == 1u && res.in_buf_done == 1u && res.out_buf_done == 1u
              && res.out_buf_done_bytes == 147456u
              && res.psc_res == UINT32_C(0x014000f0) && res.psc_min_out == 4u
              && res.psc_profile == 66u && res.psc_level == 30u
              && res.psc_coded_frames == 1u && res.psc_poc == 2u
              && res.psc_last == 1u && res.drain_last == 1u && res.drained == 1u
              && hw.dec_comv_count_seen == 4u
              && hw.dec_out_opb_seen == 1u && hw.dec_out_fmt_seen == GIVP_HFI_COLOR_FMT_NV12
              && hw.dec_out_stride_y == 384u && hw.dec_out_scanline_y == 256u
              && hw.dec_out_stride_uv == 384u && hw.dec_out_scanline_uv == 128u
              && hw.dec_psc_echo_count == 9u
              && hw.dec_resume_seen == 2u && hw.dec_drain_seen == 1u
              && hw.dec_start_count == 2u
              && hw.dec_start_ports[0] == GIVP_HFI_PORT_BITSTREAM
              && hw.dec_start_ports[1] == GIVP_HFI_PORT_RAW
              && hw.dec_stop_count == 2u
              && hw.dec_stop_ports[0] == GIVP_HFI_PORT_RAW
              && hw.dec_stop_ports[1] == GIVP_HFI_PORT_BITSTREAM
              && hw.dec_buf_count == 14u
              && hw.dec_buf_types[0] == GIVP_HFI_BUF_PERSIST && hw.dec_buf_ports[0] == GIVP_HFI_PORT_NONE
              && hw.dec_buf_types[1] == GIVP_HFI_BUF_BIN && hw.dec_buf_ports[1] == GIVP_HFI_PORT_BITSTREAM
              && hw.dec_buf_types[2] == GIVP_HFI_BUF_COMV && hw.dec_buf_ports[2] == GIVP_HFI_PORT_BITSTREAM
              && hw.dec_buf_types[3] == GIVP_HFI_BUF_NON_COMV && hw.dec_buf_ports[3] == GIVP_HFI_PORT_BITSTREAM
              && hw.dec_buf_types[4] == GIVP_HFI_BUF_LINE && hw.dec_buf_ports[4] == GIVP_HFI_PORT_BITSTREAM
              && hw.dec_buf_types[5] == GIVP_HFI_BUF_BITSTREAM && hw.dec_buf_ports[5] == GIVP_HFI_PORT_BITSTREAM
              && hw.dec_buf_types[6] == GIVP_HFI_BUF_DPB && hw.dec_buf_ports[6] == GIVP_HFI_PORT_RAW
              && hw.dec_buf_types[10] == GIVP_HFI_BUF_RAW && hw.dec_buf_ports[10] == GIVP_HFI_PORT_RAW
              && hw.dec_last_buf_size == 4096u
              && hw.dec_last_buf_data_size == 275u
              && hw.dec_last_buf_flags == GIVP_HFI_BUF_HOST_FLAG_CB_NSEC
              && res.nv12_crc32 != 0u && res.nv12_fnv1a != 0u
              && res.nv12_nonzero == (320u * 240u + (147456u - 384u * 256u))
              && res.y_min == 16u && res.y_max == 143u && res.y_samples[0] == 16u
              && res.resp_n >= 16u && lcap.pkt_lines >= 16u,
              "full Iris 3.3 320x240 H.264 IDR->NV12 decode + CRC + teardown succeeds");

        fbuf[0] = '\0';
        n = (uint32_t)giulia_iris_vpu_format_decode_result(&res, fbuf, sizeof(fbuf));
        CHECK(n > 0u && strstr(fbuf, "GIULIA IRIS DEC: sid=0x1 start=0/0 buf=0 ") != NULL
              && strstr(fbuf, "seq_chg=1 buf_done=2 in=1 out=1/147456") != NULL
              && strstr(fbuf, "psc=0x14000f0/min=4/prof=66/lvl=30") != NULL
              && strstr(fbuf, " crc=0x") != NULL
              && strstr(fbuf, " fnv=0x") != NULL
              && strstr(fbuf, " nz=") != NULL
              && strstr(fbuf, " y=16/") != NULL
              && strstr(fbuf, " ys=1011121314151617") != NULL,
              "GIULIA IRIS DEC formatter emits NV12 CRC/FNV/stats");
    }

    /* 6. Wave 20 regression: FW HFI_ERR_BUFFER_NOT_SET (0x4000006) on START(BITSTREAM) tears down cleanly. */
    setup_sys_ready_state(&hw, &ops, &ring, qtbl_mem, sfr_mem, &st);
    hw.inject_dec_mode = 2;
    rc = givp_hfi_decode_h264_probe(&ops, &ring, &st, &cfg, 1u, NULL, NULL, &res);
    CHECK(rc == GIVP_ERR_HFI_SESS_FW_ERR
          && res.fw_err_code == GIVP_HFI_ERR_BUFFER_NOT_SET
          && res.open_acked == 1u && res.start_acked == 0u
          && res.out_started == 0u && res.close_acked == 1u && res.teardown_ran == 1u
          && hw.teardown_seq_count == 3u
          && hw.teardown_seq[0] == GIVP_HFI_CMD_CLOSE
          && hw.teardown_seq[1] == GIVP_HFI_CMD_POWER_COLLAPSE
          && hw.teardown_seq[2] == GIVP_PAS_CMD_SHUTDOWN,
          "0x4000006 BUFFER_NOT_SET on START(BITSTREAM) runs clean CLOSE->PC_PREP->SHUTDOWN");

    /* 6b. FW HFI_ERR_BUFFER_NOT_SET on input buffer still tears down cleanly. */
    setup_sys_ready_state(&hw, &ops, &ring, qtbl_mem, sfr_mem, &st);
    hw.inject_dec_mode = 4;
    rc = givp_hfi_decode_h264_probe(&ops, &ring, &st, &cfg, 1u, NULL, NULL, &res);
    CHECK(rc == GIVP_ERR_HFI_SESS_FW_ERR
          && res.fw_err_code == GIVP_HFI_ERR_BUFFER_NOT_SET
          && res.stop_acked == 1u && res.close_acked == 1u && res.teardown_ran == 1u
          && hw.teardown_seq_count == 4u
          && hw.teardown_seq[0] == GIVP_HFI_CMD_STOP
          && hw.teardown_seq[1] == GIVP_HFI_CMD_CLOSE
          && hw.teardown_seq[2] == GIVP_HFI_CMD_POWER_COLLAPSE
          && hw.teardown_seq[3] == GIVP_PAS_CMD_SHUTDOWN,
          "BUFFER_NOT_SET FW error on input buffer runs clean STOP->CLOSE->PC_PREP->SHUTDOWN");

    /* 7. START timeout skips STOP and still executes CLOSE -> PC_PREP -> SHUTDOWN. */
    setup_sys_ready_state(&hw, &ops, &ring, qtbl_mem, sfr_mem, &st);
    hw.inject_dec_mode = 3;
    cfg.start_polls = 4u;
    rc = givp_hfi_decode_h264_probe(&ops, &ring, &st, &cfg, 1u, NULL, NULL, &res);
    CHECK(rc == GIVP_ERR_HFI_SESS_TMO
          && res.open_acked == 1u && res.start_acked == 0u && res.close_acked == 1u
          && hw.teardown_seq_count == 3u
          && hw.teardown_seq[0] == GIVP_HFI_CMD_CLOSE
          && hw.teardown_seq[1] == GIVP_HFI_CMD_POWER_COLLAPSE
          && hw.teardown_seq[2] == GIVP_PAS_CMD_SHUTDOWN,
          "START timeout skips STOP and executes CLOSE->PC_PREP->SHUTDOWN");

    /* 8. SUBSCRIBE_MODE FW error is recorded without blocking START/BUFFER. */
    setup_sys_ready_state(&hw, &ops, &ring, qtbl_mem, sfr_mem, &st);
    hw.inject_dec_mode = 1;
    hw.inject_dec_sub_err = 1;
    cfg.start_polls = 20u;
    rc = givp_hfi_decode_h264_probe(&ops, &ring, &st, &cfg, 1u, NULL, NULL, &res);
    CHECK(rc == GIVP_OK
          && res.sub_psc_rc == (uint32_t)GIVP_ERR_HFI_SESS_FW_ERR
          && res.sub_prop_rc == (uint32_t)GIVP_ERR_HFI_SESS_FW_ERR
          && res.start_acked == 1u && res.seq_chg == 1u && res.buf_done == 1u,
          "SUBSCRIBE_MODE error is recorded without aborting START/BUFFER");
}

int main(int argc, char **argv)
{
    test_abi_wire_sizes();
    test_pack_validation_and_tamper();
    test_full_cold_boot_and_pc_prep();
    test_rollback_and_quarantine_paths();
    test_high_pa_and_phased_pas_fallback();
    test_apps_smmu_sid1940_lpae_and_restore();
    test_iris33_mvs0_lpi_quiesce();
    test_iris33_presets_controller_quiesce_and_diag();
    test_hfi_gen2_h264_session_lifecycle();
    test_hfi_gen2_h264_decode_probe();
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
