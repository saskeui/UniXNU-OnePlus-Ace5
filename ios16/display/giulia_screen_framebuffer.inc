/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Include after AppleCLCD's definition. The first successfully started panel
 * retains its provider until reboot, so USB captures never use a stale mapping.
 * Capture and present share a separate lock; USB transmission happens later.
 */
static AppleCLCD *giulia_screen_framebuffer;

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
    if (!rgba || !src_w || !src_h || !scale || scale > 16u ||
        src_w > 1024u || src_h > 1024u || border_px > 32u) return 0;
    const uint64_t draw_w = (uint64_t)src_w * scale;
    const uint64_t draw_h = (uint64_t)src_h * scale;
    if (dst_x < border_px || dst_y < border_px) return 0;
    if ((uint64_t)dst_x + draw_w + border_px > GD_WIDTH ||
        (uint64_t)dst_y + draw_h + border_px > GD_HEIGHT) return 0;
    AppleCLCD *fb = __atomic_load_n(&giulia_screen_framebuffer, __ATOMIC_ACQUIRE);
    if (!giulia_screen_geometry(fb)) return 0;
    const size_t stride_px = GD_STRIDE / 4u;
    const unsigned outer_x0 = dst_x - border_px;
    const unsigned outer_y0 = dst_y - border_px;
    const unsigned outer_x1 = dst_x + (unsigned)draw_w + border_px;
    const unsigned outer_y1 = dst_y + (unsigned)draw_h + border_px;
    IOLockLock(fb->fCaptureLock);
    volatile uint32_t *pixels = (volatile uint32_t *)fb->fPixels;
    if (border_px) {
        for (unsigned y = outer_y0; y < dst_y; y++) {
            volatile uint32_t *row = pixels + (size_t)y * stride_px;
            for (unsigned x = outer_x0; x < outer_x1; x++) row[x] = border_bgra;
        }
        for (unsigned y = dst_y + (unsigned)draw_h; y < outer_y1; y++) {
            volatile uint32_t *row = pixels + (size_t)y * stride_px;
            for (unsigned x = outer_x0; x < outer_x1; x++) row[x] = border_bgra;
        }
        for (unsigned y = dst_y; y < dst_y + (unsigned)draw_h; y++) {
            volatile uint32_t *row = pixels + (size_t)y * stride_px;
            for (unsigned x = outer_x0; x < dst_x; x++) row[x] = border_bgra;
            for (unsigned x = dst_x + (unsigned)draw_w; x < outer_x1; x++) row[x] = border_bgra;
        }
    }
    for (unsigned sy = 0; sy < src_h; sy++) {
        const uint32_t *src_row = rgba + (size_t)sy * src_w;
        unsigned py_base = dst_y + sy * scale;
        for (unsigned sx = 0; sx < src_w; sx++) {
            uint32_t p = src_row[sx];
            uint32_t bgra = 0xff000000u | (p & 0x0000ff00u) |
                            ((p & 0x000000ffu) << 16) | ((p & 0x00ff0000u) >> 16);
            unsigned px_base = dst_x + sx * scale;
            for (unsigned dy = 0; dy < scale; dy++) {
                volatile uint32_t *row = pixels + (size_t)(py_base + dy) * stride_px + px_base;
                for (unsigned dx = 0; dx < scale; dx++) row[dx] = bgra;
            }
        }
    }
#if defined(__aarch64__)
    __asm__ volatile("dsb sy" ::: "memory");
#else
    __sync_synchronize();
#endif
    IOLockUnlock(fb->fCaptureLock);
    return 1;
}
