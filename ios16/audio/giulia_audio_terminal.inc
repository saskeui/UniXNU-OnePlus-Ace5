/* Audio evidence queries, read-only QUPv3 I2C4 (0x0099c000) SIA9177 status
 * probe (audio.status/audio.map: writes=0), and opt-in live dual SIA9177
 * chip-ID prober (audio.amp.probe: requires giulia_debug=1 giulia_audio_probe=1).
 * Zero boot-time MMIO, zero automatic writes, no DSP load or resource takeover.
 */
#ifndef GIULIA_AUDIO_SIA9177_H
#include "giulia_audio_sia9177.h"
#endif

#if defined(ARM64_BOARD_CONFIG_SWEET)
static struct {
    vm_offset_t gcc;
    vm_offset_t i2c4;
    vm_offset_t pin_sda;
    vm_offset_t pin_scl;
    vm_offset_t pin_rst_l;
    vm_offset_t pin_rst_r;
    vm_offset_t pin_rst_wcd;
} gaudio_i2c4_mmio;

static uint32_t gaudio_mmio_read32(vm_offset_t base, uint32_t offset)
{
    vm_offset_t addr = base + (vm_offset_t)offset;
#if defined(__aarch64__)
    uint32_t v;
    /* Non-writeback ldr for Gunyah EL2 ESR.ISV=1 MMIO traps. */
    __asm__ volatile("ldr %w0, [%1]" : "=r"(v) : "r"(addr) : "memory");
    __asm__ volatile("dmb oshld" ::: "memory");
    return v;
#else
    uint32_t v = *(volatile uint32_t *)addr;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    return v;
#endif
}

static void gaudio_mmio_write32(vm_offset_t base, uint32_t offset, uint32_t v)
{
    vm_offset_t addr = base + (vm_offset_t)offset;
#if defined(__aarch64__)
    /* Non-writeback str for Gunyah EL2 ESR.ISV=1 MMIO traps. */
    __asm__ volatile("str %w0, [%1]" : : "r"(v), "r"(addr) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
#else
    *(volatile uint32_t *)addr = v;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

static vm_offset_t gaudio_tlmm_pin_base(unsigned gpio)
{
    vm_offset_t *slot = NULL;
    if (gpio == GSIA9177_GPIO_SDA) {
        slot = &gaudio_i2c4_mmio.pin_sda;
    } else if (gpio == GSIA9177_GPIO_SCL) {
        slot = &gaudio_i2c4_mmio.pin_scl;
    } else if (gpio == GSIA9177_GPIO_RST_LEFT) {
        slot = &gaudio_i2c4_mmio.pin_rst_l;
    } else if (gpio == GSIA9177_GPIO_RST_RIGHT) {
        slot = &gaudio_i2c4_mmio.pin_rst_r;
    } else if (gpio == GSIA9177_GPIO_WCD939X_RST) {
        slot = &gaudio_i2c4_mmio.pin_rst_wcd;
    } else {
        return 0;
    }
    if (!*slot) {
        *slot = ml_io_map((vm_offset_t)(GSIA9177_TLMM_PHYS +
                          (uint64_t)gpio * GSIA9177_TLMM_STRIDE),
                          GSIA9177_TLMM_STRIDE);
    }
    return *slot;
}

static int gaudio_i2c4_read32(void *cookie, unsigned space, uint32_t offset, uint32_t *value)
{
    (void)cookie;
    if (!value || (offset & 3u) != 0u) {
        return GSIA9177_EINVAL;
    }
    if (space == GSIA9177_SPACE_GCC) {
        if (offset >= GSIA9177_GCC_SIZE) {
            return GSIA9177_EINVAL;
        }
        if (!gaudio_i2c4_mmio.gcc) {
            gaudio_i2c4_mmio.gcc = ml_io_map((vm_offset_t)GSIA9177_GCC_PHYS, GSIA9177_GCC_SIZE);
        }
        if (!gaudio_i2c4_mmio.gcc) {
            return GSIA9177_EIO;
        }
        *value = gaudio_mmio_read32(gaudio_i2c4_mmio.gcc, offset);
        return GSIA9177_OK;
    }
    if (space == GSIA9177_SPACE_I2C4) {
        if (offset >= GSIA9177_I2C4_SIZE) {
            return GSIA9177_EINVAL;
        }
        if (!gaudio_i2c4_mmio.i2c4) {
            gaudio_i2c4_mmio.i2c4 = ml_io_map((vm_offset_t)GSIA9177_I2C4_PHYS, GSIA9177_I2C4_SIZE);
        }
        if (!gaudio_i2c4_mmio.i2c4) {
            return GSIA9177_EIO;
        }
        *value = gaudio_mmio_read32(gaudio_i2c4_mmio.i2c4, offset);
        return GSIA9177_OK;
    }
    if (space == GSIA9177_SPACE_TLMM) {
        unsigned gpio = offset / GSIA9177_TLMM_STRIDE;
        uint32_t pin_off = offset % GSIA9177_TLMM_STRIDE;
        if (pin_off != GSIA9177_TLMM_CFG_OFF && pin_off != GSIA9177_TLMM_IO_OFF) {
            return GSIA9177_EINVAL;
        }
        vm_offset_t base = gaudio_tlmm_pin_base(gpio);
        if (!base) {
            return GSIA9177_EIO;
        }
        *value = gaudio_mmio_read32(base, pin_off);
        return GSIA9177_OK;
    }
    return GSIA9177_EINVAL;
}

static void gaudio_print_sia9177_probe(void)
{
    static const struct gsia9177_mmio_io io = { NULL, gaudio_i2c4_read32 };
    struct gsia9177_geni_report rep;
    char detail[512];
    (void)gsia9177_probe_geni_i2c(&io, &rep);
    printf("GIULIA AUDIO: sia9177_i2c4 stage=%u clocks_ok=%u s_ahb=%u core=%u s7=%u proto=%u i2c=%u bus_idle=%u ios=0x%x fifo=%u tx_d=%u rx_d=%u rst_l=%u rst_r=%u wcd_rst=%u writes=0\n",
        (unsigned)rep.stage, (unsigned)rep.clocks_ok, (unsigned)rep.s_ahb_on,
        (unsigned)rep.core_on, (unsigned)rep.s7_on, (unsigned)rep.proto,
        (unsigned)rep.proto_is_i2c, (unsigned)rep.bus_idle, (unsigned)rep.geni_ios,
        (unsigned)rep.fifo_enabled, (unsigned)rep.tx_fifo_depth, (unsigned)rep.rx_fifo_depth,
        (unsigned)rep.pin_rst_left.in_level, (unsigned)rep.pin_rst_right.in_level,
        (unsigned)rep.pin_rst_wcd.in_level);
    if (gsia9177_format_pinmux_clk_status(&rep, detail, sizeof(detail)) > 0u) {
        printf("%s\n", detail);
    }
}

/* Whitelisted MMIO writer used ONLY by double-opt-in audio.amp.probe.
 * Never writable from audio.status / audio.map (which use read-only io table).
 */
static int gaudio_i2c4_write32(void *cookie, unsigned space, uint32_t offset, uint32_t value)
{
    (void)cookie;
    if ((offset & 3u) != 0u) {
        return GSIA9177_EINVAL;
    }
    if (space == GSIA9177_SPACE_GCC) {
        if (offset != GSIA9177_GCC_APCS_VOTE1 &&
            offset != GSIA9177_GCC_I2C_S7_CMD_RCGR &&
            offset != GSIA9177_GCC_I2C_S7_CFG_RCGR) {
            return GSIA9177_EINVAL;
        }
        if (!gaudio_i2c4_mmio.gcc) {
            gaudio_i2c4_mmio.gcc = ml_io_map((vm_offset_t)GSIA9177_GCC_PHYS, GSIA9177_GCC_SIZE);
        }
        if (!gaudio_i2c4_mmio.gcc) {
            return GSIA9177_EIO;
        }
        gaudio_mmio_write32(gaudio_i2c4_mmio.gcc, offset, value);
        return GSIA9177_OK;
    }
    if (space == GSIA9177_SPACE_I2C4) {
        if (offset >= GSIA9177_I2C4_SIZE) {
            return GSIA9177_EINVAL;
        }
        if (!gaudio_i2c4_mmio.i2c4) {
            gaudio_i2c4_mmio.i2c4 = ml_io_map((vm_offset_t)GSIA9177_I2C4_PHYS, GSIA9177_I2C4_SIZE);
        }
        if (!gaudio_i2c4_mmio.i2c4) {
            return GSIA9177_EIO;
        }
        gaudio_mmio_write32(gaudio_i2c4_mmio.i2c4, offset, value);
        return GSIA9177_OK;
    }
    if (space == GSIA9177_SPACE_TLMM) {
        unsigned gpio = offset / GSIA9177_TLMM_STRIDE;
        uint32_t pin_off = offset % GSIA9177_TLMM_STRIDE;
        if (gpio != GSIA9177_GPIO_SDA && gpio != GSIA9177_GPIO_SCL &&
            gpio != GSIA9177_GPIO_RST_LEFT && gpio != GSIA9177_GPIO_RST_RIGHT) {
            return GSIA9177_EINVAL;
        }
        if (pin_off != GSIA9177_TLMM_CFG_OFF && pin_off != GSIA9177_TLMM_IO_OFF) {
            return GSIA9177_EINVAL;
        }
        vm_offset_t base = gaudio_tlmm_pin_base(gpio);
        if (!base) {
            return GSIA9177_EIO;
        }
        gaudio_mmio_write32(base, pin_off, value);
        return GSIA9177_OK;
    }
    return GSIA9177_EINVAL;
}

static int gaudio_i2c4_delay_us(void *cookie, uint32_t us)
{
    (void)cookie;
    if (us > GSIA9177_LIVE_MAX_TIMEOUT_US) {
        us = GSIA9177_LIVE_MAX_TIMEOUT_US;
    }
    delay((int)us);
    return GSIA9177_OK;
}

static int gaudio_amp_probe_opted_in(void)
{
    int debug_en = 0;
    int probe_en = 0;
    PE_parse_boot_argn("giulia_debug", &debug_en, sizeof(debug_en));
    PE_parse_boot_argn("giulia_audio_probe", &probe_en, sizeof(probe_en));
    return debug_en == 1 && probe_en == 1;
}

static void gaudio_run_amp_probe(void)
{
    static const struct gsia9177_live_io live_io = {
        NULL, gaudio_i2c4_read32, gaudio_i2c4_write32, gaudio_i2c4_delay_us
    };
    struct gsia9177_live_probe_cfg cfg;
    struct gsia9177_live_probe_result res;
    char line[512];

    if (!gaudio_amp_probe_opted_in()) {
        printf("GIULIA AUDIO: amp.probe disabled; requires giulia_debug=1 giulia_audio_probe=1 writes=0\n");
        return;
    }
    gsia9177_live_default_cfg(&cfg);
    cfg.use_400khz = 0u; /* conservative 100 kHz I2C Hub timing */
    cfg.allow_reset_release = 1u; /* zero GPIO 173/178 writes if already 0; reversible release if 1 */
    cfg.restore_state = 1u;
    (void)gsia9177_live_probe_amps(&live_io, &cfg, &res);
    if (gsia9177_format_live_probe(&res, line, sizeof(line)) > 0u) {
        printf("%s\n", line);
    }
    printf("GIULIA AUDIO: amp.probe_detail clk_voted(s_ahb=%u,core=%u,s7=%u,rcg=%u) s7_cbcr=0x%x->0x%x vote1=0x%x->0x%x pinmux_chg=%u rst_rel_mask=0x%x l_reg=0x%x l_en=0x%x r_reg=0x%x r_en=0x%x\n",
        (unsigned)res.clk_voted_s_ahb, (unsigned)res.clk_voted_core,
        (unsigned)res.clk_voted_s7, (unsigned)res.clk_cfg_changed,
        (unsigned)res.s7_cbcr_before, (unsigned)res.s7_cbcr_after,
        (unsigned)res.vote1_before, (unsigned)res.vote1_after,
        (unsigned)res.pinmux_changed, (unsigned)res.rst_released_mask,
        (unsigned)res.ch[0].int_reg, (unsigned)res.ch[0].int_en,
        (unsigned)res.ch[1].int_reg, (unsigned)res.ch[1].int_en);
}
#else
static void gaudio_print_sia9177_probe(void)
{
    printf("GIULIA AUDIO: sia9177_i2c4 bus=0x%x addrs=0x%x,0x%x rst_gpios=%u,%u wcd_rst=%u probe=offline writes=0\n",
        (unsigned)GSIA9177_I2C4_PHYS, (unsigned)GSIA9177_ADDR_LEFT,
        (unsigned)GSIA9177_ADDR_RIGHT, (unsigned)GSIA9177_GPIO_RST_LEFT,
        (unsigned)GSIA9177_GPIO_RST_RIGHT, (unsigned)GSIA9177_GPIO_WCD939X_RST);
}

static void gaudio_run_amp_probe(void)
{
    printf("GIULIA AUDIO: amp.probe disabled; requires giulia_debug=1 giulia_audio_probe=1 (offline) writes=0\n");
}
#endif

static int gaudio_command(const char *cmd)
{
    if (cmd && giulia_audio_runtime_command(cmd)) {
        return 1;
    }
    if (cmd && (!strcmp(cmd, "audio.adsp.status") || !strcmp(cmd, "audio.adsp.start") ||
                !strcmp(cmd, "audio.adsp.stop") || !strcmp(cmd, "audio.adsp.spf") ||
                !strcmp(cmd, "audio.adsp.tone") || !strcmp(cmd, "audio.adsp.chime") ||
                !strcmp(cmd, "audio.adsp.bridge") || !strcmp(cmd, "audio.adsp.bridge_stop") ||
                !strcmp(cmd, "audio.adsp.sensors"))) {
        printf("GIULIA AUDIO ADSP: command=%s compiled=0 stage=not-compiled writes=0\n", cmd);
        return 1;
    }
    if (cmd && !strcmp(cmd, "audio.amp.probe")) {
        gaudio_run_amp_probe();
        return 1;
    }
    if (!cmd || (strcmp(cmd, "audio.status") && strcmp(cmd, "audio.map"))) {
        return 0;
    }
    printf("GIULIA AUDIO: stage=board-mapping-only hardware_ready=0 playback=0 recording=0\n");
    gaudio_print_sia9177_probe();
    if (!strcmp(cmd, "audio.status")) {
        return 1;
    }
    printf("GIULIA AUDIO: dts=%s source=%s\n", GAMAP_DTS_SHA256, GAMAP_SOURCE_COMMIT);
    for (unsigned i = 0; i < GAMAP_REGIONS; i++) {
        const struct gamap_region *r = &gamap_regions[i];
        printf("GIULIA AUDIO: resource=%s pa=%#llx bytes=%#llx kind=%s android_enabled=%u\n",
            r->name, (unsigned long long)r->physical, (unsigned long long)r->bytes,
            r->kind == GAMAP_MMIO ? "mmio" : "reserved-dsp-ram", r->enabled);
    }
    for (unsigned i = 0; i < sizeof(gamap_irqs) / sizeof(gamap_irqs[0]); i++) {
        printf("GIULIA AUDIO: irq=%s spi=%u intid=%u\n",
            gamap_irqs[i].name, gamap_irqs[i].spi, gamap_irqs[i].intid);
    }
    for (unsigned i = 0; i < sizeof(gamap_devices) / sizeof(gamap_devices[0]); i++) {
        const struct gamap_bus_device *d = &gamap_devices[i];
        if (d->has_reset_gpio) {
            printf("GIULIA AUDIO: device=%s bus=%s bus_address=%#llx reset_gpio=%u\n",
                d->name, d->bus, (unsigned long long)d->address, d->reset_gpio);
        } else {
            printf("GIULIA AUDIO: device=%s bus=%s bus_address=%#llx reset_gpio=unspecified\n",
                d->name, d->bus, (unsigned long long)d->address);
        }
    }
    printf("GIULIA AUDIO: glink_pid=%u ipcc_client=%u signal=%u gpr_domain=%u channel=%s spf=%u packet=%u prm=%u\n",
        GAMAP_GLINK_PID, GAMAP_IPCC_CLIENT, GAMAP_IPCC_SIGNAL, GAMAP_GPR_DOMAIN,
        GAMAP_GPR_CHANNEL, GAMAP_SPF_SERVICE, GAMAP_PACKET_SERVICE, GAMAP_PRM_SERVICE);
    printf("GIULIA AUDIO: android_iova=%#llx bytes=%#llx xnu_dma_owned=0\n",
        GAMAP_IOVA_BASE, GAMAP_IOVA_BYTES);
    for (unsigned i = 0; i < sizeof(gamap_sids) / sizeof(gamap_sids[0]); i++) {
        printf("GIULIA AUDIO: audio_sid=%#x mask=%#x\n", gamap_sids[i].id, gamap_sids[i].mask);
    }
    printf("GIULIA AUDIO: speakers=SIA9177-left+right interface=secondary-MI2S codec=WCD939x wsa884x=disabled\n");
    const struct gsia9177_channel_info *left = gsia9177_channel_desc(0u);
    printf("GIULIA AUDIO: sia9177_profile id_reg=0x%x valid_ids=0x5880,0x5890-0x5891,0x58a0-0x58a1 status_reg=0x%x dump_regs=%u default_mohm=%u i2c4_s7_cbcr=0x%x\n",
        (unsigned)GSIA9177_REG_CHIP_ID, (unsigned)GSIA9177_REG_INT_STAT,
        (unsigned)GSIA9177_DUMP_REG_COUNT, (unsigned)(left ? left->default_mohm : 0u),
        (unsigned)GSIA9177_GCC_I2C_S7_CBCR);
    return 1;
}
