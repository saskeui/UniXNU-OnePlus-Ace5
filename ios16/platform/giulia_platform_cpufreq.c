/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Opt-in SM8650 EPSS CPU frequency inspector, sustained boost, Wave 2 dynamic
 * display/activity-coupled governor, SM8650 TSENS v2 thermal guard, and COM7
 * power.status telemetry.
 *   giulia_cpufreq=0 (default): untouched, zero MMIO mappings or accesses.
 *   giulia_cpufreq=1: read-only EPSS LUT + TSENS v2 audit.
 *   giulia_cpufreq=2: static ~80% max sustained OPP boost (+ optional cap).
 *   giulia_cpufreq=3: dynamic display/activity-coupled EPSS governor with
 *                     screen-off floor (row 0), 1.5s idle step-down (~50%),
 *                     <5ms wake-boost hook, and TSENS v2 thermal guard.
 */
#include <pexpert/arm64/board_config.h>
#if defined(ARM64_BOARD_CONFIG_SWEET)
#include <sys/param.h>
#include <sys/systm.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <kern/sched_prim.h>
#include <mach/thread_act.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include "giulia_platform_cpufreq.h"

#ifndef GIULIA_HAS_DISPLAY_POWER
#define GIULIA_HAS_DISPLAY_POWER 0
#endif

#if GIULIA_HAS_DISPLAY_POWER
#include "../common/giulia_input_provider.h"
static int gcf_display_is_off(void) { return giulia_display_is_off(); }
static void gcf_register_display_wake(void (*cb)(void)) { giulia_display_register_wake(cb); }
#else
static int gcf_display_is_off(void) { return 0; }
static void gcf_register_display_wake(void (*cb)(void)) { (void)cb; }
#endif

extern vm_offset_t ml_io_map(vm_offset_t, vm_size_t);
void giulia_cpufreq_init(void);
void giulia_cpufreq_boost(void);
void giulia_power_status(void);

struct gcf_domain_rt {
    vm_offset_t base;
    unsigned mapped;
    unsigned enabled;
    unsigned active;
    unsigned rows;
    unsigned target_row;
    unsigned applied_valid;
    uint32_t khz[GCF_MAX_ROWS];
};

static struct {
    int mode;
    int tsens_enabled;
    uint32_t cap_mhz;
    uint32_t cap_khz;
    uint32_t active_mask;
    unsigned state;
    unsigned thermal_level;
    unsigned target_pct;
    unsigned transitions;
    unsigned boosts;
    unsigned sleeping_need_boost;
    uint32_t boost_seq;
    uint64_t last_activity_ms;
    struct gcf_domain_rt dom[GCF_DOMAIN_COUNT];
    vm_offset_t tsens_base[GTS_CTRL_COUNT];
} gcf;

static int gcf_gov_wait_chan;

/* Strict non-writeback LDR/STR so Qualcomm Gunyah EL2 always sees ESR.ISV=1. */
static uint32_t gcf_rd(vm_offset_t base, unsigned off)
{
    uint32_t v;
    __asm__ volatile("ldr %w0, [%1]" : "=r"(v) : "r"(base + off) : "memory");
    __asm__ volatile("dmb oshld" ::: "memory");
    return v;
}

static void gcf_wr(vm_offset_t base, unsigned off, uint32_t v)
{
    __asm__ volatile("str %w0, [%1]" : : "r"(v), "r"(base + off) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

static uint64_t gcf_now_ms(void)
{
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000000ULL;
}

static uint32_t gcf_tsens_read(void *cookie, unsigned ctrl, unsigned off)
{
    (void)cookie;
    if (ctrl >= GTS_CTRL_COUNT || !gcf.tsens_base[ctrl]) return 0xffffffffu;
    return gcf_rd(gcf.tsens_base[ctrl], off);
}

static int gcf_tsens_mapped(void *cookie, unsigned ctrl)
{
    (void)cookie;
    return ctrl < GTS_CTRL_COUNT && gcf.tsens_base[ctrl] != 0;
}

static const struct gts_io gcf_tsens_io = {
    NULL,
    gcf_tsens_read,
    gcf_tsens_mapped,
};

static uint32_t gcf_active_cpu_mask(void)
{
    uint32_t mask = 1u; /* CPU0 is always active */
    const ml_topology_info_t *topo = ml_get_topology_info();
    if (topo != NULL && topo->cpus != NULL) {
        for (unsigned i = 0; i < topo->num_cpus; i++) {
            unsigned core = (topo->cpus[i].phys_id >> 8) & 0x1fu;
            mask |= (1u << core);
        }
    }
    return mask;
}

static void gcf_map_tsens(void)
{
    int enable = 1;
    PE_parse_boot_argn("giulia_tsens", &enable, sizeof(enable));
    gcf.tsens_enabled = (enable != 0);
    if (!gcf.tsens_enabled) {
        printf("GIULIA CPUFREQ: TSENS v2 disabled by giulia_tsens=0\n");
        return;
    }
    unsigned mapped = 0u;
    for (unsigned c = 0u; c < GTS_CTRL_COUNT; c++) {
        vm_offset_t base = ml_io_map((vm_offset_t)gts_sm8650_ctrls[c].tm_phys, GTS_TM_SIZE);
        gcf.tsens_base[c] = base;
        if (base) mapped++;
    }
    struct gts_snapshot snap;
    unsigned valid = gts_sample_all(&gcf_tsens_io, &snap);
    if (valid > 0u) {
        printf("GIULIA CPUFREQ: TSENS v2 ready mapped=%u/%u valid=%u/%u peak=%s%d.%dC(%s.%u:%s)\n",
            mapped, GTS_CTRL_COUNT, valid, GTS_TOTAL_SENSORS,
            gts_temp_sign(snap.peak_dc), gts_temp_whole(snap.peak_dc), gts_temp_frac(snap.peak_dc),
            gts_sm8650_ctrls[snap.peak_ctrl].name, snap.peak_sensor,
            gts_sensor_name(snap.peak_ctrl, snap.peak_sensor));
    } else {
        printf("GIULIA CPUFREQ: TSENS v2 unavailable mapped=%u/%u valid=0 (fail-safe normal)\n",
            mapped, GTS_CTRL_COUNT);
    }
}

static void gcf_apply_pct(unsigned pct, int force)
{
    for (unsigned d = 0u; d < GCF_DOMAIN_COUNT; d++) {
        struct gcf_domain_rt *rt = &gcf.dom[d];
        if (!rt->mapped || !rt->enabled || !rt->active || rt->rows == 0u) {
            continue;
        }
        unsigned row = gcf_pick_row_pct(rt->khz, rt->rows, pct, gcf.cap_khz);
        if (force || !rt->applied_valid || row != rt->target_row) {
            gcf_wr(rt->base, GCF_REG_PERF_STATE, row);
            rt->applied_valid = 1u;
            __atomic_store_n(&rt->target_row, row, __ATOMIC_RELEASE);
        }
    }
}

void giulia_cpufreq_boost(void)
{
    if (__atomic_load_n(&gcf.mode, __ATOMIC_ACQUIRE) != 3) {
        return;
    }
    __atomic_store_n(&gcf.last_activity_ms, gcf_now_ms(), __ATOMIC_RELEASE);
    __atomic_fetch_add(&gcf.boosts, 1u, __ATOMIC_RELAXED);
    __atomic_fetch_add(&gcf.boost_seq, 1u, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&gcf.sleeping_need_boost, __ATOMIC_SEQ_CST) != 0u) {
        thread_wakeup((event_t)&gcf_gov_wait_chan);
    }
}

static void gcf_panel_wake(void)
{
    giulia_cpufreq_boost();
}

static void gcf_wait_ms(unsigned ms, uint32_t seen_seq, int need_boost_wake)
{
    uint64_t deadline;
    clock_interval_to_deadline(ms, NSEC_PER_MSEC, &deadline);
    (void)assert_wait_deadline((event_t)&gcf_gov_wait_chan, THREAD_UNINT, deadline);
    if (need_boost_wake) {
        __atomic_store_n(&gcf.sleeping_need_boost, 1u, __ATOMIC_SEQ_CST);
        if (__atomic_load_n(&gcf.boost_seq, __ATOMIC_SEQ_CST) != seen_seq) {
            thread_wakeup((event_t)&gcf_gov_wait_chan);
        }
    }
    thread_block(THREAD_CONTINUE_NULL);
    if (need_boost_wake) {
        __atomic_store_n(&gcf.sleeping_need_boost, 0u, __ATOMIC_RELEASE);
    }
}

static void gcf_gov_thread(void *arg, wait_result_t result)
{
    (void)arg;
    (void)result;
    struct gcf_gov_ctx ctx;
    struct gts_snapshot snap;
    uint64_t next_tsens_ms = 0;
    int have_tsens_poll = 0;
    int32_t cached_peak_dc = GTS_TEMP_INVALID;
    int cached_tsens_valid = 0;
    unsigned prev_state = GCF_GOV_ACTIVE;
    unsigned prev_therm = GCF_THERM_NORMAL;

    gcf_gov_init(&ctx);
    gts_snapshot_reset(&snap);

    for (;;) {
        uint32_t seen_seq = __atomic_load_n(&gcf.boost_seq, __ATOMIC_ACQUIRE);
        uint64_t now_ms = gcf_now_ms();
        uint64_t last_act = __atomic_load_n(&gcf.last_activity_ms, __ATOMIC_ACQUIRE);
        int dark = gcf_display_is_off();

        if (gcf.tsens_enabled && (!have_tsens_poll || now_ms >= next_tsens_ms)) {
            unsigned valid = gts_sample_all(&gcf_tsens_io, &snap);
            cached_tsens_valid = (valid > 0u);
            cached_peak_dc = cached_tsens_valid ? snap.peak_dc : GTS_TEMP_INVALID;
            next_tsens_ms = now_ms + (dark ? GCF_THERMAL_POLL_DARK_MS : GCF_THERMAL_POLL_ON_MS);
            have_tsens_poll = 1;
        }

        struct gcf_gov_decision dec;
        gcf_gov_step(&ctx, now_ms, last_act, dark, cached_peak_dc, cached_tsens_valid, &dec);

        gcf_apply_pct(dec.target_pct, 0);

        __atomic_store_n(&gcf.state, dec.state, __ATOMIC_RELEASE);
        __atomic_store_n(&gcf.thermal_level, dec.thermal_level, __ATOMIC_RELEASE);
        __atomic_store_n(&gcf.target_pct, dec.target_pct, __ATOMIC_RELEASE);
        __atomic_store_n(&gcf.transitions, ctx.transitions, __ATOMIC_RELEASE);

        if (dec.changed && (dec.state != prev_state || dec.thermal_level != prev_therm)) {
            if (cached_tsens_valid) {
                printf("GIULIA CPUFREQ: gov %s->%s thermal=%s pct=%u dark=%d peak=%s%d.%dC\n",
                    gcf_state_name(prev_state), gcf_state_name(dec.state),
                    gcf_thermal_name(dec.thermal_level), dec.target_pct, dark,
                    gts_temp_sign(cached_peak_dc), gts_temp_whole(cached_peak_dc),
                    gts_temp_frac(cached_peak_dc));
            } else {
                printf("GIULIA CPUFREQ: gov %s->%s thermal=%s pct=%u dark=%d peak=na\n",
                    gcf_state_name(prev_state), gcf_state_name(dec.state),
                    gcf_thermal_name(dec.thermal_level), dec.target_pct, dark);
            }
            prev_state = dec.state;
            prev_therm = dec.thermal_level;
        }

        gcf_wait_ms(dec.poll_ms, seen_seq, dec.need_boost_wake);
    }
}

void giulia_cpufreq_init(void)
{
    int mode = 0;
    PE_parse_boot_argn("giulia_cpufreq", &mode, sizeof(mode));
    if (mode != 1 && mode != 2 && mode != 3) {
        __atomic_store_n(&gcf.state, GCF_GOV_DISABLED, __ATOMIC_RELEASE);
        __atomic_store_n(&gcf.mode, 0, __ATOMIC_RELEASE);
        return;
    }

    uint32_t cap_mhz = 0;
    PE_parse_boot_argn("giulia_cpufreq_max_mhz", &cap_mhz, sizeof(cap_mhz));
    uint32_t cap_khz = (cap_mhz >= 300u && cap_mhz <= 4000u) ? (cap_mhz * 1000u) : 0u;
    uint32_t active_mask = gcf_active_cpu_mask();

    gcf.cap_mhz = cap_mhz;
    gcf.cap_khz = cap_khz;
    gcf.active_mask = active_mask;

    printf("GIULIA CPUFREQ: mode=%d active_mask=%#x cap_mhz=%u\n", mode, active_mask, cap_mhz);

    for (unsigned d = 0u; d < GCF_DOMAIN_COUNT; d++) {
        const struct gcf_domain_desc *dom = &gcf_sm8650_domains[d];
        struct gcf_domain_rt *rt = &gcf.dom[d];
        rt->active = (active_mask & dom->cpu_mask) != 0;
        vm_offset_t base = ml_io_map((vm_offset_t)dom->phys, GCF_DOMAIN_SIZE);
        if (!base) {
            printf("GIULIA CPUFREQ: domain=%u (%s) map failed phys=%#llx\n",
                d, dom->name, (unsigned long long)dom->phys);
            continue;
        }
        rt->base = base;
        rt->mapped = 1u;

        uint32_t en = gcf_rd(base, GCF_REG_ENABLE);
        uint32_t state = gcf_rd(base, GCF_REG_DOMAIN_STATE);
        uint32_t perf = gcf_rd(base, GCF_REG_PERF_STATE);
        if (!(en & 1u)) {
            printf("GIULIA CPUFREQ: domain=%u (%s) disabled en=%#x\n", d, dom->name, en);
            continue;
        }
        rt->enabled = 1u;

        uint32_t raw[GCF_MAX_ROWS];
        for (unsigned r = 0u; r < GCF_MAX_ROWS; r++) {
            raw[r] = gcf_rd(base, GCF_REG_FREQ_LUT + 4u * r);
        }
        unsigned rows = gcf_parse_lut(raw, GCF_MAX_ROWS, rt->khz, GCF_MAX_ROWS);
        if (rows == 0u) {
            printf("GIULIA CPUFREQ: domain=%u (%s) empty LUT raw0=%#x\n", d, dom->name, raw[0]);
            continue;
        }
        rt->rows = rows;
        unsigned cur_row = perf < rows ? perf : (rows - 1u);
        unsigned target_row = gcf_pick_sustained_row(rt->khz, rows, cap_khz);
        __atomic_store_n(&rt->target_row, cur_row, __ATOMIC_RELEASE);

        printf("GIULIA CPUFREQ: domain=%u (%s) active=%u rows=%u cur=%u(%uMHz) "
               "min=%uMHz max=%uMHz sustained=%u(%uMHz) state=%#x\n",
            d, dom->name, rt->active, rows, perf, rt->khz[cur_row] / 1000u,
            rt->khz[0] / 1000u, rt->khz[rows - 1u] / 1000u,
            target_row, rt->khz[target_row] / 1000u, state);

        if ((mode == 2 || mode == 3) && rt->active && target_row != perf) {
            gcf_wr(base, GCF_REG_PERF_STATE, target_row);
            delay(100);
            uint32_t after_perf = gcf_rd(base, GCF_REG_PERF_STATE);
            uint32_t after_state = gcf_rd(base, GCF_REG_DOMAIN_STATE);
            rt->applied_valid = 1u;
            __atomic_store_n(&rt->target_row, target_row, __ATOMIC_RELEASE);
            printf("GIULIA CPUFREQ: domain=%u (%s) boosted row %u->%u (%uMHz) readback=%u state=%#x\n",
                d, dom->name, perf, target_row, rt->khz[target_row] / 1000u, after_perf, after_state);
        } else if (mode == 2 || mode == 3) {
            rt->applied_valid = 1u;
            __atomic_store_n(&rt->target_row, cur_row, __ATOMIC_RELEASE);
        }
    }

    gcf_map_tsens();

    if (mode == 1) {
        __atomic_store_n(&gcf.state, GCF_GOV_AUDIT, __ATOMIC_RELEASE);
        __atomic_store_n(&gcf.target_pct, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&gcf.mode, 1, __ATOMIC_RELEASE);
        return;
    }
    if (mode == 2) {
        __atomic_store_n(&gcf.state, GCF_GOV_STATIC, __ATOMIC_RELEASE);
        __atomic_store_n(&gcf.target_pct, GCF_SUSTAINED_PCT, __ATOMIC_RELEASE);
        __atomic_store_n(&gcf.mode, 2, __ATOMIC_RELEASE);
        return;
    }

    /* Mode 3: Dynamic Display/Activity-Coupled EPSS Governor + TSENS v2 guard. */
    __atomic_store_n(&gcf.last_activity_ms, gcf_now_ms(), __ATOMIC_RELEASE);
    __atomic_store_n(&gcf.state, GCF_GOV_ACTIVE, __ATOMIC_RELEASE);
    __atomic_store_n(&gcf.thermal_level, GCF_THERM_NORMAL, __ATOMIC_RELEASE);
    __atomic_store_n(&gcf.target_pct, GCF_SUSTAINED_PCT, __ATOMIC_RELEASE);
    __atomic_store_n(&gcf.mode, 3, __ATOMIC_RELEASE);

    thread_t thread;
    kern_return_t kr = kernel_thread_start(gcf_gov_thread, NULL, &thread);
    if (kr == KERN_SUCCESS) {
        thread_deallocate(thread);
        gcf_register_display_wake(gcf_panel_wake);
        printf("GIULIA CPUFREQ: dynamic governor active idle_ms=%llu warn=%d.%dC crit=%d.%dC display_hook=%d\n",
            (unsigned long long)GCF_IDLE_TIMEOUT_MS,
            gts_temp_whole(GCF_TEMP_WARN_HIGH_DC), gts_temp_frac(GCF_TEMP_WARN_HIGH_DC),
            gts_temp_whole(GCF_TEMP_CRIT_HIGH_DC), gts_temp_frac(GCF_TEMP_CRIT_HIGH_DC),
            GIULIA_HAS_DISPLAY_POWER);
    } else {
        __atomic_store_n(&gcf.state, GCF_GOV_STATIC, __ATOMIC_RELEASE);
        __atomic_store_n(&gcf.mode, 2, __ATOMIC_RELEASE);
        printf("GIULIA CPUFREQ: governor thread failed kr=%d; staying static\n", kr);
    }
}

void giulia_power_status(void)
{
    int mode = __atomic_load_n(&gcf.mode, __ATOMIC_ACQUIRE);
    int dark = gcf_display_is_off();
    if (mode == 0) {
        printf("GIULIA POWER: mode=0 state=disabled thermal=normal target_pct=0 display_off=%d cap_mhz=0 transitions=0 boosts=0\n",
            dark);
        printf("GIULIA POWER: epss=unmapped tsens=unmapped (boot with giulia_cpufreq=1|2|3)\n");
        return;
    }

    unsigned st = __atomic_load_n(&gcf.state, __ATOMIC_ACQUIRE);
    unsigned therm = __atomic_load_n(&gcf.thermal_level, __ATOMIC_ACQUIRE);
    unsigned pct = __atomic_load_n(&gcf.target_pct, __ATOMIC_ACQUIRE);
    unsigned trans = __atomic_load_n(&gcf.transitions, __ATOMIC_ACQUIRE);
    unsigned boosts = __atomic_load_n(&gcf.boosts, __ATOMIC_ACQUIRE);

    printf("GIULIA POWER: mode=%d state=%s thermal=%s target_pct=%u display_off=%d cap_mhz=%u transitions=%u boosts=%u\n",
        mode, gcf_state_name(st), gcf_thermal_name(therm), pct, dark,
        gcf.cap_mhz, trans, boosts);

    for (unsigned d = 0u; d < GCF_DOMAIN_COUNT; d++) {
        const struct gcf_domain_desc *desc = &gcf_sm8650_domains[d];
        struct gcf_domain_rt *rt = &gcf.dom[d];
        if (rt->mapped && rt->enabled && rt->rows > 0u) {
            uint32_t perf = gcf_rd(rt->base, GCF_REG_PERF_STATE);
            uint32_t dstate = gcf_rd(rt->base, GCF_REG_DOMAIN_STATE);
            unsigned cur_row = perf < rt->rows ? perf : (rt->rows - 1u);
            unsigned tgt_row = __atomic_load_n(&rt->target_row, __ATOMIC_ACQUIRE);
            if (tgt_row >= rt->rows) tgt_row = rt->rows - 1u;
            printf("GIULIA POWER: domain=%u name=%s active=%u rows=%u cur_row=%u cur_mhz=%u target_row=%u target_mhz=%u min_mhz=%u max_mhz=%u state=%#x\n",
                d, desc->name, rt->active, rt->rows, perf, rt->khz[cur_row] / 1000u,
                tgt_row, rt->khz[tgt_row] / 1000u, rt->khz[0] / 1000u,
                rt->khz[rt->rows - 1u] / 1000u, dstate);
        } else {
            printf("GIULIA POWER: domain=%u name=%s active=%u mapped=%u enabled=%u rows=%u\n",
                d, desc->name, rt->active, rt->mapped, rt->enabled, rt->rows);
        }
    }

    if (!gcf.tsens_enabled) {
        printf("GIULIA POWER: tsens=disabled mapped=0/%u ready=0 valid=0/%u\n",
            GTS_CTRL_COUNT, GTS_TOTAL_SENSORS);
        return;
    }

    struct gts_snapshot snap;
    unsigned valid = gts_sample_all(&gcf_tsens_io, &snap);
    if (valid == 0u) {
        printf("GIULIA POWER: tsens=unavailable mapped=%u/%u ready=%u valid=0/%u\n",
            snap.mapped_ctrls, GTS_CTRL_COUNT, snap.ready_ctrls, GTS_TOTAL_SENSORS);
        return;
    }

    if (snap.cpu_peak_dc != GTS_TEMP_INVALID) {
        printf("GIULIA POWER: tsens=ok mapped=%u/%u ready=%u valid=%u/%u peak=%s%d.%dC(%s.%u:%s) cpu_peak=%s%d.%dC\n",
            snap.mapped_ctrls, GTS_CTRL_COUNT, snap.ready_ctrls, valid, GTS_TOTAL_SENSORS,
            gts_temp_sign(snap.peak_dc), gts_temp_whole(snap.peak_dc), gts_temp_frac(snap.peak_dc),
            gts_sm8650_ctrls[snap.peak_ctrl].name, snap.peak_sensor,
            gts_sensor_name(snap.peak_ctrl, snap.peak_sensor),
            gts_temp_sign(snap.cpu_peak_dc), gts_temp_whole(snap.cpu_peak_dc), gts_temp_frac(snap.cpu_peak_dc));
    } else {
        printf("GIULIA POWER: tsens=ok mapped=%u/%u ready=%u valid=%u/%u peak=%s%d.%dC(%s.%u:%s) cpu_peak=na\n",
            snap.mapped_ctrls, GTS_CTRL_COUNT, snap.ready_ctrls, valid, GTS_TOTAL_SENSORS,
            gts_temp_sign(snap.peak_dc), gts_temp_whole(snap.peak_dc), gts_temp_frac(snap.peak_dc),
            gts_sm8650_ctrls[snap.peak_ctrl].name, snap.peak_sensor,
            gts_sensor_name(snap.peak_ctrl, snap.peak_sensor));
    }

    for (unsigned c = 0u; c < GTS_CTRL_COUNT; c++) {
        unsigned scount = gts_sm8650_ctrls[c].sensor_count;
        for (unsigned base_s = 0u; base_s < scount; base_s += 5u) {
            unsigned end_s = base_s + 5u;
            if (end_s > scount) end_s = scount;
            char line[224];
            size_t pos = 0;
            int n = snprintf(line, sizeof(line), "GIULIA POWER: %s[%u..%u]",
                gts_sm8650_ctrls[c].name, base_s, end_s - 1u);
            if (n > 0 && (size_t)n < sizeof(line)) pos = (size_t)n;
            unsigned any = 0u;
            for (unsigned s = base_s; s < end_s; s++) {
                if (!snap.valid[c][s]) continue;
                any = 1u;
                if (pos + 1u >= sizeof(line)) break;
                int32_t dc = snap.temp_dc[c][s];
                n = snprintf(line + pos, sizeof(line) - pos, " %s=%s%d.%dC",
                    gts_sensor_name(c, s), gts_temp_sign(dc),
                    gts_temp_whole(dc), gts_temp_frac(dc));
                if (n > 0 && (size_t)n < sizeof(line) - pos) {
                    pos += (size_t)n;
                } else {
                    pos = sizeof(line) - 1u;
                    break;
                }
            }
            if (any) {
                printf("%s\n", line);
            }
        }
    }
}
#endif
