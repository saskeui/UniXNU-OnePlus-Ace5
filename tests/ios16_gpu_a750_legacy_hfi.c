#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Verify zero symbol or macro collisions with the existing 17-queue HWSCHED header. */
#include "../ios16/gpu/giulia_gpu_hfi.h"
#include "../ios16/gpu/giulia_gpu_cmd_db.h"
#include "../ios16/gpu/giulia_gpu_a750_legacy_hfi.h"

static uint32_t g_hfi_mem[GGL_HFI_BYTES / 4u + 16u];
static uint32_t g_hfi_before[GGL_HFI_BYTES / 4u + 16u];
static unsigned g_barriers;

static void test_barrier(void *cookie)
{
    (void)cookie;
    ++g_barriers;
}

static struct ggl_hfi_io g_io = {
    g_hfi_mem, GGL_HFI_BYTES, 0x60010000u, NULL, test_barrier, 0u
};

static void reset_hfi(void)
{
    memset(g_hfi_mem, 0xa5, sizeof(g_hfi_mem));
    assert(ggl_hfi_init(g_hfi_mem, GGL_HFI_BYTES, 0x60010000u) == GGL_HFI_OK);
    g_barriers = 0u;
    g_io.seqnum = 0u;
}

static volatile uint32_t *qhdr(unsigned q)
{
    return g_hfi_mem + GGL_HFI_HEADER_WORDS + q * GGL_HFI_QUEUE_HEADER_WORDS;
}

static volatile uint32_t *qring(unsigned q)
{
    return g_hfi_mem + (GGL_HFI_RING_OFFSET / 4u) + q * GGL_HFI_RING_WORDS;
}

static void put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

struct synth_cmd_db_opts {
    int      include_gmxc;
    int      truncate_gfx_top;
    uint32_t sh0_unit;
    uint16_t sh0_width;
    uint8_t  sh0_vcd;
    uint32_t mc0_unit;
    uint16_t mc0_width;
    uint8_t  mc0_vcd;
    uint8_t  acv_vcd;
};

static size_t build_synth_cmd_db(uint8_t *buf, size_t cap, const struct synth_cmd_db_opts *opts)
{
    /* Layout after 144-byte header:
     *   ARC entries:  offset 0x000 (4 entries * 24 = 96 bytes)
     *   ARC aux data: offset 0x080 (4 * 32 = 128 bytes)
     *   BCM entries:  offset 0x100 (4 entries * 24 = 96 bytes)
     *   BCM aux data: offset 0x180 (4 * 8  = 32 bytes)
     * Total bytes: 144 + 0x1a0 = 560 bytes.
     */
    const size_t total = GG_CMD_DB_HEADER_BYTES + 0x1a0u;
    static const uint16_t gfx_lvls[14] = {
        0u, 0x34u, 0x38u, 0x3cu, 0x40u, 0x50u, 0x80u,
        0x90u, 0xc0u, 0xe0u, 0x100u, 0x140u, 0x180u, 0x1a0u
    };
    static const uint16_t mx_lvls[8] = {
        0u, 0x40u, 0x80u, 0xc0u, 0x100u, 0x140u, 0x180u, 0x1a0u
    };
    static const uint16_t gmxc_lvls[6] = {
        0u, 0x40u, 0x80u, 0x100u, 0x140u, 0x180u
    };
    static const uint16_t cx_lvls[5] = {
        0u, 0x40u, 0x80u, 0x100u, 0x140u
    };
    uint8_t *data, *rh0, *rh1;
    unsigned arc_cnt = opts->include_gmxc ? 4u : 3u;
    unsigned i;

    assert(cap >= total);
    memset(buf, 0, total);

    put_le32(buf + 0u, GG_CMD_DB_VERSION);
    put_le32(buf + 4u, GG_CMD_DB_MAGIC);

    /* rsc_hdr[0]: ARC (slv_id=3) */
    rh0 = buf + 8u + 0u * GG_CMD_DB_RSC_HDR_BYTES;
    put_le16(rh0 + 0u, GG_CMD_DB_HW_ARC);
    put_le16(rh0 + 2u, 0x000u); /* header_offset */
    put_le16(rh0 + 4u, 0x080u); /* data_offset */
    put_le16(rh0 + 6u, (uint16_t)arc_cnt);
    put_le16(rh0 + 8u, 0x0100u);

    /* rsc_hdr[1]: BCM (slv_id=5) */
    rh1 = buf + 8u + 1u * GG_CMD_DB_RSC_HDR_BYTES;
    put_le16(rh1 + 0u, GG_CMD_DB_HW_BCM);
    put_le16(rh1 + 2u, 0x100u); /* header_offset */
    put_le16(rh1 + 4u, 0x180u); /* data_offset */
    put_le16(rh1 + 6u, 4u);
    put_le16(rh1 + 8u, 0x0100u);

    data = buf + GG_CMD_DB_HEADER_BYTES;

    /* ARC entries & aux */
    {
        const char *names[4] = { "gfx.lvl", "mx.lvl", "cx.lvl", "gmxc.lvl" };
        const uint32_t addrs[4] = { 0x30050u, 0x30010u, 0x30000u, 0x30060u };
        const uint16_t *tables[4] = { gfx_lvls, mx_lvls, cx_lvls, gmxc_lvls };
        const unsigned counts[4] = {
            opts->truncate_gfx_top ? 11u : 14u, 8u, 5u, 6u
        };

        for (i = 0u; i < arc_cnt; ++i) {
            uint8_t *ent = data + 0x000u + (size_t)i * GG_CMD_DB_ENTRY_BYTES;
            uint8_t *aux = data + 0x080u + (size_t)i * 32u;
            unsigned k;
            memcpy(ent, names[i], strlen(names[i]));
            put_le32(ent + 16u, addrs[i]);
            put_le16(ent + 20u, 32u);           /* len = 16 u16 slots (trailing zeros) */
            put_le16(ent + 22u, (uint16_t)(i * 32u));
            for (k = 0u; k < counts[i]; ++k)
                put_le16(aux + (size_t)k * 2u, tables[i][k]);
        }
    }

    /* BCM entries & aux */
    {
        const char *names[4] = { "SH0", "MC0", "ACV", "CN0" };
        const uint32_t addrs[4] = { 0x50000u, 0x50004u, 0x50098u, 0x5005cu };
        const uint32_t units[4] = { opts->sh0_unit, opts->mc0_unit, 1u, 1000000u };
        const uint16_t widths[4] = { opts->sh0_width, opts->mc0_width, 1u, 4u };
        const uint8_t vcds[4] = { opts->sh0_vcd, opts->mc0_vcd, opts->acv_vcd, 3u };

        for (i = 0u; i < 4u; ++i) {
            uint8_t *ent = data + 0x100u + (size_t)i * GG_CMD_DB_ENTRY_BYTES;
            uint8_t *aux = data + 0x180u + (size_t)i * 8u;
            memcpy(ent, names[i], strlen(names[i]));
            put_le32(ent + 16u, addrs[i]);
            put_le16(ent + 20u, 8u);
            put_le16(ent + 22u, (uint16_t)(i * 8u));
            put_le32(aux + 0u, units[i]);
            put_le16(aux + 4u, widths[i]);
            aux[6] = vcds[i];
            aux[7] = 0u;
        }
    }

    return total;
}

static void test_cmd_db(void)
{
    struct synth_cmd_db_opts opts = {
        0, 0, 1000000u, 16u, 0u, 1000000u, 4u, 1u, 2u
    };
    uint8_t raw[1024];
    size_t len = build_synth_cmd_db(raw, sizeof(raw), &opts);
    uint8_t *exact = (uint8_t *)malloc(len);
    uint8_t *unaligned = (uint8_t *)malloc(len + 1u);
    struct gg_cmd_db_bcm bcm;
    struct gg_cmd_db_arc arc;
    uint32_t addr = 0u;

    assert(exact && unaligned);
    memcpy(exact, raw, len);
    memcpy(unaligned + 1u, raw, len);

    /* Valid buffer + unaligned access under ASan/UBSan */
    assert(gg_cmd_db_validate(exact, len) == GG_CMD_DB_OK);
    assert(gg_cmd_db_validate(unaligned + 1u, len) == GG_CMD_DB_OK);

    assert(gg_cmd_db_read_bcm(exact, len, "SH0", &bcm) == GG_CMD_DB_OK);
    assert(bcm.addr == 0x50000u && bcm.unit == 1000000u && bcm.width == 16u && bcm.vcd == 0u);
    assert(gg_cmd_db_read_bcm(unaligned + 1u, len, "MC0", &bcm) == GG_CMD_DB_OK);
    assert(bcm.addr == 0x50004u && bcm.unit == 1000000u && bcm.width == 4u && bcm.vcd == 1u);
    assert(gg_cmd_db_read_bcm(exact, len, "ACV", &bcm) == GG_CMD_DB_OK);
    assert(bcm.addr == 0x50098u && bcm.unit == 1u && bcm.width == 1u && bcm.vcd == 2u);
    assert(gg_cmd_db_read_addr(exact, len, "CN0", &addr) == GG_CMD_DB_OK && addr == 0x5005cu);

    /* ARC rail parsing & trailing-zero trimming */
    assert(gg_cmd_db_read_arc(exact, len, "gfx.lvl", &arc) == GG_CMD_DB_OK);
    assert(arc.addr == 0x30050u && arc.count == 14u && arc.levels[0] == 0u &&
           arc.levels[1] == 0x34u && arc.levels[12] == 0x180u && arc.levels[13] == 0x1a0u);
    assert(gg_cmd_db_read_arc(exact, len, "cx.lvl", &arc) == GG_CMD_DB_OK);
    assert(arc.addr == 0x30000u && arc.count == 5u && arc.levels[1] == 0x40u && arc.levels[2] == 0x80u);

    /* Wrong class / missing / invalid names */
    assert(gg_cmd_db_read_bcm(exact, len, "gfx.lvl", &bcm) == GG_CMD_DB_ERR_AUX);
    assert(gg_cmd_db_read_arc(exact, len, "SH0", &arc) == GG_CMD_DB_ERR_AUX);
    assert(gg_cmd_db_read_addr(exact, len, "NOPE", &addr) == GG_CMD_DB_ERR_NOT_FOUND);
    assert(gg_cmd_db_read_addr(exact, len, "", &addr) == GG_CMD_DB_ERR_ARG);
    assert(gg_cmd_db_read_addr(exact, len, "SH0123456", &addr) == GG_CMD_DB_ERR_ARG);
    assert(gg_cmd_db_validate(NULL, len) == GG_CMD_DB_ERR_ARG);

    /* Truncated / oversized window (> 0x20000) */
    assert(gg_cmd_db_validate(exact, 0u) == GG_CMD_DB_ERR_BOUNDS);
    assert(gg_cmd_db_validate(exact, GG_CMD_DB_HEADER_BYTES - 1u) == GG_CMD_DB_ERR_BOUNDS);
    assert(gg_cmd_db_validate(exact, len - 1u) == GG_CMD_DB_ERR_BOUNDS);
    assert(gg_cmd_db_validate(exact, GG_CMD_DB_MAX_BYTES + 1u) == GG_CMD_DB_ERR_BOUNDS);

    /* Bad magic & bad version */
    for (unsigned b = 0u; b < 4u; ++b) {
        uint8_t bad[1024];
        memcpy(bad, raw, len);
        bad[4u + b] ^= 0x01u;
        assert(gg_cmd_db_validate(bad, len) == GG_CMD_DB_ERR_MAGIC);
    }
    {
        uint8_t bad[1024];
        memcpy(bad, raw, len);
        put_le32(bad + 0u, 2u);
        assert(gg_cmd_db_validate(bad, len) == GG_CMD_DB_ERR_VERSION);
        put_le32(bad + 0u, 0u);
        assert(gg_cmd_db_validate(bad, len) == GG_CMD_DB_ERR_VERSION);
    }

    /* OOB rsc_hdr.header_offset, cnt overflow, data_offset, and entry aux offset/len */
    {
        uint8_t *bad = (uint8_t *)malloc(len);
        assert(bad);

        /* header_offset pushes entries 1 byte past buffer */
        memcpy(bad, raw, len);
        put_le16(bad + 8u + GG_CMD_DB_RSC_HDR_BYTES + 2u, (uint16_t)(len - GG_CMD_DB_HEADER_BYTES - 4u * 24u + 1u));
        assert(gg_cmd_db_validate(bad, len) == GG_CMD_DB_ERR_BOUNDS);

        /* cnt too large */
        memcpy(bad, raw, len);
        put_le16(bad + 8u + GG_CMD_DB_RSC_HDR_BYTES + 6u, 500u);
        assert(gg_cmd_db_validate(bad, len) == GG_CMD_DB_ERR_BOUNDS);

        /* data_offset past end */
        memcpy(bad, raw, len);
        put_le16(bad + 8u + GG_CMD_DB_RSC_HDR_BYTES + 4u, (uint16_t)(len - GG_CMD_DB_HEADER_BYTES + 1u));
        assert(gg_cmd_db_validate(bad, len) == GG_CMD_DB_ERR_BOUNDS);

        /* entry aux offset+len extends 1 byte past end */
        memcpy(bad, raw, len);
        put_le16(bad + GG_CMD_DB_HEADER_BYTES + 0x100u + 20u, 33u); /* 0x180 + 33 > 0x1a0 */
        assert(gg_cmd_db_validate(bad, len) == GG_CMD_DB_ERR_BOUNDS);

        /* truncated BCM aux (7 bytes < 8) */
        memcpy(bad, raw, len);
        put_le16(bad + GG_CMD_DB_HEADER_BYTES + 0x100u + 20u, 7u);
        assert(gg_cmd_db_validate(bad, len) == GG_CMD_DB_OK);
        assert(gg_cmd_db_read_bcm(bad, len, "SH0", &bcm) == GG_CMD_DB_ERR_AUX);

        /* all-zero ARC aux rejected */
        memcpy(bad, raw, len);
        memset(bad + GG_CMD_DB_HEADER_BYTES + 0x080u, 0, 32u);
        assert(gg_cmd_db_read_arc(bad, len, "gfx.lvl", &arc) == GG_CMD_DB_ERR_AUX);

        free(bad);
    }

    free(exact);
    free(unaligned);
}

static void test_ring_and_geometry(void)
{
    unsigned cases = 0u;
    uint32_t seq = 0u;

    reset_hfi();
    assert(g_hfi_mem[0] == 0u);
    assert(g_hfi_mem[1] == GGL_HFI_TABLE_WORDS && GGL_HFI_TABLE_WORDS == 42u);
    assert(g_hfi_mem[2] == 6u && g_hfi_mem[3] == 12u);
    assert(g_hfi_mem[4] == 3u && g_hfi_mem[5] == 3u);
    for (unsigned q = 0u; q < GGL_HFI_QUEUES; ++q) {
        volatile uint32_t *h, *ring;
        uint32_t r, w;
        assert(ggl_hfi_queue_check(&g_io, q, &h, &ring, &r, &w) == GGL_HFI_OK);
        assert(r == 0u && w == 0u);
        assert(h[0] == 1u);
        assert(h[1] == 0x60011000u + 0x1000u * q);
        assert(h[2] == ((10u << 8) | q));
        assert(h[3] == 1024u && h[4] == 0u);
        assert(h[6] == 1u && h[7] == 1u && h[8] == 1u && h[9] == 0u);
    }
    /* Guard canary past 16 KiB untouched */
    assert(g_hfi_mem[GGL_HFI_BYTES / 4u] == 0xa5a5a5a5u);

    /* Sequence number helper wraps cleanly without returning 0 */
    assert(ggl_hfi_next_seqnum(&seq) == 1u);
    seq = 0xffdu;
    assert(ggl_hfi_next_seqnum(&seq) == 0xffeu);
    assert(ggl_hfi_next_seqnum(&seq) == 1u);

    /* Wrap-around & 4-dword alignment padding across CMD, MSG, DBG queues */
    for (uint32_t start = 0u; start < GGL_HFI_RING_WORDS; start += 4u) {
        static const uint32_t sizes[] = { 1u, 2u, 3u, 4u, 15u, 59u, 160u, 255u };
        for (unsigned s = 0u; s < sizeof(sizes) / sizeof(sizes[0]); ++s) {
            uint32_t n = sizes[s];
            uint32_t msg[256], out[256];
            uint32_t count = 999u, padded = (n + 3u) & ~3u;
            uint32_t end = (start + padded) & (GGL_HFI_RING_WORDS - 1u);

            reset_hfi();
            qhdr(GGL_HFI_CMD_QUEUE)[10] = start;
            qhdr(GGL_HFI_CMD_QUEUE)[11] = start;
            msg[0] = GGL_HFI_MAKE_HDR(GGL_HFI_H2F_MSG_START, n, GGL_HFI_MSG_CMD, (start + n) & 0xfffu);
            for (uint32_t i = 1u; i < n; ++i)
                msg[i] = 0x55aa0000u ^ (start << 8) ^ i;

            assert(ggl_hfi_enqueue(&g_io, msg, n) == GGL_HFI_OK);
            assert(qhdr(GGL_HFI_CMD_QUEUE)[11] == end);
            assert(g_barriers == 3u);
            for (uint32_t i = 0u; i < padded; ++i) {
                uint32_t expected = (i < n) ? msg[i] : GGL_HFI_PAD_WORD;
                assert(qring(GGL_HFI_CMD_QUEUE)[(start + i) & 1023u] == expected);
            }

            for (uint32_t q = GGL_HFI_MSG_QUEUE; q <= GGL_HFI_DBG_QUEUE; ++q) {
                qhdr(q)[10] = start;
                qhdr(q)[11] = end;
                for (uint32_t i = 0u; i < GGL_HFI_RING_WORDS; ++i)
                    qring(q)[i] = qring(GGL_HFI_CMD_QUEUE)[i];

                /* Too-small capacity fails with OVERFLOW without advancing read_index */
                if (n > 1u) {
                    assert(ggl_hfi_dequeue(&g_io, q, out, n - 1u, &count) == GGL_HFI_OVERFLOW);
                    assert(count == 0u && qhdr(q)[10] == start);
                }

                assert(ggl_hfi_dequeue(&g_io, q, out, 256u, &count) == GGL_HFI_OK);
                assert(count == n && memcmp(out, msg, n * 4u) == 0 && qhdr(q)[10] == end);
                assert(ggl_hfi_dequeue(&g_io, q, out, 256u, &count) == GGL_HFI_EMPTY && count == 0u);
            }
            ++cases;
        }
    }

    /* Full queue, corrupt table/queue headers, corrupt ring packets, invalid init */
    {
        uint32_t msg[4] = { GGL_HFI_MAKE_HDR(10u, 4u, 0u, 1u), 1u, 2u, 3u };
        uint32_t out[16];
        uint32_t count = 0u;

        reset_hfi();
        qhdr(0)[10] = 4u; /* write=0, read=4 -> only 3 words free < 4 */
        memcpy(g_hfi_before, g_hfi_mem, sizeof(g_hfi_mem));
        assert(ggl_hfi_enqueue(&g_io, msg, 4u) == GGL_HFI_FULL);
        assert(memcmp(g_hfi_before, g_hfi_mem, sizeof(g_hfi_mem)) == 0);

        for (unsigned f = 0u; f < 6u; ++f) {
            reset_hfi();
            g_hfi_mem[f] ^= 1u;
            memcpy(g_hfi_before, g_hfi_mem, sizeof(g_hfi_mem));
            assert(ggl_hfi_enqueue(&g_io, msg, 4u) == GGL_HFI_CORRUPT);
            assert(memcmp(g_hfi_before, g_hfi_mem, sizeof(g_hfi_mem)) == 0);
        }

        for (unsigned f = 0u; f < 12u; ++f) {
            if (f >= 5u && f < 10u)
                continue;
            reset_hfi();
            qhdr(0)[f] ^= (f >= 10u) ? 1u : 0x80000000u;
            memcpy(g_hfi_before, g_hfi_mem, sizeof(g_hfi_mem));
            assert(ggl_hfi_enqueue(&g_io, msg, 4u) == GGL_HFI_CORRUPT);
            assert(memcmp(g_hfi_before, g_hfi_mem, sizeof(g_hfi_mem)) == 0);
        }

        /* Bad ring packets: size=0, padded > avail */
        reset_hfi();
        qhdr(1)[11] = 4u;
        qring(1)[0] = 0u;
        memcpy(g_hfi_before, g_hfi_mem, sizeof(g_hfi_mem));
        assert(ggl_hfi_dequeue(&g_io, 1u, out, 16u, &count) == GGL_HFI_CORRUPT && count == 0u);
        assert(memcmp(g_hfi_before, g_hfi_mem, sizeof(g_hfi_mem)) == 0);

        reset_hfi();
        qhdr(1)[11] = 4u;
        qring(1)[0] = GGL_HFI_MAKE_HDR(126u, 8u, 1u, 1u);
        memcpy(g_hfi_before, g_hfi_mem, sizeof(g_hfi_mem));
        assert(ggl_hfi_dequeue(&g_io, 1u, out, 16u, &count) == GGL_HFI_CORRUPT && count == 0u);
        assert(memcmp(g_hfi_before, g_hfi_mem, sizeof(g_hfi_mem)) == 0);

        /* Invalid dequeue queue index (0 = CMD, 3 = OOB) */
        assert(ggl_hfi_dequeue(&g_io, 0u, out, 16u, &count) == GGL_HFI_INVALID);
        assert(ggl_hfi_dequeue(&g_io, 3u, out, 16u, &count) == GGL_HFI_INVALID);

        /* Invalid init arguments do not touch buffer */
        reset_hfi();
        memcpy(g_hfi_before, g_hfi_mem, sizeof(g_hfi_mem));
        assert(ggl_hfi_init(g_hfi_mem, GGL_HFI_BYTES - 1u, 0x60010000u) == GGL_HFI_INVALID);
        assert(ggl_hfi_init(g_hfi_mem, GGL_HFI_BYTES, 0xffffe000u) == GGL_HFI_INVALID);
        assert(ggl_hfi_init(g_hfi_mem, GGL_HFI_BYTES, 0x60010004u) == GGL_HFI_INVALID);
        assert(ggl_hfi_init((uint8_t *)g_hfi_mem + 1u, GGL_HFI_BYTES, 0x60010000u) == GGL_HFI_INVALID);
        assert(memcmp(g_hfi_before, g_hfi_mem, sizeof(g_hfi_mem)) == 0);
    }

    printf("A750 legacy HFI ring: %u wrap/size cases + corruption/bounds tests passed\n", cases);
}

static void test_packets_and_ack(void)
{
    struct synth_cmd_db_opts opts = {
        0, 0, 1000000u, 16u, 0u, 1000000u, 4u, 1u, 2u
    };
    uint8_t cdb[1024];
    size_t cdb_len = build_synth_cmd_db(cdb, sizeof(cdb), &opts);
    struct ggl_hfi_msg_perf_table perf;
    struct ggl_hfi_msg_perf_table_v2 perf_v2;
    struct ggl_hfi_msg_bw_table bw;
    struct ggl_hfi_msg_start start_msg;
    struct ggl_hfi_msg_core_fw_start core_msg;
    struct ggl_hfi_msg_gx_bw_perf_vote vote_msg;
    struct ggl_hfi_ack ack;

    /* 1. PERF_TABLE (fallback secondary rail = mx.lvl) */
    assert(ggl_hfi_build_perf_table(cdb, cdb_len, 1u, &perf) == GGL_HFI_OK);
    assert(ggl_hfi_validate_packet_header((const uint32_t *)&perf,
                                          GGL_HFI_PERF_TABLE_WORDS,
                                          GGL_HFI_H2F_MSG_PERF_TABLE) == GGL_HFI_OK);
    assert(GGL_HFI_HDR_SEQNUM(perf.header) == 1u);
    assert(GGL_HFI_HDR_TYPE(perf.header) == GGL_HFI_MSG_CMD);
    assert(perf.num_gpu_levels == 13u && perf.num_gmu_levels == 3u);
    assert(perf.gx_votes[0].freq_khz == 0u && perf.gx_votes[0].vote == 0u && perf.gx_votes[0].acd == 0xffffffffu);
    /* Index 1 = 231 MHz, gfx.lvl[1]=0x34, mx.lvl[1]=0x40 >= 0x34 -> (0x34<<16)|(1<<8)|1 */
    assert(perf.gx_votes[1].freq_khz == 231000u && perf.gx_votes[1].vote == 0x00340101u &&
           perf.gx_votes[1].acd == 0xffffffffu);
    /* Index 12 = 903 MHz, gfx.lvl[12]=0x180, mx.lvl[6]=0x180 -> (0x180<<16)|(6<<8)|12 */
    assert(perf.gx_votes[12].freq_khz == 903000u && perf.gx_votes[12].vote == 0x0180060cu);
    /* GMU CX: 0, 260 MHz (cx[1]=0x40, mx[1]=0x40), 625 MHz (cx[2]=0x80, mx[2]=0x80) */
    assert(perf.cx_votes[0].freq_khz == 0u && perf.cx_votes[0].vote == 0u);
    assert(perf.cx_votes[1].freq_khz == 260000u && perf.cx_votes[1].vote == 0x00400101u);
    assert(perf.cx_votes[2].freq_khz == 625000u && perf.cx_votes[2].vote == 0x00800202u);

    /* 1b. HFI v2.6.1+ PERF_TABLE_V2 (H2F_MSG_TABLE ID 15, type=1, 52 dwords) */
    assert(ggl_hfi_build_perf_table_v2(cdb, cdb_len, 1u, &perf_v2) == GGL_HFI_OK);
    assert(ggl_hfi_validate_packet_header((const uint32_t *)&perf_v2,
                                          GGL_HFI_PERF_TABLE_V2_WORDS,
                                          GGL_HFI_H2F_MSG_TABLE) == GGL_HFI_OK);
    assert(perf_v2.version == 0u && perf_v2.type == GGL_HFI_TABLE_GPU_PERF);
    assert(perf_v2.gx_count == 13u && perf_v2.gx_stride == 3u);
    assert(perf_v2.cx_count == 3u && perf_v2.cx_stride == 2u);
    assert(perf_v2.gx_votes[1].vote == 0x00340101u && perf_v2.gx_votes[12].vote == 0x0180060cu);
    assert(perf_v2.cx_votes[2].vote == 0x00800202u);

    /* With gmxc.lvl present, GX uses gmxc.lvl (0x180 is index 5 instead of 6!) */
    {
        struct synth_cmd_db_opts gmxc_opts = opts;
        struct ggl_hfi_msg_perf_table perf_gmxc;
        uint8_t cdb2[1024];
        size_t len2;
        gmxc_opts.include_gmxc = 1;
        len2 = build_synth_cmd_db(cdb2, sizeof(cdb2), &gmxc_opts);
        assert(ggl_hfi_build_perf_table(cdb2, len2, 2u, &perf_gmxc) == GGL_HFI_OK);
        assert(perf_gmxc.gx_votes[12].vote == 0x0180050cu);
    }

    /* Missing top ARC corner in gfx.lvl fails closed */
    {
        struct synth_cmd_db_opts bad_opts = opts;
        struct ggl_hfi_msg_perf_table perf_bad;
        uint8_t cdb_bad[1024];
        size_t len_bad;
        bad_opts.truncate_gfx_top = 1;
        len_bad = build_synth_cmd_db(cdb_bad, sizeof(cdb_bad), &bad_opts);
        assert(ggl_hfi_build_perf_table(cdb_bad, len_bad, 3u, &perf_bad) == GGL_HFI_CMD_DB_ERROR);
        assert(perf_bad.header == 0u);
    }

    /* 2. BW_TABLE using SH0/MC0/ACV/CN0 from cmd-db */
    assert(ggl_hfi_build_bw_table(cdb, cdb_len, 2u, &bw) == GGL_HFI_OK);
    assert(ggl_hfi_validate_packet_header((const uint32_t *)&bw,
                                          GGL_HFI_BW_TABLE_WORDS,
                                          GGL_HFI_H2F_MSG_BW_TABLE) == GGL_HFI_OK);
    assert(GGL_HFI_HDR_SEQNUM(bw.header) == 2u);
    assert(bw.bw_level_num == 10u && bw.ddr_cmds_num == 3u && bw.cnoc_cmds_num == 1u);
    assert(bw.ddr_wait_bitmask == 0x7u && bw.cnoc_wait_bitmask == 0x1u);
    assert(bw.ddr_cmds_addrs[0] == 0x50000u && bw.ddr_cmds_addrs[1] == 0x50004u &&
           bw.ddr_cmds_addrs[2] == 0x50098u);
    assert(bw.cnoc_cmds_addrs[0] == 0x5005cu);
    assert(bw.cnoc_cmds_data[0][0] == 0x40000000u && bw.cnoc_cmds_data[1][0] == 0x60000001u);

    /* Off level = commit=1, valid=0 */
    assert(bw.ddr_cmds_data[0][0] == 0x40000000u &&
           bw.ddr_cmds_data[0][1] == 0x40000000u &&
           bw.ddr_cmds_data[0][2] == 0x40000000u);

    /* Tier 1 (2136718 kBps): width==buswidth, unit==1000000 -> vote = 2136718*1000/1000000 = 2136 */
    assert(bw.ddr_cmds_data[1][0] == GGL_BCM_TCS_CMD(1, 1, 2136u, 2136u));
    assert(bw.ddr_cmds_data[1][1] == GGL_BCM_TCS_CMD(1, 1, 2136u, 2136u));
    assert(bw.ddr_cmds_data[1][2] == GGL_BCM_TCS_CMD(1, 1, 0u, 0u)); /* below 10687500 kBps */

    /* Tier 5 (8171875 kBps): still below ACV perfmode threshold */
    assert(bw.ddr_cmds_data[5][2] == GGL_BCM_TCS_CMD(1, 1, 0u, 0u));

    /* Tier 6 (10687500 kBps): exact ACV perfmode_bw threshold -> BIT(2) = 4 */
    assert(bw.ddr_cmds_data[6][0] == GGL_BCM_TCS_CMD(1, 1, 10687u, 10687u));
    assert(bw.ddr_cmds_data[6][2] == GGL_BCM_TCS_CMD(1, 1, 0u, 4u));

    /* Tier 9 (16500000 kBps): clamps to 0x3fff (16383 < 16500) and keeps ACV BIT(2) */
    assert(bw.ddr_cmds_data[9][0] == GGL_BCM_TCS_CMD(1, 1, 0x3fffu, 0x3fffu));
    assert(bw.ddr_cmds_data[9][1] == GGL_BCM_TCS_CMD(1, 1, 0x3fffu, 0x3fffu));
    assert(bw.ddr_cmds_data[9][2] == GGL_BCM_TCS_CMD(1, 1, 0u, 4u));

    /* Shared VCD between SH0 and MC0 clears commit bit on SH0 -> ddr_wait_bitmask == 0x6 */
    {
        struct synth_cmd_db_opts vcd_opts = opts;
        struct ggl_hfi_msg_bw_table bw_vcd;
        uint8_t cdb_vcd[1024];
        size_t len_vcd;
        vcd_opts.sh0_vcd = 1u;
        vcd_opts.mc0_vcd = 1u;
        len_vcd = build_synth_cmd_db(cdb_vcd, sizeof(cdb_vcd), &vcd_opts);
        assert(ggl_hfi_build_bw_table(cdb_vcd, len_vcd, 9u, &bw_vcd) == GGL_HFI_OK);
        assert(bw_vcd.ddr_wait_bitmask == 0x6u);
        assert((bw_vcd.ddr_cmds_data[0][0] & GGL_BCM_COMMIT_MASK) == 0u);
        assert((bw_vcd.ddr_cmds_data[0][1] & GGL_BCM_COMMIT_MASK) != 0u);
        assert((bw_vcd.ddr_cmds_data[0][2] & GGL_BCM_COMMIT_MASK) != 0u);
    }

    /* Zero unit / zero width rejected cleanly without divide-by-zero */
    {
        struct synth_cmd_db_opts zero_opts = opts;
        struct ggl_hfi_msg_bw_table bw_bad;
        uint8_t cdb_z[1024];
        size_t len_z;
        zero_opts.sh0_unit = 0u;
        len_z = build_synth_cmd_db(cdb_z, sizeof(cdb_z), &zero_opts);
        assert(ggl_hfi_build_bw_table(cdb_z, len_z, 3u, &bw_bad) == GGL_HFI_CMD_DB_ERROR);
        assert(bw_bad.header == 0u);

        zero_opts = opts;
        zero_opts.mc0_width = 0u;
        len_z = build_synth_cmd_db(cdb_z, sizeof(cdb_z), &zero_opts);
        assert(ggl_hfi_build_bw_table(cdb_z, len_z, 3u, &bw_bad) == GGL_HFI_CMD_DB_ERROR);
        assert(bw_bad.header == 0u);
    }

    /* 3. START / CORE_FW_START / GX_BW_PERF_VOTE + enqueue round-trip across ring wrap */
    assert(ggl_hfi_build_start(3u, &start_msg) == GGL_HFI_OK);
    assert(ggl_hfi_validate_packet_header((const uint32_t *)&start_msg,
                                          GGL_HFI_START_WORDS,
                                          GGL_HFI_H2F_MSG_START) == GGL_HFI_OK);
    assert(ggl_hfi_build_core_fw_start(4u, 0u, &core_msg) == GGL_HFI_OK);
    assert(ggl_hfi_validate_packet_header((const uint32_t *)&core_msg,
                                          GGL_HFI_CORE_FW_START_WORDS,
                                          GGL_HFI_H2F_MSG_CORE_FW_START) == GGL_HFI_OK);
    assert(ggl_hfi_build_gx_bw_perf_vote(5u, 1u, 1u, 1u, &vote_msg) == GGL_HFI_OK);
    assert(ggl_hfi_build_gx_bw_perf_vote(5u, 1u, GGL_SM8650_GPU_PWRLEVELS, 1u, &vote_msg) == GGL_HFI_INVALID);
    assert(ggl_hfi_build_gx_bw_perf_vote(5u, 1u, 1u, GGL_SM8650_DDR_BW_LEVELS, &vote_msg) == GGL_HFI_INVALID);

    reset_hfi();
    qhdr(0)[10] = 960u;
    qhdr(0)[11] = 960u;
    assert(ggl_hfi_enqueue(&g_io, (const uint32_t *)&bw, GGL_HFI_BW_TABLE_WORDS) == GGL_HFI_OK);
    assert(qhdr(0)[11] == ((960u + 160u) & 1023u)); /* wrapped to 96 */
    assert(ggl_hfi_enqueue(&g_io, (const uint32_t *)&perf, GGL_HFI_PERF_TABLE_WORDS) == GGL_HFI_OK);
    assert(ggl_hfi_enqueue(&g_io, (const uint32_t *)&start_msg, GGL_HFI_START_WORDS) == GGL_HFI_OK);

    /* 4. ACK & Error parser tests */
    {
        uint32_t ok_ack[5] = {
            GGL_HFI_MAKE_HDR(GGL_HFI_F2H_MSG_ACK, 5u, GGL_HFI_MSG_ACK, 7u),
            start_msg.header,
            0u,
            0x11223344u,
            0x55667788u
        };
        uint32_t err_ack[3] = {
            GGL_HFI_MAKE_HDR(GGL_HFI_F2H_MSG_ACK, 3u, GGL_HFI_MSG_ACK, 8u),
            start_msg.header,
            0xdead0001u
        };
        uint32_t fw_err[4] = {
            GGL_HFI_MAKE_HDR(GGL_HFI_F2H_MSG_ERROR, 4u, GGL_HFI_MSG_CMD, 9u),
            0x00000042u,
            0xaaaa0001u,
            0xbbbb0002u
        };
        uint32_t wrong_seq_ack[3] = {
            GGL_HFI_MAKE_HDR(GGL_HFI_F2H_MSG_ACK, 3u, GGL_HFI_MSG_ACK, 10u),
            GGL_HFI_MAKE_HDR(GGL_HFI_H2F_MSG_START, 1u, GGL_HFI_MSG_CMD, 99u),
            0u
        };
        uint32_t v1_ack[3] = {
            GGL_HFI_MAKE_HDR(GGL_HFI_F2H_MSG_ACK, 3u, GGL_HFI_MSG_ACK_V1, 11u),
            core_msg.header,
            0u
        };
        uint32_t bad_ack[3] = {
            GGL_HFI_MAKE_HDR(GGL_HFI_F2H_MSG_ACK, 4u, GGL_HFI_MSG_ACK, 12u), /* size mismatch */
            start_msg.header,
            0u
        };
        uint32_t gen7_echo_ack[3] = {
            GGL_HFI_MAKE_HDR(GGL_HFI_H2F_MSG_TABLE, 3u, GGL_HFI_MSG_ACK, 13u),
            perf_v2.header,
            0u
        };
        uint32_t foreign_id_ack[3] = {
            GGL_HFI_MAKE_HDR(99u, 3u, GGL_HFI_MSG_ACK, 14u),
            start_msg.header,
            0u
        };

        assert(ggl_hfi_parse_ack(ok_ack, 5u, start_msg.header, &ack) == GGL_HFI_OK);
        assert(ack.req_id == GGL_HFI_H2F_MSG_START && ack.req_seqnum == 3u &&
               ack.ack_seqnum == 7u && ack.error == 0u && ack.payload_dwords == 2u &&
               ack.payload[0] == 0x11223344u && ack.payload[1] == 0x55667788u);

        assert(ggl_hfi_parse_ack(gen7_echo_ack, 3u, perf_v2.header, &ack) == GGL_HFI_OK);
        assert(ack.req_id == GGL_HFI_H2F_MSG_TABLE && ack.req_seqnum == 1u && ack.error == 0u);
        assert(ggl_hfi_parse_ack(foreign_id_ack, 3u, start_msg.header, &ack) == GGL_HFI_CORRUPT);

        assert(ggl_hfi_parse_ack(v1_ack, 3u, core_msg.header, &ack) == GGL_HFI_OK);
        assert(ack.req_id == GGL_HFI_H2F_MSG_CORE_FW_START && ack.req_seqnum == 4u);

        assert(ggl_hfi_parse_ack(err_ack, 3u, start_msg.header, &ack) == GGL_HFI_FW_ERROR);
        assert(ack.error == 0xdead0001u);

        assert(ggl_hfi_parse_ack(fw_err, 4u, start_msg.header, &ack) == GGL_HFI_FW_ERROR);
        assert(ack.msg_id == GGL_HFI_F2H_MSG_ERROR && ack.error == 0x42u &&
               ack.payload_dwords == 2u && ack.payload[0] == 0xaaaa0001u);

        assert(ggl_hfi_parse_ack(wrong_seq_ack, 3u, start_msg.header, &ack) == GGL_HFI_SEQ_MISMATCH);
        assert(ggl_hfi_parse_ack(bad_ack, 3u, start_msg.header, &ack) == GGL_HFI_CORRUPT);
        assert(ggl_hfi_parse_ack(ok_ack, 2u, start_msg.header, &ack) == GGL_HFI_CORRUPT);
        assert(ggl_hfi_parse_ack(NULL, 3u, start_msg.header, &ack) == GGL_HFI_INVALID);
    }

    printf("A750 legacy HFI packets: SM8650 PERF_TABLE, BW_TABLE (SH0/MC0/ACV/CN0), START and ACK parser passed\n");
}

int main(void)
{
    test_cmd_db();
    test_ring_and_geometry();
    test_packets_and_ack();
    return 0;
}
