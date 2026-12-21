/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Include after AppleCLCD's definition. The first successfully started panel
 * retains its provider until reboot, so USB captures never use a stale mapping.
 * Capture and present share a separate lock; USB transmission happens later.
 */
#ifndef GIULIA_SCREEN_FRAMEBUFFER_INC
#define GIULIA_SCREEN_FRAMEBUFFER_INC 1

enum {
    GIULIA_OVERLAY_SLOTS = 4u,
    GIULIA_OVERLAY_MAX_DIM = 64u,
    GIULIA_OVERLAY_MAX_PIXELS = GIULIA_OVERLAY_MAX_DIM * GIULIA_OVERLAY_MAX_DIM
};

struct giulia_overlay_slot {
    unsigned src_w, src_h;
    unsigned dst_x, dst_y;
    unsigned scale, border_px;
    uint32_t border_bgra;
    uint32_t valid;
    uint32_t rgba[GIULIA_OVERLAY_MAX_PIXELS];
};

static AppleCLCD *giulia_screen_framebuffer;
static struct giulia_overlay_slot giulia_overlay_slots[GIULIA_OVERLAY_SLOTS];
static uint32_t giulia_overlay_active_mask;
static void (*giulia_screen_overlay_clear_cb)(AppleCLCD *fb);

static inline void giulia_screen_dsb(void)
{
#if defined(__aarch64__)
    __asm__ volatile("dsb sy" ::: "memory");
#else
    __sync_synchronize();
#endif
}

static void giulia_screen_blit_rgba_tile(volatile uint32_t *pixels,
                                         const uint32_t *rgba,
                                         unsigned src_w, unsigned src_h,
                                         unsigned dst_x, unsigned dst_y,
                                         unsigned scale,
                                         unsigned border_px,
                                         uint32_t border_bgra)
{
    const size_t stride_px = GD_STRIDE / 4u;
    const unsigned draw_w = src_w * scale;
    const unsigned draw_h = src_h * scale;
    const unsigned outer_x0 = dst_x - border_px;
    const unsigned outer_y0 = dst_y - border_px;
    const unsigned outer_x1 = dst_x + draw_w + border_px;
    const unsigned outer_y1 = dst_y + draw_h + border_px;
    if (border_px) {
        for (unsigned y = outer_y0; y < dst_y; y++) {
            volatile uint32_t *row = pixels + (size_t)y * stride_px;
            for (unsigned x = outer_x0; x < outer_x1; x++) row[x] = border_bgra;
        }
        for (unsigned y = dst_y + draw_h; y < outer_y1; y++) {
            volatile uint32_t *row = pixels + (size_t)y * stride_px;
            for (unsigned x = outer_x0; x < outer_x1; x++) row[x] = border_bgra;
        }
        for (unsigned y = dst_y; y < dst_y + draw_h; y++) {
            volatile uint32_t *row = pixels + (size_t)y * stride_px;
            for (unsigned x = outer_x0; x < dst_x; x++) row[x] = border_bgra;
            for (unsigned x = dst_x + draw_w; x < outer_x1; x++) row[x] = border_bgra;
        }
    }
    for (unsigned sy = 0u; sy < src_h; sy++) {
        const uint32_t *src_row = rgba + (size_t)sy * src_w;
        unsigned py_base = dst_y + sy * scale;
        for (unsigned sx = 0u; sx < src_w; sx++) {
            uint32_t p = src_row[sx];
            uint32_t bgra = 0xff000000u | (p & 0x0000ff00u) |
                            ((p & 0x000000ffu) << 16) | ((p & 0x00ff0000u) >> 16);
            unsigned px_base = dst_x + sx * scale;
            for (unsigned dy = 0u; dy < scale; dy++) {
                volatile uint32_t *row = pixels + (size_t)(py_base + dy) * stride_px + px_base;
                for (unsigned dx = 0u; dx < scale; dx++) row[dx] = bgra;
            }
        }
    }
}

static int giulia_screen_tile_bounds_ok(unsigned src_w, unsigned src_h,
                                        unsigned dst_x, unsigned dst_y,
                                        unsigned scale, unsigned border_px,
                                        unsigned max_dim)
{
    if (!src_w || !src_h || !scale || scale > 16u ||
        src_w > max_dim || src_h > max_dim || border_px > 32u) return 0;
    const uint64_t draw_w = (uint64_t)src_w * scale;
    const uint64_t draw_h = (uint64_t)src_h * scale;
    if (dst_x < border_px || dst_y < border_px) return 0;
    if ((uint64_t)dst_x + draw_w + border_px > GD_WIDTH ||
        (uint64_t)dst_y + draw_h + border_px > GD_HEIGHT) return 0;
    return 1;
}

/* Called with fCaptureLock held. Zero-cost fast path when overlay is inactive. */
static void giulia_screen_composite_overlay_locked(uintptr_t target)
{
    if (!target || (target & 3u)) return;
    uint32_t mask = __atomic_load_n(&giulia_overlay_active_mask, __ATOMIC_ACQUIRE);
    if (!mask) return;
    volatile uint32_t *pixels = (volatile uint32_t *)target;
    for (unsigned i = 0u; i < GIULIA_OVERLAY_SLOTS; i++) {
        if (!(mask & (1u << i))) continue;
        const struct giulia_overlay_slot *s = &giulia_overlay_slots[i];
        if (!s->valid) continue;
        giulia_screen_blit_rgba_tile(pixels, s->rgba, s->src_w, s->src_h,
                                     s->dst_x, s->dst_y, s->scale,
                                     s->border_px, s->border_bgra);
    }
    giulia_screen_dsb();
}

static int giulia_screen_geometry(const AppleCLCD *fb)
{
    return fb && fb->fPixels && fb->fCaptureLock &&
        !(fb->fPixels & 3) && fb->fWidth == GD_WIDTH &&
        fb->fHeight == GD_HEIGHT && fb->fRowBytes == GD_STRIDE;
}

static void giulia_screen_register(AppleCLCD *fb)
{
    if (!giulia_screen_geometry(fb)) return;
    fb->retain();
    AppleCLCD *expected = NULL;
    if (!__atomic_compare_exchange_n(&giulia_screen_framebuffer, &expected, fb,
            0, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) fb->release();
}

extern "C" int giulia_screen_capture_size(uint8_t *rgb565, size_t capacity,
                                    unsigned *width, unsigned *height, unsigned max_size)
{
    if (width) *width = 0;
    if (height) *height = 0;
    if (max_size < 160 || max_size > GD_HEIGHT) return 0;
    const unsigned out_height = max_size,
        out_width = (unsigned)((uint64_t)GD_WIDTH * max_size / GD_HEIGHT);
    const size_t bytes = (size_t)out_width * out_height * 2;
    if (!rgb565 || !width || !height || capacity < bytes) return 0;
    AppleCLCD *fb = __atomic_load_n(&giulia_screen_framebuffer, __ATOMIC_ACQUIRE);
    if (!giulia_screen_geometry(fb)) return 0;
    IOLockLock(fb->fCaptureLock);
    if (__atomic_load_n(&giulia_overlay_active_mask, __ATOMIC_ACQUIRE))
        giulia_screen_composite_overlay_locked(fb->fPixels);
    const volatile uint32_t *pixels = (const volatile uint32_t *)fb->fPixels;
    for (unsigned y = 0; y < out_height; y++) {
        unsigned sy = (unsigned)((uint64_t)y * GD_HEIGHT / out_height);
        const volatile uint32_t *row = pixels + (size_t)sy * (GD_STRIDE / 4);
        for (unsigned x = 0; x < out_width; x++) {
            unsigned sx = (unsigned)((uint64_t)x * GD_WIDTH / out_width);
            uint32_t bgra = row[sx];
            uint16_t color = (uint16_t)(((bgra >> 19) & 31u) << 11 |
                ((bgra >> 10) & 63u) << 5 | ((bgra >> 3) & 31u));
            size_t offset = ((size_t)y * out_width + x) * 2;
            rgb565[offset] = (uint8_t)color;
            rgb565[offset + 1] = (uint8_t)(color >> 8);
        }
    }
    IOLockUnlock(fb->fCaptureLock);
    *width = out_width;
    *height = out_height;
    return 1;
}

extern "C" int giulia_screen_capture(uint8_t *rgb565, size_t capacity,
                                    unsigned *width, unsigned *height)
{ return giulia_screen_capture_size(rgb565, capacity, width, height, 695); }

/* Composite a hardware-rendered RGBA8888 tile into the live BGRA8888 panel
 * framebuffer under fCaptureLock using pure-integer nearest-neighbor scaling
 * and volatile 32-bit stores (WC/Device safe, zero float/NEON, zero DC ZVA).
 * Optional solid border (border_px > 0) frames the tile inside panel bounds. */
extern "C" int giulia_screen_present_rgba_tile(const uint32_t *rgba,
                                               unsigned src_w, unsigned src_h,
                                               unsigned dst_x, unsigned dst_y,
                                               unsigned scale,
                                               unsigned border_px,
                                               uint32_t border_bgra)
{
    if (!rgba || !giulia_screen_tile_bounds_ok(src_w, src_h, dst_x, dst_y,
                                               scale, border_px, 1024u)) return 0;
    AppleCLCD *fb = __atomic_load_n(&giulia_screen_framebuffer, __ATOMIC_ACQUIRE);
    if (!giulia_screen_geometry(fb)) return 0;
    IOLockLock(fb->fCaptureLock);
    giulia_screen_blit_rgba_tile((volatile uint32_t *)fb->fPixels, rgba,
                                 src_w, src_h, dst_x, dst_y,
                                 scale, border_px, border_bgra);
    giulia_screen_dsb();
    IOLockUnlock(fb->fCaptureLock);
    return 1;
}

/* Store a compact RGBA8888 source tile (up to 4 slots x 64x64x4 B = 64 KiB
 * static BSS) in the persistent overlay and immediately composite it onto the
 * live panel framebuffer under fCaptureLock. Updates matching slot in place. */
extern "C" int giulia_screen_set_overlay_tile(const uint32_t *rgba,
                                              unsigned src_w, unsigned src_h,
                                              unsigned dst_x, unsigned dst_y,
                                              unsigned scale,
                                              unsigned border_px,
                                              uint32_t border_bgra)
{
    if (!rgba || !giulia_screen_tile_bounds_ok(src_w, src_h, dst_x, dst_y,
                                               scale, border_px, GIULIA_OVERLAY_MAX_DIM))
        return 0;
    AppleCLCD *fb = __atomic_load_n(&giulia_screen_framebuffer, __ATOMIC_ACQUIRE);
    if (!giulia_screen_geometry(fb)) return 0;
    const unsigned pixel_count = src_w * src_h;
    IOLockLock(fb->fCaptureLock);
    unsigned chosen = GIULIA_OVERLAY_SLOTS;
    unsigned first_free = GIULIA_OVERLAY_SLOTS;
    for (unsigned i = 0u; i < GIULIA_OVERLAY_SLOTS; i++) {
        const struct giulia_overlay_slot *s = &giulia_overlay_slots[i];
        if (s->valid && s->dst_x == dst_x && s->dst_y == dst_y &&
            s->src_w == src_w && s->src_h == src_h &&
            s->scale == scale && s->border_px == border_px) {
            chosen = i;
            break;
        }
        if (!s->valid && first_free == GIULIA_OVERLAY_SLOTS)
            first_free = i;
    }
    if (chosen == GIULIA_OVERLAY_SLOTS) chosen = first_free;
    if (chosen >= GIULIA_OVERLAY_SLOTS) {
        IOLockUnlock(fb->fCaptureLock);
        return 0;
    }
    struct giulia_overlay_slot *slot = &giulia_overlay_slots[chosen];
    for (unsigned i = 0u; i < pixel_count; i++)
        slot->rgba[i] = rgba[i];
    slot->src_w = src_w;
    slot->src_h = src_h;
    slot->dst_x = dst_x;
    slot->dst_y = dst_y;
    slot->scale = scale;
    slot->border_px = border_px;
    slot->border_bgra = border_bgra;
    slot->valid = 1u;
    uint32_t mask = __atomic_load_n(&giulia_overlay_active_mask, __ATOMIC_RELAXED);
    __atomic_store_n(&giulia_overlay_active_mask, mask | (1u << chosen), __ATOMIC_RELEASE);
    giulia_screen_blit_rgba_tile((volatile uint32_t *)fb->fPixels, slot->rgba,
                                 src_w, src_h, dst_x, dst_y,
                                 scale, border_px, border_bgra);
    giulia_screen_dsb();
    IOLockUnlock(fb->fCaptureLock);
    return 1;
}

extern "C" void giulia_screen_clear_overlay(void)
{
    AppleCLCD *fb = __atomic_load_n(&giulia_screen_framebuffer, __ATOMIC_ACQUIRE);
    if (fb && fb->fCaptureLock) {
        IOLockLock(fb->fCaptureLock);
        uint32_t had_overlay = __atomic_load_n(&giulia_overlay_active_mask, __ATOMIC_RELAXED);
        for (unsigned i = 0u; i < GIULIA_OVERLAY_SLOTS; i++)
            giulia_overlay_slots[i].valid = 0u;
        __atomic_store_n(&giulia_overlay_active_mask, 0u, __ATOMIC_RELEASE);
        IOLockUnlock(fb->fCaptureLock);
        void (*cb)(AppleCLCD *) = __atomic_load_n(&giulia_screen_overlay_clear_cb, __ATOMIC_ACQUIRE);
        if (had_overlay && cb) cb(fb);
    } else {
        for (unsigned i = 0u; i < GIULIA_OVERLAY_SLOTS; i++)
            giulia_overlay_slots[i].valid = 0u;
        __atomic_store_n(&giulia_overlay_active_mask, 0u, __ATOMIC_RELEASE);
    }
}

#endif /* GIULIA_SCREEN_FRAMEBUFFER_INC */
