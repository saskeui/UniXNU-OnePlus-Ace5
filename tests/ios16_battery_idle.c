/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host C11 / ASan / UBSan / -Wshorten-64-to-32 test suite for Wave 4A / 6B:
 *   1. SM8650 SPMI v7 EE0 ownership gating (zero writes / zero unowned reads)
 *   2. PM8550B/PM8550 BCL v5 Gen4 (16-bit 0x76..0x77, 194637 nV/LSB, BPM & IBAT)
 *      & PMK8550 ADC5-Gen3 SDAM0/1 (0x54 CH_SEL, slot 0..7, full_scale 0x70e4)
 *   3. Raw hardware diagnostic readback (bcl_type, bcl_rev, bcl_mon, bcl_raw, vbat_raw_mv, adc_ch, adc_raw)
 *   4. GiuliaBatteryPowerSource IOPMPowerSource property bounds & formatter
 *   5. OLED display-off EPSS floor, Prime CL3 gating & wake restore transitions
 *   6. TSENS v2 3-tier thermal throttling (75/85/92 C) with 5 C hysteresis
 *   7. Read-only PSCI PSCI_FEATURES(CPU_SUSPEND) probe (ret_cap vs ret_ok) & giulia_core_idle=0|1|2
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
    unsigned obs_timeout;
    unsigned obs_writes;
    unsigned last_obs_apid;
    unsigned last_obs_off;
    unsigned drop_owner_on_read;
    unsigned mutate_map_on_read;
    unsigned tear_bcl_hi_once;
    unsigned delay_calls;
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
            m->owner[apid] = 2u; /* ADSP takes ownership mid-probe */
        }
        return m->owner[apid];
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
        return (uint32_t)(val ^ 0x01u); /* force hi1 != hi2 retry */
    }
    return val;
}

static void mock_spmi_write_obs(void *ctx, unsigned offset, uint32_t value)
{
    struct mock_spmi *m = (struct mock_spmi *)ctx;
    assert(offset < GBAT_SPMI_OBSERVER_SIZE && (offset % 0x20u) == 0u);
    /* Strictly EXT_READL (opcode 0x08 << 24), 1 byte, offset in [11:4]. */
    assert((value & ~0xff0u) == 0x08000000u);
    unsigned apid = offset / 0x20u;
    /* Hard safety invariant: NEVER issue observer transaction on unowned APID! */
    assert((m->owner[apid] & 7u) == GBAT_SPMI_EE_APPS);
    m->last_obs_apid = apid;
    m->last_obs_off = (value >> 4) & 0xffu;
    m->obs_writes++;
    if (m->mutate_map_on_read && m->obs_writes == m->mutate_map_on_read) {
        m->mapping[apid] ^= 1u;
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
    m->features = 0x80060380u; /* 896 channels (verified on Ace 5) */
    m->obs_status = 1u;

    /* Place Ace 5 peripherals in primary bus table; default ADSP-owned (EE=2). */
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

    /* Realistic SM8650 PM8550B BCL v5 Gen4 (rev2=5, ana=3, type=0x15, HAS_ADC|HAS_IBAT).
     * VBAT = 0x534a (21322) -> 21322 * 194637 / 1000000 = 4150 mV.
     * IBAT = -8000 (0xe0c0) -> -8000 * 61037 / 1000000 = -488 mA BCL -> +488 mA charging. */
    m->bcl[GBAT_REG_REV1] = 0x00u;
    m->bcl[GBAT_REG_REV2] = 0x05u;
    m->bcl[GBAT_REG_ANA_MAJOR] = 0x03u;
    m->bcl[GBAT_REG_PERPH_TYPE] = 0x15u; /* intentionally != 0x1b to prove no false filter */
    m->bcl[GBAT_REG_PERPH_SUBTYPE] = 0x04u;
    m->bcl[GBAT_BCL_PARAM_1] = GBAT_BCL_PARAM_HAS_ADC | GBAT_BCL_PARAM_HAS_IBAT;
    m->bcl[GBAT_BCL_MONITOR_EN] = GBAT_BCL_MONITOR_EN_BIT;
    m->bcl[GBAT_BCL_VBAT_READ] = 0x4au;
    m->bcl[GBAT_BCL_VBAT_READ + 1u] = 0x53u;
    m->bcl[GBAT_BCL_IBAT_READ] = 0xc0u;
    m->bcl[GBAT_BCL_IBAT_READ + 1u] = 0xe0u;

    /* PM8550 BCL v5 (0x147): VPH_PWR = 0x5110 (20752) -> 4039 mV */
    m->bcl1[GBAT_REG_REV1] = 0x00u;
    m->bcl1[GBAT_REG_REV2] = 0x05u;
    m->bcl1[GBAT_REG_ANA_MAJOR] = 0x03u;
    m->bcl1[GBAT_REG_PERPH_TYPE] = 0x15u;
    m->bcl1[GBAT_REG_PERPH_SUBTYPE] = 0x02u;
    m->bcl1[GBAT_BCL_PARAM_1] = GBAT_BCL_PARAM_HAS_ADC;
    m->bcl1[GBAT_BCL_MONITOR_EN] = GBAT_BCL_MONITOR_EN_BIT;
    m->bcl1[GBAT_BCL_VBAT_READ] = 0x10u;
    m->bcl1[GBAT_BCL_VBAT_READ + 1u] = 0x51u;

    /* PMK8550 ADC5-Gen3 SDAM0 (0x090): slot 2, SID=7, CH_SEL=0x8f (pm8550b_vbat_sns_qbg).
     * 0x534a (21322) -> 21322 * 1875 * 3 / 28900 = 4150 mV! */
    m->adc0[GBAT_REG_PERPH_TYPE] = 0x2eu;
    m->adc0[GBAT_REG_PERPH_SUBTYPE] = 0x01u;
    m->adc0[GBAT_ADC5_GEN3_STATUS1] = GBAT_ADC5_GEN3_STATUS_EOC;
    m->adc0[GBAT_ADC5_GEN3_EOC_STS] = (1u << 2);
    m->adc0[GBAT_ADC5_GEN3_SID] = 0x27u;       /* lower nibble = SID 7 */
    m->adc0[GBAT_ADC5_GEN3_PERPH_CH] = 0x82u;  /* CONV_REQ | slot 2 */
    m->adc0[GBAT_ADC5_GEN3_CH_SEL_CTL] = GBAT_ADC5_CH_VBAT_QBG;
    m->adc0[GBAT_ADC5_GEN3_DATA0_BASE + 4u] = 0x4au;
    m->adc0[GBAT_ADC5_GEN3_DATA0_BASE + 5u] = 0x53u;

    /* PMK8550 ADC5-Gen3 SDAM1 (0x091): slot 0, SID=1, CH_SEL=0x8e (pm8550_vph_pwr).
     * 0x5000 (20480) -> 20480 * 1875 * 3 / 28900 = 3986 mV! */
    m->adc1[GBAT_REG_PERPH_TYPE] = 0x2eu;
    m->adc1[GBAT_REG_PERPH_SUBTYPE] = 0x01u;
    m->adc1[GBAT_ADC5_GEN3_STATUS1] = 0x00u;
    m->adc1[GBAT_ADC5_GEN3_EOC_STS] = 0x01u;   /* EOC via EOC_STS bit 0 */
    m->adc1[GBAT_ADC5_GEN3_SID] = 0x01u;
    m->adc1[GBAT_ADC5_GEN3_PERPH_CH] = 0x00u;
    m->adc1[GBAT_ADC5_GEN3_CH_SEL_CTL] = GBAT_ADC5_CH_VPH_PWR;
    m->adc1[GBAT_ADC5_GEN3_DATA0_BASE] = 0x00u;
    m->adc1[GBAT_ADC5_GEN3_DATA0_BASE + 1u] = 0x50u;

    m->usbin[GBAT_REG_INT_RT_STS] = GBAT_USBIN_PLUGIN_BIT;
}

static void test_battery_spmi_ownership_and_live_decode(void)
{
    struct mock_spmi m;
    struct gbat_spmi_io io = { &m, mock_spmi_read, mock_spmi_write_obs, mock_spmi_delay_us };
    struct gbat_snapshot snap;
    struct gbat_power_source_props props;
    char line[384];

    /* 1. All PMIC battery peripherals ADSP-owned (owned=0): ZERO observer reads, ZERO writes. */
    reset_mock_spmi(&m);
    gbat_probe(&io, 1, -32768, &snap);
    assert(m.obs_writes == 0u);
    assert(snap.observer_reads == 0u);
    assert(snap.pmic_writes == 0u);
    assert(snap.spmi_owned == 0u);
    assert(snap.bcl.present == 1u && snap.bcl.owned == 0u && snap.bcl.owner_ee == 2u);
    assert(snap.bcl1.present == 1u && snap.bcl1.owned == 0u);
    assert(snap.adc0.present == 1u && snap.adc0.owned == 0u);
    assert(snap.qbg.present == 1u && snap.qbg.owned == 0u);
    assert(snap.source == GBAT_SRC_USB_VBUS_CALIBRATED);
    assert(snap.hw_sample_valid == 0u);
    assert(snap.vbus_online == 1u && snap.is_charging == 1u);
    assert(snap.soc_pct == GBAT_CAL_SOC_PCT && snap.mv == GBAT_CAL_MV_VBUS_ON);
    assert(snap.temp_dc == GBAT_TEMP_DEFAULT_DC && snap.temp_estimated == 1u);

    gbat_build_props(&snap, &props);
    assert(props.battery_installed == 1u);
    assert(props.external_connected == 1u && props.external_charge_capable == 1u);
    assert(props.is_charging == 1u && props.fully_charged == 0u);
    assert(props.at_warn_level == 0u && props.at_critical_level == 0u);
    assert(props.max_capacity == GBAT_DESIGN_CAPACITY_MAH);
    assert(props.current_capacity == (GBAT_DESIGN_CAPACITY_MAH * 85u + 50u) / 100u);
    assert(props.temperature_cc == 2500);
    assert(props.time_remaining == -1);
    assert(props.fallback_active == 1u && props.hw_sample_valid == 0u);
    assert(strcmp(props.telemetry_source, "usb-vbus-calibrated") == 0);

    int n = gbat_format_status(&snap, line, sizeof(line));
    assert(n > 0 && (size_t)n < sizeof(line) - 1u);
    assert(strstr(line, "source=usb-vbus-calibrated") != NULL);
    assert(strstr(line, "spmi_owned=0") != NULL);
    assert(strstr(line, "vbus_online=1") != NULL);
    assert(strstr(line, "soc_pct=85") != NULL);
    assert(strstr(line, "mv=4150") != NULL);
    assert(strstr(line, "temp_dc=250") != NULL);
    assert(strstr(line, "bcl_type=0x0") != NULL);
    assert(strstr(line, "bcl_raw=0x0") != NULL);
    assert(strstr(line, "vbat_raw_mv=0") != NULL);
    assert(strstr(line, "writes=0") != NULL);

    /* Unplugged fallback (vbus_hint = 0): ExternalConnected=0, IsCharging=0, still healthy. */
    reset_mock_spmi(&m);
    gbat_probe(&io, 0, 295, &snap);
    assert(m.obs_writes == 0u && snap.pmic_writes == 0u);
    assert(snap.vbus_online == 0u && snap.is_charging == 0u && snap.mv == GBAT_CAL_MV_VBUS_OFF);
    assert(snap.temp_dc == 295 && snap.temp_estimated == 1u);
    gbat_build_props(&snap, &props);
    assert(props.external_connected == 0u && props.is_charging == 0u && props.temperature_cc == 2950);

    /* 2. PM8550B BCL v5 Gen4 (0x747) EE0-owned (matching live Ace 5 bcl_own=1 adc_own=1!).
     *    Also test torn 16-bit hi1!=hi2 retry and signed IBAT charging current. */
    reset_mock_spmi(&m);
    m.owner[580] = 0u; /* EE0 owns PM8550B BCL */
    m.owner[520] = 0u; /* EE0 owns PMK8550 ADC0 */
    m.tear_bcl_hi_once = 1u;
    gbat_probe(&io, 1, 310, &snap);
    assert(m.obs_writes > 0u && snap.pmic_writes == 0u);
    assert(snap.spmi_owned == 1u && snap.bcl.owned == 1u && snap.adc0.owned == 1u);
    assert(snap.source == GBAT_SRC_SPMI_LIVE && snap.hw_sample_valid == 1u);
    assert(snap.mv == 4150u);
    assert(snap.soc_pct == gbat_soc_from_mv(4150u));
    assert(snap.bcl_diag.type == 0x15u && snap.bcl_diag.rev_major == 5u && snap.bcl_diag.ana_major == 3u);
    assert(snap.bcl_diag.vbat_raw == 0x534au && snap.bcl_diag.vbat_raw_mv == 4150u);
    assert(snap.bcl_diag.ibat_valid == 1u && snap.ma == 488);
    assert(snap.adc_diag.ch_sel == GBAT_ADC5_CH_VBAT_QBG && snap.adc_diag.raw == 0x534au);
    assert(snap.temp_dc == 310 && snap.temp_estimated == 0u);

    gbat_build_props(&snap, &props);
    assert(props.hw_sample_valid == 1u && props.fallback_active == 0u);
    assert(strcmp(props.telemetry_source, "spmi-live") == 0);
    n = gbat_format_status(&snap, line, sizeof(line));
    assert(n > 0 && (size_t)n < sizeof(line) - 1u);
    assert(strstr(line, "source=spmi-live") != NULL && strstr(line, "spmi_owned=1") != NULL);
    assert(strstr(line, "bcl_type=0x15") != NULL && strstr(line, "bcl_rev=5.3") != NULL);
    assert(strstr(line, "bcl_raw=0x534a") != NULL && strstr(line, "vbat_raw_mv=4150") != NULL);
    assert(strstr(line, "adc_ch=0x8f") != NULL && strstr(line, "adc_raw=0x534a") != NULL);
    assert(strstr(line, "writes=0") != NULL);

    /* 2b. PM8550B BCL v5 Gen4 discharging IBAT (+10000 raw -> -610 mA IOPMPowerSource). */
    reset_mock_spmi(&m);
    m.owner[580] = 0u;
    m.bcl[GBAT_BCL_IBAT_READ] = 0x10u;
    m.bcl[GBAT_BCL_IBAT_READ + 1u] = 0x27u; /* +10000 = 0x2710 */
    gbat_probe(&io, 0, -32768, &snap);
    assert(snap.source == GBAT_SRC_SPMI_LIVE && snap.bcl_diag.ibat_valid == 1u && snap.ma == -610);

    /* 2c. PM8550B BCL 0x76..0x77 returns 0x7fff (no reading), BPM_SYNC_VBAT 0xa4..0xa5 has valid VBAT. */
    reset_mock_spmi(&m);
    m.owner[580] = 0u;
    m.bcl[GBAT_BCL_VBAT_READ] = 0xffu;
    m.bcl[GBAT_BCL_VBAT_READ + 1u] = 0x7fu; /* 0x7fff sentinel */
    m.bcl[GBAT_BCL_BPM_SYNC_VBAT] = 0x00u;
    m.bcl[GBAT_BCL_BPM_SYNC_VBAT + 1u] = 0x50u; /* 20480 -> 3986 mV */
    gbat_probe(&io, 0, -32768, &snap);
    assert(snap.source == GBAT_SRC_SPMI_LIVE && snap.mv == 3986u && snap.bcl_diag.vbat_raw == 0x5000u);

    /* 2d. Legacy PMIC5 Gen3 BCL (rev2=3, 8-bit 0x76 = 82 -> 4085 mV; 127 sentinel rejected). */
    reset_mock_spmi(&m);
    m.owner[580] = 0u;
    m.bcl[GBAT_REG_REV2] = 0x03u;
    m.bcl[GBAT_BCL_VBAT_READ] = 82u; /* 82 * 49827 / 1000 = 4085 mV */
    gbat_probe(&io, 0, -32768, &snap);
    assert(snap.source == GBAT_SRC_SPMI_LIVE && snap.mv == 4085u);
    m.bcl[GBAT_BCL_VBAT_READ] = GBAT_BCL_VBAT_NO_READING_8;
    gbat_probe(&io, 0, -32768, &snap);
    assert(snap.source == GBAT_SRC_USB_VBUS_CALIBRATED && snap.bcl_diag.vbat_raw == 127u && snap.bcl_diag.vbat_raw_mv == 0u);

    /* 2e. PM8550B BCL (0x747) IBAT-only (HAS_ADC=0) -> falls through cleanly to PM8550 BCL (0x147)! */
    reset_mock_spmi(&m);
    m.owner[580] = 0u;
    m.owner[545] = 0u; /* EE0 owns PM8550 BCL */
    m.bcl[GBAT_BCL_PARAM_1] = GBAT_BCL_PARAM_HAS_IBAT; /* no VBAT ADC bit */
    gbat_probe(&io, 0, -32768, &snap);
    assert(snap.source == GBAT_SRC_SPMI_LIVE && snap.mv == 4039u && snap.bcl_diag.ppid == GBAT_PPID_PM8550_BCL);
    assert(snap.bcl1.owned == 1u);

    /* 3. BCL unowned, PMK8550 ADC5-Gen3 SDAM0 (0x090) EE0-owned (slot 2, 0x54=0x8f, full_scale 0x70e4). */
    reset_mock_spmi(&m);
    m.owner[520] = 0u; /* EE0 owns ADC0 */
    gbat_probe(&io, 0, -32768, &snap);
    assert(snap.spmi_owned == 1u && snap.adc0.owned == 1u && snap.bcl.owned == 0u);
    assert(snap.source == GBAT_SRC_SPMI_LIVE && snap.hw_sample_valid == 1u);
    assert(snap.mv == 4150u && snap.vbus_online == 0u && snap.is_charging == 0u);
    assert(snap.adc_diag.slot == 2u && snap.adc_diag.sid == 7u && snap.adc_diag.ch_sel == GBAT_ADC5_CH_VBAT_QBG);
    assert(snap.pmic_writes == 0u);

    /* 3b. SDAM0 holds non-battery thermistor channel (0x44), SDAM1 holds pm8550_vph_pwr (SID 1, 0x8e). */
    reset_mock_spmi(&m);
    m.owner[520] = 0u;
    m.owner[521] = 0u;
    m.adc0[GBAT_ADC5_GEN3_CH_SEL_CTL] = 0x44u; /* xo_therm -> rejected */
    gbat_probe(&io, 0, -32768, &snap);
    assert(snap.source == GBAT_SRC_SPMI_LIVE && snap.mv == 3986u && snap.adc_diag.ppid == GBAT_PPID_PMK8550_ADC1);

    /* 3c. Diagnostic readback preserved when BOTH owned BCL & ADC have no valid VBAT. */
    reset_mock_spmi(&m);
    m.owner[580] = 0u;
    m.owner[520] = 0u;
    m.bcl[GBAT_BCL_VBAT_READ] = 0xffu;
    m.bcl[GBAT_BCL_VBAT_READ + 1u] = 0x7fu; /* 0x7fff no-reading */
    m.adc0[GBAT_ADC5_GEN3_CH_SEL_CTL] = 0x44u; /* non-battery channel */
    gbat_probe(&io, 1, -32768, &snap);
    assert(snap.source == GBAT_SRC_USB_VBUS_CALIBRATED && snap.hw_sample_valid == 0u);
    assert(snap.bcl_diag.type == 0x15u && snap.bcl_diag.vbat_raw == 0x7fffu && snap.bcl_diag.vbat_raw_mv == 0u);
    assert(snap.adc_diag.ch_sel == 0x44u && snap.adc_diag.raw == 0x534au);
    n = gbat_format_status(&snap, line, sizeof(line));
    assert(n > 0 && strstr(line, "bcl_type=0x15") != NULL && strstr(line, "bcl_raw=0x7fff") != NULL);
    assert(strstr(line, "vbat_raw_mv=0") != NULL && strstr(line, "adc_ch=0x44") != NULL);

    /* 4. EE0-owned USBIN overrides vbus_hint truthfully. */
    reset_mock_spmi(&m);
    m.owner[586] = 0u;
    m.usbin[GBAT_REG_INT_RT_STS] = 0x00u; /* unplugged in HW */
    gbat_probe(&io, 1, -32768, &snap);
    assert(snap.vbus_online == 0u && snap.source == GBAT_SRC_USB_VBUS_CALIBRATED);
    m.usbin[GBAT_REG_INT_RT_STS] = GBAT_USBIN_PLUGIN_BIT;
    gbat_probe(&io, 0, -32768, &snap);
    assert(snap.vbus_online == 1u);

    /* 5. Mid-probe ownership drop, mapping mutation, bad SPMI version, bogus ADC data,
     *    bus timeout, and NULL IO all degrade cleanly without spoofing live readings. */
    reset_mock_spmi(&m);
    m.owner[580] = 0u;
    m.drop_owner_on_read = 2u;
    gbat_probe(&io, 1, -32768, &snap);
    assert(snap.source == GBAT_SRC_USB_VBUS_CALIBRATED && snap.hw_sample_valid == 0u && snap.pmic_writes == 0u);

    reset_mock_spmi(&m);
    m.owner[580] = 0u;
    m.mutate_map_on_read = 1u;
    gbat_probe(&io, 1, -32768, &snap);
    assert(snap.source == GBAT_SRC_USB_VBUS_CALIBRATED && snap.hw_sample_valid == 0u);

    reset_mock_spmi(&m);
    m.version = 0x50000000u;
    m.owner[580] = 0u;
    gbat_probe(&io, 1, -32768, &snap);
    assert(m.obs_writes == 0u && snap.spmi_err == GBAT_ERR_VERSION);
    assert(snap.source == GBAT_SRC_USB_VBUS_CALIBRATED);

    reset_mock_spmi(&m);
    m.owner[520] = 0u;
    m.adc0[GBAT_ADC5_GEN3_DATA0_BASE + 4u] = 0x00u;
    m.adc0[GBAT_ADC5_GEN3_DATA0_BASE + 5u] = 0x80u; /* 0x8000 invalid */
    gbat_probe(&io, 1, -32768, &snap);
    assert(snap.source == GBAT_SRC_USB_VBUS_CALIBRATED && snap.hw_sample_valid == 0u);

    reset_mock_spmi(&m);
    m.owner[580] = 0u;
    m.obs_timeout = 1u;
    gbat_probe(&io, 1, -32768, &snap);
    assert(snap.source == GBAT_SRC_USB_VBUS_CALIBRATED && m.delay_calls >= 1000u);

    gbat_probe(NULL, -1, -32768, &snap);
    assert(snap.source == GBAT_SRC_USB_VBUS_CALIBRATED && snap.vbus_online == 1u && snap.pmic_writes == 0u);

    /* 6. IOPMPowerSource property clamping, warn/crit rules, and truncation safety. */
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

    /* Same low SOC while on fallback must NEVER assert critical shutdown. */
    extreme.source = GBAT_SRC_USB_VBUS_CALIBRATED;
    extreme.hw_sample_valid = 0u;
    gbat_build_props(&extreme, &props);
    assert(props.at_warn_level == 0u && props.at_critical_level == 0u);

    /* Out-of-bounds sanitization */
    extreme.soc_pct = 0u;
    extreme.mv = 100u;
    extreme.temp_dc = 9999;
    gbat_build_props(&extreme, &props);
    assert(props.soc_pct == 1u && props.current_capacity >= 1u);
    assert(props.voltage_mv == GBAT_VOLTAGE_MIN_MV && props.temperature_cc == GBAT_TEMP_DEFAULT_DC * 10);

    /* Full charge clears is_charging */
    extreme.source = GBAT_SRC_SPMI_LIVE;
    extreme.hw_sample_valid = 1u;
    extreme.vbus_online = 1u;
    extreme.soc_pct = 100u;
    extreme.fully_charged = 1u;
    extreme.is_charging = 1u;
    extreme.mv = 4450u;
    gbat_build_props(&extreme, &props);
    assert(props.fully_charged == 1u && props.is_charging == 0u && props.current_capacity == GBAT_DESIGN_CAPACITY_MAH);

    /* Truncation & NULL safety on formatter */
    char tiny[16];
    assert(gbat_format_status(NULL, tiny, sizeof(tiny)) == -1);
    assert(gbat_format_status(&snap, NULL, sizeof(tiny)) == -1);
    assert(gbat_format_status(&snap, tiny, 0u) == -1);
    int trunc_n = gbat_format_status(&snap, tiny, sizeof(tiny));
    assert(trunc_n == 15 && tiny[15] == '\0');
}

/* ---------------- Mock PSCI & Idle Standby / Thermal Tests ---------------- */

struct mock_psci {
    int32_t version;
    int32_t feat_64;
    int32_t feat_32;
    int32_t suspend_rc;
    unsigned smc_calls;
    unsigned suspend_calls;
    uint64_t last_suspend_fn;
    uint64_t last_suspend_param;
    unsigned wfi_calls;
};

static int64_t mock_psci_smc(void *ctx, uint64_t fn, uint64_t a0, uint64_t a1, uint64_t a2)
{
    struct mock_psci *p = (struct mock_psci *)ctx;
    (void)a1;
    (void)a2;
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
        /* Hard safety invariant: NEVER pass PowerDown bit 30 (0x40000004) blindly! */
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

static void test_display_off_standby_and_prime_gating(void)
{
    struct gip_state s;
    char line[320];

    /* 1. Mode 1 (standby floor + Prime CL3 gating): verify screen-off drops all 4 domains. */
    gip_init(&s, (unsigned)GIP_IDLE_STANDBY_FLOOR);
    assert(s.requested_mode == 1u && s.effective_mode == 1u);
    assert(gip_should_pause_boost(&s) == 0);
    for (unsigned d = 0u; d < GCF_DOMAIN_COUNT; d++) {
        assert(gip_domain_target_pct(&s, d, 80u) == 80u);
    }

    /* Display turns OFF at t=1000 ms -> immediate floor on all 4 domains + boost paused. */
    assert(gip_on_display_state(&s, 0, 1000ULL) == 1);
    assert(gip_on_display_state(&s, 0, 1100ULL) == 0); /* duplicate is idempotent */
    assert(s.display_off == 1u && s.prime_gated == 1u && gip_should_pause_boost(&s) == 1);
    assert(s.screen_off_entries == 1ULL && s.floor_transitions == 1ULL);
    for (unsigned d = 0u; d < GCF_DOMAIN_COUNT; d++) {
        assert(gip_domain_target_pct(&s, d, 80u) == 0u);
    }
    assert(gip_live_screen_off_ms(&s, 2500ULL) == 1500ULL);
    assert(gip_live_prime_gated_ms(&s, 2500ULL) == 1500ULL);

    /* Display turns ON at t=5000 ms -> restores all 4 domains, records 4000 ms standby. */
    assert(gip_on_display_state(&s, 1, 5000ULL) == 1);
    assert(s.display_off == 0u && s.prime_gated == 0u && gip_should_pause_boost(&s) == 0);
    assert(s.screen_off_exits == 1ULL && s.floor_transitions == 2ULL);
    assert(s.screen_off_ms == 4000ULL && s.prime_gated_ms == 4000ULL);
    for (unsigned d = 0u; d < GCF_DOMAIN_COUNT; d++) {
        assert(gip_domain_target_pct(&s, d, 80u) == 80u);
    }

    /* Screen-on IDLE in mode 1: Silver/Gold stay 50%, Prime CL3 (domain 2) gated to 0% floor! */
    gip_update_prime_gate(&s, 1, 6000ULL);
    assert(s.prime_gated == 1u);
    assert(gip_domain_target_pct(&s, GIP_DOMAIN_SILVER, 50u) == 50u);
    assert(gip_domain_target_pct(&s, GIP_DOMAIN_GOLDH, 50u) == 50u);
    assert(gip_domain_target_pct(&s, GIP_DOMAIN_GOLDL, 50u) == 50u);
    assert(gip_domain_target_pct(&s, GIP_DOMAIN_PRIME, 50u) == 0u);

    /* Touch wake -> Prime immediately un-gated, 1200 ms added to prime_gated_ms. */
    gip_update_prime_gate(&s, 0, 7200ULL);
    assert(s.prime_gated == 0u && s.prime_gated_ms == 5200ULL);
    assert(gip_domain_target_pct(&s, GIP_DOMAIN_PRIME, 80u) == 80u);

    /* 2. Mode 0 (default): screen-on IDLE keeps Prime at 50%, screen-off still floors all 4. */
    gip_init(&s, (unsigned)GIP_IDLE_DISABLED);
    gip_update_prime_gate(&s, 1, 1000ULL);
    assert(s.prime_gated == 0u && gip_domain_target_pct(&s, GIP_DOMAIN_PRIME, 50u) == 50u);
    assert(gip_on_display_state(&s, 0, 2000ULL) == 1);
    assert(gip_domain_target_pct(&s, GIP_DOMAIN_PRIME, 80u) == 0u);

    /* Invalid mode clamps safely to 0 */
    gip_init(&s, 99u);
    assert(s.requested_mode == 0u && s.effective_mode == 0u);

    int n = gip_format_status(&s, 3000ULL, line, sizeof(line));
    assert(n > 0);
    assert(strstr(line, "GIULIA IDLE:") != NULL);
    assert(strstr(line, "screen_off_ms=") != NULL);
    assert(strstr(line, "prime_gated_ms=") != NULL);
    assert(strstr(line, "wfi=") != NULL && strstr(line, "ret=") != NULL);
}

static void test_psci_features_probe_and_idle_modes(void)
{
    struct mock_psci mp;
    struct gip_psci_ops ops = { &mp, mock_psci_smc, mock_psci_wfi };
    struct gip_state s;
    char line[320];

    /* 1. Ace 5 SM8650 live-verified PSCI 1.1: Extended StateID + OS-initiated (features = 0x3). */
    memset(&mp, 0, sizeof(mp));
    mp.version = 0x00010001;
    mp.feat_64 = 0x3;
    mp.feat_32 = -1;
    mp.suspend_rc = 0;

    /* Mode 0: HW reports ret_cap=1, policy keeps ret_ok=0 (WFI only). */
    gip_init(&s, (unsigned)GIP_IDLE_DISABLED);
    assert(gip_probe_psci(&s, &ops) == 1);
    assert(mp.suspend_calls == 0u);
    assert(s.psci.version_major == 1u && s.psci.version_minor == 1u);
    assert(s.psci.suspend_supported == 1u && s.psci.suspend_func_id == GIP_PSCI_CPU_SUSPEND_64);
    assert(s.psci.ext_state_id == 1u && s.psci.os_initiated == 1u);
    assert(s.psci.retention_capable == 1u && s.psci.retention_allowed == 0u);
    int n = gip_format_status(&s, 100ULL, line, sizeof(line));
    assert(n > 0 && strstr(line, "psci=1.1 suspend=1 ext=1 os_init=1 ret_cap=1 ret_ok=0 ret_param=0x1") != NULL);
    assert(gip_enter_cpu_idle(&s, 0u, &ops) == 0);
    assert(mp.suspend_calls == 0u && mp.wfi_calls == 1u && s.wfi_entries[0] == 1ULL);

    /* Mode 2 (giulia_core_idle=2): ret_cap=1 & ret_ok=1, calls retention StateType=0. */
    memset(&mp, 0, sizeof(mp));
    mp.version = 0x00010001;
    mp.feat_64 = 0x3;
    mp.feat_32 = -1;
    mp.suspend_rc = 0;
    gip_init(&s, (unsigned)GIP_IDLE_PSCI_RETENTION);
    assert(s.effective_mode == (unsigned)GIP_IDLE_STANDBY_FLOOR); /* before probe! */
    assert(gip_probe_psci(&s, &ops) == 1);
    assert(s.effective_mode == (unsigned)GIP_IDLE_PSCI_RETENTION);
    assert(s.psci.retention_capable == 1u && s.psci.retention_allowed == 1u);
    n = gip_format_status(&s, 100ULL, line, sizeof(line));
    assert(n > 0 && strstr(line, "mode=2 eff=2 psci=1.1 suspend=1 ext=1 os_init=1 ret_cap=1 ret_ok=1 ret_param=0x1") != NULL);
    assert(gip_enter_cpu_idle(&s, 7u, &ops) == 1);
    assert(mp.suspend_calls == 1u && mp.last_suspend_fn == GIP_PSCI_CPU_SUSPEND_64);
    assert(mp.last_suspend_param == GIP_PSCI_RETENTION_EXT);
    assert(s.retention_entries[7] == 1ULL && gip_total_retention(&s) == 1ULL);

    /* If PSCI CPU_SUSPEND returns error -> falls back to WFI cleanly. */
    mp.suspend_rc = -1;
    assert(gip_enter_cpu_idle(&s, 7u, &ops) == 0);
    assert(s.retention_errors[7] == 1ULL && s.wfi_entries[7] == 1ULL && mp.wfi_calls == 1u);
    assert(gip_enter_cpu_idle(&s, GIP_MAX_CPUS, &ops) == -1); /* out-of-range CPU */

    /* 2. Fallback to 32-bit CPU_SUSPEND when 64-bit returns NOT_SUPPORTED. */
    memset(&mp, 0, sizeof(mp));
    mp.version = 0x00010000;
    mp.feat_64 = -1;
    mp.feat_32 = 0x0;
    gip_init(&s, (unsigned)GIP_IDLE_PSCI_RETENTION);
    assert(gip_probe_psci(&s, &ops) == 1);
    assert(s.psci.suspend_func_id == GIP_PSCI_CPU_SUSPEND_32);
    assert(s.psci.ext_state_id == 0u && s.psci.os_initiated == 0u);
    assert(s.psci.retention_capable == 1u && s.psci.retention_allowed == 1u);

    /* 3. Unsupported PSCI (< 1.0 or both CPU_SUSPEND unsupported) -> mode 2 degrades to mode 1. */
    memset(&mp, 0, sizeof(mp));
    mp.version = 0x00010000;
    mp.feat_64 = -1;
    mp.feat_32 = -1;
    gip_init(&s, (unsigned)GIP_IDLE_PSCI_RETENTION);
    assert(gip_probe_psci(&s, &ops) == 0);
    assert(s.psci.suspend_supported == 0u && s.psci.retention_capable == 0u && s.psci.retention_allowed == 0u);
    assert(s.effective_mode == (unsigned)GIP_IDLE_STANDBY_FLOOR);
    assert(gip_enter_cpu_idle(&s, 0u, &ops) == 0);
    assert(mp.suspend_calls == 0u && mp.wfi_calls == 1u);

    /* Check formatter output & truncation safety */
    n = gip_format_status(&s, 100ULL, line, sizeof(line));
    assert(n > 0 && strstr(line, "mode=2 eff=1 psci=1.0 suspend=0") != NULL);
    assert(strstr(line, "ret_cap=0 ret_ok=0 ret_param=0x0") != NULL);
    char tiny[12];
    assert(gip_format_status(NULL, 0ULL, tiny, sizeof(tiny)) == -1);
    assert(gip_format_status(&s, 0ULL, tiny, 0u) == -1);
    assert(gip_format_status(&s, 0ULL, tiny, sizeof(tiny)) == 11 && tiny[11] == '\0');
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

    gcf_gov_step(&ctx, 1300ULL, 1300ULL, 0, 919, 1, &dec);
    assert(dec.thermal_level == GCF_THERM_CRIT && dec.target_pct == 40u);

    gcf_gov_step(&ctx, 1400ULL, 1400ULL, 0, 920, 1, &dec);
    assert(dec.state == GCF_GOV_THERMAL && dec.thermal_level == GCF_THERM_EMERG);
    assert(dec.target_pct == GCF_THERMAL_EMERG_PCT);
    assert(strcmp(gcf_thermal_name(dec.thermal_level), "emerg") == 0);

    gcf_gov_step(&ctx, 1500ULL, 1500ULL, 0, 870, 1, &dec);
    assert(dec.thermal_level == GCF_THERM_EMERG && dec.target_pct == 25u);

    gcf_gov_step(&ctx, 1600ULL, 1600ULL, 0, 869, 1, &dec);
    assert(dec.thermal_level == GCF_THERM_CRIT && dec.target_pct == 40u);

    gcf_gov_step(&ctx, 1700ULL, 1700ULL, 0, 935, 1, &dec);
    assert(dec.thermal_level == GCF_THERM_EMERG);
    gcf_gov_step(&ctx, 1800ULL, 1800ULL, 0, 720, 1, &dec);
    assert(dec.thermal_level == GCF_THERM_WARN && dec.target_pct == 60u);

    gcf_gov_step(&ctx, 1900ULL, 1900ULL, 0, 950, 1, &dec);
    assert(dec.thermal_level == GCF_THERM_EMERG);
    gcf_gov_step(&ctx, 2000ULL, 2000ULL, 0, 680, 1, &dec);
    assert(dec.thermal_level == GCF_THERM_NORMAL && dec.target_pct == 80u);

    uint32_t raw_prime[4] = {
        (1u << 30) | 25u,
        (1u << 30) | 50u,
        (1u << 30) | 103u,
        (1u << 30) | 172u
    };
    uint32_t khz[GCF_MAX_ROWS];
    unsigned rows = gcf_parse_lut(raw_prime, 4u, khz, GCF_MAX_ROWS);
    assert(rows == 4u);
    assert(gcf_pick_row_pct(khz, rows, GCF_THERMAL_EMERG_PCT, 0u) == 0u);
}

int main(void)
{
    test_battery_spmi_ownership_and_live_decode();
    test_display_off_standby_and_prime_gating();
    test_psci_features_probe_and_idle_modes();
    test_tsens_3tier_thermal_stepdown();
    puts("SM8650 Wave 6B BCL v5 / ADC5-Gen3 spmi-live battery + idle standby + PSCI + 3-tier thermal tests passed");
    return 0;
}
