/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SM8650 (giulia / OnePlus Ace 5) Audible Stereo Chime Generator, Lock-Free
 * SPSC Shared PCM Ring Buffer, Pure-Integer Format/Gain Converters, and
 * Versioned GiuliaAudioUserClient UABI Dispatcher for iOS 16 Userspace Audio.
 *
 * Pure freestanding C11/C++14, zero floating point (-mgeneral-regs-only safe),
 * zero heap allocation, zero implicit struct padding (-Wpadded clean),
 * zero DC ZVA. Works identically in XNU kernel and host ASan/UBSan tests.
 */
#ifndef GIULIA_AUDIO_STREAM_H
#define GIULIA_AUDIO_STREAM_H

#include <stddef.h>
#include <stdint.h>
#include "giulia_audio_spf_playback.h"

#ifdef __cplusplus
#define GAST_STATIC_ASSERT(c, m) static_assert((c), m)
#else
#define GAST_STATIC_ASSERT(c, m) _Static_assert((c), m)
#endif

/* ============================================================================
 * 1. UABI, Shared Ring, and Audible Stereo Chime Constants
 * ============================================================================
 */
#define GAST_ABI_VERSION                1u
#define GAST_RING_MAGIC                 0x47415043u /* 'GAPC' */
#define GAST_RING_SHM_BYTES             65536u      /* 64 KiB (4 x 16 KiB pages) */
#define GAST_RING_DATA_OFFSET           4096u
#define GAST_RING_SAMPLE_RATE           GSPF_SAMPLE_RATE_48K
#define GAST_RING_CHANNELS              GSPF_CHANNELS_STEREO
#define GAST_RING_BITS                  16u
#define GAST_RING_FRAME_BYTES           4u
#define GAST_RING_PERIOD_FRAMES         GSPF_TONE_PERIOD_FRAMES /* 960 = 20 ms */
#define GAST_RING_PERIOD_BYTES          (GAST_RING_PERIOD_FRAMES * GAST_RING_FRAME_BYTES)
#define GAST_RING_FRAMES                14400u      /* 15 x 20 ms = 300 ms jitter ring */
#define GAST_RING_DATA_BYTES            (GAST_RING_FRAMES * GAST_RING_FRAME_BYTES)

#define GAST_SILENCE_AUTOMUTE_MS        500u        /* Auto-mute SIA9177 after 500 ms silence */
#define GAST_MAX_GAIN_PCT               GSPF_AMP_AUDIBLE_GAIN_CAP_PCT /* 50% hard cap */
#define GAST_MAX_PEAK_ABS               GSPF_TONE_CHIME_MAX_PEAK      /* 8231 = -12 dBFS */

/* 3-note stereo chord/chime: C5 (Left) -> E5 (Right) -> C5+E5+G5 (Stereo L+R) */
#define GAST_CHIME_SEG_FRAMES           28800u      /* 0.6 s per segment @ 48 kHz */
#define GAST_CHIME_TOTAL_FRAMES         86400u      /* 1.8 s = 90 x 20 ms buffers */
#define GAST_CHIME_FADE_IN_FRAMES       480u        /* 10 ms linear fade-in */
#define GAST_CHIME_FADE_OUT_FRAMES      960u        /* 20 ms linear fade-out */
#define GAST_CHIME_FREQ_C5_HZ           523u
#define GAST_CHIME_FREQ_E5_HZ           659u
#define GAST_CHIME_FREQ_G5_HZ           784u
#define GAST_CHIME_GAIN_PCT             50u

/* Inline struct push ceiling (10 ms stereo S16LE = 1920 B; fits IOExternalMethod stack) */
#define GAST_PUSH_MAX_FRAMES            480u
#define GAST_PUSH_MAX_BYTES             (GAST_PUSH_MAX_FRAMES * GAST_RING_FRAME_BYTES)
#define GAST_PUSH_FMT_S16LE             0u
#define GAST_PUSH_FMT_S32LE             1u

/* Active status flags reported by ring header and UserClient GET_INFO / GET_STATS */
#define GAST_FLAG_ADSP_RUNNING          (1u << 0)
#define GAST_FLAG_SPF_READY             (1u << 1)
#define GAST_FLAG_STREAM_OPEN           (1u << 2)
#define GAST_FLAG_AMP_UNMUTED           (1u << 3)
#define GAST_FLAG_FAULTED               (1u << 4)
#define GAST_FLAG_DMA_PINNED            (1u << 5)

enum gast_status {
    GAST_OK          = 0,
    GAST_E_INVAL     = -1,
    GAST_E_NOT_READY = -2,
    GAST_E_BUSY      = -3,
    GAST_E_GAIN_CAP  = -4,
    GAST_E_FULL      = -5,
    GAST_E_IO        = -6,
    GAST_E_FAULT     = -7,
    GAST_E_UNSUP     = -8
};

enum gast_uc_selector {
    GAST_SEL_GET_INFO     = 0u,
    GAST_SEL_STREAM_START = 1u,
    GAST_SEL_STREAM_STOP  = 2u,
    GAST_SEL_SET_VOLUME   = 3u,
    GAST_SEL_PUSH_PCM     = 4u,
    GAST_SEL_GET_STATS    = 5u,
    GAST_SEL_COUNT        = 6u
};

/* ============================================================================
 * 2. Zero-Padding Data Structures (Explicitly 8-Byte Aligned UABI)
 * ============================================================================
 */
struct gast_chime_gen {
    uint32_t phase_c5;
    uint32_t phase_e5;
    uint32_t phase_g5;
    uint32_t step_c5;
    uint32_t step_e5;
    uint32_t step_g5;
    uint32_t seg_frames;
    uint32_t total_frames;
    uint32_t rendered_frames;
    uint32_t fade_in_frames;
    uint32_t fade_out_frames;
    uint16_t peak_amp;
    uint16_t _pad;
};
GAST_STATIC_ASSERT(sizeof(struct gast_chime_gen) == 48u, "gast_chime_gen size");

struct gast_ring_hdr {
    uint32_t magic;
    uint32_t abi_version;
    uint32_t sample_rate;
    uint32_t channels;
    uint32_t bits_per_sample;
    uint32_t period_frames;
    uint32_t ring_frames;
    uint32_t data_offset;
    uint64_t write_frame;    /* Producer-owned monotonic frame cursor */
    uint64_t read_frame;     /* Consumer-owned monotonic frame cursor */
    uint64_t frames_played;  /* Total frames pushed to ADSP */
    uint64_t underruns;      /* Active periods padded with digital silence */
    uint64_t overruns;       /* Producer write drops when ring full */
    uint32_t silence_ms;     /* Consecutive silent ms (auto-mutes at 500 ms) */
    uint32_t active_flags;   /* GAST_FLAG_* */
    uint32_t gain_pct;       /* 0..50% */
    uint32_t channel_mask;   /* 1=L, 2=R, 3=L+R */
    uint32_t smmu_cb;
    uint32_t smmu_fsr;
    int32_t  last_error;
    uint32_t reserved[7];
};
GAST_STATIC_ASSERT(sizeof(struct gast_ring_hdr) == 128u, "gast_ring_hdr size");

struct gast_uc_info_rsp {
    uint32_t abi_version;
    uint32_t sample_rate;
    uint32_t channels;
    uint32_t bits_per_sample;
    uint32_t period_frames;
    uint32_t ring_frames;
    uint32_t ring_shm_bytes;
    uint32_t max_gain_pct;
    uint32_t active_flags;
    uint32_t gain_pct;
    uint32_t channel_mask;
    uint32_t smmu_cb;
    uint32_t smmu_fsr;
    uint32_t silence_automute_ms;
    uint64_t frames_played;
    uint64_t underruns;
    int32_t  last_error;
    uint32_t reserved;
};
GAST_STATIC_ASSERT(sizeof(struct gast_uc_info_rsp) == 80u, "gast_uc_info_rsp size");

struct gast_uc_start_req {
    uint32_t gain_pct;
    uint32_t channel_mask;
    uint32_t flags;
    uint32_t reserved;
};
GAST_STATIC_ASSERT(sizeof(struct gast_uc_start_req) == 16u, "gast_uc_start_req size");

struct gast_uc_volume_req {
    uint32_t gain_pct;
    uint32_t channel_mask;
    uint32_t flags;
    uint32_t reserved;
};
GAST_STATIC_ASSERT(sizeof(struct gast_uc_volume_req) == 16u, "gast_uc_volume_req size");

struct gast_uc_push_req {
    uint32_t frames;
    uint32_t format;   /* GAST_PUSH_FMT_S16LE or GAST_PUSH_FMT_S32LE */
    uint32_t flags;
    uint32_t reserved;
    uint8_t  pcm[GAST_PUSH_MAX_BYTES];
};
GAST_STATIC_ASSERT(sizeof(struct gast_uc_push_req) == 1936u, "gast_uc_push_req size");

struct gast_uc_push_rsp {
    uint32_t frames_written;
    uint32_t frames_buffered;
    uint32_t ring_free_frames;
    uint32_t reserved;
};
GAST_STATIC_ASSERT(sizeof(struct gast_uc_push_rsp) == 16u, "gast_uc_push_rsp size");

struct gast_uc_stats_rsp {
    uint64_t frames_played;
    uint64_t bufs_completed;
    uint64_t underruns;
    uint64_t overruns;
    uint32_t silence_ms;
    uint32_t active_flags;
    uint32_t gain_pct;
    uint32_t channel_mask;
    uint32_t smmu_cb;
    uint32_t smmu_fsr;
    int32_t  last_error;
    uint32_t reserved;
};
GAST_STATIC_ASSERT(sizeof(struct gast_uc_stats_rsp) == 64u, "gast_uc_stats_rsp size");

struct gast_uc_ops {
    void *cookie;
    int (*get_info)(void *cookie, struct gast_uc_info_rsp *out);
    int (*stream_start)(void *cookie, uint32_t gain_pct, uint32_t channel_mask);
    int (*stream_stop)(void *cookie);
    int (*set_volume)(void *cookie, uint32_t gain_pct, uint32_t channel_mask);
    int (*push_pcm)(void *cookie, const uint8_t *pcm, uint32_t frames, uint32_t format,
                    struct gast_uc_push_rsp *out);
    int (*get_stats)(void *cookie, struct gast_uc_stats_rsp *out);
};

/* ============================================================================
 * 3. Helpers (Zero FP, Zero DC ZVA)
 * ============================================================================
 */
static inline void gast_zero(void *ptr, size_t bytes)
{
    volatile uint8_t *p = (volatile uint8_t *)ptr;
    size_t i;
    for (i = 0u; i < bytes; i++) {
        p[i] = 0u;
    }
}

static inline void gast_copy(void *dst, const void *src, size_t bytes)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    size_t i;
    for (i = 0u; i < bytes; i++) {
        d[i] = s[i];
    }
}

static inline uint32_t gast_phase_step_48k(uint32_t freq_hz)
{
    uint64_t step64 = ((((uint64_t)freq_hz) << 32) +
                       (uint64_t)(GSPF_SAMPLE_RATE_48K / 2u)) /
                      (uint64_t)GSPF_SAMPLE_RATE_48K;
    return (uint32_t)step64;
}

/* Perceptual Q15 gain curve (0..50%, 6 dB/10% from 20..50%):
 *   0% -> 0 (mute)
 *  10% -> 412   (-38 dBFS)
 *  20% -> 1034  (-30 dBFS)
 *  30% -> 2067  (-24 dBFS, exact match to GSPF_TONE_SAFE_MAX_PEAK)
 *  40% -> 4125  (-18 dBFS)
 *  50% -> 8231  (-12 dBFS, exact match to GSPF_TONE_CHIME_MAX_PEAK)
 */
static inline uint16_t gast_volume_q15(uint32_t gain_pct)
{
    static const uint16_t pts[6] = { 0u, 412u, 1034u, 2067u, 4125u, 8231u };
    uint32_t idx;
    uint32_t rem;
    uint32_t lo;
    uint32_t hi;
    if (gain_pct >= GAST_MAX_GAIN_PCT) {
        return pts[5];
    }
    idx = gain_pct / 10u;
    rem = gain_pct % 10u;
    lo = pts[idx];
    hi = pts[idx + 1u];
    return (uint16_t)(lo + ((hi - lo) * rem) / 10u);
}

/* ============================================================================
 * 4. Stereo 3-Note Audible Chime Generator (C5 Left -> E5 Right -> C5+E5+G5 L+R)
 * ============================================================================
 */
static inline int gast_chime_init(struct gast_chime_gen *g, uint16_t requested_peak)
{
    uint16_t peak;
    if (!g) {
        return GAST_E_INVAL;
    }
    gast_zero(g, sizeof(*g));
    peak = requested_peak;
    if (peak == 0u || peak > GAST_MAX_PEAK_ABS) {
        peak = GAST_MAX_PEAK_ABS;
    }
    g->step_c5 = gast_phase_step_48k(GAST_CHIME_FREQ_C5_HZ);
    g->step_e5 = gast_phase_step_48k(GAST_CHIME_FREQ_E5_HZ);
    g->step_g5 = gast_phase_step_48k(GAST_CHIME_FREQ_G5_HZ);
    g->seg_frames = GAST_CHIME_SEG_FRAMES;
    g->total_frames = GAST_CHIME_TOTAL_FRAMES;
    g->rendered_frames = 0u;
    g->fade_in_frames = GAST_CHIME_FADE_IN_FRAMES;
    g->fade_out_frames = GAST_CHIME_FADE_OUT_FRAMES;
    g->peak_amp = peak;
    return GAST_OK;
}

static inline int gast_chime_render_s16le(struct gast_chime_gen *g,
    uint8_t *out_pcm, size_t out_bytes, uint32_t *frames_written_out,
    uint32_t *peak_l_out, uint32_t *peak_r_out)
{
    uint32_t max_frames;
    uint32_t remain;
    uint32_t count;
    uint32_t i;
    uint32_t pl = 0u;
    uint32_t pr = 0u;

    if (!g || !out_pcm || !frames_written_out || out_bytes < 4u ||
        g->peak_amp == 0u || g->peak_amp > GAST_MAX_PEAK_ABS ||
        g->seg_frames == 0u || g->total_frames == 0u) {
        return GAST_E_INVAL;
    }
    if (g->rendered_frames >= g->total_frames) {
        *frames_written_out = 0u;
        if (peak_l_out) *peak_l_out = 0u;
        if (peak_r_out) *peak_r_out = 0u;
        return GAST_OK;
    }
    max_frames = (out_bytes / 4u) > (size_t)GAST_CHIME_TOTAL_FRAMES ?
                 GAST_CHIME_TOTAL_FRAMES : (uint32_t)(out_bytes / 4u);
    remain = g->total_frames - g->rendered_frames;
    count = max_frames < remain ? max_frames : remain;

    for (i = 0u; i < count; i++) {
        uint32_t pos = g->rendered_frames + i;
        uint32_t seg = pos / g->seg_frames;
        uint32_t seg_pos = pos % g->seg_frames;
        int32_t q15 = 0;
        int32_t sample;
        uint32_t dist_end = (g->seg_frames - 1u) - seg_pos;
        uint8_t mask;
        int16_t s16;
        uint16_t l_val;
        uint16_t r_val;
        uint32_t mag;

        if (seg == 0u) {
            q15 = (int32_t)gspf_q15_sin_phase(g->phase_c5);
            mask = (uint8_t)GSPF_CH_MASK_LEFT;
        } else if (seg == 1u) {
            q15 = (int32_t)gspf_q15_sin_phase(g->phase_e5);
            mask = (uint8_t)GSPF_CH_MASK_RIGHT;
        } else {
            int32_t s1 = (int32_t)gspf_q15_sin_phase(g->phase_c5);
            int32_t s2 = (int32_t)gspf_q15_sin_phase(g->phase_e5);
            int32_t s3 = (int32_t)gspf_q15_sin_phase(g->phase_g5);
            q15 = (s1 + s2 + s3) / 3;
            mask = (uint8_t)GSPF_CH_MASK_STEREO;
        }

        sample = (q15 * (int32_t)g->peak_amp) / 32767;
        if (g->fade_in_frames > 0u && seg_pos < g->fade_in_frames) {
            sample = (sample * (int32_t)seg_pos) / (int32_t)g->fade_in_frames;
        } else if (g->fade_out_frames > 0u && dist_end < g->fade_out_frames) {
            sample = (sample * (int32_t)dist_end) / (int32_t)g->fade_out_frames;
        }
        if (sample > (int32_t)GAST_MAX_PEAK_ABS) {
            sample = (int32_t)GAST_MAX_PEAK_ABS;
        }
        if (sample < -(int32_t)GAST_MAX_PEAK_ABS) {
            sample = -(int32_t)GAST_MAX_PEAK_ABS;
        }

        s16 = (int16_t)sample;
        mag = (uint32_t)(sample < 0 ? -sample : sample);
        l_val = (mask & GSPF_CH_MASK_LEFT) ? (uint16_t)s16 : 0u;
        r_val = (mask & GSPF_CH_MASK_RIGHT) ? (uint16_t)s16 : 0u;
        if ((mask & GSPF_CH_MASK_LEFT) && mag > pl) {
            pl = mag;
        }
        if ((mask & GSPF_CH_MASK_RIGHT) && mag > pr) {
            pr = mag;
        }
        gspf_put16(out_pcm + (size_t)i * 4u, l_val);
        gspf_put16(out_pcm + (size_t)i * 4u + 2u, r_val);

        g->phase_c5 += g->step_c5;
        g->phase_e5 += g->step_e5;
        g->phase_g5 += g->step_g5;
    }

    g->rendered_frames += count;
    *frames_written_out = count;
    if (peak_l_out) *peak_l_out = pl;
    if (peak_r_out) *peak_r_out = pr;
    return GAST_OK;
}

/* ============================================================================
 * 5. Pure-Integer PCM Format & Gain Converters + Silence Detection (FP=0)
 * ============================================================================
 */
static inline int16_t gast_clamp_s16(int32_t v, int32_t cap)
{
    if (v > cap) {
        return (int16_t)cap;
    }
    if (v < -cap) {
        return (int16_t)(-cap);
    }
    return (int16_t)v;
}

static inline int16_t gast_rd_s16le(const uint8_t *p)
{
    uint16_t u = (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
    return (int16_t)u;
}

static inline int32_t gast_rd_s32le(const uint8_t *p)
{
    uint32_t u = (uint32_t)p[0] |
                 ((uint32_t)p[1] << 8) |
                 ((uint32_t)p[2] << 16) |
                 ((uint32_t)p[3] << 24);
    return (int32_t)u;
}

static inline int gast_convert_s16le_gain(const uint8_t *in_pcm, uint8_t *out_pcm,
    uint32_t frames, uint32_t gain_pct, uint32_t ch_mask, uint16_t peak_cap,
    uint32_t *peak_abs_out)
{
    uint32_t q15;
    int32_t cap;
    uint32_t max_mag = 0u;
    uint32_t i;

    if (!in_pcm || !out_pcm || frames == 0u ||
        ch_mask == 0u || (ch_mask & ~GSPF_CH_MASK_STEREO) != 0u) {
        return GAST_E_INVAL;
    }
    q15 = (uint32_t)gast_volume_q15(gain_pct);
    cap = (peak_cap == 0u || peak_cap > GAST_MAX_PEAK_ABS) ?
          (int32_t)GAST_MAX_PEAK_ABS : (int32_t)peak_cap;

    for (i = 0u; i < frames; i++) {
        int32_t sl = (int32_t)gast_rd_s16le(in_pcm + (size_t)i * 4u);
        int32_t sr = (int32_t)gast_rd_s16le(in_pcm + (size_t)i * 4u + 2u);
        int32_t ol = (ch_mask & GSPF_CH_MASK_LEFT) ? ((sl * (int32_t)q15) / 32768) : 0;
        int32_t or_v = (ch_mask & GSPF_CH_MASK_RIGHT) ? ((sr * (int32_t)q15) / 32768) : 0;
        int16_t cl = gast_clamp_s16(ol, cap);
        int16_t cr = gast_clamp_s16(or_v, cap);
        uint32_t ml = (uint32_t)(cl < 0 ? -(int32_t)cl : (int32_t)cl);
        uint32_t mr = (uint32_t)(cr < 0 ? -(int32_t)cr : (int32_t)cr);
        if (ml > max_mag) max_mag = ml;
        if (mr > max_mag) max_mag = mr;
        gspf_put16(out_pcm + (size_t)i * 4u, (uint16_t)cl);
        gspf_put16(out_pcm + (size_t)i * 4u + 2u, (uint16_t)cr);
    }
    if (peak_abs_out) {
        *peak_abs_out = max_mag;
    }
    return GAST_OK;
}

/* Convert CoreAudio / 24-in-32 left-aligned S32LE stereo to S16LE interleaved stereo. */
static inline int gast_convert_s32le_to_s16le(const uint8_t *in_s32le, uint8_t *out_s16le,
    uint32_t frames)
{
    uint32_t i;
    if (!in_s32le || !out_s16le || frames == 0u) {
        return GAST_E_INVAL;
    }
    for (i = 0u; i < frames; i++) {
        int32_t sl = gast_rd_s32le(in_s32le + (size_t)i * 8u);
        int32_t sr = gast_rd_s32le(in_s32le + (size_t)i * 8u + 4u);
        int16_t ol = (int16_t)(uint16_t)((uint32_t)sl >> 16);
        int16_t or_v = (int16_t)(uint16_t)((uint32_t)sr >> 16);
        gspf_put16(out_s16le + (size_t)i * 4u, (uint16_t)ol);
        gspf_put16(out_s16le + (size_t)i * 4u + 2u, (uint16_t)or_v);
    }
    return GAST_OK;
}

/* Convert interleaved S16LE stereo to AudioReach deinterleaved-unpacked L/R buffers. */
static inline int gast_convert_s16le_to_deinterleaved_unpacked(const uint8_t *in_s16le,
    uint8_t *out_left, uint8_t *out_right, uint32_t frames)
{
    uint32_t i;
    if (!in_s16le || !out_left || !out_right || frames == 0u) {
        return GAST_E_INVAL;
    }
    for (i = 0u; i < frames; i++) {
        out_left[(size_t)i * 2u]       = in_s16le[(size_t)i * 4u];
        out_left[(size_t)i * 2u + 1u]  = in_s16le[(size_t)i * 4u + 1u];
        out_right[(size_t)i * 2u]      = in_s16le[(size_t)i * 4u + 2u];
        out_right[(size_t)i * 2u + 1u] = in_s16le[(size_t)i * 4u + 3u];
    }
    return GAST_OK;
}

static inline int gast_pcm_is_silent(const uint8_t *pcm_s16le, uint32_t frames)
{
    uint32_t i;
    if (!pcm_s16le || frames == 0u) {
        return 1;
    }
    for (i = 0u; i < frames * GAST_RING_FRAME_BYTES; i++) {
        if (pcm_s16le[i] != 0u) {
            return 0;
        }
    }
    return 1;
}

/* ============================================================================
 * 6. Lock-Free SPSC Shared PCM Ring Buffer (64 KiB, 14400 Frames = 300 ms)
 * ============================================================================
 */
static inline int gast_ring_init(void *shm_base, size_t shm_bytes)
{
    struct gast_ring_hdr *h;
    if (!shm_base || shm_bytes < GAST_RING_SHM_BYTES || ((uintptr_t)shm_base & 7u) != 0u) {
        return GAST_E_INVAL;
    }
    gast_zero(shm_base, GAST_RING_SHM_BYTES);
    h = (struct gast_ring_hdr *)shm_base;
    h->magic = GAST_RING_MAGIC;
    h->abi_version = GAST_ABI_VERSION;
    h->sample_rate = GAST_RING_SAMPLE_RATE;
    h->channels = GAST_RING_CHANNELS;
    h->bits_per_sample = GAST_RING_BITS;
    h->period_frames = GAST_RING_PERIOD_FRAMES;
    h->ring_frames = GAST_RING_FRAMES;
    h->data_offset = GAST_RING_DATA_OFFSET;
    h->gain_pct = GAST_CHIME_GAIN_PCT;
    h->channel_mask = GSPF_CH_MASK_STEREO;
    return GAST_OK;
}

static inline int gast_ring_hdr_valid(const struct gast_ring_hdr *h, size_t shm_bytes)
{
    uint32_t magic;
    uint32_t abi;
    uint32_t ring_frames;
    uint32_t data_offset;
    if (!h || shm_bytes < GAST_RING_SHM_BYTES) {
        return 0;
    }
    magic = __atomic_load_n(&h->magic, __ATOMIC_ACQUIRE);
    abi = __atomic_load_n(&h->abi_version, __ATOMIC_ACQUIRE);
    ring_frames = __atomic_load_n(&h->ring_frames, __ATOMIC_ACQUIRE);
    data_offset = __atomic_load_n(&h->data_offset, __ATOMIC_ACQUIRE);
    return (magic == GAST_RING_MAGIC &&
            abi == GAST_ABI_VERSION &&
            ring_frames == GAST_RING_FRAMES &&
            data_offset == GAST_RING_DATA_OFFSET &&
            (size_t)GAST_RING_DATA_OFFSET + (size_t)GAST_RING_FRAMES * GAST_RING_FRAME_BYTES <= shm_bytes) ? 1 : 0;
}

static inline uint32_t gast_ring_available(const void *shm_base, size_t shm_bytes)
{
    const struct gast_ring_hdr *h;
    uint64_t w;
    uint64_t r;
    if (!shm_base || ((uintptr_t)shm_base & 7u) != 0u) {
        return 0u;
    }
    h = (const struct gast_ring_hdr *)shm_base;
    if (!gast_ring_hdr_valid(h, shm_bytes)) {
        return 0u;
    }
    w = __atomic_load_n(&h->write_frame, __ATOMIC_ACQUIRE);
    r = __atomic_load_n(&h->read_frame, __ATOMIC_ACQUIRE);
    if (w < r || (w - r) > (uint64_t)GAST_RING_FRAMES) {
        return 0u;
    }
    return (uint32_t)(w - r);
}

static inline int gast_ring_write(void *shm_base, size_t shm_bytes,
    const uint8_t *in_pcm, uint32_t frames, uint32_t *written_out)
{
    struct gast_ring_hdr *h;
    uint8_t *data;
    uint64_t w;
    uint64_t r;
    uint32_t used;
    uint32_t free_f;
    uint32_t to_write;
    uint32_t pos;
    uint32_t first;

    if (written_out) *written_out = 0u;
    if (!shm_base || !in_pcm || frames == 0u || ((uintptr_t)shm_base & 7u) != 0u) {
        return GAST_E_INVAL;
    }
    h = (struct gast_ring_hdr *)shm_base;
    if (!gast_ring_hdr_valid(h, shm_bytes)) {
        return GAST_E_INVAL;
    }
    w = __atomic_load_n(&h->write_frame, __ATOMIC_RELAXED);
    r = __atomic_load_n(&h->read_frame, __ATOMIC_ACQUIRE);
    if (w < r || (w - r) > (uint64_t)GAST_RING_FRAMES) {
        __atomic_fetch_add(&h->overruns, 1ULL, __ATOMIC_RELAXED);
        return GAST_E_FAULT;
    }
    used = (uint32_t)(w - r);
    free_f = GAST_RING_FRAMES - used;
    if (free_f == 0u) {
        __atomic_fetch_add(&h->overruns, 1ULL, __ATOMIC_RELAXED);
        return GAST_E_FULL;
    }
    to_write = frames < free_f ? frames : free_f;
    if (to_write < frames) {
        __atomic_fetch_add(&h->overruns, 1ULL, __ATOMIC_RELAXED);
    }
    data = (uint8_t *)shm_base + GAST_RING_DATA_OFFSET;
    pos = (uint32_t)(w % (uint64_t)GAST_RING_FRAMES);
    first = GAST_RING_FRAMES - pos;
    if (first > to_write) {
        first = to_write;
    }
    gast_copy(data + (size_t)pos * GAST_RING_FRAME_BYTES,
              in_pcm, (size_t)first * GAST_RING_FRAME_BYTES);
    if (to_write > first) {
        gast_copy(data,
                  in_pcm + (size_t)first * GAST_RING_FRAME_BYTES,
                  (size_t)(to_write - first) * GAST_RING_FRAME_BYTES);
    }
    __atomic_store_n(&h->write_frame, w + (uint64_t)to_write, __ATOMIC_RELEASE);
    if (written_out) {
        *written_out = to_write;
    }
    return GAST_OK;
}

/* Consumer pulls up to period_frames into out_pcm, zero-padding any short tail. */
static inline int gast_ring_read_period(void *shm_base, size_t shm_bytes,
    uint8_t *out_pcm, uint32_t period_frames, uint32_t *got_frames_out)
{
    struct gast_ring_hdr *h;
    const uint8_t *data;
    uint64_t w;
    uint64_t r;
    uint32_t avail;
    uint32_t take;
    uint32_t pos;
    uint32_t first;

    if (got_frames_out) *got_frames_out = 0u;
    if (!shm_base || !out_pcm || period_frames == 0u ||
        period_frames > GAST_RING_FRAMES || ((uintptr_t)shm_base & 7u) != 0u) {
        return GAST_E_INVAL;
    }
    h = (struct gast_ring_hdr *)shm_base;
    if (!gast_ring_hdr_valid(h, shm_bytes)) {
        return GAST_E_INVAL;
    }
    r = __atomic_load_n(&h->read_frame, __ATOMIC_RELAXED);
    w = __atomic_load_n(&h->write_frame, __ATOMIC_ACQUIRE);
    if (w < r || (w - r) > (uint64_t)GAST_RING_FRAMES) {
        /* Defensive guard against corrupt userspace write_frame: emit silence. */
        gast_zero(out_pcm, (size_t)period_frames * GAST_RING_FRAME_BYTES);
        return GAST_E_FAULT;
    }
    avail = (uint32_t)(w - r);
    take = avail < period_frames ? avail : period_frames;
    if (take > 0u) {
        data = (const uint8_t *)shm_base + GAST_RING_DATA_OFFSET;
        pos = (uint32_t)(r % (uint64_t)GAST_RING_FRAMES);
        first = GAST_RING_FRAMES - pos;
        if (first > take) {
            first = take;
        }
        gast_copy(out_pcm,
                  data + (size_t)pos * GAST_RING_FRAME_BYTES,
                  (size_t)first * GAST_RING_FRAME_BYTES);
        if (take > first) {
            gast_copy(out_pcm + (size_t)first * GAST_RING_FRAME_BYTES,
                      data,
                      (size_t)(take - first) * GAST_RING_FRAME_BYTES);
        }
        __atomic_store_n(&h->read_frame, r + (uint64_t)take, __ATOMIC_RELEASE);
    }
    if (take < period_frames) {
        gast_zero(out_pcm + (size_t)take * GAST_RING_FRAME_BYTES,
                  (size_t)(period_frames - take) * GAST_RING_FRAME_BYTES);
    }
    if (got_frames_out) {
        *got_frames_out = take;
    }
    return GAST_OK;
}

/* ============================================================================
 * 7. Pure Freestanding GiuliaAudioUserClient Selector Dispatcher
 * ============================================================================
 */
static inline int gast_uc_selector_valid(uint32_t selector)
{
    return selector < GAST_SEL_COUNT ? 1 : 0;
}

static inline int gast_uc_dispatch(const struct gast_uc_ops *ops, uint32_t selector,
    const void *in_buf, size_t in_len, void *out_buf, size_t out_cap, size_t *out_len_out)
{
    if (out_len_out) {
        *out_len_out = 0u;
    }
    if (!ops || !out_len_out) {
        return GAST_E_INVAL;
    }
    if (!gast_uc_selector_valid(selector)) {
        return GAST_E_UNSUP;
    }

    switch (selector) {
    case GAST_SEL_GET_INFO: {
        struct gast_uc_info_rsp rsp;
        int rc;
        if (in_len != 0u || !out_buf || out_cap < sizeof(rsp) || !ops->get_info) {
            return GAST_E_INVAL;
        }
        gast_zero(&rsp, sizeof(rsp));
        rc = ops->get_info(ops->cookie, &rsp);
        if (rc != GAST_OK) {
            return rc;
        }
        gast_copy(out_buf, &rsp, sizeof(rsp));
        *out_len_out = sizeof(rsp);
        return GAST_OK;
    }
    case GAST_SEL_STREAM_START: {
        struct gast_uc_start_req req;
        uint32_t ch_mask;
        if (!in_buf || in_len != sizeof(req) || !ops->stream_start) {
            return GAST_E_INVAL;
        }
        gast_copy(&req, in_buf, sizeof(req));
        if (req.flags != 0u || req.reserved != 0u) {
            return GAST_E_INVAL;
        }
        if (req.gain_pct > GAST_MAX_GAIN_PCT) {
            return GAST_E_GAIN_CAP;
        }
        ch_mask = req.channel_mask ? req.channel_mask : (uint32_t)GSPF_CH_MASK_STEREO;
        if ((ch_mask & ~GSPF_CH_MASK_STEREO) != 0u) {
            return GAST_E_INVAL;
        }
        return ops->stream_start(ops->cookie, req.gain_pct, ch_mask);
    }
    case GAST_SEL_STREAM_STOP:
        if (in_len != 0u || !ops->stream_stop) {
            return GAST_E_INVAL;
        }
        return ops->stream_stop(ops->cookie);
    case GAST_SEL_SET_VOLUME: {
        struct gast_uc_volume_req req;
        uint32_t ch_mask;
        if (!in_buf || in_len != sizeof(req) || !ops->set_volume) {
            return GAST_E_INVAL;
        }
        gast_copy(&req, in_buf, sizeof(req));
        if (req.flags != 0u || req.reserved != 0u) {
            return GAST_E_INVAL;
        }
        if (req.gain_pct > GAST_MAX_GAIN_PCT) {
            return GAST_E_GAIN_CAP;
        }
        ch_mask = req.channel_mask ? req.channel_mask : (uint32_t)GSPF_CH_MASK_STEREO;
        if ((ch_mask & ~GSPF_CH_MASK_STEREO) != 0u) {
            return GAST_E_INVAL;
        }
        return ops->set_volume(ops->cookie, req.gain_pct, ch_mask);
    }
    case GAST_SEL_PUSH_PCM: {
        uint32_t hdr4[4];
        struct gast_uc_push_rsp rsp;
        uint32_t frame_bytes;
        int rc;
        if (!in_buf || in_len != sizeof(struct gast_uc_push_req) ||
            !out_buf || out_cap < sizeof(rsp) || !ops->push_pcm) {
            return GAST_E_INVAL;
        }
        gast_copy(hdr4, in_buf, sizeof(hdr4));
        if (hdr4[2] != 0u || hdr4[3] != 0u || hdr4[0] == 0u ||
            (hdr4[1] != GAST_PUSH_FMT_S16LE && hdr4[1] != GAST_PUSH_FMT_S32LE)) {
            return GAST_E_INVAL;
        }
        frame_bytes = (hdr4[1] == GAST_PUSH_FMT_S32LE) ? 8u : 4u;
        if (hdr4[0] > (GAST_PUSH_MAX_BYTES / frame_bytes)) {
            return GAST_E_INVAL;
        }
        gast_zero(&rsp, sizeof(rsp));
        rc = ops->push_pcm(ops->cookie, ((const uint8_t *)in_buf) + 16u,
                           hdr4[0], hdr4[1], &rsp);
        if (rc != GAST_OK) {
            return rc;
        }
        gast_copy(out_buf, &rsp, sizeof(rsp));
        *out_len_out = sizeof(rsp);
        return GAST_OK;
    }
    case GAST_SEL_GET_STATS: {
        struct gast_uc_stats_rsp rsp;
        int rc;
        if (in_len != 0u || !out_buf || out_cap < sizeof(rsp) || !ops->get_stats) {
            return GAST_E_INVAL;
        }
        gast_zero(&rsp, sizeof(rsp));
        rc = ops->get_stats(ops->cookie, &rsp);
        if (rc != GAST_OK) {
            return rc;
        }
        gast_copy(out_buf, &rsp, sizeof(rsp));
        *out_len_out = sizeof(rsp);
        return GAST_OK;
    }
    default:
        return GAST_E_UNSUP;
    }
}

#endif /* GIULIA_AUDIO_STREAM_H */
