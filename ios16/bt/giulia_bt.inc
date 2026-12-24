/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * WCN7850 ("bt_kiwi") QUPv3 GENI HS-UART (0x00898000) COM7 diagnostic & bring-up bridge.
 *
 * ZERO automatic MMIO/GPIO access at boot:
 *   - bt.status: strictly read-only TLMM (GPIO 16/17/18/24..27) + GCC wrap2/SE14/GPLL0/DFS
 *     + Mach-O __BT_FW presence check + conditional GENI 0x00898000 probe (write=NULL, writes=0).
 *   - bt.probe:  double opt-in (requires giulia_debug=1 AND giulia_bt>=1); works identically
 *     with or without __BT_FW embedded; enables GCC/pinmux/BT_EN, probes WCN7850 over H4
 *     HCI/EDL (115200 for giulia_bt=1; +3.2 Mbps for giulia_bt>=2), and unconditionally restores.
 *   - bt.start:  double opt-in (requires giulia_debug=1 AND giulia_bt>=2); maps optional
 *     __BT_FW GBFWPK1 pack read-only, verifies SHA-256, downloads 3.2 Mbps bulk TLV rampatch
 *     (hmtbtfw20.tlv) + NVM (hmtnv20.bin), performs Stage-2 HCI_RESET resync + version/BD_ADDR/
 *     LE buffer/features queries, arms bidirectional QCA IBS (0xFE/0xFD/0xFC), and keeps session live.
 *   - bt.info:   double opt-in (requires giulia_debug=1 AND giulia_bt>=2 and active bt.start);
 *     runs live HCI version/BD_ADDR/LE buffer/LE 5.4 feature queries with IBS wake & telemetry.
 *   - bt.scan:     double opt-in (requires giulia_debug=1 AND giulia_bt>=2 and active bt.start);
 *     runs bounded 2000 ms legacy passive BLE scan (0x200B/0x200C, zero RF TX) and reports devices.
 *   - bt.ext_scan: double opt-in (requires giulia_debug=1 AND giulia_bt>=2 and active bt.start);
 *     runs bounded 2000 ms BT 5.0/5.4 Extended Advertising passive scan (0x2041/0x2042, 1M+Coded PHY,
 *     zero RF TX) with legacy/extended scan-API mutual-exclusion reset guard.
 *   - bt.inquiry:   double opt-in (requires giulia_debug=1 AND giulia_bt>=2 and active bt.start);
 *     runs bounded Classic BR/EDR Inquiry (Write_Inquiry_Mode=2 EIR, HCI_Inquiry 0x0401 GIAC len=3)
 *     parsing 0x02/0x22/0x2F EIR reports with clean 0x01 completion or 0x0402 cancel.
 *   - bt.shim_test: double opt-in (requires giulia_debug=1 AND giulia_bt>=2 and active bt.start);
 *     runs the 9-step iOS 16 bluetoothd/BlueTool Broadcom-to-WCN7850 H4 translation shim proof
 *     (0xFC2E/FC18/FC27/FC79/FC01 synthetic + live 0x0C03/1001/1009/2003 via IBS).
 *   - bt.cdev.enable: double opt-in (requires giulia_debug=1 AND giulia_bt>=2 and active bt.start);
 *     registers exclusive root-only /dev/cu.bluetooth (cdevsw + devfs 0600) backed by giulia_bt_cdev.h
 *     and starts a bounded RX pump thread feeding WCN7850 UART bytes through QCA IBS stripping.
 *   - bt.cdev.status: read-only /dev/cu.bluetooth state, pump counters, and shim telemetry (writes=0).
 *   - bt.cdev.disable: double opt-in (requires giulia_debug=1 AND giulia_bt>=2); drains waiters,
 *     stops RX pump thread, removes /dev/cu.bluetooth, and detaches cdevsw cleanly (or on last close).
 *   - bt.stop:      double opt-in (requires giulia_debug=1 AND giulia_bt>=2); cleanly quiesces
 *     /dev/cu.bluetooth (if active), WCN7850/GENI, and restores BT_EN, GPIO 24..27 pinmux, and GCC SE6.
 *
 * All ARM64 MMIO uses strict non-writeback ldr/str inline asm for Gunyah EL2 ESR.ISV=1.
 */
/* GIULIA_BT_FW_CORE is embedded here by the profile generator. */
/* GIULIA_BT_UART_CORE is embedded here by the profile generator. */
/* GIULIA_BT_HCI_CORE is embedded here by the profile generator. */
/* GIULIA_BT_H4_SHIM_CORE is embedded here by the profile generator. */
/* GIULIA_BT_CDEV_CORE is embedded here by the profile generator. */

extern unsigned long gVirtBase;
extern const uint8_t gbt_mh_execute_header[] __asm("__mh_execute_header");
#ifndef GBT_FW_MAP_WIMG
#if defined(VM_WIMG_COPYBACK)
#define GBT_FW_MAP_WIMG VM_WIMG_COPYBACK
#elif defined(VM_WIMG_DEFAULT)
#define GBT_FW_MAP_WIMG VM_WIMG_DEFAULT
#else
#define GBT_FW_MAP_WIMG 0u
#endif
#endif

#define GBT_NVM_SCRATCH_CAP 16384u

static struct {
    vm_offset_t gcc, qup_wrap, uart_se;
    vm_offset_t gpio[7]; /* 16, 17, 18, 24, 25, 26, 27 */
    struct gbt_uart_state uart;
    struct gbt_uart_state ro_snap;
    struct gbt_qca_state qca;
    struct gbt_ibs_state ibs;
    struct gbt_hw_bringup_state hw_br;
    struct gbt_fw_view fw_view;
    struct gbt_ble_scan_result scan;
    struct gbt_bredr_inq_result inq;
#ifdef GIULIA_BT_H4_SHIM_H
    struct gbt_h4_shim shim;
#endif
    uint8_t nvm_buf[GBT_NVM_SCRATCH_CAP];
    unsigned pending, mode;
    unsigned running;
    unsigned le_scan_api_mode;
    unsigned bt_en_write_armed;
    unsigned write_count;
    unsigned used_fallback_nvm;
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
 * NEVER writable: GPIO 16 (WL_EN), GPIO 18 (SW_CTRL), QUP wrapper, TZ GPIOs {36..39,74}. */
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

/* Opt-in probe/runtime I/O table with dynamic GCC SE6 clock-rate switching (115200 <-> 3.2 Mbps). */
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

static int gbt_hci_uart_rx_poll_nb(void *ctx, uint8_t *buf, size_t cap, size_t *out_read)
{
    (void)ctx;
    int err = gbt_uart_rx_poll(&gbt_uart_probe_ops, &gbt_rt.uart, buf, cap, out_read);
    return err == GBT_UART_OK ? GBT_HCI_OK : GBT_HCI_IO;
}

static int gbt_hci_uart_rx_unget(void *ctx, uint8_t byte)
{
    (void)ctx;
    int err = gbt_uart_rx_unget(&gbt_rt.uart, byte);
    return err == GBT_UART_OK ? GBT_HCI_OK : GBT_HCI_BUFFER;
}

static const struct gbt_hci_io gbt_hci_ops = {
    NULL, gbt_hci_uart_tx, gbt_hci_uart_rx, gbt_hci_uart_drain,
    gbt_hci_uart_set_baud, gbt_io_sleep_ms,
    gbt_hci_uart_rx_poll_nb, gbt_hci_uart_rx_unget, &gbt_rt.ibs
};

static int gbt_optin_level(void)
{
    int level = 0;
    PE_parse_boot_argn("giulia_bt", &level, sizeof(level));
    return (level >= 1 && level <= 3) ? level : 0;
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

static int gbt_locate_bt_fw_segment(uint64_t *out_pa, size_t *out_bytes)
{
    return gbt_fw_find_macho_segment(
        gbt_mh_execute_header, GBT_MACHO_HDR_BYTES + GBT_MACHO_MAX_CMDS_BYTES,
        "__BT_FW", (uint64_t)gVirtBase, (uint64_t)gPhysBase, (uint64_t)gPhysSize,
        out_pa, out_bytes);
}

static void gbt_log_status(const struct gbt_uart_state *u, int probe_err, unsigned writes)
{
    uint64_t fw_pa = 0ULL;
    size_t fw_bytes = 0u;
    int fw_rc = gbt_locate_bt_fw_segment(&fw_pa, &fw_bytes);
    printf("GIULIA BT: status probe=%d giulia_bt=%d clocks_on=%u se_probed=%u hw_ready=%u running=%u ibs_en=%u fw_seg=%u fw_bytes=%lu writes=%u\n",
        probe_err, gbt_optin_level(), u->clocks_on, u->se_probed, u->hw_ready_for_fifo,
        gbt_rt.running, gbt_rt.ibs.enabled, fw_rc == GBT_FW_OK ? 1u : 0u,
        (unsigned long)fw_bytes, writes);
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

/* Shared opt-in hardware bring-up (GCC SE6 7.3728 MHz -> GPIO 24..27 -> BT_EN -> GENI 115200). */
static int gbt_hw_session_open(void)
{
    gbt_rt.write_count = 0u;
    gbt_rt.bt_en_write_armed = 0u;
    gbt_hw_bringup_zero(&gbt_rt.hw_br);

    int err = gbt_uart_probe_ro(&gbt_uart_ro_ops, &gbt_rt.uart);
    gbt_log_status(&gbt_rt.uart, err, 0u);

    int gcc_err = gbt_hw_enable_gcc_se6(&gbt_uart_hw_ops, &gbt_rt.uart,
                                        &gbt_rt.hw_br, 7372800u);
    printf("GIULIA BT: hw gcc_se6 err=%d voted=%u rcg_mod=%u dfs=%u se_clk_hz=%u\n",
        gcc_err, gbt_rt.hw_br.gcc_voted_by_us, gbt_rt.hw_br.gcc_rcg_modified,
        gbt_rt.hw_br.gcc_dfs_active, gbt_rt.hw_br.active_se_clk_hz);
    if (gcc_err != GBT_UART_OK) return gcc_err;

    int mux_err = gbt_hw_enable_uart_pinmux(&gbt_uart_hw_ops, &gbt_rt.hw_br);
    printf("GIULIA BT: hw pinmux err=%d configured=%u\n",
        mux_err, gbt_rt.hw_br.pinmux_configured);
    if (mux_err != GBT_UART_OK) return mux_err;

    err = gbt_uart_probe_ro(&gbt_uart_ro_ops, &gbt_rt.uart);
    gbt_log_status(&gbt_rt.uart, err, gbt_rt.write_count);
    if (err != GBT_UART_OK || !gbt_rt.uart.hw_ready_for_fifo || !gbt_rt.uart.uart_pins_muxed) {
        printf("GIULIA BT: hw aborted post-clock preflight err=%d hw_ready=%u mux_ok=%u\n",
            err, gbt_rt.uart.hw_ready_for_fifo, gbt_rt.uart.uart_pins_muxed);
        return err != GBT_UART_OK ? err : GBT_UART_IO;
    }

    gbt_rt.bt_en_write_armed = 1u;
    int bt_err = gbt_hw_bt_en_assert_safe(&gbt_uart_hw_ops, &gbt_rt.uart,
                                          &gbt_rt.hw_br, gbt_io_sleep_ms, NULL, 1u);
    gbt_rt.bt_en_write_armed = 0u;
    printf("GIULIA BT: hw bt_en err=%d was_high=%u pulsed=%u refused=%u sw_ctrl=%u\n",
        bt_err, gbt_rt.hw_br.bt_en_was_high, gbt_rt.hw_br.bt_en_pulsed,
        gbt_rt.hw_br.bt_en_refused_unpowered, gbt_rt.hw_br.post_bt_en_sw_ctrl);
    if (bt_err != GBT_UART_OK) return bt_err;

    uint32_t post_ios = gbt_io_read(NULL, GBT_SPACE_UART_SE, GBT_GENI_IOS);
    printf("GIULIA BT: hw post_bt_en ios=0x%x cts=%u rx=%u\n",
        post_ios, post_ios != 0xffffffffu ? !(post_ios & GBT_IOS_CTS_N_IN) : 0u,
        post_ios != 0xffffffffu ? !!(post_ios & GBT_IOS_RX_DATA_IN) : 0u);

    int init_err = gbt_uart_init_fifo(&gbt_uart_probe_ops, &gbt_rt.uart, 115200u, 1u);
    if (init_err != GBT_UART_OK) {
        printf("GIULIA BT: uart_init failed err=%d\n", init_err);
        return init_err;
    }
    return GBT_UART_OK;
}

static void gbt_hw_session_close(void)
{
    if (gbt_rt.uart.initialized)
        (void)gbt_uart_shutdown(&gbt_uart_probe_ops, &gbt_rt.uart);
    if (gbt_rt.hw_br.bt_en_pulsed) gbt_rt.bt_en_write_armed = 1u;
    gbt_hw_restore_all(&gbt_uart_hw_ops, &gbt_rt.hw_br, gbt_io_sleep_ms, NULL);
    gbt_rt.bt_en_write_armed = 0u;
}

/* Post-BID NVM resolver for bt.start: validates SHA-256, copies into BSS scratch, and
 * sets WCN7850 Tag 17 baud=3.2 Mbps with IBS=0 & deep-sleep=0 for polled H4 scans. */
static int gbt_start_resolve_nvm(void *ctx, const char *nvm_name,
    const uint8_t **out_data, size_t *out_len)
{
    (void)ctx;
    struct gbt_fw_asset nvm_asset;
    int err = gbt_fw_get(&gbt_rt.fw_view, nvm_name, GBT_FW_KIND_NVM, &nvm_asset);
    gbt_rt.used_fallback_nvm = 0u;
    if (err == GBT_FW_NOT_FOUND) {
        err = gbt_fw_get(&gbt_rt.fw_view, "hmtnv20.bin", GBT_FW_KIND_NVM, &nvm_asset);
        if (err == GBT_FW_OK) gbt_rt.used_fallback_nvm = 1u;
    }
    if (err != GBT_FW_OK || nvm_asset.bytes > sizeof(gbt_rt.nvm_buf))
        return GBT_HCI_TLV_FORMAT;

    gbt_hci_copy(gbt_rt.nvm_buf, nvm_asset.data, nvm_asset.bytes);
    struct gbt_qca_nvm_info ni;
    int perr = gbt_qca_prepare_nvm_tlv_ex(
        gbt_rt.nvm_buf, nvm_asset.bytes, (uint8_t)GBT_QCA_BAUD_3200000,
        1u, 1u, 0u, 0u, &ni);
    if (perr != GBT_HCI_OK) return perr;
    *out_data = gbt_rt.nvm_buf;
    *out_len = nvm_asset.bytes;
    return GBT_HCI_OK;
}

static const char *gbt_ble_addr_type_str(uint8_t t)
{
    switch (t) {
    case 0u:    return "pub";
    case 1u:    return "rnd";
    case 2u:    return "rpa-pub";
    case 3u:    return "rpa-rnd";
    case 0xffu: return "anon";
    default:    return "unk";
    }
}

static const char *gbt_ble_evt_type_str(uint8_t e)
{
    switch (e) {
    case 0x00u: return "ADV_IND";
    case 0x01u: return "ADV_DIR";
    case 0x02u: return "ADV_SCAN";
    case 0x03u: return "ADV_NONCONN";
    case 0x04u: return "SCAN_RSP";
    case 0x13u: return "EXT_IND";
    default:    return "ADV";
    }
}

static const char *gbt_ble_phy_str(uint8_t phy)
{
    switch (phy) {
    case 0u: return "none";
    case 1u: return "1M";
    case 2u: return "2M";
    case 3u: return "Coded";
    default: return "unk";
    }
}

static const char *gbt_ble_ext_evt_str(uint16_t evt)
{
    if (evt & (uint16_t)GBT_BLE_EXT_EVT_LEGACY_BIT) {
        switch (evt & 0x1fu) {
        case 0x13u: return "LEG_ADV_IND";
        case 0x10u: return "LEG_NONCONN";
        case 0x12u: return "LEG_SCAN";
        case 0x15u: return "LEG_DIR";
        case 0x1bu: return "LEG_SCAN_RSP";
        default:    return "LEG_ADV";
        }
    }
    switch (evt & 0x0fu) {
    case 0x00u: return "EXT_NONCONN";
    case 0x01u: return "EXT_CONN";
    case 0x02u: return "EXT_SCAN";
    case 0x04u: return "EXT_DIR";
    case 0x08u:
    case 0x0au: return "EXT_SCAN_RSP";
    default:    return "EXT_ADV";
    }
}

static const char *gbt_bredr_cod_major_str(uint32_t cod)
{
    switch ((cod >> 8) & 0x1fu) {
    case 0x01u: return "computer";
    case 0x02u: return "phone";
    case 0x03u: return "lan";
    case 0x04u: return "audio-video";
    case 0x05u: return "peripheral";
    case 0x06u: return "imaging";
    case 0x07u: return "wearable";
    case 0x08u: return "toy";
    case 0x09u: return "health";
    case 0x1fu: return "uncat";
    default:    return "misc";
    }
}

static void gbt_log_ibs_line(const char *tag)
{
    const struct gbt_ibs_state *b = &gbt_rt.ibs;
    printf("GIULIA BT: %s ibs en=%u sleep_tx=%u sleep_rx=%u rx_fe=%u rx_fd=%u rx_fc=%u tx_fd=%u tx_fc=%u wake_ret=%u wake_to=%u cmd_ret=%u bad=0x%x(%u)\n",
        tag, b->enabled, b->peer_tx_asleep, b->peer_rx_asleep,
        b->rx_sleep_ind, b->rx_wake_ind, b->rx_wake_ack,
        b->tx_wake_ind, b->tx_wake_ack, b->wake_retries,
        b->wake_timeouts, b->cmd_wake_retries,
        (unsigned)b->last_unexpected, (unsigned)b->has_unexpected);
}

static void gbt_log_le_features(uint64_t mask)
{
    printf("GIULIA BT: le_feat mask=0x%016llx le_2m=%u le_coded=%u ext_adv=%u per_adv=%u csa2=%u cis=%u bis=%u\n",
        (unsigned long long)mask,
        (unsigned)((mask >> 8) & 1ULL),
        (unsigned)((mask >> 11) & 1ULL),
        (unsigned)((mask >> 12) & 1ULL),
        (unsigned)((mask >> 13) & 1ULL),
        (unsigned)((mask >> 14) & 1ULL),
        (unsigned)((mask >> 28) & 1ULL),
        (unsigned)((mask >> 30) & 1ULL));
}

static void gbt_log_qca_summary(const char *tag, int hci_err, int shut_err, uint64_t boot_ms)
{
    const struct gbt_qca_state *q = &gbt_rt.qca;
    printf("GIULIA BT: %s hci=%d shutdown=%d boot_ms=%llu baud=%u prod=0x%x soc=0x%x rom=0x%x patch=0x%x fw=%s nvm=%s(fb=%u) bid=0x%x(%u) p_chk=%u/%u n_chk=%u/%u synced=%u retries=%u drained=%llu rx_lost=%u tx=%llu rx=%llu irq=0x%x/0x%x\n",
        tag, hci_err, shut_err, (unsigned long long)boot_ms, q->active_baud,
        q->ver.product_id, q->ver.soc_id, q->ver.rom_ver, q->ver.patch_ver,
        q->rampatch_name[0] ? q->rampatch_name : "none",
        q->nvm_name[0] ? q->nvm_name : "none", gbt_rt.used_fallback_nvm,
        q->board_id, q->board_id_valid,
        q->patch_dl.chunks_sent, q->patch_dl.acks_verified,
        q->nvm_dl.chunks_sent, q->nvm_dl.acks_verified,
        q->stage2_synced, q->resync_retries,
        (unsigned long long)q->drained_bytes, gbt_rt.uart.rx_overflows,
        (unsigned long long)gbt_rt.uart.tx_bytes,
        (unsigned long long)gbt_rt.uart.rx_bytes,
        gbt_rt.uart.last_m_irq, gbt_rt.uart.last_s_irq);
    if (q->has_local_ver || q->has_le_buf_size) {
        printf("GIULIA BT: info hci_ver=0x%x hci_sub=0x%x lmp_ver=0x%x lmp_sub=0x%x mfg=0x%x le_pkt=%u/%u\n",
            q->local_ver.hci_ver, q->local_ver.hci_subver,
            q->local_ver.lmp_ver, q->local_ver.lmp_subver, q->local_ver.manufacturer,
            q->le_buf_size.acl_pkt_len, q->le_buf_size.total_acl_pkts);
    }
    if (q->has_le_features)
        gbt_log_le_features(q->le_local_features);
    if (q->has_build_info)
        printf("GIULIA BT: build=%s\n", q->build_info);
    if (q->has_bdaddr)
        printf("GIULIA BT: bdaddr=%02x:%02x:%02x:%02x:%02x:%02x\n",
            q->bdaddr[5], q->bdaddr[4], q->bdaddr[3],
            q->bdaddr[2], q->bdaddr[1], q->bdaddr[0]);
}

static __attribute__((noinline)) void gbt_run_shim_test(void)
{
#ifdef GIULIA_BT_H4_SHIM_H
    struct gbt_h4_shim_selftest_res res;
    int err = gbt_h4_shim_run_ios16_selftest(&gbt_rt.shim, &gbt_hci_ops, 500000u, &res);
    if (gbt_rt.shim.stats.resets_forwarded > 0u)
        gbt_rt.le_scan_api_mode = (unsigned)GBT_LE_SCAN_API_NONE;
    printf("GIULIA BT: shim_test err=%d steps=%u/%u fail_step=%u vendor_syn=%u fwd_cmd=%u fwd_rst=%u evt=%u ibs_strip=%u bd_rw=%u hci_ver=0x%x lmp_sub=0x%x mfg=0x%x bdaddr=%02x:%02x:%02x:%02x:%02x:%02x\n",
        err, res.steps_passed, res.steps_total, res.failed_step,
        gbt_rt.shim.stats.vendor_intercepted, gbt_rt.shim.stats.cmd_forwarded,
        gbt_rt.shim.stats.resets_forwarded, gbt_rt.shim.stats.evt_forwarded,
        gbt_rt.shim.stats.ibs_bytes_stripped, gbt_rt.shim.stats.bdaddr_rewritten,
        (unsigned)res.local_ver.hci_ver, (unsigned)res.local_ver.lmp_subver,
        (unsigned)res.local_ver.manufacturer,
        res.bdaddr[5], res.bdaddr[4], res.bdaddr[3],
        res.bdaddr[2], res.bdaddr[1], res.bdaddr[0]);
    if (res.has_le_features)
        gbt_log_le_features(res.le_local_features);
    gbt_log_ibs_line("shim_test");
#else
    printf("GIULIA BT: shim_test not_embedded=1 (embed GIULIA_BT_H4_SHIM_CORE in scripts/ios16_terminal.py)\n");
#endif
}

#ifdef GIULIA_BT_CDEV_H
#include <sys/param.h>
#include <sys/fcntl.h>
#include <sys/vnode.h>
#include <sys/select.h>
#include <sys/ioctl.h>
#include <sys/termios.h>

/* Exclusive /dev/cu.bluetooth XNU cdevsw bridge (sleeping mutex; never spinlock).
 * Lock order: gbt_cdev_mtx protects gbt_cdev_rt, gbt_cdev_xnu, gbt_rt.uart, and
 * gbt_rt.ibs while cdev is active. Never hold gbt_cdev_mtx across uiomove(),
 * devfs_make_node(), devfs_remove(), cdevsw_add(), cdevsw_remove(), wakeup(),
 * selwakeup(), selthreadclear(), or printf(). */
static LCK_GRP_DECLARE(gbt_cdev_grp, "giulia_bt_cdev");
static LCK_MTX_DECLARE(gbt_cdev_mtx, &gbt_cdev_grp);
static struct selinfo  gbt_cdev_sel;
static struct gbt_cdev gbt_cdev_rt;
static struct {
    void    *node;
    int      major;
    unsigned registered;
    unsigned remove_pending;
    unsigned pump_running;
    unsigned pump_stop;
    uint32_t pump_polls;
    uint32_t pump_rx_bytes;
    uint32_t pump_errors;
} gbt_cdev_xnu = { .major = -1 };

static int gbt_cdev_xnu_errno(int rc)
{
    if (rc == GBT_CDEV_OK)        return 0;
    if (rc == GBT_CDEV_EINVAL)    return EINVAL;
    if (rc == GBT_CDEV_EBUSY)     return EBUSY;
    if (rc == GBT_CDEV_EAGAIN)    return EAGAIN;
    if (rc == GBT_CDEV_EBADF)     return EBADF;
    if (rc == GBT_CDEV_ENODEV)    return ENODEV;
    if (rc == GBT_CDEV_ETIMEDOUT) return ETIMEDOUT;
    if (rc == GBT_CDEV_EPROTO)    return EPROTO;
    if (rc == GBT_CDEV_ENOSPC)    return ENOSPC;
    if (rc == GBT_CDEV_ENOTTY)    return ENOTTY;
    return EIO;
}

static uint32_t gbt_cdev_u64_to_u32_clamp(uint64_t v)
{
    return v > 0xffffffffULL ? 0xffffffffu : (uint32_t)v;
}

static unsigned gbt_cdev_is_active(void)
{
    unsigned active;
    lck_mtx_lock(&gbt_cdev_mtx);
    active = (gbt_cdev_xnu.registered || gbt_cdev_xnu.pump_running ||
              gbt_cdev_xnu.remove_pending) ? 1u : 0u;
    lck_mtx_unlock(&gbt_cdev_mtx);
    return active;
}

static int gbt_cdev_xnu_open(dev_t dev, int flags, int devtype, struct proc *p);
static int gbt_cdev_xnu_close(dev_t dev, int flags, int devtype, struct proc *p);
static int gbt_cdev_xnu_read(dev_t dev, struct uio *io, int ioflag);
static int gbt_cdev_xnu_write(dev_t dev, struct uio *io, int ioflag);
static int gbt_cdev_xnu_ioctl(dev_t dev, u_long cmd, caddr_t data, int flags, struct proc *p);
static int gbt_cdev_xnu_select(dev_t dev, int which, void *wql, struct proc *p);

static const struct cdevsw gbt_cdev_sw = {
    .d_open = gbt_cdev_xnu_open,
    .d_close = gbt_cdev_xnu_close,
    .d_read = gbt_cdev_xnu_read,
    .d_write = gbt_cdev_xnu_write,
    .d_ioctl = gbt_cdev_xnu_ioctl,
    .d_stop = eno_stop,
    .d_reset = eno_reset,
    .d_select = gbt_cdev_xnu_select,
    .d_mmap = eno_mmap,
    .d_strategy = eno_strat,
    .d_reserved_1 = eno_getc,
    .d_reserved_2 = eno_putc,
    .d_type = 0,
};

static int gbt_cdev_xnu_open(dev_t dev, int flags, int devtype, struct proc *p)
{
    (void)dev; (void)devtype; (void)p;
    if (!gs_enabled() || gbt_optin_level() < 2 ||
        kauth_cred_getuid(kauth_cred_get()) != 0)
        return EPERM;

    uint32_t gflags = (uint32_t)GBT_CDEV_O_RDONLY;
    if ((flags & (FREAD | FWRITE)) == (FREAD | FWRITE))
        gflags = (uint32_t)GBT_CDEV_O_RDWR;
    else if (flags & FWRITE)
        gflags = (uint32_t)GBT_CDEV_O_WRONLY;
    if (flags & O_NONBLOCK)
        gflags |= (uint32_t)GBT_CDEV_O_NONBLOCK;

    lck_mtx_lock(&gbt_cdev_mtx);
    int rc;
    if (!gbt_cdev_xnu.registered || gbt_cdev_xnu.remove_pending)
        rc = GBT_CDEV_ENODEV;
    else
        rc = gbt_cdev_open(&gbt_cdev_rt, gflags);
    lck_mtx_unlock(&gbt_cdev_mtx);
    return gbt_cdev_xnu_errno(rc);
}

static int gbt_cdev_xnu_close(dev_t dev, int flags, int devtype, struct proc *p)
{
    (void)dev; (void)flags; (void)devtype; (void)p;
    int rm_major = -1;

    lck_mtx_lock(&gbt_cdev_mtx);
    int rc = gbt_cdev_close(&gbt_cdev_rt);
    if (gbt_cdev_xnu.remove_pending && gbt_cdev_xnu.major >= 0) {
        rm_major = gbt_cdev_xnu.major;
        gbt_cdev_xnu.major = -1;
        gbt_cdev_xnu.registered = 0u;
    }
    lck_mtx_unlock(&gbt_cdev_mtx);

    wakeup(&gbt_cdev_rt.shim.ring_tail);
    selwakeup(&gbt_cdev_sel);
    if (rm_major >= 0) {
        selthreadclear(&gbt_cdev_sel);
        (void)cdevsw_remove(rm_major, &gbt_cdev_sw);
        lck_mtx_lock(&gbt_cdev_mtx);
        gbt_cdev_xnu.remove_pending = 0u;
        lck_mtx_unlock(&gbt_cdev_mtx);
    }
    return gbt_cdev_xnu_errno(rc);
}

static int gbt_cdev_xnu_read(dev_t dev, struct uio *io, int ioflag)
{
    (void)dev;
    user_ssize_t resid = uio_resid(io);
    if (resid <= 0) return 0;

    uint8_t kbuf[GBT_CDEV_MAX_WRITE_CHUNK];
    size_t want = (resid < (user_ssize_t)sizeof(kbuf)) ? (size_t)resid : sizeof(kbuf);
    size_t got = 0u;
    int rc = GBT_CDEV_OK;

    lck_mtx_lock(&gbt_cdev_mtx);
    for (;;) {
        rc = gbt_cdev_read(&gbt_cdev_rt, kbuf, want, &got);
        if (rc != GBT_CDEV_EAGAIN) break;
        if ((ioflag & IO_NDELAY) || gbt_cdev_rt.nonblock) break;
        int werr = msleep(&gbt_cdev_rt.shim.ring_tail, &gbt_cdev_mtx,
                          PZERO | PCATCH, "gbt_rx", NULL);
        if (werr != 0) {
            lck_mtx_unlock(&gbt_cdev_mtx);
            return werr;
        }
    }
    lck_mtx_unlock(&gbt_cdev_mtx);

    if (rc != GBT_CDEV_OK) return gbt_cdev_xnu_errno(rc);
    if (got == 0u) return 0;
    return uiomove((caddr_t)kbuf, (int)got, io);
}

static int gbt_cdev_xnu_write(dev_t dev, struct uio *io, int ioflag)
{
    (void)dev; (void)ioflag;
    user_ssize_t resid = uio_resid(io);
    if (resid <= 0) return 0;

    uint8_t kbuf[GBT_CDEV_MAX_WRITE_CHUNK];
    size_t chunk = (resid < (user_ssize_t)sizeof(kbuf)) ? (size_t)resid : sizeof(kbuf);
    int uerr = uiomove((caddr_t)kbuf, (int)chunk, io);
    if (uerr != 0) return uerr;

    size_t written = 0u;
    lck_mtx_lock(&gbt_cdev_mtx);
    uint32_t before_wake = gbt_cdev_rt.stats.rx_wakeups;
    uint32_t before_err = gbt_cdev_rt.sticky_err;
    int rc = gbt_cdev_write(&gbt_cdev_rt, &gbt_hci_ops, kbuf, chunk, &written);
    uint32_t wake_delta = gbt_cdev_rt.stats.rx_wakeups - before_wake;
    unsigned err_raised = (!before_err && gbt_cdev_rt.sticky_err) ? 1u : 0u;
    lck_mtx_unlock(&gbt_cdev_mtx);

    if (wake_delta > 0u || err_raised) {
        wakeup(&gbt_cdev_rt.shim.ring_tail);
        selwakeup(&gbt_cdev_sel);
    }
    return gbt_cdev_xnu_errno(rc);
}

static int gbt_cdev_xnu_ioctl(dev_t dev, u_long cmd, caddr_t data, int flags, struct proc *p)
{
    (void)dev; (void)flags; (void)p;
    int rc = GBT_CDEV_OK;

    lck_mtx_lock(&gbt_cdev_mtx);
    if (cmd == TIOCGETA) {
        if (!data) {
            rc = GBT_CDEV_EINVAL;
        } else {
            struct gbt_cdev_termios gt;
            rc = gbt_cdev_ioctl(&gbt_cdev_rt, (uint32_t)GBT_CDEV_IOC_TIOCGETA, &gt);
            if (rc == GBT_CDEV_OK) {
                struct termios *t = (struct termios *)data;
                gbt_hci_zero(t, sizeof(*t));
                t->c_iflag = (tcflag_t)gt.c_iflag;
                t->c_oflag = (tcflag_t)gt.c_oflag;
                t->c_cflag = (tcflag_t)gt.c_cflag;
                t->c_lflag = (tcflag_t)gt.c_lflag;
                for (unsigned i = 0u; i < (unsigned)NCCS && i < (unsigned)GBT_CDEV_CC_LEN; i++)
                    t->c_cc[i] = (cc_t)gt.c_cc[i];
                t->c_ispeed = (speed_t)gt.c_ispeed;
                t->c_ospeed = (speed_t)gt.c_ospeed;
            }
        }
    } else if (cmd == TIOCSETA || cmd == TIOCSETAW || cmd == TIOCSETAF) {
        if (!data) {
            rc = GBT_CDEV_EINVAL;
        } else {
            const struct termios *t = (const struct termios *)data;
            struct gbt_cdev_termios gt;
            gbt_hci_zero(&gt, sizeof(gt));
            gt.c_iflag = gbt_cdev_u64_to_u32_clamp((uint64_t)t->c_iflag);
            gt.c_oflag = gbt_cdev_u64_to_u32_clamp((uint64_t)t->c_oflag);
            gt.c_cflag = gbt_cdev_u64_to_u32_clamp((uint64_t)t->c_cflag);
            gt.c_lflag = gbt_cdev_u64_to_u32_clamp((uint64_t)t->c_lflag);
            for (unsigned i = 0u; i < (unsigned)NCCS && i < (unsigned)GBT_CDEV_CC_LEN; i++)
                gt.c_cc[i] = (uint8_t)t->c_cc[i];
            gt.c_ispeed = gbt_cdev_u64_to_u32_clamp((uint64_t)t->c_ispeed);
            gt.c_ospeed = gbt_cdev_u64_to_u32_clamp((uint64_t)t->c_ospeed);
            uint32_t gcmd = (cmd == TIOCSETA)  ? (uint32_t)GBT_CDEV_IOC_TIOCSETA :
                            (cmd == TIOCSETAW) ? (uint32_t)GBT_CDEV_IOC_TIOCSETAW :
                                                 (uint32_t)GBT_CDEV_IOC_TIOCSETAF;
            rc = gbt_cdev_ioctl(&gbt_cdev_rt, gcmd, &gt);
        }
    } else if (cmd == TIOCFLUSH) {
        int farg = data ? *(const int *)data : 0;
        uint32_t dir = 0u;
        if (farg & FREAD)  dir |= (uint32_t)GBT_CDEV_FREAD;
        if (farg & FWRITE) dir |= (uint32_t)GBT_CDEV_FWRITE;
        rc = gbt_cdev_ioctl(&gbt_cdev_rt, (uint32_t)GBT_CDEV_IOC_TIOCFLUSH, &dir);
    } else if (cmd == FIONREAD) {
        if (!data) {
            rc = GBT_CDEV_EINVAL;
        } else {
            uint32_t avail = 0u;
            rc = gbt_cdev_ioctl(&gbt_cdev_rt, (uint32_t)GBT_CDEV_IOC_FIONREAD, &avail);
            if (rc == GBT_CDEV_OK)
                *(int *)data = (int)avail;
        }
    } else if (cmd == FIONBIO) {
        if (!data)
            rc = GBT_CDEV_EINVAL;
        else if (gbt_cdev_rt.state == (uint32_t)GBT_CDEV_CLOSED)
            rc = GBT_CDEV_EBADF;
        else
            gbt_cdev_rt.nonblock = (*(const int *)data) ? 1u : 0u;
    } else if (cmd == TIOCEXCL) {
        /* Already strictly single-opener exclusive. */
        rc = (gbt_cdev_rt.state == (uint32_t)GBT_CDEV_CLOSED) ? GBT_CDEV_EBADF : GBT_CDEV_OK;
    } else {
        rc = GBT_CDEV_ENOTTY;
    }
    lck_mtx_unlock(&gbt_cdev_mtx);

    return gbt_cdev_xnu_errno(rc);
}

static int gbt_cdev_xnu_select(dev_t dev, int which, void *wql, struct proc *p)
{
    (void)dev;
    int ready = 0;

    lck_mtx_lock(&gbt_cdev_mtx);
    uint32_t mask = gbt_cdev_poll_mask(&gbt_cdev_rt);
    if (which == FREAD) {
        if (mask & (uint32_t)(GBT_CDEV_POLLIN | GBT_CDEV_POLLERR | GBT_CDEV_POLLHUP))
            ready = 1;
        else
            selrecord(p, &gbt_cdev_sel, wql);
    } else if (which == FWRITE) {
        if (mask & (uint32_t)(GBT_CDEV_POLLOUT | GBT_CDEV_POLLERR | GBT_CDEV_POLLHUP))
            ready = 1;
        else
            selrecord(p, &gbt_cdev_sel, wql);
    } else if (mask & (uint32_t)(GBT_CDEV_POLLERR | GBT_CDEV_POLLHUP)) {
        ready = 1;
    } else {
        selrecord(p, &gbt_cdev_sel, wql);
    }
    lck_mtx_unlock(&gbt_cdev_mtx);
    return ready;
}

static void gbt_cdev_pump_thread(void *unused, wait_result_t wait)
{
    (void)unused; (void)wait;
    uint8_t buf[128];

    while (!__atomic_load_n(&gbt_cdev_xnu.pump_stop, __ATOMIC_ACQUIRE)) {
        unsigned stopped = 0u;
        for (unsigned burst = 0u; burst < 16u; burst++) {
            size_t got = 0u;
            uint32_t wake_delta = 0u;
            unsigned err_raised = 0u;

            lck_mtx_lock(&gbt_cdev_mtx);
            if (!gbt_rt.running || !gbt_rt.uart.initialized || !gbt_cdev_rt.link_ready) {
                stopped = 1u;
                lck_mtx_unlock(&gbt_cdev_mtx);
                break;
            }
            int perr = gbt_uart_rx_poll(&gbt_uart_probe_ops, &gbt_rt.uart,
                                        buf, sizeof(buf), &got);
            gbt_cdev_xnu.pump_polls++;
            if (perr != GBT_UART_OK)
                gbt_cdev_xnu.pump_errors++;
            if (got > 0u) {
                uint32_t before_wake = gbt_cdev_rt.stats.rx_wakeups;
                uint32_t before_err = gbt_cdev_rt.sticky_err;
                gbt_cdev_xnu.pump_rx_bytes += (uint32_t)got;
                (void)gbt_cdev_rx_feed(&gbt_cdev_rt, &gbt_hci_ops, buf, got);
                wake_delta = gbt_cdev_rt.stats.rx_wakeups - before_wake;
                err_raised = (!before_err && gbt_cdev_rt.sticky_err) ? 1u : 0u;
            }
            lck_mtx_unlock(&gbt_cdev_mtx);

            if (wake_delta > 0u || err_raised) {
                wakeup(&gbt_cdev_rt.shim.ring_tail);
                selwakeup(&gbt_cdev_sel);
            }
            if (got < sizeof(buf)) break;
        }
        if (stopped) break;
        if (!__atomic_load_n(&gbt_cdev_xnu.pump_stop, __ATOMIC_ACQUIRE)) {
            uint64_t deadline;
            clock_interval_to_deadline(2u, NSEC_PER_MSEC, &deadline);
            assert_wait_deadline((event_t)&gbt_cdev_xnu.pump_stop, THREAD_UNINT, deadline);
            thread_block(THREAD_CONTINUE_NULL);
        }
    }

    __atomic_store_n(&gbt_cdev_xnu.pump_running, 0u, __ATOMIC_RELEASE);
    thread_terminate(current_thread());
}

static void gbt_cdev_log_status(void)
{
    struct gbt_cdev_stats st;
    int major;
    unsigned reg, rem, pump, state, link_ready, nonblock;
    uint32_t polls, rx_b, errs, rx_avail;

    lck_mtx_lock(&gbt_cdev_mtx);
    gbt_cdev_get_stats(&gbt_cdev_rt, &st);
    major = gbt_cdev_xnu.major;
    reg = gbt_cdev_xnu.registered;
    rem = gbt_cdev_xnu.remove_pending;
    pump = gbt_cdev_xnu.pump_running;
    polls = gbt_cdev_xnu.pump_polls;
    rx_b = gbt_cdev_xnu.pump_rx_bytes;
    errs = gbt_cdev_xnu.pump_errors;
    state = gbt_cdev_rt.state;
    link_ready = gbt_cdev_rt.link_ready;
    nonblock = gbt_cdev_rt.nonblock;
    rx_avail = gbt_h4_shim_rx_available(&gbt_cdev_rt.shim);
    lck_mtx_unlock(&gbt_cdev_mtx);

    printf("GIULIA BT: cdev_status path=/dev/cu.bluetooth reg=%u major=%d rem_pend=%u state=%u link=%u nb=%u pump=%u baud=%u rx_avail=%u opens=%u closes=%u ebusy=%u tx=%u rx=%u wake=%u flush=%u io_err=%u ovf=%u tx_rst=%u termios=%u\n",
        reg, major, rem, state, link_ready, nonblock, pump, st.hw_baud_locked,
        rx_avail, st.opens, st.closes, st.ebusy_rejects, st.tx_bytes, st.rx_bytes,
        st.rx_wakeups, st.flushes, st.io_errors, st.rx_ring_overflows,
        st.tx_partial_resets, st.termios_sets);
    printf("GIULIA BT: cdev_pump polls=%u uart_rx=%u errs=%u vendor_syn=%u fwd_cmd=%u fwd_rst=%u evt=%u ibs_strip=%u bd_rw=%u\n",
        polls, rx_b, errs, st.shim.vendor_intercepted, st.shim.cmd_forwarded,
        st.shim.resets_forwarded, st.shim.evt_forwarded,
        st.shim.ibs_bytes_stripped, st.shim.bdaddr_rewritten);
}

static void gbt_cdev_enable_cmd(void)
{
    if (!gbt_rt.running || !gbt_rt.uart.initialized) {
        printf("GIULIA BT: cdev_enable rejected not_running=1 (run bt.start first)\n");
        return;
    }

    lck_mtx_lock(&gbt_cdev_mtx);
    if (gbt_cdev_xnu.registered || gbt_cdev_xnu.remove_pending ||
        __atomic_load_n(&gbt_cdev_xnu.pump_running, __ATOMIC_ACQUIRE)) {
        unsigned reg = gbt_cdev_xnu.registered;
        unsigned rem = gbt_cdev_xnu.remove_pending;
        unsigned pr = gbt_cdev_xnu.pump_running;
        lck_mtx_unlock(&gbt_cdev_mtx);
        printf("GIULIA BT: cdev_enable rejected already_active=1 reg=%u rem_pend=%u pump=%u\n",
            reg, rem, pr);
        return;
    }
    gbt_cdev_init(&gbt_cdev_rt, 1u, 1u);
    gbt_cdev_set_link_ready(&gbt_cdev_rt, 1u);
    __atomic_store_n(&gbt_cdev_xnu.pump_stop, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&gbt_cdev_xnu.pump_running, 1u, __ATOMIC_RELEASE);
    gbt_cdev_xnu.pump_polls = 0u;
    gbt_cdev_xnu.pump_rx_bytes = 0u;
    gbt_cdev_xnu.pump_errors = 0u;
    lck_mtx_unlock(&gbt_cdev_mtx);

    int major = cdevsw_add(-1, &gbt_cdev_sw);
    if (major < 0) {
        lck_mtx_lock(&gbt_cdev_mtx);
        __atomic_store_n(&gbt_cdev_xnu.pump_running, 0u, __ATOMIC_RELEASE);
        gbt_cdev_set_link_ready(&gbt_cdev_rt, 0u);
        lck_mtx_unlock(&gbt_cdev_mtx);
        printf("GIULIA BT: cdev_enable failed stage=cdevsw_add\n");
        return;
    }

    thread_t pump = THREAD_NULL;
    if (kernel_thread_start(gbt_cdev_pump_thread, NULL, &pump) != KERN_SUCCESS) {
        lck_mtx_lock(&gbt_cdev_mtx);
        __atomic_store_n(&gbt_cdev_xnu.pump_running, 0u, __ATOMIC_RELEASE);
        gbt_cdev_set_link_ready(&gbt_cdev_rt, 0u);
        lck_mtx_unlock(&gbt_cdev_mtx);
        (void)cdevsw_remove(major, &gbt_cdev_sw);
        printf("GIULIA BT: cdev_enable failed stage=pump_thread\n");
        return;
    }
    thread_deallocate(pump);

    void *node = devfs_make_node(makedev(major, 0), DEVFS_CHAR,
                                 UID_ROOT, GID_WHEEL, 0600, "cu.bluetooth");
    if (!node) {
        lck_mtx_lock(&gbt_cdev_mtx);
        gbt_cdev_set_link_ready(&gbt_cdev_rt, 0u);
        __atomic_store_n(&gbt_cdev_xnu.pump_stop, 1u, __ATOMIC_RELEASE);
        lck_mtx_unlock(&gbt_cdev_mtx);
        thread_wakeup((event_t)&gbt_cdev_xnu.pump_stop);
        unsigned waited_ms = 0u;
        while (__atomic_load_n(&gbt_cdev_xnu.pump_running, __ATOMIC_ACQUIRE) && waited_ms < 500u) {
            gbt_io_sleep_ms(NULL, 5u);
            waited_ms += 5u;
        }
        (void)cdevsw_remove(major, &gbt_cdev_sw);
        printf("GIULIA BT: cdev_enable failed stage=devfs_make_node\n");
        return;
    }

    lck_mtx_lock(&gbt_cdev_mtx);
    gbt_cdev_xnu.major = major;
    gbt_cdev_xnu.node = node;
    gbt_cdev_xnu.registered = 1u;
    lck_mtx_unlock(&gbt_cdev_mtx);

    printf("GIULIA BT: cdev enabled path=/dev/cu.bluetooth major=%d mode=0600 baud=%u\n",
        major, (unsigned)GBT_CDEV_HW_BAUD);
}

static void gbt_cdev_teardown(const char *tag)
{
    void *node = NULL;
    int rm_major = -1;
    unsigned had_state = 0u;

    lck_mtx_lock(&gbt_cdev_mtx);
    unsigned had_reg = gbt_cdev_xnu.registered;
    unsigned had_pump = __atomic_load_n(&gbt_cdev_xnu.pump_running, __ATOMIC_ACQUIRE);
    had_state = gbt_cdev_rt.state;
    if (!had_reg && !had_pump && !gbt_cdev_xnu.remove_pending) {
        lck_mtx_unlock(&gbt_cdev_mtx);
        printf("GIULIA BT: %s already_disabled=1\n", tag);
        return;
    }
    gbt_cdev_set_link_ready(&gbt_cdev_rt, 0u);
    if (gbt_cdev_rt.state == (uint32_t)GBT_CDEV_OPEN)
        (void)gbt_cdev_begin_drain(&gbt_cdev_rt);
    __atomic_store_n(&gbt_cdev_xnu.pump_stop, 1u, __ATOMIC_RELEASE);
    node = gbt_cdev_xnu.node;
    gbt_cdev_xnu.node = NULL;
    if (gbt_cdev_rt.state == (uint32_t)GBT_CDEV_CLOSED && gbt_cdev_xnu.major >= 0) {
        rm_major = gbt_cdev_xnu.major;
        gbt_cdev_xnu.major = -1;
        gbt_cdev_xnu.registered = 0u;
        gbt_cdev_xnu.remove_pending = 1u;
    } else if (gbt_cdev_xnu.major >= 0) {
        gbt_cdev_xnu.remove_pending = 1u;
        gbt_cdev_xnu.registered = 0u;
    }
    lck_mtx_unlock(&gbt_cdev_mtx);

    thread_wakeup((event_t)&gbt_cdev_xnu.pump_stop);
    wakeup(&gbt_cdev_rt.shim.ring_tail);
    selwakeup(&gbt_cdev_sel);

    if (node)
        devfs_remove(node);

    unsigned waited_ms = 0u;
    while (__atomic_load_n(&gbt_cdev_xnu.pump_running, __ATOMIC_ACQUIRE) && waited_ms < 500u) {
        gbt_io_sleep_ms(NULL, 5u);
        waited_ms += 5u;
    }

    if (rm_major >= 0) {
        selthreadclear(&gbt_cdev_sel);
        (void)cdevsw_remove(rm_major, &gbt_cdev_sw);
        lck_mtx_lock(&gbt_cdev_mtx);
        gbt_cdev_xnu.remove_pending = 0u;
        lck_mtx_unlock(&gbt_cdev_mtx);
    }

    unsigned still_pump = __atomic_load_n(&gbt_cdev_xnu.pump_running, __ATOMIC_ACQUIRE);
    printf("GIULIA BT: %s ok removed=%u deferred=%u pump_stopped=%u waited_ms=%u prev_state=%u\n",
        tag, rm_major >= 0 ? 1u : 0u, (rm_major < 0 && had_state != 0u) ? 1u : 0u,
        still_pump ? 0u : 1u, waited_ms, had_state);
}
#else
static unsigned gbt_cdev_is_active(void) { return 0u; }
static void gbt_cdev_log_status(void)
{
    printf("GIULIA BT: cdev_status not_embedded=1 (embed GIULIA_BT_CDEV_CORE in scripts/ios16_terminal.py)\n");
}
static void gbt_cdev_enable_cmd(void)
{
    printf("GIULIA BT: cdev_enable not_embedded=1 (embed GIULIA_BT_CDEV_CORE in scripts/ios16_terminal.py)\n");
}
static void gbt_cdev_teardown(const char *tag)
{
    (void)tag;
}
#endif

static void gbt_worker(void *unused, wait_result_t wait)
{
    (void)unused; (void)wait;
    if (gbt_rt.mode == 10u) {
        gbt_cdev_enable_cmd();
        goto out;
    } else if (gbt_rt.mode == 11u) {
        gbt_cdev_teardown("cdev_disable");
        goto out;
    } else if (gbt_rt.mode == 12u) {
        gbt_cdev_log_status();
        goto out;
    }
    if (!gbt_map_ro_windows()) {
        printf("GIULIA BT: register map failed\n");
        goto out;
    }

    if (gbt_rt.mode == 1u) {
        /* 100% read-only status using separate snapshot (safe even while bt.start is active). */
        int err = gbt_uart_probe_ro(&gbt_uart_ro_ops, &gbt_rt.ro_snap);
        gbt_log_status(&gbt_rt.ro_snap, err, 0u);
    } else if (gbt_rt.mode == 2u) {
        if (gbt_rt.running) {
            printf("GIULIA BT: probe rejected session_active=1 (run bt.stop first)\n");
            goto out;
        }
        int opt_lvl = gbt_optin_level();
        uint64_t t0 = gbt_io_now_us(NULL);
        gbt_rt.used_fallback_nvm = 0u;
        gbt_ibs_reset(&gbt_rt.ibs, 0u);
        if (gbt_hw_session_open() != GBT_UART_OK) goto probe_restore;

        struct gbt_qca_bringup_cfg cfg;
        gbt_hci_zero(&cfg, sizeof(cfg));
        cfg.oper_baud = (opt_lvl >= 2) ? 3200000u : 0u;
        cfg.cmd_timeout_us = 500000u;
        cfg.resync_attempts = 2u;
        cfg.query_board_id = 1u;
        cfg.read_bd_addr = 1u;
        cfg.read_local_ver = 1u;
        cfg.read_le_buf_size = 1u;
        cfg.wcn7850_cc_mode = 1u;
        int hci_err = gbt_qca_bringup(&gbt_hci_ops, &cfg, &gbt_rt.qca);
        int shut_err = gbt_uart_shutdown(&gbt_uart_probe_ops, &gbt_rt.uart);
        uint64_t boot_ms = (gbt_io_now_us(NULL) - t0) / 1000ULL;
        gbt_log_qca_summary("probe", hci_err, shut_err, boot_ms);

probe_restore:
        gbt_hw_session_close();
        printf("GIULIA BT: probe cleanup restored=1 writes=%u\n", gbt_rt.write_count);
    } else if (gbt_rt.mode == 3u) {
        if (gbt_rt.running) {
            printf("GIULIA BT: start rejected already_running=1\n");
            goto out;
        }
        uint64_t t0 = gbt_io_now_us(NULL);
        uint64_t fw_pa = 0ULL;
        size_t fw_bytes = 0u;
        int seg_err = gbt_locate_bt_fw_segment(&fw_pa, &fw_bytes);
        if (seg_err != GBT_FW_OK) {
            printf("GIULIA BT: start aborted fw_seg_err=%d (embed __BT_FW pack first; writes=0)\n", seg_err);
            goto out;
        }
        vm_offset_t fw_va = ml_io_map_unmappable((vm_offset_t)fw_pa, (vm_size_t)fw_bytes, GBT_FW_MAP_WIMG);
        if (!fw_va) {
            printf("GIULIA BT: start aborted fw_map_failed pa=0x%llx bytes=%lu writes=0\n",
                (unsigned long long)fw_pa, (unsigned long)fw_bytes);
            goto out;
        }
        int open_err = gbt_fw_open(&gbt_rt.fw_view, (const void *)fw_va, fw_bytes, NULL);
        if (open_err != GBT_FW_OK) {
            ml_io_unmap(fw_va, (vm_size_t)fw_bytes);
            printf("GIULIA BT: start aborted fw_pack_invalid err=%d bytes=%lu writes=0\n",
                open_err, (unsigned long)fw_bytes);
            goto out;
        }
        struct gbt_fw_asset patch_asset;
        struct gbt_fw_asset base_nvm;
        unsigned fb_check = 0u;
        int sel_err = gbt_fw_select_wcn7850(&gbt_rt.fw_view, "hmtbtfw20.tlv", "hmtnv20.bin",
                                            &patch_asset, &base_nvm, &fb_check);
        if (sel_err != GBT_FW_OK) {
            ml_io_unmap(fw_va, (vm_size_t)fw_bytes);
            printf("GIULIA BT: start aborted fw_assets_missing err=%d writes=0\n", sel_err);
            goto out;
        }
        printf("GIULIA BT: firmware pack mapped read-only and digest verified bytes=%lu assets=%u patch=%lu nvm=%lu\n",
            (unsigned long)fw_bytes, gbt_rt.fw_view.asset_count,
            (unsigned long)patch_asset.bytes, (unsigned long)base_nvm.bytes);

        int hw_err = gbt_hw_session_open();
        if (hw_err != GBT_UART_OK) {
            ml_io_unmap(fw_va, (vm_size_t)fw_bytes);
            gbt_hw_session_close();
            printf("GIULIA BT: start failed hw_err=%d restored=1 writes=%u\n", hw_err, gbt_rt.write_count);
            goto out;
        }

        gbt_ibs_reset(&gbt_rt.ibs, 0u);
        struct gbt_qca_bringup_cfg cfg;
        gbt_hci_zero(&cfg, sizeof(cfg));
        cfg.oper_baud = 3200000u;
        cfg.cmd_timeout_us = 1000000u;
        cfg.bulk_timeout_us = 2000000u;
        cfg.resync_attempts = 3u;
        cfg.disable_soc_log = 1u;
        cfg.query_board_id = 1u;
        cfg.read_bd_addr = 1u;
        cfg.read_local_ver = 1u;
        cfg.read_le_buf_size = 1u;
        cfg.read_le_features = 1u;
        cfg.enable_ibs_after_resync = 1u;
        cfg.wcn7850_cc_mode = 1u;
        cfg.rampatch = patch_asset.data;
        cfg.rampatch_len = patch_asset.bytes;
        cfg.resolve_nvm = gbt_start_resolve_nvm;
        cfg.resolve_ctx = NULL;

        int hci_err = gbt_qca_bringup(&gbt_hci_ops, &cfg, &gbt_rt.qca);
        /* Immediately release transient __BT_FW io_submap mapping (0 bytes retained). */
        gbt_rt.fw_view.valid = 0u;
        gbt_rt.fw_view.data = NULL;
        ml_io_unmap(fw_va, (vm_size_t)fw_bytes);
        uint64_t boot_ms = (gbt_io_now_us(NULL) - t0) / 1000ULL;

        if (hci_err == GBT_HCI_OK) {
            gbt_rt.running = 1u;
            gbt_rt.ibs.enabled = 1u;
            gbt_rt.le_scan_api_mode = (unsigned)GBT_LE_SCAN_API_NONE;
            gbt_log_qca_summary("start", hci_err, 0, boot_ms);
            gbt_log_ibs_line("start");
        } else {
            gbt_ibs_reset(&gbt_rt.ibs, 0u);
            gbt_rt.le_scan_api_mode = (unsigned)GBT_LE_SCAN_API_NONE;
            gbt_log_qca_summary("start_fail", hci_err, 0, boot_ms);
            gbt_hw_session_close();
            printf("GIULIA BT: start cleanup restored=1 writes=%u\n", gbt_rt.write_count);
        }
    } else if (gbt_rt.mode == 4u) {
        if (gbt_cdev_is_active()) {
            printf("GIULIA BT: scan rejected cdev_active=1 (run bt.cdev.disable first)\n");
            goto out;
        }
        if (!gbt_rt.running || !gbt_rt.uart.initialized) {
            printf("GIULIA BT: scan rejected not_running=1 (run bt.start first)\n");
            goto out;
        }
        int serr = gbt_hci_ble_passive_scan_ex(&gbt_hci_ops, 2000u, 500000u,
                                               gbt_io_now_us, NULL,
                                               &gbt_rt.le_scan_api_mode, &gbt_rt.scan);
        printf("GIULIA BT: scan err=%d hci_st=0x%02x reset=%u ms=%u reports=%u unique=%u invalid=%u en=%u dis=%u rx_lost=%u\n",
            serr, (unsigned)gbt_rt.scan.last_hci_status,
            (unsigned)gbt_rt.scan.scan_api_reset_done, gbt_rt.scan.elapsed_ms,
            gbt_rt.scan.total_reports, gbt_rt.scan.unique_count,
            gbt_rt.scan.invalid_events, gbt_rt.scan.scan_enable_ok,
            gbt_rt.scan.scan_disable_ok, gbt_rt.uart.rx_overflows);
        gbt_log_ibs_line("scan");
        for (unsigned i = 0u; i < gbt_rt.scan.unique_count; i++) {
            const struct gbt_ble_adv_dev *d = &gbt_rt.scan.devs[i];
            printf("GIULIA BT: adv[%u] addr=%02x:%02x:%02x:%02x:%02x:%02x addr_type=%s(%u) evt=%s(0x%02x) rssi=%ddBm flags=0x%02x(%u) mfg=0x%04x(%u) seen=%u name=%s\n",
                i, d->addr[5], d->addr[4], d->addr[3], d->addr[2], d->addr[1], d->addr[0],
                gbt_ble_addr_type_str(d->addr_type), (unsigned)d->addr_type,
                gbt_ble_evt_type_str(d->event_type), (unsigned)d->event_type,
                (int)d->last_rssi, (unsigned)d->ad_flags, (unsigned)d->has_flags,
                (unsigned)d->mfg_company_id, (unsigned)d->has_mfg,
                d->seen_count, d->has_name ? d->name : "-");
        }
    } else if (gbt_rt.mode == 5u) {
        if (!gbt_rt.running) {
            printf("GIULIA BT: stop already_stopped=1 writes=0\n");
            goto out;
        }
        if (gbt_cdev_is_active())
            gbt_cdev_teardown("cdev_stop");
        int rst_err = gbt_hci_reset(&gbt_hci_ops, 500000u, 16u);
        gbt_log_ibs_line("stop");
        gbt_rt.ibs.enabled = 0u;
        gbt_rt.le_scan_api_mode = (unsigned)GBT_LE_SCAN_API_NONE;
        int shut_err = gbt_uart_shutdown(&gbt_uart_probe_ops, &gbt_rt.uart);
        gbt_hw_session_close();
        gbt_rt.running = 0u;
        printf("GIULIA BT: stop ok reset=%d shutdown=%d restored=1 rx_lost=%u writes=%u\n",
            rst_err, shut_err, gbt_rt.uart.rx_overflows, gbt_rt.write_count);
    } else if (gbt_rt.mode == 6u) {
        if (gbt_cdev_is_active()) {
            printf("GIULIA BT: info rejected cdev_active=1 (run bt.cdev.disable first)\n");
            goto out;
        }
        if (!gbt_rt.running || !gbt_rt.uart.initialized) {
            printf("GIULIA BT: info rejected not_running=1 (run bt.start first)\n");
            goto out;
        }
        struct gbt_hci_local_ver lv;
        struct gbt_hci_le_buf_size lb;
        uint8_t bd[6];
        uint64_t lf = 0ULL;
        gbt_hci_zero(&lv, sizeof(lv));
        gbt_hci_zero(&lb, sizeof(lb));
        gbt_hci_zero(bd, sizeof(bd));
        int e_ver = gbt_hci_read_local_version(&gbt_hci_ops, &lv, 500000u);
        int e_bd = gbt_hci_read_bd_addr(&gbt_hci_ops, bd, 500000u);
        int e_buf = gbt_hci_le_read_buffer_size(&gbt_hci_ops, &lb, 500000u);
        int e_feat = gbt_hci_le_read_local_features(&gbt_hci_ops, &lf, 500000u);
        int first_err = e_ver ? e_ver : (e_bd ? e_bd : (e_buf ? e_buf : e_feat));
        printf("GIULIA BT: info_live err=%d ver_err=%d bd_err=%d buf_err=%d feat_err=%d hci_ver=0x%x lmp_ver=0x%x lmp_sub=0x%x mfg=0x%x le_pkt=%u/%u bdaddr=%02x:%02x:%02x:%02x:%02x:%02x\n",
            first_err, e_ver, e_bd, e_buf, e_feat,
            (unsigned)lv.hci_ver, (unsigned)lv.lmp_ver, (unsigned)lv.lmp_subver,
            (unsigned)lv.manufacturer, (unsigned)lb.acl_pkt_len, (unsigned)lb.total_acl_pkts,
            bd[5], bd[4], bd[3], bd[2], bd[1], bd[0]);
        if (e_feat == GBT_HCI_OK)
            gbt_log_le_features(lf);
        gbt_log_ibs_line("info");
    } else if (gbt_rt.mode == 7u) {
        if (gbt_cdev_is_active()) {
            printf("GIULIA BT: ext_scan rejected cdev_active=1 (run bt.cdev.disable first)\n");
            goto out;
        }
        if (!gbt_rt.running || !gbt_rt.uart.initialized) {
            printf("GIULIA BT: ext_scan rejected not_running=1 (run bt.start first)\n");
            goto out;
        }
        uint8_t want_phys = (uint8_t)GBT_BLE_PHY_1M_BIT;
        if (gbt_rt.qca.has_le_features && (gbt_rt.qca.le_local_features & (1ULL << 11)))
            want_phys |= (uint8_t)GBT_BLE_PHY_CODED_BIT;
        int serr = gbt_hci_ble_ext_passive_scan(&gbt_hci_ops, want_phys, 2000u, 500000u,
                                                gbt_io_now_us, NULL,
                                                &gbt_rt.le_scan_api_mode, &gbt_rt.scan);
        printf("GIULIA BT: ext_scan err=%d hci_st=0x%02x phys=0x%x reset=%u ms=%u reports=%u ext_pdu=%u leg_pdu=%u unique=%u invalid=%u en=%u dis=%u rx_lost=%u\n",
            serr, (unsigned)gbt_rt.scan.last_hci_status, (unsigned)gbt_rt.scan.used_phys,
            (unsigned)gbt_rt.scan.scan_api_reset_done, gbt_rt.scan.elapsed_ms,
            gbt_rt.scan.total_reports, gbt_rt.scan.ext_pdu_reports,
            gbt_rt.scan.legacy_pdu_reports, gbt_rt.scan.unique_count,
            gbt_rt.scan.invalid_events, gbt_rt.scan.scan_enable_ok,
            gbt_rt.scan.scan_disable_ok, gbt_rt.uart.rx_overflows);
        gbt_log_ibs_line("ext_scan");
        for (unsigned i = 0u; i < gbt_rt.scan.unique_count; i++) {
            const struct gbt_ble_adv_dev *d = &gbt_rt.scan.devs[i];
            printf("GIULIA BT: ext_adv[%u] addr=%02x:%02x:%02x:%02x:%02x:%02x addr_type=%s(%u) evt=%s(0x%04x) phy=%s/%s sid=0x%02x txp=%d(%u) rssi=%ddBm flags=0x%02x(%u) mfg=0x%04x(%u) seen=%u name=%s\n",
                i, d->addr[5], d->addr[4], d->addr[3], d->addr[2], d->addr[1], d->addr[0],
                gbt_ble_addr_type_str(d->addr_type), (unsigned)d->addr_type,
                gbt_ble_ext_evt_str(d->ext_event_type), (unsigned)d->ext_event_type,
                gbt_ble_phy_str(d->primary_phy), gbt_ble_phy_str(d->secondary_phy),
                (unsigned)d->adv_sid, (int)d->tx_power, (unsigned)d->has_tx_power,
                (int)d->last_rssi, (unsigned)d->ad_flags, (unsigned)d->has_flags,
                (unsigned)d->mfg_company_id, (unsigned)d->has_mfg,
                d->seen_count, d->has_name ? d->name : "-");
        }
    } else if (gbt_rt.mode == 8u) {
        if (gbt_cdev_is_active()) {
            printf("GIULIA BT: inquiry rejected cdev_active=1 (run bt.cdev.disable first)\n");
            goto out;
        }
        if (!gbt_rt.running || !gbt_rt.uart.initialized) {
            printf("GIULIA BT: inquiry rejected not_running=1 (run bt.start first)\n");
            goto out;
        }
        int ierr = gbt_hci_bredr_inquiry(&gbt_hci_ops, 3u, 0u, 500000u,
                                         gbt_io_now_us, NULL, &gbt_rt.inq);
        printf("GIULIA BT: inquiry err=%d hci_st=0x%02x mode=%u len=%u ms=%u complete=%u(0x%02x) canceled=%u reports=%u std=%u rssi=%u eir=%u unique=%u invalid=%u rx_lost=%u\n",
            ierr, (unsigned)gbt_rt.inq.last_hci_status, (unsigned)gbt_rt.inq.inquiry_mode,
            (unsigned)gbt_rt.inq.inquiry_length, gbt_rt.inq.elapsed_ms,
            gbt_rt.inq.inquiry_complete, (unsigned)gbt_rt.inq.complete_status,
            gbt_rt.inq.inquiry_canceled, gbt_rt.inq.total_reports,
            gbt_rt.inq.std_reports, gbt_rt.inq.rssi_reports, gbt_rt.inq.eir_reports,
            gbt_rt.inq.unique_count, gbt_rt.inq.invalid_events, gbt_rt.uart.rx_overflows);
        gbt_log_ibs_line("inquiry");
        for (unsigned i = 0u; i < gbt_rt.inq.unique_count; i++) {
            const struct gbt_bredr_inq_dev *d = &gbt_rt.inq.devs[i];
            printf("GIULIA BT: inq[%u] addr=%02x:%02x:%02x:%02x:%02x:%02x cod=0x%06x(%s) pscan=%u clk=0x%04x rssi=%d(%u) txp=%d(%u) mfg=0x%04x(%u) eir=%u seen=%u name=%s\n",
                i, d->addr[5], d->addr[4], d->addr[3], d->addr[2], d->addr[1], d->addr[0],
                d->cod, gbt_bredr_cod_major_str(d->cod), (unsigned)d->pscan_rep_mode,
                (unsigned)d->clock_offset, (int)d->last_rssi, (unsigned)d->has_rssi,
                (int)d->tx_power, (unsigned)d->has_tx_power,
                (unsigned)d->mfg_company_id, (unsigned)d->has_mfg,
                (unsigned)d->has_eir, d->seen_count, d->has_name ? d->name : "-");
        }
    } else if (gbt_rt.mode == 9u) {
        if (gbt_cdev_is_active()) {
            printf("GIULIA BT: shim_test rejected cdev_active=1 (run bt.cdev.disable first)\n");
            goto out;
        }
        if (!gbt_rt.running || !gbt_rt.uart.initialized) {
            printf("GIULIA BT: shim_test rejected not_running=1 (run bt.start first)\n");
            goto out;
        }
        gbt_run_shim_test();
    }
out:
    __atomic_store_n(&gbt_rt.pending, 0u, __ATOMIC_RELEASE);
    thread_terminate(current_thread());
}

static int gbt_command(const char *cmd)
{
    unsigned mode = 0u;
    const char *mode_name = "status";
    if (!strcmp(cmd, "bt.status")) {
        mode = 1u;
        mode_name = "status";
    } else if (!strcmp(cmd, "bt.probe")) {
        if (!gs_enabled() || gbt_optin_level() < 1) {
            printf("GIULIA BT: bt.probe requires giulia_debug=1 giulia_bt=1\n");
            return 1;
        }
        mode = 2u;
        mode_name = "probe";
    } else if (!strcmp(cmd, "bt.start")) {
        if (!gs_enabled() || gbt_optin_level() < 2) {
            printf("GIULIA BT: bt.start requires giulia_debug=1 giulia_bt=2\n");
            return 1;
        }
        mode = 3u;
        mode_name = "start";
    } else if (!strcmp(cmd, "bt.scan")) {
        if (!gs_enabled() || gbt_optin_level() < 2) {
            printf("GIULIA BT: bt.scan requires giulia_debug=1 giulia_bt=2\n");
            return 1;
        }
        mode = 4u;
        mode_name = "scan";
    } else if (!strcmp(cmd, "bt.info")) {
        if (!gs_enabled() || gbt_optin_level() < 2) {
            printf("GIULIA BT: bt.info requires giulia_debug=1 giulia_bt=2\n");
            return 1;
        }
        mode = 6u;
        mode_name = "info";
    } else if (!strcmp(cmd, "bt.ext_scan")) {
        if (!gs_enabled() || gbt_optin_level() < 2) {
            printf("GIULIA BT: bt.ext_scan requires giulia_debug=1 giulia_bt=2\n");
            return 1;
        }
        mode = 7u;
        mode_name = "ext_scan";
    } else if (!strcmp(cmd, "bt.inquiry")) {
        if (!gs_enabled() || gbt_optin_level() < 2) {
            printf("GIULIA BT: bt.inquiry requires giulia_debug=1 giulia_bt=2\n");
            return 1;
        }
        mode = 8u;
        mode_name = "inquiry";
    } else if (!strcmp(cmd, "bt.shim_test")) {
        if (!gs_enabled() || gbt_optin_level() < 2) {
            printf("GIULIA BT: bt.shim_test requires giulia_debug=1 giulia_bt=2\n");
            return 1;
        }
        mode = 9u;
        mode_name = "shim_test";
    } else if (!strcmp(cmd, "bt.cdev.enable")) {
        if (!gs_enabled() || gbt_optin_level() < 2) {
            printf("GIULIA BT: bt.cdev.enable requires giulia_debug=1 giulia_bt=2\n");
            return 1;
        }
        mode = 10u;
        mode_name = "cdev.enable";
    } else if (!strcmp(cmd, "bt.cdev.disable")) {
        if (!gs_enabled() || gbt_optin_level() < 2) {
            printf("GIULIA BT: bt.cdev.disable requires giulia_debug=1 giulia_bt=2\n");
            return 1;
        }
        mode = 11u;
        mode_name = "cdev.disable";
    } else if (!strcmp(cmd, "bt.cdev.status")) {
        mode = 12u;
        mode_name = "cdev.status";
    } else if (!strcmp(cmd, "bt.stop")) {
        if (!gs_enabled() || gbt_optin_level() < 2) {
            printf("GIULIA BT: bt.stop requires giulia_debug=1 giulia_bt=2\n");
            return 1;
        }
        mode = 5u;
        mode_name = "stop";
    } else if (!strncmp(cmd, "bt.", 3)) {
        printf("GIULIA BT: rejected=invalid-command commands=bt.status,bt.probe,bt.start,bt.info,bt.scan,bt.ext_scan,bt.inquiry,bt.shim_test,bt.cdev.enable,bt.cdev.status,bt.cdev.disable,bt.stop\n");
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
    printf("GIULIA BT: accepted mode=%s\n", mode_name);
    return 1;
}
