#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../ios16/gpu/giulia_gpu_g3_probe.h"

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

static size_t build_sm8650_cmd_db(uint8_t *buf, size_t cap, int with_gmxc, int drop_cn0)
{
    const size_t total = GG_CMD_DB_HEADER_BYTES + 0x1a0u;
    static const uint16_t gfx_lvls[14] = {
        0u, 0x34u, 0x38u, 0x3cu, 0x40u, 0x50u, 0x80u,
        0x90u, 0xc0u, 0xe0u, 0x100u, 0x140u, 0x180u, 0x1a0u
    };
    static const uint16_t mx_lvls[8] = {
        0u, 0x40u, 0x80u, 0xc0u, 0x100u, 0x140u, 0x180u, 0x1a0u
    };
    static const uint16_t cx_lvls[5] = {
        0u, 0x40u, 0x80u, 0x100u, 0x140u
    };
    static const uint16_t gmxc_lvls[6] = {
        0u, 0x40u, 0x80u, 0x100u, 0x140u, 0x180u
    };
    const unsigned arc_cnt = with_gmxc ? 4u : 3u;
    const unsigned bcm_cnt = drop_cn0 ? 3u : 4u;
    uint8_t *rh0, *rh1, *data;
    unsigned i;

    assert(cap >= total);
    memset(buf, 0, cap);
    put_le32(buf + 0u, GG_CMD_DB_VERSION);
    put_le32(buf + 4u, GG_CMD_DB_MAGIC);

    rh0 = buf + 8u;
    put_le16(rh0 + 0u, GG_CMD_DB_HW_ARC);
    put_le16(rh0 + 2u, 0x000u);
    put_le16(rh0 + 4u, 0x080u);
    put_le16(rh0 + 6u, (uint16_t)arc_cnt);
    put_le16(rh0 + 8u, 0x0100u);

    rh1 = buf + 8u + GG_CMD_DB_RSC_HDR_BYTES;
    put_le16(rh1 + 0u, GG_CMD_DB_HW_BCM);
    put_le16(rh1 + 2u, 0x100u);
    put_le16(rh1 + 4u, 0x180u);
    put_le16(rh1 + 6u, (uint16_t)bcm_cnt);
    put_le16(rh1 + 8u, 0x0100u);

    data = buf + GG_CMD_DB_HEADER_BYTES;
    {
        const char *names[4] = { "gfx.lvl", "mx.lvl", "cx.lvl", "gmxc.lvl" };
        const uint32_t addrs[4] = { 0x30050u, 0x30010u, 0x30000u, 0x30060u };
        const uint16_t *tables[4] = { gfx_lvls, mx_lvls, cx_lvls, gmxc_lvls };
        const unsigned counts[4] = { 14u, 8u, 5u, 6u };
        for (i = 0u; i < arc_cnt; ++i) {
            uint8_t *ent = data + (size_t)i * GG_CMD_DB_ENTRY_BYTES;
            uint8_t *aux = data + 0x080u + (size_t)i * 32u;
            unsigned k;
            memcpy(ent, names[i], strlen(names[i]));
            put_le32(ent + 16u, addrs[i]);
            put_le16(ent + 20u, 32u);
            put_le16(ent + 22u, (uint16_t)(i * 32u));
            for (k = 0u; k < counts[i]; ++k)
                put_le16(aux + (size_t)k * 2u, tables[i][k]);
        }
    }
    {
        const char *names[4] = { "SH0", "MC0", "ACV", "CN0" };
        const uint32_t addrs[4] = { 0x50000u, 0x50004u, 0x50098u, 0x5005cu };
        const uint32_t units[4] = { 1000000u, 1000000u, 1u, 1000000u };
        const uint16_t widths[4] = { 16u, 4u, 1u, 4u };
        const uint8_t vcds[4] = { 0u, 1u, 2u, 3u };
        for (i = 0u; i < bcm_cnt; ++i) {
            uint8_t *ent = data + 0x100u + (size_t)i * GG_CMD_DB_ENTRY_BYTES;
            uint8_t *aux = data + 0x180u + (size_t)i * 8u;
            memcpy(ent, names[i], strlen(names[i]));
            put_le32(ent + 16u, addrs[i]);
            put_le16(ent + 20u, 8u);
            put_le16(ent + 22u, (uint16_t)(i * 8u));
            put_le32(aux + 0u, units[i]);
            put_le16(aux + 4u, widths[i]);
            aux[6] = vcds[i];
            aux[7] = 0u;
        }
    }
    return cap;
}

static void test_cmd_db_audit(void)
{
    uint8_t *img = (uint8_t *)malloc(GG_CMD_DB_MAX_BYTES);
    struct gg_g3_cmddb_audit audit;
    struct ggl_hfi_msg_perf_table perf;
    struct ggl_hfi_msg_bw_table bw;

    assert(img != NULL);

    /* Full 128 KiB SM8650 cmd-db with gmxc.lvl */
    build_sm8650_cmd_db(img, GG_CMD_DB_MAX_BYTES, 1, 0);
    assert(gg_g3_audit_cmd_db(img, GG_CMD_DB_MAX_BYTES, &audit, &perf, &bw) == GG_CMD_DB_OK);
    assert(audit.ok == 1u && audit.tables_valid == 1u);
    assert(audit.validate_rc == GG_CMD_DB_OK && audit.version == 1u && audit.magic == GG_CMD_DB_MAGIC);
    assert(audit.gfx_rc == GG_CMD_DB_OK && audit.gfx.addr == 0x30050u && audit.gfx.count == 14u);
    assert(audit.mx_rc == GG_CMD_DB_OK && audit.mx.addr == 0x30010u);
    assert(audit.cx_rc == GG_CMD_DB_OK && audit.cx.addr == 0x30000u);
    assert(audit.gmxc_rc == GG_CMD_DB_OK && audit.gmxc.addr == 0x30060u && audit.gx_uses_gmxc == 1u);
    assert(audit.sh0.addr == 0x50000u && audit.mc0.addr == 0x50004u &&
           audit.acv.addr == 0x50098u && audit.cn0.addr == 0x5005cu);
    assert(audit.perf_rc == GGL_HFI_OK && audit.perf_hdr_rc == GGL_HFI_OK);
    assert(audit.bw_rc == GGL_HFI_OK && audit.bw_hdr_rc == GGL_HFI_OK);
    assert(audit.num_gpu_levels == 13u && audit.num_gmu_levels == 3u);
    assert(audit.gx_vote_min == 0x00340101u && audit.gx_vote_max == 0x0180050cu);
    assert(audit.cx_vote_260 == 0x00400101u && audit.cx_vote_625 == 0x00800202u);
    assert(audit.bw_level_num == 10u && audit.ddr_cmds_num == 3u && audit.cnoc_cmds_num == 1u);
    assert(audit.ddr_wait_bitmask == 0x7u && audit.cnoc_wait_bitmask == 0x1u);

    /* Without optional gmxc.lvl -> falls back cleanly to mx.lvl and still passes */
    build_sm8650_cmd_db(img, GG_CMD_DB_MAX_BYTES, 0, 0);
    assert(gg_g3_audit_cmd_db(img, GG_CMD_DB_MAX_BYTES, &audit, &perf, &bw) == GG_CMD_DB_OK);
    assert(audit.ok == 1u && audit.tables_valid == 1u && audit.gx_uses_gmxc == 0u);
    assert(audit.gmxc_rc == GG_CMD_DB_ERR_NOT_FOUND);
    assert(audit.gx_vote_max == 0x0180060cu);

    /* Missing mandatory CN0 BCM -> fails closed while still reporting parsed ARC/other BCMs */
    build_sm8650_cmd_db(img, GG_CMD_DB_MAX_BYTES, 1, 1);
    assert(gg_g3_audit_cmd_db(img, GG_CMD_DB_MAX_BYTES, &audit, &perf, &bw) == GG_CMD_DB_ERR_CORRUPT);
    assert(audit.ok == 0u && audit.tables_valid == 0u);
    assert(audit.cn0_rc == GG_CMD_DB_ERR_NOT_FOUND && audit.bw_rc == GGL_HFI_CMD_DB_ERROR);
    assert(audit.perf_rc == GGL_HFI_OK && audit.sh0_rc == GG_CMD_DB_OK);

    /* Corrupt magic -> fails immediately and captures raw version/magic for diagnostics */
    build_sm8650_cmd_db(img, GG_CMD_DB_MAX_BYTES, 1, 0);
    put_le32(img + 4u, 0xdeadbeefu);
    assert(gg_g3_audit_cmd_db(img, GG_CMD_DB_MAX_BYTES, &audit, &perf, &bw) == GG_CMD_DB_ERR_MAGIC);
    assert(audit.ok == 0u && audit.version == 1u && audit.magic == 0xdeadbeefu);

    /* Null arguments fail closed */
    assert(gg_g3_audit_cmd_db(NULL, GG_CMD_DB_MAX_BYTES, &audit, &perf, &bw) == GG_CMD_DB_ERR_ARG);
    assert(gg_g3_audit_cmd_db(img, GG_CMD_DB_MAX_BYTES, NULL, &perf, &bw) == GG_CMD_DB_ERR_ARG);
    assert(gg_g3_audit_cmd_db(img, GG_CMD_DB_MAX_BYTES, &audit, NULL, &bw) == GG_CMD_DB_ERR_ARG);
    assert(gg_g3_audit_cmd_db(img, GG_CMD_DB_MAX_BYTES, &audit, &perf, NULL) == GG_CMD_DB_ERR_ARG);

    free(img);
}

struct mock_hw {
    uint32_t gcc_cfg;
    uint32_t cx_gdsc;
    uint32_t cx_hw;
    uint32_t gx_gdsc;
    uint32_t pll1_mode;
    uint32_t gmu_rcg_cmd;
    uint32_t gmu_rcg_cfg;
    uint32_t gmu_cbcr;
    uint32_t hub_cbcr;
    uint32_t hub_rcg_cmd;
    uint32_t hub_rcg_cfg;
    uint32_t smmu_clk;
    uint32_t smmu_scr0;
    uint32_t smmu_id0;
    uint32_t smmu_id1;
    uint32_t smmu_id2;
    uint32_t smmu_gfsr;
    uint32_t cm3_sysreset;
    uint32_t fw_init_result;
    uint32_t gx_pwr_clk_status;
    uint32_t hfi_ctrl_status;
    uint64_t aon_counter;
    uint64_t aon_tick_per_ms;
    int      rollover_mid_read;
    unsigned aon_hi_reads;
    unsigned reads_by_win[GG_G3_WINDOWS];
    unsigned delay_calls;
    unsigned last_delay_us;
    int      fail_delay;
    unsigned fail_win;
    uint32_t fail_off;
    int      fail_err;
};

static struct mock_hw make_ready_hw(void)
{
    struct mock_hw hw;
    memset(&hw, 0, sizeof(hw));
    hw.gcc_cfg           = 0x80000003u;
    hw.cx_gdsc           = 0xf822f800u;
    hw.cx_hw             = 0x80000202u;
    hw.gx_gdsc           = 0x00000001u;
    hw.pll1_mode         = 0xc0000007u;
    hw.gmu_rcg_cmd       = 0x00000000u;
    hw.gmu_rcg_cfg       = 0x00000303u; /* PLL1/2 = 625 MHz (gpucc-pineapple.c) */
    hw.gmu_cbcr          = 0x00002001u;
    hw.hub_cbcr          = 0x00000000u; /* Ace 5 AON hub CBCR reads 0 */
    hw.hub_rcg_cmd       = 0x00000000u;
    hw.hub_rcg_cfg       = 0x00000605u; /* 200 MHz */
    hw.smmu_clk          = 0x00000001u;
    hw.smmu_scr0         = 0x00200000u;
    hw.smmu_id0          = 0x4c017e18u;
    hw.smmu_id1          = 0x40000016u;
    hw.smmu_id2          = 0x00005511u;
    hw.smmu_gfsr         = 0x00000000u;
    hw.cm3_sysreset      = 0x00000001u;
    hw.fw_init_result    = 0x00000000u;
    hw.gx_pwr_clk_status = 0x00000003u;
    hw.hfi_ctrl_status   = 0x00000000u;
    hw.aon_counter       = 0x0000000100001000ULL;
    hw.aon_tick_per_ms   = 19200ULL;
    hw.fail_win          = 99u;
    return hw;
}

static int mock_read(void *cookie, unsigned window, uint32_t offset, uint32_t *out)
{
    struct mock_hw *hw = (struct mock_hw *)cookie;
    assert(window < GG_G3_WINDOWS);
    hw->reads_by_win[window]++;
    if (window == hw->fail_win && offset == hw->fail_off)
        return hw->fail_err;

    if (window == GG_G3_WIN_GCC) {
        assert(offset == GG_G3_OFF_GCC_CFG);
        *out = hw->gcc_cfg;
        return 0;
    }
    if (window == GG_G3_WIN_GPUCC) {
        switch (offset) {
        case GG_G3_OFF_GPUCC_CX_GDSC:     *out = hw->cx_gdsc; return 0;
        case GG_G3_OFF_GPUCC_CX_HW:       *out = hw->cx_hw; return 0;
        case GG_G3_OFF_GPUCC_GX_GDSC:     *out = hw->gx_gdsc; return 0;
        case GG_G3_OFF_GPUCC_PLL1_MODE:   *out = hw->pll1_mode; return 0;
        case GG_G3_OFF_GPUCC_GMU_RCG_CMD: *out = hw->gmu_rcg_cmd; return 0;
        case GG_G3_OFF_GPUCC_GMU_RCG_CFG: *out = hw->gmu_rcg_cfg; return 0;
        case GG_G3_OFF_GPUCC_GMU_CBCR:    *out = hw->gmu_cbcr; return 0;
        case GG_G3_OFF_GPUCC_HUB_CBCR:    *out = hw->hub_cbcr; return 0;
        case GG_G3_OFF_GPUCC_HUB_RCG_CMD: *out = hw->hub_rcg_cmd; return 0;
        case GG_G3_OFF_GPUCC_HUB_RCG_CFG: *out = hw->hub_rcg_cfg; return 0;
        case GG_G3_OFF_GPUCC_SMMU_CLK:    *out = hw->smmu_clk; return 0;
        default: assert(0 && "unexpected GPUCC offset");
        }
    }
    if (window == GG_G3_WIN_SMMU) {
        switch (offset) {
        case GG_G3_OFF_SMMU_SCR0: *out = hw->smmu_scr0; return 0;
        case GG_G3_OFF_SMMU_ID0:  *out = hw->smmu_id0; return 0;
        case GG_G3_OFF_SMMU_ID1:  *out = hw->smmu_id1; return 0;
        case GG_G3_OFF_SMMU_ID2:  *out = hw->smmu_id2; return 0;
        case GG_G3_OFF_SMMU_GFSR: *out = hw->smmu_gfsr; return 0;
        default: assert(0 && "unexpected SMMU offset");
        }
    }
    if (window == GG_G3_WIN_GMU) {
        switch (offset) {
        case GG_G3_OFF_GMU_SYSRESET:   *out = hw->cm3_sysreset; return 0;
        case GG_G3_OFF_GMU_FW_INIT:    *out = hw->fw_init_result; return 0;
        case GG_G3_OFF_GMU_GX_PWR_CLK: *out = hw->gx_pwr_clk_status; return 0;
        case GG_G3_OFF_GMU_HFI_STATUS: *out = hw->hfi_ctrl_status; return 0;
        case GG_G3_OFF_GMU_AON_HI:
            hw->aon_hi_reads++;
            if (hw->rollover_mid_read && hw->aon_hi_reads == 2u) {
                /* Simulate a 32-bit low-word rollover between hi1 and hi2 */
                hw->aon_counter += 2ULL;
            }
            *out = (uint32_t)(hw->aon_counter >> 32);
            return 0;
        case GG_G3_OFF_GMU_AON_LO:
            *out = (uint32_t)(hw->aon_counter & 0xffffffffu);
            return 0;
        default: assert(0 && "unexpected GMU offset");
        }
    }
    return 1;
}

static int mock_delay(void *cookie, unsigned us)
{
    struct mock_hw *hw = (struct mock_hw *)cookie;
    hw->delay_calls++;
    hw->last_delay_us = us;
    if (hw->fail_delay)
        return hw->fail_delay;
    hw->aon_counter += hw->aon_tick_per_ms;
    return 0;
}

static void test_gmu_probe(void)
{
    struct mock_hw hw;
    struct gg_g3_probe_io io;
    struct gg_g3_probe_report r;

    /* 1. Happy path: all 4 windows probed, 19.2 MHz counter ticks 19200 in 1 ms */
    hw = make_ready_hw();
    io.cookie = &hw;
    io.read = mock_read;
    io.delay_us = mock_delay;
    gg_g3_gmu_probe(&io, &r);
    assert(r.stage == GG_G3_STAGE_PROBED);
    assert(r.valid_fields == GG_G3_F_ALL_MASK);
    assert(r.smmu_id_ok == 1u && r.reset_held == 1u && r.gmu_rcg_625 == 1u);
    assert(r.gx_pwr_on == 0u && r.aon_ticking == 1u && r.aon_delta == 19200ULL);
    assert(hw.delay_calls == 1u && hw.last_delay_us == 1000u);
    assert(strcmp(gg_g3_stage_name(r.stage), "probed") == 0);

    /* 2. Mid-read 32-bit low-word rollover across 0xffffffff -> 0x00000001 */
    hw = make_ready_hw();
    hw.aon_counter = 0x00000001ffffffffULL;
    hw.rollover_mid_read = 1;
    gg_g3_gmu_probe(&io, &r);
    assert(r.stage == GG_G3_STAGE_PROBED);
    assert(r.aon_before == 0x0000000200000001ULL);
    assert(r.aon_after == 0x0000000200000001ULL + 19200ULL);
    assert(r.aon_delta == 19200ULL && r.aon_ticking == 1u);

    /* 3. Deferred ClockDxe GMU RCG (CXO = 0x0) + stopped counter -> still probes cleanly */
    hw = make_ready_hw();
    hw.gmu_rcg_cfg = 0x0u;
    hw.aon_tick_per_ms = 0ULL;
    gg_g3_gmu_probe(&io, &r);
    assert(r.stage == GG_G3_STAGE_PROBED);
    assert(r.gmu_rcg_625 == 0u && r.aon_ticking == 0u && r.aon_delta == 0ULL);

    /* 4. CFG gate off -> stops before touching GPUCC, SMMU, or GMU */
    hw = make_ready_hw();
    hw.gcc_cfg = 0x80000000u;
    gg_g3_gmu_probe(&io, &r);
    assert(r.stage == GG_G3_STAGE_CFG_OFF && r.compared == 1u);
    assert(r.window == GG_G3_WIN_GCC && r.offset == GG_G3_OFF_GCC_CFG);
    assert(hw.reads_by_win[GG_G3_WIN_GPUCC] == 0u);
    assert(hw.reads_by_win[GG_G3_WIN_SMMU] == 0u);
    assert(hw.reads_by_win[GG_G3_WIN_GMU] == 0u);
    assert(hw.delay_calls == 0u);

    /* 5. CX collapsed -> stops before reading GX_GDSC, RCGs, SMMU, or GMU */
    hw = make_ready_hw();
    hw.cx_gdsc = 0x00000001u;
    gg_g3_gmu_probe(&io, &r);
    assert(r.stage == GG_G3_STAGE_CX_OFF && r.compared == 1u);
    assert(hw.reads_by_win[GG_G3_WIN_SMMU] == 0u && hw.reads_by_win[GG_G3_WIN_GMU] == 0u);

    /* 6. SMMU vote clock off -> stops before touching SMMU or GMU windows */
    hw = make_ready_hw();
    hw.smmu_clk = 0x80000000u;
    gg_g3_gmu_probe(&io, &r);
    assert(r.stage == GG_G3_STAGE_CLOCK_OFF && r.compared == 1u);
    assert(r.window == GG_G3_WIN_GPUCC && r.offset == GG_G3_OFF_GPUCC_SMMU_CLK);
    assert(hw.reads_by_win[GG_G3_WIN_SMMU] == 0u && hw.reads_by_win[GG_G3_WIN_GMU] == 0u);

    /* 7. Dead-bus 0xffffffff on GMU CM3_FW_INIT_RESULT -> IO_ERROR */
    hw = make_ready_hw();
    hw.fw_init_result = 0xffffffffu;
    gg_g3_gmu_probe(&io, &r);
    assert(r.stage == GG_G3_STAGE_IO_ERROR && r.observed == 0xffffffffu);
    assert(r.window == GG_G3_WIN_GMU && r.offset == GG_G3_OFF_GMU_FW_INIT);

    /* 8. Dead-bus 0xffffffffffffffff on AON counter -> IO_ERROR */
    hw = make_ready_hw();
    hw.aon_counter = UINT64_MAX;
    gg_g3_gmu_probe(&io, &r);
    assert(r.stage == GG_G3_STAGE_IO_ERROR && r.observed == 0xffffffffu);

    /* 9. Delay callback failure -> IO_ERROR */
    hw = make_ready_hw();
    hw.fail_delay = 5;
    gg_g3_gmu_probe(&io, &r);
    assert(r.stage == GG_G3_STAGE_IO_ERROR && r.io_error == 5);

    /* 10. Window read error -> IO_ERROR */
    hw = make_ready_hw();
    hw.fail_win = GG_G3_WIN_SMMU;
    hw.fail_off = GG_G3_OFF_SMMU_ID0;
    hw.fail_err = 3;
    gg_g3_gmu_probe(&io, &r);
    assert(r.stage == GG_G3_STAGE_IO_ERROR && r.io_error == 3);
    assert(hw.reads_by_win[GG_G3_WIN_GMU] == 0u);

    /* 11. Null io -> IO_ERROR */
    gg_g3_gmu_probe(NULL, &r);
    assert(r.stage == GG_G3_STAGE_IO_ERROR && r.io_error == -1);
    assert(gg_g3_window_base(GG_G3_WIN_GMU) == 0x03d7c000u);
    assert(gg_g3_window_base(99u) == 0u);
    assert(strcmp(gg_g3_stage_name(99u), "invalid") == 0);
}

int main(void)
{
    test_cmd_db_audit();
    test_gmu_probe();
    puts("G3 probe & cmd-db audit: ARC/BCM/PERF_TABLE/BW_TABLE + GPUCC/SMMU/GMU 1ms AON rollover & gates passed");
    return 0;
}
