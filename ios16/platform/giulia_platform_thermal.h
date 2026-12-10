/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SM8650 Qualcomm TSENS v2 (qcom,tsens-v2) read-only thermal sensor decoder.
 * Hardware addresses and sensor counts verified against OnePlus Ace 5
 * runtime.dtb (/soc/tsens0@c228000, tsens1@c229000, tsens2@c22a000) and
 * /proc/iomem; register offsets match Linux drivers/thermal/qcom/tsens-v2.c.
 * Pure integer logic shared with host tests (-mgeneral-regs-only safe).
 */
#ifndef GIULIA_PLATFORM_THERMAL_H
#define GIULIA_PLATFORM_THERMAL_H
#include <stdint.h>
#include <stddef.h>

#define GTS_CTRL_COUNT        3u
#define GTS_MAX_SENSORS       16u
#define GTS_TOTAL_SENSORS     44u   /* 15 + 16 + 13 on SM8650 */
#define GTS_TM_SIZE           0x1000u

/* Linux drivers/thermal/qcom/tsens-v2.c TM register offsets. */
#define GTS_TM_SN_STATUS_OFF  0x00a0u /* 4-byte stride per sensor (0..15) */
#define GTS_TM_TRDY_OFF       0x00e4u /* bit 0: controller ready (TRDY)   */

/* TM_Sn_STATUS bitfields: LAST_TEMP [11:0] (signed 0.1 C), VALID bit 21. */
#define GTS_LAST_TEMP_MASK    0x0fffu
#define GTS_LAST_TEMP_SIGN    0x0800u
#define GTS_VALID_BIT         (1u << 21)
#define GTS_MAX_READ_RETRY    8u

/* Sanity bounds in deciCelsius (0.1 C) to reject bus garbage / faults. */
#define GTS_TEMP_MIN_DC       (-400)   /* -40.0 C */
#define GTS_TEMP_MAX_DC       1500     /* 150.0 C */
#define GTS_TEMP_INVALID      (-32768)

struct gts_ctrl_desc {
    const char *name;
    uint64_t tm_phys;
    uint64_t srot_phys;
    unsigned sensor_count;
};

static const struct gts_ctrl_desc gts_sm8650_ctrls[GTS_CTRL_COUNT] = {
    { "tsens0", 0x0c228000ULL, 0x0c222000ULL, 15u },
    { "tsens1", 0x0c229000ULL, 0x0c223000ULL, 16u },
    { "tsens2", 0x0c22a000ULL, 0x0c224000ULL, 13u },
};

static inline const char *gts_sensor_name(unsigned ctrl, unsigned sensor)
{
    static const char *const names[GTS_CTRL_COUNT][GTS_MAX_SENSORS] = {
        {
            "aoss-0", "cpuss-0", "cpuss-1", "cpuss-2", "cpuss-3",
            "cpu-2-0-0", "cpu-2-0-1", "cpu-2-1-0", "cpu-2-1-1",
            "cpu-2-2-0", "cpu-2-2-1", "cpu-1-0-0", "cpu-1-0-1",
            "cpu-1-1-0", "cpu-1-1-1", NULL
        },
        {
            "aoss-1", "cpu-1-2-0", "cpu-1-2-1", "cpu-1-2-2",
            "cpu-0-0-0", "cpu-0-1-0", "nsphvx-0", "nsphvx-1",
            "nsphmx-0", "nsphmx-1", "nsphmx-2", "nsphmx-3",
            "video", "ddr", "camera-0", "camera-1"
        },
        {
            "aoss-2", "gpuss-0", "gpuss-1", "gpuss-2", "gpuss-3",
            "gpuss-4", "gpuss-5", "gpuss-6", "gpuss-7",
            "mdmss-0", "mdmss-1", "mdmss-2", "mdmss-3",
            NULL, NULL, NULL
        },
    };
    if (ctrl >= GTS_CTRL_COUNT || sensor >= gts_sm8650_ctrls[ctrl].sensor_count) {
        return "unknown";
    }
    return names[ctrl][sensor] ? names[ctrl][sensor] : "unknown";
}

static inline int gts_is_cpu_sensor(unsigned ctrl, unsigned sensor)
{
    if (ctrl == 0u && sensor >= 1u && sensor <= 14u) return 1;
    if (ctrl == 1u && sensor >= 1u && sensor <= 5u) return 1;
    return 0;
}

/* Decode one TM_Sn_STATUS 32-bit word into deciCelsius (0.1 C).
 * Returns 1 if valid and within [-40.0 C, +150.0 C], else 0. */
static inline int gts_decode_status_dc(uint32_t raw, int32_t *out_dc)
{
    if (!out_dc) return 0;
    if (raw == 0xffffffffu || raw == 0u) return 0;
    if ((raw & GTS_VALID_BIT) == 0u) return 0;
    uint32_t code = raw & GTS_LAST_TEMP_MASK;
    int32_t dc = (code & GTS_LAST_TEMP_SIGN)
        ? ((int32_t)code - 4096)
        : (int32_t)code;
    if (dc < GTS_TEMP_MIN_DC || dc > GTS_TEMP_MAX_DC) return 0;
    *out_dc = dc;
    return 1;
}

/* Pure-integer formatting helpers for deciCelsius (zero float/double). */
static inline const char *gts_temp_sign(int32_t dc)
{
    return (dc != GTS_TEMP_INVALID && dc < 0) ? "-" : "";
}

static inline int32_t gts_temp_whole(int32_t dc)
{
    if (dc == GTS_TEMP_INVALID) return 0;
    int32_t mag = dc < 0 ? -dc : dc;
    return mag / 10;
}

static inline int32_t gts_temp_frac(int32_t dc)
{
    if (dc == GTS_TEMP_INVALID) return 0;
    int32_t mag = dc < 0 ? -dc : dc;
    return mag % 10;
}

struct gts_io {
    void *cookie;
    uint32_t (*read)(void *cookie, unsigned ctrl, unsigned off);
    int (*is_mapped)(void *cookie, unsigned ctrl);
};

struct gts_snapshot {
    unsigned mapped_ctrls;
    unsigned ready_ctrls;
    unsigned valid_sensors;
    int32_t peak_dc;
    int32_t cpu_peak_dc;
    unsigned peak_ctrl;
    unsigned peak_sensor;
    int32_t temp_dc[GTS_CTRL_COUNT][GTS_MAX_SENSORS];
    uint8_t valid[GTS_CTRL_COUNT][GTS_MAX_SENSORS];
};

static inline void gts_snapshot_reset(struct gts_snapshot *out)
{
    if (!out) return;
    out->mapped_ctrls = 0u;
    out->ready_ctrls = 0u;
    out->valid_sensors = 0u;
    out->peak_dc = GTS_TEMP_INVALID;
    out->cpu_peak_dc = GTS_TEMP_INVALID;
    out->peak_ctrl = 0u;
    out->peak_sensor = 0u;
    for (unsigned c = 0u; c < GTS_CTRL_COUNT; c++) {
        for (unsigned s = 0u; s < GTS_MAX_SENSORS; s++) {
            out->temp_dc[c][s] = GTS_TEMP_INVALID;
            out->valid[c][s] = 0u;
        }
    }
}

/* Sample all mapped SM8650 TSENS v2 TM blocks safely (read-only, fail-safe).
 * Returns the number of valid sensors sampled (0 if unmapped/unreadable). */
static inline unsigned gts_sample_all(const struct gts_io *io, struct gts_snapshot *out)
{
    if (!out) return 0u;
    gts_snapshot_reset(out);
    if (!io || !io->read) return 0u;

    for (unsigned c = 0u; c < GTS_CTRL_COUNT; c++) {
        if (io->is_mapped && !io->is_mapped(io->cookie, c)) {
            continue;
        }
        out->mapped_ctrls++;
        uint32_t trdy = io->read(io->cookie, c, GTS_TM_TRDY_OFF);
        if (trdy == 0xffffffffu) {
            continue;
        }
        unsigned retries = 1u;
        if ((trdy & 1u) != 0u) {
            out->ready_ctrls++;
            retries = GTS_MAX_READ_RETRY;
        }
        unsigned count = gts_sm8650_ctrls[c].sensor_count;
        for (unsigned s = 0u; s < count; s++) {
            unsigned off = GTS_TM_SN_STATUS_OFF + 4u * s;
            int32_t dc = GTS_TEMP_INVALID;
            int ok = 0;
            for (unsigned attempt = 0u; attempt < retries; attempt++) {
                uint32_t raw = io->read(io->cookie, c, off);
                if (raw == 0xffffffffu) {
                    break;
                }
                if (gts_decode_status_dc(raw, &dc)) {
                    ok = 1;
                    break;
                }
                /* If bus reads all-zero, avoid pointless retries. */
                if (raw == 0u) {
                    break;
                }
            }
            if (!ok) {
                continue;
            }
            out->temp_dc[c][s] = dc;
            out->valid[c][s] = 1u;
            out->valid_sensors++;
            if (out->peak_dc == GTS_TEMP_INVALID || dc > out->peak_dc) {
                out->peak_dc = dc;
                out->peak_ctrl = c;
                out->peak_sensor = s;
            }
            if (gts_is_cpu_sensor(c, s)) {
                if (out->cpu_peak_dc == GTS_TEMP_INVALID || dc > out->cpu_peak_dc) {
                    out->cpu_peak_dc = dc;
                }
            }
        }
    }
    return out->valid_sensors;
}

#endif
