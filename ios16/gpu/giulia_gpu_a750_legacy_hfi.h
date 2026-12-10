/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Standalone Adreno 750v2 (0x43051401) Linux drm/msm 3-queue legacy HFI
 * wire-format, ring-queue, and SM8650 Ace 5 power/BW table foundation.
 *
 * Mirrors mainline Linux:
 *   - drivers/gpu/drm/msm/adreno/a6xx_hfi.{h,c}
 *   - drivers/gpu/drm/msm/adreno/a6xx_gmu.c
 *   - drivers/gpu/drm/msm/adreno/a7xx_catalog.c (0x43051401 / gmu_gen70900.bin)
 *   - OnePlus Ace 5 stock DTB (qcom,gpu-pwrlevels-0, qcom,bus-table-ddr,
 *     qcom,gmu-freq-table, aop_cmd_db_region@81c60000, gpu_microcode_region@9b09a000)
 *
 * Uses the `ggl_` / `GGL_` prefix so it coexists cleanly with the existing
 * 17-queue HWSCHED headers (`giulia_gpu_hfi.h`). Zero kernel dependencies;
 * safe for -nostdinc, C11, and C++17 host and kernel builds.
 */
#ifndef GIULIA_GPU_A750_LEGACY_HFI_H
#define GIULIA_GPU_A750_LEGACY_HFI_H

#include <stdint.h>
#include <stddef.h>
#include "giulia_gpu_cmd_db.h"

#if defined(__cplusplus)
#define GGL_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#else
#define GGL_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#endif

enum {
    /* SM8650 Adreno 750v2 (OnePlus Ace 5 / giulia) silicon & DT constants */
    GGL_CHIP_ID                 = 0x43051401u,
    GGL_GMU_CHIP_ID             = 0x07090100u,
    GGL_GMU_CGC_MODE            = 0x00020202u,
    GGL_ZAP_CARVEOUT_PHYS       = 0x9b09a000u,
    GGL_ZAP_CARVEOUT_BYTES      = 0x2000u,

    /* 3-queue non-HWSCHED HFI table & ring geometry (SZ_16K BO) */
    GGL_HFI_CMD_QUEUE           = 0u,
    GGL_HFI_MSG_QUEUE           = 1u,
    GGL_HFI_DBG_QUEUE           = 2u,
    GGL_HFI_QUEUES              = 3u,
    GGL_HFI_HEADER_WORDS        = 6u,
    GGL_HFI_QUEUE_HEADER_WORDS  = 12u,
    GGL_HFI_TABLE_WORDS         = 42u,        /* 6 + 3 * 12 dwords */
    GGL_HFI_RING_OFFSET         = 0x1000u,    /* Q0=+0x1000, Q1=+0x2000, Q2=+0x3000 */
    GGL_HFI_RING_BYTES          = 0x1000u,
    GGL_HFI_RING_WORDS          = 1024u,      /* SZ_4K >> 2 */
    GGL_HFI_BYTES               = 0x4000u,    /* 16 KiB total */
    GGL_HFI_QUEUE_PRIO          = 10u,
    GGL_HFI_PAD_WORD            = 0xfafafafau,

    /* HFI message types & IDs (a6xx_hfi.h) */
    GGL_HFI_MSG_CMD             = 0u,
    GGL_HFI_MSG_ACK             = 1u,
    GGL_HFI_MSG_ACK_V1          = 2u,

    GGL_HFI_H2F_MSG_BW_TABLE        = 3u,
    GGL_HFI_H2F_MSG_PERF_TABLE      = 4u,
    GGL_HFI_H2F_MSG_START           = 10u,
    GGL_HFI_H2F_MSG_CORE_FW_START   = 14u,
    GGL_HFI_H2F_MSG_TABLE           = 15u,
    GGL_HFI_H2F_MSG_GX_BW_PERF_VOTE = 30u,
    GGL_HFI_F2H_MSG_ERROR           = 100u,
    GGL_HFI_F2H_MSG_ACK             = 126u,

    /* Fixed wire sizes in dwords */
    GGL_HFI_PERF_TABLE_MAX_GX   = 16u,
    GGL_HFI_PERF_TABLE_MAX_CX   = 4u,
    GGL_HFI_PERF_TABLE_WORDS    = 59u,        /* 1 + 2 + 16*3 + 4*2 (ID 4 legacy) */
    GGL_HFI_TABLE_GPU_PERF      = 1u,         /* HFI_TABLE_GPU_PERF for ID 15 */
    GGL_HFI_PERF_TABLE_V2_WORDS = 52u,        /* 1 + 2 + (2+13*3) + (2+3*2) (ID 15 v2.6.1+) */
    GGL_GMU_HFI_VER_TABLE_V2    = 0x20060001u,/* HFI v2.6.1+ uses H2F_MSG_TABLE (15) */
    GGL_HFI_BW_TABLE_MAX_CNOC   = 6u,
    GGL_HFI_BW_TABLE_MAX_DDR    = 8u,
    GGL_HFI_BW_TABLE_MAX_LVLS   = 16u,
    GGL_HFI_BW_TABLE_WORDS      = 160u,       /* 1 + 5 + 6 + 12 + 8 + 128 */
    GGL_HFI_START_WORDS         = 1u,
    GGL_HFI_CORE_FW_START_WORDS = 2u,
    GGL_HFI_PERF_VOTE_WORDS     = 4u,
    GGL_HFI_ACK_MIN_WORDS       = 3u,
    GGL_HFI_ACK_MAX_PAYLOAD     = 16u,
    GGL_HFI_ACK_MAX_WORDS       = 19u,

    /* Exact SM8650 Ace 5 table counts (including index 0 = off) */
    GGL_SM8650_GPU_PWRLEVELS    = 13u,        /* off + 12 pwrlevels (231..903 MHz) */
    GGL_SM8650_GMU_PWRLEVELS    = 3u,         /* off + 260 MHz + 625 MHz */
    GGL_SM8650_DDR_BW_LEVELS    = 10u,        /* off + 9 DDR bandwidth tiers */

    /* A750v2 BCM bus widths & ACV perfmode threshold (a7xx_catalog.c) */
    GGL_A750_SH0_BUSWIDTH       = 16u,
    GGL_A750_MC0_BUSWIDTH       = 4u,
    GGL_A750_ACV_PERFMODE_BIT   = (1u << 2),
    GGL_A750_ACV_PERFMODE_BW    = 10687500u,  /* kBps */

    /* BCM TCS command bit masks (include/soc/qcom/tcs.h) */
    GGL_BCM_COMMIT_MASK         = (1u << 30),
    GGL_BCM_VALID_MASK          = (1u << 29),
    GGL_BCM_VOTE_MASK           = 0x3fffu,

    /* Status / error codes */
    GGL_HFI_OK                  = 0,
    GGL_HFI_EMPTY               = 1,
    GGL_HFI_FULL                = 2,
    GGL_HFI_INVALID             = 3,
    GGL_HFI_CORRUPT             = 4,
    GGL_HFI_OVERFLOW            = 5,
    GGL_HFI_SEQ_MISMATCH        = 6,
    GGL_HFI_FW_ERROR            = 7,
    GGL_HFI_CMD_DB_ERROR        = 8
};

#define GGL_HFI_MAKE_HDR(id, dwords, type, seqnum) \
    ((((uint32_t)(seqnum) & 0xfffu) << 20) |       \
     (((uint32_t)(type) & 0xfu) << 16) |           \
     (((uint32_t)(dwords) & 0xffu) << 8) |         \
     ((uint32_t)(id) & 0xffu))

#define GGL_HFI_HDR_ID(hdr)     ((uint32_t)(hdr) & 0xffu)
#define GGL_HFI_HDR_SIZE(hdr)   (((uint32_t)(hdr) >> 8) & 0xffu)
#define GGL_HFI_HDR_TYPE(hdr)   (((uint32_t)(hdr) >> 16) & 0xfu)
#define GGL_HFI_HDR_SEQNUM(hdr) (((uint32_t)(hdr) >> 20) & 0xfffu)

#define GGL_BCM_TCS_CMD(commit, valid, vote_x, vote_y) \
    (((uint32_t)((commit) ? 1u : 0u) << 30) |          \
     ((uint32_t)((valid) ? 1u : 0u) << 29) |           \
     (((uint32_t)(vote_x) & 0x3fffu) << 14) |          \
     ((uint32_t)(vote_y) & 0x3fffu))

typedef void (*ggl_barrier_fn)(void *);

struct ggl_hfi_io {
    volatile uint32_t *words;
    size_t             bytes;
    uint32_t           iova;
    void              *cookie;
    ggl_barrier_fn     barrier;
    uint32_t           seqnum;
};

struct ggl_sm8650_pwrlevel {
    uint32_t freq_khz;
    uint16_t arc_level;
    uint8_t  bus_idx;
    uint8_t  bus_min;
    uint8_t  bus_max;
    uint8_t  reserved[3];
    uint32_t acd_level;
};

struct ggl_sm8650_gmu_level {
    uint32_t freq_khz;
    uint16_t arc_level;
    uint16_t reserved;
};

struct ggl_hfi_perf_gx_level {
    uint32_t vote;
    uint32_t acd;
    uint32_t freq_khz;
};

struct ggl_hfi_perf_cx_level {
    uint32_t vote;
    uint32_t freq_khz;
};

struct ggl_hfi_msg_perf_table {
    uint32_t                     header;
    uint32_t                     num_gpu_levels;
    uint32_t                     num_gmu_levels;
    struct ggl_hfi_perf_gx_level gx_votes[GGL_HFI_PERF_TABLE_MAX_GX];
    struct ggl_hfi_perf_cx_level cx_votes[GGL_HFI_PERF_TABLE_MAX_CX];
};

/* HFI v2.6.1+ H2F_MSG_TABLE (ID 15, type=HFI_TABLE_GPU_PERF) used by SM8650
 * gmu_gen70900.bin (GMU_VERSION_HFI=0x20060001, adreno_gen7_hfi.c:722). */
struct ggl_hfi_msg_perf_table_v2 {
    uint32_t                     header;
    uint32_t                     version;
    uint32_t                     type;
    uint32_t                     gx_count;
    uint32_t                     gx_stride;
    struct ggl_hfi_perf_gx_level gx_votes[GGL_SM8650_GPU_PWRLEVELS];
    uint32_t                     cx_count;
    uint32_t                     cx_stride;
    struct ggl_hfi_perf_cx_level cx_votes[GGL_SM8650_GMU_PWRLEVELS];
};

struct ggl_hfi_msg_bw_table {
    uint32_t header;
    uint32_t bw_level_num;
    uint32_t cnoc_cmds_num;
    uint32_t ddr_cmds_num;
    uint32_t cnoc_wait_bitmask;
    uint32_t ddr_wait_bitmask;
    uint32_t cnoc_cmds_addrs[GGL_HFI_BW_TABLE_MAX_CNOC];
    uint32_t cnoc_cmds_data[2][GGL_HFI_BW_TABLE_MAX_CNOC];
    uint32_t ddr_cmds_addrs[GGL_HFI_BW_TABLE_MAX_DDR];
    uint32_t ddr_cmds_data[GGL_HFI_BW_TABLE_MAX_LVLS][GGL_HFI_BW_TABLE_MAX_DDR];
};

struct ggl_hfi_msg_start {
    uint32_t header;
};

struct ggl_hfi_msg_core_fw_start {
    uint32_t header;
    uint32_t handle;
};

struct ggl_hfi_msg_gx_bw_perf_vote {
    uint32_t header;
    uint32_t ack_type;
    uint32_t freq_idx;
    uint32_t bw_idx;
};

struct ggl_hfi_ack {
    uint32_t header;
    uint32_t msg_id;
    uint32_t msg_type;
    uint32_t dwords;
    uint32_t ack_seqnum;
    uint32_t ret_header;
    uint32_t req_id;
    uint32_t req_seqnum;
    uint32_t error;
    uint32_t payload_dwords;
    uint32_t payload[GGL_HFI_ACK_MAX_PAYLOAD];
};

GGL_STATIC_ASSERT(sizeof(struct ggl_hfi_msg_perf_table) == GGL_HFI_PERF_TABLE_WORDS * 4u,
                  "perf table wire size must be 59 dwords");
GGL_STATIC_ASSERT(sizeof(struct ggl_hfi_msg_perf_table_v2) == GGL_HFI_PERF_TABLE_V2_WORDS * 4u,
                  "perf table v2 wire size must be 52 dwords");
GGL_STATIC_ASSERT(sizeof(struct ggl_hfi_msg_bw_table) == GGL_HFI_BW_TABLE_WORDS * 4u,
                  "bw table wire size must be 160 dwords");
GGL_STATIC_ASSERT(sizeof(struct ggl_hfi_msg_start) == GGL_HFI_START_WORDS * 4u,
                  "start msg wire size must be 1 dword");
GGL_STATIC_ASSERT(sizeof(struct ggl_hfi_msg_core_fw_start) == GGL_HFI_CORE_FW_START_WORDS * 4u,
                  "core fw start msg wire size must be 2 dwords");
GGL_STATIC_ASSERT(sizeof(struct ggl_hfi_msg_gx_bw_perf_vote) == GGL_HFI_PERF_VOTE_WORDS * 4u,
                  "gx bw perf vote wire size must be 4 dwords");

/* Exact OnePlus Ace 5 stock DTB qcom,gpu-pwrlevels-0 (ascending, index 0 = off). */
static inline const struct ggl_sm8650_pwrlevel *ggl_sm8650_gpu_pwrlevels(void)
{
    static const struct ggl_sm8650_pwrlevel levels[GGL_SM8650_GPU_PWRLEVELS] = {
        {      0u, 0x000u, 0u, 0u, 0u, { 0u, 0u, 0u }, 0xffffffffu },
        { 231000u, 0x034u, 1u, 1u, 1u, { 0u, 0u, 0u }, 0xc82f5ffdu },
        { 310000u, 0x038u, 1u, 1u, 3u, { 0u, 0u, 0u }, 0xc82c5ffdu },
        { 366000u, 0x03cu, 3u, 1u, 3u, { 0u, 0u, 0u }, 0xc02e5ffdu },
        { 422000u, 0x040u, 5u, 1u, 5u, { 0u, 0u, 0u }, 0xc02d5ffdu },
        { 500000u, 0x050u, 5u, 1u, 5u, { 0u, 0u, 0u }, 0xc02a5ffdu },
        { 578000u, 0x080u, 5u, 2u, 7u, { 0u, 0u, 0u }, 0x882c5ffdu },
        { 629000u, 0x090u, 6u, 3u, 7u, { 0u, 0u, 0u }, 0x882a5ffdu },
        { 680000u, 0x0c0u, 7u, 5u, 9u, { 0u, 0u, 0u }, 0x882a5ffdu },
        { 720000u, 0x0e0u, 7u, 6u, 9u, { 0u, 0u, 0u }, 0x882a5ffdu },
        { 770000u, 0x100u, 7u, 6u, 9u, { 0u, 0u, 0u }, 0x882a5ffdu },
        { 834000u, 0x140u, 8u, 7u, 9u, { 0u, 0u, 0u }, 0x882a5ffdu },
        { 903000u, 0x180u, 9u, 9u, 9u, { 0u, 0u, 0u }, 0x882a5ffdu }
    };
    return levels;
}

/* Exact OnePlus Ace 5 stock DTB qcom,gmu-freq-table (ascending, index 0 = off). */
static inline const struct ggl_sm8650_gmu_level *ggl_sm8650_gmu_pwrlevels(void)
{
    static const struct ggl_sm8650_gmu_level levels[GGL_SM8650_GMU_PWRLEVELS] = {
        {      0u, 0x000u, 0u },
        { 260000u, 0x040u, 0u },
        { 625000u, 0x080u, 0u }
    };
    return levels;
}

/* Exact OnePlus Ace 5 stock DTB qcom,bus-table-ddr (kBps, 10 levels). */
static inline const uint32_t *ggl_sm8650_ddr_bw_table_kbps(void)
{
    static const uint32_t bw[GGL_SM8650_DDR_BW_LEVELS] = {
               0u,
         2136718u,
         3000000u,
         6074218u,
         6671875u,
         8171875u,
        10687500u,
        12449218u,
        14398437u,
        16500000u
    };
    return bw;
}

static inline uint32_t ggl_hfi_next_seqnum(uint32_t *seqnum)
{
    uint32_t next;
    if (!seqnum)
        return 0u;
    next = (*seqnum + 1u) % 0xfffu;
    if (next == 0u)
        next = 1u;
    *seqnum = next;
    return next;
}

static inline int ggl_hfi_init(void *memory, size_t bytes, uint32_t iova)
{
    uint32_t *w = (uint32_t *)memory;
    unsigned i, q;

    if (!w || ((uintptr_t)w & 3u) || bytes < (size_t)GGL_HFI_BYTES ||
        (iova & 4095u) || iova > UINT32_MAX - (uint32_t)GGL_HFI_BYTES)
        return GGL_HFI_INVALID;

    for (i = 0u; i < (unsigned)(GGL_HFI_BYTES / 4u); ++i)
        w[i] = 0u;

    w[0] = 0u;
    w[1] = (uint32_t)GGL_HFI_TABLE_WORDS;
    w[2] = (uint32_t)GGL_HFI_HEADER_WORDS;
    w[3] = (uint32_t)GGL_HFI_QUEUE_HEADER_WORDS;
    w[4] = (uint32_t)GGL_HFI_QUEUES;
    w[5] = (uint32_t)GGL_HFI_QUEUES;

    for (q = 0u; q < (unsigned)GGL_HFI_QUEUES; ++q) {
        uint32_t *h = w + GGL_HFI_HEADER_WORDS + q * GGL_HFI_QUEUE_HEADER_WORDS;
        h[0]  = 1u;
        h[1]  = iova + (uint32_t)GGL_HFI_RING_OFFSET + q * (uint32_t)GGL_HFI_RING_BYTES;
        h[2]  = ((uint32_t)GGL_HFI_QUEUE_PRIO << 8) | q;
        h[3]  = (uint32_t)GGL_HFI_RING_WORDS;
        h[4]  = 0u;
        h[5]  = 0u;
        h[6]  = 1u; /* rx_watermark */
        h[7]  = 1u; /* tx_watermark */
        h[8]  = 1u; /* rx_request */
        h[9]  = 0u; /* tx_request */
        h[10] = 0u; /* read_index */
        h[11] = 0u; /* write_index */
    }
    return GGL_HFI_OK;
}

static inline int ggl_hfi_queue_check(const struct ggl_hfi_io *io, uint32_t q,
                                      volatile uint32_t **header_out,
                                      volatile uint32_t **ring_out,
                                      uint32_t *read_out, uint32_t *write_out)
{
    volatile uint32_t *p, *h;
    uint32_t r, w;

    if (!io || !io->words || ((uintptr_t)io->words & 3u) ||
        io->bytes < (size_t)GGL_HFI_BYTES || !io->barrier ||
        q >= (uint32_t)GGL_HFI_QUEUES || (io->iova & 4095u) ||
        io->iova > UINT32_MAX - (uint32_t)GGL_HFI_BYTES ||
        !header_out || !ring_out || !read_out || !write_out)
        return GGL_HFI_INVALID;

    p = io->words;
    h = p + GGL_HFI_HEADER_WORDS + q * GGL_HFI_QUEUE_HEADER_WORDS;

    if (p[0] != 0u ||
        p[1] != (uint32_t)GGL_HFI_TABLE_WORDS ||
        p[2] != (uint32_t)GGL_HFI_HEADER_WORDS ||
        p[3] != (uint32_t)GGL_HFI_QUEUE_HEADER_WORDS ||
        p[4] != (uint32_t)GGL_HFI_QUEUES ||
        p[5] != (uint32_t)GGL_HFI_QUEUES ||
        h[0] != 1u ||
        h[1] != io->iova + (uint32_t)GGL_HFI_RING_OFFSET + q * (uint32_t)GGL_HFI_RING_BYTES ||
        h[2] != (((uint32_t)GGL_HFI_QUEUE_PRIO << 8) | q) ||
        h[3] != (uint32_t)GGL_HFI_RING_WORDS ||
        h[4] != 0u)
        return GGL_HFI_CORRUPT;

    r = h[10];
    w = h[11];
    if (r >= (uint32_t)GGL_HFI_RING_WORDS ||
        w >= (uint32_t)GGL_HFI_RING_WORDS ||
        ((r | w) & 3u) != 0u)
        return GGL_HFI_CORRUPT;

    io->barrier(io->cookie);
    *header_out = h;
    *ring_out = p + (GGL_HFI_RING_OFFSET / 4u) + q * GGL_HFI_RING_WORDS;
    *read_out = r;
    *write_out = w;
    return GGL_HFI_OK;
}

static inline int ggl_hfi_validate_packet_header(const uint32_t *pkt, uint32_t dwords,
                                                 uint32_t expected_id)
{
    uint32_t hdr;
    if (!pkt || dwords == 0u || dwords > 255u)
        return GGL_HFI_INVALID;
    hdr = pkt[0];
    if (GGL_HFI_HDR_SIZE(hdr) != dwords)
        return GGL_HFI_INVALID;
    if (expected_id <= 0xffu && GGL_HFI_HDR_ID(hdr) != expected_id)
        return GGL_HFI_INVALID;
    return GGL_HFI_OK;
}

static inline int ggl_hfi_enqueue(const struct ggl_hfi_io *io,
                                  const uint32_t *msg, uint32_t dwords)
{
    volatile uint32_t *h, *ring;
    uint32_t r, w, padded, free_words, i;
    int rc;

    if (!msg || dwords == 0u || dwords > 255u || GGL_HFI_HDR_SIZE(msg[0]) != dwords)
        return GGL_HFI_INVALID;

    rc = ggl_hfi_queue_check(io, (uint32_t)GGL_HFI_CMD_QUEUE, &h, &ring, &r, &w);
    if (rc != GGL_HFI_OK)
        return rc;

    padded = (dwords + 3u) & ~3u;
    free_words = (r - w - 1u) & ((uint32_t)GGL_HFI_RING_WORDS - 1u);
    if (free_words < padded)
        return GGL_HFI_FULL;

    for (i = 0u; i < padded; ++i)
        ring[(w + i) & ((uint32_t)GGL_HFI_RING_WORDS - 1u)] =
            (i < dwords) ? msg[i] : (uint32_t)GGL_HFI_PAD_WORD;

    io->barrier(io->cookie);
    h[11] = (w + padded) & ((uint32_t)GGL_HFI_RING_WORDS - 1u);
    io->barrier(io->cookie);
    return GGL_HFI_OK;
}

static inline int ggl_hfi_dequeue(const struct ggl_hfi_io *io, uint32_t q,
                                  uint32_t *out, uint32_t cap_dwords,
                                  uint32_t *out_dwords)
{
    volatile uint32_t *h, *ring;
    uint32_t r, w, n, padded, avail, i;
    int rc;

    if (!out_dwords)
        return GGL_HFI_INVALID;
    *out_dwords = 0u;
    if (!out || (q != (uint32_t)GGL_HFI_MSG_QUEUE && q != (uint32_t)GGL_HFI_DBG_QUEUE))
        return GGL_HFI_INVALID;

    rc = ggl_hfi_queue_check(io, q, &h, &ring, &r, &w);
    if (rc != GGL_HFI_OK)
        return rc;

    if (r == w)
        return GGL_HFI_EMPTY;

    n = GGL_HFI_HDR_SIZE(ring[r]);
    padded = (n + 3u) & ~3u;
    avail = (w - r) & ((uint32_t)GGL_HFI_RING_WORDS - 1u);
    if (n == 0u || padded > avail)
        return GGL_HFI_CORRUPT;
    if (n > cap_dwords)
        return GGL_HFI_OVERFLOW;

    for (i = 0u; i < n; ++i)
        out[i] = ring[(r + i) & ((uint32_t)GGL_HFI_RING_WORDS - 1u)];

    io->barrier(io->cookie);
    h[10] = (r + padded) & ((uint32_t)GGL_HFI_RING_WORDS - 1u);
    io->barrier(io->cookie);
    *out_dwords = n;
    return GGL_HFI_OK;
}

/* Match Linux a6xx_gmu_rpmh_arc_index() */
static inline int ggl_arc_find_index(const struct gg_cmd_db_arc *arc,
                                     uint16_t level, int clamp_high,
                                     uint32_t *idx_out)
{
    uint32_t j;
    if (!arc || !arc->count || !idx_out)
        return GGL_HFI_INVALID;
    for (j = 0u; j < arc->count; ++j) {
        if (arc->levels[j] >= level) {
            *idx_out = j;
            return GGL_HFI_OK;
        }
    }
    if (clamp_high) {
        *idx_out = arc->count - 1u;
        return GGL_HFI_OK;
    }
    return GGL_HFI_CMD_DB_ERROR;
}

static inline int ggl_arc_encode_vote(const struct gg_cmd_db_arc *pri,
                                      const struct gg_cmd_db_arc *sec,
                                      uint16_t level, uint32_t *vote_out)
{
    uint32_t pindex = 0u, sindex = 0u;
    int rc;

    if (!pri || !sec || !vote_out)
        return GGL_HFI_INVALID;
    if (level == 0u) {
        *vote_out = 0u;
        return GGL_HFI_OK;
    }
    rc = ggl_arc_find_index(pri, level, 0, &pindex);
    if (rc != GGL_HFI_OK)
        return rc;
    rc = ggl_arc_find_index(sec, pri->levels[pindex], 1, &sindex);
    if (rc != GGL_HFI_OK)
        return rc;

    *vote_out = (((uint32_t)pri->levels[pindex] & 0xffffu) << 16) |
                ((sindex & 0xffu) << 8) |
                (pindex & 0xffu);
    return GGL_HFI_OK;
}

static inline int ggl_hfi_build_perf_table(const void *cmd_db, size_t cmd_db_len,
                                           uint32_t seqnum,
                                           struct ggl_hfi_msg_perf_table *out)
{
    struct gg_cmd_db_arc gfx, mx, cx, gmxc;
    const struct gg_cmd_db_arc *gx_sec;
    const struct ggl_sm8650_pwrlevel *gpu_lvls = ggl_sm8650_gpu_pwrlevels();
    const struct ggl_sm8650_gmu_level *gmu_lvls = ggl_sm8650_gmu_pwrlevels();
    uint32_t i;
    int rc;

    if (!cmd_db || !out)
        return GGL_HFI_INVALID;

    out->header = 0u;
    out->num_gpu_levels = 0u;
    out->num_gmu_levels = 0u;
    for (i = 0u; i < (uint32_t)GGL_HFI_PERF_TABLE_MAX_GX; ++i) {
        out->gx_votes[i].vote = 0u;
        out->gx_votes[i].acd = 0u;
        out->gx_votes[i].freq_khz = 0u;
    }
    for (i = 0u; i < (uint32_t)GGL_HFI_PERF_TABLE_MAX_CX; ++i) {
        out->cx_votes[i].vote = 0u;
        out->cx_votes[i].freq_khz = 0u;
    }

    if (gg_cmd_db_read_arc(cmd_db, cmd_db_len, "gfx.lvl", &gfx) != GG_CMD_DB_OK ||
        gg_cmd_db_read_arc(cmd_db, cmd_db_len, "mx.lvl", &mx) != GG_CMD_DB_OK ||
        gg_cmd_db_read_arc(cmd_db, cmd_db_len, "cx.lvl", &cx) != GG_CMD_DB_OK)
        return GGL_HFI_CMD_DB_ERROR;

    /* Match Linux a6xx_gmu.c: prefer gmxc.lvl over mx.lvl when present. */
    gx_sec = (gg_cmd_db_read_arc(cmd_db, cmd_db_len, "gmxc.lvl", &gmxc) == GG_CMD_DB_OK)
             ? &gmxc : &mx;

    out->num_gpu_levels = (uint32_t)GGL_SM8650_GPU_PWRLEVELS;
    out->num_gmu_levels = (uint32_t)GGL_SM8650_GMU_PWRLEVELS;

    for (i = 0u; i < (uint32_t)GGL_SM8650_GPU_PWRLEVELS; ++i) {
        uint32_t vote = 0u;
        rc = ggl_arc_encode_vote(&gfx, gx_sec, gpu_lvls[i].arc_level, &vote);
        if (rc != GGL_HFI_OK)
            return rc;
        out->gx_votes[i].vote = vote;
        out->gx_votes[i].acd = 0xffffffffu; /* matches Linux a6xx_hfi_send_perf_table() */
        out->gx_votes[i].freq_khz = gpu_lvls[i].freq_khz;
    }

    for (i = 0u; i < (uint32_t)GGL_SM8650_GMU_PWRLEVELS; ++i) {
        uint32_t vote = 0u;
        rc = ggl_arc_encode_vote(&cx, &mx, gmu_lvls[i].arc_level, &vote);
        if (rc != GGL_HFI_OK)
            return rc;
        out->cx_votes[i].vote = vote;
        out->cx_votes[i].freq_khz = gmu_lvls[i].freq_khz;
    }

    out->header = GGL_HFI_MAKE_HDR(GGL_HFI_H2F_MSG_PERF_TABLE,
                                   GGL_HFI_PERF_TABLE_WORDS,
                                   GGL_HFI_MSG_CMD, seqnum);
    return GGL_HFI_OK;
}

static inline int ggl_hfi_build_perf_table_v2(const void *cmd_db, size_t cmd_db_len,
                                              uint32_t seqnum,
                                              struct ggl_hfi_msg_perf_table_v2 *out)
{
    struct ggl_hfi_msg_perf_table legacy;
    uint32_t i;
    int rc;

    if (!cmd_db || !out)
        return GGL_HFI_INVALID;

    out->header = 0u;
    out->version = 0u;
    out->type = 0u;
    out->gx_count = 0u;
    out->gx_stride = 0u;
    out->cx_count = 0u;
    out->cx_stride = 0u;
    for (i = 0u; i < (uint32_t)GGL_SM8650_GPU_PWRLEVELS; ++i) {
        out->gx_votes[i].vote = 0u;
        out->gx_votes[i].acd = 0u;
        out->gx_votes[i].freq_khz = 0u;
    }
    for (i = 0u; i < (uint32_t)GGL_SM8650_GMU_PWRLEVELS; ++i) {
        out->cx_votes[i].vote = 0u;
        out->cx_votes[i].freq_khz = 0u;
    }

    rc = ggl_hfi_build_perf_table(cmd_db, cmd_db_len, seqnum, &legacy);
    if (rc != GGL_HFI_OK)
        return rc;

    out->version = 0u;
    out->type = (uint32_t)GGL_HFI_TABLE_GPU_PERF;
    out->gx_count = (uint32_t)GGL_SM8650_GPU_PWRLEVELS;
    out->gx_stride = (uint32_t)(sizeof(struct ggl_hfi_perf_gx_level) / 4u);
    for (i = 0u; i < (uint32_t)GGL_SM8650_GPU_PWRLEVELS; ++i)
        out->gx_votes[i] = legacy.gx_votes[i];

    out->cx_count = (uint32_t)GGL_SM8650_GMU_PWRLEVELS;
    out->cx_stride = (uint32_t)(sizeof(struct ggl_hfi_perf_cx_level) / 4u);
    for (i = 0u; i < (uint32_t)GGL_SM8650_GMU_PWRLEVELS; ++i)
        out->cx_votes[i] = legacy.cx_votes[i];

    out->header = GGL_HFI_MAKE_HDR(GGL_HFI_H2F_MSG_TABLE,
                                   GGL_HFI_PERF_TABLE_V2_WORDS,
                                   GGL_HFI_MSG_CMD, seqnum);
    return GGL_HFI_OK;
}

static inline int ggl_hfi_build_bw_table(const void *cmd_db, size_t cmd_db_len,
                                         uint32_t seqnum,
                                         struct ggl_hfi_msg_bw_table *out)
{
    struct gg_cmd_db_bcm ddr_bcms[3];
    struct gg_cmd_db_bcm cn0;
    const uint32_t buswidths[3] = {
        (uint32_t)GGL_A750_SH0_BUSWIDTH,
        (uint32_t)GGL_A750_MC0_BUSWIDTH,
        0u /* ACV is fixed */
    };
    const uint32_t *bw_table = ggl_sm8650_ddr_bw_table_kbps();
    uint32_t i, j;

    if (!cmd_db || !out)
        return GGL_HFI_INVALID;

    out->header = 0u;
    out->bw_level_num = 0u;
    out->cnoc_cmds_num = 0u;
    out->ddr_cmds_num = 0u;
    out->cnoc_wait_bitmask = 0u;
    out->ddr_wait_bitmask = 0u;
    for (i = 0u; i < (uint32_t)GGL_HFI_BW_TABLE_MAX_CNOC; ++i) {
        out->cnoc_cmds_addrs[i] = 0u;
        out->cnoc_cmds_data[0][i] = 0u;
        out->cnoc_cmds_data[1][i] = 0u;
    }
    for (i = 0u; i < (uint32_t)GGL_HFI_BW_TABLE_MAX_DDR; ++i)
        out->ddr_cmds_addrs[i] = 0u;
    for (i = 0u; i < (uint32_t)GGL_HFI_BW_TABLE_MAX_LVLS; ++i)
        for (j = 0u; j < (uint32_t)GGL_HFI_BW_TABLE_MAX_DDR; ++j)
            out->ddr_cmds_data[i][j] = 0u;

    if (gg_cmd_db_read_bcm(cmd_db, cmd_db_len, "SH0", &ddr_bcms[0]) != GG_CMD_DB_OK ||
        gg_cmd_db_read_bcm(cmd_db, cmd_db_len, "MC0", &ddr_bcms[1]) != GG_CMD_DB_OK ||
        gg_cmd_db_read_bcm(cmd_db, cmd_db_len, "ACV", &ddr_bcms[2]) != GG_CMD_DB_OK ||
        gg_cmd_db_read_bcm(cmd_db, cmd_db_len, "CN0", &cn0) != GG_CMD_DB_OK)
        return GGL_HFI_CMD_DB_ERROR;

    if (ddr_bcms[0].unit == 0u || ddr_bcms[0].width == 0u ||
        ddr_bcms[1].unit == 0u || ddr_bcms[1].width == 0u)
        return GGL_HFI_CMD_DB_ERROR;

    out->bw_level_num = (uint32_t)GGL_SM8650_DDR_BW_LEVELS;
    out->ddr_cmds_num = 3u;
    out->ddr_cmds_addrs[0] = ddr_bcms[0].addr;
    out->ddr_cmds_addrs[1] = ddr_bcms[1].addr;
    out->ddr_cmds_addrs[2] = ddr_bcms[2].addr;

    for (i = 0u; i < (uint32_t)GGL_SM8650_DDR_BW_LEVELS; ++i) {
        uint32_t bw = bw_table[i];
        for (j = 0u; j < 3u; ++j) {
            int commit = (j == 2u) || (ddr_bcms[j].vcd != ddr_bcms[j + 1u].vcd);
            if (bw == 0u) {
                out->ddr_cmds_data[i][j] = GGL_BCM_TCS_CMD(commit, 0, 0u, 0u);
                continue;
            }
            if (j == 2u) {
                /* ACV fixed BCM: BIT(2) enabled at >= 10687500 kBps (a7xx_catalog.c) */
                uint32_t perfmode = (bw >= (uint32_t)GGL_A750_ACV_PERFMODE_BW)
                                    ? (uint32_t)GGL_A750_ACV_PERFMODE_BIT : 0u;
                out->ddr_cmds_data[i][j] = GGL_BCM_TCS_CMD(commit, 1, 0u, perfmode);
                continue;
            }
            {
                uint64_t peak = ((uint64_t)bw * (uint64_t)ddr_bcms[j].width) /
                                (uint64_t)buswidths[j];
                uint32_t vote;
                peak = (peak * 1000ULL) / (uint64_t)ddr_bcms[j].unit;
                if (peak < 1ULL)
                    vote = 1u;
                else if (peak > (uint64_t)GGL_BCM_VOTE_MASK)
                    vote = (uint32_t)GGL_BCM_VOTE_MASK;
                else
                    vote = (uint32_t)peak;
                /* A7xx GMU votes on both X and Y channels */
                out->ddr_cmds_data[i][j] = GGL_BCM_TCS_CMD(commit, 1, vote, vote);
            }
        }
    }

    for (j = 0u; j < out->ddr_cmds_num; ++j) {
        if ((out->ddr_cmds_data[0][j] & (uint32_t)GGL_BCM_COMMIT_MASK) != 0u)
            out->ddr_wait_bitmask |= (1u << j);
    }

    out->cnoc_cmds_num = 1u;
    out->cnoc_cmds_addrs[0] = cn0.addr;
    out->cnoc_cmds_data[0][0] = GGL_BCM_TCS_CMD(1, 0, 0u, 0u);
    out->cnoc_cmds_data[1][0] = GGL_BCM_TCS_CMD(1, 1, 0u, 1u);
    out->cnoc_wait_bitmask = 1u;

    out->header = GGL_HFI_MAKE_HDR(GGL_HFI_H2F_MSG_BW_TABLE,
                                   GGL_HFI_BW_TABLE_WORDS,
                                   GGL_HFI_MSG_CMD, seqnum);
    return GGL_HFI_OK;
}

static inline int ggl_hfi_build_start(uint32_t seqnum, struct ggl_hfi_msg_start *out)
{
    if (!out)
        return GGL_HFI_INVALID;
    out->header = GGL_HFI_MAKE_HDR(GGL_HFI_H2F_MSG_START,
                                   GGL_HFI_START_WORDS,
                                   GGL_HFI_MSG_CMD, seqnum);
    return GGL_HFI_OK;
}

static inline int ggl_hfi_build_core_fw_start(uint32_t seqnum, uint32_t handle,
                                              struct ggl_hfi_msg_core_fw_start *out)
{
    if (!out)
        return GGL_HFI_INVALID;
    out->header = GGL_HFI_MAKE_HDR(GGL_HFI_H2F_MSG_CORE_FW_START,
                                   GGL_HFI_CORE_FW_START_WORDS,
                                   GGL_HFI_MSG_CMD, seqnum);
    out->handle = handle;
    return GGL_HFI_OK;
}

static inline int ggl_hfi_build_gx_bw_perf_vote(uint32_t seqnum, uint32_t ack_type,
                                                uint32_t freq_idx, uint32_t bw_idx,
                                                struct ggl_hfi_msg_gx_bw_perf_vote *out)
{
    if (!out || freq_idx >= (uint32_t)GGL_SM8650_GPU_PWRLEVELS ||
        bw_idx >= (uint32_t)GGL_SM8650_DDR_BW_LEVELS)
        return GGL_HFI_INVALID;
    out->header = GGL_HFI_MAKE_HDR(GGL_HFI_H2F_MSG_GX_BW_PERF_VOTE,
                                   GGL_HFI_PERF_VOTE_WORDS,
                                   GGL_HFI_MSG_CMD, seqnum);
    out->ack_type = ack_type;
    out->freq_idx = freq_idx;
    out->bw_idx = bw_idx;
    return GGL_HFI_OK;
}

static inline int ggl_hfi_parse_ack(const uint32_t *pkt, uint32_t dwords,
                                    uint32_t expected_req_hdr,
                                    struct ggl_hfi_ack *out)
{
    uint32_t hdr, id, type, i;

    if (!pkt || !out)
        return GGL_HFI_INVALID;

    out->header = 0u;
    out->msg_id = 0u;
    out->msg_type = 0u;
    out->dwords = 0u;
    out->ack_seqnum = 0u;
    out->ret_header = 0u;
    out->req_id = 0u;
    out->req_seqnum = 0u;
    out->error = 0u;
    out->payload_dwords = 0u;
    for (i = 0u; i < (uint32_t)GGL_HFI_ACK_MAX_PAYLOAD; ++i)
        out->payload[i] = 0u;

    if (dwords < 2u || dwords > (uint32_t)GGL_HFI_ACK_MAX_WORDS)
        return GGL_HFI_CORRUPT;

    hdr = pkt[0];
    if (GGL_HFI_HDR_SIZE(hdr) != dwords)
        return GGL_HFI_CORRUPT;

    id = GGL_HFI_HDR_ID(hdr);
    type = GGL_HFI_HDR_TYPE(hdr);

    out->header = hdr;
    out->msg_id = id;
    out->msg_type = type;
    out->dwords = dwords;
    out->ack_seqnum = GGL_HFI_HDR_SEQNUM(hdr);

    if (id == (uint32_t)GGL_HFI_F2H_MSG_ERROR) {
        out->error = pkt[1];
        for (i = 2u; i < dwords && (i - 2u) < (uint32_t)GGL_HFI_ACK_MAX_PAYLOAD; ++i) {
            out->payload[i - 2u] = pkt[i];
            out->payload_dwords++;
        }
        return GGL_HFI_FW_ERROR;
    }

    /* Gen7 HFI v2.6.1+ (gmu_gen70900.bin) sets type=HFI_MSG_ACK and either
     * id=HFI_F2H_MSG_ACK (126) or echoes the request ID from pkt[1]. */
    if (dwords < (uint32_t)GGL_HFI_ACK_MIN_WORDS ||
        (type != (uint32_t)GGL_HFI_MSG_ACK && type != (uint32_t)GGL_HFI_MSG_ACK_V1) ||
        (id != (uint32_t)GGL_HFI_F2H_MSG_ACK && id != GGL_HFI_HDR_ID(pkt[1])))
        return GGL_HFI_CORRUPT;

    out->ret_header = pkt[1];
    out->req_id = GGL_HFI_HDR_ID(pkt[1]);
    out->req_seqnum = GGL_HFI_HDR_SEQNUM(pkt[1]);
    out->error = pkt[2];
    out->payload_dwords = dwords - (uint32_t)GGL_HFI_ACK_MIN_WORDS;
    for (i = 0u; i < out->payload_dwords; ++i)
        out->payload[i] = pkt[(uint32_t)GGL_HFI_ACK_MIN_WORDS + i];

    if (expected_req_hdr != 0u) {
        if (out->req_id != GGL_HFI_HDR_ID(expected_req_hdr) ||
            out->req_seqnum != GGL_HFI_HDR_SEQNUM(expected_req_hdr))
            return GGL_HFI_SEQ_MISMATCH;
    }

    if (out->error != 0u)
        return GGL_HFI_FW_ERROR;

    return GGL_HFI_OK;
}

#endif
