/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host C11 / ASan / UBSan / -Wshorten-64-to-32 test suite for Wave 4A / 6B / 8H:
 *   1. SM8650 SPMI v7 EE0 ownership gating (zero writes / zero unowned reads)
 *   2. Live Ace 5 BCL v4.2 replay (0x747 rev=4.2, VBAT 0x57..0x59, signed 8-bit IBAT 0x86)
 *      + BCL Gen4 (rev=5.3 16-bit VBAT/IBAT, BPM backup) + PM8550 BCL (0x147)
 *   3. PMK8550 ADC5-Gen3 SDAM0/1 passive + opt-in EE0-owned one-shot high-res VBAT,
 *      100k NTC thermistor & PMIC7 die temp LUTs, plus TSENS v2 AOSS fallback
 *   4. GiuliaBatteryPowerSource IOPMPowerSource property bounds & status formatter
 *   5. OLED display-off EPSS floor, Prime CL3 gating & wake restore transitions
 *   6. TSENS v2 3-tier thermal throttling (75/85/92 C) with 5 C hysteresis
 *   7. Read-only PSCI PSCI_FEATURES(CPU_SUSPEND) probe + opt-in bounded idle.ret.probe
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../ios16/platform/giulia_battery.h"
#include "../ios16/platform/giulia_idle_power.h"
#include "../ios16/platform/giulia_platform_cpufreq.h"

/* ---------------- Mock SPMI v7 Primary Bus (Ace 5 layout) ---------------- */

struct mock_spmi {
    uint32_t version;
    uint32_t features;
    uint32_t mapping[GBAT_SPMI_MAX_APIDS];
    uint32_t owner[GBAT_SPMI_MAX_APIDS];
    uint8_t bcl[256];
    uint8_t bcl1[256];
    uint8_t adc0[256];
    uint8_t adc1[256];
    uint8_t qbg[256];
    uint8_t usbin[256];
    uint32_t obs_status;
    uint32_t wr_status;
    unsigned obs_timeout;
    unsigned wr_timeout;
    unsigned wr_fail_after;
    unsigned obs_writes;
    unsigned wr_writes;
    unsigned map_writer_calls;
    unsigned mapped_writer_apid;
    uint32_t last_wr_data;
    unsigned last_obs_apid;
    unsigned last_obs_off;
    unsigned drop_owner_on_read;
    unsigned mutate_map_on_read;
    unsigned tear_bcl_hi_once;
    unsigned delay_calls;
    /* Simulated one-shot ADC5-Gen3 conversion outputs by (sid << 8) | ch */
    uint16_t oneshot_vbat_code;
    uint16_t oneshot_ntc_code;
    uint16_t oneshot_die_code;
};

static uint8_t *mock_ppid_regs(struct mock_spmi *m, unsigned ppid)
{
    if (ppid == GBAT_PPID_PM8550B_BCL) return m->bcl;
    if (ppid == GBAT_PPID_PM8550_BCL) return m->bcl1;
    if (ppid == GBAT_PPID_PMK8550_ADC0) return m->adc0;
    if (ppid == GBAT_PPID_PMK8550_ADC1) return m->adc1;
    if (ppid == GBAT_PPID_PM8550B_QBG) return m->qbg;
    if (ppid == GBAT_PPID_PM8550B_USBIN) return m->usbin;
    assert(0 && "unexpected PPID read");
    return NULL;
}

static uint32_t mock_spmi_read(void *ctx, unsigned space, unsigned offset)
{
    struct mock_spmi *m = (struct mock_spmi *)ctx;
    if (space == GBAT_SPMI_CORE) {
        if (offset == 0u) return m->version;
        if (offset == 4u) return m->features;
        assert(offset >= 0x2000u && offset < 0x3000u && (offset & 3u) == 0u);
        return m->mapping[(offset - 0x2000u) / 4u];
    }
    if (space == GBAT_SPMI_OWNER) {
        assert(offset < 0x1000u && (offset & 3u) == 0u);
        unsigned apid = offset / 4u;
        if (m->drop_owner_on_read && m->obs_writes == m->drop_owner_on_read) {
            m->owner[apid] = 2u;
        }
        return m->owner[apid];
    }
    if (space == GBAT_SPMI_WRITER) {
        assert(offset == 8u);
        return m->wr_timeout ? 0u : m->wr_status;
    }
    assert(space == GBAT_SPMI_OBSERVER);
    unsigned apid = offset / 0x20u;
    unsigned reg = offset % 0x20u;
    assert(apid == m->last_obs_apid);
    if (reg == 8u) {
        return m->obs_timeout ? 0u : m->obs_status;
    }
    assert(reg == 0x18u);
    unsigned ppid = (m->mapping[apid] >> 8) & 0xfffu;
    uint8_t val = mock_ppid_regs(m, ppid)[m->last_obs_off];
    if (ppid == GBAT_PPID_PM8550B_BCL && m->last_obs_off == (GBAT_BCL_VBAT_READ + 1u) &&
        m->tear_bcl_hi_once) {
        m->tear_bcl_hi_once = 0u;
        return (uint32_t)(val ^ 0x01u);
    }
    return val;
}

static void mock_spmi_write_obs(void *ctx, unsigned offset, uint32_t value)
{
    struct mock_spmi *m = (struct mock_spmi *)ctx;
    assert(offset < GBAT_SPMI_OBSERVER_SIZE && (offset % 0x20u) == 0u);
    assert((value & ~0xff0u) == 0x08000000u);
    unsigned apid = offset / 0x20u;
    assert((m->owner[apid] & 7u) == GBAT_SPMI_EE_APPS);
    m->last_obs_apid = apid;
    m->last_obs_off = (value >> 4) & 0xffu;
    m->obs_writes++;
    if (m->mutate_map_on_read && m->obs_writes == m->mutate_map_on_read) {
        m->mapping[apid] ^= 1u;
    }
}

static int mock_spmi_map_writer(void *ctx, unsigned apid)
{
    struct mock_spmi *m = (struct mock_spmi *)ctx;
    assert(apid < GBAT_SPMI_MAX_APIDS);
    /* Writer mapping is strictly limited to EE0-owned ADC0. */
    assert((m->owner[apid] & 7u) == GBAT_SPMI_EE_APPS);
    m->map_writer_calls++;
    m->mapped_writer_apid = apid;
    return 1;
}

static void mock_spmi_write_chan(void *ctx, unsigned offset, uint32_t value)
{
    struct mock_spmi *m = (struct mock_spmi *)ctx;
    assert(m->map_writer_calls > 0u);
    assert((m->owner[m->mapped_writer_apid] & 7u) == GBAT_SPMI_EE_APPS);
    if (offset == 0x10u) {
        assert(value < 256u);
        m->last_wr_data = value;
        return;
    }
    assert(offset == 0u && !(value & ~0xff0u));
    unsigned reg = (value >> 4) & 0xffu;
    m->wr_writes++;
    if (m->wr_fail_after && m->wr_writes == m->wr_fail_after) {
        m->wr_timeout = 1u;
        return;
    }
    if (m->wr_timeout || m->wr_status != 1u) return;

    m->adc0[reg] = (uint8_t)m->last_wr_data;
    if (reg == GBAT_ADC5_GEN3_CONV_REQ && (m->last_wr_data & GBAT_ADC5_GEN3_CONV_REQ_BIT)) {
        /* Emulate PMK8550 PBS immediate conversion or EOC clear. */
        if (m->adc0[GBAT_ADC5_GEN3_PERPH_CH] & GBAT_ADC5_GEN3_CHAN_CONV_REQ) {
            unsigned sid = m->adc0[GBAT_ADC5_GEN3_SID] & GBAT_ADC5_GEN3_SID_MASK;
            unsigned ch = m->adc0[GBAT_ADC5_GEN3_CH_SEL_CTL];
            uint16_t code = 0x8000u;
            if (sid == 7u && ch == GBAT_ADC5_CH_VBAT_QBG) code = m->oneshot_vbat_code;
            else if (sid == 1u && ch == GBAT_ADC5_CH_BATT_CON_THERM) code = m->oneshot_ntc_code;
            else if (sid == 7u && ch == GBAT_ADC5_CH_DIE_TEMP) code = m->oneshot_die_code;
            m->adc0[GBAT_ADC5_GEN3_DATA0_BASE] = (uint8_t)(code & 0xffu);
            m->adc0[GBAT_ADC5_GEN3_DATA0_BASE + 1u] = (uint8_t)((code >> 8) & 0xffu);
            m->adc0[GBAT_ADC5_GEN3_STATUS1] = GBAT_ADC5_GEN3_STATUS_EOC;
            m->adc0[GBAT_ADC5_GEN3_EOC_STS] = 0x01u;
        } else {
            m->adc0[GBAT_ADC5_GEN3_EOC_STS] &= (uint8_t)~m->adc0[GBAT_ADC5_GEN3_EOC_CLR];
        }
        m->adc0[GBAT_ADC5_GEN3_CONV_REQ] = 0u;
        m->adc0[GBAT_ADC5_GEN3_HS] = GBAT_ADC5_GEN3_HS_READY;
    }
}

static void mock_spmi_delay_us(void *ctx, unsigned us)
{
    struct mock_spmi *m = (struct mock_spmi *)ctx;
    assert(us > 0u);
    m->delay_calls++;
}

static void reset_mock_spmi(struct mock_spmi *m)
{
    memset(m, 0, sizeof(*m));
    m->version = 0x70010000u;
    m->features = 0x80060380u;
    m->obs_status = 1u;
    m->wr_status = 1u;

    m->mapping[580] = 0x01074700u; /* PPID 0x747 = PM8550B BCL v5 */
    m->mapping[545] = 0x01014700u; /* PPID 0x147 = PM8550  BCL v5 */
    m->mapping[520] = 0x01009000u; /* PPID 0x090 = PMK8550 ADC5-Gen3 SDAM0 */
    m->mapping[521] = 0x01009100u; /* PPID 0x091 = PMK8550 ADC5-Gen3 SDAM1 */
    m->mapping[585] = 0x01074f00u; /* PPID 0x74f = PM8550B QBG */
    m->mapping[586] = 0x01072600u; /* PPID 0x726 = PM8550B SCHG USBIN */
    m->owner[580] = 2u;
    m->owner[545] = 2u;
    m->owner[520] = 2u;
    m->owner[521] = 2u;
    m->owner[585] = 2u;
    m->owner[586] = 2u;

    /* Exact real Ace 5 PM8550B BCL v4.2 (observed live: type=0x9, rev=4.2, p1=0x47, mon=0x80, raw=0x57). */
    m->bcl[GBAT_REG_REV1] = 0x00u;
    m->bcl[GBAT_REG_REV2] = 0x04u;
    m->bcl[GBAT_REG_ANA_MAJOR] = 0x02u;
    m->bcl[GBAT_REG_PERPH_TYPE] = 0x09u;
    m->bcl[GBAT_REG_PERPH_SUBTYPE] = 0x04u;
    m->bcl[GBAT_BCL_PARAM_1] = 0x47u; /* HAS_ADC (bit 0) | HAS_IBAT (bit 2) */
    m->bcl[GBAT_BCL_MONITOR_EN] = GBAT_BCL_MONITOR_EN_BIT;
    m->bcl[GBAT_BCL_VBAT_READ] = 0x57u; /* 87 * 49827 / 1000 = 4334 mV */
    m->bcl[GBAT_BCL_IBAT_READ] = 0xfau; /* -6 * 93753 / 1000 = -562 mA BCL -> +562 mA charging */

    /* PM8550 BCL v5 (0x147) Gen4 example: VPH_PWR = 0x5110 (20752) -> 4039 mV */
    m->bcl1[GBAT_REG_REV1] = 0x00u;
    m->bcl1[GBAT_REG_REV2] = 0x05u;
    m->bcl1[GBAT_REG_ANA_MAJOR] = 0x03u;
    m->bcl1[GBAT_REG_PERPH_TYPE] = 0x15u;
    m->bcl1[GBAT_REG_PERPH_SUBTYPE] = 0x02u;
    m->bcl1[GBAT_BCL_PARAM_1] = GBAT_BCL_PARAM_HAS_ADC;
    m->bcl1[GBAT_BCL_MONITOR_EN] = GBAT_BCL_MONITOR_EN_BIT;
    m->bcl1[GBAT_BCL_VBAT_READ] = 0x10u;
    m->bcl1[GBAT_BCL_VBAT_READ + 1u] = 0x51u;

    /* PMK8550 ADC5-Gen3 SDAM0 (0x090): live-observed stale subboard_temp ch=0x4c, raw=0x1db. */
    m->adc0[GBAT_REG_PERPH_TYPE] = 0x2eu;
    m->adc0[GBAT_REG_PERPH_SUBTYPE] = 0x01u;
    m->adc0[GBAT_ADC5_GEN3_HS] = GBAT_ADC5_GEN3_HS_READY;
    m->adc0[GBAT_ADC5_GEN3_STATUS1] = GBAT_ADC5_GEN3_STATUS_EOC;
    m->adc0[GBAT_ADC5_GEN3_EOC_STS] = 0x01u;
    m->adc0[GBAT_ADC5_GEN3_SID] = 0x07u;
    m->adc0[GBAT_ADC5_GEN3_PERPH_CH] = 0x00u;
    m->adc0[GBAT_ADC5_GEN3_CH_SEL_CTL] = GBAT_ADC5_CH_SUBBOARD_THERM;
    m->adc0[GBAT_ADC5_GEN3_DATA0_BASE] = 0xdbu;
    m->adc0[GBAT_ADC5_GEN3_DATA0_BASE + 1u] = 0x01u;

    /* PMK8550 ADC5-Gen3 SDAM1 (0x091): slot 0, SID=1, CH_SEL=0x8e (pm8550_vph_pwr). */
    m->adc1[GBAT_REG_PERPH_TYPE] = 0x2eu;
    m->adc1[GBAT_REG_PERPH_SUBTYPE] = 0x01u;
    m->adc1[GBAT_ADC5_GEN3_STATUS1] = 0x00u;
    m->adc1[GBAT_ADC5_GEN3_EOC_STS] = 0x01u;
    m->adc1[GBAT_ADC5_GEN3_SID] = 0x01u;
    m->adc1[GBAT_ADC5_GEN3_PERPH_CH] = 0x00u;
    m->adc1[GBAT_ADC5_GEN3_CH_SEL_CTL] = GBAT_ADC5_CH_VPH_PWR;
    m->adc1[GBAT_ADC5_GEN3_DATA0_BASE] = 0x00u;
    m->adc1[GBAT_ADC5_GEN3_DATA0_BASE + 1u] = 0x50u; /* 20480 -> 3986 mV */

    /* High-res one-shot targets: 0x5787 (22407 -> 4361 mV), NTC 6343 (35.0 C), die 9700 (40.0 C). */
    m->oneshot_vbat_code = 0x5787u;
    m->oneshot_ntc_code = 6343u;
    m->oneshot_die_code = 9700u;

    m->usbin[GBAT_REG_INT_RT_STS] = GBAT_USBIN_PLUGIN_BIT;
}

static void test_battery_live_ace5_bcl_v42_and_tsens(void)
{
    struct mock_spmi m;
    struct gbat_spmi_io io = { &m, mock_spmi_read, mock_spmi_write_obs, mock_spmi_delay_us };
    struct gbat_snapshot snap;
    struct gbat_power_source_props props;
    char line[448];

    /* 1. Exact live Ace 5 replay: bcl_own=1, bcl1_own=1, adc_own=1, qbg_own=0, TSENS AOSS=38.5C. */
    reset_mock_spmi(&m);
    m.owner[580] = 0u;
    m.owner[545] = 0u;
    m.owner[520] = 0u;
    gbat_probe_ex(&io, NULL, 0, 1, GBAT_TEMP_INVALID, 385, &snap);
    assert(snap.pmic_writes == 0u && m.wr_writes == 0u && m.map_writer_calls == 0u);
    assert(snap.source == GBAT_SRC_SPMI_LIVE && snap.hw_sample_valid == 1u);
    assert(snap.mv == 4334u && snap.bcl_mv == 4334u && snap.adc_mv == 0u);
    assert(snap.soc_pct == 95u);
    /* Live BCL v4.2 signed 8-bit IBAT: -6 * 93.753 mA -> +562 mA charging! */
    assert(snap.bcl_diag.ibat_valid == 1u && snap.bcl_diag.ibat_raw == 0xfau && snap.ma == 562);
    /* Stale adc_ch=0x4c raw=0x1db safely rejected; TSENS AOSS 38.5C - 6.0C = 32.5C! */
    assert(snap.temp_dc == 325 && snap.temp_source == GBAT_TEMP_SRC_TSENS_EST && snap.temp_estimated == 1u);

    int n = gbat_format_status(&snap, line, sizeof(line));
    assert(n > 0 && (size_t)n < sizeof(line) - 1u);
    assert(strstr(line, "source=spmi-live") != NULL);
    assert(strstr(line, "mv=4334 bcl_mv=4334 adc_mv=0") != NULL);
    assert(strstr(line, "temp_dc=325 temp_src=tsens-est") != NULL);
    assert(strstr(line, "ma=562") != NULL);
    assert(strstr(line, "bcl_type=0x9 bcl_rev=4.2 bcl_p1=0x47 bcl_mon=0x80 bcl_raw=0x57") != NULL);
    assert(strstr(line, "ibat_raw=0xfa") != NULL);
    assert(strstr(line, "adc_ch=0x4c adc_raw=0x1db") != NULL);
    assert(strstr(line, "writes=0") != NULL);

    /* Boot 2 (0x58 -> 4384 mV, 97%) and Boot 3 (0x59 -> 4434 mV, 99%) + discharging IBAT (+12 -> -1125 mA). */
    m.bcl[GBAT_BCL_VBAT_READ] = 0x58u;
    m.bcl[GBAT_BCL_IBAT_READ] = 12u;
    gbat_probe_ex(&io, NULL, 0, 0, GBAT_TEMP_INVALID, 850, &snap);
    assert(snap.mv == 4384u && snap.soc_pct == 97u && snap.ma == -1125);
    /* Hot SoC TSENS (85.0C) clamps battery estimate to 42.0C (below iOS thermal lock). */
    assert(snap.temp_dc == GBAT_TEMP_TSENS_CLAMP_MAX_DC && snap.temp_source == GBAT_TEMP_SRC_TSENS_EST);

    m.bcl[GBAT_BCL_VBAT_READ] = 0x59u;
    m.bcl[GBAT_BCL_IBAT_READ] = 0x7fu; /* sentinel rejected -> falls back to calibrated ma */
    gbat_probe_ex(&io, NULL, 0, 1, GBAT_TEMP_INVALID, 100, &snap);
    assert(snap.mv == 4434u && snap.soc_pct == 99u && snap.bcl_diag.ibat_valid == 0u && snap.ma == GBAT_CAL_MA_VBUS_ON);
    assert(snap.temp_dc == GBAT_TEMP_TSENS_CLAMP_MIN_DC);

    /* Verify IOPMPowerSource properties carry temp_source cleanly. */
    gbat_build_props(&snap, &props);
    assert(strcmp(props.temp_source, "tsens-est") == 0 && props.temperature_cc == 1000);
}

static void test_battery_adc5_luts_and_optin_oneshot(void)
{
    struct mock_spmi m;
    struct gbat_spmi_io io = { &m, mock_spmi_read, mock_spmi_write_obs, mock_spmi_delay_us };
    struct gbat_adc_writer_io wio = { mock_spmi_map_writer, mock_spmi_write_chan };
    struct gbat_snapshot snap;
    char line[448];

    /* 1. Direct LUT unit verification (exact OnePlus SM8650 qcom-vadc-common.c tables). */
    assert(gbat_adc5_decode_ntc100k_dc(8192u) == 250); /* 100k Ohm -> 25.0 C */
    int32_t t35 = gbat_adc5_decode_ntc100k_dc(6343u);  /* 63176 Ohm -> ~35.0 C */
    assert(t35 >= 349 && t35 <= 351);
    assert(gbat_adc5_decode_ntc100k_dc(0u) == GBAT_TEMP_INVALID);
    assert(gbat_adc5_decode_ntc100k_dc(GBAT_ADC7_RATIO_MAX) == GBAT_TEMP_INVALID);
    assert(gbat_adc5_decode_ntc100k_dc(0x1dbu) == GBAT_TEMP_INVALID); /* stale 475 -> 2986 Ohm > 70C */

    int32_t d20 = gbat_adc5_decode_die_temp_dc(9102u); /* 590531 uV -> 20.0 C */
    int32_t d40 = gbat_adc5_decode_die_temp_dc(9700u); /* 629325 uV -> 40.0 C */
    assert(d20 >= 199 && d20 <= 201);
    assert(d40 >= 399 && d40 <= 401);
    assert(gbat_adc5_decode_die_temp_dc(0u) == GBAT_TEMP_INVALID);
    assert(gbat_adc5_decode_die_temp_dc(0x8000u) == GBAT_TEMP_INVALID);

    /* 2. Passive read-only ADC5 batt_con_therm_adc (0x14b) & die_temp (0x703) decode (writes=0). */
    reset_mock_spmi(&m);
    m.owner[580] = 0u;
    m.owner[520] = 0u;
    m.adc0[GBAT_ADC5_GEN3_SID] = 0x01u;
    m.adc0[GBAT_ADC5_GEN3_CH_SEL_CTL] = GBAT_ADC5_CH_BATT_CON_THERM;
    m.adc0[GBAT_ADC5_GEN3_DATA0_BASE] = (uint8_t)(6343u & 0xffu);
    m.adc0[GBAT_ADC5_GEN3_DATA0_BASE + 1u] = (uint8_t)((6343u >> 8) & 0xffu);
    gbat_probe_ex(&io, NULL, 0, 1, GBAT_TEMP_INVALID, 385, &snap);
    assert(snap.pmic_writes == 0u && snap.temp_source == GBAT_TEMP_SRC_ADC5_BATT);
    assert(snap.temp_dc >= 349 && snap.temp_dc <= 351 && snap.temp_estimated == 0u);

    m.adc0[GBAT_ADC5_GEN3_SID] = 0x07u;
    m.adc0[GBAT_ADC5_GEN3_CH_SEL_CTL] = GBAT_ADC5_CH_DIE_TEMP;
    m.adc0[GBAT_ADC5_GEN3_DATA0_BASE] = (uint8_t)(9700u & 0xffu);
    m.adc0[GBAT_ADC5_GEN3_DATA0_BASE + 1u] = (uint8_t)((9700u >> 8) & 0xffu);
    gbat_probe_ex(&io, NULL, 0, 1, GBAT_TEMP_INVALID, 385, &snap);
    assert(snap.pmic_writes == 0u && snap.temp_source == GBAT_TEMP_SRC_ADC5_PMIC);
    assert(snap.temp_dc >= 399 && snap.temp_dc <= 401);

    /* 3. Opt-in one-shot REFUSED with 0 writes when adc0.owned == 0! */
    reset_mock_spmi(&m);
    m.owner[580] = 0u;
    m.owner[520] = 2u; /* ADSP owns ADC0 */
    gbat_probe_ex(&io, &wio, 1, 1, GBAT_TEMP_INVALID, 385, &snap);
    assert(m.map_writer_calls == 0u && m.wr_writes == 0u && snap.pmic_writes == 0u);
    assert(snap.mv == 4334u && snap.bcl_mv == 4334u && snap.adc_mv == 0u);

    /* 4. Opt-in one-shot ENABLED on EE0-owned ADC0: high-res 0.195 mV adc_mv + real NTC batt temp! */
    reset_mock_spmi(&m);
    m.owner[580] = 0u;
    m.owner[520] = 0u;
    gbat_probe_ex(&io, &wio, 1, 1, GBAT_TEMP_INVALID, 385, &snap);
    assert(m.map_writer_calls == 1u && snap.pmic_writes == m.wr_writes && snap.pmic_writes > 0u);
    assert(snap.adc_diag.oneshot_used == 1u && snap.adc_diag.writer_poisoned == 0u);
    assert(snap.bcl_mv == 4334u && snap.adc_mv == 4361u && snap.mv == 4361u);
    assert(snap.temp_source == GBAT_TEMP_SRC_ADC5_BATT && snap.temp_dc >= 349 && snap.temp_dc <= 351);
    int n = gbat_format_status(&snap, line, sizeof(line));
    assert(n > 0 && strstr(line, "mv=4361 bcl_mv=4334 adc_mv=4361") != NULL);
    assert(strstr(line, "temp_src=adc5-batt") != NULL);

    /* 5. One-shot NTC invalid -> cleanly falls back to PM8550B die_temp (0x703). */
    reset_mock_spmi(&m);
    m.owner[580] = 0u;
    m.owner[520] = 0u;
    m.oneshot_ntc_code = 0x8000u; /* invalid NTC */
    gbat_probe_ex(&io, &wio, 1, 1, GBAT_TEMP_INVALID, 385, &snap);
    assert(snap.adc_mv == 4361u && snap.temp_source == GBAT_TEMP_SRC_ADC5_PMIC);
    assert(snap.temp_dc >= 399 && snap.temp_dc <= 401);

    /* 6. Writer timeout mid-oneshot -> poisons writer immediately and preserves BCL live voltage! */
    reset_mock_spmi(&m);
    m.owner[580] = 0u;
    m.owner[520] = 0u;
    m.wr_fail_after = 3u;
    gbat_probe_ex(&io, &wio, 1, 1, GBAT_TEMP_INVALID, 385, &snap);
    assert(snap.adc_diag.writer_poisoned == 1u && m.wr_writes == 3u);
    assert(snap.source == GBAT_SRC_SPMI_LIVE && snap.mv == 4334u && snap.bcl_mv == 4334u && snap.adc_mv == 0u);
    assert(snap.temp_source == GBAT_TEMP_SRC_TSENS_EST && snap.temp_dc == 325);
}

static void test_battery_spmi_ownership_and_legacy_cases(void)
{
    struct mock_spmi m;
    struct gbat_spmi_io io = { &m, mock_spmi_read, mock_spmi_write_obs, mock_spmi_delay_us };
    struct gbat_snapshot snap;
    struct gbat_power_source_props props;
    char line[448];

    /* 1. All PMIC battery peripherals ADSP-owned (owned=0): ZERO observer reads, ZERO writes. */
    reset_mock_spmi(&m);
    gbat_probe(&io, 1, GBAT_TEMP_INVALID, &snap);
    assert(m.obs_writes == 0u && snap.observer_reads == 0u && snap.pmic_writes == 0u);
    assert(snap.spmi_owned == 0u && snap.source == GBAT_SRC_USB_VBUS_CALIBRATED);
    assert(snap.temp_dc == GBAT_TEMP_DEFAULT_DC && snap.temp_source == GBAT_TEMP_SRC_FALLBACK);

    /* 2. Gen4 (rev=5.3) 16-bit BCL + torn hi1!=hi2 retry + BPM backup + PM8550 0x147 fallback. */
    reset_mock_spmi(&m);
    m.owner[580] = 0u;
    m.bcl[GBAT_REG_REV2] = 0x05u;
    m.bcl[GBAT_REG_ANA_MAJOR] = 0x03u;
    m.bcl[GBAT_REG_PERPH_TYPE] = 0x15u;
    m.bcl[GBAT_BCL_VBAT_READ] = 0x4au;
    m.bcl[GBAT_BCL_VBAT_READ + 1u] = 0x53u; /* 0x534a -> 4150 mV */
    m.bcl[GBAT_BCL_IBAT_READ] = 0xc0u;
    m.bcl[GBAT_BCL_IBAT_READ + 1u] = 0xe0u; /* -8000 -> +488 mA charging */
    m.tear_bcl_hi_once = 1u;
    gbat_probe(&io, 1, 310, &snap);
    assert(snap.source == GBAT_SRC_SPMI_LIVE && snap.mv == 4150u && snap.ma == 488 && snap.temp_dc == 310);

    /* Gen4 0x76..0x77 sentinel -> BPM_SYNC_VBAT backup. */
    m.bcl[GBAT_BCL_VBAT_READ] = 0xffu;
    m.bcl[GBAT_BCL_VBAT_READ + 1u] = 0x7fu;
    m.bcl[GBAT_BCL_BPM_SYNC_VBAT] = 0x00u;
    m.bcl[GBAT_BCL_BPM_SYNC_VBAT + 1u] = 0x50u;
    gbat_probe(&io, 0, GBAT_TEMP_INVALID, &snap);
    assert(snap.source == GBAT_SRC_SPMI_LIVE && snap.mv == 3986u);

    /* PM8550B IBAT-only -> falls through to PM8550 BCL (0x147). */
    reset_mock_spmi(&m);
    m.owner[580] = 0u;
    m.owner[545] = 0u;
    m.bcl[GBAT_BCL_PARAM_1] = GBAT_BCL_PARAM_HAS_IBAT;
    gbat_probe(&io, 0, GBAT_TEMP_INVALID, &snap);
    assert(snap.source == GBAT_SRC_SPMI_LIVE && snap.mv == 4039u && snap.bcl_diag.ppid == GBAT_PPID_PM8550_BCL);

    /* SDAM1 (0x091) pm8550_vph_pwr passive read when BCL unowned. */
    reset_mock_spmi(&m);
    m.owner[520] = 0u;
    m.owner[521] = 0u;
    gbat_probe(&io, 0, GBAT_TEMP_INVALID, &snap);
    assert(snap.source == GBAT_SRC_SPMI_LIVE && snap.mv == 3986u && snap.adc_mv == 3986u);

    /* EE0-owned USBIN overrides vbus_hint truthfully. */
    reset_mock_spmi(&m);
    m.owner[586] = 0u;
    m.usbin[GBAT_REG_INT_RT_STS] = 0x00u;
    gbat_probe(&io, 1, GBAT_TEMP_INVALID, &snap);
    assert(snap.vbus_online == 0u);
    m.usbin[GBAT_REG_INT_RT_STS] = GBAT_USBIN_PLUGIN_BIT;
    gbat_probe(&io, 0, GBAT_TEMP_INVALID, &snap);
    assert(snap.vbus_online == 1u);

    /* Mid-probe ownership drop, mapping mutation, bad SPMI version, timeout, NULL IO. */
    reset_mock_spmi(&m); m.owner[580] = 0u; m.drop_owner_on_read = 2u;
    gbat_probe(&io, 1, GBAT_TEMP_INVALID, &snap);
    assert(snap.source == GBAT_SRC_USB_VBUS_CALIBRATED && snap.pmic_writes == 0u);

    reset_mock_spmi(&m); m.owner[580] = 0u; m.mutate_map_on_read = 1u;
    gbat_probe(&io, 1, GBAT_TEMP_INVALID, &snap);
    assert(snap.source == GBAT_SRC_USB_VBUS_CALIBRATED);

    reset_mock_spmi(&m); m.version = 0x50000000u; m.owner[580] = 0u;
    gbat_probe(&io, 1, GBAT_TEMP_INVALID, &snap);
    assert(m.obs_writes == 0u && snap.spmi_err == GBAT_ERR_VERSION);

    reset_mock_spmi(&m); m.owner[580] = 0u; m.obs_timeout = 1u;
    gbat_probe(&io, 1, GBAT_TEMP_INVALID, &snap);
    assert(snap.source == GBAT_SRC_USB_VBUS_CALIBRATED && m.delay_calls >= 1000u);

    gbat_probe(NULL, -1, GBAT_TEMP_INVALID, &snap);
    assert(snap.source == GBAT_SRC_USB_VBUS_CALIBRATED && snap.vbus_online == 1u && snap.pmic_writes == 0u);

    /* IOPMPowerSource property bounds & truncation safety. */
    struct gbat_snapshot extreme;
    gbat_snapshot_reset(&extreme);
    extreme.source = GBAT_SRC_SPMI_LIVE;
    extreme.hw_sample_valid = 1u;
    extreme.vbus_online = 0u;
    extreme.soc_pct = 2u;
    extreme.mv = 3420u;
    extreme.temp_dc = -50;
    gbat_build_props(&extreme, &props);
    assert(props.at_warn_level == 1u && props.at_critical_level == 1u && props.temperature_cc == -500);

    extreme.source = GBAT_SRC_USB_VBUS_CALIBRATED;
    extreme.hw_sample_valid = 0u;
    gbat_build_props(&extreme, &props);
    assert(props.at_warn_level == 0u && props.at_critical_level == 0u);

    char tiny[16];
    assert(gbat_format_status(NULL, tiny, sizeof(tiny)) == -1);
    assert(gbat_format_status(&snap, NULL, sizeof(tiny)) == -1);
    assert(gbat_format_status(&snap, tiny, 0u) == -1);
    assert(gbat_format_status(&snap, tiny, sizeof(tiny)) == 15 && tiny[15] == '\0');
    assert(gbat_format_status(&snap, line, sizeof(line)) > 0);
}

/* ---------------- Mock PSCI & Idle Standby / Retention Probe Tests ---------------- */

struct mock_psci {
    int32_t version;
    int32_t feat_64;
    int32_t feat_32;
    int32_t suspend_rc;
    int32_t probe_rc_param1;
    int32_t probe_rc_param0;
    uint64_t probe_us;
    unsigned smc_calls;
    unsigned suspend_calls;
    unsigned probe_calls;
    uint64_t last_suspend_fn;
    uint64_t last_suspend_param;
    uint32_t last_wake_ms;
    unsigned wfi_calls;
};

static int64_t mock_psci_smc(void *ctx, uint64_t fn, uint64_t a0, uint64_t a1, uint64_t a2)
{
    struct mock_psci *p = (struct mock_psci *)ctx;
    (void)a1; (void)a2;
    p->smc_calls++;
    if (fn == GIP_PSCI_VERSION) return p->version;
    if (fn == GIP_PSCI_FEATURES) {
        if (a0 == GIP_PSCI_CPU_SUSPEND_64) return p->feat_64;
        if (a0 == GIP_PSCI_CPU_SUSPEND_32) return p->feat_32;
        return -1;
    }
    if (fn == GIP_PSCI_CPU_SUSPEND_64 || fn == GIP_PSCI_CPU_SUSPEND_32) {
        p->suspend_calls++;
        p->last_suspend_fn = fn;
        p->last_suspend_param = a0;
        assert((a0 & (1ULL << 30)) == 0ULL);
        assert(a0 != GIP_SM8650_DTS_RAIL_PC_PARAM);
        return p->suspend_rc;
    }
    return -1;
}

static void mock_psci_wfi(void *ctx)
{
    struct mock_psci *p = (struct mock_psci *)ctx;
    p->wfi_calls++;
}

static int64_t mock_timed_suspend(void *ctx, uint32_t func_id, uint32_t power_state,
                                  uint32_t wake_ms, uint64_t *elapsed_us)
{
    struct mock_psci *p = (struct mock_psci *)ctx;
    p->probe_calls++;
    p->last_suspend_fn = func_id;
    p->last_suspend_param = power_state;
    p->last_wake_ms = wake_ms;
    /* Hard safety invariants: bit 30 == 0 (never PowerDown) & wake_ms in [1..10]. */
    assert((power_state & (1u << 30)) == 0u);
    assert(power_state != GIP_SM8650_DTS_RAIL_PC_PARAM);
    assert(wake_ms >= GIP_RET_PROBE_MIN_MS && wake_ms <= GIP_RET_PROBE_MAX_MS);
    if (elapsed_us) *elapsed_us = p->probe_us;
    if (power_state == GIP_PSCI_RETENTION_EXT) return p->probe_rc_param1;
    return p->probe_rc_param0;
}

static void test_display_off_standby_and_prime_gating(void)
{
    struct gip_state s;
    char line[360];

    gip_init(&s, (unsigned)GIP_IDLE_STANDBY_FLOOR);
    assert(s.requested_mode == 1u && s.effective_mode == 1u && gip_should_pause_boost(&s) == 0);
    for (unsigned d = 0u; d < GCF_DOMAIN_COUNT; d++) {
        assert(gip_domain_target_pct(&s, d, 80u) == 80u);
    }

    assert(gip_on_display_state(&s, 0, 1000ULL) == 1);
    assert(gip_on_display_state(&s, 0, 1100ULL) == 0);
    assert(s.display_off == 1u && s.prime_gated == 1u && gip_should_pause_boost(&s) == 1);
    for (unsigned d = 0u; d < GCF_DOMAIN_COUNT; d++) {
        assert(gip_domain_target_pct(&s, d, 80u) == 0u);
    }
    assert(gip_live_screen_off_ms(&s, 2500ULL) == 1500ULL);
    assert(gip_live_prime_gated_ms(&s, 2500ULL) == 1500ULL);

    assert(gip_on_display_state(&s, 1, 5000ULL) == 1);
    assert(s.display_off == 0u && s.prime_gated == 0u && s.screen_off_ms == 4000ULL);

    gip_update_prime_gate(&s, 1, 6000ULL);
    assert(s.prime_gated == 1u && gip_domain_target_pct(&s, GIP_DOMAIN_PRIME, 50u) == 0u);
    assert(gip_domain_target_pct(&s, GIP_DOMAIN_SILVER, 50u) == 50u);
    gip_update_prime_gate(&s, 0, 7200ULL);
    assert(s.prime_gated == 0u && s.prime_gated_ms == 5200ULL);

    gip_init(&s, (unsigned)GIP_IDLE_DISABLED);
    gip_update_prime_gate(&s, 1, 1000ULL);
    assert(s.prime_gated == 0u && gip_domain_target_pct(&s, GIP_DOMAIN_PRIME, 50u) == 50u);

    gip_init(&s, 99u);
    assert(s.requested_mode == 0u && s.effective_mode == 0u);
    assert(gip_format_status(&s, 3000ULL, line, sizeof(line)) > 0);
}

static void test_psci_features_and_idle_ret_probe(void)
{
    struct mock_psci mp;
    struct gip_psci_ops ops = { &mp, mock_psci_smc, mock_psci_wfi };
    struct gip_ret_probe_ops pops = { &mp, mock_timed_suspend };
    struct gip_state s;
    struct gip_ret_probe_result res;
    char line[360];

    /* 1. Ace 5 SM8650 live-verified PSCI 1.1 (features = 0x3). */
    memset(&mp, 0, sizeof(mp));
    mp.version = 0x00010001;
    mp.feat_64 = 0x3;
    mp.feat_32 = -1;
    mp.probe_rc_param1 = 0;
    mp.probe_rc_param0 = 0;
    mp.probe_us = 2014ULL;

    /* Gate checks: core_idle=0 OR debug=0 -> strictly refused with ZERO suspend calls! */
    gip_init(&s, (unsigned)GIP_IDLE_DISABLED);
    assert(gip_probe_psci(&s, &ops) == 1);
    assert(gip_run_retention_probe(&s, 0u, 1, 2u, &pops, &res) == 0);
    assert(res.allowed == 0u && res.reason == (unsigned)GIP_PROBE_ERR_GATE && mp.probe_calls == 0u);

    gip_init(&s, (unsigned)GIP_IDLE_STANDBY_FLOOR);
    assert(gip_probe_psci(&s, &ops) == 1);
    assert(gip_run_retention_probe(&s, 0u, 0, 2u, &pops, &res) == 0);
    assert(res.allowed == 0u && res.reason == (unsigned)GIP_PROBE_ERR_GATE && mp.probe_calls == 0u);

    /* Happy path: debug=1 + core_idle=1 + wake_ms=2 -> PSCI CPU_SUSPEND(0x1) succeeds! */
    assert(gip_run_retention_probe(&s, 3u, 1, 0u, &pops, &res) == 1);
    assert(mp.probe_calls == 1u && mp.last_wake_ms == GIP_RET_PROBE_WAKE_MS);
    assert(mp.last_suspend_fn == GIP_PSCI_CPU_SUSPEND_64 && mp.last_suspend_param == GIP_PSCI_RETENTION_EXT);
    assert(res.allowed == 1u && res.verified == 1u && res.reason == (unsigned)GIP_PROBE_OK);
    assert(res.cpu == 3u && res.ret_rc == 0 && res.ret_us == 2014ULL && res.attempts == 1u);
    assert(s.retention_entries[3] == 1ULL);

    int n = gip_format_probe_result(&res, line, sizeof(line));
    assert(n > 0 && strstr(line, "GIULIA IDLE: ret_probe ok=1 verified=1 reason=ok cpu=3 param=0x1 ret_rc=0 ret_us=2014 wake_ms=2 attempts=1") != NULL);
    n = gip_format_status(&s, 100ULL, line, sizeof(line));
    assert(n > 0 && strstr(line, "probe_ok=1 probe_rc=0 probe_us=2014") != NULL);

    /* Fallback from StateID 0x1 (-2 INVALID_PARAMS) -> standard standby 0x0 (0 SUCCESS). */
    mp.probe_calls = 0u;
    mp.probe_rc_param1 = GIP_PSCI_RET_INVALID_PARAMS;
    mp.probe_rc_param0 = GIP_PSCI_RET_SUCCESS;
    mp.probe_us = 1998ULL;
    assert(gip_run_retention_probe(&s, 2u, 1, 50u, &pops, &res) == 1); /* wake_ms clamped to 10! */
    assert(mp.probe_calls == 2u && mp.last_wake_ms == GIP_RET_PROBE_MAX_MS);
    assert(res.attempts == 2u && res.tested_param == GIP_PSCI_STANDBY_PARAM && res.verified == 1u);
    assert(s.psci.retention_param == GIP_PSCI_STANDBY_PARAM);

    /* Both 0x1 and 0x0 rejected -> verified=0, reason=psci-smc-rejected, retention_errors++. */
    mp.probe_calls = 0u;
    mp.probe_rc_param1 = GIP_PSCI_RET_INVALID_PARAMS;
    mp.probe_rc_param0 = GIP_PSCI_RET_NOT_SUPPORTED;
    s.psci.retention_param = GIP_PSCI_RETENTION_EXT;
    assert(gip_run_retention_probe(&s, 2u, 1, 2u, &pops, &res) == 0);
    assert(res.allowed == 1u && res.verified == 0u && res.reason == (unsigned)GIP_PROBE_ERR_SMC);
    assert(res.ret_rc == GIP_PSCI_RET_NOT_SUPPORTED && s.retention_errors[2] == 1ULL);

    /* Mode 2 direct CPU idle + unsupported PSCI degradation. */
    memset(&mp, 0, sizeof(mp));
    mp.version = 0x00010001;
    mp.feat_64 = 0x3;
    mp.feat_32 = -1;
    gip_init(&s, (unsigned)GIP_IDLE_PSCI_RETENTION);
    assert(gip_probe_psci(&s, &ops) == 1 && s.effective_mode == 2u && s.psci.retention_allowed == 1u);
    assert(gip_enter_cpu_idle(&s, 7u, &ops) == 1 && s.retention_entries[7] == 1ULL);
    mp.suspend_rc = -1;
    assert(gip_enter_cpu_idle(&s, 7u, &ops) == 0 && s.retention_errors[7] == 1ULL && s.wfi_entries[7] == 1ULL);

    mp.feat_64 = -1; mp.feat_32 = -1;
    gip_init(&s, (unsigned)GIP_IDLE_PSCI_RETENTION);
    assert(gip_probe_psci(&s, &ops) == 0 && s.effective_mode == 1u && s.psci.retention_capable == 0u);
    assert(gip_run_retention_probe(&s, 0u, 1, 2u, &pops, &res) == 0);
    assert(res.reason == (unsigned)GIP_PROBE_ERR_UNSUPPORTED && mp.probe_calls == 0u);
}

static void test_tsens_3tier_thermal_stepdown(void)
{
    struct gcf_gov_ctx ctx;
    struct gcf_gov_decision dec;
    gcf_gov_init(&ctx);

    gcf_gov_step(&ctx, 1000ULL, 1000ULL, 0, 749, 1, &dec);
    assert(dec.thermal_level == GCF_THERM_NORMAL && dec.target_pct == 80u);
    gcf_gov_step(&ctx, 1100ULL, 1100ULL, 0, 750, 1, &dec);
    assert(dec.thermal_level == GCF_THERM_WARN && dec.target_pct == 60u);
    gcf_gov_step(&ctx, 1200ULL, 1200ULL, 0, 850, 1, &dec);
    assert(dec.thermal_level == GCF_THERM_CRIT && dec.target_pct == 40u);
    gcf_gov_step(&ctx, 1400ULL, 1400ULL, 0, 920, 1, &dec);
    assert(dec.thermal_level == GCF_THERM_EMERG && dec.target_pct == 25u);
    gcf_gov_step(&ctx, 1500ULL, 1500ULL, 0, 870, 1, &dec);
    assert(dec.thermal_level == GCF_THERM_EMERG);
    gcf_gov_step(&ctx, 1600ULL, 1600ULL, 0, 869, 1, &dec);
    assert(dec.thermal_level == GCF_THERM_CRIT && dec.target_pct == 40u);
    gcf_gov_step(&ctx, 2000ULL, 2000ULL, 0, 680, 1, &dec);
    assert(dec.thermal_level == GCF_THERM_NORMAL && dec.target_pct == 80u);
}

int main(void)
{
    test_battery_live_ace5_bcl_v42_and_tsens();
    test_battery_adc5_luts_and_optin_oneshot();
    test_battery_spmi_ownership_and_legacy_cases();
    test_display_off_standby_and_prime_gating();
    test_psci_features_and_idle_ret_probe();
    test_tsens_3tier_thermal_stepdown();
    puts("SM8650 Wave 8H BCL v4.2 IBAT + ADC5 LUT/oneshot + TSENS temp + idle.ret.probe tests passed");
    return 0;
}
