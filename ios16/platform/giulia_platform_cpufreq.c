/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Opt-in SM8650 EPSS CPU frequency inspector, sustained boost, Wave 2 dynamic
 * display/activity-coupled governor, SM8650 TSENS v2 thermal guard, and COM7
 * power.status telemetry.
 *   giulia_cpufreq=0 (default): untouched, zero MMIO mappings or accesses.
 *   giulia_cpufreq=1: read-only EPSS LUT + TSENS v2 audit.
 *   giulia_cpufreq=2: static ~80% max sustained OPP boost (+ optional cap).
 *   giulia_cpufreq=3: dynamic display/activity-coupled EPSS governor with
 *                     screen-off floor (row 0), Prime CL3 gating, 1.5s idle
 *                     step-down (~50%), <5ms wake-boost hook, TSENS v2 3-tier
 *                     thermal guard (75/85/92 C), and opt-in giulia_core_idle=0|1|2
 *                     standby/PSCI telemetry.
 */
#include <pexpert/arm64/board_config.h>
#if defined(ARM64_BOARD_CONFIG_SWEET)
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/errno.h>
#include <sys/sysctl.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <kern/sched_prim.h>
#include <mach/thread_act.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include "giulia_platform_cpufreq.h"
#include "giulia_idle_power.h"

#ifndef GIULIA_HAS_DISPLAY_POWER
#define GIULIA_HAS_DISPLAY_POWER 0
#endif

#if GIULIA_HAS_DISPLAY_POWER
#include "../common/giulia_input_provider.h"
static int gcf_display_is_off(void) { return giulia_display_is_off(); }
static void gcf_register_display_power_state(void (*cb)(int)) { giulia_display_register_power_state(cb); }
#else
static int gcf_display_is_off(void) { return 0; }
static void gcf_register_display_power_state(void (*cb)(int)) { (void)cb; }
#endif

extern vm_offset_t ml_io_map(vm_offset_t, vm_size_t);
void giulia_cpufreq_init(void);
void giulia_cpufreq_boost(void);
int giulia_cpufreq_set_profile(unsigned profile);
unsigned giulia_cpufreq_get_profile(void);
void giulia_power_on_display_state(int display_on);
void giulia_power_status(void);
int giulia_power_terminal(const char *cmd);
int giulia_idle_format_status(char *buf, size_t size);
void giulia_idle_status(void);
int giulia_idle_ret_probe(void);
int giulia_idle_format_probe(char *buf, size_t size);
int giulia_idle_terminal(const char *cmd);
int giulia_cpu_enter_idle(unsigned cpu);
int32_t giulia_thermal_get_cached_peak_dc(void);
int32_t giulia_thermal_get_cached_aoss_dc(void);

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
    unsigned profile;
    unsigned transitions;
    unsigned boosts;
    unsigned sleeping_wait;
    unsigned sleeping_need_boost;
    uint32_t boost_seq;
    uint32_t display_seq;
    uint32_t profile_seq;
    uint64_t last_activity_ms;
    uint64_t wake_req_ns;
    unsigned tsens_cache_valid;
    int32_t cached_peak_dc;
    int32_t cached_aoss_dc;
    unsigned idle_lock;
    unsigned idle_ready;
    struct gip_state idle;
    struct gcf_domain_rt dom[GCF_DOMAIN_COUNT];
    vm_offset_t tsens_base[GTS_CTRL_COUNT];
} gcf = {
    .profile = GCF_PROFILE_BALANCED,
};

static int gcf_gov_wait_chan;

static void gcf_idle_lock(void)
{
    while (__atomic_exchange_n(&gcf.idle_lock, 1u, __ATOMIC_ACQUIRE) != 0u) {
#if defined(__aarch64__)
        __asm__ volatile("yield" ::: "memory");
#endif
    }
}

static void gcf_idle_unlock(void)
{
    __atomic_store_n(&gcf.idle_lock, 0u, __ATOMIC_RELEASE);
}

static int64_t gcf_psci_smc(void *ctx, uint64_t fn, uint64_t a0, uint64_t a1, uint64_t a2)
{
    (void)ctx;
#if defined(__aarch64__)
    register uint64_t x0 __asm__("x0") = fn;
    register uint64_t x1 __asm__("x1") = a0;
    register uint64_t x2 __asm__("x2") = a1;
    register uint64_t x3 __asm__("x3") = a2;
    __asm__ volatile("smc #0"
        : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3)
        :
        : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11",
          "x12", "x13", "x14", "x15", "x16", "x17", "cc", "memory");
    return (int64_t)(int32_t)(uint32_t)x0;
#else
    (void)fn; (void)a0; (void)a1; (void)a2;
    return -1;
#endif
}

static void gcf_cpu_wfi(void *ctx)
{
    (void)ctx;
#if defined(__aarch64__)
    __asm__ volatile("dsb sy\nwfi" ::: "memory");
#endif
}

static const struct gip_psci_ops gcf_psci_ops = {
    NULL,
    gcf_psci_smc,
    gcf_cpu_wfi,
};

static unsigned gcf_current_cpu_index(void)
{
#if defined(__aarch64__)
    uint64_t mpidr = 0ULL;
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
    return (unsigned)((mpidr >> 8) & 0x7u);
#else
    return 0u;
#endif
}

/* Bounded shallow PSCI CPU_SUSPEND(StateType=0) probe with local virtual timer
 * wakeup (2 ms default). Saves & restores CNTV_CVAL_EL0 / CNTV_CTL_EL0 with
 * IRQs masked so XNU's rtclock never loses or duplicates a timer tick. */
static int64_t gcf_timed_psci_suspend(void *ctx, uint32_t func_id, uint32_t power_state,
                                      uint32_t wake_ms, uint64_t *elapsed_us)
{
    (void)ctx;
    if (elapsed_us) *elapsed_us = 0ULL;
    if ((power_state & (1u << 30)) != 0u || wake_ms < GIP_RET_PROBE_MIN_MS ||
        wake_ms > GIP_RET_PROBE_MAX_MS) {
        return (int64_t)GIP_PSCI_RET_INVALID_PARAMS;
    }
#if defined(__aarch64__)
    uint64_t freq = 0ULL;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
    if (freq == 0ULL) {
        return (int64_t)GIP_PSCI_RET_NOT_SUPPORTED;
    }

    boolean_t prev_irq = ml_set_interrupts_enabled(FALSE);
    uint64_t orig_ctl = 0ULL, orig_cval = 0ULL, t0 = 0ULL, t1 = 0ULL;
    __asm__ volatile("mrs %0, cntv_ctl_el0" : "=r"(orig_ctl));
    __asm__ volatile("mrs %0, cntv_cval_el0" : "=r"(orig_cval));
    __asm__ volatile("isb\nmrs %0, cntvct_el0" : "=r"(t0));

    uint64_t delta = (freq * (uint64_t)wake_ms) / 1000ULL;
    if (delta == 0ULL) delta = 1ULL;
    uint64_t target_cval = t0 + delta;
    int rearmed = 0;
    if ((orig_ctl & 1ULL) == 0ULL || (orig_ctl & 2ULL) != 0ULL || target_cval < orig_cval) {
        __asm__ volatile("msr cntv_cval_el0, %0" : : "r"(target_cval) : "memory");
        __asm__ volatile("msr cntv_ctl_el0, %0" : : "r"(1ULL) : "memory");
        __asm__ volatile("isb" ::: "memory");
        rearmed = 1;
    }
    __asm__ volatile("dsb sy" ::: "memory");

    int64_t rc = gcf_psci_smc(NULL, (uint64_t)func_id, (uint64_t)power_state, 0ULL, 0ULL);

    __asm__ volatile("isb\nmrs %0, cntvct_el0" : "=r"(t1));
    if (rearmed) {
        __asm__ volatile("msr cntv_cval_el0, %0" : : "r"(orig_cval) : "memory");
        __asm__ volatile("msr cntv_ctl_el0, %0" : : "r"(orig_ctl) : "memory");
        __asm__ volatile("isb" ::: "memory");
    }
    (void)ml_set_interrupts_enabled(prev_irq);

    if (elapsed_us) {
        *elapsed_us = (t1 > t0) ? (((t1 - t0) * 1000000ULL) / freq) : 0ULL;
    }
    return rc;
#else
    (void)func_id;
    return (int64_t)GIP_PSCI_RET_NOT_SUPPORTED;
#endif
}

static const struct gip_ret_probe_ops gcf_ret_probe_ops = {
    NULL,
    gcf_timed_psci_suspend,
};

static int gcf_streq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *b) {
        if (*a++ != *b++) return 0;
    }
    return *a == *b;
}

static void gcf_update_tsens_cache(const struct gts_snapshot *snap, unsigned valid)
{
    if (!snap || valid == 0u) {
        __atomic_store_n(&gcf.cached_peak_dc, GTS_TEMP_INVALID, __ATOMIC_RELEASE);
        __atomic_store_n(&gcf.cached_aoss_dc, GTS_TEMP_INVALID, __ATOMIC_RELEASE);
        __atomic_store_n(&gcf.tsens_cache_valid, 0u, __ATOMIC_RELEASE);
        return;
    }
    /* Compute minimum valid AOSS sensor (tsens0[0], tsens1[0], tsens2[0]). */
    int32_t aoss_min = GTS_TEMP_INVALID;
    for (unsigned c = 0u; c < GTS_CTRL_COUNT; c++) {
        if (snap->valid[c][0]) {
            int32_t dc = snap->temp_dc[c][0];
            if (aoss_min == GTS_TEMP_INVALID || dc < aoss_min) {
                aoss_min = dc;
            }
        }
    }
    __atomic_store_n(&gcf.cached_peak_dc, snap->peak_dc, __ATOMIC_RELEASE);
    __atomic_store_n(&gcf.cached_aoss_dc, aoss_min, __ATOMIC_RELEASE);
    __atomic_store_n(&gcf.tsens_cache_valid, 1u, __ATOMIC_RELEASE);
}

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

static uint64_t gcf_now_ns(void)
{
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns;
}

static uint64_t gcf_now_ms(void)
{
    return gcf_now_ns() / 1000000ULL;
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
    gcf_update_tsens_cache(&snap, valid);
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
    struct gip_state snap;
    gcf_idle_lock();
    snap = gcf.idle;
    gcf_idle_unlock();

    for (unsigned d = 0u; d < GCF_DOMAIN_COUNT; d++) {
        struct gcf_domain_rt *rt = &gcf.dom[d];
        if (!rt->mapped || !rt->enabled || !rt->active || rt->rows == 0u) {
            continue;
        }
        unsigned dom_pct = gip_domain_target_pct(&snap, d, pct);
        unsigned row = gcf_pick_row_pct(rt->khz, rt->rows, dom_pct, gcf.cap_khz);
        if (force || !rt->applied_valid || row != rt->target_row) {
            gcf_wr(rt->base, GCF_REG_PERF_STATE, row);
            rt->applied_valid = 1u;
            __atomic_store_n(&rt->target_row, row, __ATOMIC_RELEASE);
        }
    }
}

unsigned giulia_cpufreq_get_profile(void)
{
    unsigned p = __atomic_load_n(&gcf.profile, __ATOMIC_ACQUIRE);
    return gcf_profile_clamp(p);
}

int giulia_cpufreq_set_profile(unsigned profile)
{
    if (!gcf_profile_valid(profile)) {
        return -1;
    }
    unsigned prev = gcf_profile_clamp(__atomic_exchange_n(&gcf.profile, profile, __ATOMIC_ACQ_REL));
    if (prev != profile) {
        printf("GIULIA CPUFREQ: profile %s->%s\n",
            gcf_profile_name(prev), gcf_profile_name(profile));
    }

    int mode = __atomic_load_n(&gcf.mode, __ATOMIC_ACQUIRE);
    if (mode == 2) {
        uint32_t act_pct = GCF_BALANCED_ACTIVE_PCT;
        gcf_profile_ceilings(profile, &act_pct, NULL);
        unsigned apply_pct = (unsigned)act_pct;
        if (gcf.tsens_enabled) {
            struct gts_snapshot snap;
            unsigned valid = gts_sample_all(&gcf_tsens_io, &snap);
            gcf_update_tsens_cache(&snap, valid);
            if (valid > 0u) {
                unsigned therm = gcf_thermal_update(
                    __atomic_load_n(&gcf.thermal_level, __ATOMIC_ACQUIRE),
                    snap.peak_dc, 1);
                unsigned tcap = gcf_thermal_cap_pct(therm);
                __atomic_store_n(&gcf.thermal_level, therm, __ATOMIC_RELEASE);
                if (tcap < apply_pct) {
                    apply_pct = tcap;
                }
            }
        }
        gcf_apply_pct(apply_pct, 0);
        __atomic_store_n(&gcf.target_pct, apply_pct, __ATOMIC_RELEASE);
    } else if (mode == 3) {
        __atomic_fetch_add(&gcf.profile_seq, 1u, __ATOMIC_SEQ_CST);
        if (__atomic_load_n(&gcf.sleeping_wait, __ATOMIC_SEQ_CST) != 0u) {
            thread_wakeup((event_t)&gcf_gov_wait_chan);
        }
    }
    return 0;
}

static int
sysctl_giulia_cpu_profile(struct sysctl_oid *oidp, void *arg1, int arg2,
                          struct sysctl_req *req)
{
    (void)arg1;
    (void)arg2;
    int val = (int)giulia_cpufreq_get_profile();
    int err = sysctl_handle_int(oidp, &val, 0, req);
    if (err != 0 || req->newptr == USER_ADDR_NULL) {
        return err;
    }
    if (val < 0 || val >= (int)GCF_PROFILE_COUNT) {
        return EINVAL;
    }
    return giulia_cpufreq_set_profile((unsigned)val) == 0 ? 0 : EINVAL;
}

SYSCTL_PROC(_hw, OID_AUTO, giulia_cpu_profile,
    CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    NULL, 0, sysctl_giulia_cpu_profile, "I",
    "SM8650 EPSS CPU performance profile (0=eco, 1=balanced, 2=perf)");

void giulia_cpufreq_boost(void)
{
    if (__atomic_load_n(&gcf.mode, __ATOMIC_ACQUIRE) != 3) {
        return;
    }
    /* Pause high-rate boost wakeups while OLED display is in standby OFF. */
    if (gcf_display_is_off()) {
        return;
    }
    int paused = 0;
    gcf_idle_lock();
    paused = gip_should_pause_boost(&gcf.idle);
    gcf_idle_unlock();
    if (paused) {
        return;
    }
    __atomic_store_n(&gcf.last_activity_ms, gcf_now_ms(), __ATOMIC_RELEASE);
    __atomic_fetch_add(&gcf.boosts, 1u, __ATOMIC_RELAXED);
    __atomic_fetch_add(&gcf.boost_seq, 1u, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&gcf.sleeping_need_boost, __ATOMIC_SEQ_CST) != 0u) {
        thread_wakeup((event_t)&gcf_gov_wait_chan);
    }
}

void giulia_power_on_display_state(int display_on)
{
    uint64_t now_ns = gcf_now_ns();
    uint64_t now_ms = now_ns / 1000000ULL;
    int changed = 0;

    gcf_idle_lock();
    if (!gcf.idle_ready) {
        gip_init(&gcf.idle, (unsigned)GIP_IDLE_DISABLED);
        gcf.idle_ready = 1u;
    }
    changed = gip_on_display_state(&gcf.idle, display_on, now_ms);
    gcf_idle_unlock();

    if (display_on != 0) {
        __atomic_store_n(&gcf.wake_req_ns, now_ns, __ATOMIC_RELEASE);
        __atomic_store_n(&gcf.last_activity_ms, now_ms, __ATOMIC_RELEASE);
        __atomic_fetch_add(&gcf.boosts, 1u, __ATOMIC_RELAXED);
        __atomic_fetch_add(&gcf.boost_seq, 1u, __ATOMIC_SEQ_CST);
    } else {
        __atomic_store_n(&gcf.wake_req_ns, 0ULL, __ATOMIC_RELEASE);
    }

    if (changed || display_on != 0) {
        __atomic_fetch_add(&gcf.display_seq, 1u, __ATOMIC_SEQ_CST);
        if (__atomic_load_n(&gcf.sleeping_wait, __ATOMIC_SEQ_CST) != 0u) {
            thread_wakeup((event_t)&gcf_gov_wait_chan);
        }
    }
}

static void gcf_wait_ms(unsigned ms, uint32_t seen_boost_seq,
                        uint32_t seen_disp_seq, uint32_t seen_prof_seq,
                        int need_boost_wake)
{
    uint64_t deadline;
    clock_interval_to_deadline(ms, NSEC_PER_MSEC, &deadline);
    (void)assert_wait_deadline((event_t)&gcf_gov_wait_chan, THREAD_UNINT, deadline);
    __atomic_store_n(&gcf.sleeping_wait, 1u, __ATOMIC_SEQ_CST);
    if (need_boost_wake) {
        __atomic_store_n(&gcf.sleeping_need_boost, 1u, __ATOMIC_SEQ_CST);
    }
    if (__atomic_load_n(&gcf.display_seq, __ATOMIC_SEQ_CST) != seen_disp_seq ||
        __atomic_load_n(&gcf.profile_seq, __ATOMIC_SEQ_CST) != seen_prof_seq ||
        (need_boost_wake &&
         __atomic_load_n(&gcf.boost_seq, __ATOMIC_SEQ_CST) != seen_boost_seq)) {
        thread_wakeup((event_t)&gcf_gov_wait_chan);
    }
    thread_block(THREAD_CONTINUE_NULL);
    __atomic_store_n(&gcf.sleeping_wait, 0u, __ATOMIC_RELEASE);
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
        uint32_t seen_disp = __atomic_load_n(&gcf.display_seq, __ATOMIC_ACQUIRE);
        uint32_t seen_prof = __atomic_load_n(&gcf.profile_seq, __ATOMIC_ACQUIRE);
        uint64_t now_ms = gcf_now_ms();
        uint64_t last_act = __atomic_load_n(&gcf.last_activity_ms, __ATOMIC_ACQUIRE);
        unsigned cur_prof = giulia_cpufreq_get_profile();
        int dark = gcf_display_is_off();

        gcf_idle_lock();
        if (dark != (int)gcf.idle.display_off) {
            (void)gip_on_display_state(&gcf.idle, dark ? 0 : 1, now_ms);
        }
        gcf_idle_unlock();

        if (gcf.tsens_enabled && (!have_tsens_poll || now_ms >= next_tsens_ms)) {
            unsigned valid = gts_sample_all(&gcf_tsens_io, &snap);
            cached_tsens_valid = (valid > 0u);
            cached_peak_dc = cached_tsens_valid ? snap.peak_dc : GTS_TEMP_INVALID;
            gcf_update_tsens_cache(&snap, valid);
            next_tsens_ms = now_ms + (dark ? GCF_THERMAL_POLL_DARK_MS : GCF_THERMAL_POLL_ON_MS);
            have_tsens_poll = 1;
        }

        struct gcf_gov_decision dec;
        gcf_gov_step_profile(&ctx, now_ms, last_act, dark, cached_peak_dc,
            cached_tsens_valid, cur_prof, &dec);

        gcf_idle_lock();
        gip_update_prime_gate(&gcf.idle,
            (dec.state == GCF_GOV_IDLE || dec.state == GCF_GOV_DARK) ? 1 : 0, now_ms);
        gcf_idle_unlock();

        gcf_apply_pct(dec.target_pct, 0);

        if (!dark) {
            uint64_t wake_ns = __atomic_exchange_n(&gcf.wake_req_ns, 0ULL, __ATOMIC_ACQ_REL);
            if (wake_ns != 0ULL) {
                uint64_t done_ns = gcf_now_ns();
                uint64_t lat_us = done_ns > wake_ns ? (done_ns - wake_ns) / 1000ULL : 0ULL;
                gcf_idle_lock();
                gcf.idle.last_wake_latency_us = lat_us;
                gcf_idle_unlock();
            }
        }

        __atomic_store_n(&gcf.state, dec.state, __ATOMIC_RELEASE);
        __atomic_store_n(&gcf.thermal_level, dec.thermal_level, __ATOMIC_RELEASE);
        __atomic_store_n(&gcf.target_pct, dec.target_pct, __ATOMIC_RELEASE);
        __atomic_store_n(&gcf.transitions, ctx.transitions, __ATOMIC_RELEASE);

        if (dec.changed && (dec.state != prev_state || dec.thermal_level != prev_therm)) {
            if (cached_tsens_valid) {
                printf("GIULIA CPUFREQ: gov %s->%s profile=%s thermal=%s pct=%u dark=%d peak=%s%d.%dC\n",
                    gcf_state_name(prev_state), gcf_state_name(dec.state),
                    gcf_profile_name(dec.profile),
                    gcf_thermal_name(dec.thermal_level), dec.target_pct, dark,
                    gts_temp_sign(cached_peak_dc), gts_temp_whole(cached_peak_dc),
                    gts_temp_frac(cached_peak_dc));
            } else {
                printf("GIULIA CPUFREQ: gov %s->%s profile=%s thermal=%s pct=%u dark=%d peak=na\n",
                    gcf_state_name(prev_state), gcf_state_name(dec.state),
                    gcf_profile_name(dec.profile),
                    gcf_thermal_name(dec.thermal_level), dec.target_pct, dark);
            }
            prev_state = dec.state;
            prev_therm = dec.thermal_level;
        }

        gcf_wait_ms(dec.poll_ms, seen_seq, seen_disp, seen_prof, dec.need_boost_wake);
    }
}

void giulia_cpufreq_init(void)
{
    int mode = 0;
    PE_parse_boot_argn("giulia_cpufreq", &mode, sizeof(mode));
    int core_idle = 0;
    PE_parse_boot_argn("giulia_core_idle", &core_idle, sizeof(core_idle));
    unsigned req_idle = (core_idle == 1 || core_idle == 2) ? (unsigned)core_idle : 0u;

    struct gip_state idle_init;
    gip_init(&idle_init, req_idle);
    if (mode == 1 || mode == 2 || mode == 3 || req_idle != 0u) {
        (void)gip_probe_psci(&idle_init, &gcf_psci_ops);
    }

    gcf_idle_lock();
    gcf.idle = idle_init;
    gcf.idle_ready = 1u;
    gcf_idle_unlock();
    __atomic_store_n(&gcf.tsens_cache_valid, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&gcf.cached_peak_dc, GTS_TEMP_INVALID, __ATOMIC_RELEASE);
    __atomic_store_n(&gcf.cached_aoss_dc, GTS_TEMP_INVALID, __ATOMIC_RELEASE);

    if (mode != 1 && mode != 2 && mode != 3) {
        if (req_idle != 0u) {
            giulia_idle_status();
        }
        __atomic_store_n(&gcf.state, GCF_GOV_DISABLED, __ATOMIC_RELEASE);
        __atomic_store_n(&gcf.mode, 0, __ATOMIC_RELEASE);
        return;
    }

    giulia_idle_status();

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
        gcf_register_display_power_state(giulia_power_on_display_state);
        printf("GIULIA CPUFREQ: dynamic governor active idle_ms=%llu warn=%d.%dC crit=%d.%dC emerg=%d.%dC core_idle=%u display_hook=%d\n",
            (unsigned long long)GCF_IDLE_TIMEOUT_MS,
            gts_temp_whole(GCF_TEMP_WARN_HIGH_DC), gts_temp_frac(GCF_TEMP_WARN_HIGH_DC),
            gts_temp_whole(GCF_TEMP_CRIT_HIGH_DC), gts_temp_frac(GCF_TEMP_CRIT_HIGH_DC),
            gts_temp_whole(GCF_TEMP_EMERG_HIGH_DC), gts_temp_frac(GCF_TEMP_EMERG_HIGH_DC),
            req_idle, GIULIA_HAS_DISPLAY_POWER);
    } else {
        __atomic_store_n(&gcf.state, GCF_GOV_STATIC, __ATOMIC_RELEASE);
        __atomic_store_n(&gcf.mode, 2, __ATOMIC_RELEASE);
        printf("GIULIA CPUFREQ: governor thread failed kr=%d; staying static\n", kr);
    }
}

void giulia_power_status(void)
{
    int mode = __atomic_load_n(&gcf.mode, __ATOMIC_ACQUIRE);
    unsigned prof = giulia_cpufreq_get_profile();
    int dark = gcf_display_is_off();
    if (mode == 0) {
        printf("GIULIA POWER: mode=0 state=disabled profile=%s thermal=normal target_pct=0 display_off=%d cap_mhz=0 transitions=0 boosts=0\n",
            gcf_profile_name(prof), dark);
        printf("GIULIA POWER: epss=unmapped tsens=unmapped (boot with giulia_cpufreq=1|2|3)\n");
        return;
    }

    unsigned st = __atomic_load_n(&gcf.state, __ATOMIC_ACQUIRE);
    unsigned therm = __atomic_load_n(&gcf.thermal_level, __ATOMIC_ACQUIRE);
    unsigned pct = __atomic_load_n(&gcf.target_pct, __ATOMIC_ACQUIRE);
    unsigned trans = __atomic_load_n(&gcf.transitions, __ATOMIC_ACQUIRE);
    unsigned boosts = __atomic_load_n(&gcf.boosts, __ATOMIC_ACQUIRE);

    printf("GIULIA POWER: mode=%d state=%s profile=%s thermal=%s target_pct=%u display_off=%d cap_mhz=%u transitions=%u boosts=%u\n",
        mode, gcf_state_name(st), gcf_profile_name(prof), gcf_thermal_name(therm), pct, dark,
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
    giulia_idle_status();
}

int32_t giulia_thermal_get_cached_peak_dc(void)
{
    if (__atomic_load_n(&gcf.tsens_cache_valid, __ATOMIC_ACQUIRE) == 0u) {
        return GTS_TEMP_INVALID;
    }
    return __atomic_load_n(&gcf.cached_peak_dc, __ATOMIC_ACQUIRE);
}

int32_t giulia_thermal_get_cached_aoss_dc(void)
{
    if (__atomic_load_n(&gcf.tsens_cache_valid, __ATOMIC_ACQUIRE) == 0u) {
        return GTS_TEMP_INVALID;
    }
    return __atomic_load_n(&gcf.cached_aoss_dc, __ATOMIC_ACQUIRE);
}

int giulia_cpu_enter_idle(unsigned cpu)
{
    if (cpu >= GIP_MAX_CPUS) return -1;
    unsigned eff_mode = 0u, ret_ok = 0u;
    uint32_t fn = 0u, param = 0u;

    gcf_idle_lock();
    if (gcf.idle_ready) {
        eff_mode = gcf.idle.effective_mode;
        ret_ok = gcf.idle.psci.retention_allowed;
        fn = gcf.idle.psci.suspend_func_id;
        param = gcf.idle.psci.retention_param;
    }
    gcf_idle_unlock();

    if (eff_mode == (unsigned)GIP_IDLE_PSCI_RETENTION && ret_ok && fn != 0u) {
        int64_t rc = gcf_psci_smc(NULL, (uint64_t)fn, (uint64_t)param, 0ULL, 0ULL);
        if (rc == 0) {
            __atomic_fetch_add(&gcf.idle.retention_entries[cpu], 1ULL, __ATOMIC_RELAXED);
            return 1;
        }
        __atomic_fetch_add(&gcf.idle.retention_errors[cpu], 1ULL, __ATOMIC_RELAXED);
    }
    gcf_cpu_wfi(NULL);
    __atomic_fetch_add(&gcf.idle.wfi_entries[cpu], 1ULL, __ATOMIC_RELAXED);
    return 0;
}

int giulia_idle_format_status(char *buf, size_t size)
{
    if (!buf || size == 0u) return -1;
    struct gip_state snap;
    unsigned need_probe = 0u;

    gcf_idle_lock();
    if (!gcf.idle_ready) {
        gip_init(&gcf.idle, (unsigned)GIP_IDLE_DISABLED);
        gcf.idle_ready = 1u;
    }
    snap = gcf.idle;
    need_probe = (snap.psci.probed == 0u) ? 1u : 0u;
    gcf_idle_unlock();

    if (need_probe) {
        (void)gip_probe_psci(&snap, &gcf_psci_ops);
        gcf_idle_lock();
        if (!gcf.idle.psci.probed) {
            gcf.idle.psci = snap.psci;
            gcf.idle.effective_mode = snap.effective_mode;
        }
        snap = gcf.idle;
        gcf_idle_unlock();
    }
    for (unsigned i = 0u; i < GIP_MAX_CPUS; i++) {
        snap.wfi_entries[i] = __atomic_load_n(&gcf.idle.wfi_entries[i], __ATOMIC_RELAXED);
        snap.retention_entries[i] = __atomic_load_n(&gcf.idle.retention_entries[i], __ATOMIC_RELAXED);
        snap.retention_errors[i] = __atomic_load_n(&gcf.idle.retention_errors[i], __ATOMIC_RELAXED);
    }
    return gip_format_status(&snap, gcf_now_ms(), buf, size);
}

void giulia_idle_status(void)
{
    char line[360];
    if (giulia_idle_format_status(line, sizeof(line)) > 0) {
        printf("%s\n", line);
    }
}

int giulia_idle_format_probe(char *buf, size_t size)
{
    if (!buf || size == 0u) return -1;
    struct gip_ret_probe_result res;
    gcf_idle_lock();
    if (!gcf.idle_ready) {
        gip_init(&gcf.idle, (unsigned)GIP_IDLE_DISABLED);
        gcf.idle_ready = 1u;
    }
    res = gcf.idle.ret_probe;
    gcf_idle_unlock();
    return gip_format_probe_result(&res, buf, size);
}

int giulia_idle_ret_probe(void)
{
    int debug_en = 0;
    PE_parse_boot_argn("giulia_debug", &debug_en, sizeof(debug_en));

    struct gip_state local;
    unsigned need_psci_probe = 0u;
    gcf_idle_lock();
    if (!gcf.idle_ready) {
        int core_idle = 0;
        PE_parse_boot_argn("giulia_core_idle", &core_idle, sizeof(core_idle));
        unsigned req = (core_idle == 1 || core_idle == 2) ? (unsigned)core_idle : 0u;
        gip_init(&gcf.idle, req);
        gcf.idle_ready = 1u;
    }
    local = gcf.idle;
    need_psci_probe = (local.psci.probed == 0u) ? 1u : 0u;
    gcf_idle_unlock();

    if (need_psci_probe) {
        (void)gip_probe_psci(&local, &gcf_psci_ops);
    }

    unsigned cpu = gcf_current_cpu_index();
    struct gip_ret_probe_result res;
    int verified = gip_run_retention_probe(&local, cpu, debug_en == 1,
        GIP_RET_PROBE_WAKE_MS, &gcf_ret_probe_ops, &res);

    gcf_idle_lock();
    if (!gcf.idle.psci.probed && local.psci.probed) {
        gcf.idle.psci = local.psci;
        gcf.idle.effective_mode = local.effective_mode;
    }
    if (verified) {
        gcf.idle.psci.retention_param = local.psci.retention_param;
    }
    gcf.idle.ret_probe = res;
    gcf_idle_unlock();

    if (res.allowed) {
        if (verified) {
            __atomic_fetch_add(&gcf.idle.retention_entries[cpu], 1ULL, __ATOMIC_RELAXED);
        } else {
            __atomic_fetch_add(&gcf.idle.retention_errors[cpu], 1ULL, __ATOMIC_RELAXED);
        }
    }

    char line[256];
    if (gip_format_probe_result(&res, line, sizeof(line)) > 0) {
        printf("%s\n", line);
    }
    return verified;
}

int giulia_power_terminal(const char *cmd)
{
    unsigned next_profile;
    if (gcf_streq(cmd, "power.profile.eco")) {
        next_profile = (unsigned)GCF_PROFILE_ECO;
    } else if (gcf_streq(cmd, "power.profile.balanced")) {
        next_profile = (unsigned)GCF_PROFILE_BALANCED;
    } else if (gcf_streq(cmd, "power.profile.perf")) {
        next_profile = (unsigned)GCF_PROFILE_PERF;
    } else {
        return 0;
    }
    if (giulia_cpufreq_set_profile(next_profile) == 0) {
        uint32_t act_pct = 0u, idle_pct = 0u;
        gcf_profile_ceilings(next_profile, &act_pct, &idle_pct);
        printf("GIULIA POWER: profile=%s active_pct=%u idle_pct=%u mode=%d\n",
            gcf_profile_name(next_profile), (unsigned)act_pct, (unsigned)idle_pct,
            __atomic_load_n(&gcf.mode, __ATOMIC_ACQUIRE));
    }
    return 1;
}

int giulia_idle_terminal(const char *cmd)
{
    if (gcf_streq(cmd, "idle.status")) {
        giulia_idle_status();
        return 1;
    }
    if (gcf_streq(cmd, "idle.ret.probe")) {
        (void)giulia_idle_ret_probe();
        return 1;
    }
    return 0;
}
#endif
