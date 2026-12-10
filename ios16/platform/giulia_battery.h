/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SM8650 (OnePlus Ace 5 / giulia) Battery Telemetry & IOPMPowerSource Model.
 *
 * Hardware provenance (Ace 5 runtime.dts, live Wave 3 silicon logs, and
 * OnePlusOSS/android_kernel_oneplus_sm8650 commit d763ed47deec55451366c1187f813f2f309d88a7):
 *   - Primary SPMI v7 Arbiter (/soc/qcom,spmi@c42d000):
 *       CORE     = 0x0c400000 (size 0x4000, version 0x70010000, 896 channels)
 *       OWNER    = 0x0c42d000 (size 0x1000, EE owner bits [2:0] == 0 -> APPS EE0)
 *       OBSERVER = 0x0c440000 (size 0x8000, stride 0x20/APID, read-only EXT_READL)
 *   - PM8550B (SID 7) BCL v5 (/soc/qcom,spmi@c42d000/qcom,pm8550b@7/bcl@4700):
 *       PPID 0x747, live-confirmed EE0 owned (bcl_own=1) on Ace 5 silicon.
 *       drivers/thermal/qcom/qti_bcl_pmic5.c:
 *         BCL_REVISION2 (0x01) = dig_major (>= 5 -> BCL Gen4 16-bit LE VBAT/IBAT)
 *         ANA_MAJOR     (0x03) = ana_major (>= 3 -> 61037 nA/LSB IBAT)
 *         BCL_PARAM_1   (0x0e) = bit0 HAS_ADC, bit2 HAS_IBAT_ADC
 *         BCL_MONITOR_EN(0x46) = bit7 monitor enable
 *         BCL_VBAT_READ (0x76..0x77): 16-bit LE * 194637 nV/LSB (rev>=5),
 *                                     or 8-bit * 49827 uV/LSB (rev<5)
 *         BCL_IBAT_READ (0x86..0x87): 16-bit signed LE (+ = discharge)
 *         BPM_SYNC_VBAT (0xa4..0xa5) / BPM_MIN_VBAT (0xa6..0xa7): 16-bit LE backup
 *   - PM8550 (SID 1) BCL v5 (/soc/qcom,spmi@c42d000/qcom,pm8550@1/bcl@4700):
 *       PPID 0x147, secondary VPH/BCL v5 peripheral (same register layout).
 *   - PMK8550 (SID 0) ADC5-Gen3 (/soc/qcom,spmi@c42d000/qcom,pmk8550@0/vadc@9000):
 *       PPID 0x090 / 0x091 (SDAM0/SDAM1), live-confirmed EE0 owned (adc_own=1).
 *       drivers/iio/adc/qcom-spmi-adc5-gen3.c + qcom-vadc-common.c:
 *         STATUS1 (0x46), EOC_STS (0x4a), SID (0x4f & 0xf), PERPH_CH (0x50 & 7 = slot),
 *         ADC_CH_SEL_CTL (0x54: 0x8f=vbat_sns_qbg, 0x8e=vph_pwr),
 *         CH_DATA(slot) = 0x5c + 2*slot (16-bit LE),
 *         full_scale_code_volt = 0x70e4 (28900), Vref = 1875 mV, pre-scaling 1:3.
 *   - PM8550B (SID 7) QBG / SCHG USBIN (PPID 0x74f / 0x726):
 *       Live-confirmed ADSP / PMIC-Glink owned (qbg_own=0 on APPS EE0).
 *   - Battery pack (OnePlus Ace 5 PKG110, runtime.dts oplus,batt_num = <0x01>):
 *       Single-cell (1S) 6415 mAh Si-C cell (3.20 V .. 4.65 V operating guard).
 *
 * Safety invariants:
 *   1. ZERO PMIC writes: no writer channel (0x0c500000) is ever mapped or written.
 *   2. Strict EE0 ownership gate: EVERY SPMI peripheral checks APID uniqueness
 *      and EE0 ownership (owner_ee == 0) BEFORE issuing any observer read.
 *      When owned == 0, ZERO observer transactions are issued to that APID.
 *   3. Honest source reporting: telemetry_source is "spmi-live" ONLY when an
 *      EE0-owned SPMI peripheral yields a sanity-validated hardware reading;
 *      otherwise "usb-vbus-calibrated" (never spoofing live hardware access).
 *   4. Pure integer arithmetic (-mgeneral-regs-only, zero float/double).
 */
#ifndef GIULIA_BATTERY_H
#define GIULIA_BATTERY_H
#include <stdint.h>
#include <stddef.h>

/* Primary SM8650 SPMI v7 physical bases (verified from Ace 5 runtime.dtb). */
#define GBAT_SPMI_CORE_PA             0x0c400000ULL
#define GBAT_SPMI_CORE_SIZE           0x4000u
#define GBAT_SPMI_OWNER_PA            0x0c42d000ULL
#define GBAT_SPMI_OWNER_SIZE          0x1000u
#define GBAT_SPMI_OBSERVER_PA         0x0c440000ULL
#define GBAT_SPMI_OBSERVER_SIZE       0x8000u
#define GBAT_SPMI_MAX_APIDS           1024u
#define GBAT_SPMI_ARB_V7              7u
#define GBAT_SPMI_EE_APPS             0u

/* Verified Ace 5 PMIC PPIDs = (SID << 8) | PID. */
#define GBAT_PPID_PM8550B_BCL         0x747u  /* PM8550B bcl@4700 (qcom,bcl-v5) */
#define GBAT_PPID_PM8550_BCL          0x147u  /* PM8550  bcl@4700 (qcom,bcl-v5) */
#define GBAT_PPID_PMK8550_ADC0        0x090u  /* PMK8550 vadc@9000 SDAM0 */
#define GBAT_PPID_PMK8550_ADC1        0x091u  /* PMK8550 vadc@9000 SDAM1 */
#define GBAT_PPID_PM8550B_QBG         0x74fu  /* PM8550B QBG (ADSP owned) */
#define GBAT_PPID_PM8550B_USBIN       0x726u  /* PM8550B SCHG USBIN (ADSP owned) */

/* Standard Qualcomm SPMI peripheral identification offsets (read-only). */
#define GBAT_REG_REV1                 0x00u
#define GBAT_REG_REV2                 0x01u
#define GBAT_REG_ANA_MAJOR            0x03u
#define GBAT_REG_PERPH_TYPE           0x04u
#define GBAT_REG_PERPH_SUBTYPE        0x05u
#define GBAT_REG_INT_RT_STS           0x10u

/* PM8550B / PM8550 BCL v5 read-only registers (qti_bcl_pmic5.c). */
#define GBAT_BCL_PARAM_1              0x0eu
#define GBAT_BCL_PARAM_2              0x0fu
#define GBAT_BCL_MONITOR_EN           0x46u
#define GBAT_BCL_MONITOR_EN_BIT       0x80u
#define GBAT_BCL_VBAT_CONV_REQ        0x72u   /* legacy Gen2 flag, not VBAT data */
#define GBAT_BCL_VBAT_READ            0x76u   /* 0x76..0x77 (16-bit LE if rev>=5) */
#define GBAT_BCL_IBAT_READ            0x86u   /* 0x86..0x87 (16-bit signed LE) */
#define GBAT_BCL_BPM_SYNC_VBAT        0xa4u   /* 0xa4..0xa5 (16-bit LE BPM sync) */
#define GBAT_BCL_BPM_MIN_VBAT         0xa6u   /* 0xa6..0xa7 (16-bit LE BPM min) */

#define GBAT_BCL_GEN3_MAJOR_REV       4u
#define GBAT_BCL_GEN4_MAJOR_REV       5u
#define GBAT_BCL_GEN4_ANA_MAJOR       3u
#define GBAT_BCL_PARAM_HAS_ADC        0x01u
#define GBAT_BCL_PARAM_HAS_IBAT       0x04u
#define GBAT_BCL_VBAT_NO_READING_8    127u
#define GBAT_BCL_VBAT_NO_READING_16   0x7fffu
#define GBAT_BCL_VBAT_SCALE_UV_8      49827u  /* 194.636 uV * 256 (rev < 5) */
#define GBAT_BCL_VBAT_SCALE_NV_16     194637u /* 64.879 uV * 3 VD (rev >= 5) */
#define GBAT_BCL_IBAT_SCALE_NA_R5     61037u  /* rev >= 5 && ana >= 3 */
#define GBAT_BCL_IBAT_SCALE_NA_COT    366220u /* rev >= 5 && ana < 3 */
#define GBAT_BCL_IBAT_MAX_ABS_MA      15000

/* PMK8550 ADC5-Gen3 SDAM read-only offsets (qcom-adc5-gen3-common.h & qcom-spmi-adc5-gen3.c). */
#define GBAT_ADC5_GEN3_STATUS1        0x46u
#define GBAT_ADC5_GEN3_STATUS_EOC     0x01u
#define GBAT_ADC5_GEN3_STATUS_FAULT   0x80u
#define GBAT_ADC5_GEN3_EOC_STS        0x4au
#define GBAT_ADC5_GEN3_SID            0x4fu
#define GBAT_ADC5_GEN3_SID_MASK       0x0fu
#define GBAT_ADC5_GEN3_PERPH_CH       0x50u   /* virtual SDAM channel slot [2:0] */
#define GBAT_ADC5_GEN3_SLOT_MASK      0x07u
#define GBAT_ADC5_GEN3_CH_SEL_CTL     0x54u   /* hardware ADC channel ID */
#define GBAT_ADC5_GEN3_DATA0_BASE     0x5cu   /* CH_DATA0(slot) = 0x5c + 2*slot */
#define GBAT_ADC5_CH_VBAT_QBG         0x8fu   /* pm8550b_vbat_sns_qbg (SID 7, 1:3) */
#define GBAT_ADC5_CH_VPH_PWR          0x8eu   /* pm8550b/pm8550 vph_pwr (SID 7/1, 1:3) */
#define GBAT_ADC5_VREF_MV             1875u
#define GBAT_ADC5_PRESCALE_DEN        3u      /* 1:3 voltage divider */
#define GBAT_ADC5_FULL_SCALE_VOLT     0x70e4u /* 28900 (adc5_gen3_data_pmic) */
#define GBAT_ADC5_MAX_CODE            0x7fffu /* VADC5_MAX_CODE; 0x8000 = invalid */

/* PM8550B SCHG USBIN RT_STS bit (USBIN_PLUGIN_RT_STS). */
#define GBAT_USBIN_PLUGIN_BIT         0x10u

/* OnePlus Ace 5 (PKG110) nominal single-cell (1S) Si-C battery parameters & guards. */
#define GBAT_DESIGN_CAPACITY_MAH      6415u
#define GBAT_VOLTAGE_MIN_MV           3200u
#define GBAT_VOLTAGE_MAX_MV           4650u
#define GBAT_TEMP_MIN_DC              (-200)  /* -20.0 C */
#define GBAT_TEMP_MAX_DC              850     /* +85.0 C */
#define GBAT_TEMP_DEFAULT_DC          250     /* +25.0 C conservative fallback */
#define GBAT_CAL_SOC_PCT              85u     /* Healthy calibrated fallback SOC */
#define GBAT_CAL_MV_VBUS_ON           4150u
#define GBAT_CAL_MV_VBUS_OFF          3980u
#define GBAT_CAL_MA_VBUS_ON           500
#define GBAT_CAL_MA_VBUS_OFF          (-350)

/* Read-only SPMI address spaces (intentionally NO writer space). */
enum gbat_spmi_space {
    GBAT_SPMI_CORE = 0,
    GBAT_SPMI_OWNER = 1,
    GBAT_SPMI_OBSERVER = 2
};

enum gbat_probe_err {
    GBAT_OK = 0,
    GBAT_ERR_ARG = 1,
    GBAT_ERR_VERSION = 2,
    GBAT_ERR_CHANNEL = 3,
    GBAT_ERR_UNOWNED = 4,
    GBAT_ERR_IO = 5,
    GBAT_ERR_TIMEOUT = 6,
    GBAT_ERR_CHANGED = 7,
    GBAT_ERR_INVALID_DATA = 8
};

enum gbat_source_kind {
    GBAT_SRC_USB_VBUS_CALIBRATED = 0,
    GBAT_SRC_SPMI_LIVE = 1
};

struct gbat_spmi_io {
    void *context;
    uint32_t (*read)(void *context, unsigned space, unsigned offset);
    void (*write_obs)(void *context, unsigned offset, uint32_t value);
    void (*delay_us)(void *context, unsigned us);
};

struct gbat_spmi_channel {
    unsigned ppid;
    unsigned apid;
    unsigned present;
    unsigned owned;
    unsigned owner_ee;
    uint32_t mapping;
    unsigned perph_type;
    unsigned perph_subtype;
};

struct gbat_bcl_diag {
    unsigned ppid;
    unsigned type;
    unsigned subtype;
    unsigned rev_major;
    unsigned rev_minor;
    unsigned ana_major;
    unsigned param1;
    unsigned mon_en;
    unsigned vbat_raw;
    unsigned vbat_raw_mv;
    unsigned ibat_raw;
    unsigned ibat_valid;
    int32_t ibat_ma;          /* IOPMPowerSource sign: +charging, -discharging */
};

struct gbat_adc_diag {
    unsigned ppid;
    unsigned type;
    unsigned status1;
    unsigned eoc_sts;
    unsigned sid;
    unsigned slot;
    unsigned ch_sel;
    unsigned raw;
    unsigned mv;
};

struct gbat_snapshot {
    uint32_t spmi_version;
    uint32_t spmi_channels;
    uint32_t spmi_status;
    int spmi_err;
    struct gbat_spmi_channel bcl;   /* PM8550B BCL v5 (0x747) */
    struct gbat_spmi_channel bcl1;  /* PM8550  BCL v5 (0x147) */
    struct gbat_spmi_channel adc0;  /* PMK8550 ADC5-Gen3 SDAM0 (0x090) */
    struct gbat_spmi_channel adc1;  /* PMK8550 ADC5-Gen3 SDAM1 (0x091) */
    struct gbat_spmi_channel qbg;   /* PM8550B QBG (0x74f) */
    struct gbat_spmi_channel usbin; /* PM8550B SCHG USBIN (0x726) */
    struct gbat_bcl_diag bcl_diag;
    struct gbat_adc_diag adc_diag;
    unsigned source;          /* enum gbat_source_kind */
    unsigned spmi_owned;      /* 1 if any battery telemetry PPID is EE0-owned */
    unsigned hw_sample_valid; /* 1 only when live EE0-owned SPMI reading validated */
    unsigned vbus_online;     /* 1 when USB/external power detected */
    unsigned is_charging;
    unsigned fully_charged;
    unsigned soc_pct;         /* 1..100 */
    unsigned mv;              /* 3200..4650 */
    int32_t ma;               /* +charging, -discharging */
    int32_t temp_dc;          /* deciCelsius (0.1 C) */
    unsigned temp_estimated;  /* 1 when temperature is not from PMIC battery NTC */
    unsigned cycle_count;
    int32_t time_remaining;   /* minutes, -1 when unknown */
    unsigned pmic_writes;     /* invariant: always 0 (strictly read-only probe) */
    unsigned observer_reads;
};

struct gbat_power_source_props {
    unsigned battery_installed;
    unsigned external_connected;
    unsigned external_charge_capable;
    unsigned is_charging;
    unsigned fully_charged;
    unsigned at_warn_level;
    unsigned at_critical_level;
    unsigned soc_pct;
    unsigned current_capacity;
    unsigned max_capacity;
    unsigned design_capacity;
    unsigned voltage_mv;
    int32_t amperage_ma;
    int32_t temperature_cc;   /* centidegrees C (iOS IOPMPowerSource convention) */
    unsigned cycle_count;
    int32_t time_remaining;   /* minutes, -1 when unknown */
    unsigned hw_sample_valid;
    unsigned temp_estimated;
    unsigned fallback_active;
    const char *telemetry_source;
};

static inline const char *gbat_source_name(unsigned source)
{
    return source == GBAT_SRC_SPMI_LIVE ? "spmi-live" : "usb-vbus-calibrated";
}

/* Piecewise-linear single-cell (1S) Li-Ion / Si-C OCV-to-SOC estimator (integer only).
 * Returns monotonic percentage in [1, 100]; never returns 0 on valid voltage. */
static inline unsigned gbat_soc_from_mv(unsigned mv)
{
    static const unsigned k_mv[10] = {
        3400u, 3500u, 3600u, 3700u, 3800u, 3900u, 4000u, 4120u, 4280u, 4450u
    };
    static const unsigned k_soc[10] = {
        1u, 5u, 12u, 22u, 40u, 58u, 72u, 85u, 94u, 100u
    };
    if (mv <= k_mv[0]) return k_soc[0];
    if (mv >= k_mv[9]) return 100u;
    for (unsigned i = 1u; i < 10u; i++) {
        if (mv < k_mv[i]) {
            unsigned num = (mv - k_mv[i - 1u]) * (k_soc[i] - k_soc[i - 1u]);
            unsigned den = k_mv[i] - k_mv[i - 1u];
            return k_soc[i - 1u] + (num / den);
        }
    }
    return 100u;
}

static inline unsigned gbat_bcl_decode_vbat_mv(unsigned dig_major, unsigned raw)
{
    if (dig_major >= GBAT_BCL_GEN4_MAJOR_REV) {
        if (raw == 0u || raw == GBAT_BCL_VBAT_NO_READING_16 || raw >= 0xffffu) {
            return 0u;
        }
        return (unsigned)(((uint64_t)raw * (uint64_t)GBAT_BCL_VBAT_SCALE_NV_16) / 1000000ULL);
    }
    raw &= 0xffu;
    if (raw == 0u || raw == GBAT_BCL_VBAT_NO_READING_8 || raw == 0xffu) {
        return 0u;
    }
    return (unsigned)(((uint64_t)raw * (uint64_t)GBAT_BCL_VBAT_SCALE_UV_8) / 1000ULL);
}

static inline unsigned gbat_adc5_decode_vbat_mv(unsigned raw)
{
    if (raw == 0u || raw > GBAT_ADC5_MAX_CODE) {
        return 0u;
    }
    return (unsigned)(((uint64_t)raw * (uint64_t)GBAT_ADC5_VREF_MV *
                       (uint64_t)GBAT_ADC5_PRESCALE_DEN) /
                      (uint64_t)GBAT_ADC5_FULL_SCALE_VOLT);
}

static inline void gbat_channel_reset(struct gbat_spmi_channel *ch, unsigned ppid)
{
    if (!ch) return;
    ch->ppid = ppid;
    ch->apid = GBAT_SPMI_MAX_APIDS;
    ch->present = 0u;
    ch->owned = 0u;
    ch->owner_ee = 0xffu;
    ch->mapping = 0u;
    ch->perph_type = 0u;
    ch->perph_subtype = 0u;
}

static inline void gbat_bcl_diag_reset(struct gbat_bcl_diag *d)
{
    if (!d) return;
    d->ppid = 0u;
    d->type = 0u;
    d->subtype = 0u;
    d->rev_major = 0u;
    d->rev_minor = 0u;
    d->ana_major = 0u;
    d->param1 = 0u;
    d->mon_en = 0u;
    d->vbat_raw = 0u;
    d->vbat_raw_mv = 0u;
    d->ibat_raw = 0u;
    d->ibat_valid = 0u;
    d->ibat_ma = 0;
}

static inline void gbat_adc_diag_reset(struct gbat_adc_diag *d)
{
    if (!d) return;
    d->ppid = 0u;
    d->type = 0u;
    d->status1 = 0u;
    d->eoc_sts = 0u;
    d->sid = 0u;
    d->slot = 0u;
    d->ch_sel = 0u;
    d->raw = 0u;
    d->mv = 0u;
}

static inline void gbat_snapshot_reset(struct gbat_snapshot *s)
{
    if (!s) return;
    s->spmi_version = 0u;
    s->spmi_channels = 0u;
    s->spmi_status = 0u;
    s->spmi_err = GBAT_OK;
    gbat_channel_reset(&s->bcl, GBAT_PPID_PM8550B_BCL);
    gbat_channel_reset(&s->bcl1, GBAT_PPID_PM8550_BCL);
    gbat_channel_reset(&s->adc0, GBAT_PPID_PMK8550_ADC0);
    gbat_channel_reset(&s->adc1, GBAT_PPID_PMK8550_ADC1);
    gbat_channel_reset(&s->qbg, GBAT_PPID_PM8550B_QBG);
    gbat_channel_reset(&s->usbin, GBAT_PPID_PM8550B_USBIN);
    gbat_bcl_diag_reset(&s->bcl_diag);
    gbat_adc_diag_reset(&s->adc_diag);
    s->source = GBAT_SRC_USB_VBUS_CALIBRATED;
    s->spmi_owned = 0u;
    s->hw_sample_valid = 0u;
    s->vbus_online = 0u;
    s->is_charging = 0u;
    s->fully_charged = 0u;
    s->soc_pct = GBAT_CAL_SOC_PCT;
    s->mv = GBAT_CAL_MV_VBUS_OFF;
    s->ma = GBAT_CAL_MA_VBUS_OFF;
    s->temp_dc = GBAT_TEMP_DEFAULT_DC;
    s->temp_estimated = 1u;
    s->cycle_count = 0u;
    s->time_remaining = -1;
    s->pmic_writes = 0u;
    s->observer_reads = 0u;
}

/* Locate unique APID for PPID and inspect EE ownership (100% pure MMIO reads). */
static inline int gbat_spmi_find_ppid(const struct gbat_spmi_io *io, unsigned count,
                                      unsigned ppid, struct gbat_spmi_channel *ch)
{
    if (!io || !io->read || !ch) return GBAT_ERR_ARG;
    gbat_channel_reset(ch, ppid);
    unsigned found = 0u;
    for (unsigned i = 0u; i < count; i++) {
        uint32_t m = io->read(io->context, GBAT_SPMI_CORE, 0x2000u + 4u * i);
        if (m == 0xffffffffu) return GBAT_ERR_IO;
        if (m != 0u && ((m >> 8) & 0xfffu) == ppid) {
            ch->apid = i;
            ch->mapping = m;
            found++;
        }
    }
    if (found != 1u) {
        ch->apid = GBAT_SPMI_MAX_APIDS;
        ch->mapping = 0u;
        return GBAT_ERR_CHANNEL;
    }
    uint32_t own = io->read(io->context, GBAT_SPMI_OWNER, 4u * ch->apid);
    if (own == 0xffffffffu) return GBAT_ERR_IO;
    ch->present = 1u;
    ch->owner_ee = own & 7u;
    ch->owned = (ch->owner_ee == GBAT_SPMI_EE_APPS) ? 1u : 0u;
    return GBAT_OK;
}

/* Strictly EE0-ownership-gated read-only observer EXT_READL.
 * Refuses with GBAT_ERR_UNOWNED (issuing ZERO observer commands) when owned == 0. */
static inline int gbat_spmi_read_byte_owned(const struct gbat_spmi_io *io,
                                            struct gbat_snapshot *s,
                                            const struct gbat_spmi_channel *ch,
                                            unsigned offset, unsigned *value)
{
    if (!io || !s || !ch || !value || !io->read || !io->write_obs || !io->delay_us) {
        return GBAT_ERR_ARG;
    }
    if (!ch->present || ch->apid >= GBAT_SPMI_MAX_APIDS || offset > 255u) {
        return GBAT_ERR_CHANNEL;
    }
    if (!ch->owned) {
        return GBAT_ERR_UNOWNED;
    }
    /* Re-verify mapping stability and EE0 ownership before every observer read. */
    if (io->read(io->context, GBAT_SPMI_CORE, 0x2000u + 4u * ch->apid) != ch->mapping) {
        return GBAT_ERR_CHANGED;
    }
    uint32_t own = io->read(io->context, GBAT_SPMI_OWNER, 4u * ch->apid);
    if (own == 0xffffffffu) return GBAT_ERR_IO;
    if ((own & 7u) != GBAT_SPMI_EE_APPS) {
        return GBAT_ERR_UNOWNED;
    }

    unsigned base = ch->apid * 0x20u;
    io->write_obs(io->context, base, 0x08000000u | (offset << 4));
    s->observer_reads++;

    for (unsigned i = 0u; i < 1000u; i++) {
        uint32_t st = io->read(io->context, GBAT_SPMI_OBSERVER, base + 8u);
        s->spmi_status = st;
        if (st == 0xffffffffu || (st & 0x0eu) != 0u) {
            return GBAT_ERR_IO;
        }
        if ((st & 1u) != 0u) {
            *value = io->read(io->context, GBAT_SPMI_OBSERVER, base + 0x18u) & 0xffu;
            return GBAT_OK;
        }
        io->delay_us(io->context, 1u);
    }
    return GBAT_ERR_TIMEOUT;
}

/* Tear-safe little-endian 16-bit observer read (hi1 -> lo -> hi2). */
static inline int gbat_spmi_read_u16_owned(const struct gbat_spmi_io *io,
                                           struct gbat_snapshot *s,
                                           const struct gbat_spmi_channel *ch,
                                           unsigned offset_lo, unsigned *value)
{
    if (!value || offset_lo >= 255u) return GBAT_ERR_ARG;
    for (unsigned attempt = 0u; attempt < 4u; attempt++) {
        unsigned hi1 = 0u, lo = 0u, hi2 = 0u;
        int e = gbat_spmi_read_byte_owned(io, s, ch, offset_lo + 1u, &hi1);
        if (e) return e;
        e = gbat_spmi_read_byte_owned(io, s, ch, offset_lo, &lo);
        if (e) return e;
        e = gbat_spmi_read_byte_owned(io, s, ch, offset_lo + 1u, &hi2);
        if (e) return e;
        if (hi1 == hi2) {
            *value = (lo & 0xffu) | ((hi1 & 0xffu) << 8);
            return GBAT_OK;
        }
    }
    return GBAT_ERR_CHANGED;
}

/* Probe one EE0-owned PM8550B/PM8550 BCL v5 peripheral (qti_bcl_pmic5.c).
 * Always populates diag with raw hardware bytes when readable, even on fallback. */
static inline int gbat_try_read_bcl_ch(const struct gbat_spmi_io *io,
                                       struct gbat_snapshot *s,
                                       struct gbat_spmi_channel *ch,
                                       struct gbat_bcl_diag *diag,
                                       unsigned *out_mv)
{
    if (!ch || !diag || !out_mv) return GBAT_ERR_ARG;
    gbat_bcl_diag_reset(diag);
    if (!ch->present || !ch->owned) return GBAT_ERR_UNOWNED;
    diag->ppid = ch->ppid;

    unsigned rev1 = 0u, rev2 = 0u, ana = 0u, type = 0u, sub = 0u, p1 = 0u, mon = 0u;
    int e = gbat_spmi_read_byte_owned(io, s, ch, GBAT_REG_REV1, &rev1);
    if (e) return e;
    e = gbat_spmi_read_byte_owned(io, s, ch, GBAT_REG_REV2, &rev2);
    if (e) return e;
    e = gbat_spmi_read_byte_owned(io, s, ch, GBAT_REG_ANA_MAJOR, &ana);
    if (e) return e;
    e = gbat_spmi_read_byte_owned(io, s, ch, GBAT_REG_PERPH_TYPE, &type);
    if (e) return e;
    e = gbat_spmi_read_byte_owned(io, s, ch, GBAT_REG_PERPH_SUBTYPE, &sub);
    if (e) return e;
    e = gbat_spmi_read_byte_owned(io, s, ch, GBAT_BCL_PARAM_1, &p1);
    if (e) return e;
    e = gbat_spmi_read_byte_owned(io, s, ch, GBAT_BCL_MONITOR_EN, &mon);
    if (e) return e;

    ch->perph_type = type;
    ch->perph_subtype = sub;
    diag->type = type;
    diag->subtype = sub;
    diag->rev_major = rev2;
    diag->rev_minor = rev1;
    diag->ana_major = ana;
    diag->param1 = p1;
    diag->mon_en = mon;

    /* Reject dead bus / unimplemented peripheral headers. */
    if (type == 0x00u || type == 0xffu || rev2 == 0x00u || rev2 == 0xffu) {
        return GBAT_ERR_INVALID_DATA;
    }

    /* Read live BCL_VBAT_READ (0x76..0x77 if Gen4 rev>=5, else 8-bit 0x76). */
    unsigned vbat_raw = 0u;
    if (rev2 >= GBAT_BCL_GEN4_MAJOR_REV) {
        e = gbat_spmi_read_u16_owned(io, s, ch, GBAT_BCL_VBAT_READ, &vbat_raw);
    } else {
        e = gbat_spmi_read_byte_owned(io, s, ch, GBAT_BCL_VBAT_READ, &vbat_raw);
    }
    if (e) return e;

    unsigned mv = gbat_bcl_decode_vbat_mv(rev2, vbat_raw);

    /* Read-only BPM backup (0xa4 sync / 0xa6 min) if 0x76..0x77 had no reading. */
    if ((mv < GBAT_VOLTAGE_MIN_MV || mv > GBAT_VOLTAGE_MAX_MV) &&
        rev2 >= GBAT_BCL_GEN4_MAJOR_REV) {
        unsigned bpm_raw = 0u;
        if (gbat_spmi_read_u16_owned(io, s, ch, GBAT_BCL_BPM_SYNC_VBAT, &bpm_raw) == GBAT_OK) {
            unsigned bpm_mv = gbat_bcl_decode_vbat_mv(rev2, bpm_raw);
            if (bpm_mv >= GBAT_VOLTAGE_MIN_MV && bpm_mv <= GBAT_VOLTAGE_MAX_MV) {
                vbat_raw = bpm_raw;
                mv = bpm_mv;
            }
        }
        if (mv < GBAT_VOLTAGE_MIN_MV || mv > GBAT_VOLTAGE_MAX_MV) {
            if (gbat_spmi_read_u16_owned(io, s, ch, GBAT_BCL_BPM_MIN_VBAT, &bpm_raw) == GBAT_OK) {
                unsigned bpm_mv = gbat_bcl_decode_vbat_mv(rev2, bpm_raw);
                if (bpm_mv >= GBAT_VOLTAGE_MIN_MV && bpm_mv <= GBAT_VOLTAGE_MAX_MV) {
                    vbat_raw = bpm_raw;
                    mv = bpm_mv;
                }
            }
        }
    }

    diag->vbat_raw = vbat_raw;
    diag->vbat_raw_mv = mv;

    /* Optional read-only Gen4 IBAT current decode (BCL + = discharge -> invert). */
    if (rev2 >= GBAT_BCL_GEN4_MAJOR_REV && (p1 & GBAT_BCL_PARAM_HAS_IBAT) != 0u) {
        unsigned ibat_raw = 0u;
        if (gbat_spmi_read_u16_owned(io, s, ch, GBAT_BCL_IBAT_READ, &ibat_raw) == GBAT_OK) {
            diag->ibat_raw = ibat_raw;
            if (ibat_raw != 0u && ibat_raw != 0x7fffu && ibat_raw != 0xffffu) {
                int32_t sraw = (ibat_raw & 0x8000u) ? ((int32_t)ibat_raw - 65536) : (int32_t)ibat_raw;
                int64_t scale = (ana >= GBAT_BCL_GEN4_ANA_MAJOR)
                    ? (int64_t)GBAT_BCL_IBAT_SCALE_NA_R5
                    : (int64_t)GBAT_BCL_IBAT_SCALE_NA_COT;
                int32_t bcl_ma = (int32_t)(((int64_t)sraw * scale) / 1000000LL);
                int32_t iopm_ma = -bcl_ma;
                if (iopm_ma >= -GBAT_BCL_IBAT_MAX_ABS_MA && iopm_ma <= GBAT_BCL_IBAT_MAX_ABS_MA) {
                    diag->ibat_valid = 1u;
                    diag->ibat_ma = iopm_ma;
                }
            }
        }
    }

    /* Require HAS_ADC on Gen3+ and validated 1S cell voltage bounds. */
    if (rev2 >= GBAT_BCL_GEN3_MAJOR_REV && (p1 & GBAT_BCL_PARAM_HAS_ADC) == 0u) {
        return GBAT_ERR_INVALID_DATA;
    }
    if (mv < GBAT_VOLTAGE_MIN_MV || mv > GBAT_VOLTAGE_MAX_MV) {
        return GBAT_ERR_INVALID_DATA;
    }
    *out_mv = mv;
    return GBAT_OK;
}

/* Probe one EE0-owned PMK8550 ADC5-Gen3 SDAM (0x090 / 0x091), strictly read-only. */
static inline int gbat_try_read_adc_ch(const struct gbat_spmi_io *io,
                                       struct gbat_snapshot *s,
                                       struct gbat_spmi_channel *ch,
                                       struct gbat_adc_diag *diag,
                                       unsigned *out_mv)
{
    if (!ch || !diag || !out_mv) return GBAT_ERR_ARG;
    gbat_adc_diag_reset(diag);
    if (!ch->present || !ch->owned) return GBAT_ERR_UNOWNED;
    diag->ppid = ch->ppid;

    unsigned type = 0u, sub = 0u, st1 = 0u, eoc = 0u, sid_reg = 0u, pch = 0u, ch_sel = 0u;
    int e = gbat_spmi_read_byte_owned(io, s, ch, GBAT_REG_PERPH_TYPE, &type);
    if (e) return e;
    e = gbat_spmi_read_byte_owned(io, s, ch, GBAT_REG_PERPH_SUBTYPE, &sub);
    if (e) return e;
    ch->perph_type = type;
    ch->perph_subtype = sub;
    diag->type = type;
    if (type == 0x00u || type == 0xffu) return GBAT_ERR_INVALID_DATA;

    e = gbat_spmi_read_byte_owned(io, s, ch, GBAT_ADC5_GEN3_STATUS1, &st1);
    if (e) return e;
    e = gbat_spmi_read_byte_owned(io, s, ch, GBAT_ADC5_GEN3_EOC_STS, &eoc);
    if (e) return e;
    e = gbat_spmi_read_byte_owned(io, s, ch, GBAT_ADC5_GEN3_SID, &sid_reg);
    if (e) return e;
    e = gbat_spmi_read_byte_owned(io, s, ch, GBAT_ADC5_GEN3_PERPH_CH, &pch);
    if (e) return e;
    e = gbat_spmi_read_byte_owned(io, s, ch, GBAT_ADC5_GEN3_CH_SEL_CTL, &ch_sel);
    if (e) return e;

    unsigned sid = sid_reg & GBAT_ADC5_GEN3_SID_MASK;
    unsigned slot = pch & GBAT_ADC5_GEN3_SLOT_MASK;
    unsigned raw = 0u;
    e = gbat_spmi_read_u16_owned(io, s, ch, GBAT_ADC5_GEN3_DATA0_BASE + 2u * slot, &raw);
    if (e) return e;

    unsigned mv = gbat_adc5_decode_vbat_mv(raw);
    diag->status1 = st1;
    diag->eoc_sts = eoc;
    diag->sid = sid;
    diag->slot = slot;
    diag->ch_sel = ch_sel;
    diag->raw = raw;
    diag->mv = mv;

    if ((st1 & GBAT_ADC5_GEN3_STATUS_FAULT) != 0u) {
        return GBAT_ERR_INVALID_DATA;
    }
    if ((st1 & GBAT_ADC5_GEN3_STATUS_EOC) == 0u && (eoc & (1u << slot)) == 0u) {
        return GBAT_ERR_INVALID_DATA;
    }
    /* Accept only verified 1:3 battery/VPH channels from Ace 5 runtime.dts:
     *   SID 7 + 0x8f (pm8550b_vbat_sns_qbg), SID 7 + 0x8e (pm8550b_vph_pwr),
     *   SID 1 + 0x8e (pm8550_vph_pwr). */
    int is_batt_chan =
        (sid == 7u && (ch_sel == GBAT_ADC5_CH_VBAT_QBG || ch_sel == GBAT_ADC5_CH_VPH_PWR)) ||
        (sid == 1u && ch_sel == GBAT_ADC5_CH_VPH_PWR);
    if (!is_batt_chan) {
        return GBAT_ERR_INVALID_DATA;
    }
    if (mv < GBAT_VOLTAGE_MIN_MV || mv > GBAT_VOLTAGE_MAX_MV) {
        return GBAT_ERR_INVALID_DATA;
    }
    *out_mv = mv;
    return GBAT_OK;
}

/* Perform one strictly read-only battery telemetry probe.
 *   io          : optional SPMI v7 read-only ops (NULL allowed -> immediate fallback)
 *   vbus_hint   : 1 if USB VBUS/session known active, 0 if known absent, -1 if unknown
 *   temp_hint_dc: optional calibrated battery temp in 0.1 C (pass -32768 if unavailable)
 *   out         : populated snapshot (out->pmic_writes is ALWAYS 0).
 */
static inline void gbat_probe(const struct gbat_spmi_io *io,
                              int vbus_hint,
                              int32_t temp_hint_dc,
                              struct gbat_snapshot *out)
{
    if (!out) return;
    gbat_snapshot_reset(out);

    unsigned live_mv = 0u;
    int have_live_mv = 0;
    int have_live_ma = 0;
    int32_t live_ma = 0;
    int have_hw_vbus = 0;
    unsigned hw_vbus = 0u;

    if (io && io->read) {
        uint32_t ver = io->read(io->context, GBAT_SPMI_CORE, 0u);
        uint32_t feat = io->read(io->context, GBAT_SPMI_CORE, 4u);
        uint32_t count = feat & 0x7ffu;
        out->spmi_version = ver;
        out->spmi_channels = count;

        if ((ver >> 28) != GBAT_SPMI_ARB_V7 || feat == 0xffffffffu ||
            count == 0u || count > GBAT_SPMI_MAX_APIDS) {
            out->spmi_err = GBAT_ERR_VERSION;
        } else {
            (void)gbat_spmi_find_ppid(io, count, GBAT_PPID_PM8550B_BCL, &out->bcl);
            (void)gbat_spmi_find_ppid(io, count, GBAT_PPID_PM8550_BCL, &out->bcl1);
            (void)gbat_spmi_find_ppid(io, count, GBAT_PPID_PMK8550_ADC0, &out->adc0);
            (void)gbat_spmi_find_ppid(io, count, GBAT_PPID_PMK8550_ADC1, &out->adc1);
            (void)gbat_spmi_find_ppid(io, count, GBAT_PPID_PM8550B_QBG, &out->qbg);
            (void)gbat_spmi_find_ppid(io, count, GBAT_PPID_PM8550B_USBIN, &out->usbin);

            out->spmi_owned = (out->bcl.owned || out->bcl1.owned ||
                               out->adc0.owned || out->adc1.owned ||
                               out->qbg.owned || out->usbin.owned) ? 1u : 0u;

            /* Only inspect observer registers on EE0-owned channels! */
            if (out->usbin.present && out->usbin.owned) {
                unsigned rt = 0u;
                if (gbat_spmi_read_byte_owned(io, out, &out->usbin,
                                              GBAT_REG_INT_RT_STS, &rt) == GBAT_OK) {
                    have_hw_vbus = 1;
                    hw_vbus = (rt & GBAT_USBIN_PLUGIN_BIT) != 0u ? 1u : 0u;
                }
            }

            /* 1. Try PM8550B BCL v5 (0x747), capturing raw diagnostics regardless. */
            if (out->bcl.present && out->bcl.owned) {
                struct gbat_bcl_diag d0;
                if (gbat_try_read_bcl_ch(io, out, &out->bcl, &d0, &live_mv) == GBAT_OK) {
                    have_live_mv = 1;
                    if (d0.ibat_valid) {
                        have_live_ma = 1;
                        live_ma = d0.ibat_ma;
                    }
                }
                out->bcl_diag = d0;
            }

            /* 2. If PM8550B BCL did not yield live VBAT, try PM8550 BCL v5 (0x147). */
            if (!have_live_mv && out->bcl1.present && out->bcl1.owned) {
                struct gbat_bcl_diag d1;
                if (gbat_try_read_bcl_ch(io, out, &out->bcl1, &d1, &live_mv) == GBAT_OK) {
                    have_live_mv = 1;
                    out->bcl_diag = d1;
                    if (d1.ibat_valid) {
                        have_live_ma = 1;
                        live_ma = d1.ibat_ma;
                    }
                } else if (out->bcl_diag.ppid == 0u) {
                    out->bcl_diag = d1;
                }
            }

            /* 3. Inspect PMK8550 ADC5-Gen3 SDAM0/SDAM1 for diagnostics & backup VBAT. */
            if (out->adc0.present && out->adc0.owned) {
                struct gbat_adc_diag a0;
                unsigned adc_mv = 0u;
                int ae = gbat_try_read_adc_ch(io, out, &out->adc0, &a0, &adc_mv);
                out->adc_diag = a0;
                if (!have_live_mv && ae == GBAT_OK) {
                    have_live_mv = 1;
                    live_mv = adc_mv;
                }
            }
            if (!have_live_mv && out->adc1.present && out->adc1.owned) {
                struct gbat_adc_diag a1;
                unsigned adc_mv = 0u;
                int ae = gbat_try_read_adc_ch(io, out, &out->adc1, &a1, &adc_mv);
                if (ae == GBAT_OK) {
                    have_live_mv = 1;
                    live_mv = adc_mv;
                    out->adc_diag = a1;
                } else if (out->adc_diag.ppid == 0u) {
                    out->adc_diag = a1;
                }
            }

            if (!out->spmi_owned) {
                out->spmi_err = GBAT_ERR_UNOWNED;
            }
        }
    } else {
        out->spmi_err = GBAT_ERR_ARG;
    }

    if (have_hw_vbus) {
        out->vbus_online = hw_vbus;
    } else if (vbus_hint >= 0) {
        out->vbus_online = (vbus_hint != 0) ? 1u : 0u;
    } else {
        out->vbus_online = 1u;
    }

    if (temp_hint_dc >= GBAT_TEMP_MIN_DC && temp_hint_dc <= GBAT_TEMP_MAX_DC) {
        out->temp_dc = temp_hint_dc;
        out->temp_estimated = have_live_mv ? 0u : 1u;
    } else {
        out->temp_dc = GBAT_TEMP_DEFAULT_DC;
        out->temp_estimated = 1u;
    }

    if (have_live_mv) {
        out->source = GBAT_SRC_SPMI_LIVE;
        out->hw_sample_valid = 1u;
        out->mv = live_mv;
        out->soc_pct = gbat_soc_from_mv(live_mv);
        out->fully_charged = (out->vbus_online && out->soc_pct >= 100u) ? 1u : 0u;
        out->is_charging = (out->vbus_online && !out->fully_charged) ? 1u : 0u;
        if (have_live_ma) {
            out->ma = live_ma;
        } else {
            out->ma = out->is_charging ? GBAT_CAL_MA_VBUS_ON :
                      (out->fully_charged ? 0 : GBAT_CAL_MA_VBUS_OFF);
        }
    } else {
        /* Honest calibrated fallback when PMIC live VBAT is unavailable. */
        out->source = GBAT_SRC_USB_VBUS_CALIBRATED;
        out->hw_sample_valid = 0u;
        out->soc_pct = GBAT_CAL_SOC_PCT;
        out->mv = out->vbus_online ? GBAT_CAL_MV_VBUS_ON : GBAT_CAL_MV_VBUS_OFF;
        out->fully_charged = 0u;
        out->is_charging = out->vbus_online ? 1u : 0u;
        out->ma = out->vbus_online ? GBAT_CAL_MA_VBUS_ON : GBAT_CAL_MA_VBUS_OFF;
    }
    out->cycle_count = 0u;
    out->time_remaining = -1;
    out->pmic_writes = 0u;
}

/* Derive strictly validated iOS IOPMPowerSource properties from a snapshot. */
static inline void gbat_build_props(const struct gbat_snapshot *s,
                                    struct gbat_power_source_props *out)
{
    if (!out) return;
    unsigned soc = s ? s->soc_pct : GBAT_CAL_SOC_PCT;
    if (soc < 1u) soc = 1u;
    if (soc > 100u) soc = 100u;

    unsigned mv = s ? s->mv : GBAT_CAL_MV_VBUS_OFF;
    if (mv < GBAT_VOLTAGE_MIN_MV) mv = GBAT_VOLTAGE_MIN_MV;
    if (mv > GBAT_VOLTAGE_MAX_MV) mv = GBAT_VOLTAGE_MAX_MV;

    int32_t temp_dc = s ? s->temp_dc : GBAT_TEMP_DEFAULT_DC;
    if (temp_dc < GBAT_TEMP_MIN_DC || temp_dc > GBAT_TEMP_MAX_DC) {
        temp_dc = GBAT_TEMP_DEFAULT_DC;
    }

    unsigned ext = (s && s->vbus_online) ? 1u : 0u;
    unsigned full = (ext && s && s->fully_charged && soc >= 100u) ? 1u : 0u;
    unsigned chg = (ext && !full && s && s->is_charging) ? 1u : 0u;
    unsigned hw = (s && s->hw_sample_valid && s->source == GBAT_SRC_SPMI_LIVE) ? 1u : 0u;

    unsigned cap = (GBAT_DESIGN_CAPACITY_MAH * soc + 50u) / 100u;
    if (cap < 1u) cap = 1u;
    if (cap > GBAT_DESIGN_CAPACITY_MAH) cap = GBAT_DESIGN_CAPACITY_MAH;

    out->battery_installed = 1u;
    out->external_connected = ext;
    out->external_charge_capable = ext;
    out->is_charging = chg;
    out->fully_charged = full;
    /* Never trigger false critical low-battery shutdown from fallback estimates. */
    out->at_warn_level = (hw && !ext && soc <= 10u) ? 1u : 0u;
    out->at_critical_level = (hw && !ext && soc <= 3u) ? 1u : 0u;
    out->soc_pct = soc;
    out->current_capacity = cap;
    out->max_capacity = GBAT_DESIGN_CAPACITY_MAH;
    out->design_capacity = GBAT_DESIGN_CAPACITY_MAH;
    out->voltage_mv = mv;
    out->amperage_ma = s ? s->ma : 0;
    out->temperature_cc = temp_dc * 10;
    out->cycle_count = s ? s->cycle_count : 0u;
    out->time_remaining = (s && s->time_remaining > 0) ? s->time_remaining : -1;
    out->hw_sample_valid = hw;
    out->temp_estimated = s ? s->temp_estimated : 1u;
    out->fallback_active = hw ? 0u : 1u;
    out->telemetry_source = gbat_source_name(hw ? GBAT_SRC_SPMI_LIVE : GBAT_SRC_USB_VBUS_CALIBRATED);
}

/* Freestanding, zero-FP, bounds-checked formatter helpers (no <stdio.h> needed). */
static inline void gbat_buf_putc(char *buf, size_t size, size_t *pos, char ch)
{
    if (!buf || size == 0u || !pos) return;
    if (*pos + 1u < size) {
        buf[*pos] = ch;
    }
    (*pos)++;
}

static inline void gbat_buf_puts(char *buf, size_t size, size_t *pos, const char *str)
{
    if (!str) return;
    while (*str) {
        gbat_buf_putc(buf, size, pos, *str++);
    }
}

static inline void gbat_buf_put_u64(char *buf, size_t size, size_t *pos, uint64_t val)
{
    char tmp[24];
    unsigned n = 0u;
    if (val == 0ULL) {
        gbat_buf_putc(buf, size, pos, '0');
        return;
    }
    while (val > 0ULL && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + (val % 10ULL));
        val /= 10ULL;
    }
    while (n > 0u) {
        gbat_buf_putc(buf, size, pos, tmp[--n]);
    }
}

static inline void gbat_buf_put_hex(char *buf, size_t size, size_t *pos, uint32_t val)
{
    static const char k_hex[16] = {
        '0', '1', '2', '3', '4', '5', '6', '7',
        '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'
    };
    char tmp[8];
    unsigned n = 0u;
    gbat_buf_puts(buf, size, pos, "0x");
    if (val == 0u) {
        gbat_buf_putc(buf, size, pos, '0');
        return;
    }
    while (val > 0u && n < sizeof(tmp)) {
        tmp[n++] = k_hex[val & 0xfu];
        val >>= 4;
    }
    while (n > 0u) {
        gbat_buf_putc(buf, size, pos, tmp[--n]);
    }
}

static inline void gbat_buf_put_i32(char *buf, size_t size, size_t *pos, int32_t val)
{
    uint64_t mag;
    if (val < 0) {
        gbat_buf_putc(buf, size, pos, '-');
        mag = (uint64_t)(-(int64_t)val);
    } else {
        mag = (uint64_t)val;
    }
    gbat_buf_put_u64(buf, size, pos, mag);
}

/* Format concise single-line battery telemetry + raw BCL/ADC diagnostic status.
 * Returns number of characters written (excluding NUL), or -1 on invalid args. */
static inline int gbat_format_status(const struct gbat_snapshot *s, char *buf, size_t size)
{
    if (!s || !buf || size == 0u) return -1;
    size_t pos = 0u;
    gbat_buf_puts(buf, size, &pos, "GIULIA BATTERY: source=");
    gbat_buf_puts(buf, size, &pos, gbat_source_name(s->source));
    gbat_buf_puts(buf, size, &pos, " spmi_owned=");
    gbat_buf_put_u64(buf, size, &pos, s->spmi_owned);
    gbat_buf_puts(buf, size, &pos, " vbus_online=");
    gbat_buf_put_u64(buf, size, &pos, s->vbus_online);
    gbat_buf_puts(buf, size, &pos, " soc_pct=");
    gbat_buf_put_u64(buf, size, &pos, s->soc_pct);
    gbat_buf_puts(buf, size, &pos, " mv=");
    gbat_buf_put_u64(buf, size, &pos, s->mv);
    gbat_buf_puts(buf, size, &pos, " temp_dc=");
    gbat_buf_put_i32(buf, size, &pos, s->temp_dc);
    gbat_buf_puts(buf, size, &pos, " ma=");
    gbat_buf_put_i32(buf, size, &pos, s->ma);
    gbat_buf_puts(buf, size, &pos, " charging=");
    gbat_buf_put_u64(buf, size, &pos, s->is_charging);
    gbat_buf_puts(buf, size, &pos, " bcl_own=");
    gbat_buf_put_u64(buf, size, &pos, s->bcl.owned);
    gbat_buf_puts(buf, size, &pos, " bcl1_own=");
    gbat_buf_put_u64(buf, size, &pos, s->bcl1.owned);
    gbat_buf_puts(buf, size, &pos, " adc_own=");
    gbat_buf_put_u64(buf, size, &pos, s->adc0.owned);
    gbat_buf_puts(buf, size, &pos, " qbg_own=");
    gbat_buf_put_u64(buf, size, &pos, s->qbg.owned);
    gbat_buf_puts(buf, size, &pos, " bcl_type=");
    gbat_buf_put_hex(buf, size, &pos, s->bcl_diag.type);
    gbat_buf_puts(buf, size, &pos, " bcl_rev=");
    gbat_buf_put_u64(buf, size, &pos, s->bcl_diag.rev_major);
    gbat_buf_putc(buf, size, &pos, '.');
    gbat_buf_put_u64(buf, size, &pos, s->bcl_diag.ana_major);
    gbat_buf_puts(buf, size, &pos, " bcl_p1=");
    gbat_buf_put_hex(buf, size, &pos, s->bcl_diag.param1);
    gbat_buf_puts(buf, size, &pos, " bcl_mon=");
    gbat_buf_put_hex(buf, size, &pos, s->bcl_diag.mon_en);
    gbat_buf_puts(buf, size, &pos, " bcl_raw=");
    gbat_buf_put_hex(buf, size, &pos, s->bcl_diag.vbat_raw);
    gbat_buf_puts(buf, size, &pos, " vbat_raw_mv=");
    gbat_buf_put_u64(buf, size, &pos, s->bcl_diag.vbat_raw_mv);
    gbat_buf_puts(buf, size, &pos, " adc_ch=");
    gbat_buf_put_hex(buf, size, &pos, s->adc_diag.ch_sel);
    gbat_buf_puts(buf, size, &pos, " adc_raw=");
    gbat_buf_put_hex(buf, size, &pos, s->adc_diag.raw);
    gbat_buf_puts(buf, size, &pos, " writes=");
    gbat_buf_put_u64(buf, size, &pos, s->pmic_writes);

    size_t written = pos < size ? pos : (size - 1u);
    buf[written] = '\0';
    return (int)written;
}

#endif
