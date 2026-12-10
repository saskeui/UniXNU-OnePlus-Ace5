/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host verification for High-Speed USB 2.0 CDC ACM pacing, short-packet shell
 * framing up to 16 KiB, and wire-compatible 16 KiB multi-packet GSC1 batching.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../ios16/terminal/giulia_terminal_usb.h"
#include "../ios16/terminal/giulia_screen.h"

static struct { unsigned mps; } u = { 512 };
static uint64_t fake_ms = 1000;
static int gs_enabled(void) { return 1; }
static uint64_t mach_absolute_time(void) { return fake_ms * 1000000ULL; }
static void absolutetime_to_nanoseconds(uint64_t x, uint64_t *out) { *out = x; }
static int giulia_screen_capture_size(uint8_t *out, size_t n, unsigned *w, unsigned *h, unsigned max_size)
{
    assert(n == GSC_MAX_FRAME_BYTES);
    *w = (unsigned)((uint64_t)GSC_MAX_WIDTH * max_size / GSC_MAX_HEIGHT);
    *h = max_size;
    for (unsigned i = 0; i < (*w) * (*h) * 2u; i++) out[i] = (uint8_t)(i * 17u + 23u);
    return 1;
}
static unsigned giulia_remote_ready(void) { return 0; }
static int giulia_remote_touch(unsigned d, unsigned x, unsigned y) { (void)d;(void)x;(void)y;return 0; }
static int giulia_remote_hid(unsigned p, unsigned us, unsigned d) { (void)p;(void)us;(void)d;return 0; }
#include "../ios16/terminal/giulia_input.inc"
#include "../ios16/terminal/giulia_screen.inc"

static void test_pacing(void)
{
    struct gtusb_pacing p = {0, 0, 0};
    /* Continuous events burst at 0 us up to GTUSB_BURST_MAX, then yield 200 us. */
    for (unsigned i = 0; i < GTUSB_BURST_MAX; i++) {
        assert(gtusb_pace_step(&p, 1u, 0u, 1u) == 0u);
    }
    assert(gtusb_pace_step(&p, 1u, 0u, 1u) == GTUSB_ACTIVE_WAIT_US);
    assert(gtusb_pace_step(&p, 1u, 0u, 1u) == 0u);

    /* TX advanced without event yields 200 us active wait. */
    assert(gtusb_pace_step(&p, 0u, 1u, 1u) == GTUSB_ACTIVE_WAIT_US);

    /* Stalled Bulk IN (host paused reading) runs 200 us for 10 ticks then 1 ms. */
    for (unsigned i = 0; i < GTUSB_STALL_TICKS_MAX; i++) {
        assert(gtusb_pace_step(&p, 0u, 0u, 1u) == GTUSB_ACTIVE_WAIT_US);
    }
    for (unsigned i = 0; i < 5u; i++) {
        assert(gtusb_pace_step(&p, 0u, 0u, 1u) == GTUSB_WARM_WAIT_US);
    }

    /* Idle link ramps from 1 ms to 8 ms after 50 ticks (identical idle CPU to C7). */
    for (unsigned i = 0; i < GTUSB_IDLE_TICKS_MAX; i++) {
        assert(gtusb_pace_step(&p, 0u, 0u, 0u) == GTUSB_WARM_WAIT_US);
    }
    for (unsigned i = 0; i < 5u; i++) {
        assert(gtusb_pace_step(&p, 0u, 0u, 0u) == GTUSB_IDLE_WAIT_US);
    }

    /* New event wakes immediately from deep idle to 0 us burst. */
    assert(gtusb_pace_step(&p, 1u, 0u, 0u) == 0u);
    assert(p.idle_ticks == 0u && p.stall_ticks == 0u);
}

static void test_shell_short_packets(void)
{
    const unsigned finish_len = 20u; /* "\r\nGIULIA SHELL END\r\n" */
    const unsigned cap = GTUSB_TX_SIZE - 1u; /* 16383 */
    const unsigned mps_list[2] = { 64u, 512u };
    for (unsigned mi = 0; mi < 2u; mi++) {
        unsigned mps = mps_list[mi];
        for (unsigned ending = 0; ending <= 1u; ending++) {
            for (unsigned avail = 0; avail <= 17000u; avail++) {
                unsigned copy_n = 0, app = 0;
                gtusb_shell_chunk(avail, cap, mps, ending, finish_len, &copy_n, &app);
                unsigned total = copy_n + (app ? finish_len : 0u);
                assert(copy_n <= avail && total <= cap);
                if (total) assert((total % mps) != 0u);
                if (app) assert(ending && copy_n == avail);
            }
        }
        /* Full multi-TRB drain simulation across boundary sizes. */
        const unsigned sizes[] = { 0u, 44u, 64u, 492u, 512u, 1024u, 16363u, 16364u, 16383u, 16384u, 32768u };
        for (unsigned si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
            unsigned rem = sizes[si], end_pending = 1u, copied = 0u, finished = 0u, trbs = 0u;
            while (rem || end_pending) {
                unsigned copy_n = 0, app = 0;
                gtusb_shell_chunk(rem, cap, mps, end_pending, finish_len, &copy_n, &app);
                unsigned total = copy_n + (app ? finish_len : 0u);
                assert(total > 0u && total <= cap && (total % mps) != 0u);
                rem -= copy_n;
                copied += copy_n;
                if (app) { end_pending = 0u; finished++; }
                trbs++;
                assert(trbs < 16u);
            }
            assert(copied == sizes[si] && finished == 1u);
        }
    }
}

static void test_screen_16k_batching(const char *fixture_path)
{
    static uint8_t tx[GTUSB_TX_SIZE];
    const unsigned mps_list[2] = { 512u, 64u };
    for (unsigned mi = 0; mi < 2u; mi++) {
        u.mps = mps_list[mi];
        gscreen_disconnect();
        gscreen.max_size = 695u;
        gscreen.max_fps = 1u;
        fake_ms += 2000u;
        assert(gscreen_command("screen.snapshot"));
        FILE *fp = (fixture_path && u.mps == 512u) ? fopen(fixture_path, "wb") : NULL;
        if (fp) fputs("kernel before\n", fp);
        unsigned trbs = 0u, total_wire = 0u, max_trb = 0u;
        while (gscreen.active || !trbs) {
            unsigned len = 0u;
            if (gscreen_transmit(tx, GTUSB_TX_SIZE - 1u, &len)) {
                assert(len > GSC_HEADER_BYTES && len <= GTUSB_TX_SIZE - 1u);
                assert((len % u.mps) != 0u);
                if (len > max_trb) max_trb = len;
                total_wire += len;
                trbs++;
                if (fp) { assert(fwrite(tx, 1, len, fp) == len); fputs("log\n", fp); }
            }
        }
        if (fp) { fputs("kernel after\n", fp); assert(fclose(fp) == 0); }
        /* 316x695 RGB565 = 439240 B = 429 chunks; 15 chunks/TRB -> 29 TRBs (was 429!). */
        assert(max_trb == 15u * (GSC_HEADER_BYTES + GSC_CHUNK_BYTES));
        assert(trbs >= 29u && trbs <= 30u);
        assert(total_wire == GSC_FRAME_BYTES + 429u * GSC_HEADER_BYTES);
    }
    /* Test exact tail-boundary MPS alignment avoidance on 64 B MPS. */
    u.mps = 64u;
    gscreen_disconnect();
    gscreen.max_size = 160u;
    gscreen.max_fps = 30u;
    fake_ms += 2000u;
    assert(gscreen_command("screen.snapshot"));
    unsigned trbs = 0u;
    while (gscreen.active || !trbs) {
        unsigned len = 0u;
        if (gscreen_transmit(tx, GTUSB_TX_SIZE - 1u, &len)) {
            assert(len > 0u && len <= GTUSB_TX_SIZE - 1u && (len % 64u) != 0u);
            trbs++;
        }
    }
    assert(trbs > 0u && trbs <= 4u);
}

int main(int argc, char **argv)
{
    test_pacing();
    test_shell_short_packets();
    test_screen_16k_batching(argc > 1 ? argv[1] : NULL);
    puts("High-Speed USB CDC: pacing, 16 KiB shell short-packets, and 15x GSC1 batching passed");
    return 0;
}
