/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Ace 5 (giulia / SM8650) Wave 9B freestanding integer-only multi-format
 * display compositor (FP_ARITH=0, -mgeneral-regs-only, -Weverything -Werror).
 *
 * Capabilities:
 * - Multi-format pixel decode (pure integer fixed-point, zero float/NEON):
 *   * BGRA8888 (0x42475241) & RGBA8888 (0x52474241) fast copy + premul blend
 *   * w30r (0x77333072, Apple kCVPixelFormatType_30RGBLEPackedWideGamut /
 *     MTLPixelFormatBGR10_XR): LE [31:30]=pad [29:20]=R [19:10]=G [9:0]=B,
 *     exact XR10 range (raw - 384) / 510 -> clamp [0, 255]
 *   * R10k (0x5231306b, Apple kCVPixelFormatType_30RGB): BE [31:22]=R
 *     [21:12]=G [11:2]=B [1:0]=pad -> exact rounded 10->8 bit
 *   * 420v (0x34323076, video range) & 420f (0x34323066, full range) NV12
 *     bi-planar YUV 4:2:0 -> BGRA8888 via Q10 ITU-R BT.709 / BT.601 integer
 *     fixed-point matrices (separate page-aligned Plane 0 Y & Plane 1 UV)
 * - Incremental multi-layer persistence + per-slot dirty-rect accumulation:
 *   tracks per-slot scene generation and dirty bounding boxes across all 3
 *   zero-copy scanout slots so unchanged frames skip completely and partial
 *   updates never cause stale-slot ghosting.
 * - 4-thread stripe-parallel compositing (giulia_comp_stripe_bounds).
 */
#ifndef GIULIA_DISPLAY_COMPOSITOR_H
#define GIULIA_DISPLAY_COMPOSITOR_H
#include <stdint.h>
#include <stddef.h>
#include "giulia_display.h"

#define GCOMP_FMT_BGRA          0x42475241u /* 'BGRA' native panel BGRA8888 */
#define GCOMP_FMT_RGBA          0x52474241u /* 'RGBA' LE RGBA8888 (0xAABBGGRR) */
#define GCOMP_FMT_W30R          0x77333072u /* 'w30r' Apple 10-bit wide-color BGR10_XR */
#define GCOMP_FMT_R10K          0x5231306bu /* 'R10k' Apple BE 10-10-10-2 RGBx */
#define GCOMP_FMT_420V          0x34323076u /* '420v' NV12 video range (Y 16..235, UV 16..240) */
#define GCOMP_FMT_420F          0x34323066u /* '420f' NV12 full range  (Y 0..255,  UV 0..255) */

#define GCOMP_MAX_LAYERS        4u
#define GCOMP_MAX_SLOTS         3u
#define GCOMP_MAX_THREADS       4u
#define GCOMP_MAX_DIM           16384u

/* Apple BGR10_XR (w30r) exact zero/one code points: normalized = (raw - 384) / 510. */
#define GCOMP_W30R_ZERO         384u
#define GCOMP_W30R_ONE          894u

enum {
    GCOMP_MATRIX_BT709 = 0u,
    GCOMP_MATRIX_BT601 = 1u
};

enum {
    GCOMP_DECISION_EMPTY   = 0u,
    GCOMP_DECISION_SKIP    = 1u,
    GCOMP_DECISION_PARTIAL = 2u,
    GCOMP_DECISION_FULL    = 3u
};

struct gcomp_panel_rect {
    unsigned x0, x1, y0, y1;
};

struct gcomp_surface_desc {
    uint32_t surface_id;
    uint32_t pixel_format;
    uint32_t surface_seed;
    uint32_t content_hash;
    unsigned width, height;
    const void *plane0;
    size_t   plane0_bytes;
    size_t   plane0_offset;
    unsigned plane0_stride;
    const void *plane1;
    size_t   plane1_bytes;
    size_t   plane1_offset;
    unsigned plane1_stride;
    struct gd_rect src;
    struct gd_rect dst;
    uint8_t  blend;
    uint8_t  matrix;
    uint8_t  enabled;
    uint8_t  pad;
};

struct gcomp_layer_key {
    uint32_t surface_id;
    uint32_t pixel_format;
    uint32_t surface_seed;
    uint32_t content_hash;
    unsigned width, height;
    unsigned plane0_stride, plane1_stride;
    struct gd_rect src;
    struct gd_rect dst;
    uint8_t  blend;
    uint8_t  matrix;
    uint8_t  enabled;
    uint8_t  pad;
};

struct gcomp_stats {
    uint64_t layers_composited;
    uint64_t yuv_frames;
    uint64_t w30r_frames;
    uint64_t dirty_skips;
    uint64_t full_blits;
    uint64_t partial_blits;
};

struct gcomp_state {
    uint64_t scene_gen;
    struct gcomp_layer_key prev_layers[GCOMP_MAX_LAYERS];
    struct gcomp_panel_rect prev_bbox[GCOMP_MAX_LAYERS];
    uint64_t slot_gen[GCOMP_MAX_SLOTS];
    struct gcomp_panel_rect slot_dirty[GCOMP_MAX_SLOTS];
    unsigned slot_valid[GCOMP_MAX_SLOTS];
    struct gcomp_stats stats;
};

struct gcomp_layer_plan {
    unsigned valid;
    uint32_t pixel_format;
    uint8_t  blend;
    uint8_t  matrix;
    unsigned unscaled;
    unsigned x0, x1, y0, y1;
    unsigned full_x0, full_x1, full_y0, full_y1;
    unsigned src_x0;
    size_t   row_bytes;
    const uint8_t *p0_base;
    unsigned p0_stride;
    const uint8_t *p1_base;
    unsigned p1_stride;
    struct gd_rect cached_src;
    struct gd_rect cached_dst;
    unsigned cached_valid;
    unsigned cached_unscaled;
    unsigned cached_x0, cached_x1, cached_y0, cached_y1;
    uint16_t columns[GD_WIDTH];
    uint16_t rows[GD_HEIGHT];
};

struct gcomp_frame_plan {
    unsigned decision;
    unsigned target_slot;
    unsigned active_count;
    unsigned skipped_layers;
    unsigned clear_repair;
    unsigned saw_w30r;
    unsigned saw_yuv;
    unsigned scene_changed;
    struct gcomp_panel_rect repair;
    struct gcomp_panel_rect frame_dirty;
    struct gcomp_layer_key next_keys[GCOMP_MAX_LAYERS];
    struct gcomp_panel_rect next_bbox[GCOMP_MAX_LAYERS];
    struct gcomp_layer_plan layers[GCOMP_MAX_LAYERS];
};

static inline void gcomp_zero_bytes(void *dst, size_t bytes)
{
    uint8_t *p = (uint8_t *)dst;
    for (size_t i = 0u; i < bytes; i++) p[i] = 0u;
}

static inline unsigned gcomp_format_supported(uint32_t fmt)
{
    return (fmt == GCOMP_FMT_BGRA || fmt == GCOMP_FMT_RGBA ||
            fmt == GCOMP_FMT_W30R || fmt == GCOMP_FMT_R10K ||
            fmt == GCOMP_FMT_420V || fmt == GCOMP_FMT_420F) ? 1u : 0u;
}

static inline unsigned gcomp_format_is_yuv(uint32_t fmt)
{
    return (fmt == GCOMP_FMT_420V || fmt == GCOMP_FMT_420F) ? 1u : 0u;
}

static inline unsigned gcomp_format_is_10bit(uint32_t fmt)
{
    return (fmt == GCOMP_FMT_W30R || fmt == GCOMP_FMT_R10K) ? 1u : 0u;
}

/* ---- Pure-integer pixel format decoders & blenders (FP_ARITH == 0) ---- */

/* Exact Apple BGR10_XR (w30r) channel decode: clamp((raw - 384) / 510, 0, 1) * 255.
 * Since 510 / 255 == 2 exactly, rounded conversion is ((raw - 384) + 1) >> 1. */
static inline uint32_t gcomp_xr10_to_u8(uint32_t v10)
{
    if (v10 <= GCOMP_W30R_ZERO) return 0u;
    if (v10 >= GCOMP_W30R_ONE) return 255u;
    return ((v10 - GCOMP_W30R_ZERO) + 1u) >> 1;
}

static inline uint32_t gcomp_unpack_w30r(uint32_t word)
{
    uint32_t b = gcomp_xr10_to_u8(word & 0x3ffu);
    uint32_t g = gcomp_xr10_to_u8((word >> 10) & 0x3ffu);
    uint32_t r = gcomp_xr10_to_u8((word >> 20) & 0x3ffu);
    return 0xff000000u | (r << 16) | (g << 8) | b;
}

/* Exact division-free rounded 10-bit [0..1023] -> 8-bit [0..255]: round(v * 255 / 1023). */
static inline uint32_t gcomp_u10_to_u8(uint32_t v10)
{
    uint32_t t = (v10 & 0x3ffu) * 255u + 512u;
    return (t + (t >> 10)) >> 10;
}

/* Apple R10k (kCVPixelFormatType_30RGB): 32-bit big-endian word [R:10][G:10][B:10][pad:2]. */
static inline uint32_t gcomp_unpack_r10k_word(uint32_t le_word)
{
    uint32_t be = ((le_word & 0x000000ffu) << 24) |
                  ((le_word & 0x0000ff00u) << 8) |
                  ((le_word & 0x00ff0000u) >> 8) |
                  ((le_word & 0xff000000u) >> 24);
    uint32_t r = gcomp_u10_to_u8((be >> 22) & 0x3ffu);
    uint32_t g = gcomp_u10_to_u8((be >> 12) & 0x3ffu);
    uint32_t b = gcomp_u10_to_u8((be >> 2) & 0x3ffu);
    return 0xff000000u | (r << 16) | (g << 8) | b;
}

static inline uint32_t gcomp_swap_rb(uint32_t rgba)
{
    return (rgba & 0xff00ff00u) |
           ((rgba & 0x00ff0000u) >> 16) |
           ((rgba & 0x000000ffu) << 16);
}

static inline uint32_t gcomp_mul255(uint32_t a, uint32_t b)
{
    uint32_t t = a * b + 128u;
    return (t + (t >> 8)) >> 8;
}

/* Premultiplied BGRA8888 Porter-Duff source-over with opaque/transparent fast paths. */
static inline uint32_t gcomp_blend_premul_bgra(uint32_t dst, uint32_t src)
{
    uint32_t sa = src >> 24;
    if (sa == 0u) return dst;
    if (sa == 255u) return src;
    uint32_t inv = 255u - sa;
    uint32_t ob = (src & 0xffu) + gcomp_mul255(dst & 0xffu, inv);
    uint32_t og = ((src >> 8) & 0xffu) + gcomp_mul255((dst >> 8) & 0xffu, inv);
    uint32_t or_ = ((src >> 16) & 0xffu) + gcomp_mul255((dst >> 16) & 0xffu, inv);
    uint32_t oa = sa + gcomp_mul255(dst >> 24, inv);
    if (ob > 255u) ob = 255u;
    if (og > 255u) og = 255u;
    if (or_ > 255u) or_ = 255u;
    if (oa > 255u) oa = 255u;
    return (oa << 24) | (or_ << 16) | (og << 8) | ob;
}

/* Clamp Q10 fixed-point signed integer to [0, 255] without shifting negatives. */
static inline uint32_t gcomp_clamp_q10(int32_t v)
{
    if (v <= 0) return 0u;
    if (v >= (255 << 10)) return 255u;
    return (uint32_t)((v + 512) >> 10);
}

/* Q10 integer fixed-point YUV -> BGRA8888 (ITU-R BT.709 default, optional BT.601). */
static inline uint32_t gcomp_yuv_to_bgra(uint32_t y, uint32_t cb, uint32_t cr,
    unsigned full_range, unsigned matrix)
{
    int32_t u = (int32_t)cb - 128;
    int32_t v = (int32_t)cr - 128;
    int32_t c, r_q10, g_q10, b_q10;
    if (full_range) {
        c = (int32_t)y * 1024;
        if (matrix == GCOMP_MATRIX_BT601) {
            r_q10 = c + 1436 * v;
            g_q10 = c - 352 * u - 731 * v;
            b_q10 = c + 1815 * u;
        } else {
            r_q10 = c + 1613 * v;
            g_q10 = c - 192 * u - 479 * v;
            b_q10 = c + 1900 * u;
        }
    } else {
        int32_t yp = (int32_t)y - 16;
        if (yp < 0) yp = 0;
        c = yp * 1192;
        if (matrix == GCOMP_MATRIX_BT601) {
            r_q10 = c + 1634 * v;
            g_q10 = c - 401 * u - 832 * v;
            b_q10 = c + 2066 * u;
        } else {
            r_q10 = c + 1836 * v;
            g_q10 = c - 218 * u - 546 * v;
            b_q10 = c + 2163 * u;
        }
    }
    uint32_t r = gcomp_clamp_q10(r_q10);
    uint32_t g = gcomp_clamp_q10(g_q10);
    uint32_t b = gcomp_clamp_q10(b_q10);
    return 0xff000000u | (r << 16) | (g << 8) | b;
}

/* ---- Geometry, Dirty-Rect & State Helpers ---- */

static inline unsigned gcomp_rect_empty(struct gcomp_panel_rect r)
{
    return (r.x0 >= r.x1 || r.y0 >= r.y1) ? 1u : 0u;
}

static inline struct gcomp_panel_rect gcomp_rect_full(void)
{
    struct gcomp_panel_rect r = { 0u, GD_WIDTH, 0u, GD_HEIGHT };
    return r;
}

static inline struct gcomp_panel_rect gcomp_rect_zero(void)
{
    struct gcomp_panel_rect r = { 0u, 0u, 0u, 0u };
    return r;
}

static inline struct gcomp_panel_rect gcomp_rect_union(struct gcomp_panel_rect a,
    struct gcomp_panel_rect b)
{
    if (gcomp_rect_empty(a)) return b;
    if (gcomp_rect_empty(b)) return a;
    struct gcomp_panel_rect out;
    out.x0 = a.x0 < b.x0 ? a.x0 : b.x0;
    out.x1 = a.x1 > b.x1 ? a.x1 : b.x1;
    out.y0 = a.y0 < b.y0 ? a.y0 : b.y0;
    out.y1 = a.y1 > b.y1 ? a.y1 : b.y1;
    return out;
}

static inline struct gcomp_panel_rect gcomp_rect_intersect(struct gcomp_panel_rect a,
    struct gcomp_panel_rect b)
{
    struct gcomp_panel_rect out;
    out.x0 = a.x0 > b.x0 ? a.x0 : b.x0;
    out.x1 = a.x1 < b.x1 ? a.x1 : b.x1;
    out.y0 = a.y0 > b.y0 ? a.y0 : b.y0;
    out.y1 = a.y1 < b.y1 ? a.y1 : b.y1;
    if (out.x0 >= out.x1 || out.y0 >= out.y1) return gcomp_rect_zero();
    return out;
}

static inline unsigned gcomp_rect_covers(struct gcomp_panel_rect outer,
    struct gcomp_panel_rect inner)
{
    if (gcomp_rect_empty(inner)) return 1u;
    if (gcomp_rect_empty(outer)) return 0u;
    return (outer.x0 <= inner.x0 && outer.x1 >= inner.x1 &&
            outer.y0 <= inner.y0 && outer.y1 >= inner.y1) ? 1u : 0u;
}

static inline unsigned gcomp_rect_eq_gd(struct gd_rect a, struct gd_rect b)
{
    return (a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h) ? 1u : 0u;
}

static inline void gcomp_state_init(struct gcomp_state *st)
{
    if (!st) return;
    gcomp_zero_bytes(st, sizeof(*st));
}

static inline void gcomp_invalidate_slot(struct gcomp_state *st, unsigned slot)
{
    if (!st || slot >= GCOMP_MAX_SLOTS) return;
    st->slot_valid[slot] = 0u;
    st->slot_gen[slot] = 0ULL;
    st->slot_dirty[slot] = gcomp_rect_full();
}

static inline void gcomp_invalidate_all(struct gcomp_state *st)
{
    if (!st) return;
    for (unsigned s = 0u; s < GCOMP_MAX_SLOTS; s++) {
        gcomp_invalidate_slot(st, s);
    }
    for (unsigned i = 0u; i < GCOMP_MAX_LAYERS; i++) {
        gcomp_zero_bytes(&st->prev_layers[i], sizeof(st->prev_layers[i]));
        st->prev_bbox[i] = gcomp_rect_zero();
    }
}

/* Synchronize slot metadata after an explicit full-frame slot copy (e.g. display.dpu.flip). */
static inline void gcomp_sync_slot_from(struct gcomp_state *st, unsigned dst_slot, unsigned src_slot)
{
    if (!st || dst_slot >= GCOMP_MAX_SLOTS || src_slot >= GCOMP_MAX_SLOTS) return;
    st->slot_valid[dst_slot] = st->slot_valid[src_slot];
    st->slot_gen[dst_slot] = st->slot_gen[src_slot];
    st->slot_dirty[dst_slot] = st->slot_dirty[src_slot];
}

static inline unsigned gcomp_layer_key_eq(const struct gcomp_layer_key *a,
    const struct gcomp_layer_key *b)
{
    if (a->enabled != b->enabled) return 0u;
    if (!a->enabled) return 1u;
    return (a->surface_id == b->surface_id &&
            a->pixel_format == b->pixel_format &&
            a->surface_seed == b->surface_seed &&
            a->content_hash == b->content_hash &&
            a->width == b->width &&
            a->height == b->height &&
            a->plane0_stride == b->plane0_stride &&
            a->plane1_stride == b->plane1_stride &&
            a->blend == b->blend &&
            a->matrix == b->matrix &&
            gcomp_rect_eq_gd(a->src, b->src) &&
            gcomp_rect_eq_gd(a->dst, b->dst)) ? 1u : 0u;
}

/* Partition vertical panel span [y0, y1) across `threads` (1..GCOMP_MAX_THREADS)
 * stripe workers with zero gaps and zero overlaps. */
static inline unsigned giulia_comp_stripe_bounds(unsigned y0, unsigned y1,
    unsigned tid, unsigned threads, unsigned *ys_out, unsigned *ye_out)
{
    if (ys_out) *ys_out = y0;
    if (ye_out) *ye_out = y0;
    if (y0 >= y1 || threads == 0u || tid >= threads) return 0u;
    if (threads > GCOMP_MAX_THREADS) threads = GCOMP_MAX_THREADS;
    if (tid >= threads) return 0u;
    uint64_t rows = (uint64_t)(y1 - y0);
    unsigned ys = y0 + (unsigned)(rows * (uint64_t)tid / (uint64_t)threads);
    unsigned ye = (tid + 1u == threads) ? y1 :
        y0 + (unsigned)(rows * (uint64_t)(tid + 1u) / (uint64_t)threads);
    if (ys >= ye) return 0u;
    if (ys_out) *ys_out = ys;
    if (ye_out) *ye_out = ye;
    return 1u;
}

/* Validate surface descriptor geometry, plane bounds, and compute panel bbox.
 * Returns 1 if valid & visible, 0 if invalid or clipped out. */
static inline unsigned gcomp_validate_surface(const struct gcomp_surface_desc *d,
    struct gcomp_panel_rect *bbox_out,
    const uint8_t **p0_base_out, unsigned *p0_stride_out,
    const uint8_t **p1_base_out, unsigned *p1_stride_out)
{
    if (bbox_out) *bbox_out = gcomp_rect_zero();
    if (p0_base_out) *p0_base_out = (const uint8_t *)0;
    if (p0_stride_out) *p0_stride_out = 0u;
    if (p1_base_out) *p1_base_out = (const uint8_t *)0;
    if (p1_stride_out) *p1_stride_out = 0u;
    if (!d || !d->enabled || !gcomp_format_supported(d->pixel_format)) return 0u;
    if (!d->plane0 || d->width == 0u || d->height == 0u ||
        d->width > GCOMP_MAX_DIM || d->height > GCOMP_MAX_DIM) return 0u;
    if (d->src.x < 0 || d->src.y < 0 || d->src.w <= 0 || d->src.h <= 0 ||
        d->dst.w <= 0 || d->dst.h <= 0) return 0u;
    if ((uint64_t)(unsigned)d->src.x + (uint64_t)(unsigned)d->src.w > (uint64_t)d->width ||
        (uint64_t)(unsigned)d->src.y + (uint64_t)(unsigned)d->src.h > (uint64_t)d->height) {
        return 0u;
    }
    if (d->plane0_offset > d->plane0_bytes) return 0u;

    const uint8_t *p0_base = (const uint8_t *)d->plane0 + d->plane0_offset;
    unsigned p0_stride = d->plane0_stride;
    const uint8_t *p1_base = (const uint8_t *)0;
    unsigned p1_stride = 0u;

    if (gcomp_format_is_yuv(d->pixel_format)) {
        /* Plane 0: 8-bit Y luma (1 byte/pixel). */
        if (p0_stride < d->width) return 0u;
        uint64_t y_last = (uint64_t)(unsigned)(d->src.y + d->src.h - 1) * (uint64_t)p0_stride +
                          (uint64_t)(unsigned)(d->src.x + d->src.w);
        if (y_last > (uint64_t)(d->plane0_bytes - d->plane0_offset)) return 0u;

        /* Plane 1: interleaved CbCr (2 bytes per 2x2 luma block). */
        unsigned uv_w = (d->width + 1u) >> 1;
        unsigned uv_h = (d->height + 1u) >> 1;
        unsigned max_sx = (unsigned)(d->src.x + d->src.w - 1);
        unsigned max_sy = (unsigned)(d->src.y + d->src.h - 1);
        unsigned max_uv_x = max_sx >> 1;
        unsigned max_uv_y = max_sy >> 1;
        if (max_uv_x >= uv_w || max_uv_y >= uv_h) return 0u;

        const void *uv_ptr = d->plane1 ? d->plane1 : d->plane0;
        size_t uv_bytes = d->plane1 ? d->plane1_bytes : d->plane0_bytes;
        size_t uv_off = d->plane1 ? d->plane1_offset :
            (d->plane0_offset + (size_t)d->height * (size_t)p0_stride);
        p1_stride = d->plane1_stride ? d->plane1_stride : p0_stride;
        if (!uv_ptr || uv_off > uv_bytes || p1_stride < uv_w * 2u) return 0u;
        uint64_t uv_last = (uint64_t)max_uv_y * (uint64_t)p1_stride +
                           ((uint64_t)max_uv_x + 1ULL) * 2ULL;
        if (uv_last > (uint64_t)(uv_bytes - uv_off)) return 0u;
        p1_base = (const uint8_t *)uv_ptr + uv_off;
    } else {
        /* Packed 32bpp: BGRA, RGBA, w30r, R10k (4-byte alignment required). */
        if ((((uintptr_t)d->plane0) & 3u) != 0u || (d->plane0_offset & 3u) != 0u ||
            (p0_stride & 3u) != 0u || (uint64_t)p0_stride < (uint64_t)d->width * 4ULL) {
            return 0u;
        }
        uint64_t last = (uint64_t)(unsigned)(d->src.y + d->src.h - 1) * (uint64_t)p0_stride +
                        (uint64_t)(unsigned)(d->src.x + d->src.w) * 4ULL;
        if (last > (uint64_t)(d->plane0_bytes - d->plane0_offset)) return 0u;
    }

    int64_t left = d->dst.x < 0 ? 0 : d->dst.x;
    int64_t top = d->dst.y < 0 ? 0 : d->dst.y;
    int64_t right = (int64_t)d->dst.x + (int64_t)d->dst.w;
    int64_t bottom = (int64_t)d->dst.y + (int64_t)d->dst.h;
    if (right > (int64_t)GD_CANVAS_W) right = (int64_t)GD_CANVAS_W;
    if (bottom > (int64_t)GD_CANVAS_H) bottom = (int64_t)GD_CANVAS_H;
    if (left >= right || top >= bottom) return 0u;

    unsigned x0 = (unsigned)gd_ceil(left, GD_WIDTH, GD_CANVAS_W);
    unsigned x1 = (unsigned)gd_ceil(right, GD_WIDTH, GD_CANVAS_W);
    unsigned y0 = (unsigned)gd_ceil(top, GD_HEIGHT, GD_CANVAS_H);
    unsigned y1 = (unsigned)gd_ceil(bottom, GD_HEIGHT, GD_CANVAS_H);
    if (x0 >= x1 || y0 >= y1) return 0u;

    if (bbox_out) {
        bbox_out->x0 = x0;
        bbox_out->x1 = x1;
        bbox_out->y0 = y0;
        bbox_out->y1 = y1;
    }
    if (p0_base_out) *p0_base_out = p0_base;
    if (p0_stride_out) *p0_stride_out = p0_stride;
    if (p1_base_out) *p1_base_out = p1_base;
    if (p1_stride_out) *p1_stride_out = p1_stride;
    return 1u;
}

static inline void gcomp_build_layer_lut(struct gcomp_layer_plan *lp,
    const struct gcomp_surface_desc *d, struct gcomp_panel_rect full_bbox)
{
    unsigned hit = lp->cached_valid &&
        gcomp_rect_eq_gd(lp->cached_src, d->src) &&
        gcomp_rect_eq_gd(lp->cached_dst, d->dst) &&
        lp->cached_x0 == full_bbox.x0 && lp->cached_x1 == full_bbox.x1 &&
        lp->cached_y0 == full_bbox.y0 && lp->cached_y1 == full_bbox.y1;
    if (!hit) {
        unsigned unscaled = 1u;
        unsigned sx0 = 0u;
        for (unsigned x = full_bbox.x0; x < full_bbox.x1; x++) {
            int64_t logical = (int64_t)((uint64_t)x * (uint64_t)GD_CANVAS_W / (uint64_t)GD_WIDTH);
            unsigned sx = (unsigned)((int64_t)d->src.x +
                (logical - (int64_t)d->dst.x) * (int64_t)d->src.w / (int64_t)d->dst.w);
            lp->columns[x] = (uint16_t)sx;
            if (x == full_bbox.x0) sx0 = sx;
            else if (sx != sx0 + (x - full_bbox.x0)) unscaled = 0u;
        }
        for (unsigned y = full_bbox.y0; y < full_bbox.y1; y++) {
            int64_t logical = (int64_t)((uint64_t)y * (uint64_t)GD_CANVAS_H / (uint64_t)GD_HEIGHT);
            unsigned sy = (unsigned)((int64_t)d->src.y +
                (logical - (int64_t)d->dst.y) * (int64_t)d->src.h / (int64_t)d->dst.h);
            lp->rows[y] = (uint16_t)sy;
        }
        lp->cached_src = d->src;
        lp->cached_dst = d->dst;
        lp->cached_x0 = full_bbox.x0;
        lp->cached_x1 = full_bbox.x1;
        lp->cached_y0 = full_bbox.y0;
        lp->cached_y1 = full_bbox.y1;
        lp->cached_unscaled = unscaled;
        lp->cached_valid = 1u;
    }
    lp->unscaled = lp->cached_unscaled;
}

/* Prepare an incremental multi-layer frame plan for `target_slot` given the
 * currently displayed `active_slot`. Preserves cached LUTs inside `plan`.
 * Does not mutate `st` until gcomp_commit_frame() is called after rendering. */
static inline unsigned gcomp_prepare_frame(const struct gcomp_state *st,
    struct gcomp_frame_plan *plan, unsigned target_slot, unsigned active_slot,
    const struct gcomp_surface_desc *layers, unsigned layer_count, size_t panel_bytes)
{
    if (!plan) return GCOMP_DECISION_EMPTY;
    plan->decision = GCOMP_DECISION_EMPTY;
    plan->target_slot = target_slot;
    plan->active_count = 0u;
    plan->skipped_layers = 0u;
    plan->clear_repair = 0u;
    plan->saw_w30r = 0u;
    plan->saw_yuv = 0u;
    plan->scene_changed = 0u;
    plan->repair = gcomp_rect_zero();
    plan->frame_dirty = gcomp_rect_zero();
    for (unsigned i = 0u; i < GCOMP_MAX_LAYERS; i++) {
        gcomp_zero_bytes(&plan->next_keys[i], sizeof(plan->next_keys[i]));
        plan->next_bbox[i] = gcomp_rect_zero();
        plan->layers[i].valid = 0u;
    }
    if (!st || !layers || target_slot >= GCOMP_MAX_SLOTS ||
        active_slot >= GCOMP_MAX_SLOTS || panel_bytes < (size_t)GD_STRIDE * (size_t)GD_HEIGHT) {
        return GCOMP_DECISION_EMPTY;
    }

    unsigned count = layer_count > GCOMP_MAX_LAYERS ? GCOMP_MAX_LAYERS : layer_count;
    const uint8_t *p0_bases[GCOMP_MAX_LAYERS] = { (const uint8_t *)0, (const uint8_t *)0, (const uint8_t *)0, (const uint8_t *)0 };
    const uint8_t *p1_bases[GCOMP_MAX_LAYERS] = { (const uint8_t *)0, (const uint8_t *)0, (const uint8_t *)0, (const uint8_t *)0 };
    unsigned p0_strides[GCOMP_MAX_LAYERS] = { 0u, 0u, 0u, 0u };
    unsigned p1_strides[GCOMP_MAX_LAYERS] = { 0u, 0u, 0u, 0u };
    unsigned valid_mask = 0u;

    for (unsigned i = 0u; i < count; i++) {
        struct gcomp_panel_rect bbox;
        if (!gcomp_validate_surface(&layers[i], &bbox, &p0_bases[i], &p0_strides[i],
                &p1_bases[i], &p1_strides[i])) {
            continue;
        }
        valid_mask |= (1u << i);
        plan->next_bbox[i] = bbox;
        struct gcomp_layer_key *k = &plan->next_keys[i];
        k->surface_id = layers[i].surface_id;
        k->pixel_format = layers[i].pixel_format;
        k->surface_seed = layers[i].surface_seed;
        k->content_hash = layers[i].content_hash;
        k->width = layers[i].width;
        k->height = layers[i].height;
        k->plane0_stride = p0_strides[i];
        k->plane1_stride = p1_strides[i];
        k->src = layers[i].src;
        k->dst = layers[i].dst;
        k->blend = layers[i].blend;
        k->matrix = layers[i].matrix;
        k->enabled = 1u;
    }
    if (valid_mask == 0u) return GCOMP_DECISION_EMPTY;

    /* Diff incoming 4-layer stack against persistent state. */
    struct gcomp_panel_rect dirty = gcomp_rect_zero();
    unsigned any_changed = 0u;
    for (unsigned i = 0u; i < GCOMP_MAX_LAYERS; i++) {
        const struct gcomp_layer_key *nk = &plan->next_keys[i];
        const struct gcomp_layer_key *pk = &st->prev_layers[i];
        /* Conservative rule: if an active layer carries neither seed nor content hash,
         * never assume its pixels remained unchanged. */
        unsigned untracked = (nk->enabled && nk->surface_seed == 0u && nk->content_hash == 0u) ? 1u : 0u;
        if (untracked || !gcomp_layer_key_eq(nk, pk)) {
            any_changed = 1u;
            if (nk->enabled) dirty = gcomp_rect_union(dirty, plan->next_bbox[i]);
            if (pk->enabled) dirty = gcomp_rect_union(dirty, st->prev_bbox[i]);
        }
    }
    plan->scene_changed = any_changed;
    plan->frame_dirty = dirty;

    /* Identical repeat frame: if currently displayed front slot already holds this
     * exact scene_gen, skip the entire blit and DPU page-flip! */
    if (!any_changed && st->scene_gen > 0ULL &&
        st->slot_valid[active_slot] && st->slot_gen[active_slot] == st->scene_gen &&
        gcomp_rect_empty(st->slot_dirty[active_slot])) {
        plan->decision = GCOMP_DECISION_SKIP;
        return GCOMP_DECISION_SKIP;
    }

    /* Compute exact repair rect for target_slot (union of accumulated slot damage
     * plus this frame's dirty rect, or full panel if target_slot is uninitialized). */
    struct gcomp_panel_rect repair;
    if (!st->slot_valid[target_slot]) {
        repair = gcomp_rect_full();
    } else {
        repair = gcomp_rect_union(st->slot_dirty[target_slot], dirty);
        if (gcomp_rect_empty(repair)) {
            if (target_slot == active_slot) {
                plan->decision = GCOMP_DECISION_SKIP;
                return GCOMP_DECISION_SKIP;
            }
            repair = gcomp_rect_full();
        }
    }
    plan->repair = repair;

    /* Build clipped per-layer plans indexed stably by layer slot 0..3 so cached
     * row/column LUTs stay warm across frames regardless of partial skips. */
    unsigned opaque_covers_repair = 0u;
    for (unsigned i = 0u; i < GCOMP_MAX_LAYERS; i++) {
        if ((valid_mask & (1u << i)) == 0u) continue;
        struct gcomp_panel_rect clipped = gcomp_rect_intersect(plan->next_bbox[i], repair);
        if (gcomp_rect_empty(clipped)) {
            plan->skipped_layers++;
            continue;
        }
        struct gcomp_layer_plan *lp = &plan->layers[i];
        plan->active_count++;
        gcomp_build_layer_lut(lp, &layers[i], plan->next_bbox[i]);
        lp->pixel_format = layers[i].pixel_format;
        lp->blend = (gcomp_format_is_yuv(lp->pixel_format) || gcomp_format_is_10bit(lp->pixel_format)) ?
            0u : layers[i].blend;
        lp->matrix = layers[i].matrix;
        lp->full_x0 = plan->next_bbox[i].x0;
        lp->full_x1 = plan->next_bbox[i].x1;
        lp->full_y0 = plan->next_bbox[i].y0;
        lp->full_y1 = plan->next_bbox[i].y1;
        lp->x0 = clipped.x0;
        lp->x1 = clipped.x1;
        lp->y0 = clipped.y0;
        lp->y1 = clipped.y1;
        lp->src_x0 = lp->columns[clipped.x0];
        lp->row_bytes = (size_t)(clipped.x1 - clipped.x0) * 4u;
        lp->p0_base = p0_bases[i];
        lp->p0_stride = p0_strides[i];
        lp->p1_base = p1_bases[i];
        lp->p1_stride = p1_strides[i];
        lp->valid = 1u;

        if (lp->blend == 0u && gcomp_rect_covers(plan->next_bbox[i], repair)) {
            opaque_covers_repair = 1u;
        }
        if (gcomp_format_is_10bit(lp->pixel_format)) plan->saw_w30r = 1u;
        if (gcomp_format_is_yuv(lp->pixel_format)) plan->saw_yuv = 1u;
    }

    plan->clear_repair = opaque_covers_repair ? 0u : 1u;
    if (repair.x0 == 0u && repair.x1 == GD_WIDTH && repair.y0 == 0u && repair.y1 == GD_HEIGHT) {
        plan->decision = GCOMP_DECISION_FULL;
    } else {
        plan->decision = GCOMP_DECISION_PARTIAL;
    }
    return plan->decision;
}

/* ---- Row Format Decoders & Stripe-Parallel Renderer ---- */

static inline void gcomp_decode_row(const struct gcomp_layer_plan *lp,
    unsigned sy, uint32_t *line)
{
    unsigned x0 = lp->x0, x1 = lp->x1;
    uint32_t fmt = lp->pixel_format;

    if (fmt == GCOMP_FMT_BGRA) {
        const uint32_t *row = (const uint32_t *)(const void *)(lp->p0_base + (uint64_t)sy * (uint64_t)lp->p0_stride);
        gd_gather_row(line, row, lp->columns, x0, x1);
        return;
    }
    if (fmt == GCOMP_FMT_RGBA) {
        const uint32_t *row = (const uint32_t *)(const void *)(lp->p0_base + (uint64_t)sy * (uint64_t)lp->p0_stride);
        unsigned x = x0;
        if ((x & 1u) == 0u && (((uintptr_t)line) & 7u) == 0u) {
            uint64_t *line64 = (uint64_t *)(void *)(line + x);
            unsigned pairs = (x1 - x) >> 1;
            for (unsigned i = 0u; i < pairs; i++, x += 2u) {
                uint64_t p0 = (uint64_t)gcomp_swap_rb(row[lp->columns[x]]);
                uint64_t p1 = (uint64_t)gcomp_swap_rb(row[lp->columns[x + 1u]]);
                line64[i] = p0 | (p1 << 32);
            }
        }
        for (; x < x1; x++) {
            line[x] = gcomp_swap_rb(row[lp->columns[x]]);
        }
        return;
    }
    if (fmt == GCOMP_FMT_W30R) {
        const uint32_t *row = (const uint32_t *)(const void *)(lp->p0_base + (uint64_t)sy * (uint64_t)lp->p0_stride);
        unsigned x = x0;
        if ((x & 1u) == 0u && (((uintptr_t)line) & 7u) == 0u) {
            uint64_t *line64 = (uint64_t *)(void *)(line + x);
            unsigned pairs = (x1 - x) >> 1;
            for (unsigned i = 0u; i < pairs; i++, x += 2u) {
                uint64_t p0 = (uint64_t)gcomp_unpack_w30r(row[lp->columns[x]]);
                uint64_t p1 = (uint64_t)gcomp_unpack_w30r(row[lp->columns[x + 1u]]);
                line64[i] = p0 | (p1 << 32);
            }
        }
        for (; x < x1; x++) {
            line[x] = gcomp_unpack_w30r(row[lp->columns[x]]);
        }
        return;
    }
    if (fmt == GCOMP_FMT_R10K) {
        const uint32_t *row = (const uint32_t *)(const void *)(lp->p0_base + (uint64_t)sy * (uint64_t)lp->p0_stride);
        for (unsigned x = x0; x < x1; x++) {
            line[x] = gcomp_unpack_r10k_word(row[lp->columns[x]]);
        }
        return;
    }
    if (fmt == GCOMP_FMT_420V || fmt == GCOMP_FMT_420F) {
        const uint8_t *y_row = lp->p0_base + (uint64_t)sy * (uint64_t)lp->p0_stride;
        const uint8_t *uv_row = lp->p1_base + (uint64_t)(sy >> 1) * (uint64_t)lp->p1_stride;
        unsigned full_range = (fmt == GCOMP_FMT_420F) ? 1u : 0u;
        unsigned matrix = (unsigned)lp->matrix;
        for (unsigned x = x0; x < x1; x++) {
            unsigned sx = (unsigned)lp->columns[x];
            unsigned uv_off = (sx >> 1) << 1;
            line[x] = gcomp_yuv_to_bgra((uint32_t)y_row[sx],
                (uint32_t)uv_row[uv_off], (uint32_t)uv_row[uv_off + 1u],
                full_range, matrix);
        }
    }
}

/* Render horizontal panel stripe [ys, ye) for a prepared frame plan using a
 * caller-owned GD_WIDTH line buffer. Safe for concurrent 1..4 thread stripes. */
static inline void gcomp_render_stripe(const struct gcomp_frame_plan *plan,
    void *panel, unsigned ys, unsigned ye, uint32_t *line)
{
    if (!plan || !panel || !line) return;
    if (plan->decision != GCOMP_DECISION_FULL && plan->decision != GCOMP_DECISION_PARTIAL) return;
    if (ys < plan->repair.y0) ys = plan->repair.y0;
    if (ye > plan->repair.y1) ye = plan->repair.y1;
    if (ys >= ye) return;

    if (plan->clear_repair) {
        unsigned rx0 = plan->repair.x0, rx1 = plan->repair.x1;
        size_t rbytes = (size_t)(rx1 - rx0) * 4u;
        for (unsigned x = rx0; x < rx1; x++) line[x] = 0xff000000u;
        for (unsigned y = ys; y < ye; y++) {
            uint32_t *out = (uint32_t *)(void *)((uint8_t *)panel + (size_t)y * (size_t)GD_STRIDE);
            gd_stream_copy(out + rx0, line + rx0, rbytes);
        }
    }

    for (unsigned li = 0u; li < GCOMP_MAX_LAYERS; li++) {
        const struct gcomp_layer_plan *lp = &plan->layers[li];
        if (!lp->valid) continue;
        unsigned ly0 = ys > lp->y0 ? ys : lp->y0;
        unsigned ly1 = ye < lp->y1 ? ye : lp->y1;
        if (ly0 >= ly1) continue;

        /* Opaque unscaled BGRA fast path: direct 64B ldnp/stnp copy without line staging. */
        if (lp->pixel_format == GCOMP_FMT_BGRA && lp->blend == 0u && lp->unscaled) {
            for (unsigned y = ly0; y < ly1; y++) {
                const uint32_t *row = (const uint32_t *)(const void *)(lp->p0_base +
                    (uint64_t)lp->rows[y] * (uint64_t)lp->p0_stride);
                uint32_t *out = (uint32_t *)(void *)((uint8_t *)panel + (size_t)y * (size_t)GD_STRIDE);
                gd_stream_copy(out + lp->x0, row + lp->src_x0, lp->row_bytes);
            }
            continue;
        }

        unsigned prev_sy = ~0u;
        for (unsigned y = ly0; y < ly1; y++) {
            unsigned sy = (unsigned)lp->rows[y];
            if (sy != prev_sy) {
                gcomp_decode_row(lp, sy, line);
                prev_sy = sy;
            }
            uint32_t *out = (uint32_t *)(void *)((uint8_t *)panel + (size_t)y * (size_t)GD_STRIDE);
            if (lp->blend == 0u) {
                gd_stream_copy(out + lp->x0, line + lp->x0, lp->row_bytes);
            } else {
                for (unsigned x = lp->x0; x < lp->x1; x++) {
                    uint32_t sp = line[x];
                    uint32_t sa = sp >> 24;
                    if (sa == 0u) continue;
                    if (sa == 255u) {
                        out[x] = sp;
                    } else {
                        out[x] = gcomp_blend_premul_bgra(out[x], sp);
                    }
                }
            }
        }
    }
}

/* Commit per-slot coherence metadata & stats after rendering a prepared plan. */
static inline void gcomp_commit_frame(struct gcomp_state *st, const struct gcomp_frame_plan *plan)
{
    if (!st || !plan) return;
    if (plan->decision == GCOMP_DECISION_EMPTY) return;
    if (plan->decision == GCOMP_DECISION_SKIP) {
        st->stats.dirty_skips++;
        return;
    }
    if (plan->target_slot >= GCOMP_MAX_SLOTS) return;

    if (plan->scene_changed || st->scene_gen == 0ULL) {
        st->scene_gen++;
        for (unsigned i = 0u; i < GCOMP_MAX_LAYERS; i++) {
            st->prev_layers[i] = plan->next_keys[i];
            st->prev_bbox[i] = plan->next_bbox[i];
        }
        /* Accumulate this frame's damage onto every other valid slot so
         * 3-slot triple-buffering never suffers stale-slot ghosting! */
        for (unsigned s = 0u; s < GCOMP_MAX_SLOTS; s++) {
            if (s == plan->target_slot) continue;
            if (st->slot_valid[s]) {
                st->slot_dirty[s] = gcomp_rect_union(st->slot_dirty[s], plan->frame_dirty);
            }
        }
    }

    st->slot_valid[plan->target_slot] = 1u;
    st->slot_gen[plan->target_slot] = st->scene_gen;
    st->slot_dirty[plan->target_slot] = gcomp_rect_zero();

    st->stats.layers_composited += (uint64_t)plan->active_count;
    st->stats.dirty_skips += (uint64_t)plan->skipped_layers;
    if (plan->decision == GCOMP_DECISION_FULL) {
        st->stats.full_blits++;
    } else {
        st->stats.partial_blits++;
    }
    if (plan->saw_w30r) st->stats.w30r_frames++;
    if (plan->saw_yuv) st->stats.yuv_frames++;
}

#endif
