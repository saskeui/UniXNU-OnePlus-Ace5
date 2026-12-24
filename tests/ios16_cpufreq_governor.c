/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host C11 / ASan / UBSan / -mgeneral-regs-only test suite for Wave 2 SM8650
 * Dynamic EPSS CPUFreq Governor and TSENS v2 thermal sensor decoder.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../ios16/platform/giulia_platform_cpufreq.h"

/* Real SM8650 Ace 5 EPSS LUT endpoints observed in live Wave 1 hardware logs:
 *   domain 0 (silver-a520): 364.8 .. 1804.8 (80%) .. 2265.6 MHz
 *   domain 1 (goldh-a720):  499.2 .. 2323.2 (80%) .. 2956.8 MHz
 *   domain 2 (prime-x4):    480.0 .. 2630.4 (80%) .. 3302.4 MHz
 *   domain 3 (goldl-a720):  499.2 .. 2515.2 (80%) .. 3148.8 MHz
 */
static uint32_t mk_lval(unsigned lval)
{
    return (1u << 30) | (lval & 0xffu);
}

static uint32_t mk_tsens_raw(int32_t dc, int valid)
{
    uint32_t code = (uint32_t)(dc < 0 ? (dc + 4096) : dc) & GTS_LAST_TEMP_MASK;
    return code | (valid ? GTS_VALID_BIT : 0u);
}

struct mock_tsens {
    int mapped[GTS_CTRL_COUNT];
    uint32_t trdy[GTS_CTRL_COUNT];
    uint32_t status[GTS_CTRL_COUNT][GTS_MAX_SENSORS];
    unsigned retry_until_valid[GTS_CTRL_COUNT][GTS_MAX_SENSORS];
    unsigned reads[GTS_CTRL_COUNT][GTS_MAX_SENSORS];
};

static int mock_is_mapped(void *cookie, unsigned ctrl)
{
    struct mock_tsens *m = (struct mock_tsens *)cookie;
    return ctrl < GTS_CTRL_COUNT && m->mapped[ctrl];
}

static uint32_t mock_read(void *cookie, unsigned ctrl, unsigned off)
{
    struct mock_tsens *m = (struct mock_tsens *)cookie;
    assert(ctrl < GTS_CTRL_COUNT);
    if (off == GTS_TM_TRDY_OFF) {
        return m->trdy[ctrl];
    }
    assert(off >= GTS_TM_SN_STATUS_OFF);
    unsigned s = (off - GTS_TM_SN_STATUS_OFF) / 4u;
    assert(s < GTS_MAX_SENSORS);
    unsigned n = ++m->reads[ctrl][s];
    uint32_t v = m->status[ctrl][s];
    if (m->retry_until_valid[ctrl][s] > 0u && n < m->retry_until_valid[ctrl][s]) {
        return v & ~GTS_VALID_BIT;
    }
    return v;
}

static void test_tsens_descriptors_and_decoder(void)
{
    /* Verify SM8650 runtime.dtb addresses & total sensor count (15+16+13=44). */
    assert(gts_sm8650_ctrls[0].tm_phys == 0x0c228000ULL && gts_sm8650_ctrls[0].sensor_count == 15u);
    assert(gts_sm8650_ctrls[1].tm_phys == 0x0c229000ULL && gts_sm8650_ctrls[1].sensor_count == 16u);
    assert(gts_sm8650_ctrls[2].tm_phys == 0x0c22a000ULL && gts_sm8650_ctrls[2].sensor_count == 13u);

    unsigned total = 0u, cpu_cnt = 0u;
    for (unsigned c = 0u; c < GTS_CTRL_COUNT; c++) {
        total += gts_sm8650_ctrls[c].sensor_count;
        for (unsigned s = 0u; s < gts_sm8650_ctrls[c].sensor_count; s++) {
            const char *name = gts_sensor_name(c, s);
            assert(name != NULL && name[0] != '\0' && strcmp(name, "unknown") != 0);
            if (gts_is_cpu_sensor(c, s)) cpu_cnt++;
        }
        assert(strcmp(gts_sensor_name(c, gts_sm8650_ctrls[c].sensor_count), "unknown") == 0);
    }
    assert(total == GTS_TOTAL_SENSORS);
    assert(cpu_cnt == 19u); /* 14 on tsens0 + 5 on tsens1 */
    assert(strcmp(gts_sensor_name(3u, 0u), "unknown") == 0);

    /* 12-bit two's-complement deciCelsius decoding */
    int32_t dc = 0;
    assert(gts_decode_status_dc(mk_tsens_raw(250, 1), &dc) == 1 && dc == 250);
    assert(gts_decode_status_dc(mk_tsens_raw(750, 1), &dc) == 1 && dc == 750);
    assert(gts_decode_status_dc(mk_tsens_raw(850, 1), &dc) == 1 && dc == 850);
    assert(gts_decode_status_dc(mk_tsens_raw(1500, 1), &dc) == 1 && dc == 1500);
    /* 0.0 C with VALID=1 is valid! */
    assert(gts_decode_status_dc(GTS_VALID_BIT, &dc) == 1 && dc == 0);
    /* Negative temperatures */
    assert(gts_decode_status_dc(mk_tsens_raw(-1, 1), &dc) == 1 && dc == -1);
    assert(gts_decode_status_dc(mk_tsens_raw(-125, 1), &dc) == 1 && dc == -125);
    assert(gts_decode_status_dc(mk_tsens_raw(-400, 1), &dc) == 1 && dc == -400);

    /* Reject out-of-range, invalid bit, bus faults, and NULL output */
    assert(gts_decode_status_dc(mk_tsens_raw(-401, 1), &dc) == 0);
    assert(gts_decode_status_dc(mk_tsens_raw(1501, 1), &dc) == 0);
    assert(gts_decode_status_dc(GTS_VALID_BIT | 0x07ffu, &dc) == 0); /* +204.7 C */
    assert(gts_decode_status_dc(GTS_VALID_BIT | 0x0800u, &dc) == 0); /* -204.8 C */
    assert(gts_decode_status_dc(mk_tsens_raw(450, 0), &dc) == 0);    /* VALID=0  */
    assert(gts_decode_status_dc(0u, &dc) == 0);
    assert(gts_decode_status_dc(0xffffffffu, &dc) == 0);
    assert(gts_decode_status_dc(mk_tsens_raw(450, 1), NULL) == 0);

    /* Pure-integer formatting helpers */
    assert(strcmp(gts_temp_sign(753), "") == 0 && gts_temp_whole(753) == 75 && gts_temp_frac(753) == 3);
    assert(strcmp(gts_temp_sign(0), "") == 0 && gts_temp_whole(0) == 0 && gts_temp_frac(0) == 0);
    assert(strcmp(gts_temp_sign(-1), "-") == 0 && gts_temp_whole(-1) == 0 && gts_temp_frac(-1) == 1);
    assert(strcmp(gts_temp_sign(-125), "-") == 0 && gts_temp_whole(-125) == 12 && gts_temp_frac(-125) == 5);
    assert(strcmp(gts_temp_sign(GTS_TEMP_INVALID), "") == 0 && gts_temp_whole(GTS_TEMP_INVALID) == 0);
}

static void test_tsens_scanner_and_failsafe(void)
{
    struct mock_tsens m;
    memset(&m, 0, sizeof(m));
    struct gts_io io = { &m, mock_read, mock_is_mapped };
    struct gts_snapshot snap;

    /* 1. All unmapped -> fail-safe 0 valid sensors */
    assert(gts_sample_all(&io, &snap) == 0u);
    assert(snap.mapped_ctrls == 0u && snap.peak_dc == GTS_TEMP_INVALID && snap.cpu_peak_dc == GTS_TEMP_INVALID);

    /* 2. All mapped, bus-fault 0xffffffff -> fail-safe 0 valid sensors */
    for (unsigned c = 0u; c < GTS_CTRL_COUNT; c++) {
        m.mapped[c] = 1;
        m.trdy[c] = 0xffffffffu;
    }
    assert(gts_sample_all(&io, &snap) == 0u);
    assert(snap.mapped_ctrls == 3u && snap.ready_ctrls == 0u && snap.peak_dc == GTS_TEMP_INVALID);

    /* 3. Normal readings across all 3 controllers + VALID retry + stuck sensor */
    memset(&m, 0, sizeof(m));
    for (unsigned c = 0u; c < GTS_CTRL_COUNT; c++) {
        m.mapped[c] = 1;
        m.trdy[c] = 1u;
        for (unsigned s = 0u; s < gts_sm8650_ctrls[c].sensor_count; s++) {
            m.status[c][s] = mk_tsens_raw(420 + (int32_t)(c * 10u + s), 1);
        }
    }
    /* Make CPU sensor tsens0.5 (cpu-2-0-0) peak at 76.4 C after 4 retries */
    m.status[0][5] = mk_tsens_raw(764, 1);
    m.retry_until_valid[0][5] = 4u;
    /* Make GPU sensor tsens2.3 (gpuss-2) overall peak at 78.2 C */
    m.status[2][3] = mk_tsens_raw(782, 1);
    /* Make one sensor permanently stuck with VALID=0 -> must be skipped */
    m.status[1][10] = mk_tsens_raw(990, 0);

    unsigned valid = gts_sample_all(&io, &snap);
    assert(valid == GTS_TOTAL_SENSORS - 1u);
    assert(snap.mapped_ctrls == 3u && snap.ready_ctrls == 3u);
    assert(m.reads[0][5] == 4u);
    assert(m.reads[1][10] == GTS_MAX_READ_RETRY);
    assert(snap.valid[1][10] == 0u && snap.temp_dc[1][10] == GTS_TEMP_INVALID);
    assert(snap.peak_dc == 782 && snap.peak_ctrl == 2u && snap.peak_sensor == 3u);
    assert(snap.cpu_peak_dc == 764);

    /* 4. Partial mapping (only tsens0 mapped) + TRDY=0 non-stalling read */
    memset(&m, 0, sizeof(m));
    m.mapped[0] = 1;
    m.trdy[0] = 0u; /* not ready -> single probe per sensor, no retry storm */
    m.status[0][1] = mk_tsens_raw(512, 1);
    m.status[0][2] = mk_tsens_raw(520, 0);
    valid = gts_sample_all(&io, &snap);
    assert(valid == 1u && snap.mapped_ctrls == 1u && snap.ready_ctrls == 0u);
    assert(snap.peak_dc == 512 && snap.cpu_peak_dc == 512);
    assert(m.reads[0][2] == 1u);
}

static void test_sm8650_4domain_row_selection(void)
{
    /* Realistic Ace 5 SM8650 LUT subsets containing live-verified endpoints */
    const uint32_t raw_dom[GCF_DOMAIN_COUNT][8] = {
        /* silver-a520: 364.8, 768.0, 902.4, 1132.8, 1344.0, 1689.6, 1804.8, 2265.6 MHz */
        { mk_lval(19), mk_lval(40), mk_lval(47), mk_lval(59), mk_lval(70), mk_lval(88), mk_lval(94), mk_lval(118) },
        /* goldh-a720: 499.2, 960.0, 1171.2, 1478.4, 1766.4, 2112.0, 2323.2, 2956.8 MHz */
        { mk_lval(26), mk_lval(50), mk_lval(61), mk_lval(77), mk_lval(92), mk_lval(110), mk_lval(121), mk_lval(154) },
        /* prime-x4:   480.0, 960.0, 1305.6, 1651.2, 1977.6, 2304.0, 2630.4, 3302.4 MHz */
        { mk_lval(25), mk_lval(50), mk_lval(68), mk_lval(86), mk_lval(103), mk_lval(120), mk_lval(137), mk_lval(172) },
        /* goldl-a720: 499.2, 960.0, 1248.0, 1574.4, 1881.6, 2208.0, 2515.2, 3148.8 MHz */
        { mk_lval(26), mk_lval(50), mk_lval(65), mk_lval(82), mk_lval(98), mk_lval(115), mk_lval(131), mk_lval(164) },
    };
    const uint32_t exp_floor_mhz[4]  = { 364u,  499u,  480u,  499u };
    const uint32_t exp_crit_mhz[4]   = { 902u, 1171u, 1305u, 1248u };
    const uint32_t exp_idle_mhz[4]   = { 1132u, 1478u, 1651u, 1574u };
    const uint32_t exp_warn_mhz[4]   = { 1344u, 1766u, 1977u, 1881u };
    const uint32_t exp_active_mhz[4] = { 1804u, 2323u, 2630u, 2515u };

    for (unsigned d = 0u; d < GCF_DOMAIN_COUNT; d++) {
        uint32_t khz[GCF_MAX_ROWS];
        unsigned n = gcf_parse_lut(raw_dom[d], 8u, khz, GCF_MAX_ROWS);
        assert(n == 8u);
        assert(khz[gcf_pick_row_pct(khz, n, 0u, 0u)] / 1000u == exp_floor_mhz[d]);
        assert(khz[gcf_pick_row_pct(khz, n, GCF_THERMAL_CRIT_PCT, 0u)] / 1000u == exp_crit_mhz[d]);
        assert(khz[gcf_pick_row_pct(khz, n, GCF_IDLE_PCT, 0u)] / 1000u == exp_idle_mhz[d]);
        assert(khz[gcf_pick_row_pct(khz, n, GCF_THERMAL_WARN_PCT, 0u)] / 1000u == exp_warn_mhz[d]);
        assert(khz[gcf_pick_row_pct(khz, n, GCF_SUSTAINED_PCT, 0u)] / 1000u == exp_active_mhz[d]);
        assert(gcf_pick_sustained_row(khz, n, 0u) == gcf_pick_row_pct(khz, n, GCF_SUSTAINED_PCT, 0u));
        /* User cap below sustained cap clamps cleanly */
        unsigned capped = gcf_pick_row_pct(khz, n, GCF_SUSTAINED_PCT, 1000000u);
        assert(khz[capped] <= 1000000u);
    }
}

static void test_governor_state_machine_and_hysteresis(void)
{
    struct gcf_gov_ctx ctx;
    struct gcf_gov_decision dec;
    gcf_gov_init(&ctx);

    /* 1. Screen-on active boot (t=1000, last_act=1000, 42.0 C) -> ACTIVE 80% */
    gcf_gov_step(&ctx, 1000ULL, 1000ULL, 0, 420, 1, &dec);
    assert(dec.state == GCF_GOV_ACTIVE && dec.thermal_level == GCF_THERM_NORMAL);
    assert(dec.target_pct == GCF_SUSTAINED_PCT && dec.poll_ms == GCF_POLL_ACTIVE_MS);
    assert(dec.active == 1 && dec.need_boost_wake == 0 && dec.changed == 1);
    assert(ctx.transitions == 0u);

    /* Still active at 1499 ms after last input */
    gcf_gov_step(&ctx, 2499ULL, 1000ULL, 0, 420, 1, &dec);
    assert(dec.state == GCF_GOV_ACTIVE && dec.target_pct == 80u && dec.changed == 0);

    /* 2. At exactly 1500 ms without input -> step down cleanly to IDLE 50% */
    gcf_gov_step(&ctx, 2500ULL, 1000ULL, 0, 420, 1, &dec);
    assert(dec.state == GCF_GOV_IDLE && dec.target_pct == GCF_IDLE_PCT);
    assert(dec.poll_ms == GCF_POLL_IDLE_MS && dec.active == 0 && dec.need_boost_wake == 1);
    assert(dec.changed == 1 && ctx.transitions == 1u);

    /* 3. Touch/input wake-boost from IDLE -> immediately returns to ACTIVE 80% */
    gcf_gov_step(&ctx, 2510ULL, 2509ULL, 0, 420, 1, &dec);
    assert(dec.state == GCF_GOV_ACTIVE && dec.target_pct == 80u && dec.need_boost_wake == 0);
    assert(ctx.transitions == 2u);

    /* 4. Screen-off (display_off=1) -> immediately drop to DARK floor (0%) */
    gcf_gov_step(&ctx, 2515ULL, 2515ULL, 1, 420, 1, &dec);
    assert(dec.state == GCF_GOV_DARK && dec.target_pct == 0u);
    assert(dec.poll_ms == GCF_POLL_DARK_MS && dec.need_boost_wake == 1);
    assert(ctx.transitions == 3u);

    /* Even if SoC is hot (88 C) while screen is off, stay DARK floor row 0,
     * while tracking thermal_level == CRIT cleanly */
    gcf_gov_step(&ctx, 3015ULL, 2515ULL, 1, 880, 1, &dec);
    assert(dec.state == GCF_GOV_DARK && dec.target_pct == 0u);
    assert(dec.thermal_level == GCF_THERM_CRIT);

    /* 5. Screen wakes while still hot (82.0 C, within CRIT hysteresis >= 80 C)
     * -> wakes straight into THERMAL 40% cap, NOT 80%! */
    gcf_gov_step(&ctx, 3020ULL, 3020ULL, 0, 820, 1, &dec);
    assert(dec.state == GCF_GOV_THERMAL && dec.thermal_level == GCF_THERM_CRIT);
    assert(dec.target_pct == GCF_THERMAL_CRIT_PCT);

    /* Cool to 79.9 C -> steps out of CRIT to WARN (60%) */
    gcf_gov_step(&ctx, 3520ULL, 3500ULL, 0, 799, 1, &dec);
    assert(dec.state == GCF_GOV_THERMAL && dec.thermal_level == GCF_THERM_WARN);
    assert(dec.target_pct == GCF_THERMAL_WARN_PCT);

    /* Hold WARN through hysteresis band 70.0..74.9 C */
    gcf_gov_step(&ctx, 4020ULL, 4000ULL, 0, 700, 1, &dec);
    assert(dec.state == GCF_GOV_THERMAL && dec.thermal_level == GCF_THERM_WARN && dec.target_pct == 60u);

    /* Idle while in WARN (50% idle < 60% warn) -> stays IDLE at 50%! */
    gcf_gov_step(&ctx, 6000ULL, 4000ULL, 0, 720, 1, &dec);
    assert(dec.state == GCF_GOV_IDLE && dec.thermal_level == GCF_THERM_WARN && dec.target_pct == 50u);

    /* Idle while in CRIT (85.0 C -> 40% < 50% idle) -> clamps to THERMAL 40%! */
    gcf_gov_step(&ctx, 6500ULL, 4000ULL, 0, 850, 1, &dec);
    assert(dec.state == GCF_GOV_THERMAL && dec.thermal_level == GCF_THERM_CRIT && dec.target_pct == 40u);

    /* Cool straight from CRIT to 69.9 C -> clears to NORMAL */
    gcf_gov_step(&ctx, 7000ULL, 6900ULL, 0, 699, 1, &dec);
    assert(dec.state == GCF_GOV_ACTIVE && dec.thermal_level == GCF_THERM_NORMAL && dec.target_pct == 80u);

    /* 74.9 C stays NORMAL; 75.0 C enters WARN */
    gcf_gov_step(&ctx, 7100ULL, 7000ULL, 0, 749, 1, &dec);
    assert(dec.state == GCF_GOV_ACTIVE && dec.thermal_level == GCF_THERM_NORMAL && dec.target_pct == 80u);
    gcf_gov_step(&ctx, 7200ULL, 7100ULL, 0, 750, 1, &dec);
    assert(dec.state == GCF_GOV_THERMAL && dec.thermal_level == GCF_THERM_WARN && dec.target_pct == 60u);

    /* Fail-safe: TSENS becomes unreadable -> returns cleanly to NORMAL (80%) */
    gcf_gov_step(&ctx, 7300ULL, 7200ULL, 0, GTS_TEMP_INVALID, 0, &dec);
    assert(dec.state == GCF_GOV_ACTIVE && dec.thermal_level == GCF_THERM_NORMAL && dec.target_pct == 80u);

    /* Timestamp skew guard (last_activity_ms > now_ms) stays active safely */
    gcf_gov_step(&ctx, 7300ULL, 9999ULL, 0, 450, 1, &dec);
    assert(dec.state == GCF_GOV_ACTIVE && dec.active == 1);

    /* State & thermal names */
    assert(strcmp(gcf_state_name(GCF_GOV_DISABLED), "disabled") == 0);
    assert(strcmp(gcf_state_name(GCF_GOV_AUDIT), "audit") == 0);
    assert(strcmp(gcf_state_name(GCF_GOV_STATIC), "static") == 0);
    assert(strcmp(gcf_state_name(GCF_GOV_ACTIVE), "active") == 0);
    assert(strcmp(gcf_state_name(GCF_GOV_IDLE), "idle") == 0);
    assert(strcmp(gcf_state_name(GCF_GOV_DARK), "dark") == 0);
    assert(strcmp(gcf_state_name(GCF_GOV_THERMAL), "thermal") == 0);
    assert(strcmp(gcf_thermal_name(GCF_THERM_NORMAL), "normal") == 0);
    assert(strcmp(gcf_thermal_name(GCF_THERM_WARN), "warn") == 0);
    assert(strcmp(gcf_thermal_name(GCF_THERM_CRIT), "crit") == 0);
    assert(strcmp(gcf_thermal_name(GCF_THERM_EMERG), "emerg") == 0);
}

static void test_three_tier_profiles_and_thermal_override(void)
{
    struct gcf_gov_ctx ctx;
    struct gcf_gov_decision dec;
    uint32_t act_pct = 0u, idle_pct = 0u;

    /* 1. Profile validity, names, clamping, and ceiling table */
    assert(GCF_PROFILE_ECO == 0 && GCF_PROFILE_BALANCED == 1 &&
           GCF_PROFILE_PERF == 2 && GCF_PROFILE_COUNT == 3);
    assert(gcf_profile_valid(GCF_PROFILE_ECO) == 1);
    assert(gcf_profile_valid(GCF_PROFILE_BALANCED) == 1);
    assert(gcf_profile_valid(GCF_PROFILE_PERF) == 1);
    assert(gcf_profile_valid(GCF_PROFILE_COUNT) == 0);
    assert(gcf_profile_valid(99u) == 0);
    assert(gcf_profile_valid(~0u) == 0);

    assert(gcf_profile_clamp(GCF_PROFILE_ECO) == GCF_PROFILE_ECO);
    assert(gcf_profile_clamp(GCF_PROFILE_BALANCED) == GCF_PROFILE_BALANCED);
    assert(gcf_profile_clamp(GCF_PROFILE_PERF) == GCF_PROFILE_PERF);
    assert(gcf_profile_clamp(GCF_PROFILE_COUNT) == GCF_PROFILE_BALANCED);
    assert(gcf_profile_clamp(42u) == GCF_PROFILE_BALANCED);

    assert(strcmp(gcf_profile_name(GCF_PROFILE_ECO), "eco") == 0);
    assert(strcmp(gcf_profile_name(GCF_PROFILE_BALANCED), "balanced") == 0);
    assert(strcmp(gcf_profile_name(GCF_PROFILE_PERF), "perf") == 0);
    assert(strcmp(gcf_profile_name(GCF_PROFILE_COUNT), "unknown") == 0);
    assert(strcmp(gcf_profile_name(99u), "unknown") == 0);

    gcf_profile_ceilings(GCF_PROFILE_ECO, &act_pct, &idle_pct);
    assert(act_pct == 60u && idle_pct == 35u);
    gcf_profile_ceilings(GCF_PROFILE_BALANCED, &act_pct, &idle_pct);
    assert(act_pct == 80u && idle_pct == 50u);
    gcf_profile_ceilings(GCF_PROFILE_PERF, &act_pct, &idle_pct);
    assert(act_pct == 100u && idle_pct == 65u);
    /* Invalid profile falls back cleanly to balanced (80/50); NULL pointers safe */
    gcf_profile_ceilings(99u, &act_pct, &idle_pct);
    assert(act_pct == 80u && idle_pct == 50u);
    act_pct = 0u; idle_pct = 0u;
    gcf_profile_ceilings(GCF_PROFILE_PERF, &act_pct, NULL);
    assert(act_pct == 100u);
    gcf_profile_ceilings(GCF_PROFILE_ECO, NULL, &idle_pct);
    assert(idle_pct == 35u);
    gcf_profile_ceilings(GCF_PROFILE_BALANCED, NULL, NULL);

    /* 2. ECO profile (active 60%, idle 35%) + thermal & dark checks */
    gcf_gov_init(&ctx);
    assert(ctx.profile == GCF_PROFILE_BALANCED);

    gcf_gov_step_profile(&ctx, 1000ULL, 1000ULL, 0, 420, 1, GCF_PROFILE_ECO, &dec);
    assert(dec.profile == GCF_PROFILE_ECO && dec.state == GCF_GOV_ACTIVE && dec.target_pct == 60u && dec.changed == 1);
    /* Idle under ECO -> 35% */
    gcf_gov_step_profile(&ctx, 3000ULL, 1000ULL, 0, 420, 1, GCF_PROFILE_ECO, &dec);
    assert(dec.profile == GCF_PROFILE_ECO && dec.state == GCF_GOV_IDLE && dec.target_pct == 35u);
    /* WARN 75 C under ECO: 60% active == 60% warn cap (not exceeded), 35% idle < 60% */
    gcf_gov_step_profile(&ctx, 3100ULL, 3100ULL, 0, 750, 1, GCF_PROFILE_ECO, &dec);
    assert(dec.thermal_level == GCF_THERM_WARN && dec.state == GCF_GOV_ACTIVE && dec.target_pct == 60u);
    /* CRIT 85 C under ECO: active capped to 40%, idle stays 35% */
    gcf_gov_step_profile(&ctx, 3200ULL, 3200ULL, 0, 850, 1, GCF_PROFILE_ECO, &dec);
    assert(dec.thermal_level == GCF_THERM_CRIT && dec.state == GCF_GOV_THERMAL && dec.target_pct == 40u);
    gcf_gov_step_profile(&ctx, 5000ULL, 3200ULL, 0, 850, 1, GCF_PROFILE_ECO, &dec);
    assert(dec.thermal_level == GCF_THERM_CRIT && dec.state == GCF_GOV_IDLE && dec.target_pct == 35u);
    /* EMERG 92 C under ECO: both active and idle capped to 25% */
    gcf_gov_step_profile(&ctx, 5100ULL, 3200ULL, 0, 920, 1, GCF_PROFILE_ECO, &dec);
    assert(dec.thermal_level == GCF_THERM_EMERG && dec.state == GCF_GOV_THERMAL && dec.target_pct == 25u);

    /* 3. PERF profile (active 100%, idle 65%) + strict TSENS v2 75/85/92 C override */
    gcf_gov_init(&ctx);
    gcf_gov_step_profile(&ctx, 1000ULL, 1000ULL, 0, 450, 1, GCF_PROFILE_BALANCED, &dec);
    assert(dec.profile == GCF_PROFILE_BALANCED && dec.target_pct == 80u);

    /* Switching balanced -> perf while active triggers immediate changed=1 -> 100% */
    gcf_gov_step_profile(&ctx, 1100ULL, 1100ULL, 0, 749, 1, GCF_PROFILE_PERF, &dec);
    assert(dec.profile == GCF_PROFILE_PERF && dec.state == GCF_GOV_ACTIVE &&
           dec.thermal_level == GCF_THERM_NORMAL && dec.target_pct == 100u && dec.changed == 1);
    /* Idle under PERF -> 65% */
    gcf_gov_step_profile(&ctx, 3000ULL, 1100ULL, 0, 749, 1, GCF_PROFILE_PERF, &dec);
    assert(dec.profile == GCF_PROFILE_PERF && dec.state == GCF_GOV_IDLE && dec.target_pct == 65u);
    /* Display off under PERF -> DARK 0% floor */
    gcf_gov_step_profile(&ctx, 3100ULL, 3100ULL, 1, 450, 1, GCF_PROFILE_PERF, &dec);
    assert(dec.profile == GCF_PROFILE_PERF && dec.state == GCF_GOV_DARK && dec.target_pct == 0u);

    /* Thermal override of PERF at 75 C (WARN): BOTH active (100%) and idle (65%) MUST cap to 60%! */
    gcf_gov_step_profile(&ctx, 4000ULL, 4000ULL, 0, 750, 1, GCF_PROFILE_PERF, &dec);
    assert(dec.state == GCF_GOV_THERMAL && dec.thermal_level == GCF_THERM_WARN && dec.target_pct == GCF_THERMAL_WARN_PCT);
    gcf_gov_step_profile(&ctx, 6000ULL, 4000ULL, 0, 750, 1, GCF_PROFILE_PERF, &dec);
    assert(dec.state == GCF_GOV_THERMAL && dec.thermal_level == GCF_THERM_WARN && dec.target_pct == GCF_THERMAL_WARN_PCT);

    /* Thermal override of PERF at 85 C (CRIT): strictly capped to 40% */
    gcf_gov_step_profile(&ctx, 6100ULL, 6100ULL, 0, 850, 1, GCF_PROFILE_PERF, &dec);
    assert(dec.state == GCF_GOV_THERMAL && dec.thermal_level == GCF_THERM_CRIT && dec.target_pct == GCF_THERMAL_CRIT_PCT);

    /* Thermal override of PERF at 92 C (EMERG): strictly capped to 25% */
    gcf_gov_step_profile(&ctx, 6200ULL, 6200ULL, 0, 920, 1, GCF_PROFILE_PERF, &dec);
    assert(dec.state == GCF_GOV_THERMAL && dec.thermal_level == GCF_THERM_EMERG && dec.target_pct == GCF_THERMAL_EMERG_PCT);

    /* Hysteresis recovery back down through 87/80/70 C -> PERF 100% restored only below 70.0 C */
    gcf_gov_step_profile(&ctx, 6300ULL, 6300ULL, 0, 870, 1, GCF_PROFILE_PERF, &dec);
    assert(dec.thermal_level == GCF_THERM_EMERG && dec.target_pct == 25u);
    gcf_gov_step_profile(&ctx, 6400ULL, 6400ULL, 0, 869, 1, GCF_PROFILE_PERF, &dec);
    assert(dec.thermal_level == GCF_THERM_CRIT && dec.target_pct == 40u);
    gcf_gov_step_profile(&ctx, 6500ULL, 6500ULL, 0, 799, 1, GCF_PROFILE_PERF, &dec);
    assert(dec.thermal_level == GCF_THERM_WARN && dec.target_pct == 60u);
    gcf_gov_step_profile(&ctx, 6600ULL, 6600ULL, 0, 699, 1, GCF_PROFILE_PERF, &dec);
    assert(dec.thermal_level == GCF_THERM_NORMAL && dec.state == GCF_GOV_ACTIVE && dec.target_pct == 100u);

    /* 4. Out-of-range profile passed directly into governor step clamps safely to balanced */
    gcf_gov_step_profile(&ctx, 6700ULL, 6700ULL, 0, 450, 1, 7u, &dec);
    assert(dec.profile == GCF_PROFILE_BALANCED && dec.state == GCF_GOV_ACTIVE && dec.target_pct == 80u);
    gcf_gov_step_profile(&ctx, 9000ULL, 6700ULL, 0, 450, 1, ~0u, &dec);
    assert(dec.profile == GCF_PROFILE_BALANCED && dec.state == GCF_GOV_IDLE && dec.target_pct == 50u);
}

int main(void)
{
    test_tsens_descriptors_and_decoder();
    test_tsens_scanner_and_failsafe();
    test_sm8650_4domain_row_selection();
    test_governor_state_machine_and_hysteresis();
    test_three_tier_profiles_and_thermal_override();
    puts("SM8650 Wave 24A EPSS 3-tier profiles + governor + TSENS v2: 4-domain scaling, dark floor, 1.5s idle, thermal hysteresis and fail-safe passed");
    return 0;
}
