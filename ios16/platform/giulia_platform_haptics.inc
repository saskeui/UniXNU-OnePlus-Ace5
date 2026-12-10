/* PM8550B SPMI v7 HV-Haptics diagnostic bridge.
 * haptics.status performs a strictly read-only SPMI observer probe.
 * haptics.buzz <ms> [vmax_mv] requires giulia_debug=1 and giulia_haptics=1.
 */
/* GIULIA_HAPTICS_CORE is embedded here by the profile generator. */
static struct {
    vm_offset_t core, owner, observer, writer_cfg, writer_ptn;
    unsigned mapped_cfg_apid, mapped_ptn_apid;
    struct ghap_state state;
    unsigned pending, mode, req_ms, req_vmax_mv;
} ghap_rt = { .mapped_cfg_apid = 1024u, .mapped_ptn_apid = 1024u };

static uint32_t ghap_io_read(void *ctx, unsigned space, unsigned offset)
{
    (void)ctx;
    vm_offset_t base =
        space == GHAP_CORE ? ghap_rt.core :
        space == GHAP_OWNER ? ghap_rt.owner :
        space == GHAP_OBSERVER ? ghap_rt.observer :
        space == GHAP_WRITER_CFG ? ghap_rt.writer_cfg : ghap_rt.writer_ptn;
    uint32_t value = *(volatile uint32_t *)(base + offset);
    __asm__ volatile("dsb sy" ::: "memory");
    return value;
}
static void ghap_io_write(void *ctx, unsigned space, unsigned offset, uint32_t value)
{
    (void)ctx;
    vm_offset_t base =
        space == GHAP_OBSERVER ? ghap_rt.observer :
        space == GHAP_WRITER_CFG ? ghap_rt.writer_cfg : ghap_rt.writer_ptn;
    *(volatile uint32_t *)(base + offset) = value;
    __asm__ volatile("dsb sy" ::: "memory");
}
static void ghap_io_delay_us(void *ctx, unsigned us) { (void)ctx; delay(us); }
static void ghap_io_sleep_ms(void *ctx, unsigned ms)
{
    (void)ctx;
    uint64_t deadline;
    clock_interval_to_deadline(ms, NSEC_PER_MSEC, &deadline);
    assert_wait_deadline((event_t)&ghap_rt, THREAD_UNINT, deadline);
    thread_block(THREAD_CONTINUE_NULL);
}
static int ghap_io_map_writers(void *ctx, unsigned cfg_apid, unsigned ptn_apid)
{
    (void)ctx;
    if (cfg_apid >= 1024u || ptn_apid >= 1024u) return 0;
    if (ghap_rt.mapped_cfg_apid != cfg_apid || !ghap_rt.writer_cfg) {
        ghap_rt.writer_cfg = ml_io_map(0x0c500000 + 0x1000 * cfg_apid, 0x1000);
        ghap_rt.mapped_cfg_apid = ghap_rt.writer_cfg ? cfg_apid : 1024u;
    }
    if (ghap_rt.mapped_ptn_apid != ptn_apid || !ghap_rt.writer_ptn) {
        ghap_rt.writer_ptn = ml_io_map(0x0c500000 + 0x1000 * ptn_apid, 0x1000);
        ghap_rt.mapped_ptn_apid = ghap_rt.writer_ptn ? ptn_apid : 1024u;
    }
    return ghap_rt.writer_cfg && ghap_rt.writer_ptn;
}
static const struct ghap_io ghap_io_ops = {
    NULL, ghap_io_read, ghap_io_write, ghap_io_delay_us, ghap_io_sleep_ms, ghap_io_map_writers
};
static int ghap_optin_enabled(void)
{
    int enabled = 0;
    PE_parse_boot_argn("giulia_haptics", &enabled, sizeof(enabled));
    return enabled == 1;
}
static void ghap_worker(void *unused, wait_result_t wait)
{
    (void)unused; (void)wait;
    if (!ghap_rt.core) ghap_rt.core = ml_io_map(0x0c400000, 0x4000);
    if (!ghap_rt.owner) ghap_rt.owner = ml_io_map(0x0c42d000, 0x1000);
    if (!ghap_rt.observer) ghap_rt.observer = ml_io_map(0x0c440000, 0x8000);
    if (!ghap_rt.core || !ghap_rt.owner || !ghap_rt.observer) {
        printf("GIULIA HAPTICS: spmi register map failed\n");
        goto out;
    }
    if (ghap_rt.mode == 1u) {
        int err = ghap_probe(&ghap_io_ops, &ghap_rt.state);
        const struct ghap_state *s = &ghap_rt.state;
        printf("GIULIA HAPTICS: probe=%d spmi=0x%x ch=%u hw_supported=%u hv=%u giulia_haptics=%d writes=0\n",
            err, s->version, s->count, s->hw_supported, s->hv_driver, ghap_optin_enabled());
        printf("GIULIA HAPTICS: cfg_apid=%u owned=%u rev2=0x%x type=0x%x/0x%x ptn_apid=%u owned=%u rev2=0x%x bst_apid=%u rev=0x%x clamp5v=%u\n",
            s->cfg.apid, s->cfg.owned, s->cfg_rev2, s->cfg_type, s->cfg_subtype,
            s->ptn.apid, s->ptn.owned, s->ptn_rev2, s->bst.apid, s->hbst_rev,
            !!(s->hbst_clamp & GHAP_BST_CLAMP_5V));
        printf("GIULIA HAPTICS: en=0x%x vmax_mv=%u tlra_us=%u wf=0x%x play=0x%x fault=0x%x hpwr=0x%x sdam=%u nom_mohm=%u det_mohm=%u\n",
            s->en_ctl, ghap_vmax_mv_from_raw(s), ghap_tlra_us_from_raw(s), s->drv_wf_sel,
            s->spmi_play, s->fault_status, s->hpwr_intf, s->sdam.present,
            s->sdam_nominal_mohm, s->sdam_detected_mohm);
    } else if (ghap_rt.mode == 2u) {
        int err = ghap_buzz(&ghap_io_ops, &ghap_rt.state, ghap_rt.req_ms, ghap_rt.req_vmax_mv);
        const struct ghap_state *s = &ghap_rt.state;
        printf("GIULIA HAPTICS: buzz result=%d error=%d cleanup=%d duration_ms=%u vmax_mv=%u pre_fault=0x%x post_fault=0x%x post_hpwr=0x%x\n",
            err, s->error, s->cleanup_error, s->applied_ms, s->applied_vmax_mv,
            s->fault_status, s->post_fault_status, s->post_hpwr_intf);
    }
out:
    __atomic_store_n(&ghap_rt.pending, 0u, __ATOMIC_RELEASE);
    thread_terminate(current_thread());
}
static int ghap_command(const char *cmd)
{
    unsigned mode = 0u, ms = 0u, mv = GHAP_DEFAULT_VMAX_MV;
    if (!strcmp(cmd, "haptics.status")) {
        mode = 1u;
    } else if (!strncmp(cmd, "haptics.buzz", 12)) {
        if (!gs_enabled() || !ghap_optin_enabled()) {
            printf("GIULIA HAPTICS: haptics.buzz requires giulia_debug=1 giulia_haptics=1\n");
            return 1;
        }
        if (!ghap_parse_buzz(cmd, &ms, &mv)) {
            printf("GIULIA HAPTICS: usage haptics.buzz <10..500 ms> [500..3500 mV]\n");
            return 1;
        }
        mode = 2u;
    } else {
        return 0;
    }
    unsigned expected = 0u;
    if (!__atomic_compare_exchange_n(&ghap_rt.pending, &expected, 1u, 0,
            __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        printf("GIULIA HAPTICS: request already pending\n");
        return 1;
    }
    ghap_rt.mode = mode;
    ghap_rt.req_ms = ms;
    ghap_rt.req_vmax_mv = mv;
    thread_t thread = THREAD_NULL;
    if (kernel_thread_start(ghap_worker, NULL, &thread) != KERN_SUCCESS) {
        __atomic_store_n(&ghap_rt.pending, 0u, __ATOMIC_RELEASE);
        printf("GIULIA HAPTICS: worker creation failed\n");
        return 1;
    }
    thread_deallocate(thread);
    printf("GIULIA HAPTICS: accepted mode=%s\n", mode == 1u ? "status" : "buzz");
    return 1;
}
