/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host C11/C++14 verification for Ace 5 SIA9177 (0x6c/0x6d) register map,
 * chip-ID/fault/PVDD/volume/boost/soft-mute logic, and clock-gated read-only
 * QUPv3 I2C Hub SE7 (0x0099c000) probe. Zero hardware access.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../ios16/audio/giulia_audio_sia9177.h"

struct mock_mmio {
    uint32_t gcc_s_ahb;
    uint32_t gcc_vote1;
    uint32_t gcc_core;
    uint32_t gcc_s7;
    uint32_t gcc_s7_cmd;
    uint32_t gcc_s7_cfg;
    uint32_t geni_status;
    uint32_t geni_ser_m_clk;
    uint32_t geni_if_disable;
    uint32_t geni_fw_rev;
    uint32_t geni_clk_sel;
    uint32_t geni_dma_mode;
    uint32_t geni_scl_counters;
    uint32_t geni_m_irq;
    uint32_t geni_tx_fifo;
    uint32_t geni_rx_fifo;
    uint32_t geni_ios;
    uint32_t geni_dma_tx_len;
    uint32_t geni_dma_rx_len;
    uint32_t geni_hw_param0;
    uint32_t geni_hw_param1;
    uint32_t geni_dma_debug0;
    uint32_t tlmm_cfg[256];
    uint32_t tlmm_io[256];
    unsigned gcc_reads;
    unsigned i2c4_reads;
    unsigned tlmm_reads;
    unsigned fail_space;
    int fail_active;
};

static int mock_mmio_read32(void *cookie, unsigned space, uint32_t offset, uint32_t *val)
{
    struct mock_mmio *m = (struct mock_mmio *)cookie;
    if (m->fail_active && space == m->fail_space) {
        return -99;
    }
    if (space == GSIA9177_SPACE_GCC) {
        m->gcc_reads++;
        switch (offset) {
        case GSIA9177_GCC_I2C_S_AHB_CBCR:  *val = m->gcc_s_ahb; return 0;
        case GSIA9177_GCC_APCS_VOTE1:      *val = m->gcc_vote1; return 0;
        case GSIA9177_GCC_I2C_CORE_CBCR:   *val = m->gcc_core; return 0;
        case GSIA9177_GCC_I2C_S7_CBCR:     *val = m->gcc_s7; return 0;
        case GSIA9177_GCC_I2C_S7_CMD_RCGR: *val = m->gcc_s7_cmd; return 0;
        case GSIA9177_GCC_I2C_S7_CFG_RCGR: *val = m->gcc_s7_cfg; return 0;
        default: return -1;
        }
    }
    if (space == GSIA9177_SPACE_I2C4) {
        m->i2c4_reads++;
        switch (offset) {
        case GSIA9177_GENI_STATUS:           *val = m->geni_status; return 0;
        case GSIA9177_GENI_SER_M_CLK_CFG:    *val = m->geni_ser_m_clk; return 0;
        case GSIA9177_GENI_IF_DISABLE_RO:    *val = m->geni_if_disable; return 0;
        case GSIA9177_GENI_FW_REV_RO:        *val = m->geni_fw_rev; return 0;
        case GSIA9177_GENI_CLK_SEL:          *val = m->geni_clk_sel; return 0;
        case GSIA9177_GENI_DMA_MODE_EN:      *val = m->geni_dma_mode; return 0;
        case GSIA9177_GENI_I2C_SCL_COUNTERS: *val = m->geni_scl_counters; return 0;
        case GSIA9177_GENI_M_IRQ_STATUS:     *val = m->geni_m_irq; return 0;
        case GSIA9177_GENI_TX_FIFO_STATUS:   *val = m->geni_tx_fifo; return 0;
        case GSIA9177_GENI_RX_FIFO_STATUS:   *val = m->geni_rx_fifo; return 0;
        case GSIA9177_GENI_IOS:              *val = m->geni_ios; return 0;
        case GSIA9177_GENI_DMA_TX_LEN:       *val = m->geni_dma_tx_len; return 0;
        case GSIA9177_GENI_DMA_RX_LEN:       *val = m->geni_dma_rx_len; return 0;
        case GSIA9177_GENI_HW_PARAM_0:       *val = m->geni_hw_param0; return 0;
        case GSIA9177_GENI_HW_PARAM_1:       *val = m->geni_hw_param1; return 0;
        case GSIA9177_GENI_DMA_DEBUG0:       *val = m->geni_dma_debug0; return 0;
        default: return -1;
        }
    }
    if (space == GSIA9177_SPACE_TLMM) {
        m->tlmm_reads++;
        unsigned gpio = offset / GSIA9177_TLMM_STRIDE;
        uint32_t pin_off = offset % GSIA9177_TLMM_STRIDE;
        assert(gpio < 256u);
        if (pin_off == GSIA9177_TLMM_CFG_OFF) {
            *val = m->tlmm_cfg[gpio];
            return 0;
        }
        if (pin_off == GSIA9177_TLMM_IO_OFF) {
            *val = m->tlmm_io[gpio];
            return 0;
        }
    }
    return -1;
}

struct mock_i2c {
    uint16_t regs[2][256];
    unsigned reads;
    unsigned delays;
    unsigned fail_first_n;
    unsigned fail_on_reg;
};

static int mock_i2c_read16(void *cookie, uint8_t addr7, uint8_t reg, uint16_t *val)
{
    struct mock_i2c *m = (struct mock_i2c *)cookie;
    m->reads++;
    if (m->fail_first_n > 0u) {
        m->fail_first_n--;
        return -1;
    }
    if (m->fail_on_reg != 0u && reg == m->fail_on_reg) {
        return -1;
    }
    unsigned ch = addr7 == GSIA9177_ADDR_LEFT ? 0u :
                  addr7 == GSIA9177_ADDR_RIGHT ? 1u : 2u;
    assert(ch < 2u);
    *val = m->regs[ch][reg];
    return 0;
}

static int mock_i2c_delay(void *cookie, uint32_t us)
{
    struct mock_i2c *m = (struct mock_i2c *)cookie;
    assert(us == GSIA9177_I2C_RETRY_US);
    m->delays++;
    return 0;
}

struct mock_mute {
    unsigned seq_calls;
    unsigned fail_first_n;
    unsigned reset_calls;
    unsigned reset_level;
    unsigned delay_calls;
    int fail_reset;
};

static int mock_mute_seq(void *cookie, unsigned ch)
{
    struct mock_mute *m = (struct mock_mute *)cookie;
    assert(ch < GSIA9177_CHANNEL_COUNT);
    m->seq_calls++;
    if (m->fail_first_n > 0u) {
        m->fail_first_n--;
        return -1;
    }
    return 0;
}

static int mock_mute_reset(void *cookie, unsigned ch, unsigned asserted)
{
    struct mock_mute *m = (struct mock_mute *)cookie;
    assert(ch < GSIA9177_CHANNEL_COUNT);
    m->reset_calls++;
    m->reset_level = asserted;
    return m->fail_reset ? -1 : 0;
}

static int mock_mute_delay(void *cookie, uint32_t us)
{
    struct mock_mute *m = (struct mock_mute *)cookie;
    assert(us == GSIA9177_RESET_PULSE_US);
    m->delay_calls++;
    return 0;
}

static void test_topology_and_dump_table(void)
{
    assert(GSIA9177_I2C4_PHYS == 0x0099c000ULL);
    assert(GSIA9177_I2C4_SPI == 471u && GSIA9177_I2C4_INTID == 503u);
    assert(GSIA9177_GCC_I2C_S7_CBCR == 0x170c8u);
    assert(GSIA9177_GCC_I2C_S_AHB_CBCR == 0x23000u);
    assert(GSIA9177_GCC_I2C_CORE_CBCR == 0x23004u);
    const struct gsia9177_channel_info *left = gsia9177_channel_desc(0u);
    const struct gsia9177_channel_info *right = gsia9177_channel_desc(1u);
    assert(left != NULL && right != NULL && gsia9177_channel_desc(2u) == NULL);
    assert(left->i2c_addr == 0x6cu && left->reset_gpio == 173u);
    assert(right->i2c_addr == 0x6du && right->reset_gpio == 178u);
    assert(left->default_mohm == 6000u && left->min_mohm == 5300u);
    assert(right->default_mohm == 6000u && right->min_mohm == 5100u);
    assert(GSIA9177_GPIO_SDA == 78u && GSIA9177_GPIO_SCL == 79u && GSIA9177_GPIO_WCD939X_RST == 107u);

    /* Verify all 57 SIA9177 dump registers are strictly ascending and bounded. */
    uint8_t prev_reg = 0u, cur_reg = 0u;
    for (unsigned i = 0u; i < GSIA9177_DUMP_REG_COUNT; i++) {
        assert(gsia9177_dump_reg_at(i, &cur_reg) == GSIA9177_OK);
        assert(cur_reg <= 0x76u);
        if (i > 0u) {
            assert(cur_reg > prev_reg);
        }
        prev_reg = cur_reg;
    }
    assert(gsia9177_dump_reg_at(GSIA9177_DUMP_REG_COUNT, &cur_reg) == GSIA9177_EINVAL);
}

static void test_chip_id_exhaustive(void)
{
    unsigned valid_count = 0u;
    for (unsigned v = 0u; v <= 0xffffu; v++) {
        uint16_t id = (uint16_t)v;
        unsigned rev = gsia9177_chip_revision(id);
        int ok = gsia9177_chip_id_valid(id);
        assert((rev != 0u) == (ok != 0));
        if (id == 0x5880u) {
            assert(rev == 1u);
            valid_count++;
        } else if (id == 0x5890u || id == 0x5891u) {
            assert(rev == 2u);
            valid_count++;
        } else if (id == 0x58a0u || id == 0x58a1u) {
            assert(rev == 3u);
            valid_count++;
        } else {
            assert(rev == 0u && !ok);
        }
    }
    assert(valid_count == 5u);
}

static void test_faults_pvdd_volume_and_codec(void)
{
    /* Fault decoder */
    assert(gsia9177_decode_faults(0u, 0u) == 0u);
    assert(gsia9177_decode_faults(0xff00u, 0xff00u) == 0u);
    assert(gsia9177_decode_faults(GSIA9177_FAULT_OTPI, 0u) == GSIA9177_FAULT_OTPI);
    assert(gsia9177_decode_faults(GSIA9177_FAULT_PORI, GSIA9177_FAULT_TDMERR) ==
           (GSIA9177_FAULT_PORI | GSIA9177_FAULT_TDMERR));

    /* PVDD OVP limit calculation (OnePlusOSS sipa_regmap.c:674) */
    uint8_t code = 0xffu;
    assert(gsia9177_pvdd_limit_code(3199999u, 0u, 15u, &code) == GSIA9177_EINVAL);
    assert(gsia9177_pvdd_limit_code(5000001u, 0u, 15u, &code) == GSIA9177_EINVAL);
    assert(gsia9177_pvdd_limit_code(4000000u, 10u, 5u, &code) == GSIA9177_EINVAL);
    assert(gsia9177_pvdd_limit_code(4000000u, 0u, 15u, NULL) == GSIA9177_EINVAL);
    assert(gsia9177_pvdd_limit_code(3200000u, 0u, 15u, &code) == GSIA9177_OK && code == 0u);
    assert(gsia9177_pvdd_limit_code(4000000u, 0u, 15u, &code) == GSIA9177_OK && code == 7u);
    assert(gsia9177_pvdd_limit_code(5000000u, 0u, 15u, &code) == GSIA9177_OK && code == 15u);
    assert(gsia9177_pvdd_limit_code(5000000u, 2u, 10u, &code) == GSIA9177_OK && code == 10u);
    assert(gsia9177_pvdd_limit_code(3200000u, 2u, 10u, &code) == GSIA9177_OK && code == 2u);

    /* Volume curve monotonicity & OPLUS boost register lookup */
    uint16_t prev_q15 = 0u;
    int16_t prev_mb = -9600;
    for (unsigned pct = 0u; pct <= 120u; pct++) {
        uint16_t q15 = gsia9177_volume_q15(pct);
        int16_t mb = gsia9177_volume_millibels(pct);
        uint8_t bl = gsia9177_volume_boost_level(pct);
        assert(q15 >= prev_q15 && q15 <= 32768u);
        assert(mb >= prev_mb && mb <= 0);
        assert(bl < GSIA9177_BOOST_LEVELS);
        prev_q15 = q15;
        prev_mb = mb;
    }
    assert(gsia9177_volume_q15(0u) == 0u && gsia9177_volume_millibels(0u) == -9600);
    assert(gsia9177_volume_q15(100u) == 32768u && gsia9177_volume_millibels(100u) == 0);

    uint8_t bval = 0u;
    assert(gsia9177_boost_reg_value(0u, 0u, &bval) == GSIA9177_OK && bval == 0x40u);
    assert(gsia9177_boost_reg_value(0u, 3u, &bval) == GSIA9177_OK && bval == 0x80u);
    assert(gsia9177_boost_reg_value(1u, 3u, &bval) == GSIA9177_OK && bval == 0x40u);
    assert(gsia9177_boost_reg_value(2u, 0u, &bval) == GSIA9177_EINVAL);
    assert(gsia9177_boost_reg_value(0u, 4u, &bval) == GSIA9177_EINVAL);

    /* MSB-first 8-bit reg / 16-bit value I2C framing + init-step validator */
    uint8_t wire[3] = { 0u, 0u, 0u };
    uint16_t decoded = 0u;
    assert(gsia9177_i2c_encode_write(0x06u, 0x58a1u, wire) == GSIA9177_OK);
    assert(wire[0] == 0x06u && wire[1] == 0x58u && wire[2] == 0xa1u);
    assert(gsia9177_i2c_decode_u16(wire + 1, &decoded) == GSIA9177_OK && decoded == 0x58a1u);
    assert(gsia9177_i2c_encode_write(0xffu, 0x1234u, wire) == GSIA9177_EINVAL);

    struct gsia9177_init_step step = { 0x03u, 1u, 0xffffu, 0x0040u, 150u };
    assert(gsia9177_validate_init_step(&step) == GSIA9177_OK);
    step.action = 4u;
    assert(gsia9177_validate_init_step(&step) == GSIA9177_EINVAL);
    step.action = 1u;
    step.delay_us = 1000001u;
    assert(gsia9177_validate_init_step(&step) == GSIA9177_EINVAL);
    step.delay_us = 0u;
    step.reg = 0xffu;
    assert(gsia9177_validate_init_step(&step) == GSIA9177_EINVAL);
}

static void test_chip_ro_probe_and_soft_mute(void)
{
    struct mock_i2c m;
    memset(&m, 0, sizeof(m));
    m.regs[0][GSIA9177_REG_CHIP_ID] = 0x5880u;
    m.regs[1][GSIA9177_REG_CHIP_ID] = 0x58a1u;
    m.regs[0][GSIA9177_REG_INT_EN] = 0x006du;
    m.regs[1][GSIA9177_REG_INT_STAT] = GSIA9177_FAULT_OTPI;

    struct gsia9177_i2c_ro_ops ops = { &m, mock_i2c_read16, mock_i2c_delay };
    struct gsia9177_chip_status st;

    /* Reset asserted high -> refused with zero I2C reads. */
    assert(gsia9177_probe_chip_ro(&ops, 0u, 1u, &st) == GSIA9177_ERESET);
    assert(m.reads == 0u);

    /* Transient I2C failures recover within GSIA9177_I2C_RETRIES. */
    m.fail_first_n = 4u;
    assert(gsia9177_probe_chip_ro(&ops, 0u, 0u, &st) == GSIA9177_OK);
    assert(st.id_valid == 1u && st.revision == 1u && st.chip_id == 0x5880u && !st.critical_fault);
    assert(m.delays == 4u);

    /* Five consecutive I2C errors -> GSIA9177_EIO. */
    m.fail_first_n = 5u;
    assert(gsia9177_probe_chip_ro(&ops, 0u, 0u, &st) == GSIA9177_EIO);

    /* Right channel with OTPI reports GSIA9177_EFAULT. */
    m.fail_first_n = 0u;
    assert(gsia9177_probe_chip_ro(&ops, 1u, 0u, &st) == GSIA9177_EFAULT);
    assert(st.id_valid == 1u && st.revision == 3u && st.critical_fault == 1u);
    assert((st.faults & GSIA9177_FAULT_OTPI) != 0u);

    /* Unknown chip ID rejected. */
    m.regs[0][GSIA9177_REG_CHIP_ID] = 0x1234u;
    assert(gsia9177_probe_chip_ro(&ops, 0u, 0u, &st) == GSIA9177_EID);
    assert(st.id_valid == 0u);

    /* Soft-mute succeeds within 10 retries without asserting hard reset. */
    struct mock_mute mm;
    memset(&mm, 0, sizeof(mm));
    mm.fail_first_n = 9u;
    struct gsia9177_mute_ops mops = { &mm, mock_mute_seq, mock_mute_reset, mock_mute_delay };
    unsigned hard_rst = 99u;
    assert(gsia9177_soft_mute_channel(&mops, 0u, &hard_rst) == GSIA9177_OK);
    assert(mm.seq_calls == 10u && mm.reset_calls == 0u && hard_rst == 0u);

    /* Exhausted retries fall back to hardware reset (active-high level=1, 5000 us). */
    memset(&mm, 0, sizeof(mm));
    mm.fail_first_n = 10u;
    assert(gsia9177_soft_mute_channel(&mops, 1u, &hard_rst) == GSIA9177_EMUTE);
    assert(mm.seq_calls == 10u && mm.reset_calls == 1u && mm.reset_level == 1u &&
           mm.delay_calls == 1u && hard_rst == 1u);

    /* Hardware reset failure propagates GSIA9177_EIO. */
    memset(&mm, 0, sizeof(mm));
    mm.fail_first_n = 10u;
    mm.fail_reset = 1;
    assert(gsia9177_soft_mute_channel(&mops, 1u, &hard_rst) == GSIA9177_EIO);
}

static void init_healthy_mmio(struct mock_mmio *m)
{
    memset(m, 0, sizeof(*m));
    /* s_ahb uses HW_CTL + vote bit 7 (matching SM8650 gcc-pineapple.c). */
    m->gcc_s_ahb = GSIA9177_CBCR_CLK_OFF | GSIA9177_CBCR_HW_CTL;
    m->gcc_vote1 = GSIA9177_GCC_VOTE_S_AHB_BIT | GSIA9177_GCC_VOTE_CORE_BIT | GSIA9177_GCC_VOTE_S7_BIT;
    m->gcc_core = GSIA9177_CBCR_CLK_ENABLE;
    m->gcc_s7 = GSIA9177_CBCR_CLK_ENABLE;
    m->geni_status = 0u;
    m->geni_ser_m_clk = 0x00000011u;
    m->geni_if_disable = 0u;
    m->geni_fw_rev = (GSIA9177_GENI_PROTO_I2C << 8) | 0x02000001u;
    m->geni_scl_counters = (14u << 20) | (18u << 10) | 48u;
    m->geni_ios = GSIA9177_GENI_IOS_IDLE_HIGH;
    m->geni_hw_param0 = (16u << 16) | (32u << 24);
    m->geni_hw_param1 = (16u << 16) | (32u << 24);
    m->tlmm_cfg[GSIA9177_GPIO_SDA] = (1u << 2) | 3u; /* func 1, pull-up */
    m->tlmm_io[GSIA9177_GPIO_SDA] = 1u;
    m->tlmm_cfg[GSIA9177_GPIO_SCL] = (1u << 2) | 3u;
    m->tlmm_io[GSIA9177_GPIO_SCL] = 1u;
    m->tlmm_cfg[GSIA9177_GPIO_RST_LEFT] = (1u << 9); /* OE=1, GPIO func 0 */
    m->tlmm_io[GSIA9177_GPIO_RST_LEFT] = 0x3u;       /* in=1, out=1 (in reset) */
    m->tlmm_cfg[GSIA9177_GPIO_RST_RIGHT] = (1u << 9);
    m->tlmm_io[GSIA9177_GPIO_RST_RIGHT] = 0x3u;
    m->tlmm_cfg[GSIA9177_GPIO_WCD939X_RST] = (1u << 9);
    m->tlmm_io[GSIA9177_GPIO_WCD939X_RST] = 0x0u;
}

static void test_geni_i2c4_clock_gated_probe(void)
{
    struct mock_mmio m;
    struct gsia9177_mmio_io io = { &m, mock_mmio_read32 };
    struct gsia9177_geni_report rep;

    /* 1. Healthy clocks & idle GENI SE7 I2C controller. */
    init_healthy_mmio(&m);
    assert(gsia9177_probe_geni_i2c(&io, &rep) == GSIA9177_OK);
    assert(rep.stage == GSIA9177_PROBE_PROBED);
    assert(rep.clocks_ok == 1u && rep.s_ahb_on == 1u && rep.core_on == 1u && rep.s7_on == 1u);
    assert(rep.proto == GSIA9177_GENI_PROTO_I2C && rep.proto_is_i2c == 1u);
    assert(rep.bus_idle == 1u && rep.lines_idle_high == 1u && rep.fifo_enabled == 1u);
    assert(rep.tx_fifo_depth == 16u && rep.rx_fifo_depth == 16u);
    assert(rep.scl_high == 14u && rep.scl_low == 18u && rep.scl_cycle == 48u);
    assert(rep.pin_sda.valid && rep.pin_sda.func_sel == 1u && rep.pin_sda.in_level == 1u);
    assert(rep.pin_rst_left.valid && rep.pin_rst_left.in_level == 1u);
    assert(rep.pin_rst_right.valid && rep.pin_rst_right.in_level == 1u);
    assert(rep.pin_rst_wcd.valid && rep.pin_rst_wcd.in_level == 0u);
    assert(m.i2c4_reads == 16u);

    /* 2. Each gated clock MUST block ALL 0x0099c000 reads (zero bus fault). */
    for (unsigned gated = 0u; gated < 4u; gated++) {
        init_healthy_mmio(&m);
        if (gated == 0u) {
            m.gcc_vote1 &= ~GSIA9177_GCC_VOTE_S_AHB_BIT; /* s_ahb unvoted */
        } else if (gated == 1u) {
            m.gcc_core |= GSIA9177_CBCR_CLK_OFF;
        } else if (gated == 2u) {
            m.gcc_s7 |= GSIA9177_CBCR_CLK_OFF;
        } else {
            m.gcc_s7 = 0xffffffffu;
        }
        assert(gsia9177_probe_geni_i2c(&io, &rep) == GSIA9177_ECLOCK);
        assert(rep.stage == GSIA9177_PROBE_CLOCK_OFF && rep.clocks_ok == 0u);
        assert(m.i2c4_reads == 0u);
        assert(rep.pin_rst_left.valid == 1u); /* TLMM still safely inspected */
    }

    /* 3. Active command or DMA clears bus_idle. */
    init_healthy_mmio(&m);
    m.geni_status = GSIA9177_GENI_STATUS_ACTIVE;
    assert(gsia9177_probe_geni_i2c(&io, &rep) == GSIA9177_OK && rep.bus_idle == 0u);

    init_healthy_mmio(&m);
    m.geni_dma_debug0 = 1u;
    assert(gsia9177_probe_geni_i2c(&io, &rep) == GSIA9177_OK && rep.bus_idle == 0u);

    init_healthy_mmio(&m);
    m.geni_dma_tx_len = 4u;
    assert(gsia9177_probe_geni_i2c(&io, &rep) == GSIA9177_OK && rep.bus_idle == 0u);

    /* 4. 0xffffffff bus-error readback on I2C4 fails cleanly. */
    init_healthy_mmio(&m);
    m.geni_fw_rev = 0xffffffffu;
    assert(gsia9177_probe_geni_i2c(&io, &rep) == GSIA9177_EIO && rep.stage == GSIA9177_PROBE_IO_ERROR);

    /* 5. Callback I/O error on GCC fails before touching I2C4. */
    init_healthy_mmio(&m);
    m.fail_active = 1;
    m.fail_space = GSIA9177_SPACE_GCC;
    assert(gsia9177_probe_geni_i2c(&io, &rep) == GSIA9177_EIO &&
           rep.stage == GSIA9177_PROBE_IO_ERROR && m.i2c4_reads == 0u);
}

static void test_pinmux_clk_formatter(void)
{
    struct mock_mmio m;
    struct gsia9177_mmio_io io = { &m, mock_mmio_read32 };
    struct gsia9177_geni_report rep;
    char buf[512];

    /* 1. Healthy clocks + released resets -> gate_l=0x0, gate_r=0x0, full hex/pinmux. */
    init_healthy_mmio(&m);
    m.gcc_s7_cmd = 0x80000000u;
    m.gcc_s7_cfg = 0x00000105u;
    m.tlmm_io[GSIA9177_GPIO_RST_LEFT] = 0x0u;
    m.tlmm_io[GSIA9177_GPIO_RST_RIGHT] = 0x0u;
    m.tlmm_cfg[GSIA9177_GPIO_WCD939X_RST] = 0x00000203u; /* OE=1, pull-up */
    m.tlmm_io[GSIA9177_GPIO_WCD939X_RST] = 0x3u;
    assert(gsia9177_probe_geni_i2c(&io, &rep) == GSIA9177_OK);

    size_t n = gsia9177_format_pinmux_clk_status(&rep, buf, sizeof(buf));
    assert(n > 100u && n < sizeof(buf) && buf[n] == '\0');
    assert(strstr(buf, "GIULIA AUDIO: sia9177_pins ") != NULL);
    assert(strstr(buf, "clk(s7_cbcr=0x1,s7_cmd=0x80000000,s7_cfg=0x105,s_ahb=0x80000002,core=0x1,vote1=0x20180)") != NULL);
    assert(strstr(buf, "sda78(v=1,mux=1,oe=0,in=1,cfg=0x7)") != NULL);
    assert(strstr(buf, "scl79(v=1,mux=1,oe=0,in=1,cfg=0x7)") != NULL);
    assert(strstr(buf, "rst_l173(v=1,mux=0,oe=1,in=0,out=0,cfg=0x200)") != NULL);
    assert(strstr(buf, "rst_r178(v=1,mux=0,oe=1,in=0,out=0,cfg=0x200)") != NULL);
    assert(strstr(buf, "wcd107(v=1,mux=0,oe=1,in=1,out=1,cfg=0x203)") != NULL);
    assert(strstr(buf, "gate_l=0x0 gate_r=0x0 writes=0") != NULL);

    /* 2. Wave 5 live silicon state (s_ahb=1, core=1, s7=0) -> ZERO I2C4 reads,
     *    exact GCC s7_cbcr/s7_cmd/s7_cfg hex and TLMM GPIO 78/79/173/178/107 cfg shown. */
    init_healthy_mmio(&m);
    m.gcc_s7 = GSIA9177_CBCR_CLK_OFF;
    m.gcc_s7_cmd = 0x80000000u;
    m.gcc_s7_cfg = 0x00000000u;
    m.tlmm_cfg[GSIA9177_GPIO_SDA] = 0x000000c7u;
    m.tlmm_io[GSIA9177_GPIO_SDA] = 0x1u;
    m.tlmm_cfg[GSIA9177_GPIO_SCL] = 0x000000c7u;
    m.tlmm_io[GSIA9177_GPIO_SCL] = 0x1u;
    m.tlmm_io[GSIA9177_GPIO_RST_LEFT] = 0x0u;
    m.tlmm_io[GSIA9177_GPIO_RST_RIGHT] = 0x0u;
    m.tlmm_io[GSIA9177_GPIO_WCD939X_RST] = 0x0u;
    assert(gsia9177_probe_geni_i2c(&io, &rep) == GSIA9177_ECLOCK);
    assert(m.i2c4_reads == 0u);
    assert(rep.s_ahb_on == 1u && rep.core_on == 1u && rep.s7_on == 0u);

    n = gsia9177_format_pinmux_clk_status(&rep, buf, sizeof(buf));
    assert(n > 100u && n < sizeof(buf) && buf[n] == '\0');
    assert(strstr(buf, "s7_cbcr=0x80000000,s7_cmd=0x80000000,s7_cfg=0x0") != NULL);
    assert(strstr(buf, "sda78(v=1,mux=1,oe=0,in=1,cfg=0xc7)") != NULL);
    assert(strstr(buf, "scl79(v=1,mux=1,oe=0,in=1,cfg=0xc7)") != NULL);
    assert(strstr(buf, "rst_l173(v=1,mux=0,oe=1,in=0,out=0,cfg=0x200)") != NULL);
    assert(strstr(buf, "rst_r178(v=1,mux=0,oe=1,in=0,out=0,cfg=0x200)") != NULL);
    assert(strstr(buf, "wcd107(v=1,mux=0,oe=1,in=0,out=0,cfg=0x200)") != NULL);
    assert(strstr(buf, "writes=0") != NULL);

    /* 3. Truncation, cap=1, cap=0, and NULL report edge cases. */
    char tiny[20];
    size_t tn = gsia9177_format_pinmux_clk_status(&rep, tiny, sizeof(tiny));
    assert(tn == 19u && tiny[19] == '\0');
    char one[1];
    assert(gsia9177_format_pinmux_clk_status(&rep, one, sizeof(one)) == 0u && one[0] == '\0');
    assert(gsia9177_format_pinmux_clk_status(&rep, tiny, 0u) == 0u);
    assert(gsia9177_format_pinmux_clk_status(NULL, buf, sizeof(buf)) > 0u);
    assert(strstr(buf, "report=null writes=0") != NULL);
}

/* Stateful SM8650 QUPv3 I2C Hub SE7 + GCC + TLMM + Dual SIA9177 hardware model */
struct mock_live_hw {
    uint32_t gcc_s_ahb;
    uint32_t gcc_core;
    uint32_t gcc_s7;
    uint32_t gcc_s7_cmd;
    uint32_t gcc_s7_cfg;
    uint32_t gcc_vote1;
    uint32_t tlmm_cfg[256];
    uint32_t tlmm_io[256];
    uint32_t se_status;
    uint32_t se_fw_rev;
    uint32_t se_if_disable;
    uint32_t se_hw_param0;
    uint32_t se_dma_mode;
    uint32_t se_dma_debug0;
    uint32_t se_dma_tx_len;
    uint32_t se_dma_rx_len;
    uint32_t se_ser_m_clk;
    uint32_t se_scl_counters;
    uint32_t se_output_ctrl;
    uint32_t se_cgc_ctrl;
    uint32_t se_m_irq_status;
    uint32_t se_m_irq_en;
    uint32_t se_irq_en;
    uint32_t se_tx_trans_len;
    uint32_t se_rx_trans_len;
    uint32_t se_m_cmd0;
    uint32_t se_rx_fifo_word;
    uint32_t se_rx_fifo_words;
    uint32_t se_ios;
    uint32_t se_tx_packing0;
    uint32_t se_tx_packing1;
    uint32_t se_rx_packing0;
    uint32_t se_rx_packing1;
    uint16_t amp_regs[2][256];
    uint8_t cur_addr;
    uint8_t cur_reg;
    unsigned phase1_pending_tx;
    unsigned force_s7_stuck_off;
    unsigned force_nack_mask;    /* bit 0=L, bit 1=R */
    unsigned force_timeout_mask; /* bit 0=L, bit 1=R */
    unsigned force_arb_lost;
    unsigned force_ios_low_on_abort;
    unsigned se_accesses;
    unsigned se_clk_sel_writes;
    unsigned stop_on_bus_cmds;
    unsigned rst_gpio_writes[2];
    unsigned delay_calls;
    uint32_t last_delay_us;
    unsigned allow_3byte_write;
    unsigned amp_write_count;
};

static void mock_live_hw_init(struct mock_live_hw *hw)
{
    memset(hw, 0, sizeof(*hw));
    /* Wave 5 live Ace 5 cold-boot state: s_ahb=1, core=1, s7=0! */
    hw->gcc_s_ahb = GSIA9177_CBCR_CLK_OFF | GSIA9177_CBCR_HW_CTL;
    hw->gcc_core = GSIA9177_CBCR_CLK_ENABLE;
    hw->gcc_s7 = GSIA9177_CBCR_CLK_OFF;
    hw->gcc_s7_cmd = GSIA9177_RCG_CMD_ROOT_OFF;
    hw->gcc_s7_cfg = 0x00000000u; /* needs BI_TCXO + HW_CLK_CTRL setup */
    hw->gcc_vote1 = GSIA9177_GCC_VOTE_S_AHB_BIT | GSIA9177_GCC_VOTE_CORE_BIT;

    /* Sleep-state GPIO 78/79 (func 0) -> forces live prober to mux & restore. */
    hw->tlmm_cfg[GSIA9177_GPIO_SDA] = 0x00000000u;
    hw->tlmm_io[GSIA9177_GPIO_SDA] = 0x1u;
    hw->tlmm_cfg[GSIA9177_GPIO_SCL] = 0x00000000u;
    hw->tlmm_io[GSIA9177_GPIO_SCL] = 0x1u;

    /* Wave 5 observed rst_l=0, rst_r=0 (already out of active-high reset). */
    hw->tlmm_cfg[GSIA9177_GPIO_RST_LEFT] = GSIA9177_TLMM_EGPIO_PRESENT | GSIA9177_TLMM_EGPIO_ENABLE;
    hw->tlmm_io[GSIA9177_GPIO_RST_LEFT] = 0x0u;
    hw->tlmm_cfg[GSIA9177_GPIO_RST_RIGHT] = GSIA9177_TLMM_EGPIO_PRESENT | GSIA9177_TLMM_EGPIO_ENABLE;
    hw->tlmm_io[GSIA9177_GPIO_RST_RIGHT] = 0x0u;

    /* I2C Hub SE7 (0x0099c000): proto=3 (I2C), HW_PARAM_0=0 (fixed 16 depth). */
    hw->se_fw_rev = (GSIA9177_GENI_PROTO_I2C << GSIA9177_GENI_PROTO_SHFT) | 0x02000003u;
    hw->se_if_disable = 0u;
    hw->se_hw_param0 = 0u;
    hw->se_ios = GSIA9177_GENI_IOS_IDLE_HIGH;
    hw->se_ser_m_clk = 0x00000000u;
    hw->se_scl_counters = 0x00000000u;
    hw->se_output_ctrl = 0x00000000u;

    /* Left = Rev C (0x58a1), Right = Rev B (0x5890), zero faults. */
    hw->amp_regs[0][GSIA9177_REG_CHIP_ID] = 0x58a1u;
    hw->amp_regs[0][GSIA9177_REG_INT_STAT] = 0x0000u;
    hw->amp_regs[0][GSIA9177_REG_INT_REG] = 0x0000u;
    hw->amp_regs[0][GSIA9177_REG_INT_EN] = 0x006du;
    hw->amp_regs[1][GSIA9177_REG_CHIP_ID] = 0x5890u;
    hw->amp_regs[1][GSIA9177_REG_INT_STAT] = 0x0000u;
    hw->amp_regs[1][GSIA9177_REG_INT_REG] = 0x0000u;
    hw->amp_regs[1][GSIA9177_REG_INT_EN] = 0x006du;
}

static int mock_live_hw_s7_on(const struct mock_live_hw *hw)
{
    return (hw->gcc_s7 & GSIA9177_CBCR_CLK_OFF) == 0u;
}

static int mock_live_read32(void *cookie, unsigned space, uint32_t offset, uint32_t *val)
{
    struct mock_live_hw *hw = (struct mock_live_hw *)cookie;
    if (space == GSIA9177_SPACE_GCC) {
        switch (offset) {
        case GSIA9177_GCC_I2C_S_AHB_CBCR:  *val = hw->gcc_s_ahb; return 0;
        case GSIA9177_GCC_I2C_CORE_CBCR:   *val = hw->gcc_core; return 0;
        case GSIA9177_GCC_I2C_S7_CBCR:     *val = hw->gcc_s7; return 0;
        case GSIA9177_GCC_I2C_S7_CMD_RCGR:
            *val = hw->gcc_s7_cmd;
            hw->gcc_s7_cmd &= ~GSIA9177_RCG_CMD_UPDATE;
            return 0;
        case GSIA9177_GCC_I2C_S7_CFG_RCGR: *val = hw->gcc_s7_cfg; return 0;
        case GSIA9177_GCC_APCS_VOTE1:      *val = hw->gcc_vote1; return 0;
        default: return -1;
        }
    }
    if (space == GSIA9177_SPACE_TLMM) {
        unsigned gpio = offset / GSIA9177_TLMM_STRIDE;
        uint32_t pin_off = offset % GSIA9177_TLMM_STRIDE;
        assert(gpio < 256u);
        if (pin_off == GSIA9177_TLMM_CFG_OFF) { *val = hw->tlmm_cfg[gpio]; return 0; }
        if (pin_off == GSIA9177_TLMM_IO_OFF)  { *val = hw->tlmm_io[gpio];  return 0; }
        return -1;
    }
    if (space == GSIA9177_SPACE_I2C4) {
        /* Accessing SE7 while s7 clock is off would bus-fault on SM8650! */
        assert(mock_live_hw_s7_on(hw));
        hw->se_accesses++;
        switch (offset) {
        case GSIA9177_GENI_STATUS:           *val = hw->se_status; return 0;
        case GSIA9177_GENI_SER_M_CLK_CFG:    *val = hw->se_ser_m_clk; return 0;
        case GSIA9177_GENI_IF_DISABLE_RO:    *val = hw->se_if_disable; return 0;
        case GSIA9177_GENI_FW_REV_RO:        *val = hw->se_fw_rev; return 0;
        case GSIA9177_GENI_DMA_MODE_EN:      *val = hw->se_dma_mode; return 0;
        case GSIA9177_GENI_I2C_SCL_COUNTERS: *val = hw->se_scl_counters; return 0;
        case GSIA9177_GENI_OUTPUT_CTRL:      *val = hw->se_output_ctrl; return 0;
        case GSIA9177_GENI_M_IRQ_STATUS:     *val = hw->se_m_irq_status; return 0;
        case GSIA9177_GENI_M_IRQ_EN:         *val = hw->se_m_irq_en; return 0;
        case GSIA9177_GENI_SE_IRQ_EN:        *val = hw->se_irq_en; return 0;
        case GSIA9177_GENI_RX_FIFO_STATUS:   *val = hw->se_rx_fifo_words; return 0;
        case GSIA9177_GENI_RX_FIFO:
            *val = hw->se_rx_fifo_word;
            if (hw->se_rx_fifo_words > 0u) {
                hw->se_rx_fifo_words--;
            }
            return 0;
        case GSIA9177_GENI_IOS:              *val = hw->se_ios; return 0;
        case GSIA9177_GENI_DMA_TX_LEN:       *val = hw->se_dma_tx_len; return 0;
        case GSIA9177_GENI_DMA_RX_LEN:       *val = hw->se_dma_rx_len; return 0;
        case GSIA9177_GENI_HW_PARAM_0:       *val = hw->se_hw_param0; return 0;
        case GSIA9177_GENI_DMA_DEBUG0:       *val = hw->se_dma_debug0; return 0;
        default: return -1;
        }
    }
    return -1;
}

static int mock_live_write32(void *cookie, unsigned space, uint32_t offset, uint32_t val)
{
    struct mock_live_hw *hw = (struct mock_live_hw *)cookie;
    if (space == GSIA9177_SPACE_GCC) {
        if (offset == GSIA9177_GCC_APCS_VOTE1) {
            hw->gcc_vote1 = val;
            if ((val & GSIA9177_GCC_VOTE_S7_BIT) != 0u && !hw->force_s7_stuck_off) {
                hw->gcc_s7 &= ~GSIA9177_CBCR_CLK_OFF;
                hw->gcc_s7 |= GSIA9177_CBCR_CLK_ENABLE;
            } else {
                hw->gcc_s7 |= GSIA9177_CBCR_CLK_OFF;
                hw->gcc_s7 &= ~GSIA9177_CBCR_CLK_ENABLE;
            }
            return 0;
        }
        if (offset == GSIA9177_GCC_I2C_S7_CFG_RCGR) { hw->gcc_s7_cfg = val; return 0; }
        if (offset == GSIA9177_GCC_I2C_S7_CMD_RCGR) { hw->gcc_s7_cmd = val; return 0; }
        return -1;
    }
    if (space == GSIA9177_SPACE_TLMM) {
        unsigned gpio = offset / GSIA9177_TLMM_STRIDE;
        uint32_t pin_off = offset % GSIA9177_TLMM_STRIDE;
        /* Never allow writes to WCD939x GPIO 107 or TZ-reserved GPIOs. */
        assert(gpio == GSIA9177_GPIO_SDA || gpio == GSIA9177_GPIO_SCL ||
               gpio == GSIA9177_GPIO_RST_LEFT || gpio == GSIA9177_GPIO_RST_RIGHT);
        if (gpio == GSIA9177_GPIO_RST_LEFT) { hw->rst_gpio_writes[0]++; }
        if (gpio == GSIA9177_GPIO_RST_RIGHT) { hw->rst_gpio_writes[1]++; }
        if (pin_off == GSIA9177_TLMM_CFG_OFF) {
            hw->tlmm_cfg[gpio] = val;
            if ((val & GSIA9177_TLMM_OE_BIT) != 0u) {
                /* Reflect driven output bit onto input level. */
                uint32_t out_bit = (hw->tlmm_io[gpio] >> 1) & 1u;
                hw->tlmm_io[gpio] = (hw->tlmm_io[gpio] & ~1u) | out_bit;
            }
            return 0;
        }
        if (pin_off == GSIA9177_TLMM_IO_OFF) {
            hw->tlmm_io[gpio] = val;
            if ((hw->tlmm_cfg[gpio] & GSIA9177_TLMM_OE_BIT) != 0u) {
                uint32_t out_bit = (val >> 1) & 1u;
                hw->tlmm_io[gpio] = (val & ~1u) | out_bit;
            }
            return 0;
        }
        return -1;
    }
    if (space == GSIA9177_SPACE_I2C4) {
        assert(mock_live_hw_s7_on(hw));
        hw->se_accesses++;
        if (offset == GSIA9177_GENI_CLK_SEL) {
            hw->se_clk_sel_writes++; /* I2C Hub must NEVER write CLK_SEL! */
            return 0;
        }
        switch (offset) {
        case GSIA9177_GENI_FORCE_DEFAULT:    return 0;
        case GSIA9177_GENI_OUTPUT_CTRL:      hw->se_output_ctrl = val; return 0;
        case GSIA9177_GENI_CGC_CTRL:         hw->se_cgc_ctrl = val; return 0;
        case GSIA9177_GENI_BYTE_GRAN:        assert(val == 0u); return 0;
        case GSIA9177_GENI_DMA_MODE_EN:      hw->se_dma_mode = val; return 0;
        case GSIA9177_GENI_TX_PACKING_CFG0:  hw->se_tx_packing0 = val; return 0;
        case GSIA9177_GENI_TX_PACKING_CFG1:  hw->se_tx_packing1 = val; return 0;
        case GSIA9177_GENI_RX_PACKING_CFG0:  hw->se_rx_packing0 = val; return 0;
        case GSIA9177_GENI_RX_PACKING_CFG1:  hw->se_rx_packing1 = val; return 0;
        case GSIA9177_GENI_SER_M_CLK_CFG:    hw->se_ser_m_clk = val; return 0;
        case GSIA9177_GENI_I2C_SCL_COUNTERS: hw->se_scl_counters = val; return 0;
        case GSIA9177_GENI_I2C_TX_TRANS_LEN:
            /* Read-only prober must NEVER transmit > 1 byte; 3-byte write only when opted in. */
            assert(val == 1u || (hw->allow_3byte_write && val == 3u));
            hw->se_tx_trans_len = val;
            return 0;
        case GSIA9177_GENI_I2C_RX_TRANS_LEN:
            assert(val == 1u || val == 2u);
            hw->se_rx_trans_len = val;
            return 0;
        case GSIA9177_GENI_GSI_EVENT_EN:     return 0;
        case GSIA9177_GENI_SE_IRQ_EN:        hw->se_irq_en = val; return 0;
        case GSIA9177_GENI_M_IRQ_EN:         hw->se_m_irq_en = val; return 0;
        case GSIA9177_GENI_S_IRQ_EN:         return 0;
        case GSIA9177_GENI_S_IRQ_CLEAR:      return 0;
        case GSIA9177_GENI_TX_WATERMARK:     return 0;
        case GSIA9177_GENI_RX_WATERMARK:     return 0;
        case GSIA9177_GENI_RX_RFR_WATERMARK: return 0;
        case GSIA9177_GENI_M_IRQ_CLEAR:      hw->se_m_irq_status &= ~val; return 0;
        case GSIA9177_GENI_M_CMD_CTRL:
            if ((val & GSIA9177_M_CMD_ABORT) != 0u) {
                hw->se_status &= ~GSIA9177_GENI_STATUS_ACTIVE;
                hw->se_m_irq_status |= GSIA9177_M_IRQ_CMD_ABORT;
                hw->phase1_pending_tx = 0u;
                if (hw->force_ios_low_on_abort) {
                    hw->se_ios = 0x1u; /* simulate stretched SCL low */
                }
            }
            return 0;
        case GSIA9177_GENI_M_CMD0: {
            uint32_t op = (val >> GSIA9177_M_OPCODE_SHFT) & 0x1fu;
            uint8_t addr = (uint8_t)((val >> GSIA9177_I2C_SLV_ADDR_SHFT) & 0x7fu);
            hw->se_m_cmd0 = val;
            if (op == GSIA9177_I2C_OP_STOP_ON_BUS) {
                hw->stop_on_bus_cmds++;
                hw->se_ios = GSIA9177_GENI_IOS_IDLE_HIGH;
                hw->se_m_irq_status = GSIA9177_M_IRQ_CMD_DONE;
                return 0;
            }
            hw->cur_addr = addr;
            if (op == GSIA9177_I2C_OP_WRITE) {
                if (hw->se_tx_trans_len == 1u) {
                    assert((val & GSIA9177_I2C_STOP_STRETCH) != 0u);
                } else {
                    assert(hw->allow_3byte_write && hw->se_tx_trans_len == 3u &&
                           (val & GSIA9177_I2C_STOP_STRETCH) == 0u);
                }
                hw->phase1_pending_tx = 1u;
                hw->se_status |= 1u;
                return 0;
            }
            if (op == GSIA9177_I2C_OP_READ) {
                assert((val & GSIA9177_I2C_STOP_STRETCH) == 0u);
                unsigned ch = (addr == GSIA9177_ADDR_LEFT) ? 0u :
                              (addr == GSIA9177_ADDR_RIGHT) ? 1u : 2u;
                assert(ch < 2u);
                if (hw->force_arb_lost) {
                    hw->se_m_irq_status = GSIA9177_M_IRQ_ARB_LOST | GSIA9177_M_IRQ_CMD_FAILURE;
                    hw->se_status |= 1u;
                    return 0;
                }
                if ((hw->force_timeout_mask & (1u << ch)) != 0u) {
                    hw->se_status |= 1u;
                    hw->se_m_irq_status = 0u;
                    return 0;
                }
                uint16_t rv = hw->amp_regs[ch][hw->cur_reg];
                /* Big-endian MSB-first byte 0 in [7:0], LSB byte 1 in [15:8]. */
                if (hw->se_rx_trans_len == 1u) {
                    hw->se_rx_fifo_word = (uint32_t)(rv >> 8);
                } else {
                    hw->se_rx_fifo_word = ((uint32_t)(rv >> 8)) | (((uint32_t)(rv & 0xffu)) << 8);
                }
                hw->se_rx_fifo_words = 1u;
                hw->se_m_irq_status = GSIA9177_M_IRQ_CMD_DONE | GSIA9177_M_IRQ_RX_LAST;
                hw->se_status &= ~1u;
                return 0;
            }
            return -1;
        }
        case GSIA9177_GENI_TX_FIFO: {
            assert(hw->phase1_pending_tx == 1u);
            hw->phase1_pending_tx = 0u;
            hw->cur_reg = (uint8_t)(val & 0xffu);
            unsigned ch = (hw->cur_addr == GSIA9177_ADDR_LEFT) ? 0u :
                          (hw->cur_addr == GSIA9177_ADDR_RIGHT) ? 1u : 2u;
            assert(ch < 2u);
            unsigned rst_gpio = (ch == 0u) ? GSIA9177_GPIO_RST_LEFT : GSIA9177_GPIO_RST_RIGHT;
            if (hw->force_arb_lost) {
                hw->se_m_irq_status = GSIA9177_M_IRQ_ARB_LOST | GSIA9177_M_IRQ_CMD_FAILURE;
                hw->se_status |= 1u;
                return 0;
            }
            if ((hw->force_timeout_mask & (1u << ch)) != 0u) {
                hw->se_status |= 1u;
                hw->se_m_irq_status = 0u;
                return 0;
            }
            if ((hw->force_nack_mask & (1u << ch)) != 0u || (hw->tlmm_io[rst_gpio] & 1u) != 0u) {
                hw->se_m_irq_status = GSIA9177_M_IRQ_NACK | GSIA9177_M_IRQ_CMD_DONE;
                hw->se_status &= ~1u;
                return 0;
            }
            if (hw->se_tx_trans_len == 3u) {
                /* 3-byte MSB-first wire format: [reg, hi, lo] in TX_FIFO bits [7:0],[15:8],[23:16]. */
                uint16_t hi = (uint16_t)((val >> 8) & 0xffu);
                uint16_t lo = (uint16_t)((val >> 16) & 0xffu);
                hw->amp_regs[ch][hw->cur_reg] = (uint16_t)((hi << 8) | lo);
                hw->amp_write_count++;
            }
            hw->se_m_irq_status = GSIA9177_M_IRQ_CMD_DONE;
            hw->se_status &= ~1u;
            return 0;
        }
        default: return -1;
        }
    }
    return -1;
}

static int mock_live_delay(void *cookie, uint32_t us)
{
    struct mock_live_hw *hw = (struct mock_live_hw *)cookie;
    hw->delay_calls++;
    hw->last_delay_us = us;
    return 0;
}

static void test_live_i2c4_amp_probe(void)
{
    struct mock_live_hw hw;
    struct gsia9177_live_io io = { &hw, mock_live_read32, mock_live_write32, mock_live_delay };
    struct gsia9177_live_probe_cfg cfg;
    struct gsia9177_live_probe_result res;
    char buf[512];

    /* 1. Wave 5 live cold-boot state (s_ahb=1, core=1, s7=0, sleep pinmux, rst=0):
     *    enables s7 XO 19.2 MHz, muxes 78/79, reads 0x6c (0x58a1) & 0x6d (0x5890),
     *    ZERO writes to GPIO 173/178, ZERO CLK_SEL writes, 100% clean restore. */
    mock_live_hw_init(&hw);
    gsia9177_live_default_cfg(&cfg);
    cfg.use_400khz = 0u;
    cfg.allow_reset_release = 1u;
    assert(gsia9177_live_probe_amps(&io, &cfg, &res) == GSIA9177_OK);
    assert(res.step_failed == GSIA9177_LIVE_STEP_NONE);
    assert(res.clk_voted_s7 == 1u && res.clk_cfg_changed == 1u);
    assert(res.clk_voted_s_ahb == 0u && res.clk_voted_core == 0u);
    assert(res.pinmux_changed == 1u);
    assert(res.se_proto == GSIA9177_GENI_PROTO_I2C && res.se_fifo_depth == 16u);
    assert(res.ch[0].rc == GSIA9177_OK && res.ch[0].chip_id == 0x58a1u &&
           res.ch[0].revision == 3u && res.ch[0].id_valid == 1u && res.ch[0].int_en == 0x006du);
    assert(res.ch[1].rc == GSIA9177_OK && res.ch[1].chip_id == 0x5890u &&
           res.ch[1].revision == 2u && res.ch[1].id_valid == 1u && res.ch[1].int_en == 0x006du);
    assert(res.rst_released_mask == 0u);
    assert(hw.rst_gpio_writes[0] == 0u && hw.rst_gpio_writes[1] == 0u);
    assert(hw.se_clk_sel_writes == 0u);
    assert(hw.se_tx_packing0 == GSIA9177_I2C_PACKING_CFG0 && hw.se_tx_packing1 == GSIA9177_I2C_PACKING_CFG1);
    assert(hw.se_rx_packing0 == GSIA9177_I2C_PACKING_CFG0 && hw.se_rx_packing1 == GSIA9177_I2C_PACKING_CFG1);
    assert(res.restore_failed == 0u);
    assert(hw.gcc_vote1 == res.vote1_before && hw.gcc_s7 == res.s7_cbcr_before);
    assert(hw.gcc_s7_cfg == 0x00000000u);
    assert(hw.tlmm_cfg[GSIA9177_GPIO_SDA] == 0x00000000u && hw.tlmm_cfg[GSIA9177_GPIO_SCL] == 0x00000000u);

    /* Verify live probe formatter output. */
    size_t n = gsia9177_format_live_probe(&res, buf, sizeof(buf));
    assert(n > 100u && n < sizeof(buf) && buf[n] == '\0');
    assert(strstr(buf, "GIULIA AUDIO: amp.probe rc=0 step=0 khz=100 proto=3") != NULL);
    assert(strstr(buf, "left(addr=0x6c,rc=0,id=0x58a1,rev=3,ok=1,stat=0x0,flt=0x0,irq=0x8000001,rst=0,rel=0)") != NULL);
    assert(strstr(buf, "right(addr=0x6d,rc=0,id=0x5890,rev=2,ok=1,stat=0x0,flt=0x0,irq=0x8000001,rst=0,rel=0)") != NULL);
    assert(strstr(buf, ",amp=0) aborts=0 restored=1") != NULL);

    /* 2. 400 kHz mode (non-restoring check confirms exact 400 kHz hub counters). */
    mock_live_hw_init(&hw);
    gsia9177_live_default_cfg(&cfg);
    cfg.use_400khz = 1u;
    cfg.restore_state = 0u;
    assert(gsia9177_live_probe_amps(&io, &cfg, &res) == GSIA9177_OK);
    assert(hw.se_ser_m_clk == GSIA9177_I2C_HUB_400K_SER_CLK);
    assert(hw.se_scl_counters == GSIA9177_I2C_HUB_400K_SCL_CNT);
    assert(hw.tlmm_cfg[GSIA9177_GPIO_SDA] == GSIA9177_TLMM_I2C4_ACTIVE_CFG);
    assert(hw.tlmm_cfg[GSIA9177_GPIO_SCL] == GSIA9177_TLMM_I2C4_ACTIVE_CFG);
    /* Exercise 1-byte read helper directly while SE7 is configured. */
    uint8_t byte_val = 0u;
    uint32_t m_irq = 0u, w_cnt = 0u, a_cnt = 0u;
    assert(gsia9177_geni_i2c_read_reg(&io, GSIA9177_ADDR_LEFT, GSIA9177_REG_CHIP_ID,
                                      &byte_val, 1u, 1000u, &m_irq, &w_cnt, &a_cnt) == GSIA9177_OK);
    assert(byte_val == 0x58u && a_cnt == 0u);

    /* 3. Both amps held in hardware reset (in=1):
     *    (a) allow_reset_release=0 -> refused with ZERO GPIO 173/178 writes. */
    mock_live_hw_init(&hw);
    hw.tlmm_io[GSIA9177_GPIO_RST_LEFT] = 0x3u;
    hw.tlmm_io[GSIA9177_GPIO_RST_RIGHT] = 0x3u;
    gsia9177_live_default_cfg(&cfg);
    cfg.allow_reset_release = 0u;
    assert(gsia9177_live_probe_amps(&io, &cfg, &res) == GSIA9177_ERESET);
    assert(res.ch[0].rc == GSIA9177_ERESET && res.ch[1].rc == GSIA9177_ERESET);
    assert(hw.rst_gpio_writes[0] == 0u && hw.rst_gpio_writes[1] == 0u);
    assert(res.restore_failed == 0u);

    /*    (b) allow_reset_release=1 -> cleanly releases, reads IDs, restores rst=1. */
    mock_live_hw_init(&hw);
    hw.tlmm_io[GSIA9177_GPIO_RST_LEFT] = 0x3u;
    hw.tlmm_io[GSIA9177_GPIO_RST_RIGHT] = 0x3u;
    gsia9177_live_default_cfg(&cfg);
    cfg.allow_reset_release = 1u;
    assert(gsia9177_live_probe_amps(&io, &cfg, &res) == GSIA9177_OK);
    assert(res.rst_released_mask == 0x3u);
    assert(res.ch[0].id_valid == 1u && res.ch[0].rst_released == 1u);
    assert(res.ch[1].id_valid == 1u && res.ch[1].rst_released == 1u);
    assert(hw.tlmm_io[GSIA9177_GPIO_RST_LEFT] == 0x3u && hw.tlmm_io[GSIA9177_GPIO_RST_RIGHT] == 0x3u);
    assert(res.restore_failed == 0u);

    /*    (c) Remote eGPIO-owned Left reset (BIT11=1, BIT12=0) -> NEVER stolen! */
    mock_live_hw_init(&hw);
    hw.tlmm_cfg[GSIA9177_GPIO_RST_LEFT] = GSIA9177_TLMM_EGPIO_PRESENT; /* EGPIO_ENABLE=0 => remote */
    hw.tlmm_io[GSIA9177_GPIO_RST_LEFT] = 0x3u;
    hw.tlmm_io[GSIA9177_GPIO_RST_RIGHT] = 0x3u;
    gsia9177_live_default_cfg(&cfg);
    cfg.allow_reset_release = 1u;
    assert(gsia9177_live_probe_amps(&io, &cfg, &res) == GSIA9177_OK);
    assert(res.ch[0].rc == GSIA9177_ERESET && hw.rst_gpio_writes[0] == 0u);
    assert(res.ch[1].rc == GSIA9177_OK && res.ch[1].id_valid == 1u && res.rst_released_mask == 0x2u);

    /* 4. Single-channel NACK, timeout + abort + STOP_ON_BUS, ARB_LOST, clock-off, bus-low, EID, EFAULT. */
    mock_live_hw_init(&hw);
    hw.force_nack_mask = 0x2u; /* Right NACKs */
    gsia9177_live_default_cfg(&cfg);
    assert(gsia9177_live_probe_amps(&io, &cfg, &res) == GSIA9177_OK);
    assert(res.ch[0].rc == GSIA9177_OK && res.ch[1].rc == GSIA9177_ENACK);
    assert((res.ch[1].last_m_irq & GSIA9177_M_IRQ_NACK) != 0u);

    mock_live_hw_init(&hw);
    hw.force_timeout_mask = 0x3u;
    hw.force_ios_low_on_abort = 1u;
    gsia9177_live_default_cfg(&cfg);
    cfg.xfer_timeout_us = 200u;
    assert(gsia9177_live_probe_amps(&io, &cfg, &res) == GSIA9177_ETIMEOUT);
    assert(res.aborts_issued > 0u && hw.stop_on_bus_cmds > 0u);
    assert(res.restore_failed == 0u);

    mock_live_hw_init(&hw);
    hw.force_arb_lost = 1u;
    gsia9177_live_default_cfg(&cfg);
    assert(gsia9177_live_probe_amps(&io, &cfg, &res) == GSIA9177_EBUS);
    assert(res.aborts_issued > 0u && res.restore_failed == 0u);

    mock_live_hw_init(&hw);
    hw.force_s7_stuck_off = 1u;
    gsia9177_live_default_cfg(&cfg);
    assert(gsia9177_live_probe_amps(&io, &cfg, &res) == GSIA9177_ECLOCK);
    assert(res.step_failed == GSIA9177_LIVE_STEP_CLOCK && hw.se_accesses == 0u);
    assert(hw.gcc_vote1 == res.vote1_before && res.restore_failed == 0u);

    mock_live_hw_init(&hw);
    hw.se_ios = 0x1u; /* SCL stuck low */
    gsia9177_live_default_cfg(&cfg);
    assert(gsia9177_live_probe_amps(&io, &cfg, &res) == GSIA9177_EBUS);
    assert(res.step_failed == GSIA9177_LIVE_STEP_BUS_IDLE && res.restore_failed == 0u);

    mock_live_hw_init(&hw);
    hw.amp_regs[0][GSIA9177_REG_CHIP_ID] = 0xdeadu;
    hw.amp_regs[0][GSIA9177_REG_INT_STAT] = 0x0004u;
    hw.amp_regs[1][GSIA9177_REG_CHIP_ID] = 0xbeefu;
    gsia9177_live_default_cfg(&cfg);
    assert(gsia9177_live_probe_amps(&io, &cfg, &res) == GSIA9177_EID);
    assert(res.ch[0].rc == GSIA9177_EID && res.ch[0].int_stat == 0x0004u);

    mock_live_hw_init(&hw);
    hw.amp_regs[1][GSIA9177_REG_INT_STAT] = GSIA9177_FAULT_OTPI;
    gsia9177_live_default_cfg(&cfg);
    assert(gsia9177_live_probe_amps(&io, &cfg, &res) == GSIA9177_EFAULT);
    assert(res.ch[1].critical_fault == 1u && (res.ch[1].faults & GSIA9177_FAULT_OTPI) != 0u);

    /* Formatter edge cases (NULL, cap=0, cap=1, tiny truncation). */
    char tiny[24], one[1];
    assert(gsia9177_format_live_probe(NULL, buf, sizeof(buf)) > 0u);
    assert(strstr(buf, "result=null") != NULL);
    assert(gsia9177_format_live_probe(&res, tiny, 0u) == 0u);
    assert(gsia9177_format_live_probe(&res, one, 1u) == 0u && one[0] == '\0');
    assert(gsia9177_format_live_probe(&res, tiny, sizeof(tiny)) == 23u && tiny[23] == '\0');
}

static void test_i2c4_session_and_write_reg16(void)
{
    struct mock_live_hw hw;
    struct gsia9177_live_io io = { &hw, mock_live_read32, mock_live_write32, mock_live_delay };
    struct gsia9177_i2c4_session sess;
    uint16_t val = 0u;
    uint32_t m_irq = 0u;

    mock_live_hw_init(&hw);
    hw.allow_3byte_write = 1u;
    assert(gsia9177_i2c4_session_open(&io, 0u, &sess) == GSIA9177_OK);
    assert(sess.opened == 1u && sess.se_configured == 1u && sess.pinmux_changed == 1u);
    assert(hw.se_clk_sel_writes == 0u);

    /* Write 16-bit big-endian boost register 0x03 = 0x0040 on Left & Right and read back. */
    assert(gsia9177_geni_i2c_write_reg16(&io, GSIA9177_ADDR_LEFT, GSIA9177_REG_BOOST_VOLT,
                                         0x0040u, 1000u, &m_irq, &sess.writes_se7, &sess.aborts_issued) == GSIA9177_OK);
    assert(gsia9177_geni_i2c_write_reg16(&io, GSIA9177_ADDR_RIGHT, GSIA9177_REG_BOOST_VOLT,
                                         0x0038u, 1000u, &m_irq, &sess.writes_se7, &sess.aborts_issued) == GSIA9177_OK);
    assert(hw.amp_write_count == 2u);
    assert(hw.amp_regs[0][GSIA9177_REG_BOOST_VOLT] == 0x0040u);
    assert(hw.amp_regs[1][GSIA9177_REG_BOOST_VOLT] == 0x0038u);
    assert(gsia9177_geni_i2c_read_reg16(&io, GSIA9177_ADDR_LEFT, GSIA9177_REG_BOOST_VOLT,
                                        &val, 1000u, &m_irq, &sess.writes_se7, &sess.aborts_issued) == GSIA9177_OK);
    assert(val == 0x0040u);
    assert(gsia9177_geni_i2c_read_reg16(&io, GSIA9177_ADDR_RIGHT, GSIA9177_REG_BOOST_VOLT,
                                        &val, 1000u, &m_irq, &sess.writes_se7, &sess.aborts_issued) == GSIA9177_OK);
    assert(val == 0x0038u);

    /* NACK on write returns GSIA9177_ENACK cleanly. */
    hw.force_nack_mask = 0x2u;
    assert(gsia9177_geni_i2c_write_reg16(&io, GSIA9177_ADDR_RIGHT, GSIA9177_REG_SYS_CTRL,
                                         0x0000u, 1000u, &m_irq, &sess.writes_se7, &sess.aborts_issued) == GSIA9177_ENACK);
    hw.force_nack_mask = 0u;

    /* Reset assertion drives active-HIGH GPIO 173=1 and refuses remote eGPIO pins. */
    assert(gsia9177_i2c4_session_set_reset(&io, &sess, 0u, 1u) == GSIA9177_OK);
    assert((hw.tlmm_io[GSIA9177_GPIO_RST_LEFT] & 1u) == 1u);
    assert(gsia9177_i2c4_session_set_reset(&io, &sess, 0u, 0u) == GSIA9177_OK);
    assert((hw.tlmm_io[GSIA9177_GPIO_RST_LEFT] & 1u) == 0u);
    hw.tlmm_cfg[GSIA9177_GPIO_RST_RIGHT] = GSIA9177_TLMM_EGPIO_PRESENT;
    assert(gsia9177_i2c4_session_set_reset(&io, &sess, 1u, 1u) == GSIA9177_EIO);

    /* Clean close restores GCC, TLMM 78/79, and SE7 registers completely. */
    assert(gsia9177_i2c4_session_close(&io, &sess) == GSIA9177_OK);
    assert(sess.opened == 0u && sess.restore_failed == 0u);
    assert(hw.gcc_vote1 == sess.orig_vote1 && hw.gcc_s7_cfg == sess.orig_s7_cfg);
    assert(hw.tlmm_cfg[GSIA9177_GPIO_SDA] == 0x00000000u && hw.tlmm_cfg[GSIA9177_GPIO_SCL] == 0x00000000u);
}

int main(void)
{
    test_topology_and_dump_table();
    test_chip_id_exhaustive();
    test_faults_pvdd_volume_and_codec();
    test_chip_ro_probe_and_soft_mute();
    test_geni_i2c4_clock_gated_probe();
    test_pinmux_clk_formatter();
    test_live_i2c4_amp_probe();
    test_i2c4_session_and_write_reg16();
    puts("Ace 5 SIA9177 register map, soft-mute/volume tables, clock-gated GENI I2C4 probe, live amp prober, and session write passed");
    return 0;
}
