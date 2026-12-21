#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>
#include "../ios16/display/giulia_display.h"

struct IOLock { bool held; unsigned locks, unlocks; };
static void IOLockLock(IOLock *lock)
{ assert(lock && !lock->held); lock->held = true; lock->locks++; }
static void IOLockUnlock(IOLock *lock)
{ assert(lock && lock->held); lock->held = false; lock->unlocks++; }
struct AppleCLCD {
    uintptr_t fPixels;
    uint32_t fWidth, fHeight, fRowBytes;
    IOLock *fCaptureLock;
    unsigned references;
    void retain() { references++; }
    void release() { assert(references); references--; }
};
#include "../ios16/display/giulia_screen_framebuffer.inc"

int main()
{
    const size_t frame_bytes = (size_t)(GD_WIDTH / 4) * (GD_HEIGHT / 4) * 2;
    std::vector<uint8_t> frame(frame_bytes + 32, 0xa5);
    unsigned width = 99, height = 99;
    assert(!giulia_screen_capture(frame.data(), frame_bytes, &width, &height));
    assert(width == 0 && height == 0);
    IOLock lock = {};
    std::vector<uint32_t> panel((size_t)GD_WIDTH * GD_HEIGHT);
    for (unsigned y = 0; y < GD_HEIGHT; y++)
        for (unsigned x = 0; x < GD_WIDTH; x++)
            panel[(size_t)y * GD_WIDTH + x] = 0xff000000u |
                ((x & 255u) << 16) | ((y & 255u) << 8) | ((x + y) & 255u);
    AppleCLCD fb = {(uintptr_t)panel.data(), GD_WIDTH, GD_HEIGHT, GD_STRIDE, &lock, 1};
    fb.fWidth--;
    giulia_screen_register(&fb);
    assert(fb.references == 1 && !giulia_screen_framebuffer);
    fb.fWidth++;
    giulia_screen_register(&fb);
    assert(fb.references == 2 && giulia_screen_framebuffer == &fb);
    AppleCLCD second = fb; second.references = 1;
    giulia_screen_register(&second);
    assert(second.references == 1 && giulia_screen_framebuffer == &fb);
    assert(!giulia_screen_capture(frame.data(), frame_bytes - 1, &width, &height));
    assert(!lock.locks && frame.front() == 0xa5 && frame.back() == 0xa5);
    assert(!giulia_screen_capture(frame.data(), frame_bytes, NULL, &height));
    assert(!giulia_screen_capture(NULL, frame_bytes, &width, &height));
    assert(!giulia_screen_capture(frame.data(), frame_bytes, &width, NULL));
    assert(giulia_screen_capture(frame.data(), frame_bytes, &width, &height));
    assert(width == 316 && height == 695 && lock.locks == 1 && lock.unlocks == 1 && !lock.held);
    for (unsigned y = 0; y < height; y++)
        for (unsigned x = 0; x < width; x++) {
            unsigned sx = x * 4, sy = y * 4;
            uint16_t expected = (uint16_t)(((sx & 255u) >> 3) << 11 |
                ((sy & 255u) >> 2) << 5 | (((sx + sy) & 255u) >> 3));
            size_t at = ((size_t)y * width + x) * 2;
            assert(frame[at] == (uint8_t)expected && frame[at + 1] == (uint8_t)(expected >> 8));
        }
    for (size_t i = frame_bytes; i < frame.size(); i++) assert(frame[i] == 0xa5);
    assert(!giulia_screen_capture_size(frame.data(), frame_bytes, &width, &height, 159));
    assert(!giulia_screen_capture_size(frame.data(), frame_bytes, &width, &height, 2781));
    const size_t native_bytes = (size_t)GD_WIDTH * GD_HEIGHT * 2;
    std::vector<uint8_t> native(native_bytes + 32, 0xa5);
    assert(giulia_screen_capture_size(native.data(), native_bytes, &width, &height, 2780));
    assert(width == GD_WIDTH && height == GD_HEIGHT);
    for (unsigned y = 0; y < height; y++)
        for (unsigned x = 0; x < width; x++) {
            uint16_t expected = (uint16_t)(((x & 255u) >> 3) << 11 |
                ((y & 255u) >> 2) << 5 | (((x + y) & 255u) >> 3));
            size_t at = ((size_t)y * width + x) * 2;
            assert(native[at] == (uint8_t)expected && native[at + 1] == (uint8_t)(expected >> 8));
        }
    for (size_t i = native_bytes; i < native.size(); i++) assert(native[i] == 0xa5);
    assert(giulia_screen_capture_size(frame.data(), frame_bytes, &width, &height, 160));
    assert(width == 72 && height == 160);
    for (unsigned y = 0; y < height; y++)
        for (unsigned x = 0; x < width; x++) {
            unsigned sx = x * GD_WIDTH / width, sy = y * GD_HEIGHT / height;
            uint16_t expected = (uint16_t)(((sx & 255u) >> 3) << 11 |
                ((sy & 255u) >> 2) << 5 | (((sx + sy) & 255u) >> 3));
            size_t at = ((size_t)y * width + x) * 2;
            assert(frame[at] == (uint8_t)expected && frame[at + 1] == (uint8_t)(expected >> 8));
        }
    fb.fRowBytes -= 4;
    assert(!giulia_screen_capture(frame.data(), frame_bytes, &width, &height));
    assert(width == 0 && height == 0 && lock.locks == 3 && lock.unlocks == 3 && !lock.held);
    fb.fRowBytes += 4;
    /* Verify giulia_screen_present_rgba_tile bounds, RGBA->BGRA swap, scaling, border & lock. */
    std::vector<uint32_t> tile(4u * 4u, 0xff112233u); /* R=0x33, G=0x22, B=0x11, A=0xff */
    tile[0] = 0xff0000ffu; /* R=0xff, G=0x00, B=0x00 -> BGRA 0xffff0000 */
    tile[15] = 0xffff0000u; /* R=0x00, G=0x00, B=0xff -> BGRA 0xff0000ff */
    assert(!giulia_screen_present_rgba_tile(NULL, 4, 4, 10, 10, 2, 2, 0xffffffffu));
    assert(!giulia_screen_present_rgba_tile(tile.data(), 0, 4, 10, 10, 2, 2, 0xffffffffu));
    assert(!giulia_screen_present_rgba_tile(tile.data(), 4, 4, 1, 10, 2, 2, 0xffffffffu));
    assert(!giulia_screen_present_rgba_tile(tile.data(), 4, 4, GD_WIDTH - 6, 10, 2, 2, 0xffffffffu));
    assert(!giulia_screen_present_rgba_tile(tile.data(), 4, 4, 10, GD_HEIGHT - 6, 2, 2, 0xffffffffu));
    assert(!giulia_screen_present_rgba_tile(tile.data(), 4, 4, 10, 10, 17, 2, 0xffffffffu));
    assert(lock.locks == 3 && lock.unlocks == 3);
    std::fill(panel.begin(), panel.end(), 0xaa000000u);
    assert(giulia_screen_present_rgba_tile(tile.data(), 4, 4, 100, 200, 3, 2, 0xffd8e2ecu));
    assert(lock.locks == 4 && lock.unlocks == 4 && !lock.held);
    assert(panel[(size_t)198 * GD_WIDTH + 98] == 0xffd8e2ecu);
    assert(panel[(size_t)213 * GD_WIDTH + 113] == 0xffd8e2ecu);
    assert(panel[(size_t)197 * GD_WIDTH + 98] == 0xaa000000u);
    assert(panel[(size_t)200 * GD_WIDTH + 100] == 0xffff0000u);
    assert(panel[(size_t)202 * GD_WIDTH + 102] == 0xffff0000u);
    assert(panel[(size_t)209 * GD_WIDTH + 109] == 0xff0000ffu);
    assert(panel[(size_t)211 * GD_WIDTH + 111] == 0xff0000ffu);
    assert(panel[(size_t)200 * GD_WIDTH + 103] == 0xff332211u);

    /* Verify persistent overlay: 4 slots max, in-place update, persistence
     * across SpringBoard swap overwrite (via composite_locked & capture_size),
     * bounds checks, clear_overlay, and clear callback. */
    static unsigned clear_cb_calls = 0;
    giulia_screen_overlay_clear_cb = [](AppleCLCD *) { clear_cb_calls++; };
    assert(!giulia_screen_set_overlay_tile(NULL, 4, 4, 10, 10, 2, 2, 0xffffffffu));
    assert(!giulia_screen_set_overlay_tile(tile.data(), 65, 4, 10, 10, 2, 2, 0xffffffffu));
    assert(!giulia_screen_set_overlay_tile(tile.data(), 4, 65, 10, 10, 2, 2, 0xffffffffu));
    assert(!giulia_screen_set_overlay_tile(tile.data(), 4, 4, 1, 10, 2, 2, 0xffffffffu));
    assert(!giulia_screen_set_overlay_tile(tile.data(), 4, 4, GD_WIDTH - 6, 10, 2, 2, 0xffffffffu));
    std::vector<uint32_t> tile2(4u * 4u, 0xff00ff00u); /* green */
    std::fill(panel.begin(), panel.end(), 0xff010203u);
    assert(giulia_screen_set_overlay_tile(tile.data(), 4, 4, 100, 200, 3, 2, 0xffd8e2ecu));
    assert(giulia_screen_set_overlay_tile(tile.data(), 4, 4, 200, 200, 3, 2, 0xffd8e2ecu));
    assert(giulia_screen_set_overlay_tile(tile.data(), 4, 4, 100, 300, 3, 2, 0xffd8e2ecu));
    assert(giulia_screen_set_overlay_tile(tile.data(), 4, 4, 200, 300, 3, 2, 0xffd8e2ecu));
    /* 5th distinct slot rejected. */
    assert(!giulia_screen_set_overlay_tile(tile.data(), 4, 4, 300, 300, 3, 2, 0xffd8e2ecu));
    /* Updating an existing slot coordinate succeeds in place. */
    assert(giulia_screen_set_overlay_tile(tile2.data(), 4, 4, 200, 200, 3, 2, 0xff112233u));
    /* Simulate SpringBoard 120 Hz overwrite, then re-composite via lock helper. */
    std::fill(panel.begin(), panel.end(), 0xff445566u);
    IOLockLock(fb.fCaptureLock);
    giulia_screen_composite_overlay_locked(fb.fPixels);
    IOLockUnlock(fb.fCaptureLock);
    assert(panel[(size_t)200 * GD_WIDTH + 100] == 0xffff0000u);
    assert(panel[(size_t)198 * GD_WIDTH + 98] == 0xffd8e2ecu);
    assert(panel[(size_t)200 * GD_WIDTH + 200] == 0xff00ff00u);
    assert(panel[(size_t)198 * GD_WIDTH + 198] == 0xff112233u);
    assert(panel[(size_t)300 * GD_WIDTH + 200] == 0xffff0000u);
    assert(panel[(size_t)500 * GD_WIDTH + 500] == 0xff445566u);
    /* Simulate overwrite again, then verify giulia_screen_capture_size sees overlay. */
    std::fill(panel.begin(), panel.end(), 0xff000000u);
    assert(giulia_screen_capture_size(native.data(), native_bytes, &width, &height, 2780));
    {
        size_t at = ((size_t)200 * GD_WIDTH + 100) * 2;
        uint16_t px = (uint16_t)native[at] | (uint16_t)((uint16_t)native[at + 1] << 8);
        assert(px == 0xf800u); /* pure red in RGB565 */
        size_t at2 = ((size_t)200 * GD_WIDTH + 200) * 2;
        uint16_t px2 = (uint16_t)native[at2] | (uint16_t)((uint16_t)native[at2 + 1] << 8);
        assert(px2 == 0x07e0u); /* pure green in RGB565 */
    }
    /* Clear overlay: disables persistence and invokes clear callback once. */
    giulia_screen_clear_overlay();
    assert(clear_cb_calls == 1u);
    assert(giulia_overlay_active_mask == 0u);
    std::fill(panel.begin(), panel.end(), 0xff445566u);
    IOLockLock(fb.fCaptureLock);
    giulia_screen_composite_overlay_locked(fb.fPixels);
    IOLockUnlock(fb.fCaptureLock);
    assert(panel[(size_t)200 * GD_WIDTH + 100] == 0xff445566u);
    /* Clearing again when already inactive does not re-fire callback. */
    giulia_screen_clear_overlay();
    assert(clear_cb_calls == 1u);
    giulia_screen_overlay_clear_cb = NULL;
    assert(!lock.held);
    puts("Screen framebuffer: native/downsampled real BGRA samples, RGB565 LE, exact bounds, present RGBA->BGRA tile, persistent 4-slot overlay, shared lock and provider lifetime passed");
    return 0;
}
