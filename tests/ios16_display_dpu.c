#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../ios16/display/giulia_display_dpu.h"

struct mock_dpu {
    uint32_t gcc[0x100];
    uint32_t dispcc[0x4000];
    uint32_t mdss[0x21000];
    unsigned gcc_reads, dispcc_reads, mdss_reads, dpu_writes;
    unsigned ar_paused_during_dcs, ar_resumed_after_dcs;
    uint32_t frame_step_per_100ms;
    uint32_t frame_step_after_switch;
    unsigned switched;
    uint64_t clock_us;
    /* Wave 3A flip instrumentation */
    unsigned event_seq;
    unsigned clean_calls, clean_last_seq, clean_last_slot;
    uint32_t clean_last_pa, clean_last_bytes;
    unsigned sspp_write_count, sspp_first_seq;
    unsigned ctl_flush_writes, ctl_flush_last_seq;
    uint32_t ctl_flush_last_val;
    unsigned ctl_start_writes;
    unsigned flush_clear_after_polls;  /* 0 = clear on 1st poll */
    unsigned flush_clear_only_on_start;
    unsigned flush_never_clear;
    unsigned flush_bus_fault;
    unsigned flush_polls_since_write;
    unsigned start_seen_since_flush;
};

struct mock_dsi {
    uint32_t regs[0x1000];
    uint32_t fifo[6];
    unsigned fifo_words, started, polls, done_generated, cmd_count;
    uint32_t rec_w0[32], rec_w1[32], rec_w2[32], rec_w3[32], rec_len[32];
    unsigned rec_ar_bit[32];
    unsigned vblank_countdown;
    unsigned fail_at_cmd;
    struct mock_dpu *dpu_ref;
};

static int dpu_ensure(void *cookie, unsigned space)
{
    (void)cookie;
    return space <= GDPU_SPACE_MDSS;
}

static uint32_t dpu_read(void *cookie, unsigned space, unsigned offset)
{
    struct mock_dpu *m = (struct mock_dpu *)cookie;
    assert((offset & 3u) == 0u);
    if (space == GDPU_SPACE_GCC) {
        m->gcc_reads++;
        return m->gcc[offset / 4u];
    }
    if (space == GDPU_SPACE_DISPCC) {
        m->dispcc_reads++;
        return m->dispcc[offset / 4u];
    }
    assert(space == GDPU_SPACE_MDSS);
    m->mdss_reads++;
    if (offset == GDPU_CTL_BASE(0u) + GDPU_CTL_FLUSH) {
        if (m->flush_bus_fault) return 0xffffffffu;
        uint32_t cur = m->mdss[offset / 4u];
        if (cur != 0u && !m->flush_never_clear) {
            if (!m->flush_clear_only_on_start || m->start_seen_since_flush) {
                if (m->flush_polls_since_write >= m->flush_clear_after_polls) {
                    m->mdss[offset / 4u] = 0u;
                    return 0u;
                }
                m->flush_polls_since_write++;
            }
        }
    }
    return m->mdss[offset / 4u];
}

static void dpu_write(void *cookie, unsigned space, unsigned offset, uint32_t val)
{
    struct mock_dpu *m = (struct mock_dpu *)cookie;
    assert(space == GDPU_SPACE_MDSS && (offset & 3u) == 0u);
    m->dpu_writes++;
    m->event_seq++;
    m->mdss[offset / 4u] = val;
    if (offset == GDPU_INTF1_BASE + GDPU_INTF_TEAR_AR_CONFIG) {
        if ((val & GDPU_INTF_AR_ENABLE) == 0u) m->ar_paused_during_dcs++;
        else m->ar_resumed_after_dcs++;
    } else if (offset == GDPU_CTL_BASE(0u) + GDPU_CTL_FLUSH) {
        m->ctl_flush_writes++;
        m->ctl_flush_last_seq = m->event_seq;
        m->ctl_flush_last_val = val;
        m->flush_polls_since_write = 0u;
        m->start_seen_since_flush = 0u;
    } else if (offset == GDPU_CTL_BASE(0u) + GDPU_CTL_START) {
        assert(val == 1u);
        m->ctl_start_writes++;
        m->start_seen_since_flush = 1u;
    } else {
        for (unsigned p = 0u; p < GDPU_SSPP_COUNT; p++) {
            uint32_t b = gdpu_sspp_base(p);
            if (offset == b + GDPU_SSPP_SRC0_ADDR) {
                if (m->sspp_write_count == 0u) m->sspp_first_seq = m->event_seq;
                m->sspp_write_count++;
                break;
            }
        }
    }
}

static void flip_delay_us(void *cookie, unsigned us)
{
    struct mock_dpu *m = (struct mock_dpu *)cookie;
    m->clock_us += (uint64_t)us;
}

static void flip_clean_slot(void *cookie, unsigned slot, uint32_t pa, uint32_t bytes)
{
    struct mock_dpu *m = (struct mock_dpu *)cookie;
    m->event_seq++;
    m->clean_calls++;
    m->clean_last_seq = m->event_seq;
    m->clean_last_slot = slot;
    m->clean_last_pa = pa;
    m->clean_last_bytes = bytes;
}

static void dpu_sleep_ms(void *cookie, unsigned ms)
{
    struct mock_dpu *m = (struct mock_dpu *)cookie;
    m->clock_us += (uint64_t)ms * 1000ULL;
    if (ms == 100u) {
        uint32_t step = m->switched ? m->frame_step_after_switch : m->frame_step_per_100ms;
        m->mdss[(GDPU_INTF1_BASE + GDPU_INTF_FRAME_COUNT) / 4u] += step;
        m->mdss[(GDPU_INTF1_BASE + GDPU_INTF_LINE_COUNT) / 4u] = 1234u;
    }
}

static uint64_t dpu_now_us(void *cookie)
{
    return ((struct mock_dpu *)cookie)->clock_us;
}

static uint32_t dsi_read(void *cookie, unsigned off)
{
    struct mock_dsi *d = (struct mock_dsi *)cookie;
    if (off == 8u && d->vblank_countdown > 0u) {
        d->vblank_countdown--;
        if (d->vblank_countdown == 0u) d->regs[8u / 4u] &= ~4u;
    }
    if (off == 0x110u && d->started) {
        d->polls++;
        if (d->polls >= 2u) {
            d->regs[8u / 4u] &= ~2u;
            if (!d->done_generated) {
                d->regs[0x110u / 4u] |= 1u;
                d->done_generated = 1u;
            }
        }
    }
    return d->regs[off / 4u];
}

static void dsi_write(void *cookie, unsigned off, uint32_t val)
{
    struct mock_dsi *d = (struct mock_dsi *)cookie;
    if (off == 0x110u) {
        uint32_t old = d->regs[off / 4u];
        d->regs[off / 4u] = (old & GDP_IRQ_STATUS_MASK & ~val) | (val & ~GDP_IRQ_STATUS_MASK);
        return;
    }
    if (off == 0x1ecu) { d->fifo_words = 0u; return; }
    if (off == 0x17cu) { assert(d->fifo_words < 6u); d->fifo[d->fifo_words++] = val; return; }
    if (off == 0x90u) {
        assert(val == 1u && d->fifo_words >= 2u && (d->fifo_words & 1u) == 0u);
        if (d->cmd_count < 32u) {
            d->rec_w0[d->cmd_count] = d->fifo[0];
            d->rec_w1[d->cmd_count] = d->fifo[1];
            d->rec_w2[d->cmd_count] = d->fifo_words > 2u ? d->fifo[2] : 0u;
            d->rec_w3[d->cmd_count] = d->fifo_words > 3u ? d->fifo[3] : 0u;
            d->rec_len[d->cmd_count] = d->regs[0x4cu / 4u];
            if (d->dpu_ref) {
                d->rec_ar_bit[d->cmd_count] = (d->dpu_ref->mdss[(GDPU_INTF1_BASE + GDPU_INTF_TEAR_AR_CONFIG) / 4u] & GDPU_INTF_AR_ENABLE) != 0u;
            }
        }
        d->cmd_count++;
        if (d->fail_at_cmd && d->cmd_count == d->fail_at_cmd) {
            d->regs[0x68u / 4u] = 1u; /* inject ACK error */
        }
        /* Detect AA577 f2 commit command (step 6 -> cmd_count == 7) to flip simulated Hz. */
        if (d->dpu_ref && (d->fifo[0] == 0x801500f2u || d->fifo[0] == 0x801501f2u)) {
            d->dpu_ref->switched = 1u;
        }
        d->started = 1u;
        d->polls = 0u;
        d->done_generated = 0u;
        d->regs[8u / 4u] |= 2u;
        return;
    }
    d->regs[off / 4u] = val;
}

static void dsi_delay(void *cookie, unsigned us) { (void)cookie; (void)us; }

static void init_active_mocks(struct mock_dpu *m, struct mock_dsi *d, struct gdp_state *st)
{
    memset(m, 0, sizeof(*m));
    memset(d, 0, sizeof(*d));
    memset(st, 0, sizeof(*st));
    m->gcc[GDPU_GCC_DISP_AHB_OFF / 4u] = 0x00000001u;
    m->gcc[GDPU_GCC_QMIP_DISP_AHB_OFF / 4u] = 0x80000002u;
    m->gcc[GDPU_GCC_DISP_HF_AXI_OFF / 4u] = 0x00000001u;
    m->gcc[GDPU_GCC_DISP_XO_OFF / 4u] = 0x00000001u;
    m->dispcc[GDPU_DISPCC_MDSS_GDSCR / 4u] = 0x80000000u;
    m->dispcc[GDPU_DISPCC_MDSS_INT2_GDSCR / 4u] = 0x00000000u;
    m->dispcc[GDPU_DISPCC_MDSS_MDP_CBCR / 4u] = 0x00000001u;
    m->dispcc[GDPU_DISPCC_MDSS_VSYNC_CBCR / 4u] = 0x00000001u;
    m->dispcc[GDPU_DISPCC_MDSS_AHB_CBCR / 4u] = 0x00000001u;
    m->dispcc[GDPU_DISPCC_MDSS_NON_GDSC_AHB / 4u] = 0x00000001u;

    m->mdss[0] = 0x10000000u;
    m->mdss[GDPU_MDP_OFF / 4u] = 0x10000000u;
    /* CTL0 drives INTF1 (DSI0, bit 1 = 0x2) */
    m->mdss[(GDPU_CTL_BASE(0u) + GDPU_CTL_INTF_ACTIVE) / 4u] = 0x2u;
    m->mdss[(GDPU_CTL_BASE(0u) + GDPU_CTL_FETCH_PIPE_ACTIVE) / 4u] = 0x3u;
    /* VIG0 + VIG1 source-split scanning 0xD5100000 */
    for (unsigned p = 0u; p < 2u; p++) {
        uint32_t b = gdpu_sspp_base(p);
        m->mdss[(b + GDPU_SSPP_SRC_SIZE) / 4u] = (2780u << 16) | 632u;
        m->mdss[(b + GDPU_SSPP_SRC_XY) / 4u] = p * 632u;
        m->mdss[(b + GDPU_SSPP_OUT_SIZE) / 4u] = (2780u << 16) | 632u;
        m->mdss[(b + GDPU_SSPP_OUT_XY) / 4u] = p * 632u;
        m->mdss[(b + GDPU_SSPP_SRC0_ADDR) / 4u] = GDPU_SPLASH_PHYS;
        m->mdss[(b + GDPU_SSPP_YSTRIDE0) / 4u] = 5056u;
        m->mdss[(b + GDPU_SSPP_SRC_FORMAT) / 4u] = 0x000236ffu;
    }
    m->mdss[(GDPU_INTF1_BASE + GDPU_INTF_TIMING_EN) / 4u] = 1u;
    m->mdss[(GDPU_INTF1_BASE + GDPU_INTF_TEAR_CHECK_EN) / 4u] = 1u;
    m->mdss[(GDPU_INTF1_BASE + GDPU_INTF_TEAR_SYNC_VSYNC) / 4u] = 0x00180078u; /* cnt = 120 */
    m->mdss[(GDPU_INTF1_BASE + GDPU_INTF_TEAR_AR_CONFIG) / 4u] = 0x80000001u;
    m->mdss[(GDPU_INTF1_BASE + GDPU_INTF_FRAME_COUNT) / 4u] = 1000u;
    m->frame_step_per_100ms = 6u;     /* 60 Hz initial */
    m->frame_step_after_switch = 12u; /* 120 Hz after switch */

    d->regs[4u / 4u] = 0x1f5u;
    d->regs[8u / 4u] = 1u;
    d->regs[0x84u / 4u] = 0x80000004u;
    d->regs[0x3cu / 4u] = 0x14000000u;
    d->regs[0x4cu / 4u] = 8u;
    d->regs[0x110u / 4u] = 0xa222aa02u;
    d->dpu_ref = m;

    st->known = 1u;
    st->on = 1u;
}

int main(void)
{
    static struct mock_dpu m;
    static struct mock_dsi d;
    struct gdp_state st;
    const struct gdpu_io dpu_io = { &m, dpu_ensure, dpu_read, dpu_write, dpu_sleep_ms, dpu_now_us };
    const struct gdp_io dsi_io = { &d, dsi_read, dsi_write, dsi_delay };
    struct gdpu_telemetry t;
    unsigned cases = 0u;

    /* 1. Strict read-only clock gate: GCC AHB off -> ZERO DISPCC & MDSS reads, ZERO writes. */
    init_active_mocks(&m, &d, &st);
    m.gcc[GDPU_GCC_DISP_AHB_OFF / 4u] = 0x80000000u;
    assert(gdpu_read_telemetry(&dpu_io, &t) == 0);
    assert(t.clocks.gcc_probed == 1u && t.clocks.gcc_ahb_ok == 0u);
    assert(t.clocks.dispcc_probed == 0u && t.mdss_probed == 0u);
    assert(m.dispcc_reads == 0u && m.mdss_reads == 0u && m.dpu_writes == 0u);
    cases++;

    /* 2. GCC 0xffffffff -> ZERO DISPCC & MDSS reads. */
    init_active_mocks(&m, &d, &st);
    m.gcc[GDPU_GCC_DISP_AHB_OFF / 4u] = 0xffffffffu;
    assert(gdpu_read_telemetry(&dpu_io, &t) == 0);
    assert(m.dispcc_reads == 0u && m.mdss_reads == 0u && m.dpu_writes == 0u);
    cases++;

    /* 3. MDSS GDSC off -> DISPCC probed, ZERO MDSS reads. */
    init_active_mocks(&m, &d, &st);
    m.dispcc[GDPU_DISPCC_MDSS_GDSCR / 4u] = 0x00000000u;
    assert(gdpu_read_telemetry(&dpu_io, &t) == 0);
    assert(t.clocks.dispcc_probed == 1u && t.clocks.gdsc_on == 0u && t.mdss_probed == 0u);
    assert(m.mdss_reads == 0u && m.dpu_writes == 0u);
    cases++;

    /* 4. disp_cc_mdss_ahb_clk (0x80a4) gated -> ZERO MDSS reads. */
    init_active_mocks(&m, &d, &st);
    m.dispcc[GDPU_DISPCC_MDSS_AHB_CBCR / 4u] = 0x80000000u;
    assert(gdpu_read_telemetry(&dpu_io, &t) == 0);
    assert(t.clocks.ahb_ok == 0u && t.mdss_probed == 0u && m.mdss_reads == 0u && m.dpu_writes == 0u);
    cases++;

    /* 5. disp_cc_mdss_mdp_clk (0x800c) gated -> ZERO MDSS reads. */
    init_active_mocks(&m, &d, &st);
    m.dispcc[GDPU_DISPCC_MDSS_MDP_CBCR / 4u] = 0x80000000u;
    assert(gdpu_read_telemetry(&dpu_io, &t) == 0);
    assert(t.clocks.mdp_ok == 0u && t.mdss_probed == 0u && m.mdss_reads == 0u && m.dpu_writes == 0u);
    cases++;

    /* 6. Active SM8650 clocks (including HWCG bit 1) -> full read-only telemetry at 60 Hz & 120 Hz. */
    init_active_mocks(&m, &d, &st);
    m.gcc[GDPU_GCC_DISP_AHB_OFF / 4u] = 0x80000002u; /* HWCG */
    assert(gdpu_read_telemetry(&dpu_io, &t) == 1);
    assert(t.clocks.mdss_safe == 1u && t.mdss_probed == 1u && t.mdss_io_err == 0u);
    assert(t.dsi_ctl_found == 1u && t.dsi_ctl_index == 0u && t.active_ctl_count == 1u);
    assert(t.active_sspp_count == 2u && t.splash_pipe_mask == 0x3u && t.primary_scanout_pa == GDPU_SPLASH_PHYS);
    assert(t.intf1_frame_delta == 6u && t.measured_hz_x10 == 600u && m.dpu_writes == 0u);
    cases++;

    /* 7. Frame counter wraparound at 120 Hz (0xfffffffc -> 0x00000008 = +12 frames). */
    init_active_mocks(&m, &d, &st);
    m.mdss[(GDPU_INTF1_BASE + GDPU_INTF_FRAME_COUNT) / 4u] = 0xfffffffcu;
    m.frame_step_per_100ms = 12u;
    assert(gdpu_read_telemetry(&dpu_io, &t) == 1);
    assert(t.intf1_frame_delta == 12u && t.measured_hz_x10 == 1200u && m.dpu_writes == 0u);
    cases++;

    /* 8. AA577 DBV percent mapping, bounds clamping, inverted byte order, and CoreBrightness curve. */
    assert(gdpu_aa577_pct_to_dbv(0u) == 0u);
    assert(gdpu_aa577_pct_to_dbv(1u) == GDPU_AA577_DBV_MIN_VISIBLE);
    assert(gdpu_aa577_pct_to_dbv(100u) == GDPU_AA577_DBV_MAX);
    assert(gdpu_aa577_pct_to_dbv(250u) == GDPU_AA577_DBV_MAX);
    uint8_t pkt[3];
    assert(gdpu_aa577_pack_dbv(0x0ffeu, pkt) == 0x0dbbu);
    assert(pkt[0] == 0x51u && pkt[1] == 0x0du && pkt[2] == 0xbbu);
    assert(gdpu_aa577_pack_dbv(0x0666u, pkt) == 0x0666u);
    assert(pkt[0] == 0x51u && pkt[1] == 0x06u && pkt[2] == 0x66u);
    assert(gdpu_slider16_to_millinits(0u) == GDPU_BL_MILLINITS_MIN);
    assert(gdpu_slider16_to_millinits(32768u) == GDPU_BL_MILLINITS_MID);
    assert(gdpu_slider16_to_millinits(65536u) == GDPU_BL_MILLINITS_MAX);
    assert(gdpu_millinits_to_slider16(GDPU_BL_MILLINITS_MID) == 32768u);
    assert(gdpu_millinits_to_dbv(GDPU_BL_MILLINITS_MIN) == GDPU_AA577_DBV_MIN_VISIBLE);
    assert(gdpu_millinits_to_dbv(GDPU_BL_MILLINITS_MAX) == GDPU_AA577_DBV_MAX);
    assert(gdpu_fixed16_to_millinits(gdpu_fixed_nits(140000u)) == 140000u);
    cases++;

    /* 9. AA577 live DBV write catches VBlank falling edge and preserves power state. */
    init_active_mocks(&m, &d, &st);
    d.regs[8u / 4u] = 5u; /* MDP_BUSY high initially */
    d.vblank_countdown = 3u;
    unsigned vb = 0u;
    assert(gdpu_aa577_set_dbv(&dsi_io, &st, 0x0dbbu, 1u, &vb) == GDP_OK);
    assert(vb == 1u && d.cmd_count == 1u && d.rec_w0[0] == 0xc0390003u && d.rec_w1[0] == 0xffbb0d51u);
    assert(st.known == 1u && st.on == 1u && st.frozen == 0u);
    cases++;

    /* 10. AA577 60->120 Hz 8-command switch: exact bytes, AR pause/resume, VSYNC halve, verified 120 Hz. */
    init_active_mocks(&m, &d, &st);
    struct gdpu_hz_result res;
    assert(gdpu_aa577_set_hz(&dsi_io, &st, &dpu_io, 120u, &res) == GDP_OK);
    assert(res.mdss_safe == 1u && res.ar_paused == 1u && res.vsync_updated == 1u && res.reverted == 0u);
    assert(res.before_hz_x10 == 600u && res.after_hz_x10 == 1200u);
    assert(res.vsync_before == 0x00180078u && res.vsync_after == 0x0018003cu);
    assert(m.ar_paused_during_dcs == 1u && m.ar_resumed_after_dcs == 1u);
    assert(m.mdss[(GDPU_INTF1_BASE + GDPU_INTF_TEAR_AR_CONFIG) / 4u] == 0x80000001u);
    assert(d.cmd_count == 8u);
    for (unsigned k = 0u; k < 8u; k++) assert(d.rec_ar_bit[k] == 0u);
    /* Verify all 8 stock AA577 120 Hz DCS words */
    assert(d.rec_w0[0] == 0xc0390004u && d.rec_w1[0] == 0x00a55affu);
    assert(d.rec_w0[1] == 0x80150060u);
    assert(d.rec_w0[2] == 0xc0390004u && d.rec_w1[2] == 0x02a55affu);
    assert(d.rec_w0[3] == 0xc0390009u && d.rec_w1[3] == 0x008000b0u &&
           d.rec_w2[3] == 0x00000010u && d.rec_w3[3] == 0xffffff00u && d.rec_len[3] == 16u);
    assert(d.rec_w0[4] == 0xc0390004u && d.rec_w1[4] == 0x2da55affu);
    assert(d.rec_w0[5] == 0xc0390003u && d.rec_w1[5] == 0xff000083u);
    assert(d.rec_w0[6] == 0x801500f2u);
    assert(d.rec_w0[7] == 0xc0390004u && d.rec_w1[7] == 0x00a55affu);
    assert(st.known == 1u && st.on == 1u);
    cases++;

    /* 11. AA577 120->60 Hz switch: step 5 = 83 01 00, step 6 = f2 01, VSYNC doubled (60 -> 120). */
    init_active_mocks(&m, &d, &st);
    m.mdss[(GDPU_INTF1_BASE + GDPU_INTF_TEAR_SYNC_VSYNC) / 4u] = 0x0018003cu;
    m.frame_step_per_100ms = 12u;
    m.frame_step_after_switch = 6u;
    assert(gdpu_aa577_set_hz(&dsi_io, &st, &dpu_io, 60u, &res) == GDP_OK);
    assert(res.vsync_updated == 1u && res.vsync_after == 0x00180078u && res.after_hz_x10 == 600u);
    assert(d.rec_w0[5] == 0xc0390003u && d.rec_w1[5] == 0xff000183u);
    assert(d.rec_w0[6] == 0x801501f2u);
    cases++;

    /* 12. Stall auto-revert: if INTF1 stalls (after_delta == 0), reverts to 60 Hz + restores VSYNC + resumes AR. */
    init_active_mocks(&m, &d, &st);
    m.frame_step_per_100ms = 6u;
    m.frame_step_after_switch = 0u;
    assert(gdpu_aa577_set_hz(&dsi_io, &st, &dpu_io, 120u, &res) == GDP_TIMEOUT);
    assert(res.reverted == 1u && res.vsync_after == 0x00180078u);
    assert(d.cmd_count == 16u && d.rec_w0[13] == 0xc0390003u && d.rec_w1[13] == 0xff000183u && d.rec_w0[14] == 0x801501f2u);
    assert(m.mdss[(GDPU_INTF1_BASE + GDPU_INTF_TEAR_AR_CONFIG) / 4u] == 0x80000001u);
    cases++;

    /* 13. MDSS clocks gated during display.hz -> ZERO MDSS reads/writes, still sends 8 DCS commands safely. */
    init_active_mocks(&m, &d, &st);
    m.gcc[GDPU_GCC_DISP_AHB_OFF / 4u] = 0x80000000u;
    assert(gdpu_aa577_set_hz(&dsi_io, &st, &dpu_io, 120u, &res) == GDP_OK);
    assert(res.mdss_safe == 0u && res.ar_paused == 0u && m.mdss_reads == 0u && m.dpu_writes == 0u && d.cmd_count == 8u);
    cases++;

    /* 14. Invalid Hz rejected cleanly with zero writes. */
    init_active_mocks(&m, &d, &st);
    assert(gdpu_aa577_set_hz(&dsi_io, &st, &dpu_io, 90u, &res) == GDP_ARGUMENT && d.cmd_count == 0u && m.dpu_writes == 0u);
    assert(gdpu_aa577_set_hz(&dsi_io, &st, &dpu_io, 0u, &res) == GDP_ARGUMENT && d.cmd_count == 0u);
    cases++;

    /* ---- Wave 3A: 3-Slot Zero-Copy Hardware Scanout & Active-CTL Flip Tests ---- */
    struct gdpu_zc_state zc;
    const struct gdpu_flip_ops flip_ops = { &dpu_io, &m, flip_delay_us, flip_clean_slot };

    /* 15. Opt-in disabled (default): ZERO MMIO reads/writes, flip & acquire rejected. */
    init_active_mocks(&m, &d, &st);
    assert(gdpu_zc_init(&zc, &dpu_io, 0u) == GDPU_FLIP_DISABLED);
    assert(zc.opt_in == 0u && zc.ready == 0u && zc.active_slot == 0u && zc.active_sspp_pa == GDPU_SPLASH_PHYS);
    assert(m.gcc_reads == 0u && m.dispcc_reads == 0u && m.mdss_reads == 0u && m.dpu_writes == 0u);
    unsigned slot = 99u;
    assert(gdpu_zc_acquire_back_slot(&zc, &slot) == GDPU_FLIP_DISABLED);
    assert(gdpu_flip_slot(&zc, &flip_ops, 1u) == GDPU_FLIP_DISABLED);
    assert(m.gcc_reads == 0u && m.mdss_reads == 0u && m.dpu_writes == 0u);
    cases++;

    /* 16. Init clock-gated (GCC, GDSC, AHB, MDP): ZERO MDSS reads/writes. */
    init_active_mocks(&m, &d, &st);
    m.gcc[GDPU_GCC_DISP_AHB_OFF / 4u] = 0x80000000u;
    assert(gdpu_zc_init(&zc, &dpu_io, 1u) == GDPU_FLIP_CLOCK_GATED);
    assert(zc.ready == 0u && m.dispcc_reads == 0u && m.mdss_reads == 0u && m.dpu_writes == 0u);
    init_active_mocks(&m, &d, &st);
    m.dispcc[GDPU_DISPCC_MDSS_MDP_CBCR / 4u] = 0x80000000u;
    assert(gdpu_zc_init(&zc, &dpu_io, 1u) == GDPU_FLIP_CLOCK_GATED);
    assert(zc.ready == 0u && m.mdss_reads == 0u && m.dpu_writes == 0u);
    cases++;

    /* 17. Init rejects wrong SSPP_SRC0_ADDR, wrong stride, or missing DSI CTL. */
    init_active_mocks(&m, &d, &st);
    m.mdss[(gdpu_sspp_base(0u) + GDPU_SSPP_SRC0_ADDR) / 4u] = 0x80000000u;
    m.mdss[(gdpu_sspp_base(1u) + GDPU_SSPP_SRC0_ADDR) / 4u] = 0x80000000u;
    assert(gdpu_zc_init(&zc, &dpu_io, 1u) == GDPU_FLIP_NO_SCANOUT && zc.ready == 0u && m.dpu_writes == 0u);
    init_active_mocks(&m, &d, &st);
    m.mdss[(gdpu_sspp_base(0u) + GDPU_SSPP_YSTRIDE0) / 4u] = 4096u;
    assert(gdpu_zc_init(&zc, &dpu_io, 1u) == GDPU_FLIP_NO_SCANOUT && zc.ready == 0u && m.dpu_writes == 0u);
    init_active_mocks(&m, &d, &st);
    m.mdss[(GDPU_CTL_BASE(0u) + GDPU_CTL_INTF_ACTIVE) / 4u] = 0u;
    assert(gdpu_zc_init(&zc, &dpu_io, 1u) == GDPU_FLIP_NO_SCANOUT && zc.ready == 0u && m.dpu_writes == 0u);
    cases++;

    /* 18. Strict [0xD5100000, 0xD7B00000) bounds checking & MDSS write whitelist. */
    assert(gdpu_zc_slot_pa(0u) == 0xd5100000u);
    assert(gdpu_zc_slot_pa(1u) == 0xd5f00000u);
    assert(gdpu_zc_slot_pa(2u) == 0xd6d00000u);
    assert(gdpu_zc_slot_pa(3u) == 0u);
    assert(gdpu_zc_pa_in_pool(0xd5100000u, GDPU_ZC_FRAME_BYTES) == 1u);
    assert(gdpu_zc_pa_in_pool(0xd5f00000u, GDPU_ZC_FRAME_BYTES) == 1u);
    assert(gdpu_zc_pa_in_pool(0xd6d00000u, GDPU_ZC_FRAME_BYTES) == 1u);
    assert(gdpu_zc_pa_in_pool(0xd6d00000u, GDPU_SPLASH_SLOT_BYTES) == 1u);
    /* Reject below pool, guard 1 MiB [0xD7B00000, 0xD7C00000), unaligned, overflow, zero bytes */
    assert(gdpu_zc_pa_in_pool(0xd50fffc0u, GDPU_ZC_FRAME_BYTES) == 0u);
    assert(gdpu_zc_pa_in_pool(0xd7b00000u, 4096u) == 0u);
    assert(gdpu_zc_pa_in_pool(0xd6d00040u, GDPU_SPLASH_SLOT_BYTES) == 0u);
    assert(gdpu_zc_pa_in_pool(0xd5100004u, GDPU_ZC_FRAME_BYTES) == 0u);
    assert(gdpu_zc_pa_in_pool(0xd5100000u, 0u) == 0u);
    assert(gdpu_zc_pa_in_pool(0xd5100000u, GDPU_SPLASH_SLOT_BYTES + 4u) == 0u);
    assert(gdpu_zc_pa_in_pool(0xffffffc0u, 4096u) == 0u);

    init_active_mocks(&m, &d, &st);
    assert(gdpu_zc_init(&zc, &dpu_io, 0u) == GDPU_FLIP_DISABLED);
    assert(gdpu_mdss_write_allowed(&zc, GDPU_INTF1_BASE + GDPU_INTF_TEAR_AR_CONFIG) == 1u);
    assert(gdpu_mdss_write_allowed(&zc, GDPU_CTL_BASE(0u) + GDPU_CTL_FLUSH) == 0u);
    assert(gdpu_mdss_write_allowed(&zc, gdpu_sspp_base(0u) + GDPU_SSPP_SRC0_ADDR) == 0u);

    assert(gdpu_zc_init(&zc, &dpu_io, 1u) == GDPU_FLIP_OK);
    assert(gdpu_mdss_write_allowed(&zc, GDPU_CTL_BASE(0u) + GDPU_CTL_FLUSH) == 1u);
    assert(gdpu_mdss_write_allowed(&zc, GDPU_CTL_BASE(0u) + GDPU_CTL_START) == 1u);
    assert(gdpu_mdss_write_allowed(&zc, gdpu_sspp_base(0u) + GDPU_SSPP_SRC0_ADDR) == 1u);
    assert(gdpu_mdss_write_allowed(&zc, gdpu_sspp_base(0u) + GDPU_SSPP_YSTRIDE0) == 1u);
    assert(gdpu_mdss_write_allowed(&zc, gdpu_sspp_base(1u) + GDPU_SSPP_SRC0_ADDR) == 1u);
    assert(gdpu_mdss_write_allowed(&zc, gdpu_sspp_base(1u) + GDPU_SSPP_YSTRIDE0) == 1u);
    /* Undiscovered CTL/SSPP & non-flip offsets MUST be rejected */
    assert(gdpu_mdss_write_allowed(&zc, GDPU_CTL_BASE(1u) + GDPU_CTL_FLUSH) == 0u);
    assert(gdpu_mdss_write_allowed(&zc, GDPU_CTL_BASE(0u) + GDPU_CTL_TOP) == 0u);
    assert(gdpu_mdss_write_allowed(&zc, gdpu_sspp_base(2u) + GDPU_SSPP_SRC0_ADDR) == 0u);
    assert(gdpu_mdss_write_allowed(&zc, gdpu_sspp_base(0u) + GDPU_SSPP_SRC_FORMAT) == 0u);
    /* Out-of-range slot index and tampered slot PA rejected with ZERO writes */
    assert(gdpu_flip_slot(&zc, &flip_ops, 3u) == GDPU_FLIP_BOUNDS && m.dpu_writes == 0u);
    zc.slot_pa[1] = 0xd7b00000u;
    assert(gdpu_flip_slot(&zc, &flip_ops, 1u) == GDPU_FLIP_BOUNDS && m.dpu_writes == 0u);
    cases++;

    /* 19. Full 3-slot rotation (0 -> 1 -> 2 -> 0 -> 1 -> 2), ABL slot-0 guard,
     * cache-clean ordering, SSPP_SRC0_ADDR + preserved YSTRIDE0 + active-CTL FLUSH. */
    init_active_mocks(&m, &d, &st);
    m.mdss[(gdpu_sspp_base(0u) + GDPU_SSPP_YSTRIDE0) / 4u] = 0x13c013c0u; /* preserve upper 16b */
    assert(gdpu_zc_init(&zc, &dpu_io, 1u) == GDPU_FLIP_OK);
    assert(zc.ready == 1u && zc.ctl_index == 0u && zc.pipe_mask == 0x3u);
    assert(zc.flush_mask == (GDPU_CTL_FLUSH_ACTIVE | (1u << 0) | (1u << 1)));
    assert(zc.active_slot == 0u && zc.boot_slot_free == 0u && zc.need_start == 0u);
    assert(m.dpu_writes == 0u); /* init is strictly read-only */

    /* Abort test before flip: acquiring slot 1 then aborting leaves active_slot=0,
     * boot_slot_free=0, and rewinds next_cursor to 1 so no slot is skipped. */
    assert(gdpu_zc_acquire_back_slot(&zc, &slot) == GDPU_FLIP_OK && slot == 1u);
    gdpu_zc_abort_back_slot(&zc, slot);
    assert(zc.write_slot == GDPU_ZC_SLOT_NONE && zc.next_cursor == 1u);

    const unsigned expected_slots[6] = { 1u, 2u, 0u, 1u, 2u, 0u };
    for (unsigned step = 0u; step < 6u; step++) {
        m.sspp_write_count = 0u;
        m.sspp_first_seq = 0u;
        assert(gdpu_zc_acquire_back_slot(&zc, &slot) == GDPU_FLIP_OK);
        assert(slot == expected_slots[step]);
        assert(slot != zc.active_slot);
        if (step == 0u) assert(zc.boot_slot_free == 0u);
        assert(gdpu_flip_slot(&zc, &flip_ops, slot) == GDPU_FLIP_OK);
        uint32_t want_pa = gdpu_zc_slot_pa(slot);
        assert(zc.active_slot == slot && zc.active_sspp_pa == want_pa);
        assert(zc.write_slot == GDPU_ZC_SLOT_NONE && zc.boot_slot_free == 1u);
        assert(zc.flips == (uint64_t)(step + 1u) && zc.fallbacks == 0ULL);
        /* Cache clean MUST occur strictly before SSPP_SRC0_ADDR and CTL_FLUSH writes! */
        assert(m.clean_calls == step + 1u && m.clean_last_slot == slot && m.clean_last_pa == want_pa);
        assert(m.clean_last_bytes == GDPU_ZC_FRAME_BYTES);
        assert(m.clean_last_seq < m.sspp_first_seq && m.sspp_first_seq < m.ctl_flush_last_seq);
        /* Verify both pipes updated + YSTRIDE0 preserved + CTL_FLUSH active mask written. */
        assert(m.mdss[(gdpu_sspp_base(0u) + GDPU_SSPP_SRC0_ADDR) / 4u] == want_pa);
        assert(m.mdss[(gdpu_sspp_base(1u) + GDPU_SSPP_SRC0_ADDR) / 4u] == want_pa);
        assert(m.mdss[(gdpu_sspp_base(0u) + GDPU_SSPP_YSTRIDE0) / 4u] == 0x13c013c0u);
        assert(m.mdss[(gdpu_sspp_base(1u) + GDPU_SSPP_YSTRIDE0) / 4u] == 5056u);
        assert(m.ctl_flush_last_val == 0x00020003u);
    }
    assert(m.ctl_start_writes == 0u);
    cases++;

    /* 20. Source-split Case B (vig1 has byte offset 632*4 = 2528 inside row 0). */
    init_active_mocks(&m, &d, &st);
    m.mdss[(gdpu_sspp_base(1u) + GDPU_SSPP_SRC0_ADDR) / 4u] = GDPU_SPLASH_PHYS + 632u * 4u;
    assert(gdpu_zc_init(&zc, &dpu_io, 1u) == GDPU_FLIP_OK);
    assert(zc.pipe_mask == 0x3u && zc.pipe_addr_off[0] == 0u && zc.pipe_addr_off[1] == 2528u);
    assert(gdpu_flip_slot(&zc, &flip_ops, 2u) == GDPU_FLIP_OK);
    assert(m.mdss[(gdpu_sspp_base(0u) + GDPU_SSPP_SRC0_ADDR) / 4u] == 0xd6d00000u);
    assert(m.mdss[(gdpu_sspp_base(1u) + GDPU_SSPP_SRC0_ADDR) / 4u] == 0xd6d00000u + 2528u);
    cases++;

    /* 21. Command-mode CTL_START when INTF1 AR is disabled from boot. */
    init_active_mocks(&m, &d, &st);
    m.mdss[(GDPU_INTF1_BASE + GDPU_INTF_TEAR_AR_CONFIG) / 4u] = 0x00000001u; /* AR bit 31 = 0 */
    m.flush_clear_only_on_start = 1u;
    assert(gdpu_zc_init(&zc, &dpu_io, 1u) == GDPU_FLIP_OK && zc.need_start == 1u);
    assert(gdpu_flip_slot(&zc, &flip_ops, 1u) == GDPU_FLIP_OK);
    assert(m.ctl_start_writes == 1u && zc.start_kicks == 1ULL && zc.flips == 1ULL);
    cases++;

    /* 22. Command-mode CTL_START auto-detection when AR=1 but TE needs explicit CTL_START. */
    init_active_mocks(&m, &d, &st);
    m.flush_clear_only_on_start = 1u;
    assert(gdpu_zc_init(&zc, &dpu_io, 1u) == GDPU_FLIP_OK && zc.need_start == 0u);
    assert(gdpu_flip_slot(&zc, &flip_ops, 1u) == GDPU_FLIP_OK);
    assert(zc.need_start == 1u && m.ctl_start_writes == 1u && zc.start_kicks == 1ULL);
    uint64_t polls_before = zc.latch_polls;
    assert(gdpu_flip_slot(&zc, &flip_ops, 2u) == GDPU_FLIP_OK);
    assert(m.ctl_start_writes == 2u && zc.latch_polls - polls_before <= 2ULL);
    cases++;

    /* 23. Automatic fallback on live mid-run clock drop (ZERO MDSS reads/writes). */
    init_active_mocks(&m, &d, &st);
    assert(gdpu_zc_init(&zc, &dpu_io, 1u) == GDPU_FLIP_OK);
    assert(gdpu_flip_slot(&zc, &flip_ops, 1u) == GDPU_FLIP_OK && zc.flips == 1ULL);
    m.dispcc[GDPU_DISPCC_MDSS_MDP_CBCR / 4u] = 0x80000000u; /* clock dropped! */
    unsigned mdss_r_before = m.mdss_reads, dpu_w_before = m.dpu_writes;
    assert(gdpu_flip_slot(&zc, &flip_ops, 2u) == GDPU_FLIP_CLOCK_GATED);
    assert(m.mdss_reads == mdss_r_before && m.dpu_writes == dpu_w_before);
    assert(zc.fallback_active == 1u && zc.ready == 0u && zc.fallbacks == 1ULL);
    assert(gdpu_mdss_write_allowed(&zc, GDPU_CTL_BASE(0u) + GDPU_CTL_FLUSH) == 0u);
    assert(gdpu_zc_acquire_back_slot(&zc, &slot) == GDPU_FLIP_FALLBACK);
    assert(gdpu_flip_slot(&zc, &flip_ops, 2u) == GDPU_FLIP_FALLBACK && zc.fallbacks == 2ULL);
    assert(m.mdss_reads == mdss_r_before && m.dpu_writes == dpu_w_before);
    cases++;

    /* 24. Automatic fallback on CTL_FLUSH latch stall -> restores SSPP to slot 0 (0xD5100000). */
    init_active_mocks(&m, &d, &st);
    assert(gdpu_zc_init(&zc, &dpu_io, 1u) == GDPU_FLIP_OK);
    assert(gdpu_flip_slot(&zc, &flip_ops, 1u) == GDPU_FLIP_OK && zc.active_slot == 1u);
    m.flush_never_clear = 1u;
    assert(gdpu_flip_slot(&zc, &flip_ops, 2u) == GDPU_FLIP_LATCH_TIMEOUT);
    assert(zc.fallback_active == 1u && zc.ready == 0u && zc.fallbacks == 1ULL);
    assert(zc.active_slot == 0u && zc.active_sspp_pa == GDPU_SPLASH_PHYS);
    assert(m.mdss[(gdpu_sspp_base(0u) + GDPU_SSPP_SRC0_ADDR) / 4u] == GDPU_SPLASH_PHYS);
    assert(m.mdss[(gdpu_sspp_base(1u) + GDPU_SSPP_SRC0_ADDR) / 4u] == GDPU_SPLASH_PHYS);
    cases++;

    /* 25. Automatic fallback on MDSS bus fault (0xffffffffu) without issuing restore writes. */
    init_active_mocks(&m, &d, &st);
    assert(gdpu_zc_init(&zc, &dpu_io, 1u) == GDPU_FLIP_OK);
    m.flush_bus_fault = 1u;
    assert(gdpu_flip_slot(&zc, &flip_ops, 1u) == GDPU_FLIP_IO_ERROR);
    assert(m.dpu_writes == 0u && zc.fallback_active == 1u && zc.ready == 0u && zc.fallbacks == 1ULL);
    cases++;

    /* 26. Pre-existing pending CTL_FLUSH clears before flip; stuck pre-flush falls back. */
    init_active_mocks(&m, &d, &st);
    assert(gdpu_zc_init(&zc, &dpu_io, 1u) == GDPU_FLIP_OK);
    m.mdss[(GDPU_CTL_BASE(0u) + GDPU_CTL_FLUSH) / 4u] = zc.flush_mask;
    m.flush_clear_after_polls = 2u;
    assert(gdpu_flip_slot(&zc, &flip_ops, 1u) == GDPU_FLIP_OK && zc.active_slot == 1u);
    m.mdss[(GDPU_CTL_BASE(0u) + GDPU_CTL_FLUSH) / 4u] = zc.flush_mask;
    m.flush_never_clear = 1u;
    assert(gdpu_flip_slot(&zc, &flip_ops, 2u) == GDPU_FLIP_LATCH_TIMEOUT && zc.fallback_active == 1u);
    cases++;

    printf("SM8650 DPU telemetry, AA577 DBV, 120Hz DCS & Wave 3A 3-slot zero-copy flip: %u cases passed\n", cases);
    return 0;
}
