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

int main(void)
{
    test_topology_and_dump_table();
    test_chip_id_exhaustive();
    test_faults_pvdd_volume_and_codec();
    test_chip_ro_probe_and_soft_mute();
    test_geni_i2c4_clock_gated_probe();
    test_pinmux_clk_formatter();
    puts("Ace 5 SIA9177 register map, soft-mute/volume tables, and clock-gated GENI I2C4 probe passed");
    return 0;
}
