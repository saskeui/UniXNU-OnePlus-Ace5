/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SM8650 (OnePlus Ace 5 / giulia) Battery Telemetry & IOPMPowerSource Model.
 *
 * Hardware provenance (Ace 5 runtime.dts, live Wave 6B silicon logs, and
 * OnePlusOSS/android_kernel_oneplus_sm8650 commit d763ed47deec55451366c1187f813f2f309d88a7):
 *   - Primary SPMI v7 Arbiter (/soc/qcom,spmi@c42d000):
 *       CORE     = 0x0c400000 (size 0x4000, version 0x70010000, 896 channels)
 *       OWNER    = 0x0c42d000 (size 0x1000, EE owner bits [2:0] == 0 -> APPS EE0)
 *       OBSERVER = 0x0c440000 (size 0x8000, stride 0x20/APID, read-only EXT_READL)
 *       CHANNELS = 0x0c500000 (ONLY mapped when opt-in giulia_battery_adc_oneshot=1
 *                  AND PMK8550 ADC0 PPID 0x090 is EE0-owned; NEVER mapped by default!)
 *   - PM8550B (SID 7) BCL v5 (/soc/qcom,spmi@c42d000/qcom,pm8550b@7/bcl@4700):
 *       PPID 0x747, live-verified EE0 owned (bcl_own=1, bcl_type=0x9, bcl_rev=4.2,
 *       bcl_p1=0x47 [HAS_ADC|HAS_IBAT_ADC], bcl_mon=0x80, bcl_raw=0x57..0x59 ->
 *       4334..4434 mV on Ace 5 silicon!).
 *       drivers/thermal/qcom/qti_bcl_pmic5.c:
 *         BCL_REVISION2 (0x01) = dig_major (4 on Ace 5 -> 8-bit 0x76 * 49827 uV/LSB;
 *                                           >= 5 -> 16-bit LE 0x76..0x77 * 194637 nV/LSB)
 *         ANA_MAJOR     (0x03) = ana_major (2 on Ace 5)
 *         BCL_PARAM_1   (0x0e) = bit0 HAS_ADC, bit2 HAS_IBAT_ADC
 *         BCL_MONITOR_EN(0x46) = bit7 monitor enable
 *         BCL_VBAT_READ (0x76..0x77)
 *         BCL_IBAT_READ (0x86..0x87): 8-bit signed * 93753 uA/LSB (dig_major == 4),
 *                                     8-bit signed * 78127 uA/LSB (dig_major < 4),
 *                                     16-bit signed * 61037/366220 nA/LSB (dig_major >= 5)
 *   - PM8550 (SID 1) BCL v5 (/soc/qcom,spmi@c42d000/qcom,pm8550@1/bcl@4700):
 *       PPID 0x147, live-verified EE0 owned (bcl1_own=1).
 *   - PMK8550 (SID 0) ADC5-Gen3 (/soc/qcom,spmi@c42d000/qcom,pmk8550@0/vadc@9000):
 *       PPID 0x090 / 0x091 (SDAM0/SDAM1), live-verified EE0 owned (adc_own=1).
 *       drivers/iio/adc/qcom-spmi-adc5-gen3.c + qcom-vadc-common.c:
 *         HS (0x45), STATUS1 (0x46), EOC_STS (0x4a), EOC_CLR (0x4b),
 *         SID (0x4f & 0xf), PERPH_CH (0x50), TIMER_SEL (0x51), DIG_PARAM (0x52),
 *         FAST_AVG (0x53), ADC_CH_SEL_CTL (0x54), DELAY_CTL (0x55),
 *         CH_DATA(slot) = 0x5c + 2*slot (16-bit LE), CONV_REQ (0xe5).
 *         Channels verified in Ace 5 runtime.dts:
 *           0x78f = pm8550b_vbat_sns_qbg (1:3, full_scale 0x70e4=28900, 0.195 mV/LSB)
 *           0x78e = pm8550b_vph_pwr      (1:3)
 *           0x18e = pm8550_vph_pwr       (1:3)
 *           0x14b = batt_con_therm_adc   (ratiometric 100k PU, RATIO_MAX_ADC7=16384)
 *           0x74c = subboard_temp_adc    (ratiometric 100k PU)
 *           0x044 = pmk8550_xo_therm     (ratiometric 100k PU)
 *           0x703 = pm8550b_die_temp     (absolute, adcmap7_die_temp)
 *           0x103 = pm8550_die_temp      (absolute, adcmap7_die_temp)
 *           0x003 = pmk8550_die_temp     (absolute, adcmap7_die_temp)
 *   - Battery pack (OnePlus Ace 5 PKG110, runtime.dts oplus,batt_num = <0x01>):
 *       Single-cell (1S) 6415 mAh Si-C cell (3.20 V .. 4.65 V operating guard).
 *
 * Safety invariants:
 *   1. Default read-only: writes == 0 unless opt-in giulia_battery_adc_oneshot=1
 *      is explicitly enabled AND PMK8550 ADC0 (0x090) passes live EE0 ownership check.
 *   2. Strict EE0 ownership gate before EVERY observer read and EVERY opt-in write.
 *   3. Honest source reporting (source, temp_src, bcl_mv, adc_mv, writes).
 *   4. Pure integer arithmetic (-mgeneral-regs-only, zero float/double, zero stdio).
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
#define GBAT_SPMI_CHAN_BASE_PA        0x0c500000ULL
#define GBAT_SPMI_CHAN_STRIDE         0x1000u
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
#define GBAT_BCL_VBAT_CONV_REQ        0x72u
#define GBAT_BCL_VBAT_READ            0x76u   /* 0x76..0x77 (16-bit LE if rev>=5) */
#define GBAT_BCL_IBAT_READ            0x86u   /* 0x86..0x87 (signed LE) */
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
#define GBAT_BCL_IBAT_SCALE_UA_R3     78127u  /* rev < 4 (8-bit signed) */
#define GBAT_BCL_IBAT_SCALE_UA_R4     93753u  /* rev == 4 (8-bit signed, Ace 5 rev 4.2) */
#define GBAT_BCL_IBAT_SCALE_NA_R5     61037u  /* rev >= 5 && ana >= 3 (16-bit signed) */
#define GBAT_BCL_IBAT_SCALE_NA_COT    366220u /* rev >= 5 && ana < 3 (16-bit signed) */
#define GBAT_BCL_IBAT_MAX_ABS_MA      15000

/* PMK8550 ADC5-Gen3 SDAM offsets (qcom-adc5-gen3-common.h & qcom-spmi-adc5-gen3.c). */
#define GBAT_ADC5_GEN3_HS             0x45u
#define GBAT_ADC5_GEN3_HS_READY       0x01u
#define GBAT_ADC5_GEN3_STATUS1        0x46u
#define GBAT_ADC5_GEN3_STATUS_EOC     0x01u
#define GBAT_ADC5_GEN3_STATUS_FAULT   0x80u
#define GBAT_ADC5_GEN3_EOC_STS        0x4au
#define GBAT_ADC5_GEN3_EOC_CLR        0x4bu
#define GBAT_ADC5_GEN3_SID            0x4fu
#define GBAT_ADC5_GEN3_SID_MASK       0x0fu
#define GBAT_ADC5_GEN3_PERPH_CH       0x50u   /* bit7 CHAN_CONV_REQ | [2:0] slot */
#define GBAT_ADC5_GEN3_CHAN_CONV_REQ  0x80u
#define GBAT_ADC5_GEN3_SLOT_MASK      0x07u
#define GBAT_ADC5_GEN3_TIMER_SEL      0x51u
#define GBAT_ADC5_GEN3_TIME_IMMED     0x01u
#define GBAT_ADC5_GEN3_DIG_PARAM      0x52u   /* [5:4] cal_sel | [3:2] dec_ratio */
#define GBAT_ADC5_GEN3_CAL_RATIO      0x18u   /* RATIOMETRIC (1<<4) | dec=2 (2<<2) */
#define GBAT_ADC5_GEN3_CAL_ABS        0x28u   /* ABSOLUTE    (2<<4) | dec=2 (2<<2) */
#define GBAT_ADC5_GEN3_FAST_AVG       0x53u
#define GBAT_ADC5_GEN3_FAST_AVG_1     0x80u   /* EN | 1 sample */
#define GBAT_ADC5_GEN3_CH_SEL_CTL     0x54u   /* hardware ADC channel ID */
#define GBAT_ADC5_GEN3_DELAY_CTL      0x55u
#define GBAT_ADC5_GEN3_SETTLE_200US   0x02u   /* hw_settle_1[2] = 200 us */
#define GBAT_ADC5_GEN3_DATA0_BASE     0x5cu   /* CH_DATA0(slot) = 0x5c + 2*slot */
#define GBAT_ADC5_GEN3_CONV_REQ       0xe5u
#define GBAT_ADC5_GEN3_CONV_REQ_BIT   0x01u

/* Verified Ace 5 ADC5-Gen3 channel IDs (runtime.dts vadc@9000). */
#define GBAT_ADC5_CH_DIE_TEMP         0x03u   /* SID 0/1/7 die_temp */
#define GBAT_ADC5_CH_XO_THERM         0x44u   /* SID 0 pmk8550_xo_therm (100k PU) */
#define GBAT_ADC5_CH_BATT_CON_THERM   0x4bu   /* SID 1 batt_con_therm_adc (100k PU) */
#define GBAT_ADC5_CH_SUBBOARD_THERM   0x4cu   /* SID 7 subboard_temp_adc (100k PU) */
#define GBAT_ADC5_CH_VPH_PWR          0x8eu   /* SID 1/7 vph_pwr (1:3) */
#define GBAT_ADC5_CH_VBAT_QBG         0x8fu   /* SID 7 pm8550b_vbat_sns_qbg (1:3) */

#define GBAT_ADC5_VREF_MV             1875u
#define GBAT_ADC5_VREF_UV             1875000ULL
#define GBAT_ADC5_PRESCALE_DEN        3u      /* 1:3 voltage divider */
#define GBAT_ADC5_FULL_SCALE_VOLT     0x70e4u /* 28900 (adc5_gen3_data_pmic) */
#define GBAT_ADC5_MAX_CODE            0x7fffu /* VADC5_MAX_CODE; 0x8000 = invalid */
#define GBAT_ADC7_RATIO_MAX           16384u  /* BIT(14) RATIO_MAX_ADC7 */
#define GBAT_ADC7_R_PU_100K           100000ULL

/* PM8550B SCHG USBIN RT_STS bit (USBIN_PLUGIN_RT_STS). */
#define GBAT_USBIN_PLUGIN_BIT         0x10u

/* OnePlus Ace 5 (PKG110) nominal single-cell (1S) Si-C battery parameters & guards. */
#define GBAT_DESIGN_CAPACITY_MAH      6415u
#define GBAT_VOLTAGE_MIN_MV           3200u
#define GBAT_VOLTAGE_MAX_MV           4650u
#define GBAT_TEMP_INVALID             (-32768)
#define GBAT_TEMP_MIN_DC              (-200)  /* -20.0 C */
#define GBAT_TEMP_MAX_DC              850     /* +85.0 C */
#define GBAT_TEMP_BATT_MIN_DC         0       /*   0.0 C realistic indoor/batt floor */
#define GBAT_TEMP_BATT_MAX_DC         600     /* +60.0 C battery therm upper guard */
#define GBAT_TEMP_PMIC_MAX_DC         650     /* +65.0 C PMIC die upper guard */
#define GBAT_TEMP_TSENS_DELTA_DC      60      /* 6.0 C SoC AOSS -> battery pack offset */
#define GBAT_TEMP_TSENS_CLAMP_MIN_DC  100     /* 10.0 C */
#define GBAT_TEMP_TSENS_CLAMP_MAX_DC  420     /* 42.0 C (below iOS ~45 C thermal lock) */
#define GBAT_TEMP_DEFAULT_DC          250     /* +25.0 C conservative fallback */
#define GBAT_CAL_SOC_PCT              85u
#define GBAT_CAL_MV_VBUS_ON           4150u
#define GBAT_CAL_MV_VBUS_OFF          3980u
#define GBAT_CAL_MA_VBUS_ON           500
#define GBAT_CAL_MA_VBUS_OFF          (-350)

/* SPMI address spaces (GBAT_SPMI_WRITER is ONLY used if opt-in oneshot enabled). */
enum gbat_spmi_space {
    GBAT_SPMI_CORE = 0,
    GBAT_SPMI_OWNER = 1,
    GBAT_SPMI_OBSERVER = 2,
    GBAT_SPMI_WRITER = 3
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
    GBAT_ERR_INVALID_DATA = 8,
    GBAT_ERR_MAP = 9
};

enum gbat_source_kind {
    GBAT_SRC_USB_VBUS_CALIBRATED = 0,
    GBAT_SRC_SPMI_LIVE = 1
};

enum gbat_temp_source_kind {
    GBAT_TEMP_SRC_FALLBACK  = 0,
    GBAT_TEMP_SRC_TSENS_EST = 1,
    GBAT_TEMP_SRC_ADC5_PMIC = 2,
    GBAT_TEMP_SRC_ADC5_BATT = 3,
    GBAT_TEMP_SRC_HINT      = 4
};

struct gbat_spmi_io {
    void *context;
    uint32_t (*read)(void *context, unsigned space, unsigned offset);
    void (*write_obs)(void *context, unsigned offset, uint32_t value);
    void (*delay_us)(void *context, unsigned us);
};

/* Optional opt-in writer callbacks for EE0-owned ADC5-Gen3 SDAM0 one-shot reads.
 * Leave NULL in default read-only mode so ZERO SPMI writer transactions occur. */
struct gbat_adc_writer_io {
    int (*map_writer)(void *context, unsigned apid);
    void (*write_chan)(void *context, unsigned offset, uint32_t value);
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
    unsigned oneshot_used;
    unsigned writer_poisoned;
    unsigned temp_raw;
    int32_t temp_dc;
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
    unsigned temp_source;     /* enum gbat_temp_source_kind */
    unsigned spmi_owned;      /* 1 if any battery telemetry PPID is EE0-owned */
    unsigned hw_sample_valid; /* 1 only when live EE0-owned SPMI reading validated */
    unsigned vbus_online;     /* 1 when USB/external power detected */
    unsigned is_charging;
    unsigned fully_charged;
    unsigned soc_pct;         /* 1..100 */
    unsigned mv;              /* selected live/fallback mV (3200..4650) */
    unsigned bcl_mv;          /* live BCL mV (0 if unavailable) */
    unsigned adc_mv;          /* live calibrated ADC5-Gen3 mV (0 if unavailable) */
    int32_t ma;               /* +charging, -discharging */
    int32_t temp_dc;          /* deciCelsius (0.1 C) */
    unsigned temp_estimated;  /* 1 when temperature is not direct battery NTC */
    unsigned cycle_count;
    int32_t time_remaining;   /* minutes, -1 when unknown */
    unsigned pmic_writes;     /* 0 in default read-only mode; exact count if oneshot */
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
    const char *temp_source;
};

static inline const char *gbat_source_name(unsigned source)
{
    return source == GBAT_SRC_SPMI_LIVE ? "spmi-live" : "usb-vbus-calibrated";
}

static inline const char *gbat_temp_source_name(unsigned temp_source)
{
    switch (temp_source) {
    case GBAT_TEMP_SRC_ADC5_BATT: return "adc5-batt";
    case GBAT_TEMP_SRC_ADC5_PMIC: return "adc5-pmic";
    case GBAT_TEMP_SRC_TSENS_EST: return "tsens-est";
    case GBAT_TEMP_SRC_HINT:      return "hint";
    case GBAT_TEMP_SRC_FALLBACK:
    default:                      return "fallback";
    }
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

/* Decode BCL IBAT raw register into Apple IOPMPowerSource mA (+charging, -discharging).
 * Returns 1 if valid and within [-15000..+15000] mA, else 0. */
static inline int gbat_bcl_decode_ibat_ma(unsigned dig_major, unsigned ana_major,
                                          unsigned raw, int32_t *out_iopm_ma)
{
    if (!out_iopm_ma) return 0;
    int32_t bcl_ma = 0;
    if (dig_major >= GBAT_BCL_GEN4_MAJOR_REV) {
        if (raw == 0u || raw == 0x7fffu || raw == 0x8000u || raw >= 0xffffu) {
            return 0;
        }
        int32_t sraw = (raw & 0x8000u) ? ((int32_t)raw - 65536) : (int32_t)raw;
        int64_t scale = (ana_major >= GBAT_BCL_GEN4_ANA_MAJOR)
            ? (int64_t)GBAT_BCL_IBAT_SCALE_NA_R5
            : (int64_t)GBAT_BCL_IBAT_SCALE_NA_COT;
        bcl_ma = (int32_t)(((int64_t)sraw * scale) / 1000000LL);
    } else {
        raw &= 0xffu;
        if (raw == 0u || raw == 0x7fu || raw == 0x80u || raw == 0xffu) {
            return 0;
        }
        int32_t sraw = (raw & 0x80u) ? ((int32_t)raw - 256) : (int32_t)raw;
        int64_t scale = (dig_major >= GBAT_BCL_GEN3_MAJOR_REV)
            ? (int64_t)GBAT_BCL_IBAT_SCALE_UA_R4
            : (int64_t)GBAT_BCL_IBAT_SCALE_UA_R3;
        bcl_ma = (int32_t)(((int64_t)sraw * scale) / 1000LL);
    }
    int32_t iopm_ma = -bcl_ma;
    if (iopm_ma < -GBAT_BCL_IBAT_MAX_ABS_MA || iopm_ma > GBAT_BCL_IBAT_MAX_ABS_MA) {
        return 0;
    }
    *out_iopm_ma = iopm_ma;
    return 1;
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

/* Decode PMIC7 ADC5-Gen3 die temperature (qcom_vadc7_scale_hw_calib_die_temp /
 * adcmap7_die_temp[] from qcom-vadc-common.c:334) into deciCelsius (0.1 C). */
static inline int32_t gbat_adc5_decode_die_temp_dc(unsigned raw)
{
    static const uint32_t k_uv[12] = {
        433700u, 473100u, 512400u, 551500u, 590500u, 629300u,
        667900u, 706400u, 744600u, 782500u, 820100u, 857300u
    };
    static const int32_t k_dc[12] = {
        -600, -400, -200, 0, 200, 400, 600, 800, 1000, 1200, 1400, 1600
    };
    if (raw == 0u || raw > GBAT_ADC5_MAX_CODE) {
        return GBAT_TEMP_INVALID;
    }
    uint32_t uv = (uint32_t)(((uint64_t)raw * GBAT_ADC5_VREF_UV) /
                             (uint64_t)GBAT_ADC5_FULL_SCALE_VOLT);
    if (uv < k_uv[0] || uv > k_uv[11]) {
        return GBAT_TEMP_INVALID;
    }
    for (unsigned i = 1u; i < 12u; i++) {
        if (uv <= k_uv[i]) {
            uint64_t num = (uint64_t)(uv - k_uv[i - 1u]) *
                           (uint64_t)(k_dc[i] - k_dc[i - 1u]);
            uint64_t den = (uint64_t)(k_uv[i] - k_uv[i - 1u]);
            return k_dc[i - 1u] + (int32_t)(num / den);
        }
    }
    return k_dc[11];
}

/* Decode PMIC7 ADC5-Gen3 ratiometric 100k pull-up NTCG104EF104 thermistor
 * (qcom_vadc7_scale_hw_calib_therm / adcmap7_100k[] from qcom-vadc-common.c:352)
 * into deciCelsius (0.1 C). Returns GBAT_TEMP_INVALID if out of table bounds. */
static inline int32_t gbat_adc5_decode_ntc100k_dc(unsigned raw)
{
    /* Monotonic decreasing resistance (Ohms) vs temperature (0.1 C).
     * Exact points from adcmap7_100k[] (y_dc = y_raw * 10 / 1024). */
    static const uint32_t k_ohm[16] = {
        969740u, 556100u, 355598u, 271806u, 209390u, 162519u,
        127046u, 100000u,  79232u,  63176u,  50681u,  40897u,
         33190u,  27082u,  22216u,  15180u
    };
    static const int32_t k_dc[16] = {
        -200, -80, 0, 50, 100, 150, 200, 250,
         300, 350, 400, 450, 500, 550, 600, 700
    };
    if (raw == 0u || raw >= GBAT_ADC7_RATIO_MAX) {
        return GBAT_TEMP_INVALID;
    }
    uint64_t r_ohm = ((uint64_t)raw * GBAT_ADC7_R_PU_100K) /
                     (uint64_t)(GBAT_ADC7_RATIO_MAX - raw);
    if (r_ohm > (uint64_t)k_ohm[0] || r_ohm < (uint64_t)k_ohm[15]) {
        return GBAT_TEMP_INVALID;
    }
    for (unsigned i = 1u; i < 16u; i++) {
        if (r_ohm >= (uint64_t)k_ohm[i]) {
            uint64_t span_r = (uint64_t)(k_ohm[i - 1u] - k_ohm[i]);
            uint64_t step_r = (uint64_t)k_ohm[i - 1u] - r_ohm;
            int32_t span_t = k_dc[i] - k_dc[i - 1u];
            return k_dc[i - 1u] + (int32_t)((step_r * (uint64_t)span_t) / span_r);
        }
    }
    return k_dc[15];
}

/* Derive conservative battery temperature from live SM8650 TSENS v2 AOSS reading. */
static inline int32_t gbat_temp_from_tsens_dc(int32_t tsens_dc)
{
    if (tsens_dc == GBAT_TEMP_INVALID || tsens_dc < -400 || tsens_dc > 1500) {
        return GBAT_TEMP_INVALID;
    }
    int32_t est = tsens_dc - GBAT_TEMP_TSENS_DELTA_DC;
    if (est < GBAT_TEMP_TSENS_CLAMP_MIN_DC) est = GBAT_TEMP_TSENS_CLAMP_MIN_DC;
    if (est > GBAT_TEMP_TSENS_CLAMP_MAX_DC) est = GBAT_TEMP_TSENS_CLAMP_MAX_DC;
    return est;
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
    d->oneshot_used = 0u;
    d->writer_poisoned = 0u;
    d->temp_raw = 0u;
    d->temp_dc = GBAT_TEMP_INVALID;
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
    s->temp_source = GBAT_TEMP_SRC_FALLBACK;
    s->spmi_owned = 0u;
    s->hw_sample_valid = 0u;
    s->vbus_online = 0u;
    s->is_charging = 0u;
    s->fully_charged = 0u;
    s->soc_pct = GBAT_CAL_SOC_PCT;
    s->mv = GBAT_CAL_MV_VBUS_OFF;
    s->bcl_mv = 0u;
    s->adc_mv = 0u;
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

static inline int gbat_spmi_verify_ee0(const struct gbat_spmi_io *io,
                                       const struct gbat_spmi_channel *ch)
{
    if (!ch->present || ch->apid >= GBAT_SPMI_MAX_APIDS) return GBAT_ERR_CHANNEL;
    if (!ch->owned) return GBAT_ERR_UNOWNED;
    if (io->read(io->context, GBAT_SPMI_CORE, 0x2000u + 4u * ch->apid) != ch->mapping) {
        return GBAT_ERR_CHANGED;
    }
    uint32_t own = io->read(io->context, GBAT_SPMI_OWNER, 4u * ch->apid);
    if (own == 0xffffffffu) return GBAT_ERR_IO;
    if ((own & 7u) != GBAT_SPMI_EE_APPS) return GBAT_ERR_UNOWNED;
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
    if (offset > 255u) return GBAT_ERR_CHANNEL;
    int e = gbat_spmi_verify_ee0(io, ch);
    if (e) return e;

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

/* Strictly EE0-ownership-gated opt-in SPMI EXT_WRITEL (only for ADC5-Gen3 SDAM0). */
static inline int gbat_spmi_write_byte_owned(const struct gbat_spmi_io *io,
                                             const struct gbat_adc_writer_io *wio,
                                             struct gbat_snapshot *s,
                                             const struct gbat_spmi_channel *ch,
                                             unsigned offset, unsigned value)
{
    if (!io || !wio || !s || !ch || !io->read || !io->delay_us || !wio->write_chan) {
        return GBAT_ERR_ARG;
    }
    if (s->adc_diag.writer_poisoned) return GBAT_ERR_IO;
    if (offset > 255u) return GBAT_ERR_CHANNEL;
    int e = gbat_spmi_verify_ee0(io, ch);
    if (e) return e;

    wio->write_chan(io->context, 0x10u, value & 0xffu);
    wio->write_chan(io->context, 0x00u, (offset & 0xffu) << 4);
    s->pmic_writes++;

    for (unsigned i = 0u; i < 1000u; i++) {
        uint32_t st = io->read(io->context, GBAT_SPMI_WRITER, 8u);
        s->spmi_status = st;
        if (st == 0xffffffffu || (st & 0x0eu) != 0u) {
            s->adc_diag.writer_poisoned = 1u;
            return GBAT_ERR_IO;
        }
        if ((st & 1u) != 0u) {
            return GBAT_OK;
        }
        io->delay_us(io->context, 1u);
    }
    s->adc_diag.writer_poisoned = 1u;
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
 * Reads BOTH VBAT (0x76..0x77) and IBAT (0x86..0x87) strictly read-only. */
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

    /* Read-only BPM backup (0xa4 sync / 0xa6 min) if Gen4 0x76..0x77 had no reading. */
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

    /* Read live BCL_IBAT_READ (0x86 if rev<=4, 0x86..0x87 if rev>=5) when supported. */
    if ((rev2 < GBAT_BCL_GEN3_MAJOR_REV) || (p1 & GBAT_BCL_PARAM_HAS_IBAT) != 0u) {
        unsigned ibat_raw = 0u;
        int ie = (rev2 >= GBAT_BCL_GEN4_MAJOR_REV)
            ? gbat_spmi_read_u16_owned(io, s, ch, GBAT_BCL_IBAT_READ, &ibat_raw)
            : gbat_spmi_read_byte_owned(io, s, ch, GBAT_BCL_IBAT_READ, &ibat_raw);
        if (ie == GBAT_OK) {
            diag->ibat_raw = ibat_raw;
            int32_t decoded_ma = 0;
            if (gbat_bcl_decode_ibat_ma(rev2, ana, ibat_raw, &decoded_ma)) {
                diag->ibat_valid = 1u;
                diag->ibat_ma = decoded_ma;
            }
        }
    }

    if (rev2 >= GBAT_BCL_GEN3_MAJOR_REV && (p1 & GBAT_BCL_PARAM_HAS_ADC) == 0u) {
        return GBAT_ERR_INVALID_DATA;
    }
    if (mv < GBAT_VOLTAGE_MIN_MV || mv > GBAT_VOLTAGE_MAX_MV) {
        return GBAT_ERR_INVALID_DATA;
    }
    *out_mv = mv;
    return GBAT_OK;
}

/* Passive, strictly read-only inspection of PMK8550 ADC5-Gen3 SDAM (0x090 / 0x091).
 * Decodes VBAT/VPH voltage OR die/NTC temperature if SDAM currently holds one. */
static inline int gbat_try_read_adc_ch(const struct gbat_spmi_io *io,
                                       struct gbat_snapshot *s,
                                       struct gbat_spmi_channel *ch,
                                       struct gbat_adc_diag *diag,
                                       unsigned *out_mv,
                                       int32_t *out_temp_dc,
                                       unsigned *out_temp_src)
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

    diag->status1 = st1;
    diag->eoc_sts = eoc;
    diag->sid = sid;
    diag->slot = slot;
    diag->ch_sel = ch_sel;
    diag->raw = raw;

    if ((st1 & GBAT_ADC5_GEN3_STATUS_FAULT) != 0u) {
        return GBAT_ERR_INVALID_DATA;
    }
    if ((st1 & GBAT_ADC5_GEN3_STATUS_EOC) == 0u && (eoc & (1u << slot)) == 0u) {
        return GBAT_ERR_INVALID_DATA;
    }

    int is_batt_volt =
        (sid == 7u && (ch_sel == GBAT_ADC5_CH_VBAT_QBG || ch_sel == GBAT_ADC5_CH_VPH_PWR)) ||
        (sid == 1u && ch_sel == GBAT_ADC5_CH_VPH_PWR);
    if (is_batt_volt) {
        unsigned mv = gbat_adc5_decode_vbat_mv(raw);
        diag->mv = mv;
        if (mv >= GBAT_VOLTAGE_MIN_MV && mv <= GBAT_VOLTAGE_MAX_MV) {
            *out_mv = mv;
            return GBAT_OK;
        }
        return GBAT_ERR_INVALID_DATA;
    }

    /* Passive temperature decode if SDAM happens to hold a known thermal channel. */
    if (out_temp_dc && out_temp_src) {
        if ((sid == 1u && ch_sel == GBAT_ADC5_CH_BATT_CON_THERM) ||
            (sid == 7u && ch_sel == GBAT_ADC5_CH_SUBBOARD_THERM) ||
            (sid == 0u && ch_sel == GBAT_ADC5_CH_XO_THERM)) {
            int32_t tdc = gbat_adc5_decode_ntc100k_dc(raw);
            if (tdc >= GBAT_TEMP_BATT_MIN_DC && tdc <= GBAT_TEMP_BATT_MAX_DC) {
                diag->temp_raw = raw;
                diag->temp_dc = tdc;
                *out_temp_dc = tdc;
                *out_temp_src = GBAT_TEMP_SRC_ADC5_BATT;
            }
        } else if ((sid == 7u || sid == 1u || sid == 0u) && ch_sel == GBAT_ADC5_CH_DIE_TEMP) {
            int32_t tdc = gbat_adc5_decode_die_temp_dc(raw);
            if (tdc >= GBAT_TEMP_BATT_MIN_DC && tdc <= GBAT_TEMP_PMIC_MAX_DC) {
                diag->temp_raw = raw;
                diag->temp_dc = tdc;
                *out_temp_dc = tdc;
                *out_temp_src = GBAT_TEMP_SRC_ADC5_PMIC;
            }
        }
    }
    return GBAT_ERR_INVALID_DATA;
}

/* Opt-in bounded one-shot ADC5-Gen3 conversion on EE0-owned PMK8550 SDAM0 slot 0.
 * Matches qcom-spmi-adc5-gen3.c lines 393-565. Strictly gated by caller opt-in. */
static inline int gbat_adc5_oneshot_read(const struct gbat_spmi_io *io,
                                         const struct gbat_adc_writer_io *wio,
                                         struct gbat_snapshot *s,
                                         const struct gbat_spmi_channel *ch,
                                         unsigned target_sid,
                                         unsigned target_ch,
                                         unsigned dig_param,
                                         unsigned *out_raw)
{
    if (!io || !wio || !s || !ch || !out_raw || !wio->write_chan) {
        return GBAT_ERR_ARG;
    }
    int e = gbat_spmi_verify_ee0(io, ch);
    if (e) return e;

    /* 1. Wait for PBS handshake ready (HS == 0x01 && CONV_REQ == 0x00), bounded ~15 ms. */
    unsigned hs_ready = 0u;
    for (unsigned i = 0u; i < 150u; i++) {
        unsigned hs = 0u, creq = 1u;
        e = gbat_spmi_read_byte_owned(io, s, ch, GBAT_ADC5_GEN3_HS, &hs);
        if (e) return e;
        if (hs == GBAT_ADC5_GEN3_HS_READY) {
            e = gbat_spmi_read_byte_owned(io, s, ch, GBAT_ADC5_GEN3_CONV_REQ, &creq);
            if (e) return e;
            if (creq == 0u) {
                hs_ready = 1u;
                break;
            }
        }
        io->delay_us(io->context, 100u);
    }
    if (!hs_ready) return GBAT_ERR_TIMEOUT;

    /* 2. Configure SDAM0 slot 0 for immediate conversion & trigger PBS. */
    if ((e = gbat_spmi_write_byte_owned(io, wio, s, ch, GBAT_ADC5_GEN3_SID, target_sid & GBAT_ADC5_GEN3_SID_MASK)) ||
        (e = gbat_spmi_write_byte_owned(io, wio, s, ch, GBAT_ADC5_GEN3_PERPH_CH, GBAT_ADC5_GEN3_CHAN_CONV_REQ)) ||
        (e = gbat_spmi_write_byte_owned(io, wio, s, ch, GBAT_ADC5_GEN3_TIMER_SEL, GBAT_ADC5_GEN3_TIME_IMMED)) ||
        (e = gbat_spmi_write_byte_owned(io, wio, s, ch, GBAT_ADC5_GEN3_DIG_PARAM, dig_param & 0xffu)) ||
        (e = gbat_spmi_write_byte_owned(io, wio, s, ch, GBAT_ADC5_GEN3_FAST_AVG, GBAT_ADC5_GEN3_FAST_AVG_1)) ||
        (e = gbat_spmi_write_byte_owned(io, wio, s, ch, GBAT_ADC5_GEN3_CH_SEL_CTL, target_ch & 0xffu)) ||
        (e = gbat_spmi_write_byte_owned(io, wio, s, ch, GBAT_ADC5_GEN3_DELAY_CTL, GBAT_ADC5_GEN3_SETTLE_200US)) ||
        (e = gbat_spmi_write_byte_owned(io, wio, s, ch, GBAT_ADC5_GEN3_CONV_REQ, GBAT_ADC5_GEN3_CONV_REQ_BIT))) {
        return e;
    }

    /* 3. Poll EOC_STS bit 0 (bounded ~25 ms). */
    unsigned eoc_done = 0u;
    for (unsigned i = 0u; i < 250u; i++) {
        unsigned eoc = 0u;
        e = gbat_spmi_read_byte_owned(io, s, ch, GBAT_ADC5_GEN3_EOC_STS, &eoc);
        if (e) return e;
        if ((eoc & 1u) != 0u) {
            eoc_done = 1u;
            break;
        }
        io->delay_us(io->context, 100u);
    }
    if (!eoc_done) return GBAT_ERR_TIMEOUT;

    unsigned st1 = 0u, raw = 0u;
    e = gbat_spmi_read_byte_owned(io, s, ch, GBAT_ADC5_GEN3_STATUS1, &st1);
    if (e) return e;
    e = gbat_spmi_read_u16_owned(io, s, ch, GBAT_ADC5_GEN3_DATA0_BASE, &raw);

    /* 4. Clear EOC status cleanly regardless of conversion data validity. */
    (void)gbat_spmi_write_byte_owned(io, wio, s, ch, GBAT_ADC5_GEN3_EOC_CLR, 1u);
    (void)gbat_spmi_write_byte_owned(io, wio, s, ch, GBAT_ADC5_GEN3_PERPH_CH, 0u);
    (void)gbat_spmi_write_byte_owned(io, wio, s, ch, GBAT_ADC5_GEN3_CONV_REQ, GBAT_ADC5_GEN3_CONV_REQ_BIT);

    if (e) return e;
    if ((st1 & GBAT_ADC5_GEN3_STATUS_FAULT) != 0u || raw == 0u || raw > GBAT_ADC5_MAX_CODE) {
        return GBAT_ERR_INVALID_DATA;
    }
    *out_raw = raw;
    return GBAT_OK;
}

/* Full battery telemetry probe (read-only by default; optional opt-in ADC5 one-shot
 * when adc_oneshot != 0 && wio != NULL; optional live TSENS v2 AOSS temp fallback). */
static inline void gbat_probe_ex(const struct gbat_spmi_io *io,
                                 const struct gbat_adc_writer_io *wio,
                                 int adc_oneshot,
                                 int vbus_hint,
                                 int32_t temp_hint_dc,
                                 int32_t tsens_dc,
                                 struct gbat_snapshot *out)
{
    if (!out) return;
    gbat_snapshot_reset(out);

    unsigned bcl_mv = 0u;
    unsigned adc_mv = 0u;
    int have_live_ma = 0;
    int32_t live_ma = 0;
    int have_hw_vbus = 0;
    unsigned hw_vbus = 0u;
    int32_t adc_temp_dc = GBAT_TEMP_INVALID;
    unsigned adc_temp_src = GBAT_TEMP_SRC_FALLBACK;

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

            if (out->usbin.present && out->usbin.owned) {
                unsigned rt = 0u;
                if (gbat_spmi_read_byte_owned(io, out, &out->usbin,
                                              GBAT_REG_INT_RT_STS, &rt) == GBAT_OK) {
                    have_hw_vbus = 1;
                    hw_vbus = (rt & GBAT_USBIN_PLUGIN_BIT) != 0u ? 1u : 0u;
                }
            }

            /* 1. Probe PM8550B BCL v5 (0x747) strictly read-only for VBAT + IBAT. */
            if (out->bcl.present && out->bcl.owned) {
                struct gbat_bcl_diag d0;
                unsigned mv0 = 0u;
                if (gbat_try_read_bcl_ch(io, out, &out->bcl, &d0, &mv0) == GBAT_OK) {
                    bcl_mv = mv0;
                    if (d0.ibat_valid) {
                        have_live_ma = 1;
                        live_ma = d0.ibat_ma;
                    }
                }
                out->bcl_diag = d0;
            }

            /* 2. If PM8550B BCL did not yield live VBAT, try PM8550 BCL v5 (0x147). */
            if (bcl_mv == 0u && out->bcl1.present && out->bcl1.owned) {
                struct gbat_bcl_diag d1;
                unsigned mv1 = 0u;
                if (gbat_try_read_bcl_ch(io, out, &out->bcl1, &d1, &mv1) == GBAT_OK) {
                    bcl_mv = mv1;
                    out->bcl_diag = d1;
                    if (!have_live_ma && d1.ibat_valid) {
                        have_live_ma = 1;
                        live_ma = d1.ibat_ma;
                    }
                } else if (out->bcl_diag.ppid == 0u) {
                    out->bcl_diag = d1;
                }
            }

            /* 3. Passive read-only inspection of PMK8550 ADC5-Gen3 SDAM0/SDAM1. */
            if (out->adc0.present && out->adc0.owned) {
                struct gbat_adc_diag a0;
                unsigned mv_a0 = 0u;
                int ae = gbat_try_read_adc_ch(io, out, &out->adc0, &a0, &mv_a0,
                                              &adc_temp_dc, &adc_temp_src);
                out->adc_diag = a0;
                if (ae == GBAT_OK) {
                    adc_mv = mv_a0;
                }
            }
            if (adc_mv == 0u && out->adc1.present && out->adc1.owned) {
                struct gbat_adc_diag a1;
                unsigned mv_a1 = 0u;
                int32_t t1 = GBAT_TEMP_INVALID;
                unsigned ts1 = GBAT_TEMP_SRC_FALLBACK;
                int ae = gbat_try_read_adc_ch(io, out, &out->adc1, &a1, &mv_a1, &t1, &ts1);
                if (ae == GBAT_OK) {
                    adc_mv = mv_a1;
                    out->adc_diag = a1;
                } else {
                    if (adc_temp_dc == GBAT_TEMP_INVALID && t1 != GBAT_TEMP_INVALID) {
                        adc_temp_dc = t1;
                        adc_temp_src = ts1;
                    }
                    if (out->adc_diag.ppid == 0u) {
                        out->adc_diag = a1;
                    }
                }
            }

            /* 4. Optional opt-in EE0-owned ADC5-Gen3 one-shot (high-res VBAT + NTC/die temp). */
            if (adc_oneshot != 0 && wio && wio->map_writer && wio->write_chan &&
                out->adc0.present && out->adc0.owned &&
                wio->map_writer(io->context, out->adc0.apid)) {
                out->adc_diag.oneshot_used = 1u;
                unsigned raw_vbat = 0u;
                if (gbat_adc5_oneshot_read(io, wio, out, &out->adc0,
                                           7u, GBAT_ADC5_CH_VBAT_QBG,
                                           GBAT_ADC5_GEN3_CAL_ABS, &raw_vbat) == GBAT_OK) {
                    unsigned mv_os = gbat_adc5_decode_vbat_mv(raw_vbat);
                    if (mv_os >= GBAT_VOLTAGE_MIN_MV && mv_os <= GBAT_VOLTAGE_MAX_MV) {
                        adc_mv = mv_os;
                        out->adc_diag.sid = 7u;
                        out->adc_diag.slot = 0u;
                        out->adc_diag.ch_sel = GBAT_ADC5_CH_VBAT_QBG;
                        out->adc_diag.raw = raw_vbat;
                        out->adc_diag.mv = mv_os;
                    }
                }
                unsigned raw_ntc = 0u;
                if (!out->adc_diag.writer_poisoned &&
                    gbat_adc5_oneshot_read(io, wio, out, &out->adc0,
                                           1u, GBAT_ADC5_CH_BATT_CON_THERM,
                                           GBAT_ADC5_GEN3_CAL_RATIO, &raw_ntc) == GBAT_OK) {
                    int32_t tdc = gbat_adc5_decode_ntc100k_dc(raw_ntc);
                    if (tdc >= GBAT_TEMP_BATT_MIN_DC && tdc <= GBAT_TEMP_BATT_MAX_DC) {
                        adc_temp_dc = tdc;
                        adc_temp_src = GBAT_TEMP_SRC_ADC5_BATT;
                        out->adc_diag.temp_raw = raw_ntc;
                        out->adc_diag.temp_dc = tdc;
                    }
                }
                if (adc_temp_dc == GBAT_TEMP_INVALID && !out->adc_diag.writer_poisoned) {
                    unsigned raw_die = 0u;
                    if (gbat_adc5_oneshot_read(io, wio, out, &out->adc0,
                                               7u, GBAT_ADC5_CH_DIE_TEMP,
                                               GBAT_ADC5_GEN3_CAL_ABS, &raw_die) == GBAT_OK) {
                        int32_t tdc = gbat_adc5_decode_die_temp_dc(raw_die);
                        if (tdc >= GBAT_TEMP_BATT_MIN_DC && tdc <= GBAT_TEMP_PMIC_MAX_DC) {
                            adc_temp_dc = tdc;
                            adc_temp_src = GBAT_TEMP_SRC_ADC5_PMIC;
                            out->adc_diag.temp_raw = raw_die;
                            out->adc_diag.temp_dc = tdc;
                        }
                    }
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

    /* Prefer high-res ADC5-Gen3 mV (0.195 mV/LSB) over BCL v4.2 (50 mV/LSB) when both valid. */
    unsigned live_mv = (adc_mv != 0u) ? adc_mv : bcl_mv;
    int have_live_mv = (live_mv != 0u);
    out->bcl_mv = bcl_mv;
    out->adc_mv = adc_mv;

    /* 4-tier temperature selection: ADC5 batt/PMIC -> explicit hint -> TSENS AOSS -> 25.0 C. */
    if (adc_temp_dc != GBAT_TEMP_INVALID) {
        out->temp_dc = adc_temp_dc;
        out->temp_source = adc_temp_src;
        out->temp_estimated = (adc_temp_src == GBAT_TEMP_SRC_ADC5_BATT) ? 0u : 1u;
    } else if (temp_hint_dc >= GBAT_TEMP_MIN_DC && temp_hint_dc <= GBAT_TEMP_MAX_DC) {
        out->temp_dc = temp_hint_dc;
        out->temp_source = GBAT_TEMP_SRC_HINT;
        out->temp_estimated = have_live_mv ? 0u : 1u;
    } else {
        int32_t tsens_est = gbat_temp_from_tsens_dc(tsens_dc);
        if (tsens_est != GBAT_TEMP_INVALID) {
            out->temp_dc = tsens_est;
            out->temp_source = GBAT_TEMP_SRC_TSENS_EST;
            out->temp_estimated = 1u;
        } else {
            out->temp_dc = GBAT_TEMP_DEFAULT_DC;
            out->temp_source = GBAT_TEMP_SRC_FALLBACK;
            out->temp_estimated = 1u;
        }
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
        out->source = GBAT_SRC_USB_VBUS_CALIBRATED;
        out->hw_sample_valid = 0u;
        out->soc_pct = GBAT_CAL_SOC_PCT;
        out->mv = out->vbus_online ? GBAT_CAL_MV_VBUS_ON : GBAT_CAL_MV_VBUS_OFF;
        out->fully_charged = 0u;
        out->is_charging = out->vbus_online ? 1u : 0u;
        out->ma = have_live_ma ? live_ma :
                  (out->vbus_online ? GBAT_CAL_MA_VBUS_ON : GBAT_CAL_MA_VBUS_OFF);
    }
    out->cycle_count = 0u;
    out->time_remaining = -1;
}

/* Strictly read-only 4-argument probe wrapper (guarantees pmic_writes == 0). */
static inline void gbat_probe(const struct gbat_spmi_io *io,
                              int vbus_hint,
                              int32_t temp_hint_dc,
                              struct gbat_snapshot *out)
{
    gbat_probe_ex(io, NULL, 0, vbus_hint, temp_hint_dc, GBAT_TEMP_INVALID, out);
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
    out->temp_source = gbat_temp_source_name(s ? s->temp_source : GBAT_TEMP_SRC_FALLBACK);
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

/* Format concise single-line battery telemetry + BCL/ADC/temp diagnostic status.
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
    gbat_buf_puts(buf, size, &pos, " bcl_mv=");
    gbat_buf_put_u64(buf, size, &pos, s->bcl_mv);
    gbat_buf_puts(buf, size, &pos, " adc_mv=");
    gbat_buf_put_u64(buf, size, &pos, s->adc_mv);
    gbat_buf_puts(buf, size, &pos, " temp_dc=");
    gbat_buf_put_i32(buf, size, &pos, s->temp_dc);
    gbat_buf_puts(buf, size, &pos, " temp_src=");
    gbat_buf_puts(buf, size, &pos, gbat_temp_source_name(s->temp_source));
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
    gbat_buf_puts(buf, size, &pos, " ibat_raw=");
    gbat_buf_put_hex(buf, size, &pos, s->bcl_diag.ibat_raw);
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
