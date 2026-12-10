#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../ios16/display/giulia_display_compositor.h"

static uint32_t pack_w30r(uint32_t r10, uint32_t g10, uint32_t b10, uint32_t pad2)
{
    return ((pad2 & 3u) << 30) | ((r10 & 0x3ffu) << 20) |
           ((g10 & 0x3ffu) << 10) | (b10 & 0x3ffu);
}

static uint32_t pack_r10k_le_word(uint32_t r10, uint32_t g10, uint32_t b10, uint32_t pad2)
{
    uint32_t be = ((r10 & 0x3ffu) << 22) | ((g10 & 0x3ffu) << 12) |
                  ((b10 & 0x3ffu) << 2) | (pad2 & 3u);
    return ((be & 0x000000ffu) << 24) | ((be & 0x0000ff00u) << 8) |
           ((be & 0x00ff0000u) >> 8) | ((be & 0xff000000u) >> 24);
}

static unsigned abs_diff_u32(uint32_t a, uint32_t b)
{
    return a >= b ? (unsigned)(a - b) : (unsigned)(b - a);
}

static void check_rgb_close(uint32_t bgra, uint32_t er, uint32_t eg, uint32_t eb, unsigned tol)
{
    uint32_t a = (bgra >> 24) & 0xffu;
    uint32_t r = (bgra >> 16) & 0xffu;
    uint32_t g = (bgra >> 8) & 0xffu;
    uint32_t b = bgra & 0xffu;
    assert(a == 0xffu);
    assert(abs_diff_u32(r, er) <= tol);
    assert(abs_diff_u32(g, eg) <= tol);
    assert(abs_diff_u32(b, eb) <= tol);
}

/* Reference single-pass full-frame oracle (always renders from scratch onto a
 * fresh black canvas with no dirty skipping or slot caching). */
static void render_oracle(uint32_t *oracle, size_t panel_bytes,
    const struct gcomp_surface_desc *layers, unsigned count)
{
    struct gcomp_state fresh;
    struct gcomp_frame_plan *plan = (struct gcomp_frame_plan *)calloc(1u, sizeof(*plan));
    assert(plan != NULL);
    gcomp_state_init(&fresh);
    for (size_t i = 0u; i < (size_t)GD_WIDTH * (size_t)GD_HEIGHT; i++) {
        oracle[i] = 0xff000000u;
    }
    unsigned dec = gcomp_prepare_frame(&fresh, plan, 0u, 0u, layers, count, panel_bytes);
    if (dec == GCOMP_DECISION_FULL || dec == GCOMP_DECISION_PARTIAL) {
        uint32_t line[GD_WIDTH];
        gcomp_render_stripe(plan, oracle, 0u, GD_HEIGHT, line);
    }
    free(plan);
}

static void render_with_threads(const struct gcomp_frame_plan *plan, void *panel, unsigned threads)
{
    uint32_t lines[GCOMP_MAX_THREADS][GD_WIDTH];
    for (unsigned tid = 0u; tid < threads; tid++) {
        unsigned ys = 0u, ye = 0u;
        if (giulia_comp_stripe_bounds(plan->repair.y0, plan->repair.y1, tid, threads, &ys, &ye)) {
            gcomp_render_stripe(plan, panel, ys, ye, lines[tid]);
        }
    }
}

static void test_pixel_converters(void)
{
    /* 1. Exhaustive Apple w30r (BGR10_XR) XR10 decode check (all 1024 codes) */
    uint32_t prev = 0u;
    for (uint32_t v = 0u; v < 1024u; v++) {
        uint32_t u8 = gcomp_xr10_to_u8(v);
        assert(u8 <= 255u && u8 >= prev);
        prev = u8;
        if (v <= 384u) {
            assert(u8 == 0u);
        } else if (v >= 894u) {
            assert(u8 == 255u);
        } else {
            uint32_t exact = ((v - 384u) * 255u + 255u) / 510u;
            assert(u8 == exact);
        }
    }
    assert(gcomp_unpack_w30r(pack_w30r(384u, 384u, 384u, 0u)) == 0xff000000u);
    assert(gcomp_unpack_w30r(pack_w30r(894u, 894u, 894u, 3u)) == 0xffffffffu);
    assert(gcomp_unpack_w30r(pack_w30r(894u, 384u, 384u, 0u)) == 0xffff0000u);
    assert(gcomp_unpack_w30r(pack_w30r(384u, 894u, 384u, 0u)) == 0xff00ff00u);
    assert(gcomp_unpack_w30r(pack_w30r(384u, 384u, 894u, 0u)) == 0xff0000ffu);
    assert(gcomp_unpack_w30r(pack_w30r(639u, 639u, 639u, 0u)) == 0xff808080u);
    /* Wide-gamut negative (<384) and extended HDR highlight (>894) clamp cleanly */
    assert(gcomp_unpack_w30r(pack_w30r(0u, 1023u, 383u, 3u)) == 0xff00ff00u);
    assert(gcomp_unpack_w30r(pack_w30r(1023u, 0u, 950u, 2u)) == 0xffff00ffu);

    /* 2. Exhaustive R10k (BE 10-10-10-2 RGBx) check */
    for (uint32_t v = 0u; v < 1024u; v++) {
        uint32_t exact = (v * 255u + 511u) / 1023u;
        assert(gcomp_u10_to_u8(v) == exact);
    }
    assert(gcomp_unpack_r10k_word(pack_r10k_le_word(0u, 0u, 0u, 3u)) == 0xff000000u);
    assert(gcomp_unpack_r10k_word(pack_r10k_le_word(1023u, 1023u, 1023u, 0u)) == 0xffffffffu);
    assert(gcomp_unpack_r10k_word(pack_r10k_le_word(1023u, 0u, 0u, 3u)) == 0xffff0000u);
    assert(gcomp_unpack_r10k_word(pack_r10k_le_word(0u, 1023u, 0u, 2u)) == 0xff00ff00u);
    assert(gcomp_unpack_r10k_word(pack_r10k_le_word(0u, 0u, 1023u, 1u)) == 0xff0000ffu);
    /* Verify exact big-endian byte layout in memory: byte0=R[9:2] */
    uint8_t r10k_red_bytes[4] = { 0xffu, 0xc0u, 0x00u, 0x03u };
    uint32_t r10k_red_word = 0u;
    memcpy(&r10k_red_word, r10k_red_bytes, 4u);
    assert(gcomp_unpack_r10k_word(r10k_red_word) == 0xffff0000u);

    /* 3. RGBA8888 -> BGRA8888 swap */
    assert(gcomp_swap_rb(0x80332211u) == 0x80112233u);

    /* 4. Exhaustive gcomp_mul255 (all 65,536 pairs) & premul BGRA alpha-over */
    for (uint32_t a = 0u; a < 256u; a++) {
        for (uint32_t b = 0u; b < 256u; b++) {
            assert(gcomp_mul255(a, b) == (a * b + 127u) / 255u);
        }
    }
    assert(gcomp_blend_premul_bgra(0xff112233u, 0x00abcdefu) == 0xff112233u);
    assert(gcomp_blend_premul_bgra(0xff112233u, 0xff445566u) == 0xff445566u);
    /* 50% premul white (A=128, RGB=128) over opaque black (0xff000000) -> 0xff808080 */
    assert(gcomp_blend_premul_bgra(0xff000000u, 0x80808080u) == 0xff808080u);
    /* Saturation clamp when premul exceeds 255 */
    assert(gcomp_blend_premul_bgra(0xffffffffu, 0x80ffffffu) == 0xffffffffu);

    /* 5. NV12 420v (BT.709 & BT.601 video range) & 420f (BT.709 & BT.601 full range) */
    check_rgb_close(gcomp_yuv_to_bgra(16u, 128u, 128u, 0u, GCOMP_MATRIX_BT709), 0u, 0u, 0u, 0u);
    check_rgb_close(gcomp_yuv_to_bgra(0u, 128u, 128u, 0u, GCOMP_MATRIX_BT709), 0u, 0u, 0u, 0u);
    check_rgb_close(gcomp_yuv_to_bgra(235u, 128u, 128u, 0u, GCOMP_MATRIX_BT709), 255u, 255u, 255u, 0u);
    check_rgb_close(gcomp_yuv_to_bgra(255u, 128u, 128u, 0u, GCOMP_MATRIX_BT709), 255u, 255u, 255u, 0u);
    /* BT.709 video-range primaries: R(63,102,240), G(173,42,26), B(32,240,118) */
    check_rgb_close(gcomp_yuv_to_bgra(63u, 102u, 240u, 0u, GCOMP_MATRIX_BT709), 255u, 0u, 0u, 1u);
    check_rgb_close(gcomp_yuv_to_bgra(173u, 42u, 26u, 0u, GCOMP_MATRIX_BT709), 0u, 255u, 0u, 1u);
    check_rgb_close(gcomp_yuv_to_bgra(32u, 240u, 118u, 0u, GCOMP_MATRIX_BT709), 0u, 0u, 255u, 1u);

    /* BT.709 full-range (420f) */
    check_rgb_close(gcomp_yuv_to_bgra(0u, 128u, 128u, 1u, GCOMP_MATRIX_BT709), 0u, 0u, 0u, 0u);
    check_rgb_close(gcomp_yuv_to_bgra(255u, 128u, 128u, 1u, GCOMP_MATRIX_BT709), 255u, 255u, 255u, 0u);
    check_rgb_close(gcomp_yuv_to_bgra(54u, 99u, 255u, 1u, GCOMP_MATRIX_BT709), 255u, 0u, 0u, 2u);
    check_rgb_close(gcomp_yuv_to_bgra(182u, 30u, 12u, 1u, GCOMP_MATRIX_BT709), 0u, 255u, 0u, 2u);
    check_rgb_close(gcomp_yuv_to_bgra(18u, 255u, 116u, 1u, GCOMP_MATRIX_BT709), 0u, 0u, 255u, 2u);

    /* BT.601 video & full range */
    check_rgb_close(gcomp_yuv_to_bgra(81u, 90u, 240u, 0u, GCOMP_MATRIX_BT601), 255u, 0u, 0u, 2u);
    check_rgb_close(gcomp_yuv_to_bgra(145u, 54u, 34u, 0u, GCOMP_MATRIX_BT601), 0u, 255u, 0u, 2u);
    check_rgb_close(gcomp_yuv_to_bgra(41u, 240u, 110u, 0u, GCOMP_MATRIX_BT601), 0u, 0u, 255u, 2u);
    check_rgb_close(gcomp_yuv_to_bgra(76u, 85u, 255u, 1u, GCOMP_MATRIX_BT601), 255u, 0u, 0u, 2u);
    check_rgb_close(gcomp_yuv_to_bgra(150u, 44u, 21u, 1u, GCOMP_MATRIX_BT601), 0u, 255u, 0u, 2u);
    check_rgb_close(gcomp_yuv_to_bgra(29u, 255u, 107u, 1u, GCOMP_MATRIX_BT601), 0u, 0u, 255u, 2u);
}

static void test_stripe_partitioner(void)
{
    const unsigned heights[] = { 0u, 1u, 2u, 3u, 4u, 5u, 7u, 63u, 64u, 65u, 2779u, 2780u };
    const unsigned bases[] = { 0u, 17u, 513u };
    for (unsigned bi = 0u; bi < sizeof(bases) / sizeof(bases[0]); bi++) {
        for (unsigned hi = 0u; hi < sizeof(heights) / sizeof(heights[0]); hi++) {
            unsigned y0 = bases[bi];
            unsigned y1 = y0 + heights[hi];
            for (unsigned threads = 1u; threads <= GCOMP_MAX_THREADS; threads++) {
                unsigned cursor = y0;
                unsigned active = 0u;
                for (unsigned tid = 0u; tid < threads; tid++) {
                    unsigned ys = 0u, ye = 0u;
                    unsigned ok = giulia_comp_stripe_bounds(y0, y1, tid, threads, &ys, &ye);
                    if (ok) {
                        assert(ys == cursor && ye > ys && ye <= y1);
                        cursor = ye;
                        active++;
                    }
                }
                assert(cursor == y1);
                if (heights[hi] == 0u) assert(active == 0u);
                else assert(active >= 1u && active <= threads);
            }
        }
    }
    unsigned ys = 1u, ye = 1u;
    assert(giulia_comp_stripe_bounds(10u, 100u, 0u, 0u, &ys, &ye) == 0u);
    assert(giulia_comp_stripe_bounds(10u, 100u, 4u, 4u, &ys, &ye) == 0u);
    assert(giulia_comp_stripe_bounds(100u, 10u, 0u, 4u, &ys, &ye) == 0u);
}

static void test_multiformat_4thread_seam_continuity(void)
{
    const size_t panel_bytes = (size_t)GD_STRIDE * (size_t)GD_HEIGHT;
    uint32_t *guard1 = (uint32_t *)malloc(panel_bytes + 128u);
    uint32_t *guard4 = (uint32_t *)malloc(panel_bytes + 128u);
    assert(guard1 && guard4);
    uint32_t *fb1 = guard1 + 16u;
    uint32_t *fb4 = guard4 + 16u;

    /* Real PosterBoard iOS surface geometry: 1125x2436, bpr=4608 (64B aligned) */
    const unsigned W = GD_CANVAS_W, H = GD_CANVAS_H, BPR = 4608u;
    uint8_t *packed_buf = (uint8_t *)malloc((size_t)BPR * (size_t)H);
    assert(packed_buf != NULL);

    /* NV12 page-aligned separate Plane 0 (Y) & Plane 1 (UV) matching SweetSurface layout */
    const unsigned Y_BPR = 1152u;
    const size_t Y_SIZE = (size_t)Y_BPR * (size_t)H;
    const size_t UV_OFF = (Y_SIZE + 16383u) & ~(size_t)16383u; /* 16 KiB page aligned */
    const unsigned UV_H = (H + 1u) >> 1;
    const unsigned UV_BPR = 1152u;
    const size_t NV12_TOTAL = UV_OFF + (size_t)UV_BPR * (size_t)UV_H;
    uint8_t *nv12_buf = (uint8_t *)malloc(NV12_TOTAL);
    assert(nv12_buf != NULL);

    struct gcomp_frame_plan *plan1 = (struct gcomp_frame_plan *)calloc(1u, sizeof(*plan1));
    struct gcomp_frame_plan *plan4 = (struct gcomp_frame_plan *)calloc(1u, sizeof(*plan4));
    assert(plan1 && plan4);

    const uint32_t formats[] = {
        GCOMP_FMT_BGRA, GCOMP_FMT_RGBA, GCOMP_FMT_W30R,
        GCOMP_FMT_R10K, GCOMP_FMT_420V, GCOMP_FMT_420F
    };
    struct gcomp_state st_stats;
    gcomp_state_init(&st_stats);

    for (unsigned fi = 0u; fi < sizeof(formats) / sizeof(formats[0]); fi++) {
        uint32_t fmt = formats[fi];
        memset(guard1, 0xa5, panel_bytes + 128u);
        memset(guard4, 0xa5, panel_bytes + 128u);

        struct gcomp_surface_desc d;
        gcomp_zero_bytes(&d, sizeof(d));
        d.surface_id = 10u + fi;
        d.pixel_format = fmt;
        d.surface_seed = 1u + fi;
        d.width = W;
        d.height = H;
        d.src.x = 0; d.src.y = 0; d.src.w = (int32_t)W; d.src.h = (int32_t)H;
        d.dst.x = 0; d.dst.y = 0; d.dst.w = (int32_t)W; d.dst.h = (int32_t)H;
        d.matrix = GCOMP_MATRIX_BT709;
        d.enabled = 1u;

        if (gcomp_format_is_yuv(fmt)) {
            for (unsigned y = 0u; y < H; y++) {
                uint8_t *yr = nv12_buf + (size_t)y * (size_t)Y_BPR;
                for (unsigned x = 0u; x < W; x++) {
                    yr[x] = (uint8_t)(16u + ((x + y) % 220u));
                }
            }
            for (unsigned y = 0u; y < UV_H; y++) {
                uint8_t *uvr = nv12_buf + UV_OFF + (size_t)y * (size_t)UV_BPR;
                for (unsigned x = 0u; x < ((W + 1u) >> 1); x++) {
                    uvr[x * 2u] = (uint8_t)(48u + ((x * 3u + y) & 0x7fu));
                    uvr[x * 2u + 1u] = (uint8_t)(64u + ((y * 5u + x) & 0x7fu));
                }
            }
            /* Corner pixel (0,0): pure BT.709 video/full white */
            nv12_buf[0] = (fmt == GCOMP_FMT_420F) ? 255u : 235u;
            nv12_buf[UV_OFF] = 128u;
            nv12_buf[UV_OFF + 1u] = 128u;
            d.plane0 = nv12_buf;
            d.plane0_bytes = NV12_TOTAL;
            d.plane0_offset = 0u;
            d.plane0_stride = Y_BPR;
            d.plane1 = nv12_buf;
            d.plane1_bytes = NV12_TOTAL;
            d.plane1_offset = UV_OFF;
            d.plane1_stride = UV_BPR;
        } else {
            for (unsigned y = 0u; y < H; y++) {
                uint32_t *row = (uint32_t *)(void *)(packed_buf + (size_t)y * (size_t)BPR);
                for (unsigned x = 0u; x < W; x++) {
                    if (fmt == GCOMP_FMT_BGRA) {
                        row[x] = 0xff000000u | ((x & 0xffu) << 16) | ((y & 0xffu) << 8) | ((x ^ y) & 0xffu);
                    } else if (fmt == GCOMP_FMT_RGBA) {
                        row[x] = 0xff000000u | (((x ^ y) & 0xffu) << 16) | ((y & 0xffu) << 8) | (x & 0xffu);
                    } else if (fmt == GCOMP_FMT_W30R) {
                        row[x] = pack_w30r(384u + ((x * 2u) % 511u), 384u + ((y * 2u) % 511u), 384u + (((x + y) * 2u) % 511u), 0u);
                    } else {
                        row[x] = pack_r10k_le_word((x * 4u) & 0x3ffu, (y * 4u) & 0x3ffu, ((x + y) * 4u) & 0x3ffu, 0u);
                    }
                }
            }
            /* Pixel (0,0) sentinel: pure red (0xffff0000) across all packed formats */
            uint32_t *row0 = (uint32_t *)(void *)packed_buf;
            if (fmt == GCOMP_FMT_BGRA) row0[0] = 0xffff0000u;
            else if (fmt == GCOMP_FMT_RGBA) row0[0] = 0xff0000ffu;
            else if (fmt == GCOMP_FMT_W30R) row0[0] = pack_w30r(894u, 384u, 384u, 0u);
            else row0[0] = pack_r10k_le_word(1023u, 0u, 0u, 0u);
            d.plane0 = packed_buf;
            d.plane0_bytes = (size_t)BPR * (size_t)H;
            d.plane0_offset = 0u;
            d.plane0_stride = BPR;
        }

        struct gcomp_state st1, st4;
        gcomp_state_init(&st1);
        gcomp_state_init(&st4);
        assert(gcomp_prepare_frame(&st1, plan1, 0u, 0u, &d, 1u, panel_bytes) == GCOMP_DECISION_FULL);
        assert(gcomp_prepare_frame(&st4, plan4, 0u, 0u, &d, 1u, panel_bytes) == GCOMP_DECISION_FULL);
        render_with_threads(plan1, fb1, 1u);
        render_with_threads(plan4, fb4, 4u);
        assert(memcmp(fb1, fb4, panel_bytes) == 0);
        if (gcomp_format_is_yuv(fmt)) {
            assert(fb4[0] == 0xffffffffu);
        } else {
            assert(fb4[0] == 0xffff0000u);
        }
        /* Guard bands untouched */
        for (unsigned g = 0u; g < 16u; g++) {
            assert(guard1[g] == 0xa5a5a5a5u && guard1[16u + panel_bytes / 4u + g] == 0xa5a5a5a5u);
            assert(guard4[g] == 0xa5a5a5a5u && guard4[16u + panel_bytes / 4u + g] == 0xa5a5a5a5u);
        }
        /* Accumulate format counters on shared state */
        unsigned dec = gcomp_prepare_frame(&st_stats, plan4, 0u, 0u, &d, 1u, panel_bytes);
        assert(dec == GCOMP_DECISION_FULL);
        gcomp_commit_frame(&st_stats, plan4);
    }
    assert(st_stats.stats.full_blits == 6ULL);
    assert(st_stats.stats.layers_composited == 6ULL);
    assert(st_stats.stats.w30r_frames == 2ULL); /* w30r + R10k */
    assert(st_stats.stats.yuv_frames == 2ULL);  /* 420v + 420f */

    free(plan1);
    free(plan4);
    free(nv12_buf);
    free(packed_buf);
    free(guard1);
    free(guard4);
}

static void test_3slot_persistence_and_coherence(void)
{
    const size_t panel_bytes = (size_t)GD_STRIDE * (size_t)GD_HEIGHT;
    uint32_t *slots[GCOMP_MAX_SLOTS];
    for (unsigned s = 0u; s < GCOMP_MAX_SLOTS; s++) {
        slots[s] = (uint32_t *)malloc(panel_bytes);
        assert(slots[s] != NULL);
        /* Poison uninitialized slots with distinct garbage to catch any ghosting! */
        memset(slots[s], (int)(0x30u + s * 0x20u), panel_bytes);
    }
    uint32_t *oracle = (uint32_t *)malloc(panel_bytes);
    assert(oracle != NULL);

    /* Surfaces:
     * L0a: fullscreen BGRA (1125x2436)
     * L0b: fullscreen w30r PosterBoard (1125x2436, bpr=4608)
     * L1:  small premultiplied BGRA overlay (200x160)
     * L2:  small w30r widget (160x160)
     * L3:  small NV12 420v video (240x160, contiguous + bi-planar)
     * L4:  small RGBA overlay (160x120)
     */
    const unsigned FW = GD_CANVAS_W, FH = GD_CANVAS_H, FBPR = 4608u;
    uint8_t *bg_bgra = (uint8_t *)malloc((size_t)FBPR * (size_t)FH);
    uint8_t *bg_w30r = (uint8_t *)malloc((size_t)FBPR * (size_t)FH);
    uint32_t *ov_bgra = (uint32_t *)malloc(200u * 160u * 4u);
    uint32_t *ov_w30r = (uint32_t *)malloc(160u * 160u * 4u);
    uint32_t *ov_rgba = (uint32_t *)malloc(160u * 120u * 4u);
    uint8_t *vid_y = (uint8_t *)malloc(240u * 160u);
    uint8_t *vid_uv = (uint8_t *)malloc(240u * 80u);
    assert(bg_bgra && bg_w30r && ov_bgra && ov_w30r && ov_rgba && vid_y && vid_uv);

    for (unsigned y = 0u; y < FH; y++) {
        uint32_t *r0 = (uint32_t *)(void *)(bg_bgra + (size_t)y * (size_t)FBPR);
        uint32_t *r1 = (uint32_t *)(void *)(bg_w30r + (size_t)y * (size_t)FBPR);
        for (unsigned x = 0u; x < FW; x++) {
            r0[x] = 0xff102030u + ((x & 0x3fu) << 16) + ((y & 0x3fu) << 8);
            r1[x] = pack_w30r(384u + ((x & 0xffu) * 2u), 500u, 384u + ((y & 0xffu) * 2u), 0u);
        }
    }
    for (unsigned i = 0u; i < 200u * 160u; i++) ov_bgra[i] = 0x80802010u; /* 50% premul */
    for (unsigned i = 0u; i < 160u * 160u; i++) ov_w30r[i] = pack_w30r(894u, 639u, 384u, 0u);
    for (unsigned i = 0u; i < 160u * 120u; i++) ov_rgba[i] = 0xff2244ccu;
    memset(vid_y, 173, 240u * 160u);
    for (unsigned i = 0u; i < 120u * 80u; i++) { vid_uv[i * 2u] = 42u; vid_uv[i * 2u + 1u] = 26u; }

    struct gcomp_state st;
    gcomp_state_init(&st);
    struct gcomp_frame_plan *plan = (struct gcomp_frame_plan *)calloc(1u, sizeof(*plan));
    assert(plan != NULL);

    struct gcomp_surface_desc layers[GCOMP_MAX_LAYERS];
    gcomp_zero_bytes(layers, sizeof(layers));

    /* Layer 0: fullscreen BGRA */
    layers[0].surface_id = 2u;
    layers[0].pixel_format = GCOMP_FMT_BGRA;
    layers[0].surface_seed = 1u;
    layers[0].width = FW; layers[0].height = FH;
    layers[0].plane0 = bg_bgra; layers[0].plane0_bytes = (size_t)FBPR * (size_t)FH;
    layers[0].plane0_stride = FBPR;
    layers[0].src.w = (int32_t)FW; layers[0].src.h = (int32_t)FH;
    layers[0].dst.w = (int32_t)FW; layers[0].dst.h = (int32_t)FH;
    layers[0].enabled = 1u;

    unsigned active_slot = 0u;
    unsigned next_slot = 1u;

    /* Helper macro-like sequence: 14 distinct frames across 3 rotating slots */
    for (unsigned f = 0u; f < 14u; f++) {
        unsigned expect_skip = 0u;
        unsigned expect_partial = 0u;
        if (f == 0u) {
            /* Frame 0: initial fullscreen BGRA onto slot 1 */
        } else if (f == 1u) {
            /* Frame 1: exact repeat -> MUST SKIP! */
            expect_skip = 1u;
        } else if (f == 2u) {
            /* Frame 2: add semi-transparent Layer 1 overlay at (100, 200) -> slot 2 (first time -> FULL) */
            layers[1].surface_id = 11u;
            layers[1].pixel_format = GCOMP_FMT_BGRA;
            layers[1].surface_seed = 1u;
            layers[1].width = 200u; layers[1].height = 160u;
            layers[1].plane0 = ov_bgra; layers[1].plane0_bytes = 200u * 160u * 4u;
            layers[1].plane0_stride = 200u * 4u;
            layers[1].src.w = 200; layers[1].src.h = 160;
            layers[1].dst.x = 100; layers[1].dst.y = 200; layers[1].dst.w = 200; layers[1].dst.h = 160;
            layers[1].blend = 1u;
            layers[1].enabled = 1u;
        } else if (f == 3u) {
            /* Frame 3: add w30r Layer 2 at (500, 600) -> slot 0 (first time -> FULL) */
            layers[2].surface_id = 12u;
            layers[2].pixel_format = GCOMP_FMT_W30R;
            layers[2].surface_seed = 1u;
            layers[2].width = 160u; layers[2].height = 160u;
            layers[2].plane0 = ov_w30r; layers[2].plane0_bytes = 160u * 160u * 4u;
            layers[2].plane0_stride = 160u * 4u;
            layers[2].src.w = 160; layers[2].src.h = 160;
            layers[2].dst.x = 500; layers[2].dst.y = 600; layers[2].dst.w = 160; layers[2].dst.h = 160;
            layers[2].enabled = 1u;
        } else if (f == 4u) {
            /* Frame 4: move Layer 1 from (100,200) to (260,340) -> slot 1 ALREADY valid -> PARTIAL!
             * Must repair slot 1's accumulated damage (old L1 + L2 + new L1) with zero ghosting! */
            layers[1].dst.x = 260; layers[1].dst.y = 340;
            expect_partial = 1u;
        } else if (f == 5u) {
            /* Frame 5: update Layer 1 pixels + seed -> slot 2 -> PARTIAL! */
            for (unsigned i = 0u; i < 200u * 160u; i++) ov_bgra[i] = 0xc0209040u;
            layers[1].surface_seed = 2u;
            expect_partial = 1u;
        } else if (f == 6u) {
            /* Frame 6: add NV12 420v Layer 3 video at (600, 1200) -> slot 0 -> PARTIAL! */
            layers[3].surface_id = 13u;
            layers[3].pixel_format = GCOMP_FMT_420V;
            layers[3].surface_seed = 1u;
            layers[3].width = 240u; layers[3].height = 160u;
            layers[3].plane0 = vid_y; layers[3].plane0_bytes = 240u * 160u; layers[3].plane0_stride = 240u;
            layers[3].plane1 = vid_uv; layers[3].plane1_bytes = 240u * 80u; layers[3].plane1_stride = 240u;
            layers[3].src.w = 240; layers[3].src.h = 160;
            layers[3].dst.x = 600; layers[3].dst.y = 1200; layers[3].dst.w = 240; layers[3].dst.h = 160;
            layers[3].matrix = GCOMP_MATRIX_BT709;
            layers[3].enabled = 1u;
            expect_partial = 1u;
        } else if (f == 7u) {
            /* Frame 7: next video frame (420v seed=2) -> slot 1 -> PARTIAL! */
            memset(vid_y, 63, 240u * 160u);
            for (unsigned i = 0u; i < 120u * 80u; i++) { vid_uv[i * 2u] = 102u; vid_uv[i * 2u + 1u] = 240u; }
            layers[3].surface_seed = 2u;
            expect_partial = 1u;
        } else if (f == 8u) {
            /* Frame 8: disable Layer 1 & Layer 3 -> uncovers Layer 0 -> slot 2 -> PARTIAL! */
            layers[1].enabled = 0u;
            layers[3].enabled = 0u;
            expect_partial = 1u;
        } else if (f == 9u) {
            /* Frame 9: switch Layer 0 to fullscreen PosterBoard w30r -> slot 0 -> FULL! */
            layers[0].surface_id = 57u;
            layers[0].pixel_format = GCOMP_FMT_W30R;
            layers[0].surface_seed = 10u;
            layers[0].plane0 = bg_w30r;
            layers[2].enabled = 0u;
        } else if (f == 10u) {
            /* Frame 10: exact repeat of PosterBoard w30r -> MUST SKIP! */
            expect_skip = 1u;
        } else if (f == 11u) {
            /* Frame 11: bare background (Layer 0 off) + small RGBA Layer 1 at (100,100) -> clear_repair! */
            layers[0].enabled = 0u;
            layers[1].surface_id = 14u;
            layers[1].pixel_format = GCOMP_FMT_RGBA;
            layers[1].surface_seed = 1u;
            layers[1].width = 160u; layers[1].height = 120u;
            layers[1].plane0 = ov_rgba; layers[1].plane0_bytes = 160u * 120u * 4u;
            layers[1].plane0_stride = 160u * 4u;
            layers[1].src.w = 160; layers[1].src.h = 120;
            layers[1].dst.x = 100; layers[1].dst.y = 100; layers[1].dst.w = 160; layers[1].dst.h = 120;
            layers[1].blend = 0u;
            layers[1].enabled = 1u;
        } else if (f == 12u) {
            /* Frame 12: move bare-background RGBA Layer 1 to (400, 500) -> old rect cleared to black! */
            layers[1].dst.x = 400; layers[1].dst.y = 500;
        } else if (f == 13u) {
            /* Frame 13: untracked surface (seed=0, content_hash=0) modifies 1 pixel -> MUST NOT SKIP! */
            layers[1].surface_seed = 0u;
            layers[1].content_hash = 0u;
            ov_rgba[0] = 0xff99aa11u;
        }

        unsigned target = next_slot;
        unsigned dec = gcomp_prepare_frame(&st, plan, target, active_slot, layers, GCOMP_MAX_LAYERS, panel_bytes);
        if (expect_skip) {
            assert(dec == GCOMP_DECISION_SKIP);
            gcomp_commit_frame(&st, plan);
            /* Active slot MUST still match oracle bit-for-bit without touching target slot */
            render_oracle(oracle, panel_bytes, layers, GCOMP_MAX_LAYERS);
            assert(memcmp(slots[active_slot], oracle, panel_bytes) == 0);
            continue;
        }
        assert(dec == GCOMP_DECISION_FULL || dec == GCOMP_DECISION_PARTIAL);
        if (expect_partial) {
            assert(dec == GCOMP_DECISION_PARTIAL);
            assert(plan->repair.x1 - plan->repair.x0 < GD_WIDTH ||
                   plan->repair.y1 - plan->repair.y0 < GD_HEIGHT);
        }
        render_with_threads(plan, slots[target], 4u);
        gcomp_commit_frame(&st, plan);
        active_slot = target;
        next_slot = (target + 1u) % GCOMP_MAX_SLOTS;

        /* Verify EVERY frame bit-for-bit against clean single-pass full-frame oracle! */
        render_oracle(oracle, panel_bytes, layers, GCOMP_MAX_LAYERS);
        assert(memcmp(slots[active_slot], oracle, panel_bytes) == 0);
    }

    assert(st.stats.dirty_skips >= 2ULL);
    assert(st.stats.partial_blits >= 5ULL);
    assert(st.stats.full_blits >= 4ULL);
    assert(st.stats.w30r_frames >= 2ULL);
    assert(st.stats.yuv_frames >= 2ULL);

    /* Explicit sync + invalidation sanity */
    gcomp_sync_slot_from(&st, 2u, active_slot);
    assert(st.slot_valid[2] == st.slot_valid[active_slot] && st.slot_gen[2] == st.slot_gen[active_slot]);
    gcomp_invalidate_all(&st);
    for (unsigned s = 0u; s < GCOMP_MAX_SLOTS; s++) assert(st.slot_valid[s] == 0u);

    free(plan);
    free(vid_uv); free(vid_y);
    free(ov_rgba); free(ov_w30r); free(ov_bgra);
    free(bg_w30r); free(bg_bgra);
    free(oracle);
    for (unsigned s = 0u; s < GCOMP_MAX_SLOTS; s++) free(slots[s]);
}

static void test_fuzz_and_bounds_safety(void)
{
    const size_t panel_bytes = (size_t)GD_STRIDE * (size_t)GD_HEIGHT;
    uint32_t small_rgb[64];
    uint8_t small_y[64], small_uv[32];
    memset(small_rgb, 0x77, sizeof(small_rgb));
    memset(small_y, 128, sizeof(small_y));
    memset(small_uv, 128, sizeof(small_uv));

    struct gcomp_state st;
    gcomp_state_init(&st);
    struct gcomp_frame_plan *plan = (struct gcomp_frame_plan *)calloc(1u, sizeof(*plan));
    assert(plan != NULL);

    /* Base valid 8x8 BGRA descriptor */
    struct gcomp_surface_desc base;
    gcomp_zero_bytes(&base, sizeof(base));
    base.surface_id = 1u;
    base.pixel_format = GCOMP_FMT_BGRA;
    base.surface_seed = 1u;
    base.width = 8u; base.height = 8u;
    base.plane0 = small_rgb; base.plane0_bytes = sizeof(small_rgb); base.plane0_stride = 32u;
    base.src.w = 8; base.src.h = 8;
    base.dst.w = 8; base.dst.h = 8;
    base.enabled = 1u;

    /* Valid sanity */
    assert(gcomp_validate_surface(&base, NULL, NULL, NULL, NULL, NULL) == 1u);

    /* Reject invalid geometry, alignment, FourCC, and truncated buffers */
    struct gcomp_surface_desc bad;
    bad = base; bad.plane0 = NULL;
    assert(gcomp_validate_surface(&bad, NULL, NULL, NULL, NULL, NULL) == 0u);
    bad = base; bad.plane0 = (const uint8_t *)small_rgb + 1u;
    assert(gcomp_validate_surface(&bad, NULL, NULL, NULL, NULL, NULL) == 0u);
    bad = base; bad.plane0_offset = 2u;
    assert(gcomp_validate_surface(&bad, NULL, NULL, NULL, NULL, NULL) == 0u);
    bad = base; bad.plane0_stride = 30u;
    assert(gcomp_validate_surface(&bad, NULL, NULL, NULL, NULL, NULL) == 0u);
    bad = base; bad.plane0_bytes = sizeof(small_rgb) - 1u;
    assert(gcomp_validate_surface(&bad, NULL, NULL, NULL, NULL, NULL) == 0u);
    bad = base; bad.width = 0u;
    assert(gcomp_validate_surface(&bad, NULL, NULL, NULL, NULL, NULL) == 0u);
    bad = base; bad.width = GCOMP_MAX_DIM + 1u;
    assert(gcomp_validate_surface(&bad, NULL, NULL, NULL, NULL, NULL) == 0u);
    bad = base; bad.src.x = -1;
    assert(gcomp_validate_surface(&bad, NULL, NULL, NULL, NULL, NULL) == 0u);
    bad = base; bad.src.x = 0x7fffffff;
    assert(gcomp_validate_surface(&bad, NULL, NULL, NULL, NULL, NULL) == 0u);
    bad = base; bad.src.w = 9;
    assert(gcomp_validate_surface(&bad, NULL, NULL, NULL, NULL, NULL) == 0u);
    bad = base; bad.dst.x = (int32_t)GD_CANVAS_W;
    assert(gcomp_validate_surface(&bad, NULL, NULL, NULL, NULL, NULL) == 0u);
    bad = base; bad.dst.x = -20; bad.dst.w = 10;
    assert(gcomp_validate_surface(&bad, NULL, NULL, NULL, NULL, NULL) == 0u);
    /* Unsupported FourCCs observed in iOS (A008, L008) safely rejected */
    bad = base; bad.pixel_format = 0x41303038u;
    assert(gcomp_validate_surface(&bad, NULL, NULL, NULL, NULL, NULL) == 0u);
    bad = base; bad.pixel_format = 0x4c303038u;
    assert(gcomp_validate_surface(&bad, NULL, NULL, NULL, NULL, NULL) == 0u);

    /* NV12 bounds checks: truncated Y plane or UV plane by 1 byte rejected */
    struct gcomp_surface_desc yuv;
    gcomp_zero_bytes(&yuv, sizeof(yuv));
    yuv.surface_id = 2u;
    yuv.pixel_format = GCOMP_FMT_420V;
    yuv.width = 8u; yuv.height = 8u;
    yuv.plane0 = small_y; yuv.plane0_bytes = 64u; yuv.plane0_stride = 8u;
    yuv.plane1 = small_uv; yuv.plane1_bytes = 32u; yuv.plane1_stride = 8u;
    yuv.src.w = 8; yuv.src.h = 8;
    yuv.dst.w = 8; yuv.dst.h = 8;
    yuv.enabled = 1u;
    assert(gcomp_validate_surface(&yuv, NULL, NULL, NULL, NULL, NULL) == 1u);
    bad = yuv; bad.plane0_bytes = 63u;
    assert(gcomp_validate_surface(&bad, NULL, NULL, NULL, NULL, NULL) == 0u);
    bad = yuv; bad.plane1_bytes = 31u;
    assert(gcomp_validate_surface(&bad, NULL, NULL, NULL, NULL, NULL) == 0u);
    bad = yuv; bad.plane1_stride = 6u;
    assert(gcomp_validate_surface(&bad, NULL, NULL, NULL, NULL, NULL) == 0u);
    /* Contiguous NV12 (plane1 == NULL) rejects buffer smaller than Y+UV */
    bad = yuv; bad.plane1 = NULL; bad.plane1_stride = 0u; bad.plane0_bytes = 95u;
    assert(gcomp_validate_surface(&bad, NULL, NULL, NULL, NULL, NULL) == 0u);

    /* Slot & panel_bytes bounds */
    assert(gcomp_prepare_frame(&st, plan, GCOMP_MAX_SLOTS, 0u, &base, 1u, panel_bytes) == GCOMP_DECISION_EMPTY);
    assert(gcomp_prepare_frame(&st, plan, 0u, GCOMP_MAX_SLOTS, &base, 1u, panel_bytes) == GCOMP_DECISION_EMPTY);
    assert(gcomp_prepare_frame(&st, plan, 0u, 0u, &base, 1u, panel_bytes - 1u) == GCOMP_DECISION_EMPTY);

    /* Negative destination origin clips cleanly without shifting source content */
    struct gcomp_panel_rect clipped_bbox;
    bad = base; bad.dst.x = -4; bad.dst.y = -4; bad.dst.w = 8; bad.dst.h = 8;
    assert(gcomp_validate_surface(&bad, &clipped_bbox, NULL, NULL, NULL, NULL) == 1u);
    assert(clipped_bbox.x0 == 0u && clipped_bbox.y0 == 0u && clipped_bbox.x1 > 0u && clipped_bbox.y1 > 0u);

    free(plan);
}

int main(void)
{
    test_pixel_converters();
    test_stripe_partitioner();
    test_multiformat_4thread_seam_continuity();
    test_3slot_persistence_and_coherence();
    test_fuzz_and_bounds_safety();
    puts("Wave 9B display compositor: BGRA/RGBA/w30r/R10k/420v/420f, 3-slot dirty coherence, 4-thread seams & bounds safety passed");
    return 0;
}
