/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SM8650 (pineapple) MDSS DPU 10.0 read-only telemetry, opt-in 3-slot
 * splash_region zero-copy SSPP_SRC0_ADDR + CTL_FLUSH hardware flip engine,
 * AA577 OLED backlight DBV (DCS 0x51 hi lo, inverted DBV 0x0000..0x0dbb), and
 * verified AA577 8-command 60<->120 Hz DCS switching (pure integer,
 * FP_ARITH=0, host-testable).
 *
 * All register offsets are verified against Ace 5 stock runtime.dtb and
 * OnePlusOSS/android_kernel_oneplus_sm8650 (gcc-pineapple.c, dispcc-pineapple.c)
 * plus android_kernel_modules_and_devicetree_oneplus_sm8650 (sde_hw_*.c, oplus_bl).
 *
 * SAFETY: Never touch 0x0af00000 (DISPCC) unless GCC_DISP_AHB_CBCR (0x00127004)
 * confirms active AHB clock, and never touch 0x0ae00000 (MDSS) unless DISPCC
 * confirms mdss_gdsc PWR_ON + disp_cc_mdss_ahb_clk + disp_cc_mdss_mdp_clk active.
 * Hardware scanout flipping is strictly opt-in (giulia_dpu_zerocopy=1), gated
 * on live clocks + discovered CTL & SSPP scanning 0xD5100000 (stride 5056),
 * and automatically falls back to slot 0 CPU blit on clock drop or latch stall.
 */
#ifndef GIULIA_DISPLAY_DPU_H
#define GIULIA_DISPLAY_DPU_H
#include <stdint.h>
#include "giulia_display_power.h"

/* SM8650 (pineapple) verified physical apertures and register offsets */
#define GDPU_GCC_PHYS                 0x00127000ULL
#define GDPU_GCC_SIZE                 0x1000u
#define GDPU_GCC_DISP_AHB_OFF         0x004u  /* 0x00127004 gcc_disp_ahb_clk */
#define GDPU_GCC_QMIP_DISP_AHB_OFF    0x008u  /* 0x00127008 gcc_qmip_disp_ahb_clk */
#define GDPU_GCC_DISP_HF_AXI_OFF      0x00cu  /* 0x0012700c gcc_disp_hf_axi_clk */
#define GDPU_GCC_DISP_XO_OFF          0x018u  /* 0x00127018 gcc_disp_xo_clk */

#define GDPU_DISPCC_PHYS              0x0af00000ULL
#define GDPU_DISPCC_SIZE              0x10000u
#define GDPU_DISPCC_MDSS_GDSCR        0x9000u /* disp_cc_mdss_core_gdsc */
#define GDPU_DISPCC_MDSS_INT2_GDSCR   0xb000u /* disp_cc_mdss_core_int2_gdsc */
#define GDPU_DISPCC_MDSS_MDP_CBCR     0x800cu /* disp_cc_mdss_mdp_clk (SM8650) */
#define GDPU_DISPCC_MDSS_VSYNC_CBCR   0x8024u /* disp_cc_mdss_vsync_clk (SM8650) */
#define GDPU_DISPCC_MDSS_AHB_CBCR     0x80a4u /* disp_cc_mdss_ahb_clk (SM8650) */
#define GDPU_DISPCC_MDSS_AHB1_CBCR    0xa020u /* disp_cc_mdss_ahb1_clk (SM8650) */
#define GDPU_DISPCC_MDSS_NON_GDSC_AHB 0xc004u /* disp_cc_mdss_non_gdsc_ahb_clk */

#define GDPU_CBCR_CLK_ENABLE          (1u << 0)
#define GDPU_CBCR_HW_CTL              (1u << 1)
#define GDPU_CBCR_CLK_OFF             (1u << 31)
#define GDPU_GDSCR_PWR_ON             (1u << 31)

#define GDPU_MDSS_PHYS                0x0ae00000ULL
#define GDPU_MDSS_SIZE                0x84000u
#define GDPU_MDP_OFF                  0x1000u
#define GDPU_SPLASH_PHYS              0xd5100000u
#define GDPU_SPLASH_SIZE              0x02b00000u /* 43.0 MiB reserved splash_region */
#define GDPU_SPLASH_SLOT_BYTES        0x00e00000u /* 14 MiB aligned (3 slots = 42 MiB) */

/* Wave 3A: 3-slot zero-copy splash_region pool [0xD5100000, 0xD7B00000).
 * Top 1 MiB [0xD7B00000, 0xD7C00000) stays untouched as a guard region.
 * Identity-mapped by /soc/qcom,smmu_sde_unsec_cb (SID 0x1c00). */
#define GDPU_ZC_SLOT_COUNT            3u
#define GDPU_ZC_WIDTH                 1264u
#define GDPU_ZC_HEIGHT                2780u
#define GDPU_ZC_STRIDE                5056u
#define GDPU_ZC_FRAME_BYTES           (GDPU_ZC_STRIDE * GDPU_ZC_HEIGHT) /* 14,055,680 B */
#define GDPU_ZC_POOL_BASE             GDPU_SPLASH_PHYS                  /* 0xd5100000 */
#define GDPU_ZC_POOL_END              (GDPU_SPLASH_PHYS + GDPU_ZC_SLOT_COUNT * GDPU_SPLASH_SLOT_BYTES) /* 0xd7b00000 */
#define GDPU_ZC_SLOT_NONE             0xffffffffu
#define GDPU_FLIP_LATCH_POLL_US       200u
#define GDPU_FLIP_PRE_WAIT_POLLS      50u   /* ~10 ms bounded wait for prior flush clear */
#define GDPU_FLIP_AR_WAIT_POLLS       90u   /* ~18 ms (>1 frame @ 60 Hz, >2 @ 120 Hz) */
#define GDPU_FLIP_START_WAIT_POLLS    125u  /* ~25 ms after explicit cmd-mode CTL_START */

#define GDPU_CTL_COUNT                6u
#define GDPU_CTL_BASE(n)              (GDPU_MDP_OFF + 0x15000u + 0x1000u * (n))
#define GDPU_CTL_LAYER(lm)            (4u * (lm))
#define GDPU_CTL_TOP                  0x014u
#define GDPU_CTL_FLUSH                0x018u
#define GDPU_CTL_START                0x01cu
#define GDPU_CTL_INTF_ACTIVE          0x0f4u
#define GDPU_CTL_FETCH_PIPE_ACTIVE    0x0fcu
#define GDPU_CTL_FLUSH_CTL            (1u << 17)
#define GDPU_CTL_FLUSH_ACTIVE         GDPU_CTL_FLUSH_CTL /* DPU 10.0 active-CTL master flush (sde_hw_ctl.c CTL_IDX=17) */

#define GDPU_SSPP_COUNT               10u
#define GDPU_SSPP_SRC_SIZE            0x00u
#define GDPU_SSPP_SRC_XY              0x08u
#define GDPU_SSPP_OUT_SIZE            0x0cu
#define GDPU_SSPP_OUT_XY              0x10u
#define GDPU_SSPP_SRC0_ADDR           0x14u
#define GDPU_SSPP_YSTRIDE0            0x24u
#define GDPU_SSPP_SRC_FORMAT          0x30u

#define GDPU_INTF1_BASE               0x36000u /* 0x0ae36000 (DSI0) */
#define GDPU_INTF_TIMING_EN           0x000u
#define GDPU_INTF_FRAME_COUNT         0x0acu   /* 0x0ae360ac */
#define GDPU_INTF_LINE_COUNT          0x0b0u   /* 0x0ae360b0 */
#define GDPU_INTF_TEAR_CHECK_EN       0x284u   /* 0x0ae36284 */
#define GDPU_INTF_TEAR_SYNC_VSYNC     0x288u   /* 0x0ae36288 */
#define GDPU_INTF_TEAR_LINE_COUNT     0x2b0u   /* 0x0ae362b0 */
#define GDPU_INTF_TEAR_AR_CONFIG      0x2b4u   /* 0x0ae362b4 */
#define GDPU_INTF_AR_ENABLE           (1u << 31)

/* AA577_P_3_A0020_dsc_cmd verified normal brightness & CoreBrightness curve constants */
#define GDPU_AA577_DBV_MIN            0u
#define GDPU_AA577_DBV_MIN_VISIBLE    16u
#define GDPU_AA577_DBV_DEFAULT        0x0666u /* 1638: stock oplus,dsi-brightness-default-level */
#define GDPU_AA577_DBV_MAX            0x0dbbu /* 3515: stock oplus,dsi-bl-normal-max-level (no HBM) */
#define GDPU_BL_MILLINITS_MIN         5000u
#define GDPU_BL_MILLINITS_MID         140000u
#define GDPU_BL_MILLINITS_MAX         400000u
#define GDPU_SLIDER16_MAX             65536u
#define GDPU_AA577_HZ_CMD_COUNT       8u

enum {
    GDPU_SPACE_GCC = 0u,
    GDPU_SPACE_DISPCC = 1u,
    GDPU_SPACE_MDSS = 2u
};

struct gdpu_io {
    void *cookie;
    int (*ensure_space)(void *, unsigned space);
    uint32_t (*read)(void *, unsigned space, unsigned offset);
    void (*write)(void *, unsigned space, unsigned offset, uint32_t value);
    void (*sleep_ms)(void *, unsigned ms);
    uint64_t (*now_us)(void *);
};

struct gdpu_clock_status {
    unsigned gcc_probed, gcc_ahb_ok;
    unsigned dispcc_probed, gdsc_on, int2_gdsc_on;
    unsigned ahb_ok, mdp_ok, vsync_ok, mdss_safe;
    uint32_t gcc_disp_ahb, gcc_qmip_ahb, gcc_hf_axi, gcc_disp_xo;
    uint32_t mdss_gdsc, mdss_int2_gdsc;
    uint32_t mdp_clk, vsync_clk, ahb_clk, ahb1_clk, non_gdsc_ahb;
};

struct gdpu_ctl_info {
    unsigned active, index;
    uint32_t layer0, top, flush, start, intf_active, fetch_active;
};

struct gdpu_sspp_info {
    unsigned active, index, hits_splash;
    uint32_t src_size, src_xy, out_size, out_xy, src0_addr, ystride0, format;
};

struct gdpu_telemetry {
    struct gdpu_clock_status clocks;
    unsigned mdss_probed, mdss_io_err;
    uint32_t mdss_hw_ver, mdp_hw_rev;
    unsigned dsi_ctl_found, dsi_ctl_index;
    unsigned active_ctl_count;
    struct gdpu_ctl_info ctls[GDPU_CTL_COUNT];
    unsigned active_sspp_count;
    uint32_t splash_pipe_mask;
    uint32_t primary_scanout_pa;
    struct gdpu_sspp_info sspps[GDPU_SSPP_COUNT];
    uint32_t intf1_timing_en, intf1_te_en, intf1_vsync_cfg, intf1_ar_cfg;
    uint32_t intf1_frame0, intf1_line0, intf1_frame1, intf1_line1;
    uint32_t intf1_frame_delta, measured_hz_x10;
    uint64_t sample_elapsed_us;
};

struct gdpu_hz_result {
    int error;
    unsigned requested_hz;
    unsigned mdss_safe, ar_paused, vsync_updated, reverted;
    unsigned failed_step;
    uint32_t before_delta, before_hz_x10;
    uint32_t after_delta, after_hz_x10;
    uint32_t revert_delta;
    uint32_t vsync_before, vsync_after, ar_cfg;
};

struct gdpu_dcs_step {
    uint8_t dt;
    uint8_t len;
    uint8_t data[10];
};

enum {
    GDPU_FLIP_OK = 0,
    GDPU_FLIP_DISABLED = 1,
    GDPU_FLIP_BAD_ARG = 2,
    GDPU_FLIP_BOUNDS = 3,
    GDPU_FLIP_CLOCK_GATED = 4,
    GDPU_FLIP_NO_SCANOUT = 5,
    GDPU_FLIP_IO_ERROR = 6,
    GDPU_FLIP_LATCH_TIMEOUT = 7,
    GDPU_FLIP_FALLBACK = 8
};

struct gdpu_flip_ops {
    const struct gdpu_io *dpu;
    void *cookie;
    void (*delay_us)(void *cookie, unsigned us);
    void (*clean_slot)(void *cookie, unsigned slot, uint32_t pa, uint32_t bytes);
};

struct gdpu_zc_state {
    unsigned opt_in;
    unsigned ready;
    unsigned fallback_active;
    unsigned fallback_reason;
    unsigned ctl_index;
    uint32_t pipe_mask;
    uint32_t flush_mask;
    uint32_t pipe_addr_off[GDPU_SSPP_COUNT];
    uint32_t pipe_ystride0[GDPU_SSPP_COUNT];
    uint32_t intf1_ar_cfg;
    unsigned need_start;
    uint32_t slot_pa[GDPU_ZC_SLOT_COUNT];
    unsigned active_slot;
    unsigned write_slot;
    unsigned boot_slot_free;
    unsigned next_cursor;
    uint32_t active_sspp_pa;
    uint64_t flips;
    uint64_t fallbacks;
    uint64_t start_kicks;
    uint64_t latch_polls;
};

#ifdef __cplusplus
#define GDPU_NULL nullptr
#else
#define GDPU_NULL ((void *)0)
#endif

static inline void gdpu_zero(void *dst, unsigned bytes)
{
    uint8_t *p = (uint8_t *)dst;
    for (unsigned i = 0u; i < bytes; i++) p[i] = 0u;
}

static inline const char *gdpu_sspp_name(unsigned idx)
{
    static const char *const names[GDPU_SSPP_COUNT] = {
        "vig0", "vig1", "vig2", "vig3",
        "dma0", "dma1", "dma2", "dma3", "dma4", "dma5"
    };
    return idx < GDPU_SSPP_COUNT ? names[idx] : "?";
}

static inline uint32_t gdpu_sspp_base(unsigned idx)
{
    static const uint32_t bases[GDPU_SSPP_COUNT] = {
        0x5000u, 0x7000u, 0x9000u, 0xb000u,
        0x25000u, 0x27000u, 0x29000u, 0x2b000u, 0x2d000u, 0x2f000u
    };
    return idx < GDPU_SSPP_COUNT ? bases[idx] : 0u;
}

static inline uint32_t gdpu_sspp_flush_bit(unsigned idx)
{
    static const uint32_t bits[GDPU_SSPP_COUNT] = {
        1u << 0, 1u << 1, 1u << 2, 1u << 18,
        1u << 11, 1u << 12, 1u << 24, 1u << 25, 1u << 13, 1u << 14
    };
    return idx < GDPU_SSPP_COUNT ? bits[idx] : 0u;
}

/* Read-only CBCR active check: CLK_OFF clear with enable/hwcg, or HWCG active. */
static inline unsigned gdpu_cbcr_active(uint32_t val)
{
    if (val == 0xffffffffu) return 0u;
    if ((val & GDPU_CBCR_HW_CTL) != 0u) return 1u;
    if ((val & GDPU_CBCR_CLK_ENABLE) != 0u && (val & GDPU_CBCR_CLK_OFF) == 0u) return 1u;
    return 0u;
}

static inline uint32_t gdpu_compute_hz_x10(uint32_t frame_delta, uint64_t elapsed_us)
{
    if (elapsed_us == 0ULL || frame_delta == 0u) return 0u;
    uint64_t num = (uint64_t)frame_delta * 10000000ULL + (elapsed_us / 2ULL);
    uint64_t q = num / elapsed_us;
    return q > 0xffffu ? 0xffffu : (uint32_t)q;
}

/* Strictly read-only SM8650 clock/GDSC gate probe. Never writes any register. */
static inline void gdpu_probe_clocks(const struct gdpu_io *io, struct gdpu_clock_status *out)
{
    if (!out) return;
    gdpu_zero(out, (unsigned)sizeof(*out));
    if (!io || !io->ensure_space || !io->read) return;
    if (!io->ensure_space(io->cookie, GDPU_SPACE_GCC)) return;
    out->gcc_probed = 1u;
    out->gcc_disp_ahb = io->read(io->cookie, GDPU_SPACE_GCC, GDPU_GCC_DISP_AHB_OFF);
    out->gcc_qmip_ahb = io->read(io->cookie, GDPU_SPACE_GCC, GDPU_GCC_QMIP_DISP_AHB_OFF);
    out->gcc_hf_axi = io->read(io->cookie, GDPU_SPACE_GCC, GDPU_GCC_DISP_HF_AXI_OFF);
    out->gcc_disp_xo = io->read(io->cookie, GDPU_SPACE_GCC, GDPU_GCC_DISP_XO_OFF);
    out->gcc_ahb_ok = gdpu_cbcr_active(out->gcc_disp_ahb);
    if (!out->gcc_ahb_ok) return;

    if (!io->ensure_space(io->cookie, GDPU_SPACE_DISPCC)) return;
    out->dispcc_probed = 1u;
    out->mdss_gdsc = io->read(io->cookie, GDPU_SPACE_DISPCC, GDPU_DISPCC_MDSS_GDSCR);
    out->mdss_int2_gdsc = io->read(io->cookie, GDPU_SPACE_DISPCC, GDPU_DISPCC_MDSS_INT2_GDSCR);
    out->mdp_clk = io->read(io->cookie, GDPU_SPACE_DISPCC, GDPU_DISPCC_MDSS_MDP_CBCR);
    out->vsync_clk = io->read(io->cookie, GDPU_SPACE_DISPCC, GDPU_DISPCC_MDSS_VSYNC_CBCR);
    out->ahb_clk = io->read(io->cookie, GDPU_SPACE_DISPCC, GDPU_DISPCC_MDSS_AHB_CBCR);
    out->ahb1_clk = io->read(io->cookie, GDPU_SPACE_DISPCC, GDPU_DISPCC_MDSS_AHB1_CBCR);
    out->non_gdsc_ahb = io->read(io->cookie, GDPU_SPACE_DISPCC, GDPU_DISPCC_MDSS_NON_GDSC_AHB);

    out->gdsc_on = (out->mdss_gdsc != 0xffffffffu && (out->mdss_gdsc & GDPU_GDSCR_PWR_ON) != 0u) ? 1u : 0u;
    out->int2_gdsc_on = (out->mdss_int2_gdsc != 0xffffffffu && (out->mdss_int2_gdsc & GDPU_GDSCR_PWR_ON) != 0u) ? 1u : 0u;
    out->ahb_ok = gdpu_cbcr_active(out->ahb_clk);
    out->mdp_ok = gdpu_cbcr_active(out->mdp_clk);
    out->vsync_ok = gdpu_cbcr_active(out->vsync_clk);
    out->mdss_safe = (out->gdsc_on && out->ahb_ok && out->mdp_ok) ? 1u : 0u;
}

static inline void gdpu_sample_intf1_100ms(const struct gdpu_io *io,
    uint32_t *frame0, uint32_t *line0, uint32_t *frame1, uint32_t *line1,
    uint32_t *delta_out, uint64_t *elapsed_us_out, uint32_t *hz_x10_out)
{
    uint32_t f0 = io->read(io->cookie, GDPU_SPACE_MDSS, GDPU_INTF1_BASE + GDPU_INTF_FRAME_COUNT);
    uint32_t l0 = io->read(io->cookie, GDPU_SPACE_MDSS, GDPU_INTF1_BASE + GDPU_INTF_LINE_COUNT);
    uint64_t t0 = io->now_us ? io->now_us(io->cookie) : 0ULL;
    if (io->sleep_ms) io->sleep_ms(io->cookie, 100u);
    uint32_t f1 = io->read(io->cookie, GDPU_SPACE_MDSS, GDPU_INTF1_BASE + GDPU_INTF_FRAME_COUNT);
    uint32_t l1 = io->read(io->cookie, GDPU_SPACE_MDSS, GDPU_INTF1_BASE + GDPU_INTF_LINE_COUNT);
    uint64_t t1 = io->now_us ? io->now_us(io->cookie) : 100000ULL;
    uint64_t dt = (t1 > t0) ? (t1 - t0) : 100000ULL;
    uint32_t df = f1 - f0;
    if (frame0) *frame0 = f0;
    if (line0) *line0 = l0;
    if (frame1) *frame1 = f1;
    if (line1) *line1 = l1;
    if (delta_out) *delta_out = df;
    if (elapsed_us_out) *elapsed_us_out = dt;
    if (hz_x10_out) *hz_x10_out = gdpu_compute_hz_x10(df, dt);
}

/* Wave 2A: Strictly read-only SM8650 MDSS DPU 10.0 telemetry + 100 ms INTF1 Hz probe. */
static inline int gdpu_read_telemetry(const struct gdpu_io *io, struct gdpu_telemetry *t)
{
    if (!t) return 0;
    gdpu_zero(t, (unsigned)sizeof(*t));
    if (!io || !io->ensure_space || !io->read) return 0;

    gdpu_probe_clocks(io, &t->clocks);
    if (!t->clocks.mdss_safe) return 0;
    if (!io->ensure_space(io->cookie, GDPU_SPACE_MDSS)) return 0;

    t->mdss_probed = 1u;
    t->mdss_hw_ver = io->read(io->cookie, GDPU_SPACE_MDSS, 0x0u);
    t->mdp_hw_rev = io->read(io->cookie, GDPU_SPACE_MDSS, GDPU_MDP_OFF);
    if (t->mdss_hw_ver == 0xffffffffu || t->mdp_hw_rev == 0xffffffffu) {
        t->mdss_io_err = 1u;
        return 0;
    }

    for (unsigned n = 0u; n < GDPU_CTL_COUNT; n++) {
        uint32_t c = GDPU_CTL_BASE(n);
        uint32_t intf = io->read(io->cookie, GDPU_SPACE_MDSS, c + GDPU_CTL_INTF_ACTIVE);
        uint32_t fetch = io->read(io->cookie, GDPU_SPACE_MDSS, c + GDPU_CTL_FETCH_PIPE_ACTIVE);
        uint32_t l0 = io->read(io->cookie, GDPU_SPACE_MDSS, c + GDPU_CTL_LAYER(0));
        if (intf == 0u && fetch == 0u && l0 == 0u) continue;
        struct gdpu_ctl_info *ci = &t->ctls[t->active_ctl_count++];
        ci->active = 1u;
        ci->index = n;
        ci->layer0 = l0;
        ci->top = io->read(io->cookie, GDPU_SPACE_MDSS, c + GDPU_CTL_TOP);
        ci->flush = io->read(io->cookie, GDPU_SPACE_MDSS, c + GDPU_CTL_FLUSH);
        ci->start = io->read(io->cookie, GDPU_SPACE_MDSS, c + GDPU_CTL_START);
        ci->intf_active = intf;
        ci->fetch_active = fetch;
        if (!t->dsi_ctl_found && (intf & 0x6u) != 0u) {
            t->dsi_ctl_found = 1u;
            t->dsi_ctl_index = n;
        }
    }

    for (unsigned p = 0u; p < GDPU_SSPP_COUNT; p++) {
        uint32_t b = gdpu_sspp_base(p);
        uint32_t addr = io->read(io->cookie, GDPU_SPACE_MDSS, b + GDPU_SSPP_SRC0_ADDR);
        uint32_t sz = io->read(io->cookie, GDPU_SPACE_MDSS, b + GDPU_SSPP_SRC_SIZE);
        if (addr == 0u && sz == 0u) continue;
        struct gdpu_sspp_info *si = &t->sspps[t->active_sspp_count++];
        si->active = 1u;
        si->index = p;
        si->src_size = sz;
        si->src_xy = io->read(io->cookie, GDPU_SPACE_MDSS, b + GDPU_SSPP_SRC_XY);
        si->out_size = io->read(io->cookie, GDPU_SPACE_MDSS, b + GDPU_SSPP_OUT_SIZE);
        si->out_xy = io->read(io->cookie, GDPU_SPACE_MDSS, b + GDPU_SSPP_OUT_XY);
        si->src0_addr = addr;
        si->ystride0 = io->read(io->cookie, GDPU_SPACE_MDSS, b + GDPU_SSPP_YSTRIDE0);
        si->format = io->read(io->cookie, GDPU_SPACE_MDSS, b + GDPU_SSPP_SRC_FORMAT);
        if (addr >= GDPU_SPLASH_PHYS && addr - GDPU_SPLASH_PHYS < GDPU_SPLASH_SIZE) {
            si->hits_splash = 1u;
            t->splash_pipe_mask |= (1u << p);
            if (t->primary_scanout_pa == 0u) t->primary_scanout_pa = addr;
        }
    }

    t->intf1_timing_en = io->read(io->cookie, GDPU_SPACE_MDSS, GDPU_INTF1_BASE + GDPU_INTF_TIMING_EN);
    t->intf1_te_en = io->read(io->cookie, GDPU_SPACE_MDSS, GDPU_INTF1_BASE + GDPU_INTF_TEAR_CHECK_EN);
    t->intf1_vsync_cfg = io->read(io->cookie, GDPU_SPACE_MDSS, GDPU_INTF1_BASE + GDPU_INTF_TEAR_SYNC_VSYNC);
    t->intf1_ar_cfg = io->read(io->cookie, GDPU_SPACE_MDSS, GDPU_INTF1_BASE + GDPU_INTF_TEAR_AR_CONFIG);

    gdpu_sample_intf1_100ms(io, &t->intf1_frame0, &t->intf1_line0,
        &t->intf1_frame1, &t->intf1_line1,
        &t->intf1_frame_delta, &t->sample_elapsed_us, &t->measured_hz_x10);
    return 1;
}

/* ---- AA577 Backlight DBV & CoreBrightness pure-integer perceptual curve ---- */
static inline const uint32_t *gdpu_bl_marketing_table(void)
{
    /* 11-point 5 + 395*x^1.55 perceptual curve in millinits (CoreBrightness contract). */
    static const uint32_t table[11] = {
        5000u, 16160u, 37660u, 66190u, 100550u, 140000u,
        184050u, 232340u, 284570u, 340520u, 400000u
    };
    return table;
}

static inline uint32_t gdpu_fixed_nits(uint64_t millinits)
{
    uint64_t v = ((millinits << 16) + 500ULL) / 1000ULL;
    return v > 0xffffffffULL ? 0xffffffffu : (uint32_t)v;
}

static inline uint32_t gdpu_fixed16_to_millinits(uint64_t fixed16)
{
    uint64_t max_fn = (uint64_t)gdpu_fixed_nits(GDPU_BL_MILLINITS_MAX);
    uint64_t clamped = fixed16 < max_fn ? fixed16 : max_fn;
    uint64_t mn = (clamped * 1000ULL + 32768ULL) >> 16;
    if (mn < GDPU_BL_MILLINITS_MIN) return GDPU_BL_MILLINITS_MIN;
    if (mn > GDPU_BL_MILLINITS_MAX) return GDPU_BL_MILLINITS_MAX;
    return (uint32_t)mn;
}

static inline uint32_t gdpu_millinits_to_dbv(uint32_t millinits)
{
    if (millinits <= GDPU_BL_MILLINITS_MIN) return GDPU_AA577_DBV_MIN_VISIBLE;
    if (millinits >= GDPU_BL_MILLINITS_MAX) return GDPU_AA577_DBV_MAX;
    uint64_t mn_span = (uint64_t)(GDPU_BL_MILLINITS_MAX - GDPU_BL_MILLINITS_MIN);
    uint64_t dbv_span = (uint64_t)(GDPU_AA577_DBV_MAX - GDPU_AA577_DBV_MIN_VISIBLE);
    uint64_t off = (uint64_t)(millinits - GDPU_BL_MILLINITS_MIN);
    return GDPU_AA577_DBV_MIN_VISIBLE + (uint32_t)((off * dbv_span + mn_span / 2ULL) / mn_span);
}

static inline uint32_t gdpu_dbv_to_millinits(uint32_t dbv)
{
    if (dbv <= GDPU_AA577_DBV_MIN_VISIBLE) return GDPU_BL_MILLINITS_MIN;
    if (dbv >= GDPU_AA577_DBV_MAX) return GDPU_BL_MILLINITS_MAX;
    uint64_t dbv_span = (uint64_t)(GDPU_AA577_DBV_MAX - GDPU_AA577_DBV_MIN_VISIBLE);
    uint64_t mn_span = (uint64_t)(GDPU_BL_MILLINITS_MAX - GDPU_BL_MILLINITS_MIN);
    uint64_t off = (uint64_t)(dbv - GDPU_AA577_DBV_MIN_VISIBLE);
    return GDPU_BL_MILLINITS_MIN + (uint32_t)((off * mn_span + dbv_span / 2ULL) / dbv_span);
}

static inline uint32_t gdpu_millinits_to_slider16(uint32_t millinits)
{
    const uint32_t *t = gdpu_bl_marketing_table();
    const unsigned segments = 10u;
    if (millinits <= t[0]) return 0u;
    if (millinits >= t[segments]) return GDPU_SLIDER16_MAX;
    for (unsigned i = 0u; i < segments; i++) {
        uint32_t lo = t[i], hi = t[i + 1u];
        if (millinits <= hi && hi > lo) {
            uint64_t span = (uint64_t)(hi - lo);
            uint64_t num = ((uint64_t)i * span + (uint64_t)(millinits - lo)) * (uint64_t)GDPU_SLIDER16_MAX;
            uint64_t den = (uint64_t)segments * span;
            return (uint32_t)((num + den / 2ULL) / den);
        }
    }
    return GDPU_SLIDER16_MAX;
}

static inline uint32_t gdpu_slider16_to_millinits(uint32_t slider16)
{
    const uint32_t *t = gdpu_bl_marketing_table();
    const unsigned segments = 10u;
    if (slider16 == 0u) return GDPU_BL_MILLINITS_MIN;
    if (slider16 >= GDPU_SLIDER16_MAX) return GDPU_BL_MILLINITS_MAX;
    uint64_t scaled = (uint64_t)slider16 * (uint64_t)segments;
    unsigned seg = (unsigned)(scaled / (uint64_t)GDPU_SLIDER16_MAX);
    if (seg >= segments) return GDPU_BL_MILLINITS_MAX;
    uint64_t rem = scaled - (uint64_t)seg * (uint64_t)GDPU_SLIDER16_MAX;
    uint64_t span = (uint64_t)(t[seg + 1u] - t[seg]);
    return t[seg] + (uint32_t)((rem * span + (uint64_t)(GDPU_SLIDER16_MAX / 2u)) / (uint64_t)GDPU_SLIDER16_MAX);
}

/* Map COM7 display.brightness <0..100> onto AA577 normal DBV 0x0000..0x0dbb. */
static inline uint32_t gdpu_aa577_pct_to_dbv(unsigned percent)
{
    if (percent == 0u) return 0u;
    if (percent >= 100u) return GDPU_AA577_DBV_MAX;
    uint32_t span = GDPU_AA577_DBV_MAX - GDPU_AA577_DBV_MIN_VISIBLE;
    return GDPU_AA577_DBV_MIN_VISIBLE + (((percent - 1u) * span + 49u) / 99u);
}

/* Pack AA577 inverted-DBV DCS 0x51 payload: {0x51, hi, lo} clamped <= 0x0dbb. */
static inline uint32_t gdpu_aa577_pack_dbv(uint32_t dbv, uint8_t out[3])
{
    if (dbv > GDPU_AA577_DBV_MAX) dbv = GDPU_AA577_DBV_MAX;
    out[0] = 0x51u;
    out[1] = (uint8_t)((dbv >> 8) & 0xffu);
    out[2] = (uint8_t)(dbv & 0xffu);
    return dbv;
}

/* Transmit AA577 DBV 0x51 hi lo via DSI0 while preserving power-on tracking. */
static inline int gdpu_aa577_set_dbv(const struct gdp_io *dsi_io, struct gdp_state *dsi_state,
    uint32_t dbv, unsigned sync_vblank, unsigned *vblank_synced)
{
    if (vblank_synced) *vblank_synced = 0u;
    if (!dsi_io || !dsi_state) return GDP_ARGUMENT;
    if (dsi_state->frozen) return (int)(dsi_state->error = GDP_FROZEN);
    uint8_t pkt[3];
    (void)gdpu_aa577_pack_dbv(dbv, pkt);
    if (sync_vblank) {
        unsigned vb = gdp_wait_vblank(dsi_io);
        if (vblank_synced) *vblank_synced = vb;
    }
    unsigned was_known = dsi_state->known, was_on = dsi_state->on;
    unsigned acked = 0u;
    int err = gdp_send_dcs(dsi_io, dsi_state, 0x39u, pkt, 3u, &acked);
    if (err == GDP_OK && acked) {
        dsi_state->known = was_known;
        dsi_state->on = was_on;
    }
    return err;
}

/* Verified stock runtime.dtb 8-command AA577 60 Hz / 120 Hz DCS sequences. */
static inline const struct gdpu_dcs_step *gdpu_aa577_hz_cmds(unsigned hz)
{
    static const struct gdpu_dcs_step cmds_120[GDPU_AA577_HZ_CMD_COUNT] = {
        { 0x39u, 4u, { 0xffu, 0x5au, 0xa5u, 0x00u, 0u, 0u, 0u, 0u, 0u, 0u } },
        { 0x15u, 2u, { 0x60u, 0x00u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u } },
        { 0x39u, 4u, { 0xffu, 0x5au, 0xa5u, 0x02u, 0u, 0u, 0u, 0u, 0u, 0u } },
        { 0x39u, 9u, { 0xb0u, 0x00u, 0x80u, 0x00u, 0x10u, 0x00u, 0x00u, 0x00u, 0x00u, 0u } },
        { 0x39u, 4u, { 0xffu, 0x5au, 0xa5u, 0x2du, 0u, 0u, 0u, 0u, 0u, 0u } },
        { 0x39u, 3u, { 0x83u, 0x00u, 0x00u, 0u, 0u, 0u, 0u, 0u, 0u, 0u } },
        { 0x15u, 2u, { 0xf2u, 0x00u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u } },
        { 0x39u, 4u, { 0xffu, 0x5au, 0xa5u, 0x00u, 0u, 0u, 0u, 0u, 0u, 0u } }
    };
    static const struct gdpu_dcs_step cmds_60[GDPU_AA577_HZ_CMD_COUNT] = {
        { 0x39u, 4u, { 0xffu, 0x5au, 0xa5u, 0x00u, 0u, 0u, 0u, 0u, 0u, 0u } },
        { 0x15u, 2u, { 0x60u, 0x00u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u } },
        { 0x39u, 4u, { 0xffu, 0x5au, 0xa5u, 0x02u, 0u, 0u, 0u, 0u, 0u, 0u } },
        { 0x39u, 9u, { 0xb0u, 0x00u, 0x80u, 0x00u, 0x10u, 0x00u, 0x00u, 0x00u, 0x00u, 0u } },
        { 0x39u, 4u, { 0xffu, 0x5au, 0xa5u, 0x2du, 0u, 0u, 0u, 0u, 0u, 0u } },
        { 0x39u, 3u, { 0x83u, 0x01u, 0x00u, 0u, 0u, 0u, 0u, 0u, 0u, 0u } },
        { 0x15u, 2u, { 0xf2u, 0x01u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u } },
        { 0x39u, 4u, { 0xffu, 0x5au, 0xa5u, 0x00u, 0u, 0u, 0u, 0u, 0u, 0u } }
    };
    if (hz == 120u) return cmds_120;
    if (hz == 60u) return cmds_60;
    return GDPU_NULL;
}

static inline int gdpu_aa577_send_hz_seq(const struct gdp_io *dsi_io, struct gdp_state *dsi_state,
    unsigned hz, unsigned *failed_step)
{
    const struct gdpu_dcs_step *steps = gdpu_aa577_hz_cmds(hz);
    if (!steps) return GDP_ARGUMENT;
    unsigned was_known = dsi_state->known, was_on = dsi_state->on;
    for (unsigned k = 0u; k < GDPU_AA577_HZ_CMD_COUNT; k++) {
        unsigned acked = 0u;
        int err = gdp_send_dcs(dsi_io, dsi_state, steps[k].dt, steps[k].data, steps[k].len, &acked);
        if (err != GDP_OK) {
            if (failed_step) *failed_step = k;
            return err;
        }
        dsi_io->delay_us(dsi_io->cookie, 20u);
    }
    dsi_state->known = was_known;
    dsi_state->on = was_on;
    return GDP_OK;
}

static inline void gdpu_wait_dsi_idle(const struct gdp_io *dsi_io)
{
    for (unsigned w = 0u; w < 4000u; w++) {
        uint32_t st = dsi_io->read(dsi_io->cookie, 8u);
        if (st == 0xffffffffu || (st & 6u) == 0u) break;
        dsi_io->delay_us(dsi_io->cookie, 10u);
    }
}

/* Wave 2B: Switch AA577 physical OLED refresh rate between 60 Hz and 120 Hz.
 * Safely pauses/resumes INTF1_TEAR_AUTOREFRESH_CONFIG when MDSS clocks are
 * confirmed active, scales INTF_TEAR_SYNC_VSYNC when crossing 60<->120 Hz,
 * verifies INTF1 frame progression over 100 ms, and auto-reverts on stall. */
static inline int gdpu_aa577_set_hz(const struct gdp_io *dsi_io, struct gdp_state *dsi_state,
    const struct gdpu_io *dpu_io, unsigned target_hz, struct gdpu_hz_result *res)
{
    if (res) {
        gdpu_zero(res, (unsigned)sizeof(*res));
        res->requested_hz = target_hz;
    }
    if (!dsi_io || !dsi_state || !dsi_io->read || !dsi_io->write || !dsi_io->delay_us) {
        if (res) res->error = GDP_ARGUMENT;
        return GDP_ARGUMENT;
    }
    if (target_hz != 60u && target_hz != 120u) {
        if (res) res->error = GDP_ARGUMENT;
        return GDP_ARGUMENT;
    }
    if (dsi_state->frozen) {
        int err = (int)(dsi_state->error = GDP_FROZEN);
        if (res) res->error = err;
        return err;
    }

    unsigned mdss_safe = 0u;
    uint32_t ar_saved = 0u, vsync_saved = 0u, vsync_new = 0u;
    uint32_t before_delta = 0u, before_hz_x10 = 0u;
    if (dpu_io && dpu_io->ensure_space && dpu_io->read && dpu_io->write) {
        struct gdpu_clock_status clk;
        gdpu_probe_clocks(dpu_io, &clk);
        if (clk.mdss_safe && dpu_io->ensure_space(dpu_io->cookie, GDPU_SPACE_MDSS)) {
            uint32_t ver = dpu_io->read(dpu_io->cookie, GDPU_SPACE_MDSS, 0x0u);
            if (ver != 0xffffffffu) {
                mdss_safe = 1u;
                gdpu_sample_intf1_100ms(dpu_io, GDPU_NULL, GDPU_NULL, GDPU_NULL, GDPU_NULL, &before_delta, GDPU_NULL, &before_hz_x10);
                ar_saved = dpu_io->read(dpu_io->cookie, GDPU_SPACE_MDSS, GDPU_INTF1_BASE + GDPU_INTF_TEAR_AR_CONFIG);
                vsync_saved = dpu_io->read(dpu_io->cookie, GDPU_SPACE_MDSS, GDPU_INTF1_BASE + GDPU_INTF_TEAR_SYNC_VSYNC);
                vsync_new = vsync_saved;
                if (res) {
                    res->mdss_safe = 1u;
                    res->before_delta = before_delta;
                    res->before_hz_x10 = before_hz_x10;
                    res->ar_cfg = ar_saved;
                    res->vsync_before = vsync_saved;
                    res->vsync_after = vsync_saved;
                }
            }
        }
    }

    unsigned ar_paused = 0u;
    if (mdss_safe && (ar_saved & GDPU_INTF_AR_ENABLE) != 0u) {
        dpu_io->write(dpu_io->cookie, GDPU_SPACE_MDSS,
            GDPU_INTF1_BASE + GDPU_INTF_TEAR_AR_CONFIG, ar_saved & ~GDPU_INTF_AR_ENABLE);
        ar_paused = 1u;
        if (res) res->ar_paused = 1u;
        gdpu_wait_dsi_idle(dsi_io);
    } else {
        (void)gdp_wait_vblank(dsi_io);
    }

    unsigned failed_step = 0u;
    int err = gdpu_aa577_send_hz_seq(dsi_io, dsi_state, target_hz, &failed_step);
    if (err != GDP_OK) {
        if (ar_paused) {
            dpu_io->write(dpu_io->cookie, GDPU_SPACE_MDSS,
                GDPU_INTF1_BASE + GDPU_INTF_TEAR_AR_CONFIG, ar_saved);
        }
        if (res) {
            res->error = err;
            res->failed_step = failed_step;
        }
        return err;
    }

    if (mdss_safe) {
        uint32_t cnt = vsync_saved & 0x7ffffu;
        if (target_hz == 120u && before_hz_x10 >= 450u && before_hz_x10 <= 750u && cnt >= 80u && cnt <= 400u) {
            vsync_new = (vsync_saved & ~0x7ffffu) | (cnt / 2u);
            dpu_io->write(dpu_io->cookie, GDPU_SPACE_MDSS, GDPU_INTF1_BASE + GDPU_INTF_TEAR_SYNC_VSYNC, vsync_new);
            if (res) { res->vsync_updated = 1u; res->vsync_after = vsync_new; }
        } else if (target_hz == 60u && before_hz_x10 >= 1000u && before_hz_x10 <= 1350u && cnt >= 40u && cnt <= 200u) {
            vsync_new = (vsync_saved & ~0x7ffffu) | (cnt * 2u);
            dpu_io->write(dpu_io->cookie, GDPU_SPACE_MDSS, GDPU_INTF1_BASE + GDPU_INTF_TEAR_SYNC_VSYNC, vsync_new);
            if (res) { res->vsync_updated = 1u; res->vsync_after = vsync_new; }
        }
        if (ar_paused) {
            dpu_io->write(dpu_io->cookie, GDPU_SPACE_MDSS,
                GDPU_INTF1_BASE + GDPU_INTF_TEAR_AR_CONFIG, ar_saved);
        }
        uint32_t after_delta = 0u, after_hz_x10 = 0u;
        gdpu_sample_intf1_100ms(dpu_io, GDPU_NULL, GDPU_NULL, GDPU_NULL, GDPU_NULL, &after_delta, GDPU_NULL, &after_hz_x10);
        if (res) {
            res->after_delta = after_delta;
            res->after_hz_x10 = after_hz_x10;
        }
        /* Safety auto-revert if INTF1 stalled after switch while it was previously ticking. */
        if (after_delta == 0u && before_delta > 0u) {
            unsigned revert_hz = (target_hz == 120u) ? 60u : 120u;
            if (ar_paused) {
                dpu_io->write(dpu_io->cookie, GDPU_SPACE_MDSS,
                    GDPU_INTF1_BASE + GDPU_INTF_TEAR_AR_CONFIG, ar_saved & ~GDPU_INTF_AR_ENABLE);
                gdpu_wait_dsi_idle(dsi_io);
            }
            (void)gdpu_aa577_send_hz_seq(dsi_io, dsi_state, revert_hz, GDPU_NULL);
            dpu_io->write(dpu_io->cookie, GDPU_SPACE_MDSS,
                GDPU_INTF1_BASE + GDPU_INTF_TEAR_SYNC_VSYNC, vsync_saved);
            if (ar_paused) {
                dpu_io->write(dpu_io->cookie, GDPU_SPACE_MDSS,
                    GDPU_INTF1_BASE + GDPU_INTF_TEAR_AR_CONFIG, ar_saved);
            }
            uint32_t rev_delta = 0u;
            gdpu_sample_intf1_100ms(dpu_io, GDPU_NULL, GDPU_NULL, GDPU_NULL, GDPU_NULL, &rev_delta, GDPU_NULL, GDPU_NULL);
            if (res) {
                res->reverted = 1u;
                res->revert_delta = rev_delta;
                res->vsync_after = vsync_saved;
                res->error = GDP_TIMEOUT;
            }
            return GDP_TIMEOUT;
        }
    }
    if (res) res->error = GDP_OK;
    return GDP_OK;
}

/* ---- Wave 3A: 3-slot splash_region zero-copy allocator & DPU hardware flip ---- */
static inline uint32_t gdpu_zc_slot_pa(unsigned slot)
{
    if (slot >= GDPU_ZC_SLOT_COUNT) return 0u;
    return GDPU_ZC_POOL_BASE + slot * GDPU_SPLASH_SLOT_BYTES;
}

/* Strictly verify [pa, pa + bytes) lies inside the 3-slot pool [0xD5100000, 0xD7B00000). */
static inline unsigned gdpu_zc_pa_in_pool(uint32_t pa, uint32_t bytes)
{
    if (bytes == 0u || bytes > GDPU_SPLASH_SLOT_BYTES) return 0u;
    if (pa < GDPU_ZC_POOL_BASE || pa >= GDPU_ZC_POOL_END) return 0u;
    if ((pa & 0x3fu) != 0u) return 0u;
    if ((uint64_t)pa + (uint64_t)bytes > (uint64_t)GDPU_ZC_POOL_END) return 0u;
    return 1u;
}

/* Verify a per-pipe SSPP_SRC0_ADDR lies inside its exact slot [slot_pa, slot_pa + 14 MiB). */
static inline unsigned gdpu_zc_pipe_pa_in_slot(unsigned slot, uint32_t pipe_pa, uint32_t pipe_off)
{
    if (slot >= GDPU_ZC_SLOT_COUNT) return 0u;
    if (pipe_off >= GDPU_ZC_STRIDE || (pipe_off & 3u) != 0u) return 0u;
    uint32_t base = gdpu_zc_slot_pa(slot);
    if (pipe_pa != base + pipe_off) return 0u;
    if ((pipe_pa & 3u) != 0u) return 0u;
    uint64_t span = (uint64_t)(GDPU_ZC_FRAME_BYTES - pipe_off);
    if ((uint64_t)pipe_pa + span > (uint64_t)base + (uint64_t)GDPU_SPLASH_SLOT_BYTES) return 0u;
    if ((uint64_t)pipe_pa + span > (uint64_t)GDPU_ZC_POOL_END) return 0u;
    return 1u;
}

/* Strict MDSS-only write whitelist shared by kernel MMIO adapter and host tests.
 * Always permits Wave 2B INTF1 AR/VSYNC; permits CTL FLUSH/START and SSPP
 * SRC0_ADDR/YSTRIDE0 ONLY for the discovered scanout path when opt_in == 1. */
static inline unsigned gdpu_mdss_write_allowed(const struct gdpu_zc_state *zc, unsigned offset)
{
    if ((offset & 3u) != 0u || offset >= GDPU_MDSS_SIZE) return 0u;
    if (offset == (GDPU_INTF1_BASE + GDPU_INTF_TEAR_AR_CONFIG) ||
        offset == (GDPU_INTF1_BASE + GDPU_INTF_TEAR_SYNC_VSYNC)) {
        return 1u;
    }
    if (!zc || !zc->opt_in || zc->fallback_active ||
        zc->pipe_mask == 0u || zc->ctl_index >= GDPU_CTL_COUNT) {
        return 0u;
    }
    uint32_t ctl_base = GDPU_CTL_BASE(zc->ctl_index);
    if (offset == ctl_base + GDPU_CTL_FLUSH || offset == ctl_base + GDPU_CTL_START) {
        return 1u;
    }
    for (unsigned p = 0u; p < GDPU_SSPP_COUNT; p++) {
        if ((zc->pipe_mask & (1u << p)) == 0u) continue;
        uint32_t sspp_base = gdpu_sspp_base(p);
        if (offset == sspp_base + GDPU_SSPP_SRC0_ADDR ||
            offset == sspp_base + GDPU_SSPP_YSTRIDE0) {
            return 1u;
        }
    }
    return 0u;
}

/* Strictly read-only Wave 3A discovery: verifies opt-in, live SM8650 clocks,
 * active DSI CTL, and SSPP pipe(s) scanning 0xD5100000 with stride 5056. */
static inline int gdpu_zc_init(struct gdpu_zc_state *zc, const struct gdpu_io *dpu_io, unsigned opt_in)
{
    if (!zc) return GDPU_FLIP_BAD_ARG;
    gdpu_zero(zc, (unsigned)sizeof(*zc));
    for (unsigned s = 0u; s < GDPU_ZC_SLOT_COUNT; s++) {
        zc->slot_pa[s] = gdpu_zc_slot_pa(s);
    }
    zc->active_slot = 0u;
    zc->write_slot = GDPU_ZC_SLOT_NONE;
    zc->next_cursor = 1u;
    zc->active_sspp_pa = GDPU_SPLASH_PHYS;
    zc->opt_in = (opt_in != 0u) ? 1u : 0u;
    if (!zc->opt_in) {
        zc->fallback_reason = GDPU_FLIP_DISABLED;
        return GDPU_FLIP_DISABLED;
    }
    if (!dpu_io || !dpu_io->ensure_space || !dpu_io->read || !dpu_io->write) {
        zc->fallback_reason = GDPU_FLIP_BAD_ARG;
        return GDPU_FLIP_BAD_ARG;
    }

    struct gdpu_clock_status clk;
    gdpu_probe_clocks(dpu_io, &clk);
    if (!clk.mdss_safe) {
        zc->fallback_reason = GDPU_FLIP_CLOCK_GATED;
        return GDPU_FLIP_CLOCK_GATED;
    }
    if (!dpu_io->ensure_space(dpu_io->cookie, GDPU_SPACE_MDSS)) {
        zc->fallback_reason = GDPU_FLIP_IO_ERROR;
        return GDPU_FLIP_IO_ERROR;
    }
    uint32_t mdss_ver = dpu_io->read(dpu_io->cookie, GDPU_SPACE_MDSS, 0x0u);
    uint32_t mdp_rev = dpu_io->read(dpu_io->cookie, GDPU_SPACE_MDSS, GDPU_MDP_OFF);
    if (mdss_ver == 0xffffffffu || mdp_rev == 0xffffffffu || mdss_ver == 0u || mdp_rev == 0u) {
        zc->fallback_reason = GDPU_FLIP_IO_ERROR;
        return GDPU_FLIP_IO_ERROR;
    }

    unsigned dsi_ctl_found = 0u, dsi_ctl_idx = 0u;
    for (unsigned n = 0u; n < GDPU_CTL_COUNT; n++) {
        uint32_t c = GDPU_CTL_BASE(n);
        uint32_t intf = dpu_io->read(dpu_io->cookie, GDPU_SPACE_MDSS, c + GDPU_CTL_INTF_ACTIVE);
        if (intf != 0xffffffffu && (intf & 0x6u) != 0u) {
            dsi_ctl_found = 1u;
            dsi_ctl_idx = n;
            break;
        }
    }
    if (!dsi_ctl_found) {
        zc->fallback_reason = GDPU_FLIP_NO_SCANOUT;
        return GDPU_FLIP_NO_SCANOUT;
    }

    uint32_t pipe_mask = 0u;
    uint32_t flush_bits = 0u;
    unsigned saw_splash_base = 0u;
    for (unsigned p = 0u; p < GDPU_SSPP_COUNT; p++) {
        uint32_t b = gdpu_sspp_base(p);
        uint32_t addr = dpu_io->read(dpu_io->cookie, GDPU_SPACE_MDSS, b + GDPU_SSPP_SRC0_ADDR);
        uint32_t sz = dpu_io->read(dpu_io->cookie, GDPU_SPACE_MDSS, b + GDPU_SSPP_SRC_SIZE);
        if (addr == 0u || addr == 0xffffffffu || sz == 0u || sz == 0xffffffffu) continue;
        if (addr < GDPU_SPLASH_PHYS || addr - GDPU_SPLASH_PHYS >= GDPU_ZC_STRIDE) continue;
        uint32_t off = addr - GDPU_SPLASH_PHYS;
        if ((off & 3u) != 0u) continue;
        uint32_t stride = dpu_io->read(dpu_io->cookie, GDPU_SPACE_MDSS, b + GDPU_SSPP_YSTRIDE0);
        if (stride == 0xffffffffu || (stride & 0xffffu) != GDPU_ZC_STRIDE) {
            zc->fallback_reason = GDPU_FLIP_NO_SCANOUT;
            return GDPU_FLIP_NO_SCANOUT;
        }
        uint32_t fbit = gdpu_sspp_flush_bit(p);
        if (fbit == 0u) continue;
        pipe_mask |= (1u << p);
        flush_bits |= fbit;
        zc->pipe_addr_off[p] = off;
        zc->pipe_ystride0[p] = stride;
        if (addr == GDPU_SPLASH_PHYS) saw_splash_base = 1u;
    }
    if (pipe_mask == 0u || flush_bits == 0u || !saw_splash_base) {
        zc->fallback_reason = GDPU_FLIP_NO_SCANOUT;
        return GDPU_FLIP_NO_SCANOUT;
    }

    uint32_t ar_cfg = dpu_io->read(dpu_io->cookie, GDPU_SPACE_MDSS,
        GDPU_INTF1_BASE + GDPU_INTF_TEAR_AR_CONFIG);
    if (ar_cfg == 0xffffffffu) ar_cfg = 0u;

    zc->ctl_index = dsi_ctl_idx;
    zc->pipe_mask = pipe_mask;
    zc->flush_mask = GDPU_CTL_FLUSH_ACTIVE | flush_bits;
    zc->intf1_ar_cfg = ar_cfg;
    zc->need_start = ((ar_cfg & GDPU_INTF_AR_ENABLE) == 0u) ? 1u : 0u;
    zc->ready = 1u;
    zc->fallback_active = 0u;
    zc->fallback_reason = GDPU_FLIP_OK;
    return GDPU_FLIP_OK;
}

/* Acquire next free back slot (round-robin across 3 slots).
 * Guarantees: never returns active_slot, never returns an already checked-out
 * write_slot, and never reclaims ABL slot 0 before a flip away from slot 0 latches. */
static inline int gdpu_zc_acquire_back_slot(struct gdpu_zc_state *zc, unsigned *slot_out)
{
    if (!zc || !slot_out) return GDPU_FLIP_BAD_ARG;
    if (!zc->opt_in) return GDPU_FLIP_DISABLED;
    if (zc->fallback_active) return GDPU_FLIP_FALLBACK;
    if (!zc->ready) return GDPU_FLIP_NO_SCANOUT;

    for (unsigned attempt = 0u; attempt < GDPU_ZC_SLOT_COUNT; attempt++) {
        unsigned cand = (zc->next_cursor + attempt) % GDPU_ZC_SLOT_COUNT;
        if (cand == zc->active_slot) continue;
        if (cand == zc->write_slot) continue;
        if (cand == 0u && !zc->boot_slot_free) continue;
        if (!gdpu_zc_pa_in_pool(zc->slot_pa[cand], GDPU_ZC_FRAME_BYTES) ||
            zc->slot_pa[cand] != gdpu_zc_slot_pa(cand)) {
            return GDPU_FLIP_BOUNDS;
        }
        zc->write_slot = cand;
        zc->next_cursor = (cand + 1u) % GDPU_ZC_SLOT_COUNT;
        *slot_out = cand;
        return GDPU_FLIP_OK;
    }
    return GDPU_FLIP_BOUNDS;
}

static inline void gdpu_zc_abort_back_slot(struct gdpu_zc_state *zc, unsigned slot)
{
    if (!zc) return;
    if (zc->write_slot == slot) {
        zc->write_slot = GDPU_ZC_SLOT_NONE;
        if (slot < GDPU_ZC_SLOT_COUNT) {
            zc->next_cursor = slot;
        }
    }
}

static inline void gdpu_zc_delay_poll(const struct gdpu_flip_ops *ops)
{
    if (ops->delay_us) {
        ops->delay_us(ops->cookie, GDPU_FLIP_LATCH_POLL_US);
    } else if (ops->dpu && ops->dpu->sleep_ms) {
        ops->dpu->sleep_ms(ops->dpu->cookie, 1u);
    }
}

static inline unsigned gdpu_zc_wait_flush_clear(const struct gdpu_flip_ops *ops,
    uint32_t ctl_base, uint32_t flush_mask, unsigned max_polls,
    uint64_t *polls_acc, unsigned *io_err)
{
    unsigned limit = max_polls;
    if (!ops->delay_us && limit > 25u) {
        /* 1 ms sleep fallback: keep timeout bounded to ~25 ms. */
        limit = 25u;
    }
    if (io_err) *io_err = 0u;
    for (unsigned w = 0u; w < limit; w++) {
        uint32_t v = ops->dpu->read(ops->dpu->cookie, GDPU_SPACE_MDSS, ctl_base + GDPU_CTL_FLUSH);
        if (polls_acc) (*polls_acc)++;
        if (v == 0xffffffffu) {
            if (io_err) *io_err = 1u;
            return 0u;
        }
        if ((v & flush_mask) == 0u) return 1u;
        if (w + 1u < limit) gdpu_zc_delay_poll(ops);
    }
    return 0u;
}

static inline void gdpu_zc_enter_fallback(struct gdpu_zc_state *zc,
    const struct gdpu_flip_ops *ops, unsigned reason, unsigned restore_slot0)
{
    if (!zc) return;
    if (restore_slot0 && ops && ops->dpu && ops->dpu->ensure_space &&
        ops->dpu->read && ops->dpu->write && zc->ctl_index < GDPU_CTL_COUNT &&
        zc->pipe_mask != 0u && zc->flush_mask != 0u) {
        struct gdpu_clock_status clk;
        gdpu_probe_clocks(ops->dpu, &clk);
        if (clk.mdss_safe && ops->dpu->ensure_space(ops->dpu->cookie, GDPU_SPACE_MDSS)) {
            uint32_t ctl_base = GDPU_CTL_BASE(zc->ctl_index);
            for (unsigned p = 0u; p < GDPU_SSPP_COUNT; p++) {
                if ((zc->pipe_mask & (1u << p)) == 0u) continue;
                uint32_t pipe_pa = GDPU_SPLASH_PHYS + zc->pipe_addr_off[p];
                if (!gdpu_zc_pipe_pa_in_slot(0u, pipe_pa, zc->pipe_addr_off[p])) continue;
                uint32_t b = gdpu_sspp_base(p);
                uint32_t stride = (zc->pipe_ystride0[p] & 0xffff0000u) | GDPU_ZC_STRIDE;
                ops->dpu->write(ops->dpu->cookie, GDPU_SPACE_MDSS, b + GDPU_SSPP_SRC0_ADDR, pipe_pa);
                ops->dpu->write(ops->dpu->cookie, GDPU_SPACE_MDSS, b + GDPU_SSPP_YSTRIDE0, stride);
            }
            ops->dpu->write(ops->dpu->cookie, GDPU_SPACE_MDSS, ctl_base + GDPU_CTL_FLUSH, zc->flush_mask);
            ops->dpu->write(ops->dpu->cookie, GDPU_SPACE_MDSS, ctl_base + GDPU_CTL_START, 1u);
        }
    }
    zc->ready = 0u;
    zc->fallback_active = 1u;
    zc->fallback_reason = reason;
    zc->active_slot = 0u;
    zc->active_sspp_pa = GDPU_SPLASH_PHYS;
    zc->write_slot = GDPU_ZC_SLOT_NONE;
    zc->fallbacks++;
}

/* Wave 3A hardware page-flip primitive:
 * 1) Strict opt-in + slot/pipe bounds validation inside [0xD5100000, 0xD7B00000)
 * 2) Live SM8650 GCC/DISPCC clock-active check before touching MDSS
 * 3) PoC cache clean / WC drain callback before reprogramming scanout address
 * 4) SSPP_SRC0_ADDR (+0x14) + preserved SSPP_SRC_YSTRIDE0 (+0x24 = 5056) write
 * 5) DPU 10.0 active-CTL flush: CTL_FLUSH = pipe_bits | GDPU_CTL_FLUSH_ACTIVE
 * 6) Cmd-mode CTL_START=1 kick if needed + bounded latch confirmation
 * 7) Immediate automatic fallback to slot 0 on any clock drop, IO error, or stall */
static inline int gdpu_flip_slot(struct gdpu_zc_state *zc,
    const struct gdpu_flip_ops *ops, unsigned slot)
{
    if (!zc || !ops || !ops->dpu || !ops->dpu->ensure_space ||
        !ops->dpu->read || !ops->dpu->write) {
        return GDPU_FLIP_BAD_ARG;
    }
    if (!zc->opt_in) return GDPU_FLIP_DISABLED;
    if (zc->fallback_active) {
        zc->fallbacks++;
        return GDPU_FLIP_FALLBACK;
    }
    if (!zc->ready || zc->pipe_mask == 0u || zc->flush_mask == 0u ||
        zc->ctl_index >= GDPU_CTL_COUNT) {
        return GDPU_FLIP_NO_SCANOUT;
    }
    if (slot >= GDPU_ZC_SLOT_COUNT) return GDPU_FLIP_BOUNDS;

    uint32_t slot_pa = zc->slot_pa[slot];
    if (slot_pa != gdpu_zc_slot_pa(slot) ||
        !gdpu_zc_pa_in_pool(slot_pa, GDPU_ZC_FRAME_BYTES)) {
        return GDPU_FLIP_BOUNDS;
    }
    for (unsigned p = 0u; p < GDPU_SSPP_COUNT; p++) {
        if ((zc->pipe_mask & (1u << p)) == 0u) continue;
        uint32_t pipe_pa = slot_pa + zc->pipe_addr_off[p];
        if (!gdpu_zc_pipe_pa_in_slot(slot, pipe_pa, zc->pipe_addr_off[p]) ||
            (zc->pipe_ystride0[p] & 0xffffu) != GDPU_ZC_STRIDE) {
            return GDPU_FLIP_BOUNDS;
        }
    }

    struct gdpu_clock_status clk;
    gdpu_probe_clocks(ops->dpu, &clk);
    if (!clk.mdss_safe) {
        gdpu_zc_enter_fallback(zc, ops, GDPU_FLIP_CLOCK_GATED, 0u);
        return GDPU_FLIP_CLOCK_GATED;
    }
    if (!ops->dpu->ensure_space(ops->dpu->cookie, GDPU_SPACE_MDSS)) {
        gdpu_zc_enter_fallback(zc, ops, GDPU_FLIP_IO_ERROR, 0u);
        return GDPU_FLIP_IO_ERROR;
    }

    uint32_t ctl_base = GDPU_CTL_BASE(zc->ctl_index);
    uint32_t pre_flush = ops->dpu->read(ops->dpu->cookie, GDPU_SPACE_MDSS, ctl_base + GDPU_CTL_FLUSH);
    if (pre_flush == 0xffffffffu) {
        gdpu_zc_enter_fallback(zc, ops, GDPU_FLIP_IO_ERROR, 0u);
        return GDPU_FLIP_IO_ERROR;
    }
    if ((pre_flush & zc->flush_mask) != 0u) {
        unsigned pre_io_err = 0u;
        if (!gdpu_zc_wait_flush_clear(ops, ctl_base, zc->flush_mask,
                GDPU_FLIP_PRE_WAIT_POLLS, &zc->latch_polls, &pre_io_err)) {
            int err = pre_io_err ? GDPU_FLIP_IO_ERROR : GDPU_FLIP_LATCH_TIMEOUT;
            gdpu_zc_enter_fallback(zc, ops, (unsigned)err, pre_io_err ? 0u : 1u);
            return err;
        }
    }

    if (ops->clean_slot) {
        ops->clean_slot(ops->cookie, slot, slot_pa, GDPU_ZC_FRAME_BYTES);
    }

    for (unsigned p = 0u; p < GDPU_SSPP_COUNT; p++) {
        if ((zc->pipe_mask & (1u << p)) == 0u) continue;
        uint32_t b = gdpu_sspp_base(p);
        uint32_t pipe_pa = slot_pa + zc->pipe_addr_off[p];
        uint32_t stride = (zc->pipe_ystride0[p] & 0xffff0000u) | GDPU_ZC_STRIDE;
        ops->dpu->write(ops->dpu->cookie, GDPU_SPACE_MDSS, b + GDPU_SSPP_SRC0_ADDR, pipe_pa);
        ops->dpu->write(ops->dpu->cookie, GDPU_SPACE_MDSS, b + GDPU_SSPP_YSTRIDE0, stride);
    }

    ops->dpu->write(ops->dpu->cookie, GDPU_SPACE_MDSS, ctl_base + GDPU_CTL_FLUSH, zc->flush_mask);

    unsigned io_err = 0u;
    unsigned latched = 0u;
    if (zc->need_start) {
        ops->dpu->write(ops->dpu->cookie, GDPU_SPACE_MDSS, ctl_base + GDPU_CTL_START, 1u);
        zc->start_kicks++;
        latched = gdpu_zc_wait_flush_clear(ops, ctl_base, zc->flush_mask,
            GDPU_FLIP_START_WAIT_POLLS, &zc->latch_polls, &io_err);
    } else {
        latched = gdpu_zc_wait_flush_clear(ops, ctl_base, zc->flush_mask,
            GDPU_FLIP_AR_WAIT_POLLS, &zc->latch_polls, &io_err);
        if (!latched && !io_err) {
            ops->dpu->write(ops->dpu->cookie, GDPU_SPACE_MDSS, ctl_base + GDPU_CTL_START, 1u);
            zc->start_kicks++;
            latched = gdpu_zc_wait_flush_clear(ops, ctl_base, zc->flush_mask,
                GDPU_FLIP_START_WAIT_POLLS, &zc->latch_polls, &io_err);
            if (latched) {
                zc->need_start = 1u;
            }
        }
    }

    if (io_err || !latched) {
        int err = io_err ? GDPU_FLIP_IO_ERROR : GDPU_FLIP_LATCH_TIMEOUT;
        gdpu_zc_enter_fallback(zc, ops, (unsigned)err, io_err ? 0u : 1u);
        return err;
    }

    zc->active_slot = slot;
    zc->active_sspp_pa = slot_pa;
    zc->write_slot = GDPU_ZC_SLOT_NONE;
    if (slot != 0u) zc->boot_slot_free = 1u;
    zc->flips++;
    return GDPU_FLIP_OK;
}

#endif
