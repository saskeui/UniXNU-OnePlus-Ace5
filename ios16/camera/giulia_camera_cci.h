/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SM8650 (OnePlus Ace 5 / giulia) Titan 880 Camera Control Interface (CCI0/1/2)
 * pure-C register map, timing configuration, and read-only I2C probe helpers.
 *
 * Register offsets and timing values derived directly from Ace 5 stock DT
 * (qcom,cci0@ac15000 / cci1@ac16000 / cci2@ac17000) and OnePlusOSS SM8650
 * camera-kernel (cam_cci_hwreg.h / cam_cci_core.c / camcc-pineapple.c).
 *
 * Strictly integer-only (-mgeneral-regs-only, zero float/NEON), Gunyah EL2
 * safe (single-register volatile 32-bit MMIO accesses via callbacks).
 */
#ifndef GIULIA_CAMERA_CCI_H
#define GIULIA_CAMERA_CCI_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
#define GCCI_CAST(T, x) static_cast<T>(x)
#else
#define GCCI_CAST(T, x) ((T)(x))
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Physical MMIO bases from Ace 5 runtime.dts (0x1000 each, inside Titan Top GDSC) */
#define GCCI_MAX_CTRL                  3u
#define GCCI_MMIO_SIZE                 0x1000u
#define GCCI_BASE_CCI0                 UINT64_C(0x0ac15000)
#define GCCI_BASE_CCI1                 UINT64_C(0x0ac16000)
#define GCCI_BASE_CCI2                 UINT64_C(0x0ac17000)

/* CAM_CC (0x0ade0000) CCI clock offsets from camcc-pineapple.c */
#define GCCI_CAMCC_CCI0_CMD_RCGR       0x131ccu
#define GCCI_CAMCC_CCI0_CFG_RCGR       0x131d0u
#define GCCI_CAMCC_CCI0_CBCR           0x131e4u
#define GCCI_CAMCC_CCI1_CMD_RCGR       0x131e8u
#define GCCI_CAMCC_CCI1_CFG_RCGR       0x131ecu
#define GCCI_CAMCC_CCI1_CBCR           0x13200u
#define GCCI_CAMCC_CCI2_CMD_RCGR       0x13204u
#define GCCI_CAMCC_CCI2_CFG_RCGR       0x13208u
#define GCCI_CAMCC_CCI2_CBCR           0x1321cu

/* CCI register offsets (cam_cci_hwreg.h) */
#define GCCI_REG_HW_VERSION            0x0000u
#define GCCI_REG_RESET_CMD             0x0004u
#define GCCI_REG_QUEUE_START           0x0008u
#define GCCI_REG_HALT_REQ              0x0034u

#define GCCI_REG_M0_SCL_CTL            0x0100u
#define GCCI_REG_M0_SDA_CTL_0          0x0104u
#define GCCI_REG_M0_SDA_CTL_1          0x0108u
#define GCCI_REG_M0_SDA_CTL_2          0x010cu
#define GCCI_REG_M0_MISC_CTL           0x0110u
#define GCCI_REG_M0_STATUS             0x0114u
#define GCCI_REG_M0_READ_DATA          0x0118u
#define GCCI_REG_M0_READ_BUF_LEVEL     0x011cu
#define GCCI_REG_M0_RD_THRESHOLD       0x0120u

#define GCCI_REG_M1_SCL_CTL            0x0200u
#define GCCI_REG_M1_SDA_CTL_0          0x0204u
#define GCCI_REG_M1_SDA_CTL_1          0x0208u
#define GCCI_REG_M1_SDA_CTL_2          0x020cu
#define GCCI_REG_M1_MISC_CTL           0x0210u
#define GCCI_REG_M1_STATUS             0x0214u
#define GCCI_REG_M1_READ_DATA          0x0218u
#define GCCI_REG_M1_READ_BUF_LEVEL     0x021cu
#define GCCI_REG_M1_RD_THRESHOLD       0x0220u

/* Master 0 / Queue 0 registers (Master 1 Q0 is +0x200) */
#define GCCI_REG_M0_Q0_EXEC_WORD_CNT   0x0300u
#define GCCI_REG_M0_Q0_CUR_WORD_CNT    0x0304u
#define GCCI_REG_M0_Q0_CUR_CMD         0x0308u
#define GCCI_REG_M0_Q0_REPORT_STATUS   0x030cu
#define GCCI_REG_M0_Q0_LOAD_DATA       0x0310u
#define GCCI_MASTER_QUEUE_STRIDE       0x0200u

/* IRQ control / status registers */
#define GCCI_REG_IRQ_GLOBAL_CLEAR      0x0c00u
#define GCCI_REG_IRQ_MASK_0            0x0c04u
#define GCCI_REG_IRQ_CLEAR_0           0x0c08u
#define GCCI_REG_IRQ_STATUS_0          0x0c0cu
#define GCCI_REG_IRQ_MASK_1            0x0c10u
#define GCCI_REG_IRQ_CLEAR_1           0x0c14u
#define GCCI_REG_IRQ_STATUS_1          0x0c18u

/* Reset and IRQ status bitmasks */
#define GCCI_RESET_CMD_ALL             0x0f73f3f7u
#define GCCI_RESET_CMD_M0              0x000003f1u
#define GCCI_RESET_CMD_M1              0x0003f001u
#define GCCI_IRQ0_RST_DONE_ACK         0x01000000u
#define GCCI_IRQ0_M0_RD_DONE           0x00000001u
#define GCCI_IRQ0_M0_Q0_REPORT         0x00000010u
#define GCCI_IRQ0_M0_ERROR             0x18000ee6u
#define GCCI_IRQ0_M1_RD_DONE           0x00001000u
#define GCCI_IRQ0_M1_Q0_REPORT         0x00010000u
#define GCCI_IRQ0_M1_ERROR             0x60ee6000u
#define GCCI_IRQ0_M0_ALL               0x1a000ff7u
#define GCCI_IRQ0_M1_ALL               0x64ff7000u
#define GCCI_IRQ1_M0_ALL               0x000f0000u
#define GCCI_IRQ1_M1_ALL               0x00f00000u

/* CCI hardware FIFO command opcodes (low 4 bits of LOAD_DATA word) */
#define GCCI_CMD_SET_PARAM             0x1u
#define GCCI_CMD_WAIT                  0x2u
#define GCCI_CMD_WAIT_SYNC             0x3u
#define GCCI_CMD_WAIT_GPIO_EVENT       0x4u
#define GCCI_CMD_I2C_READ              0x5u
#define GCCI_CMD_I2C_WRITE             0x6u
#define GCCI_CMD_I2C_WRITE_ASYNC       0x7u
#define GCCI_CMD_GPIO_OUT              0x8u
#define GCCI_CMD_I2C_STOP              0x9u
#define GCCI_CMD_WAIT_REPORT           0xau
#define GCCI_CMD_WRITE_DISABLE_P_BIT   0xbu
#define GCCI_CMD_LOCK                  0xcu
#define GCCI_CMD_UNLOCK                0xdu

/* Error codes */
#define GCCI_OK                        0
#define GCCI_ERR_INVAL                 (-22)
#define GCCI_ERR_TIMEOUT               (-110)
#define GCCI_ERR_NACK                  (-6)
#define GCCI_ERR_IO                    (-5)

struct gcci_clk_params {
    uint16_t hw_thigh;
    uint16_t hw_tlow;
    uint16_t hw_tsu_sto;
    uint16_t hw_tsu_sta;
    uint16_t hw_thd_dat;
    uint16_t hw_thd_sta;
    uint16_t hw_tbuf;
    uint8_t  hw_scl_stretch_en;
    uint8_t  hw_trdhld;
    uint8_t  hw_tsp;
    uint8_t  reserved0;
};

/* Ace 5 DT standard mode (100 kHz @ 37.5 MHz cci_clk_src) */
static inline struct gcci_clk_params gcci_ace5_timing_std_100k(void)
{
    struct gcci_clk_params p;
    p.hw_thigh = 0x00c9u;
    p.hw_tlow = 0x00aeu;
    p.hw_tsu_sto = 0x00ccu;
    p.hw_tsu_sta = 0x00e7u;
    p.hw_thd_dat = 0x0016u;
    p.hw_thd_sta = 0x00a2u;
    p.hw_tbuf = 0x00e3u;
    p.hw_scl_stretch_en = 1u;
    p.hw_trdhld = 6u;
    p.hw_tsp = 3u;
    p.reserved0 = 0u;
    return p;
}

/* Ace 5 DT fast mode (400 kHz @ 37.5 MHz cci_clk_src) */
static inline struct gcci_clk_params gcci_ace5_timing_fast_400k(void)
{
    struct gcci_clk_params p;
    p.hw_thigh = 0x0026u;
    p.hw_tlow = 0x0038u;
    p.hw_tsu_sto = 0x0028u;
    p.hw_tsu_sta = 0x0028u;
    p.hw_thd_dat = 0x0016u;
    p.hw_thd_sta = 0x0023u;
    p.hw_tbuf = 0x003eu;
    p.hw_scl_stretch_en = 1u;
    p.hw_trdhld = 6u;
    p.hw_tsp = 3u;
    p.reserved0 = 0u;
    return p;
}

struct gcci_io {
    void    *ctx;
    uint32_t (*rd32)(void *ctx, uint32_t off);
    void     (*wr32)(void *ctx, uint32_t off, uint32_t val);
    void     (*udelay)(void *ctx, uint32_t us);
};

struct gcci_probe_result {
    uint32_t hw_version;
    uint32_t reset_irq0;
    int32_t  reset_rc;
    uint32_t m0_status;
    uint32_t m1_status;
};

struct gcci_sensor_probe_res {
    uint16_t chip_id;
    uint16_t eeprom_head;
    uint32_t irq0_sensor;
    uint32_t irq0_eeprom;
    int32_t  sensor_rc;
    int32_t  eeprom_rc;
};

static inline uint64_t gcci_ctrl_phys_base(uint32_t ctrl_idx)
{
    switch (ctrl_idx) {
    case 0u: return GCCI_BASE_CCI0;
    case 1u: return GCCI_BASE_CCI1;
    case 2u: return GCCI_BASE_CCI2;
    default: return 0u;
    }
}

static inline void gcci_clear_all_irqs(const struct gcci_io *io)
{
    io->wr32(io->ctx, GCCI_REG_IRQ_CLEAR_0, 0xffffffffu);
    io->wr32(io->ctx, GCCI_REG_IRQ_CLEAR_1, 0xffffffffu);
    io->wr32(io->ctx, GCCI_REG_IRQ_GLOBAL_CLEAR, 1u);
}

static inline void gcci_clear_master_irqs(const struct gcci_io *io, uint32_t master)
{
    if (!io || !io->wr32 || master > 1u)
        return;
    io->wr32(io->ctx, GCCI_REG_IRQ_CLEAR_0,
             (master == 0u) ? GCCI_IRQ0_M0_ALL : GCCI_IRQ0_M1_ALL);
    io->wr32(io->ctx, GCCI_REG_IRQ_CLEAR_1,
             (master == 0u) ? GCCI_IRQ1_M0_ALL : GCCI_IRQ1_M1_ALL);
    io->wr32(io->ctx, GCCI_REG_IRQ_GLOBAL_CLEAR, 1u);
}

static inline int gcci_reset_mask(const struct gcci_io *io,
                                  uint32_t reset_mask,
                                  uint32_t irq0_clear_mask,
                                  uint32_t irq1_clear_mask,
                                  uint32_t timeout_us,
                                  uint32_t *irq0_out)
{
    uint32_t waited = 0u;
    uint32_t st = 0u;
    uint32_t step;

    if (!io || !io->rd32 || !io->wr32 || !io->udelay)
        return GCCI_ERR_INVAL;

    io->wr32(io->ctx, GCCI_REG_IRQ_CLEAR_0,
             irq0_clear_mask | GCCI_IRQ0_RST_DONE_ACK);
    io->wr32(io->ctx, GCCI_REG_IRQ_CLEAR_1, irq1_clear_mask);
    io->wr32(io->ctx, GCCI_REG_IRQ_GLOBAL_CLEAR, 1u);
    io->wr32(io->ctx, GCCI_REG_RESET_CMD, reset_mask);

    for (;;) {
        st = io->rd32(io->ctx, GCCI_REG_IRQ_STATUS_0);
        if ((st & GCCI_IRQ0_RST_DONE_ACK) != 0u) {
            if (irq0_out)
                *irq0_out = st;
            io->wr32(io->ctx, GCCI_REG_IRQ_CLEAR_0,
                     irq0_clear_mask | GCCI_IRQ0_RST_DONE_ACK);
            io->wr32(io->ctx, GCCI_REG_IRQ_CLEAR_1, irq1_clear_mask);
            io->wr32(io->ctx, GCCI_REG_IRQ_GLOBAL_CLEAR, 1u);
            return GCCI_OK;
        }
        if (waited >= timeout_us)
            break;
        step = ((timeout_us - waited) < 50u) ? (timeout_us - waited) : 50u;
        io->udelay(io->ctx, step);
        waited += step;
    }

    if (irq0_out)
        *irq0_out = st;
    return GCCI_ERR_TIMEOUT;
}

static inline int gcci_reset_all(const struct gcci_io *io, uint32_t timeout_us,
                                 uint32_t *irq0_out)
{
    return gcci_reset_mask(io, GCCI_RESET_CMD_ALL, 0xffffffffu, 0xffffffffu,
                           timeout_us, irq0_out);
}

static inline int gcci_reset_master(const struct gcci_io *io, uint32_t master,
                                    uint32_t timeout_us, uint32_t *irq0_out)
{
    if (master > 1u)
        return GCCI_ERR_INVAL;
    return gcci_reset_mask(
        io,
        (master == 0u) ? GCCI_RESET_CMD_M0 : GCCI_RESET_CMD_M1,
        (master == 0u) ? GCCI_IRQ0_M0_ALL : GCCI_IRQ0_M1_ALL,
        (master == 0u) ? GCCI_IRQ1_M0_ALL : GCCI_IRQ1_M1_ALL,
        timeout_us, irq0_out);
}

static inline int gcci_configure_timing(const struct gcci_io *io, uint32_t master,
                                        const struct gcci_clk_params *p)
{
    uint32_t base;
    if (!io || !io->wr32 || !p || master > 1u)
        return GCCI_ERR_INVAL;
    base = (master == 0u) ? GCCI_REG_M0_SCL_CTL : GCCI_REG_M1_SCL_CTL;
    io->wr32(io->ctx, base + 0x00u, (GCCI_CAST(uint32_t, p->hw_thigh) << 16) | GCCI_CAST(uint32_t, p->hw_tlow));
    io->wr32(io->ctx, base + 0x04u, (GCCI_CAST(uint32_t, p->hw_tsu_sto) << 16) | GCCI_CAST(uint32_t, p->hw_tsu_sta));
    io->wr32(io->ctx, base + 0x08u, (GCCI_CAST(uint32_t, p->hw_thd_dat) << 16) | GCCI_CAST(uint32_t, p->hw_thd_sta));
    io->wr32(io->ctx, base + 0x0cu, GCCI_CAST(uint32_t, p->hw_tbuf));
    io->wr32(io->ctx, base + 0x10u,
             (GCCI_CAST(uint32_t, p->hw_scl_stretch_en) << 8) |
             (GCCI_CAST(uint32_t, p->hw_trdhld) << 4) |
             GCCI_CAST(uint32_t, p->hw_tsp));
    return GCCI_OK;
}

static inline int gcci_probe_controller(const struct gcci_io *io,
                                        uint32_t reset_timeout_us,
                                        struct gcci_probe_result *out)
{
    uint32_t irq0 = 0u;
    int rc;

    if (!io || !io->rd32 || !io->wr32 || !io->udelay || !out)
        return GCCI_ERR_INVAL;

    out->hw_version = io->rd32(io->ctx, GCCI_REG_HW_VERSION);
    out->reset_irq0 = 0u;
    out->reset_rc = GCCI_OK;
    out->m0_status = 0u;
    out->m1_status = 0u;

    if (out->hw_version == 0u || out->hw_version == 0xffffffffu)
        return GCCI_ERR_IO;

    rc = gcci_reset_all(io, reset_timeout_us, &irq0);
    out->reset_irq0 = irq0;
    out->reset_rc = GCCI_CAST(int32_t, rc);
    out->m0_status = io->rd32(io->ctx, GCCI_REG_M0_STATUS);
    out->m1_status = io->rd32(io->ctx, GCCI_REG_M1_STATUS);
    return rc;
}

/* Read 1..4 bytes from a 16-bit big-endian register address over CCI M0/M1 Q0.
 * sid7 is the 7-bit I2C slave address (e.g., 0x50 for 0xA0 EEPROM, 0x10 for IMX).
 * Returns raw little-endian FIFO word in *word_out (byte 0 in bits [7:0]).
 */
static inline int gcci_i2c_read_reg16(const struct gcci_io *io, uint32_t master,
                                      uint8_t sid7, uint16_t reg_addr,
                                      uint32_t nbytes, uint32_t *word_out,
                                      uint32_t timeout_us, uint32_t *irq0_out)
{
    uint32_t qoff, load_reg, rd_data_reg, rd_done_mask, err_mask, start_bit;
    uint32_t waited = 0u, st = 0u, word = 0u, mask, cur_cnt, step;

    if (!io || !io->rd32 || !io->wr32 || !io->udelay || !word_out)
        return GCCI_ERR_INVAL;
    if (master > 1u || sid7 == 0u || sid7 > 0x7fu || nbytes == 0u || nbytes > 4u)
        return GCCI_ERR_INVAL;

    *word_out = 0u;
    mask = (nbytes == 4u) ? 0xffffffffu : ((1u << (nbytes * 8u)) - 1u);
    qoff = master * GCCI_MASTER_QUEUE_STRIDE;
    load_reg = GCCI_REG_M0_Q0_LOAD_DATA + qoff;
    rd_data_reg = (master == 0u) ? GCCI_REG_M0_READ_DATA : GCCI_REG_M1_READ_DATA;
    rd_done_mask = (master == 0u) ? GCCI_IRQ0_M0_RD_DONE : GCCI_IRQ0_M1_RD_DONE;
    err_mask = (master == 0u) ? GCCI_IRQ0_M0_ERROR : GCCI_IRQ0_M1_ERROR;
    start_bit = (master == 0u) ? (1u << 0) : (1u << 2);

    gcci_clear_master_irqs(io, master);

    /* 1. LOCK + SET_PARAM (sid7 << 4, retries=1 << 16, id_map=0 << 18) */
    io->wr32(io->ctx, load_reg, GCCI_CMD_LOCK);
    io->wr32(io->ctx, load_reg,
             GCCI_CMD_SET_PARAM | (GCCI_CAST(uint32_t, sid7) << 4) | (1u << 16));
    /* 2. WRITE_DISABLE_P_BIT with 2-byte big-endian register address (len=2 in bits 7:4) */
    io->wr32(io->ctx, load_reg,
             GCCI_CMD_WRITE_DISABLE_P_BIT | (2u << 4) |
             ((GCCI_CAST(uint32_t, reg_addr >> 8) & 0xffu) << 8) |
             ((GCCI_CAST(uint32_t, reg_addr) & 0xffu) << 16));
    /* 3. READ nbytes + UNLOCK */
    io->wr32(io->ctx, load_reg, GCCI_CMD_I2C_READ | (nbytes << 4));
    io->wr32(io->ctx, load_reg, GCCI_CMD_UNLOCK);

    /* Program EXEC_WORD_CNT from CUR_WORD_CNT (5 words loaded) and kick queue */
    cur_cnt = io->rd32(io->ctx, GCCI_REG_M0_Q0_CUR_WORD_CNT + qoff);
    io->wr32(io->ctx, GCCI_REG_M0_Q0_EXEC_WORD_CNT + qoff,
             (cur_cnt != 0u) ? cur_cnt : 5u);
    io->wr32(io->ctx, GCCI_REG_QUEUE_START, start_bit);

    for (;;) {
        st = io->rd32(io->ctx, GCCI_REG_IRQ_STATUS_0);
        if ((st & err_mask) != 0u) {
            if (irq0_out)
                *irq0_out = st;
            gcci_clear_master_irqs(io, master);
            return GCCI_ERR_NACK;
        }
        if ((st & rd_done_mask) != 0u) {
            word = io->rd32(io->ctx, rd_data_reg) & mask;
            *word_out = word;
            if (irq0_out)
                *irq0_out = st;
            gcci_clear_master_irqs(io, master);
            return GCCI_OK;
        }
        if (waited >= timeout_us)
            break;
        step = ((timeout_us - waited) < 50u) ? (timeout_us - waited) : 50u;
        io->udelay(io->ctx, step);
        waited += step;
    }

    if (irq0_out)
        *irq0_out = st;
    return GCCI_ERR_TIMEOUT;
}

/* Configure 100 kHz safe timing on master, execute a bounded 16-bit register
 * address / 2-byte big-endian read, reset master queue on NACK/timeout, and
 * decode the big-endian uint16_t result.
 */
static inline int gcci_probe_i2c_reg16_be(const struct gcci_io *io,
                                          uint32_t master, uint8_t sid7,
                                          uint16_t reg16, uint32_t poll_us,
                                          uint16_t *val16_out,
                                          uint32_t *irq0_out)
{
    struct gcci_clk_params pstd;
    uint32_t raw_word = 0u;
    uint32_t irq0 = 0u;
    uint32_t rst_irq0 = 0u;
    int rc;

    if (!io || !io->rd32 || !io->wr32 || !io->udelay || !val16_out)
        return GCCI_ERR_INVAL;
    *val16_out = 0u;
    if (irq0_out)
        *irq0_out = 0u;
    if (master > 1u || sid7 == 0u || sid7 > 0x7fu)
        return GCCI_ERR_INVAL;

    pstd = gcci_ace5_timing_std_100k();
    rc = gcci_configure_timing(io, master, &pstd);
    if (rc != GCCI_OK)
        return rc;

    gcci_clear_master_irqs(io, master);

    rc = gcci_i2c_read_reg16(io, master, sid7, reg16, 2u, &raw_word,
                             poll_us, &irq0);
    if (irq0_out)
        *irq0_out = irq0;
    if (rc != GCCI_OK) {
        /* Reset master queue so NACK/bus-error never leaves CCI wedged. */
        (void)gcci_reset_master(io, master, poll_us, &rst_irq0);
        return rc;
    }

    *val16_out = GCCI_CAST(uint16_t,
                           ((raw_word & 0xffu) << 8) |
                           ((raw_word >> 8) & 0xffu));
    return GCCI_OK;
}

/* Read-only sensor Chip-ID + optional EEPROM header (0x0000) prober.
 * Safe when sensor/EEPROM rails are unpowered: NACKs return negative rc and
 * reset the master queue without leaving CCI stuck.
 */
static inline int gcci_probe_sensor_and_eeprom(const struct gcci_io *io,
                                               uint32_t master,
                                               uint8_t sensor_sid7,
                                               uint16_t chip_id_reg,
                                               uint8_t eeprom_sid7,
                                               uint32_t poll_us,
                                               struct gcci_sensor_probe_res *out)
{
    int sensor_rc;
    int eeprom_rc = GCCI_OK;

    if (!out)
        return GCCI_ERR_INVAL;

    out->chip_id = 0u;
    out->eeprom_head = 0u;
    out->irq0_sensor = 0u;
    out->irq0_eeprom = 0u;
    out->sensor_rc = GCCI_ERR_INVAL;
    out->eeprom_rc = GCCI_ERR_INVAL;

    if (!io || !io->rd32 || !io->wr32 || !io->udelay)
        return GCCI_ERR_INVAL;
    if (master > 1u || sensor_sid7 == 0u || sensor_sid7 > 0x7fu ||
        eeprom_sid7 > 0x7fu)
        return GCCI_ERR_INVAL;

    sensor_rc = gcci_probe_i2c_reg16_be(io, master, sensor_sid7, chip_id_reg,
                                        poll_us, &out->chip_id,
                                        &out->irq0_sensor);
    out->sensor_rc = GCCI_CAST(int32_t, sensor_rc);

    if (eeprom_sid7 != 0u) {
        eeprom_rc = gcci_probe_i2c_reg16_be(io, master, eeprom_sid7, 0x0000u,
                                            poll_us, &out->eeprom_head,
                                            &out->irq0_eeprom);
    }
    out->eeprom_rc = GCCI_CAST(int32_t, eeprom_rc);

    return (sensor_rc != GCCI_OK) ? sensor_rc : eeprom_rc;
}

#ifdef __cplusplus
}
#endif

#endif /* GIULIA_CAMERA_CCI_H */
