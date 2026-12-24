/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SM8650 Qualcomm EPSS (qcom,cpufreq-epss) frequency table decoder,
 * thermally-safe sustained OPP selector, and Wave 2 dynamic display/activity/
 * thermal governor pure state machine. Shared with host tests (-mgeneral-regs-only).
 */
#ifndef GIULIA_PLATFORM_CPUFREQ_H
#define GIULIA_PLATFORM_CPUFREQ_H
#include <stdint.h>
#include <stddef.h>
#include "giulia_platform_thermal.h"

#define GCF_MAX_ROWS              40u
#define GCF_DOMAIN_COUNT          4u
#define GCF_DOMAIN_PRIME          2u   /* CL3 / CPU7 (prime-x4) */
#define GCF_DOMAIN_SIZE           0x1000u

#define GCF_REG_ENABLE            0x000u
#define GCF_REG_DOMAIN_STATE      0x020u
#define GCF_REG_FREQ_LUT          0x100u
#define GCF_REG_VOLT_LUT          0x200u
#define GCF_REG_PERF_STATE        0x320u

/* Frequency ceiling tiers (% of each domain's max LUT frequency). */
#define GCF_SUSTAINED_PCT         80u
#define GCF_IDLE_PCT              50u
#define GCF_ECO_ACTIVE_PCT        60u
#define GCF_ECO_IDLE_PCT          35u
#define GCF_BALANCED_ACTIVE_PCT   GCF_SUSTAINED_PCT
#define GCF_BALANCED_IDLE_PCT     GCF_IDLE_PCT
#define GCF_PERF_ACTIVE_PCT       100u
#define GCF_PERF_IDLE_PCT         65u
#define GCF_THERMAL_WARN_PCT      60u
#define GCF_THERMAL_CRIT_PCT      40u
#define GCF_THERMAL_EMERG_PCT     25u

/* Dynamic governor timing intervals (milliseconds, integer-only). */
#define GCF_IDLE_TIMEOUT_MS       1500ULL
#define GCF_POLL_ACTIVE_MS        100u
#define GCF_POLL_IDLE_MS          200u
#define GCF_POLL_DARK_MS          500u
#define GCF_THERMAL_POLL_ON_MS    500ULL
#define GCF_THERMAL_POLL_DARK_MS  2000ULL

/* TSENS v2 thermal guard thresholds in deciCelsius (0.1 C) with 5.0 C hysteresis. */
#define GCF_TEMP_WARN_HIGH_DC     750   /* >= 75.0 C -> cap at 60% */
#define GCF_TEMP_WARN_LOW_DC      700   /* <  70.0 C -> clear warn */
#define GCF_TEMP_CRIT_HIGH_DC     850   /* >= 85.0 C -> cap at 40% */
#define GCF_TEMP_CRIT_LOW_DC      800   /* <  80.0 C -> step to warn */
#define GCF_TEMP_EMERG_HIGH_DC    920   /* >= 92.0 C -> cap at 25% / floor */
#define GCF_TEMP_EMERG_LOW_DC     870   /* <  87.0 C -> step to crit */

enum gcf_gov_state {
    GCF_GOV_DISABLED = 0,
    GCF_GOV_AUDIT    = 1,
    GCF_GOV_STATIC   = 2,
    GCF_GOV_ACTIVE   = 3,
    GCF_GOV_IDLE     = 4,
    GCF_GOV_DARK     = 5,
    GCF_GOV_THERMAL  = 6,
};

enum gcf_thermal_level {
    GCF_THERM_NORMAL = 0,
    GCF_THERM_WARN   = 1,
    GCF_THERM_CRIT   = 2,
    GCF_THERM_EMERG  = 3,
};

enum gcf_cpu_profile {
    GCF_PROFILE_ECO      = 0,
    GCF_PROFILE_BALANCED = 1,
    GCF_PROFILE_PERF     = 2,
    GCF_PROFILE_COUNT    = 3,
};

struct gcf_domain_desc {
    const char *name;
    uint64_t phys;
    uint32_t cpu_mask;
};

static const struct gcf_domain_desc gcf_sm8650_domains[GCF_DOMAIN_COUNT] = {
    { "silver-a520", 0x17d91000ULL, 0x03u }, /* cpu0..1 */
    { "goldh-a720",  0x17d92000ULL, 0x60u }, /* cpu5..6 */
    { "prime-x4",    0x17d93000ULL, 0x80u }, /* cpu7    */
    { "goldl-a720",  0x17d94000ULL, 0x1cu }, /* cpu2..4 */
};

static inline const char *gcf_state_name(unsigned state)
{
    switch (state) {
    case GCF_GOV_DISABLED: return "disabled";
    case GCF_GOV_AUDIT:    return "audit";
    case GCF_GOV_STATIC:   return "static";
    case GCF_GOV_ACTIVE:   return "active";
    case GCF_GOV_IDLE:     return "idle";
    case GCF_GOV_DARK:     return "dark";
    case GCF_GOV_THERMAL:  return "thermal";
    default:               return "unknown";
    }
}

static inline const char *gcf_thermal_name(unsigned level)
{
    switch (level) {
    case GCF_THERM_NORMAL: return "normal";
    case GCF_THERM_WARN:   return "warn";
    case GCF_THERM_CRIT:   return "crit";
    case GCF_THERM_EMERG:  return "emerg";
    default:               return "unknown";
    }
}

static inline int gcf_profile_valid(unsigned profile)
{
    return profile < (unsigned)GCF_PROFILE_COUNT;
}

static inline unsigned gcf_profile_clamp(unsigned profile)
{
    if (profile >= (unsigned)GCF_PROFILE_COUNT) {
        return (unsigned)GCF_PROFILE_BALANCED;
    }
    return profile;
}

static inline const char *gcf_profile_name(unsigned profile)
{
    switch (profile) {
    case GCF_PROFILE_ECO:      return "eco";
    case GCF_PROFILE_BALANCED: return "balanced";
    case GCF_PROFILE_PERF:     return "perf";
    default:                   return "unknown";
    }
}

/* Return active/idle ceiling percentages for a CPU performance profile.
 * Out-of-range profiles safely fall back to balanced (80% / 50%). */
static inline void gcf_profile_ceilings(unsigned profile,
                                        uint32_t *active_pct,
                                        uint32_t *idle_pct)
{
    uint32_t act = GCF_BALANCED_ACTIVE_PCT;
    uint32_t idl = GCF_BALANCED_IDLE_PCT;
    if (profile == (unsigned)GCF_PROFILE_ECO) {
        act = GCF_ECO_ACTIVE_PCT;
        idl = GCF_ECO_IDLE_PCT;
    } else if (profile == (unsigned)GCF_PROFILE_PERF) {
        act = GCF_PERF_ACTIVE_PCT;
        idl = GCF_PERF_IDLE_PCT;
    }
    if (active_pct) *active_pct = act;
    if (idle_pct) *idle_pct = idl;
}

static inline uint32_t gcf_entry_khz(uint32_t entry)
{
    uint32_t src = (entry >> 30) & 3u;
    uint32_t lval = entry & 0xffu;
    if (entry == 0) return 0;
    if (src == 0) return 300000u;
    if (lval == 0) return 0;
    return 19200u * lval;
}

static inline unsigned gcf_parse_lut(const uint32_t *raw, unsigned raw_count,
                                     uint32_t *out_khz, unsigned max_out)
{
    unsigned limit = raw_count;
    if (!raw || !out_khz) return 0;
    if (limit > max_out) limit = max_out;
    if (limit > GCF_MAX_ROWS) limit = GCF_MAX_ROWS;
    unsigned n = 0;
    for (unsigned i = 0; i < limit; i++) {
        uint32_t khz = gcf_entry_khz(raw[i]);
        if (khz == 0) break;
        if (n > 0 && khz <= out_khz[n - 1]) break;
        out_khz[n++] = khz;
    }
    return n;
}

/* Select the highest OPP row <= pct% of max frequency (further bounded by
 * optional cap_khz). pct == 0 always selects row 0 (floor frequency). */
static inline unsigned gcf_pick_row_pct(const uint32_t *khz, unsigned count,
                                        unsigned pct, uint32_t cap_khz)
{
    if (!khz || count == 0 || pct == 0) return 0;
    if (pct > 100u) pct = 100u;
    uint32_t max_khz = khz[count - 1];
    uint32_t target = (uint32_t)(((uint64_t)max_khz * (uint64_t)pct) / 100ULL);
    if (cap_khz > 0 && cap_khz < target) target = cap_khz;
    unsigned chosen = 0;
    for (unsigned i = 0; i < count; i++) {
        if (khz[i] <= target) chosen = i;
        else break;
    }
    return chosen;
}

static inline unsigned gcf_pick_sustained_row(const uint32_t *khz, unsigned count,
                                              uint32_t cap_khz)
{
    return gcf_pick_row_pct(khz, count, GCF_SUSTAINED_PCT, cap_khz);
}

static inline unsigned gcf_thermal_cap_pct(unsigned level)
{
    if (level == GCF_THERM_EMERG) return GCF_THERMAL_EMERG_PCT;
    if (level == GCF_THERM_CRIT) return GCF_THERMAL_CRIT_PCT;
    if (level == GCF_THERM_WARN) return GCF_THERMAL_WARN_PCT;
    return 100u;
}

/* Update thermal throttle level with 5.0 C hysteresis across 75/85/92 C tiers.
 * Fail-safe: if TSENS is unavailable/unreadable, stay GCF_THERM_NORMAL. */
static inline unsigned gcf_thermal_update(unsigned prev_level, int32_t peak_dc,
                                          int tsens_valid)
{
    if (!tsens_valid || peak_dc == GTS_TEMP_INVALID) {
        return GCF_THERM_NORMAL;
    }
    if (peak_dc >= GCF_TEMP_EMERG_HIGH_DC) {
        return GCF_THERM_EMERG;
    }
    if (prev_level == GCF_THERM_EMERG) {
        if (peak_dc >= GCF_TEMP_EMERG_LOW_DC) return GCF_THERM_EMERG;
        if (peak_dc >= GCF_TEMP_CRIT_LOW_DC) return GCF_THERM_CRIT;
        if (peak_dc >= GCF_TEMP_WARN_LOW_DC) return GCF_THERM_WARN;
        return GCF_THERM_NORMAL;
    }
    if (peak_dc >= GCF_TEMP_CRIT_HIGH_DC) {
        return GCF_THERM_CRIT;
    }
    if (prev_level == GCF_THERM_CRIT) {
        if (peak_dc >= GCF_TEMP_CRIT_LOW_DC) return GCF_THERM_CRIT;
        if (peak_dc >= GCF_TEMP_WARN_LOW_DC) return GCF_THERM_WARN;
        return GCF_THERM_NORMAL;
    }
    if (peak_dc >= GCF_TEMP_WARN_HIGH_DC) {
        return GCF_THERM_WARN;
    }
    if (prev_level == GCF_THERM_WARN) {
        if (peak_dc >= GCF_TEMP_WARN_LOW_DC) return GCF_THERM_WARN;
        return GCF_THERM_NORMAL;
    }
    return GCF_THERM_NORMAL;
}

struct gcf_gov_ctx {
    unsigned state;
    unsigned thermal_level;
    unsigned target_pct;
    unsigned profile;
    unsigned transitions;
    int initialized;
};

struct gcf_gov_decision {
    unsigned state;
    unsigned thermal_level;
    unsigned target_pct;
    unsigned profile;
    unsigned poll_ms;
    int active;
    int need_boost_wake;
    int changed;
};

static inline void gcf_gov_init(struct gcf_gov_ctx *ctx)
{
    if (!ctx) return;
    ctx->state = GCF_GOV_ACTIVE;
    ctx->thermal_level = GCF_THERM_NORMAL;
    ctx->target_pct = GCF_SUSTAINED_PCT;
    ctx->profile = (unsigned)GCF_PROFILE_BALANCED;
    ctx->transitions = 0u;
    ctx->initialized = 0;
}

/* Evaluate one dynamic governor step under a requested CPU performance profile.
 * Pure logic, deterministic, zero FP. TSENS v2 75/85/92 C thermal ceilings
 * ALWAYS override profile ceilings (thermal safety is never bypassed). */
static inline void gcf_gov_step_profile(struct gcf_gov_ctx *ctx, uint64_t now_ms,
                                        uint64_t last_activity_ms, int display_off,
                                        int32_t peak_dc, int tsens_valid,
                                        unsigned profile,
                                        struct gcf_gov_decision *out)
{
    unsigned prev_state;
    unsigned prev_therm;
    unsigned prev_profile;
    unsigned eff_profile;
    unsigned therm;
    unsigned therm_cap;
    unsigned next_state;
    unsigned target_pct;
    unsigned poll_ms;
    uint32_t act_pct = GCF_BALANCED_ACTIVE_PCT;
    uint32_t idle_pct = GCF_BALANCED_IDLE_PCT;
    int active = 0;
    int need_boost_wake = 0;
    int changed;

    if (!ctx || !out) return;
    prev_state = ctx->state;
    prev_therm = ctx->thermal_level;
    prev_profile = ctx->profile;
    eff_profile = gcf_profile_clamp(profile);
    gcf_profile_ceilings(eff_profile, &act_pct, &idle_pct);
    therm = gcf_thermal_update(prev_therm, peak_dc, tsens_valid);
    therm_cap = gcf_thermal_cap_pct(therm);

    if (display_off != 0) {
        next_state = GCF_GOV_DARK;
        target_pct = 0u;
        poll_ms = GCF_POLL_DARK_MS;
        active = 0;
        need_boost_wake = 1;
    } else {
        unsigned base_pct;
        active = (now_ms <= last_activity_ms) ||
            ((now_ms - last_activity_ms) < GCF_IDLE_TIMEOUT_MS);
        base_pct = active ? (unsigned)act_pct : (unsigned)idle_pct;
        if (therm_cap < base_pct) {
            target_pct = therm_cap;
            next_state = GCF_GOV_THERMAL;
        } else {
            target_pct = base_pct;
            next_state = active ? GCF_GOV_ACTIVE : GCF_GOV_IDLE;
        }
        poll_ms = active ? GCF_POLL_ACTIVE_MS : GCF_POLL_IDLE_MS;
        need_boost_wake = active ? 0 : 1;
    }

    changed = !ctx->initialized || (next_state != prev_state) ||
        (therm != prev_therm) || (target_pct != ctx->target_pct) ||
        (eff_profile != prev_profile);
    if (ctx->initialized && (next_state != prev_state || therm != prev_therm)) {
        ctx->transitions++;
    }
    ctx->state = next_state;
    ctx->thermal_level = therm;
    ctx->target_pct = target_pct;
    ctx->profile = eff_profile;
    ctx->initialized = 1;

    out->state = next_state;
    out->thermal_level = therm;
    out->target_pct = target_pct;
    out->profile = eff_profile;
    out->poll_ms = poll_ms;
    out->active = active;
    out->need_boost_wake = need_boost_wake;
    out->changed = changed;
}

/* Evaluate one dynamic governor step using ctx->profile (default balanced). */
static inline void gcf_gov_step(struct gcf_gov_ctx *ctx, uint64_t now_ms,
                                uint64_t last_activity_ms, int display_off,
                                int32_t peak_dc, int tsens_valid,
                                struct gcf_gov_decision *out)
{
    unsigned prof = ctx ? ctx->profile : (unsigned)GCF_PROFILE_BALANCED;
    gcf_gov_step_profile(ctx, now_ms, last_activity_ms, display_off,
                         peak_dc, tsens_valid, prof, out);
}
#endif
