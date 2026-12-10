/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host model of PM8550B SPMI v7 HV-Haptics (HAP525_HV) probe, ownership,
 * direct-play buzz, fault guards, rollback, and command parser.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../ios16/platform/giulia_platform_haptics.h"

static struct {
    uint32_t version, features, mapping[1024], owner[1024];
    uint8_t cfg[256], ptn[256], bst[256], sdam[256];
    uint32_t obs_status, wr_status[2];
    unsigned obs_reads, wr_writes[2], map_calls, map_fail;
    unsigned obs_timeout, wr_timeout[2], wr_fail_after[2];
    unsigned sleep_calls, last_sleep_ms, delay_us_total;
    unsigned hpwr_settle_after, hpwr_disable_after;
    unsigned hpwr_reads_since_vmax, hpwr_reads_since_stop;
    unsigned last_obs_apid, last_obs_off;
    uint32_t last_wr_data[2];
    unsigned owner_drop_ptn_on_write, mapping_race_on_read;
    unsigned playing_seen, max_vmax_seen, fault_cleared;
} b;

static uint8_t *ppid_regs(unsigned ppid)
{
    if (ppid == GHAP_PPID_CFG) return b.cfg;
    if (ppid == GHAP_PPID_PTN) return b.ptn;
    if (ppid == GHAP_PPID_BST) return b.bst;
    if (ppid == GHAP_PPID_SDAM) return b.sdam;
    assert(0 && "unexpected PPID");
    return NULL;
}

static uint32_t io_read(void *ctx, unsigned space, unsigned offset)
{
    assert(ctx == &b);
    if (space == GHAP_CORE) {
        if (offset == 0u) return b.version;
        if (offset == 4u) return b.features;
        assert(offset >= 0x2000u && offset < 0x3000u && !(offset & 3u));
        return b.mapping[(offset - 0x2000u) / 4u];
    }
    if (space == GHAP_OWNER) {
        assert(offset < 0x1000u && !(offset & 3u));
        return b.owner[offset / 4u];
    }
    if (space == GHAP_OBSERVER) {
        unsigned apid = offset / 0x20u;
        unsigned reg = offset % 0x20u;
        assert(apid == b.last_obs_apid);
        if (reg == 8u) return b.obs_timeout ? 0u : b.obs_status;
        assert(reg == 0x18u);
        unsigned ppid = (b.mapping[apid] >> 8) & 0xfffu;
        if (ppid == GHAP_PPID_CFG && b.last_obs_off == GHAP_CFG_HPWR_INTF) {
            if (b.hpwr_settle_after && b.hpwr_reads_since_vmax > 0u) {
                unsigned k = b.hpwr_reads_since_vmax++;
                if (k <= b.hpwr_settle_after) return 1u;
                b.hpwr_reads_since_vmax = 0u;
                return GHAP_HPWR_READY;
            }
            if (b.hpwr_disable_after && b.hpwr_reads_since_stop > 0u) {
                unsigned k = b.hpwr_reads_since_stop++;
                if (k <= b.hpwr_disable_after) return GHAP_HPWR_READY;
                b.hpwr_reads_since_stop = 0u;
                b.cfg[GHAP_CFG_HPWR_INTF] = GHAP_HPWR_DISABLED;
                return GHAP_HPWR_DISABLED;
            }
        }
        return ppid_regs(ppid)[b.last_obs_off];
    }
    assert(space == GHAP_WRITER_CFG || space == GHAP_WRITER_PTN);
    unsigned slot = space == GHAP_WRITER_PTN;
    assert(offset == 8u);
    return b.wr_timeout[slot] ? 0u : b.wr_status[slot];
}

static void io_write(void *ctx, unsigned space, unsigned offset, uint32_t value)
{
    assert(ctx == &b);
    if (space == GHAP_OBSERVER) {
        assert(offset < 0x8000u && !(offset % 0x20u));
        assert((value & ~0xff0u) == 0x08000000u);
        b.last_obs_apid = offset / 0x20u;
        b.last_obs_off = (value >> 4) & 0xffu;
        b.obs_reads++;
        if (b.mapping_race_on_read && b.obs_reads == b.mapping_race_on_read)
            b.mapping[b.last_obs_apid] ^= 1u;
        return;
    }
    assert(space == GHAP_WRITER_CFG || space == GHAP_WRITER_PTN);
    unsigned slot = space == GHAP_WRITER_PTN;
    assert(b.map_calls > 0u);
    if (offset == 0x10u) {
        assert(value < 256u);
        b.last_wr_data[slot] = value;
        return;
    }
    assert(offset == 0u && !(value & ~0xff0u));
    unsigned reg = (value >> 4) & 0xffu;
    b.wr_writes[slot]++;
    if (b.wr_fail_after[slot] && b.wr_writes[slot] == b.wr_fail_after[slot]) {
        b.wr_timeout[slot] = 1u;
    }
    if (b.wr_timeout[slot] || b.wr_status[slot] != 1u) return;
    if (slot == 0u) {
        if (reg == GHAP_CFG_FAULT_CLR) {
            if (b.last_wr_data[0] == GHAP_FAULT_CLR_ALL) {
                b.cfg[GHAP_CFG_FAULT_STATUS] = 0u;
                b.fault_cleared = 1u;
            }
        } else {
            b.cfg[reg] = (uint8_t)b.last_wr_data[0];
        }
        if (reg == GHAP_CFG_VMAX) {
            if (b.cfg[reg] > b.max_vmax_seen) b.max_vmax_seen = b.cfg[reg];
            if (b.hpwr_settle_after) b.hpwr_reads_since_vmax = 1u;
        }
        if (reg == GHAP_CFG_SPMI_PLAY) {
            if (b.cfg[reg] & GHAP_PLAY_EN_BIT) {
                b.playing_seen++;
                b.cfg[GHAP_CFG_HPWR_INTF] = GHAP_HPWR_READY;
            } else {
                if (b.hpwr_disable_after) b.hpwr_reads_since_stop = 1u;
                else b.cfg[GHAP_CFG_HPWR_INTF] = GHAP_HPWR_DISABLED;
            }
        }
    } else {
        b.ptn[reg] = (uint8_t)b.last_wr_data[1];
    }
}

static void io_delay_us(void *ctx, unsigned us)
{
    assert(ctx == &b && us > 0u);
    b.delay_us_total += us;
}

static void io_sleep_ms(void *ctx, unsigned ms)
{
    assert(ctx == &b && ms >= GHAP_MIN_MS && ms <= GHAP_MAX_MS);
    assert(b.cfg[GHAP_CFG_SPMI_PLAY] == (GHAP_PLAY_EN_BIT | GHAP_PAT_SRC_DIRECT_PLAY));
    assert(b.ptn[GHAP_PTN_DIRECT_PLAY] == 0xffu);
    b.sleep_calls++;
    b.last_sleep_ms = ms;
}

static int io_map_writers(void *ctx, unsigned cfg_apid, unsigned ptn_apid)
{
    assert(ctx == &b && cfg_apid == 600u && ptn_apid == 601u);
    b.map_calls++;
    if (b.owner_drop_ptn_on_write) b.owner[ptn_apid] = 2u;
    return !b.map_fail;
}

static const struct ghap_io ops = {
    &b, io_read, io_write, io_delay_us, io_sleep_ms, io_map_writers
};

static void reset_hw(struct ghap_state *s)
{
    memset(&b, 0, sizeof(b));
    memset(s, 0, sizeof(*s));
    b.version = 0x70010000u;
    b.features = 0x80060380u; /* 896 channels */
    b.mapping[600] = 0x0107f000u; /* PPID 0x7f0 = PM8550B HAP_CFG */
    b.mapping[601] = 0x0107f100u; /* PPID 0x7f1 = PM8550B HAP_PTN */
    b.mapping[602] = 0x0107f200u; /* PPID 0x7f2 = PM8550B HAP_BST */
    b.mapping[540] = 0x01009d00u; /* PPID 0x09d = PMK8550 SDAM */
    b.owner[600] = 0u; /* EE0 */
    b.owner[601] = 0u; /* EE0 */
    b.owner[602] = 1u; /* non-EE0: HAP_BST is read-only and never written! */
    b.obs_status = 1u;
    b.wr_status[0] = 1u;
    b.wr_status[1] = 1u;
    b.cfg[GHAP_CFG_REV2] = GHAP_REV_HAP525_HV;
    b.cfg[GHAP_CFG_TYPE] = 0x1cu;
    b.cfg[GHAP_CFG_SUBTYPE] = 0x05u;
    b.cfg[GHAP_CFG_HW_CONFIG] = GHAP_HW_CFG_HV_BIT;
    b.cfg[GHAP_CFG_EN_CTL] = 0x00u;
    b.cfg[GHAP_CFG_VMAX] = 25u; /* 1250 mV */
    b.cfg[GHAP_CFG_DRV_WF_SEL] = 0x10u; /* non-sine before buzz */
    b.cfg[GHAP_CFG_TLRA_OL_HIGH] = 0x03u;
    b.cfg[GHAP_CFG_TLRA_OL_LOW] = 0xe8u; /* 5000 us before buzz */
    b.cfg[GHAP_CFG_AUTORES_CFG] = 0x80u;
    b.cfg[GHAP_CFG_VMAX_HDRM] = 0x05u;
    b.cfg[GHAP_CFG_VSET_CFG] = 0x00u;
    b.ptn[GHAP_PTN_REV2] = GHAP_REV_HAP525_HV;
    b.ptn[GHAP_PTN_TYPE] = 0x1cu;
    b.ptn[GHAP_PTN_SUBTYPE] = 0x06u;
    b.bst[GHAP_BST_REV1] = 0x02u; /* V0P2 */
    b.bst[GHAP_BST_REV2] = 0x00u;
    b.bst[GHAP_BST_HW_CTRL] = GHAP_BST_FOLLOW_HW_EN;
    b.sdam[GHAP_SDAM_NOMINAL_OHM] = 36u; /* 9000 mOhm */
    b.sdam[GHAP_SDAM_DETECTED_OHM] = 38u; /* 9500 mOhm */
}

int main(void)
{
    struct ghap_state s;
    unsigned cases = 0;

    /* 1. Strictly read-only probe: zero writer maps or writes. */
    reset_hw(&s);
    assert(ghap_probe(&ops, &s) == GHAP_OK);
    assert(b.map_calls == 0u && b.wr_writes[0] == 0u && b.wr_writes[1] == 0u);
    assert(s.hw_supported == 1u && s.hv_driver == 1u);
    assert(s.cfg.apid == 600u && s.cfg.owned == 1u);
    assert(s.ptn.apid == 601u && s.ptn.owned == 1u);
    assert(s.bst.apid == 602u && s.bst.owned == 0u);
    assert(s.hbst_rev == 0x0002u && ghap_vmax_mv_from_raw(&s) == 1250u);
    assert(ghap_tlra_us_from_raw(&s) == 5000u);
    assert(s.sdam.present == 1u && s.sdam_nominal_mohm == 9000u && s.sdam_detected_mohm == 9500u);
    cases++;

    /* Optional SDAM absent does not break probe. */
    reset_hw(&s); b.mapping[540] = 0u;
    assert(ghap_probe(&ops, &s) == GHAP_OK && s.sdam.present == 0u && s.hw_supported == 1u);
    cases++;

    /* Non-EE0 CFG/PTN still probes read-only, then buzz refuses ownership with 0 writes. */
    reset_hw(&s); b.owner[600] = 3u;
    assert(ghap_probe(&ops, &s) == GHAP_OK && s.cfg.owned == 0u && b.map_calls == 0u);
    assert(ghap_buzz(&ops, &s, 50u, 1250u) == GHAP_OWNERSHIP && b.map_calls == 0u);
    reset_hw(&s); b.owner[601] = 2u;
    assert(ghap_buzz(&ops, &s, 50u, 1250u) == GHAP_OWNERSHIP && b.map_calls == 0u);
    cases++;

    /* Version, features, missing/duplicate PPIDs, bus errors. */
    reset_hw(&s); b.version = 0x50000000u;
    assert(ghap_probe(&ops, &s) == GHAP_VERSION && b.obs_reads == 0u);
    reset_hw(&s); b.features = 0u;
    assert(ghap_probe(&ops, &s) == GHAP_VERSION && b.obs_reads == 0u);
    reset_hw(&s); b.features = 1025u;
    assert(ghap_probe(&ops, &s) == GHAP_VERSION && b.obs_reads == 0u);
    reset_hw(&s); b.mapping[600] = 0u;
    assert(ghap_probe(&ops, &s) == GHAP_CHANNEL);
    reset_hw(&s); b.mapping[601] = 0u;
    assert(ghap_probe(&ops, &s) == GHAP_CHANNEL);
    reset_hw(&s); b.mapping[602] = 0u;
    assert(ghap_probe(&ops, &s) == GHAP_CHANNEL);
    reset_hw(&s); b.mapping[700] = b.mapping[600];
    assert(ghap_probe(&ops, &s) == GHAP_CHANNEL);
    reset_hw(&s); b.mapping[700] = 0xffffffffu;
    assert(ghap_probe(&ops, &s) == GHAP_IO);
    reset_hw(&s); b.obs_status = 5u;
    assert(ghap_probe(&ops, &s) == GHAP_IO);
    reset_hw(&s); b.obs_timeout = 1u;
    assert(ghap_probe(&ops, &s) == GHAP_TIMEOUT);
    reset_hw(&s); b.mapping_race_on_read = 3u;
    assert(ghap_probe(&ops, &s) == GHAP_CHANGED);
    cases++;

    /* Identity checks: require HAP525_HV (CFG v4, PTN v4) and reject hBoost V0P1. */
    reset_hw(&s); b.cfg[GHAP_CFG_REV2] = 3u;
    assert(ghap_buzz(&ops, &s, 50u, 1250u) == GHAP_IDENTITY && b.map_calls == 0u);
    reset_hw(&s); b.ptn[GHAP_PTN_REV2] = 2u;
    assert(ghap_buzz(&ops, &s, 50u, 1250u) == GHAP_IDENTITY && b.map_calls == 0u);
    reset_hw(&s); b.bst[GHAP_BST_REV1] = 1u; b.bst[GHAP_BST_REV2] = 0u;
    assert(ghap_buzz(&ops, &s, 50u, 1250u) == GHAP_IDENTITY && b.map_calls == 0u);
    cases++;

    /* Short-circuit fault refuses buzz with zero writes. */
    reset_hw(&s); b.cfg[GHAP_CFG_FAULT_STATUS] = GHAP_FAULT_SC;
    assert(ghap_buzz(&ops, &s, 50u, 1250u) == GHAP_FAULT && b.map_calls == 0u);
    cases++;

    /* Hard argument clamps: duration [10..500], vmax [500..3500] or 0 default. */
    reset_hw(&s);
    assert(ghap_buzz(&ops, &s, 9u, 1250u) == GHAP_ARGUMENT && b.obs_reads == 0u);
    assert(ghap_buzz(&ops, &s, 501u, 1250u) == GHAP_ARGUMENT && b.obs_reads == 0u);
    assert(ghap_buzz(&ops, &s, 50u, 499u) == GHAP_ARGUMENT && b.obs_reads == 0u);
    assert(ghap_buzz(&ops, &s, 50u, 3501u) == GHAP_ARGUMENT && b.obs_reads == 0u);
    cases++;

    /* 2. Full buzz happy path (EN_CTL initially 0): programs registers, sleeps, stops & restores. */
    reset_hw(&s);
    uint8_t saved_cfg[256], saved_ptn[256];
    memcpy(saved_cfg, b.cfg, sizeof(saved_cfg));
    memcpy(saved_ptn, b.ptn, sizeof(saved_ptn));
    b.hpwr_settle_after = 2u;
    b.hpwr_disable_after = 2u;
    assert(ghap_buzz(&ops, &s, 120u, 0u) == GHAP_OK);
    assert(b.sleep_calls == 1u && b.last_sleep_ms == 120u && b.playing_seen == 1u);
    assert(b.fault_cleared == 1u && s.applied_vmax_mv == 1250u && b.max_vmax_seen == 25u);
    assert(s.error == GHAP_OK && s.cleanup_error == GHAP_OK);
    assert(memcmp(b.cfg, saved_cfg, sizeof(saved_cfg)) == 0);
    assert(memcmp(b.ptn, saved_ptn, sizeof(saved_ptn)) == 0);
    cases++;

    /* Buzz with EN_CTL already set, custom vmax 2500 mV, and 5V clamp active (VSET untouched). */
    reset_hw(&s);
    b.cfg[GHAP_CFG_EN_CTL] = GHAP_EN_BIT;
    b.bst[GHAP_BST_CLAMP] = GHAP_BST_CLAMP_5V;
    b.cfg[GHAP_CFG_VSET_CFG] = 0x00u;
    assert(ghap_buzz(&ops, &s, 50u, 2500u) == GHAP_OK);
    assert(s.applied_vmax_mv == 2500u && b.max_vmax_seen == 50u);
    assert(b.cfg[GHAP_CFG_EN_CTL] == GHAP_EN_BIT && b.cfg[GHAP_CFG_VSET_CFG] == 0x00u);
    cases++;

    /* MV driver scaling (32 mV/step) when HV bit is clear. */
    reset_hw(&s);
    b.cfg[GHAP_CFG_HW_CONFIG] = 0u;
    assert(ghap_buzz(&ops, &s, 40u, 1600u) == GHAP_OK);
    assert(s.hv_driver == 0u && s.applied_vmax_mv == 1600u && b.max_vmax_seen == 50u);
    cases++;

    /* 3. Mid-flight failure paths and guaranteed safe rollback. */
    reset_hw(&s); b.map_fail = 1u;
    assert(ghap_buzz(&ops, &s, 50u, 1250u) == GHAP_MAP && b.wr_writes[0] == 0u);

    /* HPWR settle never completes -> GHAP_BUSY, never plays, restores CFG cleanly. */
    reset_hw(&s);
    memcpy(saved_cfg, b.cfg, sizeof(saved_cfg));
    b.hpwr_settle_after = 99u;
    assert(ghap_buzz(&ops, &s, 50u, 1250u) == GHAP_BUSY);
    assert(b.playing_seen == 0u && b.sleep_calls == 0u && s.cleanup_error == GHAP_OK);
    assert(memcmp(b.cfg, saved_cfg, sizeof(saved_cfg)) == 0);

    /* Ownership lost on PTN right before write -> GHAP_CHANGED, never plays, CFG restored. */
    reset_hw(&s);
    memcpy(saved_cfg, b.cfg, sizeof(saved_cfg));
    b.owner_drop_ptn_on_write = 1u;
    assert(ghap_buzz(&ops, &s, 50u, 1250u) == GHAP_CHANGED);
    assert(b.playing_seen == 0u && b.wr_writes[1] == 0u && s.cleanup_error == GHAP_OK);
    assert(memcmp(b.cfg, saved_cfg, sizeof(saved_cfg)) == 0);

    /* CFG writer times out on write #3 -> writer_poisoned[0] stops any further writes! */
    reset_hw(&s);
    b.wr_fail_after[0] = 3u;
    assert(ghap_buzz(&ops, &s, 50u, 1250u) == GHAP_TIMEOUT);
    assert(s.writer_poisoned[0] == 1u && b.wr_writes[0] == 3u && b.playing_seen == 0u);

    /* Brake wait timeout after stop still restores registers and reports cleanup_error. */
    reset_hw(&s);
    memcpy(saved_cfg, b.cfg, sizeof(saved_cfg));
    b.hpwr_disable_after = 99u;
    assert(ghap_buzz(&ops, &s, 30u, 1250u) == GHAP_TIMEOUT);
    assert(s.error == GHAP_OK && s.cleanup_error == GHAP_TIMEOUT);
    assert(b.cfg[GHAP_CFG_SPMI_PLAY] == 0u && b.cfg[GHAP_CFG_EN_CTL] == 0u);
    cases++;

    /* 4. Command parser validation. */
    unsigned ms = 0u, mv = 0u;
    assert(ghap_parse_buzz("haptics.buzz 10", &ms, &mv) && ms == 10u && mv == 1250u);
    assert(ghap_parse_buzz("haptics.buzz 500", &ms, &mv) && ms == 500u && mv == 1250u);
    assert(ghap_parse_buzz("haptics.buzz 40 500", &ms, &mv) && ms == 40u && mv == 500u);
    assert(ghap_parse_buzz("haptics.buzz 80 3500", &ms, &mv) && ms == 80u && mv == 3500u);
    const char *bad[] = {
        "haptics.buzz", "haptics.buzz ", "haptics.buzz 9", "haptics.buzz 501",
        "haptics.buzz 50 499", "haptics.buzz 50 3501", "haptics.buzz 50 1250 extra",
        "haptics.buzz -10", "haptics.buzz 0x20", "haptics.buzz 50;ping",
        "haptics.buzz 50\nping", "haptics.buzz 50 ", "haptics.buzz  50",
        "haptics.buzz 9999999", "haptics.status"
    };
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        assert(!ghap_parse_buzz(bad[i], &ms, &mv));
    }
    cases++;

    printf("PM8550B HV-Haptics: %u probe/ownership/identity/buzz/rollback/parser suites passed\n", cases);
    return 0;
}
