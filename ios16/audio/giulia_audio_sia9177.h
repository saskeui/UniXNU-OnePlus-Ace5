/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Ace 5 (giulia / SM8650): Dual SIA9177 smart speaker amplifiers (I2C4 0x6c/0x6d,
 * TLMM reset GPIO 173/178) & QUPv3 I2C Hub SE7 (0x0099c000) read-only probe.
 *
 * Verified hardware & register evidence:
 *   - Device runtime.dtb:
 *       /soc/qcom,qupv3_i2c_geni_se@9c0000/i2c@99c000 (reg 0x99c000/0x4000,
 *       SPI 471 / INTID 503, 400 kHz, clocks GCC 0x59/0x4a + parent 0x5f,
 *       pinctrl GPIO 78 SDA / GPIO 79 SCL, children sipa91xx_i2c@6c & @6d)
 *       /soc/sia91xx@L (ch 0, GPIO 173, 6000 mOhm [5300..7500], 100..2000 Hz)
 *       /soc/sia91xx@R (ch 1, GPIO 178, 6000 mOhm [5100..7500], 100..2000 Hz)
 *       /soc/pinctrl@f000000/wcd939x_reset_active (GPIO 107)
 *   - OnePlusOSS/android_kernel_oneplus_sm8650 @ d763ed47deec55451366c1187f813f2f309d88a7:
 *       drivers/clk/qcom/gcc-pineapple.c, include/linux/soc/qcom/geni-se.h,
 *       drivers/soc/qcom/qcom-geni-se.c, drivers/i2c/busses/i2c-qcom-geni.c
 *   - OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8650 @ 453d8875f815bf9dfad9035982861226a4823a6c:
 *       vendor/oplus/kernel/audio/codecs/sipa/{sipa_91xx.h,sipa_91xx.c,sipa_regmap.c,sipa.c}
 *
 * Pure freestanding C11/C++14, zero floating point, zero heap allocation,
 * zero boot-time writes. Full SIA9177 bring-up register programs remain governed
 * by the SHA-256-authenticated sipa.bin engine in giulia_audio_speaker.h.
 */
#ifndef GIULIA_AUDIO_SIA9177_H
#define GIULIA_AUDIO_SIA9177_H
#include <stdint.h>
#include <stddef.h>

/* SM8650 (pineapple) QUPv3 I2C Hub SE7 + GCC + TLMM physical apertures */
#define GSIA9177_GCC_PHYS               0x00100000ULL
#define GSIA9177_GCC_SIZE               0x54000u
#define GSIA9177_GCC_I2C_S7_CBCR        0x170c8u /* gcc_qupv3_i2c_s7_clk (ID 0x59) */
#define GSIA9177_GCC_I2C_S7_CMD_RCGR    0x170ccu /* gcc_qupv3_i2c_s7_clk_src */
#define GSIA9177_GCC_I2C_S7_CFG_RCGR    0x170d0u
#define GSIA9177_GCC_I2C_S_AHB_CBCR     0x23000u /* gcc_qupv3_i2c_s_ahb_clk (ID 0x5f) */
#define GSIA9177_GCC_I2C_CORE_CBCR      0x23004u /* gcc_qupv3_i2c_core_clk (ID 0x4a) */
#define GSIA9177_GCC_APCS_VOTE1         0x52008u
#define GSIA9177_GCC_VOTE_S_AHB_BIT     (1u << 7)
#define GSIA9177_GCC_VOTE_CORE_BIT      (1u << 8)
#define GSIA9177_GCC_VOTE_S7_BIT        (1u << 17)
#define GSIA9177_CBCR_CLK_ENABLE        (1u << 0)
#define GSIA9177_CBCR_HW_CTL            (1u << 1)
#define GSIA9177_CBCR_CLK_OFF           (1u << 31)

#define GSIA9177_I2C4_PHYS              0x0099c000ULL
#define GSIA9177_I2C4_SIZE              0x4000u
#define GSIA9177_I2C4_FREQ_HZ           400000u
#define GSIA9177_I2C4_SPI               471u
#define GSIA9177_I2C4_INTID             503u
#define GSIA9177_QUP_WRAPPER_PHYS       0x009c0000ULL
#define GSIA9177_WCD_USB_I2C_PHYS       0x00a8c000ULL
#define GSIA9177_WCD_USB_I2C_ADDR       0x0eu

/* QUPv3 GENI SE7 read-only status register offsets (0x0099c000 + offset) */
#define GSIA9177_GENI_STATUS            0x040u
#define GSIA9177_GENI_SER_M_CLK_CFG     0x048u
#define GSIA9177_GENI_IF_DISABLE_RO     0x064u
#define GSIA9177_GENI_FW_REV_RO         0x068u
#define GSIA9177_GENI_CLK_SEL           0x07cu
#define GSIA9177_GENI_DMA_MODE_EN       0x258u
#define GSIA9177_GENI_I2C_SCL_COUNTERS  0x278u
#define GSIA9177_GENI_M_IRQ_STATUS      0x610u
#define GSIA9177_GENI_TX_FIFO_STATUS    0x800u
#define GSIA9177_GENI_RX_FIFO_STATUS    0x804u
#define GSIA9177_GENI_IOS               0x908u
#define GSIA9177_GENI_DMA_TX_LEN        0xc3cu
#define GSIA9177_GENI_DMA_RX_LEN        0xd3cu
#define GSIA9177_GENI_HW_PARAM_0        0xe24u
#define GSIA9177_GENI_HW_PARAM_1        0xe28u
#define GSIA9177_GENI_DMA_DEBUG0        0xe40u

#define GSIA9177_GENI_STATUS_ACTIVE     0x00001001u /* M_CMD_ACTIVE | S_CMD_ACTIVE */
#define GSIA9177_GENI_PROTO_SHFT        8u
#define GSIA9177_GENI_PROTO_MASK        0xffu
#define GSIA9177_GENI_FW_VER_MASK       0xffu
#define GSIA9177_GENI_PROTO_I2C         3u
#define GSIA9177_GENI_SER_CLK_EN        (1u << 0)
#define GSIA9177_GENI_SER_CLK_DIV_SHFT  4u
#define GSIA9177_GENI_SER_CLK_DIV_MASK  0xfffu
#define GSIA9177_GENI_IOS_IDLE_HIGH     0x3u        /* SDA(bit0)=1, SCL(bit1)=1 */
#define GSIA9177_GENI_DMA_ACTIVE_MASK   0x3u

/* Pre-read gate bitmask returned by gsia9177_se7_ready_for_i2c_read(). */
#define GSIA9177_GATE_OK                0u
#define GSIA9177_GATE_NOT_PROBED        (1u << 0)
#define GSIA9177_GATE_CLOCK_OFF         (1u << 1)
#define GSIA9177_GATE_NOT_I2C           (1u << 2)
#define GSIA9177_GATE_BUS_BUSY          (1u << 3)
#define GSIA9177_GATE_LINES_LOW         (1u << 4)
#define GSIA9177_GATE_PINMUX_BAD        (1u << 5)
#define GSIA9177_GATE_FIFO_OFF          (1u << 6)
#define GSIA9177_GATE_AMP_RESET         (1u << 7)
#define GSIA9177_GATE_BAD_CHANNEL       (1u << 8)

/* TLMM GPIO physical aperture (stride 0x1000 per pin; +0x0 CFG, +0x4 IN_OUT) */
#define GSIA9177_TLMM_PHYS              0x0f100000ULL
#define GSIA9177_TLMM_STRIDE            0x1000u
#define GSIA9177_TLMM_CFG_OFF           0x0u
#define GSIA9177_TLMM_IO_OFF            0x4u
#define GSIA9177_GPIO_SDA               78u
#define GSIA9177_GPIO_SCL               79u
#define GSIA9177_GPIO_RST_LEFT          173u
#define GSIA9177_GPIO_RST_RIGHT         178u
#define GSIA9177_GPIO_WCD939X_RST       107u

/* Dual SIA9177 I2C addresses, register geometry, and OnePlusOSS register map */
#define GSIA9177_CHANNEL_COUNT          2u
#define GSIA9177_ADDR_LEFT              0x6cu
#define GSIA9177_ADDR_RIGHT             0x6du
#define GSIA9177_REG_ADDR_BITS          8u
#define GSIA9177_REG_VAL_BITS           16u
#define GSIA9177_MAX_REG_ADDR           0xfeu

#define GSIA9177_REG_SYS_CTRL           0x00u
#define GSIA9177_REG_CLK_CFG            0x01u
#define GSIA9177_REG_DAI_CFG            0x02u
#define GSIA9177_REG_BOOST_VOLT         0x03u /* OPLUS boost rail control (sipa.c) */
#define GSIA9177_REG_PWR_CFG            0x04u
#define GSIA9177_REG_DSP_CFG            0x05u
#define GSIA9177_REG_CHIP_ID            0x06u /* reg_map_info_table[CHIP_TYPE_SIA9177] */
#define GSIA9177_REG_INT_STAT           0x08u /* SIA91XX_REG_INT_STAT */
#define GSIA9177_REG_INT_WC             0x09u /* SIA91XX_REG_INT_WC_REG */
#define GSIA9177_REG_INT_REG            0x0au /* SIA91XX_REG_INT_REG */
#define GSIA9177_REG_INT_EN             0x11u /* SIA91XX_REG_INT_EN */
#define GSIA9177_REG_EFUS_ETC           0x23u /* SIA91XX_REG_EFUS_ETC */
#define GSIA9177_REG_IVADC_CONF2        0x2bu /* SIA91XX_REG_IVADC_CONF2 */
#define GSIA9177_REG_FLASH              0x6fu /* SIA91XX_REG_FLASH */

/* Verified SIA9177 chip IDs (sipa_regmap.c:114-121) */
#define GSIA9177_ID_REVA                0x5880u
#define GSIA9177_ID_REVB_MIN            0x5890u
#define GSIA9177_ID_REVB_MAX            0x5891u
#define GSIA9177_ID_REVC_MIN            0x58a0u
#define GSIA9177_ID_REVC_MAX            0x58a1u

/* SIA91XX_REG_INT_STAT / SIA91XX_REG_INT_REG fault bits (sipa_91xx.c:59-99) */
#define GSIA9177_FAULT_PORI             0x0001u /* Power-On Reset */
#define GSIA9177_FAULT_NOCLK            0x0004u /* Missing I2S/MI2S clock */
#define GSIA9177_FAULT_OTPI             0x0008u /* Over-temperature protection */
#define GSIA9177_FAULT_UVPI             0x0020u /* VBAT under-voltage */
#define GSIA9177_FAULT_OCPI             0x0040u /* Over-current protection */
#define GSIA9177_FAULT_TDMERR           0x0080u /* TDM/I2S framing error */
#define GSIA9177_STATUS_CHECK_MASK      0x006du /* bit0|bit2|bit3|bit5|bit6 */
#define GSIA9177_FAULT_CRITICAL_MASK    (GSIA9177_FAULT_OTPI | GSIA9177_FAULT_UVPI | GSIA9177_FAULT_OCPI)

/* Reset polarity & timing (sipa_91xx.h:21-39, sipa_91xx.c:285-295) */
#define GSIA9177_RESET_ENABLE_LEVEL     0u
#define GSIA9177_RESET_DISABLE_LEVEL    1u
#define GSIA9177_RESET_PULSE_US         5000u
#define GSIA9177_I2C_RETRIES            5u
#define GSIA9177_I2C_RETRY_US           5000u
#define GSIA9177_MUTE_RETRIES           10u
#define GSIA9177_START_RETRIES          5u

/* PVDD voltage limit range in microvolts (sipa_regmap.c:658-679) */
#define GSIA9177_PVDD_MIN_UV            3200000u
#define GSIA9177_PVDD_MAX_UV            5000000u
#define GSIA9177_BOOST_LEVELS           4u
#define GSIA9177_VOLUME_STEPS           11u
#define GSIA9177_DUMP_REG_COUNT         57u

enum gsia9177_scene {
    GSIA9177_SCENE_PLAYBACK = 0u,
    GSIA9177_SCENE_VOICE    = 1u,
    GSIA9177_SCENE_VOIP     = 2u,
    GSIA9177_SCENE_RECEIVER = 3u,
    GSIA9177_SCENE_FACTORY  = 4u,
    GSIA9177_SCENE_FM       = 5u,
    GSIA9177_SCENE_COUNT    = 6u
};

enum gsia9177_mmio_space {
    GSIA9177_SPACE_GCC  = 0u,
    GSIA9177_SPACE_I2C4 = 1u,
    GSIA9177_SPACE_TLMM = 2u
};

enum gsia9177_probe_stage {
    GSIA9177_PROBE_START     = 0u,
    GSIA9177_PROBE_CLOCK_OFF = 1u,
    GSIA9177_PROBE_PROBED    = 2u,
    GSIA9177_PROBE_IO_ERROR  = 3u
};

enum gsia9177_error {
    GSIA9177_OK       = 0,
    GSIA9177_EINVAL   = -1,
    GSIA9177_EIO      = -2,
    GSIA9177_EID      = -3,
    GSIA9177_ERESET   = -4,
    GSIA9177_EFAULT   = -5,
    GSIA9177_EMUTE    = -6,
    GSIA9177_ECLOCK   = -7
};

struct gsia9177_channel_info {
    const char *name;
    uint8_t i2c_addr;
    uint8_t reset_gpio;
    uint16_t default_mohm;
    uint16_t min_mohm;
    uint16_t max_mohm;
    uint16_t min_freq_hz;
    uint16_t max_freq_hz;
};

/* Perceptual volume curve (0..100% in 10% steps): millibels, Q15 linear gain
 * (32768 = 0 dBFS), and recommended OPLUS boost rail tier (0..3). Pure integer.
 */
struct gsia9177_volume_point {
    uint8_t percent;
    int16_t millibels;
    uint16_t q15_gain;
    uint8_t boost_level;
};

/* Verified 57-register SIA9177 diagnostic map (OnePlusOSS sipa.c:218-224). */
static inline int gsia9177_dump_reg_at(unsigned index, uint8_t *reg_out)
{
    static const uint8_t regs[GSIA9177_DUMP_REG_COUNT] = {
        0x00u, 0x01u, 0x02u, 0x03u, 0x04u, 0x05u, 0x06u, 0x08u, 0x09u, 0x0au,
        0x11u, 0x12u, 0x13u, 0x14u, 0x15u, 0x16u, 0x17u, 0x18u, 0x19u, 0x1au,
        0x1bu, 0x1cu, 0x1du, 0x1eu, 0x1fu, 0x20u, 0x23u, 0x24u, 0x25u, 0x26u,
        0x28u, 0x29u, 0x2au, 0x2bu, 0x2cu, 0x2du, 0x2eu, 0x2fu, 0x30u, 0x31u,
        0x50u, 0x51u, 0x52u, 0x53u, 0x54u, 0x55u, 0x56u, 0x57u, 0x6eu, 0x6fu,
        0x70u, 0x71u, 0x72u, 0x73u, 0x74u, 0x75u, 0x76u
    };
    if (!reg_out || index >= GSIA9177_DUMP_REG_COUNT) {
        return GSIA9177_EINVAL;
    }
    *reg_out = regs[index];
    return GSIA9177_OK;
}

/* Ace 5 (giulia) verified dual-speaker DT descriptors (/soc/sia91xx@L & @R). */
static inline const struct gsia9177_channel_info *gsia9177_channel_desc(unsigned channel)
{
    static const struct gsia9177_channel_info channels[GSIA9177_CHANNEL_COUNT] = {
        { "SpkrLeft",  GSIA9177_ADDR_LEFT,  GSIA9177_GPIO_RST_LEFT,  6000u, 5300u, 7500u, 100u, 2000u },
        { "SpkrRight", GSIA9177_ADDR_RIGHT, GSIA9177_GPIO_RST_RIGHT, 6000u, 5100u, 7500u, 100u, 2000u }
    };
    if (channel >= GSIA9177_CHANNEL_COUNT) {
        return NULL;
    }
    return &channels[channel];
}

static inline const struct gsia9177_volume_point *gsia9177_volume_point_at(unsigned index)
{
    static const struct gsia9177_volume_point table[GSIA9177_VOLUME_STEPS] = {
        {   0u, -9600,     0u, 0u },
        {  10u, -4200,   260u, 0u },
        {  20u, -3200,   823u, 0u },
        {  30u, -2400,  2067u, 0u },
        {  40u, -1800,  4125u, 1u },
        {  50u, -1350,  6926u, 1u },
        {  60u,  -950, 10977u, 1u },
        {  70u,  -600, 16423u, 2u },
        {  80u,  -350, 21899u, 2u },
        {  90u,  -150, 27572u, 3u },
        { 100u,     0, 32768u, 3u }
    };
    if (index >= GSIA9177_VOLUME_STEPS) {
        return &table[GSIA9177_VOLUME_STEPS - 1u];
    }
    return &table[index];
}

/* Read-only MMIO callback table: intentionally has NO write function pointer. */
struct gsia9177_mmio_io {
    void *cookie;
    int (*read32)(void *cookie, unsigned space, uint32_t offset, uint32_t *value);
};

struct gsia9177_gpio_snap {
    uint32_t cfg;
    uint32_t io;
    uint8_t gpio;
    uint8_t func_sel;
    uint8_t oe;
    uint8_t in_level;
    uint8_t out_level;
    uint8_t valid;
};

struct gsia9177_geni_report {
    uint32_t stage;
    int io_error;
    uint32_t gcc_s_ahb;
    uint32_t gcc_core;
    uint32_t gcc_s7;
    uint32_t gcc_s7_cmd_rcgr;
    uint32_t gcc_s7_cfg_rcgr;
    uint32_t gcc_vote1;
    uint8_t s_ahb_on;
    uint8_t core_on;
    uint8_t s7_on;
    uint8_t clocks_ok;
    uint32_t geni_status;
    uint32_t geni_ser_m_clk;
    uint32_t geni_if_disable;
    uint32_t geni_fw_rev;
    uint32_t geni_clk_sel;
    uint32_t geni_dma_mode;
    uint32_t geni_scl_counters;
    uint32_t geni_m_irq_status;
    uint32_t geni_tx_fifo_status;
    uint32_t geni_rx_fifo_status;
    uint32_t geni_ios;
    uint32_t geni_dma_tx_len;
    uint32_t geni_dma_rx_len;
    uint32_t geni_hw_param0;
    uint32_t geni_hw_param1;
    uint32_t geni_dma_debug0;
    uint8_t proto;
    uint8_t proto_is_i2c;
    uint8_t bus_idle;
    uint8_t lines_idle_high;
    uint8_t fifo_enabled;
    uint8_t tx_fifo_depth;
    uint8_t rx_fifo_depth;
    uint16_t scl_high;
    uint16_t scl_low;
    uint16_t scl_cycle;
    struct gsia9177_gpio_snap pin_sda;
    struct gsia9177_gpio_snap pin_scl;
    struct gsia9177_gpio_snap pin_rst_left;
    struct gsia9177_gpio_snap pin_rst_right;
    struct gsia9177_gpio_snap pin_rst_wcd;
};

struct gsia9177_i2c_ro_ops {
    void *cookie;
    int (*read_reg16)(void *cookie, uint8_t addr7, uint8_t reg, uint16_t *value);
    int (*delay_us)(void *cookie, uint32_t us);
};

struct gsia9177_chip_status {
    uint8_t channel;
    uint8_t i2c_addr;
    uint8_t revision;
    uint8_t id_valid;
    uint16_t chip_id;
    uint16_t int_stat;
    uint16_t int_reg;
    uint16_t int_en;
    uint16_t faults;
    uint8_t critical_fault;
};

struct gsia9177_mute_ops {
    void *cookie;
    int (*soft_mute_seq)(void *cookie, unsigned channel);
    int (*set_reset)(void *cookie, unsigned channel, unsigned asserted);
    int (*delay_us)(void *cookie, uint32_t us);
};

struct gsia9177_init_step {
    uint8_t reg;
    uint8_t action; /* 0=read, 1=write, 2=check, 3=pad */
    uint16_t mask;
    uint16_t value;
    uint32_t delay_us;
};

static inline void gsia9177_zero(void *ptr, size_t bytes)
{
    uint8_t *p = (uint8_t *)ptr;
    for (size_t i = 0u; i < bytes; i++) {
        p[i] = 0u;
    }
}

static inline unsigned gsia9177_chip_revision(uint16_t chip_id)
{
    if (chip_id == GSIA9177_ID_REVA) {
        return 1u;
    }
    if (chip_id >= GSIA9177_ID_REVB_MIN && chip_id <= GSIA9177_ID_REVB_MAX) {
        return 2u;
    }
    if (chip_id >= GSIA9177_ID_REVC_MIN && chip_id <= GSIA9177_ID_REVC_MAX) {
        return 3u;
    }
    return 0u;
}

static inline int gsia9177_chip_id_valid(uint16_t chip_id)
{
    return gsia9177_chip_revision(chip_id) != 0u;
}

static inline uint16_t gsia9177_decode_faults(uint16_t int_stat, uint16_t int_reg)
{
    uint16_t combined = (uint16_t)((int_stat & GSIA9177_STATUS_CHECK_MASK) |
                                   (int_reg & (GSIA9177_STATUS_CHECK_MASK | GSIA9177_FAULT_TDMERR)));
    return combined;
}

/* Exact OnePlusOSS sipa_regmap.c:658-679 PVDD OVP limit code calculation. */
static inline int gsia9177_pvdd_limit_code(uint32_t voltage_uv, uint8_t min_code,
    uint8_t max_code, uint8_t *code_out)
{
    if (!code_out || min_code > max_code) {
        return GSIA9177_EINVAL;
    }
    if (voltage_uv < GSIA9177_PVDD_MIN_UV || voltage_uv > GSIA9177_PVDD_MAX_UV) {
        return GSIA9177_EINVAL;
    }
    uint32_t scaled = (voltage_uv << 3) / 1000000u; /* 25..40 */
    int32_t raw = (int32_t)scaled - 25;
    if (raw < (int32_t)min_code) {
        raw = (int32_t)min_code;
    }
    if (raw > (int32_t)max_code) {
        raw = (int32_t)max_code;
    }
    *code_out = (uint8_t)raw;
    return GSIA9177_OK;
}

/* OPLUS boost voltage register 0x03 table (sipa.c:971-974):
 * Left: {7.0V, 7.0V, 7.0V, 8.0V} -> {0x40, 0x40, 0x40, 0x80}
 * Right: {7.0V, 7.0V, 7.0V, 7.0V} -> {0x40, 0x40, 0x40, 0x40}
 */
static inline int gsia9177_boost_reg_value(unsigned channel, unsigned level, uint8_t *val_out)
{
    static const uint8_t boost_table[GSIA9177_CHANNEL_COUNT][GSIA9177_BOOST_LEVELS] = {
        { 0x40u, 0x40u, 0x40u, 0x80u },
        { 0x40u, 0x40u, 0x40u, 0x40u }
    };
    if (!val_out || channel >= GSIA9177_CHANNEL_COUNT || level >= GSIA9177_BOOST_LEVELS) {
        return GSIA9177_EINVAL;
    }
    *val_out = boost_table[channel][level];
    return GSIA9177_OK;
}

/* Interpolated Q15 linear PCM pre-attenuation gain (0..32768) for 0..100%. */
static inline uint16_t gsia9177_volume_q15(unsigned percent)
{
    if (percent >= 100u) {
        return gsia9177_volume_point_at(GSIA9177_VOLUME_STEPS - 1u)->q15_gain;
    }
    unsigned idx = percent / 10u;
    unsigned rem = percent % 10u;
    uint32_t lo = gsia9177_volume_point_at(idx)->q15_gain;
    uint32_t hi = gsia9177_volume_point_at(idx + 1u)->q15_gain;
    return (uint16_t)(lo + ((hi - lo) * rem) / 10u);
}

static inline int16_t gsia9177_volume_millibels(unsigned percent)
{
    if (percent >= 100u) {
        return 0;
    }
    unsigned idx = percent / 10u;
    unsigned rem = percent % 10u;
    int32_t lo = gsia9177_volume_point_at(idx)->millibels;
    int32_t hi = gsia9177_volume_point_at(idx + 1u)->millibels;
    return (int16_t)(lo + ((hi - lo) * (int32_t)rem) / 10);
}

static inline uint8_t gsia9177_volume_boost_level(unsigned percent)
{
    if (percent >= 100u) {
        return gsia9177_volume_point_at(GSIA9177_VOLUME_STEPS - 1u)->boost_level;
    }
    return gsia9177_volume_point_at(percent / 10u)->boost_level;
}

/* SIA9177 uses 8-bit register address + 16-bit big-endian (MSB-first) data. */
static inline int gsia9177_i2c_encode_write(uint8_t reg, uint16_t value, uint8_t out[3])
{
    if (!out || reg > GSIA9177_MAX_REG_ADDR) {
        return GSIA9177_EINVAL;
    }
    out[0] = reg;
    out[1] = (uint8_t)(value >> 8);
    out[2] = (uint8_t)(value & 0xffu);
    return GSIA9177_OK;
}

static inline int gsia9177_i2c_decode_u16(const uint8_t in[2], uint16_t *value_out)
{
    if (!in || !value_out) {
        return GSIA9177_EINVAL;
    }
    *value_out = (uint16_t)(((uint16_t)in[0] << 8) | (uint16_t)in[1]);
    return GSIA9177_OK;
}

static inline int gsia9177_validate_init_step(const struct gsia9177_init_step *step)
{
    if (!step) {
        return GSIA9177_EINVAL;
    }
    if (step->reg > GSIA9177_MAX_REG_ADDR || step->action > 3u || step->delay_us > 1000000u) {
        return GSIA9177_EINVAL;
    }
    return GSIA9177_OK;
}

/* Strictly read-only I2C probe of one SIA9177 channel (0=left 0x6c, 1=right 0x6d).
 * Refuses to probe when hardware reset GPIO is asserted high. Zero writes.
 */
static inline int gsia9177_probe_chip_ro(const struct gsia9177_i2c_ro_ops *ops,
    unsigned channel, unsigned reset_asserted, struct gsia9177_chip_status *out)
{
    if (!ops || !ops->read_reg16 || !out || channel >= GSIA9177_CHANNEL_COUNT) {
        return GSIA9177_EINVAL;
    }
    const struct gsia9177_channel_info *info = gsia9177_channel_desc(channel);
    if (!info) {
        return GSIA9177_EINVAL;
    }
    gsia9177_zero(out, sizeof(*out));
    out->channel = (uint8_t)channel;
    out->i2c_addr = info->i2c_addr;
    if (reset_asserted) {
        return GSIA9177_ERESET;
    }

    uint16_t id = 0u;
    int rc = GSIA9177_EIO;
    for (unsigned attempt = 0u; attempt < GSIA9177_I2C_RETRIES; attempt++) {
        if (ops->read_reg16(ops->cookie, out->i2c_addr, GSIA9177_REG_CHIP_ID, &id) == 0) {
            rc = GSIA9177_OK;
            break;
        }
        if (ops->delay_us && attempt + 1u < GSIA9177_I2C_RETRIES) {
            (void)ops->delay_us(ops->cookie, GSIA9177_I2C_RETRY_US);
        }
    }
    if (rc != GSIA9177_OK) {
        return GSIA9177_EIO;
    }
    out->chip_id = id;
    out->revision = (uint8_t)gsia9177_chip_revision(id);
    out->id_valid = (uint8_t)(out->revision != 0u);
    if (!out->id_valid) {
        return GSIA9177_EID;
    }

    if (ops->read_reg16(ops->cookie, out->i2c_addr, GSIA9177_REG_INT_STAT, &out->int_stat) != 0 ||
        ops->read_reg16(ops->cookie, out->i2c_addr, GSIA9177_REG_INT_REG, &out->int_reg) != 0 ||
        ops->read_reg16(ops->cookie, out->i2c_addr, GSIA9177_REG_INT_EN, &out->int_en) != 0) {
        return GSIA9177_EIO;
    }
    out->faults = gsia9177_decode_faults(out->int_stat, out->int_reg);
    out->critical_fault = (uint8_t)((out->faults & GSIA9177_FAULT_CRITICAL_MASK) != 0u);
    return out->critical_fault ? GSIA9177_EFAULT : GSIA9177_OK;
}

/* Soft-mute with bounded retries and mandatory reset fallback on failure
 * (matches OnePlusOSS sipa_91xx.c:539-543).
 */
static inline int gsia9177_soft_mute_channel(const struct gsia9177_mute_ops *ops,
    unsigned channel, unsigned *hard_reset_used)
{
    if (hard_reset_used) {
        *hard_reset_used = 0u;
    }
    if (!ops || !ops->soft_mute_seq || !ops->set_reset || !ops->delay_us ||
        channel >= GSIA9177_CHANNEL_COUNT) {
        return GSIA9177_EINVAL;
    }
    for (unsigned attempt = 0u; attempt < GSIA9177_MUTE_RETRIES; attempt++) {
        if (ops->soft_mute_seq(ops->cookie, channel) == 0) {
            return GSIA9177_OK;
        }
    }
    if (hard_reset_used) {
        *hard_reset_used = 1u;
    }
    int rst_rc = ops->set_reset(ops->cookie, channel, GSIA9177_RESET_DISABLE_LEVEL);
    (void)ops->delay_us(ops->cookie, GSIA9177_RESET_PULSE_US);
    return rst_rc == 0 ? GSIA9177_EMUTE : GSIA9177_EIO;
}

static inline void gsia9177_read_tlmm_pin(const struct gsia9177_mmio_io *io,
    unsigned gpio, struct gsia9177_gpio_snap *snap)
{
    gsia9177_zero(snap, sizeof(*snap));
    snap->gpio = (uint8_t)gpio;
    uint32_t cfg = 0xffffffffu;
    uint32_t io_val = 0xffffffffu;
    uint32_t base_off = (uint32_t)(gpio * GSIA9177_TLMM_STRIDE);
    if (io->read32(io->cookie, GSIA9177_SPACE_TLMM, base_off + GSIA9177_TLMM_CFG_OFF, &cfg) != 0 ||
        io->read32(io->cookie, GSIA9177_SPACE_TLMM, base_off + GSIA9177_TLMM_IO_OFF, &io_val) != 0) {
        return;
    }
    if (cfg == 0xffffffffu || io_val == 0xffffffffu) {
        return;
    }
    snap->cfg = cfg;
    snap->io = io_val;
    snap->func_sel = (uint8_t)((cfg >> 2) & 0x0fu);
    snap->oe = (uint8_t)((cfg >> 9) & 1u);
    snap->in_level = (uint8_t)(io_val & 1u);
    snap->out_level = (uint8_t)((io_val >> 1) & 1u);
    snap->valid = 1u;
}

/* Strictly read-only, clock-gated probe of SM8650 QUPv3 I2C Hub SE7 (0x0099c000),
 * its GCC clocks (0x00100000), and TLMM audio GPIOs (78/79/173/178/107).
 * NEVER reads 0x0099c000 unless GCC confirms s_ahb, core, and s7 clocks are active.
 */
static inline int gsia9177_probe_geni_i2c(const struct gsia9177_mmio_io *io,
    struct gsia9177_geni_report *r)
{
    if (!io || !io->read32 || !r) {
        return GSIA9177_EINVAL;
    }
    gsia9177_zero(r, sizeof(*r));
    r->stage = GSIA9177_PROBE_START;

    int rc = io->read32(io->cookie, GSIA9177_SPACE_GCC, GSIA9177_GCC_I2C_S_AHB_CBCR, &r->gcc_s_ahb);
    if (rc == 0) {
        rc = io->read32(io->cookie, GSIA9177_SPACE_GCC, GSIA9177_GCC_APCS_VOTE1, &r->gcc_vote1);
    }
    if (rc == 0) {
        rc = io->read32(io->cookie, GSIA9177_SPACE_GCC, GSIA9177_GCC_I2C_CORE_CBCR, &r->gcc_core);
    }
    if (rc == 0) {
        rc = io->read32(io->cookie, GSIA9177_SPACE_GCC, GSIA9177_GCC_I2C_S7_CBCR, &r->gcc_s7);
    }
    if (rc == 0) {
        rc = io->read32(io->cookie, GSIA9177_SPACE_GCC, GSIA9177_GCC_I2C_S7_CMD_RCGR, &r->gcc_s7_cmd_rcgr);
    }
    if (rc == 0) {
        rc = io->read32(io->cookie, GSIA9177_SPACE_GCC, GSIA9177_GCC_I2C_S7_CFG_RCGR, &r->gcc_s7_cfg_rcgr);
    }
    if (rc != 0) {
        r->stage = GSIA9177_PROBE_IO_ERROR;
        r->io_error = rc;
        return GSIA9177_EIO;
    }

    /* TLMM GPIO snapshots are always read-only and independent of QUPv3 clocks. */
    gsia9177_read_tlmm_pin(io, GSIA9177_GPIO_SDA, &r->pin_sda);
    gsia9177_read_tlmm_pin(io, GSIA9177_GPIO_SCL, &r->pin_scl);
    gsia9177_read_tlmm_pin(io, GSIA9177_GPIO_RST_LEFT, &r->pin_rst_left);
    gsia9177_read_tlmm_pin(io, GSIA9177_GPIO_RST_RIGHT, &r->pin_rst_right);
    gsia9177_read_tlmm_pin(io, GSIA9177_GPIO_WCD939X_RST, &r->pin_rst_wcd);

    if (r->gcc_s_ahb != 0xffffffffu && r->gcc_vote1 != 0xffffffffu) {
        r->s_ahb_on = (uint8_t)(!(r->gcc_s_ahb & GSIA9177_CBCR_CLK_OFF) ||
                                ((r->gcc_s_ahb & GSIA9177_CBCR_HW_CTL) &&
                                 (r->gcc_vote1 & GSIA9177_GCC_VOTE_S_AHB_BIT)));
    }
    if (r->gcc_core != 0xffffffffu) {
        r->core_on = (uint8_t)(!(r->gcc_core & GSIA9177_CBCR_CLK_OFF));
    }
    if (r->gcc_s7 != 0xffffffffu) {
        r->s7_on = (uint8_t)(!(r->gcc_s7 & GSIA9177_CBCR_CLK_OFF));
    }
    r->clocks_ok = (uint8_t)(r->s_ahb_on && r->core_on && r->s7_on);
    if (!r->clocks_ok) {
        r->stage = GSIA9177_PROBE_CLOCK_OFF;
        return GSIA9177_ECLOCK;
    }

    /* Clocks confirmed active: safe to inspect read-only GENI SE7 registers. */
    if ((rc = io->read32(io->cookie, GSIA9177_SPACE_I2C4, GSIA9177_GENI_STATUS, &r->geni_status)) != 0 ||
        (rc = io->read32(io->cookie, GSIA9177_SPACE_I2C4, GSIA9177_GENI_SER_M_CLK_CFG, &r->geni_ser_m_clk)) != 0 ||
        (rc = io->read32(io->cookie, GSIA9177_SPACE_I2C4, GSIA9177_GENI_IF_DISABLE_RO, &r->geni_if_disable)) != 0 ||
        (rc = io->read32(io->cookie, GSIA9177_SPACE_I2C4, GSIA9177_GENI_FW_REV_RO, &r->geni_fw_rev)) != 0 ||
        (rc = io->read32(io->cookie, GSIA9177_SPACE_I2C4, GSIA9177_GENI_CLK_SEL, &r->geni_clk_sel)) != 0 ||
        (rc = io->read32(io->cookie, GSIA9177_SPACE_I2C4, GSIA9177_GENI_DMA_MODE_EN, &r->geni_dma_mode)) != 0 ||
        (rc = io->read32(io->cookie, GSIA9177_SPACE_I2C4, GSIA9177_GENI_I2C_SCL_COUNTERS, &r->geni_scl_counters)) != 0 ||
        (rc = io->read32(io->cookie, GSIA9177_SPACE_I2C4, GSIA9177_GENI_M_IRQ_STATUS, &r->geni_m_irq_status)) != 0 ||
        (rc = io->read32(io->cookie, GSIA9177_SPACE_I2C4, GSIA9177_GENI_TX_FIFO_STATUS, &r->geni_tx_fifo_status)) != 0 ||
        (rc = io->read32(io->cookie, GSIA9177_SPACE_I2C4, GSIA9177_GENI_RX_FIFO_STATUS, &r->geni_rx_fifo_status)) != 0 ||
        (rc = io->read32(io->cookie, GSIA9177_SPACE_I2C4, GSIA9177_GENI_IOS, &r->geni_ios)) != 0 ||
        (rc = io->read32(io->cookie, GSIA9177_SPACE_I2C4, GSIA9177_GENI_DMA_TX_LEN, &r->geni_dma_tx_len)) != 0 ||
        (rc = io->read32(io->cookie, GSIA9177_SPACE_I2C4, GSIA9177_GENI_DMA_RX_LEN, &r->geni_dma_rx_len)) != 0 ||
        (rc = io->read32(io->cookie, GSIA9177_SPACE_I2C4, GSIA9177_GENI_HW_PARAM_0, &r->geni_hw_param0)) != 0 ||
        (rc = io->read32(io->cookie, GSIA9177_SPACE_I2C4, GSIA9177_GENI_HW_PARAM_1, &r->geni_hw_param1)) != 0 ||
        (rc = io->read32(io->cookie, GSIA9177_SPACE_I2C4, GSIA9177_GENI_DMA_DEBUG0, &r->geni_dma_debug0)) != 0) {
        r->stage = GSIA9177_PROBE_IO_ERROR;
        r->io_error = rc;
        return GSIA9177_EIO;
    }

    if (r->geni_status == 0xffffffffu || r->geni_fw_rev == 0xffffffffu ||
        r->geni_dma_debug0 == 0xffffffffu) {
        r->stage = GSIA9177_PROBE_IO_ERROR;
        r->io_error = GSIA9177_EIO;
        return GSIA9177_EIO;
    }

    r->proto = (uint8_t)((r->geni_fw_rev >> GSIA9177_GENI_PROTO_SHFT) & GSIA9177_GENI_PROTO_MASK);
    r->proto_is_i2c = (uint8_t)(r->proto == GSIA9177_GENI_PROTO_I2C);
    r->bus_idle = (uint8_t)(!(r->geni_status & GSIA9177_GENI_STATUS_ACTIVE) &&
                            !(r->geni_dma_debug0 & GSIA9177_GENI_DMA_ACTIVE_MASK) &&
                            r->geni_dma_tx_len == 0u &&
                            r->geni_dma_rx_len == 0u);
    r->lines_idle_high = (uint8_t)((r->geni_ios & GSIA9177_GENI_IOS_IDLE_HIGH) ==
                                   GSIA9177_GENI_IOS_IDLE_HIGH);
    r->fifo_enabled = (uint8_t)((r->geni_if_disable & 1u) == 0u);
    r->tx_fifo_depth = (uint8_t)((r->geni_hw_param0 >> 16) & 0xffu);
    r->rx_fifo_depth = (uint8_t)((r->geni_hw_param1 >> 16) & 0xffu);
    r->scl_high = (uint16_t)((r->geni_scl_counters >> 20) & 0x3ffu);
    r->scl_low = (uint16_t)((r->geni_scl_counters >> 10) & 0x3ffu);
    r->scl_cycle = (uint16_t)(r->geni_scl_counters & 0x3ffu);
    r->stage = GSIA9177_PROBE_PROBED;
    return GSIA9177_OK;
}

#if defined(__aarch64__) && !defined(GSIA9177_HOST_TEST)
/* Gunyah EL2-safe non-writeback 32-bit MMIO read (ESR.ISV=1). Strictly RO. */
static inline uint32_t gsia9177_aarch64_mmio_read32(uintptr_t base, uint32_t offset)
{
    uintptr_t addr = base + (uintptr_t)offset;
    uint32_t v;
    __asm__ volatile("ldr %w0, [%1]" : "=r"(v) : "r"(addr) : "memory");
    __asm__ volatile("dmb oshld" ::: "memory");
    return v;
}
#endif

static inline uint8_t gsia9177_geni_fw_version(const struct gsia9177_geni_report *r)
{
    if (!r || r->stage != GSIA9177_PROBE_PROBED) {
        return 0u;
    }
    return (uint8_t)(r->geni_fw_rev & GSIA9177_GENI_FW_VER_MASK);
}

static inline uint8_t gsia9177_geni_ser_clk_enabled(const struct gsia9177_geni_report *r)
{
    if (!r || r->stage != GSIA9177_PROBE_PROBED) {
        return 0u;
    }
    return (uint8_t)((r->geni_ser_m_clk & GSIA9177_GENI_SER_CLK_EN) != 0u);
}

static inline uint16_t gsia9177_geni_ser_clk_div(const struct gsia9177_geni_report *r)
{
    if (!r || r->stage != GSIA9177_PROBE_PROBED) {
        return 0u;
    }
    return (uint16_t)((r->geni_ser_m_clk >> GSIA9177_GENI_SER_CLK_DIV_SHFT) &
                      GSIA9177_GENI_SER_CLK_DIV_MASK);
}

/* Evaluate ALL read-only QUPv3 I2C Hub SE7 hardware gates before allowing any
 * SIA9177 0x6c/0x6d chip-ID I2C read. Returns GSIA9177_GATE_OK (0) iff EVERY
 * prerequisite is verified (clocks active, I2C protocol loaded, bus idle,
 * SDA/SCL high & muxed to QUP, FIFO enabled, and target amp not held in reset).
 */
static inline uint32_t gsia9177_se7_ready_for_i2c_read(
    const struct gsia9177_geni_report *r, unsigned channel)
{
    if (!r) {
        return GSIA9177_GATE_NOT_PROBED;
    }
    uint32_t mask = GSIA9177_GATE_OK;
    if (channel >= GSIA9177_CHANNEL_COUNT) {
        mask |= GSIA9177_GATE_BAD_CHANNEL;
    }
    if (r->stage != GSIA9177_PROBE_PROBED) {
        mask |= GSIA9177_GATE_NOT_PROBED;
    }
    if (!r->clocks_ok) {
        mask |= GSIA9177_GATE_CLOCK_OFF;
    }
    if (!r->proto_is_i2c) {
        mask |= GSIA9177_GATE_NOT_I2C;
    }
    if (!r->bus_idle) {
        mask |= GSIA9177_GATE_BUS_BUSY;
    }
    if (!r->lines_idle_high) {
        mask |= GSIA9177_GATE_LINES_LOW;
    }
    if (!r->pin_sda.valid || !r->pin_scl.valid ||
        r->pin_sda.func_sel == 0u || r->pin_scl.func_sel == 0u) {
        mask |= GSIA9177_GATE_PINMUX_BAD;
    }
    if (!r->fifo_enabled) {
        mask |= GSIA9177_GATE_FIFO_OFF;
    }
    if (channel < GSIA9177_CHANNEL_COUNT) {
        const struct gsia9177_gpio_snap *rst =
            (channel == 0u) ? &r->pin_rst_left : &r->pin_rst_right;
        /* SIA9177 reset GPIO is active-high (1 = held in reset). */
        if (!rst->valid || rst->in_level != GSIA9177_RESET_ENABLE_LEVEL) {
            mask |= GSIA9177_GATE_AMP_RESET;
        }
    }
    return mask;
}

/* Clock- and protocol-gated read-only SIA9177 chip-ID probe.
 * Guarantees ZERO I2C transactions if QUPv3 SE7 clocks, I2C protocol mode,
 * bus idle state, pinmux, FIFO, or amp reset GPIO fail readiness verification.
 */
static inline int gsia9177_probe_chip_ro_gated(
    const struct gsia9177_geni_report *geni,
    const struct gsia9177_i2c_ro_ops *ops,
    unsigned channel,
    struct gsia9177_chip_status *out,
    uint32_t *gate_mask_out)
{
    uint32_t gates = gsia9177_se7_ready_for_i2c_read(geni, channel);
    if (gate_mask_out) {
        *gate_mask_out = gates;
    }
    if (!ops || !ops->read_reg16 || !out || (gates & GSIA9177_GATE_BAD_CHANNEL) != 0u) {
        return GSIA9177_EINVAL;
    }
    if (gates != GSIA9177_GATE_OK) {
        gsia9177_zero(out, sizeof(*out));
        out->channel = (uint8_t)channel;
        const struct gsia9177_channel_info *info = gsia9177_channel_desc(channel);
        if (info) {
            out->i2c_addr = info->i2c_addr;
        }
        if ((gates & GSIA9177_GATE_CLOCK_OFF) != 0u) {
            return GSIA9177_ECLOCK;
        }
        if ((gates & (GSIA9177_GATE_NOT_PROBED | GSIA9177_GATE_NOT_I2C |
                      GSIA9177_GATE_BUS_BUSY | GSIA9177_GATE_LINES_LOW |
                      GSIA9177_GATE_PINMUX_BAD | GSIA9177_GATE_FIFO_OFF)) != 0u) {
            return GSIA9177_EIO;
        }
        return GSIA9177_ERESET;
    }
    return gsia9177_probe_chip_ro(ops, channel, 0u, out);
}

/* Freestanding bounded formatter for QUPv3 SE7 GENI read-only report. */
static inline size_t gsia9177_format_geni_status(
    const struct gsia9177_geni_report *r, char *buf, size_t cap)
{
    if (!buf || cap == 0u) {
        return 0u;
    }
    static const char hex[16] = {
        '0','1','2','3','4','5','6','7','8','9','a','b','c','d','e','f'
    };
    size_t len = 0u;
    const char *p;
    if (!r) {
        p = "GIULIA AUDIO: se7.probe report=null writes=0";
        while (*p != '\0') {
            if (len + 1u < cap) {
                buf[len] = *p;
            }
            len++;
            p++;
        }
        buf[len < cap - 1u ? len : cap - 1u] = '\0';
        return len < cap - 1u ? len : cap - 1u;
    }
    const char *keys[11] = {
        "GIULIA AUDIO: se7.probe stage=",
        " clk=",
        " proto=",
        " i2c=",
        " fw_ver=",
        " idle=",
        " ios=0x",
        " ser_clk=",
        " gate_l=0x",
        " gate_r=0x",
        " writes="
    };
    uint32_t vals[11];
    uint8_t is_hex[11] = { 0u, 0u, 0u, 0u, 0u, 0u, 1u, 0u, 1u, 1u, 0u };
    vals[0] = r->stage;
    vals[1] = r->clocks_ok;
    vals[2] = r->proto;
    vals[3] = r->proto_is_i2c;
    vals[4] = gsia9177_geni_fw_version(r);
    vals[5] = r->bus_idle;
    vals[6] = r->geni_ios;
    vals[7] = gsia9177_geni_ser_clk_enabled(r);
    vals[8] = gsia9177_se7_ready_for_i2c_read(r, 0u);
    vals[9] = gsia9177_se7_ready_for_i2c_read(r, 1u);
    vals[10] = 0u;

    for (unsigned k = 0u; k < 11u; k++) {
        p = keys[k];
        while (*p != '\0') {
            if (len + 1u < cap) {
                buf[len] = *p;
            }
            len++;
            p++;
        }
        char num[16];
        unsigned n = 0u;
        uint32_t v = vals[k];
        if (v == 0u) {
            num[n++] = '0';
        } else if (is_hex[k]) {
            while (v > 0u && n < 16u) {
                num[n++] = hex[v & 0xfu];
                v >>= 4;
            }
        } else {
            while (v > 0u && n < 16u) {
                num[n++] = (char)('0' + (v % 10u));
                v /= 10u;
            }
        }
        while (n > 0u) {
            if (len + 1u < cap) {
                buf[len] = num[n - 1u];
            }
            len++;
            n--;
        }
    }
    size_t written = len < cap - 1u ? len : cap - 1u;
    buf[written] = '\0';
    return written;
}

struct gsia9177_fmt {
    char *buf;
    size_t cap;
    size_t len;
};

static inline void gsia9177_fmt_putc(struct gsia9177_fmt *f, char c)
{
    if (f->buf && f->cap > 0u && f->len + 1u < f->cap) {
        f->buf[f->len] = c;
    }
    f->len++;
}

static inline void gsia9177_fmt_puts(struct gsia9177_fmt *f, const char *s)
{
    if (!s) {
        return;
    }
    while (*s != '\0') {
        gsia9177_fmt_putc(f, *s++);
    }
}

static inline void gsia9177_fmt_u32(struct gsia9177_fmt *f, uint32_t v)
{
    char tmp[16];
    unsigned n = 0u;
    if (v == 0u) {
        gsia9177_fmt_putc(f, '0');
        return;
    }
    while (v > 0u && n < 16u) {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (n > 0u) {
        gsia9177_fmt_putc(f, tmp[--n]);
    }
}

static inline void gsia9177_fmt_hex32(struct gsia9177_fmt *f, uint32_t v)
{
    static const char hex[16] = {
        '0','1','2','3','4','5','6','7','8','9','a','b','c','d','e','f'
    };
    char tmp[16];
    unsigned n = 0u;
    gsia9177_fmt_puts(f, "0x");
    if (v == 0u) {
        gsia9177_fmt_putc(f, '0');
        return;
    }
    while (v > 0u && n < 16u) {
        tmp[n++] = hex[v & 0xfu];
        v >>= 4;
    }
    while (n > 0u) {
        gsia9177_fmt_putc(f, tmp[--n]);
    }
}

static inline void gsia9177_fmt_gpio(struct gsia9177_fmt *f, const char *label,
    const struct gsia9177_gpio_snap *pin, unsigned include_out)
{
    gsia9177_fmt_puts(f, label);
    gsia9177_fmt_puts(f, "(v=");
    gsia9177_fmt_u32(f, pin ? (uint32_t)pin->valid : 0u);
    gsia9177_fmt_puts(f, ",mux=");
    gsia9177_fmt_u32(f, pin ? (uint32_t)pin->func_sel : 0u);
    gsia9177_fmt_puts(f, ",oe=");
    gsia9177_fmt_u32(f, pin ? (uint32_t)pin->oe : 0u);
    gsia9177_fmt_puts(f, ",in=");
    gsia9177_fmt_u32(f, pin ? (uint32_t)pin->in_level : 0u);
    if (include_out) {
        gsia9177_fmt_puts(f, ",out=");
        gsia9177_fmt_u32(f, pin ? (uint32_t)pin->out_level : 0u);
    }
    gsia9177_fmt_puts(f, ",cfg=");
    gsia9177_fmt_hex32(f, pin ? pin->cfg : 0u);
    gsia9177_fmt_putc(f, ')');
}

/* Freestanding read-only formatter for GCC SE7 clock hex (0x170c8/0x170cc/0x170d0)
 * and TLMM GPIO 78/79 (I2C4 SDA/SCL), 173/178 (SIA9177 L/R reset), and 107
 * (WCD939x reset) pinmux/cfg snapshots. Zero hardware writes.
 */
static inline size_t gsia9177_format_pinmux_clk_status(
    const struct gsia9177_geni_report *r, char *buf, size_t cap)
{
    struct gsia9177_fmt f = { buf, cap, 0u };
    if (!buf || cap == 0u) {
        return 0u;
    }
    if (!r) {
        gsia9177_fmt_puts(&f, "GIULIA AUDIO: sia9177_pins report=null writes=0");
        size_t written = f.len < (cap - 1u) ? f.len : (cap - 1u);
        buf[written] = '\0';
        return written;
    }
    gsia9177_fmt_puts(&f, "GIULIA AUDIO: sia9177_pins clk(s7_cbcr=");
    gsia9177_fmt_hex32(&f, r->gcc_s7);
    gsia9177_fmt_puts(&f, ",s7_cmd=");
    gsia9177_fmt_hex32(&f, r->gcc_s7_cmd_rcgr);
    gsia9177_fmt_puts(&f, ",s7_cfg=");
    gsia9177_fmt_hex32(&f, r->gcc_s7_cfg_rcgr);
    gsia9177_fmt_puts(&f, ",s_ahb=");
    gsia9177_fmt_hex32(&f, r->gcc_s_ahb);
    gsia9177_fmt_puts(&f, ",core=");
    gsia9177_fmt_hex32(&f, r->gcc_core);
    gsia9177_fmt_puts(&f, ",vote1=");
    gsia9177_fmt_hex32(&f, r->gcc_vote1);
    gsia9177_fmt_puts(&f, ") ");
    gsia9177_fmt_gpio(&f, "sda78", &r->pin_sda, 0u);
    gsia9177_fmt_putc(&f, ' ');
    gsia9177_fmt_gpio(&f, "scl79", &r->pin_scl, 0u);
    gsia9177_fmt_putc(&f, ' ');
    gsia9177_fmt_gpio(&f, "rst_l173", &r->pin_rst_left, 1u);
    gsia9177_fmt_putc(&f, ' ');
    gsia9177_fmt_gpio(&f, "rst_r178", &r->pin_rst_right, 1u);
    gsia9177_fmt_putc(&f, ' ');
    gsia9177_fmt_gpio(&f, "wcd107", &r->pin_rst_wcd, 1u);
    gsia9177_fmt_puts(&f, " gate_l=");
    gsia9177_fmt_hex32(&f, gsia9177_se7_ready_for_i2c_read(r, 0u));
    gsia9177_fmt_puts(&f, " gate_r=");
    gsia9177_fmt_hex32(&f, gsia9177_se7_ready_for_i2c_read(r, 1u));
    gsia9177_fmt_puts(&f, " writes=0");
    size_t written = f.len < (cap - 1u) ? f.len : (cap - 1u);
    buf[written] = '\0';
    return written;
}
#endif
