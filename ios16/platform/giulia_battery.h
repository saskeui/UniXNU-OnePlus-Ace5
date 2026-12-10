/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SM8650 (OnePlus Ace 5 / giulia) Battery Telemetry & IOPMPowerSource Model.
 *
 * Hardware provenance (verified against Ace 5 runtime.dtb & live Wave 2 logs):
 *   - Primary SPMI v7 Arbiter (/soc/qcom,spmi@c42d000):
 *       CORE     = 0x0c400000 (size 0x4000, version 0x70010000, 896 channels)
 *       OWNER    = 0x0c42d000 (size 0x1000, EE owner bits [2:0] == 0 -> APPS EE0)
 *       OBSERVER = 0x0c440000 (size 0x8000, stride 0x20/APID, read-only EXT_READL)
 *   - PM8550B (SID 7) BCL v5 (/soc/qcom,spmi@c42d000/qcom,pm8550b@7/bcl@4700):
 *       PPID 0x747, compatible = "qcom,bcl-v5", qcom,pmic7-threshold
 *   - PMK8550 (SID 0) ADC5-Gen3 (/soc/qcom,spmi@c42d000/qcom,pmk8550@0/vadc@9000):
 *       PPID 0x090 / 0x091 (SDAM0/SDAM1), channels pm8550b_vbat_sns_qbg (0x78f, 1:3)
 *       and pm8550b_vph_pwr (0x78e, 1:3)
 *   - PM8550B (SID 7) QBG / SCHG USBIN (PPID 0x74f / 0x726):
 *       Expected ADSP / PMIC-Glink owned on Ace 5 (owned=0 on APPS EE0).
 *   - Battery pack (OnePlus Ace 5 PKG110, oplus,batt_num = 1):
 *       Single-cell 6415 mAh typical Si-C cell (3.20 V .. 4.65 V operating guard).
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
#define GBAT_SPMI_CORE_PA           0x0c400000ULL
#define GBAT_SPMI_CORE_SIZE         0x4000u
#define GBAT_SPMI_OWNER_PA          0x0c42d000ULL
#define GBAT_SPMI_OWNER_SIZE        0x1000u
#define GBAT_SPMI_OBSERVER_PA       0x0c440000ULL
#define GBAT_SPMI_OBSERVER_SIZE     0x8000u
#define GBAT_SPMI_MAX_APIDS         1024u
#define GBAT_SPMI_ARB_V7            7u
#define GBAT_SPMI_EE_APPS           0u

/* Verified Ace 5 PMIC PPIDs = (SID << 8) | PID. */
#define GBAT_PPID_PM8550B_BCL       0x747u  /* PM8550B bcl@4700 (qcom,bcl-v5) */
#define GBAT_PPID_PMK8550_ADC0      0x090u  /* PMK8550 vadc@9000 SDAM0 */
#define GBAT_PPID_PM8550B_QBG       0x74fu  /* PM8550B QBG (typically ADSP owned) */
#define GBAT_PPID_PM8550B_USBIN     0x726u  /* PM8550B SCHG USBIN (typically ADSP owned) */

/* Standard Qualcomm SPMI peripheral identification offsets (read-only). */
#define GBAT_REG_PERPH_TYPE         0x04u
#define GBAT_REG_PERPH_SUBTYPE      0x05u
#define GBAT_REG_INT_RT_STS         0x10u

/* PM8550B BCL v5 read-only monitor offsets (drivers/thermal/qcom/bcl_pmic5.c). */
#define GBAT_BCL_PERPH_TYPE         0x1bu
#define GBAT_BCL_MONITOR_EN         0x46u
#define GBAT_BCL_MONITOR_EN_BIT     0x80u
#define GBAT_BCL_VBAT_ADC_LOW       0x72u
#define GBAT_BCL_VBAT_STEP_UV       39000u  /* 39 mV/LSB */

/* PMK8550 ADC5-Gen3 SDAM0 read-only offsets (qcom-adc5-gen3-common.h). */
#define GBAT_ADC_SDAM_PERPH_TYPE    0x2eu
#define GBAT_ADC5_GEN3_STATUS1      0x46u
#define GBAT_ADC5_GEN3_STATUS_EOC   0x01u
#define GBAT_ADC5_GEN3_STATUS_FAULT 0x80u
#define GBAT_ADC5_GEN3_SID          0x4fu
#define GBAT_ADC5_GEN3_PERPH_CH     0x50u
#define GBAT_ADC5_GEN3_DATA0        0x5cu
#define GBAT_ADC5_GEN3_DATA1        0x5du
#define GBAT_ADC5_CH_VBAT_QBG       0x8fu   /* pm8550b_vbat_sns_qbg (SID 7, pre 1:3) */
#define GBAT_ADC5_CH_VPH_PWR        0x8eu   /* pm8550b_vph_pwr (SID 7, pre 1:3) */
#define GBAT_ADC5_VREF_MV           1875u
#define GBAT_ADC5_PRESCALE_DEN      3u      /* 1:3 divider -> full-scale 5625 mV */
#define GBAT_ADC5_DATA_INVALID      0x8000u

/* PM8550B SCHG USBIN RT_STS bit (USBIN_PLUGIN_RT_STS). */
#define GBAT_USBIN_PLUGIN_BIT       0x10u

/* OnePlus Ace 5 (PKG110) nominal single-cell Si-C battery parameters & guards. */
#define GBAT_DESIGN_CAPACITY_MAH    6415u
#define GBAT_VOLTAGE_MIN_MV         3200u
#define GBAT_VOLTAGE_MAX_MV         4650u
#define GBAT_TEMP_MIN_DC            (-200)  /* -20.0 C */
#define GBAT_TEMP_MAX_DC            850     /* +85.0 C */
#define GBAT_TEMP_DEFAULT_DC        250     /* +25.0 C conservative fallback */
#define GBAT_CAL_SOC_PCT            85u     /* Healthy calibrated fallback SOC */
#define GBAT_CAL_MV_VBUS_ON         4150u
#define GBAT_CAL_MV_VBUS_OFF        3980u
#define GBAT_CAL_MA_VBUS_ON         500
#define GBAT_CAL_MA_VBUS_OFF        (-350)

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

struct gbat_snapshot {
    uint32_t spmi_version;
    uint32_t spmi_channels;
    uint32_t spmi_status;
    int spmi_err;
    struct gbat_spmi_channel bcl;
    struct gbat_spmi_channel adc0;
    struct gbat_spmi_channel qbg;
    struct gbat_spmi_channel usbin;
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

/* Piecewise-linear single-cell Li-Ion / Si-C OCV-to-SOC estimator (integer only).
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

static inline void gbat_snapshot_reset(struct gbat_snapshot *s)
{
    if (!s) return;
    s->spmi_version = 0u;
    s->spmi_channels = 0u;
    s->spmi_status = 0u;
    s->spmi_err = GBAT_OK;
    gbat_channel_reset(&s->bcl, GBAT_PPID_PM8550B_BCL);
    gbat_channel_reset(&s->adc0, GBAT_PPID_PMK8550_ADC0);
    gbat_channel_reset(&s->qbg, GBAT_PPID_PM8550B_QBG);
    gbat_channel_reset(&s->usbin, GBAT_PPID_PM8550B_USBIN);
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

static inline int gbat_try_read_bcl_mv(const struct gbat_spmi_io *io,
                                       struct gbat_snapshot *s,
                                       unsigned *out_mv)
{
    if (!s->bcl.present || !s->bcl.owned) return GBAT_ERR_UNOWNED;
    unsigned type = 0u, sub = 0u, mon_en = 0u, vbat_raw = 0u;
    int e = gbat_spmi_read_byte_owned(io, s, &s->bcl, GBAT_REG_PERPH_TYPE, &type);
    if (e) return e;
    e = gbat_spmi_read_byte_owned(io, s, &s->bcl, GBAT_REG_PERPH_SUBTYPE, &sub);
    if (e) return e;
    s->bcl.perph_type = type;
    s->bcl.perph_subtype = sub;
    if (type != GBAT_BCL_PERPH_TYPE) return GBAT_ERR_INVALID_DATA;

    e = gbat_spmi_read_byte_owned(io, s, &s->bcl, GBAT_BCL_MONITOR_EN, &mon_en);
    if (e) return e;
    if ((mon_en & GBAT_BCL_MONITOR_EN_BIT) == 0u) return GBAT_ERR_INVALID_DATA;

    e = gbat_spmi_read_byte_owned(io, s, &s->bcl, GBAT_BCL_VBAT_ADC_LOW, &vbat_raw);
    if (e) return e;
    if (vbat_raw == 0u || vbat_raw == 0xffu) return GBAT_ERR_INVALID_DATA;

    unsigned mv = (unsigned)(((uint64_t)vbat_raw * (uint64_t)GBAT_BCL_VBAT_STEP_UV) / 1000ULL);
    if (mv < GBAT_VOLTAGE_MIN_MV || mv > GBAT_VOLTAGE_MAX_MV) {
        return GBAT_ERR_INVALID_DATA;
    }
    *out_mv = mv;
    return GBAT_OK;
}

static inline int gbat_try_read_adc0_mv(const struct gbat_spmi_io *io,
                                        struct gbat_snapshot *s,
                                        unsigned *out_mv)
{
    if (!s->adc0.present || !s->adc0.owned) return GBAT_ERR_UNOWNED;
    unsigned type = 0u, sub = 0u, st1 = 0u, sid = 0u, ch = 0u, lo = 0u, hi = 0u;
    int e = gbat_spmi_read_byte_owned(io, s, &s->adc0, GBAT_REG_PERPH_TYPE, &type);
    if (e) return e;
    e = gbat_spmi_read_byte_owned(io, s, &s->adc0, GBAT_REG_PERPH_SUBTYPE, &sub);
    if (e) return e;
    s->adc0.perph_type = type;
    s->adc0.perph_subtype = sub;
    if (type != GBAT_ADC_SDAM_PERPH_TYPE) return GBAT_ERR_INVALID_DATA;

    e = gbat_spmi_read_byte_owned(io, s, &s->adc0, GBAT_ADC5_GEN3_STATUS1, &st1);
    if (e) return e;
    if ((st1 & GBAT_ADC5_GEN3_STATUS_FAULT) != 0u ||
        (st1 & GBAT_ADC5_GEN3_STATUS_EOC) == 0u) {
        return GBAT_ERR_INVALID_DATA;
    }
    e = gbat_spmi_read_byte_owned(io, s, &s->adc0, GBAT_ADC5_GEN3_SID, &sid);
    if (e) return e;
    e = gbat_spmi_read_byte_owned(io, s, &s->adc0, GBAT_ADC5_GEN3_PERPH_CH, &ch);
    if (e) return e;
    /* Only decode if SDAM0 channel 0 currently holds PM8550B VBAT or VPH_PWR. */
    if (sid != 7u || (ch != GBAT_ADC5_CH_VBAT_QBG && ch != GBAT_ADC5_CH_VPH_PWR)) {
        return GBAT_ERR_INVALID_DATA;
    }
    e = gbat_spmi_read_byte_owned(io, s, &s->adc0, GBAT_ADC5_GEN3_DATA0, &lo);
    if (e) return e;
    e = gbat_spmi_read_byte_owned(io, s, &s->adc0, GBAT_ADC5_GEN3_DATA1, &hi);
    if (e) return e;
    unsigned raw = (lo & 0xffu) | ((hi & 0xffu) << 8);
    if (raw == 0u || raw == 0xffffu || raw == GBAT_ADC5_DATA_INVALID) {
        return GBAT_ERR_INVALID_DATA;
    }
    unsigned mv = (unsigned)(((uint64_t)raw * (uint64_t)GBAT_ADC5_VREF_MV *
                              (uint64_t)GBAT_ADC5_PRESCALE_DEN) / 65536ULL);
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
            (void)gbat_spmi_find_ppid(io, count, GBAT_PPID_PMK8550_ADC0, &out->adc0);
            (void)gbat_spmi_find_ppid(io, count, GBAT_PPID_PM8550B_QBG, &out->qbg);
            (void)gbat_spmi_find_ppid(io, count, GBAT_PPID_PM8550B_USBIN, &out->usbin);

            out->spmi_owned = (out->bcl.owned || out->adc0.owned ||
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
            if (out->bcl.present && out->bcl.owned &&
                gbat_try_read_bcl_mv(io, out, &live_mv) == GBAT_OK) {
                have_live_mv = 1;
            } else if (out->adc0.present && out->adc0.owned &&
                       gbat_try_read_adc0_mv(io, out, &live_mv) == GBAT_OK) {
                have_live_mv = 1;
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
        out->ma = out->is_charging ? GBAT_CAL_MA_VBUS_ON :
                  (out->fully_charged ? 0 : GBAT_CAL_MA_VBUS_OFF);
    } else {
        /* Honest calibrated fallback when PM8550B QBG/BCL are ADSP-owned. */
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

/* Format concise single-line battery telemetry status.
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
    gbat_buf_puts(buf, size, &pos, " adc_own=");
    gbat_buf_put_u64(buf, size, &pos, s->adc0.owned);
    gbat_buf_puts(buf, size, &pos, " qbg_own=");
    gbat_buf_put_u64(buf, size, &pos, s->qbg.owned);
    gbat_buf_puts(buf, size, &pos, " writes=");
    gbat_buf_put_u64(buf, size, &pos, s->pmic_writes);

    size_t written = pos < size ? pos : (size - 1u);
    buf[written] = '\0';
    return (int)written;
}

#endif
