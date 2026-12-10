/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * High-Speed USB 2.0 CDC ACM pacing and short-packet framing helpers.
 * Zero XNU dependencies so all pacing, burst-bound and short-packet invariants
 * are exhaustively verified on the host in C11.
 */
#ifndef GIULIA_TERMINAL_USB_H
#define GIULIA_TERMINAL_USB_H
#include <stdint.h>

/* 32 KiB (2 contiguous 16 KiB pages): 4 KiB Bulk OUT RX, 16 KiB Bulk IN TX. */
#define GTUSB_DMA_SIZE         0x8000u
#define GTUSB_RX_OFF           0x2000u
#define GTUSB_TX_OFF           0x4000u
#define GTUSB_RX_SIZE          4096u
#define GTUSB_TX_SIZE          16384u

/* Adaptive 3-tier poll cadence: zero-sleep burst -> 200 us active -> 1 ms warm -> 8 ms idle. */
#define GTUSB_BURST_MAX        8u
#define GTUSB_STALL_TICKS_MAX  10u
#define GTUSB_IDLE_TICKS_MAX   50u
#define GTUSB_ACTIVE_WAIT_US   200u
#define GTUSB_WARM_WAIT_US     1000u
#define GTUSB_IDLE_WAIT_US     8000u

struct gtusb_pacing {
    unsigned burst_count;
    unsigned stall_ticks;
    unsigned idle_ticks;
};

/* Return next scheduler wait in microseconds (0 means immediate burst poll).
 * Guarantees:
 *  - Continuous host traffic bursts at 0 us up to GTUSB_BURST_MAX turns, then
 *    yields for GTUSB_ACTIVE_WAIT_US (200 us) so other threads never starve.
 *  - In-flight Bulk IN with no completions backs off from 200 us to 1 ms after
 *    GTUSB_STALL_TICKS_MAX polls (~2 ms) so a paused host terminal burns no CPU.
 *  - Completely idle link ramps to 8 ms after 50 ms (identical idle CPU to C7).
 */
static inline unsigned gtusb_pace_step(struct gtusb_pacing *p,
    unsigned events_handled, unsigned tx_advanced, unsigned tx_busy)
{
    if (events_handled || tx_advanced) {
        p->idle_ticks = 0u;
        p->stall_ticks = 0u;
        if (events_handled && p->burst_count < GTUSB_BURST_MAX) {
            p->burst_count++;
            return 0u;
        }
        p->burst_count = 0u;
        return GTUSB_ACTIVE_WAIT_US;
    }
    p->burst_count = 0u;
    if (tx_busy) {
        p->idle_ticks = 0u;
        if (p->stall_ticks < GTUSB_STALL_TICKS_MAX) {
            p->stall_ticks++;
            return GTUSB_ACTIVE_WAIT_US;
        }
        return GTUSB_WARM_WAIT_US;
    }
    p->stall_ticks = 0u;
    if (p->idle_ticks < GTUSB_IDLE_TICKS_MAX) {
        p->idle_ticks++;
        return GTUSB_WARM_WAIT_US;
    }
    return GTUSB_IDLE_WAIT_US;
}

/* Compute Bulk IN shell copy length and finish-marker emission so every DWC3
 * transfer ends with a USB short packet (total % mps != 0) without losing bytes.
 */
static inline void gtusb_shell_chunk(unsigned avail, unsigned capacity, unsigned mps,
    unsigned ending, unsigned finish_len, unsigned *copy_out, unsigned *append_finish)
{
    unsigned copy_n = avail < capacity ? avail : capacity;
    unsigned do_finish = 0u;
    if (ending && copy_n == avail && capacity - copy_n >= finish_len) {
        do_finish = 1u;
    }
    unsigned total = copy_n + (do_finish ? finish_len : 0u);
    if (total && (mps == 64u || mps == 512u) && !(total % mps)) {
        if (copy_n > 0u) {
            /* Leave 1 byte in the ring buffer for the next TRB (and defer FINISH
             * if ending so FINISH is emitted strictly after the final byte). */
            copy_n--;
            do_finish = 0u;
        }
    }
    *copy_out = copy_n;
    *append_finish = do_finish;
}
#endif
