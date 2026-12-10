/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Ace 5 (giulia / SM8650): PM8550B SID 7 HV-Haptics (HAP525_HV) over SPMI v7.
 * Hardware truth: runtime.dtb /soc/qcom,spmi@c42d000/qcom,pm8550b@7/qcom,hv-haptics@f000
 *   reg = <0xf000 0xf100 0xf200>, lra-period-us = 5882 (0x16fa), vmax-mv = 1260 (0x4ec),
 *   drv-sig-shape = 1 (sine), vibrator-type = 809 (0x329), nvmem = pmk8550 sdam@9d00.
 * Register definitions: OnePlusOSS/android_kernel_oneplus_sm8650
 *   d763ed47deec55451366c1187f813f2f309d88a7 drivers/input/misc/qcom-hv-haptics.c.
 *
 * ghap_probe() is strictly read-only (observer EXT_READL only, zero PMIC writes).
 * ghap_buzz() is opt-in, verifies HAP525_HV identity, EE0 ownership before every write,
 * rejects short-circuit faults, enforces strict [10..500 ms] & [500..3500 mV] bounds,
 * and unconditionally stops playback and restores registers on exit.
 */
#ifndef GIULIA_PLATFORM_HAPTICS_H
#define GIULIA_PLATFORM_HAPTICS_H
#include <stdint.h>

enum ghap_space { GHAP_CORE, GHAP_OWNER, GHAP_OBSERVER, GHAP_WRITER_CFG, GHAP_WRITER_PTN };
enum ghap_error {
    GHAP_OK = 0,
    GHAP_ARGUMENT,
    GHAP_VERSION,
    GHAP_CHANNEL,
    GHAP_OWNERSHIP,
    GHAP_IDENTITY,
    GHAP_MAP,
    GHAP_IO,
    GHAP_TIMEOUT,
    GHAP_CHANGED,
    GHAP_FAULT,
    GHAP_BUSY
};

/* PM8550B SID 7 peripherals (PPID = (SID << 8) | PID) + optional PMK8550 SDAM. */
#define GHAP_PPID_CFG            0x7f0u
#define GHAP_PPID_PTN            0x7f1u
#define GHAP_PPID_BST            0x7f2u
#define GHAP_PPID_SDAM           0x09du

/* HAP_CFG (0x7f0) register offsets and bitfields. */
#define GHAP_CFG_REV2            0x01u
#define GHAP_CFG_TYPE            0x04u
#define GHAP_CFG_SUBTYPE         0x05u
#define GHAP_CFG_HPWR_INTF       0x0bu
#define GHAP_CFG_FAULT_STATUS    0x0cu
#define GHAP_CFG_HW_CONFIG       0x0du
#define GHAP_CFG_INT_RT_STS      0x10u
#define GHAP_CFG_EN_CTL          0x46u
#define GHAP_CFG_VMAX            0x48u
#define GHAP_CFG_DRV_WF_SEL      0x49u
#define GHAP_CFG_SPMI_PLAY       0x4cu
#define GHAP_CFG_TLRA_OL_HIGH    0x5cu
#define GHAP_CFG_TLRA_OL_LOW     0x5du
#define GHAP_CFG_AUTORES_CFG     0x63u
#define GHAP_CFG_FAULT_CLR       0x66u
#define GHAP_CFG_VMAX_HDRM       0x67u
#define GHAP_CFG_VSET_CFG        0x68u

#define GHAP_REV_HAP525_HV       0x04u
#define GHAP_HPWR_MASK           0x03u
#define GHAP_HPWR_DISABLED       0x00u
#define GHAP_HPWR_READY          0x03u
#define GHAP_FAULT_SC            0x04u
#define GHAP_FAULT_AUTORES       0x02u
#define GHAP_FAULT_HPWR_RDY      0x01u
#define GHAP_FAULT_CLR_ALL       0x07u
#define GHAP_HW_CFG_HV_BIT       0x02u
#define GHAP_EN_BIT              0x80u
#define GHAP_DRV_WF_MASK         0x13u
#define GHAP_DRV_WF_SINE         0x01u
#define GHAP_PLAY_EN_BIT         0x80u
#define GHAP_PAT_SRC_DIRECT_PLAY 0x01u
#define GHAP_AUTORES_EN_BIT      0x80u
#define GHAP_VSET_FORCE_MASK     0x03u

/* HAP_PTN (0x7f1) register offsets. */
#define GHAP_PTN_REV2            0x01u
#define GHAP_PTN_TYPE            0x04u
#define GHAP_PTN_SUBTYPE         0x05u
#define GHAP_PTN_DIRECT_PLAY     0x26u

/* HAP_BST (0x7f2) register offsets (read-only). */
#define GHAP_BST_REV1            0x00u
#define GHAP_BST_REV2            0x01u
#define GHAP_BST_HW_CTRL         0x41u
#define GHAP_BST_VREG_EN         0x46u
#define GHAP_BST_CLAMP           0x70u
#define GHAP_BST_REV_V0P1        0x0001u
#define GHAP_BST_FOLLOW_HW_EN    0x80u
#define GHAP_BST_VREG_EN_BIT     0x80u
#define GHAP_BST_CLAMP_5V        0x01u

/* Optional PMK8550 SDAM (0x09d) offsets (read-only). */
#define GHAP_SDAM_NOMINAL_OHM    0x75u
#define GHAP_SDAM_DETECTED_OHM   0x76u
#define GHAP_IMPEDANCE_LSB_MOHM  250u

/* Ace 5 (0809 LRA) verified operating constants and hard safety clamps. */
#define GHAP_LRA_PERIOD_US       5882u
#define GHAP_TLRA_STEP_US        5u
#define GHAP_TLRA_OL_CODE        (GHAP_LRA_PERIOD_US / GHAP_TLRA_STEP_US) /* 1176 = 0x0498 */
#define GHAP_VMAX_HV_STEP_MV     50u
#define GHAP_VMAX_MV_STEP_MV     32u
#define GHAP_VMAX_HDRM_MV        500u
#define GHAP_VMAX_HDRM_STEP_MV   50u
#define GHAP_DEFAULT_VMAX_MV     1250u
#define GHAP_MIN_VMAX_MV         500u
#define GHAP_MAX_VMAX_MV         3500u
#define GHAP_MIN_MS              10u
#define GHAP_MAX_MS              500u

struct ghap_io {
    void *context;
    uint32_t (*read)(void *, unsigned, unsigned);
    void (*write)(void *, unsigned, unsigned, uint32_t);
    void (*delay_us)(void *, unsigned);
    void (*sleep_ms)(void *, unsigned);
    int (*map_writers)(void *, unsigned, unsigned);
};

struct ghap_channel {
    unsigned apid, present, owned;
    uint32_t mapping;
};

struct ghap_state {
    uint32_t version, count, status;
    struct ghap_channel cfg, ptn, bst, sdam;
    unsigned cfg_rev2, cfg_type, cfg_subtype;
    unsigned ptn_rev2, ptn_type, ptn_subtype;
    unsigned hbst_rev, hbst_hw_ctrl, hbst_vreg_en, hbst_clamp;
    unsigned hpwr_intf, fault_status, hw_config, int_rt_sts;
    unsigned en_ctl, vmax_raw, drv_wf_sel, spmi_play;
    unsigned tlra_hi, tlra_lo, autores_cfg, vmax_hdrm, vset_cfg, direct_play;
    unsigned sdam_nominal_mohm, sdam_detected_mohm;
    unsigned hw_supported, hv_driver;
    unsigned applied_vmax_mv, applied_ms;
    unsigned post_fault_status, post_hpwr_intf;
    unsigned writer_poisoned[2];
    int error, cleanup_error;
};

static inline int ghap_find_ppid(const struct ghap_io *io, unsigned count,
    unsigned ppid, struct ghap_channel *ch)
{
    unsigned found = 0;
    ch->apid = 1024u;
    ch->present = 0u;
    ch->owned = 0u;
    ch->mapping = 0u;
    for (unsigned i = 0; i < count; i++) {
        uint32_t m = io->read(io->context, GHAP_CORE, 0x2000u + 4u * i);
        if (m == 0xffffffffu) return GHAP_IO;
        if (m && ((m >> 8) & 0xfffu) == ppid) {
            ch->apid = i;
            ch->mapping = m;
            found++;
        }
    }
    if (found == 1u) {
        uint32_t own = io->read(io->context, GHAP_OWNER, 4u * ch->apid);
        if (own == 0xffffffffu) return GHAP_IO;
        ch->present = 1u;
        ch->owned = ((own & 7u) == 0u);
        return GHAP_OK;
    }
    return GHAP_CHANNEL;
}

static inline int ghap_wait(const struct ghap_io *io, struct ghap_state *s,
    unsigned space, unsigned status_off)
{
    for (unsigned i = 0; i < 1000u; i++) {
        s->status = io->read(io->context, space, status_off);
        if (s->status == 0xffffffffu || (s->status & 14u)) return GHAP_IO;
        if (s->status & 1u) return GHAP_OK;
        io->delay_us(io->context, 1u);
    }
    return GHAP_TIMEOUT;
}

static inline int ghap_read_byte(const struct ghap_io *io, struct ghap_state *s,
    const struct ghap_channel *ch, unsigned offset, unsigned *value)
{
    if (!ch->present || ch->apid >= 1024u || offset > 255u) return GHAP_CHANNEL;
    if (io->read(io->context, GHAP_CORE, 0x2000u + 4u * ch->apid) != ch->mapping)
        return GHAP_CHANGED;
    unsigned base = ch->apid * 0x20u;
    io->write(io->context, GHAP_OBSERVER, base, 0x08000000u | (offset << 4));
    int e = ghap_wait(io, s, GHAP_OBSERVER, base + 8u);
    if (e) return e;
    *value = io->read(io->context, GHAP_OBSERVER, base + 0x18u) & 255u;
    return GHAP_OK;
}

static inline int ghap_owned(const struct ghap_io *io, const struct ghap_channel *ch)
{
    return ch->present && ch->apid < 1024u &&
        io->read(io->context, GHAP_CORE, 0x2000u + 4u * ch->apid) == ch->mapping &&
        (io->read(io->context, GHAP_OWNER, 4u * ch->apid) & 7u) == 0u;
}

static inline int ghap_write_byte(const struct ghap_io *io, struct ghap_state *s,
    unsigned slot, const struct ghap_channel *ch, unsigned offset, unsigned value)
{
    if (slot > 1u || offset > 255u) return GHAP_ARGUMENT;
    if (s->writer_poisoned[slot]) return GHAP_IO;
    if (!ghap_owned(io, ch)) return GHAP_CHANGED;
    unsigned space = slot == 0u ? GHAP_WRITER_CFG : GHAP_WRITER_PTN;
    io->write(io->context, space, 0x10u, value & 255u);
    io->write(io->context, space, 0x00u, offset << 4);
    int e = ghap_wait(io, s, space, 8u);
    if (e) s->writer_poisoned[slot] = 1u;
    return e;
}

static inline unsigned ghap_vmax_step_mv(const struct ghap_state *s)
{
    return s->hv_driver ? GHAP_VMAX_HV_STEP_MV : GHAP_VMAX_MV_STEP_MV;
}

static inline unsigned ghap_vmax_mv_from_raw(const struct ghap_state *s)
{
    return s->vmax_raw * ghap_vmax_step_mv(s);
}

static inline unsigned ghap_tlra_us_from_raw(const struct ghap_state *s)
{
    return (((s->tlra_hi & 0x0fu) << 8) | (s->tlra_lo & 0xffu)) * GHAP_TLRA_STEP_US;
}

/* Strictly read-only probe: observer EXT_READL only, zero PMIC writes. */
static inline int ghap_probe(const struct ghap_io *io, struct ghap_state *s)
{
    if (!io || !s || !io->read || !io->write || !io->delay_us) return GHAP_ARGUMENT;
    s->error = GHAP_OK;
    s->cleanup_error = GHAP_OK;
    s->hw_supported = 0u;
    s->hv_driver = 0u;
    s->version = io->read(io->context, GHAP_CORE, 0u);
    uint32_t features = io->read(io->context, GHAP_CORE, 4u);
    s->count = features & 0x7ffu;
    if ((s->version >> 28) != 7u || features == 0xffffffffu || !s->count || s->count > 1024u)
        return (s->error = GHAP_VERSION);

    int e = ghap_find_ppid(io, s->count, GHAP_PPID_CFG, &s->cfg);
    if (e) return (s->error = e);
    e = ghap_find_ppid(io, s->count, GHAP_PPID_PTN, &s->ptn);
    if (e) return (s->error = e);
    e = ghap_find_ppid(io, s->count, GHAP_PPID_BST, &s->bst);
    if (e) return (s->error = e);
    /* Optional SDAM for factory LRA impedance metadata; ignore absence. */
    (void)ghap_find_ppid(io, s->count, GHAP_PPID_SDAM, &s->sdam);

    if ((e = ghap_read_byte(io, s, &s->cfg, GHAP_CFG_REV2, &s->cfg_rev2)) ||
        (e = ghap_read_byte(io, s, &s->cfg, GHAP_CFG_TYPE, &s->cfg_type)) ||
        (e = ghap_read_byte(io, s, &s->cfg, GHAP_CFG_SUBTYPE, &s->cfg_subtype)) ||
        (e = ghap_read_byte(io, s, &s->cfg, GHAP_CFG_HPWR_INTF, &s->hpwr_intf)) ||
        (e = ghap_read_byte(io, s, &s->cfg, GHAP_CFG_FAULT_STATUS, &s->fault_status)) ||
        (e = ghap_read_byte(io, s, &s->cfg, GHAP_CFG_HW_CONFIG, &s->hw_config)) ||
        (e = ghap_read_byte(io, s, &s->cfg, GHAP_CFG_INT_RT_STS, &s->int_rt_sts)) ||
        (e = ghap_read_byte(io, s, &s->cfg, GHAP_CFG_EN_CTL, &s->en_ctl)) ||
        (e = ghap_read_byte(io, s, &s->cfg, GHAP_CFG_VMAX, &s->vmax_raw)) ||
        (e = ghap_read_byte(io, s, &s->cfg, GHAP_CFG_DRV_WF_SEL, &s->drv_wf_sel)) ||
        (e = ghap_read_byte(io, s, &s->cfg, GHAP_CFG_SPMI_PLAY, &s->spmi_play)) ||
        (e = ghap_read_byte(io, s, &s->cfg, GHAP_CFG_TLRA_OL_HIGH, &s->tlra_hi)) ||
        (e = ghap_read_byte(io, s, &s->cfg, GHAP_CFG_TLRA_OL_LOW, &s->tlra_lo)) ||
        (e = ghap_read_byte(io, s, &s->cfg, GHAP_CFG_AUTORES_CFG, &s->autores_cfg)) ||
        (e = ghap_read_byte(io, s, &s->cfg, GHAP_CFG_VMAX_HDRM, &s->vmax_hdrm)) ||
        (e = ghap_read_byte(io, s, &s->cfg, GHAP_CFG_VSET_CFG, &s->vset_cfg)))
        return (s->error = e);

    if ((e = ghap_read_byte(io, s, &s->ptn, GHAP_PTN_REV2, &s->ptn_rev2)) ||
        (e = ghap_read_byte(io, s, &s->ptn, GHAP_PTN_TYPE, &s->ptn_type)) ||
        (e = ghap_read_byte(io, s, &s->ptn, GHAP_PTN_SUBTYPE, &s->ptn_subtype)) ||
        (e = ghap_read_byte(io, s, &s->ptn, GHAP_PTN_DIRECT_PLAY, &s->direct_play)))
        return (s->error = e);

    unsigned r1 = 0, r2 = 0;
    if ((e = ghap_read_byte(io, s, &s->bst, GHAP_BST_REV1, &r1)) ||
        (e = ghap_read_byte(io, s, &s->bst, GHAP_BST_REV2, &r2)) ||
        (e = ghap_read_byte(io, s, &s->bst, GHAP_BST_HW_CTRL, &s->hbst_hw_ctrl)) ||
        (e = ghap_read_byte(io, s, &s->bst, GHAP_BST_VREG_EN, &s->hbst_vreg_en)) ||
        (e = ghap_read_byte(io, s, &s->bst, GHAP_BST_CLAMP, &s->hbst_clamp)))
        return (s->error = e);
    s->hbst_rev = (r2 << 8) | r1;

    s->sdam_nominal_mohm = 0u;
    s->sdam_detected_mohm = 0u;
    if (s->sdam.present) {
        unsigned nom = 0, det = 0;
        if (!ghap_read_byte(io, s, &s->sdam, GHAP_SDAM_NOMINAL_OHM, &nom) &&
            !ghap_read_byte(io, s, &s->sdam, GHAP_SDAM_DETECTED_OHM, &det)) {
            s->sdam_nominal_mohm = nom * GHAP_IMPEDANCE_LSB_MOHM;
            s->sdam_detected_mohm = det * GHAP_IMPEDANCE_LSB_MOHM;
        }
    }

    s->hv_driver = !!(s->hw_config & GHAP_HW_CFG_HV_BIT);
    /* Require PM8550B HAP525_HV (CFG v4 + PTN v4) without V0P1 PBS workaround. */
    s->hw_supported = (s->cfg_rev2 == GHAP_REV_HAP525_HV &&
                       s->ptn_rev2 == GHAP_REV_HAP525_HV &&
                       s->hbst_rev != GHAP_BST_REV_V0P1);
    return GHAP_OK;
}

static inline int ghap_poll_hpwr_settle(const struct ghap_io *io, struct ghap_state *s)
{
    for (unsigned i = 0; i < 10u; i++) {
        unsigned val = 0;
        int e = ghap_read_byte(io, s, &s->cfg, GHAP_CFG_HPWR_INTF, &val);
        if (e) return e;
        val &= GHAP_HPWR_MASK;
        if (val == GHAP_HPWR_DISABLED || val == GHAP_HPWR_READY) return GHAP_OK;
        io->delay_us(io->context, 1000u);
    }
    return GHAP_BUSY;
}

static inline int ghap_wait_hpwr_disabled(const struct ghap_io *io, struct ghap_state *s)
{
    for (unsigned i = 0; i < 10u; i++) {
        io->delay_us(io->context, GHAP_LRA_PERIOD_US / 2u);
        unsigned val = 0;
        int e = ghap_read_byte(io, s, &s->cfg, GHAP_CFG_HPWR_INTF, &val);
        if (e) return e;
        if ((val & GHAP_HPWR_MASK) == GHAP_HPWR_DISABLED) return GHAP_OK;
    }
    return GHAP_TIMEOUT;
}

/* Bounded direct-play buzz for verified PM8550B HAP525_HV. */
static inline int ghap_buzz(const struct ghap_io *io, struct ghap_state *s,
    unsigned duration_ms, unsigned vmax_mv)
{
    if (!io || !s || !io->read || !io->write || !io->delay_us || !io->sleep_ms || !io->map_writers)
        return GHAP_ARGUMENT;
    if (duration_ms < GHAP_MIN_MS || duration_ms > GHAP_MAX_MS)
        return (s->error = GHAP_ARGUMENT);
    if (vmax_mv == 0u) vmax_mv = GHAP_DEFAULT_VMAX_MV;
    if (vmax_mv < GHAP_MIN_VMAX_MV || vmax_mv > GHAP_MAX_VMAX_MV)
        return (s->error = GHAP_ARGUMENT);

    s->writer_poisoned[0] = 0u;
    s->writer_poisoned[1] = 0u;
    int e = ghap_probe(io, s);
    if (e) return e;
    if (!s->hw_supported) return (s->error = GHAP_IDENTITY);
    if (!s->cfg.owned || !s->ptn.owned) return (s->error = GHAP_OWNERSHIP);
    if (s->fault_status & GHAP_FAULT_SC) return (s->error = GHAP_FAULT);
    if (!io->map_writers(io->context, s->cfg.apid, s->ptn.apid))
        return (s->error = GHAP_MAP);

    const unsigned orig_en = s->en_ctl;
    const unsigned orig_vmax = s->vmax_raw;
    const unsigned orig_hdrm = s->vmax_hdrm;
    const unsigned orig_wf = s->drv_wf_sel;
    const unsigned orig_tlra_hi = s->tlra_hi;
    const unsigned orig_tlra_lo = s->tlra_lo;
    const unsigned orig_autores = s->autores_cfg;
    const unsigned orig_vset = s->vset_cfg;
    const unsigned orig_play = s->spmi_play & (unsigned)~GHAP_PLAY_EN_BIT;
    const unsigned orig_direct = s->direct_play;

    unsigned step = ghap_vmax_step_mv(s);
    unsigned vmax_code = vmax_mv / step;
    if (vmax_code == 0u) vmax_code = 1u;
    s->applied_vmax_mv = vmax_code * step;
    s->applied_ms = duration_ms;

    unsigned dirty_cfg = 0u, dirty_ptn = 0u, playing = 0u;

    if (!(orig_en & GHAP_EN_BIT)) {
        e = ghap_write_byte(io, s, 0u, &s->cfg, GHAP_CFG_EN_CTL, GHAP_EN_BIT);
        if (e) goto cleanup;
        dirty_cfg = 1u;
        io->delay_us(io->context, 100u);
    }

    e = ghap_write_byte(io, s, 0u, &s->cfg, GHAP_CFG_FAULT_CLR, GHAP_FAULT_CLR_ALL);
    if (e) goto cleanup;
    dirty_cfg = 1u;

    e = ghap_write_byte(io, s, 0u, &s->cfg, GHAP_CFG_TLRA_OL_HIGH, (GHAP_TLRA_OL_CODE >> 8) & 0x0fu);
    if (e) goto cleanup;
    e = ghap_write_byte(io, s, 0u, &s->cfg, GHAP_CFG_TLRA_OL_LOW, GHAP_TLRA_OL_CODE & 0xffu);
    if (e) goto cleanup;

    e = ghap_write_byte(io, s, 0u, &s->cfg, GHAP_CFG_DRV_WF_SEL,
        (orig_wf & (unsigned)~GHAP_DRV_WF_MASK) | GHAP_DRV_WF_SINE);
    if (e) goto cleanup;

    e = ghap_write_byte(io, s, 0u, &s->cfg, GHAP_CFG_AUTORES_CFG,
        orig_autores & (unsigned)~GHAP_AUTORES_EN_BIT);
    if (e) goto cleanup;

    e = ghap_write_byte(io, s, 0u, &s->cfg, GHAP_CFG_VMAX_HDRM,
        GHAP_VMAX_HDRM_MV / GHAP_VMAX_HDRM_STEP_MV);
    if (e) goto cleanup;

    e = ghap_write_byte(io, s, 0u, &s->cfg, GHAP_CFG_VMAX, vmax_code);
    if (e) goto cleanup;
    e = ghap_poll_hpwr_settle(io, s);
    if (e) goto cleanup;

    e = ghap_write_byte(io, s, 1u, &s->ptn, GHAP_PTN_DIRECT_PLAY, 0xffu);
    if (e) goto cleanup;
    dirty_ptn = 1u;

    /* Match stock Ace 5 HAP525_HV open-loop VREG_RDY/VSET_ACK handshake when unclamped. */
    if (!(s->hbst_clamp & GHAP_BST_CLAMP_5V)) {
        e = ghap_write_byte(io, s, 0u, &s->cfg, GHAP_CFG_VSET_CFG,
            (orig_vset & (unsigned)~GHAP_VSET_FORCE_MASK) | GHAP_VSET_FORCE_MASK);
        if (e) goto cleanup;
    }

    e = ghap_write_byte(io, s, 0u, &s->cfg, GHAP_CFG_SPMI_PLAY,
        GHAP_PLAY_EN_BIT | GHAP_PAT_SRC_DIRECT_PLAY);
    if (e) goto cleanup;
    playing = 1u;

    io->sleep_ms(io->context, duration_ms);

cleanup:
    s->error = e;
    int ce = GHAP_OK;
    if (playing) {
        int r = ghap_write_byte(io, s, 0u, &s->cfg, GHAP_CFG_SPMI_PLAY, GHAP_PAT_SRC_DIRECT_PLAY);
        if (r && !ce) ce = r;
        if (!r) {
            int wr = ghap_wait_hpwr_disabled(io, s);
            if (wr && !ce) ce = wr;
        }
    }
    if (dirty_ptn && !s->writer_poisoned[1]) {
        int r = ghap_write_byte(io, s, 1u, &s->ptn, GHAP_PTN_DIRECT_PLAY, orig_direct);
        if (r && !ce) ce = r;
    }
    if (dirty_cfg && !s->writer_poisoned[0]) {
        int r;
        if ((r = ghap_write_byte(io, s, 0u, &s->cfg, GHAP_CFG_SPMI_PLAY, orig_play)) && !ce) ce = r;
        if ((r = ghap_write_byte(io, s, 0u, &s->cfg, GHAP_CFG_VSET_CFG, orig_vset)) && !ce) ce = r;
        if ((r = ghap_write_byte(io, s, 0u, &s->cfg, GHAP_CFG_VMAX, orig_vmax)) && !ce) ce = r;
        if ((r = ghap_write_byte(io, s, 0u, &s->cfg, GHAP_CFG_VMAX_HDRM, orig_hdrm)) && !ce) ce = r;
        if ((r = ghap_write_byte(io, s, 0u, &s->cfg, GHAP_CFG_AUTORES_CFG, orig_autores)) && !ce) ce = r;
        if ((r = ghap_write_byte(io, s, 0u, &s->cfg, GHAP_CFG_DRV_WF_SEL, orig_wf)) && !ce) ce = r;
        if ((r = ghap_write_byte(io, s, 0u, &s->cfg, GHAP_CFG_TLRA_OL_HIGH, orig_tlra_hi)) && !ce) ce = r;
        if ((r = ghap_write_byte(io, s, 0u, &s->cfg, GHAP_CFG_TLRA_OL_LOW, orig_tlra_lo)) && !ce) ce = r;
        if (!(orig_en & GHAP_EN_BIT)) {
            io->delay_us(io->context, 100u);
            if ((r = ghap_write_byte(io, s, 0u, &s->cfg, GHAP_CFG_EN_CTL, orig_en)) && !ce) ce = r;
        }
    }
    s->post_fault_status = 0u;
    s->post_hpwr_intf = 0u;
    (void)ghap_read_byte(io, s, &s->cfg, GHAP_CFG_FAULT_STATUS, &s->post_fault_status);
    (void)ghap_read_byte(io, s, &s->cfg, GHAP_CFG_HPWR_INTF, &s->post_hpwr_intf);
    s->cleanup_error = ce;
    return e ? e : ce;
}

static inline int ghap_parse_u32(const char **cursor, unsigned max_val, unsigned *out)
{
    const char *p = *cursor;
    if (*p < '0' || *p > '9') return 0;
    unsigned v = 0u, digits = 0u;
    while (*p >= '0' && *p <= '9') {
        if (digits >= 6u) return 0;
        v = v * 10u + (unsigned)(*p++ - '0');
        digits++;
    }
    if (!digits || v > max_val) return 0;
    *cursor = p;
    *out = v;
    return 1;
}

/* Parse "haptics.buzz <ms>" or "haptics.buzz <ms> <vmax_mv>". */
static inline int ghap_parse_buzz(const char *cmd, unsigned *duration_ms, unsigned *vmax_mv)
{
    if (!cmd || !duration_ms || !vmax_mv) return 0;
    const char prefix[] = "haptics.buzz ";
    for (unsigned i = 0; i < sizeof(prefix) - 1u; i++) {
        if (cmd[i] != prefix[i]) return 0;
    }
    const char *p = cmd + (sizeof(prefix) - 1u);
    unsigned ms = 0u, mv = GHAP_DEFAULT_VMAX_MV;
    if (!ghap_parse_u32(&p, GHAP_MAX_MS, &ms) || ms < GHAP_MIN_MS) return 0;
    if (*p == ' ') {
        p++;
        if (!ghap_parse_u32(&p, GHAP_MAX_VMAX_MV, &mv) || mv < GHAP_MIN_VMAX_MV) return 0;
    }
    if (*p != '\0') return 0;
    *duration_ms = ms;
    *vmax_mv = mv;
    return 1;
}
#endif
