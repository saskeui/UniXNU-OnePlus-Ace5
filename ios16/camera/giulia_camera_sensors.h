/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * OnePlus Ace 5 (SM8650 / giulia) 4-camera sensor hardware descriptor table,
 * RPMh PM8010M camera LDO metadata, and strict TZ-GPIO safety validator.
 *
 * Every bus index, GPIO, clock, and voltage matches Ace 5 stock runtime.dts.
 * Strictly integer-only (-mgeneral-regs-only, zero float/NEON).
 */
#ifndef GIULIA_CAMERA_SENSORS_H
#define GIULIA_CAMERA_SENSORS_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GCAM_SENSOR_COUNT       4u
#define GCAM_BUS_TYPE_CCI       1u
#define GCAM_BUS_TYPE_GENI_I2C  2u

struct gcam_sensor_desc {
    const char *name;
    const char *role;
    const char *vdig_vrm;
    const char *vana_vrm;
    const char *vio_vrm;
    uint32_t    cell_index;
    uint32_t    bus_type;       /* GCAM_BUS_TYPE_CCI or GCAM_BUS_TYPE_GENI_I2C */
    uint32_t    bus_index;      /* CCI 0..2 or QUP2_SE1 */
    uint32_t    cci_master;     /* 0 or 1 */
    uint32_t    csiphy_index;   /* DT csiphy-sd-index */
    uint32_t    mclk_gpio;      /* TLMM GPIO */
    uint32_t    reset_gpio;     /* TLMM GPIO */
    uint32_t    mclk_hz;        /* 19.2 MHz nominal */
    uint32_t    vdig_uv;
    uint32_t    vana_uv;
    uint32_t    vio_uv;
    uint16_t    chip_id_reg;
    uint16_t    expected_chip_id;
    uint8_t     sensor_sid7;    /* 7-bit I2C slave address */
    uint8_t     eeprom_sid7;    /* 7-bit EEPROM slave address (0 if none) */
    uint16_t    reserved0;
    uint32_t    reserved1;
};

static const struct gcam_sensor_desc k_gcam_ace5_sensors[GCAM_SENSOR_COUNT] = {
    {
        /* Rear Main 50 MP Sony IMX906 (OIS + AF + QSC + EEPROM 0xA0) */
        "IMX906", "rear-main", "ldom1", "ldom6", "ldom5",
        0u, GCAM_BUS_TYPE_CCI, 0u, 1u, 1u,
        101u, 82u, 19200000u,
        1100000u, 1800000u, 1800000u,
        0x0016u, 0x0906u, 0x10u, 0x50u, 0u, 0u
    },
    {
        /* Rear Ultrawide 8 MP Sony IMX355 (CCI0 Master 0, GPIO 113/114) */
        "IMX355", "rear-ultrawide", "ldog2", "ldom4", "ldom5",
        1u, GCAM_BUS_TYPE_CCI, 0u, 0u, 0u,
        102u, 14u, 19200000u,
        1200000u, 2800000u, 1800000u,
        0x0016u, 0x0355u, 0x1au, 0x51u, 0u, 0u
    },
    {
        /* Rear Macro 2 MP OmniVision OV02B (CCI1 Master 0, GPIO 117/118) */
        "OV02B", "rear-macro", "", "ldom4", "ldom5",
        2u, GCAM_BUS_TYPE_CCI, 1u, 0u, 3u,
        100u, 110u, 19200000u,
        0u, 2800000u, 1800000u,
        0x0002u, 0x002bu, 0x3cu, 0x52u, 0u, 0u
    },
    {
        /* Front Selfie 16 MP Sony IMX480 (QUPv3_2 SE1 I2C 0x00884000, AON cam) */
        "IMX480", "front-selfie", "ldom2", "ldom4", "ldom5",
        3u, GCAM_BUS_TYPE_GENI_I2C, 1u, 0u, 4u,
        104u, 7u, 19200000u,
        1050000u, 2800000u, 1800000u,
        0x0016u, 0x0480u, 0x10u, 0x54u, 0u, 0u
    }
};

static inline const struct gcam_sensor_desc *gcam_sensor_get(uint32_t idx)
{
    if (idx >= GCAM_SENSOR_COUNT)
        return (const struct gcam_sensor_desc *)0;
    return &k_gcam_ace5_sensors[idx];
}

/* TrustZone-reserved GPIOs on SM8650 Ace 5 that MUST NEVER be touched. */
static inline int gcam_gpio_is_tz_reserved(uint32_t gpio)
{
    return (gpio == 36u || gpio == 37u || gpio == 38u || gpio == 39u || gpio == 74u) ? 1 : 0;
}

static inline int gcam_validate_ace5_sensor_table(void)
{
    uint32_t i;
    for (i = 0u; i < GCAM_SENSOR_COUNT; ++i) {
        const struct gcam_sensor_desc *s = &k_gcam_ace5_sensors[i];
        if (s->cell_index != i)
            return -1;
        if (gcam_gpio_is_tz_reserved(s->mclk_gpio) ||
            gcam_gpio_is_tz_reserved(s->reset_gpio))
            return -2;
        if (s->sensor_sid7 == 0u || s->sensor_sid7 > 0x7fu)
            return -3;
        if (s->eeprom_sid7 > 0x7fu)
            return -4;
        if (s->mclk_hz == 0u)
            return -5;
    }
    return 0;
}

/* Read-only SM8650 aop_cmd_db_region@81c60000 VRM address lookup (zero hardware writes). */
#define GCAM_CMD_DB_PHYS_ADDR       UINT32_C(0x81c60000)
#define GCAM_CMD_DB_MAX_BYTES       UINT32_C(0x20000)
#define GCAM_CMD_DB_MAGIC           UINT32_C(0x0c0330db)
#define GCAM_CMD_DB_VERSION         UINT32_C(1)
#define GCAM_CMD_DB_HEADER_BYTES    UINT32_C(144)
#define GCAM_CMD_DB_ENTRY_BYTES     UINT32_C(24)

static inline uint16_t gcam_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8u));
}

static inline uint32_t gcam_le32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8u) |
           ((uint32_t)p[2] << 16u) |
           ((uint32_t)p[3] << 24u);
}

/* Look up a named RPMh VRM rail (e.g. "ldom1", "ldog2") in SM8650 cmd-db.
 * Returns 0 on hit (writes VRM address into *addr_out), <0 on miss/invalid. */
static inline int gcam_cmd_db_lookup_vrm(const void *buf, size_t len,
                                         const char *name, uint32_t *addr_out)
{
    const uint8_t *base = (const uint8_t *)buf;
    uint8_t key[8];
    size_t nlen = 0u;
    uint32_t i;

    if (!base || !name || !addr_out)
        return -1;
    *addr_out = 0u;
    if (len < (size_t)GCAM_CMD_DB_HEADER_BYTES || len > (size_t)GCAM_CMD_DB_MAX_BYTES)
        return -2;
    if (gcam_le32(base + 4u) != GCAM_CMD_DB_MAGIC ||
        gcam_le32(base + 0u) != GCAM_CMD_DB_VERSION)
        return -3;

    for (i = 0u; i < 8u; ++i)
        key[i] = 0u;
    while (name[nlen] != '\0') {
        if (nlen >= 8u)
            return -1;
        key[nlen] = (uint8_t)name[nlen];
        ++nlen;
    }
    if (nlen == 0u)
        return -1;

    for (i = 0u; i < 8u; ++i) {
        const uint8_t *rh = base + 8u + (size_t)i * 16u;
        uint16_t slv_id = gcam_le16(rh + 0u);
        uint16_t hdr_off = gcam_le16(rh + 2u);
        uint16_t cnt = gcam_le16(rh + 6u);
        size_t hdr_start, hdr_bytes;
        uint32_t j;

        if (!slv_id)
            break;
        hdr_start = (size_t)GCAM_CMD_DB_HEADER_BYTES + (size_t)hdr_off;
        hdr_bytes = (size_t)cnt * (size_t)GCAM_CMD_DB_ENTRY_BYTES;
        if (hdr_start > len || hdr_bytes > len - hdr_start)
            return -2;

        for (j = 0u; j < (uint32_t)cnt; ++j) {
            const uint8_t *ent = base + hdr_start + (size_t)j * (size_t)GCAM_CMD_DB_ENTRY_BYTES;
            uint32_t k;
            int match = 1;
            for (k = 0u; k < 8u; ++k) {
                if (ent[k] != key[k]) {
                    match = 0;
                    break;
                }
            }
            if (match) {
                *addr_out = gcam_le32(ent + 16u);
                return 0;
            }
        }
    }
    return -4;
}

#ifdef __cplusplus
}
#endif

#endif /* GIULIA_CAMERA_SENSORS_H */
