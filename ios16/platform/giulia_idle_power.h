/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SM8650 (OnePlus Ace 5 / giulia) Standby Power, OLED-Off EPSS Floor,
 * Prime Cluster (CL3/CPU7) Gating & Safe PSCI Idle Capability Telemetry.
 *
 * Hardware provenance (Ace 5 runtime.dtb /soc/psci & /idle-states):
 *   - /soc/psci: compatible = "arm,psci-1.0", method = "smc"
 *   - /idle-states: silver/gold/gold-plus rail-pc = 0x40000004 (Extended StateID,
 *     bit 30 = StateType PowerDown, local-timer-stop); cluster-d4 = 0x41000044.
 *   - Because 0x40000004 stops the local architected timer, we NEVER enter
 *     PowerDown blindly; opt-in giulia_core_idle=2 uses StateType=0 (retention)
 *     ONLY after read-only PSCI_FEATURES(CPU_SUSPEND) confirms support.
 *
 * Pure integer C11/C++ header (-mgeneral-regs-only, zero FP, zero stdio).
 */
#ifndef GIULIA_IDLE_POWER_H
#define GIULIA_IDLE_POWER_H
#include <stdint.h>
#include <stddef.h>

#define GIP_MAX_CPUS                8u
#define GIP_DOMAIN_SILVER           0u
#define GIP_DOMAIN_GOLDH            1u
#define GIP_DOMAIN_PRIME            2u  /* CL3 / CPU7 (prime-x4 @ 0x17d93000) */
#define GIP_DOMAIN_GOLDL            3u

/* ARM DEN0022D PSCI 1.0+ SMC function IDs. */
#define GIP_PSCI_VERSION            0x84000000u
#define GIP_PSCI_CPU_SUSPEND_32     0x84000001u
#define GIP_PSCI_CPU_SUSPEND_64     0xc4000001u
#define GIP_PSCI_FEATURES           0x8400000au

/* PSCI_FEATURES(CPU_SUSPEND) feature flags (ARM DEN0022D section 5.1.11). */
#define GIP_PSCI_FEAT_OS_INIT_BIT   0x01u
#define GIP_PSCI_FEAT_EXT_STATE_BIT 0x02u

/* Safe CPU retention power_state (StateType=0 -> CPU state & local timer kept).
 * Extended format: bit 30 = 0 (standby/retention), StateID = 1 (or 0 standby).
 * Original format: bit 16 = 0 (standby/retention), StateID = 1 (or 0 standby).
 * Reference Ace 5 runtime.dts /idle-states rail-pc PowerDown param (bit 30 = 1,
 * local-timer-stop) is documented below and NEVER entered without a resume entry
 * point PA and broadcast wake timer. */
#define GIP_PSCI_RETENTION_EXT       0x00000001u
#define GIP_PSCI_RETENTION_ORIG      0x00000001u
#define GIP_PSCI_STANDBY_PARAM       0x00000000u
#define GIP_SM8650_DTS_RAIL_PC_PARAM 0x40000004u

/* PSCI return codes (ARM DEN0022D) & bounded retention probe wakeup window. */
#define GIP_PSCI_RET_SUCCESS         0
#define GIP_PSCI_RET_NOT_SUPPORTED   (-1)
#define GIP_PSCI_RET_INVALID_PARAMS  (-2)
#define GIP_RET_PROBE_WAKE_MS        2u
#define GIP_RET_PROBE_MIN_MS         1u
#define GIP_RET_PROBE_MAX_MS         10u

enum gip_ret_probe_reason {
    GIP_PROBE_OK              = 0,
    GIP_PROBE_ERR_GATE        = 1,
    GIP_PROBE_ERR_UNSUPPORTED = 2,
    GIP_PROBE_ERR_INVALID_OPS = 3,
    GIP_PROBE_ERR_SMC         = 4
};

/* Opt-in giulia_core_idle boot-arg policy modes. */
enum gip_idle_mode {
    GIP_IDLE_DISABLED       = 0,  /* Default: WFI-only, no extra Prime idle gate */
    GIP_IDLE_STANDBY_FLOOR  = 1,  /* Screen-off EPSS floor + Prime CL3 gating    */
    GIP_IDLE_PSCI_RETENTION = 2   /* Mode 1 + verified PSCI retention CPU_SUSPEND */
};

struct gip_psci_ops {
    void *context;
    /* Read-only SMCCC PSCI query (PSCI_VERSION / PSCI_FEATURES). */
    int64_t (*smc)(void *context, uint64_t fn, uint64_t arg0, uint64_t arg1, uint64_t arg2);
    /* Optional local WFI instruction callback. */
    void (*wfi)(void *context);
};

struct gip_psci_info {
    unsigned probed;
    unsigned version_major;
    unsigned version_minor;
    int32_t version_raw;
    unsigned suspend_supported;
    uint32_t suspend_func_id;
    int32_t features_raw;
    unsigned ext_state_id;
    unsigned os_initiated;
    uint32_t retention_param;
    unsigned retention_capable;  /* 1 when HW PSCI >= 1.0 & CPU_SUSPEND supported */
    unsigned retention_allowed;  /* 1 only when mode == 2 && retention_capable == 1 */
};

struct gip_ret_probe_ops {
    void *context;
    /* Execute ONE local-timer-bounded PSCI CPU_SUSPEND(StateType=0) and measure us. */
    int64_t (*timed_suspend)(void *context, uint32_t func_id, uint32_t power_state,
                             uint32_t wake_ms, uint64_t *elapsed_us);
};

struct gip_ret_probe_result {
    unsigned probed;
    unsigned allowed;
    unsigned verified;
    unsigned reason;
    unsigned cpu;
    unsigned attempts;
    uint32_t wake_ms;
    uint32_t tested_param;
    int32_t ret_rc;
    uint64_t ret_us;
};

struct gip_state {
    unsigned requested_mode;     /* 0, 1, or 2 from giulia_core_idle */
    unsigned effective_mode;     /* may downgrade 2->1 if PSCI unsupported */
    struct gip_psci_info psci;
    struct gip_ret_probe_result ret_probe;
    unsigned display_off;
    unsigned prime_gated;
    unsigned boost_paused;
    uint64_t screen_off_entries;
    uint64_t screen_off_exits;
    uint64_t floor_transitions;
    uint64_t screen_off_since_ms;
    uint64_t screen_off_ms;
    uint64_t prime_gated_since_ms;
    uint64_t prime_gated_ms;
    uint64_t last_wake_latency_us;
    uint64_t wfi_entries[GIP_MAX_CPUS];
    uint64_t retention_entries[GIP_MAX_CPUS];
    uint64_t retention_errors[GIP_MAX_CPUS];
};

static inline void gip_init(struct gip_state *s, unsigned requested_mode)
{
    if (!s) return;
    if (requested_mode > (unsigned)GIP_IDLE_PSCI_RETENTION) {
        requested_mode = (unsigned)GIP_IDLE_DISABLED;
    }
    s->requested_mode = requested_mode;
    /* Mode 2 stays degraded to Mode 1 until PSCI_FEATURES verifies support. */
    s->effective_mode = (requested_mode == (unsigned)GIP_IDLE_PSCI_RETENTION)
        ? (unsigned)GIP_IDLE_STANDBY_FLOOR
        : requested_mode;

    s->psci.probed = 0u;
    s->psci.version_major = 0u;
    s->psci.version_minor = 0u;
    s->psci.version_raw = 0;
    s->psci.suspend_supported = 0u;
    s->psci.suspend_func_id = 0u;
    s->psci.features_raw = -1;
    s->psci.ext_state_id = 0u;
    s->psci.os_initiated = 0u;
    s->psci.retention_param = 0u;
    s->psci.retention_capable = 0u;
    s->psci.retention_allowed = 0u;

    s->ret_probe.probed = 0u;
    s->ret_probe.allowed = 0u;
    s->ret_probe.verified = 0u;
    s->ret_probe.reason = (unsigned)GIP_PROBE_OK;
    s->ret_probe.cpu = 0u;
    s->ret_probe.attempts = 0u;
    s->ret_probe.wake_ms = GIP_RET_PROBE_WAKE_MS;
    s->ret_probe.tested_param = 0u;
    s->ret_probe.ret_rc = GIP_PSCI_RET_NOT_SUPPORTED;
    s->ret_probe.ret_us = 0ULL;

    s->display_off = 0u;
    s->prime_gated = 0u;
    s->boost_paused = 0u;
    s->screen_off_entries = 0ULL;
    s->screen_off_exits = 0ULL;
    s->floor_transitions = 0ULL;
    s->screen_off_since_ms = 0ULL;
    s->screen_off_ms = 0ULL;
    s->prime_gated_since_ms = 0ULL;
    s->prime_gated_ms = 0ULL;
    s->last_wake_latency_us = 0ULL;
    for (unsigned i = 0u; i < GIP_MAX_CPUS; i++) {
        s->wfi_entries[i] = 0ULL;
        s->retention_entries[i] = 0ULL;
        s->retention_errors[i] = 0ULL;
    }
}

/* Parse raw PSCI_VERSION and PSCI_FEATURES(CPU_SUSPEND) results into gip_psci_info. */
static inline void gip_decode_psci_features(struct gip_state *s,
                                            int32_t version_raw,
                                            uint32_t suspend_func_id,
                                            int32_t features_raw)
{
    if (!s) return;
    s->psci.probed = 1u;
    s->psci.version_raw = version_raw;
    s->psci.features_raw = features_raw;
    s->psci.suspend_supported = 0u;
    s->psci.suspend_func_id = 0u;
    s->psci.ext_state_id = 0u;
    s->psci.os_initiated = 0u;
    s->psci.retention_param = 0u;
    s->psci.retention_capable = 0u;
    s->psci.retention_allowed = 0u;

    if (version_raw < 0) {
        s->psci.version_major = 0u;
        s->psci.version_minor = 0u;
    } else {
        uint32_t uv = (uint32_t)version_raw;
        s->psci.version_major = (uv >> 16) & 0x7fffu;
        s->psci.version_minor = uv & 0xffffu;
    }

    if (s->psci.version_major >= 1u && features_raw >= 0) {
        uint32_t uf = (uint32_t)features_raw;
        s->psci.suspend_supported = 1u;
        s->psci.suspend_func_id = suspend_func_id;
        s->psci.os_initiated = (uf & GIP_PSCI_FEAT_OS_INIT_BIT) != 0u ? 1u : 0u;
        s->psci.ext_state_id = (uf & GIP_PSCI_FEAT_EXT_STATE_BIT) != 0u ? 1u : 0u;
        s->psci.retention_param = s->psci.ext_state_id
            ? GIP_PSCI_RETENTION_EXT
            : GIP_PSCI_RETENTION_ORIG;
        s->psci.retention_capable = 1u;
        if (s->requested_mode == (unsigned)GIP_IDLE_PSCI_RETENTION) {
            s->psci.retention_allowed = 1u;
            s->effective_mode = (unsigned)GIP_IDLE_PSCI_RETENTION;
        }
    } else if (s->requested_mode == (unsigned)GIP_IDLE_PSCI_RETENTION) {
        s->effective_mode = (unsigned)GIP_IDLE_STANDBY_FLOOR;
    }
}

/* Strictly read-only PSCI probe: queries PSCI_VERSION (0x84000000) and
 * PSCI_FEATURES(CPU_SUSPEND) (0x8400000a). Never calls CPU_SUSPEND. */
static inline int gip_probe_psci(struct gip_state *s, const struct gip_psci_ops *ops)
{
    if (!s || !ops || !ops->smc) return 0;
    int32_t ver = (int32_t)ops->smc(ops->context, GIP_PSCI_VERSION, 0ULL, 0ULL, 0ULL);
    if (ver < 0x10000) {
        gip_decode_psci_features(s, ver, 0u, -1);
        return 0;
    }
    uint32_t fn = GIP_PSCI_CPU_SUSPEND_64;
    int32_t feat = (int32_t)ops->smc(ops->context, GIP_PSCI_FEATURES, (uint64_t)fn, 0ULL, 0ULL);
    if (feat < 0) {
        fn = GIP_PSCI_CPU_SUSPEND_32;
        feat = (int32_t)ops->smc(ops->context, GIP_PSCI_FEATURES, (uint64_t)fn, 0ULL, 0ULL);
    }
    gip_decode_psci_features(s, ver, fn, feat);
    return s->psci.suspend_supported != 0u;
}

static inline void gip_set_prime_gate_locked(struct gip_state *s, unsigned gate, uint64_t now_ms)
{
    if (!s) return;
    if (gate && !s->prime_gated) {
        s->prime_gated = 1u;
        s->prime_gated_since_ms = now_ms;
    } else if (!gate && s->prime_gated) {
        if (now_ms >= s->prime_gated_since_ms) {
            s->prime_gated_ms += (now_ms - s->prime_gated_since_ms);
        }
        s->prime_gated = 0u;
        s->prime_gated_since_ms = 0ULL;
    }
}

/* Handle OLED display state transition (display_on == 0 -> standby floor).
 * Returns 1 if display standby state actually changed, 0 if redundant. */
static inline int gip_on_display_state(struct gip_state *s, int display_on, uint64_t now_ms)
{
    if (!s) return 0;
    unsigned want_off = (display_on == 0) ? 1u : 0u;
    if (want_off == s->display_off) {
        return 0;
    }
    if (want_off) {
        s->display_off = 1u;
        s->boost_paused = 1u;
        s->screen_off_entries++;
        s->screen_off_since_ms = now_ms;
        s->floor_transitions++;
        gip_set_prime_gate_locked(s, 1u, now_ms);
    } else {
        if (now_ms >= s->screen_off_since_ms) {
            s->screen_off_ms += (now_ms - s->screen_off_since_ms);
        }
        s->display_off = 0u;
        s->boost_paused = 0u;
        s->screen_off_since_ms = 0ULL;
        s->screen_off_exits++;
        s->floor_transitions++;
        gip_set_prime_gate_locked(s, 0u, now_ms);
    }
    return 1;
}

/* Update Prime cluster (CL3 / CPU7) gating state from dynamic governor state.
 * gov_is_idle_or_dark: 1 when governor is in GCF_GOV_DARK or GCF_GOV_IDLE. */
static inline void gip_update_prime_gate(struct gip_state *s, int gov_is_idle, uint64_t now_ms)
{
    if (!s) return;
    unsigned want_gate = 0u;
    if (s->display_off) {
        want_gate = 1u;
    } else if (s->effective_mode >= (unsigned)GIP_IDLE_STANDBY_FLOOR && gov_is_idle != 0) {
        want_gate = 1u;
    }
    gip_set_prime_gate_locked(s, want_gate, now_ms);
}

/* Compute per-domain target frequency percentage accounting for display-off
 * standby floor (all 4 domains -> 0%) and Prime CL3 gating (domain 2 -> 0%). */
static inline unsigned gip_domain_target_pct(const struct gip_state *s,
                                             unsigned domain,
                                             unsigned gov_target_pct)
{
    if (!s) return gov_target_pct;
    if (s->display_off) {
        return 0u;
    }
    if (domain == GIP_DOMAIN_PRIME && s->prime_gated) {
        return 0u;
    }
    return gov_target_pct;
}

static inline int gip_should_pause_boost(const struct gip_state *s)
{
    return (s && s->boost_paused != 0u) ? 1 : 0;
}

static inline const char *gip_probe_reason_name(unsigned reason)
{
    switch (reason) {
    case GIP_PROBE_OK:              return "ok";
    case GIP_PROBE_ERR_GATE:        return "requires-giulia_debug=1+giulia_core_idle>=1";
    case GIP_PROBE_ERR_UNSUPPORTED: return "psci-suspend-unsupported";
    case GIP_PROBE_ERR_INVALID_OPS: return "probe-ops-unavailable";
    case GIP_PROBE_ERR_SMC:         return "psci-smc-rejected";
    default:                        return "unknown";
    }
}

/* Execute one safe, bounded shallow retention PSCI CPU_SUSPEND probe.
 * Strictly gated on giulia_debug=1 AND giulia_core_idle>=1, with bit 30 forced 0
 * (StateType=Standby/Retention; NEVER PowerDown 0x40000004) and wake_ms clamped
 * to [1..10] ms (default 2 ms). Returns 1 if PSCI returned SUCCESS (0), else 0. */
static inline int gip_run_retention_probe(struct gip_state *s,
                                          unsigned cpu,
                                          int debug_enabled,
                                          uint32_t wake_ms,
                                          const struct gip_ret_probe_ops *ops,
                                          struct gip_ret_probe_result *out)
{
    struct gip_ret_probe_result r;
    r.probed = 1u;
    r.allowed = 0u;
    r.verified = 0u;
    r.reason = (unsigned)GIP_PROBE_OK;
    r.cpu = cpu < GIP_MAX_CPUS ? cpu : 0u;
    r.attempts = 0u;
    r.wake_ms = (wake_ms == 0u) ? GIP_RET_PROBE_WAKE_MS : wake_ms;
    if (r.wake_ms < GIP_RET_PROBE_MIN_MS) r.wake_ms = GIP_RET_PROBE_MIN_MS;
    if (r.wake_ms > GIP_RET_PROBE_MAX_MS) r.wake_ms = GIP_RET_PROBE_MAX_MS;
    r.tested_param = 0u;
    r.ret_rc = GIP_PSCI_RET_NOT_SUPPORTED;
    r.ret_us = 0ULL;

    if (!s || cpu >= GIP_MAX_CPUS) {
        r.reason = (unsigned)GIP_PROBE_ERR_INVALID_OPS;
        if (out) *out = r;
        return 0;
    }
    if (!debug_enabled || s->requested_mode < (unsigned)GIP_IDLE_STANDBY_FLOOR) {
        r.reason = (unsigned)GIP_PROBE_ERR_GATE;
        s->ret_probe = r;
        if (out) *out = r;
        return 0;
    }
    if (!s->psci.retention_capable || s->psci.suspend_func_id == 0u) {
        r.reason = (unsigned)GIP_PROBE_ERR_UNSUPPORTED;
        s->ret_probe = r;
        if (out) *out = r;
        return 0;
    }
    if (!ops || !ops->timed_suspend) {
        r.reason = (unsigned)GIP_PROBE_ERR_INVALID_OPS;
        s->ret_probe = r;
        if (out) *out = r;
        return 0;
    }

    r.allowed = 1u;
    /* Force bit 30 = 0 (StateType = Standby/Retention, never PowerDown 0x40000004). */
    uint32_t param = s->psci.retention_param & ~(1u << 30);
    uint64_t elapsed = 0ULL;
    r.attempts = 1u;
    r.tested_param = param;
    int64_t rc = ops->timed_suspend(ops->context, s->psci.suspend_func_id,
                                    param, r.wake_ms, &elapsed);
    /* If StateID 0x1 is rejected as INVALID_PARAMETERS, probe standard standby 0x0 once. */
    if (rc == (int64_t)GIP_PSCI_RET_INVALID_PARAMS && param != GIP_PSCI_STANDBY_PARAM) {
        param = GIP_PSCI_STANDBY_PARAM;
        elapsed = 0ULL;
        r.attempts = 2u;
        r.tested_param = param;
        rc = ops->timed_suspend(ops->context, s->psci.suspend_func_id,
                                param, r.wake_ms, &elapsed);
    }

    r.ret_rc = (int32_t)rc;
    r.ret_us = elapsed;
    if (rc == (int64_t)GIP_PSCI_RET_SUCCESS) {
        r.verified = 1u;
        r.reason = (unsigned)GIP_PROBE_OK;
        s->psci.retention_param = param;
        s->retention_entries[cpu]++;
    } else {
        r.verified = 0u;
        r.reason = (unsigned)GIP_PROBE_ERR_SMC;
        s->retention_errors[cpu]++;
    }
    s->ret_probe = r;
    if (out) *out = r;
    return r.verified != 0u;
}

/* Execute one CPU idle entry under the active policy.
 * Always falls back safely to WFI unless mode == 2 AND PSCI retention verified. */
static inline int gip_enter_cpu_idle(struct gip_state *s,
                                     unsigned cpu,
                                     const struct gip_psci_ops *ops)
{
    if (!s || cpu >= GIP_MAX_CPUS) return -1;
    if (s->effective_mode == (unsigned)GIP_IDLE_PSCI_RETENTION &&
        s->psci.retention_allowed && s->psci.suspend_func_id != 0u &&
        ops && ops->smc) {
        /* Retention state (StateType=0): entry_point=0, context_id=0 (ignored by PSCI). */
        int64_t rc = ops->smc(ops->context, (uint64_t)s->psci.suspend_func_id,
                              (uint64_t)s->psci.retention_param, 0ULL, 0ULL);
        if (rc == 0) {
            s->retention_entries[cpu]++;
            return 1;
        }
        s->retention_errors[cpu]++;
    }
    if (ops && ops->wfi) {
        ops->wfi(ops->context);
    }
    s->wfi_entries[cpu]++;
    return 0;
}

static inline uint64_t gip_total_wfi(const struct gip_state *s)
{
    if (!s) return 0ULL;
    uint64_t total = 0ULL;
    for (unsigned i = 0u; i < GIP_MAX_CPUS; i++) {
        total += s->wfi_entries[i];
    }
    return total;
}

static inline uint64_t gip_total_retention(const struct gip_state *s)
{
    if (!s) return 0ULL;
    uint64_t total = 0ULL;
    for (unsigned i = 0u; i < GIP_MAX_CPUS; i++) {
        total += s->retention_entries[i];
    }
    return total;
}

static inline uint64_t gip_live_screen_off_ms(const struct gip_state *s, uint64_t now_ms)
{
    if (!s) return 0ULL;
    uint64_t total = s->screen_off_ms;
    if (s->display_off && now_ms >= s->screen_off_since_ms) {
        total += (now_ms - s->screen_off_since_ms);
    }
    return total;
}

static inline uint64_t gip_live_prime_gated_ms(const struct gip_state *s, uint64_t now_ms)
{
    if (!s) return 0ULL;
    uint64_t total = s->prime_gated_ms;
    if (s->prime_gated && now_ms >= s->prime_gated_since_ms) {
        total += (now_ms - s->prime_gated_since_ms);
    }
    return total;
}

/* Freestanding, zero-FP bounds-checked buffer formatter (no <stdio.h> needed). */
static inline void gip_buf_putc(char *buf, size_t size, size_t *pos, char ch)
{
    if (!buf || size == 0u || !pos) return;
    if (*pos + 1u < size) {
        buf[*pos] = ch;
    }
    (*pos)++;
}

static inline void gip_buf_puts(char *buf, size_t size, size_t *pos, const char *str)
{
    if (!str) return;
    while (*str) {
        gip_buf_putc(buf, size, pos, *str++);
    }
}

static inline void gip_buf_put_u64(char *buf, size_t size, size_t *pos, uint64_t val)
{
    char tmp[24];
    unsigned n = 0u;
    if (val == 0ULL) {
        gip_buf_putc(buf, size, pos, '0');
        return;
    }
    while (val > 0ULL && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + (val % 10ULL));
        val /= 10ULL;
    }
    while (n > 0u) {
        gip_buf_putc(buf, size, pos, tmp[--n]);
    }
}

static inline void gip_buf_put_hex(char *buf, size_t size, size_t *pos, uint32_t val)
{
    static const char k_hex[16] = {
        '0', '1', '2', '3', '4', '5', '6', '7',
        '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'
    };
    char tmp[8];
    unsigned n = 0u;
    gip_buf_puts(buf, size, pos, "0x");
    if (val == 0u) {
        gip_buf_putc(buf, size, pos, '0');
        return;
    }
    while (val > 0u && n < sizeof(tmp)) {
        tmp[n++] = k_hex[val & 0xfu];
        val >>= 4;
    }
    while (n > 0u) {
        gip_buf_putc(buf, size, pos, tmp[--n]);
    }
}

static inline void gip_buf_put_i32(char *buf, size_t size, size_t *pos, int32_t val)
{
    uint64_t mag;
    if (val < 0) {
        gip_buf_putc(buf, size, pos, '-');
        mag = (uint64_t)(-(int64_t)val);
    } else {
        mag = (uint64_t)val;
    }
    gip_buf_put_u64(buf, size, pos, mag);
}

/* Format bounded single-line idle.ret.probe result. */
static inline int gip_format_probe_result(const struct gip_ret_probe_result *r,
                                          char *buf, size_t size)
{
    if (!r || !buf || size == 0u) return -1;
    size_t pos = 0u;
    gip_buf_puts(buf, size, &pos, "GIULIA IDLE: ret_probe ok=");
    gip_buf_put_u64(buf, size, &pos, r->allowed);
    gip_buf_puts(buf, size, &pos, " verified=");
    gip_buf_put_u64(buf, size, &pos, r->verified);
    gip_buf_puts(buf, size, &pos, " reason=");
    gip_buf_puts(buf, size, &pos, gip_probe_reason_name(r->reason));
    gip_buf_puts(buf, size, &pos, " cpu=");
    gip_buf_put_u64(buf, size, &pos, r->cpu);
    gip_buf_puts(buf, size, &pos, " param=");
    gip_buf_put_hex(buf, size, &pos, r->tested_param);
    gip_buf_puts(buf, size, &pos, " ret_rc=");
    gip_buf_put_i32(buf, size, &pos, r->ret_rc);
    gip_buf_puts(buf, size, &pos, " ret_us=");
    gip_buf_put_u64(buf, size, &pos, r->ret_us);
    gip_buf_puts(buf, size, &pos, " wake_ms=");
    gip_buf_put_u64(buf, size, &pos, r->wake_ms);
    gip_buf_puts(buf, size, &pos, " attempts=");
    gip_buf_put_u64(buf, size, &pos, r->attempts);

    size_t written = pos < size ? pos : (size - 1u);
    buf[written] = '\0';
    return (int)written;
}

/* Format concise single-line idle/standby telemetry status.
 * Returns number of characters written (excluding NUL), or -1 on invalid args. */
static inline int gip_format_status(const struct gip_state *s, uint64_t now_ms,
                                    char *buf, size_t size)
{
    if (!s || !buf || size == 0u) return -1;
    size_t pos = 0u;
    gip_buf_puts(buf, size, &pos, "GIULIA IDLE: mode=");
    gip_buf_put_u64(buf, size, &pos, s->requested_mode);
    gip_buf_puts(buf, size, &pos, " eff=");
    gip_buf_put_u64(buf, size, &pos, s->effective_mode);
    gip_buf_puts(buf, size, &pos, " psci=");
    gip_buf_put_u64(buf, size, &pos, s->psci.version_major);
    gip_buf_putc(buf, size, &pos, '.');
    gip_buf_put_u64(buf, size, &pos, s->psci.version_minor);
    gip_buf_puts(buf, size, &pos, " suspend=");
    gip_buf_put_u64(buf, size, &pos, s->psci.suspend_supported);
    gip_buf_puts(buf, size, &pos, " ext=");
    gip_buf_put_u64(buf, size, &pos, s->psci.ext_state_id);
    gip_buf_puts(buf, size, &pos, " os_init=");
    gip_buf_put_u64(buf, size, &pos, s->psci.os_initiated);
    gip_buf_puts(buf, size, &pos, " ret_cap=");
    gip_buf_put_u64(buf, size, &pos, s->psci.retention_capable);
    gip_buf_puts(buf, size, &pos, " ret_ok=");
    gip_buf_put_u64(buf, size, &pos, s->psci.retention_allowed);
    gip_buf_puts(buf, size, &pos, " ret_param=");
    gip_buf_put_hex(buf, size, &pos, s->psci.retention_param);
    gip_buf_puts(buf, size, &pos, " display_off=");
    gip_buf_put_u64(buf, size, &pos, s->display_off);
    gip_buf_puts(buf, size, &pos, " prime_gated=");
    gip_buf_put_u64(buf, size, &pos, s->prime_gated);
    gip_buf_puts(buf, size, &pos, " screen_off_ms=");
    gip_buf_put_u64(buf, size, &pos, gip_live_screen_off_ms(s, now_ms));
    gip_buf_puts(buf, size, &pos, " prime_gated_ms=");
    gip_buf_put_u64(buf, size, &pos, gip_live_prime_gated_ms(s, now_ms));
    gip_buf_puts(buf, size, &pos, " floor_trans=");
    gip_buf_put_u64(buf, size, &pos, s->floor_transitions);
    gip_buf_puts(buf, size, &pos, " wake_us=");
    gip_buf_put_u64(buf, size, &pos, s->last_wake_latency_us);
    gip_buf_puts(buf, size, &pos, " wfi=");
    gip_buf_put_u64(buf, size, &pos, gip_total_wfi(s));
    gip_buf_puts(buf, size, &pos, " ret=");
    gip_buf_put_u64(buf, size, &pos, gip_total_retention(s));
    if (s->ret_probe.probed) {
        gip_buf_puts(buf, size, &pos, " probe_ok=");
        gip_buf_put_u64(buf, size, &pos, s->ret_probe.verified);
        gip_buf_puts(buf, size, &pos, " probe_rc=");
        gip_buf_put_i32(buf, size, &pos, s->ret_probe.ret_rc);
        gip_buf_puts(buf, size, &pos, " probe_us=");
        gip_buf_put_u64(buf, size, &pos, s->ret_probe.ret_us);
    }

    size_t written = pos < size ? pos : (size - 1u);
    buf[written] = '\0';
    return (int)written;
}

#endif
