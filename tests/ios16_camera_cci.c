/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Unit tests for ios16/camera/giulia_camera_cci.h (Titan 880 CCI0/1/2).
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "giulia_camera_cci.h"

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
    assert(gcci_i2c_read_reg16(&io, 0u, 0x80u, 0x0000u, 2u, &rd_word, 200u, &irq0) == GCCI_ERR_INVAL);
    assert(gcci_i2c_read_reg16(&io, 0u, 0x50u, 0x0000u, 0u, &rd_word, 200u, &irq0) == GCCI_ERR_INVAL);
    assert(gcci_i2c_read_reg16(&io, 0u, 0x50u, 0x0000u, 5u, &rd_word, 200u, &irq0) == GCCI_ERR_INVAL);

    printf("ios16_camera_cci: ALL PASS\n");
    return 0;
}
