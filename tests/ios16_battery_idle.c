/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host C11 / ASan / UBSan / -Wshorten-64-to-32 test suite for Wave 4A:
 *   1. SM8650 SPMI v7 EE0 ownership gating (zero writes / zero unowned reads)
 *   2. GiuliaBatteryPowerSource IOPMPowerSource property bounds & formatter
 *   3. OLED display-off EPSS floor, Prime CL3 gating & wake restore transitions
 *   4. TSENS v2 3-tier thermal throttling (75/85/92 C) with 5 C hysteresis
 *   5. Read-only PSCI PSCI_FEATURES(CPU_SUSPEND) probe & giulia_core_idle=0|1|2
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
    uint8_t adc0[256];
    uint8_t qbg[256];
    uint8_t usbin[256];
    uint32_t obs_status;
    unsigned obs_timeout;
    unsigned obs_writes;
    unsigned last_obs_apid;
    unsigned last_obs_off;
    unsigned drop_owner_on_read;
    unsigned mutate_map_on_read;
    unsigned delay_calls;
};

static uint8_t *mock_ppid_regs(struct mock_spmi *m, unsigned ppid)
{
    if (ppid == GBAT_PPID_PM8550B_BCL) return m->bcl;
    if (ppid == GBAT_PPID_PMK8550_ADC0) return m->adc0;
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
    return mock_ppid_regs(m, ppid)[m->last_obs_off];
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
    m->mapping[520] = 0x01009000u; /* PPID 0x090 = PMK8550 ADC5-Gen3 SDAM0 */
    m->mapping[585] = 0x01074f00u; /* PPID 0x74f = PM8550B QBG */
    m->mapping[586] = 0x01072600u; /* PPID 0x726 = PM8550B SCHG USBIN */
    m->owner[580] = 2u;
    m->owner[520] = 2u;
    m->owner[585] = 2u;
    m->owner[586] = 2u;

    m->bcl[GBAT_REG_PERPH_TYPE] = GBAT_BCL_PERPH_TYPE;
    m->bcl[GBAT_REG_PERPH_SUBTYPE] = 0x04u;
    m->bcl[GBAT_BCL_MONITOR_EN] = GBAT_BCL_MONITOR_EN_BIT;
    m->bcl[GBAT_BCL_VBAT_ADC_LOW] = 104u; /* 104 * 39 mV = 4056 mV */

    m->adc0[GBAT_REG_PERPH_TYPE] = GBAT_ADC_SDAM_PERPH_TYPE;
    m->adc0[GBAT_REG_PERPH_SUBTYPE] = 0x01u;
    m->adc0[GBAT_ADC5_GEN3_STATUS1] = GBAT_ADC5_GEN3_STATUS_EOC;
    m->adc0[GBAT_ADC5_GEN3_SID] = 7u;
    m->adc0[GBAT_ADC5_GEN3_PERPH_CH] = GBAT_ADC5_CH_VBAT_QBG;
    /* 0xbd00 = 48384 -> 48384 * 1875 * 3 / 65536 = 4152 mV */
    m->adc0[GBAT_ADC5_GEN3_DATA0] = 0x00u;
    m->adc0[GBAT_ADC5_GEN3_DATA1] = 0xbdu;

    m->usbin[GBAT_REG_INT_RT_STS] = GBAT_USBIN_PLUGIN_BIT;
}

static void test_battery_spmi_ownership_and_fallback(void)
{
    struct mock_spmi m;
    struct gbat_spmi_io io = { &m, mock_spmi_read, mock_spmi_write_obs, mock_spmi_delay_us };
    struct gbat_snapshot snap;
    struct gbat_power_source_props props;
    char line[256];

    /* 1. Realistic Ace 5 state: all battery PMIC peripherals ADSP-owned (owned=0).
     *    Must perform ZERO observer transactions & ZERO writes, and honestly report
     *    telemetry_source = "usb-vbus-calibrated". */
    reset_mock_spmi(&m);
    gbat_probe(&io, 1, -32768, &snap);
    assert(m.obs_writes == 0u);
    assert(snap.observer_reads == 0u);
    assert(snap.pmic_writes == 0u);
    assert(snap.spmi_owned == 0u);
    assert(snap.bcl.present == 1u && snap.bcl.owned == 0u && snap.bcl.owner_ee == 2u);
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
    assert(n > 0);
    assert(strstr(line, "source=usb-vbus-calibrated") != NULL);
    assert(strstr(line, "spmi_owned=0") != NULL);
    assert(strstr(line, "vbus_online=1") != NULL);
    assert(strstr(line, "soc_pct=85") != NULL);
    assert(strstr(line, "mv=4150") != NULL);
    assert(strstr(line, "temp_dc=250") != NULL);
    assert(strstr(line, "writes=0") != NULL);

    /* Unplugged fallback (vbus_hint = 0): ExternalConnected=0, IsCharging=0, still healthy. */
    reset_mock_spmi(&m);
    gbat_probe(&io, 0, 295, &snap);
    assert(m.obs_writes == 0u && snap.pmic_writes == 0u);
    assert(snap.vbus_online == 0u && snap.is_charging == 0u && snap.mv == GBAT_CAL_MV_VBUS_OFF);
    assert(snap.temp_dc == 295 && snap.temp_estimated == 1u);
    gbat_build_props(&snap, &props);
    assert(props.external_connected == 0u && props.is_charging == 0u && props.temperature_cc == 2950);

    /* 2. PM8550B BCL v5 EE0-owned -> live SPMI voltage read, zero writes. */
    reset_mock_spmi(&m);
    m.owner[580] = 0u; /* EE0 owns BCL */
    gbat_probe(&io, 1, 310, &snap);
    assert(m.obs_writes > 0u && snap.pmic_writes == 0u);
    assert(snap.spmi_owned == 1u && snap.bcl.owned == 1u && snap.adc0.owned == 0u);
    assert(snap.source == GBAT_SRC_SPMI_LIVE && snap.hw_sample_valid == 1u);
    assert(snap.mv == 4056u);
    assert(snap.soc_pct == gbat_soc_from_mv(4056u));
    assert(snap.soc_pct >= 72u && snap.soc_pct <= 85u);
    assert(snap.temp_dc == 310 && snap.temp_estimated == 0u);

    gbat_build_props(&snap, &props);
    assert(props.hw_sample_valid == 1u && props.fallback_active == 0u);
    assert(strcmp(props.telemetry_source, "spmi-live") == 0);
    n = gbat_format_status(&snap, line, sizeof(line));
    assert(n > 0 && strstr(line, "source=spmi-live") != NULL && strstr(line, "spmi_owned=1") != NULL);
    assert(strstr(line, "writes=0") != NULL);

    /* 3. PM8550B BCL unowned, PMK8550 ADC5-Gen3 SDAM0 EE0-owned -> live ADC5 read. */
    reset_mock_spmi(&m);
    m.owner[520] = 0u; /* EE0 owns ADC0 */
    gbat_probe(&io, 0, -32768, &snap);
    assert(snap.spmi_owned == 1u && snap.adc0.owned == 1u && snap.bcl.owned == 0u);
    assert(snap.source == GBAT_SRC_SPMI_LIVE && snap.hw_sample_valid == 1u);
    assert(snap.mv == 4152u && snap.vbus_online == 0u && snap.is_charging == 0u);
    assert(snap.pmic_writes == 0u);

    /* 4. EE0-owned USBIN overrides vbus_hint truthfully. */
    reset_mock_spmi(&m);
    m.owner[586] = 0u;
    m.usbin[GBAT_REG_INT_RT_STS] = 0x00u; /* unplugged in HW */
    gbat_probe(&io, 1, -32768, &snap);    /* hint says 1, HW says 0 -> 0 wins */
    assert(snap.vbus_online == 0u && snap.source == GBAT_SRC_USB_VBUS_CALIBRATED);
    m.usbin[GBAT_REG_INT_RT_STS] = GBAT_USBIN_PLUGIN_BIT;
    gbat_probe(&io, 0, -32768, &snap);    /* hint says 0, HW says 1 -> 1 wins */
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
    m.owner[580] = 0u;
    m.bcl[GBAT_BCL_VBAT_ADC_LOW] = 0xffu; /* floating/invalid */
    gbat_probe(&io, 1, -32768, &snap);
    assert(snap.source == GBAT_SRC_USB_VBUS_CALIBRATED && snap.hw_sample_valid == 0u);

    reset_mock_spmi(&m);
    m.owner[520] = 0u;
    m.adc0[GBAT_ADC5_GEN3_DATA0] = 0x00u;
    m.adc0[GBAT_ADC5_GEN3_DATA1] = 0x80u; /* ADC5_USR_DATA_CHECK = 0x8000 invalid */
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
    char line[256];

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
    char line[256];

    /* 1. Ace 5 SM8650 PSCI 1.1 with Extended StateID + OS-initiated (features = 0x3). */
    memset(&mp, 0, sizeof(mp));
    mp.version = 0x00010001;
    mp.feat_64 = 0x3;
    mp.feat_32 = -1;
    mp.suspend_rc = 0;

    /* Mode 0: probe succeeds read-only (0 suspend calls), retention stays disallowed. */
    gip_init(&s, (unsigned)GIP_IDLE_DISABLED);
    assert(gip_probe_psci(&s, &ops) == 1);
    assert(mp.suspend_calls == 0u);
    assert(s.psci.version_major == 1u && s.psci.version_minor == 1u);
    assert(s.psci.suspend_supported == 1u && s.psci.suspend_func_id == GIP_PSCI_CPU_SUSPEND_64);
    assert(s.psci.ext_state_id == 1u && s.psci.os_initiated == 1u);
    assert(s.psci.retention_allowed == 0u);
    assert(gip_enter_cpu_idle(&s, 0u, &ops) == 0);
    assert(mp.suspend_calls == 0u && mp.wfi_calls == 1u && s.wfi_entries[0] == 1ULL);

    /* Mode 2: retention allowed after PSCI_FEATURES verification, calls retention StateType=0. */
    memset(&mp, 0, sizeof(mp));
    mp.version = 0x00010001;
    mp.feat_64 = 0x3;
    mp.feat_32 = -1;
    mp.suspend_rc = 0;
    gip_init(&s, (unsigned)GIP_IDLE_PSCI_RETENTION);
    assert(s.effective_mode == (unsigned)GIP_IDLE_STANDBY_FLOOR); /* before probe! */
    assert(gip_probe_psci(&s, &ops) == 1);
    assert(s.effective_mode == (unsigned)GIP_IDLE_PSCI_RETENTION);
    assert(s.psci.retention_allowed == 1u);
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
    assert(s.psci.ext_state_id == 0u && s.psci.os_initiated == 0u && s.psci.retention_allowed == 1u);

    /* 3. Unsupported PSCI (< 1.0 or both CPU_SUSPEND unsupported) -> mode 2 degrades to mode 1. */
    memset(&mp, 0, sizeof(mp));
    mp.version = 0x00010000;
    mp.feat_64 = -1;
    mp.feat_32 = -1;
    gip_init(&s, (unsigned)GIP_IDLE_PSCI_RETENTION);
    assert(gip_probe_psci(&s, &ops) == 0);
    assert(s.psci.suspend_supported == 0u && s.psci.retention_allowed == 0u);
    assert(s.effective_mode == (unsigned)GIP_IDLE_STANDBY_FLOOR);
    assert(gip_enter_cpu_idle(&s, 0u, &ops) == 0);
    assert(mp.suspend_calls == 0u && mp.wfi_calls == 1u);

    /* Check formatter output & truncation safety */
    int n = gip_format_status(&s, 100ULL, line, sizeof(line));
    assert(n > 0 && strstr(line, "mode=2 eff=1 psci=1.0 suspend=0") != NULL);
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

    /* 74.9 C -> NORMAL (80%), 75.0 C -> WARN (60%), 85.0 C -> CRIT (40%), 92.0 C -> EMERG (25%) */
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

    /* 5.0 C hysteresis on EMERG: 87.0 C holds EMERG, 86.9 C steps down to CRIT (40%). */
    gcf_gov_step(&ctx, 1500ULL, 1500ULL, 0, 870, 1, &dec);
    assert(dec.thermal_level == GCF_THERM_EMERG && dec.target_pct == 25u);

    gcf_gov_step(&ctx, 1600ULL, 1600ULL, 0, 869, 1, &dec);
    assert(dec.thermal_level == GCF_THERM_CRIT && dec.target_pct == 40u);

    /* Re-enter EMERG and cool directly to 72.0 C -> steps straight to WARN (60%). */
    gcf_gov_step(&ctx, 1700ULL, 1700ULL, 0, 935, 1, &dec);
    assert(dec.thermal_level == GCF_THERM_EMERG);
    gcf_gov_step(&ctx, 1800ULL, 1800ULL, 0, 720, 1, &dec);
    assert(dec.thermal_level == GCF_THERM_WARN && dec.target_pct == 60u);

    /* Re-enter EMERG and cool directly below 70.0 C -> clears straight to NORMAL (80%). */
    gcf_gov_step(&ctx, 1900ULL, 1900ULL, 0, 950, 1, &dec);
    assert(dec.thermal_level == GCF_THERM_EMERG);
    gcf_gov_step(&ctx, 2000ULL, 2000ULL, 0, 680, 1, &dec);
    assert(dec.thermal_level == GCF_THERM_NORMAL && dec.target_pct == 80u);

    /* Verify SM8650 Prime X4 LUT at 25% emergency tier selects lowest safe OPP. */
    uint32_t raw_prime[4] = {
        (1u << 30) | 25u,  /* 480.0 MHz */
        (1u << 30) | 50u,  /* 960.0 MHz */
        (1u << 30) | 103u, /* 1977.6 MHz */
        (1u << 30) | 172u  /* 3302.4 MHz */
    };
    uint32_t khz[GCF_MAX_ROWS];
    unsigned rows = gcf_parse_lut(raw_prime, 4u, khz, GCF_MAX_ROWS);
    assert(rows == 4u);
    /* 25% of 3302.4 MHz = 825.6 MHz -> selects row 0 (480 MHz) */
    assert(gcf_pick_row_pct(khz, rows, GCF_THERMAL_EMERG_PCT, 0u) == 0u);
}

int main(void)
{
    test_battery_spmi_ownership_and_fallback();
    test_display_off_standby_and_prime_gating();
    test_psci_features_probe_and_idle_modes();
    test_tsens_3tier_thermal_stepdown();
    puts("SM8650 Wave 4A battery + idle standby + PSCI + 3-tier thermal tests passed");
    return 0;
}
