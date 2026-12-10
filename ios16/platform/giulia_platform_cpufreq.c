/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Opt-in SM8650 EPSS CPU frequency inspector and thermally safe sustained boost.
 *   giulia_cpufreq=0 (default): untouched, zero MMIO mappings or accesses.
 *   giulia_cpufreq=1: read-only LUT + current OPP dump for all 4 EPSS domains.
 *   giulia_cpufreq=2: read LUT and set active domains to ~80% max sustained OPP
 *                     (optionally further capped by giulia_cpufreq_max_mhz=N).
 */
#include <pexpert/arm64/board_config.h>
#if defined(ARM64_BOARD_CONFIG_SWEET)
#include <sys/param.h>
#include <sys/systm.h>
#include <kern/clock.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include "giulia_platform_cpufreq.h"

extern vm_offset_t ml_io_map(vm_offset_t, vm_size_t);
void giulia_cpufreq_init(void);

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

void giulia_cpufreq_init(void)
{
    int mode = 0;
    PE_parse_boot_argn("giulia_cpufreq", &mode, sizeof(mode));
    if (mode != 1 && mode != 2) {
        return;
    }

    uint32_t cap_mhz = 0;
    PE_parse_boot_argn("giulia_cpufreq_max_mhz", &cap_mhz, sizeof(cap_mhz));
    uint32_t cap_khz = (cap_mhz >= 300u && cap_mhz <= 4000u) ? (cap_mhz * 1000u) : 0u;
    uint32_t active_mask = gcf_active_cpu_mask();

    printf("GIULIA CPUFREQ: mode=%d active_mask=%#x cap_mhz=%u\n", mode, active_mask, cap_mhz);

    for (unsigned d = 0; d < GCF_DOMAIN_COUNT; d++) {
        const struct gcf_domain_desc *dom = &gcf_sm8650_domains[d];
        vm_offset_t base = ml_io_map((vm_offset_t)dom->phys, GCF_DOMAIN_SIZE);
        if (!base) {
            printf("GIULIA CPUFREQ: domain=%u (%s) map failed phys=%#llx\n",
                d, dom->name, (unsigned long long)dom->phys);
            continue;
        }
        uint32_t en = gcf_rd(base, GCF_REG_ENABLE);
        uint32_t state = gcf_rd(base, GCF_REG_DOMAIN_STATE);
        uint32_t perf = gcf_rd(base, GCF_REG_PERF_STATE);
        if (!(en & 1u)) {
            printf("GIULIA CPUFREQ: domain=%u (%s) disabled en=%#x\n", d, dom->name, en);
            continue;
        }
        uint32_t raw[GCF_MAX_ROWS];
        uint32_t khz[GCF_MAX_ROWS];
        for (unsigned r = 0; r < GCF_MAX_ROWS; r++) {
            raw[r] = gcf_rd(base, GCF_REG_FREQ_LUT + 4u * r);
        }
        unsigned rows = gcf_parse_lut(raw, GCF_MAX_ROWS, khz, GCF_MAX_ROWS);
        if (rows == 0) {
            printf("GIULIA CPUFREQ: domain=%u (%s) empty LUT raw0=%#x\n", d, dom->name, raw[0]);
            continue;
        }
        unsigned cur_row = perf < rows ? perf : (rows - 1u);
        unsigned target_row = gcf_pick_sustained_row(khz, rows, cap_khz);
        unsigned active = (active_mask & dom->cpu_mask) != 0;

        printf("GIULIA CPUFREQ: domain=%u (%s) active=%u rows=%u cur=%u(%uMHz) "
               "min=%uMHz max=%uMHz sustained=%u(%uMHz) state=%#x\n",
            d, dom->name, active, rows, perf, khz[cur_row] / 1000u,
            khz[0] / 1000u, khz[rows - 1u] / 1000u,
            target_row, khz[target_row] / 1000u, state);

        if (mode == 2 && active && target_row != perf) {
            gcf_wr(base, GCF_REG_PERF_STATE, target_row);
            delay(100);
            uint32_t after_perf = gcf_rd(base, GCF_REG_PERF_STATE);
            uint32_t after_state = gcf_rd(base, GCF_REG_DOMAIN_STATE);
            printf("GIULIA CPUFREQ: domain=%u (%s) boosted row %u->%u (%uMHz) readback=%u state=%#x\n",
                d, dom->name, perf, target_row, khz[target_row] / 1000u, after_perf, after_state);
        }
    }
}
#endif
