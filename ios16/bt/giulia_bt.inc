/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * WCN7850 ("bt_kiwi") QUPv3 GENI HS-UART (0x00898000) COM7 diagnostic bridge.
 *
 * ZERO automatic MMIO/GPIO access at boot:
 *   - bt.status: strictly read-only TLMM (GPIO 16/17/18/24..27) + GCC wrap2/SE14/GPLL0/DFS
 *     clock check + conditional GENI 0x00898000 revision/FIFO probe (write=NULL, writes=0).
 *   - bt.probe:  double opt-in (requires giulia_debug=1 AND giulia_bt=1..2); runs full
 *     read-only preflight, enables GCC wrap2_s6 (7.3728 MHz) + GPIO 24..27 HS-UART pinmux,
 *     verifies GENI 0x00898000, safely asserts GPIO 17 (BT_EN, >=150 ms) ONLY if WL_EN(16)=1
 *     and SW_CTRL(18)=1 confirm shared UEFI WCN7850 rails are live, probes WCN7850 over H4
 *     HCI/EDL (115200 bps for giulia_bt=1; +3.2 Mbps switch for giulia_bt=2), and
 *     unconditionally quiesces GENI and restores BT_EN/pinmux/GCC before exit.
 *
 * All ARM64 MMIO uses strict non-writeback ldr/str inline asm for Gunyah EL2 ESR.ISV=1.
 */
/* GIULIA_BT_UART_CORE is embedded here by the profile generator. */
/* GIULIA_BT_HCI_CORE is embedded here by the profile generator. */
static struct {
    vm_offset_t gcc, qup_wrap, uart_se;
    vm_offset_t gpio[7]; /* 16, 17, 18, 24, 25, 26, 27 */
    struct gbt_uart_state uart;
    struct gbt_qca_state qca;
    struct gbt_hw_bringup_state hw_br;
    unsigned pending, mode;
    unsigned bt_en_write_armed;
    unsigned write_count;
} gbt_rt;

static const unsigned gbt_gpio_nums[7] = {
    GBT_GPIO_WL_EN, GBT_GPIO_BT_EN, GBT_GPIO_SW_CTRL,
    GBT_GPIO_UART_CTS, GBT_GPIO_UART_RTS, GBT_GPIO_UART_TX, GBT_GPIO_UART_RX
};

/* Strict non-writeback LDR/STR so Qualcomm Gunyah EL2 always sees ESR.ISV=1. */
static uint32_t gbt_mmio_rd(vm_offset_t base, unsigned offset)
{
    vm_offset_t addr = base + (vm_offset_t)offset;
#if defined(__aarch64__)
    uint32_t v;
    __asm__ volatile("ldr %w0, [%1]\n\tdmb oshld" : "=r"(v) : "r"(addr) : "memory");
    return v;
#else
    uint32_t v = *(volatile uint32_t *)addr;
    __asm__ volatile("dsb sy" ::: "memory");
    return v;
#endif
}

static void gbt_mmio_wr(vm_offset_t base, unsigned offset, uint32_t v)
{
    vm_offset_t addr = base + (vm_offset_t)offset;
#if defined(__aarch64__)
    __asm__ volatile("str %w0, [%1]\n\tdsb sy" : : "r"(v), "r"(addr) : "memory");
#else
    *(volatile uint32_t *)addr = v;
    __asm__ volatile("dsb sy" ::: "memory");
#endif
}

static vm_offset_t gbt_space_base(unsigned space, unsigned *limit)
{
    if (space == GBT_SPACE_GCC) { *limit = GBT_GCC_SIZE; return gbt_rt.gcc; }
    if (space == GBT_SPACE_QUP_WRAP) { *limit = GBT_QUP2_WRAP_SIZE; return gbt_rt.qup_wrap; }
    if (space == GBT_SPACE_UART_SE) { *limit = GBT_UART_SE_SIZE; return gbt_rt.uart_se; }
    if (space >= GBT_SPACE_GPIO_WL_EN && space <= GBT_SPACE_GPIO_RX) {
        *limit = GBT_TLMM_GPIO_STRIDE;
        return gbt_rt.gpio[space - GBT_SPACE_GPIO_WL_EN];
    }
    *limit = 0u;
    return 0;
}

static uint32_t gbt_io_read(void *ctx, unsigned space, unsigned offset)
{
    (void)ctx;
    unsigned limit = 0u;
    vm_offset_t base = gbt_space_base(space, &limit);
    if (!base || (offset & 3u) != 0u || offset >= limit) return 0xffffffffu;
    return gbt_mmio_rd(base, offset);
}

static int gbt_gcc_write_allowed(unsigned offset)
{
    return offset == GBT_GCC_APCS_VOTE2 ||
           offset == GBT_GCC_WRAP2_S6_CMD_RCGR ||
           offset == GBT_GCC_WRAP2_S6_CFG_RCGR ||
           offset == GBT_GCC_WRAP2_S6_M ||
           offset == GBT_GCC_WRAP2_S6_N ||
           offset == GBT_GCC_WRAP2_S6_D;
}

/* Strictly whitelisted opt-in probe writer:
 *   - UART SE14 (0x00898000..0x0089bfff)
 *   - GCC SE6 vote2 + RCG2 (0x52010, 0x1e760..0x1e770) ONLY
 *   - TLMM GPIO 24..27 CFG (0x00) ONLY
 *   - TLMM GPIO 17 (BT_EN) CFG/IO (0x00/0x04) ONLY when explicitly armed after rail check
 * NEVER writable: GPIO 16 (WL_EN), GPIO 18 (SW_CTRL), QUP wrapper, or any other GCC offset. */
static void gbt_io_write_probe(void *ctx, unsigned space, unsigned offset, uint32_t value)
{
    (void)ctx;
    if ((offset & 3u) != 0u) return;
    if (space == GBT_SPACE_UART_SE) {
        if (!gbt_rt.uart_se || offset >= GBT_UART_SE_SIZE) return;
        gbt_mmio_wr(gbt_rt.uart_se, offset, value);
        gbt_rt.write_count++;
        return;
    }
    if (space == GBT_SPACE_GCC) {
        if (!gbt_rt.gcc || !gbt_gcc_write_allowed(offset)) return;
        gbt_mmio_wr(gbt_rt.gcc, offset, value);
        gbt_rt.write_count++;
        return;
    }
    if (space >= GBT_SPACE_GPIO_CTS && space <= GBT_SPACE_GPIO_RX) {
        vm_offset_t base = gbt_rt.gpio[space - GBT_SPACE_GPIO_WL_EN];
        if (!base || offset != GBT_TLMM_CFG_OFF) return;
        gbt_mmio_wr(base, offset, value);
        gbt_rt.write_count++;
        return;
    }
    if (space == GBT_SPACE_GPIO_BT_EN) {
        vm_offset_t base = gbt_rt.gpio[GBT_SPACE_GPIO_BT_EN - GBT_SPACE_GPIO_WL_EN];
        if (!gbt_rt.bt_en_write_armed || !base ||
            (offset != GBT_TLMM_CFG_OFF && offset != GBT_TLMM_IO_OFF)) return;
        gbt_mmio_wr(base, offset, value);
        gbt_rt.write_count++;
        return;
    }
}

static int gbt_io_ensure_se(void *ctx)
{
    (void)ctx;
    if (!gbt_rt.qup_wrap)
        gbt_rt.qup_wrap = ml_io_map((vm_offset_t)GBT_QUP2_WRAP_PHYS, GBT_QUP2_WRAP_SIZE);
    if (!gbt_rt.uart_se)
        gbt_rt.uart_se = ml_io_map((vm_offset_t)GBT_UART_SE_PHYS, GBT_UART_SE_SIZE);
    return gbt_rt.qup_wrap != 0 && gbt_rt.uart_se != 0;
}

static uint64_t gbt_io_now_us(void *ctx)
{
    (void)ctx;
    uint64_t ns = 0ULL;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000ULL;
}

static void gbt_io_delay_us(void *ctx, unsigned us)
{
    (void)ctx;
    delay(us);
}

static void gbt_io_sleep_ms(void *ctx, unsigned ms)
{
    (void)ctx;
    uint64_t deadline;
    clock_interval_to_deadline(ms, NSEC_PER_MSEC, &deadline);
    assert_wait_deadline((event_t)&gbt_rt, THREAD_UNINT, deadline);
    thread_block(THREAD_CONTINUE_NULL);
}

/* Strictly read-only I/O table for bt.status (write callback is NULL -> writes=0). */
static const struct gbt_uart_io gbt_uart_ro_ops = {
    NULL, gbt_io_read, NULL, gbt_io_ensure_se, NULL, NULL, gbt_io_now_us, gbt_io_delay_us
};

/* Low-level bounded HW ops for GCC/TLMM bring-up & restore (no nested clock callback). */
static const struct gbt_uart_io gbt_uart_hw_ops = {
    NULL, gbt_io_read, gbt_io_write_probe, gbt_io_ensure_se,
    NULL, NULL, gbt_io_now_us, gbt_io_delay_us
};

static int gbt_io_set_ser_clk_hz(void *ctx, uint32_t target_hz)
{
    (void)ctx;
    if (!gbt_rt.uart.gcc_dfs_enabled && gbt_rt.hw_br.active_se_clk_hz == target_hz &&
        gbt_rt.uart.inferred_ser_clk_hz == target_hz) {
        return 0;
    }
    return gbt_gcc_set_se6_rate(&gbt_uart_hw_ops, &gbt_rt.uart, &gbt_rt.hw_br, target_hz) == GBT_UART_OK ? 0 : -1;
}

static uint32_t gbt_io_get_ser_clk_hz(void *ctx)
{
    (void)ctx;
    return gbt_rt.hw_br.active_se_clk_hz ? gbt_rt.hw_br.active_se_clk_hz : gbt_rt.uart.inferred_ser_clk_hz;
}

/* Opt-in probe I/O table with dynamic GCC SE6 clock-rate switching (115200 <-> 3.2 Mbps). */
static const struct gbt_uart_io gbt_uart_probe_ops = {
    NULL, gbt_io_read, gbt_io_write_probe, gbt_io_ensure_se,
    gbt_io_set_ser_clk_hz, gbt_io_get_ser_clk_hz, gbt_io_now_us, gbt_io_delay_us
};

static int gbt_hci_uart_tx(void *ctx, const uint8_t *buf, size_t len, unsigned timeout_us)
{
    (void)ctx;
    int err = gbt_uart_tx(&gbt_uart_probe_ops, &gbt_rt.uart, buf, len, timeout_us);
    if (err == GBT_UART_OK) return GBT_HCI_OK;
    return err == GBT_UART_TIMEOUT ? GBT_HCI_TIMEOUT : GBT_HCI_IO;
}

static int gbt_hci_uart_rx(void *ctx, uint8_t *buf, size_t len, unsigned timeout_us)
{
    (void)ctx;
    int err = gbt_uart_rx_exact(&gbt_uart_probe_ops, &gbt_rt.uart, buf, len, timeout_us);
    if (err == GBT_UART_OK) return GBT_HCI_OK;
    return err == GBT_UART_TIMEOUT ? GBT_HCI_TIMEOUT : GBT_HCI_IO;
}

static int gbt_hci_uart_drain(void *ctx, size_t max_bytes, unsigned quiet_us, size_t *out_drained)
{
    (void)ctx;
    int err = gbt_uart_drain_rx(&gbt_uart_probe_ops, &gbt_rt.uart, max_bytes, quiet_us, out_drained);
    return err == GBT_UART_OK ? GBT_HCI_OK : GBT_HCI_IO;
}

static int gbt_hci_uart_set_baud(void *ctx, uint32_t baud)
{
    (void)ctx;
    (void)gbt_uart_set_manual_rfr(&gbt_uart_probe_ops, &gbt_rt.uart, 1u);
    int err = gbt_uart_set_baud(&gbt_uart_probe_ops, &gbt_rt.uart, baud);
    (void)gbt_uart_set_manual_rfr(&gbt_uart_probe_ops, &gbt_rt.uart, 0u);
    return err == GBT_UART_OK ? 0 : -1;
}

static const struct gbt_hci_io gbt_hci_ops = {
    NULL, gbt_hci_uart_tx, gbt_hci_uart_rx, gbt_hci_uart_drain,
    gbt_hci_uart_set_baud, gbt_io_sleep_ms
};

static int gbt_optin_level(void)
{
    int level = 0;
    PE_parse_boot_argn("giulia_bt", &level, sizeof(level));
    return (level == 1 || level == 2) ? level : 0;
}

static int gbt_optin_enabled(void)
{
    return gbt_optin_level() > 0;
}

static int gbt_map_ro_windows(void)
{
    if (!gbt_rt.gcc) gbt_rt.gcc = ml_io_map((vm_offset_t)GBT_GCC_PHYS, GBT_GCC_SIZE);
    if (!gbt_rt.gcc) return 0;
    for (unsigned i = 0u; i < 7u; i++) {
        if (!gbt_rt.gpio[i]) {
            gbt_rt.gpio[i] = ml_io_map(
                (vm_offset_t)(GBT_TLMM_GPIO_BASE + gbt_gpio_nums[i] * GBT_TLMM_GPIO_STRIDE),
                GBT_TLMM_GPIO_STRIDE);
        }
        if (!gbt_rt.gpio[i]) return 0;
    }
    return 1;
}

static void gbt_log_status(int probe_err, unsigned writes)
{
    const struct gbt_uart_state *u = &gbt_rt.uart;
    printf("GIULIA BT: status probe=%d giulia_bt=%d clocks_on=%u se_probed=%u hw_ready=%u writes=%u\n",
        probe_err, gbt_optin_level(), u->clocks_on, u->se_probed, u->hw_ready_for_fifo, writes);
    printf("GIULIA BT: gpio wl_en16=0x%x/%u bt_en17=0x%x/%u sw_ctrl18=0x%x/%u pdc=%u/%u uart_mux=%u/%u/%u/%u mux_ok=%u\n",
        u->wl_en.cfg, u->wl_en.out_level, u->bt_en.cfg, u->bt_en.out_level,
        u->sw_ctrl.cfg, u->sw_ctrl.in_level, u->sw_ctrl_pdc_present, u->sw_ctrl_pdc_wake_en,
        u->pin_cts.mux, u->pin_rts.mux, u->pin_tx.mux, u->pin_rx.mux, u->uart_pins_muxed);
    printf("GIULIA BT: gcc m_ahb=0x%x(%u) s_ahb=0x%x(%u) se6=0x%x(%u) vote2=0x%x rcgr=0x%x/0x%x m=0x%x n=0x%x d=0x%x dfsr=0x%x(%u) gpll0=0x%x(%u) se_clk_hz=%u\n",
        u->gcc_m_ahb, u->m_ahb_on, u->gcc_s_ahb, u->s_ahb_on, u->gcc_se6, u->se6_on,
        u->gcc_vote2, u->gcc_cmd_rcgr, u->gcc_cfg_rcgr, u->gcc_rcg_m, u->gcc_rcg_n,
        u->gcc_rcg_d, u->gcc_cmd_dfsr, u->gcc_dfs_enabled, u->gcc_gpll0_mode,
        u->gpll0_locked, u->inferred_ser_clk_hz);
    if (u->se_probed) {
        printf("GIULIA BT: geni qup_ver=0x%x os=%u fw=0x%x proto=%u if_dis=0x%x status=0x%x dma=0x%x/%u tx_fifo=%u/%u rx_fifo=%u/%u ios=0x%x cts=%u rfr=0x%x\n",
            u->qup_hw_ver, u->oversampling, u->fw_rev, u->proto, u->if_disable, u->status,
            u->dma_mode_en, u->dma_active,
            u->tx_fifo_status & GBT_TX_FIFO_WC_MASK, u->tx_fifo_depth,
            u->rx_fifo_status & GBT_RX_FIFO_WC_MASK, u->rx_fifo_depth,
            u->ios, u->cts_asserted, u->manual_rfr);
    } else {
        printf("GIULIA BT: geni se_probed=0 reason=gcc-clocks-off (0x00898000 not touched)\n");
    }
}

static void gbt_worker(void *unused, wait_result_t wait)
{
    (void)unused; (void)wait;
    if (!gbt_map_ro_windows()) {
        printf("GIULIA BT: register map failed\n");
        goto out;
    }

    if (gbt_rt.mode == 1u) {
        int err = gbt_uart_probe_ro(&gbt_uart_ro_ops, &gbt_rt.uart);
        gbt_log_status(err, 0u);
    } else if (gbt_rt.mode == 2u) {
        int opt_lvl = gbt_optin_level();
        gbt_rt.write_count = 0u;
        gbt_rt.bt_en_write_armed = 0u;
        gbt_hw_bringup_zero(&gbt_rt.hw_br);

        /* Step 1: Strictly read-only preflight before any hardware mutation. */
        int err = gbt_uart_probe_ro(&gbt_uart_ro_ops, &gbt_rt.uart);
        gbt_log_status(err, 0u);

        /* Step 2: Enable GCC wrap2_s6 clock @ 7.3728 MHz (115200 bps, OS=16, div=4). */
        int gcc_err = gbt_hw_enable_gcc_se6(&gbt_uart_hw_ops, &gbt_rt.uart,
                                            &gbt_rt.hw_br, 7372800u);
        printf("GIULIA BT: probe gcc_se6 err=%d voted=%u rcg_mod=%u dfs=%u se_clk_hz=%u\n",
            gcc_err, gbt_rt.hw_br.gcc_voted_by_us, gbt_rt.hw_br.gcc_rcg_modified,
            gbt_rt.hw_br.gcc_dfs_active, gbt_rt.hw_br.active_se_clk_hz);
        if (gcc_err != GBT_UART_OK) goto probe_restore;

        /* Step 3: Program TLMM GPIO 24..27 to qup2_se6_l0..l3 active HS-UART pinmux. */
        int mux_err = gbt_hw_enable_uart_pinmux(&gbt_uart_hw_ops, &gbt_rt.hw_br);
        printf("GIULIA BT: probe pinmux err=%d configured=%u\n",
            mux_err, gbt_rt.hw_br.pinmux_configured);
        if (mux_err != GBT_UART_OK) goto probe_restore;

        /* Step 4: Re-probe GENI SE14 (0x00898000) read-only now that clocks & pinmux are live. */
        err = gbt_uart_probe_ro(&gbt_uart_ro_ops, &gbt_rt.uart);
        gbt_log_status(err, gbt_rt.write_count);
        if (err != GBT_UART_OK || !gbt_rt.uart.hw_ready_for_fifo || !gbt_rt.uart.uart_pins_muxed) {
            printf("GIULIA BT: probe aborted post-clock preflight err=%d hw_ready=%u mux_ok=%u\n",
                err, gbt_rt.uart.hw_ready_for_fifo, gbt_rt.uart.uart_pins_muxed);
            goto probe_restore;
        }

        /* Step 5: Verify or safely pulse GPIO 17 (BT_EN) ONLY when shared WCN7850 rails
         * are proven live by WL_EN(16)=1 AND SW_CTRL(18)=1; waits >= 150 ms (160 ms). */
        gbt_rt.bt_en_write_armed = 1u;
        int bt_err = gbt_hw_bt_en_assert_safe(&gbt_uart_hw_ops, &gbt_rt.uart,
                                              &gbt_rt.hw_br, gbt_io_sleep_ms, NULL, 1u);
        gbt_rt.bt_en_write_armed = 0u;
        printf("GIULIA BT: probe bt_en err=%d was_high=%u pulsed=%u refused=%u sw_ctrl=%u\n",
            bt_err, gbt_rt.hw_br.bt_en_was_high, gbt_rt.hw_br.bt_en_pulsed,
            gbt_rt.hw_br.bt_en_refused_unpowered, gbt_rt.hw_br.post_bt_en_sw_ctrl);
        if (bt_err != GBT_UART_OK) goto probe_restore;

        uint32_t post_ios = gbt_io_read(NULL, GBT_SPACE_UART_SE, GBT_GENI_IOS);
        printf("GIULIA BT: probe post_bt_en ios=0x%x cts=%u rx=%u\n",
            post_ios, post_ios != 0xffffffffu ? !(post_ios & GBT_IOS_CTS_N_IN) : 0u,
            post_ios != 0xffffffffu ? !!(post_ios & GBT_IOS_RX_DATA_IN) : 0u);

        /* Step 6: Cold-start GENI FIFO UART init at 115200 bps (8N1, CTS/RFR flow control). */
        int init_err = gbt_uart_init_fifo(&gbt_uart_probe_ops, &gbt_rt.uart, 115200u, 1u);
        if (init_err != GBT_UART_OK) {
            printf("GIULIA BT: uart_init failed err=%d\n", init_err);
            goto probe_restore;
        }

        /* Step 7: Probe WCN7850 over H4 HCI/EDL (115200 bps; +3.2 Mbps if giulia_bt=2). */
        struct gbt_qca_bringup_cfg cfg;
        gbt_hci_zero(&cfg, sizeof(cfg));
        cfg.oper_baud = (opt_lvl == 2) ? 3200000u : 0u;
        cfg.cmd_timeout_us = 500000u;
        cfg.resync_attempts = 2u;
        cfg.query_board_id = 1u;
        cfg.read_bd_addr = 1u;
        cfg.wcn7850_cc_mode = 1u;
        int hci_err = gbt_qca_bringup(&gbt_hci_ops, &cfg, &gbt_rt.qca);
        int shut_err = gbt_uart_shutdown(&gbt_uart_probe_ops, &gbt_rt.uart);
        const struct gbt_qca_state *q = &gbt_rt.qca;
        printf("GIULIA BT: probe hci=%d shutdown=%d baud=%u prod=0x%x soc=0x%x rom=0x%x patch=0x%x fw=%s nvm=%s bid=0x%x(%u) synced=%u retries=%u drained=%llu tx=%llu rx=%llu irq=0x%x/0x%x\n",
            hci_err, shut_err, q->active_baud, q->ver.product_id, q->ver.soc_id,
            q->ver.rom_ver, q->ver.patch_ver,
            q->rampatch_name[0] ? q->rampatch_name : "none",
            q->nvm_name[0] ? q->nvm_name : "none",
            q->board_id, q->board_id_valid, q->stage2_synced, q->resync_retries,
            (unsigned long long)q->drained_bytes,
            (unsigned long long)gbt_rt.uart.tx_bytes,
            (unsigned long long)gbt_rt.uart.rx_bytes,
            gbt_rt.uart.last_m_irq, gbt_rt.uart.last_s_irq);
        if (q->has_build_info)
            printf("GIULIA BT: build=%s\n", q->build_info);
        if (q->has_bdaddr)
            printf("GIULIA BT: bdaddr=%02x:%02x:%02x:%02x:%02x:%02x\n",
                q->bdaddr[5], q->bdaddr[4], q->bdaddr[3],
                q->bdaddr[2], q->bdaddr[1], q->bdaddr[0]);

probe_restore:
        if (gbt_rt.uart.initialized)
            (void)gbt_uart_shutdown(&gbt_uart_probe_ops, &gbt_rt.uart);
        if (gbt_rt.hw_br.bt_en_pulsed) gbt_rt.bt_en_write_armed = 1u;
        gbt_hw_restore_all(&gbt_uart_hw_ops, &gbt_rt.hw_br, gbt_io_sleep_ms, NULL);
        gbt_rt.bt_en_write_armed = 0u;
        printf("GIULIA BT: probe cleanup restored=1 writes=%u\n", gbt_rt.write_count);
    }
out:
    __atomic_store_n(&gbt_rt.pending, 0u, __ATOMIC_RELEASE);
    thread_terminate(current_thread());
}

static int gbt_command(const char *cmd)
{
    unsigned mode = 0u;
    if (!strcmp(cmd, "bt.status")) {
        mode = 1u;
    } else if (!strcmp(cmd, "bt.probe")) {
        if (!gs_enabled() || !gbt_optin_enabled()) {
            printf("GIULIA BT: bt.probe requires giulia_debug=1 giulia_bt=1\n");
            return 1;
        }
        mode = 2u;
    } else if (!strncmp(cmd, "bt.", 3)) {
        printf("GIULIA BT: rejected=invalid-command commands=bt.status,bt.probe\n");
        return 1;
    } else {
        return 0;
    }

    unsigned expected = 0u;
    if (!__atomic_compare_exchange_n(&gbt_rt.pending, &expected, 1u, 0,
            __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        printf("GIULIA BT: request already pending\n");
        return 1;
    }
    gbt_rt.mode = mode;
    thread_t thread = THREAD_NULL;
    if (kernel_thread_start(gbt_worker, NULL, &thread) != KERN_SUCCESS) {
        __atomic_store_n(&gbt_rt.pending, 0u, __ATOMIC_RELEASE);
        printf("GIULIA BT: worker creation failed\n");
        return 1;
    }
    thread_deallocate(thread);
    printf("GIULIA BT: accepted mode=%s\n", mode == 1u ? "status" : "probe");
    return 1;
}
