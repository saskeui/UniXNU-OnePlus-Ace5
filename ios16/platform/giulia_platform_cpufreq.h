/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SM8650 Qualcomm EPSS (qcom,cpufreq-epss) frequency table decoder and
 * thermally-safe sustained OPP selector. Pure logic shared with host tests.
 */
#ifndef GIULIA_PLATFORM_CPUFREQ_H
#define GIULIA_PLATFORM_CPUFREQ_H
#include <stdint.h>
#include <stddef.h>

#define GCF_MAX_ROWS          40u
#define GCF_DOMAIN_COUNT      4u
#define GCF_DOMAIN_SIZE       0x1000u

#define GCF_REG_ENABLE        0x000u
#define GCF_REG_DOMAIN_STATE  0x020u
#define GCF_REG_FREQ_LUT      0x100u
#define GCF_REG_VOLT_LUT      0x200u
#define GCF_REG_PERF_STATE    0x320u

#define GCF_SUSTAINED_PCT     80u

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

static inline unsigned gcf_pick_sustained_row(const uint32_t *khz, unsigned count,
                                              uint32_t cap_khz)
{
    if (!khz || count == 0) return 0;
    uint32_t max_khz = khz[count - 1];
    uint32_t target = (uint32_t)(((uint64_t)max_khz * GCF_SUSTAINED_PCT) / 100ULL);
    if (cap_khz > 0 && cap_khz < target) target = cap_khz;
    unsigned chosen = 0;
    for (unsigned i = 0; i < count; i++) {
        if (khz[i] <= target) chosen = i;
        else break;
    }
    return chosen;
}
#endif
