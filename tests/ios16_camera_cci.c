/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Unit tests for ios16/camera/giulia_camera_cci.h (Titan 880 CCI0/1/2).
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "giulia_camera_cci.h"
#include "giulia_camera_sensors.h"

struct fake_cci {
    uint32_t hw_ver;
    uint32_t m0_status;
    uint32_t m1_status;
    uint32_t irq_status_0;
    uint32_t read_data_m0;
    uint32_t read_data_m1;
    uint32_t scl_ctl[2];
    uint32_t sda_ctl0[2];
    uint32_t sda_ctl1[2];
    uint32_t sda_ctl2[2];
    uint32_t misc_ctl[2];
    uint32_t fifo_m0[16];
    uint32_t fifo_m0_n;
    uint32_t fifo_m1[16];
    uint32_t fifo_m1_n;
    uint32_t queue_start;
    uint32_t reset_cmd;
    int      force_reset_timeout;
    int      force_nack_m0;
    int      force_rd_timeout;
};

static uint32_t fake_rd32(void *ctx, uint32_t off)
{
    struct fake_cci *f = (struct fake_cci *)ctx;
    switch (off) {
    case GCCI_REG_HW_VERSION: return f->hw_ver;
    case GCCI_REG_M0_STATUS: return f->m0_status;
    case GCCI_REG_M1_STATUS: return f->m1_status;
    case GCCI_REG_IRQ_STATUS_0: return f->irq_status_0;
    case GCCI_REG_M0_READ_DATA: return f->read_data_m0;
    case GCCI_REG_M1_READ_DATA: return f->read_data_m1;
    default: return 0u;
    }
}

static void fake_wr32(void *ctx, uint32_t off, uint32_t val)
{
    struct fake_cci *f = (struct fake_cci *)ctx;
    switch (off) {
    case GCCI_REG_IRQ_CLEAR_0:
        f->irq_status_0 &= ~val;
        break;
    case GCCI_REG_RESET_CMD:
        f->reset_cmd = val;
        if (!f->force_reset_timeout)
            f->irq_status_0 |= GCCI_IRQ0_RST_DONE_ACK;
        break;
    case GCCI_REG_M0_SCL_CTL: f->scl_ctl[0] = val; break;
    case GCCI_REG_M0_SDA_CTL_0: f->sda_ctl0[0] = val; break;
    case GCCI_REG_M0_SDA_CTL_1: f->sda_ctl1[0] = val; break;
    case GCCI_REG_M0_SDA_CTL_2: f->sda_ctl2[0] = val; break;
    case GCCI_REG_M0_MISC_CTL: f->misc_ctl[0] = val; break;
    case GCCI_REG_M1_SCL_CTL: f->scl_ctl[1] = val; break;
    case GCCI_REG_M1_SDA_CTL_0: f->sda_ctl0[1] = val; break;
    case GCCI_REG_M1_SDA_CTL_1: f->sda_ctl1[1] = val; break;
    case GCCI_REG_M1_SDA_CTL_2: f->sda_ctl2[1] = val; break;
    case GCCI_REG_M1_MISC_CTL: f->misc_ctl[1] = val; break;
    case GCCI_REG_M0_Q0_LOAD_DATA:
        assert(f->fifo_m0_n < 16u);
        f->fifo_m0[f->fifo_m0_n++] = val;
        break;
    case GCCI_REG_M0_Q0_LOAD_DATA + GCCI_MASTER_QUEUE_STRIDE:
        assert(f->fifo_m1_n < 16u);
        f->fifo_m1[f->fifo_m1_n++] = val;
        break;
    case GCCI_REG_QUEUE_START:
        f->queue_start = val;
        if (!f->force_rd_timeout) {
            if ((val & (1u << 0)) != 0u) {
                f->irq_status_0 |= f->force_nack_m0 ? 0x08000000u : GCCI_IRQ0_M0_RD_DONE;
            }
            if ((val & (1u << 2)) != 0u) {
                f->irq_status_0 |= GCCI_IRQ0_M1_RD_DONE;
            }
        }
        break;
    default:
        break;
    }
}

static void fake_udelay(void *ctx, uint32_t us)
{
    (void)ctx;
    (void)us;
}

struct mock_i2c_target {
    uint32_t master;
    uint8_t  sid7;
    uint8_t  powered;
    uint16_t reg_addr;
    uint16_t reg_val_be;
};

struct mock_cci_engine {
    uint32_t hw_ver;
    uint32_t irq_status_0;
    uint32_t irq_status_1;
    uint32_t scl_ctl[2];
    uint32_t sda_ctl0[2];
    uint32_t sda_ctl1[2];
    uint32_t sda_ctl2[2];
    uint32_t misc_ctl[2];
    uint32_t read_data[2];
    uint32_t fifo[2][16];
    uint32_t cur_word_cnt[2];
    uint32_t exec_word_cnt[2];
    uint32_t master_wedged[2];
    uint32_t reset_count[2];
    uint32_t last_reset_cmd;
    uint32_t elapsed_us;
    uint32_t tx_count;
    struct mock_i2c_target targets[8];
    uint32_t num_targets;
};

static uint32_t mock_rd32(void *ctx, uint32_t off)
{
    struct mock_cci_engine *m = (struct mock_cci_engine *)ctx;
    switch (off) {
    case GCCI_REG_HW_VERSION: return m->hw_ver;
    case GCCI_REG_IRQ_STATUS_0: return m->irq_status_0;
    case GCCI_REG_IRQ_STATUS_1: return m->irq_status_1;
    case GCCI_REG_M0_READ_DATA: return m->read_data[0];
    case GCCI_REG_M1_READ_DATA: return m->read_data[1];
    case GCCI_REG_M0_Q0_CUR_WORD_CNT: return m->cur_word_cnt[0];
    case GCCI_REG_M0_Q0_CUR_WORD_CNT + GCCI_MASTER_QUEUE_STRIDE:
        return m->cur_word_cnt[1];
    case GCCI_REG_M0_STATUS: return m->master_wedged[0] ? 0x10u : 0x0u;
    case GCCI_REG_M1_STATUS: return m->master_wedged[1] ? 0x10u : 0x0u;
    default: return 0u;
    }
}

static void mock_exec_q0(struct mock_cci_engine *m, uint32_t master)
{
    uint32_t n = m->cur_word_cnt[master];
    uint32_t i;
    uint8_t sid7;
    uint16_t reg16;
    uint32_t nbytes;
    const struct mock_i2c_target *hit = (const struct mock_i2c_target *)0;

    if (m->master_wedged[master] != 0u) {
        /* Wedged master refuses to complete until reset command is issued. */
        return;
    }

    assert(m->scl_ctl[master] == ((0x00c9u << 16) | 0x00aeu));
    assert(m->sda_ctl0[master] == ((0x00ccu << 16) | 0x00e7u));
    assert(m->sda_ctl1[master] == ((0x0016u << 16) | 0x00a2u));
    assert(m->sda_ctl2[master] == 0x00e3u);
    assert(m->misc_ctl[master] == ((1u << 8) | (6u << 4) | 3u));

    assert(n == 5u);
    assert(m->exec_word_cnt[master] == 5u);
    assert(m->fifo[master][0] == GCCI_CMD_LOCK);
    assert((m->fifo[master][1] & 0xfu) == GCCI_CMD_SET_PARAM);
    assert((m->fifo[master][2] & 0xffu) == (GCCI_CMD_WRITE_DISABLE_P_BIT | (2u << 4)));
    assert((m->fifo[master][3] & 0xfu) == GCCI_CMD_I2C_READ);
    assert(m->fifo[master][4] == GCCI_CMD_UNLOCK);

    sid7 = (uint8_t)((m->fifo[master][1] >> 4) & 0x7fu);
    reg16 = (uint16_t)((((m->fifo[master][2] >> 8) & 0xffu) << 8) |
                       ((m->fifo[master][2] >> 16) & 0xffu));
    nbytes = (m->fifo[master][3] >> 4) & 0xfu;
    assert(nbytes == 2u);

    m->cur_word_cnt[master] = 0u;
    m->exec_word_cnt[master] = 0u;
    m->tx_count++;

    for (i = 0u; i < m->num_targets; ++i) {
        const struct mock_i2c_target *t = &m->targets[i];
        if (t->master == master && t->sid7 == sid7 && t->reg_addr == reg16) {
            hit = t;
            break;
        }
    }

    if (!hit || hit->powered == 0u) {
        m->master_wedged[master] = 1u;
        m->irq_status_0 |= (master == 0u) ? 0x08000000u : 0x20000000u;
        return;
    }

    /* Pack big-endian 16-bit value into little-endian READ_DATA word:
     * byte 0 (MSB) in bits [7:0], byte 1 (LSB) in bits [15:8], junk in [31:16].
     */
    m->read_data[master] = 0xa55a0000u |
                           (((uint32_t)hit->reg_val_be >> 8) & 0xffu) |
                           (((uint32_t)hit->reg_val_be & 0xffu) << 8);
    m->irq_status_0 |= (master == 0u) ? GCCI_IRQ0_M0_RD_DONE : GCCI_IRQ0_M1_RD_DONE;
}

static void mock_wr32(void *ctx, uint32_t off, uint32_t val)
{
    struct mock_cci_engine *m = (struct mock_cci_engine *)ctx;
    switch (off) {
    case GCCI_REG_IRQ_CLEAR_0:
        m->irq_status_0 &= ~val;
        break;
    case GCCI_REG_IRQ_CLEAR_1:
        m->irq_status_1 &= ~val;
        break;
    case GCCI_REG_RESET_CMD:
        m->last_reset_cmd = val;
        if (val == GCCI_RESET_CMD_M0 || val == GCCI_RESET_CMD_ALL) {
            m->cur_word_cnt[0] = 0u;
            m->exec_word_cnt[0] = 0u;
            m->master_wedged[0] = 0u;
            m->reset_count[0]++;
        }
        if (val == GCCI_RESET_CMD_M1 || val == GCCI_RESET_CMD_ALL) {
            m->cur_word_cnt[1] = 0u;
            m->exec_word_cnt[1] = 0u;
            m->master_wedged[1] = 0u;
            m->reset_count[1]++;
        }
        m->irq_status_0 |= GCCI_IRQ0_RST_DONE_ACK;
        break;
    case GCCI_REG_M0_SCL_CTL:   m->scl_ctl[0] = val; break;
    case GCCI_REG_M0_SDA_CTL_0: m->sda_ctl0[0] = val; break;
    case GCCI_REG_M0_SDA_CTL_1: m->sda_ctl1[0] = val; break;
    case GCCI_REG_M0_SDA_CTL_2: m->sda_ctl2[0] = val; break;
    case GCCI_REG_M0_MISC_CTL:  m->misc_ctl[0] = val; break;
    case GCCI_REG_M1_SCL_CTL:   m->scl_ctl[1] = val; break;
    case GCCI_REG_M1_SDA_CTL_0: m->sda_ctl0[1] = val; break;
    case GCCI_REG_M1_SDA_CTL_1: m->sda_ctl1[1] = val; break;
    case GCCI_REG_M1_SDA_CTL_2: m->sda_ctl2[1] = val; break;
    case GCCI_REG_M1_MISC_CTL:  m->misc_ctl[1] = val; break;
    case GCCI_REG_M0_Q0_LOAD_DATA:
        assert(m->cur_word_cnt[0] < 16u);
        m->fifo[0][m->cur_word_cnt[0]++] = val;
        break;
    case GCCI_REG_M0_Q0_LOAD_DATA + GCCI_MASTER_QUEUE_STRIDE:
        assert(m->cur_word_cnt[1] < 16u);
        m->fifo[1][m->cur_word_cnt[1]++] = val;
        break;
    case GCCI_REG_M0_Q0_EXEC_WORD_CNT:
        m->exec_word_cnt[0] = val;
        break;
    case GCCI_REG_M0_Q0_EXEC_WORD_CNT + GCCI_MASTER_QUEUE_STRIDE:
        m->exec_word_cnt[1] = val;
        break;
    case GCCI_REG_QUEUE_START:
        if ((val & (1u << 0)) != 0u)
            mock_exec_q0(m, 0u);
        if ((val & (1u << 2)) != 0u)
            mock_exec_q0(m, 1u);
        break;
    default:
        break;
    }
}

static void mock_udelay(void *ctx, uint32_t us)
{
    struct mock_cci_engine *m = (struct mock_cci_engine *)ctx;
    m->elapsed_us += us;
}

static void test_mock_cci_sensor_prober(void)
{
    struct mock_cci_engine cci0, cci1;
    struct gcci_io io0, io1;
    struct gcci_probe_result pr;
    struct gcci_sensor_probe_res sres;
    uint16_t val16 = 0u;
    uint32_t irq0 = 0u;
    const struct gcam_sensor_desc *imx906 = gcam_sensor_get(0u);
    const struct gcam_sensor_desc *imx355 = gcam_sensor_get(1u);
    const struct gcam_sensor_desc *ov02b = gcam_sensor_get(2u);

    assert(sizeof(struct gcci_sensor_probe_res) == 20u);
    assert(imx906 && imx355 && ov02b);
    assert(gcam_validate_ace5_sensor_table() == 0);

    /* Configure CCI0 (IMX906 on M1, IMX355 on M0) */
    memset(&cci0, 0, sizeof(cci0));
    cci0.hw_ver = 0x10020009u;
    cci0.targets[0].master = imx906->cci_master; /* M1 */
    cci0.targets[0].sid7 = imx906->sensor_sid7;    /* 0x10 */
    cci0.targets[0].powered = 1u;
    cci0.targets[0].reg_addr = imx906->chip_id_reg; /* 0x0016 */
    cci0.targets[0].reg_val_be = imx906->expected_chip_id; /* 0x0906 */

    cci0.targets[1].master = imx906->cci_master; /* M1 */
    cci0.targets[1].sid7 = imx906->eeprom_sid7;    /* 0x50 */
    cci0.targets[1].powered = 1u;
    cci0.targets[1].reg_addr = 0x0000u;
    cci0.targets[1].reg_val_be = 0x4135u;

    cci0.targets[2].master = imx355->cci_master; /* M0 */
    cci0.targets[2].sid7 = imx355->sensor_sid7;    /* 0x1a */
    cci0.targets[2].powered = 1u;
    cci0.targets[2].reg_addr = imx355->chip_id_reg; /* 0x0016 */
    cci0.targets[2].reg_val_be = imx355->expected_chip_id; /* 0x0355 */

    cci0.targets[3].master = imx355->cci_master; /* M0 */
    cci0.targets[3].sid7 = imx355->eeprom_sid7;    /* 0x51 */
    cci0.targets[3].powered = 1u;
    cci0.targets[3].reg_addr = 0x0000u;
    cci0.targets[3].reg_val_be = 0x3355u;
    cci0.num_targets = 4u;

    io0.ctx = &cci0;
    io0.rd32 = mock_rd32;
    io0.wr32 = mock_wr32;
    io0.udelay = mock_udelay;

    /* Configure CCI1 (OV02B on M0) */
    memset(&cci1, 0, sizeof(cci1));
    cci1.hw_ver = 0x10020009u;
    cci1.targets[0].master = ov02b->cci_master; /* M0 */
    cci1.targets[0].sid7 = ov02b->sensor_sid7;    /* 0x3c */
    cci1.targets[0].powered = 1u;
    cci1.targets[0].reg_addr = ov02b->chip_id_reg; /* 0x0002 */
    cci1.targets[0].reg_val_be = ov02b->expected_chip_id; /* 0x002b */

    cci1.targets[1].master = ov02b->cci_master; /* M0 */
    cci1.targets[1].sid7 = ov02b->eeprom_sid7;    /* 0x52 */
    cci1.targets[1].powered = 1u;
    cci1.targets[1].reg_addr = 0x0000u;
    cci1.targets[1].reg_val_be = 0x020bu;
    cci1.num_targets = 2u;

    io1.ctx = &cci1;
    io1.rd32 = mock_rd32;
    io1.wr32 = mock_wr32;
    io1.udelay = mock_udelay;

    assert(gcci_probe_controller(&io0, 1000u, &pr) == GCCI_OK);
    assert(gcci_probe_controller(&io1, 1000u, &pr) == GCCI_OK);

    /* 1. IMX906 (0x0906 @ 0x0016, CCI0 M1) + EEPROM */
    assert(gcci_probe_sensor_and_eeprom(&io0, imx906->cci_master,
                                        imx906->sensor_sid7, imx906->chip_id_reg,
                                        imx906->eeprom_sid7, 1000u, &sres) == GCCI_OK);
    assert(sres.sensor_rc == GCCI_OK);
    assert(sres.eeprom_rc == GCCI_OK);
    assert(sres.chip_id == 0x0906u);
    assert(sres.eeprom_head == 0x4135u);
    assert((sres.irq0_sensor & GCCI_IRQ0_M1_RD_DONE) != 0u);
    assert((sres.irq0_eeprom & GCCI_IRQ0_M1_RD_DONE) != 0u);

    /* 2. IMX355 (0x0355 @ 0x0016, CCI0 M0) + EEPROM */
    assert(gcci_probe_sensor_and_eeprom(&io0, imx355->cci_master,
                                        imx355->sensor_sid7, imx355->chip_id_reg,
                                        imx355->eeprom_sid7, 1000u, &sres) == GCCI_OK);
    assert(sres.sensor_rc == GCCI_OK);
    assert(sres.eeprom_rc == GCCI_OK);
    assert(sres.chip_id == 0x0355u);
    assert(sres.eeprom_head == 0x3355u);
    assert((sres.irq0_sensor & GCCI_IRQ0_M0_RD_DONE) != 0u);
    assert((sres.irq0_eeprom & GCCI_IRQ0_M0_RD_DONE) != 0u);

    /* 3. OV02B (0x002b @ 0x0002, CCI1 M0) + EEPROM */
    assert(gcci_probe_sensor_and_eeprom(&io1, ov02b->cci_master,
                                        ov02b->sensor_sid7, ov02b->chip_id_reg,
                                        ov02b->eeprom_sid7, 1000u, &sres) == GCCI_OK);
    assert(sres.sensor_rc == GCCI_OK);
    assert(sres.eeprom_rc == GCCI_OK);
    assert(sres.chip_id == 0x002bu);
    assert(sres.eeprom_head == 0x020bu);
    assert((sres.irq0_sensor & GCCI_IRQ0_M0_RD_DONE) != 0u);
    assert((sres.irq0_eeprom & GCCI_IRQ0_M0_RD_DONE) != 0u);

    /* 4. Sensor-only probe (eeprom_sid7 == 0) */
    assert(gcci_probe_sensor_and_eeprom(&io1, ov02b->cci_master,
                                        ov02b->sensor_sid7, ov02b->chip_id_reg,
                                        0u, 1000u, &sres) == GCCI_OK);
    assert(sres.sensor_rc == GCCI_OK);
    assert(sres.eeprom_rc == GCCI_OK);
    assert(sres.chip_id == 0x002bu);
    assert(sres.eeprom_head == 0u);
    assert(sres.irq0_eeprom == 0u);

    /* 5. Clean NACK recovery on unpowered sensor + EEPROM (CCI0 M1) */
    cci0.targets[0].powered = 0u;
    cci0.targets[1].powered = 0u;
    cci0.elapsed_us = 0u;
    cci0.reset_count[1] = 0u;
    assert(gcci_probe_sensor_and_eeprom(&io0, imx906->cci_master,
                                        imx906->sensor_sid7, imx906->chip_id_reg,
                                        imx906->eeprom_sid7, 1000u, &sres) == GCCI_ERR_NACK);
    assert(sres.sensor_rc == GCCI_ERR_NACK);
    assert(sres.eeprom_rc == GCCI_ERR_NACK);
    assert(sres.chip_id == 0u);
    assert(sres.eeprom_head == 0u);
    assert((sres.irq0_sensor & GCCI_IRQ0_M1_ERROR) != 0u);
    assert((sres.irq0_eeprom & GCCI_IRQ0_M1_ERROR) != 0u);
    assert(cci0.reset_count[1] == 2u);
    assert(cci0.last_reset_cmd == GCCI_RESET_CMD_M1);
    assert(cci0.master_wedged[1] == 0u);
    assert(cci0.elapsed_us == 0u);

    /* Verify CCI0 M1 is NOT stuck after NACK and succeeds once powered */
    cci0.targets[0].powered = 1u;
    cci0.targets[1].powered = 1u;
    assert(gcci_probe_i2c_reg16_be(&io0, 1u, 0x10u, 0x0016u, 1000u, &val16, &irq0) == GCCI_OK);
    assert(val16 == 0x0906u);

    /* 6. Clean NACK recovery on M0 when sensor is unpowered but EEPROM responds */
    cci0.targets[2].powered = 0u;
    cci0.reset_count[0] = 0u;
    cci0.elapsed_us = 0u;
    assert(gcci_probe_sensor_and_eeprom(&io0, imx355->cci_master,
                                        imx355->sensor_sid7, imx355->chip_id_reg,
                                        imx355->eeprom_sid7, 1000u, &sres) == GCCI_ERR_NACK);
    assert(sres.sensor_rc == GCCI_ERR_NACK);
    assert(sres.eeprom_rc == GCCI_OK);
    assert(sres.chip_id == 0u);
    assert(sres.eeprom_head == 0x3355u);
    assert((sres.irq0_sensor & GCCI_IRQ0_M0_ERROR) != 0u);
    assert(cci0.reset_count[0] == 1u);
    assert(cci0.last_reset_cmd == GCCI_RESET_CMD_M0);
    assert(cci0.master_wedged[0] == 0u);
    assert(cci0.elapsed_us == 0u);

    /* Re-power IMX355 and verify M0 reads cleanly */
    cci0.targets[2].powered = 1u;
    assert(gcci_probe_i2c_reg16_be(&io0, 0u, 0x1au, 0x0016u, 1000u, &val16, &irq0) == GCCI_OK);
    assert(val16 == 0x0355u);

    /* 7. Bounds / argument validation */
    val16 = 0x1234u;
    assert(gcci_probe_i2c_reg16_be((const struct gcci_io *)0, 0u, 0x10u, 0x0016u, 1000u, &val16, &irq0) == GCCI_ERR_INVAL);
    assert(gcci_probe_i2c_reg16_be(&io0, 0u, 0x10u, 0x0016u, 1000u, (uint16_t *)0, &irq0) == GCCI_ERR_INVAL);
    assert(gcci_probe_i2c_reg16_be(&io0, 2u, 0x10u, 0x0016u, 1000u, &val16, &irq0) == GCCI_ERR_INVAL);
    assert(val16 == 0u);
    assert(gcci_probe_i2c_reg16_be(&io0, 0u, 0x00u, 0x0016u, 1000u, &val16, &irq0) == GCCI_ERR_INVAL);
    assert(gcci_probe_i2c_reg16_be(&io0, 0u, 0x80u, 0x0016u, 1000u, &val16, &irq0) == GCCI_ERR_INVAL);

    assert(gcci_probe_sensor_and_eeprom(&io0, 0u, 0x10u, 0x0016u, 0x50u, 1000u,
                                        (struct gcci_sensor_probe_res *)0) == GCCI_ERR_INVAL);
    assert(gcci_probe_sensor_and_eeprom((const struct gcci_io *)0, 0u, 0x10u, 0x0016u,
                                        0x50u, 1000u, &sres) == GCCI_ERR_INVAL);
    assert(gcci_probe_sensor_and_eeprom(&io0, 2u, 0x10u, 0x0016u, 0x50u, 1000u, &sres) == GCCI_ERR_INVAL);
    assert(gcci_probe_sensor_and_eeprom(&io0, 0u, 0x00u, 0x0016u, 0x50u, 1000u, &sres) == GCCI_ERR_INVAL);
    assert(gcci_probe_sensor_and_eeprom(&io0, 0u, 0x80u, 0x0016u, 0x50u, 1000u, &sres) == GCCI_ERR_INVAL);
    assert(gcci_probe_sensor_and_eeprom(&io0, 0u, 0x10u, 0x0016u, 0x80u, 1000u, &sres) == GCCI_ERR_INVAL);
    assert(gcci_reset_master(&io0, 2u, 1000u, &irq0) == GCCI_ERR_INVAL);
}

int main(void)
{
    struct fake_cci fc;
    struct gcci_io io;
    struct gcci_probe_result pr;
    struct gcci_clk_params pstd, pfast;
    uint32_t rd_word = 0u;
    uint32_t irq0 = 0u;

    assert(gcci_ctrl_phys_base(0u) == UINT64_C(0x0ac15000));
    assert(gcci_ctrl_phys_base(1u) == UINT64_C(0x0ac16000));
    assert(gcci_ctrl_phys_base(2u) == UINT64_C(0x0ac17000));
    assert(gcci_ctrl_phys_base(3u) == 0u);

    memset(&fc, 0, sizeof(fc));
    fc.hw_ver = 0x10020009u;
    fc.m0_status = 0x1u;
    fc.m1_status = 0x2u;
    io.ctx = &fc;
    io.rd32 = fake_rd32;
    io.wr32 = fake_wr32;
    io.udelay = fake_udelay;

    assert(gcci_probe_controller(&io, 1000u, &pr) == GCCI_OK);
    assert(pr.hw_version == 0x10020009u);
    assert(pr.reset_rc == GCCI_OK);
    assert((pr.reset_irq0 & GCCI_IRQ0_RST_DONE_ACK) != 0u);
    assert(fc.reset_cmd == GCCI_RESET_CMD_ALL);
    assert(pr.m0_status == 0x1u && pr.m1_status == 0x2u);

    /* Unpowered / bus-dead controller must fail with GCCI_ERR_IO */
    fc.hw_ver = 0u;
    assert(gcci_probe_controller(&io, 1000u, &pr) == GCCI_ERR_IO);
    fc.hw_ver = 0xffffffffu;
    assert(gcci_probe_controller(&io, 1000u, &pr) == GCCI_ERR_IO);

    /* Reset timeout */
    fc.hw_ver = 0x10020009u;
    fc.force_reset_timeout = 1;
    assert(gcci_probe_controller(&io, 200u, &pr) == GCCI_ERR_TIMEOUT);
    fc.force_reset_timeout = 0;

    /* Timing configuration M0 std + M1 fast */
    pstd = gcci_ace5_timing_std_100k();
    pfast = gcci_ace5_timing_fast_400k();
    assert(gcci_configure_timing(&io, 0u, &pstd) == GCCI_OK);
    assert(gcci_configure_timing(&io, 1u, &pfast) == GCCI_OK);
    assert(gcci_configure_timing(&io, 2u, &pstd) == GCCI_ERR_INVAL);
    assert(fc.scl_ctl[0] == ((0x00c9u << 16) | 0x00aeu));
    assert(fc.sda_ctl0[0] == ((0x00ccu << 16) | 0x00e7u));
    assert(fc.misc_ctl[0] == ((1u << 8) | (6u << 4) | 3u));
    assert(fc.scl_ctl[1] == ((0x0026u << 16) | 0x0038u));

    /* I2C 16-bit register read on M0 (2 bytes, chip ID 0x0906) */
    fc.read_data_m0 = 0xffff0609u;
    assert(gcci_i2c_read_reg16(&io, 0u, 0x10u, 0x0016u, 2u, &rd_word, 1000u, &irq0) == GCCI_OK);
    assert(rd_word == 0x00000609u);
    assert(fc.fifo_m0_n == 5u);
    assert(fc.fifo_m0[0] == GCCI_CMD_LOCK);
    assert(fc.fifo_m0[1] == (GCCI_CMD_SET_PARAM | (0x10u << 4) | (1u << 16)));
    assert(fc.fifo_m0[2] == (GCCI_CMD_WRITE_DISABLE_P_BIT | (2u << 4) | (0x00u << 8) | (0x16u << 16)));
    assert(fc.fifo_m0[3] == (GCCI_CMD_I2C_READ | (2u << 4)));
    assert(fc.fifo_m0[4] == GCCI_CMD_UNLOCK);
    assert(fc.queue_start == 1u);

    /* I2C read on M1 */
    fc.read_data_m1 = 0x44332211u;
    assert(gcci_i2c_read_reg16(&io, 1u, 0x50u, 0x1234u, 4u, &rd_word, 1000u, &irq0) == GCCI_OK);
    assert(rd_word == 0x44332211u);
    assert(fc.fifo_m1_n == 5u);
    assert(fc.queue_start == 4u);

    /* NACK error */
    fc.fifo_m0_n = 0u;
    fc.force_nack_m0 = 1;
    assert(gcci_i2c_read_reg16(&io, 0u, 0x50u, 0x0000u, 2u, &rd_word, 1000u, &irq0) == GCCI_ERR_NACK);
    fc.force_nack_m0 = 0;

    /* Timeout error */
    fc.fifo_m0_n = 0u;
    fc.force_rd_timeout = 1;
    assert(gcci_i2c_read_reg16(&io, 0u, 0x50u, 0x0000u, 2u, &rd_word, 200u, &irq0) == GCCI_ERR_TIMEOUT);
    fc.force_rd_timeout = 0;

    /* Invalid args */
    assert(gcci_i2c_read_reg16(&io, 2u, 0x50u, 0x0000u, 2u, &rd_word, 200u, &irq0) == GCCI_ERR_INVAL);
    assert(gcci_i2c_read_reg16(&io, 0u, 0x00u, 0x0000u, 2u, &rd_word, 200u, &irq0) == GCCI_ERR_INVAL);
    assert(gcci_i2c_read_reg16(&io, 0u, 0x80u, 0x0000u, 2u, &rd_word, 200u, &irq0) == GCCI_ERR_INVAL);
    assert(gcci_i2c_read_reg16(&io, 0u, 0x50u, 0x0000u, 0u, &rd_word, 200u, &irq0) == GCCI_ERR_INVAL);
    assert(gcci_i2c_read_reg16(&io, 0u, 0x50u, 0x0000u, 5u, &rd_word, 200u, &irq0) == GCCI_ERR_INVAL);

    test_mock_cci_sensor_prober();

    printf("ios16_camera_cci: ALL PASS\n");
    return 0;
}
