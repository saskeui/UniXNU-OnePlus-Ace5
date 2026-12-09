#include <assert.h>
#include <stdio.h>
#include "../ios16/platform/giulia_platform_cpufreq.h"

int main(void)
{
    /* src=0 => 300 MHz; src=1 => 19.2 MHz * L; zero/duplicate terminates LUT */
    assert(gcf_entry_khz(0) == 0);
    assert(gcf_entry_khz(0x00000001u) == 300000u);
    assert(gcf_entry_khz((1u << 30) | 100u) == 1920000u);
    assert(gcf_entry_khz((1u << 30) | 0u) == 0);

    uint32_t raw[8] = {
        0x00000001u,          /* 300 MHz */
        (1u << 30) | 50u,     /* 960 MHz */
        (1u << 30) | 100u,    /* 1920 MHz */
        (1u << 30) | 130u,    /* 2496 MHz */
        (1u << 30) | 150u,    /* 2880 MHz */
        (1u << 30) | 172u,    /* 3302.4 MHz */
        (1u << 30) | 172u,    /* repeated max terminates table */
        (1u << 30) | 180u,    /* ignored after termination */
    };
    uint32_t khz[GCF_MAX_ROWS];
    unsigned n = gcf_parse_lut(raw, 8, khz, GCF_MAX_ROWS);
    assert(n == 6);
    assert(khz[0] == 300000u && khz[5] == 3302400u);

    /* 80% of 3302.4 MHz = 2641.92 MHz -> picks row 3 (2496 MHz), not 2880 or 3302 */
    assert(gcf_pick_sustained_row(khz, n, 0) == 3);
    /* Cap at 2000 MHz -> picks row 2 (1920 MHz) */
    assert(gcf_pick_sustained_row(khz, n, 2000000u) == 2);
    /* Cap below lowest OPP -> falls back to row 0 */
    assert(gcf_pick_sustained_row(khz, n, 100000u) == 0);
    /* Empty / null guards */
    assert(gcf_parse_lut(NULL, 8, khz, GCF_MAX_ROWS) == 0);
    assert(gcf_pick_sustained_row(NULL, 0, 0) == 0);

    /* SM8650 domain coverage covers all 8 cores without overlap */
    uint32_t combined = 0;
    for (unsigned d = 0; d < GCF_DOMAIN_COUNT; d++) {
        assert((combined & gcf_sm8650_domains[d].cpu_mask) == 0);
        combined |= gcf_sm8650_domains[d].cpu_mask;
    }
    assert(combined == 0xffu);

    puts("SM8650 EPSS cpufreq: LUT decode, monotonic termination, 80% sustained cap and 4-domain mask passed");
    return 0;
}
